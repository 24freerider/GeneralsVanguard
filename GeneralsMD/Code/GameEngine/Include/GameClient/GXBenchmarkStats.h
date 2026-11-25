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

// GeneralsX: THE LAUNCHER BENCHMARK'S NUMBERS (a "Run benchmark" like every
// triple-A launcher). The arithmetic only, with no engine include, so scripts/test/bench-stats-test.cpp pins exactly what the result
// screen shows. GXBenchmark.cpp collects the inputs; nothing here is read by the simulation.
//
// WHAT EACH NUMBER MEANS, so the result screen and any forum post agree:
//   fpsAvg      drawn frames / wall seconds of the measured window.
//   fps1Low     the slowest 1% of frames (at least one), TIME-WEIGHTED: their count / their summed time. The common "1% low";
//               a mean of their per-frame fps would overweight the least-bad of them.
//   fps01Low    the same over the slowest 0.1%.
//   frameP99Ms  the 99th-percentile frame time, nearest rank.
//   tpsAvg      logic ticks / wall seconds - the game speed the player got (60 is full speed on a 60 Hz build).
//   tpsMin      the worst FULL wall-clock second's ticks. A partial last second is not a second; with no full second at all it
//               falls back to the average rather than reading as a stall.

#pragma once

#include <algorithm>
#include <functional>
#include <vector>

struct GXBenchSecond
{
	int drawn = 0;		///< frames that reached the screen in this wall second
	int ticks = 0;		///< logic frames simulated in it
	bool full = false;	///< a whole second; the window's last, partial bucket is not
};

struct GXBenchSummary
{
	int frames = 0;
	double seconds = 0.0;
	double fpsAvg = 0.0;
	double fps1Low = 0.0;
	double fps01Low = 0.0;
	double frameP99Ms = 0.0;
	double frameMaxMs = 0.0;
	double tpsAvg = 0.0;
	double tpsMin = 0.0;
};

/// count / summed time of the slowest `share` of `sortedDesc` (slowest first), at least one frame.
inline double gxBenchLowFps( const std::vector<unsigned int> &sortedDesc, double share )
{
	if( sortedDesc.empty() )
		return 0.0;
	size_t n = (size_t)( (double)sortedDesc.size() * share + 0.999999 );
	if( n < 1 )
		n = 1;
	if( n > sortedDesc.size() )
		n = sortedDesc.size();
	double us = 0.0;
	for( size_t i = 0; i < n; ++i )
		us += (double)sortedDesc[ i ];
	return ( us > 0.0 ) ? (double)n * 1.0e6 / us : 0.0;
}

/// frameUs: every measured frame's interval in microseconds, in arrival order. secs: the per-wall-second buckets.
inline GXBenchSummary gxBenchSummarize( const std::vector<unsigned int> &frameUs, const std::vector<GXBenchSecond> &secs,
	double wallSec, int ticks )
{
	GXBenchSummary s;
	s.frames = (int)frameUs.size();
	s.seconds = ( wallSec > 0.0 ) ? wallSec : 0.0;
	if( s.seconds > 0.0 )
	{
		s.fpsAvg = (double)s.frames / s.seconds;
		s.tpsAvg = (double)ticks / s.seconds;
	}

	if( !frameUs.empty() )
	{
		std::vector<unsigned int> desc( frameUs );
		std::sort( desc.begin(), desc.end(), std::greater<unsigned int>() );
		s.fps1Low = gxBenchLowFps( desc, 0.01 );
		s.fps01Low = gxBenchLowFps( desc, 0.001 );
		s.frameMaxMs = (double)desc.front() / 1000.0;
		// nearest rank on the ascending order: rank ceil(0.99 * n), 1-based
		const size_t n = desc.size();
		size_t rank = (size_t)( 0.99 * (double)n + 0.999999 );
		if( rank < 1 )
			rank = 1;
		if( rank > n )
			rank = n;
		s.frameP99Ms = (double)desc[ n - rank ] / 1000.0;
	}

	bool anyFull = false;
	int worst = 0;
	for( size_t i = 0; i < secs.size(); ++i )
	{
		if( !secs[ i ].full )
			continue;
		if( !anyFull || secs[ i ].ticks < worst )
			worst = secs[ i ].ticks;
		anyFull = true;
	}
	s.tpsMin = anyFull ? (double)worst : s.tpsAvg;
	return s;
}
