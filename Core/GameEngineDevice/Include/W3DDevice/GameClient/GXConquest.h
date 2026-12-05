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

// FILE: GXConquest.h /////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 23/11/2026 World Exploration: THE CONQUEST MODE (GXWorldSettings::conquest).
// The real towns round the start (worldserver REGION: OSM's named places with their population) belong to the
// Enemy; the player takes them. GXWorldStream owns it and is its host: it knows the window and talks to the server.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "GameClient/GXWorldStream.h"
#include "GameClient/Color.h"

#include <string>
#include <vector>

class DisplayString;
class GameMessage;
class Image;
class TextureClass;
class Object;
class Player;

/** A unit kept off the map (parked) by the window, as the district map sees it. `index` is good until the next park or
restore (the same frame). */
struct GXParkedView
{
	Int index;
	double ax, ay;					///< absolute
	Bool hasGoal;
	double gx, gy;
	Bool selected, infantry, structure;
	Real speed;						///< its top speed, world units a second (0: unknown)
	Int strength;					///< what it weighs in a reckoned fight: its build cost / 250, 1..6
};

/** A building of the player's kept alive off the map while the window is away from it (the pocket), as the district
map sees it. */
struct GXPocketView
{
	ObjectID id;
	double ax, ay;					///< its own place, absolute
	Bool producer;					///< it makes units (a barracks, a factory, an airfield, a command centre)
	Bool defence;						///< it fights (a base defence)
};

/** What the conquest needs from the streaming window (GXWorldStream). Positions the server knows are ABSOLUTE
world units (the session's grid); the game's are the window's, which move with every shift. */
class GXConquestHost
{
public:
	virtual ~GXConquestHost() {}
	/// absolute -> the window; FALSE when the point is not at least `inset` inside it
	virtual Bool conquestToWindow(double ax, double ay, Real inset, Coord3D *out) const = 0;
	virtual void conquestToAbsolute(const Coord3D &p, double *ax, double *ay) const = 0;
	/// the ground round an absolute point is streamed in (its chunks applied): units can stand there
	virtual Bool conquestGroundReady(double ax, double ay, Real radius) const = 0;
	virtual unsigned int conquestSend(unsigned short type, const std::string &body) = 0;
	virtual unsigned int conquestServerProtocol() const = 0;
	virtual void conquestSpawnPoint(double *ax, double *ay) const = 0;
	/// a player's units parked outside the window near an absolute point (remove: they are lost)
	virtual Int conquestParkedNear(double ax, double ay, Real radius, Int playerIndex, Bool remove) = 0;
	virtual void conquestLog(const char *text) = 0;
	/// where the roads (carriageways, not bridges) cross a circle round `mid` (window units): x, y, the road's heading
	/// and its width, four floats each, the main roads first; at most `max`, one a direction
	virtual Int conquestRoadExits(const Coord3D &mid, Real radius, Real *out, Int max) const = 0;
	/// the district map: a player's parked units; one moved on (its march outside the window); a unit in the game sent
	/// to an absolute point (past the window: to its edge, then parked there and marched on)
	virtual void conquestParked(Int playerIndex, std::vector<GXParkedView> &out) const = 0;
	virtual void conquestParkedMove(Int index, double ax, double ay, Bool hasGoal, double gx, double gy) = 0;
	virtual void conquestSendFar(Object *obj, double gx, double gy) = 0;
	/// the district map: a parked unit picked (a click on its army) or not
	virtual void conquestParkedSelect(Int index, Bool selected) = 0;
	/// the player's buildings in the pocket (kept alive off the map while the window is away from them)
	virtual void conquestPocket(Int playerIndex, std::vector<GXPocketView> &out) const = 0;
	/// THE ENEMY'S COMMANDER and the sites: a unit put on the map off the window (parked: made in the game when the
	/// window comes to it), with a goal or none; one taken off (fallen in a reckoned fight); the parked of a player
	/// round a point healed by a fraction of their full health
	virtual void conquestAddParked(Int playerIndex, const char *tmpl, double ax, double ay, Bool hasGoal, double gx, double gy) = 0;
	virtual void conquestParkedRemove(Int index) = 0;
	virtual void conquestHealParked(Int playerIndex, double ax, double ay, Real radius, Real fraction) = 0;
	/// the civilian traffic's cars driving now (not its walkers) - 28/11/2026: GLA's fighters shoot at them
	virtual void conquestTrafficCars(std::vector<Object *> &out) const = 0;
};

class GXConquest
{
public:
	enum { M_REGION = 11, R_REGION = 109 };		// worldserver/server.py, protocol 6
	enum { M_REGIONMAP = 12, R_REGIONMAP = 110 };	// protocol 7: the district map's picture (regionmap.py); 8: its detail
	void regionMapReply(unsigned int rid, const std::string &body);
	enum { M_PREBAKE = 13, R_PREBAKE = 111 };			// protocol 7: the region's chunks made ahead (prebake.py)
	void prebakeReply(unsigned int rid, const std::string &body);
	enum { M_SITES = 14, R_SITES = 112 };				// protocol 9: the region's real infrastructure (sites.py)
	void sitesReply(unsigned int rid, const std::string &body);
	/// THE SITES: real places of the region worth fighting for, each with its own effect (sites.py's kind codes)
	enum { SITE_NONE = 0, SITE_POWER = 1, SITE_AIRPORT = 2, SITE_MILITARY = 3, SITE_INDUSTRY = 4, SITE_HOSPITAL = 5,
		SITE_TOWER = 6, SITE_STATION = 7, SITE_KINDS = 8 };

	void start(GXConquestHost *host, const GXWorldSettings &settings);
	void end();
	void update();												///< every logic frame
	void regionReply(unsigned int rid, const std::string &body);	///< R_REGION
	void drawHud(Bool debugOverlay);
	Bool active() const { return m_active; }
	void hostNotice(const UnicodeString &text, Int seconds) { notice(text, seconds); }	///< the window's word to the player
	static Int radarAreas(Real *rects, Color *colors, Int max);	///< W3DRadar's gxRadarStreamAreas: the towns

private:
	enum Owner { OWNER_ENEMY = 0, OWNER_PLAYER = 1 };
	struct Town
	{
		double ax = 0.0, ay = 0.0;		///< its middle, absolute
		Int people = 0;
		Int kind = 2;									///< 0 city, 1 town, 2 village
		std::wstring name;
		std::string nameUtf8;					///< for the log
		Int owner = OWNER_ENEMY;
		Int faction = 0;							///< the enemy's army holding it: 0 GLA, 1 China, 2 USA
		Real radius = 800.0f;					///< world units: its garrison stands within it, its capture counts within it
		Bool rewarded = FALSE;				///< its general's points were given (once)
		Bool garrisoned = FALSE;			///< its garrison was made (once, when the window first reached it)
		Bool blocked = FALSE;					///< its roadblocks were made (once, when the window had all its edge)
		Int garrison = 0;							///< units made for it
		UnsignedInt holdSince = 0;		///< the side about to take it has held its middle alone since this frame
		Int holder = -1;							///< that side (Owner), -1: nobody alone
		UnsignedInt reinforcedAt = 0;	///< short of its garrison since (a unit came back) this frame
		UnsignedInt alertAt = 0;			///< its garrison was last sent at intruders
		Int enemyNear = 0, playerNear = 0;	///< counted at the last check (units within radius)
		Bool inWindow = FALSE;
		ObjectID lastFoes[3] = {};			// INVALID_ID (0)
		Int seenUnits = -1, seenBuildings = 0;	///< the enemy in it when the window last had it (-1: never seen)
		std::vector<double> blocks;		///< its roadblocks, absolute x, y pairs (the district map marks them)	///< the enemy left in it, when 3 or fewer (marked)
		std::vector<ObjectID> militia;	///< the player's militia made for it at a counterattack in the window (alive or not)
		Int site = 0;									///< SITE_*: a real site of the region (not a town), its effect by its kind
		UnsignedInt militiaAt = 0;		///< the frame its militia last took up arms (once in 3 min)
		Bool cutOff = FALSE;					///< no chain of its owner's places (each within 7 km) back to its owner's heart (supplyLines)
		Int inHouses = 0;							///< of enemyNear: its soldiers holding the town's houses (last check)
		UnsignedInt surrenderSince = 0;	///< only house garrisons left and the player in town since this frame (0: not so)
		Int boss = -1;								///< a BOSS town: the special general holding it (kBosses), -1 none
		Bool bossRewarded = FALSE;		///< its general's dozer was given (once)
	};
	struct Attack
	{
		Int target = -1, from = -1;
		Int size = 0;
		UnsignedInt warnAt = 0, arriveAt = 0;
		Bool warned = FALSE;
	};

	GXConquestHost *m_host = nullptr;
	GXWorldSettings m_settings;
	Bool m_active = FALSE;
	Bool m_regionAsked = FALSE, m_regionHave = FALSE;
	unsigned int m_regionRid = 0;
	UnsignedInt m_regionAskedAt = 0;
	Bool m_startPlaced = FALSE;
	UnsignedInt m_startFrame = 0, m_lastIncome = 0, m_lastCheck = 0, m_nextAttack = 0, m_lastEnemyOrder = 0;
	Int m_income = 0;							///< $ a minute from the player's towns
	Int m_earned = 0;
	Int m_taken = 0, m_lost = 0;
	Bool m_won = FALSE, m_defeated = FALSE;
	UnsignedInt m_endFrame = 0;
	std::vector<Town> m_towns;
	Attack m_attack;
	UnsignedInt m_noticeUntil = 0;
	UnicodeString m_notice;
	std::vector<DisplayString *> m_hud;
	std::vector<DisplayString *> m_labels;	///< the towns' names over them
	std::vector<DisplayString *> m_marks;		///< over the last few enemies of the town nearest the camera
	UnsignedInt m_roll = 12345u;

	Player *enemy() const;
	Player *player() const;
	UnsignedInt rnd(UnsignedInt n);
	void notice(const UnicodeString &text, Int seconds);
	void log(const char *format, ...);
	Bool placeStart();
	void makeGarrison(Town &t);
	void pickBosses();								///< the boss towns, once the towns are in
	void bossReward(Town &t);						///< a boss town taken the first time: its general's dozer
	static const WideChar *bossTitle(Int boss);
	Int makeRoadblocks(Town &t, const Coord3D &mid);
	Object *spawn(const char *tmpl, Player *owner, const Coord3D &at, Real angle);
	Bool clearSpot(const Coord3D &c, Real half) const;
	Bool findSpot(const Coord3D &around, Real minR, Real maxR, Real half, Coord3D *out);
	void checkTowns();
	void takeTown(Town &t, Int newOwner);
	void payIncome();
	void attacks();
	void launchAttack();
	void checkEnd();
	Int enemyUnitsInGame() const;
	void testAid();
	// the sites (asked once the towns are in; again later while the server has none)
	Bool m_sitesAsked = FALSE, m_sitesHave = FALSE;
	unsigned int m_sitesRid = 0;
	UnsignedInt m_sitesAskedAt = 0;
	UnsignedInt m_siteTick[SITE_KINDS] = {};	///< the frame each kind's effect last came (reinforcements, healing)
	Int sitesOwned(Int kind, Int owner) const;
	void siteEffects();
	static const WideChar *siteName(Int kind);
	static Int siteIncome(Int kind);
	Bool intel() const { return sitesOwned(SITE_TOWER, OWNER_PLAYER) > 0; }	///< a mast of the player's: the enemy's every army seen
	void armMilitia(Town &t, const Coord3D &mid, const Coord3D &from);
	/// THE ENEMY'S COMMANDER: armies raised from its towns' reserves, sent to relieve a threatened place of its or to take
	/// one of the player's; they are parked units of the enemy (the window makes them real where it meets them) marching
	/// across the map, fighting the player's armies they meet there (reckoned) and storming what they come to
	Real m_reserves = 0.0f;
	UnsignedInt m_nextCommand = 0, m_lastReserves = 0, m_lastBattleNotice = 0, m_lastApproachNotice = 0;
	Int m_armiesSent = 0;
	/// SUPPLY LINES: a place joined to its owner's heart (the player's home; the enemy's military bases and biggest town)
	/// by a chain of its owner's places, each within 7 km of the next, is supplied; one that is not is cut off - the
	/// player's pays half, the enemy's raises no reserves and gets no reinforcements. Every 5 s.
	void supplyLines();
	UnsignedInt m_lastSupply = 0;
	void commander();
	void raiseArmy(Int from, Int to, Int size, Bool relief);
	void fieldBattles();
	void enemyArrivals();
	static Int unitStrength(const char *tmpl);

	// THE DISTRICT MAP (GXConquestMap.cpp): fades in over the game as the camera rises past kMapFadeFrom (or M pins it),
	// the region's towns, their lands, the armies and the attacks; a click looks there, a right click sends the selection
public:
	static Bool mapInput(const GameMessage *msg);	///< gxWorldMapInput (GameClient.cpp): TRUE takes the message
	static GXConquest *s_current;										///< the running one (its map takes the input)
	void mapEnd();																	///< its strings freed
	void mapPinRegion();														///< M: up, the whole region in view
	Bool mapUp() const { return m_mapAlpha > 0.01f; }
	/// W3DView::draw: the map is fully up and opaque, so the 3D scene under it is not drawn (the game runs on)
	static Bool mapCoversScreen();
private:
	void mapUpdate();												///< every frame: its fade, its scale
	void drawMap();
	void marchParked();											///< every second: the parked units on their way
	Real mapScale() const;									///< absolute units a pixel
	void mapToScreen(double ax, double ay, Real *sx, Real *sy) const;
	void screenToMap(Real sx, Real sy, double *ax, double *ay) const;
	Int mapTownAt(Int sx, Int sy) const;
	/// a left click on an army's square on the map: its units (in the game and parked) become the selection
	Bool mapSelectArmy(Int sx, Int sy);
	struct ArmyHit { Int x, y; long long key; };
	std::vector<ArmyHit> m_mapArmyHits;		///< the armies' squares as drawn last (screen), by their kilometre square
	std::vector<ArmyHit> m_mapBaseHits;		///< the pocketed bases' marks as drawn last (screen), by their kilometre square
	Int m_mapBaseCycle = 0;								///< the next of a base's producing buildings a click picks
	void mapLookAt(double ax, double ay);
	void mapOrder(double ax, double ay, Int town);
	Real m_mapAlpha = 0.0f;
	Bool m_mapPinned = FALSE;
	Real m_mapZoom = 1.0f;									///< the wheel's zoom out past where the camera stops
	Bool m_tiltOwned = FALSE;								///< the camera's pitch is the map's (rising into it: towards straight down)
	Real m_tiltBase = 0.0f;									///< the player's own pitch, given back once the camera is down again
	Real m_tiltNow = 0.0f;									///< the tilt as eased so far (0 the player's pitch, 1 straight down)
	Real m_mapZoomWant = 0.0f;							///< the map's zoom the wheel asked for, eased towards (0: none)
	Real m_camWant = 0.0f;									///< the camera's height the wheel asked for, eased towards (0: none)
	Int m_zoomAnchorX = 0, m_zoomAnchorY = 0;	///< the map's zoom about this screen point (the cursor at the notch)
	Bool m_zoomAnchored = FALSE;
	Bool m_mapEaseFollow = FALSE;						///< the map's middle glides to the camera (after a descent to the cursor)
	Bool mapDescendTo(Int sx, Int sy);
	void mapTilt(Real tilt);
	Bool camWheel(Real spin);
	Bool m_mapFollow = TRUE;								///< the map's middle follows the camera until it is dragged
	double m_mapCx = 0.0, m_mapCy = 0.0;
	Bool m_mapDragging = FALSE, m_mapDragged = FALSE;
	Int m_mapDownX = 0, m_mapDownY = 0, m_mouseX = 0, m_mouseY = 0;
	double m_mapDownCx = 0.0, m_mapDownCy = 0.0;
	Int m_mapHover = -1;
	// the lands' cells (which town each 10 px cell of the screen belongs to), kept while the view stays put
	std::vector<Int> m_landOwner;
	double m_landCx = 0.0, m_landCy = 0.0;
	Real m_landScale = 0.0f;
	Int m_landCols = 0, m_landRows = 0;
	size_t m_landTowns = 0;
	std::vector<DisplayString *> m_mapNames, m_mapInfo, m_mapArmies, m_mapFoes;
	DisplayString *m_mapTitle = nullptr, *m_mapHelp = nullptr, *m_mapAttack = nullptr;
	UnsignedInt m_lastMarch = 0, m_lastArrivalNotice = 0;
	// its pictures (REGIONMAP): the region's, asked once the towns are in; protocol 8: a sharper one of the few km round
	// the map's middle while it is zoomed in (its buildings, streets), asked again as the middle moves. Each made a
	// texture when it is first drawn.
	struct Picture
	{
		unsigned int rid = 0;
		std::vector<unsigned char> rgb;
		Int w = 0, h = 0;
		double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;			///< the box of the texture's picture (absolute)
		double nx0 = 0.0, ny0 = 0.0, nx1 = 0.0, ny1 = 0.0;	///< the box of rgb's, not made yet
		TextureClass *texture = nullptr;
		Image *image = nullptr;
		const char *take(const std::string &body);	///< R_REGIONMAP's body into rgb (the old texture stays until make); why not
		Bool ready() const { return image != nullptr; }
		void make();													///< rgb -> its texture (the render thread)
		void release();
	};
	Picture m_picture, m_detail;
	Bool m_pictureAsked = FALSE;
	Bool m_detailWaiting = FALSE;						///< one asked at a time
	UnsignedInt m_detailAskedAt = 0;
	double m_detailCx = 0.0, m_detailCy = 0.0;	///< the middle of the last one asked
	void askDetail();												///< every frame the map is up
	// the prebake (PREBAKE): asked with the picture, its progress on the HUD
	Bool m_bakeAsked = FALSE;
	unsigned int m_bakeRid = 0;
	UnsignedInt m_bakeDone = 0, m_bakeTotal = 0;
	Int m_bakeState = -1;									///< -1 not heard, 0 running, 1 done, 2 stopped
	// after a click on the map the map stays up until the ground there is in (or 12 s)
	Bool m_mapHold = FALSE;
	double m_mapHoldX = 0.0, m_mapHoldY = 0.0;
	UnsignedInt m_mapHoldSince = 0;
	Bool m_testDone = FALSE;
	Int m_testTown = -1;
	UnsignedInt m_testSentAt = 0;
	double m_testLookX = 0.0, m_testLookY = 0.0;	///< the last roadblock made (ZHE_CTEST=3)
};
