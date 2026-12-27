// 0 Hour Remastered (comfort options): live display mode switch. See W3DRemasterDisplayMode.h.
// Window, mouse clip and render device only. Nothing here reads or writes game logic, and no random numbers are used.

#include "W3DDevice/GameClient/W3DRemasterDisplayMode.h"
#include "W3DDevice/GameClient/W3DRemasterDisplayModeMath.h"

#if defined(_WIN32)

#include <windows.h>

#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/Display.h"
#include "GameClient/Mouse.h"
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"	// W3DRemaster_HasRendererExtension
#include "WW3D2/ww3d.h"
#include "D3D8on11.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)

extern HWND ApplicationHWnd;

// CommandLine.cpp: -win / -fullscreen was on the command line; the word after -remasterDisplayMode ("" = not given)
extern Bool RemasterDisplayMode_WindowArgGiven();
extern const char* RemasterDisplayMode_SwitchText();

// dx8wrapper.cpp: Set_Device_Resolution may change the windowed state while this is set (only during a switch made here)
extern bool DX8Wrapper_AllowWindowedChange;

// Win32Mouse.cpp: window size and game size while a borderless window stretches the picture (0 = no scaling)
extern Int Win32Mouse_RemasterWindowW, Win32Mouse_RemasterWindowH, Win32Mouse_RemasterGameW, Win32Mouse_RemasterGameH;

static int s_mode = REMASTER_DISPLAY_UNSET;
static bool s_started = false;
static bool s_cycleRequested = false;
static unsigned s_switches = 0;

static const DWORD s_styleMask = WS_POPUP | WS_CAPTION | WS_DLGFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_BORDER;

// The window styles WinMain's initializeAppWindows gives a window (-win) and a fullscreen window
static void setWindowStyle(int mode)
{
	if (!ApplicationHWnd)
		return;
	DWORD style = (DWORD)GetWindowLongPtr(ApplicationHWnd, GWL_STYLE);
	style &= ~s_styleMask;
	style |= WS_POPUP | WS_SYSMENU;
	if (mode == REMASTER_DISPLAY_WINDOWED)
		style |= WS_MINIMIZEBOX | WS_DLGFRAME | WS_CAPTION;
	SetWindowLongPtr(ApplicationHWnd, GWL_STYLE, (LONG_PTR)style);
}

// A window with a title bar: client area = the game's resolution, centred in the work area of the monitor it is on
static void placeWindowed(Int width, Int height, Bool show)
{
	if (!ApplicationHWnd)
		return;
	const DWORD style = (DWORD)GetWindowLongPtr(ApplicationHWnd, GWL_STYLE);
	RECT frame = { 0, 0, 0, 0 };
	AdjustWindowRect(&frame, style, FALSE);
	MONITORINFO mi = { sizeof(MONITORINFO) };
	if (!GetMonitorInfo(MonitorFromWindow(ApplicationHWnd, MONITOR_DEFAULTTOPRIMARY), &mi))
		return;
	int left, top, w, h;
	RemasterDisplayMode_WindowedRect(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom, width, height,
		-frame.left, -frame.top, frame.right, frame.bottom, &left, &top, &w, &h);
	SetWindowPos(ApplicationHWnd, HWND_NOTOPMOST, left, top, w, h, SWP_FRAMECHANGED | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0));
}

static void updateMouseScale()
{
	Win32Mouse_RemasterWindowW = Win32Mouse_RemasterWindowH = Win32Mouse_RemasterGameW = Win32Mouse_RemasterGameH = 0;
	if (s_mode != REMASTER_DISPLAY_BORDERLESS || !ApplicationHWnd || !TheDisplay)
		return;
	RECT rc;
	if (!GetClientRect(ApplicationHWnd, &rc) || rc.right <= 0 || rc.bottom <= 0)
		return;
	const Int gw = (Int)TheDisplay->getWidth(), gh = (Int)TheDisplay->getHeight();
	if (rc.right == gw && rc.bottom == gh)
		return;
	Win32Mouse_RemasterWindowW = rc.right;
	Win32Mouse_RemasterWindowH = rc.bottom;
	Win32Mouse_RemasterGameW = gw;
	Win32Mouse_RemasterGameH = gh;
}

// Window, renderer flag and the game's own "windowed" notes for a mode (no device call)
static void prepareMode(int mode)
{
	const Bool windowed = (mode == REMASTER_DISPLAY_WINDOWED);
	setWindowStyle(mode);
	D3D8on11_SetBorderless(mode == REMASTER_DISPLAY_BORDERLESS);
	TheWritableGlobalData->m_windowed = windowed;
}

// Resets the render device into the mode at the current resolution. The game's resolution, views and assets are kept.
static bool switchTo(int mode)
{
	const Bool windowed = (mode == REMASTER_DISPLAY_WINDOWED);
	const Int width = (Int)TheDisplay->getWidth(), height = (Int)TheDisplay->getHeight();
	prepareMode(mode);
	if (windowed)
		placeWindowed(width, height, TRUE);
	DX8Wrapper_AllowWindowedChange = true;
	const bool ok = (WW3D::Set_Device_Resolution(-1, -1, -1, windowed ? 1 : 0, false) == WW3D_ERROR_OK);
	DX8Wrapper_AllowWindowedChange = false;
	if (!ok)
		return false;
	TheDisplay->setWindowed(windowed);
	if (windowed)
		placeWindowed(width, height, TRUE);	// again: leaving fullscreen may have put the desktop's display mode back
	s_mode = mode;
	updateMouseScale();
	if (TheMouse)
		TheMouse->refreshCursorCapture();	// the mouse is kept inside the new window rectangle
	return true;
}

void W3DRemasterDisplayMode_OnStart(bool nativeRenderer)
{
	if (s_started || !TheGlobalData || TheGlobalData->m_headless)
		return;
	s_started = true;
	int optionsMode = REMASTER_DISPLAY_UNSET;
	{
		OptionPreferences prefs;
		OptionPreferences::const_iterator it = prefs.find("RemasterDisplayMode");
		if (it != prefs.end())
			optionsMode = RemasterDisplayMode_Parse(it->second.str());
	}
	const int switchMode = RemasterDisplayMode_Parse(RemasterDisplayMode_SwitchText());
	const Bool windowedNow = TheGlobalData->m_windowed;
	const int before = windowedNow ? REMASTER_DISPLAY_WINDOWED : REMASTER_DISPLAY_FULLSCREEN;
	s_mode = RemasterDisplayMode_Start(switchMode, RemasterDisplayMode_WindowArgGiven() ? true : false, optionsMode, windowedNow ? true : false, nativeRenderer);
	if (s_mode != before)
	{
		// The device does not exist yet and the window is still hidden: only the window style and the notes change here;
		// the device is then created in this mode (the window is sized and placed with it).
		prepareMode(s_mode);
		// WinMain made a fullscreen window topmost; a window or a borderless window must not stay on top of other programs
		if (s_mode != REMASTER_DISPLAY_FULLSCREEN && ApplicationHWnd)
			SetWindowPos(ApplicationHWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDisplayMode: start mode %s (Options.ini %s, switch %s, -win/-fullscreen %s, renderer %s); Alt+Enter switches",
		RemasterDisplayMode_Name(s_mode), RemasterDisplayMode_Name(optionsMode), RemasterDisplayMode_Name(switchMode),
		RemasterDisplayMode_WindowArgGiven() ? "given" : "not given", nativeRenderer ? "DX11" : "not DX11");
}

void W3DRemasterDisplayMode_RequestCycle()
{
	s_cycleRequested = true;
}

void W3DRemasterDisplayMode_Update()
{
	if (!s_cycleRequested)
		return;
	s_cycleRequested = false;
	if (!s_started || !TheDisplay || !ApplicationHWnd || !TheGlobalData || TheGlobalData->m_headless)
		return;
	if (IsIconic(ApplicationHWnd))
		return;
	if (!W3DRemaster_HasRendererExtension())
	{
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDisplayMode: Alt+Enter ignored (switching while the game runs needs the DX11 renderer)");
		return;
	}
	const int old = s_mode;
	const int next = RemasterDisplayMode_Next(old, true);
	++s_switches;
	if (switchTo(next))
	{
		RECT rc = { 0, 0, 0, 0 };
		GetClientRect(ApplicationHWnd, &rc);
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDisplayMode: switch %u: %s -> %s OK (game %ux%u, window %ldx%ld, mouse scaling %s)", s_switches,
			RemasterDisplayMode_Name(old), RemasterDisplayMode_Name(next), TheDisplay->getWidth(), TheDisplay->getHeight(), rc.right, rc.bottom,
			Win32Mouse_RemasterWindowW > 0 ? "on" : "off");
		return;
	}
	// The device refused: back to the mode it was in
	const bool back = switchTo(old);
	NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterDisplayMode: switch %u: %s -> %s FAILED, %s", s_switches, RemasterDisplayMode_Name(old),
		RemasterDisplayMode_Name(next), back ? "the old mode was put back" : "and the old mode could not be put back");
}

int W3DRemasterDisplayMode_Get()
{
	return s_mode;
}

#else

// SDL3GameEngine switches between the window and fullscreen on the other systems.
void W3DRemasterDisplayMode_OnStart(bool) {}
void W3DRemasterDisplayMode_RequestCycle() {}
void W3DRemasterDisplayMode_Update() {}
int W3DRemasterDisplayMode_Get() { return REMASTER_DISPLAY_UNSET; }

#endif
