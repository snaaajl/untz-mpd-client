#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace untz {
namespace fs = std::filesystem;

struct Config {
    fs::path shaders, presets;
    std::string host = "127.0.0.1", monitor = "primary", corner = "bottom-left";
    std::string audioSource = "default";
    unsigned port = 6601;
    int margin = 16, fps = 30;
    float backgroundOpacity = .60f;
    bool above = true, background = false, autoPresets = true;
};

struct Entry {
    std::string name;
    fs::path file;
    std::array<std::string, 4> channels{"audio", "", "", ""};
};

Config loadConfig(const fs::path& path, bool required);
fs::path bundledShaders();
std::vector<Entry> loadShaders(const Config& config);
}
