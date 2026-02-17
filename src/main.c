#include "app.h"

static void ensure_window(GtkApplication *gtk_app, AppState *app) {
    if (app->window != NULL) {
        gtk_window_present(GTK_WINDOW(app->window));
        return;
    }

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

static void activate(GtkApplication *gtk_app, gpointer user_data) {
    AppState *app = user_data;
    ensure_window(gtk_app, app);
}

static void open_files(GtkApplication *gtk_app,
                       GFile **files,
                       gint n_files,
                       const gchar *hint,
                       gpointer user_data) {
    (void)hint;
    AppState *app = user_data;
    GError *error = NULL;
    gchar *path;
    gboolean initial;

    if (n_files <= 0 || files == NULL) {
        ensure_window(gtk_app, app);
        return;
    }

    path = g_file_get_path(files[0]);
    if (path == NULL) {
        g_printerr("Failed to open image: unsupported non-local file\n");
        ensure_window(gtk_app, app);
        return;
    }

    initial = (app->window == NULL);
    if (!app_open_image(app, path, initial, &error)) {
        g_printerr("Failed to open image: %s\n", error ? error->message : "unknown error");
        if (error != NULL) {
            g_error_free(error);
        }
        g_free(path);
        ensure_window(gtk_app, app);
        return;
    }

    g_free(path);
    ensure_window(gtk_app, app);
}

int main(int argc, char **argv) {
    GtkApplication *gtk_app;
    AppState app;
    int status;
    gboolean single_instance = FALSE;
    gint path_count = 0;
    gint run_argc = 0;
    gchar **run_argv;
    GApplicationFlags flags;
    gint i;

    run_argv = g_new0(gchar *, (gsize)argc + 1);
    run_argv[run_argc++] = argv[0];

    for (i = 1; i < argc; i++) {
        const gchar *arg = argv[i];
        if (g_strcmp0(arg, "--single-instance") == 0) {
            single_instance = TRUE;
            continue;
        }
        if (g_strcmp0(arg, "--help") == 0 || g_strcmp0(arg, "-h") == 0) {
            g_print("Usage: %s [--single-instance] <image-path>\n", argv[0]);
            g_free(run_argv);
            return 0;
        }
        if (arg[0] == '-') {
            g_printerr("Unknown option: %s\n", arg);
            g_printerr("Usage: %s [--single-instance] <image-path>\n", argv[0]);
            g_free(run_argv);
            return 1;
        }
        run_argv[run_argc++] = argv[i];
        path_count++;
    }
    run_argv[run_argc] = NULL;

    if (path_count < 1) {
        g_printerr("Usage: %s [--single-instance] <image-path>\n", argv[0]);
        g_free(run_argv);
        return 1;
    }

    app_state_init(&app);
    flags = G_APPLICATION_HANDLES_OPEN;
    if (!single_instance) {
        flags |= G_APPLICATION_NON_UNIQUE;
    }
    gtk_app = gtk_application_new("dev.preditor", flags);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(activate), &app);
    g_signal_connect(gtk_app, "open", G_CALLBACK(open_files), &app);
    status = g_application_run(G_APPLICATION(gtk_app), run_argc, run_argv);

    g_object_unref(gtk_app);
    g_free(run_argv);
    app_state_cleanup(&app);
    return status;
}
