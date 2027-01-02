#include <soundcoe/resources/cache_index.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/utils/paths.hpp>
#include <core/fail_point.hpp>
#include <core/logger.hpp>
#include <algorithm>
#include <cassert>
#include <format>
#include <system_error>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            [[nodiscard]] std::filesystem::path scene_path(const std::filesystem::path &audio_root,
                                                           const std::filesystem::path &scene)
            {
                auto path = (audio_root / scene).lexically_normal();
                // A trailing slash adds an empty last component, which would match no file
                return path.has_filename() ? path : path.parent_path();
            }

            [[nodiscard]] bool is_inside(const std::filesystem::path &directory, const std::filesystem::path &file)
            {
                return std::ranges::mismatch(directory, file).in1 == directory.end();
            }

            [[nodiscard]] bool is_on_disk(const std::filesystem::path &path, const std::string &key)
            {
                std::error_code ec;
                const bool is_file = std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
                if (ec)
                {
                    get_logger().warning("cache_index::find_file: Failed to check \"" + key + "\": " + ec.message());
                    return false;
                }
                return is_file;
            }
        } // namespace

        cache_index::cache_index(std::filesystem::path audio_root, std::size_t max_size)
            : m_audio_root(std::move(audio_root)), m_max_size(max_size)
        {
        }

        std::expected<std::vector<std::string>, error> cache_index::scan_scene(const std::filesystem::path &audio_root,
                                                                               const std::string &scene_name)
        {
            if (scene_name.empty())
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "cache_index::scan_scene: Cannot load empty subdirectory - "
                                                  "this would load the entire audio root directory"));

            const auto scene = to_path(scene_name);
            if (!scene)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "cache_index::scan_scene: Name is not valid UTF-8: " + scene_name));

            auto directory = scene_path(audio_root, *scene);
            std::error_code ec;
            bool is_directory = std::filesystem::exists(directory, ec) && std::filesystem::is_directory(directory, ec);
            if (should_fail("Scan Scene")) ec = std::make_error_code(std::errc::io_error);
            if (ec)
                return std::unexpected(error_handler::make_filesystem_error("cache_index::scan_scene", scene_name, ec));
            if (!is_directory)
                return std::unexpected(
                    error_handler::make_error(error_code::directory_not_found,
                                              "cache_index::scan_scene: Not a directory: \"" + scene_name + "\""));

            std::vector<std::string> keys;
            std::filesystem::recursive_directory_iterator it(directory, ec);
            const std::filesystem::recursive_directory_iterator end;
            for (; !ec && it != end; it.increment(ec))
            {
                bool is_regular = it->is_regular_file(ec);
                if (ec)
                {
                    get_logger().warning("cache_index::scan_scene: std::filesystem error for file: " +
                                         path_text(it->path()) + ": " + ec.message());
                    continue;
                }
                if (!is_regular) continue;

                // The name is what play_* gets, so a file it would refuse is not listed
                const auto name = to_key(it->path().lexically_relative(directory));
                auto key = to_key(it->path());
                if (!key || !name || !to_path(*name))
                {
                    get_logger().warning("cache_index::scan_scene: Skipping a file whose name is not valid UTF-8: " +
                                         path_text(it->path()));
                    continue;
                }
                keys.push_back(std::move(*key));
            }
            if (ec) get_logger().warning("cache_index::scan_scene: Failed to scan directory: " + ec.message());

            get_logger().info(std::format("cache_index::scan_scene: Found {} files in Directory: {}", keys.size(),
                                          path_text(directory)));
            return keys;
        }

        void cache_index::begin_load(std::size_t load, const std::string &scene_name)
        {
            m_loads.emplace(load, scene_name);
        }

        void cache_index::end_load(std::size_t load)
        {
            m_loads.erase(load);
        }

        bool cache_index::is_load_running(std::size_t load) const
        {
            return m_loads.contains(load);
        }

        void cache_index::add_scene(const std::string &scene_name, const std::vector<std::string> &keys)
        {
            m_scenes.push_back({{keys.begin(), keys.end()}, scene_name});
        }

        std::vector<std::string> cache_index::remove_scene(const std::string &scene_name)
        {
            const bool was_loaded =
                std::erase_if(m_scenes, [&scene_name](const auto &item) { return item.m_name == scene_name; }) > 0;
            const bool was_loading =
                std::erase_if(m_loads, [&scene_name](const auto &item) { return item.second == scene_name; }) > 0;
            // An empty name is the whole audio root. A load of it or of an invalid name always fails, but it can be
            // running right now.
            const auto scene = to_path(scene_name);
            if (scene_name.empty() || !scene || (!was_loaded && !was_loading))
            {
                get_logger().warning("cache_index::remove_scene: Directory is not loaded: \"" + scene_name + "\"");
                return {};
            }

            auto directory = scene_path(m_audio_root, *scene);
            std::vector<std::string> removed;
            std::erase_if(m_entries, [&](const auto &item)
            {
                if (!is_inside(directory, from_key(item.first))) return false;

                m_size -= item.second.m_size;
                removed.push_back(item.first);
                return true;
            });
            return removed;
        }

        bool cache_index::is_scene_loaded(const std::string &scene_name) const
        {
            return std::ranges::find(m_scenes, scene_name, &loaded_scene::m_name) != m_scenes.end();
        }

        std::expected<std::string, error> cache_index::find_file(const std::string &filename)
        {
            const auto name = to_path(filename);
            if (!name)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "cache_index::find_file: Name is not valid UTF-8: " + filename));

            auto path_in = [&](const std::filesystem::path &scene_name)
            { return (m_audio_root / scene_name / *name).lexically_normal(); };

            // Only scanned scenes are added, so their names are valid
            for (const auto &loaded : m_scenes)
            {
                auto key = to_key(path_in(*to_path(loaded.m_name)));
                if (key && loaded.m_files.contains(*key)) return std::move(*key);
            }

            for (auto &loaded : m_scenes)
            {
                const auto path = path_in(*to_path(loaded.m_name));
                auto key = to_key(path);
                if (!key || (!m_entries.contains(*key) && !is_on_disk(path, *key))) continue;

                loaded.m_files.insert(*key);
                return std::move(*key);
            }

            for (const auto &[load, scene_name] : m_loads)
            {
                const auto loading = to_path(scene_name);
                if (scene_name.empty() || !loading) continue;

                const auto path = path_in(*loading);
                const auto key = to_key(path);
                if (key && is_on_disk(path, *key))
                    return std::unexpected(error_handler::make_error(
                        error_code::invalid_state,
                        "cache_index::find_file: The scene is still loading: \"" + filename + "\""));
            }

            return std::unexpected(error_handler::make_error(
                error_code::file_not_found,
                "cache_index::find_file: No such file in the loaded directories: " + filename));
        }

        std::expected<std::vector<std::string>, error> cache_index::insert(const std::string &key,
                                                                           std::size_t size,
                                                                           std::size_t command,
                                                                           const in_use_function &is_in_use)
        {
            assert(!m_entries.contains(key));

            if (size > m_max_size)
                return std::unexpected(error_handler::make_error(
                    error_code::resource_exhausted,
                    std::format("cache_index::insert: \"{}\" is {} bytes, larger than the cache limit of {} bytes", key,
                                size, m_max_size)));

            std::vector<std::string> evicted;
            std::size_t size_left = m_size;
            // Subtracting can't overflow like size_left + size could, UNLIMITED_CACHE is close to the maximum
            const std::size_t size_allowed = m_max_size - size;
            if (size_left > size_allowed)
            {
                std::vector<decltype(m_entries)::const_iterator> candidates;
                for (auto it = m_entries.cbegin(); it != m_entries.cend(); ++it)
                    if (!is_in_use(it->first)) candidates.push_back(it);
                std::ranges::sort(candidates, {}, [](const auto &it) { return it->second.m_last_used; });

                for (const auto &candidate : candidates)
                {
                    if (size_left <= size_allowed) break;

                    size_left -= candidate->second.m_size;
                    evicted.push_back(candidate->first);
                }

                if (size_left > size_allowed)
                    return std::unexpected(error_handler::make_error(
                        error_code::resource_exhausted,
                        std::format("cache_index::insert: No room for \"{}\", the cached files are in use", key)));
            }

            for (const auto &evicted_key : evicted)
                m_entries.erase(evicted_key);

            m_entries.emplace(key, entry{size, command, ++m_use_counter});
            m_size = size_left + size;
            return evicted;
        }

        void cache_index::remove_upload(const std::string &key, std::size_t command)
        {
            auto it = m_entries.find(key);
            if (it == m_entries.end() || it->second.m_command != command) return;

            m_size -= it->second.m_size;
            m_entries.erase(it);
        }

        void cache_index::mark_used(const std::string &key)
        {
            auto it = m_entries.find(key);
            if (it != m_entries.end()) it->second.m_last_used = ++m_use_counter;
        }

        bool cache_index::contains(const std::string &key) const
        {
            return m_entries.contains(key);
        }

        std::size_t cache_index::get_file_count() const noexcept
        {
            return m_entries.size();
        }

        std::size_t cache_index::get_size_bytes() const noexcept
        {
            return m_size;
        }

        const std::filesystem::path &cache_index::get_audio_root() const noexcept
        {
            return m_audio_root;
        }
    } // namespace internal
} // namespace soundcoe
