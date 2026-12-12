// RemasterButtonKeys.h
// Zero Hour Remastered (uifix): the player's own letters for the command-bar buttons (build and ability buttons).
//
// Each button takes its key from the '&' in its text ("&Power Plant" = P, from generals.csf). The launcher's Keys page writes
// the [Buttons] part of <UserData>\ZHR_KeyBindings.ini, one line per changed button text label:
//     [Buttons]
//     CONTROLBAR:ConstructAmericaPowerPlant = KEY_J
// RemasterKeyBindings.cpp reads it at start (RemasterButtonKeys_Set). Wherever the game takes a button's letter from its text
// (HotKeyManager::searchHotKey) and where it shows that text (the button's tooltip), the '&' is moved to the new letter: the
// first such letter in the text, else " (&J)" is added at the end. KEY_NONE = no letter. The key is the same key position the
// game reads for buttons (Keyboard::getPrintableKey). No line = the game's own text and letter. Client only: buttons send
// the same commands as a click.

#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"

class GameWindow;

/// Forget every override (used by the self-test).
void RemasterButtonKeys_Clear();
/// Set the key of one button text label (KeyDefType; KEY_NONE = no letter). Returns false for a key buttons cannot use.
Bool RemasterButtonKeys_Set(const char *label, Int key);
/// How many button labels have their own key.
Int RemasterButtonKeys_Count();
/// The n-th override (in the file's order): label and key. False past the end.
Bool RemasterButtonKeys_Get(Int n, AsciiString &label, Int &key);
/// If the player gave this label its own key: move the '&' in text (the label's text) to it and return TRUE.
Bool RemasterButtonKeys_Relabel(const AsciiString &label, UnicodeString &text);
/// Pure: text with its '&' moved to the first letter ch (any case); ch 0 = no '&'; not in the text = " (&C)" added.
UnicodeString RemasterButtonKeys_MoveAmp(const UnicodeString &text, WideChar ch);

/// Testing aid only (null in play): called by HotKeyManager::executeHotKey with the button window a key found (or nullptr).
typedef void (*RemasterButtonKeyPressedFunc)(GameWindow *win, const AsciiString &key);
extern RemasterButtonKeyPressedFunc TheRemasterButtonKeyPressed;
