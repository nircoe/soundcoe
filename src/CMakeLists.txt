set(sources
    core/audio_context.cpp
    core/error_handler.cpp
    core/fail_point.cpp
    core/task_thread.cpp
    resources/audio_data.cpp
    resources/cache_index.cpp
    resources/sound_buffer.cpp
    resources/sound_source.cpp
    resources/resource_manager.cpp
    playback/audio_frontend.cpp
    playback/sound_manager.cpp
    utils/math.cpp
    utils/paths.cpp
    soundcoe.cpp
)

add_library(soundcoe STATIC ${sources})

soundcoe_enable_strict_warnings(soundcoe)

target_include_directories(soundcoe
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    target_link_libraries(soundcoe
        PUBLIC
            soundcoe_headers
            Threads::Threads
        PRIVATE
            $<$<BOOL:${SOUNDCOE_LOGGING}>:logcoe>
            stb_vorbis
            dr_libs
    )
    target_link_options(soundcoe INTERFACE -lopenal)
else()
    target_link_libraries(soundcoe
        PUBLIC
            soundcoe_headers
            Threads::Threads
        PRIVATE
            OpenAL
            $<$<BOOL:${SOUNDCOE_LOGGING}>:logcoe>
            stb_vorbis
            dr_libs
    )
endif()

if(MINGW)
    target_link_options(soundcoe INTERFACE -static-libgcc -static-libstdc++ -static)
endif()
