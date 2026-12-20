#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <AL/alc.h>
#include <gtest/gtest.h>
#include <utils/test_fail_points.hpp>
#include <chrono>
#include <future>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//       AudioContextTests - audio_context singleton and initialization tests
//==============================================================================

class AudioContextTests : public ::testing::Test
{
protected:
    audio_context m_audio_context;

    void SetUp() override { ASSERT_TRUE(m_audio_context.initialize()); }

    void TearDown() override { static_cast<void>(m_audio_context.shutdown()); }
};

TEST_F(AudioContextTests, InitializationAndShutdown)
{
    // Test 1: device and context exist after initialize
    {
        EXPECT_TRUE(m_audio_context.is_initialized());

        EXPECT_NE(m_audio_context.get_device(), nullptr);
        EXPECT_NE(m_audio_context.get_context(), nullptr);
    }

    // Test 2: reads from several threads stay valid
    {
        const int num_threads = 4;
        std::vector<std::future<bool>> futures;

        for (int i = 0; i < num_threads; ++i)
        {
            futures.push_back(std::async(std::launch::async, [&]()
            {
                bool all_succeeded = true;

                for (int j = 0; j < 10; ++j)
                {
                    all_succeeded &= m_audio_context.is_initialized();
                    all_succeeded &= (m_audio_context.get_device() != nullptr);
                    all_succeeded &= (m_audio_context.get_context() != nullptr);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }

                return all_succeeded;
            }));
        }

        for (auto &future : futures)
        {
            EXPECT_TRUE(future.get());
        }
    }

    // Test 3: shutdown can be called repeatedly
    {
        EXPECT_TRUE(m_audio_context.shutdown());
        EXPECT_TRUE(m_audio_context.shutdown());
        EXPECT_TRUE(m_audio_context.shutdown());

        EXPECT_FALSE(m_audio_context.is_initialized());
    }
}

TEST_F(AudioContextTests, Reinitialize)
{
    // Test 1: initializing again while current is a no-op
    {
        ALCdevice *device = m_audio_context.get_device();
        ALCcontext *context = m_audio_context.get_context();

        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_EQ(m_audio_context.get_device(), device);
        EXPECT_EQ(m_audio_context.get_context(), context);
    }

    // Test 2: initializing after the context lost its current status makes it current again
    {
        ALCcontext *context = m_audio_context.get_context();
        ASSERT_TRUE(alcMakeContextCurrent(nullptr));
        ASSERT_NE(alcGetCurrentContext(), context);

        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_EQ(alcGetCurrentContext(), context);
        EXPECT_TRUE(m_audio_context.is_initialized());
    }
}

//==============================================================================
//               AudioContextFailureTests - failure path tests
//==============================================================================

class AudioContextFailureTests : public ::testing::Test
{
protected:
    audio_context m_audio_context;

    void TearDown() override
    {
        disarm_fail_points();
        static_cast<void>(m_audio_context.shutdown());
    }
};

TEST_F(AudioContextFailureTests, InitializeFailures)
{
    // Test 1: an unknown device name fails and leaves the context uninitialized
    {
        auto r = m_audio_context.initialize("no such device");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_FALSE(m_audio_context.is_initialized());
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
    }

    // Test 2: a failed device open reports the open operation
    {
        fail_point_guard guard(fail_point::alc_open_device, 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("Open Audio Device"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 3: a failed context create closes the device
    {
        fail_point_guard guard(fail_point::alc_create_context, 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Create Audio Context"), std::string::npos);
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 4: a failed make current destroys the context and closes the device
    {
        fail_point_guard guard(fail_point::alc_make_context_current, 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current"), std::string::npos);
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 5: an ALC error read during a failure is the reported error
    {
        fail_point_guard guard(fail_point::alc_get_error, 1);

        auto r = m_audio_context.initialize("no such device");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("ALC_INVALID_VALUE"), std::string::npos);
    }

    // Test 6: the context initializes again after the failures
    {
        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_TRUE(m_audio_context.is_initialized());
    }
}

TEST_F(AudioContextFailureTests, ShutdownFailures)
{
    // Test 1: a failed make current null is reported and the context is still torn down
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard(fail_point::alc_make_context_current, 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current NULL"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
    }

    // Test 2: a failed device close is reported
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard(fail_point::alc_close_device, 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Close Device"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 3: an ALC error after destroying the context is reported
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard(fail_point::alc_get_error, 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Destroy Context"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 4: a first error is kept when a later step fails too
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard make_current_guard(fail_point::alc_make_context_current, 1);
        arm_fail_point(fail_point::alc_get_error, 2);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current NULL"), std::string::npos);
    }
}

TEST_F(AudioContextFailureTests, SweepEveryPoint)
{
    // Test 1: failing any ALC call reachable from initialize and shutdown is reported, and a new initialize still works
    {
        const fail_point points[] = {
            fail_point::alc_open_device,  fail_point::alc_create_context, fail_point::alc_make_context_current,
            fail_point::alc_close_device, fail_point::alc_get_error,
        };

        for (fail_point point : points)
        {
            int failed_runs = sweep_fail_point(point, [&]()
            {
                audio_context context;
                bool ok = context.initialize().has_value();
                ok &= context.shutdown().has_value();
                return ok;
            });

            EXPECT_GE(failed_runs, 1);
        }

        EXPECT_TRUE(m_audio_context.initialize());
    }
}
