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

// FILE: GXFrontLine.h ////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 28/11/2026 World Exploration: THE FRONTLINE MODE (GXWorldSettings::frontLine).
// Two armies - the player's USA and the GLA (the Enemy side of the base map's "CA" variant) - stand from the first
// second on two front lines across the searched place (its middle is the objective), their bases behind them on open
// fields: the HQ and smaller field bases. A commander on each side holds the lines, sends reinforcements from the bases
// and pushes the line forward when it is the stronger; the HQ falling ends it. The player plays one unit (V), or builds
// with the dozer at his HQ. GXWorldStream is its host (the fixed window: the WORLD tab's AREA, 4 km at least).
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "Common/GameType.h"
#include "GameClient/GXWorldStream.h"

#include <map>
#include <set>
#include <string>
#include <vector>

class DisplayString;
class Object;
class Player;
class GXConquestHost;

/** What the FrontLine needs of the window besides GXConquestHost's (window units throughout: the window stays). */
class GXFrontLineHost
{
public:
	virtual ~GXFrontLineHost() {}
	/// the whole window is in: its ground, its objects, the pathfinder and the water current
	virtual Bool frontSettled() const = 0;
	/// where the roads cross the segment a-b: x, y, the road's heading, its rank (0 asphalt, 1 cobbles, 2 gravel); along a-b
	virtual Int frontRoadsAcross(const Coord3D &a, const Coord3D &b, Real *out, Int max) const = 0;
	/// the battlefield's side (window units): the window less the real world round it
	virtual Real frontWindowSize() const = 0;
	/// where the battlefield starts in the window, on x and y alike (window units; 0: the battlefield is the window)
	virtual Real frontPlayOrigin() const = 0;
	/// what stands within radius of c: trees, buildings, props 1 each, a road 4, water 100 (0: an open field)
	virtual Int frontClutter(const Coord3D &c, Real radius) const = 0;
	/// a compound's pad levelled and laid with `padClass` (a ground class), an earth berm `berm` high round it (0: none;
	/// open at the gates); forward (fx, fy); `lots` (lf, lr, hf, hr each, in the pad's frame) laid with `lotClass`
	/// `rough` (28/11/2026): how far the pad's outline wanders (window units; its corners rounded, its edge ragged - no
	/// drawn rectangle); the berm stands off the pad, low and uneven, a bulldozed wall
	virtual void frontEarthwork(const Coord3D &mid, Real fx, Real fy, Real halfF, Real halfR, Real berm, Real gate,
		const char *padClass, const std::vector<Real> &lots, const char *lotClass, Real rough) = 0;
	/// a worn track along the polyline xy (x, y pairs), `width` wide, laid with `cls` (its edges ragged); the ground stays
	virtual void frontTrack(const std::vector<Real> &xy, Real width, const char *cls) = 0;
	/// a road of the game's own (Roads.ini `tmpl`: its markings, its kerbs) along the polyline xy, drawn with the town's
	virtual void frontRoad(const std::vector<Real> &xy, const char *tmpl) = 0;
};

class GXFrontLine
{
public:
	void start(GXConquestHost *host, GXFrontLineHost *front, const GXWorldSettings &settings);
	void end();
	void update();								///< every logic frame
	void drawHud(Bool debugOverlay);
	Bool active() const { return m_active; }
	/// a hit that took health off victim (Weapon.h g_gxOnDamaged): one of the FrontLine's units hit from beyond its reach
	/// goes for whoever did it, with the nearest two or three of its line
	void onDamaged(Object *victim, Object *damager);

private:
	enum { USA = 0, GLA = 1, SIDES = 2 };
	enum Size { SMALL = 0, MEDIUM = 1, LARGE = 2 };
	enum Role { ROLE_HEAVY = 0, ROLE_LIGHT, ROLE_INFANTRY, ROLE_AA, ROLE_ARTILLERY, ROLE_AIR, ROLE_DEFENCE, ROLES };
	enum Stage { STAGE_WAIT = 0, STAGE_PLAN, STAGE_BASES, STAGE_ARMY, STAGE_FIGHT, STAGE_OVER };

	/// a building of a compound, laid out before the compound is put down: its place in the compound's own frame
	struct Lot
	{
		const char *tmpl = nullptr;
		Bool neutral = FALSE;					///< a decoration (the neutral side's)
		Int producer = -1;						///< 0 infantry, 1 vehicles, 2 aircraft
		Real lf = 0.0f, lr = 0.0f;		///< forward (towards the enemy), right
		Real hf = 0.0f, hr = 0.0f;		///< its half extents along them
		Real turn = 0.0f;							///< its angle off the compound's facing (a scattered camp's: askew)
		Bool core = FALSE;						///< production, HQ, power: on its own concrete lot (the USA)
	};
	struct Base
	{
		Coord3D at = { 0.0f, 0.0f, 0.0f };
		Int size = SMALL;
		Int style = 0;								///< its variant (kStyles): the FOB, the airbase, ... the GLA's fortress, scrapyard, ...
		Real halfF = 0.0f, halfR = 0.0f;	///< the compound's half extents: forward, across
		Bool built = FALSE;
		std::vector<Lot> lots;
		std::vector<Real> lanes;			///< the gaps between its rows (forward, the compound's frame): the USA's lanes
		std::vector<ObjectID> producers[3];	///< by what they make: 0 infantry, 1 vehicles, 2 aircraft
	};
	struct Slot
	{
		Int role = ROLE_INFANTRY;
		Real s = 0.0f;								///< across the line (-1..1 of its half width)
		Real back = 0.0f;							///< behind the line (window units, towards the own HQ)
		Coord3D roadAt = { 0.0f, 0.0f, 0.0f };	///< a heavy's road crossing (the line moves it along the axis)
		Bool onRoad = FALSE;
		Int base = -1;								///< ROLE_DEFENCE: the base it guards
		ObjectID unit = INVALID_ID;
		UnsignedInt orderedAt = 0;
		Int assault = -1;							///< its unit is in this assault (Assault::id): the commander leaves it be
		UnsignedInt reactUntil = 0;		///< its unit goes for who hit it from afar (onDamaged): the commander leaves it be till then
	};
	/// AN ASSAULT (28/11/2026, the owner: smaller attacks, spread out - not the whole line waiting, then all at once): a
	/// group of a sector's units (or a probe of its light ones) at the enemy's line across from it; back when bled out
	struct Assault
	{
		Int id = 0;
		Int side = 0;
		Int sector = 0;
		Bool probe = FALSE;
		Coord3D goal = { 0.0f, 0.0f, 0.0f };
		UnsignedInt startedAt = 0, reachedAt = 0;
		Int startCount = 0;
		std::vector<Int> slots;				///< the side's slots whose units went
	};
	struct Side
	{
		Player *player = nullptr;
		Int faction = USA;
		Coord3D dir = { 1.0f, 0.0f, 0.0f };	///< from the objective towards this side's HQ
		Real line = 0.0f;							///< its line's distance from the objective along dir (window units)
		Real lineHome = 0.0f;					///< where it started (and falls back to at most)
		std::vector<Base> bases;			///< [0]: the HQ
		std::vector<Slot> slots;
		ObjectID hq = INVALID_ID;
		Int alive = 0;								///< its units that fight (last count)
		Int onLine = 0;
		UnsignedInt nextWave = 0, nextAir = 0;
		Int sent = 0, lost = 0;
		Int due = 0;									///< reinforcements owed: two for every unit lost, and the build-up
		UnsignedInt nextAssault = 0;
		Int wins = 0, losses = 0;			///< assaults that got to the enemy's line / bled out, since the line last moved
		std::set<ObjectID> army;			///< the units the FrontLine made for the fight (not the bases' garrisons): the cap counts them
		std::vector<ObjectID> jets;
	};

	GXConquestHost *m_host = nullptr;
	GXFrontLineHost *m_front = nullptr;
	GXWorldSettings m_settings;
	Bool m_active = FALSE;
	Int m_stage = STAGE_WAIT;
	Int m_step = 0;								///< within STAGE_BASES / STAGE_ARMY: the next piece
	UnsignedInt m_startFrame = 0, m_fightFrame = 0, m_endFrame = 0, m_lastCommand = 0, m_lastPush = 0, m_lastLog = 0;
	Int m_winner = -1;
	Coord3D m_target = { 0.0f, 0.0f, 0.0f };	///< the objective (the searched place)
	Real m_halfWidth = 4000.0f;					///< the lines' half width
	Real m_lineDist = 2800.0f;					///< a line's start from the objective (by the window's size)
	Real m_hqDist = 8800.0f;						///< an HQ's distance from the objective (by the window's size)
	Real m_window = 0.0f;							///< the battlefield's side
	Real m_origin = 0.0f;							///< its lower corner in the window (x and y; the real world round it)
	Side m_sides[SIDES];
	std::vector<Assault> m_assaults;
	Int m_nextAssaultId = 1;
	/// THE GLA GROWS (29/11/2026, the owner: "the terrorists build on: closer, more fortifications, Stinger sites"): a
	/// worker sent from the nearest base builds behind the GLA's line - a Stinger site, a tunnel, a dug-in quad cannon,
	/// forward production - a few at once, really built (scaffold, time; kill the worker and it stands unfinished)
	enum ProjectKind { PROJECT_STINGER = 0, PROJECT_TUNNEL, PROJECT_FORT, PROJECT_BARRACKS, PROJECT_ARMS, PROJECT_KINDS };
	struct Project
	{
		Int kind = PROJECT_STINGER;
		ObjectID worker = INVALID_ID;
		ObjectID site = INVALID_ID;		///< the building going up (a fort: none - the worker digs in)
		Coord3D at = { 0.0f, 0.0f, 0.0f };
		Real face = 0.0f;
		UnsignedInt startedAt = 0, arrivedAt = 0;
	};
	std::vector<Project> m_projects;
	std::vector<ObjectID> m_workers;		///< the GLA's builders (idle ones take the next project)
	std::set<ObjectID> m_sighted;				///< widenSight's, once a unit
	static constexpr Real kSightScale = 1.5f;
	std::map<ObjectID, UnsignedInt> m_reactedAt;	///< onDamaged: a unit's last answer to a hit from afar (once in 6 s)
	Int m_projectsDone = 0, m_projectsStarted = 0;
	UnsignedInt m_nextProject = 0;
	void expand();									///< every command: the GLA's projects on, a new one when due
	Object *glaWorker(const Coord3D &site);	///< an idle builder, or a new one at the base nearest the site
	Int m_objectiveOwner = -1;					///< the side holding the objective (-1 nobody)
	Int m_objectiveHolder = -1;					///< the side alone in it now
	UnsignedInt m_objectiveSince = 0;
	UnsignedInt m_roll = 12345u;
	UnicodeString m_notice;
	UnsignedInt m_noticeUntil = 0;
	std::vector<DisplayString *> m_hud;
	DisplayString *m_objectiveLabel = nullptr;
	double m_updateMs = 0.0;						///< the commander's own cost (the stress log)

	UnsignedInt rnd(UnsignedInt n);
	Real rndf() { return (Real)rnd(10000) / 10000.0f; }
	void log(const char *format, ...);
	void notice(const UnicodeString &text, Int seconds);
	Player *sidePlayer(Int side) const;
	Bool inside(const Coord3D &p, Real margin) const;
	void leash();											///< aircraft far over the real world round the battlefield: sent back
	Coord3D along(Int side, Real dist, Real across) const;	///< the objective + dir * dist + the right * across
	Coord3D right(Int side) const;
	Real facing(Int side) const;				///< towards the enemy
	Object *spawn(const char *tmpl, Player *owner, const Coord3D &at, Real angle);
	void widenSight(Object *o);					///< the sight 1.5 times (the weapons' reach is: GXUnitLevels::setRangeScale)
	Bool clearSpot(const Coord3D &c, Real half) const;
	Bool findSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out);
	Real footprint(const char *tmpl) const;	///< a template's radius (its geometry's bounding circle)

	void plan();										///< the axis, the bases' sites
	Bool findBaseSite(Int side, const Coord3D &want, Real radius, Coord3D *out);
	void layoutBase(Int side, Base &b);		///< its lots by its style: rows, a ring round its guns, a scattered camp
	void pickStyles(Int side);						///< each base's variant: no two alike where there are enough
	void dressBase(Int side, Base &b);		///< the life in it: containers, drums, crates, fuel, a motor pool, wrecks
	void powerCheck(Int side);
	void buildBase(Int side, Int index);
	void buildPerimeter(Int side, Base &b);
	void garrison(Int side, Object *building, Int most = 10);	///< filled with the side's infantry (at most `most`)
	Int stronghold(Base &b);		///< the GLA HQ's layers: strongpoints out front, a town of houses round it, streets, palaces
	void fortify(Int side, Base &b);		///< the rings outside the fence: emplacements, sandbag tiers, tank traps, bunkers
	void emplacement(Int side, const Coord3D &at, Real face, const char *weapon);	///< sandbags round a gun or a unit
	Real fortReach(const Base &b) const { return sqrtf((b.halfF + 520.0f) * (b.halfF + 520.0f) + (b.halfR + 520.0f) * (b.halfR + 520.0f)); }
	void supplyTracks(Int side);				///< worn dirt tracks: the field bases to the HQ, the HQ to the line
	void placePads(Int side);
	void placeBarricades(Int side);			///< roadblocks where the roads cross the line, barricades along it
	void raiseArmy(Int side);
	void planSlots(Int side, Int count);
	Coord3D slotPos(Int side, const Slot &slot) const;
	const char *pickUnit(Int side, Int role);
	Object *producerFor(Int side, const char *tmpl);
	void command();									///< every 2 s: the slots' units, the waves, the jets
	void push();										///< every 45 s: a line goes forward or falls back
	void moveLine(Int side, Real delta);
	void reinforce(Int side);
	Int sectors() const;								///< the line's sectors across (by its width)
	void launchAssault(Int side);
	void assaultsUpdate();							///< every command: the assaults on their way, at the goal, bled out
	void endAssault(size_t index, Int outcome);	///< 1 won, -1 bled out, 0 neither: its units back to their slots
	void airStrikes(Int side);
	void checkObjective();
	void checkEnd();
	Bool managed(Object *o) const;
};
