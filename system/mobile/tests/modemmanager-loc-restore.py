#!/usr/bin/env python3
"""Restore-only policy shared by the daemon and its after-exit helper."""
import ast
import os
from pathlib import Path
import subprocess
import sys
import tempfile

source = Path(sys.argv[1]) / 'src/mm-loc-policy-restore.c'
policy_test = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_name('modemmanager-loc-policy.py')
tree = ast.parse(policy_test.read_text())
prefix = next(ast.literal_eval(n.value) for n in tree.body if isinstance(n, ast.Assign)
              and any(isinstance(v, ast.Name) and v.id == 'prefix' for v in n.targets))
s = source.read_text()
region = s[s.index('/* LOC restore-only policy */'):s.index('/* End LOC restore-only policy */')]
suffix = r'''
static gboolean uncertain;
static void ready(QmiClientLoc *c,GAsyncResult *r,gpointer data) {
    GError *e=NULL;
    result=loc_policy_restore_finish(c,r,&uncertain,&e);
    if(!result) g_assert_nonnull(e);
    g_clear_error(&e);completed++;
}
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
int main(int argc,char **argv) {
    scenario=argv[1];mask=(G_GUINT64_CONSTANT(1)<<40)|2;
    client=g_object_new(G_TYPE_OBJECT,NULL);
    gboolean unowned=!g_strcmp0(scenario,"unowned");
    gboolean failure=g_str_has_prefix(scenario,"fail-") || !g_strcmp0(scenario,"missing-modern");
    if(!unowned) journal.nonce=g_strdup("owned pending lease");
    if(!g_strcmp0(scenario,"already-locked")) mask|=1;
    loc_policy_restore(client,&journal,(GAsyncReadyCallback)ready,NULL);drain();
    g_assert_cmpuint(completed,==,1);g_assert_cmpint(result,==,!failure);
    g_assert_cmpint(uncertain,==,!g_strcmp0(scenario,"fail-query") || !g_strcmp0(scenario,"fail-verify-query"));
    if(unowned) { g_assert_cmpuint(queries,==,0);g_assert_cmpuint(sets,==,0);g_assert_false(mask&1); }
    else if(failure) g_assert_nonnull(journal.nonce);
    else { g_assert_cmpuint(mask,==,((G_GUINT64_CONSTANT(1)<<40)|3));g_assert_null(journal.nonce); }
    if(!g_strcmp0(scenario,"already-locked") || !g_strcmp0(scenario,"fail-query") || !g_strcmp0(scenario,"missing-modern"))
        g_assert_cmpuint(sets,==,0);
    g_assert_cmpuint(starts,==,0);
    g_clear_pointer(&journal.nonce,g_free);g_object_unref(client);drain();
    g_print("%s: restore-only ownership, full mask and retirement passed\n",scenario);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-restore-', dir=os.environ.get('NIX_BUILD_TOP', '/dev/shm')) as directory:
    root = Path(directory)
    (root / 'test.c').write_text(prefix + region + suffix)
    flags = (os.environ.get('GNSS_TEST_CFLAGS', '') + ' ' + os.environ.get('GNSS_TEST_LIBS', '')).split()
    if not flags:
        flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'gio-2.0'], text=True).split()
    subprocess.run(['gcc', '-std=gnu11', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all', str(root / 'test.c'), *flags, '-o', str(root / 'test')], check=True)
    for case in ['pending-open', 'already-locked', 'unowned', 'fail-query', 'fail-unlock',
                 'fail-verify-query', 'missing-modern', 'fail-retirement', 'fail-no-effect']:
        subprocess.run([str(root / 'test'), case], check=True, timeout=5, env={**os.environ, 'G_DEBUG': 'fatal-warnings'})
