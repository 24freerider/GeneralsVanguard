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

// FILE: GXAltitudeAmbience.cpp ///////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 03/12/2026 The air at the eye's height (GXAltitudeAmbience.h).
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "OpenALAudioDevice/GXAltitudeAmbience.h"
#include "Common/GameAudio.h"		// GXAudioAltitude

#include <AL/alext.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <vector>

namespace
{
const int kRate = 22050;
const float kTwoPi = 6.28318530718f;

// a nuke's rumble asked for (any thread: the game logic's callback); taken by update()
std::atomic<int> s_blastsAsked(0);
std::atomic<float> s_blastRadius(0.0f);

struct Noise
{
	unsigned s;
	explicit Noise(unsigned seed) : s(seed ? seed : 1u) {}
	float next()		///< white, -1..1
	{
		s ^= s << 13; s ^= s >> 17; s ^= s << 5;
		return (float)(s & 0xFFFFFFu) / 8388607.5f - 1.0f;
	}
	float range(float a, float b) { return a + (b - a) * (next() * 0.5f + 0.5f); }
};

/// one pole low pass
struct LowPass
{
	float a, y = 0.0f;
	explicit LowPass(float hz) : a(1.0f - expf(-kTwoPi * hz / (float)kRate)) {}
	float run(float x) { y += a * (x - y); return y; }
};

/// state variable band pass (Chamberlin), its centre moved each sample (well under kRate / 6)
struct BandPass
{
	float low = 0.0f, band = 0.0f;
	float run(float x, float hz, float q)
	{
		const float f = 2.0f * sinf(3.14159265f * hz / (float)kRate);
		low += f * band;
		const float high = x - low - band / q;
		band += f * high;
		return band;
	}
};

/// a slow random swell between lo and hi, a new aim every ~1.5 - 3.5 s, eased by a cosine
struct Gust
{
	Noise &n;
	float lo, hi, from, to;
	int at = 0, len = 1;
	Gust(Noise &noise, float l, float h) : n(noise), lo(l), hi(h), from(noise.range(l, h)), to(noise.range(l, h)) {}
	float run(float pace)
	{
		if (at >= len) { from = to; to = n.range(lo, hi); at = 0; len = (int)(n.range(1.5f, 3.5f) * pace * (float)kRate); }
		const float t = (float)at++ / (float)len;
		return from + (to - from) * (0.5f - 0.5f * cosf(3.14159265f * t));
	}
};

/// a loop of N samples from N + fade made ones: the tail fades into the head, so the seam does not click
std::vector<float> loopOf(const std::vector<float> &made, int n)
{
	const int fade = (int)made.size() - n;
	std::vector<float> out(made.begin(), made.begin() + n);
	for (int i = 0; i < fade; ++i) {
		const float t = (float)i / (float)fade;
		out[i] = made[i] * t + made[n + i] * (1.0f - t);
	}
	return out;
}

ALuint bufferOf(const std::vector<float> &s, float peak)
{
	float most = 1.0e-6f;
	for (float v : s) most = fabsf(v) > most ? fabsf(v) : most;
	const float k = peak / most * 32767.0f;
	std::vector<short> pcm(s.size());
	for (size_t i = 0; i < s.size(); ++i) pcm[i] = (short)lrintf(s[i] * k);
	ALuint b = 0;
	alGenBuffers(1, &b);
	if (b != 0) alBufferData(b, AL_FORMAT_MONO16, pcm.data(), (ALsizei)(pcm.size() * sizeof(short)), kRate);
	return b;
}

// ------------------------------------------------------------------------------------------------ the sounds
/// wind by the ground: a broad roar and a howl that moves with the gusts
std::vector<float> makeWind(unsigned seed)
{
	const int n = 12 * kRate, fade = kRate;
	Noise noise(seed);
	LowPass a(500.0f), b(500.0f);
	BandPass howl;
	Gust gust(noise, 0.35f, 1.0f);
	std::vector<float> s(n + fade);
	for (int i = 0; i < n + fade; ++i) {
		const float w = noise.next(), g = gust.run(1.0f);
		const float body = b.run(a.run(w)) * 3.0f;
		const float h = howl.run(w, 280.0f + 370.0f * g, 4.0f) * 0.35f;
		s[i] = (body * 0.8f + h) * g;
	}
	return loopOf(s, n);
}

/// over the clouds: thinner and colder - a hiss and a faint whistle, no body
std::vector<float> makeHighWind(unsigned seed)
{
	const int n = 10 * kRate, fade = kRate;
	Noise noise(seed);
	BandPass hiss, whistle;
	Gust gust(noise, 0.5f, 1.0f);
	std::vector<float> s(n + fade);
	for (int i = 0; i < n + fade; ++i) {
		const float w = noise.next(), g = gust.run(1.6f);
		const float h = hiss.run(w, 1400.0f + 800.0f * g, 1.2f);
		const float t = whistle.run(w, 750.0f + 250.0f * g, 12.0f) * 0.25f;
		s[i] = (h * 0.6f + t) * g;
	}
	return loopOf(s, n);
}

/// in a cloud: a soft, close hiss that swells
std::vector<float> makeCloud(unsigned seed)
{
	const int n = 8 * kRate, fade = kRate / 2;
	Noise noise(seed);
	LowPass a(900.0f), b(900.0f);
	BandPass low;
	Gust swell(noise, 0.7f, 1.0f);
	std::vector<float> s(n + fade);
	for (int i = 0; i < n + fade; ++i) {
		const float w = noise.next(), g = swell.run(1.2f);
		s[i] = (b.run(a.run(w)) * 2.0f + low.run(w, 300.0f, 2.0f) * 0.3f) * g;
	}
	return loopOf(s, n);
}

/// space: low sines beating slowly over a breath of noise (whole cycles in the 12 s: the loop is seamless)
std::vector<float> makeDrone(unsigned seed)
{
	const int n = 12 * kRate, fade = kRate / 4;
	Noise noise(seed);
	LowPass a(120.0f), b(120.0f);
	std::vector<float> s(n + fade);
	for (int i = 0; i < n + fade; ++i) {
		const float t = (float)i / (float)kRate;
		const float am = 0.75f + 0.25f * sinf(kTwoPi * t / 12.0f);
		const float tone = 0.5f * sinf(kTwoPi * 36.0f * t) + 0.35f * sinf(kTwoPi * 54.0f * t) * (0.6f + 0.4f * sinf(kTwoPi * t / 6.0f))
			+ 0.2f * sinf(kTwoPi * 72.5f * t);
		s[i] = tone * am + b.run(a.run(noise.next())) * 1.5f;
	}
	return loopOf(s, n);
}

/// a nuke far below: a deep, rolling rumble and a thump under it
std::vector<float> makeRumble(unsigned seed)
{
	const int n = 5 * kRate;
	Noise noise(seed);
	LowPass a(90.0f), b(90.0f), c(90.0f);
	Gust roll(noise, 0.7f, 1.0f);
	std::vector<float> s(n);
	for (int i = 0; i < n; ++i) {
		const float t = (float)i / (float)kRate;
		const float env = (t < 0.25f ? t / 0.25f : 1.0f) * expf(-t / 1.4f);
		const float deep = c.run(b.run(a.run(noise.next()))) * 12.0f * roll.run(0.4f);
		const float thump = 0.6f * sinf(kTwoPi * 32.0f * t) * expf(-t / 0.8f);
		s[i] = (deep + thump) * env;
	}
	return s;
}

/// thunder through the clouds: a soft crack, then a rumble rolling in a few bursts
std::vector<float> makeThunder(unsigned seed)
{
	const int n = (int)(4.5f * (float)kRate);
	Noise noise(seed);
	LowPass crackLp(1200.0f), a(150.0f), b(150.0f);
	float burstAt[4], burstAmp[4];
	for (int k = 0; k < 4; ++k) { burstAt[k] = noise.range(0.3f, 2.5f); burstAmp[k] = noise.range(0.4f, 1.0f); }
	std::vector<float> s(n);
	for (int i = 0; i < n; ++i) {
		const float t = (float)i / (float)kRate;
		const float w = noise.next();
		const float crack = crackLp.run(w) * expf(-t / 0.05f) * 1.5f;
		float env = (t < 0.05f ? t / 0.05f : 1.0f) * expf(-t / 1.2f);
		for (int k = 0; k < 4; ++k) {
			const float d = (t - burstAt[k]) / 0.25f;
			env += burstAmp[k] * expf(-d * d) * 0.6f;
		}
		s[i] = crack + b.run(a.run(w)) * 6.0f * env;
	}
	return s;
}

inline float smooth01(float a, float b, float x)
{
	float t = (x - a) / (b - a);
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	return t * t * (3.0f - 2.0f * t);
}

double nowSeconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void plainSource(ALuint src, Bool loop)
{
	alSourcei(src, AL_SOURCE_RELATIVE, AL_TRUE);
	alSource3f(src, AL_POSITION, 0.0f, 0.0f, 0.0f);
	alSourcef(src, AL_ROLLOFF_FACTOR, 0.0f);
	alSourcei(src, AL_LOOPING, loop ? AL_TRUE : AL_FALSE);
	alSourcef(src, AL_GAIN, 0.0f);
#ifdef AL_SOURCE_SPATIALIZE_SOFT
	alSourcei(src, AL_SOURCE_SPATIALIZE_SOFT, AL_FALSE);
#endif
}
}	// namespace

// ------------------------------------------------------------------------------------------------
GXAltitudeAmbience::GXAltitudeAmbience()
	: m_lastTime(0.0), m_nextThunder(0.0), m_blastAt(0.0), m_blastStrength(0.0f), m_rng(0x9E3779B9u), m_ok(FALSE)
{
	for (int i = 0; i < LOOPS; ++i) { m_loopBuffer[i] = m_loopSource[i] = 0; m_loopGain[i] = 0.0f; m_loopPlaying[i] = FALSE; }
	for (int i = 0; i < SHOTS; ++i) m_shotBuffer[i] = m_shotSource[i] = 0;

	const double t0 = nowSeconds();
	alGetError();
	m_loopBuffer[LOOP_WIND] = bufferOf(makeWind(11u), 0.8f);
	m_loopBuffer[LOOP_HIGH] = bufferOf(makeHighWind(23u), 0.8f);
	m_loopBuffer[LOOP_CLOUD] = bufferOf(makeCloud(37u), 0.8f);
	m_loopBuffer[LOOP_DRONE] = bufferOf(makeDrone(41u), 0.8f);
	m_shotBuffer[SHOT_RUMBLE] = bufferOf(makeRumble(53u), 0.9f);
	m_shotBuffer[SHOT_THUNDER] = bufferOf(makeThunder(67u), 0.9f);
	alGenSources(LOOPS, m_loopSource);
	alGenSources(SHOTS, m_shotSource);
	if (alGetError() != AL_NO_ERROR) {
		fprintf(stderr, "[GXAUDIO] altitude ambience: OpenAL refused its buffers or sources - off\n");
		return;
	}
	for (int i = 0; i < LOOPS; ++i) {
		plainSource(m_loopSource[i], TRUE);
		alSourcei(m_loopSource[i], AL_BUFFER, (ALint)m_loopBuffer[i]);
	}
	for (int i = 0; i < SHOTS; ++i) {
		plainSource(m_shotSource[i], FALSE);
		alSourcei(m_shotSource[i], AL_BUFFER, (ALint)m_shotBuffer[i]);
	}
	m_ok = alGetError() == AL_NO_ERROR;
	fprintf(stderr, "[GXAUDIO] altitude ambience %s (%.1f ms)\n", m_ok ? "on" : "off: OpenAL error", (nowSeconds() - t0) * 1000.0);
}

GXAltitudeAmbience::~GXAltitudeAmbience()
{
	for (int i = 0; i < LOOPS; ++i) if (m_loopSource[i] != 0) alSourceStop(m_loopSource[i]);
	for (int i = 0; i < SHOTS; ++i) if (m_shotSource[i] != 0) alSourceStop(m_shotSource[i]);
	alDeleteSources(LOOPS, m_loopSource);
	alDeleteSources(SHOTS, m_shotSource);
	alDeleteBuffers(LOOPS, m_loopBuffer);
	alDeleteBuffers(SHOTS, m_shotBuffer);
	alGetError();
}

void GXAltitudeAmbience::distantBlast(Real blastRadius)
{
	float was = s_blastRadius.load();
	while (blastRadius > was && !s_blastRadius.compare_exchange_weak(was, blastRadius)) {}
	s_blastsAsked.fetch_add(1);
}

void GXAltitudeAmbience::update(const GXAudioAltitude *alt, Real volume)
{
	if (!m_ok) return;
	const double now = nowSeconds();
	Real dt = m_lastTime > 0.0 ? (Real)(now - m_lastTime) : 0.0f;
	dt = dt < 0.0f ? 0.0f : dt > 0.25f ? 0.25f : dt;
	m_lastTime = now;
	volume = volume < 0.0f ? 0.0f : volume > 1.0f ? 1.0f : volume;

	// the height's share of each loop
	Real want[LOOPS] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const Real h = alt != nullptr ? alt->metres : 0.0f;
	const Real cloud = alt != nullptr ? (alt->inCloud < 0.0f ? 0.0f : alt->inCloud > 1.0f ? 1.0f : alt->inCloud) : 0.0f;
	if (alt != nullptr) {
		want[LOOP_WIND] = 0.30f * smooth01(150.0f, 700.0f, h) * (1.0f - smooth01(2500.0f, 5000.0f, h));
		want[LOOP_HIGH] = 0.32f * smooth01(1600.0f, 3500.0f, h) * (1.0f - smooth01(15000.0f, 50000.0f, h));
		want[LOOP_CLOUD] = 0.45f * cloud;
		want[LOOP_DRONE] = 0.22f * smooth01(40000.0f, 100000.0f, h);
	}
	const Real ease = 1.0f - expf(-dt / 0.35f);
	for (int i = 0; i < LOOPS; ++i) {
		m_loopGain[i] += (want[i] - m_loopGain[i]) * ease;
		if (want[i] <= 0.0f && m_loopGain[i] < 0.0005f) m_loopGain[i] = 0.0f;
		const Bool audible = m_loopGain[i] > 0.0f && volume > 0.0f;
		if (audible && !m_loopPlaying[i]) { alSourcePlay(m_loopSource[i]); m_loopPlaying[i] = TRUE; }
		else if (!audible && m_loopPlaying[i]) { alSourcePause(m_loopSource[i]); m_loopPlaying[i] = FALSE; }
		if (m_loopPlaying[i]) alSourcef(m_loopSource[i], AL_GAIN, m_loopGain[i] * volume);
	}

	Noise pick(m_rng);
	// overcast: thunder now and then, loudest in and just under the deck
	if (alt != nullptr && alt->cover == 3 && h > 300.0f && h < 20000.0f && volume > 0.0f) {
		if (m_nextThunder <= 0.0) m_nextThunder = now + pick.range(6.0f, 20.0f);
		else if (now >= m_nextThunder) {
			const Real nearDeck = smooth01(300.0f, 1200.0f, h) * (1.0f - smooth01(5000.0f, 20000.0f, h));
			const Real g = 0.55f * (nearDeck > cloud ? nearDeck : cloud);
			alSourceStop(m_shotSource[SHOT_THUNDER]);
			alSourcef(m_shotSource[SHOT_THUNDER], AL_PITCH, pick.range(0.8f, 1.15f));
			alSourcef(m_shotSource[SHOT_THUNDER], AL_GAIN, g * volume);
			alSourcePlay(m_shotSource[SHOT_THUNDER]);
			m_nextThunder = now + pick.range(10.0f, 30.0f);
		}
	} else {
		m_nextThunder = 0.0;
	}

	// a nuke: due 1.5 s after it landed; heard only from where its own sound is gone (1.5 km up and more)
	if (s_blastsAsked.exchange(0) > 0) {
		const float r = s_blastRadius.exchange(0.0f);
		const Real strength = 0.6f + r / 1500.0f;
		m_blastStrength = m_blastAt > 0.0 && m_blastStrength > strength ? m_blastStrength : strength;
		if (m_blastAt <= 0.0) m_blastAt = now + 1.5;
	}
	if (m_blastAt > 0.0 && now >= m_blastAt) {
		m_blastAt = 0.0;
		const Real high = alt != nullptr ? smooth01(1500.0f, 6000.0f, h) : 0.0f;
		const Real g = 0.9f * high * (m_blastStrength > 1.0f ? 1.0f : m_blastStrength);
		if (g > 0.01f && volume > 0.0f) {
			alSourceStop(m_shotSource[SHOT_RUMBLE]);
			alSourcef(m_shotSource[SHOT_RUMBLE], AL_PITCH, pick.range(0.85f, 1.0f));
			alSourcef(m_shotSource[SHOT_RUMBLE], AL_GAIN, g * volume);
			alSourcePlay(m_shotSource[SHOT_RUMBLE]);
		}
	}
	m_rng = pick.s;
}

// ================================================================================================ THE BATTLE'S ROAR
namespace
{
/// far small arms: single shots and machine gun bursts, short cracks rounded off by the distance, each with its echo
std::vector<float> makeSmallArms(unsigned seed)
{
	const int n = 12 * kRate, fade = kRate / 2, total = n + fade;
	Noise noise(seed);
	std::vector<float> s(total, 0.0f);
	auto crack = [&](int at, float amp) {
		BandPass bp;
		const float hz = noise.range(700.0f, 1600.0f);
		const int len = (int)(0.06f * (float)kRate);
		for (int k = 0; k < len && at + k < total; ++k) {
			const float t = (float)k / (float)kRate;
			s[at + k] += bp.run(noise.next(), hz, 1.5f) * amp * expf(-t / 0.012f);
		}
		// the echo off the hills and houses: later, softer, duller
		const int echo = at + (int)(noise.range(0.08f, 0.35f) * (float)kRate);
		LowPass lp(900.0f);
		for (int k = 0; k < 2 * len && echo + k < total; ++k) {
			const float t = (float)k / (float)kRate;
			s[echo + k] += lp.run(noise.next()) * amp * 0.5f * expf(-t / 0.03f);
		}
	};
	float t = 0.0f;
	while (t < (float)total / (float)kRate) {
		if (noise.next() > 0.55f) {
			// a burst: 4..14 rounds, 9..13 a second
			const int rounds = (int)noise.range(4.0f, 14.0f);
			const float rate = noise.range(9.0f, 13.0f), amp = noise.range(0.25f, 1.0f);
			for (int r = 0; r < rounds; ++r) crack((int)((t + r / rate) * (float)kRate), amp * noise.range(0.8f, 1.0f));
			t += rounds / rate + noise.range(0.1f, 0.6f);
		} else {
			crack((int)(t * (float)kRate), noise.range(0.15f, 1.0f));
			t += noise.range(0.05f, 0.45f);
		}
	}
	s.resize(total);
	return loopOf(s, n);
}

/// far cannon and shells: deep booms now and then, each rolling off over a second or two
std::vector<float> makeHeavy(unsigned seed)
{
	const int n = 14 * kRate, fade = kRate, total = n + fade;
	Noise noise(seed);
	std::vector<float> s(total, 0.0f);
	float t = noise.range(0.1f, 0.6f);
	while (t < (float)total / (float)kRate) {
		const int at = (int)(t * (float)kRate);
		const float amp = noise.range(0.35f, 1.0f), decay = noise.range(0.5f, 1.4f), thumpHz = noise.range(38.0f, 58.0f);
		LowPass a(noise.range(120.0f, 260.0f)), b(180.0f);
		const int len = (int)(decay * 4.0f * (float)kRate);
		for (int k = 0; k < len && at + k < total; ++k) {
			const float u = (float)k / (float)kRate;
			const float env = (u < 0.008f ? u / 0.008f : 1.0f) * expf(-u / decay);
			s[at + k] += (b.run(a.run(noise.next())) * 7.0f + 0.5f * sinf(kTwoPi * thumpHz * u) * expf(-u / 0.35f)) * env * amp;
		}
		t += noise.range(0.7f, 3.0f);
	}
	return loopOf(s, n);
}

/// under a big fight: a low, uneven rumble
std::vector<float> makeBattleRumble(unsigned seed)
{
	const int n = 12 * kRate, fade = kRate;
	Noise noise(seed);
	LowPass a(70.0f), b(70.0f), c(160.0f);
	Gust swell(noise, 0.4f, 1.0f);
	std::vector<float> s(n + fade);
	for (int i = 0; i < n + fade; ++i) {
		const float w = noise.next();
		s[i] = (b.run(a.run(w)) * 10.0f + c.run(w) * 0.6f) * swell.run(0.8f);
	}
	return loopOf(s, n);
}

// reports from the game thread, taken by update()
std::mutex s_battleLock;
Real s_battleGun = 0.0f, s_battleBlast = 0.0f, s_battleX = 0.0f, s_battleY = 0.0f, s_battleW = 0.0f;
}	// namespace

GXBattleAmbience::GXBattleAmbience()
	: m_gun(0.0f), m_blast(0.0f), m_atX(0.0f), m_atY(0.0f), m_atW(0.0f), m_lastTime(0.0), m_ok(FALSE)
{
	for (int i = 0; i < LAYERS; ++i) { m_buffer[i] = m_source[i] = 0; m_gain[i] = 0.0f; m_playing[i] = FALSE; }
	const double t0 = nowSeconds();
	alGetError();
	m_buffer[LAYER_SMALLARMS] = bufferOf(makeSmallArms(71u), 0.8f);
	m_buffer[LAYER_HEAVY] = bufferOf(makeHeavy(83u), 0.9f);
	m_buffer[LAYER_RUMBLE] = bufferOf(makeBattleRumble(97u), 0.8f);
	alGenSources(LAYERS, m_source);
	if (alGetError() != AL_NO_ERROR) {
		fprintf(stderr, "[GXAUDIO] battle ambience: OpenAL refused its buffers or sources - off\n");
		return;
	}
	for (int i = 0; i < LAYERS; ++i) {
		// placed in the world toward the fight, at a fixed distance with no rolloff: only its side is heard
		alSourcei(m_source[i], AL_SOURCE_RELATIVE, AL_FALSE);
		alSourcef(m_source[i], AL_ROLLOFF_FACTOR, 0.0f);
		alSourcei(m_source[i], AL_LOOPING, AL_TRUE);
		alSourcef(m_source[i], AL_GAIN, 0.0f);
		alSourcei(m_source[i], AL_BUFFER, (ALint)m_buffer[i]);
	}
	m_ok = alGetError() == AL_NO_ERROR;
	fprintf(stderr, "[GXAUDIO] battle ambience %s (%.1f ms)\n", m_ok ? "on" : "off: OpenAL error", (nowSeconds() - t0) * 1000.0);
}

GXBattleAmbience::~GXBattleAmbience()
{
	for (int i = 0; i < LAYERS; ++i) if (m_source[i] != 0) alSourceStop(m_source[i]);
	alDeleteSources(LAYERS, m_source);
	alDeleteBuffers(LAYERS, m_buffer);
	alGetError();
}

void GXBattleAmbience::report(const Coord3D *at, Int kind, Real metres)
{
	if (at == nullptr) return;
	// the near ones are heard on their own (a little of them here); the farther, the smaller each one's share
	// (03/12/2026: the units are heard one by one now - the roar is for the fighting past hearing, from 1.2 km out)
	const Real farShare = smooth01(1200.0f, 3000.0f, metres);
	const Real fall = 1.0f / (1.0f + metres / 2500.0f);
	const Real e = farShare * fall;
	std::lock_guard<std::mutex> lock(s_battleLock);
	if (kind == GXBATTLE_BLAST) s_battleBlast += e; else s_battleGun += e;
	const Real w = kind == GXBATTLE_BLAST ? 3.0f * e : e;
	s_battleX += at->x * w;
	s_battleY += at->y * w;
	s_battleW += w;
}

void GXBattleAmbience::update(const Coord3D &listener, const GXAudioAltitude *alt, Real volume, Real worldGain)
{
	if (!m_ok) return;
	const double now = nowSeconds();
	Real dt = m_lastTime > 0.0 ? (Real)(now - m_lastTime) : 0.0f;
	dt = dt < 0.0f ? 0.0f : dt > 0.25f ? 0.25f : dt;
	m_lastTime = now;
	volume = volume < 0.0f ? 0.0f : volume > 1.0f ? 1.0f : volume;

	Real gun, blast, x, y, w;
	{
		std::lock_guard<std::mutex> lock(s_battleLock);
		gun = s_battleGun; blast = s_battleBlast; x = s_battleX; y = s_battleY; w = s_battleW;
		s_battleGun = s_battleBlast = s_battleX = s_battleY = s_battleW = 0.0f;
	}
	// how much is going on: what came in, fading over a few seconds (a gun's 4 s, a blast's 7 s)
	m_gun = m_gun * expf(-dt / 4.0f) + gun;
	m_blast = m_blast * expf(-dt / 7.0f) + blast;
	// where: the weighted middle of what came in, eased toward it (the old middle forgotten over ~5 s)
	if (w > 0.0f) {
		const Real keep = m_atW * expf(-dt / 5.0f);
		m_atX = (m_atX * keep + x) / (keep + w);
		m_atY = (m_atY * keep + y) / (keep + w);
		m_atW = keep + w;
	} else {
		m_atW *= expf(-dt / 5.0f);
	}

	Real want[LAYERS] = { 0.0f, 0.0f, 0.0f };
	if (alt != nullptr) {
		auto sat = [](Real v) { return v / (1.0f + v); };	// 0.. toward 1: a big fight is not endlessly louder
		// from high up the roar carries more than the single sounds do (it is low): the height's share, square-rooted
		const Real height = sqrtf(worldGain > 0.0f ? worldGain : 0.0f);
		want[LAYER_SMALLARMS] = 0.25f * sat(m_gun / 6.0f) * height;
		want[LAYER_HEAVY] = 0.35f * sat(m_blast / 2.0f) * height;
		want[LAYER_RUMBLE] = 0.25f * sat((m_gun + 4.0f * m_blast) / 25.0f) * height;
	}
	// toward the fight, 100 units off (no rolloff: only the side); unknown or right here: from all round, above
	Real dx = m_atX - listener.x, dy = m_atY - listener.y;
	const Real len = sqrtf(dx * dx + dy * dy);
	const Bool aside = m_atW > 0.05f && len > 200.0f;
	dx = aside ? dx / len * 100.0f : 0.0f;
	dy = aside ? dy / len * 100.0f : 0.0f;
	const Real ease = 1.0f - expf(-dt / 0.5f);
	for (int i = 0; i < LAYERS; ++i) {
		m_gain[i] += (want[i] - m_gain[i]) * ease;
		if (want[i] <= 0.0f && m_gain[i] < 0.0005f) m_gain[i] = 0.0f;
		const Bool audible = m_gain[i] > 0.0005f && volume > 0.0f;
		if (audible && !m_playing[i]) { alSourcePlay(m_source[i]); m_playing[i] = TRUE; }
		else if (!audible && m_playing[i]) { alSourcePause(m_source[i]); m_playing[i] = FALSE; }
		if (m_playing[i]) {
			alSource3f(m_source[i], AL_POSITION, listener.x + dx, listener.y + dy, listener.z + (aside ? 0.0f : 100.0f));
			alSourcef(m_source[i], AL_GAIN, m_gain[i] * volume);
		}
	}
}
