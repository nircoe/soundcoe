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

    FetchContent_Declare(
        logcoe
        URL https://github.com/nircoe/logcoe/archive/refs/tags/v0.2.0.tar.gz
        URL_HASH SHA256=9e4056ba2c24ddb7a28ff3fd70e3a93e00649171f558306c7def98c89b8a939a
    )
    FetchContent_MakeAvailable(logcoe)
    soundcoe_ignore_external_warnings(logcoe)
endfunction()
