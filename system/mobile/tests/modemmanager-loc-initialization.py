#!/usr/bin/env python3
"""Actual initialization policy callbacks must drain before LOC teardown."""
from pathlib import Path
import ast,os,re,subprocess,sys,tempfile
S=Path(sys.argv[1])
P=Path(sys.argv[2]) if len(sys.argv)>2 else Path(__file__).with_name('modemmanager-loc-policy.py')
s=(S/'src/mm-shared-qmi.c').read_text()
t=ast.parse(P.read_text()); prefix=next(ast.literal_eval(n.value) for n in t.body if isinstance(n,ast.Assign) and any(isinstance(v,ast.Name) and v.id=='prefix' for v in n.targets))
def fn(name):
 m=re.search(r'^(?:static )?[^\n]+\n'+re.escape(name)+r' \(',s,re.M);assert m,name
 b=s.index('{',m.start());i=b+1;d=1
 while d:d+=(s[i]=='{')-(s[i]=='}');i+=1
 return s[m.start():i]+'\n'
prefix=prefix.replace('typedef guint MMModemLocationSource;', '''typedef guint MMModemLocationSource;
typedef GObject MMIfaceModemLocation;
#define QMI_SERVICE_PDS 99
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSA 32
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSB 64
typedef struct { void (*load_capabilities)(GObject*,GAsyncReadyCallback,gpointer); guint (*load_capabilities_finish)(GObject*,GAsyncResult*,GError**); } ParentIface;
''')
prefix=prefix.replace('QmiClient *loc_client;', 'QmiClient *loc_client;\n    guint loc_operations; GTask *loc_teardown_task; ParentIface *iface_modem_location_parent;')
a=prefix.index('static void loc_engine_lock_get(');b=prefix.index('static void loc_engine_lock_set(',a)
prefix=prefix[:a]+'''static GTask *pending[8];static guint npending;
static void loc_engine_lock_get(QmiClientLoc*c,GAsyncReadyCallback cb,gpointer data) {
 queries++;g_assert_cmpuint(npending,<,8);pending[npending++]=g_task_new(c,NULL,cb,data);
}
'''+prefix[b:]
region=s[s.index('/* LOC session policy */'):s.index('/* End LOC session policy */')]
restore_source=(S/'src/mm-loc-policy-restore.c').read_text()
region=restore_source[restore_source.index('/* LOC restore-only policy */'):restore_source.index('/* End LOC restore-only policy */')]+region
barrier=s[s.index('/* LOC operation teardown barrier */'):s.index('/* End LOC operation teardown barrier */')]
extra=''.join(fn(x) for x in ['initial_location_policy_ready','parent_load_capabilities_ready','mm_shared_qmi_location_load_capabilities'])
suffix=r'''
static guint caps_done,shutdown_done,fenced_done;
static void parent_load(GObject*self,GAsyncReadyCallback cb,gpointer data){GTask*t=g_task_new(self,NULL,cb,data);g_task_return_int(t,0);g_object_unref(t);}
static guint parent_finish(GObject*self,GAsyncResult*r,GError**e){return g_task_propagate_int(G_TASK(r),e);}
static void caps_ready(GObject*self,GAsyncResult*r,gpointer data){GError*e=NULL;g_task_propagate_int(G_TASK(r),&e);g_assert_no_error(e);caps_done++;}
static void fenced_ready(GObject*self,GAsyncResult*r,gpointer data){GError*e=NULL;g_task_propagate_int(G_TASK(r),&e);g_assert_error(e,MM_CORE_ERROR,MM_CORE_ERROR_ABORTED);g_clear_error(&e);fenced_done++;}
static void shutdown_ready(GObject*self,GAsyncResult*r,gpointer data){GError*e=NULL;g_assert_true(g_task_propagate_boolean(G_TASK(r),&e));g_assert_no_error(e);g_assert_cmpuint(caps_done,==,1);shutdown_done++;}
static void drain(void){while(g_main_context_iteration(NULL,FALSE)){};}
static void answer(void){g_assert_cmpuint(npending,>,0);GTask*t=pending[0];for(guint i=1;i<npending;i++)pending[i-1]=pending[i];npending--;LocEngineLock*l=g_new(LocEngineLock,1);l->clients=mask;l->extended=TRUE;g_task_return_pointer(t,l,g_free);g_object_unref(t);drain();}
int main(int argc,char **argv){
 scenario="normal";mask=2;journal.nonce=g_strdup("prior process lease");
 MMSharedQmi*self=g_object_new(G_TYPE_OBJECT,NULL);client=g_object_new(G_TYPE_OBJECT,NULL);
 gboolean recovery=!g_strcmp0(argv[1],"shutdown-during-recovery-allocation");
 if(recovery) { shared_iface=(SharedIface){allocate_policy,allocate_policy_finish};hold_allocate=TRUE; }
 ParentIface parent={parent_load,parent_finish};priv.loc_application_client=TRUE;priv.iface_modem_location_parent=&parent;
 mm_shared_qmi_location_load_capabilities(self,(GAsyncReadyCallback)caps_ready,NULL);drain();
 g_assert_cmpuint(queries,==,1);g_assert_cmpuint(npending,==,1);
 if(recovery) {
  GTask *failed=pending[0];npending=0;
  g_task_return_new_error(failed,G_IO_ERROR,G_IO_ERROR_FAILED,"uncertain original reply");g_object_unref(failed);drain();
  g_assert_cmpuint(allocations,==,1);g_assert_nonnull(pending_allocate);g_assert_cmpuint(npending,==,0);
 }
 mm_shared_qmi_location_shutdown(self,(GAsyncReadyCallback)shutdown_ready,NULL);drain();
 if(recovery) {
  g_assert_cmpuint(shutdown_done,==,0);g_assert_cmpuint(caps_done,==,0);g_assert_cmpuint(priv.loc_operations,==,1);
  g_assert_cmpuint(queries,==,1);g_assert_nonnull(pending_allocate);
  finish_allocate();drain();g_assert_cmpuint(queries,==,2);g_assert_cmpuint(npending,==,1);
  g_assert_true(g_task_get_source_object(pending[0])==recovery_client);
 }
 g_print("after shutdown request: queries=%u, pending=%u, in_flight=%u\n",queries,npending,priv.loc_operations);
 g_assert_cmpuint(queries,==,recovery?2:1);g_assert_cmpuint(npending,==,1);g_assert_cmpuint(shutdown_done,==,0);
 if(!g_strcmp0(argv[1],"fenced-initialization")) {
  mm_shared_qmi_location_load_capabilities(self,(GAsyncReadyCallback)fenced_ready,NULL);drain();
  g_assert_cmpuint(fenced_done,==,1);g_assert_cmpuint(queries,==,1);g_assert_cmpuint(npending,==,1);
 }
 for(guint i=0;npending && i<8;i++){answer();}
 drain();
 g_assert_cmpuint(caps_done,==,1);g_assert_cmpuint(shutdown_done,==,1);g_assert_cmpuint(npending,==,0);g_assert_cmpuint(starts,==,0);g_assert_cmpuint(mask,==,3);g_assert_null(journal.nonce);g_assert_cmpuint(priv.loc_operations,==,0);
 g_clear_object(&priv.loc_policy_recovery_client);g_clear_object(&recovery_client);
 g_object_unref(client);g_object_unref(self);g_print("%s: initialization reconciliation and shutdown ordering passed\n",argv[1]);return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='oneplus8-loc-initialization-',dir=os.environ.get('NIX_BUILD_TOP','/dev/shm')) as tmp:
 p=Path(tmp);(p/'test.c').write_text(prefix+region+barrier+extra+suffix)
 flags=(os.environ.get('GNSS_TEST_CFLAGS','')+' '+os.environ.get('GNSS_TEST_LIBS','')).split()
 if not flags:
  flags=subprocess.check_output(['pkg-config','--cflags','--libs','gio-2.0'],text=True).split()
 subprocess.run(['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-Wno-unused-variable','-fsanitize=undefined','-fno-sanitize-recover=all',str(p/'test.c'),*flags,'-o',str(p/'test')],check=True)
 for case in ['shutdown-during-initialization','fenced-initialization','shutdown-during-recovery-allocation']:
  subprocess.run([str(p/'test'),case],check=True,timeout=5,env={**os.environ,'G_DEBUG':'fatal-warnings'})
