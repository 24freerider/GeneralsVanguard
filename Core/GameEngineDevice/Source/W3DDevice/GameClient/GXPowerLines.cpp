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

// FILE: GXPowerLines.cpp /////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 17/12/2026: the power lines' wires (GXPowerLines.h).
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXPowerLines.h"

#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/shader.h"
#include "WW3D2/camera.h"
#include "WW3D2/dx8renderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>

#include "Common/GameType.h"
#include "GameClient/FXList.h"							// the sparks where a wire tears
#include "GameLogic/TerrainLogic.h"					// the ground a fallen wire lies on

namespace GXPowerLines
{
namespace
{
const Int kPieces = 10;									///< a wire's curve: so many straight pieces
const Real kWide[2] = { 1.3f, 0.9f };		///< a conductor's strips, a thin wire's (world units: ~0.3 m and ~0.2 m)
const UnsignedInt kColour[2] = { 0xB8262A2Eu, 0xA0303438u };	///< ARGB: dark steel, a little see-through
const Real kHideAbove = 2200.0f;				///< the camera higher above the ground than this (~550 m): none drawn
const Int kMostCorners = 40000;					///< in one buffer: its indices (1.5 a corner) under 65536, 16-bit
const Int kCornersPerWire = kPieces * 8;
const double kFallSeconds = 1.0;				///< a wire falling, from its end going down to lying on the ground
const Real kFallenSag = 0.12f;					///< of its span: how far a wire hanging from one end dips (the ground stops it)
const Real kOnGround = 1.0f;						///< a fallen wire this far over the ground (units)
const char *const kSparks = "FX_CarWallSpark";

struct Part { DX8VertexBufferClass *vb = nullptr; DX8IndexBufferClass *ib = nullptr; Int corners = 0, indices = 0; };
/// What of a chunk's wires is down: per wire, bits 1 / 2 its first / second end, and since when (falling)
struct Falls
{
	std::shared_ptr<const Wires> wires;
	std::vector<unsigned char> down;
	std::vector<double> since;
};

typedef std::map<std::pair<Int, Int>, std::shared_ptr<const Wires>> Cells;
Cells s_cells, s_named;
std::map<std::pair<Int, Int>, Falls> s_falls;
std::vector<Part> s_parts, s_fallParts;
Bool s_dirty = FALSE, s_fallDirty = FALSE;
Real s_chunkUnits = 640.0f;
Int s_winCx = 0, s_winCy = 0, s_laidCx = 0x7fffffff, s_laidCy = 0x7fffffff;
Real s_height = 0.0f;
Int s_wires = 0, s_fallen = 0;
double s_fallingUntil = 0.0;

double now()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename T> T take(const unsigned char *&p)
{
	T v;
	memcpy(&v, p, sizeof(T));
	p += sizeof(T);
	return v;
}

void release(std::vector<Part> &parts)
{
	for (size_t i = 0; i < parts.size(); ++i) {
		REF_PTR_RELEASE(parts[i].vb);
		REF_PTR_RELEASE(parts[i].ib);
	}
	parts.clear();
}

/** A chunk's falls, as they are for these wires (others: none yet). */
const Falls *fallsOf(const std::pair<Int, Int> &key, const std::shared_ptr<const Wires> &wires)
{
	std::map<std::pair<Int, Int>, Falls>::const_iterator f = s_falls.find(key);
	return f != s_falls.end() && f->second.wires == wires ? &f->second : nullptr;
}

Real groundAt(Real x, Real y)
{
	return TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(x, y) : 0.0f;
}

/** Buffers of wires: each a curve of kPieces, each piece two crossed strips. */
class Layer
{
public:
	explicit Layer(std::vector<Part> &parts) : m_parts(parts) {}
	~Layer() { flush(); }
	void wire(const Vector3 &a, const Vector3 &b, Real sag, Int thin, Bool toGround)
	{
		if ((Int)m_corners.size() + kCornersPerWire > kMostCorners) flush();
		Vector3 along = b - a;
		along.Z = 0.0f;
		const Real len = along.Length();
		if (!(len > 1.0f)) return;
		const Real half = kWide[thin] * 0.5f;
		const Vector3 side(-along.Y / len * half, along.X / len * half, 0.0f), up(0.0f, 0.0f, half);
		Vector3 p = a;
		for (Int k = 1; k <= kPieces; ++k) {
			const Real t = (Real)k / kPieces;
			Vector3 q = a + (b - a) * t - Vector3(0.0f, 0.0f, sag * 4.0f * t * (1.0f - t));
			if (toGround) q.Z = std::max(q.Z, groundAt(q.X, q.Y) + kOnGround);
			for (Int strip = 0; strip < 2; ++strip) {
				const Vector3 &d = strip ? up : side;
				const UnsignedShort n = (UnsignedShort)m_corners.size();
				corner(p - d, kColour[thin]);
				corner(p + d, kColour[thin]);
				corner(q + d, kColour[thin]);
				corner(q - d, kColour[thin]);
				const UnsignedShort quad[6] = { n, (UnsignedShort)(n + 1), (UnsignedShort)(n + 2), n, (UnsignedShort)(n + 2), (UnsignedShort)(n + 3) };
				m_indices.insert(m_indices.end(), quad, quad + 6);
			}
			p = q;
		}
	}
	void flush()
	{
		if (m_indices.empty()) return;
		Part part;
		part.vb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)m_corners.size(), DX8VertexBufferClass::USAGE_DEFAULT));
		part.ib = NEW_REF(DX8IndexBufferClass, ((unsigned short)m_indices.size(), DX8IndexBufferClass::USAGE_DEFAULT));
		if (part.vb != nullptr && part.ib != nullptr) {
			DX8VertexBufferClass::WriteLockClass lock(part.vb);
			DX8IndexBufferClass::WriteLockClass lockib(part.ib);
			void *v = lock.Get_Vertex_Array();
			UnsignedShort *i = lockib.Get_Index_Array();
			if (v != nullptr && i != nullptr) {
				memcpy(v, m_corners.data(), m_corners.size() * sizeof(VertexFormatXYZDUV1));
				memcpy(i, m_indices.data(), m_indices.size() * sizeof(UnsignedShort));
				part.corners = (Int)m_corners.size();
				part.indices = (Int)m_indices.size();
			}
		}
		if (part.indices > 0) m_parts.push_back(part);
		else {
			REF_PTR_RELEASE(part.vb);
			REF_PTR_RELEASE(part.ib);
		}
		m_corners.clear();
		m_indices.clear();
	}
private:
	void corner(const Vector3 &p, UnsignedInt colour)
	{
		VertexFormatXYZDUV1 c;
		c.x = p.X; c.y = p.Y; c.z = p.Z;
		c.diffuse = colour;
		c.u1 = 0.0f; c.v1 = 0.0f;
		m_corners.push_back(c);
	}
	std::vector<Part> &m_parts;
	std::vector<VertexFormatXYZDUV1> m_corners;
	std::vector<UnsignedShort> m_indices;
};

Vector3 origin(const std::pair<Int, Int> &key)
{
	return Vector3((Real)(key.first - s_winCx) * s_chunkUnits, (Real)(key.second - s_winCy) * s_chunkUnits, 0.0f);
}

/** Every standing wire of the window's chunks into the buffers, from the window's corner (as the game's own world is). */
void lay()
{
	release(s_parts);
	s_dirty = FALSE;
	s_laidCx = s_winCx;
	s_laidCy = s_winCy;
	s_wires = 0;
	Layer layer(s_parts);
	for (Cells::const_iterator it = s_cells.begin(); it != s_cells.end(); ++it) {
		const Vector3 o = origin(it->first);
		const Falls *falls = fallsOf(it->first, it->second);
		const std::vector<Wire> &wires = it->second->wires;
		for (size_t i = 0; i < wires.size(); ++i) {
			if (falls != nullptr && falls->down[i] != 0) continue;
			const Wire &w = wires[i];
			layer.wire(o + Vector3(w.a[0], w.a[1], w.a[2]), o + Vector3(w.b[0], w.b[1], w.b[2]), w.sag, (w.kind & KIND_THIN) ? 1 : 0, FALSE);
			++s_wires;
		}
	}
}

/** The fallen wires (few): hanging from the end that stands to the ground, or lying on it; falling, part of the way. */
void layFallen(double t)
{
	release(s_fallParts);
	s_fallDirty = FALSE;
	s_fallen = 0;
	Layer layer(s_fallParts);
	for (Cells::const_iterator it = s_cells.begin(); it != s_cells.end(); ++it) {
		const Falls *falls = fallsOf(it->first, it->second);
		if (falls == nullptr) continue;
		const Vector3 o = origin(it->first);
		const std::vector<Wire> &wires = it->second->wires;
		for (size_t i = 0; i < wires.size(); ++i) {
			if (falls->down[i] == 0) continue;
			const Wire &w = wires[i];
			Real e = falls->since[i] > 0.0 ? (Real)((t - falls->since[i]) / kFallSeconds) : 1.0f;
			e = e < 0.0f ? 0.0f : e > 1.0f ? 1.0f : e;
			e *= e;																							// (it drops: slow, then fast)
			Vector3 a = o + Vector3(w.a[0], w.a[1], w.a[2]), b = o + Vector3(w.b[0], w.b[1], w.b[2]);
			if (falls->down[i] & 1) a.Z += (groundAt(a.X, a.Y) + kOnGround - a.Z) * e;
			if (falls->down[i] & 2) b.Z += (groundAt(b.X, b.Y) + kOnGround - b.Z) * e;
			Vector3 span = b - a;
			span.Z = 0.0f;
			const Real sag = w.sag + (kFallenSag * span.Length() - w.sag) * e;
			layer.wire(a, b, sag > w.sag ? sag : w.sag, (w.kind & KIND_THIN) ? 1 : 0, TRUE);
			++s_fallen;
		}
	}
}

void drawParts(const std::vector<Part> &parts, Int &triangles)
{
	for (size_t i = 0; i < parts.size(); ++i) {
		const Part &part = parts[i];
		DX8Wrapper::Set_Vertex_Buffer(part.vb);
		DX8Wrapper::Set_Index_Buffer(part.ib, 0);
		DX8Wrapper::Draw_Triangles(0, (unsigned short)(part.indices / 3), 0, (unsigned short)part.corners);
		triangles += part.indices / 3;
	}
}
} // namespace

std::shared_ptr<const Wires> read(const unsigned char *data, size_t size, size_t &trailer)
{
	trailer = 0;
	if (data == nullptr || size < 16 || memcmp(data + size - 4, "PWL1", 4) != 0) return nullptr;
	const unsigned char *p = data + size - 8;
	const UnsignedInt body = take<UnsignedInt>(p);
	if (body < 8 || body > size - 8) return nullptr;
	const unsigned char *start = data + size - 8 - body;
	if (memcmp(start, "PWL1", 4) != 0) return nullptr;
	p = start + 4;
	const UnsignedInt count = take<UnsignedInt>(p);
	if (count > 100000 || 8 + (size_t)count * 48 != body) return nullptr;
	auto out = std::make_shared<Wires>();
	out->wires.reserve(count);
	for (UnsignedInt i = 0; i < count; ++i) {
		Wire w;
		for (Int k = 0; k < 3; ++k) w.a[k] = take<float>(p);
		for (Int k = 0; k < 3; ++k) w.b[k] = take<float>(p);
		w.sag = take<float>(p);
		w.kind = take<unsigned char>(p);
		p += 3;
		w.ids[0] = take<unsigned long long>(p);
		w.ids[1] = take<unsigned long long>(p);
		const Bool sane = std::isfinite(w.a[0]) && std::isfinite(w.a[1]) && std::isfinite(w.a[2]) && std::isfinite(w.b[0]) &&
			std::isfinite(w.b[1]) && std::isfinite(w.b[2]) && std::isfinite(w.sag) && std::fabs(w.sag) < 1.0e4f &&
			std::fabs(w.a[0] - w.b[0]) < 1.0e4f && std::fabs(w.a[1] - w.b[1]) < 1.0e4f;
		if (sane) out->wires.push_back(w);
	}
	trailer = (size_t)body + 8;
	return out;
}

void reset()
{
	release(s_parts);
	release(s_fallParts);
	s_cells.clear();
	s_named.clear();
	s_falls.clear();
	s_dirty = s_fallDirty = FALSE;
	s_laidCx = s_laidCy = 0x7fffffff;
	s_fallingUntil = 0.0;
}

void setWindow(Real chunkUnits, Int winCx, Int winCy)
{
	s_chunkUnits = chunkUnits;
	s_winCx = winCx;
	s_winCy = winCy;
}

void begin() { s_named.clear(); }

void put(Int cx, Int cy, const std::shared_ptr<const Wires> &wires)
{
	if (wires != nullptr && !wires->wires.empty()) s_named[std::make_pair(cx, cy)] = wires;
}

void end()
{
	if (s_named.size() != s_cells.size() || !std::equal(s_named.begin(), s_named.end(), s_cells.begin())) {
		s_cells.swap(s_named);
		s_dirty = s_fallDirty = TRUE;
		for (std::map<std::pair<Int, Int>, Falls>::iterator f = s_falls.begin(); f != s_falls.end();) {
			Cells::const_iterator c = s_cells.find(f->first);
			if (c == s_cells.end() || c->second != f->second.wires) f = s_falls.erase(f);
			else ++f;
		}
	}
	s_named.clear();
}

Bool any() { return !s_cells.empty(); }

void look(const std::function<Bool(unsigned long long id, Bool house)> &down)
{
	const double t = now();
	const FXList *sparks = nullptr;
	Bool looked = FALSE;
	for (Cells::const_iterator it = s_cells.begin(); it != s_cells.end(); ++it) {
		Falls &falls = s_falls[it->first];
		const Bool first = falls.wires != it->second;		// (what is down already lies down: no falling, no sparks)
		const std::vector<Wire> &wires = it->second->wires;
		if (first) {
			falls.wires = it->second;
			falls.down.assign(wires.size(), 0);
			falls.since.assign(wires.size(), 0.0);
		}
		const Vector3 o = origin(it->first);
		for (size_t i = 0; i < wires.size(); ++i) {
			const Wire &w = wires[i];
			unsigned char d = 0;
			if (w.ids[0] != 0 && down(w.ids[0], FALSE)) d |= 1;
			if (w.ids[1] != 0 && down(w.ids[1], (w.kind & KIND_TO_HOUSE) != 0)) d |= 2;
			if (d == falls.down[i]) continue;
			const Bool fresh = (d & ~falls.down[i]) != 0;
			if (!falls.down[i] || d == 0) s_dirty = TRUE;			// (in the laid buffer, or back in it)
			falls.down[i] = d;
			s_fallDirty = TRUE;
			if (first || !fresh) continue;
			falls.since[i] = t;
			s_fallingUntil = std::max(s_fallingUntil, t + kFallSeconds);
			// sparks where it tore: at the end that still stands, else where it fell
			if (!looked) { looked = TRUE; sparks = TheFXListStore != nullptr ? TheFXListStore->findFXList(kSparks) : nullptr; }
			if (sparks == nullptr) continue;
			const Bool atB = (d & 2) == 0;
			Coord3D at;
			at.x = o.X + (atB ? w.b[0] : w.a[0]);
			at.y = o.Y + (atB ? w.b[1] : w.a[1]);
			at.z = atB ? w.b[2] : w.a[2];
			FXList::doFXPos(sparks, &at);
		}
	}
}

void setCameraHeight(Real height) { s_height = height; }

void draw(CameraClass &camera)
{
	(void)camera;
	if (s_height > kHideAbove) return;
	const double t0 = now();
	if (s_dirty || s_laidCx != s_winCx || s_laidCy != s_winCy) {
		lay();
		s_fallDirty = TRUE;
	}
	if (s_fallDirty || t0 < s_fallingUntil + 0.1) layFallen(t0);
	if (s_parts.empty() && s_fallParts.empty()) return;
	TheDX8MeshRenderer.Flush();
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetOpaqueShader;
	shader.Set_Texturing(ShaderClass::TEXTURING_DISABLE);
	shader.Set_Src_Blend_Func(ShaderClass::SRCBLEND_SRC_ALPHA);
	shader.Set_Dst_Blend_Func(ShaderClass::DSTBLEND_ONE_MINUS_SRC_ALPHA);
	shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
	shader.Set_Depth_Mask(ShaderClass::DEPTH_WRITE_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Fog_Func(DX8Wrapper::Get_Fog_Enable() ? ShaderClass::FOG_ENABLE : ShaderClass::FOG_DISABLE);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	Int triangles = 0;
	drawParts(s_parts, triangles);
	drawParts(s_fallParts, triangles);
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static double s_said = -1.0e9;
	if (s_trace && t0 - s_said >= 5.0) {
		s_said = t0;
		fprintf(stderr, "[WORLD] power lines: %d wires, %d fallen, %d draws, %d triangles, %.2f ms\n", s_wires, s_fallen,
			(Int)(s_parts.size() + s_fallParts.size()), triangles, (now() - t0) * 1000.0);
	}
}
} // namespace GXPowerLines
