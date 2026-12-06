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

//////// FFmpegMovieAudio.cpp ///////////////////////////
// 0 Hour Remastered (Phase 5 chunk 4): XAudio2 output for FFmpeg movie sound, see FFmpegMovieAudio.h.
/////////////////////////////////////////////////

#include "VideoDevice/FFmpeg/FFmpegMovieAudio.h"

#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>

#include <deque>
#include <vector>

namespace
{
	MovieAudioOutputFactory s_factory = nullptr;

	// The shared engine: XAudio2 is loaded from System32 at run time, so a missing or broken XAudio2 only
	// means silent movies, never a failed start.
	typedef HRESULT(__stdcall *XAudio2CreateFunc)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR);

	HMODULE s_xaudioDll = nullptr;
	IXAudio2 *s_engine = nullptr;
	IXAudio2MasteringVoice *s_master = nullptr;
	Bool s_engineFailed = false;

	Bool acquireEngine()
	{
		if (s_engine != nullptr)
			return true;
		if (s_engineFailed)
			return false;

		s_xaudioDll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (s_xaudioDll == nullptr)
			s_xaudioDll = LoadLibraryExW(L"xaudio2_8.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

		XAudio2CreateFunc create = nullptr;
		if (s_xaudioDll != nullptr)
			create = (XAudio2CreateFunc)(void *)GetProcAddress(s_xaudioDll, "XAudio2Create");

		// XAudio2 needs COM on the calling thread to find the output device. If this thread has no COM yet, it
		// gets a single-threaded apartment, the kind the game's own COM users (OleInitialize for the browser,
		// CoInitialize in dx8webbrowser) set up as well; an existing apartment is never changed.
		HRESULT hr = E_FAIL;
		if (create != nullptr) {
			hr = create(&s_engine, 0, XAUDIO2_DEFAULT_PROCESSOR);
			if (hr == CO_E_NOTINITIALIZED) {
				CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
				hr = create(&s_engine, 0, XAUDIO2_DEFAULT_PROCESSOR);
			}
		}
		if (SUCCEEDED(hr) && s_engine != nullptr) {
			hr = s_engine->CreateMasteringVoice(&s_master);
			if (hr == CO_E_NOTINITIALIZED) {
				CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
				hr = s_engine->CreateMasteringVoice(&s_master);
			}
		}

		if (FAILED(hr) || s_master == nullptr) {
			DEBUG_LOG(("FFmpegMovieAudio: XAudio2 is not available (0x%08x), movies play without sound", (unsigned)hr));
			FFmpegMovieAudio_Shutdown();
			s_engineFailed = true;
			return false;
		}
		return true;
	}

	class XAudio2MovieOutput : public MovieAudioOutput
	{
	public:
		virtual ~XAudio2MovieOutput() override
		{
			if (m_voice != nullptr) {
				// DestroyVoice waits until the voice no longer reads the buffers, so they can be freed after it.
				m_voice->DestroyVoice();
				m_voice = nullptr;
			}
			m_chunks.clear();
		}

		virtual Bool open(Int sampleRate, Int channels) override
		{
			if (m_voice != nullptr || sampleRate <= 0 || channels < 1 || channels > 2)
				return false;
			if (!acquireEngine())
				return false;

			WAVEFORMATEX format = {};
			format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
			format.nChannels = (WORD)channels;
			format.nSamplesPerSec = (DWORD)sampleRate;
			format.wBitsPerSample = 32;
			format.nBlockAlign = (WORD)(channels * sizeof(float));
			format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;

			HRESULT hr = s_engine->CreateSourceVoice(&m_voice, &format, 0, XAUDIO2_DEFAULT_FREQ_RATIO, nullptr, nullptr, nullptr);
			if (FAILED(hr) || m_voice == nullptr) {
				DEBUG_LOG(("FFmpegMovieAudio: CreateSourceVoice failed (0x%08x)", (unsigned)hr));
				m_voice = nullptr;
				return false;
			}
			m_voice->SetVolume(m_gain);
			m_channels = channels;
			m_voice->Start(0);
			return true;
		}

		virtual void queue(const float *samples, Int frames) override
		{
			if (m_voice == nullptr || samples == nullptr || frames <= 0)
				return;

			service();
			if (m_chunks.size() >= XAUDIO2_MAX_QUEUED_BUFFERS - 1) {
				// Never happens with Bink movies (about 20 chunks a second, played as they come); if a caller
				// queues far ahead, the oldest unplayed sound is kept and the newest dropped.
				return;
			}

			m_chunks.emplace_back(samples, samples + (size_t)frames * m_channels);
			const std::vector<float> &chunk = m_chunks.back();

			XAUDIO2_BUFFER buffer = {};
			buffer.AudioBytes = (UINT32)(chunk.size() * sizeof(float));
			buffer.pAudioData = reinterpret_cast<const BYTE *>(chunk.data());
			if (FAILED(m_voice->SubmitSourceBuffer(&buffer)))
				m_chunks.pop_back();
		}

		virtual Int64 framesPending() override
		{
			if (m_voice == nullptr)
				return 0;
			service();
			// The chunk XAudio2 is playing counts whole; precise enough for the "ran dry" test it serves.
			Int64 frames = 0;
			for (const std::vector<float> &chunk : m_chunks)
				frames += (Int64)(chunk.size() / m_channels);
			return frames;
		}

		virtual void flush() override
		{
			if (m_voice != nullptr)
				m_voice->FlushSourceBuffers();
			// The flushed buffers are released by service() once XAudio2 reports them gone.
		}

		virtual void setGain(Real gain) override
		{
			m_gain = gain;
			if (m_voice != nullptr)
				m_voice->SetVolume(gain);
		}

		virtual void service() override
		{
			if (m_voice == nullptr)
				return;
			XAUDIO2_VOICE_STATE state;
			m_voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
			// XAudio2 finishes buffers in the order they were submitted.
			while (m_chunks.size() > state.BuffersQueued)
				m_chunks.pop_front();
		}

	private:
		IXAudio2SourceVoice *m_voice = nullptr;
		std::deque<std::vector<float> > m_chunks;
		Int m_channels = 1;
		Real m_gain = 1.0f;
	};
}

void FFmpegMovieAudio_SetFactory(MovieAudioOutputFactory factory)
{
	s_factory = factory;
}

MovieAudioOutput *FFmpegMovieAudio_Create()
{
	if (s_factory != nullptr)
		return s_factory();
	return new XAudio2MovieOutput;
}

void FFmpegMovieAudio_Shutdown()
{
	if (s_master != nullptr) {
		s_master->DestroyVoice();
		s_master = nullptr;
	}
	if (s_engine != nullptr) {
		s_engine->Release();
		s_engine = nullptr;
	}
	if (s_xaudioDll != nullptr) {
		FreeLibrary(s_xaudioDll);
		s_xaudioDll = nullptr;
	}
	s_engineFailed = false;
}
