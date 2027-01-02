#include <soundcoe/playback/audio_frontend.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/utils/paths.hpp>
#include <core/logger.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            constexpr std::chrono::milliseconds STEP_PERIOD(10);

            [[nodiscard]] std::unexpected<error> make_unexpected(error_code code,
                                                                 std::string_view method,
                                                                 const std::string &message)
            {
                return std::unexpected(
                    error_handler::make_error(code, std::format("audio_frontend::{}: {}", method, message)));
            }

            [[nodiscard]] std::unexpected<error> not_initialized(std::string_view method)
            {
                return make_unexpected(error_code::not_initialized, method, "soundcoe is not initialized");
            }

            [[nodiscard]] std::unexpected<error> bad_duration(std::string_view method)
            {
                return make_unexpected(error_code::invalid_argument, method, "Fade duration must be positive");
            }

            [[nodiscard]] bool is_finite(const vec3 &value)
            {
                return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
            }

            [[nodiscard]] std::expected<void, error> accept_any(playback_entry &)
            {
                return {};
            }

            [[nodiscard]] std::expected<std::filesystem::path, error> find_audio_root(
                const std::filesystem::path &directory)
            {
                if (directory.empty())
                    return make_unexpected(error_code::invalid_argument, "initialize",
                                           "Audio root directory cannot be empty");

                std::filesystem::path joined = directory;
                if (directory.is_relative())
                {
                    auto executable = executable_directory();
                    if (!executable) return std::unexpected(executable.error());
                    joined = *executable / directory;
                }

                std::error_code ec;
                auto audio_root = std::filesystem::absolute(joined, ec);
                if (ec)
                    return std::unexpected(
                        error_handler::make_filesystem_error("audio_frontend::initialize", path_text(joined), ec));
                audio_root = audio_root.lexically_normal();

                if (!std::filesystem::is_directory(audio_root, ec))
                    return make_unexpected(error_code::directory_not_found, "initialize",
                                           "Audio root directory does not exist or is not a directory: " +
                                               path_text(audio_root));
                // Cache keys start with the root
                if (!to_key(audio_root))
                    return make_unexpected(error_code::invalid_argument, "initialize",
                                           "Audio root directory is not valid Unicode: " + path_text(audio_root));
                return audio_root;
            }
        } // namespace

        std::size_t audio_frontend::post(std::function<void()> command)
        {
            const std::size_t number = ++m_last_command;
            m_task_thread.post([this, number, command = std::move(command)]()
            {
                command();
                m_last_run_command = number;
            });
            return number;
        }

        bool audio_frontend::is_file_in_use(const std::string &key) const
        {
            auto uses_file = [&key](const auto &item) { return item.second.m_key == key; };
            return std::ranges::any_of(m_sounds.m_entries, uses_file) ||
                   std::ranges::any_of(m_music.m_entries, uses_file);
        }

        std::expected<void, error> audio_frontend::cache_file(const std::string &key, audio_data data)
        {
            // The size is a signed 32-bit number, so a file over 2 GB wraps
            if (data.get_pcm_data_size() < 0)
                return make_unexpected(error_code::resource_exhausted, "cache_file", "File is too large: " + key);

            const std::size_t upload = ++m_last_upload;
            auto evicted = m_cache_index.insert(key, static_cast<std::size_t>(data.get_pcm_data_size()), upload,
                                                [this](const std::string &cached) { return is_file_in_use(cached); });
            if (!evicted) return std::unexpected(evicted.error());

            // Shared only because std::function needs a copyable lambda
            auto shared_data = std::make_shared<audio_data>(std::move(data));
            post([this, key, upload, shared_data = std::move(shared_data), evicted = std::move(*evicted)]()
            {
                for (const auto &evicted_key : evicted)
                    m_engine.unload_file(evicted_key);

                if (m_engine.upload_file(key, *shared_data)) return;

                std::scoped_lock lock(m_state_mutex);
                m_cache_index.remove_upload(key, upload);
            });
            return {};
        }

        std::expected<scene_load, error> audio_frontend::begin_scene_load(const std::string &scene_name,
                                                                          std::string_view method)
        {
            if (!m_initialized) return not_initialized(method);

            const std::size_t load = ++m_last_load;
            m_cache_index.begin_load(load, scene_name);
            return scene_load{m_cache_index.get_audio_root(), scene_name, method, m_session, load};
        }

        std::expected<void, error> audio_frontend::load_scene_files(const scene_load &load)
        {
            {
                std::scoped_lock lock(m_state_mutex);
                if (m_session != load.m_session) return not_initialized(load.m_method);
                if (!m_cache_index.is_load_running(load.m_load))
                {
                    get_logger().info(std::format("audio_frontend::{}: Scene was unloaded during the load: \"{}\"",
                                                  load.m_method, load.m_scene_name));
                    return {};
                }
                if (m_cache_index.is_scene_loaded(load.m_scene_name))
                {
                    m_cache_index.end_load(load.m_load);
                    get_logger().warning(std::format("audio_frontend::{}: Scene is already loaded: \"{}\"",
                                                     load.m_method, load.m_scene_name));
                    return {};
                }
            }

            auto keys = cache_index::scan_scene(load.m_audio_root, load.m_scene_name);
            if (!keys)
            {
                std::scoped_lock lock(m_state_mutex);
                m_cache_index.end_load(load.m_load);
                return std::unexpected(keys.error());
            }

            // One bad file doesn't fail the whole scene
            std::size_t failed_count = 0;
            for (const auto &key : *keys)
            {
                {
                    std::scoped_lock lock(m_state_mutex);
                    if (m_session != load.m_session) return not_initialized(load.m_method);
                    if (!m_cache_index.is_load_running(load.m_load)) break;
                    if (m_cache_index.contains(key)) continue;
                }

                auto data = decode_file(key);
                if (!data)
                {
                    ++failed_count;
                    continue;
                }

                const bool was_cached = run_locked([&]()
                {
                    // The session and the load are checked again at the top of the loop and after it
                    if (m_session != load.m_session || !m_cache_index.is_load_running(load.m_load) ||
                        m_cache_index.contains(key))
                        return false;
                    if (cache_file(key, std::move(*data))) return true;

                    ++failed_count;
                    return false;
                });
                // Decoding can outrun the uploads, and every waiting file holds its decoded audio in memory
                if (was_cached) m_task_thread.run_and_wait([]() { });
            }

            if (failed_count > 0)
                get_logger().warning(std::format("audio_frontend::{}: {} of {} files failed to load", load.m_method,
                                                 failed_count, keys->size()));

            std::scoped_lock lock(m_state_mutex);
            if (m_session != load.m_session) return not_initialized(load.m_method);
            if (!m_cache_index.is_load_running(load.m_load))
            {
                get_logger().info(std::format("audio_frontend::{}: Scene was unloaded during the load: \"{}\"",
                                              load.m_method, load.m_scene_name));
                return {};
            }

            m_cache_index.end_load(load.m_load);
            // Another thread may have loaded the same scene in the meantime
            if (!m_cache_index.is_scene_loaded(load.m_scene_name)) m_cache_index.add_scene(load.m_scene_name, *keys);
            return {};
        }

        void audio_frontend::stop_threads()
        {
            m_load_thread.stop();
            m_task_thread.stop();
        }

        std::expected<std::size_t, error> audio_frontend::play(playback_table &table,
                                                               const std::string &filename,
                                                               std::string_view method,
                                                               start_function start)
        {
            std::unique_lock lock(m_state_mutex);
            if (!m_initialized) return not_initialized(method);

            const std::size_t session = m_session;
            const std::string path = table.m_subdir + filename;
            std::string key;
            std::string decoded_key;
            std::optional<audio_data> decoded;
            while (true)
            {
                auto found = m_cache_index.find_file(path);
                if (!found) return std::unexpected(found.error());

                key = std::move(*found);
                if (m_cache_index.contains(key) || (decoded && decoded_key == key)) break;

                // The scenes can change while the lock is released, so the name is looked up again after the decode
                lock.unlock();
                auto data = decode_file(key);
                lock.lock();

                if (m_session != session) return not_initialized(method);
                if (!data) return std::unexpected(data.error());

                decoded = std::move(*data);
                decoded_key = key;
            }

            if (!m_cache_index.contains(key))
            {
                if (auto r = cache_file(key, std::move(*decoded)); !r) return std::unexpected(r.error());
            }
            m_cache_index.mark_used(key);

            const std::size_t handle = table.m_next_handle++;
            const std::size_t command = post([start = std::move(start), handle, key]() { start(handle, key); });
            table.m_entries.emplace(handle, playback_entry{key, command, sound_state::playing});

            lock.unlock();
            m_task_thread.run_pending();
            return handle;
        }

        std::expected<void, error> audio_frontend::control(playback_table &table,
                                                           std::size_t handle,
                                                           std::string_view method,
                                                           const check_function &check,
                                                           std::function<void()> command)
        {
            return run_locked([&]() -> std::expected<void, error>
            {
                auto it = table.m_entries.find(handle);
                if (it == table.m_entries.end())
                    return make_unexpected(error_code::invalid_handle, method, "Invalid handle");
                const sound_state old_state = it->second.m_state;
                if (auto r = check(it->second); !r) return r;

                const std::size_t number = post(std::move(command));
                // Other commands must not hold back publish(), or a sound that is moved every frame never shows its end
                if (it->second.m_state != old_state) it->second.m_last_command = number;
                return {};
            });
        }

        std::expected<void, error> audio_frontend::pause(playback_table &table,
                                                         std::size_t handle,
                                                         std::string_view method,
                                                         std::function<void()> command)
        {
            auto check = [](playback_entry &entry) -> std::expected<void, error>
            {
                // Pausing a sound that ended does nothing
                if (entry.m_state == sound_state::playing) entry.m_state = sound_state::paused;
                return {};
            };
            return control(table, handle, method, check, std::move(command));
        }

        std::expected<void, error> audio_frontend::resume(playback_table &table,
                                                          std::size_t handle,
                                                          std::string_view method,
                                                          std::function<void()> command)
        {
            auto check = [&method](playback_entry &entry) -> std::expected<void, error>
            {
                if (entry.m_state != sound_state::paused)
                    return make_unexpected(error_code::invalid_state, method, "Audio is not paused");

                entry.m_state = sound_state::playing;
                return {};
            };
            return control(table, handle, method, check, std::move(command));
        }

        std::expected<void, error> audio_frontend::stop(playback_table &table,
                                                        std::size_t handle,
                                                        std::string_view method,
                                                        std::function<void()> command)
        {
            return run_locked([&]() -> std::expected<void, error>
            {
                if (table.m_entries.erase(handle) == 0)
                    return make_unexpected(error_code::invalid_handle, method, "Invalid handle");

                post(std::move(command));
                return {};
            });
        }

        std::expected<void, error> audio_frontend::set_volume(playback_table &table,
                                                              std::size_t handle,
                                                              float volume,
                                                              std::string_view method,
                                                              std::function<void()> command)
        {
            auto check = [volume, &method](playback_entry &) -> std::expected<void, error>
            {
                if (volume < 0.0f)
                    return make_unexpected(error_code::invalid_argument, method, "Volume must be non-negative");
                return {};
            };
            return control(table, handle, method, check, std::move(command));
        }

        std::expected<void, error> audio_frontend::set_pitch(playback_table &table,
                                                             std::size_t handle,
                                                             float pitch,
                                                             std::string_view method,
                                                             std::function<void()> command)
        {
            auto check = [pitch, &method](playback_entry &) -> std::expected<void, error>
            {
                if (pitch <= 0.0f)
                    return make_unexpected(error_code::invalid_argument, method, "Pitch must be positive");
                return {};
            };
            return control(table, handle, method, check, std::move(command));
        }

        std::expected<void, error> audio_frontend::fade_to_volume(playback_table &table,
                                                                  std::size_t handle,
                                                                  float target_volume,
                                                                  float duration,
                                                                  std::string_view method,
                                                                  std::function<void()> command)
        {
            auto check = [target_volume, duration, &method](playback_entry &entry) -> std::expected<void, error>
            {
                if (duration <= 0.0f) return bad_duration(method);
                if (target_volume < 0.0f)
                    return make_unexpected(error_code::invalid_argument, method,
                                           "Fade target volume must be non-negative");
                if (entry.m_state != sound_state::playing)
                    return make_unexpected(error_code::invalid_state, method, "Cannot fade audio that is not playing");
                return {};
            };
            return control(table, handle, method, check, std::move(command));
        }

        std::expected<bool, error> audio_frontend::is_in_state(const playback_table &table,
                                                               std::size_t handle,
                                                               sound_state state,
                                                               std::string_view method)
        {
            std::scoped_lock lock(m_state_mutex);

            auto it = table.m_entries.find(handle);
            if (it == table.m_entries.end())
                return make_unexpected(error_code::invalid_handle, method, "Invalid handle");
            return it->second.m_state == state;
        }

        void audio_frontend::change_all(std::initializer_list<playback_table *> tables,
                                        sound_state from,
                                        sound_state to,
                                        std::function<void()> command)
        {
            run_locked([&]()
            {
                const std::size_t number = post(std::move(command));
                for (auto *table : tables)
                {
                    for (auto &[handle, entry] : table->m_entries)
                    {
                        if (entry.m_state != from) continue;

                        entry.m_state = to;
                        entry.m_last_command = number;
                    }
                }
            });
        }

        void audio_frontend::stop_all(std::initializer_list<playback_table *> tables, std::function<void()> command)
        {
            run_locked([&]()
            {
                for (auto *table : tables)
                    table->m_entries.clear();
                post(std::move(command));
            });
        }

        void audio_frontend::change_master(const std::function<void()> &store, std::function<void()> command)
        {
            run_locked([&]()
            {
                store();
                // initialize() posts the stored values itself
                if (m_initialized) post(std::move(command));
            });
        }

        std::expected<void, error> audio_frontend::change_listener(std::initializer_list<vec3> values,
                                                                   const std::function<void()> &store,
                                                                   std::string_view method,
                                                                   std::function<void()> command)
        {
            return run_locked([&]() -> std::expected<void, error>
            {
                if (!m_initialized) return not_initialized(method);
                if (!std::ranges::all_of(values, is_finite))
                    return make_unexpected(error_code::invalid_argument, method, "Listener values must be finite");

                store();
                post(std::move(command));
                return {};
            });
        }

        bool audio_frontend::step()
        {
            const bool active = m_engine.update();
            const playback_snapshot snapshot = m_engine.snapshot();

            std::scoped_lock lock(m_state_mutex);
            publish(m_sounds, snapshot.m_sounds);
            publish(m_music, snapshot.m_music);
            return active;
        }

        void audio_frontend::publish(playback_table &table, const std::unordered_map<std::size_t, sound_state> &states)
        {
            for (auto it = table.m_entries.begin(); it != table.m_entries.end();)
            {
                playback_entry &entry = it->second;
                // The snapshot is older than what the caller already set
                if (entry.m_last_command > m_last_run_command)
                {
                    ++it;
                    continue;
                }

                auto state = states.find(it->first);
                if (state == states.end())
                {
                    it = table.m_entries.erase(it);
                    continue;
                }

                entry.m_state = state->second;
                ++it;
            }
        }

        audio_frontend::audio_frontend(bool use_thread)
            : m_task_thread(STEP_PERIOD, [this]() { return step(); }),
              m_load_thread(STEP_PERIOD, []() { return false; }), m_use_thread(use_thread)
        {
        }

        audio_frontend::~audio_frontend()
        {
            shutdown();
        }

        std::expected<void, error> audio_frontend::initialize(const std::filesystem::path &audio_root_directory,
                                                              std::size_t max_sources,
                                                              std::size_t max_cache_size_mb,
                                                              const std::string &sound_subdir,
                                                              const std::string &music_subdir,
                                                              log_level level)
        {
            std::scoped_lock lifecycle_lock(m_lifecycle_mutex);

            if (is_initialized())
                return make_unexpected(error_code::already_initialized, "initialize",
                                       "Need to shutdown soundcoe before initialize it again");

            // Goes silent again if initialize() fails. Its errors are already logged by then
            struct log_guard
            {
                bool m_keep = false;

                ~log_guard()
                {
                    if (!m_keep) get_logger().set_log_level(to_logger_level(log_level::none));
                }
            } guard;
            get_logger().set_log_level(to_logger_level(level));

            if (!to_path(sound_subdir) || !to_path(music_subdir))
                return make_unexpected(error_code::invalid_argument, "initialize",
                                       "Subfolder names must be valid UTF-8");

            auto audio_root = find_audio_root(audio_root_directory);
            if (!audio_root) return std::unexpected(audio_root.error());

            if (m_use_thread)
            {
                // std::jthread can only report a failure by throwing, and nothing may be thrown out of initialize()
                try
                {
                    m_task_thread.start();
                    m_load_thread.start();
                }
                catch (const std::system_error &e)
                {
                    stop_threads();
                    return make_unexpected(error_code::resource_exhausted, "initialize",
                                           std::format("Failed to start a thread: {}", e.what()));
                }
            }

            std::expected<void, error> r;
            m_task_thread.run_and_wait([&]() { r = m_engine.initialize(max_sources); });
            if (!r)
            {
                stop_threads();
                return r;
            }

            std::error_code ec;
            const bool has_general = std::filesystem::is_directory(*audio_root / "general", ec);
            scene_load general{*audio_root, "general", "initialize", 0, 0};
            {
                std::scoped_lock lock(m_state_mutex);
                general.m_session = ++m_session;
                m_cache_index = cache_index(*audio_root, max_cache_size_mb * 1024 * 1024);
                m_sounds.m_subdir = sound_subdir + "/";
                m_music.m_subdir = music_subdir + "/";
                if (has_general)
                {
                    general.m_load = ++m_last_load;
                    m_cache_index.begin_load(general.m_load, general.m_scene_name);
                }
            }

            if (has_general)
                r = load_scene_files(general);
            else
                get_logger().warning("audio_frontend::initialize: There is no general audio subdirectory");
            if (!r)
            {
                {
                    std::scoped_lock lock(m_state_mutex);
                    ++m_session;
                    m_cache_index = cache_index();
                }
                m_task_thread.run_and_wait([this]() { m_engine.shutdown(); });
                stop_threads();
                return r;
            }

            run_locked([this]()
            {
                m_initialized = true;
                post([this, master = m_master]() { m_engine.set_master(master); });
            });
            get_logger().info("audio_frontend::initialize: soundcoe initialized successfully");
            guard.m_keep = true;
            return {};
        }

        void audio_frontend::shutdown()
        {
            std::scoped_lock lifecycle_lock(m_lifecycle_mutex);

            {
                std::scoped_lock lock(m_state_mutex);
                if (!m_initialized) return;

                m_initialized = false;
                ++m_session;
                // The handle counters keep rising, so an old handle never matches a new sound
                m_sounds.m_entries.clear();
                m_music.m_entries.clear();
                m_cache_index = cache_index();
                m_master = {};
                m_listener = {};
            }

            get_logger().info("audio_frontend::shutdown() called");
            m_task_thread.run_and_wait([this]() { m_engine.shutdown(); });
            stop_threads();
            get_logger().info("audio_frontend::shutdown() completed");
            get_logger().set_log_level(to_logger_level(log_level::none));
        }

        bool audio_frontend::is_initialized()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_initialized;
        }

        void audio_frontend::set_log_level(log_level level)
        {
            // Without this lock a shutdown() on another thread could finish first and logging would stay on
            std::scoped_lock lifecycle_lock(m_lifecycle_mutex);

            if (is_initialized()) get_logger().set_log_level(to_logger_level(level));
        }

        std::expected<void, error> audio_frontend::load_scene(const std::string &scene_name)
        {
            std::unique_lock lock(m_state_mutex);
            auto load = begin_scene_load(scene_name, "load_scene");
            lock.unlock();

            if (!load) return std::unexpected(load.error());
            return load_scene_files(*load);
        }

        std::future<std::expected<void, error>> audio_frontend::load_scene_async(const std::string &scene_name)
        {
            auto promise = std::make_shared<std::promise<std::expected<void, error>>>();
            auto result = promise->get_future();

            std::unique_lock lock(m_state_mutex);
            auto load = begin_scene_load(scene_name, "load_scene_async");
            lock.unlock();

            if (!load)
            {
                promise->set_value(std::unexpected(load.error()));
                return result;
            }

            m_load_thread.post([this, promise = std::move(promise), load = std::move(*load)]()
            { promise->set_value(load_scene_files(load)); });
            m_load_thread.run_pending();
            return result;
        }

        std::expected<void, error> audio_frontend::unload_scene(const std::string &scene_name)
        {
            return run_locked([&]() -> std::expected<void, error>
            {
                if (!m_initialized) return not_initialized("unload_scene");

                auto removed = m_cache_index.remove_scene(scene_name);
                auto was_removed = [&removed](const auto &item)
                { return std::ranges::find(removed, item.second.m_key) != removed.end(); };
                std::erase_if(m_sounds.m_entries, was_removed);
                std::erase_if(m_music.m_entries, was_removed);

                post([this, removed = std::move(removed)]()
                {
                    for (const auto &key : removed)
                        m_engine.unload_file(key);
                });
                return {};
            });
        }

        bool audio_frontend::is_scene_loaded(const std::string &scene_name)
        {
            std::scoped_lock lock(m_state_mutex);

            return m_cache_index.is_scene_loaded(scene_name);
        }

        void audio_frontend::update()
        {
            m_task_thread.run_pending();
        }

        std::expected<std::size_t, error> audio_frontend::play_sound(
            const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
        {
            return play(m_sounds, filename, "play_sound", [=, this](std::size_t handle, const std::string &key)
            { static_cast<void>(m_engine.play_sound(handle, key, volume, pitch, loop, priority)); });
        }

        std::expected<std::size_t, error> audio_frontend::play_sound3d(const std::string &filename,
                                                                       const vec3 &position,
                                                                       const vec3 &velocity,
                                                                       float volume,
                                                                       float pitch,
                                                                       bool loop,
                                                                       sound_priority priority)
        {
            return play(m_sounds, filename, "play_sound3d", [=, this](std::size_t handle, const std::string &key) {
                static_cast<void>(
                    m_engine.play_sound3d(handle, key, position, velocity, volume, pitch, loop, priority));
            });
        }

        std::expected<std::size_t, error> audio_frontend::play_music(
            const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
        {
            return play(m_music, filename, "play_music", [=, this](std::size_t handle, const std::string &key)
            { static_cast<void>(m_engine.play_music(handle, key, volume, pitch, loop, priority)); });
        }

        std::expected<void, error> audio_frontend::pause_sound(std::size_t handle)
        {
            return pause(m_sounds, handle, "pause_sound",
                         [this, handle]() { static_cast<void>(m_engine.pause_sound(handle)); });
        }

        std::expected<void, error> audio_frontend::pause_music(std::size_t handle)
        {
            return pause(m_music, handle, "pause_music",
                         [this, handle]() { static_cast<void>(m_engine.pause_music(handle)); });
        }

        void audio_frontend::pause_all_sounds()
        {
            change_all({&m_sounds}, sound_state::playing, sound_state::paused,
                       [this]() { m_engine.pause_all_sounds(); });
        }

        void audio_frontend::pause_all_music()
        {
            change_all({&m_music}, sound_state::playing, sound_state::paused, [this]() { m_engine.pause_all_music(); });
        }

        void audio_frontend::pause_all()
        {
            change_all({&m_sounds, &m_music}, sound_state::playing, sound_state::paused,
                       [this]() { m_engine.pause_all(); });
        }

        std::expected<void, error> audio_frontend::resume_sound(std::size_t handle)
        {
            return resume(m_sounds, handle, "resume_sound",
                          [this, handle]() { static_cast<void>(m_engine.resume_sound(handle)); });
        }

        std::expected<void, error> audio_frontend::resume_music(std::size_t handle)
        {
            return resume(m_music, handle, "resume_music",
                          [this, handle]() { static_cast<void>(m_engine.resume_music(handle)); });
        }

        void audio_frontend::resume_all_sounds()
        {
            change_all({&m_sounds}, sound_state::paused, sound_state::playing,
                       [this]() { m_engine.resume_all_sounds(); });
        }

        void audio_frontend::resume_all_music()
        {
            change_all({&m_music}, sound_state::paused, sound_state::playing,
                       [this]() { m_engine.resume_all_music(); });
        }

        void audio_frontend::resume_all()
        {
            change_all({&m_sounds, &m_music}, sound_state::paused, sound_state::playing,
                       [this]() { m_engine.resume_all(); });
        }

        std::expected<void, error> audio_frontend::stop_sound(std::size_t handle)
        {
            return stop(m_sounds, handle, "stop_sound",
                        [this, handle]() { static_cast<void>(m_engine.stop_sound(handle)); });
        }

        std::expected<void, error> audio_frontend::stop_music(std::size_t handle)
        {
            return stop(m_music, handle, "stop_music",
                        [this, handle]() { static_cast<void>(m_engine.stop_music(handle)); });
        }

        void audio_frontend::stop_all_sounds()
        {
            stop_all({&m_sounds}, [this]() { m_engine.stop_all_sounds(); });
        }

        void audio_frontend::stop_all_music()
        {
            stop_all({&m_music}, [this]() { m_engine.stop_all_music(); });
        }

        void audio_frontend::stop_all()
        {
            stop_all({&m_sounds, &m_music}, [this]() { m_engine.stop_all(); });
        }

        std::expected<void, error> audio_frontend::set_sound_volume(std::size_t handle, float volume)
        {
            return set_volume(m_sounds, handle, volume, "set_sound_volume", [this, handle, volume]()
            { static_cast<void>(m_engine.set_sound_volume(handle, volume)); });
        }

        std::expected<void, error> audio_frontend::set_music_volume(std::size_t handle, float volume)
        {
            return set_volume(m_music, handle, volume, "set_music_volume", [this, handle, volume]()
            { static_cast<void>(m_engine.set_music_volume(handle, volume)); });
        }

        std::expected<void, error> audio_frontend::set_sound_pitch(std::size_t handle, float pitch)
        {
            return set_pitch(m_sounds, handle, pitch, "set_sound_pitch",
                             [this, handle, pitch]() { static_cast<void>(m_engine.set_sound_pitch(handle, pitch)); });
        }

        std::expected<void, error> audio_frontend::set_music_pitch(std::size_t handle, float pitch)
        {
            return set_pitch(m_music, handle, pitch, "set_music_pitch",
                             [this, handle, pitch]() { static_cast<void>(m_engine.set_music_pitch(handle, pitch)); });
        }

        std::expected<void, error> audio_frontend::set_sound_position(std::size_t handle, const vec3 &position)
        {
            return control(m_sounds, handle, "set_sound_position", accept_any, [this, handle, position]()
            { static_cast<void>(m_engine.set_sound_position(handle, position)); });
        }

        std::expected<void, error> audio_frontend::set_sound_velocity(std::size_t handle, const vec3 &velocity)
        {
            return control(m_sounds, handle, "set_sound_velocity", accept_any, [this, handle, velocity]()
            { static_cast<void>(m_engine.set_sound_velocity(handle, velocity)); });
        }

        std::expected<bool, error> audio_frontend::is_sound_playing(std::size_t handle)
        {
            return is_in_state(m_sounds, handle, sound_state::playing, "is_sound_playing");
        }

        std::expected<bool, error> audio_frontend::is_music_playing(std::size_t handle)
        {
            return is_in_state(m_music, handle, sound_state::playing, "is_music_playing");
        }

        std::expected<bool, error> audio_frontend::is_sound_paused(std::size_t handle)
        {
            return is_in_state(m_sounds, handle, sound_state::paused, "is_sound_paused");
        }

        std::expected<bool, error> audio_frontend::is_music_paused(std::size_t handle)
        {
            return is_in_state(m_music, handle, sound_state::paused, "is_music_paused");
        }

        std::expected<bool, error> audio_frontend::is_sound_stopped(std::size_t handle)
        {
            return is_in_state(m_sounds, handle, sound_state::stopped, "is_sound_stopped");
        }

        std::expected<bool, error> audio_frontend::is_music_stopped(std::size_t handle)
        {
            return is_in_state(m_music, handle, sound_state::stopped, "is_music_stopped");
        }

        std::size_t audio_frontend::get_active_sounds_count()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_sounds.m_entries.size();
        }

        std::size_t audio_frontend::get_active_music_count()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_music.m_entries.size();
        }

        std::expected<std::size_t, error> audio_frontend::fade_in_sound(
            const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
        {
            if (duration <= 0.0f) return bad_duration("fade_in_sound");

            return play(m_sounds, filename, "fade_in_sound", [=, this](std::size_t handle, const std::string &key)
            { static_cast<void>(m_engine.fade_in_sound(handle, key, duration, volume, pitch, loop, priority)); });
        }

        std::expected<std::size_t, error> audio_frontend::fade_in_music(
            const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
        {
            if (duration <= 0.0f) return bad_duration("fade_in_music");

            return play(m_music, filename, "fade_in_music", [=, this](std::size_t handle, const std::string &key)
            { static_cast<void>(m_engine.fade_in_music(handle, key, duration, volume, pitch, loop, priority)); });
        }

        std::expected<void, error> audio_frontend::fade_out_sound(std::size_t handle, float duration)
        {
            return fade_to_volume(m_sounds, handle, 0.0f, duration, "fade_out_sound", [this, handle, duration]()
            { static_cast<void>(m_engine.fade_out_sound(handle, duration)); });
        }

        std::expected<void, error> audio_frontend::fade_out_music(std::size_t handle, float duration)
        {
            return fade_to_volume(m_music, handle, 0.0f, duration, "fade_out_music", [this, handle, duration]()
            { static_cast<void>(m_engine.fade_out_music(handle, duration)); });
        }

        std::expected<void, error> audio_frontend::fade_to_volume_sound(std::size_t handle,
                                                                        float target_volume,
                                                                        float duration)
        {
            return fade_to_volume(m_sounds, handle, target_volume, duration, "fade_to_volume_sound",
                                  [this, handle, target_volume, duration]()
            { static_cast<void>(m_engine.fade_to_volume_sound(handle, target_volume, duration)); });
        }

        std::expected<void, error> audio_frontend::fade_to_volume_music(std::size_t handle,
                                                                        float target_volume,
                                                                        float duration)
        {
            return fade_to_volume(m_music, handle, target_volume, duration, "fade_to_volume_music",
                                  [this, handle, target_volume, duration]()
            { static_cast<void>(m_engine.fade_to_volume_music(handle, target_volume, duration)); });
        }

        void audio_frontend::set_master_volume(float volume)
        {
            change_master([&]() { m_master.m_volume = volume; },
                          [this, volume]() { m_engine.set_master_volume(volume); });
        }

        void audio_frontend::set_master_sounds_volume(float volume)
        {
            change_master([&]() { m_master.m_sounds_volume = volume; },
                          [this, volume]() { m_engine.set_master_sounds_volume(volume); });
        }

        void audio_frontend::set_master_music_volume(float volume)
        {
            change_master([&]() { m_master.m_music_volume = volume; },
                          [this, volume]() { m_engine.set_master_music_volume(volume); });
        }

        void audio_frontend::set_master_pitch(float pitch)
        {
            change_master([&]() { m_master.m_pitch = pitch; }, [this, pitch]() { m_engine.set_master_pitch(pitch); });
        }

        void audio_frontend::set_master_sounds_pitch(float pitch)
        {
            change_master([&]() { m_master.m_sounds_pitch = pitch; },
                          [this, pitch]() { m_engine.set_master_sounds_pitch(pitch); });
        }

        void audio_frontend::set_master_music_pitch(float pitch)
        {
            change_master([&]() { m_master.m_music_pitch = pitch; },
                          [this, pitch]() { m_engine.set_master_music_pitch(pitch); });
        }

        float audio_frontend::get_master_volume()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_volume;
        }

        float audio_frontend::get_master_sounds_volume()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_sounds_volume;
        }

        float audio_frontend::get_master_music_volume()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_music_volume;
        }

        float audio_frontend::get_master_pitch()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_pitch;
        }

        float audio_frontend::get_master_sounds_pitch()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_sounds_pitch;
        }

        float audio_frontend::get_master_music_pitch()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_music_pitch;
        }

        void audio_frontend::mute_all_sounds()
        {
            change_master([this]() { m_master.m_sounds_mute = true; }, [this]() { m_engine.mute_all_sounds(); });
        }

        void audio_frontend::mute_all_music()
        {
            change_master([this]() { m_master.m_music_mute = true; }, [this]() { m_engine.mute_all_music(); });
        }

        void audio_frontend::mute_all()
        {
            change_master([this]() { m_master.m_mute = true; }, [this]() { m_engine.mute_all(); });
        }

        void audio_frontend::unmute_all_sounds()
        {
            change_master([this]() { m_master.m_sounds_mute = false; }, [this]() { m_engine.unmute_all_sounds(); });
        }

        void audio_frontend::unmute_all_music()
        {
            change_master([this]() { m_master.m_music_mute = false; }, [this]() { m_engine.unmute_all_music(); });
        }

        void audio_frontend::unmute_all()
        {
            change_master([this]() { m_master.m_mute = m_master.m_sounds_mute = m_master.m_music_mute = false; },
                          [this]() { m_engine.unmute_all(); });
        }

        bool audio_frontend::is_muted()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_mute;
        }

        bool audio_frontend::is_sounds_muted()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_sounds_mute;
        }

        bool audio_frontend::is_music_muted()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_master.m_music_mute;
        }

        std::expected<void, error> audio_frontend::update_listener(const vec3 &position,
                                                                   const vec3 &velocity,
                                                                   const vec3 &forward,
                                                                   const vec3 &up)
        {
            return change_listener({position, velocity, forward, up},
                                   [&]() { m_listener = {position, velocity, forward, up}; }, "update_listener",
                                   [this, position, velocity, forward, up]()
            { static_cast<void>(m_engine.update_listener(position, velocity, forward, up)); });
        }

        std::expected<void, error> audio_frontend::set_listener_position(const vec3 &position)
        {
            return change_listener({position}, [&]() { m_listener.m_position = position; }, "set_listener_position",
                                   [this, position]() { static_cast<void>(m_engine.set_listener_position(position)); });
        }

        std::expected<void, error> audio_frontend::set_listener_velocity(const vec3 &velocity)
        {
            return change_listener({velocity}, [&]() { m_listener.m_velocity = velocity; }, "set_listener_velocity",
                                   [this, velocity]() { static_cast<void>(m_engine.set_listener_velocity(velocity)); });
        }

        std::expected<void, error> audio_frontend::set_listener_forward(const vec3 &forward)
        {
            return change_listener({forward}, [&]() { m_listener.m_forward = forward; }, "set_listener_forward",
                                   [this, forward]() { static_cast<void>(m_engine.set_listener_forward(forward)); });
        }

        std::expected<void, error> audio_frontend::set_listener_up(const vec3 &up)
        {
            return change_listener({up}, [&]() { m_listener.m_up = up; }, "set_listener_up",
                                   [this, up]() { static_cast<void>(m_engine.set_listener_up(up)); });
        }

        vec3 audio_frontend::get_listener_position()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_listener.m_position;
        }

        vec3 audio_frontend::get_listener_velocity()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_listener.m_velocity;
        }

        vec3 audio_frontend::get_listener_forward()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_listener.m_forward;
        }

        vec3 audio_frontend::get_listener_up()
        {
            std::scoped_lock lock(m_state_mutex);

            return m_listener.m_up;
        }
    } // namespace internal
} // namespace soundcoe
