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

//////// RemasterFFmpegFile.cpp ///////////////////////////
// Stephan Vedder, April 2025
// 0 Hour Remastered (Phase 5 chunk 4): reworked for exact Bink behaviour, see RemasterFFmpegFile.h and
// docs/FFMPEG_VIDEO.md.
/////////////////////////////////////////////////

#include "VideoDevice/FFmpeg/RemasterFFmpegFile.h"
#include "Common/File.h"

#include <string.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace
{
	void logAvError(const char *what, int result)
	{
		char errorBuffer[256];
		av_strerror(result, errorBuffer, sizeof(errorBuffer));
		DEBUG_LOG(("RemasterFFmpegFile: '%s' failed: %s", what, errorBuffer));
	}

	UnsignedInt readLE32(const UnsignedByte *p)
	{
		return (UnsignedInt)p[0] | ((UnsignedInt)p[1] << 8) | ((UnsignedInt)p[2] << 16) | ((UnsignedInt)p[3] << 24);
	}
}

RemasterFFmpegFile::RemasterFFmpegFile() {}

RemasterFFmpegFile::~RemasterFFmpegFile()
{
	close();
}

Bool RemasterFFmpegFile::open(File *file)
{
	DEBUG_ASSERTCRASH(m_fmtCtx == nullptr, ("already open"));
	if (file == nullptr)
		return false;

	// Like BinkOpen(..., BINKPRELOADALL): the whole movie is read now, so playback never waits for the disk
	// and rewinding (looping videos) is a memory seek.
	const Int size = file->size();
	if (size > 0) {
		m_data.resize((size_t)size);
		const Int bytesRead = file->read(m_data.data(), size);
		if (bytesRead != size)
			m_data.clear();
	}
	file->close();

	if (m_data.empty()) {
		DEBUG_LOG(("RemasterFFmpegFile: could not read the movie file"));
		return false;
	}

	readBinkHeader();

	if (!openDemuxer()) {
		close();
		return false;
	}

	m_packet = av_packet_alloc();
	if (m_packet == nullptr) {
		close();
		return false;
	}

	return true;
}

/**
 * Frame count and frame rate exactly as Bink reports them: the header's frame count is HBINK::Frames.
 * Bink 1 ("BIK") and Bink 2 ("KB2") share the layout of these fields.
 */
void RemasterFFmpegFile::readBinkHeader()
{
	m_numFrames = 0;
	m_fpsNum = 0;
	m_fpsDen = 0;

	if (m_data.size() < 44)
		return;

	const UnsignedByte *h = m_data.data();
	const Bool isBink = (h[0] == 'B' && h[1] == 'I' && h[2] == 'K') || (h[0] == 'K' && h[1] == 'B' && h[2] == '2');
	if (!isBink)
		return;

	const UnsignedInt frames = readLE32(h + 8);
	const UnsignedInt fpsNum = readLE32(h + 28);
	const UnsignedInt fpsDen = readLE32(h + 32);
	if (frames > 0 && frames < 0x7fffffff)
		m_numFrames = (Int)frames;
	if (fpsNum > 0 && fpsDen > 0 && fpsNum < 0x7fffffff && fpsDen < 0x7fffffff) {
		m_fpsNum = (Int)fpsNum;
		m_fpsDen = (Int)fpsDen;
	}
}

Bool RemasterFFmpegFile::openDemuxer()
{
	m_readPos = 0;
	m_draining = false;

	m_fmtCtx = avformat_alloc_context();
	if (m_fmtCtx == nullptr) {
		DEBUG_LOG(("RemasterFFmpegFile: failed to alloc AVFormatContext"));
		return false;
	}

	constexpr int avioBufferSize = 0x10000;
	UnsignedByte *buffer = static_cast<UnsignedByte *>(av_malloc(avioBufferSize));
	if (buffer == nullptr) {
		DEBUG_LOG(("RemasterFFmpegFile: failed to alloc the AVIO buffer"));
		return false;
	}

	m_avioCtx = avio_alloc_context(buffer, avioBufferSize, 0, this, &readPacket, nullptr, &seekPacket);
	if (m_avioCtx == nullptr) {
		av_free(buffer);
		DEBUG_LOG(("RemasterFFmpegFile: failed to alloc AVIOContext"));
		return false;
	}

	m_fmtCtx->pb = m_avioCtx;
	m_fmtCtx->flags |= AVFMT_FLAG_CUSTOM_IO;

	int result = avformat_open_input(&m_fmtCtx, nullptr, nullptr, nullptr);
	if (result < 0) {
		// avformat_open_input frees the context on failure
		logAvError("avformat_open_input", result);
		return false;
	}

	result = avformat_find_stream_info(m_fmtCtx, nullptr);
	if (result < 0) {
		logAvError("avformat_find_stream_info", result);
		return false;
	}

	m_videoStream = -1;
	m_audioStream = -1;
	m_streams.clear();
	m_streams.resize(m_fmtCtx->nb_streams);

	for (unsigned int streamIndex = 0; streamIndex < m_fmtCtx->nb_streams; ++streamIndex) {
		AVStream *avStream = m_fmtCtx->streams[streamIndex];
		const int type = avStream->codecpar->codec_type;

		// Decode the first video stream and the first audio stream only. Bink plays sound track 0 by default.
		if (type == AVMEDIA_TYPE_VIDEO && m_videoStream >= 0)
			continue;
		if (type == AVMEDIA_TYPE_AUDIO && m_audioStream >= 0)
			continue;
		if (type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO)
			continue;

		const AVCodec *codec = avcodec_find_decoder(avStream->codecpar->codec_id);
		if (codec == nullptr) {
			DEBUG_LOG(("RemasterFFmpegFile: codec not supported: '%s'", avcodec_get_name(avStream->codecpar->codec_id)));
			continue;
		}

		AVCodecContext *codecCtx = avcodec_alloc_context3(codec);
		if (codecCtx == nullptr)
			continue;

		result = avcodec_parameters_to_context(codecCtx, avStream->codecpar);
		if (result >= 0) {
			// One decoding thread: these movies are small and the game's own threads must stay undisturbed.
			codecCtx->thread_count = 1;
			result = avcodec_open2(codecCtx, codec, nullptr);
		}
		if (result < 0) {
			logAvError("avcodec_open2", result);
			avcodec_free_context(&codecCtx);
			continue;
		}

		FFmpegStream &stream = m_streams[streamIndex];
		stream.codec_ctx = codecCtx;
		stream.stream_type = type;
		stream.frame = av_frame_alloc();
		if (type == AVMEDIA_TYPE_VIDEO)
			m_videoStream = (Int)streamIndex;
		else
			m_audioStream = (Int)streamIndex;
	}

	if (m_videoStream < 0) {
		DEBUG_LOG(("RemasterFFmpegFile: no decodable video stream"));
		return false;
	}

	// Not a Bink file (a mod's movie in another container): take the count and rate from the container.
	AVStream *videoStream = m_fmtCtx->streams[m_videoStream];
	if (m_fpsNum <= 0 || m_fpsDen <= 0) {
		AVRational rate = videoStream->avg_frame_rate;
		if (rate.num <= 0 || rate.den <= 0)
			rate = videoStream->r_frame_rate;
		if (rate.num <= 0 || rate.den <= 0)
			rate = av_make_q(30, 1);
		m_fpsNum = rate.num;
		m_fpsDen = rate.den;
	}
	if (m_numFrames <= 0) {
		Int64 frames = videoStream->nb_frames;
		if (frames <= 0 && videoStream->duration > 0)
			frames = av_rescale_q(videoStream->duration, videoStream->time_base, av_make_q(m_fpsDen, m_fpsNum));
		if (frames <= 0 && m_fmtCtx->duration > 0)
			frames = av_rescale_q(m_fmtCtx->duration, av_make_q(1, AV_TIME_BASE), av_make_q(m_fpsDen, m_fpsNum));
		m_numFrames = (frames > 0 && frames < 0x7fffffff) ? (Int)frames : 1;
	}

	m_width = m_streams[m_videoStream].codec_ctx->width;
	m_height = m_streams[m_videoStream].codec_ctx->height;
	return true;
}

void RemasterFFmpegFile::closeDemuxer()
{
	for (FFmpegStream &stream : m_streams) {
		if (stream.codec_ctx != nullptr)
			avcodec_free_context(&stream.codec_ctx);
		if (stream.frame != nullptr)
			av_frame_free(&stream.frame);
	}
	m_streams.clear();

	if (m_fmtCtx != nullptr)
		avformat_close_input(&m_fmtCtx);

	if (m_avioCtx != nullptr) {
		av_freep(&m_avioCtx->buffer);
		avio_context_free(&m_avioCtx);
	}

	m_videoStream = -1;
	m_audioStream = -1;
	m_draining = false;
}

/**
 * Read from the in-memory file
 */
int RemasterFFmpegFile::readPacket(void *opaque, UnsignedByte *buf, int bufSize)
{
	RemasterFFmpegFile *self = static_cast<RemasterFFmpegFile *>(opaque);
	const Int64 total = (Int64)self->m_data.size();
	const Int64 left = total - self->m_readPos;
	if (left <= 0 || bufSize <= 0)
		return AVERROR_EOF;

	const int count = (int)(left < (Int64)bufSize ? left : (Int64)bufSize);
	memcpy(buf, self->m_data.data() + self->m_readPos, (size_t)count);
	self->m_readPos += count;
	return count;
}

Int64 RemasterFFmpegFile::seekPacket(void *opaque, Int64 offset, int whence)
{
	RemasterFFmpegFile *self = static_cast<RemasterFFmpegFile *>(opaque);
	const Int64 total = (Int64)self->m_data.size();

	switch (whence & ~AVSEEK_FORCE) {
		case AVSEEK_SIZE: return total;
		case SEEK_SET: break;
		case SEEK_CUR: offset += self->m_readPos; break;
		case SEEK_END: offset += total; break;
		default: return -1;
	}

	if (offset < 0 || offset > total)
		return -1;

	self->m_readPos = offset;
	return offset;
}

/**
 * close all the open FFmpeg handles and free the file data.
 */
void RemasterFFmpegFile::close()
{
	closeDemuxer();

	if (m_packet != nullptr)
		av_packet_free(&m_packet);

	m_data.clear();
	m_data.shrink_to_fit();
	m_readPos = 0;
}

Bool RemasterFFmpegFile::rewind()
{
	if (m_fmtCtx == nullptr && m_data.empty())
		return false;

	if (m_fmtCtx != nullptr && !m_draining) {
		// The Bink demuxer can seek to its first frame; other demuxers to timestamp 0.
		const int result = av_seek_frame(m_fmtCtx, m_videoStream, 0, AVSEEK_FLAG_BACKWARD);
		if (result >= 0) {
			for (FFmpegStream &stream : m_streams) {
				if (stream.codec_ctx != nullptr)
					avcodec_flush_buffers(stream.codec_ctx);
			}
			return true;
		}
		logAvError("av_seek_frame", result);
	}

	// Drained decoders cannot be flushed back into use reliably, and a failed seek leaves the demuxer in an
	// unknown state: open the demuxer and the decoders again from memory.
	closeDemuxer();
	if (!openDemuxer()) {
		closeDemuxer();
		return false;
	}
	return true;
}

Bool RemasterFFmpegFile::drainDecoder(FFmpegStream &stream, Int streamIndex)
{
	for (;;) {
		const int result = avcodec_receive_frame(stream.codec_ctx, stream.frame);
		if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
			return true;
		if (result < 0) {
			logAvError("avcodec_receive_frame", result);
			return false;
		}

		if (m_frameCallback != nullptr)
			m_frameCallback(stream.frame, streamIndex, stream.stream_type, m_userData);
		av_frame_unref(stream.frame);
	}
}

Bool RemasterFFmpegFile::decodePacket()
{
	if (m_fmtCtx == nullptr || m_packet == nullptr)
		return false;

	if (m_draining)
		return false;

	const int readResult = av_read_frame(m_fmtCtx, m_packet);
	if (readResult < 0) {
		if (readResult != AVERROR_EOF)
			logAvError("av_read_frame", readResult);

		// End of the file: drain what the decoders still hold (the Bink decoders hold nothing, others may).
		m_draining = true;
		for (size_t i = 0; i < m_streams.size(); ++i) {
			FFmpegStream &stream = m_streams[i];
			if (stream.codec_ctx == nullptr)
				continue;
			if (avcodec_send_packet(stream.codec_ctx, nullptr) >= 0)
				drainDecoder(stream, (Int)i);
		}
		return false;
	}

	const Int streamIndex = m_packet->stream_index;
	if (streamIndex < 0 || (size_t)streamIndex >= m_streams.size() || m_streams[streamIndex].codec_ctx == nullptr) {
		av_packet_unref(m_packet);
		return true;
	}

	FFmpegStream &stream = m_streams[streamIndex];
	int result = avcodec_send_packet(stream.codec_ctx, m_packet);
	if (result == AVERROR(EAGAIN)) {
		// The decoder is full: take its frames, then send again.
		drainDecoder(stream, streamIndex);
		result = avcodec_send_packet(stream.codec_ctx, m_packet);
	}
	av_packet_unref(m_packet);

	if (result < 0) {
		// A damaged packet: skip it like Bink skips a bad frame, keep going.
		logAvError("avcodec_send_packet", result);
		return true;
	}

	drainDecoder(stream, streamIndex);
	return true;
}

Int RemasterFFmpegFile::getNumChannels() const
{
	if (m_audioStream < 0)
		return 0;
	return m_streams[m_audioStream].codec_ctx->ch_layout.nb_channels;
}

Int RemasterFFmpegFile::getSampleRate() const
{
	if (m_audioStream < 0)
		return 0;
	return m_streams[m_audioStream].codec_ctx->sample_rate;
}

void RemasterFFmpegFile::getAudioTimeBase(Int &num, Int &den) const
{
	num = 0;
	den = 1;
	if (m_audioStream < 0 || m_fmtCtx == nullptr)
		return;
	num = m_fmtCtx->streams[m_audioStream]->time_base.num;
	den = m_fmtCtx->streams[m_audioStream]->time_base.den;
}

