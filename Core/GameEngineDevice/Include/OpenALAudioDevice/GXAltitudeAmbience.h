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

///////////////////////////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 03/12/2026 (the owner: zoomed out to space, the sound stayed by the ground)
// The air at the eye's height (GameAudio.h GXAudioAltitude), laid over the battle the AudioManager fades and muffles:
//   - 0.15 - 2.5 km   wind
//   - in a cloud      the cloud's hiss; overcast: thunder now and then (0.3 - 20 km)
//   - 1.6 - 50 km     the thin, cold wind over the clouds
//   - 40 km and up    a low drone - space is still otherwise
//   - a nuke          from 1.5 km up its own sound is gone: a late (1.5 s), muffled rumble instead
// The sounds are made here from noise and sines when the device opens (a few ms, ~2.5 MB): no files, the same on every
// platform. Its own six OpenAL sources, outside the game's pools; each frame only their gains move.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include <AL/al.h>

struct GXAudioAltitude;

class GXAltitudeAmbience
{
public:
	GXAltitudeAmbience();		///< makes the sounds and the sources (the device's context must be current)
	~GXAltitudeAmbience();	///< (before the context goes)
	Bool ok() const { return m_ok; }

	/// Every frame. alt null: not the open world - all of it fades out. volume: the game's sound volume, mute included.
	void update(const GXAudioAltitude *alt, Real volume);

	/// A nuke landed (gxAudioDistantBlast; any thread): its rumble is due 1.5 s later, if the eye is high by then.
	static void distantBlast(Real blastRadius);

private:
	enum { LOOP_WIND, LOOP_HIGH, LOOP_CLOUD, LOOP_DRONE, LOOPS };
	enum { SHOT_RUMBLE, SHOT_THUNDER, SHOTS };

	ALuint m_loopBuffer[LOOPS];
	ALuint m_loopSource[LOOPS];
	Real m_loopGain[LOOPS];			///< eased toward the height's
	Bool m_loopPlaying[LOOPS];
	ALuint m_shotBuffer[SHOTS];
	ALuint m_shotSource[SHOTS];
	double m_lastTime;					///< seconds (steady clock)
	double m_nextThunder;				///< seconds; 0: none due
	double m_blastAt;						///< seconds; 0: none due
	Real m_blastStrength;
	unsigned m_rng;
	Bool m_ok;
};

///////////////////////////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 03/12/2026 (the owner: "from up here a blast, and I hear nothing - make it sound like
// a battlefield"): THE BATTLE'S ROAR. Every gun and blast of the open world (GameAudio.h gxAudioBattle) - heard on its own
// or not - feeds three made loops: the crackle of far small arms and machine guns, the booms of far cannon and shells,
// and the low rumble under a big fight. Their loudness is how much is going on and how far (the near ones are heard on
// their own: little of them here), and they come from where the fighting is (its weighted middle, eased). Quiet, they
// stop. Made from noise when the device opens (~3 MB, a few ms); three sources of its own; each frame gains and positions.
///////////////////////////////////////////////////////////////////////////////////////////////////
struct Coord3D;

class GXBattleAmbience
{
public:
	GXBattleAmbience();		///< the device's context must be current
	~GXBattleAmbience();
	Bool ok() const { return m_ok; }

	/// Every frame. listener: the microphone (world units); alt null: not the open world - it fades out; volume: the game's
	/// sound volume; worldGain: the height's share of the world's sounds (AudioManager::gxWorldGain)
	void update(const Coord3D &listener, const GXAudioAltitude *alt, Real volume, Real worldGain);

	/// gxAudioBattle (the game thread)
	static void report(const Coord3D *at, Int kind, Real metres);

private:
	enum { LAYER_SMALLARMS, LAYER_HEAVY, LAYER_RUMBLE, LAYERS };
	ALuint m_buffer[LAYERS];
	ALuint m_source[LAYERS];
	Real m_gain[LAYERS];
	Bool m_playing[LAYERS];
	Real m_gun;					///< how much small arms fire there is (eased)
	Real m_blast;				///< how much heavy fire there is (eased)
	Real m_atX, m_atY;		///< where the fighting is (world units, eased); m_atW: how sure
	Real m_atW;
	double m_lastTime;
	Bool m_ok;
};
