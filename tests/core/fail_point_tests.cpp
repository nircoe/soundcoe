#include <soundcoe/core/fail_point.hpp>
#include <gtest/gtest.h>
#include <utils/test_fail_points.hpp>

using namespace soundcoe::internal;

//==============================================================================
//             FailPointTests - failure injection hook tests
//==============================================================================

class FailPointTests : public ::testing::Test
{
protected:
    void TearDown() override { disarm_fail_points(); }
};

TEST_F(FailPointTests, ArmAndFire)
{
    // Test 1: a point that was never armed doesn't fire
    {
        EXPECT_FALSE(should_fail(fail_point::al_get_error));
        EXPECT_FALSE(should_fail(fail_point::al_get_error));
    }

    // Test 2: arming for call 1 fires the next call, once
    {
        arm_fail_point(fail_point::al_get_error, 1);

        EXPECT_TRUE(should_fail(fail_point::al_get_error));
        EXPECT_FALSE(should_fail(fail_point::al_get_error));
    }

    // Test 3: arming for call 3 fires only the third call
    {
        arm_fail_point(fail_point::alc_get_error, 3);

        EXPECT_FALSE(should_fail(fail_point::alc_get_error));
        EXPECT_FALSE(should_fail(fail_point::alc_get_error));
        EXPECT_TRUE(should_fail(fail_point::alc_get_error));
        EXPECT_FALSE(should_fail(fail_point::alc_get_error));
    }

    // Test 4: arming for 0 or a negative call counts as disarmed
    {
        arm_fail_point(fail_point::alc_open_device, 0);
        EXPECT_FALSE(should_fail(fail_point::alc_open_device));

        arm_fail_point(fail_point::alc_open_device, -2);
        EXPECT_FALSE(should_fail(fail_point::alc_open_device));
    }

    // Test 5: points are independent
    {
        arm_fail_point(fail_point::alc_create_context, 1);

        EXPECT_FALSE(should_fail(fail_point::alc_close_device));
        EXPECT_FALSE(should_fail(fail_point::alc_make_context_current));
        EXPECT_TRUE(should_fail(fail_point::alc_create_context));
    }

    // Test 6: disarm clears every armed point
    {
        arm_fail_point(fail_point::al_get_error, 1);
        arm_fail_point(fail_point::alc_close_device, 1);
        disarm_fail_points();

        EXPECT_FALSE(should_fail(fail_point::al_get_error));
        EXPECT_FALSE(should_fail(fail_point::alc_close_device));
    }
}

TEST_F(FailPointTests, TestHelpers)
{
    // Test 1: the guard arms for its scope and disarms on exit
    {
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            EXPECT_TRUE(should_fail(fail_point::al_get_error));
        }

        arm_fail_point(fail_point::alc_get_error, 1);
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
        }
        EXPECT_FALSE(should_fail(fail_point::alc_get_error));
    }

    // Test 2: the sweep fails one run per reachable call, then stops at the first clean run
    {
        int calls_per_run = 3;
        int runs = 0;

        int failed_runs = sweep_fail_point(fail_point::al_get_error, [&]()
        {
            ++runs;
            bool ok = true;
            for (int i = 0; i < calls_per_run; ++i)
                ok &= !should_fail(fail_point::al_get_error);
            return ok;
        });

        EXPECT_EQ(failed_runs, 3);
        EXPECT_EQ(runs, 4);
    }

    // Test 3: a scenario that never reaches the point has no failed runs
    {
        int failed_runs = sweep_fail_point(fail_point::al_get_error, []() { return true; });

        EXPECT_EQ(failed_runs, 0);
    }

    // Test 4: the sweep stops at its call limit when every run fails
    {
        int failed_runs = sweep_fail_point(fail_point::al_get_error, []() { return false; });

        EXPECT_EQ(failed_runs, 200);
    }
}
