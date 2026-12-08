// Test-harness stand-in for Common/GameAudio.h: only what the video player calls.
#pragma once
#include "Lib/BaseType.h"
#include "Common/AudioAffect.h"

class AudioManager
{
public:
	Real m_speechVolume = 1.0f;
	bool m_haveMovieHandle = true;
	int m_handleCalls = 0;
	int m_releaseCalls = 0;
	Real getVolume(AudioAffect) { return m_speechVolume; }
	void *getHandleForBink() { ++m_handleCalls; return m_haveMovieHandle ? (void *)this : nullptr; }
	void releaseHandleForBink() { ++m_releaseCalls; }
};
extern AudioManager *TheAudio;
