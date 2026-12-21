#!/usr/bin/env python3
"""Test the downstream VoLTE hold gate and encoded values without a modem."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

root = Path(sys.argv[1]) / "src"
source = (root / "mm-call-qmi.c").read_text()
cap = (root / "mm-broadband-modem-qmi.c").read_text()
voice = (root / "mm-iface-modem-voice.c").read_text()

# libmm-glib tests use a private bus and do not load the installed policy.
# Check the shipped system bus rules as well as the method declaration.
dbus = Path(os.environ["out"]) / "share/dbus-1"
name = "org.freedesktop.ModemManager1"
call = name + ".Call"
rules = ET.parse(dbus / "system.d" / (name + ".conf"))
default = rules.findall("policy[@context='default']")
assert len(default) == 1
assert any(rule.get("send_destination") == name and rule.get("send_type") == "method_call"
           for rule in default[0].findall("deny"))
for member in ("SetHeld", "JoinMultiparty", "LeaveMultiparty", "Hangup"):
    expected = {"send_destination": name, "send_interface": call, "send_member": member}
    assert any(rule.attrib == expected for rule in default[0].findall("allow")), member
interface = ET.parse(dbus / "interfaces" / (call + ".xml")).find(f"interface[@name='{call}']")
assert interface is not None
method = interface.find("method[@name='SetHeld']")
assert method is not None
assert [(arg.get("type"), arg.get("direction")) for arg in method.findall("arg")] == [("b", "in")]
assert "mm_base_modem_authorize (modem, invocation, MM_AUTHORIZATION_VOICE," in source[source.index("handle_set_held ("):]

test = r"""
#include <libqmi-glib.h>
#include <ModemManager.h>
typedef struct { guint index; gboolean allowed; gboolean group; MMCallState state; } MMBaseCall;
typedef struct { MMBaseCall *first, *second; int count; } MMCallList;
#define mm_base_call_set_multiparty(c,v) ((c)->group = (v))
#define mm_base_call_get_multiparty(c) ((c)->group)
#define mm_base_call_get_state(c) ((c)->state)
#define mm_base_call_get_path(c) ((c)->index)
#define mm_call_list_get_count(l) ((l)->count)
#define mm_call_list_get_call(l,i) ((i)==1 ? (l)->first : (l)->second)
#define MM_GDBUS_CALL(c) (c)
#define mm_base_call_get_index(c) ((c)->index)
#define mm_gdbus_call_set_can_set_held(c, v) ((c)->allowed = (v))
""" + voice[voice.index("static gboolean\nconference_pair ("):voice.index("static void\nprepare_leave_multiparty_foreach (")] + cap[cap.index("static void\nupdate_hold_capability ("):cap.index("static void\nall_call_status_indication_cb (")] + source[source.index("static gboolean\nhold_allowed ("):source.index("static void\nhold_authorized (")] + r"""
int main (void)
{
    MMBaseCall a = {1, FALSE, FALSE, MM_CALL_STATE_HELD};
    MMBaseCall b = {2, FALSE, FALSE, MM_CALL_STATE_ACTIVE};
    MMBaseCall stale = a;
    MMCallList list = {&a, &b, 2};
    g_assert_true (conference_pair (&list, &a, &b, FALSE));
    g_assert_false (conference_pair (&list, &stale, &b, FALSE));
    g_assert_false (conference_pair (&list, &a, NULL, FALSE));
    list.count = 3;
    g_assert_false (conference_pair (&list, &a, &b, FALSE));
    list.count = 2;
    b.state = MM_CALL_STATE_WAITING;
    g_assert_false (conference_pair (&list, &a, &b, FALSE));
    a.state = b.state = MM_CALL_STATE_ACTIVE;
    a.group = TRUE;
    g_assert_false (conference_pair (&list, &a, &b, TRUE));
    b.group = TRUE;
    g_assert_true (conference_pair (&list, &a, &b, TRUE));
    MMBaseCall call = { 7, FALSE, TRUE };
    QmiIndicationVoiceAllCallStatusOutputCallInformationCall info = {
        .id = 7, .type = QMI_VOICE_CALL_TYPE_VOICE_IP, .state = QMI_VOICE_CALL_STATE_CONVERSATION
    };
    GArray one = { (gchar *) &info, 1 };
    update_hold_capability (&call, &one);
    g_assert_true (call.allowed);
    info.state = QMI_VOICE_CALL_STATE_HOLD;
    update_hold_capability (&call, &one);
    g_assert_true (call.allowed);
    QmiIndicationVoiceAllCallStatusOutputCallInformationCall items[2] = {info, info};
    GArray pair = { (gchar *) items, 2 };
    items[1].id = 8;
    update_hold_capability (&call, &pair);
    g_assert_false (call.allowed);
    items[1].state = QMI_VOICE_CALL_STATE_END;
    call.group = TRUE;
    update_hold_capability (&call, &pair);
    g_assert_true (call.allowed && !call.group);
    items[1].state = QMI_VOICE_CALL_STATE_WAITING;
    update_hold_capability (&call, &pair);
    g_assert_false (call.allowed);
    one.len = 1;
    info.multipart_indicator = TRUE;
    update_hold_capability (&call, &one);
    g_assert_false (call.allowed);
    info.multipart_indicator = FALSE;
    info.type = QMI_VOICE_CALL_TYPE_VOICE;
    update_hold_capability (&call, &one);
    g_assert_false (call.allowed);
    info.type = QMI_VOICE_CALL_TYPE_VOICE_IP;
    info.id = 8;
    update_hold_capability (&call, &one);
    g_assert_false (call.allowed);
    info.id = 7;
    info.state = QMI_VOICE_CALL_STATE_WAITING;
    update_hold_capability (&call, &one);
    g_assert_false (call.allowed);
    update_hold_capability (&call, NULL);
    g_assert_false (call.allowed);
    for (int hold = 0; hold <= 1; hold++) {
        MMCallState state = hold ? MM_CALL_STATE_ACTIVE : MM_CALL_STATE_HELD;
        g_autoptr(QmiMessageVoiceManageIpCallsInput) input = hold_input (7, hold);
        guint8 id = 0, op = 0;
        g_assert_true (qmi_message_voice_manage_ip_calls_input_get_service_type (input, &op, NULL));
        g_assert_true (qmi_message_voice_manage_ip_calls_input_get_call_id (input, &id, NULL));
        g_assert_cmpuint (id, ==, 7);
        g_assert_cmpuint (op, ==, (hold ? 12 : 13));
        g_assert_true (hold_allowed (7, 7, TRUE, TRUE, FALSE, state, hold));
        g_assert_false (hold_allowed (0, 0, TRUE, TRUE, FALSE, state, hold));
        g_assert_false (hold_allowed (7, 8, TRUE, TRUE, FALSE, state, hold));
        g_assert_false (hold_allowed (7, 7, FALSE, TRUE, FALSE, state, hold));
        g_assert_false (hold_allowed (7, 7, TRUE, FALSE, FALSE, state, hold));
        g_assert_false (hold_allowed (7, 7, TRUE, TRUE, TRUE, state, hold));
        g_assert_false (hold_allowed (7, 7, TRUE, TRUE, FALSE, state, !hold));
        g_assert_false (hold_allowed (7, 7, TRUE, TRUE, FALSE, MM_CALL_STATE_WAITING, hold));
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory(dir=".") as directory:
    exe = Path(directory).resolve() / "voice-test"
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "qmi-glib"], text=True).split()
    headers = next(Path(os.environ["out"]).glob("include/*/ModemManager.h")).parent
    subprocess.run(["gcc", "-I", str(headers), "-Wall", "-Werror", "-x", "c", "-", "-o", str(exe), *flags],
                   input=test, text=True, check=True)
    subprocess.run([exe], check=True, timeout=5)
print("Targeted VoLTE hold and resume checks passed")
