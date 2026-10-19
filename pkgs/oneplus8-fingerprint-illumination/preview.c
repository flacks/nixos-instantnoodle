// SPDX-License-Identifier: GPL-2.0-only
#include <glib-unix.h>
#include <gtk-layer-shell.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <stdio.h>

/* Keep the preview unprivileged: it cannot power the sensor or request HBM. */
static gboolean drawn, failed;
static gint width, height, scale;

static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
	GtkAllocation size;

	gtk_widget_get_allocation(widget, &size);
	if (size.width != width || size.height != height) {
		fprintf(stderr, "Unexpected preview size: %d x %d\n", size.width, size.height);
		failed = TRUE;
		gtk_main_quit();
		return TRUE;
	}
	cairo_set_source_rgb(cr, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_arc(cr, width * 0.5, height * 1910.0 / 2400.0, width * 127.0 / 1080.0, 0, 2 * G_PI);
	cairo_fill(cr);
	drawn = TRUE;
	return TRUE;
}

static gboolean ready(gpointer data)
{
	GtkWidget *window = data;

	if (!drawn || !gtk_widget_get_mapped(window)) {
		fprintf(stderr, "Fingerprint preview did not map\n");
		failed = TRUE;
		gtk_main_quit();
		return G_SOURCE_REMOVE;
	}
	gdk_display_sync(gtk_widget_get_display(window));
	printf("ready width=%d height=%d scale=%d\n", width, height, scale);
	fflush(stdout);
	return G_SOURCE_REMOVE;
}

static gboolean quit(gpointer data)
{
	if (gtk_main_level())
		gtk_main_quit();
	return G_SOURCE_REMOVE;
}

static void destroyed(GtkWidget *widget, gpointer data)
{
	if (gtk_main_level())
		gtk_main_quit();
}

int main(int argc, char **argv)
{
	GdkDisplay *display;
	GdkMonitor *monitor;
	GdkRectangle geometry;
	GtkWidget *window;

	g_set_prgname("oneplus8-fingerprint-preview");
	if (!gtk_init_check(&argc, &argv) || !gtk_layer_is_supported()) {
		fprintf(stderr, "An active GTK Wayland layer-shell session is required\n");
		return 1;
	}
	display = gdk_display_get_default();
	if (gdk_display_get_n_monitors(display) != 1) {
		fprintf(stderr, "The preview requires only the phone display\n");
		return 1;
	}
	monitor = gdk_display_get_monitor(display, 0);
	gdk_monitor_get_geometry(monitor, &geometry);
	scale = gdk_monitor_get_scale_factor(monitor);
	width = geometry.width;
	height = geometry.height;
	if (scale < 1 || width * scale != 1080 || height * scale != 2400) {
		fprintf(stderr, "Use the OnePlus 8 display in portrait at integer scale\n");
		return 1;
	}

	window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
	gtk_layer_init_for_window(GTK_WINDOW(window));
	gtk_layer_set_namespace(GTK_WINDOW(window), "oneplus8-fingerprint-preview");
	gtk_layer_set_monitor(GTK_WINDOW(window), monitor);
	gtk_layer_set_layer(GTK_WINDOW(window), GTK_LAYER_SHELL_LAYER_OVERLAY);
	gtk_layer_set_exclusive_zone(GTK_WINDOW(window), -1);
	gtk_layer_set_keyboard_mode(GTK_WINDOW(window), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
	for (int edge = 0; edge < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; edge++)
		gtk_layer_set_anchor(GTK_WINDOW(window), edge, TRUE);
	gtk_widget_set_app_paintable(window, TRUE);
	/* Consume touch on this diagnostic surface; do not forward it to Phosh. */
	g_signal_connect(window, "draw", G_CALLBACK(draw), NULL);
	g_signal_connect(window, "destroy", G_CALLBACK(destroyed), NULL);
	gtk_widget_show_all(window);
	g_timeout_add(500, ready, window);
	g_timeout_add_seconds(300, quit, NULL);
	g_unix_signal_add(SIGTERM, quit, NULL);
	g_unix_signal_add(SIGINT, quit, NULL);
	gtk_main();
	gtk_widget_destroy(window);
	return drawn && !failed ? 0 : 1;
}
