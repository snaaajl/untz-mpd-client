#include "backend.hpp"

#include <mpd/client.h>
#include <pulse/glib-mainloop.h>
#include <pulse/pulseaudio.h>
#include <glib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace untz {
using namespace std::chrono_literals;

struct Mpd::Impl {
    std::string host;
    unsigned port;
    mutable std::mutex mutex;
    std::condition_variable wake;
    Playback current;
    std::deque<bool> actions;
    bool stopping = false;
    std::thread worker;
    std::unique_ptr<mpd_connection, decltype(&mpd_connection_free)> connection{
        nullptr, mpd_connection_free};

    Impl(std::string h, unsigned p) : host(std::move(h)), port(p) {
        worker = std::thread([this] { run(); });
    }
    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_one();
        worker.join();
    }

    void send(bool play) {
        {
            std::lock_guard lock(mutex);
            if (actions.size() >= 8) actions.pop_front();
            actions.push_back(play);
        }
        wake.notify_one();
    }

    Playback refresh(const std::deque<bool>& requests) {
        Playback next;
        if (!connection) connection.reset(mpd_connection_new(host.c_str(), port, 450));
        auto* c = connection.get();
        if (!c) {
            next.error = "Could not allocate an MPD connection";
            return next;
        }
        const auto fail = [&] {
            next.state = Playback::Offline;
            next.error = mpd_connection_get_error_message(c);
            connection.reset();
            return next;
        };
        if (mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) return fail();

        for (bool play : requests) {
            const bool ok = play ? mpd_run_play(c) : mpd_run_pause(c, true);
            if (!ok) {
                next.error = mpd_connection_get_error_message(c);
                if (!mpd_connection_clear_error(c)) return fail();
            }
        }
        std::unique_ptr<mpd_status, decltype(&mpd_status_free)> status{
            mpd_run_status(c), mpd_status_free};
        if (!status) return fail();
        switch (mpd_status_get_state(status.get())) {
            case MPD_STATE_PLAY: next.state = Playback::Playing; break;
            case MPD_STATE_PAUSE: next.state = Playback::Paused; break;
            default: next.state = Playback::Stopped; break;
        }
        if (next.state == Playback::Playing || next.state == Playback::Paused) {
            std::unique_ptr<mpd_song, decltype(&mpd_song_free)> song{
                mpd_run_current_song(c), mpd_song_free};
            if (!song && mpd_connection_get_error(c) != MPD_ERROR_SUCCESS) return fail();
            if (song) {
                auto* title = mpd_song_get_tag(song.get(), MPD_TAG_TITLE, 0);
                auto* artist = mpd_song_get_tag(song.get(), MPD_TAG_ARTIST, 0);
                if (title && *title) {
                    next.track = artist && *artist ? std::string(artist) + " — " + title : title;
                } else if (const auto* uri = mpd_song_get_uri(song.get())) {
                    next.track = uri;
                    if (next.track.find("://") == std::string::npos)
                        next.track = next.track.substr(next.track.find_last_of('/') + 1);
                }
            }
        }
        return next;
    }

    void run() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            std::deque<bool> requests;
            requests.swap(actions);
            lock.unlock();
            auto next = refresh(requests);
            lock.lock();
            current = std::move(next);
            wake.wait_for(lock, 650ms, [&] { return stopping || !actions.empty(); });
        }
    }
};

Mpd::Mpd(std::string host, unsigned port) : impl_(std::make_unique<Impl>(std::move(host), port)) {}
Mpd::~Mpd() = default;
Playback Mpd::snapshot() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->current;
}
void Mpd::play() { impl_->send(true); }
void Mpd::pause() { impl_->send(false); }

Sound analyze(const std::array<float, 1024>& samples) {
    constexpr unsigned n = 1024;
    constexpr float pi = 3.141592654f;
    std::array<std::complex<float>, n> fft{};
    Sound sound;
    float power = 0;
    for (unsigned i = 0, j = 0; i < n; ++i) {
        const float x = std::clamp(samples[i], -1.f, 1.f);
        power += x * x;
        fft[j] = x * (.5f - .5f * std::cos(2 * pi * i / (n - 1)));
        for (unsigned bit = n >> 1; bit; bit >>= 1) {
            j ^= bit;
            if (j & bit) break;
        }
    }
    for (unsigned len = 2; len <= n; len *= 2) {
        const auto step = std::polar(1.f, -2 * pi / len);
        for (unsigned i = 0; i < n; i += len) {
            std::complex<float> phase{1, 0};
            for (unsigned j = 0; j < len / 2; ++j) {
                auto a = fft[i + j];
                auto b = fft[i + j + len / 2] * phase;
                fft[i + j] = a + b;
                fft[i + j + len / 2] = a - b;
                phase *= step;
            }
        }
    }
    sound.level = std::clamp(std::sqrt(power / n) * 2.8f, 0.f, 1.f);
    for (unsigned i = 0; i < n / 2; ++i) {
        const float magnitude = std::abs(fft[i]) * 4 / n;
        sound.texture[i] = std::clamp(std::log1p(16 * magnitude) / std::log(17.f), 0.f, 1.f);
        if (i > 0 && i <= 7) sound.bass = std::max(sound.bass, std::min(1.f, magnitude * 3));
        sound.texture[i + n / 2] = .5f + .5f * std::clamp(samples[i * 2], -1.f, 1.f);
    }
    return sound;
}

struct Audio::Impl {
    std::string requested, active;
    pa_glib_mainloop* loop = pa_glib_mainloop_new(nullptr);
    pa_context* context = nullptr;
    pa_stream* stream = nullptr;
    std::array<float, 1024> ring{};
    unsigned head = 0;
    gint64 last = 0;
    guint timer = 0;

    explicit Impl(std::string source) : requested(std::move(source)) {
        if (!loop) return;
        tick(this);
        timer = g_timeout_add_seconds(2, tick, this);
    }
    ~Impl() {
        if (timer) g_source_remove(timer);
        closeContext();
        if (loop) pa_glib_mainloop_free(loop);
    }
    void closeStream() {
        if (stream) {
            pa_stream_set_read_callback(stream, nullptr, nullptr);
            pa_stream_disconnect(stream);
            pa_stream_unref(stream);
            stream = nullptr;
        }
        last = 0;
        ring.fill(0);
        head = 0;
    }
    void closeContext() {
        closeStream();
        if (context) {
            pa_context_set_state_callback(context, nullptr, nullptr);
            pa_context_disconnect(context);
            pa_context_unref(context);
            context = nullptr;
        }
    }
    static gboolean tick(gpointer data) {
        auto& self = *static_cast<Impl*>(data);
        if (!self.context || !PA_CONTEXT_IS_GOOD(pa_context_get_state(self.context))) {
            self.closeContext();
            self.context = pa_context_new(pa_glib_mainloop_get_api(self.loop), "Untz");
            if (self.context) {
                pa_context_set_state_callback(self.context, stateChanged, &self);
                pa_context_connect(self.context, nullptr, PA_CONTEXT_NOFLAGS, nullptr);
            }
        } else if (pa_context_get_state(self.context) == PA_CONTEXT_READY) {
            self.select();
        }
        return G_SOURCE_CONTINUE;
    }
    static void stateChanged(pa_context* c, void* data) {
        if (pa_context_get_state(c) == PA_CONTEXT_READY)
            static_cast<Impl*>(data)->select();
    }
    void select() {
        if (!requested.empty() && requested != "default") {
            record(requested);
        } else if (auto* op = pa_context_get_server_info(context, serverInfo, this)) {
            pa_operation_unref(op);
        }
    }
    static void serverInfo(pa_context* c, const pa_server_info* info, void* data) {
        if (!info || !info->default_sink_name) return;
        if (auto* op = pa_context_get_sink_info_by_name(c, info->default_sink_name, sinkInfo, data))
            pa_operation_unref(op);
    }
    static void sinkInfo(pa_context*, const pa_sink_info* info, int end, void* data) {
        if (!end && info && info->monitor_source_name)
            static_cast<Impl*>(data)->record(info->monitor_source_name);
    }
    void record(const std::string& name) {
        if (stream && name == active && PA_STREAM_IS_GOOD(pa_stream_get_state(stream))) return;
        closeStream();
        active = name;
        const pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, 48000, 1};
        stream = pa_stream_new(context, "Untz audio visualizer", &spec, nullptr);
        if (!stream) return;
        pa_stream_set_read_callback(stream, readAudio, this);
        constexpr auto unset = static_cast<uint32_t>(-1);
        const pa_buffer_attr attr{unset, unset, unset, unset, 4096};
        if (pa_stream_connect_record(stream, name.c_str(), &attr, PA_STREAM_ADJUST_LATENCY) < 0)
            closeStream();
    }
    static void readAudio(pa_stream* stream, size_t, void* data) {
        auto& self = *static_cast<Impl*>(data);
        while (pa_stream_readable_size(stream) > 0) {
            const void* bytes = nullptr;
            size_t size = 0;
            if (pa_stream_peek(stream, &bytes, &size) < 0 || size == 0) break;
            const auto* pcm = static_cast<const float*>(bytes);
            for (size_t i = 0; i < size / sizeof(float); ++i) {
                self.ring[self.head] = pcm && std::isfinite(pcm[i]) ? pcm[i] : 0;
                self.head = (self.head + 1) % self.ring.size();
            }
            self.last = g_get_monotonic_time();
            if (pa_stream_drop(stream) < 0) break;
        }
    }
};

Audio::Audio(std::string source) : impl_(std::make_unique<Impl>(std::move(source))) {}
Audio::~Audio() = default;
Sound Audio::sample() const {
    std::array<float, 1024> samples{};
    if (g_get_monotonic_time() - impl_->last < G_USEC_PER_SEC / 4) {
        for (unsigned i = 0; i < samples.size(); ++i)
            samples[i] = impl_->ring[(i + impl_->head) % samples.size()];
    }
    return analyze(samples);
}
}
