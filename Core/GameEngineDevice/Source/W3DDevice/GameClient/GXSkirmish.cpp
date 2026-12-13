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

// GeneralsX @feature ZeroHourEarth 12/12/2026 the skirmish on a real place: see GXSkirmish.h

#if RTS_ZEROHOUR // the interface and the menu are Zero Hour's; this file is listed for both games

#include "W3DDevice/GameClient/GXSkirmish.h"

#include "Common/GameCommon.h"
#include "Common/Money.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ScoreKeeper.h"
#include "Common/ThingTemplate.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Object.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

static const UnsignedInt kReportSeconds = 30;
static const Real kAtBase = 1200.0f;		///< 300 m: at the enemy's base
static const Real kStuckMove = 40.0f;		///< 10 m in a report's time: a unit on its way that moved less is stuck

void GXSkirmish::log(const char *format, ...) const
{
	const UnsignedInt s = (TheGameLogic->getFrame() - m_startFrame) / LOGICFRAMES_PER_SECOND;
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	fprintf(stderr, "[GXSKIRMISH] %u:%02u %s\n", s / 60, s % 60, text);
	fflush(stderr);
}

void GXSkirmish::start(const GXWorldSettings &settings, Int window, Real spawnX, Real spawnY)
{
	end();
	if (!settings.skirmish() || TheGameLogic == nullptr) return;
	m_active = TRUE;
	m_startFrame = TheGameLogic->getFrame();
	m_next = m_startFrame + 5 * LOGICFRAMES_PER_SECOND;		// the first one soon: did both sides get a base
	m_lastReport = std::chrono::steady_clock::now();
	log("the match begins: a window of %d chunks, the player's base at %.0f,%.0f", window, spawnX, spawnY);
}

void GXSkirmish::end()
{
	m_active = m_haveBases = FALSE;
	m_base.clear();
	m_seen.clear();
	m_frames.clear();
	m_lastFrame = std::chrono::steady_clock::time_point();
}

void GXSkirmish::frameDrawn()
{
	if (!m_active) return;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	if (m_lastFrame.time_since_epoch().count() != 0)
		m_frames.push_back(std::chrono::duration<float, std::milli>(now - m_lastFrame).count());
	m_lastFrame = now;
}

void GXSkirmish::update()
{
	if (!m_active || TheGameLogic->getFrame() < m_next) return;
	m_next = TheGameLogic->getFrame() + kReportSeconds * LOGICFRAMES_PER_SECOND;
	report();
}

/** The match's player an object belongs to (the player himself or a skirmish AI), -1 anyone else (the civilians, the
neutral side). */
static Int sideOf(const Object *obj, const Player *local)
{
	Player *p = obj->getControllingPlayer();
	return p != nullptr && (p == local || p->isSkirmishAIPlayer()) ? p->getPlayerIndex() : -1;
}

/// The two fight each other (an ally's base is no goal)
static Bool foes(Int a, Int b)
{
	Player *p = ThePlayerList->getNthPlayer(a), *q = ThePlayerList->getNthPlayer(b);
	return a != b && p != nullptr && q != nullptr && p->getRelationship(q->getDefaultTeam()) == ENEMIES;
}

void GXSkirmish::findBases()
{
	const Player *local = ThePlayerList->getLocalPlayer();
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		if (!obj->isKindOf(KINDOF_COMMANDCENTER)) continue;
		const Int s = sideOf(obj, local);
		if (s < 0 || m_base.find(s) != m_base.end()) continue;
		Base base = { obj->getPosition()->x, obj->getPosition()->y, FALSE };
		m_base[s] = base;
	}
	m_haveBases = TRUE;
	for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i) {
		Player *p = ThePlayerList->getNthPlayer(i);
		if (p == nullptr || (p != local && !p->isSkirmishAIPlayer())) continue;
		std::map<Int, Base>::const_iterator b = m_base.find(i);
		if (b == m_base.end()) {
			log("player %d (%s): NO BASE, no command centre stands", i, p == local ? "the player" : "AI");
			if (p != local || !p->isPlayerObserver()) m_haveBases = FALSE;
		} else {
			log("player %d (%s, %s): the base at %.0f,%.0f", i, p == local ? "the player" : "AI", p->getSide().str(), b->second.x, b->second.y);
		}
	}
}

void GXSkirmish::report()
{
	if (ThePlayerList == nullptr) return;
	if (!m_haveBases) findBases();
	const Player *local = ThePlayerList->getLocalPlayer();
	std::map<Int, Side> sides;
	std::map<ObjectID, Seen> seen;
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		const Int s = sideOf(obj, local);
		if (s < 0 || obj->isEffectivelyDead()) continue;
		Side &side = sides[s];
		if (obj->isKindOf(KINDOF_STRUCTURE)) {
			if (obj->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION)) ++side.building;
			else ++side.buildings;
			continue;
		}
		if (obj->isKindOf(KINDOF_AIRCRAFT)) { ++side.aircraft; continue; }
		if (obj->isKindOf(KINDOF_INFANTRY)) ++side.infantry;
		else if (obj->isKindOf(KINDOF_VEHICLE)) ++side.vehicles;
		else continue;
		if (obj->isContained()) continue;
		const Coord3D *at = obj->getPosition();
		AIUpdateInterface *ai = obj->getAI();
		Seen now = { at->x, at->y, ai != nullptr && ai->isMoving() };
		if (now.moving) {
			++side.moving;
			std::map<ObjectID, Seen>::const_iterator was = m_seen.find(obj->getID());
			if (was != m_seen.end() && was->second.moving && hypotf(now.x - was->second.x, now.y - was->second.y) < kStuckMove) {
				++side.stuck;
				if (obj->getControllingPlayer() != local && side.stuck <= 3)
					log("   stuck: player %d's %s at %.0f,%.0f", s, obj->getTemplate()->getName().str(), now.x, now.y);
			}
		}
		seen[obj->getID()] = now;
		Bool there = FALSE;
		for (std::map<Int, Base>::const_iterator b = m_base.begin(); b != m_base.end(); ++b) {
			if (b->first == s) continue;
			const Real d = hypotf(at->x - b->second.x, at->y - b->second.y);
			if (d >= side.nearest && d >= kAtBase) continue;
			if (!foes(s, b->first)) continue;
			if (d < side.nearest) side.nearest = d;
			if (d < kAtBase) {
				there = TRUE;
				++side.at[b->first];
			}
		}
		if (there) ++side.atBase;
	}
	m_seen.swap(seen);
	for (std::map<Int, Side>::const_iterator it = sides.begin(); it != sides.end(); ++it) {
		Player *p = ThePlayerList->getNthPlayer(it->first);
		const Side &side = it->second;
		ScoreKeeper *score = p->getScoreKeeper();
		log("%s %d: %d buildings (+%d being built), %d vehicles, %d infantry, %d aircraft; $%u, earned %d, spent %d; built %d units, "
			"lost %d; %d on the move, %d stuck; the nearest %.0f m from an enemy's base, %d at one",
			p == local ? "player" : "AI", it->first, side.buildings, side.building, side.vehicles, side.infantry, side.aircraft,
			(unsigned)p->getMoney()->countMoney(), score->getTotalMoneyEarned(), score->getTotalMoneySpent(), score->getTotalUnitsBuilt(),
			score->getTotalUnitsLost(), side.moving, side.stuck, side.nearest < 1.0e8f ? side.nearest / 4.0f : -1.0f, side.atBase);
		if (p == local) continue;
		for (std::map<Int, Int>::const_iterator at = side.at.begin(); at != side.at.end(); ++at) {
			Base &base = m_base[at->first];
			if (at->second < 3 || base.reached) continue;
			base.reached = TRUE;
			log("AN AI'S ATTACK IS AT %s BASE (player %d's %d units at player %d)", at->first == local->getPlayerIndex() ? "THE PLAYER'S" : "ANOTHER AI'S",
				it->first, at->second, at->first);
		}
	}
	// the frames of this stretch, and how much slower than real time the logic ran
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	const double real = std::chrono::duration<double>(now - m_lastReport).count();
	m_lastReport = now;
	if (!m_frames.empty()) {
		std::sort(m_frames.begin(), m_frames.end());
		double sum = 0.0;
		for (size_t i = 0; i < m_frames.size(); ++i) sum += m_frames[i];
		log("frames: %d in %.0f s, %.1f ms on average, 95 %% under %.1f, the worst %.0f ms", (Int)m_frames.size(), real,
			sum / (double)m_frames.size(), m_frames[(m_frames.size() * 95) / 100], m_frames.back());
		m_frames.clear();
	}
}

#endif // RTS_ZEROHOUR
