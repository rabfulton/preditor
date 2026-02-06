#include "app.h"

static void activate(GtkApplication *gtk_app, gpointer user_data) {
    AppState *app = user_data;

    app->window = gtk_application_window_new(gtk_app);
    gtk_window_set_title(GTK_WINDOW(app->window), "preditor");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 800, 600);
    gtk_window_set_position(GTK_WINDOW(app->window), GTK_WIN_POS_CENTER);

    app->drawing_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(app->drawing_area, TRUE);
    gtk_widget_set_vexpand(app->drawing_area, TRUE);

    gtk_container_add(GTK_CONTAINER(app->window), app->drawing_area);

    gtk_widget_add_events(app->drawing_area,
        GDK_SCROLL_MASK |
        GDK_BUTTON_PRESS_MASK |
        GDK_BUTTON_RELEASE_MASK |
        GDK_POINTER_MOTION_MASK);

    g_signal_connect(app->drawing_area, "draw", G_CALLBACK(app_on_draw), app);
    g_signal_connect(app->drawing_area, "scroll-event", G_CALLBACK(app_on_scroll), app);
    g_signal_connect(app->drawing_area, "button-press-event", G_CALLBACK(app_on_button_press), app);
    g_signal_connect(app->drawing_area, "button-release-event", G_CALLBACK(app_on_button_release), app);
    g_signal_connect(app->drawing_area, "motion-notify-event", G_CALLBACK(app_on_motion_notify), app);
    g_signal_connect(app->window, "key-press-event", G_CALLBACK(app_on_key_press), app);
    g_signal_connect(app->window, "destroy", G_CALLBACK(app_on_window_destroy), app);

    app_attach_window(app);
    gtk_widget_show_all(app->window);
}

int main(int argc, char **argv) {
    GtkApplication *gtk_app;
    AppState app;
    GError *error = NULL;
    int status;
    char *gtk_argv[2];

    if (argc < 2) {
        g_printerr("Usage: %s <image-path>\n", argv[0]);
        return 1;
    }

    app_state_init(&app);

    if (!app_open_initial_image(&app, argv[1], &error)) {
        g_printerr("Failed to open image: %s\n", error ? error->message : "unknown error");
        if (error != NULL) {
            g_error_free(error);
        }
        app_state_cleanup(&app);
        return 1;
    }

    gtk_app = gtk_application_new("dev.preditor", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(activate), &app);

    gtk_argv[0] = argv[0];
    gtk_argv[1] = NULL;
    status = g_application_run(G_APPLICATION(gtk_app), 1, gtk_argv);

    g_object_unref(gtk_app);
    app_state_cleanup(&app);
    return status;
}
