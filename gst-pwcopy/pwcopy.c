/*
 * pwcopy: a GStreamer tracer that sets always-copy=TRUE on every pipewiresrc.
 *
 * Why: PipeWire 1.0's pipewiresrc hands its own shared-memory buffers
 * downstream. When the app restarts the stream (GNOME Snapshot does this
 * several times while starting up), PipeWire unmaps that memory while frames
 * are still queued in the app, and the app segfaults reading them. Cameras
 * that send MJPEG are decoded into new buffers straight away and rarely hit
 * this; a raw-video v4l2loopback device like the endoscope hits it almost
 * every time. With always-copy each frame is copied into app-owned memory
 * first: one 600 KB copy per frame for a 640x480 camera.
 *
 * Use: GST_PLUGIN_PATH_1_0=<dir with libgstpwcopy.so> GST_TRACERS=pwcopy <app>
 */
#define PACKAGE "supercamera-webcam"
#include <gst/gst.h>

GST_DEBUG_CATEGORY_STATIC (pwcopy_debug);
#define GST_CAT_DEFAULT pwcopy_debug

#define PWCOPY_TYPE_TRACER (pwcopy_tracer_get_type ())
G_DECLARE_FINAL_TYPE (PwcopyTracer, pwcopy_tracer, PWCOPY, TRACER, GstTracer)

struct _PwcopyTracer { GstTracer parent; };

G_DEFINE_TYPE (PwcopyTracer, pwcopy_tracer, GST_TYPE_TRACER)

static void
on_element_new (GObject *self, GstClockTime ts, GstElement *element)
{
  GstElementFactory *factory = gst_element_get_factory (element);

  (void) self; (void) ts;
  if (factory && g_strcmp0 (GST_OBJECT_NAME (factory), "pipewiresrc") == 0) {
    g_object_set (element, "always-copy", TRUE, NULL);
    GST_INFO ("always-copy enabled on %s", GST_ELEMENT_NAME (element));
  }
}

static void
pwcopy_tracer_class_init (PwcopyTracerClass *klass)
{
  (void) klass;
}

static void
pwcopy_tracer_init (PwcopyTracer *self)
{
  gst_tracing_register_hook (GST_TRACER (self), "element-new",
      G_CALLBACK (on_element_new));
}

static gboolean
plugin_init (GstPlugin *plugin)
{
  GST_DEBUG_CATEGORY_INIT (pwcopy_debug, "pwcopy", 0, "pipewiresrc always-copy tracer");
  return gst_tracer_register (plugin, "pwcopy", PWCOPY_TYPE_TRACER);
}

/* Released as CC0; "0BSD" is the closest licence string GStreamer accepts. */
GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, pwcopy,
    "Set always-copy on pipewiresrc (works around a PipeWire 1.0 use-after-free)",
    plugin_init, "1.0", "0BSD", "supercamera-webcam",
    "https://github.com/gordon-n-stevenson/supercamera-webcam")
