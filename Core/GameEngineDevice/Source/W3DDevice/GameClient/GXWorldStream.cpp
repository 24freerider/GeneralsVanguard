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

// FILE: GXWorldStream.cpp ////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 13/11/2026 World Exploration: the streaming window.
// The design is in GameClient/GXWorldStream.h; the wire format is worldserver/server.py's.
//
// THREADS. One network thread only RECEIVES: it reads a frame, inflates a chunk if it is one, and
// queues the message. Everything else - sending, parsing, every touch of the game - happens on the
// game thread, in pump(). A game frame never waits for the network.
//
// COORDINATES. The world server speaks in chunks (cx, cy) of a grid anchored near where the session
// was opened. The window's south-west chunk is (m_winCx, m_winCy); a chunk's corner in the game is
// ((cx - m_winCx) * n * 10, (cy - m_winCy) * n * 10). When the window moves by a chunk, m_winCx
// changes and everything in the game is moved the other way by n * 10 units (shiftWorld).
//
// THE CENTRE. What keeps the window where it is: the point the camera looks at (RTS / free camera,
// the default), or the test vehicle while the camera follows it. Leaving the middle chunk by more
// than a tenth of a chunk shifts the window one chunk that way.
//
// PRELOAD. The window plus kPrefetchRing chunks around it is kept downloaded (the server also reads ahead
// in the direction of travel), and a chunk is parsed and its roads prepared on the network thread when it
// arrives: a shift only places what is ready. What a shift still costs in the game thread is the ground
// itself, the pathfinder (its terrain classes are cached and moved, only the strip is classified again) and
// the radar picture.
//
// ROADS. Every chunk brings its road ribbons, reduced on arrival (prepareChunkLines). The window's roads
// are rebuilt whole into the terrain's road buffer (W3DRoadBuffer::loadStreamRoads) at the start and after
// late chunks (at most four times a second); a shift moves the drawn roads at once and rebuilds them a
// moment later. The buffer links pieces only where their points are exactly equal.
//
// BRIDGES. A road the map data calls a bridge comes as a Roads.ini bridge with its deck height; its pieces
// are joined across chunk edges, cut into straight spans and built as real game bridges (rebuildBridges).
//
// RADAR AND HORIZON. The minimap is drawn enlarged and centred on the camera (Radar::setStreamView), so it
// scrolls instead of jumping a chunk; past the window the sky shows a distant land in the window's colours.
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR	// the interface and the menu are Zero Hour's; this file is listed for both games

#include "GameClient/FXList.h"		// the nuke's look (skyNukeUpdate)
#include "GameClient/GXWorldStream.h"

#include "W3DDevice/GameClient/GXWorldStreamNet.h"
#include "W3DDevice/GameClient/GXHorizon.h"
#if defined(__APPLE__)
#include <TargetConditionals.h>		// TARGET_OS_IPHONE: the iPad's smaller satellite pictures
#endif
#include "W3DDevice/GameClient/GXConquest.h"
#include "W3DDevice/GameClient/GXFrontLine.h"
#include "W3DDevice/GameClient/GXMapEvents.h"
#include "W3DDevice/GameClient/GXTerrainWork.h"
#include "W3DDevice/GameClient/GXUnitLevels.h"
#include "W3DDevice/GameClient/GXUnitView.h"
#include "W3DDevice/GameClient/WorldHeightMap.h"
#include "W3DDevice/GameClient/BaseHeightMap.h"
#include "W3DDevice/GameClient/W3DTreeBuffer.h"	// GX_TREE_MAX_TREES
#include "W3DDevice/Common/W3DRadar.h"		// gxRadarSetStreamPicture: the minimap's picture
#include "Common/GXParallel.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/MapObject.h"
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
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "Common/MessageStream.h"
#include "GameClient/GameFont.h"
#include "GameClient/InGameUI.h"
#include "GameClient/TerrainRoads.h"
#include "GameClient/TerrainVisual.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/Damage.h"
#include "GameLogic/ScriptEngine.h"
#include "Common/FramePacer.h"		// the sky nuke's slow motion (the logic time scale)
#include "GameLogic/Locomotor.h"
#include "GameLogic/Weapon.h"
#include "Common/Money.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/ExperienceTracker.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/CreateModule.h"
#include "GameLogic/Module/NeutronMissileSlowDeathUpdate.h"
#include "GameLogic/Module/SpecialPowerModule.h"	// g_gxSpecialPowerGate: the zombie run's nuke price
#include "GameLogic/Module/SquishCollide.h"		// g_gxNoSquishBy: the traffic squishes nobody
#include "GameLogic/Weapon.h"		// g_gxShellBlast: a tank's shell kills the men
#include "GameLogic/Module/LifetimeUpdate.h"	// g_gxKeepHulk: the FrontLine's wrecks stay
#include "Common/SpecialPower.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/PolygonTrigger.h"
#include "GameLogic/TerrainLogic.h"
// last: it #defines MAX_LINKS, which Waypoint (GameLogic/TerrainLogic.h) has as an enum
#include "W3DDevice/GameClient/W3DRoadBuffer.h"
#include "W3DDevice/GameClient/Module/W3DTreeDraw.h"

#include "Common/GameEngine.h"
#include "Common/GameAudio.h"		// gxAudioAltitude, gxAudioDistantBlast (the sound of height)
#include "Common/AudioEventRTS.h"
#include "W3DDevice/GameClient/W3DWorldSeam.h"	// the sound wave's ripple
#include "GameClient/KeyDefs.h"
#include "W3DDevice/GameClient/W3DShadow.h"

extern Bool gxWorldKeyHeld(Int key);		// GameClient.cpp: from the raw key messages, on every system
extern void gxWorldKeysReleased();

/** World Exploration's own keys, held now - only while the game has the focus (a key let go in another window never
sends its key-up here: all are taken as up when the focus goes). */
bool GXWorldKeyDown(GXWorldKey key)
{
	if (TheGameEngine == nullptr || !TheGameEngine->isActive()) {
		gxWorldKeysReleased();
		return false;
	}
	switch (key) {
	case GXKEY_CTRL: return gxWorldKeyHeld(KEY_LCTRL) || gxWorldKeyHeld(KEY_RCTRL);
	case GXKEY_SHIFT: return gxWorldKeyHeld(KEY_LSHIFT) || gxWorldKeyHeld(KEY_RSHIFT);
	case GXKEY_F9: return gxWorldKeyHeld(KEY_F9);
	case GXKEY_F10: return gxWorldKeyHeld(KEY_F10);
	case GXKEY_PAGE_UP: return gxWorldKeyHeld(KEY_PGUP);
	case GXKEY_PAGE_DOWN: return gxWorldKeyHeld(KEY_PGDN);
	case GXKEY_UP: return gxWorldKeyHeld(KEY_UP);
	case GXKEY_DOWN: return gxWorldKeyHeld(KEY_DOWN);
	case GXKEY_LEFT: return gxWorldKeyHeld(KEY_LEFT);
	case GXKEY_RIGHT: return gxWorldKeyHeld(KEY_RIGHT);
	default: return false;
	}
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern Int (*gxRadarStreamDots)(Coord3D *pos, Bool *always, Int max);	// W3DRadar.cpp: the player's units off its shown part
extern Int (*gxRadarStreamAreas)(Real *rects, Color *colors, Int max);	// W3DRadar.cpp: the zombie run's areas as frames

namespace
{

enum
{
	M_SATELLITE = 15, R_SATELLITE = 113,		// protocol 10: the horizon's satellite picture (worldserver/satellite.py)
	M_GLOBE = 16, R_GLOBE = 114,						// protocol 11: the whole Earth's picture, for the globe (satellite.py)
	M_HELLO = 1, M_SEARCH = 2, M_OPEN = 3, M_CHUNKS = 4, M_POSITION = 5, M_DESTROYED = 6, M_CLOSE = 7, M_FARTERRAIN = 9, M_TOWN = 10, M_REGION = 11,
	R_HELLO_OK = 101, R_PLACES = 102, R_OPENED = 103, R_CHUNK = 104, R_DONE = 105, R_FARTERRAIN = 107, R_TOWN = 108, R_REGION = 109,
	R_REGIONMAP = 110, R_PREBAKE = 111, R_SITES = 112, R_ERROR = 199
};

const int kPort = 47800;
const unsigned int kProtocol = 11;				// 3: the zombie layer flag, POPULATION; 4: FARTERRAIN, the horizon; 5: TOWN; 6: REGION, conquest; 7: REGIONMAP, the district map; 8: its detail; 9: SITES; 10: SATELLITE; 11: GLOBE (worldserver/server.py)
// THE HORIZON (GXHorizon): per level, the grid's step (terrain cells: 32 = 80 m) and samples a side, and how far the
// window's middle may move from the grid's before a new one is asked for (chunks)
// 27/11/2026: level 0 every 16 cells (40 m) on 255 samples (the most a 16-bit index reaches), was 32 on 129
// (27/11/2026, the owner: "to infinity": levels 3 and 4 - past ~650 km the Earth's curve hides all of it)
const Int kHorizonStep[GXHorizon::LEVELS] = { 16, 128, 512, 2048, 8192 };		// 40 m, 320 m, 1.28 km, 5.1 km, 20.5 km
const Int kHorizonSamples[GXHorizon::LEVELS] = { 255, 129, 65, 65, 65 };		// ~5, ~20, ~41, ~164, ~655 km each way
// the satellite picture of each level (protocol 10), px a side: ~5 m, ~20 m, ~80 m, ~320 m, ~1.3 km a pixel (32 + 32 +
// 5 + 5 + 5 MB of textures with their mips); iPad: half a side (a quarter of the memory)
#if defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
const Int kSatelliteSize[GXHorizon::LEVELS] = { 1024, 1024, 512, 512, 512 };
#else
const Int kSatelliteSize[GXHorizon::LEVELS] = { 2048, 2048, 1024, 1024, 1024 };
#endif
const Int kHorizonRecentre[GXHorizon::LEVELS] = { 8, 24, 64, 256, 1024 };
const double kHorizonRetry = 30.0;			// s: an incomplete grid (land cover still coming) or one never answered is asked again
const char *const kVehicle = "AmericaVehicleHumvee";
const char *const kScout = "AmericaVehicleDozer";		// the RTS / free camera mode's unit
const Real kStartCameraHeight = 560.0f;	// world units above the ground (1 unit = 0.25 m at 1:1): driving
const Real kRtsCameraHeight = 900.0f;		// the RTS / free camera's start
const Real kShiftHysteresis = 0.1f;			// of a chunk: the centre must be this far past the middle chunk's edge
const double kRoadDebounce = 0.25;			// s between road rebuilds for late chunks
const double kRoadPreloadMs = 3.0;			// (04/12/2026) a frame's share of making a road graph's draw data
const double kRoadDebounceBurst = 1.0;	// the same while more than 40 of the window's chunks are still to come
const double kTerrainBatch = 0.25;			// s: late chunks' drawn terrain gathered this long (or 6 of them) per rebuild
const double kRadarInterval = 0.25;			// s between radar rebuilds for late chunks (at most 4 a second)
const Real kFreeCameraMaxHeight = 8000.0f;
const Real kWorldMaxCameraHeight = 5400.0f;	// the camera's ceiling in the world: over the district map's 4500 (GXConquestMap; 28/11/2026: 4500 -> 5400)
// 05/12/2026 (the owner: "SATELLITE FROM 4.5 km does nothing, the same height"): past the ceiling the wheel only raises the orbit,
// the near scene stays at the ceiling - with the far view from 3 km (GXHorizon::setFarViewHigh) several notches did nothing. With
// SATELLITE FROM 4.5 KM the game's own camera rises to where the far view is whole (GXHorizon kFarViewFull 18000), the orbit past it
const Real kWorldMaxCameraHeightHigh = 18000.0f;
static Real worldCeiling(const GXWorldSettings &s) { return s.farViewHigh && !s.conquest() ? kWorldMaxCameraHeightHigh : kWorldMaxCameraHeight; }
const Int kMaxBridges = 12;							// the pathfinder has 13 bridge layers (LAYER_GROUND+1 .. LAYER_WALL-1)
const Real kBridgeNearChunks = 5.0f;			// a bridge left out this near the camera (Manhattan, chunks) takes a place in the set
// the traffic (TRAFFIC below)
const Int kTrafficCars = 40;
const Real kTrafficSpawnMin = 600.0f, kTrafficSpawnMax = 1600.0f;	// world units from the camera's focus (and out of sight)
const Real kTrafficReach = 3000.0f;				// farther than this from the focus: gone
const Int kTrafficWalkers = 36;						// pedestrians: on footways, paths and the edges of streets
const Real kWalkSpawnMin = 500.0f, kWalkSpawnMax = 1200.0f, kWalkReach = 2200.0f;
const Int kTrafficEvery = 10;							// logic frames between two looks
const UnsignedInt kTrafficStuckFrames = 600;	// 10 s without moving: gone (out of sight) or sent on again
const Real kTrafficJoin = 16.0f;					// two road ends this close meet
const double kShiftRoadDelay = 0.15;		// s after a shift before the roads are rebuilt (they are moved at once)
const Int kPrefetchRing = 2;						// chunks around the window kept downloaded and prepared
const Int kKeepRing = 3;								// chunks farther than this from the window are parked (kept in memory, out of the game)
const size_t kParkedMax = 600;					// parked chunks kept for a way back (~30-60 KB each); the oldest go first
const double kRequestTimeout = 8.0;			// s: a chunk asked for and not come by then is asked for again
const double kIncompleteRetry = 20.0;		// s: a chunk that came incomplete is asked for again this often
const Real kEdgeSlack = 0.5f;						// of a chunk: how far past the shift point the camera may go while the strip is missing
// THE BIG WINDOW (kBigWindow chunks a side and more, 25 = 4 km): the camera roams the window freely; the world shifts
// only when it comes within kEdgeMargin chunks of an edge, then by as many chunks as bring it back to the middle. The
// town's game objects stand only within kObjectRing chunks of the camera (they are taken away past kObjectKeep), the
// roads are drawn within kRoadRing, the game starts once kStartRing chunks around the spawn are in, and the rest of the
// window comes in a few chunks a frame (kLatePerFrame) with the pathfinder rebuilt at most every kPathDelay seconds.
const Int kBigWindow = 17;
const Int kEdgeMargin = 3;
const Int kObjectRing = 5;
const Int kObjectKeep = 6;
// (04/12/2026, the owner: "the vanishing buildings at the edges spoil the game") FAR MODELS: past the objects' ring, out to
// the window's edge, a building stands as its model only - a client drawable, no game object (no logic, no pathfinder,
// no shadow), nearest chunks first. Every drawable is updated each frame, so they are capped; made kFarPerFrame a frame
// (or kFarBudgetMs). Its real object replaces it when the ring comes (createQueued), the model comes back when it goes.
const Int kFarModelsMax = 9000;
const Int kFarPerFrame = 48;
const double kFarBudgetMs = 1.5;
// (04/12/2026, the owner: "the border is too sharp") a far model sinks into the ground over the window's last
// kFarSinkChunks: there the ground runs into the horizon (GXHorizon's edge band), and buildings at full height out to the
// very edge drew a hard line across the land. Gone wholly a little before the edge; a model has no logic, so this is free
const Real kFarSinkChunks = 2.5f;
const Int kRoadRing = 7;
// ZeroHourEarth 4/12/2026: the roads are laid again round the camera once it went this many chunks from where they were
// last laid round it, not at every chunk it enters (a city's roads: 85-165 ms each time); 4 of the ring's 7 stay ahead
const Int kRoadMoveChunks = 3;
const Int kStartRing = 4;
const Int kLatePerFrame = 6;
const Int kTerrainSlice = 192;						// cells across a slice of a shift's strip of drawn ground (terrainChanged)
const Int64 kTerrainSliceArea = 300000;		// a rectangle of more cells than this goes in slices
const double kPathDelay = 0.5;
// SMOOTHNESS (20/11/2026): what comes while the game runs is placed in slices of a frame - late chunks are written in
// until kApplyBudgetMs of the frame is spent (one at least, kLatePerFrame at most), the town's objects are created until
// kCreateBudgetMs; the drawn terrain and the pathfinder are mended for those chunks only, and the road pieces are made
// on a worker thread
const double kApplyBudgetMs = 2.5;
const double kCreateBudgetMs = 2.0;
// ZeroHourEarth 28/11/2026 (a jet in the unit view outran the window): the next strip is asked for this many seconds of
// travel before the shift point, and the town's objects stand round a point this many seconds ahead (at most
// kObjectLeadMax chunks) of a centre that goes faster than kObjectLeadSpeed chunks a second - in place before it is there
const Real kStripLeadSeconds = 14.0f;
const Real kObjectLeadSeconds = 12.0f;
const Int kObjectLeadMax = 3;
const Real kObjectLeadSpeed = 0.12f;		// the unit view's Raptor: ~94 units a second, 0.15 chunk (measured 28/11/2026)
// ZeroHourEarth 27/11/2026: 25 -> 51 (8 km). 41 (6.4 km) and 51 need the pathfinder's 24-bit zones (AIPathfind.h);
// a shift there costs about 2.7x / 4x the 4 km window's
const Int kMaxWindow = 51;
// THE FRONTLINE (4/12/2026, the owner): the real world's chunks round the battlefield on each side (4: ~640 m; the 4 km
// battlefield's window 25 -> 33 chunks, 1.74 x the chunks to load and draw)
const Int kFrontMargin = 4;
// a jump (the district map's click) moves the window once the chunks within this many of its new middle are in
const Int kJumpRing = 4;
// the zombie run: a shift of 6 chunks (~1 km), and none while more than kZombieFightCount zombies are within
// kZombieFightRadius of the camera (unless it is at the window's very edge)
const Int kZombieShiftStep = 6;
const Real kZombieFightRadius = 1000.0f;		// 250 m
const Int kZombieFightCount = 3;
const Real kZombieTownSquare = 1000.0f;		// the zombie run asks the server the town of each 250 m square (ZOMBIE TOWNS)
// the dozer's nuke (worldserver/skynuke.ini; 28/11/2026)
const char *const kSkyNukeBomb = "EARTH_SkyNuke";				// its rocket
const Real kSkyNukeBlastFloor = 1500.0f;	// a blast reaching this far is the sky nuke's (the Humvee's: 630)
const Int kSlowMotionFactor = 4;				// the slow motion as it lands: the game this many times slower
const double kSlowMotionSeconds = 3.0;	// real seconds of it
const double kSlowMotionEase = 0.8;		// its last seconds eased back to full speed
const Int kNukePrice = 2000;						// the zombie run's nuke, a launch (GXWorldSettings::nukeFree: nothing)

enum { KIND_BUILDING = 0, KIND_TREE = 1, KIND_PROP = 2 };
enum { OBJECT_FLAG_DESTROYED = 1 };
enum { ROAD_FLAG_BRIDGE = 1 };
enum { WATER_FLAG_RIVER = 1, WATER_FLAG_FORD = 2 };
enum { LAYER_BUILDINGS = 1, LAYER_ROADS = 2, LAYER_TREES = 4, LAYER_ZOMBIES = 8, LAYER_CONQUEST = 16 };	// 8: the zombie base map (protocol 3); 16: the conquest one, its army in bits 5-6 (protocol 6)

void wsLog(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	fputs("[WORLD] ", stderr);
	vfprintf(stderr, format, args);
	fputc('\n', stderr);
	fflush(stderr);
	va_end(args);
}

double wsNow()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------------------------- bytes
struct Writer
{
	std::string b;
	template <typename T> void put(T v) { b.append((const char *)&v, sizeof(T)); }
	void str(const std::string &s)
	{
		const unsigned short n = (unsigned short)(s.size() > 65000 ? 65000 : s.size());
		put(n);
		b.append(s.data(), n);
	}
};

struct Reader
{
	const unsigned char *p, *end;
	bool ok;
	Reader(const std::string &s) : p((const unsigned char *)s.data()), end((const unsigned char *)s.data() + s.size()), ok(true) {}
	template <typename T> T get()
	{
		T v = T();
		if ((size_t)(end - p) < sizeof(T)) { ok = false; p = end; return v; }
		memcpy(&v, p, sizeof(T));
		p += sizeof(T);
		return v;
	}
	std::string str()
	{
		const unsigned short n = get<unsigned short>();
		if ((size_t)(end - p) < n) { ok = false; p = end; return std::string(); }
		std::string s((const char *)p, n);
		p += n;
		return s;
	}
	const unsigned char *raw(size_t n)
	{
		if ((size_t)(end - p) < n) { ok = false; p = end; return nullptr; }
		const unsigned char *r = p;
		p += n;
		return r;
	}
};

struct Chunk;

struct Message
{
	unsigned short type;
	unsigned int rid;
	std::string body;
	Chunk *chunk = nullptr;		///< R_CHUNK: parsed (and its roads prepared) on the network thread
};

// ---------------------------------------------------------------------------------------------- chunks
struct ChunkKey
{
	Int cx, cy;
	bool operator<(const ChunkKey &o) const { return cy != o.cy ? cy < o.cy : cx < o.cx; }
};

struct ChunkObject
{
	unsigned short tmpl;
	unsigned char kind, flags;
	Real x, y, z, angle, scale;
	unsigned long long id;
	ObjectID created;				///< the game object while it exists, else INVALID_ID
	DrawableID model;					///< (04/12/2026) its model only, past the objects' ring (BUILDINGS_FAR), else INVALID_DRAWABLE_ID
};

/// One road of a chunk, ready to draw: its centre line reduced to the points that matter (ends, junctions inside the
/// chunk, bends), chunk-relative world units. A bridge keeps its deck height in z; its type is a Roads.ini bridge.
struct ChunkLine
{
	unsigned short tmpl;
	unsigned char flags;
	Real width = 0.0f;				///< a bridge's deck width (world units), as the real one is
	std::vector<Real> xyz;		///< x0 y0 z0 x1 y1 z1 ...
	Int points() const { return (Int)(xyz.size() / 3); }
};

/// One rectangle of water surface (worldserver/chunkgen.py _water): chunk-relative world units, the level in world z.
struct ChunkWater
{
	Real x0, y0, x1, y1, z;
	UnsignedByte flags;		///< WATER_FLAG_FORD: drawn, but not water to the game's rules (a brook units cross)
	Real px[4], py[4];		///< a brook's piece: its own four corners down the stream (x0..y1 are their bounds)
};

struct Chunk
{
	Int cx, cy, n;
	std::vector<std::string> strings;
	std::vector<ChunkWater> water;
	std::vector<Real> heights;					///< n * n world z, rows south to north
	std::vector<UnsignedByte> ground;		///< n * n ground classes
	std::vector<ChunkLine> lines;
	std::vector<ChunkObject> objects;
	Bool applied;												///< its ground is in the window, at the window's current place
	Bool populated;											///< its objects were queued / created
	UnsignedInt parkedAt;								///< when it was parked (a serial), for dropping the oldest
	Bool incomplete;										///< the server lacked some map data (asked again: retryIncomplete)
	double askedAt;											///< when it came, or was last asked for again
	size_t cratersGroundDone = 0;				///< (of them, those in its ground: a nuke's dirt waits for its black mark, craterGroundDue)
	size_t cratersDone = 0;							///< the nuke craters (m_craters) already dug into its heights and ground
	Bool earthDone = FALSE;							///< the earthworks' saved ground (m_earthEdits) put back into it
	Bool farModels = FALSE;							///< its buildings' models (far past the objects' ring) are queued or stand
	Chunk() :cx(0), cy(0), n(0), applied(FALSE), populated(FALSE), parkedAt(0), incomplete(FALSE), askedAt(0.0) {}
};

/// A road as it comes: the centre of every ribbon point and its height.
struct RawRoad
{
	unsigned short tmpl;
	unsigned char flags;
	Real width;					///< world units (a bridge's is the real deck's)
	std::vector<Real> xyz;
};
void prepareChunkLines(Chunk *c, const std::vector<RawRoad> &raw);

/// worldserver/chunkgen.py's payload. Runs on the network thread: nothing here touches the game.
Chunk *parseChunk(const std::string &payload)
{
	Reader r(payload);
	if (r.get<unsigned int>() != 0x4B435847u) return nullptr;	// 'GXCK'
	const unsigned short version = r.get<unsigned short>();
	const unsigned short flags = r.get<unsigned short>();	// 1: incomplete (a map tile, or the pitches, not there yet)
	Chunk *c = new Chunk;
	c->incomplete = (flags & 1) != 0;
	c->cx = r.get<int>();
	c->cy = r.get<int>();
	c->n = r.get<unsigned short>();
	r.get<unsigned short>();
	if (version != 1 || c->n < 8 || c->n > 256) { delete c; return nullptr; }
	const unsigned int numStrings = r.get<unsigned int>();
	if (numStrings > 4096) { delete c; return nullptr; }
	for (unsigned int i = 0; i < numStrings && r.ok; ++i) c->strings.push_back(r.str());
	const size_t cells = (size_t)c->n * c->n;
	const unsigned char *h = r.raw(cells * 4);
	const unsigned char *g = r.raw(cells);
	if (!r.ok) { delete c; return nullptr; }
	c->heights.resize(cells);
	memcpy(c->heights.data(), h, cells * 4);
	c->ground.assign(g, g + cells);
	const unsigned int numRoads = r.get<unsigned int>();
	if (numRoads > 100000) { delete c; return nullptr; }
	std::vector<RawRoad> raw;
	raw.reserve(numRoads);
	for (unsigned int i = 0; i < numRoads && r.ok; ++i) {
		RawRoad road;
		road.tmpl = r.get<unsigned short>();
		r.get<unsigned char>();	// rank
		road.flags = r.get<unsigned char>();
		road.width = r.get<float>();	// roads: the game's Roads.ini width is what is drawn; bridges: their own
		const unsigned int points = r.get<unsigned int>();
		if (points > 100000) { r.ok = false; break; }
		const unsigned char *pts = r.raw((size_t)points * 28);
		if (pts == nullptr) break;
		road.xyz.resize((size_t)points * 3);
		for (unsigned int k = 0; k < points; ++k) {
			float rec[7];	// lx ly lz rx ry rz s
			memcpy(rec, pts + (size_t)k * 28, sizeof(rec));
			road.xyz[3 * k] = 0.5f * (rec[0] + rec[3]);
			road.xyz[3 * k + 1] = 0.5f * (rec[1] + rec[4]);
			road.xyz[3 * k + 2] = 0.5f * (rec[2] + rec[5]);
		}
		if (points >= 2 && road.tmpl < c->strings.size()) raw.push_back(road);
	}
	if (r.ok) prepareChunkLines(c, raw);
	const unsigned int numObjects = r.get<unsigned int>();
	if (!r.ok || numObjects > 200000) { delete c; return nullptr; }
	c->objects.reserve(numObjects);
	for (unsigned int i = 0; i < numObjects && r.ok; ++i) {
		ChunkObject o;
		o.tmpl = r.get<unsigned short>();
		o.kind = r.get<unsigned char>();
		o.flags = r.get<unsigned char>();
		o.x = r.get<float>(); o.y = r.get<float>(); o.z = r.get<float>();
		o.angle = r.get<float>(); o.scale = r.get<float>();
		o.id = r.get<unsigned long long>();
		o.created = INVALID_ID;
		o.model = INVALID_DRAWABLE_ID;
		if (r.ok && o.tmpl < c->strings.size()) c->objects.push_back(o);
	}
	if (!r.ok) { delete c; return nullptr; }
	// water: rectangles (any polygon is taken by its bounds)
	const unsigned int numWater = r.get<unsigned int>();
	if (!r.ok || numWater > 10000) return c;		// an old payload without water is still a chunk
	for (unsigned int i = 0; i < numWater && r.ok; ++i) {
		ChunkWater w;
		w.z = r.get<float>();
		w.flags = r.get<unsigned char>();
		r.raw(3);
		const unsigned int points = r.get<unsigned int>();
		if (points > 100000) break;
		const unsigned char *pts = r.raw((size_t)points * 8);
		if (pts == nullptr || points < 3) continue;
		for (unsigned int k = 0; k < points; ++k) {
			float xy[2];
			memcpy(xy, pts + (size_t)k * 8, sizeof(xy));
			if (k < 4) { w.px[k] = xy[0]; w.py[k] = xy[1]; }
			if (k == 0 || xy[0] < w.x0) w.x0 = xy[0];
			if (k == 0 || xy[0] > w.x1) w.x1 = xy[0];
			if (k == 0 || xy[1] < w.y0) w.y0 = xy[1];
			if (k == 0 || xy[1] > w.y1) w.y1 = xy[1];
		}
		if (w.x1 - w.x0 >= 1.0f && w.y1 - w.y0 >= 1.0f) c->water.push_back(w);
	}
	return c;
}

// ---------------------------------------------------------------------------------------------- road lines
/** Points closer than kWeld units are one point: the same junction reached by two roads, or a road leaving one chunk
and entering the next, comes out of the server a hair apart (each ribbon has its own rounding). */
class PointWelder
{
public:
	static constexpr Real kCell = 2.0f;
	static constexpr Real kWeld = 1.0f;
	std::vector<Real> x, y;
	Int add(Real px, Real py)
	{
		const Int ix = (Int)floorf(px / kCell), iy = (Int)floorf(py / kCell);
		for (Int j = iy - 1; j <= iy + 1; ++j) {
			for (Int i = ix - 1; i <= ix + 1; ++i) {
				std::unordered_map<long long, std::vector<Int> >::const_iterator it = m_cells.find(key(i, j));
				if (it == m_cells.end()) continue;
				for (size_t k = 0; k < it->second.size(); ++k) {
					const Int id = it->second[k];
					const Real dx = x[id] - px, dy = y[id] - py;
					if (dx * dx + dy * dy <= kWeld * kWeld) return id;
				}
			}
		}
		const Int id = (Int)x.size();
		x.push_back(px);
		y.push_back(py);
		m_cells[key(ix, iy)].push_back(id);
		return id;
	}
private:
	static long long key(Int i, Int j) { return ((long long)i << 32) ^ (unsigned int)j; }
	std::unordered_map<long long, std::vector<Int> > m_cells;
};

/// Ramer-Douglas-Peucker on ids[a..b] (both kept): marks keep[] for the points that stay. A run is also split where
/// one of its pieces turns more than ~10 degrees off the chord: the road buffer draws a join under ~27 degrees as a
/// smooth mitre, but a sharper one as a fixed tile curve or a hard corner (the "teeth" of a bend reduced too far).
void simplifyRun(const PointWelder &w, const std::vector<Int> &ids, Int a, Int b, Real eps, std::vector<char> &keep)
{
	if (b - a < 2) return;
	static const Real kCosTurn = 0.985f;	// cos 10 degrees
	const Real ax = w.x[ids[a]], ay = w.y[ids[a]], bx = w.x[ids[b]], by = w.y[ids[b]];
	const Real dx = bx - ax, dy = by - ay;
	const Real len = sqrtf(dx * dx + dy * dy);
	Real worst = -1.0f, minCos = 1.0f;
	Int at = -1;
	for (Int i = a + 1; i < b; ++i) {
		const Real px = w.x[ids[i]] - ax, py = w.y[ids[i]] - ay;
		const Real d = len > 1e-4f ? fabsf(px * dy - py * dx) / len : sqrtf(px * px + py * py);
		if (d > worst) { worst = d; at = i; }
	}
	if (len > 1e-4f) {
		for (Int i = a; i < b; ++i) {
			const Real sx = w.x[ids[i + 1]] - w.x[ids[i]], sy = w.y[ids[i + 1]] - w.y[ids[i]];
			const Real sl = sqrtf(sx * sx + sy * sy);
			if (sl > 1e-4f) {
				const Real c = (sx * dx + sy * dy) / (sl * len);
				if (c < minCos) minCos = c;
			}
		}
	}
	if ((worst > eps || minCos < kCosTurn) && at > a) {
		keep[at] = 1;
		simplifyRun(w, ids, a, at, eps, keep);
		simplifyRun(w, ids, at, b, eps, keep);
	}
}

Bool isMinorRoad(const std::string &name)
{
	return name.find("Dirt") != std::string::npos || name.find("Gravel") != std::string::npos ||
		name.find("Sidewalk") != std::string::npos;
}

/** The chunk's roads reduced to what the road buffer needs, once, when the chunk arrives (network thread): points a
hair apart welded, a point two roads share (a junction) or a road's end kept exactly, straight runs cut down to their
bends (RDP, 5 units, 10 for tracks and paths), no piece under 4 units unless a junction asks for it. Doing it per chunk
is exact: a junction lies in one chunk, and both roads that meet there are cut by that chunk's edges; the cut points are
ends, so they are kept. A bridge is reduced harder (its spans are straight bridge models). */
void prepareChunkLines(Chunk *c, const std::vector<RawRoad> &raw)
{
	PointWelder welder;
	std::vector<Real> z;
	struct Line { unsigned short tmpl; unsigned char flags; Real eps, width; std::vector<Int> ids; };
	std::vector<Line> lines;
	for (size_t k = 0; k < raw.size(); ++k) {
		const RawRoad &road = raw[k];
		Line line;
		line.tmpl = road.tmpl;
		line.flags = road.flags;
		line.width = road.width;
		// a bridge keeps its points (its deck rises and falls along them: rebuildBridges cuts its spans)
		line.eps = (road.flags & 1) ? 2.0f : (isMinorRoad(c->strings[road.tmpl]) ? 10.0f : 5.0f);
		const size_t points = road.xyz.size() / 3;
		for (size_t p = 0; p < points; ++p) {
			const Int id = welder.add(road.xyz[3 * p], road.xyz[3 * p + 1]);
			if ((size_t)id >= z.size()) z.resize((size_t)id + 1, road.xyz[3 * p + 2]);
			if (line.ids.empty() || line.ids.back() != id) line.ids.push_back(id);
		}
		if (line.ids.size() >= 2) lines.push_back(line);
	}
	std::vector<Int> uses(welder.x.size(), 0);
	for (size_t l = 0; l < lines.size(); ++l) {
		const std::vector<Int> &ids = lines[l].ids;
		for (size_t i = 0; i < ids.size(); ++i) uses[ids[i]] += (i == 0 || i + 1 == ids.size()) ? 2 : 1;
	}
	for (size_t l = 0; l < lines.size(); ++l) {
		const std::vector<Int> &ids = lines[l].ids;
		const Int count = (Int)ids.size();
		std::vector<char> keep(count, 0);
		for (Int i = 0; i < count; ++i) keep[i] = (i == 0 || i == count - 1 || uses[ids[i]] >= 2) ? 1 : 0;
		const std::vector<char> pinned(keep);
		Int start = 0;
		for (Int i = 1; i < count; ++i) {
			if (pinned[i]) {
				simplifyRun(welder, ids, start, i, lines[l].eps, keep);
				start = i;
			}
		}
		ChunkLine out;
		out.tmpl = lines[l].tmpl;
		out.flags = lines[l].flags;
		out.width = lines[l].width;
		Int prev = 0;
		out.xyz.push_back(welder.x[ids[0]]); out.xyz.push_back(welder.y[ids[0]]); out.xyz.push_back(z[ids[0]]);
		for (Int i = 1; i < count; ++i) {
			if (!keep[i]) continue;
			const Real dx = welder.x[ids[i]] - welder.x[ids[prev]], dy = welder.y[ids[i]] - welder.y[ids[prev]];
			if (!pinned[i] && dx * dx + dy * dy < 16.0f) continue;
			out.xyz.push_back(welder.x[ids[i]]); out.xyz.push_back(welder.y[ids[i]]); out.xyz.push_back(z[ids[i]]);
			prev = i;
		}
		if (out.points() >= 2) c->lines.push_back(out);
	}
}

// ---------------------------------------------------------------------------------------------- roads on a worker
/** What the window's road buffer is built from, copied out of the chunks on the game thread (their road types looked up
there too), so the worker that welds and cuts it touches nothing of the game and no chunk that may go meanwhile. */
struct RoadJob
{
	unsigned int serial = 0;			///< GXWorldStream::m_roadSerial when it was made: an older result is thrown away
	unsigned int epoch = 0;				///< GXWorldStream::m_roadEpoch (the window as it is): past a shift it is no use
	std::vector<Real> holes;			///< x y r per nuke crater, window units
	std::unordered_set<long long> cut;	///< (6/12/2026) the window's cells the earthworks dug or heaped: no road on them (cutKey)
	struct Line { TerrainRoadType *type; Real ox, oy; std::vector<Real> xyz; };
	std::vector<Line> lines;
	std::vector<Int> typeIds;			///< (04/12/2026) the road buffer's type ids: the worker makes the graph too
	Int iniMaxRoadSegments = 0;
};

struct RoadResult
{
	unsigned int serial = 0;
	unsigned int epoch = 0;
	std::vector<W3DRoadStreamSegment> segments;
	W3DRoadBuffer *graph = nullptr;		///< (04/12/2026) their graph, made on the worker (W3DRoadBuffer::makeStreamGraph)
	double ms = 0.0;							///< the worker's time on it
	~RoadResult() { delete graph; }
};

/** The road pieces of a job: the points where a road leaves one chunk and enters the next are welded into one (the
buffer links pieces by equal points), and a road is cut where it enters a crater and goes on past it. Runs on the road
worker (or on the game thread at the start of the world): only the job's own data. */
static long long cutKey(Int i, Int j) { return ((long long)i << 32) ^ (long long)(unsigned int)j; }
static Int floorDiv(Int a, Int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

void buildRoadSegments(const RoadJob &job, std::vector<W3DRoadStreamSegment> &segments)
{
	PointWelder welder;
	const std::vector<Real> &holes = job.holes;
	auto addSegment = [&](Real x1, Real y1, Real x2, Real y2, TerrainRoadType *type) {
		// the parts of x1,y1 -> x2,y2 outside every crater (t along it, 0..1)
		std::vector<std::pair<Real, Real> > keep(1, std::make_pair(0.0f, 1.0f));
		const Real dx = x2 - x1, dy = y2 - y1, len2 = dx * dx + dy * dy;
		// (29/11/2026, the owner: a long thin wall across the fields and a ramp off the battlefield's edge - a road piece
		// km long, straight through the air from one end's ground to the other's. A line's pieces are within a chunk or
		// two; a longer one joins two points that are not neighbours: not drawn, and said)
		if (len2 > 1500.0f * 1500.0f) {
			static Int s_said = 0;
			if (s_said++ < 12)
				fprintf(stderr, "[WORLD] roads: a piece %.0f long left out: %.0f,%.0f -> %.0f,%.0f (%s)\n", sqrtf(len2), x1, y1, x2, y2,
					type != nullptr ? type->getName().str() : "?");
			return;
		}
		for (size_t h = 0; h + 2 < holes.size() && len2 > 0.0f; h += 3) {
			const Real fx = x1 - holes[h], fy = y1 - holes[h + 1], r = holes[h + 2];
			const Real b = fx * dx + fy * dy, c = fx * fx + fy * fy - r * r, disc = b * b - len2 * c;
			if (disc <= 0.0f) continue;
			const Real s = sqrtf(disc), t0 = (-b - s) / len2, t1 = (-b + s) / len2;
			if (t1 <= 0.0f || t0 >= 1.0f) continue;
			std::vector<std::pair<Real, Real> > next;
			for (size_t q = 0; q < keep.size(); ++q) {
				if (keep[q].first < t0) next.push_back(std::make_pair(keep[q].first, keep[q].second < t0 ? keep[q].second : t0));
				if (keep[q].second > t1) next.push_back(std::make_pair(keep[q].first > t1 ? keep[q].first : t1, keep[q].second));
			}
			keep.swap(next);
		}
		// (6/12/2026, the owner: "let it destroy the roads and paths") where the earthworks changed the ground the road is
		// gone: each kept part walked in steps of a quarter cell, the runs over worked cells taken out
		if (!job.cut.empty() && len2 > 0.0f) {
			const Real len = sqrtf(len2), step = MAP_XY_FACTOR * 0.25f;
			std::vector<std::pair<Real, Real> > next;
			for (size_t q = 0; q < keep.size(); ++q) {
				const Real a = keep[q].first, b = keep[q].second;
				const Int n = (Int)ceilf((b - a) * len / step);
				Real runStart = -1.0f;
				for (Int k = 0; k <= n; ++k) {
					const Real t = n > 0 ? a + (b - a) * (Real)k / (Real)n : a;
					const Real px = x1 + dx * t, py = y1 + dy * t;
					const Bool gone = job.cut.count(cutKey((Int)floorf(px / MAP_XY_FACTOR + 0.5f), (Int)floorf(py / MAP_XY_FACTOR + 0.5f))) != 0;
					if (!gone && runStart < 0.0f) runStart = t;
					if (gone && runStart >= 0.0f) { next.push_back(std::make_pair(runStart, t)); runStart = -1.0f; }
				}
				if (runStart >= 0.0f) next.push_back(std::make_pair(runStart, b));
			}
			keep.swap(next);
		}
		for (size_t q = 0; q < keep.size(); ++q) {
			if ((keep[q].second - keep[q].first) * (keep[q].second - keep[q].first) * len2 < 1.0f) continue;
			W3DRoadStreamSegment s;
			s.x1 = x1 + dx * keep[q].first; s.y1 = y1 + dy * keep[q].first;
			s.x2 = x1 + dx * keep[q].second; s.y2 = y1 + dy * keep[q].second;
			s.type = type;
			segments.push_back(s);
		}
	};
	for (size_t k = 0; k < job.lines.size(); ++k) {
		const RoadJob::Line &line = job.lines[k];
		const Int points = (Int)(line.xyz.size() / 3);
		if (points < 2) continue;
		Int prev = welder.add(line.ox + line.xyz[0], line.oy + line.xyz[1]);
		for (Int p = 1; p < points; ++p) {
			const Int id = welder.add(line.ox + line.xyz[3 * p], line.oy + line.xyz[3 * p + 1]);
			if (id == prev) continue;
			addSegment(welder.x[prev], welder.y[prev], welder.x[id], welder.y[id], line.type);
			prev = id;
		}
	}
}

} // namespace

// ================================================================================================
class GXWorldStream : public GXWorldStreamInterface, public GXConquestHost, public GXFrontLineHost, public GXTerrainHost
{
public:
	GXWorldStream();
	virtual ~GXWorldStream() override;

	virtual void connect() override;
	virtual State getState() const override { const_cast<GXWorldStream *>(this)->pump(); return m_state; }
	virtual UnicodeString getStatusText() const override { return m_status; }
	virtual void search(const UnicodeString &query) override;
	virtual Int getSearchSerial() const override { return m_searchSerial; }
	virtual Int getPlaceCount() const override { return (Int)m_places.size(); }
	virtual const GXWorldPlace *getPlace(Int index) const override { return (index >= 0 && index < (Int)m_places.size()) ? &m_places[index] : nullptr; }
	virtual void open(Int placeIndex) override;
	virtual void cancel() override;
	virtual Real getOpenProgress() const override;
	virtual AsciiString getBaseMapPath() const override;
	virtual void setSettings(const GXWorldSettings &settings) override;
	virtual const GXWorldSettings &getSettings() const override { return m_settings; }

	virtual void onMapLoaded() override;
	virtual void logicUpdate() override;
	void logicUpdateBody();
	virtual void onGameEnded() override;
	virtual Bool isActive() const override { return m_active; }
	virtual void drawOverlay() override;

private:
	// ---- network
	void threadMain();
	unsigned int sendMessage(unsigned short type, const std::string &body);
	void pump();
	void handle(const Message &m);
	void setStatus(const wchar_t *text) { m_status = UnicodeString(text); }

	// ---- session and window
	void requestBlock(Int cx0, Int cy0, Int nx, Int ny);
	void requestAround(Int ring);
	Bool inWindow(Int cx, Int cy) const { return cx >= m_winCx && cx < m_winCx + m_window && cy >= m_winCy && cy < m_winCy + m_window; }
	Int windowChunksPresent() const;
	void dropChunks();
	Bool haveChunk(const ChunkKey &key);			///< in memory (a parked chunk is taken back)
	void retryIncomplete();										///< ask again for the chunks that came incomplete
	void replaceChunk(Chunk *old, Chunk *fresh);	///< the full version of a chunk takes its place
	double m_lastRetry = 0.0;
	Bool wanted(const ChunkKey &key, double now);	///< neither here nor parked nor asked for recently
	void parkChunk(Chunk *c);
	Bool stripReady(Int dcx, Int dcy);				///< every chunk a shift by (dcx, dcy) brings in is in memory (asks for the rest)
	Bool jumpCentreReady(Int dcx, Int dcy);				///< the middle kJumpRing chunks of the window a jump by (dcx, dcy) brings are in
	double m_jumpAskedAt = 0.0;								///< the jump under way was first wanted at (wsNow), 0: none
	void flattenMissing();										///< after a jump: the window's chunks not come yet, flat at the middle's height
	void updateCameraLimit(Bool readyE, Bool readyW, Bool readyN, Bool readyS);
	// ---- the big window (kBigWindow)
	Bool bigWindow() const { return m_window >= kBigWindow; }
	/// the town's objects only round the camera (the big window that moves); the FrontLine's fixed window has all of them
	Bool objectsNearOnly() const { return bigWindow() && !m_settings.lockedWindow(); }
	Bool focusChunk(Int *fx, Int *fy);					///< the window chunk (0..window-1) of the centre of attention
	Int focusDistance(const Chunk *c);					///< chunks from the focus chunk (the larger of the two axes)
	Bool coreReady() const;										///< the chunks the game needs to start are in memory
	void updateObjectRing();									///< the town's objects near the camera in the game, the far ones out
	Int m_focusCx = -1, m_focusCy = -1;				///< the focus chunk the rings were last laid around
	Int m_roadFocusCx = -1000, m_roadFocusCy = -1000;	///< the focus chunk the roads were last laid around (kRoadMoveChunks)
	Int m_ringCx = -1, m_ringCy = -1;					///< the chunk the town's objects were last laid around (ahead on the move)
	void objectRingCentre(Int *rx, Int *ry, Int *lead);	///< that chunk now, and how many chunks ahead of the focus
	Int objectRingDistance(const Chunk *c);		///< chunks from it (the larger of the two axes)
	Bool followingVehicle();									///< the camera is locked on the test vehicle: it, not the camera, is the centre
	/// ZeroHourEarth 28/11/2026: the unit that is the centre - the one played as (GXUnitView), else the followed test
	/// vehicle; nullptr: the camera is. It cannot be held at the window's edge as the camera is.
	Object *followedUnit();
	void checkVehicleSelection();							///< the screen and the simulation agree whether the test vehicle is selected
	void driveWithKeys();											///< the arrows drive the followed Humvee (car-game style)
	Bool m_keyDriving = FALSE;
	Bool m_reversing = FALSE;
	Real m_reverseSpeed = 0.0f;
	Real m_driveSpeed = 0.0f;								///< arrow driving: units per frame along the heading (< 0 reversing)
	UnsignedInt m_turretAimFrame = 0;					///< arrow driving: the turret's target was picked then
	Real m_driveHeading = 0.0f;								///< the heading of the last order's goal
	Int m_driveKeys = 0;											///< the arrows held at the last order (bits)
	UnsignedInt m_driveOrderFrame = 0;
	// ---- the world's look: darkness and the fog (GXWorldSettings::darkness / worldView)
	void applyWorldLook();										///< at the start: the lighting dimmed, the map revealed / fogged / black
	void restoreLighting();										///< at the end: the map's own lighting again
	GlobalData::TerrainLighting m_savedTerrainLight[MAX_GLOBAL_LIGHTS];
	GlobalData::TerrainLighting m_savedObjectLight[MAX_GLOBAL_LIGHTS];
	Bool m_lightSaved = FALSE;
	UnsignedInt m_shroudReapplyAt[2] = { 0, 0 };	///< logic frames after a shift when the black world's fog is laid again

	// ---- the zombie run (GXWorldSettings::zombies; see ZOMBIES below)
	enum ZombieState { Z_ALIVE = 0, Z_PARKED = 1, Z_GONE = 2 };
	struct Zombie
	{
		ObjectID obj;									///< while it is in the game
		unsigned long long house;			///< the house (chunk object id) it came out of
		long long town;								///< the town (m_towns) it belongs to
		std::string tmpl;
		Int state;
		Bool truck;
		UnsignedInt bornFrame;				///< logic frame it came out
		UnsignedInt farSince;					///< parked far from the Humvee since this frame (0: not far)
	};
	struct HouseBudget { Int left; UnsignedInt lastFrame; };
	Bool m_zActive = FALSE;
	Bool m_zOver = FALSE;							///< the Humvee is gone: the run is over
	UnsignedInt m_zStartFrame = 0, m_zNextFrame = 0, m_zLastHunt = 0, m_zLastCount = 0;
	Int m_zPhase = 0, m_zTrucks = 0, m_zKills = 0, m_zMoney = 0, m_zAlive = 0;
	Int m_zNearLeft = 0, m_zNearHouses = 0;	///< zombies left in the houses within kZombieAreaRadius, and those houses
	UnsignedInt m_zRoll = 0;
	UnsignedInt m_zEndFrame = 0;
	std::vector<Zombie> m_zombies;
	std::map<ObjectID, Int> m_zByObject;	///< object -> index in m_zombies
	std::map<unsigned long long, HouseBudget> m_houses;
	std::vector<DisplayString *> m_hudLines;
	void zombieStart();
	void zombieUpdate();
	Bool zombieSpawn(Bool truck);
	void zombieCountNear();
	Int zombiesNear(const Coord3D &at, Real radius);
	void zombieEnd();
	void drawZombieHud();
	Int zombieReward(const std::string &tmpl);
	HouseBudget &houseBudget(unsigned long long id);
	// ---- the run's TOWNS (see ZOMBIE TOWNS below): a town holds as many zombies as it has residents (the world server's
	// population data); every one that dies is gone from it for the rest of the run
	struct Town
	{
		Int quota = 0;					///< its zombies in all (its residents, by the difficulty)
		Int dead = 0;					///< of them dead
		Int alive = 0;					///< of them out now
		Int cells = 0;					///< its 1 km cells
		Bool cleared = FALSE;
		Bool fallback = FALSE;			///< no population data: a guess by the square
		std::wstring name;
		Int left() const { return quota - dead - alive; }
	};
	struct TownSquare { long long town = 0; Int status = 2; UnsignedInt firstAsked = 0, askedAt = 0; };
	std::map<long long, Town> m_towns;					///< town key (its first 1 km cell, row << 32 | col) -> town
	std::map<long long, TownSquare> m_townSquares;	///< absolute kZombieTownSquare square -> its town (status 0: known)
	Int m_zTownsCleared = 0;
	UnsignedInt m_zTownAsk = 0;
	// waves: a wave of m_zWaveSize comes out, then a short break once most of it is dead
	Int m_zWave = 0, m_zWaveSize = 0, m_zWaveLeft = 0;
	UnsignedInt m_zBreakUntil = 0;					///< the break ends at this frame; 0: the wave is still being fought
	UnsignedInt m_zNoticeFrame = 0;				///< the big notice under the HUD shows until this frame
	UnicodeString m_zNotice;
	std::set<std::string> m_zSeen;					///< the kinds met already (the first of a kind is announced)
	long long squareKey(const Coord3D &windowPos) const;
	Town *townAt(const Coord3D &windowPos, long long *key = nullptr);	///< the known town of a point, or null
	void zombieTownsAsk();
	void zombieTownsReply(Reader &r);
	void zombieTownsCheck();
	void zombieTownFallback(long long square);
	void zombieNotice(const UnicodeString &text, Int seconds);
	static Bool nukeGate(Object *owner, const SpecialPowerTemplate *power);	///< g_gxSpecialPowerGate: the nuke's price
	static Bool noSquishBy(const Object *crusher);	///< g_gxNoSquishBy: a traffic car squishes nobody
	static void onDamaged(Object *victim, Object *damager);	///< g_gxOnDamaged: to the FrontLine
	static Bool radarWheel(Int notches);		///< gxRadarWheel: the minimap's zoom
	Real m_radarShown = 12.0f;		///< the minimap's width in chunks (radarWheel)

	// ---- the conquest mode (GXConquest.cpp): this window is its host
	GXConquest m_conquest;
	GXUnitView m_unitView;								///< playing as one unit (V: third / first person)
	virtual Bool conquestToWindow(double ax, double ay, Real inset, Coord3D *out) const override;
	virtual void conquestToAbsolute(const Coord3D &p, double *ax, double *ay) const override;
	virtual Bool conquestGroundReady(double ax, double ay, Real radius) const override;
	virtual unsigned int conquestSend(unsigned short type, const std::string &body) override { return sendMessage(type, body); }
	virtual unsigned int conquestServerProtocol() const override { return m_serverProtocol; }
	virtual void conquestSpawnPoint(double *ax, double *ay) const override { *ax = m_spawnX; *ay = m_spawnY; }
	virtual Int conquestParkedNear(double ax, double ay, Real radius, Int playerIndex, Bool remove) override;
	virtual Int conquestRoadExits(const Coord3D &mid, Real radius, Real *out, Int max) const override;
	virtual void conquestParked(Int playerIndex, std::vector<GXParkedView> &out) const override;
	virtual void conquestParkedMove(Int index, double ax, double ay, Bool hasGoal, double gx, double gy) override;
	virtual void conquestSendFar(Object *obj, double gx, double gy) override;
	virtual void conquestParkedSelect(Int index, Bool selected) override
	{
		if (index >= 0 && index < (Int)m_parkedUnits.size()) m_parkedUnits[(size_t)index].selected = selected;
	}
	virtual void conquestPocket(Int playerIndex, std::vector<GXPocketView> &out) const override;
	virtual void conquestAddParked(Int playerIndex, const char *tmpl, double ax, double ay, Bool hasGoal, double gx, double gy) override;
	virtual void conquestParkedRemove(Int index) override
	{
		if (index < 0 || index >= (Int)m_parkedUnits.size()) return;
		m_parkedUnits[(size_t)index] = m_parkedUnits.back();
		m_parkedUnits.pop_back();
	}
	virtual void conquestHealParked(Int playerIndex, double ax, double ay, Real radius, Real fraction) override;
	virtual void conquestTrafficCars(std::vector<Object *> &out) const override;
	virtual void conquestLog(const char *text) override { wsLog("%s", text); }

	// ---- the FrontLine (GXFrontLine.cpp): this window is its host too
	GXFrontLine m_frontLine;
	GXMapEvents m_mapEvents;		///< the events on the map (GXMapEvents.cpp)
	// ---- the earthworks (GXTerrainWork.cpp): the dozers' levelling and ramps; this window is their host
	GXTerrainWork m_terrainWork;
	const Chunk *terrainChunk(Int cx, Int cy) const;
	virtual void terrainOrigin(Int *i, Int *j) const override { *i = m_winCx * m_n; *j = m_winCy * m_n; }
	virtual Bool terrainRead(Int i0, Int j0, Int w, Int h, Real *out) const override;
	virtual Bool terrainWrite(Int i0, Int j0, Int w, Int h, const Real *z, Bool paths) override;
	virtual void terrainFinish(Int i0, Int j0, Int w, Int h, const unsigned char *mask, Bool roads) override;
	virtual void terrainTreeFelled(Real x, Real y) override;
	// (6/12/2026, the owner: "do everything needed") what the earthworks changed stays for the session: a chunk dropped
	// and streamed in again gets its worked heights and dirt back (applyTerrain), its pushed-over trees stay gone
	struct EarthEdit { std::vector<Real> heights; std::vector<UnsignedByte> ground; size_t craters, cratersGround; };
	std::map<ChunkKey, EarthEdit> m_earthEdits;
	std::map<std::pair<Int, Int>, std::vector<std::pair<double, double> > > m_earthFelled;	///< by 20-unit cell, absolute
	std::set<std::pair<Int, Int> > m_earthCut;		///< the cells they worked, absolute: the roads over them are gone (rebuildRoads)
	void earthSave(const Chunk *c);
	void earthRestore(Chunk *c);
	Bool earthFelledTree(double ax, double ay) const;
	virtual Bool frontSettled() const override;
	virtual Int frontRoadsAcross(const Coord3D &a, const Coord3D &b, Real *out, Int max) const override;
	virtual Int frontClutter(const Coord3D &c, Real radius) const override;
	virtual void frontEarthwork(const Coord3D &mid, Real fx, Real fy, Real halfF, Real halfR, Real berm, Real gate,
		const char *padClass, const std::vector<Real> &lots, const char *lotClass, Real rough) override;
	virtual void frontTrack(const std::vector<Real> &xy, Real width, const char *cls) override;
	virtual void frontRoad(const std::vector<Real> &xy, const char *tmpl) override;
	Int groundClassOf(const char *name) const;
	virtual Real frontWindowSize() const override { return (Real)(m_window - 2 * m_frontMargin) * m_n * MAP_XY_FACTOR; }
	virtual Real frontPlayOrigin() const override { return (Real)m_frontMargin * m_n * MAP_XY_FACTOR; }

	// ---- traffic (GXWorldSettings::traffic): civilian cars driving the window's roads round the camera
	/// a drivable (or, walk: walkable) line of the window (window units); lane: how far right of its middle one keeps
	struct TrafficRoad { std::vector<Real> x, y; Real lane; Bool walk; };
	struct TrafficCar
	{
		ObjectID obj = INVALID_ID;
		Bool walk = FALSE;							///< a pedestrian, on the walkable lines
		Real lane = 0.0f;								///< its own distance right of the line's middle
		Int road = -1, dir = 1;					///< the road it is on now (the last one appended) and its way along it
		Real endX = 0.0f, endY = 0.0f;	///< where its waypoints end now
		Real fromX = 0.0f, fromY = 0.0f;	///< the other end of the road it is on (the road known by its ends: the list is gathered again)
		Coord3D lastPos;
		UnsignedInt lastMoveFrame = 0;
	};
	std::vector<TrafficRoad> m_tRoads;
	std::unordered_map<long long, std::vector<Int> > m_tEnds[2];	///< a road's end points by grid square -> roads (cars, walkers)
	Bool m_tRoadsDirty = TRUE;
	Real m_tRoadsX = 0.0f, m_tRoadsY = 0.0f;		///< the focus the roads were gathered round
	UnsignedInt m_tRoadsFrame = 0, m_tNextFrame = 0, m_tRoll = 0x9E3779B9u;
	std::vector<TrafficCar> m_tCars;
	std::set<std::string> m_tBadTemplates;		///< car types that cannot drive (no AI) in this build
	void trafficUpdate();
	void trafficRoads();
	Bool trafficSpawn(const Coord3D &focus, Bool walk);
	void trafficRoute(const TrafficRoad &road, Int from, Int dir, Real lane, std::vector<Coord3D> &out) const;
	Bool trafficContinue(TrafficCar &car);
	void trafficAfterShift();
	void trafficClear(Bool destroy);				///< FALSE: the game is being torn down (its objects go with it)
	UnsignedInt trafficRand() { m_tRoll = m_tRoll * 1664525u + 1013904223u; return m_tRoll >> 8; }

	// ---- trains (with the traffic): one at a time, moved along the streamed rails by us (TRAINS below)
	struct RailLine { std::vector<Real> x, y, z; Bool bridge; };
	struct TrackPoint { Real x, y, z, s; Bool bridge; };	///< s: the distance along the track from its first point
	std::vector<RailLine> m_rails;
	std::unordered_map<long long, std::vector<Int> > m_railEnds;
	Bool m_railsDirty = TRUE;
	Real m_railsX = 0.0f, m_railsY = 0.0f;
	std::vector<TrackPoint> m_track;					///< the train's way: behind its last car to ahead of its engine
	std::vector<ObjectID> m_trainCars;				///< the engine first
	std::vector<Real> m_trainGaps;						///< each car's distance behind the engine
	Real m_trainHead = 0.0f;									///< the engine's s
	Real m_trainEndX = 0.0f, m_trainEndY = 0.0f, m_trainFromX = 0.0f, m_trainFromY = 0.0f;	///< the last rail line appended
	Bool m_trainTrackEnds = FALSE;						///< no rail goes on from the track's end: the train stops there
	UnsignedInt m_trainNextTry = 0;
	void trainUpdate();
	void trainRails();
	Bool trainSpawn(const Coord3D &focus);
	Bool trainExtend();
	void trainPlace();
	void trainShift(Real dx, Real dy);
	void trainClear(Bool destroy);

	// ---- ambience (GXWorldSettings::ambience): the game's own ambient sound objects, one of each kind, where it fits
	enum { AMB_RIVER, AMB_LAKE, AMB_MEADOW, AMB_DOGS, AMB_OWL, AMB_WIND, AMB_COUNT };
	ObjectID m_ambObj[AMB_COUNT] = {};
	UnsignedInt m_ambNext = 0;
	void ambienceUpdate();
	void ambienceClear(Bool destroy);
	static Int radarDots(Coord3D *pos, Bool *always, Int max);	///< W3DRadar's gxRadarStreamDots
	Int m_selectionMismatch = 0;
	Bool m_driveWasSelected = FALSE;
	ObjectID m_turretTarget = INVALID_ID;
	void selectVehicle(Object *vehicle);
	Bool m_pathsDirty = FALSE;								///< late chunks came: the pathfinder is rebuilt at m_pathsDue
	/// (4/12/2026) set with m_pathsDirty unless only the set of bridges changed: then only the layers and the zones are
	/// done again (Pathfinder::gxRebuildBridgeLayers, ~15 ms instead of 30-45 in a city)
	Bool m_pathsFull = FALSE;
	Bool m_pathsLayersOnly = FALSE;						///< terrainChanged: this rebuild is the bridge layers only
	double m_pathsDue = 0.0;

	// ---- game
	void applyTerrain(Chunk *c, WorldHeightMap *map);
	void terrainChanged(Bool rebuildPaths);
	/// (28/11/2026) a shift's strip of drawn ground, written a slice a logic frame (terrainChanged)
	std::deque<IRegion2D> m_terrainSlices;
	void queueTerrainSlices(const IRegion2D &r);
	void flushTerrainSlices(Int n);
	void rebuildWater();										///< the window's water areas, from its chunks
	void addChunkWater(Chunk *c, std::vector<Int> *boxes);	///< one chunk's water areas, onto the grid and the chain
	void clearWater();
	static PolygonTrigger *waterLookup(Real x, Real y, Bool forLogic);	///< g_gxStreamWaterLookup
	void populate(Chunk *c);
	void depopulate(Chunk *c);
	void createQueued(Int budget, double budgetMs = 0.0);	///< budgetMs > 0: stop once that much time is spent (one at least)
	void makeRuin(Object *obj);					///< a destroyed building made again: dead, drawn as its collapse left it
	void rebuildTrees();									///< the window's trees into the terrain's tree buffer
	void shiftWorld(Int dcx, Int dcy);
	Object *findVehicle();
	Object *spawnUnit(const char *templateName, Real heading);
	Bool focusPoint(Coord3D *pos, Real *heading);
	void rebuildRoads(Bool now = FALSE);		///< now: built here and loaded at once (the world's start), else on the worker
	void collectRoads();								///< the worker's pieces into the road buffer, if they are still the window's
	void roadWorkerMain();
	void stopRoadWorker();
	std::thread m_roadThread;
	std::mutex m_roadLock;							///< m_roadJob, m_roadResult, m_roadQuit
	std::condition_variable m_roadWake;
	RoadJob *m_roadJob = nullptr;				///< waiting for the worker (a newer one replaces it)
	RoadResult *m_roadResult = nullptr;	///< done, not collected yet
	Bool m_roadQuit = FALSE;
	unsigned int m_roadSerial = 0;			///< bumped by every job and every shift: a result made for another window is dropped
	// (04/12/2026) the result whose draw data is being made, a part each frame (kRoadPreloadMs), the old roads drawn until
	// it is all made; dropped by a shift or the world's end (m_roadEpoch), replaced by a newer one
	RoadResult *m_roadPending = nullptr;
	RoadResult *m_roadNext = nullptr;		///< a newer one, waiting for the pending one to be finished
	unsigned int m_roadEpoch = 0;
	// THE HORIZON (GXHorizon): the grid of each level asked for round chunk (m_farCx, m_farCy), its request, its state
	unsigned int m_serverProtocol = 0;
	unsigned int m_farRid[GXHorizon::LEVELS] = {};		///< the request on its way (0: none)
	// the satellite picture of each level's grid (protocol 10): asked for the grid it is for; again later if incomplete
	unsigned int m_satRid[GXHorizon::LEVELS] = {};
	Int m_satCx[GXHorizon::LEVELS] = {}, m_satCy[GXHorizon::LEVELS] = {};
	Bool m_satHave[GXHorizon::LEVELS] = {};				///< a complete picture came for (m_satCx, m_satCy)
	double m_satAskedAt[GXHorizon::LEVELS] = {};
	void askSatellite(Int level, Int ccx, Int ccy);
	// the whole Earth's picture (protocol 11): once a server, again later if it came incomplete
	unsigned int m_globeRid = 0;
	Bool m_globeHave = FALSE;
	double m_globeAskedAt = -1.0e9;
	Bool m_farAsked[GXHorizon::LEVELS] = {};
	Bool m_farComplete[GXHorizon::LEVELS] = {};
	Int m_farCx[GXHorizon::LEVELS] = {}, m_farCy[GXHorizon::LEVELS] = {};
	double m_farAskedAt[GXHorizon::LEVELS] = {};
	GXHorizon::Look m_horizonLook = {};
	UnsignedInt m_hazeRgb = 0x00B4C3D2;					///< the haze's colour for this world's time of day (makeHorizonLook)
	void applyHaze();												///< the scene's fog from the settings (GXHorizon::setHaze)
	Bool horizonWanted() const;							///< the menu's switch, a world not black, a server that knows FARTERRAIN
	void makeHorizonLook(WorldHeightMap *map);	///< the palette (from the game's textures), the map's lights, the haze
	void updateHorizon();										///< the window moved far from a grid (or it is missing / incomplete): ask again
	// the drawn terrain: the cells written since it was last told (applyTerrain), and whether all of it must be rebuilt
	std::vector<IRegion2D> m_terrainCells;
	double m_terrainBatchSince = 0.0;					///< late chunks' drawn terrain waiting since (wsNow), 0: none
	Bool m_terrainAll = FALSE;
	Int m_partialTerrain = 0, m_fullTerrain = 0;	///< counters for the log
	// ZHE_FPSLOG: where the last logic frame's time went (ms), for the [ZHEHITCH] line of a slow frame
	struct FrameCost { double total, pump, late, water, paths, bridges, ring, terrain, roads, trees, radar, create, rest; Int lateChunks; Bool fullPaths; };
	FrameCost m_cost = {};
	FrameCost m_worstCost = {};				///< the slowest logic frame since the last drawn frame
	double m_logicMsSinceDraw = 0.0;		///< all of World Exploration's logic since the last drawn frame
	Int m_logicFramesSinceDraw = 0;
	Bool rebuildBridges(Bool force);
	void refreshRadar();
	// ---- THE MINIMAP (28/11/2026, the owner: "the minimap is shit" - satellite plus roads): the radar's picture made here,
	// kMiniSize a side for the window: the satellite (protocol 10, one picture round the window's middle), the hills'
	// shading, the water, the roads and the buildings over it (gxRadarSetStreamPicture)
	std::vector<unsigned char> m_miniSat;		///< the satellite picture, rows south to north
	Int m_miniSatSize = 0;
	double m_miniSatX0 = 0.0, m_miniSatY0 = 0.0, m_miniSatSpan = 0.0;	///< its box, absolute world units
	unsigned int m_miniSatRid = 0;
	Int m_miniSatCx = 0x7FFFFFFF, m_miniSatCy = 0x7FFFFFFF;	///< the chunk it was asked round
	Bool m_miniSatHave = FALSE;
	double m_miniSatAskedAt = 0.0;
	Bool m_minimapDirty = FALSE;
	double m_minimapAt = 0.0;
	std::map<std::string, Real> m_miniBuildingRadius;		///< a building template's footprint (its geometry's radius)
	void askMinimapSatellite();
	void composeMinimap();
	void setFreeCamera(Bool on);
	void handleKeys();
	void latLonAt(Real x, Real y, double *lat, double *lon) const;

	GXWorldSocket m_socket;
	std::thread m_thread;
	std::mutex m_lock;					///< m_incoming, m_connected, m_helloed
	std::mutex m_sendLock;
	std::deque<Message> m_incoming;
	std::atomic<bool> m_quit;
	std::atomic<bool> m_connected;
	Bool m_threadStarted;
	unsigned int m_nextRid;

	State m_state;
	UnicodeString m_status;
	std::vector<GXWorldPlace> m_places;
	Int m_searchSerial;
	unsigned int m_searchRid, m_openRid;
	GXWorldSettings m_settings;

	// session
	Bool m_hasSession;
	double m_anchorLat, m_anchorLon, m_spawnX, m_spawnY;
	Real m_mpc, m_spawnZ, m_spawnHeading, m_zBase;
	Int m_n, m_window, m_winCx, m_winCy;
	std::vector<std::string> m_groundClasses;
	std::vector<Int> m_classToTexture;
	std::vector<Int> m_texturePriority;		///< per texture class of the base map: soft edges go from higher over lower
	std::string m_placeName;
	GXWorldPlace m_openPlace;

	std::map<ChunkKey, Chunk *> m_chunks;
	std::map<ChunkKey, double> m_requested;		///< asked for at this time, not come yet
	std::map<ChunkKey, Chunk *> m_parked;			///< left behind: kept for the way back, out of the game
	UnsignedInt m_parkSerial = 0;
	Int m_unparked = 0, m_rerequested = 0;		///< counters for the log / overlay
	Bool m_edgeBlocked = FALSE;								///< the camera is held at an edge whose chunks have not come yet
	Bool m_limitSet = FALSE;
	/// THE FRONTLINE (4/12/2026, the owner): chunks of the real world round the battlefield on each side - drawn, out of
	/// bounds (the camera held inside, the ground impassable: Pathfinder::gxSetPlayArea); 0: the battlefield is the window
	Int m_frontMargin = 0;
	// water: one polygon trigger (a water area) per rectangle, and per window chunk the rectangles over it
	struct WaterRect { PolygonTrigger *trigger; Int x0, y0, x1, y1, z; Bool ford; Real qx[4], qy[4]; };
	std::vector<PolygonTrigger *> m_waterTriggers;
	std::vector<std::vector<WaterRect> > m_waterGrid;	///< [slot = (cy - winCy) * window + (cx - winCx)]
	Bool m_waterDirty = FALSE;
	Bool m_waterFull = TRUE;								///< the next rebuildWater makes all of it (a shift, a new world)
	/// (28/11/2026) the full rebuild is only for slid shifts since the last one: the drawn shore slides (gxShiftShoreline)
	/// this many cells and only the new water is scanned. FALSE after a crater or a new world: all of it scanned
	Bool m_waterShiftOnly = FALSE;
	Int m_waterShiftDx = 0, m_waterShiftDy = 0;
	void forgetWaterShift();
	std::vector<ChunkKey> m_waterNew;				///< chunks applied since the last rebuildWater (only theirs is added, if new)
	double m_lastWaterMs = 0.0;
	// units the window left behind: kept here, at their place in the world, until it comes back to them
	struct ParkedUnit
	{
		std::string tmpl;
		Int player;
		double ax, ay;				///< world units from the grid's origin (not the window's)
		Real angle, health;			///< health 0: whole (one put on the map by the conquest, never in the game yet)
		Real maxHealth = 0.0f;
		Int veterancy;
		Bool selected;				///< it was selected: it is again when it comes back (else the player has lost it)
		Bool vehicle;					///< it was the test vehicle (m_vehicleID follows it)
		Int zombie;						///< its record in m_zombies, or -1
		Bool hasGoal;					///< it was on its way: (gx, gy), absolute - sent there again when it comes back
		double gx, gy;
		Real speed;						///< its locomotor's top speed when it was parked, world units a second (0: unknown)
	};
	std::vector<ParkedUnit> m_parkedUnits;
	// THE POCKET (the conquest): the player's buildings the window leaves are not parked (destroyed and made again) but
	// kept alive far off the map, where nothing on it sees them (the engine's OFF_MAP: nothing on the map targets them,
	// they target nothing on it) - so their production, upgrades, power, the general's powers' timers and whoever is
	// inside them go on. A unit they make is put on the district map at its building's real place (parked there, to be
	// picked and sent); the buildings come back to their places with the window. Pocketed supply centres keep the
	// parked gatherers near them hauling, reckoned (pocketUpdate).
	struct PocketEntry { ObjectID id; double ax, ay; Real angle; Int slot; };
	std::vector<PocketEntry> m_pocket;
	static constexpr Real kPocketOrigin = -400000.0f;		///< window units: ~100 km past the window, past the far land too
	static constexpr Real kPocketGuard = -100000.0f;		///< anything further out than this is in the pocket
	static constexpr Real kPocketStep = 900.0f;				///< between two pocketed buildings (room for a factory's door)
	UnsignedInt m_pocketMined = 0;										///< the frame the pocket's reckoned hauling was last paid
	Bool m_pocketToldMining = FALSE;
	Bool pocketWanted(const Object *obj) const;
	void pocketObject(Object *obj);
	void pocketRestore();
	void pocketUpdate();		///< every few frames: the units the pocket made out onto the map; the reckoned hauling
	Coord3D pocketSpot(Int slot) const;
	static Bool inPocket(const Coord3D *p) { return p->x < kPocketGuard || p->y < kPocketGuard; }
	/// restored units whose goal lies past the window: sent on towards it (to the window's edge) after every shift
	struct FarGoal { ObjectID obj; double gx, gy; double ix, iy; };	///< (ix, iy): the edge point it was last sent to, absolute
	std::vector<FarGoal> m_farGoals;
	// NUKE CRATERS: where a nuke went off (world units from the grid's origin), for the rest of the run. Dug into the
	// chunks' own heights and ground (applyTerrain), so a chunk that comes again - from memory or the server - has it too.
	/// markStart (28/11/2026): the frame its blast mark began to spread with the shock wave (the dozer's nuke; 0: drawn whole)
	/// felled (28/11/2026, the owner: the shock wave flattens the forest): how far out its trees have been knocked down
	struct Crater { double ax, ay; Real radius, depth; UnsignedInt markStart = 0; Real felled = 0.0f; UnsignedInt waveStart = 0;
		Real groundPainted = -1.0f; };	///< (5/12/2026) a nuke's dirt painted out to that radius (its radii), with its shock wave; < 0: whole
	Real craterMarkRadius(const Crater &k) const;		///< its blast mark's radius now (spreading, or whole)
	static Real craterMarkFull(const Crater &k);
	static Real craterWaveReach(Real t);
	static Real craterFireEdge(Real t);				///< the fire wave's outer edge t s after the landing (skynuke.ini)				///< the damage's shock wave t s after the landing, units		///< its blast mark's radius when whole
	static Bool craterFells(const Crater &k, double ax, double ay);	///< a tree there (absolute) goes down in its shock wave
	Bool felledTree(double ax, double ay) const;		///< a tree there was knocked down by a crater's wave (not drawn again)
	void fellTreesUpdate();								///< every other frame: the trees the waves have reached since
	static UnsignedInt craterMarkSeed(const Crater &k);
	std::vector<Crater> m_craters;
	static void nukeDetonated(const Coord3D *groundPos, Real blastRadius);	///< g_gxNukeDetonated
	// THE DOZER'S NUKE (28/11/2026, the owner; worldserver/skynuke.ini): a power of the builders - the rocket flies out of
	// one, high over the spot and down; slow motion as it lands, the buildings past its blast hurt but left standing
	std::map<ObjectID, Real> m_skyNukes;		///< the rockets seen: 1 once seen dead (landed)
	void skyNukeUpdate();										///< every logic frame: a rocket that has landed starts the slow motion
	/// the buildings past the blast to twice its reach - as the shock wave gets to them (28/11/2026, the owner: all at once
	/// was wrong): a wave out from the first ring, hurting those between the last reach and the one it has now
	struct BlastWave { Coord3D at; Real radius; UnsignedInt start; Real reached; };
	std::vector<BlastWave> m_blastWaves;
	void blastWavesUpdate();
	/// THE SOUND WAVE (7/12/2026, the owner): a dome out from the blast at the speed of sound (skynuke.ini EARTH_NukeSoundDome);
	/// the bang, the shake and a ripple of the picture when it gets to the eye - not at the flash
	struct SoundWave { Coord3D at; UnsignedInt start; };
	std::vector<SoundWave> m_soundWaves;
	void soundWavesUpdate();
	void hurtAroundBlast(const Coord3D &ground, Real blastRadius, Real from, Real to);
	Bool m_slowOn = FALSE;									///< the slow motion is on (TheFramePacer's logic time scale)
	double m_slowSince = 0.0;								///< it began (wsNow)
	Int m_slowPrevFps = 0;									///< the time scale's before it
	Bool m_slowPrevEnabled = FALSE;
	void slowMotionStart();
	void slowMotionUpdate();								///< every draw: eased back, then off
	void slowMotionEnd();
	void addCrater(const Coord3D &pos, Real blastRadius);
	Bool craterGroundDue(const Crater &k) const;		///< its dirt may be painted (a nuke's: once its black mark has spread)
	void craterGroundStep(Crater &k);				///< every other frame: its dirt painted on out to its shock wave; whole: all its chunks
	void craterZoneClasses(Int zoneClass[3]) const;	///< the ground classes of its zones (ash, burnt soil, scorched grass), -1: none
	void craterChunk(Chunk *c);						///< the craters this chunk has not had yet, into its heights and ground
	static void craterPhases(const Crater &k, Real phase[3]);	///< its edge noise's phases (the same for every chunk)
	void addCraterScorches(const Crater &k);	///< its black, at its place in the window now
	void redrawCraterScorches(Real dx, Real dy);	///< after a shift (dx, dy: the ground's move in units): the game's scorches
																						///< moved with it, the craters' blast marks laid again
	// THE MARKS OF THE FIGHTING (4/12/2026, the owner: "marks on the ground where the shots hit, small craters from the
	// blasts, the destroyed vehicles left where they were destroyed"): every explosive hit on the ground leaves a scorch
	// (everywhere, they move with the ground on a shift); in the FrontLine (its fixed map) the bigger blasts dig a dent
	// and the wrecks stay, kFrontHulks at most (the oldest sink)
	static void impactHit(const Coord3D *pos, Real radius, Int damageType, ObjectID sourceID);	///< g_gxImpact
	static Bool keepHulk(Object *hulk);			///< g_gxKeepHulk
	// BATTLE CRATERS (6/12/2026, the owner: "craters from the shells, in the FrontLine or another mode whose world is
	// limited"): every blast queued (nothing dropped), a few dug a logic frame; the dirt, the pathfinder and the roads
	// once a second (battleFlush)
	struct BattleCrater { Coord3D at; Real R, depth; Real scorchR; Int scorch; };
	std::deque<BattleCrater> m_battleQueue;
	std::unordered_map<long long, Real> m_battleOrig;		///< each cell a crater touched: its height before the battle
	Bool m_terrainNow = FALSE;								///< cells written that must be drawn this frame (not gathered)
	std::vector<IRegion2D> m_battlePaths;						///< window cells the pathfinder must hear of (deep craters)
	Bool m_battleRoads = FALSE;
	double m_battleFlushAt = 0.0;
	void digCrater(const BattleCrater &k);
	void battleCratersUpdate();
	void battleFlush();
	std::deque<ObjectID> m_keptHulks;
	std::unordered_set<ObjectID> m_keptSet;
	std::unordered_set<ObjectID> m_hulksLetGo;	///< the oldest, killed past the cap: not taken again while they sink		///< (the same: the physics asks every frame while it rests)
	UnsignedInt m_impactCount = 0;
	UnsignedInt m_dentCount = 0;
	const W3DTreeDrawModuleData *treeDataOf(const std::string &name);	///< m_treeData's, looked up once
	const W3DTreeDrawModuleData *stumpData();	///< the burnt stump a felled tree leaves (nullptr: none in the game)
	Bool insideCrater(double ax, double ay) const;
	Bool insideBlastZone(double ax, double ay) const;	///< under a crater's whole blast mark (absolute): no traffic there
	// trees: drawn by the terrain's tree buffer, not game objects
	Bool m_treesDirty = FALSE;
	double m_treesDue = 0.0;
	Int m_treesDrawn = 0, m_treesInWindow = 0;
	double m_lastTreeMs = 0.0;
	std::map<std::string, const W3DTreeDrawModuleData *> m_treeData;	///< per template name (nullptr: not a W3DTreeDraw tree)
	Int m_unitsParked = 0, m_unitsRestored = 0;
	void parkUnitsOutside();
	void parkObjects(const std::vector<Object *> &objs);
	void edgePark();
	void restoreParkedUnits();

	// game
	Bool m_active;
	ObjectID m_vehicleID;
	struct Pending { ChunkKey key; size_t index; };
	std::deque<Pending> m_createQueue;
	// far models (kFarModelsMax)
	std::deque<Pending> m_farQueue;
	Int m_farModels = 0;								///< standing now
	Bool farModelsOn() const;
	void updateFarModels();						///< queue the far chunks' models, nearest first (from updateObjectRing)
	void createFarQueued(Int budget, double budgetMs);
	void clearFarModels(Chunk *c);			///< its models out of the game
	/// (4/12/2026) a shift: the models of the chunks that left the window hidden now and destroyed a few a frame
	/// (flushFarDoomed) - destroying them at once was 13-31 ms of the shift's frame in a city
	void retireFarModels(Chunk *c);
	void flushFarDoomed(double budgetMs);
	std::vector<DrawableID> m_farDoomed;
	void dropFarModel(ChunkObject &o);
	void moveFarModels(Real dx, Real dy);	///< a shift: they slide with the ground
	void placeFarModel(Drawable *draw, Real x, Real y);	///< on the ground, sunk near the window's edge (kFarSinkChunks)
	Bool m_terrainDirty;
	UnsignedInt m_lastPositionFrame;
	Int m_shifts;
	Int m_cameraFrames = 0;				///< logic frames until the start camera is set (0 = done)
	Bool m_roadsDirty = FALSE;
	double m_lastRoadBuild = 0.0;
	Int m_roadPieces = 0, m_roadSegments = 0;
	double m_lastRoadMs = 0.0;
	double m_lastVisualMs = 0.0, m_lastPathMs = 0.0, m_lastRoadPrepMs = 0.0;
	double m_roadDue = 0.0;								///< a rebuild of the roads is wanted at this time (after a shift: soon, not now)
	std::string m_bridgeSignature;				///< the bridges standing now, so an unchanged set is not rebuilt
	std::vector<std::string> m_bridgeKeys;	///< each of them (position and name), to keep the set while it serves
	double m_applyMs[4] = {};								///< applyTerrain's parts since the last shift log: heights, ground, blend, cliffs
	Int m_bridges = 0, m_bridgeCandidates = 0;
	Coord3D m_firstBridge;								///< the middle of the bridge nearest the window centre (ZHE_LOOKBRIDGE)
	Bool m_radarDirty = FALSE;
	double m_lastRadar = 0.0;
	Coord3D m_lastFocus;
	Bool m_haveLastFocus = FALSE;
	Real m_focusHeading = 0.0f;
	Real m_focusSpeed = 0.0f;							///< chunks a second the centre went, measured about once a second
	// free camera
	Bool m_freeCamera = FALSE;
	Real m_savedMaxCameraHeight = 0.0f;
	Bool m_worldCameraRaised = FALSE;			///< the world raised the camera's ceiling (kWorldMaxCameraHeight)
	Real m_worldSavedMaxCamera = 0.0f;		///< the player's own ceiling, given back when the world closes
	Bool m_savedEnforceMaxHeight = TRUE;
	Bool m_savedZoomLimited = TRUE;
	Bool m_keyFreeCam = FALSE, m_keyOverlay = FALSE;
	// overlay
	std::vector<DisplayString *> m_overlayLines;
	DisplayString *m_satCredit = nullptr;			///< the satellite pictures' attribution (drawOverlay)
	DisplayString *m_altitudeText = nullptr;		///< the eye's height while zoomed far out (drawOverlay)
	Int m_altitudeShown = -1;									///< the value it says (tens of metres), to set its text on a change only
};

GXWorldStreamInterface *TheWorldStream = nullptr;

// Water/W3DWater.cpp: the land the always-on sky shows below the horizon (0 = the stock black)
extern UnsignedInt g_gxHorizonHaze;
extern UnsignedInt g_gxHorizonGround;

// ZeroHourEarth 28/11/2026 THE GLOBE: the wheel past the camera's ceiling takes the eye up to space (GXHorizon::orbitWheel)
extern Bool (*gxWorldOrbitInput)(const GameMessage *msg);	// GameClient.cpp
static Bool worldOrbitInput(const GameMessage *msg)
{
	if (msg == nullptr || msg->getType() != GameMessage::MSG_RAW_MOUSE_WHEEL || msg->getArgumentCount() < 2) return FALSE;
	// not in the conquest: its district map is what the wheel opens up there
	if (TheWorldStream == nullptr || !TheWorldStream->isActive() || TheWorldStream->getSettings().conquest() || TheTacticalView == nullptr)
		return FALSE;
	const Real maxH = TheTacticalView->getMaxHeightAboveGround();
	const Bool atCeiling = maxH > 1.0f && TheTacticalView->getHeightAboveGround() >= maxH * 0.97f;
	return GXHorizon::orbitWheel(msg->getArgument(1)->real, atCeiling);
}

void GXWorldStreamInstall()
{
	if (TheWorldStream == nullptr) {
		TheWorldStream = new GXWorldStream;
	}
	gxWorldOrbitInput = &worldOrbitInput;
}

// ------------------------------------------------------------------------------------------------
GXWorldStream::GXWorldStream() :
	m_quit(false), m_connected(false), m_threadStarted(FALSE), m_nextRid(1),
	m_state(STATE_OFFLINE), m_searchSerial(0), m_searchRid(0), m_openRid(0),
	m_hasSession(FALSE), m_anchorLat(0), m_anchorLon(0), m_spawnX(0), m_spawnY(0),
	m_mpc(2.5f), m_spawnZ(0), m_spawnHeading(0), m_zBase(0),
	m_n(64), m_window(7), m_winCx(0), m_winCy(0),
	m_active(FALSE), m_vehicleID(INVALID_ID), m_terrainDirty(FALSE), m_lastPositionFrame(0), m_shifts(0)
{
	m_lastFocus.zero();
	setStatus(L"The world server is not running.");
}

GXWorldStream::~GXWorldStream()
{
	stopRoadWorker();
	m_quit = true;
	m_socket.close();
	if (m_thread.joinable()) {
		m_thread.join();
	}
	for (size_t i = 0; i < m_incoming.size(); ++i) delete m_incoming[i].chunk;
	dropChunks();
}

void GXWorldStream::dropChunks()
{
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		delete it->second;
	}
	m_chunks.clear();
	for (std::map<ChunkKey, Chunk *>::iterator it = m_parked.begin(); it != m_parked.end(); ++it) {
		delete it->second;
	}
	m_parked.clear();
	m_requested.clear();
	m_createQueue.clear();
	m_parkedUnits.clear();
	m_pocket.clear();				// (its buildings go with the game)
	m_pocketMined = 0;
	m_pocketToldMining = FALSE;
	m_farGoals.clear();
}

Bool GXWorldStream::haveChunk(const ChunkKey &key)
{
	if (m_chunks.find(key) != m_chunks.end()) return TRUE;
	std::map<ChunkKey, Chunk *>::iterator it = m_parked.find(key);
	if (it == m_parked.end()) return FALSE;
	Chunk *c = it->second;
	m_parked.erase(it);
	c->applied = FALSE;
	c->populated = FALSE;
	m_chunks[key] = c;
	++m_unparked;
	return TRUE;
}

Bool GXWorldStream::wanted(const ChunkKey &key, double now)
{
	if (haveChunk(key)) return FALSE;
	std::map<ChunkKey, double>::iterator it = m_requested.find(key);
	if (it == m_requested.end()) return TRUE;
	return now - it->second >= kRequestTimeout;	// lost or still far down the server's list: ask again (it keeps one entry per chunk)
}

/** Keep a chunk that fell behind in memory, out of the game (its objects are already gone, destroyed ones stay
marked), so coming back needs no server at all. Past kParkedMax the longest parked go. */
void GXWorldStream::parkChunk(Chunk *c)
{
	const ChunkKey key = { c->cx, c->cy };
	m_requested.erase(key);
	if (c->incomplete) {				// not kept: coming back asks the server again, which by then may have it all
		delete c;
		return;
	}
	clearFarModels(c);
	c->applied = FALSE;
	c->populated = FALSE;
	c->parkedAt = ++m_parkSerial;
	m_parked[key] = c;
	while (m_parked.size() > kParkedMax) {
		std::map<ChunkKey, Chunk *>::iterator oldest = m_parked.begin();
		for (std::map<ChunkKey, Chunk *>::iterator it = m_parked.begin(); it != m_parked.end(); ++it) {
			if (it->second->parkedAt < oldest->second->parkedAt) oldest = it;
		}
		delete oldest->second;
		m_parked.erase(oldest);
	}
}

Bool GXWorldStream::stripReady(Int dcx, Int dcy)
{
	const Int nx = m_winCx + dcx, ny = m_winCy + dcy;
	const double now = wsNow();
	Bool ready = TRUE;
	for (Int cy = ny; cy < ny + m_window; ++cy) {
		for (Int cx = nx; cx < nx + m_window; ++cx) {
			if (inWindow(cx, cy)) continue;
			const ChunkKey key = { cx, cy };
			if (haveChunk(key)) continue;
			ready = FALSE;
			if (wanted(key, now)) requestBlock(cx, cy, 1, 1);
		}
	}
	return ready;
}

/** A JUMP needs the middle of its new window only: the chunks within kJumpRing of the new middle (9 x 9). */
Bool GXWorldStream::jumpCentreReady(Int dcx, Int dcy)
{
	const Int mid = m_window / 2;
	const Int cx = m_winCx + dcx + mid, cy = m_winCy + dcy + mid;
	const Int r = kJumpRing < mid ? kJumpRing : mid;
	for (Int y = cy - r; y <= cy + r; ++y) {
		for (Int x = cx - r; x <= cx + r; ++x) {
			const ChunkKey key = { x, y };
			if (!haveChunk(key)) return FALSE;
		}
	}
	return TRUE;
}

/** After a jump on its middle only: the window's chunks that have not come yet hold the old edge's ground stretched (the
scroll fills with the nearest row) - a flat plain at another height, cliffs against the new ground. They are set flat at
the middle's mean height until each comes (applyTerrain writes it over, as a late chunk). */
void GXWorldStream::flattenMissing()
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr) return;
	const Int mid = m_window / 2;
	const ChunkKey centre = { m_winCx + mid, m_winCy + mid };
	std::map<ChunkKey, Chunk *>::const_iterator ci = m_chunks.find(centre);
	if (ci == m_chunks.end() || ci->second->heights.empty()) return;
	double sum = 0.0;
	for (size_t k = 0; k < ci->second->heights.size(); ++k) sum += ci->second->heights[k];
	const Real z = (Real)(sum / (double)ci->second->heights.size());
	const std::vector<Real> flat((size_t)m_n * m_n, z);
	Int flattened = 0;
	for (Int cy = m_winCy; cy < m_winCy + m_window; ++cy) {
		for (Int cx = m_winCx; cx < m_winCx + m_window; ++cx) {
			const ChunkKey key = { cx, cy };
			std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.find(key);
			if (it != m_chunks.end() && it->second->applied) continue;
			const Int x0 = (cx - m_winCx) * m_n, y0 = (cy - m_winCy) * m_n;
			map->streamWriteHeights(x0, y0, m_n, m_n, flat.data());
			map->streamRecomputeCliffs(x0 - 1, y0 - 1, x0 + m_n, y0 + m_n);
			IRegion2D cells;
			cells.lo.x = x0 - 3; cells.lo.y = y0 - 3;
			cells.hi.x = x0 + m_n + 2; cells.hi.y = y0 + m_n + 2;
			m_terrainCells.push_back(cells);
			++flattened;
		}
	}
	if (flattened > 0) m_terrainDirty = TRUE;
	wsLog("jump: %d chunk(s) not come yet, flat at %.0f until they do", flattened, z);
}

/** Hold the camera inside the window on a side whose next strip has not come yet: it slows down past the shift
point and stops kEdgeSlack further (W3DView::setStreamLimit). Not for a camera following the vehicle. */
void GXWorldStream::updateCameraLimit(Bool readyE, Bool readyW, Bool readyN, Bool readyS)
{
	if (TheTacticalView == nullptr) return;
	Object *vehicle = findVehicle();
	(void)vehicle;
	// THE FRONTLINE's fixed battlefield: the camera always a chunk and a half inside its edge
	if (m_settings.lockedWindow()) {
		const Real chunkUnits = m_n * MAP_XY_FACTOR;
		Region2D r;
		// (the battlefield's edge, not the window's: the real world round it is seen, not reached; 4/12/2026)
		r.lo.x = r.lo.y = (m_frontMargin + 1.5f) * chunkUnits;
		r.hi.x = r.hi.y = (m_window - m_frontMargin - 1.5f) * chunkUnits;
		TheTacticalView->setStreamLimit(&r);
		m_limitSet = TRUE;
		return;
	}
	// (the unit played as, too: the camera held short of the edge while it flew on was the centre left behind - its
	// town taken away round it, then made again at the shift; ZeroHourEarth 28/11/2026)
	if (followedUnit() != nullptr || (readyE && readyW && readyN && readyS)) {
		if (m_limitSet) TheTacticalView->setStreamLimit(nullptr);
		m_limitSet = FALSE;
		return;
	}
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Int mid = m_window / 2;
	const Real kNoLimit = 1.0e9f;
	// the big window: held two chunks short of its edge (it would show the map's end); else just past the shift point
	const Real lo = bigWindow() ? 2.0f * chunkUnits : (mid - kShiftHysteresis - kEdgeSlack) * chunkUnits;
	const Real hi = bigWindow() ? (m_window - 2) * chunkUnits : (mid + 1 + kShiftHysteresis + kEdgeSlack) * chunkUnits;
	Region2D r;
	r.lo.x = readyW ? -kNoLimit : lo;
	r.hi.x = readyE ? kNoLimit : hi;
	r.lo.y = readyS ? -kNoLimit : lo;
	r.hi.y = readyN ? kNoLimit : hi;
	TheTacticalView->setStreamLimit(&r);
	m_limitSet = TRUE;
}

void GXWorldStream::setSettings(const GXWorldSettings &settings)
{
	m_settings = settings;
	// THE FRONTLINE (GXFrontLine.cpp): the RTS camera, no zombies, no civilian traffic on a battlefield; the battlefield is
	// the WORLD tab's AREA (28/11/2026, the owner: 4 / 6.4 / 8 km), 4 km at least
	if (m_settings.frontLine()) {
		m_settings.spawnMode = GXWorldSettings::SPAWN_FREE_CAMERA;
		m_settings.zombieMode = FALSE;
		m_settings.conquestMode = FALSE;
		m_settings.traffic = FALSE;
		if (m_settings.window < 25) m_settings.window = 25;
	}
	if (m_settings.window < 3) m_settings.window = 3;
	if (m_settings.window > kMaxWindow) m_settings.window = kMaxWindow;
	if (!(m_settings.window & 1)) ++m_settings.window;
	// THE FRONTLINE's fixed battlefield (4/12/2026, the owner): kFrontMargin chunks of the real world round it on each side,
	// so its edge is the game's world, not the far view's satellite picture (fewer where the window would pass kMaxWindow)
	m_frontMargin = 0;
	if (m_settings.lockedWindow()) {
		const Int room = (kMaxWindow - m_settings.window) / 2;
		m_frontMargin = room < kFrontMargin ? room : kFrontMargin;
		m_settings.window += 2 * m_frontMargin;
	}
}

AsciiString GXWorldStream::getBaseMapPath() const
{
	// worldserver/worldmap.py: the 7 x 7 window keeps its old name, every other size has its own map
	const Int window = m_hasSession ? m_window : m_settings.window;
	// the zombie run: its own variant ("Z": the Zombies side and the map.ini of the shop and the zombie types)
	AsciiString path;
	if (m_settings.enemyMap()) {
		// the conquest mode: one per army ("C<A|C|G>": the player of that faction and the Enemy side); the FrontLine: USA
		const char army = "ACG"[m_settings.enemyMapArmy()];
		path.format("Maps\\WorldExploration%dC%c\\WorldExploration%dC%c.map", window, army, window, army);
	} else if (m_settings.zombies()) {
		path.format("Maps\\WorldExploration%dZ\\WorldExploration%dZ.map", window, window);
	} else if (window == 7) {
		path = "Maps\\WorldExploration\\WorldExploration.map";
	} else {
		path.format("Maps\\WorldExploration%d\\WorldExploration%d.map", window, window);
	}
	return path;
}

// ------------------------------------------------------------------------------------------------ network
/** OPEN's conquest bits: 16, and the army in bits 5-6 (server.py, protocol 6). */
static unsigned char openLayersConquest(const GXWorldSettings &s)
{
	if (!s.enemyMap()) return 0;
	return (unsigned char)(LAYER_CONQUEST | (s.enemyMapArmy() << 5));
}

void GXWorldStream::connect()
{
	if (!m_threadStarted) {
		m_threadStarted = TRUE;
		m_thread = std::thread(&GXWorldStream::threadMain, this);
	}
}

void GXWorldStream::threadMain()
{
	while (!m_quit) {
		if (!m_socket.open("127.0.0.1", kPort)) {
			for (int i = 0; i < 10 && !m_quit; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
			continue;
		}
		{
			// the hello goes out from here so the game thread never sees a half-open connection
			Writer w;
			w.put<unsigned int>(6 + 4); w.put<unsigned short>(M_HELLO); w.put<unsigned int>(0); w.put<unsigned int>(kProtocol);
			std::lock_guard<std::mutex> guard(m_sendLock);
			m_socket.sendAll(w.b.data(), w.b.size());
		}
		m_connected = true;
		for (;;) {
			unsigned int length = 0;
			if (!m_socket.recvAll(&length, 4) || length < 6 || length > (64u << 20)) break;
			std::string frame(length, '\0');
			if (!m_socket.recvAll(&frame[0], length)) break;
			Message m;
			memcpy(&m.type, frame.data(), 2);
			memcpy(&m.rid, frame.data() + 2, 4);
			if (m.type == R_CHUNK && length >= 6 + 12) {
				// inflate here, off the game thread: body = the raw chunk payload
				unsigned int rawSize = 0;
				memcpy(&rawSize, frame.data() + 6 + 8, 4);
				if (rawSize == 0 || rawSize > (64u << 20)) break;
				m.body.resize(rawSize);
				if (!GXWorldInflate((const unsigned char *)frame.data() + 18, length - 18, (unsigned char *)&m.body[0], rawSize)) break;
				// parse and prepare its roads here too: the game thread only places what is ready
				m.chunk = parseChunk(m.body);
				std::string().swap(m.body);
			} else if (m.type == R_SATELLITE && length >= 6 + 19) {
				// the horizon's satellite picture, inflated here: body = its 15-byte head + the RGB rows
				unsigned int rawSize = 0;
				memcpy(&rawSize, frame.data() + 6 + 15, 4);
				if (rawSize == 0 || rawSize > (48u << 20)) break;
				m.body.assign(frame.data() + 6, 15);
				m.body.resize(15 + (size_t)rawSize);
				if (!GXWorldInflate((const unsigned char *)frame.data() + 6 + 19, length - 6 - 19, (unsigned char *)&m.body[15], rawSize)) break;
			} else if (m.type == R_GLOBE && length >= 6 + 9) {
				// the whole Earth's picture, inflated here: body = its 5-byte head + the RGB rows
				unsigned int rawSize = 0;
				memcpy(&rawSize, frame.data() + 6 + 5, 4);
				if (rawSize == 0 || rawSize > (48u << 20)) break;
				m.body.assign(frame.data() + 6, 5);
				m.body.resize(5 + (size_t)rawSize);
				if (!GXWorldInflate((const unsigned char *)frame.data() + 6 + 9, length - 6 - 9, (unsigned char *)&m.body[5], rawSize)) break;
			} else if (m.type == R_FARTERRAIN && length >= 6 + 17) {
				// the horizon's grid, inflated here too: body = its 13-byte head + f32 heights + u8 cover
				unsigned int rawSize = 0;
				memcpy(&rawSize, frame.data() + 6 + 13, 4);
				if (rawSize == 0 || rawSize > (16u << 20)) break;
				m.body.assign(frame.data() + 6, 13);
				m.body.resize(13 + (size_t)rawSize);
				if (!GXWorldInflate((const unsigned char *)frame.data() + 6 + 17, length - 6 - 17, (unsigned char *)&m.body[13], rawSize)) break;
			} else {
				m.body.assign(frame.data() + 6, length - 6);
			}
			std::lock_guard<std::mutex> guard(m_lock);
			m_incoming.push_back(std::move(m));
		}
		m_connected = false;
		m_socket.close();
		{
			Message lost;
			lost.type = 0;		// "the connection was lost"
			lost.rid = 0;
			std::lock_guard<std::mutex> guard(m_lock);
			m_incoming.push_back(lost);
		}
	}
}

unsigned int GXWorldStream::sendMessage(unsigned short type, const std::string &body)
{
	const unsigned int rid = m_nextRid++;
	if (!m_connected) {
		return rid;
	}
	Writer w;
	w.put<unsigned int>((unsigned int)(6 + body.size()));
	w.put<unsigned short>(type);
	w.put<unsigned int>(rid);
	w.b += body;
	std::lock_guard<std::mutex> guard(m_sendLock);
	m_socket.sendAll(w.b.data(), w.b.size());
	return rid;
}

void GXWorldStream::pump()
{
	std::deque<Message> batch;
	{
		std::lock_guard<std::mutex> guard(m_lock);
		batch.swap(m_incoming);
	}
	for (size_t i = 0; i < batch.size(); ++i) {
		handle(batch[i]);
	}
	if (!m_connected && !m_active && m_state != STATE_OFFLINE) {
		m_state = STATE_OFFLINE;
		setStatus(L"The world server is not running.");
	}
}

void GXWorldStream::handle(const Message &m)
{
	Reader r(m.body);
	switch (m.type) {
	case 0:	// connection lost
		m_requested.clear();
		if (!m_active) {
			m_state = STATE_OFFLINE;
			m_hasSession = FALSE;
			setStatus(L"The world server is not running.");
		} else {
			wsLog("the world server went away; carrying on with what is loaded");
		}
		break;

	case R_HELLO_OK:
		m_serverProtocol = r.get<unsigned int>();
		wsLog("connected to the world server (protocol %u)", m_serverProtocol);
		for (Int l = 0; l < GXHorizon::LEVELS; ++l) { m_farRid[l] = 0; m_satRid[l] = 0; m_satHave[l] = FALSE; m_satAskedAt[l] = 0.0; }		// a new server: nothing of the horizon is on its way
		m_globeRid = 0; m_globeHave = FALSE; m_globeAskedAt = -1.0e9;
		if (m_active && m_hasSession) {
			// the server restarted under a running game: open the same place again, the grid is the same
			Writer w;
			w.put<double>(m_openPlace.lat); w.put<double>(m_openPlace.lon); w.str(m_placeName);
			w.put<unsigned short>((unsigned short)m_window);
			w.put<unsigned char>((unsigned char)((m_settings.buildings ? LAYER_BUILDINGS : 0) | (m_settings.roads ? LAYER_ROADS : 0) | (m_settings.trees ? LAYER_TREES : 0) | (m_settings.zombies() ? LAYER_ZOMBIES : 0) | openLayersConquest(m_settings)));
			m_openRid = sendMessage(M_OPEN, w.b);
		} else if (m_state == STATE_OFFLINE) {
			m_state = STATE_READY;
			setStatus(L"Type a place and press Search.");
		}
		break;

	case R_PLACES: {
		if (m.rid != m_searchRid) break;
		m_places.clear();
		const unsigned short count = r.get<unsigned short>();
		for (unsigned short i = 0; i < count && r.ok; ++i) {
			GXWorldPlace p;
			p.lat = r.get<double>();
			p.lon = r.get<double>();
			const std::wstring name = GXWorldUtf8ToWide(r.str());
			p.name = UnicodeString(name.c_str());
			p.kind = AsciiString(r.str().c_str());
			if (r.ok) m_places.push_back(p);
		}
		++m_searchSerial;
		if (m_state == STATE_SEARCHING) m_state = STATE_READY;
		setStatus(m_places.empty() ? L"No such place was found." : L"Pick a place and press Start.");
		break;
	}

	case R_OPENED: {
		if (m.rid != m_openRid) break;
		m_anchorLat = r.get<double>(); m_anchorLon = r.get<double>();
		m_mpc = r.get<float>();
		const Int n = r.get<unsigned short>();
		const Int window = r.get<unsigned short>();
		const Int spawnCx = r.get<int>(), spawnCy = r.get<int>();
		m_spawnX = r.get<double>(); m_spawnY = r.get<double>();
		m_spawnZ = r.get<float>(); m_spawnHeading = r.get<float>(); m_zBase = r.get<float>();
		const unsigned short classes = r.get<unsigned short>();
		std::vector<std::string> names;
		for (unsigned short i = 0; i < classes && r.ok; ++i) names.push_back(r.str());
		const std::string place = r.str();
		if (!r.ok || n < 8 || window < 3 || !(window & 1)) {
			setStatus(L"The world server sent a session this game does not understand.");
			m_state = STATE_READY;
			break;
		}
		if (m_active) {
			// a reconnect during play: same grid, just ask again for what is missing
			m_requested.clear();
			break;
		}
		dropChunks();
		m_n = n; m_window = window;
		m_groundClasses = names;
		m_placeName = place;
		m_winCx = spawnCx - window / 2;
		m_winCy = spawnCy - window / 2;
		m_hasSession = TRUE;
		wsLog("session at %.4f,%.4f: chunk %d cells, window %d, spawn chunk %d,%d", m_anchorLat, m_anchorLon, n, window, spawnCx, spawnCy);
		// THE FRONTLINE's battlefield inside the window (4/12/2026): the ground past it impassable
		if (m_frontMargin > 0 && 2 * m_frontMargin + 3 > m_window) m_frontMargin = 0;
		if (m_frontMargin > 0) {
			const Real chunkUnits = (Real)m_n * MAP_XY_FACTOR;
			Region2D play;
			play.lo.x = play.lo.y = m_frontMargin * chunkUnits;
			play.hi.x = play.hi.y = (m_window - m_frontMargin) * chunkUnits;
			Pathfinder::gxSetPlayArea(&play);
			wsLog("frontline: the battlefield %d x %d chunks, %d of the real world round it", m_window - 2 * m_frontMargin,
				m_window - 2 * m_frontMargin, m_frontMargin);
		} else {
			Pathfinder::gxSetPlayArea(nullptr);
		}
		for (Int cy = m_winCy; cy < m_winCy + window; ++cy) requestBlock(m_winCx, cy, window, 1);	// rows: a request holds at most 400
		setStatus(L"Downloading the world around the spawn point...");
		break;
	}

	case R_CHUNK: {
		Chunk *c = m.chunk;
		if (c == nullptr) { wsLog("a damaged chunk was dropped"); break; }
		if (c->n != m_n || !m_hasSession) { delete c; break; }
		const ChunkKey key = { c->cx, c->cy };
		m_requested.erase(key);		// it came: it may be asked for again once it is dropped
		c->askedAt = wsNow();
		std::map<ChunkKey, Chunk *>::iterator have = m_chunks.find(key);
		if (have != m_chunks.end() && have->second->incomplete) {
			replaceChunk(have->second, c);		// the full version of a chunk that came incomplete
			break;
		}
		if (have != m_chunks.end() || m_parked.find(key) != m_parked.end()) { delete c; break; }	// already have it
		m_chunks[key] = c;
		if (m_state == STATE_OPENING && coreReady()) {
			m_state = STATE_SESSION_READY;
			setStatus(L"Ready.");
		}
		break;
	}

	case R_DONE:
		break;

	case R_FARTERRAIN: {
		// the horizon's grid (worldserver/farterrain.py): the newest one asked for of its level only
		const Int ccx = r.get<int>(), ccy = r.get<int>();
		const Int step = r.get<unsigned short>(), n = r.get<unsigned short>();
		const Bool complete = r.get<unsigned char>() != 0;
		Int level = -1;
		for (Int l = 0; l < GXHorizon::LEVELS; ++l) {
			if (m.rid == m_farRid[l] && step == kHorizonStep[l]) level = l;
		}
		const size_t cells = (size_t)n * n;
		const unsigned char *raw = r.raw(cells * 5);
		if (level < 0 || !r.ok || raw == nullptr || !m_active) break;
		m_farRid[level] = 0;
		m_farComplete[level] = complete;
		m_farAskedAt[level] = wsNow();
		std::vector<float> heights(cells);
		memcpy(heights.data(), raw, cells * 4);
		GXHorizon::submit(level, ccx, ccy, step, n, heights.data(), raw + cells * 4, m_horizonLook);
		wsLog("horizon level %d: %dx%d every %d cell(s) round chunk %d,%d%s", level, n, n, step, ccx, ccy,
			complete ? "" : " (land cover still coming: asked again later)");
		askSatellite(level, ccx, ccy);
		break;
	}

	case R_SATELLITE: {
		const Int ccx = r.get<int>(), ccy = r.get<int>();
		const Int step = r.get<unsigned short>(), n = r.get<unsigned short>(), size = r.get<unsigned short>();
		const Bool complete = r.get<unsigned char>() != 0;
		if (m.rid != 0 && m.rid == m_miniSatRid) {
			// the minimap's: kept with its box (the grid's: n samples step cells apart round chunk ccx, ccy's corner)
			const unsigned char *rgb = r.raw((size_t)size * size * 3);
			m_miniSatRid = 0;
			if (!r.ok || rgb == nullptr || !m_active) break;
			const double cell = MAP_XY_FACTOR, cu = (double)m_n * MAP_XY_FACTOR;
			const Int h = (n - 1) / 2;
			m_miniSat.assign(rgb, rgb + (size_t)size * size * 3);
			m_miniSatSize = size;
			m_miniSatSpan = 2.0 * h * step * cell;
			m_miniSatX0 = ccx * cu - h * step * cell;
			m_miniSatY0 = ccy * cu - h * step * cell;
			m_miniSatHave = complete && ccx == m_miniSatCx && ccy == m_miniSatCy;
			m_minimapDirty = TRUE;
			wsLog("minimap: satellite %dx%d round chunk %d,%d%s", size, size, ccx, ccy, complete ? "" : " (tiles missing: asked again later)");
			break;
		}
		Int level = -1;
		for (Int l = 0; l < GXHorizon::LEVELS; ++l) {
			if (m.rid == m_satRid[l] && step == kHorizonStep[l]) level = l;
		}
		const unsigned char *rgb = r.raw((size_t)size * size * 3);
		if (level < 0 || !r.ok || rgb == nullptr || !m_active) break;
		m_satRid[level] = 0;
		m_satHave[level] = complete && ccx == m_satCx[level] && ccy == m_satCy[level];
		GXHorizon::submitSatellite(level, ccx, ccy, step, n, size, rgb);
		wsLog("horizon level %d: satellite %dx%d round chunk %d,%d%s", level, size, size, ccx, ccy,
			complete ? "" : " (tiles missing: asked again later)");
		break;
	}

	case R_GLOBE: {
		const Int w = r.get<unsigned short>(), h = r.get<unsigned short>();
		const Bool complete = r.get<unsigned char>() != 0;
		const unsigned char *rgb = r.raw((size_t)w * h * 3);
		if (m.rid != m_globeRid || !r.ok || rgb == nullptr || w < 64 || h < 32) break;
		m_globeRid = 0;
		m_globeHave = complete;
		GXHorizon::submitGlobe(w, h, rgb);
		wsLog("the globe's picture %dx%d%s", w, h, complete ? "" : " (tiles missing: asked again later)");
		break;
	}

	case R_TOWN:
		if (m_zActive) zombieTownsReply(r);
		break;

	case R_REGION:
		m_conquest.regionReply(m.rid, m.body);
		break;

	case R_REGIONMAP:
		m_conquest.regionMapReply(m.rid, m.body);
		break;

	case R_PREBAKE:
		m_conquest.prebakeReply(m.rid, m.body);
		break;
	case R_SITES:
		m_conquest.sitesReply(m.rid, m.body);
		break;

	case R_ERROR: {
		const std::wstring text = GXWorldUtf8ToWide(r.str());
		wsLog("server error: %ls", text.c_str());
		if (!m_active) {
			m_status = UnicodeString(text.c_str());
			if (m_state == STATE_SEARCHING || m_state == STATE_OPENING) m_state = STATE_READY;
		}
		break;
	}
	default:
		break;
	}
}

// ------------------------------------------------------------------------------------------------ menu
void GXWorldStream::search(const UnicodeString &query)
{
	pump();
	if (m_state != STATE_READY && m_state != STATE_SESSION_READY) return;
	Writer w;
	w.str(GXWorldWideToUtf8(std::wstring(query.str())));
	m_searchRid = sendMessage(M_SEARCH, w.b);
	m_state = STATE_SEARCHING;
	m_hasSession = FALSE;
	setStatus(L"Searching...");
}

void GXWorldStream::open(Int placeIndex)
{
	pump();
	const GXWorldPlace *p = getPlace(placeIndex);
	if (p == nullptr || (m_state != STATE_READY && m_state != STATE_SESSION_READY)) return;
	m_openPlace = *p;
	Writer w;
	w.put<double>(p->lat); w.put<double>(p->lon);
	w.str(GXWorldWideToUtf8(std::wstring(p->name.str())));
	// protocol 2: the window the player chose and the layers to generate (the server writes the base map to match)
	w.put<unsigned short>((unsigned short)m_settings.window);
	w.put<unsigned char>((unsigned char)((m_settings.buildings ? LAYER_BUILDINGS : 0) | (m_settings.roads ? LAYER_ROADS : 0) | (m_settings.trees ? LAYER_TREES : 0) | (m_settings.zombies() ? LAYER_ZOMBIES : 0) | openLayersConquest(m_settings)));
	m_hasSession = FALSE;
	m_openRid = sendMessage(M_OPEN, w.b);
	m_state = STATE_OPENING;
	setStatus(L"Opening the place...");
}

void GXWorldStream::cancel()
{
	if (m_active) return;
	if (m_hasSession) sendMessage(M_CLOSE, std::string());
	m_hasSession = FALSE;
	dropChunks();
	if (m_state == STATE_OPENING || m_state == STATE_SESSION_READY || m_state == STATE_SEARCHING) {
		m_state = m_connected ? STATE_READY : STATE_OFFLINE;
	}
}

Int GXWorldStream::windowChunksPresent() const
{
	Int present = 0;
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		if (inWindow(it->first.cx, it->first.cy)) ++present;
	}
	return present;
}

/** A small window starts whole; the big one once kStartRing chunks around the spawn (the middle) are in - the rest
comes while the game runs (logicUpdate: late chunks). */
Bool GXWorldStream::coreReady() const
{
	if (!bigWindow()) return windowChunksPresent() == m_window * m_window;
	const Int mid = m_window / 2;
	Int present = 0;
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Int dx = it->first.cx - m_winCx - mid, dy = it->first.cy - m_winCy - mid;
		if (abs(dx) <= kStartRing && abs(dy) <= kStartRing) ++present;
	}
	return present == (2 * kStartRing + 1) * (2 * kStartRing + 1);
}

Real GXWorldStream::getOpenProgress() const
{
	if (!m_hasSession) return 0.0f;
	if (bigWindow()) {
		const Int mid = m_window / 2;
		Int present = 0;
		for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			const Int dx = it->first.cx - m_winCx - mid, dy = it->first.cy - m_winCy - mid;
			if (abs(dx) <= kStartRing && abs(dy) <= kStartRing) ++present;
		}
		return (Real)present / (Real)((2 * kStartRing + 1) * (2 * kStartRing + 1));
	}
	return (Real)windowChunksPresent() / (Real)(m_window * m_window);
}

Bool GXWorldStream::focusChunk(Int *fx, Int *fy)
{
	Coord3D focus;
	Real heading = 0.0f;
	if (!m_active || !focusPoint(&focus, &heading)) {
		*fx = *fy = m_window / 2;
		return FALSE;
	}
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	Int x = REAL_TO_INT_FLOOR(focus.x / chunkUnits), y = REAL_TO_INT_FLOOR(focus.y / chunkUnits);
	*fx = x < 0 ? 0 : x >= m_window ? m_window - 1 : x;
	*fy = y < 0 ? 0 : y >= m_window ? m_window - 1 : y;
	return TRUE;
}

Int GXWorldStream::focusDistance(const Chunk *c)
{
	Int fx, fy;
	focusChunk(&fx, &fy);
	const Int dx = abs(c->cx - m_winCx - fx), dy = abs(c->cy - m_winCy - fy);
	return dx > dy ? dx : dy;
}

/** ZeroHourEarth 28/11/2026: the window chunk the town's objects stand round - the focus chunk, or, for a centre going
faster than kObjectLeadSpeed chunks a second (a jet: ~0.5), up to kObjectLeadMax chunks ahead on its way (`lead`), so
they are made before it gets there. Not clamped to the window (a distance only). */
void GXWorldStream::objectRingCentre(Int *rx, Int *ry, Int *lead)
{
	focusChunk(rx, ry);
	*lead = 0;
	if (m_focusSpeed < kObjectLeadSpeed) return;
	Int n = (Int)(m_focusSpeed * kObjectLeadSeconds + 0.5f);
	n = n > kObjectLeadMax ? kObjectLeadMax : n;
	if (n <= 0) return;
	*lead = n;
	*rx += REAL_TO_INT_FLOOR(cosf(m_focusHeading) * n + 0.5f);
	*ry += REAL_TO_INT_FLOOR(sinf(m_focusHeading) * n + 0.5f);
}

Int GXWorldStream::objectRingDistance(const Chunk *c)
{
	Int rx, ry, lead;
	objectRingCentre(&rx, &ry, &lead);
	const Int dx = abs(c->cx - m_winCx - rx), dy = abs(c->cy - m_winCy - ry);
	return dx > dy ? dx : dy;
}

/** The big window: the town's buildings and props are game objects only near the camera (kObjectRing chunks), and
leave the game past kObjectKeep (a destroyed one is reported and stays destroyed, as when a chunk leaves the window).
A small window has all of them. */
void GXWorldStream::updateObjectRing()
{
	Int fx, fy;
	focusChunk(&fx, &fy);
	m_focusCx = fx;
	m_focusCy = fy;
	Int rx, ry, lead;
	objectRingCentre(&rx, &ry, &lead);
	m_ringCx = rx;
	m_ringCy = ry;
	// on the move: kept a chunk longer, so a turn does not take away and make again what is beside the way
	const Int keep = kObjectKeep + (lead > 0 ? 1 : 0);
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Int dx = abs(c->cx - m_winCx - rx), dy = abs(c->cy - m_winCy - ry);
		const Int d = dx > dy ? dx : dy;
		if (!objectsNearOnly() || d <= kObjectRing) {
			if (!c->populated) populate(c);
		} else if (d > keep && c->populated) {
			depopulate(c);
		}
	}
	updateFarModels();
}

void GXWorldStream::requestBlock(Int cx0, Int cy0, Int nx, Int ny)
{
	Bool any = FALSE;
	const double now = wsNow();
	for (Int j = 0; j < ny; ++j) {
		for (Int i = 0; i < nx; ++i) {
			const ChunkKey key = { cx0 + i, cy0 + j };
			if (wanted(key, now)) {
				if (m_requested.find(key) != m_requested.end()) ++m_rerequested;
				m_requested[key] = now;
				any = TRUE;
			}
		}
	}
	if (!any) return;
	Writer w;
	w.put<int>(cx0); w.put<int>(cy0); w.put<unsigned short>((unsigned short)nx); w.put<unsigned short>((unsigned short)ny);
	sendMessage(M_CHUNKS, w.b);
}

/** INCOMPLETE CHUNKS. The server marks a chunk it made without all of its map data (a tile that did not come, the
football pitches Overpass has not answered yet) and does not keep it. Such a chunk is asked for again every
kIncompleteRetry seconds while it is in memory; the full one replaces it (replaceChunk). */
void GXWorldStream::retryIncomplete()
{
	if (!m_connected) return;
	// ZeroHourEarth 27/11/2026: not while a jump waits for its new window - the old one's full versions would take the
	// server's workers from it (they are made again from scratch once Overpass has answered)
	if (m_jumpAskedAt > 0.0) return;
	const double now = wsNow();
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->incomplete || now - c->askedAt < kIncompleteRetry) continue;
		c->askedAt = now;
		m_requested[it->first] = now;
		++m_rerequested;
		Writer w;
		w.put<int>(c->cx); w.put<int>(c->cy); w.put<unsigned short>(1); w.put<unsigned short>(1);
		sendMessage(M_CHUNKS, w.b);
	}
}

/** The chunk `old` (in the window or around it) gives way to `fresh`: its objects leave the game (a destroyed one
is reported, and the server keeps it destroyed), its queued creations are dropped, and `fresh` is placed like a chunk
that came late (logicUpdate: ground, objects, roads, trees, radar). */
void GXWorldStream::replaceChunk(Chunk *old, Chunk *fresh)
{
	const ChunkKey key = { old->cx, old->cy };
	wsLog("chunk %d,%d came again %s", key.cx, key.cy, fresh->incomplete ? "(still incomplete)" : "complete");
	if (fresh->incomplete) {			// nothing new yet: keep the one in the game, ask again later
		delete fresh;
		old->askedAt = wsNow();
		return;
	}
	if (old->populated) depopulate(old);
	clearFarModels(old);
	for (std::deque<Pending>::iterator it = m_createQueue.begin(); it != m_createQueue.end();) {
		if (it->key.cx == key.cx && it->key.cy == key.cy) it = m_createQueue.erase(it);
		else ++it;
	}
	delete old;
	m_chunks[key] = fresh;				// not applied: logicUpdate places it this frame
}

/** Ask for every chunk of the window plus `ring` chunks around it that is neither here nor on its way, as rows
(one request per run of missing chunks), so the strip a shift brings in is already in memory when it happens. */
void GXWorldStream::requestAround(Int ring)
{
	if (!m_connected) return;
	const double now = wsNow();
	for (Int cy = m_winCy - ring; cy < m_winCy + m_window + ring; ++cy) {
		Int runStart = 0, runLen = 0;
		for (Int cx = m_winCx - ring; cx <= m_winCx + m_window + ring; ++cx) {
			const ChunkKey key = { cx, cy };
			const Bool missing = cx < m_winCx + m_window + ring && wanted(key, now);
			if (missing) {
				if (runLen == 0) runStart = cx;
				++runLen;
			} else if (runLen > 0) {
				requestBlock(runStart, cy, runLen, 1);
				runLen = 0;
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------ game
void GXWorldStream::applyTerrain(Chunk *c, WorldHeightMap *map)
{
	const double a0 = wsNow();
	earthRestore(c);		// (before the craters: one fallen since the work is dug into it after)
	craterChunk(c);
	const Int x0 = (c->cx - m_winCx) * m_n, y0 = (c->cy - m_winCy) * m_n;
	map->streamWriteHeights(x0, y0, m_n, m_n, c->heights.data());
	const double a1 = wsNow();
	double a2 = a1, a3 = a1;
	if (!m_classToTexture.empty()) {
		map->streamWriteGround(x0, y0, m_n, m_n, c->ground.data(), m_classToTexture.data(), (Int)m_classToTexture.size());
		a2 = wsNow();
		// soft edges: the chunk and the ring of its neighbours' cells along it (their edges now meet new ground)
		if (!m_texturePriority.empty()) {
			map->streamBlendGround(x0 - 1, y0 - 1, x0 + m_n, y0 + m_n, m_texturePriority.data(), (Int)m_texturePriority.size());
		}
		a3 = wsNow();
	}
	map->streamRecomputeCliffs(x0 - 1, y0 - 1, x0 + m_n, y0 + m_n);
	m_applyMs[0] += (a1 - a0) * 1000.0; m_applyMs[1] += (a2 - a1) * 1000.0; m_applyMs[2] += (a3 - a2) * 1000.0;
	m_applyMs[3] += (wsNow() - a3) * 1000.0;
	// the drawn terrain to rebuild: the chunk, the ring the blend reached, and two cells more (a vertex takes its normal
	// and its light from its neighbours); clamped to the map where it is rebuilt (streamTerrainRegionChanged)
	IRegion2D cells;
	cells.lo.x = x0 - 3; cells.lo.y = y0 - 3;
	cells.hi.x = x0 + m_n + 2; cells.hi.y = y0 + m_n + 2;
	m_terrainCells.push_back(cells);
	c->applied = TRUE;
	m_terrainDirty = TRUE;
	m_waterDirty = TRUE;
	ChunkKey key = { c->cx, c->cy };
	m_waterNew.push_back(key);
	m_tRoadsDirty = TRUE;		// its roads, for the traffic
	m_railsDirty = TRUE;
}

// ------------------------------------------------------------------------------------------------ nuke craters
// The crater of a nuke: a bowl of radius kCraterShare of the blast's (about 50 m for the zombie run's 420), as deep as a
// quarter of its radius in the middle, its walls easing out to the old ground (cos²), a low rim up to kCraterRim radii,
// bare rock inside, and the game's black scorch marks over it.
static const Real kCraterShare = 0.48f;
static const Real kCraterRim = 1.3f;
static const Real kCraterDeepest = 80.0f;		///< units: ~20 m at most, however wide (the Humvee's: 25, as before)
static const Real kCraterShareBig = 0.56f;	///< the dozer's nuke (blast >= kSkyNukeBlastFloor): ~265 m wide a radius
static const Real kCraterClear = 1.15f;		///< out to here (radii) nothing stands: roads, bridges, props, trees
static const Int kCraterZones = 3;					///< ash, burnt soil, scorched grass (craterChunk)
static const Real kCraterZoneEdge[kCraterZones] = { 0.65f, 0.95f, 1.3f };	///< each zone's edge (radii, before the noise)
static const Real kCraterZoneBand = 0.3f;			///< the patchy band across each edge (radii; 28/11/2026: 0.2 -> 0.3, blobs)
static const Real kBlastHurtReach = 2.5f;			///< the dozer's nuke hurts the buildings out to this (blast radii; hurtAroundBlast)
static const Real kCraterGroundReach = 1.65f;	///< the outer zone, its band and the noise stay inside this (radii)

// ------------------------------------------------------------------------------------------------ the marks of the fighting
// (4/12/2026, the owner: "marks on the ground after the shooting, as a destroyed tank leaves; the destroyed vehicles left
// where they were destroyed; small craters from the blasts" - the craters and the wrecks in the FrontLine only, its map
// fixed). A scorch: the game's own marks (BaseHeightMap::addScorch, 500 of them at most - the oldest go), moved with the
// ground on a shift (redrawCraterScorches)
static const Real kScorchShare = 0.7f;				///< a scorch's radius: of the weapon's damage reach
static const Real kScorchMin = 6.0f;					///< (a tank's shell has no reach: its hit's mark)
static const Real kScorchMax = 55.0f;
static const Real kImpactAirborne = 25.0f;		///< a hit higher over the ground than this (an aircraft's): no mark
static const Real kImpactNukeSized = 200.0f;		///< a nuke's reach: its crater's own mark (addCrater)
// the battle's craters (settings.cratersOn): radius 8 + 0.6 of the blast's reach (a tank's shell ~4 m across, artillery
// ~10-15 m, a bomb up to ~28 m), depth a fifth of it (0.5 to 1.75 m). (6/12/2026, the owner: "not 5 m deep, smoother - a
// King Raptor's six missiles on one spot left a sharp pit") the bowl is laid against the ground as it was before the
// battle: a hit in a crater deepens it a little only (kCraterRedig of its depth), never past kCraterBelow; one smoothing
// pass over it after
static const Real kCraterRMin = 8.0f, kCraterRMax = 55.0f;
static const Real kCraterDepthMin = 2.0f, kCraterDepthMax = 7.0f;
static const Real kCraterBelow = 7.0f;			///< 1.75 m
static const Real kCraterRedig = 0.15f;
static const Real kCraterRimMax = 2.0f;
static const Real kBattleRim = 1.35f;				///< the rim out to this (radii)
static const Real kCraterBig = 14.0f;				///< a radius of this and more: the roads over it go, its trees fall
static const Real kCraterPathDepth = 6.0f;		///< a depth of this and more: the pathfinder hears of it (a cliff can come of it)
static const Int kCratersPerFrame = 6;
static const size_t kCraterQueueMax = 512;
// (6/12/2026, the owner: "let the destroyed wrecks stay on the map") 150 -> 600: past that the oldest still sink (each
// is a model drawn - a battle of 1000 units would otherwise leave thousands)
static const size_t kFrontHulks = 600;				///< the FrontLine's wrecks kept at once (the oldest sink)

void GXWorldStream::impactHit(const Coord3D *pos, Real radius, Int damageType, ObjectID sourceID)
{
	(void)sourceID;
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || pos == nullptr || TheTerrainRenderObject == nullptr || TheTerrainLogic == nullptr) return;
	// what blows up: shells, rockets, bombs, mines, a Molotov (not the bullets, the flamethrowers' stream - a mark every
	// tenth of a second - the lasers, nor the particle cannon's beam: it scorches its own way)
	switch (damageType) {
		case DAMAGE_EXPLOSION: case DAMAGE_ARMOR_PIERCING: case DAMAGE_INFANTRY_MISSILE: case DAMAGE_AURORA_BOMB:
		case DAMAGE_LAND_MINE: case DAMAGE_JET_MISSILES: case DAMAGE_STEALTHJET_MISSILES: case DAMAGE_MOLOTOV_COCKTAIL:
			break;
		default:
			return;
	}
	if (radius >= kImpactNukeSized) return;
	if (TheTerrainLogic->isUnderwater(pos->x, pos->y)) return;
	const Real ground = TheTerrainLogic->getGroundHeight(pos->x, pos->y);
	if (pos->z - ground > kImpactAirborne) return;
	Real r = radius * kScorchShare;
	r = r < kScorchMin ? kScorchMin : r > kScorchMax ? kScorchMax : r;
	const UnsignedInt h = (UnsignedInt)(++self->m_impactCount * 2654435761u) ^ (UnsignedInt)((Int)pos->x * 73856093);
	const Scorches type = (Scorches)(SCORCH_1 + (Int)((h >> 13) % 4));
	// (6/12/2026) with the craters the black mark is laid when its crater is dug (digCrater: at once, on the new ground -
	// a mark laid first stays at the old ground's height); the dirt comes later, a few chunks a second
	if (!self->m_settings.cratersOn())
		TheTerrainRenderObject->addScorch(Vector3(pos->x, pos->y, ground), r, type);
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace && (self->m_impactCount % 100) == 0)
		wsLog("marks: %u scorches laid, %u dents dug, %u wrecks kept", self->m_impactCount, self->m_dentCount, (UnsignedInt)self->m_keptHulks.size());
	if (self->m_settings.cratersOn()) {
		BattleCrater k;
		k.at = *pos;
		k.at.z = ground;
		k.R = kCraterRMin + radius * 0.6f;
		k.R = k.R > kCraterRMax ? kCraterRMax : k.R;
		k.depth = k.R * 0.2f;
		k.depth = k.depth < kCraterDepthMin ? kCraterDepthMin : k.depth > kCraterDepthMax ? kCraterDepthMax : k.depth;
		// (6/12/2026, the owner: "the black mark bigger") it covers its crater and a bit round it
		k.scorchR = k.R * 1.3f > r ? k.R * 1.3f : r;
		k.scorchR = k.scorchR > 70.0f ? 70.0f : k.scorchR;
		k.scorch = (Int)type;
		if (self->m_battleQueue.size() >= kCraterQueueMax) self->m_battleQueue.pop_front();		// (a flood: the oldest give way)
		self->m_battleQueue.push_back(k);
	}
}

/** A battle crater: a bowl (cos^2) of radius R, its rim to kBattleRim radii - into the cells as they are now (a crater in
a crater: deeper), never more than kCraterBelow under the ground as it was before the battle nor kCraterRimMax over it;
by a building's foundations it fades out (15 units from its footprint). Written as the earthworks write (terrainWrite:
the chunks, the map, the cliffs, the drawn cells); what stands there is kept on the ground. */
void GXWorldStream::digCrater(const BattleCrater &k)
{
	const Real R = k.R, depth = k.depth, reach = R * kBattleRim + MAP_XY_FACTOR;		// (a cell more: the smoothing's)
	const Int oi = m_winCx * m_n, oj = m_winCy * m_n;
	const Int i0 = oi + (Int)floorf((k.at.x - reach) / MAP_XY_FACTOR), i1 = oi + (Int)ceilf((k.at.x + reach) / MAP_XY_FACTOR);
	const Int j0 = oj + (Int)floorf((k.at.y - reach) / MAP_XY_FACTOR), j1 = oj + (Int)ceilf((k.at.y + reach) / MAP_XY_FACTOR);
	const Int w = i1 - i0 + 1, h = j1 - j0 + 1;
	if (w <= 0 || h <= 0) return;
	std::vector<Real> z((size_t)w * h);
	if (!terrainRead(i0, j0, w, h, z.data())) return;
	// the buildings near: their footprints keep their ground
	struct Foot { Real x, y, r; };
	std::vector<Foot> feet;
	if (ThePartitionManager != nullptr) {
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&k.at, reach + 80.0f, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
			if (!obj->isKindOf(KINDOF_STRUCTURE)) continue;
			Foot f;
			f.x = obj->getPosition()->x; f.y = obj->getPosition()->y;
			f.r = obj->getGeometryInfo().getBoundingCircleRadius();
			feet.push_back(f);
		}
	}
	const Bool big = R >= kCraterBig;
	Bool any = FALSE;
	std::vector<std::pair<Int, Int> > dirtCells;		// (absolute)
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			const Real x = (Real)(i0 + i - oi) * MAP_XY_FACTOR, y = (Real)(j0 + j - oj) * MAP_XY_FACTOR;
			const Real dx = x - k.at.x, dy = y - k.at.y;
			const Real r = sqrtf(dx * dx + dy * dy) / R;
			if (r >= kBattleRim) continue;
			Real scale = 1.0f;
			for (size_t f = 0; f < feet.size() && scale > 0.0f; ++f) {
				const Real fd = sqrtf((x - feet[f].x) * (x - feet[f].x) + (y - feet[f].y) * (y - feet[f].y)) - feet[f].r;
				const Real fs = fd <= 0.0f ? 0.0f : fd < 15.0f ? fd / 15.0f : 1.0f;
				scale = fs < scale ? fs : scale;
			}
			if (scale <= 0.0f) continue;
			Real &cz = z[(size_t)j * w + i];
			const long long key = cutKey(i0 + i, j0 + j);
			std::unordered_map<long long, Real>::iterator it = m_battleOrig.find(key);
			if (it == m_battleOrig.end()) it = m_battleOrig.insert(std::make_pair(key, cz)).first;
			const Real orig = it->second;
			if (r < 1.0f) {
				const Real c = cosf(r * 3.14159265f * 0.5f), bowl = depth * c * c * scale;
				// its bowl in the ground as it was; already deeper there (an older crater): a little more
				Real target = orig - bowl;
				if (cz - bowl * kCraterRedig < target) target = cz - bowl * kCraterRedig;
				if (target < orig - kCraterBelow) target = orig - kCraterBelow;
				if (target < cz - 0.05f) { cz = target; any = TRUE; }
				if (r < 0.75f && scale > 0.5f) {
					dirtCells.push_back(std::make_pair(i0 + i, j0 + j));
					if (big && r < 0.8f) m_earthCut.insert(std::make_pair(i0 + i, j0 + j));		// (the road over it: gone)
				}
			} else {
				if (r >= kBattleRim) continue;
				Real target = orig + depth * 0.12f * sinf((r - 1.0f) / (kBattleRim - 1.0f) * 3.14159265f) * scale;
				if (target > orig + kCraterRimMax) target = orig + kCraterRimMax;
				if (target > cz + 0.05f && cz >= orig - 0.5f) { cz = target; any = TRUE; }	// (not into an older bowl)
			}
		}
	}
	if (!any) return;
	// one smoothing pass over it (not its outer ring of cells: they meet the ground round it as they are)
	{
		const std::vector<Real> was(z);
		for (Int j = 1; j + 1 < h; ++j) {
			for (Int i = 1; i + 1 < w; ++i) {
				const Real x = (Real)(i0 + i - oi) * MAP_XY_FACTOR, y = (Real)(j0 + j - oj) * MAP_XY_FACTOR;
				const Real dx = x - k.at.x, dy = y - k.at.y;
				if (dx * dx + dy * dy >= (R * kBattleRim) * (R * kBattleRim)) continue;
				const size_t q = (size_t)j * w + i;
				const Real avg = 0.25f * (was[q - 1] + was[q + 1] + was[q - w] + was[q + w]);
				z[q] = 0.6f * was[q] + 0.4f * avg;
			}
		}
	}
	terrainWrite(i0, j0, w, h, z.data(), FALSE);
	++m_dentCount;
	// (6/12/2026, the owner: "the texture is drawn too slowly") its dirt now, into the chunks and the map's cells only (no
	// whole chunk again), drawn with its heights in the same rebuild of the cells (m_terrainNow: not gathered)
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	// (6/12/2026, the owner: the units' craters in the nuke's outer soil, not its grey middle) the burnt soil
	Int dirt = groundClassOf("DirtMediumType1");
	if (dirt < 0) dirt = groundClassOf("DirtMediumType2");
	if (map != nullptr && dirt >= 0 && !dirtCells.empty() && !m_classToTexture.empty()) {
		const UnsignedByte cls = (UnsignedByte)dirt;
		for (size_t d = 0; d < dirtCells.size(); ++d) {
			const Int ai = dirtCells[d].first, aj = dirtCells[d].second;
			const UnsignedInt hh = (UnsignedInt)(ai * 73856093) ^ (UnsignedInt)(aj * 19349663);
			if ((hh % 7) == 0) continue;		// (its edge ragged: now and then a cell left)
			const Int cx = floorDiv(ai, m_n), cy = floorDiv(aj, m_n);
			Chunk *c = const_cast<Chunk *>(terrainChunk(cx, cy));
			if (c == nullptr || c->ground.size() < (size_t)m_n * m_n) continue;
			c->ground[(size_t)(aj - cy * m_n) * m_n + (ai - cx * m_n)] = cls;
			map->streamWriteGround(ai - oi, aj - oj, 1, 1, &cls, m_classToTexture.data(), (Int)m_classToTexture.size());
		}
		if (!m_texturePriority.empty())
			map->streamBlendGround(i0 - oi, j0 - oj, i1 - oi, j1 - oj, m_texturePriority.data(), (Int)m_texturePriority.size());
	}
	m_terrainNow = TRUE;
	if (depth >= kCraterPathDepth) {
		IRegion2D cells;
		cells.lo.x = i0 - oi - 2; cells.lo.y = j0 - oj - 2;
		cells.hi.x = i1 - oi + 2; cells.hi.y = j1 - oj + 2;
		m_battlePaths.push_back(cells);
	}
	if (big) {
		m_battleRoads = TRUE;
		// its trees fall (and stay down)
		if (TheTerrainRenderObject != nullptr) {
			TheTerrainRenderObject->gxToppleTrees(k.at, 0.0f, R * 1.1f, [](void *p, Real x, Real y) -> Bool {
				static_cast<GXWorldStream *>(p)->terrainTreeFelled(x, y);
				return TRUE;
			}, this);
		}
	}
	// what stands there stays on the ground (not the buildings: their foundations hold; nor what flies)
	if (ThePartitionManager != nullptr) {
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&k.at, reach, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
			if (obj->isKindOf(KINDOF_STRUCTURE) || obj->isKindOf(KINDOF_AIRCRAFT) || obj->isKindOf(KINDOF_PROJECTILE) ||
				obj->isAirborneTarget() || obj->isSignificantlyAboveTerrain()) continue;
			Coord3D p = *obj->getPosition();
			p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
			obj->setPosition(&p);
		}
	}
}

/** Every logic frame: a few of the queued craters dug; once a second their dirt, the pathfinder, the roads. */
void GXWorldStream::battleCratersUpdate()
{
	if (!m_settings.cratersOn()) {
		m_battleQueue.clear();
		return;
	}
	const double t0 = wsNow();
	Int dug = 0;
	while (!m_battleQueue.empty() && dug < kCratersPerFrame) {
		const BattleCrater k = m_battleQueue.front();
		m_battleQueue.pop_front();
		digCrater(k);
		// its black mark at once, on the ground as the crater left it (the dirt comes with the next flushes)
		if (TheTerrainRenderObject != nullptr && TheTerrainLogic != nullptr)
			TheTerrainRenderObject->addScorch(Vector3(k.at.x, k.at.y, TheTerrainLogic->getGroundHeight(k.at.x, k.at.y)), k.scorchR, (Scorches)k.scorch);
		++dug;
	}
	const double now = wsNow();
	if (now >= m_battleFlushAt) {
		m_battleFlushAt = now + 1.0;
		battleFlush();
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr || getenv("ZHE_CRATERLOG") != nullptr;
	static double s_worst = 0.0;
	const double ms = (wsNow() - t0) * 1000.0;
	static UnsignedInt s_logged = 0;
	if (s_trace && m_dentCount >= s_logged + 50) {
		s_logged = m_dentCount;
		wsLog("craters: %u dug in all, this frame %d in %.2f ms, %d queued", m_dentCount, dug, ms, (Int)m_battleQueue.size());
	}
	if (s_trace && ms > s_worst + 0.5) {
		s_worst = ms;
		wsLog("craters: %d dug this frame in %.2f ms (worst yet), %d queued, %u in all", dug, ms, (Int)m_battleQueue.size(), m_dentCount);
	}
}

void GXWorldStream::battleFlush()
{
	// the pathfinder: the deep ones' cells
	Pathfinder *pf = TheAI != nullptr ? TheAI->pathfinder() : nullptr;
	if (pf != nullptr) {
		for (size_t k = 0; k < m_battlePaths.size(); ++k) {
			IRegion2D cells = m_battlePaths[k];
			if (!pf->gxUpdateTerrainRegion(cells)) {
				pf->invalidateTerrainCache(&cells);
				if (!m_pathsDirty) m_pathsDue = wsNow();
				m_pathsDirty = TRUE;
				m_pathsFull = TRUE;
			}
		}
	}
	m_battlePaths.clear();
	// the roads over the big ones
	if (m_battleRoads) {
		m_battleRoads = FALSE;
		if (!m_roadsDirty) m_roadDue = wsNow();
		m_roadsDirty = TRUE;
	}
}

/** A hulk's lifetime is up, or it came to rest (its physics' KillWhenRestingOnGround - most tanks' wrecks: they sank
then, 6/12/2026): in the FrontLine it stays (kFrontHulks at most - past them the oldest is killed: it sinks as
always). A falling aircraft's hulk is left to the game. */
Bool GXWorldStream::keepHulk(Object *hulk)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || hulk == nullptr || !self->m_settings.lockedWindow()) return FALSE;
	if (hulk->isKindOf(KINDOF_AIRCRAFT) || hulk->isAirborneTarget() || hulk->isSignificantlyAboveTerrain()) return FALSE;
	std::deque<ObjectID> &kept = self->m_keptHulks;
	// (a hulk has no body of its own: its InactiveBody marks it effectively dead from its birth - that is no sign of it
	// being let go; the ones killed past the cap are in m_hulksLetGo)
	if (self->m_keptSet.count(hulk->getID()) != 0) return TRUE;
	if (self->m_hulksLetGo.count(hulk->getID()) != 0) return FALSE;
	if (kept.size() >= kFrontHulks) {		// (the ones gone meanwhile - crushed, blown away - first)
		std::deque<ObjectID> live;
		for (size_t i = 0; i < kept.size(); ++i) {
			if (TheGameLogic->findObjectByID(kept[i]) != nullptr) live.push_back(kept[i]);
		}
		kept.swap(live);
		self->m_keptSet.clear();
		self->m_keptSet.insert(kept.begin(), kept.end());
		for (auto it = self->m_hulksLetGo.begin(); it != self->m_hulksLetGo.end(); ) {	// (the sunk ones gone)
			if (TheGameLogic->findObjectByID(*it) == nullptr) it = self->m_hulksLetGo.erase(it); else ++it;
		}
	}
	while (kept.size() >= kFrontHulks) {
		Object *old = TheGameLogic->findObjectByID(kept.front());
		self->m_keptSet.erase(kept.front());
		kept.pop_front();
		if (old != nullptr) { self->m_hulksLetGo.insert(old->getID()); old->kill(); }
	}
	kept.push_back(hulk->getID());
	self->m_keptSet.insert(hulk->getID());
	return TRUE;
}

void GXWorldStream::nukeDetonated(const Coord3D *groundPos, Real blastRadius)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || groundPos == nullptr) return;
	self->addCrater(*groundPos, blastRadius);
	// (4/12/2026, the owner: "the nuke's blast on the minimap too") - a red pulse where it fell; its soot stays drawn there
	// (composeMinimap)
	if (TheRadar != nullptr) TheRadar->createEvent(groundPos, RADAR_EVENT_UNDER_ATTACK, 8.0f);
	// 03/12/2026 (the owner: from space, only the nuke - late and muffled): the audio device decides by the eye's height
	if (gxAudioDistantBlast != nullptr) gxAudioDistantBlast(blastRadius);
	if (blastRadius >= kSkyNukeBlastFloor && TheGameLogic != nullptr) {
		BlastWave w;
		w.at = *groundPos;
		w.radius = blastRadius;
		w.start = TheGameLogic->getFrame();
		w.reached = blastRadius;		// (inside it: the rings of skynuke.ini)
		self->m_blastWaves.push_back(w);
		SoundWave sw;
		sw.at = *groundPos;
		sw.start = TheGameLogic->getFrame();
		self->m_soundWaves.push_back(sw);
		W3DWorldSeam::rippleArm(40.0f);	// the world through the seam from now: no target made the frame the ripple starts
		// (5/12/2026, the owner) its flash: the screen white for a moment, the less the farther the eye looks from it (none
		// past ~20 km, nor from space); on real time, eased in and out (GXHorizon::flash - the owner: it was a stutter)
		if (TheScriptEngine != nullptr && TheTacticalView != nullptr && GXHorizon::orbitHeight() <= 0.0f) {
			const Coord3D &eye = TheTacticalView->getPosition();
			const Real dx = eye.x - groundPos->x, dy = eye.y - groundPos->y;
			const Real d = sqrtf(dx * dx + dy * dy);
			const Real kNear = 4000.0f, kFar = 20000.0f;
			const Real strength = d <= kNear ? 0.75f : d >= kFar ? 0.0f : 0.75f * (kFar - d) / (kFar - kNear);
			if (strength > 0.05f) GXHorizon::flash(strength);
		}
	}
}

// The shock wave past the blast: skynuke.ini's rings reach the blast's edge 1.85 s after the landing, 1.6 s after the
// first ring (when this wave starts), 210 units every 0.2 s - on at that speed out to twice the reach
void GXWorldStream::blastWavesUpdate()
{
	const Real kWaveSpeed = 1050.0f;			// units a second (skynuke.ini: 210 every 0.2 s)
	const Real kEdgeAfter = 1.6f;					// s from the first ring to the blast's edge
	for (size_t i = 0; i < m_blastWaves.size();) {
		BlastWave &w = m_blastWaves[i];
		const Real t = (Real)(TheGameLogic->getFrame() - w.start) / (Real)LOGICFRAMES_PER_SECOND - kEdgeAfter;
		Real reach = w.radius + (t > 0.0f ? t * kWaveSpeed : 0.0f);
		if (reach > kBlastHurtReach * w.radius) reach = kBlastHurtReach * w.radius;
		if (reach > w.reached) {
			hurtAroundBlast(w.at, w.radius, w.reached, reach);
			w.reached = reach;
		}
		if (w.reached >= kBlastHurtReach * w.radius) { m_blastWaves[i] = m_blastWaves.back(); m_blastWaves.pop_back(); }
		else ++i;
	}
}

// The sound wave: out from the blast at the speed of sound - ~1400 units a second of game time (343 m/s; the slow motion
// stretches it as all the rest), the dome of skynuke.ini at the same speed. Where it gets to the eye: the nuke's bang (taken
// out of EARTH_FX_SkyNuke, which played it at the flash), louder the nearer; the camera shaken, harder the nearer; and the
// picture rippled (W3DWorldSeam::ripple), the band running away from the blast. Past kSoundReach, or from space: nothing
// (the high eye has its own late rumble: gxAudioDistantBlast).
void GXWorldStream::soundWavesUpdate()
{
	const Real kSoundSpeed = 1400.0f;		// units a second of game time
	const Real kSoundReach = 25000.0f;
	for (size_t i = 0; i < m_soundWaves.size();) {
		const SoundWave &w = m_soundWaves[i];
		const Real r = (Real)(TheGameLogic->getFrame() - w.start) / (Real)LOGICFRAMES_PER_SECOND * kSoundSpeed;
		Bool done = r > kSoundReach || TheTacticalView == nullptr || GXHorizon::orbitHeight() > 0.0f;
		if (!done) {
			const Coord3D eye = TheTacticalView->get3DCameraPosition();
			const Real dx = eye.x - w.at.x, dy = eye.y - w.at.y, dz = eye.z - w.at.z;
			const Real d = sqrtf(dx * dx + dy * dy + dz * dz);
			if (r >= d) {
				done = TRUE;
				const Real nearness = d >= kSoundReach ? 0.0f : 1.0f - d / kSoundReach;		// 1 at the blast, 0 at the reach
				// (7/12/2026, the owner: "shake the picture more, and the bang heard the moment it shakes") the bang AT the
				// listener (in the open world the camera itself - GameAudio update): the ground under the eye was its height
				// away, and the open world's fall-off (gxDistanceGain) took most of it
				if (TheAudio != nullptr) {
					AudioEventRTS bang("ExplosionNeutron");
					const Coord3D *ear = TheAudio->getListenerPosition();
					bang.setPosition(ear != nullptr ? ear : &eye);
					bang.setVolume(0.5f + 0.5f * nearness);
					TheAudio->addAudioEvent(&bang);
				}
				const Coord3D &look = TheTacticalView->getPosition();
				TheTacticalView->shake(&look, d < 9000.0f ? View::SHAKE_SEVERE : d < 16000.0f ? View::SHAKE_STRONG : View::SHAKE_NORMAL);
				// the old shake moves the camera a few units for a quarter second - nothing seen from a height; the camera
				// shaker turns it (degrees: a jitter of up to 1.5x that on each axis, every frame), at the eye with a reach far
				// past any flight of the camera in its life so its own fall-off is nil, dying out over 1.5-3 s
				TheTacticalView->Add_Camera_Shake(eye, 100000.0f, 1500.0f + 1500.0f * nearness, 0.3f + 1.2f * nearness);
				// the blast's way on the screen, from the eye's own axes (behind the eye too): right is +x, ahead is up (-y)
				const Real fx = look.x - eye.x, fy = look.y - eye.y, fl = sqrtf(fx * fx + fy * fy);
				const Real ux = fl > 1.0f ? fx / fl : 1.0f, uy = fl > 1.0f ? fy / fl : 0.0f;
				const Real bx = w.at.x - eye.x, by = w.at.y - eye.y;
				const Real side = bx * uy - by * ux, ahead = bx * ux + by * uy;
				W3DWorldSeam::ripple(0.35f + 0.65f * nearness, side, -ahead);
				wsLog("sky nuke: the sound wave at the eye, %.0f away", d);
			}
		}
		if (done) { m_soundWaves[i] = m_soundWaves.back(); m_soundWaves.pop_back(); }
		else ++i;
	}
}

// ------------------------------------------------------------------------------------------------ the nuke from the sky
void GXWorldStream::skyNukeUpdate()
{
	static const ThingTemplate *s_bomb = nullptr;
	static Bool s_looked = FALSE;
	if (!s_looked && TheThingFactory != nullptr) {
		s_bomb = TheThingFactory->findTemplate(AsciiString(kSkyNukeBomb), FALSE);
		s_looked = TRUE;
	}
	if (TheGameLogic != nullptr && !m_blastWaves.empty()) blastWavesUpdate();
	if (TheGameLogic != nullptr && !m_soundWaves.empty()) soundWavesUpdate();
	// the blast marks spreading with their shock waves (craterMarkRadius), every other frame; whole: done
	if (TheGameLogic != nullptr && TheTerrainRenderObject != nullptr && (TheGameLogic->getFrame() & 1u) == 0) {
		fellTreesUpdate();
		for (size_t i = 0; i < m_craters.size(); ++i) {
			Crater &k = m_craters[i];
			if (k.groundPainted >= 0.0f) craterGroundStep(k);
			if (k.markStart == 0) continue;
			const Real r = craterMarkRadius(k);
			const Real full = k.radius * 2.7f;
			if (r >= full) k.markStart = 0;
			TheTerrainRenderObject->gxSetBlastMarkRadius(craterMarkSeed(k), r);
		}
	}
	if (s_bomb == nullptr || TheGameLogic == nullptr || TheTerrainLogic == nullptr) return;
	// the owner (28/11/2026): no timer - every builder's nuke is ready, always. (A builder made as the world starts never
	// started its power's countdown: its ready frame stayed "never", and the power gave up before the rocket was made)
	if ((TheGameLogic->getFrame() & 7u) == 0 && ThePlayerList != nullptr && ThePlayerList->getLocalPlayer() != nullptr) {
		const UnsignedInt now = TheGameLogic->getFrame();
		for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
			if (o->getControllingPlayer() != ThePlayerList->getLocalPlayer() || inPocket(o->getPosition())) continue;
			SpecialPowerModuleInterface *sp = o->findSpecialPowerModuleInterface(SPECIAL_BATTLESHIP_BOMBARDMENT);
			if (sp != nullptr && sp->getReadyFrame() > now) sp->setReadyFrame(now);
		}
	}
	// ZHE_TESTSKYNUKE=<seconds>: a test aid - the player's builder fires its nuke 500 m ahead of the camera at that
	// second, as a click on its button and the ground would
	{
		static const Int s_test = getenv("ZHE_TESTSKYNUKE") != nullptr ? atoi(getenv("ZHE_TESTSKYNUKE")) : 0;
		static UnsignedInt s_start = 0;
		if (s_start == 0) s_start = TheGameLogic->getFrame() + 1;
		if (s_test > 0 && TheGameLogic->getFrame() + 1 - s_start == (UnsignedInt)(s_test * LOGICFRAMES_PER_SECOND) && TheTacticalView != nullptr) {
			Bool fired = FALSE;
			for (Object *o = TheGameLogic->getFirstObject(); o != nullptr && !fired; o = o->getNextObject()) {
				if (o->getControllingPlayer() != ThePlayerList->getLocalPlayer()) continue;
				SpecialPowerModuleInterface *sp = o->findSpecialPowerModuleInterface(SPECIAL_BATTLESHIP_BOMBARDMENT);
				if (sp == nullptr) continue;
				Coord3D at = TheTacticalView->getPosition();
				// (ZHE_TESTSKYNUKE_DX: how far east of the camera's spot, units - 0: where it looks; default 2000)
				at.x += getenv("ZHE_TESTSKYNUKE_DX") != nullptr ? (Real)atof(getenv("ZHE_TESTSKYNUKE_DX")) : 2000.0f;
				at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
				wsLog("sky nuke: test - %s fires at %.0f,%.0f (ready %d, weapon %s)", o->getTemplate()->getName().str(), at.x, at.y,
					(Int)sp->isReady(), TheWeaponStore->findWeaponTemplate("EARTH_SkyNukeWeapon") != nullptr ? "found" : "MISSING");
				sp->doSpecialPowerAtLocation(&at, 0.0f, 0);
				Int made = 0;
				for (Object *b = TheGameLogic->getFirstObject(); b != nullptr; b = b->getNextObject())
					if (b->getTemplate()->getName() == kSkyNukeBomb) ++made;
				wsLog("sky nuke: test - %d rocket(s) right after", made);
				fired = TRUE;
			}
			if (!fired) wsLog("sky nuke: test - no builder of the player's has the nuke");
		}
	}
	// the radiation pools on the ground, wherever a crater has lowered it since they were laid (the owner: they hung over
	// the bowl or sank in it) - a few times a second, while there are craters
	if (!m_craters.empty() && (TheGameLogic->getFrame() & 7u) == 4) {
		for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
			const AsciiString &what = o->getTemplate()->getName();		// (and the fires and smoke left in it: skynuke.ini)
			if (what != "NukeRadiationFieldWeapon" && what != "EARTH_RadiationPatch" && what != "EARTH_CraterFire" && what != "EARTH_CraterSmoke" &&
					what != "EARTH_CraterSmoulder" && what != "EARTH_CraterEmbers" && what != "EARTH_NukeGroundFire") continue;
			Coord3D p = *o->getPosition();
			const Real ground = TheTerrainLogic->getGroundHeight(p.x, p.y);
			if (fabsf(p.z - ground) > 2.0f) { p.z = ground; o->setPosition(&p); }
		}
	}
	// the rockets in flight; one that has died has landed (its height death): the slow motion (the owner: as it lands,
	// not as it is fired). The value: it was seen dead already.
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		// (by name: a map.ini template and the one an object was made from need not be the same pointer)
		if (o->getTemplate() != s_bomb && o->getTemplate()->getName() != kSkyNukeBomb) continue;
		std::map<ObjectID, Real>::iterator it = m_skyNukes.find(o->getID());
		if (it == m_skyNukes.end()) {
			it = m_skyNukes.insert(std::make_pair(o->getID(), 0.0f)).first;
			const Object *by = TheGameLogic->findObjectByID(o->getProducerID());
			wsLog("sky nuke: launched (id %u) by %s %u at %.0f,%.0f", (UnsignedInt)o->getID(), by != nullptr ? by->getTemplate()->getName().str() : "-",
				(UnsignedInt)o->getProducerID(), by != nullptr ? by->getPosition()->x : 0.0f, by != nullptr ? by->getPosition()->y : 0.0f);
		}
		if (s_trace && TheGameLogic->getFrame() % (2 * LOGICFRAMES_PER_SECOND) == 0)
			wsLog("sky nuke: in flight at %.0f,%.0f,%.0f", o->getPosition()->x, o->getPosition()->y, o->getPosition()->z);
		if (o->isEffectivelyDead() && it->second == 0.0f) {
			it->second = 1.0f;
			slowMotionStart();
			wsLog("sky nuke: landed at %.0f,%.0f", o->getPosition()->x, o->getPosition()->y);
			// THE NUKE'S LOOK (7/12/2026): the mushroom of the style chosen before the game (GXWorldSettings::nukeStyle), at
			// the blast's own scale (skynuke.ini: the slow death's GXFXScale); the rest of the blast is EARTH_FX_SkyNuke's
			{
				const Bool suction = m_settings.nukeStyle == GXWorldSettings::NUKE_SUCTION;
				const FXList *look = TheFXListStore != nullptr ? TheFXListStore->findFXList(suction ? "EARTH_FX_SkyNukeSuction" : "EARTH_FX_SkyNukeClassic") : nullptr;
				if (look != nullptr) {
					Coord3D at = *o->getPosition();
					at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
					const Real oldScale = g_gxFXScale;
					g_gxFXScale = 5.0f;
					FXList::doFXPos(look, &at);
					g_gxFXScale = oldScale;
				}
				wsLog("sky nuke: look %s (%s)", suction ? "suction" : "classic", look != nullptr ? "found" : "MISSING");
			}
			// THE GROUND ON FIRE (7/12/2026, the owner: "after the shock wave a wave of fire, then the burning a MiG or an
			// Inferno cannon leaves - that one is the finest"): the fire wave is skynuke.ini's (EARTH_NukeFireWave/Ring); here
			// kNukeGroundFires patches of the Inferno cannon's ground fire (EARTH_NukeGroundFire, harmless) spread over the
			// blast on a golden-angle spiral - no random draw, the same on every machine; each lights 1.5..3 s on (its
			// particles' InitialDelay), after the wave has passed. A fixed count: no stutter however many buildings stand.
			{
				static const ThingTemplate *s_groundFire = nullptr;
				if (s_groundFire == nullptr) s_groundFire = TheThingFactory->findTemplate(AsciiString("EARTH_NukeGroundFire"), FALSE);
				Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
				if (civ == nullptr) civ = ThePlayerList->getNeutralPlayer();
				const Int kNukeGroundFires = 18;
				const Real kNukeReach = 1890.0f;		// (skynuke.ini: the blast's reach)
				const Real turn = fmodf(o->getPosition()->x * 0.013f + o->getPosition()->y * 0.007f, 6.2832f);
				Int lit = 0;
				for (Int i = 0; s_groundFire != nullptr && civ != nullptr && i < kNukeGroundFires; ++i) {
					const Real a = turn + 2.39996f * (Real)i;
					const Real r = kNukeReach * (0.25f + 0.7f * sqrtf(((Real)i + 0.5f) / (Real)kNukeGroundFires));
					Coord3D p = *o->getPosition();
					p.x += r * cosf(a);
					p.y += r * sinf(a);
					p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
					Object *fire = TheThingFactory->newObject(s_groundFire, civ->getDefaultTeam());
					if (fire != nullptr) { fire->setPosition(&p); ++lit; }
				}
				wsLog("sky nuke: %d ground fire(s)", lit);
			}
		}
	}
	// gone (a world end, a kill elsewhere): forgotten
	for (std::map<ObjectID, Real>::iterator it = m_skyNukes.begin(); it != m_skyNukes.end();) {
		if (TheGameLogic->findObjectByID(it->first) == nullptr) it = m_skyNukes.erase(it); else ++it;
	}
}

/** The buildings past the blast, out to kBlastHurtReach times its reach: left standing with their health brought down to
a share that grows with the distance (the owner, 28/11/2026: from destroyed straight to yellow was too sharp) - 4 % at the
blast's edge (red, burning), under 10 % (red) for the first ~600 units, yellow to about twice the reach, 85 % at the end.
A building already lower is not touched. Unresisted, so the share is what shows, whatever its armour. */
void GXWorldStream::hurtAroundBlast(const Coord3D &ground, Real blastRadius, Real from, Real to)
{
	Int hurt = 0;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (!o->isKindOf(KINDOF_STRUCTURE) || o->isEffectivelyDead() || inPocket(o->getPosition())) continue;
		BodyModuleInterface *body = o->getBodyModule();
		if (body == nullptr) continue;
		const Real dx = o->getPosition()->x - ground.x, dy = o->getPosition()->y - ground.y;
		const Real d = sqrtf(dx * dx + dy * dy);
		if (d <= from || d > to || d <= blastRadius || d > kBlastHurtReach * blastRadius) continue;
		const Real u = (d - blastRadius) / ((kBlastHurtReach - 1.0f) * blastRadius);
		const Real share = 0.04f + 0.81f * powf(u, 1.8f);
		const Real most = body->getHealth() - share * body->getMaxHealth();
		if (most <= 0.0f) continue;
		DamageInfo info;
		info.in.m_damageType = DAMAGE_UNRESISTABLE;
		info.in.m_deathType = DEATH_NORMAL;
		info.in.m_sourceID = INVALID_ID;
		info.in.m_amount = most;
		o->attemptDamage(&info);
		++hurt;
		// SET ON FIRE (7/12/2026, the owner: "a burning like China's MiGs' napalm, on some buildings but not all, so it does
		// not stutter"): one building in three the wave hurts, the nearer half of its reach, at most kBlastFiresMost a
		// blast - a fire of its own on it (skynuke.ini EARTH_BuildingFire: napalm flames and smoke, harmless, out in a minute)
		static UnsignedInt s_firesFrame = 0;
		static Int s_fires = 0;
		// (7/12/2026, the owner after a test: "some buildings, not all, and longer; I see no flames, a fiery opaque mass") -
		// over the whole reach now, two smaller fires apart on the building's footprint (flames, not one blob); no cap on how
		// many (the owner: "take away all the limits at the nuke" - every third building hurt burns); out in 90..150 s
		const Int kBlastFiresMost = 1000000;
		const UnsignedInt frameNow = TheGameLogic->getFrame();
		if (frameNow - s_firesFrame > (UnsignedInt)(10 * LOGICFRAMES_PER_SECOND)) s_fires = 0;
		s_firesFrame = frameNow;
		if (s_fires < kBlastFiresMost && ((UnsignedInt)o->getID() % 3u) == 0u) {
			static const ThingTemplate *s_fire = nullptr;
			if (s_fire == nullptr) s_fire = TheThingFactory->findTemplate(AsciiString("EARTH_BuildingFire"), FALSE);
			Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
			if (civ == nullptr) civ = ThePlayerList->getNeutralPlayer();
			const GeometryInfo &geo = o->getGeometryInfo();
			const Real a = o->getOrientation();
			const Real reachX = geo.getMajorRadius() * 0.45f, reachY = (geo.getMinorRadius() > 0.0f ? geo.getMinorRadius() : geo.getMajorRadius()) * 0.3f;
			for (Int k = 0; k < 2 && s_fire != nullptr && civ != nullptr; ++k) {
				Object *fire = TheThingFactory->newObject(s_fire, civ->getDefaultTeam());
				if (fire == nullptr) break;
				const Real lx = k == 0 ? reachX : -reachX, ly = k == 0 ? reachY : -reachY;
				Coord3D at = *o->getPosition();
				at.x += lx * cosf(a) - ly * sinf(a);
				at.y += lx * sinf(a) + ly * cosf(a);
				at.z += geo.getMaxHeightAbovePosition() * (k == 0 ? 0.6f : 0.4f);
				fire->setPosition(&at);
			}
			++s_fires;
		}
	}
	if (hurt > 0) wsLog("sky nuke: the shock wave at %.0f - %d building(s) hurt", to, hurt);
}

void GXWorldStream::slowMotionStart()
{
	if (TheFramePacer == nullptr) return;
	if (!m_slowOn) {
		m_slowPrevFps = TheFramePacer->getLogicTimeScaleFps();
		m_slowPrevEnabled = TheFramePacer->isLogicTimeScaleEnabled();
	}
	m_slowOn = TRUE;
	m_slowSince = wsNow();
	TheFramePacer->setLogicTimeScaleFps((Int)LOGICFRAMES_PER_SECOND / kSlowMotionFactor);
	TheFramePacer->enableLogicTimeScale(TRUE);
}

void GXWorldStream::slowMotionUpdate()
{
	if (!m_slowOn || TheFramePacer == nullptr) return;
	const double t = wsNow() - m_slowSince;
	if (t >= kSlowMotionSeconds) { slowMotionEnd(); return; }
	// the last stretch eased back to full speed
	const Int full = m_slowPrevEnabled && m_slowPrevFps > 0 ? m_slowPrevFps : (Int)LOGICFRAMES_PER_SECOND;
	const Int slow = (Int)LOGICFRAMES_PER_SECOND / kSlowMotionFactor;
	const double ease = kSlowMotionSeconds - kSlowMotionEase;
	const Int fps = t <= ease ? slow : slow + (Int)((full - slow) * (t - ease) / kSlowMotionEase);
	if (fps != TheFramePacer->getLogicTimeScaleFps()) TheFramePacer->setLogicTimeScaleFps(fps);
}

void GXWorldStream::slowMotionEnd()
{
	if (!m_slowOn) return;
	m_slowOn = FALSE;
	if (TheFramePacer == nullptr) return;
	TheFramePacer->setLogicTimeScaleFps(m_slowPrevFps > 0 ? m_slowPrevFps : (Int)LOGICFRAMES_PER_SECOND);
	TheFramePacer->enableLogicTimeScale(m_slowPrevEnabled);
}

Bool GXWorldStream::insideBlastZone(double ax, double ay) const
{
	for (size_t k = 0; k < m_craters.size(); ++k) {
		const double dx = ax - m_craters[k].ax, dy = ay - m_craters[k].ay, r = craterMarkFull(m_craters[k]);
		if (dx * dx + dy * dy < r * r) return TRUE;
	}
	return FALSE;
}

Bool GXWorldStream::insideCrater(double ax, double ay) const
{
	for (size_t k = 0; k < m_craters.size(); ++k) {
		const double dx = ax - m_craters[k].ax, dy = ay - m_craters[k].ay, r = m_craters[k].radius * kCraterClear;
		if (dx * dx + dy * dy < r * r) return TRUE;
	}
	return FALSE;
}

/// a smooth value noise over the ground's cells (absolute), 0..1, in blobs ~7 cells across (two octaves) - craterChunk's
/// patchy zone edges; the same for a cell however its chunk is cut
static Real craterBlobNoise(long long gx, long long gy, Int salt)
{
	auto hash = [salt](long long x, long long y) -> Real {
		unsigned long long h = (unsigned long long)(x * 7919LL + y * 104729LL + salt * 15485863LL) * 0x9E3779B97F4A7C15ULL;
		h ^= h >> 29;
		return (Real)((h >> 11) & 0xFFFF) / 65536.0f;
	};
	auto octave = [&hash](double x, double y) -> Real {
		const long long ix = (long long)floor(x), iy = (long long)floor(y);
		Real fx = (Real)(x - (double)ix), fy = (Real)(y - (double)iy);
		fx = fx * fx * (3.0f - 2.0f * fx);
		fy = fy * fy * (3.0f - 2.0f * fy);
		const Real a = hash(ix, iy), b = hash(ix + 1, iy), c = hash(ix, iy + 1), d = hash(ix + 1, iy + 1);
		return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
	};
	const Real v = 0.7f * octave((double)gx / 7.0, (double)gy / 7.0) + 0.3f * octave((double)gx / 2.5 + 31.0, (double)gy / 2.5 + 17.0);
	// spread to 0..1 again (a sum of two is bunched in the middle)
	const Real s = (v - 0.5f) * 1.8f + 0.5f;
	return s < 0.0f ? 0.0f : s > 1.0f ? 1.0f : s;
}

void GXWorldStream::craterZoneClasses(Int zoneClass[kCraterZones]) const
{
	auto classOf = [&](const char *name) -> Int {
		for (size_t i = 0; i < m_groundClasses.size(); ++i) {
			if (m_groundClasses[i] == name && i < m_classToTexture.size() && m_classToTexture[i] >= 0) return (Int)i;
		}
		return -1;
	};
	zoneClass[0] = classOf("DirtMediumType2");
	zoneClass[1] = classOf("DirtMediumType1");
	zoneClass[2] = classOf("GrassMediumType23brown");
	if (zoneClass[0] < 0) zoneClass[0] = classOf("RocksMediumType1");
	if (zoneClass[2] < 0) zoneClass[1] = zoneClass[2] = -1;		// an old server: no zones, as before
	// (the owner, 28/11/2026: the scorched grass's tile repeated plainly over the whole ring - it is not painted any more;
	// the blast mark's soot burns that ring instead, BaseHeightMap::gxAddBlastMark)
	zoneClass[2] = -1;
}

/// how burnt a ground class is (a cell keeps the more burnt one: overlapping craters); 0: none of the zones'
static Int craterZoneRank(Int cls, const Int zoneClass[kCraterZones])
{
	for (Int z = 0; z < kCraterZones; ++z) {
		if (cls >= 0 && zoneClass[z] == cls) return kCraterZones - z;
	}
	return 0;
}

/** The class a crater leaves at a cell (r: its distance in the crater's radii; dx, dy: from its middle, units; gx, gy:
the cell, absolute), -1: none. The zones' edges ragged (an angular noise of the crater's own) and patchy (28/11/2026, the
owner: the band was a speckle of single cells - now a smooth noise of blobs ~7 cells across, so the zones meet in patches) */
static Int craterCellClass(Real r, double dx, double dy, long long gx, long long gy, const Real phase[3], const Int zoneClass[kCraterZones])
{
	const Real a = (Real)atan2(dy, dx);
	const Real re = r / (1.0f + 0.10f * sinf(3.0f * a + phase[0]) + 0.07f * sinf(7.0f * a + phase[1]) +
		0.05f * sinf(13.0f * a + phase[2]));
	for (Int zone = 0; zone < kCraterZones; ++zone) {
		const Real edge = kCraterZoneEdge[zone], lo = edge - kCraterZoneBand * 0.5f, hi = edge + kCraterZoneBand * 0.5f;
		const Real chance = craterBlobNoise(gx, gy, zone);
		if (re < lo || (re < hi && chance < (hi - re) / kCraterZoneBand)) return zoneClass[zone];
	}
	return -1;
}

void GXWorldStream::craterChunk(Chunk *c)
{
	if (c->cratersDone >= m_craters.size() && c->cratersGroundDone >= m_craters.size()) return;
	const double cu = (double)m_n * MAP_XY_FACTOR;
	const double cx0 = c->cx * cu, cy0 = c->cy * cu;
	// THE GROUND: three zones (chunkgen.py G_BURNT, G_DIRT, G_SCORCHED; the first and last are in no chunk) - ash in
	// the middle, burnt soil around it, scorched grass outside - their edges ragged (an angular noise of the crater's
	// own) and patchy (each cell taken with a chance falling off across a band), so no edge is a circle. A cell keeps
	// what is more burnt (overlapping craters). A server without the classes: bare rock in the middle only.
	Int zoneClass[kCraterZones];
	craterZoneClasses(zoneClass);
	const Int n = c->n;
	// (6/12/2026, the owner: the nuke's dirt was painted at the blast's moment, past where the blast had got) the heights
	// at once, the ground of a crater only once it is due (its black mark spread first) - in order: one not due yet holds
	// the later ones back
	size_t groundLimit = c->cratersGroundDone;
	while (groundLimit < m_craters.size() && craterGroundDue(m_craters[groundLimit])) ++groundLimit;
	const size_t from = c->cratersDone < c->cratersGroundDone ? c->cratersDone : c->cratersGroundDone;
	for (size_t k = from; k < m_craters.size(); ++k) {
		const Crater &cr = m_craters[k];
		const Bool digIt = k >= c->cratersDone;
		const Bool hasGround = k >= c->cratersGroundDone && k < groundLimit && c->ground.size() >= (size_t)n * n;
		if (!digIt && !hasGround) continue;
		const double reach = cr.radius * kCraterGroundReach;
		if (cr.ax + reach < cx0 || cr.ax - reach > cx0 + cu || cr.ay + reach < cy0 || cr.ay - reach > cy0 + cu) continue;
		Real phase[3];
		craterPhases(cr, phase);
		for (Int j = 0; j < n; ++j) {
			for (Int i = 0; i < n; ++i) {
				const double dx = cx0 + i * MAP_XY_FACTOR - cr.ax, dy = cy0 + j * MAP_XY_FACTOR - cr.ay;
				const Real r = (Real)(sqrt(dx * dx + dy * dy) / cr.radius);
				if (r >= kCraterGroundReach) continue;
				if (digIt && r < kCraterRim) {
					Real &z = c->heights[(size_t)j * n + i];
					if (r < 1.0f) {
						const Real s = cosf(r * 3.14159265f * 0.5f);
						z -= cr.depth * s * s;
					} else {
						z += cr.depth * 0.15f * sinf((r - 1.0f) / (kCraterRim - 1.0f) * 3.14159265f);
					}
				}
					if (!hasGround) continue;
				const Int cls = craterCellClass(r, dx, dy, (long long)c->cx * n + i, (long long)c->cy * n + j, phase, zoneClass);
				UnsignedByte &g = c->ground[(size_t)j * n + i];
				if (cls >= 0 && craterZoneRank(cls, zoneClass) > craterZoneRank((Int)g, zoneClass)) g = (UnsignedByte)cls;
			}
		}
	}
	c->cratersDone = m_craters.size();
	c->cratersGroundDone = groundLimit;
}

Bool GXWorldStream::craterGroundDue(const Crater &k) const
{
	return k.groundPainted < 0.0f;
}

/** (5/12/2026, the owner: "the burnt ground painted along with the shock wave") a nuke's dirt, every other frame: the
cells of the window between where it was painted to and where the wave is now - into their chunks and the map's cells
(as digCrater: no chunk written again), blended and redrawn in tiles round the ring only. Whole (the wave past its
outer zone): the chunks under it take it as theirs (craterChunk) - those out of the window too. */
void GXWorldStream::craterGroundStep(Crater &k)
{
	static const Real kGroundBehind = 60.0f;		// units behind the fire wave's edge (craterFireEdge): under its outer flames
	static const Int kBlendTile = 32, kDrawTile = 64;
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	const Real t = TheGameLogic != nullptr ? (Real)(TheGameLogic->getFrame() - k.waveStart) / (Real)LOGICFRAMES_PER_SECOND : 1.0e6f;
	// (8/12/2026, the owner: the painted ground popped in after the fire had gone) under the flames' edge, on at the wave's
	// pace once they are out (the last band, and a mark larger than the flames' reach)
	const Real wave = craterWaveReach(t), fire = craterFireEdge(t) + 1050.0f * (t > 6.5f ? t - 6.5f : 0.0f);
	Real to = ((fire < wave ? fire : wave) - kGroundBehind) / k.radius;
	const Bool canPaint = map != nullptr && !m_classToTexture.empty() && m_n > 0;
	const Bool whole = to >= kCraterGroundReach || !canPaint;
	if (to > kCraterGroundReach) to = kCraterGroundReach;
	const double cu = (double)m_n * MAP_XY_FACTOR;
	const Int oi = m_winCx * m_n, oj = m_winCy * m_n;
	std::set<std::pair<Int, Int> > blendTiles, drawTiles;
	if (canPaint && to > k.groundPainted) {
		Int zoneClass[kCraterZones];
		craterZoneClasses(zoneClass);
		Real phase[3];
		craterPhases(k, phase);
		const double rIn = (double)k.groundPainted * k.radius, rOut = (double)to * k.radius;
		const Int gi0 = (Int)floor((k.ax - rOut) / MAP_XY_FACTOR), gi1 = (Int)ceil((k.ax + rOut) / MAP_XY_FACTOR);
		const Int gj0 = (Int)floor((k.ay - rOut) / MAP_XY_FACTOR), gj1 = (Int)ceil((k.ay + rOut) / MAP_XY_FACTOR);
		for (Int gj = gj0; gj <= gj1; ++gj) {
			const double dy = gj * MAP_XY_FACTOR - k.ay;
			for (Int gi = gi0; gi <= gi1; ++gi) {
				const double dx = gi * MAP_XY_FACTOR - k.ax, d2 = dx * dx + dy * dy;
				if (d2 < rIn * rIn || d2 >= rOut * rOut) continue;
				const Int cls = craterCellClass((Real)(sqrt(d2) / k.radius), dx, dy, gi, gj, phase, zoneClass);
				if (cls < 0) continue;
				const Int cx = floorDiv(gi, m_n), cy = floorDiv(gj, m_n);
				Chunk *c = const_cast<Chunk *>(terrainChunk(cx, cy));
				if (c == nullptr || c->ground.size() < (size_t)m_n * m_n) continue;
				UnsignedByte &g = c->ground[(size_t)(gj - cy * m_n) * m_n + (gi - cx * m_n)];
				if (craterZoneRank(cls, zoneClass) <= craterZoneRank((Int)g, zoneClass)) continue;
				g = (UnsignedByte)cls;
				map->streamWriteGround(gi - oi, gj - oj, 1, 1, &g, m_classToTexture.data(), (Int)m_classToTexture.size());
				blendTiles.insert(std::make_pair(floorDiv(gi, kBlendTile), floorDiv(gj, kBlendTile)));
				drawTiles.insert(std::make_pair(floorDiv(gi, kDrawTile), floorDiv(gj, kDrawTile)));
			}
		}
		k.groundPainted = to;
	}
	if (whole) {
		k.groundPainted = -1.0f;
		// the chunks under it: theirs now (the window's: what this missed - one come into it meanwhile - written too)
		const double reach = k.radius * kCraterGroundReach;
		std::vector<UnsignedByte> was;
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			Chunk *c = it->second;
			const double cx0 = c->cx * cu, cy0 = c->cy * cu;
			if (k.ax + reach < cx0 || k.ax - reach > cx0 + cu || k.ay + reach < cy0 || k.ay - reach > cy0 + cu) continue;
			const Bool shown = canPaint && c->applied && inWindow(c->cx, c->cy) && c->n == m_n && c->ground.size() >= (size_t)m_n * m_n;
			if (shown) was = c->ground;
			craterChunk(c);
			if (!shown || was == c->ground) continue;
			map->streamWriteGround(c->cx * m_n - oi, c->cy * m_n - oj, m_n, m_n, c->ground.data(), m_classToTexture.data(), (Int)m_classToTexture.size());
			for (Int tj = floorDiv(c->cy * m_n, kBlendTile); tj <= floorDiv(c->cy * m_n + m_n - 1, kBlendTile); ++tj)
				for (Int ti = floorDiv(c->cx * m_n, kBlendTile); ti <= floorDiv(c->cx * m_n + m_n - 1, kBlendTile); ++ti) blendTiles.insert(std::make_pair(ti, tj));
			for (Int tj = floorDiv(c->cy * m_n, kDrawTile); tj <= floorDiv(c->cy * m_n + m_n - 1, kDrawTile); ++tj)
				for (Int ti = floorDiv(c->cx * m_n, kDrawTile); ti <= floorDiv(c->cx * m_n + m_n - 1, kDrawTile); ++ti) drawTiles.insert(std::make_pair(ti, tj));
		}
	}
	if (blendTiles.empty() || map == nullptr) return;
	if (!m_texturePriority.empty()) {
		for (std::set<std::pair<Int, Int> >::const_iterator it = blendTiles.begin(); it != blendTiles.end(); ++it) {
			const Int x0 = it->first * kBlendTile - oi, y0 = it->second * kBlendTile - oj;
			map->streamBlendGround(x0 - 1, y0 - 1, x0 + kBlendTile, y0 + kBlendTile, m_texturePriority.data(), (Int)m_texturePriority.size());
		}
	}
	for (std::set<std::pair<Int, Int> >::const_iterator it = drawTiles.begin(); it != drawTiles.end(); ++it) {
		IRegion2D cells;
		cells.lo.x = it->first * kDrawTile - oi - 2; cells.lo.y = it->second * kDrawTile - oj - 2;
		cells.hi.x = cells.lo.x + kDrawTile + 3; cells.hi.y = cells.lo.y + kDrawTile + 3;
		m_terrainCells.push_back(cells);
	}
	m_terrainDirty = TRUE;
	m_terrainNow = TRUE;
}

void GXWorldStream::craterPhases(const Crater &k, Real phase[3])
{
	unsigned long long h = (unsigned long long)((long long)k.ax * 73856093LL ^ (long long)k.ay * 19349663LL);
	for (Int p = 0; p < 3; ++p) {
		h = h * 6364136223846793005ULL + 1442695040888963407ULL;
		phase[p] = (Real)((h >> 40) & 0xFFFF) / 65536.0f * 6.2831853f;
	}
}

void GXWorldStream::addCraterScorches(const Crater &k)
{
	if (TheTerrainRenderObject == nullptr || TheTerrainLogic == nullptr) return;
	const double cu = (double)m_n * MAP_XY_FACTOR;
	const Real x = (Real)(k.ax - m_winCx * cu), y = (Real)(k.ay - m_winCy * cu);
	const Real extent = (Real)(m_window * cu);
	if (x < -k.radius * 2.0f || y < -k.radius * 2.0f || x > extent + k.radius * 2.0f || y > extent + k.radius * 2.0f) return;
	const Vector3 at(x, y, TheTerrainLogic->getGroundHeight(x, y));
	// black in the middle (two layers, each its own type, so neither is taken for a duplicate), and patches around the
	// burnt soil at the crater's own angles and sizes - no black circle over the ragged zones
	// (the owner, 28/11/2026: "the real black trace of the blast" - three layers over the whole bowl now; a mark this big
	// was never drawn before: it did not fit the scorch buffer - BaseHeightMap's big marks take every s-th cell now)
	// (the owner, 28/11/2026, again: "a better effect on the ground" - the game's little scorches blown up to a crater's size
	// were flat cartoon blots; now one blast mark of its own, BaseHeightMap::gxAddBlastMark: a soot-black core, a ragged
	// edge and rays thrown out, out to 1.5 radii, turned by the crater's place)
	TheTerrainRenderObject->gxAddBlastMark(at, craterMarkRadius(k), craterMarkSeed(k));
}

UnsignedInt GXWorldStream::craterMarkSeed(const Crater &k)
{
	const unsigned long long h = (unsigned long long)((long long)k.ax * 19349663LL ^ (long long)k.ay * 73856093LL);
	return (UnsignedInt)(h >> 17);
}

// (1.5 -> 1.9 radii: it burns the ring the scorched grass tile used to cover; the dozer's nuke 2.7: its black reaches past
// the blast's own reach, where the buildings were destroyed (the owner: wrecks stood on green grass), and the soot thins
// out across the damaged ring beyond). The dozer's spreads with the shock wave (the owner, 28/11/2026: all black to the
// edge at once, the wave not there yet): its dark edge (~0.69 of the mark's radius) where the wave is - 1050 units a
// second, 0.25 s out when the crater is dug (skynuke.ini's rings)
Real GXWorldStream::craterMarkFull(const Crater &k)
{
	return k.radius * (k.radius >= kSkyNukeBlastFloor * kCraterShareBig * 0.99f ? 2.7f : 1.9f);
}

// THE FOREST FLATTENED (28/11/2026, the owner: the shock wave knocks the trees down too): every tree out to 0.6 of the
// blast mark goes down as the wave gets to it, then fewer and fewer to the mark's edge (a fifth there) - torn, uneven.
// Which ones: a hash of the tree's place, so a tree streamed in again after a shift is left out the same (felledTree).
static const Real kFellAll = 0.6f;			///< all of them inside this share of the mark
static const Real kFellEdge = 0.2f;		///< the share of them at the mark's edge
static const Real kFellReach = 1.05f;	///< out to this share of the mark (its soot fades past its radius)

Bool GXWorldStream::craterFells(const Crater &k, double ax, double ay)
{
	const Real full = craterMarkFull(k) * kFellReach;
	const double dx = ax - k.ax, dy = ay - k.ay;
	const Real d = (Real)sqrt(dx * dx + dy * dy);
	if (d >= full) return FALSE;
	const Real u = d / full;
	if (u <= kFellAll) return TRUE;
	const Real p = 1.0f - (1.0f - kFellEdge) * (u - kFellAll) / (1.0f - kFellAll);
	// (its place to 2 units: the window's and the chunk's float of the same tree agree)
	const long long qx = (long long)floor(ax * 0.5), qy = (long long)floor(ay * 0.5);
	unsigned long long h = (unsigned long long)(qx * 73856093LL ^ qy * 19349663LL) * 0x9E3779B97F4A7C15ULL;
	h ^= h >> 31;
	return (Real)((h >> 20) & 0xFFFF) / 65536.0f < p;
}

Bool GXWorldStream::felledTree(double ax, double ay) const
{
	for (size_t i = 0; i < m_craters.size(); ++i) {
		const Crater &k = m_craters[i];
		if (k.felled <= 0.0f) continue;
		const double dx = ax - k.ax, dy = ay - k.ay;
		if (dx * dx + dy * dy < (double)k.felled * k.felled && craterFells(k, ax, ay)) return TRUE;
	}
	return FALSE;
}

void GXWorldStream::fellTreesUpdate()
{
	if (TheTerrainRenderObject == nullptr) return;
	const double cu = (double)m_n * MAP_XY_FACTOR;
	struct Ctx { const Crater *k; double ox, oy; std::vector<Coord3D> *fell; };
	std::vector<Coord3D> stumps;
	for (size_t i = 0; i < m_craters.size(); ++i) {
		Crater &k = m_craters[i];
		const Real full = craterMarkFull(k) * kFellReach;
		if (k.felled >= full) continue;
		// (the wave's front - where the spreading mark's dark edge is, craterMarkRadius; a mark drawn whole: all at once)
		Real reach = full;
		if (k.waveStart != 0 && TheGameLogic != nullptr)
			reach = 1050.0f * ((Real)(TheGameLogic->getFrame() - k.waveStart) / (Real)LOGICFRAMES_PER_SECOND + 0.25f);
		reach = reach > full ? full : reach;
		if (reach <= k.felled) continue;
		Ctx ctx = { &k, m_winCx * cu, m_winCy * cu, &stumps };
		Coord3D c;
		c.x = (Real)(k.ax - ctx.ox);
		c.y = (Real)(k.ay - ctx.oy);
		c.z = 0.0f;
		const Int fell = TheTerrainRenderObject->gxToppleTrees(c, k.felled, reach, [](void *p, Real x, Real y) -> Bool {
			const Ctx *q = (const Ctx *)p;
			if (!craterFells(*q->k, x + q->ox, y + q->oy)) return FALSE;
			Coord3D at;
			at.set(x, y, 0.0f);
			q->fell->push_back(at);		// (its stump, once the ring is done: the tree buffer is being walked)
			return TRUE;
		}, &ctx);
		k.felled = reach;
		if (fell > 0) wsLog("nuke: the shock wave at %.0f felled %d trees", reach, fell);
	}
	// (4/12/2026, the owner) each felled tree leaves its burnt stump where it stood (rebuildTrees: the same, from then on)
	const W3DTreeDrawModuleData *stump = stumps.empty() ? nullptr : stumpData();
	if (stump != nullptr && TheTerrainLogic != nullptr) {
		for (size_t i = 0; i < stumps.size(); ++i) {
			Coord3D at = stumps[i];
			at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
			const UnsignedInt h = (UnsignedInt)((Int)at.x * 73856093) ^ (UnsignedInt)((Int)at.y * 19349663);
			TheTerrainRenderObject->addTree(INVALID_DRAWABLE_ID, at, 1.0f, (Real)(h % 628) / 100.0f, 0.0f, stump);
		}
	}
}

/** (5/12/2026, the owner: "the painting still faster than the shock wave" - the mark grew at ~1520 units a second with a
head start) how far the damage's shock wave is t seconds after the landing, units: skynuke.ini's rings - the first 210 out
0.25 s after it, then 210 every 0.2 s (1050 a second) - and blastWavesUpdate's wave on at that pace past the blast. The
blast mark and the burnt ground go with it: nothing black where the buildings still stand. */
Real GXWorldStream::craterWaveReach(Real t)
{
	const Real r = 210.0f + 1050.0f * (t - 0.25f);
	return r > 0.0f ? r : 0.0f;
}

/** (8/12/2026, the owner: "the burnt ground came sooner than it should", then "the fire flash no farther than where
the blast's ground is painted") the outer edge of skynuke.ini's EARTH_NukeFireWave t seconds after the landing: born
0.5 s on (its FX delay) 120 out, the fastest flames 29.5 units a particle frame (VelOutward 5.9 at GXFXScale 5) slowed
0.98 a frame (VelocityDamping), 30 frames a second, for 180 frames (its Lifetime), and ~190 more for the flames' half
width: ~1745 at the end, 90% of it by 4 s, the painted ground's edge (kCraterGroundReach 1.65 x the sky nuke's ~1058). The painted ground
and the black mark's dark edge go behind it, never past the shock wave. Change those numbers there - change them here. */
Real GXWorldStream::craterFireEdge(Real t)
{
	Real n = 30.0f * (t - 0.5f);
	if (n <= 0.0f) return 0.0f;
	if (n > 180.0f) n = 180.0f;
	return 310.0f + 1475.0f * (1.0f - powf(0.98f, n));
}

Real GXWorldStream::craterMarkRadius(const Crater &k) const
{
	const Real full = craterMarkFull(k);
	if (k.markStart == 0 || TheGameLogic == nullptr) return full;
	const Real t = (Real)(TheGameLogic->getFrame() - k.markStart) / (Real)LOGICFRAMES_PER_SECOND;
	// its dark edge (~0.69 of its radius) at the fire's edge; past the fire's end on at the wave's pace to its whole size
	const Real wave = craterWaveReach(t);
	const Real fire = craterFireEdge(t) / 0.69f + 1050.0f * (t > 6.5f ? t - 6.5f : 0.0f);
	const Real grown = fire < wave ? fire : wave;
	return grown < full ? grown : full;
}

void GXWorldStream::redrawCraterScorches(Real dx, Real dy)
{
	if (TheTerrainRenderObject == nullptr) return;
	// the game's scorches (a shot's, a wreck's) stay where they were drawn: moved with the ground now (4/12/2026: they
	// were left behind, or cleared with the craters'); the craters' blast marks cleared with them and laid again
	TheTerrainRenderObject->gxShiftScorches(dx, dy);
	for (size_t k = 0; k < m_craters.size(); ++k) addCraterScorches(m_craters[k]);
}

void GXWorldStream::addCrater(const Coord3D &pos, Real blastRadius)
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr) return;
	const double cu = (double)m_n * MAP_XY_FACTOR;
	Crater k;
	k.ax = pos.x + m_winCx * cu;
	k.ay = pos.y + m_winCy * cu;
	// the dozer's nuke a little wider (the owner, 28/11/2026: "a bit bigger")
	const Real share = blastRadius >= kSkyNukeBlastFloor ? kCraterShareBig : kCraterShare;
	k.radius = blastRadius * share > 80.0f ? blastRadius * share : 80.0f;
	// a quarter of its radius, at most kCraterDeepest (the owner: the dozer's nuke dug ~57 m - too deep; 15 m too shallow)
	k.depth = k.radius * 0.25f < kCraterDeepest ? k.radius * 0.25f : kCraterDeepest;
	if (blastRadius >= kSkyNukeBlastFloor && TheGameLogic != nullptr) k.markStart = TheGameLogic->getFrame() > 0 ? TheGameLogic->getFrame() : 1;
	k.waveStart = k.markStart;
	// (5/12/2026, the owner) its dirt painted out with its shock wave (craterGroundStep), its bowl dug now
	if (k.markStart != 0) k.groundPainted = 0.0f;
	m_craters.push_back(k);
	// the chunks of the window under it are written again (applyTerrain digs it in first), out to its scorched grass
	const double reach = k.radius * kCraterGroundReach;
	Int written = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		const double cx0 = c->cx * cu, cy0 = c->cy * cu;
		if (k.ax + reach < cx0 || k.ax - reach > cx0 + cu || k.ay + reach < cy0 || k.ay - reach > cy0 + cu) continue;
		if (!c->applied || !inWindow(c->cx, c->cy)) { craterChunk(c); continue; }
		applyTerrain(c, map);
		++written;
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr) {
			IRegion2D cells;
			cells.lo.x = (c->cx - m_winCx) * m_n; cells.hi.x = cells.lo.x + m_n - 1;
			cells.lo.y = (c->cy - m_winCy) * m_n; cells.hi.y = cells.lo.y + m_n - 1;
			TheAI->pathfinder()->invalidateTerrainCache(&cells);
		}
	}
	// nothing stands in it any more: the props go for good (the server keeps them destroyed), the roads and bridges
	// through it are cut (rebuildRoads, rebuildBridges), the trees are not drawn; a destroyed building stays, a ruin
	Int props = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		const double cx0 = c->cx * cu, cy0 = c->cy * cu;
		if (k.ax + reach < cx0 || k.ax - reach > cx0 + cu || k.ay + reach < cy0 || k.ay - reach > cy0 + cu) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			ChunkObject &o = c->objects[i];
			if (o.kind != KIND_PROP || (o.flags & OBJECT_FLAG_DESTROYED) || !insideCrater(cx0 + o.x, cy0 + o.y)) continue;
			if (o.created != INVALID_ID) {
				Object *obj = TheGameLogic->findObjectByID(o.created);
				if (obj != nullptr) TheGameLogic->destroyObject(obj);
				o.created = INVALID_ID;
			}
			o.flags |= OBJECT_FLAG_DESTROYED;
			Writer w;
			w.put<unsigned long long>(o.id);
			sendMessage(M_DESTROYED, w.b);
			++props;
		}
	}
	rebuildBridges(FALSE);
	if (!m_roadsDirty) m_roadDue = wsNow();
	m_roadsDirty = TRUE;
	// its water goes (addChunkWater leaves out what lies in a crater): the whole window's made again, before the drawn
	// terrain and the pathfinder (terrainChanged builds it first)
	m_waterDirty = TRUE;
	m_waterFull = TRUE;
	m_waterShiftOnly = FALSE;		// (the crater's water goes: the whole shore scanned again)
	if (written > 0) {
		map->recomputeSampleRange();
		terrainChanged(FALSE);
	} else {
		rebuildWater();
	}
	if (!m_pathsDirty) m_pathsDue = wsNow();
	m_pathsDirty = TRUE;
	m_pathsFull = TRUE;
	// what stands on the ground there goes down with it (aircraft and missiles stay where they fly)
	if (ThePartitionManager != nullptr) {
		ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&pos, (Real)reach, FROM_CENTER_2D, nullptr);
		MemoryPoolObjectHolder hold(iter);
		for (Object *obj = iter->first(); obj != nullptr; obj = iter->next()) {
			if (obj->isKindOf(KINDOF_AIRCRAFT) || obj->isKindOf(KINDOF_PROJECTILE) || obj->isAirborneTarget()) continue;
			Coord3D p = *obj->getPosition();
			p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
			obj->setPosition(&p);
		}
	}
	addCraterScorches(k);
	m_minimapDirty = TRUE;		// (its soot on the minimap: composeMinimap)
	// and on the far land (the owner, 03/12/2026: the satellite view showed no trace of it) - whole at once out there
	GXHorizon::addBurn(k.ax, k.ay, craterMarkFull(k), craterMarkSeed(k));
	m_tRoadsDirty = TRUE;		// the traffic's lines cut at its blast zone (trafficRoads)
	if (!m_treesDirty) m_treesDue = wsNow();
	m_treesDirty = TRUE;
	m_radarDirty = TRUE;
	wsLog("nuke crater at %.0f,%.0f: radius %.0f, depth %.0f, %d chunk(s) written, %d prop(s) gone", pos.x, pos.y, k.radius,
		k.depth, written, props);
}

/** WATER. Each chunk brings its water as rectangles at the level the elevation data measured there; the ground
inside a rectangle is either under water (the bed) or above it (the bank), so the shore is where the ground crosses the
level. Each rectangle is a water area (a polygon trigger) of the map, made again for the whole window whenever its
chunks change; the game finds them per chunk (g_gxStreamWaterLookup), not by walking hundreds of triggers per query. */
void GXWorldStream::clearWater()
{
	g_gxStreamWaterLookup = nullptr;
	g_gxStreamWaterFirst = nullptr;
	// our own chain, outside the map's trigger list (PolygonTrigger.h); one at a time (deleting a trigger deletes the
	// ones linked after it, recursively)
	for (size_t i = 0; i < m_waterTriggers.size(); ++i) {
		m_waterTriggers[i]->setNextPoly(nullptr);
		deleteInstance(m_waterTriggers[i]);
	}
	m_waterTriggers.clear();
	m_waterGrid.clear();
	m_waterFull = TRUE;
}

/** (28/11/2026) A new world: the next water build scans its whole shore. */
void GXWorldStream::forgetWaterShift()
{
	m_waterShiftOnly = FALSE;
	m_waterShiftDx = m_waterShiftDy = 0;
}

void GXWorldStream::rebuildWater()
{
	m_waterDirty = FALSE;
	const double t0 = wsNow();
	// GeneralsX @feature ZeroHourEarth 20/11/2026: a chunk that came late (its slot still empty, no shift since the last
	// build) only adds its own water - the whole window's (2,000+ areas, ~30 ms) was made again for each one
	if (!m_waterFull && !m_waterGrid.empty() && g_gxStreamWaterLookup != nullptr) {
		Bool fresh = TRUE;
		std::vector<Chunk *> added;
		for (size_t k = 0; k < m_waterNew.size() && fresh; ++k) {
			std::map<ChunkKey, Chunk *>::iterator it = m_chunks.find(m_waterNew[k]);
			if (it == m_chunks.end()) continue;
			Chunk *c = it->second;
			if (!c->applied || !inWindow(c->cx, c->cy)) continue;
			if (std::find(added.begin(), added.end(), c) == added.end()) added.push_back(c);
		}
		// a chunk written again (it came again with what it lacked): its old areas out of the grid and the chain first
		for (size_t k = 0; k < added.size(); ++k) {
			Chunk *c = added[k];
			std::vector<WaterRect> &slot = m_waterGrid[(size_t)((c->cy - m_winCy) * m_window + (c->cx - m_winCx))];
			for (size_t q = 0; q < slot.size(); ++q) {
				PolygonTrigger *t = slot[q].trigger;
				std::vector<PolygonTrigger *>::iterator at = std::find(m_waterTriggers.begin(), m_waterTriggers.end(), t);
				if (at == m_waterTriggers.end()) { fresh = FALSE; break; }
				// the chain runs from the newest back: the one after it in the vector points at it
				if (at + 1 != m_waterTriggers.end()) (*(at + 1))->setNextPoly(t->getNext());
				m_waterTriggers.erase(at);
				t->setNextPoly(nullptr);
				deleteInstance(t);
			}
			slot.clear();
			g_gxStreamWaterFirst = m_waterTriggers.empty() ? nullptr : m_waterTriggers.back();
		}
		if (fresh) {
			std::vector<Int> boxes;
			for (size_t k = 0; k < added.size(); ++k) addChunkWater(added[k], &boxes);
			m_waterNew.clear();
			if (TheTerrainRenderObject != nullptr && !boxes.empty()) {
				TheTerrainRenderObject->streamWaterAdded(boxes.data(), (Int)(boxes.size() / 4));
			}
			m_lastWaterMs = (wsNow() - t0) * 1000.0;
			return;
		}
	}
	const Bool shiftOnly = m_waterShiftOnly;
	const Int shiftDx = m_waterShiftDx, shiftDy = m_waterShiftDy;
	forgetWaterShift();
	clearWater();
	m_waterGrid.assign((size_t)(m_window * m_window), std::vector<WaterRect>());
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy) || c->water.empty()) continue;
		addChunkWater(c, nullptr);
	}
	m_waterFull = FALSE;
	m_waterNew.clear();
	g_gxStreamWaterLookup = &GXWorldStream::waterLookup;
	const double tAreas = wsNow();
	if (TheTerrainRenderObject != nullptr) {
		std::vector<Int> boxes;
		boxes.reserve(m_waterTriggers.size() * 4);
		for (size_t s = 0; s < m_waterGrid.size(); ++s) {
			for (size_t k = 0; k < m_waterGrid[s].size(); ++k) {
				const WaterRect &r = m_waterGrid[s][k];
				boxes.push_back(r.x0); boxes.push_back(r.y0); boxes.push_back(r.x1); boxes.push_back(r.y1);
			}
		}
		// (28/11/2026: after slid shifts only, the drawn shore slides and only its new tiles are looked at - every box's
		// tiles not seen yet: the strip's; ZHE_WHOLESHORE=1 scans all of it, as before)
		static const Bool s_wholeShore = getenv("ZHE_WHOLESHORE") != nullptr && getenv("ZHE_WHOLESHORE")[0] == '1';
		if (shiftOnly && !s_wholeShore && TheTerrainRenderObject->gxShiftShoreline(shiftDx, shiftDy)) {
			if (!boxes.empty()) TheTerrainRenderObject->streamWaterAdded(boxes.data(), (Int)(boxes.size() / 4));
			// ZHE_SHORECHECK=1 (a test aid): the slid list against a whole scan, byte for byte (the scan's is kept)
			static const Bool s_check = getenv("ZHE_SHORECHECK") != nullptr && getenv("ZHE_SHORECHECK")[0] == '1';
			if (s_check) {
				std::vector<unsigned char> slid, whole;
				TheTerrainRenderObject->gxShoreBytes(slid);
				TheTerrainRenderObject->streamWaterChanged(boxes.empty() ? nullptr : boxes.data(), (Int)(boxes.size() / 4));
				TheTerrainRenderObject->gxShoreBytes(whole);
				wsLog("shore slid by %d,%d: %d tiles, a whole scan %d - %s", shiftDx, shiftDy, (Int)(slid.size() / sizeof(Int) / 17),
					(Int)(whole.size() / sizeof(Int) / 17), slid == whole ? "the same" : "DIFFERENT");
				if (slid != whole) {
					// where: the first tiles one list has and the other has not (by position), and those with other values
					const Int *a = (const Int *)slid.data(), *b = (const Int *)whole.data();
					const size_t na = slid.size() / sizeof(Int) / 17, nb = whole.size() / sizeof(Int) / 17;
					std::map<Int, size_t> inB;
					for (size_t q = 0; q < nb; ++q) inB[b[q * 17]] = q;
					Int shown = 0, onlySlid = 0, changed = 0;
					std::map<Int, size_t> inA;
					for (size_t q = 0; q < na; ++q) {
						inA[a[q * 17]] = q;
						std::map<Int, size_t>::iterator f = inB.find(a[q * 17]);
						const Bool missing = f == inB.end();
						const Bool differs = !missing && memcmp(a + q * 17, b + f->second * 17, 17 * sizeof(Int)) != 0;
						if (missing) ++onlySlid;
						if (differs) ++changed;
						if ((missing || differs) && shown++ < 6)
							wsLog("  shore %s at %d,%d", missing ? "only slid" : "values differ", a[q * 17] & 0xffff, (Int)((UnsignedInt)a[q * 17] >> 16));
					}
					Int onlyWhole = 0;
					for (size_t q = 0; q < nb; ++q) {
						if (inA.find(b[q * 17]) != inA.end()) continue;
						if (onlyWhole++ < 4) wsLog("  shore only in the whole scan at %d,%d", b[q * 17] & 0xffff, (Int)((UnsignedInt)b[q * 17] >> 16));
					}
					wsLog("  shore: %d only slid, %d only whole, %d with other values", onlySlid, onlyWhole, changed);
				}
			}
		} else {
			TheTerrainRenderObject->streamWaterChanged(boxes.empty() ? nullptr : boxes.data(), (Int)(boxes.size() / 4));
		}
	}
	m_lastWaterMs = (wsNow() - t0) * 1000.0;
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace) wsLog("water rebuilt whole: %d areas, %.1f ms the areas, %.1f ms the drawn water", (Int)m_waterTriggers.size(),
		(tAreas - t0) * 1000.0, (wsNow() - tAreas) * 1000.0);
}

/** A chunk's water rectangles as water areas: into its slot of the grid and onto the end of our trigger chain (the
newest is g_gxStreamWaterFirst). `boxes`: each one's box appended, when given. */
void GXWorldStream::addChunkWater(Chunk *c, std::vector<Int> *boxes)
{
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	{
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		std::vector<WaterRect> &slot = m_waterGrid[(size_t)((c->cy - m_winCy) * m_window + (c->cx - m_winCx))];
		for (size_t k = 0; k < c->water.size(); ++k) {
			const ChunkWater &w = c->water[k];
			// a nuke crater took it (the owner, 28/11/2026: a brook hung in the air over the bowl, at the old ground's height)
			if (!m_craters.empty() && insideCrater(c->cx * (double)chunkUnits + 0.5 * (w.x0 + w.x1),
					c->cy * (double)chunkUnits + 0.5 * (w.y0 + w.y1))) continue;
			WaterRect r;
			r.x0 = REAL_TO_INT_FLOOR(ox + w.x0 + 0.5f); r.x1 = REAL_TO_INT_FLOOR(ox + w.x1 + 0.5f);
			r.y0 = REAL_TO_INT_FLOOR(oy + w.y0 + 0.5f); r.y1 = REAL_TO_INT_FLOOR(oy + w.y1 + 0.5f);
			r.z = REAL_TO_INT_FLOOR(w.z + 0.5f);
			r.ford = (w.flags & WATER_FLAG_FORD) != 0;
			PolygonTrigger *t = newInstance(PolygonTrigger)(4);
			t->setTriggerName(AsciiString("GXStreamWater"));
			t->setWaterArea(TRUE);
			t->setShouldRender(TRUE);
			ICoord3D p;
			p.z = r.z;
			if (r.ford) {
				// a brook's piece: its own corners, so the water follows the stream instead of the cell grid
				for (Int q = 0; q < 4; ++q) {
					r.qx[q] = ox + w.px[q];
					r.qy[q] = oy + w.py[q];
					p.x = REAL_TO_INT_FLOOR(r.qx[q] + 0.5f); p.y = REAL_TO_INT_FLOOR(r.qy[q] + 0.5f);
					t->addPoint(p);
				}
			} else {
				p.x = r.x0; p.y = r.y0; t->addPoint(p);
				p.x = r.x1; p.y = r.y0; t->addPoint(p);
				p.x = r.x1; p.y = r.y1; t->addPoint(p);
				p.x = r.x0; p.y = r.y1; t->addPoint(p);
			}
			t->setNextPoly(m_waterTriggers.empty() ? nullptr : m_waterTriggers.back());
			m_waterTriggers.push_back(t);
			g_gxStreamWaterFirst = t;
			r.trigger = t;
			slot.push_back(r);
			if (boxes != nullptr) {
				boxes->push_back(r.x0); boxes->push_back(r.y0); boxes->push_back(r.x1); boxes->push_back(r.y1);
			}
		}
	}
}

PolygonTrigger *GXWorldStream::waterLookup(Real x, Real y, Bool forLogic)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || self->m_waterGrid.empty()) return nullptr;
	const Real chunkUnits = self->m_n * MAP_XY_FACTOR;
	const Int ix = REAL_TO_INT_FLOOR(x + 0.5f), iy = REAL_TO_INT_FLOOR(y + 0.5f);
	PolygonTrigger *best = nullptr;
	Int bestZ = 0;
	// the point's chunk and, on its edge, the chunk before it (a rectangle ends on the next chunk's first vertex)
	const Int sx = REAL_TO_INT_FLOOR(x / chunkUnits), sy = REAL_TO_INT_FLOOR(y / chunkUnits);
	for (Int dy = -1; dy <= 0; ++dy) {
		for (Int dx = -1; dx <= 0; ++dx) {
			const Int cx = sx + dx, cy = sy + dy;
			if (cx < 0 || cy < 0 || cx >= self->m_window || cy >= self->m_window) continue;
			const std::vector<WaterRect> &slot = self->m_waterGrid[(size_t)(cy * self->m_window + cx)];
			for (size_t k = 0; k < slot.size(); ++k) {
				const WaterRect &r = slot[k];
				if (ix < r.x0 || ix > r.x1 || iy < r.y0 || iy > r.y1) continue;
				if (forLogic && r.ford) continue;		// a brook: units cross it
				if (r.ford) {
					// inside its quad (convex, either winding): the point is on one side of all four edges
					Int pos = 0, neg = 0;
					for (Int q = 0; q < 4; ++q) {
						const Int e = (q + 1) & 3;
						const Real c = (r.qx[e] - r.qx[q]) * (y - r.qy[q]) - (r.qy[e] - r.qy[q]) * (x - r.qx[q]);
						if (c > 0.0f) ++pos; else if (c < 0.0f) ++neg;
					}
					if (pos > 0 && neg > 0) continue;
				}
				if (best == nullptr || r.z > bestZ) { best = r.trigger; bestZ = r.z; }
			}
		}
	}
	return best;
}

/** A big rectangle of the drawn ground cut across its long side into slices kTerrainSlice wide, queued nearest the
window's middle first (terrainChanged). */
void GXWorldStream::queueTerrainSlices(const IRegion2D &r)
{
	const Int w = r.hi.x - r.lo.x + 1, h = r.hi.y - r.lo.y + 1;
	const Bool alongY = h >= w;		// cut across the long side
	const Int len = alongY ? h : w, from = alongY ? r.lo.y : r.lo.x;
	const Int mid = (m_window * m_n) / 2;
	std::vector<std::pair<Int, IRegion2D> > slices;
	for (Int s = 0; s < len; s += kTerrainSlice) {
		IRegion2D piece = r;
		const Int a = from + s, b = from + (s + kTerrainSlice < len ? s + kTerrainSlice : len) - 1;
		// (a cell's vertex takes its normal from its neighbours: the slices overlap by a cell)
		if (alongY) { piece.lo.y = a > r.lo.y ? a - 1 : a; piece.hi.y = b; }
		else { piece.lo.x = a > r.lo.x ? a - 1 : a; piece.hi.x = b; }
		const Int centre = (a + b) / 2;
		slices.push_back(std::make_pair(abs(centre - mid), piece));
	}
	std::stable_sort(slices.begin(), slices.end(),
		[](const std::pair<Int, IRegion2D> &p, const std::pair<Int, IRegion2D> &q) { return p.first < q.first; });
	for (size_t k = 0; k < slices.size(); ++k) m_terrainSlices.push_back(slices[k].second);
}

/** Up to n queued slices of the drawn ground offered for the next draw (one a logic frame, from logicUpdateBody). */
void GXWorldStream::flushTerrainSlices(Int n)
{
	if (TheTerrainRenderObject == nullptr) { m_terrainSlices.clear(); return; }
	for (Int k = 0; k < n && !m_terrainSlices.empty(); ++k) {
		const IRegion2D r = m_terrainSlices.front();
		m_terrainSlices.pop_front();
		if (!TheTerrainRenderObject->streamTerrainRegionChanged(r.lo.x, r.lo.y, r.hi.x, r.hi.y)) {
			m_terrainSlices.clear();
			TheTerrainRenderObject->streamTerrainChanged();		// (no room for it: all of it, as terrainChanged would)
			++m_fullTerrain;
			return;
		}
	}
}

/** The ground of the window changed: redraw it, and (after a shift) rebuild what the pathfinder knows of it. */
void GXWorldStream::terrainChanged(Bool rebuildPaths)
{
	m_terrainDirty = FALSE;
	m_terrainNow = FALSE;
	// the water first: the pathfinder classifies cells under water as water
	if (m_waterDirty) rebuildWater();
	const double t0 = wsNow();
	if (TheTerrainRenderObject != nullptr) {
		// a few chunks written in place: only their cells are rebuilt next frame (the whole drawn terrain took ~0.3 s of
		// one frame in the big window); a shift, the world's start or more chunks than there are dirty rectangles: all of
		// it. ZHE_PARTIALTERRAIN=0: always all of it, as before (a test aid)
		static const Bool s_partialOff = getenv("ZHE_PARTIALTERRAIN") != nullptr && getenv("ZHE_PARTIALTERRAIN")[0] == '0';
		// (27/11/2026: past 8 chunks the whole of it - now each chunk is offered; streamTerrainRegionChanged merges them
		// into its 32 rectangles and says FALSE only when that would cover a quarter of the map: then the whole)
		Bool all = m_terrainAll || (!m_terrainCells.empty() && (s_partialOff || m_terrainCells.size() > 64));
		// (28/11/2026) A shift's strip (a rectangle of a million cells: ~33 ms of the next draw) goes in slices of
		// kTerrainSlice cells across, one a logic frame, the window's middle first (flushTerrainSlices). Until its slice is
		// written, a VB tile there still holds the ground that went out of the far side - drawn where that ground really
		// is, past the window - and the strip's place shows the far land (GXHorizon fills what the scene left empty).
		// ZHE_TERRAINSLICES=0: all of it at once, as before
		static const Bool s_slicesOff = getenv("ZHE_TERRAINSLICES") != nullptr && getenv("ZHE_TERRAINSLICES")[0] == '0';
		for (size_t k = 0; k < m_terrainCells.size() && !all; ++k) {
			const IRegion2D &r = m_terrainCells[k];
			const Int w = r.hi.x - r.lo.x + 1, h = r.hi.y - r.lo.y + 1;
			if (!s_slicesOff && (Int64)w * h > kTerrainSliceArea && (w > 2 * kTerrainSlice || h > 2 * kTerrainSlice)) {
				queueTerrainSlices(r);
				continue;
			}
			if (!TheTerrainRenderObject->streamTerrainRegionChanged(r.lo.x, r.lo.y, r.hi.x, r.hi.y)) all = TRUE;
		}
		if (!all) flushTerrainSlices(1);
		if (all) {
			m_terrainSlices.clear();		// (the whole of it covers them)
			TheTerrainRenderObject->streamTerrainChanged();
			++m_fullTerrain;
		} else if (!m_terrainCells.empty()) {
			if (m_partialTerrain++ == 0) wsLog("the drawn terrain is rebuilt per chunk (ZHE_PARTIALTERRAIN=0: whole, as before)");
		}
		// (no cells and no shift: only the pathfinder is wanted - the ground drawn is as it was)
	}
	m_terrainCells.clear();
	m_terrainAll = FALSE;
	const double t1 = wsNow();
	if (rebuildPaths && TheAI != nullptr && TheAI->pathfinder() != nullptr) {
		if (m_pathsLayersOnly) TheAI->pathfinder()->gxRebuildBridgeLayers();
		else TheAI->pathfinder()->rebuildAfterWorldShift();
	}
	m_pathsLayersOnly = FALSE;
	m_lastVisualMs = (t1 - t0) * 1000.0;
	m_lastPathMs = (wsNow() - t1) * 1000.0;
}

/** Every road of the chunks in the window, into the terrain's road buffer (see ROADS at the top). The lines were
prepared when their chunks arrived; here they are copied out with their road types (the game thread's part), and the
welding and the crater cuts (buildRoadSegments) run on the road worker - collectRoads loads its result a frame or two
later, unless the window moved meanwhile. `now`: all of it here, at once (the world's start). */
void GXWorldStream::rebuildRoads(Bool now)
{
	m_roadsDirty = FALSE;
	m_lastRoadBuild = wsNow();
	focusChunk(&m_roadFocusCx, &m_roadFocusCy);
	if (TheTerrainRenderObject == nullptr || TheTerrainRoads == nullptr) return;
	const double t0 = wsNow();
	RoadJob *job = new RoadJob;
	job->serial = ++m_roadSerial;
	job->epoch = m_roadEpoch;
	if (m_settings.roads) {
		const Real chunkUnits = m_n * MAP_XY_FACTOR;
		// the nuke craters, in the window's units: a road is cut where it enters one and goes on past it
		for (size_t k = 0; k < m_craters.size(); ++k) {
			job->holes.push_back((Real)(m_craters[k].ax - m_winCx * (double)chunkUnits));
			job->holes.push_back((Real)(m_craters[k].ay - m_winCy * (double)chunkUnits));
			job->holes.push_back(m_craters[k].radius * kCraterClear);
		}
		// the earthworks' cells, the window's (absolute less its origin)
		for (std::set<std::pair<Int, Int> >::const_iterator it = m_earthCut.begin(); it != m_earthCut.end(); ++it) {
			const Int i = it->first - m_winCx * m_n, j = it->second - m_winCy * m_n;
			if (i < 0 || j < 0 || i >= m_window * m_n || j >= m_window * m_n) continue;
			job->cut.insert(cutKey(i, j));
		}
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			Chunk *c = it->second;
			if (!c->applied || !inWindow(c->cx, c->cy)) continue;
			// the big window: the roads near the camera (a road type's draw buffer holds 65,535 vertices)
			if (bigWindow() && focusDistance(c) > kRoadRing) continue;
			const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
			std::vector<TerrainRoadType *> types(c->strings.size(), nullptr);
			std::vector<char> looked(c->strings.size(), 0);
			for (size_t k = 0; k < c->lines.size(); ++k) {
				const ChunkLine &line = c->lines[k];
				if (line.flags & ROAD_FLAG_BRIDGE) continue;		// bridges are models of their own (rebuildBridges)
				if (!looked[line.tmpl]) {
					looked[line.tmpl] = 1;
					types[line.tmpl] = TheTerrainRoads->findRoad(AsciiString(c->strings[line.tmpl].c_str()));
				}
				if (types[line.tmpl] == nullptr || line.points() < 2) continue;
				RoadJob::Line l;
				l.type = types[line.tmpl];
				l.ox = ox;
				l.oy = oy;
				// (29/11/2026, the owner: a road or a railway at the map's edge stood up as a long grey wall - a line runs on
				// past its chunk's edge, and past the window's there is no ground: its far points fell to the height map's
				// nothing. Each line is cut to the window, a cell inside its edge; the pieces inside go on)
				const Real lo = MAP_XY_FACTOR, hi = m_window * chunkUnits - MAP_XY_FACTOR;
				Bool open = FALSE;
				for (Int p = 0; p + 1 < line.points(); ++p) {
					const Real *a = &line.xyz[(size_t)p * 3], *b = &line.xyz[(size_t)(p + 1) * 3];
					const Real ax = a[0] + ox, ay = a[1] + oy, dx = b[0] - a[0], dy = b[1] - a[1];
					// Liang-Barsky: the part of a-b inside [lo, hi] x [lo, hi], t0..t1
					Real t0 = 0.0f, t1 = 1.0f;
					const Real pp[4] = { -dx, dx, -dy, dy }, qq[4] = { ax - lo, hi - ax, ay - lo, hi - ay };
					Bool inside = TRUE;
					for (Int e = 0; e < 4 && inside; ++e) {
						if (fabsf(pp[e]) < 1.0e-6f) { if (qq[e] < 0.0f) inside = FALSE; continue; }
						const Real t = qq[e] / pp[e];
						if (pp[e] < 0.0f) { if (t > t1) inside = FALSE; else if (t > t0) t0 = t; }
						else { if (t < t0) inside = FALSE; else if (t < t1) t1 = t; }
					}
					if (!inside || t1 - t0 < 1.0e-4f) {
						if (open && l.xyz.size() >= 6) job->lines.push_back(l);
						l.xyz.clear();
						open = FALSE;
						continue;
					}
					auto at = [&](Real t) {
						l.xyz.push_back(a[0] + dx * t);
						l.xyz.push_back(a[1] + dy * t);
						l.xyz.push_back(a[2] + (b[2] - a[2]) * t);
					};
					if (!open) { l.xyz.clear(); at(t0); open = TRUE; }
					at(t1);
					if (t1 < 1.0f) {		// it leaves the window here: this piece ends
						if (l.xyz.size() >= 6) job->lines.push_back(l);
						l.xyz.clear();
						open = FALSE;
					}
				}
				if (open && l.xyz.size() >= 6) job->lines.push_back(l);
			}
		}
	}
	if (now) {
		++m_roadEpoch;		// (a graph still being made is older than these)
		std::vector<W3DRoadStreamSegment> segments;
		buildRoadSegments(*job, segments);
		delete job;
		m_roadPieces = (Int)segments.size();
		const double tPrep = wsNow();
		m_roadSegments = TheTerrainRenderObject->streamSetRoads(segments.empty() ? nullptr : segments.data(), (Int)segments.size());
		m_lastRoadMs = (wsNow() - t0) * 1000.0;
		m_lastRoadPrepMs = (tPrep - t0) * 1000.0;
		return;
	}
	TheTerrainRenderObject->streamRoadTypeIds(job->typeIds);
	job->iniMaxRoadSegments = TheGlobalData != nullptr ? TheGlobalData->m_maxRoadSegments : 0;
	m_lastRoadPrepMs = (wsNow() - t0) * 1000.0;		// the copy: the game thread's share of the preparation
	{
		std::lock_guard<std::mutex> lock(m_roadLock);
		delete m_roadJob;		// not started yet: this one has the newer window
		m_roadJob = job;
	}
	if (!m_roadThread.joinable()) {
		m_roadQuit = FALSE;
		m_roadThread = std::thread(&GXWorldStream::roadWorkerMain, this);
	}
	m_roadWake.notify_one();
}

/** The road worker: it waits for a job, makes its pieces and leaves them for collectRoads. Nothing of the game. */
void GXWorldStream::roadWorkerMain()
{
	for (;;) {
		RoadJob *job = nullptr;
		{
			std::unique_lock<std::mutex> lock(m_roadLock);
			m_roadWake.wait(lock, [this] { return m_roadQuit || m_roadJob != nullptr; });
			if (m_roadQuit) return;
			job = m_roadJob;
			m_roadJob = nullptr;
		}
		const double t0 = wsNow();
		RoadResult *result = new RoadResult;
		result->serial = job->serial;
		result->epoch = job->epoch;
		buildRoadSegments(*job, result->segments);
		// (04/12/2026: the links, tees, curves and joins too - up to 150 ms of the game thread in a city, at every rebuild)
		if (!job->typeIds.empty())
			result->graph = W3DRoadBuffer::makeStreamGraph(result->segments.empty() ? nullptr : result->segments.data(),
				(Int)result->segments.size(), job->typeIds, job->iniMaxRoadSegments);
		result->ms = (wsNow() - t0) * 1000.0;
		delete job;
		std::lock_guard<std::mutex> lock(m_roadLock);
		delete m_roadResult;		// never collected: a newer one is here
		m_roadResult = result;
	}
}

void GXWorldStream::stopRoadWorker()
{
	{
		std::lock_guard<std::mutex> lock(m_roadLock);
		m_roadQuit = TRUE;
	}
	m_roadWake.notify_all();
	if (m_roadThread.joinable()) m_roadThread.join();
	delete m_roadJob;
	m_roadJob = nullptr;
	delete m_roadResult;
	m_roadResult = nullptr;
	delete m_roadPending;
	m_roadPending = nullptr;
	delete m_roadNext;
	m_roadNext = nullptr;
}

/** The game thread, every frame: the worker's road pieces into the terrain's road buffer, if they were made for the
window as it is now (a shift or a newer job since: dropped - the newer one comes). */
void GXWorldStream::collectRoads()
{
	RoadResult *result = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_roadLock);
		result = m_roadResult;
		m_roadResult = nullptr;
	}
	// (04/12/2026) a graph's draw data is made a part each frame; the newest result replaces one still being made
	// (one being made is finished first - replaced each time, it might never be: the newest waits in m_roadNext)
	if (result != nullptr && result->graph != nullptr && result->epoch == m_roadEpoch) {
		delete m_roadNext;
		m_roadNext = result;
		result = nullptr;
	}
	if (m_roadPending == nullptr && m_roadNext != nullptr) {
		m_roadPending = m_roadNext;
		m_roadNext = nullptr;
	}
	if (m_roadNext != nullptr && m_roadNext->epoch != m_roadEpoch) {
		delete m_roadNext;
		m_roadNext = nullptr;
	}
	if (m_roadPending != nullptr) {
		if (m_roadPending->epoch != m_roadEpoch || !m_active || TheTerrainRenderObject == nullptr) {
			delete m_roadPending;
			m_roadPending = nullptr;
		} else {
			const double t0 = wsNow();
			if (TheTerrainRenderObject->streamPreloadRoads(m_roadPending->graph, kRoadPreloadMs)) {
				m_roadPieces = (Int)m_roadPending->segments.size();
				m_roadSegments = TheTerrainRenderObject->streamAdoptRoads(m_roadPending->graph);		// takes it
				m_roadPending->graph = nullptr;
				delete m_roadPending;
				m_roadPending = nullptr;
			}
			m_lastRoadMs = (wsNow() - t0) * 1000.0;
		}
	}
	if (result == nullptr) return;
	if (result->serial == m_roadSerial && result->epoch == m_roadEpoch && m_active && TheTerrainRenderObject != nullptr) {
		const double t0 = wsNow();
		m_roadPieces = (Int)result->segments.size();
		{
			m_roadSegments = TheTerrainRenderObject->streamSetRoads(result->segments.empty() ? nullptr : result->segments.data(),
				(Int)result->segments.size());
		}
		m_lastRoadMs = (wsNow() - t0) * 1000.0;		// the game thread's part: the buffer itself
	}
	delete result;
}

/** The window's bridges as real game bridges (model, GenericBridge object, pathfinder layer). The pieces a chunk edge
cut apart are joined again, each run is cut into straight spans (a bridge model is straight), and the spans nearest the
middle of the window are built - the pathfinder has a layer for at most kMaxBridges of them. Returns TRUE when the set
of bridges changed (the pathfinder must then classify its layers again). Unchanged and `force` FALSE: nothing is done. */
Bool GXWorldStream::rebuildBridges(Bool force)
{
	if (TheTerrainRenderObject == nullptr) return FALSE;
	struct Piece { std::string name; std::vector<Int> ids; Bool used; Real width; };
	std::vector<Piece> pieces;
	std::vector<Real> z;
	PointWelder welder;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	if (m_settings.roads) {
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			Chunk *c = it->second;
			if (!c->applied || !inWindow(c->cx, c->cy)) continue;
			const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
			for (size_t k = 0; k < c->lines.size(); ++k) {
				const ChunkLine &line = c->lines[k];
				if (!(line.flags & ROAD_FLAG_BRIDGE)) continue;
				// a nuke crater took it: a bridge that reaches into one is not built
				if (!m_craters.empty()) {
					Bool hit = FALSE;
					for (Int p = 0; p < line.points() && !hit; ++p) {
						hit = insideCrater(c->cx * (double)chunkUnits + line.xyz[3 * p], c->cy * (double)chunkUnits + line.xyz[3 * p + 1]);
					}
					if (hit) continue;
				}
				Piece piece;
				piece.name = c->strings[line.tmpl];
				piece.used = FALSE;
				piece.width = line.width;
				for (Int p = 0; p < line.points(); ++p) {
					const Int id = welder.add(ox + line.xyz[3 * p], oy + line.xyz[3 * p + 1]);
					if ((size_t)id >= z.size()) z.resize((size_t)id + 1, line.xyz[3 * p + 2]);
					if (piece.ids.empty() || piece.ids.back() != id) piece.ids.push_back(id);
				}
				if (piece.ids.size() >= 2) pieces.push_back(piece);
			}
		}
	}
	// join the pieces that meet end to end (a bridge cut by a chunk edge), one bridge name at a time
	std::vector<Int> ends(welder.x.size(), 0);
	for (size_t i = 0; i < pieces.size(); ++i) { ends[pieces[i].ids.front()]++; ends[pieces[i].ids.back()]++; }
	std::vector<W3DStreamBridge> spans;
	std::vector<std::string> names;
	for (size_t i = 0; i < pieces.size(); ++i) {
		if (pieces[i].used) continue;
		pieces[i].used = TRUE;
		std::vector<Int> chain = pieces[i].ids;
		Real width = pieces[i].width;
		for (Bool grew = TRUE; grew;) {
			grew = FALSE;
			for (size_t j = 0; j < pieces.size(); ++j) {
				if (pieces[j].used || pieces[j].name != pieces[i].name) continue;
				const std::vector<Int> &q = pieces[j].ids;
				if (q.front() == chain.back() && ends[q.front()] == 2) chain.insert(chain.end(), q.begin() + 1, q.end());
				else if (q.back() == chain.back() && ends[q.back()] == 2) chain.insert(chain.end(), q.rbegin() + 1, q.rend());
				else if (q.back() == chain.front() && ends[q.back()] == 2) chain.insert(chain.begin(), q.begin(), q.end() - 1);
				else if (q.front() == chain.front() && ends[q.front()] == 2) chain.insert(chain.begin(), q.rbegin(), q.rend() - 1);
				else continue;
				pieces[j].used = TRUE;
				if (pieces[j].width > width) width = pieces[j].width;
				grew = TRUE;
			}
		}
		// straight spans: the chain's bends (the chunk-edge joins in a straight bridge go away) ...
		std::vector<char> keep(chain.size(), 0);
		keep.front() = keep.back() = 1;
		simplifyRun(welder, chain, 0, (Int)chain.size() - 1, 30.0f, keep);
		// ... and where the deck rises and falls (over a river, over a road): a span is straight in height too
		for (Bool split = TRUE; split;) {
			split = FALSE;
			Int a = 0;
			for (Int k = 1; k < (Int)chain.size(); ++k) {
				if (!keep[k]) continue;
				const Real x0 = welder.x[chain[a]], y0 = welder.y[chain[a]], x1 = welder.x[chain[k]], y1 = welder.y[chain[k]];
				const Real len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
				Int worst = -1;
				Real worstDz = 6.0f;		// 1.5 m off the straight deck
				for (Int m = a + 1; m < k && len > 160.0f; ++m) {
					const Real t = sqrtf((welder.x[chain[m]] - x0) * (welder.x[chain[m]] - x0) + (welder.y[chain[m]] - y0) * (welder.y[chain[m]] - y0)) / len;
					if (t * len < 60.0f || (1.0f - t) * len < 60.0f) continue;		// no stub spans of a few metres
					const Real dz = fabsf(z[chain[m]] - (z[chain[a]] + (z[chain[k]] - z[chain[a]]) * t));
					if (dz > worstDz) { worstDz = dz; worst = m; }
				}
				if (worst >= 0) { keep[worst] = 1; split = TRUE; }
				a = k;
			}
		}
		Int prev = 0;
		for (Int k = 1; k < (Int)chain.size(); ++k) {
			if (!keep[k]) continue;
			const Int a = chain[prev], b = chain[k];
			const Real dx = welder.x[b] - welder.x[a], dy = welder.y[b] - welder.y[a];
			if (dx * dx + dy * dy >= 24.0f * 24.0f) {		// a footbridge over a brook is 6 m
				W3DStreamBridge s;
				s.x1 = welder.x[a]; s.y1 = welder.y[a]; s.z1 = z[a];
				s.x2 = welder.x[b]; s.y2 = welder.y[b]; s.z2 = z[b];
				s.name = nullptr;
				s.width = width;
				spans.push_back(s);
				names.push_back(pieces[i].name);
			}
			prev = k;
		}
	}
	// the nearest to the camera first (the middle of the window before the game runs)
	Real midX = 0.5f * m_window * chunkUnits, midY = midX;
	{
		Coord3D focus;
		Real heading = 0.0f;
		if (m_active && focusPoint(&focus, &heading)) { midX = focus.x; midY = focus.y; }
	}
	std::vector<Real> dist(spans.size());
	std::vector<std::string> keys(spans.size());
	for (size_t i = 0; i < spans.size(); ++i) {
		dist[i] = fabsf(0.5f * (spans[i].x1 + spans[i].x2) - midX) + fabsf(0.5f * (spans[i].y1 + spans[i].y2) - midY);
		char key[96];
		snprintf(key, sizeof(key), "%.0f,%.0f,%.0f,%.0f;", spans[i].x1, spans[i].y1, spans[i].x2, spans[i].y2);
		keys[i] = key + names[i];
	}
	std::vector<size_t> order(spans.size());
	for (size_t i = 0; i < order.size(); ++i) order[i] = i;
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return dist[a] < dist[b]; });
	// GeneralsX @feature ZeroHourEarth 20/11/2026 the set kept while it still serves: each new set rebuilds the whole
	// pathfinder (60-90 ms in the 4 km window), and as the camera roams the nearest twelve change all the time. A new set
	// only when a bridge of the set is gone (its chunk went, a crater) or one left out lies near the camera (kBridgeNear)
	// and nearer, by a chunk, than the farthest of the set.
	if (!force && !m_bridgeKeys.empty()) {
		std::set<std::string> present(keys.begin(), keys.end());
		Bool gone = FALSE;
		for (size_t i = 0; i < m_bridgeKeys.size() && !gone; ++i) gone = present.count(m_bridgeKeys[i]) == 0;
		if (!gone) {
			const std::set<std::string> current(m_bridgeKeys.begin(), m_bridgeKeys.end());
			const Real nearUnits = kBridgeNearChunks * chunkUnits;
			Real farthestIn = 0.0f, nearestOut = 1.0e30f;
			for (size_t i = 0; i < spans.size(); ++i) {
				if (current.count(keys[i])) farthestIn = dist[i] > farthestIn ? dist[i] : farthestIn;
				else nearestOut = dist[i] < nearestOut ? dist[i] : nearestOut;
			}
			const Bool room = m_bridgeKeys.size() < (size_t)kMaxBridges;
			const Bool wanted = nearestOut < nearUnits && (room || nearestOut + chunkUnits < farthestIn);
			if (!wanted) return FALSE;
		}
	}
	if (order.size() > (size_t)kMaxBridges) order.resize(kMaxBridges);
	std::vector<W3DStreamBridge> chosen;
	std::vector<std::string> chosenNames;
	std::vector<std::string> chosenKeys;
	for (size_t i = 0; i < order.size(); ++i) {
		chosen.push_back(spans[order[i]]);
		chosenNames.push_back(names[order[i]]);
		chosenKeys.push_back(keys[order[i]]);
	}
	// the same set in another order is the same set
	std::vector<std::string> sortedKeys(chosenKeys);
	std::sort(sortedKeys.begin(), sortedKeys.end());
	std::string signature;
	for (size_t i = 0; i < sortedKeys.size(); ++i) signature += sortedKeys[i];
	m_bridgeKeys = chosenKeys;
	if (!force && signature == m_bridgeSignature) return FALSE;
	m_bridgeSignature = signature;
	for (size_t i = 0; i < chosen.size(); ++i) chosen[i].name = chosenNames[i].c_str();
	m_bridges = TheTerrainRenderObject->streamSetBridges(chosen.empty() ? nullptr : chosen.data(), (Int)chosen.size());
	m_bridgeCandidates = (Int)spans.size();
	m_firstBridge.zero();
	if (!chosen.empty()) {
		m_firstBridge.x = 0.5f * (chosen[0].x1 + chosen[0].x2);
		m_firstBridge.y = 0.5f * (chosen[0].y1 + chosen[0].y2);
		m_firstBridge.z = 0.5f * (chosen[0].z1 + chosen[0].z2);
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace) {
		for (size_t i = 0; i < chosen.size(); ++i) {
			wsLog("bridge %s %.0f,%.0f,%.0f -> %.0f,%.0f,%.0f, %.1f m wide", chosenNames[i].c_str(), chosen[i].x1, chosen[i].y1, chosen[i].z1,
				chosen[i].x2, chosen[i].y2, chosen[i].z2, chosen[i].width / 4.0f);
		}
	}
	return TRUE;
}

// ------------------------------------------------------------------------------------------------ the horizon
Bool GXWorldStream::horizonWanted() const
{
	// the black world: the far land would show what has not been explored yet
	return m_settings.horizon && m_settings.worldView != GXWorldSettings::VIEW_BLACK && m_serverProtocol >= 4;
}

/** How the horizon is coloured: each land cover class (ESA WorldCover) as the game's own ground texture for it looks
from afar (forest a canopy darker than its floor, fields a mix of soil and crop, towns concrete and roofs), lit by the
map's lights at this time of day, fading into the haze the sky shows at the horizon. */
void GXWorldStream::makeHorizonLook(WorldHeightMap *map)
{
	GXHorizon::Look &k = m_horizonLook;
	auto texture = [&](const char *name, Real r, Real g, Real b, Real out[3]) {
		out[0] = r; out[1] = g; out[2] = b;
		for (size_t i = 0; i < m_groundClasses.size() && i < m_classToTexture.size(); ++i) {
			Real c[3];
			if (m_groundClasses[i] == name && map != nullptr && map->streamTextureClassColor(m_classToTexture[i], c)) {
				out[0] = c[0]; out[1] = c[1]; out[2] = c[2];
			}
		}
	};
	Real grass[3], woods[3], soil[3], crop[3], concrete[3], dirt[3];
	texture("GrassMediumType1", 0.40f, 0.48f, 0.26f, grass);
	texture("GrassMediumType11", 0.33f, 0.42f, 0.22f, woods);
	texture("SandType1", 0.62f, 0.53f, 0.38f, soil);
	texture("GrassMediumType38a", 0.47f, 0.55f, 0.30f, crop);
	texture("ConcreteType1", 0.55f, 0.54f, 0.52f, concrete);
	texture("DirtMediumType1", 0.50f, 0.42f, 0.32f, dirt);
	const Real water[3] = { 0.20f, 0.30f, 0.38f }, roofs[3] = { 0.56f, 0.36f, 0.30f }, snow[3] = { 0.92f, 0.93f, 0.95f };
	auto pack = [](Real r, Real g, Real b) {
		auto c = [](Real v) { const Int i = REAL_TO_INT(v * 255.0f); return (UnsignedInt)(i < 0 ? 0 : i > 255 ? 255 : i); };
		return (c(r) << 16) | (c(g) << 8) | c(b);
	};
	auto mix = [&](const Real a[3], Real ka, const Real b[3], Real kb) { return pack(a[0] * ka + b[0] * kb, a[1] * ka + b[1] * kb, a[2] * ka + b[2] * kb); };
	for (Int i = 0; i < 256; ++i) k.palette[i] = pack(grass[0], grass[1], grass[2]);	// 255: not known yet, and anything new
	k.palette[0] = pack(water[0], water[1], water[2]);					// no data: open sea
	k.palette[10] = mix(woods, 0.62f, woods, 0.0f);						// trees: the canopy, darker than the forest floor
	k.palette[20] = mix(woods, 0.85f, grass, 0.0f);						// shrubs
	k.palette[30] = pack(grass[0], grass[1], grass[2]);					// grass
	k.palette[40] = mix(soil, 0.55f, crop, 0.45f);							// crops: soil and growth
	k.palette[50] = mix(concrete, 0.6f, roofs, 0.4f);					// built up: streets and roofs
	k.palette[60] = pack(dirt[0], dirt[1], dirt[2]);						// bare
	k.palette[70] = pack(snow[0], snow[1], snow[2]);
	k.palette[80] = pack(water[0], water[1], water[2]);
	k.palette[90] = mix(grass, 0.5f, water, 0.4f);							// wetland
	k.palette[95] = k.palette[10];															// mangroves
	k.palette[100] = mix(grass, 0.9f, grass, 0.0f);						// moss
	// the map's lights now: the terrain's (BaseHeightMap's static lighting takes -lightPos toward each light)
	const TimeOfDay tod = TheGlobalData->m_timeOfDay;
	k.lights = TheGlobalData->m_numGlobalLights < 3 ? TheGlobalData->m_numGlobalLights : 3;
	for (Int l = 0; l < k.lights; ++l) {
		const Coord3D &p = TheGlobalData->m_terrainLightPos[l];
		Real len = sqrtf(p.x * p.x + p.y * p.y + p.z * p.z);
		if (len < 1.0e-6f) len = 1.0f;
		k.toSun[l][0] = -p.x / len; k.toSun[l][1] = -p.y / len; k.toSun[l][2] = -p.z / len;
		const GlobalData::TerrainLighting &tl = TheGlobalData->m_terrainLighting[tod][l];
		k.diffuse[l][0] = tl.diffuse.red; k.diffuse[l][1] = tl.diffuse.green; k.diffuse[l][2] = tl.diffuse.blue;
	}
	const GlobalData::TerrainLighting &t0 = TheGlobalData->m_terrainLighting[tod][0];
	k.ambient[0] = t0.ambient.red; k.ambient[1] = t0.ambient.green; k.ambient[2] = t0.ambient.blue;
	// the haze: mostly the blue-grey of air seen through tens of kilometres, as bright as the light of this time of day
	// (no pale fog at night), a little of the sky's own horizon colour
	{
		const UnsignedInt sky = g_gxHorizonHaze != 0 ? (g_gxHorizonHaze & 0x00FFFFFF) : 0x00B4C3D2;
		Real light = 0.0f;
		for (Int c = 0; c < 3; ++c) light += k.ambient[c] + (k.lights > 0 ? k.diffuse[0][c] : 0.0f);
		light /= 3.0f;
		light = light < 0.15f ? 0.15f : light > 1.0f ? 1.0f : light;
		const Real air[3] = { 0.70f * light, 0.77f * light, 0.85f * light };
		const Real own[3] = { ((sky >> 16) & 255) / 255.0f, ((sky >> 8) & 255) / 255.0f, (sky & 255) / 255.0f };
		m_hazeRgb = mix(air, 0.75f, own, 0.25f);
	}
	const Real unitsPerMetre = MAP_XY_FACTOR / (m_mpc > 0.0f ? m_mpc : 2.5f);
	k.earthRadius = 6371000.0f * unitsPerMetre;
}

/** The haze over this world (TIME & LOOK): the scene's fog, in the haze colour of the time of day, all haze at the
visibility the strength picks. Off, or in no World Exploration game: no fog at all (the scene's own default). */
void GXWorldStream::applyHaze()
{
	const Bool on = m_active && m_settings.haze;
	const Real unitsPerMetre = MAP_XY_FACTOR / (m_mpc > 0.0f ? m_mpc : 2.5f);
	GXHorizon::setHaze(on, m_hazeRgb, m_settings.hazeVisibilityMetres() * unitsPerMetre);
	if (on) wsLog("haze %d%%: all haze at %.0f km, colour %06X", m_settings.hazeStrength, m_settings.hazeVisibilityMetres() / 1000.0f, m_hazeRgb);
	// the cloud deck (ZeroHourEarth 27/11/2026), lit by this world's sun
	GXHorizon::setClouds(m_active ? m_settings.clouds : 0, m_horizonLook, unitsPerMetre);
	GXHorizon::setFarViewHigh(m_settings.farViewHigh);		// SATELLITE FROM (WORLD)
}

/** Ask for a level's grid round the window's middle when there is none, when the window has moved more than
kHorizonRecentre chunks from it, or when it came incomplete (land cover still on its way) or never came. */
/** The satellite picture of a level's grid (protocol 10), unless it is here or on its way; an incomplete one again after
kHorizonRetry. ZHE_SATELLITE=0: never asked. */
void GXWorldStream::askSatellite(Int level, Int ccx, Int ccy)
{
	static const Bool s_off = getenv("ZHE_SATELLITE") != nullptr && getenv("ZHE_SATELLITE")[0] == '0';
	if (s_off || m_serverProtocol < 10 || level < 0 || level >= GXHorizon::LEVELS || !m_connected) return;
	static const Bool s_skip0 = getenv("ZHE_SATSKIP0") != nullptr;		// a test aid: level 0 takes level 1's picture
	if (s_skip0 && level == 0) return;
	const double now = wsNow();
	const Bool same = ccx == m_satCx[level] && ccy == m_satCy[level];
	if (same && (m_satHave[level] || (m_satRid[level] != 0 && now - m_satAskedAt[level] < 2.0 * kHorizonRetry) ||
			now - m_satAskedAt[level] < kHorizonRetry)) return;
	Writer w;
	w.put<int>(ccx); w.put<int>(ccy);
	w.put<unsigned short>((unsigned short)kHorizonStep[level]); w.put<unsigned short>((unsigned short)kHorizonSamples[level]);
	w.put<unsigned short>((unsigned short)kSatelliteSize[level]);
	m_satRid[level] = sendMessage(M_SATELLITE, w.b);
	m_satCx[level] = ccx; m_satCy[level] = ccy;
	m_satHave[level] = FALSE;
	m_satAskedAt[level] = now;
}

void GXWorldStream::updateHorizon()
{
	const Bool on = horizonWanted() && m_active;
	GXHorizon::setActive(on);
	if (!on || !m_connected) return;
	const double now = wsNow();
	// THE GLOBE (28/11/2026): where the grid sits on the Earth, and the whole Earth's picture once (protocol 11)
	GXHorizon::setGeo(m_anchorLat, m_anchorLon);
	if (m_serverProtocol >= 11 && !m_globeHave && (m_globeRid == 0 ? now - m_globeAskedAt >= kHorizonRetry : now - m_globeAskedAt >= 4.0 * kHorizonRetry)) {
		Writer w;
		w.put<unsigned short>((unsigned short)GXHorizon::globeWidthWanted());
		m_globeRid = sendMessage(M_GLOBE, w.b);
		m_globeAskedAt = now;
	}
	const Int midCx = m_winCx + m_window / 2, midCy = m_winCy + m_window / 2;
	for (Int l = 0; l < GXHorizon::LEVELS; ++l) {
		const Int step = kHorizonStep[l];
		// its satellite picture: a grid that came and has none yet (or an incomplete one, again after a while)
		if (m_farAsked[l] && m_farRid[l] == 0) askSatellite(l, m_farCx[l], m_farCy[l]);
		// the grid's middle on its own lattice (a chunk corner that is a whole number of steps from the grid's origin),
		// so the samples of two grids of a level fall on the same places
		const Int lattice = step > m_n ? step / m_n : 1;
		const Int cx = (Int)floorf((Real)midCx / lattice) * lattice, cy = (Int)floorf((Real)midCy / lattice) * lattice;
		const Int dx = cx - m_farCx[l], dy = cy - m_farCy[l];
		// (not `far`: a Windows macro)
		const Bool moved = !m_farAsked[l] || (dx < 0 ? -dx : dx) > kHorizonRecentre[l] || (dy < 0 ? -dy : dy) > kHorizonRecentre[l];
		const Bool stale = m_farAsked[l] && now - m_farAskedAt[l] >= kHorizonRetry && (m_farRid[l] != 0 || !m_farComplete[l]);
		if (!moved && !stale) continue;
		if (!moved && m_farRid[l] != 0 && now - m_farAskedAt[l] < 2.0 * kHorizonRetry) continue;	// still being made
		Writer w;
		w.put<int>(cx); w.put<int>(cy);
		w.put<unsigned short>((unsigned short)step); w.put<unsigned short>((unsigned short)kHorizonSamples[l]);
		m_farRid[l] = sendMessage(M_FARTERRAIN, w.b);
		m_farAsked[l] = TRUE;
		m_farComplete[l] = FALSE;
		m_farCx[l] = cx; m_farCy[l] = cy;
		m_farAskedAt[l] = now;
	}
}

/** The minimap's satellite picture round the window's middle (protocol 10, as the horizon's): asked again when the window
moved, or after kHorizonRetry when it came incomplete. ZHE_SATELLITE=0 or ZHE_MINIMAP=0: never asked. */
void GXWorldStream::askMinimapSatellite()
{
	static const Bool s_off = (getenv("ZHE_SATELLITE") != nullptr && getenv("ZHE_SATELLITE")[0] == '0') ||
		(getenv("ZHE_MINIMAP") != nullptr && getenv("ZHE_MINIMAP")[0] == '0');
	if (s_off || m_serverProtocol < 10 || !m_connected || !m_active) return;
	const Int half = (m_window + 1) / 2;
	const Int ccx = m_winCx + half, ccy = m_winCy + half;
	const double now = wsNow();
	const Bool same = ccx == m_miniSatCx && ccy == m_miniSatCy;
	if (same && (m_miniSatHave || m_miniSatRid != 0 || now - m_miniSatAskedAt < kHorizonRetry)) return;
	if (!same && m_miniSatRid != 0 && now - m_miniSatAskedAt < 1.0) return;		// (one on its way: not one a frame)
	// half a side of chunks from the corner, every kMiniStep cells: the window and a chunk round it
	const Int kMiniStep = 2;
	const Int h = half * m_n / kMiniStep;
	const Int n = 2 * h + 1;
	const Int size = m_window >= 15 ? 1024 : 512;
	if (n > 65535) return;
	Writer w;
	w.put<int>(ccx); w.put<int>(ccy);
	w.put<unsigned short>((unsigned short)kMiniStep); w.put<unsigned short>((unsigned short)n);
	w.put<unsigned short>((unsigned short)size);
	m_miniSatRid = sendMessage(M_SATELLITE, w.b);
	m_miniSatCx = ccx; m_miniSatCy = ccy;
	m_miniSatHave = FALSE;
	m_miniSatAskedAt = now;
}

/** The radar's picture of the window, kMiniSize a side (rows south to north, as the radar's terrain): the satellite where
it reaches (else the ground's own green-brown), shaded by the hills, then the water, the buildings and the roads drawn
over it. Off the game thread's frame budget: at most twice a second, after the window changed. */
void GXWorldStream::composeMinimap()
{
	m_minimapDirty = FALSE;
	m_minimapAt = wsNow();
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr) return;
	const Int S = m_window >= 15 ? 1024 : 512;		// (about 4 m a pixel in the 4 km window)
	const double cu = (double)m_n * MAP_XY_FACTOR;
	const Real W = (Real)(m_window * cu);
	const double ox = m_winCx * cu, oy = m_winCy * cu;		// the window's corner, absolute
	std::vector<unsigned char> img((size_t)S * S * 3);
	const Int border = map->getBorderSizeInline();
	const Int mw = map->getXExtent(), mh = map->getYExtent();
	const Real hs = map->getHeightScale();
	auto heightAt = [&](Real x, Real y) -> Real {
		Int i = (Int)(x / MAP_XY_FACTOR) + border, j = (Int)(y / MAP_XY_FACTOR) + border;
		i = i < 0 ? 0 : i >= mw ? mw - 1 : i;
		j = j < 0 ? 0 : j >= mh ? mh - 1 : j;
		return map->getHeight(i, j) * hs;
	};
	// 1. the ground: the satellite (bilinear), shaded by the slope toward the north-west light
	const Real px = W / (Real)S;
	auto base = [&](int begin, int end) {
		for (Int v = begin; v < end; ++v) {
			const Real y = ((Real)v + 0.5f) * px;
			for (Int u = 0; u < S; ++u) {
				const Real x = ((Real)u + 0.5f) * px;
				Real r = 96.0f, g = 112.0f, b = 80.0f;		// no picture there: a plain land colour
				if (m_miniSatSize > 0 && m_miniSatSpan > 0.0) {
					const double fx = ((ox + x) - m_miniSatX0) / m_miniSatSpan * m_miniSatSize - 0.5;
					const double fy = ((oy + y) - m_miniSatY0) / m_miniSatSpan * m_miniSatSize - 0.5;
					if (fx >= 0.0 && fy >= 0.0 && fx < m_miniSatSize - 1 && fy < m_miniSatSize - 1) {
						const Int ix = (Int)fx, iy = (Int)fy;
						const Real wx = (Real)(fx - ix), wy = (Real)(fy - iy);
						const unsigned char *p00 = &m_miniSat[((size_t)iy * m_miniSatSize + ix) * 3];
						const unsigned char *p10 = p00 + 3, *p01 = p00 + (size_t)m_miniSatSize * 3, *p11 = p01 + 3;
						r = (p00[0] * (1 - wx) + p10[0] * wx) * (1 - wy) + (p01[0] * (1 - wx) + p11[0] * wx) * wy;
						g = (p00[1] * (1 - wx) + p10[1] * wx) * (1 - wy) + (p01[1] * (1 - wx) + p11[1] * wx) * wy;
						b = (p00[2] * (1 - wx) + p10[2] * wx) * (1 - wy) + (p01[2] * (1 - wx) + p11[2] * wx) * wy;
					}
				}
				// the hills: the slope across a pixel, lit from the north-west (soft: the picture keeps its colours)
				const Real dzx = heightAt(x + px, y) - heightAt(x - px, y), dzy = heightAt(x, y + px) - heightAt(x, y - px);
				Real shade = 1.0f + (-dzx + dzy) / (4.0f * px) * 0.9f;
				shade = shade < 0.6f ? 0.6f : shade > 1.35f ? 1.35f : shade;
				unsigned char *o = &img[((size_t)v * S + u) * 3];
				const Real cr = r * shade, cg = g * shade, cb = b * shade;
				o[0] = (unsigned char)(cr > 255.0f ? 255.0f : cr);
				o[1] = (unsigned char)(cg > 255.0f ? 255.0f : cg);
				o[2] = (unsigned char)(cb > 255.0f ? 255.0f : cb);
			}
		}
	};
	gxParallelForEach(S, 16, base);		// (rows apart: each writes only its own)
	// GeneralsX @perf ZeroHourEarth 4/12/2026: the water, the buildings and the roads were blended in one by one on the
	// game thread (~45 ms in a city's 4 km window, twice a shift: two slow frames after every shift). Now each is an op in
	// a list, in the order they were drawn before; the ops are sorted into bands of rows and the bands are drawn over the
	// engine's pool (GXParallel.h). A band writes only its own rows and takes its ops in list order, so every pixel gets
	// the same blends in the same order as before: the same picture.
	struct MiniOp {
		Int u0, v0, u1, v1;						// the pixels it may touch (inclusive; a box: exactly these)
		Real ax, ay, bx, by, rad;				// a road's stamped line (rad > 0), in pixels
		Int steps, r0;
		Int r, g, b, a;							// the colour, a of 256
	};
	std::vector<MiniOp> ops;
	ops.reserve(65536);
	auto box = [&](Int u0, Int v0, Int u1, Int v1, Int r, Int g, Int b, Int a) {
		if (u0 > u1 || v0 > v1 || u1 < 0 || v1 < 0 || u0 >= S || v0 >= S) return;
		const MiniOp op = { u0, v0, u1, v1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0, 0, r, g, b, a };
		ops.push_back(op);
	};
	auto toPx = [&](Real wx) -> Real { return wx / px; };
	// 2. the water: its areas' boxes (a brook's piece: its four corners' box), blue over the picture
	for (size_t s = 0; s < m_waterGrid.size(); ++s) {
		for (size_t k = 0; k < m_waterGrid[s].size(); ++k) {
			const WaterRect &wr = m_waterGrid[s][k];
			box((Int)toPx((Real)wr.x0), (Int)toPx((Real)wr.y0), (Int)toPx((Real)wr.x1), (Int)toPx((Real)wr.y1), 40, 90, 170, 170);
		}
	}
	// 3. the buildings: a grey square each, its footprint's size (at least 2 pixels)
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real cx0 = (Real)((c->cx - m_winCx) * cu), cy0 = (Real)((c->cy - m_winCy) * cu);
		for (size_t q = 0; q < c->objects.size(); ++q) {
			const ChunkObject &o = c->objects[q];
			if (o.kind != KIND_BUILDING || (o.flags & OBJECT_FLAG_DESTROYED) || o.tmpl >= c->strings.size()) continue;
			const std::string &name = c->strings[o.tmpl];
			std::map<std::string, Real>::iterator f = m_miniBuildingRadius.find(name);
			if (f == m_miniBuildingRadius.end()) {
				const ThingTemplate *t = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(name.c_str()), FALSE) : nullptr;
				const Real rad = t != nullptr ? t->getTemplateGeometryInfo().getBoundingCircleRadius() * 0.75f : 30.0f;
				f = m_miniBuildingRadius.insert(std::make_pair(name, rad)).first;
			}
			const Real rp = f->second * (o.scale > 0.0f ? o.scale : 1.0f) / px;
			const Int half = rp < 1.0f ? 1 : (Int)rp;
			const Int cu0 = (Int)toPx(cx0 + o.x), cv0 = (Int)toPx(cy0 + o.y);
			box(cu0 - half, cv0 - half, cu0 + half, cv0 + half, 205, 200, 190, 200);
			// (a darker rim on the south and east: it stands out of the picture)
			box(cu0 - half, cv0 - half - 1, cu0 + half, cv0 - half - 1, 40, 40, 40, 140);
			box(cu0 + half + 1, cv0 - half, cu0 + half + 1, cv0 + half, 40, 40, 40, 140);
		}
	}
	// 4. the roads: their centre lines, wider and yellow for the main roads, thin and pale for the small ones, a dark
	// edge under each
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real cx0 = (Real)((c->cx - m_winCx) * cu), cy0 = (Real)((c->cy - m_winCy) * cu);
		for (size_t q = 0; q < c->lines.size(); ++q) {
			const ChunkLine &line = c->lines[q];
			if (line.points() < 2) continue;
			const std::string name = line.tmpl < c->strings.size() ? c->strings[line.tmpl] : std::string();
			std::string low(name);
			for (size_t k = 0; k < low.size(); ++k) low[k] = (char)tolower((unsigned char)low[k]);
			const Bool major = low.find("highway") != std::string::npos || low.find("motorway") != std::string::npos ||
				low.find("main") != std::string::npos || low.find("primary") != std::string::npos || low.find("4lane") != std::string::npos ||
				low.find("four") != std::string::npos || low.find("bridge") != std::string::npos;
			const Bool minor = low.find("dirt") != std::string::npos || low.find("path") != std::string::npos ||
				low.find("track") != std::string::npos || low.find("trail") != std::string::npos;
			const Real width = major ? 2.2f : minor ? 1.0f : 1.6f;
			const Int cr = major ? 250 : minor ? 200 : 245, cg = major ? 210 : minor ? 180 : 245, cb = major ? 90 : minor ? 140 : 240;
			for (Int pass = 0; pass < 2; ++pass) {
				const Real rad = pass == 0 ? width + 0.9f : width * 0.5f + 0.35f;
				const Int r0 = (Int)ceilf(rad);
				for (Int k = 0; k + 1 < line.points(); ++k) {
					const Real ax = toPx(cx0 + line.xyz[3 * k]), ay = toPx(cy0 + line.xyz[3 * k + 1]);
					const Real bx = toPx(cx0 + line.xyz[3 * k + 3]), by = toPx(cy0 + line.xyz[3 * k + 4]);
					const Real len = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
					MiniOp op;
					op.u0 = (Int)floorf(ax < bx ? ax : bx) - r0 - 1; op.u1 = (Int)ceilf(ax < bx ? bx : ax) + r0 + 1;
					op.v0 = (Int)floorf(ay < by ? ay : by) - r0 - 1; op.v1 = (Int)ceilf(ay < by ? by : ay) + r0 + 1;
					if (op.u1 < 0 || op.v1 < 0 || op.u0 >= S || op.v0 >= S) continue;
					op.ax = ax; op.ay = ay; op.bx = bx; op.by = by; op.rad = rad;
					op.steps = (Int)(len * 2.0f) + 1;
					op.r0 = r0;
					if (pass == 0) { op.r = 30; op.g = 30; op.b = 30; op.a = 90; }
					else { op.r = cr; op.g = cg; op.b = cb; op.a = 240; }
					ops.push_back(op);
				}
			}
		}
	}
	// 5. the nukes' blast marks (4/12/2026, the owner: "the nuke's blast on the minimap too"): soot out to the whole mark,
	// darker towards the bowl, the bowl black
	for (size_t q = 0; q < m_craters.size(); ++q) {
		const Crater &k = m_craters[q];
		const Real cxp = toPx((Real)(k.ax - ox)), cyp = toPx((Real)(k.ay - oy));
		const Real full = craterMarkFull(k);
		const Real radii[3] = { full, full * 0.6f, k.radius };
		const Int shade[3][4] = { { 46, 38, 30, 110 }, { 28, 22, 18, 130 }, { 10, 8, 8, 190 } };
		for (Int layer = 0; layer < 3; ++layer) {
			const Real rad = toPx(radii[layer]);
			if (rad < 0.75f) continue;
			MiniOp op;
			op.r0 = (Int)ceilf(rad);
			op.u0 = (Int)floorf(cxp) - op.r0 - 1; op.u1 = (Int)ceilf(cxp) + op.r0 + 1;
			op.v0 = (Int)floorf(cyp) - op.r0 - 1; op.v1 = (Int)ceilf(cyp) + op.r0 + 1;
			if (op.u1 < 0 || op.v1 < 0 || op.u0 >= S || op.v0 >= S) continue;
			op.ax = op.bx = cxp; op.ay = op.by = cyp; op.rad = rad;
			op.steps = 0;		// (one stamp: a disc)
			op.r = shade[layer][0]; op.g = shade[layer][1]; op.b = shade[layer][2]; op.a = shade[layer][3];
			ops.push_back(op);
		}
	}
	// the bands: each op's index in every band of rows it touches, in list order
	const Int kBand = 32, bands = (S + kBand - 1) / kBand;
	std::vector<std::vector<Int> > byBand((size_t)bands);
	for (size_t k = 0; k < ops.size(); ++k) {
		const Int b0 = (ops[k].v0 < 0 ? 0 : ops[k].v0) / kBand, b1 = (ops[k].v1 > S - 1 ? S - 1 : ops[k].v1) / kBand;
		for (Int bi = b0; bi <= b1; ++bi) byBand[(size_t)bi].push_back((Int)k);
	}
	auto drawBands = [&](int begin, int end) {
		for (Int bi = begin; bi < end; ++bi) {
			const Int lo = bi * kBand, hi = (lo + kBand < S ? lo + kBand : S) - 1;
			auto blend = [&](Int u, Int v, Int r, Int g, Int b, Int a) {
				if (u < 0 || u >= S || v < lo || v > hi) return;
				unsigned char *o = &img[((size_t)v * S + u) * 3];
				o[0] = (unsigned char)((o[0] * (256 - a) + r * a) >> 8);
				o[1] = (unsigned char)((o[1] * (256 - a) + g * a) >> 8);
				o[2] = (unsigned char)((o[2] * (256 - a) + b * a) >> 8);
			};
			const std::vector<Int> &mine = byBand[(size_t)bi];
			for (size_t q = 0; q < mine.size(); ++q) {
				const MiniOp &op = ops[(size_t)mine[q]];
				if (op.rad <= 0.0f) {
					const Int v0 = op.v0 < lo ? lo : op.v0, v1 = op.v1 > hi ? hi : op.v1;
					const Int u0 = op.u0 < 0 ? 0 : op.u0, u1 = op.u1 > S - 1 ? S - 1 : op.u1;
					for (Int v = v0; v <= v1; ++v)
						for (Int u = u0; u <= u1; ++u) blend(u, v, op.r, op.g, op.b, op.a);
					continue;
				}
				for (Int s = 0; s <= op.steps; ++s) {
					const Real t = op.steps > 0 ? (Real)s / (Real)op.steps : 0.0f, x = op.ax + (op.bx - op.ax) * t, y = op.ay + (op.by - op.ay) * t;
					const Int iy = (Int)y;
					if (iy + op.r0 < lo || iy - op.r0 > hi) continue;
					for (Int dv = -op.r0; dv <= op.r0; ++dv) {
						if (iy + dv < lo || iy + dv > hi) continue;
						for (Int du = -op.r0; du <= op.r0; ++du) {
							const Real ex = (Real)((Int)x + du) + 0.5f - x, ey = (Real)(iy + dv) + 0.5f - y;
							if (ex * ex + ey * ey > op.rad * op.rad) continue;
							blend((Int)x + du, iy + dv, op.r, op.g, op.b, op.a);
						}
					}
				}
			}
		}
	};
	gxParallelForEach(bands, 1, drawBands);
	gxRadarSetStreamPicture(img.data(), S);
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace) wsLog("minimap %dx%d made in %.1f ms (satellite %s)", S, S, (wsNow() - m_minimapAt) * 1000.0,
		m_miniSatSize > 0 ? (m_miniSatHave ? "whole" : "part") : "none yet");
}

/** The radar shows the window as it is now: height range (float heights around ZBASE), shading and colours. */
void GXWorldStream::refreshRadar()
{
	m_radarDirty = FALSE;
	m_lastRadar = wsNow();
	m_minimapDirty = TRUE;		// (the minimap's picture too, soon: composeMinimap)
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map != nullptr && TheTerrainLogic != nullptr) {
		TheTerrainLogic->setStreamHeightRange(map->getMinSample() * MAP_HEIGHT_SCALE, map->getMaxSample() * MAP_HEIGHT_SCALE);
	}
	if (TheRadar != nullptr && TheTerrainLogic != nullptr) {
		TheRadar->refreshTerrainRange(TheTerrainLogic);
		TheRadar->refreshTerrain(TheTerrainLogic);
		TheRadar->refreshObjects();		// the units' dots moved with the shift too: not 6 frames late
	}
	// the horizon past the window: the window's own ground, a little darker, and a haze between it and the sky
	if (TheTerrainVisual != nullptr) {
		const Real size = m_window * m_n * MAP_XY_FACTOR;
		Real r = 0, g = 0, b = 0;
		Int samples = 0;
		for (Int j = 0; j < 12; ++j) {
			for (Int i = 0; i < 12; ++i) {
				RGBColor c;
				TheTerrainVisual->getTerrainColorAt((i + 0.5f) * size / 12.0f, (j + 0.5f) * size / 12.0f, &c);
				r += c.red; g += c.green; b += c.blue;
				++samples;
			}
		}
		if (samples > 0) {
			r /= samples; g /= samples; b /= samples;
			auto pack = [](Real cr, Real cg, Real cb) {
				const Int ir = REAL_TO_INT(cr * 255.0f), ig = REAL_TO_INT(cg * 255.0f), ib = REAL_TO_INT(cb * 255.0f);
				return (UnsignedInt)(((ir < 0 ? 0 : ir > 255 ? 255 : ir) << 16) | ((ig < 0 ? 0 : ig > 255 ? 255 : ig) << 8) | (ib < 0 ? 0 : ib > 255 ? 255 : ib));
			};
			const Real k = 0.8f;					// the far land is a shade darker than the ground underfoot
			const Real h = 0.6f;					// how much of the sky is in the haze
			g_gxHorizonGround = pack(r * k, g * k, b * k) | 0xFF000000;
			g_gxHorizonHaze = pack(r * (1 - h) + 0.66f * h, g * (1 - h) + 0.73f * h, b * (1 - h) + 0.80f * h) | 0xFF000000;
		}
	}
}

void GXWorldStream::populate(Chunk *c)
{
	if (c->populated) return;
	c->populated = TRUE;
	if (!m_settings.buildings) return;
	const ChunkKey key = { c->cx, c->cy };
	for (size_t i = 0; i < c->objects.size(); ++i) {
		const ChunkObject &o = c->objects[i];
		// buildings and the town's props (graves, playgrounds, benches, parked cars) are game objects; trees are not.
		// A destroyed building comes back as its ruin (createQueued); a destroyed prop does not come back
		if ((o.kind != KIND_BUILDING && o.kind != KIND_PROP) || o.created != INVALID_ID) continue;
		if ((o.flags & OBJECT_FLAG_DESTROYED) && o.kind != KIND_BUILDING) continue;
		Pending p = { key, i };
		m_createQueue.push_back(p);
	}
}

/** Remove the chunk's objects from the game (it left the window). An object that is already gone was destroyed
by the player: the world server is told, and it stays gone. */
void GXWorldStream::depopulate(Chunk *c)
{
	for (size_t i = 0; i < c->objects.size(); ++i) {
		ChunkObject &o = c->objects[i];
		if (o.created == INVALID_ID) continue;
		Object *obj = TheGameLogic->findObjectByID(o.created);
		if ((obj == nullptr || obj->isEffectivelyDead()) && !(o.flags & OBJECT_FLAG_DESTROYED)) {		// a ruin: told already
			o.flags |= OBJECT_FLAG_DESTROYED;
			Writer w;
			w.put<unsigned long long>(o.id);
			sendMessage(M_DESTROYED, w.b);
		}
		if (obj != nullptr) {
			TheGameLogic->destroyObject(obj);
		}
		o.created = INVALID_ID;
	}
	c->populated = FALSE;
	c->farModels = FALSE;		// its models come back (updateFarModels); any still standing stay
}

/** TREES. The server places them (forests, orchards, parks, scrub; conifers higher up). They are drawn by the
terrain's tree buffer - the same instanced drawing a map's trees get - with no game object behind them, so tens of
thousands cost little; they sway, but do not block or burn. After a shift (they all moved) or when chunks came, the
buffer is filled again from the window's chunks, nearest the camera first:
	TREES_OPTIMIZED - every tree within two chunks of the window's middle, one in three farther out, no bushes there,
	                  at most kOptimizedTrees;
	TREES_UNLIMITED - every tree and bush near; when the window holds more than the buffer (64,000; the iPad 32,000), the
	                  chunks past kTreesFullRing thinned evenly - just as much as it takes - so the forest reaches the
	                  window's edge (6/12/2026, the owner: they vanished far off) */
static const Int kOptimizedTrees = 12000;
static const Int kUnlimitedTrees = GX_TREE_MAX_TREES;
static const Int kTreesFullRing = 3;			///< UNLIMITED: chunks this near the middle never thinned

const W3DTreeDrawModuleData *GXWorldStream::treeDataOf(const std::string &name)
{
	std::map<std::string, const W3DTreeDrawModuleData *>::iterator d = m_treeData.find(name);
	if (d != m_treeData.end()) return d->second;
	const W3DTreeDrawModuleData *found = nullptr;
	const ThingTemplate *tmpl = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(name.c_str()), FALSE) : nullptr;
	if (tmpl != nullptr) {
		const ModuleInfo &mi = tmpl->getDrawModuleInfo();
		for (Int m = 0; m < mi.getCount() && found == nullptr; ++m) {
			if (mi.getNthName(m).compareNoCase("W3DTreeDraw") == 0) found = (const W3DTreeDrawModuleData *)mi.getNthData(m);
		}
	}
	if (found == nullptr) wsLog("tree %s has no W3DTreeDraw: not drawn", name.c_str());
	m_treeData.insert(std::make_pair(name, found));
	return found;
}

/** The stump a tree felled by a nuke's wave leaves: the community patch's burnt one (its pine's, without it). */
const W3DTreeDrawModuleData *GXWorldStream::stumpData()
{
	const W3DTreeDrawModuleData *d = treeDataOf("TreeBurnedStump");
	return d != nullptr ? d : treeDataOf("TreePineStump");
}

void GXWorldStream::rebuildTrees()
{
	m_treesDirty = FALSE;
	const double t0 = wsNow();
	if (TheTerrainRenderObject == nullptr) return;
	TheTerrainRenderObject->streamClearTrees();
	m_treesDrawn = m_treesInWindow = 0;
	if (m_settings.treeMode == GXWorldSettings::TREES_OFF || TheThingFactory == nullptr) return;
	const Bool optimized = m_settings.treeMode != GXWorldSettings::TREES_UNLIMITED;
	const Int cap = optimized ? kOptimizedTrees : kUnlimitedTrees;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	// the window's chunks, nearest the camera first (a cap then leaves out the far ones)
	std::vector<std::pair<Int, Chunk *> > order;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		order.push_back(std::make_pair(focusDistance(c), c));
	}
	std::stable_sort(order.begin(), order.end(),
		[](const std::pair<Int, Chunk *> &a, const std::pair<Int, Chunk *> &b) { return a.first < b.first; });
	// UNLIMITED: the far chunks' stride - 1 while all of them fit, else the least that does (bushes go first)
	Int farStride = 1;
	if (!optimized) {
		Int nearTrees = 0, farTrees = 0;
		for (size_t k = 0; k < order.size(); ++k) {
			const Chunk *c = order[k].second;
			Int n = 0;
			for (size_t i = 0; i < c->objects.size(); ++i) if (c->objects[i].kind == KIND_TREE) ++n;
			(order[k].first > kTreesFullRing ? farTrees : nearTrees) += n;
		}
		while (farStride < 8 && nearTrees + farTrees / farStride > cap) ++farStride;
		static Int s_said = -1;
		if (s_said != farStride) {
			s_said = farStride;
			wsLog("trees: %d near, %d far - the far ones every %d%s", nearTrees, farTrees, farStride, farStride > 1 ? " (no bushes)" : "");
		}
	}
	for (size_t k = 0; k < order.size(); ++k) {
		Chunk *c = order[k].second;
		const Bool thin = optimized && order[k].first > 2;
		const Int stride = !optimized && order[k].first > kTreesFullRing ? farStride : 1;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		std::vector<const W3DTreeDrawModuleData *> data(c->strings.size(), nullptr);
		std::vector<char> looked(c->strings.size(), 0), bush(c->strings.size(), 0);
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_TREE || (o.flags & OBJECT_FLAG_DESTROYED)) continue;
			Bool felled = FALSE;
			// (6/12/2026) a tree a dozer pushed over: gone (it lies under the earth it moved)
			if (!m_earthFelled.empty() && earthFelledTree(c->cx * (double)chunkUnits + o.x, c->cy * (double)chunkUnits + o.y)) continue;
			if (!m_craters.empty()) {
				const double ax = c->cx * (double)chunkUnits + o.x, ay = c->cy * (double)chunkUnits + o.y;
				if (insideCrater(ax, ay)) continue;
				// (4/12/2026, the owner: "where the nuke flattened the trees, the stumps") - a felled tree: its burnt stump
				felled = felledTree(ax, ay);
			}
			++m_treesInWindow;
			if (!looked[o.tmpl]) {
				looked[o.tmpl] = 1;
				const std::string &name = c->strings[o.tmpl];
				bush[o.tmpl] = name.compare(0, 4, "Bush") == 0;
				data[o.tmpl] = treeDataOf(name);
			}
			if (data[o.tmpl] == nullptr) continue;
			if (felled && (bush[o.tmpl] || stumpData() == nullptr)) continue;	// (a bush burns away)
			if (thin && (bush[o.tmpl] || (o.id % 3) != 0)) continue;		// thinned evenly: by the tree's own id
			if (stride > 1 && (bush[o.tmpl] || (o.id % stride) != 0)) continue;
			if (m_treesDrawn >= cap) break;
			Coord3D at;
			at.x = ox + o.x;
			at.y = oy + o.y;
			at.z = o.z;
			TheTerrainRenderObject->addTree(INVALID_DRAWABLE_ID, at, o.scale, o.angle, 0.0f, felled ? stumpData() : data[o.tmpl]);
			++m_treesDrawn;
		}
	}
	m_treesDrawn = TheTerrainRenderObject->streamTreeCount();
	m_lastTreeMs = (wsNow() - t0) * 1000.0;
}

/** Create up to `budget` queued objects this frame, so a new strip of town appears over a few frames instead of
stalling one; `budgetMs` > 0 also stops it once that much of the frame is spent (one object at least). */
void GXWorldStream::createQueued(Int budget, double budgetMs)
{
	if (m_createQueue.empty()) return;
	Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
	if (civ == nullptr) civ = ThePlayerList->getNeutralPlayer();
	Team *team = civ->getDefaultTeam();
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const double t0 = wsNow();
	const Int first = budget;
	while (budget > 0 && !m_createQueue.empty()) {
		if (budgetMs > 0.0 && budget < first && (wsNow() - t0) * 1000.0 >= budgetMs) break;
		const Pending p = m_createQueue.front();
		m_createQueue.pop_front();
		std::map<ChunkKey, Chunk *>::iterator it = m_chunks.find(p.key);
		if (it == m_chunks.end()) continue;
		Chunk *c = it->second;
		if (!c->populated || !inWindow(c->cx, c->cy) || p.index >= c->objects.size()) continue;
		ChunkObject &o = c->objects[p.index];
		const Bool ruin = (o.flags & OBJECT_FLAG_DESTROYED) != 0;
		if (o.created != INVALID_ID || (ruin && o.kind != KIND_BUILDING)) continue;
		const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(c->strings[o.tmpl].c_str()), FALSE);
		if (tmpl == nullptr) continue;
		Object *obj = TheThingFactory->newObject(tmpl, team);
		if (obj == nullptr) continue;
		dropFarModel(o);		// the real one takes the model's place, in the same frame
		Coord3D pos;
		pos.x = (c->cx - m_winCx) * chunkUnits + o.x;
		pos.y = (c->cy - m_winCy) * chunkUnits + o.y;
		pos.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
		obj->setOrientation(o.angle);
		obj->setPosition(&pos);
		if (ruin) {
			makeRuin(obj);		// destroyed before: it stands again as what its collapse left (no pathfinder cells)
			o.created = obj->getID();
			--budget;
			continue;
		}
		for (BehaviorModule **mod = obj->getBehaviorModules(); *mod; ++mod) {
			CreateModuleInterface *create = (*mod)->getCreate();
			if (create != nullptr) create->onBuildComplete();
		}
		team->setActive();
		TheAI->pathfinder()->addObjectToPathfindMap(obj);
		o.created = obj->getID();
		--budget;
	}
}

/** FAR MODELS (kFarModelsMax): only in the big window that moves, with BUILDINGS_FAR, and not in the black world (a model
would show what was never seen). */
Bool GXWorldStream::farModelsOn() const
{
	return m_settings.buildingMode == GXWorldSettings::BUILDINGS_FAR && objectsNearOnly() &&
		m_settings.worldView != GXWorldSettings::VIEW_BLACK && TheThingFactory != nullptr && TheGameClient != nullptr;
}

/** The window's chunks past the objects' ring whose buildings have no models yet: queued, nearest the ring first, while
the cap allows. Cheap when nothing is new (a flag a chunk); called every frame. */
void GXWorldStream::updateFarModels()
{
	if (!farModelsOn()) return;
	std::vector<std::pair<Int, Chunk *> > order;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (c->farModels || c->populated || !c->applied || !inWindow(c->cx, c->cy)) continue;
		order.push_back(std::make_pair(objectRingDistance(c), c));
	}
	if (order.empty()) return;
	std::stable_sort(order.begin(), order.end(),
		[](const std::pair<Int, Chunk *> &a, const std::pair<Int, Chunk *> &b) { return a.first < b.first; });
	for (size_t k = 0; k < order.size(); ++k) {
		Chunk *c = order[k].second;
		if (m_farModels + (Int)m_farQueue.size() >= kFarModelsMax) break;
		c->farModels = TRUE;
		const ChunkKey key = { c->cx, c->cy };
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_BUILDING || o.model != INVALID_DRAWABLE_ID || o.created != INVALID_ID) continue;
			Pending p = { key, i };
			m_farQueue.push_back(p);
		}
	}
}

/** Up to `budget` queued models this frame (or budgetMs): the building's drawable alone, where its object would stand. */
void GXWorldStream::createFarQueued(Int budget, double budgetMs)
{
	if (!m_farDoomed.empty()) flushFarDoomed(budgetMs);
	updateFarModels();
	if (m_farQueue.empty()) return;
	if (!farModelsOn()) { m_farQueue.clear(); return; }
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const double t0 = wsNow();
	const Int first = budget;
	while (budget > 0 && !m_farQueue.empty()) {
		if (budget < first && (wsNow() - t0) * 1000.0 >= budgetMs) break;
		const Pending p = m_farQueue.front();
		m_farQueue.pop_front();
		std::map<ChunkKey, Chunk *>::iterator it = m_chunks.find(p.key);
		if (it == m_chunks.end()) continue;
		Chunk *c = it->second;
		if (c->populated || !c->applied || !c->farModels || !inWindow(c->cx, c->cy) || p.index >= c->objects.size()) continue;
		ChunkObject &o = c->objects[p.index];
		if (o.model != INVALID_DRAWABLE_ID || o.created != INVALID_ID) continue;
		const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(c->strings[o.tmpl].c_str()), FALSE);
		if (tmpl == nullptr) continue;
		// no shadow (far off it is a few pixels and costs as much as the model), not saved, and still: updated on its
		// first frames only (DRAWABLE_STATUS_GX_STILL), so thousands cost no frame time
		Drawable *draw = TheThingFactory->newDrawable(tmpl, (DrawableStatusBits)(DRAWABLE_STATUS_NO_SAVE | DRAWABLE_STATUS_GX_STILL));
		if (draw == nullptr) continue;
		draw->setOrientation(o.angle);
		placeFarModel(draw, (c->cx - m_winCx) * chunkUnits + o.x, (c->cy - m_winCy) * chunkUnits + o.y);
		if (o.flags & OBJECT_FLAG_DESTROYED) {		// a ruin far off too (as makeRuin draws it)
			Bool collapses = FALSE;
			const ModuleInfo &mi = tmpl->getBehaviorModuleInfo();
			for (Int m = 0; m < mi.getCount(); ++m) {
				if (mi.getNthName(m).compareNoCase("StructureCollapseUpdate") == 0) collapses = TRUE;
			}
			draw->setModelConditionState(collapses ? MODELCONDITION_POST_COLLAPSE : MODELCONDITION_RUBBLE);
		}
		o.model = draw->getID();
		++m_farModels;
		--budget;
	}
}

void GXWorldStream::dropFarModel(ChunkObject &o)
{
	if (o.model == INVALID_DRAWABLE_ID) return;
	Drawable *draw = TheGameClient != nullptr ? TheGameClient->findDrawableByID(o.model) : nullptr;
	if (draw != nullptr) TheGameClient->destroyDrawable(draw);
	o.model = INVALID_DRAWABLE_ID;
	if (m_farModels > 0) --m_farModels;
}

void GXWorldStream::retireFarModels(Chunk *c)
{
	for (size_t i = 0; i < c->objects.size(); ++i) {
		ChunkObject &o = c->objects[i];
		if (o.model == INVALID_DRAWABLE_ID) continue;
		Drawable *draw = TheGameClient != nullptr ? TheGameClient->findDrawableByID(o.model) : nullptr;
		if (draw != nullptr) {
			draw->setDrawableHidden(TRUE);		// (it stays where it stood: after the shift that is a place in the window)
			m_farDoomed.push_back(o.model);
		}
		o.model = INVALID_DRAWABLE_ID;
		if (m_farModels > 0) --m_farModels;
	}
	c->farModels = FALSE;
}

void GXWorldStream::flushFarDoomed(double budgetMs)
{
	const double t0 = wsNow();
	Int done = 0;
	while (!m_farDoomed.empty()) {
		if (done >= 32 && (wsNow() - t0) * 1000.0 >= budgetMs) break;
		const DrawableID id = m_farDoomed.back();
		m_farDoomed.pop_back();
		Drawable *draw = TheGameClient != nullptr ? TheGameClient->findDrawableByID(id) : nullptr;
		if (draw != nullptr) TheGameClient->destroyDrawable(draw);
		++done;
	}
}

void GXWorldStream::clearFarModels(Chunk *c)
{
	for (size_t i = 0; i < c->objects.size(); ++i) dropFarModel(c->objects[i]);
	c->farModels = FALSE;
}

void GXWorldStream::moveFarModels(Real dx, Real dy)
{
	if (m_farModels == 0 || TheGameClient == nullptr) return;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->farModels) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			ChunkObject &o = c->objects[i];
			if (o.model == INVALID_DRAWABLE_ID) continue;
			Drawable *draw = TheGameClient->findDrawableByID(o.model);
			if (draw == nullptr) { o.model = INVALID_DRAWABLE_ID; if (m_farModels > 0) --m_farModels; continue; }
			const Coord3D *pos = draw->getPosition();
			placeFarModel(draw, pos->x - dx, pos->y - dy);		// nearer the edge or farther from it now: sunk anew
		}
	}
}

void GXWorldStream::placeFarModel(Drawable *draw, Real x, Real y)
{
	Coord3D pos;
	pos.x = x;
	pos.y = y;
	pos.z = TheTerrainLogic->getGroundHeight(x, y);
	const Real side = m_window * m_n * MAP_XY_FACTOR;
	Real d = x < side - x ? x : side - x;
	if (y < d) d = y;
	if (side - y < d) d = side - y;
	Real t = 1.0f - d / (kFarSinkChunks * m_n * MAP_XY_FACTOR);
	if (t > 0.0f) {
		if (t > 1.0f) t = 1.0f;
		t = t * t * (3.0f - 2.0f * t);
		t *= 1.15f;									// under the ground a little before the edge
		if (t > 1.0f) t = 1.0f;
		const ThingTemplate *tmpl = draw->getTemplate();
		Real h = tmpl != nullptr ? tmpl->getTemplateGeometryInfo().getMaxHeightAbovePosition() : 0.0f;
		h = h * 1.2f + 5.0f;								// roofs and towers reach a little past the geometry
		if (h < 25.0f) h = 25.0f;
		pos.z -= t * h;
	}
	draw->setPosition(&pos);
}

/** A building the player destroyed comes back with its chunk as a ruin, not as nothing: drawn as its collapse leaves
it (POST_COLLAPSE where it has a StructureCollapseUpdate, else RUBBLE), dead (no health bar, no target, no garrison, off
the radar), and kept out of the pathfinder, as a collapsed building's rubble is walked over. */
void GXWorldStream::makeRuin(Object *obj)
{
	if (obj == nullptr) return;
	Bool collapses = FALSE;
	const ModuleInfo &mi = obj->getTemplate()->getBehaviorModuleInfo();
	for (Int m = 0; m < mi.getCount(); ++m) {
		if (mi.getNthName(m).compareNoCase("StructureCollapseUpdate") == 0) collapses = TRUE;
	}
	Drawable *draw = obj->getDrawable();
	if (draw != nullptr) {
		draw->clearModelConditionState(MODELCONDITION_RUBBLE);
		draw->setModelConditionState(collapses ? MODELCONDITION_POST_COLLAPSE : MODELCONDITION_RUBBLE);
	}
	obj->setEffectivelyDead(TRUE);
}

Object *GXWorldStream::findVehicle()
{
	Object *obj = m_vehicleID != INVALID_ID ? TheGameLogic->findObjectByID(m_vehicleID) : nullptr;
	if (obj != nullptr && !obj->isEffectivelyDead()) return obj;
	return nullptr;
}

/** The test vehicle is the centre only while the camera is locked on it. The player who lets the camera go (free
camera, scrolling away) takes the window along with the camera, like the RTS mode: else the camera could fly past the
window's end, where nothing can be ordered. Locked again: Ctrl+F9 off. */
Bool GXWorldStream::followingVehicle()
{
	Object *vehicle = findVehicle();
	if (vehicle == nullptr || m_settings.spawnMode != GXWorldSettings::SPAWN_VEHICLE || !m_settings.followCamera) return FALSE;
	if (m_cameraFrames > 0) return TRUE;		// the start: the lock is set a few frames in
	return TheTacticalView != nullptr && TheTacticalView->getCameraLock() == vehicle->getID();
}

/** The test vehicle selected on the screen (health bar, command bar) but not in the simulation's selection (orders
go to the simulation's group: it would not obey), or the other way round, for two checks in a row (the simulation
takes a selection a few frames after the screen): both are made to hold it, as a click on it does - the screen
selects the drawable, and a select message makes the simulation's group and lets the command translator give orders. */
void GXWorldStream::checkVehicleSelection()
{
	Object *vehicle = findVehicle();
	Player *local = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	if (vehicle == nullptr || local == nullptr || vehicle->getControllingPlayer() != local || vehicle->getDrawable() == nullptr ||
			TheAI == nullptr || TheInGameUI == nullptr) {
		m_selectionMismatch = 0;
		return;
	}
	Drawable *draw = vehicle->getDrawable();
	// the zombie run: with nothing selected at all (two checks in a row) the Humvee is selected again - it is the shop,
	// and its command bar must not just go away
	if (TheInGameUI->getSelectCount() == 0) {
		m_selectionMismatch = 0;
		return;
	}
	const Bool onScreen = draw->isSelected();
	AIGroupPtr group = TheAI->createGroup();
#if RETAIL_COMPATIBLE_AIGROUP
	local->getCurrentSelectionAsAIGroup(group);
#else
	local->getCurrentSelectionAsAIGroup(group.Peek());
#endif
	const Bool inLogic = group->isMember(vehicle);
#if RETAIL_COMPATIBLE_AIGROUP
	TheAI->destroyGroup(group);
#else
	group->removeAll();
#endif
	if (onScreen == inLogic) {
		m_selectionMismatch = 0;
		return;
	}
	if (++m_selectionMismatch < 2) return;
	m_selectionMismatch = 0;
	wsLog("the test vehicle was selected %s only: selected again in both", onScreen ? "on the screen" : "in the simulation");
	if (!onScreen) TheInGameUI->selectDrawable(draw);
	GameMessage *sel = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP_NO_SOUND);
	sel->appendBooleanArgument(FALSE);
	sel->appendObjectIDArgument(vehicle->getID());
}

/** The test vehicle selected as a click selects it: on the screen, and the simulation's group by a select message
(the command translator gives orders only to a group it has seen made). Added to what is selected. */
void GXWorldStream::selectVehicle(Object *vehicle)
{
	if (vehicle == nullptr || vehicle->getDrawable() == nullptr || TheInGameUI == nullptr) return;
	TheInGameUI->selectDrawable(vehicle->getDrawable());
	GameMessage *sel = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP_NO_SOUND);
	sel->appendBooleanArgument(FALSE);
	sel->appendObjectIDArgument(vehicle->getID());
}

/** A unit of the local player at the spawn point (on the nearest road), selected. */
Object *GXWorldStream::spawnUnit(const char *templateName, Real heading)
{
	const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(templateName), FALSE);
	Player *player = ThePlayerList->getLocalPlayer();
	if (tmpl == nullptr || player == nullptr) { wsLog("no %s template or no local player", templateName); return nullptr; }
	Object *obj = TheThingFactory->newObject(tmpl, player->getDefaultTeam());
	if (obj == nullptr) return nullptr;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	Coord3D pos;
	pos.x = (Real)(m_spawnX - (double)m_winCx * chunkUnits);
	pos.y = (Real)(m_spawnY - (double)m_winCy * chunkUnits);
	pos.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
	obj->setOrientation(heading);
	obj->setPosition(&pos);
	player->getDefaultTeam()->setActive();
	TheGameLogic->selectObject(obj, TRUE, player->getPlayerMask(), TRUE);
	// ... and through the message stream, as a click would: the command translator only gives move orders to a
	// selected group it has seen created (CommandTranslator m_teamExists) - without this the unit took build orders
	// from its buttons but no move order until the player selected it again by hand
	GameMessage *sel = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP);
	sel->appendBooleanArgument(TRUE);
	sel->appendObjectIDArgument(obj->getID());
	wsLog("%s at %.0f,%.0f,%.0f", templateName, pos.x, pos.y, pos.z);
	return obj;
}

/** UNITS OUTSIDE THE WINDOW. The map is only the window: a unit the window left behind would stand off the map, where
the game pulls it back on and hurts it. So it is taken out of the game and kept here - its type, owner, health,
veterancy, heading and its place in the world - and made again at that very place when the window comes back to it,
however far away the camera went meanwhile. The world's own buildings come and go with their chunks instead. */
void GXWorldStream::parkUnitsOutside()
{
	if (TheGameLogic == nullptr || ThePlayerList == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real extent = m_window * chunkUnits;
	std::set<ObjectID> world;		// the chunks' buildings
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const std::vector<ChunkObject> &objs = it->second->objects;
		for (size_t i = 0; i < objs.size(); ++i) if (objs[i].created != INVALID_ID) world.insert(objs[i].created);
	}
	std::vector<Object *> out;
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		const Coord3D *p = obj->getPosition();
		if (p->x >= 0.0f && p->y >= 0.0f && p->x < extent && p->y < extent) continue;
		// (a chunk that left the window destroys its buildings, but they leave the list only at the end of the frame)
		if (obj->isDestroyed() || obj->isContained() || obj->isEffectivelyDead() || world.find(obj->getID()) != world.end()) continue;
		if (obj->isKindOf(KINDOF_PROJECTILE) || obj->isKindOf(KINDOF_INERT) || obj->isKindOf(KINDOF_BRIDGE) ||
				obj->isKindOf(KINDOF_BRIDGE_TOWER)) continue;
		if (inPocket(obj->getPosition())) continue;		// the pocket's (its buildings; what they make goes out by pocketUpdate)
		if (pocketWanted(obj)) { pocketObject(obj); continue; }		// a building of the player's: alive, in the pocket
		out.push_back(obj);
	}
	parkObjects(out);
}

/** The conquest's armies marching past the window: one that has come to the window's edge on its way to a far goal
is parked there with that goal, and the district map marches it on (GXConquest::marchParked). */
void GXWorldStream::edgePark()
{
	if (!m_conquest.active() || m_farGoals.empty() || TheGameLogic == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	std::vector<Object *> out;
	for (size_t f = 0; f < m_farGoals.size(); ++f) {
		Object *o = TheGameLogic->findObjectByID(m_farGoals[f].obj);
		if (o == nullptr || o->isEffectivelyDead() || o->isDestroyed() || o->isContained()) continue;
		AIUpdateInterface *ai = o->getAIUpdateInterface();
		if (ai == nullptr || ai->isAttacking()) continue;
		const double ax = (double)m_winCx * chunkUnits + o->getPosition()->x, ay = (double)m_winCy * chunkUnits + o->getPosition()->y;
		// at its edge point, or stopped (houses, a crowd at the point) within 400 of the window's edge
		const Real extent = m_window * chunkUnits, px = o->getPosition()->x, py = o->getPosition()->y;
		const Real toEdge = min(min(px, py), min(extent - px, extent - py));
		const Bool atPoint = fabs(ax - m_farGoals[f].ix) + fabs(ay - m_farGoals[f].iy) <= 160.0;
		// (one pressing on at the very edge - the border cells, a corner - never stops moving: close is enough)
		if (!atPoint && !(toEdge < 400.0f && !ai->isMoving()) && !(toEdge < 250.0f)) continue;		// not at the edge yet
		out.push_back(o);
	}
	if (out.empty()) return;
	parkObjects(out);
	for (size_t i = 0; i < out.size(); ++i) {
		for (size_t f = 0; f < m_farGoals.size();) {
			if (m_farGoals[f].obj == out[i]->getID()) { m_farGoals[f] = m_farGoals.back(); m_farGoals.pop_back(); continue; }
			++f;
		}
	}
}

void GXWorldStream::parkObjects(const std::vector<Object *> &out)
{
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	for (size_t i = 0; i < out.size(); ++i) {
		Object *obj = out[i];
		ParkedUnit u;
		u.tmpl = obj->getTemplate()->getName().str();
		Player *owner = obj->getControllingPlayer();
		u.player = owner != nullptr ? owner->getPlayerIndex() : -1;
		u.ax = (double)m_winCx * chunkUnits + obj->getPosition()->x;
		u.ay = (double)m_winCy * chunkUnits + obj->getPosition()->y;
		u.angle = obj->getOrientation();
		BodyModuleInterface *body = obj->getBodyModule();
		u.health = body != nullptr ? body->getHealth() : 0.0f;
		u.maxHealth = body != nullptr ? body->getMaxHealth() : 0.0f;
		u.veterancy = obj->getExperienceTracker() != nullptr ? (Int)obj->getExperienceTracker()->getVeterancyLevel() : 0;
		u.selected = obj->getDrawable() != nullptr && obj->getDrawable()->isSelected();
		u.vehicle = obj->getID() == m_vehicleID;
		u.zombie = -1;
		// ZeroHourEarth 23/11/2026: its way on (an army marching to a town far off kept stopping where it was parked)
		u.hasGoal = FALSE;
		u.gx = u.gy = 0.0;
		AIUpdateInterface *uai = obj->getAIUpdateInterface();
		// its speed for the district map's march (a locomotor's speeds are per logic frame)
		u.speed = 0.0f;
		if (uai != nullptr && uai->getCurLocomotor() != nullptr)
			u.speed = uai->getCurLocomotor()->getMaxSpeedForCondition(BODY_PRISTINE) * (Real)LOGICFRAMES_PER_SECOND;
		for (size_t f = 0; f < m_farGoals.size(); ++f) {
			if (m_farGoals[f].obj != obj->getID()) continue;
			u.hasGoal = TRUE;		// still on its way to a goal past the window
			u.gx = m_farGoals[f].gx;
			u.gy = m_farGoals[f].gy;
		}
		if (!u.hasGoal && uai != nullptr && uai->isMoving() && uai->getGoalPosition() != nullptr && !obj->isKindOf(KINDOF_STRUCTURE)) {
			const Coord3D *g = uai->getGoalPosition();
			if (fabsf(g->x - obj->getPosition()->x) + fabsf(g->y - obj->getPosition()->y) > 50.0f) {
				u.hasGoal = TRUE;
				u.gx = (double)m_winCx * chunkUnits + g->x;
				u.gy = (double)m_winCy * chunkUnits + g->y;
			}
		}
		std::map<ObjectID, Int>::iterator z = m_zByObject.find(obj->getID());
		if (z != m_zByObject.end()) {		// a zombie: parked, still alive (it counts), not a kill
			u.zombie = z->second;
			m_zombies[(size_t)z->second].state = Z_PARKED;
			m_zombies[(size_t)z->second].obj = INVALID_ID;
			m_zombies[(size_t)z->second].farSince = 0;
			m_zByObject.erase(z);
		}
		m_parkedUnits.push_back(u);
		++m_unitsParked;
		wsLog("unit parked: %s of player %d at %.0f,%.0f, health %.0f, speed %.0f", u.tmpl.c_str(), u.player, u.ax, u.ay,
			u.health, u.speed);
		TheGameLogic->destroyObject(obj);
	}
}

// ---- THE POCKET (see PocketEntry) -----------------------------------------------------------------------------------
Bool GXWorldStream::pocketWanted(const Object *obj) const
{
	if (!m_conquest.active() || obj == nullptr || ThePlayerList == nullptr) return FALSE;
	if (obj->getControllingPlayer() == nullptr || obj->getControllingPlayer() != ThePlayerList->getLocalPlayer()) return FALSE;
	if (!obj->isKindOf(KINDOF_STRUCTURE)) return FALSE;
	// a mine or a trap stays a thing of its place (parked, as before)
	return !obj->isKindOf(KINDOF_MINE) && !obj->isKindOf(KINDOF_BOOBY_TRAP) && !obj->isKindOf(KINDOF_DEMOTRAP);
}

Coord3D GXWorldStream::pocketSpot(Int slot) const
{
	Coord3D p;
	p.x = kPocketOrigin - (Real)(slot % 16) * kPocketStep;
	p.y = kPocketOrigin - (Real)(slot / 16) * kPocketStep;
	p.z = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(0.0f, 0.0f) : 0.0f;		// (off the map: the edge's)
	return p;
}

void GXWorldStream::pocketObject(Object *obj)
{
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	PocketEntry e;
	e.id = obj->getID();
	e.ax = (double)m_winCx * chunkUnits + obj->getPosition()->x;
	e.ay = (double)m_winCy * chunkUnits + obj->getPosition()->y;
	e.angle = obj->getOrientation();
	// the first free slot
	e.slot = 0;
	for (Bool taken = TRUE; taken; ) {
		taken = FALSE;
		for (size_t k = 0; k < m_pocket.size(); ++k) if (m_pocket[k].slot == e.slot) { taken = TRUE; ++e.slot; break; }
	}
	if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->removeObjectFromPathfindMap(obj);
	const Coord3D p = pocketSpot(e.slot);
	obj->setPosition(&p);		// (OFF_MAP now: Object::setPosition)
	m_pocket.push_back(e);
	wsLog("pocket: %s kept off the map (its place %.0f,%.0f, slot %d)", obj->getTemplate()->getName().str(), e.ax, e.ay, e.slot);
}

void GXWorldStream::pocketRestore()
{
	if (m_pocket.empty() || TheGameLogic == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR, extent = m_window * chunkUnits, inset = 0.5f * chunkUnits;
	for (size_t k = 0; k < m_pocket.size();) {
		const PocketEntry &e = m_pocket[k];
		Object *obj = TheGameLogic->findObjectByID(e.id);
		if (obj == nullptr || obj->isEffectivelyDead() || obj->isDestroyed()) {
			wsLog("pocket: a building gone from the pocket (id %u)", (UnsignedInt)e.id);
			m_pocket[k] = m_pocket.back(); m_pocket.pop_back();
			continue;
		}
		Coord3D pos;
		pos.x = (Real)(e.ax - (double)m_winCx * chunkUnits);
		pos.y = (Real)(e.ay - (double)m_winCy * chunkUnits);
		if (pos.x < inset || pos.y < inset || pos.x > extent - inset || pos.y > extent - inset) { ++k; continue; }
		pos.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
		obj->setOrientation(e.angle);
		obj->setPosition(&pos);
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->addObjectToPathfindMap(obj);
		wsLog("pocket: %s back at its place %.0f,%.0f", obj->getTemplate()->getName().str(), e.ax, e.ay);
		m_pocket[k] = m_pocket.back(); m_pocket.pop_back();
	}
}

void GXWorldStream::pocketUpdate()
{
	if (m_pocket.empty() || TheGameLogic == nullptr || ThePlayerList == nullptr) return;
	Player *me = ThePlayerList->getLocalPlayer();
	if (me == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR, extent = m_window * chunkUnits;
	// THE UNITS IT MADE: out of the pocket, to their building's place - parked there (the district map shows them)
	std::vector<Object *> made;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
				o->isContained() || o->isEffectivelyDead() || o->isDestroyed() || !inPocket(o->getPosition())) continue;
		made.push_back(o);
	}
	for (size_t m = 0; m < made.size(); ++m) {
		Object *o = made[m];
		// its building: the pocketed one nearest it
		const PocketEntry *home = nullptr;
		Real best = 1.0e30f;
		for (size_t k = 0; k < m_pocket.size(); ++k) {
			const Coord3D s = pocketSpot(m_pocket[k].slot);
			const Real dx = s.x - o->getPosition()->x, dy = s.y - o->getPosition()->y;
			if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; home = &m_pocket[k]; }
		}
		if (home == nullptr) continue;
		if (o->getAIUpdateInterface() != nullptr) o->getAIUpdateInterface()->aiIdle(CMD_FROM_AI);
		// a step out of its door, a little to the side (not all on one spot)
		const Real ang = (Real)((o->getID() * 2654435761u) % 628u) / 100.0f;
		Coord3D pos;
		pos.x = (Real)(home->ax - (double)m_winCx * chunkUnits) + cosf(ang) * 140.0f;
		pos.y = (Real)(home->ay - (double)m_winCy * chunkUnits) + sinf(ang) * 140.0f;
		pos.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
		o->setPosition(&pos);
		const Bool outside = pos.x < 0.0f || pos.y < 0.0f || pos.x >= extent || pos.y >= extent;
		wsLog("pocket: %s made, out at its building's place %.0f,%.0f%s", o->getTemplate()->getName().str(),
			(double)m_winCx * chunkUnits + pos.x, (double)m_winCy * chunkUnits + pos.y, outside ? " (parked there)" : "");
		if (outside) {
			const size_t before = m_parkedUnits.size();
			std::vector<Object *> one(1, o);
			parkObjects(one);
			for (size_t k = before; k < m_parkedUnits.size(); ++k) { m_parkedUnits[k].hasGoal = FALSE; m_parkedUnits[k].selected = FALSE; }
		}
		UnicodeString text;
		text.format(L"%ls ready at your base - pick it on the map (M) and send it.",
			o->getTemplate()->getDisplayName().isEmpty() ? L"A unit" : o->getTemplate()->getDisplayName().str());
		m_conquest.hostNotice(text, 5);
	}
	// THE HAULING, reckoned: a pocketed supply centre pays for the gatherers parked within 3 km of it, $100 a minute
	// each (about a supply truck's trips), at most 8 - the supply lines run on while the camera is at the front
	const UnsignedInt now = TheGameLogic->getFrame();
	if (m_pocketMined == 0) m_pocketMined = now;
	if (now - m_pocketMined < 60 * (UnsignedInt)LOGICFRAMES_PER_SECOND) return;
	m_pocketMined = now;
	Int gatherers = 0;
	for (size_t k = 0; k < m_pocket.size(); ++k) {
		Object *c = TheGameLogic->findObjectByID(m_pocket[k].id);
		if (c == nullptr || !c->isKindOf(KINDOF_FS_SUPPLY_CENTER)) continue;
		for (size_t i = 0; i < m_parkedUnits.size(); ++i) {
			const ParkedUnit &u = m_parkedUnits[i];
			if (u.player != me->getPlayerIndex()) continue;
			const double dx = u.ax - m_pocket[k].ax, dy = u.ay - m_pocket[k].ay;
			if (dx * dx + dy * dy > 12000.0 * 12000.0) continue;
			const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(u.tmpl.c_str()), FALSE);
			if (t != nullptr && t->isKindOf(KINDOF_HARVESTER)) ++gatherers;
		}
	}
	gatherers = gatherers > 8 ? 8 : gatherers;
	if (gatherers > 0 && me->getMoney() != nullptr) {
		me->getMoney()->deposit((UnsignedInt)(100 * gatherers), FALSE);
		wsLog("pocket: %d gatherers hauled $%d (reckoned)", gatherers, 100 * gatherers);
		if (!m_pocketToldMining) {
			m_pocketToldMining = TRUE;
			UnicodeString text;
			text.format(L"Your supply lines run on while you are away: +$%d a minute.", 100 * gatherers);
			m_conquest.hostNotice(text, 6);
		}
	}
}

void GXWorldStream::conquestPocket(Int playerIndex, std::vector<GXPocketView> &out) const
{
	out.clear();
	for (size_t k = 0; k < m_pocket.size(); ++k) {
		Object *o = TheGameLogic != nullptr ? TheGameLogic->findObjectByID(m_pocket[k].id) : nullptr;
		if (o == nullptr || o->getControllingPlayer() == nullptr || o->getControllingPlayer()->getPlayerIndex() != playerIndex) continue;
		GXPocketView v;
		v.id = o->getID();
		v.ax = m_pocket[k].ax; v.ay = m_pocket[k].ay;
		v.producer = o->isKindOf(KINDOF_FS_BARRACKS) || o->isKindOf(KINDOF_FS_FACTORY) || o->isKindOf(KINDOF_FS_AIRFIELD) ||
			o->isKindOf(KINDOF_COMMANDCENTER) || o->isKindOf(KINDOF_FS_SUPPLY_CENTER);
		v.defence = o->isKindOf(KINDOF_FS_BASE_DEFENSE);
		out.push_back(v);
	}
}

void GXWorldStream::restoreParkedUnits()
{
	// the units on their way past the window: on towards it after a shift (a unit that was ordered elsewhere, or
	// fights, or has arrived drops out)
	if (!m_farGoals.empty() && TheGameLogic != nullptr) {
		const Real chunkUnits = m_n * MAP_XY_FACTOR, extent = m_window * chunkUnits;
		for (size_t f = 0; f < m_farGoals.size();) {
			Object *o = TheGameLogic->findObjectByID(m_farGoals[f].obj);
			AIUpdateInterface *ai = o != nullptr && !o->isEffectivelyDead() ? o->getAIUpdateInterface() : nullptr;
			// ZeroHourEarth 24/11/2026: one fighting on its way keeps its goal (it went on after the fight no more: an
			// army marching across the district map was left behind a unit at a time); it is sent on once it is done
			if (ai != nullptr && ai->isAttacking()) { ++f; continue; }
			// (one that stopped - arrived at the edge in a state neither moving nor idle - keeps it too: edgePark parks it)
			Bool drop = ai == nullptr;
			if (!drop && ai->isMoving() && ai->getGoalPosition() != nullptr) {
				// the player sent it elsewhere meanwhile: his order stands
				const double cx = (double)m_winCx * chunkUnits + ai->getGoalPosition()->x, cy = (double)m_winCy * chunkUnits + ai->getGoalPosition()->y;
				// (the pathfinder moves a goal at the window's edge or corner to the nearest cell it can reach - up to
				// a few hundred units: not the player's new order)
				drop = fabs(cx - m_farGoals[f].ix) + fabs(cy - m_farGoals[f].iy) > 400.0;
			}
			if (drop) { m_farGoals[f] = m_farGoals.back(); m_farGoals.pop_back(); continue; }
			Coord3D goal;
			goal.x = (Real)(m_farGoals[f].gx - (double)m_winCx * chunkUnits);
			goal.y = (Real)(m_farGoals[f].gy - (double)m_winCy * chunkUnits);
			const Bool past = goal.x < 0.0f || goal.y < 0.0f || goal.x > extent || goal.y > extent;
			goal.x = goal.x < 0.0f ? 0.0f : goal.x > extent ? extent : goal.x;
			goal.y = goal.y < 0.0f ? 0.0f : goal.y > extent ? extent : goal.y;
			goal.z = TheTerrainLogic->getGroundHeight(goal.x, goal.y);
			ai->aiAttackMoveToPosition(&goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
			m_farGoals[f].ix = (double)m_winCx * chunkUnits + goal.x;
			m_farGoals[f].iy = (double)m_winCy * chunkUnits + goal.y;
			if (!past) { m_farGoals[f] = m_farGoals.back(); m_farGoals.pop_back(); continue; }
			++f;
		}
	}
	if (m_parkedUnits.empty() || TheGameLogic == nullptr || ThePlayerList == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real extent = m_window * chunkUnits;
	const Real inset = 0.5f * chunkUnits;		// well inside, so it is not parked again at once
	std::vector<Object *> reselect;
	for (size_t i = 0; i < m_parkedUnits.size();) {
		const ParkedUnit &u = m_parkedUnits[i];
		Coord3D pos;
		pos.x = (Real)(u.ax - (double)m_winCx * chunkUnits);
		pos.y = (Real)(u.ay - (double)m_winCy * chunkUnits);
		if (pos.x < inset || pos.y < inset || pos.x > extent - inset || pos.y > extent - inset) { ++i; continue; }
		const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(u.tmpl.c_str()), FALSE);
		Player *player = u.player >= 0 ? ThePlayerList->getNthPlayer(u.player) : nullptr;
		Object *obj = tmpl != nullptr && player != nullptr ? TheThingFactory->newObject(tmpl, player->getDefaultTeam()) : nullptr;
		if (obj != nullptr) {
			pos.z = TheTerrainLogic->getGroundHeight(pos.x, pos.y);
			obj->setOrientation(u.angle);
			obj->setPosition(&pos);
			if (obj->isKindOf(KINDOF_STRUCTURE) && TheAI != nullptr && TheAI->pathfinder() != nullptr)
				TheAI->pathfinder()->addObjectToPathfindMap(obj);		// a building of the player's blocks the way again
			BodyModuleInterface *body = obj->getBodyModule();
			if (body != nullptr && u.health > 0.0f && u.health < body->getHealth()) body->internalChangeHealth(u.health - body->getHealth());
			if (obj->getExperienceTracker() != nullptr && u.veterancy > 0) {
				obj->getExperienceTracker()->setVeterancyLevel((VeterancyLevel)u.veterancy, FALSE);
			}
			++m_unitsRestored;
			if (u.vehicle) m_vehicleID = obj->getID();
			if (u.zombie >= 0 && u.zombie < (Int)m_zombies.size()) {		// the same zombie again, from its record
				m_zombies[(size_t)u.zombie].state = Z_ALIVE;
				m_zombies[(size_t)u.zombie].obj = obj->getID();
				m_zByObject[obj->getID()] = u.zombie;
			}
			if (u.selected && player == ThePlayerList->getLocalPlayer()) reselect.push_back(obj);
			// on its way again (an attack-move: what it meets on the way it fights)
			if (u.hasGoal && u.zombie < 0 && obj->getAIUpdateInterface() != nullptr) {
				Coord3D goal;
				goal.x = (Real)(u.gx - (double)m_winCx * chunkUnits);
				goal.y = (Real)(u.gy - (double)m_winCy * chunkUnits);
				goal.z = 0.0f;
				const Real extent = m_window * chunkUnits;
				const Bool past = goal.x < 0.0f || goal.y < 0.0f || goal.x > extent || goal.y > extent;
				goal.x = goal.x < 0.0f ? 0.0f : goal.x > extent ? extent : goal.x;
				goal.y = goal.y < 0.0f ? 0.0f : goal.y > extent ? extent : goal.y;
				goal.z = TheTerrainLogic->getGroundHeight(goal.x, goal.y);
				obj->getAIUpdateInterface()->aiAttackMoveToPosition(&goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
				if (past) {
					FarGoal fg;
					fg.obj = obj->getID();
					fg.gx = u.gx;
					fg.gy = u.gy;
					fg.ix = (double)m_winCx * chunkUnits + goal.x;
					fg.iy = (double)m_winCy * chunkUnits + goal.y;
					m_farGoals.push_back(fg);
				}
			}
			wsLog("unit restored: %s of player %d at %.0f,%.0f, health %.0f%s", u.tmpl.c_str(), u.player, u.ax, u.ay, u.health,
				u.vehicle ? " (the test vehicle)" : "");
		}
		m_parkedUnits[i] = m_parkedUnits.back();
		m_parkedUnits.pop_back();
	}
	// selected again - added to what is selected now - and through the message stream, as spawnUnit does (a move order
	// goes only to a group the command translator has seen made)
	if (!reselect.empty()) {
		Player *local = ThePlayerList->getLocalPlayer();
		GameMessage *sel = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP);
		sel->appendBooleanArgument(FALSE);
		for (size_t k = 0; k < reselect.size(); ++k) {
			TheGameLogic->selectObject(reselect[k], FALSE, local->getPlayerMask(), TRUE);
			sel->appendObjectIDArgument(reselect[k]->getID());
		}
	}
}

/** The centre of attention: the followed vehicle, else the point the camera looks at. */
Object *GXWorldStream::followedUnit()
{
	Object *played = m_unitView.viewed();
	if (played != nullptr && !played->isEffectivelyDead() && !inPocket(played->getPosition())) return played;
	Object *vehicle = findVehicle();
	return vehicle != nullptr && followingVehicle() ? vehicle : nullptr;
}

Bool GXWorldStream::focusPoint(Coord3D *pos, Real *heading)
{
	Object *unit = followedUnit();
	if (unit != nullptr) {
		*pos = *unit->getPosition();
		*heading = unit->getOrientation();
		return TRUE;
	}
	if (TheTacticalView == nullptr) return FALSE;
	*pos = TheTacticalView->getPosition();
	*heading = m_focusHeading;
	return TRUE;
}

void GXWorldStream::latLonAt(Real x, Real y, double *lat, double *lon) const
{
	// worldserver/worldgrid.py: metres per degree on the WGS84 ellipsoid at the anchor latitude
	const double phi = m_anchorLat * 3.14159265358979 / 180.0;
	const double ky = 111132.92 - 559.82 * cos(2 * phi) + 1.175 * cos(4 * phi);
	const double kx = 111412.84 * cos(phi) - 93.5 * cos(3 * phi) + 0.118 * cos(5 * phi);
	const double upm = MAP_XY_FACTOR / m_mpc;
	const double chunkUnits = m_n * MAP_XY_FACTOR;
	const double wx = m_winCx * chunkUnits + x, wy = m_winCy * chunkUnits + y;
	*lat = m_anchorLat + wy / (ky * upm);
	*lon = m_anchorLon + wx / (kx * upm);
}

/** Ctrl+F9: the free camera. No ceiling on the height, no settling towards the ground, Page Up / Down tilt it
anywhere from straight down to the horizon. Off: the game's own camera limits again. */
void GXWorldStream::setFreeCamera(Bool on)
{
	if (on == m_freeCamera || TheTacticalView == nullptr) return;
	m_freeCamera = on;
	if (on) {
		m_savedMaxCameraHeight = TheGlobalData->m_maxCameraHeight;
		m_savedEnforceMaxHeight = TheGlobalData->m_enforceMaxCameraHeight;
		m_savedZoomLimited = TheTacticalView->isZoomLimited();
		TheWritableGlobalData->m_maxCameraHeight = kFreeCameraMaxHeight > worldCeiling(m_settings) ? kFreeCameraMaxHeight : worldCeiling(m_settings);
		TheWritableGlobalData->m_enforceMaxCameraHeight = FALSE;
		TheTacticalView->setZoomLimited(FALSE);
	} else {
		TheWritableGlobalData->m_maxCameraHeight = m_savedMaxCameraHeight;
		TheWritableGlobalData->m_enforceMaxCameraHeight = m_savedEnforceMaxHeight;
		TheTacticalView->setZoomLimited(m_savedZoomLimited);
		TheTacticalView->setPitchToDefault();
	}
	TheTacticalView->setCameraHeightAboveGroundLimitsToDefault();
	TheTacticalView->setFreeCamera(on);
	// the test vehicle: the free camera stays locked on it (free height and tilt around the car); turned off, the camera
	// is put back on the car too. (Scrolling away still lets it go: the window then follows the camera.)
	Object *vehicle = findVehicle();
	if (vehicle != nullptr && m_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE && m_settings.followCamera) {
		TheTacticalView->lookAt(vehicle->getPosition());
		TheTacticalView->setCameraLock(vehicle->getID());
	}
	wsLog("free camera %s", on ? "ON" : "off");
}

/** DRIVING WITH THE ARROWS (GXWorldSettings::keyDriving, the camera locked on the Humvee), relative to the car as in a
racing game, not to the screen. The car is driven directly, frame by frame - speed along its heading, gas, brake,
reverse, coasting to a stop, steering that bites with speed (mirrored in reverse) - and stopped by anything solid a
bumper's length ahead. No AI orders while driving: move orders made the steering late and kept resetting the turret
(and the command bar); this way the AI stays idle, the turret takes its own targets and fires, the shop stays. Once
the car stands and no arrow is held, the mouse orders it again. */
void GXWorldStream::driveWithKeys()
{
	Object *vehicle = findVehicle();
	if (vehicle == nullptr || !m_settings.keyDriving || !followingVehicle() || vehicle->getAIUpdateInterface() == nullptr) {
		m_keyDriving = m_reversing = FALSE;
		m_driveSpeed = 0.0f;
		return;
	}
	Bool up = GXWorldKeyDown(GXKEY_UP), down = GXWorldKeyDown(GXKEY_DOWN);
	Bool left = GXWorldKeyDown(GXKEY_LEFT), right = GXWorldKeyDown(GXKEY_RIGHT);
	// ZHE_TESTARROWS=1: a test aid - Up held from 22 s to 34 s of the game, Left too from 27 s to 29 s (nobody at the keys)
	static const Bool s_testArrows = getenv("ZHE_TESTARROWS") != nullptr && getenv("ZHE_TESTARROWS")[0] == '1';
	// ZHE_TESTARROWS=2: the same as raw key messages (Up down at 22 s, up at 34 s): the way a real key takes on every
	// system - the message stream, GameClient's held keys, GXWorldKeyDown
	static const Bool s_testKeys = getenv("ZHE_TESTARROWS") != nullptr && getenv("ZHE_TESTARROWS")[0] == '2';
	if (s_testKeys && TheMessageStream != nullptr && TheGameLogic->getFrame() % LOGICFRAMES_PER_SECOND == 0) {
		const UnsignedInt s = TheGameLogic->getFrame() / LOGICFRAMES_PER_SECOND;
		if (s == 22 || s == 34) {
			GameMessage *msg = TheMessageStream->appendMessage(s == 22 ? GameMessage::MSG_RAW_KEY_DOWN : GameMessage::MSG_RAW_KEY_UP);
			msg->appendIntegerArgument(KEY_UP);
			msg->appendIntegerArgument(s == 22 ? KEY_STATE_DOWN : KEY_STATE_UP);
			wsLog("test: the Up key %s (a raw key message), held now: %d", s == 22 ? "down" : "up", GXWorldKeyDown(GXKEY_UP) ? 1 : 0);
		}
	}
	if (s_testKeys && TheGameLogic->getFrame() % (2 * LOGICFRAMES_PER_SECOND) == 0)
		wsLog("test: Up held %d, focus %d", up ? 1 : 0, TheGameEngine != nullptr && TheGameEngine->isActive() ? 1 : 0);
	if (s_testArrows) {
		const UnsignedInt s = TheGameLogic->getFrame() / LOGICFRAMES_PER_SECOND;
		up = up || (s >= 22 && s < 34);
		left = left || (s >= 27 && s < 29);
	}
	const Int keys = (up ? 1 : 0) | (down ? 2 : 0) | (left ? 4 : 0) | (right ? 8 : 0);
	AIUpdateInterface *ai = vehicle->getAIUpdateInterface();
	const UnsignedInt frame = TheGameLogic->getFrame();
	// the car keeps the Humvee's own top speed (its locomotor's)
	Real ownTop = 1.6f;
	if (ai->getCurLocomotor() != nullptr) {
		const Real s = ai->getCurLocomotor()->getMaxSpeedForCondition(BODY_PRISTINE);
		if (s > 0.1f) ownTop = s > 10.0f ? s / LOGICFRAMES_PER_SECOND : s;		// per frame (the INI's per second, read)
	}
	// a car of its own: speed along the heading, gas / brake / reverse, coasting, steering that bites with speed
	const Real kTop = ownTop;																// units per logic frame
	const Real kReverseTop = ownTop * 0.5f;
	const Real kGas = 0.07f, kBrake = 0.16f, kDrag = 0.035f;			// per frame
	const Real kTurn = 0.055f;															// rad per frame at full speed
	const Real steer = (left ? 1.0f : 0.0f) - (right ? 1.0f : 0.0f);
	Real v = m_driveSpeed;
	if (keys == 0 && !m_keyDriving) return;				// the mouse drives
	if (!m_keyDriving) {
		// the arrows take over: what the AI was doing with it stops (once - no orders while driving, so the turret
		// keeps its own targets and the command bar stays)
		ai->aiIdle(CMD_FROM_AI);
		v = 0.0f;
		m_keyDriving = TRUE;
	}
	if (up && !down) v = v < 0.0f ? v + kBrake : v + kGas;
	else if (down && !up) v = v > 0.0f ? v - kBrake : v - kGas * 0.7f;
	else v = v > 0.0f ? (v - kDrag > 0.0f ? v - kDrag : 0.0f) : (v + kDrag < 0.0f ? v + kDrag : 0.0f);
	if (v > kTop) v = kTop;
	if (v < -kReverseTop) v = -kReverseTop;
	// a deselection while driving is logged (to find what does it), the selection is left alone
	{
		const Bool selected = vehicle->getDrawable() != nullptr && vehicle->getDrawable()->isSelected();
		if (m_driveWasSelected && !selected) {
			wsLog("the Humvee was deselected while driving (keys %d, speed %.2f, %d selected)", keys, v,
				TheInGameUI != nullptr ? TheInGameUI->getSelectCount() : -1);
		}
		m_driveWasSelected = selected;
	}
	// THE TURRET: no AI order moves the car, so the Humvee is given the game's own attack order on the nearest living
	// enemy in its weapon's reach - the order a click gives, which turns the turret and fires (a target set on the
	// turret alone fired, but the turret was never drawn turned). The order stands while the target lives and is in
	// reach (a new order every time would restart the aiming); out of reach or dead, the next one, or none.
	if (frame - m_turretAimFrame >= 10 && ThePartitionManager != nullptr) {
		m_turretAimFrame = frame;
		const Weapon *weapon = vehicle->getCurrentWeapon();
		if (weapon != nullptr) {
			const Real range = weapon->getAttackRange(vehicle);
			Object *current = TheGameLogic->findObjectByID(m_turretTarget);
			Bool keep = FALSE;
			if (current != nullptr && !current->isEffectivelyDead()) {
				const Real dx = current->getPosition()->x - vehicle->getPosition()->x, dy = current->getPosition()->y - vehicle->getPosition()->y;
				keep = dx * dx + dy * dy <= range * range;
			}
			if (!keep) {
				PartitionFilterRelationship enemies(vehicle, PartitionFilterRelationship::ALLOW_ENEMIES);
				PartitionFilterAlive living;
				PartitionFilter *filters[] = { &enemies, &living, nullptr };
				Object *target = ThePartitionManager->getClosestObject(vehicle, range, FROM_CENTER_2D, filters);
				if (target != nullptr) {
					ai->aiAttackObject(target, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
				} else if (m_turretTarget != INVALID_ID) {
					ai->aiIdle(CMD_FROM_AI);		// nothing in reach: the attack is called off
				}
				m_turretTarget = target != nullptr ? target->getID() : INVALID_ID;
			}
		}
	}
	// [TURRET] once a second while arrow-driving: the turret in logic (W3DModelDraw's [TURRETDRAW] has it as drawn).
	// Its own test of the frame (inside the every-10-frames aiming above, frame % 30 rarely held).
	if (frame % 30 == 0) {
		const WhichTurretType tur = ai->getWhichTurretForCurWeapon();
		Real ta = 0.0f, tp = 0.0f;
		Object *now = nullptr;
		if (tur != TURRET_INVALID) {
			ai->getTurretRotAndPitch(tur, &ta, &tp);
			now = ai->getTurretTargetObject(tur, FALSE);
		}
		wsLog("[TURRET] frame %u: slot %d, ours %u, turret's %u, logic angle %.2f, hull %.2f, speed %.2f, ai state %d",
			frame, (Int)tur, (UnsignedInt)m_turretTarget, now != nullptr ? (UnsignedInt)now->getID() : 0u, ta,
			vehicle->getOrientation(), v, (Int)ai->getAIStateType());
	}
	// steering: a car turns as it rolls (reversing, the other way round); standing, a slow turn on the spot
	const Real roll = fabsf(v) / kTop;
	const Real bite = roll > 0.05f ? (roll < 0.35f ? roll / 0.35f : 1.0f) : 0.25f;
	Real angle = vehicle->getOrientation() + steer * kTurn * bite * (v < -0.01f ? -1.0f : 1.0f);
	Coord3D pos = *vehicle->getPosition();
	Coord3D next = pos;
	next.x += cosf(angle) * v;
	next.y += sinf(angle) * v;
	// whatever is a bumper's length ahead (or behind) must be passable: a wall, a house, deep water stops the car -
	// a slope does not, however steep (the pathfinder's cliffs are hills the Humvee climbs)
	if (fabsf(v) > 0.001f) {
		const Real dir = v > 0.0f ? 1.0f : -1.0f;
		Coord3D probe = next;
		probe.x += cosf(angle) * 22.0f * dir;
		probe.y += sinf(angle) * 22.0f * dir;
		PathfindCell *cell = TheAI != nullptr && TheAI->pathfinder() != nullptr ? TheAI->pathfinder()->getClippedCell(LAYER_GROUND, &probe) : nullptr;
		const Int type = cell != nullptr ? (Int)cell->getType() : -1;
		Bool blocked = type != PathfindCell::CELL_CLEAR && type != PathfindCell::CELL_RUBBLE && type != PathfindCell::CELL_CLIFF;
		// ZeroHourEarth 22/11/2026: what the Humvee may crush (a civilian car: CrushableLevel 1 < its CrusherLevel 2) is no
		// wall - it is crushed as a tank crushes it, and the Humvee drives over; a building or a wreck it may not crush
		// still stops it.
		// ZeroHourEarth 23/11/2026: so is a fence, a hedge, a garden wall (IMMOBILE, with a ToppleUpdate, not a structure):
		// it falls over as a tank knocks it down, and the Humvee drives through. (A tree is no wall: the trees of the world
		// are drawn only, and topple by themselves under a vehicle - W3DTreeBuffer::unitMoved.)
		if (blocked && ThePartitionManager != nullptr) {
			static const NameKeyType key_ToppleUpdate = NAMEKEY("ToppleUpdate");
			std::vector<Object *> crush, topple;
			Bool solid = FALSE;
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(&probe, 30.0f, FROM_BOUNDINGSPHERE_2D, nullptr);
			MemoryPoolObjectHolder hold(iter);
			for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
				if (o == vehicle || o->isKindOf(KINDOF_PROJECTILE) || o->isKindOf(KINDOF_INFANTRY)) continue;
				if (o->isKindOf(KINDOF_STRUCTURE)) { solid = TRUE; break; }
				if (o->getCrushableLevel() < vehicle->getCrusherLevel()) { crush.push_back(o); continue; }
				if (o->findUpdateModule(key_ToppleUpdate) != nullptr) { topple.push_back(o); continue; }
				solid = TRUE;
				break;
			}
			if (!solid && (!crush.empty() || !topple.empty())) {
				blocked = FALSE;
				for (size_t i = 0; i < crush.size(); ++i) {
					Object *o = crush[i];
					if (o->isEffectivelyDead()) continue;
					DamageInfo hit;
					hit.in.m_damageType = DAMAGE_CRUSH;
					hit.in.m_deathType = DEATH_CRUSHED;
					hit.in.m_sourceID = vehicle->getID();
					hit.in.m_amount = HUGE_DAMAGE_AMOUNT;
					o->attemptDamage(&hit);
					wsLog("the Humvee crushed %s", o->getTemplate()->getName().str());
				}
				for (size_t i = 0; i < topple.size(); ++i) {
					Object *o = topple[i];
					if (o->isEffectivelyDead()) continue;
					Coord3D away;
					away.x = cosf(angle) * dir;
					away.y = sinf(angle) * dir;
					away.z = 0.0f;
					const Bool was = o->getDrawable() != nullptr && o->getDrawable()->getModelConditionFlags().test(MODELCONDITION_TOPPLED);
					o->topple(&away, 0.5f, 0);
					if (!was) wsLog("the Humvee knocked down %s", o->getTemplate()->getName().str());
				}
			}
		}
		if (blocked) {
			v = 0.0f;
			next = pos;
		}
	}
	m_driveSpeed = v;
	if (keys == 0 && v == 0.0f) {						// stopped and let go: the mouse may order it again
		m_keyDriving = FALSE;
		return;
	}
	vehicle->setOrientation(angle);
	if (next.x != pos.x || next.y != pos.y) {
		next.z = TheTerrainLogic->getGroundHeight(next.x, next.y);
		vehicle->setPosition(&next);
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->updatePos(vehicle, &next);
	}
}

void GXWorldStream::handleKeys()
{
	const Bool ctrl = GXWorldKeyDown(GXKEY_CTRL);
	const Bool f9 = ctrl && GXWorldKeyDown(GXKEY_F9);
	const Bool f10 = ctrl && GXWorldKeyDown(GXKEY_F10);
	if (f9 && !m_keyFreeCam) setFreeCamera(!m_freeCamera);
	if (f10 && !m_keyOverlay) {
		m_settings.debugOverlay = !m_settings.debugOverlay;
		wsLog("debug overlay %s", m_settings.debugOverlay ? "ON" : "off");
	}
	m_keyFreeCam = f9;
	m_keyOverlay = f10;
	if (m_freeCamera && TheTacticalView != nullptr && !ctrl) {
		const Real step = 1.5f * 3.14159265f / 180.0f;
		if (GXWorldKeyDown(GXKEY_PAGE_UP)) TheTacticalView->setPitch(TheTacticalView->getPitch() + step);
		if (GXWorldKeyDown(GXKEY_PAGE_DOWN)) TheTacticalView->setPitch(TheTacticalView->getPitch() - step);
	}
}

void GXWorldStream::onMapLoaded()
{
	pump();
	m_active = FALSE;
	if (m_state != STATE_SESSION_READY || !m_hasSession) return;
	if (strstr(TheGlobalData->m_mapName.str(), "WorldExploration") == nullptr &&
			strstr(TheGlobalData->m_mapName.str(), "worldexploration") == nullptr) return;
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr || map->getXExtent() != m_window * m_n || map->getYExtent() != m_window * m_n) {
		wsLog("the base map is %dx%d, the session needs %dx%d (run worldserver/worldmap.py --window %d)",
			map != nullptr ? map->getXExtent() : 0, map != nullptr ? map->getYExtent() : 0, m_window * m_n, m_window * m_n, m_window);
		return;
	}
	const double t0 = wsNow();
	// the time of day the player chose (the menu): the map's lights, sky, water and shadows of that time, set before the
	// ground is lit below (the first terrainChanged rebuilds the drawn terrain whole anyway)
	if (m_settings.timeOfDay >= TIME_OF_DAY_FIRST && m_settings.timeOfDay < TIME_OF_DAY_COUNT && TheWritableGlobalData != nullptr &&
			TheGameClient != nullptr) {
		const TimeOfDay tod = (TimeOfDay)m_settings.timeOfDay;
		if (TheWritableGlobalData->setTimeOfDay(tod)) TheGameClient->setTimeOfDay(tod);
		wsLog("time of day %d (the menu's choice)", (Int)tod);
	}
	m_classToTexture.clear();
	m_texturePriority.clear();
	for (size_t i = 0; i < m_groundClasses.size(); ++i) {
		const Int tex = map->streamFindTextureClass(m_groundClasses[i].c_str());
		if (tex < 0) wsLog("ground texture %s is not in the base map", m_groundClasses[i].c_str());
		m_classToTexture.push_back(tex);
		if (tex < 0) continue;
		// which texture softens its edge over which: living cover over bare ground over paving (each one distinct)
		static const struct { const char *name; Int priority; } kOrder[] = {
			{ "CliffMediumType1", 10 }, { "RocksMediumType1", 20 }, { "AsphaltType1", 30 }, { "ConcreteType1", 32 },
			{ "CobblestoneType1", 34 }, { "Cobble01", 36 }, { "WoodType1", 38 }, { "SandMediumType1", 40 },
			{ "DirtMediumType1", 50 }, { "GrassMediumType38a", 60 }, { "GrassMediumType1", 70 }, { "GrassMediumType11", 80 },
		};
		Int priority = 100 + (Int)i;
		for (size_t k = 0; k < sizeof(kOrder) / sizeof(kOrder[0]); ++k) {
			if (m_groundClasses[i] == kOrder[k].name) priority = kOrder[k].priority;
		}
		if ((Int)m_texturePriority.size() <= tex) m_texturePriority.resize((size_t)tex + 1, -1);
		m_texturePriority[(size_t)tex] = priority;
	}
	m_createQueue.clear();
	m_farQueue.clear();
	m_farDoomed.clear();		// (a new game: its drawables went with the old one, and their ids may be used again)
	m_farModels = 0;
	Int applied = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		c->applied = FALSE;
		c->populated = FALSE;
		for (size_t i = 0; i < c->objects.size(); ++i) { c->objects[i].created = INVALID_ID; c->objects[i].model = INVALID_DRAWABLE_ID; }
		c->farModels = FALSE;
		if (inWindow(c->cx, c->cy)) {
			applyTerrain(c, map);
			++applied;
		}
	}
	map->recomputeSampleRange();
	if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->invalidateTerrainCache(nullptr);
	m_bridgeSignature.clear();
	m_bridgeKeys.clear();
	rebuildBridges(TRUE);		// before the pathfinder: each bridge is a layer of it
	m_terrainAll = TRUE;
	terrainChanged(TRUE);
	applyWorldLook();
	// a sandbox has no radar building: the minimap is on regardless
	if (TheRadar != nullptr && ThePlayerList->getLocalPlayer() != nullptr) {
		TheRadar->forceOn(ThePlayerList->getLocalPlayer()->getPlayerIndex(), TRUE);
		// the minimap follows the camera (a window a chunk and a half smaller than the streamed one: always inside it)
		// (the big window: about 12 chunks, ~2 km, around the camera - the whole of it would be too small to read)
		m_radarShown = bigWindow() ? 12.0f : (Real)m_window - 1.4f;
		TheRadar->setStreamView((Real)m_window / m_radarShown);
	}
	gxRadarWheel = &GXWorldStream::radarWheel;		// the wheel over the minimap zooms it
	m_active = TRUE;
	g_gxNukeDetonated = &GXWorldStream::nukeDetonated;		// a nuke leaves a crater (addCrater)
	gxAudioAltitude = &GXHorizon::audioAltitude;				// the sound of height (03/12/2026, GameAudio.h)
	m_state = STATE_RUNNING;
	m_shifts = 0;
	m_lastPositionFrame = 0;
	m_haveLastFocus = FALSE;
	m_focusHeading = m_spawnHeading;
	const double tTerrain = wsNow();
	rebuildRoads(TRUE);		// the load screen is still up: here, at once
	const double tRoads = wsNow();
	refreshRadar();
	const double tRadar = wsNow();
	// the horizon: its colours from this map (after the radar: the haze is the sky's at the horizon), then its grids
	GXHorizon::reset();
	GXHorizon::setWindow(m_n * MAP_XY_FACTOR, m_n, m_winCx, m_winCy);
	makeHorizonLook(map);
	for (Int l = 0; l < GXHorizon::LEVELS; ++l) { m_farAsked[l] = FALSE; m_farRid[l] = 0; m_satRid[l] = 0; m_satHave[l] = FALSE; m_satAskedAt[l] = 0.0; }
	updateHorizon();
	applyHaze();

	// the camera: the window moves under it, so it may go anywhere
	if (TheTacticalView != nullptr) {
		TheTacticalView->setCameraAreaConstraintsEnabled(FALSE);
		if (m_settings.wireframe) TheTacticalView->set3DWireFrameMode(TRUE);
		// ZeroHourEarth 27/11/2026: the camera rises as high as the district map needs (GXConquestMap: it turns down from
		// 2400 and the map is up at 3600), whatever the player's own ceiling is (Options.ini: 1000 without the Debug menu's
		// heights) - a higher one of his own is kept. Given back when the world closes.
		View::setWorldPitchOpen(TRUE);		// the tilt down to 5 degrees: out over the horizon (off when the world ends)
		m_worldSavedMaxCamera = TheGlobalData->m_maxCameraHeight;
		const Real ceiling = worldCeiling(m_settings);
		m_worldCameraRaised = TheGlobalData->m_maxCameraHeight < ceiling;
		if (m_worldCameraRaised) {
			TheWritableGlobalData->m_maxCameraHeight = ceiling;
			TheTacticalView->setCameraHeightAboveGroundLimitsToDefault();
			wsLog("the camera's ceiling %.0f for the world (the player's %.0f)", ceiling, m_worldSavedMaxCamera);
		}
	}
	m_vehicleID = INVALID_ID;
	Object *unit = nullptr;
	if (m_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE) {
		unit = spawnUnit(kVehicle, m_spawnHeading);
		if (unit != nullptr) m_vehicleID = unit->getID();
	} else {
		// the conquest: the scout is the player's army's own builder (an American dozer let a Chinese or GLA player build
		// American; with the squad start it is the only builder)
		const char *scout = kScout;
		if (m_settings.conquest())
			scout = m_settings.conquestArmy == GXWorldSettings::ARMY_CHINA ? "ChinaVehicleDozer" :
				m_settings.conquestArmy == GXWorldSettings::ARMY_GLA ? "GLAInfantryWorker" : kScout;
		// (the FrontLine: none here - the objective is between the lines; its dozer is made at the player's HQ)
		if (!m_settings.frontLine()) unit = spawnUnit(scout, m_spawnHeading);
	}
	if (TheTacticalView != nullptr && unit != nullptr) {
		TheTacticalView->lookAt(unit->getPosition());
		if (m_vehicleID != INVALID_ID && m_settings.followCamera) TheTacticalView->setCameraLock(m_vehicleID);
	}
	zombieStart();
	trafficClear(FALSE);		// a new world: no cars of the last one on the books
	forgetWaterShift();		// and its whole shore scanned
	trainClear(FALSE);
	ambienceClear(FALSE);
	gxRadarStreamDots = &GXWorldStream::radarDots;
	g_gxNoSquishBy = &GXWorldStream::noSquishBy;
	g_gxShellBlast = TRUE;		// a tank's shell kills the men it hits (Weapon.h)
	g_gxDirectFire = TRUE;		// a tank's shell flies straight and fast (Weapon.h)
	g_gxGroundDetonates = TRUE;	// a missile bursts where it meets the ground (Weapon.h)
	GXUnitLevels::start();		// the levels 1..10, the enemy's to 5 (GXUnitLevels.h)
	g_gxOnDamaged = &GXWorldStream::onDamaged;		// the FrontLine's answer to a hit from afar (Weapon.h)
	// the marks of the fighting (Weapon.h) and the FrontLine's wrecks (LifetimeUpdate.h); ZHE_MARKS=0: neither (a test aid)
	static const Bool s_marksOff = getenv("ZHE_MARKS") != nullptr && getenv("ZHE_MARKS")[0] == '0';
	g_gxImpact = s_marksOff ? nullptr : &GXWorldStream::impactHit;
	g_gxKeepHulk = s_marksOff ? nullptr : &GXWorldStream::keepHulk;
	m_keptHulks.clear();
	m_keptSet.clear();
	m_hulksLetGo.clear();
	gxRadarStreamAreas = nullptr;		// (the zombie run's areas are gone: its towns are not framed)
	m_conquest.start(this, m_settings);	// the conquest mode, if it is on (its towns framed on the radar)
	m_mapEvents.start(this, m_settings);	// the events on the map, if they are on
	{
		static const Bool s_earthOff = getenv("ZHE_EARTHWORKS") != nullptr && getenv("ZHE_EARTHWORKS")[0] == '0';
		m_terrainWork.start(this, !s_earthOff);	// the dozers' earthworks (ZHE_EARTHWORKS=0: off)
	}
	m_frontLine.start(this, this, m_settings);
	GXUnitLevels::setRangeScale(m_settings.frontLine() ? 1.5f : 1.0f);	// the FrontLine's longer reach (GXUnitLevels.h)	// the FrontLine, if it is on (laid out once the battlefield is in)
	if (m_settings.traffic && m_settings.roads && !m_settings.zombies()) wsLog("traffic: up to %d cars and %d walkers round the camera", kTrafficCars, kTrafficWalkers);
	// The game start puts the camera at the player's maximum height after this (thousands of units with a raised
	// limit): a few frames into the game it is brought down to the spawn, once.
	m_cameraFrames = 5;

	// the town: nearest chunks first, all of it (the big window: all of it near the camera) before the load screen lifts
	const Int mid = m_window / 2;
	const Int townRing = objectsNearOnly() ? kObjectRing : mid;
	for (Int ring = 0; ring <= townRing; ++ring) {
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			Chunk *c = it->second;
			const Int dx = c->cx - (m_winCx + mid), dy = c->cy - (m_winCy + mid);
			const Int d = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
			if (d == ring && c->applied) populate(c);
		}
	}
	m_focusCx = m_focusCy = mid;
	m_ringCx = m_ringCy = mid;
	m_focusSpeed = 0.0f;
	m_pathsDirty = FALSE;
	const Int queued = (Int)m_createQueue.size();
	createQueued(1 << 30);
	rebuildTrees();
	requestAround(kPrefetchRing);
	wsLog("world applied: %d chunks, %d objects, %d road pieces (%d in the buffer), %d/%d bridges, %d water areas (%.1f ms), "
		"%d of %d trees (%.1f ms), %s mode, %.0f ms (terrain %.0f, roads %.0f, radar %.0f)",
		applied, queued, m_roadPieces, m_roadSegments, m_bridges, m_bridgeCandidates, (Int)m_waterTriggers.size(), m_lastWaterMs,
		m_treesDrawn, m_treesInWindow, m_lastTreeMs,
		m_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE ? "vehicle" : "free camera",
		(wsNow() - t0) * 1000.0, (tTerrain - t0) * 1000.0, (tRoads - tTerrain) * 1000.0, (tRadar - tRoads) * 1000.0);
}

/** DARKNESS. The scene's lights (terrain and objects, the map's time of day) are scaled down, from as they are at 0
to a readable dusk at 100 - a quarter of the light, a little blue. The terrain is lit from these lights whenever it is
drawn again, so the chunks that come later are as dark; the HUD has its own light and keeps it.
THE FOG. Revealed: the whole map for good (the old way). Grey: every cell fogged once - the player sees units only near
his own, the ground everywhere. Black: the game's own shroud - never seen is black, seen before is fogged; a shift
slides what was explored with the ground (PartitionManager::gxShiftShroud). */
void GXWorldStream::applyWorldLook()
{
	Player *local = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
	if (ThePartitionManager != nullptr && local != nullptr) {
		const Int p = local->getPlayerIndex();
		if (m_settings.worldView == GXWorldSettings::VIEW_GREY) ThePartitionManager->revealMapForPlayer(p);
		else if (m_settings.worldView == GXWorldSettings::VIEW_BLACK) ThePartitionManager->shroudMapForPlayer(p);
		else ThePartitionManager->revealMapForPlayerPermanently(p);
	}
	m_lightSaved = FALSE;
	// ZeroHourEarth 25/11/2026: THE BLACK HOUSES. The base maps (worldserver/worldmap.py, from generator/template.map)
	// carry the shadow colour 0x80000000 - RGB black: the shadow pass darkened everything in a volume shadow to black,
	// the walls turned from the sun and the ground behind every building. The engine's own default (W3DShadowManager,
	// 0x7fa0a0a0: down to ~63 %) instead; ZHE_SHADOWCOLOR=<hex ARGB> sets another (a test aid).
	if (TheW3DShadowManager != nullptr) {
		const char *e = getenv("ZHE_SHADOWCOLOR");
		TheW3DShadowManager->setShadowColor(e != nullptr ? (UnsignedInt)strtoul(e, nullptr, 16) : 0x7fa0a0a0u);
		wsLog("the shadow colour %08x", TheW3DShadowManager->getShadowColor());
	}
	// ZHE_NOVOLSHADOW=1 (a test aid): no volume shadows
	if (getenv("ZHE_NOVOLSHADOW") != nullptr && getenv("ZHE_NOVOLSHADOW")[0] == '1' && TheWritableGlobalData != nullptr) {
		TheWritableGlobalData->m_useShadowVolumes = FALSE;
		wsLog("test: no volume shadows");
	}
	// the darkness is a veil over the drawn world (drawOverlay), not the scene's lights any more: dimmed lights left
	// the buildings black on a bright ground and went wrong when the world shifted
	if (TheWritableGlobalData == nullptr || TRUE) return;
	const TimeOfDay tod = TheGlobalData->m_timeOfDay;
	const Real d = (Real)(m_settings.darkness > 100 ? 100 : m_settings.darkness) / 100.0f;
	const Real k = 1.0f - 0.75f * d;					// 100 %: a quarter of the light
	const Real blue = 1.0f + 0.25f * d;				// ... a little bluer (moonlight)
	for (Int i = 0; i < MAX_GLOBAL_LIGHTS; ++i) {
		m_savedTerrainLight[i] = TheGlobalData->m_terrainLighting[tod][i];
		m_savedObjectLight[i] = TheGlobalData->m_terrainObjectsLighting[tod][i];
		GlobalData::TerrainLighting *ls[2] = { &TheWritableGlobalData->m_terrainLighting[tod][i], &TheWritableGlobalData->m_terrainObjectsLighting[tod][i] };
		for (Int j = 0; j < 2; ++j) {
			RGBColor *cs[2] = { &ls[j]->ambient, &ls[j]->diffuse };
			for (Int c = 0; c < 2; ++c) {
				cs[c]->red *= k;
				cs[c]->green *= k;
				cs[c]->blue = cs[c]->blue * k * blue > 1.0f ? 1.0f : cs[c]->blue * k * blue;
			}
		}
	}
	m_lightSaved = TRUE;
	if (TheDisplay != nullptr) TheDisplay->setTimeOfDay(tod);
	wsLog("darkness %d%%: the scene's light x%.2f", m_settings.darkness, k);
}

void GXWorldStream::restoreLighting()
{
	if (!m_lightSaved || TheWritableGlobalData == nullptr) return;
	m_lightSaved = FALSE;
	const TimeOfDay tod = TheGlobalData->m_timeOfDay;
	for (Int i = 0; i < MAX_GLOBAL_LIGHTS; ++i) {
		TheWritableGlobalData->m_terrainLighting[tod][i] = m_savedTerrainLight[i];
		TheWritableGlobalData->m_terrainObjectsLighting[tod][i] = m_savedObjectLight[i];
	}
	if (TheDisplay != nullptr) TheDisplay->setTimeOfDay(tod);
}

/* ZOMBIES. The zombie run (Zero Hour Earth's continuous zombie survival, continuous_rules.py, on the streamed world):
	- the horde's pace: phase 0 is the preparation (11 s), then a phase every 45 s of simulation time; the gap between
	  two zombies follows the original bands from phases 1, 3, 6, 10 and 16; the type is drawn by the phase's tier mix;
	  Bomb Trucks are queued on entering phases 5, 10 ... 40 (1, 2, then 3) and take the same gate; infantry goes on
	  past 40. One zombie at a time: a full limit or no place to come out of puts the gate off - it never catches up.
	- they come out of houses: a house 40 to 120 m from the Humvee (game objects of the town, near the camera), on its
	  side away from the Humvee, off the screen if any is; the point must be clear ground with a clear run out. A house
	  holds 3 to 8 zombies (by its world id: always the same), and once it is empty it stays empty for the whole run -
	  driving away and back does not fill it again. A house rests a few seconds between two zombies.
	- every zombie has a record (house, type, alive / parked / gone): parked outside the window it still counts, and
	  comes back as itself; one parked more than 3 km from the Humvee for a minute is taken away (no reward), and its
	  house gets it back. The run's living zombies never pass GXWorldSettings::zombieCap.
	- a kill is a zombie that dies by a hit of the player's (its last damage came from him): counted once, and paid -
	  2 for an ordinary zombie (GLAInfantryTerrorist), the others by their build cost against it.
	- the Humvee destroyed ends the run. */
static const Real kZombieNear = 160.0f, kZombieFar = 480.0f;		// 40 to 120 m (4 units = 1 m)
static const Real kZombieAreaRadius = 4000.0f;										// "in the area": 1 km around the Humvee
static const Real kZombieRemoveDistance = 12000.0f;							// parked 3 km away ...
static const UnsignedInt kZombieRemoveFrames = 60 * LOGICFRAMES_PER_SECOND;	// ... for a minute: taken away
static const UnsignedInt kZombieHouseRest = 4 * LOGICFRAMES_PER_SECOND;
static const UnsignedInt kZombieHuntFrames = 3 * LOGICFRAMES_PER_SECOND;	// the original TEAM_HUNT every 3 s
static const UnsignedInt kZombieRunOut = 2 * LOGICFRAMES_PER_SECOND;			// out of the house first, then the hunt
static const Int kZombieStartMoney = 500;
// ZeroHourEarth 23/11/2026: kind 0 is the infected civilians (worldserver/zombie/zombie_tiers.ini: the town's own people,
// slow, a bite at arm's length), the bulk of every horde, rarer as the levels go up
static const Int kZombieKinds = 8;
static const char *const kZombieTypes[kZombieKinds] = { "EARTH_InfectedMale01", "Demo_GLAInfantryTerrorist", "GLAInfantryTerrorist",
	"Slth_GLAInfantryTerrorist", "Chem_GLAInfantryTerrorist", "CINE_GLAInfantryTerrorist", "GC_Slth_GLAInfantryTerrorist",
	"GC_Chem_GLAInfantryTerrorist" };
static const char *const kInfectedTypes[4] = { "EARTH_InfectedMale01", "EARTH_InfectedMale02", "EARTH_InfectedFemale01",
	"EARTH_InfectedFemale02" };
// what the first of a kind announces (the HUD's notice)
static const WideChar *const kZombieKindNotice[kZombieKinds] = {
	L"INFECTED CIVILIANS: the town's people - slow, they bite",
	L"ZOMBIE BOMBERS: slow, they blow up next to you",
	L"BOMBERS: a bigger blast",
	L"FAST BOMBERS: quicker on their feet",
	L"TOXIC ZOMBIES: 200 HP, a poison blast",
	L"BURNING ZOMBIES: a shockwave as they die",
	L"RUNNERS: very fast - keep moving",
	L"THE BRUTE: huge, 3000 HP, explosions do nothing to it" };
static const struct { Int phase; Int w[kZombieKinds]; } kZombieMix[6] = {
	{ 1, { 75, 25, 0, 0, 0, 0, 0, 0 } }, { 4, { 60, 25, 15, 0, 0, 0, 0, 0 } }, { 7, { 50, 20, 18, 12, 0, 0, 0, 0 } },
	{ 10, { 40, 18, 15, 12, 10, 5, 0, 0 } }, { 13, { 35, 15, 13, 12, 10, 8, 5, 2 } }, { 16, { 30, 13, 12, 12, 11, 10, 7, 5 } } };
static const char *const kZombieTruck = "GLAVehicleBombTruck";
static const char *const kZombieOrdinary = "GLAInfantryTerrorist";

static unsigned long long zombieHash(unsigned long long v)
{
	v ^= v >> 33; v *= 0xff51afd7ed558ccdULL; v ^= v >> 33; v *= 0xc4ceb9fe1a85ec53ULL; v ^= v >> 33;
	return v;
}

GXWorldStream::HouseBudget &GXWorldStream::houseBudget(unsigned long long id)
{
	std::map<unsigned long long, HouseBudget>::iterator it = m_houses.find(id);
	if (it == m_houses.end()) {
		HouseBudget b;
		b.left = 3 + (Int)(zombieHash(id) % 6ULL);		// 3 .. 8, the same for this house every time
		b.lastFrame = 0;
		it = m_houses.insert(std::make_pair(id, b)).first;
	}
	return it->second;
}

Int GXWorldStream::zombieReward(const std::string &tmpl)
{
	// 2 for the ordinary one; the others by their build cost against it (the original paid a share of the cost)
	const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(tmpl.c_str()), FALSE);
	const ThingTemplate *o = TheThingFactory->findTemplate(AsciiString(kZombieOrdinary), FALSE);
	Player *zombies = ThePlayerList->findPlayerWithNameKey(NAMEKEY("Zombies"));
	if (t == nullptr || o == nullptr || zombies == nullptr) return 2;
	const Int ordinary = o->calcCostToBuild(zombies), cost = t->calcCostToBuild(zombies);
	if (ordinary <= 0) return 2;
	const Int r = (Int)floorf(2.0f * (Real)cost / (Real)ordinary + 0.5f);
	return r < 1 ? 1 : r;
}

void GXWorldStream::zombieStart()
{
	m_zActive = FALSE;
	m_zOver = FALSE;
	m_zombies.clear();
	m_zByObject.clear();
	m_houses.clear();
	m_zPhase = m_zTrucks = m_zKills = m_zMoney = m_zAlive = 0;
	m_zNearLeft = m_zNearHouses = 0;
	m_zEndFrame = 0;
	m_towns.clear();
	m_townSquares.clear();
	m_zTownsCleared = 0;
	m_zTownAsk = 0;
	m_zNoticeFrame = 0;
	m_zNotice.clear();
	m_zSeen.clear();
	m_zWave = m_zWaveSize = m_zWaveLeft = 0;
	m_zBreakUntil = 0;
	if (!m_settings.zombies()) return;
	Player *zombies = ThePlayerList->findPlayerWithNameKey(NAMEKEY("Zombies"));
	Player *local = ThePlayerList->getLocalPlayer();
	if (zombies == nullptr || local == nullptr) {
		wsLog("zombie run: the base map has no Zombies side (it is not the Z variant): no zombies");
		return;
	}
	// the run starts with 500 (the player buys infantry and upgrades from the Humvee): 1000 easy, 300 hard
	const Int startMoney = m_settings.zombieDifficulty == GXWorldSettings::Z_EASY ? 1000 :
		m_settings.zombieDifficulty == GXWorldSettings::Z_HARD ? 300 : kZombieStartMoney;
	Money *money = local->getMoney();
	if (money != nullptr) {
		money->withdraw(money->countMoney(), FALSE);
		money->deposit((UnsignedInt)startMoney, FALSE, FALSE);
	}
	g_gxSpecialPowerGate = &GXWorldStream::nukeGate;
	m_zActive = TRUE;
	m_zStartFrame = TheGameLogic->getFrame();
	m_zNextFrame = m_zStartFrame;
	m_zLastHunt = m_zLastCount = m_zStartFrame;
	m_zRoll = (UnsignedInt)(zombieHash((unsigned long long)m_spawnX * 31ULL + (unsigned long long)m_spawnY) & 0xFFFFFFFFu);
	m_zBreakUntil = m_zStartFrame + 11 * LOGICFRAMES_PER_SECOND;		// the first wave after the preparation
	wsLog("zombie run: started, limit %d alive, %d to start, difficulty %d, nuke %s, server protocol %u", m_settings.zombieCap,
		startMoney, m_settings.zombieDifficulty, m_settings.nukeFree ? "free" : "$2000", m_serverProtocol);
}

/** One zombie (or a Bomb Truck) out of a house near the Humvee; FALSE when no house has a place now. */
Bool GXWorldStream::zombieSpawn(Bool truck)
{
	Object *humvee = findVehicle();
	Player *zombies = ThePlayerList->findPlayerWithNameKey(NAMEKEY("Zombies"));
	if (humvee == nullptr || zombies == nullptr || TheAI == nullptr || TheAI->pathfinder() == nullptr) return FALSE;
	// the type: the phase's mix (a pseudo-random roll, as the original's counter that jumps by 37 every frame)
	std::string tmplName = truck ? kZombieTruck : kZombieOrdinary;
	Int kind = -1;
	if (!truck) {
		Int mix = 0;
		for (Int i = 0; i < 6; ++i) if (kZombieMix[i].phase <= m_zPhase) mix = i;
		m_zRoll = m_zRoll * 1664525u + 1013904223u;
		Int roll = (Int)((m_zRoll >> 8) % 100u);
		for (Int t = 0; t < kZombieKinds; ++t) {
			if (roll < kZombieMix[mix].w[t]) { tmplName = kZombieTypes[t]; kind = t; break; }
			roll -= kZombieMix[mix].w[t];
		}
		if (kind == 0) tmplName = kInfectedTypes[(m_zRoll >> 20) & 3u];	// one of the four civilians
	}
	const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(tmplName.c_str()), FALSE);
	if (tmpl == nullptr) {
		tmplName = kZombieOrdinary;		// a type the build does not have
		kind = 2;
		tmpl = TheThingFactory->findTemplate(AsciiString(tmplName.c_str()), FALSE);
		if (tmpl == nullptr) return FALSE;
	}
	const Coord3D hp = *humvee->getPosition();
	const UnsignedInt frame = TheGameLogic->getFrame();
	Pathfinder *pf = TheAI->pathfinder();
	auto clearAt = [&](Real x, Real y) {
		Coord3D p; p.x = x; p.y = y; p.z = 0.0f;
		PathfindCell *cell = pf->getClippedCell(LAYER_GROUND, &p);
		return cell != nullptr && cell->getType() == PathfindCell::CELL_CLEAR;
	};
	// the candidates: every face of every house in reach, scored (lower is better)
	struct Cand { Real score; Coord3D at; Coord3D out; unsigned long long house; long long town; };
	std::vector<Cand> cands;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	// ZeroHourEarth 23/11/2026: any house 40 to 120 m away, as often as it likes (a house rests a few seconds between
	// two), whose town still holds zombies not out yet (ZOMBIE TOWNS)
	const Real farR = kZombieFar;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->populated || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < hp.x - farR || ox > hp.x + farR || oy + chunkUnits < hp.y - farR || oy > hp.y + farR) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_BUILDING || o.created == INVALID_ID) continue;
			const Real dx = ox + o.x - hp.x, dy = oy + o.y - hp.y;
			const Real d = sqrtf(dx * dx + dy * dy);
			if (d < kZombieNear || d > farR) continue;
			Coord3D housePos; housePos.x = ox + o.x; housePos.y = oy + o.y; housePos.z = 0.0f;
			long long townKey = 0;
			Town *town = townAt(housePos, &townKey);
			if (town == nullptr || town->left() <= 0) continue;
			HouseBudget &b = houseBudget(o.id);
			if (b.lastFrame != 0 && frame - b.lastFrame < kZombieHouseRest) continue;
			Object *house = TheGameLogic->findObjectByID(o.created);
			if (house == nullptr || house->isEffectivelyDead() || !house->isKindOf(KINDOF_STRUCTURE)) continue;
			const GeometryInfo &g = house->getGeometryInfo();
			const Real a = house->getOrientation(), ca = cosf(a), sa = sinf(a);
			const Real major = g.getMajorRadius(), minor = g.getGeomType() == GEOMETRY_BOX ? g.getMinorRadius() : g.getMajorRadius();
			const Coord3D &c0 = *house->getPosition();
			// the four faces: the middle of each, a step outside
			const Real fx[4] = { ca, -ca, -sa, sa }, fy[4] = { sa, -sa, ca, -ca }, half[4] = { major, major, minor, minor };
			const Bool onScreen = [&]() {
				ICoord2D s;
				return TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&c0, &s) == View::WTS_INSIDE_FRUSTUM;
			}();
			for (Int f = 0; f < 4; ++f) {
				const Real step = truck ? 30.0f : 12.0f;
				Coord3D at;
				at.x = c0.x + fx[f] * (half[f] + step);
				at.y = c0.y + fy[f] * (half[f] + step);
				// clear ground there and on the run out (a Bomb Truck: a road's width of it)
				Bool ok = clearAt(at.x, at.y) && clearAt(at.x + fx[f] * 30.0f, at.y + fy[f] * 30.0f) && clearAt(at.x + fx[f] * 60.0f, at.y + fy[f] * 60.0f);
				if (ok && truck) {
					ok = clearAt(at.x - fy[f] * 15.0f, at.y + fx[f] * 15.0f) && clearAt(at.x + fy[f] * 15.0f, at.y - fx[f] * 15.0f) &&
						clearAt(at.x + fx[f] * 90.0f, at.y + fy[f] * 90.0f);
				}
				if (!ok) continue;
				// away from the Humvee is better (out of its sight behind the house), off the screen is better still
				const Real facing = (fx[f] * dx + fy[f] * dy) / (d > 1.0f ? d : 1.0f);		// +1: the face looks away
				Cand cand;
				cand.score = (onScreen ? 400.0f : 0.0f) - facing * 150.0f + fabsf(d - 300.0f) * 0.5f +
					(Real)((zombieHash(o.id ^ (unsigned long long)frame) & 63ULL));
				cand.at = at;
				cand.at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
				cand.out.x = at.x + fx[f] * 80.0f;
				cand.out.y = at.y + fy[f] * 80.0f;
				cand.out.z = TheTerrainLogic->getGroundHeight(cand.out.x, cand.out.y);
				cand.house = o.id;
				cand.town = townKey;
				cands.push_back(cand);
			}
		}
	}
	if (cands.empty()) return FALSE;
	size_t best = 0;
	for (size_t i = 1; i < cands.size(); ++i) if (cands[i].score < cands[best].score) best = i;
	const Cand &c = cands[best];
	Object *z = TheThingFactory->newObject(tmpl, zombies->getDefaultTeam());
	if (z == nullptr) return FALSE;
	z->setOrientation(atan2f(c.out.y - c.at.y, c.out.x - c.at.x));
	z->setPosition(&c.at);
	zombies->getDefaultTeam()->setActive();
	if (z->getAIUpdateInterface() != nullptr) z->getAIUpdateInterface()->aiMoveToPosition(&c.out, CMD_FROM_AI);
	HouseBudget &b = houseBudget(c.house);
	b.lastFrame = frame;		// (no budget any more: the town's residents count the zombies)
	std::map<long long, Town>::iterator tw = m_towns.find(c.town);
	if (tw != m_towns.end()) ++tw->second.alive;
	// the first of a kind is announced
	const std::string kindKey = truck ? std::string(kZombieTruck) : kind >= 0 ? std::string(kZombieTypes[kind]) : tmplName;
	if (m_zSeen.insert(kindKey).second) {
		UnicodeString text;
		text.format(L"NEW: %ls", truck ? L"BOMB TRUCK: shoot it before it reaches you" : kind >= 0 ? kZombieKindNotice[kind] : L"a new kind");
		zombieNotice(text, 5);
	}
	Zombie rec;
	rec.obj = z->getID();
	rec.house = c.house;
	rec.town = c.town;
	rec.tmpl = tmplName;
	rec.state = Z_ALIVE;
	rec.truck = truck;
	rec.bornFrame = frame;
	rec.farSince = 0;
	m_zByObject[rec.obj] = (Int)m_zombies.size();
	m_zombies.push_back(rec);
	return TRUE;
}

/** The houses within kZombieAreaRadius of the Humvee that are in the window, and the zombies they still hold (a house
not asked yet counts with its full 3 .. 8). */
void GXWorldStream::zombieCountNear()
{
	m_zNearLeft = m_zNearHouses = 0;
	Object *humvee = findVehicle();
	if (humvee == nullptr) return;
	const Coord3D hp = *humvee->getPosition();
	const Real chunkUnits = m_n * MAP_XY_FACTOR, r2 = kZombieAreaRadius * kZombieAreaRadius;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < hp.x - kZombieAreaRadius || ox > hp.x + kZombieAreaRadius ||
				oy + chunkUnits < hp.y - kZombieAreaRadius || oy > hp.y + kZombieAreaRadius) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_BUILDING || (o.flags & OBJECT_FLAG_DESTROYED)) continue;
			const Real dx = ox + o.x - hp.x, dy = oy + o.y - hp.y;
			if (dx * dx + dy * dy > r2) continue;
			const Int left = houseBudget(o.id).left;
			m_zNearLeft += left;
			if (left > 0) ++m_zNearHouses;
		}
	}
}

/* ZOMBIE TOWNS (23/11/2026). A town is what the world server calls one (server.py TOWN, sources.Population.town):
the 1 km cells of a settlement with their residents (GHS-POP 2025; a city is cut into 8 km blocks, a farm is a town
of its own). Its zombies are its residents - half of them on easy: they come out of its houses until as many as it
had are dead, killed by the player or blown up by their own bombs (one that only dies of old age, or is taken away
far behind, goes back to it). The count holds for the whole run, so a town left and come back to has only what is
left of it; nothing is locked, the player drives anywhere at any time. The town of each kZombieTownSquare square
round the Humvee is asked of the server once; a square with no population data (an older server, no internet for
its tile, the sea) is after a while a town of its own, of 3 zombies a building. */

long long GXWorldStream::squareKey(const Coord3D &p) const
{
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const long long sx = (long long)floor(((double)m_winCx * chunkUnits + p.x) / kZombieTownSquare);
	const long long sy = (long long)floor(((double)m_winCy * chunkUnits + p.y) / kZombieTownSquare);
	return (sx << 32) | (sy & 0xFFFFFFFFLL);
}

GXWorldStream::Town *GXWorldStream::townAt(const Coord3D &p, long long *key)
{
	std::map<long long, TownSquare>::iterator s = m_townSquares.find(squareKey(p));
	if (s == m_townSquares.end() || s->second.status != 0) return nullptr;
	std::map<long long, Town>::iterator t = m_towns.find(s->second.town);
	if (t == m_towns.end()) return nullptr;
	if (key != nullptr) *key = t->first;
	return &t->second;
}

static Real zombieShare(Int difficulty)
{
	return difficulty == GXWorldSettings::Z_EASY ? 0.5f : 1.0f;
}

/** A square with no population data: a town of its own, 3 zombies a building in it. */
void GXWorldStream::zombieTownFallback(long long sq)
{
	TownSquare &s = m_townSquares[sq];
	const long long key = (1LL << 62) ^ sq;
	s.status = 0;
	s.town = key;
	if (m_towns.find(key) != m_towns.end()) return;
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const double ax0 = (double)(sq >> 32) * kZombieTownSquare, ay0 = (double)(Int)(UnsignedInt)(sq & 0xFFFFFFFFLL) * kZombieTownSquare;
	Int buildings = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Chunk *c = it->second;
		if (!c->applied) continue;
		const double ox = c->cx * chunkUnits, oy = c->cy * chunkUnits;
		if (ox + chunkUnits < ax0 || ox > ax0 + kZombieTownSquare || oy + chunkUnits < ay0 || oy > ay0 + kZombieTownSquare) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_BUILDING) continue;
			const double x = ox + o.x, y = oy + o.y;
			if (x >= ax0 && x < ax0 + kZombieTownSquare && y >= ay0 && y < ay0 + kZombieTownSquare) ++buildings;
		}
	}
	Town t;
	t.quota = (Int)floorf(3.0f * buildings * zombieShare(m_settings.zombieDifficulty) + 0.5f);
	t.cells = 0;
	t.fallback = TRUE;
	m_towns[key] = t;
	wsLog("zombie run: no population data for square %lld,%d - %d buildings, %d zombies", (long long)(sq >> 32),
		(Int)(UnsignedInt)(sq & 0xFFFFFFFFLL), buildings, t.quota);
}

/** Ask the server the towns of the squares round the Humvee it was not asked yet (or is still waiting for). */
void GXWorldStream::zombieTownsAsk()
{
	Object *humvee = findVehicle();
	if (humvee == nullptr) return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame - m_zTownAsk < LOGICFRAMES_PER_SECOND) return;
	m_zTownAsk = frame;
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const Coord3D hp = *humvee->getPosition();
	Writer body;
	std::vector<long long> fallback;
	unsigned short n = 0;
	std::string points;
	for (Int dy = -2; dy <= 2; ++dy) {
		for (Int dx = -2; dx <= 2; ++dx) {
			Coord3D p = hp;
			p.x += dx * kZombieTownSquare;
			p.y += dy * kZombieTownSquare;
			const long long sq = squareKey(p);
			std::map<long long, TownSquare>::iterator it = m_townSquares.find(sq);
			if (it == m_townSquares.end()) {
				TownSquare s;
				s.firstAsked = frame;
				s.askedAt = 0;
				it = m_townSquares.insert(std::make_pair(sq, s)).first;
			}
			TownSquare &s = it->second;
			if (s.status == 0) continue;
			// no answer that knows it: the square's own guess (an older server at once; else after 20 s)
			if (m_serverProtocol < 5 || s.status == 1 || frame - s.firstAsked > 20 * LOGICFRAMES_PER_SECOND) {
				fallback.push_back(sq);
				continue;
			}
			if (s.askedAt != 0 && frame - s.askedAt < 3 * LOGICFRAMES_PER_SECOND) continue;
			s.askedAt = frame;
			Writer w;
			w.put<double>(((double)(sq >> 32) + 0.5) * kZombieTownSquare);
			w.put<double>(((double)(Int)(UnsignedInt)(sq & 0xFFFFFFFFLL) + 0.5) * kZombieTownSquare);
			points += w.b;
			++n;
		}
	}
	(void)chunkUnits;
	for (size_t i = 0; i < fallback.size(); ++i) zombieTownFallback(fallback[i]);
	if (n == 0) return;
	body.put<unsigned short>(n);
	body.b += points;
	sendMessage(M_TOWN, body.b);
}

/** R_TOWN: the towns of the squares asked. */
void GXWorldStream::zombieTownsReply(Reader &r)
{
	const unsigned short n = r.get<unsigned short>();
	for (unsigned short i = 0; i < n && r.ok; ++i) {
		const double x = r.get<double>(), y = r.get<double>();
		const Int status = r.get<unsigned char>();
		const Int kr = r.get<int>(), kc = r.get<int>();
		const Real residents = r.get<float>();
		const Int cells = r.get<unsigned short>();
		const std::string name = r.str();
		if (!r.ok) break;
		const long long sx = (long long)floor(x / kZombieTownSquare), sy = (long long)floor(y / kZombieTownSquare);
		const long long sq = (sx << 32) | (sy & 0xFFFFFFFFLL);
		TownSquare &s = m_townSquares[sq];
		if (s.status == 0) continue;
		s.status = status;
		if (status != 0) continue;		// pending: asked again; no data: the square's guess (zombieTownsAsk)
		const long long key = ((long long)kr << 32) | ((long long)kc & 0xFFFFFFFFLL);
		s.town = key;
		if (m_towns.find(key) != m_towns.end()) continue;
		Town t;
		t.quota = (Int)floorf(residents * zombieShare(m_settings.zombieDifficulty) + 0.5f);
		{
			const char *v = getenv("ZHE_ZQUOTA");		// a test aid: every town's zombies
			if (v != nullptr && atoi(v) > 0 && t.quota > 0) t.quota = atoi(v);
		}
		t.cells = cells;
		t.name = GXWorldUtf8ToWide(name.substr(0, name.find(',')));		// "Poltár, District of Poltár, ...": Poltár
		m_towns[key] = t;
		wsLog("zombie run: town %d,%d%s%s - %.0f residents in %d km2, %d zombies", kr, kc, name.empty() ? "" : " ",
			name.c_str(), residents, cells, t.quota);
	}
}

/** A town whose zombies are all dead is cleared: a bonus and the Humvee mended (a town of 50 or more). */
void GXWorldStream::zombieTownsCheck()
{
	for (std::map<long long, Town>::iterator it = m_towns.begin(); it != m_towns.end(); ++it) {
		Town &t = it->second;
		if (t.cleared || t.quota <= 0 || t.dead < t.quota || t.alive > 0) continue;
		t.cleared = TRUE;
		if (t.quota < 50) continue;
		++m_zTownsCleared;
		const Int bonus = 100 + t.quota / 10 < 5000 ? 100 + t.quota / 10 : 5000;
		m_zMoney += bonus;
		Player *local = ThePlayerList->getLocalPlayer();
		if (local != nullptr && local->getMoney() != nullptr) local->getMoney()->deposit((UnsignedInt)bonus, FALSE);
		Object *humvee = findVehicle();
		if (humvee != nullptr && humvee->getBodyModule() != nullptr) humvee->attemptHealing(humvee->getBodyModule()->getMaxHealth(), humvee);
		UnicodeString text;
		text.format(L"%ls CLEARED!  %d zombies dead - bonus $%d, the Humvee is repaired", t.name.empty() ? L"THE TOWN" : t.name.c_str(),
			t.quota, bonus);
		zombieNotice(text, 8);
		wsLog("zombie run: town %lld cleared (%d), %d towns cleared, bonus %d", it->first, t.quota, m_zTownsCleared, bonus);
	}
}

void GXWorldStream::zombieNotice(const UnicodeString &text, Int seconds)
{
	m_zNotice = text;
	m_zNoticeFrame = TheGameLogic->getFrame() + (UnsignedInt)(seconds * LOGICFRAMES_PER_SECOND);
}

Int GXWorldStream::zombiesNear(const Coord3D &at, Real radius)
{
	Int n = 0;
	for (std::map<ObjectID, Int>::iterator it = m_zByObject.begin(); it != m_zByObject.end(); ++it) {
		Object *z = TheGameLogic->findObjectByID(it->first);
		if (z == nullptr || z->isEffectivelyDead()) continue;
		const Real dx = z->getPosition()->x - at.x, dy = z->getPosition()->y - at.y;
		if (dx * dx + dy * dy <= radius * radius) ++n;
	}
	return n;
}

void GXWorldStream::zombieUpdate()
{
	if (!m_zActive) return;
	const UnsignedInt frame = TheGameLogic->getFrame();
	Player *local = ThePlayerList->getLocalPlayer();
	Object *humvee = findVehicle();
	if (!m_zOver && humvee == nullptr) {
		m_zOver = TRUE;
		m_zEndFrame = frame;
		wsLog("zombie run: the Humvee was destroyed - %d kills, phase %d, %.0f s", m_zKills, m_zPhase,
			(Real)(frame - m_zStartFrame) / LOGICFRAMES_PER_SECOND);
	}

	// kills and deaths: a zombie in the game that is dead now (its death is seen before the object goes)
	m_zAlive = 0;
	for (size_t i = 0; i < m_zombies.size(); ++i) {
		Zombie &z = m_zombies[i];
		if (z.state == Z_PARKED) { ++m_zAlive; continue; }
		if (z.state != Z_ALIVE) continue;
		Object *obj = TheGameLogic->findObjectByID(z.obj);
		if (obj != nullptr && !obj->isEffectivelyDead()) { ++m_zAlive; continue; }
		Bool byPlayer = FALSE, bySomething = FALSE;
		if (obj != nullptr && obj->getBodyModule() != nullptr && local != nullptr) {
			const DamageInfo *last = obj->getBodyModule()->getLastDamageInfo();
			if (last != nullptr) {
				Object *src = TheGameLogic->findObjectByID(last->in.m_sourceID);
				byPlayer = src != nullptr ? src->getControllingPlayer() == local :
					(last->in.m_sourcePlayerMask & local->getPlayerMask()) != 0;
				bySomething = last->in.m_sourceID != INVALID_ID || last->in.m_sourcePlayerMask != 0;
			}
		}
		// its town: one less out; a death by a hit (the player's, its own bomb's) is one less for good - one that only
		// aged out (LifetimeUpdate, no source) or vanished goes back to it
		{
			std::map<long long, Town>::iterator tw = m_towns.find(z.town);
			if (tw != m_towns.end()) {
				--tw->second.alive;
				if (byPlayer || bySomething) ++tw->second.dead;
			}
		}
		if (byPlayer && !m_zOver) {
			++m_zKills;
			const Int reward = zombieReward(z.tmpl);
			m_zMoney += reward;
			if (local->getMoney() != nullptr) local->getMoney()->deposit((UnsignedInt)reward, FALSE);
		}
		m_zByObject.erase(z.obj);
		z.obj = INVALID_ID;
		z.state = Z_GONE;
	}

	// a horde parked far behind: taken away after a minute (it would hold the limit), its house gets it back
	if (humvee != nullptr) {
		const Real chunkUnits = m_n * MAP_XY_FACTOR;
		const double hx = (double)m_winCx * chunkUnits + humvee->getPosition()->x, hy = (double)m_winCy * chunkUnits + humvee->getPosition()->y;
		for (size_t k = 0; k < m_parkedUnits.size();) {
			const ParkedUnit &u = m_parkedUnits[k];
			if (u.zombie < 0 || u.zombie >= (Int)m_zombies.size()) { ++k; continue; }
			Zombie &z = m_zombies[(size_t)u.zombie];
			const double dx = u.ax - hx, dy = u.ay - hy;
			if (dx * dx + dy * dy < (double)kZombieRemoveDistance * kZombieRemoveDistance) { z.farSince = 0; ++k; continue; }
			if (z.farSince == 0) z.farSince = frame;
			if (frame - z.farSince < kZombieRemoveFrames) { ++k; continue; }
			z.state = Z_GONE;
			++houseBudget(z.house).left;
			--m_zAlive;
			std::map<long long, Town>::iterator tw = m_towns.find(z.town);
			if (tw != m_towns.end()) --tw->second.alive;		// back to its town
			m_parkedUnits[k] = m_parkedUnits.back();
			m_parkedUnits.pop_back();
		}
	}

	// every 3 s the zombies out of their houses hunt (the original TEAM_HUNT)
	if (frame - m_zLastHunt >= kZombieHuntFrames) {
		m_zLastHunt = frame;
		for (size_t i = 0; i < m_zombies.size(); ++i) {
			const Zombie &z = m_zombies[i];
			if (z.state != Z_ALIVE || frame - z.bornFrame < kZombieRunOut) continue;
			Object *obj = TheGameLogic->findObjectByID(z.obj);
			if (obj != nullptr && obj->getAIUpdateInterface() != nullptr) obj->getAIUpdateInterface()->aiHunt(CMD_FROM_AI);
		}
	}
	if (m_zOver) return;
	// ZHE_TESTNUKE=<seconds>: a test aid - the Humvee fires its nuke 300 m ahead (past its 157 m reach) at that second of
	// the run, as a click would
	{
		static const Int s_testNuke = getenv("ZHE_TESTNUKE") != nullptr ? atoi(getenv("ZHE_TESTNUKE")) : 0;
		if (s_testNuke > 0 && humvee != nullptr && frame - m_zStartFrame == (UnsignedInt)(s_testNuke * LOGICFRAMES_PER_SECOND)) {
			SpecialPowerModuleInterface *sp = humvee->findSpecialPowerModuleInterface(SPECIAL_NEUTRON_MISSILE);
			if (sp != nullptr) {
				Coord3D at = *humvee->getPosition();
				at.x += cosf(humvee->getOrientation()) * 1200.0f;
				at.y += sinf(humvee->getOrientation()) * 1200.0f;
				at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
				wsLog("zombie run: test nuke at %.0f,%.0f (money %d)", at.x, at.y,
					local != nullptr && local->getMoney() != nullptr ? (Int)local->getMoney()->countMoney() : -1);
				sp->doSpecialPowerAtLocation(&at, 0.0f, 0);
			}
		}
	}
	// the towns: ask the ones round the Humvee, clear the ones whose zombies are all dead
	zombieTownsAsk();
	if ((frame & 15u) == 0) zombieTownsCheck();

	// ZeroHourEarth 23/11/2026: THE LEVEL grows with the kills (one each 250): it sets the phase that picks the zombies'
	// mix (kZombieMix) and queues the Bomb Trucks (phases 5, 10 ... 40, as before) - three phases a level
	if (frame - m_zStartFrame < 11 * LOGICFRAMES_PER_SECOND) return;		// the preparation
	const Int level = 1 + m_zKills / 250;
	// easy: the harder zombies a level later; hard: a level sooner
	const Int offset = m_settings.zombieDifficulty == GXWorldSettings::Z_EASY ? -3 : m_settings.zombieDifficulty == GXWorldSettings::Z_HARD ? 3 : 0;
	Int phase = 1 + 3 * (level - 1) + offset;
	if (phase < 1) phase = 1;
	while (m_zPhase < phase) {
		++m_zPhase;
		if (m_zPhase >= 5 && m_zPhase <= 40 && m_zPhase % 5 == 0) m_zTrucks += m_zPhase / 5 < 3 ? m_zPhase / 5 : 3;
	}
	// WAVES: a wave comes out (30 zombies, 10 more a level, at most 100), then - once three quarters of it are dead - a
	// break of 8 s (a second less each two levels, at least 4) to buy and regroup, then the next one
	if (m_zWaveLeft <= 0) {
		if (m_zBreakUntil == 0) {
			if (m_zAlive > m_zWaveSize / 4) return;		// the wave is still being fought
			const Int breakSeconds = 8 - (level - 1) / 2 > 4 ? 8 - (level - 1) / 2 : 4;
			m_zBreakUntil = frame + (UnsignedInt)(breakSeconds * LOGICFRAMES_PER_SECOND);
			return;
		}
		if (frame < m_zBreakUntil) return;
		++m_zWave;
		m_zWaveSize = 30 + 10 * (level - 1) < 100 ? 30 + 10 * (level - 1) : 100;
		m_zWaveLeft = m_zWaveSize;
		m_zBreakUntil = 0;
		m_zNextFrame = frame;
		UnicodeString text;
		text.format(L"WAVE %d is coming!", m_zWave);
		if (frame >= m_zNoticeFrame) zombieNotice(text, 3);
		wsLog("zombie run: wave %d of %d, level %d, phase %d", m_zWave, m_zWaveSize, level, m_zPhase);
	}
	if (frame < m_zNextFrame) return;
	// a burst through the gate every 0.6 s (2 at once, 3 from level 4), or the gate waits (a full limit, no house of a town
	// with zombies left within reach - the countryside, a cleared town: looked at again in half a second)
	const Int burst = level >= 4 ? 3 : 2;
	Int out = 0;
	for (Int k = 0; k < burst && m_zWaveLeft > 0 && m_zAlive < m_settings.zombieCap; ++k) {
		const Bool truck = m_zTrucks > 0;
		if (!zombieSpawn(truck)) break;
		if (truck) --m_zTrucks;
		++m_zAlive;
		--m_zWaveLeft;
		++out;
	}
	m_zNextFrame = frame + (out > 0 ? (UnsignedInt)(0.6f * LOGICFRAMES_PER_SECOND) : LOGICFRAMES_PER_SECOND / 2);
}

// ------------------------------------------------------------------------------------------------ conquest host
Bool GXWorldStream::conquestToWindow(double ax, double ay, Real inset, Coord3D *out) const
{
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const Real extent = (Real)(m_window * chunkUnits);
	out->x = (Real)(ax - (double)m_winCx * chunkUnits);
	out->y = (Real)(ay - (double)m_winCy * chunkUnits);
	const Bool inside = out->x >= inset && out->y >= inset && out->x <= extent - inset && out->y <= extent - inset;
	out->z = inside && TheTerrainLogic != nullptr && out->x >= 0.0f && out->y >= 0.0f && out->x <= extent && out->y <= extent ?
		TheTerrainLogic->getGroundHeight(out->x, out->y) : 0.0f;
	return inside;
}

void GXWorldStream::conquestToAbsolute(const Coord3D &p, double *ax, double *ay) const
{
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	*ax = (double)m_winCx * chunkUnits + p.x;
	*ay = (double)m_winCy * chunkUnits + p.y;
}

// ------------------------------------------------------------------------------------------------ the earthworks' host
// (5/12/2026) Cells absolute: cell (i, j) of chunk (cx, cy) is (cx * m_n + i, cy * m_n + j); in the window, minus
// terrainOrigin. Only the window's applied chunks: what is not streamed in is neither read nor written.
const Chunk *GXWorldStream::terrainChunk(Int cx, Int cy) const
{
	if (!inWindow(cx, cy)) return nullptr;
	ChunkKey k; k.cx = cx; k.cy = cy;
	std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.find(k);
	if (it == m_chunks.end() || !it->second->applied || it->second->n != m_n || it->second->heights.size() < (size_t)m_n * m_n) return nullptr;
	return it->second;
}


Bool GXWorldStream::terrainRead(Int i0, Int j0, Int w, Int h, Real *out) const
{
	if (m_n <= 0 || w <= 0 || h <= 0) return FALSE;
	for (Int cy = floorDiv(j0, m_n); cy <= floorDiv(j0 + h - 1, m_n); ++cy) {
		for (Int cx = floorDiv(i0, m_n); cx <= floorDiv(i0 + w - 1, m_n); ++cx) {
			const Chunk *c = terrainChunk(cx, cy);
			if (c == nullptr) return FALSE;
			const Int bi = cx * m_n, bj = cy * m_n;
			const Int a0 = i0 > bi ? i0 : bi, a1 = i0 + w < bi + m_n ? i0 + w : bi + m_n;
			const Int b0 = j0 > bj ? j0 : bj, b1 = j0 + h < bj + m_n ? j0 + h : bj + m_n;
			for (Int j = b0; j < b1; ++j) {
				for (Int i = a0; i < a1; ++i) out[(size_t)(j - j0) * w + (i - i0)] = c->heights[(size_t)(j - bj) * m_n + (i - bi)];
			}
		}
	}
	return TRUE;
}

Bool GXWorldStream::terrainWrite(Int i0, Int j0, Int w, Int h, const Real *z, Bool paths)
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr || m_n <= 0 || w <= 0 || h <= 0) return FALSE;
	std::vector<Real> buf;
	Bool all = TRUE;
	Pathfinder *pf = paths && TheAI != nullptr ? TheAI->pathfinder() : nullptr;
	for (Int cy = floorDiv(j0, m_n); cy <= floorDiv(j0 + h - 1, m_n); ++cy) {
		for (Int cx = floorDiv(i0, m_n); cx <= floorDiv(i0 + w - 1, m_n); ++cx) {
			Chunk *c = const_cast<Chunk *>(terrainChunk(cx, cy));
			if (c == nullptr) { all = FALSE; continue; }
			const Int bi = cx * m_n, bj = cy * m_n;
			const Int a0 = i0 > bi ? i0 : bi, a1 = i0 + w < bi + m_n ? i0 + w : bi + m_n;
			const Int b0 = j0 > bj ? j0 : bj, b1 = j0 + h < bj + m_n ? j0 + h : bj + m_n;
			const Int cw = a1 - a0, ch = b1 - b0;
			buf.resize((size_t)cw * ch);
			for (Int j = b0; j < b1; ++j) {
				for (Int i = a0; i < a1; ++i) {
					const Real v = z[(size_t)(j - j0) * w + (i - i0)];
					c->heights[(size_t)(j - bj) * m_n + (i - bi)] = v;
					buf[(size_t)(j - b0) * cw + (i - a0)] = v;
				}
			}
			// (the window's cells: the absolute ones less its origin)
			const Int x0 = a0 - m_winCx * m_n, y0 = b0 - m_winCy * m_n;
			earthSave(c);
			map->streamWriteHeights(x0, y0, cw, ch, buf.data());
			map->streamRecomputeCliffs(x0 - 1, y0 - 1, x0 + cw, y0 + ch);
			IRegion2D cells;
			cells.lo.x = x0 - 2; cells.lo.y = y0 - 2;
			cells.hi.x = x0 + cw + 1; cells.hi.y = y0 + ch + 1;
			m_terrainCells.push_back(cells);
			if (pf != nullptr && !pf->gxUpdateTerrainRegion(cells)) {
				pf->invalidateTerrainCache(&cells);
				if (!m_pathsDirty) m_pathsDue = wsNow();
				m_pathsDirty = TRUE;
				m_pathsFull = TRUE;
			}
		}
	}
	m_terrainDirty = TRUE;
	return all;
}

void GXWorldStream::terrainFinish(Int i0, Int j0, Int w, Int h, const unsigned char *mask, Bool roads)
{
	// (6/12/2026, the owner: "let it destroy the roads and paths") a road over worked ground is taken up there
	Bool newCut = FALSE;
	for (Int j = 0; j < h; ++j) {
		for (Int i = 0; i < w; ++i) {
			if (mask[(size_t)j * w + i] && m_earthCut.insert(std::make_pair(i0 + i, j0 + j)).second) newCut = TRUE;
		}
	}
	if (newCut) {
		roads = TRUE;
		static Int s_said = 0;
		if (s_said++ < 6) wsLog("earthworks: %d cells worked in all - the roads over them taken up", (Int)m_earthCut.size());
	}
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	Int dirt = groundClassOf("DirtMediumType1");
	if (map != nullptr && dirt >= 0 && m_n > 0) {
		for (Int cy = floorDiv(j0, m_n); cy <= floorDiv(j0 + h - 1, m_n); ++cy) {
			for (Int cx = floorDiv(i0, m_n); cx <= floorDiv(i0 + w - 1, m_n); ++cx) {
				Chunk *c = const_cast<Chunk *>(terrainChunk(cx, cy));
				if (c == nullptr || c->ground.size() < (size_t)m_n * m_n) continue;
				const Int bi = cx * m_n, bj = cy * m_n;
				Bool touched = FALSE;
				for (Int j = (j0 > bj ? j0 : bj); j < (j0 + h < bj + m_n ? j0 + h : bj + m_n); ++j) {
					for (Int i = (i0 > bi ? i0 : bi); i < (i0 + w < bi + m_n ? i0 + w : bi + m_n); ++i) {
						if (!mask[(size_t)(j - j0) * w + (i - i0)]) continue;
						// (its edge ragged into the land round it: a cell next to an untouched one now and then left)
						const UnsignedInt hh = (UnsignedInt)(i * 73856093) ^ (UnsignedInt)(j * 19349663);
						const Bool edge = i == i0 || j == j0 || i == i0 + w - 1 || j == j0 + h - 1 ||
							!mask[(size_t)(j - j0) * w + (i - i0 - 1)] || !mask[(size_t)(j - j0) * w + (i - i0 + 1)] ||
							!mask[(size_t)(j - j0 - 1) * w + (i - i0)] || !mask[(size_t)(j - j0 + 1) * w + (i - i0)];
						if (edge && (hh % 3) == 0) continue;
						c->ground[(size_t)(j - bj) * m_n + (i - bi)] = (UnsignedByte)dirt;
						touched = TRUE;
					}
				}
				if (touched) { applyTerrain(c, map); earthSave(c); }
			}
		}
		m_terrainDirty = TRUE;
	}
	if (!roads) return;
	if (!m_roadsDirty) m_roadDue = wsNow();
	m_roadsDirty = TRUE;
}

// (6/12/2026) A worked chunk's heights and ground are copied whole (m_n * m_n: 20 kB at 64) each time they change; the
// blade writes a few chunks a pass, a copy is microseconds. Kept for the session (the world's own data is the server's).
void GXWorldStream::earthSave(const Chunk *c)
{
	if (c == nullptr || c->heights.size() < (size_t)m_n * m_n) return;
	ChunkKey k; k.cx = c->cx; k.cy = c->cy;
	EarthEdit &e = m_earthEdits[k];
	e.heights = c->heights;
	e.ground = c->ground;
	e.craters = c->cratersDone;
	e.cratersGround = c->cratersGroundDone;
}

void GXWorldStream::earthRestore(Chunk *c)
{
	if (c->earthDone) return;
	c->earthDone = TRUE;
	if (m_earthEdits.empty()) return;
	ChunkKey k; k.cx = c->cx; k.cy = c->cy;
	std::map<ChunkKey, EarthEdit>::const_iterator it = m_earthEdits.find(k);
	if (it == m_earthEdits.end() || it->second.heights.size() != c->heights.size()) return;
	c->heights = it->second.heights;
	if (it->second.ground.size() == c->ground.size()) c->ground = it->second.ground;
	// (the craters already in the saved ground are not dug again; one fallen since is)
	if (c->cratersDone < it->second.craters) c->cratersDone = it->second.craters;
	if (c->cratersGroundDone < it->second.cratersGround) c->cratersGroundDone = it->second.cratersGround;
	wsLog("earthworks: chunk %d,%d streamed in again with its worked ground", c->cx, c->cy);
}

void GXWorldStream::terrainTreeFelled(Real x, Real y)
{
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const double ax = (double)m_winCx * chunkUnits + x, ay = (double)m_winCy * chunkUnits + y;
	if (earthFelledTree(ax, ay)) return;
	m_earthFelled[std::make_pair((Int)floor(ax / 20.0), (Int)floor(ay / 20.0))].push_back(std::make_pair(ax, ay));
}

/** A tree there (absolute) was pushed over by the earthworks: within 1.5 units of one recorded (the window's float of
a tree and its chunk's differ by a hair). */
Bool GXWorldStream::earthFelledTree(double ax, double ay) const
{
	if (m_earthFelled.empty()) return FALSE;
	const Int gx = (Int)floor(ax / 20.0), gy = (Int)floor(ay / 20.0);
	for (Int y = gy - 1; y <= gy + 1; ++y) {
		for (Int x = gx - 1; x <= gx + 1; ++x) {
			std::map<std::pair<Int, Int>, std::vector<std::pair<double, double> > >::const_iterator it = m_earthFelled.find(std::make_pair(x, y));
			if (it == m_earthFelled.end()) continue;
			for (size_t i = 0; i < it->second.size(); ++i) {
				const double dx = it->second[i].first - ax, dy = it->second[i].second - ay;
				if (dx * dx + dy * dy < 2.25) return TRUE;
			}
		}
	}
	return FALSE;
}

/** Every chunk of the window within `radius` of an absolute point is applied (its ground and buildings are in). */
Bool GXWorldStream::conquestGroundReady(double ax, double ay, Real radius) const
{
	const double chunkUnits = (double)m_n * MAP_XY_FACTOR;
	const Int cx0 = (Int)floor((ax - radius) / chunkUnits), cx1 = (Int)floor((ax + radius) / chunkUnits);
	const Int cy0 = (Int)floor((ay - radius) / chunkUnits), cy1 = (Int)floor((ay + radius) / chunkUnits);
	for (Int cy = cy0; cy <= cy1; ++cy) {
		for (Int cx = cx0; cx <= cx1; ++cx) {
			if (!inWindow(cx, cy)) continue;
			ChunkKey k; k.cx = cx; k.cy = cy;
			std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.find(k);
			if (it == m_chunks.end() || !it->second->applied) return FALSE;
		}
	}
	return TRUE;
}

/** The player's parked units within `radius` of an absolute point (remove: they are lost - a town fallen far away). */
Int GXWorldStream::conquestParkedNear(double ax, double ay, Real radius, Int playerIndex, Bool remove)
{
	Int n = 0;
	const double r2 = (double)radius * radius;
	for (size_t i = 0; i < m_parkedUnits.size();) {
		const ParkedUnit &u = m_parkedUnits[i];
		const double dx = u.ax - ax, dy = u.ay - ay;
		if (u.player != playerIndex || dx * dx + dy * dy > r2) { ++i; continue; }
		++n;
		if (!remove) { ++i; continue; }
		wsLog("conquest: parked %s lost with its town", u.tmpl.c_str());
		m_parkedUnits[i] = m_parkedUnits.back();
		m_parkedUnits.pop_back();
	}
	// the pocket's buildings there: a base defence fights as three; the town lost, they are lost with it
	for (size_t k = 0; k < m_pocket.size();) {
		const PocketEntry &e = m_pocket[k];
		Object *o = TheGameLogic != nullptr ? TheGameLogic->findObjectByID(e.id) : nullptr;
		const double dx = e.ax - ax, dy = e.ay - ay;
		if (o == nullptr || o->getControllingPlayer() == nullptr || o->getControllingPlayer()->getPlayerIndex() != playerIndex ||
				dx * dx + dy * dy > r2) { ++k; continue; }
		if (o->isKindOf(KINDOF_FS_BASE_DEFENSE)) n += 3;
		if (!remove) { ++k; continue; }
		wsLog("conquest: pocketed %s lost with its town", o->getTemplate()->getName().str());
		TheGameLogic->destroyObject(o);
		m_pocket[k] = m_pocket.back();
		m_pocket.pop_back();
	}
	return n;
}

/** The district map: a player's parked units, as it sees them. */
void GXWorldStream::conquestParked(Int playerIndex, std::vector<GXParkedView> &out) const
{
	out.clear();
	for (size_t i = 0; i < m_parkedUnits.size(); ++i) {
		const ParkedUnit &u = m_parkedUnits[i];
		if (u.player != playerIndex) continue;
		const ThingTemplate *tmpl = TheThingFactory != nullptr ? TheThingFactory->findTemplate(AsciiString(u.tmpl.c_str()), FALSE) : nullptr;
		GXParkedView v;
		v.index = (Int)i;
		v.ax = u.ax; v.ay = u.ay;
		v.hasGoal = u.hasGoal;
		v.gx = u.gx; v.gy = u.gy;
		v.selected = u.selected;
		v.infantry = tmpl != nullptr && tmpl->isKindOf(KINDOF_INFANTRY);
		v.structure = tmpl == nullptr || tmpl->isKindOf(KINDOF_STRUCTURE);
		v.speed = u.speed;
		{
			const Int cost = tmpl != nullptr ? tmpl->friend_getBuildCost() : 0;
			const Int s = cost / 250;
			v.strength = s < 1 ? 1 : s > 6 ? 6 : s;
		}
		out.push_back(v);
	}
}

/** The conquest put a unit on the map off the window (the enemy commander's armies, a site's reinforcements): parked,
made in the game when the window comes to it. */
void GXWorldStream::conquestAddParked(Int playerIndex, const char *tmpl, double ax, double ay, Bool hasGoal, double gx, double gy)
{
	const ThingTemplate *t = TheThingFactory != nullptr && tmpl != nullptr ? TheThingFactory->findTemplate(AsciiString(tmpl), FALSE) : nullptr;
	if (t == nullptr) return;
	ParkedUnit u;
	u.tmpl = tmpl;
	u.player = playerIndex;
	u.ax = ax; u.ay = ay;
	u.angle = hasGoal ? (Real)atan2(gy - ay, gx - ax) : 0.0f;
	u.health = 0.0f;			// whole
	u.maxHealth = 0.0f;
	u.veterancy = 0;
	u.selected = FALSE;
	u.vehicle = FALSE;
	u.zombie = -1;
	u.hasGoal = hasGoal;
	u.gx = gx; u.gy = gy;
	// its speed from its template's locomotor is not at hand: by its kind (the march's own default then)
	u.speed = 0.0f;
	m_parkedUnits.push_back(u);
}

/** A site's hospital: the parked units of a player round it get back a share of their full health. */
void GXWorldStream::conquestHealParked(Int playerIndex, double ax, double ay, Real radius, Real fraction)
{
	const double r2 = (double)radius * radius;
	for (size_t i = 0; i < m_parkedUnits.size(); ++i) {
		ParkedUnit &u = m_parkedUnits[i];
		if (u.player != playerIndex || u.health <= 0.0f || u.maxHealth <= 0.0f) continue;
		const double dx = u.ax - ax, dy = u.ay - ay;
		if (dx * dx + dy * dy > r2) continue;
		u.health += u.maxHealth * fraction;
		if (u.health >= u.maxHealth) u.health = 0.0f;		// whole again
	}
}

/** The district map's march: a parked unit moved on (or its goal set: a right click on the map). */
void GXWorldStream::conquestParkedMove(Int index, double ax, double ay, Bool hasGoal, double gx, double gy)
{
	if (index < 0 || index >= (Int)m_parkedUnits.size()) return;
	ParkedUnit &u = m_parkedUnits[(size_t)index];
	if (ax != u.ax || ay != u.ay) u.angle = (Real)atan2(ay - u.ay, ax - u.ax);
	u.ax = ax; u.ay = ay;
	u.hasGoal = hasGoal;
	u.gx = gx; u.gy = gy;
}

/** A unit in the game sent to an absolute point: an attack-move there, or past the window to its edge, kept as a far
goal (on after every shift; the conquest parks it there and marches it on across the map - edgePark). */
void GXWorldStream::conquestSendFar(Object *obj, double gx, double gy)
{
	if (obj == nullptr || obj->getAIUpdateInterface() == nullptr || TheTerrainLogic == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR, extent = m_window * chunkUnits;
	for (size_t f = 0; f < m_farGoals.size();) {		// an older far goal of its own goes
		if (m_farGoals[f].obj == obj->getID()) { m_farGoals[f] = m_farGoals.back(); m_farGoals.pop_back(); continue; }
		++f;
	}
	Coord3D goal;
	goal.x = (Real)(gx - (double)m_winCx * chunkUnits);
	goal.y = (Real)(gy - (double)m_winCy * chunkUnits);
	const Bool past = goal.x < 0.0f || goal.y < 0.0f || goal.x > extent || goal.y > extent;
	goal.x = goal.x < 0.0f ? 0.0f : goal.x > extent ? extent : goal.x;
	goal.y = goal.y < 0.0f ? 0.0f : goal.y > extent ? extent : goal.y;
	goal.z = TheTerrainLogic->getGroundHeight(goal.x, goal.y);
	obj->getAIUpdateInterface()->aiAttackMoveToPosition(&goal, NO_MAX_SHOTS_LIMIT, CMD_FROM_PLAYER);
	if (past) {
		FarGoal fg;
		fg.obj = obj->getID();
		fg.gx = gx;
		fg.gy = gy;
		fg.ix = (double)m_winCx * chunkUnits + goal.x;
		fg.iy = (double)m_winCy * chunkUnits + goal.y;
		m_farGoals.push_back(fg);
	}
}

/** Where the window's carriageways cross the circle `radius` round `mid`: the conquest's roadblocks. Asphalt first,
then cobbles and gravel; crossings within 60 degrees (seen from `mid`) of one already taken are skipped. */
Int GXWorldStream::conquestRoadExits(const Coord3D &mid, Real radius, Real *out, Int max) const
{
	struct Exit { Real x, y, heading, width, bearing; Int rank; };
	std::vector<Exit> found;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < mid.x - radius - 50.0f || ox > mid.x + radius + 50.0f ||
				oy + chunkUnits < mid.y - radius - 50.0f || oy > mid.y + radius + 50.0f) continue;
		for (size_t k = 0; k < c->lines.size(); ++k) {
			const ChunkLine &line = c->lines[k];
			if ((line.flags & ROAD_FLAG_BRIDGE) || line.points() < 2 || line.tmpl >= c->strings.size()) continue;
			const std::string &name = c->strings[line.tmpl];
			Int rank = -1;
			Real width = 30.0f;
			if (name == "TwoLaneDarkDotted" || name == "TwoLane") { rank = 0; width = 35.0f; }
			else if (name == "Cobblestone") rank = 1;
			else if (name == "GravelRoad" || name == "ConcreteOneLane") { rank = 2; width = 26.0f; }
			if (rank < 0) continue;
			for (Int p = 0; p + 1 < line.points(); ++p) {
				const Real x0 = ox + line.xyz[3 * p], y0 = oy + line.xyz[3 * p + 1];
				const Real x1 = ox + line.xyz[3 * p + 3], y1 = oy + line.xyz[3 * p + 4];
				const Real d0 = sqrtf((x0 - mid.x) * (x0 - mid.x) + (y0 - mid.y) * (y0 - mid.y));
				const Real d1 = sqrtf((x1 - mid.x) * (x1 - mid.x) + (y1 - mid.y) * (y1 - mid.y));
				if ((d0 < radius) == (d1 < radius) || fabsf(d1 - d0) < 1.0e-3f) continue;
				const Real t = (radius - d0) / (d1 - d0);
				Exit e;
				e.x = x0 + (x1 - x0) * t;
				e.y = y0 + (y1 - y0) * t;
				e.heading = atan2f(y1 - y0, x1 - x0);
				e.width = width;
				e.bearing = atan2f(e.y - mid.y, e.x - mid.x);
				e.rank = rank;
				found.push_back(e);
			}
		}
	}
	// ZeroHourEarth 24/11/2026 (the owner: a roadblock at every entrance of the main road): every crossing of an asphalt
	// road is an entrance of its own (only one where a road's pieces cross twice close together); the lesser roads only
	// when the town has no asphalt road at all, and then one a direction (60 degrees)
	std::stable_sort(found.begin(), found.end(), [](const Exit &a, const Exit &b) { return a.rank < b.rank; });
	const Int bestRank = found.empty() ? 0 : found.front().rank;
	Int n = 0;
	for (size_t i = 0; i < found.size() && n < max; ++i) {
		if (found[i].rank != bestRank) break;
		Bool taken = FALSE;
		for (Int j = 0; j < n && !taken; ++j) {
			const Real dx = found[i].x - out[4 * j], dy = found[i].y - out[4 * j + 1];
			if (dx * dx + dy * dy < 300.0f * 300.0f) taken = TRUE;		// the same entrance (a dual road, a chunk's seam)
			if (bestRank > 0) {
				Real d = fabsf(found[i].bearing - atan2f(out[4 * j + 1] - mid.y, out[4 * j] - mid.x));
				if (d > 3.14159265f) d = 6.2831853f - d;
				if (d < 1.047f) taken = TRUE;		// 60 degrees
			}
		}
		if (taken) continue;
		out[4 * n + 0] = found[i].x;
		out[4 * n + 1] = found[i].y;
		out[4 * n + 2] = found[i].heading;
		out[4 * n + 3] = found[i].width;
		++n;
	}
	return n;
}

/** THE FRONTLINE: the whole window is in - every chunk's ground and objects, the pathfinder and the water current. */
Bool GXWorldStream::frontSettled() const
{
	if (m_pathsDirty || m_waterDirty || !m_createQueue.empty()) return FALSE;
	Int ready = 0;
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Chunk *c = it->second;
		if (inWindow(c->cx, c->cy) && c->applied && c->populated) ++ready;
	}
	return ready >= m_window * m_window;
}

/** THE FRONTLINE's EARTHWORKS (28/11/2026, the owner: "shape the ground too"): a compound's pad levelled to its mean
height and laid with packed dirt, the ground easing back to its own over `blend` units round it; an earth berm `berm`
units high just outside it (its fence's line), open at the gates (front and back middles, `gate` half wide). The pad is
the rectangle `halfF` x `halfR` round `mid`, forward along (fx, fy). The chunks under it are written again; the drawn
terrain, the water and the pathfinder follow (as a crater's). Window units. */
Int GXWorldStream::groundClassOf(const char *name) const
{
	if (name == nullptr) return -1;
	for (size_t i = 0; i < m_groundClasses.size(); ++i) {
		if (m_groundClasses[i] == name && i < m_classToTexture.size() && m_classToTexture[i] >= 0) return (Int)i;
	}
	return -1;
}

/** THE FRONTLINE's supply tracks (28/11/2026, the owner: "a worn supply road from base to base"): the polyline's ground
laid with `cls`, `width` wide, its edges ragged (a cell's chance falls off over the last third). Heights stay. */
void GXWorldStream::frontTrack(const std::vector<Real> &xy, Real width, const char *cls)
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	const Int g = groundClassOf(cls);
	if (map == nullptr || g < 0 || xy.size() < 4) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real half = width * 0.5f;
	Real x0 = 1.0e9f, y0 = 1.0e9f, x1 = -1.0e9f, y1 = -1.0e9f;
	for (size_t k = 0; k + 1 < xy.size(); k += 2) {
		x0 = xy[k] < x0 ? xy[k] : x0; x1 = xy[k] > x1 ? xy[k] : x1;
		y0 = xy[k + 1] < y0 ? xy[k + 1] : y0; y1 = xy[k + 1] > y1 ? xy[k + 1] : y1;
	}
	Int written = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < x0 - half || ox > x1 + half || oy + chunkUnits < y0 - half || oy > y1 + half) continue;
		const Int n = c->n;
		if (c->ground.size() < (size_t)n * n) continue;
		Bool touched = FALSE;
		for (Int j = 0; j < n; ++j) {
			for (Int i = 0; i < n; ++i) {
				const Real px = ox + i * MAP_XY_FACTOR, py = oy + j * MAP_XY_FACTOR;
				Real best = 1.0e9f;
				for (size_t k = 0; k + 3 < xy.size(); k += 2) {
					const Real ax = xy[k], ay = xy[k + 1], ex = xy[k + 2] - ax, ey = xy[k + 3] - ay;
					const Real l2 = ex * ex + ey * ey;
					Real t = l2 > 1.0e-3f ? ((px - ax) * ex + (py - ay) * ey) / l2 : 0.0f;
					t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
					const Real dx = ax + ex * t - px, dy = ay + ey * t - py, d = dx * dx + dy * dy;
					best = d < best ? d : best;
				}
				const Real d = sqrtf(best);
				if (d > half) continue;
				// the edge: ragged (a hash of the cell against how far out it is)
				const UnsignedInt h = (UnsignedInt)((c->cx * n + i) * 73856093) ^ (UnsignedInt)((c->cy * n + j) * 19349663);
				if (d > half * 0.66f && (Real)(h % 1000) / 1000.0f < (d - half * 0.66f) / (half * 0.34f)) continue;
				c->ground[(size_t)j * n + i] = (UnsignedByte)g;
				touched = TRUE;
			}
		}
		if (!touched) continue;
		applyTerrain(c, map);
		++written;
	}
	if (written > 0) terrainChanged(FALSE);
}

/** THE FRONTLINE's roads in a base (28/11/2026, the owner: the campaign's concrete apron with its lanes): a line of the
chunk under the polyline's middle (its points relative to that chunk, past its edges where it runs on), drawn by the
road builder with the town's own. Window units. */
void GXWorldStream::frontRoad(const std::vector<Real> &xy, const char *tmpl)
{
	if (xy.size() < 4 || tmpl == nullptr || TheTerrainLogic == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const size_t midPt = (xy.size() / 2) & ~(size_t)1;
	ChunkKey key;
	key.cx = m_winCx + REAL_TO_INT_FLOOR(xy[midPt] / chunkUnits);
	key.cy = m_winCy + REAL_TO_INT_FLOOR(xy[midPt + 1] / chunkUnits);
	std::map<ChunkKey, Chunk *>::iterator it = m_chunks.find(key);
	if (it == m_chunks.end() || !it->second->applied) return;
	Chunk *c = it->second;
	const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
	unsigned short index = 0;
	for (; index < c->strings.size(); ++index) if (c->strings[index] == tmpl) break;
	if (index == c->strings.size()) c->strings.push_back(tmpl);
	ChunkLine line;
	line.tmpl = index;
	line.flags = 0;
	for (size_t k = 0; k + 1 < xy.size(); k += 2) {
		line.xyz.push_back(xy[k] - ox);
		line.xyz.push_back(xy[k + 1] - oy);
		line.xyz.push_back(TheTerrainLogic->getGroundHeight(xy[k], xy[k + 1]));
	}
	c->lines.push_back(line);
	if (!m_roadsDirty) m_roadDue = wsNow();
	m_roadsDirty = TRUE;
}

/// a smooth value noise (0..1) over window units, in blobs `scale` across - the earthworks' wandering outline
static Real earthNoise(Real x, Real y, Real scale, Int salt)
{
	auto hash = [salt](long long a, long long b) -> Real {
		unsigned long long h = (unsigned long long)(a * 92837111LL + b * 689287499LL + salt * 283923481LL) * 0x9E3779B97F4A7C15ULL;
		h ^= h >> 31;
		return (Real)((h >> 13) & 0xFFFF) / 65536.0f;
	};
	const double u = x / scale, v = y / scale;
	const long long ix = (long long)floor(u), iy = (long long)floor(v);
	Real fx = (Real)(u - (double)ix), fy = (Real)(v - (double)iy);
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	const Real a = hash(ix, iy), b = hash(ix + 1, iy), c = hash(ix, iy + 1), d = hash(ix + 1, iy + 1);
	return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

void GXWorldStream::frontEarthwork(const Coord3D &mid, Real fx, Real fy, Real halfF, Real halfR, Real berm, Real gate,
	const char *padClass, const std::vector<Real> &lots, const char *lotClass, Real rough)
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr || m_n <= 0) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real rx = fy, ry = -fx;		// across
	// (28/11/2026, the owner's screenshots - "a cake": the berm hugged the pad, so the pad stood on a wall, and the dark
	// dirt was a drawn rectangle. Now the berm stands off it, lower, uneven, with breaks; the pad's outline rounded and
	// wandering, its ground ragged into the field's)
	const Real blend = 200.0f, bermAt = 96.0f + rough * 0.5f, bermHalf = 44.0f;
	const Real corner = (halfF < halfR ? halfF : halfR) * 0.35f;
	const Real reach = sqrtf(halfF * halfF + halfR * halfR) + blend + rough + 120.0f;
	Int dirt = groundClassOf(padClass);
	if (dirt < 0) dirt = groundClassOf("DirtMediumType1");
	const Int lotGround = groundClassOf(lotClass);
	// the pad's height: the mean of its ground
	Real sum = 0.0f;
	Int count = 0;
	for (Real u = -halfF; u <= halfF; u += 40.0f) {
		for (Real v = -halfR; v <= halfR; v += 40.0f) {
			sum += TheTerrainLogic->getGroundHeight(mid.x + fx * u + rx * v, mid.y + fy * u + ry * v);
			++count;
		}
	}
	const Real level = count > 0 ? sum / (Real)count : mid.z;
	Int written = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < mid.x - reach || ox > mid.x + reach || oy + chunkUnits < mid.y - reach || oy > mid.y + reach) continue;
		const Int n = c->n;
		if (c->heights.size() < (size_t)n * n) continue;
		const Bool hasGround = c->ground.size() >= (size_t)n * n;
		Bool touched = FALSE;
		for (Int j = 0; j < n; ++j) {
			for (Int i = 0; i < n; ++i) {
				const Real wx = ox + i * MAP_XY_FACTOR, wy = oy + j * MAP_XY_FACTOR;
				const Real px = wx - mid.x, py = wy - mid.y;
				const Real u = px * fx + py * fy, v = px * rx + py * ry;
				const Real du = fabsf(u) - halfF, dv = fabsf(v) - halfR;
				// a rounded rectangle's distance (< 0 inside), its outline wandering by `rough`
				const Real qu = du + corner, qv = dv + corner;
				const Real ou = qu > 0.0f ? qu : 0.0f, ov = qv > 0.0f ? qv : 0.0f;
				const Real inner = (qu > qv ? qu : qv) < 0.0f ? (qu > qv ? qu : qv) : 0.0f;
				const Real wander = rough > 0.0f ? (earthNoise(wx, wy, 260.0f, 7) - 0.5f) * 2.0f * rough : 0.0f;
				const Real outside = sqrtf(ou * ou + ov * ov) + inner - corner - wander;
				if (outside >= blend + bermAt) continue;
				Real &z = c->heights[(size_t)j * n + i];
				const Real z0 = z;
				if (outside <= 0.0f) {
					z = level;
				} else if (outside < blend) {
					Real t = outside / blend;
					t = t * t * (3.0f - 2.0f * t);
					z = level + (z - level) * t;
				}
				// the berm off the pad, uneven (its height from a third to all of it) and broken here and there; the gates
				// (front and back middles) open
				const Bool atGate = du > dv && fabsf(v) < gate;
				if (berm > 0.0f && !atGate && fabsf(outside - bermAt) < bermHalf) {
					const Real lump = earthNoise(wx, wy, 150.0f, 11);
					if (lump > 0.22f) {
						const Real s = cosf((outside - bermAt) / bermHalf * 1.5707963f);
						z += berm * (0.35f + 0.65f * lump) * s * s;
					}
				}
				if (z != z0) touched = TRUE;
				// the pad's ground, ragged into the field's over its last 40 units (a cell's chance against how far out)
				if (hasGround && dirt >= 0 && outside < 24.0f) {
					if (outside > -16.0f) {
						const UnsignedInt h = (UnsignedInt)((c->cx * n + i) * 73856093) ^ (UnsignedInt)((c->cy * n + j) * 19349663);
						if ((Real)(h % 1000) / 1000.0f < (outside + 16.0f) / 40.0f) continue;
					}
					UnsignedByte cls = (UnsignedByte)dirt;
					// a building's lot (its own darker ground, a little wider than it)
					if (lotGround >= 0 && outside <= 0.0f) {
						for (size_t k = 0; k + 3 < lots.size(); k += 4) {
							if (fabsf(u - lots[k]) <= lots[k + 2] + 12.0f && fabsf(v - lots[k + 1]) <= lots[k + 3] + 12.0f) {
								cls = (UnsignedByte)lotGround;
								break;
							}
						}
					}
					c->ground[(size_t)j * n + i] = cls;
				}
				touched = TRUE;
			}
		}
		if (!touched) continue;
		applyTerrain(c, map);
		++written;
		if (TheAI != nullptr && TheAI->pathfinder() != nullptr) {
			IRegion2D cells;
			cells.lo.x = (c->cx - m_winCx) * m_n; cells.hi.x = cells.lo.x + m_n - 1;
			cells.lo.y = (c->cy - m_winCy) * m_n; cells.hi.y = cells.lo.y + m_n - 1;
			TheAI->pathfinder()->invalidateTerrainCache(&cells);
		}
	}
	if (written == 0) return;
	m_waterDirty = TRUE;
	m_waterFull = TRUE;
	m_waterShiftOnly = FALSE;
	map->recomputeSampleRange();
	terrainChanged(FALSE);
	if (!m_pathsDirty) m_pathsDue = wsNow();
	m_pathsDirty = TRUE;
	m_pathsFull = TRUE;
	if (!m_roadsDirty) m_roadDue = wsNow();
	m_roadsDirty = TRUE;
}

/** THE FRONTLINE: what stands within `radius` of c (window units), from the chunks' own data: every tree, building and
prop 1, every road piece passing 4, any water (a brook too) 100. 0: an open field. */
Int GXWorldStream::frontClutter(const Coord3D &c, Real radius) const
{
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Int cx0 = REAL_TO_INT_FLOOR((c.x - radius) / chunkUnits), cx1 = REAL_TO_INT_FLOOR((c.x + radius) / chunkUnits);
	const Int cy0 = REAL_TO_INT_FLOOR((c.y - radius) / chunkUnits), cy1 = REAL_TO_INT_FLOOR((c.y + radius) / chunkUnits);
	const Real r2 = radius * radius;
	Int clutter = 0;
	for (Int cy = cy0; cy <= cy1; ++cy) {
		for (Int cx = cx0; cx <= cx1; ++cx) {
			ChunkKey key;
			key.cx = m_winCx + cx;
			key.cy = m_winCy + cy;
			std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.find(key);
			if (it == m_chunks.end() || !it->second->applied) continue;
			const Chunk *ch = it->second;
			const Real ox = cx * chunkUnits, oy = cy * chunkUnits;
			for (size_t k = 0; k < ch->objects.size(); ++k) {
				const ChunkObject &o = ch->objects[k];
				if (o.flags & OBJECT_FLAG_DESTROYED) continue;
				const Real dx = ox + o.x - c.x, dy = oy + o.y - c.y;
				if (dx * dx + dy * dy <= r2) ++clutter;
			}
			for (size_t k = 0; k < ch->water.size(); ++k) {
				const ChunkWater &w = ch->water[k];
				const Real nx = c.x < ox + w.x0 ? ox + w.x0 : c.x > ox + w.x1 ? ox + w.x1 : c.x;
				const Real ny = c.y < oy + w.y0 ? oy + w.y0 : c.y > oy + w.y1 ? oy + w.y1 : c.y;
				if ((nx - c.x) * (nx - c.x) + (ny - c.y) * (ny - c.y) <= r2) clutter += 100;
			}
			for (size_t k = 0; k < ch->lines.size(); ++k) {
				const ChunkLine &line = ch->lines[k];
				for (Int p = 0; p + 1 < line.points(); ++p) {
					const Real ax = ox + line.xyz[3 * p], ay = oy + line.xyz[3 * p + 1];
					const Real bx = ox + line.xyz[3 * p + 3], by = oy + line.xyz[3 * p + 4];
					const Real ex = bx - ax, ey = by - ay, l2 = ex * ex + ey * ey;
					Real t = l2 > 1.0e-3f ? ((c.x - ax) * ex + (c.y - ay) * ey) / l2 : 0.0f;
					t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
					const Real qx = ax + ex * t - c.x, qy = ay + ey * t - c.y;
					if (qx * qx + qy * qy <= r2) { clutter += 4; break; }
				}
			}
		}
	}
	return clutter;
}

/** THE FRONTLINE: where the roads (carriageways, not bridges) cross the segment a-b (window units): x, y, the road's
heading and a rank (0 asphalt, 1 cobbles, 2 gravel), four floats each, along a-b; at most `max`, one within 60 units. */
Int GXWorldStream::frontRoadsAcross(const Coord3D &a, const Coord3D &b, Real *out, Int max) const
{
	struct Cross { Real t, x, y, heading, rank; };
	std::vector<Cross> found;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real minX = (a.x < b.x ? a.x : b.x) - 10.0f, maxX = (a.x > b.x ? a.x : b.x) + 10.0f;
	const Real minY = (a.y < b.y ? a.y : b.y) - 10.0f, maxY = (a.y > b.y ? a.y : b.y) + 10.0f;
	const Real ex = b.x - a.x, ey = b.y - a.y;
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < minX || ox > maxX || oy + chunkUnits < minY || oy > maxY) continue;
		for (size_t k = 0; k < c->lines.size(); ++k) {
			const ChunkLine &line = c->lines[k];
			if ((line.flags & ROAD_FLAG_BRIDGE) || line.points() < 2 || line.tmpl >= c->strings.size()) continue;
			const std::string &name = c->strings[line.tmpl];
			Real rank = -1.0f;
			if (name == "TwoLaneDarkDotted" || name == "TwoLane") rank = 0.0f;
			else if (name == "Cobblestone") rank = 1.0f;
			else if (name == "GravelRoad" || name == "ConcreteOneLane") rank = 2.0f;
			if (rank < 0.0f) continue;
			for (Int p = 0; p + 1 < line.points(); ++p) {
				const Real x0 = ox + line.xyz[3 * p], y0 = oy + line.xyz[3 * p + 1];
				const Real dx = line.xyz[3 * p + 3] - line.xyz[3 * p], dy = line.xyz[3 * p + 4] - line.xyz[3 * p + 1];
				const Real den = ex * dy - ey * dx;
				if (fabsf(den) < 1.0e-4f) continue;
				const Real t = ((x0 - a.x) * dy - (y0 - a.y) * dx) / den;		// along a-b
				const Real u = ((x0 - a.x) * ey - (y0 - a.y) * ex) / den;		// along the road's piece
				if (t < 0.0f || t > 1.0f || u < 0.0f || u > 1.0f) continue;
				Cross cr;
				cr.t = t;
				cr.x = a.x + ex * t;
				cr.y = a.y + ey * t;
				cr.heading = atan2f(dy, dx);
				cr.rank = rank;
				found.push_back(cr);
			}
		}
	}
	std::sort(found.begin(), found.end(), [](const Cross &p, const Cross &q) { return p.t < q.t; });
	Int n = 0;
	for (size_t i = 0; i < found.size() && n < max; ++i) {
		if (n > 0) {
			const Real dx = found[i].x - out[4 * (n - 1)], dy = found[i].y - out[4 * (n - 1) + 1];
			if (dx * dx + dy * dy < 60.0f * 60.0f) {
				if (found[i].rank < out[4 * (n - 1) + 3]) {		// the better road of two together
					out[4 * (n - 1) + 2] = found[i].heading;
					out[4 * (n - 1) + 3] = found[i].rank;
				}
				continue;
			}
		}
		out[4 * n + 0] = found[i].x;
		out[4 * n + 1] = found[i].y;
		out[4 * n + 2] = found[i].heading;
		out[4 * n + 3] = found[i].rank;
		++n;
	}
	return n;
}

/** The zombie run's nuke has a price (kNukePrice, unless GXWorldSettings::nukeFree): paid as it is fired, refused
without the money. Every other special power, and every power outside the run, fires as always. */
Bool GXWorldStream::nukeGate(Object *owner, const SpecialPowerTemplate *power)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_zActive || self->m_settings.nukeFree || owner == nullptr || power == nullptr) return TRUE;
	if (power->getSpecialPowerType() != SPECIAL_NEUTRON_MISSILE) return TRUE;
	Player *player = owner->getControllingPlayer();
	Money *money = player != nullptr ? player->getMoney() : nullptr;
	if (money == nullptr) return TRUE;
	UnicodeString text;
	if ((Int)money->countMoney() < kNukePrice) {
		text.format(L"The nuke costs $%d - you have $%d", kNukePrice, (Int)money->countMoney());
		self->zombieNotice(text, 4);
		return FALSE;
	}
	money->withdraw((UnsignedInt)kNukePrice);
	text.format(L"NUKE LAUNCHED  (-$%d)", kNukePrice);
	self->zombieNotice(text, 4);
	wsLog("zombie run: nuke bought for %d", kNukePrice);
	return TRUE;
}

void GXWorldStream::zombieEnd()
{
	m_zActive = FALSE;
	g_gxSpecialPowerGate = nullptr;
	m_zombies.clear();
	m_zByObject.clear();
	m_houses.clear();
	for (size_t i = 0; i < m_hudLines.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_hudLines[i]);
	}
	m_hudLines.clear();
}

// ------------------------------------------------------------------------------------------------ traffic
// GeneralsX @feature ZeroHourEarth 20/11/2026 TRAFFIC. Civilian cars (the game's own, with their AI and car
// locomotors) drive the window's roads round the camera: born on a road out of sight 300 - 900 m away, on the
// right-hand lane, following the road's points; near a road's end the next road that starts there is appended to their
// path (a turn at the junction, a U-turn at a dead end). Too far behind, stuck out of sight or outside the window,
// they go - traffic is never parked. A shift lays every car again on the road nearest it.
// (a type twice is twice as common)
static const char *const kTrafficTypes[] = { "CarSedan01", "CarSedan01", "CarCompact", "CarCompact", "CarEuroVan1",
	"CarEuroVan2", "CarBug1", "CarBug2", "CarBug3", "CarSwatchEuro", "CarSwatchEuro", "CarLuxury01", "CarLuxury02",
	"CarLuxury03", "CarLuxury04", "CarSport01", "CarSport02", "CarSUV01", "CarSUV01", "TruckWork", "CarCamaro",
	"CarTaxiCab01", "PoliceCar", "BigRig", "CarEuroPoliceVan", "CarAmbulance", "TourBus", "TruckWork2", "Scooter",
	"Scooter" };
static const char *const kWalkTypes[] = { "GenericMale01", "GenericMale01", "GenericMale02", "GenericMale02",
	"GenericFemale01", "GenericFemale01", "GenericFemale02", "GenericFemale02", "MogadishuMaleCivilian01",
	"MogadishuFemaleCivilian01", "AmericanFarmer01", "HomelessGuy" };

static long long trafficKey(Real x, Real y)
{
	const long long gx = (long long)floorf(x / 32.0f), gy = (long long)floorf(y / 32.0f);
	return (gx << 32) ^ (gy & 0xFFFFFFFFLL);
}

/** The drivable roads of the chunks round the camera, in window units, and their ends by grid square. */
void GXWorldStream::trafficRoads()
{
	m_tRoadsDirty = FALSE;
	m_tRoadsFrame = TheGameLogic->getFrame();
	m_tRoads.clear();
	m_tEnds[0].clear();
	m_tEnds[1].clear();
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	m_tRoadsX = focus.x;
	m_tRoadsY = focus.y;
	const Real chunkUnits = m_n * MAP_XY_FACTOR, reach = kTrafficReach + chunkUnits;
	// ZeroHourEarth 23/11/2026: walkers only among the houses (the owner: they strolled across the fields on the
	// paths between villages). The squares of kHouseCell units that hold a building; a walkable line is kept only in
	// its runs of points with a building in their square or a square next to it (50 - 100 m).
	const Real kHouseCell = 200.0f;
	std::set<long long> houses;
	auto cellKey = [&](Real x, Real y) { return ((long long)floorf(x / kHouseCell) << 32) ^ ((long long)floorf(y / kHouseCell) & 0xFFFFFFFFLL); };
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < focus.x - reach || ox > focus.x + reach || oy + chunkUnits < focus.y - reach || oy > focus.y + reach) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			if (c->objects[i].kind == KIND_BUILDING) houses.insert(cellKey(ox + c->objects[i].x, oy + c->objects[i].y));
		}
	}
	auto amongHouses = [&](Real x, Real y) {
		const long long gx = (long long)floorf(x / kHouseCell), gy = (long long)floorf(y / kHouseCell);
		for (long long ix = gx - 1; ix <= gx + 1; ++ix)
			for (long long iy = gy - 1; iy <= gy + 1; ++iy)
				if (houses.count((ix << 32) ^ (iy & 0xFFFFFFFFLL))) return true;
		return false;
	};
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < focus.x - reach || ox > focus.x + reach || oy + chunkUnits < focus.y - reach || oy > focus.y + reach) continue;
		for (size_t k = 0; k < c->lines.size(); ++k) {
			const ChunkLine &line = c->lines[k];
			if ((line.flags & ROAD_FLAG_BRIDGE) || line.points() < 2 || line.tmpl >= c->strings.size()) continue;
			const std::string &name = c->strings[line.tmpl];
			// cars: the carriageways; walkers: footways and paths along their middle, streets along their edge
			Real lane = -1.0f, walkLane = -1.0f;
			if (name == "TwoLaneDarkDotted") lane = 8.0f;
			else if (name == "TwoLane") { lane = 6.0f; walkLane = 13.0f; }
			else if (name == "Cobblestone") { lane = 5.0f; walkLane = 11.0f; }
			else if (name == "ConcreteOneLane") { lane = 3.0f; walkLane = 9.0f; }
			else if (name == "GravelRoad") { lane = 3.5f; walkLane = 1.0f; }
			else if (name.compare(0, 8, "Sidewalk") == 0) walkLane = 1.5f;
			else if (name == "DirtPath1" || name == "DirtRoad2") walkLane = 0.5f;
			if (lane < 0.0f && walkLane < 0.0f) continue;
			TrafficRoad road;
			std::vector<char> burnt;
			for (Int p = 0; p < line.points(); ++p) {
				road.x.push_back(ox + line.xyz[3 * p]);
				road.y.push_back(oy + line.xyz[3 * p + 1]);
				burnt.push_back(!m_craters.empty() && insideBlastZone(c->cx * (double)chunkUnits + line.xyz[3 * p],
					c->cy * (double)chunkUnits + line.xyz[3 * p + 1]) ? 1 : 0);
			}
			for (Int kind = 0; kind < 2; ++kind) {
				road.walk = kind == 1;
				road.lane = road.walk ? walkLane : lane;
				if (road.lane < 0.0f) continue;
				// the line's runs that are kept, each a line of its own: out of the blast zones (03/12/2026, the owner: nobody
				// born or driving where the nuke fell - a run ending at one is a dead end, turned back from), a walker's among the
				// houses too (23/11/2026)
				TrafficRoad run;
				run.walk = road.walk;
				run.lane = road.lane;
				const size_t np = road.x.size();
				for (size_t p = 0; p <= np; ++p) {
					if (p < np && !burnt[p] && (!road.walk || amongHouses(road.x[p], road.y[p]))) {
						run.x.push_back(road.x[p]);
						run.y.push_back(road.y[p]);
						continue;
					}
					if (run.x.size() >= 2) {
						const Int index = (Int)m_tRoads.size();
						m_tEnds[kind][trafficKey(run.x.front(), run.y.front())].push_back(index);
						m_tEnds[kind][trafficKey(run.x.back(), run.y.back())].push_back(index);
						m_tRoads.push_back(run);
					}
					run.x.clear();
					run.y.clear();
				}
			}
		}
	}
}

/** The waypoints along `road` from point `from` going `dir` to its end, each moved onto the right-hand lane. */
void GXWorldStream::trafficRoute(const TrafficRoad &road, Int from, Int dir, Real lane, std::vector<Coord3D> &out) const
{
	const Int n = (Int)road.x.size();
	for (Int k = from; k >= 0 && k < n && (Int)out.size() < 96; k += dir) {
		// the way here: from the point before to the point after (the ends: their one segment)
		const Int a = (k - dir >= 0 && k - dir < n) ? k - dir : k, b = (k + dir >= 0 && k + dir < n) ? k + dir : k;
		Real dx = road.x[b] - road.x[a], dy = road.y[b] - road.y[a];
		const Real len = sqrtf(dx * dx + dy * dy);
		if (len < 1.0e-3f) continue;
		dx /= len; dy /= len;
		Coord3D p;
		p.x = road.x[k] + dy * lane;		// the right of the way (dx, dy) is (dy, -dx)
		p.y = road.y[k] - dx * lane;
		p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
		out.push_back(p);
	}
}

Bool GXWorldStream::trafficSpawn(const Coord3D &focus, Bool walk)
{
	if (m_tRoads.empty()) return FALSE;
	Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
	if (civ == nullptr) civ = ThePlayerList->getNeutralPlayer();
	if (civ == nullptr) return FALSE;
	const Real nearest = walk ? kWalkSpawnMin : kTrafficSpawnMin, farthest = walk ? kWalkSpawnMax : kTrafficSpawnMax;
	for (Int attempt = 0; attempt < 60; ++attempt) {
		const Int r = (Int)(trafficRand() % (UnsignedInt)m_tRoads.size());
		const TrafficRoad &road = m_tRoads[(size_t)r];
		if (road.walk != walk) continue;
		const Int n = (Int)road.x.size();
		const Int at = (Int)(trafficRand() % (UnsignedInt)n);
		const Real dx = road.x[at] - focus.x, dy = road.y[at] - focus.y;
		const Real d = sqrtf(dx * dx + dy * dy);
		if (d < nearest || d > farthest) continue;
		Int dir = (trafficRand() & 1) ? 1 : -1;
		if (at + dir < 0 || at + dir >= n) dir = -dir;
		if (at + dir < 0 || at + dir >= n) continue;
		// a walker keeps to his own line across the footway (not all in a file)
		const Real lane = walk ? road.lane + ((Real)(trafficRand() % 100u) / 100.0f - 0.5f) * 3.0f : road.lane;
		std::vector<Coord3D> start;
		trafficRoute(road, at, dir, lane, start);
		if (start.size() < 2) continue;
		// out of sight: born where the camera does not look
		ICoord2D screen;
		if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&start[0], &screen) == View::WTS_INSIDE_FRUSTUM) continue;
		// a type this build can move
		const char *name = walk ? kWalkTypes[trafficRand() % (UnsignedInt)(sizeof(kWalkTypes) / sizeof(kWalkTypes[0]))] :
			kTrafficTypes[trafficRand() % (UnsignedInt)(sizeof(kTrafficTypes) / sizeof(kTrafficTypes[0]))];
		if (m_tBadTemplates.count(name)) continue;
		const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(name), FALSE);
		if (tmpl == nullptr) { m_tBadTemplates.insert(name); continue; }
		Object *obj = TheThingFactory->newObject(tmpl, civ->getDefaultTeam());
		if (obj == nullptr) continue;
		if (obj->getAIUpdateInterface() == nullptr) {
			m_tBadTemplates.insert(name);
			TheGameLogic->destroyObject(obj);
			continue;
		}
		obj->setPosition(&start[0]);
		obj->setOrientation(atan2f(start[1].y - start[0].y, start[1].x - start[0].x));
		civ->getDefaultTeam()->setActive();
		std::vector<Coord3D> path(start.begin() + 1, start.end());
		obj->getAIUpdateInterface()->aiFollowPath(&path, nullptr, CMD_FROM_AI);
		TrafficCar car;
		car.obj = obj->getID();
		car.walk = walk;
		car.lane = lane - road.lane;		// a walker's own offset from the line's lane
		car.road = r;
		car.dir = dir;
		car.endX = dir > 0 ? road.x.back() : road.x.front();
		car.endY = dir > 0 ? road.y.back() : road.y.front();
		car.fromX = dir > 0 ? road.x.front() : road.x.back();
		car.fromY = dir > 0 ? road.y.front() : road.y.back();
		car.lastPos = start[0];
		car.lastMoveFrame = TheGameLogic->getFrame();
		m_tCars.push_back(car);
		return TRUE;
	}
	return FALSE;
}

/** The road that goes on from where the car's waypoints end, appended to its path (a dead end: back the same road). */
Bool GXWorldStream::trafficContinue(TrafficCar &car)
{
	Object *obj = TheGameLogic->findObjectByID(car.obj);
	if (obj == nullptr || obj->getAIUpdateInterface() == nullptr) return FALSE;
	struct Next { Int road, from, dir; };
	std::vector<Next> next;
	Next back = { -1, 0, 0 };		// the road it came along, the other way (for a dead end)
	// (not `near`: a Windows macro)
	auto joins = [](Real ax, Real ay, Real bx, Real by) { return fabsf(ax - bx) < kTrafficJoin && fabsf(ay - by) < kTrafficJoin; };
	const long long gx = (long long)floorf(car.endX / 32.0f), gy = (long long)floorf(car.endY / 32.0f);
	for (long long ix = gx - 1; ix <= gx + 1; ++ix) {
		for (long long iy = gy - 1; iy <= gy + 1; ++iy) {
			const std::unordered_map<long long, std::vector<Int> > &ends = m_tEnds[car.walk ? 1 : 0];
			std::unordered_map<long long, std::vector<Int> >::const_iterator it = ends.find((ix << 32) ^ (iy & 0xFFFFFFFFLL));
			if (it == ends.end()) continue;
			for (size_t k = 0; k < it->second.size(); ++k) {
				const Int r = it->second[k];
				const TrafficRoad &road = m_tRoads[(size_t)r];
				const Int n = (Int)road.x.size();
				Bool dup = back.road == r;
				for (size_t q = 0; q < next.size(); ++q) dup = dup || next[q].road == r;
				if (dup) continue;
				Next nx = { r, 0, 0 };
				if (joins(road.x.front(), road.y.front(), car.endX, car.endY)) { nx.from = 1; nx.dir = 1; }
				else if (joins(road.x.back(), road.y.back(), car.endX, car.endY)) { nx.from = n - 2; nx.dir = -1; }
				else continue;
				// the road it is on (known by its two ends): only for turning round
				const Bool same = nx.dir > 0 ? joins(road.x.back(), road.y.back(), car.fromX, car.fromY) :
					joins(road.x.front(), road.y.front(), car.fromX, car.fromY);
				if (same) back = nx;
				else next.push_back(nx);
			}
		}
	}
	Next pick;
	if (!next.empty()) {
		pick = next[trafficRand() % (UnsignedInt)next.size()];
	} else if (back.road >= 0) {
		pick = back;		// a dead end (or the edge of the roads known): turn round
	} else {
		return FALSE;
	}
	const TrafficRoad &road = m_tRoads[(size_t)pick.road];
	std::vector<Coord3D> more;
	trafficRoute(road, pick.from, pick.dir, road.lane + car.lane, more);
	if (more.empty()) return FALSE;
	AIUpdateInterface *ai = obj->getAIUpdateInterface();
	if (ai->isIdle()) {
		ai->aiFollowPath(&more, nullptr, CMD_FROM_AI);
	} else {
		for (size_t k = 0; k < more.size(); ++k) ai->aiFollowPathAppend(&more[k], CMD_FROM_AI);
	}
	car.road = pick.road;
	car.dir = pick.dir;
	car.endX = pick.dir > 0 ? road.x.back() : road.x.front();
	car.endY = pick.dir > 0 ? road.y.back() : road.y.front();
	car.fromX = pick.dir > 0 ? road.x.front() : road.x.back();
	car.fromY = pick.dir > 0 ? road.y.front() : road.y.back();
	return TRUE;
}

void GXWorldStream::trafficUpdate()
{
	// the zombie run has no traffic: no civilian cars, and no walkers - they were civilians the player's units leave
	// alone, which read as zombies that could not be killed
	if (!m_settings.traffic || !m_settings.roads || m_settings.zombies()) {
		if (!m_tCars.empty()) trafficClear(TRUE);
		return;
	}
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame < m_tNextFrame) return;
	m_tNextFrame = frame + kTrafficEvery;
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	// the camera went on: the roads round where it is now (they are gathered within kTrafficReach and a chunk)
	const Real moved = fabsf(focus.x - m_tRoadsX) + fabsf(focus.y - m_tRoadsY);
	if (moved > 2.0f * m_n * MAP_XY_FACTOR) m_tRoadsDirty = TRUE;
	if (m_tRoadsDirty && frame - m_tRoadsFrame >= LOGICFRAMES_PER_SECOND / 2) trafficRoads();
	const Real extent = m_window * m_n * MAP_XY_FACTOR;
	for (size_t i = 0; i < m_tCars.size();) {
		TrafficCar &car = m_tCars[i];
		Object *obj = TheGameLogic->findObjectByID(car.obj);
		if (obj == nullptr || obj->isEffectivelyDead()) {		// crushed, shot, blown up: it stays as the game leaves it
			m_tCars[i] = m_tCars.back();
			m_tCars.pop_back();
			continue;
		}
		const Coord3D p = *obj->getPosition();
		const Real fx = p.x - focus.x, fy = p.y - focus.y;
		ICoord2D screen;
		const Bool seen = TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&p, &screen) == View::WTS_INSIDE_FRUSTUM;
		const Real reach = car.walk ? kWalkReach : kTrafficReach;
		Bool gone = fx * fx + fy * fy > reach * reach || p.x < 0.0f || p.y < 0.0f || p.x >= extent || p.y >= extent;
		const Real mx = p.x - car.lastPos.x, my = p.y - car.lastPos.y;
		if (mx * mx + my * my > 100.0f) {
			car.lastPos = p;
			car.lastMoveFrame = frame;
		} else if (frame - car.lastMoveFrame > kTrafficStuckFrames) {
			if (!seen) gone = TRUE;
			else { car.lastMoveFrame = frame; trafficContinue(car); }
		}
		if (gone && !seen) {
			TheGameLogic->destroyObject(obj);
			m_tCars[i] = m_tCars.back();
			m_tCars.pop_back();
			continue;
		}
		// near the end of its waypoints: the next road (a walker nearer: it is slower)
		const Real ex = p.x - car.endX, ey = p.y - car.endY, ahead = car.walk ? 30.0f : 90.0f;
		if (ex * ex + ey * ey < ahead * ahead || (obj->getAIUpdateInterface() != nullptr && obj->getAIUpdateInterface()->isIdle())) {
			if (!trafficContinue(car)) car.endX = car.endY = -1.0e9f;
		}
		++i;
	}
	Int cars = 0, walkers = 0;
	for (size_t i = 0; i < m_tCars.size(); ++i) (m_tCars[i].walk ? walkers : cars)++;
	for (Int born = 0; born < 2 && cars < kTrafficCars; ++born, ++cars) {
		if (!trafficSpawn(focus, FALSE)) break;
	}
	for (Int born = 0; born < 2 && walkers < kTrafficWalkers; ++born, ++walkers) {
		if (!trafficSpawn(focus, TRUE)) break;
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace && frame % (LOGICFRAMES_PER_SECOND * 5) < (UnsignedInt)kTrafficEvery) {
		Int moving = 0, seen = 0, people = 0;
		Real travelled = 0.0f;
		for (size_t i = 0; i < m_tCars.size(); ++i) if (m_tCars[i].walk) ++people;
		static std::map<ObjectID, Coord3D> s_before;
		std::map<ObjectID, Coord3D> now;
		for (size_t i = 0; i < m_tCars.size(); ++i) {
			Object *obj = TheGameLogic->findObjectByID(m_tCars[i].obj);
			if (obj == nullptr) continue;
			if (obj->getAIUpdateInterface() != nullptr && !obj->getAIUpdateInterface()->isIdle()) ++moving;
			const Coord3D p = *obj->getPosition();
			now[m_tCars[i].obj] = p;
			std::map<ObjectID, Coord3D>::iterator b = s_before.find(m_tCars[i].obj);
			if (b != s_before.end()) travelled += sqrtf((p.x - b->second.x) * (p.x - b->second.x) + (p.y - b->second.y) * (p.y - b->second.y));
			ICoord2D screen;
			if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&p, &screen) == View::WTS_INSIDE_FRUSTUM) ++seen;
		}
		s_before.swap(now);
		wsLog("traffic: %d car(s) and %d walker(s), %d moving, %d on screen, %.0f m gone in 5 s, %d line(s) known%s",
			(Int)m_tCars.size() - people, people, moving, seen, travelled / 4.0f, (Int)m_tRoads.size(),
			m_tBadTemplates.empty() ? "" : " (some types cannot move)");
	}
}

/** After a shift (every object moved with the ground): the roads again, each car on the road nearest it, going the way
it faces; a car outside the window goes. */
void GXWorldStream::trafficAfterShift()
{
	if (m_tCars.empty()) { m_tRoadsDirty = TRUE; return; }
	trafficRoads();
	const Real extent = m_window * m_n * MAP_XY_FACTOR;
	for (size_t i = 0; i < m_tCars.size();) {
		TrafficCar &car = m_tCars[i];
		Object *obj = TheGameLogic->findObjectByID(car.obj);
		if (obj == nullptr || obj->isEffectivelyDead()) { m_tCars[i] = m_tCars.back(); m_tCars.pop_back(); continue; }
		const Coord3D p = *obj->getPosition();
		Int bestRoad = -1, bestPoint = 0;
		Real best = 200.0f * 200.0f;
		for (size_t r = 0; r < m_tRoads.size(); ++r) {
			const TrafficRoad &road = m_tRoads[r];
			if (road.walk != car.walk) continue;
			for (size_t k = 0; k < road.x.size(); ++k) {
				const Real dx = road.x[k] - p.x, dy = road.y[k] - p.y, d = dx * dx + dy * dy;
				if (d < best) { best = d; bestRoad = (Int)r; bestPoint = (Int)k; }
			}
		}
		if (bestRoad < 0 || p.x < 0.0f || p.y < 0.0f || p.x >= extent || p.y >= extent) {
			TheGameLogic->destroyObject(obj);
			m_tCars[i] = m_tCars.back();
			m_tCars.pop_back();
			continue;
		}
		const TrafficRoad &road = m_tRoads[(size_t)bestRoad];
		const Int n = (Int)road.x.size();
		const Real a = obj->getOrientation();
		const Int fwd = bestPoint + 1 < n ? bestPoint + 1 : bestPoint, back = bestPoint > 0 ? bestPoint - 1 : bestPoint;
		const Real along = cosf(a) * (road.x[fwd] - road.x[back]) + sinf(a) * (road.y[fwd] - road.y[back]);
		Int dir = along >= 0.0f ? 1 : -1;
		Int from = bestPoint + dir;
		if (from < 0 || from >= n) { dir = -dir; from = bestPoint + dir; }
		std::vector<Coord3D> path;
		if (from >= 0 && from < n) trafficRoute(road, from, dir, road.lane + car.lane, path);
		if (path.empty() || obj->getAIUpdateInterface() == nullptr) {
			TheGameLogic->destroyObject(obj);
			m_tCars[i] = m_tCars.back();
			m_tCars.pop_back();
			continue;
		}
		obj->getAIUpdateInterface()->aiFollowPath(&path, nullptr, CMD_FROM_AI);
		car.road = bestRoad;
		car.dir = dir;
		car.endX = dir > 0 ? road.x.back() : road.x.front();
		car.endY = dir > 0 ? road.y.back() : road.y.front();
		car.fromX = dir > 0 ? road.x.front() : road.x.back();
		car.fromY = dir > 0 ? road.y.front() : road.y.back();
		car.lastPos = p;
		car.lastMoveFrame = TheGameLogic->getFrame();
		++i;
	}
}

void GXWorldStream::trafficClear(Bool destroy)
{
	for (size_t i = 0; destroy && i < m_tCars.size(); ++i) {
		Object *obj = TheGameLogic != nullptr ? TheGameLogic->findObjectByID(m_tCars[i].obj) : nullptr;
		if (obj != nullptr && !obj->isDestroyed()) TheGameLogic->destroyObject(obj);
	}
	m_tCars.clear();
	m_tRoads.clear();
	m_tEnds[0].clear();
	m_tEnds[1].clear();
	m_tRoadsDirty = TRUE;
}

// ------------------------------------------------------------------------------------------------ trains
// GeneralsX @feature ZeroHourEarth 20/11/2026 TRAINS. One train at a time (with the traffic): the game's engine and
// carriages, moved by us at 70 km/h along the streamed rails (TrainTrack lines, joined end to end as the roads are), each
// car on the track's curve at its distance behind the engine, at the deck's height on a bridge. Born out of sight on a
// rail within ~1 km of the camera; at the end of the rails known it stops; far behind, or stopped out of sight, it goes.
// The game's RailroadBehavior sleeps in World Exploration (it would take the start's waypoint for its track).
static const Real kTrainSpeed = 70.0f / 3.6f * 4.0f / LOGICFRAMES_PER_SECOND;	// world units a logic frame (70 km/h)
static const Real kTrainSpawnMin = 1200.0f, kTrainSpawnMax = 4000.0f, kTrainReach = 5200.0f;
static const char *const kTrainCarTypes[] = { "TrainCar01", "TrainCar02", "TrainCoal", "TrainTank", "TrainCarFlat", "TrainCoal" };

void GXWorldStream::trainRails()
{
	m_railsDirty = FALSE;
	m_rails.clear();
	m_railEnds.clear();
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	m_railsX = focus.x;
	m_railsY = focus.y;
	const Real chunkUnits = m_n * MAP_XY_FACTOR, reach = kTrainReach + chunkUnits;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->applied || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < focus.x - reach || ox > focus.x + reach || oy + chunkUnits < focus.y - reach || oy > focus.y + reach) continue;
		for (size_t k = 0; k < c->lines.size(); ++k) {
			const ChunkLine &line = c->lines[k];
			if (line.points() < 2 || line.tmpl >= c->strings.size() || c->strings[line.tmpl] != "TrainTrack") continue;
			RailLine rail;
			rail.bridge = (line.flags & ROAD_FLAG_BRIDGE) != 0;
			for (Int p = 0; p < line.points(); ++p) {
				rail.x.push_back(ox + line.xyz[3 * p]);
				rail.y.push_back(oy + line.xyz[3 * p + 1]);
				rail.z.push_back(line.xyz[3 * p + 2]);
			}
			const Int index = (Int)m_rails.size();
			m_railEnds[trafficKey(rail.x.front(), rail.y.front())].push_back(index);
			m_railEnds[trafficKey(rail.x.back(), rail.y.back())].push_back(index);
			m_rails.push_back(rail);
		}
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static Int s_logged = 0;
	if (s_trace && s_logged++ < 1) {
		std::set<std::string> names;
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			for (size_t k = 0; k < it->second->lines.size(); ++k) {
				if (it->second->lines[k].tmpl < it->second->strings.size()) names.insert(it->second->strings[it->second->lines[k].tmpl]);
			}
		}
		std::string all;
		for (std::set<std::string>::iterator n = names.begin(); n != names.end(); ++n) { all += " "; all += *n; }
		wsLog("train: %d rail line(s) round the camera; line types in memory:%s", (Int)m_rails.size(), all.c_str());
	}
}

/** The rail line that goes on from the track's end onto the track (not the one it came along). FALSE: none. */
Bool GXWorldStream::trainExtend()
{
	// rails meet less exactly than roads (a long gentle curve cut at a chunk's edge): 12 m
	auto joins = [](Real ax, Real ay, Real bx, Real by) { return fabsf(ax - bx) < 48.0f && fabsf(ay - by) < 48.0f; };
	std::vector<std::pair<Int, Int> > next;		// (line, dir)
	const long long gx = (long long)floorf(m_trainEndX / 32.0f), gy = (long long)floorf(m_trainEndY / 32.0f);
	for (long long ix = gx - 2; ix <= gx + 2; ++ix) {
		for (long long iy = gy - 2; iy <= gy + 2; ++iy) {
			std::unordered_map<long long, std::vector<Int> >::const_iterator it = m_railEnds.find((ix << 32) ^ (iy & 0xFFFFFFFFLL));
			if (it == m_railEnds.end()) continue;
			for (size_t k = 0; k < it->second.size(); ++k) {
				const RailLine &rail = m_rails[(size_t)it->second[k]];
				Int dir = 0;
				if (joins(rail.x.front(), rail.y.front(), m_trainEndX, m_trainEndY)) dir = 1;
				else if (joins(rail.x.back(), rail.y.back(), m_trainEndX, m_trainEndY)) dir = -1;
				if (dir == 0) continue;
				const Bool same = dir > 0 ? joins(rail.x.back(), rail.y.back(), m_trainFromX, m_trainFromY) :
					joins(rail.x.front(), rail.y.front(), m_trainFromX, m_trainFromY);
				if (same) continue;
				Bool dup = FALSE;
				for (size_t q = 0; q < next.size(); ++q) dup = dup || next[q].first == it->second[k];
				if (!dup) next.push_back(std::make_pair(it->second[k], dir));
			}
		}
	}
	if (next.empty()) return FALSE;
	// a switch: the branch that goes on straightest
	size_t best = 0;
	if (next.size() > 1 && m_track.size() >= 2) {
		const TrackPoint &a = m_track[m_track.size() - 2], &b = m_track.back();
		const Real hx = b.x - a.x, hy = b.y - a.y;
		Real bestDot = -1.0e30f;
		for (size_t q = 0; q < next.size(); ++q) {
			const RailLine &rail = m_rails[(size_t)next[q].first];
			const Int n = (Int)rail.x.size(), i1 = next[q].second > 0 ? 1 : n - 2;
			const Real dot = hx * (rail.x[i1] - m_trainEndX) + hy * (rail.y[i1] - m_trainEndY);
			if (dot > bestDot) { bestDot = dot; best = q; }
		}
	}
	const RailLine &rail = m_rails[(size_t)next[best].first];
	const Int n = (Int)rail.x.size(), dir = next[best].second;
	for (Int k = dir > 0 ? 1 : n - 2; k >= 0 && k < n; k += dir) {
		TrackPoint p;
		p.x = rail.x[k]; p.y = rail.y[k]; p.z = rail.z[k]; p.bridge = rail.bridge;
		const TrackPoint &last = m_track.back();
		const Real d = sqrtf((p.x - last.x) * (p.x - last.x) + (p.y - last.y) * (p.y - last.y));
		if (d < 0.5f) continue;
		p.s = last.s + d;
		m_track.push_back(p);
	}
	m_trainFromX = dir > 0 ? rail.x.front() : rail.x.back();
	m_trainFromY = dir > 0 ? rail.y.front() : rail.y.back();
	m_trainEndX = dir > 0 ? rail.x.back() : rail.x.front();
	m_trainEndY = dir > 0 ? rail.y.back() : rail.y.front();
	return TRUE;
}

Bool GXWorldStream::trainSpawn(const Coord3D &focus)
{
	if (m_rails.empty()) return FALSE;
	Player *civ = ThePlayerList->findPlayerWithNameKey(NAMEKEY("PlyrCivilian"));
	if (civ == nullptr) civ = ThePlayerList->getNeutralPlayer();
	if (civ == nullptr) return FALSE;
	for (Int attempt = 0; attempt < 40; ++attempt) {
		const RailLine &rail = m_rails[trafficRand() % (UnsignedInt)m_rails.size()];
		if (rail.bridge) continue;
		const Int n = (Int)rail.x.size();
		const Int at = (Int)(trafficRand() % (UnsignedInt)n);
		const Real dx = rail.x[at] - focus.x, dy = rail.y[at] - focus.y, d = sqrtf(dx * dx + dy * dy);
		if (d < kTrainSpawnMin || d > kTrainSpawnMax) continue;
		const Int dir = (trafficRand() & 1) ? 1 : -1;
		// the track: from this point on to the line's end, then on as far as the rails go (a train's length and more)
		m_track.clear();
		for (Int k = at; k >= 0 && k < n; k += dir) {
			TrackPoint p;
			p.x = rail.x[k]; p.y = rail.y[k]; p.z = rail.z[k]; p.bridge = FALSE;
			p.s = m_track.empty() ? 0.0f : m_track.back().s + sqrtf((p.x - m_track.back().x) * (p.x - m_track.back().x) + (p.y - m_track.back().y) * (p.y - m_track.back().y));
			m_track.push_back(p);
		}
		m_trainFromX = dir > 0 ? rail.x.front() : rail.x.back();
		m_trainFromY = dir > 0 ? rail.y.front() : rail.y.back();
		m_trainEndX = dir > 0 ? rail.x.back() : rail.x.front();
		m_trainEndY = dir > 0 ? rail.y.back() : rail.y.front();
		m_trainTrackEnds = FALSE;
		while (m_track.back().s < 1600.0f && !m_trainTrackEnds) m_trainTrackEnds = !trainExtend();
		if (m_track.back().s < 900.0f) continue;		// too short a stretch of rail for a train
		// the cars, out of sight: the engine first, 4 .. 7 carriages
		ICoord2D screen;
		Coord3D first; first.x = m_track[0].x; first.y = m_track[0].y; first.z = m_track[0].z;
		if (TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(&first, &screen) == View::WTS_INSIDE_FRUSTUM) continue;
		const Int carriages = 4 + (Int)(trafficRand() % 4u);
		Real gap = 0.0f, lastHalf = 0.0f;
		for (Int k = 0; k <= carriages; ++k) {
			const char *name = k == 0 ? "TrainEngine" : kTrainCarTypes[trafficRand() % (UnsignedInt)(sizeof(kTrainCarTypes) / sizeof(kTrainCarTypes[0]))];
			const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(name), FALSE);
			if (tmpl == nullptr) continue;
			Object *obj = TheThingFactory->newObject(tmpl, civ->getDefaultTeam());
			if (obj == nullptr) continue;
			const Real half = obj->getGeometryInfo().getMajorRadius();
			if (!m_trainCars.empty()) gap += lastHalf + half + 2.0f;
			lastHalf = half;
			m_trainCars.push_back(obj->getID());
			m_trainGaps.push_back(gap);
		}
		if (m_trainCars.empty()) return FALSE;
		civ->getDefaultTeam()->setActive();
		m_trainHead = gap + 4.0f;		// the last car at the start of the track
		trainPlace();
		wsLog("train: %d car(s), %.0f m of rail ahead", (Int)m_trainCars.size(), (m_track.back().s - m_trainHead) / 4.0f);
		return TRUE;
	}
	return FALSE;
}

/** Every car at its distance behind the engine: on the track's curve, facing along it. */
void GXWorldStream::trainPlace()
{
	size_t seg = 0;
	for (size_t k = 0; k < m_trainCars.size(); ++k) {
		Object *obj = TheGameLogic->findObjectByID(m_trainCars[k]);
		if (obj == nullptr) continue;
		Real s = m_trainHead - m_trainGaps[k];
		if (s < 0.0f) s = 0.0f;
		// the segment holding s (the cars are in order, back along the track: look back from the engine's)
		if (k == 0) {
			seg = 0;
			while (seg + 2 < m_track.size() && m_track[seg + 1].s < s) ++seg;
		} else {
			while (seg > 0 && m_track[seg].s > s) --seg;
		}
		if (seg + 1 >= m_track.size()) continue;
		const TrackPoint &a = m_track[seg], &b = m_track[seg + 1];
		const Real len = b.s - a.s > 1.0e-3f ? b.s - a.s : 1.0e-3f;
		const Real t = (s - a.s) / len < 0.0f ? 0.0f : (s - a.s) / len > 1.0f ? 1.0f : (s - a.s) / len;
		Coord3D p;
		p.x = a.x + (b.x - a.x) * t;
		p.y = a.y + (b.y - a.y) * t;
		p.z = (a.bridge || b.bridge) ? a.z + (b.z - a.z) * t : TheTerrainLogic->getGroundHeight(p.x, p.y);
		obj->setPosition(&p);
		obj->setOrientation(atan2f(b.y - a.y, b.x - a.x));
	}
}

void GXWorldStream::trainUpdate()
{
	// not in the zombie run either (its tank cars blew up whole streets when a fight reached the rails)
	if (!m_settings.traffic || !m_settings.roads || m_settings.zombies()) {
		if (!m_trainCars.empty()) trainClear(TRUE);
		return;
	}
	const UnsignedInt frame = TheGameLogic->getFrame();
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	if (fabsf(focus.x - m_railsX) + fabsf(focus.y - m_railsY) > 2.0f * m_n * MAP_XY_FACTOR) m_railsDirty = TRUE;
	if (m_trainCars.empty()) {
		if (frame < m_trainNextTry) return;
		m_trainNextTry = frame + 5 * LOGICFRAMES_PER_SECOND;
		if (m_railsDirty || m_rails.empty()) trainRails();
		trainSpawn(focus);
		return;
	}
	// a car destroyed (a fight, a nuke): the train goes as it is (the rest stays where it is, for good)
	for (size_t k = 0; k < m_trainCars.size(); ++k) {
		Object *obj = TheGameLogic->findObjectByID(m_trainCars[k]);
		if (obj == nullptr || obj->isEffectivelyDead()) {
			m_trainCars.clear();
			m_trainGaps.clear();
			m_track.clear();
			m_trainNextTry = frame + 20 * LOGICFRAMES_PER_SECOND;
			return;
		}
	}
	// ahead: more rail as the engine nears the track's end (the rails round the camera now)
	if (!m_trainTrackEnds && m_track.back().s - m_trainHead < 1200.0f) {
		if (m_railsDirty) trainRails();
		m_trainTrackEnds = !trainExtend();
	}
	const Real stop = m_track.back().s - 6.0f;
	const Bool stopped = m_trainHead >= stop;
	m_trainHead = m_trainHead + kTrainSpeed < stop ? m_trainHead + kTrainSpeed : (stop > m_trainHead ? stop : m_trainHead);
	trainPlace();
	// behind: the track the last car has left
	const Real tail = m_trainHead - m_trainGaps.back() - 50.0f;
	size_t drop = 0;
	while (drop + 2 < m_track.size() && m_track[drop + 1].s < tail) ++drop;
	if (drop > 64) m_track.erase(m_track.begin(), m_track.begin() + (std::ptrdiff_t)drop);
	// far behind, or stopped where the rails end, and out of sight: gone
	Object *engine = TheGameLogic->findObjectByID(m_trainCars[0]);
	const Coord3D p = engine != nullptr ? *engine->getPosition() : focus;
	// ZHE_LOOKTRAIN=1: a test aid - the camera keeps the engine in view
	static const Bool s_look = getenv("ZHE_LOOKTRAIN") != nullptr;
	if (s_look && engine != nullptr && TheTacticalView != nullptr && frame % 30 == 0) TheTacticalView->lookAt(&p);
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace && frame % (3 * LOGICFRAMES_PER_SECOND) == 0) {
		wsLog("train: engine at %.0f,%.0f, head %.0f of %.0f (%d points), %s", p.x, p.y, m_trainHead, m_track.back().s,
			(Int)m_track.size(), stopped ? "stopped" : m_trainTrackEnds ? "running to the rails' end" : "running");
	}
	const Real fx = p.x - focus.x, fy = p.y - focus.y;
	Bool seen = FALSE;
	for (size_t k = 0; k < m_trainCars.size() && !seen; ++k) {
		Object *obj = TheGameLogic->findObjectByID(m_trainCars[k]);
		ICoord2D screen;
		seen = obj != nullptr && TheTacticalView != nullptr && TheTacticalView->worldToScreenTriReturn(obj->getPosition(), &screen) == View::WTS_INSIDE_FRUSTUM;
	}
	const Real extent = m_window * m_n * MAP_XY_FACTOR;
	if (!seen && (stopped || fx * fx + fy * fy > kTrainReach * kTrainReach || p.x < 0.0f || p.y < 0.0f || p.x >= extent || p.y >= extent)) {
		trainClear(TRUE);
		m_trainNextTry = frame + 15 * LOGICFRAMES_PER_SECOND;
	}
}

/** A shift: the track and the rails' ends move with the ground (the cars moved with every object). */
void GXWorldStream::trainShift(Real dx, Real dy)
{
	m_railsDirty = TRUE;
	for (size_t k = 0; k < m_track.size(); ++k) { m_track[k].x -= dx; m_track[k].y -= dy; }
	m_trainEndX -= dx; m_trainEndY -= dy; m_trainFromX -= dx; m_trainFromY -= dy;
	m_railsX -= dx; m_railsY -= dy;
	const Real extent = m_window * m_n * MAP_XY_FACTOR;
	for (size_t k = 0; k < m_trainCars.size(); ++k) {
		Object *obj = TheGameLogic->findObjectByID(m_trainCars[k]);
		if (obj == nullptr) continue;
		const Coord3D *p = obj->getPosition();
		if (p->x < 0.0f || p->y < 0.0f || p->x >= extent || p->y >= extent) { trainClear(TRUE); return; }
	}
}

void GXWorldStream::trainClear(Bool destroy)
{
	for (size_t k = 0; destroy && k < m_trainCars.size(); ++k) {
		Object *obj = TheGameLogic != nullptr ? TheGameLogic->findObjectByID(m_trainCars[k]) : nullptr;
		if (obj != nullptr && !obj->isDestroyed()) TheGameLogic->destroyObject(obj);
	}
	m_trainCars.clear();
	m_trainGaps.clear();
	m_track.clear();
	m_rails.clear();
	m_railEnds.clear();
	m_railsDirty = TRUE;
}

// ------------------------------------------------------------------------------------------------ radar dots
/** The local player's units for the radar's dots (W3DRadar, gxRadarStreamDots): every one parked off the window (drawn
wherever it falls, held on the edge), and every one on it (drawn only when off the part the radar shows). Window
coordinates. */
void GXWorldStream::conquestTrafficCars(std::vector<Object *> &out) const
{
	out.clear();
	if (TheGameLogic == nullptr) return;
	for (size_t i = 0; i < m_tCars.size(); ++i) {
		if (m_tCars[i].walk) continue;
		Object *o = TheGameLogic->findObjectByID(m_tCars[i].obj);
		if (o != nullptr && !o->isEffectivelyDead()) out.push_back(o);
	}
}

// g_gxNoSquishBy: a traffic car (not a walker) runs over nobody - a neutral car is no ally of the player, so SquishCollide
// let it kill the player's marching infantry on the road. Up to kTrafficCars + walkers to look through, at a collision.
Bool GXWorldStream::noSquishBy(const Object *crusher)
{
	const GXWorldStream *self = static_cast<const GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || crusher == nullptr) return FALSE;
	const ObjectID id = crusher->getID();
	for (size_t i = 0; i < self->m_tCars.size(); ++i)
		if (self->m_tCars[i].obj == id) return !self->m_tCars[i].walk;
	return FALSE;
}

// gxRadarWheel (the owner, 29/11/2026: "zoom out on the minimap"): the wheel over the minimap steps its width - the
// whole streamed window (less the chunk and a half that keeps it inside what is loaded), 24, 18, 12 (the big window's
// start), 8, 5 chunks - centred on the camera as before; its width said in km. The radar picture's 128 cells stay: wide,
// a cell is ~190 m (the town a smudge), close, ~6 m
Bool GXWorldStream::radarWheel(Int notches)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || TheRadar == nullptr || !TheRadar->isStreamView() || notches == 0) return FALSE;
	const Real most = (Real)self->m_window - 1.4f;
	static const Real kShown[] = { 24.0f, 18.0f, 12.0f, 8.0f, 5.0f };
	std::vector<Real> levels;
	levels.push_back(most);
	for (size_t k = 0; k < sizeof(kShown) / sizeof(kShown[0]); ++k) if (kShown[k] < most - 0.5f) levels.push_back(kShown[k]);
	Int at = 0;
	for (Int k = 1; k < (Int)levels.size(); ++k)
		if (fabsf(levels[(size_t)k] - self->m_radarShown) < fabsf(levels[(size_t)at] - self->m_radarShown)) at = k;
	at += notches > 0 ? 1 : -1;		// up: closer (fewer chunks)
	at = at < 0 ? 0 : at >= (Int)levels.size() ? (Int)levels.size() - 1 : at;
	self->m_radarShown = levels[(size_t)at];
	TheRadar->setStreamView((Real)self->m_window / self->m_radarShown);
	if (TheInGameUI != nullptr) {
		UnicodeString text;
		text.format(L"Minimap %.1f km", self->m_radarShown * (Real)self->m_n * MAP_XY_FACTOR / 4000.0f);
		TheInGameUI->message(text);
	}
	return TRUE;
}

// g_gxOnDamaged: the FrontLine's unit hit from afar goes for who did it
void GXWorldStream::onDamaged(Object *victim, Object *damager)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || !self->m_frontLine.active()) return;
	self->m_frontLine.onDamaged(victim, damager);
}

Int GXWorldStream::radarDots(Coord3D *pos, Bool *always, Int max)
{
	GXWorldStream *self = static_cast<GXWorldStream *>(TheWorldStream);
	if (self == nullptr || !self->m_active || ThePlayerList == nullptr || ThePlayerList->getLocalPlayer() == nullptr) return 0;
	Player *local = ThePlayerList->getLocalPlayer();
	const Int me = local->getPlayerIndex();
	const double chunkUnits = (double)self->m_n * MAP_XY_FACTOR;
	Int n = 0;
	for (size_t i = 0; i < self->m_parkedUnits.size() && n < max; ++i) {
		const ParkedUnit &u = self->m_parkedUnits[i];
		if (u.player != me || u.zombie >= 0) continue;
		pos[n].x = (Real)(u.ax - self->m_winCx * chunkUnits);
		pos[n].y = (Real)(u.ay - self->m_winCy * chunkUnits);
		pos[n].z = 0.0f;
		always[n] = TRUE;
		++n;
	}
	// the base in the pocket: a dot at its own place (on the radar's edge, the way home)
	for (size_t k = 0; k < self->m_pocket.size() && n < max; ++k) {
		pos[n].x = (Real)(self->m_pocket[k].ax - self->m_winCx * chunkUnits);
		pos[n].y = (Real)(self->m_pocket[k].ay - self->m_winCy * chunkUnits);
		pos[n].z = 0.0f;
		always[n] = TRUE;
		++n;
	}
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr && n < max; obj = obj->getNextObject()) {
		if (inPocket(obj->getPosition())) continue;
		if (obj->getControllingPlayer() != local || obj->isEffectivelyDead() || obj->isKindOf(KINDOF_STRUCTURE) ||
				obj->isKindOf(KINDOF_PROJECTILE) || obj->isKindOf(KINDOF_INERT) || obj->isContained()) continue;
		if (!obj->isKindOf(KINDOF_INFANTRY) && !obj->isKindOf(KINDOF_VEHICLE) && !obj->isKindOf(KINDOF_AIRCRAFT)) continue;
		pos[n] = *obj->getPosition();
		always[n] = FALSE;
		++n;
	}
	return n;
}

// ------------------------------------------------------------------------------------------------ ambience
// GeneralsX @feature ZeroHourEarth 20/11/2026 AMBIENCE. The game's own ambient sound objects (IMMOBILE, a SoundAmbient
// each), one of a kind, laid where they fit round the camera's focus every two seconds and moved when it goes on: a
// brook's murmur at the nearest brook, waves at the nearest lake or river, a meadow by day away from houses, dogs in
// town, an owl at night, wind high up. Out of place: gone. The engine plays and fades them by distance itself.
static const char *const kAmbienceTypes[] = { "AmbientRiver", "AmbientWavesLake", "AmbientMeadow", "AmbientDogBarking",
	"AmbientNightOwl", "AmbientWindMountain" };

void GXWorldStream::ambienceUpdate()
{
	if (!m_settings.ambience) {
		ambienceClear(TRUE);
		return;
	}
	const UnsignedInt frame = TheGameLogic->getFrame();
	if (frame < m_ambNext) return;
	m_ambNext = frame + 2 * LOGICFRAMES_PER_SECOND;
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	focus.z = TheTerrainLogic->getGroundHeight(focus.x, focus.y);
	Bool want[AMB_COUNT] = {};
	Coord3D at[AMB_COUNT];
	for (Int k = 0; k < AMB_COUNT; ++k) at[k] = focus;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	// water: the nearest brook piece and the nearest open water, within two chunks
	if (!m_waterGrid.empty()) {
		Real brook = 900.0f, lake = 1200.0f;
		const Int fcx = (Int)floorf(focus.x / chunkUnits), fcy = (Int)floorf(focus.y / chunkUnits);
		for (Int cy = fcy - 2; cy <= fcy + 2; ++cy) {
			for (Int cx = fcx - 2; cx <= fcx + 2; ++cx) {
				if (cx < 0 || cy < 0 || cx >= m_window || cy >= m_window) continue;
				const std::vector<WaterRect> &slot = m_waterGrid[(size_t)(cy * m_window + cx)];
				for (size_t q = 0; q < slot.size(); ++q) {
					const WaterRect &r = slot[q];
					Coord3D p;
					p.x = focus.x < r.x0 ? (Real)r.x0 : focus.x > r.x1 ? (Real)r.x1 : focus.x;
					p.y = focus.y < r.y0 ? (Real)r.y0 : focus.y > r.y1 ? (Real)r.y1 : focus.y;
					p.z = (Real)r.z;
					const Real d = sqrtf((p.x - focus.x) * (p.x - focus.x) + (p.y - focus.y) * (p.y - focus.y));
					const Bool big = (r.x1 - r.x0) > 60 && (r.y1 - r.y0) > 60;
					if (r.ford && d < brook) { brook = d; want[AMB_RIVER] = TRUE; at[AMB_RIVER] = p; }
					else if (!r.ford && big && d < lake) { lake = d; want[AMB_LAKE] = TRUE; at[AMB_LAKE] = p; }
				}
			}
		}
	}
	// houses within 150 m: town (dogs at the nearest) or open land (a meadow by day)
	Int houses = 0;
	Real nearestHouse = 1.0e30f;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!c->populated || !inWindow(c->cx, c->cy)) continue;
		const Real ox = (c->cx - m_winCx) * chunkUnits, oy = (c->cy - m_winCy) * chunkUnits;
		if (ox + chunkUnits < focus.x - 600.0f || ox > focus.x + 600.0f || oy + chunkUnits < focus.y - 600.0f || oy > focus.y + 600.0f) continue;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			const ChunkObject &o = c->objects[i];
			if (o.kind != KIND_BUILDING || (o.flags & OBJECT_FLAG_DESTROYED)) continue;
			const Real dx = ox + o.x - focus.x, dy = oy + o.y - focus.y, d = dx * dx + dy * dy;
			if (d > 600.0f * 600.0f) continue;
			++houses;
			if (d < nearestHouse) {
				nearestHouse = d;
				at[AMB_DOGS].x = ox + o.x;
				at[AMB_DOGS].y = oy + o.y;
			}
		}
	}
	const Bool night = TheGlobalData->m_timeOfDay == TIME_OF_DAY_NIGHT;
	want[AMB_DOGS] = houses >= 6;
	want[AMB_MEADOW] = houses < 3 && !night;
	want[AMB_OWL] = night;
	if (night) { at[AMB_OWL].x += 120.0f; at[AMB_OWL].y += 80.0f; }
	// high up: 150 m over the lowest ground of the window
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	want[AMB_WIND] = map != nullptr && focus.z - map->getMinSample() * MAP_HEIGHT_SCALE > 600.0f;
	Player *neutral = ThePlayerList->getNeutralPlayer();
	for (Int k = 0; k < AMB_COUNT; ++k) {
		Object *obj = m_ambObj[k] != INVALID_ID ? TheGameLogic->findObjectByID(m_ambObj[k]) : nullptr;
		if (!want[k]) {
			if (obj != nullptr) TheGameLogic->destroyObject(obj);
			m_ambObj[k] = INVALID_ID;
			continue;
		}
		at[k].z = TheTerrainLogic->getGroundHeight(at[k].x, at[k].y);
		if (obj == nullptr) {
			const ThingTemplate *tmpl = TheThingFactory->findTemplate(AsciiString(kAmbienceTypes[k]), FALSE);
			if (tmpl == nullptr || neutral == nullptr) continue;
			obj = TheThingFactory->newObject(tmpl, neutral->getDefaultTeam());
			if (obj == nullptr) continue;
			obj->setPosition(&at[k]);
			m_ambObj[k] = obj->getID();
		} else {
			const Coord3D &p = *obj->getPosition();
			if (fabsf(p.x - at[k].x) + fabsf(p.y - at[k].y) > 200.0f) obj->setPosition(&at[k]);
		}
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	if (s_trace && frame % (10 * LOGICFRAMES_PER_SECOND) < 2 * LOGICFRAMES_PER_SECOND) {
		std::string on;
		for (Int k = 0; k < AMB_COUNT; ++k) if (m_ambObj[k] != INVALID_ID) { on += " "; on += kAmbienceTypes[k]; }
		wsLog("ambience: %d house(s) near,%s", houses, on.empty() ? " none" : on.c_str());
	}
}

void GXWorldStream::ambienceClear(Bool destroy)
{
	for (Int k = 0; k < AMB_COUNT; ++k) {
		Object *obj = destroy && m_ambObj[k] != INVALID_ID && TheGameLogic != nullptr ? TheGameLogic->findObjectByID(m_ambObj[k]) : nullptr;
		if (obj != nullptr) TheGameLogic->destroyObject(obj);
		m_ambObj[k] = INVALID_ID;
	}
	m_ambNext = 0;
}

/** The run's numbers, top left under the overlay's place: phase, time, kills, money earned, the living zombies and
the limit, and what the houses around still hold. */
void GXWorldStream::drawZombieHud()
{
	if (!m_zActive || TheDisplayStringManager == nullptr || TheFontLibrary == nullptr || TheGameLogic == nullptr) return;
	const UnsignedInt end = m_zOver ? m_zEndFrame : TheGameLogic->getFrame();
	const Int seconds = (Int)((end - m_zStartFrame) / LOGICFRAMES_PER_SECOND);
	UnicodeString text[4];
	if (m_zPhase < 1 && !m_zOver) {
		text[0].format(L"ZOMBIE RUN   preparation: %d s", 11 - seconds > 0 ? 11 - seconds : 0);
	} else {
		text[0].format(L"ZOMBIE RUN   level %d   time %d:%02d   kills %d   earned $%d   towns cleared %d", 1 + m_zKills / 250,
			seconds / 60, seconds % 60, m_zKills, m_zMoney, m_zTownsCleared);
	}
	// the wave: coming, or the break before the next one
	{
		UnicodeString wave;
		const UnsignedInt now = TheGameLogic->getFrame();
		if (m_zWaveLeft <= 0 && m_zBreakUntil != 0 && now < m_zBreakUntil) {
			wave.format(L"   -   next wave in %d s", (Int)((m_zBreakUntil - now) / LOGICFRAMES_PER_SECOND) + 1);
		} else if (m_zWave > 0 && m_zWaveLeft > 0) {
			wave.format(L"   -   wave %d: %d coming", m_zWave, m_zWaveLeft);
		}
		text[1].format(L"Zombies alive: %d / %d%ls", m_zAlive, m_settings.zombieCap, wave.str());
	}
	// the town the Humvee is in: its zombies left (not out yet + out now) of all it had
	Bool townHot = FALSE;
	{
		Object *humvee = findVehicle();
		Town *town = humvee != nullptr ? townAt(*humvee->getPosition()) : nullptr;
		if (humvee == nullptr) {
		} else if (town == nullptr) {
			text[2] = L"Town: looking it up...";
		} else if (town->quota <= 0) {
			text[2] = L"No one lives here - no zombies";
		} else {
			const Int left = town->quota - town->dead;
			const WideChar *name = town->name.empty() ? (town->fallback ? L"THIS PLACE" : town->cells <= 1 ? L"HAMLET" : L"TOWN") : town->name.c_str();
			if (left <= 0) text[2].format(L"%ls: CLEARED (%d zombies dead)", name, town->quota);
			else text[2].format(L"%ls: %d zombies left of %d", name, left, town->quota);
			townHot = left > 0;
		}
	}
	if (m_zOver) text[2].format(L"THE HUMVEE IS DESTROYED - the run is over: %d kills, %d town(s) cleared, level %d, %d:%02d", m_zKills,
		m_zTownsCleared, 1 + m_zKills / 250, seconds / 60, seconds % 60);
	if (!m_zOver && TheGameLogic->getFrame() < m_zNoticeFrame) text[3] = m_zNotice;
	if (m_hudLines.empty()) {
		GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 14, TRUE);
		for (Int i = 0; i < 4; ++i) {
			DisplayString *s = TheDisplayStringManager->newDisplayString();
			if (s == nullptr) break;
			s->setFont(font);
			m_hudLines.push_back(s);
		}
	}
	Int y = m_settings.debugOverlay ? 140 : 40;
	for (size_t i = 0; i < m_hudLines.size(); ++i) {
		m_hudLines[i]->setText(text[i]);
		const UnsignedInt colour = (i == 2 && m_zOver) ? 0xFFFF4040 : (i == 2 && townHot) ? 0xFFFF7060 : i == 3 ? 0xFFFFFFFF : 0xFFFFE080;
		m_hudLines[i]->draw(12, y, colour, 0xFF000000);
		y += 22;
	}
}

void GXWorldStream::onGameEnded()
{
	if (!m_active) return;
	// what the player destroyed stays destroyed: report before the objects are torn down with the game
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		c->farModels = FALSE;
		for (size_t i = 0; i < c->objects.size(); ++i) {
			ChunkObject &o = c->objects[i];
			o.model = INVALID_DRAWABLE_ID;		// (the game's drawables go with it)
			if (o.created == INVALID_ID) continue;
			Object *obj = TheGameLogic->findObjectByID(o.created);
			if ((obj == nullptr || obj->isEffectivelyDead()) && !(o.flags & OBJECT_FLAG_DESTROYED)) {
				Writer w;
				w.put<unsigned long long>(o.id);
				sendMessage(M_DESTROYED, w.b);
			}
			o.created = INVALID_ID;
		}
	}
	wsLog("world exploration ended after %d shift(s)", m_shifts);
	setFreeCamera(FALSE);
	if (TheRadar != nullptr && ThePlayerList != nullptr && ThePlayerList->getLocalPlayer() != nullptr) {
		TheRadar->forceOn(ThePlayerList->getLocalPlayer()->getPlayerIndex(), FALSE);
	}
	if (TheRadar != nullptr) TheRadar->setStreamView(1.0f);
	g_gxHorizonHaze = g_gxHorizonGround = 0;		// other maps keep the stock black past their edge
	restoreLighting();
	zombieEnd();
	View::setWorldPitchOpen(FALSE);
	if (m_worldCameraRaised) {
		// the player's own ceiling again (the free camera, if on, gives back what it found: put it off first)
		if (m_freeCamera) setFreeCamera(FALSE);
		TheWritableGlobalData->m_maxCameraHeight = m_worldSavedMaxCamera;
		if (TheTacticalView != nullptr) TheTacticalView->setCameraHeightAboveGroundLimitsToDefault();
		m_worldCameraRaised = FALSE;
	}
	m_unitView.end();
	m_conquest.end();
	m_frontLine.end();
	m_mapEvents.end();
	m_terrainWork.end();
	Pathfinder::gxSetPlayArea(nullptr);
	trafficClear(FALSE);
	trainClear(FALSE);
	ambienceClear(FALSE);
	gxRadarStreamDots = nullptr;
	g_gxNoSquishBy = nullptr;
	g_gxShellBlast = FALSE;
	g_gxDirectFire = FALSE;
	g_gxGroundDetonates = FALSE;
	GXUnitLevels::end();
	g_gxOnDamaged = nullptr;
	g_gxImpact = nullptr;
	g_gxKeepHulk = nullptr;
	m_keptHulks.clear();
	m_keptSet.clear();
	m_hulksLetGo.clear();
	gxRadarWheel = nullptr;
	gxRadarStreamAreas = nullptr;
	gxRadarSetStreamPicture(nullptr, 0);		// the radar's own picture again
	m_miniSat.clear();
	m_miniSatSize = 0;
	m_miniSatRid = 0;
	m_miniSatCx = m_miniSatCy = 0x7FFFFFFF;
	m_miniSatHave = FALSE;
	m_minimapDirty = FALSE;
	clearWater();
	g_gxNukeDetonated = nullptr;
	gxAudioAltitude = nullptr;		// the game's own sound again
	m_craters.clear();					// the chunks they were dug into go with dropChunks below
	m_skyNukes.clear();
	m_blastWaves.clear();
	slowMotionEnd();						// the game's own pace again
	if (TheTacticalView != nullptr) {
		TheTacticalView->setCameraAreaConstraintsEnabled(TRUE);
		TheTacticalView->setStreamLimit(nullptr);
		m_limitSet = FALSE;
		m_edgeBlocked = FALSE;
		if (m_settings.wireframe) TheTacticalView->set3DWireFrameMode(FALSE);
	}
	++m_roadSerial;		// a result still on the worker is for this world: dropped (collectRoads)
	++m_roadEpoch;
	delete m_roadPending;
	m_roadPending = nullptr;
	delete m_roadNext;
	m_roadNext = nullptr;
	m_terrainCells.clear();
	m_terrainSlices.clear();
	GXHorizon::setActive(FALSE);
	GXHorizon::reset();
	GXHorizon::setHaze(FALSE, 0, 1.0f);		// the next game (a skirmish too) draws without fog, as it always did
	for (Int l = 0; l < GXHorizon::LEVELS; ++l) { m_farAsked[l] = FALSE; m_farRid[l] = 0; m_satRid[l] = 0; m_satHave[l] = FALSE; m_satAskedAt[l] = 0.0; }
	if (TheTerrainRenderObject != nullptr) {
		TheTerrainRenderObject->streamSetRoads(nullptr, -1);	// the next map draws its own roads
	}
	for (size_t i = 0; i < m_overlayLines.size(); ++i) {
		if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_overlayLines[i]);
	}
	m_overlayLines.clear();
	m_active = FALSE;
	m_vehicleID = INVALID_ID;
	sendMessage(M_CLOSE, std::string());
	m_hasSession = FALSE;
	dropChunks();
	m_state = m_connected ? STATE_READY : STATE_OFFLINE;
	setStatus(m_connected ? L"Type a place and press Search." : L"The world server is not running.");
}

/** Move the window by (dcx, dcy) chunks - one in a small window, as many as bring the camera back to the middle in
the big one - and everything in the game the opposite way, in one logic frame. */
void GXWorldStream::shiftWorld(Int dcx, Int dcy)
{
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr) return;
	const double t0 = wsNow();
	const Real dx = dcx * m_n * MAP_XY_FACTOR, dy = dcy * m_n * MAP_XY_FACTOR;

	// 1. the ground: slide it, then write the strip that came in from the chunks already in memory
	map->streamScroll(dcx * m_n, dcy * m_n);
	const double tHeights = wsNow();
	if (TheAI != nullptr && TheAI->pathfinder() != nullptr) TheAI->pathfinder()->shiftTerrainCache(dcx * m_n, dcy * m_n);
	const double tCache = wsNow();
	// ZeroHourEarth 21/11/2026: the drawn terrain slides with the map (its ring origin; HeightMapRenderObjClass::
	// streamShiftDrawn) - only the cells that came in and the seams are written again, not the whole window (~56 ms)
	const Bool drawnSlid = TheTerrainRenderObject != nullptr && TheTerrainRenderObject->streamShiftDrawn(dcx * m_n, dcy * m_n);
	static const Bool s_traceScroll = getenv("ZHE_TRACE") != nullptr;
	if (s_traceScroll) wsLog("shift scroll: heights %.1f, path cache %.1f, drawn %.1f ms", (tHeights - t0) * 1000.0,
		(tCache - tHeights) * 1000.0, (wsNow() - tCache) * 1000.0);
	const size_t cellsBefore = m_terrainCells.size();
	for (size_t k = 0; k < cellsBefore; ++k) {		// still waiting: the same ground at its new cells
		IRegion2D &r = m_terrainCells[k];
		r.lo.x -= dcx * m_n; r.hi.x -= dcx * m_n; r.lo.y -= dcy * m_n; r.hi.y -= dcy * m_n;
	}
	// (and the slices of the last strip not written yet: theirs too - those slid off the map are dropped, the rest clipped)
	{
		const Int mw = map->getXExtent(), mh = map->getYExtent();
		std::deque<IRegion2D> kept;
		for (size_t k = 0; k < m_terrainSlices.size(); ++k) {
			IRegion2D r = m_terrainSlices[k];
			r.lo.x -= dcx * m_n; r.hi.x -= dcx * m_n; r.lo.y -= dcy * m_n; r.hi.y -= dcy * m_n;
			if (r.lo.x < 0) r.lo.x = 0;
			if (r.lo.y < 0) r.lo.y = 0;
			if (r.hi.x > mw - 1) r.hi.x = mw - 1;
			if (r.hi.y > mh - 1) r.hi.y = mh - 1;
			if (r.lo.x <= r.hi.x && r.lo.y <= r.hi.y) kept.push_back(r);
		}
		m_terrainSlices.swap(kept);
	}
	const double tScroll = wsNow();
	m_winCx += dcx;
	m_winCy += dcy;
	Int written = 0, missing = 0;
	double depopMs = 0.0, farMs = 0.0, applyMs = 0.0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		Chunk *c = it->second;
		if (!inWindow(c->cx, c->cy)) {
			const double a = wsNow();
			if (c->populated) depopulate(c);
			const double b = wsNow();
			retireFarModels(c);
			depopMs += b - a;
			farMs += wsNow() - b;
			c->applied = FALSE;
		} else if (!c->applied) {
			const double a = wsNow();
			applyTerrain(c, map);
			applyMs += wsNow() - a;
			++written;
		}
	}
	if (s_traceScroll) wsLog("shift strip: depopulate %.1f, far models %.1f, apply %.1f ms", depopMs * 1000.0, farMs * 1000.0, applyMs * 1000.0);
	missing = m_window * m_window - windowChunksPresent();
	if (drawnSlid) {
		// the strip's chunks each asked for their cells: one rectangle per side instead (with the margin applyTerrain
		// gives: a vertex takes its normal from its neighbours), and the far side's seam, whose neighbours went
		m_terrainCells.resize(cellsBefore);
		const Int W = map->getXExtent(), H = map->getYExtent(), sx = dcx * m_n, sy = dcy * m_n;
		IRegion2D r;
		if (sx != 0) {
			r.lo.y = 0; r.hi.y = H - 1;
			if (sx > 0) { r.lo.x = W - 1 - sx - 3; r.hi.x = W - 1; } else { r.lo.x = 0; r.hi.x = -sx + 2; }
			m_terrainCells.push_back(r);
			if (sx > 0) { r.lo.x = 0; r.hi.x = 2; } else { r.lo.x = W - 3; r.hi.x = W - 1; }
			m_terrainCells.push_back(r);
		}
		if (sy != 0) {
			r.lo.x = 0; r.hi.x = W - 1;
			if (sy > 0) { r.lo.y = H - 1 - sy - 3; r.hi.y = H - 1; } else { r.lo.y = 0; r.hi.y = -sy + 2; }
			m_terrainCells.push_back(r);
			if (sy > 0) { r.lo.y = 0; r.hi.y = 2; } else { r.lo.y = H - 3; r.hi.y = H - 1; }
			m_terrainCells.push_back(r);
		}
	}
	const double tStrip = wsNow();

	// 2. everything that has a position
	Object *vehicle = findVehicle();
	const Bool wasFollowing = followingVehicle();
	// every unit on its way somewhere: its goal is a point of the window, which moves with the ground too (else it
	// would keep heading for the old spot - the same place on screen, the middle of the camera)
	std::vector<std::pair<ObjectID, Coord3D> > goals;
	// (not a zombie: it hunts again after the shift; not a unit in a fight: its target moves with it, and a move order
	// would call the attack off)
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		AIUpdateInterface *ai = obj->getAIUpdateInterface();
		if (ai != nullptr && ai->isMoving() && ai->getGoalPosition() != nullptr && !ai->isAttacking() &&
				!inPocket(obj->getPosition()) && m_zByObject.find(obj->getID()) == m_zByObject.end()) {
			goals.push_back(std::make_pair(obj->getID(), *ai->getGoalPosition()));
		}
	}
	for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
		Coord3D pos = *obj->getPosition();
		if (inPocket(&pos)) continue;		// the pocket is no place of the world: it stays where it is
		pos.x -= dx;
		pos.y -= dy;
		obj->setPosition(&pos);
		// (4/12/2026, the owner: a nuke fired before the shift landed where the window had been - a rocket or shell in
		// flight keeps its target and path in world units: they move with the ground too)
		ProjectileUpdateInterface *pui = obj->getProjectileUpdateInterface();
		if (pui != nullptr) pui->gxShiftWorld(dx, dy);
	}
	moveFarModels(dx, dy);
	if (TheTacticalView != nullptr) {
		TheTacticalView->setStreamLimit(nullptr);		// a jump by a chunk, not a step toward the edge; set again next frame
		m_limitSet = FALSE;
		Coord3D look = TheTacticalView->getPosition();
		look.x -= dx;
		look.y -= dy;
		look.z = TheTerrainLogic->getGroundHeight(look.x, look.y);
		TheTacticalView->lookAt(&look);
		if (vehicle != nullptr && wasFollowing) {		// locked again only if it was (the player may have let it go)
			TheTacticalView->setCameraLock(vehicle->getID());
		}
	}
	if (m_haveLastFocus) {
		m_lastFocus.x -= dx;
		m_lastFocus.y -= dy;
	}
	// the black world: what was explored slides with the ground; laid again when the objects' looks have moved too
	if (m_settings.worldView == GXWorldSettings::VIEW_BLACK && ThePartitionManager != nullptr && ThePlayerList->getLocalPlayer() != nullptr) {
		ThePartitionManager->gxShiftShroud(ThePlayerList->getLocalPlayer()->getPlayerIndex(), dx, dy);
		m_shroudReapplyAt[0] = TheGameLogic->getFrame() + 2;
		m_shroudReapplyAt[1] = TheGameLogic->getFrame() + 20;
	}

	// 3. the bridges (their logic does not move with the objects: they are built again where they are now), the
	// terrain picture and the pathfinder (cells moved under every object), the roads, the radar
	const double tObjects = wsNow();
	m_waterDirty = TRUE;		// every water area moved with the ground
	// (the drawn shore slides with it, when the drawn terrain did and nothing asked for a whole scan since the last build)
	if (drawnSlid && (!m_waterFull || m_waterShiftOnly)) {
		m_waterShiftOnly = TRUE;
		m_waterShiftDx += dcx * m_n;
		m_waterShiftDy += dcy * m_n;
	} else {
		m_waterShiftOnly = FALSE;
	}
	m_waterFull = TRUE;
	rebuildBridges(TRUE);
	const double tBridges = wsNow();
	m_terrainAll = !drawnSlid;		// every cell moved: the whole drawn terrain is rebuilt, unless it slid with the map
	++m_roadSerial;					// road pieces on their way from the worker were made for the window before the shift
	++m_roadEpoch;
	terrainChanged(TRUE);
	m_pathsDirty = FALSE;
	m_pathsFull = FALSE;
	const double tPathsDone = wsNow();
	updateObjectRing();
	for (size_t g = 0; g < goals.size(); ++g) {
		Object *obj = TheGameLogic->findObjectByID(goals[g].first);
		if (obj == nullptr || obj->getAIUpdateInterface() == nullptr) continue;
		Coord3D goal = goals[g].second;
		goal.x -= dx;
		goal.y -= dy;
		obj->getAIUpdateInterface()->aiMoveToPosition(&goal, CMD_FROM_AI);
	}
	// the zombie run: the horde the window left behind is not parked - it comes on from the window's edge (a chunk
	// inside, out of sight that far back), and every zombie hunts again at once
	if (m_zActive) {
		const Real extent = m_window * m_n * MAP_XY_FACTOR, inset = m_n * MAP_XY_FACTOR;
		for (std::map<ObjectID, Int>::iterator it = m_zByObject.begin(); it != m_zByObject.end(); ++it) {
			Object *z = TheGameLogic->findObjectByID(it->first);
			if (z == nullptr || z->isEffectivelyDead()) continue;
			Coord3D p = *z->getPosition();
			const Bool out = p.x < 0.0f || p.y < 0.0f || p.x >= extent || p.y >= extent;
			if (out) {
				p.x = p.x < inset ? inset : p.x > extent - inset ? extent - inset : p.x;
				p.y = p.y < inset ? inset : p.y > extent - inset ? extent - inset : p.y;
				p.z = TheTerrainLogic->getGroundHeight(p.x, p.y);
				z->setPosition(&p);
			}
			if (z->getAIUpdateInterface() != nullptr) z->getAIUpdateInterface()->aiHunt(CMD_FROM_AI);
		}
	}
	// the traffic: laid on the roads again (a car outside the window goes: traffic is never parked); the train's track
	trafficAfterShift();
	trainShift(dx, dy);
	// units the window left behind are kept off the map (they would be pulled back onto it and hurt), and the ones
	// the window came back to stand again where they stood
	parkUnitsOutside();
	restoreParkedUnits();
	pocketRestore();
	// the drawn roads move with the ground now; the strip that came in gets its roads a moment later
	const double tTerrain = wsNow();
	if (TheTerrainRenderObject != nullptr) TheTerrainRenderObject->streamTranslateRoads(-dx, -dy);
	rebuildTrees();			// they moved with the ground, and the far ones are thinned around the new middle
	redrawCraterScorches(-dx, -dy);	// scorch marks do not move with the ground by themselves: moved, the craters' laid again
	m_roadsDirty = TRUE;
	m_roadDue = tTerrain + kShiftRoadDelay;
	const double tRoads = wsNow();
	refreshRadar();
	const double tRadar = wsNow();
	GXHorizon::setWindow(m_n * MAP_XY_FACTOR, m_n, m_winCx, m_winCy);		// the far land moves with the ground
	updateHorizon();

	// 4. park what is far behind (kept for the way back), ask for what is ahead
	Int parked = 0;
	for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end();) {
		Chunk *c = it->second;
		if (c->cx < m_winCx - kKeepRing || c->cx >= m_winCx + m_window + kKeepRing ||
				c->cy < m_winCy - kKeepRing || c->cy >= m_winCy + m_window + kKeepRing) {
			it = m_chunks.erase(it);
			parkChunk(c);
			++parked;
		} else {
			++it;
		}
	}
	requestAround(kPrefetchRing);
	++m_shifts;
	wsLog("shift %d (%+d,%+d): window at %d,%d, strip %d chunk(s) written, %d missing, %d bridge(s), %d water area(s) (%.1f ms), "
		"%d trees (%.1f ms), memory %d + %d parked (%d parked now, %d taken back, %d asked again), %.1f ms "
		"(scroll %.1f, strip %.1f, objects %.1f, bridges %.1f, visual %.1f, paths %.1f, units %.1f, roads moved %.1f, radar %.1f, "
		"horizon and chunks %.1f)",
		m_shifts, dcx, dcy, m_winCx, m_winCy, written, missing, m_bridges, (Int)m_waterTriggers.size(), m_lastWaterMs,
		m_treesDrawn, m_lastTreeMs,
		(Int)m_chunks.size(), (Int)m_parked.size(), parked, m_unparked, m_rerequested, (wsNow() - t0) * 1000.0,
		(tScroll - t0) * 1000.0, (tStrip - tScroll) * 1000.0, (tObjects - tStrip) * 1000.0, (tBridges - tObjects) * 1000.0,
		m_lastVisualMs, m_lastPathMs, (tTerrain - tPathsDone) * 1000.0, (tRoads - tTerrain) * 1000.0, (tRadar - tRoads) * 1000.0,
		(wsNow() - tRadar) * 1000.0);
	wsLog("shift %d: chunks written in %.1f ms heights (craters too), %.1f ground, %.1f blend, %.1f cliffs", m_shifts,
		m_applyMs[0], m_applyMs[1], m_applyMs[2], m_applyMs[3]);
	m_applyMs[0] = m_applyMs[1] = m_applyMs[2] = m_applyMs[3] = 0.0;
}

void GXWorldStream::logicUpdate()
{
	const double w0 = wsNow();
	m_cost = FrameCost();
	logicUpdateBody();
	const double whole = (wsNow() - w0) * 1000.0;
	m_cost.rest = whole - m_cost.total;		// what came after the measured part (camera, driving, the zombies)
	m_cost.total = whole;
	m_logicMsSinceDraw += whole;
	++m_logicFramesSinceDraw;
	if (whole > m_worstCost.total) m_worstCost = m_cost;
}

void GXWorldStream::logicUpdateBody()
{
	const double c0 = wsNow();
	pump();
	m_cost.pump = (wsNow() - c0) * 1000.0;
	if (!m_active) return;
	WorldHeightMap *map = TheTerrainVisual != nullptr ? TheTerrainVisual->getLogicHeightMap() : nullptr;
	if (map == nullptr) return;
	handleKeys();
	driveWithKeys();
	if (!m_terrainSlices.empty()) flushTerrainSlices(1);		// the last shift's strip, a slice a frame
	// the minimap: its satellite round the window's middle, its picture again at most twice a second when it changed
	{
		static const Bool s_miniOff = getenv("ZHE_MINIMAP") != nullptr && getenv("ZHE_MINIMAP")[0] == '0';
		if (!s_miniOff) {
			askMinimapSatellite();
			if (m_minimapDirty && wsNow() - m_minimapAt > 0.5) composeMinimap();
		}
	}

	// chunks that arrived after their place came into the window (the big window: nearest the camera first - it fills
	// in while the game runs), written in until kApplyBudgetMs of this frame is spent
	Bool late = FALSE;
	Bool fullPaths = FALSE;		// the pathfinder could not take a chunk in place, or a bridge came: all of it, soon
	const double c1 = wsNow();
	std::vector<Chunk *> placed;
	{
		std::vector<std::pair<Int, Chunk *> > due;
		for (std::map<ChunkKey, Chunk *>::iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
			Chunk *c = it->second;
			if (!c->applied && inWindow(c->cx, c->cy)) due.push_back(std::make_pair(bigWindow() ? focusDistance(c) : 0, c));
		}
		if (bigWindow() && due.size() > 1) {
			std::stable_sort(due.begin(), due.end(),
				[](const std::pair<Int, Chunk *> &a, const std::pair<Int, Chunk *> &b) { return a.first < b.first; });
		}
		for (size_t k = 0; k < due.size(); ++k) {
			if (k > 0 && bigWindow() && (Int)k >= kLatePerFrame) break;
			if (k > 0 && (wsNow() - c1) * 1000.0 >= kApplyBudgetMs) break;
			Chunk *c = due[k].second;
			applyTerrain(c, map);
			if (!objectsNearOnly() || objectRingDistance(c) <= kObjectRing) populate(c);
			placed.push_back(c);
			late = TRUE;
		}
	}
	m_cost.lateChunks = (Int)placed.size();
	// ZeroHourEarth 4/12/2026: a late chunk past the road ring draws no road - the roads are not rebuilt for it (a whole
	// rebuild of a city's roads is 70-140 ms on this thread; most chunks of a filling window lie past the ring)
	Bool lateRoads = FALSE;
	for (size_t k = 0; k < placed.size() && !lateRoads; ++k) {
		lateRoads = !bigWindow() || focusDistance(placed[k]) <= kRoadRing;
	}
	double now = wsNow();
	m_cost.late = (now - c1) * 1000.0;
	if (late) {
		// the water first: the pathfinder classifies the cells under water as water
		if (m_waterDirty) rebuildWater();
		const double cw = wsNow();
		m_cost.water = (cw - now) * 1000.0;
		// the pathfinder: the new chunks' own cells, in place (a rebuild of all of it took 160-230 ms of one frame)
		Pathfinder *pf = TheAI != nullptr ? TheAI->pathfinder() : nullptr;
		for (size_t k = 0; k < placed.size() && pf != nullptr; ++k) {
			const Chunk *c = placed[k];
			IRegion2D cells;
			cells.lo.x = (c->cx - m_winCx) * m_n; cells.hi.x = cells.lo.x + m_n - 1;
			cells.lo.y = (c->cy - m_winCy) * m_n; cells.hi.y = cells.lo.y + m_n - 1;
			if (!pf->gxUpdateTerrainRegion(cells)) {
				pf->invalidateTerrainCache(&cells);
				fullPaths = TRUE;
				m_pathsFull = TRUE;
			}
		}
		const double cp = wsNow();
		m_cost.paths = (cp - cw) * 1000.0;
		// a bridge may have come with a chunk: each is a layer of the pathfinder, which is then rebuilt whole a moment
		// later, once for all the chunks coming now
		if (rebuildBridges(FALSE)) fullPaths = TRUE;
		m_cost.bridges = (wsNow() - cp) * 1000.0;
		now = wsNow();
		if (fullPaths) {
			if (!m_pathsDirty) m_pathsDue = now + (bigWindow() ? kPathDelay : 0.0);
			m_pathsDirty = TRUE;
		}
	}
	// the camera went to another chunk of the big window: the town, the roads, the trees and the bridges follow it
	if (bigWindow()) {
		Int fx, fy;
		Int rx, ry, lead;
		objectRingCentre(&rx, &ry, &lead);
		if (focusChunk(&fx, &fy) && (fx != m_focusCx || fy != m_focusCy)) {
			const double r0 = wsNow();
			updateObjectRing();
			m_cost.ring = (wsNow() - r0) * 1000.0;
			if (rebuildBridges(FALSE)) {
				if (!m_pathsDirty) m_pathsDue = now;
				m_pathsDirty = TRUE;
			}
			const Int rdx = fx - m_roadFocusCx, rdy = fy - m_roadFocusCy;
			if ((rdx < 0 ? -rdx : rdx) >= kRoadMoveChunks || (rdy < 0 ? -rdy : rdy) >= kRoadMoveChunks) {
				if (!m_roadsDirty) m_roadDue = now + kRoadDebounce;
				m_roadsDirty = TRUE;
			}
			if (!m_treesDirty) m_treesDue = now + kRoadDebounce;
			m_treesDirty = TRUE;
		} else if (rx != m_ringCx || ry != m_ringCy) {
			// the same focus chunk, but the point ahead its town stands round moved (a turn, a change of speed)
			const double r0 = wsNow();
			updateObjectRing();
			m_cost.ring = (wsNow() - r0) * 1000.0;
		}
	}
	const Bool paths = m_pathsDirty && now >= m_pathsDue;
	if (paths) {
		m_pathsDirty = FALSE;
		m_pathsLayersOnly = !m_pathsFull;		// (read by terrainChanged, which clears it)
		m_pathsFull = FALSE;
	}
	m_cost.fullPaths = paths;
	const double c3 = wsNow();
	if (late || paths || m_terrainDirty) {
		// ZeroHourEarth 27/11/2026: late chunks only (no shift, no pathfinder): their drawn terrain gathered for up to
		// kTerrainBatch s or 6 chunks (a whole rebuild past 8), one rebuild instead of one a chunk while the window fills
		const Bool lateOnly = !paths && !m_terrainAll && !m_terrainNow && m_terrainCells.size() < 16;
		if (m_terrainBatchSince <= 0.0) m_terrainBatchSince = now;
		if (!lateOnly || now - m_terrainBatchSince >= kTerrainBatch) {
			terrainChanged(paths);
			m_terrainBatchSince = 0.0;
		}
	}
	const double c4 = wsNow();
	m_cost.terrain = (c4 - c3) * 1000.0;
	if (late) {
		// ZeroHourEarth 27/11/2026: while the window fills in a burst (after a jump on its middle: hundreds of chunks), the
		// roads are rebuilt once a second, not four times (20-60 ms each: 2.5 s of the frames after one jump)
		const Bool burst = m_window * m_window - windowChunksPresent() > 40;
		if (lateRoads) {
			if (!m_roadsDirty) m_roadDue = m_lastRoadBuild + (burst ? kRoadDebounceBurst : kRoadDebounce);
			m_roadsDirty = TRUE;
		}
		m_radarDirty = TRUE;
	}
	if (m_roadsDirty && now >= m_roadDue) rebuildRoads();
	collectRoads();
	const double c5 = wsNow();
	m_cost.roads = (c5 - c4) * 1000.0;
	if (late && !m_treesDirty) {
		m_treesDirty = TRUE;
		m_treesDue = now + kRoadDebounce;		// several chunks often come together
	}
	if (m_treesDirty && now >= m_treesDue) rebuildTrees();
	const double c6 = wsNow();
	m_cost.trees = (c6 - c5) * 1000.0;
	if (m_radarDirty && now - m_lastRadar >= kRadarInterval) refreshRadar();
	m_cost.radar = (wsNow() - c6) * 1000.0;
	m_cost.total = (wsNow() - c0) * 1000.0;
	if (now - m_lastRetry >= 1.0) {
		m_lastRetry = now;
		retryIncomplete();
	}
	for (Int k = 0; k < 2; ++k) {
		if (m_shroudReapplyAt[k] != 0 && TheGameLogic->getFrame() >= m_shroudReapplyAt[k]) {
			m_shroudReapplyAt[k] = 0;
			if (ThePartitionManager != nullptr && ThePlayerList->getLocalPlayer() != nullptr) {
				ThePartitionManager->gxReapplyShroud(ThePlayerList->getLocalPlayer()->getPlayerIndex());
			}
		}
	}

	Object *vehicle = findVehicle();
	if (m_cameraFrames > 0 && --m_cameraFrames == 0 && TheTacticalView != nullptr) {
		const Bool follow = vehicle != nullptr && m_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE && m_settings.followCamera;
		if (vehicle != nullptr) TheTacticalView->lookAt(vehicle->getPosition());
		// the wanted height AND the zoom itself: a locked camera counts as scripted movement, and the view then takes
		// its current height (the game start's maximum) as the wanted one - it would never come down
		const Real height = vehicle != nullptr ? kStartCameraHeight : kRtsCameraHeight;
		TheTacticalView->setHeightAboveGround(height);
		const Real maxHeight = TheTacticalView->getMaxHeightAboveGround();
		if (maxHeight > 1.0f) TheTacticalView->setZoom((height < maxHeight ? height : maxHeight) / maxHeight);
		if (follow) TheTacticalView->setCameraLock(vehicle->getID());
		static const char *s_free = getenv("ZHE_FREECAM");
		if (s_free != nullptr && s_free[0] == '1') setFreeCamera(TRUE);
		// ZHE_CAMHEIGHT=<units> / ZHE_CAMPITCH=<degrees>: test aids - a far, flat look at the window's edge
		static const char *s_camHeight = getenv("ZHE_CAMHEIGHT");
		if (s_camHeight != nullptr && atof(s_camHeight) > 0.0) {
			const Real wanted = (Real)atof(s_camHeight);
			TheTacticalView->setHeightAboveGround(wanted);
			const Real maxH = TheTacticalView->getMaxHeightAboveGround();
			if (maxH > 1.0f) TheTacticalView->setZoom((wanted < maxH ? wanted : maxH) / maxH);
		}
		static const char *s_camPitch = getenv("ZHE_CAMPITCH");
		if (s_camPitch != nullptr && atof(s_camPitch) > 0.0) TheTacticalView->setPitch((Real)atof(s_camPitch) * 3.14159265f / 180.0f);
		// ZHE_LOOKBRIDGE=1: a test aid - the camera starts over the bridge nearest the middle of the window
		static const char *s_lookBridge = getenv("ZHE_LOOKBRIDGE");
		if (s_lookBridge != nullptr && s_lookBridge[0] == '1' && m_bridges > 0 && !follow) {
			Coord3D at = m_firstBridge;
			at.z = TheTerrainLogic->getGroundHeight(at.x, at.y);
			TheTacticalView->lookAt(&at);
			TheTacticalView->setHeightAboveGround(450.0f);
			const Real maxH = TheTacticalView->getMaxHeightAboveGround();
			if (maxH > 1.0f) TheTacticalView->setZoom(450.0f / maxH);
		}
	}

	// ZHE_HOLDHEIGHT=<units>: a test aid - the camera held this high over the ground once the start's camera is set (the
	// wheel past the ceiling's band can not be driven by a test); logged when it first holds
	{
		static const char *s_hold = getenv("ZHE_HOLDHEIGHT");
		if (s_hold != nullptr && atof(s_hold) > 0.0 && TheTacticalView != nullptr && m_cameraFrames == 0) {
			const Real want = (Real)atof(s_hold);
			if (fabsf(TheTacticalView->getHeightAboveGround() - want) > 20.0f) {
				// (setZoom takes a share of the zoom's reference height, not of the ceiling)
				const Real ref = TheTacticalView->getZoomReferenceHeight();
				if (ref > 1.0f) TheTacticalView->setZoom(want / ref);
				TheTacticalView->setHeightAboveGround(want);
				const Real maxH = TheTacticalView->getMaxHeightAboveGround();
				static Int s_said = 0;
				if (s_said++ < 3) fprintf(stderr, "[WORLD] hold height %.0f: now %.0f (max %.0f)\n", want, TheTacticalView->getHeightAboveGround(), maxH);
			}
		}
	}

	// ZHE_AUTOPAN=<degrees>: the camera glides that way (0 = east, 90 = north) at about 40 m/s - a test aid: the
	// window must follow the camera with nobody at the mouse.
	static const char *s_pan = getenv("ZHE_AUTOPAN");
	if (s_pan != nullptr && s_pan[0] != '\0' && TheTacticalView != nullptr && m_cameraFrames == 0 &&
			!followingVehicle()) {
		// ZHE_AUTOPANSPEED=<units/s> (default 160); ZHE_AUTOPANBACK=<s>: turn round after that long (the way back
		// must find the world it left)
		static const char *s_panSpeed = getenv("ZHE_AUTOPANSPEED");
		static const char *s_panBack = getenv("ZHE_AUTOPANBACK");
		static UnsignedInt s_panFrames = 0;
		++s_panFrames;
		Real heading = (Real)atof(s_pan) * 3.14159265f / 180.0f;
		if (s_panBack != nullptr && atof(s_panBack) > 0.0 && s_panFrames > (UnsignedInt)(atof(s_panBack) * LOGICFRAMES_PER_SECOND)) {
			heading += 3.14159265f;
		}
		const Real unitsPerSecond = s_panSpeed != nullptr && atof(s_panSpeed) > 0.0 ? (Real)atof(s_panSpeed) : 160.0f;
		const Real speed = unitsPerSecond / (Real)(Int)LOGICFRAMES_PER_SECOND;	// units per logic frame (4 units = 1 m)
		Coord3D look = TheTacticalView->getPosition();
		look.x += cosf(heading) * speed;
		look.y += sinf(heading) * speed;
		look.z = TheTerrainLogic->getGroundHeight(look.x, look.y);
		TheTacticalView->lookAt(&look);
	}

	Coord3D focus;
	Real heading = 0.0f;
	// the camera sent into the pocket (a hotkey to a building there, a radar event of its): back where it was - the
	// window must never go there (it would stream the land 100 km off)
	if (focusPoint(&focus, &heading) && inPocket(&focus) && TheTacticalView != nullptr) {
		Coord3D back = m_lastFocus;
		if (!m_haveLastFocus || inPocket(&back)) {
			back.x = back.y = 0.5f * m_window * m_n * MAP_XY_FACTOR;		// the window's middle
		}
		back.z = TheTerrainLogic->getGroundHeight(back.x, back.y);
		TheTacticalView->lookAt(&back);
		wsLog("pocket: the camera was sent into the pocket - back in the window");
	}
	if (focusPoint(&focus, &heading)) {
		const Real chunkUnits = m_n * MAP_XY_FACTOR;
		const Int mid = m_window / 2;
		const Real lo = (mid - kShiftHysteresis) * chunkUnits, hi = (mid + 1 + kShiftHysteresis) * chunkUnits;
		// a side shifts only when every chunk it brings in is in memory (else the ground there would be the old edge
		// stretched); until then the camera is held short of it and the chunks are asked for (nearest first)
		Bool readyE = TRUE, readyW = TRUE, readyN = TRUE, readyS = TRUE;
		Bool forcedShift = FALSE;		// the followed unit at the window's very edge: shifted without its strip
		Int dcx = 0, dcy = 0;
		// ZeroHourEarth 25/11/2026: A JUMP (the district map's click, a far lookAt): the camera a whole window or more
		// past the window. It went one chunk a shift, each waiting for its strip - over 80 shifts for 14 km, the map held
		// 12 s and more. Now every chunk of the window there is asked for, and once they are all in memory the window
		// moves there in one shift (the camera waits outside meanwhile: the map covers it)
		const Int jfx = REAL_TO_INT_FLOOR(focus.x / chunkUnits), jfy = REAL_TO_INT_FLOOR(focus.y / chunkUnits);
		const Int jx = jfx - mid, jy = jfy - mid;
		// THE FRONTLINE's fixed battlefield (28/11/2026): the window never moves; the camera is held inside it
		const Bool locked = m_settings.lockedWindow();
		const Bool jumping = !locked && (abs(jx) > m_window || abs(jy) > m_window);
		if (locked) {
			// (nothing moves: updateCameraLimit below keeps the camera in)
		} else if (jumping) {
			// ZeroHourEarth 27/11/2026: the move waits for the new window's MIDDLE only (kJumpRing, 9 x 9 chunks), not
			// all of it (625 at 4 km, 2601 at 8 km: ~50 s where the region is not made ahead yet); the rest comes as late
			// chunks, nearest the camera first, flat meanwhile (flattenMissing). stripReady still asks for all of it.
			const Bool all = stripReady(jx, jy);
			if (all || jumpCentreReady(jx, jy)) {
				if (m_jumpAskedAt <= 0.0) m_jumpAskedAt = wsNow();
				wsLog("jump: the window moves %d,%d chunks at once (%s, %.1f s after it was asked for)", jx, jy,
					all ? "all of it in" : "its middle in", wsNow() - m_jumpAskedAt);
				m_jumpAskedAt = 0.0;
				shiftWorld(jx, jy);
				if (!all) flattenMissing();
				focusPoint(&focus, &heading);
			} else if (m_jumpAskedAt <= 0.0) {
				m_jumpAskedAt = wsNow();
			}
		} else if (bigWindow()) {
			// the big window: nothing moves while the camera is more than kEdgeMargin chunks from every edge; past that,
			// the shift brings its chunk back to the middle - once every chunk that shift brings in is in memory
			const Int fx = REAL_TO_INT_FLOOR(focus.x / chunkUnits), fy = REAL_TO_INT_FLOOR(focus.y / chunkUnits);
			dcx = (fx >= m_window - kEdgeMargin || fx < kEdgeMargin) ? fx - mid : 0;
			dcy = (fy >= m_window - kEdgeMargin || fy < kEdgeMargin) ? fy - mid : 0;
			if (m_zActive && (dcx != 0 || dcy != 0)) {
				// the zombie run: a shorter step (more of the horde stays in the window), and none in a fight - while
				// zombies are close the shift waits, unless the camera is right at the edge
				const Int step = kZombieShiftStep;
				dcx = dcx > step ? step : dcx < -step ? -step : dcx;
				dcy = dcy > step ? step : dcy < -step ? -step : dcy;
				const Bool atEdge = fx < 2 || fy < 2 || fx >= m_window - 2 || fy >= m_window - 2;
				if (!atEdge && zombiesNear(focus, kZombieFightRadius) > kZombieFightCount) dcx = dcy = 0;
			}
			if (dcx != 0 && !stripReady(dcx, 0)) { (dcx > 0 ? readyE : readyW) = FALSE; }
			if (dcy != 0 && !stripReady(0, dcy)) { (dcy > 0 ? readyN : readyS) = FALSE; }
			// ZeroHourEarth 28/11/2026: a unit played as or followed cannot be held as the camera is - a jet outruns the
			// server. At the window's last chunk the shift goes on without its strip: what has not come yet is flat until
			// it does (as after a jump), else the unit would leave the window (and be parked off it)
			if (followedUnit() != nullptr) {
				const Bool lastE = fx >= m_window - 1, lastW = fx < 1, lastN = fy >= m_window - 1, lastS = fy < 1;
				if (dcx > 0 && !readyE && lastE) { readyE = TRUE; forcedShift = TRUE; }
				if (dcx < 0 && !readyW && lastW) { readyW = TRUE; forcedShift = TRUE; }
				if (dcy > 0 && !readyN && lastN) { readyN = TRUE; forcedShift = TRUE; }
				if (dcy < 0 && !readyS && lastS) { readyS = TRUE; forcedShift = TRUE; }
			}
		} else {
			readyE = stripReady(1, 0); readyW = stripReady(-1, 0); readyN = stripReady(0, 1); readyS = stripReady(0, -1);
			dcx = focus.x > hi ? 1 : focus.x < lo ? -1 : 0;
			dcy = focus.y > hi ? 1 : focus.y < lo ? -1 : 0;
		}
		const Bool wantedShift = dcx != 0 || dcy != 0;
		if ((dcx > 0 && !readyE) || (dcx < 0 && !readyW)) dcx = 0;
		if ((dcy > 0 && !readyN) || (dcy < 0 && !readyS)) dcy = 0;
		if (dcx != 0 && dcy != 0 && !stripReady(dcx, dcy) && !forcedShift) dcy = 0;		// the corner chunk: x now, y when it comes
		m_edgeBlocked = (wantedShift && dcx == 0 && dcy == 0) || jumping;
		if (dcx != 0 || dcy != 0) {
			shiftWorld(dcx, dcy);
			if (forcedShift) {
				wsLog("shift: the followed unit at the window's edge - shifted before its strip came");
				flattenMissing();
			}
			focusPoint(&focus, &heading);
		} else {
			updateCameraLimit(readyE, readyW, readyN, readyS);
		}
		// tell the server where we are and where we are heading, about once a second, so it downloads ahead
		const UnsignedInt frame = TheGameLogic->getFrame();
		// held at an edge: four times a second, so the server turns to the chunks under the camera at once
		const UnsignedInt interval = m_edgeBlocked ? (UnsignedInt)LOGICFRAMES_PER_SECOND / 4 : (UnsignedInt)LOGICFRAMES_PER_SECOND;
		if (frame - m_lastPositionFrame >= interval) {
			const Real seconds = (Real)(frame - m_lastPositionFrame) / (Real)(Int)LOGICFRAMES_PER_SECOND;
			m_lastPositionFrame = frame;
			Real speed = 0.0f;		// chunks per second
			if (m_haveLastFocus) {
				const Real mx = focus.x - m_lastFocus.x, my = focus.y - m_lastFocus.y;
				if (mx * mx + my * my > 100.0f) m_focusHeading = atan2f(my, mx);
				if (seconds > 0.0f) speed = sqrtf(mx * mx + my * my) / chunkUnits / seconds;
			}
			m_focusSpeed = speed;
			// the big window: three chunks before the shift point (the followed vehicle: six - it cannot be held back
			// like the camera, so its strip is wanted earlier), the chunks that shift will bring are asked for.
			// ZeroHourEarth 28/11/2026: and as far before it as the centre goes in kStripLeadSeconds (a strip is a few
			// hundred chunks: the server takes ~10 s for it where nothing was made ahead) - a jet's next strip is asked
			// for soon after the last shift, not 3 chunks before the edge
			if (locked) {
				// (no strips: the window stays)
			} else if (bigWindow()) {
				const Int fx = REAL_TO_INT_FLOOR(focus.x / chunkUnits), fy = REAL_TO_INT_FLOOR(focus.y / chunkUnits);
				const Bool followed = followedUnit() != nullptr;
				const Int lead = (Int)ceilf(speed * kStripLeadSeconds);
				const Int most = mid - kEdgeMargin - 1;		// asked for from a chunk past the middle on
				Int ahead = followed ? 6 : 3;
				if (lead > ahead) ahead = lead;
				if (ahead > most) ahead = most > 3 ? most : 3;
				Int east = m_window - kEdgeMargin - mid, west = kEdgeMargin - 1 - mid;
				if (m_zActive) { east = east < kZombieShiftStep ? east : kZombieShiftStep; west = -east; }
				const Int sx = fx >= m_window - kEdgeMargin - ahead ? east : fx < kEdgeMargin + ahead ? west : 0;
				const Int sy = fy >= m_window - kEdgeMargin - ahead ? east : fy < kEdgeMargin + ahead ? west : 0;
				if (sx != 0) stripReady(sx, 0);
				if (sy != 0) stripReady(0, sy);
				if (sx != 0 && sy != 0) stripReady(sx, sy);
			}
			// a fast flight: the next chunks on the way are asked for too, past the prefetch ring
			else if (speed > 0.5f) {
				const Int depth = speed > 2.0f ? 4 : 2;
				const Real hc = cosf(m_focusHeading), hs = sinf(m_focusHeading);
				const Int sx = hc > 0.38f ? 1 : hc < -0.38f ? -1 : 0, sy = hs > 0.38f ? 1 : hs < -0.38f ? -1 : 0;
				const Int r0 = kPrefetchRing;
				if (sx != 0) {
					const Int cx0 = sx > 0 ? m_winCx + m_window + r0 : m_winCx - r0 - depth;
					for (Int cy = m_winCy - r0; cy < m_winCy + m_window + r0; ++cy) requestBlock(cx0, cy, depth, 1);
				}
				if (sy != 0) {
					const Int cy0 = sy > 0 ? m_winCy + m_window + r0 : m_winCy - r0 - depth;
					for (Int d = 0; d < depth; ++d) requestBlock(m_winCx - r0, cy0 + d, m_window + 2 * r0, 1);
				}
			}
			if (followedUnit() == nullptr) {
				heading = m_focusHeading;
			}
			m_lastFocus = focus;
			m_haveLastFocus = TRUE;
			Writer w;
			w.put<double>((double)m_winCx * chunkUnits + focus.x);
			w.put<double>((double)m_winCy * chunkUnits + focus.y);
			w.put<float>(heading);
			sendMessage(M_POSITION, w.b);
			requestAround(kPrefetchRing);
			updateHorizon();
			checkVehicleSelection();
			edgePark();						// the conquest's armies at the edge on their way past it
			parkUnitsOutside();		// a unit that drove off the window's edge by itself
			restoreParkedUnits();
			pocketRestore();

			static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
			// ZHE_PATHTEST=1: can the player's first unit go 250 units each way? (a move order checks exactly this)
			static const Bool s_pathTest = getenv("ZHE_PATHTEST") != nullptr;
			if (s_pathTest && TheAI != nullptr && TheAI->pathfinder() != nullptr && ThePlayerList->getLocalPlayer() != nullptr &&
					(frame / (UnsignedInt)LOGICFRAMES_PER_SECOND) % 3 == 0) {
				for (Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject()) {
					if (obj->getControllingPlayer() != ThePlayerList->getLocalPlayer() || obj->getAIUpdateInterface() == nullptr) continue;
					Pathfinder *pf = TheAI->pathfinder();
					const LocomotorSet &ls = obj->getAIUpdateInterface()->getLocomotorSet();
					const Coord3D *from = obj->getPosition();
					PathfindCell *fc = pf->getClippedCell(TheTerrainLogic->getLayerForDestination(from), from);
					char line[512];
					Int n = snprintf(line, sizeof(line), "pathtest %s at %.0f,%.0f cell type %d zone %d:", obj->getTemplate()->getName().str(),
						from->x, from->y, fc ? (Int)fc->getType() : -1, fc ? (Int)fc->getZone() : -1);
					for (Int d = 0; d < 8 && n < (Int)sizeof(line) - 40; ++d) {
						Coord3D to = *from;
						to.x += 250.0f * cosf(d * 0.785398f);
						to.y += 250.0f * sinf(d * 0.785398f);
						PathfindCell *tc = pf->getClippedCell(TheTerrainLogic->getLayerForDestination(&to), &to);
						const Bool ok = pf->clientSafeQuickDoesPathExist(ls, from, &to);
						const Bool valid = pf->validMovementPosition(false, TheTerrainLogic->getLayerForDestination(&to), ls, &to);
						n += snprintf(line + n, sizeof(line) - n, " [%d: %s%s t%d z%d]", d, ok ? "ok" : "NO", valid ? "" : " invalid",
							tc ? (Int)tc->getType() : -1, tc ? (Int)tc->getZone() : -1);
					}
					wsLog("%s", line);
					// the order a player gives: through the message stream, as the selected unit's move
					static Int s_ordered = 0;
					static const Bool s_send = getenv("ZHE_PATHTEST")[0] == '2';
					if (s_send && s_ordered++ == 1) {
						GameMessage *msg = TheMessageStream->appendMessage(GameMessage::MSG_DO_MOVETO);
						Coord3D to = *from;
						to.x += 250.0f * cosf(1 * 0.785398f);
						to.y += 250.0f * sinf(1 * 0.785398f);
						msg->appendLocationArgument(to);
						wsLog("pathtest: MSG_DO_MOVETO %.0f,%.0f sent (selected: %d)", to.x, to.y, (Int)obj->getDrawable()->isSelected());
					}
					break;
				}
			}
			if (s_trace) {
				double lat = 0, lon = 0;
				latLonAt(focus.x, focus.y, &lat, &lon);
				wsLog("trace: focus %.0f,%.0f (%.5f, %.5f) camera height %.0f pitch %.1f free=%d | vehicle %s | roads %d/%d (%.0f ms)",
					focus.x, focus.y, lat, lon, TheTacticalView != nullptr ? TheTacticalView->getHeightAboveGround() : 0.0f,
					TheTacticalView != nullptr ? TheTacticalView->getPitch() * 180.0f / 3.14159265f : 0.0f, (Int)m_freeCamera,
					vehicle != nullptr ? "yes" : "no", m_roadPieces, m_roadSegments, m_lastRoadMs);
			}

			// ZHE_AUTODRIVE=<degrees>: keep driving the test vehicle on that heading (0 = east, 90 = north). A test
			// aid: the window must keep sliding with nobody at the mouse.
			static const char *s_drive = getenv("ZHE_AUTODRIVE");
			if (s_drive != nullptr && s_drive[0] != '\0' && vehicle != nullptr && vehicle->getAIUpdateInterface() != nullptr) {
				const Coord3D *p = vehicle->getPosition();
				const Real driveHeading = (Real)atof(s_drive) * 3.14159265f / 180.0f;
				Coord3D goal = *p;
				goal.x += cosf(driveHeading) * chunkUnits * 1.6f;
				goal.y += sinf(driveHeading) * chunkUnits * 1.6f;
				goal.z = TheTerrainLogic->getGroundHeight(goal.x, goal.y);
				vehicle->getAIUpdateInterface()->aiMoveToPosition(&goal, CMD_FROM_AI);
			}
		}
	}
	const double cq = wsNow();
	createQueued(24, kCreateBudgetMs);
	createFarQueued(kFarPerFrame, kFarBudgetMs);
	m_cost.create = (wsNow() - cq) * 1000.0;
	m_cost.total += m_cost.create;
	skyNukeUpdate();
	zombieUpdate();
	m_unitView.update();
	m_conquest.update();
	m_frontLine.update();
	m_mapEvents.update();
	battleCratersUpdate();		// the battle's craters (a world that does not shift)
	m_terrainWork.update();
	if (TheGameLogic->getFrame() % 5 == 0) pocketUpdate();		// what the pocketed buildings made, out onto the map
	trafficUpdate();
	trainUpdate();
	ambienceUpdate();
}

// ------------------------------------------------------------------------------------------------ overlay
/** Ctrl+F10 (or the menu's Debug overlay): the chunk borders on the ground - the middle chunk yellow - and a few
lines of text: where the camera looks (GPS), the window, and what is loaded. */
void GXWorldStream::drawOverlay()
{
	slowMotionUpdate();		// the sky nuke's slow motion, in real time (the logic itself is slowed)
	// ZHE_FPSLOG=1: one line a second with the frame times of the drawn frames (this is called once per frame), so
	// two builds can be compared at the same place: frames, mean, 95th percentile, worst, and hitches over 25 / 50 ms
	static const Bool s_fpsLog = getenv("ZHE_FPSLOG") != nullptr && getenv("ZHE_FPSLOG")[0] == '1';
	if (s_fpsLog && m_active) {
		static std::chrono::steady_clock::time_point s_last, s_secondStart;
		static std::vector<double> s_ms;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		if (s_last.time_since_epoch().count() != 0) {
			const double frameMs = std::chrono::duration<double, std::milli>(now - s_last).count();
			s_ms.push_back(frameMs);
			// a slow frame: how much of it was World Exploration's logic, and which part of that (the rest is drawing:
			// a whole rebuild of the drawn terrain shows as a slow frame with little logic)
			// ZHE_HITCHMS=<ms>: the threshold of a [ZHEHITCH] line (100 by default)
			static const double s_hitchMs = getenv("ZHE_HITCHMS") != nullptr && atof(getenv("ZHE_HITCHMS")) > 0.0 ? atof(getenv("ZHE_HITCHMS")) : 100.0;
			if (frameMs > s_hitchMs) {
				const FrameCost &w = m_worstCost;
				fprintf(stderr, "[ZHEHITCH] frame=%.0f ms, logic %d frame(s) %.1f ms; worst: total %.1f pump %.1f late %.1f (%d chunks) "
					"water %.1f paths %.1f bridges %.1f ring %.1f terrain %.1f%s roads %.1f (copy %.1f) trees %.1f radar %.1f "
					"create %.1f rest %.1f; drawn terrain %d partial / %d whole\n",
					frameMs, m_logicFramesSinceDraw, m_logicMsSinceDraw, w.total, w.pump, w.late, w.lateChunks, w.water, w.paths,
					w.bridges, w.ring, w.terrain, w.fullPaths ? " (whole pathfinder)" : "", w.roads, m_lastRoadPrepMs, w.trees,
					w.radar, w.create, w.rest, m_partialTerrain, m_fullTerrain);
				fflush(stderr);
			}
		} else {
			s_secondStart = now;
		}
		s_last = now;
		m_worstCost = FrameCost();
		m_logicMsSinceDraw = 0.0;
		m_logicFramesSinceDraw = 0;
		if (now - s_secondStart >= std::chrono::seconds(1) && !s_ms.empty()) {
			std::vector<double> sorted(s_ms);
			std::sort(sorted.begin(), sorted.end());
			double sum = 0.0;
			Int over25 = 0, over50 = 0;
			for (size_t i = 0; i < sorted.size(); ++i) {
				sum += sorted[i];
				if (sorted[i] > 25.0) ++over25;
				if (sorted[i] > 50.0) ++over50;
			}
			fprintf(stderr, "[ZHEFPS] frames=%d avg=%.1f p95=%.1f max=%.1f over25=%d over50=%d chunks=%d far=%d\n",
				(Int)sorted.size(), sum / sorted.size(), sorted[(sorted.size() * 95) / 100 < sorted.size() ? (sorted.size() * 95) / 100 : sorted.size() - 1],
				sorted.back(), over25, over50, (Int)m_chunks.size(), m_farModels);
			s_ms.clear();
			s_secondStart = now;
		}
	}
	// DARKNESS: a night-blue veil over the drawn world, up to 70 % at 100 - the ground, the town, the units and every
	// chunk that comes later alike, with nothing to recompute; the HUD's text and the control bar are drawn above it
	if (m_active && m_settings.darkness > 0 && TheDisplay != nullptr) {
		const Int d = m_settings.darkness > 100 ? 100 : m_settings.darkness;
		const UnsignedInt alpha = (UnsignedInt)(d * 178 / 100);
		TheDisplay->drawFillRect(0, 0, TheDisplay->getWidth(), TheDisplay->getHeight(), (alpha << 24) | 0x00060A1C);
	}
	if (m_active) GXHorizon::drawCloudPassage();		// (under the HUD's text: drawn first)
	if (m_active) drawZombieHud();
	if (m_active) m_conquest.drawHud(m_settings.debugOverlay);
	if (m_active) m_frontLine.drawHud(m_settings.debugOverlay);
	if (m_active) m_mapEvents.drawHud();
	if (m_active) m_terrainWork.drawHud();
	if (m_active) m_unitView.drawHud();
	// the satellite pictures' licence (CC BY-NC-SA 4.0) asks for their attribution where they are shown
	if (m_active && GXHorizon::satelliteShown() && TheDisplay != nullptr && TheDisplayStringManager != nullptr && TheFontLibrary != nullptr) {
		if (m_satCredit == nullptr) {
			m_satCredit = TheDisplayStringManager->newDisplayString();
			if (m_satCredit != nullptr) {
				m_satCredit->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 10, FALSE));
				m_satCredit->setText(UnicodeString(L"Horizon imagery: Sentinel-2 cloudless 2023 by EOX (s2maps.eu), modified Copernicus Sentinel data, CC BY-NC-SA 4.0"));
			}
		}
		if (m_satCredit != nullptr)
			m_satCredit->draw(TheDisplay->getWidth() - m_satCredit->getWidth() - 10, 72, 0xC0FFFFFF, 0xC0000000);
	}
	// 28/11/2026 (the owner): how high the eye is, while zoomed far out (the far view and the orbit up to the globe)
	{
		const Real metres = m_active ? GXHorizon::eyeHeightMetres() : -1.0f;
		if (metres >= 0.0f && TheDisplay != nullptr && TheDisplayStringManager != nullptr && TheFontLibrary != nullptr) {
			if (m_altitudeText == nullptr) {
				m_altitudeText = TheDisplayStringManager->newDisplayString();
				if (m_altitudeText != nullptr) m_altitudeText->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 14, TRUE));
			}
			// a step a tenth of the height's own order: 2.35 km, 23.5 km, 235 km, 2,350 km
			const Int tens = (Int)(metres / 10.0f + 0.5f);
			if (m_altitudeText != nullptr && tens != m_altitudeShown) {
				m_altitudeShown = tens;
				const Real km = metres / 1000.0f;
				UnicodeString text;
				if (km < 10.0f) text.format(L"Altitude: %.2f km", km);
				else if (km < 100.0f) text.format(L"Altitude: %.1f km", km);
				else if (km < 1000.0f) text.format(L"Altitude: %.0f km", km);
				else text.format(L"Altitude: %d,%03d km", (Int)km / 1000, (Int)km % 1000);
				m_altitudeText->setText(text);
			}
			if (m_altitudeText != nullptr)
				m_altitudeText->draw((TheDisplay->getWidth() - m_altitudeText->getWidth()) / 2, 14, 0xE0FFFFFF, 0xC0000000);
		}
	}
	if (!m_settings.debugOverlay || TheTacticalView == nullptr || TheDisplay == nullptr || TheTerrainLogic == nullptr) return;
	const Real chunkUnits = m_n * MAP_XY_FACTOR;
	const Real size = m_window * chunkUnits;
	const Int mid = m_window / 2;
	const Real step = 4.0f * MAP_XY_FACTOR;
	for (Int axis = 0; axis < 2; ++axis) {
		for (Int k = 0; k <= m_window; ++k) {
			const Real c = k * chunkUnits;
			const Bool middle = (k == mid || k == mid + 1);
			for (Real t = 0.0f; t < size; t += step) {
				Coord3D a, b;
				if (axis == 0) { a.x = c; a.y = t; b.x = c; b.y = t + step; }
				else { a.x = t; a.y = c; b.x = t + step; b.y = c; }
				a.z = TheTerrainLogic->getGroundHeight(a.x, a.y) + 2.0f;
				b.z = TheTerrainLogic->getGroundHeight(b.x, b.y) + 2.0f;
				ICoord2D sa, sb;
				if (TheTacticalView->worldToScreenTriReturn(&a, &sa) != View::WTS_INSIDE_FRUSTUM) continue;
				if (TheTacticalView->worldToScreenTriReturn(&b, &sb) != View::WTS_INSIDE_FRUSTUM) continue;
				const Real along = axis == 0 ? (t + 0.5f * step) : (t + 0.5f * step);
				const Bool onMiddle = middle && along >= mid * chunkUnits && along <= (mid + 1) * chunkUnits;
				TheDisplay->drawLine(sa.x, sa.y, sb.x, sb.y, onMiddle ? 2.0f : 1.0f, onMiddle ? 0xE0FFD000 : 0x9000E0FF);
			}
		}
	}

	if (TheDisplayStringManager == nullptr || TheFontLibrary == nullptr) return;
	Coord3D focus;
	Real heading = 0.0f;
	if (!focusPoint(&focus, &heading)) return;
	double lat = 0, lon = 0;
	latLonAt(focus.x, focus.y, &lat, &lon);
	Int buildings = 0, chunksPresent = windowChunksPresent();
	for (std::map<ChunkKey, Chunk *>::const_iterator it = m_chunks.begin(); it != m_chunks.end(); ++it) {
		const Chunk *c = it->second;
		for (size_t i = 0; i < c->objects.size(); ++i) if (c->objects[i].created != INVALID_ID) ++buildings;
	}
	UnicodeString text[5];
	const std::wstring place = GXWorldUtf8ToWide(m_placeName);
	text[0].format(L"WORLD EXPLORATION  %ls", place.c_str());
	text[1].format(L"GPS %.5f%lc %.5f%lc   window %dx%d at chunk %d,%d   shifts %d", fabs(lat), lat >= 0 ? L'N' : L'S',
		fabs(lon), lon >= 0 ? L'E' : L'W', m_window, m_window, m_winCx + mid, m_winCy + mid, m_shifts);
	text[2].format(L"chunks %d/%d in window, %d near + %d parked, %d coming%ls   buildings %d   road pieces %d (%d segments, %.0f ms)   bridges %d/%d",
		chunksPresent, m_window * m_window, (Int)m_chunks.size(), (Int)m_parked.size(), (Int)m_requested.size(),
		m_edgeBlocked ? L"  [EDGE: waiting for chunks]" : L"", buildings, m_roadPieces, m_roadSegments, m_lastRoadMs,
		m_bridges, m_bridgeCandidates);
	const Bool following = followingVehicle();
	text[3].format(L"camera height %.0f  pitch %.0f deg   %ls%ls", TheTacticalView->getHeightAboveGround(),
		TheTacticalView->getPitch() * 180.0f / 3.14159265f, m_freeCamera ? L"FREE CAMERA (Page Up/Down tilt)" : L"RTS camera",
		following ? L", following the vehicle" : L", the window follows the camera");
	text[4] = UnicodeString(L"Ctrl+F9 free camera   Ctrl+F10 this overlay");
	if (m_overlayLines.empty()) {
		GameFont *font = TheFontLibrary->getFont(AsciiString("Arial"), 12, FALSE);
		for (Int i = 0; i < 5; ++i) {
			DisplayString *s = TheDisplayStringManager->newDisplayString();
			if (s == nullptr) break;
			s->setFont(font);
			m_overlayLines.push_back(s);
		}
	}
	Int y = 40;
	for (size_t i = 0; i < m_overlayLines.size(); ++i) {
		m_overlayLines[i]->setText(text[i]);
		m_overlayLines[i]->draw(12, y, 0xFFFFFFFF, 0xFF000000);
		y += 18;
	}
}

#endif // RTS_ZEROHOUR
