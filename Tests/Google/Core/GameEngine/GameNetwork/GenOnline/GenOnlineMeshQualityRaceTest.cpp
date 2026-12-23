#include <gtest/gtest.h>

#include "GameNetwork/GenOnline/MeshRaceQuality.h"

using namespace MeshRaceQuality;

static Sample Measured(bool direct, float stalls, float delay)
{
	Sample s;
	s.present = s.connected = true;
	s.direct = direct;
	s.probes = MinProbes;
	s.incomingReports = s.outgoingReports = MinReports;
	s.lastRoundTripMs = 10000;
	s.predictedStalls = stalls;
	s.delayMs = delay;
	s.lossPercent = 1.0f;
	return s;
}

TEST(GenOnlineMeshQualityRace, FewerStallsBeatsLowerRttAndDirectRoute)
{
	EXPECT_EQ(Choose(Measured(true, 3.0f, 90), Measured(false, 0.5f, 130), 10000, 0), Decision::Second);
	EXPECT_EQ(Choose(Measured(false, 0.5f, 130), Measured(true, 3.0f, 90), 10000, 0), Decision::First);
}

TEST(GenOnlineMeshQualityRace, DelayThenDirectBreakComparableQualityTies)
{
	EXPECT_EQ(Choose(Measured(true, 0.5f, 200), Measured(false, 0.5f, 100), 10000, 0), Decision::Second);
	EXPECT_EQ(Choose(Measured(true, 0.5f, 120), Measured(false, 0.5f, 130), 10000, 0), Decision::First);
}

TEST(GenOnlineMeshQualityRace, MissingOrStaleEvidenceNeverMakesAnAcceptableRoute)
{
	Sample a = Measured(true, 0.5f, 100);
	a.outgoingReports = 0;
	Sample b = Measured(false, 0.5f, 100);
	b.lastRoundTripMs = 1;
	EXPECT_EQ(Choose(a, b, 10000, 0), Decision::Pending);
	EXPECT_EQ(Choose(a, b, WindowMs, 0), Decision::Failed);
}

TEST(GenOnlineMeshQualityRace, PoorPathsWaitForTheWindowBeforeTurnFallback)
{
	Sample a = Measured(true, 7.0f, 100);
	Sample b = Measured(false, 0.5f, 100);
	b.lossPercent = 20.0f;
	EXPECT_EQ(Choose(a, b, 10000, 0), Decision::Pending);
	EXPECT_EQ(Choose(a, b, WindowMs, 0), Decision::Failed);
}

TEST(GenOnlineMeshQualityRace, HandoffRequiresContinuousBidirectionalEvidence)
{
	StableRoute route;
	EXPECT_FALSE(route.Observe(true, 1000));
	EXPECT_FALSE(route.Observe(true, 1000 + StableMs - 1));
	EXPECT_FALSE(route.Observe(false, 1000 + StableMs));
	EXPECT_FALSE(route.Observe(true, 1001 + StableMs));
	EXPECT_TRUE(route.Observe(true, 1001 + 2 * StableMs));
}

TEST(GenOnlineMeshQualityRace, BridgeFailureWaitsForMinimumMeasurementWindow)
{
	EXPECT_FALSE(FailureReportDue(1000, 1000 + StableMs - 1));
	EXPECT_TRUE(FailureReportDue(1000, 1000 + StableMs));
	EXPECT_FALSE(FailureReportDue(1000, 999));
}

TEST(GenOnlineMeshQualityRace, APreviouslyHealthyRouteNeedsASustainedFailure)
{
	EXPECT_FALSE(QualityWindowExpired(1000, 100000, 100000 + WindowMs - 1));
	EXPECT_TRUE(QualityWindowExpired(1000, 100000, 100000 + WindowMs));
	EXPECT_TRUE(QualityWindowExpired(1000, 0, 1000 + WindowMs));
}
