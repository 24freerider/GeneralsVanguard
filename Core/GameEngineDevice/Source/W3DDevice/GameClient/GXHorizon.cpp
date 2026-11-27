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
#include "d3dx8math.h"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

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
};
struct SatBuilt
{
	unsigned int serial;
	Int level, ccx, ccy, step, n, size;
	std::vector<std::vector<UnsignedInt> > mips;	///< 0xFFRRGGBB, level 0 size * size, then halves
	std::vector<UnsignedInt> atVertex;					///< the picture at each grid vertex (n * n), for the edge band
};

struct Level
{
	DX8VertexBufferClass *vb = nullptr;
	// the satellite picture (drawn when its grid is this level's: ccx, ccy, step, n)
	TextureClass *sat = nullptr;
	Int satCcx = 0, satCcy = 0, satStep = 0, satN = 0;
	std::vector<UnsignedInt> satAtVertex;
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
};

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
	for (Int j = 0; j < n; ++j) {
		for (Int i = 0; i < n; ++i) {
			const size_t k = (size_t)j * n + i;
			const Real x = (i - h) * spacing, y = (j - h) * spacing;
			const Real d = sqrtf(x * x + y * y);
			Real z = job.heights[k];
			if (!(z > -1.0e7f && z < 1.0e7f)) z = 0.0f;
			if (look.earthRadius > 0.0f) z -= d * d / (2.0f * look.earthRadius);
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
	for (Int s = s0 / 2; s >= 1; s /= 2) {
		const std::vector<UnsignedInt> &up = b->mips.back();
		const Int su = s * 2;
		std::vector<UnsignedInt> down((size_t)s * s);
		for (Int y = 0; y < s; ++y) {
			for (Int x = 0; x < s; ++x) {
				const UnsignedInt q[4] = { up[(size_t)(2 * y) * su + 2 * x], up[(size_t)(2 * y) * su + 2 * x + 1],
					up[(size_t)(2 * y + 1) * su + 2 * x], up[(size_t)(2 * y + 1) * su + 2 * x + 1] };
				UnsignedInt r = 0, g = 0, bl = 0;
				for (Int i = 0; i < 4; ++i) { r += (q[i] >> 16) & 255; g += (q[i] >> 8) & 255; bl += q[i] & 255; }
				down[(size_t)y * s + x] = 0xFF000000u | ((r + 2) / 4 << 16) | ((g + 2) / 4 << 8) | ((bl + 2) / 4);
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
			{
				DX8VertexBufferClass::WriteLockClass lock(lv.vb);
				VertexFormatXYZDUV1 *v = (VertexFormatXYZDUV1 *)lock.Get_Vertex_Array();
				if (v != nullptr) memcpy(v, b->vertices.data(), b->vertices.size() * sizeof(VertexFormatXYZDUV1));
			}
			lv.ccx = b->ccx; lv.ccy = b->ccy; lv.step = b->step; lv.n = b->n;
			lv.ready = TRUE;
			std::vector<UnsignedInt> cover(b->vertices.size());
			lv.light.resize(b->vertices.size());
			for (size_t k = 0; k < b->vertices.size(); ++k) {
				cover[k] = 0xFF000000u | (b->vertices[k].diffuse & 0x00FFFFFFu);
				lv.light[k] = (unsigned char)(b->vertices[k].diffuse >> 24);
			}
			lv.coverColours = cover;
			lv.colours = cover;
			if (b->level == 0) refreshEdgeColour(lv, lv.coverColours);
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

void reset()
{
	++s_serial;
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
		s_asked[l] = FALSE;
	}
	s_edgeColourReady = FALSE;		// the textures stay for the next world
}

void setWindow(Real chunkUnits, Int cellsPerChunk, Int winCx, Int winCy)
{
	s_chunkUnits = chunkUnits;
	s_cellsPerChunk = cellsPerChunk > 0 ? cellsPerChunk : 64;
	s_winCx = winCx;
	s_winCy = winCy;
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

void submitSatellite(Int level, Int ccx, Int ccy, Int step, Int n, Int size, const unsigned char *rgb)
{
	// a power of two (the mip chain halves down to one pixel), 64..4096
	if (level < 0 || level >= LEVELS || rgb == nullptr || size < 64 || size > 4096 || (size & (size - 1)) != 0) return;
	SatJob *job = new SatJob;
	job->serial = s_serial;
	job->level = level; job->ccx = ccx; job->ccy = ccy; job->step = step; job->n = n; job->size = size;
	job->rgb.assign(rgb, rgb + (size_t)size * size * 3);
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
		DX8Wrapper::Set_Shader(sat ? textured : shader);
		DX8Wrapper::Set_Texture(0, sat ? src->sat : nullptr);
		DX8Wrapper::Apply_Render_State_Changes();
		if (sat) {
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
			static const Bool s_satDebug = getenv("ZHE_SATDEBUG") != nullptr;		// the picture alone (a test aid)
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, s_satDebug ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE2X);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE | D3DTA_ALPHAREPLICATE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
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
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, fading ? D3DZB_FALSE : D3DZB_TRUE);
		DX8Wrapper::Set_Vertex_Buffer(lv.vb);
		for (size_t p = 0; p < lv.ib.size(); ++p) {
			if (lv.ib[p] == nullptr || lv.ibCount[p] < 3) continue;
			DX8Wrapper::Set_Index_Buffer(lv.ib[p], 0);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(lv.ibCount[p] / 3), 0, (unsigned short)(lv.n * lv.n));
		}
	}
	// what the satellite (and the fade) set up must not stay for the next pass
	DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
	DX8Wrapper::Set_Texture(0, nullptr);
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
	drawLevels(camera, camera.Get_Position(), farVp);
	Renderer::Set_Viewport(savedVp);
}

// the far view's heights (world units above the ground under the camera). Measured at Poltar, a 6.4 km window: at 7500
// the detailed view draws in ~29 ms; at the 13,000 of the Debug menu's ceiling ~38 ms here, ~100 ms on the owner's PC.
// 27/11/2026 (the owner): no switch - from kFarFadeFrom up the far land is drawn over the scene, more of it with the
// height, and from kFarViewFull up alone. (The owner, again: gentler - 7500..9000 smoothstep -> 6000..10500 smootherstep,
// flat at both ends: it starts and ends without a visible edge.)
static const Real kFarFadeFrom = 6000.0f, kFarViewFull = 10500.0f;
static Real s_farLast = 0.0f;		// farViewAmount's last answer (the clouds of the passage follow it)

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

void drawCloudPassage()
{
	static const Bool s_off = getenv("ZHE_CLOUDS") != nullptr && getenv("ZHE_CLOUDS")[0] == '0';
	const Real t = farViewLast();
	if (s_off || t <= 0.001f || t >= 0.999f || TheDisplay == nullptr || TheTacticalView == nullptr) return;
	if (!makeClouds()) return;
	// thickest halfway, none at the ends (sin^0.6: it closes in early and opens late - the swap stays hidden)
	const Real cover = powf(sinf(t * 3.14159265f), 0.6f);
	const Int W = (Int)TheDisplay->getWidth(), H = (Int)TheDisplay->getHeight();
	// the white of the cloud's inside, under the layers
	TheDisplay->drawFillRect(0, 0, W, H, ((UnsignedInt)(cover * 0.55f * 255.0f) << 24) | 0x00E6EBF0u);
	const Coord3D cam = TheTacticalView->getPosition();
	for (Int layer = 0; layer < 2; ++layer) {
		// a layer's tile grows as the camera rises (t): the clouds come at the eye and pass it
		const Real size = (Real)H * (layer == 0 ? 0.9f : 1.6f) * (0.55f + 1.6f * t);
		const Real par = layer == 0 ? 0.06f : 0.11f;
		Real ox = fmodf(cam.x * par + (layer == 0 ? 0.0f : size * 0.37f), size);
		Real oy = fmodf(-cam.y * par + (layer == 0 ? 0.0f : size * 0.61f), size);
		if (ox < 0.0f) ox += size;
		if (oy < 0.0f) oy += size;
		// growing about the screen's middle
		const Real cx = W * 0.5f, cy = H * 0.5f;
		const Real startX = cx - ceilf((cx + ox) / size) * size - ox, startY = cy - ceilf((cy + oy) / size) * size - oy;
		const UnsignedInt alpha = (UnsignedInt)(clamp01(cover * (layer == 0 ? 0.95f : 0.8f)) * 255.0f);
		// tile edges on whole pixels, each tile ending where the next begins (an overlap doubled the alpha: a line)
		for (Real y = startY; y < H; y += size)
			for (Real x = startX; x < W; x += size)
				TheDisplay->drawImage(s_cloudImage, (Int)floorf(x), (Int)floorf(y), (Int)floorf(x + size), (Int)floorf(y + size),
					(alpha << 24) | 0x00FFFFFFu);
	}
}

Real farViewAmount(Real heightAboveGround)
{
	static const Bool s_off = getenv("ZHE_FARVIEW") != nullptr && getenv("ZHE_FARVIEW")[0] == '0';	// never (to compare)
	static Int s_state = 0;		// 0 none, 1 fading, 2 full: logged when it changes
	collect();
	Real t = 0.0f;
	if (!s_off && s_active && s_levels[0].ready && s_levels[1].ready) {
		t = clamp01((heightAboveGround - kFarFadeFrom) / (kFarViewFull - kFarFadeFrom));
		t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);		// smootherstep: no change of pace at either end
	}
	// and eased in time (~0.35 s): a quick turn of the wheel through the band does not flash it in or out
	{
		static std::chrono::steady_clock::time_point s_last;
		static Real s_eased = 0.0f;
		const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
		Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 1.0f;
		s_last = now;
		dt = dt < 0.0f ? 0.0f : dt > 1.0f ? 1.0f : dt;
		s_eased += (t - s_eased) * (1.0f - expf(-dt * 6.0f));
		if (fabsf(t - s_eased) < 0.003f) s_eased = t;
		t = s_eased;
	}
	{
		static const char *s_force = getenv("ZHE_FARFADE");		// a test aid: this much of it at any height (0..1)
		if (s_force != nullptr && s_active) t = clamp01((Real)atof(s_force));
	}
	s_farLast = t;
	const Int state = t <= 0.0f ? 0 : t >= 1.0f ? 2 : 1;
	if (state != s_state) {
		s_state = state;
		fprintf(stderr, "[WORLD] far view %s at %.0f above the ground\n", state == 2 ? "on" : state == 1 ? "fading in" : "off",
			heightAboveGround);
	}
	return t;
}

void drawFarViewOver(CameraClass &camera, Real amount)
{
	collect();
	if (!s_active || amount <= 0.0f) return;
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 saved;
	if (dev == nullptr || FAILED(dev->GetViewport(&saved))) return;
	TheDX8MeshRenderer.Flush();
	const RenderViewport vp = { (unsigned int)saved.X, (unsigned int)saved.Y, (unsigned int)saved.Width, (unsigned int)saved.Height, saved.MinZ, saved.MaxZ };
	drawLevels(camera, camera.Get_Position(), vp, amount);
	Renderer::Set_Viewport(vp);
}

void drawFarView(CameraClass &camera)
{
	camera.Apply();
	// the haze's colour behind it all (the sky's place), the depth cleared for the levels' far-depth test
	const Vector3 haze(((s_hazeRgb >> 16) & 255) / 255.0f, ((s_hazeRgb >> 8) & 255) / 255.0f, (s_hazeRgb & 255) / 255.0f);
	DX8Wrapper::Clear(true, true, s_hazeOn ? haze : Vector3(0.55f, 0.62f, 0.70f), 0.0f, 1.0f, 0);
	drawAfterScene(camera);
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
	return s_active && s_edgeColourReady && s_levels[0].ready && s_edgeColour != nullptr;
}

Bool edgeFadeBegin(CameraClass &camera, Real x0, Real y0, Real x1, Real y1, Real &band)
{
	if (!edgeFadeWanted() || x1 <= x0 || y1 <= y0) return FALSE;
	const Real w = x1 - x0, h = y1 - y0;
	band = kEdgeBandChunks * s_chunkUnits;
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
