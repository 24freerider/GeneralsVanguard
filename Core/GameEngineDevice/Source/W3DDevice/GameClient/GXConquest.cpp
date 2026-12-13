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

// FILE: GXConquest.cpp ///////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 23/11/2026 World Exploration: THE CONQUEST MODE.
//
// THE TOWNS are the world server's REGION answer: OSM's named places (city / town / village) within the chosen
// distance of the start, with their population, the biggest 24; the one at the start is the player's, the others
// the Enemy's (a computer side of the base map's "C" variant). Positions are absolute (the session's grid) and are
// turned into the window's at every use: the window moves.
//
// A GARRISON is made once, when the window first reaches a town and its ground is in: units of the town's enemy
// army, as many as its people warrant (3 + sqrt(people) / 4, by the difficulty), the bigger kinds only in bigger
// towns, guarding points round its middle. They are the game's own units: outside the window they are parked with
// everything else (GXWorldStream::parkUnitsOutside) and come back with it. There is no enemy AI beyond this: a
// garrison whose town is entered is sent at the intruders; counterattacks (below) are scripted here.
//
// TAKING A TOWN: no enemy unit within its radius and one of the player's within half of it, for 20 s. Losing one:
// the other way round. A town of the player's pays 50 + people / 20 dollars a minute.
//
// COUNTERATTACKS (GXWorldSettings::conquestCounter): every few minutes (by the difficulty) the enemy town nearest
// one of the player's sends a group at it, announced a minute before. Inside the window it is a real fight: the
// group comes from that town's side and attack-moves to the middle. Outside, it is reckoned: the player's units
// parked near the town against the group's size - the bigger wins (the owner agreed to this, 23/11/2026).
//
// All of it runs on the game's logic thread, a few hundred objects at most a second; nothing per frame but a
// frame counter check.
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXConquest.h"
#include "W3DDevice/GameClient/GXTerrainWork.h"
#include "W3DDevice/GameClient/GXWorldStreamNet.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/Energy.h"					// a site's power plant: the enemy's grid down
#include "Common/MessageStream.h"		// the test aid's order (ZHE_CMAP=8)
#include "Common/Money.h"
#include "GameClient/Display.h"
#include "Common/NameKeyGenerator.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/Team.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/GameFont.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/ContainModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"		// NO_MAX_SHOTS_LIMIT

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern Int (*gxRadarStreamAreas)(Real *rects, Color *colors, Int max);	// W3DRadar.cpp
extern Bool (*gxWorldMapInput)(const GameMessage *msg);								// GameClient.cpp

namespace
{
GXConquest *s_radarOwner = nullptr;

const UnsignedInt kSecond = LOGICFRAMES_PER_SECOND;
const UnsignedInt kHoldFrames = 20 * LOGICFRAMES_PER_SECOND;		// a town's middle held alone this long is taken

// a garrison's kinds: the template, the people a town needs for it, its weight
struct Kind { const char *tmpl; Int minPeople; Int weight; };
const Kind kGLA[] = { { "GLAInfantryRebel", 0, 40 }, { "GLAInfantryTunnelDefender", 0, 25 }, { "GLAVehicleTechnical", 0, 15 },
	{ "GLAVehicleQuadCannon", 1500, 8 }, { "GLATankScorpion", 1500, 12 }, { "GLAVehicleRocketBuggy", 5000, 6 },
	{ "GLATankMarauder", 10000, 8 } };
const Kind kChina[] = { { "ChinaInfantryRedguard", 0, 40 }, { "ChinaInfantryTankHunter", 0, 25 }, { "ChinaTankGattling", 1500, 10 },
	{ "ChinaTankBattleMaster", 1500, 15 }, { "ChinaVehicleInfernoCannon", 5000, 5 }, { "ChinaTankOverlord", 10000, 6 } };
const Kind kUSA[] = { { "AmericaInfantryRanger", 0, 40 }, { "AmericaInfantryMissileDefender", 0, 25 }, { "AmericaVehicleHumvee", 0, 15 },
	{ "AmericaTankCrusader", 1500, 15 }, { "AmericaVehicleTomahawk", 5000, 4 }, { "AmericaTankPaladin", 10000, 8 } };
// a counterattack's kinds (the owner: tanks, rebels and the technical with its machine gun)
const Kind kGLAAttack[] = { { "GLATankScorpion", 0, 30 }, { "GLAInfantryRebel", 0, 30 }, { "GLAVehicleTechnical", 0, 25 },
	{ "GLAInfantryTunnelDefender", 0, 10 }, { "GLATankMarauder", 5000, 12 } };
const Kind kChinaAttack[] = { { "ChinaTankBattleMaster", 0, 35 }, { "ChinaInfantryRedguard", 0, 30 }, { "ChinaTankGattling", 0, 15 },
	{ "ChinaInfantryTankHunter", 0, 10 }, { "ChinaTankOverlord", 5000, 6 } };
const Kind kUSAAttack[] = { { "AmericaTankCrusader", 0, 35 }, { "AmericaInfantryRanger", 0, 30 }, { "AmericaVehicleHumvee", 0, 20 },
	{ "AmericaInfantryMissileDefender", 0, 10 }, { "AmericaTankPaladin", 5000, 8 } };
const WideChar *const kFactionName[3] = { L"GLA", L"China", L"USA" };
const char *const kFactionNameA[3] = { "GLA", "China", "USA" };

// the player's start, by army (USA, China, GLA): the command centre and builder, or the squad
const char *const kCommandCentre[3] = { "AmericaCommandCenter", "ChinaCommandCenter", "GLACommandCenter" };
const char *const kBuilder[3] = { "AmericaVehicleDozer", "ChinaVehicleDozer", "GLAInfantryWorker" };
const char *const kSquadUSA[] = { "AmericaVehicleHumvee", "AmericaVehicleHumvee", "AmericaTankCrusader", "AmericaTankCrusader",
	"AmericaInfantryRanger", "AmericaInfantryRanger", "AmericaInfantryRanger", "AmericaInfantryRanger", "AmericaInfantryMissileDefender",
	"AmericaInfantryMissileDefender" };
const char *const kSquadChina[] = { "ChinaTankBattleMaster", "ChinaTankBattleMaster", "ChinaTankBattleMaster", "ChinaInfantryRedguard",
	"ChinaInfantryRedguard", "ChinaInfantryRedguard", "ChinaInfantryRedguard", "ChinaInfantryTankHunter", "ChinaInfantryTankHunter",
	"ChinaInfantryTankHunter" };
const char *const kSquadGLA[] = { "GLAVehicleTechnical", "GLAVehicleTechnical", "GLATankScorpion", "GLATankScorpion",
	"GLAInfantryRebel", "GLAInfantryRebel", "GLAInfantryRebel", "GLAInfantryRebel", "GLAInfantryTunnelDefender",
	"GLAInfantryTunnelDefender" };

// BOSS TOWNS (ZeroHourEarth 27/11/2026, the owner): a few of the region's biggest enemy towns are held by one of the
// special generals, heavily fortified with his own units and defences; the first time one is taken, the player gets
// that general's builder (and so his buildings, units and powers) and two general's points. The first two kinds are
// infantry (a boss town's reinforcements); `crew` mans its bunkers / fire bases.
struct Boss
{
	Int faction;									///< 0 GLA, 1 China, 2 USA (the town's army)
	const WideChar *title;
	const char *dozer;
	Kind units[5];
	const char *defence[2];				///< alternated; the second is manned by `crew` (not GLA)
	const char *crew;
	const char *base[4];					///< every boss town has all four (a barracks among them: its reinforcements)
	const char *trap;							///< GLA: demo traps round the middle
};
const Boss kBosses[] = {
	{ 2, L"AIR FORCE GENERAL", "AirF_AmericaVehicleDozer",
		{ { "AirF_AmericaInfantryRanger", 0, 30 }, { "AirF_AmericaInfantryMissileDefender", 0, 25 }, { "AirF_AmericaVehicleComanche", 0, 20 },
			{ "AirF_AmericaVehicleHumvee", 0, 15 }, { "AirF_AmericaTankAvenger", 0, 10 } },
		{ "AirF_AmericaPatriotBattery", "AirF_AmericaFireBase" }, "AirF_AmericaInfantryRanger",
		{ "AirF_AmericaCommandCenter", "AirF_AmericaBarracks", "AirF_AmericaAirfield", "AirF_AmericaPowerPlant" }, nullptr },
	{ 2, L"LASER GENERAL", "Lazr_AmericaVehicleDozer",
		{ { "Lazr_AmericaInfantryRanger", 0, 25 }, { "Lazr_AmericaInfantryMissileDefender", 0, 20 }, { "Lazr_AmericaTankCrusader", 0, 25 },
			{ "Lazr_AmericaTankPaladin", 0, 15 }, { "Lazr_AmericaTankAvenger", 0, 15 } },
		{ "Lazr_AmericaPatriotBattery", "Lazr_AmericaFireBase" }, "Lazr_AmericaInfantryRanger",
		{ "Lazr_AmericaCommandCenter", "Lazr_AmericaBarracks", "Lazr_AmericaWarFactory", "Lazr_AmericaPowerPlant" }, nullptr },
	{ 2, L"SUPERWEAPON GENERAL", "SupW_AmericaVehicleDozer",
		{ { "SupW_AmericaInfantryRanger", 0, 25 }, { "SupW_AmericaInfantryMissileDefender", 0, 25 }, { "SupW_AmericaTankCrusader", 0, 20 },
			{ "SupW_AmericaTankPaladin", 0, 15 }, { "SupW_AmericaVehicleTomahawk", 0, 15 } },
		{ "SupW_AmericaPatriotBattery", "SupW_AmericaFireBase" }, "SupW_AmericaInfantryRanger",
		{ "SupW_AmericaCommandCenter", "SupW_AmericaBarracks", "SupW_AmericaParticleCannonUplink", "SupW_AmericaPowerPlant" }, nullptr },
	{ 1, L"TANK GENERAL", "Tank_ChinaVehicleDozer",
		{ { "Tank_ChinaInfantryRedguard", 0, 15 }, { "Tank_ChinaInfantryTankHunter", 0, 15 }, { "Tank_ChinaTankBattleMaster", 0, 30 },
			{ "Tank_ChinaTankEmperor", 0, 20 }, { "Tank_ChinaTankDragon", 0, 20 } },
		{ "Tank_ChinaGattlingCannon", "Tank_ChinaBunker" }, "Tank_ChinaInfantryRedguard",
		{ "Tank_ChinaCommandCenter", "Tank_ChinaBarracks", "Tank_ChinaWarFactory", "Tank_ChinaPowerPlant" }, nullptr },
	{ 1, L"INFANTRY GENERAL", "Infa_ChinaVehicleDozer",
		{ { "Infa_ChinaInfantryMiniGunner", 0, 35 }, { "Infa_ChinaInfantryTankHunter", 0, 25 }, { "Infa_ChinaVehicleTroopCrawler", 0, 15 },
			{ "Infa_ChinaTankGattling", 0, 15 }, { "Infa_ChinaVehicleInfernoCannon", 0, 10 } },
		{ "Infa_ChinaGattlingCannon", "Infa_ChinaBunker" }, "Infa_ChinaInfantryMiniGunner",
		{ "Infa_ChinaCommandCenter", "Infa_ChinaBarracks", "Infa_ChinaPropagandaCenter", "Infa_ChinaPowerPlant" }, nullptr },
	{ 1, L"NUKE GENERAL", "Nuke_ChinaVehicleDozer",
		{ { "Nuke_ChinaInfantryRedguard", 0, 25 }, { "Nuke_ChinaInfantryTankHunter", 0, 20 }, { "Nuke_ChinaTankBattleMaster", 0, 25 },
			{ "Nuke_ChinaTankOverlord", 0, 15 }, { "Nuke_ChinaVehicleNukeLauncher", 0, 15 } },
		{ "Nuke_ChinaGattlingCannon", "Nuke_ChinaBunker" }, "Nuke_ChinaInfantryRedguard",
		{ "Nuke_ChinaCommandCenter", "Nuke_ChinaBarracks", "Nuke_ChinaNuclearMissileLauncher", "Nuke_ChinaPowerPlant" }, nullptr },
	{ 0, L"TOXIN GENERAL", "Chem_GLAInfantryWorker",
		{ { "Chem_GLAInfantryRebel", 0, 30 }, { "Chem_GLAInfantryTunnelDefender", 0, 20 }, { "Chem_GLAVehicleToxinTruck", 0, 20 },
			{ "Chem_GLATankScorpion", 0, 15 }, { "Chem_GLATankMarauder", 0, 15 } },
		{ "Chem_GLAStingerSite", "Chem_GLATunnelNetwork" }, nullptr,
		{ "Chem_GLACommandCenter", "Chem_GLABarracks", "Chem_GLAPalace", "Chem_GLAArmsDealer" }, "Chem_GLADemoTrap" },
	{ 0, L"DEMOLITION GENERAL", "Demo_GLAInfantryWorker",
		{ { "Demo_GLAInfantryRebel", 0, 30 }, { "Demo_GLAInfantryTerrorist", 0, 15 }, { "Demo_GLAVehicleBombTruck", 0, 15 },
			{ "Demo_GLATankScorpion", 0, 20 }, { "Demo_GLAVehicleTechnical", 0, 20 } },
		{ "Demo_GLAStingerSite", "Demo_GLATunnelNetwork" }, nullptr,
		{ "Demo_GLACommandCenter", "Demo_GLABarracks", "Demo_GLAPalace", "Demo_GLAArmsDealer" }, "Demo_GLADemoTrap" },
	{ 0, L"STEALTH GENERAL", "Slth_GLAInfantryWorker",
		{ { "Slth_GLAInfantryRebel", 0, 30 }, { "Slth_GLAInfantryTunnelDefender", 0, 20 }, { "Slth_GLAVehicleRocketBuggy", 0, 20 },
			{ "Slth_GLATankScorpion", 0, 15 }, { "Slth_GLAVehicleQuadCannon", 0, 15 } },
		{ "Slth_GLAStingerSite", "Slth_GLATunnelNetwork" }, nullptr,
		{ "Slth_GLACommandCenter", "Slth_GLABarracks", "Slth_GLAPalace", "Slth_GLAArmsDealer" }, "Slth_GLADemoTrap" },
};
const Int kBossCount = (Int)(sizeof(kBosses) / sizeof(kBosses[0]));

Real difficultyScale(Int d)
{
	return d == GXWorldSettings::Z_EASY ? 0.6f : d == GXWorldSettings::Z_HARD ? 1.5f : 1.0f;
}

const Kind *kindsOf(Int faction, Int *count)
{
	if (faction == 1) { *count = (Int)(sizeof(kChina) / sizeof(kChina[0])); return kChina; }
	if (faction == 2) { *count = (Int)(sizeof(kUSA) / sizeof(kUSA[0])); return kUSA; }
	*count = (Int)(sizeof(kGLA) / sizeof(kGLA[0]));
	return kGLA;
}

Bool counts(Object *o)
{
	// a hidden trap or mine does not hold a town (the player could not find it)
	if (o == nullptr || o->isEffectivelyDead() || o->isKindOf(KINDOF_PROJECTILE) || o->isKindOf(KINDOF_INERT) ||
			o->isKindOf(KINDOF_DEMOTRAP) || o->isKindOf(KINDOF_MINE) || o->isKindOf(KINDOF_BOOBY_TRAP) ||
			(o->getAIUpdateInterface() == nullptr && !o->isKindOf(KINDOF_STRUCTURE))) return FALSE;
	if (GXTerrainWork::isWire(o)) return FALSE;		// (12/12/2026: nor does barbed wire on a wall)
	// a building's own crew that it makes again and again (a stinger site's soldiers): the building counts, not they
	if (o->getProducerID() != INVALID_ID && !o->isKindOf(KINDOF_STRUCTURE)) {
		Object *maker = TheGameLogic->findObjectByID(o->getProducerID());
		if (maker != nullptr && maker->isKindOf(KINDOF_SPAWNS_ARE_THE_WEAPONS)) return FALSE;
	}
	return TRUE;
}
}

Player *GXConquest::enemy() const { return ThePlayerList != nullptr ? ThePlayerList->findPlayerWithNameKey(NAMEKEY("Enemy")) : nullptr; }
Player *GXConquest::player() const { return ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr; }

UnsignedInt GXConquest::rnd(UnsignedInt n)
{
	m_roll = m_roll * 1664525u + 1013904223u;
	return n > 0 ? (m_roll >> 8) % n : 0;
}

void GXConquest::log(const char *format, ...)
{
	if (m_host == nullptr) return;
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	m_host->conquestLog(text);
}

void GXConquest::notice(const UnicodeString &text, Int seconds)
{
	m_notice = text;
	m_noticeUntil = TheGameLogic->getFrame() + (UnsignedInt)seconds * kSecond;
}

// ------------------------------------------------------------------------------------------------ start / end
void GXConquest::start(GXConquestHost *host, const GXWorldSettings &settings)
{
	end();
	m_host = host;
	m_settings = settings;
	if (!settings.conquest() || host == nullptr) return;
	Player *me = player();
	if (enemy() == nullptr || me == nullptr) {
		log("conquest: the base map has no Enemy side (not the C variant): no conquest");
		return;
	}
	m_active = TRUE;
	m_startFrame = TheGameLogic->getFrame();
	m_lastIncome = m_lastCheck = m_lastEnemyOrder = m_startFrame;
	// the first counterattack after 5 minutes (easy 8, hard 3)
	const Int firstMin = settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 8 : settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 3 : 5;
	m_nextAttack = m_startFrame + (UnsignedInt)firstMin * 60 * kSecond;
	{
		const char *v = getenv("ZHE_CATTACK");		// a test aid: the first counterattack's warning at this second
		if (v != nullptr && atoi(v) > 0) m_nextAttack = m_startFrame + (UnsignedInt)atoi(v) * kSecond;
	}
	double sx = 0.0, sy = 0.0;
	host->conquestSpawnPoint(&sx, &sy);
	m_roll = (UnsignedInt)((Int)sx * 31 + (Int)sy) | 1u;
	Money *money = me->getMoney();
	if (money != nullptr) {
		money->withdraw(money->countMoney(), FALSE);
		money->deposit(settings.conquestStart == GXWorldSettings::START_SQUAD ? 2000u : 5000u, FALSE, FALSE);
	}
	gxRadarStreamAreas = &GXConquest::radarAreas;
	s_radarOwner = this;
	s_current = this;
	gxWorldMapInput = &GXConquest::mapInput;
	m_mapAlpha = 0.0f;
	m_mapPinned = FALSE;
	m_mapZoom = 1.0f;
	m_tiltOwned = FALSE;
	m_tiltNow = m_mapZoomWant = m_camWant = 0.0f;
	m_zoomAnchored = m_mapEaseFollow = FALSE;
	m_mapFollow = TRUE;
	m_mapDragging = m_mapDragged = FALSE;
	m_lastMarch = 0;
	m_pictureAsked = FALSE;
	m_picture.rgb.clear();
	m_detail.rgb.clear();
	m_detailWaiting = FALSE;
	m_detailAskedAt = 0;
	m_bakeAsked = FALSE;
	m_bakeDone = m_bakeTotal = 0;
	m_bakeState = -1;
	m_mapHold = FALSE;
	if (host->conquestServerProtocol() < 6) {
		notice(UnicodeString(L"The world server is too old for the conquest: start the new one (worldserver/server.py)."), 30);
		log("conquest: the server speaks protocol %u, the conquest needs 6", host->conquestServerProtocol());
	}
	log("conquest: started - army %d, enemy %d, difficulty %d, start %d, region %d km, counterattacks %d, cap %d",
		settings.conquestArmy, settings.conquestEnemy, settings.conquestDifficulty, settings.conquestStart, settings.conquestRegionKm,
		settings.conquestCounter ? 1 : 0, settings.conquestEnemyCap);
}

void GXConquest::end()
{
	if (s_radarOwner == this) {
		s_radarOwner = nullptr;
		if (gxRadarStreamAreas == &GXConquest::radarAreas) gxRadarStreamAreas = nullptr;
	}
	if (s_current == this) {
		s_current = nullptr;
		if (gxWorldMapInput == &GXConquest::mapInput) gxWorldMapInput = nullptr;
	}
	mapTilt(0.0f);		// the player's own pitch back
	mapEnd();
	for (size_t i = 0; i < m_hud.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_hud[i]);
	}
	m_hud.clear();
	for (size_t i = 0; i < m_labels.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_labels[i]);
	}
	m_labels.clear();
	for (size_t i = 0; i < m_marks.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_marks[i]);
	}
	m_marks.clear();
	m_towns.clear();
	m_landOwner.clear();
	m_landTowns = 0;
	m_active = m_regionAsked = m_regionHave = m_startPlaced = m_won = m_defeated = m_testDone = FALSE;
	m_attack = Attack();
	m_sitesAsked = m_sitesHave = FALSE;
	m_sitesRid = 0;
	m_sitesAskedAt = 0;
	for (Int k = 0; k < SITE_KINDS; ++k) m_siteTick[k] = 0;
	m_reserves = 0.0f;
	m_nextCommand = m_lastReserves = m_lastBattleNotice = m_lastApproachNotice = 0;
	m_armiesSent = 0;
	m_income = m_earned = m_taken = m_lost = 0;
	m_noticeUntil = 0;
	m_notice.clear();
	m_host = nullptr;
}

// ------------------------------------------------------------------------------------------------ the towns
void GXConquest::regionReply(unsigned int rid, const std::string &body)
{
	if (!m_active || rid != m_regionRid || m_regionHave) return;
	const unsigned char *p = (const unsigned char *)body.data(), *end = p + body.size();
	auto take = [&](void *dst, size_t n) { if ((size_t)(end - p) < n) { p = end; return false; } memcpy(dst, p, n); p += n; return true; };
	unsigned short n = 0;
	if (!take(&n, 2)) return;
	const Real scale = difficultyScale(m_settings.conquestDifficulty);
	for (unsigned short i = 0; i < n; ++i) {
		double x = 0.0, y = 0.0;
		unsigned int people = 0;
		unsigned char kind = 2, home = 0;
		unsigned short len = 0;
		if (!take(&x, 8) || !take(&y, 8) || !take(&people, 4) || !take(&kind, 1) || !take(&home, 1) || !take(&len, 2)) break;
		if ((size_t)(end - p) < len) break;
		const std::string name((const char *)p, len);
		p += len;
		Town t;
		t.ax = x;
		t.ay = y;
		t.people = (Int)people;
		t.kind = kind;
		t.name = GXWorldUtf8ToWide(name);
		t.nameUtf8 = name;
		t.owner = home ? OWNER_PLAYER : OWNER_ENEMY;
		t.garrisoned = home != 0;
		// whose army holds it: the menu's, or (MIXED) the town's own pick by its name
		if (m_settings.conquestEnemy == GXWorldSettings::ENEMY_MIXED) {
			UnsignedInt h = 2166136261u;
			for (size_t k = 0; k < name.size(); ++k) h = (h ^ (unsigned char)name[k]) * 16777619u;
			t.faction = (Int)(h % 3u);
		} else {
			t.faction = m_settings.conquestEnemy == GXWorldSettings::ENEMY_CHINA ? 1 : m_settings.conquestEnemy == GXWorldSettings::ENEMY_USA ? 2 : 0;
		}
		t.radius = sqrtf((Real)t.people) * 12.0f;
		t.radius = t.radius < 500.0f ? 500.0f : t.radius > 2000.0f ? 2000.0f : t.radius;
		(void)scale;
		m_towns.push_back(t);
		log("conquest: town %s, %d people, %s%s", name.c_str(), t.people, home ? "yours" : "the enemy's, ",
			home ? "" : (t.faction == 1 ? "China" : t.faction == 2 ? "USA" : "GLA"));
	}
	m_regionHave = TRUE;
	pickBosses();
	UnicodeString text;
	Int bosses = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].boss >= 0) ++bosses;
	text.format(L"CONQUEST: %d towns within %d km belong to the enemy - take them!  %d are held by special generals: take one, "
		L"get his builder.", (Int)m_towns.size() - 1, m_settings.conquestRegionKm, bosses);
	notice(text, 10);
}

const WideChar *GXConquest::bossTitle(Int boss)
{
	return boss >= 0 && boss < kBossCount ? kBosses[boss].title : L"";
}

/** THE BOSS TOWNS: 1 (10 km), 2 (15), 3 (25) or 5 (50 km) of the biggest enemy towns of 1000 people or more, spread
apart (a third of the region's radius at least, while there are towns enough), each held by a special general of the
town's army - all three of an army's before one comes again. ZHE_CBOSS=<n> makes the n nearest towns bosses
instead (a test aid). */
void GXConquest::pickBosses()
{
	const Int km = m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15;
	Int want = km <= 10 ? 1 : km <= 15 ? 2 : km <= 25 ? 3 : 5;
	std::vector<size_t> order;
	for (size_t i = 1; i < m_towns.size(); ++i) {
		if (m_towns[i].owner == OWNER_ENEMY && m_towns[i].site == SITE_NONE && m_towns[i].people >= 1000) order.push_back(i);
	}
	const char *test = getenv("ZHE_CBOSS");
	const Bool nearest = test != nullptr && atoi(test) > 0;
	if (nearest) want = atoi(test);
	const double hx = m_towns.empty() ? 0.0 : m_towns[0].ax, hy = m_towns.empty() ? 0.0 : m_towns[0].ay;
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
		if (nearest) {
			const double da = (m_towns[a].ax - hx) * (m_towns[a].ax - hx) + (m_towns[a].ay - hy) * (m_towns[a].ay - hy);
			const double db = (m_towns[b].ax - hx) * (m_towns[b].ax - hx) + (m_towns[b].ay - hy) * (m_towns[b].ay - hy);
			return da < db;
		}
		return m_towns[a].people > m_towns[b].people;
	});
	const double apart = nearest ? 0.0 : km * 4000.0 / 3.0;		// world units (4 a metre)
	Int next[3] = { (Int)rnd(3), (Int)rnd(3), (Int)rnd(3) };		// each army's generals in turn, from a random one
	Int made = 0;
	for (Int pass = 0; pass < 2 && made < want; ++pass) {
		for (size_t k = 0; k < order.size() && made < want; ++k) {
			Town &t = m_towns[order[k]];
			if (t.boss >= 0) continue;
			Bool tooClose = FALSE;
			for (size_t j = 0; j < m_towns.size() && pass == 0; ++j) {
				if (m_towns[j].boss < 0) continue;
				const double dx = m_towns[j].ax - t.ax, dy = m_towns[j].ay - t.ay;
				if (dx * dx + dy * dy < apart * apart) tooClose = TRUE;
			}
			if (tooClose) continue;		// (the second pass takes the biggest left, apart or not)
			// the army's three generals: GLA 6..8, China 3..5, USA 0..2
			const Int first = t.faction == 0 ? 6 : t.faction == 1 ? 3 : 0;
			t.boss = first + next[t.faction] % 3;
			++next[t.faction];
			++made;
			log("conquest: BOSS town %s (%d people) - %s", t.nameUtf8.c_str(), t.people, kBosses[t.boss].dozer);
		}
	}
}

/** A boss town taken the first time: its general's builder at its middle, and two general's points. */
void GXConquest::bossReward(Town &t)
{
	if (t.boss < 0 || t.bossRewarded) return;
	t.bossRewarded = TRUE;
	const Boss &b = kBosses[t.boss];
	Player *me = player();
	Coord3D mid, at;
	Object *dozer = nullptr;
	if (me != nullptr && m_host->conquestToWindow(t.ax, t.ay, 0.0f, &mid) &&
			(findSpot(mid, 0.0f, t.radius * 0.4f, 12.0f, &at) || findSpot(mid, 0.0f, t.radius * 0.8f, 8.0f, &at))) {
		dozer = spawn(b.dozer, me, at, 0.0f);
	}
	if (me != nullptr) me->addSciencePurchasePoints(2);
	UnicodeString text;
	if (dozer != nullptr) text.format(L"THE %ls IS BEATEN!  His builder is yours (at %ls) - build his base!  +2 general's points",
		b.title, t.name.c_str());
	else text.format(L"THE %ls IS BEATEN!  +2 general's points", b.title);
	notice(text, 15);
	log("conquest: boss %s beaten - %s %s", t.nameUtf8.c_str(), b.dozer, dozer != nullptr ? "given" : "NOT placed");
}

// ------------------------------------------------------------------------------------------------ the sites
const WideChar *GXConquest::siteName(Int kind)
{
	static const WideChar *const kNames[SITE_KINDS] = { L"Town", L"Power plant", L"Airfield", L"Military base", L"Works",
		L"Hospital", L"Radio mast", L"Station" };
	return kind >= 0 && kind < SITE_KINDS ? kNames[kind] : L"Site";
}

/** $ a minute a site of the player's pays (a town pays by its people). */
Int GXConquest::siteIncome(Int kind)
{
	static const Int kIncome[SITE_KINDS] = { 0, 100, 120, 60, 220, 40, 40, 90 };
	return kind > 0 && kind < SITE_KINDS ? kIncome[kind] : 0;
}

Int GXConquest::sitesOwned(Int kind, Int owner) const
{
	Int n = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].site == kind && m_towns[i].owner == owner) ++n;
	return n;
}

/** R_SITES: <BH> status, n; n * <ddBf> x, y, kind, size (m), then the name. Each becomes a place of the region like a
town - garrisoned, taken, held - with its own effect (siteEffects). A site in the home town's reach is the player's. */
void GXConquest::sitesReply(unsigned int rid, const std::string &body)
{
	if (!m_active || rid != m_sitesRid || m_sitesHave || !m_regionHave || m_towns.empty()) return;
	const unsigned char *p = (const unsigned char *)body.data(), *end = p + body.size();
	auto take = [&](void *dst, size_t n) { if ((size_t)(end - p) < n) { p = end; return false; } memcpy(dst, p, n); p += n; return true; };
	unsigned char status = 1;
	unsigned short n = 0;
	if (!take(&status, 1) || !take(&n, 2)) return;
	if (status != 0) { log("conquest: the sites are not known yet - asked again later"); return; }
	m_sitesHave = TRUE;
	// a town's worth of people per kind: its garrison, its outpost and defences are made by it (makeGarrison)
	static const Int kPeople[SITE_KINDS] = { 0, 1600, 2600, 3600, 900, 500, 400, 700 };
	const Town home = m_towns[0];
	Int added = 0;
	for (unsigned short i = 0; i < n; ++i) {
		double x = 0.0, y = 0.0;
		unsigned char kind = 0;
		float size = 0.0f;
		unsigned short len = 0;
		if (!take(&x, 8) || !take(&y, 8) || !take(&kind, 1) || !take(&size, 4) || !take(&len, 2)) break;
		if ((size_t)(end - p) < len) break;
		std::string name((const char *)p, len);
		p += len;
		if (kind == 0 || kind >= SITE_KINDS) continue;
		Town t;
		t.ax = x; t.ay = y;
		t.site = kind;
		t.people = kPeople[kind];
		t.kind = 2;
		t.radius = size * 4.0f * 1.2f;		// its grounds (4 units a metre) and a little round them
		t.radius = t.radius < 450.0f ? 450.0f : t.radius > 1400.0f ? 1400.0f : t.radius;
		t.blocked = TRUE;									// no roadblocks: a site is held at its gates
		// the nearest town: its army holds the site, and a nameless site goes by it ("Works by Breznicka")
		size_t nearest = 0;
		double best = 1.0e30;
		for (size_t k = 0; k < m_towns.size(); ++k) {
			if (m_towns[k].site != SITE_NONE) continue;
			const double dx = m_towns[k].ax - x, dy = m_towns[k].ay - y;
			if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; nearest = k; }
		}
		t.faction = m_towns[nearest].faction;
		std::wstring wname = GXWorldUtf8ToWide(name);
		if (wname == siteName(kind)) {
			wname += L" by ";
			wname += m_towns[nearest].name;
			name += " by " + m_towns[nearest].nameUtf8;
		} else if (kind == SITE_STATION || kind == SITE_AIRPORT) {
			// (named after their town: "Breznicka" twice on the map)
			wname += kind == SITE_STATION ? L" station" : L" airfield";
			name += kind == SITE_STATION ? " station" : " airfield";
		}
		t.name = wname;
		t.nameUtf8 = name;
		const double hx = x - home.ax, hy = y - home.ay;
		static const Bool s_give = getenv("ZHE_CGIVESITES") != nullptr && getenv("ZHE_CGIVESITES")[0] == '1';	// a test aid: all the player's
		const Bool mine = s_give || hx * hx + hy * hy < (double)(home.radius * 1.5f) * (home.radius * 1.5f);
		t.owner = mine ? OWNER_PLAYER : OWNER_ENEMY;
		t.garrisoned = mine;
		m_towns.push_back(t);
		++added;
		log("conquest: site %s (%ls), radius %.0f, %s", name.c_str(), siteName(kind), t.radius, mine ? "yours" : "the enemy's");
	}
	m_landTowns = 0;		// the map's lands are worked out again with the sites
	if (added > 0) {
		UnicodeString text;
		text.format(L"INTELLIGENCE: %d strategic sites in the region - power plants, airfields, works, masts... Take them: each one counts!", added);
		notice(text, 10);
	}
}

/** Once a second: what the player's sites do (and the enemy's, against him). */
void GXConquest::siteEffects()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	Player *me = player(), *e = enemy();
	if (me == nullptr || e == nullptr) return;
	// POWER: holding as many of the region's power plants as the enemy (at least one), the enemy's grid is down - its
	// powered defences (Patriots, Gattling cannons on its plants) go dark everywhere
	const Int powerMine = sitesOwned(SITE_POWER, OWNER_PLAYER), powerTheirs = sitesOwned(SITE_POWER, OWNER_ENEMY);
	if (powerMine > 0 && powerMine >= powerTheirs && e->getEnergy() != nullptr) e->getEnergy()->setPowerSabotagedTillFrame(now + 3 * kSecond);
	auto army = [&]() { return m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0; };
	// a unit for the player at a site: in the window, made there; off it, on the map (parked)
	auto deliver = [&](const Town &t, const char *tmpl) {
		Coord3D mid, at;
		if (m_host->conquestToWindow(t.ax, t.ay, 300.0f, &mid) && m_host->conquestGroundReady(t.ax, t.ay, 300.0f)) {
			if (findSpot(mid, 40.0f, 300.0f, 10.0f, &at)) spawn(tmpl, me, at, 0.0f);
		} else {
			m_host->conquestAddParked(me->getPlayerIndex(), tmpl, t.ax + (double)((Int)rnd(240) - 120), t.ay + (double)((Int)rnd(240) - 120),
				FALSE, 0.0, 0.0);
		}
	};
	static const char *const kPara[3] = { "AmericaInfantryRanger", "ChinaInfantryTankHunter", "GLAInfantryRebel" };
	static const char *const kArmour[3] = { "AmericaTankCrusader", "ChinaTankBattleMaster", "GLATankScorpion" };
	for (size_t i = 0; i < m_towns.size(); ++i) {
		Town &t = m_towns[i];
		if (t.site == SITE_NONE || t.owner != OWNER_PLAYER) continue;
		// AIRFIELD: an airlift every 3 minutes - four soldiers landed at it
		if (t.site == SITE_AIRPORT && (m_siteTick[SITE_AIRPORT] == 0 || now - m_siteTick[SITE_AIRPORT] >= 180 * kSecond)) {
			m_siteTick[SITE_AIRPORT] = now;
			for (Int k = 0; k < 4; ++k) deliver(t, kPara[army()]);
			UnicodeString text;
			text.format(L"AIRLIFT: 4 soldiers landed at %ls.", t.name.c_str());
			notice(text, 6);
			log("conquest: airlift at %s", t.nameUtf8.c_str());
		}
		// MILITARY BASE: its depots - two tanks every 4 minutes
		if (t.site == SITE_MILITARY && (m_siteTick[SITE_MILITARY] == 0 || now - m_siteTick[SITE_MILITARY] >= 240 * kSecond)) {
			m_siteTick[SITE_MILITARY] = now;
			for (Int k = 0; k < 2; ++k) deliver(t, kArmour[army()]);
			UnicodeString text;
			text.format(L"%ls's depots: 2 tanks ready for you.", t.name.c_str());
			notice(text, 6);
			log("conquest: tanks from %s", t.nameUtf8.c_str());
		}
	}
	// HOSPITAL: every 5 s the player's units round each of his hospitals get back a twentieth of their health
	if (now - m_siteTick[SITE_HOSPITAL] >= 5 * kSecond) {
		m_siteTick[SITE_HOSPITAL] = now;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			const Town &t = m_towns[i];
			if (t.site != SITE_HOSPITAL || t.owner != OWNER_PLAYER) continue;
			m_host->conquestHealParked(me->getPlayerIndex(), t.ax, t.ay, 12000.0f, 0.05f);
			Coord3D mid;
			if (!m_host->conquestToWindow(t.ax, t.ay, -1.0e9f, &mid) || ThePartitionManager == nullptr) continue;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, 3000.0f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
				if (o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->isEffectivelyDead()) continue;
				BodyModuleInterface *body = o->getBodyModule();
				if (body == nullptr || body->getHealth() >= body->getMaxHealth()) continue;
				Real add = body->getMaxHealth() * 0.05f;
				if (body->getHealth() + add > body->getMaxHealth()) add = body->getMaxHealth() - body->getHealth();
				body->internalChangeHealth(add);
			}
		}
	}
}

/** Free ground for something `half` units across each way: the pathfinder's cells clear (no building, no water,
no cliff), the ground about level. */
Bool GXConquest::clearSpot(const Coord3D &c, Real half) const
{
	if (TheAI == nullptr || TheAI->pathfinder() == nullptr) return FALSE;
	Pathfinder *pf = TheAI->pathfinder();
	Real zMin = 1.0e9f, zMax = -1.0e9f;
	const Real step = half > 30.0f ? 15.0f : 10.0f;
	for (Real dy = -half; dy <= half + 0.01f; dy += step) {
		for (Real dx = -half; dx <= half + 0.01f; dx += step) {
			Coord3D q; q.x = c.x + dx; q.y = c.y + dy; q.z = 0.0f;
			PathfindCell *cell = pf->getClippedCell(LAYER_GROUND, &q);
			if (cell == nullptr || cell->getType() != PathfindCell::CELL_CLEAR) return FALSE;
			const Real z = TheTerrainLogic->getGroundHeight(q.x, q.y);
			zMin = z < zMin ? z : zMin;
			zMax = z > zMax ? z : zMax;
		}
	}
	return zMax - zMin < (half > 30.0f ? 25.0f : 40.0f);
}

/** A free spot between minR and maxR of `around` (window units), tried at pseudo-random points. */
Bool GXConquest::findSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out)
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

Object *GXConquest::spawn(const char *tmplName, Player *owner, const Coord3D &at, Real angle)
{
	const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(tmplName), FALSE);
	if (tmpl == nullptr || owner == nullptr) {
		log("conquest: no template %s", tmplName);
		return nullptr;
	}
	Object *obj = TheThingFactory->newObject(tmpl, owner->getDefaultTeam());
	if (obj == nullptr) return nullptr;
	Coord3D p = at;
	p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
	obj->setOrientation(angle);
	obj->setPosition(&p);
	if (obj->isKindOf(KINDOF_STRUCTURE) && TheAI != nullptr && TheAI->pathfinder() != nullptr)
		TheAI->pathfinder()->addObjectToPathfindMap(obj);
	return obj;
}

/** The player's start: a command centre and a builder, or a squad - on free level ground near the spawn. */
Bool GXConquest::placeStart()
{
	double sx = 0.0, sy = 0.0;
	m_host->conquestSpawnPoint(&sx, &sy);
	Coord3D at;
	if (!m_host->conquestToWindow(sx, sy, 400.0f, &at) || !m_host->conquestGroundReady(sx, sy, 600.0f)) return FALSE;
	Player *me = player();
	const Int army = m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0;
	Coord3D base = at;
	if (m_settings.conquestStart == GXWorldSettings::START_BASE) {
		// the command centre: the nearest free level square 140 units across, out to 400 m
		Bool found = FALSE;
		for (Real r = 0.0f; r <= 1600.0f && !found; r += 80.0f) {
			const Int tries = r < 1.0f ? 1 : 12;
			for (Int k = 0; k < tries && !found; ++k) {
				Coord3D c = at;
				c.x += cosf(k * 0.5236f) * r;
				c.y += sinf(k * 0.5236f) * r;
				if (clearSpot(c, 70.0f)) { base = c; found = TRUE; }
			}
		}
		if (!found) log("conquest: no free ground for the command centre near the start - put where the start is");
		spawn(kCommandCentre[army], me, base, 0.0f);
		Coord3D d;
		if (findSpot(base, 160.0f, 260.0f, 8.0f, &d)) spawn(kBuilder[army], me, d, 0.0f);
		if (army == 2 && findSpot(base, 160.0f, 260.0f, 8.0f, &d)) spawn(kBuilder[army], me, d, 0.0f);	// GLA: two workers
	} else {
		const char *const *squad = army == 1 ? kSquadChina : army == 2 ? kSquadGLA : kSquadUSA;
		for (Int i = 0; i < 10; ++i) {
			Coord3D d;
			if (findSpot(at, 40.0f, 260.0f, 10.0f, &d)) spawn(squad[i], me, d, 0.0f);
		}
	}
	if (TheTacticalView != nullptr) TheTacticalView->lookAt(&base);
	log("conquest: the start placed (%s)", m_settings.conquestStart == GXWorldSettings::START_BASE ? "base" : "squad");
	return TRUE;
}

Int GXConquest::enemyUnitsInGame() const
{
	Player *e = enemy();
	Int n = 0;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() == e && !o->isEffectivelyDead() && o->getAIUpdateInterface() != nullptr) ++n;
	}
	return n;
}

/** A town's garrison: made once, when the window has it and its ground. */
void GXConquest::makeGarrison(Town &t)
{
	Coord3D mid;
	if (!m_host->conquestToWindow(t.ax, t.ay, 200.0f, &mid) || !m_host->conquestGroundReady(t.ax, t.ay, t.radius)) return;
	t.garrisoned = TRUE;
	Int want = (Int)floorf((4.0f + sqrtf((Real)t.people) / 2.5f) * difficultyScale(m_settings.conquestDifficulty) + 0.5f);
	want = want < 5 ? 5 : want > 60 ? 60 : want;
	const Boss *boss = t.boss >= 0 && t.boss < kBossCount ? &kBosses[t.boss] : nullptr;
	if (boss != nullptr) want = want * 2 < 25 ? 25 : want * 2 > 100 ? 100 : want * 2;		// a boss: twice, 25..100
	const Int room = m_settings.conquestEnemyCap - enemyUnitsInGame();
	if (want > room) want = room > 0 ? room : 0;
	Int kinds = 0;
	const Kind *table = kindsOf(t.faction, &kinds);
	if (boss != nullptr) { table = boss->units; kinds = 5; }
	Int total = 0;
	for (Int k = 0; k < kinds; ++k) if (t.people >= table[k].minPeople) total += table[k].weight;
	Player *e = enemy();
	Int made = 0;
	for (Int i = 0; i < want && total > 0; ++i) {
		Int roll = (Int)rnd((UnsignedInt)total);
		const Kind *pick = &table[0];
		for (Int k = 0; k < kinds; ++k) {
			if (t.people < table[k].minPeople) continue;
			if (roll < table[k].weight) { pick = &table[k]; break; }
			roll -= table[k].weight;
		}
		Coord3D at;
		if (!findSpot(mid, t.radius * 0.1f, t.radius * 0.75f, 10.0f, &at)) continue;
		Object *o = spawn(pick->tmpl, e, at, (Real)rnd(628) / 100.0f);
		if (o == nullptr) continue;
		++made;
		AIUpdateInterface *ai = o->getAIUpdateInterface();
		if (ai == nullptr) continue;
		// a quarter of the infantry holds a house of the town (one with room), the rest guards where it stands
		if (o->isKindOf(KINDOF_INFANTRY) && rnd(4) == 0 && ThePartitionManager != nullptr) {
			Object *best = nullptr;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, 400.0f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *b = iter->first(); b != nullptr; b = iter->next()) {
				ContainModuleInterface *c = b->getContain();
				if (!b->isKindOf(KINDOF_STRUCTURE) || c == nullptr || !c->isGarrisonable() || b->isEffectivelyDead()) continue;
				if (c->getContainMax() > 0 && (Int)c->getContainCount() >= c->getContainMax()) continue;
				best = b;
				break;
			}
			if (best != nullptr) { ai->aiEnter(best, CMD_FROM_AI); continue; }
		}
		ai->aiGuardPosition(&at, GUARDMODE_NORMAL, CMD_FROM_AI);
	}
	// THE OUTPOST: the enemy's buildings in the town, by its size - barracks in every one (its reinforcements come from
	// them: no barracks, none), a supply depot from 800 people, a factory and a power plant from 1500, more from 5000.
	// They do nothing else (the enemy has no AI that builds), but a town is not taken while one stands.
	static const char *const kBase[3][5] = {
		{ "GLABarracks", "GLASupplyStash", "GLAArmsDealer", "GLAPalace", "GLASupplyStash" },
		{ "ChinaBarracks", "ChinaSupplyCenter", "ChinaWarFactory", "ChinaPowerPlant", "ChinaPowerPlant" },
		{ "AmericaBarracks", "AmericaSupplyCenter", "AmericaWarFactory", "AmericaPowerPlant", "AmericaPowerPlant" } };
	static const Int kBaseFrom[5] = { 0, 800, 1500, 1500, 5000 };
	Int buildings = 0;
	for (Int i = 0; i < 5; ++i) {
		// a boss town: its general's four (and a second power plant: his patriots / cannons and his superweapon)
		const char *what = boss == nullptr ? kBase[t.faction][i] : i < 4 ? boss->base[i] : t.faction != 0 ? boss->base[3] : nullptr;
		if (what == nullptr || (boss == nullptr && t.people < kBaseFrom[i])) continue;
		Coord3D at;
		if (!findSpot(mid, t.radius * 0.1f, t.radius * 0.8f, 60.0f, &at) && !findSpot(mid, t.radius * 0.1f, t.radius * 0.9f, 45.0f, &at)) continue;
		if (spawn(what, e, at, (Real)rnd(628) / 100.0f) != nullptr) ++buildings;
	}
	// DEFENCES: one from 800 people, one more each 3000 (at most 6). GLA: stinger sites, tunnels and demo traps; China:
	// gattling cannons and bunkers, America: patriots and fire bases (the powered ones run on the outpost's power plant;
	// a town too small for one gets the unpowered kind only); bunkers and fire bases manned by two of its infantry.
	static const char *const kDefence[3][3] = {
		{ "GLAStingerSite", "GLATunnelNetwork", "GLAStingerSite" },
		{ "ChinaGattlingCannon", "ChinaBunker", "ChinaGattlingCannon" },
		{ "AmericaPatriotBattery", "AmericaFireBase", "AmericaPatriotBattery" } };
	Int defences = 0;
	if (t.people >= 800 || boss != nullptr) {
		Int want2 = 1 + (t.people - 800) / 3000;
		want2 = want2 > 6 ? 6 : want2;
		if (boss != nullptr) want2 = want2 + 2 < 6 ? 6 : want2 + 2 > 8 ? 8 : want2 + 2;		// a boss: 6..8, all powered
		const Bool powered = t.faction == 0 || t.people >= kBaseFrom[3] || boss != nullptr;
		for (Int i = 0; i < want2; ++i) {
			const Int slot = boss != nullptr ? (i % 2 == 0 ? 0 : 1) : powered ? i % 3 : 1;
			const char *tmpl = boss != nullptr ? boss->defence[slot] : kDefence[t.faction][slot];
			Coord3D at;
			if (!findSpot(mid, t.radius * 0.15f, t.radius * 0.7f, 35.0f, &at)) continue;
			Object *d = spawn(tmpl, e, at, (Real)rnd(628) / 100.0f);
			if (d == nullptr) continue;
			++defences;
			if (t.faction == 0 || slot != 1) continue;
			const char *crew = boss != nullptr && boss->crew != nullptr ? boss->crew :
				t.faction == 1 ? "ChinaInfantryRedguard" : "AmericaInfantryRanger";
			for (Int k = 0; k < 2; ++k) {
				Coord3D p;
				if (!findSpot(at, 50.0f, 90.0f, 8.0f, &p)) continue;
				Object *c = spawn(crew, e, p, 0.0f);
				if (c != nullptr && c->getAIUpdateInterface() != nullptr) c->getAIUpdateInterface()->aiEnter(d, CMD_FROM_AI);
			}
		}
		// GLA: demo traps round the middle as well (one each 1500 people, at most 4)
		if (t.faction == 0) {
			Int traps = t.people / 1500 > 4 ? 4 : t.people / 1500;
			if (boss != nullptr) traps = 6;
			for (Int i = 0; i < traps; ++i) {
				Coord3D at;
				if (findSpot(mid, t.radius * 0.1f, t.radius * 0.5f, 12.0f, &at))
					spawn(boss != nullptr && boss->trap != nullptr ? boss->trap : "GLADemoTrap", e, at, 0.0f);
			}
		}
	}
	// GLA HOLDS THE MIDDLE (28/11/2026, the owner): a fifth of the townsfolk's houses round the outpost are held by its
	// fighters, put inside at once (riflemen and rocket men, up to 3 a house) - the quarter of the land in their hands.
	// They are on top of the garrison (t.garrison counts the units out in the town; these are counted by their house).
	Int housesHeld = 0, housed = 0;
	if (t.faction == 0 && ThePartitionManager != nullptr) {
		std::vector<Object *> houses;
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, t.radius * 0.6f, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *b = iter->first(); b != nullptr; b = iter->next()) {
			ContainModuleInterface *c = b->getContain();
			if (!b->isKindOf(KINDOF_STRUCTURE) || c == nullptr || !c->isGarrisonable() || b->isEffectivelyDead() ||
					c->getContainCount() > 0 || c->getContainMax() <= 0 || b->getControllingPlayer() == e || b->getTemplate() == nullptr) continue;
			const AsciiString &side = b->getTemplate()->getDefaultOwningSide();
			if (!side.isEmpty() && side.compareNoCase("Civilian") != 0) continue;
			houses.push_back(b);
		}
		Int take = ((Int)houses.size() + 4) / 5;		// 20 %, at least one where there is one
		for (Int i = 0; i < take && !houses.empty(); ++i) {
			const size_t k = (size_t)rnd((UnsignedInt)houses.size());
			Object *h = houses[k];
			houses[k] = houses.back();
			houses.pop_back();
			ContainModuleInterface *c = h->getContain();
			Int room = c->getContainMax() - (Int)c->getContainCount();
			room = room > 3 ? 3 : room;
			Int inside = 0;
			for (Int n = 0; n < room && enemyUnitsInGame() < m_settings.conquestEnemyCap; ++n) {
				const char *tmpl = boss != nullptr ? boss->units[n == 2 ? 1 : 0].tmpl : (n == 2 ? "GLAInfantryTunnelDefender" : "GLAInfantryRebel");
				Object *s = spawn(tmpl, e, *h->getPosition(), 0.0f);
				if (s == nullptr) continue;
				if (!c->isValidContainerFor(s, TRUE)) { TheGameLogic->destroyObject(s); break; }
				c->addToContain(s);
				++inside;
			}
			if (inside > 0) { ++housesHeld; housed += inside; }
		}
	}
	enemy()->getDefaultTeam()->setActive();
	t.garrison = made;
	if (t.faction == 0) log("conquest: %s - %d of its houses held, %d fighters in them", t.nameUtf8.c_str(), housesHeld, housed);
	log("conquest: %s has %d buildings, %d defences", t.nameUtf8.c_str(), buildings, defences);
	log("conquest: %s garrisoned - %d %s units (wanted %d)%s", t.nameUtf8.c_str(), made, kFactionNameA[t.faction], want,
		boss != nullptr ? " - a BOSS town" : "");
}

/** ROADBLOCKS on the roads out of the town, just outside its radius (they do not hold it): sandbags on both kerbs and
half across the road, tyres and barrels, and its guards - GLA: a stinger site beside the road, rebels and rocket men,
a quad cannon (a technical in a small town); China: red guards, tank hunters, a gattling tank; America: rangers, missile
men, a humvee. One at every entrance of the main road (asphalt; a town without one: its lesser roads, one a
direction), at most 8, within the enemy's unit cap. */
Int GXConquest::makeRoadblocks(Town &t, const Coord3D &mid)
{
	// every entrance of the main road (at most 8 - a city's ring), within the enemy's unit cap (five units each)
	Int want = 8;
	const Int room = (m_settings.conquestEnemyCap - enemyUnitsInGame()) / 5;
	if (want > room) want = room > 0 ? room : 0;
	Real exits[8 * 4];
	const Int n = want > 0 ? m_host->conquestRoadExits(mid, t.radius * 1.15f, exits, want) : 0;
	Player *e = enemy();
	Player *civ = ThePlayerList->getNeutralPlayer();
	static const char *const kGuards[3][4] = {
		{ "GLAInfantryRebel", "GLAInfantryTunnelDefender", "GLAInfantryRebel", "GLAInfantryTunnelDefender" },
		{ "ChinaInfantryRedguard", "ChinaInfantryTankHunter", "ChinaInfantryRedguard", "ChinaInfantryTankHunter" },
		{ "AmericaInfantryRanger", "AmericaInfantryMissileDefender", "AmericaInfantryRanger", "AmericaInfantryMissileDefender" } };
	static const char *const kVehicle[3] = { "GLAVehicleQuadCannon", "ChinaTankGattling", "AmericaVehicleHumvee" };
	Int made = 0;
	for (Int i = 0; i < n; ++i) {
		const Real x = exits[4 * i], y = exits[4 * i + 1], a = exits[4 * i + 2], w = exits[4 * i + 3];
		// in the window, far enough from its edge for the guards
		double ax = 0.0, ay = 0.0;
		Coord3D here; here.x = x; here.y = y; here.z = 0.0f;
		m_host->conquestToAbsolute(here, &ax, &ay);
		Coord3D check;
		if (!m_host->conquestToWindow(ax, ay, 150.0f, &check)) continue;
		const Real nx = -sinf(a), ny = cosf(a);		// across the road
		const Real side = rnd(2) == 0 ? 1.0f : -1.0f;
		auto put = [&](const char *tmpl, Player *owner, Real px, Real py, Real angle) -> Object * {
			Coord3D p; p.x = px; p.y = py; p.z = 0.0f;
			return spawn(tmpl, owner, p, angle);
		};
		// sandbags along both kerbs, and across one half of the road (one lane stays open)
		for (Int k = -1; k <= 1; k += 2) put("SandBagWall01", civ, x + nx * k * (w / 2 + 8), y + ny * k * (w / 2 + 8), a + 1.5708f);
		put("SandBagWall01", civ, x + nx * side * w * 0.15f, y + ny * side * w * 0.15f, a);
		put("SandBagWall01", civ, x + nx * side * w * 0.40f, y + ny * side * w * 0.40f, a);
		static const char *const kProps[3] = { "TirePile", "BigWoodenBarrels", "SandbagPile01" };
		for (Int k = 0; k < 3; ++k) {
			const Real r = (Real)rnd(628) / 100.0f;
			put(kProps[k], civ, x + nx * side * (w / 2 + 30) + cosf(r) * 14.0f, y + ny * side * (w / 2 + 30) + sinf(r) * 14.0f, r);
		}
		// facing out of the town
		const Real out = atan2f(y - mid.y, x - mid.x);
		if (t.faction == 0) {
			Coord3D s; s.x = x - nx * side * (w / 2 + 55); s.y = y - ny * side * (w / 2 + 55); s.z = 0.0f;
			Coord3D at;
			if (findSpot(s, 0.0f, 40.0f, 30.0f, &at) || findSpot(s, 40.0f, 120.0f, 30.0f, &at)) spawn("GLAStingerSite", e, at, out);
		}
		for (Int g = 0; g < 4; ++g) {
			const Real along = (Real)(g - 1.5f) * 14.0f;
			Object *o = put(kGuards[t.faction][g], e, x + nx * side * (w / 2 + 20) + cosf(a) * along, y + ny * side * (w / 2 + 20) + sinf(a) * along, out);
			if (o != nullptr && o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiGuardPosition(o->getPosition(), GUARDMODE_NORMAL, CMD_FROM_AI);
		}
		// the vehicle on the open half of the road, a little towards the town
		const char *veh = t.faction == 0 && t.people < 1000 ? "GLAVehicleTechnical" : kVehicle[t.faction];
		Object *v = put(veh, e, x - nx * side * w * 0.25f - cosf(out) * 40.0f, y - ny * side * w * 0.25f - sinf(out) * 40.0f, out);
		if (v != nullptr && v->getAIUpdateInterface() != nullptr) v->getAIUpdateInterface()->aiGuardPosition(v->getPosition(), GUARDMODE_NORMAL, CMD_FROM_AI);
		++made;
		t.blocks.push_back(ax);
		t.blocks.push_back(ay);
		m_testLookX = ax;		// ZHE_CTEST=3 looks at it
		m_testLookY = ay;
	}
	return made;
}

void GXConquest::takeTown(Town &t, Int newOwner)
{
	t.owner = newOwner;
	t.holder = -1;
	t.holdSince = 0;
	t.cutOff = FALSE;		// (worked out for its new owner within 5 s: told if it is cut off)
	UnicodeString text;
	if (newOwner == OWNER_PLAYER) {
		++m_taken;
		// the first time a town of 2000 or more is taken: a general's point (one more for 10000 or more)
		Int points = 0;
		if (!t.rewarded && t.people >= 2000) {
			points = t.people >= 10000 ? 2 : 1;
			t.rewarded = TRUE;
			Player *me = player();
			if (me != nullptr) me->addSciencePurchasePoints(points);
		}
		if (t.site != SITE_NONE) {
			// a site: what it gives (an airfield or a military base a general's point too, the first time)
			if (!t.rewarded && (t.site == SITE_AIRPORT || t.site == SITE_MILITARY)) {
				t.rewarded = TRUE;
				Player *me = player();
				if (me != nullptr) me->addSciencePurchasePoints(1);
			}
			if (t.site == SITE_AIRPORT || t.site == SITE_MILITARY) m_siteTick[t.site] = 0;		// its first help at once
			static const WideChar *const kWhat[SITE_KINDS] = { L"",
				L"the enemy's defences lose their power while you hold as many plants as he does",
				L"an airlift of soldiers every 3 minutes, a general's point",
				L"two tanks from its depots every 4 minutes, a general's point",
				L"its works pay well",
				L"your units round it heal",
				L"you see every enemy army on the map",
				L"your armies march faster on the map" };
			text.format(L"%ls TAKEN!  +$%d a minute - %ls", t.name.c_str(), siteIncome(t.site), kWhat[t.site]);
		}
		else if (points > 0) text.format(L"%ls CAPTURED!  +$%d a minute, +%d general's point%ls", t.name.c_str(), 50 + t.people / 20, points, points > 1 ? L"s" : L"");
		else text.format(L"%ls CAPTURED!  +$%d a minute", t.name.c_str(), 50 + t.people / 20);
		notice(text, 10);
		bossReward(t);		// a boss town the first time: his builder (its notice over this one)
	} else {
		++m_lost;
		text.format(L"%ls IS LOST to the enemy!", t.name.c_str());
		notice(text, 8);
	}
	log("conquest: %s now the %s's", t.nameUtf8.c_str(), newOwner == OWNER_PLAYER ? "player" : "enemy");
}

/** Once a second: who stands in each town of the window; the holds that take a town; the garrisons sent at intruders. */
void GXConquest::checkTowns()
{
	Player *me = player(), *e = enemy();
	const UnsignedInt now = TheGameLogic->getFrame();
	for (size_t i = 0; i < m_towns.size(); ++i) {
		Town &t = m_towns[i];
		Coord3D mid;
		t.inWindow = m_host->conquestToWindow(t.ax, t.ay, 0.0f, &mid);
		if (!t.inWindow) { t.holder = -1; t.enemyNear = t.playerNear = 0; continue; }
		if (!t.garrisoned && t.owner == OWNER_ENEMY) makeGarrison(t);
		// its roadblocks once the window has all of its edge (the entrances lie past its radius)
		if (t.garrisoned && !t.blocked && t.owner == OWNER_ENEMY) {
			Coord3D edge;
			const Real reach = t.radius * 1.3f;
			if (m_host->conquestToWindow(t.ax, t.ay, reach, &edge) && m_host->conquestGroundReady(t.ax, t.ay, reach)) {
				t.blocked = TRUE;
				const Int blocks = makeRoadblocks(t, mid);
				enemy()->getDefaultTeam()->setActive();
				log("conquest: %s has %d roadblocks", t.nameUtf8.c_str(), blocks);
			}
		}
		Int enemyIn = 0, playerIn = 0, enemyMid = 0, playerMid = 0;
		Object *intruder = nullptr;
		Real intruderD = 1.0e30f;
		ObjectID foes[3] = { INVALID_ID, INVALID_ID, INVALID_ID };
		Object *barracks = nullptr;
		Int buildingsIn = 0, inHouses = 0, outside = 0;
		std::vector<Object *> houseHeld;		// the enemy's soldiers in the town's own (civilian) houses
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, t.radius, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
			if (!counts(o)) continue;
			Player *who = o->getControllingPlayer();
			const Real dx = o->getPosition()->x - mid.x, dy = o->getPosition()->y - mid.y;
			const Real d = sqrtf(dx * dx + dy * dy);
			if (who == e) {
				if (o->isKindOf(KINDOF_STRUCTURE)) ++buildingsIn;
				// a house of the town its soldiers hold (a townsfolk's building - the soldiers inside are in no range search:
				// they are counted by the house)
				if (o->isKindOf(KINDOF_STRUCTURE) && o->getContain() != nullptr && o->getContain()->getContainCount() > 0 &&
						o->getTemplate() != nullptr && (o->getTemplate()->getDefaultOwningSide().isEmpty() ||
						o->getTemplate()->getDefaultOwningSide().compareNoCase("Civilian") == 0)) {
					inHouses += (Int)o->getContain()->getContainCount();
					houseHeld.push_back(o);
				}
				else if (o->getContainedBy() == nullptr && !o->isKindOf(KINDOF_STRUCTURE)) ++outside;
				if (enemyIn < 3) foes[enemyIn] = o->getContainedBy() != nullptr ? o->getContainedBy()->getID() : o->getID();
				if (o->isKindOf(KINDOF_FS_BARRACKS)) barracks = o;
				++enemyIn;
				if (d < t.radius * 0.5f) ++enemyMid;
			}
			else if (who == me) {
				++playerIn;
				if (d < t.radius * 0.5f) ++playerMid;
				if (d < intruderD && !o->isKindOf(KINDOF_STRUCTURE)) { intruderD = d; intruder = o; }
			}
		}
		t.enemyNear = enemyIn;
		t.playerNear = playerIn;
		t.inHouses = inHouses;
		// the enemy in a town of the player's (in the window): its people take up arms (once in 3 minutes)
		if (t.owner == OWNER_PLAYER && t.site == SITE_NONE && outside > 0 && now - t.militiaAt > 180 * kSecond) {
			Coord3D from = mid;
			if (ThePartitionManager != nullptr) {
				ObjectIterator *it3 = ThePartitionManager->iterateObjectsInRange(&mid, t.radius, FROM_CENTER_2D, nullptr);
				MemoryPoolObjectHolder hold3(it3);
				for (Object *o = it3->first(); o != nullptr; o = it3->next())
					if (o->getControllingPlayer() == e && !o->isKindOf(KINDOF_STRUCTURE)) { from = *o->getPosition(); break; }
			}
			armMilitia(t, mid, from);
		}
		// THE HOUSES GIVE UP: none of the enemy left out in the town, only its soldiers in the townsfolk's houses, and the
		// player in town - after a while (by the difficulty) they surrender: half of them come over to the player (they
		// hold their house for him now), the rest lay down their arms and go; $50 for each
		if (t.owner == OWNER_ENEMY && t.garrisoned && inHouses > 0 && outside == 0 && playerIn > 0) {
			const Int wait = m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 40 :
				m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 90 : 60;
			if (t.surrenderSince == 0) {
				t.surrenderSince = now;
				UnicodeString text;
				text.format(L"%ls: only %d soldiers in its houses hold out - hold the town %d s and they give up!", t.name.c_str(), inHouses, wait);
				notice(text, 8);
				log("conquest: %s - %d in houses, the rest beaten: they give up in %d s", t.nameUtf8.c_str(), inHouses, wait);
			} else if (now - t.surrenderSince >= (UnsignedInt)wait * kSecond) {
				t.surrenderSince = 0;
				// house by house (one house, one side): every other house comes over, house and all; the rest give up
				Int over = 0, gone = 0;
				for (size_t q = 0; q < houseHeld.size(); ++q) {
					Object *h = houseHeld[q];
					const ContainedItemsList *items = h->getContain() != nullptr ? h->getContain()->getContainedItemsList() : nullptr;
					if (items == nullptr) continue;
					const std::vector<Object *> inside(items->begin(), items->end());		// (a copy: the list changes)
					const Bool comeOver = me != nullptr && q % 2 == 0;
					for (size_t k = 0; k < inside.size(); ++k) {
						Object *s = inside[k];
						if (s == nullptr || s->isEffectivelyDead() || s->isDestroyed()) continue;
						if (comeOver) { s->setTeam(me->getDefaultTeam()); ++over; }		// he comes over
						else { TheGameLogic->destroyObject(s); ++gone; }						// he lays down his arms
					}
					if (comeOver) h->setTeam(me->getDefaultTeam());		// their house is held for the player now
				}
				if (me != nullptr && me->getMoney() != nullptr) me->getMoney()->deposit((UnsignedInt)(50 * (over + gone)), FALSE);
				UnicodeString text;
				text.format(L"%ls: the houses surrender!  %d come over to you, %d lay down their arms  (+$%d)", t.name.c_str(), over, gone,
					50 * (over + gone));
				notice(text, 8);
				log("conquest: %s - the houses surrender: %d over, %d gone", t.nameUtf8.c_str(), over, gone);
			}
		} else {
			t.surrenderSince = 0;
		}
		if (t.garrisoned) { t.seenUnits = enemyIn - buildingsIn; t.seenBuildings = buildingsIn; }
		for (Int k = 0; k < 3; ++k) t.lastFoes[k] = enemyIn <= 3 ? foes[k] : INVALID_ID;
		// the side holding the middle alone
		Int holder = -1;
		if (t.owner == OWNER_ENEMY && enemyIn == 0 && playerMid > 0) holder = OWNER_PLAYER;
		if (t.owner == OWNER_PLAYER && playerIn == 0 && enemyMid > 0) holder = OWNER_ENEMY;
		if (holder != t.holder) { t.holder = holder; t.holdSince = now; }
		if (holder >= 0 && now - t.holdSince >= kHoldFrames) takeTown(t, holder);
		// REINFORCEMENT: an enemy town short of its garrison (in the window, nobody of the player's in it) gets one unit
		// back every 2 minutes (easy 3, hard 1:15) from its barracks - a town left half beaten does not stay so, unless
		// its barracks were destroyed
		// (units against units: t.garrison counts the units made, not its buildings and defences - with them counted a town
		// of 5 buildings stopped while still 5 units short)
		if (t.owner == OWNER_ENEMY && t.garrisoned && !t.cutOff && playerIn == 0 && enemyIn - buildingsIn < t.garrison && barracks != nullptr) {
			const UnsignedInt every = (m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 180 :
				m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 75 : 120) * kSecond;
			if (t.reinforcedAt == 0) t.reinforcedAt = now;
			if (now - t.reinforcedAt >= every && enemyUnitsInGame() < m_settings.conquestEnemyCap) {
				t.reinforcedAt = now;
				Int kinds = 0;
				const Kind *table = kindsOf(t.faction, &kinds);
				if (t.boss >= 0 && t.boss < kBossCount) table = kBosses[t.boss].units;		// a boss: his own infantry
				const Kind *pick = &table[rnd(2)];		// infantry: a rifleman or a rocket man
				Coord3D at;
				if (findSpot(*barracks->getPosition(), 80.0f, 200.0f, 10.0f, &at)) {
					Object *o = spawn(pick->tmpl, e, at, 0.0f);
					if (o != nullptr && o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiGuardPosition(&at, GUARDMODE_NORMAL, CMD_FROM_AI);
					if (o != nullptr) log("conquest: %s reinforced - %s (%d units of %d)", t.nameUtf8.c_str(), pick->tmpl, enemyIn - buildingsIn + 1, t.garrison);
				}
			}
		} else {
			t.reinforcedAt = 0;
		}
		// GLA AT THE TRAFFIC (28/11/2026, the owner: the cars shove its fighters about): a civilian car driving through a GLA
		// town is shot at by the two of its fighters out in the town nearest to it (within 220), unless they are busy
		if (t.owner == OWNER_ENEMY && t.faction == 0 && t.garrisoned && ThePartitionManager != nullptr) {
			std::vector<Object *> cars;
			m_host->conquestTrafficCars(cars);
			for (size_t c = 0; c < cars.size(); ++c) {
				const Coord3D *cp = cars[c]->getPosition();
				const Real dx = cp->x - mid.x, dy = cp->y - mid.y;
				if (dx * dx + dy * dy > (t.radius * 1.2f) * (t.radius * 1.2f)) continue;
				Object *shooter[2] = { nullptr, nullptr };
				Real best[2] = { 220.0f * 220.0f, 220.0f * 220.0f };
				ObjectIterator *it4 = ThePartitionManager->iterateObjectsInRange(cp, 220.0f, FROM_CENTER_2D, nullptr);
				MemoryPoolObjectHolder hold4(it4);
				for (Object *o = it4->first(); o != nullptr; o = it4->next()) {
					if (o->getControllingPlayer() != e || !o->isKindOf(KINDOF_INFANTRY) || o->isEffectivelyDead() || o->getContainedBy() != nullptr) continue;
					AIUpdateInterface *ai = o->getAIUpdateInterface();
					if (ai == nullptr || ai->isAttacking()) continue;
					const Real ox = o->getPosition()->x - cp->x, oy = o->getPosition()->y - cp->y, d = ox * ox + oy * oy;
					if (d < best[0]) { shooter[1] = shooter[0]; best[1] = best[0]; shooter[0] = o; best[0] = d; }
					else if (d < best[1]) { shooter[1] = o; best[1] = d; }
				}
				for (Int k = 0; k < 2; ++k)
					if (shooter[k] != nullptr) shooter[k]->getAIUpdateInterface()->aiForceAttackObject(cars[c], NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			}
		}
		// the garrison at the intruders: every 4 s, every enemy unit of the town attack-moves to the nearest one
		if (t.owner == OWNER_ENEMY && intruder != nullptr && now - t.alertAt >= 4 * kSecond) {
			t.alertAt = now;
			const Coord3D target = *intruder->getPosition();
			ObjectIterator *it2 = ThePartitionManager->iterateObjectsInRange(&mid, t.radius * 1.3f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold2(it2);
			for (Object *o = it2->first(); o != nullptr; o = it2->next()) {
				if (o->getControllingPlayer() != e || o->isEffectivelyDead() || o->getContainedBy() != nullptr) continue;
				AIUpdateInterface *ai = o->getAIUpdateInterface();
				if (ai != nullptr && !ai->isAttacking()) ai->aiAttackMoveToPosition(&target, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			}
		}
	}
}

void GXConquest::payIncome()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	m_income = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		if (m_towns[i].owner != OWNER_PLAYER) continue;
		const Int pays = m_towns[i].site != SITE_NONE ? siteIncome(m_towns[i].site) : 50 + m_towns[i].people / 20;
		m_income += m_towns[i].cutOff ? pays / 2 : pays;		// cut off from the supply lines: half
	}
	if (now - m_lastIncome < 60 * kSecond) return;
	m_lastIncome = now;
	Player *me = player();
	if (me != nullptr && me->getMoney() != nullptr && m_income > 0) {
		me->getMoney()->deposit((UnsignedInt)m_income, FALSE);
		m_earned += m_income;
	}
}

/** The counterattack that is due: warned a minute before, then fought (in the window) or reckoned (outside). */
void GXConquest::attacks()
{
	if (!m_settings.conquestCounter || m_won) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	if (m_attack.target < 0) {
		if (now < m_nextAttack) return;
		// the target: one of the player's towns (not the start's while it has others), the source: the enemy town nearest it
		std::vector<Int> mine;
		for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].owner == OWNER_PLAYER) mine.push_back((Int)i);
		if (mine.empty()) return;
		Int target = mine[rnd((UnsignedInt)mine.size())];
		if (mine.size() > 1 && target == 0) target = mine[1];
		Int from = -1;
		double best = 1.0e30;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			if (m_towns[i].owner != OWNER_ENEMY) continue;
			const double dx = m_towns[i].ax - m_towns[target].ax, dy = m_towns[i].ay - m_towns[target].ay;
			if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; from = (Int)i; }
		}
		if (from < 0) return;
		Int size = (Int)floorf((5.0f + 2.0f * m_taken) * difficultyScale(m_settings.conquestDifficulty) + 0.5f);
		size = size < 4 ? 4 : size > 30 ? 30 : size;
		m_attack.target = target;
		m_attack.from = from;
		m_attack.size = size;
		m_attack.warnAt = now;
		m_attack.arriveAt = now + 60 * kSecond;
		UnicodeString text;
		text.format(L"ENEMY ATTACK: %d units from %ls are coming for %ls - 60 s!", size, m_towns[from].name.c_str(), m_towns[target].name.c_str());
		notice(text, 8);
		log("conquest: counterattack of %d from %s on %s", size, m_towns[from].nameUtf8.c_str(), m_towns[target].nameUtf8.c_str());
		return;
	}
	if (now < m_attack.arriveAt) return;
	launchAttack();
	const Int periodS = m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 360 : m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 150 : 240;
	m_nextAttack = now + (UnsignedInt)periodS * kSecond;
	m_attack = Attack();
}

void GXConquest::launchAttack()
{
	if (m_attack.target < 0 || m_attack.target >= (Int)m_towns.size() || m_attack.from < 0) return;
	Town &t = m_towns[m_attack.target];
	if (t.owner != OWNER_PLAYER) return;		// taken meanwhile
	if (m_towns[m_attack.from].owner != OWNER_ENEMY) {
		// its source was taken during the warning: the nearest enemy town sends it instead (none left: no attack)
		Int from = -1;
		double best = 1.0e30;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			if (m_towns[i].owner != OWNER_ENEMY) continue;
			const double dx = m_towns[i].ax - t.ax, dy = m_towns[i].ay - t.ay;
			if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; from = (Int)i; }
		}
		if (from < 0) return;
		m_attack.from = from;
	}
	const Town &src = m_towns[m_attack.from];
	Coord3D mid;
	UnicodeString text;
	if (m_host->conquestToWindow(t.ax, t.ay, 0.0f, &mid) && m_host->conquestGroundReady(t.ax, t.ay, t.radius)) {
		// a real fight: from the source's side, as far out as the window lets them come
		double dx = src.ax - t.ax, dy = src.ay - t.ay;
		const double len = sqrt(dx * dx + dy * dy);
		dx = len > 1.0 ? dx / len : 1.0;
		dy = len > 1.0 ? dy / len : 0.0;
		Coord3D at;
		Bool found = FALSE;
		for (Real d = t.radius + 1500.0f; d >= t.radius + 300.0f && !found; d -= 300.0f) {
			Coord3D c;
			if (!m_host->conquestToWindow(t.ax + dx * d, t.ay + dy * d, 300.0f, &c)) continue;
			found = findSpot(c, 0.0f, 200.0f, 10.0f, &at);
		}
		if (!found) found = findSpot(mid, t.radius + 200.0f, t.radius + 700.0f, 10.0f, &at);
		if (!found) return;
		const Kind *table = src.faction == 1 ? kChinaAttack : src.faction == 2 ? kUSAAttack : kGLAAttack;
		const Int kinds = src.faction == 1 ? (Int)(sizeof(kChinaAttack) / sizeof(Kind)) :
			src.faction == 2 ? (Int)(sizeof(kUSAAttack) / sizeof(Kind)) : (Int)(sizeof(kGLAAttack) / sizeof(Kind));
		Int total = 0;
		for (Int k = 0; k < kinds; ++k) if (src.people >= table[k].minPeople) total += table[k].weight;
		Player *e = enemy();
		Int room = m_settings.conquestEnemyCap - enemyUnitsInGame();
		Int made = 0;
		for (Int i = 0; i < m_attack.size && room > 0 && total > 0; ++i) {
			Int roll = (Int)rnd((UnsignedInt)total);
			const Kind *pick = &table[0];
			for (Int k = 0; k < kinds; ++k) {
				if (src.people < table[k].minPeople) continue;
				if (roll < table[k].weight) { pick = &table[k]; break; }
				roll -= table[k].weight;
			}
			Coord3D p;
			if (!findSpot(at, 0.0f, 160.0f, 10.0f, &p)) continue;
			Object *o = spawn(pick->tmpl, e, p, atan2f(mid.y - p.y, mid.x - p.x));
			if (o == nullptr) continue;
			--room;
			++made;
			if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&mid, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		}
		e->getDefaultTeam()->setActive();
		// the town's militia takes up arms, as a reckoned fight counts it (one a 500 people, at most 10): the player's
		// basic infantry in its middle, short of those of it still alive (made again for a fight, not for every one)
		armMilitia(t, mid, at);
		text.format(L"The enemy attacks %ls: %d units!", t.name.c_str(), made);
		notice(text, 6);
		log("conquest: %d attackers at %s (in the window)", made, t.nameUtf8.c_str());
		return;
	}
	// reckoned: the player's units parked round the town, and its militia (one a 500 people, at most 10), against the group
	const Int militia = t.people / 500 < 10 ? t.people / 500 : 10;
	const Int defence = m_host->conquestParkedNear(t.ax, t.ay, t.radius * 1.5f, player()->getPlayerIndex(), FALSE) + militia;
	if (defence >= m_attack.size) {
		text.format(L"%ls held off an attack of %d (%d defenders).", t.name.c_str(), m_attack.size, defence);
		notice(text, 6);
		log("conquest: %s held (%d against %d, reckoned)", t.nameUtf8.c_str(), defence, m_attack.size);
		return;
	}
	m_host->conquestParkedNear(t.ax, t.ay, t.radius * 1.5f, player()->getPlayerIndex(), TRUE);
	takeTown(t, OWNER_ENEMY);
	t.garrisoned = FALSE;		// made again (the survivors' worth: a fresh garrison) when the window comes back
	log("conquest: %s lost (%d against %d, reckoned)", t.nameUtf8.c_str(), defence, m_attack.size);
}

/** The town's militia takes up arms (an enemy in it, in the window), as a reckoned fight counts it: one a 500 people,
at most 10, the player's basic infantry in its middle, short of those of it still alive. A site has none (no people). */
void GXConquest::armMilitia(Town &t, const Coord3D &mid, const Coord3D &from)
{
	if (t.site != SITE_NONE || player() == nullptr) return;
	t.militiaAt = TheGameLogic->getFrame();
	const Int want = t.people / 500 < 10 ? t.people / 500 : 10;
	Int alive = 0;
	for (size_t i = 0; i < t.militia.size(); ) {
		Object *m = TheGameLogic->findObjectByID(t.militia[i]);
		if (m != nullptr && !m->isEffectivelyDead() && m->getControllingPlayer() == player()) { ++alive; ++i; }
		else t.militia.erase(t.militia.begin() + i);
	}
	const Int army = m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0;
	const char *kind = army == 1 ? "ChinaInfantryRedguard" : army == 2 ? "GLAInfantryRebel" : "AmericaInfantryRanger";
	Int armed = 0;
	for (Int i = alive; i < want; ++i) {
		Coord3D p;
		if (!findSpot(mid, 0.0f, t.radius * 0.4f, 10.0f, &p)) continue;
		Object *o = spawn(kind, player(), p, atan2f(from.y - p.y, from.x - p.x));
		if (o == nullptr) continue;
		t.militia.push_back(o->getID());
		++armed;
		if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&mid, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
	}
	if (armed > 0) {
		UnicodeString text;
		text.format(L"%ls: %d of its people take up arms against the enemy!", t.name.c_str(), armed);
		notice(text, 6);
		log("conquest: %s - %d militia armed", t.nameUtf8.c_str(), armed);
	}
}

// ------------------------------------------------------------------------------------------------ supply lines
void GXConquest::supplyLines()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	if (now - m_lastSupply < 5 * kSecond || m_towns.empty()) return;
	m_lastSupply = now;
	const double link = 28000.0;		// 7 km (4 units a metre)
	const size_t n = m_towns.size();
	for (Int side = OWNER_ENEMY; side <= OWNER_PLAYER; ++side) {
		// the heart(s) of the side
		std::vector<size_t> queue;
		std::vector<UnsignedByte> reached(n, 0);
		if (side == OWNER_PLAYER) {
			if (m_towns[0].owner == OWNER_PLAYER) queue.push_back(0);
			else {		// home lost: the player's place nearest it carries on
				Int best = -1;
				double bd = 1.0e30;
				for (size_t i = 1; i < n; ++i) {
					if (m_towns[i].owner != OWNER_PLAYER) continue;
					const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay;
					if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; best = (Int)i; }
				}
				if (best >= 0) queue.push_back((size_t)best);
			}
		} else {
			Int biggest = -1;
			for (size_t i = 0; i < n; ++i) {
				const Town &t = m_towns[i];
				if (t.owner != OWNER_ENEMY) continue;
				if (t.site == SITE_MILITARY) queue.push_back(i);
				if (t.site == SITE_NONE && (biggest < 0 || t.people > m_towns[(size_t)biggest].people)) biggest = (Int)i;
			}
			if (biggest >= 0) queue.push_back((size_t)biggest);
		}
		for (size_t q = 0; q < queue.size(); ++q) reached[queue[q]] = 1;
		for (size_t q = 0; q < queue.size(); ++q) {
			const Town &a = m_towns[queue[q]];
			for (size_t j = 0; j < n; ++j) {
				if (reached[j] || m_towns[j].owner != side) continue;
				const double dx = m_towns[j].ax - a.ax, dy = m_towns[j].ay - a.ay;
				if (dx * dx + dy * dy > link * link) continue;
				reached[j] = 1;
				queue.push_back(j);
			}
		}
		// what changed, told once for the pass (a link lost may cut off a dozen places at once)
		Int nowCut = 0, nowLinked = 0;
		size_t first = 0;
		for (size_t i = 0; i < n; ++i) {
			Town &t = m_towns[i];
			if (t.owner != side) continue;
			const Bool cut = !reached[i];
			if (cut != t.cutOff && m_regionHave && now - m_startFrame > 20 * kSecond) {
				if (nowCut + nowLinked == 0) first = i;
				(cut ? nowCut : nowLinked) += 1;
				log("conquest: %s %s (%s)", t.nameUtf8.c_str(), cut ? "cut off" : "supplied again", side == OWNER_PLAYER ? "the player's" : "the enemy's");
			}
			t.cutOff = cut;
		}
		if (nowCut + nowLinked > 0) {
			UnicodeString text;
			const WideChar *name = m_towns[first].name.c_str();
			if (side == OWNER_PLAYER) {
				if (nowCut > 1) text.format(L"%d of your places are CUT OFF from your supply lines (%ls...) - they pay half. Link them up!", nowCut, name);
				else if (nowCut == 1) text.format(L"%ls is CUT OFF from your supply lines - it pays half until you link it up again.", name);
				else text.format(L"Supply lines restored: %d place%ls linked up again.", nowLinked, nowLinked > 1 ? L"s" : L"");
			} else {
				if (nowCut > 0) text.format(L"You have cut off %d of the enemy's places (%ls...) - no reserves, no reinforcements from them.", nowCut, name);
				else text.format(L"The enemy has linked up %d place%ls again.", nowLinked, nowLinked > 1 ? L"s" : L"");
			}
			notice(text, 7);
		}
	}
}

// ------------------------------------------------------------------------------------------------ the enemy's commander
Int GXConquest::unitStrength(const char *tmpl)
{
	const ThingTemplate *t = tmpl != nullptr && TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(tmpl), FALSE) : nullptr;
	const Int s = t != nullptr ? t->friend_getBuildCost() / 250 : 1;
	return s < 1 ? 1 : s > 6 ? 6 : s;
}

/** Once a second: the reserves grow with what the enemy holds; every minute or so it moves - a relief to a place of its
the player threatens, else an attack on the weakest place of the player's within its reach. */
void GXConquest::commander()
{
	Player *e = enemy(), *me = player();
	if (e == nullptr || me == nullptr || m_towns.size() < 2) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	const Real scale = difficultyScale(m_settings.conquestDifficulty);
	// THE RESERVES: men and machines its towns and sites raise
	if (m_lastReserves == 0) m_lastReserves = now;
	if (now - m_lastReserves >= 10 * kSecond) {
		// (a region of two dozen towns and a dozen sites: ~5 a minute on normal - an army of 5 to 9 every minute or two)
		static const Real kSiteRaise[SITE_KINDS] = { 0.0f, 0.2f, 0.4f, 0.6f, 0.3f, 0.1f, 0.1f, 0.15f };
		Real perMin = 0.0f;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			const Town &t = m_towns[i];
			if (t.owner != OWNER_ENEMY || t.cutOff) continue;		// a place cut off from its lines raises nothing
			perMin += t.site != SITE_NONE ? kSiteRaise[t.site] : 0.05f + (Real)t.people / 20000.0f;
		}
		m_reserves += perMin * scale * (Real)(now - m_lastReserves) / (Real)(60 * kSecond);
		if (m_reserves > 40.0f) m_reserves = 40.0f;
		m_lastReserves = now;
	}
	if (m_nextCommand == 0) {
		const Int firstS = m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 360 : m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 150 : 240;
		m_nextCommand = m_startFrame + (UnsignedInt)firstS * kSecond;
		const char *v = getenv("ZHE_CATTACK");		// a test aid: its first move at this second
		if (v != nullptr && atoi(v) > 0) m_nextCommand = m_startFrame + (UnsignedInt)atoi(v) * kSecond;
	}
	if (now < m_nextCommand) return;
	const Int periodS = m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 100 : m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 45 : 70;
	m_nextCommand = now + (UnsignedInt)periodS * kSecond;
	if (m_reserves < 4.0f) { log("conquest: the enemy's commander waits - reserves %.1f", m_reserves); return; }
	std::vector<GXParkedView> mine;
	m_host->conquestParked(me->getPlayerIndex(), mine);
	auto dist2 = [](double ax, double ay, double bx, double by) { return (ax - bx) * (ax - bx) + (ay - by) * (ay - by); };
	auto nearestEnemy = [&](size_t to, Int skip) -> Int {
		Int from = -1;
		double best = 1.0e30;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			if (m_towns[i].owner != OWNER_ENEMY || (Int)i == skip) continue;
			const double d = dist2(m_towns[i].ax, m_towns[i].ay, m_towns[to].ax, m_towns[to].ay);
			if (d < best) { best = d; from = (Int)i; }
		}
		return from;
	};
	// RELIEF: the place of its the player presses hardest (his units in it, or his armies waiting at its edge)
	Int threatened = -1, threat = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		const Town &t = m_towns[i];
		if (t.owner != OWNER_ENEMY) continue;
		Int n = t.inWindow ? t.playerNear : 0;
		const double reach = (double)t.radius * 1.8;
		for (size_t k = 0; k < mine.size(); ++k)
			if (!mine[k].structure && dist2(mine[k].ax, mine[k].ay, t.ax, t.ay) < reach * reach) n += mine[k].strength;
		if (n > threat) { threat = n; threatened = (Int)i; }
	}
	if (threatened >= 0 && threat >= 4 && rnd(3) != 0) {
		const Int from = nearestEnemy((size_t)threatened, threatened);
		if (from >= 0) {
			Int size = threat / 2 + 3;
			size = size > 14 ? 14 : size;
			if (size > (Int)m_reserves) size = (Int)m_reserves;
			raiseArmy(from, threatened, size, TRUE);
			return;
		}
	}
	// ATTACK: the player's weakest place (the fewest defenders) nearest the enemy; not the home while he holds others
	Int target = -1;
	double bestScore = 1.0e30;
	Int owned = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].owner == OWNER_PLAYER) ++owned;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		const Town &t = m_towns[i];
		if (t.owner != OWNER_PLAYER || (i == 0 && owned > 1)) continue;
		const Int from = nearestEnemy(i, -1);
		if (from < 0) continue;
		const Int defence = m_host->conquestParkedNear(t.ax, t.ay, t.radius * 1.5f, me->getPlayerIndex(), FALSE) +
			(t.site == SITE_NONE ? (t.people / 500 < 10 ? t.people / 500 : 10) : 0) + (t.inWindow ? t.playerNear : 0);
		const double score = (double)defence * 6000.0 + sqrt(dist2(t.ax, t.ay, m_towns[(size_t)from].ax, m_towns[(size_t)from].ay));
		if (score < bestScore) { bestScore = score; target = (Int)i; }
	}
	if (target < 0) return;
	// its size by how far the player has come, and more when the reserves pile up (a strong enemy strikes hard)
	Int size = (Int)floorf((5.0f + 2.0f * (Real)m_taken) * scale + 0.5f);
	if (m_reserves > 15.0f) size += (Int)((m_reserves - 15.0f) / 2.0f);
	size = size < 4 ? 4 : size > 30 ? 30 : size;
	if (size > (Int)m_reserves) size = (Int)m_reserves;
	raiseArmy(nearestEnemy((size_t)target, -1), target, size, FALSE);
}

/** An army of `size` raised at the enemy's place `from` and sent to `to`: made there in the game if the window has it
(and sent by the window: parked at its edge, marched on), else put on the map as parked units marching. */
void GXConquest::raiseArmy(Int from, Int to, Int size, Bool relief)
{
	Player *e = enemy();
	if (e == nullptr || from < 0 || to < 0 || size <= 0) return;
	const Town &src = m_towns[(size_t)from], &dst = m_towns[(size_t)to];
	m_reserves -= (Real)size;
	if (m_reserves < 0.0f) m_reserves = 0.0f;
	const Kind *table = src.faction == 1 ? kChinaAttack : src.faction == 2 ? kUSAAttack : kGLAAttack;
	const Int kinds = src.faction == 1 ? (Int)(sizeof(kChinaAttack) / sizeof(Kind)) :
		src.faction == 2 ? (Int)(sizeof(kUSAAttack) / sizeof(Kind)) : (Int)(sizeof(kGLAAttack) / sizeof(Kind));
	Int total = 0;
	for (Int k = 0; k < kinds; ++k) total += table[k].weight;
	Coord3D mid;
	const Bool inWindow = m_host->conquestToWindow(src.ax, src.ay, 300.0f, &mid) && m_host->conquestGroundReady(src.ax, src.ay, src.radius);
	const Int room = m_settings.conquestEnemyCap - enemyUnitsInGame();
	Int made = 0;
	for (Int i = 0; i < size && total > 0; ++i) {
		Int roll = (Int)rnd((UnsignedInt)total);
		const Kind *pick = &table[0];
		for (Int k = 0; k < kinds; ++k) { if (roll < table[k].weight) { pick = &table[k]; break; } roll -= table[k].weight; }
		const double gx = dst.ax + (double)((Int)rnd(360) - 180), gy = dst.ay + (double)((Int)rnd(360) - 180);
		if (inWindow && made < room) {
			Coord3D at;
			if (!findSpot(mid, src.radius * 0.3f, src.radius * 0.9f, 10.0f, &at)) continue;
			Object *o = spawn(pick->tmpl, e, at, 0.0f);
			if (o == nullptr) continue;
			m_host->conquestSendFar(o, gx, gy);
		} else {
			m_host->conquestAddParked(e->getPlayerIndex(), pick->tmpl, src.ax + (double)((Int)rnd(300) - 150),
				src.ay + (double)((Int)rnd(300) - 150), TRUE, gx, gy);
		}
		++made;
	}
	e->getDefaultTeam()->setActive();
	++m_armiesSent;
	UnicodeString text;
	if (relief) text.format(L"Enemy reinforcements: %d units march from %ls to relieve %ls.", made, src.name.c_str(), dst.name.c_str());
	else text.format(L"ENEMY ARMY: %d units march from %ls on %ls!  (M: the map)", made, src.name.c_str(), dst.name.c_str());
	if (!relief || dst.owner == OWNER_PLAYER) notice(text, 8);
	log("conquest: the commander sends %d from %s to %s (%s, %s), reserves left %.1f", made, src.nameUtf8.c_str(), dst.nameUtf8.c_str(),
		relief ? "relief" : "attack", inWindow ? "made in the window" : "on the map", m_reserves);
}

/** Once a second: the enemy's armies that came to their goal off the window. One at a place of the player's storms
it, reckoned - its strength against the parked units there, its militia and the pocketed defences: the bigger wins
(the beaten side is gone, the winner loses half the loser's worth); one at a place of its own stays as its garrison. */
void GXConquest::enemyArrivals()
{
	Player *e = enemy(), *me = player();
	if (e == nullptr || me == nullptr) return;
	std::vector<GXParkedView> theirs, mine;
	m_host->conquestParked(e->getPlayerIndex(), theirs);
	m_host->conquestParked(me->getPlayerIndex(), mine);
	std::vector<Int> remove;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		Town &t = m_towns[i];
		if (t.inWindow) continue;		// in the window the fight is the game's own
		const double reach = (double)t.radius * 1.5;
		std::vector<size_t> came;
		Int attack = 0;
		for (size_t k = 0; k < theirs.size(); ++k) {
			const GXParkedView &u = theirs[k];
			if (!u.hasGoal || u.structure) continue;
			const double gx = u.gx - t.ax, gy = u.gy - t.ay, px = u.ax - t.ax, py = u.ay - t.ay;
			if (gx * gx + gy * gy > (double)t.radius * t.radius || px * px + py * py > reach * reach) continue;
			came.push_back(k);
			attack += u.strength;
		}
		if (came.empty()) continue;
		if (t.owner == OWNER_ENEMY) {		// a relief come home: its garrison now
			for (size_t c = 0; c < came.size(); ++c)
				m_host->conquestParkedMove(theirs[came[c]].index, theirs[came[c]].ax, theirs[came[c]].ay, FALSE, 0.0, 0.0);
			log("conquest: %d of the enemy's relief came to %s", (Int)came.size(), t.nameUtf8.c_str());
			continue;
		}
		// the storm: the player's strength there (his parked, the town's militia, his pocketed defences)
		Int defence = t.site == SITE_NONE ? (t.people / 500 < 10 ? t.people / 500 : 10) : 0;
		std::vector<size_t> defenders;
		for (size_t k = 0; k < mine.size(); ++k) {
			const double px = mine[k].ax - t.ax, py = mine[k].ay - t.ay;
			if (mine[k].structure || px * px + py * py > reach * reach) continue;
			defenders.push_back(k);
			defence += mine[k].strength;
		}
		// (parked near counts each of his parked once and a pocketed defence three times: the defenders are in it already)
		defence += m_host->conquestParkedNear(t.ax, t.ay, t.radius * 1.5f, me->getPlayerIndex(), FALSE) - (Int)defenders.size();
		UnicodeString text;
		if (attack > defence) {
			// taken: the army is its garrison now (its goals off before anything is removed: the indices hold till then);
			// his units there are lost with it
			for (size_t c = 0; c < came.size(); ++c)
				m_host->conquestParkedMove(theirs[came[c]].index, theirs[came[c]].ax, theirs[came[c]].ay, FALSE, 0.0, 0.0);
			m_host->conquestParkedNear(t.ax, t.ay, t.radius * 1.5f, me->getPlayerIndex(), TRUE);
			takeTown(t, OWNER_ENEMY);
			t.garrisoned = TRUE;
			text.format(L"%ls FELL to an enemy army of %d (your strength there: %d).", t.name.c_str(), (Int)came.size(), defence);
			log("conquest: %s stormed and taken - attack %d against %d", t.nameUtf8.c_str(), attack, defence);
		} else {
			// held: the army is beaten; the defenders lose half its worth
			for (size_t c = 0; c < came.size(); ++c) remove.push_back(theirs[came[c]].index);
			Int loss = attack / 2;
			for (size_t d = 0; d < defenders.size() && loss > 0; ++d) {
				remove.push_back(mine[defenders[d]].index);
				loss -= mine[defenders[d]].strength;
			}
			text.format(L"%ls HELD against an enemy army of %d!", t.name.c_str(), (Int)came.size());
			log("conquest: %s held - attack %d against %d", t.nameUtf8.c_str(), attack, defence);
		}
		notice(text, 8);
		// (the lists' indices hold until something is removed: the rest of the towns this second wait for the next)
		break;
	}
	std::sort(remove.begin(), remove.end());
	remove.erase(std::unique(remove.begin(), remove.end()), remove.end());
	for (size_t r = remove.size(); r-- > 0; ) m_host->conquestParkedRemove(remove[r]);
}

/** Every 5 s: the armies that meet off the window fight, reckoned - in each 1.5 km square holding units of both sides,
each loses about an eighth of the other's strength (an enemy town's own garrison stays out of it: a town is fought for
in the game, when the camera comes). */
void GXConquest::fieldBattles()
{
	Player *e = enemy(), *me = player();
	const UnsignedInt now = TheGameLogic->getFrame();
	if (e == nullptr || me == nullptr || (now / kSecond) % 5 != 0) return;
	std::vector<GXParkedView> theirs, mine;
	m_host->conquestParked(e->getPlayerIndex(), theirs);
	m_host->conquestParked(me->getPlayerIndex(), mine);
	if (theirs.empty() || mine.empty()) return;
	// the battles: the units of both sides joined where any two of them stand within 1.5 km (marchParked halts them at
	// that distance: a battle never splits along a grid line)
	std::vector<size_t> ours, foes;
	for (size_t k = 0; k < mine.size(); ++k) if (!mine[k].structure) ours.push_back(k);
	for (size_t k = 0; k < theirs.size(); ++k) {
		const GXParkedView &u = theirs[k];
		if (u.structure) continue;
		Bool garrison = !u.hasGoal;
		if (garrison) {
			garrison = FALSE;
			for (size_t i = 0; i < m_towns.size() && !garrison; ++i) {
				const Town &t = m_towns[i];
				const double dx = u.ax - t.ax, dy = u.ay - t.ay;
				garrison = t.owner == OWNER_ENEMY && dx * dx + dy * dy < (double)(t.radius * 1.2f) * (t.radius * 1.2f);
			}
		}
		if (!garrison) foes.push_back(k);
	}
	if (ours.empty() || foes.empty()) return;
	// union-find over ours (0..) and foes (ours.size()..): an edge for each pair of opposite sides within 1.5 km
	const size_t na = ours.size(), nb = foes.size();
	std::vector<size_t> parent(na + nb);
	for (size_t k = 0; k < parent.size(); ++k) parent[k] = k;
	auto find = [&](size_t k) { while (parent[k] != k) { parent[k] = parent[parent[k]]; k = parent[k]; } return k; };
	Bool any = FALSE;
	for (size_t a = 0; a < na; ++a) {
		for (size_t b = 0; b < nb; ++b) {
			const double dx = mine[ours[a]].ax - theirs[foes[b]].ax, dy = mine[ours[a]].ay - theirs[foes[b]].ay;
			if (dx * dx + dy * dy >= 6000.0 * 6000.0) continue;
			parent[find(a)] = find(na + b);
			any = TRUE;
		}
	}
	if (!any) return;
	std::map<size_t, std::pair<std::vector<size_t>, std::vector<size_t> > > battles;
	for (size_t a = 0; a < na; ++a) battles[find(a)].first.push_back(ours[a]);
	for (size_t b = 0; b < nb; ++b) battles[find(na + b)].second.push_back(foes[b]);
	std::vector<Int> remove;
	Int lostMine = 0, lostTheirs = 0;
	double wx = 0.0, wy = 0.0;
	for (std::map<size_t, std::pair<std::vector<size_t>, std::vector<size_t> > >::iterator it = battles.begin(); it != battles.end(); ++it) {
		const std::vector<size_t> &a = it->second.first, &b = it->second.second;
		if (a.empty() || b.empty()) continue;
		Int sa = 0, sb = 0;
		for (size_t k = 0; k < a.size(); ++k) sa += mine[a[k]].strength;
		for (size_t k = 0; k < b.size(); ++k) sb += theirs[b[k]].strength;
		Int lossA = (sb + 7) / 8, lossB = (sa + 7) / 8;		// strength each side loses this round
		for (size_t k = 0; k < a.size() && lossA > 0; ++k) { remove.push_back(mine[a[k]].index); lossA -= mine[a[k]].strength; ++lostMine; }
		for (size_t k = 0; k < b.size() && lossB > 0; ++k) { remove.push_back(theirs[b[k]].index); lossB -= theirs[b[k]].strength; ++lostTheirs; }
		wx = mine[a[0]].ax; wy = mine[a[0]].ay;
	}
	if (remove.empty()) return;
	std::sort(remove.begin(), remove.end());
	remove.erase(std::unique(remove.begin(), remove.end()), remove.end());
	for (size_t r = remove.size(); r-- > 0; ) m_host->conquestParkedRemove(remove[r]);
	// the nearest place, for the word
	size_t nearTown = 0;
	double best = 1.0e30;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		const double d = (m_towns[i].ax - wx) * (m_towns[i].ax - wx) + (m_towns[i].ay - wy) * (m_towns[i].ay - wy);
		if (d < best) { best = d; nearTown = i; }
	}
	log("conquest: a field battle near %s - lost %d, the enemy %d", m_towns[nearTown].nameUtf8.c_str(), lostMine, lostTheirs);
	if (now - m_lastBattleNotice >= 10 * kSecond) {
		m_lastBattleNotice = now;
		UnicodeString text;
		text.format(L"BATTLE near %ls: you lost %d, the enemy %d. (Fly there to fight it yourself!)", m_towns[nearTown].name.c_str(), lostMine, lostTheirs);
		notice(text, 6);
	}
}

void GXConquest::checkEnd()
{
	if (m_won || m_defeated || m_towns.empty()) return;
	Int mine = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].owner == OWNER_PLAYER) ++mine;
	if (mine == (Int)m_towns.size()) {
		m_won = TRUE;
		m_endFrame = TheGameLogic->getFrame();
		UnicodeString text;
		text.format(L"THE REGION IS YOURS!  %d towns taken, $%d earned. Play on, or quit from the menu.", m_taken, m_earned);
		notice(text, 20);
		log("conquest: won - %d towns taken, %d lost", m_taken, m_lost);
		return;
	}
	// defeated: nothing of the player's left in the game or parked
	Player *me = player();
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() == me && counts(o)) return;
	}
	if (m_host->conquestParkedNear(0.0, 0.0, 1.0e12f, me->getPlayerIndex(), FALSE) > 0) return;
	m_defeated = TRUE;
	m_endFrame = TheGameLogic->getFrame();
	notice(UnicodeString(L"DEFEAT - your army is gone."), 30);
	log("conquest: defeated - %d towns taken, %d lost", m_taken, m_lost);
}

/** ZHE_CTEST=1: a test aid (nobody at the mouse) - from 12 s the camera flies to the nearest enemy town; once its
garrison is made, twelve of the player's units appear 300 m from it and attack-move to its middle. */
void GXConquest::testAid()
{
	static const char s_mode = getenv("ZHE_CTEST") != nullptr ? getenv("ZHE_CTEST")[0] : '0';	// 1: the nearest town, 2: the nearest of 2000 people or more
	// ZHE_CMAP: the district map - 1 pinned (M) from 15 s, 2 the camera raised to half its fade, 6 to the top
	static const char s_map = getenv("ZHE_CMAP") != nullptr ? getenv("ZHE_CMAP")[0] : '0';
	// ZHE_CBOSSTEST=1: the camera to the nearest boss town at 15 s (as a click on the map); 2: and once its garrison
	// stands, the town taken (the reward, as a real capture gives it)
	static const char s_boss = getenv("ZHE_CBOSSTEST") != nullptr ? getenv("ZHE_CBOSSTEST")[0] : '0';
	if (s_boss != '0' && TheTacticalView != nullptr) {
		Int bi = -1;
		double bd = 1.0e300;
		for (size_t i = 1; i < m_towns.size(); ++i) {
			if (m_towns[i].boss < 0) continue;
			const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay;
			if (dx * dx + dy * dy < bd) { bd = dx * dx + dy * dy; bi = (Int)i; }
		}
		if (bi >= 0 && TheGameLogic->getFrame() - m_startFrame == 15 * kSecond) {
			log("conquest: test - to the boss town %s, %.1f km away", m_towns[bi].nameUtf8.c_str(), sqrt(bd) / 4000.0);
			mapLookAt(m_towns[bi].ax, m_towns[bi].ay);
		}
		Town *bt = bi >= 0 ? &m_towns[bi] : nullptr;
		if (s_boss == '2' && bt != nullptr && bt->garrisoned && bt->owner == OWNER_ENEMY && bt->inWindow && !m_testDone &&
				TheGameLogic->getFrame() - m_startFrame >= 45 * kSecond) {
			m_testDone = TRUE;
			log("conquest: test - the boss town %s taken", bt->nameUtf8.c_str());
			takeTown(*bt, OWNER_PLAYER);
		}
	}
	if (s_map != '0' && TheTacticalView != nullptr && TheGameLogic->getFrame() - m_startFrame == 15 * kSecond) {
		if (s_map == '1' || s_map == '4' || s_map == '8') {
			mapPinRegion();
		} else if (s_map == '3') {
			// the player's units sent to the farthest enemy town (as a right click on the map does), the map up to watch
			Int farthest = -1;
			double farD = 0.0;
			for (size_t i = 1; i < m_towns.size(); ++i) {
				const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay;
				if (m_towns[i].owner == OWNER_ENEMY && dx * dx + dy * dy > farD) { farD = dx * dx + dy * dy; farthest = (Int)i; }
			}
			Int sent = 0;
			for (Object *o = TheGameLogic->getFirstObject(); o != nullptr && farthest >= 0; o = o->getNextObject()) {
				if (o->getControllingPlayer() != player() || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
						o->getAIUpdateInterface() == nullptr) continue;
				m_host->conquestSendFar(o, m_towns[farthest].ax + (double)((Int)rnd(240) - 120), m_towns[farthest].ay + (double)((Int)rnd(240) - 120));
				++sent;
			}
			log("conquest: test - %d units sent to %s", sent, farthest >= 0 ? m_towns[farthest].nameUtf8.c_str() : "-");
			mapPinRegion();
		} else if (s_map == '6' && TheGlobalData->m_maxCameraHeight > 1.0f) {
			// 6: the camera as high as the player's wheel takes it (kMapFadeTo) - the map up by the height (its frame time)
			TheTacticalView->setZoom(3375.0f / TheGlobalData->m_maxCameraHeight);		// (28/11/2026: kMapFadeTo 3600 -> 4500)
		} else if (TheGlobalData->m_maxCameraHeight > 1.0f) {
			TheTacticalView->setZoom(1560.0f / TheGlobalData->m_maxCameraHeight);		// about 2250 above the ground
		}
		log("conquest: test - the district map (%c)", s_map);
	}
	// 4: the map pinned at 15 s, then at 20 s a click on the farthest enemy town (the jump: how long the ground takes)
	// 8: as 4 (the base goes into the pocket), then at 44 s the map pinned, at 46 s a click on the base's house and a
	// builder ordered from what it picks, as the command bar orders it; the base's units are logged every 10 s
	if (s_map == '8' && TheTacticalView != nullptr && m_towns.size() > 1) {
		const UnsignedInt since = TheGameLogic->getFrame() - m_startFrame;
		if (since == 44 * kSecond) mapPinRegion();
		if (since == 75 * kSecond) {		// home again: the base back out of the pocket
			log("conquest: test - a click on home");
			mapLookAt(m_towns[0].ax, m_towns[0].ay);
		}
		if (since == 46 * kSecond) {
			if (m_mapBaseHits.empty()) log("conquest: test - no base house on the map");
			else {
				const Bool picked = mapSelectArmy(m_mapBaseHits[0].x, m_mapBaseHits[0].y - 4);
				const Int army = m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0;
				const ThingTemplate *what = TheThingFactory->findTemplate(AsciiString(kBuilder[army]), FALSE);
				if (picked && what != nullptr) {
					GameMessage *msg = TheMessageStream->appendMessage(GameMessage::MSG_QUEUE_UNIT_CREATE);
					msg->appendIntegerArgument(what->getTemplateID());
					msg->appendIntegerArgument(0);
				}
				log("conquest: test - the base's house clicked (%s), a %s ordered", picked ? "picked" : "missed", kBuilder[army]);
			}
		}
	}
	if ((s_map == '4' || s_map == '8') && TheTacticalView != nullptr && TheGameLogic->getFrame() - m_startFrame == 20 * kSecond && m_towns.size() > 1) {
		size_t farthest = 1;
		double farD = 0.0;
		for (size_t i = 1; i < m_towns.size(); ++i) {
			const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay;
			// within the prebake's square (25 km: 12.5 each way, less a window's half)
			if (fabs(dx) > 11.0 * 4000.0 || fabs(dy) > 11.0 * 4000.0) continue;
			if (dx * dx + dy * dy > farD) { farD = dx * dx + dy * dy; farthest = i; }
		}
		log("conquest: test - a click on %s, %.1f km away", m_towns[farthest].nameUtf8.c_str(), sqrt(farD) / 4000.0);
		mapLookAt(m_towns[farthest].ax, m_towns[farthest].ay);
	}
	// 5: the march to a battle - at 15 s the player's units go to the nearest enemy town 4 km or more away (past the
	// window: parked at its edge, marched across the map); once none is left in the game or on its way, a click on it
	if ((s_map == '5' || s_map == '7') && TheTacticalView != nullptr && m_towns.size() > 1) {
		const UnsignedInt since = TheGameLogic->getFrame() - m_startFrame;
		// a death of the marching squad, by what (a unit gone without one was parked)
		{
			static std::vector<ObjectID> s_watched;
			static std::vector<std::string> s_names;
			if (s_watched.empty() && since > 15 * kSecond && since < 20 * kSecond) {
				for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject())
					if (o->getControllingPlayer() == player() && !o->isKindOf(KINDOF_STRUCTURE) && o->getAIUpdateInterface() != nullptr) {
						s_watched.push_back(o->getID());
						s_names.push_back(o->getTemplate()->getName().str());
					}
				log("conquest: test - watching %d units", (Int)s_watched.size());
			}
			for (size_t i = 0; i < s_watched.size(); ) {
				Object *o = TheGameLogic->findObjectByID(s_watched[i]);
				if (o != nullptr && !o->isEffectivelyDead()) { ++i; continue; }
				if (o == nullptr) log("conquest: test - %s gone (no death seen)", s_names[i].c_str());
				else {
					const DamageInfo *last = o->getBodyModule() != nullptr ? o->getBodyModule()->getLastDamageInfo() : nullptr;
					const Object *src = last != nullptr ? TheGameLogic->findObjectByID(last->in.m_sourceID) : nullptr;
					log("conquest: test - %s died at %.0f,%.0f, by %s (player %d)", o->getTemplate()->getName().str(),
						o->getPosition()->x, o->getPosition()->y, src != nullptr ? src->getTemplate()->getName().str() : "?",
						src != nullptr && src->getControllingPlayer() != nullptr ? src->getControllingPlayer()->getPlayerIndex() : -1);
				}
				s_watched.erase(s_watched.begin() + i);
				s_names.erase(s_names.begin() + i);
			}
		}
		if (since == 15 * kSecond) {
			m_testTown = -1;
			double bestD = 1.0e30;
			for (size_t i = 1; i < m_towns.size(); ++i) {
				const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay, d = sqrt(dx * dx + dy * dy);
				if (m_towns[i].owner == OWNER_ENEMY && d >= 16000.0 && d < bestD) { bestD = d; m_testTown = (Int)i; }
			}
			Int sent = 0;
			for (Object *o = TheGameLogic->getFirstObject(); o != nullptr && m_testTown >= 0; o = o->getNextObject()) {
				if (o->getControllingPlayer() != player() || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
						o->getAIUpdateInterface() == nullptr) continue;
				m_host->conquestSendFar(o, m_towns[m_testTown].ax + (double)((Int)rnd(240) - 120), m_towns[m_testTown].ay + (double)((Int)rnd(240) - 120));
				++sent;
			}
			log("conquest: test - %d units marching to %s, %.1f km", sent, m_testTown >= 0 ? m_towns[m_testTown].nameUtf8.c_str() : "-", bestD / 4000.0);
			mapPinRegion();
		} else if (since > 20 * kSecond && since % kSecond == 0 && m_testTown >= 0 && !m_testDone) {
			// all of them parked and waiting (none in the game, none of the parked still going)
			Int inGame = 0, going = 0, waiting = 0;
			double waitX = 0.0, waitY = 0.0;
			std::string who;
			for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
				if (o->getControllingPlayer() == player() && !o->isKindOf(KINDOF_STRUCTURE) && !o->isKindOf(KINDOF_PROJECTILE) &&
						!o->isKindOf(KINDOF_DOZER) && o->getAIUpdateInterface() != nullptr) {
					++inGame;
					char line[160];
					snprintf(line, sizeof(line), "%s at %.0f,%.0f%s%s%s; ", o->getTemplate()->getName().str(), o->getPosition()->x, o->getPosition()->y,
						o->getAIUpdateInterface()->isMoving() ? " moving" : "", o->getAIUpdateInterface()->isAttacking() ? " attacking" : "",
						o->getContainedBy() != nullptr ? " inside" : "");
					who += line;
				}
			}
			if (since % (30 * kSecond) == 0 && inGame > 0) log("conquest: test - in the game: %s", who.c_str());
			std::vector<GXParkedView> parked;
			m_host->conquestParked(player()->getPlayerIndex(), parked);
			const Town &t = m_towns[m_testTown];
			for (size_t i = 0; i < parked.size(); ++i) {
				if (parked[i].structure) continue;
				if (since % (30 * kSecond) == 0)
					log("conquest: test - parked %s at %.0f,%.0f, goal %d %.0f,%.0f, speed %.0f", parked[i].infantry ? "infantry" : "vehicle",
						parked[i].ax, parked[i].ay, (Int)parked[i].hasGoal, parked[i].gx, parked[i].gy, parked[i].speed);
				const double dx = parked[i].ax - t.ax, dy = parked[i].ay - t.ay;
				if (dx * dx + dy * dy < (t.radius * 1.4) * (t.radius * 1.4)) {
					if (waiting++ == 0) { waitX = parked[i].ax; waitY = parked[i].ay; }
				}
				else ++going;
			}
			if (since % (10 * kSecond) == 0) log("conquest: test - marching: %d in the game, %d on the map, %d at %s", inGame, going, waiting, t.nameUtf8.c_str());
			// 7: the first to wait there are picked by a click on their army's square and sent home
			static Bool s_picked = FALSE;
			if (s_map == '7' && waiting > 0 && !s_picked) {
				s_picked = TRUE;
				Real sx = 0.0f, sy = 0.0f;
				mapToScreen(waitX, waitY, &sx, &sy);
				const Bool picked = mapSelectArmy((Int)sx, (Int)sy);
				log("conquest: test - a click on the army at %.0f,%.0f (screen %.0f,%.0f): %s", waitX, waitY, sx, sy, picked ? "picked" : "missed");
				mapOrder(m_towns[0].ax, m_towns[0].ay, 0);
			}
			if (s_map == '5' && inGame == 0 && going == 0 && waiting > 0) {
				m_testDone = TRUE;
				log("conquest: test - %d units wait at %s: a click on it", waiting, t.nameUtf8.c_str());
				mapLookAt(t.ax, t.ay);
			}
		}
	}
	if (s_map != '0' && TheTacticalView != nullptr && (TheGameLogic->getFrame() - m_startFrame) % (5 * kSecond) == 0)
		log("conquest: test - camera height %.0f, map %.2f, scale %.1f", TheTacticalView->getHeightAboveGround(), m_mapAlpha, mapScale());
	static const Bool s_on = s_mode == '1' || s_mode == '2' || s_mode == '3';
	if (!s_on || TheTacticalView == nullptr || TheGameLogic->getFrame() - m_startFrame < 12 * kSecond) return;
	// 3: the camera at the nearest town of 2000 people, then at its last roadblock (no squad)
	if (s_mode == '3' && (m_testLookX != 0.0 || m_testLookY != 0.0)) {
		Coord3D p;
		m_host->conquestToWindow(m_testLookX, m_testLookY, -1.0e9f, &p);
		TheTacticalView->lookAt(&p);
		return;
	}
	if (m_testDone) {
		// a unit parked and made again has lost its order: every 5 s the player's idle units go at the town again
		if (m_testTown < 0 || (TheGameLogic->getFrame() / kSecond) % 5 != 0) return;
		Town &t = m_towns[m_testTown];
		if (t.owner == OWNER_PLAYER) { m_testDone = FALSE; m_testTown = -1; return; }	// taken: on to the next one
		// the squad is gone (nobody of the player's in the town a minute after it was sent): another one
		if (t.playerNear == 0 && TheGameLogic->getFrame() - m_testSentAt > 60 * kSecond) { m_testDone = FALSE; return; }
		Coord3D mid;
		m_host->conquestToWindow(t.ax, t.ay, -1.0e9f, &mid);
		TheTacticalView->lookAt(&mid);
		// the enemy left in the town: an idle unit goes at the nearest of it (a defence out of its sight is not found by an
		// attack-move that has arrived)
		Object *foe = nullptr;
		{
			Real best = 1.0e30f;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&mid, t.radius * 1.3f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
				if (o->getControllingPlayer() != enemy() || !counts(o)) continue;
				const Real dx = o->getPosition()->x - mid.x, dy = o->getPosition()->y - mid.y;
				const Real d2 = dx * dx + dy * dy;		// the nearest to the middle
				if (d2 < best) { best = d2; foe = o; }
			}
			if (foe != nullptr && foe->getContainedBy() != nullptr) foe = foe->getContainedBy();	// in a house: the house
			if ((TheGameLogic->getFrame() / kSecond) % 30 == 0) {		// what still holds the town, for the log
				std::string what;
				ObjectIterator *it2 = ThePartitionManager->iterateObjectsInRange(&mid, t.radius, FROM_CENTER_2D, nullptr);
				MemoryPoolObjectHolder hold2(it2);
				for (Object *o = it2->first(); o != nullptr; o = it2->next()) {
					if (o->getControllingPlayer() != enemy() || !counts(o)) continue;
					what += o->getTemplate()->getName().str();
					what += o->getContainedBy() != nullptr ? "(inside)" : "";
					if (o->getBodyModule() != nullptr) {
						char hp[32];
						snprintf(hp, sizeof(hp), "[%d/%d] ", (Int)o->getBodyModule()->getHealth(), (Int)o->getBodyModule()->getMaxHealth());
						what += hp;
					} else {
						what += " ";
					}
				}
				Int idle = 0, busy = 0;
				for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
					if (o->getControllingPlayer() != player() || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
							o->getAIUpdateInterface() == nullptr) continue;
					if (o->getAIUpdateInterface()->isAttacking()) ++busy; else ++idle;
				}
				log("conquest: test - %s held by: %s (ours: %d attacking, %d not; target %s)", t.nameUtf8.c_str(), what.c_str(), busy, idle,
					foe != nullptr ? foe->getTemplate()->getName().str() : "-");
			}
		}
		for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
			if (o->getControllingPlayer() != player() || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_DOZER) || o->isKindOf(KINDOF_PROJECTILE) ||
					o->isEffectivelyDead()) continue;
			AIUpdateInterface *ai = o->getAIUpdateInterface();
			if (ai == nullptr || ai->isAttacking() || ai->isMoving()) continue;
			if (foe != nullptr) {
				const Real fx = foe->getPosition()->x - o->getPosition()->x, fy = foe->getPosition()->y - o->getPosition()->y;
				// far: walk up to it (an attack order from far off is dropped when its approach is not found), near: fire
				if (fx * fx + fy * fy > 200.0f * 200.0f) ai->aiAttackMoveToPosition(foe->getPosition(), NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
				else ai->aiAttackObject(foe, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			}
			else ai->aiAttackMoveToPosition(&mid, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		}
		return;
	}
	Int best = -1;
	double bestD = 1.0e30;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		if (m_towns[i].owner != OWNER_ENEMY || (s_mode != '1' && m_towns[i].people < 2000)) continue;
		const double dx = m_towns[i].ax - m_towns[0].ax, dy = m_towns[i].ay - m_towns[0].ay;
		if (dx * dx + dy * dy < bestD) { bestD = dx * dx + dy * dy; best = (Int)i; }
	}
	if (best < 0) return;
	Town &t = m_towns[best];
	Coord3D mid;
	m_host->conquestToWindow(t.ax, t.ay, -1.0e9f, &mid);
	TheTacticalView->lookAt(&mid);
	if (!t.garrisoned || s_mode == '3') return;
	const Int army = m_settings.conquestArmy >= 0 && m_settings.conquestArmy <= 2 ? m_settings.conquestArmy : 0;
	const char *const *squad = army == 1 ? kSquadChina : army == 2 ? kSquadGLA : kSquadUSA;
	Coord3D near1;
	if (!findSpot(mid, t.radius + 300.0f, t.radius + 500.0f, 10.0f, &near1)) return;
	Int made = 0;
	for (Int i = 0; i < 12; ++i) {
		Coord3D p;
		if (!findSpot(near1, 0.0f, 150.0f, 10.0f, &p)) continue;
		Object *o = spawn(squad[i % 10], player(), p, 0.0f);
		if (o == nullptr) continue;
		++made;
		if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&mid, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
	}
	m_testDone = TRUE;
	m_testTown = best;
	m_testSentAt = TheGameLogic->getFrame();
	log("conquest: test squad of %d sent at %s", made, t.nameUtf8.c_str());
}

void GXConquest::update()
{
	if (!m_active || m_host == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	// the towns: asked once the session is there (again after 30 s without an answer)
	if (!m_regionHave && m_host->conquestServerProtocol() >= 6 && (!m_regionAsked || now - m_regionAskedAt > 30 * kSecond)) {
		std::string body;
		const unsigned short km = (unsigned short)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15), minPeople = 300;
		body.append((const char *)&km, 2);
		body.append((const char *)&minPeople, 2);
		m_regionRid = m_host->conquestSend(M_REGION, body);
		m_regionAsked = TRUE;
		m_regionAskedAt = now;
	}
	if (!m_startPlaced && now - m_startFrame >= 2 * kSecond) m_startPlaced = placeStart();
	// the district map's picture, once the towns are in (a server of protocol 7)
	if (m_regionHave && !m_pictureAsked && m_host->conquestServerProtocol() >= 7) {
		std::string body;
		// a region past 25 km: 2048 px, so a town is as sharp as at 25 km (16 MB of texture instead of 4)
		const unsigned short km = (unsigned short)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15),
			size = km > 25 ? 2048 : 1024;
		body.append((const char *)&km, 2);
		body.append((const char *)&size, 2);
		m_picture.rid = m_host->conquestSend(M_REGIONMAP, body);
		m_pictureAsked = TRUE;
	}
	// and the region's chunks made ahead, 25 x 25 km (the owner: once, kept on disk), so a jump across the map finds
	// its ground ready
	static const Bool s_noBake = getenv("ZHE_NOPREBAKE") != nullptr && getenv("ZHE_NOPREBAKE")[0] == '1';	// test aid
	if (m_regionHave && !m_bakeAsked && !s_noBake && m_host->conquestServerProtocol() >= 7) {
		std::string body;
		const unsigned short km = 25;
		body.append((const char *)&km, 2);
		m_bakeRid = m_host->conquestSend(M_PREBAKE, body);
		m_bakeAsked = TRUE;
	}
	// the sites, once the towns are in (a server of protocol 9); again a minute later while it has none
	if (m_regionHave && !m_sitesHave && m_host->conquestServerProtocol() >= 9 && (!m_sitesAsked || now - m_sitesAskedAt > 60 * kSecond)) {
		std::string body;
		const unsigned short km = (unsigned short)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15);
		body.append((const char *)&km, 2);
		m_sitesRid = m_host->conquestSend(M_SITES, body);
		m_sitesAsked = TRUE;
		m_sitesAskedAt = now;
	}
	if (!m_regionHave || now - m_lastCheck < kSecond) return;
	m_lastCheck = now;
	testAid();
	marchParked();
	checkTowns();
	supplyLines();
	payIncome();
	siteEffects();
	// the enemy: its commander (armies across the map), the old scripted counterattacks only with a server without
	// the map's march (never now: kept for reference)
	if (m_settings.conquestCounter && !m_won) {
		commander();
		enemyArrivals();
		fieldBattles();
	}
	if (m_startPlaced && now - m_startFrame > 10 * kSecond) checkEnd();
}

// ------------------------------------------------------------------------------------------------ HUD and radar
void GXConquest::drawHud(Bool debugOverlay)
{
	if (!m_active || TheDisplayStringManager == nullptr || TheFontLibrary == nullptr || TheGameLogic == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	const UnsignedInt end = (m_won || m_defeated) ? m_endFrame : now;
	const Int seconds = (Int)((end - m_startFrame) / kSecond);
	UnicodeString text[4];
	Int mine = 0, towns = 0, sitesMine = 0, sites = 0;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		const Bool site = m_towns[i].site != SITE_NONE;
		(site ? sites : towns) += 1;
		if (m_towns[i].owner == OWNER_PLAYER) (site ? sitesMine : mine) += 1;
	}
	if (!m_regionHave) text[0] = L"CONQUEST   looking up the towns of the region...";
	else if (sites > 0) text[0].format(L"CONQUEST   towns %d / %d   sites %d / %d   income $%d / min   time %d:%02d", mine, towns, sitesMine, sites,
		m_income, seconds / 60, seconds % 60);
	else text[0].format(L"CONQUEST   towns %d / %d   income $%d / min   time %d:%02d", mine, towns, m_income, seconds / 60, seconds % 60);
	if (m_bakeState == 0 && m_bakeTotal > 0) {		// the region being made ahead (prebake)
		UnicodeString bake;
		bake.format(L"   preparing the region %d %%", (Int)(100ull * m_bakeDone / m_bakeTotal));
		text[0].concat(bake);
	}
	// the town nearest where the camera looks
	const Town *closest = nullptr;
	if (TheTacticalView != nullptr && !m_towns.empty()) {
		double cx = 0.0, cy = 0.0;
		m_host->conquestToAbsolute(TheTacticalView->getPosition(), &cx, &cy);
		double best = 1.0e30;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			const double dx = m_towns[i].ax - cx, dy = m_towns[i].ay - cy, d = dx * dx + dy * dy;
			if (d < best) { best = d; closest = &m_towns[i]; }
		}
		if (closest != nullptr) {
			const Int km10 = (Int)(sqrt(best) / 400.0);		// 4 units a metre: tenths of a km
			UnicodeString state;
			if (closest->holder >= 0) {
				const Int left = (Int)((kHoldFrames - (now - closest->holdSince)) / kSecond) + 1;
				state.format(closest->holder == OWNER_PLAYER ? L"taking it: %d s" : L"the enemy takes it back: %d s", left);
			} else if (closest->owner == OWNER_PLAYER) {
				state = L"yours";
			} else if (!closest->garrisoned) {
				state = L"enemy - not scouted";
			} else if (closest->inWindow && closest->surrenderSince != 0) {
				const Int wait = m_settings.conquestDifficulty == GXWorldSettings::Z_EASY ? 40 :
					m_settings.conquestDifficulty == GXWorldSettings::Z_HARD ? 90 : 60;
				const Int left = wait - (Int)((now - closest->surrenderSince) / kSecond);
				state.format(L"enemy (%ls) - only %d in houses: they give up in %d s", kFactionName[closest->faction], closest->inHouses,
					left > 0 ? left : 0);
			} else if (closest->inWindow && closest->enemyNear > 0 && closest->enemyNear <= 3) {
				state.format(L"enemy (%ls) - the last %d, marked", kFactionName[closest->faction], closest->enemyNear);
			} else if (closest->inWindow && closest->inHouses > 0) {
				state.format(L"enemy (%ls) - %d units in town, %d of them in houses", kFactionName[closest->faction], closest->enemyNear,
					closest->inHouses);
			} else {
				state.format(L"enemy (%ls) - %d units in town", kFactionName[closest->faction], closest->enemyNear);
			}
			text[1].format(L"%ls  (%d people, %d.%d km)  -  %ls", closest->name.c_str(), closest->people, km10 / 10, km10 % 10, state.str());
		}
	}
	if (m_attack.target >= 0 && now < m_attack.arriveAt) {
		const Int left = (Int)((m_attack.arriveAt - now) / kSecond) + 1;
		text[2].format(L"ENEMY ATTACK on %ls in %d:%02d  (%d units from %ls)", m_towns[m_attack.target].name.c_str(), left / 60, left % 60,
			m_attack.size, m_towns[m_attack.from].name.c_str());
	} else if (m_settings.conquestCounter && !m_won && m_regionHave && m_nextCommand > now) {
		// the commander: its next move, and (a radio mast of the player's) what it has in reserve
		const Int left = (Int)((m_nextCommand - now) / kSecond);
		const Int sites = sitesOwned(SITE_POWER, OWNER_PLAYER) + sitesOwned(SITE_AIRPORT, OWNER_PLAYER) + sitesOwned(SITE_MILITARY, OWNER_PLAYER) +
			sitesOwned(SITE_INDUSTRY, OWNER_PLAYER) + sitesOwned(SITE_HOSPITAL, OWNER_PLAYER) + sitesOwned(SITE_TOWER, OWNER_PLAYER) +
			sitesOwned(SITE_STATION, OWNER_PLAYER);
		if (intel()) text[2].format(L"Enemy command: next move in %d:%02d, %d in reserve  -  sites yours: %d", left / 60, left % 60, (Int)m_reserves, sites);
		else text[2].format(L"Enemy command: next move in about %d min  -  sites yours: %d (a radio mast shows more)", left / 60 + 1, sites);
	}
	if (now < m_noticeUntil) text[3] = m_notice;
	if (m_hud.empty()) {
		GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 14, TRUE);
		for (Int i = 0; i < 4; ++i) {
			DisplayString *s = TheDisplayStringManager->newDisplayString();
			if (s == nullptr) break;
			s->setFont(font);
			m_hud.push_back(s);
		}
	}
	// the district map, as the camera rises (under the HUD's lines; the labels over the 3D view go with it)
	mapUpdate();
	if (m_mapAlpha > 0.0f) drawMap();
	// the towns' names over them, in their owner's colour (a town changing hands: the seconds left)
	if (TheTacticalView != nullptr && m_mapAlpha < 0.3f) {
		if (m_labels.size() != m_towns.size()) {
			for (size_t i = 0; i < m_labels.size(); ++i) TheDisplayStringManager->freeDisplayString(m_labels[i]);
			m_labels.clear();
			GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 16, TRUE);
			for (size_t i = 0; i < m_towns.size(); ++i) {
				DisplayString *s = TheDisplayStringManager->newDisplayString();
				if (s == nullptr) break;
				s->setFont(font);
				m_labels.push_back(s);
			}
		}
		for (size_t i = 0; i < m_labels.size() && i < m_towns.size(); ++i) {
			const Town &t = m_towns[i];
			Coord3D mid;
			if (!m_host->conquestToWindow(t.ax, t.ay, 0.0f, &mid)) continue;
			mid.z += 120.0f;
			ICoord2D sp;
			if (TheTacticalView->worldToScreenTriReturn(&mid, &sp) != View::WTS_INSIDE_FRUSTUM) continue;
			UnicodeString label;
			if (t.holder >= 0) {
				const Int left = (Int)((kHoldFrames - (now - t.holdSince)) / kSecond) + 1;
				label.format(L"%ls  - %d s", t.name.c_str(), left);
			} else if (t.owner == OWNER_ENEMY && t.boss >= 0) {
				label.format(L"%ls - BOSS: %ls", t.name.c_str(), bossTitle(t.boss));
			} else if (t.owner == OWNER_ENEMY) {
				label.format(L"%ls (%ls)", t.name.c_str(), kFactionName[t.faction]);
			} else {
				label = UnicodeString(t.name.c_str());
			}
			m_labels[i]->setText(label);
			const UnsignedInt colour = t.holder >= 0 ? 0xFFFFDC28 : t.owner == OWNER_PLAYER ? 0xFF60A0FF : t.boss >= 0 ? 0xFFFF9A20 : 0xFFFF5040;
			m_labels[i]->draw(sp.x - m_labels[i]->getWidth() / 2, sp.y, colour, 0xFF000000);
		}
		// the last few enemies holding the town nearest the camera, marked (a stinger site behind the houses is hard to find)
		if (closest != nullptr && closest->owner == OWNER_ENEMY && closest->inWindow && closest->enemyNear <= 3) {
			if (m_marks.empty()) {
				GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 16, TRUE);
				for (Int i = 0; i < 3; ++i) {
					DisplayString *s = TheDisplayStringManager->newDisplayString();
					if (s == nullptr) break;
					s->setFont(font);
					s->setText(UnicodeString(L"V  ENEMY  V"));
					m_marks.push_back(s);
				}
			}
			for (size_t k = 0; k < m_marks.size() && k < 3; ++k) {
				Object *o = closest->lastFoes[k] != INVALID_ID ? TheGameLogic->findObjectByID(closest->lastFoes[k]) : nullptr;
				if (o == nullptr || o->isEffectivelyDead()) continue;
				Coord3D p = *o->getPosition();
				p.z += o->getGeometryInfo().getMaxHeightAbovePosition() + 20.0f;
				ICoord2D sp;
				if (TheTacticalView->worldToScreenTriReturn(&p, &sp) != View::WTS_INSIDE_FRUSTUM) continue;
				m_marks[k]->draw(sp.x - m_marks[k]->getWidth() / 2, sp.y - 20, 0xFFFF3030, 0xFF000000);
			}
		}
	}
	Int y = debugOverlay ? 140 : 40;
	for (size_t i = 0; i < m_hud.size(); ++i) {
		m_hud[i]->setText(text[i]);
		const UnsignedInt colour = i == 2 && m_attack.target >= 0 ? 0xFFFF6050 : i == 3 ? 0xFFFFFFFF : 0xFF90D0FF;
		m_hud[i]->draw(12, y, colour, 0xFF000000);
		y += 22;
	}
}

/** W3DRadar: each town a frame its size - blue the player's, red the enemy's, yellow while it changes hands. */
Int GXConquest::radarAreas(Real *rects, Color *colors, Int max)
{
	GXConquest *self = s_radarOwner;
	if (self == nullptr || !self->m_active || self->m_host == nullptr) return 0;
	Int n = 0;
	for (size_t i = 0; i < self->m_towns.size() && n < max; ++i) {
		const Town &t = self->m_towns[i];
		Coord3D c;
		self->m_host->conquestToWindow(t.ax, t.ay, -1.0e9f, &c);
		rects[n * 4 + 0] = c.x - t.radius;
		rects[n * 4 + 1] = c.y - t.radius;
		rects[n * 4 + 2] = c.x + t.radius;
		rects[n * 4 + 3] = c.y + t.radius;
		colors[n++] = t.holder >= 0 ? GameMakeColor(255, 220, 40, 255) :
			t.owner == OWNER_PLAYER ? GameMakeColor(60, 140, 255, 255) : GameMakeColor(255, 50, 50, 255);
	}
	return n;
}

#endif	// RTS_ZEROHOUR
