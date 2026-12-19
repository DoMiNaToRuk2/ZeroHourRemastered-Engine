#include <gtest/gtest.h>
#include "GameNetwork/GenOnline/GenOnlineBridge.h"

TEST(GenOnlineBridgeTest, FrameSignatureIsRequiredForBridgeCopiesFromTheAuthor)
{
	EXPECT_TRUE(GenOnlineBridge::RequiresFrameSignature(true, 4, 4));
	EXPECT_TRUE(GenOnlineBridge::RequiresFrameSignature(false, 3, 4));
	EXPECT_FALSE(GenOnlineBridge::RequiresFrameSignature(false, 4, 4));
}

using namespace GenOnlineBridge;

TEST(GenOnlineBridge, RejectsStaleAndUnrelatedPackets)
{
	BridgeBook book;
	std::vector<Route> started, ended;
	book.Begin(42);
	ASSERT_TRUE(book.Replace(42, 0, { { 7, 2 } }, started, ended));
	EXPECT_EQ(started.size(), 1u);
	EXPECT_FALSE(book.Receive(41, 7, 2, { 1 }));
	EXPECT_FALSE(book.Receive(42, 8, 2, { 1 }));
	EXPECT_FALSE(book.Receive(42, 7, 1, { 1 }));
	EXPECT_FALSE(book.CanSend(42, 7, 1, 10, 1000));
	EXPECT_TRUE(book.CanSend(42, 7, 2, 16384, 1000));
	EXPECT_TRUE(book.CanSend(42, 7, 2, 16384, 1000));
	EXPECT_TRUE(book.CanSend(42, 7, 2, 16384, 1000));
	EXPECT_TRUE(book.CanSend(42, 7, 2, 16384, 1000));
	EXPECT_FALSE(book.CanSend(42, 7, 2, 1, 1000));
	EXPECT_TRUE(book.CanSend(42, 7, 2, 1, 1001));
	EXPECT_TRUE(book.Receive(42, 7, 2, { 1 }));
	ASSERT_EQ(book.Take(1).size(), 1u);
	ASSERT_TRUE(book.Replace(42, 1, {}, started, ended));
	EXPECT_EQ(ended.size(), 1u);
	EXPECT_FALSE(book.Receive(42, 7, 2, { 1 }));
	EXPECT_FALSE(book.Replace(42, 0, { { 7, 2 } }, started, ended));
}
TEST(GenOnlineBridge, RejectsOutOfOrderSnapshots)
{
	BridgeBook book;
	std::vector<Route> started, ended;
	book.Begin(42);
	ASSERT_TRUE(book.Replace(42, 4, { { 7, 2 } }, started, ended));
	ASSERT_TRUE(book.Replace(42, 5, {}, started, ended));
	EXPECT_FALSE(book.Replace(42, 4, { { 7, 2 } }, started, ended));
	EXPECT_FALSE(book.Replace(42, 5, { { 8, 1 } }, started, ended));
	EXPECT_EQ(book.Attempt(42, 7), 0);
	EXPECT_TRUE(book.Replace(42, 5, {}, started, ended));
	book.Begin(43);
	EXPECT_TRUE(book.Replace(43, 0, { { 7, 1 } }, started, ended));
}

TEST(GenOnlineBridgeTest, AFrameProofCarriesTheSignedBytesOncePerPeer)
{
	ProofBook proofs;
	std::vector<uint8_t> signedBytes = { 'F', 1, 2, 3 };
	const std::vector<uint8_t> original = signedBytes;
	uint8_t signature[FrameSignatureBytes];
	for (size_t i = 0; i < FrameSignatureBytes; ++i)
		signature[i] = static_cast<uint8_t>(i);
	proofs.Record(9, 120, signedBytes, signature);

	FrameProof proof;
	ASSERT_TRUE(proofs.Next(9, 70, proof));
	EXPECT_EQ(proof.frame, 120u);
	EXPECT_EQ(proof.signedBytes, original);
	EXPECT_TRUE(std::equal(proof.signature.begin(), proof.signature.end(), signature));
	EXPECT_FALSE(proofs.Next(9, 70, proof));
	EXPECT_TRUE(proofs.Next(9, 71, proof));
	EXPECT_FALSE(proofs.Next(8, 72, proof));
}

TEST(GenOnlineBridgeTest, AFrameProofOnlyMovesForward)
{
	ProofBook proofs;
	uint8_t signature[FrameSignatureBytes] = {};
	std::vector<uint8_t> newer = { 2 };
	proofs.Record(9, 120, newer, signature);
	std::vector<uint8_t> older = { 1 };
	proofs.Record(9, 110, older, signature);

	FrameProof proof;
	ASSERT_TRUE(proofs.Next(9, 70, proof));
	EXPECT_EQ(proof.frame, 120u);
	EXPECT_EQ(proof.signedBytes, std::vector<uint8_t>({ 2 }));

	std::vector<uint8_t> next = { 3 };
	proofs.Record(9, 121, next, signature);
	ASSERT_TRUE(proofs.Next(9, 70, proof));
	EXPECT_EQ(proof.frame, 121u);

	std::vector<uint8_t> otherMatch = { 4 };
	proofs.Record(10, 5, otherMatch, signature);
	ASSERT_TRUE(proofs.Next(10, 70, proof));
	EXPECT_EQ(proof.frame, 5u);
}

TEST(GenOnlineBridgeTest, ARequestedProofGoesFirstToItsPeerOnly)
{
	ProofBook proofs;
	uint8_t signature[FrameSignatureBytes] = {};
	std::vector<uint8_t> newest = { 9 };
	proofs.Record(9, 200, newest, signature);
	FrameProof requested;
	requested.frame = 150;
	requested.signedBytes = { 5 };
	proofs.OfferTo(9, 70, requested);

	FrameProof proof;
	ASSERT_TRUE(proofs.Next(9, 70, proof));
	EXPECT_EQ(proof.frame, 150u);
	ASSERT_TRUE(proofs.Next(9, 70, proof));
	EXPECT_EQ(proof.frame, 200u);
	ASSERT_TRUE(proofs.Next(9, 71, proof));
	EXPECT_EQ(proof.frame, 200u);
}

TEST(GenOnlineBridgeTest, ProofRequestsAndReceivedProofsBelongToTheirMatch)
{
	ProofBook proofs;
	proofs.Request(9, 70, 150);
	EXPECT_TRUE(proofs.TakeRequests(8).empty());
	const auto requests = proofs.TakeRequests(9);
	ASSERT_EQ(requests.size(), 1u);
	EXPECT_EQ(requests[0], std::make_pair(int64_t(70), uint32_t(150)));
	EXPECT_TRUE(proofs.TakeRequests(9).empty());

	FrameProof received;
	received.frame = 151;
	ASSERT_TRUE(proofs.Receive(9, 70, received));
	proofs.Request(10, 70, 1);
	EXPECT_TRUE(proofs.TakeReceived(9).empty());
	for (int i = 0; i < ProofBook::MaxQueued; ++i)
		ASSERT_TRUE(proofs.Receive(10, 70, received));
	EXPECT_FALSE(proofs.Receive(10, 70, received));
	EXPECT_EQ(proofs.TakeReceived(10).size(), size_t(ProofBook::MaxQueued));
}

TEST(GenOnlineBridgeTest, AProofNamesOnlyItsSenderAndAFrameInTheWindow)
{
	EXPECT_TRUE(ProofNamesFrame(9, 2, 70, 9, 2, 70, 101, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, 2, 70, 8, 2, 70, 101, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, 2, 70, 9, 3, 70, 101, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, 2, 70, 9, 2, 71, 101, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, 2, 70, 9, 2, 70, 614, 100, 514));
	EXPECT_TRUE(ProofNamesFrame(9, 2, 70, 9, 2, 70, 613, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, -1, 70, 9, -1, 70, 101, 100, 514));
}

TEST(GenOnlineBridgeTest, AProofOfTheFrameTheAccuserIsStuckOnApplies)
{
	EXPECT_TRUE(ProofNamesFrame(9, 2, 70, 9, 2, 70, 100, 100, 514));
	EXPECT_FALSE(ProofNamesFrame(9, 2, 70, 9, 2, 70, 99, 100, 514));
	EXPECT_EQ(DecideFrameProof(true, false, true, false, false), FrameProofAction::Ingest);
}

TEST(GenOnlineBridgeTest, AProofOfACompleteFrameStoresOrReplacesUntilItIsSettled)
{
	EXPECT_EQ(DecideFrameProof(false, false, false, false, false), FrameProofAction::Reject);
	EXPECT_EQ(DecideFrameProof(true, false, false, false, false), FrameProofAction::Ingest);
	EXPECT_EQ(DecideFrameProof(true, true, true, false, false), FrameProofAction::Ignore);
	EXPECT_EQ(DecideFrameProof(true, true, true, true, false), FrameProofAction::Ignore);
	EXPECT_EQ(DecideFrameProof(true, true, false, true, false), FrameProofAction::StoreSignature);
	EXPECT_EQ(DecideFrameProof(true, true, false, false, false), FrameProofAction::Replace);
}

TEST(GenOnlineBridgeTest, AHeldCopyWithAValidSignatureIsNeverReplaced)
{
	EXPECT_EQ(DecideFrameProof(true, true, false, false, true), FrameProofAction::Equivocation);
	EXPECT_EQ(DecideFrameProof(true, true, true, false, true), FrameProofAction::Ignore);
}

TEST(GenOnlineBridgeTest, ARepeatedProofRequestIsKeptOnceAndAFullQueueKeepsTheNewest)
{
	ProofBook proofs;
	proofs.Request(9, 70, 150);
	proofs.Request(9, 70, 150);
	proofs.Request(9, 71, 150);
	EXPECT_EQ(proofs.TakeRequests(9).size(), 2u);
	for (uint32_t frame = 0; frame < ProofBook::MaxQueued + 2; ++frame)
		proofs.Request(9, 70, frame);
	const auto requests = proofs.TakeRequests(9);
	ASSERT_EQ(requests.size(), size_t(ProofBook::MaxQueued));
	EXPECT_EQ(requests.front().second, 2u);
	EXPECT_EQ(requests.back().second, uint32_t(ProofBook::MaxQueued + 1));
}

TEST(GenOnlineBridgeTest, ACounterProofGoesOnceToItsPeer)
{
	ProofBook proofs;
	FrameProof counter;
	counter.frame = 299;
	proofs.CounterTo(9, 70, counter);
	FrameProof out;
	EXPECT_FALSE(proofs.NextCounter(9, 71, out));
	EXPECT_FALSE(proofs.NextCounter(8, 70, out));
	ASSERT_TRUE(proofs.NextCounter(9, 70, out));
	EXPECT_EQ(out.frame, 299u);
	EXPECT_FALSE(proofs.NextCounter(9, 70, out));
}

TEST(GenOnlineBridgeTest, TheCounterProofIsTheNewestSignedFrame)
{
	EXPECT_EQ(NewestFrame(100, 200, [](uint32_t frame) { return frame == 150 || frame == 120; }), 150);
	EXPECT_EQ(NewestFrame(0, 10, [](uint32_t frame) { return frame == 0; }), 0);
	EXPECT_EQ(NewestFrame(100, 200, [](uint32_t) { return false; }), -1);
}
