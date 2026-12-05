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

// GeneralsX @feature ZeroHourEarth 4/12/2026 THE EVENTS ON THE MAP (the owner: "so it is not just empty exploring"):
// every few minutes something happens a kilometre or two from the player - a downed pilot to reach before the enemy's
// patrol does, an enemy convoy to stop before it gets through, a SCUD launcher to destroy before it fires. Announced
// with a radar pulse and a line on the screen (its distance, its direction, the time left); a win pays money and
// experience, a loss makes the next ones harder. The enemy is the base map's "Enemy" side (the "C" variant: the free
// exploration uses it too while the events are on). Not in the FrontLine (its own battle) nor the zombie run (no Enemy
// side on its map).

#pragma once

#include "Lib/BaseType.h"
#include "GameClient/GXWorldStream.h"
#include "Common/GameType.h"

#include <string>
#include <vector>

class DisplayString;
class GXConquestHost;
class Object;
class Player;
struct Coord3D;

class GXMapEvents
{
public:
	~GXMapEvents();
	void start(GXConquestHost *host, const GXWorldSettings &settings);
	void end();
	void update();						///< every logic frame (its work once a second)
	void drawHud();						///< the events' lines and their marks over the 3D view
	Bool active() const { return m_active; }

private:
	enum Kind { KIND_PILOT, KIND_CONVOY, KIND_SCUD, KIND_COUNT };
	enum State { STATE_WAIT, STATE_RUNNING, STATE_DONE };
	struct Event
	{
		Kind kind;
		State state;
		double ax, ay;					///< its place, absolute (the convoy: where it set out)
		double gx, gy;					///< the convoy's goal, absolute
		UnsignedInt madeFrame;			///< announced
		UnsignedInt deadline;			///< its time runs out (0: not started)
		UnsignedInt nextPulse;			///< the next radar pulse
		UnsignedInt doneFrame;			///< won or lost: its line stays a while
		Bool won;
		std::vector<ObjectID> enemies;	///< the enemy's units it made
		std::vector<ObjectID> targets;	///< the convoy's trucks, the launcher
		std::vector<ObjectID> friends;	///< the pilot's crew (the civilians' until reached)
		std::wstring result;				///< what came of it
	};

	Bool spotFor(Kind kind, double *ax, double *ay);		///< a place for a new one round the player
	Bool clearSpot(const Coord3D &c, Real half) const;
	Bool nearSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out);
	Object *spawn(const char *tmpl, Player *owner, const Coord3D &at, Real angle);
	Bool begin(Event &e);					///< its ground is in: its units made
	void run(Event &e);						///< once a second
	void finish(Event &e, Bool won, const wchar_t *text);
	void reward(Event &e, Int money, Int xp);
	void removeLeft(Event &e);				///< a lost or abandoned one's units go (parked ones too)
	Bool playerPos(Coord3D *out) const;		///< where the player is: the played unit, or where the camera looks
	Object *nearestMine(const Coord3D &at, Real radius, Bool combatOnly) const;
	Int myStrength() const;					///< the player's fighting units in the window
	Int enemyCount(Int base) const;			///< how many the enemy brings (the threat, the player's strength)
	UnsignedInt rnd(UnsignedInt n);
	void log(const char *format, ...);
	const wchar_t *title(Kind k) const;
	void scheduleNext();

	GXConquestHost *m_host = nullptr;
	GXWorldSettings m_settings;
	Bool m_active = FALSE;
	std::vector<Event> m_events;
	UnsignedInt m_nextAt = 0;			///< the next one's frame
	UnsignedInt m_lastTick = 0;
	Int m_threat = 0;						///< each loss +1, each win -1 (0..6): the enemy brings more
	Int m_won = 0, m_lost = 0;
	UnsignedInt m_roll = 12345;
	Int m_testKind = -1;					///< ZHE_EVENTS_KIND: only this kind (a test aid)
	std::vector<DisplayString *> m_hud;
	std::vector<DisplayString *> m_marks;
};
