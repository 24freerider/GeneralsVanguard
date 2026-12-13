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
// Where the lowest storey is another than those over it (shops, a gate: hasGround), the pieces further up leave it out.
//
// SHADOWS. A house's volume: the edges between what the sun shines on and what it does not, drawn out along its rays into the
// ground. Counted block by block, in front and behind at once, so the count stays small however many houses are in a line.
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

#include "Common/GameType.h"
#include "GameClient/Color.h"
#include "W3DDevice/GameClient/W3DShadow.h"		// the sun the shadows fall from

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
const Int kBands = 16, kPaintWidth = 128, kPaintBand = 128;
const Int kPicWidth = kPaintWidth * kFine, kBand = kPaintBand * kFine, kPicHeight = kBand * kBands, kPicLevels = 8;
enum { BAND_ROOF, BAND_TILES, BAND_WALL };	// (a house's wall: BAND_WALL + its kind)
const Int kWalls = 10;				// houses.WALLS
enum { WALL_METAL = 5, WALL_MALL = 6, WALL_TOWNHOUSE = 9 };
const Real kShadowDeeper = 26.0f;		// how far under the house's own ground its shadow reaches: a slope beside it

struct Range { Int part, firstCorner, corners, firstIndex, indices; Bool solid; Int shCorner, shCorners, shIndex, shIndices; };
struct Cell
{
	std::shared_ptr<const Houses> houses;
	std::vector<unsigned long long> fell;
	Int serial = 0;
	Bool shown = FALSE, named = FALSE;
	std::vector<Range> ranges;
};
struct Part { DX8VertexBufferClass *vb = nullptr, *shVb = nullptr; DX8IndexBufferClass *ib = nullptr, *shIb = nullptr; Int corners = 0; };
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
Vector3 s_toSun(0.0f, 0.0f, 1.0f);		// of the shadows
CameraClass *s_shadowCamera = nullptr;		// this scene's, from draw() to its end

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
	// Sparse clerestories and recessed loading bays. Keep the concrete plinth
	// clear of the repeating residential window pattern.
	for (Int row = 0; row < 4; ++row) {
		const Int y = row * storey;
		p.grey(0, y, kPicWidth, y + 1, 88.f);
		for (Int x : {6, 74, 92}) {
			p.grey(x, y + 4, x + 17, y + 8, 76.f);
			p.box(x + 1, y + 5, x + 16, y + 7, 45.f, 57.f, 66.f);
		}
	}
	p.grey(0, kBand - 6, kPicWidth, kBand, 92.f);
	p.grey(bay - 2, kBand - 24, bay + 32, kBand, 42.f);
	p.grey(bay + 1, kBand - 22, bay + 29, kBand, 99.f);
	for (Int y = kBand - 21; y < kBand; y += 3) p.grey(bay + 1, y, bay + 29, y + 1, 76.f);
	p.grey(bay - 4, kBand - 25, bay + 34, kBand - 23, 155.f);

	// 8: a shopping centre - panels, a strip window high up, shop windows along the street
	p.band = BAND_WALL + WALL_MALL;
	p.grain(0.012f);
	for (Int s = 0; s < 4; ++s) {
		const Int y = s * storey;
		p.shade(0, y + storey - 1, kPicWidth, y + storey, 0.80f);
		for (Int k = 0; k < 8; ++k) {
			p.shade(k * 16, y, k * 16 + 1, y + storey, 0.84f);
			if (s < 3 && p.dice(4) == 0) p.shade(k * 16 + 1, y, k * 16 + 16, y + storey - 1, 0.92f);
		}
		if (s == 1) for (Int k = 0; k < 16; ++k) p.pane(k * 8 + 1, y + 9, k * 8 + 8, y + 20);
		if (s == 3) {
			p.grey(0, y, kPicWidth, y + 5, 96.0f);										// the canopy, its shadow
			p.shade(0, y + 5, kPicWidth, y + 8, 0.6f);
			for (Int b = 0; b < 4; ++b) for (Int k = 0; k < 3; ++k) p.pane(b * bay + 3 + k * 9, y + 8, b * bay + 11 + k * 9, y + storey - 1);
		}
	}
	// 9: decks of cars - open between the parapets, a pillar a bay
	p.band = BAND_WALL + 7;
	p.grain(0.03f);
	for (Int s = 0; s < 4; ++s) {
		const Int y = s * storey;
		p.grey(0, y + 4, kPicWidth, y + 20, 34.0f);
		for (Int k = 0; k < 10; ++k) { const Int x = p.dice(kPicWidth - 10); p.grey(x, y + 15, x + 9, y + 20, 50.0f + (Real)p.dice(60)); }
		for (Int b = 0; b < 4; ++b) p.grey(b * bay, y + 4, b * bay + 4, y + 20, 112.0f);
		p.shade(0, y + 20, kPicWidth, y + 21, 1.12f);
	}
	// 10: newer flats - wide windows, balconies with rails of glass
	p.band = BAND_WALL + 8;
	p.grain(0.012f);
	for (Int s = 0; s < 4; ++s) {
		const Int y = s * storey;
		for (Int b = 0; b < 4; ++b) {
			const Int x = b * bay;
			if (b % 2 != 0) { p.window(x + 5, y + 8, x + 18, y + 25, 92.0f); p.window(x + 22, y + 8, x + 28, y + 25, 92.0f); continue; }
			p.grey(x + 2, y + 3, x + 31, y + 29, 84.0f);
			p.window(x + 5, y + 6, x + 28, y + 28, 60.0f);
			p.box(x + 1, y + 18, x + 32, y + 29, 92.0f, 104.0f, 108.0f);
			p.grey(x + 1, y + 17, x + 32, y + 18, 60.0f);
			p.grey(x + 1, y + 29, x + 32, y + 31, 146.0f);
		}
	}
	// 11: a town house - tall windows in frames, a cornice a storey, shops below
	p.band = BAND_WALL + WALL_TOWNHOUSE;
	p.grain(0.02f);
	for (Int s = 0; s < 4; ++s) {
		const Int y = s * storey;
		if (s == 3) {
			p.shade(0, y, kPicWidth, y + storey, 0.90f);
			p.grey(0, y, kPicWidth, y + 2, 152.0f);
			for (Int b = 0; b < 4; ++b) {
				p.grey(b * bay + 4, y + 6, b * bay + 28, y + storey, 70.0f);
				if (b == 2) { p.box(b * bay + 8, y + 9, b * bay + 24, y + storey, 74.0f, 52.0f, 38.0f); continue; }
				p.window(b * bay + 6, y + 9, b * bay + 26, y + storey - 4, 60.0f);
			}
			continue;
		}
		p.grey(0, y + storey - 3, kPicWidth, y + storey - 1, 148.0f);
		p.shade(0, y + storey - 1, kPicWidth, y + storey, 0.78f);
		for (Int b = 0; b < 4; ++b) {
			const Int x = b * bay;
			p.grey(x + 8, y + 3, x + 25, y + 27, 152.0f);
			p.grey(x + 7, y + 2, x + 26, y + 4, 160.0f);
			p.shade(x + 8, y + 4, x + 25, y + 5, 0.8f);
			p.window(x + 11, y + 7, x + 22, y + 25, 148.0f);
		}
	}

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
	const Int most = (Int)DX8Wrapper::Get_Current_Caps()->Get_DX8_Caps().MaxTextureHeight;
	const Int skip = most > 0 && most < kPicHeight ? 1 : 0;		// (a card without pictures so high: half as fine)
	s_picture = NEW_REF(TextureClass, ((unsigned)kPicWidth >> skip, (unsigned)kPicHeight >> skip, WW3D_FORMAT_A8R8G8B8, (MipCountType)(kPicLevels - skip), TextureClass::POOL_MANAGED, false, false));
	if (s_picture != nullptr) {
		s_picture->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
		s_picture->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	for (Int l = skip; s_picture != nullptr && l < kPicLevels; ++l) {
		SurfaceClass *surf = s_picture->Get_Surface_Level(l - skip);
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

/** Is the picture's lowest storey one that stands on the street only? */
Bool hasGround(Int wall) { return wall == WALL_METAL || wall == WALL_MALL || wall == WALL_TOWNHOUSE; }
Int stripsOf(const House &h) { return hasGround(h.wall) && h.storeys > 4 ? 1 + (h.storeys - 4 + 2) / 3 : (h.storeys + 3) / 4; }

void walls(Mesh &m, const House &h, const Real *xy)
{
	const Int band = h.wall < kWalls ? BAND_WALL + h.wall : BAND_ROOF;		// (rubble: the gravel)
	const Int strips = stripsOf(h), each = hasGround(h.wall) ? 3 : 4;
	for (Int k = 0; k < h.corners; ++k) {
		const Real *a = xy + 2 * k, *b = xy + 2 * ((k + 1) % h.corners);
		const Real dx = b[0] - a[0], dy = b[1] - a[1], length = sqrtf(dx * dx + dy * dy);
		if (length < 0.4f) continue;
		const Real nx = dy / length, ny = -dx / length;
		const UnsignedInt colour = Mesh::lit(h.colour, nx, ny, 0.0f, 1.0f), foot = Mesh::lit(h.colour, nx, ny, 0.0f, kFoot);
		const Real bay = h.wall == WALL_METAL ? 1.65f * kBay : kBay;
		const Int bays = length < 0.6f * bay ? 0 : (Int)(length / bay + 0.5f) > 0 ? (Int)(length / bay + 0.5f) : 1;
		const Real u0 = bays > 0 ? 0.0f : 0.02f, u1 = bays > 0 ? (Real)bays * 0.25f : 0.02f;		// (a sliver: the wall between two windows)
		for (Int s = 0; s < strips; ++s) {
			const Int from = s == 0 ? 0 : 4 + (s - 1) * each, many = s == 0 ? 4 : each, to = from + many < h.storeys ? from + many : h.storeys;
			const Real foot0 = s == 0 ? 1.0f : (Real)each * 0.25f;
			const Real z0 = s == 0 ? h.z - kDeep : h.z + h.high * from / h.storeys, z1 = h.z + h.high * to / h.storeys;
			const Real v1 = Mesh::inBand(band, foot0 - (to - from) * 0.25f), v0 = Mesh::inBand(band, foot0);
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

// ------------------------------------------------------------------------------------------------ their shadows
Vector3 cross(const Vector3 &a, const Vector3 &b) { return Vector3(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X); }

struct Shade
{
	std::vector<Vector3> corners;
	std::vector<UnsignedShort> indices;
	Real ox = 0.0f, oy = 0.0f;
	/** a -> b: an edge of a sunlit face, counter-clockwise seen from outside; away: the sun's ray to the ground. */
	void edge(const Vector3 &a, const Vector3 &b, const Vector3 &away)
	{
		const Int first = (Int)corners.size();
		const Vector3 o(ox, oy, 0.0f);
		corners.push_back(o + b); corners.push_back(o + a); corners.push_back(o + a + away); corners.push_back(o + b + away);
		const Int at[6] = { 0, 1, 2, 0, 2, 3 };
		for (Int k = 0; k < 6; ++k) indices.push_back((UnsignedShort)(first + at[k]));
	}
};

/** A house with a pitched roof as a solid: its corners (the foot 0-3, the eaves 4-7, the ridge 8, 9) and its faces. */
struct Pitched
{
	Vector3 at[10];
	static const Int kFaces = 8;
	static const signed char faces[kFaces][4];
	Bool good;
	Pitched(const House &h, const Real *xy)
	{
		const Real e0x = xy[2] - xy[0], e0y = xy[3] - xy[1], e1x = xy[4] - xy[2], e1y = xy[5] - xy[3];
		const Int o = e0x * e0x + e0y * e0y >= e1x * e1x + e1y * e1y ? 0 : 1;
		const Real L = o ? sqrtf(e1x * e1x + e1y * e1y) : sqrtf(e0x * e0x + e0y * e0y), W = o ? sqrtf(e0x * e0x + e0y * e0y) : sqrtf(e1x * e1x + e1y * e1y);
		good = L >= 0.5f && W >= 0.5f;
		if (!good) return;
		for (Int k = 0; k < 4; ++k) {
			const Real *p = xy + 2 * ((k + o) % 4);
			at[k] = Vector3(p[0], p[1], h.z - kDeep);
			at[k + 4] = Vector3(p[0], p[1], h.z + h.high);
		}
		const Real in = h.roof == GXFarHouses::ROOF_HIP ? (W * 0.5f < L * 0.49f ? W * 0.5f : L * 0.49f) : 0.0f;
		const Vector3 along = (at[5] - at[4]) * (in / L), up(0.0f, 0.0f, kPitch * W);
		at[8] = (at[4] + at[7]) * 0.5f + along + up;
		at[9] = (at[5] + at[6]) * 0.5f - along + up;
	}
	Int size(Int f) const { return faces[f][3] < 0 ? 3 : 4; }
	Bool sunny(Int f) const
	{
		const Vector3 n = cross(at[faces[f][1]] - at[faces[f][0]], at[faces[f][2]] - at[faces[f][1]]);
		return Vector3::Dot_Product(n, s_toSun) > 0.0f;
	}
};
const signed char Pitched::faces[Pitched::kFaces][4] = { { 0, 1, 5, 4 }, { 1, 2, 6, 5 }, { 2, 3, 7, 6 }, { 3, 0, 4, 7 },
	{ 4, 5, 9, 8 }, { 6, 7, 8, 9 }, { 5, 6, 9, -1 }, { 7, 4, 8, -1 } };

Bool wallSunny(const House &h, const Real *xy, Int k)
{
	const Real *a = xy + 2 * k, *b = xy + 2 * ((k + 1) % h.corners);
	return (b[1] - a[1]) * s_toSun.X - (b[0] - a[0]) * s_toSun.Y > 0.0f;
}

void shade(Shade &s, const House &h, const Real *xy)
{
	if (h.roof != GXFarHouses::ROOF_FLAT) {
		const Pitched p(h, xy);
		if (!p.good) return;
		const Vector3 away = s_toSun * (-(p.at[8].Z - h.z + kDeep + kShadowDeeper) / s_toSun.Z);
		signed char faceOf[10][10];			// the face whose edge runs from one corner to another
		memset(faceOf, -1, sizeof(faceOf));
		Bool sunny[Pitched::kFaces];
		for (Int f = 0; f < Pitched::kFaces; ++f) {
			sunny[f] = p.sunny(f);
			for (Int k = 0, n = p.size(f); k < n; ++k) faceOf[p.faces[f][k]][p.faces[f][(k + 1) % n]] = (signed char)f;
		}
		for (Int f = 0; f < Pitched::kFaces; ++f) {
			if (!sunny[f]) continue;
			for (Int k = 0, n = p.size(f); k < n; ++k) {
				const Int a = p.faces[f][k], b = p.faces[f][(k + 1) % n], other = faceOf[b][a];
				if (other >= 0 && !sunny[other]) s.edge(p.at[a], p.at[b], away);		// (no other: the foot, in the ground)
			}
		}
		return;
	}
	const Vector3 away = s_toSun * (-(h.high + kDeep + kShadowDeeper) / s_toSun.Z);
	const Real z0 = h.z - kDeep, z1 = h.z + h.high;
	Bool before = wallSunny(h, xy, h.corners - 1);
	for (Int k = 0; k < h.corners; ++k) {
		const Real *a = xy + 2 * k, *b = xy + 2 * ((k + 1) % h.corners);
		const Bool sunny = wallSunny(h, xy, k);
		if (!sunny) s.edge(Vector3(a[0], a[1], z1), Vector3(b[0], b[1], z1), away);		// the roof's edge
		if (sunny && !before) s.edge(Vector3(a[0], a[1], z1), Vector3(a[0], a[1], z0), away);
		if (!sunny && before) s.edge(Vector3(a[0], a[1], z0), Vector3(a[0], a[1], z1), away);
		before = sunny;
	}
}

/** How many sunlit faces of the house are between p (from the house's chunk's corner) and the sun. */
Int facesToSun(const House &h, const Real *xy, const Vector3 &p)
{
	Int n = 0;
	if (h.roof != GXFarHouses::ROOF_FLAT) {
		const Pitched q(h, xy);
		if (!q.good) return 0;
		for (Int f = 0; f < Pitched::kFaces; ++f) {
			if (!q.sunny(f)) continue;
			Int left = 0, size = q.size(f);
			for (Int k = 0; k < size; ++k)			// the ray passes every side of it on the same hand
				if (Vector3::Dot_Product(cross(q.at[q.faces[f][k]] - p, q.at[q.faces[f][(k + 1) % size]] - p), s_toSun) > 0.0f) ++left;
			const Vector3 normal = cross(q.at[q.faces[f][1]] - q.at[q.faces[f][0]], q.at[q.faces[f][2]] - q.at[q.faces[f][1]]);
			if (left == size && Vector3::Dot_Product(q.at[q.faces[f][0]] - p, normal) > 0.0f) ++n;
		}
		return n;
	}
	const Real z0 = h.z - kDeep, z1 = h.z + h.high;
	if (p.Z >= z1) return 0;
	const Real t1 = (z1 - p.Z) / s_toSun.Z, rx = p.X + s_toSun.X * t1, ry = p.Y + s_toSun.Y * t1;
	Bool in = FALSE;
	for (Int k = 0, j = h.corners - 1; k < h.corners; j = k++) {
		const Real *a = xy + 2 * j, *b = xy + 2 * k;
		if ((a[1] > ry) != (b[1] > ry) && rx < (b[0] - a[0]) * (ry - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
		const Real dx = b[0] - a[0], dy = b[1] - a[1], across = dy * s_toSun.X - dx * s_toSun.Y;
		if (across <= 0.0f) continue;
		const Real t = (dy * (a[0] - p.X) - dx * (a[1] - p.Y)) / across;
		if (t <= 0.0f || t >= t1 || p.Z + s_toSun.Z * t < z0) continue;
		const Real along = (p.X + s_toSun.X * t - a[0]) * dx + (p.Y + s_toSun.Y * t - a[1]) * dy;
		if (along >= 0.0f && along < dx * dx + dy * dy) ++n;
	}
	return n + (in ? 1 : 0);
}

Bool uploadShade(Part &part, const Shade &m)
{
	if (m.indices.empty()) return TRUE;
	part.shVb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZ, (unsigned short)m.corners.size(), DX8VertexBufferClass::USAGE_DEFAULT));
	part.shIb = NEW_REF(DX8IndexBufferClass, ((unsigned short)m.indices.size(), DX8IndexBufferClass::USAGE_DEFAULT));
	if (part.shVb == nullptr || part.shIb == nullptr) return FALSE;
	DX8VertexBufferClass::WriteLockClass lock(part.shVb);
	DX8IndexBufferClass::WriteLockClass lockib(part.shIb);
	void *v = lock.Get_Vertex_Array();
	UnsignedShort *i = lockib.Get_Index_Array();
	if (v == nullptr || i == nullptr) return FALSE;
	static_assert(sizeof(Vector3) == 12, "a corner is three floats");
	memcpy(v, m.corners.data(), m.corners.size() * sizeof(Vector3));
	memcpy(i, m.indices.data(), m.indices.size() * sizeof(UnsignedShort));
	return TRUE;
}

/** The sun the game's own shadows fall from now; another one: every block is laid again. */
void lookAtSun()
{
	if (TheW3DShadowManager == nullptr) return;
	Vector3 sun = TheW3DShadowManager->getLightPosWorld(0);
	const Real n = sun.Length();
	if (!(n > 1.0e-3f)) return;
	sun *= 1.0f / n;
	if (sun.Z < 0.2f) { sun.Z = 0.2f; sun.Normalize(); }		// (a sun at the horizon: no shadow is endless)
	if ((sun - s_toSun).Length2() < 1.0e-8f) return;
	s_toSun = sun;
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) it->second.dirty = TRUE;
}

void release(Block &b)
{
	for (size_t k = 0; k < b.parts.size(); ++k) { REF_PTR_RELEASE(b.parts[k].vb); REF_PTR_RELEASE(b.parts[k].ib); REF_PTR_RELEASE(b.parts[k].shVb); REF_PTR_RELEASE(b.parts[k].shIb); }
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
// Local +X faces out along the open road. One recessed mouth per bore.
void portalMesh(Mesh &m, const GXFarHouses::Portal &p)
{
	const Real c = cosf(p.angle), s = sinf(p.angle), w = .5f * p.width + 1.6f;
	const Real v = Mesh::inBand(kBands - 1, .5f); // neutral unused part of the atlas
	auto point = [&](Real x, Real y, Real z, UnsignedInt colour) {
		return m.corner(p.x + x*c - y*s, p.y + x*s + y*c, p.z + z, 0xff000000u | colour, .5f, v);
	};
	auto face = [&](Real x, Real left, Real right, Real bottom, Real top, UnsignedInt colour) {
		const Int i = point(x, left, bottom, colour);
		point(x, right, bottom, colour); point(x, right, top, colour); point(x, left, top, colour);
		m.quad(i, i+1, i+2, i+3);
	};
	auto slab = [&](Real x, Real back, Real r, Real z, UnsignedInt colour) {
		const Int i = point(x, -r, z, colour);
		point(x, r, z, colour); point(back, r, z, colour); point(back, -r, z, colour);
		m.quad(i, i+1, i+2, i+3);
	};
	face(-2, -w, w, -5, 21, 0x101419);
	slab(6, -2, w, .4f, 0x383c41);
	face(5, -w-4, w+4, 21, 25, 0x999d9c);
	face(6, -w-5, w+5, 25, 26, 0xd4d3c9);
	slab(6, -17, w+5, 26, 0x9ca19e);
	for (Real side : {-1.f, 1.f}) {
		const Real y = side*w, outer = y + side*4;
		face(5, side < 0 ? outer : y, side < 0 ? y : outer, -7, 21, 0xb1b5b3);
		face(5.1f, y + side*2 - .7f, y + side*2 + .7f, 3, 7, 0xe7b259);
		face(4.5f, .65f*y - 1.5f, .65f*y + 1.5f, 19, 20, 0xffedb5);
		auto wall = [&](Real x0, Real y0, Real h0, Real x1, Real y1, Real h1, UnsignedInt colour) {
			const Int i = point(x0, y0, -7, colour);
			point(x1, y1, -7, colour); point(x1, y1, h1, colour); point(x0, y0, h0, colour);
			m.quad(i, i+1, i+2, i+3);
			m.quad(i+3, i+2, i+1, i);
		};
		wall(-2, y, 21, 5, y, 21, 0x454b50);
		wall(-17, outer, 26, 5, outer, 26, 0x797f80);
		wall(5, outer, 22, 23, outer + side*7, 2, 0x999d9a);
	}
}

void lay(Block &b)
{
	static Mesh s_mesh;				// (kept: no memory asked for each time)
	static Shade s_shade;
	release(b);
	b.dirty = FALSE;
	b.laidAt = now();
	b.low = 1.0e9f;
	b.high = -1.0e9f;
	s_mesh.corners.clear();
	s_mesh.indices.clear();
	s_shade.corners.clear();
	s_shade.indices.clear();
	auto flush = [&]() {
		if (!s_mesh.indices.empty()) {
			b.parts.push_back(Part());
			if (!upload(b.parts.back(), s_mesh) || !uploadShade(b.parts.back(), s_shade)) { release(b); return; }
		}
		s_mesh.corners.clear();
		s_mesh.indices.clear();
		s_shade.corners.clear();
		s_shade.indices.clear();
	};
	for (Int k = 0; k < kSide * kSide; ++k) {
		Cell &c = b.cells[k];
		if (c.houses == nullptr) continue;
		s_mesh.ox = (Real)(k % kSide) * s_chunkUnits;
		s_mesh.oy = (Real)(k / kSide) * s_chunkUnits;
		s_shade.ox = s_mesh.ox;
		s_shade.oy = s_mesh.oy;
	  for (Int pass = 0; pass < 2; ++pass) {		// the ordinary ones, then the solid: those are drawn near too
		if (pass == 1 && !c.houses->anySolid && c.houses->portals.empty()) break;
		Range r = { (Int)b.parts.size(), (Int)s_mesh.corners.size(), 0, (Int)s_mesh.indices.size(), 0, pass == 1,
			(Int)s_shade.corners.size(), 0, (Int)s_shade.indices.size(), 0 };
		auto close = [&]() {
			r.corners = (Int)s_mesh.corners.size() - r.firstCorner;
			r.indices = (Int)s_mesh.indices.size() - r.firstIndex;
			r.shCorners = (Int)s_shade.corners.size() - r.shCorner;
			r.shIndices = (Int)s_shade.indices.size() - r.shIndex;
			if (r.indices > 0) c.ranges.push_back(r);
		};
		if (pass == 1) for (const auto &p : c.houses->portals) {
			if (s_mesh.corners.size() + 80 > kMostCorners || s_mesh.indices.size() + 160 > kMostIndices) {
				close();
				flush();
				r = Range{ (Int)b.parts.size(), 0, 0, 0, 0, TRUE, 0, 0, 0, 0 };
			}
			portalMesh(s_mesh, p);
			if (p.z - 7 < b.low) b.low = p.z - 7;
			if (p.z + 26 > b.high) b.high = p.z + 26;
		}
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
			const Int most = h.corners * 4 * stripsOf(h) + h.corners + 16, mostShade = h.corners * 8 + 64;
			if ((Int)s_mesh.corners.size() + most > kMostCorners || (Int)s_mesh.indices.size() + 2 * most > kMostIndices ||
					(Int)s_shade.corners.size() + mostShade > kMostCorners || (Int)s_shade.indices.size() + 2 * mostShade > kMostIndices) {		// the next pair of buffers
				close();
				flush();
				r = Range{ (Int)b.parts.size(), 0, 0, 0, 0, pass == 1, 0, 0, 0, 0 };
			}
			const Real *xy = &c.houses->xy[h.firstCorner];
			walls(s_mesh, h, xy);
			if (h.roof == GXFarHouses::ROOF_FLAT) flatRoof(s_mesh, h, xy, &c.houses->index[h.firstIndex]);
			else pitchedRoof(s_mesh, h, xy);
			shade(s_shade, h, xy);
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

std::shared_ptr<const Houses> read(const unsigned char *data, size_t size, size_t &used, std::vector<Portal> &portals)
{
	used = 0;
	const size_t kHead = 8 + 4 + 4 + 4 + 6 + 2;
	if (data == nullptr || size < 8) return nullptr;
	UnsignedInt head[2];
	memcpy(head, data, 8);
	if (head[0] != kMagic || head[1] > 20000) return nullptr;
	std::shared_ptr<Houses> out = std::make_shared<Houses>();
	out->portals.swap(portals);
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
	used = p;
	if (isOff()) return nullptr; // BRG1 still follows HSE1 with house drawing disabled.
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
	s_shadowCamera = nullptr;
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
	if (houses == nullptr || (houses->houses.empty() && houses->portals.empty())) return;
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
	s_shadowCamera = nullptr;
	if (s_blocks.empty() || !s_haveLight || !needPicture()) return;
	lookAtSun();
	s_shadowCamera = &camera;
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
			Range run = { part, 0, 0, 0, 0, FALSE, 0, 0, 0, 0 };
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

Bool shadowsWanted()
{
	static const Bool s_off = getenv("ZHE_HOUSESHADOWS") != nullptr && getenv("ZHE_HOUSESHADOWS")[0] == '0';	// (to compare)
	return s_shadowCamera != nullptr && !s_off;
}

void sceneEnds() { s_shadowCamera = nullptr; }

void drawShadows(UnsignedInt lowBits)
{
	if (!shadowsWanted()) return;
	Int draws = 0, triangles = 0;
	const double t0 = now();
	const Real slant = sqrtf(s_toSun.X * s_toSun.X + s_toSun.Y * s_toSun.Y) / s_toSun.Z;
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) {
		Block &b = it->second;
		if (b.parts.empty()) continue;
		const Real side = (Real)kSide * s_chunkUnits, up = (b.high - b.low + kShadowDeeper) * 0.5f, reach = 2.0f * up * slant;
		const Vector3 origin((Real)(it->first.first * kSide - s_winCx) * s_chunkUnits, (Real)(it->first.second * kSide - s_winCy) * s_chunkUnits, 0.0f);
		const SphereClass round(Vector3(origin.X + side * 0.5f, origin.Y + side * 0.5f, b.low + up), sqrtf(side * side * 0.6f + up * up) + reach);
		if (s_shadowCamera->Cull_Sphere(round)) continue;
		// in front, then behind: the whole block before the next one
		for (Int back = 0; back < 2; ++back) {
			for (Int part = 0; part < (Int)b.parts.size(); ++part) {
				if (b.parts[part].shVb == nullptr) continue;
				Range run = { part, 0, 0, 0, 0, FALSE, 0, 0, 0, 0 };
				auto draw = [&]() {
					if (run.shIndices == 0) return;
					DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(origin));
					DX8Wrapper::Set_Vertex_Buffer(b.parts[part].shVb);
					DX8Wrapper::Set_Index_Buffer(b.parts[part].shIb, 0);
					DX8Wrapper::Apply_Render_State_Changes();
					DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, TRUE);
					DX8Wrapper::Set_DX8_Render_State(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
					DX8Wrapper::Set_DX8_Render_State(D3DRS_ZWRITEENABLE, FALSE);
					DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, TRUE);
					DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILWRITEMASK, lowBits);
					DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILPASS, back ? D3DSTENCILOP_DECR : D3DSTENCILOP_INCR);		// (round the corner and back: no count is lost)
					DX8Wrapper::Set_DX8_Render_State(D3DRS_CULLMODE, back ? D3DCULL_CCW : D3DCULL_CW);
					DX8Wrapper::Draw_Triangles((unsigned short)run.shIndex, (unsigned short)(run.shIndices / 3), (unsigned short)run.shCorner, (unsigned short)run.shCorners);
					++draws;
					triangles += run.shIndices / 3;
					run.shIndices = 0;
				};
				for (Int k = 0; k < kSide * kSide; ++k) {
					const Cell &c = b.cells[k];
					for (size_t i = 0; i < c.ranges.size(); ++i) {
						const Range &r = c.ranges[i];
						if (r.part != part || r.shIndices == 0 || (!c.shown && !r.solid)) continue;
						if (run.shIndices > 0 && run.shIndex + run.shIndices == r.shIndex) {
							run.shCorners += r.shCorners;
							run.shIndices += r.shIndices;
						} else {
							draw();
							run = r;
						}
					}
				}
				draw();
			}
		}
	}
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILWRITEMASK, 0xffffffff);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static double s_said = -1.0e9;
	if (s_trace && t0 - s_said >= 5.0) {
		s_said = t0;
		fprintf(stderr, "[WORLD] the houses' shadows: %d draws, %d triangles, the eye in %d, %.2f ms\n", draws, triangles, shadowsOverEye(), (now() - t0) * 1000.0);
	}
}

Int shadowsOverEye()
{
	if (!shadowsWanted()) return 0;
	const Vector3 eye = s_shadowCamera->Get_Position();
	const Real slant = sqrtf(s_toSun.X * s_toSun.X + s_toSun.Y * s_toSun.Y) / s_toSun.Z;
	Int n = 0;
	for (Blocks::iterator it = s_blocks.begin(); it != s_blocks.end(); ++it) {
		const Block &b = it->second;
		if (b.parts.empty() || eye.Z > b.high) continue;
		const Real reach = (b.high - eye.Z) * slant;
		for (Int k = 0; k < kSide * kSide; ++k) {
			const Cell &c = b.cells[k];
			if (c.houses == nullptr || c.ranges.empty()) continue;
			const Vector3 p(eye.X - (Real)(it->first.first * kSide + k % kSide - s_winCx) * s_chunkUnits, eye.Y - (Real)(it->first.second * kSide + k / kSide - s_winCy) * s_chunkUnits, eye.Z);
			const Real wide = reach + s_chunkUnits * 0.5f;		// (a house may stand out of its chunk)
			if (p.X < -wide || p.Y < -wide || p.X > s_chunkUnits + wide || p.Y > s_chunkUnits + wide) continue;
			for (size_t i = 0; i < c.houses->houses.size(); ++i) {
				const House &h = c.houses->houses[i];
				if ((!c.shown && !h.solid) || p.Z > h.z + h.high + 60.0f) continue;
				if (std::find(c.fell.begin(), c.fell.end(), h.id) != c.fell.end()) continue;		// (no eye is in a heap's shade)
				n += facesToSun(h, &c.houses->xy[h.firstCorner], p);
			}
		}
	}
	return n;
}

} // namespace GXFarHouses
