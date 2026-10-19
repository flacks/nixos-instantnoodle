#!/usr/bin/env python3
"""Actual public location callbacks and policy after Stop/cleanup failures."""
from pathlib import Path
import ast,os,json,subprocess,re,sys,tempfile,shutil
S=Path(sys.argv[1])
policy_test=Path(sys.argv[2]) if len(sys.argv)>2 else Path(__file__).with_name('modemmanager-loc-policy.py')
R=Path(tempfile.mkdtemp(prefix='oneplus8-loc-public-',dir=os.environ.get('NIX_BUILD_TOP','/dev/shm')))
env={**os.environ,'G_DEBUG':'fatal-warnings'}
cflags=os.environ.get('GNSS_TEST_CFLAGS','').split();libs=os.environ.get('GNSS_TEST_LIBS','').split()
if not cflags:
 cflags=subprocess.check_output(['pkg-config','--cflags','gio-2.0'],text=True).split()
 libs=subprocess.check_output(['pkg-config','--libs','gio-2.0'],text=True).split()
def lit(name,p):
 tree=ast.parse(p.read_text());return next(ast.literal_eval(n.value) for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id==name for t in n.targets))
def fn(s,name):
 m=re.search(r'^(?:static )?[^\n]+\n'+re.escape(name)+r' \(',s,re.M);assert m,name
 b=s.index('{',m.start());i=b+1;d=1
 while d:d+=(s[i]=='{')-(s[i]=='}');i+=1
 return s[m.start():i]+'\n'
s=(S/'src/mm-shared-qmi.c').read_text();iface=(S/'src/mm-iface-modem-location.c').read_text();(R/'shared.c').write_text(s);(R/'iface.c').write_text(iface)
prefix=lit('prefix',policy_test)
prefix=prefix.replace('static void mm_iface_modem_location_gathering_stopped(GObject *s,guint sources) {}','void mm_iface_modem_location_gathering_stopped(GObject *s,guint sources);')
prefix=prefix.replace('static void mm_iface_modem_location_gathering_started(GObject *s,guint sources) {}','void mm_iface_modem_location_gathering_started(GObject *s,guint sources);')
for stub in ['typedef GObject MmGdbusModemLocation;\n','#define MM_IFACE_MODEM_LOCATION_DBUS_SKELETON "location"\n','#define g_object_get(s,p,out,end) (*(out)=g_object_ref(s))\n','static guint mm_gdbus_modem_location_get_enabled(GObject *s) { return 1; }\n']:
 prefix=prefix.replace(stub,'')
prefix=prefix.replace('typedef guint MMModemLocationSource;',r'''
typedef guint MMModemLocationSource;
typedef GObject MMIfaceModemLocation;
typedef struct { gboolean (*enable_location_gathering_finish)(MMIfaceModemLocation*,GAsyncResult*,GError**); } ParentIface;
#undef MM_MODEM_LOCATION_SOURCE_GPS_NMEA
#define MM_MODEM_LOCATION_SOURCE_NONE 0
#define MM_MODEM_LOCATION_SOURCE_3GPP_LAC_CI 1
#define MM_MODEM_LOCATION_SOURCE_GPS_NMEA 4
#define MM_MODEM_LOCATION_SOURCE_CDMA_BS 8
#define MM_MODEM_LOCATION_SOURCE_GPS_UNMANAGED 16
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSA 32
#define MM_MODEM_LOCATION_SOURCE_AGPS_MSB 64
#define MM_MODEM_LOCATION_SOURCE_LAST 64
#define GPS_OPERATION_MODE_AGPS_MSA 1
#define GPS_OPERATION_MODE_AGPS_MSB 2
#define GPS_OPERATION_MODE_STANDALONE 0
''')
prefix=prefix.replace('guint enabled_sources;','guint enabled_sources;\n    QmiClient *pds_client;\n    ParentIface *iface_modem_location_parent;')
frontend=r'''
typedef GObject MmGdbusModemLocation;
typedef struct { guint confirmed_stopped_sources; GObject *location_3gpp,*location_gps_nmea,*location_gps_raw,*location_cdma_bs; } LocationContext;
static LocationContext location;
static GObject *skeleton;
static guint public_sources;
#define MM_IFACE_MODEM_LOCATION_DBUS_SKELETON "skeleton"
static LocationContext *get_location_context(MMIfaceModemLocation*self){return &location;}
#include <stdarg.h>
#define MM_IFACE_MODEM_LOCATION_ALLOW_GPS_UNMANAGED_ALWAYS "allow-unmanaged"
#define MM_MODEM_LOCATION_SOURCE_FIRST 1
#define mm_obj_dbg(...) ((void)0)
static guint mm_gdbus_modem_location_get_capabilities(GObject*s){return MM_MODEM_LOCATION_SOURCE_GPS_RAW|MM_MODEM_LOCATION_SOURCE_GPS_NMEA;}
static void fake_object_get(gpointer self,const gchar*property,...){va_list ap;va_start(ap,property);while(property){gpointer out=va_arg(ap,gpointer);if(!g_strcmp0(property,"skeleton"))*(GObject**)out=g_object_ref(skeleton);else *(gboolean*)out=FALSE;property=va_arg(ap,const gchar*);}va_end(ap);}
static guint mm_gdbus_modem_location_get_enabled(GObject*s){return public_sources;}
static void mm_gdbus_modem_location_set_enabled(GObject*s,guint mask){public_sources=mask;}
#define mm_location_3gpp_new() g_object_new(G_TYPE_OBJECT,NULL)
#define mm_location_gps_nmea_new() g_object_new(G_TYPE_OBJECT,NULL)
#define mm_location_gps_raw_new() g_object_new(G_TYPE_OBJECT,NULL)
#define mm_location_cdma_bs_new() g_object_new(G_TYPE_OBJECT,NULL)
#define g_object_get fake_object_get
'''
frontend+=fn(iface,'update_location_source_status')+'\n#undef g_object_get\n'+fn(iface,'mm_iface_modem_location_gathering_stopped')+fn(iface,'mm_iface_modem_location_gathering_started')
frontend+=r'''
typedef struct { GObject *skeleton;guint to_enable,to_disable,current; } SetupGatheringContext;
static gchar *mm_modem_location_source_build_string_from_mask(guint source){return g_strdup_printf("%u",source);}
static gboolean finish_boolean(MMIfaceModemLocation*self,GAsyncResult*r,GError**e){return g_task_propagate_boolean(G_TASK(r),e);}
typedef struct { void(*enable_location_gathering)(MMIfaceModemLocation*,guint,GAsyncReadyCallback,gpointer);void(*disable_location_gathering)(MMIfaceModemLocation*,guint,GAsyncReadyCallback,gpointer);gboolean(*enable_location_gathering_finish)(MMIfaceModemLocation*,GAsyncResult*,GError**);gboolean(*disable_location_gathering_finish)(MMIfaceModemLocation*,GAsyncResult*,GError**); } Iface;
static void iface_enable(MMIfaceModemLocation*,guint,GAsyncReadyCallback,gpointer);
static void iface_disable(MMIfaceModemLocation*,guint,GAsyncReadyCallback,gpointer);
static Iface frontend_iface={iface_enable,iface_disable,finish_boolean,finish_boolean};
#define MM_IFACE_MODEM_LOCATION_GET_IFACE(self) (&frontend_iface)
static void setup_gathering_step(GTask*t);
'''
frontend+=fn(iface,'enable_location_gathering_ready')+fn(iface,'disable_location_gathering_ready')+fn(iface,'setup_gathering_context_free')+fn(iface,'setup_gathering_step')+'\n#define g_object_get fake_object_get\n'+fn(iface,'setup_gathering')+'\n#undef g_object_get\n'
region=s[s.index('/* LOC session policy */'):s.index('/* End LOC session policy */')]
restore_source=(S/'src/mm-loc-policy-restore.c').read_text()
region=restore_source[restore_source.index('/* LOC restore-only policy */'):restore_source.index('/* End LOC restore-only policy */')]+region
middle=r'''
static GTask*loc_operation_task_new(MMSharedQmi*s,GAsyncReadyCallback cb,gpointer data){return g_task_new(s,NULL,cb,data);}
static void set_gps_operation_mode_standalone_ready(MMSharedQmi*s,GAsyncResult*r,GTask*t){g_assert_not_reached();}
static void start_gps_engine_ready(MMSharedQmi*,GAsyncResult*,GTask*);
static void setup_required_nmea_traces_ready(MMSharedQmi*s,GAsyncResult*r,GTask*t){start_gps_engine(s,(GAsyncReadyCallback)start_gps_engine_ready,t);}
static void setup_required_nmea_traces(MMSharedQmi*s,GAsyncReadyCallback cb,gpointer data){return_result(g_task_new(s,NULL,cb,data),FALSE);}
static void set_gps_operation_mode_agps_ready(MMSharedQmi*s,GAsyncResult*r,GTask*t){g_assert_not_reached();}
static void set_gps_operation_mode(MMSharedQmi*s,guint mode,GAsyncReadyCallback cb,gpointer data){g_assert_not_reached();}
'''
callbacks=fn(s,'stop_gps_engine_ready')+fn(s,'start_gps_engine_ready')+fn(s,'parent_enable_location_gathering_ready')+fn(s,'mm_shared_qmi_disable_location_gathering')
suffix=r'''
static void ready(MMSharedQmi*s,GAsyncResult*r,gpointer data){GError*e=NULL;result=g_task_propagate_boolean(G_TASK(r),&e);g_clear_error(&e);completed++;}
static void drain(void){while(g_main_context_iteration(NULL,FALSE)) {}}
static GTask*operation(MMSharedQmi*self,guint source,gboolean enable){
 GTask*outer=g_task_new(self,NULL,(GAsyncReadyCallback)ready,NULL);SetupGatheringContext*c=g_new0(SetupGatheringContext,1);c->current=source;g_task_set_task_data(outer,c,g_free);
 update_location_source_status(self,source,enable);
 GTask*inner=g_task_new(self,NULL,enable?(GAsyncReadyCallback)enable_location_gathering_ready:(GAsyncReadyCallback)disable_location_gathering_ready,outer);g_task_set_task_data(inner,GUINT_TO_POINTER(source),NULL);return inner;
}
static void iface_enable(MMIfaceModemLocation*self,guint source,GAsyncReadyCallback cb,gpointer data){GTask*t=g_task_new(self,NULL,cb,data);g_task_set_task_data(t,GUINT_TO_POINTER(source),NULL);return_result(g_task_new(self,NULL,(GAsyncReadyCallback)parent_enable_location_gathering_ready,t),FALSE);}
static void iface_disable(MMIfaceModemLocation*self,guint source,GAsyncReadyCallback cb,gpointer data){mm_shared_qmi_disable_location_gathering(self,source,cb,data);}
static void enable(MMSharedQmi*self,guint source){setup_gathering(self,source,(GAsyncReadyCallback)ready,NULL);drain();}
int main(int argc,char**argv){
 const gchar*mode=argv[1];MMSharedQmi*self=g_object_new(G_TYPE_OBJECT,NULL);client=g_object_new(G_TYPE_OBJECT,NULL);skeleton=g_object_new(G_TYPE_OBJECT,NULL);priv.loc_application_client=TRUE;
 g_object_weak_ref(self,final,NULL);g_object_weak_ref(client,final,NULL);g_object_weak_ref(skeleton,final,NULL);
 ParentIface parent={finish_boolean};priv.iface_modem_location_parent=&parent;scenario="normal";mask=(G_GUINT64_CONSTANT(1)<<40)|3;
 enable(self,MM_MODEM_LOCATION_SOURCE_GPS_NMEA);g_assert_true(result);g_assert_cmpuint(starts,==,1);g_assert_cmpuint(public_sources,==,MM_MODEM_LOCATION_SOURCE_GPS_NMEA);
 scenario=!g_strcmp0(mode,"fail-stop-both")?"fail-stop":mode;setup_gathering(self,0,(GAsyncReadyCallback)ready,NULL);drain();g_assert_false(result);g_assert_false(priv.loc_session_active);
 if(!g_strcmp0(mode,"fail-restore")){g_assert_null(priv.loc_client);g_assert_true(priv.loc_afw_restore);g_assert_cmpuint(public_sources,==,0);g_assert_cmpuint(priv.enabled_sources,==,0);}
 else {g_assert_nonnull(priv.loc_client);g_assert_cmpuint(public_sources,==,MM_MODEM_LOCATION_SOURCE_GPS_NMEA);}
 guint target=MM_MODEM_LOCATION_SOURCE_GPS_RAW;if(!g_strcmp0(mode,"fail-stop-both"))target|=MM_MODEM_LOCATION_SOURCE_GPS_NMEA;
 scenario="normal";enable(self,target);
 g_print("%s retry: result=%d starts=%u active=%d public=%u internal=%u\n",mode,result,starts,priv.loc_session_active,public_sources,priv.enabled_sources);
 g_assert_true(result);g_assert_cmpuint(starts,==,2);g_assert_nonnull(priv.loc_client);g_assert_true(priv.loc_session_active);
 g_assert_cmpuint(public_sources,==,target);
 setup_gathering(self,0,(GAsyncReadyCallback)ready,NULL);drain();g_assert_true(result);g_assert_cmpuint(public_sources,==,0);g_assert_cmpuint(priv.enabled_sources,==,0);g_assert_null(priv.loc_client);g_assert_null(priv.loc_policy_client);g_assert_false(priv.loc_afw_restore);
 g_object_unref(self);g_object_unref(client);g_object_unref(skeleton);drain();g_assert_cmpuint(finalized,==,3);
 return 0;
}
'''
(R/'test.c').write_text(prefix+frontend+'\n#define g_object_get fake_object_get\n'+region+'\n#undef g_object_get\n'+middle+callbacks+suffix)
cmd=['gcc','-std=gnu11','-Wall','-Werror','-Wno-unused-function','-Wno-unused-parameter','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all',*cflags,str(R/'test.c'),*libs,'-o',str(R/'test')];subprocess.run(cmd,check=True,env=env)
results=[]
for case in ['fail-restore','fail-stop','fail-stop-both']:
 p=subprocess.run([str(R/'test'),case],env=env,text=True,capture_output=True,timeout=5);results.append({'case':case,'exit_code':p.returncode,'stdout':p.stdout,'stderr':p.stderr})
print(json.dumps(results,indent=2));shutil.rmtree(R);assert all(r['exit_code']==0 for r in results), 'Public location state regression'
