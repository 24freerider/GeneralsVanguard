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

//----------------------------------------------------------------------------
//
//                       Westwood Studios Pacific.
//
//                       Confidential Information
//                Copyright (C) 2001 - All Rights Reserved
//
//----------------------------------------------------------------------------
//
// Project:    RTS 3
//
// File name:  Common/GameAudio.h
//
// Created:    5/01/01
//
//----------------------------------------------------------------------------

#pragma once

// Includes
#include "Lib/BaseType.h"
#include "Common/STLTypedefs.h"
#include "Common/SubsystemInterface.h"


// Forward Declarations

class AsciiString;
class AudioEventRTS;
class DebugDisplayInterface;
class Drawable;
class MusicManager;
class Object;
class SoundManager;


enum AudioAffect CPP_11(: Int);
enum AudioType CPP_11(: Int);

struct AudioEventInfo;
struct AudioRequest;
struct AudioSettings;
struct MiscAudio;

typedef std::hash_map<AsciiString, AudioEventInfo*, rts::hash<AsciiString>, rts::equal_to<AsciiString>/**/> AudioEventInfoHash;
typedef AudioEventInfoHash::iterator AudioEventInfoHashIt;
typedef UnsignedInt AudioHandle;


// Defines
enum
{
	PROVIDER_ERROR = 0xFFFFFFFF
};

// Class AudioManager
/**
	The life of audio.

	When audio is requested to play, it is done so in the following manner:
	1) An AudioEventRTS is created on the stack.
	2) Its guts are copied from elsewhere (for instance, a ThingTemplate, or MiscAudio).
	3) It is added to TheAudio via TheAudio->addAudioEvent(...)

	The return value from addAudioEvent can be saved in case the sound needs to loop and/or be
	terminated at some point.

	To reomve a playing sound, the call TheAudio->removeAudioEvent(...) is used. This will search
	the list of currently playing audio for the specified handle, and kill the attached sound. It
	will play a decay sound, if one is specified.

	The important functions of TheAudio, are therefore
		GameAudio::addAudioEvent()
		GameAudio::removeAudioEvent()
	All other functions exist to support these two basic requirements.

	In addition to the fundamental requirements, the audio has a fairly complicated sound management
	scheme. If all units were always allowed to sound off, the sound engine would be overwhelmed and
	would sound awful. Therefore, when an audio event is requested, it goes through a series of
	checks to determine if it is near enough to the camera, if it should be heard based on shroud,
	local player affiliation, etc. (The entire list of checks is contained in shouldPlayLocally()).

	In addition, the world and unit audio are never allowed to exceed their footprint, as specified
	in the audio settings INI file. In order to accommodate this, the audio uses an audio cache. The
	audio cache will attempt to load a sample, assuming there is enough room. If there is not enough
	room, then it goes through and finds any samples that are lower priority, and kills them until
	enough room is present for the sample. If it cannot free enough room, nothing happens to the
	cache.

	Although the audio is multithreaded, most of the operations are performed such that the worst
	case scenario for thread miscommunication is that the main thread misses an event for one frame.
	One specific case of this is the status of playing audio. Because audio is playing
	asynchronously, it can complete at any time. When most audio completes, it sets a flag on the
	event noting that it has completed. During the next update (from the main thread), anything with
	that flag set is moved to the stopped list, and then is cleaned up. (Basically, the audio uses
	a push model for its multithreadedness, which doesn't require thread safety such as mutexes or
	semaphores).

	All in all, the best way to learn how the audio works is to track the lifetime of an event
	through the system. This will give a better understanding than all the documentation I could
	write.

	-jkmcd
	-December 2002
*/

// GeneralsX @feature ZeroHourEarth 03/12/2026 (the owner: zoomed out to space, the sound stayed by the ground): the sound
// of height. The open world fills it in (GXHorizon::audioAltitude); the battle fades and muffles as the eye rises, and the
// audio device lays the air over it (OpenALAudioDevice/GXAltitudeAmbience). Skirmish and multiplayer never set it.
struct GXAudioAltitude
{
	Real metres;		///< the eye over the ground
	Real inCloud;		///< 0..1: how deep the eye is in a cloud of the deck
	Int cover;			///< the deck: 0 clear, 1 few, 2 scattered, 3 overcast
	Real unitsPerMetre;	///< the world's scale (the battle's distances in metres)
};
/// FALSE (or not set): not the open world - the sound is the game's own. ZHE_ALTAUDIO=0: never asked.
extern Bool (*gxAudioAltitude)(GXAudioAltitude *out);
/// A nuke landed (GXWorldStream): from high up it is heard late and muffled (the audio device's; null without one)
extern void (*gxAudioDistantBlast)(Real blastRadius);

// GeneralsX @feature ZeroHourEarth 03/12/2026 (the owner: "from up here a blast, and I hear nothing - make it a battlefield",
// then "every unit at once, as loud as it is far from the camera"): THE SOUND OF THE BATTLE. In the open world the
// microphone is the camera, and a world sound is as loud as it is far from it (gxDistanceGain): a gun heard to 2.5 km, a
// blast to 6 km, the rest about twice its INI range (more as the camera rises); late by the speed of sound and duller
// with distance (the device's air filter); and every gun and blast feeds the battle's far roar (the device's
// GXBattleAmbience). Skirmish and multiplayer: gxAltitude() is null - the game's own ranges and microphone.
enum GXBattleSound { GXBATTLE_NONE = 0, GXBATTLE_GUN = 1, GXBATTLE_BLAST = 2 };
/// A gun or a blast went off at `at`, `metres` from the microphone (the device's; null without one)
extern void (*gxAudioBattle)(const Coord3D *at, Int kind, Real metres);

class AudioManager : public SubsystemInterface
{
	public:
		typedef UnsignedInt MuteAudioReasonInt;

		enum MuteAudioReason CPP_11(: UnsignedInt)
		{
			MuteAudioReason_WindowFocus,

			MuteAudioReason_Count
		};

		static const char *const MuteAudioReasonNames[];

		AudioManager();
		virtual ~AudioManager() override;
#if defined(RTS_DEBUG)
		virtual void audioDebugDisplay(DebugDisplayInterface *dd, void *userData, FILE *fp = nullptr ) = 0;
#endif

		// From SubsystemInterface
		virtual void init() override;
		virtual void postProcessLoad() override;
		virtual void reset() override;
		virtual void update() override;

		// device dependent stop, pause and resume
		virtual void stopAudio( AudioAffect which ) = 0;
		virtual void pauseAudio( AudioAffect which ) = 0;
		virtual void resumeAudio( AudioAffect which ) = 0;
		virtual void pauseAmbient( Bool shouldPause ) = 0;

		void muteAudio( MuteAudioReason reason );
		void unmuteAudio( MuteAudioReason reason );

		// control for AudioEventsRTS
		virtual AudioHandle addAudioEvent( const AudioEventRTS *eventToAdd );	///< Add an audio event (event must be declared in an INI file)
		virtual void removeAudioEvent( AudioHandle audioEvent );	///< Remove an audio event, stop for instance.
		virtual void killAudioEventImmediately( AudioHandle audioEvent ) = 0;

		virtual Bool isValidAudioEvent( const AudioEventRTS *eventToCheck ) const;	///< validate that this piece of audio exists
		virtual Bool isValidAudioEvent( AudioEventRTS *eventToCheck ) const;	///< validate that this piece of audio exists

		// add tracks during INIification
		void addTrackName( const AsciiString& trackName );
		AsciiString nextTrackName(const AsciiString& currentTrack );
		AsciiString prevTrackName(const AsciiString& currentTrack );

		// changing music tracks
		virtual AsciiString nextMusicTrack() = 0;
		virtual AsciiString prevMusicTrack() = 0;
		virtual Bool isMusicPlaying() const = 0;
		virtual Bool hasMusicTrackCompleted( const AsciiString& trackName, Int numberOfTimes ) const = 0;

		virtual void setAudioEventEnabled( AsciiString eventToAffect, Bool enable );
		virtual void setAudioEventVolumeOverride( AsciiString eventToAffect, Real newVolume );
		virtual void removeAudioEvent( AsciiString eventToRemove );
		virtual void removeDisabledEvents();

		// Really meant for internal purposes only, but cannot be protected.
		virtual void getInfoForAudioEvent( const AudioEventRTS *eventToFindAndFill ) const;	// Note: m_eventInfo is Mutable, and so this function will overwrite it if found

		///< Return whether the current audio is playing or not.
		///< NOTE NOTE NOTE !!DO NOT USE THIS IN FOR GAMELOGIC PURPOSES!! NOTE NOTE NOTE
		virtual Bool isCurrentlyPlaying( AudioHandle handle );

		// Device Dependent open and close functions
		virtual void openDevice() = 0;
		virtual void closeDevice() = 0;
		virtual void *getDevice() = 0;

		// Device Dependent notification functions
		virtual void notifyOfAudioCompletion( UnsignedInt audioCompleted, UnsignedInt flags ) = 0;

		// Device Dependent enumerate providers functions. It is okay for there to be only 1 provider (Miles provides a maximum of 64.
		virtual UnsignedInt getProviderCount() const = 0;
		virtual AsciiString getProviderName( UnsignedInt providerNum ) const = 0;
		virtual UnsignedInt getProviderIndex( AsciiString providerName ) const = 0;
		virtual void selectProvider( UnsignedInt providerNdx ) = 0;
		virtual void unselectProvider() = 0;
		virtual UnsignedInt getSelectedProvider() const = 0;
		virtual void setSpeakerType( UnsignedInt speakerType ) = 0;
		virtual UnsignedInt getSpeakerType() = 0;

		virtual UnsignedInt translateSpeakerTypeToUnsignedInt( const AsciiString& speakerType );
		virtual AsciiString translateUnsignedIntToSpeakerType( UnsignedInt speakerType );

		// Device Dependent calls to get the number of channels for each type of audio (2-D, 3-D, Streams)
		virtual UnsignedInt getNum2DSamples() const = 0;
		virtual UnsignedInt getNum3DSamples() const = 0;
		virtual UnsignedInt getNumStreams() const = 0;
		virtual UnsignedInt getNumAvailable2DSamples() const = 0;
		virtual UnsignedInt getNumAvailable3DSamples() const = 0;

		// Device Dependent calls to determine sound prioritization info
		virtual Bool doesViolateLimit( AudioEventRTS *event ) const = 0;
		virtual Bool isPlayingLowerPriority( AudioEventRTS *event ) const = 0;
		virtual Bool isPlayingAlready( AudioEventRTS *event ) const = 0;
		virtual Bool isObjectPlayingVoice( UnsignedInt objID ) const = 0;

		virtual void adjustVolumeOfPlayingAudio(AsciiString eventName, Real newVolume) = 0;
		virtual void removePlayingAudio( AsciiString eventName ) = 0;
		virtual void removeAllDisabledAudio() = 0;

		// Is the audio device on? We can skip a lot of audio processing if not.
		virtual Bool isOn( AudioAffect whichToGet ) const;
		virtual void setOn( Bool turnOn, AudioAffect whichToAffect );

		// Set and get the device Volume
		virtual void setVolume( Real volume, AudioAffect whichToAffect );
		virtual Real getVolume( AudioAffect whichToGet );

		// To get a more 3-D feeling from the universe, we adjust the volume of the 3-D samples based
		// on zoom.
		virtual void set3DVolumeAdjustment( Real volumeAdjustment );

    virtual Bool has3DSensitiveStreamsPlaying() const = 0;

 		virtual void *getHandleForBink() = 0;
 		virtual void releaseHandleForBink() = 0;

		// this function will play an audio event rts by loading it into memory. It should not be used
		// by anything except for the load screens.
		virtual void friend_forcePlayAudioEventRTS(const AudioEventRTS* eventToPlay) = 0;

		// Update Listener position information
		virtual void setListenerPosition( const Coord3D *newListenerPos, const Coord3D *newListenerOrientation );
		virtual const Coord3D *getListenerPosition() const;

		virtual AudioRequest *allocateAudioRequest( Bool useAudioEvent );
		virtual void releaseAudioRequest( AudioRequest *requestToRelease );
		virtual void appendAudioRequest( AudioRequest *m_request );
		virtual void processRequestList();

		virtual AudioEventInfo *newAudioEventInfo( AsciiString newEventName );
    virtual void addAudioEventInfo( AudioEventInfo * newEventInfo );
		virtual AudioEventInfo *findAudioEventInfo( AsciiString eventName ) const;

		const AudioSettings *getAudioSettings() const;
		const MiscAudio *getMiscAudio() const;

		// This function should only be called by AudioManager, MusicManager and SoundManager
		virtual void releaseAudioEventRTS( AudioEventRTS *&eventToRelease );

		// For INI
		AudioSettings *friend_getAudioSettings();
		MiscAudio *friend_getMiscAudio();
		const FieldParse *getFieldParseTable() const;

		const AudioEventRTS *getValidSilentAudioEvent() const { return m_silentAudioEvent; }

		virtual void setHardwareAccelerated(Bool accel) { m_hardwareAccel = accel; }
		virtual Bool getHardwareAccelerated() { return m_hardwareAccel; }

		virtual void setSpeakerSurround(Bool surround) { m_surroundSpeakers = surround; }
		virtual Bool getSpeakerSurround() { return m_surroundSpeakers; }

		virtual void refreshCachedVariables();

		virtual void setPreferredProvider(AsciiString providerNdx) = 0;
		virtual void setPreferredSpeaker(AsciiString speakerType) = 0;

		// For Scripting
		virtual Real getAudioLengthMS( const AudioEventRTS *event );
		virtual Real getFileLengthMS( AsciiString strToLoad ) const = 0;

		// For the file cache to know when to remove files.
		virtual void closeAnySamplesUsingFile( const void *fileToClose ) = 0;

		virtual Bool isMusicAlreadyLoaded() const;

		Bool getDisallowSpeech() const { return m_disallowSpeech; }
		void setDisallowSpeech( Bool disallowSpeech ) { m_disallowSpeech = disallowSpeech; }

		// For Worldbuilder, to build lists from which to select
		virtual void findAllAudioEventsOfType( AudioType audioType, std::vector<AudioEventInfo*>& allEvents );
    virtual const AudioEventInfoHash & getAllAudioEvents() const { return m_allAudioEventInfo; }
		/// GeneralsX: a map.ini block is about to parse into eventInfo (created: it did not exist before); undoOverrideLoads() undoes it
		void noteOverrideLoad( AudioEventInfo *eventInfo, Bool created );
		/// GeneralsX: put every event back as before the map.ini; a device's reset() calls it once all audio has stopped
		void undoOverrideLoads();
		/// GeneralsX: a map.ini AudioSettings block is about to write the settings; undoOverrideLoads() puts them back
		void keepAudioSettingsForOverrideLoad();
		/// GeneralsX: an info outside the table that a sound plays from (the score screen's copy of its track); freed in the
		/// destructor, since the sample cache keeps the info of the event that first opened a file (OpenAudioFile::m_eventInfo)
		void keepUntilShutdown( AudioEventInfo *eventInfo ) { m_keptUntilShutdown.push_back(eventInfo); }

		Real getZoomVolume() const { return m_zoomVolume; }
		/// GeneralsX @feature ZeroHourEarth 03/12/2026: this frame's height of the eye (null: not the open world)
		const GXAudioAltitude *gxAltitude() const { return m_gxAltHave ? &m_gxAlt : nullptr; }
		/// how muffled the world's 3D sounds are by height: 0 not at all .. 1 most (the device's lowpass)
		Real gxWorldMuffle() const { return m_gxMuffle; }
		/// the height's share of the 3D volume (1 by the ground; never 0: a device's m_minVolume cull divides it out, so the
		/// height quietens sounds but never releases them - a released looping ambient would be asked for again every frame)
		Real gxWorldGain() const { return m_gxWorldGain; }
		/// what kind of battle sound an event is (GXBattleSound), from its name, kept on the info; NONE for anything not a
		/// one-shot world sound effect
		static Int gxBattleKind(const AudioEventInfo *info);
		/// how far (world units) the event is heard here; 0: by its INI range (not the open world; global, UI, voice, music)
		Real gxFarthest(const AudioEventInfo *info) const;
		/// its loudness `units` from the microphone, 0..1 (only where gxFarthest is not 0): whole to its INI min range, then
		/// 1 / (1 + d / R) - R a blast's 500 m, a gun's 200 m, the rest 80 m - faded to nothing over the last 30% of its reach
		Real gxDistanceGain(const AudioEventInfo *info, Real units) const;

		// GeneralsX: Extra attenuation for shell map world SFX only.
		// Returns 1.0 unless we are in the shell game AND the event is an AT_SoundEffect marked
		// ST_WORLD and not ST_GLOBAL, ST_VOICE or ST_UI - those three are separate bits that ST_WORLD
		// does not imply - so menu music, streamed dialog, speech and UI gadget sounds are never
		// touched. Folded into each live backend's getEffectiveVolume(), which in this tree is the
		// single place gain is computed. Note both backends also feed that same function to their
		// m_minVolume cull, which RELEASES a sound rather than lowering it - so the cull asks for the
		// volume without this scale, via applyShellMapScale=FALSE.
		Real getShellMapSoundVolumeScale( const AudioEventRTS *event ) const;
	protected:

		// Is the currently selected provider actually HW accelerated?
		virtual Bool isCurrentProviderHardwareAccelerated();

		// Is the currently selected speaker type Surround sound?
		virtual Bool isCurrentSpeakerTypeSurroundSound();

		// Should this piece of audio play on the local machine?
		virtual Bool shouldPlayLocally(const AudioEventRTS *audioEvent);

		// Set the Listening position for the device
		virtual void setDeviceListenerPosition() = 0;

		// For tracking purposes
		virtual AudioHandle allocateNewHandle();

    // Remove all AudioEventInfo's with the m_isLevelSpecific flag
    virtual void removeLevelSpecificAudioEventInfos();

    void removeAllAudioRequests();

	protected:
		AudioSettings *m_audioSettings;
		MiscAudio *m_miscAudio;
		MusicManager *m_music;
		SoundManager *m_sound;
		Coord3D m_listenerPosition;
		Coord3D m_listenerOrientation;
		std::list<AudioRequest*> m_audioRequests;
		std::vector<AsciiString> m_musicTracks;

		AudioEventInfoHash m_allAudioEventInfo;
		// GeneralsX: what a map.ini (INI_LOAD_CREATE_OVERRIDES) did to the events, undone by undoOverrideLoads()
		std::vector< std::pair<AudioEventInfo*, AudioEventInfo*> > m_overrideBackups;	///< (live, pristine copy)
		std::vector<AudioEventInfo*> m_overrideAdded;		///< events a map.ini created (still listed)
		std::vector<AudioEventInfo*> m_overrideRetired;	///< created events undoOverrideLoads() took out; freed only in the destructor
		Int m_overrideTrackCount;		///< m_musicTracks.size() before a map.ini's first block, or -1
		AudioSettings *m_overrideAudioSettings;	///< the settings before a map.ini's first AudioSettings block, or null
		std::vector<AudioEventInfo*> m_keptUntilShutdown;	///< see keepUntilShutdown()
		AudioHandle theAudioHandlePool;
		std::list<std::pair<AsciiString, Real>/**/> m_adjustedVolumes;

		Real m_musicVolume;
		Real m_soundVolume;
		Real m_sound3DVolume;
		Real m_speechVolume;

		Real m_scriptMusicVolume;
		Real m_scriptSoundVolume;
		Real m_scriptSound3DVolume;
		Real m_scriptSpeechVolume;

		Real m_systemMusicVolume;
		Real m_systemSoundVolume;
		Real m_systemSound3DVolume;
		Real m_systemSpeechVolume;
		Real m_zoomVolume;
		GXAudioAltitude m_gxAlt = { 0.0f, 0.0f, 0, 4.0f };	///< GeneralsX @feature ZeroHourEarth: see gxAltitude()
		Bool m_gxAltHave = FALSE;
		Real m_gxMuffle = 0.0f;
		Real m_gxWorldGain = 1.0f;


		AudioEventRTS *m_silentAudioEvent;

		enum
		{
			VOLUME_TYPE_MUSIC,
			VOLUME_TYPE_SOUND,
			VOLUME_TYPE_SOUND3D,
			VOLUME_TYPE_SPEECH,
			NUM_VOLUME_TYPES
		};
		/// Recompute the four live volumes from script x system x zoom x the mute factor.
		/// The single place a live volume is derived; see the definition for why mute is a factor
		/// and no longer a destructive snapshot.
		void applyVolumes( void );

		// GeneralsX: RETIRED. This held muteAudio's snapshot of the system
		// volumes, which unmuteAudio replayed - losing any change made while muted, and restoring
		// zeros when a snapshot was taken over an already-muted state. Mute is a factor now and
		// nothing is stored. Left declared so the class layout note stays findable in history;
		// remove on the next pass that touches this struct.
		Real *m_savedValues;
		MuteAudioReasonInt m_muteReasonBits;

		// Group of 8
		Bool m_speechOn						: 1;
		Bool m_soundOn						: 1;
		Bool m_sound3DOn					: 1;
		Bool m_musicOn						: 1;
		Bool m_volumeHasChanged		: 1;
		Bool m_hardwareAccel			: 1;
		Bool m_surroundSpeakers		: 1;
		Bool m_disallowSpeech			: 1;
};

extern AudioManager *TheAudio;
