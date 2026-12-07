// 0 Hour Remastered (OpenAL back end): records what the PC plays (WASAPI loopback of the default output) to a WAV
// file, for the in-game A/B comparisons of Miles and OpenAL (docs/OPENAL_AUDIO.md). Our own code; no third party.
//
//   loopback_rec.exe <out.wav> <seconds> [start-delay-seconds]
//
// The file is 32-bit float in the output device's own rate and channel count (what the mixer hands Windows), so
// the comparison sees exactly what the speakers got, clipping included. Silence is recorded as zeros (WASAPI sends
// no packets while nothing plays; the gaps are filled from the clock so the timing stays true).
//
// Build (any VS developer prompt): cl /nologo /O2 /EHsc /MD loopback_rec.cpp ole32.lib

#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <vector>
#include <algorithm>

template <class T> static void releaseCom(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

static void writeWavHeader(FILE *f, uint32_t rate, uint16_t channels, uint32_t dataBytes)
{
	const uint16_t bits = 32;
	const uint16_t blockAlign = (uint16_t)(channels * bits / 8);
	const uint32_t byteRate = rate * blockAlign;
	const uint16_t formatFloat = 3; // WAVE_FORMAT_IEEE_FLOAT
	const uint32_t fmtSize = 16;
	const uint32_t riffSize = 4 + (8 + fmtSize) + (8 + dataBytes);
	fwrite("RIFF", 1, 4, f);
	fwrite(&riffSize, 4, 1, f);
	fwrite("WAVEfmt ", 1, 8, f);
	fwrite(&fmtSize, 4, 1, f);
	fwrite(&formatFloat, 2, 1, f);
	fwrite(&channels, 2, 1, f);
	fwrite(&rate, 4, 1, f);
	fwrite(&byteRate, 4, 1, f);
	fwrite(&blockAlign, 2, 1, f);
	fwrite(&bits, 2, 1, f);
	fwrite("data", 1, 4, f);
	fwrite(&dataBytes, 4, 1, f);
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: loopback_rec <out.wav> <seconds> [start-delay-seconds]\n");
		return 2;
	}
	const double seconds = atof(argv[2]);
	const double delay = argc > 3 ? atof(argv[3]) : 0.0;
	if (seconds <= 0.0) {
		fprintf(stderr, "seconds must be > 0\n");
		return 2;
	}
	if (delay > 0.0)
		Sleep((DWORD)(delay * 1000.0));

	HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	if (FAILED(hr)) {
		fprintf(stderr, "CoInitializeEx failed 0x%08lx\n", (unsigned long)hr);
		return 1;
	}
	IMMDeviceEnumerator *enumerator = nullptr;
	IMMDevice *device = nullptr;
	IAudioClient *client = nullptr;
	IAudioCaptureClient *capture = nullptr;
	WAVEFORMATEX *mix = nullptr;
	int rc = 1;
	FILE *out = nullptr;
	do {
		hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void **)&enumerator);
		if (FAILED(hr)) break;
		hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
		if (FAILED(hr)) break;
		hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&client);
		if (FAILED(hr)) break;
		hr = client->GetMixFormat(&mix);
		if (FAILED(hr)) break;
		// The shared-mode mix format is 32-bit float on every current Windows; refuse anything else.
		bool isFloat = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
		if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
			const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)mix;
			static const GUID floatSub = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
			isFloat = IsEqualGUID(ext->SubFormat, floatSub) != FALSE;
		}
		if (!isFloat || mix->wBitsPerSample != 32) {
			fprintf(stderr, "unexpected mix format (tag %u, %u bits)\n", mix->wFormatTag, mix->wBitsPerSample);
			hr = E_FAIL;
			break;
		}
		const REFERENCE_TIME bufferDuration = 2000000; // 200 ms
		hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, bufferDuration, 0, mix, nullptr);
		if (FAILED(hr)) break;
		hr = client->GetService(__uuidof(IAudioCaptureClient), (void **)&capture);
		if (FAILED(hr)) break;

		out = fopen(argv[1], "wb");
		if (!out) {
			fprintf(stderr, "cannot write %s\n", argv[1]);
			hr = E_FAIL;
			break;
		}
		const uint32_t rate = mix->nSamplesPerSec;
		const uint16_t channels = mix->nChannels;
		const uint32_t frameBytes = mix->nBlockAlign;
		const uint64_t totalFrames = (uint64_t)(seconds * rate + 0.5);
		writeWavHeader(out, rate, channels, 0);

		LARGE_INTEGER freq, t0, now;
		QueryPerformanceFrequency(&freq);
		hr = client->Start();
		if (FAILED(hr)) break;
		QueryPerformanceCounter(&t0);
		uint64_t written = 0;
		std::vector<uint8_t> zeros;
		while (written < totalFrames) {
			Sleep(10);
			UINT32 packet = 0;
			hr = capture->GetNextPacketSize(&packet);
			if (FAILED(hr)) break;
			while (packet > 0 && written < totalFrames) {
				BYTE *data = nullptr;
				UINT32 frames = 0;
				DWORD flags = 0;
				hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
				if (FAILED(hr)) break;
				const uint32_t take = (uint32_t)((std::min<uint64_t>)(frames, totalFrames - written));
				if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
					zeros.assign((size_t)take * frameBytes, 0);
					fwrite(zeros.data(), 1, zeros.size(), out);
				} else {
					fwrite(data, frameBytes, take, out);
				}
				written += take;
				capture->ReleaseBuffer(frames);
				hr = capture->GetNextPacketSize(&packet);
				if (FAILED(hr)) break;
			}
			if (FAILED(hr)) break;
			// Nothing playing: WASAPI sends nothing; fill up to the wall clock with silence.
			QueryPerformanceCounter(&now);
			const uint64_t due = (uint64_t)((double)(now.QuadPart - t0.QuadPart) / (double)freq.QuadPart * rate);
			const uint64_t lagLimit = rate / 5; // more than 200 ms behind the clock = no packets came
			if (due > written + lagLimit) {
				const uint64_t fill = (std::min<uint64_t>)(due - written - rate / 20, totalFrames - written);
				zeros.assign((size_t)fill * frameBytes, 0);
				fwrite(zeros.data(), 1, zeros.size(), out);
				written += fill;
			}
		}
		client->Stop();
		if (FAILED(hr)) break;
		const uint32_t dataBytes = (uint32_t)(written * frameBytes);
		fseek(out, 0, SEEK_SET);
		writeWavHeader(out, rate, channels, dataBytes);
		printf("recorded %.3f s, %u Hz, %u channels -> %s\n", (double)written / rate, rate, channels, argv[1]);
		rc = 0;
	} while (false);
	if (rc != 0)
		fprintf(stderr, "loopback recording failed (0x%08lx)\n", (unsigned long)hr);
	if (out)
		fclose(out);
	if (mix)
		CoTaskMemFree(mix);
	releaseCom(capture);
	releaseCom(client);
	releaseCom(device);
	releaseCom(enumerator);
	CoUninitialize();
	return rc;
}
