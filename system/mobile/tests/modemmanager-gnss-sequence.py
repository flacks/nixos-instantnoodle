#!/usr/bin/env python3
"""Run the real LOC start callbacks against a deterministic protocol boundary.

Pass a reconstructed ModemManager source tree. Compile/run on the host with a
GLib development environment. The fake firmware rejects AFW Start until its
client registration has completed. No target device or location data is used.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / 'src/mm-shared-qmi.c'
text = source.read_text()
a = text.index('/* LOC session startup */') if '/* LOC session startup */' in text else text.index('static void\nloc_register_events_ready (')
b = text.index('/*****************************************************************************/\n/* Location: internal helper: select operation mode', a)
if '/* LOC session policy */' in text[a:b]:
    b = text.index('/* LOC session policy */', a)
# Identity binding precedes policy but is outside raw protocol sequencing.
lease_boundary = text.find('static gboolean\nloc_policy_lease_ensure (', a, b)
if lease_boundary >= 0:
    b = lease_boundary
region = text[a:b]
# This harness targets raw protocol sequencing; policy has a separate boundary test.
if 'start_gps_engine_raw (' in region:
    region += '\n#define start_gps_engine start_gps_engine_raw\n'

prefix = r'''
#include <gio/gio.h>
typedef GObject MMSharedQmi;
typedef GObject QmiClient;
typedef GObject QmiClientLoc;
typedef GObject QmiClientPds;
#define QMI_CLIENT(x) ((QmiClient *)(x))
#define QMI_CLIENT_LOC(x) ((QmiClientLoc *)(x))
#define QMI_CLIENT_PDS(x) ((QmiClientPds *)(x))
#define MM_SHARED_QMI(x) ((MMSharedQmi *)(x))
#define QMI_SERVICE_PDS 6
#define QMI_SERVICE_LOC 16
#define MM_PORT_QMI_FLAG_DEFAULT 0
#define DEFAULT_LOC_SESSION_ID 0x10
#define QMI_LOC_INTERMEDIATE_REPORT_STATE_DISABLE 0
#define QMI_LOC_FIX_RECURRENCE_TYPE_REQUEST_PERIODIC_FIXES 1
#define QMI_LOC_EVENT_REGISTRATION_FLAG_NMEA 4
#define QMI_LOC_CLIENT_TYPE_AFW 1
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define mm_obj_warn(self,...) g_printerr(__VA_ARGS__)
typedef struct {
    gboolean loc_application_client;
    QmiClient *loc_client;
    gulong loc_location_nmea_indication_id;
} Private;
static Private priv;
static QmiClient *client;
static gboolean registered_afw, completed;
static const gchar *scenario;
static guint stops, unregistrations;
static guint starts, registrations;
static GMainLoop *loop;
static guint finalized;
static void weak_finalized(gpointer data,GObject *obj) { finalized++; }
static void complete_async(GObject *client,GAsyncReadyCallback cb,gpointer data) {
 GTask *reply=g_task_new(client,NULL,cb,data);
 g_task_return_boolean(reply,TRUE);g_object_unref(reply);
}
static gboolean fake_result(const gchar *op,GError **error) {
 gboolean fail=(!g_strcmp0(scenario,"fail-start-protocol") && !g_strcmp0(op,"loc_start")) ||
 (!g_strcmp0(scenario,"fail-register-protocol") && !g_strcmp0(op,"loc_register_events") && !unregistrations) ||
 (!g_strcmp0(scenario,"fail-start-unregister") && !g_strcmp0(op,"loc_register_events") && unregistrations) ||
 (!g_strcmp0(scenario,"fail-start-stop-protocol") && !g_strcmp0(op,"loc_stop") && stops==1);
 if(fail) g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"protocol failure");
 return !fail;
}
static Private *get_private(MMSharedQmi *s) { return &priv; }
static QmiClient *mm_shared_qmi_peek_client(MMSharedQmi *s, int service, int f, GError **e) {
    return service == QMI_SERVICE_LOC ? client : NULL;
}
static void loc_location_nmea_indication_cb(void) {}
#undef g_signal_connect
#define g_signal_connect(instance,name,callback,data) ((gulong) 1)
#define g_signal_handler_disconnect(instance,id) ((void)0)
#define qmi_message_loc_start_input_set_session_id(i,v,e) ((void)0)
#define qmi_message_loc_stop_input_set_session_id(i,v,e) ((void)0)
#define qmi_message_loc_start_input_set_intermediate_report_state(i,v,e) ((void)0)
#define qmi_message_loc_start_input_set_minimum_interval_between_position_reports(i,v,e) ((void)0)
#define qmi_message_loc_start_input_set_fix_recurrence_type(i,v,e) ((void)0)
#define qmi_message_loc_register_events_input_set_event_registration_mask(i,v,e) g_object_set_data(G_OBJECT(i), "mask", GUINT_TO_POINTER(v))
#define qmi_message_pds_set_gps_service_state_input_set_state(i,v,e) ((void)0)
#define qmi_message_loc_register_events_input_set_client_type(i,v,e) g_object_set_data(G_OBJECT(i), "type", GINT_TO_POINTER(v))
#define TYPES(S) \
 typedef GObject QmiMessage##S##Input; \
 typedef GObject QmiMessage##S##Output;
TYPES(LocStart)
TYPES(LocStop)
TYPES(LocRegisterEvents)
TYPES(PdsSetGpsServiceState)
#define MSG(name) \
 static GObject *qmi_message_##name##_input_new(void) { return g_object_new(G_TYPE_OBJECT,NULL); } \
 static void qmi_message_##name##_input_unref(GObject *o) { g_object_unref(o); } \
 static void qmi_message_##name##_output_unref(GObject *o) { g_object_unref(o); } \
 static gboolean qmi_message_##name##_output_get_result(GObject *o,GError **e) { return fake_result(#name,e); }
MSG(loc_start)
MSG(loc_stop)
MSG(loc_register_events)
MSG(pds_set_gps_service_state)
static GObject *qmi_client_loc_start_finish(QmiClientLoc *c,GAsyncResult *r,GError **e) {
    if (g_str_has_prefix(scenario,"fail-start") && g_strcmp0(scenario,"fail-start-protocol")) {
        g_set_error_literal(e,G_IO_ERROR,G_IO_ERROR_FAILED,"start transport failure");
        return NULL;
    }
    return g_object_ref(c);
}
static GObject *qmi_client_loc_register_events_finish(QmiClientLoc *c,GAsyncResult *r,GError **e) {
    if (!g_strcmp0(scenario,"fail-register") && !unregistrations) {
        g_set_error_literal(e,G_IO_ERROR,G_IO_ERROR_FAILED,"registration transport failure");
        return NULL;
    }
    return g_object_ref(c);
}
static GObject *qmi_client_loc_stop_finish(QmiClientLoc *c,GAsyncResult *r,GError **e) {
    if (!g_strcmp0(scenario,"fail-start-stop") && stops==1) {
        g_set_error_literal(e,G_IO_ERROR,G_IO_ERROR_FAILED,"stop transport failure");
        return NULL;
    }
    return g_object_ref(c);
}
static void qmi_client_loc_stop(QmiClientLoc *c,GObject *i,guint t,GCancellable *x,GAsyncReadyCallback cb,gpointer data) {
    stops++;
    complete_async(G_OBJECT(c),cb,data);
}
static void qmi_client_loc_start(QmiClientLoc *c,GObject *i,guint t,GCancellable *x,GAsyncReadyCallback cb,gpointer data) {
    if (priv.loc_application_client)
        g_assert_true(registered_afw);
    starts++;
    complete_async(G_OBJECT(c),cb,data);
}
static void qmi_client_loc_register_events(QmiClientLoc *c,GObject *i,guint t,GCancellable *x,GAsyncReadyCallback cb,gpointer data) {
    if (GPOINTER_TO_UINT(g_object_get_data(i,"mask"))) {
        registrations++;
        registered_afw = GPOINTER_TO_INT(g_object_get_data(i,"type")) == QMI_LOC_CLIENT_TYPE_AFW;
    } else {
        unregistrations++;
        registered_afw = FALSE;
    }
    complete_async(G_OBJECT(c),cb,data);
}
static void pds_gps_service_state_start_ready(void) { g_assert_not_reached(); }
static void qmi_client_pds_set_gps_service_state(QmiClientPds *c,GObject *i,guint t,GCancellable *x,GAsyncReadyCallback cb,gpointer data) { g_assert_not_reached(); }
'''
suffix = r'''
static void ready(GObject *s,GAsyncResult *r,gpointer data) {
    GError *error=NULL;
    gboolean success=g_task_propagate_boolean(G_TASK(r),&error);
    if (g_str_has_prefix(scenario,"fail-")) {
        g_assert_false(success);
        g_assert_error(error,G_IO_ERROR,G_IO_ERROR_FAILED);
        g_clear_error(&error);
    } else {
        g_assert_true(success);
        g_assert_no_error(error);
    }
    completed=TRUE;
    g_main_loop_quit(loop);
}
int main(int argc,char **argv) {
    MMSharedQmi *self=g_object_new(G_TYPE_OBJECT,NULL);
    client=g_object_new(G_TYPE_OBJECT,NULL);
    g_object_weak_ref(self,weak_finalized,NULL);g_object_weak_ref(client,weak_finalized,NULL);
    loop=g_main_loop_new(NULL,FALSE);
    scenario=argc==1?"afw":argv[1];
    priv.loc_application_client=g_strcmp0(scenario,"generic")!=0;
    start_gps_engine(self,ready,NULL);
    g_main_loop_run(loop);
    g_assert_true(completed);
    g_assert_cmpuint(starts,==,!g_str_has_prefix(scenario,"fail-register"));
    g_assert_cmpuint(registrations,==,1);
    if (g_str_has_prefix(scenario,"fail-")) {
        g_assert_cmpuint(unregistrations,==,1);
        g_assert_false(registered_afw);
        if (g_str_has_prefix(scenario,"fail-start-stop")) {
            g_assert_nonnull(priv.loc_client);
            scenario="recovered";
            completed=FALSE;
            start_gps_engine(self,ready,NULL);
            g_main_loop_run(loop);
            g_assert_true(completed);
            g_assert_cmpuint(stops,==,2);
            g_assert_cmpuint(starts,==,2);
            g_assert_cmpuint(registrations,==,2);
            g_assert_nonnull(priv.loc_client);
            g_clear_object(&priv.loc_client);
        } else {
            g_assert_null(priv.loc_client);
            g_assert_cmpuint(priv.loc_location_nmea_indication_id,==,0);
            if (!g_strcmp0(scenario,"fail-start"))
                g_assert_cmpuint(stops,==,1);
        }
    } else {
        g_assert_nonnull(priv.loc_client);
        g_clear_object(&priv.loc_client);
    }
    g_object_unref(client);
    g_object_unref(self);
    g_main_loop_unref(loop);
    g_assert_cmpuint(finalized,==,2);
    g_print("%s sequence passed\n",scenario);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-gnss-sequence-', dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root=Path(directory)
    (root/'test.c').write_text(prefix + region + suffix)
    cflags=os.environ.get('GNSS_TEST_CFLAGS','').split()
    libs=os.environ.get('GNSS_TEST_LIBS','').split()
    if not cflags:
        cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
        libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
    subprocess.run(['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(root/'test.c'),*libs,'-o',str(root/'test')],check=True)
    subprocess.run([str(root/'test'),'generic'],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
    subprocess.run([str(root/'test')],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
    subprocess.run([str(root/'test'),'fail-start'],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
    subprocess.run([str(root/'test'),'fail-register'],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
    subprocess.run([str(root/'test'),'fail-start-stop'],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
    for case in ['fail-start-protocol','fail-register-protocol','fail-start-unregister','fail-start-stop-protocol']:
        subprocess.run([str(root/'test'),case],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
