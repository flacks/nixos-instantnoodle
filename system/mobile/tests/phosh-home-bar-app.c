#include <gtk/gtk.h>
int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    GtkWidget *app = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(app), "Bottom bar test");
    gtk_container_add(GTK_CONTAINER(app), gtk_label_new("Keyboard test"));
    gtk_window_maximize(GTK_WINDOW(app));
    gtk_widget_show_all(app);
    gtk_main();
    return 0;
}
