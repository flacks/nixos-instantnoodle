#!/usr/bin/env python3
"""Test session lock ownership against a stateful, asynchronous firmware boundary."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
s=(Path(sys.argv[1])/'src/mm-shared-qmi.c').read_text()
a=s.index('/* LOC session policy */')
b=s.index('/* End LOC session policy */',a)
region=s[a:b]
restore_source=(Path(sys.argv[1])/'src/mm-loc-policy-restore.c').read_text()
region=restore_source[restore_source.index('/* LOC restore-only policy */'):restore_source.index('/* End LOC restore-only policy */')]+region
prefix=r'''
#include <gio/gio.h>
typedef GObject MMSharedQmi;
typedef GObject QmiClient;
typedef GObject QmiClientLoc;
#define MM_IFACE_MODEM_LOCATION(s) (s)
#define MM_MODEM_LOCATION_SOURCE_GPS_RAW 2
#define MM_MODEM_LOCATION_SOURCE_GPS_NMEA 1
typedef guint MMModemLocationSource;
static void mm_iface_modem_location_gathering_stopped(GObject *s,guint sources) {}
static void mm_iface_modem_location_gathering_started(GObject *s,guint sources) {}
typedef GObject MmGdbusModemLocation;
#define MM_IFACE_MODEM_LOCATION_DBUS_SKELETON "location"
#define g_object_get(s,p,out,end) (*(out)=g_object_ref(s))
static guint mm_gdbus_modem_location_get_enabled(GObject *s) { return 1; }
#define MM_SHARED_QMI(s) ((MMSharedQmi *)(s))
#define QMI_CLIENT_LOC(s) ((QmiClientLoc *)(s))
#define QMI_CLIENT(s) ((QmiClient *)(s))
#define QMI_SERVICE_LOC 16
#define MM_PORT_QMI_FLAG_DEFAULT 0
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define MM_CORE_ERROR_ABORTED G_IO_ERROR_CANCELLED
#define QMI_LOC_LOCK_CLIENT_AFW 1
#define QMI_LOC_CLIENT_TYPE_AFW 1
typedef struct { guint64 clients; gboolean extended; } LocEngineLock;
typedef struct { gchar *nonce; } MMLocPolicyLease;
typedef struct {
    gboolean loc_application_client,loc_afw_restore,loc_tearing_down,loc_policy_uncertain,loc_session_active;
    guint enabled_sources;
    QmiClientLoc *loc_policy_client;
    QmiClientLoc *loc_policy_recovery_client;
    gboolean loc_policy_recovery_attempted;
    QmiClient *loc_client;
    MMLocPolicyLease *loc_policy_lease;
} Private;
static Private priv;
static MMLocPolicyLease journal;
static QmiClientLoc *client;
static guint64 mask;
static guint queries,sets,starts,stops,unregisters,finalized;
static const gchar *scenario;
static gboolean result;
static guint completed;

typedef struct {
    void (*allocate_location_policy_client)(MMSharedQmi *,GAsyncReadyCallback,gpointer);
    QmiClient *(*allocate_location_policy_client_finish)(MMSharedQmi *,GAsyncResult *,GError **);
} SharedIface;
static SharedIface shared_iface;
#define MM_SHARED_QMI_GET_INTERFACE(s) (&shared_iface)
static QmiClientLoc *recovery_client;
static guint allocations;
static gboolean hold_allocate;
static GTask *pending_allocate;
static void finish_allocate(void) {
    GTask *t=g_steal_pointer(&pending_allocate);
    if(!g_strcmp0(scenario,"allocation-failure"))
        g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"allocation failed");
    else if(!g_strcmp0(scenario,"reused-client"))
        g_task_return_pointer(t,g_object_ref(client),g_object_unref);
    else {
        g_assert_null(recovery_client);
        recovery_client=g_object_new(G_TYPE_OBJECT,NULL);
        g_task_return_pointer(t,g_object_ref(recovery_client),g_object_unref);
    }
    g_object_unref(t);
}
static void allocate_policy(MMSharedQmi *s,GAsyncReadyCallback cb,gpointer data) {
    allocations++;g_assert_null(pending_allocate);
    pending_allocate=g_task_new(s,NULL,cb,data);
    if(!hold_allocate) finish_allocate();
}
static QmiClient *allocate_policy_finish(MMSharedQmi *s,GAsyncResult *r,GError **e) {
    return g_task_propagate_pointer(G_TASK(r),e);
}
static Private *get_private(MMSharedQmi *s) { return &priv; }
static gboolean loc_policy_lease_ensure(MMSharedQmi *s,GError **error) {
    if(!g_strcmp0(scenario,"invalid-identity")) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"missing identity");return FALSE;
    }
    if(!priv.loc_policy_lease) {
        priv.loc_policy_lease=&journal;
        priv.loc_afw_restore=journal.nonce!=NULL;
    }
    return TRUE;
}
static const gchar *mm_loc_policy_lease_get_nonce(MMLocPolicyLease *lease) { return lease->nonce; }
static gboolean mm_loc_policy_lease_begin(MMLocPolicyLease *lease,GError **error) {
    g_assert_null(lease->nonce);
    if(g_strcmp0(scenario,"fail-journal-write")) lease->nonce=g_strdup("owned lease");
    if(g_str_has_prefix(scenario,"fail-journal")) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"persistence failed");return FALSE;
    }
    return TRUE;
}
static gboolean mm_loc_policy_lease_retire(MMLocPolicyLease *lease,const gchar *nonce,GError **error) {
    g_assert_true(mask&1);g_assert_nonnull(nonce);g_assert_cmpstr(nonce,==,lease->nonce);
    if(!g_strcmp0(scenario,"fail-retirement")) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"retirement failed");return FALSE;
    }
    g_clear_pointer(&lease->nonce,g_free);return TRUE;
}
static void final(gpointer p,GObject *o) { finalized++; }
static QmiClient *mm_shared_qmi_peek_client(MMSharedQmi *s,int service,int flags,GError **error) { return client; }
static void return_result(GTask *t,gboolean failure) {
    if(failure) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"injected failure");
    else g_task_return_boolean(t,TRUE);
    g_object_unref(t);
}
static LocEngineLock *loc_engine_lock_finish(QmiClientLoc *c,GAsyncResult *res,GError **error) { return g_task_propagate_pointer(G_TASK(res),error); }
static void loc_engine_lock_get(QmiClientLoc *c,GAsyncReadyCallback cb,gpointer data) {
    GTask *t=g_task_new(c,NULL,cb,data);queries++;
    if((!g_strcmp0(scenario,"fail-query") && queries==1) || (!g_strcmp0(scenario,"fail-verify-query") && queries==2) || (!g_strcmp0(scenario,"fail-restore-query") && queries==3)) { return_result(t,TRUE);return; }
    LocEngineLock *lock=g_new(LocEngineLock,1);lock->clients=mask;lock->extended=g_strcmp0(scenario,"missing-modern")!=0;
    g_task_return_pointer(t,lock,g_free);g_object_unref(t);
}
static void loc_engine_lock_set(QmiClientLoc *c,const LocEngineLock *lock,GAsyncReadyCallback cb,gpointer data) {
    /* Firmware must not be permitted before a restoration record exists. */
    g_assert_nonnull(journal.nonce);
    GTask *t=g_task_new(c,NULL,cb,data);sets++;
    gboolean fail=(!g_strcmp0(scenario,"fail-unlock") && sets==1) || (!g_strcmp0(scenario,"fail-restore") && sets==2);
    /* Model a lost response to an applied write, not merely a rejected write. */
    if(g_strcmp0(scenario,"fail-no-effect") || sets!=1) mask=lock->clients;
    if(!g_strcmp0(scenario,"teardown-during-unlock")) priv.loc_tearing_down=TRUE;
    if(fail) { return_result(t,TRUE);return; }
    LocEngineLock *out=g_new(LocEngineLock,1);*out=*lock;
    g_task_return_pointer(t,out,g_free);g_object_unref(t);
}
static void start_gps_engine_raw(MMSharedQmi *s,GAsyncReadyCallback cb,gpointer data) {
    starts++;g_assert_false(mask&1);g_assert_false(priv.loc_tearing_down);
    g_assert_null(priv.loc_client);priv.loc_client=g_object_ref(client);
    GTask *t=g_task_new(s,NULL,cb,data);
    if(!g_strcmp0(scenario,"fail-start")) g_clear_object(&priv.loc_client);
    return_result(t,!g_strcmp0(scenario,"fail-start"));
}
static void stop_gps_engine_raw(MMSharedQmi *s,GAsyncReadyCallback cb,gpointer data) {
    stops++;GTask *t=g_task_new(s,NULL,cb,data);
    if(!g_strcmp0(scenario,"fail-stop")) { return_result(t,TRUE);return; }
    g_clear_object(&priv.loc_client);return_result(t,FALSE);
}
static gboolean start_gps_engine_finish(MMSharedQmi *s,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
static gboolean stop_gps_engine_finish(MMSharedQmi *s,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
typedef GObject QmiMessageLocRegisterEventsInput;
typedef GObject QmiMessageLocRegisterEventsOutput;
static GObject *qmi_message_loc_register_events_input_new(void) { return g_object_new(G_TYPE_OBJECT,NULL); }
#define qmi_message_loc_register_events_input_unref g_object_unref
#define qmi_message_loc_register_events_output_unref g_object_unref
#define qmi_message_loc_register_events_input_set_event_registration_mask(i,v,e) g_assert_cmpuint(v,==,0)
#define qmi_message_loc_register_events_input_set_client_type(i,v,e) g_assert_cmpuint(v,==,1)
static void qmi_client_loc_register_events(QmiClientLoc *c,GObject *i,guint timeout,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {
    unregisters++;return_result(g_task_new(c,NULL,cb,data),FALSE);
}
static GObject *qmi_client_loc_register_events_finish(QmiClientLoc *c,GAsyncResult *r,GError **e) {
    return g_task_propagate_boolean(G_TASK(r),e)?g_object_new(G_TYPE_OBJECT,NULL):NULL;
}
static gboolean qmi_message_loc_register_events_output_get_result(GObject *o,GError **e) { return TRUE; }
'''
suffix=r'''
static void ready(MMSharedQmi *s,GAsyncResult *res,gpointer data) {
    GError *error=NULL;result=g_task_propagate_boolean(G_TASK(res),&error);
    if(!result) g_assert_nonnull(error);
    g_clear_error(&error);completed++;
}
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
int main(int argc,char **argv) {
    scenario=argv[1];mask=(G_GUINT64_CONSTANT(1)<<40)|3;
    if(!g_strcmp0(scenario,"already-open")) mask&=~G_GUINT64_CONSTANT(1);
    guint64 original=mask;
    MMSharedQmi *self=g_object_new(G_TYPE_OBJECT,NULL);
    client=g_object_new(G_TYPE_OBJECT,NULL);priv.loc_application_client=TRUE;
    g_object_weak_ref(self,final,NULL);g_object_weak_ref(client,final,NULL);
    if(g_str_has_prefix(scenario,"recover-")) {
        gboolean replacement=!g_strcmp0(scenario,"recover-ambiguous");
        journal.nonce=g_strdup("previous process lease");
        if(g_strcmp0(scenario,"recover-locked")) mask&=~G_GUINT64_CONSTANT(1);
        if(replacement) scenario="fail-query";
        loc_policy_reconcile(self,(GAsyncReadyCallback)ready,NULL);drain();
        if(replacement) {
            g_assert_false(result);g_assert_true(priv.loc_policy_uncertain);
            g_assert_nonnull(journal.nonce);g_assert_cmpuint(sets,==,0);
            /* Dispose the failed object and create genuinely fresh objects;
             * the filesystem boundary is separately tested with process death. */
            g_object_unref(self);g_object_unref(client);
            priv=(Private){.loc_application_client=TRUE};
            self=g_object_new(G_TYPE_OBJECT,NULL);client=g_object_new(G_TYPE_OBJECT,NULL);
            g_object_weak_ref(self,final,NULL);g_object_weak_ref(client,final,NULL);
            scenario="recovered";
            loc_policy_reconcile(self,(GAsyncReadyCallback)ready,NULL);drain();
        }
        g_assert_true(result);g_assert_null(journal.nonce);g_assert_false(priv.loc_afw_restore);
        g_assert_cmpuint(mask,==,original);g_assert_cmpuint(starts,==,0);
        g_assert_cmpuint(sets,==,!g_strcmp0(scenario,"recover-locked")?0:1);
        g_object_unref(self);g_object_unref(client);drain();
        g_assert_cmpuint(finalized,==,replacement?4:2);
        g_print("%s: prior intent reconciled without a GPS request\n",argv[1]);
        return 0;
    }
    start_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();
    g_assert_cmpuint(completed,==,1);
    gboolean start_fail=!g_strcmp0(scenario,"fail-start") || !g_strcmp0(scenario,"fail-unlock") || !g_strcmp0(scenario,"fail-query") || !g_strcmp0(scenario,"teardown-during-unlock") || !g_strcmp0(scenario,"missing-modern") || !g_strcmp0(scenario,"fail-no-effect") || !g_strcmp0(scenario,"fail-verify-query") || !g_strcmp0(scenario,"invalid-identity") || g_str_has_prefix(scenario,"fail-journal");
    g_assert_cmpint(result,==,!start_fail);
    if(!g_strcmp0(scenario,"fail-verify-query") || !g_strcmp0(scenario,"fail-restore-query")) {
        if(!g_strcmp0(scenario,"fail-restore-query")) {
            g_assert_true(result);
            stop_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_false(result);
        }
        g_assert_true(priv.loc_afw_restore);g_assert_true(priv.loc_policy_uncertain);
        g_assert_cmpuint(mask,==,original&~G_GUINT64_CONSTANT(1));
        guint prior_queries=queries,prior_sets=sets;
        start_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_false(result);
        g_assert_cmpuint(queries,==,prior_queries);g_assert_cmpuint(sets,==,prior_sets);
        /* Model final object disposal after reporting unresolved policy. */
        g_clear_object(&priv.loc_policy_client);g_clear_object(&priv.loc_client);
        g_assert_nonnull(journal.nonce);
    } else if(start_fail) {
        g_assert_cmpuint(mask,==,original);g_assert_false(priv.loc_afw_restore);
        g_assert_cmpuint(starts,==,!g_strcmp0(scenario,"fail-start"));
    } else {
        g_assert_cmpuint(mask,==,original&~G_GUINT64_CONSTANT(1));
        /* Another client changes NFW and an unknown high bit during our session. */
        mask^=(G_GUINT64_CONSTANT(1)<<41)|2;
        guint64 expected=mask|(original&1);
        stop_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();
        g_assert_cmpuint(completed,==,2);g_assert_cmpuint(mask,==,expected);
        gboolean stop_fail=!g_strcmp0(scenario,"fail-stop") || !g_strcmp0(scenario,"fail-restore") || !g_strcmp0(scenario,"fail-retirement");
        g_assert_cmpint(result,==,!stop_fail);
        if(stop_fail) {
            g_assert_cmpint(priv.loc_afw_restore,==,g_strcmp0(scenario,"fail-stop")!=0);
            scenario="recovery";
            /* Next start must clean up the retained engine/permission first. */
            start_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_true(result);
            stop_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_true(result);
            g_assert_cmpuint(mask,==,expected);
        }
        g_assert_false(priv.loc_afw_restore);g_assert_null(priv.loc_client);
        g_assert_cmpuint(unregisters,>=,1);
    }
    if(!g_strcmp0(scenario,"already-open")) g_assert_cmpuint(sets,==,0);
    if(!g_strcmp0(scenario,"invalid-identity") || g_str_has_prefix(scenario,"fail-journal")) g_assert_cmpuint(sets,==,0);
    if(!priv.loc_policy_uncertain) g_assert_null(journal.nonce);
    g_clear_pointer(&journal.nonce,g_free);
    g_assert_null(priv.loc_policy_client);
    g_object_unref(client);g_object_unref(self);drain();g_assert_cmpuint(finalized,==,2);
    g_print("%s: policy ownership, error cleanup and unrelated bits passed\n",argv[1]);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-policy-',dir=os.environ.get('NIX_BUILD_TOP','/dev/shm')) as directory:
    root=Path(directory);(root/'test.c').write_text(prefix+region+suffix)
    cflags=os.environ.get('GNSS_TEST_CFLAGS','').split();libs=os.environ.get('GNSS_TEST_LIBS','').split()
    if not cflags:
        cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
        libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
    subprocess.run(['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(root/'test.c'),*libs,'-o',str(root/'test')],check=True)
    for case in ['normal','fail-no-effect','fail-verify-query','fail-restore-query','missing-modern','already-open','fail-query','fail-unlock','fail-start','fail-stop','fail-restore','teardown-during-unlock','invalid-identity','fail-journal-write','fail-journal-sync','fail-retirement','recover-open','recover-locked','recover-ambiguous']:
        subprocess.run([str(root/'test'),case],check=True,timeout=5,env={**os.environ,'G_DEBUG':'fatal-warnings'})
