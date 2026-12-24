#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <expected>
#include <string>

[[nodiscard]] inline std::expected<void, soundcoe::error> load_file(soundcoe::internal::sound_buffer &buffer,
                                                                    const std::string &filename)
{
    auto data = soundcoe::internal::audio_data::load_from_file(filename);
    if (!data) return std::unexpected(data.error());
    return buffer.load(filename, *data);
}
