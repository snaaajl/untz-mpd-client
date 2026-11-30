#include "backend.hpp"
#include "config.hpp"
#include "shader.hpp"

#include <gtk-layer-shell.h>
#include <gtk/gtk.h>
#include <gdk/gdkx.h>
#include <glib-unix.h>

#include <algorithm>
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace untz {
namespace {
GdkMonitor* monitorByName(const std::string& name, bool list = false) {
    auto* display = gdk_display_get_default();
    auto* primary = gdk_display_get_primary_monitor(display);
    for (int i = 0; i < gdk_display_get_n_monitors(display); ++i) {
        auto* monitor = gdk_display_get_monitor(display, i);
        const char* model = gdk_monitor_get_model(monitor);
        const char* maker = gdk_monitor_get_manufacturer(monitor);
        const std::string label = model ? model : "";
        if (list) {
            GdkRectangle bounds{};
            gdk_monitor_get_geometry(monitor, &bounds);
            std::cout << i << "  " << (maker ? std::string(maker) + " " : "") << label
                      << "  " << bounds.width << "x" << bounds.height
                      << (monitor == primary ? "  (primary)" : "") << '\n';
        } else if (name == std::to_string(i) || (!label.empty() &&
                   (name == label || (maker && name == std::string(maker) + " " + label)))) {
            return monitor;
        }
    }
    if (!list && name != "primary") std::cerr << "Untz: monitor not found; using primary: " << name << '\n';
    return primary ? primary : gdk_display_get_monitor(display, 0);
}

void style() {
    auto* css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, R"(
        #untz-window, #untz-backdrop { background: transparent; }
        #untz-panel {
            background: transparent; color: #eff6f2;
            padding: 9px;
        }
        #untz-panel label { text-shadow: 0 1px 3px #000; }
        #untz-brand { color: #82f4ba; font-weight: 800; letter-spacing: 2px; }
        #untz-state { color: #a3b8b4; font-size: 10px; font-weight: 600; }
        #untz-track { color: #f1f7f3; font-weight: 700; }
        #untz-shader { color: #b7ccc5; font-size: 11px; }
        #untz-panel button {
            background: #1c2930; background-image: none; color: #eef7f0;
            border: 1px solid #3c4c52; border-radius: 6px;
            box-shadow: none; text-shadow: none; padding: 3px 8px;
        }
        #untz-panel button:hover { background: #304448; }
        #untz-panel button:checked { background: #14392e; color: #97ffbf; border-color: #4b936a; }
        #untz-panel button:disabled { color: #879692; }
    )", -1, nullptr);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    const auto path = fs::path(g_get_user_config_dir()) / "untz/style.css";
    if (!g_file_test(path.c_str(), G_FILE_TEST_EXISTS)) return;

    auto* custom = gtk_css_provider_new();
    GError* error = nullptr;
    if (gtk_css_provider_load_from_path(custom, path.c_str(), &error)) {
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(custom),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    } else {
        std::cerr << "Untz: ignoring " << path << ": "
                  << (error ? error->message : "could not load stylesheet") << '\n';
    }
    g_clear_error(&error);
    g_object_unref(custom);
}

GtkWidget* makeLabel(const char* text, const char* name, float align) {
    auto* label = gtk_label_new(text);
    gtk_widget_set_name(label, name);
    gtk_label_set_xalign(GTK_LABEL(label), align);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    return label;
}

struct App {
    Config config;
    std::vector<Entry> entries;
    Mpd mpd;
    Audio audio;
    GtkWidget* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    GtkWidget* cubeArea = gtk_gl_area_new();
    GtkWidget* backdrop = nullptr;
    GtkWidget *state = nullptr, *track = nullptr, *play = nullptr, *pause = nullptr;
    GtkWidget *toggle = nullptr, *controls = nullptr, *shaderName = nullptr;
    ShaderView cube{cubeArea};
    std::unique_ptr<ShaderView> background;
    std::size_t index = 0;
    double clock = 0;
    float bass = 0;
    gint64 previousFrame = g_get_monotonic_time();
    guint renderTimer = 0, statusTimer = 0, sigInt = 0, sigTerm = 0;
    bool layer = gtk_layer_is_supported();
    bool x11 = false;
    GdkMonitor* monitor = nullptr;

    App(Config c, std::vector<Entry> e, Entry retro)
        : config(std::move(c)), entries(std::move(e)),
          mpd(config.host, config.port), audio(config.audioSource) {
        x11 = GDK_IS_X11_DISPLAY(gdk_display_get_default());
        style();
        monitor = monitorByName(config.monitor);
        gtk_window_set_title(GTK_WINDOW(window), "Untz");
        gtk_widget_set_name(window, "untz-window");
        gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
        gtk_window_set_decorated(GTK_WINDOW(window), !layer);
        makeTransparent(window);
        if (layer) {
            setupDock();
        } else {
            std::cerr << "Untz: layer-shell unavailable; "
                         "use a native Wayland session for reliable desktop placement.\n";
            gtk_window_set_keep_above(GTK_WINDOW(window), config.above);
            gtk_window_set_keep_below(GTK_WINDOW(window), !config.above);
        }
        g_signal_connect(window, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer) -> gboolean {
            gtk_main_quit();
            return TRUE;
        }), nullptr);
        buildPanel();
        cube.select(std::move(retro));
        gtk_widget_show_all(window);
        if (!layer && monitor) placeFallback();
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle), config.background && !entries.empty());
        renderTimer = g_timeout_add(1000 / config.fps, +[](gpointer p) -> gboolean {
            static_cast<App*>(p)->animate();
            return G_SOURCE_CONTINUE;
        }, this);
        statusTimer = g_timeout_add(180, +[](gpointer p) -> gboolean {
            static_cast<App*>(p)->status();
            return G_SOURCE_CONTINUE;
        }, this);
        auto quit = +[](gpointer) -> gboolean { gtk_main_quit(); return G_SOURCE_CONTINUE; };
        sigInt = g_unix_signal_add(SIGINT, quit, nullptr);
        sigTerm = g_unix_signal_add(SIGTERM, quit, nullptr);
        status();
    }

    ~App() {
        for (guint source : {renderTimer, statusTimer, sigInt, sigTerm})
            if (source) g_source_remove(source);
        closeBackground();
        gtk_widget_destroy(window);
    }

    static void makeTransparent(GtkWidget* widget) {
        if (auto* rgba = gdk_screen_get_rgba_visual(gtk_widget_get_screen(widget)))
            gtk_widget_set_visual(widget, rgba);
        gtk_widget_set_app_paintable(widget, TRUE);
    }

    void setupDock() {
        auto* dock = GTK_WINDOW(window);
        gtk_layer_init_for_window(dock);
        gtk_layer_set_namespace(dock, "untz-overlay");
        gtk_layer_set_layer(dock, config.above ? GTK_LAYER_SHELL_LAYER_OVERLAY : GTK_LAYER_SHELL_LAYER_BOTTOM);
        gtk_layer_set_monitor(dock, monitor);
        const auto x = config.corner.find("left") != std::string::npos ?
            GTK_LAYER_SHELL_EDGE_LEFT : GTK_LAYER_SHELL_EDGE_RIGHT;
        const auto y = config.corner.find("top") == 0 ?
            GTK_LAYER_SHELL_EDGE_TOP : GTK_LAYER_SHELL_EDGE_BOTTOM;
        for (const auto edge : {x, y}) {
            gtk_layer_set_anchor(dock, edge, TRUE);
            gtk_layer_set_margin(dock, edge, config.margin);
        }
    }

    void createBackground() {
        // Give each enable a fresh Wayland surface and GL context, not a remapped layer role.
        backdrop = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_widget_set_name(backdrop, "untz-backdrop");
        auto* wallpaper = GTK_WINDOW(backdrop);
        makeTransparent(backdrop);
        gtk_window_set_title(wallpaper, "Untz shader background");
        gtk_window_set_decorated(wallpaper, FALSE);
        gtk_window_set_accept_focus(wallpaper, !layer && !x11);
        if (layer) {
            gtk_layer_init_for_window(wallpaper);
            gtk_layer_set_namespace(wallpaper, "untz-background");
            // KWin puts the background layer at the same level as Plasma's desktop.
            // Use the bottom layer so activating the desktop cannot cover the shader.
            gtk_layer_set_layer(wallpaper, GTK_LAYER_SHELL_LAYER_BOTTOM);
            gtk_layer_set_monitor(wallpaper, monitorByName(config.monitor));
            gtk_layer_set_keyboard_mode(wallpaper, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
            gtk_layer_set_exclusive_zone(wallpaper, -1);
            for (auto edge : {GTK_LAYER_SHELL_EDGE_LEFT, GTK_LAYER_SHELL_EDGE_RIGHT,
                              GTK_LAYER_SHELL_EDGE_TOP, GTK_LAYER_SHELL_EDGE_BOTTOM})
                gtk_layer_set_anchor(wallpaper, edge, TRUE);
        } else if (x11) {
            gtk_window_set_type_hint(wallpaper, GDK_WINDOW_TYPE_HINT_DESKTOP);
            gtk_window_set_keep_below(wallpaper, TRUE);
            GdkRectangle area{};
            if (auto* output = monitorByName(config.monitor))
                gdk_monitor_get_geometry(output, &area);
            gtk_window_set_default_size(wallpaper, area.width, area.height);
            gtk_window_move(wallpaper, area.x, area.y);
        } else {
            gtk_window_fullscreen(wallpaper);
        }
        if (layer || x11) {
            // GTK can reset a shape during mapping. Apply it before the window's
            // first painted buffer is committed, and again if it redraws.
            g_signal_connect_after(backdrop, "draw", G_CALLBACK(+[](GtkWidget* w, cairo_t*, gpointer) -> gboolean {
                auto* empty = cairo_region_create();
                gdk_window_input_shape_combine_region(gtk_widget_get_window(w), empty, 0, 0);
                cairo_region_destroy(empty);
                return FALSE;
            }), nullptr);
        }
        auto* area = gtk_gl_area_new();
        gtk_container_add(GTK_CONTAINER(backdrop), area);
        background = std::make_unique<ShaderView>(area, config.backgroundOpacity);
        g_signal_connect(backdrop, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer p) -> gboolean {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(static_cast<App*>(p)->toggle), FALSE);
            return TRUE;
        }), this);
        g_signal_connect(backdrop, "key-press-event", G_CALLBACK(+[](GtkWidget*, GdkEventKey* event, gpointer p) -> gboolean {
            if (event->keyval != GDK_KEY_Escape) return FALSE;
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(static_cast<App*>(p)->toggle), FALSE);
            return TRUE;
        }), this);
    }

    void closeBackground() {
        if (auto* old = std::exchange(backdrop, nullptr)) gtk_widget_destroy(old);
        background.reset();
    }

    void placeFallback() {
        GdkRectangle area{};
        gdk_monitor_get_workarea(monitor, &area);
        int w = 0, h = 0;
        gtk_window_get_size(GTK_WINDOW(window), &w, &h);
        const bool right = config.corner.find("right") != std::string::npos;
        const bool bottom = config.corner.find("bottom") == 0;
        gtk_window_move(GTK_WINDOW(window), area.x + (right ? area.width - w - config.margin : config.margin),
                        area.y + (bottom ? area.height - h - config.margin : config.margin));
    }

    void buildPanel() {
        auto* panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        gtk_widget_set_name(panel, "untz-panel");
        gtk_widget_set_size_request(panel, 314, -1);
        gtk_container_add(GTK_CONTAINER(window), panel);
        auto* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        auto* brand = makeLabel("UNTZ", "untz-brand", 0);
        gtk_label_set_ellipsize(GTK_LABEL(brand), PANGO_ELLIPSIZE_NONE);
        gtk_box_pack_start(GTK_BOX(top), brand, FALSE, FALSE, 0);
        state = makeLabel("CONNECTING", "untz-state", 1);
        gtk_box_pack_end(GTK_BOX(top), state, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(panel), top, FALSE, FALSE, 0);
        gtk_widget_set_size_request(cubeArea, -1, 256);
        gtk_box_pack_start(GTK_BOX(panel), cubeArea, FALSE, FALSE, 0);
        track = makeLabel("Connecting to MPD…", "untz-track", 0);
        gtk_label_set_max_width_chars(GTK_LABEL(track), 35);
        gtk_box_pack_start(GTK_BOX(panel), track, FALSE, FALSE, 1);
        auto* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        //prev = gtk_button_new_with_label("⏪︎");
        play = gtk_button_new_with_label("▶");
        pause = gtk_button_new_with_label("⏸");
        //next = gtk_button_new_with_label("⏩︎");
        //plause = gtk_button_new_with_label("⏯");
        toggle = gtk_toggle_button_new_with_label(layer || x11 ? "BG" : "Sh");
        gtk_widget_set_sensitive(toggle, !entries.empty());
        gtk_box_pack_start(GTK_BOX(row), play, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(row), pause, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(row), toggle, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(panel), row, FALSE, FALSE, 0);

        controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        gtk_widget_set_no_show_all(controls, TRUE);
        auto* prev = gtk_button_new_with_label("‹");
        auto* next = gtk_button_new_with_label("›");
        gtk_widget_set_tooltip_text(prev, "Previous shader");
        gtk_widget_set_tooltip_text(next, "Next shader");
        atk_object_set_name(gtk_widget_get_accessible(prev), "Previous shader");
        atk_object_set_name(gtk_widget_get_accessible(next), "Next shader");
        shaderName = makeLabel("", "untz-shader", .5);
        gtk_box_pack_start(GTK_BOX(controls), prev, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(controls), shaderName, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(controls), next, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(panel), controls, FALSE, FALSE, 0);
        gtk_widget_show_all(prev);
        gtk_widget_show_all(next);
        gtk_widget_show(shaderName);

        g_signal_connect(play, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
            static_cast<App*>(p)->mpd.play();
        }), this);
        g_signal_connect(pause, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
            static_cast<App*>(p)->mpd.pause();
        }), this);
        g_signal_connect(toggle, "toggled", G_CALLBACK(+[](GtkToggleButton* b, gpointer p) {
            static_cast<App*>(p)->showBackground(gtk_toggle_button_get_active(b));
        }), this);
        g_signal_connect(prev, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
            static_cast<App*>(p)->step(false);
        }), this);
        g_signal_connect(next, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
            static_cast<App*>(p)->step(true);
        }), this);
    }

    void showBackground(bool enable) {
        if (enable && !entries.empty()) {
            if (backdrop) return;
            createBackground();
            choose();
            gtk_widget_show(controls);
            gtk_widget_show_all(backdrop);
        } else {
            gtk_widget_hide(controls);
            closeBackground();
        }
    }

    void choose() {
        const auto& entry = entries.at(index);
        const auto caption = std::to_string(index + 1) + "/" + std::to_string(entries.size()) + "  " + entry.name;
        gtk_label_set_text(GTK_LABEL(shaderName), caption.c_str());
        gtk_widget_set_tooltip_text(shaderName, entry.file.c_str());
        if (background) background->select(entry);
    }

    void step(bool forward) {
        if (entries.empty()) return;
        index = (index + (forward ? 1 : entries.size() - 1)) % entries.size();
        choose();
    }

    void status() {
        const auto now = mpd.snapshot();
        const char* labels[] = {"MPD OFFLINE", "STOPPED", "PLAYING", "PAUSED"};
        gtk_label_set_text(GTK_LABEL(state), labels[now.state]);
        gtk_widget_set_tooltip_text(state, now.error.empty() ? nullptr : now.error.c_str());
        const auto message = now.track.empty() ?
            (now.state == Playback::Offline ? "Waiting for MPD…" : "No track playing") : now.track.c_str();
        auto* valid = g_utf8_make_valid(message, -1);
        gtk_label_set_text(GTK_LABEL(track), valid);
        gtk_widget_set_tooltip_text(track, now.track.empty() ? nullptr : valid);
        g_free(valid);
        gtk_widget_set_sensitive(play, now.state == Playback::Stopped || now.state == Playback::Paused);
        gtk_widget_set_sensitive(pause, now.state == Playback::Playing);
        if (!cube.error().empty()) gtk_widget_set_tooltip_text(cubeArea, cube.error().c_str());
        if (background && !background->error().empty()) {
            gtk_label_set_text(GTK_LABEL(shaderName), "Shader error");
            gtk_widget_set_tooltip_text(shaderName, background->error().c_str());
        }
    }

    void animate() {
        const auto now = g_get_monotonic_time();
        const float dt = std::clamp(static_cast<float>(now - previousFrame) / G_USEC_PER_SEC, 0.f, .15f);
        previousFrame = now;
        auto sound = audio.sample();
        bass += (sound.bass - bass) * (sound.bass > bass ? .42f : .19f);
        sound.bass = bass;
        clock += dt * (1.f + 1.7f * bass);
        cube.frame(sound, clock, dt);
        if (background) background->frame(sound, clock, dt);
    }
};

int checkShaders(const Entry& retro, const std::vector<Entry>& entries) {
    auto* window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    auto* area = gtk_gl_area_new();
    ShaderView view(area);
    gtk_window_set_default_size(GTK_WINDOW(window), 96, 64);
    gtk_container_add(GTK_CONTAINER(window), area);
    gtk_widget_show_all(window);
    while (gtk_events_pending()) gtk_main_iteration();
    bool ok = true;
    const auto check = [&](const Entry& entry) {
        std::string error;
        const bool valid = view.validate(entry, error);
        (valid ? std::cout : std::cerr) << (valid ? "OK   " : "FAIL ") << entry.file.string();
        if (!valid) std::cerr << ": " << error;
        (valid ? std::cout : std::cerr) << '\n';
        ok &= valid;
    };
    check(retro);
    for (const auto& entry : entries) check(entry);
    gtk_widget_destroy(window);
    return ok ? 0 : 1;
}
}
}

int main(int argc, char** argv) {
    using namespace untz;
    try {
        g_set_prgname("untz");
        g_set_application_name("Untz");
        fs::path configFile = fs::path(g_get_user_config_dir()) / "untz/config.ini";
        fs::path presets, shaderDir;
        bool explicitConfig = false, list = false, check = false, scan = false, monitors = false;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help") {
                std::cout << "Untz — a desktop MPD player and shader wallpaper\n"
                    "Usage: untz [--config FILE] [--shader-dir DIR] [--presets FILE | --scan]\n"
                    "            [--list | --check | --monitors]\n";
                return 0;
            }
            if (arg == "--config" || arg == "--presets" || arg == "--shader-dir") {
                if (i + 1 == argc) throw std::runtime_error(arg + " requires a path");
                const auto path = fs::absolute(argv[++i]);
                if (arg == "--config") { configFile = path; explicitConfig = true; }
                if (arg == "--presets") presets = path;
                if (arg == "--shader-dir") shaderDir = path;
            } else if (arg == "--list") list = true;
            else if (arg == "--check") check = true;
            else if (arg == "--scan") scan = true;
            else if (arg == "--monitors") monitors = true;
            else throw std::runtime_error("unknown argument: " + arg);
        }
        if (scan && !presets.empty()) throw std::runtime_error("use either --presets or --scan");
        if (monitors) {
            if (!gtk_init_check(nullptr, nullptr)) throw std::runtime_error("no graphical display");
            monitorByName("primary", true);
            std::cout << "Layer-shell: " << (gtk_layer_is_supported() ? "available" : "unavailable") << '\n';
            return 0;
        }
        auto config = loadConfig(configFile, explicitConfig);
        if (!shaderDir.empty()) config.shaders = shaderDir;
        if (!presets.empty()) config.presets = presets;
        if (scan) { config.presets.clear(); config.autoPresets = false; }
        auto entries = loadShaders(config);
        Entry retro{"Retro cube", bundledShaders() / "retrocube.glsl"};
        if (list) {
            for (unsigned i = 0; i < entries.size(); ++i)
                std::cout << i + 1 << ". " << entries[i].name << " — " << entries[i].file.string() << '\n';
            return 0;
        }
        if (!gtk_init_check(nullptr, nullptr)) throw std::runtime_error("no graphical display");
        if (check) return checkShaders(retro, entries);
        App app(std::move(config), std::move(entries), std::move(retro));
        gtk_main();
    } catch (const std::exception& e) {
        std::cerr << "Untz: " << e.what() << '\n';
        return 1;
    }
}
