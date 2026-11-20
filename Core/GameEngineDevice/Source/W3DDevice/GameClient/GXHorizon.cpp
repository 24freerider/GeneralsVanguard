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
	Int level, ccx, ccy, step, n;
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

struct Level
{
	DX8VertexBufferClass *vb = nullptr;
	std::vector<DX8IndexBufferClass *> ib;		///< parts of at most kIndicesPerPart, drawn in order
	std::vector<Int> ibCount;
	Int ccx = 0, ccy = 0, step = 1, n = 0;
	Bool ready = FALSE;
	Int camI = -100000, camJ = -100000;				///< the camera cell the order was laid for
	Int holeKey = -1;													///< level 1: the level 0 grid its hole was cut for
	Int indices = 0;
};

const Int kIndicesPerPart = 65532;		// a multiple of 3 under the 16-bit index count of a buffer and a draw

std::mutex s_lock;											// s_jobs, s_done, s_quit
std::condition_variable s_wake;
std::deque<Job *> s_jobs;
std::deque<Built *> s_done;
Bool s_quit = FALSE;
std::thread s_thread;
unsigned int s_serial = 1;							// game thread; jobs and results carry the one they were made under
Bool s_active = FALSE;
Real s_chunkUnits = 640.0f;
Int s_cellsPerChunk = 64;
Int s_winCx = 0, s_winCy = 0;
Level s_levels[GXHorizon::LEVELS];
Bool s_asked[GXHorizon::LEVELS] = {};

inline Real cellUnits() { return s_chunkUnits / (Real)(s_cellsPerChunk > 0 ? s_cellsPerChunk : 64); }

inline Real clamp01(Real v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/** A job's vertices: the grid's samples round its middle, z dropped by the Earth's curve, each one the colour of its
cover lit by the map's lights from the slope there, faded into the haze with distance. The worker's part. */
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
	const Real hazeR = ((look.haze >> 16) & 255) / 255.0f, hazeG = ((look.haze >> 8) & 255) / 255.0f, hazeB = (look.haze & 255) / 255.0f;
	const Real hazeSpan = look.hazeFull > look.hazeStart ? look.hazeFull - look.hazeStart : 1.0f;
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
			Real r = base[k * 3] * clamp01(lr);
			Real g = base[k * 3 + 1] * clamp01(lg);
			Real b = base[k * 3 + 2] * clamp01(lb);
			Real t = clamp01((d - look.hazeStart) / hazeSpan);
			t = t * (2.0f - t) * 0.85f;		// eases in; the farthest land keeps a trace of its own colour
			r += (hazeR - r) * t; g += (hazeG - g) * t; b += (hazeB - b) * t;
			VertexFormatXYZDUV1 &v = out[k];
			v.x = x; v.y = y; v.z = z;
			v.diffuse = 0xFF000000u | ((UnsignedInt)(clamp01(r) * 255.0f + 0.5f) << 16) |
				((UnsignedInt)(clamp01(g) * 255.0f + 0.5f) << 8) | (UnsignedInt)(clamp01(b) * 255.0f + 0.5f);
			v.u1 = 0.0f; v.v1 = 0.0f;
		}
	}
}

void workerMain()
{
	for (;;) {
		Job *job = nullptr;
		{
			std::unique_lock<std::mutex> lock(s_lock);
			s_wake.wait(lock, [] { return s_quit || !s_jobs.empty(); });
			if (s_quit) return;
			job = s_jobs.front();
			s_jobs.pop_front();
		}
		const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
		Built *built = new Built;
		built->serial = job->serial;
		built->level = job->level; built->ccx = job->ccx; built->ccy = job->ccy; built->step = job->step; built->n = job->n;
		buildVertices(*job, built->vertices);
		built->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		delete job;
		std::lock_guard<std::mutex> lock(s_lock);
		s_done.push_back(built);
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
		s_jobs.clear();
		s_done.clear();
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

/** The finished meshes of this world into static vertex buffers (the game thread; the device is its). */
void collect()
{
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
	}
	for (Int l = 0; l < LEVELS; ++l) {
		releaseLevel(s_levels[l]);
		s_asked[l] = FALSE;
	}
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

Bool has(Int level)
{
	return level >= 0 && level < LEVELS && (s_levels[level].ready || s_asked[level]);
}

static void drawLevels(CameraClass &camera, const Vector3 &eye, const RenderViewport &farVp)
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
	ShaderClass shader = ShaderClass::_PresetAlphaShader;	// LEQUAL, no depth write, vertex alpha (opaque: 255), no fog
	shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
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
		fprintf(stderr, "[WORLD] horizon depth: zenable %lu func %lu write %lu, viewport %lu,%lu %lux%lu z %.3f..%.3f\n",
			(unsigned long)zEnable, (unsigned long)zFunc, (unsigned long)zWrite, (unsigned long)vp.X, (unsigned long)vp.Y,
			(unsigned long)vp.Width, (unsigned long)vp.Height, vp.MinZ, vp.MaxZ);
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
		DX8Wrapper::Set_Vertex_Buffer(lv.vb);
		for (size_t p = 0; p < lv.ib.size(); ++p) {
			if (lv.ib[p] == nullptr || lv.ibCount[p] < 3) continue;
			DX8Wrapper::Set_Index_Buffer(lv.ib[p], 0);
			DX8Wrapper::Draw_Triangles(0, (unsigned short)(lv.ibCount[p] / 3), 0, (unsigned short)(lv.n * lv.n));
		}
	}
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

} // namespace GXHorizon
