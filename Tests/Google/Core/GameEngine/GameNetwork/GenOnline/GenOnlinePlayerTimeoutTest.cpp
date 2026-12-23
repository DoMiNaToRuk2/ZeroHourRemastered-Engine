#include <gtest/gtest.h>

#include "GameNetwork/GenOnline/PlayerTimeout.h"

TEST(GenOnlinePlayerTimeout, APlayerInsideItsTimeoutIsReset)
{
	EXPECT_FALSE(TimedOutPlayerStaysOut(59999, 0, 60000, 0));
}

TEST(GenOnlinePlayerTimeout, ASilentPlayerPastItsTimeoutStaysOut)
{
	EXPECT_TRUE(TimedOutPlayerStaysOut(161000, 100000, 60000, 99000));
	EXPECT_TRUE(TimedOutPlayerStaysOut(160000, 100000, 60000, 100000));
}

TEST(GenOnlinePlayerTimeout, APlayerLastHeardJustAfterTheTimeoutStartedStaysOut)
{
	EXPECT_TRUE(TimedOutPlayerStaysOut(161000, 100000, 60000, 100010));
}

TEST(GenOnlinePlayerTimeout, APlayerNeverHeardStaysOut)
{
	EXPECT_TRUE(TimedOutPlayerStaysOut(161000, 100000, 60000, 0));
}

TEST(GenOnlinePlayerTimeout, APlayerHeardDuringTheLastTimeoutLengthIsReset)
{
	EXPECT_FALSE(TimedOutPlayerStaysOut(161000, 100000, 60000, 150000));
}
