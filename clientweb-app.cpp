#include <gtk/gtk.h>
#include <vte/vte.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

struct WebKitApi {
    void *library = nullptr;
    GtkWidget *(*new_view)() = nullptr;
    void (*load_uri)(GtkWidget *, const gchar *) = nullptr;
    void (*go_back)(GtkWidget *) = nullptr;
    gboolean (*can_go_back)(GtkWidget *) = nullptr;
    void (*go_forward)(GtkWidget *) = nullptr;
    gboolean (*can_go_forward)(GtkWidget *) = nullptr;
    void (*reload)(GtkWidget *) = nullptr;
    void (*stop_loading)(GtkWidget *) = nullptr;
    const gchar *(*get_uri)(GtkWidget *) = nullptr;
    const gchar *(*get_title)(GtkWidget *) = nullptr;
    void *(*new_ephemeral_context)() = nullptr;
    GtkWidget *(*new_view_with_context)(void *) = nullptr;
    gboolean (*hit_test_context_is_link)(void *) = nullptr;
    const gchar *(*hit_test_get_link_uri)(void *) = nullptr;
    void *(*context_menu_item_new_from_gaction)(GAction *, const gchar *,
                                                 GVariant *) = nullptr;
    void (*context_menu_append)(void *, void *) = nullptr;
};

struct ClientWebWindow;

struct ClientWeb {
    ClientWebWindow *owner = nullptr;
    GtkWidget *window = nullptr;
    GtkWidget *page = nullptr;
    GtkWidget *split = nullptr;
    GtkWidget *terminal = nullptr;
    GtkWidget *browser_page = nullptr;
    GtkWidget *web_view = nullptr;
    GtkWidget *address = nullptr;
    WebKitApi *webkit = nullptr;
    GSocketService *service = nullptr;
    gchar *socket_path = nullptr;
    gchar *bash_rc_path = nullptr;
    GtkWidget *tab_title = nullptr;
    GtkWidget *tab_header = nullptr;
    GtkWidget *tab_close_button = nullptr;
    GSimpleAction *open_link_action = nullptr;
    GSimpleAction *open_private_link_action = nullptr;
    std::string context_link_uri;
    std::string program_dir;
    std::string requested_uri;
    guint tab_id = 0;
    guint focus_source_id = 0;
    gdouble debug_pointer_x = 0;
    gdouble debug_pointer_y = 0;
    bool address_visible = false;
    bool private_mode = false;
    bool private_mode_persistent = false;
    bool closing = false;
    bool debug_have_pointer_position = false;
    bool debug_have_hover_target = false;
    bool debug_hover_is_link = false;
};

struct ClientWebWindow {
    GtkWidget *window = nullptr;
    GtkWidget *notebook = nullptr;
    WebKitApi *webkit = nullptr;
    std::string program_dir;
    std::vector<ClientWeb *> tabs;
    guint next_tab_id = 1;
};

static void on_load_changed(GtkWidget *view, gint event, gpointer data);
static gboolean on_load_failed(GtkWidget *, gint, const gchar *, GError *,
                               gpointer);
static void on_web_process_terminated(GtkWidget *, gint, gpointer);
static gboolean on_web_button_press(GtkWidget *, GdkEventButton *, gpointer);
static gboolean on_web_button_release(GtkWidget *, GdkEventButton *, gpointer);
static gboolean on_web_motion(GtkWidget *, GdkEventMotion *, gpointer);
static gboolean on_web_focus_change(GtkWidget *, GdkEventFocus *, gpointer);
static void on_web_mouse_target_changed(GtkWidget *, gpointer, guint, gpointer);
static void on_web_size_allocate(GtkWidget *, GtkAllocation *, gpointer);
static gboolean on_web_policy_debug(GtkWidget *, gpointer, gint, gpointer);
static void on_title_changed(GObject *object, GParamSpec *spec, gpointer data);
static gboolean on_web_context_menu(GtkWidget *, gpointer, GdkEvent *,
                                    gpointer, gpointer);
static void on_open_link_in_new_tab(GSimpleAction *, GVariant *, gpointer);
static void on_open_link_in_private_tab(GSimpleAction *, GVariant *, gpointer);
static void on_close_tab_clicked(GtkButton *, gpointer);
static void on_terminal_child_exited(VteTerminal *, gint, gpointer);
static void close_tab(ClientWeb *app);
static void cleanup_tab(ClientWeb *app);
static ClientWeb *create_tab(ClientWebWindow *owner, const gchar *uri = nullptr,
                             bool private_mode = false);

template <typename Function>
static bool load_symbol(void *library, const char *name, Function *function)
{
    *function = reinterpret_cast<Function>(dlsym(library, name));
    return *function != nullptr;
}

static bool debug_enabled()
{
    const gchar *value = g_getenv("CLIENTWEB_DEBUG");
    return value && *value && g_strcmp0(value, "0") != 0;
}

static int debug_log_fd = -1;

static void write_diagnostic(bool debug_event, const gchar *format, va_list args)
{
    if (debug_event && !debug_enabled())
        return;

    gchar *message = g_strdup_vprintf(format, args);
    std::string line = message ? message : "";
    line.push_back('\n');
    g_free(message);

    if (debug_log_fd >= 0) {
        size_t offset = 0;
        while (offset < line.size()) {
            const ssize_t count = write(debug_log_fd, line.data() + offset,
                                        line.size() - offset);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                break;
            offset += static_cast<size_t>(count);
        }
    } else if (!debug_event) {
        g_printerr("%s", line.c_str());
    }
}

static void debug_log(const gchar *format, ...)
{
    va_list args;
    va_start(args, format);
    write_diagnostic(true, format, args);
    va_end(args);
}

static void error_log(const gchar *format, ...)
{
    va_list args;
    va_start(args, format);
    write_diagnostic(false, format, args);
    va_end(args);
}

static void initialize_debug_log()
{
    if (!debug_enabled())
        return;

    gchar *directory = g_build_filename(g_get_user_state_dir(), "clientweb", nullptr);
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        g_printerr("ClientWeb: could not create debug log directory: %s\n",
                   g_strerror(errno));
        g_free(directory);
        return;
    }

    gchar *path = g_strdup_printf("%s/debug-%ld.log", directory,
                                  static_cast<long>(getpid()));
    debug_log_fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (debug_log_fd >= 0) {
        fchmod(debug_log_fd, 0600);
        debug_log("ClientWeb debug log started at %s", path);
    } else {
        g_printerr("ClientWeb: could not open debug log file: %s\n",
                   g_strerror(errno));
    }
    g_free(path);
    g_free(directory);
}

static void configure_webkit_rendering()
{
    if (g_strcmp0(g_getenv("CLIENTWEB_HARDWARE_RENDERING"), "1") == 0) {
        g_unsetenv("WEBKIT_DISABLE_DMABUF_RENDERER");
    } else {
        g_setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", TRUE);
    }

    if (g_strcmp0(g_getenv("CLIENTWEB_SOFTWARE_RENDERING"), "1") == 0) {
        g_setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", TRUE);
        g_setenv("WEBKIT_DISABLE_COMPOSITING_MODE", "1", TRUE);
    }
}

static bool load_webkit_api(WebKitApi *api)
{
    api->library = dlopen("libwebkit2gtk-4.1.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!api->library)
        return false;

    const bool required =
        load_symbol(api->library, "webkit_web_view_new", &api->new_view) &&
        load_symbol(api->library, "webkit_web_view_load_uri", &api->load_uri) &&
        load_symbol(api->library, "webkit_web_view_go_back", &api->go_back) &&
        load_symbol(api->library, "webkit_web_view_can_go_back", &api->can_go_back) &&
        load_symbol(api->library, "webkit_web_view_go_forward", &api->go_forward) &&
        load_symbol(api->library, "webkit_web_view_can_go_forward", &api->can_go_forward) &&
        load_symbol(api->library, "webkit_web_view_reload", &api->reload) &&
        load_symbol(api->library, "webkit_web_view_stop_loading", &api->stop_loading) &&
        load_symbol(api->library, "webkit_web_view_get_uri", &api->get_uri) &&
        load_symbol(api->library, "webkit_web_view_get_title", &api->get_title) &&
        load_symbol(api->library, "webkit_web_context_new_ephemeral",
                    &api->new_ephemeral_context) &&
        load_symbol(api->library, "webkit_web_view_new_with_context",
                    &api->new_view_with_context);
    load_symbol(api->library, "webkit_hit_test_result_context_is_link",
                &api->hit_test_context_is_link);
    load_symbol(api->library, "webkit_hit_test_result_get_link_uri",
                &api->hit_test_get_link_uri);
    load_symbol(api->library, "webkit_context_menu_item_new_from_gaction",
                &api->context_menu_item_new_from_gaction);
    load_symbol(api->library, "webkit_context_menu_append",
                &api->context_menu_append);
    return required;
}

static std::string trim(const gchar *text)
{
    std::string value = text ? text : "";
    auto first = std::find_if_not(value.begin(), value.end(),
                                  [](unsigned char c) { return std::isspace(c); });
    auto last = std::find_if_not(value.rbegin(), value.rend(),
                                 [](unsigned char c) { return std::isspace(c); }).base();
    if (first >= last)
        return {};
    value = std::string(first, last);
    return value;
}

static std::string normalize_url(const gchar *input)
{
    std::string value = trim(input);
    if (value.empty())
        return {};

    if (std::any_of(value.begin(), value.end(),
                    [](unsigned char c) { return std::isspace(c); })) {
        gchar *escaped = g_uri_escape_string(value.c_str(), nullptr, FALSE);
        std::string query = "https://duckduckgo.com/?q=" + std::string(escaped);
        g_free(escaped);
        return query;
    }

    std::string lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    const bool local = lower == "localhost" || lower.rfind("localhost:", 0) == 0 ||
                       lower.rfind("localhost/", 0) == 0 ||
                       lower.rfind("127.0.0.1", 0) == 0 ||
                       lower.rfind("[::1]", 0) == 0;
    if (local && lower.find(':') == std::string::npos)
        value = "http://" + value;
    else if (local && lower.find("://") == std::string::npos)
        value = "http://" + value;
    else if (value.find("://") == std::string::npos &&
             value.rfind("about:", 0) != 0)
        value = "https://" + value;

    GError *error = nullptr;
    GUri *uri = g_uri_parse(value.c_str(), G_URI_FLAGS_NONE, &error);
    if (!uri) {
        g_clear_error(&error);
        return {};
    }
    const gchar *scheme = g_uri_get_scheme(uri);
    const gchar *host = g_uri_get_host(uri);
    const bool valid_scheme = scheme &&
        (g_ascii_strcasecmp(scheme, "http") == 0 ||
         g_ascii_strcasecmp(scheme, "https") == 0 ||
         g_ascii_strcasecmp(scheme, "ftp") == 0 ||
         g_ascii_strcasecmp(scheme, "file") == 0 ||
         g_ascii_strcasecmp(scheme, "about") == 0);
    const bool valid_host = scheme &&
        (g_ascii_strcasecmp(scheme, "file") == 0 ||
         g_ascii_strcasecmp(scheme, "about") == 0 || (host && *host));
    g_uri_unref(uri);
    return valid_scheme && valid_host ? value : std::string();
}

static void show_browser(ClientWeb *app)
{
    if (!gtk_widget_get_visible(app->browser_page)) {
        gtk_widget_show(app->browser_page);
        GtkAllocation allocation;
        gtk_widget_get_allocation(app->split, &allocation);
        const gint height = allocation.height > 100 ? allocation.height : 760;
        gtk_paned_set_position(GTK_PANED(app->split), height / 3);
    }
}

static void connect_web_view_signals(ClientWeb *app)
{
    gtk_widget_set_can_focus(app->web_view, TRUE);
    gtk_widget_add_events(app->web_view,
                         GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                         GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK);
    g_signal_connect(app->web_view, "button-press-event",
                     G_CALLBACK(on_web_button_press), app);
    g_signal_connect(app->web_view, "button-release-event",
                     G_CALLBACK(on_web_button_release), app);
    g_signal_connect(app->web_view, "motion-notify-event",
                     G_CALLBACK(on_web_motion), app);
    g_signal_connect(app->web_view, "focus-in-event",
                     G_CALLBACK(on_web_focus_change), app);
    g_signal_connect(app->web_view, "focus-out-event",
                     G_CALLBACK(on_web_focus_change), app);
    g_signal_connect(app->web_view, "size-allocate",
                     G_CALLBACK(on_web_size_allocate), app);
    if (app->webkit->hit_test_context_is_link)
        g_signal_connect(app->web_view, "mouse-target-changed",
                         G_CALLBACK(on_web_mouse_target_changed), app);
    g_signal_connect(app->web_view, "load-changed",
                     G_CALLBACK(on_load_changed), app);
    g_signal_connect(app->web_view, "load-failed",
                     G_CALLBACK(on_load_failed), app);
    g_signal_connect(app->web_view, "web-process-terminated",
                     G_CALLBACK(on_web_process_terminated), app);
    g_signal_connect(app->web_view, "decide-policy",
                     G_CALLBACK(on_web_policy_debug), app);
    g_signal_connect(app->web_view, "notify::title",
                     G_CALLBACK(on_title_changed), app);
    if (app->webkit->hit_test_context_is_link &&
        app->webkit->hit_test_get_link_uri &&
        app->webkit->context_menu_item_new_from_gaction &&
        app->webkit->context_menu_append)
        g_signal_connect(app->web_view, "context-menu",
                         G_CALLBACK(on_web_context_menu), app);
}

static bool set_web_view_mode(ClientWeb *app, bool private_mode)
{
    if (app->private_mode == private_mode)
        return true;

    GtkWidget *replacement = nullptr;
    if (private_mode) {
        void *context = app->webkit->new_ephemeral_context();
        if (!context)
            return false;
        replacement = app->webkit->new_view_with_context(context);
        g_object_unref(context);
    } else {
        replacement = app->webkit->new_view();
    }
    if (!replacement)
        return false;

    if (app->web_view)
        gtk_container_remove(GTK_CONTAINER(app->browser_page), app->web_view);
    app->web_view = replacement;
    app->private_mode = private_mode;
    gtk_widget_set_hexpand(app->web_view, TRUE);
    gtk_widget_set_vexpand(app->web_view, TRUE);
    gtk_container_add(GTK_CONTAINER(app->browser_page), app->web_view);
    connect_web_view_signals(app);
    gtk_widget_show(app->web_view);
    return true;
}

static bool set_private_mode(ClientWeb *app, bool enabled, bool persistent)
{
    const bool changed = app->private_mode != enabled;
    if (!set_web_view_mode(app, enabled))
        return false;
    app->private_mode_persistent = enabled && persistent;
    if (!changed)
        return true;

    app->requested_uri.clear();
    gtk_entry_set_text(GTK_ENTRY(app->address), "");
    gtk_widget_hide(app->address);
    app->address_visible = false;
    const gchar *title = enabled ? "Private - Terminal" : "Terminal";
    gtk_label_set_text(GTK_LABEL(app->tab_title), title);
    GtkNotebook *notebook = GTK_NOTEBOOK(app->owner->notebook);
    if (gtk_notebook_get_nth_page(
            notebook, gtk_notebook_get_current_page(notebook)) == app->page)
        gtk_window_set_title(GTK_WINDOW(app->window), enabled ?
                             "Private - ClientWeb" : "ClientWeb");
    return true;
}

static void load_address(ClientWeb *app, bool private_mode = false)
{
    std::string uri = normalize_url(gtk_entry_get_text(GTK_ENTRY(app->address)));
    if (uri.empty()) {
        error_log("ClientWeb: enter a valid http, https, ftp, or local file address.");
        return;
    }
    if (!set_web_view_mode(app, private_mode)) {
        error_log("ClientWeb: could not create the requested web context.");
        return;
    }
    app->requested_uri = uri;
    gtk_entry_set_text(GTK_ENTRY(app->address), uri.c_str());
    show_browser(app);
    gtk_widget_hide(app->address);
    app->address_visible = false;
    app->webkit->load_uri(app->web_view, uri.c_str());
    gtk_widget_grab_focus(app->web_view);
}

static void on_address_activate(GtkEntry *, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    load_address(app, app->private_mode);
}

static void append_website_history(ClientWeb *app, const gchar *uri)
{
    if (app->private_mode || !uri ||
        !(g_str_has_prefix(uri, "http://") ||
          g_str_has_prefix(uri, "https://") ||
          g_str_has_prefix(uri, "ftp://")))
        return;

    std::string line(uri);
    if (line.find_first_of("\r\n\t") != std::string::npos)
        return;
    line.push_back('\n');
    gchar *directory = g_build_filename(g_get_user_data_dir(), "clientweb", nullptr);
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        g_free(directory);
        return;
    }
    gchar *path = g_build_filename(directory, "history.txt", nullptr);
    int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0) {
        size_t written = 0;
        while (written < line.size()) {
            ssize_t amount = write(fd, line.data() + written, line.size() - written);
            if (amount <= 0)
                break;
            written += static_cast<size_t>(amount);
        }
        close(fd);
        g_chmod(path, 0600);
    }
    g_free(path);
    g_free(directory);
}

static void on_load_changed(GtkWidget *view, gint event, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    if (debug_enabled())
        debug_log("ClientWeb debug: tab %u load event %d",
                  app->tab_id, event);
    const gchar *uri = app->webkit->get_uri(view);
    if (uri && *uri) {
        gtk_entry_set_text(GTK_ENTRY(app->address), uri);
        if (event == 3)
            append_website_history(app, app->requested_uri.c_str());
    }
    (void)event;
}

static gboolean on_load_failed(GtkWidget *, gint, const gchar *, GError *error,
                               gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    const gchar *domain = error ? g_quark_to_string(error->domain) : "unknown";
    error_log("ClientWeb: page load failed in tab %u (%s, code %d).",
              app->tab_id, domain ? domain : "unknown",
              error ? error->code : 0);
    return FALSE;
}

static void on_web_process_terminated(GtkWidget *, gint reason, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    error_log("ClientWeb: WebKit process stopped in tab %u (reason %d).",
              app->tab_id, reason);
}

static gboolean on_web_button_press(GtkWidget *widget, GdkEventButton *event,
                                    gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        GtkAllocation allocation;
        gtk_widget_get_allocation(widget, &allocation);
        const gchar *hover = !app->debug_have_hover_target ? "unknown" :
            app->debug_hover_is_link ? "link" : "not-link";
        debug_log("ClientWeb debug: tab %u button %u at %.0f,%.0f in %dx%d hover=%s",
                  app->tab_id, event->button, event->x, event->y,
                  allocation.width, allocation.height, hover);
    }
    return FALSE;
}

static gboolean on_web_button_release(GtkWidget *widget, GdkEventButton *event,
                                      gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        GtkAllocation allocation;
        gtk_widget_get_allocation(widget, &allocation);
        debug_log("ClientWeb debug: tab %u button %u released at %.0f,%.0f in %dx%d",
                  app->tab_id, event->button, event->x, event->y,
                  allocation.width, allocation.height);
    }
    return FALSE;
}

static gboolean on_web_motion(GtkWidget *, GdkEventMotion *event, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    app->debug_pointer_x = event->x;
    app->debug_pointer_y = event->y;
    app->debug_have_pointer_position = true;
    return FALSE;
}

static gboolean on_web_focus_change(GtkWidget *, GdkEventFocus *event,
                                    gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        debug_log("ClientWeb debug: tab %u WebView focus %s",
                  app->tab_id, event->in ? "in" : "out");
    }
    return FALSE;
}

static void on_web_mouse_target_changed(GtkWidget *, gpointer hit_test,
                                        guint modifiers, gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        const gboolean is_link = hit_test &&
            app->webkit->hit_test_context_is_link(hit_test);
        app->debug_have_hover_target = true;
        app->debug_hover_is_link = is_link;
        if (app->debug_have_pointer_position)
            debug_log("ClientWeb debug: tab %u hover target link=%d at %.0f,%.0f modifiers=0x%x",
                      app->tab_id, is_link, app->debug_pointer_x,
                      app->debug_pointer_y, modifiers);
        else
            debug_log("ClientWeb debug: tab %u hover target link=%d modifiers=0x%x",
                      app->tab_id, is_link, modifiers);
    }
}

static void on_web_size_allocate(GtkWidget *, GtkAllocation *allocation,
                                 gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        debug_log("ClientWeb debug: tab %u WebKit view size %dx%d",
                  app->tab_id, allocation->width, allocation->height);
    }
}

static gboolean on_web_policy_debug(GtkWidget *, gpointer, gint decision_type,
                                    gpointer data)
{
    if (debug_enabled()) {
        auto *app = static_cast<ClientWeb *>(data);
        debug_log("ClientWeb debug: tab %u navigation policy type %d",
                  app->tab_id, decision_type);
    }
    return FALSE;
}

static void on_title_changed(GObject *object, GParamSpec *, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    const gchar *title = app->webkit->get_title(GTK_WIDGET(object));
    std::string window_title = title && *title ? title : "ClientWeb";
    if (app->private_mode)
        window_title = "Private - " + window_title;
    gtk_label_set_text(GTK_LABEL(app->tab_title), window_title.c_str());
    GtkNotebook *notebook = GTK_NOTEBOOK(app->owner->notebook);
    if (gtk_notebook_get_nth_page(
            notebook, gtk_notebook_get_current_page(notebook)) == app->page)
        gtk_window_set_title(GTK_WINDOW(app->window), window_title.c_str());
}

static gboolean on_web_context_menu(GtkWidget *, gpointer menu, GdkEvent *,
                                    gpointer hit_test, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    const gboolean is_link = app->webkit->hit_test_context_is_link(hit_test);
    if (debug_enabled())
        debug_log("ClientWeb debug: context menu in tab %u (link=%d)",
                  app->tab_id, is_link);
    if (!is_link)
        return FALSE;
    const gchar *link_uri = app->webkit->hit_test_get_link_uri(hit_test);
    const std::string normalized = normalize_url(link_uri);
    if (normalized.empty())
        return FALSE;
    app->context_link_uri = normalized;
    void *item = app->webkit->context_menu_item_new_from_gaction(
        G_ACTION(app->open_link_action), "Open in New Tab", nullptr);
    if (item)
        app->webkit->context_menu_append(menu, item);
    void *private_item = app->webkit->context_menu_item_new_from_gaction(
        G_ACTION(app->open_private_link_action), "Open Link in Private Tab", nullptr);
    if (private_item)
        app->webkit->context_menu_append(menu, private_item);
    return FALSE;
}

static void on_open_link_in_new_tab(GSimpleAction *, GVariant *, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    if (!app->context_link_uri.empty())
        create_tab(app->owner, app->context_link_uri.c_str(), app->private_mode);
}

static void on_open_link_in_private_tab(GSimpleAction *, GVariant *, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    if (!app->context_link_uri.empty())
        create_tab(app->owner, app->context_link_uri.c_str(), true);
}

static std::string clean_socket_field(const gchar *value)
{
    std::string field = value ? value : "";
    for (char &character : field) {
        if (character == '\t' || character == '\r' || character == '\n')
            character = ' ';
    }
    return field;
}

static std::string current_bookmark_reply(ClientWeb *app)
{
    if (app->private_mode)
        return "ERR\tPrivate pages cannot be bookmarked.\n";
    if (!gtk_widget_get_visible(app->browser_page))
        return "ERR\tThere is no webpage currently being shown.\n";
    const gchar *uri = app->webkit->get_uri(app->web_view);
    if (!uri || !(g_str_has_prefix(uri, "http://") ||
                  g_str_has_prefix(uri, "https://") ||
                  g_str_has_prefix(uri, "ftp://") ||
                  g_str_has_prefix(uri, "file://")))
        return "ERR\tThere is no bookmarkable webpage open.\n";
    const gchar *title = app->webkit->get_title(app->web_view);
    return "OK\t" + clean_socket_field(title && *title ? title : uri) +
           "\t" + clean_socket_field(uri) + "\n";
}

static void send_socket_reply(GSocket *socket, const std::string &response)
{
    size_t sent = 0;
    while (sent < response.size()) {
        const gssize amount = g_socket_send(socket, response.data() + sent,
                                            response.size() - sent, nullptr, nullptr);
        if (amount <= 0)
            return;
        sent += static_cast<size_t>(amount);
    }
}

static gboolean on_socket_incoming(GSocketService *, GSocketConnection *connection,
                                   GObject *, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    GSocket *socket = g_socket_connection_get_socket(connection);
    g_socket_set_timeout(socket, 2);
    gchar buffer[8192];
    GError *error = nullptr;
    gssize count = g_socket_receive(socket, buffer, sizeof(buffer) - 1,
                                    nullptr, &error);
    if (count > 0) {
        std::string request(buffer, static_cast<size_t>(count));
        const auto newline = request.find('\n');
        if (newline != std::string::npos)
            request.resize(newline);
        if (request == "__CLIENTWEB_PRIVATE_MODE_ON__") {
            send_socket_reply(socket, set_private_mode(app, true, true) ?
                              "OK\n" : "ERR\tCould not enter private mode.\n");
        } else if (request == "__CLIENTWEB_PRIVATE_MODE_OFF__") {
            send_socket_reply(socket, set_private_mode(app, false, false) ?
                              "OK\n" : "ERR\tCould not leave private mode.\n");
        } else if (request == "__CLIENTWEB_CLOSE__") {
            gtk_widget_hide(app->address);
            app->address_visible = false;
            if (app->private_mode && !app->private_mode_persistent)
                set_private_mode(app, false, false);
            gtk_widget_hide(app->browser_page);
            const gchar *tab_title = app->private_mode_persistent ?
                                     "Private - Terminal" : "Terminal";
            gtk_label_set_text(GTK_LABEL(app->tab_title), tab_title);
            GtkNotebook *notebook = GTK_NOTEBOOK(app->owner->notebook);
            if (gtk_notebook_get_nth_page(
                    notebook, gtk_notebook_get_current_page(notebook)) == app->page)
                gtk_window_set_title(GTK_WINDOW(app->window),
                                     app->private_mode_persistent ?
                                     "Private - ClientWeb" : "ClientWeb");
            gtk_widget_grab_focus(app->terminal);
        } else if (request == "__CLIENTWEB_BACK__") {
            if (app->webkit->can_go_back(app->web_view))
                app->webkit->go_back(app->web_view);
        } else if (request == "__CLIENTWEB_FORWARD__") {
            if (app->webkit->can_go_forward(app->web_view))
                app->webkit->go_forward(app->web_view);
        } else if (request == "__CLIENTWEB_BOOKMARK_ADD__") {
            send_socket_reply(socket, current_bookmark_reply(app));
        } else if (request.empty()) {
            show_browser(app);
            gtk_widget_show(app->address);
            app->address_visible = true;
            gtk_widget_grab_focus(app->address);
        } else if (request.rfind("__CLIENTWEB_PRIVATE__\t", 0) == 0) {
            const std::string target =
                request.substr(std::string("__CLIENTWEB_PRIVATE__\t").size());
            gtk_entry_set_text(GTK_ENTRY(app->address), target.c_str());
            load_address(app, true);
            gtk_widget_grab_focus(app->terminal);
        } else {
            gtk_entry_set_text(GTK_ENTRY(app->address), request.c_str());
            load_address(app, app->private_mode_persistent);
            gtk_widget_grab_focus(app->terminal);
        }
    }
    if (error)
        g_error_free(error);
    return TRUE;
}

static bool start_control_socket(ClientWeb *app)
{
    const gchar *runtime = g_get_user_runtime_dir();
    if (!runtime || !*runtime)
        return false;
    app->socket_path = g_strdup_printf("%s/clientweb-%u-%u.sock", runtime,
                                       static_cast<unsigned>(getpid()),
                                       app->tab_id);
    app->service = g_socket_service_new();
    GSocketAddress *address = g_unix_socket_address_new(app->socket_path);
    GError *error = nullptr;
    const gboolean added = g_socket_listener_add_address(
        G_SOCKET_LISTENER(app->service), address, G_SOCKET_TYPE_STREAM,
        G_SOCKET_PROTOCOL_DEFAULT, nullptr, nullptr, &error);
    g_object_unref(address);
    if (!added) {
        error_log("ClientWeb: could not create its local control socket: %s",
                  error ? error->message : "unknown error");
        g_clear_error(&error);
        return false;
    }
    if (g_chmod(app->socket_path, 0600) != 0) {
        error_log("ClientWeb: could not secure its local control socket.");
        g_socket_listener_close(G_SOCKET_LISTENER(app->service));
        return false;
    }
    g_signal_connect(app->service, "incoming",
                     G_CALLBACK(on_socket_incoming), app);
    g_socket_service_start(app->service);
    return true;
}

static std::string executable_directory()
{
    gchar *path = g_file_read_link("/proc/self/exe", nullptr);
    if (!path)
        return ".";
    gchar *directory = g_path_get_dirname(path);
    std::string result(directory);
    g_free(directory);
    g_free(path);
    return result;
}

static gboolean focus_terminal(gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    app->focus_source_id = 0;
    gtk_widget_grab_focus(app->terminal);
    return G_SOURCE_REMOVE;
}

static void on_terminal_child_exited(VteTerminal *, gint, gpointer data)
{
    auto *app = static_cast<ClientWeb *>(data);
    if (!app->closing)
        close_tab(app);
}

static void on_close_tab_clicked(GtkButton *, gpointer data)
{
    close_tab(static_cast<ClientWeb *>(data));
}

static void close_tab(ClientWeb *app)
{
    if (!app || app->closing)
        return;

    app->closing = true;
    ClientWebWindow *owner = app->owner;
    if (owner->tabs.size() <= 1) {
        gtk_widget_destroy(owner->window);
        return;
    }

    const gint page_number =
        gtk_notebook_page_num(GTK_NOTEBOOK(owner->notebook), app->page);
    auto tab = std::find(owner->tabs.begin(), owner->tabs.end(), app);
    if (tab != owner->tabs.end())
        owner->tabs.erase(tab);
    cleanup_tab(app);
    if (page_number >= 0)
        gtk_notebook_remove_page(GTK_NOTEBOOK(owner->notebook), page_number);
    delete app;
}

static void cleanup_tab(ClientWeb *app)
{
    app->closing = true;
    if (app->focus_source_id) {
        g_source_remove(app->focus_source_id);
        app->focus_source_id = 0;
    }
    if (app->terminal)
        g_signal_handlers_disconnect_by_data(app->terminal, app);
    if (app->tab_close_button)
        g_signal_handlers_disconnect_by_data(app->tab_close_button, app);
    if (app->web_view) {
        g_signal_handlers_disconnect_by_data(app->web_view, app);
        app->webkit->stop_loading(app->web_view);
    }
    if (app->service) {
        g_socket_service_stop(app->service);
        g_socket_listener_close(G_SOCKET_LISTENER(app->service));
        g_object_unref(app->service);
        app->service = nullptr;
    }
    if (app->socket_path) {
        g_unlink(app->socket_path);
        g_free(app->socket_path);
        app->socket_path = nullptr;
    }
    if (app->bash_rc_path) {
        g_unlink(app->bash_rc_path);
        g_free(app->bash_rc_path);
        app->bash_rc_path = nullptr;
    }
    if (app->open_link_action) {
        g_signal_handlers_disconnect_by_data(app->open_link_action, app);
        g_object_unref(app->open_link_action);
        app->open_link_action = nullptr;
    }
    if (app->open_private_link_action) {
        g_signal_handlers_disconnect_by_data(app->open_private_link_action, app);
        g_object_unref(app->open_private_link_action);
        app->open_private_link_action = nullptr;
    }
}

static void on_window_destroy(GtkWidget *, gpointer data)
{
    auto *owner = static_cast<ClientWebWindow *>(data);
    for (ClientWeb *tab : owner->tabs) {
        cleanup_tab(tab);
        delete tab;
    }
    owner->tabs.clear();
    gtk_main_quit();
}

static gboolean on_window_key_press(GtkWidget *, GdkEventKey *event, gpointer data)
{
    auto *owner = static_cast<ClientWebWindow *>(data);
    const gint page_number =
        gtk_notebook_get_current_page(GTK_NOTEBOOK(owner->notebook));
    if (page_number < 0)
        return FALSE;
    GtkWidget *page =
        gtk_notebook_get_nth_page(GTK_NOTEBOOK(owner->notebook), page_number);
    ClientWeb *app = nullptr;
    for (ClientWeb *candidate : owner->tabs) {
        if (candidate->page == page) {
            app = candidate;
            break;
        }
    }
    if (!app)
        return FALSE;
    if ((event->state & GDK_CONTROL_MASK) && (event->state & GDK_SHIFT_MASK) &&
        (event->keyval == GDK_KEY_t || event->keyval == GDK_KEY_T)) {
        gtk_widget_hide(app->address);
        app->address_visible = false;
        if (app->private_mode && !app->private_mode_persistent)
            set_private_mode(app, false, false);
        gtk_widget_hide(app->browser_page);
        const gchar *tab_title = app->private_mode_persistent ?
                                 "Private - Terminal" : "Terminal";
        gtk_label_set_text(GTK_LABEL(app->tab_title), tab_title);
        gtk_window_set_title(GTK_WINDOW(app->window),
                             app->private_mode_persistent ?
                             "Private - ClientWeb" : "ClientWeb");
        gtk_widget_grab_focus(app->terminal);
        return TRUE;
    }
    if ((event->state & GDK_CONTROL_MASK) &&
        (event->keyval == GDK_KEY_l || event->keyval == GDK_KEY_L)) {
        const bool in_browser = gtk_widget_get_visible(app->browser_page);
        if (in_browser || (event->state & GDK_SHIFT_MASK)) {
            show_browser(app);
            gtk_widget_show(app->address);
            app->address_visible = true;
            gtk_widget_grab_focus(app->address);
            gtk_editable_select_region(GTK_EDITABLE(app->address), 0, -1);
            return TRUE;
        }
    }
    if (event->keyval == GDK_KEY_Escape && app->address_visible) {
        gtk_widget_hide(app->address);
        app->address_visible = false;
        gtk_widget_grab_focus(app->web_view);
        return TRUE;
    }
    const bool browser_visible = gtk_widget_get_visible(app->browser_page);
    if (browser_visible && (event->state & GDK_MOD1_MASK) &&
        event->keyval == GDK_KEY_Left) {
        if (app->webkit->can_go_back(app->web_view))
            app->webkit->go_back(app->web_view);
        return TRUE;
    }
    if (browser_visible && (event->state & GDK_MOD1_MASK) &&
        event->keyval == GDK_KEY_Right) {
        if (app->webkit->can_go_forward(app->web_view))
            app->webkit->go_forward(app->web_view);
        return TRUE;
    }
    if (browser_visible && event->keyval == GDK_KEY_F5) {
        app->webkit->reload(app->web_view);
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *make_browser_page(ClientWeb *app)
{
    GtkWidget *page = gtk_overlay_new();
    if (!app->open_link_action) {
        app->open_link_action = g_simple_action_new("open-link-in-new-tab", nullptr);
        g_signal_connect(app->open_link_action, "activate",
                         G_CALLBACK(on_open_link_in_new_tab), app);
    }
    if (!app->open_private_link_action) {
        app->open_private_link_action =
            g_simple_action_new("open-link-in-private-tab", nullptr);
        g_signal_connect(app->open_private_link_action, "activate",
                         G_CALLBACK(on_open_link_in_private_tab), app);
    }
    app->web_view = app->webkit->new_view();
    gtk_widget_set_hexpand(app->web_view, TRUE);
    gtk_widget_set_vexpand(app->web_view, TRUE);
    gtk_container_add(GTK_CONTAINER(page), app->web_view);
    app->address = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->address),
                                   "Enter a URL or search the web");
    gtk_entry_set_activates_default(GTK_ENTRY(app->address), TRUE);
    gtk_widget_set_halign(app->address, GTK_ALIGN_FILL);
    gtk_widget_set_valign(app->address, GTK_ALIGN_START);
    gtk_widget_set_margin_start(app->address, 14);
    gtk_widget_set_margin_end(app->address, 14);
    gtk_widget_set_margin_top(app->address, 12);
    gtk_overlay_add_overlay(GTK_OVERLAY(page), app->address);
    g_signal_connect(app->address, "activate", G_CALLBACK(on_address_activate), app);
    gtk_widget_show_all(page);
    gtk_widget_hide(app->address);
    gtk_widget_set_no_show_all(app->address, TRUE);
    gtk_widget_hide(page);
    gtk_widget_set_no_show_all(page, TRUE);
    app->browser_page = page;
    connect_web_view_signals(app);
    return page;
}

static void prepare_bash_rc(ClientWeb *app, const gchar *shell)
{
    gchar *basename = g_path_get_basename(shell);
    const bool is_bash = g_strcmp0(basename, "bash") == 0;
    g_free(basename);
    const gchar *runtime = g_get_user_runtime_dir();
    if (!is_bash || !runtime || !*runtime)
        return;

    app->bash_rc_path = g_strdup_printf("%s/clientweb-bashrc-%u-%u", runtime,
                                        static_cast<unsigned>(getpid()),
                                        app->tab_id);
    static const gchar rc_contents[] =
        "if [ -r \"$HOME/.bashrc\" ]; then . \"$HOME/.bashrc\"; fi\n"
        "if [[ ${CLIENTWEB_PRIVATE_MODE:-0} == 1 ]]; then set +o history; fi\n"
        "url() {\n"
        "  if [[ $# -eq 0 ]]; then printf 'Usage: url [private] <address>\\n' >&2; return 2; fi\n"
        "  if [[ -o history ]]; then builtin history -d \"$HISTCMD\"; fi\n"
        "  if [[ \"${1-}\" == private ]]; then\n"
        "    shift\n"
        "    if [[ $# -eq 0 ]]; then printf 'Usage: url private <address>\\n' >&2; return 2; fi\n"
        "    command clientweb --private \"$*\"\n"
        "  else\n"
        "    command clientweb \"$*\"\n"
        "  fi\n"
        "}\n"
        "help() { command clientweb help; }\n"
        "add() {\n"
        "  if [[ $# -eq 1 && \"$1\" == bookmark ]]; then command clientweb --bookmark-add\n"
        "  else printf 'Usage: add bookmark\\n' >&2; return 2; fi\n"
        "}\n"
        "bookmarks() { command clientweb bookmarks \"$@\"; }\n"
        "history() {\n"
        "  if [[ $# -eq 0 ]]; then command clientweb --history-list; return $?; fi\n"
        "  if [[ $# -eq 1 && \"$1\" =~ ^[0-9]+$ ]]; then\n"
        "    local website entry n candidate normalized website_key dump i\n"
        "    local -a matches=()\n"
        "    website=$(command clientweb --history-get \"$1\") || return $?\n"
        "    command clientweb --history-delete \"$1\" || return $?\n"
        "    dump=$(mktemp \"${XDG_RUNTIME_DIR:-/tmp}/clientweb-history.XXXXXX\") || return 1\n"
        "    HISTTIMEFORMAT= builtin history > \"$dump\"\n"
        "    while IFS= read -r line; do\n"
        "      read -r n entry <<< \"$line\"\n"
        "      case \"$entry\" in\n"
        "        \"url private \"*) candidate=${entry#url private } ;;\n"
        "        \"url \"*) candidate=${entry#url } ;;\n"
        "        \"clientweb --private \"*) candidate=${entry#clientweb --private } ;;\n"
        "        \"clientweb \"*) candidate=${entry#clientweb } ;;\n"
        "        *) continue ;;\n"
        "      esac\n"
        "      candidate=${candidate#\\\"}; candidate=${candidate%\\\"}\n"
        "      candidate=${candidate#\\'}; candidate=${candidate%\\'}\n"
        "      normalized=$(command clientweb --normalize-target \"$candidate\" 2>/dev/null) || continue\n"
        "      [[ \"$normalized\" == */ ]] && normalized=${normalized%/}\n"
        "      website_key=$website\n"
        "      [[ \"$website_key\" == */ ]] && website_key=${website_key%/}\n"
        "      if [[ \"$normalized\" == \"$website_key\" ]]; then matches+=(\"$n\"); fi\n"
        "    done < \"$dump\"\n"
        "    rm -f \"$dump\"\n"
        "    for ((i=${#matches[@]}-1; i>=0; i--)); do builtin history -d \"${matches[i]}\"; done\n"
        "    builtin history -w\n"
        "    return 0\n"
        "  fi\n"
        "  builtin history \"$@\"\n"
        "}\n"
        "clear() {\n"
        "  if [[ $# -eq 1 && \"$1\" == history ]]; then\n"
        "    builtin history -c\n"
        "    builtin history -w\n"
        "    command clientweb --history-clear\n"
        "    printf 'Website and Bash command history cleared.\\n'\n"
        "  else command clear \"$@\"; fi\n"
        "}\n"
        "back() { command clientweb --back; }\n"
        "forward() { command clientweb --forward; }\n"
        "private() {\n"
        "  if [[ $# -eq 0 ]]; then\n"
        "    if [[ -o history ]]; then builtin history -d \"$HISTCMD\"; fi\n"
        "    CLIENTWEB_PRIVATE_MODE=1; export CLIENTWEB_PRIVATE_MODE\n"
        "    set +o history\n"
        "    command clientweb --private-mode-on || return $?\n"
        "    printf 'Private mode is on for this pane.\\n'\n"
        "  elif [[ $# -eq 1 && \"$1\" == off ]]; then\n"
        "    command clientweb --private-mode-off || return $?\n"
        "    CLIENTWEB_PRIVATE_MODE=0; export CLIENTWEB_PRIVATE_MODE\n"
        "    set -o history\n"
        "    printf 'Private mode is off for this pane.\\n'\n"
        "  else printf 'Usage: private | private off\\n' >&2; return 2; fi\n"
        "}\n"
        "close() { command clientweb --close; }\n";
    GError *error = nullptr;
    if (!g_file_set_contents(app->bash_rc_path, rc_contents, -1, &error) ||
        g_chmod(app->bash_rc_path, 0600) != 0) {
        error_log("ClientWeb: could not prepare shell URL helpers: %s",
                  error ? error->message : "permission error");
        g_clear_error(&error);
        g_unlink(app->bash_rc_path);
        g_clear_pointer(&app->bash_rc_path, g_free);
    }
}

static GtkWidget *make_terminal_page(ClientWeb *app)
{
    app->terminal = vte_terminal_new();
    vte_terminal_set_scrollback_lines(VTE_TERMINAL(app->terminal), 10000);
    vte_terminal_set_cursor_blink_mode(VTE_TERMINAL(app->terminal),
                                      VTE_CURSOR_BLINK_ON);
    g_signal_connect(app->terminal, "child-exited",
                     G_CALLBACK(on_terminal_child_exited), app);
    const gchar *shell = g_getenv("SHELL");
    if (!shell || !*shell)
        shell = "/bin/bash";
    gchar *argv[] = {const_cast<gchar *>(shell),
                     const_cast<gchar *>("--rcfile"),
                     app->bash_rc_path,
                     const_cast<gchar *>("-i"), nullptr};
    if (!app->bash_rc_path) {
        argv[1] = nullptr;
    }
    const gchar *old_path = g_getenv("PATH");
    std::string path = app->program_dir + ":" + (old_path ? old_path : "");
    gchar **envv = g_get_environ();
    envv = g_environ_setenv(envv, "CLIENTWEB_SOCKET",
                            app->socket_path ? app->socket_path : "", TRUE);
    envv = g_environ_setenv(envv, "CLIENTWEB_PRIVATE_MODE",
                            app->private_mode ? "1" : "0", TRUE);
    envv = g_environ_setenv(envv, "PATH", path.c_str(), TRUE);
    vte_terminal_spawn_async(
        VTE_TERMINAL(app->terminal), VTE_PTY_DEFAULT, g_get_home_dir(),
        argv, envv, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, -1,
        nullptr, nullptr, nullptr);
    g_strfreev(envv);
    gtk_widget_show(app->terminal);
    return app->terminal;
}

static ClientWeb *find_tab(ClientWebWindow *owner, GtkWidget *page)
{
    for (ClientWeb *tab : owner->tabs) {
        if (tab->page == page)
            return tab;
    }
    return nullptr;
}

static void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page,
                                    guint, gpointer data)
{
    auto *owner = static_cast<ClientWebWindow *>(data);
    ClientWeb *tab = find_tab(owner, page);
    if (!tab)
        return;
    const gchar *title = gtk_label_get_text(GTK_LABEL(tab->tab_title));
    gtk_window_set_title(GTK_WINDOW(owner->window),
                         title && *title ? title : "ClientWeb");
    (void)notebook;
}

static ClientWeb *create_tab(ClientWebWindow *owner, const gchar *uri,
                             bool private_mode)
{
    auto *tab = new ClientWeb;
    tab->owner = owner;
    tab->window = owner->window;
    tab->webkit = owner->webkit;
    tab->program_dir = owner->program_dir;
    tab->tab_id = owner->next_tab_id++;
    tab->split = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    tab->page = tab->split;
    tab->tab_title = gtk_label_new("Terminal");
    gtk_label_set_ellipsize(GTK_LABEL(tab->tab_title), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(tab->tab_title), 26);
    tab->tab_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    tab->tab_close_button = gtk_button_new_from_icon_name(
        "window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(tab->tab_close_button), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(tab->tab_close_button, FALSE);
    gtk_widget_set_tooltip_text(tab->tab_close_button, "Close tab");
    gtk_widget_set_size_request(tab->tab_close_button, 20, 20);
    gtk_box_pack_start(GTK_BOX(tab->tab_header), tab->tab_title, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(tab->tab_header), tab->tab_close_button,
                     FALSE, FALSE, 0);
    g_signal_connect(tab->tab_close_button, "clicked",
                     G_CALLBACK(on_close_tab_clicked), tab);

    if (!start_control_socket(tab))
        error_log("ClientWeb: shell-to-browser commands unavailable in tab %u.",
                  tab->tab_id);
    const gchar *shell = g_getenv("SHELL");
    prepare_bash_rc(tab, shell && *shell ? shell : "/bin/bash");
    GtkWidget *browser = make_browser_page(tab);
    bool private_ready = true;
    if (private_mode && !set_private_mode(tab, true, true)) {
        error_log("ClientWeb: could not create the private tab context.");
        private_ready = false;
    }
    GtkWidget *terminal = make_terminal_page(tab);
    gtk_paned_pack1(GTK_PANED(tab->split), terminal, TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(tab->split), browser, TRUE, FALSE);

    owner->tabs.push_back(tab);
    gtk_notebook_append_page(GTK_NOTEBOOK(owner->notebook), tab->page,
                             tab->tab_header);
    gtk_widget_show_all(tab->tab_header);
    gtk_notebook_set_current_page(
        GTK_NOTEBOOK(owner->notebook),
        gtk_notebook_page_num(GTK_NOTEBOOK(owner->notebook), tab->page));
    gtk_widget_show_all(tab->page);
    if (uri && private_ready) {
        gtk_entry_set_text(GTK_ENTRY(tab->address), uri);
        load_address(tab, private_mode);
        tab->focus_source_id = g_idle_add(focus_terminal, tab);
    } else if (uri) {
        vte_terminal_feed(VTE_TERMINAL(tab->terminal),
                          "ClientWeb: private context unavailable; link was not opened.\r\n",
                          -1);
        gtk_widget_grab_focus(tab->terminal);
    } else {
        gtk_widget_grab_focus(tab->terminal);
    }
    return tab;
}

int main(int argc, char **argv)
{
    configure_webkit_rendering();
    gtk_init(&argc, &argv);
    initialize_debug_log();
    if (debug_enabled())
        debug_log("ClientWeb: DMABUF renderer %s; full software compositing %s",
                  g_strcmp0(g_getenv("CLIENTWEB_HARDWARE_RENDERING"), "1") == 0 ?
                  "enabled by environment" : "disabled for compatibility",
                  g_strcmp0(g_getenv("CLIENTWEB_SOFTWARE_RENDERING"), "1") == 0 ?
                  "enabled" : "disabled");

    WebKitApi webkit;
    if (!load_webkit_api(&webkit)) {
        error_log("ClientWeb needs the WebKitGTK 4.1 runtime (libwebkit2gtk-4.1-0).");
        if (webkit.library)
            dlclose(webkit.library);
        return 1;
    }

    auto *app = new ClientWebWindow;
    app->webkit = &webkit;
    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    app->notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(app->notebook), TRUE);
    gtk_container_add(GTK_CONTAINER(app->window), app->notebook);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1120, 760);
    gtk_window_set_title(GTK_WINDOW(app->window), "ClientWeb");
    app->program_dir = executable_directory();
    g_signal_connect(app->notebook, "switch-page",
                     G_CALLBACK(on_notebook_switch_page), app);
    g_signal_connect(app->window, "key-press-event",
                     G_CALLBACK(on_window_key_press), app);
    g_signal_connect(app->window, "destroy", G_CALLBACK(on_window_destroy), app);
    const gchar *initial_url = nullptr;
    bool private_mode = false;
    if (argc > 1) {
        initial_url = argv[1];
        if (g_strcmp0(argv[1], "--private") == 0 && argc > 2) {
            private_mode = true;
            initial_url = argv[2];
        }
    }
    ClientWeb *first_tab = create_tab(app, initial_url, private_mode);
    gtk_widget_show_all(app->window);
    gtk_window_present(GTK_WINDOW(app->window));
    if (!first_tab->focus_source_id)
        first_tab->focus_source_id = g_idle_add(focus_terminal, first_tab);

    gtk_main();
    delete app;
    if (debug_log_fd >= 0)
        close(debug_log_fd);
    dlclose(webkit.library);
    return 0;
}
