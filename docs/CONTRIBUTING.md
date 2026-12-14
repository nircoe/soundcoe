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
│       ├── core/                   # audio_context, error, error_handler, types
│       ├── resources/              # resource_manager, sound_buffer, sound_source
│       ├── utils/                  # Math utilities
│       └── playback/               # sound_manager singleton
├── src/                            # Implementation files
├── cmake/                          # Modular CMake configuration (openal_soft.cmake, etc.)
├── external/                       # Third-party libraries (dr_libs, stb)
├── tests/                          # Tests, mirroring the include/soundcoe/ layout
└── docs/                           # Documentation
```

## Continuous Integration

- CI runs on pushes and pull requests to main (drafts are skipped).
  All builds are Release except the coverage job, which is Debug.
- Linux builds with GCC and Clang, Windows with MSVC and MinGW, macOS with Clang.
- Linux and Windows run the full suite headlessly with `-DSOUNDCOE_ONLY_NULL_BACKEND=ON` and `ALSOFT_DRIVERS=null`,
  because OpenAL-Soft skips the null backend by default.
- macOS uses real CoreAudio.
- The Linux Clang job builds with libc++ (installed in `ci-linux.yml`), because libstdc++'s `<expected>` is incompatible
  with Clang.
- A Format check job (Linux) runs `clang-format --dry-run -Werror` on every tracked `.cpp`/`.hpp`.
- A Coverage job (Linux GCC) reports test coverage, see below.
- Web is build-only. Tests are not built (they link the `OpenAL` target, which Emscripten does not have).

The null backend has no audible output, so verify playback locally.

### Coverage

The Linux coverage job builds with GCC Debug and `--coverage`, runs `soundcoe_tests` on the null backend, and reports
with `gcovr`. It covers `src/` and `include/` only. The job fails below a floor: lines 74%, functions 70%, branches 62%.
The floor sits just under the numbers from the first run and can be raised later.

- The job summary has a per-file table of line, function and branch coverage.
- The full HTML report is one file with per-line detail and opens in the browser.
- On PRs from this repo, a comment shows the totals and links the report. It updates in place on each push.
  PRs from forks and from Dependabot get no comment, their token is read-only.

Check that the lines you add or change are covered by your tests, or say why not in the PR.

## Making Changes

### Code Style
- Formatting follows `.clang-format`. CI checks it, and `git clang-format` formats your changed lines before you push
- Follow existing naming conventions:
  - File names: `snake_case`
  - Classes/structs/enums (types and enumerators): `snake_case`
  - Functions/locals/parameters: `snake_case`
  - Members: `m_snake_case`
  - Statics: `s_snake_case`
  - Globals: `g_snake_case`

  Sometimes a parameter's natural name collides with its own type name under this all-snake_case
  scheme, like a `vec3` parameter that would naturally be called `vec3`. In that case, add a
  trailing underscore to the parameter name (`vec3_`), never a leading one (those are reserved for
  the compiler) and never an `m_`/`s_`/`g_` prefix (those already mean something else).
- Keep lines up to 120 characters

### Error Handling
- `error_handler::make_error(code, message)` is the only place an error is created. It logs once and returns an `error`
- Pass an error up with `return std::unexpected(r.error());`, never log it again
- Operations that succeed or fail return `std::expected<void, error>`, functions that produce a value return
  `std::expected<T, error>`
- Every function returning `std::expected` or `error` is `[[nodiscard]]`. To drop an already-logged failure on purpose,
  write `static_cast<void>(expr);`
- Plain getters and cheap queries return plain values, not `std::expected`
- No exceptions in `src/`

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
- Tests mirror the header layout: `tests/<dir>/<name>_tests.cpp` for `include/soundcoe/<dir>/<name>.hpp`
- Ensure thread safety tests pass for concurrent operations

### Commit Messages

PR title uses the commit format below, it becomes the squashed commit message.

Format:
```
[Category]: Brief description

- Add/Implement specific feature 1
- Add/Implement specific feature 2
- Add tests for the new behavior
```

Style rules:
- Header: `[Category]: Action description`
- Categories, for example: API, Build, Feature, Docs, Production, Fix, CI, Core, Syntax. Use a new one if none fits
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

## Adding New Features

1. Add to public API: Update `include/soundcoe.hpp` with a free function forwarding to the internal layer.
   Fallible functions return `std::expected<..., error>`
2. Implement internally: Add to appropriate layer (Core/Resources/Playback) with thread safety
3. Add tests: Include functional and thread safety tests
4. Update docs: Update README.md for user-facing changes and ARCHITECTURE.md for internal changes

## Thread Safety Guidelines

When modifying soundcoe:

1. Lock the class mutex in every public method that touches shared state.
2. Keep the lock nesting direction: sound_manager, then resource_manager, then audio_context. Never call back up.
