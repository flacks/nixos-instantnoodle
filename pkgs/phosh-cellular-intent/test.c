/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
typedef bool gboolean;
typedef struct { bool running, requested; } NMClient;
typedef struct { NMClient *nmclient; } PhoshWWanManagerPrivate;
typedef struct { PhoshWWanManagerPrivate priv; } PhoshWWanManager;
typedef PhoshWWanManager PhoshWWan;
typedef void PhoshShell;
typedef void PhoshQuickSettings;
typedef void PhoshQuickSetting;
typedef void GParamSpec;
static PhoshWWanManager manager;
static bool actual_modem_enabled;
static unsigned writes, notices;
static int property_ids[2];
static GParamSpec *props[] = { &property_ids[0], &property_ids[1] };
enum { PROP_RADIO_AVAILABLE, PROP_RADIO_ENABLED };
#define FALSE false
#define PHOSH_IS_WWAN_MANAGER(s) ((s) == &manager)
#define PHOSH_IS_WWAN(s) PHOSH_IS_WWAN_MANAGER(s)
#define PHOSH_WWAN_MANAGER(s) ((PhoshWWanManager *)(s))
#define G_OBJECT(s) (s)
#define g_return_val_if_fail(c,v) do { if (!(c)) return (v); } while (0)
#define g_return_if_fail(c) assert(c)
static PhoshWWanManagerPrivate *phosh_wwan_manager_get_instance_private(PhoshWWanManager *s) { return &s->priv; }
static bool nm_client_get_nm_running(NMClient *c) { return c->running; }
static bool nm_client_wwan_get_enabled(NMClient *c) { return c->requested; }
static void g_object_notify_by_pspec(void *s, GParamSpec *p) { assert(s == &manager && (p == props[0] || p == props[1])); notices++; }
static PhoshShell *phosh_shell_get_default(void) { return &manager; }
static PhoshWWan *phosh_shell_get_wwan(PhoshShell *s) { assert(s == &manager); return &manager; }
static bool phosh_wwan_is_enabled(PhoshWWan *s) { assert(s == &manager); return actual_modem_enabled; }
static void phosh_wwan_set_enabled(PhoshWWan *s, bool enabled) { assert(s == &manager && s->priv.nmclient); writes++; s->priv.nmclient->requested = enabled; }
/* RADIO GETTERS */
/* RADIO NOTIFY */
/* ACTUAL CLICK HANDLER */
int main(void)
{
  NMClient client = { .running = true };
#ifdef TEST_RADIO_API
  assert(!phosh_wwan_manager_get_radio_available(&manager));
  assert(!phosh_wwan_manager_get_radio_enabled(&manager));
#endif
  manager.priv.nmclient = &client;
  actual_modem_enabled = false;
  on_wwan_clicked(NULL, NULL);
  assert(client.requested && writes == 1);
  on_wwan_clicked(NULL, NULL);
  assert(!client.requested && writes == 2); /* Cancel On before MM appears. */
  actual_modem_enabled = true;
  on_wwan_clicked(NULL, NULL);
  assert(client.requested && writes == 3); /* Actual modem state is not intent. */
#ifdef TEST_RADIO_API
  assert(phosh_wwan_manager_get_radio_available(&manager));
  assert(phosh_wwan_manager_get_radio_enabled(&manager));
  client.requested = false;
  on_radio_intent_changed(&manager, NULL, &client);
  assert(notices == 2 && !phosh_wwan_manager_get_radio_enabled(&manager));
  client.requested = true;
  client.running = false;
  on_radio_intent_changed(&manager, NULL, &client);
  assert(notices == 4 && !phosh_wwan_manager_get_radio_available(&manager));
  assert(!phosh_wwan_manager_get_radio_enabled(&manager) && client.requested);
  assert(writes == 3); /* Reads and bus loss do not mutate the user's choice. */
  client.running = true;
  assert(phosh_wwan_manager_get_radio_enabled(&manager));
#endif
  puts("PASS: Cellular intent remains controllable without ModemManager");
  return 0;
}
