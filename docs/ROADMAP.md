# soundcoe Roadmap

## Implemented Features

- WAV, OGG and MP3 support
- Scene-based audio management with directory organization
- 3D spatial audio with listener and source position and velocity
- Fade effects (fade in/out/to-volume) with real-time processing
- Resource management with pooling, priority allocation, handle-based cleanup and caching
- Cross-platform support (Windows, Linux, macOS, WebAssembly/Emscripten) with OpenAL backend
- Typed error handling with `std::expected` and `error_code`
- Dedicated audio thread, so game threads don't wait on OpenAL (except on web)
- Async scene loading with `load_scene_async` (except on web)

## Future Plans

- Audio streaming: Large music files streamed to reduce memory usage
- Audio effects: Reverb, echo, filtering with real-time processing

## Versioning

soundcoe follows [Semantic Versioning](https://semver.org/) (SemVer).
