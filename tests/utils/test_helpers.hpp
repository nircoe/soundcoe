#pragma once

#include <soundcoe/core/types.hpp>
#include <AL/al.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <thread>
#include <vector>

// A macro, so the skip returns from the test itself
#ifdef __EMSCRIPTEN__
    #define SKIP_WITHOUT_THREADS() GTEST_SKIP() << "Needs threads, web has none"
#else
    #define SKIP_WITHOUT_THREADS()
#endif

inline void expect_vec3_near(const soundcoe::vec3 &actual, const soundcoe::vec3 &expected)
{
    EXPECT_NEAR(actual.x, expected.x, 1e-5f);
    EXPECT_NEAR(actual.y, expected.y, 1e-5f);
    EXPECT_NEAR(actual.z, expected.z, 1e-5f);
}

// Gives up after 5 seconds, so a broken thread fails the test instead of hanging it. It never calls update(), so a
// test that waits for audio only passes when the audio thread does the work.
template <typename condition> [[nodiscard]] bool wait_until(condition &&is_met)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!is_met())
    {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// Relies on OpenAL-Soft giving sources small ids.
[[nodiscard]] inline std::vector<ALuint> sources_in_state(std::initializer_list<ALint> states)
{
    std::vector<ALuint> sources;
    for (ALuint id = 1; id <= 256; ++id)
    {
        if (!alIsSource(id)) continue;

        ALint state = 0;
        alGetSourcei(id, AL_SOURCE_STATE, &state);
        if (std::ranges::find(states, state) != states.end()) sources.push_back(id);
    }
    return sources;
}
