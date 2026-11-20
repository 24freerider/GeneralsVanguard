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

// FILE: GXHorizon.h //////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 20/11/2026 World Exploration's horizon: the real land past the streamed window, out
// to ~40 km, coarse - hills and valleys in the colours of what covers them, bluer with distance.
//
// The world server sends grids of heights and land cover (worldserver/farterrain.py, M_FARTERRAIN); GXWorldStream hands
// them here. A grid becomes a mesh on a worker thread (positions, the colour of its cover lit by the map's sun, haze,
// the curve of the Earth); the game thread only uploads it. It is drawn after the tactical view's scene, at the
// far depth without writing depth: the real terrain and everything else always hide it, and its own cells are drawn
// from the far ones in (rings round the camera), which is the right overlap for a height field. Nothing of it is game
// logic; a shift of the window only moves it.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

class CameraClass;

namespace GXHorizon
{
	enum { LEVELS = 2 };		///< 0: one chunk a cell, ~10 km each way; 1: four chunks a cell, ~40 km, round a hole for level 0

	/// How a grid is coloured and placed; taken with the grid (the mesh is made from a copy, on the worker).
	struct Look
	{
		UnsignedInt palette[256];		///< land cover class (ESA WorldCover) -> 0x00RRGGBB
		Real toSun[3][3];						///< up to three lights: the direction toward each
		Real diffuse[3][3];
		Int lights;
		Real ambient[3];
		UnsignedInt haze;						///< 0x00RRGGBB the far land fades into
		Real hazeStart, hazeFull;		///< world units from the grid's middle: no haze / the most
		Real earthRadius;						///< world units (the land drops d^2 / 2R with distance)
	};

	void setActive(Bool on);				///< drawn or not (the grids are kept)
	void reset();										///< a world ends or starts: everything goes
	/// The window's south-west chunk (grid chunks): a grid at chunk (ccx, ccy) is drawn (ccx - winCx) chunks east of
	/// the window's origin. A shift only moves the meshes.
	void setWindow(Real chunkUnits, Int winCx, Int winCy);
	/// A grid came: n x n samples `step` chunks apart round chunk (ccx, ccy), heights in world z, rows south to north.
	void submit(Int level, Int ccx, Int ccy, Int step, Int n, const float *heights, const unsigned char *cover, const Look &look);
	Bool has(Int level);						///< a mesh of that level is drawn (or on its way)
	/// The tactical view, right after its scene (W3DView::drawView): at the far depth (viewport MinZ = MaxZ = 1), so only
	/// where nothing was drawn. Not in the water's sky pass: the scene draws the water object only while its bounds are
	/// in view, and the horizon is wanted in every view.
	void drawAfterScene(CameraClass &camera);
}
