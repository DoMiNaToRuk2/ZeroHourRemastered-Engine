#include <gtest/gtest.h>

#include "Common/LogicCapacityModel.h"

namespace
{
// Feeds one window of identical drawn frames and returns the capacity after it.
int OneWindow(LogicCapacityModel& model, int frames, double workMs, double logicMs, int logicFrames, int catchUpFrames)
{
	for (int i = 0; i < frames; ++i)
	{
		model.addFrame(workMs, logicMs, logicFrames);
	}
	model.closeWindow(catchUpFrames);
	return model.capacity();
}
}

TEST(LogicCapacityModel, UnknownBeforeTheFirstWindow)
{
	LogicCapacityModel model;
	EXPECT_EQ(model.capacity(), LogicCapacityModel::UNKNOWN);
	model.closeWindow(2);
	EXPECT_EQ(model.capacity(), LogicCapacityModel::UNKNOWN);
}

TEST(LogicCapacityModel, FastDrawingDoesNotHideHeadroom)
{
	// 144 drawn frames of 6.9 ms each, 60 of them run a 2 ms logic frame, the drawn rate shrinks when the logic needs the time
	LogicCapacityModel model;
	for (int i = 0; i < 144; ++i)
	{
		model.addFrame(6.9, i < 60 ? 2.0 : 0.0, i < 60 ? 1 : 0);
	}
	model.closeWindow(2);
	EXPECT_GT(model.capacity(), 60);
}

TEST(LogicCapacityModel, SlowDrawingWithCatchUpStillRunsTheFullRate)
{
	// 40 drawn frames of 25 ms with a 3 ms logic frame each, catch-up 2 lets 60 logic frames fit
	LogicCapacityModel model;
	const int capacity = OneWindow(model, 40, 25.0, 3.0, 1, 2);
	EXPECT_GE(capacity, 60);
}

TEST(LogicCapacityModel, HeavyLogicLimitsTheCapacity)
{
	// 20 ms per logic frame cannot reach 60 logic frames per second whatever the drawing costs
	LogicCapacityModel model;
	const int capacity = OneWindow(model, 50, 22.0, 20.0, 1, 3);
	EXPECT_LT(capacity, 50);
	EXPECT_GT(capacity, 40);
}

TEST(LogicCapacityModel, WindowsWithoutLogicKeepTheLastCapacity)
{
	LogicCapacityModel model;
	const int capacity = OneWindow(model, 60, 10.0, 2.0, 1, 2);
	EXPECT_EQ(OneWindow(model, 60, 10.0, 0.0, 0, 2), capacity);
}

TEST(LogicCapacityModel, OneSlowWindowMovesHalfWay)
{
	LogicCapacityModel model;
	const int fast = OneWindow(model, 60, 10.0, 2.0, 1, 2);
	LogicCapacityModel slowOnly;
	const int slow = OneWindow(slowOnly, 60, 40.0, 20.0, 1, 2);
	EXPECT_EQ(OneWindow(model, 60, 40.0, 20.0, 1, 2), (fast + slow) / 2);
}

TEST(LogicCapacityRate, OneHumanKeepsTheFullRate)
{
	EXPECT_EQ(LogicCapacityRate::choose(20, false, 60, 5, 60), 60);
}

TEST(LogicCapacityRate, NoReportKeepsTheFullRate)
{
	EXPECT_EQ(LogicCapacityRate::choose(LogicCapacityModel::UNKNOWN, true, 45, 5, 60), 60);
}

TEST(LogicCapacityRate, LowestCapacityBelowTheRateLowersIt)
{
	EXPECT_EQ(LogicCapacityRate::choose(40, true, 60, 5, 60), 40);
}

TEST(LogicCapacityRate, WithinTenPercentKeepsTheCurrentRate)
{
	EXPECT_EQ(LogicCapacityRate::choose(55, true, 60, 5, 60), 60);
	EXPECT_EQ(LogicCapacityRate::choose(53, true, 60, 5, 60), 53);
}

TEST(LogicCapacityRate, CapacityAboveTheCapStaysAtTheCap)
{
	EXPECT_EQ(LogicCapacityRate::choose(200, true, 50, 5, 60), 60);
}

TEST(LogicCapacityRate, NeverBelowTheMinimumRate)
{
	EXPECT_EQ(LogicCapacityRate::choose(2, true, 60, 5, 60), 5);
}
