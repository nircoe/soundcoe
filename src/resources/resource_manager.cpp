#include <soundcoe/resources/resource_manager.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <core/logger.hpp>
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        resource_manager::resource_manager(audio_context context) : m_audio_context(std::move(context)) { }

        std::expected<resource_manager, error> resource_manager::create(std::size_t max_sources)
        {
            auto context = audio_context::create(max_sources);
            if (!context) return std::unexpected(context.error());
            resource_manager result(std::move(*context));

            if (auto r = result.create_source_pool(max_sources); !r) return std::unexpected(r.error());

            get_logger().info("resource_manager::create: resource_manager created successfully");
            return result;
        }

        std::expected<std::reference_wrapper<sound_source>, error> resource_manager::acquire_source(
            std::size_t &pool_index, sound_priority priority)
        {
            std::size_t index;
            if (m_free_source_indices.empty())
            {
                if (!find_source_to_replace(priority, index))
                    return std::unexpected(error_handler::make_error(
                        error_code::resource_exhausted,
                        "resource_manager::acquire_source: Could not find a Source to replace"));
            }
            else
            {
                index = m_free_source_indices.front();
                m_free_source_indices.pop_front();
            }

            auto &entry = m_source_pool[index];
            entry.m_priority = priority;
            entry.m_allocated_time = std::chrono::steady_clock::now();
            entry.m_active = true;

            pool_index = index;
            return std::ref(entry.m_source);
        }

        std::expected<void, error> resource_manager::upload_buffer(const std::string &key,
                                                                   const audio_data &audio_data_)
        {
            auto buffer = sound_buffer::create(key, audio_data_);
            if (!buffer) return std::unexpected(buffer.error());

            m_buffers.insert_or_assign(key, std::move(*buffer));
            return {};
        }

        void resource_manager::unload_buffer(const std::string &key)
        {
            auto it = m_buffers.find(key);
            if (it == m_buffers.end()) return;

            auto buffer_id = it->second.get_buffer_id();
            for (std::size_t i = 0; i < m_source_pool.size(); ++i)
            {
                auto &allocation = m_source_pool[i];
                auto &source = allocation.m_source;
                if (source.get_buffer_id() != buffer_id) continue;

                if (auto r = source.detach_buffer(); !r)
                    get_logger().warning("resource_manager::unload_buffer: Failed to detach Buffer: " +
                                         r.error().message);

                // A free source is already in the free list
                if (!allocation.m_active) continue;

                allocation.m_active = false;
                m_free_source_indices.push_back(i);
            }

            m_buffers.erase(it);
        }

        std::expected<std::reference_wrapper<sound_buffer>, error> resource_manager::get_buffer(const std::string &key)
        {
            auto it = m_buffers.find(key);
            if (it == m_buffers.end())
                return std::unexpected(error_handler::make_error(
                    error_code::file_not_found, "resource_manager::get_buffer: Buffer is not loaded: " + key));

            return std::ref(it->second);
        }

        void resource_manager::release_source(std::reference_wrapper<sound_source> source)
        {
            for (std::size_t i = 0; i < m_source_pool.size(); ++i)
            {
                auto &allocation = m_source_pool[i];
                if (!allocation.m_active || allocation.m_source.get_source_id() != source.get().get_source_id())
                    continue;

                if (auto r = allocation.m_source.detach_buffer(); !r)
                    get_logger().warning("resource_manager::release_source: Failed to detach Buffer: " +
                                         r.error().message);

                allocation.m_active = false;
                m_free_source_indices.push_back(i);

                return;
            }

            get_logger().warning("resource_manager::release_source: This sound_source is not acquired");
        }

        std::size_t resource_manager::get_active_source_count() const
        {
            return m_source_pool.size() - m_free_source_indices.size();
        }

        std::size_t resource_manager::get_total_source_count() const
        {
            return m_source_pool.size();
        }

        std::size_t resource_manager::get_buffer_count() const
        {
            return m_buffers.size();
        }

        std::expected<void, error> resource_manager::create_source_pool(std::size_t max_sources)
        {
            auto time = std::chrono::steady_clock::now();

            for (std::size_t index = 0; index < max_sources; ++index)
            {
                auto source = sound_source::create();
                if (!source)
                {
                    if (index == 0) return std::unexpected(source.error());

                    get_logger().warning(
                        std::format("resource_manager::create_source_pool: OpenAL granted {} of {} requested sources",
                                    index, max_sources));
                    break;
                }

                m_source_pool.emplace_back(source_allocation{time, std::move(*source)});
                m_free_source_indices.push_back(index);
            }

            return {};
        }

        bool resource_manager::find_source_to_replace(sound_priority new_priority, std::size_t &replace_index)
        {
            if (m_source_pool.empty())
            {
                get_logger().warning("resource_manager::find_source_to_replace: Source Pool is empty");
                return false;
            }

            if (!m_free_source_indices.empty())
            {
                get_logger().warning("resource_manager::find_source_to_replace: There are free sources available");
                return false;
            }

            auto source_to_replace = std::find_if(m_source_pool.begin(), m_source_pool.end(), [](const auto &it)
            { return it.m_active && it.m_source.is_stopped(); });
            if (source_to_replace == m_source_pool.end())
            {
                source_to_replace =
                    std::min_element(m_source_pool.begin(), m_source_pool.end(), [](const auto &a, const auto &b)
                {
                    if (a.m_priority != b.m_priority) return a.m_priority < b.m_priority;
                    return a.m_allocated_time < b.m_allocated_time;
                });

                if (source_to_replace->m_priority > new_priority)
                {
                    get_logger().debug(
                        "resource_manager::find_source_to_replace: There is no lower priority source to replace with");
                    return false;
                }

                if (source_to_replace->m_active)
                {
                    if (auto r = source_to_replace->m_source.stop(); !r)
                        get_logger().warning(
                            "resource_manager::find_source_to_replace: Failed to stop the Source to replace: " +
                            r.error().message);
                    source_to_replace->m_active = false;
                }
            }

            replace_index = std::distance(m_source_pool.begin(), source_to_replace);
            get_logger().info("resource_manager::find_source_to_replace: Finished successfully");
            return true;
        }

        std::optional<std::reference_wrapper<source_allocation>> resource_manager::get_source_allocation(
            std::size_t index)
        {
            if (index < m_source_pool.size()) return std::ref(m_source_pool[index]);
            return std::nullopt;
        }
    } // namespace internal
} // namespace soundcoe
