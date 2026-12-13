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

// FILE: GXFarBuildings.h /////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 (the owner: the real buildings are to be seen always - zoomed out too, and
// where they stand outside the classic playing field).
//
// A place's real buildings (worldserver/realbuildings.py, up to 300 within 5.5 km) are game objects only near the
// camera; the far view draws no objects at all. Here they are once more, as light bodies (worldserver/farmodels.py): all
// of them in a few static vertex buffers, a draw for each kind of wall - some 20 draws for a whole city. Drawn are
//	- in the near view, those that are no object now: in the window with the scene's own depth, past it behind everything
//	  the window has and behind the far land's hills;
//	- in the far view, all of them, over the satellite picture.
// Nothing of it is game logic. The message is read and lit on a thread; the game thread uploads and draws.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

#include <cstddef>

class CameraClass;

namespace GXFarBuildings
{
	/// The light the game's own buildings stand in (the map's for this time of day).
	struct Light { Real toSun[3][3], diffuse[3][3], ambient[3]; Int lights; };

	enum Near { NEAR_OBJECT, NEAR_MISSING, NEAR_OUTSIDE };	///< it is an object now; in the window but none; past the window
	enum Damage { WHOLE, BURNT, RUIN };

	void reset();																	///< a world ends or starts: everything goes
	void submit(const unsigned char *data, size_t size, const Light &light);	///< the server's message, copied
	void setWindow(Real chunkUnits, Int winCx, Int winCy);		///< as GXHorizon's
	Int count();																	///< how many there are to draw (0 until they are ready)
	void where(Int building, unsigned long long *id, double *x, double *y);	///< its object's id, its absolute world units
	void set(Int building, Near nearView, Damage damage);			///< all start NEAR_OBJECT, WHOLE
	Damage damageOf(Int building);

	/// The near view, when its opaque world, the far land and the clouds over it are in.
	void drawNear(CameraClass &camera);
	/// The far view, after its land: this much of them (0..1). clearDepth: over a scene. The camera's far plane stays out past
	/// them until giveBack - what is drawn between (the smoke) is measured by the same depth.
	void drawFar(CameraClass &camera, Real amount, Bool clearDepth);
	void giveBack(CameraClass &camera);
}
