#ifndef PREDITOR_APP_H
#define PREDITOR_APP_H

#include <gtk/gtk.h>

typedef enum {
    ZOOM_MODE_MANUAL = 0,
    ZOOM_MODE_FIT = 1
} ZoomMode;

typedef enum {
    STARTUP_ZOOM_AUTO = 0,
    STARTUP_ZOOM_FIT = 1,
    STARTUP_ZOOM_100 = 2
} StartupZoomMode;

typedef enum {
    SELECTION_DRAG_NONE = 0,
    SELECTION_DRAG_CREATE = 1,
    SELECTION_DRAG_MOVE = 2
} SelectionDragMode;

typedef enum {
    ACTION_ZOOM_IN = 0,
    ACTION_ZOOM_OUT,
    ACTION_ZOOM_100,
    ACTION_PREV_P,
    ACTION_NEXT_N,
    ACTION_ROTATE,
    ACTION_FLIP_H,
    ACTION_FLIP_V,
    ACTION_OPEN_EDITOR,
    ACTION_QUIT_Q,
    ACTION_QUIT_ESCAPE,
    ACTION_COPY_IMAGE,
    ACTION_EXPORT_S,
    ACTION_EXPORT_ENTER,
    ACTION_EXPORT_KP_ENTER,
    ACTION_SAVE_OVERWRITE,
    ACTION_DELETE,
    ACTION_COUNT
} AppAction;

typedef struct {
    GtkWidget *window;
    GtkWidget *drawing_area;

    GdkPixbuf *image;
    GdkPixbuf *scaled;

    gchar *current_dir;
    gchar *current_name;
    gchar *current_path;
    GFileInfo *current_file_info;

    GPtrArray *images;
    guint image_index;

    gdouble zoom;
    ZoomMode zoom_mode;

    gboolean remember_window_position;
    gboolean remember_window_size;
    gboolean open_next_after_delete;
    gint delete_keycode;
    StartupZoomMode startup_zoom_mode;

    gboolean has_saved_window_position;
    gboolean has_saved_window_size;
    gint saved_window_x;
    gint saved_window_y;
    gint saved_window_width;
    gint saved_window_height;

    gchar *external_editor;
    gchar *color_copy_format;

    gdouble render_zoom;
    gdouble render_offset_x;
    gdouble render_offset_y;
    gint render_target_w;
    gint render_target_h;
    gdouble view_pan_x;
    gdouble view_pan_y;

    gboolean selection_active;
    gint selection_x;
    gint selection_y;
    gint selection_w;
    gint selection_h;

    gboolean selection_drag_active;
    SelectionDragMode selection_drag_mode;
    gdouble selection_drag_anchor_x;
    gdouble selection_drag_anchor_y;
    gint selection_drag_origin_x;
    gint selection_drag_origin_y;

    GFileMonitor *dir_monitor;
    guint dir_refresh_source;

    gboolean has_context_sample_point;
    gdouble context_sample_x;
    gdouble context_sample_y;

    gchar *keybinds[ACTION_COUNT];
} AppState;

void app_state_init(AppState *app);
void app_state_cleanup(AppState *app);

gboolean app_open_initial_image(AppState *app, const gchar *path, GError **error);
gboolean app_open_image(AppState *app, const gchar *path, gboolean initial, GError **error);
gboolean app_open_relative(AppState *app, gint direction, GError **error);
void app_attach_window(AppState *app);

void app_zoom_in(AppState *app);
void app_zoom_out(AppState *app);
void app_zoom_100(AppState *app);
void app_zoom_fit(AppState *app);
void app_save_config(const AppState *app);

void app_show_zoom_menu(AppState *app, GdkEventButton *event);
void app_open_external_editor_and_quit(AppState *app);
void app_show_settings_dialog(AppState *app);

gboolean app_on_draw(GtkWidget *widget, cairo_t *cr, gpointer user_data);
gboolean app_on_scroll(GtkWidget *widget, GdkEventScroll *event, gpointer user_data);
gboolean app_on_button_press(GtkWidget *widget, GdkEventButton *event, gpointer user_data);
gboolean app_on_button_release(GtkWidget *widget, GdkEventButton *event, gpointer user_data);
gboolean app_on_motion_notify(GtkWidget *widget, GdkEventMotion *event, gpointer user_data);
gboolean app_on_key_press(GtkWidget *widget, GdkEventKey *event, gpointer user_data);
void app_on_window_destroy(GtkWidget *widget, gpointer user_data);

#endif
