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

// FILE: GXPowerLines.h ///////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 17/12/2026 (the owner: "go on with the wires between the pylons").
//
// World Exploration's power lines: the wires between the pylons and poles the world server puts where the lines of
// OpenStreetMap run (worldserver/chunkgen.py _chunk_wires). A chunk's payload ends with them: its PWL1 section, then u32
// that section's size and 'PWL1' - found from the end, before the houses and the bridges are read:
//     'PWL1', u32 count, and a wire: f32 x0 y0 z0 x1 y1 z1 (x / y from the chunk's corner, world z), f32 sag (world
//     units, at the middle), u8 kind (bits: 1 thinner - an earth wire, a house's drop; 2 its far end is on a house),
//     3 bytes of nothing, u64 * 2 what its ends hang on: a prop's id, or with kind 2 at the far end a house's (its
//     objects' ids >> 8); 0 nothing
// (17/12/2026, phase 3) a wire whose pylon, pole or house is down falls: from the end that stands to the ground, in a
// second, with sparks where it tore; both ends down, it lies on the ground. Those are drawn apart, the rest stay laid.
// Each wire is a sagging curve of a few pieces, each piece two thin crossed strips (seen from any side), all the window's
// wires in a few static buffers, laid again only when the window's chunks change. Wider than the real ones (a real wire is
// thinner than a pixel from the game's camera), a little see-through, and not drawn with the camera high up (they would
// only flicker). Nothing of it is game logic: no unit or aircraft minds them.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

class CameraClass;

namespace GXPowerLines
{
	struct Wire
	{
		float a[3], b[3];		///< its ends: x / y from its chunk's corner, world z
		float sag;					///< how far its middle hangs below the straight line, world units
		unsigned char kind;	///< bits: KIND_THIN, KIND_TO_HOUSE
		unsigned long long ids[2];	///< what its ends hang on (0: nothing)
	};
	enum { KIND_THIN = 1, KIND_TO_HOUSE = 2 };
	struct Wires { std::vector<Wire> wires; };

	/// The end of a chunk's payload (any thread): its wires, and how many bytes of the end they take (to leave out of what is
	/// read before them). None there: null, and `trailer` 0.
	std::shared_ptr<const Wires> read(const unsigned char *data, size_t size, size_t &trailer);
	void reset();														///< a world ends or starts
	void setWindow(Real chunkUnits, Int winCx, Int winCy);
	/// Which chunks' wires there are now, told whole: begin, put for each, end.
	void begin();
	void put(Int cx, Int cy, const std::shared_ptr<const Wires> &wires);
	void end();
	/// Every few logic frames: which ends are down now. down(id, house): that prop (house: that house) fell. The ends found
	/// down the first time a chunk is looked at lie down at once; those that go down later fall.
	void look(const std::function<Bool(unsigned long long id, Bool house)> &down);
	Bool any();															///< wires in the window
	/// The camera's height above the ground (world units): too high up, nothing is drawn.
	void setCameraHeight(Real height);
	/// In the scene, once its opaque world is in.
	void draw(CameraClass &camera);
}
