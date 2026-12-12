// Zero Hour Remastered (replay controls, switch RemasterReplayControls): a slim control strip added at the top middle of the
// screen while a replay is watched - pause / resume, speed 0.5x 1x 2x 4x 8x and a seek bar (forward = the game's own replay
// fast mode up to the chosen frame; back = the replay is restarted from the beginning and fast-forwarded to the frame).
// CLIENT ONLY: it only changes WHEN the logic is stepped (pause, logic steps per second, fast mode), never what a step
// does; the replay's own CRC checks keep running. Nothing is moved, removed or restyled in the game's own screens.
// Off unless Options.ini RemasterReplayControls = On or -remasterReplayControls on.

#pragma once

#include "Lib/BaseType.h"

class GameMessageTranslator;

namespace RemasterReplayControls
{
	/// Is the switch on (Options.ini RemasterReplayControls / -remasterReplayControls; never in headless runs)?
	Bool enabled();
	/// Once per engine update, after the client messages and before the logic step (GameEngine::update).
	void update();
	/// Once per drawn frame, at the end of InGameUI::postDraw (under the game's own windows).
	void draw();
	/// W3DDisplay: TRUE = leave this render update undrawn (only at speeds above 1x, to keep the draws at the display rate
	/// while the logic steps several times between two draws). Always FALSE when the switch is off.
	Bool skipDraw();
	/// The mouse translator (attached by GameClient::init just before the window translator).
	GameMessageTranslator* createTranslator();
}
