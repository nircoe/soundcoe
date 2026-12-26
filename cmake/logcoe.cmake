function(soundcoe_fetch_logcoe)
    if(NOT SOUNDCOE_LOGGING)
        message(STATUS "[soundcoe] logcoe disabled")
        message(STATUS "[soundcoe] To enable: \"set(SOUNDCOE_LOGGING ON)\" before fetching soundcoe")
        return()
    endif()

    message(STATUS "[soundcoe] Using logcoe for logging")
    message(STATUS "[soundcoe] To disable: \"set(SOUNDCOE_LOGGING OFF)\" before fetching soundcoe")

    if(TARGET logcoe)
        message(STATUS "[soundcoe] logcoe already available, skipping fetch")
        return()
    endif()

    message(STATUS "[soundcoe] Fetching logcoe from source...")

    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()

    FetchContent_Declare(
        logcoe
        URL https://github.com/nircoe/logcoe/archive/refs/tags/v0.1.1.tar.gz
        URL_HASH SHA256=03401971fa4f0dc23a2d4f780eaa89844da62206e5d0e27f6c89ceb31208e200
    )
    FetchContent_MakeAvailable(logcoe)
    soundcoe_ignore_external_warnings(logcoe)
endfunction()
