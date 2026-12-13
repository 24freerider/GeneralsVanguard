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

// FILE: GXFarHouses.cpp //////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 World Exploration's ordinary houses from afar - see GXFarHouses.h.
//
// BLOCKS of 4 x 4 chunks. A block's corners (from its own south-west corner, lit, in their colour) and indices lie chunk by
// chunk in static buffers; what is drawn is runs of neighbouring chunks that are shown. A chunk that becomes game objects or
// stops being one changes a run, not a buffer; only a chunk that came or went, or a house that fell, has its block laid again
// - a few a frame at most.
//
// THE PICTURE. One for all, painted here: eight bands one over another, each four bays wide (it repeats along a wall) and four
// storeys high - a wall higher than that is cut into pieces of four. 128 is the house's own colour (drawn twice as bright).
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXFarHouses.h"

#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/shader.h"
#include "WW3D2/camera.h"
#include "WW3D2/dx8renderer.h"
#include "WW3D2/texture.h"
#include "WW3D2/surfaceclass.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>

namespace
{

using GXFarHouses::House;
using GXFarHouses::Houses;

const UnsignedInt kMagic = 0x31455348u;			// 'HSE1'
const Real kGrain = 8.0f;										// the footprint's steps a world unit
const Int kSide = 4;												// chunks a side of a block
const Int kMostCorners = 65000, kMostIndices = 65500;	// of one pair of buffers (16 bit numbers)
const Real kDeep = 14.0f;										// how far a wall reaches into the ground: 3.5 m, for a slope
const Real kBay = 14.4f;										// a bay: 3.6 m
const Real kPitch = 0.34f;									// a pitched roof rises so much of its depth (houses.py takes it off a known height)
const double kLayAgain = 0.35;							// s between two layings of a block
const double kBudget = 0.0015;							// s a frame for laying blocks (one at least)
const Real kFoot = 0.80f;										// the light at a wall's foot

const Int kFine = 4;												// the picture is painted so many times finer than its own measures below: some houses are seen near
const Int kBands = 8, kPaintWidth = 128, kPaintBand = 128;
const Int kPicWidth = kPaintWidth * kFine, kBand = kPaintBand * kFine, kPicHeight = kBand * kBands, kPicLevels = 8;
enum { BAND_ROOF, BAND_TILES, BAND_WALL };	// (a house's wall: BAND_WALL + its kind)
const Int kWalls = kBands - BAND_WALL;

struct Range { Int part, firstCorner, corners, firstIndex, indices; Bool solid; };
struct Cell
{
	std::shared_ptr<const Houses> houses;
	std::vector<unsigned long long> fell;
	Int serial = 0;
	Bool shown = FALSE, named = FALSE;
	std::vector<Range> ranges;
};
struct Part { DX8VertexBufferClass *vb = nullptr; DX8IndexBufferClass *ib = nullptr; Int corners = 0; };
struct Block
{
	Cell cells[kSide * kSide];
	std::vector<Part> parts;
	Real low = 0.0f, high = 0.0f;			///< of its houses, world z
	Bool dirty = FALSE;
	double laidAt = -1.0e9;
};
typedef std::map<std::pair<Int, Int>, Block> Blocks;

Blocks s_blocks;
GXFarBuildings::Light s_light = {};
Bool s_haveLight = FALSE;
TextureClass *s_picture = nullptr;
Real s_chunkUnits = 640.0f;
Int s_winCx = 0, s_winCy = 0;
Bool s_aloft = FALSE;

double now()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Int floorDiv(Int a, Int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// ------------------------------------------------------------------------------------------------ the picture
struct Painter
{
	std::vector<Real> rgb;
	UnsignedInt seed = 20261212u;
	Int band = 0;
	Painter() : rgb((size_t)kPicWidth * kPicHeight * 3, 128.0f) {}
	Int dice(Int n) { seed = seed * 1664525u + 1013904223u; return (Int)((seed >> 12) % (UnsignedInt)n); }
	Real *at(Int x, Int y) { return &rgb[((size_t)(band * kBand + y) * kPicWidth + x) * 3]; }
	void box(Int x0, Int y0, Int x1, Int y1, Real r, Real g, Real b)		///< x1, y1 not in it; y down
	{
		x0 *= kFine; y0 *= kFine; x1 *= kFine; y1 *= kFine;
		for (Int y = y0 < 0 ? 0 : y0; y < y1 && y < kBand; ++y)
			for (Int x = x0 < 0 ? 0 : x0; x < x1 && x < kPicWidth; ++x) { Real *p = at(x, y); p[0] = r; p[1] = g; p[2] = b; }
	}
	void grey(Int x0, Int y0, Int x1, Int y1, Real v) { box(x0, y0, x1, y1, v, v, v); }
	void shade(Int x0, Int y0, Int x1, Int y1, Real k)
	{
		x0 *= kFine; y0 *= kFine; x1 *= kFine; y1 *= kFine;
		for (Int y = y0 < 0 ? 0 : y0; y < y1 && y < kBand; ++y)
			for (Int x = x0 < 0 ? 0 : x0; x < x1 && x < kPicWidth; ++x) { Real *p = at(x, y); p[0] *= k; p[1] *= k; p[2] *= k; }
	}
	void grain(Real amount)
	{
		for (Int y = 0; y < kBand; ++y)
			for (Int x = 0; x < kPicWidth; ++x) { const Real k = 1.0f + amount * ((Real)dice(201) / 100.0f - 1.0f); Real *p = at(x, y); p[0] *= k; p[1] *= k; p[2] *= k; }
	}
	/** Glass: dark blue-grey, now and then a curtain or the sky in it. */
	void pane(Int x0, Int y0, Int x1, Int y1)
	{
		const Int d = dice(10);
		const Real k = 0.85f + (Real)dice(30) / 100.0f;
		if (d == 0) box(x0, y0, x1, y1, 118.0f * k, 112.0f * k, 100.0f * k);
		else if (d <= 2) box(x0, y0, x1, y1, 76.0f * k, 88.0f * k, 98.0f * k);
		else box(x0, y0, x1, y1, 38.0f * k, 46.0f * k, 55.0f * k);
	}
	void window(Int x0, Int y0, Int x1, Int y1, Real frame)
	{
		grey(x0 - 1, y0 - 1, x1 + 1, y1 + 1, frame);
		pane(x0, y0, x1, y1);
		const Int m = (x0 + x1) / 2;
		grey(m, y0, m + 1, y1, frame);
	}
};

std::vector<std::vector<UnsignedInt> > paint()
{
	Painter p;
	const Int kPicWidth = kPaintWidth, kBand = kPaintBand;		// (the measures here are the coarse ones: Painter)
	const Int bay = kPicWidth / 4, storey = kBand / 4;
	// 0: a flat roof, once over a house: gravel, the parapet round it, ducts and lift houses
	p.band = BAND_ROOF;
	p.grain(0.05f);
	p.grey(0, 0, kPicWidth, 4, 150.0f); p.grey(0, kBand - 4, kPicWidth, kBand, 150.0f);
	p.grey(0, 0, 4, kBand, 150.0f); p.grey(kPicWidth - 4, 0, kPicWidth, kBand, 150.0f);
	p.shade(4, 4, kPicWidth - 4, 7, 0.78f); p.shade(4, 4, 7, kBand - 4, 0.78f);
	for (Int k = 0; k < 7; ++k) {
		const Int x = 14 + p.dice(84), y = 14 + p.dice(84), w = 5 + p.dice(11), h = 5 + p.dice(11);
		p.grey(x + 2, y + 2, x + w + 3, y + h + 3, 84.0f);
		p.grey(x, y, x + w, y + h, 132.0f + (Real)p.dice(34));
	}
	// 1: a pitched roof, the eave at the bottom, the ridge at the top: rows of tiles
	p.band = BAND_TILES;
	p.grain(0.07f);
	for (Int y = 0; y < kBand; y += 8) p.shade(0, y, kPicWidth, y + 2, 0.80f);
	for (Int y = 0; y < kBand; y += 8)
		for (Int x = (y / 8 % 2) * 4; x < kPicWidth; x += 8) p.shade(x, y + 2, x + 1, y + 8, 0.90f);
	p.grey(0, 0, kPicWidth, 3, 146.0f);
	// 2: plaster - a window a bay, its sill, a faint line a storey
	p.band = BAND_WALL + 0;
	p.grain(0.02f);
	for (Int s = 0; s < 4; ++s) {
		p.shade(0, s * storey + storey - 2, kPicWidth, s * storey + storey - 1, 0.90f);
		for (Int b = 0; b < 4; ++b) {
			p.window(b * bay + 11, s * storey + 8, b * bay + 22, s * storey + 23, 150.0f);
			p.grey(b * bay + 9, s * storey + 24, b * bay + 24, s * storey + 25, 152.0f);
			p.shade(b * bay + 9, s * storey + 25, b * bay + 24, s * storey + 26, 0.82f);
		}
	}
	// 3: a block of panels - a window, a loggia, a window, a loggia; the joints
	p.band = BAND_WALL + 1;
	p.grain(0.015f);
	for (Int s = 0; s < 4; ++s) {
		const Int y = s * storey;
		p.shade(0, y + storey - 1, kPicWidth, y + storey, 0.84f);
		for (Int b = 0; b < 4; ++b) {
			const Int x = b * bay;
			p.shade(x, y, x + 1, y + storey, 0.88f);
			if (b % 2 == 0) { p.window(x + 7, y + 9, x + 25, y + 22, 150.0f); continue; }
			p.grey(x + 3, y + 3, x + 30, y + 30, 70.0f);				// the loggia: its shadow, a door and a window in it, the parapet
			p.pane(x + 6, y + 8, x + 13, y + 24);
			p.pane(x + 15, y + 8, x + 27, y + 19);
			p.grey(x + 2, y + 19, x + 31, y + 30, 146.0f - (Real)(p.dice(3) * 9));
			p.grey(x + 2, y + 18, x + 31, y + 19, 100.0f);
		}
	}
	// 4: brick - its courses, light lintels
	p.band = BAND_WALL + 2;
	p.grain(0.08f);
	for (Int y = 0; y < kBand; y += 3) p.shade(0, y, kPicWidth, y + 1, 1.12f);
	for (Int s = 0; s < 4; ++s)
		for (Int b = 0; b < 4; ++b) {
			p.grey(b * bay + 9, s * storey + 5, b * bay + 23, s * storey + 7, 160.0f);
			p.window(b * bay + 10, s * storey + 8, b * bay + 22, s * storey + 24, 155.0f);
			p.grey(b * bay + 8, s * storey + 25, b * bay + 24, s * storey + 26, 158.0f);
		}
	// 5: a curtain of glass - panes of a bay's quarter, a dark strip a storey
	p.band = BAND_WALL + 3;
	for (Int s = 0; s < 4; ++s)
		for (Int k = 0; k < 16; ++k) {
			const Real v = 100.0f + (Real)p.dice(46);
			p.box(k * 8, s * storey, k * 8 + 8, s * storey + storey, v * 0.94f, v, v * 1.06f);
			p.shade(k * 8, s * storey, k * 8 + 1, s * storey + storey, 0.66f);
		}
	for (Int s = 0; s < 4; ++s) p.shade(0, s * storey + storey - 6, kPicWidth, s * storey + storey, 0.62f);
	// 6: an office - strips of windows between strips of concrete
	p.band = BAND_WALL + 4;
	p.grain(0.02f);
	for (Int s = 0; s < 4; ++s) {
		for (Int k = 0; k < 16; ++k) p.pane(k * 8 + 1, s * storey + 8, k * 8 + 8, s * storey + 22);
		p.shade(0, s * storey + 22, kPicWidth, s * storey + 23, 0.75f);
	}
	// 7: a hall of sheet metal - ribs, high strip windows, a gate in the lowest storey
	p.band = BAND_WALL + 5;
	for (Int x = 0; x < kPicWidth; x += 4) { p.shade(x, 0, x + 1, kBand, 0.88f); p.shade(x + 2, 0, x + 3, kBand, 1.06f); }
	for (Int s = 0; s < 4; ++s)
		for (Int k = 0; k < 8; ++k) p.pane(k * 16 + 2, s * storey + 4, k * 16 + 14, s * storey + 9);
	p.grey(bay + 4, kBand - 21, bay + 28, kBand, 96.0f);
	for (Int y = kBand - 20; y < kBand; y += 4) p.grey(bay + 4, y, bay + 28, y + 1, 84.0f);

	std::vector<std::vector<UnsignedInt> > levels(1);
	levels[0].resize((size_t)::kPicWidth * kPicHeight);
	for (size_t k = 0; k < levels[0].size(); ++k) {
		UnsignedInt v = 0xFF000000u;
		for (Int c = 0; c < 3; ++c) { const Real f = p.rgb[k * 3 + c]; v |= (UnsignedInt)(f < 0.0f ? 0.0f : f > 255.0f ? 255.0f : f) << (16 - 8 * c); }
		levels[0][k] = v;
	}
	for (Int l = 1; l < kPicLevels; ++l) {
		const std::vector<UnsignedInt> &up = levels.back();
		const Int w = ::kPicWidth >> l, h = kPicHeight >> l;
		std::vector<UnsignedInt> down((size_t)w * h);
		for (Int y = 0; y < h; ++y)
			for (Int x = 0; x < w; ++x) {
				const UnsignedInt *q = &up[(size_t)(2 * y) * 2 * w + 2 * x], *r = q + 2 * w;
				UnsignedInt v = 0;
				for (Int sh = 0; sh < 32; sh += 8) v |= ((((q[0] >> sh) & 255) + ((q[1] >> sh) & 255) + ((r[0] >> sh) & 255) + ((r[1] >> sh) & 255) + 2) / 4) << sh;
				down[(size_t)y * w + x] = v;
			}
		levels.push_back(down);
	}
	return levels;
}

/** The picture on the card; FALSE: there is none, nothing is drawn. */
Bool needPicture()
{
	static Bool s_failed = FALSE;
	if (s_picture != nullptr) return TRUE;
	if (s_failed) return FALSE;
	const std::vector<std::vector<UnsignedInt> > levels = paint();
	s_picture = NEW_REF(TextureClass, ((unsigned)kPicWidth, (unsigned)kPicHeight, WW3D_FORMAT_A8R8G8B8, (MipCountType)kPicLevels, TextureClass::POOL_MANAGED, false, false));
	if (s_picture != nullptr) {
		s_picture->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
		s_picture->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	for (Int l = 0; s_picture != nullptr && l < kPicLevels; ++l) {
		SurfaceClass *surf = s_picture->Get_Surface_Level(l);
		int pitch = 0;
		unsigned char *bits = surf != nullptr ? (unsigned char *)surf->Lock(&pitch) : nullptr;
		const Int w = kPicWidth >> l, h = kPicHeight >> l;
		if (bits != nullptr) {
			for (Int y = 0; y < h; ++y) memcpy(bits + (size_t)y * pitch, &levels[l][(size_t)y * w], (size_t)w * 4);
			surf->Unlock();
		}
		REF_PTR_RELEASE(surf);
		if (bits == nullptr) REF_PTR_RELEASE(s_picture);
	}
	s_failed = s_picture == nullptr;
	if (s_failed) fprintf(stderr, "[WORLD] the houses from afar: no picture - not drawn\n");
	return s_picture != nullptr;
}

// ------------------------------------------------------------------------------------------------ the bodies
struct Mesh
{
	std::vector<VertexFormatXYZDUV1> corners;
	std::vector<UnsignedShort> indices;
	Real ox = 0.0f, oy = 0.0f;		///< the chunk's corner from the block's

	static UnsignedInt lit(const UnsignedByte rgb[3], Real nx, Real ny, Real nz, Real k)
	{
		UnsignedInt out = 0xFF000000u;
		for (Int c = 0; c < 3; ++c) {
			Real light = s_light.ambient[c];
			for (Int l = 0; l < s_light.lights; ++l) {
				const Real d = nx * s_light.toSun[l][0] + ny * s_light.toSun[l][1] + nz * s_light.toSun[l][2];
				if (d > 0.0f) light += d * s_light.diffuse[l][c];
			}
			if (light > 1.0f) light = 1.0f;
			const Real v = rgb[c] * light * k + 0.5f;
			out |= (UnsignedInt)(v > 255.0f ? 255.0f : v) << (16 - 8 * c);
		}
		return out;
	}
	/** v: 0 the band's top, 1 its bottom (half a point kept off both ends: no other band in it). */
	static Real inBand(Int band, Real v) { return ((Real)band + (0.75f + v * ((Real)kBand - 1.5f)) / (Real)kBand) / (Real)kBands; }
	Int corner(Real x, Real y, Real z, UnsignedInt colour, Real u, Real v)
	{
		VertexFormatXYZDUV1 c;
		c.x = ox + x; c.y = oy + y; c.z = z;
		c.diffuse = colour;
		c.u1 = u; c.v1 = v;
		corners.push_back(c);
		return (Int)corners.size() - 1;
	}
	void triangle(Int a, Int b, Int c)
	{
		indices.push_back((UnsignedShort)a); indices.push_back((UnsignedShort)b); indices.push_back((UnsignedShort)c);
	}
	void quad(Int a, Int b, Int c, Int d) { triangle(a, b, c); triangle(a, c, d); }
};

void walls(Mesh &m, const House &h, const Real *xy)
{
	const Int band = h.wall < kWalls ? BAND_WALL + h.wall : BAND_ROOF;		// (rubble: the gravel)
	const Int strips = (h.storeys + 3) / 4;
	for (Int k = 0; k < h.corners; ++k) {
		const Real *a = xy + 2 * k, *b = xy + 2 * ((k + 1) % h.corners);
		const Real dx = b[0] - a[0], dy = b[1] - a[1], length = sqrtf(dx * dx + dy * dy);
		if (length < 0.4f) continue;
		const Real nx = dy / length, ny = -dx / length;
		const UnsignedInt colour = Mesh::lit(h.colour, nx, ny, 0.0f, 1.0f), foot = Mesh::lit(h.colour, nx, ny, 0.0f, kFoot);
		const Int bays = length < 0.6f * kBay ? 0 : (Int)(length / kBay + 0.5f) > 0 ? (Int)(length / kBay + 0.5f) : 1;
		const Real u0 = bays > 0 ? 0.0f : 0.02f, u1 = bays > 0 ? (Real)bays * 0.25f : 0.02f;		// (a sliver: the wall between two windows)
		for (Int s = 0; s < strips; ++s) {
			const Int from = s * 4, to = from + 4 < h.storeys ? from + 4 : h.storeys;
			const Real z0 = s == 0 ? h.z - kDeep : h.z + h.high * from / h.storeys, z1 = h.z + h.high * to / h.storeys;
			const Real v1 = Mesh::inBand(band, 1.0f - (to - from) * 0.25f), v0 = Mesh::inBand(band, 1.0f);
			const UnsignedInt low = s == 0 ? foot : colour;
			m.quad(m.corner(a[0], a[1], z0, low, u0, v0), m.corner(b[0], b[1], z0, low, u1, v0),
				m.corner(b[0], b[1], z1, colour, u1, v1), m.corner(a[0], a[1], z1, colour, u0, v1));
		}
	}
}

void flatRoof(Mesh &m, const House &h, const Real *xy, const UnsignedByte *index)
{
	// the picture once over the house, along its longest side
	Real best = 0.0f, ax = 1.0f, ay = 0.0f;
	for (Int k = 0; k < h.corners; ++k) {
		const Real *a = xy + 2 * k, *b = xy + 2 * ((k + 1) % h.corners);
		const Real dx = b[0] - a[0], dy = b[1] - a[1], d = dx * dx + dy * dy;
		if (d > best) { best = d; ax = dx; ay = dy; }
	}
	const Real n = sqrtf(ax * ax + ay * ay);
	if (n < 1.0e-3f) return;
	ax /= n; ay /= n;
	Real u0 = 1.0e9f, u1 = -1.0e9f, v0 = 1.0e9f, v1 = -1.0e9f;
	for (Int k = 0; k < h.corners; ++k) {
		const Real u = xy[2 * k] * ax + xy[2 * k + 1] * ay, v = -xy[2 * k] * ay + xy[2 * k + 1] * ax;
		u0 = u < u0 ? u : u0; u1 = u > u1 ? u : u1; v0 = v < v0 ? v : v0; v1 = v > v1 ? v : v1;
	}
	const Real du = u1 - u0 > 0.1f ? u1 - u0 : 0.1f, dv = v1 - v0 > 0.1f ? v1 - v0 : 0.1f;
	const UnsignedInt colour = Mesh::lit(h.top, 0.0f, 0.0f, 1.0f, 1.0f);
	const Int first = (Int)m.corners.size();
	for (Int k = 0; k < h.corners; ++k) {
		const Real u = xy[2 * k] * ax + xy[2 * k + 1] * ay, v = -xy[2 * k] * ay + xy[2 * k + 1] * ax;
		m.corner(xy[2 * k], xy[2 * k + 1], h.z + h.high, colour, 0.005f + 0.99f * (u - u0) / du, Mesh::inBand(BAND_ROOF, (v - v0) / dv));
	}
	for (UnsignedInt k = 0; k + 2 < h.indices; k += 3) m.triangle(first + index[k], first + index[k + 1], first + index[k + 2]);
}

void pitchedRoof(Mesh &m, const House &h, const Real *xy)
{
	// the ridge along the longer side: from the middle of one short side to the other's, shorter for a hip
	const Real e0x = xy[2] - xy[0], e0y = xy[3] - xy[1], e1x = xy[4] - xy[2], e1y = xy[5] - xy[3];
	const Int o = e0x * e0x + e0y * e0y >= e1x * e1x + e1y * e1y ? 0 : 1;		// corner o -> o + 1 is a long side
	Real p[4][2];
	for (Int k = 0; k < 4; ++k) { p[k][0] = xy[2 * ((k + o) % 4)]; p[k][1] = xy[2 * ((k + o) % 4) + 1]; }
	Real lx = p[1][0] - p[0][0], ly = p[1][1] - p[0][1];
	const Real L = sqrtf(lx * lx + ly * ly), W = sqrtf((p[2][0] - p[1][0]) * (p[2][0] - p[1][0]) + (p[2][1] - p[1][1]) * (p[2][1] - p[1][1]));
	if (L < 0.5f || W < 0.5f) return;
	lx /= L; ly /= L;
	const Real in = h.roof == GXFarHouses::ROOF_HIP ? (W * 0.5f < L * 0.49f ? W * 0.5f : L * 0.49f) : 0.0f;
	const Real z0 = h.z + h.high, z1 = z0 + kPitch * W;
	const Real ax = (p[0][0] + p[3][0]) * 0.5f + lx * in, ay = (p[0][1] + p[3][1]) * 0.5f + ly * in;
	const Real bx = (p[1][0] + p[2][0]) * 0.5f - lx * in, by = (p[1][1] + p[2][1]) * 0.5f - ly * in;
	const Real up = 1.0f / sqrtf(1.0f + 4.0f * kPitch * kPitch), out = 2.0f * kPitch * up;		// the slope's normal
	const Real eave = Mesh::inBand(BAND_TILES, 1.0f), ridge = Mesh::inBand(BAND_TILES, 0.0f);
	const Real tiles = 1.0f / (4.0f * kBay), u1 = L * tiles, ui = in * tiles;
	for (Int side = 0; side < 2; ++side) {
		const Real *a = p[side ? 2 : 0], *b = p[side ? 3 : 1];
		const Real sx = side ? -lx : lx, sy = side ? -ly : ly;							// along the eave; outwards is to its right
		const UnsignedInt colour = Mesh::lit(h.top, sy * out, -sx * out, up, 1.0f);
		m.quad(m.corner(a[0], a[1], z0, colour, 0.0f, eave), m.corner(b[0], b[1], z0, colour, u1, eave),
			m.corner(side ? ax : bx, side ? ay : by, z1, colour, u1 - ui, ridge), m.corner(side ? bx : ax, side ? by : ay, z1, colour, ui, ridge));
	}
	for (Int end = 0; end < 2; ++end) {
		const Real *a = p[end ? 3 : 1], *b = p[end ? 0 : 2];
		const Real tx = end ? ax : bx, ty = end ? ay : by, nx = end ? -lx : lx, ny = end ? -ly : ly;
		if (h.roof == GXFarHouses::ROOF_HIP) {
			const UnsignedInt colour = Mesh::lit(h.top, nx * out, ny * out, up, 1.0f);
			m.triangle(m.corner(a[0], a[1], z0, colour, 0.0f, eave), m.corner(b[0], b[1], z0, colour, W * tiles, eave), m.corner(tx, ty, z1, colour, W * 0.5f * tiles, ridge));
		} else {		// the gable: plain wall
			const UnsignedInt colour = Mesh::lit(h.colour, nx, ny, 0.0f, 1.0f);
			const Real v = Mesh::inBand(BAND_WALL, 0.5f);
			m.triangle(m.corner(a[0], a[1], z0, colour, 0.02f, v), m.corner(b[0], b[1], z0, colour, 0.02f, v), m.corner(tx, ty, z1, colour, 0.02f, v));
		}
	}
}

void release(Block &b)
{
	for (size_t k = 0; k < b.parts.size(); ++k) { REF_PTR_RELEASE(b.parts[k].vb); REF_PTR_RELEASE(b.parts[k].ib); }
	b.parts.clear();
	for (Int k = 0; k < kSide * kSide; ++k) b.cells[k].ranges.clear();
}

Bool upload(Part &part, const Mesh &m)
{
	part.corners = (Int)m.corners.size();
	part.vb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)m.corners.size(), DX8VertexBufferClass::USAGE_DEFAULT));
	part.ib = NEW_REF(DX8IndexBufferClass, ((unsigned short)m.indices.size(), DX8IndexBufferClass::USAGE_DEFAULT));
	if (part.vb == nullptr || part.ib == nullptr) return FALSE;
	DX8VertexBufferClass::WriteLockClass lock(part.vb);
	DX8IndexBufferClass::WriteLockClass lockib(part.ib);
	void *v = lock.Get_Vertex_Array();
	UnsignedShort *i = lockib.Get_Index_Array();
	if (v == nullptr || i == nullptr) return FALSE;
	memcpy(v, m.corners.data(), m.corners.size() * sizeof(VertexFormatXYZDUV1));
	memcpy(i, m.indices.data(), m.indices.size() * sizeof(UnsignedShort));
	return TRUE;
}

/** A block's buffers, anew. */
void lay(Block &b)
{
	static Mesh s_mesh;				// (kept: no memory asked for each time)
	release(b);
	b.dirty = FALSE;
	b.laidAt = now();
	b.low = 1.0e9f;
	b.high = -1.0e9f;
	s_mesh.corners.clear();
	s_mesh.indices.clear();
	auto flush = [&]() {
		if (!s_mesh.indices.empty()) {
			b.parts.push_back(Part());
			if (!upload(b.parts.back(), s_mesh)) { release(b); return; }
		}
		s_mesh.corners.clear();
		s_mesh.indices.clear();
	};
	for (Int k = 0; k < kSide * kSide; ++k) {
		Cell &c = b.cells[k];
		if (c.houses == nullptr) continue;
		s_mesh.ox = (Real)(k % kSide) * s_chunkUnits;
		s_mesh.oy = (Real)(k / kSide) * s_chunkUnits;
	  for (Int pass = 0; pass < 2; ++pass) {		// the ordinary ones, then the solid: those are drawn near too
		if (pass == 1 && !c.houses->anySolid) break;
		Range r = { (Int)b.parts.size(), (Int)s_mesh.corners.size(), 0, (Int)s_mesh.indices.size(), 0, pass == 1 };
		auto close = [&]() {
			r.corners = (Int)s_mesh.corners.size() - r.firstCorner;
			r.indices = (Int)s_mesh.indices.size() - r.firstIndex;
			if (r.indices > 0) c.ranges.push_back(r);
		};
		for (size_t i = 0; i < c.houses->houses.size(); ++i) {
			House h = c.houses->houses[i];
			if (h.solid != (pass == 1)) continue;
			if (std::find(c.fell.begin(), c.fell.end(), h.id) != c.fell.end()) {
				if (!h.solid) continue;
				// the rubble of it: a low heap on its footprint, grey
				h.high = 4.0f + (h.high * 0.06f < 14.0f ? h.high * 0.06f : 14.0f);
				h.storeys = 1;
				h.wall = (UnsignedByte)kWalls;
				const UnsignedByte grey[3] = { 92, 87, 80 };
				memcpy(h.colour, grey, 3);
				memcpy(h.top, grey, 3);
			}
			const Int most = h.corners * 4 * ((h.storeys + 3) / 4) + h.corners + 16;
			if ((Int)s_mesh.corners.size() + most > kMostCorners || (Int)s_mesh.indices.size() + 2 * most > kMostIndices) {		// the next pair of buffers
				close();
				flush();
				r = Range{ (Int)b.parts.size(), 0, 0, 0, 0, pass == 1 };
			}
			const Real *xy = &c.houses->xy[h.firstCorner];
			walls(s_mesh, h, xy);
			if (h.roof == GXFarHouses::ROOF_FLAT) flatRoof(s_mesh, h, xy, &c.houses->index[h.firstIndex]);
			else pitchedRoof(s_mesh, h, xy);
			if (h.z - kDeep < b.low) b.low = h.z - kDeep;
			const Real top = h.z + h.high + 40.0f;
			if (top > b.high) b.high = top;
		}
		close();
	  }
	}
	flush();
}

Bool isOff()		// ZHE_FARHOUSES=0: none (to compare)
{
	static const Bool s_off = getenv("ZHE_FARHOUSES") != nullptr && getenv("ZHE_FARHOUSES")[0] == '0';
	return s_off;
}

} // namespace

namespace GXFarHouses
{

const House *Houses::find(unsigned long long id) const
{
	for (size_t k = 0; k < houses.size(); ++k) if (houses[k].id == id) return &houses[k];
	return nullptr;
}

std::shared_ptr<const Houses> read(const unsigned char *data, size_t size)
{
	const size_t kHead = 8 + 4 + 4 + 4 + 6 + 2;
	if (isOff() || data == nullptr || size < 8) return nullptr;
	UnsignedInt head[2];
	memcpy(head, data, 8);
	if (head[0] != kMagic || head[1] > 20000) return nullptr;
	std::shared_ptr<Houses> out = std::make_shared<Houses>();
	out->houses.reserve(head[1]);
	size_t p = 8;
	for (UnsignedInt k = 0; k < head[1]; ++k) {
		if (size - p < kHead) return nullptr;
		House h;
		UnsignedShort indices = 0;
		memcpy(&h.id, data + p, 8);
		memcpy(&h.z, data + p + 8, 4);
		memcpy(&h.high, data + p + 12, 4);
		h.corners = data[p + 16]; h.wall = data[p + 17]; h.roof = data[p + 18] & 0x7F; h.solid = (data[p + 18] & 0x80) != 0; h.storeys = data[p + 19];
		memcpy(h.colour, data + p + 20, 3);
		memcpy(h.top, data + p + 23, 3);
		memcpy(&indices, data + p + 26, 2);
		p += kHead;
		h.firstCorner = (UnsignedInt)out->xy.size();
		h.firstIndex = (UnsignedInt)out->index.size();
		h.indices = indices;
		h.firstBox = (UnsignedInt)out->box.size();
		h.boxCount = 0;
		if (h.corners < 3 || size - p < (size_t)h.corners * 4 + indices) return nullptr;
		if (h.storeys == 0 || h.roof > ROOF_HIP || (h.roof != ROOF_FLAT && h.corners != 4) || indices % 3 != 0) return nullptr;
		if (!(h.z > -1.0e6f && h.z < 1.0e6f) || !(h.high > 0.0f && h.high < 1.0e5f)) return nullptr;
		for (Int c = 0; c < h.corners * 2; ++c, p += 2) {
			short v = 0;
			memcpy(&v, data + p, 2);
			out->xy.push_back((Real)v / kGrain);
		}
		for (Int i = 0; i < indices; ++i, ++p) {
			if (data[p] >= h.corners) return nullptr;
			out->index.push_back(data[p]);
		}
		if (h.solid) {
			if (size - p < 1 || size - p < 1 + (size_t)data[p] * 8) return nullptr;
			h.boxCount = data[p++];
			for (UnsignedInt i = 0; i < h.boxCount * 2; ++i, p += 4) {
				Real v = 0.0f;
				memcpy(&v, data + p, 4);
				if (!(v > 0.0f && v < 1.0e5f)) return nullptr;
				out->box.push_back(v);
			}
			out->anySolid = TRUE;
		}
		out->houses.push_back(h);
	}
	if (out->index.empty()) out->index.push_back(0);		// (so that &index[0] is one)
	return out;
}

void reset()
{
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) release(it->second);
	s_blocks.clear();
	REF_PTR_RELEASE(s_picture);
	s_haveLight = FALSE;
	s_aloft = FALSE;
}

void setLight(const GXFarBuildings::Light &light)
{
	if (s_haveLight && memcmp(&light, &s_light, sizeof(light)) == 0) return;
	s_light = light;
	s_haveLight = TRUE;
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) it->second.dirty = TRUE;
}

void setWindow(Real chunkUnits, Int winCx, Int winCy)
{
	s_chunkUnits = chunkUnits;
	s_winCx = winCx;
	s_winCy = winCy;
}

void begin()
{
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it)
		for (Int k = 0; k < kSide * kSide; ++k) it->second.cells[k].named = FALSE;
}

void put(Int cx, Int cy, const std::shared_ptr<const Houses> &houses, const std::vector<unsigned long long> &fell, Int serial, Bool shown)
{
	if (houses == nullptr || houses->houses.empty()) return;
	const Int bx = floorDiv(cx, kSide), by = floorDiv(cy, kSide);
	Block &b = s_blocks[std::make_pair(bx, by)];
	Cell &c = b.cells[(cy - by * kSide) * kSide + (cx - bx * kSide)];
	c.named = TRUE;
	c.shown = shown;
	if (c.houses == houses && c.serial == serial) return;
	c.houses = houses;
	c.fell = fell;
	c.serial = serial;
	b.dirty = TRUE;
}

void end()
{
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end();) {
		Int left = 0;
		for (Int k = 0; k < kSide * kSide; ++k) {
			Cell &c = it->second.cells[k];
			if (c.named) { ++left; continue; }
			if (c.houses == nullptr) continue;
			c.houses.reset();					// (its corners stay in the buffer until the block is laid again for something else)
			c.fell.clear();
			c.ranges.clear();
			c.shown = FALSE;
		}
		if (left > 0) { ++it; continue; }
		release(it->second);
		it = s_blocks.erase(it);
	}
}

void setAloft(Bool aloft) { s_aloft = aloft; }
Bool aloft() { return s_aloft; }

void draw(CameraClass &camera)
{
	if (s_blocks.empty() || !s_haveLight || !needPicture()) return;
	// blocks to lay: those never laid first, a few a frame
	const double t0 = now();
	for (Int again = 0; again < 2; ++again) {
		for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) {
			Block &b = it->second;
			if (!b.dirty || (b.laidAt > 0.0) != (again != 0) || t0 - b.laidAt < kLayAgain) continue;
			lay(b);
			if (now() - t0 > kBudget) { again = 2; break; }
		}
	}
	Bool set = FALSE;
	Int draws = 0, triangles = 0, blocks = 0;
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) {
		Block &b = it->second;
		if (b.parts.empty()) continue;
		const Real side = (Real)kSide * s_chunkUnits;
		const Vector3 origin((Real)(it->first.first * kSide - s_winCx) * s_chunkUnits, (Real)(it->first.second * kSide - s_winCy) * s_chunkUnits, 0.0f);
		const Real up = (b.high - b.low) * 0.5f;
		const SphereClass round(Vector3(origin.X + side * 0.5f, origin.Y + side * 0.5f, b.low + up), sqrtf(side * side * 0.6f + up * up));
		if (camera.Cull_Sphere(round)) continue;
		++blocks;
		for (Int part = 0; part < (Int)b.parts.size(); ++part) {
			Range run = { part, 0, 0, 0, 0, FALSE };
			auto draw = [&]() {
				if (run.indices == 0) return;
				if (!set) {
					set = TRUE;
					TheDX8MeshRenderer.Flush();
					VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
					DX8Wrapper::Set_Material(vmat);
					REF_PTR_RELEASE(vmat);
					ShaderClass shader = ShaderClass::_PresetOpaqueShader;
					shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
					shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
					shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_ENABLE);
					shader.Set_Cull_Mode(ShaderClass::CULL_MODE_ENABLE);
					shader.Set_Fog_Func(DX8Wrapper::Get_Fog_Enable() ? ShaderClass::FOG_ENABLE : ShaderClass::FOG_DISABLE);
					DX8Wrapper::Set_Shader(shader);
					DX8Wrapper::Set_Texture(0, s_picture);
					DX8Wrapper::Set_Texture(1, nullptr);
				}
				DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(origin));
				DX8Wrapper::Set_Vertex_Buffer(b.parts[part].vb);
				DX8Wrapper::Set_Index_Buffer(b.parts[part].ib, 0);
				DX8Wrapper::Apply_Render_State_Changes();
				DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_MODULATE2X);		// (the picture's 128 is the house's own colour)
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
				DX8Wrapper::Draw_Triangles((unsigned short)run.firstIndex, (unsigned short)(run.indices / 3), (unsigned short)run.firstCorner, (unsigned short)run.corners);
				++draws;
				triangles += run.indices / 3;
				run.indices = 0;
			};
			for (Int k = 0; k < kSide * kSide; ++k) {
				const Cell &c = b.cells[k];
				for (size_t i = 0; i < c.ranges.size(); ++i) {
					const Range &r = c.ranges[i];
					if (r.part != part || (!c.shown && !r.solid)) continue;
					if (run.indices > 0 && run.firstIndex + run.indices == r.firstIndex) {
						run.corners += r.corners;
						run.indices += r.indices;
					} else {
						draw();
						run = r;
					}
				}
			}
			draw();
		}
	}
	if (set) {
		DX8Wrapper::Set_Texture(0, nullptr);
		DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
		ShaderClass::Invalidate();
		DX8Wrapper::Invalidate_Cached_Render_States();
	}
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static double s_said = -1.0e9;
	if (s_trace && t0 - s_said >= 5.0) {
		s_said = t0;
		fprintf(stderr, "[WORLD] far houses%s: %d of %d blocks, %d draws, %d triangles, %.2f ms\n", s_aloft ? " (aloft)" : "", blocks, (Int)s_blocks.size(), draws, triangles, (now() - t0) * 1000.0);
	}
}

} // namespace GXFarHouses
