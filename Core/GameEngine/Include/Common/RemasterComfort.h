// 0 Hour Remastered (comfort options): skip the start-up logos, and one master volume on top of the game's own
// music / sound / voice levels. Client only: sound output and the start-up screens, never read by game logic.
//
// Options.ini (missing = the classic behaviour):
//   RemasterSkipIntro    = Off (default) / On : go straight to the main menu, no logo movie and no logo screens
//   RemasterMasterVolume = 0..100 (default 100): overall loudness of everything the game plays
// Switches for tests: -remasterSkipIntro <on|off>, -remasterMasterVolume <0..100>.
//
// The small sums live here as plain inline functions (no engine types) so an offline self-test can compile them.
#pragma once

#include <cmath>
#include <cstdlib>

/// Reads "0".."100" (spaces around it and a decimal part are fine). Returns false when the text holds no number;
/// out is then left alone. Values outside 0..100 are pulled to the nearest end.
inline bool RemasterMasterVolume_ParsePercent(const char* text, int& out)
{
	if (text == nullptr)
		return false;
	char* end = nullptr;
	const double v = std::strtod(text, &end);
	if (end == text || !(v == v))
		return false;
	if (v <= 0.0)
		out = 0;
	else if (v >= 100.0)
		out = 100;
	else
		out = (int)(v + 0.5);
	return true;
}

/// The loudness factor for a master volume of 0..100. It follows the same curve as the game's own volume sliders
/// (level ^ 5/3, the curve Miles uses), so 50 here sounds like 50 on a slider: about a third of the signal, -10 dB.
/// 100 is exactly 1 (nothing changes), 0 is silence.
inline float RemasterMasterVolume_GainFromPercent(int percent)
{
	if (percent >= 100)
		return 1.0f;
	if (percent <= 0)
		return 0.0f;
	return (float)std::pow(percent / 100.0, 5.0 / 3.0);
}

/// For players that apply the slider curve themselves (Bink takes a slider-style level): the level factor that
/// ends up as RemasterMasterVolume_GainFromPercent after their own ^5/3.
inline float RemasterMasterVolume_LevelFromPercent(int percent)
{
	if (percent >= 100)
		return 1.0f;
	if (percent <= 0)
		return 0.0f;
	return percent / 100.0f;
}

/// Is "skip the start-up logos" on? Options.ini RemasterSkipIntro, overridden by -remasterSkipIntro on|off.
bool RemasterSkipIntro_On();
/// Logo intro: play the Zero Hour Remastered logo movie once at game start (before the EA logo, and also when the
/// start-up logos are skipped)? Options.ini RemasterLogoIntro = On / Off (missing = Off), overridden by
/// -remasterLogoIntro on|off. Client only (start-up screen), never read by game logic.
bool RemasterLogoIntro_On();
/// True while the logo intro movie is on screen (Space or a mouse click then skips it, like Esc does).
bool RemasterLogoIntro_IsPlaying();
/// The skip inputs of the logo intro (Esc, Space, left or right mouse button).
enum RemasterLogoIntroInput { RemasterLogoInput_LeftButton, RemasterLogoInput_RightButton, RemasterLogoInput_Space, RemasterLogoInput_Esc };
/// Logo intro skip filter (WindowXlat, only while RemasterLogoIntro_IsPlaying): every press / release of a skip input goes
/// here and is then dropped. Returns true only for a REAL skip: the release of a press that started while the game window
/// was in front (for at least half a second, so the click that brings the window to the front does not count). A lone
/// release (button or key pressed before the movie / in another window) or a press while the window is behind is ignored.
bool RemasterLogoIntro_HandleInput(int input, bool isPress);
/// The movie: Data\Movies\ZHR_LogoIntro.mp4 (H.264 + AAC; a loose file or inside any .big the game loads).
/// Movie entry name used with TheDisplay->playMovie (registered in code, no INI entry needed).
#define REMASTER_LOGO_INTRO_MOVIE_NAME	"ZHRLogoIntro"
#define REMASTER_LOGO_INTRO_MOVIE_FILE	"ZHR_LogoIntro.mp4"
/// The master volume in percent (0..100): Options.ini RemasterMasterVolume, overridden by -remasterMasterVolume.
int RemasterMasterVolume_Percent();
/// RemasterMasterVolume_GainFromPercent of the above (1 when the setting is missing).
float RemasterMasterVolume_Gain();
