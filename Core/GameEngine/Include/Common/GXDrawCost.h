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

// FILE: GXDrawCost.h
// GeneralsX @feature ZeroHourEarth 4/12/2026: ZHE_DRAWLOG=1 - where a frame's time goes, one line a second:
//   [ZHEDRAW] frames=N display=.. logic=.. scene=.. terrain=.. roads=.. trees=.. water=.. horizon=.. (ms a frame)
// The game thread's (CPU) time in each part; the parts nest (the scene holds the terrain, the terrain the roads and the
// trees). Off (the default): one predicted branch per scope. Header only, no platform API (std::chrono).

#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace GXDrawCost
{
enum Slot { DISPLAY, LOGIC, SCENE, TERRAIN, ROADS, TREES, WATER, HORIZON, CLIENT, SLOT_COUNT };	// (CLIENT: GameClient::update, the display inside it)

inline bool on()
{
	static const bool s_on = getenv("ZHE_DRAWLOG") != nullptr && getenv("ZHE_DRAWLOG")[0] == '1';
	return s_on;
}

struct State
{
	double ms[SLOT_COUNT] = {};
	double frame[SLOT_COUNT] = {};		///< this frame's alone (the spike line)
	int frames = 0;
	std::chrono::steady_clock::time_point lastEnd;
	std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
};

inline State &state()
{
	static State s;
	return s;
}

inline void add(Slot slot, double ms) { State &s = state(); s.ms[slot] += ms; s.frame[slot] += ms; }

/** Times its own life into a slot (nothing when the log is off). */
struct Scope
{
	explicit Scope(Slot slot) : m_slot(slot), m_on(on())
	{
		if (m_on) m_t0 = std::chrono::steady_clock::now();
	}
	~Scope()
	{
		if (m_on) add(m_slot, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - m_t0).count());
	}
	Scope(const Scope &) = delete;
	Scope &operator=(const Scope &) = delete;
private:
	Slot m_slot;
	bool m_on;
	std::chrono::steady_clock::time_point m_t0;
};

/** The end of a drawn frame: once a second the line, then the counters start again. */
inline void frameEnd()
{
	if (!on()) return;
	State &s = state();
	++s.frames;
	const auto now = std::chrono::steady_clock::now();
	// (4/12/2026) a slow frame alone: [ZHESPIKE] with its own parts (ZHE_DRAWSPIKE=<ms>, 60 by default)
	static const double s_spikeMs = getenv("ZHE_DRAWSPIKE") != nullptr && atof(getenv("ZHE_DRAWSPIKE")) > 0.0 ? atof(getenv("ZHE_DRAWSPIKE")) : 60.0;
	if (s.lastEnd.time_since_epoch().count() != 0) {
		const double frameMs = std::chrono::duration<double, std::milli>(now - s.lastEnd).count();
		if (frameMs > s_spikeMs) {
			fprintf(stderr, "[ZHESPIKE] frame=%.0f client=%.1f display=%.1f logic=%.1f scene=%.1f terrain=%.1f roads=%.1f trees=%.1f water=%.1f "
				"horizon=%.1f\n", frameMs, s.frame[CLIENT], s.frame[DISPLAY], s.frame[LOGIC], s.frame[SCENE], s.frame[TERRAIN], s.frame[ROADS],
				s.frame[TREES], s.frame[WATER], s.frame[HORIZON]);
		}
	}
	s.lastEnd = now;
	for (int k = 0; k < SLOT_COUNT; ++k) s.frame[k] = 0.0;
	const double sec = std::chrono::duration<double>(now - s.since).count();
	if (sec < 1.0) return;
	const double n = s.frames > 0 ? (double)s.frames : 1.0;
	fprintf(stderr, "[ZHEDRAW] frames=%d display=%.1f logic=%.1f scene=%.1f terrain=%.1f roads=%.1f trees=%.1f water=%.1f "
		"horizon=%.1f (ms a frame)\n", s.frames, s.ms[DISPLAY] / n, s.ms[LOGIC] / n, s.ms[SCENE] / n, s.ms[TERRAIN] / n,
		s.ms[ROADS] / n, s.ms[TREES] / n, s.ms[WATER] / n, s.ms[HORIZON] / n);
	s = State();
	s.since = now;
	s.lastEnd = now;
}
} // namespace GXDrawCost
