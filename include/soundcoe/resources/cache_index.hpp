#pragma once

#include <soundcoe/core/error.hpp>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace soundcoe
{
    namespace internal
    {
        /**
         * Tracks the loaded scenes, the running loads and which files are cached, and picks what to evict. A key is the
         * file's full path in UTF-8. Makes no OpenAL calls. Has no mutex, the owner locks.
         */
        class cache_index
        {
            struct entry
            {
                std::size_t m_size;
                std::size_t m_command;
                std::size_t m_last_used;
            };

            struct loaded_scene
            {
                std::unordered_set<std::string> m_files;
                std::string m_name;
            };

            std::unordered_map<std::string, entry> m_entries;
            std::unordered_map<std::size_t, std::string> m_loads; // scene name of each running load
            std::filesystem::path m_audio_root;
            std::vector<loaded_scene> m_scenes;
            std::size_t m_max_size = 0;
            std::size_t m_size = 0;
            std::size_t m_use_counter = 0;

        public:
            using in_use_function = std::function<bool(const std::string &key)>;

            cache_index() = default;
            // audio_root must be absolute and normalized, max_size is in bytes.
            cache_index(std::filesystem::path audio_root, std::size_t max_size);

            // Lists the keys of a scene's files. Needs no index state, so it can run without the owner's lock.
            [[nodiscard]] static std::expected<std::vector<std::string>, error> scan_scene(
                const std::filesystem::path &audio_root, const std::string &scene_name);

            // load is a number the owner never uses twice.
            void begin_load(std::size_t load, const std::string &scene_name);
            void end_load(std::size_t load);
            // False once remove_scene() ended the load.
            [[nodiscard]] bool is_load_running(std::size_t load) const;

            void add_scene(const std::string &scene_name, const std::vector<std::string> &keys);
            // Also ends the running loads of the scene. Returns the keys that are no longer cached.
            [[nodiscard]] std::vector<std::string> remove_scene(const std::string &scene_name);
            [[nodiscard]] bool is_scene_loaded(const std::string &scene_name) const;

            // Looks in the file lists of the loaded scenes first, then on disk. Each time in load order. A file found
            // on disk is added to its scene's list. A file of a scene that is still loading gives invalid_state.
            [[nodiscard]] std::expected<std::string, error> find_file(const std::string &filename);

            /**
             * Adds a file that isn't cached yet and returns the keys evicted for it. Only files that aren't in use are
             * evicted, the one used longest ago first. A file that doesn't fit gives resource_exhausted and changes
             * nothing. command is the number of the upload, see remove_upload().
             */
            [[nodiscard]] std::expected<std::vector<std::string>, error> insert(const std::string &key,
                                                                                std::size_t size,
                                                                                std::size_t command,
                                                                                const in_use_function &is_in_use);
            // Removes the file only if command still matches, so a failed upload can't remove a newer one.
            void remove_upload(const std::string &key, std::size_t command);
            void mark_used(const std::string &key);

            [[nodiscard]] bool contains(const std::string &key) const;
            [[nodiscard]] std::size_t get_file_count() const noexcept;
            [[nodiscard]] std::size_t get_size_bytes() const noexcept;
            [[nodiscard]] const std::filesystem::path &get_audio_root() const noexcept;
        };
    } // namespace internal
} // namespace soundcoe
