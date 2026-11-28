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

// GeneralsX: THE BENCHMARK'S CAMERA SHOTS.
// Four fixed shots over the measured window, cut at fixed fractions of it, each a function of the
// window's progress p and the armies' centre and front only - so a moment of the battle is filmed the same way on every machine
// and every run (GXBenchmark.inl drives p by interpolated LOGIC time). The maths only, with no engine include, so
// scripts/test/bench-stats-test.cpp pins it.
//
// A pose is what the view is given: the look-at point (x, y), the heading the camera looks along (world radians), the pitch
// (radians, inside the player's own 20..60 deg range - nothing a player could not see) and the height above the look-at point the
// camera has at the default pitch (its distance; the pitch then swings it down round the look-at point).

#pragma once

#include <math.h>
#include <string>

enum { GX_BENCH_SHOTS = 4 };

/// The scene version these shots film, written into the result file as scene.version: the launcher stamps a history row with the
/// ENGINE's version, so a launcher newer than its engine cannot label an old one-lap run as this one.
/// Keep equal to gxio::bench::SCENE_VERSION; 1 was the one lap at the player's own camera height (no key written), 2 these shots
/// over the stress option's one-tank armies, 3 Battle's mixed armies (GXBenchmarkArmy.h).
enum { GX_BENCH_SCENE_VERSION = 3 };

/// The label the launcher sent ("bench-v<N>-<scene>-<seats>", gxio::bench::label), echoed with the scene version this engine
/// actually films: a launcher that asked for another scene then refuses the file as a different run instead of filing these
/// results under its own version (an old launcher whose self-update was deferred). A label of any
/// other form is echoed as sent.
inline std::string gxBenchFilmedLabel( const std::string &asked )
{
	size_t i = 7;
	if( asked.compare( 0, i, "bench-v" ) != 0 )
		return asked;
	while( i < asked.size() && asked[ i ] >= '0' && asked[ i ] <= '9' )
		++i;
	if( i == 7 || i >= asked.size() || asked[ i ] != '-' )
		return asked;
	return "bench-v" + std::to_string( (int)GX_BENCH_SCENE_VERSION ) + asked.substr( i );
}

struct GXBenchPose
{
	float x = 0.0f, y = 0.0f;
	float heading = 0.0f;
	float pitch = 0.0f;
	float height = 0.0f;
};

/// Where shot i starts, as a fraction of the window; gxBenchShotStart(GX_BENCH_SHOTS) is 1.
inline float gxBenchShotStart( int i )
{
	static const float k[ GX_BENCH_SHOTS + 1 ] = { 0.0f, 0.22f, 0.47f, 0.72f, 1.0f };
	return k[ i < 0 ? 0 : ( i > GX_BENCH_SHOTS ? GX_BENCH_SHOTS : i ) ];
}

/// The shot on screen at progress p (clamped to the window).
inline int gxBenchShotAt( float p )
{
	for( int i = 0; i < GX_BENCH_SHOTS - 1; ++i )
		if( p < gxBenchShotStart( i + 1 ) )
			return i;
	return GX_BENCH_SHOTS - 1;
}

inline const char *gxBenchShotName( int i )
{
	static const char *const k[ GX_BENCH_SHOTS ] = { "OVERVIEW", "FRONT LINE", "FLY-THROUGH", "ORBIT" };
	return ( i >= 0 && i < GX_BENCH_SHOTS ) ? k[ i ] : "";
}

/// The pose at progress p, round the armies' centre (cx, cy) with their front `front` from it (the live median radius).
inline GXBenchPose gxBenchShotPose( float p, float cx, float cy, float front )
{
	const float DEG = 3.14159265f / 180.0f;
	if( p < 0.0f ) p = 0.0f;
	if( p > 1.0f ) p = 1.0f;
	const int shot = gxBenchShotAt( p );
	const float s0 = gxBenchShotStart( shot ), s1 = gxBenchShotStart( shot + 1 );
	const float u = ( p - s0 ) / ( s1 - s0 );	// this shot's own progress, 0..1
	GXBenchPose o;
	o.x = cx;
	o.y = cy;
	switch( shot )
	{
	case 0:	// OVERVIEW: high over the centre, the whole fight in frame, a slow 40 deg pan
	{
		const float h = 1.15f * front + 260.0f;
		o.height = h < 520.0f ? 520.0f : ( h > 2200.0f ? 2200.0f : h );
		o.pitch = 50.0f * DEG;
		o.heading = ( 250.0f + 40.0f * u ) * DEG;
		break;
	}
	case 1:	// FRONT LINE: low and close on the armies' front, dollying 50 deg round it, facing the centre
	{
		const float a = ( 20.0f + 50.0f * u ) * DEG;
		o.x = cx + front * cosf( a );
		o.y = cy + front * sinf( a );
		o.heading = a + 180.0f * DEG;
		o.pitch = 24.0f * DEG;
		o.height = 140.0f;
		break;
	}
	case 2:	// FLY-THROUGH: a straight pass over the battle, through the centre, looking where it flies
	{
		const float dir = 35.0f * DEG;
		const float half = 1.1f * ( front > 200.0f ? front : 200.0f );
		const float d = -half + 2.0f * half * u;
		o.x = cx + d * cosf( dir );
		o.y = cy + d * sinf( dir );
		o.heading = dir;
		o.pitch = 32.0f * DEG;
		o.height = 260.0f;
		break;
	}
	default:	// ORBIT: round the centre, where the armies meet, 150 deg over the shot
	{
		const float h = 0.55f * front + 180.0f;
		o.height = h < 260.0f ? 260.0f : ( h > 900.0f ? 900.0f : h );
		o.pitch = 40.0f * DEG;
		o.heading = ( 300.0f + 150.0f * u ) * DEG;
		break;
	}
	}
	return o;
}

/// A shot's average fps: its frames over their summed intervals; 0 for a shot never drawn.
inline double gxBenchShotFps( int frames, double us )
{
	return ( frames > 0 && us > 0.0 ) ? (double)frames * 1.0e6 / us : 0.0;
}
