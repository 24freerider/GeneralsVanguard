/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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

// GeneralsX: SCENE 3's BATTLE: every seat a mixed army of its own faction.
// The tables and the battlefield only, with no engine
// include, so scripts/test/bench-stats-test.cpp pins them. GXBenchmark.inl sends them as the Debug menu's own spawn orders.
//
// AN ARMY is 38: a tank line (a main tank 10, a heavy or special 4), infantry with it (rifle 8, anti-tank 4), artillery behind it
// (4, the 300-350 range units, so shells fall from the first second), anti-air or support (2), helicopters (4; GLA has none and
// gets technicals) and two base defences. The same size for every faction, so 16v16 is 1,216 objects (and the defences' crews)
// against scene 2's 1,280 tanks - every one of them heavier to draw and to simulate. A general's own version where the data
// has one (Lazr_, Tank_, Chem_ ...), the base unit where the general builds the base one.
//
// THE BATTLEFIELD: two sides, facing each other across the battle's centre along GX_BENCH_FRONT_DEG (the fly-through shot's
// line, GXBenchmarkShots.h, so that shot crosses the clash). A side's seats are blocks in ranks of at most GX_BENCH_COLS; a block
// is 4 rows by 3 columns of cells, row 0 its front. Side 1 is side 0 turned round the centre, so both fight the same battle.
// Nobody orders these armies (the benchmark has no orders it could send on a fixed frame after 60), so a unit fights what it
// acquires by itself - an AI unit idles until an enemy comes inside its vision x 1.333 (AIData.ini GuardOuterModifierAI), about
// 200 for a tank. So the front ranks start inside that, a block's rows and the ranks behind start close enough that the fight
// spreads back through them, and as few ranks as the map allows: MEASURED (bench-scene-v3-0992 h1b): 6 blocks a
// rank, rows 110 and ranks 490 apart, killed only 21% of 16v16 in the window and the fight stalled after 35 s.
//
// THE EXPLOSIONS: each seat also fires its faction's power at the enemy block opposite (gxBenchPowerFor) - air strikes, artillery,
// a SCUD storm, paradrops. The planes take off from the seat's own base, so the strikes arrive through the window, each on the
// same frame every run.

#pragma once

#include <string.h>	// no <math.h>: nothing here may call libm (bench-stats-test.sh checks)

enum
{
	GX_BENCH_ARMY_SIZE = 38,
	GX_BENCH_ARMY_MAX_ROWS = 12,
	GX_BENCH_SPAWN_CAP = 50,			///< GameLogicDispatch.cpp GX_CHEAT_MAX_SPAWN_COUNT: one spawn order makes at most this many
	GX_BENCH_CELL_ROWS = 4,
	GX_BENCH_COLS = 8				///< blocks across a rank
};

/// The logic frame the spawn orders are SENT on, at a tick rate of logicHz: they land logicHz frames later on every machine.
/// Until the first run-ahead command executes (frame logicHz + 1: it is sent on frame 1 with the run-ahead then in force) the
/// run-ahead is Network.cpp's starting constant, min(max(LOGICFRAMES_PER_SECOND, MIN_RUNAHEAD), MAX_FRAMES_AHEAD / 2) =
/// LOGICFRAMES_PER_SECOND (MAX_FRAMES_AHEAD is 128 x rate / 30). After it, the run-ahead follows this machine's render rate
/// (ConnectionManager::updateRunAhead), so an order sent later would land on a different frame on a slower machine.
/// 60 Hz: sent on 60, landing on 120. GXBenchmark.inl also checks the live run-ahead before it sends.
inline int gxBenchArmySendFrame( int logicHz ) { return logicHz; }
/// The powers go one frame earlier, so they land before the armies: the armies are then the whole of their frame's dispatch,
/// one id range, and a power's planes and paratroopers are not counted as an army.
inline int gxBenchPowerSendFrame( int logicHz ) { return logicHz - 1; }

const float GX_BENCH_FRONT_DEG = 35.0f;	///< the direction side 0 attacks in (world degrees)
const float GX_BENCH_FRONT_GAP = 140.0f;	///< between the two front ranks: inside a tank's gun range (150), so they fight at once
const float GX_BENCH_CELL_X = 110.0f;		///< between a block's columns
const float GX_BENCH_CELL_Y = 95.0f;		///< between a block's rows: inside a tank's acquire range of the row in front
const float GX_BENCH_BLOCK_X = 340.0f;	///< between two blocks of a rank
const float GX_BENCH_BLOCK_Y = 400.0f;	///< between two ranks: the rank behind starts ~115 behind the last row in front
const float GX_BENCH_CELL_MIN = 95.0f;	///< no two cells of the battlefield closer than this

struct GXBenchArmyRow
{
	const char *name;	///< the template
	int count;
	int row;			///< 0 = the block's front .. GX_BENCH_CELL_ROWS - 1
	int col;			///< -1, 0, 1
	bool defence;		///< a base defence (a structure)
};

/// The army of a player whose side (PlayerTemplate Side=) is `side`, and its row count; nullptr and 0 for a side with none.
inline const GXBenchArmyRow *gxBenchArmyFor( const char *side, int *rows )
{
	// The rows: tanks front (row 0), infantry and helicopters (row 1), support and the defences (row 2), artillery (row 3).
#define GX_USA( P, MBT, NMBT, HEAVY, AIR, NAIR ) \
	{ { MBT, NMBT, 0, -1, false }, { HEAVY, 4, 0, 1, false }, { P "AmericaInfantryRanger", 8, 1, -1, false }, \
	  { P "AmericaInfantryMissileDefender", 4, 1, 1, false }, { AIR, NAIR, 1, 0, false }, { P "AmericaTankAvenger", 2, 2, -1, false }, \
	  { P "AmericaPatriotBattery", 2, 2, 0, true }, { P "AmericaVehicleTomahawk", 2, 3, -1, false }, { P "AmericaVehicleTomahawk", 2, 3, 1, false } }
	static const GXBenchArmyRow usa[] = GX_USA( "", "AmericaTankCrusader", 10, "AmericaTankPaladin", "AmericaVehicleComanche", 4 );
	static const GXBenchArmyRow lazr[] = GX_USA( "Lazr_", "Lazr_AmericaTankCrusader", 10, "Lazr_AmericaTankPaladin", "Lazr_AmericaVehicleComanche", 4 );
	static const GXBenchArmyRow supw[] = GX_USA( "SupW_", "SupW_AmericaTankCrusader", 10, "SupW_AmericaTankPaladin", "SupW_AmericaVehicleComanche", 4 );
	// The Air Force general has no Paladin and more air: fewer tanks, a Humvee line and eight Comanches.
	static const GXBenchArmyRow airf[] = GX_USA( "AirF_", "AmericaTankCrusader", 6, "AirF_AmericaVehicleHumvee", "AirF_AmericaVehicleComanche", 8 );
#undef GX_USA
#define GX_PRC( P, ART ) \
	{ { P "ChinaTankBattleMaster", 10, 0, -1, false }, { P "ChinaTankOverlord", 4, 0, 1, false }, { P "ChinaInfantryRedguard", 8, 1, -1, false }, \
	  { P "ChinaInfantryTankHunter", 4, 1, 1, false }, { P "ChinaVehicleHelix", 4, 1, 0, false }, { P "ChinaTankGattling", 2, 2, -1, false }, \
	  { P "ChinaGattlingCannon", 2, 2, 0, true }, { ART "ChinaVehicleInfernoCannon", 2, 3, -1, false }, { ART "ChinaVehicleNukeLauncher", 2, 3, 1, false } }
	static const GXBenchArmyRow prc[] = GX_PRC( "", "" );
	static const GXBenchArmyRow nukeArmy[] = GX_PRC( "Nuke_", "Nuke_" );
#undef GX_PRC
	// The Tank general: the Emperor for the Overlord, the base artillery (his data has no Tank_ version of it).
	static const GXBenchArmyRow tank[] = {
		{ "Tank_ChinaTankBattleMaster", 10, 0, -1, false }, { "Tank_ChinaTankEmperor", 4, 0, 1, false }, { "Tank_ChinaInfantryRedguard", 8, 1, -1, false },
		{ "Tank_ChinaInfantryTankHunter", 4, 1, 1, false }, { "Tank_ChinaVehicleHelix", 4, 1, 0, false }, { "Tank_ChinaTankGattling", 2, 2, -1, false },
		{ "Tank_ChinaGattlingCannon", 2, 2, 0, true }, { "ChinaVehicleInfernoCannon", 2, 3, -1, false }, { "ChinaVehicleNukeLauncher", 2, 3, 1, false } };
	// The Infantry general has no Battlemaster: Gattling and Dragon tanks, Mini-gunners, an assault Troop Crawler and an ECM tank.
	static const GXBenchArmyRow infa[] = {
		{ "Infa_ChinaTankGattling", 8, 0, -1, false }, { "Infa_ChinaTankDragon", 4, 0, 1, false }, { "Infa_ChinaInfantryMiniGunner", 8, 1, -1, false },
		{ "Infa_ChinaInfantryTankHunter", 4, 1, 1, false }, { "Infa_ChinaVehicleHelix", 4, 1, 0, false }, { "Infa_ChinaVehicleTroopCrawler", 2, 2, -1, false },
		{ "Infa_ChinaTankECM", 2, 2, 1, false }, { "Infa_ChinaGattlingCannon", 2, 2, 0, true }, { "Infa_ChinaVehicleInfernoCannon", 2, 3, -1, false },
		{ "Infa_ChinaVehicleNukeLauncher", 2, 3, 1, false } };
#define GX_GLA( P, SUPPORT ) \
	{ { P "GLATankScorpion", 10, 0, -1, false }, { P "GLATankMarauder", 4, 0, 1, false }, { P "GLAVehicleTechnical", 4, 0, 0, false }, \
	  { P "GLAInfantryRebel", 8, 1, -1, false }, { P "GLAInfantryTunnelDefender", 4, 1, 1, false }, { SUPPORT, 2, 2, -1, false }, \
	  { P "GLAStingerSite", 2, 2, 0, true }, { P "GLAVehicleRocketBuggy", 2, 3, -1, false }, { P "GLAVehicleScudLauncher", 2, 3, 1, false } }
	static const GXBenchArmyRow gla[] = GX_GLA( "", "GLAVehicleQuadCannon" );
	static const GXBenchArmyRow chem[] = GX_GLA( "Chem_", "Chem_GLAVehicleToxinTruck" );
	static const GXBenchArmyRow slth[] = GX_GLA( "Slth_", "Slth_GLAVehicleQuadCannon" );
#undef GX_GLA
	// The Demolitions general: terrorists with his rebels and bomb trucks for support - the army that blows itself up.
	static const GXBenchArmyRow demo[] = {
		{ "Demo_GLATankScorpion", 8, 0, -1, false }, { "Demo_GLATankMarauder", 4, 0, 1, false }, { "Demo_GLAVehicleTechnical", 4, 0, 0, false },
		{ "Demo_GLAInfantryRebel", 6, 1, -1, false }, { "Demo_GLAInfantryTunnelDefender", 4, 1, 1, false }, { "Demo_GLAInfantryTerrorist", 4, 1, 0, false },
		{ "Demo_GLAVehicleBombTruck", 2, 2, -1, false }, { "Demo_GLAStingerSite", 2, 2, 0, true }, { "Demo_GLAVehicleRocketBuggy", 2, 3, -1, false },
		{ "Demo_GLAVehicleScudLauncher", 2, 3, 1, false } };

	struct Entry { const char *side; const GXBenchArmyRow *rows; int n; };
#define GX_E( S, A ) { S, A, (int)( sizeof( A ) / sizeof( A[ 0 ] ) ) }
	static const Entry armyBySide[] = {
		GX_E( "America", usa ), GX_E( "AmericaLaserGeneral", lazr ), GX_E( "AmericaSuperWeaponGeneral", supw ), GX_E( "AmericaAirForceGeneral", airf ),
		GX_E( "China", prc ), GX_E( "ChinaTankGeneral", tank ), GX_E( "ChinaInfantryGeneral", infa ), GX_E( "ChinaNukeGeneral", nukeArmy ),
		GX_E( "GLA", gla ), GX_E( "GLAToxinGeneral", chem ), GX_E( "GLADemolitionGeneral", demo ), GX_E( "GLAStealthGeneral", slth ) };
#undef GX_E
	for( size_t i = 0; side != nullptr && i < sizeof( armyBySide ) / sizeof( armyBySide[ 0 ] ); ++i )
		if( strcmp( armyBySide[ i ].side, side ) == 0 )
		{
			*rows = armyBySide[ i ].n;
			return armyBySide[ i ].rows;
		}
	*rows = 0;
	return nullptr;
}

/// Is `name` one of the armies' templates (any faction)?
inline bool gxBenchArmyHas( const char *name )
{
	static const char *const sides[] = { "America", "AmericaLaserGeneral", "AmericaSuperWeaponGeneral", "AmericaAirForceGeneral",
		"China", "ChinaTankGeneral", "ChinaInfantryGeneral", "ChinaNukeGeneral", "GLA", "GLAToxinGeneral", "GLADemolitionGeneral",
		"GLAStealthGeneral" };
	for( size_t s = 0; name != nullptr && s < sizeof( sides ) / sizeof( sides[ 0 ] ); ++s )
	{
		int n = 0;
		const GXBenchArmyRow *rows = gxBenchArmyFor( sides[ s ], &n );
		for( int i = 0; rows != nullptr && i < n; ++i )
			if( strcmp( rows[ i ].name, name ) == 0 )
				return true;
	}
	return false;
}

/// The power a seat of `side` fires at the enemy, or nullptr. Each side's signature strike; paradrops and the ambush are
/// reinforcements that arrive into the fight.
inline const char *gxBenchPowerFor( const char *side )
{
	static const char *const powerBySide[][ 2 ] = {
		{ "America", "SuperweaponA10ThunderboltMissileStrike" }, { "AmericaLaserGeneral", "SuperweaponParadropAmerica" },
		{ "AmericaSuperWeaponGeneral", "SuperweaponDaisyCutter" }, { "AmericaAirForceGeneral", "AirF_SuperweaponCarpetBomb" },
		{ "China", "SuperweaponArtilleryBarrage" }, { "ChinaTankGeneral", "Tank_SuperweaponTankParadrop" },
		{ "ChinaInfantryGeneral", "Infa_SuperweaponInfantryParadrop" }, { "ChinaNukeGeneral", "Nuke_SuperweaponChinaCarpetBomb" },
		{ "GLA", "SuperweaponAnthraxBomb" }, { "GLAToxinGeneral", "SuperweaponAnthraxBomb" },
		{ "GLADemolitionGeneral", "SuperweaponScudStorm" }, { "GLAStealthGeneral", "SuperweaponRebelAmbush" } };
	for( size_t i = 0; side != nullptr && i < sizeof( powerBySide ) / sizeof( powerBySide[ 0 ] ); ++i )
		if( strcmp( powerBySide[ i ][ 0 ], side ) == 0 )
			return powerBySide[ i ][ 1 ];
	return nullptr;
}

/// Where cell (row, col) of the k-th of a side's m blocks sits, as an offset from the battle's centre in world units.
inline void gxBenchArmyCell( int m, int side, int k, int row, int col, float *x, float *y )
{
	if( m < 1 ) m = 1;
	const int ranks = ( m + GX_BENCH_COLS - 1 ) / GX_BENCH_COLS;
	const int across = ( m + ranks - 1 ) / ranks;		// blocks per full rank: the ranks come out even (16 = 6 + 6 + 4, not 6 + 6 + 4 ...)
	const int rank = k / across, c = k % across;
	const int inRank = ( m - rank * across < across ) ? m - rank * across : across;
	// Side-local: u across the front, v toward the enemy; the front rank's row 0 sits half the gap short of the centre.
	const float u = ( (float)c - 0.5f * (float)( inRank - 1 ) ) * GX_BENCH_BLOCK_X + (float)col * GX_BENCH_CELL_X;
	const float v = -0.5f * GX_BENCH_FRONT_GAP - (float)rank * GX_BENCH_BLOCK_Y - (float)row * GX_BENCH_CELL_Y;
	const float s = ( side == 0 ) ? 1.0f : -1.0f;		// side 1: the same, turned round the centre
	// cos and sin of GX_BENCH_FRONT_DEG as exact literals: libm's cosf/sinf may round differently on another platform, and these
	// positions go into the simulation (the rest is + and *, which -ffp-contract=off and /fp:precise keep identical everywhere).
	const float fx = 0.81915204f, fy = 0.57357644f;	// toward the enemy
	*x = s * ( u * fy + v * fx );					// across = (sin a, -cos a)
	*y = s * ( -u * fx + v * fy );
}
