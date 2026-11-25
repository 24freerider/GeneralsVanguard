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
// The file is "gxbench=1" then key=value lines (writeResult). Status: "complete", "timeout", or "stopped" (the player left the match). A missing file means the engine never got
// that far - the launcher says so and reads the log for why.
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
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Display.h"
#include "GameClient/GUICallbacks.h"
#include "GameClient/GXBenchmarkStats.h"
#include "GameClient/GXPerfReport.h"	// gxPerfMonoNs: the same clock as the PERF rows
#include "GameClient/GXReplayDiag.h"	// gxReplayDiagPutDeviceFacts: the privacy-screened cpu / gpu / os facts
#include "GameClient/InGameUI.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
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

	Bool everInGame = FALSE;
	Bool hudHidden = FALSE;

	// the ring the camera flies, from the armies just after they spawned
	Bool ringKnown = FALSE;
	Real cx = 0.0f, cy = 0.0f, r = 0.0f;
	// the front the camera follows: the live armies' median radius, sampled every FRONT_SAMPLE_FRAMES logic frames
	Real rPrev = 0.0f, rNext = 0.0f;
	UnsignedInt sampleFrame = 0;
	Int armyUnits = 0;

	// the window
	long long t0 = 0;
	long long lastDraw = 0;
	long long bucketStart = 0;
	UnsignedInt startFrame = 0;
	UnsignedInt lastFrame = 0;
	std::vector<unsigned int> frameUs;
	std::vector<GXBenchSecond> secs;
	GXBenchSecond cur;
};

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
	if( b.frames < 1 )
		b.frames = 1;
	b.phase = BENCH_WAIT;
	fprintf( stderr, "[GXBENCH] on: label=%s from=%u frames=%u unit=%s out=%s\n", b.label.c_str(), (unsigned)b.from,
		(unsigned)b.frames, b.unit.c_str(), b.out.c_str() );
	fflush( stderr );
}

enum { FRONT_SAMPLE_FRAMES = LOGICFRAMES_PER_SECOND };
const Real CAMERA_MIN_RADIUS = 120.0f;

/// The median distance of the live stress units from (x, y), and how many there are (-1 with none). The object list in list order,
/// read only: the same answer after the same logic frame on every run. Median, so a straggler cannot drag the camera out.
Real frontRadius( Real x, Real y, Int *count )
{
	const BenchState &b = s_bench;
	std::vector<Real> d;
	for( Object *o = TheGameLogic->getFirstObject(); o != NULL; o = o->getNextObject() )
	{
		const ThingTemplate *t = o->getTemplate();
		if( t == NULL || o->isEffectivelyDead() || strcmp( t->getName().str(), b.unit.c_str() ) != 0 )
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
		const ThingTemplate *t = o->getTemplate();
		if( t == NULL || o->isEffectivelyDead() || strcmp( t->getName().str(), b.unit.c_str() ) != 0 )
			continue;
		sx += o->getPosition()->x;
		sy += o->getPosition()->y;
		++n;
	}
	b.armyUnits = n;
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
	b.rPrev = b.rNext;
	if( n >= 4 )
		b.rNext = ( r < CAMERA_MIN_RADIUS ) ? CAMERA_MIN_RADIUS : r;
	b.sampleFrame = frame;
}

/// One lap round the battle over the window, on the armies' front as they close on the centre (sampleFront), always facing the
/// centre. Driven by interpolated LOGIC time (frame + render phase), so the view at a given moment of the battle is the same on every
/// run and on every machine, however fast it draws; the player's wheel and edge-scroll are overridden every frame.
void flyCamera()
{
	BenchState &b = s_bench;
	if( TheTacticalView == NULL || TheDisplay == NULL )
		return;
	const Real t = (Real)TheGameLogic->getFrame() + TheDisplay->getLogicPhase();
	Real p = ( t - (Real)b.from ) / (Real)b.frames;
	if( p < 0.0f ) p = 0.0f;
	if( p > 1.0f ) p = 1.0f;
	Real a = ( t - (Real)b.sampleFrame ) / (Real)FRONT_SAMPLE_FRAMES;
	if( a < 0.0f ) a = 0.0f;
	if( a > 1.0f ) a = 1.0f;
	const Real theta = 2.0f * PI * p;
	const Real rc = b.rPrev + ( b.rNext - b.rPrev ) * a;
	Coord3D target;
	target.x = b.cx + rc * Cos( theta );
	target.y = b.cy + rc * Sin( theta );
	target.z = 0.0f;
	TheTacticalView->setZoomToDefault();
	TheTacticalView->setPitchToDefault();
	// W3DView::buildCameraPosition: the camera sits behind its target along (angle - ViewDefaultYawRadians) + pi/2, so this faces
	// the ring's centre from outside it.
	TheTacticalView->setAngle( theta + PI * 0.5f + ViewDefaultYawRadians );
	TheTacticalView->lookAt( &target );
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
	kv( o, "label", b.label.c_str() );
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

void finish( const char *status )
{
	BenchState &b = s_bench;
	if( b.phase == BENCH_MEASURE )
	{
		const long long now = gxPerfMonoNs();
		if( b.cur.drawn > 0 || b.cur.ticks > 0 )
		{
			b.cur.full = false;
			b.secs.push_back( b.cur );
		}
		const GXBenchSummary s = gxBenchSummarize( b.frameUs, b.secs, (double)( now - b.t0 ) / 1.0e9, (int)( b.lastFrame - b.startFrame ) );
		writeResult( status, s );
	}
	else
	{
		writeResult( status, GXBenchSummary() );
	}
	b.phase = BENCH_DONE;
	if( TheGameEngine != NULL )
		TheGameEngine->setQuitting( TRUE );
}

} // namespace

void gxBenchmarkUpdate()
{
	BenchState &b = s_bench;
	if( b.phase == BENCH_UNREAD )
		readEnv();
	if( b.phase == BENCH_OFF || b.phase == BENCH_DONE || TheGameLogic == NULL )
		return;

	if( TheGameLogic->isInShellGame() )
		return;
	if( !TheGameLogic->isInGame() )
	{
		if( b.everInGame )
			finish( "stopped" );	// the player left the match (Esc, Quit) before the window ended
		return;
	}
	b.everInGame = TRUE;

	const UnsignedInt frame = TheGameLogic->getFrame();
	// It reads every player's units and steers the camera to them, so it is held exactly where GX_CAM is (gxProbeMaySeeOthers,
	// GameClient.cpp): another human in this network match and you playing. The launcher's benchmark - all AI, watched from an
	// observer seat - is allowed. Switched off, not finished: no result, no quit, the HUD left alone in somebody's real match.
	if( !gxProbeMaySeeOthers() )
	{
		fprintf( stderr, "[GXBENCH] off at f=%u: another human is in this network match and you are playing\n", (unsigned)frame );
		fflush( stderr );
		b.phase = BENCH_OFF;
		return;
	}
	if( !b.hudHidden && frame >= 1 )
	{
		// A clean picture of the battle, as every benchmark shows: no command bar, no HUD readouts. Runtime state only, never saved.
		HideControlBar( TRUE );
		if( TheInGameUI != NULL && !TheInGameUI->isHudOverlayHidden() )
			TheInGameUI->toggleHudOverlay();
		b.hudHidden = TRUE;
	}
	if( !b.ringKnown && frame > b.spawnFrame )
		findRing();
	else if( b.ringKnown && frame >= b.sampleFrame + FRONT_SAMPLE_FRAMES )
		sampleFront( frame );
	if( b.ringKnown )
		flyCamera();

	const long long now = gxPerfMonoNs();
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
	if( b.phase != BENCH_MEASURE )
		return;
	const long long now = gxPerfMonoNs();
	const long long us = ( now - b.lastDraw ) / 1000;
	b.frameUs.push_back( (unsigned int)( us < 0 ? 0 : ( us > 0x7fffffffLL ? 0x7fffffffLL : us ) ) );
	b.lastDraw = now;
	++b.cur.drawn;
}
