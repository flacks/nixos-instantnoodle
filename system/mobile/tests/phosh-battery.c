/* Exercise the phone's actual battery callback with an offline UpDevice.
 * The main loop never runs, so Phosh does not contact the system bus. */
#include "battery-manager.c"

static void
count_change (GObject *object, GParamSpec *pspec, guint *count)
{
  (*count)++;
}

static void
check (PhoshBatteryManager *manager, UpDevice *device,
       UpDeviceState state, guint percent, const char *icon)
{
  g_autofree char *actual = NULL;
  guint displayed;

  g_object_set (device, "state", state, "percentage", (double) percent, NULL);
  on_property_changed (manager, NULL, device);
  g_object_get (manager, "icon-name", &actual, "percent", &displayed, NULL);
  g_assert_cmpuint (displayed, ==, percent);
  g_assert_cmpstr (actual, ==, icon);
}

int
main (void)
{
  g_autoptr (PhoshBatteryManager) manager = phosh_battery_manager_new ();
  g_autoptr (UpDevice) device = up_device_new ();
  guint icons = 0, labels = 0;

  g_signal_connect (manager, "notify::icon-name", G_CALLBACK (count_change), &icons);
  g_signal_connect (manager, "notify::percent", G_CALLBACK (count_change), &labels);
  check (manager, device, UP_DEVICE_STATE_CHARGING, 99, "battery-level-90-charging-symbolic");
  check (manager, device, UP_DEVICE_STATE_CHARGING, 100, "battery-level-100-charged-symbolic");
  check (manager, device, UP_DEVICE_STATE_FULLY_CHARGED, 100, "battery-level-100-symbolic");
  g_assert_cmpuint (icons, ==, 3);
  g_assert_cmpuint (labels, ==, 2);
  check (manager, device, UP_DEVICE_STATE_DISCHARGING, 100, "battery-level-100-symbolic");
  check (manager, device, UP_DEVICE_STATE_CHARGING, 100, "battery-level-100-charged-symbolic");
  g_assert_cmpuint (icons, ==, 4);
  g_assert_cmpuint (labels, ==, 2);
  check (manager, device, UP_DEVICE_STATE_FULLY_CHARGED, 80, "battery-level-80-symbolic");
  check (manager, device, UP_DEVICE_STATE_PENDING_CHARGE, 80, "battery-level-80-symbolic");
  check (manager, device, UP_DEVICE_STATE_CHARGING, 93, "battery-level-90-charging-symbolic");
  check (manager, device, UP_DEVICE_STATE_PENDING_CHARGE, 93, "battery-level-90-symbolic");
  check (manager, device, UP_DEVICE_STATE_CHARGING, 75, "battery-level-70-charging-symbolic");
  return 0;
}
