/* A compass rose that displays the OnePlus 8's stock compass heading.
 *
 * The heading comes from iio-sensor-proxy (net.hadess.SensorProxy.Compass),
 * the same source waydroid-sensord forwards to Android, so the app is a
 * direct check of what Android receives.
 */
#include <gtk/gtk.h>
#include <math.h>

#define PROXY "net.hadess.SensorProxy"
#define COMPASS_PATH "/net/hadess/SensorProxy/Compass"
#define COMPASS_IFACE "net.hadess.SensorProxy.Compass"

static double heading = -1;
static GtkWidget *area;

/* iio-sensor-proxy only keeps the heading current while a client watches for
 * changes; reading the cached property alone returns a frozen value. */
static void on_properties_changed(GDBusConnection *connection, const char *sender,
                                  const char *path, const char *interface,
                                  const char *signal, GVariant *parameters,
                                  gpointer data) {
  (void)connection; (void)sender; (void)path; (void)interface; (void)signal;
  (void)data;
  /* Child values are owned, unlike the borrowed ones from a '&' format,
   * which must never be unreffed. */
  GVariant *changed = g_variant_get_child_value(parameters, 0);
  GVariant *values = g_variant_get_child_value(parameters, 1);
  if (strcmp(g_variant_get_string(changed, NULL), COMPASS_IFACE) != 0) {
    g_variant_unref(values);
    g_variant_unref(changed);
    return;
  }
  g_variant_unref(changed);
  GVariant *value = g_variant_lookup_value(values, "CompassHeading", G_VARIANT_TYPE_DOUBLE);
  g_variant_unref(values);
  if (!value) return;
  heading = g_variant_get_double(value);
  g_variant_unref(value);
  gtk_widget_queue_draw(area);
}

static gboolean read_heading(gpointer data) {
  (void)data;
  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(
      g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL), PROXY, COMPASS_PATH,
      "org.freedesktop.DBus.Properties", "Get",
      g_variant_new("(ss)", COMPASS_IFACE, "CompassHeading"), G_VARIANT_TYPE("(v)"),
      G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
  if (!reply) {
    g_clear_error(&error);
    return G_SOURCE_REMOVE;
  }
  GVariant *inner = NULL;
  g_variant_get(reply, "(v)", &inner);
  heading = g_variant_get_double(inner);
  g_variant_unref(inner);
  g_variant_unref(reply);
  gtk_widget_queue_draw(area);
  return G_SOURCE_REMOVE;
}

static void draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                 gpointer data) {
  (void)area;
  (void)data;
  const double cx = width / 2.0, cy = height / 2.0 - 8;
  const double radius = (width < height ? width : height) / 2.0 - 24;

  /* Dark backdrop with a soft radial glow behind the dial. */
  cairo_pattern_t *backdrop = cairo_pattern_create_radial(cx, cy, 0, cx, cy, height);
  cairo_pattern_add_color_stop_rgb(backdrop, 0, 0.18, 0.19, 0.23);
  cairo_pattern_add_color_stop_rgb(backdrop, 1, 0.07, 0.07, 0.09);
  cairo_set_source(cr, backdrop);
  cairo_paint(cr);
  cairo_pattern_destroy(backdrop);

  /* Metallic dial face. */
  cairo_pattern_t *face = cairo_pattern_create_radial(cx, cy - radius * 0.3, radius * 0.1,
                                                      cx, cy, radius);
  cairo_pattern_add_color_stop_rgb(face, 0, 0.30, 0.31, 0.35);
  cairo_pattern_add_color_stop_rgb(face, 1, 0.12, 0.12, 0.14);
  cairo_arc(cr, cx, cy, radius, 0, 2 * M_PI);
  cairo_set_source(cr, face);
  cairo_fill(cr);
  cairo_pattern_destroy(face);

  /* Tick marks every 15 degrees, longer every 45, a ring at the edge. */
  for (int i = 0; i < 72; i++) {
    double angle = i * M_PI / 36;
    double length = i % 3 == 0 ? radius * 0.08 : radius * 0.04;
    cairo_set_line_width(cr, i % 3 == 0 ? 2.0 : 1.0);
    cairo_set_source_rgba(cr, 0.8, 0.8, 0.85, i % 3 == 0 ? 0.85 : 0.45);
    cairo_move_to(cr, cx + sin(angle) * radius * 0.9, cy - cos(angle) * radius * 0.9);
    cairo_line_to(cr, cx + sin(angle) * (radius * 0.9 - length),
                  cy - cos(angle) * (radius * 0.9 - length));
    cairo_stroke(cr);
  }
  cairo_set_line_width(cr, 2.5);
  cairo_set_source_rgb(cr, 0.75, 0.76, 0.8);
  cairo_arc(cr, cx, cy, radius, 0, 2 * M_PI);
  cairo_stroke(cr);

  cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, radius / 5.5);
  const char *names[] = {"N", "E", "S", "W"};
  for (int i = 0; i < 4; i++) {
    double angle = i * M_PI / 2;
    double x = cx + sin(angle) * radius * 0.68;
    double y = cy - cos(angle) * radius * 0.68;
    cairo_text_extents_t ext;
    cairo_text_extents(cr, names[i], &ext);
    if (i == 0)
      cairo_set_source_rgb(cr, 0.95, 0.35, 0.30);
    else
      cairo_set_source_rgb(cr, 0.85, 0.86, 0.9);
    cairo_move_to(cr, x - ext.width / 2 - ext.x_bearing, y - ext.height / 2 - ext.y_bearing);
    cairo_show_text(cr, names[i]);
  }

  if (heading >= 0) {
    /* The dial is fixed and the needle points north, so it turns against
     * the heading. */
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    /* The heading is where the phone points, so the needle points there. */
    cairo_rotate(cr, heading * M_PI / 180.0);
    const double tip = radius * 0.62, waist = radius * 0.11;
    /* North half in warm red, south half in pale steel. */
    cairo_pattern_t *north = cairo_pattern_create_linear(0, -tip, 0, 0);
    cairo_pattern_add_color_stop_rgb(north, 0, 1.0, 0.42, 0.35);
    cairo_pattern_add_color_stop_rgb(north, 1, 0.75, 0.16, 0.14);
    cairo_move_to(cr, 0, -tip);
    cairo_line_to(cr, waist, 0);
    cairo_line_to(cr, -waist, 0);
    cairo_close_path(cr);
    cairo_set_source(cr, north);
    cairo_fill(cr);
    cairo_pattern_destroy(north);
    cairo_pattern_t *south = cairo_pattern_create_linear(0, tip, 0, 0);
    cairo_pattern_add_color_stop_rgb(south, 0, 0.92, 0.93, 0.96);
    cairo_pattern_add_color_stop_rgb(south, 1, 0.55, 0.57, 0.62);
    cairo_move_to(cr, 0, tip);
    cairo_line_to(cr, waist, 0);
    cairo_line_to(cr, -waist, 0);
    cairo_close_path(cr);
    cairo_set_source(cr, south);
    cairo_fill(cr);
    cairo_pattern_destroy(south);
    cairo_restore(cr);
    cairo_arc(cr, cx, cy, radius * 0.07, 0, 2 * M_PI);
    cairo_set_source_rgb(cr, 0.12, 0.12, 0.14);
    cairo_fill(cr);
    cairo_arc(cr, cx, cy, radius * 0.035, 0, 2 * M_PI);
    cairo_set_source_rgb(cr, 0.85, 0.86, 0.9);
    cairo_fill(cr);
  }

  char text[64];
  if (heading >= 0) {
    /* Comparisons can be judged against this, independent of the drawing. */
    static const char *const directions[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    snprintf(text, sizeof text, "%.1f°  %s", heading,
             directions[(int) floor((heading + 22.5) / 45) % 8]);
  } else {
    snprintf(text, sizeof text, "no compass");
  }
  cairo_set_source_rgb(cr, 0.85, 0.86, 0.9);
  cairo_set_font_size(cr, radius / 5);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, text, &ext);
  cairo_move_to(cr, cx - ext.width / 2 - ext.x_bearing, height - 18);
  cairo_show_text(cr, text);
}

/* The compass claim lives on the Compass object, not the main one. */
static void claim(GDBusConnection *bus, const char *method) {
  GError *error = NULL;
  const char *path = strstr(method, "Compass") ? COMPASS_PATH : "/net/hadess/SensorProxy";
  const char *iface = strstr(method, "Compass") ? COMPASS_IFACE : PROXY;
  GVariant *reply = g_dbus_connection_call_sync(
      bus, PROXY, path, iface, method,
      NULL, G_VARIANT_TYPE_UNIT, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
  if (!reply) {
    g_warning("%s: %s", method, error->message);
    g_clear_error(&error);
    return;
  }
  g_variant_unref(reply);
}

static void shutdown_app(GtkApplication *app, gpointer data) {
  (void)app;
  (void)data;
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
  claim(bus, "ReleaseCompass");
  claim(bus, "ReleaseAccelerometer");
}

static void activate(GtkApplication *app, gpointer data) {
  (void)data;
  GtkWidget *window = gtk_application_window_new(app);
  gtk_window_set_title(GTK_WINDOW(window), "Compass");
  gtk_window_set_default_size(GTK_WINDOW(window), 360, 420);
  area = gtk_drawing_area_new();
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw, NULL, NULL);
  gtk_window_set_child(GTK_WINDOW(window), area);
  GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
  /* The proxy only computes the heading while a client holds the claim. */
  claim(bus, "ClaimCompass");
  claim(bus, "ClaimAccelerometer");
  g_dbus_connection_signal_subscribe(
      bus, PROXY, "org.freedesktop.DBus.Properties", "PropertiesChanged",
      COMPASS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_properties_changed, NULL, NULL);
  g_signal_connect(app, "shutdown", G_CALLBACK(shutdown_app), NULL);
  read_heading(NULL);
  gtk_window_present(GTK_WINDOW(window));
}

int main(int argc, char **argv) {
  GtkApplication *app = gtk_application_new("org.mobilelinux.Compass", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  return status;
}
