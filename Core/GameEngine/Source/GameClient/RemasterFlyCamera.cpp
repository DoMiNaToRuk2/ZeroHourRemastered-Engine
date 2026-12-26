// Zero Hour Remastered: the free-flying camera. See GameClient/RemasterFlyCamera.h.
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include <math.h>
#include <string.h>

#include "Common/GlobalData.h"
#include "Common/MessageStream.h"
#include "GameClient/Display.h"
#include "GameClient/GenOnlineInGamePanel.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/Mouse.h"
#include "GameClient/RemasterFlyCamera.h"
#include "GameClient/RemasterMapPack.h"
#include "GameClient/Shell.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

extern HWND ApplicationHWnd;

namespace
{
	enum { HOLD_FORWARD, HOLD_BACK, HOLD_LEFT, HOLD_RIGHT, HOLD_UP, HOLD_DOWN, HOLD_TURN_LEFT, HOLD_TURN_RIGHT, HOLD_LOOK_UP, HOLD_LOOK_DOWN, HOLD_COUNT };

	Bool s_wasHere = FALSE;		///< the last update was in a game on the fly map
	Bool s_on = FALSE;
	Bool s_told = FALSE;
	Bool s_hold[HOLD_COUNT];
	Bool s_fast = FALSE;
	Bool s_slow = FALSE;
	Bool s_looking = FALSE;		///< the right mouse button is held
	ICoord2D s_mouse = { 0, 0 };
	UnsignedInt s_lastFrame = 0;
	UnsignedInt s_lastMs = 0;
	Coord3D s_eye;
	Coord3D s_velocity;
	Real s_yaw, s_pitch;
	Real s_yawWanted, s_pitchWanted;
	Real s_speed;

	const Real kPitchLimit = 1.48f;

	Bool onFlyMap()
	{
		if (TheGlobalData == nullptr || TheGlobalData->m_headless || TheGameLogic == nullptr || TheTerrainLogic == nullptr)
			return FALSE;
		if (!TheGameLogic->isInGame() || TheGameLogic->getGameMode() != GAME_SINGLE_PLAYER)
			return FALSE;
		static const char kTail[] = "\\" REMASTER_FLY_MAP_NAME ".map";
		return TheGlobalData->m_mapName.endsWithNoCase(kTail);
	}

	void letGo()
	{
		memset(s_hold, 0, sizeof(s_hold));
		s_fast = s_slow = s_looking = FALSE;
	}

	void start()
	{
		letGo();
		s_on = TRUE;
		s_told = FALSE;
		// both battleships, the bay and the base behind them
		s_eye.x = 660.0f; s_eye.y = -150.0f; s_eye.z = 95.0f;
		s_velocity.zero();
		s_yaw = s_yawWanted = 1.48f;
		s_pitch = s_pitchWanted = -0.03f;
		s_speed = 220.0f;
		s_lastMs = timeGetTime();
	}

	Bool menuUp()
	{
		return (TheShell != nullptr && TheShell->isShellActive()) || (TheInGameUI != nullptr && TheInGameUI->isQuitMenuVisible());
	}

	Int holdOfKey(UnsignedByte key)
	{
		switch (key)
		{
			case KEY_W: return HOLD_FORWARD;
			case KEY_S: return HOLD_BACK;
			case KEY_A: return HOLD_LEFT;
			case KEY_D: return HOLD_RIGHT;
			case KEY_E: case KEY_SPACE: return HOLD_UP;
			case KEY_Q: return HOLD_DOWN;
			case KEY_LEFT: return HOLD_TURN_LEFT;
			case KEY_RIGHT: return HOLD_TURN_RIGHT;
			case KEY_UP: return HOLD_LOOK_UP;
			case KEY_DOWN: return HOLD_LOOK_DOWN;
		}
		return -1;
	}

	Real clampReal(Real v, Real lo, Real hi) { return v < lo ? lo : (v > hi ? hi : v); }

	void look(Int dx, Int dy)
	{
		// the same turn for the same hand movement at every screen size
		const Real perPixel = 2.6f / (Real)(TheDisplay != nullptr && TheDisplay->getWidth() > 0 ? TheDisplay->getWidth() : 1920);
		s_yawWanted -= dx * perPixel;
		s_pitchWanted = clampReal(s_pitchWanted - dy * perPixel, -kPitchLimit, kPitchLimit);
	}

	class FlyCameraTranslator : public GameMessageTranslator
	{
	public:
		virtual ~FlyCameraTranslator() override { }
		virtual GameMessageDisposition translateGameMessage(const GameMessage* msg) override
		{
			if (!s_wasHere || !onFlyMap() || menuUp())
				return KEEP_MESSAGE;
			switch (msg->getType())
			{
				case GameMessage::MSG_RAW_KEY_DOWN:
				case GameMessage::MSG_RAW_KEY_UP:
				{
					const UnsignedByte key = (UnsignedByte)msg->getArgument(0)->integer;
					const Int state = msg->getArgument(1)->integer;
					const Bool down = !BitIsSet(state, KEY_STATE_UP);
					if (key == KEY_LSHIFT || key == KEY_RSHIFT) { s_fast = down; return KEEP_MESSAGE; }
					if (key == KEY_LCTRL || key == KEY_RCTRL) { s_slow = down; return KEEP_MESSAGE; }
					const Bool modifier = BitIsSet(state, KEY_STATE_ALT);
					if ((key == KEY_F || key == KEY_H) && !modifier)
					{
						if (down && !BitIsSet(state, KEY_STATE_AUTOREPEAT))
						{
							if (key == KEY_H)
								GenOnlineInGamePanelToggleInterface();
							else
							{
								s_on = !s_on;
								letGo();
							}
						}
						return DESTROY_MESSAGE;
					}
					const Int hold = holdOfKey(key);
					if (!s_on || hold < 0 || modifier)
						return KEEP_MESSAGE;
					s_hold[hold] = down;
					return DESTROY_MESSAGE;
				}
				case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN:
				case GameMessage::MSG_RAW_MOUSE_MIDDLE_BUTTON_DOWN:
					if (!s_on)
						return KEEP_MESSAGE;
					s_looking = TRUE;
					s_mouse = msg->getArgument(0)->pixel;
					return DESTROY_MESSAGE;
				case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP:
				case GameMessage::MSG_RAW_MOUSE_MIDDLE_BUTTON_UP:
					if (!s_looking)
						return KEEP_MESSAGE;
					s_looking = FALSE;
					return DESTROY_MESSAGE;
				case GameMessage::MSG_RAW_MOUSE_WHEEL:
					if (!s_on)
						return KEEP_MESSAGE;
					s_speed = clampReal(s_speed * powf(1.25f, msg->getArgument(1)->real), 15.0f, 1500.0f);
					return DESTROY_MESSAGE;
				default:
					break;
			}
			return KEEP_MESSAGE;
		}
	};

	/// The mouse turns the camera while the right (or middle) button is held. Read here and not from the messages, because the
	/// command bar keeps the messages of a mouse that is over it. At the edge of the screen the camera keeps turning.
	void mouseLook(Real dt)
	{
		if (!s_looking || TheMouse == nullptr || TheMouse->getMouseStatus() == nullptr || TheDisplay == nullptr)
			return;
#if defined(_WIN32)
		if (GetForegroundWindow() == ApplicationHWnd
			&& ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000) == 0)
		{
			s_looking = FALSE;	// let go over the command bar
			return;
		}
#endif
		const ICoord2D now = TheMouse->getMouseStatus()->pos;
		look(now.x - s_mouse.x, now.y - s_mouse.y);
		s_mouse = now;
		const Int step = (Int)(0.45f * dt * (Real)TheDisplay->getWidth());
		look(now.x <= 1 ? -step : (now.x >= (Int)TheDisplay->getWidth() - 2 ? step : 0),
			now.y <= 1 ? -step : (now.y >= (Int)TheDisplay->getHeight() - 2 ? step : 0));
	}

	/// Testing aid (-remasterFlyDemo): presses the keys by program and logs where the camera is.
	void demo()
	{
		static const Bool wanted = strstr(GetCommandLineA(), "-remasterFlyDemo") != nullptr;
		if (!wanted)
			return;
		static Int s_step = -1;
		if (TheGameLogic->getFrame() < 5 || TheGameLogic->getFrame() >= 60 * 60)
			return;
		const Int step = (Int)TheGameLogic->getFrame() / 60;
		if (step == s_step)
			return;
		s_step = step;
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterFlyCamera demo step %d: %s, eye %.1f %.1f %.1f yaw %.2f pitch %.2f, speed %.0f", step, s_on ? "on" : "off",
			s_eye.x, s_eye.y, s_eye.z, s_yaw, s_pitch, s_speed);
		// keys held in each step, let go at the next: the messages the keyboard sends, so they come the way a player's do
		static const UnsignedByte keys[][2] = {
			{ KEY_NONE, KEY_NONE }, { KEY_W, KEY_NONE }, { KEY_D, KEY_NONE }, { KEY_E, KEY_DOWN },
			{ KEY_Q, KEY_LSHIFT },	// down to the water: must stop above it
			{ KEY_S, KEY_LSHIFT },	// off the map: must stop at the limit
			{ KEY_F, KEY_NONE },	// the normal camera
			{ KEY_F, KEY_NONE },	// and back
			{ KEY_H, KEY_NONE }, { KEY_H, KEY_NONE }, { KEY_ESC, KEY_NONE } };
		const Int count = (Int)(sizeof(keys) / sizeof(keys[0]));
		for (Int which = 0; which < 2; ++which)
		{
			const Int at = which == 0 ? step - 1 : step;	// first the last step's keys up, then this step's down
			for (Int k = 0; k < 2 && at >= 0 && at < count; ++k)
			{
				if (keys[at][k] == KEY_NONE)
					continue;
				GameMessage* msg = TheMessageStream->appendMessage(which == 0 ? GameMessage::MSG_RAW_KEY_UP : GameMessage::MSG_RAW_KEY_DOWN);
				msg->appendIntegerArgument(keys[at][k]);
				msg->appendIntegerArgument(which == 0 ? KEY_STATE_UP : KEY_STATE_DOWN);
			}
		}
	}
}

GameMessageTranslator* RemasterFlyCamera::createTranslator()
{
	return MSGNEW("GameClientSubsystem") FlyCameraTranslator;
}

Bool RemasterFlyCamera::isOn()
{
	return s_wasHere && s_on && onFlyMap();
}

Bool RemasterFlyCamera::update(Coord3D& eye, Real& yaw, Real& pitch)
{
	if (!onFlyMap())
	{
		s_wasHere = FALSE;
		return FALSE;
	}
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (!s_wasHere || frame < s_lastFrame)
		start();
	s_wasHere = TRUE;
	s_lastFrame = frame;
	demo();

	if (!s_told && frame >= 45 && TheInGameUI != nullptr)
	{
		s_told = TRUE;
		TheInGameUI->messageNoFormat(UnicodeString(L"Fly camera: W A S D to fly, Q / E down and up, hold the right mouse button to look around"));
		TheInGameUI->messageNoFormat(UnicodeString(L"Shift = faster, Ctrl = slower, mouse wheel = speed, F = normal camera, H = hide the interface"));
	}

	const UnsignedInt now = timeGetTime();
	Real dt = (Real)(now - s_lastMs) * 0.001f;
	s_lastMs = now;
	if (dt > 0.1f)
		dt = 0.1f;
	if (menuUp() || (ApplicationHWnd != nullptr && GetForegroundWindow() != ApplicationHWnd && strstr(GetCommandLineA(), "-remasterFlyDemo") == nullptr))
		letGo();
	if (!s_on)
		return FALSE;

	mouseLook(dt);
	const Real turn = 1.3f * dt;
	s_yawWanted += turn * ((s_hold[HOLD_TURN_LEFT] ? 1 : 0) - (s_hold[HOLD_TURN_RIGHT] ? 1 : 0));
	s_pitchWanted = clampReal(s_pitchWanted + turn * 0.7f * ((s_hold[HOLD_LOOK_UP] ? 1 : 0) - (s_hold[HOLD_LOOK_DOWN] ? 1 : 0)), -kPitchLimit, kPitchLimit);
	const Real follow = 1.0f - expf(-dt * 18.0f);
	s_yaw += (s_yawWanted - s_yaw) * follow;
	s_pitch += (s_pitchWanted - s_pitch) * follow;

	const Real ahead = (Real)((s_hold[HOLD_FORWARD] ? 1 : 0) - (s_hold[HOLD_BACK] ? 1 : 0));
	const Real side = (Real)((s_hold[HOLD_RIGHT] ? 1 : 0) - (s_hold[HOLD_LEFT] ? 1 : 0));
	const Real rise = (Real)((s_hold[HOLD_UP] ? 1 : 0) - (s_hold[HOLD_DOWN] ? 1 : 0));
	Coord3D want;
	want.x = ahead * cosf(s_yaw) * cosf(s_pitch) + side * sinf(s_yaw);
	want.y = ahead * sinf(s_yaw) * cosf(s_pitch) - side * cosf(s_yaw);
	want.z = ahead * sinf(s_pitch) + rise;
	const Real length = sqrtf(want.x * want.x + want.y * want.y + want.z * want.z);
	const Real speed = length > 0.001f ? s_speed * (s_fast ? 3.0f : 1.0f) * (s_slow ? 0.3f : 1.0f) / length : 0.0f;
	const Real ease = 1.0f - expf(-dt * 7.0f);
	s_velocity.x += (want.x * speed - s_velocity.x) * ease;
	s_velocity.y += (want.y * speed - s_velocity.y) * ease;
	s_velocity.z += (want.z * speed - s_velocity.z) * ease;
	s_eye.x += s_velocity.x * dt;
	s_eye.y += s_velocity.y * dt;
	s_eye.z += s_velocity.z * dt;

	Region3D extent;
	TheTerrainLogic->getExtent(&extent);
	s_eye.x = clampReal(s_eye.x, extent.lo.x - 160.0f, extent.hi.x + 160.0f);
	s_eye.y = clampReal(s_eye.y, extent.lo.y - 160.0f, extent.hi.y + 160.0f);
	const Real gx = clampReal(s_eye.x, extent.lo.x, extent.hi.x);
	const Real gy = clampReal(s_eye.y, extent.lo.y, extent.hi.y);
	Real floorZ = TheTerrainLogic->getGroundHeight(gx, gy);
	Real waterZ = 0.0f;
	if (TheTerrainLogic->isUnderwater(gx, gy, &waterZ) && waterZ > floorZ)
		floorZ = waterZ;
	const Real z = clampReal(s_eye.z, floorZ + 6.0f, 900.0f);
	if (z != s_eye.z)
	{
		s_velocity.z = 0.0f;
		s_eye.z = z;
	}

	eye = s_eye;
	yaw = s_yaw;
	pitch = s_pitch;
	return TRUE;
}
