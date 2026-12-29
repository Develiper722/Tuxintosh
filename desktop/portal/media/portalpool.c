/* SPDX-License-Identifier: MIT
 * App-scoped compatibility for a portal video producer feeding queued
 * GStreamer converters. Only ever change ownership of buffers from the
 * caller's own portal connection. Never open a device or inspect samples.
 */
#include <gst/gst.h>

typedef struct { GstTracer parent; } TuxPortalPool;
typedef struct { GstTracerClass parent; } TuxPortalPoolClass;
G_DEFINE_TYPE(TuxPortalPool, tux_portal_pool, GST_TYPE_TRACER)

static void
prepare_source(GObject *tracer, GstClockTime ts, GstElement *e, GstStateChange transition)
{
    (void) tracer;
    (void) ts;
    if (transition != GST_STATE_CHANGE_NULL_TO_READY)
        return;
    GstElementFactory *factory = gst_element_get_factory(e);
    if (!factory || g_strcmp0(gst_plugin_feature_get_name(factory), "pipewiresrc"))
        return;
    GObjectClass *klass = G_OBJECT_GET_CLASS(e);
    GParamSpec *pool = g_object_class_find_property(klass, "use-bufferpool");
    if (!pool || G_PARAM_SPEC_VALUE_TYPE(pool) != G_TYPE_BOOLEAN ||
        !(pool->flags & G_PARAM_WRITABLE) ||
        !g_object_class_find_property(klass, "fd") ||
        !g_object_class_find_property(klass, "keepalive-time") ||
        !g_object_class_find_property(klass, "target-object"))
        return;
    gint fd = -1, keepalive = 0;
    gchar *target = NULL;
    g_object_get(e, "fd", &fd, "keepalive-time", &keepalive, "target-object", &target, NULL);
    /* This client sets keepalive only for its selected video feed and
       receives an explicit portal remote fd. Leave cameras, ordinary
       PipeWire nodes and all non-portal pipelines alone. */
    if (fd >= 0 && keepalive == 1000 && target && *target &&
        strspn(target, "0123456789") == strlen(target)) {
        g_object_set(e, "use-bufferpool", FALSE, NULL);
        GST_INFO_OBJECT(e, "Using independent storage for selected portal frames");
    }
    g_free(target);
}

static void tux_portal_pool_init(TuxPortalPool *self)
{
    gst_tracing_register_hook(GST_TRACER(self), "element-change-state-pre",
                              G_CALLBACK(prepare_source));
}
static void tux_portal_pool_class_init(TuxPortalPoolClass *klass) { (void) klass; }
static gboolean init(GstPlugin *plugin)
{
    return gst_tracer_register(plugin, "tuxportalpool", tux_portal_pool_get_type());
}

#define PACKAGE "tuxintosh-portal-pool"
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, tuxportalpool,
                  "Scoped PipeWire screencast buffer lifetime compatibility",
                  init, "1.0.0", "MIT/X11", PACKAGE, "https://gstreamer.freedesktop.org/")
