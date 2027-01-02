#pragma once

#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <chrono>
#include <cstddef>
#include <deque>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace soundcoe
{
    namespace internal
    {
        struct source_allocation
        {
            std::chrono::steady_clock::time_point m_allocated_time;
            sound_source m_source;
            sound_priority m_priority = sound_priority::medium;
            bool m_active = false;
        };

        // Not thread-safe. Only sound_manager uses it.
        class resource_manager
        {
            std::optional<audio_context> m_audio_context;
            std::size_t m_max_sources = 64;

            std::vector<source_allocation> m_source_pool;
            std::deque<std::size_t> m_free_source_indices;

            std::unordered_map<std::string, sound_buffer> m_buffers;

            bool m_initialized = false;

            [[nodiscard]] std::expected<void, error> create_source_pool();
            [[nodiscard]] bool find_source_to_replace(sound_priority new_priority, std::size_t &replace_index);

        public:
            resource_manager();
            ~resource_manager();

            [[nodiscard]] std::expected<void, error> initialize(std::size_t max_sources = 64);
            void shutdown();
            [[nodiscard]] bool is_initialized() const;

            [[nodiscard]] std::expected<void, error> upload_buffer(const std::string &key,
                                                                   const audio_data &audio_data_);
            // Also frees the sources that use the buffer. An unknown key does nothing.
            void unload_buffer(const std::string &key);

            [[nodiscard]] std::expected<std::reference_wrapper<sound_source>, error> acquire_source(
                std::size_t &pool_index, sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<std::reference_wrapper<sound_buffer>, error> get_buffer(const std::string &key);
            void release_source(std::reference_wrapper<sound_source> source);

            [[nodiscard]] std::size_t get_active_source_count() const;
            [[nodiscard]] std::size_t get_total_source_count() const;
            [[nodiscard]] std::size_t get_buffer_count() const;

            [[nodiscard]] std::optional<std::reference_wrapper<source_allocation>> get_source_allocation(
                std::size_t index);
        };
    } // namespace internal
} // namespace soundcoe
