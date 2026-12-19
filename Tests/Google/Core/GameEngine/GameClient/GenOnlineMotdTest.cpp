#include <gtest/gtest.h>
#include <string>

#include "GameClient/GenOnlineChatWrap.h"
#include "GameClient/GenOnlineMotd.h"
#include "WW3D2/render2dsentence.h"

namespace
{

const Color White = GameMakeColor(255, 255, 255, 255);

// The line with each span marker written as {c:RRGGBB}, {s:N} or {r}, so a test reads the whole row at once.
std::wstring Show(const UnicodeString &line)
{
	std::wstring out;
	const WideChar *p = line.str();
	while (*p != 0)
	{
		const int length = Sentence_Span_Length(p);
		if (length == 4)
		{
			wchar_t buffer[16];
			swprintf(buffer, 16, L"{c:%02X%02X%02X}", p[1] - SENTENCE_SPAN_CHANNEL, p[2] - SENTENCE_SPAN_CHANNEL, p[3] - SENTENCE_SPAN_CHANNEL);
			out += buffer;
		}
		else if (length == 2)
		{
			out += L"{s:" + std::to_wstring(p[1] - SENTENCE_SPAN_CHANNEL) + L"}";
		}
		else if (length == 1)
		{
			out += L"{r}";
		}
		else
		{
			out += *p;
			++p;
			continue;
		}
		p += length;
	}
	return out;
}

std::wstring Row(const wchar_t *line)
{
	return Show(GenOnlineMotdLine(UnicodeString(line), White).text);
}

} // namespace

TEST(GenOnlineMotdTest, PlainLineStaysAsWritten)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"  Thanks for testing.\r"), White);
	EXPECT_EQ(Show(row.text), L"Thanks for testing.");
	EXPECT_EQ(row.color, White);
}

TEST(GenOnlineMotdTest, EmptyLineIsABlankRow)
{
	EXPECT_EQ(Row(L""), L" ");
}

TEST(GenOnlineMotdTest, HeadingIsBoldInTheNoticeColour)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"# Community rules"), White);
	EXPECT_EQ(Show(row.text), L"{s:2}Community rules");
	EXPECT_EQ(row.color, GameMakeColor(255, 194, 15, 255));
}

TEST(GenOnlineMotdTest, EscapedHashIsText)
{
	EXPECT_EQ(Row(L"\\# 1 rule"), L"# 1 rule");
}

TEST(GenOnlineMotdTest, RetailColourPrefixStillColoursTheLine)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"\\ffff8800Notes"), White);
	EXPECT_EQ(Show(row.text), L"Notes");
	EXPECT_EQ(row.color, GameMakeColor(255, 136, 0, 255));
	EXPECT_EQ(Row(L"\\\\path"), L"\\path");
}

TEST(GenOnlineMotdTest, RoleAndHexColoursAreSpans)
{
	EXPECT_EQ(Row(L"Visit [c=error]now[/c] or [c=#00FF7f]later[/c]."),
		L"Visit {r}{c:FF5E5E}now{r} or {r}{c:00FF7F}later{r}.");
}

TEST(GenOnlineMotdTest, ColoursNestAndPopBack)
{
	EXPECT_EQ(Row(L"[c=notice]a[c=error]b[/c]c[/c]d"), L"{c:FFC20F}a{r}{c:FF5E5E}b{r}{c:FFC20F}c{r}d");
}

TEST(GenOnlineMotdTest, LinkAndBold)
{
	EXPECT_EQ(Row(L"See [link]playgenerals.online[/link] [b]now[/b]"),
		L"See {r}{c:626DFA}playgenerals.online{r} {r}{s:2}now");
}

TEST(GenOnlineMotdTest, ClosingTagsOnlyCloseTheirOwnKind)
{
	EXPECT_EQ(Row(L"[link]a[/c]b[/link]c"), L"{c:626DFA}a[/c]b{r}c");
	EXPECT_EQ(Row(L"[c=error]a[/link]b[/c]"), L"{c:FF5E5E}a[/link]b");
	EXPECT_EQ(Row(L"a[/b]b"), L"a[/b]b");
}

TEST(GenOnlineMotdTest, HeadingStaysBoldAfterClosingBold)
{
	EXPECT_EQ(Row(L"# A [b]b[/b] c"), L"{s:2}A b c");
}

TEST(GenOnlineMotdTest, UnknownTagsAndDoubledBracketShowAsText)
{
	EXPECT_EQ(Row(L"[[x] [c=nope]y[/c] [img=1] [c=red"), L"[x] [c=nope]y[/c] [img=1] [c=red");
}

TEST(GenOnlineMotdTest, InjectedSpanMarkersAreRemoved)
{
	UnicodeString line(L"a");
	line.concat((WideChar)SENTENCE_SPAN_COLOR);
	line.concat((WideChar)(SENTENCE_SPAN_CHANNEL + 255));
	line.concat((WideChar)(SENTENCE_SPAN_CHANNEL));
	line.concat((WideChar)(SENTENCE_SPAN_CHANNEL));
	line.concat(L"b");
	EXPECT_EQ(Show(GenOnlineMotdLine(line, White).text), L"ab");
}

TEST(GenOnlineMotdTest, SplitsRowsOnNewlines)
{
	std::vector<GenOnlineMotdRow> rows;
	GenOnlineMotdRows(AsciiString("# Title\r\nline [c=success]ok[/c]\n"), White, rows);
	ASSERT_EQ(rows.size(), 3u);
	EXPECT_EQ(Show(rows[0].text), L"{s:2}Title");
	EXPECT_EQ(Show(rows[1].text), L"line {r}{c:5FD38A}ok");
	EXPECT_EQ(Show(rows[2].text), L" ");
}

TEST(GenOnlineMotdTest, EmptyLinesAreBlankRows)
{
	std::vector<GenOnlineMotdRow> rows;
	GenOnlineMotdRows(AsciiString("a\n\nb"), White, rows);
	ASSERT_EQ(rows.size(), 3u);
	EXPECT_EQ(Show(rows[0].text), L"a");
	EXPECT_EQ(Show(rows[1].text), L" ");
	EXPECT_EQ(Show(rows[2].text), L"b");
}

namespace
{
const char *const ImageId = "0123456789abcdef0123456789abcdef";
}

TEST(GenOnlineMotdTest, ImageLineIsExactAfterTrimming)
{
	AsciiString id;
	EXPECT_TRUE(GenOnlineMotdImageLine(UnicodeString(L"  [img=0123456789abcdef0123456789abcdef]\r"), id));
	EXPECT_STREQ(id.str(), ImageId);
}

TEST(GenOnlineMotdTest, ImageLineRejectsOtherForms)
{
	AsciiString id;
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789ABCDEF0123456789abcdef]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcde]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef0]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"text [img=0123456789abcdef0123456789abcdef]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdeg]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[IMG=0123456789abcdef0123456789abcdef]"), id));
}

TEST(GenOnlineMotdTest, OnlyTheFirstFourImageLinesAreImageRows)
{
	std::vector<GenOnlineMotdRow> rows;
	GenOnlineMotdRows(AsciiString("[img=0123456789abcdef0123456789abcdef]\n[img=0123456789abcdef0123456789abcdef]\n[img=0123456789abcdef0123456789abcdef]\n[img=0123456789abcdef0123456789abcdef]\n[img=0123456789abcdef0123456789abcdef]\ntext\n"), White, rows);
	ASSERT_EQ(rows.size(), 7u);
	for (int i = 0; i < 4; ++i)
	{
		EXPECT_STREQ(rows[i].imageId.str(), ImageId);
		EXPECT_EQ(Show(rows[i].text), L" ");
	}
	EXPECT_TRUE(rows[4].imageId.isEmpty());
	EXPECT_EQ(Show(rows[4].text), L"[img=0123456789abcdef0123456789abcdef]");
	EXPECT_TRUE(rows[5].imageId.isEmpty());
}

TEST(GenOnlineMotdTest, ImageLineTakesAnAlignment)
{
	AsciiString id;
	Int align = 5;
	EXPECT_TRUE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef]"), id, &align));
	EXPECT_EQ(align, 0);
	EXPECT_TRUE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef left]"), id, &align));
	EXPECT_EQ(align, -1);
	EXPECT_TRUE(GenOnlineMotdImageLine(UnicodeString(L" [img=0123456789abcdef0123456789abcdef right] "), id, &align));
	EXPECT_EQ(align, 1);
	EXPECT_TRUE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef center]"), id, &align));
	EXPECT_EQ(align, 0);
	EXPECT_STREQ(id.str(), ImageId);
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef  left]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef Left]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdef top]"), id));
	EXPECT_FALSE(GenOnlineMotdImageLine(UnicodeString(L"[img=0123456789abcdef0123456789abcdefleft]"), id));
}

TEST(GenOnlineMotdTest, ImageRowsCarryTheirAlignment)
{
	std::vector<GenOnlineMotdRow> rows;
	GenOnlineMotdRows(AsciiString("[img=0123456789abcdef0123456789abcdef right]\n[img=0123456789abcdef0123456789abcdef]"), White, rows);
	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(rows[0].align, 1);
	EXPECT_EQ(rows[1].align, 0);
}

TEST(GenOnlineMotdTest, LinkUrlTakesOnlySafeWebAddresses)
{
	EXPECT_TRUE(GenOnlineMotdLinkUrl(UnicodeString(L"https://generals.online")));
	EXPECT_TRUE(GenOnlineMotdLinkUrl(UnicodeString(L"HTTPS://generals.online/news?id=4#top")));
	EXPECT_TRUE(GenOnlineMotdLinkUrl(UnicodeString(L"https://generals.online/a@b")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"http://generals.online")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https:///path")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://user@evil.example")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://a b")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://a\"b")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://a|calc")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"file:///C:/Windows")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"javascript:alert(1)")));
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(L"https://caf\u00e9.example")));
	std::wstring longUrl = L"https://a.example/" + std::wstring(500, L'x');
	EXPECT_FALSE(GenOnlineMotdLinkUrl(UnicodeString(longUrl.c_str())));
}

TEST(GenOnlineMotdTest, LinkWithAddressOpensItAndShowsItsText)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"Read [link=https://generals.online/news]the news[/link]"), White);
	EXPECT_EQ(Show(row.text), L"Read {r}{c:626DFA}the news");
	EXPECT_STREQ(row.linkUrl.str(), "https://generals.online/news");
}

TEST(GenOnlineMotdTest, LinkThatShowsAnAddressOpensIt)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"[link][b]https://generals.online[/b][/link]"), White);
	EXPECT_STREQ(row.linkUrl.str(), "https://generals.online");
	EXPECT_TRUE(GenOnlineMotdLine(UnicodeString(L"See [link]playgenerals.online[/link]"), White).linkUrl.isEmpty());
}

TEST(GenOnlineMotdTest, FirstLinkOfALineCounts)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"[link=https://a.example]a[/link] [link=https://b.example]b[/link]"), White);
	EXPECT_STREQ(row.linkUrl.str(), "https://a.example");
}

TEST(GenOnlineMotdTest, LinkWithAnUnsafeAddressShowsAsWritten)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"[link=file:///C:/x]a[/link]"), White);
	EXPECT_EQ(Show(row.text), L"[link=file:///C:/x]a[/link]");
	EXPECT_TRUE(row.linkUrl.isEmpty());
}

TEST(GenOnlineMotdTest, TextSitsAtTheLeftUnlessTheLineNamesASide)
{
	EXPECT_EQ(GenOnlineMotdLine(UnicodeString(L"Plain"), White).align, -1);
	const GenOnlineMotdRow centre = GenOnlineMotdLine(UnicodeString(L"[center] Welcome [link=https://a.example]in[/link] [/center]"), White);
	EXPECT_EQ(centre.align, 0);
	EXPECT_EQ(Show(centre.text), L"Welcome {r}{c:626DFA}in");
	EXPECT_STREQ(centre.linkUrl.str(), "https://a.example");
	EXPECT_EQ(GenOnlineMotdLine(UnicodeString(L"[RIGHT]x"), White).align, 1);
	EXPECT_EQ(GenOnlineMotdLine(UnicodeString(L"[left]x[/left]"), White).align, -1);
	EXPECT_EQ(Row(L"[left]x[/left]"), L"x");
}

TEST(GenOnlineMotdTest, AlignedHeadingAndColourCodeStillWork)
{
	const GenOnlineMotdRow heading = GenOnlineMotdLine(UnicodeString(L"[center]# Rules"), White);
	EXPECT_EQ(heading.align, 0);
	EXPECT_EQ(Show(heading.text), L"{s:2}Rules");
	EXPECT_EQ(heading.color, GameMakeColor(255, 194, 15, 255));
	const GenOnlineMotdRow coloured = GenOnlineMotdLine(UnicodeString(L"[right]\\ffff8800Notes"), White);
	EXPECT_EQ(coloured.align, 1);
	EXPECT_EQ(coloured.color, GameMakeColor(255, 136, 0, 255));
}

TEST(GenOnlineMotdTest, AlignTagsElsewhereShowAsWritten)
{
	EXPECT_EQ(Row(L"a [center]b[/center]"), L"a [center]b[/center]");
	EXPECT_EQ(Row(L"[/center]a"), L"[/center]a");
	EXPECT_EQ(Row(L"[center]a[/right]"), L"a[/right]");
	EXPECT_EQ(GenOnlineMotdLine(UnicodeString(L"[center]"), White).align, 0);
}

namespace
{
Int CharCount(const UnicodeString &line)
{
	return GenOnlineStripSpans(line).getLength();
}

std::vector<std::wstring> Wrap(const UnicodeString &text, Int width)
{
	std::vector<UnicodeString> lines;
	GenOnlineWrapSpanText(text, width, CharCount, lines);
	std::vector<std::wstring> shown;
	for (const UnicodeString &line : lines)
		shown.push_back(Show(line));
	return shown;
}
}

TEST(GenOnlineMotdTest, WrapBreaksAtSpacesWithinTheWidth)
{
	EXPECT_EQ(Wrap(UnicodeString(L"aa bb cc dd"), 5), (std::vector<std::wstring>{ L"aa bb", L"cc dd" }));
	EXPECT_EQ(Wrap(UnicodeString(L"aa bb"), 0), (std::vector<std::wstring>{ L"aa bb" }));
	EXPECT_EQ(Wrap(UnicodeString(L"abcdefgh ij"), 4), (std::vector<std::wstring>{ L"abcdefgh", L"ij" }));
	EXPECT_EQ(Wrap(UnicodeString(L""), 4), (std::vector<std::wstring>{ L"" }));
}

TEST(GenOnlineMotdTest, WrappedLinesKeepTheirColours)
{
	const GenOnlineMotdRow row = GenOnlineMotdLine(UnicodeString(L"[center]aa [c=error]bb cc[/c] dd"), White);
	EXPECT_EQ(Wrap(row.text, 5), (std::vector<std::wstring>{ L"aa {c:FF5E5E}bb", L"{c:FF5E5E}cc{r} dd" }));
}
