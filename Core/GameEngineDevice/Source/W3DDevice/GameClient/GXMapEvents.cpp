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
// GeneralsX @feature ZeroHourEarth 4/12/2026 THE EVENTS ON THE MAP (GXMapEvents.h)
//
// One at a time (two when they are frequent), 0.6 to 1.6 km from the player, on free level ground inside the window
// (its edge 1.2 km away at least: it is played where the world is). Its units are the game's own: made when its ground
// is in, the enemy's attack-moving or driving, the pilot's crew the civilians' until a unit of the player's reaches
// them. Each kind:
//  - THE DOWNED PILOT: a jet's wreck and its crew; an enemy patrol sets out for it from ~1 km. A unit of the player's
//    there first: the crew joins the player, $500 and experience. The patrol there first (no unit of the player's
//    near), the crew killed, or 4 minutes: lost.
//  - THE ENEMY CONVOY: trucks and their escort drive from its start to a point 1.5 km on. All the trucks destroyed:
//    $1000. One of them at its goal, or 5 minutes: lost.
//  - THE SCUD: a launcher and its guards. Destroyed within 3 minutes: $1500. Else it fires at the player's nearest unit.
// A loss raises the threat (the enemy brings more, up to 6), a win lowers it. Its place leaving the window (the player
// drove away): lost, its units gone (the parked ones too). Once a second; nothing per frame but a frame check.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXMapEvents.h"
#include "W3DDevice/GameClient/GXConquest.h"		// GXConquestHost

#include "Common/GameCommon.h"
#include "Common/Money.h"
#include "Common/NameKeyGenerator.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/Radar.h"
#include "Common/Team.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/GameFont.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/ExperienceTracker.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#if RTS_ZEROHOUR

namespace
{
const UnsignedInt kSecond = LOGICFRAMES_PER_SECOND;
const Real kUnitsPerMetre = 4.0f;
const Real kMinDistance = 600.0f * kUnitsPerMetre;		///< from the player
const Real kMaxDistance = 1600.0f * kUnitsPerMetre;
const Real kEdgeInset = 1200.0f;							///< from the window's edge, at least
const Real kReachPilot = 200.0f;							///< a unit of the player's this near the crew: reached
const Real kCaptured = 120.0f;							///< the patrol this near the crew, no unit of the player's near
const Real kConvoyTrip = 1500.0f * kUnitsPerMetre;
const Real kConvoyArrived = 250.0f;
const Int kMaxThreat = 6;
const UnsignedInt kResultShown = 12;						///< seconds a finished one's line stays

// the player's army's infantry (the pilot's crew), by the base map's army (0 USA, 1 China, 2 GLA)
const char *const kCrew[3] = { "AmericaInfantryRanger", "ChinaInfantryRedguard", "GLAInfantryRebel" };
const char *const kTrucks[] = { "GLAVehicleRadarVan", "ChinaVehicleSupplyTruck" };	///< the first that exists
}

GXMapEvents::~GXMapEvents()
{
	end();
}

void GXMapEvents::log(const char *format, ...)
{
	if (m_host == nullptr) return;
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	m_host->conquestLog(text);
}

UnsignedInt GXMapEvents::rnd(UnsignedInt n)
{
	m_roll = m_roll * 1664525u + 1013904223u;
	return n > 0 ? (m_roll >> 8) % n : 0;
}

const wchar_t *GXMapEvents::title(Kind k) const
{
	switch (k) {
		case KIND_PILOT: return L"DOWNED PILOT: reach the crew before the enemy patrol";
		case KIND_CONVOY: return L"ENEMY CONVOY: destroy the trucks before they get through";
		case KIND_SCUD: return L"SCUD LAUNCHER: destroy it before it fires";
		default: return L"";
	}
}

// ------------------------------------------------------------------------------------------------ start / end
void GXMapEvents::start(GXConquestHost *host, const GXWorldSettings &settings)
{
	end();
	m_host = host;
	m_settings = settings;
	if (host == nullptr || !settings.mapEventsOn()) return;
	Player *enemy = ThePlayerList != nullptr ? ThePlayerList->findPlayerWithNameKey(NAMEKEY("Enemy")) : nullptr;
	if (enemy == nullptr) {
		log("events: the base map has no Enemy side (not the C variant): no events");
		return;
	}
	m_active = TRUE;
	m_threat = 0;
	m_won = m_lost = 0;
	m_roll = (UnsignedInt)time(nullptr) * 2654435761u ^ 0x5EED1234u;		// (each game its own places)
	m_lastTick = TheGameLogic->getFrame();
	// the first one after a minute (frequent: half a minute); ZHE_EVENTS_FIRST=<s> a test aid
	UnsignedInt first = settings.mapEvents >= 3 ? 30 : 60;
	const char *v = getenv("ZHE_EVENTS_FIRST");
	if (v != nullptr && atoi(v) > 0) first = (UnsignedInt)atoi(v);
	v = getenv("ZHE_EVENTS_KIND");		// pilot | convoy | scud
	m_testKind = v == nullptr ? -1 : v[0] == 'p' ? KIND_PILOT : v[0] == 'c' ? KIND_CONVOY : v[0] == 's' ? KIND_SCUD : -1;
	m_nextAt = TheGameLogic->getFrame() + first * kSecond;
	log("events: on (%s), the first in %u s", settings.mapEvents == 1 ? "rare" : settings.mapEvents >= 3 ? "frequent" : "normal", first);
}

void GXMapEvents::end()
{
	m_active = FALSE;
	m_events.clear();
	if (TheDisplayStringManager != nullptr) {
		for (size_t i = 0; i < m_hud.size(); ++i) TheDisplayStringManager->freeDisplayString(m_hud[i]);
		for (size_t i = 0; i < m_marks.size(); ++i) TheDisplayStringManager->freeDisplayString(m_marks[i]);
	}
	m_hud.clear();
	m_marks.clear();
}

void GXMapEvents::scheduleNext()
{
	// rare 6-9 min, normal 3-5, frequent 1.5-2.5
	UnsignedInt lo = 180, span = 120;
	if (m_settings.mapEvents == 1) { lo = 360; span = 180; }
	else if (m_settings.mapEvents >= 3) { lo = 90; span = 60; }
	m_nextAt = TheGameLogic->getFrame() + (lo + rnd(span)) * kSecond;
}

// ------------------------------------------------------------------------------------------------ helpers
Bool GXMapEvents::playerPos(Coord3D *out) const
{
	Object *played = g_gxPlayedUnit != INVALID_ID && TheGameLogic != nullptr ? TheGameLogic->findObjectByID(g_gxPlayedUnit) : nullptr;
	if (played != nullptr && !played->isEffectivelyDead()) {
		*out = *played->getPosition();
		return TRUE;
	}
	if (TheTacticalView == nullptr) return FALSE;
	*out = TheTacticalView->getPosition();
	return TRUE;
}

Object *GXMapEvents::nearestMine(const Coord3D &at, Real radius, Bool combatOnly) const
{
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	if (me == nullptr || ThePartitionManager == nullptr) return nullptr;
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, radius, FROM_CENTER_2D, nullptr, ITER_SORTED_NEAR_TO_FAR);
	MemoryPoolObjectHolder hold(iter);
	for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
		if (o->getControllingPlayer() != me || o->isEffectivelyDead() || o->isKindOf(KINDOF_PROJECTILE)) continue;
		if (combatOnly && (o->isKindOf(KINDOF_STRUCTURE) || !o->hasAnyWeapon())) continue;
		return o;
	}
	return nullptr;
}

Int GXMapEvents::myStrength() const
{
	Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	if (me == nullptr || TheGameLogic == nullptr) return 0;
	Int n = 0;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() != me || o->isEffectivelyDead() || o->isKindOf(KINDOF_STRUCTURE)) continue;
		if (o->getAIUpdateInterface() != nullptr && o->hasAnyWeapon()) ++n;
	}
	return n;
}

/** base + the threat + one more for every 6 fighting units of the player's (at most 3 more) */
Int GXMapEvents::enemyCount(Int base) const
{
	Int more = myStrength() / 6;
	more = more > 3 ? 3 : more;
	return base + m_threat + more;
}

Bool GXMapEvents::clearSpot(const Coord3D &c, Real half) const
{
	if (TheAI == nullptr || TheAI->pathfinder() == nullptr || TheTerrainLogic == nullptr) return FALSE;
	Pathfinder *pf = TheAI->pathfinder();
	Real zMin = 1.0e9f, zMax = -1.0e9f;
	const Real step = half > 30.0f ? 15.0f : 10.0f;
	for (Real dy = -half; dy <= half + 0.01f; dy += step) {
		for (Real dx = -half; dx <= half + 0.01f; dx += step) {
			Coord3D q; q.x = c.x + dx; q.y = c.y + dy; q.z = 0.0f;
			PathfindCell *cell = pf->getClippedCell(LAYER_GROUND, &q);
			if (cell == nullptr || cell->getType() != PathfindCell::CELL_CLEAR) return FALSE;
			if (TheTerrainLogic->isUnderwater(q.x, q.y)) return FALSE;
			const Real z = TheTerrainLogic->getGroundHeight(q.x, q.y);
			zMin = z < zMin ? z : zMin;
			zMax = z > zMax ? z : zMax;
		}
	}
	return zMax - zMin < (half > 30.0f ? 25.0f : 40.0f);
}

Bool GXMapEvents::nearSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out)
{
	for (Int k = 0; k < 40; ++k) {
		const Real a = (Real)rnd(3600) * (3.14159265f / 1800.0f);
		const Real r = minR + (maxR - minR) * (Real)rnd(1000) / 1000.0f;
		Coord3D c;
		c.x = around.x + cosf(a) * r;
		c.y = around.y + sinf(a) * r;
		c.z = 0.0f;
		if (!clearSpot(c, half)) continue;
		c.z = TheTerrainLogic->getGroundHeight(c.x, c.y);
		*out = c;
		return TRUE;
	}
	return FALSE;
}

Object *GXMapEvents::spawn(const char *tmplName, Player *owner, const Coord3D &at, Real angle)
{
	const ThingTemplate *tmpl = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(tmplName), FALSE) : nullptr;
	if (tmpl == nullptr || owner == nullptr) {
		log("events: no template %s", tmplName);
		return nullptr;
	}
	Object *obj = TheThingFactory->newObject(tmpl, owner->getDefaultTeam());
	if (obj == nullptr) return nullptr;
	Coord3D p = at;
	p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
	obj->setOrientation(angle);
	obj->setPosition(&p);
	return obj;
}

/** A place for a new one: 0.6-1.6 km from the player, inside the window (kEdgeInset), on free level ground (the
convoy: its goal too, 1.5 km on, inside the window). */
Bool GXMapEvents::spotFor(Kind kind, double *ax, double *ay)
{
	Coord3D me;
	if (!playerPos(&me)) return FALSE;
	for (Int tries = 0; tries < 24; ++tries) {
		Coord3D c;
		if (!nearSpot(me, kMinDistance, kMaxDistance, kind == KIND_SCUD ? 40.0f : 30.0f, &c)) continue;
		double cx = 0.0, cy = 0.0;
		m_host->conquestToAbsolute(c, &cx, &cy);
		Coord3D check;
		if (!m_host->conquestToWindow(cx, cy, kEdgeInset, &check)) continue;
		if (!m_host->conquestGroundReady(cx, cy, 1200.0f)) continue;
		*ax = cx;
		*ay = cy;
		return TRUE;
	}
	return FALSE;
}

// ------------------------------------------------------------------------------------------------ update
void GXMapEvents::update()
{
	if (!m_active || TheGameLogic == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	if (now - m_lastTick < kSecond) return;
	m_lastTick = now;
	// the finished ones go after their line was shown
	for (size_t i = 0; i < m_events.size();) {
		if (m_events[i].state == STATE_DONE && now - m_events[i].doneFrame > kResultShown * kSecond) m_events.erase(m_events.begin() + i);
		else ++i;
	}
	Int running = 0;
	for (size_t i = 0; i < m_events.size(); ++i) {
		Event &e = m_events[i];
		if (e.state == STATE_WAIT) {
			// (made at once where its ground is in; else it waits up to 20 s, then is let go)
			if (begin(e)) e.state = STATE_RUNNING;
			else if (now - e.madeFrame > 20 * kSecond) { e.state = STATE_DONE; e.doneFrame = now - kResultShown * kSecond; }
		}
		if (e.state == STATE_RUNNING) {
			run(e);
			if (e.state == STATE_RUNNING) ++running;
		}
	}
	// a new one
	const Int most = m_settings.mapEvents >= 3 ? 2 : 1;
	if (now < m_nextAt || running >= most) return;
	Int kind = m_testKind >= 0 ? m_testKind : (Int)rnd(KIND_COUNT);
	double ax = 0.0, ay = 0.0;
	if (!spotFor((Kind)kind, &ax, &ay)) {
		m_nextAt = now + 15 * kSecond;		// (no ground for it yet: try again soon)
		return;
	}
	Event e;
	e.kind = (Kind)kind;
	e.state = STATE_WAIT;
	e.ax = ax; e.ay = ay;
	e.gx = ax; e.gy = ay;
	e.madeFrame = now;
	e.deadline = 0;
	e.nextPulse = 0;
	e.doneFrame = 0;
	e.won = FALSE;
	m_events.push_back(e);
	scheduleNext();
}

/** Its units are made: its ground is in. FALSE: not yet (or not possible: it is let go). */
Bool GXMapEvents::begin(Event &e)
{
	Coord3D at;
	if (!m_host->conquestToWindow(e.ax, e.ay, 400.0f, &at) || !m_host->conquestGroundReady(e.ax, e.ay, 1200.0f)) return FALSE;
	Player *me = ThePlayerList->getLocalPlayer();
	Player *enemy = ThePlayerList->findPlayerWithNameKey(NAMEKEY("Enemy"));
	Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
	if (me == nullptr || enemy == nullptr) return FALSE;
	const UnsignedInt now = TheGameLogic->getFrame();
	const Int army = m_settings.conquest() && m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0;
	switch (e.kind) {
		case KIND_PILOT: {
			spawn("AmericaJetRaptorHulk", civ != nullptr ? civ : enemy, at, (Real)rnd(628) / 100.0f);
			for (Int k = 0; k < 2; ++k) {
				Coord3D c;
				if (!nearSpot(at, 40.0f, 70.0f, 8.0f, &c)) c = at;
				Object *o = spawn(kCrew[army], civ != nullptr ? civ : me, c, (Real)rnd(628) / 100.0f);
				if (o != nullptr) e.friends.push_back(o->getID());
			}
			// the patrol: from ~1 km away, attack-moving at the crew
			Coord3D from;
			if (nearSpot(at, 900.0f, 1300.0f, 20.0f, &from)) {
				const Int n = enemyCount(3);
				for (Int k = 0; k < n; ++k) {
					Coord3D c;
					if (!nearSpot(from, 0.0f, 90.0f, 8.0f, &c)) c = from;
					Object *o = spawn(k == 0 ? "GLAVehicleTechnical" : "GLAInfantryRebel", enemy, c, 0.0f);
					if (o == nullptr) continue;
					e.enemies.push_back(o->getID());
					if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&at, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
				}
			}
			e.deadline = now + 240 * kSecond;
			break;
		}
		case KIND_CONVOY: {
			// its goal: 1.5 km on, inside the window, on ground that is in
			Bool found = FALSE;
			Coord3D goal;
			for (Int k = 0; k < 16 && !found; ++k) {
				const Real a = (Real)rnd(3600) * (3.14159265f / 1800.0f);
				goal.x = at.x + cosf(a) * kConvoyTrip;
				goal.y = at.y + sinf(a) * kConvoyTrip;
				goal.z = 0.0f;
				double gx = 0.0, gy = 0.0;
				m_host->conquestToAbsolute(goal, &gx, &gy);
				Coord3D check;
				if (!m_host->conquestToWindow(gx, gy, 600.0f, &check) || !m_host->conquestGroundReady(gx, gy, 200.0f)) continue;
				if (!clearSpot(goal, 20.0f)) continue;
				e.gx = gx; e.gy = gy;
				found = TRUE;
			}
			if (!found) return FALSE;
			const char *truck = kTrucks[0];
			if (TheThingFactory->findTemplate(AsciiString(truck), FALSE) == nullptr) truck = kTrucks[1];
			const Real heading = atan2f(goal.y - at.y, goal.x - at.x);
			const Int trucks = 3, escort = enemyCount(1);
			for (Int k = 0; k < trucks + escort; ++k) {
				Coord3D c;
				if (!nearSpot(at, 0.0f, 120.0f, 12.0f, &c)) c = at;
				const Bool isTruck = k < trucks;
				Object *o = spawn(isTruck ? truck : "GLAVehicleTechnical", enemy, c, heading);
				if (o == nullptr) continue;
				(isTruck ? e.targets : e.enemies).push_back(o->getID());
				AIUpdateInterface *ai = o->getAIUpdateInterface();
				if (ai == nullptr) continue;
				if (isTruck) ai->aiMoveToPosition(&goal, CMD_FROM_AI);
				else ai->aiAttackMoveToPosition(&goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			}
			e.deadline = now + 300 * kSecond;
			break;
		}
		case KIND_SCUD: {
			Object *l = spawn("GLAVehicleScudLauncher", enemy, at, (Real)rnd(628) / 100.0f);
			if (l == nullptr) return FALSE;
			e.targets.push_back(l->getID());
			const Int n = enemyCount(2);
			for (Int k = 0; k < n; ++k) {
				Coord3D c;
				if (!nearSpot(at, 60.0f, 160.0f, 10.0f, &c)) continue;
				Object *o = spawn(k == 0 ? "GLAVehicleQuadCannon" : "GLAInfantryRebel", enemy, c, (Real)rnd(628) / 100.0f);
				if (o == nullptr) continue;
				e.enemies.push_back(o->getID());
				if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiGuardPosition(&c, GUARDMODE_NORMAL, CMD_FROM_AI);
			}
			e.deadline = now + 180 * kSecond;
			break;
		}
		default:
			return FALSE;
	}
	log("events: %ls at %.0f,%.0f (threat %d)", title(e.kind), e.ax, e.ay, m_threat);
	return TRUE;
}

/** Once a second: the pulse on the radar, won or lost. */
void GXMapEvents::run(Event &e)
{
	const UnsignedInt now = TheGameLogic->getFrame();
	Coord3D at;
	if (!m_host->conquestToWindow(e.ax, e.ay, 0.0f, &at)) {
		finish(e, FALSE, L"lost: you left it behind");
		removeLeft(e);
		return;
	}
	auto alive = [](const std::vector<ObjectID> &ids, Object **first) -> Int {
		Int n = 0;
		for (size_t i = 0; i < ids.size(); ++i) {
			Object *o = TheGameLogic->findObjectByID(ids[i]);
			if (o == nullptr || o->isEffectivelyDead()) continue;
			if (n == 0 && first != nullptr) *first = o;
			++n;
		}
		return n;
	};
	// where it is now (the convoy: its first truck)
	Coord3D mark = at;
	Object *lead = nullptr;
	if (e.kind == KIND_CONVOY && alive(e.targets, &lead) > 0) mark = *lead->getPosition();
	if (now >= e.nextPulse && TheRadar != nullptr) {
		TheRadar->createEvent(&mark, RADAR_EVENT_INFORMATION, 6.0f);
		e.nextPulse = now + 12 * kSecond;
	}
	switch (e.kind) {
		case KIND_PILOT: {
			Object *crew = nullptr;
			if (alive(e.friends, &crew) == 0) { finish(e, FALSE, L"lost: the crew was killed"); return; }
			if (nearestMine(*crew->getPosition(), kReachPilot, FALSE) != nullptr && crew->getControllingPlayer() != ThePlayerList->getLocalPlayer()) {
				// reached: the crew joins the player
				Player *me = ThePlayerList->getLocalPlayer();
				for (size_t i = 0; i < e.friends.size(); ++i) {
					Object *o = TheGameLogic->findObjectByID(e.friends[i]);
					if (o != nullptr && !o->isEffectivelyDead()) o->setTeam(me->getDefaultTeam());
				}
				reward(e, 500, 150);
				finish(e, TRUE, L"won: the crew is yours, $500");
				return;
			}
			// the patrol there first, none of the player's near
			for (size_t i = 0; i < e.enemies.size(); ++i) {
				Object *o = TheGameLogic->findObjectByID(e.enemies[i]);
				if (o == nullptr || o->isEffectivelyDead()) continue;
				const Real dx = o->getPosition()->x - crew->getPosition()->x, dy = o->getPosition()->y - crew->getPosition()->y;
				if (dx * dx + dy * dy < kCaptured * kCaptured && nearestMine(*crew->getPosition(), 400.0f, TRUE) == nullptr) {
					for (size_t j = 0; j < e.friends.size(); ++j) {
						Object *f = TheGameLogic->findObjectByID(e.friends[j]);
						if (f != nullptr && !f->isEffectivelyDead()) TheGameLogic->destroyObject(f);
					}
					finish(e, FALSE, L"lost: the enemy took the crew");
					return;
				}
			}
			if (now >= e.deadline) { finish(e, FALSE, L"lost: too late"); removeLeft(e); return; }
			break;
		}
		case KIND_CONVOY: {
			if (alive(e.targets, nullptr) == 0) {
				reward(e, 1000, 200);
				finish(e, TRUE, L"won: the convoy is destroyed, $1000");
				return;
			}
			Coord3D goal;
			m_host->conquestToWindow(e.gx, e.gy, 0.0f, &goal);
			static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
			if (s_trace && lead != nullptr && ((now - e.madeFrame) / kSecond) % 20 == 0) {
				const Real dx = lead->getPosition()->x - goal.x, dy = lead->getPosition()->y - goal.y;
				log("events: the convoy %.0f m from its goal, %d truck(s) left", sqrtf(dx * dx + dy * dy) / kUnitsPerMetre, alive(e.targets, nullptr));
			}
			for (size_t i = 0; i < e.targets.size(); ++i) {
				Object *o = TheGameLogic->findObjectByID(e.targets[i]);
				if (o == nullptr || o->isEffectivelyDead()) continue;
				const Real dx = o->getPosition()->x - goal.x, dy = o->getPosition()->y - goal.y;
				if (dx * dx + dy * dy < kConvoyArrived * kConvoyArrived) {
					finish(e, FALSE, L"lost: the convoy got through");
					removeLeft(e);
					return;
				}
				// (a truck that stopped short - a crowd, a blocked road - is sent on)
				AIUpdateInterface *ai = o->getAIUpdateInterface();
				if (ai != nullptr && !ai->isMoving() && !ai->isAttacking()) ai->aiMoveToPosition(&goal, CMD_FROM_AI);
			}
			if (now >= e.deadline) { finish(e, FALSE, L"lost: too late"); removeLeft(e); return; }
			break;
		}
		case KIND_SCUD: {
			Object *launcher = nullptr;
			if (alive(e.targets, &launcher) == 0) {
				reward(e, 1500, 300);
				finish(e, TRUE, L"won: the SCUD is destroyed, $1500");
				return;
			}
			if (now >= e.deadline) {
				// it fires: its own missile at the player's nearest unit (however far: it is a SCUD)
				Object *target = nearestMine(*launcher->getPosition(), 1.0e6f, FALSE);
				Weapon *w = launcher->getWeaponInWeaponSlot(PRIMARY_WEAPON);
				if (target != nullptr && w != nullptr && TheWeaponStore != nullptr) {
					Coord3D p = *target->getPosition();
					TheWeaponStore->createAndFireTempWeapon(w->getTemplate(), launcher, &p);
					const Real dx = p.x - launcher->getPosition()->x, dy = p.y - launcher->getPosition()->y;
					log("events: the SCUD fires at %s, %.0f m away", target->getTemplate()->getName().str(), sqrtf(dx * dx + dy * dy) / kUnitsPerMetre);
					if (TheRadar != nullptr) TheRadar->createEvent(&p, RADAR_EVENT_UNDER_ATTACK, 6.0f);
				}
				finish(e, FALSE, L"lost: the SCUD fired");
				return;
			}
			break;
		}
		default:
			break;
	}
}

void GXMapEvents::reward(Event &e, Int money, Int xp)
{
	Player *me = ThePlayerList->getLocalPlayer();
	if (me == nullptr) return;
	me->getMoney()->deposit((UnsignedInt)money, FALSE);
	// the experience: every unit of the player's within 600 of it (the convoy: of its start or goal)
	Coord3D at;
	m_host->conquestToWindow(e.ax, e.ay, 0.0f, &at);
	Coord3D g;
	m_host->conquestToWindow(e.gx, e.gy, 0.0f, &g);
	Int given = 0;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() != me || o->isEffectivelyDead() || o->isKindOf(KINDOF_STRUCTURE)) continue;
		if (o->getExperienceTracker() == nullptr) continue;
		const Coord3D *p = o->getPosition();
		const Real d1 = (p->x - at.x) * (p->x - at.x) + (p->y - at.y) * (p->y - at.y);
		const Real d2 = (p->x - g.x) * (p->x - g.x) + (p->y - g.y) * (p->y - g.y);
		const Real r2 = (e.kind == KIND_CONVOY ? kConvoyTrip : 600.0f);
		if (d1 > r2 * r2 && d2 > r2 * r2) continue;
		o->getExperienceTracker()->addExperiencePoints(xp);
		++given;
	}
	log("events: won - $%d, %d xp to %d unit(s)", money, xp, given);
}

void GXMapEvents::finish(Event &e, Bool won, const wchar_t *text)
{
	e.state = STATE_DONE;
	e.won = won;
	e.doneFrame = TheGameLogic->getFrame();
	e.result = text;
	if (won) { ++m_won; m_threat = m_threat > 0 ? m_threat - 1 : 0; }
	else { ++m_lost; m_threat = m_threat < kMaxThreat ? m_threat + 1 : kMaxThreat; }
	char a[256];
	wcstombs(a, text, sizeof(a) - 1);
	a[sizeof(a) - 1] = 0;
	log("events: %s (won %d, lost %d, threat %d)", a, m_won, m_lost, m_threat);
}

void GXMapEvents::removeLeft(Event &e)
{
	std::vector<ObjectID> all(e.enemies);
	all.insert(all.end(), e.targets.begin(), e.targets.end());
	if (!e.won) all.insert(all.end(), e.friends.begin(), e.friends.end());
	for (size_t i = 0; i < all.size(); ++i) {
		Object *o = TheGameLogic->findObjectByID(all[i]);
		if (o != nullptr && !o->isEffectivelyDead()) TheGameLogic->destroyObject(o);
	}
	// (the ones the window parked: the enemy's near its place, and near the convoy's goal)
	Player *enemy = ThePlayerList->findPlayerWithNameKey(NAMEKEY("Enemy"));
	if (enemy != nullptr) {
		m_host->conquestParkedNear(e.ax, e.ay, 2500.0f, enemy->getPlayerIndex(), TRUE);
		if (e.kind == KIND_CONVOY) m_host->conquestParkedNear(e.gx, e.gy, 2500.0f, enemy->getPlayerIndex(), TRUE);
	}
}

// ------------------------------------------------------------------------------------------------ HUD
void GXMapEvents::drawHud()
{
	if (!m_active || m_events.empty() || TheDisplayStringManager == nullptr || TheFontLibrary == nullptr || TheDisplay == nullptr) return;
	if (m_hud.empty()) {
		GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 15, TRUE);
		GameFont *markFont = TheFontLibrary->getFont(AsciiString("Arial"), 13, TRUE);
		for (Int i = 0; i < 2; ++i) {
			DisplayString *s = TheDisplayStringManager->newDisplayString();
			if (s == nullptr) break;
			s->setFont(font);
			m_hud.push_back(s);
			DisplayString *m = TheDisplayStringManager->newDisplayString();
			if (m == nullptr) break;
			m->setFont(markFont);
			m_marks.push_back(m);
		}
	}
	const UnsignedInt now = TheGameLogic->getFrame();
	Coord3D me;
	const Bool haveMe = playerPos(&me);
	Int y = 175;
	size_t line = 0;
	for (size_t i = 0; i < m_events.size() && line < m_hud.size(); ++i) {
		const Event &e = m_events[i];
		if (e.state == STATE_WAIT) continue;
		Coord3D at;
		m_host->conquestToWindow(e.ax, e.ay, 0.0f, &at);
		if (e.kind == KIND_CONVOY && e.state == STATE_RUNNING) {
			for (size_t k = 0; k < e.targets.size(); ++k) {
				Object *o = TheGameLogic->findObjectByID(e.targets[k]);
				if (o != nullptr && !o->isEffectivelyDead()) { at = *o->getPosition(); break; }
			}
		}
		UnicodeString text;
		UnsignedInt colour = 0xFFFFD040;
		if (e.state == STATE_DONE) {
			text.format(L"%ls  -  %ls", title(e.kind), e.result.c_str());
			colour = e.won ? 0xFF60FF60 : 0xFFFF6050;
		} else {
			// how far, which way (the map's north: +y), the time left
			const Real dx = at.x - me.x, dy = at.y - me.y;
			const Int m100 = haveMe ? (Int)(sqrtf(dx * dx + dy * dy) / kUnitsPerMetre / 100.0f) : 0;
			static const wchar_t *const dirs[8] = { L"E", L"NE", L"N", L"NW", L"W", L"SW", L"S", L"SE" };
			Int oct = (Int)floorf(atan2f(dy, dx) / (3.14159265f / 4.0f) + 0.5f);
			oct = ((oct % 8) + 8) % 8;
			const Int left = e.deadline > now ? (Int)((e.deadline - now) / kSecond) : 0;
			text.format(L"%ls   %d.%d km %ls   %d:%02d", title(e.kind), m100 / 10, m100 % 10, dirs[oct], left / 60, left % 60);
			// its mark over the 3D view
			if (TheTacticalView != nullptr && line < m_marks.size()) {
				Coord3D p = at;
				p.z += 80.0f;
				ICoord2D sp;
				if (TheTacticalView->worldToScreenTriReturn(&p, &sp) == View::WTS_INSIDE_FRUSTUM) {
					UnicodeString mark;
					mark.format(L"[ %ls  %d.%d km ]", e.kind == KIND_PILOT ? L"PILOT" : e.kind == KIND_CONVOY ? L"CONVOY" : L"SCUD", m100 / 10, m100 % 10);
					m_marks[line]->setText(mark);
					m_marks[line]->draw(sp.x - m_marks[line]->getWidth() / 2, sp.y, 0xFFFFD040, 0xFF000000);
				}
			}
		}
		m_hud[line]->setText(text);
		const Int x = ((Int)TheDisplay->getWidth() - m_hud[line]->getWidth()) / 2;
		m_hud[line]->draw(x, y, colour, 0xFF000000);
		y += 24;
		++line;
	}
}

#endif
