#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_fail_points.hpp>

using namespace soundcoe::internal;

//==============================================================================
//             FailPointTests - failure injection hook tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(FailPointTests, "failure injection hook tests");

class FailPointTests : public ::testing::Test
{
protected:
    void TearDown() override { disarm_fail_points(); }
};

TEST_F(FailPointTests, ArmAndFire)
{
    // Test 1: a point that was never armed doesn't fire
    {
        EXPECT_FALSE(should_fail("first"));
    }

    // Test 2: arming for call 1 fires the next call, once
    {
        arm_fail_point("first", 1);

        EXPECT_TRUE(should_fail("first"));
        EXPECT_FALSE(should_fail("first"));
    }

    // Test 3: arming for call 3 fires only the third call
    {
        arm_fail_point("second", 3);

        EXPECT_FALSE(should_fail("second"));
        EXPECT_FALSE(should_fail("second"));
        EXPECT_TRUE(should_fail("second"));
        EXPECT_FALSE(should_fail("second"));
    }

    // Test 4: arming for call 0 counts as disarmed
    {
        arm_fail_point("open", 0);
        EXPECT_FALSE(should_fail("open"));
    }

    // Test 5: points are independent
    {
        arm_fail_point("create", 1);

        EXPECT_FALSE(should_fail("close"));
        EXPECT_FALSE(should_fail("make current"));
        EXPECT_TRUE(should_fail("create"));
    }

    // Test 6: disarm clears every armed point
    {
        arm_fail_point("first", 1);
        arm_fail_point("close", 1);
        disarm_fail_points();

        EXPECT_FALSE(should_fail("first"));
        EXPECT_FALSE(should_fail("close"));
    }
}

TEST_F(FailPointTests, IsArmed)
{
    // Test 1: armed until the failure fires
    {
        EXPECT_FALSE(is_armed("first"));

        arm_fail_point("first", 2);
        EXPECT_TRUE(is_armed("first"));
        EXPECT_FALSE(should_fail("first"));
        EXPECT_TRUE(is_armed("first"));
        EXPECT_TRUE(should_fail("first"));
        EXPECT_FALSE(is_armed("first"));
    }
}

TEST_F(FailPointTests, Guard)
{
    // Test 1: the guard arms for its scope and disarms every point on exit
    {
        arm_fail_point("second", 1);
        {
            fail_point_guard guard("first", 1);
            EXPECT_TRUE(should_fail("first"));
        }
        EXPECT_FALSE(should_fail("second"));
    }
}
