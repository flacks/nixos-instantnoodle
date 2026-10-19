#!/usr/bin/env python3
"""Exercise actual Location.Setup callbacks with two overlapping requests."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
s=(Path(sys.argv[1])/'src/mm-iface-modem-location.c').read_text()
b=s.index('} HandleSetupContext;')
a=s.rfind('typedef struct {',0,b)
b=s.index('/*****************************************************************************/',b)
region=s[a:b]
prefix=r'''
#include <gio/gio.h>
typedef GObject MmGdbusModemLocation;
typedef GObject MMIfaceModemLocation;
typedef GObject MMBaseModem;
typedef guint MMModemLocationSource;
typedef int MMModemState;
#define MM_BASE_MODEM(s) ((MMBaseModem *)(s))
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_UNSUPPORTED G_IO_ERROR_NOT_SUPPORTED
#define MM_CORE_ERROR_WRONG_STATE G_IO_ERROR_FAILED
#define MM_MODEM_LOCATION_SOURCE_NONE 0
#define MM_MODEM_LOCATION_SOURCE_3GPP_LAC_CI 1
#define MM_MODEM_LOCATION_SOURCE_GPS_NMEA 2
#define MM_MODEM_LOCATION_SOURCE_CDMA_BS 8
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSA 16
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSB 32
#define MM_MODEM_STATE_UNKNOWN 0
#define MM_MODEM_STATE_ENABLED 6
#define MM_IFACE_MODEM_STATE "state"
#define MM_AUTHORIZATION_DEVICE_CONTROL "control"
#define MM_BASE_MODEM_OPERATION_PRIORITY_DEFAULT 0
#define mm_obj_dbg(...) ((void)0)
#define mm_obj_info(...) ((void)0)
#define g_object_get(self,name,out,...) (*(out)=MM_MODEM_STATE_ENABLED)
typedef struct { gpointer location_3gpp,location_gps_nmea,location_gps_raw,location_cdma_bs; } LocationContext;
static LocationContext location;
static guint active, completed, invocations, unlocks, max_active, errors, auth_calls, finalized;
static const gchar *mode;
static void weak_finalized(gpointer data,GObject *obj) { finalized++; }
static gssize current_id=-1,next_id;
static GQueue pending=G_QUEUE_INIT;
static GTask *gathering;
static LocationContext *get_location_context(MMIfaceModemLocation *s) { return &location; }
static guint mm_gdbus_modem_location_get_capabilities(GObject *s) { return !g_strcmp0(mode,"unsupported")?0:63; }
static gchar *mm_modem_location_source_build_string_from_mask(guint n) { return g_strdup("gps"); }
static gboolean mm_gdbus_modem_location_get_signals_location(GObject *s) { return FALSE; }
static void mm_gdbus_modem_location_set_signals_location(GObject *s,gboolean v) {}
static gpointer mm_gdbus_modem_location_get_location(GObject *s) { return NULL; }
static gpointer build_location_dictionary(gpointer a,gpointer b,gpointer c,gpointer d,gpointer e) { return NULL; }
static void mm_gdbus_modem_location_set_location(GObject *s,gpointer d) {}
static void mm_dbus_method_invocation_take_error(GDBusMethodInvocation *i,GError *e) { errors++;g_error_free(e); }
static void mm_dbus_method_invocation_return_error(GDBusMethodInvocation *i,GQuark d,gint c,const gchar *f,...) { errors++; }
static void mm_gdbus_modem_location_complete_setup(GObject *s,GDBusMethodInvocation *i) { completed++; }
static void mm_base_modem_authorize(MMBaseModem *s,GDBusMethodInvocation *i,const gchar *permission,GAsyncReadyCallback cb,gpointer data) {
    GTask *t=g_task_new(s,NULL,cb,data);
    g_task_return_boolean(t,TRUE);
    g_object_unref(t);
}
static gboolean mm_base_modem_authorize_finish(MMBaseModem *s,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
static void grant_next(void) {
    if (current_id<0 && !g_queue_is_empty(&pending)) {
        GTask *t=g_queue_pop_head(&pending);
        current_id=++next_id;
        g_task_return_int(t,current_id);
        g_object_unref(t);
    }
}
static void mm_base_modem_authorize_and_operation_lock(MMBaseModem *s,GDBusMethodInvocation *i,const gchar *permission,gint priority,const gchar *description,GAsyncReadyCallback cb,gpointer data) {
    if (!g_strcmp0(mode,"auth-failure") && ++auth_calls==1) { GTask *t=g_task_new(s,NULL,cb,data);g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_PERMISSION_DENIED,"denied");g_object_unref(t);return; }
    g_queue_push_tail(&pending,g_task_new(s,NULL,cb,data));
    grant_next();
}
static gssize mm_base_modem_authorize_and_operation_lock_finish(MMBaseModem *s,GAsyncResult *r,GError **e) { return g_task_propagate_int(G_TASK(r),e); }
static void mm_base_modem_operation_unlock(MMBaseModem *s,gssize id) {
    g_assert_cmpint(id,==,current_id);
    current_id=-1;
    unlocks++;
    grant_next();
}
static void setup_gathering(MMIfaceModemLocation *s,guint sources,GAsyncReadyCallback cb,gpointer data) {
    active++; invocations++;
    max_active=MAX(max_active,active);
    g_assert_cmpuint(active,==,1);
    g_assert_null(gathering);
    gathering=g_task_new(s,NULL,cb,data);
}
static gboolean setup_gathering_finish(MMIfaceModemLocation *s,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
'''
suffix=r'''
int main(int argc,char **argv) {
    mode=argc>1?argv[1]:"success";
    GObject *s=g_object_new(G_TYPE_OBJECT,NULL), *sk=g_object_new(G_TYPE_OBJECT,NULL), *i=g_object_new(G_TYPE_OBJECT,NULL);
    g_object_weak_ref(s,weak_finalized,NULL);g_object_weak_ref(sk,weak_finalized,NULL);g_object_weak_ref(i,weak_finalized,NULL);
    handle_setup(sk,(GDBusMethodInvocation *)i,MM_MODEM_LOCATION_SOURCE_GPS_NMEA,FALSE,s);
    handle_setup(sk,(GDBusMethodInvocation *)i,MM_MODEM_LOCATION_SOURCE_NONE,FALSE,s);
    while (g_main_context_iteration(NULL,FALSE)) {}
    g_assert_cmpuint(invocations,==,1);
    for (guint n=0;n<((!g_strcmp0(mode,"auth-failure") || !g_strcmp0(mode,"unsupported"))?1:2);n++) {
        g_assert_nonnull(gathering);
        GTask *t=g_steal_pointer(&gathering);
        active--;
        if (!g_strcmp0(mode,"gathering-failure") && n==0) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"gathering failed"); else g_task_return_boolean(t,TRUE);
        g_object_unref(t);
        while (g_main_context_iteration(NULL,FALSE)) {}
    }
    g_assert_cmpuint(completed+errors,==,2);
    g_assert_cmpuint(errors,==,g_strcmp0(mode,"success")!=0);
    g_assert_cmpuint(unlocks,==,!g_strcmp0(mode,"auth-failure")?1:2);
    g_assert_cmpuint(max_active,==,1);
    g_assert_true(g_queue_is_empty(&pending));
    g_assert_cmpint(current_id,==,-1);
    g_object_unref(i);g_object_unref(sk);g_object_unref(s);
    g_assert_cmpuint(finalized,==,3);
    g_print("Location.Setup %s: serialization, terminal replies, locks and object refs passed\n",mode);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-location-serialization-',dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root=Path(directory);(root/'test.c').write_text(prefix+region+suffix)
    cflags=os.environ.get('GNSS_TEST_CFLAGS','').split();libs=os.environ.get('GNSS_TEST_LIBS','').split()
    if not cflags:
        cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
        libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
    subprocess.run(['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(root/'test.c'),*libs,'-o',str(root/'test')],check=True)
    for mode in ['success','auth-failure','unsupported','gathering-failure']:
        subprocess.run([str(root/'test'),mode],check=True,timeout=5,env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
