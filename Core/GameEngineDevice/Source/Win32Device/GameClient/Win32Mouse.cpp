/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: Win32Mouse.cpp ///////////////////////////////////////////////////////////////////////////
// Created:    Colin Day, July 2001
// Desc:       Interface for the mouse using only the Win32 messages
///////////////////////////////////////////////////////////////////////////////////////////////////

#include <windows.h>

#include "Common/Debug.h"
#if defined(GENONLINE)
#include "Common/File.h"
#include "Common/FileSystem.h"
#endif
#include "Common/GlobalData.h"
#include "Common/LocalFileSystem.h"
#include "GameClient/GameClient.h"
#if defined(GENONLINE)
#include "GameClient/Display.h"
#endif
#include "Win32Device/GameClient/Win32Mouse.h"
#include "Win32Device/GameClient/RemasterSharpCursor.h"	// Zero Hour Remastered: crisp cursors on big screens
#include "Common/OptionPreferences.h"	// Options.ini RemasterSharpHUD
#include "GameClient/Display.h"
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)
#include "WinMain.h"

#include <cstdio>
#include <vector>


// EXTERN /////////////////////////////////////////////////////////////////////////////////////////
extern Win32Mouse *TheWin32Mouse;

HCURSOR cursorResources[Mouse::NUM_MOUSE_CURSORS][MAX_2D_CURSOR_DIRECTIONS];

// Zero Hour Remastered (sharp interface): crisp mouse cursors on big screens, see RemasterSharpCursor.h.
// Draw only (Windows draws the cursor): nothing here is read by game logic.
static int s_sharpCursorSize = 0;		///< pixel size the loaded cursors were made for (32 = the original files, 0 = nothing loaded yet)
static int s_sharpCursorSwitch = -2;	///< RemasterSharpHUD: -2 = not read yet, 0 = off, 1 = on

/// Is RemasterSharpHUD on? Options.ini RemasterSharpHUD = On / Off (default Off, also when missing), overridden by
/// -remasterSharpHUD <on|off>. Read once. (Read here directly so the cursor code stands on its own.)
static bool remasterSharpCursorOn()
{
	if (s_sharpCursorSwitch == -2)
	{
		int on = RemasterSharpCursor_FindSwitch(GetCommandLineA(), "-remasterSharpHUD");
		if (on < 0)
		{
			OptionPreferences prefs;
			OptionPreferences::const_iterator it = prefs.find("RemasterSharpHUD");
			on = (it != prefs.end()) ? RemasterSharpCursor_ParseOnOff(it->second.str()) : 0;
		}
		s_sharpCursorSwitch = on;
	}
	return s_sharpCursorSwitch == 1;
}

/// How many lines high the picture is that the cursor is drawn over: the game window's inside once the display is
/// up, the chosen resolution before that.
static int remasterSharpCursorScreenHeight()
{
	if (TheDisplay && ApplicationHWnd)
	{
		RECT rect;
		if (::GetClientRect(ApplicationHWnd, &rect) && rect.bottom - rect.top > 0)
			return rect.bottom - rect.top;
		return (int)TheDisplay->getHeight();
	}
	return TheGlobalData ? TheGlobalData->m_yResolution : 0;
}

/// The cursor size (pixels) wanted right now: 32 = the original cursor files.
static int remasterSharpCursorWantedSize()
{
	if (!remasterSharpCursorOn())
		return 32;
	// test only: -remasterSharpCursorSize <33..128> fixes the size whatever the screen (pictures of the 1440p / 4K
	// cursor on a smaller monitor)
	static int forced = -2;
	if (forced == -2)
		forced = RemasterSharpCursor_FindNumber(GetCommandLineA(), "-remasterSharpCursorSize");
	if (forced > 32)
		return forced > 128 ? 128 : forced;
	return RemasterSharpCursor_SizeForHeight(remasterSharpCursorScreenHeight());
}

/// Loads a cursor file and has every frame redrawn at size x size. nullptr = could not (the caller then loads the
/// original file the normal way).
static HCURSOR remasterLoadSharpCursor(const char *path, int size, int &framesOut)
{
	FILE *file = fopen(path, "rb");
	if (!file)
		return nullptr;
	std::vector<uint8_t> original;
	uint8_t block[4096];
	size_t got;
	while ((got = fread(block, 1, sizeof(block), file)) > 0 && original.size() < 4 * 1024 * 1024)
		original.insert(original.end(), block, block + got);
	fclose(file);

	std::vector<uint8_t> sharp;
	int frames = 0;
	if (!RemasterSharpCursor_UpscaleAni(original.data(), original.size(), size, sharp, &frames))
		return nullptr;
	HCURSOR cursor = (HCURSOR)CreateIconFromResourceEx(sharp.data(), (DWORD)sharp.size(), FALSE, 0x00030000, size, size, 0);
	if (cursor)
		framesOut += frames;
	return cursor;
}
///////////////////////////////////////////////////////////////////////////////////////////////////
// PRIVATE FUNCTIONS //////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

#if defined(GENONLINE)
// GenOnline @feature arcticdolphin 08/11/2026 Little endian 32 bit read for the cursor file parser.
static UnsignedInt readCursorUInt32( const UnsignedByte *p )
{
	return (UnsignedInt)p[0] | ((UnsignedInt)p[1] << 8) | ((UnsignedInt)p[2] << 16) | ((UnsignedInt)p[3] << 24);
}

// GenOnline @feature arcticdolphin 11/12/2026 The cursors take the size of the Windows cursor: 32 pixels at 100% display scaling, larger with display scaling.
// GetDpiForWindow is looked up at run time, because Windows 7 does not have it.
static Int scaledCursorSize()
{
	typedef UINT (WINAPI *GetDpiForWindowFunc)(HWND);
	static const GetDpiForWindowFunc getDpiForWindow =
		reinterpret_cast<GetDpiForWindowFunc>(::GetProcAddress(::GetModuleHandleA("user32.dll"), "GetDpiForWindow"));
	const UINT dpi = getDpiForWindow != nullptr && ApplicationHWnd != nullptr ? getDpiForWindow(ApplicationHWnd) : 0;
	return dpi > 96 ? ::MulDiv(32, dpi, 96) : 32;
}
// GenOnline @feature arcticdolphin 11/12/2026 Load a cursor file at the scaled size, which LoadCursorFromFile cannot do.
static HCURSOR loadScaledCursorFile( const char *path )
{
	const Int side = scaledCursorSize();
	return (HCURSOR)LoadImageA(nullptr, path, IMAGE_CURSOR, side, side, LR_LOADFROMFILE);
}
// GenOnline @feature arcticdolphin 08/11/2026 Create a cursor from the first image of a .cur file held in memory.
static HCURSOR createCursorFromCurData( const UnsignedByte *data, UnsignedInt size )
{
	if (size < 22)
		return nullptr;

	const UnsignedInt type = data[2] | (data[3] << 8);
	const UnsignedInt count = data[4] | (data[5] << 8);
	if (count == 0)
		return nullptr;

	// a .cur entry holds the hotspot where an .ico entry holds planes and bit count
	UnsignedInt hotX = 0;
	UnsignedInt hotY = 0;
	if (type == 2)
	{
		hotX = data[10] | (data[11] << 8);
		hotY = data[12] | (data[13] << 8);
	}

	const UnsignedInt imageSize = readCursorUInt32(data + 14);
	const UnsignedInt imageOffset = readCursorUInt32(data + 18);
	if (imageOffset > size || imageSize > size - imageOffset || imageSize < 40)
		return nullptr;

	// CreateIconFromResourceEx takes a cursor image as its hotspot followed by the bitmap
	UnsignedByte *resource = NEW UnsignedByte[imageSize + 4];
	resource[0] = (UnsignedByte)(hotX & 0xFF);
	resource[1] = (UnsignedByte)(hotX >> 8);
	resource[2] = (UnsignedByte)(hotY & 0xFF);
	resource[3] = (UnsignedByte)(hotY >> 8);
	memcpy(resource + 4, data + imageOffset, imageSize);

	const Int side = scaledCursorSize();
	HCURSOR cursor = (HCURSOR)CreateIconFromResourceEx(resource, imageSize + 4, FALSE, 0x00030000, side, side, LR_DEFAULTCOLOR);
	delete[] resource;
	return cursor;
}

// GenOnline @feature arcticdolphin 08/11/2026 Load an .ani through TheFileSystem so archived cursors work, and only its first frame is used.
static HCURSOR loadArchiveCursor( const char *path )
{
	if (TheFileSystem == nullptr)
		return nullptr;

	File *file = TheFileSystem->openFile(path, File::READ | File::BINARY);
	if (file == nullptr)
		return nullptr;

	const Int fileSize = file->size();
	char *buffer = file->readEntireAndClose();
	if (buffer == nullptr)
		return nullptr;

	const UnsignedByte *data = (const UnsignedByte *)buffer;
	const UnsignedInt size = fileSize > 0 ? (UnsignedInt)fileSize : 0;
	HCURSOR cursor = nullptr;

	if (size >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "ACON", 4) == 0)
	{
		UnsignedInt pos = 12;
		while (pos + 8 <= size)
		{
			const UnsignedInt chunkSize = readCursorUInt32(data + pos + 4);
			if (chunkSize > size - pos - 8)
				break;

			if (chunkSize >= 4 && memcmp(data + pos, "LIST", 4) == 0 && memcmp(data + pos + 8, "fram", 4) == 0)
			{
				const UnsignedInt end = pos + 8 + chunkSize;
				UnsignedInt sub = pos + 12;
				while (sub + 8 <= end)
				{
					const UnsignedInt subSize = readCursorUInt32(data + sub + 4);
					if (subSize > end - sub - 8)
						break;

					if (memcmp(data + sub, "icon", 4) == 0)
					{
						cursor = createCursorFromCurData(data + sub + 8, subSize);
						break;
					}
					sub += 8 + subSize + (subSize & 1);
				}
				break;
			}
			pos += 8 + chunkSize + (chunkSize & 1);
		}
	}

	delete[] buffer;
	return cursor;
}

#endif
//-------------------------------------------------------------------------------------------------
/** Get a mouse event from the buffer if available, we need to translate
	* from the windows message meanings to our own internal mouse
	* structure */
//-------------------------------------------------------------------------------------------------
UnsignedByte Win32Mouse::getMouseEvent( MouseIO *result, Bool flush )
{

	// if there is nothing here there is no event data to do
	if( m_eventBuffer[ m_nextGetIndex ].msg == 0 )
		return MOUSE_NONE;

	// translate the win32 mouse message to our own system
	translateEvent( m_nextGetIndex, result );

	// remove this event from the buffer by setting msg to zero
	m_eventBuffer[ m_nextGetIndex ].msg = 0;

	//
	// our next get index will now be advanced to the next index, wrapping at
	// the mad
	//
	m_nextGetIndex++;
	if( m_nextGetIndex >= Mouse::NUM_MOUSE_EVENTS )
		m_nextGetIndex = 0;

	// got event OK and all done with this one
	return MOUSE_OK;

}

//-------------------------------------------------------------------------------------------------
/** Translate a win32 mouse event to our own event info */
//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered (comfort options): set by the display mode switch while a borderless window stretches the picture
// (window size and game resolution differ); all 0 = mouse positions are used as they are.
Int Win32Mouse_RemasterWindowW = 0, Win32Mouse_RemasterWindowH = 0, Win32Mouse_RemasterGameW = 0, Win32Mouse_RemasterGameH = 0;

void Win32Mouse::translateEvent( UnsignedInt eventIndex, MouseIO *result )
{
	UINT msg = m_eventBuffer[ eventIndex ].msg;
	WPARAM wParam = m_eventBuffer[ eventIndex ].wParam;
	LPARAM lParam = m_eventBuffer[ eventIndex ].lParam;

	// set these to defaults
	result->leftState = result->middleState = result->rightState = MBS_None;
	result->pos.x = result->pos.y = result->wheelPos = 0;

	// Time is the same for all events
	result->time = m_eventBuffer[ eventIndex ].time;

	switch( msg )
	{

		// ------------------------------------------------------------------------
		case WM_LBUTTONDOWN:
		{

			result->leftState = MBS_Down;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_LBUTTONUP:
		{

			result->leftState = MBS_Up;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_LBUTTONDBLCLK:
		{

			result->leftState = MBS_DoubleClick;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_MBUTTONDOWN:
		{

			result->middleState = MBS_Down;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_MBUTTONUP:
		{

			result->middleState = MBS_Up;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_MBUTTONDBLCLK:
		{

			result->middleState = MBS_DoubleClick;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_RBUTTONDOWN:
		{

			result->rightState = MBS_Down;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_RBUTTONUP:
		{

			result->rightState = MBS_Up;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_RBUTTONDBLCLK:
		{

			result->rightState = MBS_DoubleClick;
			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case WM_MOUSEMOVE:
		{

			result->pos.x = LOWORD( lParam );
			result->pos.y = HIWORD( lParam );
			break;

		}

		// ------------------------------------------------------------------------
		case 0x020A:	// WM_MOUSEWHEEL
		{
			POINT p;

			// translate the screen mouse position to be relative to the application window
			p.x = LOWORD( lParam );
			p.y = HIWORD( lParam );
			ScreenToClient( ApplicationHWnd, &p );

			// note the short cast here to keep signed information in tact
			result->wheelPos = (Short)HIWORD( wParam );
			result->pos.x = p.x;
			result->pos.y = p.y;
			break;

		}

		// ------------------------------------------------------------------------
		default:
		{

			DEBUG_CRASH(( "translateEvent: Unknown Win32 mouse event [%d,%d,%d]",
							 msg, wParam, lParam ));
			return;

		}

	}

	// 0 Hour Remastered (comfort options): a borderless window larger or smaller than the game's resolution stretches the
	// picture, so the position in window pixels becomes one in game pixels. All four are 0 otherwise (nothing changes).
	if (Win32Mouse_RemasterWindowW > 0 && Win32Mouse_RemasterWindowH > 0 && Win32Mouse_RemasterGameW > 0 && Win32Mouse_RemasterGameH > 0)
	{
		Int x = (Int)(((Int64)result->pos.x * Win32Mouse_RemasterGameW) / Win32Mouse_RemasterWindowW);
		Int y = (Int)(((Int64)result->pos.y * Win32Mouse_RemasterGameH) / Win32Mouse_RemasterWindowH);
		if (x > Win32Mouse_RemasterGameW - 1) x = Win32Mouse_RemasterGameW - 1;
		if (y > Win32Mouse_RemasterGameH - 1) y = Win32Mouse_RemasterGameH - 1;
		if (x < 0) x = 0;
		if (y < 0) y = 0;
		result->pos.x = x;
		result->pos.y = y;
	}
#if defined(GENONLINE)
	else
	{
		// GenOnline @feature arcticdolphin 22/11/2026 Borderless fullscreen stretches a smaller back buffer over the monitor, so window pixels map back to game pixels.
		// (merge27: only when the Remaster mapping above is not in use, so the position is never scaled twice)
		RECT client;
		if (TheDisplay && ::GetClientRect(ApplicationHWnd, &client) && client.right > 0 && client.bottom > 0)
		{
			result->pos.x = result->pos.x * (Int)TheDisplay->getWidth() / client.right;
			result->pos.y = result->pos.y * (Int)TheDisplay->getHeight() / client.bottom;
		}
	}
#endif

}

///////////////////////////////////////////////////////////////////////////////////////////////////
// PUBLIC FUNCTIONS ///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Win32Mouse::Win32Mouse()
{

	// zero our event list
	memset( &m_eventBuffer, 0, sizeof( m_eventBuffer ) );

	m_nextFreeIndex = 0;
	m_nextGetIndex = 0;
	m_currentWin32Cursor = NONE;
	for (Int i=0; i<NUM_MOUSE_CURSORS; i++)
		for (Int j=0; j<MAX_2D_CURSOR_DIRECTIONS; j++)
			cursorResources[i][j]=nullptr;
	m_directionFrame=0; //points up.
	m_lostFocus = FALSE;
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Win32Mouse::~Win32Mouse()
{

	// remove our global reference that was for the WndProc() only
	TheWin32Mouse = nullptr;

}

//-------------------------------------------------------------------------------------------------
/** Initialize our device */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::init()
{

	// extending functionality
	Mouse::init();

	//
	// when we receive messages from a Windows message procedure, the mouse
	// moves report the current cursor position and not deltas, our mouse
	// needs to process those positions as absolute and not relative
	//
	m_inputMovesAbsolute = TRUE;

}

//-------------------------------------------------------------------------------------------------
/** Reset */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::reset()
{

	// extend
	Mouse::reset();

}

//-------------------------------------------------------------------------------------------------
/** Update, called once per frame */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::update()
{

	// extend
	Mouse::update();

}

//-------------------------------------------------------------------------------------------------
/** Add a window message event along with its WPARAM and LPARAM parameters
	* to our input storage buffer */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::addWin32Event( UINT msg, WPARAM wParam, LPARAM lParam, DWORD time )
{

	//
	// we can only add this event if our next free index does not already
	// have an event in it, if it does ... our buffer is full and this input
	// event will be lost
	//
	if( m_eventBuffer[ m_nextFreeIndex ].msg != 0 )
		return;

	// add to this index
	m_eventBuffer[ m_nextFreeIndex ].msg = msg;
	m_eventBuffer[ m_nextFreeIndex ].wParam = wParam;
	m_eventBuffer[ m_nextFreeIndex ].lParam = lParam;
	m_eventBuffer[ m_nextFreeIndex ].time = time;

	// wrap index at max
	m_nextFreeIndex++;
	if( m_nextFreeIndex >= Mouse::NUM_MOUSE_EVENTS )
		m_nextFreeIndex = 0;

}

extern HINSTANCE ApplicationHInstance;

void Win32Mouse::setVisibility(Bool visible)
{
	//Extend
	Mouse::setVisibility(visible);
	//Maybe need to set cursor to force hiding of some cursors.
	Win32Mouse::setCursor(getMouseCursor());
}

//-------------------------------------------------------------------------------------------------
void Win32Mouse::loseFocus()
{
	Mouse::loseFocus();
	m_lostFocus = true;
}

//-------------------------------------------------------------------------------------------------
void Win32Mouse::regainFocus()
{
	Mouse::regainFocus();
	m_lostFocus = false;
}

/**Preload all the cursors we may need during the game.  This must be done before the D3D device
is created to avoid cursor corruption on buggy ATI Radeon cards. */
void Win32Mouse::initCursorResources()
{
	// Zero Hour Remastered (sharp interface): with RemasterSharpHUD on and a screen higher than 1080 lines every
	// cursor is redrawn bigger and smooth-edged from its own file as it is loaded (off / small screen: untouched).
	const int sharpSize = remasterSharpCursorWantedSize();
	const DWORD sharpStart = GetTickCount();
	Int sharpFiles = 0, sharpDone = 0, sharpFrames = 0;

	for (Int cursor=FIRST_CURSOR; cursor<NUM_MOUSE_CURSORS; cursor++)
	{
		for (Int direction=0; direction<m_cursorInfo[cursor].numDirections; direction++)
		{	if (!cursorResources[cursor][direction] && !m_cursorInfo[cursor].textureName.isEmpty())
			{
				//this cursor has never been loaded before.
				char resourcePath[256];
				//Check if this is a directional cursor
				if (m_cursorInfo[cursor].numDirections > 1)
					snprintf(resourcePath, ARRAY_SIZE(resourcePath), "data\\cursors\\%s%d.ANI",
						m_cursorInfo[cursor].textureName.str(), direction);
				else
					snprintf(resourcePath, ARRAY_SIZE(resourcePath), "data\\cursors\\%s.ANI",
						m_cursorInfo[cursor].textureName.str());

				// check for a MOD cursor.
				Bool loaded = FALSE;
				if (TheGlobalData->m_modDir.isNotEmpty())
				{
					AsciiString fname;
					if (m_cursorInfo[cursor].numDirections > 1)
						fname.format("%sdata\\cursors\\%s%d.ANI", TheGlobalData->m_modDir.str(), m_cursorInfo[cursor].textureName.str(), direction);
					else
						fname.format("%sdata\\cursors\\%s.ANI", TheGlobalData->m_modDir.str(), m_cursorInfo[cursor].textureName.str());

					if (TheLocalFileSystem->doesFileExist(fname.str()))
					{
						if (sharpSize > 32)
							cursorResources[cursor][direction]=remasterLoadSharpCursor(fname.str(), sharpSize, sharpFrames);
						if (cursorResources[cursor][direction])
							sharpDone++;
						else
#if defined(GENONLINE)
							cursorResources[cursor][direction]=loadScaledCursorFile(fname.str());
#else
							cursorResources[cursor][direction]=LoadCursorFromFile(fname.str());
#endif
						loaded = TRUE;
					}
				}

				if (!loaded)
				{
					if (sharpSize > 32)
						cursorResources[cursor][direction]=remasterLoadSharpCursor(resourcePath, sharpSize, sharpFrames);
					if (cursorResources[cursor][direction])
						sharpDone++;
					else
#if defined(GENONLINE)
						cursorResources[cursor][direction]=loadScaledCursorFile(resourcePath);
#else
						cursorResources[cursor][direction]=LoadCursorFromFile(resourcePath);
#endif
				}
				sharpFiles++;
#if defined(GENONLINE)

				// GenOnline @feature arcticdolphin 08/11/2026 A cursor missing on disk may ship inside an archive, such as the GO Hand.
				if (!cursorResources[cursor][direction])
					cursorResources[cursor][direction]=loadArchiveCursor(resourcePath);

				// GenOnline @feature arcticdolphin 08/11/2026 Hand shows the Normal cursor when its art is missing.
				if (!cursorResources[cursor][direction] && cursor == HAND)
					cursorResources[cursor][direction]=cursorResources[NORMAL][0];

#endif
				DEBUG_ASSERTCRASH(cursorResources[cursor][direction], ("MissingCursor %s",resourcePath));
			}
		}
//		SetCursor(cursorResources[cursor][m_directionFrame]);
	}

	if (sharpFiles > 0 || s_sharpCursorSize == 0)
	{
		if (!remasterSharpCursorOn())
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD cursors: off (original 32 pixel cursors)");
		else if (sharpSize <= 32)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD cursors: on, screen %d lines high: the original 32 pixel cursors fit, nothing redrawn",
				remasterSharpCursorScreenHeight());
		else
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSharpHUD cursors: on, %d pixels (screen %d lines high): %d of %d cursor files redrawn (%d frames) in %d ms",
				sharpSize, remasterSharpCursorScreenHeight(), sharpDone, sharpFiles, sharpFrames, (int)(GetTickCount() - sharpStart));
	}
	s_sharpCursorSize = sharpSize;
}

/// Zero Hour Remastered (sharp interface): the screen size changed (resolution or window mode switch) so the
/// cursors no longer fit it: let go of the loaded ones and load them again at the new size.
static void remasterReloadCursorsForNewSize(Win32Mouse *mouse)
{
	SetCursor( nullptr );
	for (Int cursor=0; cursor<Mouse::NUM_MOUSE_CURSORS; cursor++)
	{
		for (Int direction=0; direction<MAX_2D_CURSOR_DIRECTIONS; direction++)
		{
			if (cursorResources[cursor][direction])
			{
				// (merge27: GO may let HAND share the NORMAL cursor handle, so every copy of a handle is cleared and it is destroyed once)
				const HCURSOR handle = cursorResources[cursor][direction];
				for (Int c=0; c<Mouse::NUM_MOUSE_CURSORS; c++)
					for (Int d=0; d<MAX_2D_CURSOR_DIRECTIONS; d++)
						if (cursorResources[c][d] == handle)
							cursorResources[c][d]=nullptr;
				DestroyCursor(handle);
			}
		}
	}
	mouse->initCursorResources();
}

//-------------------------------------------------------------------------------------------------
/** Super basic simplistic cursor */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::setCursor( MouseCursor cursor )
{
	// extend
	Mouse::setCursor( cursor );

	if (m_lostFocus)
		return;	//stop messing with mouse cursor if we don't have focus.

	// Zero Hour Remastered (sharp interface): follow a resolution / window mode change
	if (s_sharpCursorSize != 0 && remasterSharpCursorWantedSize() != s_sharpCursorSize)
		remasterReloadCursorsForNewSize(this);

	if (cursor == NONE || !m_visible)
		SetCursor( nullptr );
	else
	{
		SetCursor(cursorResources[cursor][m_directionFrame]);
	}

	// save current cursor
	m_currentWin32Cursor=m_currentCursor = cursor;

}

//-------------------------------------------------------------------------------------------------
/** Capture the mouse to our application */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::capture()
{

	RECT rect;
	::GetClientRect(ApplicationHWnd, &rect);

	POINT leftTop;
	leftTop.x = rect.left;
	leftTop.y = rect.top;

	POINT rightBottom;
	rightBottom.x = rect.right;
	rightBottom.y = rect.bottom;

	::ClientToScreen(ApplicationHWnd, &leftTop);
	::ClientToScreen(ApplicationHWnd, &rightBottom);

	rect.left = leftTop.x;
	rect.top = leftTop.y;
	rect.right = rightBottom.x;
	rect.bottom = rightBottom.y;

	if (::ClipCursor(&rect))
	{
		onCursorCaptured(true);
	}

}

//-------------------------------------------------------------------------------------------------
/** Release the mouse capture for our app window */
//-------------------------------------------------------------------------------------------------
void Win32Mouse::releaseCapture()
{

	if (::ClipCursor(nullptr))
	{
		onCursorCaptured(false);
	}

}
