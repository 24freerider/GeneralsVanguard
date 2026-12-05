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

// FILE: GXFrontLine.cpp //////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 28/11/2026 World Exploration: THE FRONTLINE MODE (phase 1, the owner's design).
//
// THE BATTLEFIELD is the fixed window (the WORLD tab's AREA, 4 km at least: it never shifts) round the searched place, whose middle
// is the objective. Once all of it is in (frontSettled), it is laid out once:
//   THE AXIS runs along the main road through the objective (the two road exits most opposite each other); the USA's
//   side is one end, the GLA's the other.
//   THE BASES stand on open level fields (the pathfinder's clear cells, little slope): the HQ (large) ~2.2 km from the
//   objective, the field bases (medium, small) between it and the line, off to the sides. Each is a compound facing
//   the front: its production in the middle, its defences on the front edge and corners, its supply and capacity
//   buildings at the back, its decorations on the sides, a fence or wall round it with a gate front and back and a
//   tower on every corner. Large: the command centre and an airfield (the GLA: a palace); medium: a war factory;
//   small: barracks and the men's huts.
//   THE PADS: TechReinforcementPad (at least 5 a side) along each line, facing the objective.
//   THE LINES: 2 km wide, ~700 m from the objective on each side, manned from the first second - heavy tanks where the
//   roads cross the line, light vehicles on the flanks, infantry in the houses near the line and in groups along it,
//   AA among them, artillery 400 m behind, helicopters behind it.
// THE COMMANDER (both sides, every 2 s): a slot's unit standing idle is sent back to its slot (attack-move) or guards
// it; a dead one's slot is filled by the next wave from the bases (every 15 s, made at the base's barracks / factory /
// airfield: no producer of its kind left, no such units); every 45 s the stronger side moves its line 100 m forward,
// a much weaker one falls 100 m back; the objective held alone for 30 s pushes both lines towards the loser. A line at
// the enemy's bases storms the HQ. The player's own orders win: a unit he ordered leaves the commander for good.
// THE END: an HQ (command centre / palace) destroyed.
//
// Everything runs on the logic thread; the layout is spread over a few frames, the commander costs well under a ms
// (ZHE_TRACE logs its cost and the armies every 10 s - the stress test's numbers).
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXFrontLine.h"
#include "W3DDevice/GameClient/GXConquest.h"

#include "Common/Energy.h"
#include "Common/GameAudio.h"		// GXAudioAltitude: the eye's height (the objective's label)
#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/Money.h"
#include "Common/NameKeyGenerator.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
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
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace
{
const UnsignedInt kSecond = LOGICFRAMES_PER_SECOND;
const Real kPi = 3.14159265f;
// distances: 4 world units a metre
const Real kLineDistance = 2800.0f;			// a line's start: 700 m from the objective
const Real kLineMinGap = 700.0f;				// the lines stop this far apart (in contact: ~175 m)
const Real kHoldGap = 1800.0f;					// their march towards each other stops here (~450 m): the assaults cross it
const Real kHQDistance = 8800.0f;				// the HQ: 2.2 km from the objective
const Real kStep = 400.0f;							// a line's move in a fight: 100 m
const Real kApproach = 600.0f;					// the lines' march towards each other before they meet: 150 m a push
const UnsignedInt kPushEvery = 30 * LOGICFRAMES_PER_SECOND;
const Real kObjectiveRadius = 600.0f;		// the objective: 150 m round the middle
const UnsignedInt kObjectiveHold = 30 * LOGICFRAMES_PER_SECOND;
const UnsignedInt kSettleTimeout = 150 * LOGICFRAMES_PER_SECOND;	// laid out anyway after 2.5 min (a chunk never came)
const Real kLotGap = 30.0f;							// a street between two buildings of a compound (7.5 m: the lots' asphalt, a lane)
const Real kRowGap = 48.0f;							// between two rows: a lane (12 m)
const Real kFenceMargin = 56.0f;				// the fence this far outside the outermost buildings (14 m)
const Int kStartShare = 40;							// the armies' first second: 40 % of the side's units, the rest come
const Int kGarrisonMax = 30;						// a base's towers and bunkers: at most this many men in them

// THE ARMIES (the owner: heavy tanks on the roads, light vehicles and scouts on the flanks, artillery behind, AA, air,
// infantry in the buildings). Each role's templates and their weights.
struct Pick { const char *tmpl; Int weight; };
const Pick kUSAHeavy[] = { { "AmericaTankCrusader", 70 }, { "AmericaTankPaladin", 30 } };
const Pick kUSALight[] = { { "AmericaVehicleHumvee", 100 } };
const Pick kUSAInfantry[] = { { "AmericaInfantryRanger", 68 }, { "AmericaInfantryMissileDefender", 32 } };
const Pick kUSAAA[] = { { "AmericaTankAvenger", 100 } };
const Pick kUSAArtillery[] = { { "AmericaVehicleTomahawk", 100 } };
const Pick kUSAAir[] = { { "AmericaVehicleComanche", 100 } };
const Pick kGLAHeavy[] = { { "GLATankScorpion", 65 }, { "GLATankMarauder", 35 } };
const Pick kGLALight[] = { { "GLAVehicleTechnical", 70 }, { "GLAVehicleRocketBuggy", 30 } };
const Pick kGLAInfantry[] = { { "GLAInfantryRebel", 70 }, { "GLAInfantryTunnelDefender", 30 } };
const Pick kGLAAA[] = { { "GLAVehicleQuadCannon", 100 } };
const Pick kGLAArtillery[] = { { "GLAVehicleScudLauncher", 35 }, { "GLAVehicleRocketBuggy", 65 } };
// (the GLA has no aircraft: its share goes to the light vehicles)
// the share of each role on the line (of 100), by side: heavy, light, infantry, AA, artillery, air
const Int kShare[2][6] = { { 22, 13, 42, 8, 7, 8 }, { 22, 20, 44, 7, 7, 0 } };

struct BaseItem { const char *tmpl; Int count; Int where; Int producer; Bool neutral; };
// where (its row, front to back): 1 the defences, 0 the production, 2 power and supply, 3 the men's huts and the
// decorations; producer: -1 none, 0 infantry, 1 vehicles, 2 aircraft; neutral: a decoration or a tower (the neutral
// side's: nobody shoots at a tent - a tower's garrison is the side's)
// (ZeroHourEarth 28/11/2026, the owner: compact compounds, more power plants, more of the field buildings)
const BaseItem kUSALarge[] = {
	{ "AmericaPatriotBattery", 3, 1, -1, FALSE }, { "AmericaFireBase", 2, 1, -1, FALSE }, { "CivilianBunker01", 2, 1, -1, TRUE },
	{ "TechArtilleryPlatform", 1, 1, -1, FALSE },
	{ "AmericaCommandCenter", 1, 0, 1, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE }, { "AmericaBarracks", 2, 0, 0, FALSE },
	{ "QuonsetHut01", 8, 4, -1, FALSE },
	{ "AmericaAirfield", 1, 2, 2, FALSE }, { "AmericaPowerPlant", 4, 2, -1, FALSE }, { "AmericaSupplyCenter", 1, 2, -1, FALSE },
	{ "OilStorageTank01", 2, 2, -1, FALSE },
	{ "Outhouse01", 2, 3, -1, TRUE } };
// (where 4: the men's huts - the owner, 28/11/2026: eight Quonsets side by side, a real US base's barracks row)
const BaseItem kUSAMedium[] = {
	{ "AmericaPatriotBattery", 2, 1, -1, FALSE }, { "AmericaFireBase", 1, 1, -1, FALSE }, { "CivilianBunker01", 1, 1, -1, TRUE },
	{ "TechArtilleryPlatform", 1, 1, -1, FALSE },
	{ "AmericaWarFactory", 1, 0, 1, FALSE }, { "AmericaBarracks", 2, 0, 0, FALSE },
	{ "QuonsetHut01", 6, 4, -1, FALSE },
	{ "AmericaPowerPlant", 2, 2, -1, FALSE }, { "OilStorageTank01", 1, 2, -1, FALSE },
	{ "Outhouse01", 1, 3, -1, TRUE } };
const BaseItem kUSASmall[] = {
	{ "AmericaPatriotBattery", 1, 1, -1, FALSE }, { "CivilianBunker01", 1, 1, -1, TRUE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "QuonsetHut01", 4, 4, -1, FALSE }, { "AmericaPowerPlant", 1, 2, -1, FALSE },
	{ "Outhouse01", 1, 3, -1, TRUE } };
const BaseItem kGLALarge[] = {
	{ "GLAStingerSite", 3, 1, -1, FALSE }, { "GLATunnelNetwork", 2, 1, -1, FALSE }, { "TechArtilleryPlatform", 1, 1, -1, FALSE },
	{ "GLACommandCenter", 1, 0, 1, FALSE }, { "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "GLAPalace", 1, 2, -1, FALSE }, { "GLASupplyStash", 1, 2, -1, FALSE }, { "GLABlackMarket", 1, 2, -1, FALSE },
	{ "TechOilDerrick", 1, 2, -1, FALSE },
	{ "MogadishuDome", 4, 3, -1, FALSE }, { "MogadishuTower04", 2, 3, -1, TRUE }, { "MogadishuTower05", 2, 3, -1, TRUE },
	{ "Tent04", 4, 3, -1, TRUE }, { "Outhouse02", 3, 3, -1, TRUE } };
const BaseItem kGLAMedium[] = {
	{ "GLAStingerSite", 2, 1, -1, FALSE }, { "GLATunnelNetwork", 1, 1, -1, FALSE }, { "TechArtilleryPlatform", 1, 1, -1, FALSE },
	{ "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "GLASupplyStash", 1, 2, -1, FALSE }, { "TechOilDerrick", 1, 2, -1, FALSE },
	{ "MogadishuDome", 3, 3, -1, FALSE }, { "MogadishuTower04", 1, 3, -1, TRUE }, { "MogadishuTower05", 1, 3, -1, TRUE },
	{ "Tent04", 3, 3, -1, TRUE }, { "Outhouse02", 2, 3, -1, TRUE } };
const BaseItem kGLASmall[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE },
	{ "GLABarracks", 1, 0, 0, FALSE },
	{ "MogadishuDome", 2, 3, -1, FALSE }, { "MogadishuTower04", 1, 3, -1, TRUE }, { "MogadishuTower05", 1, 3, -1, TRUE },
	{ "Tent04", 2, 3, -1, TRUE }, { "Outhouse02", 2, 3, -1, TRUE } };

// THE VARIANTS (28/11/2026, the owner: "at least 5 kinds of base, not all from one mould"). Each side's five; the HQ
// one of the large ones, the field bases the rest, no two alike while there are enough.
// USA 1: THE AIRBASE - a flight line of airfields and hangars side by side, fuel farm, Patriots
const BaseItem kUSAAirLarge[] = {
	{ "AmericaPatriotBattery", 3, 1, -1, FALSE }, { "CivilianBunker01", 1, 1, -1, TRUE },
	{ "AmericaCommandCenter", 1, 0, 1, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE }, { "AmericaBarracks", 1, 0, 0, FALSE },
	{ "AmericaAirfield", 2, 4, 2, FALSE }, { "AmericanHangar03", 2, 4, -1, TRUE }, { "CivilianHangar", 1, 4, -1, TRUE },
	{ "AmericaPowerPlant", 2, 2, -1, FALSE }, { "AmericaSupplyCenter", 1, 2, -1, FALSE }, { "FuelTank", 3, 2, -1, TRUE },
	{ "QuonsetHut01", 4, 3, -1, FALSE } };
const BaseItem kUSAAirMedium[] = {
	{ "AmericaPatriotBattery", 2, 1, -1, FALSE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE },
	{ "AmericaAirfield", 1, 4, 2, FALSE }, { "AmericanHangar03", 2, 4, -1, TRUE },
	{ "AmericaPowerPlant", 1, 2, -1, FALSE }, { "FuelTank", 2, 2, -1, TRUE }, { "QuonsetHut01", 3, 3, -1, FALSE } };
// USA 2: THE FIREBASE - a round hilltop position: its guns on a circle round the core, sandbags round it all
const BaseItem kUSAFireLarge[] = {
	{ "AmericaFireBase", 3, 1, -1, FALSE }, { "TechArtilleryPlatform", 2, 1, -1, FALSE }, { "AmericaPatriotBattery", 2, 1, -1, FALSE },
	{ "AmericaCommandCenter", 1, 0, 1, FALSE }, { "AmericaBarracks", 1, 0, 0, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE },
	{ "QuonsetHut01", 6, 4, -1, FALSE },
	{ "AmericaAirfield", 1, 2, 2, FALSE }, { "AmericaPowerPlant", 2, 2, -1, FALSE }, { "Outhouse01", 1, 3, -1, TRUE } };
const BaseItem kUSAFireMedium[] = {
	{ "AmericaFireBase", 2, 1, -1, FALSE }, { "TechArtilleryPlatform", 1, 1, -1, FALSE }, { "AmericaPatriotBattery", 1, 1, -1, FALSE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE }, { "QuonsetHut01", 4, 4, -1, FALSE },
	{ "AmericaPowerPlant", 1, 2, -1, FALSE } };
const BaseItem kUSAFireSmall[] = {
	{ "AmericaFireBase", 2, 1, -1, FALSE }, { "AmericaPatriotBattery", 1, 1, -1, FALSE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "QuonsetHut01", 2, 4, -1, FALSE }, { "AmericaPowerPlant", 1, 2, -1, FALSE } };
// USA 3: THE DEPOT - logistics: supply centres, the fuel and oil tanks, the motor pool, containers stacked
const BaseItem kUSADepotLarge[] = {
	{ "AmericaPatriotBattery", 2, 1, -1, FALSE }, { "CivilianBunker01", 2, 1, -1, TRUE },
	{ "AmericaCommandCenter", 1, 0, 1, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE }, { "AmericaBarracks", 1, 0, 0, FALSE },
	{ "AmericaSupplyCenter", 2, 4, -1, FALSE }, { "AmericaAirfield", 1, 2, 2, FALSE }, { "AmericaPowerPlant", 2, 2, -1, FALSE },
	{ "OilStorageTank01", 3, 2, -1, TRUE }, { "FuelTank", 2, 3, -1, TRUE }, { "QuonsetHut01", 3, 3, -1, FALSE } };
const BaseItem kUSADepotMedium[] = {
	{ "AmericaPatriotBattery", 1, 1, -1, FALSE }, { "CivilianBunker01", 1, 1, -1, TRUE },
	{ "AmericaWarFactory", 1, 0, 1, FALSE }, { "AmericaBarracks", 1, 0, 0, FALSE },
	{ "AmericaSupplyCenter", 1, 2, -1, FALSE }, { "OilStorageTank01", 2, 2, -1, TRUE }, { "AmericaPowerPlant", 1, 2, -1, FALSE },
	{ "FuelTank", 2, 3, -1, TRUE } };
const BaseItem kUSADepotSmall[] = {
	{ "CivilianBunker01", 1, 1, -1, TRUE }, { "AmericaBarracks", 1, 0, 0, FALSE },
	{ "OilStorageTank01", 1, 2, -1, TRUE }, { "AmericaPowerPlant", 1, 2, -1, FALSE }, { "FuelTank", 1, 3, -1, TRUE } };
// USA 4: THE OUTPOST - a combat outpost: bunkers and watch towers, a sandbag wall for a fence
const BaseItem kUSAOutMedium[] = {
	{ "CivilianBunker01", 2, 1, -1, TRUE }, { "AmericaPatriotBattery", 1, 1, -1, FALSE }, { "WatchTower03", 1, 1, -1, TRUE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "AmericaWarFactory", 1, 0, 1, FALSE },
	{ "QuonsetHut01", 4, 4, -1, FALSE }, { "AmericaPowerPlant", 1, 2, -1, FALSE }, { "Outhouse01", 1, 3, -1, TRUE } };
const BaseItem kUSAOutSmall[] = {
	{ "CivilianBunker01", 2, 1, -1, TRUE }, { "WatchTower03", 1, 1, -1, TRUE },
	{ "AmericaBarracks", 1, 0, 0, FALSE }, { "QuonsetHut01", 3, 4, -1, FALSE }, { "AmericaPowerPlant", 1, 2, -1, FALSE },
	{ "Outhouse01", 1, 3, -1, TRUE } };
// GLA 1: THE SCRAPYARD - a junk dealer's yard: a wall of car wrecks, shacks, burnt hulks lying about
const BaseItem kGLAScrapLarge[] = {
	{ "GLAStingerSite", 2, 1, -1, FALSE }, { "GLATunnelNetwork", 2, 1, -1, FALSE },
	{ "GLACommandCenter", 1, 0, 1, FALSE }, { "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "GLABlackMarket", 1, 2, -1, FALSE }, { "GLASupplyStash", 1, 2, -1, FALSE },
	{ "Shack", 3, 3, -1, TRUE }, { "JunkDealerStand", 2, 3, -1, TRUE }, { "Tent01", 2, 3, -1, TRUE } };
const BaseItem kGLAScrapMedium[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLATunnelNetwork", 1, 1, -1, FALSE },
	{ "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE }, { "GLASupplyStash", 1, 2, -1, FALSE },
	{ "Shack", 2, 3, -1, TRUE }, { "JunkDealerStand", 1, 3, -1, TRUE } };
const BaseItem kGLAScrapSmall[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE }, { "Shack", 2, 3, -1, TRUE }, { "Tent02", 1, 3, -1, TRUE } };
// GLA 2: THE VILLAGE - a stronghold among clay houses and towers, scattered, short walls between them
const BaseItem kGLAVillageLarge[] = {
	{ "GLAStingerSite", 2, 1, -1, FALSE }, { "GLATunnelNetwork", 2, 1, -1, FALSE },
	{ "GLACommandCenter", 1, 0, 1, FALSE }, { "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "GLAPalace", 1, 2, -1, FALSE }, { "GLASupplyStash", 1, 2, -1, FALSE },
	{ "MogadishuDome", 5, 3, -1, FALSE }, { "MogadishuTower04", 2, 3, -1, TRUE }, { "MogadishuTower05", 2, 3, -1, TRUE },
	{ "Shack", 2, 3, -1, TRUE }, { "WaterTower", 1, 3, -1, TRUE } };
const BaseItem kGLAVillageMedium[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLATunnelNetwork", 1, 1, -1, FALSE },
	{ "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "MogadishuDome", 4, 3, -1, FALSE }, { "MogadishuTower04", 1, 3, -1, TRUE }, { "MogadishuTower05", 1, 3, -1, TRUE },
	{ "Shack", 1, 3, -1, TRUE } };
const BaseItem kGLAVillageSmall[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "MogadishuDome", 3, 3, -1, FALSE }, { "MogadishuTower04", 1, 3, -1, TRUE } };
// GLA 3: THE HIDDEN CAMP - tents and camouflage nets, tunnels, nothing in rows
const BaseItem kGLACampLarge[] = {
	{ "GLAStingerSite", 2, 1, -1, FALSE }, { "GLATunnelNetwork", 3, 1, -1, FALSE },
	{ "GLACommandCenter", 1, 0, 1, FALSE }, { "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "GLASupplyStash", 1, 2, -1, FALSE },
	{ "Tent01", 2, 3, -1, TRUE }, { "Tent02", 2, 3, -1, TRUE }, { "Tent03", 2, 3, -1, TRUE }, { "Tent04", 2, 3, -1, TRUE },
	{ "CargoNet", 2, 3, -1, TRUE }, { "CargoNet02", 2, 3, -1, TRUE }, { "Outhouse02", 2, 3, -1, TRUE } };
const BaseItem kGLACampMedium[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLATunnelNetwork", 2, 1, -1, FALSE },
	{ "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "Tent01", 1, 3, -1, TRUE }, { "Tent02", 1, 3, -1, TRUE }, { "Tent03", 1, 3, -1, TRUE }, { "Tent04", 1, 3, -1, TRUE },
	{ "CargoNet", 2, 3, -1, TRUE }, { "CargoNet02", 1, 3, -1, TRUE } };
const BaseItem kGLACampSmall[] = {
	{ "GLATunnelNetwork", 1, 1, -1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "Tent02", 1, 3, -1, TRUE }, { "Tent03", 1, 3, -1, TRUE }, { "Tent04", 1, 3, -1, TRUE }, { "CargoNet", 2, 3, -1, TRUE } };
// GLA 4: THE OIL FIELD - derricks and pumps, the tank farm, the money's buildings
const BaseItem kGLAOilLarge[] = {
	{ "GLAStingerSite", 2, 1, -1, FALSE }, { "GLATunnelNetwork", 1, 1, -1, FALSE }, { "TechArtilleryPlatform", 1, 1, -1, FALSE },
	{ "GLACommandCenter", 1, 0, 1, FALSE }, { "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "TechOilDerrick", 3, 4, -1, FALSE }, { "OilStorageTank01", 3, 2, -1, TRUE }, { "GLASupplyStash", 1, 2, -1, FALSE },
	{ "GLABlackMarket", 1, 2, -1, FALSE }, { "GLAPalace", 1, 2, -1, FALSE },
	{ "FuelTank", 2, 3, -1, TRUE }, { "Pump", 3, 3, -1, TRUE }, { "Shack", 1, 3, -1, TRUE } };
const BaseItem kGLAOilMedium[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLATunnelNetwork", 1, 1, -1, FALSE },
	{ "GLAArmsDealer", 1, 0, 1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "TechOilDerrick", 2, 4, -1, FALSE }, { "OilStorageTank01", 2, 2, -1, TRUE }, { "GLASupplyStash", 1, 2, -1, FALSE },
	{ "Pump", 2, 3, -1, TRUE } };
const BaseItem kGLAOilSmall[] = {
	{ "GLAStingerSite", 1, 1, -1, FALSE }, { "GLABarracks", 1, 0, 0, FALSE },
	{ "TechOilDerrick", 1, 4, -1, FALSE }, { "OilStorageTank01", 1, 2, -1, TRUE }, { "Pump", 1, 3, -1, TRUE } };

enum Layout { LAYOUT_ROWS = 0, LAYOUT_RING, LAYOUT_SCATTER };
enum Yard { YARD_FOB = 0, YARD_AIR, YARD_FIRE, YARD_DEPOT, YARD_OUTPOST, YARD_FORT, YARD_SCRAP, YARD_VILLAGE, YARD_CAMP, YARD_OIL };
struct StyleDef
{
	const char *name;
	const BaseItem *items[3];			///< by size: small, medium, large (nullptr: not that size)
	Int counts[3];
	Int layout;
	Real aspect;									///< rows: the compound's width over a square's
	const char *pad;							///< the compound's ground
	const char *lot;							///< the core's lots (nullptr: none)
	Real berm;										///< the earth wall's height (0: none)
	Real rough;										///< the pad's outline wandering
	const char *fence, *fence2;		///< its perimeter's pieces, in turn (nullptr: none)
	const char *tower;						///< the corners' (nullptr: none)
	Int rings, frontRings;				///< fortify: the sandbag rings all round, and more on the front
	Real shape;										///< the rings' superellipse exponent: 4 a rounded rectangle, 2 an ellipse
	Int yard;
};
#define FL_N(t) (Int)(sizeof(t) / sizeof(t[0]))
const StyleDef kStyles[2][5] = {
	{
		{ "FOB", { kUSASmall, kUSAMedium, kUSALarge }, { FL_N(kUSASmall), FL_N(kUSAMedium), FL_N(kUSALarge) }, LAYOUT_ROWS, 1.0f,
			"SandType1", "ConcreteType1", 0.0f, 40.0f, "ChainLinkFence01", nullptr, "GuardTower", 2, 0, 4.0f, YARD_FOB },
		{ "airbase", { nullptr, kUSAAirMedium, kUSAAirLarge }, { 0, FL_N(kUSAAirMedium), FL_N(kUSAAirLarge) }, LAYOUT_ROWS, 1.7f,
			"SandType1", "ConcreteType1", 0.0f, 30.0f, "ChainLinkFence01", nullptr, "GuardTower", 1, 1, 4.0f, YARD_AIR },
		{ "firebase", { kUSAFireSmall, kUSAFireMedium, kUSAFireLarge }, { FL_N(kUSAFireSmall), FL_N(kUSAFireMedium), FL_N(kUSAFireLarge) },
			LAYOUT_RING, 1.0f, "SandType1", "ConcreteType1", 14.0f, 50.0f, "SandBagWall01", nullptr, nullptr, 2, 0, 2.0f, YARD_FIRE },
		{ "depot", { kUSADepotSmall, kUSADepotMedium, kUSADepotLarge }, { FL_N(kUSADepotSmall), FL_N(kUSADepotMedium), FL_N(kUSADepotLarge) },
			LAYOUT_ROWS, 1.3f, "SandType1", "AsphaltType1", 0.0f, 40.0f, "ChainLinkFence01", nullptr, "GuardTower", 1, 1, 4.0f, YARD_DEPOT },
		{ "outpost", { kUSAOutSmall, kUSAOutMedium, nullptr }, { FL_N(kUSAOutSmall), FL_N(kUSAOutMedium), 0 }, LAYOUT_ROWS, 1.0f,
			"SandType1", nullptr, 12.0f, 60.0f, "SandBagWall01", "SandBagWall02", "GuardTower", 2, 0, 3.0f, YARD_OUTPOST },
	},
	{
		{ "fortress", { kGLASmall, kGLAMedium, kGLALarge }, { FL_N(kGLASmall), FL_N(kGLAMedium), FL_N(kGLALarge) }, LAYOUT_ROWS, 1.0f,
			"SandType1", nullptr, 18.0f, 60.0f, "ConcreteWall01", nullptr, "WoodTower", 3, 2, 4.0f, YARD_FORT },
		{ "scrapyard", { kGLAScrapSmall, kGLAScrapMedium, kGLAScrapLarge }, { FL_N(kGLAScrapSmall), FL_N(kGLAScrapMedium), FL_N(kGLAScrapLarge) },
			LAYOUT_SCATTER, 1.0f, "SandType1", nullptr, 0.0f, 80.0f, "CarJunk01", "CarJunk02", "WoodTower", 2, 1, 3.0f, YARD_SCRAP },
		{ "village", { kGLAVillageSmall, kGLAVillageMedium, kGLAVillageLarge },
			{ FL_N(kGLAVillageSmall), FL_N(kGLAVillageMedium), FL_N(kGLAVillageLarge) }, LAYOUT_SCATTER, 1.0f, "SandType1", nullptr, 0.0f, 90.0f,
			"BrickWall02", nullptr, "WoodTower", 2, 1, 3.0f, YARD_VILLAGE },
		{ "camp", { kGLACampSmall, kGLACampMedium, kGLACampLarge }, { FL_N(kGLACampSmall), FL_N(kGLACampMedium), FL_N(kGLACampLarge) },
			LAYOUT_SCATTER, 1.0f, "SandType1", nullptr, 0.0f, 100.0f, nullptr, nullptr, nullptr, 2, 0, 2.0f, YARD_CAMP },
		{ "oilfield", { kGLAOilSmall, kGLAOilMedium, kGLAOilLarge }, { FL_N(kGLAOilSmall), FL_N(kGLAOilMedium), FL_N(kGLAOilLarge) },
			LAYOUT_ROWS, 1.4f, "SandType1", nullptr, 14.0f, 70.0f, "BrickWall02", nullptr, "WoodTower", 2, 1, 4.0f, YARD_OIL },
	} };
#undef FL_N

const char *const kHQName[2] = { "AmericaCommandCenter", "GLACommandCenter" };
const WideChar *const kSideName[2] = { L"USA", L"GLA" };

Real dist2(const Coord3D &a, const Coord3D &b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); }

Bool fights(const Object *o)
{
	return o != nullptr && !o->isEffectivelyDead() && o->getAIUpdateInterface() != nullptr && !o->isKindOf(KINDOF_STRUCTURE) &&
		!o->isKindOf(KINDOF_PROJECTILE) && !o->isKindOf(KINDOF_INERT) && !o->isKindOf(KINDOF_DOZER) && !o->isKindOf(KINDOF_HARVESTER) &&
		!o->isKindOf(KINDOF_MINE);
}
}

// ------------------------------------------------------------------------------------------------ small things
UnsignedInt GXFrontLine::rnd(UnsignedInt n)
{
	m_roll = m_roll * 1664525u + 1013904223u;
	return n > 0 ? (m_roll >> 8) % n : 0;
}

void GXFrontLine::log(const char *format, ...)
{
	if (m_host == nullptr) return;
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	m_host->conquestLog(text);
}

void GXFrontLine::notice(const UnicodeString &text, Int seconds)
{
	m_notice = text;
	m_noticeUntil = TheGameLogic->getFrame() + (UnsignedInt)seconds * kSecond;
}

Player *GXFrontLine::sidePlayer(Int side) const
{
	if (ThePlayerList == nullptr) return nullptr;
	return side == USA ? ThePlayerList->getLocalPlayer() : ThePlayerList->findPlayerWithNameKey(NAMEKEY("Enemy"));
}

Bool GXFrontLine::inside(const Coord3D &p, Real margin) const
{
	const Real lo = m_origin + margin, hi = m_origin + m_window - margin;
	return p.x >= lo && p.y >= lo && p.x <= hi && p.y <= hi;
}

Coord3D GXFrontLine::right(Int side) const
{
	const Coord3D &d = m_sides[side].dir;
	Coord3D r;
	r.x = d.y; r.y = -d.x; r.z = 0.0f;
	return r;
}

Coord3D GXFrontLine::along(Int side, Real dist, Real across) const
{
	const Coord3D &d = m_sides[side].dir;
	const Coord3D r = right(side);
	Coord3D p;
	p.x = m_target.x + d.x * dist + r.x * across;
	p.y = m_target.y + d.y * dist + r.y * across;
	p.z = 0.0f;
	return p;
}

Real GXFrontLine::facing(Int side) const
{
	return atan2f(-m_sides[side].dir.y, -m_sides[side].dir.x);
}

Real GXFrontLine::footprint(const char *tmplName) const
{
	const ThingTemplate *t = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(tmplName), FALSE) : nullptr;
	if (t == nullptr) return 30.0f;
	const Real r = t->getTemplateGeometryInfo().getBoundingCircleRadius();
	return r > 8.0f ? r : 8.0f;
}

/** (6/12/2026) the weapons reach 1.5 times as far in the FrontLine (GXUnitLevels::setRangeScale): the sight too, or a
unit would not see what it could hit - once a unit, the line's and the bases' defences. */
void GXFrontLine::widenSight(Object *o)
{
	if (o == nullptr || !m_sighted.insert(o->getID()).second) return;
	o->setVisionRange(o->getVisionRange() * kSightScale);
	o->setShroudClearingRange(o->getShroudClearingRange() * kSightScale);
}

Object *GXFrontLine::spawn(const char *tmplName, Player *owner, const Coord3D &at, Real angle)
{
	const ThingTemplate *tmpl = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(tmplName), FALSE) : nullptr;
	if (tmpl == nullptr || owner == nullptr) {
		log("frontline: no template %s", tmplName);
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
	widenSight(obj);
	return obj;
}

/** Free level ground: every pathfinder cell of the square clear, its heights within a few metres. */
Bool GXFrontLine::clearSpot(const Coord3D &c, Real half) const
{
	if (TheAI == nullptr || TheAI->pathfinder() == nullptr || !inside(c, half + 200.0f)) return FALSE;
	Pathfinder *pf = TheAI->pathfinder();
	Real zMin = 1.0e9f, zMax = -1.0e9f;
	const Real step = half > 40.0f ? 15.0f : 10.0f;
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
	return zMax - zMin < 12.0f + half * 0.25f;
}

Bool GXFrontLine::findSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out)
{
	for (Int k = 0; k < 30; ++k) {
		const Real a = (Real)rnd(3600) * (kPi / 1800.0f);
		const Real r = minR + (maxR - minR) * rndf();
		Coord3D c;
		c.x = around.x + cosf(a) * r;
		c.y = around.y + sinf(a) * r;
		c.z = 0.0f;
		if (!clearSpot(c, half)) continue;
		*out = c;
		return TRUE;
	}
	return FALSE;
}

Bool GXFrontLine::managed(Object *o) const
{
	AIUpdateInterface *ai = o != nullptr ? o->getAIUpdateInterface() : nullptr;
	// (the unit the player plays: his, whatever its last order was - AIUpdate.h)
	return ai != nullptr && ai->getLastCommandSource() != CMD_FROM_PLAYER && o->getID() != g_gxPlayedUnit;
}

// ------------------------------------------------------------------------------------------------ start / end
void GXFrontLine::start(GXConquestHost *host, GXFrontLineHost *front, const GXWorldSettings &settings)
{
	end();
	m_host = host;
	m_front = front;
	m_settings = settings;
	if (!settings.frontLine() || host == nullptr || m_front == nullptr) return;
	if (sidePlayer(USA) == nullptr || sidePlayer(GLA) == nullptr) {
		log("frontline: the base map has no Enemy side (not the CA variant): no FrontLine");
		return;
	}
	m_active = TRUE;
	m_stage = STAGE_WAIT;
	m_step = 0;
	m_startFrame = TheGameLogic->getFrame();
	m_winner = -1;
	m_objectiveOwner = m_objectiveHolder = -1;
	double sx = 0.0, sy = 0.0;
	host->conquestSpawnPoint(&sx, &sy);
	m_roll = (UnsignedInt)((Int)sx * 31 + (Int)sy) | 1u;
	for (Int s = 0; s < SIDES; ++s) {
		m_sides[s] = Side();
		m_sides[s].faction = s;
		m_sides[s].player = sidePlayer(s);
	}
	notice(UnicodeString(L"FRONTLINE: preparing the battlefield..."), 600);
	log("frontline: started - %d units, %d bases a side, %s", settings.frontLineUnits, settings.frontLineBases,
		settings.lockedWindow() ? "the fixed battlefield" : "the world streams on");
}

void GXFrontLine::end()
{
	for (size_t i = 0; i < m_hud.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_hud[i]);
	}
	m_hud.clear();
	if (m_objectiveLabel != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_objectiveLabel);
	m_objectiveLabel = nullptr;
	for (Int s = 0; s < SIDES; ++s) m_sides[s] = Side();
	m_assaults.clear();
	m_projects.clear();
	m_workers.clear();
	m_reactedAt.clear();
	m_sighted.clear();
	m_projectsDone = m_projectsStarted = 0;
	m_nextProject = 0;
	m_active = FALSE;
	m_host = nullptr;
	m_front = nullptr;
}

/** HIT FROM AFAR (ZeroHourEarth 29/11/2026, the owner: "shot from afar, a unit should come for me - it stood"): one of
the FrontLine's line units hit by an enemy beyond its own weapon's reach goes for it - attacks it, chasing - with the
nearest two or three of its side's free units within 75 m that can hit it too; for 25 s the commander leaves them be,
then they go back to their places. A unit answers once in 6 s (a burst of rockets is one answer); a building, a unit in
a house, the played unit and the player's own ones never. */
void GXFrontLine::onDamaged(Object *victim, Object *damager)
{
	if (!m_active || m_stage < STAGE_ARMY || victim == nullptr || damager == nullptr) return;
	if (victim->isKindOf(KINDOF_STRUCTURE) || victim->isKindOf(KINDOF_IMMOBILE) || victim->getContainedBy() != nullptr) return;
	if (victim->getID() == g_gxPlayedUnit || !managed(victim)) return;
	Int s = -1;
	for (Int k = 0; k < SIDES; ++k) if (victim->getControllingPlayer() == m_sides[k].player) s = k;
	if (s < 0 || damager->getRelationship(victim) != ENEMIES || damager->isEffectivelyDead()) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	std::map<ObjectID, UnsignedInt>::iterator was = m_reactedAt.find(victim->getID());
	if (was != m_reactedAt.end() && now - was->second < 4 * kSecond) return;
	// (6/12/2026, the owner: "I shoot from afar and often they do not even start") not only well beyond its reach: any hit
	// it does not answer already - its own target that one, or no target at all (the game's own retaliation left many
	// standing: out of their sight, or busy moving along the line). One busy with another enemy keeps it.
	{
		AIUpdateInterface *vai = victim->getAIUpdateInterface();
		if (vai != nullptr && vai->isAttacking()) return;
	}
	Real reach = 0.0f;
	for (Int slot = PRIMARY_WEAPON; slot <= TERTIARY_WEAPON; ++slot) {
		const Weapon *w = victim->getWeaponInWeaponSlot((WeaponSlotType)slot);
		const Real r = w != nullptr ? w->getAttackRange(victim) : 0.0f;
		reach = r > reach ? r : reach;
	}
	const Real dx = damager->getPosition()->x - victim->getPosition()->x, dy = damager->getPosition()->y - victim->getPosition()->y;
	if (reach <= 0.0f) return;
	if (m_reactedAt.size() > 4000) m_reactedAt.clear();
	m_reactedAt[victim->getID()] = now;
	// it and the nearest free ones of its side's line around it
	Side &side = m_sides[s];
	std::vector<std::pair<Real, size_t> > mates;
	size_t own = side.slots.size();
	for (size_t i = 0; i < side.slots.size(); ++i) {
		const Slot &slot = side.slots[i];
		if (slot.unit == INVALID_ID || slot.role == ROLE_DEFENCE || slot.role == ROLE_AIR) continue;
		if (slot.unit == victim->getID()) { own = i; continue; }
		if (slot.reactUntil > now) continue;
		Object *o = TheGameLogic->findObjectByID(slot.unit);
		if (o == nullptr || o->isEffectivelyDead() || o->getContainedBy() != nullptr || !managed(o)) continue;
		const Real d2 = dist2(*o->getPosition(), *victim->getPosition());
		if (d2 > 600.0f * 600.0f) continue;		// 150 m round it
		mates.push_back(std::make_pair(d2, i));
	}
	if (own == side.slots.size()) return;		// (not one of the line's: a garrison, a defence)
	std::sort(mates.begin(), mates.end());
	if (mates.size() > 5) mates.resize(5);
	mates.insert(mates.begin(), std::make_pair(0.0f, own));
	Int went = 0;
	for (size_t k = 0; k < mates.size(); ++k) {
		Slot &slot = side.slots[mates[k].second];
		Object *o = TheGameLogic->findObjectByID(slot.unit);
		AIUpdateInterface *ai = o != nullptr ? o->getAIUpdateInterface() : nullptr;
		if (ai == nullptr) continue;
		const CanAttackResult can = o->getAbleToAttackSpecificObject(ATTACK_NEW_TARGET, damager, CMD_FROM_AI);
		if (can != ATTACKRESULT_POSSIBLE && can != ATTACKRESULT_POSSIBLE_AFTER_MOVING) continue;
		ai->aiAttackObject(damager, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		slot.reactUntil = now + 25 * kSecond;
		slot.orderedAt = now;
		m_reactedAt[o->getID()] = now;
		++went;
	}
	if (went > 0) log("frontline: %s %s hit from %.0f m by %s - %d go for it", s == USA ? "USA" : "GLA",
		victim->getTemplate()->getName().str(), sqrtf(dx * dx + dy * dy) / 4.0f, damager->getTemplate()->getName().str(), went);
}

/** THE REAL WORLD ROUND THE BATTLEFIELD (4/12/2026, the owner): drawn, out of bounds. The ground cannot go there (its
pathfinder cells are impassable); an aircraft over it more than 300 m past the edge is sent back over the battlefield.
Not a support power's plane (EMP hardened, not selectable: it comes in from the map's edge and leaves by it). */
void GXFrontLine::leash()
{
	if (m_origin <= 0.0f) return;
	const Real kOut = 1200.0f;			// 300 m past the edge
	const Real kBack = 800.0f;			// sent to 200 m inside it
	const Real lo = m_origin + kBack, hi = m_origin + m_window - kBack;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (!o->isKindOf(KINDOF_AIRCRAFT) || o->isKindOf(KINDOF_EMP_HARDENED) || !o->isSelectable() || o->isEffectivelyDead()) continue;
		if (!o->isAirborneTarget()) continue;
		const Coord3D *p = o->getPosition();
		if (inside(*p, -kOut)) continue;
		AIUpdateInterface *ai = o->getAIUpdateInterface();
		if (ai == nullptr) continue;
		Coord3D back = *p;
		back.x = back.x < lo ? lo : back.x > hi ? hi : back.x;
		back.y = back.y < lo ? lo : back.y > hi ? hi : back.y;
		back.z = TheTerrainLogic->getGroundHeight(back.x, back.y);
		ai->aiMoveToPosition(&back, CMD_FROM_AI);
	}
}

// ------------------------------------------------------------------------------------------------ the layout
/** The axis along the main road through the objective, the lines and the bases' sites. */
void GXFrontLine::plan()
{
	m_window = m_front->frontWindowSize();
	m_origin = m_front->frontPlayOrigin();
	double sx = 0.0, sy = 0.0;
	m_host->conquestSpawnPoint(&sx, &sy);
	if (!m_host->conquestToWindow(sx, sy, 0.0f, &m_target)) {
		m_target.x = m_target.y = m_origin + m_window * 0.5f;
	}
	// the distances by the window's size (the WORLD tab's AREA, 28/11/2026 the owner): the HQ 2.2 km out where there is
	// room (6.4 km and more), else 1.1 km short of the edge; the lines a third of the way out, 400..700 m
	m_hqDist = m_window * 0.5f - 1100.0f;
	m_hqDist = m_hqDist > kHQDistance ? kHQDistance : m_hqDist;
	m_lineDist = m_hqDist * 0.32f;
	m_lineDist = m_lineDist > kLineDistance ? kLineDistance : m_lineDist < 1600.0f ? 1600.0f : m_lineDist;
	m_halfWidth = m_window * 0.5f - 1600.0f;
	m_halfWidth = m_halfWidth > 4000.0f ? 4000.0f : m_halfWidth < 2400.0f ? 2400.0f : m_halfWidth;
	// the objective must leave room for both sides: within the middle of the window
	const Real lim = m_window * 0.5f - m_hqDist - 600.0f;
	const Real mid = m_origin + m_window * 0.5f;
	if (lim > 0.0f) {
		m_target.x = m_target.x < mid - lim ? mid - lim : m_target.x > mid + lim ? mid + lim : m_target.x;
		m_target.y = m_target.y < mid - lim ? mid - lim : m_target.y > mid + lim ? mid + lim : m_target.y;
	} else {
		m_target.x = m_target.y = mid;
	}
	m_target.z = TheTerrainLogic->getGroundHeight(m_target.x, m_target.y);
	// the axis: the two road exits (600 m round the objective) most opposite each other; one: it and its opposite
	Real exits[4 * 8];
	const Int n = m_host->conquestRoadExits(m_target, 2400.0f, exits, 8);
	Real ax = 1.0f, ay = 0.0f;
	if (n >= 2) {
		Real best = 2.0f;
		for (Int i = 0; i < n; ++i) {
			for (Int j = i + 1; j < n; ++j) {
				const Real ix = exits[4 * i] - m_target.x, iy = exits[4 * i + 1] - m_target.y;
				const Real jx = exits[4 * j] - m_target.x, jy = exits[4 * j + 1] - m_target.y;
				const Real li = sqrtf(ix * ix + iy * iy), lj = sqrtf(jx * jx + jy * jy);
				if (li < 1.0f || lj < 1.0f) continue;
				const Real cosang = (ix * jx + iy * jy) / (li * lj);
				if (cosang < best) {
					best = cosang;
					ax = ix / li - jx / lj;
					ay = iy / li - jy / lj;
				}
			}
		}
	} else if (n == 1) {
		ax = exits[0] - m_target.x;
		ay = exits[1] - m_target.y;
	} else {
		const Real a = (Real)rnd(360) * kPi / 180.0f;
		ax = cosf(a); ay = sinf(a);
	}
	const Real len = sqrtf(ax * ax + ay * ay);
	if (len < 1.0e-3f) { ax = 1.0f; ay = 0.0f; } else { ax /= len; ay /= len; }
	m_sides[USA].dir.x = ax; m_sides[USA].dir.y = ay; m_sides[USA].dir.z = 0.0f;
	m_sides[GLA].dir.x = -ax; m_sides[GLA].dir.y = -ay; m_sides[GLA].dir.z = 0.0f;
	// the HQ as far out as the window allows (less where the axis runs to a corner)
	Real hq = m_hqDist;
	for (Int s = 0; s < SIDES; ++s) {
		while (hq > m_lineDist + 2000.0f && !inside(along(s, hq, 0.0f), 1100.0f)) hq -= 200.0f;
	}
	const Int bases = m_settings.frontLineBases < 2 ? 2 : m_settings.frontLineBases > 5 ? 5 : m_settings.frontLineBases;
	for (Int s = 0; s < SIDES; ++s) {
		Side &side = m_sides[s];
		side.line = side.lineHome = m_lineDist;
		side.bases.clear();
		// the HQ, then the field bases: medium, small, medium, small - alternately left and right, between the line and
		// the HQ, the medium ones nearer the HQ. Each laid out first (its size), then put on an open field near its
		// wanted place (ZeroHourEarth 28/11/2026, the owner: where there is room and nothing stands)
		side.bases.resize((size_t)bases);
		for (Int i = 0; i < bases; ++i) side.bases[(size_t)i].size = i == 0 ? LARGE : (i % 2 == 1 ? MEDIUM : SMALL);
		pickStyles(s);
		std::vector<Base> styled;
		styled.swap(side.bases);
		for (Int i = 0; i < bases; ++i) {
			Base b = styled[(size_t)i];
			layoutBase(s, b);
			Coord3D want;
			if (i == 0) want = along(s, hq, 0.0f);
			else {
				const Real lateral = (i % 2 == 1 ? 1.0f : -1.0f) * (b.size == MEDIUM ? 3000.0f : 2400.0f) * (i >= 3 ? 1.6f : 1.0f);
				const Real dist = b.size == MEDIUM ? hq - 2000.0f : m_lineDist + 2400.0f;
				want = along(s, dist, lateral);
			}
			// an open field for the compound and its first ring (the outer rings take what room there is: an arc that meets
			// a house or a wood leaves a gap there)
			const Real radius = sqrtf((b.halfF + 240.0f) * (b.halfF + 240.0f) + (b.halfR + 240.0f) * (b.halfR + 240.0f));
			if (!findBaseSite(s, want, radius, &b.at)) {
				log("frontline: %s base %d: no open field near (%.0f, %.0f) - the least cluttered one", s == USA ? "USA" : "GLA", i, want.x, want.y);
			}
			b.at.z = TheTerrainLogic->getGroundHeight(b.at.x, b.at.y);
			side.bases.push_back(b);
		}
	}
	log("frontline: objective (%.0f, %.0f), axis (%.2f, %.2f) from %d road exits, HQs %.1f km out", m_target.x, m_target.y, ax, ay, n,
		hq / 4000.0f);
	for (Int s = 0; s < SIDES; ++s) {
		char names[256] = "";
		for (size_t i = 0; i < m_sides[s].bases.size(); ++i) {
			const size_t len = strlen(names);
			snprintf(names + len, sizeof(names) - len, "%s%s", i > 0 ? ", " : "", kStyles[s][m_sides[s].bases[i].style].name);
		}
		log("frontline: %s bases: %s", s == USA ? "USA" : "GLA", names);
	}
}

/** Each base's variant: the HQ one of the large ones (ZHE_FLSTYLE=n: that one, a test aid), the field bases the others
of their size, no two alike while some are left. */
void GXFrontLine::pickStyles(Int s)
{
	Side &side = m_sides[s];
	Bool used[5] = { FALSE, FALSE, FALSE, FALSE, FALSE };
	const char *forced = getenv("ZHE_FLSTYLE");
	for (size_t i = 0; i < side.bases.size(); ++i) {
		Base &b = side.bases[i];
		Int fits[5], nFits = 0, fresh[5], nFresh = 0;
		for (Int k = 0; k < 5; ++k) {
			if (kStyles[s][k].items[b.size] == nullptr) continue;
			fits[nFits++] = k;
			if (!used[k]) fresh[nFresh++] = k;
		}
		Int pick = 0;
		if (i == 0 && forced != nullptr && atoi(forced) >= 0 && atoi(forced) < 5 && kStyles[s][atoi(forced)].items[b.size] != nullptr) pick = atoi(forced);
		else if (nFresh > 0) pick = fresh[rnd((UnsignedInt)nFresh)];
		else if (nFits > 0) pick = fits[rnd((UnsignedInt)nFits)];
		b.style = pick;
		used[pick] = TRUE;
	}
}

/** An open field for a compound of `radius` near `want`, behind the side's line: nothing on it (frontClutter: no tree,
building, road or water), little slope, clear of the other bases; the nearest such one, out to 2.5 km and more. None:
the least cluttered. */
Bool GXFrontLine::findBaseSite(Int s, const Coord3D &want, Real radius, Coord3D *out)
{
	const Coord3D &dir = m_sides[s].dir;
	Real bestScore = 1.0e30f;
	Coord3D best = want;
	for (Real r = 0.0f; r <= 10000.0f; r += 160.0f) {
		const Int tries = r < 1.0f ? 1 : 8 + (Int)(r / 160.0f) * 2 > 40 ? 40 : 8 + (Int)(r / 160.0f) * 2;
		for (Int k = 0; k < tries; ++k) {
			Coord3D c = want;
			const Real a = (Real)k * 2.0f * kPi / (Real)tries;
			c.x += cosf(a) * r;
			c.y += sinf(a) * r;
			c.z = 0.0f;
			if (!inside(c, radius + 120.0f)) continue;
			// on its own side, behind where its line starts
			const Real behind = (c.x - m_target.x) * dir.x + (c.y - m_target.y) * dir.y;
			if (behind < m_lineDist + 600.0f + radius) continue;
			// apart from every base already put down (both sides)
			Bool apart = TRUE;
			for (Int o = 0; o < SIDES && apart; ++o) {
				for (size_t i = 0; i < m_sides[o].bases.size() && apart; ++i) {
					const Base &b = m_sides[o].bases[i];
					const Real need = radius + fortReach(b) - 200.0f;
					if (dist2(c, b.at) < need * need) apart = FALSE;
				}
			}
			if (!apart) continue;
			const Int clutter = m_front->frontClutter(c, radius + 30.0f);
			// the slope: 7 x 7 heights over it
			Real zMin = 1.0e9f, zMax = -1.0e9f;
			for (Int j = 0; j < 7; ++j) {
				for (Int i = 0; i < 7; ++i) {
					const Real z = TheTerrainLogic->getGroundHeight(c.x + radius * 0.75f * (i / 3.0f - 1.0f), c.y + radius * 0.75f * (j / 3.0f - 1.0f));
					zMin = z < zMin ? z : zMin;
					zMax = z > zMax ? z : zMax;
				}
			}
			const Real slope = (zMax - zMin) / (1.5f * radius);
			const Bool level = slope <= 0.10f;
			if (clutter == 0 && level) { *out = c; return TRUE; }
			const Real score = (Real)clutter * 200.0f + (level ? 0.0f : (slope - 0.10f) * 20000.0f) + r * 0.05f;
			if (score < bestScore) { bestScore = score; best = c; }
		}
	}
	*out = best;
	return FALSE;
}

/** The compound laid out in its own frame by its variant (ZeroHourEarth 28/11/2026, the owner: compact; five kinds a
side, not one mould):
  ROWS - from the front the defences, the production, the huts' row, power and supply, the rest; each row centred,
         kLotGap between two lots, kRowGap between two rows; the rows `aspect` times a square's width (an airbase's
         flight line long and shallow).
  RING - the core packed in rows in the middle, the defences on a circle round it (a firebase).
  SCATTER - the rows spread wide, each lot off its place and askew (a camp, a village, a scrapyard).
The fence kFenceMargin outside the outermost. THE USA's POWER (the owner, 28/11/2026: "No Power" at the start): plants
added to its back rows until the base makes 30 % more than it and its rings' Patriots use (and half a plant more - the
dozer's buildings); powerCheck tops the side up once all of it stands. */
void GXFrontLine::layoutBase(Int s, Base &b)
{
	const StyleDef &st = kStyles[s][b.style];
	const BaseItem *items = st.items[b.size];
	Int count = st.counts[b.size];
	if (items == nullptr) {
		items = kStyles[s][0].items[b.size];
		count = kStyles[s][0].counts[b.size];
	}
	std::vector<BaseItem> list(items, items + count);
	const Bool scatter = st.layout == LAYOUT_SCATTER, ring = st.layout == LAYOUT_RING;
	const Real lotGap = scatter ? kLotGap * 2.6f : kLotGap, rowGap = scatter ? kRowGap * 2.0f : kRowGap;
	static const Int kRowOrder[5] = { 1, 0, 4, 2, 3 };		// defences, production, the huts' row, power and supply, the rest

	// the lots packed in rows (the ring: all but the defences; they go round them after)
	auto pack = [&]() {
		std::vector<Lot> rows[5];
		Real hutsRow = 0.0f, area = 0.0f, widest = 0.0f;
		for (size_t i = 0; i < list.size(); ++i) {
			const BaseItem &it = list[i];
			const ThingTemplate *t = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(it.tmpl), FALSE) : nullptr;
			if (t == nullptr) continue;
			const GeometryInfo &g = t->getTemplateGeometryInfo();
			// the building faces the front: its own x along forward
			Real hf = g.getMajorRadius(), hr = g.getGeomType() == GEOMETRY_BOX ? g.getMinorRadius() : g.getMajorRadius();
			hf = hf < 8.0f ? 8.0f : hf;
			hr = hr < 8.0f ? 8.0f : hr;
			for (Int k = 0; k < it.count; ++k) {
				Lot lot;
				lot.tmpl = it.tmpl;
				lot.neutral = it.neutral;
				lot.producer = it.producer;
				lot.hf = hf;
				lot.hr = hr;
				lot.core = !it.neutral && it.where != 1;
				Int row = 0;
				for (Int q = 0; q < 5; ++q) if (kRowOrder[q] == it.where) row = q;
				if (ring && it.where == 1) continue;		// (the ring's guns: round the core, below)
				if (it.where == 4) hutsRow += 2.0f * hr + lotGap;
				rows[row].push_back(lot);
				area += (2.0f * hr + lotGap) * (2.0f * hf + rowGap);
				widest = 2.0f * hr + lotGap > widest ? 2.0f * hr + lotGap : widest;
			}
		}
		Real width = sqrtf(area) * 1.1f * st.aspect;
		width = width < hutsRow ? hutsRow : width;
		width = width < widest ? widest : width;
		b.lots.clear();
		b.lanes.clear();
		Real cursor = 0.0f;		// forward: from 0 down (the front row first)
		Real maxRow = 0.0f;
		for (Int q = 0; q < 5; ++q) {
			std::vector<Lot> &lots = rows[q];
			// the big ones first in a row, the small ones filling its ends
			std::stable_sort(lots.begin(), lots.end(), [](const Lot &a, const Lot &c) { return a.hr * a.hf > c.hr * c.hf; });
			size_t i = 0;
			while (i < lots.size()) {
				size_t j = i;
				Real w = 0.0f, depth = 0.0f;
				while (j < lots.size() && (j == i || w + 2.0f * lots[j].hr + lotGap <= width)) {
					w += 2.0f * lots[j].hr + lotGap;
					depth = 2.0f * lots[j].hf > depth ? 2.0f * lots[j].hf : depth;
					++j;
				}
				w -= lotGap;
				Real x = -w * 0.5f;
				for (size_t k = i; k < j; ++k) {
					Lot lot = lots[k];
					lot.lr = x + lot.hr;
					lot.lf = cursor - depth * 0.5f;
					x += 2.0f * lot.hr + lotGap;
					b.lots.push_back(lot);
				}
				maxRow = w > maxRow ? w : maxRow;
				cursor -= depth + rowGap;
				b.lanes.push_back(cursor + rowGap * 0.5f);
				i = j;
			}
		}
		const Real depthAll = b.lots.empty() ? 0.0f : -cursor - rowGap;
		for (size_t k = 0; k < b.lots.size(); ++k) b.lots[k].lf += depthAll * 0.5f;		// centred
		if (!b.lanes.empty()) b.lanes.pop_back();		// (after the last row: no lane)
		for (size_t k = 0; k < b.lanes.size(); ++k) b.lanes[k] += depthAll * 0.5f;
		b.halfF = depthAll * 0.5f + kFenceMargin;
		b.halfR = maxRow * 0.5f + kFenceMargin;
		if (ring) {
			// the defences on a circle round the core, evenly, none in the gates' way
			std::vector<Lot> guns;
			Real gunHalf = 0.0f;
			for (size_t i = 0; i < list.size(); ++i) {
				const BaseItem &it = list[i];
				if (it.where != 1) continue;
				const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(it.tmpl), FALSE);
				if (t == nullptr) continue;
				const Real r = t->getTemplateGeometryInfo().getBoundingCircleRadius();
				for (Int k = 0; k < it.count; ++k) {
					Lot lot;
					lot.tmpl = it.tmpl;
					lot.neutral = it.neutral;
					lot.producer = it.producer;
					lot.hf = lot.hr = r > 8.0f ? r : 8.0f;
					guns.push_back(lot);
					gunHalf = lot.hf > gunHalf ? lot.hf : gunHalf;
				}
			}
			const Real coreF = b.halfF - kFenceMargin, coreR = b.halfR - kFenceMargin;
			const Real R = sqrtf(coreF * coreF + coreR * coreR) + 40.0f + gunHalf;
			const Int n = (Int)guns.size();
			for (Int i = 0; i < n; ++i) {
				const Real th = kPi / (Real)n + 2.0f * kPi * (Real)i / (Real)n + (n % 2 ? kPi / (2.0f * n) : 0.0f);
				Lot lot = guns[(size_t)i];
				lot.lf = R * cosf(th);
				lot.lr = R * sinf(th);
				b.lots.push_back(lot);
			}
			b.halfF = b.halfR = R + gunHalf + kFenceMargin;
			b.lanes.clear();
		}
	};

	if (s == USA) {
		const char *plant = "AmericaPowerPlant";
		const ThingTemplate *pt = TheThingFactory->findTemplate(AsciiString(plant), FALSE);
		const ThingTemplate *patriot = TheThingFactory->findTemplate(AsciiString("AmericaPatriotBattery"), FALSE);
		const Int plantE = pt != nullptr ? pt->getEnergyProduction() : 0;
		const Int patriotE = patriot != nullptr && patriot->getEnergyProduction() < 0 ? -patriot->getEnergyProduction() : 0;
		Int added = 0;
		for (Int pass = 0; plantE > 0 && pass < 16; ++pass) {
			Int made = 0, used = 0;
			for (size_t i = 0; i < list.size(); ++i) {
				const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(list[i].tmpl), FALSE);
				if (t == nullptr || list[i].neutral) continue;
				const Int e = t->getEnergyProduction() * list[i].count;
				if (e > 0) made += e; else used -= e;
			}
			// the rings' Patriots (fortify: a weapon behind every other arc, every other weapon a Patriot - an arc and its gap
			// ~80 m), from the compound's size
			pack();
			Real arcs = 0.0f;
			for (Int k = 0; k < st.rings + st.frontRings; ++k) {
				const Real A = b.halfF + 150.0f + 80.0f * k, B = b.halfR + 150.0f + 80.0f * k;
				const Real perimeter = 2.0f * kPi * sqrtf((A * A + B * B) * 0.5f) * (k >= st.rings ? 0.35f : 1.0f);
				arcs += perimeter / 320.0f;
			}
			used += (Int)(arcs * 0.25f + 0.5f) * patriotE;
			if ((Real)made >= (Real)used * 1.3f + (Real)plantE * 0.5f) break;
			Bool found = FALSE;
			for (size_t i = 0; i < list.size() && !found; ++i) {
				if (strcmp(list[i].tmpl, plant) == 0) { ++list[i].count; found = TRUE; }
			}
			if (!found) { BaseItem extra = { plant, 1, 2, -1, FALSE }; list.push_back(extra); }
			++added;
		}
		if (added > 0) log("frontline: USA %s base (%s): %d more power plant(s) for its use", b.size == LARGE ? "HQ" : b.size == MEDIUM ? "medium" : "small",
			st.name, added);
	}
	pack();
	if (scatter) {
		// a camp's lots each off its place and askew (not a drawn grid)
		for (size_t k = 0; k < b.lots.size(); ++k) {
			Lot &lot = b.lots[k];
			lot.lf += (rndf() - 0.5f) * rowGap * 0.7f;
			lot.lr += (rndf() - 0.5f) * lotGap * 0.8f;
			lot.turn = (rndf() - 0.5f) * 0.9f;
		}
		b.halfF += rowGap * 0.35f;
		b.halfR += lotGap * 0.4f;
	}
}

/** The compound's fence (USA) or wall (GLA) round the lots, a gate front and back, a tower on each corner. */
void GXFrontLine::buildPerimeter(Int side, Base &b)
{
	Player *neutral = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	if (neutral == nullptr) return;
	const Coord3D f = m_sides[side].dir;
	const Coord3D r = right(side);
	const StyleDef &st = kStyles[side][b.style];
	const char *piece = st.fence;
	if (piece != nullptr && side == GLA && b.style == 0) piece = b.size == LARGE ? "ConcreteWall01" : b.size == MEDIUM ? "BrickWall02" : "WoodWall01";
	const char *tower = st.tower;
	const ThingTemplate *t = piece != nullptr ? TheThingFactory->findTemplate(AsciiString(piece), FALSE) : nullptr;
	Real length = 40.0f;
	if (t != nullptr) {
		const Real major = t->getTemplateGeometryInfo().getMajorRadius();
		if (major > 5.0f) length = major * 2.0f * 0.98f;
	}
	const Real ef = b.halfF - 8.0f, er = b.halfR - 8.0f;
	const Real gate = 70.0f;		// a gate's half width (17 m)
	Int alt = 0;
	auto put = [&](const Coord3D &p, Real angle) {
		const char *what = st.fence2 != nullptr && (alt++ % 2) == 1 ? st.fence2 : piece;
		if (st.layout == LAYOUT_SCATTER && !clearSpot(p, 6.0f)) return;
		spawn(what, neutral, p, angle + (st.layout == LAYOUT_SCATTER ? (rndf() - 0.5f) * 0.3f : 0.0f));
	};
	if (piece == nullptr) {
		// (a hidden camp: no fence at all)
	} else if (st.layout == LAYOUT_RING) {
		// THE FIREBASE: a round wall, open at the front and the back
		const Real R = b.halfF - 10.0f;
		const Int pieces = (Int)(2.0f * kPi * R / length);
		for (Int k = 0; k < pieces; ++k) {
			const Real th = 2.0f * kPi * ((Real)k + 0.5f) / (Real)pieces;
			const Real lf = R * cosf(th), lr = R * sinf(th);
			if (fabsf(lr) < gate && fabsf(lf) > R * 0.7f) continue;
			Coord3D p;
			p.x = b.at.x - f.x * lf + r.x * lr;
			p.y = b.at.y - f.y * lf + r.y * lr;
			p.z = 0.0f;
			// along the circle: its tangent (local (-sin, cos)) in the world
			const Real tx = f.x * sinf(th) + r.x * cosf(th), ty = f.y * sinf(th) + r.y * cosf(th);
			put(p, atan2f(ty, tx));
		}
	}
	// the four edges: front (towards the enemy, -f), back (+f), left, right; each from corner to corner (a scattered
	// camp: short pieces of wall with gaps, not a closed fence)
	for (Int edge = 0; edge < 4 && piece != nullptr && st.layout != LAYOUT_RING; ++edge) {
		Real ux, uy, ox, oy, e;		// along it, its middle's offset, its half length
		if (edge < 2) {
			const Real sgn = edge == 0 ? -1.0f : 1.0f;
			ox = f.x * ef * sgn; oy = f.y * ef * sgn;
			ux = r.x; uy = r.y;
			e = er;
		} else {
			const Real sgn = edge == 2 ? -1.0f : 1.0f;
			ox = r.x * er * sgn; oy = r.y * er * sgn;
			ux = f.x; uy = f.y;
			e = ef;
		}
		const Real angle = atan2f(uy, ux);
		const Int pieces = (Int)floorf(2.0f * e / length);
		const Real start = -0.5f * pieces * length + 0.5f * length;
		for (Int k = 0; k < pieces; ++k) {
			const Real s = start + k * length;
			if (edge < 2 && fabsf(s) < gate) continue;		// the gates, front and back
			if (st.layout == LAYOUT_SCATTER && ((k / 3) % 2) == 1) continue;		// (three pieces, a gap)
			Coord3D p;
			p.x = b.at.x + ox + ux * s;
			p.y = b.at.y + oy + uy * s;
			p.z = 0.0f;
			put(p, angle);
		}
	}
	// the corners' towers, garrisoned (a scattered camp: two of them, a round firebase none)
	for (Int c = 0; c < 4 && tower != nullptr && st.layout != LAYOUT_RING; ++c) {
		if (st.layout == LAYOUT_SCATTER && (c == 1 || c == 2)) continue;
		const Real sf = (c & 1) ? 1.0f : -1.0f, sr = (c & 2) ? 1.0f : -1.0f;
		Coord3D p;
		p.x = b.at.x + f.x * (ef - 16.0f) * sf + r.x * (er - 16.0f) * sr;
		p.y = b.at.y + f.y * (ef - 16.0f) * sf + r.y * (er - 16.0f) * sr;
		p.z = 0.0f;
		Object *o = spawn(tower, neutral, p, facing(side));
		if (o != nullptr) garrison(side, o);
	}
}

/** A tower or bunker filled with the side's infantry (as many as it holds; a base's at most kGarrisonMax in all - the
caller's count). They are no one's slot: they hold it until it falls. */
void GXFrontLine::garrison(Int s, Object *building, Int most)
{
	ContainModuleInterface *c = building != nullptr ? building->getContain() : nullptr;
	if (c == nullptr || !c->isGarrisonable()) return;
	Int room = c->getContainMax() - (Int)c->getContainCount();
	room = room > most ? most : room;
	for (Int i = 0; i < room; ++i) {
		Coord3D at;
		if (!findSpot(*building->getPosition(), 30.0f, 120.0f, 6.0f, &at)) continue;
		Object *o = spawn(pickUnit(s, ROLE_INFANTRY), m_sides[s].player, at, facing(s));
		if (o != nullptr && o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiEnter(building, CMD_FROM_AI);
	}
}

/** A fighting position: sandbags in a U round `at` open to the back (the front wall towards `face`), and the weapon in
it - a defence building of the side, or a unit guarding the spot (the owner: quad cannons all round). */
void GXFrontLine::emplacement(Int s, const Coord3D &at, Real face, const char *weapon)
{
	Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	if (civ == nullptr || !clearSpot(at, 18.0f)) return;
	const Real fx = cosf(face), fy = sinf(face), rx = fy, ry = -fx;
	const Real across = face + 1.5707963f;
	auto put = [&](const char *tmpl, Real lf, Real lr, Real angle) {
		Coord3D p;
		p.x = at.x + fx * lf + rx * lr;
		p.y = at.y + fy * lf + ry * lr;
		p.z = 0.0f;
		spawn(tmpl, civ, p, angle);
	};
	// the front: two walls side by side; the flanks: one each, half back; the corners' end pieces
	put("SandBagWall01", 30.0f, -18.0f, across);
	put("SandBagWall01", 30.0f, 18.0f, across);
	put("SandBagWall01", 8.0f, -36.0f, face);
	put("SandBagWall01", 8.0f, 36.0f, face);
	put("SandbagPile01", -14.0f, 30.0f, face);
	const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(weapon), FALSE);
	if (t == nullptr) return;
	Object *o = spawn(weapon, m_sides[s].player, at, face);
	if (o != nullptr && !o->isKindOf(KINDOF_STRUCTURE) && o->getAIUpdateInterface() != nullptr)
		o->getAIUpdateInterface()->aiGuardPosition(&at, GUARDMODE_NORMAL, CMD_FROM_AI);
}

/** THE FORTIFICATIONS outside the fence (ZeroHourEarth 28/11/2026, the owner: "a base that makes you say: how do I take
that?"), the campaign's style: on the front, two tiers of sandbag walls with tank traps between them (gaps for the gate's
road), then a row of emplacements - quad cannons / Avengers, tanks dug in, a Stinger / Patriot here and there; on the
flanks and the back, emplacements further apart; a garrisoned bunker on each front corner; the gate flanked by two
emplacements and a chicane of barricades. Their men and guns hold their places (not the commander's). */
void GXFrontLine::fortify(Int s, Base &b)
{
	Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	if (civ == nullptr) return;
	const Coord3D f = m_sides[s].dir;		// forward is -f
	const Coord3D r = right(s);
	const Real face = facing(s);
	auto at = [&](Real lf, Real lr) {
		Coord3D p;
		p.x = b.at.x - f.x * lf + r.x * lr;
		p.y = b.at.y - f.y * lf + r.y * lr;
		p.z = 0.0f;
		return p;
	};
	const Real across = atan2f(r.y, r.x);
	// the weapons, by side: the AA gun / tank in the emplacements, the defence building every third
	const char *aa = s == USA ? "AmericaTankAvenger" : "GLAVehicleQuadCannon";
	const char *tank = s == USA ? "AmericaTankCrusader" : "GLATankScorpion";
	const char *gun = s == USA ? "AmericaPatriotBattery" : "GLAStingerSite";
	// the tank traps (the steel hedgehogs, the burning barricade's hubs): the GLA's only (the owner: the USA needs none)
	const char *hub = s == GLA ? "GLAWallHub" : nullptr;
	Player *trapOwner = s == GLA ? m_sides[s].player : civ;
	Int places = 0;
	// 1. the front's tiers: sandbags at +150 and +185 (staggered: a step), tank traps at +240, the gate's road left open
	const Real gate = 90.0f;
	const Real width = b.halfR + 140.0f;
	{
		// THE RINGS (the owner, 28/11/2026: long, gently curved sandbag barricades - not robotic rows - and the defence all
		// round the base, not only towards the front): rings round the compound (a rounded rectangle), each laid with arcs
		// of sandbag walls bowed outwards, of their own lengths, a steel hedgehog at both ends and sandbag piles behind;
		// the arcs of a ring cover the gaps of the one inside it, the gates' roads stay open; behind every other arc a
		// weapon facing out - the GLA's quad cannons, tunnels and Stinger sites in turn, the USA's Avengers and Patriots.
		// The GLA has three rings and two more arcs' rows on the front (five there); the USA two rings.
		const char *piece = "SandBagWall01";
		const ThingTemplate *tw = TheThingFactory->findTemplate(AsciiString(piece), FALSE);
		Real len = 36.0f;
		if (tw != nullptr && tw->getTemplateGeometryInfo().getMajorRadius() > 5.0f) len = tw->getTemplateGeometryInfo().getMajorRadius() * 2.0f * 0.92f;
		static const char *const kBehindGLA[3] = { "GLAVehicleQuadCannon", "GLATunnelNetwork", "GLAStingerSite" };
		static const char *const kBehindUSA[2] = { "AmericaTankAvenger", "AmericaPatriotBattery" };
		static const char *const kPiles[3] = { "SandbagPile01", "SandbagPile02", "SandbagPile03" };
		// (28/11/2026: by the base's variant - its rings, the front's extra ones, its shape)
		const StyleDef &st = kStyles[s][b.style];
		const Int rings = st.rings + st.frontRings;
		const Real P = st.shape > 1.5f ? st.shape : 2.0f;
		Int turn = 0;
		for (Int ring = 0; ring < rings; ++ring) {
			const Bool frontOnly = ring >= st.rings;		// the extra ones: the front only
			const Real off = 150.0f + ring * 80.0f;
			const Real A = b.halfF + off, B = b.halfR + off;
			// the ring as a polyline (a superellipse, exponent 4: a rectangle with round corners), local (lf, lr)
			const Int N = 360;
			std::vector<Real> pf(N + 1), pr(N + 1), cum(N + 1);
			for (Int i = 0; i <= N; ++i) {
				const Real th = (Real)i / (Real)N * 2.0f * kPi;
				const Real c = cosf(th), sn = sinf(th);
				pf[i] = A * (c < 0.0f ? -1.0f : 1.0f) * powf(fabsf(c), 2.0f / P);
				pr[i] = B * (sn < 0.0f ? -1.0f : 1.0f) * powf(fabsf(sn), 2.0f / P);
				cum[i] = i == 0 ? 0.0f : cum[i - 1] + sqrtf((pf[i] - pf[i - 1]) * (pf[i] - pf[i - 1]) + (pr[i] - pr[i - 1]) * (pr[i] - pr[i - 1]));
			}
			const Real total = cum[N];
			// a point at arc length sl, and its outward normal (local)
			auto sample = [&](Real sl, Real *lf, Real *lr, Real *nf, Real *nr) {
				while (sl < 0.0f) sl += total;
				while (sl >= total) sl -= total;
				Int i = 1;
				while (i < N && cum[i] < sl) ++i;
				const Real t = cum[i] > cum[i - 1] ? (sl - cum[i - 1]) / (cum[i] - cum[i - 1]) : 0.0f;
				*lf = pf[i - 1] + (pf[i] - pf[i - 1]) * t;
				*lr = pr[i - 1] + (pr[i] - pr[i - 1]) * t;
				// the gradient of |f/A|^P + |r/B|^P
				Real gf = (*lf < 0.0f ? -1.0f : 1.0f) * powf(fabsf(*lf / A), P - 1.0f) / A;
				Real gr = (*lr < 0.0f ? -1.0f : 1.0f) * powf(fabsf(*lr / B), P - 1.0f) / B;
				const Real gl = sqrtf(gf * gf + gr * gr);
				if (gl > 1.0e-9f) { gf /= gl; gr /= gl; } else { gf = 1.0f; gr = 0.0f; }
				*nf = gf; *nr = gr;
			};
			auto worldAngle = [&](Real df, Real dr) {	// a local direction's angle in the world
				const Real wx = -f.x * df + r.x * dr, wy = -f.y * df + r.y * dr;
				return atan2f(wy, wx);
			};
			Real sl = rndf() * 120.0f + (ring % 2) * 110.0f;
			const Real end = sl + total - 60.0f;
			while (sl < end) {
				const Int pieces = 6 + (Int)rnd(3);		// 6..8: 55..75 m
				const Real arc = pieces * len;
				Real mf, mr, nf, nr;
				sample(sl + arc * 0.5f, &mf, &mr, &nf, &nr);
				const Bool atFrontGate = mf > 0.0f && fabsf(mr) < gate + arc * 0.45f && nf > 0.7f;
				const Bool atBackGate = mf < 0.0f && fabsf(mr) < gate + arc * 0.3f && nf < -0.7f;
				if (atFrontGate || atBackGate || (frontOnly && nf < 0.55f)) { sl += arc * 0.5f; continue; }
				const Real bow = 12.0f + rndf() * 16.0f;
				Coord3D prev;
				Bool havePrev = FALSE;
				for (Int k = 0; k <= pieces; ++k) {
					const Real t = -1.0f + 2.0f * (Real)k / (Real)pieces;
					Real lf, lr, qf, qr;
					sample(sl + arc * 0.5f * (t + 1.0f), &lf, &lr, &qf, &qr);
					const Real out = bow * (1.0f - t * t);
					const Coord3D p = at(lf + qf * out, lr + qr * out);
					if (havePrev) {
						Coord3D m;
						m.x = (prev.x + p.x) * 0.5f; m.y = (prev.y + p.y) * 0.5f; m.z = 0.0f;
						if (clearSpot(m, 6.0f)) spawn(piece, civ, m, atan2f(p.y - prev.y, p.x - prev.x));
					}
					prev = p;
					havePrev = TRUE;
					// the ends: a hedgehog each
					if ((k == 0 || k == pieces) && hub != nullptr) spawn(hub, trapOwner, at(lf + qf * 10.0f, lr + qr * 10.0f), (Real)rnd(628) / 100.0f);
				}
				// sandbag piles behind it
				for (Int k = 0; k < 2; ++k) {
					Real lf, lr, qf, qr;
					sample(sl + arc * (0.2f + 0.6f * rndf()), &lf, &lr, &qf, &qr);
					spawn(kPiles[rnd(3)], civ, at(lf - qf * 18.0f, lr - qr * 18.0f), (Real)rnd(628) / 100.0f);
				}
				// behind every other arc (the GLA's front rows: every one), a weapon facing out
				if ((turn % 2) == 0 || frontOnly) {
					const Coord3D w = at(mf - nf * 42.0f, mr - nr * 42.0f);
					const Real outA = worldAngle(nf, nr);
					const char *what = s == GLA ? kBehindGLA[(turn / 2) % 3] : kBehindUSA[(turn / 2) % 2];
					const ThingTemplate *wt = TheThingFactory->findTemplate(AsciiString(what), FALSE);
					if (wt != nullptr && wt->isKindOf(KINDOF_STRUCTURE)) { if (clearSpot(w, 24.0f)) spawn(what, m_sides[s].player, w, outA); }
					else emplacement(s, w, outA, what);
					++places;
				}
				++turn;
				sl += arc + 55.0f + rndf() * 70.0f;
			}
		}
		// the roads out of the gates: winding out through the rings' gaps (packed dirt)
		for (Int g = -1; g <= 1; g += 2) {
			std::vector<Real> xy;
			const Real from = b.halfF + 20.0f, to = b.halfF + 150.0f + rings * 80.0f + 140.0f;
			for (Int k = 0; k <= 10; ++k) {
				const Real t = (Real)k / 10.0f;
				const Coord3D p = at((Real)g * (from + (to - from) * t), sinf(t * kPi * 1.5f) * 40.0f);
				xy.push_back(p.x);
				xy.push_back(p.y);
			}
			m_front->frontTrack(xy, 40.0f, "DirtMediumType1");
		}
	}
	for (Int tier = 0; tier < 0; ++tier) {
		const Real lf = b.halfF + 150.0f + tier * 35.0f;
		const Real shift = tier * 20.0f;
		for (Real lr = -width + shift; lr <= width; lr += 40.0f) {
			if (fabsf(lr) < gate + tier * 30.0f) continue;
			const Coord3D p = at(lf, lr);
			if (clearSpot(p, 8.0f)) spawn("SandBagWall01", civ, p, across);
		}
	}
	for (Real lr = -width; lr <= width && FALSE; lr += 55.0f) {
		if (fabsf(lr) < gate + 40.0f) continue;
		const Coord3D p = at(b.halfF + 245.0f + ((Int)(lr / 55.0f) % 2) * 18.0f, lr);
		if (hub != nullptr && clearSpot(p, 8.0f)) spawn(hub, trapOwner, p, (Real)rnd(628) / 100.0f);
	}
	// the gates: two emplacements flanking each, facing out (tanks dug in at the front)
	(void)gun; (void)across;
	emplacement(s, at(b.halfF + 70.0f, -gate - 30.0f), face, aa);
	emplacement(s, at(b.halfF + 70.0f, gate + 30.0f), face, tank);
	{
		const Real backFace = atan2f(f.y, f.x);
		emplacement(s, at(-b.halfF - 70.0f, -gate - 30.0f), backFace, aa);
		emplacement(s, at(-b.halfF - 70.0f, gate + 30.0f), backFace, tank);
	}
	places += 4;
	// 5. the front corners: a garrisoned bunker each
	for (Int c = -1; c <= 1; c += 2) {
		const Coord3D p = at(b.halfF + 120.0f, c * (b.halfR + 110.0f));
		if (!clearSpot(p, 20.0f)) continue;
		Object *o = spawn("CivilianBunker01", civ, p, face);
		if (o != nullptr) garrison(s, o);
	}
	log("frontline: %s base fortified: %d emplacements", s == USA ? "USA" : "GLA", places);
}

/** THE GLA HQ's LAYERS (ZeroHourEarth 29/11/2026, the owner: "a layered defence round the GLA HQ of houses and towers,
streets, more of the GLA's buildings - a palace - defending it"). From outside in: strongpoints out front past the
sandbag rings (a house, a tower, sandbags, demo traps on the way to them); the rings (fortify, before this); a town of
clay houses round the wall - clusters of two or three with a tower each, alleys between them, a palace on each front
corner, Stinger sites and tunnels among the houses; a dirt street round the wall, the alleys off it; demo traps in the
gates. Every house, tower and palace manned (at most kMenMax in all). Returns the men sent in. */
Int GXFrontLine::stronghold(Base &b)
{
	const Int s = GLA;
	Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	Player *own = m_sides[s].player;
	if (civ == nullptr || own == nullptr) return 0;
	const Coord3D f = m_sides[s].dir;		// forward is -f
	const Coord3D r = right(s);
	const StyleDef &st = kStyles[s][b.style];
	auto at = [&](Real lf, Real lr) {
		Coord3D p;
		p.x = b.at.x - f.x * lf + r.x * lr;
		p.y = b.at.y - f.y * lf + r.y * lr;
		p.z = 0.0f;
		return p;
	};
	auto worldAngle = [&](Real df, Real dr) { return atan2f(-f.y * df + r.y * dr, -f.x * df + r.x * dr); };
	static const char *const kHouses[] = { "MogadishuHouse01", "MogadishuHouse02", "MogadishuHouse03", "MogadishuHouse04",
		"MogadishuHouse05", "MogadishuHouse06", "MogadishuHouse07", "MogadishuHouse08", "MogadishuHouse09", "MogadishuHouse10",
		"MogadishuHouse11", "MogadishuHouse12", "MogadishuHouse15", "MogadishuHouse16", "MogadishuHouse17" };
	static const char *const kTowers[] = { "MogadishuTower04", "MogadishuTower05", "WoodTower" };
	const Int kMenMax = 120;
	Int men = 0, houses = 0, towers = 0, posts = 0, points = 0;
	auto man = [&](Object *o, Int most) {
		ContainModuleInterface *c = o != nullptr ? o->getContain() : nullptr;
		if (c == nullptr || !c->isGarrisonable() || men >= kMenMax) return;
		Int room = c->getContainMax() - (Int)c->getContainCount();
		room = room > most ? most : room;
		room = room > kMenMax - men ? kMenMax - men : room;
		if (room <= 0) return;
		garrison(s, o, room);
		men += room;
	};
	auto house = [&](const Coord3D &p, Real angle) {
		if (!clearSpot(p, 24.0f)) return;
		Object *o = spawn(kHouses[rnd(sizeof(kHouses) / sizeof(kHouses[0]))], civ, p, angle);
		if (o == nullptr) return;
		++houses;
		man(o, 6);
	};
	auto tower = [&](const Coord3D &p) {
		if (!clearSpot(p, 12.0f)) return;
		Object *o = spawn(kTowers[rnd(3)], civ, p, facing(s));
		if (o == nullptr) return;
		++towers;
		man(o, 5);
	};
	auto post = [&](const char *what, const Coord3D &p, Real angle, Real half) {
		if (!clearSpot(p, half)) return;
		Object *o = spawn(what, own, p, angle);
		if (o == nullptr) return;
		++posts;
		man(o, 5);
	};
	const Real gate = 90.0f;
	// 1. THE PALACES: one on each front corner of the town, manned
	for (Int c = -1; c <= 1; c += 2) post("GLAPalace", at(b.halfF + 70.0f, c * (b.halfR + 70.0f)), facing(s), 40.0f);
	// 2. THE TOWN round the wall: a rounded rectangle 85 out, walked along; the gates' roads kept open
	std::vector<Real> alleys;		// the gaps' middles (arc length) for the alleys
	{
		const Real A = b.halfF + 85.0f, B = b.halfR + 85.0f, P = 4.0f;
		const Int N = 240;
		std::vector<Real> pf(N + 1), pr(N + 1), cum(N + 1);
		for (Int i = 0; i <= N; ++i) {
			const Real th = (Real)i / (Real)N * 2.0f * kPi;
			const Real c = cosf(th), sn = sinf(th);
			pf[i] = A * (c < 0.0f ? -1.0f : 1.0f) * powf(fabsf(c), 2.0f / P);
			pr[i] = B * (sn < 0.0f ? -1.0f : 1.0f) * powf(fabsf(sn), 2.0f / P);
			cum[i] = i == 0 ? 0.0f : cum[i - 1] + sqrtf((pf[i] - pf[i - 1]) * (pf[i] - pf[i - 1]) + (pr[i] - pr[i - 1]) * (pr[i] - pr[i - 1]));
		}
		const Real total = cum[N];
		auto sample = [&](Real sl, Real *lf, Real *lr, Real *nf, Real *nr) {
			while (sl < 0.0f) sl += total;
			while (sl >= total) sl -= total;
			Int i = 1;
			while (i < N && cum[i] < sl) ++i;
			const Real t = cum[i] > cum[i - 1] ? (sl - cum[i - 1]) / (cum[i] - cum[i - 1]) : 0.0f;
			*lf = pf[i - 1] + (pf[i] - pf[i - 1]) * t;
			*lr = pr[i - 1] + (pr[i] - pr[i - 1]) * t;
			Real gf = (*lf < 0.0f ? -1.0f : 1.0f) * powf(fabsf(*lf / A), P - 1.0f) / A;
			Real gr = (*lr < 0.0f ? -1.0f : 1.0f) * powf(fabsf(*lr / B), P - 1.0f) / B;
			const Real gl = sqrtf(gf * gf + gr * gr);
			if (gl > 1.0e-9f) { gf /= gl; gr /= gl; } else { gf = 1.0f; gr = 0.0f; }
			*nf = gf; *nr = gr;
		};
		Real sl = rndf() * 60.0f;
		const Real end = sl + total - 40.0f;
		Int cluster = 0;
		while (sl < end) {
			Real lf, lr, nf, nr;
			sample(sl, &lf, &lr, &nf, &nr);
			if (fabsf(lr) < gate + 90.0f && fabsf(nf) > 0.7f) { sl += 50.0f; continue; }		// a gate's road
			if ((cluster % 4) == 3) {
				// among the houses: a Stinger site or a tunnel, in turn
				post((cluster / 4) % 2 == 0 ? "GLAStingerSite" : "GLATunnelNetwork", at(lf, lr), worldAngle(nf, nr), 22.0f);
				sl += 80.0f;
			} else {
				const Int n = 2 + (Int)rnd(2);
				for (Int k = 0; k < n; ++k) {
					Real hf, hr, qf, qr;
					sample(sl + k * 55.0f, &hf, &hr, &qf, &qr);
					const Real out = (rndf() - 0.5f) * 30.0f;
					const Real along = worldAngle(-qr, qf);
					house(at(hf + qf * out, hr + qr * out), along + (Real)rnd(4) * 1.5707963f + (rndf() - 0.5f) * 0.2f);
				}
				// its tower on the outside, watching out
				Real tf, tr, qf, qr;
				sample(sl + (n - 1) * 27.5f, &tf, &tr, &qf, &qr);
				tower(at(tf + qf * 48.0f, tr + qr * 48.0f));
				sl += (n - 1) * 55.0f + 45.0f;
			}
			// the alley after it
			const Real gap = 50.0f + rndf() * 40.0f;
			alleys.push_back(sl + gap * 0.5f);
			sl += gap;
			++cluster;
		}
		// 3. THE STREETS: a dirt street round the wall (30 out), the alleys off it out through the town
		std::vector<Real> ring;
		for (Int k = 0; k <= 48; ++k) {
			const Real th = (Real)k / 48.0f * 2.0f * kPi;
			const Real c = cosf(th), sn = sinf(th);
			const Coord3D p = at((b.halfF + 30.0f) * (c < 0.0f ? -1.0f : 1.0f) * powf(fabsf(c), 0.5f),
				(b.halfR + 30.0f) * (sn < 0.0f ? -1.0f : 1.0f) * powf(fabsf(sn), 0.5f));
			ring.push_back(p.x);
			ring.push_back(p.y);
		}
		m_front->frontRoad(ring, "DirtRoad");
		for (size_t k = 0; k < alleys.size(); ++k) {
			Real lf, lr, nf, nr;
			sample(alleys[k], &lf, &lr, &nf, &nr);
			std::vector<Real> xy;
			const Coord3D a = at(lf - nf * 55.0f, lr - nr * 55.0f), e = at(lf + nf * 60.0f, lr + nr * 60.0f);
			xy.push_back(a.x); xy.push_back(a.y); xy.push_back(e.x); xy.push_back(e.y);
			m_front->frontRoad(xy, "DirtPath1");
		}
	}
	// 4. THE GATES: demo traps on their roads just outside, front and back (they go off under the enemy only)
	for (Int g = -1; g <= 1; g += 2) {
		for (Int k = 0; k < 3; ++k) {
			const Coord3D p = at((Real)g * (b.halfF + 45.0f + k * 22.0f), (k - 1) * 18.0f);
			if (clearSpot(p, 4.0f)) spawn("GLADemoTrap", own, p, facing(s));
		}
	}
	// 5. THE STRONGPOINTS out front, past the rings: a house, a tower, sandbags before them, demo traps on the way in
	{
		const Int rings = st.rings + st.frontRings;
		const Real lf0 = b.halfF + 150.0f + (rings > 0 ? rings - 1 : 0) * 80.0f + 120.0f;
		const Int n = b.halfR > 450.0f ? 5 : 3;
		const Real across = atan2f(r.y, r.x);
		for (Int k = 0; k < n; ++k) {
			Real lr = (b.halfR + 120.0f) * (-1.0f + 2.0f * (Real)k / (Real)(n - 1));
			if (fabsf(lr) < gate + 70.0f) lr = (lr < 0.0f ? -1.0f : 1.0f) * (gate + 70.0f);		// beside the road, not on it
			const Real lf = lf0 + (rndf() - 0.5f) * 40.0f;
			const Int before = houses;
			house(at(lf, lr), facing(s) + (Real)rnd(4) * 1.5707963f);
			tower(at(lf - 10.0f, lr + (lr < 0.0f ? 45.0f : -45.0f)));
			for (Int w = -1; w <= 1; ++w) {
				const Coord3D p = at(lf + 45.0f, lr + w * 34.0f);
				if (clearSpot(p, 6.0f)) spawn("SandBagWall01", civ, p, across + (rndf() - 0.5f) * 0.2f);
			}
			for (Int t = 0; t < 2; ++t) {
				const Coord3D p = at(lf + 80.0f + rndf() * 30.0f, lr + (rndf() - 0.5f) * 70.0f);
				if (clearSpot(p, 4.0f)) spawn("GLADemoTrap", own, p, facing(s));
			}
			if (houses > before) ++points;
		}
	}
	log("frontline: GLA HQ stronghold: %d houses, %d towers, %d palaces/sites/tunnels, %d strongpoints, %d men", houses, towers,
		posts, points, men);
	return men;
}

void GXFrontLine::buildBase(Int s, Int index)
{
	Side &side = m_sides[s];
	if (index < 0 || index >= (Int)side.bases.size()) return;
	Base &b = side.bases[(size_t)index];
	Player *owner = side.player;
	Player *neutral = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	const Coord3D f = side.dir;
	const Coord3D r = right(s);
	// THE GROUND first (the owner: "shape the terrain too"): the pad levelled and packed dirt, an earth berm round it
	// (the owner, 28/11/2026: the USA's HQ as the campaign's - a concrete apron, each building on its own darker lot, a fence,
	// no earth bank; the GLA's packed dirt behind a berm)
	// (28/11/2026, the owner's verdict on the first ones - a parking lot, a cake: no concrete sea any more. The pad is the
	// variant's packed ground with a ragged, rounded, wandering edge; only the core - production, the HQ, power - stands
	// on its own concrete (asphalt: the depot's) lot; a berm only where the variant digs in, off the pad, low and broken)
	const StyleDef &st = kStyles[s][b.style];
	{
		std::vector<Real> lots;
		if (st.lot != nullptr) {
			for (size_t i = 0; i < b.lots.size(); ++i) {
				if (!b.lots[i].core) continue;
				lots.push_back(b.lots[i].lf);
				lots.push_back(-b.lots[i].lr);		// (the host's across is the other way round)
				lots.push_back(b.lots[i].hf);
				lots.push_back(b.lots[i].hr);
			}
		}
		const Real berm = st.berm * (b.size == LARGE ? 1.0f : 0.8f);
		m_front->frontEarthwork(b.at, -f.x, -f.y, b.halfF, b.halfR, berm, 74.0f, st.pad, lots, st.lot, st.rough);
	}
	b.at.z = TheTerrainLogic->getGroundHeight(b.at.x, b.at.y);
	Int made = 0, missed = 0, garrisoned = 0;
	for (size_t i = 0; i < b.lots.size(); ++i) {
		const Lot &lot = b.lots[i];
		// forward is towards the enemy: -dir
		Coord3D p;
		p.x = b.at.x - f.x * lot.lf + r.x * lot.lr;
		p.y = b.at.y - f.y * lot.lf + r.y * lot.lr;
		p.z = 0.0f;
		// (the field was chosen open: only a house or a pond the clutter missed keeps a lot empty)
		if (!clearSpot(p, (lot.hf < lot.hr ? lot.hf : lot.hr) * 0.5f)) { ++missed; continue; }
		Object *o = spawn(lot.tmpl, lot.neutral && neutral != nullptr ? neutral : owner, p, facing(s) + lot.turn);
		if (o == nullptr) { ++missed; continue; }
		++made;
		if (lot.producer >= 0 && lot.producer < 3) b.producers[lot.producer].push_back(o->getID());
		if (b.size == LARGE && strcmp(lot.tmpl, kHQName[s]) == 0) side.hq = o->getID();
		// its towers and bunkers manned to the full (the owner)
		ContainModuleInterface *c = o->getContain();
		if (c != nullptr && c->isGarrisonable() && garrisoned < kGarrisonMax) {
			const Int before = garrisoned;
			garrison(s, o);
			garrisoned = before + (c->getContainMax() > 10 ? 10 : c->getContainMax());
		}
	}
	// the HQ's command centre must stand (its fall ends the battle): in the compound's middle, if its lot was blocked
	if (b.size == LARGE && side.hq == INVALID_ID) {
		Object *cc = spawn(kHQName[s], owner, b.at, facing(s));
		if (cc != nullptr) {
			side.hq = cc->getID();
			b.producers[1].push_back(cc->getID());
		}
	}
	buildPerimeter(s, b);
	// THE USA's LANES (the owner's picture of the campaign's apron): the game's own roads on the concrete - a ring lane
	// inside the fence, a lane across between every two rows, the avenue out of the front gate
	// (a firebase: only the avenue; the outpost: none)
	if (s == USA && b.style != 4) {
		auto pt = [&](Real lf, Real lr, std::vector<Real> &xy) {
			xy.push_back(b.at.x - f.x * lf + r.x * lr);
			xy.push_back(b.at.y - f.y * lf + r.y * lr);
		};
		const Real ef = b.halfF - 30.0f, er = b.halfR - 30.0f;
		std::vector<Real> ring;
		pt(ef, -er, ring); pt(ef, er, ring); pt(-ef, er, ring); pt(-ef, -er, ring); pt(ef, -er, ring);
		if (st.layout == LAYOUT_ROWS) m_front->frontRoad(ring, "ConcreteOneLane");
		for (size_t k = 0; k < b.lanes.size() && st.layout == LAYOUT_ROWS; ++k) {
			std::vector<Real> lane;
			pt(b.lanes[k], -er, lane);
			pt(b.lanes[k], er, lane);
			m_front->frontRoad(lane, "ConcreteOneLane");
		}
		std::vector<Real> avenue;
		pt(ef, 0.0f, avenue);
		pt(b.halfF + 240.0f, 0.0f, avenue);
		m_front->frontRoad(avenue, "TwoLaneDarkDotted");
	}
	dressBase(s, b);
	fortify(s, b);
	if (s == GLA && b.size == LARGE) stronghold(b);		// the HQ's layers of houses, towers, palaces and streets
	b.built = TRUE;
	log("frontline: %s %s base %d (%s) at (%.0f, %.0f), %.0f x %.0f m: %d buildings, %d blocked, %d men in towers", s == USA ? "USA" : "GLA",
		b.size == LARGE ? "HQ" : b.size == MEDIUM ? "medium" : "small", index, st.name, b.at.x, b.at.y, b.halfR / 2.0f, b.halfF / 2.0f, made,
		missed, garrisoned);
}

/** THE LIFE IN A BASE (28/11/2026, the owner: "more authentic, more real"): clusters of the variant's kit in its free
ground between the buildings - stacked containers, drums, crates under a cargo net, a fuel point, the motor pool's
vehicles parked in a row (the side's: they fight if the base is hit), burnt wrecks, a sandbag nest. Each cluster on
clear ground, apart from the others and the lots; their number by the compound's size. */
void GXFrontLine::dressBase(Int s, Base &b)
{
	Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	if (civ == nullptr) return;
	const StyleDef &st = kStyles[s][b.style];
	const Coord3D f = m_sides[s].dir;
	const Coord3D r = right(s);
	const Real face = facing(s);
	enum Kit { KIT_CONTAINERS = 0, KIT_DRUMS, KIT_CRATES, KIT_FUEL, KIT_MOTORPOOL, KIT_WRECKS, KIT_NEST, KIT_TENTS, KITS };
	// the kits' weights by the variant's yard
	static const Int kWeights[10][KITS] = {
		/* FOB */      { 3, 2, 3, 1, 3, 0, 1, 0 },
		/* air */      { 2, 3, 2, 3, 1, 0, 0, 0 },
		/* fire */     { 0, 2, 3, 0, 1, 0, 3, 0 },
		/* depot */    { 5, 3, 3, 2, 3, 0, 0, 0 },
		/* outpost */  { 1, 2, 2, 0, 1, 0, 3, 0 },
		/* fort */     { 1, 3, 2, 1, 2, 1, 2, 1 },
		/* scrap */    { 1, 3, 1, 0, 1, 5, 1, 1 },
		/* village */  { 0, 2, 2, 0, 2, 2, 2, 1 },
		/* camp */     { 0, 2, 3, 0, 2, 0, 1, 3 },
		/* oil */      { 1, 4, 1, 3, 1, 1, 1, 0 } };
	const Int *w = kWeights[st.yard];
	Int total = 0;
	for (Int k = 0; k < KITS; ++k) total += w[k];
	if (total <= 0) return;
	const Real area = (2.0f * b.halfF) * (2.0f * b.halfR);
	Int clusters = (Int)(area / (150.0f * 150.0f));
	clusters = clusters < 3 ? 3 : clusters > 14 ? 14 : clusters;
	std::vector<Coord3D> done;
	auto world = [&](Real lf, Real lr) {
		Coord3D p;
		p.x = b.at.x - f.x * lf + r.x * lr;
		p.y = b.at.y - f.y * lf + r.y * lr;
		p.z = 0.0f;
		return p;
	};
	auto onLot = [&](Real lf, Real lr, Real pad) {
		for (size_t i = 0; i < b.lots.size(); ++i) {
			const Lot &lot = b.lots[i];
			if (fabsf(lf - lot.lf) < lot.hf + pad && fabsf(lr - lot.lr) < lot.hr + pad) return TRUE;
		}
		return FALSE;
	};
	static const char *const kContainers[3] = { "ShippingContainer01", "ShippingContainer02", "ShippingContainer03" };
	static const char *const kDrums[3] = { "55GallonDrum", "Barrel", "BigWoodenBarrels" };
	static const char *const kCrates[4] = { "Crate01", "Crate02", "ShippingCrate", "AmmoCache" };
	static const char *const kWrecks[4] = { "BurntCarHulk", "BurntTruckHulk", "CarJunk01", "CarJunk02" };
	static const char *const kTents[3] = { "Tent01", "Tent02", "Tent03" };
	static const char *const kParkUSA[3] = { "AmericaVehicleHumvee", "AmericaTankCrusader", "AmericaTankAvenger" };
	static const char *const kParkGLA[3] = { "GLAVehicleTechnical", "GLATankScorpion", "GLAVehicleQuadCannon" };
	Int placed = 0;
	for (Int c = 0; c < clusters; ++c) {
		Int roll = (Int)rnd((UnsignedInt)total), kit = 0;
		while (kit < KITS - 1 && roll >= w[kit]) { roll -= w[kit]; ++kit; }
		const Real half = kit == KIT_CONTAINERS || kit == KIT_MOTORPOOL ? 60.0f : 34.0f;
		// a free spot inside the compound (off the lanes by its edge)
		Bool found = FALSE;
		Real lf = 0.0f, lr = 0.0f;
		for (Int tries = 0; tries < 24 && !found; ++tries) {
			lf = (rndf() * 2.0f - 1.0f) * (b.halfF - 70.0f - half);
			lr = (rndf() * 2.0f - 1.0f) * (b.halfR - 70.0f - half);
			if (onLot(lf, lr, half + 10.0f)) continue;
			const Coord3D p = world(lf, lr);
			Bool apart = TRUE;
			for (size_t k = 0; k < done.size() && apart; ++k) if (dist2(p, done[k]) < (2.0f * half + 60.0f) * (2.0f * half + 60.0f)) apart = FALSE;
			if (!apart || !clearSpot(p, half)) continue;
			found = TRUE;
		}
		if (!found) continue;
		done.push_back(world(lf, lr));
		const Real a = face + (rnd(2) ? 0.0f : 1.5707963f);		// along the compound's grid
		const Real ax = cosf(a), ay = sinf(a), bx = -ay, by = ax;
		const Coord3D o = world(lf, lr);
		auto at = [&](Real u, Real v) { Coord3D p = o; p.x += ax * u + bx * v; p.y += ay * u + by * v; return p; };
		switch (kit) {
			case KIT_CONTAINERS: {
				// a row or two of containers, end to end
				const Int n = 3 + (Int)rnd(4), rows = 1 + (Int)rnd(2);
				for (Int j = 0; j < rows; ++j)
					for (Int i = 0; i < n; ++i) spawn(kContainers[rnd(3)], civ, at(((Real)i - (n - 1) * 0.5f) * 30.0f, (Real)j * 34.0f), a + 1.5707963f);
				break;
			}
			case KIT_DRUMS: {
				const Int n = 5 + (Int)rnd(6);
				for (Int i = 0; i < n; ++i) spawn(kDrums[rnd(3)], civ, at((rndf() - 0.5f) * 40.0f, (rndf() - 0.5f) * 40.0f), rndf() * 6.28f);
				break;
			}
			case KIT_CRATES: {
				const Int n = 4 + (Int)rnd(4);
				for (Int i = 0; i < n; ++i) spawn(kCrates[rnd(4)], civ, at(((Real)(i % 3) - 1.0f) * 16.0f, (Real)(i / 3) * 16.0f), a + (rndf() - 0.5f) * 0.4f);
				spawn(rnd(2) ? "CargoNet" : "CargoNet02", civ, at(0.0f, 40.0f), a);
				break;
			}
			case KIT_FUEL: {
				spawn("FuelTank", civ, at(-24.0f, 0.0f), a);
				if (rnd(2)) spawn("FuelTank", civ, at(24.0f, 0.0f), a);
				for (Int i = 0; i < 4; ++i) spawn("55GallonDrum", civ, at((rndf() - 0.5f) * 30.0f, 36.0f + rndf() * 10.0f), rndf() * 6.28f);
				break;
			}
			case KIT_MOTORPOOL: {
				// the side's vehicles parked side by side, nose to the front (they guard where they stand)
				const Int n = 3 + (Int)rnd(3);
				const char *const *park = s == USA ? kParkUSA : kParkGLA;
				const char *what = park[rnd(3)];
				for (Int i = 0; i < n; ++i) {
					const Coord3D p = at(((Real)i - (n - 1) * 0.5f) * 24.0f, 0.0f);
					Object *v = spawn(rnd(4) == 0 ? park[rnd(3)] : what, m_sides[s].player, p, face);
					if (v != nullptr && v->getAIUpdateInterface() != nullptr) v->getAIUpdateInterface()->aiGuardPosition(&p, GUARDMODE_NORMAL, CMD_FROM_AI);
				}
				break;
			}
			case KIT_WRECKS: {
				const Int n = 2 + (Int)rnd(3);
				for (Int i = 0; i < n; ++i) spawn(kWrecks[rnd(4)], civ, at((rndf() - 0.5f) * 60.0f, (rndf() - 0.5f) * 50.0f), rndf() * 6.28f);
				break;
			}
			case KIT_NEST: {
				// a sandbag nest round a few men
				for (Int i = 0; i < 6; ++i) {
					const Real th = (Real)i / 6.0f * 6.2831853f;
					spawn("SandBagWall01", civ, at(cosf(th) * 26.0f, sinf(th) * 26.0f), a + th + 1.5707963f);
				}
				for (Int i = 0; i < 3; ++i) {
					const Coord3D p = at((Real)(i - 1) * 9.0f, 0.0f);
					Object *m = spawn(pickUnit(s, ROLE_INFANTRY), m_sides[s].player, p, face);
					if (m != nullptr && m->getAIUpdateInterface() != nullptr) m->getAIUpdateInterface()->aiGuardPosition(&p, GUARDMODE_NORMAL, CMD_FROM_AI);
				}
				break;
			}
			default: {		// KIT_TENTS
				const Int n = 2 + (Int)rnd(3);
				for (Int i = 0; i < n; ++i) spawn(kTents[rnd(3)], civ, at(((Real)i - (n - 1) * 0.5f) * 40.0f, (rndf() - 0.5f) * 20.0f), a + (rndf() - 0.5f) * 0.5f);
				break;
			}
		}
		++placed;
	}
	log("frontline: %s %s dressed: %d clusters", s == USA ? "USA" : "GLA", st.name, placed);
}

/** After all the bases: while the side uses more power than it makes, a power plant behind the HQ (past its rings). */
void GXFrontLine::powerCheck(Int s)
{
	Side &side = m_sides[s];
	if (s != USA || side.player == nullptr || side.player->getEnergy() == nullptr || side.bases.empty()) return;
	const Energy *e = side.player->getEnergy();
	const Base &hq = side.bases[0];
	Int added = 0;
	for (Int k = 0; k < 8 && e->getProduction() < e->getConsumption() + 2; ++k) {
		Coord3D p;
		const Coord3D back = along(s, sqrtf(dist2(hq.at, m_target)) + hq.halfF + 120.0f, 0.0f);
		if (!findSpot(back, 40.0f, 500.0f, 50.0f, &p)) break;
		if (spawn("AmericaPowerPlant", side.player, p, facing(s)) == nullptr) break;
		++added;
	}
	log("frontline: USA power %d made, %d used%s", e->getProduction(), e->getConsumption(),
		added > 0 ? " (plants added behind the HQ)" : "");
}

/** TechReinforcementPads along the line, a little behind it, facing the objective (at least 5). */
void GXFrontLine::placePads(Int s)
{
	Side &side = m_sides[s];
	const Int pads = 5 + (m_settings.frontLineUnits >= 700 ? 2 : 0);
	for (Int i = 0; i < pads; ++i) {
		const Real across = -0.8f + 1.6f * (Real)i / (Real)(pads - 1);
		const Coord3D want = along(s, side.line + 700.0f, across * m_halfWidth);
		Coord3D p;
		if (findSpot(want, 0.0f, 260.0f, 45.0f, &p)) spawn("TechReinforcementPad", side.player, p, facing(s));
	}
}

/** THE SUPPLY TRACKS (28/11/2026, the owner: "a worn supply road from base to base"): packed dirt, ~9 m wide, a gentle
bend in each - every field base's back gate to the HQ's front gate, and the HQ's front gate on to behind the line. */
void GXFrontLine::supplyTracks(Int s)
{
	Side &side = m_sides[s];
	if (side.bases.empty()) return;
	const Coord3D &d = side.dir;
	const Base &hq = side.bases[0];
	const Coord3D r = right(s);
	auto gateOf = [&](const Base &b, Bool back) {
		Coord3D p = b.at;
		const Real off = (back ? 1.0f : -1.0f) * (b.halfF + 60.0f);
		p.x += d.x * off;
		p.y += d.y * off;
		return p;
	};
	auto track = [&](const Coord3D &a, const Coord3D &b) {
		std::vector<Real> xy;
		const Real bend = (rndf() - 0.5f) * 0.25f * sqrtf(dist2(a, b));
		for (Int k = 0; k <= 8; ++k) {
			const Real t = (Real)k / 8.0f, sway = sinf(t * kPi) * bend;
			xy.push_back(a.x + (b.x - a.x) * t + r.x * sway);
			xy.push_back(a.y + (b.y - a.y) * t + r.y * sway);
		}
		m_front->frontTrack(xy, 36.0f, "DirtMediumType1");
	};
	const Coord3D hqFront = gateOf(hq, FALSE);
	for (size_t i = 1; i < side.bases.size(); ++i) track(gateOf(side.bases[i], TRUE), hqFront);
	track(hqFront, along(s, side.line + 600.0f, 0.0f));
}

/** THE BARRICADES (the owner's pictures): where a road crosses the line, a roadblock - sandbags along both kerbs and
across half the road, concrete and road barricades, tyres, a few men and a vehicle guarding it; along the line every
~150 m a barricade - the GLA's wall pieces between tank-trap hubs, the USA's sandbag walls. */
void GXFrontLine::placeBarricades(Int s)
{
	Side &side = m_sides[s];
	Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
	if (civ == nullptr) return;
	const Real face = facing(s);
	const Coord3D r = right(s);
	const Real across = atan2f(r.y, r.x);		// along the line
	auto put = [&](const char *tmpl, Player *owner, Real px, Real py, Real angle) -> Object * {
		Coord3D p; p.x = px; p.y = py; p.z = 0.0f;
		return spawn(tmpl, owner, p, angle);
	};
	// the roadblocks, a little in front of the line's men
	const Real at = side.line - 60.0f;
	const Coord3D a = along(s, at, -m_halfWidth), b = along(s, at, m_halfWidth);
	Real roads[4 * 16];
	const Int n = m_front->frontRoadsAcross(a, b, roads, 16);
	std::vector<Coord3D> blocks;
	for (Int i = 0; i < n; ++i) {
		const Real x = roads[4 * i], y = roads[4 * i + 1], h = roads[4 * i + 2];
		const Real w = roads[4 * i + 3] <= 0.0f ? 36.0f : roads[4 * i + 3] <= 1.0f ? 30.0f : 26.0f;
		const Real nx = -sinf(h), ny = cosf(h);		// across the road
		const Real half = rnd(2) == 0 ? 1.0f : -1.0f;
		for (Int k = -1; k <= 1; k += 2) put("SandBagWall01", civ, x + nx * k * (w / 2 + 10), y + ny * k * (w / 2 + 10), h + 1.5708f);
		put("ConcreteBarricade", civ, x + nx * half * w * 0.15f, y + ny * half * w * 0.15f, h + 1.5708f);
		put("RoadBarricade01", civ, x + nx * half * w * 0.40f, y + ny * half * w * 0.40f, h + 1.5708f);
		put("TireObstacle", civ, x - nx * half * w * 0.35f + cosf(h) * 30.0f, y - ny * half * w * 0.35f + sinf(h) * 30.0f, h);
		put("SandbagPile01", civ, x + nx * half * (w / 2 + 28), y + ny * half * (w / 2 + 28), h);
		put("BigWoodenBarrels", civ, x - nx * half * (w / 2 + 26), y - ny * half * (w / 2 + 26), h);
		// its guards: four men behind the sandbags and a vehicle on the open half
		for (Int g = 0; g < 4; ++g) {
			const Real off = ((Real)g - 1.5f) * 14.0f;
			Object *o = put(pickUnit(s, ROLE_INFANTRY), side.player, x + nx * half * (w / 2 + 22) + side.dir.x * (20.0f + off),
				y + ny * half * (w / 2 + 22) + side.dir.y * (20.0f + off), face);
			if (o != nullptr && o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiGuardPosition(o->getPosition(), GUARDMODE_NORMAL, CMD_FROM_AI);
		}
		Object *v = put(pickUnit(s, ROLE_LIGHT), side.player, x - nx * half * w * 0.25f + side.dir.x * 60.0f, y - ny * half * w * 0.25f + side.dir.y * 60.0f, face);
		if (v != nullptr && v->getAIUpdateInterface() != nullptr) v->getAIUpdateInterface()->aiGuardPosition(v->getPosition(), GUARDMODE_NORMAL, CMD_FROM_AI);
		Coord3D c; c.x = x; c.y = y; c.z = 0.0f;
		blocks.push_back(c);
	}
	// the barricades along the line (not on a road: 120 units clear of every roadblock)
	const char *wall = s == GLA ? "GLAWall" : "SandBagWall01";
	const char *hub = s == GLA ? "GLAWallHub" : "SandbagWallEnd";
	const ThingTemplate *tw = TheThingFactory->findTemplate(AsciiString(wall), FALSE);
	Real length = 40.0f;
	if (tw != nullptr && tw->getTemplateGeometryInfo().getMajorRadius() > 5.0f) length = tw->getTemplateGeometryInfo().getMajorRadius() * 2.0f * 0.95f;
	Player *wallOwner = s == GLA ? side.player : civ;		// (the GLA's wall is its building)
	Int made = 0;
	for (Real t = -m_halfWidth * 0.95f; t <= m_halfWidth * 0.95f; t += 600.0f) {
		const Coord3D mid = along(s, at, t + (rndf() - 0.5f) * 120.0f);
		Bool onRoad = FALSE;
		for (size_t k = 0; k < blocks.size() && !onRoad; ++k) if (dist2(mid, blocks[k]) < 160.0f * 160.0f) onRoad = TRUE;
		if (onRoad || !clearSpot(mid, 20.0f)) continue;
		const Int pieces = 3;
		for (Int k = 0; k < pieces; ++k) {
			const Real off = ((Real)k - (pieces - 1) * 0.5f) * length;
			put(wall, wallOwner, mid.x + r.x * off, mid.y + r.y * off, across);
		}
		// the ends: a hub (the GLA's tank traps) or the sandbags' end pieces
		for (Int e = -1; e <= 1; e += 2) {
			const Real off = (Real)e * ((pieces * 0.5f) * length + 4.0f);
			put(hub, wallOwner, mid.x + r.x * off, mid.y + r.y * off, across);
		}
		++made;
	}
	log("frontline: %s barricades: %d roadblocks, %d walls along the line", s == USA ? "USA" : "GLA", n, made);
}

// ------------------------------------------------------------------------------------------------ the armies
const char *GXFrontLine::pickUnit(Int side, Int role)
{
	const Pick *table = nullptr;
	Int n = 0;
#define FL_TABLE(t) { table = t; n = (Int)(sizeof(t) / sizeof(t[0])); }
	switch (role) {
		case ROLE_HEAVY: if (side == USA) FL_TABLE(kUSAHeavy) else FL_TABLE(kGLAHeavy) break;
		case ROLE_LIGHT: if (side == USA) FL_TABLE(kUSALight) else FL_TABLE(kGLALight) break;
		case ROLE_AA: if (side == USA) FL_TABLE(kUSAAA) else FL_TABLE(kGLAAA) break;
		case ROLE_ARTILLERY: if (side == USA) FL_TABLE(kUSAArtillery) else FL_TABLE(kGLAArtillery) break;
		case ROLE_AIR: if (side == USA) FL_TABLE(kUSAAir) else FL_TABLE(kGLALight) break;
		default: if (side == USA) FL_TABLE(kUSAInfantry) else FL_TABLE(kGLAInfantry) break;
	}
#undef FL_TABLE
	Int total = 0;
	for (Int i = 0; i < n; ++i) total += table[i].weight;
	Int roll = (Int)rnd((UnsignedInt)(total > 0 ? total : 1));
	for (Int i = 0; i < n; ++i) {
		if (roll < table[i].weight) return table[i].tmpl;
		roll -= table[i].weight;
	}
	return table[0].tmpl;
}

/** The slots: the line's (its roles by kShare, across its width) and the bases' guards. */
void GXFrontLine::planSlots(Int s, Int count)
{
	Side &side = m_sides[s];
	side.slots.clear();
	const Int defence = count * 15 / 100;
	const Int line = count - defence;
	// the roads across the line: the heavy tanks' places
	Coord3D a = along(s, side.line, -m_halfWidth), b = along(s, side.line, m_halfWidth);
	Real roads[4 * 16];
	const Int nRoads = m_front->frontRoadsAcross(a, b, roads, 16);
	Int perRole[6];
	Int sum = 0;
	for (Int r = 0; r < 6; ++r) { perRole[r] = line * kShare[s][r] / 100; sum += perRole[r]; }
	perRole[ROLE_INFANTRY] += line - sum;		// (the rounding)
	for (Int role = 0; role < 6; ++role) {
		const Int m = perRole[role];
		for (Int i = 0; i < m; ++i) {
			Slot slot;
			slot.role = role;
			const Real even = m > 1 ? -1.0f + 2.0f * ((Real)i + 0.5f) / (Real)m : 0.0f;
			switch (role) {
				case ROLE_HEAVY:
					if (nRoads > 0 && i < nRoads * 5) {
						// a column on the road: up to 5 a crossing, the best roads first
						const Int road = i % nRoads, rank = i / nRoads;
						slot.onRoad = TRUE;
						slot.roadAt.x = roads[4 * road]; slot.roadAt.y = roads[4 * road + 1]; slot.roadAt.z = 0.0f;
						slot.back = 40.0f + 70.0f * (Real)rank;
					} else {
						slot.s = even * 0.5f;
						slot.back = 60.0f + 80.0f * rndf();
					}
					break;
				case ROLE_LIGHT: {
					const Real side01 = 0.55f + 0.45f * rndf();
					slot.s = (i % 2 ? 1.0f : -1.0f) * side01;
					slot.back = -120.0f + 240.0f * rndf();		// (scouts ahead of the line too)
					break;
				}
				case ROLE_INFANTRY:
					slot.s = even * 0.95f;
					slot.back = 20.0f + 160.0f * rndf();
					break;
				case ROLE_AA:
					slot.s = even * 0.9f;
					slot.back = 300.0f + 100.0f * rndf();
					break;
				case ROLE_ARTILLERY:
					slot.s = even * 0.8f;
					slot.back = 1500.0f + 300.0f * rndf();
					break;
				default:		// ROLE_AIR
					slot.s = even * 0.8f;
					slot.back = 800.0f + 300.0f * rndf();
					break;
			}
			side.slots.push_back(slot);
		}
	}
	// the bases' guards: infantry and AA round each, the HQ's the most
	for (Int i = 0; i < defence; ++i) {
		Slot slot;
		slot.role = ROLE_DEFENCE;
		slot.base = (Int)side.bases.size() > 1 && (i % 3) != 0 ? 1 + (i % ((Int)side.bases.size() - 1)) : 0;
		slot.s = -1.0f + 2.0f * rndf();
		side.slots.push_back(slot);
	}
	log("frontline: %s slots: %d on the line (heavy %d on %d roads, light %d, infantry %d, AA %d, artillery %d, air %d), %d guards",
		s == USA ? "USA" : "GLA", line, perRole[0], nRoads, perRole[1], perRole[2], perRole[3], perRole[4], perRole[5], defence);
}

Coord3D GXFrontLine::slotPos(Int s, const Slot &slot) const
{
	const Side &side = m_sides[s];
	if (slot.role == ROLE_DEFENCE) {
		const Base &b = side.bases[(size_t)(slot.base >= 0 && slot.base < (Int)side.bases.size() ? slot.base : 0)];
		// in front of the compound, spread across it (slot.s: its place across, -1..1)
		const Real across = slot.s * 0.5f;
		Coord3D p;
		const Coord3D r = right(s);
		p.x = b.at.x - side.dir.x * (b.halfF + 60.0f) + r.x * across * b.halfR * 1.6f;
		p.y = b.at.y - side.dir.y * (b.halfF + 60.0f) + r.y * across * b.halfR * 1.6f;
		p.z = 0.0f;
		return p;
	}
	if (slot.onRoad) {
		// the crossing moves with the line along the axis
		Coord3D p;
		p.x = slot.roadAt.x + side.dir.x * (side.line - side.lineHome + slot.back);
		p.y = slot.roadAt.y + side.dir.y * (side.line - side.lineHome + slot.back);
		p.z = 0.0f;
		return p;
	}
	return along(s, side.line + slot.back, slot.s * m_halfWidth);
}

/** The building a unit of `tmpl` comes out of: its kind's producer at the base nearest the line that has one. */
Object *GXFrontLine::producerFor(Int s, const char *tmpl)
{
	const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(tmpl), FALSE);
	if (t == nullptr) return nullptr;
	const Int kind = t->isKindOf(KINDOF_INFANTRY) ? 0 : t->isKindOf(KINDOF_AIRCRAFT) ? 2 : 1;
	Side &side = m_sides[s];
	Object *best = nullptr;
	Real bestD = 1.0e30f;
	const Coord3D lineMid = along(s, side.line, 0.0f);
	for (size_t i = 0; i < side.bases.size(); ++i) {
		std::vector<ObjectID> &ids = side.bases[i].producers[kind];
		for (size_t k = 0; k < ids.size(); ++k) {
			Object *o = TheGameLogic->findObjectByID(ids[k]);
			if (o == nullptr || o->isEffectivelyDead() || o->getControllingPlayer() != side.player) continue;
			const Real d = dist2(*o->getPosition(), lineMid);
			if (d < bestD) { bestD = d; best = o; }
		}
	}
	// (aircraft without an airfield: from the factory - a helicopter takes off anywhere)
	if (best == nullptr && kind == 2) {
		for (size_t i = 0; i < side.bases.size() && best == nullptr; ++i) {
			for (size_t k = 0; k < side.bases[i].producers[1].size(); ++k) {
				Object *o = TheGameLogic->findObjectByID(side.bases[i].producers[1][k]);
				if (o != nullptr && !o->isEffectivelyDead() && o->getControllingPlayer() == side.player) { best = o; break; }
			}
		}
	}
	return best;
}

/** The army of the first second: every slot manned where it stands; the infantry near houses into them. */
void GXFrontLine::raiseArmy(Int s)
{
	Side &side = m_sides[s];
	const Int perSide = m_settings.frontLineUnits / 2;
	// (ZeroHourEarth 28/11/2026, the owner: fewer at first, the rest come - two for every one lost - until the side is full)
	const Int start = perSide * kStartShare / 100;
	planSlots(s, perSide);
	Int made = 0, housed = 0;
	const Real face = facing(s);
	for (size_t i = 0; i < side.slots.size() && made < start; ++i) {
		Slot &slot = side.slots[i];
		const char *tmpl = pickUnit(s, slot.role == ROLE_DEFENCE ? (rnd(4) == 0 ? ROLE_AA : ROLE_INFANTRY) : slot.role);
		const Coord3D want = slotPos(s, slot);
		Coord3D at;
		if (!findSpot(want, 0.0f, 90.0f, 8.0f, &at) && !findSpot(want, 60.0f, 260.0f, 8.0f, &at)) continue;
		Object *o = spawn(tmpl, side.player, at, face);
		if (o == nullptr) continue;
		slot.unit = o->getID();
		side.army.insert(o->getID());
		++made;
		AIUpdateInterface *ai = o->getAIUpdateInterface();
		if (ai == nullptr) continue;
		// infantry of the line: one in three holds a house near its place (one with room)
		if (slot.role == ROLE_INFANTRY && rnd(3) == 0 && ThePartitionManager != nullptr) {
			Object *best = nullptr;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, 320.0f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *b = iter->first(); b != nullptr; b = iter->next()) {
				ContainModuleInterface *c = b->getContain();
				if (!b->isKindOf(KINDOF_STRUCTURE) || c == nullptr || !c->isGarrisonable() || b->isEffectivelyDead()) continue;
				if (c->getContainMax() > 0 && (Int)c->getContainCount() >= c->getContainMax()) continue;
				best = b;
				break;
			}
			if (best != nullptr) { ai->aiEnter(best, CMD_FROM_AI); ++housed; continue; }
		}
		ai->aiGuardPosition(&at, GUARDMODE_NORMAL, CMD_FROM_AI);
		slot.orderedAt = TheGameLogic->getFrame();
	}
	// the jets: two Raptors at every airfield of the USA
	if (s == USA) {
		for (size_t i = 0; i < side.bases.size(); ++i) {
			for (size_t k = 0; k < side.bases[i].producers[2].size(); ++k) {
				Object *field = TheGameLogic->findObjectByID(side.bases[i].producers[2][k]);
				if (field == nullptr) continue;
				for (Int j = 0; j < 2; ++j) {
					Coord3D at;
					if (!findSpot(*field->getPosition(), 120.0f, 260.0f, 20.0f, &at)) continue;
					Object *jet = spawn("AmericaJetRaptor", side.player, at, face);
					if (jet != nullptr) side.jets.push_back(jet->getID());
				}
			}
		}
	}
	side.nextWave = TheGameLogic->getFrame() + 20 * kSecond;
	side.nextAir = TheGameLogic->getFrame() + 60 * kSecond;
	log("frontline: %s army: %d made (%d into houses), %d slots, %d jets", s == USA ? "USA" : "GLA", made, housed, (Int)side.slots.size(),
		(Int)side.jets.size());
}

// ------------------------------------------------------------------------------------------------ the commander
void GXFrontLine::command()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	for (Int s = 0; s < SIDES; ++s) {
		Side &side = m_sides[s];
		Int alive = 0, onLine = 0;
		for (size_t i = 0; i < side.slots.size(); ++i) {
			Slot &slot = side.slots[i];
			if (slot.unit == INVALID_ID) continue;
			Object *o = TheGameLogic->findObjectByID(slot.unit);
			if (o == nullptr || o->isEffectivelyDead()) { slot.unit = INVALID_ID; slot.assault = -1; ++side.lost; side.due += 2; continue; }
			if (!managed(o)) { slot.unit = INVALID_ID; slot.assault = -1; continue; }		// the player took it: his now
			widenSight(o);
			++alive;
			if (slot.role != ROLE_DEFENCE) ++onLine;
			if (o->getContainedBy() != nullptr || slot.assault >= 0) continue;		// in a house: it holds it; in an assault
			AIUpdateInterface *ai = o->getAIUpdateInterface();
			if (ai == nullptr) continue;
			// gone for who hit it from afar (onDamaged): left be till its time is up, then back to its place
			if (slot.reactUntil != 0) {
				if (now < slot.reactUntil && !ai->isIdle()) continue;
				slot.reactUntil = 0;
				if (!ai->isIdle()) {
					const Coord3D home = slotPos(s, slot);
					ai->aiAttackMoveToPosition(&home, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
					slot.orderedAt = now;
					continue;
				}
				slot.orderedAt = 0;
			}
			if (!ai->isIdle()) continue;
			if (now - slot.orderedAt < 4 * kSecond) continue;
			const Coord3D want = slotPos(s, slot);
			const Coord3D *at = o->getPosition();
			const Real away = slot.role == ROLE_AIR ? 260.0f : 140.0f;
			if (dist2(*at, want) > away * away) ai->aiAttackMoveToPosition(&want, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			else ai->aiGuardPosition(&want, GUARDMODE_NORMAL, CMD_FROM_AI);
			slot.orderedAt = now;
		}
		side.alive = alive;
		side.onLine = onLine;
		if (now >= side.nextWave) {
			reinforce(s);
			side.nextWave = now + 15 * kSecond;
		}
		if (s == USA && now >= side.nextAir) {
			airStrikes(s);
			side.nextAir = now + 75 * kSecond;
		}
		// THE ASSAULTS (the owner, 28/11/2026: smaller attacks, spread out): one every 18..35 s from a sector, a few at once
		if (side.nextAssault == 0) side.nextAssault = now + (20 + rnd(15) + (UnsignedInt)s * 8) * kSecond;
		if (now >= side.nextAssault) {
			Int mine = 0;
			for (size_t i = 0; i < m_assaults.size(); ++i) if (m_assaults[i].side == s) ++mine;
			const Int most = m_settings.frontLineUnits >= 700 ? 3 : 2;
			if (mine < most) launchAssault(s);
			side.nextAssault = now + (18 + rnd(18)) * kSecond;
		}
	}
	assaultsUpdate();
	expand();
}

/** An idle builder of the GLA's (one whose project ended), else a new one beside the base nearest the site. */
Object *GXFrontLine::glaWorker(const Coord3D &site)
{
	Side &side = m_sides[GLA];
	for (size_t i = 0; i < m_workers.size();) {
		Object *w = TheGameLogic->findObjectByID(m_workers[i]);
		if (w == nullptr || w->isEffectivelyDead() || w->getControllingPlayer() != side.player) { m_workers.erase(m_workers.begin() + i); continue; }
		Bool busy = FALSE;
		for (size_t k = 0; k < m_projects.size() && !busy; ++k) busy = m_projects[k].worker == m_workers[i];
		if (!busy) return w;
		++i;
	}
	const Base *best = nullptr;
	for (size_t i = 0; i < side.bases.size(); ++i) {
		if (!side.bases[i].built) continue;
		if (best == nullptr || dist2(side.bases[i].at, site) < dist2(best->at, site)) best = &side.bases[i];
	}
	if (best == nullptr) return nullptr;
	Coord3D at;
	if (!findSpot(best->at, best->halfF + 40.0f, best->halfF + 220.0f, 8.0f, &at)) return nullptr;
	Object *w = spawn("GLAInfantryWorker", side.player, at, facing(GLA));
	if (w != nullptr) m_workers.push_back(w->getID());
	return w;
}

/** THE GLA GROWS: its projects followed (a worker dead with nothing up: dropped; a building finished: a fort's sandbags
round it, production its base's; a fort: the worker there 20 s, then the emplacement), and every 50..90 s a new one -
300..650 m behind its line, anywhere along it, apart from the others - while fewer than three are on and the cap is
not reached. The order: Stinger, tunnel, fort, Stinger, forward barracks, fort, tunnel, arms dealer, then round again
without the production. Faster while its assaults win. */
void GXFrontLine::expand()
{
	Side &side = m_sides[GLA];
	if (side.player == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	static const char *const kWhat[PROJECT_KINDS] = { "GLAStingerSite", "GLATunnelNetwork", nullptr, "GLABarracks", "GLAArmsDealer" };
	for (size_t i = 0; i < m_projects.size();) {
		Project &p = m_projects[i];
		Object *w = TheGameLogic->findObjectByID(p.worker);
		const Bool workerAlive = w != nullptr && !w->isEffectivelyDead();
		Object *site = p.site != INVALID_ID ? TheGameLogic->findObjectByID(p.site) : nullptr;
		Bool over = FALSE;
		if (p.kind == PROJECT_FORT) {
			if (!workerAlive) over = TRUE;
			else if (dist2(*w->getPosition(), p.at) < 90.0f * 90.0f) {
				if (p.arrivedAt == 0) p.arrivedAt = now;
				else if (now - p.arrivedAt >= 20 * kSecond) {
					// dug in: the sandbag U and its quad cannon, two more arcs of sandbags flanking it
					emplacement(GLA, p.at, p.face, "GLAVehicleQuadCannon");
					Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
					if (civ != nullptr) {
						const Real fx = cosf(p.face), fy = sinf(p.face), rx = fy, ry = -fx;
						for (Int k = -1; k <= 1; k += 2) {
							for (Int j = 0; j < 3; ++j) {
								Coord3D q;
								const Real lr = (Real)k * (70.0f + 34.0f * j), lf = 20.0f - 6.0f * (Real)(j * j);
								q.x = p.at.x + fx * lf + rx * lr;
								q.y = p.at.y + fy * lf + ry * lr;
								q.z = 0.0f;
								if (clearSpot(q, 6.0f)) spawn("SandBagWall01", civ, q, p.face + 1.5707963f - (Real)k * 0.18f * (Real)j);
							}
						}
					}
					++m_projectsDone;
					over = TRUE;
					log("frontline: GLA fort dug in at (%.0f, %.0f)", p.at.x, p.at.y);
				}
			} else if (w->getAIUpdateInterface() != nullptr && w->getAIUpdateInterface()->isIdle()) {
				w->getAIUpdateInterface()->aiMoveToPosition(&p.at, CMD_FROM_AI);
			}
		} else if (site == nullptr || site->isEffectivelyDead()) {
			// not started yet (the worker on its way: construct makes the site at once) or destroyed: over
			over = TRUE;
		} else if (!site->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION)) {
			++m_projectsDone;
			over = TRUE;
			if (p.kind == PROJECT_BARRACKS || p.kind == PROJECT_ARMS) {
				// forward production: the reinforcements come from nearer the line
				side.bases[0].producers[p.kind == PROJECT_BARRACKS ? 0 : 1].push_back(site->getID());
			}
			// a ring of sandbags round a Stinger site
			if (p.kind == PROJECT_STINGER) {
				Player *civ = ThePlayerList != nullptr ? ThePlayerList->getNeutralPlayer() : nullptr;
				for (Int k = 0; k < 6 && civ != nullptr; ++k) {
					const Real th = p.face - 1.3f + 2.6f * (Real)k / 5.0f;
					Coord3D q;
					q.x = p.at.x + cosf(th) * 62.0f;
					q.y = p.at.y + sinf(th) * 62.0f;
					q.z = 0.0f;
					if (clearSpot(q, 6.0f)) spawn("SandBagWall01", civ, q, th + 1.5707963f);
				}
			}
			log("frontline: GLA %s finished at (%.0f, %.0f) (%d done)", kWhat[p.kind], p.at.x, p.at.y, m_projectsDone);
		} else if (!workerAlive && now - p.startedAt > 240 * kSecond) {
			over = TRUE;		// left unfinished, its builder dead: it stands so (the player's to finish off)
		}
		if (over) { m_projects[i] = m_projects.back(); m_projects.pop_back(); continue; }
		++i;
	}
	// a new one
	const Int cap = m_settings.frontLineUnits / 45 < 6 ? 6 : m_settings.frontLineUnits / 45 > 18 ? 18 : m_settings.frontLineUnits / 45;
	if (m_nextProject == 0) m_nextProject = now + 40 * kSecond;
	if (now < m_nextProject || (Int)m_projects.size() >= 3 || m_projectsStarted >= cap) return;
	const Bool winning = side.wins > m_sides[USA].wins;
	m_nextProject = now + (UnsignedInt)((50 + rnd(40)) * (winning ? 0.7f : 1.0f)) * kSecond;
	static const Int kOrder[8] = { PROJECT_STINGER, PROJECT_TUNNEL, PROJECT_FORT, PROJECT_STINGER, PROJECT_BARRACKS, PROJECT_FORT, PROJECT_TUNNEL,
		PROJECT_ARMS };
	Int kind = kOrder[m_projectsStarted % 8];
	if (m_projectsStarted >= 8 && (kind == PROJECT_BARRACKS || kind == PROJECT_ARMS)) kind = PROJECT_FORT;
	// the site: behind the line, apart from every project and every other GLA building
	const Real half = kind == PROJECT_FORT ? 40.0f : footprint(kWhat[kind]) + 12.0f;
	Coord3D at;
	Bool found = FALSE;
	for (Int tries = 0; tries < 12 && !found; ++tries) {
		const Coord3D want = along(GLA, side.line + 300.0f + 350.0f * rndf(), (rndf() * 1.7f - 0.85f) * m_halfWidth);
		if (!findSpot(want, 0.0f, 200.0f, half, &at)) continue;
		Bool apart = TRUE;
		for (size_t k = 0; k < m_projects.size() && apart; ++k) apart = dist2(m_projects[k].at, at) > 260.0f * 260.0f;
		if (apart && ThePartitionManager != nullptr) {
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&at, 200.0f, FROM_CENTER_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *o = iter->first(); o != nullptr && apart; o = iter->next())
				if (o->isKindOf(KINDOF_STRUCTURE) && o->getControllingPlayer() == side.player) apart = FALSE;
		}
		found = apart;
	}
	if (!found) return;
	Object *w = glaWorker(at);
	if (w == nullptr || w->getAIUpdateInterface() == nullptr) return;
	Project p;
	p.kind = kind;
	p.worker = w->getID();
	p.at = at;
	p.face = facing(GLA);
	p.startedAt = now;
	if (kind == PROJECT_FORT) {
		w->getAIUpdateInterface()->aiMoveToPosition(&at, CMD_FROM_AI);
	} else {
		const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(kWhat[kind]), FALSE);
		if (t == nullptr) return;
		w->getAIUpdateInterface()->aiIdle(CMD_FROM_AI);
		Object *site = w->getAIUpdateInterface()->construct(t, &at, p.face, side.player, FALSE);
		if (site == nullptr) { log("frontline: GLA could not lay out %s at (%.0f, %.0f)", kWhat[kind], at.x, at.y); return; }
		p.site = site->getID();
	}
	m_projects.push_back(p);
	++m_projectsStarted;
	log("frontline: GLA builds %s at (%.0f, %.0f) (%d of %d)", kind == PROJECT_FORT ? "a fort" : kWhat[kind], at.x, at.y, m_projectsStarted, cap);
	if (m_projectsStarted == 1 || (m_projectsStarted % 3) == 0) notice(UnicodeString(L"The GLA is fortifying behind its line!"), 5);
}

Int GXFrontLine::sectors() const
{
	const Int n = (Int)(2.0f * m_halfWidth / 1600.0f);		// ~400 m each
	return n < 3 ? 3 : n > 6 ? 6 : n;
}

/** An assault from a sector free of the side's others: its heavy, light and infantry units (a probe: light ones and
infantry, fewer) - 6..14, more in a big battle - attack-move across to behind the enemy's line there. */
void GXFrontLine::launchAssault(Int s)
{
	Side &side = m_sides[s];
	const Side &foe = m_sides[1 - s];
	const Int n = sectors();
	Bool busy[6] = { FALSE, FALSE, FALSE, FALSE, FALSE, FALSE };
	for (size_t i = 0; i < m_assaults.size(); ++i) if (m_assaults[i].side == s && m_assaults[i].sector < 6) busy[m_assaults[i].sector] = TRUE;
	const Bool probe = rnd(10) < 3;
	const Int perSide = m_settings.frontLineUnits / 2;
	Int want = probe ? 4 + (Int)rnd(3) : 6 + (Int)rnd(5);
	want = want * (perSide >= 350 ? 4 : perSide >= 200 ? 3 : 2) / 2;		// (1x at 200 units, 1.5x at 400, 2x at 700+)
	const Coord3D r = right(s);
	for (Int tries = 0; tries < 6; ++tries) {
		const Int sector = (Int)rnd((UnsignedInt)n);
		if (busy[sector]) continue;
		const Real lo = -1.0f + 2.0f * (Real)sector / (Real)n, hi = lo + 2.0f / (Real)n;
		std::vector<Int> heavy, rest;
		for (size_t i = 0; i < side.slots.size(); ++i) {
			const Slot &slot = side.slots[i];
			if (slot.unit == INVALID_ID || slot.assault >= 0) continue;
			if (slot.role != ROLE_HEAVY && slot.role != ROLE_LIGHT && slot.role != ROLE_INFANTRY) continue;
			if (probe && slot.role == ROLE_HEAVY) continue;
			Object *o = TheGameLogic->findObjectByID(slot.unit);
			if (o == nullptr || o->isEffectivelyDead() || !managed(o) || o->getContainedBy() != nullptr) continue;
			const Real t = ((o->getPosition()->x - m_target.x) * r.x + (o->getPosition()->y - m_target.y) * r.y) / m_halfWidth;
			if (t < lo - 0.08f || t > hi + 0.08f) continue;
			(slot.role == ROLE_HEAVY ? heavy : rest).push_back((Int)i);
		}
		if ((Int)(heavy.size() + rest.size()) < 3) continue;
		// a mix: about a third heavy (an assault), the rest light and infantry, shuffled
		for (size_t i = rest.size(); i > 1; --i) std::swap(rest[i - 1], rest[rnd((UnsignedInt)i)]);
		for (size_t i = heavy.size(); i > 1; --i) std::swap(heavy[i - 1], heavy[rnd((UnsignedInt)i)]);
		Assault a;
		a.id = m_nextAssaultId++;
		a.side = s;
		a.sector = sector;
		a.probe = probe;
		const Int heavies = probe ? 0 : want / 3;
		for (size_t i = 0; i < heavy.size() && (Int)a.slots.size() < heavies; ++i) a.slots.push_back(heavy[i]);
		for (size_t i = 0; i < rest.size() && (Int)a.slots.size() < want; ++i) a.slots.push_back(rest[i]);
		for (size_t i = heavies; i < heavy.size() && (Int)a.slots.size() < want; ++i) a.slots.push_back(heavy[i]);
		// the goal: just behind the enemy's line across from the sector (along(s, -x) runs to the enemy's side)
		a.goal = along(s, -(foe.line + 200.0f), (lo + hi) * 0.5f * m_halfWidth);
		a.goal.z = TheTerrainLogic->getGroundHeight(a.goal.x, a.goal.y);
		a.startedAt = TheGameLogic->getFrame();
		a.startCount = (Int)a.slots.size();
		for (size_t i = 0; i < a.slots.size(); ++i) {
			Slot &slot = side.slots[(size_t)a.slots[i]];
			slot.assault = a.id;
			Object *o = TheGameLogic->findObjectByID(slot.unit);
			if (o != nullptr && o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&a.goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			slot.orderedAt = a.startedAt;
		}
		m_assaults.push_back(a);
		log("frontline: %s %s %d in sector %d/%d (%d units)", s == USA ? "USA" : "GLA", probe ? "probe" : "assault", a.id, sector + 1, n, a.startCount);
		if (s == GLA && !probe && rnd(3) == 0) notice(UnicodeString(L"The GLA is attacking our line!"), 4);
		return;
	}
}

/** The assaults: bled out (under 40 % left) - back to the line, fast; at the goal (half of those left within 150 m)
for 20 s - won; idle on the way - on again; 2.5 min - over. */
void GXFrontLine::assaultsUpdate()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	for (size_t i = 0; i < m_assaults.size();) {
		Assault &a = m_assaults[i];
		Side &side = m_sides[a.side];
		Int alive = 0, atGoal = 0;
		for (size_t k = 0; k < a.slots.size(); ++k) {
			const Slot &slot = side.slots[(size_t)a.slots[k]];
			if (slot.assault != a.id || slot.unit == INVALID_ID) continue;
			Object *o = TheGameLogic->findObjectByID(slot.unit);
			if (o == nullptr || o->isEffectivelyDead()) continue;
			++alive;
			if (dist2(*o->getPosition(), a.goal) < 600.0f * 600.0f) ++atGoal;
			AIUpdateInterface *ai = o->getAIUpdateInterface();
			if (ai != nullptr && managed(o) && ai->isIdle() && dist2(*o->getPosition(), a.goal) > 300.0f * 300.0f)
				ai->aiAttackMoveToPosition(&a.goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		}
		Int outcome = 2;		// (2: going on)
		if (alive * 10 < a.startCount * 4) outcome = -1;
		else if (atGoal * 2 >= alive && atGoal >= 2) {
			if (a.reachedAt == 0) a.reachedAt = now;
			else if (now - a.reachedAt >= 20 * kSecond) outcome = 1;
		} else if (now - a.startedAt > 150 * kSecond) outcome = 0;
		if (outcome != 2) { endAssault(i, outcome); continue; }
		++i;
	}
}

void GXFrontLine::endAssault(size_t index, Int outcome)
{
	Assault a = m_assaults[index];
	m_assaults[index] = m_assaults.back();
	m_assaults.pop_back();
	Side &side = m_sides[a.side];
	if (outcome > 0) ++side.wins;
	if (outcome < 0) ++side.losses;
	Int back = 0;
	for (size_t k = 0; k < a.slots.size(); ++k) {
		Slot &slot = side.slots[(size_t)a.slots[k]];
		if (slot.assault != a.id) continue;
		slot.assault = -1;
		Object *o = slot.unit != INVALID_ID ? TheGameLogic->findObjectByID(slot.unit) : nullptr;
		if (o == nullptr || o->isEffectivelyDead() || o->getAIUpdateInterface() == nullptr || !managed(o)) continue;
		const Coord3D want = slotPos(a.side, slot);
		// bled out: a retreat (a move, not a fight); else back to the line fighting
		if (outcome < 0) o->getAIUpdateInterface()->aiMoveToPosition(&want, CMD_FROM_AI);
		else o->getAIUpdateInterface()->aiAttackMoveToPosition(&want, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		slot.orderedAt = TheGameLogic->getFrame();
		++back;
	}
	log("frontline: %s %s %d %s (%d of %d back)", a.side == USA ? "USA" : "GLA", a.probe ? "probe" : "assault", a.id,
		outcome > 0 ? "took its goal" : outcome < 0 ? "bled out - falls back" : "is over", back, a.startCount);
	if (a.side == USA && outcome > 0 && !a.probe) notice(UnicodeString(L"Our assault broke into the GLA line!"), 4);
}

/** A wave from the bases: the empty slots (the line's first), as many as the side's units at once allow, at most a
tenth of them a wave; each made at its kind's producer and sent to its slot. */
void GXFrontLine::reinforce(Int s)
{
	Side &side = m_sides[s];
	const Int perSide = m_settings.frontLineUnits / 2;
	// the side's units that fight, its own orders' too (the player's: his units count against the cap); not the men in the
	// bases' towers and bunkers
	// (ZeroHourEarth 28/11/2026: every unit of the player counted - the world's own too, over a thousand: the USA was
	// always "full" and got no wave. Now the FrontLine's own army only, the dead taken off its books)
	Int fighting = 0;
	for (std::set<ObjectID>::iterator it = side.army.begin(); it != side.army.end();) {
		Object *o = TheGameLogic->findObjectByID(*it);
		if (o == nullptr || o->isEffectivelyDead()) { it = side.army.erase(it); continue; }
		++fighting;
		++it;
	}
	// what is owed: two for every one lost (command), and the build-up - a little every wave until the side is full
	side.due += perSide / 15 > 3 ? perSide / 15 : 3;
	const Int cap = perSide * 2;
	side.due = side.due > cap ? cap : side.due;
	Int room = perSide - fighting;
	const Int wave = perSide / 8 > 4 ? perSide / 8 : 4;
	if (room > wave) room = wave;
	if (room > side.due) room = side.due;
	if (room <= 0) return;
	Int made = 0;
	for (Int pass = 0; pass < 2 && made < room; ++pass) {
		for (size_t i = 0; i < side.slots.size() && made < room; ++i) {
			Slot &slot = side.slots[i];
			if (slot.unit != INVALID_ID) continue;
			if ((pass == 0) == (slot.role == ROLE_DEFENCE)) continue;	// the line first
			const char *tmpl = pickUnit(s, slot.role == ROLE_DEFENCE ? (rnd(4) == 0 ? ROLE_AA : ROLE_INFANTRY) : slot.role);
			Object *maker = producerFor(s, tmpl);
			if (maker == nullptr) continue;		// nothing left to make it: the slot stays empty
			Coord3D at;
			const Real r = maker->getGeometryInfo().getBoundingCircleRadius();
			if (!findSpot(*maker->getPosition(), r + 20.0f, r + 160.0f, 8.0f, &at)) continue;
			Object *o = spawn(tmpl, side.player, at, facing(s));
			if (o == nullptr) continue;
			slot.unit = o->getID();
			side.army.insert(o->getID());
			slot.orderedAt = TheGameLogic->getFrame();
			const Coord3D want = slotPos(s, slot);
			if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiAttackMoveToPosition(&want, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			++made;
			++side.sent;
		}
	}
	side.due -= made;
	if (made > 0) log("frontline: %s wave of %d (%d fighting of %d, %d more owed)", s == USA ? "USA" : "GLA", made, fighting + made, perSide, side.due);
}

/** The USA's jets: an idle one strikes a vehicle near the enemy's line. */
void GXFrontLine::airStrikes(Int s)
{
	Side &side = m_sides[s];
	const Int foe = 1 - s;
	const Coord3D foeLine = along(foe, m_sides[foe].line, 0.0f);
	for (size_t i = 0; i < side.jets.size(); ++i) {
		Object *jet = TheGameLogic->findObjectByID(side.jets[i]);
		if (jet == nullptr || jet->isEffectivelyDead() || !managed(jet)) continue;
		AIUpdateInterface *ai = jet->getAIUpdateInterface();
		if (ai == nullptr || !ai->isIdle()) continue;
		Object *target = nullptr;
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&foeLine, m_halfWidth, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		Int seen = 0;
		for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
			if (o->getControllingPlayer() != m_sides[foe].player || !fights(o) || !o->isKindOf(KINDOF_VEHICLE)) continue;
			if (rnd((UnsignedInt)++seen) == 0) target = o;		// (a random one of them)
		}
		if (target != nullptr) ai->aiAttackObject(target, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
	}
}

/** A line goes forward 100 m when its side is the stronger there, back 100 m when much weaker; the lines stop
kLineMinGap apart, a line goes no further back than its start; past the objective it may go on to the enemy's HQ. */
void GXFrontLine::push()
{
	for (Int s = 0; s < SIDES; ++s) {
		Side &me = m_sides[s];
		const Side &foe = m_sides[1 - s];
		const Real mine = (Real)me.onLine, theirs = (Real)(foe.onLine > 0 ? foe.onLine : 0);
		const Real gap = me.line + foe.line;		// (both measured from the objective, towards their own side)
		// (ZeroHourEarth 28/11/2026, the owner: they attack on their own) not met yet: both march at each other, 150 m a
		// push, unless one is much the weaker (it waits for its reinforcements) - to kHoldGap apart, ~450 m: the lines hold
		// there, the fighting is the assaults' (the owner: not the whole line waiting, then all at once)
		if (gap > kHoldGap + 100.0f && mine >= theirs * 0.6f) {
			const Real room = gap - kHoldGap;
			moveLine(s, -(room * 0.5f < kApproach ? (room * 0.5f > kStep * 0.5f ? room * 0.5f : room) : kApproach));
			continue;
		}
		// the line moves on what its assaults did: two of them in, more won than lost, not the weaker - 100 m forward
		// (pressed against the enemy's: its line gives way); two bled out and the weaker - 100 m back
		if (me.wins >= 2 && me.wins > me.losses && mine >= theirs * 0.9f && mine >= 6.0f) {
			const Real room = gap - kLineMinGap;
			if (room >= kStep * 0.5f) moveLine(s, -(room < kStep ? room : kStep));
			else moveLine(1 - s, kStep);
			me.wins = me.losses = 0;
		} else if (me.losses >= 2 && mine < theirs * 0.7f && me.line + kStep <= me.lineHome + 2400.0f) {
			moveLine(s, kStep);
			me.wins = me.losses = 0;
		} else {
			// (old outcomes count less and less)
			me.wins /= 2;
			me.losses /= 2;
		}
	}
}

void GXFrontLine::moveLine(Int s, Real delta)
{
	Side &side = m_sides[s];
	// at most to its HQ's doorstep (back), at most into the enemy's HQ (forward)
	const Real hq = sqrtf(dist2(side.bases[0].at, m_target));
	const Real foeHq = sqrtf(dist2(m_sides[1 - s].bases[0].at, m_target));
	Real line = side.line + delta;
	if (line > hq - 600.0f) line = hq - 600.0f;
	if (line < -foeHq) line = -foeHq;
	if (fabsf(line - side.line) < 1.0f) return;
	side.line = line;
	const UnsignedInt now = TheGameLogic->getFrame();
	for (size_t i = 0; i < side.slots.size(); ++i) {
		Slot &slot = side.slots[i];
		if (slot.role == ROLE_DEFENCE || slot.unit == INVALID_ID || slot.assault >= 0) continue;
		Object *o = TheGameLogic->findObjectByID(slot.unit);
		if (o == nullptr || o->isEffectivelyDead() || !managed(o) || o->getContainedBy() != nullptr) continue;
		AIUpdateInterface *ai = o->getAIUpdateInterface();
		if (ai == nullptr) continue;
		const Coord3D want = slotPos(s, slot);
		ai->aiAttackMoveToPosition(&want, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		slot.orderedAt = now;
	}
	// the infantry in houses leave them when the line has gone 300 m on past them (forward only)
	if (delta < 0.0f) {
		for (size_t i = 0; i < side.slots.size(); ++i) {
			Slot &slot = side.slots[i];
			if (slot.unit == INVALID_ID) continue;
			Object *o = TheGameLogic->findObjectByID(slot.unit);
			if (o == nullptr || o->getContainedBy() == nullptr) continue;
			const Coord3D want = slotPos(s, slot);
			if (dist2(*o->getPosition(), want) < 1200.0f * 1200.0f) continue;
			if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiExit(o->getContainedBy(), CMD_FROM_AI);
			slot.orderedAt = now;
		}
	}
	const Int m = (Int)((side.line) / 4.0f);
	log("frontline: %s line %s to %d m from the objective", s == USA ? "USA" : "GLA", delta < 0.0f ? "forward" : "back", m);
	if (delta < 0.0f && side.line < 0.0f && side.line - delta >= 0.0f)
		notice(s == USA ? UnicodeString(L"Our line is past the objective - push on to the GLA's bases!") :
			UnicodeString(L"The GLA line is past the objective - hold them!"), 6);
}

/** The objective: a side alone within 150 m of it for 30 s holds it; taking it pushes both lines towards the loser. */
void GXFrontLine::checkObjective()
{
	Int count[SIDES] = { 0, 0 };
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&m_target, kObjectiveRadius, FROM_CENTER_2D, nullptr);
	MemoryPoolObjectHolder hold(iter);
	for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
		if (!fights(o)) continue;
		for (Int s = 0; s < SIDES; ++s) if (o->getControllingPlayer() == m_sides[s].player) ++count[s];
	}
	const Int alone = count[USA] > 0 && count[GLA] == 0 ? USA : count[GLA] > 0 && count[USA] == 0 ? GLA : -1;
	const UnsignedInt now = TheGameLogic->getFrame();
	if (alone != m_objectiveHolder) { m_objectiveHolder = alone; m_objectiveSince = now; }
	if (alone >= 0 && alone != m_objectiveOwner && now - m_objectiveSince >= kObjectiveHold) {
		m_objectiveOwner = alone;
		notice(alone == USA ? UnicodeString(L"OBJECTIVE TAKEN - the line moves on!") : UnicodeString(L"The GLA has taken the objective!"), 8);
		log("frontline: the objective taken by %s", alone == USA ? "USA" : "GLA");
		moveLine(alone, -kStep * 2.0f);
		moveLine(1 - alone, kStep * 2.0f);
	}
}

void GXFrontLine::checkEnd()
{
	if (m_winner >= 0) return;
	for (Int s = 0; s < SIDES; ++s) {
		Object *hq = m_sides[s].hq != INVALID_ID ? TheGameLogic->findObjectByID(m_sides[s].hq) : nullptr;
		if (m_sides[s].hq != INVALID_ID && (hq == nullptr || hq->isEffectivelyDead())) {
			m_winner = 1 - s;
			m_endFrame = TheGameLogic->getFrame();
			m_stage = STAGE_OVER;
			notice(m_winner == USA ? UnicodeString(L"VICTORY - the GLA's HQ is destroyed!") : UnicodeString(L"DEFEAT - our HQ is destroyed."), 3600);
			log("frontline: the end - %s won", m_winner == USA ? "USA" : "GLA");
			return;
		}
	}
}

// ------------------------------------------------------------------------------------------------ every frame
void GXFrontLine::update()
{
	if (!m_active || TheGameLogic == nullptr) return;
	const auto t0 = std::chrono::steady_clock::now();
	const UnsignedInt now = TheGameLogic->getFrame();
	switch (m_stage) {
		case STAGE_WAIT:
			// the whole battlefield in (or long enough: a chunk that never came is flat ground)
			if (m_front->frontSettled() || now - m_startFrame > kSettleTimeout) {
				if (now - m_startFrame > kSettleTimeout) log("frontline: the battlefield is not all in after %u s - laid out anyway", kSettleTimeout / kSecond);
				m_stage = STAGE_PLAN;
			}
			break;
		case STAGE_PLAN:
			plan();
			m_stage = STAGE_BASES;
			m_step = 0;
			break;
		case STAGE_BASES: {
			// one base a frame, the sides in turn
			const Int perSide = (Int)m_sides[USA].bases.size();
			const Int s = m_step % 2, i = m_step / 2;
			if (i < perSide) buildBase(s, i);
			++m_step;
			if (m_step >= 2 * perSide) {
				supplyTracks(USA);
				supplyTracks(GLA);
				placePads(USA);
				placePads(GLA);
				placeBarricades(USA);
				placeBarricades(GLA);
				powerCheck(USA);
				m_stage = STAGE_ARMY;
				m_step = 0;
			}
			break;
		}
		case STAGE_ARMY:
			raiseArmy(m_step);
			if (++m_step >= SIDES) {
				// the player's start: his dozer and money at the HQ, the camera on it
				Player *me = m_sides[USA].player;
				Coord3D d;
				if (findSpot(m_sides[USA].bases[0].at, 120.0f, 400.0f, 10.0f, &d)) spawn("AmericaVehicleDozer", me, d, facing(USA));
				if (me != nullptr && me->getMoney() != nullptr) {
					me->getMoney()->withdraw(me->getMoney()->countMoney(), FALSE);
					me->getMoney()->deposit(10000u, FALSE, FALSE);
				}
				// (a test aid: ZHE_FLLOOK=x,y - the camera there instead, a window point)
				const char *aid = getenv("ZHE_FLLOOK");
				float lx = 0.0f, ly = 0.0f;
				if (TheTacticalView != nullptr && aid != nullptr && (aid[0] == 'h' || aid[0] == 'g')) {
					Coord3D look = m_sides[aid[0] == 'h' ? USA : GLA].bases[0].at;		// hq / gla: an HQ
					TheTacticalView->lookAt(&look);
				} else if (TheTacticalView != nullptr && aid != nullptr && sscanf(aid, "%f,%f", &lx, &ly) == 2) {
					Coord3D look; look.x = lx; look.y = ly; look.z = TheTerrainLogic->getGroundHeight(lx, ly);
					TheTacticalView->lookAt(&look);
				} else if (TheTacticalView != nullptr) {
					Coord3D look = along(USA, m_sides[USA].line + 1200.0f, 0.0f);
					look.z = TheTerrainLogic->getGroundHeight(look.x, look.y);
					TheTacticalView->lookAt(&look);
				}
				m_stage = STAGE_FIGHT;
				m_fightFrame = m_lastCommand = m_lastPush = m_lastLog = now;
				notice(UnicodeString(L"FRONTLINE: take the objective, then destroy the GLA's HQ.  V: play the selected unit."), 12);
			}
			break;
		case STAGE_FIGHT:
			if (now - m_lastCommand >= 2 * kSecond) {
				m_lastCommand = now;
				command();
				leash();
				checkObjective();
				checkEnd();
			}
			if (m_stage == STAGE_FIGHT && now - m_lastPush >= kPushEvery) {
				m_lastPush = now;
				push();
			}
			break;
		default:
			break;
	}
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	m_updateMs = m_updateMs > ms ? m_updateMs : ms;		// (the worst since the last log)
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace && m_stage >= STAGE_FIGHT && now - m_lastLog >= 10 * kSecond) {
		m_lastLog = now;
		Int all = 0;
		for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) if (fights(o)) ++all;
		log("frontline: USA %d (line %d), GLA %d (line %d), all fighting %d; lines %.0f / %.0f m; the commander's worst %.2f ms",
			m_sides[USA].alive, m_sides[USA].onLine, m_sides[GLA].alive, m_sides[GLA].onLine, all, m_sides[USA].line / 4.0f,
			m_sides[GLA].line / 4.0f, m_updateMs);
		m_updateMs = 0.0;
	}
}

// ------------------------------------------------------------------------------------------------ the HUD
void GXFrontLine::drawHud(Bool debugOverlay)
{
	if (!m_active || TheDisplayStringManager == nullptr || TheFontLibrary == nullptr || TheGameLogic == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	UnicodeString text[3];
	if (m_stage < STAGE_FIGHT) {
		text[0] = L"FRONTLINE   preparing the battlefield (all of it comes in first)...";
	} else {
		const UnsignedInt end = m_stage == STAGE_OVER ? m_endFrame : now;
		const Int seconds = (Int)((end - m_fightFrame) / kSecond);
		UnicodeString obj;
		if (m_objectiveHolder >= 0 && m_objectiveHolder != m_objectiveOwner) {
			const Int left = (Int)((kObjectiveHold - (now - m_objectiveSince)) / kSecond) + 1;
			obj.format(L"%ls taking it: %d s", kSideName[m_objectiveHolder], left > 0 ? left : 0);
		} else if (m_objectiveOwner >= 0) {
			obj.format(L"held by %ls", kSideName[m_objectiveOwner]);
		} else {
			obj = L"contested";
		}
		text[0].format(L"FRONTLINE   USA %d  vs  GLA %d   objective: %ls   time %d:%02d", m_sides[USA].alive, m_sides[GLA].alive, obj.str(),
			seconds / 60, seconds % 60);
		const Int usaM = (Int)(m_sides[USA].line / 4.0f), glaM = (Int)(m_sides[GLA].line / 4.0f);
		text[1].format(L"Lines: USA %d m, GLA %d m from the objective   (reinforcements sent %d / %d)", usaM, glaM, m_sides[USA].sent,
			m_sides[GLA].sent);
	}
	if (now < m_noticeUntil) text[2] = m_notice;
	if (m_hud.empty()) {
		GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 14, TRUE);
		for (Int i = 0; i < 3; ++i) {
			DisplayString *s = TheDisplayStringManager->newDisplayString();
			if (s == nullptr) break;
			s->setFont(font);
			m_hud.push_back(s);
		}
	}
	Int y = debugOverlay ? 140 : 40;
	for (size_t i = 0; i < m_hud.size(); ++i) {
		if (text[i].isEmpty()) continue;
		m_hud[i]->setText(text[i]);
		const UnsignedInt colour = i == 2 ? 0xFFFFE070 : 0xFF90D0FF;
		m_hud[i]->draw(12, y, colour, 0xFF000000);
		y += m_hud[i]->getFont() != nullptr ? m_hud[i]->getFont()->height + 4 : 20;
	}
	// the objective's name over it
	if (m_stage >= STAGE_FIGHT && TheTacticalView != nullptr) {
		if (m_objectiveLabel == nullptr) {
			m_objectiveLabel = TheDisplayStringManager->newDisplayString();
			if (m_objectiveLabel != nullptr) m_objectiveLabel->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 18, TRUE));
		}
		if (m_objectiveLabel != nullptr) {
			Coord3D p = m_target;
			p.z = TheTerrainLogic->getGroundHeight(p.x, p.y) + 160.0f;
			ICoord2D sp;
			// (03/12/2026, the owner: it hung over Europe from orbit) gone as the eye rises from 1.5 to 2 km
			const GXAudioAltitude *eye = TheAudio != nullptr ? TheAudio->gxAltitude() : nullptr;
			const Real high = eye != nullptr ? (eye->metres - 1500.0f) / 500.0f : 0.0f;
			const UnsignedInt alpha = high <= 0.0f ? 255u : high >= 1.0f ? 0u : (UnsignedInt)(255.0f * (1.0f - high));
			if (alpha > 0u && TheTacticalView->worldToScreenTriReturn(&p, &sp) == View::WTS_INSIDE_FRUSTUM) {
				UnicodeString label;
				label.format(L"OBJECTIVE%ls%ls", m_objectiveOwner >= 0 ? L" - " : L"", m_objectiveOwner >= 0 ? kSideName[m_objectiveOwner] : L"");
				m_objectiveLabel->setText(label);
				const UnsignedInt colour = m_objectiveOwner == USA ? 0xFF60A0FF : m_objectiveOwner == GLA ? 0xFFFF5040 : 0xFFFFDC28;
				m_objectiveLabel->draw(sp.x - m_objectiveLabel->getWidth() / 2, sp.y, (colour & 0x00FFFFFFu) | (alpha << 24), alpha << 24);
			}
		}
	}
}

#endif // RTS_ZEROHOUR
