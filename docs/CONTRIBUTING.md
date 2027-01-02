# Contributing to soundcoe

## Quick Start

```bash
# Build with tests
cmake -B build -DSOUNDCOE_BUILD_TESTS=ON
cmake --build build

# Run tests
./build/tests/soundcoe_tests
./build/tests/soundcoe_tests --suite=SoundManagerTests
./build/tests/soundcoe_tests --test=SoundManagerTests.FadeIn
```

## Project Structure

```
soundcoe/
├── .clang-format                   # Formatting rules
├── include/
│   ├── soundcoe.hpp                # Public black box API
│   └── soundcoe/
│       ├── core/                   # audio_context, error, error_handler, task_thread, types
│       ├── resources/              # audio_data, cache_index, resource_manager, sound_buffer, sound_source
│       ├── utils/                  # Math and path utilities
│       └── playback/               # audio_frontend, sound_manager
├── src/                            # Implementation files and internal headers (al_call, fail_point, logger)
├── cmake/                          # Modular CMake configuration (openal_soft.cmake, etc.)
├── external/                       # Third-party libraries (dr_libs, stb)
├── tests/                          # Tests, mirroring include/soundcoe/, plus the web runner in web/
└── docs/                           # Documentation
```

## Continuous Integration

- CI runs on pushes and pull requests to main (drafts are skipped). \
  All builds are Release except the coverage job, which is Debug.
- Linux builds with GCC and Clang, Windows with MSVC and MinGW, macOS with Clang.
- The Linux GCC job builds with `-DSOUNDCOE_LOGGING=OFF`, the Linux Clang and coverage jobs with it `ON`.
- Linux and Windows run the full suite headlessly with `-DSOUNDCOE_ONLY_NULL_BACKEND=ON` and `ALSOFT_DRIVERS=null`,
  because [OpenAL-Soft](https://github.com/kcat/openal-soft) skips the null backend by default.
- macOS uses real CoreAudio.
- The Linux Clang job builds with libc++ (installed in `ci-linux.yml`), because libstdc++'s `<expected>` is incompatible
  with Clang.
- A Format Check job (Linux) runs `clang-format --dry-run -Werror` on every tracked `.cpp`/`.hpp`.
- A Coverage job (Linux GCC) reports test coverage, see below.
- Web builds on Linux, Windows and macOS hosts. \
  Only the Linux job builds the tests and runs them in headless Chrome.

The null backend has no audible output, so verify playback locally.

### Web Tests

The web build has no threads, so tests and test blocks that need them are skipped on web. \
So are blocks that wait for a sound to end by itself, because
[Emscripten](https://github.com/emscripten-core/emscripten) notices that only when the page is idle. \
Names over the filesystem limit fail differently there, so those checks are skipped too. \
A test that waits for audio has to call `update()` on web.

To run them you need [Emscripten](https://github.com/emscripten-core/emscripten) 7.0.5, Node, Ninja and Chrome:

```bash
emcmake cmake -B build-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DSOUNDCOE_BUILD_TESTS=ON
cmake --build build-web
node tests/web/run.js build-web/tests 120 google-chrome
```

The arguments are the build's test directory, a timeout in seconds and the Chrome to run. \
Add `--suite=NAME` or `--test=SUITE.TEST` to run a part of the tests.

### Coverage

The Linux coverage job builds with GCC Debug and `--coverage`, runs `soundcoe_tests` on the null backend, and reports
with [gcovr](https://github.com/gcovr/gcovr). \
It covers `src/` and `include/` only. \
The job fails below a floor: lines 97%, functions 99%, branches 91%. \
The floor sits just under the current numbers and can be raised later.

- The job summary has a per-file table of line, function and branch coverage.
- The full HTML report is one file with per-line detail and opens in the browser.
- On PRs from this repo, a comment shows the totals and links the report. \
  It updates in place on each push. \
  PRs from forks and from Dependabot get no comment, their token is read-only.

Check that the lines you add or change are covered by your tests, or say why not in the PR.

## Making Changes

### Code Style
- Formatting follows `.clang-format`. \
  CI checks it, and `git clang-format` formats your changed lines before you push.
- Follow existing naming conventions:
  - File names: `snake_case`
  - Classes/structs/enums (types and enumerators): `snake_case`
  - Functions/locals/parameters: `snake_case`
  - Members: `m_snake_case`
  - Statics: `s_snake_case`
  - Globals: `g_snake_case`

  Sometimes a parameter's natural name collides with its own type name under this all-snake_case
  scheme, like a `vec3` parameter that would naturally be called `vec3`. \
  In that case, add a
  trailing underscore to the parameter name (`vec3_`), never a leading one (those are reserved for
  the compiler) and never an `m_`/`s_`/`g_` prefix (those already mean something else).
- Keep lines up to 120 characters

### Error Handling
- `error_handler::make_error(code, message)` is the only place an error is created. \
  It logs once and returns an `error`
- Pass an error up with `return std::unexpected(r.error());`, never log it again
- Operations that succeed or fail return `std::expected<void, error>`, functions that produce a value return
  `std::expected<T, error>`
- Every function returning `std::expected` or `error` is `[[nodiscard]]`. \
  To drop an already-logged failure on purpose,
  write `static_cast<void>(expr);`
- Plain getters and cheap queries return plain values, not `std::expected`
- Never throw in `src/`. \
  Catch only where the standard library reports a failure no other way

Tests assert the code:
```cpp
auto r = f();
ASSERT_FALSE(r);
EXPECT_EQ(r.error().code, error_code::invalid_handle);
```

### Includes
- Include what you use, and no unused includes
- A `.cpp` relies only on the direct includes of its own header, not on what that header pulls in
- Order: own header, project, other coe and third-party, standard library, guarded optional includes last

### Testing Guidelines
- Tests mirror the header layout: `tests/<dir>/<name>_tests.cpp` for `include/soundcoe/<dir>/<name>.hpp`, or for
  `src/<dir>/<name>.hpp` when the header is internal
- Describe a new fixture with `TESTCOE_DESCRIBE_SUITE` in its test file, `--help` shows it
- `SoundManagerTests` drive `sound_manager` directly, with no audio thread. \
  Fail point tests of playback belong there,
  because a running audio thread also makes OpenAL calls, so "fail call N" would be random
- Every OpenAL and ALC call goes through `al_call`, `alc_call` or `alc_current_context` (`src/core/al_call.hpp`). \
  The name passed to it is the error text and the fail point, so it must be unique
- To test a failure, arm the call's fail point (`src/core/fail_point.hpp`). \
  It skips the real call and returns an error. \
  Fail points exist only when `SOUNDCOE_BUILD_TESTS=ON`
- In a test, arm a point with `fail_point_guard` from `tests/utils/test_fail_points.hpp`. \
  It fails the nth call to that
  point once and disarms on scope exit
- A new call needs a test of its failure. \
  `is_armed(point)` turns false once the call was reached, for cleanup calls that leave nothing else to check
- A test that skips a buffer delete frees the buffer itself, because web keeps buffers after the device closes
- To act in the middle of a decode, give `audio_frontend` its own decode function. \
  That constructor exists only in test builds too

### Commit Messages

PR title uses the commit format below, it becomes the squashed commit message. \
Update ARCHITECTURE.md for internal changes. \
README.md describes the latest release, so user-facing changes go in README.next.md (copy README.md if it is missing).

Format:
```
[Category]: Brief description

- Add/Implement specific feature 1
- Add/Implement specific feature 2
- Add tests for the new behavior
```

Style rules:
- Header: `[Category]: Action description`
- Categories, for example: API, Build, Feature, Docs, Production, Fix, CI, Core, Syntax. \
  Use a new one if none fits
- Action verbs: "Add", "Implement", "Fix", "Update", "Remove"
- Bullet points: Group related features, start with action verbs

Examples:
```
[Core]: Initialize audio system foundation (#1)
[Core]: Implement resource management and utilities (#2)
[Core]: Implement sound manager and public API (#3)
[CI]: Add GitHub Actions workflow for automated build and testing (#4)
[API]: Fix static function definitions in soundcoe.cpp (#6)
[Production]: Make soundcoe production-ready for external projects (#8)
```

## Thread Safety Guidelines

- A new public function goes in `include/soundcoe.hpp` and forwards to `audio_frontend`. \
  Fallible functions return `std::expected<..., error>`.
- `audio_frontend` checks arguments and answers from its own tables, then posts the OpenAL work as a command.
- Only commands and the step touch `sound_manager`. \
  It and the classes under it have no mutex.
- Never hold the state mutex during a decode, a directory scan, a wait or an OpenAL call.
- Lock order: lifecycle mutex, loader thread's run mutex, audio thread's run mutex, state mutex, either thread's queue
  mutex.
- A posted command must not call `run_and_wait()`, `run_pending()` or `stop()` on its own `task_thread`.
