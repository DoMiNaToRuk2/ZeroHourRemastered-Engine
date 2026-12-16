/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 TheSuperHackers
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

//////// RemasterFFmpegVideoPlayer.h ///////////////////////////
// Stephan Vedder, April 2025
// 0 Hour Remastered (Phase 5 chunk 4): behaves like BinkVideoPlayer for every caller (frame index, frame
// count, wrap to frame 0, frame pacing, sound and its volume, pixel formats). See docs/FFMPEG_VIDEO.md.
/////////////////////////////////////////////////

#pragma once

//----------------------------------------------------------------------------
//           Includes
//----------------------------------------------------------------------------

#include "GameClient/VideoPlayer.h"

#include <chrono>

//----------------------------------------------------------------------------
//           Forward References
//----------------------------------------------------------------------------

class File;
class RemasterFFmpegFile;
class MovieAudioOutput;
struct AVFrame;
struct SwsContext;
struct SwrContext;

//----------------------------------------------------------------------------
//           Type Defines
//----------------------------------------------------------------------------

//===============================
// RemasterFFmpegVideoStream
//===============================

class RemasterFFmpegVideoStream : public VideoStream
{
	friend class RemasterFFmpegVideoPlayer;

	protected:
		RemasterFFmpegFile		*m_ffmpegFile;					///< The demuxer and decoders
		AVFrame			*m_frame = nullptr;				///< The newest decoded picture
		SwsContext		*m_swsContext = nullptr;		///< Picture conversion into the video buffer's format
		Int				m_swsWidth = 0;					///< Size and formats m_swsContext was made for
		Int				m_swsHeight = 0;
		Int				m_swsSrcFormat = -1;
		Int				m_swsDstFormat = -1;
		UnsignedByte	*m_packBuffer = nullptr;		///< 32-bit picture packed into 16-bit buffers (R5G6B5, X1R5G5B5)
		Int				m_packBufferBytes = 0;
		Int				m_frameIndex = 0;				///< Zero based index of the current frame, as Bink's FrameNum - 1
		Int				m_frameCount = 1;				///< Frames in the movie, as Bink's Frames
		Int				m_decodedIndex = -1;			///< Frame index of m_frame in the current pass, -1 = none
		Bool			m_gotFrame = false;				///< A video frame came out of the last decode step
		Bool			m_endOfFile = false;			///< The decoders have nothing more in this pass
		Bool			m_skipAudio = false;			///< Drop decoded sound (frameGoto catching up)
		Int64			m_tick = 0;						///< frameNext calls since the start: the frame due next is m_tick / fps
		Int64			m_passStartTick = 0;			///< m_tick at frame 0 of the current pass (loops restart the pass)
		std::chrono::steady_clock::time_point m_startTime;	///< When frame 0 was due

		// sound
		MovieAudioOutput *m_audio = nullptr;			///< Sound output, nullptr = silent movie
		SwrContext		*m_swrContext = nullptr;		///< Converts decoded sound to interleaved float
		Int				m_audioChannels = 0;
		Int				m_audioRate = 0;
		Int				m_audioTimeNum = 0;				///< Audio time base (seconds per tick = num / den)
		Int				m_audioTimeDen = 1;
		float			*m_audioBuffer = nullptr;
		Int				m_audioBufferFrames = 0;

		// 0 Hour Remastered: our own movies (ZHR_*, e.g. the logo intro) write one release-log line when they close
		AsciiString		m_remasterLogName;				///< file name for that line; empty for every game movie
		Int64			m_remasterAudioFramesQueued = 0;	///< sound frames handed to the sound output
		Int				m_remasterFramesShown = 0;		///< pictures put into the video buffer

		RemasterFFmpegVideoStream(RemasterFFmpegFile* file, Bool withSound, Real gain);	///< only RemasterFFmpegVideoPlayer can create these
		virtual ~RemasterFFmpegVideoStream() override;

		static void onFrame(AVFrame *frame, Int streamIndex, Int streamType, void *userData);
		void onAudioFrame(AVFrame *frame);
		Bool decodeNextVideoFrame();
		void decodeUpTo(Int index);
		double secondsSinceStart() const;
		void setGain(Real gain);

	public:

		virtual void update() override;											///< Update the stream (sound buffers)

		virtual Bool	isFrameReady() override;								///< Is the frame ready to be displayed
		virtual void	frameDecompress() override;						///< Decode the current frame
		virtual void	frameRender( VideoBuffer *buffer ) override; ///< Render current frame in to buffer
		virtual void	frameNext() override;									///< Advance to next frame (wraps to 0 after the last, as Bink)
		virtual Int		frameIndex() override;									///< Returns zero based index of current frame
		virtual Int		frameCount() override;									///< Returns the total number of frames in the stream
		virtual void	frameGoto( Int index ) override;							///< Go to the frame index, counted from 1 as BinkGoto does
		virtual Int		height() override;											///< Return the height of the video
		virtual Int		width() override;											///< Return the width of the video
};

//===============================
// RemasterFFmpegVideoPlayer
//===============================
/**
  *	FFmpeg video playback code.
	*/
//===============================

class RemasterFFmpegVideoPlayer : public VideoPlayer
{

	protected:

		Bool m_soundAllowed = false;	///< The audio manager gave the movie sound handle (as Bink's sound track was enabled)

		VideoStreamInterface* createStream( File* file );

	public:

		// subsytem requirements
		virtual void	init() override;														///< Initialize video playback code
		virtual void	reset() override;													///< Reset video playback
		virtual void	update() override;													///< Services all audio tasks. Should be called frequently

		virtual void	deinit() override;													///< Close down player


		RemasterFFmpegVideoPlayer();
		virtual ~RemasterFFmpegVideoPlayer() override;

		// service
		virtual void	loseFocus() override;											///< Should be called when application loses focus
		virtual void	regainFocus() override;										///< Should be called when application regains focus

		virtual VideoStreamInterface*	open( AsciiString movieTitle ) override;	///< Open video file for playback
		virtual VideoStreamInterface*	load( AsciiString movieTitle ) override;	///< Load video file in to memory for playback

		virtual void notifyVideoPlayerOfNewProvider( Bool nowHasValid ) override;
		virtual void setVolume( Real volume ) override;
		virtual void initializeBinkWithMiles();

		/// Same formula as BinkVideoPlayer::calculateMovieAudioVolume (32768 = normal volume, never 0).
		static Int	calculateMovieAudioVolume( Real volume );

		/// True if the FFmpeg libraries in use are LGPL builds (no GPL or nonfree parts). Logged once.
		static Bool librariesAreLGPL();
		/// 0 Hour Remastered: which video player the game client creates. 32-bit: Bink unless Options.ini says
		/// RemasterVideo = FFmpeg. 64-bit: FFmpeg (no 64-bit Bink exists). Never FFmpeg if it is not an LGPL build.
		static VideoPlayerInterface *createSelectedPlayer();
};


//----------------------------------------------------------------------------
//           Inlining
//----------------------------------------------------------------------------
