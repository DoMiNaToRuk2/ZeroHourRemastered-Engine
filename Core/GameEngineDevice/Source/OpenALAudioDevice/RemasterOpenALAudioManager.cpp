/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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

// FILE: RemasterOpenALAudioManager.cpp
/*---------------------------------------------------------------------------*/
/* EA Pacific                                                                */
/* Confidential Information	                                                 */
/* Copyright (C) 2001 - All Rights Reserved                                  */
/* DO NOT DISTRIBUTE                                                         */
/*---------------------------------------------------------------------------*/
/* Project:    RTS3                                                          */
/* File name:  OpenALAudioManager.cpp                                         */
/* Created:    John K. McDonald, Jr., 3/21/2002                              */
/* Desc:       This is the implementation for the OpenALAudioManager, which   */
/*						 interfaces with the Miles Sound System.                       */
/* Revision History:                                                         */
/*		7/18/2002 : Initial creation                                           */
/*---------------------------------------------------------------------------*/

// 0 Hour Remastered (Phase 5 chunk 3): OpenALAudioManager.cpp is MilesAudioManager.cpp with the Miles Sound System
// calls served by OpenALMilesShim (OpenAL Soft) instead of mss32.dll. The game-side logic is kept line for line, so
// voice limits, priorities, interrupts, loops, attack/sound/decay portions, fades, speech/music handling and the
// file cache's size accounting behave as with Miles. The only changes (each marked "0 Hour Remastered (OpenAL)"):
// the names, the namespace, the cache keeping its decoded sounds as shim objects, 64-bit-clean casts, and the
// back-end selection at the end. Keep it in step with MilesAudioManager.cpp.

#include <mmsystem.h>	// WAVEFORMATEX for dsound.h (precompiled.h sets WIN32_LEAN_AND_MEAN)
#include <dsound.h>
#include "Lib/BaseType.h"
#include "OpenALAudioDevice/RemasterOpenALAudioManager.h"

#include "Common/AudioAffect.h"
#include "Common/AudioHandleSpecialValues.h"
#include "Common/AudioRequest.h"
#include "Common/AudioSettings.h"
#include "Common/AsciiString.h"
#include "Common/AudioEventInfo.h"
#include "Common/FileSystem.h"
#include "Common/GameCommon.h"
#include "Common/GameSounds.h"
#include "Common/CRCDebug.h"
#include "Common/GlobalData.h"
#include "Common/ScopedMutex.h"
#include "Common/OptionPreferences.h"
#include "Common/RemasterComfort.h"	// 0 Hour Remastered: RemasterMasterVolume
#include "OpenALAudioDevice/RemasterSoundMath.h"	// Zero Hour Remastered (sound track)
#include "GameNetwork/GenOnline/GenOnlineInclude.h"	// NetworkLog (release log)
#include "W3DDevice/GameClient/W3DRemasterRenderTools.h"	// W3DRemaster_NoteLoadStall (smoothness checks: long-frame log)

#include "GameClient/DebugDisplay.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/VideoPlayer.h"
#include "GameClient/View.h"

#include "GameLogic/GameLogic.h"
#include "GameLogic/TerrainLogic.h"

#include "Common/file.h"

#include <Utility/interlocked_adapter.h>

#if defined(GENONLINE) && defined(RTS_HAS_FFMPEG)
// 0 Hour Remastered (merge27): sound lengths for scripts come from FFmpeg, as in GO's Miles and OpenAL managers.
#include "VideoDevice/FFmpeg/FFmpegAudioMetadata.h"
#if defined(RTS_FFMPEG_DELAYLOAD)
bool RemasterFFmpegLibrariesAreLGPL();	// RemasterFFmpegVideoPlayer.cpp: guarded DLL/licence check before the first FFmpeg call
#endif
#endif

namespace OpenALAudio
{

enum { INFINITE_LOOP_COUNT = 1000000 };

// Callback functions useful for Miles ////////////////////////////////////////////////////////////
static void AILCALLBACK setSampleCompleted( HSAMPLE sampleCompleted );
static void AILCALLBACK set3DSampleCompleted( H3DSAMPLE sample3DCompleted );
static void AILCALLBACK setStreamCompleted( HSTREAM streamCompleted );

static U32 AILCALLBACK streamingFileOpen(char const *fileName, void **file_handle);
static void AILCALLBACK streamingFileClose(void *fileHandle);
static S32 AILCALLBACK streamingFileSeek(void *fileHandle, S32 offset, U32 type);
static U32 AILCALLBACK streamingFileRead(void *fileHandle, void *buffer, U32 bytes);

//-------------------------------------------------------------------------------------------------
OpenALAudioManager::OpenALAudioManager() :
	m_providerCount(0),
	m_selectedProvider(PROVIDER_ERROR),
	m_selectedSpeakerType(0),
	m_lastProvider(PROVIDER_ERROR),
	m_digitalHandle(nullptr),
	m_num2DSamples(0),
	m_num3DSamples(0),
	m_numStreams(0),
	m_delayFilter(nullptr),
	m_binkHandle(nullptr),
	m_pref3DProvider(AsciiString::TheEmptyString),
	m_prefSpeaker(AsciiString::TheEmptyString)
{
	m_audioCache = NEW AudioFileCache;
	// 0 Hour Remastered (W3b): nothing given to the listener yet
	m_lastListenerOrientationValid = false;
	m_lastListenerPositionValid = false;
	for (int i = 0; i < 3; ++i)
		m_lastListenerOrientation[i] = m_lastListenerPosition[i] = 0.0f;
}

//-------------------------------------------------------------------------------------------------
OpenALAudioManager::~OpenALAudioManager()
{
	DEBUG_ASSERTCRASH(m_binkHandle == nullptr, ("Leaked a Bink handle. Chuybregts"));
	releaseHandleForBink();
	closeDevice();
	delete m_audioCache;

	DEBUG_ASSERTCRASH(this == TheAudio, ("Umm..."));
	TheAudio = nullptr;
}

//-------------------------------------------------------------------------------------------------
#if defined(RTS_DEBUG)
AudioHandle OpenALAudioManager::addAudioEvent( const AudioEventRTS *eventToAdd )
{
	if (TheGlobalData->m_preloadReport) {
		if (!eventToAdd->getEventName().isEmpty()) {
			m_allEventsLoaded.insert(eventToAdd->getEventName());
		}
	}

	return AudioManager::addAudioEvent(eventToAdd);
}
#endif

#if defined(RTS_DEBUG)
//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::audioDebugDisplay(DebugDisplayInterface *dd, void *, FILE *fp )
{
	std::list<PlayingAudio *>::iterator it;

	static char buffer[128] = { 0 };
	if (buffer[0] == 0) {
		AIL_MSS_version(buffer, 128);
	}

	Coord3D lookPos = TheTacticalView->getPosition();
	const Coord3D *mikePos = TheAudio->getListenerPosition();
	Coord3D distanceVector = TheTacticalView->get3DCameraPosition();
	distanceVector.sub( *mikePos );

	Int now = TheGameLogic->getFrame();
	static Int lastCheck = now;
	const Int frames = 60;
	static Int latency = 0;
	static Int worstLatency = 0;
	if( lastCheck + frames <= now )
	{
		latency = AIL_get_timer_highest_delay();
		if( latency > worstLatency )
		{
			worstLatency = latency;
		}
		lastCheck = now;
	}

	if( dd )
	{
		dd->printf("Miles Sound System version: %s    ", buffer);
		dd->printf("Memory Usage : %d/%d\n", m_audioCache->getCurrentlyUsedSize(), m_audioCache->getMaxSize());
		dd->printf("Sound: %s    ", (isOn(AudioAffect_Sound) ? "Yes" : "No"));
		dd->printf("3DSound: %s    ", (isOn(AudioAffect_Sound3D) ? "Yes" : "No"));
		dd->printf("Speech: %s    ", (isOn(AudioAffect_Speech) ? "Yes" : "No"));
		dd->printf("Music: %s\n", (isOn(AudioAffect_Music) ? "Yes" : "No"));
		dd->printf("Channels Available: ");
		dd->printf("%u Sounds    ", getNumAvailable2DSamples());
		dd->printf("%u 3D Sounds\n", getNumAvailable3DSamples());
		dd->printf("Volume: ");
		dd->printf("Sound: %d    ", REAL_TO_INT(m_soundVolume * 100.0f));
		dd->printf("3DSound: %d    ", REAL_TO_INT(m_sound3DVolume * 100.0f));
		dd->printf("Speech: %d    ", REAL_TO_INT(m_speechVolume * 100.0f));
		dd->printf("Music: %d\n", REAL_TO_INT(m_musicVolume * 100.0f));
		dd->printf("Current 3D Provider: %s    ",

		TheAudio->getProviderName(m_selectedProvider).str());
		dd->printf("Current Speaker Type: %s\n", TheAudio->translateUnsignedIntToSpeakerType(TheAudio->getSpeakerType()).str());

		dd->printf( "Looking at: (%d,%d,%d) -- Microphone at: (%d,%d,%d)\n",
				(Int)lookPos.x, (Int)lookPos.y, (Int)lookPos.z, (Int)mikePos->x, (Int)mikePos->y, (Int)mikePos->z );
		dd->printf( "Camera distance from microphone: %d -- Zoom Volume: %d%%\n",
				(Int)distanceVector.length(), (Int)(TheAudio->getZoomVolume()*100.0f) );
		dd->printf( "Worst latency: %d -- Current latency: %d\n", worstLatency, latency );

		dd->printf("-----------------------------------------------------------\n");
		dd->printf("Playing Audio\n");
	}
	if( fp )
	{
		fprintf( fp, "Miles Sound System version: %s    ", buffer );
		fprintf( fp, "Memory Usage : %d/%d\n", m_audioCache->getCurrentlyUsedSize(), m_audioCache->getMaxSize() );
		fprintf( fp, "Sound: %s    ", (isOn(AudioAffect_Sound) ? "Yes" : "No") );
		fprintf( fp, "3DSound: %s    ", (isOn(AudioAffect_Sound3D) ? "Yes" : "No") );
		fprintf( fp, "Speech: %s    ", (isOn(AudioAffect_Speech) ? "Yes" : "No") );
		fprintf( fp, "Music: %s\n", (isOn(AudioAffect_Music) ? "Yes" : "No") );
		fprintf( fp, "Channels Available: " );
		fprintf( fp, "%u Sounds    ", getNumAvailable2DSamples() );
		fprintf( fp, "%u 3D Sounds\n", getNumAvailable3DSamples() );
		fprintf( fp, "Volume: ");
		fprintf( fp, "Sound: %d    ", REAL_TO_INT(m_soundVolume * 100.0f) );
		fprintf( fp, "3DSound: %d    ", REAL_TO_INT(m_sound3DVolume * 100.0f) );
		fprintf( fp, "Speech: %d    ", REAL_TO_INT(m_speechVolume * 100.0f) );
		fprintf( fp, "Music: %d\n", REAL_TO_INT(m_musicVolume * 100.0f) );
		fprintf( fp, "Current 3D Provider: %s    ", TheAudio->getProviderName(m_selectedProvider).str());
		fprintf( fp, "Current Speaker Type: %s\n", TheAudio->translateUnsignedIntToSpeakerType(TheAudio->getSpeakerType()).str());

		fprintf( fp, "Looking at: (%d,%d,%d) -- Microphone at: (%d,%d,%d)\n",
				(Int)lookPos.x, (Int)lookPos.y, (Int)lookPos.z, (Int)mikePos->x, (Int)mikePos->y, (Int)mikePos->z );
		fprintf( fp, "Camera distance from microphone: %d -- Zoom Volume: %d%%\n",
				(Int)distanceVector.length(), (Int)(TheAudio->getZoomVolume()*100.0f) );

		fprintf( fp, "-----------------------------------------------------------\n" );
		fprintf( fp, "Playing Audio\n" );
	}

	PlayingAudio *playing = nullptr;
	Int channel;
	Int channelCount;
	Real volume = 0.0f;
	AsciiString filenameNoSlashes;

	const Int maxChannels = 64;
	PlayingAudio *playingArray[maxChannels] = { nullptr };

	// 2-D Sounds
	if( dd )
	{
		dd->printf("-----------------------------------------------------Sounds\n");
		channelCount = TheAudio->getNum2DSamples();
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			playing = *it;
			playingArray[(int)(intptr_t)AIL_sample_user_data(playing->m_sample, 0)] = playing;	// 0 Hour Remastered (OpenAL): 64-bit-clean cast
		}

		for (Int i = 1; i <= maxChannels && i <= channelCount; ++i) {
			playing = playingArray[i];
			if (!playing) {
				dd->printf("%2d: Silence\n", i);
				continue;
			}

			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind('\\') + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume(event);

			dd->printf("%2d: %-20s - (%s) Volume: %d (2D)\n", i, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT(volume));
			playingArray[i] = nullptr;
		}
	}
	if( fp )
	{
		fprintf( fp, "-----------------------------------------------------Sounds\n" );
		channelCount = TheAudio->getNum2DSamples();
		channel = 1;
		for( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it )
		{
			playing = *it;
			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind( '\\' ) + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume( event );

			fprintf( fp, "%2d: %-20s - (%s) Volume: %d (2D)\n", channel++, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT( volume ) );
		}
		for( int i = channel; i <= channelCount; ++i )
		{
			fprintf( fp, "%2d: Silence\n", i );
		}
	}

	const Coord3D *microphonePos = TheAudio->getListenerPosition();

	// Now 3D Sounds
	if( dd )
	{
		dd->printf("--------------------------------------------------3D Sounds\n");
		channelCount = TheAudio->getNum3DSamples();
		for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
			playing = *it;
			playingArray[(int)(intptr_t)AIL_3D_user_data(playing->m_3DSample, 0)] = playing;	// 0 Hour Remastered (OpenAL): 64-bit-clean cast
		}

		for (Int i = 1; i <= maxChannels && i <= channelCount; ++i)
		{
			playing = playingArray[i];
			if (!playing)
			{
				dd->printf("%2d: Silence\n", i);
				continue;
			}

			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind('\\') + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume(event);
			Real dist = -1.0f;
			const Coord3D *pos = event->getPosition();
			char distStr[32];
			if( pos )
			{
				Coord3D vector = *microphonePos;
				vector.sub( *pos );
				dist = vector.length();
				sprintf( distStr, "%d", REAL_TO_INT( dist ) );
			}
			else
			{
				sprintf( distStr, "???" );
			}
			char str[32];
			switch( event->getOwnerType() )
			{
				case OT_Positional:
					sprintf( str, "(3D)" );
					break;
				case OT_Object:
					sprintf( str, "(3DObj)" );
					break;
				case OT_Drawable:
					sprintf( str, "(3DDraw)" );
					break;
				case OT_Dead:
					sprintf( str, "(3DDead)" );
					break;

			}

			dd->printf("%2d: %-20s - (%s) Volume: %d, Dist: %s, %s\n",
				i, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT(volume), distStr, str );
			playingArray[i] = nullptr;
		}
	}
	if( fp )
	{
		fprintf( fp, "--------------------------------------------------3D Sounds\n" );
		channelCount = TheAudio->getNum3DSamples();
		channel = 1;
		for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it )
		{
			playing = *it;
			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind('\\') + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume( event );
			fprintf( fp, "%2d: %-24s - (%s) Volume: %d \n", channel++, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT( volume ) );
		}

		for( int i = channel; i <= channelCount; ++i )
		{
			fprintf( fp, "%2d: Silence\n", i );
		}
	}

	// Now Streams
	if( dd )
	{
		dd->printf("----------------------------------------------------Streams\n");
		channelCount = TheAudio->getNumStreams();
		channel = 1;
		for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
			playing = *it;
			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind('\\') + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume(event);

			dd->printf("%2d: %-24s - (%s)  Volume: %d (Stream)\n", channel++, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT(volume));
		}

		for ( int i = channel; i <= channelCount; ++i) {
			dd->printf("%2d: Silence\n", i);
		}
		dd->printf("===========================================================\n");
	}
	if( fp )
	{
		fprintf( fp, "----------------------------------------------------Streams\n" );
		channelCount = TheAudio->getNumStreams();
		channel = 1;
		for( it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it )
		{
			playing = *it;
			AudioEventRTS *event = playing->m_audioEventRTS.Peek();
			filenameNoSlashes = event->getFilename();
			filenameNoSlashes = filenameNoSlashes.reverseFind('\\') + 1;

			// Calculate Sample volume
			volume = 100.0f;
			volume *= getEffectiveVolume(event);

			fprintf( fp, "%2d: %-24s - (%s)  Volume: %d (Stream)\n", channel++, event->getEventName().str(), filenameNoSlashes.str(), REAL_TO_INT( volume ) );
		}

		for( int i = channel; i <= channelCount; ++i )
		{
			fprintf( fp, "%2d: Silence\n", i );
		}
		fprintf( fp, "===========================================================\n" );
	}
}
#endif

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::init()
{
	AudioManager::init();
#ifdef INTENSE_DEBUG
	DEBUG_LOG(("Sound has temporarily been disabled in debug builds only. jkmcd"));
	// for now, RTS_DEBUG builds only should have no sound. ask jkmcd or srj about this.
	return;
#endif

	// We should now know how many samples we want to load
	openDevice();
	m_audioCache->setMaxSize(getAudioSettings()->m_maxCacheSize);

	// Now, set the file callbacks to load the streams from Biggie files
	AIL_set_file_callbacks(streamingFileOpen, streamingFileClose, streamingFileSeek, streamingFileRead);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::postProcessLoad()
{
	AudioManager::postProcessLoad();
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::reset()
{
#if defined(RTS_DEBUG)
	dumpAllAssetsUsed();
	m_allEventsLoaded.clear();
#endif

	AudioManager::reset();
	stopAllAudioImmediately();
  removeAllAudioRequests();
  // This must come after stopAllAudioImmediately() and removeAllAudioRequests(), to ensure that
  // sounds pointing to the temporary AudioEventInfo handles are deleted before their info is deleted
  removeLevelSpecificAudioEventInfos();
}

namespace { void zhrZoomUpdate(); void zhrSoundWatch(); }	// Zero Hour Remastered (sound track): defined before openDevice

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::update()
{
	AudioManager::update();
	releasePlayingAudioAfterCallbacks(FALSE);	// 0 Hour Remastered (OpenAL)
	zhrZoomUpdate();	// Zero Hour Remastered (sound track): RemasterZoomedOutAudio factor for this frame
	zhrSoundWatch();	// Zero Hour Remastered (sound track): lost-device log, peak log
	setDeviceListenerPosition();
	processRequestList();
	processPlayingList();
	processFadingList();
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::stopAudio( AudioAffect which )
{
	// All we really need to do is:
	// 1) Remove the EOS callback.
	// 2) Stop the sample, (so that when we later unload it, bad stuff doesn't happen)
	// 3) Set the status to stopped, so that when we next process the playing list, we will
	//		correctly clean up the sample.

	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	if (BitIsSet(which, AudioAffect_Sound)) {
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			playing = *it;
			stopPlayingAudio(playing);
		}
	}

	if (BitIsSet(which, AudioAffect_Sound3D)) {
		for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
			playing = *it;
			stopPlayingAudio(playing);
		}
	}

	if (BitIsSet(which, AudioAffect_Speech | AudioAffect_Music)) {
		for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
			playing = *it;
			if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
				if (!BitIsSet(which, AudioAffect_Music)) {
					continue;
				}
			} else {
				if (!BitIsSet(which, AudioAffect_Speech)) {
					continue;
				}
			}
			stopPlayingAudio(playing);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::pauseAudio( AudioAffect which )
{
	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	if (BitIsSet(which, AudioAffect_Sound)) {
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			DEBUG_ASSERTCRASH(playing->m_sample, ("Sample is not expected to be null"));
			AIL_stop_sample(playing->m_sample);
		}
	}

	if (BitIsSet(which, AudioAffect_Sound3D)) {
		for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			DEBUG_ASSERTCRASH(playing->m_3DSample, ("3D Sample is not expected to be null"));
			AIL_stop_3D_sample(playing->m_3DSample);
		}
	}

	if (BitIsSet(which, AudioAffect_Speech | AudioAffect_Music)) {
		for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
				if (!BitIsSet(which, AudioAffect_Music)) {
					continue;
				}
			} else {
				if (!BitIsSet(which, AudioAffect_Speech)) {
					continue;
				}
			}
			DEBUG_ASSERTCRASH(playing->m_stream, ("Stream is not expected to be null"));
			AIL_pause_stream(playing->m_stream, 1);
		}
	}

	//Get rid of PLAY audio requests when pausing audio.
	std::list<AudioRequest*>::iterator ait;
	for (ait = m_audioRequests.begin(); ait != m_audioRequests.end(); )
	{
		AudioRequest *req = (*ait);
		if( req->m_request == AR_Play )
		{
			deleteInstance(req);
			ait = m_audioRequests.erase(ait);
		}
		else
		{
			ait++;
		}
	}
}


//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::resumeAudio( AudioAffect which )
{
	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	if (BitIsSet(which, AudioAffect_Sound)) {
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			DEBUG_ASSERTCRASH(playing->m_sample, ("Sample is not expected to be null"));
			AIL_resume_sample(playing->m_sample);
		}
	}

	if (BitIsSet(which, AudioAffect_Sound3D)) {
		for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			DEBUG_ASSERTCRASH(playing->m_3DSample, ("3D Sample is not expected to be null"));
			AIL_resume_3D_sample(playing->m_3DSample);
		}
	}

	if (BitIsSet(which, AudioAffect_Speech | AudioAffect_Music)) {
		for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
			playing = *it;
			if (!playing->isPlaying()) {
				continue;
			}
			if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
				if (!BitIsSet(which, AudioAffect_Music)) {
					continue;
				}
			} else {
				if (!BitIsSet(which, AudioAffect_Speech)) {
					continue;
				}
			}
			DEBUG_ASSERTCRASH(playing->m_stream, ("Stream is not expected to be null"));
			AIL_pause_stream(playing->m_stream, 0);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::pauseAmbient( Bool shouldPause )
{

}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::playAudioEvent( AudioRequest* req )
{
	DEBUG_ASSERTCRASH(req->m_pendingEvent != nullptr, ("audio request was expected to contain a valid audio event"));

	AudioEventRTS* event = req->m_pendingEvent.Peek();

#ifdef INTENSIVE_AUDIO_DEBUG
	DEBUG_LOG(("MILES (%d) - Processing play request: %d (%s)", TheGameLogic->getFrame(), event->getPlayingHandle(), event->getEventName().str()));
#endif
	const AudioEventInfo *info = event->getAudioEventInfo();
	if (!info) {
		return;
	}

	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing = nullptr;

	AudioHandle handleToKill = event->getHandleToKill();

	AsciiString fileToPlay = event->getFilename();
	PlayingAudio *newPlaying = allocatePlayingAudio();
	newPlaying->m_requestStop = req->m_requestStop;

	switch(info->m_soundType)
	{
		case AT_Music:
		case AT_Streaming:
		{
		#ifdef INTENSIVE_AUDIO_DEBUG
			DEBUG_LOG(("- Stream"));
		#endif

			if ((info->m_soundType == AT_Streaming) && event->getUninterruptible()) {
				stopAllSpeech();
			}

			Bool foundSoundToReplace = false;
			if (handleToKill) {
				for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
					playing = (*it);

					if (playing->m_audioEventRTS && playing->m_audioEventRTS->getPlayingHandle() == handleToKill)
					{
						//Release this streaming channel immediately because we are going to play another sound in it's place.
						stopPlayingAudio(playing);
						foundSoundToReplace = true;
						break;
					}
				}
			}

			HSTREAM stream;
			if (!handleToKill || foundSoundToReplace) {
				stream = AIL_open_stream(m_digitalHandle, fileToPlay.str(), 0);
			} else {
				stream = nullptr;
			}

			// Put this on here, so that the audio event RTS will be cleaned up regardless.
			newPlaying->m_audioEventRTS = req->m_pendingEvent;
			newPlaying->m_stream = stream;
			newPlaying->m_type = PAT_Stream;

			if (stream) {
				if ((info->m_soundType == AT_Streaming) && event->getUninterruptible()) {
					setDisallowSpeech(TRUE);
	 			}
				AIL_set_stream_volume_pan(stream, getEffectiveVolume(event), 0.5f);
				playStream(event, stream);

				CriticalSectionClass::LockClass lock(m_playingStreamsCS);
				m_playingStreams.push_back(newPlaying);
				newPlaying = nullptr;
			}
			break;
		}

		case AT_SoundEffect:
		{
		#ifdef INTENSIVE_AUDIO_DEBUG
			DEBUG_LOG(("- Sound"));
		#endif


			if (event->isPositionalAudio()) {
				// Sounds that are non-global are positional 3-D sounds. Deal with them accordingly
			#ifdef INTENSIVE_AUDIO_DEBUG
				DEBUG_LOG((" Positional"));
			#endif
				Bool foundSoundToReplace = false;
				if (handleToKill)
				{
					for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
						playing = (*it);

						if( playing->m_audioEventRTS && playing->m_audioEventRTS->getPlayingHandle() == handleToKill )
						{
							//Release this 3D sound channel immediately because we are going to play another sound in it's place.
							stopPlayingAudio(playing);
							foundSoundToReplace = true;
							break;
						}
					}
				}

				H3DSAMPLE sample3D;
				if( !handleToKill || foundSoundToReplace )
				{
					sample3D = getAvailable3DSample( event );
					if( !sample3D )
					{
						//If we don't have an available sample, kill the lowest priority assuming we have one that is lower
						//than the sound we are trying to add. One possibility for strangeness is when an interrupt sound
						//that wants to kill a handle to replace it, it's possible that another request already killed it,
						//in which case we need to attempt to find another sound to kill.
						if( killLowestPrioritySoundImmediately( event ) )
						{
							sample3D = getAvailable3DSample( event );
						}
					}
				}
				else
				{
					sample3D = nullptr;
				}
				// Push it onto the list of playing things
				newPlaying->m_audioEventRTS = req->m_pendingEvent;
				newPlaying->m_3DSample = sample3D;
				newPlaying->m_file = nullptr;
				newPlaying->m_type = PAT_3DSample;

				if (sample3D) {
					newPlaying->m_file = playSample3D(event, sample3D);
					newPlaying->m_last3DPositionValid = false;	// 0 Hour Remastered (W3b): playSample3D gave Miles the position
				}

				if( !newPlaying->m_file )
				{
					#ifdef INTENSIVE_AUDIO_DEBUG
						DEBUG_LOG((" Killed (no handles available)"));
					#endif
				}
				else
				{
					CriticalSectionClass::LockClass lock(m_playing3DSoundsCS);
					m_playing3DSounds.push_back(newPlaying);
					newPlaying = nullptr;
					#ifdef INTENSIVE_AUDIO_DEBUG
						DEBUG_LOG((" Playing."));
					#endif
				}
			}
			else
			{
				// UI sounds are always 2-D. All other sounds should be Positional
				// Unit acknowledgment, etc, falls into the UI category of sound.
				Bool foundSoundToReplace = false;
				if (handleToKill) {
					for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
						playing = (*it);

						if (playing->m_audioEventRTS && playing->m_audioEventRTS->getPlayingHandle() == handleToKill)
						{
							//Release this 2D sound channel immediately because we are going to play another sound in it's place.
							stopPlayingAudio(playing);
							foundSoundToReplace = true;
							break;
						}
					}
				}

				HSAMPLE sample;
				if( !handleToKill || foundSoundToReplace )
				{
					sample = getAvailable2DSample(event);
					if( !sample )
					{
						//If we don't have an available sample, kill the lowest priority assuming we have one that is lower
						//than the sound we are trying to add. One possibility for strangeness is when an interrupt sound
						//that wants to kill a handle to replace it, it's possible that another request already killed it,
						//in which case we need to attempt to find another sound to kill.
						if( killLowestPrioritySoundImmediately( event ) )
						{
							sample = getAvailable2DSample( event );
						}
					}
					}
				else
				{
					sample = nullptr;
				}

				// Push it onto the list of playing things
				newPlaying->m_audioEventRTS = req->m_pendingEvent;
				newPlaying->m_sample = sample;
				newPlaying->m_file = nullptr;
				newPlaying->m_type = PAT_Sample;

				if (sample) {
					newPlaying->m_file = playSample(event, sample);
				}

				if (!newPlaying->m_file) {
					#ifdef INTENSIVE_AUDIO_DEBUG
						DEBUG_LOG((" Killed (no handles available)"));
					#endif
				} else {
					CriticalSectionClass::LockClass lock(m_playingSoundsCS);
					m_playingSounds.push_back(newPlaying);
					newPlaying = nullptr;
					#ifdef INTENSIVE_AUDIO_DEBUG
						DEBUG_LOG((" Playing."));
					#endif
				}
			}
			break;
		}
	}

	// If we were able to successfully play audio, then we set it to null above. (And it will be freed
	// later. However, if audio is non-null at this point, then it must be freed.
	if (newPlaying) {
		stopPlayingAudio(newPlaying);
		releasePlayingAudio(newPlaying);
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::stopAudioEvent( AudioHandle handle )
{
#ifdef INTENSIVE_AUDIO_DEBUG
	DEBUG_LOG(("MILES (%d) - Processing stop request: %d", TheGameLogic->getFrame(), handle));
#endif

	std::list<PlayingAudio *>::iterator it;
	if ( handle == AHSV_StopTheMusic || handle == AHSV_StopTheMusicFade ) {
		// for music, find and stop the currently playing music stream(s).
		for ( it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it ) {
			PlayingAudio *playing = (*it);

			if( playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music )
			{
				if( handle == AHSV_StopTheMusicFade )
				{
					fadePlayingAudio(playing);
				}
				else
				{
					stopPlayingAudio(playing);
				}
			}
		}
		return;
	}

	// Look for it in the request list.
	{
		std::list<AudioRequest*>::iterator it;
		for( it = m_audioRequests.begin(); it != m_audioRequests.end(); it++ )
		{
			AudioRequest *req = (*it);
			if( req->m_pendingEvent && req->m_pendingEvent->getPlayingHandle() == handle )
			{
				if (req->m_pendingEvent->getAudioEventInfo()->m_soundType == AT_SoundEffect)
				{
					req->m_requestStop = true;
				}
				else
				{
					deleteInstance(req);
					m_audioRequests.erase(it);
				}
				return;
			}
		}
	}

	for ( it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it ) {
		PlayingAudio *playing = (*it);

		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
			stopPlayingAudio(playing);
			return;
		}
	}

	for ( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
		PlayingAudio *playing = (*it);

		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
			playing->m_requestStop = true;
			return;
		}
	}

	for ( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
		PlayingAudio *playing = (*it);

		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
		#ifdef INTENSIVE_AUDIO_DEBUG
			DEBUG_LOG((" (%s)", playing->m_audioEventRTS->getEventName()));
		#endif
			playing->m_requestStop = true;
			return;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::killAudioEventImmediately( AudioHandle audioEvent )
{
	//First look for it in the request list.
	std::list<AudioRequest*>::iterator ait;
	for( ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ait++ )
	{
		AudioRequest *req = (*ait);
		if( req->m_pendingEvent && req->m_pendingEvent->getPlayingHandle() == audioEvent )
		{
			deleteInstance(req);
			m_audioRequests.erase(ait);
			return;
		}
	}

	//Look for matching 3D sound to kill
	std::list<PlayingAudio *>::iterator it;
	for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); it++ )
	{
		PlayingAudio *playing = (*it);

		if( playing->m_audioEventRTS->getPlayingHandle() == audioEvent )
		{
			stopPlayingAudio(playing);
			return;
		}
	}

	//Look for matching 2D sound to kill
	for( it = m_playingSounds.begin(); it != m_playingSounds.end(); it++ )
	{
		PlayingAudio *playing = (*it);

		if( playing->m_audioEventRTS->getPlayingHandle() == audioEvent )
		{
			stopPlayingAudio(playing);
			return;
		}
	}

	//Look for matching steaming sound to kill
	for( it = m_playingStreams.begin(); it != m_playingStreams.end(); it++ )
	{
		PlayingAudio *playing = (*it);

		if( playing->m_audioEventRTS->getPlayingHandle() == audioEvent )
		{
			stopPlayingAudio(playing);
			return;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::pauseAudioEvent( AudioHandle handle )
{
	// pause audio
}

//-------------------------------------------------------------------------------------------------
void *OpenALAudioManager::loadFileForRead( AudioEventRTS *eventToLoadFrom )
{
	return m_audioCache->openFile(eventToLoadFrom);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::closeFile( void *fileRead )
{
	m_audioCache->closeFile(fileRead);
}


//-------------------------------------------------------------------------------------------------
PlayingAudio *OpenALAudioManager::allocatePlayingAudio()
{
	return NEW PlayingAudio; // poolify
}


//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::releaseMilesHandles( PlayingAudio *playing )
{
	switch (playing->m_type)
	{
		case PAT_Sample:
		{
			if (playing->m_sample) {
				AIL_register_EOS_callback(playing->m_sample, nullptr);
				AIL_stop_sample(playing->m_sample);
				m_availableSamples.push_back(playing->m_sample);
				playing->m_sample = nullptr;
			}
			break;
		}
		case PAT_3DSample:
		{
			if (playing->m_3DSample) {
				AIL_register_3D_EOS_callback(playing->m_3DSample, nullptr);
				AIL_stop_3D_sample(playing->m_3DSample);
				m_available3DSamples.push_back(playing->m_3DSample);
				playing->m_3DSample = nullptr;
			}
			break;
		}
		case PAT_Stream:
		{
			if (playing->m_stream) {
				AIL_register_stream_callback(playing->m_stream, nullptr);
				AIL_close_stream(playing->m_stream);
				playing->m_stream = nullptr;
			}
			break;
		}
	}
	playing->m_type = PAT_INVALID;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::releasePlayingAudio( PlayingAudio *playing )
{
	DEBUG_ASSERTCRASH(playing->m_status == PS_Stopped, ("PlayingAudio must be stopped by now"));
	DEBUG_ASSERTCRASH(playing->m_type == PAT_INVALID, ("PlayingAudio must be invalidated by now"));

	// 0 Hour Remastered (OpenAL): the shim runs end callbacks without its lock and never waits for one (Miles makes
	// the main thread wait). A callback that was already running when this audio's handle was taken away may still
	// be reading it (it is revoked: its calls on the handle do nothing), so it is kept until that callback returns.
	const U32 callbacksStarted = AIL_shim_callbacks_started();
	if ((S32)(AIL_shim_callbacks_finished() - callbacksStarted) < 0) {
		m_releasedDuringCallback.push_back(std::make_pair(playing, callbacksStarted));
		return;
	}

	if (playing->m_file) {
		closeFile(playing->m_file);
		playing->m_file = nullptr;
	}

	delete playing;
}

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered (OpenAL): frees the PlayingAudio kept by releasePlayingAudio once the end callbacks that were
// running then have returned (all of them when force is set: the shim has shut down). Main thread.
void OpenALAudioManager::releasePlayingAudioAfterCallbacks( Bool force )
{
	if (m_releasedDuringCallback.empty()) {
		return;
	}
	const U32 callbacksFinished = AIL_shim_callbacks_finished();
	std::list<std::pair<PlayingAudio *, U32> >::iterator it = m_releasedDuringCallback.begin();
	while (it != m_releasedDuringCallback.end()) {
		if (force || (S32)(callbacksFinished - it->second) >= 0) {
			PlayingAudio *playing = it->first;
			it = m_releasedDuringCallback.erase(it);
			if (playing->m_file) {
				closeFile(playing->m_file);	// the file the callback may have opened for it
				playing->m_file = nullptr;
			}
			delete playing;
		} else {
			++it;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::stopPlayingAudio( PlayingAudio *playing )
{
	// Advance from Playing to Stopping
	InterlockedCompareExchange(reinterpret_cast<volatile long*>(&playing->m_status), PS_Stopping, PS_Playing);
	// Advance from Stopping to Stopped
	const long prevStatus = InterlockedCompareExchange(reinterpret_cast<volatile long*>(&playing->m_status), PS_Stopped, PS_Stopping);
	if (prevStatus != PS_Stopping) {
		return;
	}
	releaseMilesHandles(playing);
	playing->m_rerequestOnNextUpdate = false;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::rerequestPlayingAudio( PlayingAudio *playing )
{
	AudioRequest *req = allocateAudioRequest();
	req->m_pendingEvent = playing->m_audioEventRTS;
	req->m_requiresCheckForSample = true;
	req->m_requestStop = playing->m_requestStop;
	appendAudioRequest(req);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::rerequestPlayingAudioWhenSignalled( PlayingAudio *playing )
{
	if (playing->m_rerequestOnNextUpdate) {
		rerequestPlayingAudio(playing);
		playing->m_rerequestOnNextUpdate = false;
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::fadePlayingAudio( PlayingAudio *playing )
{
	playing->m_fade = true;
}

//-------------------------------------------------------------------------------------------------
PlayingAudio *OpenALAudioManager::findActiveMusic( const AsciiString* trackName )
{
	std::list<PlayingAudio *>::const_iterator it;
	PlayingAudio *playing;
	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = *it;
		if (!playing->isPlaying()) {
			continue;
		}
		if (playing->m_fade) {
			continue;
		}
		if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType != AT_Music) {
			continue;
		}
		if (trackName && *trackName != playing->m_audioEventRTS->getEventName()) {
			continue;
		}
		return playing;
	}
	return nullptr;
}

//-------------------------------------------------------------------------------------------------
const PlayingAudio *OpenALAudioManager::findActiveMusic( const AsciiString* trackName ) const
{
	return const_cast<OpenALAudioManager*>(this)->findActiveMusic(trackName);
}


//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::releasePlayingAudioInListIfStopped(std::list<PlayingAudio *> &list, CriticalSectionClass &cs)
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;
	CriticalSectionClass::LockClass lock(cs);

	for (it = list.begin(); it != list.end(); )
	{
		playing = (*it);

		if (playing->m_status == PS_Stopped)
		{
			releasePlayingAudio(playing);
			it = list.erase(it);
			continue;
		}

		++it;
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::stopAllAudioImmediately()
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	//
	// Stop audio without locking. Calls into Miles.
	//
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		playing = (*it);
		stopPlayingAudio(playing);
	}

	for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
		playing = (*it);
		stopPlayingAudio(playing);
	}

	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = (*it);
		stopPlayingAudio(playing);
	}

	for (it = m_fadingAudio.begin(); it != m_fadingAudio.end(); ++it) {
		playing = (*it);
		stopPlayingAudio(playing);
	}

	//
	// Release audio with locking. Must not call into Miles!
	//
	releasePlayingAudioInListIfStopped(m_playingSounds, m_playingSoundsCS);
	releasePlayingAudioInListIfStopped(m_playing3DSounds, m_playing3DSoundsCS);
	releasePlayingAudioInListIfStopped(m_playingStreams, m_playingStreamsCS);
	releasePlayingAudioInListIfStopped(m_fadingAudio, m_fadingAudioCS);

	DEBUG_ASSERTCRASH(m_playingSounds.empty(), ("List is expected to be empty now"));
	DEBUG_ASSERTCRASH(m_playing3DSounds.empty(), ("List is expected to be empty now"));
	DEBUG_ASSERTCRASH(m_playingStreams.empty(), ("List is expected to be empty now"));
	DEBUG_ASSERTCRASH(m_fadingAudio.empty(), ("List is expected to be empty now"));

	std::list<HAUDIO>::iterator hit;
	for (hit = m_audioForcePlayed.begin(); hit != m_audioForcePlayed.end(); ++hit) {
		if (*hit) {
			AIL_quick_unload(*hit);
		}
	}

	m_audioForcePlayed.clear();
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::freeAllMilesHandles()
{
	// First, we need to ensure that we don't have any sample handles open. To that end, we must stop
	// all of our currently playing audio.
	stopAllAudioImmediately();

	// Walks through the available 2-D and 3-D handles and releases them
	std::vector<HSAMPLE>::iterator it;
	for ( it = m_availableSamples.begin(); it != m_availableSamples.end(); ++it ) {
		AIL_release_sample_handle(*it);
	}

	m_availableSamples.clear();
	m_num2DSamples = 0;

	std::vector<H3DSAMPLE>::iterator it3D;
	for ( it3D = m_available3DSamples.begin(); it3D != m_available3DSamples.end(); ++it3D ) {
		AIL_release_3D_sample_handle(*it3D);
	}

	m_available3DSamples.clear();
	m_num3DSamples = 0;
	m_numStreams = 0;
}

//-------------------------------------------------------------------------------------------------
HSAMPLE OpenALAudioManager::getAvailable2DSample( AudioEventRTS *event )
{
	if (!m_availableSamples.empty()) {
		HSAMPLE retSample = m_availableSamples.back();
		m_availableSamples.pop_back();
		return retSample;
	}

	// Find the first sample of lower priority than my augmented priority that is interruptible and take its handle
	return nullptr;
}

//-------------------------------------------------------------------------------------------------
H3DSAMPLE OpenALAudioManager::getAvailable3DSample( AudioEventRTS *event )
{
	if (!m_available3DSamples.empty()) {
		H3DSAMPLE retSample = m_available3DSamples.back();
		m_available3DSamples.pop_back();
		return retSample;
	}

	// Find the first sample of lower priority than my augmented priority that is interruptible and take its handle
	return nullptr;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::adjustPlayingVolume( PlayingAudio *playing )
{
	Real pan;
	if (playing->m_type == PAT_Sample) {
		AIL_sample_volume_pan(playing->m_sample, nullptr, &pan);
		AIL_set_sample_volume_pan(playing->m_sample, getEffectiveVolume(playing->m_audioEventRTS.Peek()), pan);

	} else if (playing->m_type == PAT_3DSample) {
		AIL_set_3D_sample_volume(playing->m_3DSample, getEffectiveVolume(playing->m_audioEventRTS.Peek()));

	} else if (playing->m_type == PAT_Stream) {
		AIL_stream_volume_pan(playing->m_stream, nullptr, &pan);
		if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music ) {
			AIL_set_stream_volume_pan(playing->m_stream, getEffectiveVolume(playing->m_audioEventRTS.Peek()), pan);

		} else {
			AIL_set_stream_volume_pan(playing->m_stream, getEffectiveVolume(playing->m_audioEventRTS.Peek()), pan);

		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::stopAllSpeech()
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;
	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = (*it);
		if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Streaming) {
			stopPlayingAudio(playing);
		}
	}

}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::initFilters( HSAMPLE sample, AudioEventRTS *event )
{
	// set the sample volume
	AIL_set_sample_volume_pan(sample, getEffectiveVolume(event), 0.5f);

	// pitch shift
	Real pitchShift = event->getPitchShift();
	if (pitchShift == 0.0f) {
		DEBUG_CRASH(("Invalid Pitch shift in sound: '%s'", event->getEventName().str()) );
	} else {
		AIL_set_sample_playback_rate(sample, REAL_TO_INT(AIL_sample_playback_rate(sample) * pitchShift));
	}

	// set up delay filter, if applicable
	if (event->getDelay() > 0.0f) {
		Real value;
		value = event->getDelay();
		AIL_set_sample_processor(sample, DP_FILTER, m_delayFilter);
		AIL_set_filter_sample_preference(sample, "Mono Delay Time", &value);

		value = 0.0;
		AIL_set_filter_sample_preference(sample, "Mono Delay", &value);
		AIL_set_filter_sample_preference(sample, "Mono Delay Mix", &value);
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::initFilters3D( H3DSAMPLE sample, AudioEventRTS *event, const Coord3D *pos )
{
	// set the sample volume
	AIL_set_3D_sample_volume(sample, getEffectiveVolume(event));

	// pitch shift
	Real pitchShift = event->getPitchShift();
	if (pitchShift == 0.0f) {
		DEBUG_CRASH(("Invalid Pitch shift in sound: '%s'", event->getEventName().str()) );
	} else {
		AIL_set_3D_sample_playback_rate(sample, REAL_TO_INT(AIL_3D_sample_playback_rate(sample) * pitchShift));
	}

	// Low pass filter
	if (event->getAudioEventInfo()->m_lowPassFreq > 0 && !isOnScreen(pos) ) {
		AIL_set_3D_sample_occlusion(sample, 1.0f - event->getAudioEventInfo()->m_lowPassFreq);
	}
}

//-------------------------------------------------------------------------------------------------
AsciiString OpenALAudioManager::nextMusicTrack()
{
	AsciiString trackName;

	if (PlayingAudio *playing = findActiveMusic()) {
		trackName = playing->m_audioEventRTS->getEventName();
	}

	// Stop currently playing music
	TheAudio->removeAudioEvent(AHSV_StopTheMusic);

	trackName = nextTrackName(trackName);
	AudioEventRTS newTrack(trackName);
	TheAudio->addAudioEvent(&newTrack);

	return trackName;
}

//-------------------------------------------------------------------------------------------------
AsciiString OpenALAudioManager::prevMusicTrack()
{
	AsciiString trackName;

	if (PlayingAudio *playing = findActiveMusic()) {
		trackName = playing->m_audioEventRTS->getEventName();
	}

	// Stop currently playing music
	TheAudio->removeAudioEvent(AHSV_StopTheMusic);

	trackName = prevTrackName(trackName);
	AudioEventRTS newTrack(trackName);
	TheAudio->addAudioEvent(&newTrack);

	return trackName;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isMusicPlaying() const
{
	return findActiveMusic() != nullptr;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::hasMusicTrackCompleted( const AsciiString& trackName, Int numberOfTimes ) const
{
	if (const PlayingAudio *playing = findActiveMusic(&trackName)) {
		if (INFINITE_LOOP_COUNT - AIL_stream_loop_count(playing->m_stream) >= numberOfTimes) {
			return TRUE;
		}
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
// Zero Hour Remastered (sound track): the sound options. Options.ini RemasterAudioDevice (text, empty / Default =
// the Windows default), RemasterAudioLimiter (On|Off, off when missing); each overridden by its command line switch
// (-remasterAudioDevice "<name>", -remasterAudioLimiter on|off). Sound output only; never read by game logic.
//-------------------------------------------------------------------------------------------------
namespace
{
	/// "-name value" or -name "value with spaces" from the process command line.
	bool zhrSoundCommandLine(const char *name, char *out, size_t outSize)
	{
		const char *cl = GetCommandLineA();
		if (cl == nullptr || outSize == 0)
			return false;
		const size_t n = strlen(name);
		for (const char *p = cl; *p != 0; ++p) {
			if ((p == cl || p[-1] == ' ' || p[-1] == '\t') && _strnicmp(p, name, n) == 0 && (p[n] == ' ' || p[n] == '\t')) {
				p += n;
				while (*p == ' ' || *p == '\t')
					++p;
				size_t i = 0;
				if (*p == '"') {
					for (++p; *p != 0 && *p != '"' && i + 1 < outSize; ++p)
						out[i++] = *p;
				} else {
					for (; *p != 0 && *p != ' ' && *p != '\t' && i + 1 < outSize; ++p)
						out[i++] = *p;
				}
				out[i] = 0;
				return true;
			}
		}
		return false;
	}

	bool zhrSoundOnWord(const char *s) { return _stricmp(s, "on") == 0 || _stricmp(s, "1") == 0 || _stricmp(s, "yes") == 0; }
	bool zhrSoundOffWord(const char *s) { return _stricmp(s, "off") == 0 || _stricmp(s, "0") == 0 || _stricmp(s, "no") == 0; }

	/// On|Off option with its switch; off when missing.
	bool zhrSoundSwitch(OptionPreferences &pref, const char *key, const char *cmd)
	{
		bool on = false;
		OptionPreferences::const_iterator it = pref.find(key);
		if (it != pref.end()) {
			AsciiString v = it->second;
			v.trim();
			on = zhrSoundOnWord(v.str());
		}
		char word[32];
		if (zhrSoundCommandLine(cmd, word, sizeof(word))) {
			if (zhrSoundOnWord(word))
				on = true;
			else if (zhrSoundOffWord(word))
				on = false;
		}
		return on;
	}

	// RemasterZoomedOutAudio (Options.ini On|Off, -remasterZoomedOutAudio on|off; off when missing). SOUND OUTPUT ONLY:
	// the sound card hears 3-D sounds as if they were zoomFactor times nearer to the microphone, and only half of the
	// game's zoom-out volume penalty. What the game knows (positions, the microphone, which sounds exist) is unchanged.
	int s_zoomedOutMode = -1;		///< -1 = not read yet
	float s_zoomK = 1.0f;			///< this frame's factor (1 = classic)
	const float kZoomReferenceHeight = 300.0f;	///< the classic farthest camera height (GlobalData m_maxCameraHeight default)
	const float kZoomMaxFactor = 3.0f;

	bool zhrZoomedOutOn()
	{
		if (s_zoomedOutMode < 0) {
			OptionPreferences pref;
			s_zoomedOutMode = zhrSoundSwitch(pref, "RemasterZoomedOutAudio", "-remasterZoomedOutAudio") ? 1 : 0;
			if (TheGlobalData != nullptr && TheGlobalData->m_headless)
				s_zoomedOutMode = 0;
			if (s_zoomedOutMode)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterZoomedOutAudio: on (zoomed out past height %.0f, 3-D sounds are heard up to %.1fx farther and the zoom-out volume drop is halved; sound output only)",
					kZoomReferenceHeight, kZoomMaxFactor);
		}
		return s_zoomedOutMode == 1;
	}

	/// Once per audio update: the zoom factor from the camera height over the point it looks at.
	void zhrZoomUpdate()
	{
		s_zoomK = 1.0f;
		if (!zhrZoomedOutOn() || TheTacticalView == nullptr)
			return;
		const Coord3D cam = TheTacticalView->get3DCameraPosition();
		const Coord3D pivot = TheTacticalView->getPosition();
		s_zoomK = ZhrSound::zoomFactor(cam.z - pivot.z, kZoomReferenceHeight, kZoomMaxFactor);
	}

	// RemasterAudioLimiter on also doubles the 3-D voice pool (at least 48 instead of the classic 24): in big battles
	// fewer sounds are cut off for lack of a free voice, and the limiter keeps the fuller mix from clipping.
	bool s_moreVoices = false;
	// -remasterAudioPeakLog on (tests): the shim's peak meter, logged every 10 seconds.
	bool s_peakLog = false;
	ULONGLONG s_peakLogNext = 0;
	unsigned s_watchFrames = 0;
	int s_reopensLogged = 0;

	void zhrSoundWatch()
	{
		if (++s_watchFrames < 30)
			return;
		s_watchFrames = 0;
		const char *now = "";
		const int reopens = AIL_shim_device_reopens(&now);
		if (reopens > s_reopensLogged) {
			s_reopensLogged = reopens;
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioDevice: the output device was lost (unplugged?) -> sound moved to the Windows default '%s' (%d time(s))", now, reopens);
		}
		// -remasterAudioCamera "x,y,height" (tests only, with -remasterAudioPeakLog): keep the camera over a battle in a replay so
		// the peak meter hears it (a replay's camera stays at the start). Camera only - the logic never reads it.
		if (s_peakLog && TheTacticalView != nullptr && TheGameLogic != nullptr && TheGameLogic->isInGame()) {
			static int s_camState = -1;
			static Coord3D s_camAt;
			static Real s_camHeight = 0.0f;
			if (s_camState < 0) {
				char word[64];
				s_camState = 0;
				if (zhrSoundCommandLine("-remasterAudioCamera", word, sizeof(word)) && sscanf(word, "%f,%f,%f", &s_camAt.x, &s_camAt.y, &s_camHeight) >= 2) {
					s_camAt.z = 0.0f;
					s_camState = 1;
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioPeak: test camera at %.0f,%.0f height %.0f", s_camAt.x, s_camAt.y, s_camHeight);
				}
			}
			if (s_camState == 1) {
				TheTacticalView->lookAt(&s_camAt);
				if (s_camHeight > 0.0f)
					TheTacticalView->setHeightAboveGround(s_camHeight);
			}
		}
		if (s_peakLog) {
			const ULONGLONG t = GetTickCount64();
			if (s_peakLogNext == 0)
				s_peakLogNext = t + 10000;
			if (t >= s_peakLogNext) {
				s_peakLogNext = t + 10000;
				F32 peak = 0.0f;
				U32 ticks = 0, over = 0, voices = 0;
				if (AIL_shim_take_peak(&peak, &ticks, &over, &voices))
					NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioPeak: max %.3f, over 1.0 in %u of %u ticks (%.1f%%), most voices %u, limiter %s",
						peak, over, ticks, ticks ? 100.0 * over / ticks : 0.0, voices, s_moreVoices ? "on" : "off");
			}
		}
	}

	/// A 3-D sound position as the sound output should hear it: pulled towards the microphone by the zoom factor.
	void zhrZoomPosition(const Coord3D &mic, const Coord3D &pos, Real &x, Real &y, Real &z)
	{
		x = pos.x; y = pos.y; z = pos.z;
		if (s_zoomK > 1.0f) {
			const Real inv = 1.0f / s_zoomK;
			x = mic.x + (pos.x - mic.x) * inv;
			y = mic.y + (pos.y - mic.y) * inv;
			z = mic.z + (pos.z - mic.z) * inv;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::openDevice()
{
	if (!TheGlobalData->m_audioOn) {
		return;
	}

	AIL_set_redist_directory("MSS\\");
	AIL_startup();
	Int retval = 0;

	// 0 Hour Remastered (comfort options): the master volume (Options.ini RemasterMasterVolume, default 100) is set
	// on the OpenAL listener before the device opens. At 100 the gain is exactly 1, as it always was.
	const int masterPercent = RemasterMasterVolume_Percent();
	AIL_shim_set_master_gain(RemasterMasterVolume_GainFromPercent(masterPercent));

	// Zero Hour Remastered (sound track): output device and soft limiter, given to the shim before the device opens.
	AsciiString wantDevice;
	bool wantLimiter = false;
	{
		OptionPreferences pref;
		OptionPreferences::const_iterator it = pref.find("RemasterAudioDevice");
		if (it != pref.end()) {
			wantDevice = it->second;
			wantDevice.trim();
		}
		char word[512];
		if (zhrSoundCommandLine("-remasterAudioDevice", word, sizeof(word))) {
			wantDevice = word;
			wantDevice.trim();
		}
		wantLimiter = zhrSoundSwitch(pref, "RemasterAudioLimiter", "-remasterAudioLimiter");
	}
	AIL_shim_set_output_device(wantDevice.str());
	AIL_shim_set_output_limiter(wantLimiter);
	s_moreVoices = wantLimiter;
	{
		char word[32];
		s_peakLog = zhrSoundCommandLine("-remasterAudioPeakLog", word, sizeof(word)) && zhrSoundOnWord(word);
		AIL_shim_set_peak_meter(s_peakLog);
	}

	// AIL_quick_startup should be replaced later with a call to actually pick which device to use, etc
	const AudioSettings *audioSettings = getAudioSettings();
	m_selectedSpeakerType = TheAudio->translateSpeakerTypeToUnsignedInt(m_prefSpeaker);

	retval = AIL_quick_startup(audioSettings->m_useDigital, audioSettings->m_useMidi, audioSettings->m_outputRate, audioSettings->m_outputBits, audioSettings->m_outputChannels);

	// Quick handles tells us where to store the various devices. For now, we're only interested in the digital handle.
	AIL_quick_handles(&m_digitalHandle, nullptr, nullptr);

	if (retval) {
		const char *opened = "";
		const int deviceResult = AIL_shim_output_device_result(&opened);
		if (deviceResult == 1)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioDevice: '%s' -> playing on '%s'", wantDevice.str(), opened);
		else if (deviceResult < 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioDevice: '%s' %s -> playing on the Windows default '%s'",
				wantDevice.str(), deviceResult == -1 ? "not found (unplugged or renamed?)" : "would not open", opened);
		const int limiterResult = AIL_shim_output_limiter_result();
		if (limiterResult == 1)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioLimiter: on (soft output limiter: loud moments are turned down smoothly instead of clipping; 3-D voices %d)",
				ZhrSound::moreVoices3D(audioSettings->m_sampleCount3D));
		else if (limiterResult < 0)
			NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterAudioLimiter: asked for, but this OpenAL32.dll has no output limiter (hard clipping as before)");
	}

	if (retval && masterPercent < 100) {
		NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterMasterVolume: %d (gain %.4f wanted, OpenAL listener gain %.4f)",
			masterPercent, RemasterMasterVolume_GainFromPercent(masterPercent), AIL_shim_master_gain());
	}

	if (retval) {
		buildProviderList();
	} else {
		// if we couldn't initialize any devices, turn sound off (fail silently)
		setOn( false, AudioAffect_All );
	}

	selectProvider(TheAudio->getProviderIndex(m_pref3DProvider));

	// Now that we're all done, update the cached variables so that everything is in sync.
	TheAudio->refreshCachedVariables();

	if (!isValidProvider()) {
		return;
	}

	initDelayFilter();
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::closeDevice()
{
	freeAllMilesHandles();
	unselectProvider();
	AIL_shutdown();
	releasePlayingAudioAfterCallbacks(TRUE);	// 0 Hour Remastered (OpenAL): the service thread has stopped
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isCurrentlyPlaying( AudioHandle handle )
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		playing = *it;
		if (!playing->isPlayingOrRequested()) {
			continue;
		}
		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
			return true;
		}
	}

	for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
		playing = *it;
		if (!playing->isPlayingOrRequested()) {
			continue;
		}
		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
			return true;
		}
	}

	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = *it;
		if (!playing->isPlayingOrRequested()) {
			continue;
		}
		if (playing->m_audioEventRTS->getPlayingHandle() == handle) {
			return true;
		}
	}

	// if something is requested, it is also considered playing
	std::list<AudioRequest *>::iterator ait;
	AudioRequest *req = nullptr;
	for (ait = m_audioRequests.begin(); ait != m_audioRequests.end(); ++ait) {
		req = *ait;
		if (req->m_pendingEvent && req->m_pendingEvent->getPlayingHandle() == handle) {
			return true;
		}
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::notifyOfAudioCompletion( uintptr_t handle, UnsignedInt flags )
{
	PlayingAudio *playing = findPlayingAudioFrom(handle, flags);
	if (!playing) {
		if (AIL_shim_in_revoked_callback()) {
			return;	// 0 Hour Remastered (OpenAL): the main thread released it while this callback was starting
		}
		DEBUG_CRASH(("Audio has completed playing, but we can't seem to find it. - jkmcd"));
		return;
	}

	if (getDisallowSpeech() && playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Streaming) {
		setDisallowSpeech(FALSE);
	}

	if (playing->m_audioEventRTS->getAudioEventInfo()->m_control & AC_LOOP) {
		if (playing->m_audioEventRTS->getNextPlayPortion() == PP_Attack) {
			playing->m_audioEventRTS->setNextPlayPortion(PP_Sound);
		}
		if (playing->m_audioEventRTS->getNextPlayPortion() == PP_Sound) {
			// First, decrease the loop count.
			playing->m_audioEventRTS->decreaseLoopCount();

			// Now, try to start the next loop
			if (startNextLoop(playing)) {
				return;
			}
		}
	}

	playing->m_audioEventRTS->advanceNextPlayPortion();

	switch (playing->m_type)
	{
	case PAT_Sample:
	{
		if (playing->m_audioEventRTS->getNextPlayPortion() != PP_Done) {
			closeFile(playing->m_file);	// close it so as not to leak it.
			playing->m_file = playSample(playing->m_audioEventRTS.Peek(), playing->m_sample);

			// If we don't have a file now, then we should drop to the stopped status so that
			// We correctly close this handle.
			if (playing->m_file) {
				return;
			}
		}
		break;
	}
	case PAT_3DSample:
	{
		if (playing->m_audioEventRTS->getNextPlayPortion() != PP_Done) {
			closeFile(playing->m_file);	// close it so as not to leak it.
			playing->m_file = playSample3D(playing->m_audioEventRTS.Peek(), playing->m_3DSample);
			playing->m_last3DPositionValid = false;	// 0 Hour Remastered (W3b): playSample3D gave Miles the position

			// If we don't have a file now, then we should drop to the stopped status so that
			// We correctly close this handle.
			if (playing->m_file) {
				return;
			}
		}
		break;
	}
	case PAT_Stream:
	{
		if (playing->m_audioEventRTS->getAudioEventInfo()->m_soundType == AT_Music) {
			playStream(playing->m_audioEventRTS.Peek(), playing->m_stream);
			return;
		}
		break;
	}
	}

	// it will be cleaned up on the next frame update
	InterlockedCompareExchange(reinterpret_cast<volatile long*>(&playing->m_status), PS_Stopping, PS_Playing);
}

//-------------------------------------------------------------------------------------------------
PlayingAudio *OpenALAudioManager::findPlayingAudioFrom( uintptr_t handle, UnsignedInt flags )
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	if (flags == PAT_Sample) {
		HSAMPLE sample = (HSAMPLE) handle;
		CriticalSectionClass::LockClass lock(m_playingSoundsCS);
		for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
			playing = *it;
			if (playing->m_sample == sample) {
				return playing;
			}
		}
	}

	if (flags == PAT_3DSample) {
		H3DSAMPLE sample3D = (H3DSAMPLE) handle;
		CriticalSectionClass::LockClass lock(m_playing3DSoundsCS);
		for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
			playing = *it;
			if (playing->m_3DSample == sample3D) {
				return playing;
			}
		}
	}

	if (flags == PAT_Stream) {
		HSTREAM stream = (HSTREAM) handle;
		{
			CriticalSectionClass::LockClass lock(m_playingStreamsCS);
			for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
				playing = *it;
				if (playing->m_stream == stream) {
					return playing;
				}
			}
		}
		{
			CriticalSectionClass::LockClass lock(m_fadingAudioCS);
			for (it = m_fadingAudio.begin(); it != m_fadingAudio.end(); ++it) {
				playing = *it;
				if (playing->m_stream == stream) {
					return playing;
				}
			}
		}
	}

	return nullptr;
}


//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getProviderCount() const
{
	return m_providerCount;
}

//-------------------------------------------------------------------------------------------------
AsciiString OpenALAudioManager::getProviderName( UnsignedInt providerNum ) const
{
	if (isOn(AudioAffect_Sound3D) && providerNum < m_providerCount) {
		return m_provider3D[providerNum].name;
	}

	return AsciiString::TheEmptyString;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getProviderIndex( AsciiString providerName ) const
{
	for (UnsignedInt i = 0; i < m_providerCount; ++i) {
		if (providerName == m_provider3D[i].name) {
			return i;
		}
	}

	return PROVIDER_ERROR;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::selectProvider( UnsignedInt providerNdx )
{
	if (!isOn(AudioAffect_Sound3D))
	{
		return;
	}

	if (providerNdx == m_selectedProvider)
	{
		return;
	}

	if (isValidProvider())
	{
		freeAllMilesHandles();
		unselectProvider();
	}

	LPDIRECTSOUND lpDirectSoundInfo;
	AIL_get_DirectSound_info( nullptr, (void**)&lpDirectSoundInfo, nullptr );
	Bool useDolby = FALSE;
	if( lpDirectSoundInfo )
	{
		DWORD speakerConfig;
		lpDirectSoundInfo->GetSpeakerConfig( &speakerConfig );
		switch( DSSPEAKER_CONFIG( speakerConfig ) )
		{
			case DSSPEAKER_DIRECTOUT:
				m_selectedSpeakerType = AIL_3D_2_SPEAKER;
				break;
			case DSSPEAKER_MONO:
				m_selectedSpeakerType = AIL_3D_2_SPEAKER;
				break;
			case DSSPEAKER_STEREO:
				m_selectedSpeakerType = AIL_3D_2_SPEAKER;
				break;
			case DSSPEAKER_HEADPHONE:
				m_selectedSpeakerType = AIL_3D_HEADPHONE;
				useDolby = TRUE;
				break;
			case DSSPEAKER_QUAD:
				m_selectedSpeakerType = AIL_3D_4_SPEAKER;
				useDolby = TRUE;
				break;
			case DSSPEAKER_SURROUND:
				m_selectedSpeakerType = AIL_3D_SURROUND;
				useDolby = TRUE;
				break;
			case DSSPEAKER_5POINT1:
				m_selectedSpeakerType = AIL_3D_51_SPEAKER;
				useDolby = TRUE;
				break;
			case DSSPEAKER_7POINT1:
				m_selectedSpeakerType = AIL_3D_71_SPEAKER;
				useDolby = TRUE;
				break;
		}
	}

	Bool success = FALSE;
	if( useDolby )
	{
		providerNdx = getProviderIndex( "Dolby Surround" );
	}
	else
	{
		providerNdx = getProviderIndex( "Miles Fast 2D Positional Audio" );
	}
	success = AIL_open_3D_provider( m_provider3D[providerNdx].id ) == 0;

	//if (providerNdx < m_providerCount)
	//{
	//	failed = AIL_open_3D_provider(m_provider3D[providerNdx].id);
	//}



	if( !success )
	{
		m_selectedProvider = PROVIDER_ERROR;
		// try to select a failsafe
		providerNdx = getProviderIndex( "Miles Fast 2D Positional Audio" );
		success = AIL_open_3D_provider( m_provider3D[providerNdx].id ) == 0;
	}

	if ( success )
	{
		m_selectedProvider = providerNdx;

		initSamplePools();

		createListener();
		setSpeakerType(m_selectedSpeakerType);
		if (TheVideoPlayer)
		{
			TheVideoPlayer->notifyVideoPlayerOfNewProvider(TRUE);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::unselectProvider()
{
	if (!(isOn(AudioAffect_Sound3D) && isValidProvider())) {
		return;
	}

	if (TheVideoPlayer) {
		TheVideoPlayer->notifyVideoPlayerOfNewProvider(FALSE);
	}
	AIL_close_3D_listener(m_listener);
	m_listener = nullptr;
	m_lastListenerOrientationValid = false;	// 0 Hour Remastered (W3b)
	m_lastListenerPositionValid = false;

	AIL_close_3D_provider(m_provider3D[m_selectedProvider].id);
	m_lastProvider = m_selectedProvider;

	m_selectedProvider = PROVIDER_ERROR;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getSelectedProvider() const
{
	return m_selectedProvider;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::setSpeakerType( UnsignedInt speakerType )
{
	if (!isValidProvider()) {
		return;
	}

	AIL_set_3D_speaker_type( m_provider3D[m_selectedProvider].id, speakerType );
	m_selectedSpeakerType = speakerType;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getSpeakerType()
{
	if (!isValidProvider()) {
		return 0;
	}

	return m_selectedSpeakerType;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getNum2DSamples() const
{
	return m_num2DSamples;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getNum3DSamples() const
{
	return m_num3DSamples;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getNumStreams() const
{
	return m_numStreams;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getNumAvailable2DSamples() const
{
	return (UnsignedInt)m_availableSamples.size();
}

//-------------------------------------------------------------------------------------------------
UnsignedInt OpenALAudioManager::getNumAvailable3DSamples() const
{
	return (UnsignedInt)m_available3DSamples.size();
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::doesViolateLimit( AudioEventRTS *event ) const
{
	Int limit = event->getAudioEventInfo()->m_limit;
	if (limit == 0) {
		return false;
	}

	Int totalCount = 0;
	Int totalRequestCount = 0;

	std::list<PlayingAudio *>::const_iterator it;
	if (!event->isPositionalAudio()) {
		// 2-D
		for ( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
			if (!(*it)->isPlayingOrRequested()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getEventName() == event->getEventName()) {
				if (totalCount == 0) {
					// This is the oldest audio of this type playing.
					event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
				}
				++totalCount;
			}
		}
	} else {
		// 3-D
		for ( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
			if (!(*it)->isPlayingOrRequested()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getEventName() == event->getEventName()) {
				if (totalCount == 0) {
					// This is the oldest audio of this type playing.
					event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
				}
				++totalCount;
			}
		}
	}

	// Also check the request list in case we've requested to play this sound.
	std::list<AudioRequest*>::const_iterator arIt;
	for (arIt = m_audioRequests.begin(); arIt != m_audioRequests.end(); ++arIt) {
		AudioRequest *req = (*arIt);
		if( req->m_pendingEvent && req->m_pendingEvent->getEventName() == event->getEventName() )
		{
			totalRequestCount++;
			totalCount++;
		}
	}

	//If our event is an interrupting type, then normally we would always add it. The exception is when we have requested
	//multiple sounds in the same frame and those requests violate the limit. Because we don't have any "old" sounds to
	//remove in the case of an interrupt, we need to catch it early and prevent the sound from being added if we already
	//reached the limit
	if( event->getAudioEventInfo()->m_control & AC_INTERRUPT )
	{
		if( totalRequestCount < limit )
		{
			Int totalPlayingCount = totalCount - totalRequestCount;
			if( totalRequestCount + totalPlayingCount < limit )
			{
				//We aren't exceeding the actual limit, then clear the kill handle.
				event->setHandleToKill(0);
				return false;
			}

			//We are exceeding the limit - the kill handle will kill the
			//oldest playing sound to enforce the actual limit.
			return false;
		}
	}

	if( totalCount < limit )
	{
		event->setHandleToKill(0);
		return false;
	}

	return true;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isPlayingAlready( AudioEventRTS *event ) const
{
	std::list<PlayingAudio *>::const_iterator it;
	if (!event->isPositionalAudio()) {
		// 2-D
		for ( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
			if (!(*it)->isPlaying()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getEventName() == event->getEventName()) {
				return true;
			}
		}
	} else {
		// 3-D
		for ( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
			if (!(*it)->isPlaying()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getEventName() == event->getEventName()) {
				return true;
			}
		}
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isObjectPlayingVoice( UnsignedInt objID ) const
{
	if (objID == 0) {
		return false;
	}

	std::list<PlayingAudio *>::const_iterator it;
		// 2-D
	for ( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
		if (!(*it)->isPlaying()) {
			continue;
		}
		if ((*it)->m_audioEventRTS->getObjectID() == objID && (*it)->m_audioEventRTS->getAudioEventInfo()->m_type & ST_VOICE) {
			return true;
		}
	}

	// 3-D
	for ( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
		if (!(*it)->isPlaying()) {
			continue;
		}
		if ((*it)->m_audioEventRTS->getObjectID() == objID && (*it)->m_audioEventRTS->getAudioEventInfo()->m_type & ST_VOICE) {
			return true;
		}
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
AudioEventRTS* OpenALAudioManager::findLowestPrioritySound( AudioEventRTS *event )
{
	const AudioPriority priority = event->getAudioEventInfo()->m_priority;
	if( priority == AP_LOWEST )
	{
		//If the event we pass in is the lowest priority, don't bother checking because
		//there is nothing lower priority than lowest.
		return nullptr;
	}

	AudioEventRTS *lowestPriorityEvent = nullptr;
	AudioPriority lowestPriority = priority;

	std::list<PlayingAudio *>::const_iterator it;
	if( event->isPositionalAudio() )
	{
		//3D
		for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it )
		{
			if (!(*it)->isPlaying()) {
				continue;
			}
			AudioEventRTS *itEvent = (*it)->m_audioEventRTS.Peek();
			const AudioPriority itPriority = itEvent->getAudioEventInfo()->m_priority;
			if( itPriority < lowestPriority )
			{
				lowestPriorityEvent = itEvent;
				lowestPriority = itPriority;
				if( lowestPriority == AP_LOWEST )
				{
					return lowestPriorityEvent;
				}
			}
		}
	}
	else
	{
		//2D
		for( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it )
		{
			if (!(*it)->isPlaying()) {
				continue;
			}
			AudioEventRTS *itEvent = (*it)->m_audioEventRTS.Peek();
			const AudioPriority itPriority = itEvent->getAudioEventInfo()->m_priority;
			if( itPriority < lowestPriority )
			{
				lowestPriorityEvent = itEvent;
				lowestPriority = itPriority;
				if( lowestPriority == AP_LOWEST )
				{
					return lowestPriorityEvent;
				}
			}
		}
	}
	return lowestPriorityEvent;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isPlayingLowerPriority( AudioEventRTS *event ) const
{
	//We don't actually want to do anything to this CONST function. Remember, we're
	//just checking to see if there is a lower priority sound.
	AudioPriority priority = event->getAudioEventInfo()->m_priority;
	if( priority == AP_LOWEST )
	{
		//If the event we pass in is the lowest priority, don't bother checking because
		//there is nothing lower priority than lowest.
		return false;
	}
	std::list<PlayingAudio *>::const_iterator it;
	if (!event->isPositionalAudio()) {
		// 2-D
		for ( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
			if (!(*it)->isPlaying()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getAudioEventInfo()->m_priority < priority) {
				//event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
				return true;
			}
		}
	} else {
		// 3-D
		for ( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
			if (!(*it)->isPlaying()) {
				continue;
			}
			if ((*it)->m_audioEventRTS->getAudioEventInfo()->m_priority < priority) {
				//event->setHandleToKill((*it)->m_audioEventRTS->getPlayingHandle());
				return true;
			}
		}
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::killLowestPrioritySoundImmediately( AudioEventRTS *event )
{
	//Actually, we want to kill the LOWEST PRIORITY SOUND, not the first "lower" priority
	//sound we find, because it could easily be
	AudioEventRTS *lowestPriorityEvent = findLowestPrioritySound( event );
	if( lowestPriorityEvent )
	{
		std::list<PlayingAudio *>::iterator it;
		if( event->isPositionalAudio() )
		{
			for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it )
			{
				PlayingAudio *playing = (*it);
				if (!playing->isPlaying())
				{
					continue;
				}
				if( playing->m_audioEventRTS.Peek() == lowestPriorityEvent )
				{
					// Stop this 3D sound channel immediately because we are going to play another sound in it's place.
					stopPlayingAudio(playing);
					return TRUE;
				}
			}
		}
		else
		{
			for( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it )
			{
				PlayingAudio *playing = (*it);
				if (!playing->isPlaying())
				{
					continue;
				}
				if( playing->m_audioEventRTS.Peek() == lowestPriorityEvent )
				{
					// Stop this sound channel immediately because we are going to play another sound in it's place.
					stopPlayingAudio(playing);
					return TRUE;
				}
			}
		}
	}
	return FALSE;
}


//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::adjustVolumeOfPlayingAudio(AsciiString eventName, Real newVolume)
{
	Real pan;
	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		playing = *it;
		if (!playing->isPlaying()) {
			continue;
		}
		AudioEventRTS *itEvent = playing->m_audioEventRTS.Peek();

		if (itEvent->getEventName() == eventName) {
			DEBUG_ASSERTCRASH(playing->m_sample, ("Sample is not expected to be null"));
			itEvent->setVolume(newVolume);
			AIL_sample_volume_pan(playing->m_sample, nullptr, &pan);
			AIL_set_sample_volume_pan(playing->m_sample, getEffectiveVolume(itEvent), pan);
		}
	}

	for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
		playing = *it;
		if (!playing->isPlaying()) {
			continue;
		}
		AudioEventRTS *itEvent = playing->m_audioEventRTS.Peek();

		if (itEvent->getEventName() == eventName) {
			DEBUG_ASSERTCRASH(playing->m_3DSample, ("3D Sample is not expected to be null"));
			itEvent->setVolume(newVolume);
			AIL_set_3D_sample_volume(playing->m_3DSample, getEffectiveVolume(itEvent));
		}
	}

	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = *it;
		if (!playing->isPlaying()) {
			continue;
		}
		AudioEventRTS *itEvent = playing->m_audioEventRTS.Peek();

		if (itEvent->getEventName() == eventName) {
			DEBUG_ASSERTCRASH(playing->m_stream, ("Stream is not expected to be null"));
			itEvent->setVolume(newVolume);
			AIL_stream_volume_pan(playing->m_stream, nullptr, &pan);
			AIL_set_stream_volume_pan(playing->m_stream, getEffectiveVolume(itEvent), pan);
		}
	}
}


//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::removePlayingAudio( AsciiString eventName )
{
	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	for( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getEventName() == eventName )
		{
			stopPlayingAudio(playing);
		}
	}

	for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getEventName() == eventName )
		{
			stopPlayingAudio(playing);
		}
	}

	for( it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getEventName() == eventName )
		{
			stopPlayingAudio(playing);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::removeAllDisabledAudio()
{
	std::list<PlayingAudio *>::iterator it;

	PlayingAudio *playing = nullptr;
	for( it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getVolume() == 0.0f )
		{
			stopPlayingAudio(playing);
		}
	}

	for( it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getVolume() == 0.0f )
		{
			stopPlayingAudio(playing);
		}
	}

	for( it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it )
	{
		playing = *it;
		if( playing->m_audioEventRTS->getVolume() == 0.0f )
		{
			stopPlayingAudio(playing);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::processRequestList()
{
	std::list<AudioRequest*>::iterator it;
	for (it = m_audioRequests.begin(); it != m_audioRequests.end(); ) {
		AudioRequest *req = (*it);
		if (!shouldProcessRequestThisFrame(req)) {
			adjustRequest(req);
			++it;
			continue;
		}

		if (!req->m_requiresCheckForSample || checkForSample(req)) {
			processRequest(req);
		}
		deleteInstance(req);
		it = m_audioRequests.erase(it);
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::processPlayingList()
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	//
	// Stop audio without locking. Calls into Miles.
	// Update the position of the audio if it is positional.
	//
	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it) {
		playing = (*it);

		if (playing->m_status == PS_Stopping) {
			rerequestPlayingAudioWhenSignalled(playing);
			stopPlayingAudio(playing);
			continue;
		}

		if (playing->m_status == PS_Stopped) {
			continue;
		}

		if (m_volumeHasChanged)
		{
			adjustPlayingVolume(playing);
		}
	}

	for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it) {
		playing = (*it);

		if (playing->m_status == PS_Stopping) {
			rerequestPlayingAudioWhenSignalled(playing);
			stopPlayingAudio(playing);
			continue;
		}

		if (playing->m_status == PS_Stopped) {
			continue;
		}

		if (m_volumeHasChanged)
		{
			adjustPlayingVolume(playing);
		}

		const Coord3D *pos = getCurrentPositionFromEvent(playing->m_audioEventRTS.Peek());
		if (pos)
		{
			if( playing->m_audioEventRTS->isDead() )
			{
				stopAudioEvent( playing->m_audioEventRTS->getPlayingHandle() );
			}
			else
			{
				Real volForConsideration = getEffectiveVolume(playing->m_audioEventRTS.Peek());
				volForConsideration /= (m_sound3DVolume > 0.0f ? m_soundVolume : 1.0f);
				Bool playAnyways = BitIsSet( playing->m_audioEventRTS->getAudioEventInfo()->m_type, ST_GLOBAL)
					|| playing->m_audioEventRTS->getAudioEventInfo()->m_priority == AP_CRITICAL;
				if( volForConsideration < m_audioSettings->m_minVolume && !playAnyways )
				{
					stopPlayingAudio(playing);
				}
				else
				{
					Real x, y, z;
					zhrZoomPosition(m_listenerPosition, *pos, x, y, z);	// Zero Hour Remastered: = *pos unless zoomed-out audio
					DEBUG_ASSERTCRASH(playing->m_3DSample, ("3D Sample is not expected to be null"));
					// 0 Hour Remastered (W3b): Miles is given the position only when it is not the one it has (bit for bit),
					// so Miles' state is the same as when it is given every frame, without its mutex every frame.
					const Real p[3] = { x, y, z };
					if (!playing->m_last3DPositionValid || memcmp(p, playing->m_last3DPosition, sizeof(p)) != 0)
					{
						AIL_set_3D_position( playing->m_3DSample, x, y, z );
						memcpy(playing->m_last3DPosition, p, sizeof(p));
						playing->m_last3DPositionValid = true;
					}
				}
			}
		}
		else
		{
			stopPlayingAudio(playing);
		}
	}

	for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ++it) {
		playing = (*it);

		if (playing->m_status == PS_Stopping) {
			rerequestPlayingAudioWhenSignalled(playing);
			stopPlayingAudio(playing);
			continue;
		}

		if (playing->m_status == PS_Stopped) {
			continue;
		}

		if (m_volumeHasChanged)
		{
			adjustPlayingVolume(playing);
		}
	}

	//
	// Release audio with locking. Must not call into Miles!
	//
	releasePlayingAudioInListIfStopped(m_playingSounds, m_playingSoundsCS);
	releasePlayingAudioInListIfStopped(m_playing3DSounds, m_playing3DSoundsCS);
	releasePlayingAudioInListIfStopped(m_playingStreams, m_playingStreamsCS);

	//
	// Transfer streams to fade list when signaled.
	//
	{
		CriticalSectionClass::LockClass lock(m_playingStreamsCS);
		for (it = m_playingStreams.begin(); it != m_playingStreams.end(); ) {
			playing = (*it);

			if (playing->m_fade)
			{
				{
					CriticalSectionClass::LockClass lock(m_fadingAudioCS);
					m_fadingAudio.push_back(playing);
				}
				it = m_playingStreams.erase(it);
				continue;
			}

			++it;
		}
	}

	if (m_volumeHasChanged) {
		m_volumeHasChanged = false;

		// TheSuperHackers @bugfix Push speech volume changes because Bink movie audio bypasses the Miles mixer.
		if (TheVideoPlayer) {
			TheVideoPlayer->setVolume(getVolume(AudioAffect_Speech));
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::processFadingList()
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	//
	// Stop audio without locking. Calls into Miles.
	//
	for (it = m_fadingAudio.begin(); it != m_fadingAudio.end(); ++it) {
		playing = (*it);

		if (playing->m_framesFaded >= getAudioSettings()->m_fadeAudioFrames) {
			stopPlayingAudio(playing);
			continue;
		}

		if (playing->m_status == PS_Stopped) {
			continue;
		}

		++playing->m_framesFaded;
		Real volume = getEffectiveVolume(playing->m_audioEventRTS.Peek());
		volume *= (1.0f - 1.0f * playing->m_framesFaded / getAudioSettings()->m_fadeAudioFrames);

		switch(playing->m_type)
		{
			case PAT_Sample:
			{
				AIL_set_sample_volume_pan(playing->m_sample, volume, 0.5f);
				break;
			}

			case PAT_3DSample:
			{
				AIL_set_3D_sample_volume(playing->m_3DSample, volume);
				break;
			}

			case PAT_Stream:
			{
				AIL_set_stream_volume_pan(playing->m_stream, volume, 0.5f);
				break;
			}
		}
	}

	//
	// Release audio with locking. Must not call into Miles!
	//
	releasePlayingAudioInListIfStopped(m_fadingAudio, m_fadingAudioCS);
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::shouldProcessRequestThisFrame( AudioRequest *req ) const
{
	if (req->m_pendingEvent == nullptr) {
		return true;
	}

	if (req->m_pendingEvent->getDelay() < MSEC_PER_LOGICFRAME_REAL) {
		return true;
	}

	return false;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::adjustRequest( AudioRequest *req )
{
	if (req->m_pendingEvent == nullptr) {
		return;
	}

	req->m_pendingEvent->decrementDelay(MSEC_PER_LOGICFRAME_REAL);
	req->m_requiresCheckForSample = true;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::checkForSample( AudioRequest *req )
{
	if (req->m_pendingEvent == nullptr) {
		return true;
	}

  if ( req->m_pendingEvent->getAudioEventInfo() == nullptr )
  {
    // Fill in event info
    getInfoForAudioEvent( req->m_pendingEvent.Peek() );
  }

	if (req->m_pendingEvent->getAudioEventInfo()->m_type != AT_SoundEffect)
  {
		return true;
	}

	return m_sound->canPlayNow(req->m_pendingEvent.Peek());
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::setHardwareAccelerated(Bool accel)
{
	// Extends
	Bool retEarly = (accel == m_hardwareAccel);
	AudioManager::setHardwareAccelerated(accel);

	if (retEarly) {
		return;
	}

	if (m_hardwareAccel) {
		for (Int i = 0; i < MAX_HW_PROVIDERS; ++i) {
			UnsignedInt providerNdx = TheAudio->getProviderIndex(TheAudio->getAudioSettings()->m_preferred3DProvider[i]);
			TheAudio->selectProvider(providerNdx);
			if (getSelectedProvider() == providerNdx) {
				return;
			}
		}
	}

	// set it false
	AudioManager::setHardwareAccelerated(FALSE);
	UnsignedInt providerNdx = TheAudio->getProviderIndex(TheAudio->getAudioSettings()->m_preferred3DProvider[MAX_HW_PROVIDERS]);
	TheAudio->selectProvider(providerNdx);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::setSpeakerSurround(Bool surround)
{
	// Extends
	Bool retEarly = (surround == m_surroundSpeakers);
	AudioManager::setSpeakerSurround(surround);

	if (retEarly) {
		return;
	}

	UnsignedInt speakerType;
	if (m_surroundSpeakers) {
		speakerType = TheAudio->getAudioSettings()->m_defaultSpeakerType3D;
	} else {
		speakerType = TheAudio->getAudioSettings()->m_defaultSpeakerType2D;
	}

	TheAudio->setSpeakerType(speakerType);
}

//-------------------------------------------------------------------------------------------------
Real OpenALAudioManager::getFileLengthMS( AsciiString strToLoad ) const
{
#if defined(GENONLINE) && defined(RTS_HAS_FFMPEG)
	// 0 Hour Remastered (merge27): the same lengths as GO (FFmpegAudioMetadata, used by GO's Miles and OpenAL managers), so
	// script waits on sound lengths match GO; the Miles-style length below only when the delay-loaded FFmpeg DLLs are missing.
	{
		static FFmpegAudioMetadata s_metadata;
#if defined(RTS_FFMPEG_DELAYLOAD)
		if (RemasterFFmpegLibrariesAreLGPL())
#endif
			return s_metadata.getLengthMS(strToLoad);
	}
#endif
	if (strToLoad.isEmpty()) {
		return 0.0f;
	}

	// Load it as a stream to get the file info without actually opening the file.
	HSTREAM stream = AIL_open_stream(m_digitalHandle, strToLoad.str(), 0);
	if (!stream) {
		return 0.0f;
	}

	long retVal;
	AIL_stream_ms_position(stream, &retVal, nullptr);
	// Now close the stream
	AIL_close_stream(stream);

	return INT_TO_REAL(retVal);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::closeAnySamplesUsingFile( const void *fileToClose )
{
	std::list<PlayingAudio *>::iterator it;
	PlayingAudio *playing;

	for (it = m_playingSounds.begin(); it != m_playingSounds.end(); ++it ) {
		playing = *it;

		if (playing->m_file == fileToClose) {
			stopPlayingAudio(playing);
		}
	}

	for (it = m_playing3DSounds.begin(); it != m_playing3DSounds.end(); ++it ) {
		playing = *it;

		if (playing->m_file == fileToClose) {
			stopPlayingAudio(playing);
		}
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::setDeviceListenerPosition()
{
	if (m_listener) {
		// 0 Hour Remastered (W3b): each value is given to Miles only when it is not the one Miles has (bit for bit), so Miles'
		// state is the same as when both are given every frame, without taking Miles' mutex twice a frame.
		const Real o[3] = { m_listenerOrientation.x, m_listenerOrientation.y, m_listenerOrientation.z };
		if (!m_lastListenerOrientationValid || memcmp(o, m_lastListenerOrientation, sizeof(o)) != 0)
		{
			AIL_set_3D_orientation(m_listener, m_listenerOrientation.x, m_listenerOrientation.y, m_listenerOrientation.z, 0, 0, -1);
			memcpy(m_lastListenerOrientation, o, sizeof(o));
			m_lastListenerOrientationValid = true;
		}

		Real x = m_listenerPosition.x;
		Real y = m_listenerPosition.y;
		Real z = m_listenerPosition.z;
		const Real p[3] = { x, y, z };
		if (!m_lastListenerPositionValid || memcmp(p, m_lastListenerPosition, sizeof(p)) != 0)
		{
			AIL_set_3D_position( m_listener, x, y, z );
			memcpy(m_lastListenerPosition, p, sizeof(p));
			m_lastListenerPositionValid = true;
		}
	}
}

//-------------------------------------------------------------------------------------------------
const Coord3D *OpenALAudioManager::getCurrentPositionFromEvent( AudioEventRTS *event )
{
	if (!event->isPositionalAudio()) {
		return nullptr;
	}

	return event->getCurrentPosition();
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isOnScreen( const Coord3D *pos ) const
{
	static ICoord2D dummy;
	// WorldToScreen will return True if the point is onscreen and false if it is offscreen.
	return TheTacticalView->worldToScreen(pos, &dummy);
}

//-------------------------------------------------------------------------------------------------
Real OpenALAudioManager::getEffectiveVolume(AudioEventRTS *event) const
{
	Real volume = event->getVolume() * event->getVolumeShift();

	switch (event->getAudioEventInfo()->m_soundType)
	{
	case AT_Music:
	{
		volume *= m_musicVolume;
		break;
	}
	case AT_Streaming:
	{
		volume *= m_speechVolume;
		break;
	}
	case AT_SoundEffect:
	{
		if (event->isPositionalAudio())
		{
			// Zero Hour Remastered (sound track): with RemasterZoomedOutAudio on and zoomed out past the classic limit,
			// only half of the game's zoom-out penalty (m_sound3DVolume = zoom volume x script x system 3-D level).
			Real sound3D = m_sound3DVolume;
			const Real zoomVolume = TheAudio->getZoomVolume();
			if (s_zoomK > 1.0f && zoomVolume > 0.0f && zoomVolume < 1.0f)
				sound3D = clamp(0.0f, m_sound3DVolume / zoomVolume * ZhrSound::softenZoomVolume(zoomVolume), 1.0f);
			volume *= sound3D;
			const Coord3D *pos = event->getCurrentPosition();
			if (pos)
			{
				Coord3D distance = m_listenerPosition;
				distance.sub(*pos);
				Real objMinDistance;
				Real objMaxDistance;

				const AudioSettings *audioSettings = TheAudio->getAudioSettings();

				if (event->getAudioEventInfo()->m_type & ST_GLOBAL)
				{
					objMinDistance = audioSettings->m_globalMinRange;
					objMaxDistance = audioSettings->m_globalMaxRange;
				}
				else
				{
					objMinDistance = event->getAudioEventInfo()->m_minDistance;
					objMaxDistance = event->getAudioEventInfo()->m_maxDistance;
				}

				const Real objDistance = distance.length() / s_zoomK;	// Zero Hour Remastered: s_zoomK = 1 unless zoomed-out audio

				if( objDistance >= objMaxDistance )
				{
					volume = 0.0f;
				}
				else if( audioSettings->m_use3DSoundRangeVolumeFade && objDistance > objMinDistance )
				{
					Real attenuation = (objDistance - objMinDistance) / (objMaxDistance - objMinDistance);
					attenuation = pow(attenuation, audioSettings->m_3DSoundRangeVolumeFadeExponent);
					volume *= 1.0f - attenuation;
				}
			}
		}
		else
		{
			volume *= m_soundVolume;
		}
		break;
	}
	}

	return volume;
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::startNextLoop( PlayingAudio *playing )
{
	closeFile(playing->m_file);
	playing->m_file = nullptr;

	if (!playing->isPlaying()) {
		return false;
	}

	if (playing->m_requestStop) {
		return false;
	}

	if (playing->m_audioEventRTS->hasMoreLoops()) {
		// generate a new filename, and test to see whether we can play with it now
		playing->m_audioEventRTS->generateFilename();

		if (playing->m_audioEventRTS->getDelay() > MSEC_PER_LOGICFRAME_REAL) {
			playing->m_rerequestOnNextUpdate = true;
			InterlockedCompareExchange(reinterpret_cast<volatile long*>(&playing->m_status), PS_Stopping, PS_Playing);
			return true;
		}

		if (playing->m_type == PAT_3DSample) {
			playing->m_file = playSample3D(playing->m_audioEventRTS.Peek(), playing->m_3DSample);
			playing->m_last3DPositionValid = false;	// 0 Hour Remastered (W3b): playSample3D gave Miles the position
		} else {
			playing->m_file = playSample(playing->m_audioEventRTS.Peek(), playing->m_sample);
		}

		return playing->m_file != nullptr;
	}
	return false;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::playStream( AudioEventRTS *event, HSTREAM stream )
{
	// Force it to the beginning
	if (event->getAudioEventInfo()->m_soundType == AT_Music) {
		AIL_set_stream_loop_count(stream, INFINITE_LOOP_COUNT);
	}

	AIL_register_stream_callback(stream, setStreamCompleted);
	AIL_start_stream(stream);
	if (event->getAudioEventInfo()->m_soundType == AT_Music) {
		// Need to stop/fade out the old music here.
	}
}

//-------------------------------------------------------------------------------------------------
void *OpenALAudioManager::playSample( AudioEventRTS *event, HSAMPLE sample )
{
	AIL_init_sample(sample);

	// Prep any sort of filtering, etc, here
	AIL_register_EOS_callback(sample, setSampleCompleted);
	initFilters(sample, event);

	// Load the file in
	void *fileBuffer = nullptr;
	fileBuffer = loadFileForRead(event);
	if (fileBuffer) {
		AIL_set_sample_file(sample, fileBuffer, 0);

		// Start playback
		AIL_start_sample(sample);
	}

	return fileBuffer;
}

//-------------------------------------------------------------------------------------------------
void *OpenALAudioManager::playSample3D( AudioEventRTS *event, H3DSAMPLE sample3D )
{
	const Coord3D *pos = getCurrentPositionFromEvent(event);
	if (pos) {
		// Load the file in
		void *fileBuffer = loadFileForRead(event);
		if (fileBuffer) {
			AIL_set_3D_sample_file(sample3D, fileBuffer);

			// Prep any sort of filtering, etc, here
			AIL_register_3D_EOS_callback(sample3D, set3DSampleCompleted);

			// Set the position values of the sample here
			if (event->getAudioEventInfo()->m_type & ST_GLOBAL) {
				AIL_set_3D_sample_distances(sample3D, TheAudio->getAudioSettings()->m_globalMinRange, TheAudio->getAudioSettings()->m_globalMaxRange );
			} else {
				AIL_set_3D_sample_distances(sample3D, event->getAudioEventInfo()->m_minDistance, event->getAudioEventInfo()->m_maxDistance );
			}

			// Set the position of the sample here
			Real x, y, z;
			zhrZoomPosition(m_listenerPosition, *pos, x, y, z);	// Zero Hour Remastered: = *pos unless zoomed-out audio
			AIL_set_3D_position( sample3D, x, y, z );
			initFilters3D(sample3D, event, pos);

			// Start playback
			AIL_start_3D_sample(sample3D);
		}
		return fileBuffer;
	}

	return nullptr;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::buildProviderList()
{
   HPROENUM next = HPROENUM_FIRST;

	 char *name;
	 UnsignedInt index = 0;
	 while (index < MAXPROVIDERS && AIL_enumerate_3D_providers(&next, &m_provider3D[index].id, &name)) {
		 m_provider3D[index].name.set(name);	// set it to the AsciiString
		 ++index;
	 }

	 m_providerCount = index;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::createListener()
{
	if (!(isOn(AudioAffect_Sound3D) && isValidProvider())) {
		return;
	}

	m_listener = AIL_open_3D_listener(m_provider3D[m_selectedProvider].id);
	m_lastListenerOrientationValid = false;	// 0 Hour Remastered (W3b): a new listener has nothing given yet
	m_lastListenerPositionValid = false;
	// initial listener position will be (0, 0, 0)
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::initDelayFilter()
{
	if (m_delayFilter != nullptr) {
		return;
	}

	char* filterName;
	HPROENUM enumFLTs = HPROENUM_FIRST;
	HPROVIDER currentProvider;

	while (AIL_enumerate_filters(&enumFLTs, &currentProvider, &filterName )) {
		if (strcmp(filterName,"Mono Delay Filter") == 0) {
			m_delayFilter = currentProvider;
			break;
		}
	}
}

//-------------------------------------------------------------------------------------------------
Bool OpenALAudioManager::isValidProvider()
{
	return (m_selectedProvider < m_providerCount);
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::initSamplePools()
{
	if (!(isOn(AudioAffect_Sound3D) && isValidProvider())) {
		return;
	}

	m_availableSamples.reserve(getAudioSettings()->m_sampleCount2D);
	// Zero Hour Remastered (sound track): more 3-D voices with RemasterAudioLimiter on (s_moreVoices); classic count off.
	const Int count3D = s_moreVoices ? ZhrSound::moreVoices3D(getAudioSettings()->m_sampleCount3D) : getAudioSettings()->m_sampleCount3D;
	m_available3DSamples.reserve(count3D);

	int i = 0;
	for (i = 0; i < getAudioSettings()->m_sampleCount2D; ++i) {
		HSAMPLE sample = AIL_allocate_sample_handle(m_digitalHandle);
		DEBUG_ASSERTCRASH(sample, ("Couldn't get %d 2D samples", i + 1));
		if (sample) {
			AIL_init_sample(sample);
			AIL_set_sample_user_data(sample, 0, (void *)(intptr_t)(i + 1));
			m_availableSamples.push_back(sample);
			++m_num2DSamples;
		}
	}

	for (i = 0; i < count3D; ++i) {
		H3DSAMPLE sample = AIL_allocate_3D_sample_handle(m_provider3D[m_selectedProvider].id);
		DEBUG_ASSERTCRASH(sample, ("Couldn't get %d 3D samples", i + 1));
		if (sample) {
			AIL_set_3D_user_data(sample, 0, (void *)(intptr_t)(i + 1));
			m_available3DSamples.push_back(sample);
			++m_num3DSamples;
		}
	}

	// Streams are basically free, so we can just allocate the appropriate number
	m_numStreams = getAudioSettings()->m_streamCount;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::processRequest( AudioRequest *req )
{
	switch (req->m_request)
	{
		case AR_Play:
		{
			playAudioEvent(req);
			break;
		}
		case AR_Pause:
		{
			pauseAudioEvent(req->m_handleToInteractOn);
			break;
		}
		case AR_Stop:
		{
			stopAudioEvent(req->m_handleToInteractOn);
			break;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void *OpenALAudioManager::getHandleForBink()
{
	if (m_binkHandle == nullptr) {
		PlayingAudio *playing = allocatePlayingAudio();
		playing->m_audioEventRTS.Assign_No_Add_Ref(newInstance(DynamicAudioEventRTS)("BinkHandle"));
		getInfoForAudioEvent(playing->m_audioEventRTS.Peek());
		playing->m_sample = getAvailable2DSample(playing->m_audioEventRTS.Peek());
		playing->m_type = PAT_Sample;

		if (!playing->m_sample) {
			stopPlayingAudio(playing);
			releasePlayingAudio(playing);
			return nullptr;
		}

		m_binkHandle = playing;
	}

	AILLPDIRECTSOUND lpDS;
	AIL_get_DirectSound_info(m_binkHandle->m_sample, &lpDS, nullptr);
	return lpDS;
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::releaseHandleForBink()
{
	if (m_binkHandle) {
		stopPlayingAudio(m_binkHandle);
		releasePlayingAudio(m_binkHandle);
		m_binkHandle = nullptr;
	}
}

//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::friend_forcePlayAudioEventRTS(const AudioEventRTS* eventToPlay)
{
	if (!eventToPlay->getAudioEventInfo()) {
		getInfoForAudioEvent(eventToPlay);
		if (!eventToPlay->getAudioEventInfo()) {
			DEBUG_CRASH(("No info for forced audio event '%s'", eventToPlay->getEventName().str()));
			return;
		}
	}

	switch (eventToPlay->getAudioEventInfo()->m_soundType)
	{
		case AT_Music:
			if (!isOn(AudioAffect_Music))
				return;
			break;
		case AT_SoundEffect:
			if (!isOn(AudioAffect_Sound) || !isOn(AudioAffect_Sound3D))
				return;
			break;
		case AT_Streaming:
			if (!isOn(AudioAffect_Speech))
				return;
			break;
	}

	AudioEventRTS event = *eventToPlay;

	event.generateFilename();
	event.generatePlayInfo();

	std::list<std::pair<AsciiString, Real>/**/>::iterator it;
	for (it = m_adjustedVolumes.begin(); it != m_adjustedVolumes.end(); ++it) {
		if (it->first == event.getEventName()) {
			event.setVolume(it->second);
			break;
		}
	}

	AsciiString fileToPlay = event.getFilename();
	HAUDIO haud = AIL_quick_load_and_play(fileToPlay.str(), 1, 0);

	// Even though the event type is not Speech, this is used only for mission briefings, so use the
	// speech slider to adjust the volume.
	// Get the volume from the event, and pass 0.5 to play the audio in the middle. (0.0 is full left, 1.0 is full right)
	AIL_quick_set_volume(haud, event.getVolume() * getVolume(AudioAffect_Speech), 0.5);
	m_audioForcePlayed.push_back(haud);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void AILCALLBACK setSampleCompleted( HSAMPLE sampleCompleted )
{
	TheAudio->notifyOfAudioCompletion((uintptr_t) sampleCompleted, PAT_Sample);
}

//-------------------------------------------------------------------------------------------------
void AILCALLBACK set3DSampleCompleted( H3DSAMPLE sample3DCompleted )
{
	TheAudio->notifyOfAudioCompletion((uintptr_t) sample3DCompleted, PAT_3DSample);
}

//-------------------------------------------------------------------------------------------------
void AILCALLBACK setStreamCompleted( HSTREAM streamCompleted )
{
	TheAudio->notifyOfAudioCompletion((uintptr_t) streamCompleted, PAT_Stream);
}

//-------------------------------------------------------------------------------------------------
U32 AILCALLBACK streamingFileOpen(char const *fileName, void **file_handle)
{
	// 0 Hour Remastered (OpenAL): the shim keeps the handle as a pointer, so this works in 64-bit builds too.
	(*file_handle) = (void *) TheFileSystem->openFile(fileName, File::READ | File::STREAMING);
	return ((*file_handle) != nullptr);
}

//-------------------------------------------------------------------------------------------------
void AILCALLBACK streamingFileClose(void *fileHandle)
{
	((File*) fileHandle)->close();
}

//-------------------------------------------------------------------------------------------------
S32 AILCALLBACK streamingFileSeek(void *fileHandle, S32 offset, U32 type)
{
	return ((File*) fileHandle)->seek(offset, (File::seekMode) type);
}

//-------------------------------------------------------------------------------------------------
U32 AILCALLBACK streamingFileRead(void *file_handle, void *buffer, U32 bytes)
{
	return ((File*) file_handle)->read(buffer, bytes);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
AudioFileCache::AudioFileCache() : m_maxSize(0), m_currentlyUsedSize(0), m_mutexName("AudioFileCacheMutex")
{
	m_mutex = CreateMutex(nullptr, FALSE, m_mutexName);
}

//-------------------------------------------------------------------------------------------------
AudioFileCache::~AudioFileCache()
{
	{
		ScopedMutex mut(m_mutex);

		// Free all the samples that are open.
		OpenFilesHashIt it;
		for ( it = m_openFiles.begin(); it != m_openFiles.end(); ++it ) {
			if (it->second.m_openCount > 0) {
				DEBUG_CRASH(("Sample '%s' is still playing, and we're trying to quit.", it->second.m_eventInfo->m_audioName.str()));
			}

			releaseOpenAudioFile(&it->second);
			// Don't erase it from the map, cause it makes this whole process way more complicated, and
			// we're about to go away anyways.
		}
	}

	CloseHandle(m_mutex);
}

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered (smoothness checks): how long first-time sound loads hold up the game. A sound is read and
// unpacked the first time it plays; this times that work and writes the slow ones (2 ms or more: first 12) and a
// running total (every 64 loads) to the release log, so a "sound loading stall" can be seen or ruled out from a log.
// Timing only: what is loaded and when is unchanged.
namespace
{
	struct RemasterSoundLoadTimer
	{
		LARGE_INTEGER m_start;
		const AsciiString &m_name;
		RemasterSoundLoadTimer(const AsciiString &name) : m_name(name) { QueryPerformanceCounter(&m_start); }
		~RemasterSoundLoadTimer()
		{
			static unsigned s_loads = 0, s_slow = 0;
			static double s_totalMs = 0.0, s_longestMs = 0.0;
			LARGE_INTEGER now, freq;
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&freq);
			const double ms = (double)(now.QuadPart - m_start.QuadPart) * 1000.0 / (double)freq.QuadPart;
			++s_loads;
			s_totalMs += ms;
			W3DRemaster_NoteLoadStall(ms);
			if (ms > s_longestMs)
				s_longestMs = ms;
			if (ms >= 2.0 && s_slow++ < 12)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSoundLoad: slow first load %.1f ms: %s", ms, m_name.str());
			if ((s_loads % 64) == 0)
				NetworkLog(ELogVerbosity::LOG_RELEASE, "RemasterSoundLoad: %u sounds loaded so far, %.1f ms in total, longest %.1f ms, %u of 2 ms or more",
					s_loads, s_totalMs, s_longestMs, s_slow);
		}
	};
}

void *AudioFileCache::openFile( AudioEventRTS *eventToOpenFrom )
{
	// Protect the entire openFile function
	ScopedMutex mut(m_mutex);

	AsciiString strToFind;
	switch (eventToOpenFrom->getNextPlayPortion())
	{
		case PP_Attack:
			strToFind = eventToOpenFrom->getAttackFilename();
			break;
		case PP_Sound:
			strToFind = eventToOpenFrom->getFilename();
			break;
		case PP_Decay:
			strToFind = eventToOpenFrom->getDecayFilename();
			break;
		case PP_Done:
			return nullptr;
	}

	OpenFilesHash::iterator it;
	it = m_openFiles.find(strToFind);

	if (it != m_openFiles.end()) {
		++it->second.m_openCount;
		return it->second.m_file;
	}

	// Couldn't find the file, so actually open it.
	RemasterSoundLoadTimer remasterSoundLoadTimer(strToFind);
	File *file = TheFileSystem->openFile(strToFind.str());
	if (!file) {
		DEBUG_ASSERTLOG(strToFind.isEmpty(), ("Missing Audio File: '%s'", strToFind.str()));
		return nullptr;
	}

	UnsignedInt fileSize = file->size();
	char* buffer = file->readEntireAndClose();
	if (buffer == nullptr) {
		return nullptr;
	}

	OpenAudioFile openedAudioFile;
	openedAudioFile.m_eventInfo = eventToOpenFrom->getAudioEventInfo();

	AILSOUNDINFO soundInfo;
	AIL_WAV_info(buffer, fileSize, &soundInfo);	// 0 Hour Remastered (OpenAL): the shim is told the image's size

	if (eventToOpenFrom->isPositionalAudio()) {
		if (soundInfo.channels > 1) {
			DEBUG_CRASH(("Requested Positional Play of audio '%s', but it is in stereo.", strToFind.str()));
			delete [] buffer;
			return nullptr;
		}
	}

	if (soundInfo.format == WAVE_FORMAT_IMA_ADPCM) {
		void *decompressFileBuffer;
		U32 newFileSize;
		AIL_decompress_ADPCM(&soundInfo, &decompressFileBuffer, &newFileSize);
		fileSize = newFileSize;
		openedAudioFile.m_compressed = TRUE;
		delete [] buffer;
		openedAudioFile.m_file = decompressFileBuffer;
		openedAudioFile.m_soundInfo = soundInfo;
		openedAudioFile.m_openCount = 1;
	} else if (soundInfo.format == WAVE_FORMAT_PCM) {
		// 0 Hour Remastered (OpenAL): Miles plays the PCM image in place; the shim copies its samples into a sound
		// object (freed with AIL_mem_free_lock like the ADPCM ones). The size accounted stays the file's size.
		void *soundObject = nullptr;
		AIL_shim_load_PCM(&soundInfo, &soundObject);
		delete [] buffer;
		if (soundObject == nullptr) {
			return nullptr;
		}
		openedAudioFile.m_compressed = TRUE;
		openedAudioFile.m_file = soundObject;
		openedAudioFile.m_soundInfo = soundInfo;
		openedAudioFile.m_openCount = 1;
	} else {
		DEBUG_CRASH(("Unexpected compression type in '%s'", strToFind.str()));
		// prevent leaks
		delete [] buffer;
		return nullptr;
	}

	openedAudioFile.m_fileSize = fileSize;
	m_currentlyUsedSize += openedAudioFile.m_fileSize;
	if (m_currentlyUsedSize > m_maxSize) {
		// We need to free some samples, or we're not going to be able to play this sound.
		if (!freeEnoughSpaceForSample(openedAudioFile)) {
			m_currentlyUsedSize -= openedAudioFile.m_fileSize;
			releaseOpenAudioFile(&openedAudioFile);
			return nullptr;
		}
	}

	m_openFiles[strToFind] = openedAudioFile;
	return openedAudioFile.m_file;
}

//-------------------------------------------------------------------------------------------------
void AudioFileCache::closeFile( void *fileToClose )
{
	if (!fileToClose) {
		return;
	}

	// Protect the entire closeFile function
	ScopedMutex mut(m_mutex);

	OpenFilesHash::iterator it;
	for ( it = m_openFiles.begin(); it != m_openFiles.end(); ++it ) {
		if ( it->second.m_file == fileToClose ) {
			--it->second.m_openCount;
			return;
		}
	}
}

//-------------------------------------------------------------------------------------------------
void AudioFileCache::setMaxSize( UnsignedInt size )
{
	// Protect the function, in case we're trying to use this value elsewhere.
	ScopedMutex mut(m_mutex);

	m_maxSize = size;
}

//-------------------------------------------------------------------------------------------------
void AudioFileCache::releaseOpenAudioFile( OpenAudioFile *fileToRelease )
{
	if (fileToRelease->m_openCount > 0) {
		// This thing needs to be terminated IMMEDIATELY.
		TheAudio->closeAnySamplesUsingFile(fileToRelease->m_file);
	}

	if (fileToRelease->m_file) {
		if (fileToRelease->m_compressed) {
			// Files read in via AIL_decompress_ADPCM must be freed with AIL_mem_free_lock.
			AIL_mem_free_lock(fileToRelease->m_file);
		} else {
			// Otherwise, we read it, we own it, blow it away.
			delete [] fileToRelease->m_file;
		}
		fileToRelease->m_file = nullptr;
		fileToRelease->m_eventInfo = nullptr;
	}
}

//-------------------------------------------------------------------------------------------------
Bool AudioFileCache::freeEnoughSpaceForSample(const OpenAudioFile& sampleThatNeedsSpace)
{

	Int spaceRequired = m_currentlyUsedSize - m_maxSize;
	Int runningTotal = 0;

	std::list<AsciiString> filesToClose;
	// First, search for any samples that have ref counts of 0. They are low-hanging fruit, and
	// should be considered immediately.
	OpenFilesHashIt it;
	for (it = m_openFiles.begin(); it != m_openFiles.end(); ++it) {
		if (it->second.m_openCount == 0) {
			// This is said low-hanging fruit.
			filesToClose.push_back(it->first);

			runningTotal += it->second.m_fileSize;

			if (runningTotal >= spaceRequired) {
				break;
			}
		}
	}

	// If we don't have enough space yet, then search through the events who have a count of 1 or more
	// and who are lower priority than this sound.
	// Mical said that at this point, sounds shouldn't care if other sounds are interruptable or not.
	// Kill any files of lower priority necessary to clear our the buffer.
	if (runningTotal < spaceRequired) {
		for (it = m_openFiles.begin(); it != m_openFiles.end(); ++it) {
			if (it->second.m_openCount > 0) {
				if (it->second.m_eventInfo->m_priority < sampleThatNeedsSpace.m_eventInfo->m_priority) {
					filesToClose.push_back(it->first);
					runningTotal += it->second.m_fileSize;

					if (runningTotal >= spaceRequired) {
						break;
					}
				}
			}
		}
	}

	// We weren't able to find enough sounds to truncate. Therefore, this sound is not going to play.
	if (runningTotal < spaceRequired) {
		return FALSE;
	}

	std::list<AsciiString>::iterator ait;
	for (ait = filesToClose.begin(); ait != filesToClose.end(); ++ait) {
		OpenFilesHashIt itToErase = m_openFiles.find(*ait);
		if (itToErase != m_openFiles.end()) {
			releaseOpenAudioFile(&itToErase->second);
			m_currentlyUsedSize -= itToErase->second.m_fileSize;
			m_openFiles.erase(itToErase);
		}
	}

	return TRUE;
}


#if defined(RTS_DEBUG)
//-------------------------------------------------------------------------------------------------
void OpenALAudioManager::dumpAllAssetsUsed()
{
	if (!TheGlobalData->m_preloadReport) {
		return;
	}

	// Dump all the audio assets we've used.
	FILE *logfile=fopen("PreloadedAssets.txt","a+");	//append to log
	if (!logfile)
		return;

	std::list<AsciiString> missingEvents;
	std::list<AsciiString> usedFiles;

	std::list<AsciiString>::iterator lit;

	fprintf(logfile, "\nAudio Asset Report - BEGIN\n");
	{
		SetAsciiStringIt it;
		std::vector<AsciiString>::iterator asIt;
		for (it = m_allEventsLoaded.begin(); it != m_allEventsLoaded.end(); ++it) {
			AsciiString astr = *it;
			AudioEventInfo *aei = findAudioEventInfo(astr);
			if (!aei) {
				missingEvents.push_back(astr);
				continue;
			}

			for (asIt = aei->m_attackSounds.begin(); asIt != aei->m_attackSounds.end(); ++asIt) {
				usedFiles.push_back(*asIt);
			}

			for (asIt = aei->m_sounds.begin(); asIt != aei->m_sounds.end(); ++asIt) {
				usedFiles.push_back(*asIt);
			}

			for (asIt = aei->m_decaySounds.begin(); asIt != aei->m_decaySounds.end(); ++asIt) {
				usedFiles.push_back(*asIt);
			}

			if (!aei->m_filename.isEmpty()) {
				usedFiles.push_back(aei->m_filename);
			}
		}

		fprintf(logfile, "\nEvents Requested that are missing information - BEGIN\n");
		for (lit = missingEvents.begin(); lit != missingEvents.end(); ++lit) {
			fprintf(logfile, "%s\n", (*lit).str());
		}
		fprintf(logfile, "\nEvents Requested that are missing information - END\n");

		fprintf(logfile, "\nFiles Used - BEGIN\n");
		for (lit = usedFiles.begin(); lit != usedFiles.end(); ++lit) {
			fprintf(logfile, "%s\n", (*lit).str());
		}
		fprintf(logfile, "\nFiles Used - END\n");
	}
	fprintf(logfile, "\nAudio Asset Report - END\n");
	fclose(logfile);
	logfile = nullptr;
}
#endif

//-------------------------------------------------------------------------------------------------
// 0 Hour Remastered (OpenAL): back-end selection. Off unless Options.ini has "RemasterAudio = OpenAL" (Phase 8's
// launcher will set it); falls back to Miles if OpenAL32.dll is not next to the exe or lacks an entry point.
//-------------------------------------------------------------------------------------------------
AudioManager *createOpenALAudioManagerIfSelected(Bool dummy)
{
#if !defined(_WIN64)
	OptionPreferences pref;
	OptionPreferences::const_iterator it = pref.find("RemasterAudio");
	if (it == pref.end()) {
		return nullptr;
	}
	AsciiString value = it->second;
	value.trim();
	if (value.compareNoCase("OpenAL") != 0) {
		return nullptr;
	}
#else
	// 0 Hour Remastered (x64): there is no 64-bit Miles, only the silent stub, so the 64-bit build always uses
	// OpenAL Soft (GameData\x64\OpenAL32.dll); without it the game runs silent, as before chunk 3.
#endif
	if (!isOpenALAvailable()) {
		DEBUG_LOG(("RemasterAudio = OpenAL, but OpenAL32.dll could not be loaded; using Miles."));
		return nullptr;
	}
	if (dummy) {
		return NEW OpenALAudioManagerDummy;
	}
	return NEW OpenALAudioManager;
}

} // namespace OpenALAudio
