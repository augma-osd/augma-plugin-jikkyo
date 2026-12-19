#include <gtk/gtk.h>
#include <gtk-layer-shell.h>
#include <libsoup/soup.h>
#include <json-c/json.h>
#include <pango/pangocairo.h>
#include <gdk/gdkwayland.h>
#include <wayland-client.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <glib-unix.h>
#include <libintl.h>
#include <locale.h>

#define N_(s) (s)

/* The manifest label is rendered by Augma using this plugin's catalog. */
static const char *const manifest_label __attribute__((unused)) = N_("plugin.jikkyo.label");

typedef struct {
    char *text;
    double r, g, b;
    int position, size, lane, width, height;
    int last_x, last_y;
    bool drawn;
    gint64 start;
    cairo_surface_t *image;
    struct wl_surface *surface;
    struct wl_subsurface *subsurface;
    struct wl_buffer *buffer;
} Comment;

typedef struct {
    GtkWidget *probe;
    int width, height, lane_height, inset, lane_count;
    SoupSession *session;
    SoupWebsocketConnection *watch, *comments;
    GPtrArray *items;
    GThreadPool *render_pool;
    guint timer;
    int exit_code;
    int channel;
    bool started;
    bool mock;
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_subcompositor *subcompositor;
    struct wl_shm *shm;
    struct wl_callback *frame;
} App;

static void comment_free(gpointer data) {
    Comment *c = data;
    if (c->subsurface) wl_subsurface_destroy(c->subsurface);
    if (c->surface) wl_surface_destroy(c->surface);
    if (c->buffer) wl_buffer_destroy(c->buffer);
    if (c->image) cairo_surface_destroy(c->image);
    g_free(c->text);
    g_free(c);
}

static void position_comment(App *app, Comment *c, gint64 now, int *x, int *y) {
    int width = app->width;
    *x = c->position ? (width - c->width) / 2 :
        width - (int)((width + c->width) * (now - c->start) / 6000000.0);
    *y = app->inset + c->lane * app->lane_height;
}

static void render_comment(Comment *c, int height) {
    PangoFontMap *map = pango_cairo_font_map_new();
    PangoContext *context = pango_font_map_create_context(map);
    PangoLayout *layout = pango_layout_new(context);
    pango_layout_set_text(layout, c->text, -1);
    PangoFontDescription *font = pango_font_description_from_string("Kosugi Maru Bold");
    pango_font_description_set_absolute_size(font, MAX(18, height * c->size / 1080) * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_layout_get_pixel_size(layout, &c->width, &c->height);
    c->width += 8;
    c->height += 8;
    if (c->image) cairo_surface_destroy(c->image);
    c->image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, c->width, c->height);
    cairo_t *cr = cairo_create(c->image);
    cairo_move_to(cr, 4, 4);
    pango_cairo_layout_path(cr, layout);
    cairo_set_line_width(cr, MAX(3.0, height * 4.0 / 1080));
    cairo_set_source_rgba(cr, 0, 0, 0, 0.9);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgb(cr, c->r, c->g, c->b);
    cairo_fill(cr);
    cairo_destroy(cr);
    pango_font_description_free(font);
    g_object_unref(layout);
    g_object_unref(context);
    g_object_unref(map);
}

typedef struct { int x1, y1, x2, y2; bool valid; } Damage;

static void frame_done(void *data, struct wl_callback *callback, uint32_t time) {
    (void)time;
    App *app = data;
    wl_callback_destroy(callback);
    app->frame = NULL;
}

static const struct wl_callback_listener frame_listener = { .done = frame_done };

static void extend_damage(Damage *d, App *app, int x, int y, int w, int h) {
    int x1 = MAX(0, x), y1 = MAX(0, y);
    int x2 = MIN(app->width, x + w), y2 = MIN(app->height, y + h);
    if (x1 >= x2 || y1 >= y2) return;
    if (!d->valid) { *d = (Damage){ x1, y1, x2, y2, true }; return; }
    d->x1 = MIN(d->x1, x1); d->y1 = MIN(d->y1, y1);
    d->x2 = MAX(d->x2, x2); d->y2 = MAX(d->y2, y2);
}

static gboolean tick(gpointer data) {
    App *app = data;
    if (app->frame) return G_SOURCE_CONTINUE;
    gint64 now = g_get_monotonic_time();
    struct wl_surface *parent = gdk_wayland_window_get_wl_surface(gtk_widget_get_window(app->probe));
    Damage damage[32] = {0};
    bool changed = false;
    for (guint i = 0; i < app->items->len;) {
        Comment *c = g_ptr_array_index(app->items, i);
        if (now - c->start >= 6000000) {
            if (c->drawn) extend_damage(&damage[c->lane], app, c->last_x, c->last_y, c->width, c->height);
            g_ptr_array_remove_index(app->items, i); changed = true; continue;
        }
        int x, y;
        position_comment(app, c, now, &x, &y);
        if (c->drawn && x == c->last_x && y == c->last_y) { i++; continue; }
        if (c->drawn) extend_damage(&damage[c->lane], app, c->last_x, c->last_y, c->width, c->height);
        c->last_x = x; c->last_y = y;
        wl_subsurface_set_position(c->subsurface, x, y);
        extend_damage(&damage[c->lane], app, x, y, c->width, c->height);
        c->drawn = true;
        changed = true;
        i++;
    }
    if (changed) {
        for (int i = 0; i < app->lane_count; i++) {
            Damage *d = &damage[i];
            if (d->valid) wl_surface_damage(parent, d->x1, d->y1, d->x2 - d->x1, d->y2 - d->y1);
        }
        app->frame = wl_surface_frame(parent);
        wl_callback_add_listener(app->frame, &frame_listener, app);
        wl_surface_commit(parent);
        wl_display_flush(app->display);
    }
    if (app->items->len) return G_SOURCE_CONTINUE;
    app->timer = 0;
    return G_SOURCE_REMOVE;
}

static gboolean draw(GtkWidget *widget, cairo_t *cr, gpointer data) {
    (void)widget; (void)data;
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    return TRUE;
}

static void attach_comment(App *app, Comment *c) {
    int stride = cairo_image_surface_get_stride(c->image);
    size_t size = (size_t)stride * (size_t)c->height;
    int fd = memfd_create("augma-plugin-jikkyo", MFD_CLOEXEC);
    ftruncate(fd, (off_t)size);
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    cairo_surface_flush(c->image);
    memcpy(data, cairo_image_surface_get_data(c->image), size);
    struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int)size);
    c->buffer = wl_shm_pool_create_buffer(pool, 0, c->width, c->height, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    munmap(data, size);
    close(fd);
    c->surface = wl_compositor_create_surface(app->compositor);
    struct wl_region *region = wl_compositor_create_region(app->compositor);
    wl_surface_set_input_region(c->surface, region);
    wl_region_destroy(region);
    struct wl_surface *parent = gdk_wayland_window_get_wl_surface(gtk_widget_get_window(app->probe));
    c->subsurface = wl_subcompositor_get_subsurface(app->subcompositor, c->surface, parent);
    wl_subsurface_set_desync(c->subsurface);
    wl_subsurface_set_position(c->subsurface, app->width, app->inset + c->lane * app->lane_height);
    wl_surface_attach(c->surface, c->buffer, 0, 0);
    wl_surface_damage(c->surface, 0, 0, c->width, c->height);
    wl_surface_commit(c->surface);
    wl_surface_commit(parent);
    wl_display_flush(app->display);
}

static gboolean set_input_region(gpointer data);

static void start_watch(App *app);
static gboolean mock_comment(gpointer data);

static void output_resized(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
    (void)widget;
    App *app = data;
    if (allocation->width <= 1 || allocation->height <= 1) return;
    if (app->width == allocation->width && app->height == allocation->height) return;
    app->width = allocation->width; app->height = allocation->height;
    app->lane_height = MAX(24, app->height * 80 / 1080);
    app->inset = app->height * 25 / 1080;
    int count = MIN(32, MAX(1, (app->height - 2 * app->inset) / app->lane_height));
    for (guint i = 0; i < app->items->len;) {
        Comment *c = g_ptr_array_index(app->items, i);
        if (c->lane >= count) { g_ptr_array_remove_index(app->items, i); continue; }
        render_comment(c, app->height);
        wl_subsurface_destroy(c->subsurface);
        wl_surface_destroy(c->surface);
        wl_buffer_destroy(c->buffer);
        attach_comment(app, c);
        c->drawn = false;
        i++;
    }
    gtk_widget_queue_draw(app->probe);
    app->lane_count = count;
    if (!app->started) {
        app->started = true;
        if (app->mock) g_timeout_add(700, mock_comment, app);
        else start_watch(app);
    }
}

typedef struct { App *app; Comment *comment; int height; } PendingComment;

static gboolean show_rendered_comment(gpointer data) {
    PendingComment *pending = data;
    App *app = pending->app;
    Comment *c = pending->comment;
    if (pending->height != app->height) {
        pending->height = app->height;
        g_thread_pool_push(app->render_pool, pending, NULL);
        return G_SOURCE_REMOVE;
    }
    int width = app->width;
    int lanes = app->lane_count;
    gint64 now = g_get_monotonic_time();
    c->lane = -1;
    for (int lane = 0; lane < lanes; lane++) {
        bool occupied = false;
        for (guint i = 0; i < app->items->len; i++) {
            Comment *other = g_ptr_array_index(app->items, i);
            int physical_lane = c->position == 2 ? lanes - 1 - lane : lane;
            int other_lane = other->lane;
            if (other_lane != physical_lane) continue;
            gint64 age = now - other->start;
            if (c->position || other->position ||
                age < 6000000.0 * (other->width + 12) / (width + other->width) ||
                age < 6000000.0 * c->width / (width + c->width)) {
                occupied = true;
                break;
            }
        }
        if (!occupied) { c->lane = c->position == 2 ? lanes - 1 - lane : lane; break; }
    }
    if (c->lane < 0) { comment_free(c); g_free(pending); return G_SOURCE_REMOVE; }
    c->start = now;
    attach_comment(app, c);
    g_ptr_array_add(app->items, c);
    if (!app->timer) app->timer = g_timeout_add(33, tick, app);
    g_free(pending);
    return G_SOURCE_REMOVE;
}

static void render_pending(gpointer data, gpointer user_data) {
    (void)user_data;
    PendingComment *pending = data;
    render_comment(pending->comment, pending->height);
    g_idle_add(show_rendered_comment, pending);
}

static void receive_comment(App *app, struct json_object *root) {
    struct json_object *chat, *body, *mail;
    if (!json_object_object_get_ex(root, "chat", &chat) ||
        !json_object_object_get_ex(chat, "content", &body)) return;
    const char *text = json_object_get_string(body);
    if (!text || !*text) return;
    Comment *c = g_new0(Comment, 1);
    c->text = g_strdup(text);
    c->r = c->g = c->b = 1;
    c->size = 56;
    if (json_object_object_get_ex(chat, "mail", &mail)) {
        char **words = g_strsplit(json_object_get_string(mail), " ", -1);
        for (int i = 0; words[i]; i++) {
            const char *w = words[i];
            if (!strcmp(w, "ue")) c->position = 1;
            else if (!strcmp(w, "shita")) c->position = 2;
            else if (!strcmp(w, "big")) c->size = 72;
            else if (!strcmp(w, "small")) c->size = 42;
            else if (!strcmp(w, "red")) { c->r = 1; c->g = c->b = 0; }
            else if (!strcmp(w, "blue")) { c->b = 1; c->r = c->g = 0; }
            else if (!strcmp(w, "green")) { c->g = 1; c->r = c->b = 0; }
            else if (!strcmp(w, "yellow")) { c->r = c->g = 1; c->b = 0; }
            else if (!strcmp(w, "cyan")) { c->g = c->b = 1; c->r = 0; }
            else if (!strcmp(w, "pink")) { c->r = 1; c->g = 0.5; c->b = 0.6; }
            else if (!strcmp(w, "orange")) { c->r = 1; c->g = 0.65; c->b = 0; }
            else if (!strcmp(w, "purple")) { c->r = 0.6; c->g = 0; c->b = 1; }
            else if (!strcmp(w, "black")) c->r = c->g = c->b = 0;
        }
        g_strfreev(words);
    }
    PendingComment *pending = g_new(PendingComment, 1);
    *pending = (PendingComment){ app, c, app->height };
    g_thread_pool_push(app->render_pool, pending, NULL);
}

static gboolean mock_comment(gpointer data) {
    static const char *messages[] = {
        N_("plugin.jikkyo.mock.greeting"), N_("plugin.jikkyo.mock.readable_size"),
        N_("plugin.jikkyo.mock.right_to_left"), N_("plugin.jikkyo.mock.smooth_motion"), N_("plugin.jikkyo.mock.japanese_sample"),
        N_("plugin.jikkyo.mock.long_comment"), N_("plugin.jikkyo.mock.playing_video"), N_("plugin.jikkyo.mock.colored_comment")
    };
    static unsigned int index;
    struct json_object *root = json_object_new_object();
    struct json_object *chat = json_object_new_object();
    json_object_object_add(chat, "content", json_object_new_string(dgettext("augma-plugin-jikkyo", messages[index % G_N_ELEMENTS(messages)])));
    json_object_object_add(chat, "mail", json_object_new_string(index % 4 == 3 ? "cyan" : "white"));
    json_object_object_add(root, "chat", chat);
    receive_comment(data, root);
    json_object_put(root);
    index++;
    return G_SOURCE_CONTINUE;
}

static void comment_message(SoupWebsocketConnection *ws, int type, GBytes *message, gpointer data) {
    (void)ws;
    if (type != SOUP_WEBSOCKET_DATA_TEXT) return;
    gsize len;
    const char *bytes = g_bytes_get_data(message, &len);
    struct json_tokener *tok = json_tokener_new();
    struct json_object *obj = json_tokener_parse_ex(tok, bytes, (int)len);
    if (obj) {
        if (json_object_is_type(obj, json_type_array)) {
            for (size_t i = 0; i < json_object_array_length(obj); i++)
                receive_comment(data, json_object_array_get_idx(obj, i));
        } else receive_comment(data, obj);
        json_object_put(obj);
    }
    json_tokener_free(tok);
}

typedef struct { App *app; char *thread; char *key; } CommentConnect;
static void connection_closed(SoupWebsocketConnection *ws, gpointer data) {
    (void)ws;
    App *app = data;
    app->exit_code = 1;
    gtk_main_quit();
}

static void comment_connected(GObject *source, GAsyncResult *res, gpointer data) {
    CommentConnect *ctx = data;
    GError *error = NULL;
    SoupWebsocketConnection *ws = soup_session_websocket_connect_finish(SOUP_SESSION(source), res, &error);
    if (ws) {
        ctx->app->comments = ws;
        g_signal_connect(ws, "message", G_CALLBACK(comment_message), ctx->app);
        g_signal_connect(ws, "closed", G_CALLBACK(connection_closed), ctx->app);
        struct json_object *arr = json_object_new_array();
        struct json_object *outer = json_object_new_object(), *thread = json_object_new_object();
        json_object_object_add(thread, "thread", json_object_new_string(ctx->thread));
        json_object_object_add(thread, "threadkey", json_object_new_string(ctx->key));
        json_object_object_add(thread, "version", json_object_new_string("20061206"));
        json_object_object_add(thread, "user_id", json_object_new_string(""));
        json_object_object_add(thread, "res_from", json_object_new_int(-1));
        json_object_object_add(outer, "thread", thread);
        json_object_array_add(arr, outer);
        soup_websocket_connection_send_text(ws, json_object_to_json_string(arr));
        json_object_put(arr);
    } else {
        g_printerr("comment connection: %s\n", error->message);
        g_error_free(error);
        ctx->app->exit_code = 1;
        gtk_main_quit();
    }
    g_free(ctx->thread); g_free(ctx->key); g_free(ctx);
}

static void watch_message(SoupWebsocketConnection *ws, int type, GBytes *message, gpointer data) {
    App *app = data;
    if (type != SOUP_WEBSOCKET_DATA_TEXT) return;
    gsize len;
    const char *bytes = g_bytes_get_data(message, &len);
    struct json_tokener *tok = json_tokener_new();
    struct json_object *obj = json_tokener_parse_ex(tok, bytes, (int)len), *field;
    json_tokener_free(tok);
    if (!obj) return;
    if (json_object_object_get_ex(obj, "type", &field)) {
        const char *event = json_object_get_string(field);
        if (!strcmp(event, "ping")) {
            soup_websocket_connection_send_text(ws, "{\"type\":\"pong\"}");
            soup_websocket_connection_send_text(ws, "{\"type\":\"keepSeat\"}");
        } else if (!strcmp(event, "room")) {
            struct json_object *d, *server, *uri, *thread, *key;
            if (json_object_object_get_ex(obj, "data", &d) &&
                json_object_object_get_ex(d, "messageServer", &server) &&
                json_object_object_get_ex(server, "uri", &uri) &&
                json_object_object_get_ex(d, "threadId", &thread) &&
                json_object_object_get_ex(d, "yourPostKey", &key)) {
                CommentConnect *ctx = g_new0(CommentConnect, 1);
                ctx->app = app; ctx->thread = g_strdup(json_object_get_string(thread));
                ctx->key = g_strdup(json_object_get_string(key));
                SoupMessage *request = soup_message_new("GET", json_object_get_string(uri));
                static char *protocols[] = { "msg.nicovideo.jp#json", NULL };
                soup_session_websocket_connect_async(app->session, request, NULL, protocols, G_PRIORITY_DEFAULT, NULL, comment_connected, ctx);
                g_object_unref(request);
            }
        }
    }
    json_object_put(obj);
}

static void watch_connected(GObject *source, GAsyncResult *res, gpointer data) {
    App *app = data;
    GError *error = NULL;
    app->watch = soup_session_websocket_connect_finish(SOUP_SESSION(source), res, &error);
    if (!app->watch) {
        g_printerr("watch connection: %s\n", error->message);
        g_error_free(error);
        app->exit_code = 1;
        gtk_main_quit();
        return;
    }
    g_signal_connect(app->watch, "message", G_CALLBACK(watch_message), app);
    g_signal_connect(app->watch, "closed", G_CALLBACK(connection_closed), app);
    soup_websocket_connection_send_text(app->watch, "{\"type\":\"startWatching\",\"data\":{\"reconnect\":false}}");
}

static void start_watch(App *app) {
    char *url = g_strdup_printf("https://nx-jikkyo.tsukumijima.net/api/v1/channels/jk%d/ws/watch", app->channel);
    SoupMessage *request = soup_message_new("GET", url);
    soup_session_websocket_connect_async(app->session, request, NULL, NULL, G_PRIORITY_DEFAULT, NULL, watch_connected, app);
    g_object_unref(request);
    g_free(url);
}

static int channel_id(int nid, int sid) {
    struct json_object *channels = json_object_from_file(JIKKO_DATADIR "/channels.json");
    if (!channels) return -1;
    int result = -1;
    for (size_t i = 0; i < json_object_array_length(channels); i++) {
        struct json_object *item = json_object_array_get_idx(channels, i), *n, *s, *j;
        if (!json_object_object_get_ex(item, "network_id", &n) ||
            !json_object_object_get_ex(item, "service_id", &s) ||
            !json_object_object_get_ex(item, "jikkyo_id", &j)) continue;
        int mapped = (int)strtol(json_object_get_string(s), NULL, 0);
        int network = json_object_get_int(n);
        if ((nid == network && sid == mapped) ||
            (nid >= 0x7880 && nid <= 0x7fef && network == 15 && sid >= mapped && sid <= mapped + 2)) {
            result = json_object_get_int(j); break;
        }
    }
    json_object_put(channels);
    return result;
}

static gboolean set_input_region(gpointer data) {
    GtkWidget *widget = data;
    cairo_region_t *empty = cairo_region_create();
    gtk_widget_input_shape_combine_region(widget, empty);
    cairo_region_destroy(empty);
    gtk_widget_queue_draw(widget);
    return G_SOURCE_REMOVE;
}

static gboolean quit_signal(gpointer data) { (void)data; gtk_main_quit(); return G_SOURCE_REMOVE; }

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version) {
    (void)version;
    App *app = data;
    if (!strcmp(interface, "wl_compositor"))
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    else if (!strcmp(interface, "wl_subcompositor"))
        app->subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
    else if (!strcmp(interface, "wl_shm"))
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
}
static void registry_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}
static const struct wl_registry_listener registry_listener = { registry_global, registry_remove };

int main(int argc, char **argv) {
    const char *all_locale = getenv("LC_ALL");
    if (all_locale && all_locale[0]) {
        char *saved_locale = g_strdup(all_locale);
        const char *categories[] = { "LC_CTYPE", "LC_NUMERIC", "LC_TIME", "LC_COLLATE", "LC_MONETARY" };
        for (size_t i = 0; i < sizeof(categories) / sizeof(categories[0]); i++)
            setenv(categories[i], saved_locale, 1);
        unsetenv("LC_ALL");
        g_free(saved_locale);
    }
    setenv("LC_MESSAGES", "ja_JP.UTF-8", 1);
    const char *locale = getenv("AUGMA_LOCALE");
    char *language = g_strdup(locale ? locale : "ja");
    for (char *p = language; *p; p++) if (*p == '-') *p = '_';
    char *languages = g_strdup_printf("%s:ja", language);
    setenv("LANGUAGE", languages, 1);
    g_free(languages);
    g_free(language);
    setlocale(LC_MESSAGES, "ja_JP.UTF-8");
    bindtextdomain("augma-plugin-jikkyo", JIKKO_LOCALEDIR);
    bind_textdomain_codeset("augma-plugin-jikkyo", "UTF-8");
    gtk_disable_setlocale();
    bool mock = argc == 2 && !strcmp(argv[1], "--mock");
    if (!mock && (argc != 5 || strcmp(argv[1], "--network-id") || strcmp(argv[3], "--service-id"))) return 2;
    int jk = mock ? 0 : channel_id(atoi(argv[2]), atoi(argv[4]));
    if (jk < 0) return 0;
    gtk_init(&argc, &argv);
    App app = {0};
    app.items = g_ptr_array_new_with_free_func(comment_free);
    app.render_pool = g_thread_pool_new(render_pending, NULL, 1, FALSE, NULL);
    app.display = gdk_wayland_display_get_wl_display(gdk_display_get_default());
    app.registry = wl_display_get_registry(app.display);
    wl_registry_add_listener(app.registry, &registry_listener, &app);
    wl_display_roundtrip(app.display);
    app.channel = jk;
    app.mock = mock;
    app.session = soup_session_new();
    app.probe = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_app_paintable(app.probe, TRUE);
    gtk_widget_set_visual(app.probe, gdk_screen_get_rgba_visual(gtk_widget_get_screen(app.probe)));
    gtk_layer_init_for_window(GTK_WINDOW(app.probe));
    gtk_layer_set_namespace(GTK_WINDOW(app.probe), "augma-plugin-jikkyo-size");
    gtk_layer_set_layer(GTK_WINDOW(app.probe), GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(app.probe), -1);
    for (int edge = GTK_LAYER_SHELL_EDGE_LEFT; edge <= GTK_LAYER_SHELL_EDGE_BOTTOM; edge++)
        gtk_layer_set_anchor(GTK_WINDOW(app.probe), edge, TRUE);
    g_signal_connect(app.probe, "draw", G_CALLBACK(draw), &app);
    g_signal_connect(app.probe, "size-allocate", G_CALLBACK(output_resized), &app);
    gtk_widget_show_all(app.probe);
    g_idle_add(set_input_region, app.probe);
    g_unix_signal_add(SIGTERM, quit_signal, NULL);
    gtk_main();
    g_thread_pool_free(app.render_pool, FALSE, TRUE);
    if (app.watch) g_object_unref(app.watch);
    if (app.comments) g_object_unref(app.comments);
    if (app.frame) wl_callback_destroy(app.frame);
    gtk_widget_destroy(app.probe);
    g_object_unref(app.session);
    g_ptr_array_unref(app.items);
    wl_shm_destroy(app.shm);
    wl_subcompositor_destroy(app.subcompositor);
    wl_compositor_destroy(app.compositor);
    wl_registry_destroy(app.registry);
    return app.exit_code;
}
