# Untz

Untz is a small C++ MPD client for the desktop, slim...very slim..that also displays gl Shaders (like the ones on Shadertoy) fullscreen on your desktop background! The dock shows the current track and the `retrocube.glsl` animation, with separate **Play** and **Pause** buttons. **Background** enables a live shader behind your windows; **‹** and **›** cycle through the loaded list. Play uses MPD's existing queue or resumes the paused track. Untz does not add tracks to the queue.

![Untz’s desktop dock showing the RetroCube visualizer and MPD playback controls](docs/untz-screenshot.jpg)

[Watch the Untz demo on YouTube](https://youtu.be/XXTnCmn5LBU)

## Build and run

On Manjaro or Arch, the build needs a C++17 toolchain and these packages:

```sh
sudo pacman -S --needed base-devel cmake gtk3 gtk-layer-shell libepoxy json-glib libmpdclient libpulse
```

From `untz-mpd-client/`:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/untz
```

The default MPD endpoint is `127.0.0.1:6601`, matching the per-user server on this machine. MPD runs separately. Stop Untz with `Ctrl+C` in the launching terminal.

Native corner anchoring and wallpaper placement use `zwlr_layer_shell_v1` on Wayland (supported by KDE/KWin and Niri). X11 uses window-manager hints for desktop placement instead; other Wayland compositors without layer-shell get a normal window and a fullscreen preview. Untz does not change system wallpaper settings.

## Configuration

On launch Untz reads `~/.config/untz/config.ini` (or `$XDG_CONFIG_HOME/untz/config.ini`). Use `untz.ini` in this project as the starting template and restart Untz after changing it.

| Setting | Values |
| --- | --- |
| `[mpd] host`, `port` | TCP endpoint or an absolute Unix socket path as `host`; the port is ignored for a socket. |
| `[overlay] layer` | `above` puts the player above ordinary windows; `below` leaves it behind them. |
| `[overlay] corner` | `bottom-left`, `bottom-right`, `top-left`, or `top-right`. |
| `[overlay] monitor` | `primary`, a zero-based index, or the exact monitor model shown by `./build/untz --monitors`. If GDK does not mark a primary output, the first output is used. |
| `[overlay] margin` | Distance from the two anchored edges in logical pixels. |
| `[audio] source` | `default` follows the current default playback output's monitor. To use a specific source, set its name from `pactl list short sources`. |
| `[shaders] directory`, `presets` | Empty `directory` uses the bundled shaders. `presets=auto` loads `presets.json` or `preset.json` there if present, otherwise scans the directory. `presets=none` always scans; a file path selects a specific list. |
| `[shaders] background`, `opacity`, `fps` | Start with the background on (`true`) or off (`false`). `opacity` is an overall multiplier (0–1, default 0.60), so even an opaque third-party shader can show the desktop through it. `fps` caps both animations. |

The dock and the wallpaper use the same selected monitor and appear across its workspaces. There is no per-virtual-desktop filter. The playback monitor captures the output mix, so other apps on that output can also drive the animation. For PipeWire, this uses the PulseAudio compatibility service (`pipewire-pulse`).

### Fonts and colors

Create or edit `~/.config/untz/style.css` (or `$XDG_CONFIG_HOME/untz/style.css`) and restart Untz. It uses GTK 3 CSS. Rules in that file override the built-in style, so you only need to specify what you want to change. For example:

```css
#untz-panel { font-family: "JetBrains Mono", monospace; }
#untz-track { font-size: 14px; }
#untz-panel button { font-size: 12px; }
```

## Use other shaders

The dock uses Retro cube by Mirco Müller (GPL-3.0-only; see `COPYING`), adapted to leave the space around the cube transparent like the GLava port. The dock itself has no solid panel behind the animation. The two bundled audio-reactive desktop shaders also have transparent areas. You can browse your existing viewer's preset file or scan a directory:

```sh
./build/untz --presets ~/Desktop/shaders/presets.json
./build/untz --shader-dir ~/Desktop/shaders --scan
./build/untz --presets ~/Desktop/shaders/presets.json --list
./build/untz --check
```

Presets have the viewer's format: `{"presets":[["Name","shader.glsl","audio","","",""]]}`. Shader and image paths are relative to the preset file. The four input slots can each be `audio`, an image path, or an empty string. By default `iChannel0` is audio when scanning.

Untz runs single-pass Shadertoy `mainImage` fragment shaders. It skips vertex-only and other shader formats. Shaders that need additional buffers, cube maps, video, pointer interaction, or missing helper code are not supported; `--check` reports compilation failures. A bad entry doesn't close the player.

The audio channel exposes a 512×2 texture: spectrum at `y=.25` and waveform at `y=.75`. Shaders can also use `iAudioLevel` and `iAudioBass`. Bass speeds up and brightens the animation even if a shader doesn't sample its audio inputs.
