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

// FILE: GXFarBuildings.cpp ///////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 World Exploration's real buildings from afar - see GXFarBuildings.h.
//
// BUFFERS. The corners (positions in absolute world units, the light in their colour) lie kind by kind in static vertex
// buffers of at most 65535 ("blocks"); they change only when a building burns. What is drawn is in the indices: three
// lists (missing in the window, outside it, all), each laid again when a building of it comes, goes or falls - at most
// ten times a second.
//
// THE DEPTH, past the window. The scene's far plane ends where the window's ground does (the shadow map's fit is made
// from it, so it stays), and the far land writes no depth. So: the pixels nothing of the scene covers are marked in the
// stencil; in those alone the far land's depth (GXHorizon::drawLandDepth) and the buildings are drawn with a far plane of
// their own; then the marked pixels' depth goes back to the far one. The smoke that follows finds what it always found.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "W3DDevice/GameClient/GXFarBuildings.h"
#include "W3DDevice/GameClient/GXFarBuildingsFile.h"
#include "W3DDevice/GameClient/GXHorizon.h"

#include "WW3D2/dx8wrapper.h"
#include "WW3D2/dx8fvf.h"
#include "WW3D2/dx8vertexbuffer.h"
#include "WW3D2/dx8indexbuffer.h"
#include "WW3D2/vertmaterial.h"
#include "WW3D2/shader.h"
#include "WW3D2/camera.h"
#include "WW3D2/Renderer.h"
#include "WW3D2/dx8renderer.h"
#include "WW3D2/texture.h"
#include "WW3D2/surfaceclass.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>		// TARGET_OS_IPHONE: the iPad draws the best known ones alone
#endif

namespace
{

using GXFarBuildings::Near;
using GXFarBuildings::Damage;

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
const Int kMost = 120;									// buildings drawn (the server sends the best known first)
#else
const Int kMost = 100000;
#endif
const Int kCornersPerBlock = 65535;
const Int kIndicesPerBuffer = 65532;		// a multiple of 3 under the 16-bit start and count of a draw
const Real kOwnNear = 200.0f;						// world units, the near plane past the window: 50 m
const Real kLandDropNear = 4.0f, kLandDropFar = 16.0f;	// how far under the drawn far land its depth lies (its grid is 40 m)
const Int kLattice = 1;									// farmodels.KINDS: seen through, both its sides drawn
const double kRelay = 0.1;							// s between two layings of a list

struct FarPiece { Int building, ruin, kind, block; Int firstCorner, corners, firstIndex, indices; };		///< a part; its corners in its block
struct FarBlock { std::vector<VertexFormatXYZDUV1> corners; std::vector<UnsignedInt> whole, burnt; DX8VertexBufferClass *vb = nullptr; Bool dirty = TRUE; };
typedef std::vector<std::vector<UnsignedInt> > Mips;

/** What the thread makes of a message. */
struct Made
{
	std::vector<unsigned char> raw;
	GXFarBuildings::Light light;
	GXFarBuildingsFile::Place place;		///< (its corners and pictures are gone once they are made use of)
	std::vector<FarPiece> pieces;
	std::vector<FarBlock> blocks;
	std::vector<Mips> pictures;
	double ms = 0.0;
	Bool ok = FALSE;
	std::atomic<bool> done{ false };
};

struct FarDraw { Int buffer, block, kind, start, triangles; };
struct FarList
{
	std::vector<DX8IndexBufferClass *> buffers;
	std::vector<FarDraw> draws;
	std::vector<Int> buildings;					///< of it, for the look whether any is in view
	Bool dirty = TRUE;
	double laidAt = -1.0e9;
};
enum { LIST_MISSING, LIST_OUTSIDE, LIST_ALL, LISTS };

struct Worker		// joined whatever ends the game
{
	std::thread thread;
	~Worker() { join(); }
	void join() { if (thread.joinable()) thread.join(); }
};

Worker s_worker;
std::shared_ptr<Made> s_coming, s_place;
std::vector<TextureClass *> s_pictures;
std::vector<Near> s_near;
std::vector<Damage> s_damage;
FarList s_lists[LISTS];
Real s_chunkUnits = 640.0f;
Int s_winCx = 0, s_winCy = 0;
CameraClass *s_widened = nullptr;				// drawFar's, until giveBack
float s_widenedNear = 0.0f, s_widenedFar = 0.0f;

double now()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

Bool isOff()		// ZHE_FARBUILDINGS=0: none (to compare)
{
	static const Bool s_off = getenv("ZHE_FARBUILDINGS") != nullptr && getenv("ZHE_FARBUILDINGS")[0] == '0';
	return s_off;
}

/** ZHE_FARBUILDINGS=2: a test aid - drawn for four seconds, not drawn for four, and said so: what they cost in one run. */
Bool isBlinkedOut()
{
	static const Bool s_blink = getenv("ZHE_FARBUILDINGS") != nullptr && getenv("ZHE_FARBUILDINGS")[0] == '2';
	if (!s_blink) return FALSE;
	static Int s_was = -1;
	const Int out = (Int)(now() * 0.25) & 1;
	if (out != s_was) fprintf(stderr, "[WORLD] far buildings: %s\n", out ? "blinked out" : "drawn again");
	s_was = out;
	return out != 0;
}

// ------------------------------------------------------------------------------------------------ the thread's part
UnsignedInt lit(const uint8_t rgb[3], const Real light[3])
{
	UnsignedInt out = 0xFF000000u;
	for (Int c = 0; c < 3; ++c) {
		const Real v = rgb[c] * (light[c] > 1.0f ? 1.0f : light[c]) * (248.0f / 255.0f) + 0.5f;		// (their models' plain material)
		out |= (UnsignedInt)(v > 255.0f ? 255.0f : v) << (16 - 8 * c);
	}
	return out;
}

/** A picture's mip chain. What is seen through keeps its look far off: the share that is solid is raised as it is averaged. */
Mips makeMips(const unsigned char *rgba, Int side, Bool lattice)
{
	Mips out(1);
	out[0].resize((size_t)side * side);
	for (size_t k = 0; k < out[0].size(); ++k, rgba += 4)
		out[0][k] = ((UnsignedInt)rgba[3] << 24) | ((UnsignedInt)rgba[0] << 16) | ((UnsignedInt)rgba[1] << 8) | rgba[2];
	for (Int s = side / 2; s >= 1; s /= 2) {
		const std::vector<UnsignedInt> &up = out.back();
		std::vector<UnsignedInt> down((size_t)s * s);
		for (Int y = 0; y < s; ++y) {
			for (Int x = 0; x < s; ++x) {
				const UnsignedInt q[4] = { up[(size_t)(2 * y) * 2 * s + 2 * x], up[(size_t)(2 * y) * 2 * s + 2 * x + 1],
					up[(size_t)(2 * y + 1) * 2 * s + 2 * x], up[(size_t)(2 * y + 1) * 2 * s + 2 * x + 1] };
				UnsignedInt v = 0;
				for (Int sh = 0; sh < 32; sh += 8) {
					UnsignedInt sum = 2;
					for (Int i = 0; i < 4; ++i) sum += (q[i] >> sh) & 255;
					sum /= 4;
					if (sh == 24 && lattice) sum = sum * 5 / 4 > 255 ? 255 : sum * 5 / 4;
					v |= sum << sh;
				}
				down[(size_t)y * s + x] = v;
			}
		}
		out.push_back(std::vector<UnsignedInt>());
		out.back().swap(down);
	}
	return out;
}

void make(std::shared_ptr<Made> m)
{
	const double t0 = now();
	GXFarBuildingsFile::Place &p = m->place;
	m->ok = GXFarBuildingsFile::read(m->raw.data(), m->raw.size(), p);
	std::vector<unsigned char>().swap(m->raw);
	if (m->ok) {
		for (uint32_t k = 0; k < p.kinds; ++k) m->pictures.push_back(makeMips(&p.pictures[(size_t)k * p.side * p.side * 4], (Int)p.side, k == kLattice));
		for (const GXFarBuildingsFile::Part &part : p.parts) {
			if (part.building >= kMost || part.indices < 3) continue;
			if (m->blocks.empty() || (Int)(m->blocks.back().corners.size() + part.corners) > kCornersPerBlock) m->blocks.push_back(FarBlock());
			FarBlock &b = m->blocks.back();
			FarPiece q;
			q.building = part.building; q.ruin = part.ruin; q.kind = part.kind; q.block = (Int)m->blocks.size() - 1;
			q.firstCorner = (Int)b.corners.size(); q.corners = (Int)part.corners;
			q.firstIndex = (Int)part.firstIndex; q.indices = (Int)part.indices;
			m->pieces.push_back(q);
			const GXFarBuildingsFile::Building &at = p.buildings[part.building];
			for (uint32_t k = 0; k < part.corners; ++k) {
				const GXFarBuildingsFile::Corner &c = p.corners[part.firstCorner + k];
				Real light[3] = { m->light.ambient[0], m->light.ambient[1], m->light.ambient[2] };
				for (Int l = 0; l < m->light.lights; ++l) {
					const Real *s = m->light.toSun[l];
					const Real d = c.nx * s[0] + c.ny * s[1] + c.nz * s[2];
					if (d > 0.0f) for (Int i = 0; i < 3; ++i) light[i] += d * m->light.diffuse[l][i];
				}
				VertexFormatXYZDUV1 v;
				v.x = (float)(at.x + c.x); v.y = (float)(at.y + c.y); v.z = at.z + c.z;
				v.diffuse = lit(part.colour, light);
				v.u1 = c.u; v.v1 = c.v;
				b.corners.push_back(v);
				b.whole.push_back(v.diffuse);
				b.burnt.push_back(lit(part.burnt, light));
			}
		}
		std::vector<GXFarBuildingsFile::Corner>().swap(p.corners);
		std::vector<uint8_t>().swap(p.pictures);
		std::vector<GXFarBuildingsFile::Part>().swap(p.parts);
	}
	m->ms = (now() - t0) * 1000.0;
	m->done = true;
}

// ------------------------------------------------------------------------------------------------ the game thread's
void release(FarList &l)
{
	for (size_t i = 0; i < l.buffers.size(); ++i) REF_PTR_RELEASE(l.buffers[i]);
	l = FarList();
}

TextureClass *uploadPicture(const Mips &mips)
{
	const unsigned side = 1u << (mips.size() - 1);
	TextureClass *t = NEW_REF(TextureClass, (side, side, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_ALL, TextureClass::POOL_MANAGED, false, false));
	if (t == nullptr) return nullptr;
	t->Get_Filter().Set_U_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
	t->Get_Filter().Set_V_Addr_Mode(TextureFilterClass::TEXTURE_ADDRESS_REPEAT);
	for (unsigned m = 0; m < mips.size(); ++m) {
		SurfaceClass *surf = t->Get_Surface_Level(m);
		if (surf == nullptr) { if (m == 0) REF_PTR_RELEASE(t); break; }
		const unsigned s = side >> m;
		int pitch = 0;
		unsigned char *bits = (unsigned char *)surf->Lock(&pitch);
		if (bits != nullptr) {
			for (unsigned y = 0; y < s; ++y) memcpy(bits + (size_t)y * pitch, &mips[m][(size_t)y * s], (size_t)s * 4);
			surf->Unlock();
		}
		REF_PTR_RELEASE(surf);
		if (bits == nullptr) { REF_PTR_RELEASE(t); break; }
	}
	return t;
}

/** The thread's work taken over when it is done. */
void collect()
{
	if (s_coming == nullptr || !s_coming->done) return;
	s_worker.join();
	std::shared_ptr<Made> m;
	m.swap(s_coming);
	if (!m->ok || m->pieces.empty()) {
		fprintf(stderr, "[WORLD] the real buildings from afar: %s\n", m->ok ? "none here" : "their message does not hold together");
		return;
	}
	for (size_t k = 0; k < m->pictures.size(); ++k) s_pictures.push_back(uploadPicture(m->pictures[k]));
	std::vector<Mips>().swap(m->pictures);
	const size_t n = (Int)m->place.buildings.size() < kMost ? m->place.buildings.size() : (size_t)kMost;
	s_near.assign(n, GXFarBuildings::NEAR_OBJECT);
	s_damage.assign(n, GXFarBuildings::WHOLE);
	s_place = m;
	fprintf(stderr, "[WORLD] the real buildings from afar: %d, %d corners in %d block(s), ready in %.0f ms\n", (Int)n,
		(Int)m->blocks.size() > 0 ? (Int)((m->blocks.size() - 1) * kCornersPerBlock + m->blocks.back().corners.size()) : 0, (Int)m->blocks.size(), m->ms);
}

/** The corners of a block on the card: once, and again when one of its buildings burnt. FALSE: it cannot be drawn. */
Bool upload(FarBlock &b)
{
	if (b.vb == nullptr) {
		b.vb = NEW_REF(DX8VertexBufferClass, (DX8_FVF_XYZDUV1, (unsigned short)b.corners.size(), DX8VertexBufferClass::USAGE_DEFAULT));
		b.dirty = TRUE;
	}
	if (b.vb == nullptr) return FALSE;
	if (!b.dirty) return TRUE;
	DX8VertexBufferClass::WriteLockClass lock(b.vb);
	void *v = lock.Get_Vertex_Array();
	if (v == nullptr) return FALSE;
	memcpy(v, b.corners.data(), b.corners.size() * sizeof(VertexFormatXYZDUV1));
	b.dirty = FALSE;
	return TRUE;
}

/** The indices of the buildings that belong to a list now, kind by kind, into as few buffers as they fit. */
void lay(Int which)
{
	FarList &l = s_lists[which];
	const double t = now();
	if (!l.dirty || t - l.laidAt < kRelay) return;
	l.dirty = FALSE;
	l.laidAt = t;
	l.draws.clear();
	l.buildings.clear();
	auto in = [&](size_t b) {
		return which == LIST_ALL || s_near[b] == (which == LIST_MISSING ? GXFarBuildings::NEAR_MISSING : GXFarBuildings::NEAR_OUTSIDE);
	};
	for (size_t b = 0; b < s_near.size(); ++b) if (in(b)) l.buildings.push_back((Int)b);
	std::vector<std::vector<UnsignedShort> > full;
	for (size_t k = 0; k < s_place->pieces.size(); ++k) {
		const FarPiece &p = s_place->pieces[k];
		if (!in(p.building) || (p.ruin != 0) != (s_damage[p.building] == GXFarBuildings::RUIN)) continue;
		for (Int done = 0; done < p.indices;) {
			if (full.empty() || (Int)full.back().size() >= kIndicesPerBuffer) { full.push_back(std::vector<UnsignedShort>()); full.back().reserve(kIndicesPerBuffer); }
			std::vector<UnsignedShort> &to = full.back();
			const Int room = kIndicesPerBuffer - (Int)to.size(), n = p.indices - done < room ? p.indices - done : room;
			const Int buffer = (Int)full.size() - 1;
			if (l.draws.empty() || l.draws.back().buffer != buffer || l.draws.back().block != p.block || l.draws.back().kind != p.kind) {
				const FarDraw d = { buffer, p.block, p.kind, (Int)to.size(), 0 };
				l.draws.push_back(d);
			}
			const uint16_t *from = &s_place->place.indices[(size_t)p.firstIndex + done];
			for (Int i = 0; i < n; ++i) to.push_back((UnsignedShort)(from[i] + p.firstCorner));
			l.draws.back().triangles += n / 3;
			done += n;
		}
	}
	while (l.buffers.size() < full.size()) l.buffers.push_back(nullptr);
	for (size_t i = 0; i < full.size(); ++i) {
		if (l.buffers[i] == nullptr) l.buffers[i] = NEW_REF(DX8IndexBufferClass, ((unsigned short)kIndicesPerBuffer, DX8IndexBufferClass::USAGE_DEFAULT));
		if (l.buffers[i] == nullptr) { l.draws.clear(); return; }
		DX8IndexBufferClass::WriteLockClass lock(l.buffers[i]);
		UnsignedShort *dst = lock.Get_Index_Array();
		if (dst != nullptr) memcpy(dst, full[i].data(), full[i].size() * sizeof(UnsignedShort));
	}
}

Vector3 windowOrigin() { return Vector3(-(Real)s_winCx * s_chunkUnits, -(Real)s_winCy * s_chunkUnits, 0.0f); }

Bool anyInView(const CameraClass &camera, const FarList &l)
{
	const Vector3 o = windowOrigin();
	for (size_t i = 0; i < l.buildings.size(); ++i) {
		const GXFarBuildingsFile::Building &b = s_place->place.buildings[l.buildings[i]];
		const Real half = b.high * 0.5f;
		const SphereClass s(Vector3(o.X + (Real)b.x, o.Y + (Real)b.y, b.z + half), sqrtf(b.reach * b.reach + half * half));
		if (!camera.Cull_Sphere(s)) return TRUE;
	}
	return FALSE;
}

/** How far the farthest of them is from the eye, and their own size. */
Real reachFrom(const Vector3 &eye)
{
	Real most = 0.0f;
	const Vector3 o = windowOrigin();
	for (size_t i = 0; i < s_near.size(); ++i) {
		const GXFarBuildingsFile::Building &b = s_place->place.buildings[i];
		const Vector3 d(o.X + (Real)b.x - eye.X, o.Y + (Real)b.y - eye.Y, b.z - eye.Z);
		const Real r = d.Length() + b.reach + b.high;
		if (r > most) most = r;
	}
	return most * 1.02f;
}

enum FarPass { PASS_WHOLE, PASS_DEPTH, PASS_BLEND };		///< colour and depth; the depth alone; `amount` of the colour where that depth is theirs

void drawList(const FarList &l, FarPass pass, Real amount)
{
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(windowOrigin()));
	DX8Wrapper::Set_Texture(1, nullptr);
	for (size_t i = 0; i < l.draws.size(); ++i) {
		const FarDraw &d = l.draws[i];
		FarBlock &b = s_place->blocks[d.block];
		if (!upload(b) || s_pictures[d.kind] == nullptr) continue;
		ShaderClass shader = pass == PASS_BLEND ? ShaderClass::_PresetAlphaShader : ShaderClass::_PresetOpaqueShader;
		shader.Set_Texturing(ShaderClass::TEXTURING_ENABLE);
		shader.Set_Depth_Compare(ShaderClass::PASS_LEQUAL);
		shader.Set_Depth_Mask(pass == PASS_BLEND ? ShaderClass::DEPTH_WRITE_DISABLE : ShaderClass::DEPTH_WRITE_ENABLE);
		shader.Set_Color_Mask(pass == PASS_DEPTH ? ShaderClass::COLOR_WRITE_DISABLE : ShaderClass::COLOR_WRITE_ENABLE);
		shader.Set_Cull_Mode(d.kind == kLattice ? ShaderClass::CULL_MODE_DISABLE : ShaderClass::CULL_MODE_ENABLE);
		if (d.kind == kLattice && pass != PASS_BLEND) shader.Set_Alpha_Test(ShaderClass::ALPHATEST_ENABLE);
		shader.Set_Fog_Func(pass != PASS_DEPTH && DX8Wrapper::Get_Fog_Enable() ? ShaderClass::FOG_ENABLE : ShaderClass::FOG_DISABLE);
		DX8Wrapper::Set_Shader(shader);
		DX8Wrapper::Set_Texture(0, s_pictures[d.kind]);
		DX8Wrapper::Set_Vertex_Buffer(b.vb);
		DX8Wrapper::Set_Index_Buffer(l.buffers[d.buffer], 0);
		DX8Wrapper::Apply_Render_State_Changes();
		DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXCOORDINDEX, D3DTSS_TCI_PASSTHRU | 0);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLOROP, D3DTOP_MODULATE2X);		// (the picture's 128 is the wall's own colour)
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		if (pass == PASS_BLEND) {
			DX8Wrapper::Set_DX8_Render_State(D3DRS_TEXTUREFACTOR, (UnsignedInt)(amount * 255.0f + 0.5f) << 24);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		} else {
			DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
		}
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSU, D3DTADDRESS_WRAP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_ADDRESSV, D3DTADDRESS_WRAP);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(0, D3DTSS_MIPFILTER, D3DTEXF_LINEAR);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		DX8Wrapper::Set_DX8_Texture_Stage_State(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		DX8Wrapper::Draw_Triangles((unsigned short)d.start, (unsigned short)d.triangles, 0, (unsigned short)b.corners.size());
	}
}

/** Nothing of these states is left for the next pass. */
void leave()
{
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	ShaderClass::Invalidate();
	DX8Wrapper::Invalidate_Cached_Render_States();
}

/** A sheet over the whole picture at the far depth, no colour: for what the stencil states set round it do. */
void drawSheet(const CameraClass &camera, const RenderViewport &farVp, Bool writeDepth)
{
	float zn = 0.0f, zf = 0.0f;
	camera.Get_Clip_Planes(zn, zf);
	const Matrix3D &tm = camera.Get_Transform();
	const Real d = zn * 4.0f, side = d * 8.0f;
	const Vector3 middle = camera.Get_Position() - tm.Get_Z_Vector() * d, x = tm.Get_X_Vector() * side, y = tm.Get_Y_Vector() * side;
	const Vector3 at[4] = { middle - x - y, middle + x - y, middle + x + y, middle - x + y };
	DynamicVBAccessClass vb(BUFFER_TYPE_DYNAMIC_DX8, dynamic_fvf_type, 4);
	DynamicIBAccessClass ib(BUFFER_TYPE_DYNAMIC_DX8, 6);
	{
		DynamicVBAccessClass::WriteLockClass lock(&vb);
		DynamicIBAccessClass::WriteLockClass lockib(&ib);
		VertexFormatXYZNDUV2 *v = lock.Get_Formatted_Vertex_Array();
		UnsignedShort *i = lockib.Get_Index_Array();
		if (v == nullptr || i == nullptr) return;
		memset(v, 0, sizeof(VertexFormatXYZNDUV2) * 4);
		for (Int k = 0; k < 4; ++k) { v[k].x = at[k].X; v[k].y = at[k].Y; v[k].z = at[k].Z; v[k].diffuse = 0xFFFFFFFFu; }
		const UnsignedShort order[6] = { 0, 1, 2, 0, 2, 3 };
		memcpy(i, order, sizeof(order));
	}
	Renderer::Set_Viewport(farVp);
	VertexMaterialClass *vmat = VertexMaterialClass::Get_Preset(VertexMaterialClass::PRELIT_DIFFUSE);
	DX8Wrapper::Set_Material(vmat);
	REF_PTR_RELEASE(vmat);
	ShaderClass shader = ShaderClass::_PresetOpaqueSolidShader;
	shader.Set_Color_Mask(ShaderClass::COLOR_WRITE_DISABLE);
	shader.Set_Depth_Compare(writeDepth ? ShaderClass::PASS_ALWAYS : ShaderClass::PASS_LEQUAL);
	shader.Set_Depth_Mask(writeDepth ? ShaderClass::DEPTH_WRITE_ENABLE : ShaderClass::DEPTH_WRITE_DISABLE);
	shader.Set_Cull_Mode(ShaderClass::CULL_MODE_DISABLE);
	shader.Set_Fog_Func(ShaderClass::FOG_DISABLE);
	DX8Wrapper::Set_Shader(shader);
	DX8Wrapper::Set_Texture(0, nullptr);
	DX8Wrapper::Set_Texture(1, nullptr);
	DX8Wrapper::Set_Transform(D3DTS_WORLD, Matrix3D(true));
	DX8Wrapper::Set_Vertex_Buffer(vb);
	DX8Wrapper::Set_Index_Buffer(ib, 0);
	DX8Wrapper::Apply_Render_State_Changes();
	DX8Wrapper::Set_DX8_Render_State(D3DRS_ZENABLE, D3DZB_TRUE);
	DX8Wrapper::Draw_Triangles(0, 2, 0, 4);
}

void stencil(D3DCMPFUNC func, UnsignedInt pass, UnsignedInt zfail)
{
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, TRUE);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILFUNC, func);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILREF, 1);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILMASK, 0xffffffff);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILWRITEMASK, 0xffffffff);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILZFAIL, zfail);
	DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILPASS, pass);
}

Bool viewportNow(RenderViewport &vp)
{
	IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
	D3DVIEWPORT8 v;
	if (dev == nullptr || FAILED(dev->GetViewport(&v))) return FALSE;
	vp.x = (unsigned int)v.X; vp.y = (unsigned int)v.Y; vp.width = (unsigned int)v.Width; vp.height = (unsigned int)v.Height;
	vp.min_z = v.MinZ; vp.max_z = v.MaxZ;
	return TRUE;
}

/** ZHE_TRACE: what is drawn, now and then. */
void trace(Int which, Real amount)
{
	static const Bool s_trace = getenv("ZHE_TRACE") != nullptr;
	static double s_said[LISTS] = { -1.0e9, -1.0e9, -1.0e9 };
	static const char *const s_name[LISTS] = { "in the window", "past the window", "the far view" };
	if (!s_trace || now() - s_said[which] < 5.0) return;
	s_said[which] = now();
	const FarList &l = s_lists[which];
	Int triangles = 0;
	for (size_t i = 0; i < l.draws.size(); ++i) triangles += l.draws[i].triangles;
	fprintf(stderr, "[WORLD] far buildings, %s: %d buildings, %d draws, %d triangles, amount %.2f\n", s_name[which], (Int)l.buildings.size(), (Int)l.draws.size(), triangles, amount);
}

} // namespace

namespace GXFarBuildings
{

void reset()
{
	s_worker.join();
	s_coming.reset();
	if (s_place != nullptr) for (size_t i = 0; i < s_place->blocks.size(); ++i) REF_PTR_RELEASE(s_place->blocks[i].vb);
	s_place.reset();
	for (size_t i = 0; i < s_pictures.size(); ++i) REF_PTR_RELEASE(s_pictures[i]);
	s_pictures.clear();
	for (Int l = 0; l < LISTS; ++l) release(s_lists[l]);
	s_near.clear();
	s_damage.clear();
	s_widened = nullptr;
}

void submit(const unsigned char *data, size_t size, const Light &light)
{
	if (data == nullptr || isOff()) return;
	reset();
	s_coming = std::make_shared<Made>();
	s_coming->raw.assign(data, data + size);
	s_coming->light = light;
	s_worker.thread = std::thread(make, s_coming);
}

void setWindow(Real chunkUnits, Int winCx, Int winCy)
{
	s_chunkUnits = chunkUnits;
	s_winCx = winCx;
	s_winCy = winCy;
}

Int count()
{
	collect();
	return s_place != nullptr ? (Int)s_near.size() : 0;
}

void where(Int building, unsigned long long *id, double *x, double *y)
{
	const GXFarBuildingsFile::Building &b = s_place->place.buildings[building];
	*id = b.id;
	*x = b.x;
	*y = b.y;
}

Damage damageOf(Int building) { return s_damage[building]; }

void set(Int building, Near nearView, Damage damage)
{
	if (s_place == nullptr || building < 0 || building >= (Int)s_near.size()) return;
	const Near wasNear = s_near[building];
	const Damage was = s_damage[building];
	if (wasNear == nearView && was == damage) return;
	s_near[building] = nearView;
	s_damage[building] = damage;
	const Bool fell = (was == RUIN) != (damage == RUIN);
	if (fell) s_lists[LIST_ALL].dirty = TRUE;
	if (wasNear == NEAR_MISSING || nearView == NEAR_MISSING) s_lists[LIST_MISSING].dirty = TRUE;
	if (wasNear == NEAR_OUTSIDE || nearView == NEAR_OUTSIDE) s_lists[LIST_OUTSIDE].dirty = TRUE;
	if ((was == BURNT) == (damage == BURNT)) return;
	for (size_t k = 0; k < s_place->pieces.size(); ++k) {
		const FarPiece &p = s_place->pieces[k];
		if (p.building != building || p.ruin) continue;
		FarBlock &b = s_place->blocks[p.block];
		const std::vector<UnsignedInt> &from = damage == BURNT ? b.burnt : b.whole;
		for (Int i = p.firstCorner; i < p.firstCorner + p.corners; ++i) b.corners[i].diffuse = from[i];
		b.dirty = TRUE;
	}
}

void drawNear(CameraClass &camera)
{
	if (count() == 0 || isBlinkedOut()) return;
	lay(LIST_MISSING);
	lay(LIST_OUTSIDE);
	const FarList &missing = s_lists[LIST_MISSING], &outside = s_lists[LIST_OUTSIDE];
	RenderViewport vp;
	if (!viewportNow(vp)) return;
	if (!missing.draws.empty() && anyInView(camera, missing)) {
		TheDX8MeshRenderer.Flush();
		drawList(missing, PASS_WHOLE, 1.0f);
		leave();
		trace(LIST_MISSING, 1.0f);
	}
	if (outside.draws.empty() || !DX8Wrapper::Has_Stencil()) return;
	float zNear = 0.0f, zFar = 0.0f;
	camera.Get_Clip_Planes(zNear, zFar);
	camera.Set_Clip_Planes(kOwnNear, reachFrom(camera.Get_Position()));
	if (anyInView(camera, outside)) {
		TheDX8MeshRenderer.Flush();
		camera.Apply();
		RenderViewport farVp = vp;
		farVp.min_z = farVp.max_z = 1.0f;
		stencil(D3DCMP_ALWAYS, D3DSTENCILOP_REPLACE, D3DSTENCILOP_ZERO);		// marked: where nothing of the scene is
		drawSheet(camera, farVp, FALSE);
		Renderer::Set_Viewport(vp);
		stencil(D3DCMP_EQUAL, D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP);
		GXHorizon::drawLandDepth(camera, kLandDropNear);
		stencil(D3DCMP_EQUAL, D3DSTENCILOP_KEEP, D3DSTENCILOP_KEEP);
		drawList(outside, PASS_WHOLE, 1.0f);
		stencil(D3DCMP_EQUAL, D3DSTENCILOP_ZERO, D3DSTENCILOP_ZERO);				// their depth: the far one again
		drawSheet(camera, farVp, TRUE);
		DX8Wrapper::Set_DX8_Render_State(D3DRS_STENCILENABLE, FALSE);
		leave();
		trace(LIST_OUTSIDE, 1.0f);
	}
	camera.Set_Clip_Planes(zNear, zFar);
	camera.Apply();
	Renderer::Set_Viewport(vp);
}

void drawFar(CameraClass &camera, Real amount, Bool clearDepth)
{
	if (amount <= 0.004f || count() == 0 || isBlinkedOut()) return;
	lay(LIST_ALL);
	const FarList &all = s_lists[LIST_ALL];
	RenderViewport vp;
	if (all.draws.empty() || !viewportNow(vp)) return;
	giveBack(camera);
	float zNear = 0.0f, zFar = 0.0f;
	camera.Get_Clip_Planes(zNear, zFar);
	const Real reach = reachFrom(camera.Get_Position());
	if (zFar < reach) {
		s_widened = &camera;
		s_widenedNear = zNear;
		s_widenedFar = zFar;
		// (the near plane out too, 25 m at most: 10 units to 60,000 leave the depth steps of 20 at the far end)
		const Real nearer = reach * 0.002f < 100.0f ? reach * 0.002f : 100.0f;
		camera.Set_Clip_Planes(zNear > nearer ? zNear : nearer, reach);
	}
	TheDX8MeshRenderer.Flush();
	camera.Apply();
	Renderer::Set_Viewport(vp);
	if (clearDepth) {
		IDirect3DDevice8 *dev = DX8Wrapper::_Get_D3D_Device8();
		if (dev != nullptr) dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
	}
	if (anyInView(camera, all)) {
		GXHorizon::drawLandDepth(camera, kLandDropFar);
		if (amount >= 0.996f) {
			drawList(all, PASS_WHOLE, 1.0f);
		} else {
			// their depth first, then the colour of what is nearest alone: no back walls through the front ones
			drawList(all, PASS_DEPTH, 1.0f);
			drawList(all, PASS_BLEND, amount);
		}
		leave();
		trace(LIST_ALL, amount);
	}
}

void giveBack(CameraClass &camera)
{
	if (s_widened != &camera) return;
	s_widened = nullptr;
	camera.Set_Clip_Planes(s_widenedNear, s_widenedFar);
	camera.Apply();
}

} // namespace GXFarBuildings
