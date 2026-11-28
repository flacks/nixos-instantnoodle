/* An offline compass rose backed by iio-sensor-proxy. */
#include <gtk/gtk.h>
#include <math.h>

#define SENSOR_PROXY "net.hadess.SensorProxy"
#define COMPASS_PATH "/net/hadess/SensorProxy/Compass"
#define COMPASS_INTERFACE "net.hadess.SensorProxy.Compass"

static double heading = -1;
static GtkWidget *area;
static GDBusProxy *sensor_proxy;
static GCancellable *sensor_calls;
static char *claim_owner;
static gboolean claimed;

static void update_heading(void) {
  double next = -1;
  if (claimed) {
    g_autoptr(GVariant) available = g_dbus_proxy_get_cached_property(sensor_proxy, "HasCompass");
    g_autoptr(GVariant) value = g_dbus_proxy_get_cached_property(sensor_proxy, "CompassHeading");
    if (available && g_variant_is_of_type(available, G_VARIANT_TYPE_BOOLEAN) &&
        g_variant_get_boolean(available) && value && g_variant_is_of_type(value, G_VARIANT_TYPE_DOUBLE)) {
      double sample = g_variant_get_double(value);
      if (isfinite(sample) && sample >= 0 && sample <= 360)
        next = sample == 360 ? 0 : sample;
    }
  }
  if (heading != next) {
    heading = next;
    g_debug("Magnetic heading %.2f", heading);
    gtk_widget_queue_draw(area);
  }
}

static void on_claim_ready(GObject *source, GAsyncResult *result, gpointer data) {
  g_autofree char *owner = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
  if (g_strcmp0(owner, claim_owner) != 0)
    return;
  claimed = reply != NULL;
  if (error)
    g_warning("Could not claim the compass (%s)", error->message);
  update_heading();
}

static void on_owner_changed(GDBusProxy *proxy, GParamSpec *property, gpointer data) {
  (void)property;
  (void)data;
  g_autofree char *owner = g_dbus_proxy_get_name_owner(proxy);
  if (g_strcmp0(owner, claim_owner) == 0)
    return;
  g_free(claim_owner);
  claim_owner = g_strdup(owner);
  claimed = FALSE;
  update_heading();
  if (owner)
    g_dbus_connection_call(g_dbus_proxy_get_connection(proxy), owner, COMPASS_PATH,
                           COMPASS_INTERFACE, "ClaimCompass", NULL, G_VARIANT_TYPE_UNIT,
                           G_DBUS_CALL_FLAGS_NONE, 3000, sensor_calls, on_claim_ready, g_strdup(owner));
}

static void on_properties_changed(GDBusProxy *proxy, GVariant *changed,
                                  const char *const *invalidated, gpointer data) {
  (void)proxy;
  (void)changed;
  (void)invalidated;
  (void)data;
  update_heading();
}

static void on_proxy_ready(GObject *source, GAsyncResult *result, gpointer data) {
  (void)source;
  (void)data;
  g_autoptr(GError) error = NULL;
  sensor_proxy = g_dbus_proxy_new_for_bus_finish(result, &error);
  if (!sensor_proxy) {
    if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_warning("Could not connect to the compass (%s)", error->message);
    return;
  }
  g_signal_connect(sensor_proxy, "notify::g-name-owner", G_CALLBACK(on_owner_changed), NULL);
  g_signal_connect(sensor_proxy, "g-properties-changed", G_CALLBACK(on_properties_changed), NULL);
  on_owner_changed(sensor_proxy, NULL, NULL);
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
    snprintf(text, sizeof text, "%.1f°  %s  magnetic", heading,
             directions[(int) floor((heading + 22.5) / 45) % 8]);
  } else {
    snprintf(text, sizeof text, "Compass unavailable");
  }
  cairo_set_source_rgb(cr, 0.85, 0.86, 0.9);
  cairo_set_font_size(cr, radius / 6);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, text, &ext);
  cairo_move_to(cr, cx - ext.width / 2 - ext.x_bearing, height - 18);
  cairo_show_text(cr, text);
}

static void shutdown_app(GtkApplication *app, gpointer data) {
  (void)app;
  (void)data;
  if (sensor_calls)
    g_cancellable_cancel(sensor_calls);
  if (claimed)
    g_dbus_connection_call(g_dbus_proxy_get_connection(sensor_proxy), claim_owner, COMPASS_PATH,
                           COMPASS_INTERFACE, "ReleaseCompass", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_clear_object(&sensor_proxy);
  g_clear_object(&sensor_calls);
  g_clear_pointer(&claim_owner, g_free);
}

static void activate(GtkApplication *app, gpointer data) {
  (void)data;
  GtkWindow *active = gtk_application_get_active_window(app);
  if (active) {
    gtk_window_present(active);
    return;
  }
  GtkWidget *window = gtk_application_window_new(app);
  gtk_window_set_title(GTK_WINDOW(window), "Compass");
  gtk_window_set_default_size(GTK_WINDOW(window), 360, 420);
  area = gtk_drawing_area_new();
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw, NULL, NULL);
  gtk_window_set_child(GTK_WINDOW(window), area);
  sensor_calls = g_cancellable_new();
  g_dbus_proxy_new_for_bus(G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL,
                           SENSOR_PROXY, COMPASS_PATH, COMPASS_INTERFACE, sensor_calls,
                           on_proxy_ready, NULL);
  gtk_window_present(GTK_WINDOW(window));
}

int main(int argc, char **argv) {
  GtkApplication *app = gtk_application_new("org.mobilelinux.Compass", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_signal_connect(app, "shutdown", G_CALLBACK(shutdown_app), NULL);
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  return status;
}
