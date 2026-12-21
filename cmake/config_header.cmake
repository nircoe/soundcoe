function(soundcoe_generate_config_header)
    set(SOUNDCOE_CONFIG_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/config")
    set(SOUNDCOE_CONFIG_DIR ${SOUNDCOE_CONFIG_DIR} PARENT_SCOPE)

    file(MAKE_DIRECTORY ${SOUNDCOE_CONFIG_DIR})

    if(SOUNDCOE_BUILD_TESTS)
        set(SOUNDCOE_FAIL_POINTS 1)
    else()
        set(SOUNDCOE_FAIL_POINTS 0)
    endif()

    configure_file(
        ${SOUNDCOE_SOURCE_ROOT_DIR}/cmake/soundcoe_config.hpp.in
        ${SOUNDCOE_CONFIG_DIR}/soundcoe_config.hpp
        @ONLY
    )
endfunction()
