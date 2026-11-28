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

// GeneralsX: THE LAUNCHER'S "RUN BENCHMARK" - the engine half.
//
// WHAT THE SCENE IS, AND WHY NONE OF IT IS HERE. wh1ter0se: the benchmark "generates a scene", at the player's own graphics settings,
// identical every run and surviving every release - so it is not a replay (a replay is refused by every other commit). The launcher
// starts an ordinary solo observer host on a shipped map with AI seats, fixed teams, starts and seed, and the lobby-agreed stress
// battlefield (GX_STRESS*, GameLogic/GXStress.h) - every piece of which already ships and is already deterministic. This file adds
// only what a player's screen needs on top: a camera that flies the battle the same way every run, the measurement, and the result
// file the launcher reads. It is CLIENT-ONLY and outside the simulation digest (GameClient/ of GeneralsMD is not digested): it reads
// the object list and moves this client's view, exactly as GX_CAM does, and never writes simulation state. It is a unity include at
// the end of GameClient.cpp, outside its GX-SIMID regions, because a new .cpp would have to be listed in GameEngine/CMakeLists.txt,
// which IS digested (measured: listing it moved ZH 0x186E518B -> 0x28B820A8).
//
// THE CONTRACT WITH THE LAUNCHER (gxio::bench, scripts/launcher-rs) - environment variables, all read once:
//   GX_BENCH_OUT=<path>     switches this on; the result file lands here (written beside it, then renamed in)
//   GX_BENCH_FROM=<frame>   first logic frame of the measured window (after the armies spawned and settled)
//   GX_BENCH_FRAMES=<n>     length of the window in logic frames - sim time, so every machine measures the same battle
//   GX_BENCH_LABEL=<text>   echoed into the result, so the launcher can refuse a file that is not the run it started
//   GX_BENCH_MAXMS=<ms>     wall-clock cap on the window (default 600000): a machine that cannot get through it in ten minutes
//                           gets "timeout" with what was measured, never a hang
//   GX_STRESS_UNIT / GX_STRESS_FRAME   read too (the launcher sets them for the stress option): the camera finds the armies by
//                           their template, after their spawn frame
//   GX_BENCH_HUD=0          no readout and no results card: the off arm that measures what the overlay costs
//   GX_BENCH_ARMY=mixed     scene 3's Battle: no stress option; every seat gets its faction's mixed army (GXBenchmarkArmy.h)
// The file is "gxbench=1" then key=value lines (writeResult). Status: "complete", "timeout", or "stopped" (Esc, or the player left
// the match). A missing file means the engine never got that far - the launcher says so and reads the log for why.
//
// LIKE A GAME'S OWN BENCHMARK:
//
//   * the benchmark owns the camera and the input, as a cinematic does: input off (InGameUI::setInputEnabled - the wheel, drags,
//     clicks, scroll keys and commands go nowhere; Esc still arrives), every user camera call refused (lockUserControlUntilFrame)
//     and the view a scripted one (setUserControlled FALSE: no zoom easing, and the retail scripted geometry, which does not
//     follow the player's own camera-height setting). Before this the wheel's zoom stuck, because W3DView::setZoomToDefault only
//     marks a recalculation and never resets the height, and the view started from the player's own max height.
//   * four shots (GXBenchmarkShots.h) instead of one lap, still driven by interpolated logic time.
//   * a readout and a results card (GXBenchmarkHud.inl, drawn from InGameUI::postWindowDraw while the HUD is hidden).
//   * Esc (ToggleQuitMenu -> gxBenchmarkEsc) stops the run with what was measured; the card stays CARD_SECONDS, Esc closes it.
//     The result file is written BEFORE the card, so a card the -lanframes backstop cuts short loses nothing.
//
// SCENE 3's BATTLE. The
// stress option takes ONE template for every seat and is lobby-agreed simulation (GXStress.h, digested), so the mixed armies
// come from here instead, as the Debug menu's own synchronised spawn orders (MSG_GX_CHEAT_SPAWN_UNIT), which a match with one
// human takes (gxCheatSenderOk), and only there: a match with a second human is never sent one (gxCheatsAllowed). They are SENT
// on logic frame gxBenchArmySendFrame (60 at 60 Hz) and land one run-ahead (60) later on every machine - see that function:
// later, the run-ahead follows the machine's render rate and the battle would not be the same one. A battle that did not set up
// whole (a refused order, a missing template, the wrong landing frame) ends the run at once as "invalid": never a score.
// Read from simulation state only (the players, their sides and alliances, the map's extent, the templates), so the orders are
// the same on every run. The army is then the objects those orders made: one id range, frame 120's command dispatch.
//
// THE NUMBERS are GXBenchmarkStats.h's, tested standalone by scripts/test/bench-stats-test.sh: every drawn frame's interval
// (W3DDisplay, after End_Render - the frame really reached the screen) and the logic ticks per wall second.

#include "GameClient/GXBenchmark.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <utility>
#include <vector>

#include "Common/FramePacer.h"
#include "Common/GameCommon.h"
#include "Common/GameEngine.h"
#include "Common/GXCheatPalette.h"	// gxCheatLedger: where the spawn orders' objects landed
#include "Common/MessageStream.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/SpecialPower.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Display.h"
#include "GameClient/GUICallbacks.h"
#include "GameClient/GXBenchmarkArmy.h"
#include "GameClient/GXBenchmarkStats.h"
#include "GameClient/GXPerfReport.h"	// gxPerfMonoNs: the same clock as the PERF rows
#include "GameClient/GXReplayDiag.h"	// gxReplayDiagPutDeviceFacts: the privacy-screened cpu / gpu / os facts
#include "GameClient/InGameUI.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameNetwork/NetworkInterface.h"	// TheNetwork->getRunAhead: the orders' landing frame
#include "GameLogic/TerrainLogic.h"
#include "gitinfo.h"

namespace
{

enum BenchPhase
{
	BENCH_UNREAD,
	BENCH_OFF,
	BENCH_WAIT,		///< on, before the window
	BENCH_MEASURE,
	BENCH_CARD,		///< the window is over and the result written; the results card is up
	BENCH_DONE
};

struct BenchState
{
	BenchPhase phase = BENCH_UNREAD;
	std::string out;
	std::string label;
	std::string unit;
	UnsignedInt spawnFrame = 120;
	UnsignedInt from = 0;
	UnsignedInt frames = 0;
	long long maxNs = 0;
	Bool hudOn = TRUE;

	// scene 3's mixed armies (GX_BENCH_ARMY=mixed)
	Bool army = FALSE;
	Bool armySent = FALSE;
	Bool powersSent = FALSE;
	Int powerOrders = 0;
	Bool armyLanded = FALSE;
	Int armyOrders = 0, armyAsked = 0, armyWanted = 0;	///< orders sent, units asked, and what the seats' armies should total
	Int powerSeats = 0;		///< seats that should fire a power
	Int firstPlayer = -1, firstTemplate = -1;	///< the first spawn order's owner and template: its first object starts the army
	struct Sent { Int player, templateId, count; };
	std::vector<Sent> sent;		///< every spawn order, in the order sent: the landing checks the ledger's rows against it
	std::string problem;	///< why the battle did not set up (scene.problem), empty when it did
	UnsignedInt armyLo = 0, armyHi = 0;		///< the objects the spawn orders made: ids [lo, hi)
	Int sideOf[ MAX_PLAYER_COUNT ] = {};	///< a seat's side, 0 or 1, by player index

	Bool everInGame = FALSE;
	Bool hudHidden = FALSE;

	// the ring the camera flies, from the armies just after they spawned
	Bool ringKnown = FALSE;
	Real cx = 0.0f, cy = 0.0f, r = 0.0f;
	// the front the camera follows: the live armies' median radius, sampled every FRONT_SAMPLE_FRAMES logic frames
	Real rPrev = 0.0f, rNext = 0.0f;
	UnsignedInt sampleFrame = 0;
	Int armyUnits = 0;
	Int liveUnits = -1;		///< the armies' live units at the last front sample; -1 before they spawned

	// the readout's fps and tps: whole wall seconds, from the first update in the match to the card
	long long liveAt = 0;
	UnsignedInt liveFrame = 0;
	int liveDrawn = 0;
	int fps = -1, tps = -1;

	// the window
	long long t0 = 0;
	long long lastDraw = 0;
	long long bucketStart = 0;
	UnsignedInt startFrame = 0;
	UnsignedInt lastFrame = 0;
	std::vector<unsigned int> frameUs;
	std::vector<GXBenchSecond> secs;
	GXBenchSecond cur;
	int curShot = 0;		///< the shot the camera showed at the last update
	int shotFrames[ GX_BENCH_SHOTS ] = {};
	double shotUs[ GX_BENCH_SHOTS ] = {};

	// the overlay's own CPU time while measuring (gxBenchmarkHudCost)
	long long hudNs = 0, hudMaxNs = 0;
	int hudFrames = 0;

	// the results card
	const char *status = "";
	GXBenchSummary sum;
	Int seats = 0;
	long long cardAt = 0;
};

enum { CARD_SECONDS = 8 };	///< under the launcher's -lanframes backstop (600 frames = 10 s after the window at 60 Hz)

BenchState s_bench;

/// A whole non-negative number, or `def`. Strict: "12x" is not 12.
long long envNumber( const char *name, long long def )
{
	const char *v = getenv( name );
	if( v == NULL || v[ 0 ] == '\0' )
		return def;
	long long n = 0;
	for( const char *p = v; *p; ++p )
	{
		if( *p < '0' || *p > '9' || n > 100000000000LL )
			return def;
		n = n * 10 + ( *p - '0' );
	}
	return n;
}

std::string envText( const char *name, const char *def )
{
	const char *v = getenv( name );
	return std::string( ( v != NULL && v[ 0 ] != '\0' ) ? v : def );
}

void readEnv()
{
	BenchState &b = s_bench;
	b.out = envText( "GX_BENCH_OUT", "" );
	if( b.out.empty() )
	{
		b.phase = BENCH_OFF;
		return;
	}
	b.label = envText( "GX_BENCH_LABEL", "" );
	b.unit = envText( "GX_STRESS_UNIT", "AmericaVehicleHumvee" );	// HeadlessMatch's own default for the stress unit
	b.spawnFrame = (UnsignedInt)envNumber( "GX_STRESS_FRAME", 120 );
	b.from = (UnsignedInt)envNumber( "GX_BENCH_FROM", (long long)b.spawnFrame + LOGICFRAMES_PER_SECOND );
	b.frames = (UnsignedInt)envNumber( "GX_BENCH_FRAMES", 60LL * LOGICFRAMES_PER_SECOND );
	b.maxNs = envNumber( "GX_BENCH_MAXMS", 600000 ) * 1000000LL;
	b.hudOn = envNumber( "GX_BENCH_HUD", 1 ) != 0;
	b.army = envText( "GX_BENCH_ARMY", "" ) == "mixed";
	if( b.army )
	{
		b.unit = "mixed";
		b.spawnFrame = (UnsignedInt)( gxBenchArmySendFrame( LOGICFRAMES_PER_SECOND ) + LOGICFRAMES_PER_SECOND );	// where they land
		b.from = (UnsignedInt)envNumber( "GX_BENCH_FROM", (long long)b.spawnFrame + LOGICFRAMES_PER_SECOND );
	}
	if( b.frames < 1 )
		b.frames = 1;
	b.phase = BENCH_WAIT;
	fprintf( stderr, "[GXBENCH] on: label=%s from=%u frames=%u unit=%s hud=%d out=%s\n", b.label.c_str(), (unsigned)b.from,
		(unsigned)b.frames, b.unit.c_str(), b.hudOn ? 1 : 0, b.out.c_str() );
	fflush( stderr );
}

enum { FRONT_SAMPLE_FRAMES = LOGICFRAMES_PER_SECOND };
const Real CAMERA_MIN_RADIUS = 120.0f;

/// One of the benchmark's armies: scene 3, an object the spawn orders made; else the stress option's template.
Bool isArmy( const Object *o )
{
	const BenchState &b = s_bench;
	if( b.army )
		return b.armyLanded && (UnsignedInt)o->getID() >= b.armyLo && (UnsignedInt)o->getID() < b.armyHi;
	const ThingTemplate *t = o->getTemplate();
	return t != NULL && strcmp( t->getName().str(), b.unit.c_str() ) == 0;
}

/// The median distance of the live stress units from (x, y), and how many there are (-1 with none). The object list in list order,
/// read only: the same answer after the same logic frame on every run. Median, so a straggler cannot drag the camera out.
Real frontRadius( Real x, Real y, Int *count )
{
	std::vector<Real> d;
	for( Object *o = TheGameLogic->getFirstObject(); o != NULL; o = o->getNextObject() )
	{
		if( o->isEffectivelyDead() || !isArmy( o ) )
			continue;
		d.push_back( (Real)hypot( o->getPosition()->x - x, o->getPosition()->y - y ) );
	}
	*count = (Int)d.size();
	if( d.empty() )
		return -1.0f;
	std::nth_element( d.begin(), d.begin() + d.size() / 2, d.end() );
	return d[ d.size() / 2 ];
}

/// The armies' centre and their front, once, the first update after they spawned. Deterministic: the object list in list order,
/// read after the same logic frame on every run.
void findRing()
{
	BenchState &b = s_bench;
	double sx = 0.0, sy = 0.0;
	Int n = 0;
	for( Object *o = TheGameLogic->getFirstObject(); o != NULL; o = o->getNextObject() )
	{
		if( o->isEffectivelyDead() || !isArmy( o ) )
			continue;
		sx += o->getPosition()->x;
		sy += o->getPosition()->y;
		++n;
	}
	b.armyUnits = n;
	b.liveUnits = n;
	if( n == 0 )
	{
		// No army (a wrong unit name, or a stress option the host refused): fly round the middle of the map instead of nowhere.
		Region3D ext;
		TheTerrainLogic->getExtent( &ext );
		b.cx = ( ext.lo.x + ext.hi.x ) * 0.5f;
		b.cy = ( ext.lo.y + ext.hi.y ) * 0.5f;
		b.r = 400.0f;
	}
	else
	{
		b.cx = (Real)( sx / (double)n );
		b.cy = (Real)( sy / (double)n );
		Int m = 0;
		b.r = frontRadius( b.cx, b.cy, &m );
	}
	if( b.r < CAMERA_MIN_RADIUS )
		b.r = CAMERA_MIN_RADIUS;
	b.rPrev = b.rNext = b.r;
	b.sampleFrame = TheGameLogic->getFrame();
	b.ringKnown = TRUE;
	fprintf( stderr, "[GXBENCH] ring: f=%u units=%d centre=%.0f,%.0f radius=%.0f\n", (unsigned)TheGameLogic->getFrame(), b.armyUnits,
		b.cx, b.cy, b.r );
	fflush( stderr );
}

/// Once a logic second: where the front is now. The camera eases from the last sample to this one over the next second, so it
/// arrives where the armies were a second ago - continuous, and the same path on every machine.
void sampleFront( UnsignedInt frame )
{
	BenchState &b = s_bench;
	Int n = 0;
	const Real r = frontRadius( b.cx, b.cy, &n );
	b.liveUnits = n;
	b.rPrev = b.rNext;
	if( n >= 4 )
		b.rNext = ( r < CAMERA_MIN_RADIUS ) ? CAMERA_MIN_RADIUS : r;
	b.sampleFrame = frame;
	if( b.army )
	{
		// The battle's course, once a logic second: how much of each side still stands, and the whole object count. Measures
		// whether the fight lasts the window on a headless peer, which films nothing.
		Int side[ 2 ] = { 0, 0 }, objects = 0, engaged = 0;
		for( Object *o = TheGameLogic->getFirstObject(); o != NULL; o = o->getNextObject() )
		{
			++objects;
			if( o->isEffectivelyDead() || !isArmy( o ) || o->getControllingPlayer() == NULL )
				continue;
			const Int idx = o->getControllingPlayer()->getPlayerIndex();
			if( idx >= 0 && idx < MAX_PLAYER_COUNT )
				++side[ b.sideOf[ idx ] ? 1 : 0 ];
			const AIUpdateInterface *ai = o->getAI();
			if( ai != NULL && ai->isAttacking() )
				++engaged;
		}
		fprintf( stderr, "[GXBENCH] battle: f=%u live=%d side0=%d side1=%d engaged=%d front=%.0f objects=%d\n", (unsigned)frame, n,
			side[ 0 ], side[ 1 ], engaged, r, objects );
		fflush( stderr );
	}
}

/// Scene 3's seats, their sides and the battle's centre - from simulation state only, so the same on every run and every frame
/// it is read on (the players, their alliances, the map).
struct BenchSeats
{
	std::vector<Player *> seats;
	std::vector<Int> side, index;
	Int perSide[ 2 ];
	Real cx, cy;
};

Bool benchSeats( BenchSeats *o )
{
	BenchState &b = s_bench;
	o->perSide[ 0 ] = o->perSide[ 1 ] = 0;
	if( ThePlayerList == NULL || TheTerrainLogic == NULL )
		return FALSE;
	for( Int i = 0; i < ThePlayerList->getPlayerCount(); ++i )
	{
		// Every seat of the lobby, defeated or not: a seat already out of the game still counts in what the
		// battle must total, and its spawns go to the Neutral player - which the landing's census then refuses.
		Player *pl = ThePlayerList->getNthPlayer( i );
		if( pl != NULL && pl->isPlayableSide() && !pl->isPlayerObserver() )
			o->seats.push_back( pl );
	}
	if( o->seats.empty() )
		return FALSE;
	// The sides: allied with the first seat, or not. The launcher's teams alternate seats, so each side is half of them.
	o->side.resize( o->seats.size() );
	o->index.resize( o->seats.size() );
	for( size_t k = 0; k < o->seats.size(); ++k )
	{
		o->side[ k ] = ( k == 0 || o->seats[ k ]->getRelationship( o->seats[ 0 ]->getDefaultTeam() ) == ALLIES ) ? 0 : 1;
		o->index[ k ] = o->perSide[ o->side[ k ] ]++;
		const Int idx = o->seats[ k ]->getPlayerIndex();
		if( idx >= 0 && idx < MAX_PLAYER_COUNT )
			b.sideOf[ idx ] = o->side[ k ];
	}
	Region3D ext;
	TheTerrainLogic->getExtent( &ext );
	o->cx = ( ext.lo.x + ext.hi.x ) * 0.5f;
	o->cy = ( ext.lo.y + ext.hi.y ) * 0.5f;
	return TRUE;
}

/// May scene 3 send its orders on this frame? Only in the sandbox (one human: in a match with another, an observer with the
/// benchmark's variables set would otherwise spawn armies into it), on the frame they must go on, while the run-ahead is still the
/// starting one (= the tick rate, so they land one second later on every machine).
Bool mayOrder( const char *what, UnsignedInt frame, Int want )
{
	const char *why = NULL;
	if( !GameLogic::gxCheatsAllowed() )
		why = "not a one-human match";
	else if( frame != (UnsignedInt)want )
		why = "not the frame they must go on";
	else if( TheNetwork == NULL || TheNetwork->getRunAhead() != (UnsignedInt)LOGICFRAMES_PER_SECOND )
		why = "the run-ahead is not the starting one";
	if( why == NULL )
		return TRUE;
	fprintf( stderr, "[GXBENCH] %s: NOT sent at f=%u (must be f=%d): %s\n", what, (unsigned)frame, (int)want, why );
	fflush( stderr );
	if( s_bench.problem.empty() )
		s_bench.problem = std::string( what ) + " not sent: " + why;
	return FALSE;
}

/// Scene 3's explosions: each seat's power (gxBenchPowerFor) at the middle of the enemy block opposite, on
/// gxBenchPowerSendFrame only, as the Debug menu's Powers tab sends it.
void sendPowers( UnsignedInt frame )
{
	BenchState &b = s_bench;
	b.powersSent = TRUE;
	BenchSeats st;
	if( !mayOrder( "powers", frame, gxBenchPowerSendFrame( LOGICFRAMES_PER_SECOND ) ) )
		return;
	if( TheSpecialPowerStore == NULL || TheMessageStream == NULL || !benchSeats( &st ) )
	{
		b.problem = "powers: no seats";
		return;
	}
	b.powerSeats = (Int)st.seats.size();
	for( size_t k = 0; k < st.seats.size(); ++k )
	{
		const char *name = gxBenchPowerFor( st.seats[ k ]->getSide().str() );
		const SpecialPowerTemplate *sp = name != NULL ? TheSpecialPowerStore->findSpecialPowerTemplate( AsciiString( name ) ) : NULL;
		const Int enemy = st.side[ k ] ? 0 : 1;
		if( sp == NULL || st.perSide[ enemy ] == 0 )
		{
			fprintf( stderr, "[GXBENCH] powers: player %d (%s) fires none (%s)\n", st.seats[ k ]->getPlayerIndex(), st.seats[ k ]->getSide().str(),
				name != NULL ? name : "no power for this side" );
			continue;
		}
		float dx = 0.0f, dy = 0.0f;
		gxBenchArmyCell( st.perSide[ enemy ], enemy, st.index[ k ] % st.perSide[ enemy ], 1, 0, &dx, &dy );
		Coord3D at;
		at.x = st.cx + dx;
		at.y = st.cy + dy;
		at.z = 0.0f;
		GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_GX_CHEAT_FIRE_POWER );
		if( msg == NULL )
			continue;
		msg->appendIntegerArgument( st.seats[ k ]->getPlayerIndex() );
		msg->appendIntegerArgument( (Int)sp->getID() );
		msg->appendLocationArgument( at );
		msg->appendIntegerArgument( 0 );	// the player's own general's version
		msg->appendIntegerArgument( 0 );	// and level
		++b.powerOrders;
	}
	fprintf( stderr, "[GXBENCH] powers: sent %d at f=%u\n", b.powerOrders, (unsigned)frame );
	fflush( stderr );
}

/// Scene 3: the mixed armies, as spawn orders, on gxBenchArmySendFrame only - one order per army row per seat, at the
/// row's cell of the battlefield (GXBenchmarkArmy.h) round the map's centre.
void sendArmy( UnsignedInt frame )
{
	BenchState &b = s_bench;
	b.armySent = TRUE;
	BenchSeats st;
	if( !mayOrder( "army", frame, gxBenchArmySendFrame( LOGICFRAMES_PER_SECOND ) ) )
		return;
	if( TheThingFactory == NULL || TheMessageStream == NULL || !benchSeats( &st ) )
	{
		b.problem = "army: no seats";
		return;
	}
	b.armyWanted = (Int)st.seats.size() * GX_BENCH_ARMY_SIZE;
	const std::vector<Player *> &seats = st.seats;
	const std::vector<Int> &side = st.side, &index = st.index;
	const Int *perSide = st.perSide;
	const Real cx = st.cx, cy = st.cy;
	for( size_t k = 0; k < seats.size(); ++k )
	{
		Int n = 0;
		const GXBenchArmyRow *rows = gxBenchArmyFor( seats[ k ]->getSide().str(), &n );
		if( rows == NULL )
		{
			fprintf( stderr, "[GXBENCH] army: player %d (%s) has no army - skipped\n", seats[ k ]->getPlayerIndex(), seats[ k ]->getSide().str() );
			continue;
		}
		for( Int i = 0; i < n; ++i )
		{
			const ThingTemplate *t = TheThingFactory->findTemplate( AsciiString( rows[ i ].name ), FALSE );
			if( t == NULL )
			{
				fprintf( stderr, "[GXBENCH] army: no template %s - skipped\n", rows[ i ].name );
				continue;
			}
			float dx = 0.0f, dy = 0.0f;
			gxBenchArmyCell( perSide[ side[ k ] ], side[ k ], index[ k ], rows[ i ].row, rows[ i ].col, &dx, &dy );
			Coord3D at;
			at.x = cx + dx;
			at.y = cy + dy;
			at.z = 0.0f;	// the handler puts it on the ground
			GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_GX_CHEAT_SPAWN_UNIT );
			if( msg == NULL )
				continue;
			msg->appendIntegerArgument( seats[ k ]->getPlayerIndex() );
			msg->appendIntegerArgument( (Int)t->getTemplateID() );
			msg->appendLocationArgument( at );
			msg->appendIntegerArgument( rows[ i ].count );
			msg->appendIntegerArgument( (Int)LEVEL_REGULAR );
			if( b.armyOrders == 0 )
			{
				b.firstPlayer = seats[ k ]->getPlayerIndex();
				b.firstTemplate = (Int)t->getTemplateID();
			}
			const BenchState::Sent one = { seats[ k ]->getPlayerIndex(), (Int)t->getTemplateID(), rows[ i ].count };
			b.sent.push_back( one );
			++b.armyOrders;
			b.armyAsked += rows[ i ].count;
		}
	}
	fprintf( stderr, "[GXBENCH] army: sent %d orders, %d units, for %d seats (%d v %d) at f=%u round %.0f,%.0f\n", b.armyOrders,
		b.armyAsked, (int)seats.size(), perSide[ 0 ], perSide[ 1 ], (unsigned)frame, cx, cy );
	fflush( stderr );
}

/// Scene 3: where the orders landed - the first update after their frame. The ids run from the first spawn order's first object
/// (its owner and template, at or after the counter read on that frame before the logic stepped it - so nothing a map script made
/// on that frame before the dispatch) to the last spawn order's end (the ledger's newest row: the powers landed a frame earlier).
/// The ledger keeps only its newest rows, so the count is the serials it handed out: every order the simulation applied made one
/// row, a refused one none. Returns FALSE when the battle did not set up whole.
Bool armyLanded( UnsignedInt frame )
{
	BenchState &b = s_bench;
	b.armyLanded = TRUE;
	const GXCheatLedger &l = gxCheatLedger();
	const Bool onFrame = b.armyLo != 0 && !l.rows.empty() && l.rows.back().frame == b.spawnFrame && l.rows.back().kind == GX_LEDGER_SPAWN;
	b.armyHi = onFrame ? l.rows.back().endId : b.armyLo;	// else nothing of ours landed where it must: no army, and the log says why
	UnsignedInt first = b.armyHi;
	for( Object *o = TheGameLogic->getFirstObject(); onFrame && o != NULL; o = o->getNextObject() )
	{
		const UnsignedInt id = (UnsignedInt)o->getID();
		if( id >= b.armyLo && id < first && o->getTemplate() != NULL && (Int)o->getTemplate()->getTemplateID() == b.firstTemplate
			&& o->getControllingPlayer() != NULL && o->getControllingPlayer()->getPlayerIndex() == b.firstPlayer )
			first = id;
	}
	const UnsignedInt before = first - b.armyLo;	// objects made on the spawn frame before the dispatch (map scripts): not the army
	b.armyLo = first;
	// What the range holds: the armies' templates, and anything else (what their creation spawned - a Stinger Site's soldiers -
	// or, were a map script to make one on that frame before the dispatch, a stranger). Logged, so a run shows it.
	Int inRange = 0, other = 0, unowned = 0;
	std::string others;
	for( Object *o = TheGameLogic->getFirstObject(); o != NULL; o = o->getNextObject() )
	{
		if( (UnsignedInt)o->getID() < b.armyLo || (UnsignedInt)o->getID() >= b.armyHi )
			continue;
		++inRange;
		// A spawn aimed at a seat already out of the game goes to the Neutral player (gxCheatTarget): not this scene's battle.
		const Player *owner = o->getControllingPlayer();
		const Int oi = owner != NULL ? owner->getPlayerIndex() : -1;
		if( oi <= 0 || oi >= MAX_PLAYER_COUNT || !owner->isPlayableSide() || owner->isPlayerObserver() )
			++unowned;
		const ThingTemplate *t = o->getTemplate();
		if( t != NULL && !gxBenchArmyHas( t->getName().str() ) )
		{
			++other;
			if( others.size() < 160 && others.find( t->getName().str() ) == std::string::npos )
				others += std::string( others.empty() ? "" : "," ) + t->getName().str();
		}
	}
	const Int applied = l.nextSerial - 1, sent = b.armyOrders + b.powerOrders;
	// Every spawn row the ledger still holds (its newest 100) against the order it answers: the same template and owner, and
	// every unit asked made (a row is added for a short spawn too, and the armies' own sub-objects - turrets,
	// technical chassis - would hide it in the object count). A spawn only falls short when the object factory runs out, and
	// then every later order of the same dispatch does too, so the newest rows are the ones that show it.
	Int shortRows = 0, checked = 0;
	{
		Int j = (Int)b.sent.size();
		for( Int r = (Int)l.rows.size() - 1; r >= 0 && j > 0; --r )
		{
			const GXCheatLedgerRow &row = l.rows[ r ];
			if( row.kind != GX_LEDGER_SPAWN || row.frame != b.spawnFrame )
				break;
			const BenchState::Sent &want = b.sent[ --j ];
			++checked;
			if( row.what != want.templateId || row.count != want.count || row.aimedAt != want.player || row.owner != want.player )
				++shortRows;
		}
	}
	if( b.problem.empty() && !onFrame )
		b.problem = "the armies did not land on their frame";
	else if( b.problem.empty() && ( b.armyAsked != b.armyWanted || b.powerOrders != b.powerSeats ) )
		b.problem = "an army or a power has no template in this game's data";
	else if( b.problem.empty() && applied != sent )
		b.problem = "the game refused an order";
	else if( b.problem.empty() && shortRows > 0 )
		b.problem = "an army order landed short or as somebody else's";
	else if( b.problem.empty() && ( first == b.armyHi || inRange < b.armyAsked ) )
		b.problem = "the armies did not all arrive as their seats' own";	// the first order's object not found, or fewer than ordered
	else if( b.problem.empty() && unowned > 0 )
		b.problem = "a seat was out of the game, so its army went to nobody";
	fprintf( stderr, "[GXBENCH] army: landed f=%u applied=%d of %d sent (orders %d, powers %d) units=%d of %d rows checked=%d short=%d "
		"ids=%u..%u (%u before it) objects=%d unowned=%d other=%d%s%s%s (seen f=%u)\n", l.rows.empty() ? 0u : (unsigned)l.rows.back().frame,
		applied, sent, b.armyOrders, b.powerOrders, b.armyAsked, b.armyWanted, checked, shortRows, (unsigned)b.armyLo, (unsigned)b.armyHi,
		(unsigned)before, inRange, unowned, other, others.empty() ? "" : " (", others.c_str(), others.empty() ? "" : ")", (unsigned)frame );
	if( !b.problem.empty() )
		fprintf( stderr, "[GXBENCH] army: the battle did not set up - %s: this run is invalid\n", b.problem.c_str() );
	fflush( stderr );
	return b.problem.empty();
}

/// The shot at this moment of the window (GXBenchmarkShots.h), round the armies' centre and their front as it closes in
/// (sampleFront). Driven by interpolated LOGIC time (frame + render phase), so the view at a given moment of the battle is the same
/// on every run and on every machine, however fast it draws. Before the window: the first shot's opening pose.
void flyCamera()
{
	BenchState &b = s_bench;
	View *v = TheTacticalView;
	if( v == NULL || TheDisplay == NULL )
		return;
	const Real t = (Real)TheGameLogic->getFrame() + TheDisplay->getLogicPhase();
	Real p = ( t - (Real)b.from ) / (Real)b.frames;
	if( p < 0.0f ) p = 0.0f;
	if( p > 1.0f ) p = 1.0f;
	Real a = ( t - (Real)b.sampleFrame ) / (Real)FRONT_SAMPLE_FRAMES;
	if( a < 0.0f ) a = 0.0f;
	if( a > 1.0f ) a = 1.0f;
	const Real rc = b.rPrev + ( b.rNext - b.rPrev ) * a;
	const GXBenchPose pose = gxBenchShotPose( p, b.cx, b.cy, rc );
	b.curShot = gxBenchShotAt( p );
	Coord3D target;
	target.x = pose.x;
	target.y = pose.y;
	target.z = 0.0f;
	// The look-at first: it puts the pivot on the ground, which the zoom below is measured from.
	v->lookAt( &target );
	// W3DView::buildCameraPosition: the camera sits behind its target along (angle - ViewDefaultYawRadians) + pi/2, so an
	// angle of heading - pi/2 + ViewDefaultYawRadians looks along the heading.
	v->setAngle( pose.heading - PI * 0.5f + ViewDefaultYawRadians );
	v->setPitchToDefault();		// the FX pitch back to 1, which a map script may have moved
	v->setPitch( pose.pitch );
	// setZoom puts the height above ground at once (no easing): the pose's height, whatever the player's own camera range.
	const Real ref = v->getZoomReferenceHeight();
	if( ref > 0.0f )
		v->setZoom( pose.height / ref );
}

/// The benchmark owns the screen like a cinematic: no input but Esc, no user camera, a scripted view. Every update, because a map
/// script may enable input again and a replay-camera path may release the lock.
void takeInput()
{
	if( TheInGameUI != NULL && TheInGameUI->getInputEnabled() )
		TheInGameUI->setInputEnabled( FALSE );
	if( TheTacticalView != NULL )
	{
		TheTacticalView->lockUserControlUntilFrame( 0xffffffffu );
		TheTacticalView->setUserControlled( FALSE );
	}
}

/// The readout's fps and tps, over whole wall seconds.
void sampleLive( UnsignedInt frame, long long now )
{
	BenchState &b = s_bench;
	if( b.liveAt == 0 || frame < b.liveFrame )
	{
		b.liveAt = now;
		b.liveFrame = frame;
		b.liveDrawn = 0;
		return;
	}
	const long long dt = now - b.liveAt;
	if( dt < 1000000000LL )
		return;
	const double s = (double)dt / 1.0e9;
	b.fps = (int)( (double)b.liveDrawn / s + 0.5 );
	b.tps = (int)( (double)( frame - b.liveFrame ) / s + 0.5 );
	b.liveAt = now;
	b.liveFrame = frame;
	b.liveDrawn = 0;
}

/// One "key=value" line. The launcher's reader (gxio::bench::parse_result) splits on the FIRST '=', so a value may hold '=', and a
/// line break inside a value (a device string) becomes a space rather than a new key.
void kv( std::string &o, const char *key, const char *value )
{
	o += key;
	o += '=';
	for( const char *p = value; p != NULL && *p; ++p )
		o += ( *p == '\r' || *p == '\n' ) ? ' ' : *p;
	o += '\n';
}

void kvNum( std::string &o, const char *key, double v )
{
	char buf[ 64 ];
	snprintf( buf, sizeof( buf ), "%.3f", v );
	kv( o, key, buf );
}

void kvInt( std::string &o, const char *key, long long v )
{
	char buf[ 32 ];
	snprintf( buf, sizeof( buf ), "%lld", v );
	kv( o, key, buf );
}

std::vector<std::pair<std::string, std::string> > s_facts;

void collectFact( const char *key, const char *value )
{
	if( key != NULL && value != NULL )
		s_facts.push_back( std::make_pair( std::string( key ), std::string( value ) ) );
}

Int countSeats()
{
	Int n = 0;
	for( Int i = 0; ThePlayerList != NULL && i < ThePlayerList->getPlayerCount(); ++i )
	{
		Player *pl = ThePlayerList->getNthPlayer( i );
		if( pl != NULL && pl->isPlayableSide() && !pl->isPlayerObserver() )
			++n;
	}
	return n;
}

void writeResult( const char *status, const GXBenchSummary &s )
{
	BenchState &b = s_bench;
	s_facts.clear();
	gxReplayDiagPutDeviceFacts( collectFact );

	// The format the launcher reads (gxio::bench::parse_result): a "gxbench=1" first line, then key=value lines. Plain text rather than
	// JSON because the launcher's reading crate has no JSON parser and should not grow a dependency for a dozen fields.
	std::string o;
	o.reserve( 4096 + b.secs.size() * 10 );
	kv( o, "gxbench", "1" );
	kv( o, "status", status );
	kv( o, "label", gxBenchFilmedLabel( b.label ).c_str() );	// the scene this engine films, not the one asked for
	kvInt( o, "scene.version", GX_BENCH_SCENE_VERSION );
	kvInt( o, "logicHz", LOGICFRAMES_PER_SECOND );
	kvInt( o, "window.fromFrame", b.from );
	kvInt( o, "window.frames", b.frames );
	kvInt( o, "window.simulated", (long long)( b.lastFrame - b.startFrame ) );
	kvInt( o, "summary.frames", s.frames );
	kvNum( o, "summary.seconds", s.seconds );
	kvNum( o, "summary.fpsAvg", s.fpsAvg );
	kvNum( o, "summary.fps1Low", s.fps1Low );
	kvNum( o, "summary.fps01Low", s.fps01Low );
	kvNum( o, "summary.frameP99Ms", s.frameP99Ms );
	kvNum( o, "summary.frameMaxMs", s.frameMaxMs );
	kvNum( o, "summary.tpsAvg", s.tpsAvg );
	kvNum( o, "summary.tpsMin", s.tpsMin );
	{
		std::string ps;
		char buf[ 32 ];
		for( size_t i = 0; i < b.secs.size(); ++i )
		{
			snprintf( buf, sizeof( buf ), "%s%d:%d", i ? " " : "", b.secs[ i ].drawn, b.secs[ i ].ticks );
			ps += buf;
		}
		kv( o, "perSecond", ps.c_str() );	// "drawn:ticks" per wall second, the last one partial
	}
	const Int cap = ( TheFramePacer != NULL && TheFramePacer->isFramesPerSecondLimitEnabled() ) ? TheFramePacer->getFramesPerSecondLimit() : 0;
	kvInt( o, "display.width", TheDisplay ? (long long)TheDisplay->getWidth() : 0 );
	kvInt( o, "display.height", TheDisplay ? (long long)TheDisplay->getHeight() : 0 );
	kvInt( o, "display.windowed", ( TheDisplay && TheDisplay->getWindowed() ) ? 1 : 0 );
	kvInt( o, "display.fpsCap", cap );
	kvInt( o, "scene.seats", countSeats() );
	kvInt( o, "scene.armyUnits", b.armyUnits );
	kv( o, "scene.unit", b.unit.c_str() );
	if( !b.problem.empty() )
		kv( o, "scene.problem", b.problem.c_str() );
	// Each camera shot's average fps (0 = the window never reached it). New keys: the launcher's reader ignores keys it does not know.
	for( int i = 0; i < GX_BENCH_SHOTS; ++i )
	{
		char key[ 32 ];
		snprintf( key, sizeof( key ), "shot.%d.name", i );
		kv( o, key, gxBenchShotName( i ) );
		snprintf( key, sizeof( key ), "shot.%d.fpsAvg", i );
		kvNum( o, key, gxBenchShotFps( b.shotFrames[ i ], b.shotUs[ i ] ) );
	}
	kvInt( o, "hud.on", b.hudOn ? 1 : 0 );
	for( size_t i = 0; i < s_facts.size(); ++i )
		kv( o, ( std::string( "device." ) + s_facts[ i ].first ).c_str(), s_facts[ i ].second.c_str() );
	kv( o, "build.sha", GitSHA1 );
	kvInt( o, "build.dirty", GitUncommittedChanges ? 1 : 0 );

	const std::string part = b.out + ".part";
	FILE *f = fopen( part.c_str(), "wb" );
	Bool ok = FALSE;
	if( f != NULL )
	{
		ok = fwrite( o.data(), 1, o.size(), f ) == o.size();
		ok = ( fclose( f ) == 0 ) && ok;
	}
	if( ok )
	{
		remove( b.out.c_str() );		// rename does not replace a file on Windows
		ok = rename( part.c_str(), b.out.c_str() ) == 0;
	}
	fprintf( stderr, "[GXBENCH] %s: %s fps=%.1f low1=%.1f tps=%.1f tpsMin=%.1f frames=%d secs=%.2f -> %s%s\n", status,
		b.label.c_str(), s.fpsAvg, s.fps1Low, s.tpsAvg, s.tpsMin, s.frames, s.seconds, b.out.c_str(), ok ? "" : " (WRITE FAILED)" );
	fflush( stderr );
}

void leave()
{
	s_bench.phase = BENCH_DONE;
	if( TheGameEngine != NULL )
		TheGameEngine->setQuitting( TRUE );
}

void finish( const char *status )
{
	BenchState &b = s_bench;
	const long long now = gxPerfMonoNs();
	GXBenchSummary s;
	if( b.phase == BENCH_MEASURE )
	{
		if( b.cur.drawn > 0 || b.cur.ticks > 0 )
		{
			b.cur.full = false;
			b.secs.push_back( b.cur );
		}
		s = gxBenchSummarize( b.frameUs, b.secs, (double)( now - b.t0 ) / 1.0e9, (int)( b.lastFrame - b.startFrame ) );
	}
	writeResult( status, s );
	fprintf( stderr, "[GXBENCH] hud: on=%d frames=%d mean_us=%.1f max_us=%.1f\n", b.hudOn ? 1 : 0, b.hudFrames,
		b.hudFrames > 0 ? (double)b.hudNs / 1000.0 / (double)b.hudFrames : 0.0, (double)b.hudMaxNs / 1000.0 );
	fflush( stderr );
	b.status = status;
	b.sum = s;
	b.seats = countSeats();
	// The card, while the match is still there to draw it on; the player who left the match has nothing to come back to.
	if( TheGameLogic != NULL && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame() )
	{
		b.phase = BENCH_CARD;
		b.cardAt = now;
	}
	else
		leave();
}

} // namespace

void gxBenchmarkUpdate()
{
	BenchState &b = s_bench;
	if( b.phase == BENCH_UNREAD )
		readEnv();
	if( b.phase == BENCH_OFF || b.phase == BENCH_DONE || TheGameLogic == NULL )
		return;

	if( b.phase == BENCH_CARD )
	{
		// The results card: the camera stays where the window ended, the launcher comes back after CARD_SECONDS (Esc: at once).
		// A match that ended under it (the -lanframes backstop) ends the card too; the result is already written.
		if( !TheGameLogic->isInGame() || TheGameLogic->isInShellGame() || gxPerfMonoNs() - b.cardAt >= CARD_SECONDS * 1000000000LL )
			leave();
		else
			takeInput();
		return;
	}
	if( TheGameLogic->isInShellGame() )
		return;
	if( !TheGameLogic->isInGame() )
	{
		if( b.everInGame )
			finish( "stopped" );	// the player left the match before the window ended
		return;
	}
	b.everInGame = TRUE;

	const UnsignedInt frame = TheGameLogic->getFrame();
	// It reads every player's units and steers the camera to them, so it is held exactly where GX_CAM is (gxProbeMaySeeOthers,
	// GameClient.cpp): another human in this network match and you playing. The launcher's benchmark - all AI, watched from an
	// observer seat - is allowed. Switched off, not finished: no result, no quit, the HUD and the input left alone in somebody's
	// real match.
	// And only in a match with one human (the launcher's own, watched from its observer seat): a real match's observer with the
	// variables set keeps their HUD, their input and their match - scene 3 could not send its orders there anyway.
	if( !gxProbeMaySeeOthers() || !GameLogic::gxCheatsAllowed() )
	{
		fprintf( stderr, "[GXBENCH] off at f=%u: another human is in this network match\n", (unsigned)frame );
		fflush( stderr );
		b.phase = BENCH_OFF;
		return;
	}
	takeInput();
	if( !b.hudHidden && frame >= 1 )
	{
		// A clean picture of the battle, as every benchmark shows: no command bar, no HUD readouts. Runtime state only, never saved.
		HideControlBar( TRUE );
		if( TheInGameUI != NULL && !TheInGameUI->isHudOverlayHidden() )
			TheInGameUI->toggleHudOverlay();
		b.hudHidden = TRUE;
	}
	if( b.army )
	{
		if( !b.powersSent && frame >= (UnsignedInt)gxBenchPowerSendFrame( LOGICFRAMES_PER_SECOND ) )
			sendPowers( frame );
		if( !b.armySent && frame >= (UnsignedInt)gxBenchArmySendFrame( LOGICFRAMES_PER_SECOND ) )
			sendArmy( frame );
		if( frame == b.spawnFrame && b.armyLo == 0 && TheGameLogic != NULL )
			b.armyLo = (UnsignedInt)TheGameLogic->getObjectIDCounter();	// before this frame's dispatch: the client runs first
		if( !b.armyLanded && frame > b.spawnFrame && !armyLanded( frame ) )
		{
			finish( "invalid" );	// before the window: no score from a battle that is not the scene
			return;
		}
	}
	if( !b.ringKnown && frame > b.spawnFrame )
		findRing();
	else if( b.ringKnown && frame >= b.sampleFrame + FRONT_SAMPLE_FRAMES )
		sampleFront( frame );
	if( b.ringKnown )
		flyCamera();

	const long long now = gxPerfMonoNs();
	sampleLive( frame, now );
	if( b.phase == BENCH_WAIT && frame >= b.from )
	{
		b.phase = BENCH_MEASURE;
		b.t0 = now;
		b.lastDraw = now;
		b.bucketStart = now;
		b.startFrame = frame;
		b.lastFrame = frame;
		b.frameUs.reserve( 65536 );
		fprintf( stderr, "[GXBENCH] window opens at f=%u\n", (unsigned)frame );
		fflush( stderr );
		return;
	}
	if( b.phase != BENCH_MEASURE )
		return;

	while( now - b.bucketStart >= 1000000000LL )
	{
		b.cur.full = true;
		b.secs.push_back( b.cur );
		b.cur = GXBenchSecond();
		b.bucketStart += 1000000000LL;
	}
	if( frame > b.lastFrame )
	{
		b.cur.ticks += (int)( frame - b.lastFrame );
		b.lastFrame = frame;
	}
	if( frame >= b.from + b.frames )
		finish( "complete" );
	else if( now - b.t0 > b.maxNs )
		finish( "timeout" );
}

void gxBenchmarkFrameDrawn()
{
	BenchState &b = s_bench;
	if( b.phase == BENCH_WAIT || b.phase == BENCH_MEASURE )
		++b.liveDrawn;
	if( b.phase != BENCH_MEASURE )
		return;
	const long long now = gxPerfMonoNs();
	const long long us = ( now - b.lastDraw ) / 1000;
	b.frameUs.push_back( (unsigned int)( us < 0 ? 0 : ( us > 0x7fffffffLL ? 0x7fffffffLL : us ) ) );
	b.lastDraw = now;
	++b.cur.drawn;
	if( b.curShot >= 0 && b.curShot < GX_BENCH_SHOTS )
	{
		++b.shotFrames[ b.curShot ];
		b.shotUs[ b.curShot ] += (double)( us < 0 ? 0 : us );
	}
}

const GXBenchHudView *gxBenchmarkHudView()
{
	const BenchState &b = s_bench;
	if( ( b.phase != BENCH_WAIT && b.phase != BENCH_MEASURE && b.phase != BENCH_CARD ) || !b.everInGame || TheGameLogic == NULL
		|| !TheGameLogic->isInGame() || TheGameLogic->isInShellGame() || TheDisplay == NULL )
		return NULL;
	static GXBenchHudView v;
	v.on = b.hudOn != FALSE;
	v.fps = b.fps;
	v.tps = b.tps;
	v.units = b.liveUnits;
	v.logicHz = LOGICFRAMES_PER_SECOND;
	const Real t = (Real)TheGameLogic->getFrame() + TheDisplay->getLogicPhase();
	Real p = ( t - (Real)b.from ) / (Real)b.frames;
	v.progress = p < 0.0f ? 0.0f : ( p > 1.0f ? 1.0f : p );
	if( b.phase == BENCH_CARD )
	{
		v.phase = GXBenchHudView::CARD;
		v.status = b.status;
		v.cardAge = (float)( (double)( gxPerfMonoNs() - b.cardAt ) / 1.0e9 );
		const int left = (int)ceilf( (float)CARD_SECONDS - v.cardAge );
		v.secondsLeft = left < 0 ? 0 : left;
		v.sum = b.sum;
		for( int i = 0; i < GX_BENCH_SHOTS; ++i )
			v.shotFps[ i ] = gxBenchShotFps( b.shotFrames[ i ], b.shotUs[ i ] );
		v.seats = b.seats;
		v.armyUnits = b.armyUnits;
		v.simulatedSeconds = (int)( ( b.lastFrame - b.startFrame ) / LOGICFRAMES_PER_SECOND );
		v.windowSeconds = (int)( b.frames / LOGICFRAMES_PER_SECOND );
	}
	else if( b.phase == BENCH_MEASURE )
	{
		v.phase = GXBenchHudView::MEASURING;
		v.shot = b.curShot;
		const int left = (int)ceilf( ( (Real)( b.from + b.frames ) - t ) / (Real)LOGICFRAMES_PER_SECOND );
		v.secondsLeft = left < 0 ? 0 : left;
	}
	else
	{
		v.phase = GXBenchHudView::WARMING;
		v.shot = 0;
		const int left = (int)ceilf( ( (Real)b.from - t ) / (Real)LOGICFRAMES_PER_SECOND );
		v.secondsLeft = left < 0 ? 0 : left;
	}
	return &v;
}

bool gxBenchmarkEsc()
{
	BenchState &b = s_bench;
	if( b.phase == BENCH_CARD )
	{
		leave();
		return true;
	}
	if( ( b.phase == BENCH_WAIT || b.phase == BENCH_MEASURE ) && b.everInGame && TheGameLogic != NULL && TheGameLogic->isInGame()
		&& !TheGameLogic->isInShellGame() )
	{
		fprintf( stderr, "[GXBENCH] Esc at f=%u: stopped\n", (unsigned)TheGameLogic->getFrame() );
		finish( "stopped" );
		return true;
	}
	return false;
}

void gxBenchmarkHudCost( long long ns )
{
	BenchState &b = s_bench;
	if( b.phase != BENCH_MEASURE )
		return;
	b.hudNs += ns;
	if( ns > b.hudMaxNs )
		b.hudMaxNs = ns;
	++b.hudFrames;
}
