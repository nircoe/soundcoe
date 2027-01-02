# soundcoe Architecture

## Overview

This document covers how soundcoe works internally, backend setup, and a few advanced usage examples.

## Advanced Usage Examples

### 3D Spatial Audio

```cpp
// Set up listener (usually your player/camera)
soundcoe::vec3 player_pos(0.0f, 1.5f, 0.0f);        // Player position
soundcoe::vec3 player_vel(2.0f, 0.0f, 0.0f);        // Player velocity (for doppler)
soundcoe::vec3 forward(0.0f, 0.0f, -1.0f);         // Looking direction
soundcoe::vec3 up(0.0f, 1.0f, 0.0f);               // Up vector

if (!soundcoe::update_listener(player_pos, player_vel, forward, up))
    return;

// Play 3D positioned sounds
soundcoe::vec3 enemy_pos(10.0f, 0.0f, -20.0f);
auto gunshot = soundcoe::play_sound3d("gunshot.wav", enemy_pos);

soundcoe::vec3 car_pos(-5.0f, 0.0f, 15.0f);
auto engine = soundcoe::play_sound3d("car_engine.wav", car_pos, soundcoe::vec3::zero(), 0.8f, 1.0f, true);

// Update positions in your game loop
soundcoe::vec3 updated_car_pos(-5.0f, 0.0f, 10.0f);
if (engine)
    static_cast<void>(soundcoe::set_sound_position(*engine, updated_car_pos));
```

### Advanced Fade Effects

```cpp
auto battle = soundcoe::fade_in_music("battle_theme.ogg", 3.0f);

// Later in the game. A new fade starts from the volume at that moment.
if (battle)
    static_cast<void>(soundcoe::fade_to_volume_music(*battle, 0.3f, 1.5f));  // Fade to 30% over 1.5 seconds

// When the battle ends
if (battle)
    static_cast<void>(soundcoe::fade_out_music(*battle, 2.0f));
```

### Master Volume Controls

```cpp
soundcoe::set_master_volume(0.8f);
soundcoe::set_master_sounds_volume(0.9f);
soundcoe::set_master_music_volume(0.4f);

// Muting preserves volume levels. Sounds played or faded while muted start silent and are restored on unmute.
// set_sound_volume and set_music_volume (and the pitch setters) keep their value across master and mute changes.
soundcoe::mute_all();
soundcoe::unmute_all_sounds();             // Unmute sounds only
soundcoe::unmute_all_music();              // Unmute music only
```

## Internal Architecture

### Architecture Overview

soundcoe hides [OpenAL-Soft](https://github.com/kcat/openal-soft) behind a free-function API.

<div align="center"><table><tr><td align="left">

```
game threads
    |  soundcoe.hpp
audio_frontend      any thread: answers the call, keeps handles, volumes, scenes and the cache list
    |  task_thread  command queue
sound_manager       audio thread: playback and fades
resource_manager    audio thread: source pool and buffers
audio_context       audio thread: device and context
    |
OpenAL
```

</td></tr></table></div>

## Core Components

### Public API Layer
`include/soundcoe.hpp` has the free functions in the `soundcoe` namespace. \
They forward to an `audio_frontend` singleton.

### audio_frontend
`include/soundcoe/playback/audio_frontend.hpp` answers every public call from its own tables and posts the OpenAL work
as commands. \
It also decodes audio files: on the calling thread, or on the loader thread for `load_scene_async`. \
A scene load waits for each file's upload before it decodes the next, so decoded audio doesn't pile up in memory.

### cache_index
`include/soundcoe/resources/cache_index.hpp` tracks the loaded scenes, the running loads and the cached files, and
picks what to evict. \
The scene name is used directly as a subdirectory of the audio root, and `initialize()` loads `general/` if it exists.

Each loaded scene keeps the list of its files, so a play finds a listed file without a disk check. \
A file in no list is looked up on disk, in load order, and added to its scene's list. \
A file of a scene that is still loading gives `invalid_state`, unless a loaded scene has a file with that name.

The lists change what a play finds until the scene is reloaded:
- A file added to a loaded scene's folder doesn't replace a same-named file listed by another scene. \
  The same goes for files the scan doesn't list: under a symlinked subfolder, or typed in another case on Windows and
  macOS.
- A listed file that was deleted and evicted fails to play, even if a later scene has a file with that name.

### paths
`include/soundcoe/utils/paths.hpp` converts between caller names, filesystem paths and cache keys. \
`initialize()` resolves a relative audio root from the executable's folder once (web and Android: the working
directory). \
A cache key is the file's full path, in UTF-8 on Windows and the path's own bytes elsewhere. \
A scene scan skips a file whose name isn't valid UTF-8, with a warning.

### sound_manager
`include/soundcoe/playback/sound_manager.hpp` runs playback and fades. \
A fade out stops the source when the volume
reaches 0.

### resource_manager
`include/soundcoe/resources/resource_manager.hpp` owns the source pool and the OpenAL buffers. \
When no source is free, a stopped source is reused. \
Otherwise the lowest-priority, oldest source is stopped and taken, unless every source outranks the new sound.

### Audio Decoding
`src/resources/audio_data.cpp` decodes WAV (dr_wav) and MP3 (dr_mp3) from
[dr_libs](https://github.com/mackron/dr_libs), and OGG (stb_vorbis) from [stb](https://github.com/nothings/stb).

### Core Layer
- **task_thread**: Runs posted commands in order, plus a step that repeats while there is work. \
  The audio thread and the loader thread are each one
- **audio_context**: OpenAL device and context management
- **error_handler**: Creates and logs `error` values (`make_error`)
- **error**: `error_code` enum and the `error` struct (code and message), in `core/error.hpp`
- **al_call**: Every OpenAL and ALC call goes through `al_call`, `alc_call` or `alc_current_context`, which return
  `std::expected`
- **fail_point**: Test-only hook that makes a call fail by its name. \
  Compiled in when `SOUNDCOE_BUILD_TESTS=ON`
- **Types**: 3D math (vec3) and audio enumerations

## Threading

All OpenAL calls and fades run on one audio thread. \
A second thread, the loader, runs `load_scene_async`. \
Both start in `initialize()` and stop in `shutdown()`. \
Any thread can call the API.

### How a Call Works
A call checks its arguments against the frontend's tables, updates them, posts a command and returns. \
Apart from `initialize()`, `shutdown()` and `load_scene`, no call waits for the audio thread. \
State queries answer from the same tables, so right after `pause_sound()`, `is_sound_paused()` is already true.

`play_*`, `fade_in_*` and `load_scene` decode files that aren't cached on the calling thread before they return.

`load_scene_async` returns a `std::future` at once. \
Async loads run one at a time, in call order, and `load_scene` doesn't wait for them. \
`unload_scene` ends a running or waiting load of its scene without waiting for it. \
`shutdown()` finishes every waiting load with `not_initialized`, and can wait for the file being decoded.

The audio thread runs commands in the order they were posted. \
While something is playing or fading (a paused fade doesn't count), it also runs a step about every 10 ms, which
advances the fades and copies the real playback states back to the frontend. \
A load's upload wait is behind every command already queued, so a nonstop flood of plays can stall the load.

Some failures show up only after the call returned. \
A sound that can't start (OpenAL error, or every source outranks it) is logged and its handle becomes invalid. \
Other OpenAL errors are only logged. \
A handle whose source was taken by a new sound becomes invalid too.

`update()` does nothing on native platforms.

### Web
The web build has no audio thread and no loader thread. \
`load_scene_async` loads inside the call and returns a ready future, so it gains nothing over `load_scene`. \
Each call runs its own commands, and `update()` advances the fades and finds
sounds that ended or were cut off, so call it once per frame.

### Locks
`sound_manager`, `resource_manager` and `audio_context` have no mutex, only the audio thread uses them
(on web, the thread that calls).

`audio_frontend` has a lifecycle mutex, which makes `initialize()`, `shutdown()` and
`set_log_level()` wait for each other,
and a state mutex for its tables. \
The state mutex is never held during a decode, a directory scan, a wait or an OpenAL call.

Lock order: lifecycle mutex, loader thread's run mutex, audio thread's run mutex, state mutex, either thread's queue
mutex.

## Platform Support & Audio Backends

soundcoe uses a CMake configuration system that automatically selects audio backends for each platform. \
Dependencies come from FetchContent, with backend setup in `cmake/openal_soft.cmake`. \
[OpenAL-Soft](https://github.com/kcat/openal-soft) is linked dynamically (not on Emscripten, see below). \
With GCC and Clang, [OpenAL-Soft](https://github.com/kcat/openal-soft) has no debug info in Debug builds. \
[dr_libs](https://github.com/mackron/dr_libs) and [stb](https://github.com/nothings/stb) are embedded.

### Supported Platforms

#### Windows
WASAPI, DirectSound and WinMM are the primary backends, PortAudio is optional. \
Choose them with the `SOUNDCOE_ENABLE_*` CMake options.

#### macOS
CoreAudio is selected automatically.

#### Linux/Unix
ALSA, PulseAudio and PipeWire are the primary backends, OSS, JACK and PortAudio are optional. \
Choose them with the `SOUNDCOE_ENABLE_*` CMake options. \
FreeBSD and similar systems use [OpenAL-Soft](https://github.com/kcat/openal-soft) backend autodetection.

#### WebAssembly/Emscripten
The web build uses Emscripten's built-in OpenAL (WebAudio), detected from `CMAKE_SYSTEM_NAME=Emscripten`. \
[OpenAL-Soft](https://github.com/kcat/openal-soft) is not fetched, so there is no NULL backend.

#### Other Backends
SDL2/SDL3 and WAVE have no `SOUNDCOE_ENABLE_*` options. \
At the moment they are reachable only with `SOUNDCOE_AUTODETECT_BACKENDS=ON`.

### Backend Configuration Options

You can customize which audio backends are enabled using CMake options:

#### Windows Configuration
```bash
# Enable specific Windows backends
cmake -B build \
  -DSOUNDCOE_ENABLE_WASAPI=ON \
  -DSOUNDCOE_ENABLE_DSOUND=ON \
  -DSOUNDCOE_ENABLE_WINMM=OFF \
  -DSOUNDCOE_ENABLE_PORTAUDIO=OFF
```

#### Linux Configuration
```bash
# Enable specific Linux backends
cmake -B build \
  -DSOUNDCOE_ENABLE_ALSA=ON \
  -DSOUNDCOE_ENABLE_PULSEAUDIO=ON \
  -DSOUNDCOE_ENABLE_PIPEWIRE=ON \
  -DSOUNDCOE_ENABLE_OSS=OFF \
  -DSOUNDCOE_ENABLE_JACK=OFF \
  -DSOUNDCOE_ENABLE_PORTAUDIO=OFF
```

Options can also be set with `set()` before soundcoe is added. \
This works the same when soundcoe is pulled in by another library such as [gamecoe](https://github.com/nircoe/gamecoe),
as long as you set them before adding that library:
```cmake
set(SOUNDCOE_ENABLE_PULSEAUDIO OFF)
FetchContent_MakeAvailable(soundcoe)  # or gamecoe
```

#### Headless / autodetect modes
```bash
# Null backend only, no audio output (used by CI)
cmake -B build -DSOUNDCOE_ONLY_NULL_BACKEND=ON
ALSOFT_DRIVERS=null ./build/tests/soundcoe_tests
```
`ALSOFT_DRIVERS=null` is needed because [OpenAL-Soft](https://github.com/kcat/openal-soft) skips the null backend
by default. \
`SOUNDCOE_AUTODETECT_BACKENDS=ON` lets [OpenAL-Soft](https://github.com/kcat/openal-soft) pick whatever backends
it finds. \
The two options cannot both be ON.

## Memory Management

- The singleton is constructed on first use. \
  Call `initialize()` before anything else. \
  Before it, `play_*`, `fade_in_*`, `load_scene`, `unload_scene` and the listener setters return `not_initialized`,
  the `load_scene_async` future holds it,
  and calls that take a handle (`pause_sound`, `is_sound_playing`, ...) return `invalid_handle`.
- Cleanup is explicit through `shutdown()`.
- Source pools are pre-created, so playback does not create sources. \
  Files are decoded at runtime on a cache miss.
- Only the source pool is fixed in size, buffer memory is unbounded unless a cache limit is set.
- When a new file doesn't fit the cache limit, files that aren't in use are evicted, the one used longest ago first.
- A file is in use while a handle refers to it, a finished sound included until it is stopped or its source is reused.
- A file that still doesn't fit evicts nothing. \
  `play_*` and `fade_in_*` return `resource_exhausted`, a scene load logs and skips it.
- While you switch scenes, both are loaded, so a cache limit has to fit both and `general/`. \
  Otherwise files that aren't in use are evicted, and a file that still doesn't fit is skipped.
- Only `unload_scene` removes a file that is in use. \
  It stops what plays from it.
- An `unload_scene` during a load of the same scene also ends that load, so none of its files stay cached. \
  The load still succeeds.

## Error Handling

Logging goes through [logcoe](https://github.com/nircoe/logcoe) (`SOUNDCOE_LOGGING`, off by default). \
soundcoe has its own logger, tagged `soundcoe`, that writes to the console only. \
Its level is the one passed to `initialize()`, `warning` by default. \
`set_log_level()` changes it until `shutdown()`. \
Nothing is logged before `initialize()`, after `shutdown()` or after a failed `initialize()`, apart from that call's
own errors. \
Messages are prefixed `Class::method`. \
OpenAL and ALC errors name the failed call instead, and decoder errors name the file.

Fallible functions return `std::expected<T, error>`. \
`error_handler::make_error` is the only place an error is created, and it logs once at that point. \
Propagating an error never logs it again. \
The library throws no exceptions.
