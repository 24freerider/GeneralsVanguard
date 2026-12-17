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

// FILE: GXHorizon.cpp ////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 20/11/2026 World Exploration's horizon - see GXHorizon.h.
//
// THREADS. submit() copies a grid into a job; one worker thread turns jobs into vertex arrays (nothing of the game, no
// device); render() - the game thread, in the sky pass - takes the finished arrays, uploads them into static buffers
// and draws. reset() bumps a serial: whatever the worker finishes for an older world is dropped.
//
// ORDER. Every cell is drawn at the far depth, after the sky, without writing depth, so the cells overlap in the order
// they are drawn: from the outermost ring round the camera's cell inwards (a cell nearer the camera can hide one
// farther away, never the other way round, on a height field). The order is laid again when the camera moves to
// another cell - a few hundred metres - and level 1 leaves a hole where level 0 lies (level 0 is drawn after it).
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXHorizon.h"
#include "W3DDevice/GameClient/GXFarBuildings.h"		// the real buildings past the window and in the far view
#include "W3DDevice/GameClient/GXFarHouses.h"
#include "W3DDevice/GameClient/GXPowerLines.h"
#include "Common/GXDrawCost.h"	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG

#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/shader.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/camera.h"
#include "WW3D2/Renderer.h"
#include "WW3D2/dx8renderer.h"
#include "WW3D2/texture.h"
#include "WW3D2/surfaceclass.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "GameClient/Display.h"			// the cloud passage (drawCloudPassage)
#include "GameClient/Image.h"
#include "GameClient/View.h"
#include "GameLogic/TerrainLogic.h"		// the clouds' shadows on the window's ground (drawGroundShadows)
#include "Common/GameAudio.h"						// GXAudioAltitude (audioAltitude)
#include "W3DDevice/GameClient/W3DWater.h"	// the sky box over the far view (drawFarView)
#include "d3dx8math.h"
#include "WW3D2/sortingrenderer.h"
#include "GameClient/ParticleSys.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>		// TARGET_OS_IPHONE: the iPad's fewer, smaller cloud slices
#endif

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

Bool gxWaterFarColour(Real up, Real rgb[3]);		// Water/W3DWater.cpp: the game's water as it looks from `up` units over it, 0..255

namespace
{

struct Job
{
	unsigned int serial;
	Int level, ccx, ccy, step, n, cpc;
	Real cellUnits;
	std::vector<float> heights;
	std::vector<unsigned char> cover;
	GXHorizon::Look look;
};

struct Built
{
	unsigned int serial;
	Int level, ccx, ccy, step, n;
	std::vector<VertexFormatXYZDUV1> vertices;
	double ms;
};

/** The worker's last mesh of each level as built, before its band was bent onto the coarser level: the finer level
bends onto it, and a new coarser one sends the finer one again (the worker's own; never touched by the game thread). */
struct Grid
{
	unsigned int serial = 0;
	Bool valid = FALSE;
	Int ccx = 0, ccy = 0, step = 1, n = 0, cpc = 64;
	std::vector<VertexFormatXYZDUV1> vertices;
};
Grid s_grids[GXHorizon::LEVELS];

/** SATELLITE (ZeroHourEarth 27/11/2026): a level's picture from above (worldserver/satellite.py: Sentinel-2 cloudless
2023, CC BY-NC-SA 4.0), exactly over its grid; the worker makes its mip chain, the game thread uploads it. */
struct SatJob
{
	unsigned int serial;
	Int level, ccx, ccy, step, n, size;
	std::vector<unsigned char> rgb;		///< size * size * 3, rows south to north
	std::vector<unsigned char> water;	///< size * size, or empty (THE WATER)
	Real chunkUnits, cellUnits;
};
struct SatBuilt
{
	unsigned int serial;
	Int level, ccx, ccy, step, n, size;
	std::vector<std::vector<UnsignedInt> > mips;	///< 0xFFRRGGBB, level 0 size * size, then halves
	std::vector<UnsignedInt> atVertex;					///< the picture at each grid vertex (n * n), for the edge band
	Bool water;		///< the mips' alpha: how much of the game's water lies there
};

struct Level
{
	DX8VertexBufferClass *vb = nullptr;
	// the satellite picture (drawn when its grid is this level's: ccx, ccy, step, n)
	TextureClass *sat = nullptr;
	Int satCcx = 0, satCcy = 0, satStep = 0, satN = 0;
	std::vector<UnsignedInt> satAtVertex;
	Bool satWater = FALSE;							///< the picture's alpha is its water (THE WATER), not solid
	std::vector<unsigned char> light;		///< the mesh's light at each vertex (its colour's alpha: half the brightness)
	std::vector<UnsignedInt> coverColours;	///< the mesh's own colours (the land cover's, lit)
	std::vector<DX8IndexBufferClass *> ib;		///< parts of at most kIndicesPerPart, drawn in order
	std::vector<Int> ibCount;
	Int ccx = 0, ccy = 0, step = 1, n = 0;
	Bool ready = FALSE;
	Int camI = -100000, camJ = -100000;				///< the camera cell the order was laid for
	Int holeKey = -1;													///< level 1: the level 0 grid its hole was cut for
	Int indices = 0;
	std::vector<UnsignedInt> colours;					///< the vertices' colours, rows south to north (level 0: the edge band's)
	std::vector<VertexFormatXYZDUV1> verts;		///< the mesh as built, unburnt (the burns, addBurn, are laid over a copy)
};

/** THE BURNS (ZeroHourEarth 03/12/2026, the owner: the satellite view showed no trace of the nuke): a crater's blast mark
on the far levels - their light darkened (the satellite picture with it) and their colour toward soot, its edge ragged.
Absolute world units, so a window shift leaves them where they are. */
struct Burn { double ax, ay; Real radius; Real phase[3]; };
std::vector<Burn> s_burns;
const Int kMaxBurns = 32;

const Int kIndicesPerPart = 65532;		// a multiple of 3 under the 16-bit index count of a buffer and a draw

std::mutex s_lock;											// s_jobs, s_done, s_quit
std::condition_variable s_wake;
std::deque<Job *> s_jobs;
std::deque<Built *> s_done;
std::deque<SatJob *> s_satJobs;
std::deque<SatBuilt *> s_satDone;
Bool s_quit = FALSE;
std::thread s_thread;
unsigned int s_serial = 1;							// game thread; jobs and results carry the one they were made under
Bool s_active = FALSE;
Real s_chunkUnits = 640.0f;
Int s_cellsPerChunk = 64;
Int s_winCx = 0, s_winCy = 0;
Level s_levels[GXHorizon::LEVELS];
Bool s_asked[GXHorizon::LEVELS] = {};

// the edge band (edgeFadeBegin): level 0's colours as a texture (a texel per vertex, so its bilinear filter is the
// mesh's own blend), and how much of them over the drawn ground (alpha, by the distance to the ground's edge)
const Int kEdgeTex = 256;									// holds level 0's 129 x 129 (and the mask's 256 x 256)
// the band: 640 m (27/11/2026, the owner: the ground into the satellite picture more gently; was 2 chunks, 320 m), at
// most a quarter of the drawn ground's side (edgeFadeBegin). Its tiles are drawn once more: about half of a 4 km window
const Real kEdgeBandChunks = 4.0f;
Real s_edgeBandChunks = kEdgeBandChunks;				// setEdgeBand: an arena's lies wholly past where it is played
const Real kEdgeLift = 6.0f;							// world units the band is drawn nearer the eye, over roads and decals
TextureClass *s_edgeColour = nullptr;
Bool s_edgeColourReady = FALSE;
Int s_edgeColourCcx = 0, s_edgeColourCcy = 0, s_edgeColourStep = 1, s_edgeColourN = 0;
TextureClass *s_edgeMask = nullptr;
Real s_edgeMaskW = -1.0f, s_edgeMaskH = -1.0f, s_edgeMaskBand = -1.0f;

/** The scene's fog for the haze (setHaze), kept to set it again on a new scene. */
Bool s_hazeOn = FALSE;
UnsignedInt s_hazeRgb = 0;
Real s_hazeEnd = 1.0f;

inline Real cellUnits() { return s_chunkUnits / (Real)(s_cellsPerChunk > 0 ? s_cellsPerChunk : 64); }

inline Real clamp01(Real v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/** THE CANOPY (ZeroHourEarth 11/12/2026, the owner: "no trees in the distance"): a forest's ground stands its trees'
height higher - kCanopyMetres where the cover all round is trees (ESA WorldCover 10, mangroves 95), less toward its edge
(the share of trees round the sample, 1-2-1 both ways) - so a wooded ridge has the rough, raised outline of its crowns
against the sky and a forest's edge a step, as from afar. The window's own trees stand to its edge (GXWorldStream:
TREES); past it this carries the forest on. ZHE_CANOPY=0: none. */
const Real kCanopyMetres = 20.0f;
// (12/12/2026, the owner: "the forests in the background are bad, they spoil it and glitch the view" - the raised
// canopy stood over the window's own hills by the seam) off unless ZHE_CANOPY=1
const Bool s_canopyOff = !(getenv("ZHE_CANOPY") != nullptr && getenv("ZHE_CANOPY")[0] == '1');
inline Bool isTreeCover(unsigned char c) { return c == 10 || c == 95; }

/** A job's vertices: the grid's samples round its middle, z dropped by the Earth's curve, each one the colour of its
cover lit by the map's lights from the slope there (the haze is the scene's fog, at draw time). The worker's part. */
void buildVertices(const Job &job, std::vector<VertexFormatXYZDUV1> &out)
{
	const Int n = job.n, h = (n - 1) / 2;
	const Real spacing = job.step * job.cellUnits;
	const GXHorizon::Look &look = job.look;
	out.resize((size_t)n * n);
	// the cover's colour at each sample, softened over its neighbours (1-2-1 both ways): the land cover's classes are
	// patches of one colour each, which read as blocks from a hill
	std::vector<Real> base((size_t)n * n * 3);
	for (Int j = 0; j < n; ++j) {
		for (Int i = 0; i < n; ++i) {
			Real r = 0.0f, g = 0.0f, b = 0.0f, wsum = 0.0f;
			for (Int dj = -1; dj <= 1; ++dj) {
				const Int jj = j + dj;
				if (jj < 0 || jj >= n) continue;
				for (Int di = -1; di <= 1; ++di) {
					const Int ii = i + di;
					if (ii < 0 || ii >= n) continue;
					const Real w = (Real)((di == 0 ? 2 : 1) * (dj == 0 ? 2 : 1));
					const UnsignedInt c = look.palette[job.cover[(size_t)jj * n + ii]];
					r += w * ((c >> 16) & 255); g += w * ((c >> 8) & 255); b += w * (c & 255);
					wsum += w;
				}
			}
			const size_t k = ((size_t)j * n + i) * 3;
			base[k] = r / (wsum * 255.0f); base[k + 1] = g / (wsum * 255.0f); base[k + 2] = b / (wsum * 255.0f);
		}
	}
	// and once more over the softened colours (5 x 5 in all): a field's edge on a far hill read as a contour line
	{
		std::vector<Real> soft(base.size());
		for (Int j = 0; j < n; ++j) {
			for (Int i = 0; i < n; ++i) {
				Real acc[3] = { 0.0f, 0.0f, 0.0f }, wsum = 0.0f;
				for (Int dj = -1; dj <= 1; ++dj) {
					const Int jj = j + dj;
					if (jj < 0 || jj >= n) continue;
					for (Int di = -1; di <= 1; ++di) {
						const Int ii = i + di;
						if (ii < 0 || ii >= n) continue;
						const Real w = (Real)((di == 0 ? 2 : 1) * (dj == 0 ? 2 : 1));
						const size_t q = ((size_t)jj * n + ii) * 3;
						acc[0] += w * base[q]; acc[1] += w * base[q + 1]; acc[2] += w * base[q + 2];
						wsum += w;
					}
				}
				const size_t k = ((size_t)j * n + i) * 3;
				soft[k] = acc[0] / wsum; soft[k + 1] = acc[1] / wsum; soft[k + 2] = acc[2] / wsum;
			}
		}
		base.swap(soft);
	}
	// world units a metre (the Earth's radius is 6371 km in them; 4 when it is not given)
	const Real canopy = s_canopyOff ? 0.0f : kCanopyMetres * (look.earthRadius > 0.0f ? look.earthRadius / 6371000.0f : 4.0f);
	for (Int j = 0; j < n; ++j) {
		for (Int i = 0; i < n; ++i) {
			const size_t k = (size_t)j * n + i;
			const Real x = (i - h) * spacing, y = (j - h) * spacing;
			const Real d = sqrtf(x * x + y * y);
			Real z = job.heights[k];
			if (!(z > -1.0e7f && z < 1.0e7f)) z = 0.0f;
			if (look.earthRadius > 0.0f) z -= d * d / (2.0f * look.earthRadius);
			if (canopy > 0.0f && isTreeCover(job.cover[k])) {
				Real trees = 0.0f, wsum = 0.0f;
				for (Int dj = -1; dj <= 1; ++dj) {
					const Int jj = j + dj;
					if (jj < 0 || jj >= n) continue;
					for (Int di = -1; di <= 1; ++di) {
						const Int ii = i + di;
						if (ii < 0 || ii >= n) continue;
						const Real w = (Real)((di == 0 ? 2 : 1) * (dj == 0 ? 2 : 1));
						if (isTreeCover(job.cover[(size_t)jj * n + ii])) trees += w;
						wsum += w;
					}
				}
				z += canopy * trees / wsum;
			}
			// the slope: central differences (one-sided on the edge)
			const Int i0 = i > 0 ? i - 1 : i, i1 = i < n - 1 ? i + 1 : i;
			const Int j0 = j > 0 ? j - 1 : j, j1 = j < n - 1 ? j + 1 : j;
			const Real dzdx = (job.heights[(size_t)j * n + i1] - job.heights[(size_t)j * n + i0]) / ((i1 - i0) * spacing);
			const Real dzdy = (job.heights[(size_t)j1 * n + i] - job.heights[(size_t)j0 * n + i]) / ((j1 - j0) * spacing);
			Real nx = -dzdx, ny = -dzdy, nz = 1.0f;
			const Real len = sqrtf(nx * nx + ny * ny + nz * nz);
			nx /= len; ny /= len; nz /= len;
			Real lr = look.ambient[0], lg = look.ambient[1], lb = look.ambient[2];
			for (Int l = 0; l < look.lights; ++l) {
				const Real dot = nx * look.toSun[l][0] + ny * look.toSun[l][1] + nz * look.toSun[l][2];
				if (dot <= 0.0f) continue;
				lr += dot * look.diffuse[l][0]; lg += dot * look.diffuse[l][1]; lb += dot * look.diffuse[l][2];
			}
			const Real r = base[k * 3] * clamp01(lr);
			const Real g = base[k * 3 + 1] * clamp01(lg);
			const Real b = base[k * 3 + 2] * clamp01(lb);
			VertexFormatXYZDUV1 &v = out[k];
			v.x = x; v.y = y; v.z = z;
			// ZeroHourEarth 27/11/2026: the alpha holds the light alone (half of it: drawn MODULATE2X with the satellite
			// picture), the colour the land cover's lit (drawn without a picture); the horizon is drawn opaque
			const Real light = clamp01((clamp01(lr) + clamp01(lg) + clamp01(lb)) / 3.0f * 0.5f);
			v.diffuse = ((UnsignedInt)(light * 255.0f + 0.5f) << 24) | ((UnsignedInt)(clamp01(r) * 255.0f + 0.5f) << 16) |
				((UnsignedInt)(clamp01(g) * 255.0f + 0.5f) << 8) | (UnsignedInt)(clamp01(b) * 255.0f + 0.5f);
			// the satellite picture spans the grid's vertices exactly (satellite.py), row 0 at the south
			v.u1 = (Real)i / (Real)(n - 1); v.v1 = (Real)j / (Real)(n - 1);
		}
	}
}

inline void unpack(UnsignedInt c, Real rgb[3])
{
	rgb[0] = ((c >> 16) & 255) / 255.0f; rgb[1] = ((c >> 8) & 255) / 255.0f; rgb[2] = (c & 255) / 255.0f;
}

/** The fine grid's mesh with its outer band bent onto the coarse grid's surface - height and colour, all the way at the
edge, none an eighth of the grid in - so the coarse level, drawn under it past its edge, goes on from exactly what it
ends with. Both grids are in terrain cells round their own chunk; the worker's part. */
void bendOnto(const Grid &fine, const Grid &coarse, std::vector<VertexFormatXYZDUV1> &out)
{
	out = fine.vertices;
	if (!coarse.valid || coarse.n < 2 || fine.n < 3 || coarse.cpc != fine.cpc) return;
	const Int nf = fine.n, hf = (nf - 1) / 2, nc = coarse.n, hc = (nc - 1) / 2;
	const Int band = (nf - 1) / 8 > 4 ? (nf - 1) / 8 : 4;
	for (Int j = 0; j < nf; ++j) {
		for (Int i = 0; i < nf; ++i) {
			Int e = i < j ? i : j;
			e = nf - 1 - i < e ? nf - 1 - i : e;
			e = nf - 1 - j < e ? nf - 1 - j : e;
			if (e >= band) continue;
			// where this vertex is on the coarse grid (its samples coarse.step cells apart round coarse's chunk)
			const Real gi = ((Real)(fine.ccx - coarse.ccx) * fine.cpc + (Real)(i - hf) * fine.step) / coarse.step + hc;
			const Real gj = ((Real)(fine.ccy - coarse.ccy) * fine.cpc + (Real)(j - hf) * fine.step) / coarse.step + hc;
			if (!(gi >= 0.0f && gj >= 0.0f && gi <= nc - 1 && gj <= nc - 1)) continue;
			Int i0 = (Int)floorf(gi), j0 = (Int)floorf(gj);
			if (i0 > nc - 2) i0 = nc - 2;
			if (j0 > nc - 2) j0 = nc - 2;
			const Real fx = gi - i0, fy = gj - j0;
			const VertexFormatXYZDUV1 &a = coarse.vertices[(size_t)j0 * nc + i0], &b = coarse.vertices[(size_t)j0 * nc + i0 + 1];
			const VertexFormatXYZDUV1 &c = coarse.vertices[(size_t)(j0 + 1) * nc + i0], &d = coarse.vertices[(size_t)(j0 + 1) * nc + i0 + 1];
			const Real wa = (1 - fx) * (1 - fy), wb = fx * (1 - fy), wc = (1 - fx) * fy, wd = fx * fy;
			const Real zc = a.z * wa + b.z * wb + c.z * wc + d.z * wd;
			Real ca[3], cb[3], cc[3], cd[3];
			unpack(a.diffuse, ca); unpack(b.diffuse, cb); unpack(c.diffuse, cc); unpack(d.diffuse, cd);
			// the fine mesh's own share: 0 at its edge, all of it `band` cells in (smoothstep)
			Real w = (Real)e / (Real)band;
			w = w * w * (3.0f - 2.0f * w);
			VertexFormatXYZDUV1 &v = out[(size_t)j * nf + i];
			v.z = zc + (v.z - zc) * w;
			Real own[3];
			unpack(v.diffuse, own);
			// the light (alpha) bent as the colour is
			const Real la = (Real)(a.diffuse >> 24), lb = (Real)(b.diffuse >> 24), lc = (Real)(c.diffuse >> 24), ld = (Real)(d.diffuse >> 24);
			const Real lCoarse = la * wa + lb * wb + lc * wc + ld * wd;
			const Real lMixed = lCoarse + ((Real)(v.diffuse >> 24) - lCoarse) * w;
			UnsignedInt packed = (UnsignedInt)(lMixed < 0.0f ? 0.0f : lMixed > 255.0f ? 255.0f : lMixed + 0.5f) << 24;
			for (Int k = 0; k < 3; ++k) {
				const Real cv = ca[k] * wa + cb[k] * wb + cc[k] * wc + cd[k] * wd;
				const Real m = cv + (own[k] - cv) * w;
				packed |= (UnsignedInt)(clamp01(m) * 255.0f + 0.5f) << (16 - 8 * k);
			}
			v.diffuse = packed;
		}
	}
}

/** Hands a level's mesh to the game thread, bent onto the next coarser level the worker has. */
void emitLevel(Int level, double ms)
{
	const Grid &g = s_grids[level];
	Built *built = new Built;
	built->serial = g.serial;
	built->level = level; built->ccx = g.ccx; built->ccy = g.ccy; built->step = g.step; built->n = g.n;
	built->ms = ms;
	const Bool coarser = level + 1 < GXHorizon::LEVELS && s_grids[level + 1].valid && s_grids[level + 1].serial == g.serial;
	if (coarser) bendOnto(g, s_grids[level + 1], built->vertices);
	else built->vertices = g.vertices;
	std::lock_guard<std::mutex> lock(s_lock);
	s_done.push_back(built);
}

// ---- THE WATER (GXHorizon.h). How much of the satellite shows through the game's water: kWaterMix of it, kWaterPatch more or
// less by a field of wind patches - value noise stretched along the wind, two sizes of it, the same for the window's water and the far
// levels' (absolute world units). ZHE_WATERMIX=<percent>: another share (0: none, the plain water), to compare.
const Real kWaterMix = 0.20f, kWaterPatch = 0.14f;
const Real kPatchLong = 2400.0f, kPatchWide = 1000.0f;		// a patch: some 600 x 250 m
const Int kPatchSide = 256, kPatchCells = 32;						// the field: 32 x 32 patches, 8 points each
std::vector<Real> s_patches;														// made once, before the worker starts; then only read
Real s_waterMix = kWaterMix;

void needPatches()
{
	if (!s_patches.empty()) return;
	const char *e = getenv("ZHE_WATERMIX");
	if (e != nullptr && e[0] != '\0') s_waterMix = clamp01((Real)atof(e) / 100.0f);
	std::vector<Real> lattice((size_t)kPatchCells * kPatchCells);
	UnsignedInt seed = 20261212u;
	for (size_t k = 0; k < lattice.size(); ++k) { seed = seed * 1664525u + 1013904223u; lattice[k] = (Real)((seed >> 10) & 0xFFFF) / 32767.5f - 1.0f; }
	s_patches.resize((size_t)kPatchSide * kPatchSide);
	const Int per = kPatchSide / kPatchCells;
	for (Int y = 0; y < kPatchSide; ++y)
		for (Int x = 0; x < kPatchSide; ++x) {
			const Int i = x / per, j = y / per, i1 = (i + 1) % kPatchCells, j1 = (j + 1) % kPatchCells;
			Real u = (Real)(x % per) / per, v = (Real)(y % per) / per;
			u = u * u * (3.0f - 2.0f * u); v = v * v * (3.0f - 2.0f * v);
			const Real a = lattice[(size_t)j * kPatchCells + i], b = lattice[(size_t)j * kPatchCells + i1];
			const Real c = lattice[(size_t)j1 * kPatchCells + i], d = lattice[(size_t)j1 * kPatchCells + i1];
			s_patches[(size_t)y * kPatchSide + x] = (a + (b - a) * u) * (1.0f - v) + (c + (d - c) * u) * v;
		}
}

inline Real patchAt(double u, double v)		///< in patches, any
{
	const double pu = u * (kPatchSide / kPatchCells), pv = v * (kPatchSide / kPatchCells);
	const double fu = floor(pu), fv = floor(pv);
	const Int i = (Int)((long long)fu & (kPatchSide - 1)), j = (Int)((long long)fv & (kPatchSide - 1));
	const Int i1 = (i + 1) & (kPatchSide - 1), j1 = (j + 1) & (kPatchSide - 1);
	const Real a = (Real)(pu - fu), b = (Real)(pv - fv);
	const Real *p = s_patches.data();
	return (p[j * kPatchSide + i] * (1.0f - a) + p[j * kPatchSide + i1] * a) * (1.0f - b) + (p[j1 * kPatchSide + i] * (1.0f - a) + p[j1 * kPatchSide + i1] * a) * b;
}

/** The satellite's share of the water at an absolute place. */
inline Real waterShare(double ax, double ay)
{
	if (s_waterMix <= 0.0f) return 0.0f;
	const double u = (ax * 0.82 + ay * 0.57) / kPatchLong, v = (ay * 0.82 - ax * 0.57) / kPatchWide;
	const Real n = 0.65f * patchAt(u, v) + 0.45f * patchAt(u * 0.31 + 7.7, v * 0.27 + 3.1);
	const Real w = s_waterMix * (1.0f + n * (kWaterPatch * 1.6f / kWaterMix));
	return w < 0.0f ? 0.0f : w > 0.6f ? 0.6f : w;
}

const Int kWaterLevels = 3;									// levels 0..2 have it; the last one's runs out toward its edge
const Real kWaterFrom = 4000.0f, kWaterTo = 24000.0f;	// m of height: from the first on it gives way to the satellite's own

/** A satellite picture's mip chain (2 x 2 box filter down to 1 x 1) and its colour at each grid vertex. The worker's. */
SatBuilt *buildSat(const SatJob &job)
{
	SatBuilt *b = new SatBuilt;
	b->serial = job.serial; b->level = job.level; b->ccx = job.ccx; b->ccy = job.ccy; b->step = job.step; b->n = job.n;
	b->size = job.size;
	const Int s0 = job.size;
	b->mips.emplace_back((size_t)s0 * s0);
	std::vector<UnsignedInt> &m0 = b->mips.back();
	for (size_t k = 0; k < m0.size(); ++k) {
		const unsigned char *p = &job.rgb[k * 3];
		m0[k] = 0xFF000000u | ((UnsignedInt)p[0] << 16) | ((UnsignedInt)p[1] << 8) | p[2];
	}
	b->water = job.water.size() == m0.size();
	if (b->water) {
		// the alpha: the water's share there, the satellite's taken off; the last level's less and less from two thirds out
		const double units = 2.0 * ((job.n - 1) / 2) * job.step * job.cellUnits, pixel = units / s0;
		const double x0 = (double)job.ccx * job.chunkUnits - units * 0.5, y0 = (double)job.ccy * job.chunkUnits - units * 0.5;
		const Bool last = job.level == kWaterLevels - 1;
		for (Int y = 0; y < s0; ++y) {
			for (Int x = 0; x < s0; ++x) {
				const size_t k = (size_t)y * s0 + x;
				Real a = job.water[k];
				if (a > 0.0f) {
					a *= 1.0f - waterShare(x0 + (x + 0.5) * pixel, y0 + (y + 0.5) * pixel);
					if (last) {
						const Real ex = fabsf((Real)x / s0 * 2.0f - 1.0f), ey = fabsf((Real)y / s0 * 2.0f - 1.0f);
						Real t = (sqrtf(ex * ex + ey * ey) - 0.62f) / 0.36f;
						t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
						a *= 1.0f - t * t * (3.0f - 2.0f * t);
					}
				}
				m0[k] = (m0[k] & 0x00FFFFFFu) | ((UnsignedInt)(a + 0.5f) << 24);
			}
		}
	}
	for (Int s = s0 / 2; s >= 1; s /= 2) {
		const std::vector<UnsignedInt> &up = b->mips.back();
		const Int su = s * 2;
		std::vector<UnsignedInt> down((size_t)s * s);
		for (Int y = 0; y < s; ++y) {
			for (Int x = 0; x < s; ++x) {
				const UnsignedInt q[4] = { up[(size_t)(2 * y) * su + 2 * x], up[(size_t)(2 * y) * su + 2 * x + 1],
					up[(size_t)(2 * y + 1) * su + 2 * x], up[(size_t)(2 * y + 1) * su + 2 * x + 1] };
				UnsignedInt a = 0, r = 0, g = 0, bl = 0;
				for (Int i = 0; i < 4; ++i) { a += q[i] >> 24; r += (q[i] >> 16) & 255; g += (q[i] >> 8) & 255; bl += q[i] & 255; }
				down[(size_t)y * s + x] = ((a + 2) / 4 << 24) | ((r + 2) / 4 << 16) | ((g + 2) / 4 << 8) | ((bl + 2) / 4);
			}
		}
		b->mips.push_back(std::move(down));
	}
	// at the vertices: vertex (i, j) is the picture's (i / (n - 1), j / (n - 1)) - from the mip about a step's size
	const Int n = job.n;
	if (n >= 2) {
		Int lvl = 0;
		while (lvl + 1 < (Int)b->mips.size() && (s0 >> (lvl + 1)) >= n) ++lvl;
		const Int s = s0 >> lvl;
		const std::vector<UnsignedInt> &m = b->mips[(size_t)lvl];
		b->atVertex.resize((size_t)n * n);
		for (Int j = 0; j < n; ++j) {
			for (Int i = 0; i < n; ++i) {
				const Int x = (Int)((Real)i / (n - 1) * (s - 1) + 0.5f), y = (Int)((Real)j / (n - 1) * (s - 1) + 0.5f);
				b->atVertex[(size_t)j * n + i] = m[(size_t)y * s + x];
			}
		}
	}
	return b;
}

void workerMain()
{
	for (;;) {
		Job *job = nullptr;
		SatJob *sat = nullptr;
		{
			std::unique_lock<std::mutex> lock(s_lock);
			s_wake.wait(lock, [] { return s_quit || !s_jobs.empty() || !s_satJobs.empty(); });
			if (s_quit) return;
			if (!s_jobs.empty()) {		// the meshes first: a picture waits for its grid anyway
				job = s_jobs.front();
				s_jobs.pop_front();
			} else {
				sat = s_satJobs.front();
				s_satJobs.pop_front();
			}
		}
		if (sat != nullptr) {
			SatBuilt *built = buildSat(*sat);
			delete sat;
			std::lock_guard<std::mutex> lock(s_lock);
			s_satDone.push_back(built);
			continue;
		}
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		const Int level = job->level;
		Grid &g = s_grids[level];
		g.serial = job->serial;
		g.ccx = job->ccx; g.ccy = job->ccy; g.step = job->step; g.n = job->n; g.cpc = job->cpc;
		buildVertices(*job, g.vertices);
		g.valid = TRUE;
		delete job;
		const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		emitLevel(level, ms);
		// a new coarser grid: the finer level bends onto it again
		if (level > 0 && s_grids[level - 1].valid && s_grids[level - 1].serial == g.serial)
			emitLevel(level - 1, 0.0);
	}
}

/** Stops the worker when the program ends (a static's destructor). */
struct WorkerOwner
{
	~WorkerOwner()
	{
		{
			std::lock_guard<std::mutex> lock(s_lock);
			s_quit = TRUE;
		}
		s_wake.notify_all();
		if (s_thread.joinable()) s_thread.join();
		for (size_t i = 0; i < s_jobs.size(); ++i) delete s_jobs[i];
		for (size_t i = 0; i < s_done.size(); ++i) delete s_done[i];
		for (size_t i = 0; i < s_satJobs.size(); ++i) delete s_satJobs[i];
		for (size_t i = 0; i < s_satDone.size(); ++i) delete s_satDone[i];
		s_jobs.clear();
		s_done.clear();
		s_satJobs.clear();
		s_satDone.clear();
	}
} s_workerOwner;

void releaseLevel(Level &lv)
{
	REF_PTR_RELEASE(lv.vb);
	for (size_t i = 0; i < lv.ib.size(); ++i) REF_PTR_RELEASE(lv.ib[i]);
	lv.ib.clear();
	lv.ibCount.clear();
	lv.ready = FALSE;
	lv.camI = lv.camJ = -100000;
	lv.holeKey = -1;
	lv.indices = 0;
}

/** A kEdgeTex square texture for the edge band (32-bit, one level, never reduced). */
TextureClass *makeEdgeTexture()
{
	TextureClass *t = NEW_REF(TextureClass, (kEdgeTex, kEdgeTex, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_1, TextureClass::POOL_MANAGED, false, false));
	if (t != nullptr) {
		t->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		t->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
	}
	return t;
}

/** Writes texels through `texel(x, y)` (0x AARRGGBB); FALSE when the texture cannot be locked. */
template <typename F>
Bool fillTexture(TextureClass *t, F texel)
{
	if (t == nullptr) return FALSE;
	SurfaceClass *surf = t->Get_Surface_Level();
	if (surf == nullptr) return FALSE;
	int pitch = 0;
	unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
	if (bits != nullptr) {
		for (Int y = 0; y < kEdgeTex; ++y) {
			UnsignedInt *row = (UnsignedInt *)(bits + (size_t)y * pitch);
			for (Int x = 0; x < kEdgeTex; ++x) row[x] = texel(x, y);
		}
		surf->Unlock();
	}
	REF_PTR_RELEASE(surf);
	return bits != nullptr;
}

/** Level 0's colours into the edge band's colour texture: texel (i, j) is vertex (i, j); past the grid the last ones
repeat, so the filter never reads anything else. */
void fillEdgeColour(const Level &lv)
{
	s_edgeColourReady = FALSE;
	if (lv.n < 2 || lv.n > kEdgeTex || lv.colours.size() != (size_t)lv.n * lv.n) return;
	if (s_edgeColour == nullptr) s_edgeColour = makeEdgeTexture();
	const Int n = lv.n;
	const std::vector<UnsignedInt> &c = lv.colours;
	if (!fillTexture(s_edgeColour, [&](Int x, Int y) {
				const Int i = x < n ? x : n - 1, j = y < n ? y : n - 1;
				return 0xFF000000u | (c[(size_t)j * n + i] & 0x00FFFFFFu);
			})) {
		fprintf(stderr, "[WORLD] horizon edge: the colour texture could not be written (%p)\n", (void *)s_edgeColour);
		return;
	}
	s_edgeColourCcx = lv.ccx; s_edgeColourCcy = lv.ccy; s_edgeColourStep = lv.step; s_edgeColourN = n;
	s_edgeColourReady = TRUE;
}

const Bool s_satOff = getenv("ZHE_SATELLITE") != nullptr && getenv("ZHE_SATELLITE")[0] == '0';	// test aid: the land cover's colours

/** The level's satellite picture is for its present grid (ccx, ccy, step, n). */
inline Bool satFits(const Level &lv)
{
	return lv.sat != nullptr && lv.ready && lv.satCcx == lv.ccx && lv.satCcy == lv.ccy && lv.satStep == lv.step && lv.satN == lv.n;
}

/** Level 0's edge band in the satellite's colours (lit as the mesh is) once both are there, else in the land cover's. */
void refreshEdgeColour(Level &lv, const std::vector<UnsignedInt> &coverColours)
{
	if (&lv.colours != &coverColours) lv.colours = coverColours;
	if (satFits(lv) && lv.satAtVertex.size() == lv.colours.size() && lv.light.size() == lv.colours.size()) {
		for (size_t k = 0; k < lv.colours.size(); ++k) {
			const UnsignedInt c = lv.satAtVertex[k];
			const UnsignedInt l2 = (UnsignedInt)lv.light[k] * 2;		// MODULATE2X: light / 255 * 2
			const UnsignedInt r = (((c >> 16) & 255) * l2 + 127) / 255, g = (((c >> 8) & 255) * l2 + 127) / 255, b = ((c & 255) * l2 + 127) / 255;
			lv.colours[k] = 0xFF000000u | ((r > 255 ? 255 : r) << 16) | ((g > 255 ? 255 : g) << 8) | (b > 255 ? 255 : b);
		}
	}
	fillEdgeColour(lv);
}

/** How burnt the ground is at (ax, ay), absolute: black (1) out to three quarters of the mark, to nothing at its ragged
edge (the owner, 03/12/2026: too faint and soft from above - was 1 to half, gone past the edge); the scorched ring
(halo) round it, out to 1.4 of the mark; glass in the middle fifth. */
Real burnAt(double ax, double ay, Real &glass, Real &halo)
{
	Real best = 0.0f;
	glass = 0.0f;
	halo = 0.0f;
	for (size_t q = 0; q < s_burns.size(); ++q) {
		const Burn &bn = s_burns[q];
		const Real dx = (Real)(ax - bn.ax), dy = (Real)(ay - bn.ay);
		const Real reach = bn.radius * 1.6f;
		if (dx > reach || dx < -reach || dy > reach || dy < -reach) continue;
		const Real d = sqrtf(dx * dx + dy * dy);
		const Real a = atan2f(dy, dx);
		const Real edge = bn.radius * (1.0f + 0.10f * sinf(3.0f * a + bn.phase[0]) + 0.06f * sinf(5.0f * a + bn.phase[1]) +
			0.04f * sinf(9.0f * a + bn.phase[2]));
		const Real t = d / (edge > 1.0f ? edge : 1.0f);
		Real b = 0.0f;
		if (t < 0.75f) b = 1.0f;
		else if (t < 1.0f) { const Real u = (t - 0.75f) / 0.25f; b = 1.0f - u * u * (3.0f - 2.0f * u); }
		if (b > best) best = b;
		if (t > 0.8f && t < 1.4f) { const Real u = t < 1.0f ? (t - 0.8f) / 0.2f : 1.0f - (t - 1.0f) / 0.4f; if (u > halo) halo = u; }
		if (t < 0.2f) { const Real g = 1.0f - t / 0.2f; if (g > glass) glass = g; }
	}
	return best;
}

/** A level's mesh into its vertex buffer, burnt where the craters are (addBurn); its light and colours (the edge band's
too) as drawn. Without a crater the mesh as built, untouched. */
void uploadLevel(Level &lv, Int level)
{
	if (lv.vb == nullptr || lv.verts.empty()) return;
	std::vector<VertexFormatXYZDUV1> burnt;
	const std::vector<VertexFormatXYZDUV1> *src = &lv.verts;
	if (!s_burns.empty()) {
		burnt = lv.verts;
		const Int n = lv.n, h = (n - 1) / 2;
		const Real spacing = lv.step * cellUnits();
		const double x0 = (double)lv.ccx * s_chunkUnits, y0 = (double)lv.ccy * s_chunkUnits;
		for (Int j = 0; j < n && (size_t)j * n < burnt.size(); ++j) {
			for (Int i = 0; i < n; ++i) {
				VertexFormatXYZDUV1 &v = burnt[(size_t)j * n + i];
				Real glass = 0.0f, halo = 0.0f;
				const Real b = burnAt(x0 + (i - h) * spacing, y0 + (j - h) * spacing, glass, halo);
				if (b <= 0.0f && halo <= 0.0f) continue;
				// the light down to a twentieth (the satellite picture is drawn by it: the ruins barely show), the colour
				// toward soot, the glass darker; the scorched ring a third darker and toward burnt brown
				const Real keep = (1.0f - 0.95f * b - 0.03f * glass) * (1.0f - 0.35f * halo * (1.0f - b));
				const UnsignedInt c = v.diffuse;
				const UnsignedInt la = (UnsignedInt)((Real)(c >> 24) * (keep > 0.0f ? keep : 0.0f) + 0.5f);
				const Real hb = halo * 0.6f * (1.0f - b);		// the ring's brown, where the black is not
				const Real sootR = (28.0f - 8.0f * glass) * b + 92.0f * hb, sootG = (22.0f - 4.0f * glass) * b + 66.0f * hb,
					sootB = (17.0f - 6.0f * glass) * b + 42.0f * hb;
				const Real own = 1.0f - b - hb;		// (sootR.. are already weighed by b and hb)
				const UnsignedInt r = (UnsignedInt)((Real)((c >> 16) & 255) * own + sootR + 0.5f);
				const UnsignedInt g = (UnsignedInt)((Real)((c >> 8) & 255) * own + sootG + 0.5f);
				const UnsignedInt bl = (UnsignedInt)((Real)(c & 255) * own + sootB + 0.5f);
				v.diffuse = (la << 24) | ((r > 255 ? 255 : r) << 16) | ((g > 255 ? 255 : g) << 8) | (bl > 255 ? 255 : bl);
			}
		}
		src = &burnt;
	}
	{
		DX8VertexBufferClass::WriteLockClass lock(lv.vb);
		VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
		if (v != nullptr) memcpy(v, src->data(), src->size() * sizeof(VertexFormatXYZDUV1));
	}
	lv.coverColours.resize(src->size());
	lv.light.resize(src->size());
	for (size_t k = 0; k < src->size(); ++k) {
		lv.coverColours[k] = 0xFF000000u | ((*src)[k].diffuse & 0x00FFFFFFu);
		lv.light[k] = (unsigned char)((*src)[k].diffuse >> 24);
	}
	lv.colours = lv.coverColours;
	if (level == 0) refreshEdgeColour(lv, lv.coverColours);
}

/** Finished satellite pictures into textures, their whole mip chain (the game thread). */
void collectSat()
{
	std::deque<SatBuilt *> done;
	{
		std::lock_guard<std::mutex> lock(s_lock);
		done.swap(s_satDone);
	}
	for (size_t q = 0; q < done.size(); ++q) {
		SatBuilt *b = done[q];
		if (b->serial == s_serial && b->level >= 0 && b->level < GXHorizon::LEVELS && !b->mips.empty()) {
			Level &lv = s_levels[b->level];
			const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
			TextureClass *t = NEW_REF(TextureClass, ((unsigned)b->size, (unsigned)b->size, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_ALL,
				TextureClass::POOL_MANAGED, false, false));
			Bool ok = t != nullptr;
			unsigned int written = 0;
			// every level the texture has (Get_Mip_Level_Count says 0 for MIP_LEVELS_ALL here: asked level by level)
			for (unsigned int m = 0; ok && m < b->mips.size(); ++m) {
				SurfaceClass *surf = t->Get_Surface_Level(m);
				if (surf == nullptr) { ok = m > 0; break; }
				++written;
				const Int s = b->size >> m;
				int pitch = 0;
				unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
				if (bits != nullptr) {
					for (Int y = 0; y < s; ++y) memcpy(bits + (size_t)y * pitch, &b->mips[m][(size_t)y * s], (size_t)s * 4);
					surf->Unlock();
				} else {
					ok = FALSE;
				}
				REF_PTR_RELEASE(surf);
			}
			if (ok) {
				REF_PTR_RELEASE(lv.sat);
				lv.sat = t;
				t = nullptr;
				lv.satCcx = b->ccx; lv.satCcy = b->ccy; lv.satStep = b->step; lv.satN = b->n;
				lv.satAtVertex.swap(b->atVertex);
				lv.satWater = b->water;
				if (b->level == 0 && lv.ready) refreshEdgeColour(lv, lv.coverColours);
			}
			REF_PTR_RELEASE(t);
			fprintf(stderr, "[WORLD] horizon level %d: satellite %dx%d round chunk %d,%d %s, %u mip level(s) (%.1f ms)\n", b->level,
				b->size, b->size, b->ccx, b->ccy, ok ? "in" : "NOT uploaded", written,
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		}
		delete b;
	}
}

/** The finished meshes of this world into static vertex buffers (the game thread; the device is its). */
void collect()
{
	collectSat();
	std::deque<Built *> done;
	{
		std::lock_guard<std::mutex> lock(s_lock);
		done.swap(s_done);
	}
	for (size_t q = 0; q < done.size(); ++q) {
		Built *b = done[q];
		if (b->serial == s_serial && b->level >= 0 && b->level < GXHorizon::LEVELS && !b->vertices.empty() &&
				b->vertices.size() <= 65535) {
			Level &lv = s_levels[b->level];
			releaseLevel(lv);
			lv.vb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)b->vertices.size(), DX8VertexBufferClass::USAGE_DEFAULT));
			lv.ccx = b->ccx; lv.ccy = b->ccy; lv.step = b->step; lv.n = b->n;
			lv.ready = TRUE;
			lv.verts.swap(b->vertices);
			uploadLevel(lv, b->level);		// (the craters burnt in; its light and colours, the edge band's)
			fprintf(stderr, "[WORLD] horizon level %d: %dx%d every %d cell(s) round chunk %d,%d, built in %.1f ms on the worker\n",
				b->level, b->n, b->n, b->step, b->ccx, b->ccy, b->ms);
		}
		delete b;
	}
}

/** Which finer grid a level's hole was cut for (-1: none): a new finer grid lays the order again. */
Int holeKeyOf(Int levelIndex)
{
	if (levelIndex <= 0 || !s_levels[levelIndex - 1].ready) return -1;
	return (s_levels[levelIndex - 1].ccx & 0xFFFF) * 65536 + (s_levels[levelIndex - 1].ccy & 0xFFFF);
}

/** The draw order of a level for the camera in cell (ci, cj): ring by ring from the farthest in, and for level 1 none of
the cells level 0 covers (one level 1 cell of overlap stays, so no gap opens between them). */
void layOrder(Level &lv, Int ci, Int cj, Int levelIndex)
{
	const Int n = lv.n, cells = n - 1;
	// the hole: this level's cells wholly inside the finer level's grid, less one of this level's cells (the overlap
	// keeps the seam closed; the finer level is drawn after this one, over it). Everything in terrain cells.
	Int hx0 = 1, hx1 = 0, hy0 = 1, hy1 = 0;
	if (levelIndex > 0 && s_levels[levelIndex - 1].ready) {
		const Level &fine = s_levels[levelIndex - 1];
		const Int cpc = s_cellsPerChunk;
		const Int hf = (fine.n - 1) / 2, h = (n - 1) / 2;
		const Int lo = -hf * fine.step + lv.step, hi = hf * fine.step - lv.step;		// cells from the finer grid's middle
		// cell i of this level spans cells [c * cpc + (i - h) * step, + step] (c: its middle chunk)
		auto first = [&](Int cf, Int c) { Int i = 0; while (i < cells && c * cpc + (i - h) * lv.step < cf * cpc + lo) ++i; return i; };
		auto last = [&](Int cf, Int c) { Int i = cells - 1; while (i >= 0 && c * cpc + (i - h + 1) * lv.step > cf * cpc + hi) --i; return i; };
		hx0 = first(fine.ccx, lv.ccx); hx1 = last(fine.ccx, lv.ccx);
		hy0 = first(fine.ccy, lv.ccy); hy1 = last(fine.ccy, lv.ccy);
	}
	std::vector<UnsignedShort> idx;
	idx.reserve((size_t)cells * cells * 6);
	auto cell = [&](Int i, Int j) {
		if (i < 0 || j < 0 || i >= cells || j >= cells) return;
		if (i >= hx0 && i <= hx1 && j >= hy0 && j <= hy1) return;
		const UnsignedShort a = (UnsignedShort)(j * n + i), b = (UnsignedShort)(a + 1), c = (UnsignedShort)(a + n), d = (UnsignedShort)(a + n + 1);
		idx.push_back(a); idx.push_back(b); idx.push_back(d);
		idx.push_back(a); idx.push_back(d); idx.push_back(c);
	};
	const Int ci0 = ci < 0 ? 0 : ci >= cells ? cells - 1 : ci, cj0 = cj < 0 ? 0 : cj >= cells ? cells - 1 : cj;
	Int maxR = 0;
	maxR = ci0 > maxR ? ci0 : maxR; maxR = cells - 1 - ci0 > maxR ? cells - 1 - ci0 : maxR;
	maxR = cj0 > maxR ? cj0 : maxR; maxR = cells - 1 - cj0 > maxR ? cells - 1 - cj0 : maxR;
	for (Int r = maxR; r >= 1; --r) {
		for (Int i = ci0 - r; i <= ci0 + r; ++i) { cell(i, cj0 - r); cell(i, cj0 + r); }
		for (Int j = cj0 - r + 1; j <= cj0 + r - 1; ++j) { cell(ci0 - r, j); cell(ci0 + r, j); }
	}
	cell(ci0, cj0);
	// into parts of whole triangles, each its own static buffer (rewritten in place when the sizes still fit)
	const Int parts = ((Int)idx.size() + kIndicesPerPart - 1) / kIndicesPerPart;
	if ((Int)lv.ib.size() != parts) {
		for (size_t i = 0; i < lv.ib.size(); ++i) REF_PTR_RELEASE(lv.ib[i]);
		lv.ib.assign((size_t)parts, nullptr);
		lv.ibCount.assign((size_t)parts, 0);
	}
	for (Int p = 0; p < parts; ++p) {
		const Int start = p * kIndicesPerPart;
		const Int count = (Int)idx.size() - start < kIndicesPerPart ? (Int)idx.size() - start : kIndicesPerPart;
		if (lv.ib[p] == nullptr || lv.ibCount[p] < count) {
			REF_PTR_RELEASE(lv.ib[p]);
			lv.ib[p] = NEW_REF(DX8IndexBufferClass, ((unsigned short)kIndicesPerPart, DX8IndexBufferClass::USAGE_DEFAULT));
		}
		{
			DX8IndexBufferClass::WriteLockClass lock(lv.ib[p]);
			UnsignedShort *dst = lock.Get_Index_Array();
			if (dst != nullptr) memcpy(dst, idx.data() + start, (size_t)count * sizeof(UnsignedShort));
		}
		lv.ibCount[p] = count;
	}
	lv.indices = (Int)idx.size();
	lv.camI = ci;
	lv.camJ = cj;
	lv.holeKey = holeKeyOf(levelIndex);
}

} // namespace

namespace GXHorizon
{

void setActive(Bool on)
{
	s_active = on;
}

Bool isActive() { return s_active; }

static void orbitReset();

void reset()
{
	++s_serial;
	GXFarBuildings::reset();
	GXFarHouses::reset();
	GXPowerLines::reset();
	orbitReset();
	{
		std::lock_guard<std::mutex> lock(s_lock);
		for (size_t i = 0; i < s_jobs.size(); ++i) delete s_jobs[i];
		s_jobs.clear();
		for (size_t i = 0; i < s_done.size(); ++i) delete s_done[i];
		s_done.clear();
		for (size_t i = 0; i < s_satJobs.size(); ++i) delete s_satJobs[i];
		s_satJobs.clear();
		for (size_t i = 0; i < s_satDone.size(); ++i) delete s_satDone[i];
		s_satDone.clear();
	}
	for (Int l = 0; l < LEVELS; ++l) {
		releaseLevel(s_levels[l]);
		REF_PTR_RELEASE(s_levels[l].sat);
		s_levels[l].satAtVertex.clear();
		s_levels[l].light.clear();
		s_levels[l].coverColours.clear();
		s_levels[l].colours.clear();
		s_levels[l].verts.clear();
		s_asked[l] = FALSE;
	}
	s_burns.clear();
	s_edgeColourReady = FALSE;		// the textures stay for the next world
	s_edgeBandChunks = kEdgeBandChunks;
}

void setEdgeBand(Real chunks) { s_edgeBandChunks = chunks > 0.0f ? chunks : kEdgeBandChunks; }

void addBurn(double ax, double ay, Real radius, UnsignedInt seed)
{
	if (!(radius > 0.0f)) return;
	if ((Int)s_burns.size() >= kMaxBurns) s_burns.erase(s_burns.begin());
	Burn bn;
	bn.ax = ax; bn.ay = ay; bn.radius = radius;
	unsigned long long h = (unsigned long long)seed * 0x9E3779B97F4A7C15ULL + 1;
	for (Int p = 0; p < 3; ++p) {
		h = h * 6364136223846793005ULL + 1442695040888963407ULL;
		bn.phase[p] = (Real)((h >> 40) & 0xFFFF) / 65536.0f * 6.2831853f;
	}
	s_burns.push_back(bn);
	for (Int l = 0; l < LEVELS; ++l) {
		if (s_levels[l].ready) uploadLevel(s_levels[l], l);
	}
}

void setWindow(Real chunkUnits, Int cellsPerChunk, Int winCx, Int winCy)
{
	s_chunkUnits = chunkUnits;
	s_cellsPerChunk = cellsPerChunk > 0 ? cellsPerChunk : 64;
	s_winCx = winCx;
	s_winCy = winCy;
	GXFarBuildings::setWindow(chunkUnits, winCx, winCy);
	GXFarHouses::setWindow(chunkUnits, winCx, winCy);
	GXPowerLines::setWindow(chunkUnits, winCx, winCy);
}

void submit(Int level, Int ccx, Int ccy, Int step, Int n, const float *heights, const unsigned char *cover, const Look &look)
{
	if (level < 0 || level >= LEVELS || n < 3 || n * n > 65535 || heights == nullptr || cover == nullptr) return;
	Job *job = new Job;
	job->serial = s_serial;
	job->level = level; job->ccx = ccx; job->ccy = ccy; job->step = step; job->n = n;
	job->cpc = s_cellsPerChunk;
	job->cellUnits = cellUnits();
	job->heights.assign(heights, heights + (size_t)n * n);
	job->cover.assign(cover, cover + (size_t)n * n);
	job->look = look;
	s_asked[level] = TRUE;
	{
		std::lock_guard<std::mutex> lock(s_lock);
		// an older grid of the same level still waiting is not worth making
		for (std::deque<Job *>::iterator it = s_jobs.begin(); it != s_jobs.end();) {
			if ((*it)->level == level) { delete *it; it = s_jobs.erase(it); }
			else ++it;
		}
		s_jobs.push_back(job);
		if (!s_thread.joinable()) s_thread = std::thread(workerMain);
	}
	s_wake.notify_one();
}

void submitSatellite(Int level, Int ccx, Int ccy, Int step, Int n, Int size, const unsigned char *rgb, const unsigned char *water)
{
	// a power of two (the mip chain halves down to one pixel), 64..4096
	if (level < 0 || level >= LEVELS || rgb == nullptr || size < 64 || size > 4096 || (size & (size - 1)) != 0) return;
	SatJob *job = new SatJob;
	job->serial = s_serial;
	job->level = level; job->ccx = ccx; job->ccy = ccy; job->step = step; job->n = n; job->size = size;
	job->rgb.assign(rgb, rgb + (size_t)size * size * 3);
	job->chunkUnits = s_chunkUnits;
	job->cellUnits = cellUnits();
	needPatches();
	if (water != nullptr && level < kWaterLevels) job->water.assign(water, water + (size_t)size * size);
	{
		std::lock_guard<std::mutex> lock(s_lock);
		for (std::deque<SatJob *>::iterator it = s_satJobs.begin(); it != s_satJobs.end();) {
			if ((*it)->level == level) { delete *it; it = s_satJobs.erase(it); }
			else ++it;
		}
		s_satJobs.push_back(job);
		if (!s_thread.joinable()) s_thread = std::thread(workerMain);
	}
	s_wake.notify_one();
}

Bool satelliteShown()
{
	if (!s_active) return FALSE;
	for (Int l = 0; l < LEVELS; ++l) if (satFits(s_levels[l])) return TRUE;
	return FALSE;
}

Bool has(Int level)
{
	return level >= 0 && level < LEVELS && (s_levels[level].ready || s_asked[level]);
}

// ---- THE WATER
// the game's water as it looks from some way off, for the far levels and for what the satellite's share takes the place of
static Real s_waterRgb[3] = { 63.0f, 147.0f, 167.0f };

Bool waterMixed()
{
	return s_active && !s_satOff && s_waterMix > 0.0f && !s_patches.empty() && satFits(s_levels[0]) && s_levels[0].n > 2 &&
		s_levels[0].colours.size() == (size_t)s_levels[0].n * s_levels[0].n;
}

UnsignedInt waterVertex(Real x, Real y, UnsignedInt diffuse)
{
	const Level &lv = s_levels[0];
	const Real w = waterShare((double)s_winCx * s_chunkUnits + x, (double)s_winCy * s_chunkUnits + y);
	// the lit satellite there: level 0's vertices, 40 m apart
	const Real spacing = lv.step * cellUnits();
	const Int h = (lv.n - 1) / 2;
	Real fx = (x - (lv.ccx - s_winCx) * s_chunkUnits) / spacing + h, fy = (y - (lv.ccy - s_winCy) * s_chunkUnits) / spacing + h;
	const Real most = (Real)(lv.n - 1) - 0.001f;
	fx = fx < 0.0f ? 0.0f : fx > most ? most : fx;
	fy = fy < 0.0f ? 0.0f : fy > most ? most : fy;
	const Int i = (Int)fx, j = (Int)fy;
	const Real a = fx - i, b = fy - j;
	const UnsignedInt *p = &lv.colours[(size_t)j * lv.n + i], *q = p + lv.n;
	UnsignedInt out = diffuse & 0xFF000000u;
	for (Int c = 0; c < 3; ++c) {
		const Int sh = 16 - 8 * c;
		const Real sat = ((p[0] >> sh & 255) * (1.0f - a) + (p[1] >> sh & 255) * a) * (1.0f - b) + ((q[0] >> sh & 255) * (1.0f - a) + (q[1] >> sh & 255) * a) * b;
		// (what is drawn is this colour and, over it, the sun's glints and the sky: the share is taken of the whole)
		Real v = (Real)(diffuse >> sh & 255) + w * (sat - s_waterRgb[c]) / 0.9f;
		v = v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v;
		out |= (UnsignedInt)(v + 0.5f) << sh;
	}
	return out;
}

/** The clouds' shadows on the far land (THE CLOUDS, below): their texture and its plane map over the window's world
units (u = x * su + ou, v = y * su + ov), or nullptr when none are due (no clouds, or no far view: the streamed ground
has none, so the horizon past it has none either). */
static TextureClass *cloudShadowFor(Real &su, Real &ou, Real &ov);
static Real smooth01(Real lo, Real hi, Real v);
static Real s_deckGround = 0.0f;
static Bool s_deckGroundSet = FALSE;
static Real s_cloudUpm = 4.0f;		// world units a metre (setClouds)
static void setPlaneMap(Int stage, const D3DXMATRIX &invView, Real su, Real ou, Real sv, Real ov);

/** overlay > 0 (27/11/2026, the far view's fade): over what the scene drew, this much of it - no depth test (the levels
are laid back to front, as always), blended by a constant alpha. */
static void drawLevels(CameraClass &camera, const Vector3 &eye, const RenderViewport &farVp, Real overlay = 0.0f)
{
	struct { CameraClass &Camera; } rinfo = { camera };
	collect();
	// ZHE_TRACE: what the horizon does, every few seconds
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static UnsignedInt s_calls = 0;
	if (s_trace && (s_calls++ % 600) == 0) {
		float zn = 0.0f, zf = 0.0f;
		rinfo.Camera.Get_Clip_Planes(zn, zf);
		fprintf(stderr, "[WORLD] horizon draw: active %d, levels %d/%d (indices %d/%d, cam cells %d,%d / %d,%d), eye %.0f,%.0f,%.0f, "
			"clip %.0f..%.0f, window %d,%d\n", (Int)s_active, (Int)s_levels[0].ready, (Int)s_levels[1].ready, s_levels[0].indices,
			s_levels[1].indices, s_levels[0].camI, s_levels[0].camJ, s_levels[1].camI, s_levels[1].camJ, eye.X, eye.Y, eye.Z, zn, zf,
			s_winCx, s_winCy);
	}
	if (!s_active) return;
	Bool any = FALSE;
	Real reach = 0.0f;
	for (Int l = 0; l < LEVELS; ++l) {
		const Level &lv = s_levels[l];
		if (!lv.ready) continue;
		any = TRUE;
		const Real r = ((lv.n - 1) / 2 + 1) * lv.step * cellUnits() * 1.42f;
		if (r > reach) reach = r;
	}
	if (!any) return;
	// the far plane out past the farthest corner for this draw alone (its depth is the far depth anyway)
	float zNear = 0.0f, zFar = 0.0f;
	rinfo.Camera.Get_Clip_Planes(zNear, zFar);
	const Bool widened = zFar < reach;
	if (widened) {
		rinfo.Camera.Set_Clip_Planes(zNear, reach);
		rinfo.Camera.Apply();
	}
	// after Apply, which sets the camera's own viewport (depth 0..1) again: the far depth for the draw
	Renderer::Set_Viewport(farVp);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetAlphaShader;	// LEQUAL, no depth write
	// opaque (27/11/2026): the vertices' alpha is their light now (for the satellite picture), not a coverage
	shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE);
	shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ZERO);
	const Bool fading = overlay > 0.0f;
	const UnsignedInt fadeAlpha = (UnsignedInt)(clamp01(overlay) * 255.0f + 0.5f);
	if (fading) {
		shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
		shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);
		shader.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
	}
	shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	// the haze: the scene's fog, by the eye's distance like everything nearer (the far depth is the viewport's, not the
	// eye's: the fog does not see it)
	if (DX8Wrapper::Get_Fog_Enable()) shader.Set_Fog_Func(ShaderClass::FOG_ENABLE);
	ShaderClass textured = shader;
	textured.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Apply_Render_State_Changes();
	// the depth test itself: the shader sets the compare, not whether the test is on (a pass before may have left it off)
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
	static const Bool s_traceZ = getenv("ZHE_TRACE") != nullptr;
	static UnsignedInt s_zCalls = 0;
	if (s_traceZ && (s_zCalls++ % 600) == 0 && DX8Wrapper::_Get_D3D_Device8() != nullptr) {
		DWORD zEnable = 0, zFunc = 0, zWrite = 0;
		D3DVIEWPORT8 vp;
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_ZENABLE, &zEnable);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_ZFUNC, &zFunc);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
		DX8Wrapper::_Get_D3D_Device8()->GetViewport(&vp);
		DWORD fogOn = 0, fogColour = 0, fogStart = 0, fogEnd = 0, fogVertex = 0, fogTable = 0, rangeFog = 0;
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGENABLE, &fogOn);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGCOLOR, &fogColour);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGSTART, &fogStart);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGEND, &fogEnd);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGVERTEXMODE, &fogVertex);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_FOGTABLEMODE, &fogTable);
		DX8Wrapper::_Get_D3D_Device8()->GetRenderState(D3DRS_RANGEFOGENABLE, &rangeFog);
		fprintf(stderr, "[WORLD] horizon depth: zenable %lu func %lu write %lu, viewport %lu,%lu %lux%lu z %.3f..%.3f; fog wrapper %d "
			"device %lu colour %06lX %.0f..%.0f vertex %lu table %lu range %lu; edge colour %d mask %.0fx%.0f\n",
			(unsigned long)zEnable, (unsigned long)zFunc, (unsigned long)zWrite, (unsigned long)vp.X, (unsigned long)vp.Y,
			(unsigned long)vp.Width, (unsigned long)vp.Height, vp.MinZ, vp.MaxZ, (Int)DX8Wrapper::Get_Fog_Enable(),
			(unsigned long)fogOn, (unsigned long)(fogColour & 0xFFFFFF), *(float *)&fogStart, *(float *)&fogEnd,
			(unsigned long)fogVertex, (unsigned long)fogTable, (unsigned long)rangeFog, (Int)s_edgeColourReady, s_edgeMaskW, s_edgeMaskH);
	}
	// the clouds' shadows (stage 1, over the satellite picture), mapped from the camera-space position like the edge band
	Real shSu = 0.0f, shOu = 0.0f, shOv = 0.0f;
	TextureClass *const shadowTex = cloudShadowFor(shSu, shOu, shOv);
	D3DXMATRIX shInvView;
	if (shadowTex != nullptr) {
		Matrix4x4 view;
		DX8Wrapper::_Get_DX8_Transform(D3DTS_VIEW, view);
		float det = 0.0f;
		D3DXMatrixInverse(&shInvView, &det, (const D3DXMATRIX *)&view);
	}
	// the water's colour from here, and how much of it there is at this height
	Real coat = 0.0f;
	{
		const Real upm = s_cloudUpm > 0.0f ? s_cloudUpm : 4.0f;
		const Real up = s_deckGroundSet ? eye.Z - s_deckGround : eye.Z;
		const Real metres = up / upm;
		coat = 1.0f - smooth01(kWaterFrom, kWaterTo, metres);
		if (coat > 0.0f && !gxWaterFarColour(up, s_waterRgb)) coat = 0.0f;
	}
	// the far level first, then the near one over it
	for (Int l = LEVELS - 1; l >= 0; --l) {
		Level &lv = s_levels[l];
		if (!lv.ready || lv.vb == nullptr) continue;
		const Real ox = (lv.ccx - s_winCx) * s_chunkUnits, oy = (lv.ccy - s_winCy) * s_chunkUnits;
		const Real spacing = lv.step * cellUnits();
		const Int h = (lv.n - 1) / 2;
		const Int ci = (Int)floorf((eye.X - ox) / spacing) + h, cj = (Int)floorf((eye.Y - oy) / spacing) + h;
		const Int holeKey = holeKeyOf(l);
		if (ci != lv.camI || cj != lv.camJ || holeKey != lv.holeKey || lv.ib.empty()) layOrder(lv, ci, cj, l);
		Matrix3D tm(1);
		tm.Set_Translation(Vector3(ox, oy, 0.0f));
		DX8Wrapper::Set_Transform(D3DTS_WORLD, tm);
		// ZeroHourEarth 27/11/2026: its satellite picture, lit by the vertices' light (alpha, half: MODULATE2X). A level whose
		// own picture has not come yet (a new place: its grid came first) takes a coarser level's, mapped onto it by the
		// texture transform - a picture from above rather than the land cover's colours
		const Level *src = nullptr;
		if (!s_satOff) {
			for (Int c = l; c < LEVELS && src == nullptr; ++c) if (satFits(s_levels[c])) src = &s_levels[c];
		}
		const Bool sat = src != nullptr;
		const Bool shadows = sat && shadowTex != nullptr;
		DX8Wrapper::Set_Shader(sat ? textured : shader);
		DX8Wrapper::Set_Texture(0, sat ? src->sat : nullptr);
		DX8Wrapper::Set_Texture(1, shadows ? shadowTex : nullptr);
		DX8Wrapper::Apply_Render_State_Changes();
		// the picture on its stage, the clouds' shadows on theirs: for the land, and again for its water
		const auto mapPicture = [&]() {
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
			if (src != &lv) {
				// u on src = a * u on this level + b (each spans its own grid's vertices; positions from the window's origin)
				const Real spL = lv.step * cellUnits(), spC = src->step * cellUnits();
				const Real hL = (Real)((lv.n - 1) / 2), hC = (Real)((src->n - 1) / 2);
				const Real spanL = (lv.n - 1) * spL, spanC = (src->n - 1) * spC;
				const Real x0L = (lv.ccx - s_winCx) * s_chunkUnits - hL * spL, y0L = (lv.ccy - s_winCy) * s_chunkUnits - hL * spL;
				const Real x0C = (src->ccx - s_winCx) * s_chunkUnits - hC * spC, y0C = (src->ccy - s_winCy) * s_chunkUnits - hC * spC;
				D3DXMATRIX m;
				memset(&m, 0, sizeof(m));
				m._11 = spanL / spanC; m._22 = spanL / spanC;
				m._31 = (x0L - x0C) / spanC; m._32 = (y0L - y0C) / spanC;		// a 2-element coordinate's translation row
				m._33 = 1.0f; m._44 = 1.0f;
				DX8Wrapper::_Set_DX8_Transform(D3DTS_TEXTURE0, *(const Matrix4x4 *)&m);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
			} else {
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
			}
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			if (shadows) {
				// the picture times the shadow (its texels: 1 in the sun, darker under a cloud), the alpha as it was
				setPlaneMap(1, shInvView, shSu, shOu, shSu, shOv);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLORARG2, D3DTA_TEXTURE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
				DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			}
		};
		if (sat) {
			mapPicture();
			static const Bool s_satDebug = getenv("ZHE_SATDEBUG") != nullptr;		// the picture alone (a test aid)
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, s_satDebug ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE2X);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE | D3DTA_ALPHAREPLICATE);
			// solid (the picture's alpha is its water)
			DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, 0xFFFFFFFFu);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		} else {
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		}
		if (fading) {
			// the fade's alpha from the texture factor (the vertices' alpha is their light); the colour as drawn above
			DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, fadeAlpha << 24);
			if (!sat) {
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			}
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		}
		{
			// ZHE_LEVELTINT=1: a test aid - each level in one flat colour (0 red, 1 blue, the rest green)
			static const Bool s_tint = getenv("ZHE_LEVELTINT") != nullptr;
			if (s_tint) {
				const UnsignedInt c = (fading ? fadeAlpha << 24 : 0xFF000000u) | (l == 0 ? 0xFF0000u : l == 1 ? 0x0000FFu : 0x00FF00u);
				DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, c);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
				DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
				DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			}
		}
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, fading ? D3DZB_FALSE : D3DZB_TRUE);
		{
			// ZHE_FARDBG=1: a test aid - no stencil test for the far land; =2: no depth test either
			static const Int s_farDbg = getenv("ZHE_FARDBG") != nullptr ? atoi(getenv("ZHE_FARDBG")) : 0;
			if (s_farDbg >= 1) DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, FALSE);
			if (s_farDbg == 2) DX8Wrapper::Set_DX8_Render_State(D3DRS_ZFUNC, D3DCMP_ALWAYS);
		}
		DX8Wrapper::Set_Vertex_Buffer(lv.vb);
		for (size_t p = 0; p < lv.ib.size(); ++p) {
			if (lv.ib[p] == nullptr || lv.ibCount[p] < 3) continue;
			DX8Wrapper::Set_Index_Buffer(lv.ib[p], 0);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(lv.ibCount[p] / 3), 0, (unsigned short)(lv.n * lv.n));
		}
		// its water: the same land once more in the water's one colour, as much of it as the picture's alpha says (THE WATER)
		if (!sat || !src->satWater || coat <= 0.004f) continue;
		ShaderClass wet = textured;
		wet.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
		wet.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);
		DX8Wrapper::Set_Shader(wet);
		DX8Wrapper::Apply_Render_State_Changes();
		mapPicture();
		UnsignedInt factor = (UnsignedInt)(coat * (fading ? clamp01(overlay) : 1.0f) * 255.0f + 0.5f) << 24;
		for (Int c = 0; c < 3; ++c) factor |= (UnsignedInt)(clamp01(s_waterRgb[c] / 255.0f) * 255.0f + 0.5f) << (16 - 8 * c);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, factor);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, fading ? D3DZB_FALSE : D3DZB_TRUE);
		for (size_t p = 0; p < lv.ib.size(); ++p) {
			if (lv.ib[p] == nullptr || lv.ibCount[p] < 3) continue;
			DX8Wrapper::Set_Index_Buffer(lv.ib[p], 0);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(lv.ibCount[p] / 3), 0, (unsigned short)(lv.n * lv.n));
		}
	}
	// what the satellite (and the fade) set up must not stay for the next pass
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	if (fading) DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
	if (widened) {
		rinfo.Camera.Set_Clip_Planes(zNear, zFar);
		rinfo.Camera.Apply();
	}
}

void drawAfterScene(CameraClass &camera)
{
	collect();
	if (!s_active || (!s_levels[0].ready && !s_levels[1].ready)) return;
	// the far depth, as the sky's draw does (W3DWater): MinZ = MaxZ = 1, so its LEQUAL test passes only where nothing
	// was drawn, through the Renderer seam every viewport goes through
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	if (dev == nullptr || FAILED(dev->GetViewport(&saved))) return;
	TheDX8MeshRenderer.Flush();
	const RenderViewport savedVp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
	RenderViewport farVp = savedVp;
	farVp.min_z = 1.0f;
	farVp.max_z = 1.0f;
	{
		// ZHE_FARDBG=7: a test aid - the depth cleared before the far land
		static const Bool s_clearZ = getenv("ZHE_FARDBG") != nullptr && atoi(getenv("ZHE_FARDBG")) == 7;
		if (s_clearZ) dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
	}
	drawLevels(camera, camera.Get_Position(), farVp);
	Renderer::Set_Viewport(savedVp);
}

void drawLandDepth(CameraClass &camera, Real drop)
{
	if (!s_active) return;
	camera.Apply();		// (its own viewport, its transforms)
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetOpaqueSolidShader;
	shader.Set_Color_Mask(ShaderClass::COLOR_WRITE_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	for (Int l = 1; l >= 0; --l) {		// (20 km each way: no real building is farther)
		Level &lv = s_levels[l];
		if (!lv.ready || lv.vb == nullptr) continue;
		Matrix3D tm(1);
		tm.Set_Translation(Vector3((lv.ccx - s_winCx) * s_chunkUnits, (lv.ccy - s_winCy) * s_chunkUnits, -drop));
		DX8Wrapper::Set_Transform(D3DTS_WORLD, tm);
		DX8Wrapper::Set_Vertex_Buffer(lv.vb);
		DX8Wrapper::Apply_Render_State_Changes();
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
		for (size_t p = 0; p < lv.ib.size(); ++p) {		// (laid by this frame's drawLevels)
			if (lv.ib[p] == nullptr || lv.ibCount[p] < 3) continue;
			DX8Wrapper::Set_Index_Buffer(lv.ib[p], 0);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(lv.ibCount[p] / 3), 0, (unsigned short)(lv.n * lv.n));
		}
	}
}

static CameraClass *s_armedFarCamera = nullptr;
static CameraClass *s_cloudsDrawnFor = nullptr;		// the clouds went in with the far land, before the smoke
static Bool eyeBelowDeck(CameraClass &camera);

void armFarLand(CameraClass *camera)
{
	s_armedFarCamera = camera;
	s_cloudsDrawnFor = nullptr;
}

void drawArmedHouses(CameraClass *camera)
{
	if (s_armedFarCamera != nullptr && camera == s_armedFarCamera) {
		GXFarHouses::draw(*camera);
		GXPowerLines::draw(*camera);		// (17/12/2026: see-through, after the opaque houses)
	}
}

void drawArmedFarLand(CameraClass *camera)
{
	GXDrawCost::Scope gxDrawCost(GXDrawCost::HORIZON);	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG
	if (s_armedFarCamera == nullptr || (camera != nullptr && camera != s_armedFarCamera)) return;
	CameraClass *cam = s_armedFarCamera;
	s_armedFarCamera = nullptr;
	GXFarHouses::sceneEnds();
	drawGroundShadows(*cam);
	drawAfterScene(*cam);
	// the cloud deck too, from under it (the owner, 28/11/2026: the clouds over a nuke's smoke): the smoke is nearer then,
	// and it writes no depth - drawn after the clouds it covers them. From above the deck it is the clouds that are
	// nearer: they stay after the scene (W3DView, drawCloudsAfterScene)
	if (eyeBelowDeck(*cam)) {
		drawClouds(*cam);
		s_cloudsDrawnFor = cam;
	}
	// the real buildings that are no object now (after the clouds: those fill what no depth was written to, the sky behind a tower)
	if (s_active) GXFarBuildings::drawNear(*cam);
}

void drawCloudsAfterScene(CameraClass &camera)
{
	GXDrawCost::Scope gxDrawCost(GXDrawCost::HORIZON);	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG
	if (s_cloudsDrawnFor == &camera) { s_cloudsDrawnFor = nullptr; return; }
	drawClouds(camera);
}

// the far view's heights (world units above the ground under the camera). Measured at Poltar, a 6.4 km window: at 7500
// the detailed view draws in ~29 ms; at the 13,000 of the Debug menu's ceiling ~38 ms here, ~100 ms on the owner's PC.
// 27/11/2026 (the owner): no switch - from kFarFadeFrom up the far land is drawn over the scene, more of it with the
// height, and from kFarViewFull up alone. (The owner, again: gentler - 7500..9000 smoothstep -> 6000..10500 smootherstep,
// flat at both ends: it starts and ends without a visible edge.)
// (6/12/2026, the owner: up at ~4.4 km) setFarViewHigh: 12,000..18,000 - the detailed window drawn that high is the
// game's dearest frame (an option, GXWorldSettings::farViewHigh)
static Real kFarFadeFrom = 6000.0f, kFarViewFull = 10500.0f;
static Real s_farLast = 0.0f;		// farViewAmount's last answer (the clouds of the passage follow it)
static Real s_aboveGround = -1.0f;	// farViewAmount's height above the ground (the cloud deck's ground under the eye)
static Real s_passage = -9.0f;			// where the eye is in the far view's band: 0 its start, 1 where it is whole (the passage's clouds)

Real farViewLast()
{
	return s_active ? s_farLast : 0.0f;
}

// ------------------------------------------------------------------------------------------------ the cloud passage
// THE CLOUD PASSAGE (27/11/2026, the owner: "through the clouds, the smoothest"): while the far view fades in or out,
// the screen goes through a cloud layer - thickest halfway (where the scene gives way to the satellite picture), clear
// at both ends; two layers of a cloud texture made here (tileable fbm noise, white, its alpha the cloud), moving with
// the camera and growing with the height, so rising reads as flying up through them. 2D, after the 3D view.
static Image *s_cloudImage = nullptr;
static TextureClass *s_cloudTex = nullptr;
static const Int kCloudTex = 512;

static Real cloudNoise(const std::vector<Real> &lattice, Int period, Real x, Real y)
{
	const Int x0 = (Int)floorf(x), y0 = (Int)floorf(y);
	const Real fx = x - x0, fy = y - y0;
	const Real sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
	auto at = [&](Int i, Int j) { return lattice[(size_t)(((j % period) + period) % period) * period + (((i % period) + period) % period)]; };
	const Real a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
	return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
}

static Bool makeClouds()
{
	if (s_cloudImage != nullptr) return TRUE;
	// fbm of value noise, every octave tiling the texture (its lattice period divides it)
	std::vector<Real> field((size_t)kCloudTex * kCloudTex, 0.0f);
	UnsignedInt seed = 0x9E3779B9u;
	Real amp = 0.5f, total = 0.0f;
	for (Int octave = 0, period = 4; octave < 6; ++octave, period *= 2, amp *= 0.5f) {
		std::vector<Real> lattice((size_t)period * period);
		for (size_t k = 0; k < lattice.size(); ++k) { seed = seed * 1664525u + 1013904223u; lattice[k] = (Real)(seed >> 8) / 16777216.0f; }
		const Real scale = (Real)period / (Real)kCloudTex;
		for (Int y = 0; y < kCloudTex; ++y)
			for (Int x = 0; x < kCloudTex; ++x)
				field[(size_t)y * kCloudTex + x] += amp * cloudNoise(lattice, period, x * scale, y * scale);
		total += amp;
	}
	s_cloudTex = MSGNEW("TextureClass") TextureClass(kCloudTex, kCloudTex, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_1);
	SurfaceClass *surf = s_cloudTex != nullptr ? s_cloudTex->Get_Surface_Level() : nullptr;
	if (surf == nullptr) { REF_PTR_RELEASE(s_cloudTex); return FALSE; }
	int pitch = 0;
	unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
	if (bits != nullptr) {
		for (Int y = 0; y < kCloudTex; ++y) {
			UnsignedInt *row = (UnsignedInt *)(bits + (size_t)y * pitch);
			for (Int x = 0; x < kCloudTex; ++x) {
				const Real n = field[(size_t)y * kCloudTex + x] / total;
				Real a = clamp01((n - 0.38f) / 0.30f);
				a = a * a * (3.0f - 2.0f * a);
				const UnsignedInt shade = (UnsignedInt)(205.0f + 50.0f * clamp01((n - 0.35f) / 0.4f));
				row[x] = ((UnsignedInt)(a * 255.0f + 0.5f) << 24) | (shade << 16) | (shade << 8) | (shade > 250 ? 255 : shade + 5);
			}
		}
		surf->Unlock();
	}
	REF_PTR_RELEASE(surf);
	if (bits == nullptr) { REF_PTR_RELEASE(s_cloudTex); return FALSE; }
	s_cloudImage = newInstance(Image);
	// half a texel in from each edge: the filter never reaches past it (clamped there, a tile's edge showed as a seam)
	const Real half = 0.5f / kCloudTex;
	Region2D uv;
	uv.lo.x = half; uv.lo.y = half; uv.hi.x = 1.0f - half; uv.hi.y = 1.0f - half;
	s_cloudImage->setStatus(IMAGE_STATUS_RAW_TEXTURE);
	s_cloudImage->setRawTextureData(s_cloudTex);
	s_cloudImage->setUV(&uv);
	s_cloudImage->setTextureWidth(kCloudTex);
	s_cloudImage->setTextureHeight(kCloudTex);
	ICoord2D size;
	size.x = size.y = kCloudTex;
	s_cloudImage->setImageSize(&size);
	return TRUE;
}

// ------------------------------------------------------------------------------------------------ THE CLOUDS
// (GXHorizon.h) One cloud field, tileable, kCloudTileM a side: its thickness T (0..1 of the deck's) at each texel - an
// fbm of value noise, its coordinates warped by two slower fields (billows, not blobs), above a threshold of the cover,
// raised to a power under 1 (steep sides, a rounded top). Slice k of kCloudSlices, at (k + 0.5) / N of the deck up,
// holds where T reaches it; its colour is the sun's light left after the cloud between it and the sun (a march toward
// the sun through T) plus the ambient, less deep inside a column - tops bright, sides and bases grey. All of it on a
// thread of its own (~0.3 s); the game thread uploads a texture a frame.
#if defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
static const Int kCloudSlices = 4, kCloudSize = 256;		// the iPad: half the fill (its GPU's dearest part) and a quarter of the memory
#else
static const Int kCloudSlices = 8, kCloudSize = 512;		// 8 x 1.4 MB with their mips
#endif
static const Int kCloudSmall = 256;										// the shadow and the erosion fields
static const Real kCloudTileM = 16000.0f;							// metres a tile of the field
static const Real kErosionScale = 0.31f;							// the erosion field's tile / the cloud field's
static const Int kDeckGrid = 41;											// the deck's mesh: vertices a side
static const Real kDeckRadiusM = 50000.0f;						// metres round the eye

struct CloudParams
{
	Int cover;
	Real sun[3], sunCol[3], amb[3];
	Real tileUnits, baseUnits, thickUnits;
	Bool same(const CloudParams &o) const
	{
		if (cover != o.cover || fabsf(tileUnits - o.tileUnits) > 1.0f || fabsf(baseUnits - o.baseUnits) > 1.0f ||
				fabsf(thickUnits - o.thickUnits) > 1.0f) return FALSE;
		for (Int c = 0; c < 3; ++c)
			if (fabsf(sun[c] - o.sun[c]) > 0.01f || fabsf(sunCol[c] - o.sunCol[c]) > 0.01f || fabsf(amb[c] - o.amb[c]) > 0.01f) return FALSE;
		return TRUE;
	}
};
typedef std::vector<std::vector<UnsignedInt> > CloudMips;		// level 0 (0xAARRGGBB, rows south to north), then halves
struct CloudSet
{
	CloudParams p;
	CloudMips slice[kCloudSlices];
	CloudMips shadow, erosion;
	std::vector<float> thick;		///< T, kCloudSize^2 (the veil reads it on the game thread)
};

static std::mutex s_cloudLock;					// s_cloudDone, s_cloudRunning, s_cloudWanted, s_cloudNext
static std::thread s_cloudThread;
static CloudSet *s_cloudDone = nullptr;		// made, not taken yet
static Bool s_cloudRunning = FALSE;
static Bool s_cloudWanted = FALSE;				// a newer one asked while one is made
static CloudParams s_cloudNext;
static CloudParams s_cloudAsked;					// the game thread's last request
static Bool s_cloudAskedAny = FALSE;
// the game thread's
static Int s_cloudCover = 0;
static TextureClass *s_sliceTex[kCloudSlices] = {};
static TextureClass *s_shadowTex = nullptr, *s_erosionTex = nullptr;
static std::vector<float> s_thick;
static CloudParams s_shown;
static Bool s_cloudReady = FALSE;
static CloudSet *s_uploading = nullptr;
static Int s_uploadStep = 0;
static TextureClass *s_newTex[kCloudSlices + 2] = {};
static DX8VertexBufferClass *s_deckVb = nullptr;
static DX8IndexBufferClass *s_deckIb = nullptr;
static Int s_deckIndices = 0;
static Real s_deckBuiltRadius = 0.0f, s_deckBuiltEarth = 0.0f, s_deckBuiltTile = 0.0f;
static Real s_deckEarthR = 2.55e7f, s_deckRadius = 200000.0f;
static Real s_windU = 34.0f, s_windV = 13.0f;	// world units a second (9 m/s from the west-south-west)
static Real s_veil = 0.0f, s_veilH = 0.0f;			// drawClouds -> drawCloudPassage: how much of the eye is in a cloud
static Real s_audioVeil = 0.0f;									// the same, kept for the sound (audioAltitude; drawCloudPassage)
static Real s_audioUpm = 4.0f;									// world units a metre, clear skies too (setClouds; audioAltitude)
static UnsignedInt s_veilRgb = 0x00E6EBF0u;
static Real s_cloudVis = 1.0f;		// the deck and its shadows: less of them from orbit (drawFarView, THE GLOBE)
static const Bool s_cloudsOff = getenv("ZHE_CLOUDS") != nullptr && getenv("ZHE_CLOUDS")[0] == '0';

static inline Real smooth01(Real e0, Real e1, Real x)
{
	const Real t = clamp01((x - e0) / (e1 - e0));
	return t * t * (3.0f - 2.0f * t);
}

static inline double cloudFrac(double v) { return v - floor(v); }

/** The wind's travel so far (world units): one clock for the deck and its shadows. */
static void cloudWind(double &wx, double &wy, double &secs)
{
	static const std::chrono::steady_clock::time_point s_start = std::chrono::steady_clock::now();
	secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count();
	wx = secs * s_windU;
	wy = secs * s_windV;
}

static void fillLattice(std::vector<Real> &lattice, Int period, UnsignedInt &seed)
{
	lattice.resize((size_t)period * period);
	for (size_t k = 0; k < lattice.size(); ++k) { seed = seed * 1664525u + 1013904223u; lattice[k] = (Real)(seed >> 8) / 16777216.0f; }
}

static CloudMips cloudMips(std::vector<UnsignedInt> &level0, Int size)
{
	CloudMips mips;
	mips.push_back(std::vector<UnsignedInt>());
	mips.back().swap(level0);
	for (Int s = size / 2; s >= 1; s /= 2) {
		const std::vector<UnsignedInt> &up = mips.back();
		const Int us = s * 2;
		std::vector<UnsignedInt> down((size_t)s * s);
		for (Int y = 0; y < s; ++y)
			for (Int x = 0; x < s; ++x) {
				const UnsignedInt q[4] = { up[(size_t)(2 * y) * us + 2 * x], up[(size_t)(2 * y) * us + 2 * x + 1],
					up[(size_t)(2 * y + 1) * us + 2 * x], up[(size_t)(2 * y + 1) * us + 2 * x + 1] };
				UnsignedInt out = 0;
				for (Int sh = 0; sh < 32; sh += 8) {
					UnsignedInt sum = 0;
					for (Int i = 0; i < 4; ++i) sum += (q[i] >> sh) & 255;
					out |= ((sum + 2) / 4) << sh;
				}
				down[(size_t)y * s + x] = out;
			}
		mips.push_back(std::vector<UnsignedInt>());
		mips.back().swap(down);
	}
	return mips;
}

static inline UnsignedInt packRgb(Real r, Real g, Real b)
{
	return ((UnsignedInt)(clamp01(r) * 255.0f + 0.5f) << 16) | ((UnsignedInt)(clamp01(g) * 255.0f + 0.5f) << 8) |
		(UnsignedInt)(clamp01(b) * 255.0f + 0.5f);
}

static Real cloudNoise(const std::vector<Real> &lattice, Int period, Real x, Real y);

/** The worker's part: the field, the slices, the shadow and the erosion for these params. */
static CloudSet *makeCloudSet(const CloudParams &p)
{
	const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
	const Int S = kCloudSize, N = kCloudSlices;
	CloudSet *set = new CloudSet;
	set->p = p;
	UnsignedInt seed = 0x2545F491u;
	const Int kOct = 6;
	std::vector<Real> lat[kOct];
	Int per[kOct];
	for (Int o = 0; o < kOct; ++o) { per[o] = 4 << o; fillLattice(lat[o], per[o], seed); }
	std::vector<Real> warp[4];
	const Int warpPer[4] = { 4, 8, 4, 8 };
	for (Int w = 0; w < 4; ++w) fillLattice(warp[w], warpPer[w], seed);
	// the cover: the field's threshold and the width of its edge (few ~20 % of the sky, scattered ~40 %, overcast ~90 %)
	// (a power near 1: round domes - a low one makes mesas whose slices stack into contour lines at the edge)
	const Real c = p.cover == 1 ? 0.585f : p.cover == 2 ? 0.54f : 0.42f;		// (the owner: few was too thin)
	const Real width = p.cover == 3 ? 0.30f : 0.26f;
	const Real power = p.cover == 3 ? 0.70f : 0.95f;
	std::vector<float> &T = set->thick;
	T.resize((size_t)S * S);
	for (Int y = 0; y < S; ++y)
		for (Int x = 0; x < S; ++x) {
			const Real fx = (Real)x / S, fy = (Real)y / S;
			const Real wx = (cloudNoise(warp[0], 4, fx * 4, fy * 4) * 0.67f + cloudNoise(warp[1], 8, fx * 8, fy * 8) * 0.33f - 0.5f) * 0.09f;
			const Real wy = (cloudNoise(warp[2], 4, fx * 4, fy * 4) * 0.67f + cloudNoise(warp[3], 8, fx * 8, fy * 8) * 0.33f - 0.5f) * 0.09f;
			const Real gx = fx + wx, gy = fy + wy;
			Real n = 0.0f, amp = 0.5f, total = 0.0f;
			for (Int o = 0; o < kOct; ++o, amp *= 0.5f) { n += amp * cloudNoise(lat[o], per[o], gx * per[o], gy * per[o]); total += amp; }
			n /= total;
			T[(size_t)y * S + x] = powf(clamp01((n - c) / width), power);
		}
	auto tAt = [&](Real x, Real y) {
		const Int x0 = (Int)floorf(x), y0 = (Int)floorf(y);
		const Real ax = x - x0, ay = y - y0;
		auto at = [&](Int i, Int j) { return T[(size_t)(((j % S) + S) % S) * S + (((i % S) + S) % S)]; };
		const Real a = at(x0, y0), b = at(x0 + 1, y0), cc = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
		return (a + (b - a) * ax) + ((cc + (d - cc) * ax) - (a + (b - a) * ax)) * ay;
	};
	// toward the sun: a step of the march is 0.15 of the deck up and this many texels along the sun's bearing
	const Real sz = p.sun[2] > 0.15f ? p.sun[2] : 0.15f;
	const Real sxy = sqrtf(p.sun[0] * p.sun[0] + p.sun[1] * p.sun[1]);
	const Real dirx = sxy > 1e-4f ? p.sun[0] / sxy : 0.0f, diry = sxy > 1e-4f ? p.sun[1] / sxy : 0.0f;
	const Real texelsPerThick = p.thickUnits / (p.tileUnits / S);
	const Real stepUp = 0.15f, stepTexels = stepUp * texelsPerThick * sxy / sz;
	// the sky's own blue in the shadowed sides, as bright as the ambient
	const Real ambL = (p.amb[0] + p.amb[1] + p.amb[2]) / 3.0f;
	const Real sky[3] = { 0.07f * ambL / 0.35f, 0.09f * ambL / 0.35f, 0.14f * ambL / 0.35f };
	for (Int k = 0; k < N; ++k) {
		// each slice half see-through with a wide soft rim: a core builds up through the stack, an edge never shows a
		// slice's outline (an opaque slice reads as a terrace)
		const Real h = (k + 0.5f) / N, e = 0.5f / N;
		const Real lo = h - e - 0.18f > 0.0f ? h - e - 0.18f : 0.0f;
		const Real aMax = N >= 8 ? 0.42f : 0.62f;
		std::vector<UnsignedInt> img((size_t)S * S);
		for (Int y = 0; y < S; ++y)
			for (Int x = 0; x < S; ++x) {
				const Real t = T[(size_t)y * S + x];
				const Real a = smooth01(lo, h + e, t) * aMax;
				Real od = 0.0f;
				for (Int j = 1; j <= 6; ++j) {
					const Real z = h + stepUp * j;
					if (z >= 1.0f) break;
					od += clamp01((tAt(x + dirx * stepTexels * j, y + diry * stepTexels * j) - z) * 4.0f);
				}
				const Real light = expf(-od * 0.8f);
				const Real ao = 1.0f - 0.5f * clamp01((t - h) / 0.45f);		// deep in a column: seen only through its sides
				Real rgb[3];
				for (Int ch = 0; ch < 3; ++ch)
					rgb[ch] = p.amb[ch] * 0.85f * (0.45f + 0.55f * ao) + p.sunCol[ch] * light * 0.9f * (0.7f + 0.3f * ao) + sky[ch] * ao;
				img[(size_t)y * S + x] = ((UnsignedInt)(a * 255.0f + 0.5f) << 24) | packRgb(rgb[0], rgb[1], rgb[2]);
			}
		set->slice[k] = cloudMips(img, S);
	}
	// the shadow: 1 in the sun, down to 0.5 under a thick cloud (the land times it)
	{
		const Int s = kCloudSmall, f = S / s;
		std::vector<UnsignedInt> img((size_t)s * s);
		for (Int y = 0; y < s; ++y)
			for (Int x = 0; x < s; ++x) {
				Real t = 0.0f;
				for (Int j = 0; j < f; ++j) for (Int i = 0; i < f; ++i) t += T[(size_t)(y * f + j) * S + x * f + i];
				t /= (Real)(f * f);
				const Real shade = 1.0f - 0.45f * smooth01(0.0f, 0.22f, t);		// a thin cloud shades too
				// (the alpha the same: drawGroundShadows blends by it)
			img[(size_t)y * s + x] = ((UnsignedInt)(shade * 255.0f + 0.5f) << 24) | packRgb(shade, shade, shade * 1.02f);
			}
		set->shadow = cloudMips(img, s);
	}
	// the erosion: its alpha added (signed: 0.5 is nothing) to a slice's, so it eats the edges and leaves the cores
	{
		const Int s = kCloudSmall;
		std::vector<Real> el[4];
		const Int ep[4] = { 4, 8, 16, 32 };
		for (Int o = 0; o < 4; ++o) fillLattice(el[o], ep[o], seed);
		std::vector<UnsignedInt> img((size_t)s * s);
		for (Int y = 0; y < s; ++y)
			for (Int x = 0; x < s; ++x) {
				const Real fx = (Real)x / s, fy = (Real)y / s;
				Real n = 0.0f, amp = 0.5f, total = 0.0f;
				for (Int o = 0; o < 4; ++o, amp *= 0.5f) { n += amp * cloudNoise(el[o], ep[o], fx * ep[o], fy * ep[o]); total += amp; }
				n /= total;
				// only ever down (at most 0.5 - 0.22): above 0.5 it would lay a haze between the clouds
				const Real e = 0.5f - 0.22f * smooth01(0.42f, 0.68f, n);
				img[(size_t)y * s + x] = ((UnsignedInt)(e * 255.0f + 0.5f) << 24) | 0x00FFFFFFu;
			}
		set->erosion = cloudMips(img, s);
	}
	fprintf(stderr, "[WORLD] clouds: cover %d, %d slices of %d px made in %.0f ms\n", p.cover, N, S,
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
	return set;
}

static void cloudThreadMain(CloudParams p)
{
	for (;;) {
		CloudSet *set = makeCloudSet(p);
		std::lock_guard<std::mutex> lock(s_cloudLock);
		delete s_cloudDone;
		s_cloudDone = set;
		if (s_cloudWanted) { p = s_cloudNext; s_cloudWanted = FALSE; continue; }
		s_cloudRunning = FALSE;
		return;
	}
}

/** Waits for the cloud thread when the program ends (a static's destructor). */
struct CloudOwner
{
	~CloudOwner()
	{
		if (s_cloudThread.joinable()) s_cloudThread.join();
		delete s_cloudDone;
		s_cloudDone = nullptr;
	}
} s_cloudOwner;

static TextureClass *uploadCloudMips(const CloudMips &mips, Int size)
{
	TextureClass *t = NEW_REF(TextureClass, ((unsigned)size, (unsigned)size, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_ALL,
		TextureClass::POOL_MANAGED, false, false));
	if (t == nullptr) return nullptr;
	t->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
	t->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
	// level by level (as collectSat: the count is not known for MIP_LEVELS_ALL)
	for (unsigned int m = 0; m < mips.size(); ++m) {
		SurfaceClass *surf = t->Get_Surface_Level(m);
		if (surf == nullptr) { if (m == 0) REF_PTR_RELEASE(t); break; }
		const Int s = size >> m;
		int pitch = 0;
		unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
		if (bits != nullptr) {
			for (Int y = 0; y < s; ++y) memcpy(bits + (size_t)y * pitch, &mips[m][(size_t)y * s], (size_t)s * 4);
			surf->Unlock();
		}
		REF_PTR_RELEASE(surf);
		if (bits == nullptr) { REF_PTR_RELEASE(t); break; }
	}
	return t;
}

/** A finished set onto the GPU, a texture a frame (8 slices of 1.4 MB at once would be a hitch); the old one is drawn
until the new one is whole. */
static void collectClouds()
{
	if (s_uploading == nullptr) {
		std::lock_guard<std::mutex> lock(s_cloudLock);
		s_uploading = s_cloudDone;
		s_cloudDone = nullptr;
		s_uploadStep = 0;
	}
	if (s_uploading == nullptr) return;
	const Int step = s_uploadStep++;
	if (step < kCloudSlices) s_newTex[step] = uploadCloudMips(s_uploading->slice[step], kCloudSize);
	else if (step == kCloudSlices) s_newTex[step] = uploadCloudMips(s_uploading->shadow, kCloudSmall);
	else if (step == kCloudSlices + 1) s_newTex[step] = uploadCloudMips(s_uploading->erosion, kCloudSmall);
	if (step < kCloudSlices + 1) return;
	Bool ok = TRUE;
	for (Int i = 0; i < kCloudSlices + 2; ++i) ok = ok && s_newTex[i] != nullptr;
	if (ok) {
		for (Int k = 0; k < kCloudSlices; ++k) { REF_PTR_RELEASE(s_sliceTex[k]); s_sliceTex[k] = s_newTex[k]; s_newTex[k] = nullptr; }
		REF_PTR_RELEASE(s_shadowTex);
		s_shadowTex = s_newTex[kCloudSlices];
		REF_PTR_RELEASE(s_erosionTex);
		s_erosionTex = s_newTex[kCloudSlices + 1];
		s_newTex[kCloudSlices] = s_newTex[kCloudSlices + 1] = nullptr;
		s_thick.swap(s_uploading->thick);
		s_shown = s_uploading->p;
		s_cloudReady = TRUE;
	} else {
		fprintf(stderr, "[WORLD] clouds: a texture could not be made - not shown\n");
	}
	for (Int i = 0; i < kCloudSlices + 2; ++i) REF_PTR_RELEASE(s_newTex[i]);
	delete s_uploading;
	s_uploading = nullptr;
}

/** The deck's mesh: kDeckGrid^2 vertices round the eye (its middle), dropped by the Earth's curve, uv the world units
over the tile (the texture transform adds where the eye is and the wind), alpha down to none toward its rim. */
static void makeDeck()
{
	REF_PTR_RELEASE(s_deckVb);
	REF_PTR_RELEASE(s_deckIb);
	const Int G = kDeckGrid;
	const Real R = s_deckRadius, tile = s_shown.tileUnits;
	s_deckVb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)(G * G), DX8VertexBufferClass::USAGE_DEFAULT));
	{
		DX8VertexBufferClass::WriteLockClass lock(s_deckVb);
		VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
		if (v != nullptr)
			for (Int j = 0; j < G; ++j)
				for (Int i = 0; i < G; ++i, ++v) {
					const Real x = ((Real)i / (G - 1) * 2.0f - 1.0f) * R, y = ((Real)j / (G - 1) * 2.0f - 1.0f) * R;
					const Real d = sqrtf(x * x + y * y);
					const Real a = 1.0f - smooth01(0.6f * R, R, d);
					v->x = x; v->y = y; v->z = -d * d / (2.0f * s_deckEarthR);
					v->diffuse = ((UnsignedInt)(a * 255.0f + 0.5f) << 24) | 0x00FFFFFFu;
					v->u1 = x / tile; v->v1 = y / tile;
				}
	}
	s_deckIndices = (G - 1) * (G - 1) * 6;
	s_deckIb = NEW_REF(DX8IndexBufferClass, ((unsigned short)s_deckIndices, DX8IndexBufferClass::USAGE_DEFAULT));
	{
		DX8IndexBufferClass::WriteLockClass lock(s_deckIb);
		UnsignedShort *dst = lock.Get_Index_Array();
		if (dst != nullptr)
			for (Int j = 0; j < G - 1; ++j)
				for (Int i = 0; i < G - 1; ++i) {
					const UnsignedShort a = (UnsignedShort)(j * G + i), b = (UnsignedShort)(a + 1), c = (UnsignedShort)(a + G), d = (UnsignedShort)(a + G + 1);
					*dst++ = a; *dst++ = b; *dst++ = d;
					*dst++ = a; *dst++ = d; *dst++ = c;
				}
	}
	s_deckBuiltRadius = R; s_deckBuiltEarth = s_deckEarthR; s_deckBuiltTile = tile;
}

void setClouds(Int cover, const Look &look, Real unitsPerMetre)
{
	s_cloudCover = cover < 0 ? 0 : cover > 3 ? 3 : cover;
	s_audioUpm = unitsPerMetre > 0.0f ? unitsPerMetre : 4.0f;		// (before the clear sky's return: the sound needs it)
	fprintf(stderr, "[WORLD] clouds: %s\n", s_cloudCover == 0 ? "clear" : s_cloudCover == 1 ? "few" : s_cloudCover == 2 ? "scattered" : "overcast");
	if (s_cloudCover == 0 || s_cloudsOff) return;
	const Real upm = unitsPerMetre > 0.0f ? unitsPerMetre : 4.0f;
	s_cloudUpm = upm;
	CloudParams p;
	p.cover = s_cloudCover;
	Real sun[3] = { 0.40f, 0.30f, 0.87f };
	if (look.lights > 0) for (Int ch = 0; ch < 3; ++ch) sun[ch] = look.toSun[0][ch];
	const Real len = sqrtf(sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2]);
	for (Int ch = 0; ch < 3; ++ch) {
		p.sun[ch] = len > 1e-4f ? sun[ch] / len : (ch == 2 ? 1.0f : 0.0f);
		p.sunCol[ch] = look.lights > 0 ? clamp01(look.diffuse[0][ch]) : 0.8f;
		p.amb[ch] = clamp01(look.ambient[ch]);
	}
	p.tileUnits = kCloudTileM * upm;
	p.baseUnits = (p.cover == 3 ? 1700.0f : 1750.0f) * upm;
	p.thickUnits = (p.cover == 3 ? 400.0f : 600.0f) * upm;
	s_deckEarthR = look.earthRadius > 1.0f ? look.earthRadius : 6371000.0f * upm;
	s_deckRadius = kDeckRadiusM * upm;
	s_windU = 9.0f * 0.93f * upm;
	s_windV = 9.0f * 0.36f * upm;
	if (s_cloudAskedAny && s_cloudAsked.same(p)) return;
	s_cloudAsked = p;
	s_cloudAskedAny = TRUE;
	std::lock_guard<std::mutex> lock(s_cloudLock);
	if (s_cloudRunning) { s_cloudNext = p; s_cloudWanted = TRUE; return; }
	if (s_cloudThread.joinable()) s_cloudThread.join();		// done (it set s_cloudRunning off on its way out)
	s_cloudRunning = TRUE;
	s_cloudThread = std::thread(cloudThreadMain, p);
}

// ---- THE CLOUDS' SHADOWS ON THE WINDOW'S OWN GROUND
// The streamed ground is drawn by the game's terrain shaders, which know no clouds. Over it, after the scene: a sheet of
// kGroundGrid^2 vertices across the map's extent at the ground's height (each the highest of five samples round it) and
// kGroundLiftM up, that multiplies what is under it by the shadow texture - depth-tested, so a hill in front hides it.
// The heights are sampled a few rows a frame (a chunk that came in shows within a quarter of a second); a window shift
// samples them all at once (the vertex points only: ~4,000 height lookups). Things taller than the lift stick out of it
// in the sun (from up high: the tops of the tallest buildings).
static const Int kGroundGrid = 65;
static const Int kGroundRowsPerFrame = 4;
static const Real kGroundLiftM = 15.0f;
static DX8VertexBufferClass *s_gsVb = nullptr;
static DX8IndexBufferClass *s_gsIb = nullptr;
static std::vector<Real> s_gsZ;
static Real s_gsX0 = 0.0f, s_gsY0 = 0.0f, s_gsX1 = 0.0f, s_gsY1 = 0.0f;
static Int s_gsWinCx = 0x7FFFFFFF, s_gsWinCy = 0x7FFFFFFF;
static Int s_gsRow = 0;
static Bool s_gsDirty = TRUE;

/** How much of the shadows the window's ground shows: none near it, all from ~750 m up (the RTS camera zoomed out),
less as the far land takes over (it has its own). */
static Real groundShadowAmount()
{
	if (s_aboveGround < 0.0f) return 0.0f;
	return smooth01(1500.0f, 3000.0f, s_aboveGround) * (1.0f - s_farLast);
}

static void sampleGroundRow(Int j, Bool fine)
{
	const Int G = kGroundGrid;
	const Real cw = (s_gsX1 - s_gsX0) / (G - 1), ch = (s_gsY1 - s_gsY0) / (G - 1);
	const Real y = s_gsY0 + ch * j;
	for (Int i = 0; i < G; ++i) {
		const Real x = s_gsX0 + cw * i;
		Real z = TheTerrainLogic->getGroundHeight(x, y);
		if (fine) {
			// the land between the vertices may rise over the line between them: the highest of it near the vertex
			const Real hx = cw * 0.5f, hy = ch * 0.5f;
			const Real more[4] = { TheTerrainLogic->getGroundHeight(x - hx, y), TheTerrainLogic->getGroundHeight(x + hx, y),
				TheTerrainLogic->getGroundHeight(x, y - hy), TheTerrainLogic->getGroundHeight(x, y + hy) };
			for (Int k = 0; k < 4; ++k) z = more[k] > z ? more[k] : z;
		}
		Real &old = s_gsZ[(size_t)j * G + i];
		if (fabsf(z - old) > 0.5f) { old = z; s_gsDirty = TRUE; }
	}
}

void drawGroundShadows(CameraClass &camera)
{
	(void)camera;
	if (s_cloudsOff || !s_active || TheTerrainLogic == nullptr) return;
	const Real amount = groundShadowAmount();
	if (amount <= 0.004f) return;
	Real su = 0.0f, ou = 0.0f, ov = 0.0f;
	TextureClass *const tex = cloudShadowFor(su, ou, ov);
	if (tex == nullptr) return;
	Region3D ext;
	TheTerrainLogic->getExtent(&ext);
	if (ext.hi.x - ext.lo.x < 1.0f || ext.hi.y - ext.lo.y < 1.0f) return;
	const Int G = kGroundGrid;
	if (s_gsZ.size() != (size_t)G * G || ext.lo.x != s_gsX0 || ext.lo.y != s_gsY0 || ext.hi.x != s_gsX1 || ext.hi.y != s_gsY1 ||
			s_winCx != s_gsWinCx || s_winCy != s_gsWinCy) {
		s_gsX0 = ext.lo.x; s_gsY0 = ext.lo.y; s_gsX1 = ext.hi.x; s_gsY1 = ext.hi.y;
		s_gsWinCx = s_winCx; s_gsWinCy = s_winCy;
		s_gsZ.assign((size_t)G * G, -1.0e9f);
		for (Int j = 0; j < G; ++j) sampleGroundRow(j, FALSE);
		s_gsRow = 0;
	} else {
		for (Int r = 0; r < kGroundRowsPerFrame; ++r) { sampleGroundRow(s_gsRow, TRUE); s_gsRow = (s_gsRow + 1) % G; }
	}
	if (s_gsIb == nullptr) {
		s_gsIb = NEW_REF(DX8IndexBufferClass, ((unsigned short)((G - 1) * (G - 1) * 6), DX8IndexBufferClass::USAGE_DEFAULT));
		DX8IndexBufferClass::WriteLockClass lock(s_gsIb);
		UnsignedShort *dst = lock.Get_Index_Array();
		if (dst != nullptr)
			for (Int j = 0; j < G - 1; ++j)
				for (Int i = 0; i < G - 1; ++i) {
					const UnsignedShort a = (UnsignedShort)(j * G + i), b = (UnsignedShort)(a + 1), c = (UnsignedShort)(a + G), d = (UnsignedShort)(a + G + 1);
					*dst++ = a; *dst++ = b; *dst++ = d;
					*dst++ = a; *dst++ = d; *dst++ = c;
				}
	}
	if (s_gsVb == nullptr) {
		s_gsVb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)(G * G), DX8VertexBufferClass::USAGE_DEFAULT));
		s_gsDirty = TRUE;
	}
	if (s_gsVb == nullptr || s_gsIb == nullptr) return;
	if (s_gsDirty) {
		s_gsDirty = FALSE;
		const Real lift = kGroundLiftM * s_cloudUpm;
		DX8VertexBufferClass::WriteLockClass lock(s_gsVb);
		VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
		if (v != nullptr)
			for (Int j = 0; j < G; ++j)
				for (Int i = 0; i < G; ++i, ++v) {
					v->x = s_gsX0 + (s_gsX1 - s_gsX0) * i / (G - 1);
					v->y = s_gsY0 + (s_gsY1 - s_gsY0) * j / (G - 1);
					v->z = s_gsZ[(size_t)j * G + i] + lift;
					v->diffuse = 0xFFFFFFFFu;
					v->u1 = v->x; v->v1 = v->y;		// the world position: the texture transform maps it as the far land's
				}
	}
	TheDX8MeshRenderer.Flush();
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	// what is under it times the shade, and the haze it takes from it given back (12/12/2026: the land past the window is shaded
	// first and hazed after - the window's shadow was the darker, a straight edge all along the arena): black in the scene's fog
	// is the haze alone, so haze * (1 - shade) + ground * shade, the shade in the alpha
	ShaderClass shader = ShaderClass::_PresetMultiplicativeShader;
	shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_ONE_MINUS_SRC_ALPHA);
	shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_SRC_ALPHA);
	shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
	shader.Set_Fog_Func(DX8Wrapper::Get_Fog_Enable() ? ShaderClass::FOG_ENABLE : ShaderClass::FOG_DISABLE);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	DX8Wrapper::Set_Vertex_Buffer(s_gsVb);
	DX8Wrapper::Set_Index_Buffer(s_gsIb, 0);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, tex);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Apply_Render_State_Changes();
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
	// the factor: alpha = how much, colour black. The alpha: shade * a + 1 * (1 - a) (the vertices' is 1)
	DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, (UnsignedInt)(clamp01(amount) * 255.0f + 0.5f) << 24);
	D3DXMATRIX m;
	memset(&m, 0, sizeof(m));
	m._11 = su; m._22 = su; m._31 = ou; m._32 = ov; m._33 = 1.0f; m._44 = 1.0f;		// a 2-element coordinate's translation row
	DX8Wrapper::_Set_DX8_Transform(D3DTS_TEXTURE0, *(const Matrix4x4 *)&m);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_BLENDFACTORALPHA);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	DX8Wrapper::Draw_Triangles(0, (unsigned short)((G - 1) * (G - 1) * 2), 0, (unsigned short)(G * G));
	// nothing of it stays for the next pass
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	DX8Wrapper::Set_Texture(0, nullptr);
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
}

static TextureClass *cloudShadowFor(Real &su, Real &ou, Real &ov)
{
	if (s_cloudsOff || !s_active || s_cloudCover <= 0 || !s_cloudReady || s_shadowTex == nullptr) return nullptr;
	if (s_farLast <= 0.02f && groundShadowAmount() <= 0.02f) return nullptr;		// near the ground: none (the owner)
	if (s_cloudVis <= 0.02f) return nullptr;		// from orbit: the deck's 16 km tile would show as a pattern
	const CloudParams &p = s_shown;
	// a ground point is under the cloud toward the sun from it, the deck's lower third up (a low sun as ~20 degrees:
	// the shadow stays within ~2.7 deck heights of its cloud, in sight with it)
	const Real sz = p.sun[2] > 0.35f ? p.sun[2] : 0.35f;
	const Real up = p.baseUnits + 0.3f * p.thickUnits;
	double wx, wy, secs;
	cloudWind(wx, wy, secs);
	const double originX = (double)s_winCx * s_chunkUnits, originY = (double)s_winCy * s_chunkUnits;
	su = 1.0f / p.tileUnits;
	ou = (Real)cloudFrac((originX + wx + p.sun[0] / sz * up) / p.tileUnits);
	ov = (Real)cloudFrac((originY + wy + p.sun[1] / sz * up) / p.tileUnits);
	return s_shadowTex;
}

static void measureGround();
static void drawCloudsAt(CameraClass &camera, const CloudParams &p, const Vector3 &eye, Real base, Real thick);

void drawClouds(CameraClass &camera)
{
	s_veil = 0.0f;
	collectClouds();
	if (s_cloudsOff || !s_active || s_cloudCover <= 0 || !s_cloudReady || s_aboveGround < 0.0f) return;
	if (s_shown.cover != s_cloudCover) return;		// the next cover is on its way
	if (s_deckVb == nullptr || s_deckBuiltRadius != s_deckRadius || s_deckBuiltEarth != s_deckEarthR || s_deckBuiltTile != s_shown.tileUnits)
		makeDeck();
	if (s_deckVb == nullptr || s_deckIb == nullptr) return;
	const CloudParams &p = s_shown;
	const Vector3 eye = camera.Get_Position();
	if (!s_deckGroundSet) return;		// the ground not measured yet (measureGround)
	const Real base = s_deckGround + p.baseUnits, thick = p.thickUnits;
	drawCloudsAt(camera, p, eye, base, thick);
}

static Bool eyeBelowDeck(CameraClass &camera)
{
	if (!s_deckGroundSet || s_cloudsOff || !s_active || s_cloudCover <= 0) return FALSE;
	return camera.Get_Position().Z < s_deckGround + s_shown.baseUnits;
}

/** The deck's ground: the window's mean ground, eased (27/11/2026, the owner: the clouds jumped while zooming out - it was
the eye's height less the view's "height above ground", which is not the eye's and changes with the zoom and the pitch).
Sampled 9 x 9 over the map, again every 2 s (chunks coming in) and at once on a window shift. Every frame of the tactical
view (farViewAmount), clouds or none: the globe stands on it too. */
static void measureGround()
{
	{
		static std::chrono::steady_clock::time_point s_last, s_lastSample;
		static Real s_ground = 0.0f;
		static Bool s_groundOk = FALSE;
		static Int s_groundWinCx = 0x7FFFFFFF, s_groundWinCy = 0x7FFFFFFF;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 1.0f;
		s_last = now;
		dt = dt < 0.0f ? 0.0f : dt > 1.0f ? 1.0f : dt;
		const Bool shifted = s_winCx != s_groundWinCx || s_winCy != s_groundWinCy;
		if (TheTerrainLogic != nullptr && (shifted || !s_groundOk || std::chrono::duration<Real>(now - s_lastSample).count() > 2.0f)) {
			Region3D ext;
			TheTerrainLogic->getExtent(&ext);
			if (ext.hi.x - ext.lo.x > 1.0f && ext.hi.y - ext.lo.y > 1.0f) {
				Real sum = 0.0f;
				for (Int j = 0; j < 9; ++j)
					for (Int i = 0; i < 9; ++i)
						sum += TheTerrainLogic->getGroundHeight(ext.lo.x + (ext.hi.x - ext.lo.x) * (i + 0.5f) / 9.0f,
							ext.lo.y + (ext.hi.y - ext.lo.y) * (j + 0.5f) / 9.0f);
				s_ground = sum / 81.0f;
				s_groundOk = TRUE;
			}
			s_lastSample = now;
			s_groundWinCx = s_winCx; s_groundWinCy = s_winCy;
		}
		// (28/11/2026: not measured yet - no guess from the eye: from orbit it put the Earth's middle 23,000 km off)
		if (s_groundOk) {
			if (!s_deckGroundSet) s_deckGround = s_ground;
			else s_deckGround += (s_ground - s_deckGround) * (1.0f - expf(-dt / 4.0f));
			s_deckGroundSet = TRUE;
		}
	}
}

static void drawCloudsAt(CameraClass &camera, const CloudParams &p, const Vector3 &eye, Real base, Real thick)
{
	double wx, wy, secs;
	cloudWind(wx, wy, secs);
	const double ax = eye.X + (double)s_winCx * s_chunkUnits, ay = eye.Y + (double)s_winCy * s_chunkUnits;
	const Real ou = (Real)cloudFrac((ax + wx) / p.tileUnits), ov = (Real)cloudFrac((ay + wy) / p.tileUnits);
	// the erosion: its own tile, half the wind and a drift across it (the clouds change shape as they go)
	const double et = p.tileUnits * kErosionScale;
	const Real eou = (Real)cloudFrac((ax + wx * 0.55 - secs * s_windV * 0.4) / et), eov = (Real)cloudFrac((ay + wy * 0.55 + secs * s_windU * 0.4) / et);
	// in a cloud: the field at the eye (the veil, drawCloudPassage)
	const Real hf = (eye.Z - base) / thick;
	s_veilH = hf;
	if (hf > -0.1f && hf < 1.1f && !s_thick.empty()) {
		const Int S = kCloudSize;
		const Real tx = ou * S, ty = ov * S;
		const Int x0 = (Int)floorf(tx), y0 = (Int)floorf(ty);
		const Real fx = tx - x0, fy = ty - y0;
		auto at = [&](Int i, Int j) { return s_thick[(size_t)(((j % S) + S) % S) * S + (((i % S) + S) % S)]; };
		const Real t = (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
		s_veil = smooth01(-0.06f, 0.10f, t - hf) * smooth01(-0.08f, 0.02f, hf);
		Real rgb[3];
		for (Int ch = 0; ch < 3; ++ch) rgb[ch] = p.amb[ch] * 0.8f + p.sunCol[ch] * 0.55f + 0.05f;
		s_veilRgb = packRgb(rgb[0], rgb[1], rgb[2]);
	}
	// the slices from the farthest from the eye in (the blend's order)
	Int order[kCloudSlices];
	Real sliceZ[kCloudSlices];
	for (Int k = 0; k < kCloudSlices; ++k) { order[k] = k; sliceZ[k] = base + (k + 0.5f) / kCloudSlices * thick; }
	for (Int a = 1; a < kCloudSlices; ++a)
		for (Int b = a; b > 0 && fabsf(sliceZ[order[b]] - eye.Z) > fabsf(sliceZ[order[b - 1]] - eye.Z); --b) {
			const Int s = order[b]; order[b] = order[b - 1]; order[b - 1] = s;
		}
	TheDX8MeshRenderer.Flush();
	float zNear = 0.0f, zFar = 0.0f;
	camera.Get_Clip_Planes(zNear, zFar);
	const Real reach = s_deckRadius * 1.05f + fabsf(eye.Z - base) + thick;
	const Bool widened = zFar < reach;
	if (widened) { camera.Set_Clip_Planes(zNear, reach); camera.Apply(); }
	// under the deck it is the sky's: at the far depth, only where nothing was drawn (a hill over the eye stays in front;
	// the far land does not write depth, and the deck is kept over the eye-level line, off it). In or over it: over all.
	const Bool under = eye.Z < base;
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	const Bool haveVp = dev != nullptr && SUCCEEDED(dev->GetViewport(&saved));
	if (under && haveVp) {
		const RenderViewport farVp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, 1.0f, 1.0f };
		Renderer::Set_Viewport(farVp);
	}
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetAlphaShader;		// blended, no depth write
	shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Depth_Compare(under && haveVp ? ShaderClass::PASS_LEQUAL : ShaderClass::PASS_ALWAYS);
	if (DX8Wrapper::Get_Fog_Enable()) shader.Set_Fog_Func(ShaderClass::FOG_ENABLE);		// the haze, as on the land under it
	DX8Wrapper::Set_Vertex_Buffer(s_deckVb);
	DX8Wrapper::Set_Index_Buffer(s_deckIb, 0);
	for (Int o = 0; o < kCloudSlices; ++o) {
		const Int k = order[o];
		const Real dz = sliceZ[k] - eye.Z;
		// a slice the eye is at reads as a smear across the screen: gone there (the veil is the cloud's inside)
		const Real sliceAlpha = smooth01(40.0f, 450.0f, fabsf(dz)) * s_cloudVis;
		if (sliceAlpha <= 0.004f) continue;
		// a slice over the eye only as far as it stays over the eye-level line (the Earth's curve takes it below it past
		// sqrt(2 R dz)): past that it would lie over land it is in truth above. Scaled in, uv scaled with it.
		Real scale = 1.0f;
		if (dz > 0.0f) {
			const Real dip = sqrtf(2.0f * s_deckEarthR * dz) * 0.85f;
			scale = dip < s_deckRadius ? (dip / s_deckRadius > 0.05f ? dip / s_deckRadius : 0.05f) : 1.0f;
		}
		Matrix3D tm(1);
		tm.Scale(scale, scale, scale * scale);		// the curve's drop goes with the distance squared
		tm.Set_Translation(Vector3(eye.X, eye.Y, sliceZ[k]));
		DX8Wrapper::Set_Transform(D3DTS_WORLD, tm);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, s_sliceTex[k]);
		DX8Wrapper::Set_Texture(1, s_erosionTex);
		DX8Wrapper::Apply_Render_State_Changes();
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, under && haveVp ? D3DZB_TRUE : D3DZB_FALSE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, ((UnsignedInt)(sliceAlpha * 255.0f + 0.5f) << 24) | 0x00FFFFFFu);
		D3DXMATRIX m;
		memset(&m, 0, sizeof(m));
		m._11 = scale; m._22 = scale; m._31 = ou; m._32 = ov; m._33 = 1.0f; m._44 = 1.0f;
		DX8Wrapper::_Set_DX8_Transform(D3DTS_TEXTURE0, *(const Matrix4x4 *)&m);
		memset(&m, 0, sizeof(m));
		m._11 = scale / kErosionScale; m._22 = scale / kErosionScale; m._31 = eou + 0.071f * k; m._32 = eov + 0.043f * k; m._33 = 1.0f; m._44 = 1.0f;
		DX8Wrapper::_Set_DX8_Transform(D3DTS_TEXTURE1, *(const Matrix4x4 *)&m);
		for (Int st = 0; st < 2; ++st) {
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
		}
		// colour: the slice's; alpha: the slice's, its edge worn by the erosion (signed add), the rim's fade, the slice's own
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_ADDSIGNED);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAARG2, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLORARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_COLORARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
		DX8Wrapper::Set_DX8_Texture_Stage_State(3, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(4, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(4, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Draw_Triangles(0, (unsigned short)(s_deckIndices / 3), 0, (unsigned short)(kDeckGrid * kDeckGrid));
	}
	// nothing of it stays for the next pass
	for (Int st = 0; st < 2; ++st) {
		DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | st);
	}
	for (Int st = 1; st < 4; ++st) {
		DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(st, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	}
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
	if (widened) { camera.Set_Clip_Planes(zNear, zFar); camera.Apply(); }
	if (haveVp) {
		const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
		Renderer::Set_Viewport(vp);
	}
}

/** The cloud picture over the screen, its tiles `size` pixels, growing and shrinking about the screen's middle. shift: where the
sheet lies (parts of a tile). */
static void drawCloudSheet(Real size, Real alpha, Real shiftX, Real shiftY)
{
	const UnsignedInt a = (UnsignedInt)(clamp01(alpha) * 255.0f);
	if (a == 0 || size < 64.0f) return;
	const Int W = (Int)TheDisplay->getWidth(), H = (Int)TheDisplay->getHeight();
	const Real ox = W * 0.5f - (shiftX - floorf(shiftX)) * size, oy = H * 0.5f - (shiftY - floorf(shiftY)) * size;
	// tile edges on whole pixels, each tile ending where the next begins (an overlap doubled the alpha: a line)
	const Int i0 = (Int)floorf(-ox / size), i1 = (Int)ceilf((W - ox) / size), j0 = (Int)floorf(-oy / size), j1 = (Int)ceilf((H - oy) / size);
	for (Int j = j0; j < j1; ++j)
		for (Int i = i0; i < i1; ++i)
			TheDisplay->drawImage(s_cloudImage, (Int)floorf(ox + i * size), (Int)floorf(oy + j * size), (Int)floorf(ox + (i + 1) * size),
				(Int)floorf(oy + (j + 1) * size), (a << 24) | (s_veilRgb & 0x00FFFFFFu));
}

void drawCloudPassage()
{
	// two reasons for it: the swap of the window for the far land (27/11/2026, the owner: it hides it - thickest halfway through
	// the fade, none past its ends), and the eye in a cloud of the deck (drawClouds measured it this frame; taken, so a frame
	// without the deck shows none)
	const Real veil = s_veil;
	s_veil = 0.0f;
	s_audioVeil = s_cloudsOff ? 0.0f : veil;		// (the sound of height: audioAltitude)
	// where the eye is in the band (ln of its height: the zoom's pace)
	const Real u = s_passage, band = logf(kFarViewFull / kFarFadeFrom);
	const Bool passing = s_active && s_farLast > 0.0f && u > -0.2f && u < 1.4f;
	if (s_cloudsOff || (!passing && veil <= 0.004f) || TheDisplay == nullptr || TheTacticalView == nullptr) return;
	if (!makeClouds()) return;
	const Int W = (Int)TheDisplay->getWidth(), H = (Int)TheDisplay->getHeight();
	const Coord3D cam = TheTacticalView->getPosition();
	static const std::chrono::steady_clock::time_point s_begin = std::chrono::steady_clock::now();
	const Real drift = (Real)fmod(std::chrono::duration<double>(std::chrono::steady_clock::now() - s_begin).count() * 0.004, 1.0);
	if (passing) {
		// (12/12/2026) three sheets of cloud lie across the way, one over the other, and the eye goes by each: on the way up a sheet
		// opens round the eye, huge and thin, and falls away under it, smaller the higher - as the land does; on the way down it
		// comes up and goes by. (It was one that GREW on the way up, against the land.)
		const Real white = 0.42f * smooth01(0.0f, 0.4f, u) * (1.0f - smooth01(0.6f, 1.1f, u));
		TheDisplay->drawFillRect(0, 0, W, H, ((UnsignedInt)(white * 255.0f) << 24) | (s_veilRgb & 0x00FFFFFFu));
		for (Int k = 0; k < 3; ++k) {
			const Real q = u - (-0.08f + 0.27f * k);			// past the sheet, in bands
			if (q <= 0.0f) continue;
			const Real alpha = 0.9f * smooth01(0.0f, 0.26f, q) * (1.0f - smooth01(0.42f, 0.86f, q));
			const Real size = (Real)H * 0.36f / (expf(q * band) - 1.0f + 0.11f);
			drawCloudSheet(size, alpha, 0.37f * k + cam.x * 0.00006f + drift, 0.61f * k - cam.y * 0.00006f);
		}
	}
	if (veil > 0.004f) {
		// the white of a cloud's inside, and its wisps (smaller the higher in it: the eye is on its way out of the top)
		const Real t = clamp01(s_veilH);
		TheDisplay->drawFillRect(0, 0, W, H, ((UnsignedInt)(veil * 0.7f * 255.0f) << 24) | (s_veilRgb & 0x00FFFFFFu));
		for (Int k = 0; k < 2; ++k)
			drawCloudSheet((Real)H * (k == 0 ? 0.9f : 1.6f) * (2.15f - 1.6f * t), veil * (k == 0 ? 0.95f : 0.8f),
				0.37f * k + cam.x * 0.00006f + drift, 0.61f * k - cam.y * 0.00006f);
	}
}

// ================================================================================================ THE GLOBE
// (28/11/2026, the owner: "zoom out and see the whole world"; GXHorizon.h)
static const Real kOrbitMaxM = 20000000.0f;			// 20,000 km
// THE ZOOM (12/12/2026, GXHorizon.h)
static const Real kNotchHigh = 0.336f;					// ln 1.4: a notch of the wheel from kNotchTo up
static const Real kNotchFrom = 3000.0f, kNotchTo = 60000.0f;		// the camera's height units: the notch grows between them
static const Real kZoomSpring = 10.0f;					// a second: 90 % of the way in ~0.4 s
static Real s_over = 0.0f, s_overWant = 0.0f;		// the eye over the camera's ceiling, in the camera's height units: now, wanted
static Real s_zoomVel = 0.0f;										// the pace, of ln(height) a second
static Real s_camHeight = -1.0f;								// the camera's height zoomStep gave this frame
static Bool s_zoomStepped = FALSE;
static const Int kGlobeLon = 128, kGlobeLat = 64;	// the sphere's quads round and pole to pole
static const Int kStars = 4000;
static Real s_orbit = 0.0f;											// the same in world units: the eye over the game's camera (orbitUpdate)
static Real s_lastEyeH = 0.0f;									// the far view's eye over the ground (world units; eyeHeightMetres)
static double s_geoLat = 0.0, s_geoLon = 0.0;
static Bool s_geoSet = FALSE;
struct GlobeBuilt { Int w = 0, h = 0; std::vector<std::vector<UnsignedInt> > mips; };
static std::mutex s_globeLock;
static std::thread s_globeThread;
static GlobeBuilt *s_globeDone = nullptr;				// the worker's; taken by the game thread
static GlobeBuilt *s_globeUp = nullptr;					// being uploaded, a mip level a frame
static Int s_globeUpStep = 0;
static TextureClass *s_globeNew = nullptr, *s_globeTex = nullptr;
static DX8VertexBufferClass *s_globeVb = nullptr, *s_starVb = nullptr;
static DX8IndexBufferClass *s_globeIb = nullptr, *s_starIb = nullptr;
static double s_globeBuiltLat = 1.0e9, s_globeBuiltLon = 1.0e9;
static Real s_globeBuiltR = 0.0f;
static CameraClass *s_orbitCam = nullptr, *s_raisedCam = nullptr;

static inline Vector3 gxCross(const Vector3 &a, const Vector3 &b)
{
	return Vector3(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
}

struct GlobeOwner { ~GlobeOwner() { if (s_globeThread.joinable()) s_globeThread.join(); } };
static GlobeOwner s_globeOwner;

void setGeo(double anchorLat, double anchorLon)
{
	s_geoLat = anchorLat;
	s_geoLon = anchorLon;
	s_geoSet = TRUE;
}

Int globeWidthWanted()
{
#if defined(__APPLE__) && TARGET_OS_IPHONE
	return 2048;		// the iPad's memory: 11 MB with its mips, not 43
#else
	return 4096;
#endif
}

/** The worker: the rows north to south as texels (X8R8G8B8, rows from the north: v 0 at the north pole), and the mips. */
static void globeThreadMain(Int w, Int h, std::vector<unsigned char> *rgb)
{
	GlobeBuilt *b = new GlobeBuilt;
	b->w = w; b->h = h;
	std::vector<UnsignedInt> level0((size_t)w * h);
	const unsigned char *s = rgb->data();
	for (size_t i = 0; i < level0.size(); ++i, s += 3) level0[i] = 0xFF000000u | ((UnsignedInt)s[0] << 16) | ((UnsignedInt)s[1] << 8) | s[2];
	delete rgb;
	b->mips.push_back(std::vector<UnsignedInt>());
	b->mips.back().swap(level0);
	for (Int lw = w, lh = h; lw > 1 || lh > 1;) {
		const Int nw = lw > 1 ? lw / 2 : 1, nh = lh > 1 ? lh / 2 : 1;
		const std::vector<UnsignedInt> &up = b->mips.back();
		std::vector<UnsignedInt> down((size_t)nw * nh);
		for (Int y = 0; y < nh; ++y)
			for (Int x = 0; x < nw; ++x) {
				const Int x0 = lw > 1 ? 2 * x : x, y0 = lh > 1 ? 2 * y : y, x1 = lw > 1 ? x0 + 1 : x0, y1 = lh > 1 ? y0 + 1 : y0;
				const UnsignedInt q[4] = { up[(size_t)y0 * lw + x0], up[(size_t)y0 * lw + x1], up[(size_t)y1 * lw + x0], up[(size_t)y1 * lw + x1] };
				UnsignedInt out = 0;
				for (Int sh = 0; sh < 32; sh += 8) {
					UnsignedInt sum = 0;
					for (Int i = 0; i < 4; ++i) sum += (q[i] >> sh) & 255;
					out |= ((sum + 2) / 4) << sh;
				}
				down[(size_t)y * nw + x] = out;
			}
		b->mips.push_back(std::vector<UnsignedInt>());
		b->mips.back().swap(down);
		lw = nw; lh = nh;
	}
	std::lock_guard<std::mutex> lock(s_globeLock);
	delete s_globeDone;
	s_globeDone = b;
}

void submitGlobe(Int width, Int height, const unsigned char *rgbNorthToSouth)
{
	if (width < 2 || height < 2 || rgbNorthToSouth == nullptr) return;
	if (s_globeThread.joinable()) s_globeThread.join();
	std::vector<unsigned char> *copy = new std::vector<unsigned char>(rgbNorthToSouth, rgbNorthToSouth + (size_t)width * height * 3);
	s_globeThread = std::thread(globeThreadMain, width, height, copy);
}

/** The picture onto the GPU, a mip level a frame (level 0 is 32 MB at 4096); the old one shown until it is whole. */
static void collectGlobe()
{
	if (s_globeUp == nullptr) {
		std::lock_guard<std::mutex> lock(s_globeLock);
		s_globeUp = s_globeDone;
		s_globeDone = nullptr;
		s_globeUpStep = 0;
	}
	if (s_globeUp == nullptr) return;
	if (s_globeUpStep == 0) {
		REF_PTR_RELEASE(s_globeNew);
		s_globeNew = NEW_REF(TextureClass, ((unsigned)s_globeUp->w, (unsigned)s_globeUp->h, WW3D_FORMAT_X8R8G8B8, MIP_LEVELS_ALL,
			TextureClass::POOL_MANAGED, false, false));
		if (s_globeNew != nullptr) {
			s_globeNew->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
			s_globeNew->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_CLAMP);
		}
	}
	const Int m = s_globeUpStep++;
	Bool done = s_globeNew == nullptr || m >= (Int)s_globeUp->mips.size();
	if (!done) {
		SurfaceClass *surf = s_globeNew->Get_Surface_Level((unsigned)m);
		if (surf == nullptr) {
			done = TRUE;
			if (m == 0) REF_PTR_RELEASE(s_globeNew);
		} else {
			const Int lw = s_globeUp->w >> m > 0 ? s_globeUp->w >> m : 1, lh = s_globeUp->h >> m > 0 ? s_globeUp->h >> m : 1;
			int pitch = 0;
			unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
			if (bits != nullptr) {
				for (Int y = 0; y < lh; ++y) memcpy(bits + (size_t)y * pitch, &s_globeUp->mips[m][(size_t)y * lw], (size_t)lw * 4);
				surf->Unlock();
			}
			REF_PTR_RELEASE(surf);
			if (bits == nullptr) { REF_PTR_RELEASE(s_globeNew); done = TRUE; }
		}
	}
	if (!done) return;
	if (s_globeNew != nullptr) {
		REF_PTR_RELEASE(s_globeTex);
		s_globeTex = s_globeNew;
		s_globeNew = nullptr;
		fprintf(stderr, "[WORLD] globe: the Earth's picture %dx%d on the GPU\n", s_globeUp->w, s_globeUp->h);
	} else {
		fprintf(stderr, "[WORLD] globe: its texture could not be made - not shown\n");
	}
	delete s_globeUp;
	s_globeUp = nullptr;
}

/** The sphere: radius R round the Earth's middle, in the east-north-up frame of the grid's anchor (the game's x east,
y north, z up there), u the longitude from 180 W, v from the north pole; its triangles counter-clockwise seen from
outside (the engine's front faces). The stars: little quads on the unit sphere. */
static void makeGlobe(Real R)
{
	REF_PTR_RELEASE(s_globeVb);
	REF_PTR_RELEASE(s_globeIb);
	const Int NI = kGlobeLon + 1, NJ = kGlobeLat + 1;
	const double d2r = 3.14159265358979 / 180.0;
	const double p0 = s_geoLat * d2r, l0 = s_geoLon * d2r;
	const double e[3] = { -sin(l0), cos(l0), 0.0 };
	const double n[3] = { -sin(p0) * cos(l0), -sin(p0) * sin(l0), cos(p0) };
	const double u[3] = { cos(p0) * cos(l0), cos(p0) * sin(l0), sin(p0) };
	s_globeVb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)(NI * NJ), DX8VertexBufferClass::USAGE_DEFAULT));
	{
		DX8VertexBufferClass::WriteLockClass lock(s_globeVb);
		VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
		if (v != nullptr)
			for (Int j = 0; j < NJ; ++j) {					// j: south to north
				const double lat = (-90.0 + 180.0 * j / kGlobeLat) * d2r;
				for (Int i = 0; i < NI; ++i, ++v) {		// i: west to east
					const double lon = (-180.0 + 360.0 * i / kGlobeLon) * d2r;
					const double p[3] = { cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat) };
					v->x = (float)(R * (p[0] * e[0] + p[1] * e[1] + p[2] * e[2]));
					v->y = (float)(R * (p[0] * n[0] + p[1] * n[1] + p[2] * n[2]));
					v->z = (float)(R * (p[0] * u[0] + p[1] * u[1] + p[2] * u[2]));
					v->diffuse = 0xFFFFFFFFu;
					v->u1 = (float)i / kGlobeLon;
					v->v1 = 1.0f - (float)j / kGlobeLat;
				}
			}
	}
	s_globeIb = NEW_REF(DX8IndexBufferClass, ((unsigned short)(kGlobeLon * kGlobeLat * 6), DX8IndexBufferClass::USAGE_DEFAULT));
	{
		DX8IndexBufferClass::WriteLockClass lock(s_globeIb);
		UnsignedShort *dst = lock.Get_Index_Array();
		if (dst != nullptr)
			for (Int j = 0; j < kGlobeLat; ++j)
				for (Int i = 0; i < kGlobeLon; ++i) {
					const UnsignedShort a = (UnsignedShort)(j * NI + i), b = (UnsignedShort)(a + 1), c = (UnsignedShort)(a + NI), d = (UnsignedShort)(a + NI + 1);
					*dst++ = a; *dst++ = b; *dst++ = d;		// east then north: e x n = up, outward
					*dst++ = a; *dst++ = d; *dst++ = c;
				}
	}
	s_globeBuiltLat = s_geoLat; s_globeBuiltLon = s_geoLon; s_globeBuiltR = R;
	if (s_starVb == nullptr) {
		s_starVb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)(kStars * 4), DX8VertexBufferClass::USAGE_DEFAULT));
		s_starIb = NEW_REF(DX8IndexBufferClass, ((unsigned short)(kStars * 6), DX8IndexBufferClass::USAGE_DEFAULT));
		DX8VertexBufferClass::WriteLockClass lock(s_starVb);
		DX8IndexBufferClass::WriteLockClass lockib(s_starIb);
		VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
		UnsignedShort *ib = lockib.Get_Index_Array();
		UnsignedInt seed = 0x9E3779B9u;
		auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return (Real)(seed >> 8) / 16777216.0f; };
		if (v != nullptr && ib != nullptr)
			for (Int s = 0; s < kStars; ++s) {
				const Real z = rnd() * 2.0f - 1.0f, a = rnd() * 6.2831853f, r = sqrtf(1.0f - z * z);
				const Vector3 d(r * cosf(a), r * sinf(a), z);
				Vector3 t1 = fabsf(d.Z) < 0.9f ? gxCross(d, Vector3(0, 0, 1)) : gxCross(d, Vector3(1, 0, 0));
				t1.Normalize();
				const Vector3 t2 = gxCross(d, t1);
				const Real b = rnd(), size = 0.00045f + 0.0007f * b * b * b;		// 1 to 3 pixels: points, not squares
				const UnsignedInt lum = (UnsignedInt)(90.0f + 165.0f * b * b), blue = lum + (255 - lum) / 3;
				const UnsignedInt col = 0xFF000000u | (lum << 16) | (lum << 8) | (blue > 255 ? 255 : blue);
				const Vector3 q[4] = { d - t1 * size - t2 * size, d + t1 * size - t2 * size, d + t1 * size + t2 * size, d - t1 * size + t2 * size };
				for (Int k = 0; k < 4; ++k, ++v) { v->x = q[k].X; v->y = q[k].Y; v->z = q[k].Z; v->diffuse = col; v->u1 = v->v1 = 0.0f; }
				const UnsignedShort o = (UnsignedShort)(s * 4);
				*ib++ = o; *ib++ = (UnsignedShort)(o + 1); *ib++ = (UnsignedShort)(o + 2);
				*ib++ = o; *ib++ = (UnsignedShort)(o + 2); *ib++ = (UnsignedShort)(o + 3);
			}
	}
}

static Real eyeShare();

static Bool s_gate = FALSE, s_held = FALSE;
static Int s_wheelTurns = 0;
Real gateHeight() { return kFarViewFull * 1.05f; }
void setGate(Bool shut) { s_gate = shut; if (!shut) s_held = FALSE; }
Bool gateHeld() { return s_held; }
Real zoomHeight() { return s_aboveGround; }
Int wheelTurns() { return s_wheelTurns; }
void zoomTo(Real total)
{
	if (!s_active || TheTacticalView == nullptr) return;
	const Real ceiling = TheTacticalView->getMaxHeightAboveGround();
	s_overWant = total > ceiling ? total - ceiling : 0.0f;
	TheTacticalView->userZoom((total > ceiling ? ceiling : total) - TheTacticalView->getHeightAboveGround());
}

Bool farToScreen(const Coord3D &at, Int *sx, Int *sy, Bool *in)
{
	if (!s_active || s_orbit <= 1.0f || TheDisplay == nullptr) return FALSE;
	const Bool whole = s_farLast >= 1.0f;
	const CameraClass *cam = whole ? s_orbitCam : s_raisedCam;
	if (cam == nullptr) return FALSE;
	Vector3 p(at.x, at.y, at.z), q;
	if (whole) {		// the far land bends down from the grid's anchor
		const Real R = s_deckEarthR > 1.0f ? s_deckEarthR : 6371000.0f * s_cloudUpm;
		const Real dx = p.X + s_winCx * s_chunkUnits, dy = p.Y + s_winCy * s_chunkUnits;
		p.Z -= (dx * dx + dy * dy) / (2.0f * R);
	}
	*in = cam->Project(q, p) == CameraClass::INSIDE_FRUSTUM;
	*sx = (Int)((q.X + 1.0f) * 0.5f * TheDisplay->getWidth());
	*sy = (Int)((1.0f - q.Y) * 0.5f * TheDisplay->getHeight());
	return TRUE;
}

Bool zoomWheel(Real spin, Real notch, Real height, Real ceiling, Real *wanted)
{
	if (!s_active || ceiling <= 1.0f || height <= 1.0f || wanted == nullptr) return FALSE;
	const Real low = logf(notch > 1.001f ? notch : 1.001f), high = low > kNotchHigh ? low : kNotchHigh;
	++s_wheelTurns;
	// (waiting at the gate, the wheel outwards starts from where the eye is, not from the ground it was wanted at)
	const Real from = logf(s_held && spin < 0.0f && s_aboveGround > 1.0f ? s_aboveGround : height + s_overWant);
	// the step of the height halfway: in then out comes back exactly
	Real to = from;
	for (Int k = 0; k < 4; ++k)
		to = from - spin * (low + (high - low) * smooth01(logf(kNotchFrom), logf(kNotchTo), 0.5f * (from + to)));
	Real v = expf(to);
	const Real top = kOrbitMaxM * s_cloudUpm / eyeShare();
	if (v > top) v = top;
	// without the far land (no server, its first levels on their way) no higher than the camera goes
	if (v > ceiling && !(s_levels[0].ready && s_levels[1].ready)) v = ceiling;
	s_overWant = v > ceiling ? v - ceiling : 0.0f;
	*wanted = v > ceiling ? ceiling : v;
	return TRUE;
}

Real scrollScale(Real height, Real viewWidth)
{
	// as fast to the eye at every height, up to five times the step: past that the camera only waits at the window's edge for
	// the next chunks. (The step itself is of the screen's width: the same pace at any resolution.)
	const Real v = height + s_over, kFrom = 700.0f;
	if (!s_active || v <= kFrom) return 1.0f;
	const Real more = (v - kFrom) / 450.0f;
	// (13/12/2026: over the clouds the window does not hold the camera: the same pace to the eye up to ~10 km of height)
	const Real most = 4.0f + 86.0f * smooth01(kFarFadeFrom, kFarViewFull * 1.05f, v);
	return 1.0f + (more < most ? more : most) * (viewWidth < 3840.0f ? viewWidth / 3840.0f : 1.0f);
}

Bool zoomStep(Real height, Real wanted, Real ceiling, Real dt, Real *to)
{
	s_zoomStepped = TRUE;
	s_camHeight = height;
	if (wanted < ceiling * 0.99f) s_overWant = 0.0f;		// (a key, a bookmark: the camera is wanted lower)
	const Real v = height + s_over;
	Real w = wanted + s_overWant;
	if (v <= 1.0f || w <= 1.0f) return FALSE;
	s_held = s_gate && w < gateHeight() && (s_held || v >= gateHeight() * 0.985f);
	if (s_held) w = gateHeight();
	const Real x = logf(v / w);
	if (fabsf(x) < 0.0004f && fabsf(s_zoomVel) < 0.01f) {
		const Bool there = fabsf(height - wanted) <= wanted * 0.0005f && s_over == s_overWant;
		s_zoomVel = 0.0f;
		if (s_held) { *to = height; return TRUE; }
		s_over = s_overWant;
		if (there) return FALSE;
		*to = s_camHeight = wanted;
		return TRUE;
	}
	// a critically damped spring on the logarithm, its exact step: the same way at any frame rate, and the pace carries over
	// from notch to notch
	const Real c = s_zoomVel + kZoomSpring * x, e = expf(-kZoomSpring * dt);
	s_zoomVel = (s_zoomVel - kZoomSpring * c * dt) * e;
	const Real n = w * expf((x + c * dt) * e);
	const Real top = ceiling > wanted ? ceiling : wanted;
	s_over = (s_over > 0.0f || s_overWant > 0.0f) && n > top ? n - top : 0.0f;
	*to = s_camHeight = n - s_over;
	return TRUE;
}

/** World units of the eye's height over the ground to a unit of the camera's height (the camera looks down at a slant). */
static Real eyeShare()
{
	static Real s_share = 0.44f;
	if (TheTacticalView != nullptr && s_deckGroundSet) {
		const Real h = s_zoomStepped && s_camHeight > 1.0f ? s_camHeight : TheTacticalView->getCurrentHeightAboveGround();
		const Real up = TheTacticalView->get3DCameraPosition().z - s_deckGround;
		if (h > 100.0f && up > 1.0f) s_share = up / h < 0.03f ? 0.03f : up / h > 1.5f ? 1.5f : up / h;
	}
	return s_share;
}

Real orbitHeight() { return s_active ? s_orbit : 0.0f; }

Real eyeHeightMetres()
{
	if (!s_active || s_farLast <= 0.0f) return -1.0f;
	return s_lastEyeH / (s_cloudUpm > 0.0f ? s_cloudUpm : 4.0f);
}

// GeneralsX @feature ZeroHourEarth 03/12/2026: the sound of height (GXHorizon.h)
Bool audioAltitude(GXAudioAltitude *out)
{
	if (out == nullptr || TheTacticalView == nullptr) return FALSE;
	const Real upm = s_audioUpm > 0.0f ? s_audioUpm : 4.0f;
	Real units;
	if (s_active && s_farLast > 0.0f && s_lastEyeH > 0.0f) {
		units = s_lastEyeH;		// the far view's eye: the orbit's over the ceiling
	} else {
		const Coord3D cam = TheTacticalView->get3DCameraPosition();
		const Real ground = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(cam.x, cam.y) : 0.0f;
		units = cam.z - ground;
	}
	out->metres = units > 0.0f ? units / upm : 0.0f;
	out->inCloud = s_audioVeil < 0.0f ? 0.0f : s_audioVeil > 1.0f ? 1.0f : s_audioVeil;
	out->cover = s_cloudCover;
	out->unitsPerMetre = upm;
	return TRUE;
}

/** The orbit in world units, of the height over the camera's ceiling (zoomStep moves it; here only while the view's own zoom
is held - a script's camera). */
static void orbitUpdate()
{
	static std::chrono::steady_clock::time_point s_last;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 0.0f;
	s_last = now;
	dt = dt < 0.0f ? 0.0f : dt > 0.5f ? 0.5f : dt;
	if (!s_active || TheTacticalView == nullptr) { s_gate = s_held = FALSE; s_orbit = s_over = s_overWant = s_zoomVel = 0.0f; return; }
	{
		// ZHE_ORBITKM=<km>: a test aid - the eye that high once the far land is there (nobody at the wheel)
		static const char *s_test = getenv("ZHE_ORBITKM");
		static Bool s_testDone = FALSE;
		if (s_test != nullptr && !s_testDone && s_levels[0].ready && s_levels[1].ready) {
			s_testDone = TRUE;
			s_overWant = (Real)atof(s_test) * 1000.0f * s_cloudUpm / eyeShare();
			TheTacticalView->userZoom(TheTacticalView->getMaxHeightAboveGround() - TheTacticalView->getHeightAboveGround());
		}
	}
	if (!s_zoomStepped && s_over != s_overWant) {
		const Real top = TheTacticalView->getMaxHeightAboveGround();
		Real h = top;
		if (top > 1.0f) zoomStep(top, top, top, dt, &h);
		s_zoomStepped = FALSE;
	}
	s_orbit = s_over * eyeShare();
}

/** The eye raised by the orbit: back along the game camera's look (what is in the middle stays there), turning, from
~300 km up, to straight over the grid's anchor looking at the Earth's middle (a little forward: the screen's up stays
the game camera's heading). ground: the window's ground; R: the Earth's radius; centre: the Earth's middle. */
static void orbitCamera(const CameraClass &camera, CameraClass &out, Real ground, Real R, const Vector3 &centre)
{
	const Matrix3D &tm = camera.Get_Transform();
	const Vector3 E = tm.Get_Translation();
	Vector3 f = -tm.Get_Z_Vector();
	f.Normalize();
	const Real fz = f.Z < -0.05f ? f.Z : -0.05f;
	const Real t = (ground - E.Z) / fz;
	const Vector3 P = E + f * (t > 0.0f ? t : 0.0f);
	// (28/11/2026: the dolly back along the look rose slowly - 1,500 km of it was 145 km up) back along the look to the
	// point exactly `alt` over the sphere: |q - f L| = R + alt, q = P - centre
	const Real alt = (E.Z - ground > 0.0f ? E.Z - ground : 0.0f) + s_orbit;
	// (in doubles: R^2 is 6e14, a float's step there is ~2 km)
	const double qx = (double)P.X - centre.X, qy = (double)P.Y - centre.Y, qz = (double)P.Z - centre.Z;
	const double qf = qx * f.X + qy * f.Y + qz * f.Z;
	const double ra = (double)R + alt;
	const double disc = qf * qf - (qx * qx + qy * qy + qz * qz) + ra * ra;
	const double L = qf + sqrt(disc > 0.0 ? disc : 0.0);
	const Vector3 back = P - f * (Real)(L > 0.0 ? L : 0.0);
	// (the owner: the turn toward straight down was pointless) the game camera's own angle all the way: only the eye
	// moves, back along the look; the point in the middle of the screen stays there
	const Vector3 eye = back;
	{
		static std::chrono::steady_clock::time_point s_said;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		if (std::chrono::duration<Real>(now - s_said).count() > 3.0f) {
			s_said = now;
			fprintf(stderr, "[WORLD] orbit: alt %.0f, E %.0f,%.0f,%.0f f %.3f,%.3f,%.3f ground %.0f P %.0f,%.0f,%.0f L %.0f eye %.0f,%.0f,%.0f over sphere %.0f, centre %.0f,%.0f,%.0f R %.0f\n",
				alt, E.X, E.Y, E.Z, f.X, f.Y, f.Z, ground, P.X, P.Y, P.Z, L, eye.X, eye.Y, eye.Z, (eye - centre).Length() - R,
				centre.X, centre.Y, centre.Z, R);
		}
	}
	Matrix3D look = tm;
	look.Set_Translation(eye);
	out = camera;
	out.Set_Transform(look);
	float zn = 0.0f, zf = 0.0f;
	camera.Get_Clip_Planes(zn, zf);
	const Real overGround = (eye - centre).Length() - R;
	const Real nearZ = overGround * 0.02f > zn ? overGround * 0.02f : zn;
	out.Set_Clip_Planes(nearZ, (eye - centre).Length() + R * 1.2f);
}

/** Space round the eye (black over the sky, the stars), then the globe, at the far depth: the far land is drawn over it
after. space: 0 (the sky) .. 1 (black). */
static void drawSpaceAndGlobe(CameraClass &camera, const Vector3 &centre, Real R, Real space, Real globe)
{
	if (s_globeVb == nullptr || s_globeBuiltR != R || s_globeBuiltLat != s_geoLat || s_globeBuiltLon != s_geoLon) makeGlobe(R);
	if (s_globeVb == nullptr || s_globeIb == nullptr) return;
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	if (dev == nullptr || FAILED(dev->GetViewport(&saved))) return;
	TheDX8MeshRenderer.Flush();
	camera.Apply();
	const RenderViewport farVp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, 1.0f, 1.0f };
	Renderer::Set_Viewport(farVp);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	const Vector3 eye = camera.Get_Position();
	float zn = 0.0f, zf = 0.0f;
	camera.Get_Clip_Planes(zn, zf);
	const Real shell = zf * 0.5f;		// the sky's sphere: inside the far plane
	if (space > 0.004f) {
		// black over the sky (the globe's sphere, small round the eye: its colour and alpha from the factor)
		ShaderClass shader = ShaderClass::_PresetAlphaShader;
		shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
		shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
		shader.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
		shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
		Matrix3D tm(1);
		tm.Scale(shell / R);
		tm.Set_Translation(eye);
		DX8Wrapper::Set_Transform(D3DTS_WORLD, tm);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, nullptr);
		DX8Wrapper::Set_Vertex_Buffer(s_globeVb);
		DX8Wrapper::Set_Index_Buffer(s_globeIb, 0);
		DX8Wrapper::Apply_Render_State_Changes();
		DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, (UnsignedInt)(clamp01(space) * 255.0f + 0.5f) << 24);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Draw_Triangles(0, (unsigned short)(kGlobeLon * kGlobeLat * 2), 0, (unsigned short)((kGlobeLon + 1) * (kGlobeLat + 1)));
		// the stars: added, as bright as space is dark
		if (s_starVb != nullptr && s_starIb != nullptr) {
			ShaderClass add = ShaderClass::_PresetAdditiveShader;
			add.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
			add.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
			add.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
			add.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
			add.Set_Fog_Func(ShaderClass::FOG_DISABLE);
			Matrix3D st(1);
			st.Scale(shell * 0.9f);
			st.Set_Translation(eye);
			DX8Wrapper::Set_Transform(D3DTS_WORLD, st);
			DX8Wrapper::Set_Shader(add);
			DX8Wrapper::Set_Vertex_Buffer(s_starVb);
			DX8Wrapper::Set_Index_Buffer(s_starIb, 0);
			DX8Wrapper::Apply_Render_State_Changes();
			const UnsignedInt g = (UnsignedInt)(clamp01(space) * 255.0f + 0.5f);
			DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, 0xFF000000u | (g << 16) | (g << 8) | g);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(kStars * 2), 0, (unsigned short)(kStars * 4));
		}
	}
	if (globe > 0.004f && s_globeTex != nullptr) {
		// the Earth: its picture lit by the map's sun (a day side and a night side), front faces only
		ShaderClass shader = ShaderClass::_PresetAlphaShader;
		shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
		shader.Set_Cull_Mode(ShaderClass::CULL_MODE_ENABLE);
		shader.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
		shader.Set_Fog_Func(DX8Wrapper::Get_Fog_Enable() ? ShaderClass::FOG_ENABLE : ShaderClass::FOG_DISABLE);
		Matrix3D tm(1);
		tm.Set_Translation(centre);
		DX8Wrapper::Set_Transform(D3DTS_WORLD, tm);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, s_globeTex);
		DX8Wrapper::Set_Vertex_Buffer(s_globeVb);
		DX8Wrapper::Set_Index_Buffer(s_globeIb, 0);
		DX8Wrapper::Apply_Render_State_Changes();
		DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, (UnsignedInt)(clamp01(globe) * 255.0f + 0.5f) << 24);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Draw_Triangles(0, (unsigned short)(kGlobeLon * kGlobeLat * 2), 0, (unsigned short)((kGlobeLon + 1) * (kGlobeLat + 1)));
	}
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
	const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
	Renderer::Set_Viewport(vp);
}

/** The atmosphere: a blue band round the Earth's rim (on the eye's side of it: the limb), brightest at the rim, fading out
over ~100 km of air and in over ~250 km of the disc. Added over everything; as much as `amount`. */
static void drawAtmosphere(CameraClass &camera, const Vector3 &centre, Real R, Real amount)
{
	if (amount <= 0.004f) return;
	const Vector3 eye = camera.Get_Position();
	Vector3 toEye = eye - centre;
	const Real D = toEye.Length();
	if (D <= R * 1.0005f) return;
	toEye.Normalize();
	const Real rl = R * sqrtf(1.0f - (R / D) * (R / D));
	const Vector3 lc = centre + toEye * (R * R / D);
	Vector3 a = fabsf(toEye.Z) < 0.9f ? gxCross(toEye, Vector3(0, 0, 1)) : gxCross(toEye, Vector3(1, 0, 0));
	a.Normalize();
	const Vector3 b = gxCross(toEye, a);
	const Real air = 100000.0f * s_cloudUpm, inside = 250000.0f * s_cloudUpm;
	const Real radii[4] = { rl - inside, rl - inside * 0.25f, rl, rl + air };
	const Real glow[4] = { 0.0f, 0.55f, 1.0f, 0.0f };
	const Int N = 128;
	DynamicVBAccessClass vb_access(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, 4 * N);
	DynamicIBAccessClass ib_access(BUFFER_TYPE_DYNAMIC_DX8, 18 * N);
	{
		DynamicVBAccessClass::WriteLockClass lock(&vb_access);
		DynamicIBAccessClass::WriteLockClass lockib(&ib_access);
		VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
		UnsignedShort *ib = lockib.Get_Index_Array();
		if (v == nullptr || ib == nullptr) return;
		memset(v, 0, sizeof(VertexFormatXYZNDUV2) * 4 * N);
		for (Int i = 0; i < N; ++i) {
			const Real ang = 6.2831853f * i / N;
			const Vector3 dir = a * cosf(ang) + b * sinf(ang);
			for (Int r = 0; r < 4; ++r) {
				const Vector3 p = lc + dir * (radii[r] > 0.0f ? radii[r] : 0.0f);
				VertexFormatXYZNDUV2 &q = v[4 * i + r];
				q.x = p.X; q.y = p.Y; q.z = p.Z;
				const Real g = glow[r] * clamp01(amount);
				q.diffuse = 0xFF000000u | ((UnsignedInt)(g * 0.35f * 255.0f) << 16) | ((UnsignedInt)(g * 0.58f * 255.0f) << 8) | (UnsignedInt)(g * 255.0f);
			}
			const Int j = (i + 1) % N;
			for (Int r = 0; r < 3; ++r) {
				UnsignedShort *t = ib + 18 * i + 6 * r;
				t[0] = (UnsignedShort)(4 * i + r); t[1] = (UnsignedShort)(4 * j + r); t[2] = (UnsignedShort)(4 * i + r + 1);
				t[3] = (UnsignedShort)(4 * i + r + 1); t[4] = (UnsignedShort)(4 * j + r); t[5] = (UnsignedShort)(4 * j + r + 1);
			}
		}
	}
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	if (dev == nullptr || FAILED(dev->GetViewport(&saved))) return;
	TheDX8MeshRenderer.Flush();
	camera.Apply();
	const RenderViewport farVp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, 1.0f, 1.0f };
	Renderer::Set_Viewport(farVp);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass add = ShaderClass::_PresetAdditiveShader;
	add.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
	add.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	add.Set_Depth_Compare(ShaderClass::PASS_ALWAYS);
	add.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
	add.Set_Fog_Func(ShaderClass::FOG_DISABLE);
	DX8Wrapper::Set_Shader(add);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Index_Buffer(ib_access, 0);
	DX8Wrapper::Set_Vertex_Buffer(vb_access);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	DX8Wrapper::Draw_Triangles(0, (unsigned short)(6 * N), 0, (unsigned short)(4 * N));
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
	const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
	Renderer::Set_Viewport(vp);
}

static void orbitReset()
{
	s_orbit = s_over = s_overWant = s_zoomVel = 0.0f;
	s_passage = -9.0f;
	s_cloudVis = 1.0f;
}

void setFarViewHigh(Bool high)
{
	kFarFadeFrom = high ? 12000.0f : 6000.0f;
	kFarViewFull = high ? 18000.0f : 10500.0f;
}

/** ZHE_ZOOMLOG=<file>: a test aid - every frame's eye as it is drawn (ms, the game camera over the ground, the orbit over it,
how much of the far view, the orbit the picture has), for the smoothness of the zoom (HANDOFF, tools/zoomcheck.py). */
static void zoomTrace(Real fade)
{
	static const char *s_file = getenv("ZHE_ZOOMLOG");
	if (s_file == nullptr || s_file[0] == '\0' || !s_active || TheTacticalView == nullptr || !s_deckGroundSet) return;
	struct Row { double ms; Real cam, orbit, fade, shown; };
	static std::vector<Row> s_rows;
	static Bool s_begun = FALSE;
	static const std::chrono::steady_clock::time_point s_start = std::chrono::steady_clock::now();
	const Coord3D eye = TheTacticalView->get3DCameraPosition();
	Row r;
	r.ms = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count() * 1000.0;
	r.cam = eye.z - s_deckGround;
	r.orbit = s_orbit;
	r.fade = fade;
	r.shown = r.cam + s_orbit;		// (the scene too is drawn from there: raisedCamera)
	s_rows.push_back(r);
	if (s_rows.size() < 400) return;
	FILE *f = fopen(s_file, s_begun ? "a" : "w");
	s_begun = TRUE;
	if (f != nullptr) {
		for (size_t i = 0; i < s_rows.size(); ++i)
			fprintf(f, "%.3f,%.2f,%.2f,%.4f,%.2f\n", s_rows[i].ms, s_rows[i].cam, s_rows[i].orbit, s_rows[i].fade, s_rows[i].shown);
		fclose(f);
	}
	s_rows.clear();
}

Real farViewAmount(Real heightAboveGround)
{
	// the orbit over the game's camera counts as height (a wheel past the ceiling fades the far view in, then rises)
	collectGlobe();
	if (s_active) measureGround();
	if (s_zoomStepped && s_camHeight > 0.0f) heightAboveGround = s_camHeight;		// (the view's own is a frame old)
	orbitUpdate();
	s_zoomStepped = FALSE;
	heightAboveGround += s_over;
	static const Bool s_off = getenv("ZHE_FARVIEW") != nullptr && getenv("ZHE_FARVIEW")[0] == '0';	// never (to compare)
	static Int s_state = 0;		// 0 none, 1 fading, 2 full: logged when it changes
	collect();
	s_aboveGround = heightAboveGround;
	// (12/12/2026) of the height alone, as the eye goes by it (its logarithm: the zoom's pace): the height itself moves smoothly.
	// It was of the WANTED height, eased in time - the last 0.3 % of it came a second late, and until then the picture stood.
	s_passage = s_active && heightAboveGround > 1.0f ? logf(heightAboveGround / kFarFadeFrom) / logf(kFarViewFull / kFarFadeFrom) : -9.0f;
	Real t = clamp01(s_passage);
	t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);		// smootherstep: no change of pace at either end
	// eased in time only as the far land comes (its first levels read while the eye is already up there)
	{
		const Bool ready = !s_off && s_active && s_levels[0].ready && s_levels[1].ready;
		static std::chrono::steady_clock::time_point s_last;
		static Real s_eased = 0.0f;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 1.0f;
		s_last = now;
		dt = dt < 0.0f ? 0.0f : dt > 1.0f ? 1.0f : dt;
		if (!ready || !s_active) s_eased = 0.0f;
		else s_eased = s_eased + dt / 0.6f > 1.0f ? 1.0f : s_eased + dt / 0.6f;
		t *= s_eased * s_eased * (3.0f - 2.0f * s_eased);
	}
	{
		static const char *s_force = getenv("ZHE_FARFADE");		// a test aid: this much of it at any height (0..1)
		if (s_force != nullptr && s_active) t = clamp01((Real)atof(s_force));
	}
	s_farLast = t;
	zoomTrace(t);
	const Int state = t <= 0.0f ? 0 : t >= 1.0f ? 2 : 1;
	if (state != s_state) {
		s_state = state;
		fprintf(stderr, "[WORLD] far view %s at %.0f above the ground\n", state == 2 ? "on" : state == 1 ? "fading in" : "off",
			heightAboveGround);
	}
	return t;
}

static Real s_flashStrength = 0.0f;
static std::chrono::steady_clock::time_point s_flashStart;
void flash(Real strength)
{
	s_flashStrength = strength;
	s_flashStart = std::chrono::steady_clock::now();
}
Real flashValue()
{
	if (s_flashStrength <= 0.0f) return 0.0f;
	const Real t = std::chrono::duration<Real>(std::chrono::steady_clock::now() - s_flashStart).count();
	// up in 0.12 s, held 0.1 s, down over 1.8 s - each end smoothed (no edge to see)
	const Real kUp = 0.12f, kHold = 0.10f, kDown = 1.8f;
	Real k;
	if (t < kUp) { const Real u = t / kUp; k = u * u * (3.0f - 2.0f * u); }
	else if (t < kUp + kHold) k = 1.0f;
	else if (t < kUp + kHold + kDown) { const Real u = 1.0f - (t - kUp - kHold) / kDown; k = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f); }
	else { s_flashStrength = 0.0f; return 0.0f; }
	return s_flashStrength * k;
}

static Bool s_particlesLate = FALSE;
void setParticlesLate(Bool late) { s_particlesLate = late; }
Bool particlesLate() { return s_particlesLate; }

void drawParticles(CameraClass &camera)
{
	if (TheParticleSystemManager == nullptr) { GXFarBuildings::giveBack(camera); return; }
	TheDX8MeshRenderer.Flush();
	TheParticleSystemManager->queueParticleRender();	// (the scene's pass queues them; it was not drawn, or left them out)
	RenderInfoClass rinfo(camera);
	TheParticleSystemManager->doParticles(rinfo);
	SortingRendererClass::Flush();
	GXFarBuildings::giveBack(camera);		// (drawFarViewOver: the smoke was measured by the same depth)
}

void drawFarViewOver(CameraClass &camera, Real amount)
{
	collect();
	if (!s_active || amount <= 0.0f) return;
	if (s_deckGroundSet) s_lastEyeH = camera.Get_Position().Z - s_deckGround;		// (eyeHeightMetres)
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	if (dev == nullptr || FAILED(dev->GetViewport(&saved))) return;
	TheDX8MeshRenderer.Flush();
	const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
	drawLevels(camera, camera.Get_Position(), vp, amount);
	Renderer::Set_Viewport(vp);
	GXFarBuildings::drawFar(camera, amount, TRUE);		// over the land the scene's own went under; drawParticles gives the camera back
}

/** The sphere the far land is on: the window's ground, the Earth's radius, its middle. */
static Real earthUnder(const CameraClass &gameCamera, Real *earthR, Vector3 *centre)
{
	*earthR = s_deckEarthR > 1.0f ? s_deckEarthR : 6371000.0f * s_cloudUpm;
	// (s_aboveGround holds the height over the ceiling too: the game camera's own is it less that)
	const Real gameAbove = s_aboveGround - s_over;
	const Real groundZ = s_deckGroundSet ? s_deckGround : gameCamera.Get_Position().Z - (gameAbove > 0.0f ? gameAbove : 0.0f);
	*centre = Vector3(-(Real)s_winCx * s_chunkUnits, -(Real)s_winCy * s_chunkUnits, groundZ - *earthR);	// the grid's anchor, down R
	return groundZ;
}

CameraClass *raisedCamera(CameraClass &camera)
{
	if (!s_active || s_orbit <= 1.0f) return &camera;
	if (s_raisedCam == nullptr) s_raisedCam = NEW_REF(CameraClass, ());
	if (s_raisedCam == nullptr) return &camera;
	Real earthR = 0.0f;
	Vector3 centre;
	const Real groundZ = earthUnder(camera, &earthR, &centre);
	orbitCamera(camera, *s_raisedCam, groundZ, earthR, centre);
	// the scene's depth: the game camera's own range, farther by as much as the eye went back
	float zn = 0.0f, zf = 0.0f;
	camera.Get_Clip_Planes(zn, zf);
	s_raisedCam->Set_Clip_Planes(zn, zf + (s_raisedCam->Get_Position() - camera.Get_Position()).Length());
	return s_raisedCam;
}

void drawFarView(CameraClass &gameCamera)
{
	GXDrawCost::Scope gxDrawCost(GXDrawCost::HORIZON);	// GeneralsX @feature ZeroHourEarth ZHE_DRAWLOG
	// THE GLOBE (28/11/2026): over the ceiling the eye is the orbit's, for this draw alone
	Real earthR = 0.0f;
	Vector3 centre;
	const Real groundZ = earthUnder(gameCamera, &earthR, &centre);
	if (s_orbitCam == nullptr) s_orbitCam = NEW_REF(CameraClass, ());
	const Bool orbiting = s_orbit > 1.0f && s_orbitCam != nullptr;
	if (orbiting) orbitCamera(gameCamera, *s_orbitCam, groundZ, earthR, centre);
	CameraClass &camera = orbiting ? *s_orbitCam : gameCamera;
	camera.Apply();
	// the haze's colour behind it all (the sky's place), the depth cleared for the levels' far-depth test
	const Vector3 haze(((s_hazeRgb >> 16) & 255) / 255.0f, ((s_hazeRgb >> 8) & 255) / 255.0f, (s_hazeRgb & 255) / 255.0f);
	DX8Wrapper::Clear(true, true, s_hazeOn ? haze : Vector3(0.55f, 0.62f, 0.70f), 0.0f, 1.0f, 0);
	// 27/11/2026 (the owner): the game's own sky, as over the near view (the water object draws it in the scene, which is
	// not drawn here): at the far depth, the land over it
	// the eye over the land, and the Earth's horizon that far below the eye's level (the far land's own curve)
	const Real eyeH = (camera.Get_Position() - centre).Length() - earthR;
	const Real dip = eyeH > 0.0f ? acosf(earthR / (earthR + eyeH)) : 0.0f;
	// how far into space: the sky goes black from 25 to 90 km; the globe shows past the far land's 650 km (it is under
	// it anyway), the far land goes from 1,200 to 3,500 km up; the clouds and their shadows from 30 to 120 km
	const Real upm = s_cloudUpm;
	const Real space = smooth01(15000.0f * upm, 70000.0f * upm, eyeH);
	const Real globeAmount = s_globeTex != nullptr && s_geoSet ? smooth01(20000.0f * upm, 60000.0f * upm, eyeH) : 0.0f;
	// (the far land is drawn over the globe without a depth test while it fades: high up, with the game camera's shallow
	// look, its far edge hung in space past the Earth's rim - gone by 800 km, where the globe's picture holds up)
	const Real landAmount = 1.0f - (s_globeTex != nullptr ? smooth01(logf(250000.0f * upm), logf(800000.0f * upm), logf(eyeH > 1.0f ? eyeH : 1.0f)) : 0.0f);
	s_lastEyeH = eyeH;
	s_cloudVis = 1.0f - smooth01(30000.0f * upm, 120000.0f * upm, eyeH);
	if (TheWaterRenderObj != nullptr) {
		RenderInfoClass rinfo(camera);
		TheWaterRenderObj->renderSkyBox(rinfo, dip);
		TheDX8MeshRenderer.Flush();
		DX8Wrapper::Apply_Render_State_Changes();
		ShaderClass::Invalidate();
		DX8Wrapper::Invalidate_Cached_Render_States();
		camera.Apply();
	}
	// 27/11/2026 (the owner): the haze up here too. The scene, which sets the fog, is not drawn: set here, for the far land
	// and the deck, off after. Gentle: it starts below the eye (the land under it stays clear), all haze a little past the
	// visibility - the far land and the horizon go into the sky's colour.
	// (the owner: the land far off was a grey wall) high up the air is clearer: from the near view's haze at the swap to
	// six times as far from ~5 km up - the mountains 100 km off stand faint in it
	// (28/11/2026) from space the air is a thin shell: the haze starts past the land under the eye and reaches over to the
	// rim - the land below clear, the far side hazy toward the limb; the globe in the same haze as the far land on it
	if (s_hazeOn) {
		const Real k = smooth01(kFarViewFull, kFarViewFull * 2.0f, s_aboveGround);
		const Real h = eyeH > 0.0f ? eyeH : 0.0f;
		const Real start = h * (0.7f + 1.3f * space) * k;
		DX8Wrapper::Set_Fog(true, haze, start, start + s_hazeEnd * (1.0f + 5.0f * k) + h * 12.0f * space);
	}
	// space: black over the sky, the stars, the globe under where the far land will be
	if (space > 0.004f || globeAmount > 0.004f) drawSpaceAndGlobe(camera, centre, earthR, space, globeAmount);
	if (landAmount >= 0.999f) {
		drawAfterScene(camera);
	} else if (landAmount > 0.004f) {
		// fading into the globe under it
		IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
		D3DVIEWPORT8 saved;
		if (dev != nullptr && SUCCEEDED(dev->GetViewport(&saved))) {
			TheDX8MeshRenderer.Flush();
			const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
			RenderViewport farVp = vp;
			farVp.min_z = 1.0f;
			farVp.max_z = 1.0f;
			drawLevels(camera, camera.Get_Position(), farVp, landAmount);
			Renderer::Set_Viewport(vp);
		}
	}
	// the real buildings, over the picture of their city: gone by 35 km up, where a tower is a pixel
	GXFarBuildings::drawFar(camera, landAmount * (1.0f - smooth01(15000.0f * upm, 35000.0f * upm, eyeH)), FALSE);
	// the smoke and the mushroom over the land, under the cloud deck (not from space: under a pixel there)
	if (space < 0.999f) drawParticles(camera);
	GXFarBuildings::giveBack(camera);
	if (s_cloudVis > 0.004f) drawClouds(camera);
	if (s_hazeOn) DX8Wrapper::Set_Fog(false, haze, 0.0f, 1.0f);
	// the air round the rim, seen from space
	drawAtmosphere(camera, centre, earthR, space * (s_globeTex != nullptr ? 1.0f : 0.0f));
	if (orbiting) gameCamera.Apply();
}

void setHaze(Bool on, UnsignedInt rgb, Real visibilityUnits)
{
	s_hazeOn = on;
	s_hazeRgb = rgb & 0x00FFFFFFu;
	s_hazeEnd = visibilityUnits > 1.0f ? visibilityUnits : 1.0f;
	fprintf(stderr, "[WORLD] haze: %s, colour %06X, all haze at %.0f units, scene %p\n", on ? "on" : "off", s_hazeRgb, s_hazeEnd,
		(void *)W3DDisplay::m_3DScene);
	if (W3DDisplay::m_3DScene == nullptr) return;
	W3DDisplay::m_3DScene->Set_Fog_Enable(on ? true : false);
	W3DDisplay::m_3DScene->Set_Fog_Color(Vector3(((s_hazeRgb >> 16) & 255) / 255.0f, ((s_hazeRgb >> 8) & 255) / 255.0f, (s_hazeRgb & 255) / 255.0f));
	// clear at the eye, all haze at the visibility: linear, the engine's own fog mode (vertex, by range where the card
	// can, else by depth)
	W3DDisplay::m_3DScene->Set_Fog_Range(0.0f, s_hazeEnd);
}

/** The plane map u = x * su + ou, v = y * sv + ov of the world, as a texture transform from camera space (the stage
takes the camera-space position; D3D's row vectors): the view's inverse, then the map. */
static void setPlaneMap(Int stage, const D3DXMATRIX &invView, Real su, Real ou, Real sv, Real ov)
{
	D3DXMATRIX m;
	memset(&m, 0, sizeof(m));
	m._11 = su; m._41 = ou;
	m._22 = sv; m._42 = ov;
	m._33 = 1.0f; m._44 = 1.0f;
	const D3DXMATRIX t = invView * m;
	DX8Wrapper::_Set_DX8_Transform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + stage), *(const Matrix4x4 *)&t);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_CAMERASPACEPOSITION);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_COUNT2);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
	DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_MIPFILTER, D3DTEXF_NONE);
}

Bool edgeFadeWanted()
{
	static const Bool s_bandOff = getenv("ZHE_EDGEBAND") != nullptr && getenv("ZHE_EDGEBAND")[0] == '0';	// test aid
	return !s_bandOff && s_active && s_edgeColourReady && s_levels[0].ready && s_edgeColour != nullptr;
}

Bool edgeFadeBegin(CameraClass &camera, Real x0, Real y0, Real x1, Real y1, Real &band)
{
	if (!edgeFadeWanted() || x1 <= x0 || y1 <= y0) return FALSE;
	const Real w = x1 - x0, h = y1 - y0;
	band = s_edgeBandChunks * s_chunkUnits;
	const Real most = (w < h ? w : h) * 0.25f;
	if (band > most) band = most;
	if (band <= 1.0f) return FALSE;
	// the mask: how much of the horizon over the ground, by the distance to the nearest edge (smoothstep), for this
	// rectangle's size and band (made again only when they change)
	if (s_edgeMask == nullptr) s_edgeMask = makeEdgeTexture();
	if (s_edgeMask == nullptr) return FALSE;
	if (fabsf(w - s_edgeMaskW) > 1.0f || fabsf(h - s_edgeMaskH) > 1.0f || fabsf(band - s_edgeMaskBand) > 1.0f) {
		const Bool ok = fillTexture(s_edgeMask, [&](Int tx, Int ty) {
			const Real px = (tx + 0.5f) / kEdgeTex * w, py = (ty + 0.5f) / kEdgeTex * h;
			Real d = px < w - px ? px : w - px;
			d = py < d ? py : d;
			d = h - py < d ? h - py : d;
			Real t = clamp01(1.0f - d / band);
			t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);		// smootherstep (27/11/2026): no visible start of the band
			return ((UnsignedInt)(t * 255.0f + 0.5f) << 24) | 0x00FFFFFFu;
		});
		if (!ok) return FALSE;
		s_edgeMaskW = w; s_edgeMaskH = h; s_edgeMaskBand = band;
	}
	// drawn a little nearer the eye than the ground (roads and decals lie a hair over it), at the ground's depth test
	Vector3 lift = camera.Get_Transform().Get_Z_Vector();		// the camera looks down its -Z: +Z points back at the eye
	lift.Normalize();
	lift *= kEdgeLift;
	Matrix3D world(true);
	world.Set_Translation(lift);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, world);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetAlphaShader;	// alpha blend, LEQUAL, no depth write; the terrain's forced fog fogs it
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, s_edgeColour);
	DX8Wrapper::Set_Texture(1, s_edgeMask);
	DX8Wrapper::Apply_Render_State_Changes();
	// the world from camera space; the lift taken off again, so the maps read the ground's own place
	Matrix4x4 view;
	DX8Wrapper::_Get_DX8_Transform(D3DTS_VIEW, view);
	D3DXMATRIX invView;
	float det = 0.0f;
	D3DXMatrixInverse(&invView, &det, (const D3DXMATRIX *)&view);
	// colour: vertex (i, j) of level 0 is texel (i, j); vertex h sits at the grid's chunk corner
	const Real spacing = s_edgeColourStep * cellUnits();
	const Int hc = (s_edgeColourN - 1) / 2;
	const Real ox = (s_edgeColourCcx - s_winCx) * s_chunkUnits, oy = (s_edgeColourCcy - s_winCy) * s_chunkUnits;
	const Real su = 1.0f / (spacing * kEdgeTex);
	setPlaneMap(0, invView, su, (-(ox + lift.X) / spacing + hc + 0.5f) / kEdgeTex, su, (-(oy + lift.Y) / spacing + hc + 0.5f) / kEdgeTex);
	// mask: the rectangle onto the whole texture
	setPlaneMap(1, invView, 1.0f / w, -(x0 + lift.X) / w, 1.0f / h, -(y0 + lift.Y) / h);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLORARG1, D3DTA_CURRENT);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
	DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Texture_Stage_State(2, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	return TRUE;
}

void edgeFadeEnd()
{
	for (Int stage = 0; stage < 2; ++stage) {
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(stage, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | stage);
	}
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
}

} // namespace GXHorizon
