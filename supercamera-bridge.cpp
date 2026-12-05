/*
 * supercamera-bridge: read the 'Geek szitman supercamera' USB endoscope
 * (2ce3:3828 / 0329:2022, com.useeplus.protocol) and write each JPEG frame
 * to stdout as a concatenated MJPEG stream, for ffmpeg -> v4l2loopback.
 *
 * Protocol handling derived from hbens/geek-szitman-supercamera (CC0),
 * see upstream_supercamera_poc.cpp. Headless: no OpenCV, no GUI.
 *
 * Unlike upstream, USB data is parsed as a byte stream: when the host is
 * late, the camera packs several protocol packets into one bulk transfer
 * (or splits one across two), so transfer boundaries cannot be trusted.
 *
 * Usage:
 *   supercamera-bridge                 stream from the camera
 *   supercamera-bridge --raw FILE      ... and record every USB read as [u32 len][bytes]
 *   supercamera-bridge --replay FILE   decode a recording instead of the camera (testing)
 *
 * Exit codes: 0 device unplugged / stdout closed / signal / replay done, 1 setup failure.
 */

#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <libusb-1.0/libusb.h>

using byteVector = std::vector<uint8_t>;
using vid_pid_t = std::pair<uint16_t, uint16_t>;

static std::atomic_bool stop_requested = false;
static void on_signal(int) { stop_requested = true; }

static constexpr vid_pid_t DEVICES[] = {{0x2ce3, 0x3828}, {0x0329, 0x2022}};
static constexpr int IFACE_A = 0;
static constexpr int IFACE_B = 1;
static constexpr int IFACE_B_ALT = 1;
static constexpr unsigned char EP1 = 1;
static constexpr unsigned char EP2 = 2;
static constexpr unsigned int USB_TIMEOUT_MS = 1000;
static constexpr size_t READ_SIZE = 0x400;

static libusb_device_handle *open_camera(libusb_context *ctx) {
    libusb_device **devs;
    libusb_device_handle *h = nullptr;
    if (libusb_get_device_list(ctx, &devs) < 0) return nullptr;
    for (size_t i = 0; devs[i] && !h; i++) {
        libusb_device_descriptor d;
        if (libusb_get_device_descriptor(devs[i], &d) < 0) continue;
        for (auto [v, p] : DEVICES) {
            if (d.idVendor == v && d.idProduct == p) {
                int r = libusb_open(devs[i], &h);
                if (r < 0) {
                    fprintf(stderr, "libusb_open: %s\n", libusb_strerror(r));
                    h = nullptr;
                }
                break;
            }
        }
    }
    libusb_free_device_list(devs, 1);
    return h;
}

static int bulk_write(libusb_device_handle *h, unsigned char ep, byteVector buf) {
    int n;
    int r = libusb_bulk_transfer(h, LIBUSB_ENDPOINT_OUT | ep, buf.data(), buf.size(), &n, USB_TIMEOUT_MS);
    if (r) fprintf(stderr, "usb write ep%d: %s\n", ep, libusb_strerror(r));
    return r;
}

/*
 * Stream decoder. Protocol packet = 5-byte USB header {u16 magic 0xBBAA,
 * u8 camera id 7|11, u16 length} + `length` bytes, which start with a
 * 7-byte camera header {u8 frame id, u8 cam num, u8 flags, u32 g-sensor}
 * followed by a slice of the JPEG. A frame is finished when the frame id changes.
 */
class UppStream {
    static constexpr size_t USB_HDR = 5, CAM_HDR = 7, MAX_PKT = 4096;

    byteVector acc;   /* unparsed bytes */
    size_t pos = 0;   /* parse position in acc */
    byteVector frame; /* frame being assembled */
    uint8_t cur_fid = 0, cur_cam = 0, cur_flags = 0;
    int last_done_fid = -1;

    bool header_at(size_t o) const {
        return acc[o] == 0xAA && acc[o + 1] == 0xBB && (acc[o + 2] == 7 || acc[o + 2] == 11);
    }

public:
    /* Per-window diagnostics, reset by the caller. */
    unsigned long resyncs = 0, skipped_bytes = 0, rej_len = 0, rej_first = 0, rej_cont = 0, fid_skips = 0;
    size_t max_len = 0;

    void push(const uint8_t *p, size_t n) {
        if (pos > 0 && pos == acc.size()) { acc.clear(); pos = 0; }
        else if (pos > 65536) { acc.erase(acc.begin(), acc.begin() + pos); pos = 0; }
        acc.insert(acc.end(), p, p + n);
    }

    /* Parse buffered packets; returns true and fills `out` when a frame completes. */
    bool pop(byteVector &out) {
        while (acc.size() - pos >= USB_HDR) {
            if (!header_at(pos)) {
                /* Lost sync: skip to the next plausible header. */
                size_t o = pos + 1;
                while (o + 2 < acc.size() && !header_at(o)) o++;
                if (o + 2 >= acc.size()) o = acc.size() - 2; /* keep a possible split header */
                resyncs++;
                skipped_bytes += o - pos;
                pos = o;
                continue;
            }
            size_t len = acc[pos + 3] | (acc[pos + 4] << 8);
            if (len < CAM_HDR || len > MAX_PKT) { rej_len++; pos += 1; continue; }
            if (acc.size() - pos < USB_HDR + len) return false; /* wait for the rest */
            max_len = std::max(max_len, len);

            const uint8_t *c = &acc[pos + USB_HDR];
            uint8_t fid = c[0], cam = c[1], flags = c[2];
            /* flags: bit0 has_g, bit1 button_press, bits2-7 other */
            uint8_t flags_nobtn = flags & ~0x02;
            const uint8_t *jpeg_part = c + CAM_HDR;
            size_t jpeg_len = len - CAM_HDR;
            pos += USB_HDR + len;

            bool done = false;
            if (!frame.empty() && fid != cur_fid) {
                if (last_done_fid >= 0 && uint8_t(cur_fid - last_done_fid) != 1) fid_skips++;
                last_done_fid = cur_fid;
                out.swap(frame);
                frame.clear();
                done = true;
            }
            if (frame.empty()) {
                if (!(cam < 2 && flags_nobtn == 0)) { rej_first++; if (done) return true; continue; }
                cur_fid = fid; cur_cam = cam; cur_flags = flags_nobtn;
            } else if (!(fid == cur_fid && cam == cur_cam && flags_nobtn == cur_flags)) {
                rej_cont++;
                if (done) return true;
                continue;
            }
            frame.insert(frame.end(), jpeg_part, jpeg_part + jpeg_len);
            if (done) return true;
        }
        return false;
    }
};

/*
 * Output side. A live camera must never wait for a slow consumer: if the
 * pipe on stdout has no room for the whole frame, drop the frame.
 * (If stdout is not a pipe, FIONREAD/F_GETPIPE_SZ fail and we just write.)
 */
static int pipe_capacity = -1;

static void setup_stdout() {
    fcntl(STDOUT_FILENO, F_SETPIPE_SZ, 1 << 20); /* ask for 1 MiB; best effort */
    pipe_capacity = fcntl(STDOUT_FILENO, F_GETPIPE_SZ);
}

enum class Out { written, dropped, closed };

static Out emit_frame(const byteVector &f) {
    if (pipe_capacity > 0) {
        int queued = 0;
        if (ioctl(STDOUT_FILENO, FIONREAD, &queued) == 0 &&
            static_cast<size_t>(pipe_capacity - queued) < f.size()) {
            return Out::dropped;
        }
    }
    size_t off = 0;
    while (off < f.size()) {
        ssize_t n = write(STDOUT_FILENO, f.data() + off, f.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return Out::closed;
        }
        off += n;
    }
    return Out::written;
}

static bool looks_like_jpeg(const byteVector &f) {
    return f.size() > 4 && f[0] == 0xFF && f[1] == 0xD8 &&
           f[f.size() - 2] == 0xFF && f[f.size() - 1] == 0xD9;
}

/* Source of USB reads: the camera, or a recording made with --raw. */
struct Source {
    libusb_context *ctx = nullptr;
    libusb_device_handle *h = nullptr;
    FILE *replay = nullptr;

    /* Same return codes as libusb_bulk_transfer; LIBUSB_ERROR_NO_DEVICE at end of replay. */
    int read(byteVector &buf) {
        if (replay) {
            uint32_t n;
            if (fread(&n, 4, 1, replay) != 1 || n > (1u << 20)) return LIBUSB_ERROR_NO_DEVICE;
            buf.resize(n);
            return fread(buf.data(), 1, n, replay) == n ? 0 : LIBUSB_ERROR_NO_DEVICE;
        }
        int n = 0;
        buf.resize(READ_SIZE);
        int r = libusb_bulk_transfer(h, LIBUSB_ENDPOINT_IN | EP1, buf.data(), buf.size(), &n, USB_TIMEOUT_MS);
        buf.resize(r == 0 ? n : 0);
        return r;
    }
};

static bool open_usb(Source &src) {
    if (libusb_init(&src.ctx) < 0) { fprintf(stderr, "libusb_init failed\n"); return false; }
    src.h = open_camera(src.ctx);
    if (!src.h) { fprintf(stderr, "camera not found or no permission\n"); return false; }
    int r;
    if ((r = libusb_claim_interface(src.h, IFACE_A)) ||
        (r = libusb_claim_interface(src.h, IFACE_B)) ||
        (r = libusb_set_interface_alt_setting(src.h, IFACE_B, IFACE_B_ALT)) ||
        (r = libusb_clear_halt(src.h, EP1))) {
        fprintf(stderr, "usb setup: %s\n", libusb_strerror(r));
        return false;
    }
    /* Magic init + start stream, as captured from the vendor app. */
    return !bulk_write(src.h, EP2, {0xFF, 0x55, 0xFF, 0x55, 0xEE, 0x10}) &&
           !bulk_write(src.h, EP1, {0xBB, 0xAA, 5, 0, 0});
}

int main(int argc, char **argv) {
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN); /* detect closed stdout via write error */

    Source src;
    FILE *raw = nullptr;
    std::string mode = argc == 3 ? argv[1] : "";
    if (argc != 1 && !(argc == 3 && (mode == "--raw" || mode == "--replay"))) {
        fprintf(stderr, "usage: %s [--raw FILE | --replay FILE]\n", argv[0]);
        return 1;
    }
    if (mode == "--replay") {
        src.replay = fopen(argv[2], "rb");
        if (!src.replay) { perror(argv[2]); return 1; }
    } else {
        if (mode == "--raw" && !(raw = fopen(argv[2], "wb"))) { perror(argv[2]); return 1; }
        if (!open_usb(src)) return 1;
    }

    setup_stdout();
    fprintf(stderr, "supercamera-bridge: %s (stdout pipe %d bytes)\n",
            src.replay ? "replaying" : "streaming", pipe_capacity);
    UppStream dec;
    byteVector buf, jpeg;
    unsigned long frames = 0, bad = 0, dropped = 0;
    unsigned long win_frames = 0, win_dropped = 0, win_bad = 0;
    unsigned long win_reads = 0, win_bytes = 0, win_timeouts = 0, win_errors = 0, win_full_reads = 0;
    double win_max_gap_ms = 0;
    auto win_start = std::chrono::steady_clock::now();
    auto last_data = win_start;
    int consecutive_timeouts = 0;

    auto report = [&](double secs) {
        fprintf(stderr, "camera %.1f fps, %lu dropped (viewer too slow) in last %.0fs\n",
                win_frames / secs, win_dropped, secs);
        fprintf(stderr, "  usb: %lu reads (%lu full), %.0f KB/s, %lu timeouts, %lu errors, max gap %.0f ms\n",
                win_reads, win_full_reads, win_bytes / secs / 1024, win_timeouts, win_errors, win_max_gap_ms);
        fprintf(stderr, "  decode: resyncs=%lu (%lu bytes skipped) badlen=%lu first=%lu cont=%lu, bad jpeg=%lu, fid skips=%lu, max pkt len=%zu\n",
                dec.resyncs, dec.skipped_bytes, dec.rej_len, dec.rej_first, dec.rej_cont, win_bad, dec.fid_skips, dec.max_len);
        dec.resyncs = dec.skipped_bytes = dec.rej_len = dec.rej_first = dec.rej_cont = dec.fid_skips = 0;
        dec.max_len = 0;
        win_frames = win_dropped = win_bad = 0;
        win_reads = win_bytes = win_timeouts = win_errors = win_full_reads = 0;
        win_max_gap_ms = 0;
    };

    while (!stop_requested) {
        int r = src.read(buf);
        auto now = std::chrono::steady_clock::now();
        if (r == LIBUSB_ERROR_NO_DEVICE) {
            fprintf(stderr, src.replay ? "end of recording\n" : "camera unplugged\n");
            break;
        }
        if (r == LIBUSB_ERROR_TIMEOUT) {
            win_timeouts++;
            if (++consecutive_timeouts >= 5) { fprintf(stderr, "camera stopped sending\n"); break; }
        } else if (r) {
            win_errors++;
            fprintf(stderr, "usb read: %s\n", libusb_strerror(r));
        } else {
            consecutive_timeouts = 0;
            win_max_gap_ms = std::max(win_max_gap_ms, std::chrono::duration<double, std::milli>(now - last_data).count());
            last_data = now;
            win_reads++;
            win_bytes += buf.size();
            if (buf.size() == READ_SIZE) win_full_reads++;
            if (raw) { uint32_t l = buf.size(); fwrite(&l, 4, 1, raw); fwrite(buf.data(), 1, buf.size(), raw); }

            dec.push(buf.data(), buf.size());
            bool closed = false;
            while (dec.pop(jpeg)) {
                win_frames++;
                if (!looks_like_jpeg(jpeg)) { bad++; win_bad++; continue; }
                Out o = emit_frame(jpeg);
                if (o == Out::closed) { closed = true; break; }
                if (o == Out::dropped) { dropped++; win_dropped++; }
                else if (++frames == 1) fprintf(stderr, "first frame: %zu bytes\n", jpeg.size());
            }
            if (closed) { fprintf(stderr, "stdout closed\n"); break; }
        }
        /* Stats on every iteration, including timeouts, so stalls show up on time. */
        if (!src.replay && now - win_start >= std::chrono::seconds(5)) {
            report(std::chrono::duration<double>(now - win_start).count());
            win_start = now;
        }
    }
    if (src.replay) report(1); /* totals for the whole recording, "fps" = frame count */
    fprintf(stderr, "supercamera-bridge: exit after %lu frames written (%lu dropped, %lu malformed)\n",
            frames, dropped, bad);
    if (raw) fclose(raw);
    if (src.h) {
        libusb_release_interface(src.h, IFACE_B);
        libusb_release_interface(src.h, IFACE_A);
        libusb_close(src.h);
    }
    if (src.ctx) libusb_exit(src.ctx);
    if (src.replay) fclose(src.replay);
    return 0;
}
