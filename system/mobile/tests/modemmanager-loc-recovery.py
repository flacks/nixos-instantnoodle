#!/usr/bin/env python3
"""Actual policy callbacks recover through a distinct, bounded LOC client."""
import ast
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / 'src/mm-shared-qmi.c'
policy_test = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_name('modemmanager-loc-policy.py')
tree = ast.parse(policy_test.read_text())
prefix = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign)
              and any(isinstance(v, ast.Name) and v.id == 'prefix' for v in n.targets))
a = prefix.index('static void loc_engine_lock_get(')
b = prefix.index('static void loc_engine_lock_set(', a)
prefix = prefix[:a] + r'''
static guint old_queries,fresh_queries;
static void loc_engine_lock_get(QmiClientLoc *c,GAsyncReadyCallback cb,gpointer data) {
    GTask *t=g_task_new(c,NULL,cb,data);queries++;
    if(c==client) {
        old_queries++;
        gboolean second=!g_strcmp0(scenario,"verify-failure") || !g_strcmp0(scenario,"acquire-verify-failure");
        if(old_queries==(second?2:1)) { return_result(t,TRUE);return; }
    } else {
        g_assert_true(c==recovery_client);fresh_queries++;
        if(!g_strcmp0(scenario,"fresh-query-failure")) { return_result(t,TRUE);return; }
    }
    LocEngineLock *lock=g_new(LocEngineLock,1);
    lock->clients=mask;
    lock->extended=c==client || g_strcmp0(scenario,"fresh-missing-modern")!=0;
    g_task_return_pointer(t,lock,g_free);g_object_unref(t);
}
''' + prefix[b:]
s = source.read_text()
region = s[s.index('/* LOC session policy */'):s.index('/* End LOC session policy */')]
restore_source=(source.parent.parent/'src/mm-loc-policy-restore.c').read_text()
region=restore_source[restore_source.index('/* LOC restore-only policy */'):restore_source.index('/* End LOC restore-only policy */')]+region
suffix = r'''
static void ready(MMSharedQmi *self,GAsyncResult *r,gpointer data) {
    GError *e=NULL;result=g_task_propagate_boolean(G_TASK(r),&e);
    if(!result) g_assert_nonnull(e);
    g_clear_error(&e);completed++;
}
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
int main(int argc,char **argv) {
    scenario=argv[1];mask=(G_GUINT64_CONSTANT(1)<<40)|2;
    MMSharedQmi *self=g_object_new(G_TYPE_OBJECT,NULL);
    client=g_object_new(G_TYPE_OBJECT,NULL);priv.loc_application_client=TRUE;
    shared_iface=(SharedIface){allocate_policy,allocate_policy_finish};
    if(!g_strcmp0(scenario,"missing-hook")) shared_iface=(SharedIface){0};
    gboolean acquire=!g_strcmp0(scenario,"acquire-verify-failure");
    gboolean failure=!g_strcmp0(scenario,"reused-client") || !g_strcmp0(scenario,"allocation-failure") || !g_strcmp0(scenario,"fresh-query-failure") || !g_strcmp0(scenario,"fresh-missing-modern") || !g_strcmp0(scenario,"missing-hook");
    guint64 restored=mask|1;
    if(acquire) {
        mask|=1;
        start_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();
        /* A failed acquisition stays failed even if cleanup recovers. */
        g_assert_false(result);g_assert_cmpuint(starts,==,0);
    } else {
        journal.nonce=g_strdup("previous owner lease");
        loc_policy_reconcile(self,(GAsyncReadyCallback)ready,NULL);drain();
        g_assert_cmpint(result,==,!failure);
    }
    g_assert_cmpuint(completed,==,1);
    g_assert_cmpuint(allocations,==,!g_strcmp0(scenario,"missing-hook")?0:1);
    if(failure) {
        g_assert_nonnull(journal.nonce);g_assert_true(priv.loc_afw_restore);
        g_assert_cmpuint(sets,==,0);g_assert_cmpuint(starts,==,0);
        if(g_strcmp0(scenario,"fresh-missing-modern")) {
            guint previous_queries=queries;
            loc_policy_reconcile(self,(GAsyncReadyCallback)ready,NULL);drain();
            g_assert_false(result);g_assert_cmpuint(queries,==,previous_queries);
            g_assert_cmpuint(allocations,==,!g_strcmp0(scenario,"missing-hook")?0:1);
        }
    } else {
        g_assert_cmpuint(mask,==,restored);g_assert_null(journal.nonce);
        g_assert_false(priv.loc_afw_restore);g_assert_false(priv.loc_policy_uncertain);
        g_assert_cmpuint(fresh_queries,>,0);
        /* Later sessions must use the new policy client, not the uncertain one. */
        guint previous_old_queries=old_queries;
        scenario="normal";
        start_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_true(result);
        stop_gps_engine(self,(GAsyncReadyCallback)ready,NULL);drain();g_assert_true(result);
        g_assert_cmpuint(mask,==,restored);g_assert_null(journal.nonce);
        g_assert_cmpuint(old_queries,==,previous_old_queries);g_assert_cmpuint(allocations,==,1);
    }
    g_assert_null(pending_allocate);
    g_clear_object(&priv.loc_policy_client);g_clear_object(&priv.loc_policy_recovery_client);
    g_clear_object(&priv.loc_client);g_clear_pointer(&journal.nonce,g_free);
    g_clear_object(&recovery_client);g_object_unref(client);g_object_unref(self);drain();
    g_print("%s: bounded fresh-client restoration and later-session isolation passed\n",argv[1]);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-recovery-', dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root = Path(directory)
    (root / 'test.c').write_text(prefix + region + suffix)
    flags = (os.environ.get('GNSS_TEST_CFLAGS', '') + ' ' + os.environ.get('GNSS_TEST_LIBS', '')).split()
    if not flags:
        flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'gio-2.0'], text=True).split()
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-parameter',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all', str(root / 'test.c'), *flags, '-o', str(root / 'test')], check=True)
    for case in ['query-failure', 'verify-failure', 'acquire-verify-failure', 'allocation-failure',
                 'fresh-query-failure', 'fresh-missing-modern', 'missing-hook', 'reused-client']:
        subprocess.run([str(root / 'test'), case], check=True, timeout=5, env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
