#pragma once

#include "backend.hpp"
#include "config.hpp"
#include <gtk/gtk.h>

namespace untz {

class ShaderView {
public:
    explicit ShaderView(GtkWidget* area, float opacity = 1.f);
    void select(Entry entry);
    void frame(const Sound& sound, double time, float dt);
    bool validate(const Entry& entry, std::string& error);
    const std::string& error() const { return error_; }

private:
    struct Channel {
        unsigned texture = 0;
        int width = 0, height = 0;
    };
    GtkGLArea* area_;
    float opacity_;
    Entry pending_;
    std::string error_;
    Sound sound_;
    double time_ = 0;
    float dt_ = 0;
    int frame_ = 0;
    bool dirty_ = false;
    unsigned program_ = 0, vao_ = 0, audio_ = 0;
    std::array<Channel, 4> images_{};
    std::array<int, 4> channelIds_{};
    void release();
    bool draw();
};
}
