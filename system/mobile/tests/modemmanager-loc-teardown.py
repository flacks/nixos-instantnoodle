#!/usr/bin/env python3
"""Compile the actual location barrier and base-modem port teardown callbacks."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
root=Path(sys.argv[1])/'src'
s=(root/'mm-shared-qmi.c').read_text()
a=s.index('/* LOC operation teardown barrier */')
b=s.index('/* End LOC operation teardown barrier */',a)
barrier=s[a:b]
s=(root/'mm-base-modem.c').read_text()
a=s.index('static void\nteardown_ports_completed (')
b=s.index('/*****************************************************************************/',a)
base=s[a:b]
prefix=r'''
#include <gio/gio.h>
typedef GObject MMSharedQmi;
#define MM_CORE_ERROR G_IO_ERROR
#define MM_CORE_ERROR_ABORTED G_IO_ERROR_CANCELLED
#define MM_SHARED_QMI(s) ((MMSharedQmi *)(s))
typedef struct { gboolean torn_down; GPtrArray *teardown_waiters; GError *teardown_error; } BasePrivate;
typedef struct { GObject parent; BasePrivate *priv; } FakeBase;
typedef GObjectClass FakeBaseClass;
G_DEFINE_TYPE(FakeBase,fake_base,G_TYPE_OBJECT)
static void fake_base_init(FakeBase *s) {}
static void fake_base_class_init(FakeBaseClass *c) {}
typedef FakeBase MMBaseModem;
typedef struct {
    void (*prepare_teardown)(MMBaseModem *,GAsyncReadyCallback,gpointer);
    gboolean (*prepare_teardown_finish)(MMBaseModem *,GAsyncResult *,GError **);
} MMBaseModemClass;
static MMBaseModemClass klass;
#define MM_BASE_MODEM_GET_CLASS(s) (&klass)
typedef struct {
    gboolean loc_application_client,loc_tearing_down;
    guint loc_operations;
    GTask *loc_teardown_task;
} Private;
static Private priv;
static guint stopped,closed,replies,errors,finalized,operation_replies;
static GTask *pending_stop;
static Private *get_private(MMSharedQmi *s) { return &priv; }
static void stop_gps_engine(MMSharedQmi *s,GAsyncReadyCallback cb,gpointer data) {
    g_assert_cmpuint(closed,==,0);g_assert_cmpuint(priv.loc_operations,==,0);
    g_assert_null(pending_stop);stopped++;pending_stop=g_task_new(s,NULL,cb,data);
}
static gboolean stop_gps_engine_finish(MMSharedQmi *s,GAsyncResult *res,GError **error) { return g_task_propagate_boolean(G_TASK(res),error); }
'''
middle=r'''
static gboolean mm_base_modem_teardown_ports_finish(MMBaseModem *s,GAsyncResult *res,GError **error) { return g_task_propagate_boolean(G_TASK(res),error); }
typedef struct { GTask *task; GError *error; } TeardownContext;
static TeardownContext *teardown_context_new(GObject *s,GAsyncReadyCallback cb,gpointer data) {
    TeardownContext *ctx=g_new0(TeardownContext,1);ctx->task=g_task_new(s,NULL,cb,data);return ctx;
}
static void teardown_context_unref(TeardownContext *ctx) {
    if(ctx->error) g_task_return_error(ctx->task,ctx->error); else g_task_return_boolean(ctx->task,TRUE);
    g_object_unref(ctx->task);g_free(ctx);
}
static void teardown_ports_tables(MMBaseModem *s,TeardownContext *ctx) {
    g_assert_true(s->priv->torn_down);g_assert_null(pending_stop);
    g_assert_cmpuint(priv.loc_operations,==,0);closed++;
}
static void prepare(MMBaseModem *s,GAsyncReadyCallback cb,gpointer data) { mm_shared_qmi_location_shutdown(MM_SHARED_QMI(s),cb,data); }
static gboolean prepare_finish(MMBaseModem *s,GAsyncResult *r,GError **error) { return mm_shared_qmi_location_shutdown_finish(MM_SHARED_QMI(s),r,error); }
'''
suffix=r'''
static void drain(void) { while(g_main_context_iteration(NULL,FALSE)) {} }
static void completed(GObject *s,GAsyncResult *r,gpointer data) {
    GError *e=NULL;gboolean ok=g_task_propagate_boolean(G_TASK(r),&e);
    if(!ok) { g_assert_nonnull(e);errors++;g_clear_error(&e); } replies++;
}
static void op_ready(GObject *s,GAsyncResult *r,gpointer data) { g_assert_true(g_task_propagate_boolean(G_TASK(r),NULL));operation_replies++; }
static void final(gpointer p,GObject *o) { finalized++; }
int main(int argc,char **argv) {
    const gchar *mode=argv[1];
    MMBaseModem *s=g_object_new(fake_base_get_type(),NULL);BasePrivate bp={0};s->priv=&bp;
    g_object_weak_ref(G_OBJECT(s),final,NULL);priv.loc_application_client=TRUE;
    gboolean generic=!g_strcmp0(mode,"generic"), busy=!g_strcmp0(mode,"busy");
    if(!generic) { klass.prepare_teardown=prepare;klass.prepare_teardown_finish=prepare_finish; }
    GTask *first=NULL,*second=NULL;
    if(busy) {
        first=loc_operation_task_new(MM_SHARED_QMI(s),op_ready,NULL);
        second=loc_operation_task_new(MM_SHARED_QMI(s),op_ready,NULL);
    }
    mm_base_modem_teardown_ports(s,completed,NULL);drain();
    if(generic) { g_assert_cmpuint(closed,==,1);g_assert_cmpuint(stopped,==,0); }
    else {
        g_assert_cmpuint(closed,==,0);g_assert_cmpuint(replies,==,0);
        g_assert_null(loc_operation_task_new(MM_SHARED_QMI(s),completed,NULL));drain();
        g_assert_cmpuint(errors,==,1);g_assert_cmpuint(replies,==,1);
        if(busy) {
            g_assert_cmpuint(stopped,==,0);
            g_task_return_boolean(first,TRUE);g_object_unref(first);drain();
            g_assert_cmpuint(stopped,==,0);g_assert_cmpuint(operation_replies,==,1);
            g_task_return_boolean(second,TRUE);g_object_unref(second);drain();
            g_assert_cmpuint(operation_replies,==,2);
        }
        g_assert_cmpuint(stopped,==,1);g_assert_nonnull(pending_stop);
        mm_base_modem_teardown_ports(s,completed,NULL);drain();
        g_assert_cmpuint(closed,==,0);g_assert_cmpuint(replies,==,1);g_assert_cmpuint(stopped,==,1);
        GTask *t=g_steal_pointer(&pending_stop);
        if(!g_strcmp0(mode,"cleanup-error")) g_task_return_new_error(t,G_IO_ERROR,G_IO_ERROR_FAILED,"cleanup failed");
        else g_task_return_boolean(t,TRUE);
        g_object_unref(t);drain();
        g_assert_cmpuint(closed,==,1);g_assert_cmpuint(replies,==,3);
        g_assert_cmpuint(errors,==,!g_strcmp0(mode,"cleanup-error")?3:1);
        g_assert_null(priv.loc_teardown_task);
    }
    g_clear_error(&bp.teardown_error);g_assert_null(bp.teardown_waiters);
    g_object_unref(s);drain();g_assert_cmpuint(finalized,==,1);
    g_print("%s: operation drain, acquisition fence and cleanup before port close passed\n",mode);
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-teardown-',dir=os.environ.get('NIX_BUILD_TOP','/dev/shm')) as directory:
    root=Path(directory)
    cflags=os.environ.get('GNSS_TEST_CFLAGS','').split();libs=os.environ.get('GNSS_TEST_LIBS','').split()
    if not cflags:
        cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
        libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
    source=prefix+barrier+middle+base+suffix
    (root/'test.c').write_text(source)
    command=['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(root/'test.c'),*libs,'-o',str(root/'test')]
    subprocess.run(command,check=True)
    for case in ['generic','idle','busy','cleanup-error']:
        subprocess.run([str(root/'test'),case],check=True,timeout=5,env={**os.environ,'G_DEBUG':'fatal-warnings'})
    if '--mutation-check' in sys.argv:
        bad=source.replace('    if (MM_BASE_MODEM_GET_CLASS (self)->prepare_teardown &&','    teardown_ports_tables (self, ctx);\n    if (MM_BASE_MODEM_GET_CLASS (self)->prepare_teardown &&',1)
        assert bad!=source
        (root/'test.c').write_text(bad);subprocess.run(command,check=True)
        result=subprocess.run([str(root/'test'),'busy'],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=5)
        assert result.returncode!=0, 'Premature port closure mutation was not detected'
        print('Premature port closure mutation rejected')
