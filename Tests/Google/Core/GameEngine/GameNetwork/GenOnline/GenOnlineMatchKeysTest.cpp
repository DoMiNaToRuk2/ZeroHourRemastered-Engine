#include <gtest/gtest.h>

#include "GameNetwork/GenOnline/MatchKeys.h"
#include "GameNetwork/GenOnline/SignedBytes.h"

#include <algorithm>
#include <string>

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
	EXPECT_TRUE(one.AdoptServiceKeys({ 2 }).empty());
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

TEST(GenOnlineMatchKeys, TheServiceCopyReplacesADifferentKeyHeldBeforeItArrived)
{
	MatchKeys one;
	MatchKeys two;
	MatchKeys impostor;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	ASSERT_TRUE(impostor.BeginLobby(2));
	ASSERT_TRUE(Announce(impostor, one));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_EQ(one.AdoptServiceKeys({ 2 }), std::vector<int64_t>({ 2 }));
	ASSERT_TRUE(one.BeginMatch(9, { 2 }));

	two.BeginMatch(9, { 1 });
	impostor.BeginMatch(9, { 1 });
	const uint8_t data[] = { 1, 2, 3 };
	uint8_t signature[MatchKeys::SIGNATURE_SIZE];
	ASSERT_TRUE(impostor.Sign(data, sizeof(data), signature));
	EXPECT_FALSE(one.Verify(2, data, sizeof(data), signature));
	ASSERT_TRUE(two.Sign(data, sizeof(data), signature));
	EXPECT_TRUE(one.Verify(2, data, sizeof(data), signature));
}

TEST(GenOnlineMatchKeys, TheServiceCopyStandsInForAKeyThatNeverArrived)
{
	MatchKeys one;
	MatchKeys two;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(two.BeginLobby(2));
	one.SetServiceKeys(ServiceCopy(two));
	EXPECT_TRUE(one.AdoptServiceKeys({ 2 }).empty());
	EXPECT_TRUE(one.HasPeerKey(2));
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
	EXPECT_TRUE(one.AdoptServiceKeys({ 2, 3 }).empty());
	EXPECT_TRUE(one.HasPeerKey(3));
}

TEST(GenOnlineMatchKeys, AStaleServiceCopyOfTheLocalKeyIsFound)
{
	MatchKeys one;
	MatchKeys stale;
	ASSERT_TRUE(one.BeginLobby(1));
	ASSERT_TRUE(stale.BeginLobby(1));
	EXPECT_FALSE(one.LocalKeyDiffersFromService());
	one.SetServiceKeys(ServiceCopy(one));
	EXPECT_FALSE(one.LocalKeyDiffersFromService());
	one.SetServiceKeys(ServiceCopy(stale));
	EXPECT_TRUE(one.LocalKeyDiffersFromService());
}

namespace
{
std::vector<uint8_t> FromHex(const char* hex)
{
	std::vector<uint8_t> bytes;
	for (size_t i = 0; hex[i] != '\0' && hex[i + 1] != '\0'; i += 2)
	{
		const std::string pair(hex + i, 2);
		bytes.push_back(static_cast<uint8_t>(std::stoul(pair, nullptr, 16)));
	}
	return bytes;
}
}

// Shared with the service tests: match 0x0123456789abcdef, user 4242, slot 3, frame 300, no commands.
TEST(GenOnlineMatchKeys, TheGoldenSignedFrameIsBuiltAndVerified)
{
	const std::vector<uint8_t> expected = FromHex("474f534601efcdab89674523019210000000000000032c0100000000");
	const std::vector<uint8_t> publicKey = FromHex("79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664");
	const std::vector<uint8_t> signature = FromHex("725572f31b35a5dd7798032c58e7196d89524c9f31c109e841378a33a71def4b"
		"8096ab2cfa7054d97dffd74049968842e7ce5768c1d4113b13b1f2c4608bec08");

	std::vector<uint8_t> built;
	GenOnlineSignedBytes::AppendHeader(built, 'F', 0x0123456789abcdefULL, 4242, 3);
	GenOnlineSignedBytes::AppendLittleEndian(built, 300, 4);
	GenOnlineSignedBytes::AppendLittleEndian(built, 0, 2);
	EXPECT_EQ(built, expected);

	MatchKeys verifier;
	ASSERT_TRUE(verifier.BeginLobby(1));
	std::map<int64_t, std::array<uint8_t, MatchKeys::PUBLIC_KEY_SIZE>> service;
	std::copy(publicKey.begin(), publicKey.end(), service[4242].begin());
	verifier.SetServiceKeys(service);
	EXPECT_TRUE(verifier.AdoptServiceKeys({ 4242 }).empty());
	ASSERT_TRUE(verifier.BeginMatch(0x0123456789abcdefULL, { 4242 }));
	ASSERT_EQ(signature.size(), static_cast<size_t>(MatchKeys::SIGNATURE_SIZE));
	EXPECT_TRUE(verifier.Verify(4242, built.data(), built.size(), signature.data()));
	built[built.size() - 3] ^= 1;
	EXPECT_FALSE(verifier.Verify(4242, built.data(), built.size(), signature.data()));
}

TEST(GenOnlineMatchKeys, TheGoldenSignedFrameParses)
{
	GenOnlineSignedBytes::SignedFrame frame;
	ASSERT_TRUE(GenOnlineSignedBytes::ParseFrame(FromHex("474f534601efcdab89674523019210000000000000032c0100000000"), frame));
	EXPECT_EQ(frame.matchID, 0x0123456789abcdefULL);
	EXPECT_EQ(frame.userID, 4242);
	EXPECT_EQ(frame.slot, 3);
	EXPECT_EQ(frame.frame, 300u);
	EXPECT_EQ(frame.commandCount, 0u);
	EXPECT_TRUE(frame.commands.empty());
}

TEST(GenOnlineMatchKeys, ASignedFrameWithCommandsParsesTheirBounds)
{
	std::vector<uint8_t> bytes;
	GenOnlineSignedBytes::AppendHeader(bytes, 'F', 9, 7, 1);
	GenOnlineSignedBytes::AppendLittleEndian(bytes, 50, 4);
	GenOnlineSignedBytes::AppendLittleEndian(bytes, 2, 2);
	GenOnlineSignedBytes::AppendLittleEndian(bytes, 3, 4);
	bytes.insert(bytes.end(), { 1, 2, 3 });
	GenOnlineSignedBytes::AppendLittleEndian(bytes, 1, 4);
	bytes.push_back(4);
	GenOnlineSignedBytes::SignedFrame frame;
	ASSERT_TRUE(GenOnlineSignedBytes::ParseFrame(bytes, frame));
	ASSERT_EQ(frame.commands.size(), 2u);
	EXPECT_EQ(frame.commands[0], std::make_pair(size_t(32), size_t(3)));
	EXPECT_EQ(frame.commands[1], std::make_pair(size_t(39), size_t(1)));
}

TEST(GenOnlineMatchKeys, AMalformedSignedFrameIsRejected)
{
	const std::vector<uint8_t> golden = FromHex("474f534601efcdab89674523019210000000000000032c0100000000");
	GenOnlineSignedBytes::SignedFrame frame;
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(std::vector<uint8_t>(golden.begin(), golden.end() - 1), frame));
	std::vector<uint8_t> trailing = golden;
	trailing.push_back(0);
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(trailing, frame));
	std::vector<uint8_t> chat = golden;
	chat[3] = 'C';
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(chat, frame));
	std::vector<uint8_t> version = golden;
	version[4] = 2;
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(version, frame));

	std::vector<uint8_t> missing = golden;
	missing[26] = 1;
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(missing, frame));
	std::vector<uint8_t> overlong = missing;
	GenOnlineSignedBytes::AppendLittleEndian(overlong, 5, 4);
	overlong.push_back(1);
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(overlong, frame));
	std::vector<uint8_t> empty = missing;
	GenOnlineSignedBytes::AppendLittleEndian(empty, 0, 4);
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(empty, frame));
	std::vector<uint8_t> huge = missing;
	GenOnlineSignedBytes::AppendLittleEndian(huge, 0xFFFFFFFFu, 4);
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(huge, frame));
	std::vector<uint8_t> many = golden;
	many[26] = 0xFF;
	many[27] = 0xFF;
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(many, frame));
	EXPECT_FALSE(GenOnlineSignedBytes::ParseFrame(std::vector<uint8_t>(), frame));
}

// Shared with the service tests: the counter proof of the accuser, match 0x0123456789abcdef, user 7777, slot 1, frame 299, no commands, same key.
TEST(GenOnlineMatchKeys, TheGoldenCounterProofIsBuiltAndVerified)
{
	const std::vector<uint8_t> expected = FromHex("474f534601efcdab8967452301611e000000000000012b0100000000");
	const std::vector<uint8_t> publicKey = FromHex("79b5562e8fe654f94078b112e8a98ba7901f853ae695bed7e0e3910bad049664");
	const std::vector<uint8_t> signature = FromHex("a869243bb180e42ade7d35bd05cd538383a8c3b8024f6f6d750ff1b382ed30a6"
		"73a5ff74cdc2caa80b27c1f4cc88086ca62a729ff3f768b670878a728c1c420a");

	std::vector<uint8_t> built;
	GenOnlineSignedBytes::AppendHeader(built, 'F', 0x0123456789abcdefULL, 7777, 1);
	GenOnlineSignedBytes::AppendLittleEndian(built, 299, 4);
	GenOnlineSignedBytes::AppendLittleEndian(built, 0, 2);
	EXPECT_EQ(built, expected);

	MatchKeys verifier;
	ASSERT_TRUE(verifier.BeginLobby(1));
	std::map<int64_t, std::array<uint8_t, MatchKeys::PUBLIC_KEY_SIZE>> service;
	std::copy(publicKey.begin(), publicKey.end(), service[7777].begin());
	verifier.SetServiceKeys(service);
	verifier.AdoptServiceKeys({ 7777 });
	ASSERT_TRUE(verifier.BeginMatch(0x0123456789abcdefULL, { 7777 }));
	EXPECT_TRUE(verifier.Verify(7777, built.data(), built.size(), signature.data()));
}
