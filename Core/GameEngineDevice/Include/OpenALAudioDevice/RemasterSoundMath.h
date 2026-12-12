// Zero Hour Remastered (sound track): small sums for the sound options, plain C++ (no engine types) so an offline
// self-test can compile them. SOUND OUTPUT ONLY: nothing here is read by game logic.
//
// Options.ini (missing = the classic behaviour):
//   RemasterAudioDevice     = <device name> or empty / "Default" : which speakers / headset the game plays on
//   RemasterAudioLimiter    = On | Off (default Off)               : soft limiter on the final mix (no clipping)
//   RemasterZoomedOutAudio  = On | Off (default Off)               : battles stay audible when zoomed far out
// Switches for tests: -remasterAudioDevice <name>, -remasterAudioLimiter on|off, -remasterZoomedOutAudio on|off.
#pragma once

#include <string.h>
#include <ctype.h>

namespace ZhrSound
{
	/// Lower-case copy of [s, s+n) without spaces at both ends into out (size outSize). Returns the length.
	inline size_t trimLower(const char* s, size_t n, char* out, size_t outSize)
	{
		while (n > 0 && isspace((unsigned char)*s)) { ++s; --n; }
		while (n > 0 && isspace((unsigned char)s[n - 1])) --n;
		size_t i = 0;
		for (; i < n && i + 1 < outSize; ++i)
			out[i] = (char)tolower((unsigned char)s[i]);
		out[i] = 0;
		return i;
	}

	/// True when the wanted text means "the Windows default device": empty, "default" or "system default".
	inline bool isDefaultName(const char* wanted)
	{
		if (wanted == nullptr)
			return true;
		char w[64];
		const size_t n = trimLower(wanted, strlen(wanted), w, sizeof(w));
		return n == 0 || strcmp(w, "default") == 0 || strcmp(w, "system default") == 0 || strcmp(w, "windows default") == 0;
	}

	/// OpenAL Soft names its devices "OpenAL Soft on <Windows name>"; the launcher may save either form.
	inline const char* stripOpenALPrefix(const char* name)
	{
		static const char kPrefix[] = "openal soft on ";
		const size_t n = sizeof(kPrefix) - 1;
		for (size_t i = 0; i < n; ++i)
			if (name[i] == 0 || tolower((unsigned char)name[i]) != kPrefix[i])
				return name;
		return name + n;
	}

	/// Which of the count device names is the wanted one? -1 = none (or the wanted name means default).
	/// 1st: same text (case and outer spaces ignored, "OpenAL Soft on " ignored on both); 2nd: the only name that
	/// contains the wanted text. Two or more partial matches = -1 (never guess between two devices).
	inline int matchDevice(const char* const* names, int count, const char* wanted)
	{
		if (isDefaultName(wanted) || names == nullptr)
			return -1;
		char w[512];
		const char* ws = stripOpenALPrefix(wanted);
		while (isspace((unsigned char)*ws)) ++ws;
		const size_t wn = trimLower(ws, strlen(ws), w, sizeof(w));
		if (wn == 0)
			return -1;
		for (int i = 0; i < count; ++i)
		{
			if (names[i] == nullptr)
				continue;
			char c[512];
			const char* cs = stripOpenALPrefix(names[i]);
			trimLower(cs, strlen(cs), c, sizeof(c));
			if (strcmp(c, w) == 0)
				return i;
		}
		int found = -1;
		for (int i = 0; i < count; ++i)
		{
			if (names[i] == nullptr)
				continue;
			char c[512];
			trimLower(names[i], strlen(names[i]), c, sizeof(c));
			if (strstr(c, w) != nullptr)
			{
				if (found >= 0)
					return -1;
				found = i;
			}
		}
		return found;
	}

	/// Splits OpenAL's list format (names separated by one 0, ended by two 0s) into at most maxNames pointers.
	inline int splitDeviceList(const char* list, const char** names, int maxNames)
	{
		int n = 0;
		if (list == nullptr)
			return 0;
		while (*list != 0 && n < maxNames)
		{
			names[n++] = list;
			list += strlen(list) + 1;
		}
		return n;
	}

	// ---- Zoomed-out audio -------------------------------------------------------------------------------------
	// The game puts its "microphone" a fixed height over the ground it looks at and turns all 3-D sound down as the
	// camera moves away from it (AudioSettings ZoomSoundVolumePercentageAmount between ZoomMinDistance and
	// ZoomMaxDistance), and each sound fades out over its own range from the microphone. Zoomed far out the screen
	// shows much more ground than the sound ranges cover, so fights at the screen edges are silent and the rest is
	// quiet. With RemasterZoomedOutAudio on, the SOUND OUTPUT (never the game) hears positions pulled towards the
	// microphone by zoomFactor and gets at most half of the zoom penalty.

	/// How much bigger the view is than the game's classic farthest zoom: camera height over the reference height,
	/// 1 at or below the reference, at most maxFactor.
	inline float zoomFactor(float cameraHeightOverGround, float referenceHeight, float maxFactor)
	{
		if (!(referenceHeight > 1.0f) || !(cameraHeightOverGround > referenceHeight))
			return 1.0f;
		const float f = cameraHeightOverGround / referenceHeight;
		return f > maxFactor ? maxFactor : f;
	}

	/// The game's 3-D volume adjustment (1 = no penalty) with the penalty halved.
	inline float softenZoomVolume(float gameZoomVolume)
	{
		if (!(gameZoomVolume < 1.0f))
			return 1.0f;
		if (gameZoomVolume < 0.0f)
			gameZoomVolume = 0.0f;
		return 1.0f - 0.5f * (1.0f - gameZoomVolume);
	}

	// ---- More voices -------------------------------------------------------------------------------------------
	/// The 3-D voice pool with RemasterAudioLimiter on: double the game's count, at least 48, at most 96 (the shim
	/// opens 128 mono sources; the 2-D pool and the briefing voice need the rest).
	inline int moreVoices3D(int classicCount)
	{
		int n = classicCount * 2;
		if (n < 48)
			n = 48;
		if (n > 96)
			n = 96;
		return n < classicCount ? classicCount : n;
	}
}
