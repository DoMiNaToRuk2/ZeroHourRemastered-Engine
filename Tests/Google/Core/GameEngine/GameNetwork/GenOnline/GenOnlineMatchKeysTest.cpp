#include <gtest/gtest.h>

#include "GameNetwork/GenOnline/MatchKeys.h"

namespace
{
bool Announce(const MatchKeys& from, MatchKeys& to)
{
	const std::vector<uint8_t> message = from.BuildAnnouncement();
	const char* reason = nullptr;
	bool changed = false;
	return to.OnAnnouncement(from.GetLocalUserID(), message.data(), message.size(), reason, changed);
}

bool ReportStatus(const MatchKeys& from, MatchKeys& to)
{
	const std::vector<uint8_t> message = from.BuildStatus();
	const char* reason = nullptr;
	bool changed = false;
	return to.OnStatus(from.GetLocalUserID(), message.data(), message.size(), reason, changed);
}
}

TEST(GenOnlineMatchKeys, APeerCountsAsKeyedOnceBothSidesHoldTheOtherKey)
{
	MatchKeys one;
	MatchKeys two;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	EXPECT_TRUE(one.GetKeyedPeers().empty());

	ASSERT_TRUE(Announce(two, one));
	EXPECT_TRUE(one.GetKeyedPeers().empty());

	ASSERT_TRUE(ReportStatus(two, one));
	EXPECT_TRUE(one.GetKeyedPeers().empty());

	ASSERT_TRUE(Announce(one, two));
	ASSERT_TRUE(ReportStatus(two, one));
	EXPECT_EQ(one.GetKeyedPeers(), std::vector<int64_t>({ 2 }));
	EXPECT_TRUE(two.GetKeyedPeers().empty());

	ASSERT_TRUE(ReportStatus(one, two));
	EXPECT_EQ(two.GetKeyedPeers(), std::vector<int64_t>({ 1 }));
}

TEST(GenOnlineMatchKeys, ADroppedPeerIsNoLongerKeyed)
{
	MatchKeys one;
	MatchKeys two;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	ASSERT_TRUE(Announce(two, one));
	ASSERT_TRUE(Announce(one, two));
	ASSERT_TRUE(ReportStatus(two, one));
	ASSERT_EQ(one.GetKeyedPeers().size(), 1u);

	one.DropPeer(2);
	EXPECT_TRUE(one.GetKeyedPeers().empty());
}

TEST(GenOnlineMatchKeys, NoPeerIsKeyedWithoutAKeyOfOurOwn)
{
	MatchKeys keys;
	EXPECT_TRUE(keys.GetKeyedPeers().empty());
}

namespace
{
std::map<int64_t, std::array<uint8_t, MatchKeys::PUBLIC_KEY_SIZE>> ServiceCopy(const MatchKeys& keys)
{
	return { { keys.GetLocalUserID(), keys.GetPublicKey() } };
}
}

TEST(GenOnlineMatchKeys, APeerKeyEqualToTheServiceCopyIsAccepted)
{
	MatchKeys one;
	MatchKeys two;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_TRUE(Announce(two, one));
	EXPECT_EQ(one.FindServiceKeyMismatch(), -1);
}

TEST(GenOnlineMatchKeys, APeerKeyThatDiffersFromTheServiceCopyIsRejected)
{
	MatchKeys one;
	MatchKeys two;
	MatchKeys impostor;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	ASSERT_TRUE(impostor.BeginLobby(2));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_FALSE(Announce(impostor, one));
	EXPECT_FALSE(one.HasPeerKey(2));
}

TEST(GenOnlineMatchKeys, AKeyHeldBeforeTheServiceCopyArrivesIsFoundWhenItDiffers)
{
	MatchKeys one;
	MatchKeys two;
	MatchKeys impostor;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	ASSERT_TRUE(impostor.BeginLobby(2));
	ASSERT_TRUE(Announce(impostor, one));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_EQ(one.FindServiceKeyMismatch(), 2);
}

TEST(GenOnlineMatchKeys, AUserWithoutAServiceCopyKeepsTheConnectionKey)
{
	MatchKeys one;
	MatchKeys two;
	MatchKeys three;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	ASSERT_TRUE(three.BeginLobby(3));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_TRUE(Announce(three, one));
	EXPECT_FALSE(one.HasServiceKey(3));
	EXPECT_EQ(one.FindServiceKeyMismatch(), -1);
}
