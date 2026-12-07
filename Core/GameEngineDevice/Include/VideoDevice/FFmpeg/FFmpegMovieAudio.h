/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 0 Hour Remastered contributors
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

//////// FFmpegMovieAudio.h ///////////////////////////
// 0 Hour Remastered (Phase 5 chunk 4): the sound output of FFmpeg movies.
//
// Bink played movie sound on its own DirectSound buffers, next to (not through) the Miles mixer, using the
// DirectSound object that MilesAudioManager::getHandleForBink hands out. FFmpeg movies do the same through
// XAudio2 (part of Windows 10/11, x86 and x64, loaded at run time from System32): one source voice per movie
// stream, so several movies with sound can play at once as with Bink.
//
// An audio manager that wants movie sound in its own mixer (the OpenAL Soft manager of Phase 5 chunk 3) can
// install a factory with FFmpegMovieAudio_SetFactory(); the video player then uses that instead of XAudio2.
/////////////////////////////////////////////////

#pragma once

#include <Lib/BaseType.h>

/// Sound output of one movie stream. Samples are 32-bit float, interleaved, 1 or 2 channels.
class MovieAudioOutput
{
public:
	virtual ~MovieAudioOutput() {}

	/// Prepares the output for this format. Returns false if it cannot play it (the movie then plays silently).
	virtual Bool open(Int sampleRate, Int channels) = 0;
	/// Appends samples (frames = samples per channel). Playback starts with the first queued samples.
	virtual void queue(const float *samples, Int frames) = 0;
	/// Sample frames queued but not yet played. 0 means the output ran dry.
	virtual Int64 framesPending() = 0;
	/// Drops everything queued (frameGoto).
	virtual void flush() = 0;
	/// Linear gain, 1 = Bink's "normal" volume (32768).
	virtual void setGain(Real gain) = 0;
	/// Frees buffers the output has finished with. Called at least once per game frame while the movie plays.
	virtual void service() = 0;
};

typedef MovieAudioOutput *(*MovieAudioOutputFactory)();

/// Installed by an audio manager that mixes movie sound itself; nullptr restores the XAudio2 output.
void FFmpegMovieAudio_SetFactory(MovieAudioOutputFactory factory);
/// A new output from the installed factory, else an XAudio2 output; nullptr if neither is available.
MovieAudioOutput *FFmpegMovieAudio_Create();
/// Releases the shared XAudio2 engine. Call after every output was deleted.
void FFmpegMovieAudio_Shutdown();
