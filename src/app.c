#include "app.h"

#include <math.h>
#include <string.h>

#define ZOOM_STEP 1.15
#define MIN_ZOOM 0.05
#define MAX_ZOOM 20.0

static void replace_image(AppState *app, GdkPixbuf *pixbuf, gboolean center_after_resize);
static void setup_dir_monitor(AppState *app);
static gboolean refresh_image_list(AppState *app, const gchar *dir_path, const gchar *preferred_name, GError **error);
static void export_with_dialog(AppState *app);
static void save_overwrite_current(AppState *app);
static void trash_current_image(AppState *app);
static void show_error_dialog(AppState *app, const gchar *message);
static void zoom_at_pointer(AppState *app, GtkWidget *widget, gdouble factor, gdouble pointer_x, gdouble pointer_y);
static void clamp_pan_for_zoom(AppState *app, GtkWidget *widget, gdouble zoom);

typedef struct {
    const gchar *id;
    const gchar *label;
    const gchar *default_accel;
} ActionSpec;

static const ActionSpec ACTION_SPECS[ACTION_COUNT] = {
    [ACTION_ZOOM_IN] = {"zoom_in", "Zoom in", "equal"},
    [ACTION_ZOOM_OUT] = {"zoom_out", "Zoom out", "minus"},
    [ACTION_ZOOM_100] = {"zoom_100", "Zoom to 100%", "0"},
    [ACTION_PREV_P] = {"prev_p", "Previous image", "p"},
    [ACTION_NEXT_N] = {"next_n", "Next image", "n"},
    [ACTION_ROTATE] = {"rotate", "Rotate 90°", "r"},
    [ACTION_FLIP_H] = {"flip_h", "Flip horizontally", "h"},
    [ACTION_FLIP_V] = {"flip_v", "Flip vertically", "v"},
    [ACTION_OPEN_EDITOR] = {"open_editor", "Open in editor", "e"},
    [ACTION_QUIT_Q] = {"quit_q", "Quit", "q"},
    [ACTION_QUIT_ESCAPE] = {"quit_escape", "Quit (alternate)", "Escape"},
    [ACTION_COPY_IMAGE] = {"copy_image", "Copy image", "<Control>c"},
    [ACTION_EXPORT_S] = {"export_s", "Export", "s"},
    [ACTION_EXPORT_ENTER] = {"export_enter", "Export (alternate)", "Return"},
    [ACTION_EXPORT_KP_ENTER] = {"export_kp_enter", "Export (keypad)", "KP_Enter"},
    [ACTION_SAVE_OVERWRITE] = {"save_overwrite", "Overwrite image", "<Control>s"},
    [ACTION_DELETE] = {"delete", "Move to Trash", "Delete"},
};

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
    app->open_next_after_delete = g_key_file_get_boolean(key_file, "settings", "open_next_after_delete", NULL);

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

    for (gint action = 0; action < ACTION_COUNT; action++) {
        gchar *value = g_key_file_get_string(key_file, "keybinds", ACTION_SPECS[action].id, NULL);
        if (value != NULL) {
            g_free(app->keybinds[action]);
            app->keybinds[action] = value;
        }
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

static gboolean keybind_matches_event(AppAction action, const gchar *accel, const GdkEventKey *event) {
    guint key = 0;
    GdkModifierType mods = 0;
    GdkModifierType state;

    if (accel == NULL || accel[0] == '\0') {
        return FALSE;
    }

    gtk_accelerator_parse(accel, &key, &mods);
    if (key == 0) {
        return FALSE;
    }

    state = event->state & gtk_accelerator_get_default_mod_mask();
    if (gdk_keyval_to_lower(event->keyval) == gdk_keyval_to_lower(key) && state == mods) {
        return TRUE;
    }

    if (action == ACTION_ZOOM_IN && mods == 0 && key == GDK_KEY_equal) {
        return event->keyval == GDK_KEY_plus || event->keyval == GDK_KEY_KP_Add;
    }
    if (action == ACTION_ZOOM_OUT && mods == 0 && key == GDK_KEY_minus) {
        return event->keyval == GDK_KEY_underscore || event->keyval == GDK_KEY_KP_Subtract;
    }

    return FALSE;
}

static gboolean perform_action(AppState *app, AppAction action) {
    GError *error = NULL;
    switch (action) {
    case ACTION_ZOOM_IN:
        app_zoom_in(app);
        return TRUE;
    case ACTION_ZOOM_OUT:
        app_zoom_out(app);
        return TRUE;
    case ACTION_ZOOM_100:
        app_zoom_100(app);
        return TRUE;
    case ACTION_PREV_P:
        if (!app_open_relative(app, -1, &error) && error != NULL) {
            g_printerr("Previous image failed: %s\n", error->message);
            g_error_free(error);
        }
        return TRUE;
    case ACTION_NEXT_N:
        if (!app_open_relative(app, 1, &error) && error != NULL) {
            g_printerr("Next image failed: %s\n", error->message);
            g_error_free(error);
        }
        return TRUE;
    case ACTION_ROTATE: {
        GdkPixbuf *rotated = gdk_pixbuf_rotate_simple(app->image, GDK_PIXBUF_ROTATE_CLOCKWISE);
        replace_image(app, rotated, TRUE);
        return TRUE;
    }
    case ACTION_FLIP_H: {
        GdkPixbuf *flipped = gdk_pixbuf_flip(app->image, TRUE);
        replace_image(app, flipped, FALSE);
        return TRUE;
    }
    case ACTION_FLIP_V: {
        GdkPixbuf *flipped = gdk_pixbuf_flip(app->image, FALSE);
        replace_image(app, flipped, FALSE);
        return TRUE;
    }
    case ACTION_OPEN_EDITOR:
        app_open_external_editor_and_quit(app);
        return TRUE;
    case ACTION_QUIT_Q:
    case ACTION_QUIT_ESCAPE: {
        GApplication *gapp = g_application_get_default();
        if (gapp != NULL) {
            g_application_quit(gapp);
        }
        return TRUE;
    }
    case ACTION_COPY_IMAGE: {
        GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
        if (app->image != NULL) {
            gtk_clipboard_set_image(clipboard, app->image);
            gtk_clipboard_store(clipboard);
        }
        return TRUE;
    }
    case ACTION_EXPORT_S:
    case ACTION_EXPORT_ENTER:
    case ACTION_EXPORT_KP_ENTER:
        export_with_dialog(app);
        return TRUE;
    case ACTION_SAVE_OVERWRITE:
        save_overwrite_current(app);
        return TRUE;
    case ACTION_DELETE:
        trash_current_image(app);
        return TRUE;
    case ACTION_COUNT:
    default:
        return FALSE;
    }
}

static void set_shortcut(GtkWidget *entry, const gchar *accel) {
    guint key = 0;
    GdkModifierType mods = 0;
    if (*accel != '\0') {
        gtk_accelerator_parse(accel, &key, &mods);
    }
    g_autofree gchar *label = key ? gtk_accelerator_get_label(key, mods) : g_strdup(accel);
    gtk_entry_set_text(GTK_ENTRY(entry), label);
    g_object_set_data_full(G_OBJECT(entry), "accel", g_strdup(accel), g_free);
}

static gboolean on_keybind_entry_key_press(GtkWidget *widget, GdkEventKey *event, gpointer user_data) {
    (void)user_data;
    GdkModifierType mods = event->state & gtk_accelerator_get_default_mod_mask();

    switch (event->keyval) {
    case GDK_KEY_Shift_L:
    case GDK_KEY_Shift_R:
    case GDK_KEY_Control_L:
    case GDK_KEY_Control_R:
    case GDK_KEY_Alt_L:
    case GDK_KEY_Alt_R:
    case GDK_KEY_Meta_L:
    case GDK_KEY_Meta_R:
    case GDK_KEY_Super_L:
    case GDK_KEY_Super_R:
        return TRUE;
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
        return FALSE;
    case GDK_KEY_BackSpace:
        set_shortcut(widget, "");
        return TRUE;
    default:
        break;
    }

    gchar *name = gtk_accelerator_name(gdk_keyval_to_lower(event->keyval), mods);
    set_shortcut(widget, name);
    g_free(name);
    return TRUE;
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

static gboolean is_point_inside_image(AppState *app, gdouble image_x, gdouble image_y) {
    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    return image_x >= 0.0 && image_y >= 0.0 && image_x < image_w && image_y < image_h;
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

static gboolean sample_context_color(AppState *app, gint *out_r, gint *out_g, gint *out_b, gint *out_a) {
    if (app->image == NULL || !app->has_context_sample_point) {
        return FALSE;
    }

    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    gint x = CLAMP((gint)floor(app->context_sample_x), 0, image_w - 1);
    gint y = CLAMP((gint)floor(app->context_sample_y), 0, image_h - 1);

    guchar *pixels = gdk_pixbuf_get_pixels(app->image);
    gint rowstride = gdk_pixbuf_get_rowstride(app->image);
    gint channels = gdk_pixbuf_get_n_channels(app->image);
    gboolean has_alpha = gdk_pixbuf_get_has_alpha(app->image);
    guchar *p = pixels + y * rowstride + x * channels;

    *out_r = p[0];
    *out_g = p[1];
    *out_b = p[2];
    *out_a = has_alpha ? p[3] : 255;
    return TRUE;
}

static gchar *format_color_text(AppState *app, gint r, gint g, gint b, gint a) {
    gchar hex[8];
    g_snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);

    gchar *format = g_strdup(app->color_copy_format ? app->color_copy_format : "#RRGGBB");
    g_strstrip(format);
    gchar *lower = g_ascii_strdown(format, -1);

    if (g_strcmp0(lower, "hex") == 0 || g_strcmp0(lower, "#rrggbb") == 0) {
        g_free(lower);
        g_free(format);
        return g_strdup_printf("#%s", hex);
    }
    if (g_strcmp0(lower, "rgb") == 0) {
        g_free(lower);
        g_free(format);
        return g_strdup_printf("rgb(%d, %d, %d)", r, g, b);
    }
    if (g_strcmp0(lower, "rgba") == 0) {
        g_free(lower);
        g_free(format);
        return g_strdup_printf("rgba(%d, %d, %d, %d)", r, g, b, a);
    }

    g_free(lower);
    GString *out = g_string_new("");
    for (const gchar *cursor = format; *cursor != '\0'; ) {
        if (g_str_has_prefix(cursor, "{r}")) {
            g_string_append_printf(out, "%d", r);
            cursor += 3;
        } else if (g_str_has_prefix(cursor, "{g}")) {
            g_string_append_printf(out, "%d", g);
            cursor += 3;
        } else if (g_str_has_prefix(cursor, "{b}")) {
            g_string_append_printf(out, "%d", b);
            cursor += 3;
        } else if (g_str_has_prefix(cursor, "{a}")) {
            g_string_append_printf(out, "%d", a);
            cursor += 3;
        } else if (g_str_has_prefix(cursor, "{hex}")) {
            g_string_append(out, hex);
            cursor += 5;
        } else {
            g_string_append_c(out, *cursor);
            cursor++;
        }
    }

    g_free(format);
    return g_string_free(out, FALSE);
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

static GFileInfo *image_file_info(GFile *file, GError **error) {
    return g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_TYPE ","
                             G_FILE_ATTRIBUTE_ID_FILE "," G_FILE_ATTRIBUTE_ETAG_VALUE,
                             G_FILE_QUERY_INFO_NONE, NULL, error);
}

static void remember_current_file(AppState *app) {
    g_autoptr(GFile) file = g_file_new_for_path(app->current_path);
    g_clear_object(&app->current_file_info);
    app->current_file_info = image_file_info(file, NULL);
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
    if (app->current_dir != NULL) {
        gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), app->current_dir);
    }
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
            if (g_strcmp0(path, app->current_path) == 0) {
                remember_current_file(app);
            }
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

    remember_current_file(app);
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
    return workarea->width > 0 && workarea->height > 0;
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
    app->view_pan_x = 0.0;
    app->view_pan_y = 0.0;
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

    if (app->images == NULL || app->images->len == 0 || index >= app->images->len) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "No image available at index %u", index);
        return FALSE;
    }

    name = g_ptr_array_index(app->images, index);
    g_autofree gchar *path = g_build_filename(app->current_dir, name, NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GFileInfo) info = image_file_info(file, error);
    if (info == NULL) {
        return FALSE;
    }
    if (g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Not a regular file: %s", path);
        return FALSE;
    }
    next = gdk_pixbuf_new_from_file(path, error);
    if (next == NULL) {
        return FALSE;
    }

    if (app->image != NULL) {
        g_object_unref(app->image);
    }
    app->image = next;

    g_free(app->current_path);
    app->current_path = g_steal_pointer(&path);
    g_set_object(&app->current_file_info, info);

    g_free(app->current_name);
    app->current_name = g_strdup(name);

    app->image_index = index;
    clear_selection(app);
    app->has_context_sample_point = FALSE;

    set_window_title(app);
    if (app->window != NULL) {
        apply_open_policy(app, initial, TRUE);
    }

    return TRUE;
}

static void trash_current_image(AppState *app) {
    if (app->image == NULL || app->current_path == NULL) {
        return;
    }

    g_autoptr(GFile) file = g_file_new_for_path(app->current_path);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInfo) info = image_file_info(file, &error);
    GFileInfo *original = app->current_file_info;

    // A directory monitor refresh can leave an old preview at a reused path.
    if (info == NULL) {
        show_error_dialog(app, error->message);
        return;
    }
    if (original == NULL || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR ||
        g_strcmp0(g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_ID_FILE),
                  g_file_info_get_attribute_string(original, G_FILE_ATTRIBUTE_ID_FILE)) != 0 ||
        g_strcmp0(g_file_info_get_etag(info), g_file_info_get_etag(original)) != 0) {
        show_error_dialog(app, "The file has changed. Reopen it before moving it to Trash.");
        return;
    }
    if (!g_file_trash(file, NULL, &error)) {
        show_error_dialog(app, error->message);
        return;
    }

    if (app->open_next_after_delete) {
        // Rescan immediately, before the monitor fires. Never wrap to earlier files.
        g_autofree gchar *dir = g_path_get_dirname(app->current_path);
        g_autofree gchar *name = g_path_get_basename(app->current_path);
        if (refresh_image_list(app, dir, name, NULL)) {
            for (guint i = 0; i < app->images->len; i++) {
                if (g_strcmp0(g_ptr_array_index(app->images, i), name) > 0 &&
                    open_image_at_index(app, i, FALSE, NULL)) {
                    return;
                }
            }
        }
    }
    gtk_widget_destroy(app->window);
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
    app->has_context_sample_point = FALSE;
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

static void menu_copy_color(GtkWidget *widget, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;
    gint r, g, b, a;

    if (!sample_context_color(app, &r, &g, &b, &a)) {
        return;
    }

    gchar *text = format_color_text(app, r, g, b, a);
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(clipboard, text, -1);
    gtk_clipboard_store(clipboard);
    g_free(text);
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

void app_state_init(AppState *app) {
    app->window = NULL;
    app->drawing_area = NULL;
    app->image = NULL;
    app->scaled = NULL;
    app->current_dir = NULL;
    app->current_name = NULL;
    app->current_path = NULL;
    app->current_file_info = NULL;
    app->images = NULL;
    app->image_index = 0;
    app->zoom = 1.0;
    app->zoom_mode = ZOOM_MODE_MANUAL;

    app->remember_window_position = FALSE;
    app->remember_window_size = FALSE;
    app->open_next_after_delete = FALSE;
    app->delete_keycode = -1;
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
    app->view_pan_x = 0.0;
    app->view_pan_y = 0.0;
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
    app->has_context_sample_point = FALSE;
    app->context_sample_x = 0.0;
    app->context_sample_y = 0.0;
    for (gint action = 0; action < ACTION_COUNT; action++) {
        app->keybinds[action] = g_strdup(ACTION_SPECS[action].default_accel);
    }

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
    g_clear_object(&app->current_file_info);
    g_clear_pointer(&app->external_editor, g_free);
    g_clear_pointer(&app->color_copy_format, g_free);
    for (gint action = 0; action < ACTION_COUNT; action++) {
        g_clear_pointer(&app->keybinds[action], g_free);
    }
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
    g_key_file_set_boolean(key_file, "settings", "open_next_after_delete", app->open_next_after_delete);
    g_key_file_set_string(key_file, "settings", "startup_zoom_mode", startup_mode_to_string(app->startup_zoom_mode));
    g_key_file_set_string(key_file, "settings", "external_editor", app->external_editor ? app->external_editor : "");
    g_key_file_set_string(key_file, "settings", "color_copy_format", app->color_copy_format ? app->color_copy_format : "#RRGGBB");
    for (gint action = 0; action < ACTION_COUNT; action++) {
        g_key_file_set_string(key_file, "keybinds", ACTION_SPECS[action].id, app->keybinds[action] ? app->keybinds[action] : "");
    }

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

gboolean app_open_image(AppState *app, const gchar *path, gboolean initial, GError **error) {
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

    ok = open_image_at_index(app, app->image_index, initial, error);
    g_free(real_path);
    return ok;
}

gboolean app_open_initial_image(AppState *app, const gchar *path, GError **error) {
    return app_open_image(app, path, TRUE, error);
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
    app->view_pan_x = 0.0;
    app->view_pan_y = 0.0;
    gtk_widget_queue_draw(app->drawing_area);
}

void app_zoom_fit(AppState *app) {
    app->zoom_mode = ZOOM_MODE_FIT;
    clear_scaled(app);
    app->view_pan_x = 0.0;
    app->view_pan_y = 0.0;
    gtk_widget_queue_draw(app->drawing_area);
}

static void zoom_at_pointer(AppState *app, GtkWidget *widget, gdouble factor, gdouble pointer_x, gdouble pointer_y) {
    if (app->image == NULL || widget == NULL) {
        return;
    }

    gint alloc_w = gtk_widget_get_allocated_width(widget);
    gint alloc_h = gtk_widget_get_allocated_height(widget);
    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    gdouble old_zoom = app->zoom_mode == ZOOM_MODE_FIT
        ? get_fit_zoom_for_size(alloc_w, alloc_h, image_w, image_h)
        : app->zoom;

    if (old_zoom <= 0.0) {
        old_zoom = 1.0;
    }

    gdouble old_target_w = image_w * old_zoom;
    gdouble old_target_h = image_h * old_zoom;
    gdouble old_offset_x = (alloc_w - old_target_w) / 2.0 + app->view_pan_x;
    gdouble old_offset_y = (alloc_h - old_target_h) / 2.0 + app->view_pan_y;
    gdouble image_x = (pointer_x - old_offset_x) / old_zoom;
    gdouble image_y = (pointer_y - old_offset_y) / old_zoom;

    if (image_x < 0.0) {
        image_x = 0.0;
    } else if (image_x > image_w) {
        image_x = image_w;
    }
    if (image_y < 0.0) {
        image_y = 0.0;
    } else if (image_y > image_h) {
        image_y = image_h;
    }

    gdouble new_zoom = old_zoom * factor;
    if (new_zoom < MIN_ZOOM) {
        new_zoom = MIN_ZOOM;
    } else if (new_zoom > MAX_ZOOM) {
        new_zoom = MAX_ZOOM;
    }

    app->zoom_mode = ZOOM_MODE_MANUAL;
    app->zoom = new_zoom;

    gdouble new_target_w = image_w * new_zoom;
    gdouble new_target_h = image_h * new_zoom;
    gdouble new_center_x = (alloc_w - new_target_w) / 2.0;
    gdouble new_center_y = (alloc_h - new_target_h) / 2.0;
    gdouble new_offset_x = pointer_x - image_x * new_zoom;
    gdouble new_offset_y = pointer_y - image_y * new_zoom;

    app->view_pan_x = new_offset_x - new_center_x;
    app->view_pan_y = new_offset_y - new_center_y;
    clamp_pan_for_zoom(app, widget, new_zoom);

    clear_scaled(app);
    gtk_widget_queue_draw(app->drawing_area);
}

static void clamp_pan_for_zoom(AppState *app, GtkWidget *widget, gdouble zoom) {
    if (app->image == NULL || widget == NULL) {
        return;
    }

    gint alloc_w = gtk_widget_get_allocated_width(widget);
    gint alloc_h = gtk_widget_get_allocated_height(widget);
    gint image_w = gdk_pixbuf_get_width(app->image);
    gint image_h = gdk_pixbuf_get_height(app->image);
    gdouble target_w = image_w * zoom;
    gdouble target_h = image_h * zoom;

    if (target_w <= alloc_w) {
        app->view_pan_x = 0.0;
    } else {
        gdouble center_x = (alloc_w - target_w) / 2.0;
        gdouble min_pan_x = center_x;
        gdouble max_pan_x = -center_x;
        app->view_pan_x = CLAMP(app->view_pan_x, min_pan_x, max_pan_x);
    }

    if (target_h <= alloc_h) {
        app->view_pan_y = 0.0;
    } else {
        gdouble center_y = (alloc_h - target_h) / 2.0;
        gdouble min_pan_y = center_y;
        gdouble max_pan_y = -center_y;
        app->view_pan_y = CLAMP(app->view_pan_y, min_pan_y, max_pan_y);
    }
}

static void add_section(GtkGrid *grid, gint row, const gchar *title) {
    GtkWidget *heading = gtk_label_new(NULL);
    g_autofree gchar *markup = g_markup_printf_escaped("<b>%s</b>", title);
    gtk_label_set_markup(GTK_LABEL(heading), markup);
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_widget_set_margin_top(heading, row == 0 ? 0 : 10);
    gtk_grid_attach(grid, heading, 0, row, 2, 1);
}

static void add_setting(GtkGrid *grid, gint row, const gchar *text, GtkWidget *control) {
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), control);
    gtk_widget_set_hexpand(control, TRUE);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, control, 1, row, 1, 1);
}

static GtkWidget *settings_hint(const gchar *text) {
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), GTK_STYLE_CLASS_DIM_LABEL);
    return label;
}

static GtkWidget *shortcuts_page(const AppState *app, GtkWidget **entries) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *hint = settings_hint("Select a field and press a shortcut. Backspace clears it.");
    GtkWidget *scrolled = gtk_scrolled_window_new(NULL, NULL);
    GtkWidget *grid = gtk_grid_new();

    gtk_container_set_border_width(GTK_CONTAINER(page), 16);
    gtk_box_pack_start(GTK_BOX(page), hint, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), scrolled, TRUE, TRUE, 0);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 4);
    gtk_widget_set_margin_end(grid, 10);

    for (gint action = 0; action < ACTION_COUNT; action++) {
        GtkWidget *entry = gtk_entry_new();
        gtk_editable_set_editable(GTK_EDITABLE(entry), FALSE);
        gtk_entry_set_alignment(GTK_ENTRY(entry), 0.5);
        gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Unassigned");
        set_shortcut(entry, app->keybinds[action]);
        g_signal_connect(entry, "key-press-event", G_CALLBACK(on_keybind_entry_key_press), NULL);
        add_setting(GTK_GRID(grid), action, ACTION_SPECS[action].label, entry);
        entries[action] = entry;
    }
    gtk_container_add(GTK_CONTAINER(scrolled), grid);
    return page;
}

static gboolean validate_shortcuts(GtkWidget **entries, GtkWindow *parent) {
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (gint action = 0; action < ACTION_COUNT; action++) {
        const gchar *accel = g_object_get_data(G_OBJECT(entries[action]), "accel");
        if (*accel == '\0') {
            continue;
        }
        guint key = 0;
        GdkModifierType mods = 0;
        gtk_accelerator_parse(accel, &key, &mods);
        gchar *normalized = gtk_accelerator_name(key, mods);
        const gchar *other = g_hash_table_lookup(seen, normalized);
        if (key == 0 || other != NULL) {
            GtkWidget *dialog = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                GTK_BUTTONS_OK, "Choose a different shortcut for “%s”.", ACTION_SPECS[action].label);
            if (other != NULL) {
                gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                    "This shortcut is already assigned to “%s”.", other);
            }
            gtk_dialog_run(GTK_DIALOG(dialog));
            gtk_widget_destroy(dialog);
            g_free(normalized);
            gtk_widget_grab_focus(entries[action]);
            return FALSE;
        }
        g_hash_table_insert(seen, normalized, (gpointer)ACTION_SPECS[action].label);
    }
    return TRUE;
}

static void on_remember_size_toggled(GtkToggleButton *button, gpointer user_data) {
    GtkComboBox *zoom = GTK_COMBO_BOX(user_data);
    gboolean remember = gtk_toggle_button_get_active(button);
    if (remember) {
        gtk_combo_box_set_active_id(zoom, "fit");
    }
    gtk_widget_set_sensitive(GTK_WIDGET(zoom), !remember);
}

void app_show_settings_dialog(AppState *app) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Settings", GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkNotebook *tabs = GTK_NOTEBOOK(gtk_notebook_new());
    GtkGrid *grid = GTK_GRID(gtk_grid_new());
    GtkWidget *remember = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
    GtkWidget *position = gtk_check_button_new_with_label("Position");
    GtkWidget *size = gtk_check_button_new_with_label("Size");
    GtkWidget *zoom = gtk_combo_box_text_new();
    GtkWidget *after_delete = gtk_combo_box_text_new();
    GtkWidget *editor = gtk_entry_new();
    GtkWidget *color = gtk_combo_box_text_new_with_entry();
    GtkEntry *format = GTK_ENTRY(gtk_bin_get_child(GTK_BIN(color)));
    GtkWidget *entries[ACTION_COUNT];

    gtk_window_set_default_size(GTK_WINDOW(dialog), 480, -1);
    gtk_container_set_border_width(GTK_CONTAINER(dialog), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 18);
    gtk_grid_set_row_spacing(grid, 10);
    gtk_grid_set_column_spacing(grid, 24);
    gtk_box_pack_start(GTK_BOX(content), GTK_WIDGET(tabs), TRUE, TRUE, 6);
    gtk_notebook_append_page(tabs, GTK_WIDGET(grid), gtk_label_new("General"));
    gtk_notebook_append_page(tabs, shortcuts_page(app, entries), gtk_label_new("Shortcuts"));

    add_section(grid, 0, "Window");
    gtk_box_pack_start(GTK_BOX(remember), position, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(remember), size, FALSE, FALSE, 0);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(position), app->remember_window_position);
    add_setting(grid, 1, "Remember", remember);

    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zoom), "auto", "Automatic");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zoom), "fit", "Fit to window");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(zoom), "100", "100%");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(zoom), startup_mode_to_string(app->startup_zoom_mode));
    g_signal_connect(size, "toggled", G_CALLBACK(on_remember_size_toggled), zoom);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(size), app->remember_window_size);
    gtk_widget_set_tooltip_text(size, "Fit images to the saved window size.");
    add_setting(grid, 2, "Startup zoom", zoom);

    add_section(grid, 3, "Deleting images");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(after_delete), "quit", "Quit");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(after_delete), "next", "Open next image");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(after_delete), app->open_next_after_delete ? "next" : "quit");
    add_setting(grid, 4, "After deleting", after_delete);
    gtk_grid_attach(grid, settings_hint("Files go to Trash. If there’s no next image, Preditor quits."), 0, 5, 2, 1);

    add_section(grid, 6, "Tools");
    gtk_entry_set_placeholder_text(GTK_ENTRY(editor), "System default");
    gtk_entry_set_text(GTK_ENTRY(editor), app->external_editor);
    gtk_widget_set_tooltip_text(editor, "Enter a command. Use %f for the image path or leave it out to append the path.");
    add_setting(grid, 7, "External editor", editor);

    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(color), "hex");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(color), "rgb");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(color), "rgba");
    gtk_entry_set_text(format, app->color_copy_format);
    gtk_widget_set_tooltip_text(color, "Choose a preset or enter a template using {r}, {g}, {b}, {a} or {hex}.");
    add_setting(grid, 8, "Copy color as", color);

    gtk_widget_show_all(dialog);
    while (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        if (!validate_shortcuts(entries, GTK_WINDOW(dialog))) {
            gtk_notebook_set_current_page(tabs, 1);
            continue;
        }
        app->remember_window_position = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(position));
        app->remember_window_size = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(size));
        app->startup_zoom_mode = startup_mode_from_string(gtk_combo_box_get_active_id(GTK_COMBO_BOX(zoom)));
        app->open_next_after_delete = g_strcmp0(gtk_combo_box_get_active_id(GTK_COMBO_BOX(after_delete)), "next") == 0;
        g_free(app->external_editor);
        app->external_editor = g_strdup(gtk_entry_get_text(GTK_ENTRY(editor)));
        g_free(app->color_copy_format);
        app->color_copy_format = g_strdup(gtk_entry_get_text(format));
        for (gint action = 0; action < ACTION_COUNT; action++) {
            g_free(app->keybinds[action]);
            app->keybinds[action] = g_strdup(g_object_get_data(G_OBJECT(entries[action]), "accel"));
        }
        app_save_config(app);
        break;
    }
    gtk_widget_destroy(dialog);
}

void app_show_zoom_menu(AppState *app, GdkEventButton *event) {
    GtkWidget *menu = gtk_menu_new();
    GtkWidget *zoom_100 = gtk_menu_item_new_with_label("zoom 100%");
    GtkWidget *zoom_fit = gtk_menu_item_new_with_label("zoom to fit");
    GtkWidget *sep_zoom = gtk_separator_menu_item_new();
    GtkWidget *copy_image = gtk_menu_item_new_with_label("copy image");
    GtkWidget *copy_color = gtk_menu_item_new_with_label("copy color");
    GtkWidget *export_item = gtk_menu_item_new_with_label("export...");
    GtkWidget *sep_actions = gtk_separator_menu_item_new();
    GtkWidget *open_editor = gtk_menu_item_new_with_label("open in editor");
    GtkWidget *settings = gtk_menu_item_new_with_label("settings");
    GtkWidget *sep_quit = gtk_separator_menu_item_new();
    GtkWidget *quit_item = gtk_menu_item_new_with_label("quit");

    g_signal_connect(zoom_100, "activate", G_CALLBACK(menu_zoom_100), app);
    g_signal_connect(zoom_fit, "activate", G_CALLBACK(menu_zoom_fit), app);
    g_signal_connect(copy_image, "activate", G_CALLBACK(menu_copy_image), app);
    g_signal_connect(copy_color, "activate", G_CALLBACK(menu_copy_color), app);
    g_signal_connect(export_item, "activate", G_CALLBACK(menu_export), app);
    g_signal_connect(open_editor, "activate", G_CALLBACK(menu_open_editor), app);
    g_signal_connect(settings, "activate", G_CALLBACK(menu_open_settings), app);
    g_signal_connect(quit_item, "activate", G_CALLBACK(menu_quit), app);

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_100);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), zoom_fit);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sep_zoom);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_image);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy_color);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), export_item);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sep_actions);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), open_editor);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), settings);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), sep_quit);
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

    gdouble x = (alloc_w - target_w) / 2.0 + app->view_pan_x;
    gdouble y = (alloc_h - target_h) / 2.0 + app->view_pan_y;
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
    AppState *app = user_data;

    if (event->direction == GDK_SCROLL_UP) {
        zoom_at_pointer(app, widget, ZOOM_STEP, event->x, event->y);
    } else if (event->direction == GDK_SCROLL_DOWN) {
        zoom_at_pointer(app, widget, 1.0 / ZOOM_STEP, event->x, event->y);
    }

    return TRUE;
}

gboolean app_on_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;

    if (event->button == GDK_BUTTON_SECONDARY) {
        gdouble image_x = 0.0;
        gdouble image_y = 0.0;
        app->has_context_sample_point = FALSE;
        if (app->image != NULL && get_widget_to_image(app, event->x, event->y, &image_x, &image_y)) {
            if (is_point_inside_image(app, image_x, image_y)) {
                clamp_image_point(app, &image_x, &image_y);
                app->context_sample_x = image_x;
                app->context_sample_y = image_y;
                app->has_context_sample_point = TRUE;
            }
        }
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

    if (event->keyval == GDK_KEY_Left) {
        return perform_action(app, ACTION_PREV_P);
    }
    if (event->keyval == GDK_KEY_Right) {
        return perform_action(app, ACTION_NEXT_N);
    }

    for (gint action = 0; action < ACTION_COUNT; action++) {
        if (keybind_matches_event((AppAction)action, app->keybinds[action], event)) {
            if (action == ACTION_DELETE) {
                if (app->delete_keycode != -1) {
                    return TRUE;
                }
                app->delete_keycode = event->hardware_keycode;
            }
            return perform_action(app, (AppAction)action);
        }
    }

    return FALSE;
}

static gboolean on_key_release(GtkWidget *widget, GdkEventKey *event, gpointer user_data) {
    (void)widget;
    AppState *app = user_data;
    if (event->hardware_keycode == app->delete_keycode) {
        app->delete_keycode = -1;
    }
    return FALSE;
}

static gboolean on_focus_out(GtkWidget *widget, GdkEventFocus *event, gpointer user_data) {
    (void)widget;
    (void)event;
    AppState *app = user_data;
    app->delete_keycode = -1;
    return FALSE;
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
    g_signal_connect(app->window, "key-release-event", G_CALLBACK(on_key_release), app);
    g_signal_connect(app->window, "focus-out-event", G_CALLBACK(on_focus_out), app);
    set_window_title(app);
    apply_open_policy(app, TRUE, TRUE);
}
