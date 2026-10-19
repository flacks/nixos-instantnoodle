#!/usr/bin/env python3
"""Compile the actual broadband QMI recovery allocation adapter."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

source = (Path(sys.argv[1]) / 'src/mm-broadband-modem-qmi.c').read_text()
def function(name):
    match = re.search(r'^(?:static )?[^\n]+\n' + re.escape(name) + r' \(', source, re.M)
    assert match, name
    end = source.index('{', match.start()) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end] + '\n'

prefix = r'''
#include <gio/gio.h>
typedef GObject MMSharedQmi;
typedef GObject MMPortQmi;
typedef GObject QmiClient;
#define MM_BROADBAND_MODEM_QMI(s) (s)
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_FAILED G_IO_ERROR_FAILED
#define QMI_SERVICE_LOC 16
#define MM_PORT_QMI_FLAG_LOC_POLICY_RECOVERY 3
static const gchar *scenario;
static GObject *port,*allocated,*received;
static GTask *pending;
static guint allocations,replies,finalized;
static void final(gpointer p,GObject *o) { finalized++; }
static MMPortQmi *mm_broadband_modem_qmi_peek_port_qmi(GObject *self) {
    return !g_strcmp0(scenario,"missing-port")?NULL:port;
}
static void mm_port_qmi_allocate_client(MMPortQmi *p,guint service,guint flag,GCancellable *cancel,GAsyncReadyCallback cb,gpointer data) {
    g_assert_true(p==port);g_assert_cmpuint(service,==,QMI_SERVICE_LOC);
    g_assert_cmpuint(flag,==,MM_PORT_QMI_FLAG_LOC_POLICY_RECOVERY);g_assert_null(cancel);
    g_assert_null(pending);allocations++;pending=g_task_new(p,NULL,cb,data);
}
static gboolean mm_port_qmi_allocate_client_finish(MMPortQmi *p,GAsyncResult *r,GError **e) {
    return g_task_propagate_boolean(G_TASK(r),e);
}
static QmiClient *mm_port_qmi_get_client(MMPortQmi *p,guint service,guint flag) {
    g_assert_true(p==port);g_assert_cmpuint(service,==,QMI_SERVICE_LOC);
    g_assert_cmpuint(flag,==,MM_PORT_QMI_FLAG_LOC_POLICY_RECOVERY);
    return !g_strcmp0(scenario,"client-disappeared")?NULL:g_object_ref(allocated);
}
'''
region = ''.join(function(name) for name in [
    'shared_qmi_allocate_location_policy_client_finish', 'location_policy_client_allocated',
    'shared_qmi_allocate_location_policy_client',
])
suffix = r'''
static void ready(MMSharedQmi *self,GAsyncResult *r,gpointer data) {
    GError *e=NULL;
    received=shared_qmi_allocate_location_policy_client_finish(self,r,&e);
    if(!g_strcmp0(scenario,"success") || !g_strcmp0(scenario,"owner-disposed")) {
        g_assert_no_error(e);g_assert_true(received==allocated);
    } else { g_assert_null(received);g_assert_nonnull(e); }
    g_clear_error(&e);replies++;
}
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
int main(int argc,char **argv) {
    scenario=argv[1];
    GObject *self=g_object_new(G_TYPE_OBJECT,NULL);
    port=g_object_new(G_TYPE_OBJECT,NULL);allocated=g_object_new(G_TYPE_OBJECT,NULL);
    g_object_weak_ref(self,final,NULL);g_object_weak_ref(port,final,NULL);g_object_weak_ref(allocated,final,NULL);
    shared_qmi_allocate_location_policy_client(self,(GAsyncReadyCallback)ready,NULL);
    g_assert_cmpuint(replies,==,0);
    gboolean disposed=!g_strcmp0(scenario,"owner-disposed");
    if(disposed) { g_object_unref(self);g_object_unref(port);g_assert_cmpuint(finalized,==,0); }
    if(pending) {
        g_assert_cmpuint(allocations,==,1);
        GTask *t=g_steal_pointer(&pending);
        if(!g_strcmp0(scenario,"allocation-failure")) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"port allocation failed");
        else g_task_return_boolean(t,TRUE);
        g_object_unref(t);
    } else g_assert_cmpstr(scenario,==,"missing-port");
    drain();g_assert_cmpuint(replies,==,1);
    g_clear_object(&received);g_object_unref(allocated);
    if(!disposed) { g_object_unref(self);g_object_unref(port); }
    drain();g_assert_cmpuint(finalized,==,3);
    g_print("%s: port-owned LOC allocation, errors and asynchronous lifetime passed\n",scenario);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-recovery-port-', dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root = Path(directory)
    (root / 'test.c').write_text(prefix + region + suffix)
    flags = (os.environ.get('GNSS_TEST_CFLAGS', '') + ' ' + os.environ.get('GNSS_TEST_LIBS', '')).split()
    if not flags:
        flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'gio-2.0'], text=True).split()
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-parameter',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all', str(root / 'test.c'), *flags, '-o', str(root / 'test')], check=True)
    for case in ['success', 'missing-port', 'allocation-failure', 'client-disappeared', 'owner-disposed']:
        subprocess.run([str(root / 'test'), case], check=True, timeout=5, env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
