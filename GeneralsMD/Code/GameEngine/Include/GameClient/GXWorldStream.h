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
#include <vector>

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"
#include "Common/UnicodeString.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
static const Bool kFarViewHighDefault = FALSE;		///< GXWorldSettings::farViewHigh: the iPad, the light one
static const Bool kTreesUnlimitedDefault = FALSE;	///< GXWorldSettings::treeMode: the iPad keeps OPTIMIZED
#else
static const Bool kFarViewHighDefault = TRUE;
/// (11/12/2026, the owner: "no trees in the distance") the desktops start with every tree of the window (UNLIMITED)
static const Bool kTreesUnlimitedDefault = TRUE;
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
	/// BATTLE CRATERS (6/12/2026): every shell, rocket and bomb digs a crater into the ground; they add up (the DEV page)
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
	/// SMALL FAR OBJECTS (11/12/2026, the owner: "a way to optimise"): a model whose bounding sphere would cover under ~2 pixels
	/// on the screen is not drawn (W3DScene Visibility_Check) - props, fences and far houses seen from the air; the selected
	/// ones always drawn. The DEV page; ZHE_SMALLCULL=0|1, ZHE_SMALLCULLPX=<pixels of radius> (1.0)
	Bool smallCull;
	/// SATELLITE FIELDS (11/12/2026, the owner: "the satellite picture on the fields, close up the texture"): the fields
	/// coloured by the satellite (the remastered ground's MULT pass, TerrainTex GXGround_Sat*), the field texture's grain
	/// close up. The DEV page; ZHE_SATFIELDS=0|1
	Bool satFields;
	/// POWER LINES (17/12/2026, the owner: "in Dev, power lines on / off"): the pylons and poles of OpenStreetMap's lines,
	/// the concrete street poles and their wires (worldserver chunkgen; off: plain street lamps, no wires). The DEV page;
	/// ZHE_POWERLINES=0|1. Told to the server when a place opens (openBody)
	Bool powerLines;
	/// THE SKIRMISH (12/12/2026, HANDOFF/SKIRMISH.md, GXSkirmish.h): a real skirmish game against the stock AI, the window its
	/// fixed arena: 7 to 31 chunks a side (skirmish.py, TARGET_M). The prototype: ZHE_SKIRMISH=1
	Bool skirmishMode;
	/// (12/12/2026) a skirmish's START AS: the commander's camera, or a vehicle of the player's army played from behind (third
	/// person) or from its eyes (GXUnitView; V switches during the match as well)
	enum { START_COMMANDER = 0, START_THIRD = 1, START_FIRST = 2 };
	Int startView;
	GXWorldSettings() : window(25), spawnMode(SPAWN_FREE_CAMERA), followCamera(TRUE), buildings(TRUE), buildingMode(BUILDINGS_FAR), roads(TRUE),
		trees(TRUE), treeMode(kTreesUnlimitedDefault ? TREES_UNLIMITED : TREES_OPTIMIZED), debugOverlay(FALSE), wireframe(FALSE), worldView(VIEW_REVEALED), darkness(0),
		zombieMode(FALSE), zombieCap(300), keyDriving(TRUE), horizon(TRUE), timeOfDay(2), haze(TRUE), hazeStrength(65), clouds(CLOUDS_FEW),
		traffic(TRUE), ambience(TRUE), zombieDifficulty(Z_NORMAL), zombieAreaMetres(1000), nukeFree(FALSE),
		conquestMode(FALSE), conquestArmy(ARMY_USA), conquestEnemy(ENEMY_GLA), conquestDifficulty(Z_NORMAL),
		conquestStart(START_BASE), conquestRegionKm(15), conquestCounter(TRUE), conquestEnemyCap(200),
		frontLineMode(FALSE), frontLineUnits(400), frontLineBases(3), frontLineExplore(FALSE), battleCraters(TRUE), mapEvents(2),
		farViewHigh(kFarViewHighDefault), nukeStyle(NUKE_SUCTION), smallCull(TRUE), satFields(TRUE), powerLines(TRUE), skirmishMode(FALSE),
			startView(START_COMMANDER) {}
	Bool skirmish() const { return skirmishMode; }
	Bool conquest() const { return conquestMode && !frontLineMode && !skirmishMode; }
	Bool frontLine() const { return frontLineMode && !skirmishMode; }
	/// the window never shifts (the FrontLine's battlefield, the skirmish's arena)
	Bool lockedWindow() const { return skirmishMode || (frontLineMode && !frontLineExplore); }
	/// the ground takes the battle's craters - every mode (6/12/2026, the owner: "craters on/off in DEV, and everywhere"): a
	/// shifting world keeps them with its worked ground (earthSave: a chunk parked and streamed in again has them)
	Bool cratersOn() const { return battleCraters; }
	/// the base map of the conquest's "C" variant: the player's army and the Enemy side (the FrontLine's too: USA)
	Bool mapEventsOn() const { return mapEvents > 0 && !frontLineMode && !skirmishMode && !zombies(); }
	Bool enemyMap() const { return conquest() || frontLine() || mapEventsOn(); }
	/// the base map's army: the conquest's choice; the FrontLine and the free exploration (its events) USA
	Int enemyMapArmy() const { return conquest() && conquestArmy >= 0 && conquestArmy <= 2 ? conquestArmy : 0; }
	Bool zombies() const { return zombieMode && spawnMode == SPAWN_VEHICLE && !conquestMode && !frontLineMode && !skirmishMode; }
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

/// (12/12/2026, protocol 14) A skirmish's arena as the world server described it, before it is opened: the menu's picture
/// and where a base may stand (GXEarthSkirmish.cpp, worldserver/skirmish.py). Points are map units from its corner.
struct GXArenaPoint { Real x, y; };
struct GXArena
{
	Bool valid;
	Int serial;								///< another one with every answer
	GXWorldPlace place;
	Int window, cx0, cy0;			///< chunks a side; its first chunk
	Real side, base, apart;		///< its side, a base's side, how far apart two starts are at least (map units)
	Real movedMetres;					///< its middle from the place
	Int incomplete;						///< chunks that wait for map data
	Int maskSide;
	std::vector<unsigned char> mask;				///< maskSide x maskSide from the south-west: 1 the middle of a base may be there
	std::vector<GXArenaPoint> suggested;		///< starts the server picked
	GXArena() : valid(FALSE), serial(0), window(0), cx0(0), cy0(0), side(0.0f), base(0.0f), apart(0.0f), movedMetres(0.0f), incomplete(0), maskSide(0) {}
	Real cell() const { return maskSide > 0 ? side / maskSide : 1.0f; }
	Bool fits(Real x, Real y) const
	{
		if (maskSide <= 0 || x < 0.0f || y < 0.0f || x >= side || y >= side) return FALSE;
		const Int i = (Int)(x / cell()), j = (Int)(y / cell());
		return i < maskSide && j < maskSide && mask[(size_t)j * maskSide + i] != 0;
	}
};
/// The server's word on the starts the menu sent (checkStarts)
struct GXArenaCheck
{
	Int serial;								///< another one with every answer
	Bool ok;
	Int bad;									///< the start that does not do (from 0), -1 none in particular
	UnicodeString why;
	std::vector<GXArenaPoint> docks;		///< each start's supply dock
	GXArenaCheck() : serial(0), ok(FALSE), bad(-1) {}
};

/// (12/12/2026, HANDOFF/MULTIPLAYER.md) An arena kept for good as one of the player's own maps (GXArenaPack.h): it plays without
/// the world server, from its file.
struct GXPackedArena
{
	AsciiString name;											///< its map's: the folder and the file
	GXWorldPlace place;
	Int window, cx0, cy0;									///< as GXArena's
	std::vector<GXArenaPoint> starts, docks;
	GXPackedArena() : window(0), cx0(0), cy0(0) { place.lat = place.lon = 0.0; }
};

class Image;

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
	virtual Bool canStartNow() const = 0;											///< STATE_OPENING: the middle is in, the rest still prepared
	virtual void startNow() = 0;															///< go in with what is in (STATE_SESSION_READY follows)
	// ---- a skirmish's menu (protocol 14)
	enum ArenaMove { ARENA_STAYS = 0, ARENA_FOR_TWO = 1, ARENA_FOR_ALL = 2 };	///< may it move: no; when not two bases fit; when `want` do not
	virtual Bool arenaKnown() const = 0;														///< the server is new enough
	virtual void askArena( const GXWorldPlace &place, Int window, Int want, ArenaMove move, Bool here, Int cx0, Int cy0 ) = 0;	///< here: its first chunk is cx0, cy0
	virtual Bool arenaBusy() const = 0;															///< asked, not answered
	virtual const GXArena &getArena() const = 0;
	virtual Bool arenaAtServer() const = 0;													///< the server still has it (gone once a match was played): checkStarts may ask
	virtual UnicodeString getArenaStatus() const = 0;								///< what the server does with it, or why it could not
	virtual Image *getArenaImage( Bool zones ) = 0;								///< from above, north up; zones: the ground a base may cover in green
	virtual void checkStarts( const std::vector<GXArenaPoint> &starts ) = 0;
	virtual const GXArenaCheck &getCheck() const = 0;
	virtual void openMatch( const GXWorldPlace &place, Int window, Int cx0, Int cy0, const std::vector<GXArenaPoint> &starts, Int mine ) = 0;	///< as open(), the arena's match; mine: the player's start, -1 any
	virtual void leaveArena() = 0;																	///< the menu is left: the server lets the place go
	// ---- an arena kept as a map of the player's own (protocol 15)
	enum PackState { PACK_NONE, PACK_BUSY, PACK_DONE, PACK_FAILED };
	virtual Bool packKnown() const = 0;															///< the server is new enough
	virtual void packMatch( const GXWorldPlace &place, Int window, Int cx0, Int cy0, const std::vector<GXArenaPoint> &starts ) = 0;	///< as openMatch(): made, and written among the player's maps
	virtual PackState getPackState() const = 0;											///< PACK_DONE: it is in TheMapCache
	virtual UnicodeString getPackStatus() const = 0;								///< what the server does with it, or why it could not
	virtual AsciiString getPackedMap() const = 0;										///< PACK_DONE: its map
	virtual Bool readPackedArena( const AsciiString &mapPath, GXPackedArena *arena ) const = 0;	///< a map's arena; FALSE: it has none
	virtual AsciiString findPackedMap( const AsciiString &name ) const = 0;	///< the map of that name as TheMapCache has it; empty: not there
	virtual Bool checkPackedArena( const AsciiString &mapPath, UnicodeString *why ) const = 0;		///< its whole file is sound
	virtual AsciiString getBaseMapPath() const = 0;						///< the map to start once STATE_SESSION_READY
	virtual void setSettings( const GXWorldSettings &settings ) = 0;	///< before open(); the window size goes to the server
	virtual const GXWorldSettings &getSettings() const = 0;

	// ---- the game
	virtual void onMapLoaded() = 0;														///< GameLogic::startNewGame, just before the load screen ends
	virtual void logicUpdate() = 0;														///< every logic frame
	virtual void onGameEnded() = 0;														///< the game data is being cleared
	virtual Bool isActive() const = 0;												///< a World Exploration game is running
	virtual void drawOverlay() = 0;														///< client frame, after the 2D UI: the debug overlay
	/// GeneralsX @feature ZeroHourEarth 12/12/2026 THE PLAYER'S ROADS (the dozer's ROAD): the surface under window units
	/// (x, y) - 0 none, 1 gravel, 2 asphalt (Locomotor: a ground unit goes faster on it). Only the roads built in this game.
	virtual Int roadSurfaceAt( Real x, Real y ) const { (void)x; (void)y; return 0; }
};

extern GXWorldStreamInterface *TheWorldStream;

/// Device layer: create TheWorldStream if it does not exist yet (called once the terrain visual exists).
void GXWorldStreamInstall();

/// Main menu glue (GXWorldExploreMenu.cpp). MainMenu.cpp calls these; they do nothing without TheWorldStream.
class GameWindow;
void GXWorldExploreMenuInit( GameWindow *parentMainMenu, GameWindow *buttonSinglePlayer );
void GXWorldExploreMenuUpdate();
void GXWorldExploreReopen();																	///< TRAVEL: the screen opens by itself once the main menu is back
// (17/12/2026) SKIRMISH from the world: the locked area's match (GXWorldStream.cpp) played through the EARTH SKIRMISH screen
// (GXEarthSkirmish.cpp), and after it back into the world (GXWorldExploreMenu.cpp)
Int GXEarthSkirmishWindow();																	///< the arena's size set on that screen (chunks a side)
void GXEarthSkirmishFromWorld( const GXWorldPlace &place, Int window, Int cx0, Int cy0, const std::vector<GXArenaPoint> &starts, Int mine, Int ai, Bool lobby );	///< ai: 0 easy, 1 medium, 2 hard; lobby: stay on the screen
void GXWorldExploreReturn( const GXWorldPlace &place );
Bool GXWorldExploreMenuSelected( GameWindow *control );			///< TRUE if `control` was our button and was handled
void GXWorldExploreMenuShutdown();
