// Zero Hour Remastered (replay controls, switch RemasterReplayControls). See GameClient/RemasterReplayControls.h.
// CLIENT ONLY. The three things it uses are the game's own: pause (GameLogic::setGamePaused, as the pause key does), the
// logic steps per second (FramePacer, TheRemasterReplaySpeed) and the replay fast mode (m_TiVOFastMode, the F key). A seek
// back restarts the replay exactly as the game's own "Restart" in the replay menu does (QuitMenu.cpp restartMissionMenu).
// No game random numbers, nothing the logic reads is written.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Common/FramePacer.h"
#include "Common/GameEngine.h"
#include "Common/GlobalData.h"
#include "Common/MessageStream.h"
#include "Common/NameKeyGenerator.h"
#include "Common/OptionPreferences.h"
#include "Common/Recorder.h"
#include "GameClient/Color.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/GameFont.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GlobalLanguage.h"
#include "GameClient/InGameUI.h"
#include "GameClient/Mouse.h"
#include "GameClient/RemasterReplayControls.h"
#include "GameLogic/GameLogic.h"
#include "GameNetwork/GeneralsOnline/NGMP_include.h"	// NetworkLog (release log)

namespace
{
	const Real kSpeeds[] = { 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };
	const wchar_t* const kSpeedNames[] = { L"0.5x", L"1x", L"2x", L"4x", L"8x" };
	const Int kNumSpeeds = 5;
	const Int kNormalSpeed = 1;

	Int s_mode = -1;	///< the resolved switch (-1 = not read yet)
	Int s_speed = kNormalSpeed;
	AsciiString s_file;	///< the replay being watched (kept for a seek back)
	UnsignedInt s_totalFrames = 0;
	Int s_seekTarget = -1;	///< logic frame a seek runs to (-1 = none)
	Bool s_seekWasPaused = FALSE;
	Bool s_restartRequested = FALSE;	///< seek back: restart at the next update
	Bool s_restarting = FALSE;	///< seek back: the replay is being restarted (loading)
	LARGE_INTEGER s_seekStart = {};
	UnsignedInt s_seekFromFrame = 0;

	// UI
	Bool s_dragging = FALSE;
	Int s_dragFrame = 0;
	Bool s_pressedOnBar = FALSE;
	LARGE_INTEGER s_lastDraw = {};

	struct Rect { Int x, y, w, h; Bool contains(const ICoord2D& p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; } };
	struct Layout { Rect bar, play, speed[kNumSpeeds], track, time; Real s; Bool valid; };
	Layout s_layout = {};

	DisplayString* s_speedText[kNumSpeeds] = {};
	DisplayString* s_timeText = nullptr;
	DisplayString* s_tipText = nullptr;
	Int s_fontSize = 0;

	// testing aid (-remasterReplayCtlTest "<verb><value>@<frame>,..."; -remasterReplayCtlLog <file>)
	struct TestStep { char verb[8]; Real value; UnsignedInt frame; };
	TestStep s_test[32];
	Int s_testCount = 0;
	Int s_testNext = 0;
	Bool s_testPauseTimed = FALSE;
	LARGE_INTEGER s_testPauseUntil = {};
	FILE* s_testLog = nullptr;

	Real secondsSince(const LARGE_INTEGER& t)
	{
		LARGE_INTEGER now, f;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&f);
		return (Real)((double)(now.QuadPart - t.QuadPart) / (double)f.QuadPart);
	}

	/// "-name value" from the process command line (so the switch needs no entry in the game's own argument table).
	bool commandLineValue(const char* name, char* out, size_t outSize)
	{
		const char* cl = GetCommandLineA();
		if (cl == nullptr)
			return false;
		const size_t n = strlen(name);
		for (const char* p = cl; *p != 0; ++p)
		{
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t'))
			{
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				if (*p == '"')
					++p;
				size_t i = 0;
				for (; *p != 0 && *p != ' ' && *p != '\t' && *p != '"' && i + 1 < outSize; ++p)
					out[i++] = *p;
				out[i] = 0;
				return i > 0;
			}
		}
		return false;
	}

	bool isOnWord(const char* s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0; }
	bool isOffWord(const char* s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }

	void testLog(const char* fmt, ...)
	{
		if (s_testLog == nullptr)
			return;
		va_list args;
		va_start(args, fmt);
		vfprintf(s_testLog, fmt, args);
		va_end(args);
		fputc('\n', s_testLog);
		fflush(s_testLog);
	}

	void parseTestScript(const char* spec)
	{
		// e.g. speed4@60,pause2@2000,seek6000@2400,seek1200@6500,quit@8000 (pause value = seconds of real time)
		const char* p = spec;
		while (*p != 0 && s_testCount < 32)
		{
			TestStep& st = s_test[s_testCount];
			Int n = 0;
			while (*p >= 'a' && *p <= 'z' && n < 7)
				st.verb[n++] = *p++;
			st.verb[n] = 0;
			char* end = nullptr;
			st.value = (Real)strtod(p, &end);
			p = end;
			if (*p != '@')
				break;
			++p;
			st.frame = (UnsignedInt)strtoul(p, &end, 10);
			p = end;
			++s_testCount;
			if (*p == ',')
				++p;
			else
				break;
		}
	}

	void resolve()
	{
		Int mode = 0;
		{
			OptionPreferences pref;
			OptionPreferences::const_iterator it = pref.find("RemasterReplayControls");
			if (it != pref.end())
			{
				AsciiString v = it->second;
				v.trim();
				mode = isOnWord(v.str()) ? 1 : 0;
			}
		}
		char word[512];
		if (commandLineValue("-remasterReplayControls", word, sizeof(word)))
		{
			if (isOnWord(word))
				mode = 1;
			else if (isOffWord(word))
				mode = 0;
			else
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterReplayControls: unknown -remasterReplayControls '%s' (known: on, off); the Options.ini value is used", word);
		}
		if (TheGlobalData->m_headless)
			mode = 0;
		if (mode && commandLineValue("-remasterReplayCtlLog", word, sizeof(word)))
			s_testLog = fopen(word, "w");
		if (mode && commandLineValue("-remasterReplayCtlTest", word, sizeof(word)))
		{
			parseTestScript(word);
			testLog("test script '%s': %d steps", word, s_testCount);
		}
		s_mode = mode;
		if (mode)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterReplayControls: on (pause, speed 0.5x-8x and a seek bar at the top of the screen while a replay is watched; client only)");
	}

	Bool inReplay()
	{
		return TheGameLogic != nullptr && TheGameLogic->isInReplayGame() && !TheGameLogic->isLoadingMap()
			&& TheRecorder != nullptr && TheRecorder->isPlaybackMode();
	}

	Bool isSeeking() { return s_seekTarget >= 0; }

	void formatTime(UnicodeString& out, UnsignedInt frame)
	{
		const UnsignedInt sec = frame / LOGICFRAMES_PER_SECOND;
		if (sec >= 3600)
			out.format(L"%u:%02u:%02u", sec / 3600, (sec / 60) % 60, sec % 60);
		else
			out.format(L"%u:%02u", sec / 60, sec % 60);
	}

	void setPaused(Bool paused)
	{
		if (paused == TheGameLogic->isGamePaused())
			return;
		if (paused)
			TheGameLogic->setGamePaused(TRUE, FALSE, FALSE);	// as the pause key: music and input keep running
		else
			TheGameLogic->setGamePaused(FALSE);
	}

	void togglePause()
	{
		if (isSeeking())
		{
			s_seekWasPaused = !s_seekWasPaused;	// takes effect when the seek arrives
			return;
		}
		setPaused(!TheGameLogic->isGamePaused());
		testLog("frame %u: %s", TheGameLogic->getFrame(), TheGameLogic->isGamePaused() ? "paused" : "resumed");
	}

	void setSpeed(Int index)
	{
		if (index < 0)
			index = 0;
		if (index >= kNumSpeeds)
			index = kNumSpeeds - 1;
		s_speed = index;
		testLog("frame %u: speed %.1fx", TheGameLogic->getFrame(), kSpeeds[index]);
	}

	void requestSeek(Int target)
	{
		if (s_totalFrames > 2 && target > (Int)s_totalFrames - 2)
			target = (Int)s_totalFrames - 2;
		if (target < 0)
			target = 0;
		const Int frame = (Int)TheGameLogic->getFrame();
		if (!isSeeking())
		{
			s_seekWasPaused = TheGameLogic->isGamePaused();
			QueryPerformanceCounter(&s_seekStart);
			s_seekFromFrame = (UnsignedInt)frame;
		}
		s_seekTarget = target;
		if (target < frame && !s_restarting)
			s_restartRequested = TRUE;	// back: restart from the beginning, then fast-forward
		testLog("frame %d: seek to %d (%s)", frame, target, target < frame ? "back: restart + fast forward" : "forward: fast forward");
	}

	void endSeek()
	{
		TheWritableGlobalData->m_TiVOFastMode = FALSE;
		const UnsignedInt frame = TheGameLogic->getFrame();
		testLog("frame %u: seek arrived (target %d) after %.2f s", frame, s_seekTarget, secondsSince(s_seekStart));
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterReplayControls: seek %u -> %u done in %.1f s", s_seekFromFrame, frame, secondsSince(s_seekStart));
		s_seekTarget = -1;
		if (s_seekWasPaused)
			setPaused(TRUE);
	}

	void restartReplay()
	{
		// As the game's own replay "Restart" (QuitMenu.cpp restartMissionMenu): end the game, play the file again.
		s_restartRequested = FALSE;
		if (s_file.isEmpty())
		{
			s_seekTarget = -1;
			return;
		}
		AsciiString file = s_file;
		TheGameLogic->clearGameData(FALSE);
		TheGameEngine->setQuitting(FALSE);
		if (!TheRecorder->playbackFile(file))
		{
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterReplayControls: could not restart the replay %s", file.str());
			s_seekTarget = -1;
			return;
		}
		TheInGameUI->setClientQuiet(TRUE);
		s_restarting = TRUE;
		testLog("restart of %s for the seek to %d", file.str(), s_seekTarget);
	}

	void runTestScript()
	{
		if (s_testNext >= s_testCount || isSeeking() || s_restarting)
			return;
		if (s_testPauseTimed)
		{
			LARGE_INTEGER now;
			QueryPerformanceCounter(&now);
			if (now.QuadPart < s_testPauseUntil.QuadPart)
				return;
			s_testPauseTimed = FALSE;
			togglePause();
			++s_testNext;
			return;
		}
		const TestStep& st = s_test[s_testNext];
		if (TheGameLogic->getFrame() < st.frame)
			return;
		if (strcmp(st.verb, "speed") == 0)
		{
			Int best = kNormalSpeed;
			for (Int i = 0; i < kNumSpeeds; ++i)
				if (fabsf(kSpeeds[i] - st.value) < 0.01f)
					best = i;
			setSpeed(best);
		}
		else if (strcmp(st.verb, "pause") == 0)
		{
			togglePause();
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			QueryPerformanceCounter(&s_testPauseUntil);
			s_testPauseUntil.QuadPart += (LONGLONG)(st.value * (Real)f.QuadPart);
			s_testPauseTimed = TRUE;
			return;	// the step ends when the pause is over
		}
		else if (strcmp(st.verb, "seek") == 0)
			requestSeek((Int)st.value);
		else if (strcmp(st.verb, "quit") == 0)
		{
			testLog("frame %u: quit (test script done)", TheGameLogic->getFrame());
			TheGameEngine->setQuitting(TRUE);
		}
		++s_testNext;
	}

	Bool controlBarShown()
	{
		static NameKeyType s_id = NAMEKEY_INVALID;
		if (s_id == NAMEKEY_INVALID)
			s_id = TheNameKeyGenerator->nameToKey("ControlBar.wnd:ControlBarParent");
		GameWindow* w = TheWindowManager ? TheWindowManager->winGetWindowFromId(nullptr, s_id) : nullptr;
		return w == nullptr || !w->winIsHidden();
	}

	Bool barVisible()
	{
		return RemasterReplayControls::enabled() && inReplay() && TheDisplay != nullptr && controlBarShown();
	}

	Bool menuOnTop()
	{
		return (TheInGameUI != nullptr && TheInGameUI->isQuitMenuVisible()) || (TheWindowManager != nullptr && TheWindowManager->winGetGrabWindow() != nullptr && !s_pressedOnBar);
	}

	void computeLayout()
	{
		const Int W = (Int)TheDisplay->getWidth();
		const Int H = (Int)TheDisplay->getHeight();
		Real s = (Real)H / 1080.0f;
		if (s < 0.7f)
			s = 0.7f;
		Layout& L = s_layout;
		L.s = s;
		const Int barW = (Int)(700.0f * s), barH = (Int)(30.0f * s);
		L.bar = { (W - barW) / 2, (Int)(6.0f * s), barW, barH };
		const Int pad = (Int)(3.0f * s) > 1 ? (Int)(3.0f * s) : 1;
		const Int bh = barH - 2 * pad;
		Int x = L.bar.x + pad;
		L.play = { x, L.bar.y + pad, (Int)(34.0f * s), bh };
		x += L.play.w + (Int)(8.0f * s);
		for (Int i = 0; i < kNumSpeeds; ++i)
		{
			L.speed[i] = { x, L.bar.y + pad, (Int)(38.0f * s), bh };
			x += L.speed[i].w + (Int)(2.0f * s);
		}
		x += (Int)(10.0f * s);
		const Int timeW = (Int)(130.0f * s);
		L.track = { x, L.bar.y, L.bar.x + barW - timeW - (Int)(10.0f * s) - x, barH };
		L.time = { L.bar.x + barW - timeW, L.bar.y, timeW - pad, barH };
		L.valid = TRUE;

		const Int fontSize = TheGlobalLanguageData ? TheGlobalLanguageData->adjustFontSize(11) : 11;
		if (fontSize != s_fontSize || s_timeText == nullptr)
		{
			s_fontSize = fontSize;
			GameFont* font = TheFontLibrary->getFont("Arial", fontSize, TRUE);
			for (Int i = 0; i < kNumSpeeds; ++i)
			{
				if (s_speedText[i] == nullptr)
				{
					s_speedText[i] = TheDisplayStringManager->newDisplayString();
					s_speedText[i]->setText(UnicodeString(kSpeedNames[i]));
				}
				s_speedText[i]->setFont(font);
			}
			if (s_timeText == nullptr)
				s_timeText = TheDisplayStringManager->newDisplayString();
			if (s_tipText == nullptr)
				s_tipText = TheDisplayStringManager->newDisplayString();
			s_timeText->setFont(font);
			s_tipText->setFont(font);
		}
	}

	Int frameAtX(Int px)
	{
		const Rect& t = s_layout.track;
		const Int inset = (Int)(6.0f * s_layout.s);
		Real f = (Real)(px - t.x - inset) / (Real)(t.w - 2 * inset > 1 ? t.w - 2 * inset : 1);
		if (f < 0.0f) f = 0.0f;
		if (f > 1.0f) f = 1.0f;
		return (Int)(f * (Real)(s_totalFrames > 0 ? s_totalFrames : 1));
	}

	Int xAtFrame(UnsignedInt frame)
	{
		const Rect& t = s_layout.track;
		const Int inset = (Int)(6.0f * s_layout.s);
		Real f = s_totalFrames > 0 ? (Real)frame / (Real)s_totalFrames : 0.0f;
		if (f > 1.0f) f = 1.0f;
		return t.x + inset + (Int)(f * (Real)(t.w - 2 * inset));
	}

	void drawTextCentered(DisplayString* ds, const Rect& r, Color c)
	{
		Int w = 0, h = 0;
		ds->getSize(&w, &h);
		ds->draw(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, c, GameMakeColor(0, 0, 0, 160));
	}

	class ReplayControlsTranslator : public GameMessageTranslator
	{
	public:
		virtual GameMessageDisposition translateGameMessage(const GameMessage* msg)
		{
			const GameMessage::Type t = msg->getType();
			if (t != GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN && t != GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK
				&& t != GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP && t != GameMessage::MSG_RAW_MOUSE_POSITION
				&& t != GameMessage::MSG_RAW_MOUSE_LEFT_DRAG && t != GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN
				&& t != GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP)
				return KEEP_MESSAGE;
			if (!barVisible() || !s_layout.valid || menuOnTop())
			{
				s_dragging = FALSE;
				s_pressedOnBar = FALSE;
				return KEEP_MESSAGE;
			}
			const ICoord2D p = msg->getArgument(0)->pixel;
			const Layout& L = s_layout;
			switch (t)
			{
				case GameMessage::MSG_RAW_MOUSE_POSITION:
				case GameMessage::MSG_RAW_MOUSE_LEFT_DRAG:
					if (s_dragging)
						s_dragFrame = frameAtX(p.x);
					return s_pressedOnBar && t == GameMessage::MSG_RAW_MOUSE_LEFT_DRAG ? DESTROY_MESSAGE : KEEP_MESSAGE;
				case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN:
				case GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK:
					if (!L.bar.contains(p))
						return KEEP_MESSAGE;
					s_pressedOnBar = TRUE;
					if (L.play.contains(p))
						togglePause();
					for (Int i = 0; i < kNumSpeeds; ++i)
						if (L.speed[i].contains(p))
							setSpeed(i);
					if (L.track.contains(p) && s_totalFrames > 0)
					{
						s_dragging = TRUE;
						s_dragFrame = frameAtX(p.x);
					}
					return DESTROY_MESSAGE;
				case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP:
					if (s_dragging)
					{
						s_dragging = FALSE;
						s_pressedOnBar = FALSE;
						requestSeek(frameAtX(p.x));
						return DESTROY_MESSAGE;
					}
					if (s_pressedOnBar)
					{
						s_pressedOnBar = FALSE;
						return DESTROY_MESSAGE;
					}
					return KEEP_MESSAGE;
				default:	// right button: cancels a drag, never reaches the game over the strip
					if (s_dragging)
					{
						s_dragging = FALSE;
						s_pressedOnBar = FALSE;
						return DESTROY_MESSAGE;
					}
					return L.bar.contains(p) ? DESTROY_MESSAGE : KEEP_MESSAGE;
			}
		}
	};
}

// The replay speed the FramePacer applies (1 = normal). Written here only; FramePacer reads it only in replays.
extern Real TheRemasterReplaySpeed;

namespace RemasterReplayControls
{
	Bool enabled()
	{
		if (s_mode < 0)
		{
			if (TheGlobalData == nullptr)
				return FALSE;
			resolve();
		}
		return s_mode == 1;
	}

	void update()
	{
		if (!enabled())
			return;

		if (s_restartRequested)
		{
			restartReplay();
		}

		if (!inReplay())
		{
			TheRemasterReplaySpeed = 1.0f;
			if (!s_restarting)
			{
				// left the replay (menu, end of the replay): forget everything
				s_file.clear();
				s_totalFrames = 0;
				s_seekTarget = -1;
				s_speed = kNormalSpeed;
				s_dragging = FALSE;
			}
			return;
		}

		const AsciiString file = TheRecorder->getCurrentReplayFilename();
		if (s_restarting)
		{
			s_restarting = FALSE;
		}
		else if (file != s_file)
		{
			// a new replay was started from the menu: start at normal speed
			s_file = file;
			s_speed = kNormalSpeed;
			s_seekTarget = -1;
			testLog("replay %s, %u frames", file.str(), TheRecorder->getPlaybackFrameCount());
		}
		s_totalFrames = TheRecorder->getPlaybackFrameCount();

		if (isSeeking())
		{
			if (TheGameLogic->getFrame() >= (UnsignedInt)s_seekTarget)
				endSeek();
			else
			{
				setPaused(FALSE);
				TheWritableGlobalData->m_TiVOFastMode = TRUE;	// the replay's own fast mode (set again after a restart's new game)
			}
		}

		runTestScript();

		TheRemasterReplaySpeed = kSpeeds[s_speed];
	}

	Bool skipDraw()
	{
		if (s_mode != 1 || TheRemasterReplaySpeed <= 1.0f || TheGameLogic == nullptr || !TheGameLogic->isInReplayGame()
			|| TheGameLogic->isGamePaused() || TheGlobalData->m_TiVOFastMode)
			return FALSE;
		// draw at about the display rate the player chose; the logic steps in between
		Int fps = TheFramePacer->isSmoothMotion() ? TheFramePacer->getSmoothMaxFps() : TheFramePacer->getFramesPerSecondLimit();
		if (fps <= 0 || fps > 240)
			fps = 240;
		if (fps < 60)
			fps = 60;
		if (secondsSince(s_lastDraw) < 1.0f / (Real)fps)
			return TRUE;
		QueryPerformanceCounter(&s_lastDraw);
		return FALSE;
	}

	void draw()
	{
		if (!barVisible())
			return;
		computeLayout();
		const Layout& L = s_layout;
		const ICoord2D mouse = TheMouse ? TheMouse->getMouseStatus()->pos : ICoord2D();
		const Bool hover = L.bar.contains(mouse) || s_dragging;
		const Bool paused = isSeeking() ? s_seekWasPaused : TheGameLogic->isGamePaused();
		const Bool active = hover || paused || isSeeking() || s_speed != kNormalSpeed;
		const Int a = active ? 255 : 150;	// faint while nothing is going on, clear on hover / when in use
		const Real s = L.s;
		const Int lw = s >= 1.5f ? 2 : 1;

		const Color bg = GameMakeColor(10, 12, 16, active ? 200 : 120);
		const Color edge = GameMakeColor(150, 160, 175, a * 3 / 5);
		const Color text = GameMakeColor(225, 228, 232, a);
		const Color dim = GameMakeColor(140, 146, 155, a);
		const Color accent = GameMakeColor(240, 180, 60, a);
		const Color btnHover = GameMakeColor(255, 255, 255, 40);

		TheDisplay->drawFillRect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, bg);
		TheDisplay->drawOpenRect(L.bar.x, L.bar.y, L.bar.w, L.bar.h, (Real)lw, edge);

		// pause / play
		if (L.play.contains(mouse))
			TheDisplay->drawFillRect(L.play.x, L.play.y, L.play.w, L.play.h, btnHover);
		{
			const Int cx = L.play.x + L.play.w / 2, cy = L.play.y + L.play.h / 2;
			const Int ih = (Int)(14.0f * s);
			if (paused)
			{
				// a play triangle (paused: press to resume)
				const Int iw = (Int)(12.0f * s);
				const Int x0 = cx - iw / 2;
				for (Int i = 0; i <= ih; ++i)
				{
					const Int y = cy - ih / 2 + i;
					const Int len = (Int)((Real)iw * (1.0f - fabsf((Real)i / (Real)ih * 2.0f - 1.0f)));
					if (len > 0)
						TheDisplay->drawFillRect(x0, y, len, 1, accent);
				}
			}
			else
			{
				const Int bw = (Int)(4.0f * s) > 2 ? (Int)(4.0f * s) : 2;
				const Int gap = (Int)(4.0f * s);
				TheDisplay->drawFillRect(cx - gap / 2 - bw, cy - ih / 2, bw, ih, text);
				TheDisplay->drawFillRect(cx + gap / 2, cy - ih / 2, bw, ih, text);
			}
		}

		// speeds
		for (Int i = 0; i < kNumSpeeds; ++i)
		{
			const Rect& r = L.speed[i];
			if (i == s_speed)
			{
				TheDisplay->drawFillRect(r.x, r.y, r.w, r.h, GameMakeColor(240, 180, 60, active ? 70 : 45));
				TheDisplay->drawOpenRect(r.x, r.y, r.w, r.h, (Real)lw, accent);
			}
			else if (r.contains(mouse))
				TheDisplay->drawFillRect(r.x, r.y, r.w, r.h, btnHover);
			drawTextCentered(s_speedText[i], r, i == s_speed ? GameMakeColor(255, 225, 150, a) : dim);
		}

		// seek track
		const UnsignedInt frame = TheGameLogic->getFrame();
		const Rect& t = L.track;
		const Int lineH = (Int)(6.0f * s) > 3 ? (Int)(6.0f * s) : 3;
		const Int ly = t.y + (t.h - lineH) / 2;
		const Int x0 = xAtFrame(0), x1 = xAtFrame(s_totalFrames);
		const Int xf = xAtFrame(frame);
		TheDisplay->drawFillRect(x0, ly, x1 - x0, lineH, GameMakeColor(70, 76, 86, a));
		TheDisplay->drawFillRect(x0, ly, xf - x0, lineH, accent);
		const Int handleW = (Int)(5.0f * s) > 3 ? (Int)(5.0f * s) : 3;
		const Int handleH = (Int)(18.0f * s);
		TheDisplay->drawFillRect(xf - handleW / 2, t.y + (t.h - handleH) / 2, handleW, handleH, text);
		const Bool trackHover = t.contains(mouse) && !s_dragging;
		Int markFrame = -1;
		if (s_dragging)
			markFrame = s_dragFrame;
		else if (isSeeking())
			markFrame = s_seekTarget;
		else if (trackHover)
			markFrame = frameAtX(mouse.x);
		if (markFrame >= 0)
		{
			const Int xm = xAtFrame((UnsignedInt)markFrame);
			TheDisplay->drawFillRect(xm - lw, t.y + (t.h - handleH) / 2, 2 * lw, handleH, GameMakeColor(255, 255, 255, isSeeking() ? 255 : 170));
			// a small time label under the strip where the seek goes
			UnicodeString tip;
			formatTime(tip, (UnsignedInt)markFrame);
			if (isSeeking())
			{
				UnicodeString go;
				go.format(L"Seeking to %s", tip.str());
				tip = go;
			}
			s_tipText->setText(tip);
			Int w = 0, h = 0;
			s_tipText->getSize(&w, &h);
			const Int tx = xm - w / 2 - (Int)(4.0f * s);
			const Int ty = L.bar.y + L.bar.h + (Int)(3.0f * s);
			TheDisplay->drawFillRect(tx, ty, w + (Int)(8.0f * s), h + (Int)(2.0f * s), GameMakeColor(10, 12, 16, 200));
			s_tipText->draw(tx + (Int)(4.0f * s), ty + (Int)(1.0f * s), text, GameMakeColor(0, 0, 0, 160));
		}

		// time
		UnicodeString now, total, both;
		formatTime(now, frame);
		formatTime(total, s_totalFrames);
		both.format(L"%s / %s", now.str(), total.str());
		s_timeText->setText(both);
		drawTextCentered(s_timeText, L.time, text);
	}

	GameMessageTranslator* createTranslator()
	{
		return MSGNEW("GameClientSubsystem") ReplayControlsTranslator;
	}
}
