// Test-harness stand-in for GameClient/VideoPlayer.h: the same class shapes the FFmpeg player uses.
#pragma once
#include "Lib/BaseType.h"
#include <vector>

struct Video
{
	AsciiString m_filename;
	AsciiString m_internalName;
};

class VideoBuffer
{
public:
	enum Type { TYPE_UNKNOWN, TYPE_R8G8B8, TYPE_X8R8G8B8, TYPE_R5G6B5, TYPE_X1R5G5B5, NUM_TYPES };
	VideoBuffer(Type format) : m_format(format) {}
	virtual ~VideoBuffer() {}
	virtual void *lock() = 0;
	virtual void unlock() = 0;
	UnsignedInt xPos() { return m_xPos; }
	UnsignedInt yPos() { return m_yPos; }
	UnsignedInt width() { return m_width; }
	UnsignedInt height() { return m_height; }
	UnsignedInt textureWidth() { return m_textureWidth; }
	UnsignedInt textureHeight() { return m_textureHeight; }
	UnsignedInt pitch() { return m_pitch; }
	Type format() { return m_format; }
	UnsignedInt m_xPos = 0, m_yPos = 0, m_width = 0, m_height = 0, m_textureWidth = 0, m_textureHeight = 0, m_pitch = 0;
	Type m_format;
};

class VideoPlayer;

class VideoStreamInterface
{
protected:
	virtual ~VideoStreamInterface() {}
public:
	virtual VideoStreamInterface *next() = 0;
	virtual void update() = 0;
	virtual void close() = 0;
	virtual Bool isFrameReady() = 0;
	virtual void frameDecompress() = 0;
	virtual void frameRender(VideoBuffer *buffer) = 0;
	virtual void frameNext() = 0;
	virtual Int frameIndex() = 0;
	virtual Int frameCount() = 0;
	virtual void frameGoto(Int index) = 0;
	virtual Int height() = 0;
	virtual Int width() = 0;
};

class VideoStream : public VideoStreamInterface
{
	friend class VideoPlayer;
protected:
	VideoPlayer *m_player = nullptr;
	VideoStream *m_next = nullptr;
	VideoStream() {}
	virtual ~VideoStream() override;
public:
	virtual VideoStreamInterface *next() override { return m_next; }
	virtual void update() override {}
	virtual void close() override { delete this; }
	virtual Bool isFrameReady() override { return true; }
	virtual void frameDecompress() override {}
	virtual void frameRender(VideoBuffer *) override {}
	virtual void frameNext() override {}
	virtual Int frameIndex() override { return 0; }
	virtual Int frameCount() override { return 0; }
	virtual void frameGoto(Int) override {}
	virtual Int height() override { return 0; }
	virtual Int width() override { return 0; }
};

class VideoPlayerInterface
{
public:
	virtual ~VideoPlayerInterface() {}
	virtual void init() = 0;
	virtual void reset() = 0;
	virtual void update() = 0;
	virtual void deinit() = 0;
	virtual void loseFocus() = 0;
	virtual void regainFocus() = 0;
	virtual VideoStreamInterface *open(AsciiString movieTitle) = 0;
	virtual VideoStreamInterface *load(AsciiString movieTitle) = 0;
	virtual VideoStreamInterface *firstStream() = 0;
	virtual void notifyVideoPlayerOfNewProvider(Bool nowHasValid) = 0;
	virtual void setVolume(Real volume) = 0;
};

class VideoPlayer : public VideoPlayerInterface
{
protected:
	VideoStream *m_firstStream = nullptr;
	std::vector<Video> m_videos;
public:
	virtual void init() override {}
	virtual void reset() override { closeAllStreams(); }
	virtual void update() override { for (VideoStreamInterface *s = firstStream(); s; s = s->next()) s->update(); }
	virtual void deinit() override {}
	virtual void loseFocus() override {}
	virtual void regainFocus() override {}
	virtual VideoStreamInterface *open(AsciiString) override { return nullptr; }
	virtual VideoStreamInterface *load(AsciiString) override { return nullptr; }
	virtual VideoStreamInterface *firstStream() override { return m_firstStream; }
	virtual void notifyVideoPlayerOfNewProvider(Bool) override {}
	virtual ~VideoPlayer() override {}
	void closeAllStreams() { while (m_firstStream) m_firstStream->close(); }
	const Video *getVideo(AsciiString title)
	{
		// The harness plays any title: the file name is the title.
		Video v; v.m_filename = title; v.m_internalName = title; m_videos.push_back(v);
		return &m_videos.back();
	}
	void remove(VideoStream *stream)
	{
		VideoStream **p = &m_firstStream;
		while (*p) { if (*p == stream) { *p = stream->m_next; return; } p = &(*p)->m_next; }
	}
};

inline VideoStream::~VideoStream() { if (m_player) { m_player->remove(this); m_player = nullptr; } }

class NullVideoPlayer : public VideoPlayer
{
public:
	virtual void setVolume(Real) override {}
};
