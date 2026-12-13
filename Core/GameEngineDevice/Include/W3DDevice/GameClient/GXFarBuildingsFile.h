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

// FILE: GXFarBuildingsFile.h /////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026: the world server's message of a place's real buildings as light bodies
// (worldserver/farmodels.py says what is in it), read into plain arrays. Nothing of the engine: a test builds it alone.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace GXFarBuildingsFile
{
	struct Building { uint64_t id; double x, y; float z, reach, high; };
	struct Part
	{
		uint16_t building;
		uint8_t ruin, kind, colour[3], burnt[3];
		uint32_t firstCorner, corners, firstIndex, indices;
	};
	struct Corner { float x, y, z, nx, ny, nz, u, v; };		///< from the building's foot, world units
	struct Place
	{
		uint32_t kinds = 0, side = 0;							///< of the walls' pictures: side x side RGBA each
		std::vector<uint8_t> pictures;
		std::vector<Building> buildings;
		std::vector<Part> parts;									///< kind by kind
		std::vector<Corner> corners;
		std::vector<uint16_t> indices;						///< into the part's corners
	};

	/// FALSE: not such a message, or one that does not hold together (then `out` is not to be used)
	inline bool read(const unsigned char *data, size_t size, Place &out)
	{
		size_t at = 0;
		auto take = [&](void *to, size_t n) { if (size - at < n) return false; memcpy(to, data + at, n); at += n; return true; };
		char magic[4];
		uint16_t head[4];
		uint32_t counts[3];
		if (data == nullptr || !take(magic, 4) || memcmp(magic, "GXFB", 4) != 0 || !take(head, 8) || !take(counts, 12) || head[0] != 1) return false;
		out.kinds = head[1];
		out.side = head[2];
		const size_t buildings = head[3], parts = counts[0], corners = counts[1], indices = counts[2];
		if (out.kinds < 1 || out.kinds > 64 || out.side < 4 || out.side > 256 || (out.side & (out.side - 1)) != 0) return false;
		const size_t pictures = (size_t)out.kinds * out.side * out.side * 4;
		if (size - at != pictures + buildings * 40 + parts * 28 + corners * 14 + indices * 2) return false;
		out.pictures.resize(pictures);
		take(out.pictures.data(), pictures);
		out.buildings.resize(buildings);
		for (Building &b : out.buildings) {
			uint32_t spare = 0;
			take(&b.id, 8); take(&b.x, 8); take(&b.y, 8); take(&b.z, 4); take(&b.reach, 4); take(&b.high, 4); take(&spare, 4);
		}
		out.parts.resize(parts);
		for (Part &p : out.parts) {
			uint16_t spare = 0;
			take(&p.building, 2); take(&p.ruin, 1); take(&p.kind, 1); take(p.colour, 3); take(p.burnt, 3); take(&spare, 2);
			take(&p.firstCorner, 4); take(&p.corners, 4); take(&p.firstIndex, 4); take(&p.indices, 4);
			if (p.building >= buildings || p.kind >= out.kinds || p.corners > 65535 || (size_t)p.firstCorner + p.corners > corners ||
					(size_t)p.firstIndex + p.indices > indices || p.indices % 3 != 0) return false;
		}
		out.corners.resize(corners);
		for (Corner &c : out.corners) {
			int16_t p[3], t[2];
			int8_t n[4];
			take(p, 6); take(n, 4); take(t, 4);
			c.x = p[0] / 8.0f; c.y = p[1] / 8.0f; c.z = p[2] / 8.0f;
			c.nx = n[0] / 127.0f; c.ny = n[1] / 127.0f; c.nz = n[2] / 127.0f;
			c.u = t[0] / 64.0f; c.v = t[1] / 64.0f;
		}
		out.indices.resize(indices);
		if (indices > 0) take(out.indices.data(), indices * 2);
		for (const Part &p : out.parts) {
			for (uint32_t k = 0; k < p.indices; ++k) if (out.indices[p.firstIndex + k] >= p.corners) return false;
		}
		return true;
	}
}
