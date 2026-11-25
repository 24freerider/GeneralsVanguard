/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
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

// GeneralsX: The minimap view box's guard band (W3DRadar::drawViewBox). Header-only and engine-free so
// scripts/test/viewbox-clip-test.cpp can include it as is.
//
// drawViewBox projects each view corner straight to radar pixels. At a near-grazing camera pitch (an observer's uncapped pitch,
// zoomed far out) a far corner lands tens of thousands of pixels off the radar, and ClipLine2D (GameClient/Line2D.cpp)
// multiplies in 32-bit Int - (x2 - x1) * (clipTop - y1) - which then passes 2^31. Each edge is cut to this band first, in double,
// along its own line (a clamp of each corner would bend the edge); an edge already inside it comes back bit-identical.

#pragma once

#include <cmath>

/// Pixels the guard band reaches past the radar's clip region on every side. ClipLine2D's worst product is then
/// (span + 2 * GX_VIEWBOX_GUARD) * (span + GX_VIEWBOX_GUARD), about 8.4e8 for an 8K-wide clip region: under 2^31 with room.
constexpr double GX_VIEWBOX_GUARD = 16384.0;

/// Liang-Barsky: cut the segment a-b to the box lo..hi. FALSE when no part of it is inside (or a coordinate is not finite);
/// TRUE with a and b moved onto the box's edges where they were outside it, untouched where they were in.
inline bool gxClipSegment( double &ax, double &ay, double &bx, double &by, double loX, double loY, double hiX, double hiY )
{
	if( !std::isfinite( ax ) || !std::isfinite( ay ) || !std::isfinite( bx ) || !std::isfinite( by ) )
		return false;
	const double dx = bx - ax;
	const double dy = by - ay;
	const double p[ 4 ] = { -dx, dx, -dy, dy };
	const double q[ 4 ] = { ax - loX, hiX - ax, ay - loY, hiY - ay };
	double t0 = 0.0;
	double t1 = 1.0;
	for( int i = 0; i < 4; ++i )
	{
		if( p[ i ] == 0.0 )
		{
			if( q[ i ] < 0.0 )
				return false;	// parallel to this edge, and outside it
			continue;
		}
		const double t = q[ i ] / p[ i ];
		if( p[ i ] < 0.0 )
		{
			if( t > t1 )
				return false;
			if( t > t0 )
				t0 = t;
		}
		else
		{
			if( t < t0 )
				return false;
			if( t < t1 )
				t1 = t;
		}
	}
	const double x0 = ax;
	const double y0 = ay;
	if( t1 < 1.0 )
	{
		bx = x0 + t1 * dx;
		by = y0 + t1 * dy;
	}
	if( t0 > 0.0 )
	{
		ax = x0 + t0 * dx;
		ay = y0 + t0 * dy;
	}
	return true;
}
