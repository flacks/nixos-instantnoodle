#!/usr/bin/env python3
"""Exercise the actual LOC lock transactions, including indication/response races."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / 'src/mm-loc-engine-lock.c').read_text()
start = source.index('/* LOC engine lock transactions */')
end = source.index('/* End LOC engine lock transactions */', start)
region = (Path(sys.argv[1]) / 'src/mm-loc-engine-lock.h').read_text().replace('#include <libqmi-glib.h>', '') + source[start:end]
prefix = r'''
#include <gio/gio.h>
typedef GObject QmiClientLoc;
#define QMI_CLIENT_LOC(x) ((QmiClientLoc *)(x))
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define MM_CORE_ERROR_ABORTED G_IO_ERROR_TIMED_OUT
#define QMI_CORE_ERROR G_IO_ERROR
#define QMI_CORE_ERROR_TLV_NOT_FOUND G_IO_ERROR_NOT_FOUND
#define QMI_LOC_LOCK_CLIENT_AFW 1
#define QMI_LOC_LOCK_CLIENT_NFW 2
#define QMI_LOC_LOCK_TYPE_NONE 1
#define QMI_LOC_LOCK_TYPE_MI 2
#define QMI_LOC_LOCK_TYPE_MT 3
#define QMI_LOC_LOCK_TYPE_ALL 4
typedef guint QmiLocLockType;
typedef guint QmiLocIndicationStatus;
typedef struct {
    gboolean status_present, modern_present, legacy_present;
    guint status, legacy;
    guint64 mask;
} Message;
typedef Message QmiMessageLocSetEngineLockInput;
typedef Message QmiMessageLocSetEngineLockOutput;
typedef Message QmiMessageLocGetEngineLockOutput;
typedef Message QmiIndicationLocGetEngineLockOutput;
typedef Message QmiIndicationLocSetEngineLockOutput;
static GTask *request;
static gboolean is_set, reply_failure, protocol_failure;
static guint finalizations, completions, queries, sets;
static guint64 sent_mask;
static guint sent_legacy;
static gboolean sent_modern;
static const gchar *scenario;
static void finalized(gpointer p,GObject *o) { finalizations++; }
static gboolean fail(GError **error) {
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"injected error");
    return FALSE;
}
static gboolean mm_error_from_qmi_loc_indication_status(guint status,GError **error) { return !status || fail(error); }
#define OUTPUT(name) \
static void qmi_message_loc_##name##_output_unref(Message *o) { g_free(o); } \
static Message *qmi_client_loc_##name##_finish(QmiClientLoc *c,GAsyncResult *r,GError **error) { \
    if (reply_failure) { fail(error); return NULL; } \
    return g_new0(Message,1); \
} \
static gboolean qmi_message_loc_##name##_output_get_result(Message *o,GError **error) { return !protocol_failure || fail(error); } \
static gboolean qmi_indication_loc_##name##_output_get_indication_status(Message *o,guint *v,GError **error) { \
    if (!o->status_present) return fail(error); *v=o->status; return TRUE; \
}
OUTPUT(get_engine_lock)
OUTPUT(set_engine_lock)
static gboolean qmi_indication_loc_get_engine_lock_output_get_lock_clients(Message *o,guint64 *v,GError **error) {
    if (!o->modern_present) { g_set_error_literal(error,QMI_CORE_ERROR,QMI_CORE_ERROR_TLV_NOT_FOUND,"absent"); return FALSE; }
    *v=o->mask; return TRUE;
}
static gboolean qmi_indication_loc_get_engine_lock_output_get_lock_type(Message *o,guint *v,GError **error) {
    if (!o->legacy_present) return fail(error); *v=o->legacy; return TRUE;
}
static Message *qmi_message_loc_set_engine_lock_input_new(void) { return g_new0(Message,1); }
static void qmi_message_loc_set_engine_lock_input_unref(Message *o) { g_free(o); }
static gboolean qmi_message_loc_set_engine_lock_input_set_lock_type(Message *o,guint v,GError **e) { o->legacy=v; return TRUE; }
static gboolean qmi_message_loc_set_engine_lock_input_set_lock_clients(Message *o,guint64 v,GError **e) { o->mask=v;o->modern_present=TRUE;return TRUE; }
static void qmi_client_loc_get_engine_lock(QmiClientLoc *c,gpointer input,guint timeout,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {
    g_assert_null(request);queries++;is_set=FALSE;request=g_task_new(c,NULL,cb,data);
}
static void qmi_client_loc_set_engine_lock(QmiClientLoc *c,Message *input,guint timeout,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {
    g_assert_null(request);sets++;is_set=TRUE;
    sent_mask=input->mask;sent_legacy=input->legacy;sent_modern=input->modern_present;
    request=g_task_new(c,NULL,cb,data);
}
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
static void response(void) {
    GTask *t=g_steal_pointer(&request);g_assert_nonnull(t);
    g_task_return_boolean(t,TRUE);g_object_unref(t);drain();
}
/* Keep production's real timer callback and ownership, shorten only its delay. */
static guint timer(guint seconds,GSourceFunc cb,gpointer data) { return g_timeout_add(20,cb,data); }
#define g_timeout_add_seconds timer
'''
suffix = r'''
static void ready(QmiClientLoc *c,GAsyncResult *res,gpointer data) {
    GError *error=NULL;
    LocEngineLock *lock=loc_engine_lock_finish(c,res,&error);
    gboolean expected_error=g_str_has_prefix(scenario,"fail-");
    completions++;
    g_assert_cmpuint(completions,==,1);
    if(expected_error) { g_assert_null(lock);g_assert_nonnull(error);g_clear_error(&error);return; }
    g_assert_no_error(error);g_assert_nonnull(lock);
    if (!is_set) {
        gboolean legacy=g_str_has_prefix(scenario,"legacy-");
        guint64 expected=legacy?g_ascii_strtoull(scenario+7,NULL,10)-1:((G_GUINT64_CONSTANT(1)<<40)|3);
        g_assert_cmpuint(lock->clients,==,expected);
        g_assert_cmpint(lock->extended,==,!legacy);
    }
    g_free(lock);
}
static guint old_done,fresh_done;
static void isolated_ready(QmiClientLoc *c,GAsyncResult *res,gpointer data) {
    GError *e=NULL;LocEngineLock *lock=loc_engine_lock_finish(c,res,&e);
    if(data) {
        g_assert_no_error(e);g_assert_nonnull(lock);
        g_assert_true(lock->extended);g_assert_cmpuint(lock->clients,==,((G_GUINT64_CONSTANT(1)<<40)|3));
        fresh_done++;
    } else { g_assert_null(lock);g_assert_nonnull(e);old_done++; }
    g_free(lock);g_clear_error(&e);
}
int main(int argc,char **argv) {
    scenario=argv[1];
    GObject *client=g_object_new(G_TYPE_OBJECT,NULL);
    g_object_weak_ref(client,finalized,NULL);
    g_signal_new("get-engine-lock",G_TYPE_OBJECT,G_SIGNAL_RUN_LAST,0,NULL,NULL,NULL,G_TYPE_NONE,1,G_TYPE_POINTER);
    g_signal_new("set-engine-lock",G_TYPE_OBJECT,G_SIGNAL_RUN_LAST,0,NULL,NULL,NULL,G_TYPE_NONE,1,G_TYPE_POINTER);
    if(!g_strcmp0(scenario,"fresh-client-late-reply")) {
        Message late={.status_present=TRUE,.modern_present=TRUE,.mask=2};
        Message fresh={.status_present=TRUE,.modern_present=TRUE,.mask=(G_GUINT64_CONSTANT(1)<<40)|3};
        loc_engine_lock_get((QmiClientLoc *)client,(GAsyncReadyCallback)isolated_ready,NULL);
        GTask *old_request=g_steal_pointer(&request);
        g_usleep(30000);drain();g_assert_cmpuint(old_done,==,1);
        GObject *other=g_object_new(G_TYPE_OBJECT,NULL);g_object_weak_ref(other,finalized,NULL);
        loc_engine_lock_get((QmiClientLoc *)other,(GAsyncReadyCallback)isolated_ready,GINT_TO_POINTER(1));
        g_signal_emit_by_name(client,"get-engine-lock",&late);drain();
        g_task_return_boolean(old_request,TRUE);g_object_unref(old_request);drain();
        g_assert_cmpuint(old_done,==,1);g_assert_cmpuint(fresh_done,==,0);
        response();g_assert_cmpuint(fresh_done,==,0);
        g_signal_emit_by_name(client,"get-engine-lock",&late);drain();g_assert_cmpuint(fresh_done,==,0);
        g_signal_emit_by_name(other,"get-engine-lock",&fresh);drain();g_assert_cmpuint(fresh_done,==,1);
        g_signal_emit_by_name(client,"get-engine-lock",&late);drain();
        g_object_unref(other);g_object_unref(client);drain();
        g_assert_cmpuint(finalizations,==,2);g_assert_cmpuint(old_done,==,1);g_assert_cmpuint(fresh_done,==,1);
        g_print("fresh-client-late-reply: old response and indication cannot satisfy the new transaction\n");return 0;
    }
    Message indication={.status_present=TRUE,.modern_present=TRUE,.legacy_present=TRUE,.legacy=4,.mask=(G_GUINT64_CONSTANT(1)<<40)|3};
    reply_failure=!g_strcmp0(scenario,"fail-transport");
    protocol_failure=!g_strcmp0(scenario,"fail-protocol");
    if(g_str_has_prefix(scenario,"legacy-")) { indication.modern_present=FALSE;indication.legacy=g_ascii_strtoull(scenario+7,NULL,10); }
    if(!g_strcmp0(scenario,"fail-missing-lock")) { indication.modern_present=FALSE;indication.legacy_present=FALSE; }
    if(!g_strcmp0(scenario,"fail-unknown-legacy")) { indication.modern_present=FALSE;indication.legacy=99; }
    if(!g_strcmp0(scenario,"fail-status")) indication.status=1;
    if(!g_strcmp0(scenario,"fail-missing-status")) indication.status_present=FALSE;
    if(g_str_has_prefix(scenario,"set-")) {
        LocEngineLock lock={.clients=(G_GUINT64_CONSTANT(1)<<40)|2,.extended=TRUE};
        if(!g_strcmp0(scenario,"set-legacy")) { lock.clients=2;lock.extended=FALSE; }
        if(g_str_has_prefix(scenario,"set-basic-")) lock.clients=g_ascii_strtoull(scenario+10,NULL,10);
        loc_engine_lock_set((QmiClientLoc *)client,&lock,(GAsyncReadyCallback)ready,NULL);
        g_assert_cmpuint(sent_legacy,==,(lock.clients & 3)+1);
        g_assert_cmpint(sent_modern,==,lock.extended && (lock.clients & ~(guint64)3));
        if(sent_modern) g_assert_cmpuint(sent_mask,==,lock.clients);
    } else loc_engine_lock_get((QmiClientLoc *)client,(GAsyncReadyCallback)ready,NULL);
    const gchar *signal=is_set?"set-engine-lock":"get-engine-lock";
    gboolean timeout=g_str_has_prefix(scenario,"fail-timeout");
    gboolean early=!g_strcmp0(scenario,"early") || !g_strcmp0(scenario,"set-early") || reply_failure || protocol_failure;
    if(early) {
        g_signal_emit_by_name(client,signal,&indication);drain();g_assert_cmpuint(completions,==,0);
        response();
    } else if(!g_strcmp0(scenario,"fail-timeout-response")) {
        g_usleep(30000);drain();g_assert_cmpuint(completions,==,1);
        response();
    } else {
        response();g_assert_cmpuint(completions,==,0);
        if(!timeout) { g_signal_emit_by_name(client,signal,&indication);drain(); }
        else { g_usleep(30000);drain(); }
    }
    g_assert_cmpuint(completions,==,1);
    g_signal_emit_by_name(client,signal,&indication);drain();
    g_usleep(30000);drain();g_assert_cmpuint(completions,==,1);
    g_assert_cmpuint(queries+sets,==,1);
    g_object_unref(client);drain();g_assert_cmpuint(finalizations,==,1);
    g_print("%s: result, single completion and cleanup passed\n",scenario);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-lock-',dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root=Path(directory)
    (root/'test.c').write_text(prefix+region+suffix)
    cflags=os.environ.get('GNSS_TEST_CFLAGS','').split()
    libs=os.environ.get('GNSS_TEST_LIBS','').split()
    if not cflags:
        cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
        libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
    subprocess.run(['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(root/'test.c'),*libs,'-o',str(root/'test')],check=True)
    cases=['fresh-client-late-reply','early','late','legacy-1','legacy-2','legacy-3','legacy-4','set-early','set-late','set-legacy','set-basic-0','set-basic-1','set-basic-2','set-basic-3','fail-transport','fail-protocol','fail-status','fail-missing-status','fail-missing-lock','fail-unknown-legacy','fail-timeout-indication','fail-timeout-response']
    for case in cases:
        subprocess.run([str(root/'test'),case],check=True,timeout=5,env={**os.environ,'G_DEBUG':'fatal-warnings'})
