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
