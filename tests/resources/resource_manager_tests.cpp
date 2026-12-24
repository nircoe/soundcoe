#include <soundcoe/core/error.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/resource_manager.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//         ResourceManagerTests - resource_manager functionality tests
//==============================================================================

class ResourceManagerTests : public ::testing::Test
{
protected:
    resource_manager m_resource_manager;

    void SetUp() override
    {
        test_audio_files::create_test_files();

        ASSERT_TRUE(m_resource_manager.initialize(4));
    }

    void TearDown() override
    {
        m_resource_manager.shutdown();
        test_audio_files::cleanup();
    }

    [[nodiscard]] std::expected<void, error> upload(const std::string &file)
    {
        auto data = audio_data::load_from_file((test_audio_files::s_test_sub_dir1 / file).string());
        if (!data) return std::unexpected(data.error());
        return m_resource_manager.upload_buffer(file, *data);
    }

    static void SetUpTestSuite() { test_audio_files::create_test_files(); }

    static void TearDownTestSuite() { test_audio_files::cleanup(); }
};

//==============================================================================
//                                  Lifecycle
//==============================================================================

TEST_F(ResourceManagerTests, Lifecycle)
{
    // Test 1: state right after initialize
    {
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
        EXPECT_EQ(m_resource_manager.get_total_source_count(), 4);
        EXPECT_EQ(m_resource_manager.get_buffer_count(), 0);
    }

    // Test 2: operations fail after shutdown
    {
        ASSERT_TRUE(upload("test1.wav"));
        std::size_t pool_index;
        [[maybe_unused]] auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);

        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());

        std::size_t new_index;
        auto new_source = m_resource_manager.acquire_source(new_index, sound_priority::medium);
        ASSERT_FALSE(new_source);
        EXPECT_EQ(new_source.error().code, error_code::not_initialized);

        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::not_initialized);
    }

    // Test 3: shutdown can be called repeatedly
    {
        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                                 Source Pool
//==============================================================================

TEST_F(ResourceManagerTests, SourcePool)
{
    // Test 1: acquire and release one source
    {
        std::size_t pool_index;
        auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
        EXPECT_TRUE(source_opt.has_value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 1);

        if (source_opt.has_value())
        {
            m_resource_manager.release_source(source_opt.value());
            EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
        }
    }

    // Test 2: high priority replaces a low one in a full pool
    {
        std::vector<std::reference_wrapper<sound_source>> sources;

        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::low);
            EXPECT_TRUE(source_opt.has_value());
            if (source_opt.has_value()) sources.push_back(source_opt.value());
        }

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        std::size_t high_pool_index;
        auto high_priority_opt = m_resource_manager.acquire_source(high_pool_index, sound_priority::high);
        EXPECT_TRUE(high_priority_opt.has_value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        if (high_priority_opt.has_value()) m_resource_manager.release_source(high_priority_opt.value());

        for (auto &source : sources)
            m_resource_manager.release_source(source);
    }

    // Test 3: critical priority replaces a low one
    {
        std::vector<std::reference_wrapper<sound_source>> low_sources;

        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::low);
            if (source_opt.has_value()) low_sources.push_back(source_opt.value());
        }

        std::size_t critical_index;
        auto critical_opt = m_resource_manager.acquire_source(critical_index, sound_priority::critical);
        EXPECT_TRUE(critical_opt.has_value());

        if (critical_opt.has_value()) m_resource_manager.release_source(critical_opt.value());

        for (auto &source : low_sources)
            m_resource_manager.release_source(source);
    }

    // Test 4: low priority fails when the pool is full of high
    {
        std::vector<std::reference_wrapper<sound_source>> sources;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
            ASSERT_TRUE(source);
            sources.push_back(source.value());
        }

        std::size_t low_index;
        auto low_priority = m_resource_manager.acquire_source(low_index, sound_priority::low);
        ASSERT_FALSE(low_priority);
        EXPECT_EQ(low_priority.error().code, error_code::resource_exhausted);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        for (auto &source : sources)
            m_resource_manager.release_source(source);
    }
}

//==============================================================================
//                                   Buffers
//==============================================================================

TEST_F(ResourceManagerTests, Buffers)
{
    // Test 1: an uploaded buffer is found by its key
    {
        ASSERT_TRUE(upload("test1.wav"));
        ASSERT_TRUE(upload("test2.wav"));
        EXPECT_EQ(m_resource_manager.get_buffer_count(), 2);

        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_TRUE(buffer);
        EXPECT_TRUE(buffer->get().is_loaded());
        EXPECT_EQ(buffer->get().get_filename(), "test1.wav");
    }

    // Test 2: an unknown key
    {
        auto unknown = m_resource_manager.get_buffer("unknown.wav");
        ASSERT_FALSE(unknown);
        EXPECT_EQ(unknown.error().code, error_code::file_not_found);

        m_resource_manager.unload_buffer("unknown.wav");
        EXPECT_EQ(m_resource_manager.get_buffer_count(), 2);
    }

    // Test 3: unloading a buffer frees only the sources that use it
    {
        std::size_t first_index, second_index;
        auto first = m_resource_manager.acquire_source(first_index);
        auto second = m_resource_manager.acquire_source(second_index);
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        ASSERT_TRUE(first->get().attach_buffer(m_resource_manager.get_buffer("test1.wav")->get()));
        ASSERT_TRUE(second->get().attach_buffer(m_resource_manager.get_buffer("test2.wav")->get()));

        m_resource_manager.unload_buffer("test1.wav");

        EXPECT_FALSE(m_resource_manager.get_buffer("test1.wav"));
        EXPECT_EQ(m_resource_manager.get_buffer_count(), 1);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 1);
        EXPECT_FALSE(m_resource_manager.get_source_allocation(first_index)->get().m_active);
        EXPECT_TRUE(m_resource_manager.get_source_allocation(second_index)->get().m_active);
        m_resource_manager.release_source(second.value());
    }

    // Test 4: a failed upload keeps no buffer, and the key can be uploaded again
    {
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = upload("test1.wav");
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
        }
        EXPECT_FALSE(m_resource_manager.get_buffer("test1.wav"));

        EXPECT_TRUE(upload("test1.wav"));
        EXPECT_TRUE(m_resource_manager.get_buffer("test1.wav"));
    }
}

//==============================================================================
//                                 Concurrency
//==============================================================================

TEST_F(ResourceManagerTests, Concurrency)
{
    // Test 1: sources acquired from several threads
    {
        const int num_threads = 3;
        std::vector<sound_priority> priorities = {sound_priority::low, sound_priority::medium, sound_priority::high};
        std::vector<std::future<std::vector<std::reference_wrapper<sound_source>>>> futures;

        for (int i = 0; i < num_threads; ++i)
        {
            auto priority = priorities[i];
            auto future = std::async(std::launch::async, [&, priority]()
            {
                std::vector<std::reference_wrapper<sound_source>> sources;
                for (int j = 0; j < 2; ++j)
                {
                    std::size_t pool_index;
                    auto source_opt = m_resource_manager.acquire_source(pool_index, priority);
                    if (source_opt.has_value()) sources.push_back(source_opt.value());
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                return sources;
            });
            futures.push_back(std::move(future));
        }

        std::vector<std::reference_wrapper<sound_source>> all_sources;
        for (auto &future : futures)
        {
            auto sources = future.get();
            all_sources.insert(all_sources.end(), sources.begin(), sources.end());
        }

        EXPECT_LE(all_sources.size(), 6);
        EXPECT_GE(all_sources.size(), 4);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        for (auto &source : all_sources)
            m_resource_manager.release_source(source);

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }
}

//==============================================================================
//                             Uninitialized Errors
//==============================================================================

TEST_F(ResourceManagerTests, UninitializedErrors)
{
    resource_manager uninitialized;

    // Test 1: source and buffer operations need an initialized manager
    {
        auto upload = uninitialized.upload_buffer("test1.wav", audio_data());
        ASSERT_FALSE(upload);
        EXPECT_EQ(upload.error().code, error_code::not_initialized);

        std::size_t pool_index;
        auto source = uninitialized.acquire_source(pool_index);
        ASSERT_FALSE(source);
        EXPECT_EQ(source.error().code, error_code::not_initialized);

        auto buffer = uninitialized.get_buffer("test1.wav");
        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::not_initialized);
    }

    // Test 2: initialize on an already initialized manager is a success
    {
        EXPECT_TRUE(m_resource_manager.initialize());
        EXPECT_TRUE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                            Uninitialized Guards
//==============================================================================

TEST_F(ResourceManagerTests, UninitializedGuards)
{
    resource_manager uninitialized;
    sound_source source;

    // Test 1: getters return empty values
    {
        EXPECT_EQ(uninitialized.get_active_source_count(), 0);
        EXPECT_EQ(uninitialized.get_total_source_count(), 0);
        EXPECT_EQ(uninitialized.get_buffer_count(), 0);
    }

    // Test 2: release calls do nothing
    {
        EXPECT_NO_THROW(uninitialized.release_source(std::ref(source)));
        EXPECT_NO_THROW(uninitialized.unload_buffer("test1.wav"));
    }
}

//==============================================================================
//                      Initialize and Shutdown Failures
//==============================================================================

TEST_F(ResourceManagerTests, InitializeFailures)
{
    // Test 1: a failed device open leaves the manager uninitialized
    {
        m_resource_manager.shutdown();
        fail_point_guard guard(fail_point::alc_open_device, 1);

        auto r = m_resource_manager.initialize();

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }

    // Test 2: a failed device close still ends in the shut down state
    {
        ASSERT_TRUE(m_resource_manager.initialize());
        fail_point_guard guard(fail_point::alc_close_device, 1);

        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                             Source Replacement
//==============================================================================

TEST_F(ResourceManagerTests, SourceReplacement)
{
    // Test 1: a stopped source is replaced even by a lower priority request
    {
        ASSERT_TRUE(upload("test1.wav"));
        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_TRUE(buffer);

        std::size_t stopped_index = 0;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
            ASSERT_TRUE(source);
            if (i != 2) continue;

            stopped_index = pool_index;
            ASSERT_TRUE(source->get().attach_buffer(buffer->get()));
            ASSERT_TRUE(source->get().play());
            ASSERT_TRUE(source->get().stop());
        }

        std::size_t new_index;
        auto replacement = m_resource_manager.acquire_source(new_index, sound_priority::low);

        ASSERT_TRUE(replacement);
        EXPECT_EQ(new_index, stopped_index);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);
    }

    // Test 2: with equal priorities the oldest source is replaced
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(4));

        std::size_t first_index = 0;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            ASSERT_TRUE(m_resource_manager.acquire_source(pool_index, sound_priority::medium));
            if (i == 0) first_index = pool_index;
        }

        std::size_t new_index;
        ASSERT_TRUE(m_resource_manager.acquire_source(new_index, sound_priority::medium));
        EXPECT_EQ(new_index, first_index);
    }

    // Test 3: a manager with no sources can't hand one out
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(0));

        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::critical);

        ASSERT_FALSE(source);
        EXPECT_EQ(source.error().code, error_code::resource_exhausted);
    }

    // Test 4: pool entries are looked up by index and a source is released once
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(4));

        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
        ASSERT_TRUE(source);

        auto allocation = m_resource_manager.get_source_allocation(pool_index);
        ASSERT_TRUE(allocation.has_value());
        EXPECT_TRUE(allocation->get().m_active);
        EXPECT_EQ(allocation->get().m_priority, sound_priority::high);
        EXPECT_FALSE(m_resource_manager.get_source_allocation(100).has_value());

        m_resource_manager.release_source(source.value());
        m_resource_manager.release_source(source.value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }
}

//==============================================================================
//                              Detach Failures
//==============================================================================

TEST_F(ResourceManagerTests, DetachFailures)
{
    ASSERT_TRUE(upload("test1.wav"));

    // Test 1: a failed detach doesn't stop the source from being released
    {
        auto buffer = m_resource_manager.get_buffer("test1.wav");
        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
        ASSERT_TRUE(buffer);
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->get().attach_buffer(buffer->get()));

        fail_point_guard guard(fail_point::al_get_error, 1);
        m_resource_manager.release_source(source.value());

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }

    // Test 2: an OpenAL error at any step doesn't stop the buffer from unloading
    {
        for (int nth_call = 1; nth_call <= 6; ++nth_call)
        {
            m_resource_manager.shutdown();
            ASSERT_TRUE(m_resource_manager.initialize(4));
            ASSERT_TRUE(upload("test1.wav"));
            auto buffer = m_resource_manager.get_buffer("test1.wav");
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
            ASSERT_TRUE(buffer);
            ASSERT_TRUE(source);
            ASSERT_TRUE(source->get().attach_buffer(buffer->get()));

            fail_point_guard guard(fail_point::al_get_error, nth_call);

            m_resource_manager.unload_buffer("test1.wav");
            EXPECT_EQ(m_resource_manager.get_buffer_count(), 0);
        }
    }
}
