#include <gtest/gtest.h>

#include <algorithm>

#include "Common/GlobalData.h"
#include "Common/FramePacer.h"
#include "GameNetwork/NetworkInterface.h"

#if defined(GENONLINE)
namespace
{
const Int Uncapped = (Int)RenderFpsPreset::UncappedFpsValue;

class FramePacerTest : public ::testing::Test
{
protected:
	void SetUp() override
	{
		// The tests run offline, so the network does not pace the logic.
		ASSERT_EQ(TheNetwork, nullptr);
		if (TheGlobalData == nullptr)
		{
			TheWritableGlobalData = m_ownGlobalData = NEW GlobalData;
		}
		m_savedUseFpsLimit = TheGlobalData->m_useFpsLimit;
	}

	void TearDown() override
	{
		TheWritableGlobalData->m_useFpsLimit = m_savedUseFpsLimit;
		if (m_ownGlobalData != nullptr)
		{
			delete m_ownGlobalData;
			TheWritableGlobalData = nullptr;
		}
	}

	FramePacer pacer;
	GlobalData* m_ownGlobalData = nullptr;
	Bool m_savedUseFpsLimit = FALSE;
};
}

TEST_F(FramePacerTest, NormalSpeedRunsLogicAtLogicRateAtAnyRenderLimit)
{
	for (Bool useFpsLimit : {TRUE, FALSE})
	{
		for (Int renderLimit : {30, 60, 144, Uncapped})
		{
			SCOPED_TRACE(renderLimit);
			TheWritableGlobalData->m_useFpsLimit = useFpsLimit;
			pacer.setFramesPerSecondLimit(renderLimit);
			pacer.resetGameSpeed();
			pacer.beginGameSpeed();
			EXPECT_TRUE(pacer.isLogicTimeScaleEnabled());
			EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), LOGICFRAMES_PER_SECOND);
			pacer.endGameSpeed();
		}
	}
}

TEST_F(FramePacerTest, EndGameSpeedRestoresThePlayerLogicTimeScale)
{
	pacer.resetGameSpeed();
	pacer.beginGameSpeed();
	pacer.endGameSpeed();
	EXPECT_FALSE(pacer.isLogicTimeScaleEnabled());
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), Uncapped);
}

TEST_F(FramePacerTest, NormalSpeedKeepsTheLogicTimeScaleOfThePlayer)
{
	pacer.setLogicTimeScaleFps(45);
	pacer.enableLogicTimeScale(TRUE);
	pacer.resetGameSpeed();
	pacer.beginGameSpeed();
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), 45);
	pacer.endGameSpeed();
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), 45);
}

TEST_F(FramePacerTest, SkirmishGameSpeedRunsThroughTheLogicTimeScale)
{
	pacer.setGameSpeedFps(90);
	pacer.beginGameSpeed();
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), 90);
	pacer.setGameSpeedFps(1000);
	pacer.beginGameSpeed();
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), Uncapped);
	pacer.endGameSpeed();
	EXPECT_FALSE(pacer.isLogicTimeScaleEnabled());
}

TEST_F(FramePacerTest, UnpauseRestoresTheLogicRate)
{
	pacer.resetGameSpeed();
	pacer.beginGameSpeed();
	pacer.enableLogicTimeScale(FALSE);
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), Uncapped);
	pacer.enableLogicTimeScale(TRUE);
	EXPECT_EQ(pacer.getActualLogicTimeScaleFps(), LOGICFRAMES_PER_SECOND);
}

TEST_F(FramePacerTest, OnlineMatchLimitDoesNotOverwriteThePlayerLimit)
{
	TheWritableGlobalData->m_useFpsLimit = FALSE;
	pacer.enableFramesPerSecondLimit(TRUE);
	pacer.setFramesPerSecondLimit(90);

	pacer.setMatchFramesPerSecondLimit(144);
	pacer.setMatchFramesPerSecondLimit(144);
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), 144);
	EXPECT_TRUE(pacer.isActualFramesPerSecondLimitEnabled());

	pacer.endMatchFramesPerSecondLimit();
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), 90);
	EXPECT_FALSE(pacer.isActualFramesPerSecondLimitEnabled());
	EXPECT_FALSE(TheGlobalData->m_useFpsLimit);

	pacer.endMatchFramesPerSecondLimit();
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), 90);
}

TEST_F(FramePacerTest, OnlineMatchLimitOfZeroIsUncapped)
{
	pacer.setFramesPerSecondLimit(90);
	pacer.setMatchFramesPerSecondLimit(0);
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), Uncapped);
	pacer.endMatchFramesPerSecondLimit();
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), 90);
}
TEST_F(FramePacerTest, TimeScaleChosenDuringAGameOutlastsTheGame)
{
	pacer.resetGameSpeed();
	pacer.beginGameSpeed();
	pacer.setLogicTimeScaleFps(45);
	pacer.enableLogicTimeScale(TRUE);
	pacer.keepPlayerLogicTimeScale();
	pacer.endGameSpeed();
	EXPECT_TRUE(pacer.isLogicTimeScaleEnabled());
	EXPECT_EQ(pacer.getLogicTimeScaleFps(), 45);
}

TEST_F(FramePacerTest, RenderLimitChosenDuringAnOnlineMatchOutlastsTheMatch)
{
	pacer.setFramesPerSecondLimit(60);
	pacer.setMatchFramesPerSecondLimit(144);
	pacer.setFramesPerSecondLimit(240);
	pacer.keepPlayerFramesPerSecondLimit();
	pacer.endMatchFramesPerSecondLimit();
	EXPECT_EQ(pacer.getFramesPerSecondLimit(), 240);
}

namespace
{
// Runs lock step drawn frames like the engine and returns the logic frames run, each drawn frame runs one and the catch-up loop spends the backlog.
Int runLockStep(const Real* drawnFrameSeconds, Int drawnFrames, Int catchUpFrames, Real* maxBacklog)
{
	const Real logicFrameSeconds = 1.0f / LOGICFRAMES_PER_SECOND;
	Real backlog = 0.0f;
	Int logicFrames = 0;
	*maxBacklog = 0.0f;
	for (Int i = 0; i < drawnFrames; ++i)
	{
		backlog = getLockStepLogicBacklog(backlog, drawnFrameSeconds[i], logicFrameSeconds, catchUpFrames);
		*maxBacklog = std::max(*maxBacklog, backlog);
		++logicFrames;
		for (Int extra = 1; extra < catchUpFrames && backlog >= logicFrameSeconds; ++extra)
		{
			backlog -= logicFrameSeconds;
			++logicFrames;
		}
	}
	return logicFrames;
}
}

TEST(LockStepLogicBacklog, DrawnFramesSlowerThanTheLogicRateStillKeepRealTime)
{
	// 55 drawn frames per second for ten seconds must still run ten seconds of logic
	Real frames[550];
	for (Real& f : frames)
	{
		f = 1.0f / 55.0f;
	}
	Real maxBacklog;
	const Int logicFrames = runLockStep(frames, 550, 2, &maxBacklog);
	EXPECT_NEAR(logicFrames, 10 * LOGICFRAMES_PER_SECOND, 1);
}

TEST(LockStepLogicBacklog, JitterAroundTheLogicRateNeitherGainsNorLosesTime)
{
	// late and early frames that average one logic frame run exactly one logic frame each
	const Real logicFrameSeconds = 1.0f / LOGICFRAMES_PER_SECOND;
	Real frames[600];
	for (Int i = 0; i < 600; ++i)
	{
		frames[i] = logicFrameSeconds + ((i % 2) == 0 ? 0.004f : -0.004f);
	}
	Real maxBacklog;
	EXPECT_EQ(runLockStep(frames, 600, 2, &maxBacklog), 600);
}

TEST(LockStepLogicBacklog, AMachineTooSlowToCatchUpDoesNotSpiral)
{
	// 20 drawn frames per second can only run two logic frames each and the backlog stays bounded
	Real frames[200];
	for (Real& f : frames)
	{
		f = 1.0f / 20.0f;
	}
	Real maxBacklog;
	EXPECT_EQ(runLockStep(frames, 200, 2, &maxBacklog), 400);
	EXPECT_LE(maxBacklog, 2.0f / LOGICFRAMES_PER_SECOND + 0.0001f);
}

#endif
