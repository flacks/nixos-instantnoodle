/* Minimal application and shell surfaces for the private Phoc test. */
#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <unistd.h>

/* Function body from the patched lock screen. */
static void
#include "entry.inc"

static GtkWidget *pin;
static int stage;

/* Advance only when the harness has checked the previous frame. */
static gboolean
advance (GIOChannel *channel, GIOCondition condition, gpointer unused)
{
  char next;
  (void) channel;
  (void) condition;
  (void) unused;

  if (read (STDIN_FILENO, &next, 1) != 1 || ++stage == 5) {
    gtk_main_quit ();
    return G_SOURCE_REMOVE;
  }

  if (stage == 1) {
    GtkWindow *window = GTK_WINDOW (gtk_window_new (GTK_WINDOW_TOPLEVEL));
    gtk_layer_init_for_window (window);
    gtk_layer_set_layer (window, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode (window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_layer_set_exclusive_zone (window, -1);
    gtk_layer_set_namespace (window, "phosh lockscreen");
    for (int i = 0; i < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; i++)
      gtk_layer_set_anchor (window, i, TRUE);
    pin = gtk_entry_new ();
    gtk_entry_set_visibility (GTK_ENTRY (pin), FALSE);
    gtk_entry_set_input_purpose (GTK_ENTRY (pin), GTK_INPUT_PURPOSE_PASSWORD);
    set_entry_im_module (pin, "gtk-im-context-none");
    gtk_container_add (GTK_CONTAINER (window), pin);
    gtk_widget_show_all (GTK_WIDGET (window));
  } else {
    set_entry_im_module (pin, stage == 3 ? "gtk-im-context-none" : NULL);
  }
  gtk_entry_grab_focus_without_selecting (GTK_ENTRY (pin));
  return G_SOURCE_CONTINUE;
}

int
main (int argc, char **argv)
{
  gtk_init (&argc, &argv);
  GtkWidget *app = gtk_window_new (GTK_WINDOW_TOPLEVEL);
  GtkWidget *entry = gtk_entry_new ();
  gtk_container_add (GTK_CONTAINER (app), entry);
  gtk_widget_show_all (app);
  gtk_widget_grab_focus (entry);
  GIOChannel *input = g_io_channel_unix_new (STDIN_FILENO);
  g_io_add_watch (input, G_IO_IN | G_IO_HUP, advance, NULL);
  g_io_channel_unref (input);
  gtk_main ();
  return 0;
}
