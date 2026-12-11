// 0 Hour Remastered (comfort options): live display mode switch - the parts with no engine or Windows dependency, so the
// offline self-test (scratchpad\display\dm_selftest.cpp) compiles this header alone.
// Client / window only: nothing here is read by the game logic.

#pragma once

enum RemasterDisplayModeType
{
	REMASTER_DISPLAY_UNSET = -1,	///< no RemasterDisplayMode key / switch: what the command line asks for (-win = a window, else fullscreen)
	REMASTER_DISPLAY_FULLSCREEN = 0,	///< classic fullscreen: topmost, the display mode follows the game's resolution, minimised on focus loss
	REMASTER_DISPLAY_BORDERLESS = 1,	///< borderless window over the whole monitor in the desktop's mode (native DX11 renderer only)
	REMASTER_DISPLAY_WINDOWED = 2,	///< a normal window with a title bar, as -win
	REMASTER_DISPLAY_COUNT = 3
};

inline char RemasterDisplayMode_Lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/// "Fullscreen" / "Borderless" / "Windowed" (any case, spaces around ignored). Anything else, empty or null: UNSET.
inline int RemasterDisplayMode_Parse(const char* text)
{
	if (!text)
		return REMASTER_DISPLAY_UNSET;
	while (*text == ' ' || *text == '\t')
		++text;
	char word[16];
	int n = 0;
	while (text[n] && text[n] != ' ' && text[n] != '\t' && text[n] != '\r' && text[n] != '\n' && n < 15)
	{
		word[n] = RemasterDisplayMode_Lower(text[n]);
		++n;
	}
	word[n] = 0;
	const char* rest = text + n;
	while (*rest == ' ' || *rest == '\t' || *rest == '\r' || *rest == '\n')
		++rest;
	if (*rest)
		return REMASTER_DISPLAY_UNSET;	// more than one word
	static const char* const names[REMASTER_DISPLAY_COUNT] = { "fullscreen", "borderless", "windowed" };
	for (int i = 0; i < REMASTER_DISPLAY_COUNT; ++i)
	{
		const char* a = names[i];
		const char* b = word;
		while (*a && *a == *b)
		{
			++a;
			++b;
		}
		if (!*a && !*b)
			return i;
	}
	return REMASTER_DISPLAY_UNSET;
}

inline const char* RemasterDisplayMode_Name(int mode)
{
	switch (mode)
	{
	case REMASTER_DISPLAY_FULLSCREEN: return "Fullscreen";
	case REMASTER_DISPLAY_BORDERLESS: return "Borderless";
	case REMASTER_DISPLAY_WINDOWED: return "Windowed";
	default: return "unset";
	}
}

/// Alt+Enter order: Fullscreen -> Borderless -> Windowed -> Fullscreen. Without the native DX11 renderer there is no
/// borderless mode, so it is skipped.
inline int RemasterDisplayMode_Next(int mode, bool borderlessAvailable)
{
	int next = (mode < 0 || mode >= REMASTER_DISPLAY_COUNT) ? REMASTER_DISPLAY_FULLSCREEN : (mode + 1) % REMASTER_DISPLAY_COUNT;
	if (next == REMASTER_DISPLAY_BORDERLESS && !borderlessAvailable)
		next = REMASTER_DISPLAY_WINDOWED;
	return next;
}

/// The mode the game starts in. Strongest first: the -remasterDisplayMode switch, then -win / -fullscreen on the command
/// line, then Options.ini RemasterDisplayMode, then what the game does without any of them (windowedNow: -win was given).
/// Borderless without the native DX11 renderer becomes Fullscreen.
inline int RemasterDisplayMode_Start(int switchMode, bool windowArgGiven, int optionsMode, bool windowedNow, bool borderlessAvailable)
{
	int mode = windowedNow ? REMASTER_DISPLAY_WINDOWED : REMASTER_DISPLAY_FULLSCREEN;
	if (switchMode >= 0 && switchMode < REMASTER_DISPLAY_COUNT)
		mode = switchMode;
	else if (!windowArgGiven && optionsMode >= 0 && optionsMode < REMASTER_DISPLAY_COUNT)
		mode = optionsMode;
	if (mode == REMASTER_DISPLAY_BORDERLESS && !borderlessAvailable)
		mode = REMASTER_DISPLAY_FULLSCREEN;
	return mode;
}

/// WM_SYSKEYDOWN for Alt+Enter: the Enter key (0x0D) with the ALT bit (29) set and not an auto-repeat (bit 30 clear).
inline bool RemasterDisplayMode_IsAltEnter(unsigned long long wParam, long long lParam)
{
	return wParam == 0x0D && (lParam & (1ll << 29)) != 0 && (lParam & (1ll << 30)) == 0;
}

/// Where a window with a title bar goes: outer size = client size + frame, centred in the monitor's work area; if it is
/// larger than the work area its top left corner stays on the monitor so the title bar can be reached.
inline void RemasterDisplayMode_WindowedRect(int workLeft, int workTop, int workRight, int workBottom,
	int clientW, int clientH, int frameLeft, int frameTop, int frameRight, int frameBottom,
	int* left, int* top, int* width, int* height)
{
	const int w = clientW + frameLeft + frameRight;
	const int h = clientH + frameTop + frameBottom;
	int x = workLeft + ((workRight - workLeft) - w) / 2;
	int y = workTop + ((workBottom - workTop) - h) / 2;
	if (x < workLeft)
		x = workLeft;
	if (y < workTop)
		y = workTop;
	*left = x;
	*top = y;
	*width = w;
	*height = h;
}

/// Borderless at a game resolution other than the monitor's: the picture is stretched over the window, so a mouse position
/// in window pixels becomes one in game pixels. Same sizes (or nothing known): unchanged.
inline int RemasterDisplayMode_ScaleMouse(int pos, int windowSize, int gameSize)
{
	if (windowSize <= 0 || gameSize <= 0 || windowSize == gameSize)
		return pos;
	long long scaled = ((long long)pos * gameSize) / windowSize;
	if (scaled < 0)
		scaled = 0;
	if (scaled > gameSize - 1)
		scaled = gameSize - 1;
	return (int)scaled;
}
