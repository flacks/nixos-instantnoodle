#!/usr/bin/env python3
"""Execute the real helper and journal with an asynchronous fake QRTR modem."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / "src"
helper = (source / "mm-gnss-restore.c").read_text()
# Only transport includes are replaced: compile the entire production main and
# all callbacks, plus the production filesystem journal and restore policy.
helper = "\n".join(line for line in helper.splitlines() if not line.startswith("#include"))
restore = (source / "mm-loc-policy-restore.c").read_text()
restore = "\n".join(line for line in restore.splitlines() if not line.startswith("#include"))
prefix = r'''
#include <gio/gio.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mm-loc-policy-lease.h"
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define QMI_LOC_LOCK_CLIENT_AFW 1
#define QMI_SERVICE_DMS 2
#define QMI_SERVICE_LOC 16
#define QMI_CID_NONE 0
#define QMI_DEVICE_OPEN_FLAGS_NONE 0
#define QMI_DEVICE_RELEASE_CLIENT_FLAGS_RELEASE_CID 1
#define QMI_CLIENT_LOC(p) (p)
#define QMI_CLIENT_DMS(p) (p)
#define QMI_CLIENT(p) (p)
typedef GObject QmiDevice;
typedef GObject QmiClient;
typedef GObject QmiClientLoc;
typedef GObject QmiClientDms;
typedef GObject QrtrBus;
typedef GObject QrtrNode;
typedef GObject QmiMessageDmsGetIdsOutput;
typedef struct { guint64 clients; gboolean extended; } LocEngineLock;
static const gchar *test_case;
static guint queries, sets, releases, closes, loc_allocations, opens, bus_requests;
static guint64 mask = (G_GUINT64_CONSTANT(1) << 40) | 2;
static gboolean is_case(const gchar *s) { return !g_strcmp0(test_case,s); }
static void reply(GObject *obj,GAsyncReadyCallback cb,gpointer data,gboolean success,gboolean pointer) {
    GTask *t=g_task_new(obj,NULL,cb,data);
    if(!success) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"fake transport failure");
    else if(pointer) g_task_return_pointer(t,g_object_new(G_TYPE_OBJECT,NULL),g_object_unref);
    else g_task_return_boolean(t,TRUE);
    g_object_unref(t);
}
static void qrtr_bus_new(guint timeout,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    bus_requests++;reply(NULL,cb,data,!is_case("bus-failure"),TRUE);
}
static QrtrBus *qrtr_bus_new_finish(GAsyncResult *r,GError **e) { return g_task_propagate_pointer(G_TASK(r),e); }
static GList *qrtr_bus_get_nodes(QrtrBus *b) {
    if(is_case("no-node")) return NULL;
    GList *list=g_list_append(NULL,g_object_new(G_TYPE_OBJECT,NULL));
    if(is_case("ambiguous-nodes")) list=g_list_append(list,g_object_new(G_TYPE_OBJECT,NULL));
    return list;
}
static gint qrtr_node_lookup_port(QrtrNode *n,guint service) {
    return is_case("missing-loc") && service==QMI_SERVICE_LOC ? -1 : 9;
}
static void qmi_device_new_from_node(QrtrNode *n,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    reply(NULL,cb,data,!is_case("device-failure"),TRUE);
}
static QmiDevice *qmi_device_new_from_node_finish(GAsyncResult *r,GError **e) { return g_task_propagate_pointer(G_TASK(r),e); }
static void qmi_device_open(QmiDevice *d,guint flags,guint timeout,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    g_assert_cmpuint(flags,==,0);opens++;reply(d,cb,data,!is_case("open-failure"),FALSE);
}
static gboolean qmi_device_open_finish(QmiDevice *d,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
static void qmi_device_allocate_client(QmiDevice *d,guint service,guint cid,guint timeout,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    gboolean success=TRUE;
    g_assert_cmpuint(cid,==,QMI_CID_NONE);
    if(service==QMI_SERVICE_LOC) { loc_allocations++;success=!is_case("loc-allocation-failure"); }
    else { g_assert_cmpuint(service,==,QMI_SERVICE_DMS);success=!is_case("dms-allocation-failure"); }
    reply(d,cb,data,success,TRUE);
}
static QmiClient *qmi_device_allocate_client_finish(QmiDevice *d,GAsyncResult *r,GError **e) { return g_task_propagate_pointer(G_TASK(r),e); }
static void qmi_client_dms_get_ids(QmiClientDms *d,gpointer input,guint timeout,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    reply(d,cb,data,!is_case("ids-failure"),TRUE);
}
static QmiMessageDmsGetIdsOutput *qmi_client_dms_get_ids_finish(QmiClientDms *d,GAsyncResult *r,GError **e) { return g_task_propagate_pointer(G_TASK(r),e); }
static gboolean qmi_message_dms_get_ids_output_get_result(QmiMessageDmsGetIdsOutput *o,GError **e) {
    if(is_case("ids-rejected")) { g_set_error_literal(e,G_IO_ERROR,G_IO_ERROR_FAILED,"rejected");return FALSE; }
    return TRUE;
}
static gboolean qmi_message_dms_get_ids_output_get_imei(QmiMessageDmsGetIdsOutput *o,const gchar **s,GError **e) {
    *s=is_case("invalid-imei") ? "bad" : is_case("wrong-device") ? "123456789012346" : "123456789012345";
    return !is_case("esn") && !is_case("meid") && !is_case("missing-id");
}
static gboolean qmi_message_dms_get_ids_output_get_esn(QmiMessageDmsGetIdsOutput *o,const gchar **s,GError **e) {
    *s="1234567";return !is_case("meid") && !is_case("missing-id");
}
static gboolean qmi_message_dms_get_ids_output_get_meid(QmiMessageDmsGetIdsOutput *o,const gchar **s,GError **e) {
    *s="1234567890abcd";return !is_case("missing-id");
}
#define qmi_message_dms_get_ids_output_unref g_object_unref
static void qmi_device_release_client(QmiDevice *d,QmiClient *c,guint flags,guint timeout,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {
    g_assert_cmpuint(flags,==,QMI_DEVICE_RELEASE_CLIENT_FLAGS_RELEASE_CID);releases++;
    reply(d,cb,data,!is_case("release-failure"),FALSE);
}
static gboolean qmi_device_release_client_finish(QmiDevice *d,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
static void qmi_device_close_async(QmiDevice *d,guint timeout,GCancellable *c,GAsyncReadyCallback cb,gpointer data) {
    closes++;reply(d,cb,data,!is_case("close-failure"),FALSE);
}
static gboolean qmi_device_close_finish(QmiDevice *d,GAsyncResult *r,GError **e) { return g_task_propagate_boolean(G_TASK(r),e); }
static LocEngineLock *loc_engine_lock_finish(QmiClientLoc *c,GAsyncResult *r,GError **e) { return g_task_propagate_pointer(G_TASK(r),e); }
static void loc_engine_lock_get(QmiClientLoc *c,GAsyncReadyCallback cb,gpointer data) {
    queries++;
    if(is_case("deadline")) return;
    GTask *t=g_task_new(c,NULL,cb,data);
    if(is_case("query-failure") || (is_case("readback-failure") && queries==2))
        g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_TIMED_OUT,"timeout");
    else { LocEngineLock *lock=g_new0(LocEngineLock,1);lock->clients=mask;lock->extended=!is_case("legacy-mask");g_task_return_pointer(t,lock,g_free); }
    g_object_unref(t);
}
static void loc_engine_lock_set(QmiClientLoc *c,const LocEngineLock *lock,GAsyncReadyCallback cb,gpointer data) {
    sets++;g_assert_cmpuint(lock->clients,==,mask|QMI_LOC_LOCK_CLIENT_AFW);
    g_assert_true(lock->extended);
    GTask *t=g_task_new(c,NULL,cb,data);
    if(is_case("set-failure")) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"set failure");
    else { mask=lock->clients;LocEngineLock *value=g_new0(LocEngineLock,1);*value=*lock;g_task_return_pointer(t,value,g_free); }
    g_object_unref(t);
}
#define main helper_main
'''
suffix = r'''
#undef main
int main(int argc,char **argv) {
    test_case=argv[1];
    const gchar *directory=argv[2];
    g_setenv("TEST_GNSS_DIRECTORY",directory,TRUE);
    gchar *machine_file=g_build_filename(directory,"machine-id",NULL);
    g_file_set_contents(machine_file,"1234567890abcdef1234567890abcdef\n",-1,NULL);
    g_setenv("TEST_MACHINE_FILE",machine_file,TRUE);g_free(machine_file);
    GError *error=NULL;
    const gchar *equipment=is_case("esn") ? "01234567" : is_case("meid") ? "1234567890abcd" : "123456789012345";
    gchar *key=mm_loc_policy_device_key("1234567890abcdef1234567890abcdef",equipment,&error);
    g_assert_no_error(error);
    MMLocPolicyLease *lease=mm_loc_policy_lease_open(directory,key,&error);
    g_assert_no_error(error);g_assert_nonnull(lease);
    if(!is_case("no-lease")) { g_assert_true(mm_loc_policy_lease_begin(lease,&error));g_assert_no_error(error); }
    if(!is_case("live-owner")) { mm_loc_policy_lease_free(lease);lease=NULL; }
    if(is_case("already-locked")) mask|=1;
    if(is_case("missing-machine")) unlink(g_getenv("TEST_MACHINE_FILE"));
    if(is_case("invalid-directory")) chmod(directory,0755);
    gchar *args[]={"mm-gnss-restore",NULL};
    int status=helper_main(1,args);
    gboolean success=is_case("restore") || is_case("already-locked") || is_case("no-lease") || is_case("esn") || is_case("meid");
    g_assert_cmpint(status,==,success ? EXIT_SUCCESS : EXIT_FAILURE);
    gboolean retired=success && !is_case("no-lease");
    if(is_case("release-failure") || is_case("close-failure")) retired=TRUE;
    if(is_case("invalid-directory")) chmod(directory,0700);
    if(lease) mm_loc_policy_lease_free(lease);
    lease=mm_loc_policy_lease_open(directory,key,&error);g_assert_no_error(error);g_assert_nonnull(lease);
    g_assert_cmpint(mm_loc_policy_lease_get_nonce(lease)!=NULL,==,!retired && !is_case("no-lease"));
    if(is_case("no-lease")) { g_assert_cmpuint(bus_requests,==,0);g_assert_cmpuint(opens,==,0); }
    if(is_case("wrong-device") || is_case("invalid-imei") || is_case("missing-id") || is_case("live-owner") || is_case("ambiguous-nodes")) {
        g_assert_cmpuint(loc_allocations,==,0);g_assert_cmpuint(queries,==,0);g_assert_cmpuint(sets,==,0);
    }
    if(retired) { g_assert_cmpuint(releases,==,2);g_assert_cmpuint(closes,==,1);g_assert_cmpuint(mask,==,(G_GUINT64_CONSTANT(1)<<40)|3); }
    mm_loc_policy_lease_free(lease);g_free(key);
    g_print("PASS: %s\n",test_case);
    return 0;
}
'''
# Fixed production paths/deadline; replace only in this host fixture.
helper=helper.replace('"/var/lib/ModemManager/gnss"', 'g_getenv("TEST_GNSS_DIRECTORY")')
helper=helper.replace('"/etc/machine-id"', 'g_getenv("TEST_MACHINE_FILE")')
helper=helper.replace('g_timeout_add_seconds (60,', 'g_timeout_add_seconds (1,')
cases=["restore","already-locked","no-lease","esn","meid","wrong-device","invalid-imei","missing-id",
       "live-owner","ambiguous-nodes","missing-loc","no-node","bus-failure","device-failure","open-failure",
       "dms-allocation-failure","loc-allocation-failure","ids-failure","ids-rejected","query-failure",
       "readback-failure","set-failure","legacy-mask","release-failure","close-failure","missing-machine",
       "invalid-directory","deadline"]
with tempfile.TemporaryDirectory(prefix="oneplus8-restore-helper-",dir=os.environ.get("NIX_BUILD_TOP","/dev/shm")) as directory:
    root=Path(directory)
    (root/"test.c").write_text(prefix+restore+helper+suffix)
    flags=(os.environ.get("GNSS_TEST_CFLAGS","")+" "+os.environ.get("GNSS_TEST_LIBS","")).split()
    if not flags: flags=subprocess.check_output(["pkg-config","--cflags","--libs","gio-2.0"],text=True).split()
    subprocess.run(["gcc","-std=gnu11","-Wall","-Werror","-Wno-unused-parameter","-fsanitize=undefined",
                    "-fno-sanitize-recover=all","-I",str(source),str(root/"test.c"),str(source/"mm-loc-policy-lease.c"),
                    *flags,"-o",str(root/"test")],check=True)
    for case in cases:
        state=root/case;state.mkdir(mode=0o700)
        result=subprocess.run([str(root/"test"),case,str(state)],timeout=5,env={**os.environ,"G_DEBUG":"fatal-warnings"})
        assert result.returncode==(1 if case=="deadline" else 0), (case,result.returncode)
        if case=="deadline":
            assert len(list(state.glob("*.lease")))==1, "Deadline discarded pending cleanup"
            print("PASS: deadline exits with pending cleanup retained")
