#include <gtest/gtest.h>
#include "GameNetwork/GenOnline/GenOnlineReferee.h"
#include "GameNetwork/GenOnline/Realtime/RealtimeMessages.h"

TEST(GenOnlineReferee, AdvertisesBridgeSupportWithPeerTransports)
{
	const nlohmann::json request = GenOnlineRealtime::SetPeerTransportsRequest{};
	EXPECT_EQ(request.at("refereeVersion"), 2);
}

using namespace GenOnlineReferee;

TEST(GenOnlineReferee, InvoluntaryRemovalRequiresContinuousSixtySeconds)
{
	Participation peer;
	peer.Start(1000);
	EXPECT_FALSE(peer.CanRemove(60999));
	EXPECT_TRUE(peer.CanRemove(61000));
	peer.ObserveFrame(12, 60000);
	EXPECT_FALSE(peer.CanRemove(61000));
	EXPECT_FALSE(peer.CanRemove(119999));
	EXPECT_TRUE(peer.CanRemove(120000));
}

TEST(GenOnlineReferee, ReplayedFramesDoNotRestartTheClock)
{
	Participation peer;
	peer.Start(1000);
	peer.ObserveFrame(10, 2000);
	peer.ObserveFrame(10, 5000);
	peer.ObserveFrame(9, 6000);
	EXPECT_EQ(peer.SilentMs(62000), 60000);
	EXPECT_TRUE(peer.CanRemove(62000));
	peer.ConfirmCurrentFrame(62000);
	EXPECT_FALSE(peer.CanRemove(62000));
	EXPECT_FALSE(peer.CanRemove(121999));
	EXPECT_TRUE(peer.CanRemove(122000));
}

TEST(GenOnlineReferee, OrdersAreMatchScopedCumulativeAndExpireOnlyForAvailability)
{
	OrderBook orders;
	orders.Begin(42);
	EXPECT_FALSE(orders.Available(42, 1000));
	EXPECT_FALSE(orders.Apply(41, { 7 }, 1000));
	EXPECT_TRUE(orders.Apply(42, { 7 }, 1000));
	EXPECT_TRUE(orders.HasOrder(42, 7));
	EXPECT_TRUE(orders.Available(42, 6000));
	EXPECT_FALSE(orders.Available(42, 6001));
	EXPECT_TRUE(orders.Apply(42, { 8 }, 7000));
	EXPECT_TRUE(orders.HasOrder(42, 7));
	EXPECT_TRUE(orders.HasOrder(42, 8));
	orders.Begin(43);
	EXPECT_FALSE(orders.HasOrder(43, 7));
	EXPECT_FALSE(orders.Apply(42, { 7 }, 8000));
}

TEST(GenOnlineReferee, StalledFrameCoverageDoesNotRequireNewGameplay)
{
	Participation peer;
	peer.Start(1000);
	peer.ObserveFrame(14, 2000);
	peer.NoteFrame(15);
	EXPECT_TRUE(peer.Covers(15));
	EXPECT_FALSE(peer.Covers(16));
	EXPECT_EQ(peer.SilentMs(62000), 60000);
}
