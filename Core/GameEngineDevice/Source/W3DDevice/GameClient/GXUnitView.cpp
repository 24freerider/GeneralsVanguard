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

// FILE: GXUnitView.cpp ///////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 27/11/2026 World Exploration: playing as one unit (GXUnitView.h says what).
// Every platform alike: the keys are the engine's raw key messages, the sight is the game's own cursor (no captured,
// hidden mouse - a touch screen aims and fires the same way), the camera is the tactical view's (View.h gxCameraEye),
// drawn at the unit's DRAWN pose (render interpolation), so it glides at any frame rate.
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXUnitView.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/MessageStream.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingTemplate.h"
#include "Common/ThingFactory.h"
#include "Common/Team.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameFont.h"
#include "GameClient/GUICallbacks.h"
#include "GameClient/Image.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/Mouse.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/LocomotorSet.h"
#include "GameLogic/Module/UpdateModule.h"		// ProjectileUpdateInterface: a locked rocket homes
#include "GameLogic/AIStateMachine.h"	// (TurretAI's base)
#include "GameLogic/TurretAI.h"		// a tank's turret, turned by the mouse
#include "GameLogic/PartitionManager.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/ContainModule.h"		// an Overlord's riders (its gattling)
#include "Common/FileSystem.h"
#include "Common/File.h"
#include "WW3D2/texture.h"
#include "WW3D2/surfaceclass.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"		// NO_MAX_SHOTS_LIMIT
#include "Common/GameEngine.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>
#include <string>

extern Bool gxWorldKeyHeld(Int key);										// GameClient.cpp
extern Bool (*gxWorldUnitInput)(const GameMessage *msg);	// GameClient.cpp

GXUnitView *GXUnitView::s_current = nullptr;

namespace
{
const Real kPi = 3.14159265f;
const Real kFovFirst = 70.0f * kPi / 180.0f, kFovFirstZoom = 24.0f * kPi / 180.0f;	// horizontal
const Real kFovThird = 60.0f * kPi / 180.0f, kFovThirdZoom = 32.0f * kPi / 180.0f;
const Real kPitchLo = -40.0f * kPi / 180.0f, kPitchHi = 35.0f * kPi / 180.0f;
const Real kPitchHiAir = 80.0f * kPi / 180.0f;		// a tilting turret's view: up at aircraft (28/11/2026)
const Real kTurnRate = 160.0f * kPi / 180.0f;		// a second, the cursor at the screen's very edge
const Real kPitchRate = 70.0f * kPi / 180.0f;
const Real kKeyTurnRate = 110.0f * kPi / 180.0f;	// Q / E
const Real s_lookSpeed = 1.0f;										// mouselook: 1 = 0.15 degrees a pixel
const Real kDeadX = 0.30f, kDeadY = 0.40f;
const Real kNoLimitReach = 4000.0f;								// the shots' ray (the unit's view has no limit of reach)
const Real kLockCone = 7.0f * 3.14159265f / 180.0f;				// an aircraft's lock: within this of the sight
const Real kLockReach = 3000.0f;
// an aircraft's height over the ground (Space / C, a plane's tilt): 15 units .. 750 m (the clouds' base is ~1.75 km)
const Real kHullTurnRate = 60.0f * 3.14159265f / 180.0f;	// a tank's hull, A / D standing (a second)
const Real kHullSteer = 35.0f * 3.14159265f / 180.0f;		// a tank's hull, A / D while it drives: its goal this far off the hull
const Real kAirReloadSeconds = 5.0f;		// an aircraft's empty clip, full again (the owner, 28/11/2026)
const Real kFlyLowest = 15.0f;
const Real kFlyHighest = 3000.0f;
const Real kScopeFov =9.0f * 3.14159265f / 180.0f;				// a sniper's scope				// of the half screen: the cursor aims there, the view stands

// ZHE_UNITVIEW=1 (a test aid, nobody at the keys): at 15 s the player's first unit in third person, W held 18..24 s with
// the view turning (Q) 20..22 s, first person at 25 s, fire at the nearest enemy 27..31 s
const Bool s_test = getenv("ZHE_UNITVIEW") != nullptr && getenv("ZHE_UNITVIEW")[0] == '1';
Real s_testSecond = 0.0f;
// ZHE_UNITVIEW_FLY=<seconds> (with it): a long straight run instead - W held from 18 s that long, the third person kept,
// no turn, no fire, no zoom (a jet's flight over the streamed world, 28/11/2026)
const Real s_testFly = getenv("ZHE_UNITVIEW_FLY") != nullptr ? (Real)atof(getenv("ZHE_UNITVIEW_FLY")) : 0.0f;

Bool held(Int key)
{
	if (s_test && s_testFly > 0.0f)
		return (key == KEY_W && s_testSecond >= 18.0f && s_testSecond < 18.0f + s_testFly) ||
			(key == KEY_Q && s_testSecond >= 22.0f && s_testSecond < 24.0f);		// the view turned a moment (a tank's turret follows)
	if (s_test && ((key == KEY_W && s_testSecond >= 18.0f && s_testSecond < 24.0f) || (key == KEY_Q && s_testSecond >= 20.0f && s_testSecond < 22.0f)))
		return TRUE;
	return TheGameEngine != nullptr && TheGameEngine->isActive() && gxWorldKeyHeld(key);
}

/** How fast the cursor's place turns the view: none in the middle, growing (squared) towards the edge. */
Real edgeRate(Real n, Real dead)
{
	const Real a = fabsf(n);
	if (a <= dead) return 0.0f;
	Real t = (a - dead) / (1.0f - dead);
	t = t > 1.0f ? 1.0f : t;
	return (n < 0.0f ? -1.0f : 1.0f) * t * t;
}
}

// ------------------------------------------------------------------------------------------------ the weapon's look
namespace
{
double nowSeconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** A first person's weapon picture (tools/gen_weapons.py): a 32-bit TGA from Data\ZeroHourEarth\Weapons through the
engine's file system, made a texture the first time it is drawn; its muzzle from weapons.txt. */
struct WeaponArt
{
	Image *image = nullptr;
	Real w = 0.0f, h = 0.0f, muzzleX = 0.0f, muzzleY = 0.0f;
	Real cropX = 0.0f, cropY = 0.0f, frameW = 0.0f, frameH = 0.0f;	///< its place in the first person's whole view (0: none)
	Bool tried = FALSE;
};
std::map<std::string, WeaponArt> s_art;

Bool readWhole(const char *path, std::vector<unsigned char> &out)
{
	File *f = TheFileSystem != nullptr ? TheFileSystem->openFile(path, File::READ | File::BINARY) : nullptr;
	if (f == nullptr) return FALSE;
	const Int n = f->size();
	out.resize(n > 0 ? (size_t)n : 0);
	const Int got = n > 0 ? f->read(out.data(), n) : 0;
	f->close();
	return n > 0 && got == n;
}

WeaponArt *weaponArt(const char *name)
{
	WeaponArt &a = s_art[name];
	if (a.tried) return a.image != nullptr ? &a : nullptr;
	a.tried = TRUE;
	std::vector<unsigned char> d;
	const std::string path = std::string("Data\\ZeroHourEarth\\Weapons\\") + name + ".tga";
	if (!readWhole(path.c_str(), d) || d.size() < 18) {
		fprintf(stderr, "[WORLD] unit view: no %s (run tools/gen_weapons.py)\n", path.c_str());
		return nullptr;
	}
	const Int idLen = d[0], type = d[2], w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bits32 = d[16];
	const Bool topDown = (d[17] & 0x20) != 0;
	if (type != 2 || bits32 != 32 || w <= 0 || h <= 0 || d.size() < (size_t)(18 + idLen) + (size_t)w * h * 4) return nullptr;
	TextureClass *tex = MSGNEW("TextureClass") TextureClass(w, h, WW3D_FORMAT_A8R8G8B8, MIP_LEVELS_1);
	SurfaceClass *surface = tex != nullptr ? tex->Get_Surface_Level() : nullptr;
	if (surface == nullptr) {
		if (tex != nullptr) REF_PTR_RELEASE(tex);
		return nullptr;
	}
	SurfaceClass::SurfaceDescription sd;
	surface->Get_Description(sd);
	int pitch = 0;
	void *bits = surface->Lock(&pitch);
	const unsigned int bpp = Get_Bytes_Per_Pixel(sd.Format);
	if (bits != nullptr) {
		const unsigned char *px = &d[18 + idLen];
		for (Int y = 0; y < h; ++y) {
			const unsigned char *row = px + (size_t)(topDown ? y : h - 1 - y) * w * 4;
			for (Int x = 0; x < w; ++x) {
				const Color c = GameMakeColor(row[4 * x + 2], row[4 * x + 1], row[4 * x], row[4 * x + 3]);
				surface->Draw_Pixel(x, y, ARGB_Color_To_WW3D_Color(sd.Format, c), bpp, bits, pitch);
			}
		}
		surface->Unlock();
	}
	REF_PTR_RELEASE(surface);
	a.image = newInstance(Image);
	Region2D uv;
	uv.lo.x = 0.0f; uv.lo.y = 0.0f;
	uv.hi.x = 1.0f; uv.hi.y = 1.0f;
	a.image->setStatus(IMAGE_STATUS_RAW_TEXTURE);
	a.image->setRawTextureData(tex);
	a.image->setUV(&uv);
	a.image->setTextureWidth(w);
	a.image->setTextureHeight(h);
	ICoord2D size;
	size.x = w;
	size.y = h;
	a.image->setImageSize(&size);
	a.w = (Real)w;
	a.h = (Real)h;
	a.muzzleX = (Real)w * 0.25f;
	a.muzzleY = (Real)h * 0.37f;
	std::vector<unsigned char> list;
	if (readWhole("Data\\ZeroHourEarth\\Weapons\\weapons.txt", list)) {
		list.push_back(0);
		const char *p = (const char *)list.data();
		while (p != nullptr && *p != 0) {
			char n[32] = { 0 };
			float cx = 0.0f, cy = 0.0f, cw = 0.0f, ch = 0.0f, fw = 0.0f, fh = 0.0f, mx = 0.0f, my = 0.0f;
			if (sscanf(p, "%31s %f %f %f %f %f %f %f %f", n, &cx, &cy, &cw, &ch, &fw, &fh, &mx, &my) == 9 && strcmp(n, name) == 0) {
				a.cropX = cx; a.cropY = cy; a.frameW = fw; a.frameH = fh; a.muzzleX = mx; a.muzzleY = my;
			}
			p = strchr(p, '\n');
			if (p != nullptr) ++p;
		}
	}
	fprintf(stderr, "[WORLD] unit view: the weapon %s - %dx%d, its muzzle at %.0f,%.0f\n", name, w, h, a.muzzleX, a.muzzleY);
	return &a;
}

/** The weapon an infantryman carries in the first person (tools/render_viewmodels.py): by what he is - a sniper, a
rocket soldier, a gunner, a pistol man - and his side's look. nullptr: nothing in his hands (a hacker, a worker). */
Bool nameHas(const char *n, const char *part)
{
	for (const char *p = n; *p != 0; ++p) {
		const char *a = p, *b = part;
		while (*a != 0 && *b != 0 && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { ++a; ++b; }
		if (*b == 0) return TRUE;
	}
	return FALSE;
}

const char *weaponFor(const Object *u)
{
	const char *n = u != nullptr && u->getTemplate() != nullptr ? u->getTemplate()->getName().str() : "";
	const Bool gla = nameHas(n, "GLA"), china = nameHas(n, "China"), usa = nameHas(n, "America");
	if (nameHas(n, "Hacker") || nameHas(n, "BlackLotus") || nameHas(n, "Worker") || nameHas(n, "Terrorist")) return nullptr;
	if (nameHas(n, "Pathfinder")) return "sniper_usa";
	if (nameHas(n, "Jarmen") || nameHas(n, "Sniper")) return usa ? "sniper_usa" : "svd_gla";
	if (nameHas(n, "MissileDefender")) return "launcher_usa";
	if (nameHas(n, "TankHunter")) return "launcher_china";
	if (nameHas(n, "TunnelDefender") || nameHas(n, "RPG") || nameHas(n, "Rocket")) return china ? "launcher_china" : usa ? "launcher_usa" : "rpg7_gla";
	if (nameHas(n, "MiniGun")) return "minigun_china";
	if (nameHas(n, "Hijacker") || nameHas(n, "Saboteur") || nameHas(n, "Pilot") || nameHas(n, "Pistol") || nameHas(n, "Agent"))
		return usa ? "pistol_usa" : "pistol_gla";
	if (nameHas(n, "AngryMob") && !nameHas(n, "AK")) return nullptr;		// rocks and bottles: empty hands for now
	if (gla) return "ak47_gla";
	if (china) return "qbz95_china";
	if (usa) return "m4_usa";
	return "ak47_gla";
}
}
Bool GXUnitView::scopeView(const Object *u) const
{
	const char *w = u != nullptr && u->isKindOf(KINDOF_INFANTRY) ? weaponFor(u) : nullptr;
	return w != nullptr && (strcmp(w, "sniper_usa") == 0 || strcmp(w, "svd_gla") == 0);
}

Bool GXUnitView::barrelView(const Object *u) const
{
	return u != nullptr && u->isKindOf(KINDOF_VEHICLE) && !u->isKindOf(KINDOF_AIRCRAFT);
}

void GXUnitView::onShot(Object *u, Object *target)
{
	m_shotAt = nowSeconds();
	const Bool infantry = u != nullptr && u->isKindOf(KINDOF_INFANTRY);
	// (the owner, 28/11/2026: no shake of the view firing - first person, then third person too; the weapon on screen
	// still recoils, the sight still spreads)
	(void)infantry;
	m_spread += infantry ? 5.0f : 9.0f;
	if (m_spread > 40.0f) m_spread = 40.0f;
	if (target != nullptr && target->getBodyModule() != nullptr) {
		m_hitTarget = target->getID();
		m_hitHealth = target->getBodyModule()->getHealth();
		m_hitWatchUntil = m_shotAt + 1.5;
	}
}

// ------------------------------------------------------------------------------------------------ the mode
Object *GXUnitView::unit() const
{
	if (m_unit == INVALID_ID || TheGameLogic == nullptr) return nullptr;
	Object *o = TheGameLogic->findObjectByID(m_unit);
	return o != nullptr && !o->isEffectivelyDead() ? o : nullptr;
}

void GXUnitView::say(const wchar_t *text)
{
	if (TheInGameUI != nullptr) TheInGameUI->message(UnicodeString(text));
}

void GXUnitView::releaseTurret(Object *u)
{
	m_turretHeld = FALSE;
	AIUpdateInterface *ai = u != nullptr ? u->getAIUpdateInterface() : nullptr;
	if (ai == nullptr) return;
	for (Int t = 0; t < MAX_TURRETS; ++t) {
		if (ai->gxGetTurretAI((WhichTurretType)t) != nullptr && !ai->isTurretEnabled((WhichTurretType)t))
			ai->setTurretEnabled((WhichTurretType)t, TRUE);
	}
}

/** Its weapon's turret tilts (a Gattling Tank, a Quad Cannon): its view may look high, at aircraft. */
Bool GXUnitView::aimsHigh(const Object *u)
{
	const AIUpdateInterface *ai = u != nullptr ? u->getAIUpdateInterface() : nullptr;
	if (ai == nullptr) return FALSE;
	const WhichTurretType tur = ai->getWhichTurretForCurWeapon();
	const TurretAI *turret = tur != TURRET_INVALID ? ai->gxGetTurretAI(tur) : nullptr;
	return turret != nullptr && turret->isAllowsPitch();
}

/** A tank: a vehicle on the ground whose weapon is on a turret (the owner, 28/11/2026: WASD the hull, the mouse the
turret). */
Bool GXUnitView::isTank(const Object *u)
{
	if (u == nullptr || !u->isKindOf(KINDOF_VEHICLE) || flies(u)) return FALSE;
	const AIUpdateInterface *ai = u->getAIUpdateInterface();
	return ai != nullptr && ai->getWhichTurretForCurWeapon() != TURRET_INVALID;
}

Bool GXUnitView::flies(const Object *u)
{
	if (u == nullptr) return FALSE;
	if (u->isKindOf(KINDOF_AIRCRAFT)) return TRUE;
	const AIUpdateInterface *ai = u->getAIUpdateInterface();
	const Locomotor *loco = ai != nullptr ? ai->getCurLocomotor() : nullptr;
	return loco != nullptr && (loco->getAppearance() == LOCO_WINGS || loco->getAppearance() == LOCO_THRUST ||
		loco->getAppearance() == LOCO_HOVER);
}

void GXUnitView::setMode(Mode mode, Object *u)
{
	// the unit seen again (first person hid it)
	Object *was = unit();
	// its turret its own again (a tank), and its own speed (Shift + wheel), when it is let go, or another unit is taken
	if (m_turretHeld && (mode == OFF || u == nullptr || u->getID() != m_unit)) releaseTurret(was);
	if (m_speedScale != 1.0f && was != nullptr && was->getAIUpdateInterface() != nullptr &&
			(mode == OFF || u == nullptr || u->getID() != m_unit)) {
		was->getAIUpdateInterface()->getLocomotorSet().gxSetSpeedScale(1.0f);
		m_speedScale = 1.0f;
	}
	if (m_hidUnit && was != nullptr && was->getDrawable() != nullptr) was->getDrawable()->setDrawableHidden(FALSE);
	m_hidUnit = FALSE;
	// its weapons its own choice again (the gun held first while fired at infantry)
	if (was != nullptr && (mode == OFF || u == nullptr || u->getID() != m_unit)) was->releaseWeaponLock(LOCKED_TEMPORARILY);
	if (was != nullptr && m_attackPose && (mode == OFF || u == nullptr || u->getID() != m_unit))
		was->setStatus(MAKE_OBJECT_STATUS_MASK2(OBJECT_STATUS_IS_ATTACKING, OBJECT_STATUS_IS_AIMING_WEAPON), FALSE);
	if (mode == OFF || u == nullptr || (was != nullptr && u->getID() != m_unit)) m_attackPose = FALSE;
	if (mode == OFF || u == nullptr) {
		if (m_mode != OFF && was != nullptr && was->getAIUpdateInterface() != nullptr) {
			if (m_moving) was->getAIUpdateInterface()->aiIdle(CMD_FROM_PLAYER);
			Locomotor *loco = was->getAIUpdateInterface()->getCurLocomotor();
			if (m_flyHeight > 0.0f && loco != nullptr) loco->restorePreferredHeightFromTemplate();		// its own height again
			if (loco != nullptr && loco->getAppearance() == LOCO_WINGS) loco->setNoSlowDownAsApproachingDest(FALSE);	// lands as it would
		}
		setLooking(FALSE);
		if (m_barHidden) { ShowControlBar(TRUE); m_barHidden = FALSE; }
		m_flyHeight = 0.0f;
		m_mode = OFF;
		m_unit = INVALID_ID;
		m_moving = m_firing = m_zoom = FALSE;
		gxCameraEye = nullptr;
		gxAudioEar = nullptr;
		gxHideHealthBarOf = nullptr;
		m_eyeValid = FALSE;
		gxWorldUnitInput = &GXUnitView::input;		// (V still comes here)
		return;
	}
	if (m_mode == OFF || u->getID() != m_unit) {
		m_yaw = u->getOrientation();
		m_pitch = -8.0f * kPi / 180.0f;
		m_distance = 1.0f;
		m_fov = 0.0f;
		m_flyHeight = 0.0f;
		m_scopeFov = 0.0f;
	}
	m_mode = mode;
	m_unit = u->getID();
	m_fireTarget = INVALID_ID;
	if (mode == FIRST && !barrelView(u) && u->getDrawable() != nullptr && !u->getDrawable()->isDrawableEffectivelyHidden()) {
		u->getDrawable()->setDrawableHidden(TRUE);		// its own body is not in its own eyes
		m_hidUnit = TRUE;
	}
	if (mode == FIRST) m_pitch = 0.0f;
	gxCameraEye = &GXUnitView::eye;
	gxAudioEar = &GXUnitView::ear;
	gxHideHealthBarOf = &GXUnitView::hideBar;
}

Bool GXUnitView::hideBar(const Object *obj)
{
	const GXUnitView *self = s_current;
	return self != nullptr && self->m_mode != OFF && obj != nullptr && obj->getID() == self->m_unit;
}

// the microphone (28/11/2026): first person at the eyes, third person at the unit as it is drawn (its own sounds full,
// the camera's distance behind it not muting them); facing the view, level - left and right are the screen's
Bool GXUnitView::ear(Coord3D *earAt, Coord3D *forward)
{
	GXUnitView *self = s_current;
	if (self == nullptr || self->m_mode == OFF || !self->m_eyeValid) return FALSE;
	Object *u = self->unit();
	Drawable *d = u != nullptr ? u->getDrawable() : nullptr;
	if (d == nullptr) return FALSE;
	if (self->m_mode == FIRST) {
		*earAt = self->m_eyePos;
	} else {
		Matrix3D pose;
		d->getDrawnBase(pose);
		const Vector3 at = pose.Get_Translation();
		earAt->set(at.X, at.Y, at.Z + u->getGeometryInfo().getMaxHeightAbovePosition() + 6.0f);
	}
	Real fx = self->m_eyeDir.x, fy = self->m_eyeDir.y;
	const Real len = sqrtf(fx * fx + fy * fy);
	if (len > 0.01f) { fx /= len; fy /= len; } else { fx = cosf(self->m_yaw); fy = sinf(self->m_yaw); }
	forward->set(fx, fy, 0.0f);
	return TRUE;
}

void GXUnitView::end()
{
	setMode(OFF, nullptr);
	if (m_help != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_help);
	m_help = nullptr;
	if (m_hpName != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_hpName);
	if (m_hpValue != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_hpValue);
	m_hpName = m_hpValue = nullptr;
	if (s_current == this) s_current = nullptr;
	if (gxWorldUnitInput == &GXUnitView::input) gxWorldUnitInput = nullptr;
}

// ------------------------------------------------------------------------------------------------ input
Bool GXUnitView::input(const GameMessage *msg)
{
	GXUnitView *self = s_current;
	if (self == nullptr || msg == nullptr) return FALSE;
	const GameMessage::Type type = msg->getType();
	if (type == GameMessage::MSG_RAW_KEY_DOWN || type == GameMessage::MSG_RAW_KEY_UP) {
		const Int key = msg->getArgument(0)->integer;
		const Int state = msg->getArgument(1)->integer;
		if (key == KEY_V) {
			if (held(KEY_LCTRL) || held(KEY_RCTRL) || held(KEY_LALT) || held(KEY_RALT)) return FALSE;
			if (type == GameMessage::MSG_RAW_KEY_DOWN && (state & KEY_STATE_AUTOREPEAT) == 0) {
				if (self->m_mode == OFF) {
					// the first selected unit of the player's that can be ordered (no building)
					Drawable *d = TheInGameUI != nullptr ? TheInGameUI->getFirstSelectedDrawable() : nullptr;
					Object *o = d != nullptr ? d->getObject() : nullptr;
					const Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
					if (o == nullptr || o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->getAIUpdateInterface() == nullptr) {
						self->say(L"Select one of your units first, then V: third person, V again: first person.");
					} else {
						self->setMode(THIRD, o);
					}
				} else if (self->m_mode == THIRD) {
					self->setMode(FIRST, self->unit());
				} else {
					self->setMode(OFF, nullptr);
				}
			}
			return TRUE;
		}
		if (self->m_mode == OFF) return FALSE;
		// the unit's keys: not the hotkeys under them while it is played
		return key == KEY_W || key == KEY_A || key == KEY_S || key == KEY_D || key == KEY_Q || key == KEY_E || key == KEY_SPACE || key == KEY_C;
	}
	if (self->m_mode == OFF) return FALSE;
	// a building being placed (a dozer's, picked on the control bar - the owner, 28/11/2026): the mouse is the game's, as
	// in the RTS view, so the click places it (and the right one cancels); the cursor is free meanwhile (lookWanted)
	if (placing()) {
		self->m_firing = FALSE;
		return FALSE;
	}
	switch (type) {
		case GameMessage::MSG_RAW_MOUSE_POSITION:
			return FALSE;		// the cursor moves on (it is the sight)
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN:
			self->m_firing = TRUE;
			self->m_fireTarget = INVALID_ID;
			self->m_firePoint.x = self->m_firePoint.y = 1.0e9f;
			self->m_lastFireOrder = 0;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP:
			self->m_firing = FALSE;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN:
			self->m_zoom = TRUE;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP:
			self->m_zoom = FALSE;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_WHEEL: {
			const Real spin = msg->getArgumentCount() >= 2 ? msg->getArgument(1)->real : 0.0f;
			if ((held(KEY_LSHIFT) || held(KEY_RSHIFT)) && flies(self->unit())) {
				// ZeroHourEarth 28/11/2026: Shift + wheel - an aircraft's speed, x1.25 a notch, 0.5..4 times its own (set
				// on its locomotors every frame: update). 4 (the owner's): the Raptor at ~175 m/s - faster than the world
				// server makes land where nothing was made ahead (a 1.6 km strip in ~10 s): flat land a while there
				Real scale = self->m_speedScale * powf(1.25f, spin);
				scale = scale < 0.5f ? 0.5f : scale > 4.0f ? 4.0f : scale;
				if (fabsf(scale - 1.0f) < 0.06f) scale = 1.0f;		// its own speed is a notch on the way
				self->m_speedScale = scale;
				wchar_t text[64];
				swprintf(text, 64, L"Speed x%.1f", scale);
				self->say(text);
			} else if (self->m_mode == FIRST && self->m_zoom && self->scopeView(self->unit())) {
				// through the scope the wheel sets its magnification (3..14 degrees across)
				Real fov = (self->m_scopeFov > 0.0f ? self->m_scopeFov : kScopeFov) * powf(1.18f, -spin);
				const Real lo = 3.0f * kPi / 180.0f, hi = 14.0f * kPi / 180.0f;
				self->m_scopeFov = fov < lo ? lo : fov > hi ? hi : fov;
			} else if (self->m_mode == THIRD) {
				self->m_distance *= powf(1.12f, -spin);
				self->m_distance = self->m_distance < 0.45f ? 0.45f : self->m_distance > 3.0f ? 3.0f : self->m_distance;
			}
			return TRUE;
		}
		default:
			// the other buttons, drags and double clicks: the unit's, not the RTS selection under the cursor
			return type > GameMessage::MSG_RAW_MOUSE_BEGIN && type < GameMessage::MSG_RAW_MOUSE_END;
	}
}

// ------------------------------------------------------------------------------------------------ the camera
/** MOUSELOOK while the unit is played: not with Alt held (the cursor free for the control bar - and it aims, the view
turning at the screen's edge as without mouselook), nor while the game is away (another window, paused, a menu). */
Bool GXUnitView::lookWanted() const
{
	if (m_mode == OFF || TheMouse == nullptr || TheDisplay == nullptr) return FALSE;
	if (TheGameEngine == nullptr || !TheGameEngine->isActive()) return FALSE;
	if (TheGameLogic != nullptr && TheGameLogic->isGamePaused()) return FALSE;
	if (s_test) return FALSE;		// the test aid leaves the owner's real cursor alone
	if (placing()) return FALSE;	// a building being placed: the cursor puts it down
	return !(held(KEY_LALT) || held(KEY_RALT));
}

/** A building is being placed (picked on a dozer's control bar, not put down yet). */
Bool GXUnitView::placing()
{
	return TheInGameUI != nullptr && TheInGameUI->getPendingPlaceType() != nullptr;
}

void GXUnitView::setLooking(Bool on)
{
	if (on == m_looking) return;
	m_looking = on;
	m_lookPrimed = FALSE;
	if (TheMouse == nullptr) return;
	TheMouse->setVisibility(!on);		// the sight is drawn in the middle instead
	if (!on && TheDisplay != nullptr) TheMouse->setPosition(TheDisplay->getWidth() / 2, TheDisplay->getHeight() / 2);
}

/** The view turns: mouselook - by how far the mouse moved the cursor from the middle since the last draw (then put back
there); with the cursor free - by the cursor at the screen's edge. Q / E too. Per draw. */
void GXUnitView::steer(Real dt)
{
	if (TheMouse == nullptr || TheDisplay == nullptr) return;
	const Real w = (Real)TheDisplay->getWidth(), h = (Real)TheDisplay->getHeight();
	const MouseIO *m = TheMouse->getMouseStatus();
	setLooking(lookWanted());
	if (m_looking && m != nullptr && w > 1.0f && h > 1.0f) {
		const Int cx = (Int)(w * 0.5f), cy = (Int)(h * 0.5f);
		if (m_lookPrimed) {
			// through the scope: the finer the narrower it is (a pixel of mouse is the same part of the lens at any power)
			const Real scopeFov = m_scopeFov > 0.0f ? m_scopeFov : kScopeFov;
			const Real perPixel = (m_zoom ? (m_mode == FIRST && scopeView(unit()) ? 0.00035f * scopeFov / kScopeFov : 0.0009f) : 0.0026f) * s_lookSpeed;		// radians
			m_yaw -= (Real)(m->pos.x - cx) * perPixel;
			m_pitch -= (Real)(m->pos.y - cy) * perPixel;
		}
		if (m->pos.x != cx || m->pos.y != cy) TheMouse->setPosition(cx, cy);
		m_lookPrimed = TRUE;
	} else if (!s_test && m != nullptr && w > 1.0f && h > 1.0f && TheGameEngine != nullptr && TheGameEngine->isActive()) {
		const Real nx = ((Real)m->pos.x - w * 0.5f) / (w * 0.5f), ny = ((Real)m->pos.y - h * 0.5f) / (h * 0.5f);
		const Real slow = m_zoom ? 0.35f : 1.0f;		// aiming through the zoom: finer
		m_yaw -= edgeRate(nx, kDeadX) * kTurnRate * slow * dt;
		m_pitch -= edgeRate(ny, kDeadY) * kPitchRate * slow * dt;
	}
	if (held(KEY_Q)) m_yaw += kKeyTurnRate * dt;
	if (held(KEY_E)) m_yaw -= kKeyTurnRate * dt;
	// a turret that tilts (a Gattling Tank's, a Quad Cannon's) aims high - at aircraft (the owner, 28/11/2026: it could
	// not be aimed into the air); any other view as high as before
	const Real hi = aimsHigh(unit()) ? kPitchHiAir : kPitchHi;
	m_pitch = m_pitch < kPitchLo ? kPitchLo : m_pitch > hi ? hi : m_pitch;
	while (m_yaw > kPi) m_yaw -= 2.0f * kPi;
	while (m_yaw < -kPi) m_yaw += 2.0f * kPi;
}

Bool GXUnitView::eye(Coord3D *eyeAt, Coord3D *dir, Real *fov)
{
	GXUnitView *self = s_current;
	if (self == nullptr || self->m_mode == OFF) return FALSE;
	Object *u = self->unit();
	Drawable *d = u != nullptr ? u->getDrawable() : nullptr;
	if (d == nullptr) return FALSE;
	static std::chrono::steady_clock::time_point s_last;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 0.0f;
	s_last = now;
	dt = dt < 0.0f ? 0.0f : dt > 0.1f ? 0.1f : dt;
	self->steer(dt);
	// where the unit is drawn this frame
	Matrix3D pose;
	d->getDrawnBase(pose);
	const Vector3 at = pose.Get_Translation();
	const Real height = u->getGeometryInfo().getMaxHeightAbovePosition();
	const Real radius = u->getGeometryInfo().getBoundingCircleRadius();
	// the recoil lifts the view and eases back
	self->m_kick *= expf(-9.0f * dt);
	const Real lookPitch = self->m_pitch + self->m_kick;
	const Real cp = cosf(lookPitch);
	Coord3D f;
	f.x = cosf(self->m_yaw) * cp;
	f.y = sinf(self->m_yaw) * cp;
	f.z = sinf(lookPitch);
	const Bool first = self->m_mode == FIRST;
	// the field of view eases to the mode's (the zoom in and out)
	// (an aircraft's right button is its lock, not a zoom - 28/11/2026)
	const Bool zoomed = self->m_zoom && !flies(u);
	const Bool scoped = first && zoomed && self->scopeView(u);
	const Real want = scoped ? (self->m_scopeFov > 0.0f ? self->m_scopeFov : kScopeFov) : first ? (zoomed ? kFovFirstZoom : kFovFirst) : (zoomed ? kFovThirdZoom : kFovThird);
	if (self->m_fov <= 0.0f) self->m_fov = want;
	self->m_fov += (want - self->m_fov) * (1.0f - expf(-12.0f * dt));
	if (first && self->barrelView(u)) {
		// a vehicle: from just behind and over its turret, so its gun runs out ahead into the view
		eyeAt->x = at.X - cosf(self->m_yaw) * radius * 0.85f;
		eyeAt->y = at.Y - sinf(self->m_yaw) * radius * 0.85f;
		eyeAt->z = at.Z + height * 1.05f + 7.0f;
	} else if (first) {
		// its eyes: near the top of it, a little ahead of its middle
		const Real eyeH = height > 6.0f ? height * 0.85f : 6.0f;
		eyeAt->x = at.X + cosf(self->m_yaw) * radius * 0.35f;
		eyeAt->y = at.Y + sinf(self->m_yaw) * radius * 0.35f;
		eyeAt->z = at.Z + eyeH;
	} else {
		// behind it and a little above, looking over it
		Real dist = (radius * 4.0f + 45.0f) * self->m_distance;
		dist = dist < 35.0f ? 35.0f : dist;
		const Coord3D target = { at.X, at.Y, at.Z + height * 1.1f + 6.0f };
		eyeAt->x = target.x - f.x * dist;
		eyeAt->y = target.y - f.y * dist;
		eyeAt->z = target.z - f.z * dist;
		// never under the ground (a hill behind it)
		if (TheTerrainLogic != nullptr) {
			const Real ground = TheTerrainLogic->getGroundHeight(eyeAt->x, eyeAt->y) + 6.0f;
			if (eyeAt->z < ground) eyeAt->z = ground;
		}
		// looking at the point over it (the rise above stays aimed at it)
		f.x = target.x - eyeAt->x;
		f.y = target.y - eyeAt->y;
		f.z = target.z - eyeAt->z;
		const Real len = sqrtf(f.x * f.x + f.y * f.y + f.z * f.z);
		if (len > 0.01f) { f.x /= len; f.y /= len; f.z /= len; }
	}
	*dir = f;
	*fov = self->m_fov;
	self->m_eyePos = *eyeAt;		// the sight's ray (the shots go along it)
	self->m_eyeDir = f;
	self->m_eyeValid = TRUE;
	return TRUE;
}

// ------------------------------------------------------------------------------------------------ the orders
void GXUnitView::update()
{
	s_current = this;
	if (gxWorldUnitInput == nullptr) gxWorldUnitInput = &GXUnitView::input;
	if (s_test && TheGameLogic != nullptr) {
		static UnsignedInt s_start = 0;
		if (s_start == 0) s_start = TheGameLogic->getFrame() > 0 ? TheGameLogic->getFrame() : 1;
		const UnsignedInt since = TheGameLogic->getFrame() - s_start;
		s_testSecond = (Real)since / (Real)LOGICFRAMES_PER_SECOND;
		const Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
		if (since == 15 * LOGICFRAMES_PER_SECOND && m_mode == OFF) {
			// ZHE_UNITVIEW_UNIT=<template>: that unit made beside the player's first one, and taken
			const char *make = getenv("ZHE_UNITVIEW_UNIT");
			if (make != nullptr && *make != 0 && TheThingFactory != nullptr && me != nullptr) {
				const ThingTemplate *t = TheThingFactory->findTemplate(AsciiString(make));
				Object *beside = nullptr;
				for (Object *o = TheGameLogic->getFirstObject(); o != nullptr && beside == nullptr; o = o->getNextObject())
					if (o->getControllingPlayer() == me && !o->isKindOf(KINDOF_STRUCTURE) && o->getAIUpdateInterface() != nullptr) beside = o;
				if (t != nullptr && beside != nullptr) {
					Object *made = TheThingFactory->newObject(t, const_cast<Player *>(me)->getDefaultTeam());
					Coord3D p = *beside->getPosition();
					p.x += 30.0f;
					made->setPosition(&p);
					setMode(THIRD, made);
					fprintf(stderr, "[WORLD] unit view: test - third person on %s (made)\n", make);
				}
			}
			// an infantryman first (the weapon's picture), else anything armed
			for (Int pass = 0; pass < 2 && m_mode == OFF; ++pass) {
				for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
					if (o->getControllingPlayer() == me && !o->isKindOf(KINDOF_STRUCTURE) && o->getAIUpdateInterface() != nullptr &&
							!o->isKindOf(KINDOF_PROJECTILE) && !o->isEffectivelyDead() && o->getCurrentWeapon() != nullptr &&
							(pass == 1 || o->isKindOf(KINDOF_INFANTRY))) {
						setMode(THIRD, o);
						fprintf(stderr, "[WORLD] unit view: test - third person on %s\n", o->getTemplate()->getName().str());
						break;
					}
				}
			}
		}
		if (s_testFly <= 0.0f) {
			if (since == 25 * LOGICFRAMES_PER_SECOND && m_mode == THIRD) setMode(FIRST, unit());
			m_firing = ((s_testSecond >= 20.0f && s_testSecond < 24.0f) || (s_testSecond >= 27.0f && s_testSecond < 33.0f)) && m_mode != OFF;
			m_zoom = s_testSecond >= 35.0f && s_testSecond < 45.0f && m_mode != OFF;		// the zoom (a sniper's scope)
			if (s_testSecond >= 40.0f && s_testSecond < 40.1f) m_scopeFov = 4.0f * kPi / 180.0f;		// as the wheel turns it up
		}
		if (m_mode != OFF && since % LOGICFRAMES_PER_SECOND == 0 && unit() != nullptr) {
			Real ta = 0.0f;
			const AIUpdateInterface *tai = unit()->getAIUpdateInterface();
			const WhichTurretType tt = tai != nullptr ? tai->getWhichTurretForCurWeapon() : TURRET_INVALID;
			if (tt != TURRET_INVALID) tai->getTurretRotAndPitch(tt, &ta, nullptr);
			WeaponSlotType cs = PRIMARY_WEAPON;
			const Weapon *cw = unit()->getCurrentWeapon(&cs);
			fprintf(stderr, "[WORLD] unit view: test %.0f s - mode %d, at %.0f,%.0f, yaw %.0f, hull %.0f, turret %.0f (tank %d: slot %d, turret %d, turretAI %d, vehicle %d, flies %d, cur %s), moving %d, firing %d, weapon %d\n", s_testSecond,
				(Int)m_mode, unit()->getPosition()->x, unit()->getPosition()->y, m_yaw * 180.0f / kPi, unit()->getOrientation() * 180.0f / kPi,
				ta * 180.0f / kPi, (Int)isTank(unit()), (Int)cs, (Int)tt, tai != nullptr && tai->gxGetTurretAI(TURRET_MAIN) != nullptr ? 1 : 0,
				(Int)unit()->isKindOf(KINDOF_VEHICLE), (Int)flies(unit()), cw != nullptr ? cw->getName().str() : "-", (Int)m_moving, (Int)m_firing,
				unit()->getCurrentWeapon() != nullptr ? (Int)unit()->getCurrentWeapon()->getStatus() : -1);
		}
	}
	if (m_mode == OFF || TheGameLogic == nullptr) return;
	Object *u = unit();
	if (u == nullptr) {
		say(L"Your unit is gone: back to the RTS camera.");
		setMode(OFF, nullptr);
		return;
	}
	AIUpdateInterface *ai = u->getAIUpdateInterface();
	if (ai == nullptr) { setMode(OFF, nullptr); return; }
	const UnsignedInt frame = TheGameLogic->getFrame();
	const Coord3D pos = *u->getPosition();
	// the world's window follows the unit (it follows the RTS camera's place)
	if (TheTacticalView != nullptr && frame % 4 == 0) TheTacticalView->lookAt(&pos);
	const Real radius = u->getGeometryInfo().getBoundingCircleRadius();
	// AN OVERLORD'S GATTLING (the owner, 28/11/2026: at infantry first): its riders with a gun of their own (the
	// upgrade's cannon sits on it as an object of its own, its own AI) are set at the nearest enemy infantryman in their
	// reach, twice a second; with none in reach they pick as they would
	if (frame % 15 == 0 && u->getContain() != nullptr && ThePartitionManager != nullptr) {
		const ContainedItemsList *items = u->getContain()->getContainedItemsList();
		for (ContainedItemsList::const_iterator it = items != nullptr ? items->begin() : ContainedItemsList::const_iterator();
				items != nullptr && it != items->end(); ++it) {
			Object *rider = *it;
			AIUpdateInterface *rai = rider != nullptr ? rider->getAIUpdateInterface() : nullptr;
			Weapon *rw = rider != nullptr ? rider->getWeaponInWeaponSlot(PRIMARY_WEAPON) : nullptr;
			if (rai == nullptr || rw == nullptr || rider->isKindOf(KINDOF_INFANTRY)) continue;		// (not men inside: a gun)
			const Real reach = rw->getAttackRange(rider);
			PartitionFilterRelationship enemies(rider, PartitionFilterRelationship::ALLOW_ENEMIES);
			PartitionFilterAlive living;
			PartitionFilter *filters[] = { &enemies, &living, nullptr };
			Object *best = ThePartitionManager->getClosestObject(rider, reach, FROM_BOUNDINGSPHERE_2D, filters);
			// (the closest enemy may be a tank: the closest man, then)
			if (best != nullptr && !best->isKindOf(KINDOF_INFANTRY)) {
				best = nullptr;
				Real bestD = reach * reach;
				ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(rider, reach, FROM_BOUNDINGSPHERE_2D, filters);
				MemoryPoolObjectHolder hold(iter);
				for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
					if (!o->isKindOf(KINDOF_INFANTRY) || o->getContainedBy() != nullptr) continue;
					const Real ox = o->getPosition()->x - rider->getPosition()->x, oy = o->getPosition()->y - rider->getPosition()->y;
					if (ox * ox + oy * oy < bestD) { bestD = ox * ox + oy * oy; best = o; }
				}
			}
			if (best != nullptr) rai->aiAttackObject(best, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI);
		}
	}
	// a hit: what the last shot went at lost health (or died) a moment after
	if (m_hitTarget != INVALID_ID) {
		Object *t = TheGameLogic->findObjectByID(m_hitTarget);
		if (t == nullptr || t->isEffectivelyDead() || (t->getBodyModule() != nullptr && t->getBodyModule()->getHealth() < m_hitHealth - 0.01f)) {
			m_hitAt = nowSeconds();
			m_hitTarget = INVALID_ID;
		} else if (nowSeconds() > m_hitWatchUntil) {
			m_hitTarget = INVALID_ID;
		}
	}
	// AIRCRAFT: Space climbs, C sinks - the height its locomotor keeps (helicopters, jets, anything flying)
	{
		Locomotor *loco = ai->getCurLocomotor();
		const Bool flies = u->isKindOf(KINDOF_AIRCRAFT) || (loco != nullptr && (loco->getAppearance() == LOCO_WINGS ||
			loco->getAppearance() == LOCO_THRUST || loco->getAppearance() == LOCO_HOVER));
		// Shift + wheel's speed on every locomotor it has (it may change one for another: a landing, a take-off)
		if (flies) ai->getLocomotorSet().gxSetSpeedScale(m_speedScale);
		// the owner (28/11/2026): an aircraft's rockets come back in the air - an empty clip is full again 5 s on (in the
		// game a jet flies home to its airfield for them); a weapon that reloads itself is left to it
		for (Int slot = PRIMARY_WEAPON; slot <= TERTIARY_WEAPON; ++slot) {
			Weapon *w = flies ? u->getWeaponInWeaponSlot((WeaponSlotType)slot) : nullptr;
			const Bool empty = w != nullptr && w->getClipSize() > 0 && w->getStatus() == OUT_OF_AMMO;
			if (!empty) { m_reloadAt[slot] = 0; continue; }
			if (m_reloadAt[slot] == 0) {
				m_reloadAt[slot] = frame + (UnsignedInt)(kAirReloadSeconds * LOGICFRAMES_PER_SECOND);
			} else if (frame >= m_reloadAt[slot]) {
				w->loadAmmoNow(u);
				m_reloadAt[slot] = 0;
				say(L"Rockets reloaded");
			}
		}
		const Int climb = (held(KEY_SPACE) ? 1 : 0) - (held(KEY_C) ? 1 : 0);
		if (flies && loco != nullptr && climb != 0) {
			if (m_flyHeight <= 0.0f) m_flyHeight = loco->getPreferredHeight() > 1.0f ? loco->getPreferredHeight() : 100.0f;
			m_flyHeight += (Real)climb * 180.0f / (Real)LOGICFRAMES_PER_SECOND;
			m_flyHeight = m_flyHeight < kFlyLowest ? kFlyLowest : m_flyHeight > kFlyHighest ? kFlyHighest : m_flyHeight;
			loco->setPreferredHeight(m_flyHeight);
		}
	}
	// THE LOCK (aircraft): the enemy nearest the sight within a few degrees and its reach is locked after 0.4 s on it -
	// the rockets then go at it (they home); a lock lost when it leaves the cone.
	// Only while the right button is held (the owner, 28/11/2026: a lock taken by itself sent the rockets where the unit
	// had been - it got away); without it the rockets go where the sight is
	const Bool airborne = flies(u);
	{
		Object *best = nullptr;
		if (airborne && m_zoom && m_eyeValid && ThePartitionManager != nullptr) {
			Real bestAngle = kLockCone;
			PartitionFilterRelationship enemies(u, PartitionFilterRelationship::ALLOW_ENEMIES);
			PartitionFilterAlive living;
			PartitionFilter *filters[] = { &enemies, &living, nullptr };
			ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange(u, kLockReach, FROM_CENTER_2D, filters);
			MemoryPoolObjectHolder hold(iter);
			for (Object *o = iter->first(); o != nullptr; o = iter->next()) {
				if (o->isKindOf(KINDOF_PROJECTILE)) continue;
				const Coord3D *op = o->getPosition();
				const Real vx = op->x - m_eyePos.x, vy = op->y - m_eyePos.y, vz = op->z + 8.0f - m_eyePos.z;
				const Real dlen = sqrtf(vx * vx + vy * vy + vz * vz);
				if (dlen < 1.0f) continue;
				Real cosA = (vx * m_eyeDir.x + vy * m_eyeDir.y + vz * m_eyeDir.z) / dlen;
				cosA = cosA > 1.0f ? 1.0f : cosA < -1.0f ? -1.0f : cosA;
				const Real angle = acosf(cosA);
				if (angle < bestAngle) { bestAngle = angle; best = o; }
			}
		}
		if (best != nullptr && best->getID() == m_lockTarget) {
			const Real was = m_lockProgress;
			m_lockProgress += 1.0f / (0.4f * (Real)LOGICFRAMES_PER_SECOND);
			if (m_lockProgress > 1.0f) m_lockProgress = 1.0f;
			if (was < 1.0f && m_lockProgress >= 1.0f && s_test) fprintf(stderr, "[WORLD] unit view: test - locked %s\n", best->getTemplate()->getName().str());
		} else {
			m_lockTarget = best != nullptr ? best->getID() : INVALID_ID;
			m_lockProgress = 0.0f;
		}
	}
	// A DOZER (the owner, 28/11/2026): WASD drives it off a building it builds (a move order ends the building); the left
	// button on a building of the player's not finished yet - under the sight - takes it up again (and on a damaged
	// one, repairs it), as a right click on it does in the RTS view
	if (m_firing && u->isKindOf(KINDOF_DOZER) && TheTacticalView != nullptr && TheMouse != nullptr) {
		m_firing = FALSE;		// a click, not a held trigger
		ICoord2D at = TheMouse->getMouseStatus()->pos;
		if ((m_looking || s_test) && TheDisplay != nullptr) { at.x = TheDisplay->getWidth() / 2; at.y = TheDisplay->getHeight() / 2; }
		Drawable *d = TheTacticalView->pickDrawable(&at, TRUE, PICK_TYPE_SELECTABLE);
		Object *b = d != nullptr ? d->getObject() : nullptr;
		if (b != nullptr && b->isKindOf(KINDOF_STRUCTURE) && b->getControllingPlayer() == u->getControllingPlayer() && !b->isEffectivelyDead()) {
			if (b->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION)) {
				ai->aiResumeConstruction(b, CMD_FROM_PLAYER);
				say(L"Building on");
			} else if (b->getBodyModule() != nullptr && b->getBodyModule()->getHealth() < b->getBodyModule()->getMaxHealth()) {
				ai->aiRepair(b, CMD_FROM_PLAYER);
				say(L"Repairing");
			}
			m_moving = FALSE;		// its order now: WASD again drives it off
		}
	}
	// FIRE AS IN A SHOOTER: the weapon fired straight at what is under the sight whenever it is ready - no attack order,
	// so the unit keeps walking or driving (an order would stop it to aim); a turret is turned there too.
	// A TANK (the owner, 28/11/2026): its turret follows the sight all the time, fired or not - the hull is WASD's
	const Bool tank = isTank(u);
	if ((m_firing || tank) && TheTacticalView != nullptr && TheMouse != nullptr) {
		ICoord2D at = TheMouse->getMouseStatus()->pos;
		if ((m_looking || s_test) && TheDisplay != nullptr) { at.x = TheDisplay->getWidth() / 2; at.y = TheDisplay->getHeight() / 2; }
		Drawable *d = TheTacticalView->pickDrawable(&at, TRUE, (PickType)(PICK_TYPE_SELECTABLE | PICK_TYPE_FORCEATTACKABLE));
		Object *target = d != nullptr ? d->getObject() : nullptr;
		if (target == u || (target != nullptr && target->isEffectivelyDead())) target = nullptr;
		// an aircraft's rockets go to what it has locked (they home on it); unlocked, to the point under the sight - not at
		// a unit there (a shot at a unit flew to where it stood: it drove off)
		Object *locked = m_lockTarget != INVALID_ID && m_lockProgress >= 1.0f ? TheGameLogic->findObjectByID(m_lockTarget) : nullptr;
		if (locked != nullptr && locked->isEffectivelyDead()) locked = nullptr;
		if (airborne) target = locked;
		Coord3D aim;
		Bool haveAim = FALSE;
		// the weapon for what is under the sight (a Gattling Tank's and a Quad Cannon's own gun at aircraft: the ground one
		// does nothing to them), as the game's attack picks it; at the sky or the ground: the one it has
		// (the owner, 28/11/2026: a Humvee with its TOW fired the missiles mostly - the gun is its first: at infantry and at
		// the ground the PRIMARY weapon, the best one only at a vehicle, a building or an aircraft)
		if (m_firing) {
			const Bool gunFirst = target == nullptr || target->isKindOf(KINDOF_INFANTRY);
			if (gunFirst && u->getWeaponInWeaponSlot(PRIMARY_WEAPON) != nullptr) {
				u->setWeaponLock(PRIMARY_WEAPON, LOCKED_TEMPORARILY);
			} else {
				u->releaseWeaponLock(LOCKED_TEMPORARILY);
				if (target != nullptr) u->chooseBestWeaponForTarget(target, PREFER_MOST_DAMAGE, CMD_FROM_PLAYER);
			}
		}
		Weapon *w = u->getCurrentWeapon();
		if (target != nullptr) {
			aim = *target->getPosition();
			haveAim = TRUE;
		} else if (m_eyeValid && w != nullptr && TheDisplay != nullptr) {
			// along the sight's ray - the ground where the ray meets it first, else a point far along it in the air (no limit of the
			// weapon's own reach here: a rocket fired level flies level and on, not into the grass at its feet)
			const Real reach = kNoLimitReach;
			// the ray through the sight (the middle, or the free cursor): the view's direction turned by its place on the screen
			const Real sw = (Real)TheDisplay->getWidth(), sh = (Real)TheDisplay->getHeight();
			const Real nx = ((Real)at.x - sw * 0.5f) / (sw * 0.5f), ny = ((Real)at.y - sh * 0.5f) / (sh * 0.5f);
			const Real tx = tanf(m_fov * 0.5f), ty = tx * sh / sw;
			Coord3D f = m_eyeDir, right, up;
			right.x = f.y; right.y = -f.x; right.z = 0.0f;
			const Real rl = sqrtf(right.x * right.x + right.y * right.y);
			if (rl > 1.0e-4f) { right.x /= rl; right.y /= rl; }
			up.x = right.y * f.z - right.z * f.y; up.y = right.z * f.x - right.x * f.z; up.z = right.x * f.y - right.y * f.x;
			Coord3D ray = { f.x + right.x * nx * tx - up.x * ny * ty, f.y + right.y * nx * tx - up.y * ny * ty, f.z + right.z * nx * tx - up.z * ny * ty };
			const Real rlen = sqrtf(ray.x * ray.x + ray.y * ray.y + ray.z * ray.z);
			if (rlen > 1.0e-4f) { ray.x /= rlen; ray.y /= rlen; ray.z /= rlen; }
			aim = m_eyePos;
			for (Real t = 0.0f; t <= reach; t += 8.0f) {
				Coord3D p = { m_eyePos.x + ray.x * t, m_eyePos.y + ray.y * t, m_eyePos.z + ray.z * t };
				const Real ground = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(p.x, p.y) : p.z - 1.0f;
				aim = p;
				if (p.z <= ground) { aim.z = ground; break; }
				if (t > 400.0f) t += 8.0f;		// farther, coarser steps
			}
			haveAim = TRUE;
		} else {
			haveAim = TheTacticalView->screenToTerrain(&at, &aim);
		}
		if (haveAim && w != nullptr) {
			const WhichTurretType tur = ai->getWhichTurretForCurWeapon();
			TurretAI *turret = tank && tur != TURRET_INVALID ? ai->gxGetTurretAI(tur) : nullptr;
			if (turret != nullptr) {
				// A TANK: the turret turned to the sight by hand, its own AI off - an aimed turret AI fires at what it aims at
				// (the owner, 28/11/2026: the tank fired by itself). Shots are only the left button's (below).
				if (ai->isTurretEnabled(tur)) ai->setTurretEnabled(tur, FALSE);
				const Real toAim = atan2f(aim.y - pos.y, aim.x - pos.x) - u->getOrientation();
				turret->friend_turnTowardsAngle(toAim, 1.0f, 0.0f);
				// and up or down to it, where the turret tilts (a Gattling Tank's, a Quad Cannon's: up at aircraft) - as the
				// turret's own aim works it out (TurretAIAimTurretState), from the gun's height
				if (turret->isAllowsPitch()) {
					const Real gunZ = pos.z + u->getGeometryInfo().getMaxHeightAbovePosition() * 0.7f;
					const Real vx = aim.x - pos.x, vy = aim.y - pos.y, vz = aim.z - gunZ;
					const Real len = sqrtf(vx * vx + vy * vy + vz * vz);
					Real pitch = len > 1.0f ? asinf(vz / len) : 0.0f;
					if (pitch < turret->getMinPitch()) pitch = turret->getMinPitch();
					turret->friend_turnTowardsPitch(pitch, 1.0f);
				}
				m_turretHeld = TRUE;
			} else if (tur != TURRET_INVALID) {
				if (target != nullptr) ai->setTurretTargetObject(tur, target, TRUE);
				else ai->setTurretTargetPosition(tur, &aim);
				m_turretAimed = TRUE;
			}
			if (s_test && frame % 15 == 0)
				fprintf(stderr, "[WORLD] unit view: test fire - target %s, aim %.0f,%.0f,%.0f (unit %.0f,%.0f,%.0f), status %d, range %.0f, weapon %s\n",
					target != nullptr ? target->getTemplate()->getName().str() : "-", aim.x, aim.y, aim.z, pos.x, pos.y, pos.z, (Int)w->getStatus(),
					w->getAttackRange(u), w->getName().str());
			if (m_firing && w->getStatus() == READY_TO_FIRE) {
				// NO LIMIT OF REACH in the unit's view: at the unit under the sight however far, else at the point along the aim
				const Real dx = aim.x - pos.x, dy = aim.y - pos.y, dist = sqrtf(dx * dx + dy * dy);
				ObjectID shotID = INVALID_ID;
				// each shot told to the unit's firing tracker, as the game's own attack does (Object::fireCurrentWeapon): a
				// Gattling or a Quad Cannon spins up by its run of shots (ContinuousFire) - unseen, it fired at its slowest
				// (the owner, 28/11/2026)
				if (target != nullptr) {
					// (no check of its range: past it fireWeapon gave up - no shot, no flash; 28/11/2026)
					w->gxFireWeaponNoRange(u, target, &shotID);		// (its answer: whether the clip was reloaded after the shot)
					u->notifyFiringTrackerShotFired(w, target->getID());
					onShot(u, target);
					// locked: the rocket follows it, whatever its own INI says (a MiG's flew to where it was fired at)
					Object *rocket = target == locked && shotID != INVALID_ID ? TheGameLogic->findObjectByID(shotID) : nullptr;
					if (rocket != nullptr) {
						for (BehaviorModule **m = rocket->getBehaviorModules(); *m != nullptr; ++m) {
							ProjectileUpdateInterface *pui = (*m)->getProjectileUpdateInterface();
							if (pui != nullptr) { pui->gxProjectileHomeOn(target); break; }
						}
					}
				} else if (dist > 1.0f) {
					Coord3D shot = aim;
					w->gxFireWeaponNoRange(u, &shot, &shotID);		// (its answer: whether the clip was reloaded after the shot)
					u->notifyFiringTrackerShotFired(w, INVALID_ID);
					onShot(u, nullptr);					if (s_test) fprintf(stderr, "[WORLD] unit view: test fire - fired at %.0f,%.0f,%.0f\n", shot.x, shot.y, shot.z);
				}
				// the owner (28/11/2026): an aircraft's rockets as much faster as it flies (Shift + wheel) - a MiG at 4x
				// outran its own rockets. A rocket that flies by a locomotor (a missile); a shell's flight is its weapon's own
				Object *shotObj = shotID != INVALID_ID && m_speedScale > 1.0f && flies(u) ? TheGameLogic->findObjectByID(shotID) : nullptr;
				if (shotObj != nullptr && shotObj->getAIUpdateInterface() != nullptr)
					shotObj->getAIUpdateInterface()->getLocomotorSet().gxSetSpeedScale(m_speedScale);
			}
		}
	} else if (m_turretAimed) {
		const WhichTurretType tur = ai->getWhichTurretForCurWeapon();
		if (tur != TURRET_INVALID) ai->setTurretTargetObject(tur, nullptr, FALSE);
		m_turretAimed = FALSE;
	}
	if (!tank && m_turretHeld) releaseTurret(u);
	// THE FIRING POSE (28/11/2026, the owner: a Ranger fired with his rifle on his back): the shots go straight from the
	// weapon, past the game's attack - which is what holds the weapon up (Object's weapon status: aiming while attacking).
	// So while the trigger is held the unit is an attacker aiming its weapon; let go, it is not.
	{
		const Bool pose = m_firing && !u->isKindOf(KINDOF_DOZER);
		if (pose || m_attackPose) {
			u->setStatus(MAKE_OBJECT_STATUS_MASK2(OBJECT_STATUS_IS_ATTACKING, OBJECT_STATUS_IS_AIMING_WEAPON), pose);
			m_attackPose = pose;
		}
	}
	// WASD along the view: W ahead, S back, A / D to the side
	const Int keys = (held(KEY_W) ? 1 : 0) | (held(KEY_S) ? 2 : 0) | (held(KEY_A) ? 4 : 0) | (held(KEY_D) ? 8 : 0);
	// A TANK (the owner, 28/11/2026): WASD is the hull's - W ahead along it, S back (it turns round), A / D turn it (in
	// place when standing, steering while it drives); the view and the turret are the mouse's
	if (tank) {
		const Real dtLogic = 1.0f / (Real)LOGICFRAMES_PER_SECOND;
		const Real ahead = (Real)((keys & 1) ? 1 : 0) - (Real)((keys & 2) ? 1 : 0);
		const Real turn = (Real)((keys & 4) ? 1 : 0) - (Real)((keys & 8) ? 1 : 0);
		const Real hull = u->getOrientation();
		if (ahead == 0.0f) {
			if (m_moving) ai->aiIdle(CMD_FROM_PLAYER);
			m_moving = FALSE;
			if (turn != 0.0f) u->setOrientation(hull + turn * kHullTurnRate * dtLogic);
			m_moveKeys = keys;
			return;
		}
		if (!m_moving || keys != m_moveKeys || frame - m_lastMoveOrder >= 8) {
			const Real dir = hull + turn * kHullSteer + (ahead < 0.0f ? kPi : 0.0f);
			const Real reach = radius * 4.0f > 120.0f ? radius * 4.0f : 120.0f;
			Coord3D goal = pos;
			goal.x += cosf(dir) * reach;
			goal.y += sinf(dir) * reach;
			goal.z = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(goal.x, goal.y) : pos.z;
			ai->aiMoveToPosition(&goal, CMD_FROM_PLAYER);
			m_lastMoveOrder = frame;
			m_moving = TRUE;
			m_moveKeys = keys;
		}
		return;
	}
	// ZeroHourEarth 28/11/2026: A PLANE (wings: a jet) cannot stop - it flies on where the view looks, keys or none (let
	// go, it went idle and then back to where it was made: JetAIUpdate's return to base). A / D turn the view (the
	// plane banks round after it), S holds it at half its speed. The goal is a few seconds of flight ahead, so it never
	// brakes for it (60 units ahead it flew at half its speed, circling)
	{
		Locomotor *loco = ai->getCurLocomotor();
		if (loco != nullptr && loco->getAppearance() == LOCO_WINGS) {
			const Real dtLogic = 1.0f / (Real)LOGICFRAMES_PER_SECOND;
			const Real turn = (Real)((keys & 4) ? 1 : 0) - (Real)((keys & 8) ? 1 : 0);
			if (turn != 0.0f) m_yaw += turn * kTurnRate * 0.5f * dtLogic;
			// the owner (28/11/2026): aimed up it climbs, aimed down it sinks - its height follows the view's tilt from
			// where the view rests (third person: a little down), as fast as its speed along that tilt
			{
				const Real rest = m_mode == THIRD ? -8.0f * kPi / 180.0f : 0.0f;
				const Real dead = 3.0f * kPi / 180.0f;
				Real tilt = m_pitch - rest;
				tilt = tilt > dead ? tilt - dead : tilt < -dead ? tilt + dead : 0.0f;
				if (tilt != 0.0f) {
					if (m_flyHeight <= 0.0f) m_flyHeight = loco->getPreferredHeight() > 1.0f ? loco->getPreferredHeight() : 100.0f;
					// (the locomotor's speeds are per logic frame: this is units a frame along the tilt's rise)
					m_flyHeight += sinf(tilt) * loco->getMaxSpeedForCondition(BODY_PRISTINE);
					m_flyHeight = m_flyHeight < kFlyLowest ? kFlyLowest : m_flyHeight > kFlyHighest ? kFlyHighest : m_flyHeight;
					loco->setPreferredHeight(m_flyHeight);
				}
			}
			ai->getLocomotorSet().gxSetSpeedScale(m_speedScale * ((keys & 2) ? 0.5f : 1.0f));
			// it never slows for its goal: from full speed its braking wants ~5 km to reach its minimum, so a goal ahead
			// always looked near and it flew at its minimum - Shift + wheel's speed was never reached
			loco->setNoSlowDownAsApproachingDest(TRUE);
			if (!m_moving || frame - m_lastMoveOrder >= 8 || keys != m_moveKeys) {
				// (per logic frame: x the frames of 3 s)
				const Real speed = loco->getMaxSpeedForCondition(BODY_PRISTINE) * (Real)LOGICFRAMES_PER_SECOND;
				const Real reach = speed * 3.0f > 400.0f ? speed * 3.0f : 400.0f;
				Coord3D goal = pos;
				goal.x += cosf(m_yaw) * reach;
				goal.y += sinf(m_yaw) * reach;
				goal.z = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(goal.x, goal.y) : pos.z;
				ai->aiMoveToPosition(&goal, CMD_FROM_PLAYER);
				m_lastMoveOrder = frame;
				m_moving = TRUE;
				m_moveKeys = keys;
			}
			return;
		}
	}
	const Real ahead = (Real)((keys & 1) ? 1 : 0) - (Real)((keys & 2) ? 1 : 0);
	const Real side = (Real)((keys & 4) ? 1 : 0) - (Real)((keys & 8) ? 1 : 0);
	if (ahead == 0.0f && side == 0.0f) {
		if (m_moving) ai->aiIdle(CMD_FROM_PLAYER);
		m_moving = FALSE;
		m_moveKeys = keys;
		return;
	}
	// a goal a few lengths ahead, renewed as the unit nears it, the view turns or the keys change
	if (!m_moving || keys != m_moveKeys || frame - m_lastMoveOrder >= 8) {
		Real dx = cosf(m_yaw) * ahead - sinf(m_yaw) * side;
		Real dy = sinf(m_yaw) * ahead + cosf(m_yaw) * side;
		const Real len = sqrtf(dx * dx + dy * dy);
		dx /= len;
		dy /= len;
		const Real reach = radius * 3.0f > 60.0f ? radius * 3.0f : 60.0f;
		Coord3D goal = pos;
		goal.x += dx * reach;
		goal.y += dy * reach;
		goal.z = TheTerrainLogic != nullptr ? TheTerrainLogic->getGroundHeight(goal.x, goal.y) : pos.z;
		ai->aiMoveToPosition(&goal, CMD_FROM_PLAYER);
		m_lastMoveOrder = frame;
		m_moving = TRUE;
		m_moveKeys = keys;
	}
}

// ------------------------------------------------------------------------------------------------ the HUD
void GXUnitView::drawHud()
{
	// the control bar (and the minimap with it) away while a unit is played (28/11/2026, the owner: only the health stays)
	const Bool barAway = m_mode != OFF;
	if (barAway != m_barHidden) {
		if (barAway) HideControlBar(TRUE);
		else ShowControlBar(TRUE);
		m_barHidden = barAway;
	}
	if (m_mode == OFF || TheDisplay == nullptr || TheMouse == nullptr) return;
	static double s_last = 0.0;
	const double now = nowSeconds();
	Real dt = s_last > 0.0 ? (Real)(now - s_last) : 0.0f;
	s_last = now;
	dt = dt < 0.0f ? 0.0f : dt > 0.1f ? 0.1f : dt;
	const Int sw = TheDisplay->getWidth(), sh = TheDisplay->getHeight();
	Object *u = unit();
	// THE WEAPON (an infantryman's first person): its side's rifle low on the right, swaying with the walk, kicked back by
	// each shot, its muzzle flashing
	const Bool scoped = m_mode == FIRST && m_zoom && scopeView(u);
	if (m_mode == FIRST && u != nullptr && u->isKindOf(KINDOF_INFANTRY) && !scoped) {
		const char *carried = weaponFor(u);
		WeaponArt *a = carried != nullptr ? weaponArt(carried) : nullptr;
		if (a != nullptr) {
			if (m_moving) m_bob += dt * 9.0f;
			const Real sway = m_moving ? 1.0f : 0.25f;
			const Real since = (Real)(now - m_shotAt);
			const Real recoil = since < 0.12f ? 1.0f - since / 0.12f : 0.0f;
			// the picture is its place in the first person's whole view (rendered at the game's field of view), the view's
			// width the screen's and its bottom the screen's; through the zoom it comes in towards the middle
			const Real frameW = a->frameW > 1.0f ? a->frameW : a->w, frameH = a->frameH > 1.0f ? a->frameH : a->h;
			const Real scale = (Real)sw / frameW;
			const Real top = (Real)sh - frameH * scale;
			const Real dx = sinf(m_bob) * 9.0f * sway + recoil * 10.0f - (m_zoom ? (Real)sw * 0.10f : 0.0f);
			const Real dy = fabsf(cosf(m_bob)) * 8.0f * sway + recoil * 18.0f + (m_zoom ? (Real)sh * 0.03f : 0.0f);
			const Real x0 = a->cropX * scale + dx, y0 = top + a->cropY * scale + dy;
			const Real w = a->w * scale, h = a->h * scale;
			TheDisplay->drawImage(a->image, (Int)x0, (Int)y0, (Int)(x0 + w), (Int)(y0 + h));
			if (since < 0.06f) {
				WeaponArt *f = weaponArt("flash");
				if (f != nullptr) {
					const Real fs = (Real)sw * 0.05f, fx = a->muzzleX * scale + dx, fy = top + a->muzzleY * scale + dy;
					TheDisplay->drawImage(f->image, (Int)(fx - fs), (Int)(fy - fs), (Int)(fx + fs), (Int)(fy + fs));
				}
			}
		}
	}
	// ITS HEALTH (the owner, 28/11/2026: lower and wider): a bar low in the middle of the screen - the game's own over the
	// unit is placed by the RTS camera, small and far above it here (hidden: gxHideHealthBarOf). Green, then yellow
	// from half, red from a quarter, as the game's.
	// (28/11/2026, the owner's picture: an action game's - low on the left, the unit's name over a long bar, its hit points
	// big beside it, all in the bar's colour; the control bar and the minimap are away)
	if (u != nullptr && u->getBodyModule() != nullptr && u->getBodyModule()->getMaxHealth() > 0.0f && TheFontLibrary != nullptr &&
			TheDisplayStringManager != nullptr) {
		const Real health = u->getBodyModule()->getHealth();
		Real share = health / u->getBodyModule()->getMaxHealth();
		share = share < 0.0f ? 0.0f : share > 1.0f ? 1.0f : share;
		const Int bw = sw * 32 / 100;
		const Int bh = sh / 42 > 12 ? sh / 42 : 12;
		const Int bx = sw * 3 / 100;
		const Int by = sh - sh / 9 - bh;
		const UnsignedInt fill = share > 0.5f ? 0xF028E028u : share > 0.25f ? 0xF0F0D020u : 0xF0F03020u;
		const UnsignedInt text = share > 0.5f ? 0xFF30F030u : share > 0.25f ? 0xFFF0E040u : 0xFFFF4030u;
		TheDisplay->drawFillRect(bx - 3, by - 3, bw + 6, bh + 6, 0x90000000u);
		const Int fw = (Int)((Real)bw * share);
		if (fw > 0) TheDisplay->drawFillRect(bx, by, fw, bh, fill);
		if (m_hpName == nullptr) {
			m_hpName = TheDisplayStringManager->newDisplayString();
			m_hpValue = TheDisplayStringManager->newDisplayString();
			if (m_hpName != nullptr) m_hpName->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 22, TRUE));
			if (m_hpValue != nullptr) m_hpValue->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 34, TRUE));
		}
		if (m_hpName != nullptr) {
			UnicodeString name = u->getTemplate() != nullptr ? u->getTemplate()->getDisplayName() : UnicodeString::TheEmptyString;
			if (name.isEmpty()) name = UnicodeString(L"Unit");
			m_hpName->setText(name);
			const Int nh = m_hpName->getFont() != nullptr ? m_hpName->getFont()->height : 22;
			m_hpName->draw(bx, by - nh - 4, 0xFFF0F0F0u, 0xFF000000u);
		}
		if (m_hpValue != nullptr) {
			UnicodeString value;
			value.format(L"%d", (Int)(health + 0.5f));
			m_hpValue->setText(value);
			const Int vh = m_hpValue->getFont() != nullptr ? m_hpValue->getFont()->height : 34;
			m_hpValue->draw(bx + bw + 16, by + bh / 2 - vh / 2, text, 0xFF000000u);
		}
	}
	ICoord2D at = TheMouse->getMouseStatus()->pos;
	if (m_looking) { at.x = sw / 2; at.y = sh / 2; }		// mouselook: the middle
	if (scoped) {
		// THE SCOPE: the world through a round lens in the middle, black round it, a reticle - thin cross, heavy posts from
		// the edge, a red dot - and the lens's dark rim
		const Int cx = sw / 2, cy = sh / 2, r = (Int)((Real)sh * 0.47f);
		for (Int y = 0; y < sh; y += 2) {
			const Int dy = y - cy;
			if (dy * dy >= r * r) { TheDisplay->drawFillRect(0, y, sw, 2, 0xFF000000u); continue; }
			const Int half = (Int)sqrtf((Real)(r * r - dy * dy));
			TheDisplay->drawFillRect(0, y, cx - half, 2, 0xFF000000u);
			TheDisplay->drawFillRect(cx + half, y, sw - cx - half, 2, 0xFF000000u);
			// the rim: a soft dark band inside the edge
			TheDisplay->drawFillRect(cx - half, y, 10, 2, 0x70000000u);
			TheDisplay->drawFillRect(cx + half - 10, y, 10, 2, 0x70000000u);
		}
		TheDisplay->drawFillRect(cx - r, cy, 2 * r, 1, 0xE0000000u);
		TheDisplay->drawFillRect(cx, cy - r, 1, 2 * r, 0xE0000000u);
		TheDisplay->drawFillRect(cx - r, cy - 2, r * 2 / 3, 5, 0xF0000000u);
		TheDisplay->drawFillRect(cx + r / 3, cy - 2, r * 2 / 3, 5, 0xF0000000u);
		TheDisplay->drawFillRect(cx - 2, cy + r / 3, 5, r * 2 / 3, 0xF0000000u);
		for (Int k = 1; k <= 4; ++k)		// the range marks under the middle
			TheDisplay->drawFillRect(cx - 6 + k, cy + k * r / 14, 12 - 2 * k, 1, 0xE0000000u);
		TheDisplay->drawFillRect(cx - 1, cy - 1, 3, 3, 0xFFFF2020u);
	} else {
		// THE SIGHT: four bars round a gap that opens moving and firing and closes aiming still (and through the zoom)
		const Real rest = (m_zoom ? 3.0f : 6.0f) + (m_moving ? 7.0f : 0.0f);
		if (m_spread < rest) m_spread += (rest - m_spread) * (1.0f - expf(-10.0f * dt));
		else m_spread += (rest - m_spread) * (1.0f - expf(-5.0f * dt));
		const UnsignedInt c = m_firing ? 0xFFFF5040u : 0xE0FFFFFFu, shade = 0x90000000u;
		const Int g = (Int)m_spread, l = m_zoom ? 10 : 8;
		for (Int pass = 0; pass < 2; ++pass) {
			const Int o = pass == 0 ? 1 : 0;
			const UnsignedInt col = pass == 0 ? shade : c;
			TheDisplay->drawFillRect(at.x - g - l + o, at.y - 1 + o, l, 2, col);
			TheDisplay->drawFillRect(at.x + g + o, at.y - 1 + o, l, 2, col);
			TheDisplay->drawFillRect(at.x - 1 + o, at.y - g - l + o, 2, l, col);
			TheDisplay->drawFillRect(at.x - 1 + o, at.y + g + o, 2, l, col);
		}
	}
	// THE LOCK (aircraft): a box round what the rockets are locking on - yellow closing in while it locks, red locked
	if (m_lockTarget != INVALID_ID && TheTacticalView != nullptr && TheGameLogic != nullptr) {
		Object *t = TheGameLogic->findObjectByID(m_lockTarget);
		ICoord2D s;
		if (t != nullptr && TheTacticalView->worldToScreen(t->getPosition(), &s)) {
			const Bool locked = m_lockProgress >= 1.0f;
			const Int half = locked ? 18 : 18 + (Int)((1.0f - m_lockProgress) * 30.0f);
			const UnsignedInt col = locked ? 0xFFFF3030u : 0xFFFFD040u;
			TheDisplay->drawFillRect(s.x - half, s.y - half, 2 * half, 2, col);
			TheDisplay->drawFillRect(s.x - half, s.y + half - 2, 2 * half, 2, col);
			TheDisplay->drawFillRect(s.x - half, s.y - half, 2, 2 * half, col);
			TheDisplay->drawFillRect(s.x + half - 2, s.y - half, 2, 2 * half, col);
			if (locked) {
				TheDisplay->drawFillRect(s.x - 3, s.y - 3, 6, 6, col);
			}
		}
	}	// THE HIT MARKER: a white X round the sight a moment after a shot that hurt
	const Real sinceHit = (Real)(now - m_hitAt);
	if (sinceHit < 0.25f) {
		const UnsignedInt hc = (UnsignedInt)(255.0f * (1.0f - sinceHit / 0.25f)) << 24 | 0x00FFFFFFu;
		for (Int k = 4; k < 12; ++k) {
			TheDisplay->drawFillRect(at.x - k - 1, at.y - k - 1, 2, 2, hc);
			TheDisplay->drawFillRect(at.x + k - 1, at.y - k - 1, 2, 2, hc);
			TheDisplay->drawFillRect(at.x - k - 1, at.y + k - 1, 2, 2, hc);
			TheDisplay->drawFillRect(at.x + k - 1, at.y + k - 1, 2, 2, hc);
		}
	}
	// THE AMMUNITION: the clip's rounds (or its readiness), the reload as a filling bar - bottom right
	if (m_ammo == nullptr && TheDisplayStringManager != nullptr && TheFontLibrary != nullptr) {
		m_ammo = TheDisplayStringManager->newDisplayString();
		if (m_ammo != nullptr) m_ammo->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 22, TRUE));
	}
	const Weapon *w = u != nullptr ? u->getCurrentWeapon() : nullptr;
	if (w != nullptr && m_ammo != nullptr) {
		const Int clip = w->getClipSize();
		const Bool reloading = w->getStatus() == RELOADING_CLIP;
		UnicodeString text;
		if (reloading) text = UnicodeString(L"RELOADING");
		else if (clip > 0) text.format(L"%d / %d", (Int)w->getRemainingAmmo(), clip);
		else text = UnicodeString(w->getStatus() == READY_TO_FIRE ? L"READY" : L"...");
		m_ammo->setText(text);
		const Int bx = sw - 230, by = m_barHidden ? sh - 60 : sh - 250;
		m_ammo->draw(bx, by, reloading ? 0xFFFFB040u : 0xFFF0F0F0u, 0xFF000000u);
		const Real ready = w->getPercentReadyToFire();
		TheDisplay->drawFillRect(bx, by + 30, 200, 6, 0x80000000u);
		TheDisplay->drawFillRect(bx, by + 30, (Int)(200.0f * (ready < 0.0f ? 0.0f : ready > 1.0f ? 1.0f : ready)), 6,
			reloading ? 0xFFFFB040u : 0xFFE0E0E0u);
	}
	if (m_help == nullptr && TheDisplayStringManager != nullptr && TheFontLibrary != nullptr) {
		m_help = TheDisplayStringManager->newDisplayString();
		if (m_help != nullptr) m_help->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 13, TRUE));
	}
	if (m_help != nullptr) {
		m_help->setText(UnicodeString(m_mode == FIRST
			? L"FIRST PERSON   WASD move   mouse looks   left button fire   right button zoom   Space / C up / down, Shift + wheel speed (aircraft)   Alt: free cursor   V: back to RTS"
			: L"THIRD PERSON   WASD move   mouse looks   left button fire   right button zoom   wheel distance   Space / C up / down, Shift + wheel speed (aircraft)   Alt: free cursor   V: first person"));
		m_help->draw(sw / 2 - m_help->getWidth() / 2, 128, 0xFFFFE080u, 0xFF000000u);
	}
}
#endif // RTS_ZEROHOUR
