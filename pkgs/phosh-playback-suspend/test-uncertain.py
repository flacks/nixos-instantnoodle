#!/usr/bin/env python3
"""Regress uncertain state-changing replies against GNOME's sender-lifetime rule.

The private service uses real GIO unique-name watches, matching pinned GNOME
SessionManager: an inhibitor is attached to its invocation sender and removed on
that caller's disappearance. The ordinary shared client stays connected.
"""
import ast
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile

root=Path(sys.argv[1])
def block(path,start,end):
    source=path.read_text();a=source.index(start);b=source.index(end,a)
    return source[a:b]
api=block(root/"src/session-manager.c","/* Owner-bound suspend inhibition.","/* End owner-bound suspend inhibition. */")
owned=block(root/"src/suspend-manager.c","/* Owned session suspend reasons.","/* End owned session suspend reasons. */")
tree=ast.parse(Path(__file__).with_name("test-session.py").read_text())
preamble=next(ast.literal_eval(n.value) for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=="preamble" for t in n.targets))
main=r"""
#define PHOSH_SESSION_INHIBIT_SUSPEND 4u
"""+owned+r"""
typedef struct { guint next;GHashTable *held;gboolean delay_acquire,delay_release,replied; } Service;
typedef struct { Service *service;guint cookie,watch;gboolean audio; } Lease;
static void lease_free(gpointer data) { Lease *lease=data;if(lease->watch)g_bus_unwatch_name(lease->watch);g_free(lease); }
static void caller_vanished(GDBusConnection *c,const char *name,gpointer data) {
    (void)c;(void)name;Lease *lease=data;guint id=lease->watch;lease->watch=0;g_bus_unwatch_name(id);g_hash_table_remove(lease->service->held,GUINT_TO_POINTER(lease->cookie));
}
typedef struct { Service *service;GDBusMethodInvocation *invocation;guint cookie;gboolean acquisition; } Delayed;
static gboolean late_reply(gpointer data) {
    Delayed *reply=data;g_dbus_method_invocation_return_value(reply->invocation,reply->acquisition?g_variant_new("(u)",reply->cookie):g_variant_new("()"));reply->service->replied=TRUE;g_object_unref(reply->invocation);g_free(reply);return G_SOURCE_REMOVE;
}
static void delay_reply(Service *s,GDBusMethodInvocation *inv,guint cookie,gboolean acquisition) {
    Delayed *reply=g_new0(Delayed,1);*reply=(Delayed){s,g_object_ref(inv),cookie,acquisition};g_timeout_add(7000,late_reply,reply);
}
static const char xml[]="<node><interface name='org.gnome.SessionManager'><method name='Inhibit'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='u' direction='out'/></method><method name='Uninhibit'><arg type='u' direction='in'/></method></interface></node>";
static void handle(GDBusConnection *c,const char *sender,const char *path,const char *iface,const char *method,GVariant *args,GDBusMethodInvocation *inv,gpointer data) {
    (void)path;(void)iface;Service *s=data;
    if(!strcmp(method,"Inhibit")) {
        const char *reason;g_variant_get_child(args,2,"&s",&reason);
        Lease *lease=g_new0(Lease,1);lease->service=s;lease->cookie=++s->next;lease->audio=!strcmp(reason,"Audio playback");
        g_hash_table_insert(s->held,GUINT_TO_POINTER(lease->cookie),lease);
        lease->watch=g_bus_watch_name_on_connection(c,sender,G_BUS_NAME_WATCHER_FLAGS_NONE,NULL,caller_vanished,lease,NULL);
        if(s->delay_acquire && lease->audio)delay_reply(s,inv,lease->cookie,TRUE);else g_dbus_method_invocation_return_value(inv,g_variant_new("(u)",lease->cookie));
    } else {
        guint cookie;g_variant_get(args,"(u)",&cookie);
        Lease *lease=g_hash_table_lookup(s->held,GUINT_TO_POINTER(cookie));gboolean audio=lease && lease->audio;
        if(!g_hash_table_remove(s->held,GUINT_TO_POINTER(cookie))) { g_dbus_method_invocation_return_dbus_error(inv,"org.gnome.SessionManager.GeneralError","Invalid cookie");return; }
        if(s->delay_release && audio)delay_reply(s,inv,cookie,FALSE);else g_dbus_method_invocation_return_value(inv,g_variant_new("()"));
    }
}
static const GDBusInterfaceVTable vtable={.method_call=handle};
static void spin(void) { while(g_main_context_iteration(NULL,FALSE));g_usleep(1000); }
static GDBusConnection *connection(const char *address) {
    GError *error=NULL;GDBusConnection *c=g_dbus_connection_new_for_address_sync(address,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT|G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,NULL,NULL,&error);g_assert_no_error(error);return c;
}
static void warning(const char *domain,GLogLevelFlags flags,const char *message,gpointer data) { (void)domain;(void)flags;(void)data;g_assert_true(g_str_has_prefix(message,"Suspend inhibitor release remains unresolved")); }
int main(int argc,char **argv) {
    g_assert_cmpint(argc,==,2);gboolean disposal=!strcmp(argv[1],"acquire-dispose"),acquisition=disposal || !strcmp(argv[1],"acquire");g_log_set_always_fatal(G_LOG_LEVEL_ERROR);g_log_set_handler(NULL,G_LOG_LEVEL_WARNING,warning,NULL);
    GTestDBus *bus=g_test_dbus_new(G_TEST_DBUS_NONE);g_test_dbus_up(bus);
    GDBusConnection *server=connection(g_test_dbus_get_bus_address(bus)),*client=connection(g_test_dbus_get_bus_address(bus));
    Service service={.held=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,lease_free),.delay_acquire=acquisition,.delay_release=!acquisition};
    GError *error=NULL;GDBusNodeInfo *node=g_dbus_node_info_new_for_xml(xml,&error);g_assert_no_error(error);
    guint reg=g_dbus_connection_register_object(server,"/org/gnome/SessionManager",node->interfaces[0],&vtable,&service,NULL,&error);g_assert_no_error(error);
    GVariant *reply=g_dbus_connection_call_sync(server,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus","RequestName",g_variant_new("(su)","org.gnome.SessionManager",0u),G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,3000,NULL,&error);g_assert_no_error(error);g_variant_unref(reply);
    PhoshSessionManager *sm=g_object_new(phosh_session_manager_get_type(),NULL);
    sm->proxy=g_dbus_proxy_new_sync(client,G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES|G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,NULL,"org.gnome.SessionManager","/org/gnome/SessionManager","org.gnome.SessionManager",NULL,&error);g_assert_no_error(error);
    g_signal_connect(sm->proxy,"notify::g-name-owner",G_CALLBACK(on_inhibitor_owner_changed),sm);
    SuspendInhibitor *hotspot=suspend_inhibitor_new(sm,"Wi-Fi hotspot active");suspend_inhibitor_set_wanted(hotspot,TRUE);
    gint64 hotspot_ready=g_get_monotonic_time()+3000000;
    while(!hotspot->active && g_get_monotonic_time()<hotspot_ready)spin();
    g_assert_nonnull(hotspot->active);
    SuspendInhibitor *token=suspend_inhibitor_new(sm,"Audio playback");suspend_inhibitor_set_wanted(token,TRUE);
    gint64 ready=g_get_monotonic_time()+3000000;
    while((acquisition?g_hash_table_size(service.held)<2:token->active==NULL) && g_get_monotonic_time()<ready)spin();
    g_assert_cmpuint(g_hash_table_size(service.held),==,2);
    if(disposal) { suspend_inhibitor_ref(token);suspend_inhibitor_shutdown(token); }
    else suspend_inhibitor_set_wanted(token,FALSE);
    gint64 end=g_get_monotonic_time()+12000000;
    while((!service.replied || token->acquiring || token->retiring || token->active || token->retry_id) && g_get_monotonic_time()<end)spin();
    if(g_hash_table_size(service.held)!=1 || token->acquiring || token->retiring || token->active || token->retry_id) {
        g_printerr("FAIL uncertain %s: backend=%u active=%u acquiring=%u retiring=%u retry=%u\n",argv[1],g_hash_table_size(service.held),token->active!=NULL,token->acquiring!=NULL,token->retiring!=NULL,token->retry_id!=0);return 1;
    }
    g_assert_false(g_dbus_connection_is_closed(client));g_assert_nonnull(hotspot->active);
    g_assert_true(g_hash_table_contains(service.held,GUINT_TO_POINTER(hotspot->active->cookie)));
    if(disposal)suspend_inhibitor_unref(token);else suspend_inhibitor_shutdown(token);
    suspend_inhibitor_ref(hotspot);suspend_inhibitor_shutdown(hotspot);
    gint64 cleanup=g_get_monotonic_time()+3000000;
    while((hotspot->retiring || g_hash_table_size(service.held)) && g_get_monotonic_time()<cleanup)spin();
    g_assert_null(hotspot->retiring);g_assert_cmpuint(g_hash_table_size(service.held),==,0);suspend_inhibitor_unref(hotspot);
    g_dbus_connection_unregister_object(server,reg);g_dbus_node_info_unref(node);g_hash_table_destroy(service.held);g_object_unref(sm->proxy);g_object_unref(sm);
    g_dbus_connection_close_sync(server,NULL,NULL);g_dbus_connection_close_sync(client,NULL,NULL);g_object_unref(server);g_object_unref(client);g_test_dbus_down(bus);g_object_unref(bus);
    g_print("Uncertain %s retires backend and local ownership while shared client and independent hotspot stay protected\n",argv[1]);return 0;
}
"""
flags=os.environ.get("GIO_TEST_CFLAGS")
libs=os.environ.get("GIO_TEST_LIBS")
if flags is None:flags=subprocess.check_output(["pkg-config","--cflags","gio-2.0"],text=True)
if libs is None:libs=subprocess.check_output(["pkg-config","--libs","gio-2.0"],text=True)
with tempfile.TemporaryDirectory(prefix="phosh-uncertain-") as tmp:
    path=Path(tmp)/"uncertain.c";path.write_text(preamble+api+main);exe=Path(tmp)/"uncertain"
    subprocess.run([*shlex.split(os.environ.get("CC","cc")),"-std=c11","-Wall","-Wextra","-Werror",*shlex.split(flags),str(path),*shlex.split(libs),"-o",str(exe)],check=True)
    failures=[]
    for mode in ("acquire","release","acquire-dispose"):
        result=subprocess.run([str(exe),mode],text=True,capture_output=True,timeout=18)
        sys.stdout.write(result.stdout);sys.stderr.write(result.stderr)
        if result.returncode:failures.append(mode)
    assert not failures,"Uncertain transaction cleanup failed: "+", ".join(failures)
