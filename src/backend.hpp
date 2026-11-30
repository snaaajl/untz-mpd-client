#pragma once

#include <array>
#include <memory>
#include <string>

namespace untz {

struct Playback {
    enum State { Offline, Stopped, Playing, Paused } state = Offline;
    std::string track;
    std::string error;
};

class Mpd {
public:
    Mpd(std::string host, unsigned port);
    ~Mpd();
    Playback snapshot() const;
    void play();
    void pause();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Shadertoy's sound texture: spectrum in row zero; centered waveform in row one.
struct Sound {
    std::array<float, 1024> texture{};
    float level = 0;
    float bass = 0;
};
Sound analyze(const std::array<float, 1024>& samples);

class Audio {
public:
    explicit Audio(std::string source);
    ~Audio();
    Sound sample() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
