soundcoe_ignore_external_warnings(gtest)
soundcoe_ignore_external_warnings(gtest_main)
soundcoe_ignore_external_warnings(gmock)
soundcoe_ignore_external_warnings(gmock_main)

add_executable(soundcoe_tests
    main.cpp
    soundcoe_tests.cpp
    core/al_call_tests.cpp
    core/audio_context_tests.cpp
    core/error_handler_tests.cpp
    core/error_tests.cpp
    core/fail_point_tests.cpp
    core/task_thread_tests.cpp
    core/types_tests.cpp
    resources/audio_data_tests.cpp
    resources/cache_index_tests.cpp
    resources/resource_manager_tests.cpp
    resources/sound_buffer_tests.cpp
    resources/sound_source_tests.cpp
    playback/audio_frontend_tests.cpp
    playback/sound_manager_tests.cpp
    utils/math_tests.cpp
)

target_link_libraries(soundcoe_tests
    PRIVATE
        soundcoe
        testcoe
)

if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    # Emscripten 3.1.57 hides std::jthread without this flag
    target_compile_options(soundcoe_tests PRIVATE -fexperimental-library)
    target_link_options(soundcoe_tests
        PRIVATE
            -fexperimental-library
            -sEXIT_RUNTIME
            -sALLOW_MEMORY_GROWTH
    )
else()
    target_link_libraries(soundcoe_tests PRIVATE OpenAL)
endif()

target_include_directories(soundcoe_tests
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${PROJECT_SOURCE_DIR}/src
)

soundcoe_enable_strict_warnings(soundcoe_tests)

if(WIN32)
    add_custom_command(TARGET soundcoe_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                -t $<TARGET_FILE_DIR:soundcoe_tests>
                $<TARGET_RUNTIME_DLLS:soundcoe_tests>
        COMMAND_EXPAND_LISTS)
endif()
