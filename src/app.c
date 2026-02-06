#include "app.h"

#include <math.h>
#include <string.h>

#define ZOOM_STEP 1.15
#define MIN_ZOOM 0.05
#define MAX_ZOOM 20.0

static void replace_image(AppState *app, GdkPixbuf *pixbuf, gboolean center_after_resize);
static void setup_dir_monitor(AppState *app);
static gboolean refresh_image_list(AppState *app, const gchar *dir_path, const gchar *preferred_name, GError **error);

static gchar *get_config_path(void) {
    const gchar *config_home = g_get_user_config_dir();
    return g_build_filename(config_home, "preditor", "config.ini", NULL);
}

static gboolean ensure_config_dir(void) {
    gchar *dir = g_build_filename(g_get_user_config_dir(), "preditor", NULL);
    gboolean ok = g_mkdir_with_parents(dir, 0755) == 0;
    g_free(dir);
    return ok;
}

static const gchar *startup_mode_to_string(StartupZoomMode mode) {
    switch (mode) {
    case STARTUP_ZOOM_FIT:
        return "fit";
    case STARTUP_ZOOM_100:
        return "100";
    case STARTUP_ZOOM_AUTO:
    default:
        return "auto";
    }
}

static StartupZoomMode startup_mode_from_string(const gchar *value) {
    if (g_strcmp0(value, "fit") == 0) {
        return STARTUP_ZOOM_FIT;
    }
    if (g_strcmp0(value, "100") == 0) {
        return STARTUP_ZOOM_100;
    }
    return STARTUP_ZOOM_AUTO;
}

static void app_load_config(AppState *app) {
    gchar *path = get_config_path();
    GKeyFile *key_file = g_key_file_new();
    GError *error = NULL;

    if (!g_key_file_load_from_file(key_file, path, G_KEY_FILE_NONE, &error)) {
        if (error != NULL) {
            g_error_free(error);
        }
        g_key_file_unref(key_file);
        g_free(path);
        return;
    }

    app->remember_window_position = g_key_file_get_boolean(key_file, "settings", "remember_window_position", NULL);
    app->remember_window_size = g_key_file_get_boolean(key_file, "settings", "remember_window_size", NULL);

    gchar *startup = g_key_file_get_string(key_file, "settings", "startup_zoom_mode", NULL);
    if (startup != NULL) {
        app->startup_zoom_mode = startup_mode_from_string(startup);
        g_free(startup);
    }

    gchar *editor = g_key_file_get_string(key_file, "settings", "external_editor", NULL);
    if (editor != NULL) {
        g_free(app->external_editor);
        app->external_editor = editor;
    }

    gchar *color_format = g_key_file_get_string(key_file, "settings", "color_copy_format", NULL);
    if (color_format != NULL) {
        g_free(app->color_copy_format);
        app->color_copy_format = color_format;
    }

    app->saved_window_x = g_key_file_get_integer(key_file, "window", "x", NULL);
    app->saved_window_y = g_key_file_get_integer(key_file, "window", "y", NULL);
    app->saved_window_width = g_key_file_get_integer(key_file, "window", "width", NULL);
    app->saved_window_height = g_key_file_get_integer(key_file, "window", "height", NULL);
    app->has_saved_window_position = g_key_file_get_boolean(key_file, "window", "has_position", NULL);
    app->has_saved_window_size = g_key_file_get_boolean(key_file, "window", "has_size", NULL);

    g_key_file_unref(key_file);
    g_free(path);
}

static void teardown_dir_monitor(AppState *app) {
    if (app->dir_refresh_source != 0) {
        g_source_remove(app->dir_refresh_source);
        app->dir_refresh_source = 0;
    }
    if (app->dir_monitor != NULL) {
        g_object_unref(app->dir_monitor);
        app->dir_monitor = NULL;
    }
}

static gboolean has_supported_extension(const gchar *name) {
    const gchar *dot = strrchr(name, '.');

    if (dot == NULL || dot[1] == '\0') {
        return FALSE;
    }

    gchar *ext = g_ascii_strdown(dot + 1, -1);
    gboolean supported =
        g_strcmp0(ext, "jpg") == 0 ||
        g_strcmp0(ext, "jpeg") == 0 ||
        g_strcmp0(ext, "png") == 0 ||
        g_strcmp0(ext, "bmp") == 0 ||
        g_strcmp0(ext, "gif") == 0 ||
        g_strcmp0(ext, "webp") == 0 ||
        g_strcmp0(ext, "tiff") == 0 ||
        g_strcmp0(ext, "tif") == 0;

    g_free(ext);
    return supported;
}

static gint sort_names(gconstpointer a, gconstpointer b) {
    const gchar *lhs = *(gchar * const *)a;
    const gchar *rhs = *(gchar * const *)b;
    return g_strcmp0(lhs, rhs);
}

static gboolean refresh_dir_monitor_cb(gpointer user_data) {
    AppState *app = user_data;
    app->dir_refresh_source = 0;
    if (app->current_dir != NULL) {
        refresh_image_list(app, app->current_dir, app->current_name, NULL);
    }
    return G_SOURCE_REMOVE;
}

static void on_dir_changed(GFileMonitor *monitor,
                           GFile *file,
                           GFile *other_file,
                           GFileMonitorEvent event_type,
                           gpointer user_data) {
    (void)monitor;
    (void)file;
    (void)other_file;

    AppState *app = user_data;
    switch (event_type) {
    case G_FILE_MONITOR_EVENT_CREATED:
    case G_FILE_MONITOR_EVENT_DELETED:
    case G_FILE_MONITOR_EVENT_MOVED:
    case G_FILE_MONITOR_EVENT_RENAMED:
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
        if (app->dir_refresh_source != 0) {
            g_source_remove(app->dir_refresh_source);
        }
        app->dir_refresh_source = g_timeout_add(150, refresh_dir_monitor_cb, app);
        break;
    default:
        break;
    }
}

static void clear_scaled(AppState *app) {
    if (app->scaled != NULL) {
        g_object_unref(app->scaled);
        app->scaled = NULL;
    }
}

static void clear_selection(AppState *app) {
    app->selection_active = FALSE;
    app->selection_x = 0;
    app->selection_y = 0;
    app->selection_w = 0;
    app->selection_h = 0;
    app->selection_drag_active = FALSE;
    app->selection_drag_mode = SELECTION_DRAG_NONE;
}

static gboolean get_widget_to_image(AppState *app, gdouble widget_x, gdouble widget_y, gdouble *image_x, gdouble *image_y) {
    if (app->image == NULL || app->render_zoom <= 0.0) {
        return FALSE;
    }

    *image_x = (widget_x - app->render_offset_x) / app->render_zoom;
    *image_y = (widget_y - app->render_offset_y) / app->render_zoom;
    return TRUE;
}

static void clamp_image_point(AppState *app, gdouble *image_x, gdouble *image_y) {
    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);

    if (*image_x < 0.0) {
        *image_x = 0.0;
    }
    if (*image_y < 0.0) {
        *image_y = 0.0;
    }
    if (*image_x > image_w) {
        *image_x = image_w;
    }
    if (*image_y > image_h) {
        *image_y = image_h;
    }
}

static gboolean point_in_selection(const AppState *app, gdouble image_x, gdouble image_y) {
    if (!app->selection_active) {
        return FALSE;
    }

    return image_x >= app->selection_x &&
           image_x <= (app->selection_x + app->selection_w) &&
           image_y >= app->selection_y &&
           image_y <= (app->selection_y + app->selection_h);
}

static void set_selection_from_points(AppState *app, gdouble start_x, gdouble start_y, gdouble end_x, gdouble end_y) {
    gdouble min_x = MIN(start_x, end_x);
    gdouble min_y = MIN(start_y, end_y);
    gdouble max_x = MAX(start_x, end_x);
    gdouble max_y = MAX(start_y, end_y);

    app->selection_x = (gint)floor(min_x);
    app->selection_y = (gint)floor(min_y);
    app->selection_w = (gint)ceil(max_x) - app->selection_x;
    app->selection_h = (gint)ceil(max_y) - app->selection_y;
    app->selection_active = app->selection_w > 1 && app->selection_h > 1;
}

static GdkPixbuf *extract_selected_or_full_pixbuf(AppState *app) {
    if (app->image == NULL) {
        return NULL;
    }

    if (!app->selection_active) {
        return gdk_pixbuf_copy(app->image);
    }

    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    gint x = CLAMP(app->selection_x, 0, image_w - 1);
    gint y = CLAMP(app->selection_y, 0, image_h - 1);
    gint w = CLAMP(app->selection_w, 1, image_w - x);
    gint h = CLAMP(app->selection_h, 1, image_h - y);
    GdkPixbuf *sub = gdk_pixbuf_new_subpixbuf(app->image, x, y, w, h);
    GdkPixbuf *copy = gdk_pixbuf_copy(sub);
    g_object_unref(sub);
    return copy;
}

static const gchar *save_format_for_path(const gchar *path) {
    const gchar *dot = strrchr(path, '.');
    if (dot == NULL || dot[1] == '\0') {
        return NULL;
    }

    gchar *ext = g_ascii_strdown(dot + 1, -1);
    const gchar *result = NULL;

    if (g_strcmp0(ext, "jpg") == 0 || g_strcmp0(ext, "jpeg") == 0) {
        result = "jpeg";
    } else if (g_strcmp0(ext, "png") == 0) {
        result = "png";
    } else if (g_strcmp0(ext, "bmp") == 0) {
        result = "bmp";
    } else if (g_strcmp0(ext, "gif") == 0) {
        result = "gif";
    } else if (g_strcmp0(ext, "webp") == 0) {
        result = "webp";
    } else if (g_strcmp0(ext, "tif") == 0 || g_strcmp0(ext, "tiff") == 0) {
        result = "tiff";
    }

    g_free(ext);
    return result;
}

static gboolean save_pixbuf_to_path(GdkPixbuf *pixbuf, const gchar *path, GError **error) {
    const gchar *format = save_format_for_path(path);

    if (format == NULL) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Unsupported output extension for %s", path);
        return FALSE;
    }

    if (g_strcmp0(format, "jpeg") == 0) {
        return gdk_pixbuf_save(pixbuf, path, format, error, "quality", "95", NULL);
    }

    return gdk_pixbuf_save(pixbuf, path, format, error, NULL);
}

static void show_error_dialog(AppState *app, const gchar *message) {
    GtkWidget *dialog = gtk_message_dialog_new(app->window ? GTK_WINDOW(app->window) : NULL,
                                               GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_ERROR,
                                               GTK_BUTTONS_OK,
                                               "%s",
                                               message);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static void export_with_dialog(AppState *app) {
    GtkWidget *dialog = gtk_file_chooser_dialog_new("Export Image",
                                                    app->window ? GTK_WINDOW(app->window) : NULL,
                                                    GTK_FILE_CHOOSER_ACTION_SAVE,
                                                    "Cancel",
                                                    GTK_RESPONSE_CANCEL,
                                                    "Save",
                                                    GTK_RESPONSE_ACCEPT,
                                                    NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog), TRUE);
    if (app->current_name != NULL) {
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), app->current_name);
    }

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        gchar *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        GdkPixbuf *out = extract_selected_or_full_pixbuf(app);
        gboolean saved_ok = FALSE;
        if (out != NULL) {
            GError *error = NULL;
            if (!save_pixbuf_to_path(out, path, &error)) {
                show_error_dialog(app, error ? error->message : "Failed to export image");
                if (error != NULL) {
                    g_error_free(error);
                }
            } else {
                saved_ok = TRUE;
            }
            g_object_unref(out);
        }

        if (saved_ok && app->current_dir != NULL) {
            gchar *saved_dir = g_path_get_dirname(path);
            if (g_strcmp0(saved_dir, app->current_dir) == 0) {
                refresh_image_list(app, app->current_dir, app->current_name, NULL);
            }
            g_free(saved_dir);
        }
        g_free(path);
    }

    gtk_widget_destroy(dialog);
}

static void save_overwrite_current(AppState *app) {
    if (app->current_path == NULL || app->image == NULL) {
        return;
    }

    GdkPixbuf *out = extract_selected_or_full_pixbuf(app);
    if (out == NULL) {
        return;
    }

    GError *error = NULL;
    if (!save_pixbuf_to_path(out, app->current_path, &error)) {
        show_error_dialog(app, error ? error->message : "Failed to overwrite image");
        if (error != NULL) {
            g_error_free(error);
        }
        g_object_unref(out);
        return;
    }

    if (app->selection_active) {
        clear_selection(app);
        replace_image(app, out, TRUE);
    } else {
        g_object_unref(out);
    }
}

static void set_window_title(AppState *app) {
    if (app->window == NULL) {
        return;
    }

    if (app->current_name != NULL) {
        gtk_window_set_title(GTK_WINDOW(app->window), app->current_name);
    } else {
        gtk_window_set_title(GTK_WINDOW(app->window), "preditor");
    }
}

static gboolean get_monitor_workarea(AppState *app, GdkRectangle *workarea) {
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor;

    if (display == NULL) {
        return FALSE;
    }

    if (app->window != NULL && gtk_widget_get_window(app->window) != NULL) {
        GdkWindow *gdk_window = gtk_widget_get_window(app->window);
        monitor = gdk_display_get_monitor_at_window(display, gdk_window);
    } else {
        monitor = gdk_display_get_primary_monitor(display);
        if (monitor == NULL && gdk_display_get_n_monitors(display) > 0) {
            monitor = gdk_display_get_monitor(display, 0);
        }
    }

    if (monitor == NULL) {
        return FALSE;
    }

    gdk_monitor_get_workarea(monitor, workarea);
    return TRUE;
}

static gdouble get_fit_zoom_for_size(gint avail_w, gint avail_h, gint image_w, gint image_h) {
    if (image_w <= 0 || image_h <= 0 || avail_w <= 0 || avail_h <= 0) {
        return 1.0;
    }

    gdouble x = (gdouble)avail_w / (gdouble)image_w;
    gdouble y = (gdouble)avail_h / (gdouble)image_h;
    gdouble zoom = MIN(x, y);

    if (zoom < MIN_ZOOM) {
        zoom = MIN_ZOOM;
    }
    if (zoom > MAX_ZOOM) {
        zoom = MAX_ZOOM;
    }

    return zoom;
}

static void resize_window_for_zoom(AppState *app, gdouble zoom, gboolean center) {
    if (app->window == NULL || app->image == NULL) {
        return;
    }

    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    gint target_w = (gint)round(image_w * zoom);
    gint target_h = (gint)round(image_h * zoom);
    GdkRectangle workarea;

    if (target_w < 100) {
        target_w = 100;
    }
    if (target_h < 100) {
        target_h = 100;
    }

    gboolean has_workarea = get_monitor_workarea(app, &workarea);
    if (has_workarea) {
        gint max_w = (gint)round(workarea.width * 0.95);
        gint max_h = (gint)round(workarea.height * 0.95);
        if (target_w > max_w) {
            target_w = max_w;
        }
        if (target_h > max_h) {
            target_h = max_h;
        }
    }

    gtk_window_resize(GTK_WINDOW(app->window), target_w, target_h);
    if (center && has_workarea) {
        gint x = workarea.x + (workarea.width - target_w) / 2;
        gint y = workarea.y + (workarea.height - target_h) / 2;
        gtk_window_move(GTK_WINDOW(app->window), x, y);
    }
}

static gboolean run_external_editor_command(AppState *app) {
    if (app->current_path == NULL || app->external_editor == NULL || app->external_editor[0] == '\0') {
        return FALSE;
    }

    gchar *quoted_path = g_shell_quote(app->current_path);
    gboolean ok = FALSE;

    if (strstr(app->external_editor, "%f") != NULL) {
        gchar *cmd = g_strdup(app->external_editor);
        gchar *pos = strstr(cmd, "%f");
        GString *assembled = g_string_new_len(cmd, pos - cmd);
        g_string_append(assembled, quoted_path);
        g_string_append(assembled, pos + 2);
        ok = g_spawn_command_line_async(assembled->str, NULL);
        g_string_free(assembled, TRUE);
        g_free(cmd);
    } else {
        gchar *cmd = g_strdup_printf("%s %s", app->external_editor, quoted_path);
        ok = g_spawn_command_line_async(cmd, NULL);
        g_free(cmd);
    }

    g_free(quoted_path);
    return ok;
}

static void apply_open_policy(AppState *app, gboolean initial, gboolean center_after_resize) {
    if (app->image == NULL || app->window == NULL) {
        return;
    }

    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    GdkRectangle workarea;
    gboolean fits_at_100 = FALSE;
    StartupZoomMode mode = app->startup_zoom_mode;

    if (app->remember_window_size) {
        mode = STARTUP_ZOOM_FIT;
    }

    if (initial && app->remember_window_position && app->has_saved_window_position) {
        gtk_window_move(GTK_WINDOW(app->window), app->saved_window_x, app->saved_window_y);
    }

    if (get_monitor_workarea(app, &workarea)) {
        fits_at_100 = image_w <= (gint)round(workarea.width * 0.95) &&
                      image_h <= (gint)round(workarea.height * 0.95);
    }

    if (mode == STARTUP_ZOOM_100 || (mode == STARTUP_ZOOM_AUTO && fits_at_100)) {
        app->zoom_mode = ZOOM_MODE_MANUAL;
        app->zoom = 1.0;
        if (initial && app->remember_window_size && app->has_saved_window_size) {
            gtk_window_resize(GTK_WINDOW(app->window), app->saved_window_width, app->saved_window_height);
        } else {
            resize_window_for_zoom(app, app->zoom, center_after_resize);
        }
    } else {
        app->zoom_mode = ZOOM_MODE_FIT;
        if (initial && app->remember_window_size && app->has_saved_window_size) {
            gtk_window_resize(GTK_WINDOW(app->window), app->saved_window_width, app->saved_window_height);
        } else if (get_monitor_workarea(app, &workarea)) {
            app->zoom = get_fit_zoom_for_size((gint)round(workarea.width * 0.9),
                                              (gint)round(workarea.height * 0.9),
                                              image_w,
                                              image_h);
            resize_window_for_zoom(app, app->zoom, center_after_resize);
        } else {
            app->zoom = 1.0;
        }
    }

    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

static void setup_dir_monitor(AppState *app) {
    teardown_dir_monitor(app);
    if (app->current_dir == NULL) {
        return;
    }

    GFile *dir_file = g_file_new_for_path(app->current_dir);
    app->dir_monitor = g_file_monitor_directory(dir_file, G_FILE_MONITOR_NONE, NULL, NULL);
    g_object_unref(dir_file);
    if (app->dir_monitor != NULL) {
        g_signal_connect(app->dir_monitor, "changed", G_CALLBACK(on_dir_changed), app);
    }
}

static gboolean refresh_image_list(AppState *app, const gchar *dir_path, const gchar *preferred_name, GError **error) {
    GDir *gdir = g_dir_open(dir_path, 0, error);
    GPtrArray *images;
    guint i;
    guint selected_index = 0;
    gboolean found = FALSE;
    gboolean dir_changed;

    if (gdir == NULL) {
        return FALSE;
    }

    images = g_ptr_array_new_with_free_func(g_free);
    for (;;) {
        const gchar *name = g_dir_read_name(gdir);
        if (name == NULL) {
            break;
        }
        if (has_supported_extension(name)) {
            g_ptr_array_add(images, g_strdup(name));
        }
    }
    g_dir_close(gdir);

    if (images->len == 0) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
                    "No supported images found in %s", dir_path);
        g_ptr_array_unref(images);
        return FALSE;
    }

    g_ptr_array_sort(images, sort_names);

    for (i = 0; i < images->len; i++) {
        gchar *name = g_ptr_array_index(images, i);
        if (g_strcmp0(name, preferred_name) == 0) {
            selected_index = i;
            found = TRUE;
            break;
        }
    }

    if (!found && app->current_name != NULL) {
        for (i = 0; i < images->len; i++) {
            gchar *name = g_ptr_array_index(images, i);
            if (g_strcmp0(name, app->current_name) == 0) {
                selected_index = i;
                found = TRUE;
                break;
            }
        }
    }

    if (app->images != NULL) {
        g_ptr_array_unref(app->images);
    }
    app->images = images;
    app->image_index = selected_index;

    dir_changed = g_strcmp0(app->current_dir, dir_path) != 0;
    if (dir_changed) {
        g_free(app->current_dir);
        app->current_dir = g_strdup(dir_path);
        setup_dir_monitor(app);
    }

    return TRUE;
}

static gboolean collect_sibling_images(AppState *app, const gchar *path, GError **error) {
    gchar *dir = g_path_get_dirname(path);
    gchar *base = g_path_get_basename(path);
    gboolean ok = refresh_image_list(app, dir, base, error);

    if (ok) {
        g_free(app->current_name);
        app->current_name = g_strdup(base);
    }

    g_free(dir);
    g_free(base);
    return ok;
}

static gboolean open_image_at_index(AppState *app, guint index, gboolean initial, GError **error) {
    GdkPixbuf *next;
    gchar *name;
    gchar *path;

    if (app->images == NULL || app->images->len == 0 || index >= app->images->len) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "No image available at index %u", index);
        return FALSE;
    }

    name = g_ptr_array_index(app->images, index);
    path = g_build_filename(app->current_dir, name, NULL);

    next = gdk_pixbuf_new_from_file(path, error);
    if (next == NULL) {
        g_free(path);
        return FALSE;
    }

    if (app->image != NULL) {
        g_object_unref(app->image);
    }
    app->image = next;

    g_free(app->current_path);
    app->current_path = path;

    g_free(app->current_name);
    app->current_name = g_strdup(name);

    app->image_index = index;
    clear_selection(app);

    set_window_title(app);
    if (app->window != NULL) {
        apply_open_policy(app, initial, TRUE);
    }

    return TRUE;
}

static void replace_image(AppState *app, GdkPixbuf *pixbuf, gboolean center_after_resize) {
    if (pixbuf == NULL) {
        return;
    }

    if (app->image != NULL) {
        g_object_unref(app->image);
    }

    app->image = pixbuf;
    clear_scaled(app);
    clear_selection(app);
    apply_open_policy(app, FALSE, center_after_resize);
}

static void menu_zoom_100(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    app_zoom_100(user_data);
}

static void menu_zoom_fit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    app_zoom_fit(user_data);
}

static void menu_copy_image(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;
    if (app->image == NULL) {
        return;
    }

    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_image(clipboard, app->image);
    gtk_clipboard_store(clipboard);
}

static void menu_export(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    export_with_dialog(user_data);
}

static void menu_open_editor(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    app_open_external_editor_and_quit(user_data);
}

static void menu_open_settings(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    app_show_settings_dialog(user_data);
}

static void menu_quit(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    (void)user_data;
    GApplication *gapp = g_application_get_default();
    if (gapp != NULL) {
        g_application_quit(gapp);
    }
}

static void show_custom_keybinds_placeholder(AppState *app) {
    GtkWidget *dialog = gtk_message_dialog_new(app->window ? GTK_WINDOW(app->window) : NULL,
                                               GTK_DIALOG_MODAL,
                                               GTK_MESSAGE_INFO,
                                               GTK_BUTTONS_OK,
                                               "Custom keybind editor is planned for a later phase.");
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

void app_state_init(AppState *app) {
    app->window = NULL;
    app->drawing_area = NULL;
    app->image = NULL;
    app->scaled = NULL;
    app->current_dir = NULL;
    app->current_name = NULL;
    app->current_path = NULL;
    app->images = NULL;
    app->image_index = 0;
    app->zoom = 1.0;
    app->zoom_mode = ZOOM_MODE_MANUAL;

    app->remember_window_position = FALSE;
    app->remember_window_size = FALSE;
    app->startup_zoom_mode = STARTUP_ZOOM_AUTO;

    app->has_saved_window_position = FALSE;
    app->has_saved_window_size = FALSE;
    app->saved_window_x = 0;
    app->saved_window_y = 0;
    app->saved_window_width = 800;
    app->saved_window_height = 600;

    app->external_editor = g_strdup("");
    app->color_copy_format = g_strdup("#RRGGBB");
    app->render_zoom = 1.0;
    app->render_offset_x = 0.0;
    app->render_offset_y = 0.0;
    app->render_target_w = 0;
    app->render_target_h = 0;
    app->selection_active = FALSE;
    app->selection_x = 0;
    app->selection_y = 0;
    app->selection_w = 0;
    app->selection_h = 0;
    app->selection_drag_active = FALSE;
    app->selection_drag_mode = SELECTION_DRAG_NONE;
    app->selection_drag_anchor_x = 0.0;
    app->selection_drag_anchor_y = 0.0;
    app->selection_drag_origin_x = 0;
    app->selection_drag_origin_y = 0;
    app->dir_monitor = NULL;
    app->dir_refresh_source = 0;

    app_load_config(app);
}

void app_state_cleanup(AppState *app) {
    teardown_dir_monitor(app);
    clear_scaled(app);

    if (app->image != NULL) {
        g_object_unref(app->image);
        app->image = NULL;
    }

    if (app->images != NULL) {
        g_ptr_array_unref(app->images);
        app->images = NULL;
    }

    g_clear_pointer(&app->current_dir, g_free);
    g_clear_pointer(&app->current_name, g_free);
    g_clear_pointer(&app->current_path, g_free);
    g_clear_pointer(&app->external_editor, g_free);
    g_clear_pointer(&app->color_copy_format, g_free);
}

void app_save_config(const AppState *app) {
    gchar *path;
    gchar *contents;
    gsize length = 0;
    GKeyFile *key_file;

    if (!ensure_config_dir()) {
        return;
    }

    key_file = g_key_file_new();

    g_key_file_set_boolean(key_file, "settings", "remember_window_position", app->remember_window_position);
    g_key_file_set_boolean(key_file, "settings", "remember_window_size", app->remember_window_size);
    g_key_file_set_string(key_file, "settings", "startup_zoom_mode", startup_mode_to_string(app->startup_zoom_mode));
    g_key_file_set_string(key_file, "settings", "external_editor", app->external_editor ? app->external_editor : "");
    g_key_file_set_string(key_file, "settings", "color_copy_format", app->color_copy_format ? app->color_copy_format : "#RRGGBB");

    g_key_file_set_boolean(key_file, "window", "has_position", app->has_saved_window_position);
    g_key_file_set_boolean(key_file, "window", "has_size", app->has_saved_window_size);
    g_key_file_set_integer(key_file, "window", "x", app->saved_window_x);
    g_key_file_set_integer(key_file, "window", "y", app->saved_window_y);
    g_key_file_set_integer(key_file, "window", "width", app->saved_window_width);
    g_key_file_set_integer(key_file, "window", "height", app->saved_window_height);

    path = get_config_path();
    contents = g_key_file_to_data(key_file, &length, NULL);
    if (contents != NULL) {
        g_file_set_contents(path, contents, length, NULL);
        g_free(contents);
    }

    g_free(path);
    g_key_file_unref(key_file);
}

gboolean app_open_initial_image(AppState *app, const gchar *path, GError **error) {
    gchar *real_path = g_canonicalize_filename(path, NULL);
    gboolean ok;

    if (!g_file_test(real_path, G_FILE_TEST_IS_REGULAR)) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "Input is not a regular file: %s", path);
        g_free(real_path);
        return FALSE;
    }

    if (!collect_sibling_images(app, real_path, error)) {
        g_free(real_path);
        return FALSE;
    }

    ok = open_image_at_index(app, app->image_index, TRUE, error);
    g_free(real_path);
    return ok;
}

gboolean app_open_relative(AppState *app, gint direction, GError **error) {
    guint next_index;

    if (app->images == NULL || app->images->len == 0) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "No images available");
        return FALSE;
    }

    if (direction > 0) {
        next_index = (app->image_index + 1) % app->images->len;
    } else {
        next_index = (app->image_index == 0) ? app->images->len - 1 : app->image_index - 1;
    }

    return open_image_at_index(app, next_index, FALSE, error);
}

void app_zoom_in(AppState *app) {
    app->zoom_mode = ZOOM_MODE_MANUAL;
    app->zoom *= ZOOM_STEP;
    if (app->zoom > MAX_ZOOM) {
        app->zoom = MAX_ZOOM;
    }
    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

void app_zoom_out(AppState *app) {
    app->zoom_mode = ZOOM_MODE_MANUAL;
    app->zoom /= ZOOM_STEP;
    if (app->zoom < MIN_ZOOM) {
        app->zoom = MIN_ZOOM;
    }
    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

void app_zoom_100(AppState *app) {
    app->zoom_mode = ZOOM_MODE_MANUAL;
    app->zoom = 1.0;
    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

void app_zoom_fit(AppState *app) {
    app->zoom_mode = ZOOM_MODE_FIT;
    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

void app_show_settings_dialog(AppState *app) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Settings",
                                                     app->window ? GTK_WINDOW(app->window) : NULL,
                                                     GTK_DIALOG_MODAL,
                                                     "Cancel",
                                                     GTK_RESPONSE_CANCEL,
                                                     "Save",
                                                     GTK_RESPONSE_ACCEPT,
                                                     NULL);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *grid = gtk_grid_new();
    GtkWidget *remember_position = gtk_check_button_new_with_label("remember window position");
    GtkWidget *remember_size = gtk_check_button_new_with_label("remember window size");
    GtkWidget *startup_label = gtk_label_new("startup zoom mode");
    GtkWidget *startup_combo = gtk_combo_box_text_new();
    GtkWidget *editor_label = gtk_label_new("external editor command");
    GtkWidget *editor_entry = gtk_entry_new();
    GtkWidget *color_label = gtk_label_new("copy color format");
    GtkWidget *color_entry = gtk_entry_new();
    GtkWidget *keybinds_button = gtk_button_new_with_label("custom keybinds");

    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);

    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(remember_position), app->remember_window_position);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(remember_size), app->remember_window_size);

    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_combo), "auto", "auto");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_combo), "fit", "fit");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(startup_combo), "100", "100%");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(startup_combo), startup_mode_to_string(app->startup_zoom_mode));

    gtk_entry_set_text(GTK_ENTRY(editor_entry), app->external_editor ? app->external_editor : "");
    gtk_entry_set_text(GTK_ENTRY(color_entry), app->color_copy_format ? app->color_copy_format : "#RRGGBB");

    gtk_grid_attach(GTK_GRID(grid), remember_position, 0, 0, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), remember_size, 0, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), startup_label, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), startup_combo, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), editor_label, 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), editor_entry, 1, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), color_label, 0, 4, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), color_entry, 1, 4, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), keybinds_button, 0, 5, 2, 1);

    g_signal_connect_swapped(keybinds_button, "clicked", G_CALLBACK(show_custom_keybinds_placeholder), app);

    gtk_container_add(GTK_CONTAINER(content), grid);
    gtk_widget_show_all(dialog);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        app->remember_window_position = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(remember_position));
        app->remember_window_size = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(remember_size));

        const gchar *startup_id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(startup_combo));
        app->startup_zoom_mode = startup_mode_from_string(startup_id);

        g_free(app->external_editor);
        app->external_editor = g_strdup(gtk_entry_get_text(GTK_ENTRY(editor_entry)));

        g_free(app->color_copy_format);
        app->color_copy_format = g_strdup(gtk_entry_get_text(GTK_ENTRY(color_entry)));

        if (app->remember_window_size) {
            app->startup_zoom_mode = STARTUP_ZOOM_FIT;
        }

        app_save_config(app);
    }

    gtk_widget_destroy(dialog);
}

void app_show_zoom_menu(AppState *app, GdkEventButton *event) {
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *zoom_100 = gtk_menu_item_new_with_label("zoom 100%");
    GtkWidget *zoom_fit = gtk_menu_item_new_with_label("zoom to fit");
    GtkWidget *copy_image = gtk_menu_item_new_with_label("copy image");
    GtkWidget *export_item = gtk_menu_item_new_with_label("export...");
    GtkWidget *open_editor = gtk_menu_item_new_with_label("open in editor");
    GtkWidget *settings = gtk_menu_item_new_with_label("settings");
    GtkWidget *quit_item = gtk_menu_item_new_with_label("quit");

    g_signal_connect(zoom_100, "activate", G_CALLBACK(menu_zoom_100), app);
    g_signal_connect(zoom_fit, "activate", G_CALLBACK(menu_zoom_fit), app);
    g_signal_connect(copy_image, "activate", G_CALLBACK(menu_copy_image), app);
    g_signal_connect(export_item, "activate", G_CALLBACK(menu_export), app);
    g_signal_connect(open_editor, "activate", G_CALLBACK(menu_open_editor), app);
    g_signal_connect(settings, "activate", G_CALLBACK(menu_open_settings), app);
    g_signal_connect(quit_item, "activate", G_CALLBACK(menu_quit), app);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_100);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_fit);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_image);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), export_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_editor);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), settings);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), quit_item);

    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)event);
}

void app_open_external_editor_and_quit(AppState *app) {
    gboolean launched = run_external_editor_command(app);

    if (!launched && app->current_path != NULL) {
        gchar *uri = g_filename_to_uri(app->current_path, NULL, NULL);
        if (uri != NULL) {
            GError *error = NULL;
            launched = gtk_show_uri_on_window(app->window ? GTK_WINDOW(app->window) : NULL,
                                              uri,
                                              GDK_CURRENT_TIME,
                                              &error);
            if (error != NULL) {
                g_error_free(error);
            }
            g_free(uri);
        }
    }

    if (!launched && app->current_path != NULL) {
        gchar *quoted = g_shell_quote(app->current_path);
        gchar *cmd = g_strdup_printf("xdg-open %s", quoted);
        g_spawn_command_line_async(cmd, NULL);
        g_free(cmd);
        g_free(quoted);
    }

    GApplication *gapp = g_application_get_default();
    if (gapp != NULL) {
        g_application_quit(gapp);
    }
}

gboolean app_on_draw(GtkWidget *widget, cairo_t *cr, gpointer user_data) {
    AppState *app = user_data;
    gint alloc_w = gtk_widget_get_allocated_width(widget);
    gint alloc_h = gtk_widget_get_allocated_height(widget);
    gint image_w;
    gint image_h;
    gdouble zoom;
    gint target_w;
    gint target_h;

    cairo_set_source_rgb(cr, 0.11, 0.11, 0.11);
    cairo_paint(cr);

    if (app->image == NULL) {
        return FALSE;
    }

    image_w = gdk_pixbuf_get_width(app->image);
    image_h = gdk_pixbuf_get_height(app->image);

    if (app->zoom_mode == ZOOM_MODE_FIT) {
        zoom = get_fit_zoom_for_size(alloc_w, alloc_h, image_w, image_h);
    } else {
        zoom = app->zoom;
    }

    target_w = (gint)round(image_w * zoom);
    target_h = (gint)round(image_h * zoom);

    if (target_w < 1) {
        target_w = 1;
    }
    if (target_h < 1) {
        target_h = 1;
    }

    clear_scaled(app);
    app->scaled = gdk_pixbuf_scale_simple(app->image, target_w, target_h, GDK_INTERP_BILINEAR);
    if (app->scaled == NULL) {
        return FALSE;
    }

    gdouble x = (alloc_w - target_w) / 2.0;
    gdouble y = (alloc_h - target_h) / 2.0;
    app->render_zoom = zoom;
    app->render_offset_x = x;
    app->render_offset_y = y;
    app->render_target_w = target_w;
    app->render_target_h = target_h;

    gdk_cairo_set_source_pixbuf(cr, app->scaled, x, y);
    cairo_paint(cr);

    if (app->selection_active) {
        gdouble sx = x + app->selection_x * zoom;
        gdouble sy = y + app->selection_y * zoom;
        gdouble sw = app->selection_w * zoom;
        gdouble sh = app->selection_h * zoom;

        cairo_set_source_rgba(cr, 0.2, 0.55, 0.95, 0.25);
        cairo_rectangle(cr, sx, sy, sw, sh);
        cairo_fill(cr);

        cairo_set_source_rgba(cr, 0.85, 0.9, 1.0, 0.95);
        cairo_set_line_width(cr, 1.5);
        cairo_rectangle(cr, sx + 0.5, sy + 0.5, sw - 1.0, sh - 1.0);
        cairo_stroke(cr);
    }

    return FALSE;
}

gboolean app_on_scroll(GtkWidget *widget, GdkEventScroll *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;

    if (event->direction == GDK_SCROLL_UP) {
        app_zoom_in(app);
    } else if (event->direction == GDK_SCROLL_DOWN) {
        app_zoom_out(app);
    }

    return TRUE;
}

gboolean app_on_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;

    if (event->button == GDK_BUTTON_SECONDARY) {
        app_show_zoom_menu(app, event);
        return TRUE;
    }

    if (event->button == GDK_BUTTON_PRIMARY && app->image != NULL) {
        gdouble image_x = 0.0;
        gdouble image_y = 0.0;

        if (!get_widget_to_image(app, event->x, event->y, &image_x, &image_y)) {
            return FALSE;
        }
        clamp_image_point(app, &image_x, &image_y);

        app->selection_drag_active = TRUE;
        if (point_in_selection(app, image_x, image_y)) {
            app->selection_drag_mode = SELECTION_DRAG_MOVE;
            app->selection_drag_anchor_x = image_x;
            app->selection_drag_anchor_y = image_y;
            app->selection_drag_origin_x = app->selection_x;
            app->selection_drag_origin_y = app->selection_y;
        } else {
            app->selection_drag_mode = SELECTION_DRAG_CREATE;
            app->selection_drag_anchor_x = image_x;
            app->selection_drag_anchor_y = image_y;
            set_selection_from_points(app, image_x, image_y, image_x, image_y);
        }
        gtk_widget_queue_draw(app->drawing_area);
        return TRUE;
    }

    return FALSE;
}

gboolean app_on_button_release(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;

    if (event->button != GDK_BUTTON_PRIMARY || !app->selection_drag_active) {
        return FALSE;
    }

    app->selection_drag_active = FALSE;
    app->selection_drag_mode = SELECTION_DRAG_NONE;
    if (app->selection_w <= 1 || app->selection_h <= 1) {
        clear_selection(app);
    }
    gtk_widget_queue_draw(app->drawing_area);
    return TRUE;
}

gboolean app_on_motion_notify(GtkWidget *widget, GdkEventMotion *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;

    if (!app->selection_drag_active || app->image == NULL) {
        return FALSE;
    }

    gdouble image_x = 0.0;
    gdouble image_y = 0.0;
    if (!get_widget_to_image(app, event->x, event->y, &image_x, &image_y)) {
        return FALSE;
    }
    clamp_image_point(app, &image_x, &image_y);

    if (app->selection_drag_mode == SELECTION_DRAG_CREATE) {
        set_selection_from_points(app,
                                  app->selection_drag_anchor_x,
                                  app->selection_drag_anchor_y,
                                  image_x,
                                  image_y);
    } else if (app->selection_drag_mode == SELECTION_DRAG_MOVE && app->selection_active) {
        gint image_w = gdk_pixbuf_get_width(app->image);
        gint image_h = gdk_pixbuf_get_height(app->image);
        gint delta_x = (gint)round(image_x - app->selection_drag_anchor_x);
        gint delta_y = (gint)round(image_y - app->selection_drag_anchor_y);
        gint new_x = app->selection_drag_origin_x + delta_x;
        gint new_y = app->selection_drag_origin_y + delta_y;

        new_x = CLAMP(new_x, 0, image_w - app->selection_w);
        new_y = CLAMP(new_y, 0, image_h - app->selection_h);
        app->selection_x = new_x;
        app->selection_y = new_y;
    }

    gtk_widget_queue_draw(app->drawing_area);
    return TRUE;
}

gboolean app_on_key_press(GtkWidget *widget, GdkEventKey *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;
    GError *error = NULL;

    if ((event->state & GDK_CONTROL_MASK) != 0 && (event->keyval == GDK_KEY_c || event->keyval == GDK_KEY_C)) {
        GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        if (app->image != NULL) {
            gtk_clipboard_set_image(clipboard, app->image);
            gtk_clipboard_store(clipboard);
        }
        return TRUE;
    }
    if ((event->state & GDK_CONTROL_MASK) != 0 && (event->keyval == GDK_KEY_s || event->keyval == GDK_KEY_S)) {
        save_overwrite_current(app);
        return TRUE;
    }

    switch (event->keyval) {
    case GDK_KEY_equal:
    case GDK_KEY_plus:
        app_zoom_in(app);
        return TRUE;
    case GDK_KEY_minus:
    case GDK_KEY_underscore:
        app_zoom_out(app);
        return TRUE;
    case GDK_KEY_0:
        app_zoom_100(app);
        return TRUE;
    case GDK_KEY_Left:
    case GDK_KEY_p:
    case GDK_KEY_P:
        if (!app_open_relative(app, -1, &error) && error != NULL) {
            g_printerr("Previous image failed: %s\n", error->message);
            g_error_free(error);
        }
        return TRUE;
    case GDK_KEY_Right:
    case GDK_KEY_n:
    case GDK_KEY_N:
        if (!app_open_relative(app, 1, &error) && error != NULL) {
            g_printerr("Next image failed: %s\n", error->message);
            g_error_free(error);
        }
        return TRUE;
    case GDK_KEY_r:
    case GDK_KEY_R: {
        GdkPixbuf *rotated = gdk_pixbuf_rotate_simple(app->image, GDK_PIXBUF_ROTATE_CLOCKWISE);
        replace_image(app, rotated, TRUE);
        return TRUE;
    }
    case GDK_KEY_h:
    case GDK_KEY_H: {
        GdkPixbuf *flipped = gdk_pixbuf_flip(app->image, TRUE);
        replace_image(app, flipped, FALSE);
        return TRUE;
    }
    case GDK_KEY_v:
    case GDK_KEY_V: {
        GdkPixbuf *flipped = gdk_pixbuf_flip(app->image, FALSE);
        replace_image(app, flipped, FALSE);
        return TRUE;
    }
    case GDK_KEY_e:
    case GDK_KEY_E:
        app_open_external_editor_and_quit(app);
        return TRUE;
    case GDK_KEY_q:
    case GDK_KEY_Q:
    case GDK_KEY_Escape: {
        GApplication *gapp = g_application_get_default();
        if (gapp != NULL) {
            g_application_quit(gapp);
        }
        return TRUE;
    }
    case GDK_KEY_s:
    case GDK_KEY_S:
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        export_with_dialog(app);
        return TRUE;
    default:
        return FALSE;
    }
}

void app_on_window_destroy(GtkWidget *widget, gpointer user_data) {
    AppState *app = user_data;
    gint width = 0;
    gint height = 0;
    gint x = 0;
    gint y = 0;

    if (widget != NULL) {
        gtk_window_get_size(GTK_WINDOW(widget), &width, &height);
        gtk_window_get_position(GTK_WINDOW(widget), &x, &y);
    }

    app->saved_window_width = width;
    app->saved_window_height = height;
    app->has_saved_window_size = TRUE;

    app->saved_window_x = x;
    app->saved_window_y = y;
    app->has_saved_window_position = TRUE;

    app_save_config(app);
}

void app_attach_window(AppState *app) {
    set_window_title(app);
    apply_open_policy(app, TRUE, TRUE);
}
