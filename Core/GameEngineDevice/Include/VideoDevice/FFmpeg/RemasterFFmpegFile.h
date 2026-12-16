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

//////// RemasterFFmpegFile.h ///////////////////////////
// Stephan Vedder, April 2025
// 0 Hour Remastered (Phase 5 chunk 4): the whole movie is held in memory (as BINKPRELOADALL did), the frame
// count comes from the Bink header (Bink's own HBINK::Frames), audio frames are delivered, rewinding works.
/////////////////////////////////////////////////

#pragma once

#include <Lib/BaseType.h>

#include <vector>

struct AVFormatContext;
struct AVIOContext;
struct AVCodec;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
class File;

/// Called for every decoded frame: frame, stream index, AVMediaType of the stream, user data.
typedef void (*RemasterFFmpegFrameCallback)(AVFrame *frame, Int streamIndex, Int streamType, void *userData);

class RemasterFFmpegFile
{
public:
	RemasterFFmpegFile();
	~RemasterFFmpegFile();

	/// Reads the whole file into memory and closes it (the File is always closed, also on failure).
	Bool open(File *file);
	void close();
	void setFrameCallback(RemasterFFmpegFrameCallback callback, void *userData) { m_frameCallback = callback; m_userData = userData; }

	/// Reads one packet and decodes it; decoded frames go to the callback. Returns false at the end of the
	/// file (after the decoders were drained) or on a read error. Packets of streams that are not decoded
	/// (a second audio track, data streams) are skipped.
	Bool decodePacket();
	/// Back to the first frame: seeks the demuxer (or reopens it from memory) and flushes the decoders.
	Bool rewind();

	Bool hasAudio() const { return m_audioStream >= 0; }

	// Audio specific (the first audio track only, like Bink's default sound track 0)
	Int getNumChannels() const;
	Int getSampleRate() const;
	/// Time base of the audio stream, as num/den seconds per tick.
	void getAudioTimeBase(Int &num, Int &den) const;

	// Video specific
	/// Size of the video as the header gives it (kept from open, also if a later rewind fails).
	Int getWidth() const { return m_width; }
	Int getHeight() const { return m_height; }
	/// The number of frames exactly as Bink reports it (HBINK::Frames, the header's frame count). For other
	/// containers: the stream's frame count, else its duration in frames. Never below 1.
	Int getNumFrames() const { return m_numFrames; }
	/// Frame rate as an exact fraction (frames per second = num / den).
	Int getFrameRateNum() const { return m_fpsNum; }
	Int getFrameRateDen() const { return m_fpsDen; }

private:
	struct FFmpegStream
	{
		AVCodecContext *codec_ctx = nullptr;
		Int stream_type = -1;
		AVFrame *frame = nullptr;
	};

	Bool openDemuxer();
	void closeDemuxer();
	Bool drainDecoder(FFmpegStream &stream, Int streamIndex);
	void readBinkHeader();
	static int readPacket(void *opaque, UnsignedByte *buf, int bufSize);
	static Int64 seekPacket(void *opaque, Int64 offset, int whence);

	RemasterFFmpegFrameCallback			m_frameCallback = nullptr;	///< Callback for decoded frames
	void						*m_userData = nullptr;		///< User data for the callback
	AVFormatContext				*m_fmtCtx = nullptr;		///< Format context for AVFormat
	AVIOContext					*m_avioCtx = nullptr;		///< IO context reading from m_data
	AVPacket					*m_packet = nullptr;		///< Current packet
	std::vector<FFmpegStream>	m_streams;					///< One entry per container stream (unused ones stay empty)
	std::vector<UnsignedByte>	m_data;						///< The whole file
	Int64						m_readPos = 0;				///< Read position in m_data
	Int							m_videoStream = -1;			///< Index of the decoded video stream
	Int							m_audioStream = -1;			///< Index of the decoded audio stream, -1 = none
	Bool						m_draining = false;			///< End of file reached, decoders are being drained
	Int							m_numFrames = 1;
	Int							m_fpsNum = 30;
	Int							m_fpsDen = 1;
	Int							m_width = 0;
	Int							m_height = 0;
};
