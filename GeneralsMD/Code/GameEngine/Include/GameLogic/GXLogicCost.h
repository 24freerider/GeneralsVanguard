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

// FILE: GXLogicCost.h
// GeneralsX @feature ZeroHourEarth 6/12/2026: ZHE_LOGICPROF=1 - where a logic frame's time goes, one block a second:
//   [ZHELOGIC] frames=N ms=.. stream=.. scripts=.. terrain=.. modules=.. ai=.. partition=.. destroy=.. rest=.. (ms a frame)
//   [ZHELOGIC] module <UpdateModule class> ms=.. calls=..      (the 10 dearest, ms a logic frame)
//   [ZHELOGIC] object <ThingTemplate> ms=.. calls=..           (the 10 dearest, all its update modules together)
// Measures only, changes nothing; read on the game thread only. Off (the default): one predicted branch per scope.
// Header only, no platform API (std::chrono).

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

namespace GXLogicCost
{
enum Section { STREAM, SCRIPTS, TERRAIN, MODULES, AI, PARTITION, DESTROY, SECTION_COUNT };

inline bool on()
{
	static const bool s_on = getenv("ZHE_LOGICPROF") != nullptr && getenv("ZHE_LOGICPROF")[0] == '1';
	return s_on;
}

typedef std::chrono::steady_clock Clock;

struct Cost
{
	double ms = 0.0;
	unsigned calls = 0;
};

struct State
{
	double section[SECTION_COUNT] = {};
	double total = 0.0;
	int frames = 0;
	std::unordered_map<int, Cost> modules;				///< by the module's class name key (NameKeyType)
	std::unordered_map<const void *, Cost> objects;		///< by ThingTemplate
	Clock::time_point since = Clock::now();
};

inline State &state()
{
	static State s;
	return s;
}

/** Times its own life into a section (nothing when the log is off). */
struct Scope
{
	explicit Scope(Section section) : m_section(section), m_on(on())
	{
		if (m_on) m_t0 = Clock::now();
	}
	~Scope()
	{
		if (m_on) state().section[m_section] += std::chrono::duration<double, std::milli>(Clock::now() - m_t0).count();
	}
	Scope(const Scope &) = delete;
	Scope &operator=(const Scope &) = delete;
private:
	Section m_section;
	bool m_on;
	Clock::time_point m_t0;
};

/** One update module's call: its class key and its object's template. */
inline void addModuleCost(int moduleKey, const void *thingTemplate, double ms)
{
	State &s = state();
	Cost &m = s.modules[moduleKey];
	m.ms += ms;
	++m.calls;
	Cost &o = s.objects[thingTemplate];
	o.ms += ms;
	++o.calls;
}

/** The end of a logic frame: once a second the block, then the counters start again.
	NameOf(int key) and TemplateName(const void *) give the names (GameLogic.cpp has the generators). */
template <typename NameOfKey, typename NameOfTemplate>
inline void frameEnd(double frameMs, NameOfKey nameOf, NameOfTemplate templateName)
{
	State &s = state();
	s.total += frameMs;
	++s.frames;
	const Clock::time_point now = Clock::now();
	if (std::chrono::duration<double>(now - s.since).count() < 1.0)
		return;
	const double n = s.frames > 0 ? (double)s.frames : 1.0;
	double sum = 0.0;
	for (int k = 0; k < SECTION_COUNT; ++k) sum += s.section[k];
	fprintf(stderr, "[ZHELOGIC] frames=%d ms=%.2f stream=%.2f scripts=%.2f terrain=%.2f modules=%.2f ai=%.2f partition=%.2f "
		"destroy=%.2f rest=%.2f (ms a logic frame)\n", s.frames, s.total / n, s.section[STREAM] / n, s.section[SCRIPTS] / n,
		s.section[TERRAIN] / n, s.section[MODULES] / n, s.section[AI] / n, s.section[PARTITION] / n, s.section[DESTROY] / n,
		(s.total - sum) / n);
	{
		std::vector<std::pair<int, Cost>> v(s.modules.begin(), s.modules.end());
		std::sort(v.begin(), v.end(), [](const std::pair<int, Cost> &a, const std::pair<int, Cost> &b) { return a.second.ms > b.second.ms; });
		for (size_t i = 0; i < v.size() && i < 10; ++i)
			fprintf(stderr, "[ZHELOGIC] module %s ms=%.2f calls=%.0f\n", nameOf(v[i].first), v[i].second.ms / n, v[i].second.calls / n);
	}
	{
		std::vector<std::pair<const void *, Cost>> v(s.objects.begin(), s.objects.end());
		std::sort(v.begin(), v.end(), [](const std::pair<const void *, Cost> &a, const std::pair<const void *, Cost> &b) { return a.second.ms > b.second.ms; });
		for (size_t i = 0; i < v.size() && i < 10; ++i)
			fprintf(stderr, "[ZHELOGIC] object %s ms=%.2f calls=%.0f\n", templateName(v[i].first), v[i].second.ms / n, v[i].second.calls / n);
	}
	s = State();
	s.since = now;
}
} // namespace GXLogicCost
