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
