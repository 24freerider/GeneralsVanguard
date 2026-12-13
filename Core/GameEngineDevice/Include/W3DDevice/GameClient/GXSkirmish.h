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

// GeneralsX @feature ZeroHourEarth 12/12/2026 THE SKIRMISH (HANDOFF/SKIRMISH.md): a match against the game's own skirmish
// AI on a real place. The world server finds the two base sites and writes the match's map (worldserver/skirmish.py); the
// game starts as any skirmish (GXEarthSkirmish.cpp), the window fixed (GXWorldSettings::lockedWindow). This class only
// watches the match, for the prototype's questions: does the AI build, earn and reach the player's base, do its units get
// stuck in the streets, what does a frame cost. It changes nothing in the game.

#pragma once

#include "Lib/BaseType.h"
#include "GameClient/GXWorldStream.h"
#include "Common/GameType.h"

#include <chrono>
#include <map>
#include <vector>

class Object;
class Player;

class GXSkirmish
{
public:
	void start(const GXWorldSettings &settings, Int window, Real spawnX, Real spawnY);
	void end();
	void update();						///< every logic frame (its work once in kReportSeconds)
	void frameDrawn();					///< every drawn frame: the frame times
	Bool active() const { return m_active; }

private:
	struct Side
	{
		Int buildings = 0, building = 0, vehicles = 0, infantry = 0, aircraft = 0;
		Int moving = 0, stuck = 0;			///< on their way; on their way and where they were a report ago
		Real nearest = 1.0e9f;				///< the ground unit nearest an enemy's base, map units
		Int atBase = 0;							///< ground units at an enemy's base
		std::map<Int, Int> at;			///< ... at whose
	};
	struct Seen { Real x, y; Bool moving; };
	struct Base { Real x, y; Bool reached; };		///< where its command centre stood; an AI's attack came there (said once)
	void report();
	void findBases();					///< each side's base: where its first building stands
	void log(const char *format, ...) const;

	Bool m_active = FALSE;
	Bool m_haveBases = FALSE;
	UnsignedInt m_next = 0;				///< the next report's logic frame
	UnsignedInt m_startFrame = 0;
	std::map<Int, Base> m_base;			///< by the player's index: the player and each AI
	std::map<ObjectID, Seen> m_seen;		///< where the units were at the last report
	std::vector<float> m_frames;			///< drawn frames since the last report, ms
	std::chrono::steady_clock::time_point m_lastFrame;
	std::chrono::steady_clock::time_point m_lastReport;
};
