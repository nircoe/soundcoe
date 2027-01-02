> [!IMPORTANT]
> **This is the README of the next version, which is not released yet.**\
> For the latest release, read [README.md](README.md).

# soundcoe

C++ audio library for game developers, built on [OpenAL-Soft](https://github.com/kcat/openal-soft). \
Thread-safe, single include.

[![Windows](https://github.com/nircoe/soundcoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/soundcoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/soundcoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/soundcoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/soundcoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/soundcoe/actions/workflows/ci-macos.yml)
[![Web](https://github.com/nircoe/soundcoe/actions/workflows/ci-web.yml/badge.svg)](https://github.com/nircoe/soundcoe/actions/workflows/ci-web.yml)

## Why soundcoe?

- Single `#include <soundcoe.hpp>` with free functions
- Scenes, fade effects, 3D audio and handle-based control
- Thread-safe, callable from any thread
- Playback and fades run on their own audio thread (except on web)
- Scenes can load in the background (except on web)
- Source pooling and buffer caching

## Requirements

- C++23 compiler with `<expected>` (GCC 13+, Clang 20+ with libc++, Apple Clang 21+, MSVC 2022 17.3+)
- CMake 3.22+
- Windows, Linux, macOS or WebAssembly (tested with Emscripten 7.0.5)

These are fetched automatically:
- [OpenAL-Soft](https://github.com/kcat/openal-soft): audio backend (web uses Emscripten's OpenAL)
- [logcoe](https://github.com/nircoe/logcoe): logging, only with `set(SOUNDCOE_LOGGING ON)` (off by default). \
  soundcoe's lines are tagged `soundcoe` and go to the console. \
  If your game brings its own logcoe, it needs v0.2.0 or newer. \
  The `SOUNDCOE_USE_LOGCOE` option of v0.1.0 does nothing
- [testcoe](https://github.com/nircoe/testcoe): test framework, only when building the tests

## Quick Start

### 1. Add to your project (CMake)

```cmake
include(FetchContent)
FetchContent_Declare(
    soundcoe
    GIT_REPOSITORY https://github.com/nircoe/soundcoe.git
    GIT_TAG v0.1.0
)
FetchContent_MakeAvailable(soundcoe)

target_link_libraries(your_target PRIVATE soundcoe)
```

Linking `soundcoe` turns on C++23 for `your_target`, so you don't have to set `CMAKE_CXX_STANDARD` yourself.

### 2. Set up your audio directory structure

```
your_game/
└── audio/
    ├── general/             # Optional: Always-loaded audio
    │   ├── sfx/
    │   │   └── ui_click.wav
    │   └── music/
    │       └── main_theme.ogg
    └── menu/                # Scene-specific audio
        ├── sfx/
        │   └── menu_select.wav
        └── music/
            └── menu_ambient.ogg
```

A relative audio path resolves from the executable's folder (web: the working directory). \
Copy the audio directory next to your executable during the build.

Scene, file and subfolder names are UTF-8. \
MSVC needs `/utf-8` for non-English names in code. \
Pass a non-English audio directory as `u8"..."`, `L"..."` or a `std::filesystem::path`, because a narrow string is read
in the code page on MSVC and as UTF-8 on MinGW.

### 3. Use in your application

```cpp
#include <soundcoe.hpp>

int main() {
    if (!soundcoe::initialize("./audio") || !soundcoe::load_scene("menu"))  // relative to the executable
        return 1;

    auto click = soundcoe::play_sound("ui_click.wav");
    auto music = soundcoe::play_music("menu_ambient.ogg");
    if (!click || !music)
        return 1;
    if (!soundcoe::fade_out_music(*music, 2.0f))
        return 1;

    soundcoe::shutdown();
    return 0;
}
```

On web there is no audio thread, so call `soundcoe::update()` once per frame.

For 3D spatial audio, fade effects and backend configuration, see [Architecture Documentation](docs/ARCHITECTURE.md).

## Error Handling

Functions that can fail return `std::expected<T, soundcoe::error>` (`std::expected<void, soundcoe::error>` when there
is no value). \
Check the result before using it. \
The error has a `code` (a `soundcoe::error_code`) and a `message`. \
With logging on, errors are also logged once when they happen, from `initialize()` to `shutdown()`.

Except on web, `play_*` returns before the sound starts. \
If it can't start (OpenAL error, or all sources taken by higher priorities), that is logged and the handle becomes
invalid.

```cpp
auto click = soundcoe::play_sound("missing.wav");
if (!click) {
    if (click.error().code == soundcoe::error_code::file_not_found)
        std::cerr << click.error().message << '\n';
}
```

## API Reference

### Initialization
```cpp
auto result = soundcoe::initialize(
    "./audio",        // Audio root directory (relative to the executable)
    64,              // Max sources (default: 64)
    soundcoe::UNLIMITED_CACHE, // Cache size MB (default: unlimited, cap it once you've profiled real usage)
    "sfx",           // Sound subdirectory inside each scene/general (default: "sfx")
    "music",         // Music subdirectory inside each scene/general (default: "music")
    soundcoe::log_level::warning  // Log level (default: warning)
);

// Change the log level later. Does nothing before initialize() or after shutdown()
soundcoe::set_log_level(soundcoe::log_level::debug);
```

Use `soundcoe::UNLIMITED_CACHE` while developing to measure peak audio memory, then set a limit (in MB) for your
target platforms.

On constrained targets, use a lower `max_sources` (default 64) and a real cache limit to save memory.

`sound_handle` and `music_handle` are separate types, so a sound handle can't be passed to a music function.

The full function list is documented in the docstrings of `include/soundcoe.hpp`. \
When changing scenes, load the next scene before unloading the previous one. \
A cache limit has to fit both scenes and `general/` during the switch.

`load_scene_async` loads on another thread and returns a `std::future` with the result. \
On web it loads inside the call, so it gains nothing over `load_scene`.

## Supported Audio Formats

WAV, OGG and MP3 (`.wav`, `.ogg`, `.mp3`), mono or stereo.

## Documentation

- [Architecture](docs/ARCHITECTURE.md): Internal design and implementation details
- [Contributing](docs/CONTRIBUTING.md): Development setup and contribution guidelines
- [Roadmap](docs/ROADMAP.md): Implemented and planned features

## License

MIT License, see [LICENSE](LICENSE) file for details. \
Third-party dependency licenses (notably
[OpenAL-Soft](https://github.com/kcat/openal-soft)'s LGPL v2) are documented in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
