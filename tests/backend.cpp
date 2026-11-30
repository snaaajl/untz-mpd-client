#include "backend.hpp"
#include <glib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>

using namespace std::chrono_literals;

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--monitor") {
        untz::Audio audio(argv[2]);
        for (int n = 0; n < 200; ++n) {
            while (g_main_context_iteration(nullptr, false)) {}
            const auto current = audio.sample();
            if (current.level > .15f && current.bass > .15f) {
                std::cout << "Monitor PCM captured: level=" << current.level << " bass=" << current.bass << '\n';
                return 0;
            }
            std::this_thread::sleep_for(20ms);
        }
        std::cerr << "No matching audio on " << argv[2] << '\n';
        return 8;
    }
    if (argc == 2 && std::string(argv[1]) == "--audio") {
        std::array<float, 1024> samples{};
        auto quiet = untz::analyze(samples);
        if (quiet.level != 0 || quiet.bass != 0 || quiet.texture[516] != .5f) return 1;
        for (std::size_t i = 0; i < samples.size(); ++i)
            samples[i] = .5f * std::sin(2 * 3.141592653589793 * 4 * i / samples.size());
        auto tone = untz::analyze(samples);
        if (tone.bass < .9 || tone.level < .9 ||
            std::max_element(tone.texture.begin(), tone.texture.begin() + 512) != tone.texture.begin() + 4)
            return 2;
        std::cout << "Silence and 187.5 Hz tone: level, bass, FFT bin and waveform OK\n";
        return 0;
    }
    if (argc != 2) return 3;
    untz::Mpd client(argv[1], 6600); // argv[1] is an isolated fixture's Unix socket.
    auto await = [&](untz::Playback::State state, bool track) {
        for (int i = 0; i < 80; ++i) {
            const auto now = client.snapshot();
            if (now.state == state && (!track || !now.track.empty())) {
                std::cout << state << ": " << now.track << '\n';
                return true;
            }
            std::this_thread::sleep_for(30ms);
        }
        std::cerr << "Expected state " << state << ": " << client.snapshot().error << '\n';
        return false;
    };
    if (!await(untz::Playback::Stopped, false)) return 4;
    client.play();
    if (!await(untz::Playback::Playing, true)) return 5;
    client.pause();
    if (!await(untz::Playback::Paused, true)) return 6;
    client.play();
    if (!await(untz::Playback::Playing, true)) return 7;
    return 0;
}
