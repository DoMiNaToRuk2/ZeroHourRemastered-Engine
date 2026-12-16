// Zero Hour Remastered (modern menus) ========================================
// Shared helpers of the modern shell look (Command Tech buttons, navy panels, Bahnschrift). Client drawing only: never asked
// by game logic. The modern look of Generals Online's own kit (tabs, fields, combo boxes, sliders, scroll bars, colours) is
// shown only while ZhrModernShell() is true, i.e. the Modern menu switch is on AND the shell is up, so the in-game HUD,
// control bar, diplomacy, chat, in-game panel and in-game options / quit menus keep Generals Online's look.
// Implemented in GameWindowTransitionsStyles.cpp (images, drawing) and GameWindowManagerScript.cpp (fonts).
//=============================================================================
#pragma once

#include "Lib/BaseType.h"
#include "GameClient/Color.h"

class Image;
class GameFont;
class AsciiString;
class GameWindow;

bool RemasterModernMenu_On();	///< GlobalData.cpp: Options.ini RemasterModernMenu / -remasterModernMenu on|off

/// TRUE when the modern menu switch is on and the shell is active (never during a match).
Bool ZhrModernShell();

/// In the modern shell: the "ZHR-" twin of a fixed-name kit image when the Modern menu pack defines it; otherwise (and in
/// Classic, and in a match) the image of that name, exactly as findImageByName.
const Image *ZhrShellImage( const char *name );

/// Border rows of an image as Generals Online's bordered drawing and kit field checks should see them: the Modern menu pack's
/// "ZHR-" art carries border rows for the modern shell only, so outside it (in a match, where Menus WNDs keep their ZHR- art
/// as before) that art reads as border-less, exactly as it did before the pack had border rows.
Real ZhrImageBorder( const Image *image );

/// TRUE in the modern shell for a window of the LAN lobby, the LAN game setup (8 and 12 players) or Direct Connect (by its
/// layout name): their outer panel, lists and chat take the navy of the modern menus.
Bool ZhrModernLanWindow( GameWindow *window );

/// Modern button art: "ZHR-Buttons-..." images (only windows from Window\Menus WNDs get them).
Bool ZhrIsModernButtonImage( const Image *image );

/// Three-part draw that keeps the art's proportions (caps scaled to the height, middle stretched once).
void ZhrDrawThreeScaled( const Image *left, const Image *middle, const Image *right, Int x, Int y, Int w, Int h, UnsignedInt alpha );

/// In the modern shell: the Bahnschrift face for a Generals Online header template font ("GO..." templates) or a retail
/// Arial / Times New Roman / Generals face; otherwise the font itself. templateName may be null.
GameFont *ZhrModernShellFont( GameFont *font, const char *templateName );

// Modern shell colours (Command Tech)
#define ZHR_COLOR_NAVY_RGB			14, 22, 54
#define ZHR_COLOR_BLUE_RGB			47, 55, 168
#define ZHR_COLOR_ACCENT_RGB		74, 125, 255
#define ZHR_COLOR_HOVER_RGB			37, 52, 255
#define ZHR_COLOR_LIGHT_RGB			143, 176, 255
#define ZHR_COLOR_TEXT_RGB			221, 230, 234
