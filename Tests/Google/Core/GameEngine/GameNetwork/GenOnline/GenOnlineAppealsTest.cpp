#include <gtest/gtest.h>

#include "GameNetwork/GenOnline/Realtime/RealtimeAppeals.h"

using namespace GenOnlineRealtime;

namespace
{
MySanctionsResponse Parse(const char* json)
{
	return nlohmann::json::parse(json).get<MySanctionsResponse>();
}
}

TEST(GenOnlineAppeals, Paths)
{
	EXPECT_EQ(RestMySanctionsPath(), "/api/v1/me/sanctions");
	EXPECT_EQ(RestAppealPath(41), "/api/v1/me/sanctions/41/appeal");
	EXPECT_EQ(AppealPageUrl("https://login.example.org"), "https://login.example.org/profile/appeals");
}

TEST(GenOnlineAppeals, ListReadsSanctionsWithAndWithoutAppeal)
{
	const MySanctionsResponse response = Parse(
		"{\"sanctions\":["
		"{\"id\":42,\"type\":\"ban\",\"reason\":null,\"created_at\":\"2026-12-18T10:00:00Z\",\"expires_at\":null,\"lifted_at\":null,\"active\":true,\"can_appeal\":true,\"appeal\":null},"
		"{\"id\":41,\"type\":\"mute\",\"reason\":\"spam\",\"created_at\":\"2026-12-01T10:00:00Z\",\"expires_at\":\"2026-12-02T10:00:00Z\",\"active\":false,\"can_appeal\":false,"
		"\"appeal\":{\"id\":7,\"sanction_id\":41,\"status\":\"upheld\",\"text\":\"Sorry\",\"created_at\":\"2026-12-01T11:00:00Z\",\"decided_at\":\"2026-12-01T12:00:00Z\",\"decision_reason\":\"stands\"}}]}");
	ASSERT_EQ(response.sanctions.size(), 2u);
	EXPECT_EQ(response.sanctions[0].id, 42);
	EXPECT_FALSE(response.sanctions[0].reason.has_value());
	EXPECT_FALSE(response.sanctions[0].expires_at.has_value());
	EXPECT_TRUE(response.sanctions[0].can_appeal);
	EXPECT_FALSE(response.sanctions[0].appeal.has_value());
	ASSERT_TRUE(response.sanctions[1].appeal.has_value());
	EXPECT_EQ(response.sanctions[1].appeal->status, "upheld");
	EXPECT_EQ(response.sanctions[1].appeal->decision_reason, std::optional<std::string>("stands"));
	EXPECT_EQ(response.sanctions[1].expires_at, std::optional<std::string>("2026-12-02T10:00:00Z"));
}

TEST(GenOnlineAppeals, TheActiveBanIsTheNewestActiveBan)
{
	const MySanctionsResponse response = Parse(
		"{\"sanctions\":["
		"{\"id\":44,\"type\":\"mute\",\"active\":true,\"can_appeal\":true},"
		"{\"id\":43,\"type\":\"ban\",\"active\":true,\"can_appeal\":false},"
		"{\"id\":42,\"type\":\"ban\",\"active\":true,\"can_appeal\":true},"
		"{\"id\":41,\"type\":\"ban\",\"active\":false,\"can_appeal\":true}]}");
	const std::optional<MySanction> ban = ActiveBanOf(response);
	ASSERT_TRUE(ban.has_value());
	EXPECT_EQ(ban->id, 43);
	EXPECT_FALSE(ActiveBanOf(Parse("{\"sanctions\":[{\"id\":41,\"type\":\"ban\",\"active\":false,\"can_appeal\":true}]}")).has_value());
	EXPECT_FALSE(ActiveBanOf(Parse("{\"sanctions\":[]}")).has_value());
}

TEST(GenOnlineAppeals, TheBodyCarriesTheTrimmedText)
{
	AppealBody body;
	EXPECT_EQ(BuildAppealBody("  It was my brother.\n", body), AppealInput::Ok);
	EXPECT_EQ(body.text, "It was my brother.");
	EXPECT_EQ(nlohmann::json(body).dump(), "{\"text\":\"It was my brother.\"}");

	AppealBody untouched;
	EXPECT_EQ(BuildAppealBody(" \t\r\n", untouched), AppealInput::Empty);
	EXPECT_TRUE(untouched.text.empty());
}

TEST(GenOnlineAppeals, TheLengthCountsCharacters)
{
	AppealBody body;
	// Each of these characters takes two UTF-8 bytes.
	std::string full;
	for (int i = 0; i < APPEAL_TEXT_MAX; ++i)
	{
		full += "\xC3\xA9";
	}
	EXPECT_EQ(BuildAppealBody(full, body), AppealInput::Ok);
	EXPECT_EQ(BuildAppealBody(full + "a", body), AppealInput::TooLong);
}

TEST(GenOnlineAppeals, StateTexts)
{
	MyAppeal appeal;
	appeal.status = "open";
	EXPECT_EQ(AppealStateText(appeal), "Your appeal is waiting for a moderator.");
	appeal.status = "upheld";
	appeal.decision_reason = std::string("The hack was yours.");
	EXPECT_EQ(AppealStateText(appeal), "Your appeal was declined, so the ban stays.\nAnswer: The hack was yours.");
	appeal.status = "lifted";
	appeal.decision_reason.reset();
	EXPECT_EQ(AppealStateText(appeal), "Your appeal was accepted and the ban is lifted. Sign in again to play.");
	appeal.status = "shortened";
	EXPECT_EQ(AppealStateText(appeal), "Your appeal was accepted and the ban is shortened.");
	appeal.status = "withdrawn";
	EXPECT_EQ(AppealStateText(appeal), "Your appeal has the state withdrawn.");
}
