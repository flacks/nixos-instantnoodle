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

static gboolean read_heading(gpointer area) {
  GError *error = NULL;
  GVariant *reply = g_dbus_connection_call_sync(
      g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL), PROXY, COMPASS_PATH,
      "org.freedesktop.DBus.Properties", "Get",
      g_variant_new("(ss)", COMPASS_IFACE, "CompassHeading"), G_VARIANT_TYPE("(v)"),
      G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &error);
  if (!reply) {
    g_clear_error(&error);
    return G_SOURCE_CONTINUE;
  }
  GVariant *inner = NULL;
  g_variant_get(reply, "(v)", &inner);
  double value = g_variant_get_double(inner);
  g_variant_unref(inner);
  g_variant_unref(reply);
  if (value != heading) {
    heading = value;
    gtk_widget_queue_draw(GTK_WIDGET(area));
  }
  return G_SOURCE_CONTINUE;
}

static void draw(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                 gpointer data) {
  (void)area;
  (void)data;
  const double cx = width / 2.0, cy = height / 2.0;
  const double radius = (width < height ? width : height) / 2.0 - 16;
  cairo_set_source_rgb(cr, 0.15, 0.15, 0.17);
  cairo_paint(cr);
  cairo_set_line_width(cr, 2);
  cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
  cairo_arc(cr, cx, cy, radius, 0, 2 * M_PI);
  cairo_stroke(cr);
  cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, radius / 5);
  const char *names[] = {"N", "E", "S", "W"};
  for (int i = 0; i < 4; i++) {
    double angle = i * M_PI / 2;
    double x = cx + sin(angle) * radius * 0.78;
    double y = cy - cos(angle) * radius * 0.78;
    cairo_text_extents_t ext;
    cairo_text_extents(cr, names[i], &ext);
    cairo_move_to(cr, x - ext.width / 2 - ext.x_bearing, y - ext.height / 2 - ext.y_bearing);
    cairo_show_text(cr, names[i]);
  }
  if (heading >= 0) {
    /* The needle points north, so it rotates against the heading. */
    double angle = -heading * M_PI / 180.0;
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_rotate(cr, angle);
    cairo_set_source_rgb(cr, 0.9, 0.2, 0.2);
    cairo_move_to(cr, 0, -radius * 0.75);
    cairo_line_to(cr, radius * 0.12, 0);
    cairo_line_to(cr, -radius * 0.12, 0);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
    cairo_move_to(cr, 0, radius * 0.75);
    cairo_line_to(cr, radius * 0.12, 0);
    cairo_line_to(cr, -radius * 0.12, 0);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_restore(cr);
  }
  char text[64];
  if (heading >= 0)
    snprintf(text, sizeof text, "%.1f°", heading);
  else
    snprintf(text, sizeof text, "no compass");
  cairo_set_source_rgb(cr, 0.85, 0.85, 0.85);
  cairo_set_font_size(cr, radius / 6);
  cairo_text_extents_t ext;
  cairo_text_extents(cr, text, &ext);
  cairo_move_to(cr, cx - ext.width / 2 - ext.x_bearing, cy + radius + ext.height);
  cairo_show_text(cr, text);
}

static void activate(GtkApplication *app, gpointer data) {
  (void)data;
  GtkWidget *window = gtk_application_window_new(app);
  gtk_window_set_title(GTK_WINDOW(window), "Compass");
  gtk_window_set_default_size(GTK_WINDOW(window), 360, 420);
  GtkWidget *area = gtk_drawing_area_new();
  gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw, NULL, NULL);
  gtk_window_set_child(GTK_WINDOW(window), area);
  g_timeout_add(200, read_heading, area);
  gtk_window_present(GTK_WINDOW(window));
}

int main(int argc, char **argv) {
  GtkApplication *app = gtk_application_new("org.mobilelinux.Compass", G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  int status = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  return status;
}
