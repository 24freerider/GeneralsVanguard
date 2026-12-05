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

// FILE: GXWorldStream.h //////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 13/11/2026 World Exploration: a seamless open world streamed
// from real map data.
//
// HOW IT WORKS
//
//   world server (worldserver/server.py, a companion process on 127.0.0.1)
//       downloads elevation and map tiles while you drive, cuts the world into 160 m chunks and
//       sends them over a local socket.
//   TheWorldStream (this interface; implemented in the device layer, GXWorldStream.cpp)
//       asks for chunks around the player, keeps them in memory, and owns the window.
//   the window
//       the loaded map IS the window: a fixed-size height map (7 x 7 chunks, about 1.1 km) whose
//       content slides. When the centre of attention - the point the camera looks at, or the
//       followed vehicle - leaves the middle chunk the world shifts by one chunk:
//       the height map scrolls, the strip that came in is written from its chunks, and every object,
//       the camera and everything else that has a position moves the opposite way in the same logic
//       frame. Nothing reloads and nothing waits: a chunk that is late shows the edge of its
//       neighbour until it arrives.
//       The big window (17 x 17 chunks and more; 25 x 25 = 4 km, the default) does not move while the
//       camera roams it: it shifts only near its edge, by as many chunks as bring the camera back to
//       its middle. Its town stands only around the camera (GXWorldStream.cpp, THE BIG WINDOW).
//
// The game side talks to this interface only. It is null on a build without the device layer
// (headless tools); every caller checks.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <math.h>

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
static const Bool kFarViewHighDefault = FALSE;		///< GXWorldSettings::farViewHigh: the iPad, the light one
#else
static const Bool kFarViewHighDefault = TRUE;
#endif

/// The World Exploration screen's dev / sandbox settings (sent with the session, applied when the game starts).
struct GXWorldSettings
{
	enum SpawnMode { SPAWN_FREE_CAMERA = 0, SPAWN_VEHICLE = 1 };
	Int window;						///< chunks a side of the streamed window, odd, 3..25 (7 = about 1.1 km, 25 = 4 km)
	Int spawnMode;				///< SpawnMode: RTS / free camera with a scout (default), or the test vehicle
	Bool followCamera;		///< SPAWN_VEHICLE: the camera follows the vehicle and the window moves with it
	Bool buildings;				///< buildingMode != BUILDINGS_OFF
	/// (04/12/2026, the owner: the town vanished past the objects' ring) BUILDINGS_NEAR: the town only round the camera
	/// (game objects); BUILDINGS_FAR: past that, out to the area's edge, its buildings stand as models only (drawn, no
	/// game object behind them: no logic, no pathfinder; nearest first, at most kFarModelsMax)
	enum BuildingMode { BUILDINGS_OFF = 0, BUILDINGS_NEAR = 1, BUILDINGS_FAR = 2 };
	Int buildingMode;
	Bool roads;
	Bool trees;						///< trees and bushes are generated (server side): treeMode != TREES_OFF
	/// TREES_OPTIMIZED: every tree near the camera, a third of them farther out, no bushes there, at most kOptimizedTrees;
	/// TREES_UNLIMITED: every tree of the window (the tree buffer holds 32,000)
	enum TreeMode { TREES_OFF = 0, TREES_OPTIMIZED = 1, TREES_UNLIMITED = 2 };
	Int treeMode;
	Bool debugOverlay;		///< chunk borders, GPS of the camera centre, counts
	Bool wireframe;
	/// the world as the player sees it: all revealed (the old way), all grey (fog: seen only near own units), or
	/// black where never seen and grey where seen before
	enum WorldView { VIEW_REVEALED = 0, VIEW_GREY = 1, VIEW_BLACK = 2 };
	Int worldView;
	Int darkness;					///< 0..100: the scene's lighting from as it is down to a readable dusk (the HUD stays bright)
	Bool zombieMode;			///< SPAWN_VEHICLE only: the zombie run (GXWorldZombies; the base map's "Z" variant)
	Int zombieCap;				///< the zombies alive at once in the whole run, parked ones too (50..3000)
	Bool keyDriving;			///< SPAWN_VEHICLE, camera locked on it: the arrows drive it (racing-game style, with reverse)
	Bool horizon;					///< the land past the window out to ~40 km, coarse (GXHorizon; never in VIEW_BLACK)
	Int timeOfDay;				///< 0: the base map's own; else a TimeOfDay (1 morning, 2 afternoon, 3 evening, 4 night), set at the start
	Bool haze;						///< the air's haze over everything far: the world and the horizon fade into it with distance
	Int hazeStrength;			///< 0..100: how thick (hazeVisibilityMetres)
	/// the cloud deck ~1.75 km up (GXHorizon::setClouds): 0 clear, 1 few, 2 scattered, 3 overcast
	enum Clouds { CLOUDS_CLEAR = 0, CLOUDS_FEW = 1, CLOUDS_SCATTERED = 2, CLOUDS_OVERCAST = 3 };
	Int clouds;
	Bool traffic;					///< civilian cars drive the roads round the camera (needs roads)
	Bool ambience;				///< the sounds of the place round the camera: water, meadow, dogs, owls at night, wind up high
	/// the zombie run: EASY / NORMAL / HARD - the start money, the areas' quota and how soon the harder zombies come
	enum ZombieDifficulty { Z_EASY = 0, Z_NORMAL = 1, Z_HARD = 2 };
	Int zombieDifficulty;
	Int zombieAreaMetres;	///< the zombie run's area side (500 or 1000)
	Bool nukeFree;				///< the zombie run's nuke costs nothing (else kNukePrice)
	/// THE CONQUEST MODE (GXConquest.cpp): the named towns round the start belong to the enemy; take them. RTS camera.
	enum ConquestArmy { ARMY_USA = 0, ARMY_CHINA = 1, ARMY_GLA = 2 };
	enum ConquestEnemy { ENEMY_GLA = 0, ENEMY_CHINA = 1, ENEMY_USA = 2, ENEMY_MIXED = 3 };
	enum ConquestStart { START_BASE = 0, START_SQUAD = 1 };
	Bool conquestMode;
	Int conquestArmy;			///< ConquestArmy: the player's faction (the base map's "C<A|C|G>" variant)
	Int conquestEnemy;		///< ConquestEnemy: whose units hold the towns (MIXED: a town's own pick)
	Int conquestDifficulty;	///< ZombieDifficulty's values: the garrisons' size, the counterattacks' size and pace
	Int conquestStart;		///< ConquestStart: a command centre, a dozer and $5000; or a squad and $2000
	Int conquestRegionKm;	///< the towns within this many km of the start (10, 15, 25)
	Bool conquestCounter;	///< the enemy sends counterattacks on the player's towns
	Int conquestEnemyCap;	///< the enemy's units in the game at once (50..1000)
	/// FRONTLINE (GXFrontLine.cpp, 28/11/2026): two armies (the player's USA, the GLA) pre-placed on two front lines across
	/// the searched place, their bases behind them; both commanded by the game, the player plays one unit (V) or builds.
	/// The battlefield is the window (the AREA, 4 km at least) fixed: it never shifts, the horizon round it;
	/// frontLineExplore: the window streams as always (fewer units)
	Bool frontLineMode;
	Int frontLineUnits;		///< both sides' units at once: 200 / 400 / 700 / 1000
	Int frontLineBases;		///< bases a side, the HQ among them: 2..5
	Bool frontLineExplore;
	/// BATTLE CRATERS (6/12/2026): in a world that does not shift (the FrontLine's battlefield), every shell, rocket and bomb
	/// digs a crater into the ground; they add up
	Bool battleCraters;
	/// EVENTS ON THE MAP (GXMapEvents.h, 4/12/2026): 0 off, 1 rare, 2 normal, 3 frequent - not in the FrontLine nor the zombie
	/// run; the free exploration plays on the base map's "C" variant for them (its Enemy side)
	Int mapEvents;
	/// SATELLITE FROM (6/12/2026, the owner: "the switch of the buildings to the satellite picture up at ~4.4 km"): FALSE
	/// the far view takes over by ~2.6 km (the light one), TRUE by ~4.5 km - the whole detailed window drawn up to there
	/// (frame time: the dearest view of the game; the iPad's default is the light one)
	Bool farViewHigh;
	/// THE NUKE'S LOOK (7/12/2026, the owner's pictures): CLASSIC - the mushroom of skynuke.ini's EARTH_FX_SkyNukeClassic;
	/// SUCTION - EARTH_FX_SkyNukeSuction: a fireball turning to smoke, the smoke round it drawn into a column that rises
	/// and pushes the glowing cap up, the ground glowing under it. No particle limit (ALWAYS_RENDER): the dearer one.
	/// SUCTION by default (8/12/2026, the owner: "suction as the default")
	enum { NUKE_CLASSIC = 0, NUKE_SUCTION = 1 };
	Int nukeStyle;
	GXWorldSettings() : window(25), spawnMode(SPAWN_FREE_CAMERA), followCamera(TRUE), buildings(TRUE), buildingMode(BUILDINGS_FAR), roads(TRUE),
		trees(TRUE), treeMode(TREES_OPTIMIZED), debugOverlay(FALSE), wireframe(FALSE), worldView(VIEW_REVEALED), darkness(0),
		zombieMode(FALSE), zombieCap(300), keyDriving(TRUE), horizon(TRUE), timeOfDay(2), haze(TRUE), hazeStrength(65), clouds(CLOUDS_FEW),
		traffic(TRUE), ambience(TRUE), zombieDifficulty(Z_NORMAL), zombieAreaMetres(1000), nukeFree(FALSE),
		conquestMode(FALSE), conquestArmy(ARMY_USA), conquestEnemy(ENEMY_GLA), conquestDifficulty(Z_NORMAL),
		conquestStart(START_BASE), conquestRegionKm(15), conquestCounter(TRUE), conquestEnemyCap(200),
		frontLineMode(FALSE), frontLineUnits(400), frontLineBases(3), frontLineExplore(FALSE), battleCraters(TRUE), mapEvents(2),
		farViewHigh(kFarViewHighDefault), nukeStyle(NUKE_SUCTION) {}
	Bool conquest() const { return conquestMode && !frontLineMode; }
	Bool frontLine() const { return frontLineMode; }
	/// the window never shifts (the FrontLine's battlefield)
	Bool lockedWindow() const { return frontLineMode && !frontLineExplore; }
	/// the ground takes the battle's craters: a world that does not shift only (a shifting one would have to keep them)
	Bool cratersOn() const { return lockedWindow() && battleCraters; }
	/// the base map of the conquest's "C" variant: the player's army and the Enemy side (the FrontLine's too: USA)
	Bool mapEventsOn() const { return mapEvents > 0 && !frontLineMode && !zombies(); }
	Bool enemyMap() const { return conquest() || frontLineMode || mapEventsOn(); }
	/// the base map's army: the conquest's choice; the FrontLine and the free exploration (its events) USA
	Int enemyMapArmy() const { return conquest() && conquestArmy >= 0 && conquestArmy <= 2 ? conquestArmy : 0; }
	Bool zombies() const { return zombieMode && spawnMode == SPAWN_VEHICLE && !conquestMode && !frontLineMode; }
	/// The distance at which the land is all haze: 150 km at strength 0, 8 km at 100 (even steps on a log scale; the
	/// haze grows linearly with distance up to it, the same on the near world and the horizon)
	Real hazeVisibilityMetres() const
	{
		const Int s = hazeStrength < 0 ? 0 : hazeStrength > 100 ? 100 : hazeStrength;
		return 150000.0f * powf(8.0f / 150.0f, s / 100.0f);
	}
};

struct GXWorldPlace
{
	double lat;
	double lon;
	UnicodeString name;				///< "Poltar, District of Poltar, ..., Slovakia"
	AsciiString kind;					///< town, village, peak, ...
};

class GXWorldStreamInterface
{
public:
	enum State
	{
		STATE_OFFLINE,						///< no world server answers on the local port
		STATE_READY,							///< connected, nothing in flight
		STATE_SEARCHING,					///< a place search is on its way
		STATE_OPENING,						///< a session is being opened / its first window is downloading
		STATE_SESSION_READY,			///< the first window is in memory: the game may start
		STATE_RUNNING							///< a World Exploration game is being played
	};

	virtual ~GXWorldStreamInterface() {}

	// ---- the menu
	virtual void connect() = 0;																///< start (or keep) talking to the world server; never blocks
	virtual State getState() const = 0;
	virtual UnicodeString getStatusText() const = 0;					///< one line for the player: what is happening, or what went wrong
	virtual void search( const UnicodeString &query ) = 0;		///< results arrive later: watch getSearchSerial()
	virtual Int getSearchSerial() const = 0;									///< changes whenever the list of places was replaced
	virtual Int getPlaceCount() const = 0;
	virtual const GXWorldPlace *getPlace( Int index ) const = 0;
	virtual void open( Int placeIndex ) = 0;									///< open a session there; STATE_SESSION_READY follows
	virtual void cancel() = 0;																///< forget the session (the menu was closed)
	virtual Real getOpenProgress() const = 0;									///< 0..1 while STATE_OPENING
	virtual AsciiString getBaseMapPath() const = 0;						///< the map to start once STATE_SESSION_READY
	virtual void setSettings( const GXWorldSettings &settings ) = 0;	///< before open(); the window size goes to the server
	virtual const GXWorldSettings &getSettings() const = 0;

	// ---- the game
	virtual void onMapLoaded() = 0;														///< GameLogic::startNewGame, just before the load screen ends
	virtual void logicUpdate() = 0;														///< every logic frame
	virtual void onGameEnded() = 0;														///< the game data is being cleared
	virtual Bool isActive() const = 0;												///< a World Exploration game is running
	virtual void drawOverlay() = 0;														///< client frame, after the 2D UI: the debug overlay
};

extern GXWorldStreamInterface *TheWorldStream;

/// Device layer: create TheWorldStream if it does not exist yet (called once the terrain visual exists).
void GXWorldStreamInstall();

/// Main menu glue (GXWorldExploreMenu.cpp). MainMenu.cpp calls these; they do nothing without TheWorldStream.
class GameWindow;
void GXWorldExploreMenuInit( GameWindow *parentMainMenu, GameWindow *buttonSinglePlayer );
void GXWorldExploreMenuUpdate();
Bool GXWorldExploreMenuSelected( GameWindow *control );			///< TRUE if `control` was our button and was handled
void GXWorldExploreMenuShutdown();
