#!/usr/bin/env python3
"""Exercise actual owner-bound SessionManager code with a real private GIO bus."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile

root=Path(sys.argv[1])
source=(root/"src/session-manager.c").read_text()
begin=source.find("/* Owner-bound suspend inhibition.")
end=source.find("/* End owner-bound suspend inhibition. */",begin)
assert begin>=0 and end>begin, "Missing owner-bound asynchronous inhibition API"
actual=source[begin:end]
assert "phosh_session_manager_dup_inhibitor_owner (" in actual, "Missing session owner-change visibility"
preamble=r"""
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#define PHOSH_APP_ID "mobi.phosh.Shell"
typedef guint PhoshSessionManagerFlags;
typedef struct { GObject parent; GDBusProxy *proxy; GHashTable *owned_inhibitors; } PhoshSessionManager;
typedef struct { GObjectClass parent; } PhoshSessionManagerClass;
G_DEFINE_TYPE(PhoshSessionManager, phosh_session_manager, G_TYPE_OBJECT)
static void phosh_session_manager_init(PhoshSessionManager *s) { (void)s; }
char *phosh_session_manager_dup_inhibitor_owner(PhoshSessionManager *s);
#define PHOSH_SESSION_MANAGER_PROP_INHIBITOR_OWNER 2
static GParamSpec *props[3];
static void owner_property(GObject *o,guint id,GValue *v,GParamSpec *p) { (void)id;(void)p;g_value_take_string(v,phosh_session_manager_dup_inhibitor_owner((PhoshSessionManager *)o)); }
static void fixture_dispose(GObject *object) {
    PhoshSessionManager *s=(PhoshSessionManager *)object;
    g_clear_pointer(&s->owned_inhibitors,g_hash_table_unref);
    G_OBJECT_CLASS(phosh_session_manager_parent_class)->dispose(object);
}
static void phosh_session_manager_class_init(PhoshSessionManagerClass *c) {
    GObjectClass *object=G_OBJECT_CLASS(c);object->get_property=owner_property;object->dispose=fixture_dispose;
    props[2]=g_param_spec_string("inhibitor-owner","Owner","Owner",NULL,G_PARAM_READABLE);
    g_object_class_install_property(object,2,props[2]);
}
#define PHOSH_IS_SESSION_MANAGER(s) (G_IS_OBJECT(s))
#define PHOSH_SESSION_MANAGER(s) ((PhoshSessionManager *)(s))
"""
main=r"""
typedef struct { guint acquired,released,cookie; gboolean fail_release; GCancellable *cancel_after_acquire,*cancel_after_release; const char *unique; } Service;
static const char xml[]="<node><interface name='org.gnome.SessionManager'><method name='Inhibit'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='u' direction='out'/></method><method name='Uninhibit'><arg type='u' direction='in'/></method></interface></node>";
static void handle(GDBusConnection *c,const char *sender,const char *path,const char *iface,const char *method,GVariant *args,GDBusMethodInvocation *inv,gpointer data) {
    (void)c;(void)sender;(void)path;(void)iface;
    Service *s=data;
    g_assert_cmpstr(g_dbus_message_get_destination(g_dbus_method_invocation_get_message(inv)),==,s->unique);
    if (!strcmp(method,"Inhibit")) {
        const char *app,*reason;guint xid,flags;g_variant_get(args,"(&su&su)",&app,&xid,&reason,&flags);
        g_assert_cmpstr(app,==,PHOSH_APP_ID);g_assert_cmpuint(xid,==,0);g_assert_cmpuint(flags,==,4);g_assert_cmpstr(reason,==,"Audio playback");
        s->acquired++;g_dbus_method_invocation_return_value(inv,g_variant_new("(u)",s->cookie));if(s->cancel_after_acquire)g_cancellable_cancel(s->cancel_after_acquire);
    } else {
        guint cookie;g_variant_get(args,"(u)",&cookie);g_assert_cmpuint(cookie,==,s->cookie);
        if(s->fail_release) { g_dbus_method_invocation_return_dbus_error(inv,"org.example.Retry","retry this owned cookie");return; }
        s->released++;g_dbus_method_invocation_return_value(inv,g_variant_new("()"));if(s->cancel_after_release)g_cancellable_cancel(s->cancel_after_release);
    }
}
static const GDBusInterfaceVTable vtable={.method_call=handle};
static guint owner_notifications;
static void owner_changed(GObject *object,GParamSpec *spec,gpointer data) { (void)object;(void)spec;(void)data;owner_notifications++; }
static GAsyncResult *finished;
static void done(GObject *s,GAsyncResult *res,gpointer data) { (void)s;(void)data;finished=g_object_ref(res); }
static void wait_done(void) { while(!finished)g_main_context_iteration(NULL,TRUE); }
static GDBusConnection *connection(const char *address) {
    GError *error=NULL;GDBusConnection *c=g_dbus_connection_new_for_address_sync(address,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT|G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,NULL,NULL,&error);g_assert_no_error(error);return c;
}
static void name(GDBusConnection *c,const char *method) {
    GError *error=NULL;GVariant *reply=g_dbus_connection_call_sync(c,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus",method,!strcmp(method,"RequestName")?g_variant_new("(su)","org.gnome.SessionManager",0u):g_variant_new("(s)","org.gnome.SessionManager"),G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,3000,NULL,&error);g_assert_no_error(error);g_variant_unref(reply);
}
int main(void) {
    GTestDBus *bus=g_test_dbus_new(G_TEST_DBUS_NONE);g_test_dbus_up(bus);const char *address=g_test_dbus_get_bus_address(bus);
    GDBusConnection *a=connection(address),*b=connection(address),*client=connection(address);
    Service sa={.cookie=71,.unique=g_dbus_connection_get_unique_name(a)},sb={.cookie=83,.unique=g_dbus_connection_get_unique_name(b)};
    GError *error=NULL;GDBusNodeInfo *node=g_dbus_node_info_new_for_xml(xml,&error);g_assert_no_error(error);
    guint ra=g_dbus_connection_register_object(a,"/org/gnome/SessionManager",node->interfaces[0],&vtable,&sa,NULL,&error);g_assert_no_error(error);
    guint rb=g_dbus_connection_register_object(b,"/org/gnome/SessionManager",node->interfaces[0],&vtable,&sb,NULL,&error);g_assert_no_error(error);
    name(a,"RequestName");PhoshSessionManager *sm=g_object_new(phosh_session_manager_get_type(),NULL);
    sm->proxy=g_dbus_proxy_new_sync(client,G_DBUS_PROXY_FLAGS_DO_NOT_LOAD_PROPERTIES|G_DBUS_PROXY_FLAGS_DO_NOT_CONNECT_SIGNALS,NULL,"org.gnome.SessionManager","/org/gnome/SessionManager","org.gnome.SessionManager",NULL,&error);g_assert_no_error(error);
    char *selected=phosh_session_manager_dup_inhibitor_owner(sm);g_assert_cmpstr(selected,==,sa.unique);g_free(selected);
    g_signal_connect(sm,"notify::inhibitor-owner",G_CALLBACK(owner_changed),NULL);
    g_signal_connect(sm->proxy,"notify::g-name-owner",G_CALLBACK(on_inhibitor_owner_changed),sm);
    phosh_session_manager_inhibit_owned_async(sm,sa.unique,4,"Audio playback",NULL,done,NULL);
    name(a,"ReleaseName");name(b,"RequestName");wait_done();
    guint cookie=phosh_session_manager_inhibit_owned_finish(sm,finished,&error);g_assert_no_error(error);g_assert_cmpuint(cookie,==,71);g_clear_object(&finished);
    while(g_main_context_iteration(NULL,FALSE));
    g_object_get(sm,"inhibitor-owner",&selected,NULL);g_assert_cmpstr(selected,==,sb.unique);g_free(selected);g_assert_cmpuint(owner_notifications,>,0);
    phosh_session_manager_uninhibit_owned_async(sm,sa.unique,cookie,NULL,done,NULL);wait_done();
    g_assert_true(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_no_error(error);g_clear_object(&finished);
    g_assert_cmpuint(sa.acquired,==,1);g_assert_cmpuint(sa.released,==,1);g_assert_cmpuint(sb.released,==,0);
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,83);g_assert_no_error(error);g_clear_object(&finished);
    sb.fail_release=TRUE;
    phosh_session_manager_uninhibit_owned_async(sm,sb.unique,83,NULL,done,NULL);wait_done();
    g_assert_true(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_no_error(error);g_clear_object(&finished);
    g_assert_cmpuint(g_hash_table_size(sm->owned_inhibitors),==,0);
    g_assert_cmpuint(sb.released,==,0);sb.fail_release=FALSE;
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,83);g_assert_no_error(error);g_clear_object(&finished);
    phosh_session_manager_uninhibit_owned_async(sm,sb.unique,83,NULL,done,NULL);wait_done();
    g_assert_true(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_no_error(error);g_clear_object(&finished);
    sb.cookie=0;
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,0);g_assert_error(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA);g_clear_error(&error);g_clear_object(&finished);sb.cookie=83;
    phosh_session_manager_inhibit_owned_async(sm,"org.gnome.SessionManager",4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,0);g_assert_nonnull(error);g_clear_error(&error);g_clear_object(&finished);
    GCancellable *cancel=g_cancellable_new();sb.cancel_after_acquire=cancel;
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",cancel,done,NULL);wait_done();
    guint late_cookie=phosh_session_manager_inhibit_owned_finish(sm,finished,&error);
    if(!late_cookie) { g_printerr("FAIL: cancellation lost a server-created cookie: %s\n",error?error->message:"no error");return 1; }
    g_assert_no_error(error);g_assert_cmpuint(late_cookie,==,83);g_clear_object(&finished);sb.cancel_after_acquire=NULL;g_object_unref(cancel);
    cancel=g_cancellable_new();sb.cancel_after_release=cancel;
    phosh_session_manager_uninhibit_owned_async(sm,sb.unique,late_cookie,cancel,done,NULL);wait_done();
    g_assert_true(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_no_error(error);g_clear_object(&finished);sb.cancel_after_release=NULL;g_object_unref(cancel);
    cancel=g_cancellable_new();g_cancellable_cancel(cancel);guint acquired_before=sb.acquired;
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",cancel,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,0);g_assert_error(error,G_IO_ERROR,G_IO_ERROR_CANCELLED);g_clear_error(&error);g_clear_object(&finished);g_object_unref(cancel);
    g_assert_cmpuint(sb.acquired,==,acquired_before);
    phosh_session_manager_uninhibit_owned_async(sm,sb.unique,0,NULL,done,NULL);wait_done();
    g_assert_false(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_error(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT);g_clear_error(&error);g_clear_object(&finished);
    phosh_session_manager_inhibit_owned_async(sm,sa.unique,4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,71);g_assert_no_error(error);g_clear_object(&finished);
    g_dbus_connection_close_sync(a,NULL,NULL);
    phosh_session_manager_uninhibit_owned_async(sm,sa.unique,71,NULL,done,NULL);wait_done();
    gboolean retired=phosh_session_manager_uninhibit_owned_finish(sm,finished,&error);
    if(!retired) { g_printerr("FAIL: confirmed absent owner did not retire its token: %s\n",error?error->message:"no error");return 1; }
    g_assert_no_error(error);g_clear_object(&finished);
    phosh_session_manager_inhibit_owned_async(sm,sb.unique,4,"Audio playback",NULL,done,NULL);wait_done();
    g_assert_cmpuint(phosh_session_manager_inhibit_owned_finish(sm,finished,&error),==,83);g_assert_no_error(error);g_clear_object(&finished);
    g_dbus_connection_close_sync(client,NULL,NULL);
    phosh_session_manager_uninhibit_owned_async(sm,sb.unique,83,NULL,done,NULL);wait_done();
    g_assert_true(phosh_session_manager_uninhibit_owned_finish(sm,finished,&error));g_assert_no_error(error);g_clear_object(&finished);
    g_assert_cmpuint(g_hash_table_size(sm->owned_inhibitors),==,0);
    g_dbus_connection_unregister_object(a,ra);g_dbus_connection_unregister_object(b,rb);g_object_unref(sm->proxy);g_object_unref(sm);
    g_dbus_node_info_unref(node);g_dbus_connection_close_sync(a,NULL,NULL);g_dbus_connection_close_sync(b,NULL,NULL);g_dbus_connection_close_sync(client,NULL,NULL);g_object_unref(a);g_object_unref(b);g_object_unref(client);g_test_dbus_down(bus);g_object_unref(bus);
    puts("Private GIO bus: ownership, replacement, retry, cancellation and retirement cases pass");return 0;
}
"""
flags=os.environ.get("GIO_TEST_CFLAGS")
libs=os.environ.get("GIO_TEST_LIBS")
if flags is None:flags=subprocess.check_output(["pkg-config","--cflags","gio-2.0"],text=True)
if libs is None:libs=subprocess.check_output(["pkg-config","--libs","gio-2.0"],text=True)
with tempfile.TemporaryDirectory(prefix="phosh-inhibit-") as tmp:
    path=Path(tmp)/"session.c";path.write_text(preamble+actual+main);exe=Path(tmp)/"session"
    subprocess.run([*shlex.split(os.environ.get("CC","cc")),"-std=c11","-Wall","-Wextra","-Werror",*shlex.split(flags),str(path),*shlex.split(libs),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True,timeout=30)
