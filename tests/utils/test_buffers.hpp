#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <AL/al.h>
#include <expected>
#include <string>
#include <vector>

[[nodiscard]] inline std::expected<void, soundcoe::error> load_file(soundcoe::internal::sound_buffer &buffer,
                                                                    const std::string &filename)
{
    auto data = soundcoe::internal::audio_data::load_from_file(filename);
    if (!data) return std::unexpected(data.error());
    return buffer.load(filename, *data);
}

// Relies on OpenAL-Soft giving buffers small ids.
[[nodiscard]] inline std::vector<ALuint> live_buffers()
{
    std::vector<ALuint> buffers;
    for (ALuint id = 1; id <= 256; ++id)
        if (alIsBuffer(id)) buffers.push_back(id);
    return buffers;
}
