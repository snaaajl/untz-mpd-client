#include <epoxy/gl.h>
#include "shader.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <regex>
#include <stdexcept>

namespace untz {
namespace {
constexpr const char* vertex = R"(#version 330 core
void main() {
    const vec2 v[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));
    gl_Position = vec4(v[gl_VertexID], 0, 1);
}
)";
constexpr const char* declarations = R"(#version 330 core
uniform vec3 iResolution;
uniform float iTime, iTimeDelta, iFrameRate, iSampleRate;
uniform int iFrame;
uniform vec4 iMouse, iDate;
uniform float iChannelTime[4];
uniform vec3 iChannelResolution[4];
uniform sampler2D iChannel0, iChannel1, iChannel2, iChannel3;
uniform float iAudioLevel, iAudioBass;
uniform float untzOpacity;
out vec4 untzColor;
#line 1
)";
constexpr const char* entryPoint = R"(
void main() {
    vec4 color = vec4(0., 0., 0., 1.);
    mainImage(color, gl_FragCoord.xy);
    float alpha = clamp(color.a, 0., 1.) * untzOpacity;
    vec3 rgb = clamp(color.rgb * (1. + 0.25 * iAudioBass), 0., 1.);
    untzColor = vec4(rgb * alpha, alpha);
}
)";

GLuint compile(GLenum kind, const std::string& source) {
    const GLuint shader = glCreateShader(kind);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok) return shader;
    GLint length = 0;
    glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
    std::string report(length > 1 ? length : 1, '\0');
    glGetShaderInfoLog(shader, length, nullptr, report.data());
    glDeleteShader(shader);
    throw std::runtime_error(report.c_str());
}

GLuint link(const Entry& entry) {
    if (!fs::is_regular_file(entry.file)) throw std::runtime_error("not a shader file");
    std::ifstream stream(entry.file);
    if (!stream) throw std::runtime_error("cannot open shader");
    std::string code((std::istreambuf_iterator<char>(stream)), {});
    code = std::regex_replace(code, std::regex(R"(^[ \t]*#version[^\r\n]*)",
        std::regex_constants::multiline), "");
    code = std::regex_replace(code, std::regex(R"(\bprecision\s+(lowp|mediump|highp)\s+\w+\s*;)"), "");
    const auto vert = compile(GL_VERTEX_SHADER, vertex);
    GLuint frag;
    try {
        frag = compile(GL_FRAGMENT_SHADER, declarations + code + entryPoint);
    } catch (...) {
        glDeleteShader(vert);
        throw;
    }
    auto program = glCreateProgram();
    glAttachShader(program, vert);
    glAttachShader(program, frag);
    glLinkProgram(program);
    glDeleteShader(vert);
    glDeleteShader(frag);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok) return program;
    GLint length = 0;
    glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
    std::string report(length > 1 ? length : 1, '\0');
    glGetProgramInfoLog(program, length, nullptr, report.data());
    glDeleteProgram(program);
    throw std::runtime_error(report.c_str());
}

void textureSettings() {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
}

ShaderView::ShaderView(GtkWidget* area, float opacity) : area_(GTK_GL_AREA(area)), opacity_(opacity) {
    gtk_gl_area_set_use_es(area_, FALSE);
    gtk_gl_area_set_required_version(area_, 3, 3);
    gtk_gl_area_set_has_alpha(area_, TRUE);
    gtk_gl_area_set_auto_render(area_, FALSE);
    g_signal_connect(area_, "render", G_CALLBACK(+[](GtkGLArea*, GdkGLContext*, gpointer self) -> gboolean {
        return static_cast<ShaderView*>(self)->draw();
    }), this);
    g_signal_connect(area_, "unrealize", G_CALLBACK(+[](GtkGLArea* gl, gpointer self) {
        gtk_gl_area_make_current(gl);
        if (!gtk_gl_area_get_error(gl)) static_cast<ShaderView*>(self)->release();
    }), this);
}

void ShaderView::select(Entry entry) {
    pending_ = std::move(entry);
    dirty_ = true;
    error_.clear();
    gtk_gl_area_queue_render(area_);
}

void ShaderView::frame(const Sound& sound, double time, float dt) {
    sound_ = sound;
    time_ = time;
    dt_ = dt;
    if (gtk_widget_get_mapped(GTK_WIDGET(area_))) gtk_gl_area_queue_render(area_);
}

bool ShaderView::validate(const Entry& entry, std::string& error) {
    gtk_gl_area_make_current(area_);
    if (const auto* glError = gtk_gl_area_get_error(area_)) {
        error = glError->message;
        return false;
    }
    try {
        glDeleteProgram(link(entry));
        for (const auto& channel : entry.channels) {
            if (channel.empty() || channel == "audio") continue;
            GError* imageError = nullptr;
            auto* pix = gdk_pixbuf_new_from_file(channel.c_str(), &imageError);
            if (!pix) {
                error = imageError->message;
                g_error_free(imageError);
                return false;
            }
            g_object_unref(pix);
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

void ShaderView::release() {
    glDeleteProgram(program_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteTextures(1, &audio_);
    for (auto& image : images_) {
        glDeleteTextures(1, &image.texture);
        image = {};
    }
    program_ = vao_ = audio_ = 0;
    dirty_ = !pending_.file.empty();
}

bool ShaderView::draw() {
    const auto* glError = gtk_gl_area_get_error(area_);
    if (glError) {
        error_ = glError->message;
        return false;
    }
    if (!vao_) {
        glGenVertexArrays(1, &vao_);
        glGenTextures(1, &audio_);
        glBindTexture(GL_TEXTURE_2D, audio_);
        textureSettings();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 512, 2, 0, GL_RED, GL_FLOAT, nullptr);
    }
    if (dirty_) {
        dirty_ = false;
        try {
            auto next = link(pending_);
            glDeleteProgram(program_);
            program_ = next;
            frame_ = 0;
            for (unsigned i = 0; i < images_.size(); ++i) {
                auto& image = images_[i];
                glDeleteTextures(1, &image.texture);
                image = {};
                const auto& name = pending_.channels[i];
                channelIds_[i] = name == "audio" ? 1 : 0;
                if (name.empty() || name == "audio") continue;
                GError* error = nullptr;
                auto* pix = gdk_pixbuf_new_from_file(name.c_str(), &error);
                if (!pix) {
                    error_ = error->message;
                    g_error_free(error);
                    continue;
                }
                image.width = gdk_pixbuf_get_width(pix);
                image.height = gdk_pixbuf_get_height(pix);
                const int count = gdk_pixbuf_get_n_channels(pix);
                const int stride = gdk_pixbuf_get_rowstride(pix);
                const auto* data = gdk_pixbuf_read_pixels(pix);
                std::vector<guchar> bytes(static_cast<size_t>(image.width) * image.height * count);
                const auto row = static_cast<size_t>(image.width) * count;
                for (int y = 0; y < image.height; ++y)
                    std::copy_n(data + (image.height - y - 1) * stride, row, bytes.begin() + y * row);
                glGenTextures(1, &image.texture);
                glBindTexture(GL_TEXTURE_2D, image.texture);
                textureSettings();
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                const auto format = count == 4 ? GL_RGBA : GL_RGB;
                glTexImage2D(GL_TEXTURE_2D, 0, count == 4 ? GL_RGBA8 : GL_RGB8, image.width,
                             image.height, 0, format, GL_UNSIGNED_BYTE, bytes.data());
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                g_object_unref(pix);
            }
        } catch (const std::exception& e) {
            error_ = e.what();
        }
    }
    GtkWidget* widget = GTK_WIDGET(area_);
    const int scale = gtk_widget_get_scale_factor(widget);
    const int w = gtk_widget_get_allocated_width(widget) * scale;
    const int h = gtk_widget_get_allocated_height(widget) * scale;
    glViewport(0, 0, w, h);
    glClearColor(0.f, 0.f, 0.f, 0.f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!program_) return true;
    glUseProgram(program_);
    const auto loc = [this](const std::string& key) { return glGetUniformLocation(program_, key.c_str()); };
    glUniform3f(loc("iResolution"), w, h, 1.f);
    glUniform1f(loc("iTime"), static_cast<float>(time_));
    glUniform1f(loc("iTimeDelta"), dt_);
    glUniform1f(loc("iFrameRate"), dt_ > 0 ? 1.f / dt_ : 0.f);
    glUniform1i(loc("iFrame"), frame_++);
    glUniform1f(loc("iSampleRate"), 48000);
    glUniform1f(loc("iAudioLevel"), sound_.level);
    glUniform1f(loc("iAudioBass"), sound_.bass);
    glUniform1f(loc("untzOpacity"), opacity_);
    auto* date = g_date_time_new_now_local();
    glUniform4f(loc("iDate"), g_date_time_get_year(date), g_date_time_get_month(date),
                g_date_time_get_day_of_month(date), g_date_time_get_hour(date) * 3600.f +
                g_date_time_get_minute(date) * 60.f + g_date_time_get_second(date));
    g_date_time_unref(date);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, audio_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 2, GL_RED, GL_FLOAT, sound_.texture.data());
    for (unsigned i = 0; i < images_.size(); ++i) {
        const auto key = std::to_string(i);
        const auto& image = images_[i];
        const bool audio = channelIds_[i] == 1;
        glActiveTexture(GL_TEXTURE1 + i);
        glBindTexture(GL_TEXTURE_2D, image.texture);
        glUniform1i(loc("iChannel" + key), audio ? 0 : i + 1);
        glUniform3f(loc("iChannelResolution[" + key + "]"), audio ? 512 : image.width,
                    audio ? 2 : image.height, audio || image.texture ? 1.f : 0.f);
        glUniform1f(loc("iChannelTime[" + key + "]"), audio ? static_cast<float>(time_) : 0.f);
    }
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}
}
