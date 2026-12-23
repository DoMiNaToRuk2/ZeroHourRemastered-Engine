#include <gtest/gtest.h>
#include "GameNetwork/GenOnline/GenOnlineReferee.h"
#include "GameNetwork/GenOnline/Realtime/RealtimeMessages.h"
#include "GameNetwork/GenOnline/Realtime/RealtimeLobbyStart.h"

TEST(GenOnlineReferee, AdvertisesBridgeSupportWithPeerTransports)
{
	const nlohmann::json request = GenOnlineRealtime::SetPeerTransportsRequest{};
	EXPECT_EQ(request.at("refereeVersion"), 2);
}

using namespace GenOnlineReferee;

TEST(GenOnlineReferee, PreservesFallbackOrderOnStartAndReconnect)
{
	const nlohmann::json start = { {"lobby_id", 5}, {"match_id", 42}, {"rng_seed", 12}, {"screenshot_url", nullptr} };
	const nlohmann::json order = { 91, 73, 82 };
	auto ranked = start;
	ranked["referee_order"] = order;
	const nlohmann::json event = ranked.get<GenOnlineRealtime::GameStartEvent>();
	const nlohmann::json snapshot = ranked.get<GenOnlineRealtime::LobbyStart>();
	EXPECT_EQ(event.at("referee_order"), order);
	EXPECT_EQ(snapshot.at("referee_order"), order);
	EXPECT_NO_THROW((void)start.get<GenOnlineRealtime::GameStartEvent>());
	EXPECT_NO_THROW((void)start.get<GenOnlineRealtime::LobbyStart>());
}

TEST(GenOnlineReferee, ResolvesRankedFallbackOrderAndFallsBackForInvalidOrders)
{
	const std::vector<std::pair<int64_t, int>> players = { { 91, 0 }, { 73, 1 }, { 82, 2 } };
	EXPECT_EQ(ResolveFallbackSlots(players, std::vector<int64_t>{ 82, 91, 73 }), (std::vector<int>{ 2, 0, 1 }));
	EXPECT_EQ(ResolveFallbackSlots(players, std::nullopt), (std::vector<int>{ 0, 1, 2 }));
	EXPECT_EQ(ResolveFallbackSlots(players, std::vector<int64_t>{ 82, 82, 73 }), (std::vector<int>{ 0, 1, 2 }));
	EXPECT_EQ(ResolveFallbackSlots(players, std::vector<int64_t>{ 82, 73 }), (std::vector<int>{ 0, 1, 2 }));
}

TEST(GenOnlineReferee, RankedFallbackKeepsSuccessionOrderAfterRemoval)
{
	const std::vector<std::pair<int64_t, int>> players = { { 91, 0 }, { 73, 1 }, { 82, 2 } };
	const std::vector<int> ordered = ResolveFallbackSlots(players, std::vector<int64_t>{ 82, 91, 73 });
	EXPECT_EQ(FirstEligibleReferee(ordered, -1, [](int) { return true; }), 2);
	EXPECT_EQ(FirstEligibleReferee(ordered, 2, [](int) { return true; }), 0);
	EXPECT_EQ(FirstEligibleReferee(ordered, 2, [](int slot) { return slot != 0; }), 1);
	EXPECT_EQ(FirstEligibleReferee(ordered, -1, [](int) { return false; }), -1);
}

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

TEST(GenOnlineReferee, DestroyRemovesOnlyAConnectedRemotePlayer)
{
	EXPECT_TRUE(DestroyRemovesPlayer(2, 0, 8, true));
	EXPECT_FALSE(DestroyRemovesPlayer(2, 0, 8, false));
	EXPECT_FALSE(DestroyRemovesPlayer(0, 0, 8, true));
	EXPECT_FALSE(DestroyRemovesPlayer(8, 0, 8, true));
	EXPECT_FALSE(DestroyRemovesPlayer(-1, 0, 8, true));
}

TEST(GenOnlineReferee, DestroyAuthorityIsLowestSeatedConnectedSlotOtherThanTarget)
{
	const bool seated[8] = { true, true, false, true, false, false, false, false };
	const auto eligible = [&](int slot) { return seated[slot]; };
	EXPECT_EQ(DestroyAuthority(8, 3, eligible), 0);
	EXPECT_EQ(DestroyAuthority(8, 0, eligible), 1);
	const bool alone[8] = { true, false, false, false, false, false, false, false };
	EXPECT_EQ(DestroyAuthority(8, 0, [&](int slot) { return alone[slot]; }), -1);
}

TEST(GenOnlineReferee, DestroyFromAnotherAuthorIsRejected)
{
	EXPECT_TRUE(AcceptsDestroy(1, 1));
	EXPECT_FALSE(AcceptsDestroy(3, 1));
	EXPECT_FALSE(AcceptsDestroy(-1, -1));
}

TEST(GenOnlineReferee, SendsTheMatchPublicKeyWithPeerTransports)
{
	GenOnlineRealtime::SetPeerTransportsRequest request;
	EXPECT_FALSE(nlohmann::json(request).contains("matchPublicKey"));
	request.matchPublicKey = GenOnlineRealtime::EncodePeerPayload(std::vector<uint8_t>(32, 7));
	EXPECT_EQ(nlohmann::json(request).at("matchPublicKey"), "BwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwcHBwc=");
}

TEST(GenOnlineReferee, ReadsMatchKeysFromGameStartAndTheLobbySnapshot)
{
	const nlohmann::json keys = { { "91", "AAAA" }, { "73", "BBBB" } };
	nlohmann::json start = { {"lobby_id", 5}, {"match_id", 42}, {"rng_seed", 12}, {"screenshot_url", nullptr} };
	start["matchKeys"] = keys;
	const GenOnlineRealtime::GameStartEvent event = start.get<GenOnlineRealtime::GameStartEvent>();
	ASSERT_TRUE(event.matchKeys.has_value());
	EXPECT_EQ(event.matchKeys->at("73"), "BBBB");

	GenOnlineRealtime::LobbyState lobby;
	lobby.start = GenOnlineRealtime::Nullable<GenOnlineRealtime::LobbyStart>(start.get<GenOnlineRealtime::LobbyStart>());
	GenOnlineRealtime::GameStartEvent resumed;
	ASSERT_TRUE(GenOnlineRealtime::LobbyStateStart(lobby, resumed));
	EXPECT_EQ(nlohmann::json(resumed).at("matchKeys"), keys);
}

TEST(GenOnlineReferee, FrameProofCarriesTheSignedBytesAndSignature)
{
	GenOnlineRealtime::BridgePacketRequest request;
	EXPECT_FALSE(nlohmann::json(request).contains("frameProof"));
	GenOnlineRealtime::BridgeFrameProof proof;
	proof.frame = 300;
	proof.signedBytes = "AQID";
	proof.signature = "BAUG";
	request.frameProof = proof;
	const nlohmann::json expected = { { "frame", 300 }, { "signed", "AQID" }, { "signature", "BAUG" } };
	EXPECT_EQ(nlohmann::json(request).at("frameProof"), expected);
}

TEST(GenOnlineReferee, ALateRemovalFromAnotherSenderIsNeverOwed)
{
	EXPECT_FALSE(OwesLateRemoval(3, 1, true, false, false));
	EXPECT_FALSE(OwesLateRemoval(3, 1, true, true, true));
	EXPECT_TRUE(OwesLateRemoval(1, 1, true, false, false));
}

TEST(GenOnlineReferee, ALateRemovalIsOwedOnlyWhenTheTargetIsOutOfGameHere)
{
	EXPECT_FALSE(OwesLateRemoval(1, 1, false, false, false));
}

TEST(GenOnlineReferee, ALateRemovalNeedsAServiceOrderWhileTheServiceAnswers)
{
	EXPECT_FALSE(OwesLateRemoval(1, 1, true, true, false));
	EXPECT_TRUE(OwesLateRemoval(1, 1, true, true, true));
}

TEST(GenOnlineReferee, AnOwedDestroyIsSentOncePerEpochByTheAuthorityOnly)
{
	EXPECT_TRUE(SendsAuthorityDestroy(4, 0, 0, true, -1, 0));
	EXPECT_FALSE(SendsAuthorityDestroy(4, 0, 0, true, 0, 0));
	EXPECT_TRUE(SendsAuthorityDestroy(4, 0, 0, true, 0, 1));
	EXPECT_FALSE(SendsAuthorityDestroy(4, 0, 1, true, -1, 0));
	EXPECT_FALSE(SendsAuthorityDestroy(4, 0, 0, false, -1, 0));
	EXPECT_FALSE(SendsAuthorityDestroy(0, 0, 0, true, -1, 0));
}

TEST(GenOnlineReferee, ARemovalIsSettledOnceGoneAndItsDestroyRan)
{
	EXPECT_TRUE(RemovalSettled(false, true));
	EXPECT_FALSE(RemovalSettled(true, true));
	EXPECT_FALSE(RemovalSettled(false, false));
}

TEST(GenOnlineReferee, PendingSlotsLeaveTheAuthorityView)
{
	const bool pending[4] = { true, true, false, false };
	EXPECT_EQ(DestroyAuthority(4, 0, [&](int slot) { return !pending[slot]; }), 2);
	EXPECT_EQ(DestroyAuthority(4, 1, [&](int slot) { return !pending[slot]; }), 2);
}

TEST(GenOnlineReferee, ObserversKeepTheLocalTimersWhileTheServiceAnswers)
{
	EXPECT_TRUE(ServiceKeepsInGame(true, false));
	EXPECT_FALSE(ServiceKeepsInGame(true, true));
	EXPECT_FALSE(ServiceKeepsInGame(false, false));
}

TEST(GenOnlineReferee, ReadsProveFrameAndRelayedProofs)
{
	const nlohmann::json referee = { { "matchId", 9 }, { "removed", nlohmann::json::array() }, { "proveFrame", { { "accuser", 70 }, { "frame", 301 } } } };
	const GenOnlineRealtime::MatchRefereeEvent event = referee.get<GenOnlineRealtime::MatchRefereeEvent>();
	ASSERT_TRUE(event.proveFrame.has_value());
	EXPECT_EQ(event.proveFrame->accuser, 70);
	EXPECT_EQ(event.proveFrame->frame, 301u);
	EXPECT_FALSE(nlohmann::json({ { "matchId", 9 }, { "removed", nlohmann::json::array() } }).get<GenOnlineRealtime::MatchRefereeEvent>().proveFrame.has_value());

	const nlohmann::json packet = { { "matchId", 9 }, { "from", 71 }, { "attempt", 1 }, { "payload", "AQ==" },
		{ "frameProof", { { "frame", 301 }, { "signed", "AQID" }, { "signature", "BAUG" } } } };
	const GenOnlineRealtime::BridgePacketEvent bridged = packet.get<GenOnlineRealtime::BridgePacketEvent>();
	ASSERT_TRUE(bridged.frameProof.has_value());
	EXPECT_EQ(bridged.frameProof->frame, 301u);
	EXPECT_EQ(bridged.frameProof->signedBytes, "AQID");
	EXPECT_EQ(bridged.frameProof->signature, "BAUG");
}

TEST(GenOnlineReferee, SendsACounterProofBesideTheFrameProof)
{
	GenOnlineRealtime::BridgePacketRequest request;
	EXPECT_FALSE(nlohmann::json(request).contains("counterProof"));
	GenOnlineRealtime::BridgeFrameProof counter;
	counter.frame = 299;
	counter.signedBytes = "AQID";
	counter.signature = "BAUG";
	request.counterProof = counter;
	const nlohmann::json expected = { { "frame", 299 }, { "signed", "AQID" }, { "signature", "BAUG" } };
	EXPECT_EQ(nlohmann::json(request).at("counterProof"), expected);
	EXPECT_FALSE(nlohmann::json(request).contains("frameProof"));

	const nlohmann::json forwarded = { { "matchId", 9 }, { "from", 71 }, { "attempt", 1 }, { "payload", "AQ==" }, { "counterProof", expected } };
	EXPECT_NO_THROW((void)forwarded.get<GenOnlineRealtime::BridgePacketEvent>());
}
