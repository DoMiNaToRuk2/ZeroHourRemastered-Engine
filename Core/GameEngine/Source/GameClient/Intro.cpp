/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "PreRTS.h"
#include "GameClient/Intro.h"

#include "Common/FramePacer.h"
#include "Common/GameLOD.h"
#include "Common/RemasterComfort.h"	// 0 Hour Remastered: RemasterSkipIntro, RemasterLogoIntro
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

#include "GameClient/Display.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/GameText.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GlobalLanguage.h"
#include "GameClient/Image.h"
#include "GameClient/VideoPlayer.h"	// 0 Hour Remastered (logo intro): register our movie entry

extern HWND ApplicationHWnd;	// 0 Hour Remastered (logo intro): the game window (is it in front?)

namespace
{
	// 0 Hour Remastered (logo intro): the intro that is showing our logo movie right now (nullptr otherwise), and
	// whether the logo movie was already started in this run of the game (it plays once per game start, never again).
	const Intro* s_remasterLogoIntro = nullptr;
	bool s_remasterLogoPlayedThisSession = false;

	// 0 Hour Remastered (logo intro): only a real Esc / Space / click from the player skips the movie. A skip input counts
	// when it was pressed AND released while the logo played, and the press came while the game window had been in front
	// for at least kRemasterLogoFocusSettleMs (so the click that brings the window to the front, a button or key released
	// that was pressed before the movie or in another window, or keys typed while the window was behind do nothing).
	// The time is counted from the movie's start at the earliest: keys and clicks that waited in the input queue while the
	// game was loading (blocked) arrive in the movie's first frames as a press + release within a few ms - r25_1 saw a
	// queued Space "skip" the logo after 31 ms - so nothing pressed in the first kRemasterLogoFocusSettleMs counts.
	const UnsignedInt kRemasterLogoFocusSettleMs = 500;
	unsigned s_remasterLogoPressMask = 0;		// skip inputs pressed (validly) during the logo, waiting for their release
	bool s_remasterLogoFocused = false;			// was the game window in front at the last check
	UnsignedInt s_remasterLogoFocusSinceMs = 0;	// since when it is in front
	int s_remasterLogoStrayLogs = 0;			// at most a few "ignored" log lines per run
	const char* s_remasterLogoSkipInput = "Esc";	// what skipped it (for the log line)

	// 0 Hour Remastered (logo intro + TheSuperHackers credit): the logo movie carries the "Game improved by THE SUPER HACKERS"
	// credit (with the China Hacker portrait) in its bottom-right corner from ~1.6 s to the end. When the movie was on screen
	// long enough to show it (played to the end, or skipped after kRemasterLogoCreditShownMs), the separate credit screen is
	// not shown again; in every other case (logo intro off, movie missing / cannot be played, 32-bit Bink build, skipped
	// before the credit appeared) the original credit screen stays exactly as before.
	const UnsignedInt kRemasterLogoCreditShownMs = 2000;

	const char* remasterLogoInputName(int input)
	{
		switch (input)
		{
		case RemasterLogoInput_LeftButton: return "left click";
		case RemasterLogoInput_RightButton: return "right click";
		case RemasterLogoInput_Space: return "Space";
		default: return "Esc";
		}
	}

	bool remasterLogoTrackFocus(UnsignedInt now)
	{
		const bool focused = ApplicationHWnd != nullptr && ::GetForegroundWindow() == ApplicationHWnd;
		if (focused && !s_remasterLogoFocused)
			s_remasterLogoFocusSinceMs = now;
		if (!focused)
			s_remasterLogoPressMask = 0;	// the window went behind: a half-done press no longer counts
		s_remasterLogoFocused = focused;
		return focused;
	}
}

bool RemasterLogoIntro_IsPlaying()
{
	return s_remasterLogoIntro != nullptr && TheDisplay != nullptr && TheDisplay->isMoviePlaying();
}

bool RemasterLogoIntro_HandleInput(int input, bool isPress)
{
	if (s_remasterLogoIntro == nullptr)
		return false;
	const UnsignedInt now = timeGetTime();
	const bool focused = remasterLogoTrackFocus(now);
	const unsigned bit = 1u << input;
	if (isPress)
	{
		if (focused && now - s_remasterLogoFocusSinceMs >= kRemasterLogoFocusSettleMs)
		{
			s_remasterLogoPressMask |= bit;
		}
		else if (s_remasterLogoStrayLogs < 4)
		{
			++s_remasterLogoStrayLogs;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: ignored a %s press (game window %s, in front for %u ms)",
				remasterLogoInputName(input), focused ? "in front" : "behind", focused ? now - s_remasterLogoFocusSinceMs : 0u);
		}
		return false;
	}
	if (s_remasterLogoPressMask & bit)
	{
		s_remasterLogoPressMask = 0;
		s_remasterLogoSkipInput = remasterLogoInputName(input);
		return true;
	}
	if (s_remasterLogoStrayLogs < 4)
	{
		++s_remasterLogoStrayLogs;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: ignored a %s release without its press during the logo (game window %s)",
			remasterLogoInputName(input), focused ? "in front" : "behind");
	}
	return false;
}


Intro::DisplayEntity::~DisplayEntity()
{
	TheDisplayStringManager->freeDisplayString(displayString);
}

Intro::Intro()
	: m_currentState(IntroState_Start)
	, m_allowedStateFlags(0)
	, m_waitUntilMs(0)
	, m_fadeValue(0.0f)
	, m_remasterLogoStartMs(0)
{
	// 0 Hour Remastered (logo intro): with RemasterLogoIntro on (launcher "Logo intro at start"; off when missing) our logo
	// movie plays first, once per game start - also when the start-up logos are skipped. Never for headless runs,
	// replays / autotests (they clear m_playIntro, as does the game's own -nologo) or a map started from the command line.
	if (RemasterLogoIntro_On() && !s_remasterLogoPlayedThisSession && TheGlobalData->m_playIntro
		&& !TheGlobalData->m_headless && TheGlobalData->m_initialFile.isEmpty())
	{
		m_allowedStateFlags |= 1u << IntroState_RemasterLogoMovie;
	}

	// 0 Hour Remastered (comfort options): with RemasterSkipIntro on (the player's own choice in the launcher; off by
	// default, so the logos play as always) no logo stage is allowed and the first update goes straight to the menu,
	// exactly as the game's own -nologo switch does.
	if (RemasterSkipIntro_On())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSkipIntro: on (start-up logos skipped, straight to the main menu)");
		return;
	}

	if (TheGlobalData->m_playIntro)
	{
		// Please be kind and do not remove the EA logo movie. This game was built by EA. It lasts just 3 seconds.
		m_allowedStateFlags |= 1u << IntroState_EALogoMovie;
		// Please be kind and do not remove the custom logo screen when building on top of the work of The Super Hackers.
		// 0 Hour Remastered: the same credit ("Game improved by THE SUPER HACKERS" + the China Hacker portrait) is also inside
		// our logo movie (bottom-right corner, from ~1.6 s). Only when that movie really showed it is this screen left out
		// (see remasterLogoCreditShown); otherwise - logo intro off, movie missing, 32-bit - this screen plays as always.
		m_allowedStateFlags |= 1u << IntroState_TheSuperHackersWait;
		m_allowedStateFlags |= 1u << IntroState_TheSuperHackers;
        // Please be kind and do not remove the custom logo screen when building a client that includes GeneralsOnline.
        m_allowedStateFlags |= 1u << IntroState_GOWait;
        m_allowedStateFlags |= 1u << IntroState_GO;
	}

	if (TheGlobalData->m_playSizzle)
	{
		if (TheGlobalData->m_playIntro)
			m_allowedStateFlags |= 1u << IntroState_SizzleMovieWait;

		m_allowedStateFlags |= 1u << IntroState_SizzleMovie;
	}
}

void Intro::enterNextState()
{
	Int currentState = m_currentState;
	while (currentState < IntroState_Done)
	{
		++currentState;
		if (m_allowedStateFlags & (1u << currentState))
			break;
	}

	m_currentState = static_cast<IntroState>(currentState);
}

void Intro::update()
{
	if (m_currentState == IntroState_RemasterLogoMovie && s_remasterLogoIntro == this)
		remasterLogoTrackFocus(timeGetTime());

	if (!TheDisplay->isMoviePlaying() && m_waitUntilMs < timeGetTime())
	{
		if (m_currentState == IntroState_RemasterLogoMovie && s_remasterLogoIntro == this)
		{
			s_remasterLogoIntro = nullptr;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: finished after %u ms", timeGetTime() - m_remasterLogoStartMs);
			remasterLogoCreditShown();
		}

		enterNextState();

		switch (m_currentState)
		{
		case IntroState_RemasterLogoMovie: doRemasterLogoMovie(); break;
		case IntroState_EALogoMovie: doEALogoMovie(); break;
		case IntroState_TheSuperHackersWait: doAsyncWait(800); break;
		case IntroState_TheSuperHackers: doTheSuperHackers(); break;
        case IntroState_GOWait: doAsyncWait(1200); break;
        case IntroState_GO: doGeneralsOnlineLogo(); break;
		case IntroState_SizzleMovieWait: doAsyncWait(1000); break;
		case IntroState_SizzleMovie: doSizzleMovie(); break;
		case IntroState_Done: doPostIntro(); break;
		}
	}
}

void Intro::draw()
{
	switch (m_currentState)
	{
		case IntroState_TheSuperHackers: drawDisplayEntities(); break;
		case IntroState_GO: drawDisplayEntities(); break;
	}
}

Bool Intro::skipCurrentIntroStage()
{
	// Aborts waits, stops movies and skips waiting states

	Bool isSkipping = !isDone();

	m_waitUntilMs = 0;

	switch (m_currentState)
	{
	case IntroState_RemasterLogoMovie:
		if (s_remasterLogoIntro == this)
		{
			s_remasterLogoIntro = nullptr;
			const UnsignedInt shownMs = timeGetTime() - m_remasterLogoStartMs;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: skipped by the player after %u ms (%s)", shownMs, s_remasterLogoSkipInput);
			if (shownMs >= kRemasterLogoCreditShownMs)
				remasterLogoCreditShown();
		}
		TheDisplay->stopMovie();
		enterNextState();
		break;

	case IntroState_EALogoMovie:
	case IntroState_SizzleMovie:
		TheDisplay->stopMovie();
		enterNextState();
		break;

	case IntroState_TheSuperHackers:
		enterNextState();
		break;

	case IntroState_GO:
		enterNextState();
		break;
	}

	return isSkipping;
}

// 0 Hour Remastered (logo intro + TheSuperHackers credit): the movie showed the credit, so the separate credit screen
// (and its wait) is left out of this start-up.
void Intro::remasterLogoCreditShown()
{
	const UnsignedInt creditStages = (1u << IntroState_TheSuperHackersWait) | (1u << IntroState_TheSuperHackers);
	if (m_allowedStateFlags & creditStages)
	{
		m_allowedStateFlags &= ~creditStages;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: TheSuperHackers credit was shown inside the logo movie, separate credit screen left out");
	}
}

// 0 Hour Remastered (logo intro): the Zero Hour Remastered logo movie (Data\Movies\ZHR_LogoIntro.mp4), full screen in its
// own aspect (the display draws black bars on other screen shapes), with sound through the normal movie sound path and
// volume. A missing file, or a player that cannot decode it (the 32-bit Bink player), simply moves on to the next stage.
void Intro::doRemasterLogoMovie()
{
	s_remasterLogoPlayedThisSession = true;
	if (TheVideoPlayer == nullptr)
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: no video player, skipped");
		return;
	}
	if (TheVideoPlayer->getVideo(REMASTER_LOGO_INTRO_MOVIE_NAME) == nullptr)
	{
		Video video;
		video.m_filename = REMASTER_LOGO_INTRO_MOVIE_FILE;
		video.m_internalName = REMASTER_LOGO_INTRO_MOVIE_NAME;
		TheVideoPlayer->addVideo(&video);
	}
	TheDisplay->playMovie(REMASTER_LOGO_INTRO_MOVIE_NAME);
	if (!TheDisplay->isMoviePlaying())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: Data\\Movies\\%s missing or cannot be played, skipped", REMASTER_LOGO_INTRO_MOVIE_FILE);
		return;
	}
	s_remasterLogoIntro = this;
	m_remasterLogoStartMs = timeGetTime();
	// Skip filter: no press seen yet; a press counts only once the window has been in front for kRemasterLogoFocusSettleMs
	// during the movie (window already in front now -> from now on), so input queued while loading cannot skip it.
	s_remasterLogoPressMask = 0;
	s_remasterLogoSkipInput = "Esc";
	s_remasterLogoFocused = false;
	remasterLogoTrackFocus(m_remasterLogoStartMs);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterLogoIntro: playing Data\\Movies\\%s (screen %dx%d)", REMASTER_LOGO_INTRO_MOVIE_FILE,
		TheDisplay->getWidth(), TheDisplay->getHeight());
}

void Intro::doEALogoMovie()
{
	if (TheGameLODManager && TheGameLODManager->didMemPass())
		TheDisplay->playMovie("EALogoMovie");
	else
		TheDisplay->playMovie("EALogoMovie640");
}

struct DisplaySetting
{
	DisplaySetting()
		: imageName(nullptr)
		, font("Arial")
		, text(nullptr)
		, centerOffsetY(0)
		, sizeX(10)
		, sizeY(10)
		, bold(false)
		, centered(false)
	{}

	const Char* imageName;
	const Char* font;
	const WideChar* text;
	Int centerOffsetY;
	Int sizeX;
	Int sizeY;
	Bool bold;
	Bool centered;
};

void Intro::doGeneralsOnlineLogo()
{
	m_displayEntities.clear();

    std::vector<DisplaySetting> settings;

    const Real resolutionScale = GlobalLanguage::getResolutionFontSizeScale(GlobalLanguage::ResolutionFontSizeMethod_Strict);
    const Int screenWidth = TheDisplay->getWidth();
    const Int screenHeight = TheDisplay->getHeight();
    Int centerOffsetY = -(screenHeight * 0.05f);

    // "Consolas" is Windows Vista native, can be installed in 2000, XP

    {
        // Pretext
        m_unicodeStrings[0] = TheGameText->FETCH_OR_SUBSTITUTE("CREDITS:CustomIntroPretext", L"Modernized Multiplayer Experience by");
        DisplaySetting setting;
        setting.font = "Consolas";
        setting.text = m_unicodeStrings[0].str();
        setting.sizeY = 16;
        centerOffsetY -= setting.sizeY * resolutionScale * 2;
        setting.centerOffsetY = centerOffsetY;
        centerOffsetY += setting.sizeY * resolutionScale * 2;
        setting.bold = false;
        setting.centered = true;
        settings.push_back(setting);
    }
    {
        // Team name
        DisplaySetting setting;
        setting.font = "Consolas";
        setting.text = L"GeneralsOnline";
        setting.sizeY = 32;
        setting.centerOffsetY = centerOffsetY;
        centerOffsetY += setting.sizeY * resolutionScale * 2;
        setting.bold = true;
        setting.centered = true;
        settings.push_back(setting);
    }

	// Website
	DisplaySetting setting;
	setting.font = "Consolas";
	setting.text = L"www.playgenerals.online";
	setting.sizeY = 16;
	setting.centerOffsetY = centerOffsetY;
	centerOffsetY += setting.sizeY * resolutionScale * 2;
	setting.bold = false;
	setting.centered = true;
	settings.push_back(setting);

    {
        // globe image
        DisplaySetting setting;
        setting.imageName = "GlobalGen";
        setting.centerOffsetY = centerOffsetY;
        setting.sizeX = (Int)(124 * 0.50f);
        setting.sizeY = (Int)(124 * 0.50f);
        settings.push_back(setting);
    }

    m_displayEntities.resize(settings.size());

    for (size_t i = 0; i < m_displayEntities.size(); ++i)
    {
        const DisplaySetting& s = settings[i];
        DisplayEntity& e = m_displayEntities[i];
        e.sizeX = Int(s.sizeX * resolutionScale);
        e.sizeY = Int(s.sizeY * resolutionScale);

        if (s.text != nullptr)
        {
            e.displayString = TheDisplayStringManager->newDisplayString();
            e.displayString->setText(s.text);
            e.displayString->setFont(TheFontLibrary->getFont(s.font, e.sizeY, s.bold));
            e.displayString->setWordWrap(screenWidth);
        }

        if (s.imageName != nullptr)
        {
            e.image = TheMappedImageCollection->findImageByName(s.imageName);
        }

        e.centerOffsetY = s.centerOffsetY;
    }

    doAsyncWait(3000);
    m_fadeValue = 0.0f;
}

void Intro::doTheSuperHackers()
{
	// 0 Hour Remastered: one log line, so tests can see whether the separate credit screen came (see remasterLogoCreditShown).
	NetworkLog(ELogVerbosity::LOG_RELEASE, "Intro: TheSuperHackers credit screen shown");
	std::vector<DisplaySetting> settings;

	const Real resolutionScale = GlobalLanguage::getResolutionFontSizeScale(GlobalLanguage::ResolutionFontSizeMethod_Strict);
	const Int screenWidth = TheDisplay->getWidth();
	const Int screenHeight = TheDisplay->getHeight();
	Int centerOffsetY = -(screenHeight * 0.05f);

	// "Consolas" is Windows Vista native, can be installed in 2000, XP

	{
		// Pretext
		m_unicodeStrings[0] = TheGameText->FETCH_OR_SUBSTITUTE("CREDITS:CustomIntroPretext", L"Game improved by");
		DisplaySetting setting;
		setting.font = "Consolas";
		setting.text = m_unicodeStrings[0].str();
		setting.sizeY = 16;
		centerOffsetY -= setting.sizeY * resolutionScale * 2;
		setting.centerOffsetY = centerOffsetY;
		centerOffsetY += setting.sizeY * resolutionScale * 2;
		setting.bold = false;
		setting.centered = true;
		settings.push_back(setting);
	}
	{
		// Team name
		DisplaySetting setting;
		setting.font = "Consolas";
		setting.text = L"THE SUPER HACKERS";
		setting.sizeY = 32;
		setting.centerOffsetY = centerOffsetY;
		centerOffsetY += setting.sizeY * resolutionScale * 2;
		setting.bold = true;
		setting.centered = true;
		settings.push_back(setting);
	}
	if constexpr (false)
	{
		// Website
		DisplaySetting setting;
		setting.font = "Consolas";
		setting.text = L"thesuperhackers.org";
		setting.sizeY = 16;
		setting.centerOffsetY = centerOffsetY;
		centerOffsetY += setting.sizeY * resolutionScale * 2;
		setting.bold = false;
		setting.centered = true;
		settings.push_back(setting);
	}
	{
		// China Hacker image
		DisplaySetting setting;
		setting.imageName = "SNHacker2_L";
		setting.centerOffsetY = centerOffsetY;
		setting.sizeX = (Int)(122 * 0.50f);
		setting.sizeY = (Int)(98 * 0.50f);
		settings.push_back(setting);
	}

	m_displayEntities.resize(settings.size());

	for (size_t i = 0; i < m_displayEntities.size(); ++i)
	{
		const DisplaySetting& s = settings[i];
		DisplayEntity& e = m_displayEntities[i];
		e.sizeX = Int(s.sizeX * resolutionScale);
		e.sizeY = Int(s.sizeY * resolutionScale);

		if (s.text != nullptr)
		{
			e.displayString = TheDisplayStringManager->newDisplayString();
			e.displayString->setText(s.text);
			e.displayString->setFont(TheFontLibrary->getFont(s.font, e.sizeY, s.bold));
			e.displayString->setWordWrap(screenWidth);
		}

		if (s.imageName != nullptr)
		{
			e.image = TheMappedImageCollection->findImageByName(s.imageName);
		}

		e.centerOffsetY = s.centerOffsetY;
	}

	doAsyncWait(3000);
	m_fadeValue = 0.0f;
}

void Intro::doSizzleMovie()
{
	if (TheGameLODManager && TheGameLODManager->didMemPass())
		TheDisplay->playMovie("Sizzle");
	else
		TheDisplay->playMovie("Sizzle640");
}

void Intro::doPostIntro()
{
	TheWritableGlobalData->m_breakTheMovie = TRUE;
}

void Intro::doAsyncWait(UnsignedInt milliseconds)
{
	m_waitUntilMs = timeGetTime() + milliseconds;
}

void Intro::drawDisplayEntities()
{
	const Real alpha = 255.0f * clamp(0.0f, m_fadeValue, 1.0f);
	const Color color = GameMakeColor(255, 255, 255, (Int)alpha);
	const Color dropColor = GameMakeColor(255, 255, 255, 0);
	const Int screenWidth = TheDisplay->getWidth();
	const Int screenHeight = TheDisplay->getHeight();

	for (size_t i = 0; i < m_displayEntities.size(); ++i)
	{
		DisplayEntity& e = m_displayEntities[i];

		if (e.displayString != nullptr)
		{
			ICoord2D pos;
			e.displayString->getSize(&pos.x, &pos.y);
			pos.x = (screenWidth / 2) - (pos.x / 2);
			pos.y = (screenHeight / 2) + e.centerOffsetY;
			e.displayString->draw(pos.x, pos.y, color, dropColor);
		}

		if (e.image != nullptr)
		{
			IRegion2D region;
			region.lo.x = (screenWidth / 2) - (e.sizeX / 2);
			region.hi.x = (screenWidth / 2) + (e.sizeX / 2);
			region.lo.y = (screenHeight / 2) + e.centerOffsetY;
			region.hi.y = region.lo.y + e.sizeY;
			TheDisplay->drawImage(e.image, region.lo.x, region.lo.y, region.hi.x, region.hi.y, color);
		}
	}

	// Note: Applies fade after drawing the text once because originally the text takes one draw update to 'settle in' first.

	constexpr const Real fadeInMs = 500.f;
	constexpr const Real fadeOutMs = 125.f;

	if (timeGetTime() + fadeOutMs > m_waitUntilMs)
	{
		if (m_fadeValue > 0.0f)
		{
			// Fade out
			m_fadeValue -= TheFramePacer->getUpdateTime() * (1000.f / fadeOutMs);
			if (m_fadeValue < 0.0f)
				m_fadeValue = 0.0f;
		}
	}
	else if (m_fadeValue < 1.0f)
	{
		// Fade in
		m_fadeValue += TheFramePacer->getUpdateTime() * (1000.f / fadeInMs);
		if (m_fadeValue > 1.0f)
			m_fadeValue = 1.0f;
	}
}
