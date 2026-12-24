#include <soundcoe/resources/resource_manager.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe_config.hpp>
#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

#if SOUNDCOE_USE_LOGCOE
    #include <logcoe.hpp>
#endif

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            [[nodiscard]] std::unexpected<error> not_initialized(const std::string &method)
            {
                return std::unexpected(error_handler::make_error(
                    error_code::not_initialized,
                    std::format("resource_manager::{}: resource_manager is not initialized", method)));
            }
        } // namespace

        resource_manager::resource_manager() : m_audio_context(), m_source_pool(), m_free_source_indices(), m_buffers()
        {
        }

        resource_manager::~resource_manager()
        {
            shutdown();
        }

        std::expected<void, error> resource_manager::initialize(std::size_t max_sources)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_initialized)
            {
                logcoe::info("resource_manager::initialize: resource_manager is already initialized");
                return {};
            }

            if (auto r = m_audio_context.initialize(); !r) return r;

            m_max_sources = max_sources;

            create_source_pool();

            m_initialized = true;
            logcoe::info("resource_manager::initialize: resource_manager initialized successfully");
            return {};
        }

        void resource_manager::shutdown()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (!m_initialized) return;

            m_source_pool.clear();
            m_buffers.clear();
            m_free_source_indices.clear();

            if (auto r = m_audio_context.shutdown(); !r)
                logcoe::warning("resource_manager::shutdown: Failed to shutdown the audio_context: " +
                                r.error().message);

            m_initialized = false;
        }

        bool resource_manager::is_initialized() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_initialized;
        }

        std::expected<std::reference_wrapper<sound_source>, error> resource_manager::acquire_source(
            std::size_t &pool_index, sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_initialized) return not_initialized("acquire_source");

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

            if (entry.m_source.get() == nullptr)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state, "resource_manager::acquire_source: Source in the pool is null"));

            pool_index = index;
            return std::ref(*(entry.m_source));
        }

        std::expected<void, error> resource_manager::upload_buffer(const std::string &key,
                                                                   const audio_data &audio_data_)
        {
            std::scoped_lock lock(m_mutex);
            if (!m_initialized) return not_initialized("upload_buffer");

            auto buffer = std::make_unique<sound_buffer>();
            if (auto r = buffer->load(key, audio_data_); !r) return r;

            m_buffers[key] = std::move(buffer);
            return {};
        }

        void resource_manager::unload_buffer(const std::string &key)
        {
            std::scoped_lock lock(m_mutex);
            auto it = m_buffers.find(key);
            if (it == m_buffers.end()) return;

            auto buffer_id = it->second->get_buffer_id();
            for (std::size_t i = 0; i < m_source_pool.size(); ++i)
            {
                auto &allocation = m_source_pool[i];
                if (!allocation.m_active || allocation.m_source->get_buffer_id() != buffer_id) continue;

                if (auto r = allocation.m_source->detach_buffer(); !r)
                    logcoe::warning("resource_manager::unload_buffer: Failed to detach Buffer: " + r.error().message);

                allocation.m_active = false;
                m_free_source_indices.push_back(i);
            }

            m_buffers.erase(it);
        }

        std::expected<std::reference_wrapper<sound_buffer>, error> resource_manager::get_buffer(const std::string &key)
        {
            std::scoped_lock lock(m_mutex);
            if (!m_initialized) return not_initialized("get_buffer");

            auto it = m_buffers.find(key);
            if (it == m_buffers.end())
                return std::unexpected(error_handler::make_error(
                    error_code::file_not_found, "resource_manager::get_buffer: Buffer is not loaded: " + key));

            return std::ref(*(it->second));
        }

        void resource_manager::release_source(std::reference_wrapper<sound_source> source)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_initialized)
            {
                logcoe::error("resource_manager::release_source: resource_manager is not initialized");
                return;
            }

            for (std::size_t i = 0; i < m_source_pool.size(); ++i)
            {
                auto &allocation = m_source_pool[i];
                if (!allocation.m_active || allocation.m_source->get_source_id() != source.get().get_source_id())
                    continue;

                if (auto r = allocation.m_source->detach_buffer(); !r)
                    logcoe::warning("resource_manager::release_source: Failed to detach Buffer: " + r.error().message);

                allocation.m_active = false;
                m_free_source_indices.push_back(i);

                return;
            }

            logcoe::warning("resource_manager::release_source: This sound_source is not acquired");
        }

        std::size_t resource_manager::get_active_source_count() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_initialized)
            {
                logcoe::error("resource_manager::get_active_source_count: resource_manager is not initialized");
                return 0;
            }

            return m_source_pool.size() - m_free_source_indices.size();
        }

        std::size_t resource_manager::get_total_source_count() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_initialized)
            {
                logcoe::error("resource_manager::get_total_source_count: resource_manager is not initialized");
                return 0;
            }

            return m_source_pool.size();
        }

        std::size_t resource_manager::get_buffer_count() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_initialized)
            {
                logcoe::error("resource_manager::get_buffer_count: resource_manager is not initialized");
                return 0;
            }

            return m_buffers.size();
        }

        void resource_manager::create_source_pool()
        {
            m_source_pool.resize(m_max_sources);
            m_free_source_indices.clear();
            auto time = std::chrono::steady_clock::now();

            for (std::size_t index = 0; index < m_max_sources; ++index)
            {
                m_source_pool[index].m_source = std::make_unique<sound_source>();
                m_source_pool[index].m_priority = sound_priority::medium;
                m_source_pool[index].m_allocated_time = time;
                m_source_pool[index].m_active = false;
                m_free_source_indices.push_back(index);
            }
        }

        bool resource_manager::find_source_to_replace(sound_priority new_priority, std::size_t &replace_index)
        {
            if (m_source_pool.empty())
            {
                logcoe::warning("resource_manager::find_source_to_replace: Source Pool is empty");
                return false;
            }

            if (!m_free_source_indices.empty())
            {
                logcoe::warning("resource_manager::find_source_to_replace: There are free sources available");
                return false;
            }

            auto source_to_replace = std::find_if(m_source_pool.begin(), m_source_pool.end(), [](const auto &it)
            { return it.m_active && it.m_source->is_stopped(); });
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
                    logcoe::debug(
                        "resource_manager::find_source_to_replace: There is no lower priority source to replace with");
                    return false;
                }

                if (source_to_replace->m_active)
                {
                    if (auto r = source_to_replace->m_source->stop(); !r)
                        logcoe::warning(
                            "resource_manager::find_source_to_replace: Failed to stop the Source to replace: " +
                            r.error().message);
                    source_to_replace->m_active = false;
                }
            }

            replace_index = std::distance(m_source_pool.begin(), source_to_replace);
            logcoe::info("resource_manager::find_source_to_replace: Finished successfully");
            return true;
        }

        std::optional<std::reference_wrapper<source_allocation>> resource_manager::get_source_allocation(
            std::size_t index)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (index < m_source_pool.size()) return std::ref(m_source_pool[index]);
            return std::nullopt;
        }
    } // namespace internal
} // namespace soundcoe
