#!/usr/bin/env python3
"""Drive the actual Phosh playback policy and token lifecycle over private GIO."""
from pathlib import Path
import ast
import os
import re
import shlex
import subprocess
import sys
import tempfile

root=Path(sys.argv[1])
session=(root/"src/session-manager.c").read_text()
suspend=(root/"src/suspend-manager.c").read_text()
def block(text,start,end):
    a=text.find(start);b=text.find(end,a)
    assert a>=0 and b>a,"Missing shared playback suspend guard: "+start
    return text[a:b]
def function(name):
    m=re.search(r"(?m)^static void\n"+name+r" \(",suspend)
    assert m,"Missing actual policy callback: "+name
    return suspend[m.start():suspend.index("\n}",m.start())+2]
owned=block(suspend,"/* Owned session suspend reasons.","/* End owned session suspend reasons. */")
api=block(session,"/* Owner-bound suspend inhibition.","/* End owner-bound suspend inhibition. */")
# Reuse only the private-bus bootstrap declarations, without running its test.
tree=ast.parse((Path(__file__).with_name("test-session.py")).read_text())
preamble=next(ast.literal_eval(n.value) for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=="preamble" for t in n.targets))
policy_stub=r"""
#define PHOSH_SESSION_INHIBIT_SUSPEND 4u
static PhoshSessionManager *selected_session;
static void *phosh_shell_get_default(void) { return NULL; }
static PhoshSessionManager *phosh_shell_get_session_manager(void *s) { (void)s;return selected_session; }
typedef struct { GHashTable *inhibitors; } PhoshSuspendManager;
#define PHOSH_IS_SUSPEND_MANAGER(s) ((s)!=NULL)
typedef struct { gboolean ready,active,capture_ready,capture_active; } GvcMixerControl;
#define GVC_IS_MIXER_CONTROL(s) ((s)!=NULL)
static gboolean gvc_mixer_control_get_capture_ready(GvcMixerControl *c) { return c->capture_ready; }
static gboolean gvc_mixer_control_get_capture_active(GvcMixerControl *c) { return c->capture_active; }
static gboolean gvc_mixer_control_get_playback_ready(GvcMixerControl *c) { return c->ready; }
static gboolean gvc_mixer_control_get_playback_active(GvcMixerControl *c) { return c->active; }
"""
main=r"""
typedef struct { guint next,acquires,releases; gboolean fail_acquire,hold_acquire,hold_release; GDBusMethodInvocation *pending; GHashTable *held; } Service;
static const char xml[]="<node><interface name='org.gnome.SessionManager'><method name='Inhibit'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='u' direction='out'/></method><method name='Uninhibit'><arg type='u' direction='in'/></method></interface></node>";
typedef struct { Service *service; guint cookie,watch; char *reason; } Lease;
static void lease_free(gpointer data) {
    Lease *lease=data;if(lease->watch)g_bus_unwatch_name(lease->watch);g_free(lease->reason);g_free(lease);
}
static void caller_vanished(GDBusConnection *c,const char *name,gpointer data) {
    (void)c;(void)name;Lease *lease=data;Service *s=lease->service;
    if(g_hash_table_remove(s->held,GUINT_TO_POINTER(lease->cookie)))s->releases++;
}
static void handle(GDBusConnection *c,const char *sender,const char *path,const char *iface,const char *method,GVariant *args,GDBusMethodInvocation *inv,gpointer data) {
    (void)path;(void)iface;Service *s=data;
    if(!strcmp(method,"Inhibit")) {
        if(s->hold_acquire) { g_assert_null(s->pending);s->pending=g_object_ref(inv);return; }
        if(s->fail_acquire) { g_dbus_method_invocation_return_dbus_error(inv,"org.example.Retry","acquire retry");return; }
        const char *app,*reason;guint xid,flags;g_variant_get(args,"(&su&su)",&app,&xid,&reason,&flags);
        g_assert_cmpuint(flags,==,4);g_assert_cmpstr(app,==,PHOSH_APP_ID);g_assert_cmpuint(xid,==,0);
        guint cookie=++s->next;Lease *lease=g_new0(Lease,1);lease->service=s;lease->cookie=cookie;lease->reason=g_strdup(reason);
        g_hash_table_insert(s->held,GUINT_TO_POINTER(cookie),lease);s->acquires++;
        lease->watch=g_bus_watch_name_on_connection(c,sender,G_BUS_NAME_WATCHER_FLAGS_NONE,NULL,caller_vanished,lease,NULL);
        g_dbus_method_invocation_return_value(inv,g_variant_new("(u)",cookie));
    } else {
        if(s->hold_release && !s->pending) { s->pending=g_object_ref(inv);return; }
        guint cookie;g_variant_get(args,"(u)",&cookie);g_assert_true(g_hash_table_remove(s->held,GUINT_TO_POINTER(cookie)));s->releases++;
        g_dbus_method_invocation_return_value(inv,g_variant_new("()"));
    }
}
static const GDBusInterfaceVTable vtable={.method_call=handle};
static void spin(void) { while(g_main_context_iteration(NULL,FALSE));g_usleep(1000); }
static void wait_held(Service *s,guint count) {
    gint64 deadline=g_get_monotonic_time()+3000000;
    while(g_hash_table_size(s->held)!=count && g_get_monotonic_time()<deadline)spin();
    g_assert_cmpuint(g_hash_table_size(s->held),==,count);
}
static void wait_clean(SuspendInhibitor *token) {
    gint64 deadline=g_get_monotonic_time()+3000000;
    while((token->acquiring || token->retiring || token->active || token->retry_id) && g_get_monotonic_time()<deadline)spin();
    g_assert_null(token->acquiring);g_assert_null(token->retiring);g_assert_null(token->active);g_assert_cmpuint(token->retry_id,==,0);
}
static guint cookie_for_reason(Service *s,const char *reason) {
    GHashTableIter it;gpointer value;g_hash_table_iter_init(&it,s->held);
    while(g_hash_table_iter_next(&it,NULL,&value)) { Lease *lease=value;if(!strcmp(lease->reason,reason))return lease->cookie; }
    g_error("Required reason missing: %s",reason);return 0;
}
static const char *expected_warning;
static guint warning_count;
static void warning_handler(const gchar *domain,GLogLevelFlags flags,const gchar *message,gpointer data) {
    (void)domain;(void)flags;(void)data;g_assert_nonnull(expected_warning);g_assert_true(g_str_has_prefix(message,expected_warning));warning_count++;
}
static void wait_retry(SuspendInhibitor *token) {
    gint64 end=g_get_monotonic_time()+3000000;
    while(!token->retry_id && g_get_monotonic_time()<end)spin();
    g_assert_cmpuint(token->retry_id,>,0);
}
static void retry_now(SuspendInhibitor *token) {
    GSource *source=g_main_context_find_source_by_id(g_main_context_default(),token->retry_id);g_assert_nonnull(source);g_source_set_ready_time(source,0);
}
static GDBusConnection *connection(const char *address) {
    GError *error=NULL;GDBusConnection *c=g_dbus_connection_new_for_address_sync(address,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT|G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,NULL,NULL,&error);g_assert_no_error(error);return c;
}
static void set_name(GDBusConnection *c,const char *method) {
    GError *error=NULL;
    GVariant *reply=g_dbus_connection_call_sync(c,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus",method,!strcmp(method,"RequestName")?g_variant_new("(su)","org.gnome.SessionManager",0u):g_variant_new("(s)","org.gnome.SessionManager"),G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,3000,NULL,&error);g_assert_no_error(error);g_variant_unref(reply);
}
int main(void) {
    g_log_set_always_fatal(G_LOG_LEVEL_ERROR);guint log_handler=g_log_set_handler(NULL,G_LOG_LEVEL_WARNING,warning_handler,NULL);
    GTestDBus *bus=g_test_dbus_new(G_TEST_DBUS_NONE);g_test_dbus_up(bus);
    GDBusConnection *server=connection(g_test_dbus_get_bus_address(bus)),*client=connection(g_test_dbus_get_bus_address(bus));
    Service service={.next=100,.held=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,lease_free)};
    GDBusConnection *other=connection(g_test_dbus_get_bus_address(bus));
    Service replacement={.next=200,.held=g_hash_table_new_full(g_direct_hash,g_direct_equal,NULL,lease_free)};
    GError *error=NULL;GDBusNodeInfo *node=g_dbus_node_info_new_for_xml(xml,&error);g_assert_no_error(error);
    guint reg=g_dbus_connection_register_object(server,"/org/gnome/SessionManager",node->interfaces[0],&vtable,&service,NULL,&error);g_assert_no_error(error);
    guint other_reg=g_dbus_connection_register_object(other,"/org/gnome/SessionManager",node->interfaces[0],&vtable,&replacement,NULL,&error);g_assert_no_error(error);
    GVariant *reply=g_dbus_connection_call_sync(server,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus","RequestName",g_variant_new("(su)","org.gnome.SessionManager",0u),G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,3000,NULL,&error);g_assert_no_error(error);g_variant_unref(reply);
    selected_session=g_object_new(phosh_session_manager_get_type(),NULL);
    selected_session->proxy=g_dbus_proxy_new_sync(client,G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES|G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,NULL,"org.gnome.SessionManager","/org/gnome/SessionManager","org.gnome.SessionManager",NULL,&error);g_assert_no_error(error);
    g_signal_connect(selected_session->proxy,"notify::g-name-owner",G_CALLBACK(on_inhibitor_owner_changed),selected_session);
    PhoshSuspendManager manager={.inhibitors=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,suspend_inhibitor_shutdown)};
    GvcMixerControl mixer={.ready=TRUE,.active=FALSE};on_playback_changed(&manager,NULL,&mixer);g_assert_cmpuint(service.acquires,==,0);
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);
    mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,0);
    SuspendInhibitor *token=g_hash_table_lookup(manager.inhibitors,"audio-playback");g_assert_nonnull(token);wait_clean(token);
    /* Unknown state after idle still protects until complete fresh enumeration. */
    mixer.ready=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);
    guint calls=service.acquires;on_playback_changed(&manager,NULL,&mixer);on_playback_changed(&manager,NULL,&mixer);spin();g_assert_cmpuint(service.acquires,==,calls);
    mixer.ready=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,0);wait_clean(token);
    /* Hotspot and playback have independent reasons/tokens. */
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);
    inhibit_suspend(&manager,"wifi-hotspot","Wi-Fi hotspot active");wait_held(&service,2);
    mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);
    GList *reasons=g_hash_table_get_values(service.held);g_assert_cmpstr(((Lease *)reasons->data)->reason,==,"Wi-Fi hotspot active");g_list_free(reasons);
    uninhibit_suspend(&manager,"wifi-hotspot");wait_held(&service,0);wait_clean(token);
    mixer.capture_ready=TRUE;mixer.capture_active=TRUE;on_capture_changed(&manager,NULL,&mixer);wait_held(&service,1);
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,2);
    inhibit_suspend(&manager,"wifi-hotspot","Wi-Fi hotspot active");wait_held(&service,3);
    mixer.capture_active=FALSE;on_capture_changed(&manager,NULL,&mixer);wait_held(&service,2);
    SuspendInhibitor *capture_token=g_hash_table_lookup(manager.inhibitors,"audio-capture");wait_clean(capture_token);
    mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);wait_clean(token);
    uninhibit_suspend(&manager,"wifi-hotspot");wait_held(&service,0);
    mixer.capture_ready=FALSE;on_capture_changed(&manager,NULL,&mixer);wait_held(&service,1);
    mixer.capture_ready=TRUE;on_capture_changed(&manager,NULL,&mixer);wait_held(&service,0);wait_clean(capture_token);
    /* A quick start/stop must retire an acquisition which is still in flight. */
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_clean(token);wait_held(&service,0);
    /* Failed acquire is visibly unresolved; the real retry source can recover. */
    service.fail_acquire=TRUE;expected_warning="Suspend inhibitor is not acquired";
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_retry(token);
    g_assert_null(token->active);g_assert_cmpuint(g_hash_table_size(service.held),==,0);g_assert_cmpuint(warning_count,==,1);
    service.fail_acquire=FALSE;expected_warning=NULL;retry_now(token);wait_held(&service,1);
    while(token->acquiring) { spin(); }
    g_assert_nonnull(token->active);
    mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_clean(token);wait_held(&service,0);
    for (guint direction=0;direction<2;direction++) {
    gboolean *active=direction ? &mixer.capture_active : &mixer.active;
    void (*policy)(PhoshSuspendManager *,GParamSpec *,GvcMixerControl *)=direction ? on_capture_changed : on_playback_changed;
    SuspendInhibitor *current_token=direction ? capture_token : token;
    guint others=direction ? 2 : 0,playback_cookie=0,hotspot_cookie=0;
    if(direction) {
        mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);wait_held(&service,1);
        inhibit_suspend(&manager,"wifi-hotspot","Wi-Fi hotspot active");wait_held(&service,2);
        playback_cookie=cookie_for_reason(&service,"Audio playback");hotspot_cookie=cookie_for_reason(&service,"Wi-Fi hotspot active");
    }
    /* Resume acquires fresh protection while the old release is uncertain. */
    *active=TRUE;policy(&manager,NULL,&mixer);wait_held(&service,1+others);
    service.hold_release=TRUE;
    *active=FALSE;policy(&manager,NULL,&mixer);
    gint64 release_deadline=g_get_monotonic_time()+3000000;
    while(!service.pending && g_get_monotonic_time()<release_deadline)spin();
    g_assert_nonnull(service.pending);g_assert_nonnull(current_token->retiring);g_assert_null(current_token->active);
    *active=TRUE;policy(&manager,NULL,&mixer);wait_held(&service,2+others);
    while(current_token->acquiring) { spin(); }
    g_assert_nonnull(current_token->active);g_assert_cmpuint(current_token->active->cookie,!=,((SuspendLease *)current_token->retiring->data)->cookie);
    service.hold_release=FALSE;
    g_dbus_method_invocation_return_dbus_error(service.pending,"org.example.Retry","release outcome unknown");g_clear_object(&service.pending);
    wait_held(&service,1+others);
    while(current_token->retiring) { spin(); }
    g_assert_cmpuint(current_token->retry_id,==,0);
    *active=FALSE;policy(&manager,NULL,&mixer);wait_clean(current_token);wait_held(&service,others);
    g_assert_cmpuint(warning_count,==,1);
    if(direction) {
        g_assert_cmpuint(cookie_for_reason(&service,"Audio playback"),==,playback_cookie);
        g_assert_cmpuint(cookie_for_reason(&service,"Wi-Fi hotspot active"),==,hotspot_cookie);
        mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);
        uninhibit_suspend(&manager,"wifi-hotspot");wait_held(&service,0);wait_clean(token);
    }
    }
    /* A stale failed acquisition cannot poison an already-protected new owner. */
    service.hold_acquire=TRUE;mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);
    gint64 pending_deadline=g_get_monotonic_time()+3000000;
    while(!service.pending && g_get_monotonic_time()<pending_deadline) { spin(); }
    g_assert_nonnull(service.pending);
    set_name(server,"ReleaseName");set_name(other,"RequestName");wait_held(&replacement,1);
    gint64 active_deadline=g_get_monotonic_time()+3000000;
    while(!token->active && g_get_monotonic_time()<active_deadline) { spin(); }
    g_assert_nonnull(token->active);
    g_assert_cmpstr(token->active->owner,==,g_dbus_connection_get_unique_name(other));
    expected_warning="Suspend inhibitor is not acquired";
    g_dbus_method_invocation_return_dbus_error(service.pending,"org.example.RetryLate","old acquisition failed");g_clear_object(&service.pending);service.hold_acquire=FALSE;
    while(token->acquiring) { spin(); }
    if(token->acquire_retry || token->retry_id) { g_printerr("FAIL: old-owner failure poisoned replacement protection\n");return 1; }
    expected_warning=NULL;g_assert_cmpuint(warning_count,==,1);
    mixer.active=FALSE;on_playback_changed(&manager,NULL,&mixer);wait_clean(token);wait_held(&replacement,0);
    /* Disposal during acquisition must complete and release the returned cookie. */
    mixer.active=TRUE;on_playback_changed(&manager,NULL,&mixer);suspend_inhibitor_ref(token);
    g_hash_table_destroy(manager.inhibitors);
    wait_clean(token);suspend_inhibitor_unref(token);
    g_assert_cmpuint(service.acquires,==,service.releases);g_assert_cmpuint(g_hash_table_size(service.held),==,0);
    g_assert_cmpuint(replacement.acquires,==,replacement.releases);g_dbus_connection_unregister_object(other,other_reg);g_hash_table_destroy(replacement.held);g_dbus_connection_close_sync(other,NULL,NULL);g_object_unref(other);
    g_dbus_connection_unregister_object(server,reg);g_dbus_node_info_unref(node);g_hash_table_destroy(service.held);
    g_object_unref(selected_session->proxy);g_object_unref(selected_session);g_dbus_connection_close_sync(server,NULL,NULL);g_dbus_connection_close_sync(client,NULL,NULL);g_object_unref(server);g_object_unref(client);g_test_dbus_down(bus);g_object_unref(bus);
    g_log_remove_handler(NULL,log_handler);
    puts("Shared policy: lifecycle, independent reasons, acquisition retry and caller retirement pass");return 0;
}
"""
flags=os.environ.get("GIO_TEST_CFLAGS")
libs=os.environ.get("GIO_TEST_LIBS")
if flags is None:flags=subprocess.check_output(["pkg-config","--cflags","gio-2.0"],text=True)
if libs is None:libs=subprocess.check_output(["pkg-config","--libs","gio-2.0"],text=True)
with tempfile.TemporaryDirectory(prefix="phosh-playback-policy-") as tmp:
    path=Path(tmp)/"policy.c";path.write_text(preamble+api+policy_stub+owned+"\n".join(function(n) for n in ["inhibit_suspend","uninhibit_suspend","on_playback_changed","on_capture_changed"])+main);exe=Path(tmp)/"policy"
    subprocess.run([*shlex.split(os.environ.get("CC","cc")),"-std=c11","-Wall","-Wextra","-Werror",*shlex.split(flags),str(path),*shlex.split(libs),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True,timeout=30)
