#include "config.hpp"

#include <glib.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <stdexcept>

namespace untz {
namespace {
fs::path expandPath(std::string value, const fs::path& base) {
    if (value.empty()) return {};
    if (value.rfind("~/", 0) == 0) return fs::path(g_get_home_dir()) / value.substr(2);
    fs::path path(value);
    return path.is_absolute() ? path : base / path;
}

struct Error {
    GError* value = nullptr;
    ~Error() { if (value) g_error_free(value); }
    std::string message() const { return value ? value->message : "unknown error"; }
};

std::string jsonString(JsonArray* array, guint position) {
    auto* node = json_array_get_element(array, position);
    if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING)
        throw std::runtime_error("expected a string in preset");
    return json_node_get_string(node);
}

bool isShadertoy(const fs::path& file) {
    std::ifstream stream(file);
    if (!stream) return true; // Retain unreadable presets so --check reports them.
    const std::string code((std::istreambuf_iterator<char>(stream)), {});
    static const std::regex entry(R"(\bvoid\s+mainImage\s*\()");
    return std::regex_search(code, entry);
}
}

fs::path bundledShaders() {
    std::error_code error;
    const auto executable = fs::read_symlink("/proc/self/exe", error);
    const auto adjacent = executable.parent_path().parent_path() / "share/untz/shaders";
    if (!error && fs::is_regular_file(adjacent / "retrocube.glsl")) return adjacent;
    return fs::is_directory(UNTZ_INSTALL_SHADERS) ? UNTZ_INSTALL_SHADERS : UNTZ_SOURCE_SHADERS;
}

Config loadConfig(const fs::path& path, bool required) {
    Config config;
    config.shaders = bundledShaders();
    if (!required && !fs::exists(path)) return config;
    std::unique_ptr<GKeyFile, decltype(&g_key_file_unref)> keys(g_key_file_new(), g_key_file_unref);
    Error error;
    if (!g_key_file_load_from_file(keys.get(), path.c_str(), G_KEY_FILE_NONE, &error.value))
        throw std::runtime_error(path.string() + ": " + error.message());
    const auto read = [&](const char* section, const char* key, std::string fallback) {
        Error problem;
        std::unique_ptr<char, decltype(&g_free)> value(
            g_key_file_get_string(keys.get(), section, key, &problem.value), g_free);
        if (value) return std::string(value.get());
        if (problem.value && (problem.value->code == G_KEY_FILE_ERROR_KEY_NOT_FOUND ||
                              problem.value->code == G_KEY_FILE_ERROR_GROUP_NOT_FOUND)) return fallback;
        throw std::runtime_error(problem.message());
    };
    const auto integer = [&](const char* section, const char* key, int fallback, int min, int max) {
        const auto value = read(section, key, std::to_string(fallback));
        size_t end = 0;
        try {
            const int number = std::stoi(value, &end);
            if (end == value.size() && number >= min && number <= max) return number;
        } catch (const std::logic_error&) {}
        throw std::runtime_error(std::string(key) + ": invalid number or out of range");
    };
    config.host = read("mpd", "host", config.host);
    if (config.host.rfind("~/", 0) == 0) config.host = expandPath(config.host, {}).string();
    config.port = integer("mpd", "port", config.port, 1, 65535);
    config.audioSource = read("audio", "source", config.audioSource);
    config.monitor = read("overlay", "monitor", config.monitor);
    config.corner = read("overlay", "corner", config.corner);
    if (config.corner != "bottom-left" && config.corner != "bottom-right" &&
        config.corner != "top-left" && config.corner != "top-right")
        throw std::runtime_error("corner must be bottom-left, bottom-right, top-left or top-right");
    const auto layer = read("overlay", "layer", "above");
    if (layer != "above" && layer != "below") throw std::runtime_error("layer must be above or below");
    config.above = layer == "above";
    config.margin = integer("overlay", "margin", config.margin, 0, 300);
    config.fps = integer("shaders", "fps", config.fps, 1, 60);
    const auto opacity = read("shaders", "opacity", "0.60");
    char* end = nullptr;
    const auto value = g_ascii_strtod(opacity.c_str(), &end);
    if (end == opacity.c_str() || *end || !(value >= 0.0 && value <= 1.0))
        throw std::runtime_error("opacity must be between 0 and 1");
    config.backgroundOpacity = static_cast<float>(value);
    auto shaders = expandPath(read("shaders", "directory", ""), path.parent_path());
    if (!shaders.empty()) config.shaders = std::move(shaders);
    const auto presets = read("shaders", "presets", "auto");
    config.autoPresets = presets == "auto";
    if (!config.autoPresets && !presets.empty() && presets != "none")
        config.presets = expandPath(presets, path.parent_path());
    const auto background = read("shaders", "background", "false");
    if (background != "true" && background != "false")
        throw std::runtime_error("background must be true or false");
    config.background = background == "true";
    return config;
}

std::vector<Entry> loadShaders(const Config& config) {
    auto presets = config.presets;
    if (config.autoPresets && presets.empty()) {
        for (const char* name : {"presets.json", "preset.json"}) {
            auto p = config.shaders / name;
            if (fs::is_regular_file(p)) {
                presets = std::move(p);
                break;
            }
        }
    }
    std::vector<Entry> entries;
    if (!presets.empty()) {
        std::unique_ptr<JsonParser, decltype(&g_object_unref)> parser(json_parser_new(), g_object_unref);
        Error error;
        if (!json_parser_load_from_file(parser.get(), presets.c_str(), &error.value))
            throw std::runtime_error(presets.string() + ": " + error.message());
        auto* root = json_parser_get_root(parser.get());
        auto* rowsNode = root && JSON_NODE_HOLDS_OBJECT(root) ?
            json_object_get_member(json_node_get_object(root), "presets") : nullptr;
        if (!rowsNode || !JSON_NODE_HOLDS_ARRAY(rowsNode))
            throw std::runtime_error(presets.string() + ": expected a presets array");
        auto* rows = json_node_get_array(rowsNode);
        for (guint i = 0; i < json_array_get_length(rows); ++i) {
            auto* row = json_array_get_element(rows, i);
            if (!JSON_NODE_HOLDS_ARRAY(row))
                throw std::runtime_error(presets.string() + ": expected [name, file, ...channels]");
            auto* fields = json_node_get_array(row);
            const auto count = json_array_get_length(fields);
            if (count < 2 || count > 6)
                throw std::runtime_error(presets.string() + ": expected 2–6 fields per preset");
            Entry entry{jsonString(fields, 0), expandPath(jsonString(fields, 1), presets.parent_path())};
            for (guint ch = 2; ch < count; ++ch) {
                auto value = jsonString(fields, ch);
                if (!value.empty() && value != "audio")
                    value = expandPath(value, presets.parent_path()).string();
                entry.channels[ch - 2] = std::move(value);
            }
            if (entry.file.filename() != "retrocube.glsl" && isShadertoy(entry.file))
                entries.push_back(std::move(entry));
        }
    } else {
        for (const auto& file : fs::directory_iterator(config.shaders)) {
            const auto& p = file.path();
            if (file.is_regular_file() && p.extension() == ".glsl" &&
                p.filename() != "retrocube.glsl" && isShadertoy(p))
                entries.push_back({p.stem().string(), p});
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.name < b.name;
        });
    }
    return entries;
}
}
