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

// FILE: GXFarHouses.h ////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 (the owner: "from afar it may load simplified models, not the detailed ones - no
// need to click on them or anything").
//
// World Exploration's ordinary houses from afar. Near the camera a house is one or more of the game's own buildings; past
// the ring of game objects those were up to 9000 more whole models, some four draws each, and in the passage through the
// clouds, where the whole window is in view, 48,000 draws a frame. Here a house is its true footprint pulled up to its
// height, with its roof, a kind of wall and a colour (worldserver/houses.py, at the end of a chunk's payload): sixteen
// chunks' houses in one static buffer, one picture for all, one draw.
//
// Drawn are the houses of the window's chunks that hold no game objects - and, with the camera high up (aloft), of all of
// them: the objects' own models are then left out of the scene (RTS3DScene::Visibility_Check, DRAWABLE_STATUS_GX_HOUSE).
// Nothing of it is game logic, nothing can be picked.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "W3DDevice/GameClient/GXFarBuildings.h"		// Light

#include <cstddef>
#include <memory>
#include <vector>

class CameraClass;

namespace GXFarHouses
{
	enum Roof { ROOF_FLAT, ROOF_SADDLE, ROOF_HIP };

	/// A house as it comes: its footprint's corners (counter-clockwise, world units from its chunk's corner) and a flat
	/// roof's triangles are in the place's lists.
	struct House
	{
		unsigned long long id;				///< its game objects' ids are id << 8 | n
		Real z, high;									///< the ground, the walls (world units)
		UnsignedByte corners, wall, roof, storeys;
		UnsignedByte colour[3], top[3];
		UnsignedInt firstCorner, firstIndex, indices;
		Bool solid;										///< drawn near too: its objects (the boxes) are unseen; fallen, its rubble is
		UnsignedInt firstBox, boxCount;
	};
	struct Portal { Real x, y, z, angle, width; };
	struct Houses
	{
		std::vector<Portal> portals;
		std::vector<House> houses;
		std::vector<Real> xy;
		std::vector<UnsignedByte> index;
		std::vector<Real> box;				///< the solid ones' objects: length, width
		Bool anySolid = FALSE;
		const House *find(unsigned long long id) const;
	};
	/// The end of a chunk's payload (any thread). Nothing or garbage there: null, and the chunk's houses are drawn as before.
	std::shared_ptr<const Houses> read(const unsigned char *data, size_t size, size_t &used, std::vector<Portal> &portals);

	void reset();														///< a world ends or starts
	void setLight(const GXFarBuildings::Light &light);	///< the map's, for this time of day
	void setWindow(Real chunkUnits, Int winCx, Int winCy);	///< as GXHorizon's

	/// Which chunks' houses there are now, told whole: begin, put for each, end (the others go). shown: drawn now. fell: the
	/// houses (ids) that stand no more; `serial` changes with it.
	void begin();
	void put(Int cx, Int cy, const std::shared_ptr<const Houses> &houses, const std::vector<unsigned long long> &fell, Int serial, Bool shown);
	void end();

	/// The camera so high that every house is drawn this way.
	void setAloft(Bool aloft);
	Bool aloft();

	/// In the scene, once its opaque world is in: with its depth.
	void draw(CameraClass &camera);

	/// THEIR SHADOWS (13/12/2026): stencil volumes as the game's own objects cast, laid with the houses into static buffers.
	/// Between draw() and the end of the scene, from W3DVolumetricShadowManager::renderShadows, which has set the states for
	/// counting. lowBits: the stencil's bits the count may use.
	Bool shadowsWanted();
	void drawShadows(UnsignedInt lowBits);
	/// In how many of those volumes the eye is: so much the count is short of (a camera at street level, in a house's shade).
	Int shadowsOverEye();
	void sceneEnds();												///< no more shadows until the next draw()
}
