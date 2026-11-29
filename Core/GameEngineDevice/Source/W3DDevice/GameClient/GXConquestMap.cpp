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

// FILE: GXConquestMap.cpp ////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 24/11/2026 World Exploration, the conquest: THE DISTRICT MAP. The streamed world is
// only the window round the camera (about 2 km), the region 10 - 25 km: so the region is a 2D map drawn over the game,
// faded in as the camera rises past kMapFadeFrom (fully up at kMapFadeTo) or pinned with M. The game runs on under it.
// It shows the towns and their lands (each point of the region belongs to the nearest town, its size counted in),
// coloured by their owner, what was seen in them, the player's armies - in the game and parked outside the window -
// with where they are going, and the counterattack due. Its input (GameClient.cpp's gxWorldMapInput, after the window
// system, so the control bar still works): a click looks there (the camera comes down), a click on an army's square
// picks its units (in the game and parked: an army far off is ordered without going there), a right click sends the
// selected units (a town under the mouse: its middle), a drag moves the map, the wheel zooms it past where the camera
// stops. Parked units on their way march on across the map (marchParked) and stop short of an enemy town: the battle
// is fought for real when the camera goes there.
///////////////////////////////////////////////////////////////////////////////////////////////////

#if RTS_ZEROHOUR

#include "W3DDevice/GameClient/GXConquest.h"
#include "W3DDevice/GameClient/GXWorldStreamNet.h"		// GXWorldInflate
#include "WW3D2/texture.h"
#include "WW3D2/surfaceclass.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/MessageStream.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameFont.h"
#include "GameClient/Image.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/View.h"
#include "GameLogic/AI.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Object.h"
#include "GameClient/Keyboard.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"		// NO_MAX_SHOTS_LIMIT

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>

GXConquest *GXConquest::s_current = nullptr;

namespace
{
// Rising, the camera first turns to look straight down (the map is drawn from straight above) and the map fades in over
// it as it does, so the ground and the map meet with the same look. Both on the camera's height between kMapFadeFrom and
// kMapFadeTo: the tilt over its first kTiltSpan, the map over the part from kFadeFrom on, each eased in and out.
// (28/11/2026: 2400 / 3600 -> 3300 / 4500 - the owner's: the camera out further before the map takes over)
const Real kMapFadeFrom = 3300.0f;		// camera height: the camera starts to turn down
const Real kMapFadeTo = 4500.0f;			// the map fully up; the camera rises no further while it is, the wheel zooms the
																			// map instead (looking straight down the 3D view sees far less than tilted: no horizon)
const Real kTiltSpan = 0.6f;					// of the band: straight down by here
const Real kFadeFrom = 0.3f;					// of the band: the map starts to show here
const Real kMapMatch = 1.7f;					// the ground the 3D view shows across the screen, by its height, until measured
const Real kLookHeight = 1100.0f;			// a click on the map brings the camera down to this
const UnsignedInt kSecond = LOGICFRAMES_PER_SECOND;
const Real kInfantrySpeed = 22.0f;		// world units a second, marching outside the window
const Real kVehicleSpeed = 40.0f;

const WideChar *const kArmyName[3] = { L"GLA", L"China", L"USA" };
std::chrono::steady_clock::time_point s_mapDrawnAt;	///< the last drawMap (mapCoversScreen)

Real smooth01(Real x)
{
	x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
	return x * x * (3.0f - 2.0f * x);
}

Real screenW() { return TheDisplay != nullptr ? (Real)TheDisplay->getWidth() : 1600.0f; }
Real screenH() { return TheDisplay != nullptr ? (Real)TheDisplay->getHeight() : 900.0f; }

UnsignedInt withAlpha(UnsignedInt argb, Real alpha)
{
	const UnsignedInt a = (UnsignedInt)((Real)(argb >> 24) * (alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha));
	return (a << 24) | (argb & 0x00FFFFFFu);
}

DisplayString *newString(Int size)
{
	DisplayString *s = TheDisplayStringManager->newDisplayString();
	if (s != nullptr) s->setFont(TheFontLibrary->getFont(AsciiString("Arial"), size, TRUE));
	return s;
}

void growPool(std::vector<DisplayString *> &pool, size_t n, Int size)
{
	while (pool.size() < n) {
		DisplayString *s = newString(size);
		if (s == nullptr) break;
		pool.push_back(s);
	}
}

void freePool(std::vector<DisplayString *> &pool)
{
	for (size_t i = 0; i < pool.size(); ++i) if (TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(pool[i]);
	pool.clear();
}
}

// ------------------------------------------------------------------------------------------------ the view
Real GXConquest::mapScale() const
{
	Real h = TheTacticalView != nullptr ? TheTacticalView->getHeightAboveGround() : kMapFadeTo;
	if (h < kMapFadeFrom) h = kMapFadeFrom;
	if (m_mapPinned && h < kMapFadeTo) h = kMapFadeTo;
	return h * kMapMatch / screenW() * m_mapZoom;
}

/** The wheel over the game, in the conquest: the camera's height eased to where the notches ask (the stock wheel jumps a
tenth of the height a notch - through the tilt into the map that showed as a stutter). The same 10 % a notch as
LookAtXlat's; notches in a row add up. Option/Alt + wheel (the tilt) stays the game's. */
/** ZeroHourEarth 27/11/2026: the wheel turned fast goes further - a notch within 0.25 s of the last one is worth 1.35x
the one before it (at most 2.2 notches); a pause brings it back to one. From the whole region down into the game took
~40 notches. */
static Real wheelBoost()
{
	static std::chrono::steady_clock::time_point s_last;
	static Real s_boost = 1.0f;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	const Bool quick = s_last.time_since_epoch().count() != 0 && now - s_last < std::chrono::milliseconds(250);
	s_boost = quick ? (s_boost * 1.35f > 2.2f ? 2.2f : s_boost * 1.35f) : 1.0f;
	s_last = now;
	return s_boost;
}

Bool GXConquest::camWheel(Real spin)
{
	if (TheTacticalView == nullptr || spin == 0.0f || (TheKeyboard != nullptr && TheKeyboard->isAlt())) return FALSE;
	const Real h = TheTacticalView->getHeightAboveGround();
	if (h <= 1.0f) return FALSE;
	// 10 % a notch near the ground (as the game's own wheel), 25 % high up (half the map's fade and above)
	const Real step = h > kMapFadeFrom * 0.5f ? 1.25f : 1.1f;
	Real want = (m_camWant > 0.0f ? m_camWant : h) * powf(step, -spin * wheelBoost());
	// out: the camera stops where the map is fully up (the wheel zooms the map from there)
	if (spin < 0.0f && want > kMapFadeTo && h <= kMapFadeTo * 1.001f) want = kMapFadeTo;
	m_camWant = want;
	return TRUE;
}

/** The camera's pitch on the way up: from the player's own (tilt 0) to straight down (1); 0 again gives it back exactly. */
void GXConquest::mapTilt(Real tilt)
{
	if (TheTacticalView == nullptr) return;
	if (tilt <= 0.0f) {
		if (m_tiltOwned) {
			TheTacticalView->setPitch(m_tiltBase);
			m_tiltOwned = FALSE;
		}
		return;
	}
	if (!m_tiltOwned) {
		m_tiltBase = TheTacticalView->getPitch();
		m_tiltOwned = TRUE;
	}
	const Real down = DEG_TO_RADF(89.9f);
	const Real want = m_tiltBase + (down - m_tiltBase) * tilt;
	if (fabsf(want - TheTacticalView->getPitch()) > 1.0e-4f) TheTacticalView->setPitch(want);
}

void GXConquest::mapToScreen(double ax, double ay, Real *sx, Real *sy) const
{
	const Real s = mapScale();
	*sx = screenW() * 0.5f + (Real)((ax - m_mapCx) / s);
	*sy = screenH() * 0.5f - (Real)((ay - m_mapCy) / s);		// north up
}

void GXConquest::screenToMap(Real sx, Real sy, double *ax, double *ay) const
{
	const Real s = mapScale();
	*ax = m_mapCx + (double)(sx - screenW() * 0.5f) * s;
	*ay = m_mapCy - (double)(sy - screenH() * 0.5f) * s;
}

Int GXConquest::mapTownAt(Int sx, Int sy) const
{
	Int best = -1;
	Real bestD = 22.0f * 22.0f;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		Real x = 0.0f, y = 0.0f;
		mapToScreen(m_towns[i].ax, m_towns[i].ay, &x, &y);
		const Real dx = x - (Real)sx, dy = y - (Real)sy, d = dx * dx + dy * dy;
		if (d < bestD) { bestD = d; best = (Int)i; }
	}
	return best;
}

/** The 3D view under the fully up map is not drawn: at the map's height it is the dearest part of the frame (144 ->
64 fps at 3000) and none of it shows. ZHE_MAPDRAW3D=1 draws it anyway (to compare). */
Bool GXConquest::mapCoversScreen()
{
	static const Bool s_draw3d = getenv("ZHE_MAPDRAW3D") != nullptr && getenv("ZHE_MAPDRAW3D")[0] == '1';
	// only while the map is really being drawn (a frame without the HUD - a menu over it - must not stay empty)
	const Bool drawnLately = s_mapDrawnAt.time_since_epoch().count() != 0 &&
		std::chrono::steady_clock::now() - s_mapDrawnAt < std::chrono::milliseconds(250);
	return !s_draw3d && drawnLately && s_current != nullptr && s_current->m_active && s_current->m_mapAlpha >= 1.0f;
}

/** Every frame (from drawHud): the fade follows the camera's height (or the pin), the middle the camera. */
void GXConquest::mapUpdate()
{
	if (TheTacticalView == nullptr) return;
	// everything here eases by the time since the last frame (the same feel at 30 fps and at 240)
	static std::chrono::steady_clock::time_point s_last;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	Real dt = s_last.time_since_epoch().count() != 0 ? std::chrono::duration<Real>(now - s_last).count() : 0.0f;
	s_last = now;
	dt = dt < 0.0f ? 0.0f : dt > 0.1f ? 0.1f : dt;
	auto ease = [dt](Real rate) { return 1.0f - expf(-rate * dt); };
	// ZHE_CMAP=9 (a test aid): the wheel as the player turns it - a notch out every 0.4 s over 15..30 s, a notch in every
	// 0.4 s over 40..55 s; the tilt and the fade logged every 5th frame
	static const Bool s_sweep = getenv("ZHE_CMAP") != nullptr && getenv("ZHE_CMAP")[0] == '9';
	if (s_sweep) {
		static UnsignedInt s_lastFrame = 0;
		const UnsignedInt since = TheGameLogic->getFrame() - m_startFrame;
		if (since != s_lastFrame) {
			s_lastFrame = since;
			const UnsignedInt notch = kSecond * 2 / 5;
			if (since >= 15 * kSecond && since <= 30 * kSecond && (since - 15 * kSecond) % notch == 0) camWheel(-1.0f);
			if (since >= 40 * kSecond && since <= 55 * kSecond && (since - 40 * kSecond) % notch == 0) camWheel(1.0f);
			if (since >= 14 * kSecond && since <= 60 * kSecond && since % 5 == 0)
				log("conquest: test - sweep %.2f s: height %.0f, pitch %.1f, map %.3f, zoom %.2f", (Real)since / (Real)kSecond,
					TheTacticalView->getHeightAboveGround(), RAD_TO_DEGF(TheTacticalView->getPitch()), m_mapAlpha, m_mapZoom);
		}
	}
	// the wheel's height (camWheel): a few frames to get there - by height, as the game's own wheel moves it (the zoom
	// is not the height by a factor); given up when the camera goes no further (its limits)
	if (m_camWant > 0.0f) {
		const Real h0 = TheTacticalView->getHeightAboveGround();
		if (h0 <= 1.0f || fabsf(m_camWant - h0) < 0.5f || TheTacticalView->isUserControlLocked()) {
			m_camWant = 0.0f;
		} else {
			TheTacticalView->userZoom((m_camWant - h0) * ease(12.0f));
			if (fabsf(TheTacticalView->getHeightAboveGround() - h0) < 0.01f) m_camWant = 0.0f;		// at its limit
		}
	}
	// the map's own zoom (the wheel past the top)
	if (m_mapZoomWant > 0.0f) {
		// about the cursor: the place under it before the step is under it after
		double bx = 0.0, by = 0.0, ax2 = 0.0, ay2 = 0.0;
		if (m_zoomAnchored) screenToMap((Real)m_zoomAnchorX, (Real)m_zoomAnchorY, &bx, &by);
		m_mapZoom += (m_mapZoomWant - m_mapZoom) * ease(12.0f);
		if (fabsf(m_mapZoom / m_mapZoomWant - 1.0f) < 0.002f) { m_mapZoom = m_mapZoomWant; m_mapZoomWant = 0.0f; }
		if (m_zoomAnchored) {
			screenToMap((Real)m_zoomAnchorX, (Real)m_zoomAnchorY, &ax2, &ay2);
			m_mapCx += bx - ax2;
			m_mapCy += by - ay2;
			m_mapFollow = FALSE;
			m_mapEaseFollow = FALSE;
			if (m_mapZoomWant <= 0.0f) m_zoomAnchored = FALSE;
		}
	}
	const Real h = TheTacticalView->getHeightAboveGround();
	const Real band = (h - kMapFadeFrom) / (kMapFadeTo - kMapFadeFrom);
	// the tilt eases after the height (a jump of the height - a click on the map, M - turns the camera over a moment)
	const Real tiltWant = smooth01(band / kTiltSpan);
	m_tiltNow += (tiltWant - m_tiltNow) * ease(7.0f);
	if (fabsf(tiltWant - m_tiltNow) < 0.001f) m_tiltNow = tiltWant;
	mapTilt(m_tiltNow);
	Real target = smooth01((band - kFadeFrom) / (1.0f - kFadeFrom));
	if (m_mapPinned) target = 1.0f;
	// after a click: the map stays up until the ground where the camera went is in (no flat empty land), 12 s at most
	if (m_mapHold) {
		// (the window has to have come there first: ground ready counts only the window's chunks)
		Coord3D there;
		const Bool ready = m_host->conquestToWindow(m_mapHoldX, m_mapHoldY, 700.0f, &there) &&
			m_host->conquestGroundReady(m_mapHoldX, m_mapHoldY, 700.0f);
		// (27/11/2026: 12 -> 30 s - the window moves on its middle now, so this is reached only where the server is slow;
		// before, the 12 s let the camera down onto empty flat land)
		if (ready || TheGameLogic->getFrame() - m_mapHoldSince > 30 * kSecond) {
			m_mapHold = FALSE;
			m_mapZoom = 1.0f;		// down with the camera now
			m_mapZoomWant = 0.0f;
			m_mapFollow = TRUE;
			log("conquest: the map's jump - the ground %s after %.1f s", ready ? "in" : "still coming",
				(Real)(TheGameLogic->getFrame() - m_mapHoldSince) / (Real)kSecond);
		} else {
			target = 1.0f;
		}
	}
	// eased; the pin and the hold faster. Close to its end it lands on it (fully up: the 3D view is not drawn)
	m_mapAlpha += (target - m_mapAlpha) * ease(m_mapHold || m_mapPinned ? 14.0f : 8.0f);
	if (fabsf(target - m_mapAlpha) < 0.004f) m_mapAlpha = target;
	if (m_mapAlpha <= 0.0f) {
		m_mapFollow = TRUE;
		m_mapZoom = 1.0f;
		m_mapZoomWant = 0.0f;
		m_mapDragging = FALSE;
	}
	if (m_mapFollow) {
		double cx = 0.0, cy = 0.0;
		m_host->conquestToAbsolute(TheTacticalView->getPosition(), &cx, &cy);
		if (m_mapEaseFollow && m_mapAlpha > 0.02f) {
			// the map's middle glides to where the camera went down (the place under the cursor comes to the middle)
			m_mapCx += (cx - m_mapCx) * ease(8.0f);
			m_mapCy += (cy - m_mapCy) * ease(8.0f);
			if (fabs(cx - m_mapCx) < 2.0 && fabs(cy - m_mapCy) < 2.0) m_mapEaseFollow = FALSE;
		} else {
			m_mapCx = cx;
			m_mapCy = cy;
			m_mapEaseFollow = FALSE;
		}
	}
}

/** The wheel in on the map: the camera to the place under the cursor - put there at once when the window has it (it
comes down there), else the jump there (mapLookAt: it holds the map until the ground is in). FALSE: the jump. */
Bool GXConquest::mapDescendTo(Int sx, Int sy)
{
	if (TheTacticalView == nullptr || m_host == nullptr || m_mapAlpha < 0.5f) return TRUE;
	double ax = 0.0, ay = 0.0;
	screenToMap((Real)sx, (Real)sy, &ax, &ay);
	Coord3D p;
	if (m_host->conquestToWindow(ax, ay, 300.0f, &p)) {
		p.z = TheTacticalView->getPosition().z;
		TheTacticalView->lookAt(&p);
		m_mapFollow = TRUE;
		m_mapEaseFollow = TRUE;
		return TRUE;
	}
	mapLookAt(ax, ay);
	return FALSE;
}

/** M: the map up, the whole region in view - a little above the middle (the control bar covers the bottom). */
void GXConquest::mapPinRegion()
{
	m_mapPinned = TRUE;
	const Real half = (Real)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15) * 4000.0f;
	const Real h = TheTacticalView != nullptr ? TheTacticalView->getHeightAboveGround() : kMapFadeTo;
	const Real base = (h > kMapFadeTo ? h : kMapFadeTo) * kMapMatch / screenW();
	const Real zoom = 2.25f * half / (screenH() - 200.0f) / base;
	m_mapZoom = zoom < 1.0f ? 1.0f : zoom;
	m_mapZoomWant = 0.0f;
	m_mapFollow = FALSE;
	if (!m_towns.empty()) {
		m_mapCx = m_towns[0].ax;
		m_mapCy = m_towns[0].ay - 90.0 * (double)(base * m_mapZoom);
	}
}

void GXConquest::mapLookAt(double ax, double ay)
{
	if (TheTacticalView == nullptr) return;
	Coord3D p;
	m_host->conquestToWindow(ax, ay, -1.0e9f, &p);
	TheTacticalView->lookAt(&p);
	m_camWant = m_mapZoomWant = 0.0f;
	const Real maxH = TheGlobalData->m_maxCameraHeight;
	if (maxH > 1.0f) TheTacticalView->setZoom((kLookHeight < maxH ? kLookHeight : maxH) / maxH);
	// the map keeps its view while the ground there comes (mapUpdate lets it go and follow the camera down after)
	if (m_mapAlpha > 0.5f) {
		m_mapZoom = mapScale() / ((kLookHeight > kMapFadeFrom ? kLookHeight : kMapFadeFrom) * kMapMatch / screenW());
		if (m_mapZoom < 1.0f) m_mapZoom = 1.0f;
		m_mapFollow = FALSE;
	} else {
		m_mapZoom = 1.0f;
		m_mapFollow = TRUE;
	}
	m_mapPinned = FALSE;
	m_mapHold = TRUE;
	m_mapHoldX = ax;
	m_mapHoldY = ay;
	m_mapHoldSince = TheGameLogic->getFrame();
}

/** The map's armies: the player's units gathered by the kilometre square (absolute) they stand in. */
static long long armyKey(double ax, double ay)
{
	return ((long long)floor(ax / 4000.0) << 32) ^ ((long long)floor(ay / 4000.0) & 0xFFFFFFFFLL);
}

/** A left click on an army's square: the player's units of its kilometre square - in the game and parked - become the
selection (the others are let go), ready for a right click. Off the squares: FALSE (the click looks there). */
Bool GXConquest::mapSelectArmy(Int sx, Int sy)
{
	Player *me = player();
	if (me == nullptr || TheInGameUI == nullptr || TheMessageStream == nullptr) return FALSE;
	// a base away (its house): its producing buildings, one a click in turn - the command bar builds with the one picked
	for (size_t i = 0; i < m_mapBaseHits.size(); ++i) {
		const Int dx = m_mapBaseHits[i].x - sx, dy = m_mapBaseHits[i].y - (sy + 4);
		if (dx * dx + dy * dy > 14 * 14) continue;
		std::vector<GXPocketView> pocket;
		m_host->conquestPocket(me->getPlayerIndex(), pocket);
		std::vector<Object *> producers, others;
		for (size_t k = 0; k < pocket.size(); ++k) {
			if (armyKey(pocket[k].ax, pocket[k].ay) != m_mapBaseHits[i].key) continue;
			Object *o = TheGameLogic->findObjectByID(pocket[k].id);
			if (o == nullptr || o->getDrawable() == nullptr) continue;
			(pocket[k].producer ? producers : others).push_back(o);
		}
		std::vector<Object *> &list = producers.empty() ? others : producers;
		if (list.empty()) return FALSE;
		Object *pick = list[(size_t)(m_mapBaseCycle++ % (Int)list.size())];
		TheInGameUI->deselectAllDrawables();
		TheInGameUI->selectDrawable(pick->getDrawable());
		GameMessage *group = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP);
		group->appendBooleanArgument(TRUE);
		group->appendObjectIDArgument(pick->getID());
		UnicodeString text;
		text.format(L"%ls picked (%d of %d at this base) - build in the command bar; what it makes comes out here. Click again: the next.",
			pick->getTemplate()->getDisplayName().isEmpty() ? L"A building" : pick->getTemplate()->getDisplayName().str(),
			(Int)((m_mapBaseCycle - 1) % (Int)list.size()) + 1, (Int)list.size());
		notice(text, 6);
		log("conquest: map - a base building picked: %s", pick->getTemplate()->getName().str());
		return TRUE;
	}
	const ArmyHit *hit = nullptr;
	Int best = 13 * 13;		// a little past the square's edge (7 + 2 border)
	for (size_t i = 0; i < m_mapArmyHits.size(); ++i) {
		const Int dx = m_mapArmyHits[i].x - sx, dy = m_mapArmyHits[i].y - sy;
		if (dx * dx + dy * dy <= best) { best = dx * dx + dy * dy; hit = &m_mapArmyHits[i]; }
	}
	if (hit == nullptr) return FALSE;
	const long long key = hit->key;
	TheInGameUI->deselectAllDrawables();
	GameMessage *group = nullptr;
	Int inGame = 0, away = 0;
	for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
		if (o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
				o->getAIUpdateInterface() == nullptr || o->isEffectivelyDead() || o->isContained() || o->getDrawable() == nullptr) continue;
		double ax = 0.0, ay = 0.0;
		m_host->conquestToAbsolute(*o->getPosition(), &ax, &ay);
		if (armyKey(ax, ay) != key) continue;
		TheInGameUI->selectDrawable(o->getDrawable());
		// the command translator gives orders only to a group it has seen made (as a box selection makes it)
		if (group == nullptr) {
			group = TheMessageStream->appendMessage(GameMessage::MSG_CREATE_SELECTED_GROUP);
			group->appendBooleanArgument(TRUE);
		}
		group->appendObjectIDArgument(o->getID());
		++inGame;
	}
	std::vector<GXParkedView> parked;
	m_host->conquestParked(me->getPlayerIndex(), parked);
	for (size_t i = 0; i < parked.size(); ++i) {
		if (parked[i].structure) continue;
		const Bool mine = armyKey(parked[i].ax, parked[i].ay) == key;
		if (mine) ++away;
		if (mine != parked[i].selected) m_host->conquestParkedSelect(parked[i].index, mine);
	}
	UnicodeString text;
	text.format(L"%d units picked - right-click on the map where they should go.", inGame + away);
	notice(text, 5);
	log("conquest: map - an army picked: %d in the game, %d parked", inGame, away);
	return TRUE;
}

/** A right click: the selected units (in the game, and the parked ones that were selected) go there. A unit in the
game is sent by the window (past it: to its edge, then parked there and marched on); a parked one marches at once. */
void GXConquest::mapOrder(double ax, double ay, Int town)
{
	Player *me = player();
	if (me == nullptr || TheInGameUI == nullptr) return;
	Int sent = 0;
	const DrawableList *sel = TheInGameUI->getAllSelectedDrawables();
	if (sel != nullptr) {
		for (DrawableListCIt it = sel->begin(); it != sel->end(); ++it) {
			Object *o = (*it) != nullptr ? (*it)->getObject() : nullptr;
			if (o == nullptr || o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->getAIUpdateInterface() == nullptr) continue;
			// spread round the point a little (not all on one spot)
			const double ox = (double)((Int)rnd(240) - 120), oy = (double)((Int)rnd(240) - 120);
			m_host->conquestSendFar(o, ax + ox, ay + oy);
			++sent;
		}
	}
	std::vector<GXParkedView> parked;
	m_host->conquestParked(me->getPlayerIndex(), parked);
	for (size_t i = 0; i < parked.size(); ++i) {
		if (!parked[i].selected || parked[i].structure) continue;
		const double ox = (double)((Int)rnd(240) - 120), oy = (double)((Int)rnd(240) - 120);
		m_host->conquestParkedMove(parked[i].index, parked[i].ax, parked[i].ay, TRUE, ax + ox, ay + oy);
		++sent;
	}
	UnicodeString text;
	if (sent == 0) text = L"Pick units first (click an army on the map, or select them), then right-click where they should go.";
	else if (town >= 0) text.format(L"%d units are on their way to %ls.", sent, m_towns[town].name.c_str());
	else text.format(L"%d units are on their way.", sent);
	notice(text, 5);
	log("conquest: map order - %d units to %.0f,%.0f%s", sent, ax, ay, town >= 0 ? " (a town)" : "");
}

/** Every second: the player's parked units on their way move on (outside the window nothing else moves them). One
reaching its goal stops; one coming to an enemy town it is not going to stops at its edge, and so does one going to an
enemy town: the fight is the real one, when the window comes there. A unit that comes into the window is made again
by it (GXWorldStream::restoreParkedUnits) and goes on in the game. */
void GXConquest::marchParked()
{
	Player *me = player();
	if (me == nullptr) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	if (m_lastMarch == 0) m_lastMarch = now;
	const Real seconds = (Real)(now - m_lastMarch) / (Real)kSecond;
	m_lastMarch = now;
	if (seconds <= 0.0f) return;
	static const double s_fast = getenv("ZHE_MARCHX") != nullptr ? atof(getenv("ZHE_MARCHX")) : 1.0;	// a test aid
	std::vector<GXParkedView> parked;
	m_host->conquestParked(me->getPlayerIndex(), parked);
	const Int stations = sitesOwned(SITE_STATION, OWNER_PLAYER);
	// THE ENEMY'S ARMIES march too: straight at their goal at their kind's pace; they stop at it (enemyArrivals
	// storms or garrisons) - or meet the player's on the way (fieldBattles)
	Player *e = enemy();
	// ENGAGED: an army within 1.5 km of the other side's halts and fights it out (fieldBattles) - they no longer pass
	// through each other
	std::vector<std::pair<double, double> > foesMarching;
	auto engaged = [](double x, double y, const std::vector<std::pair<double, double> > &others) {
		for (size_t k = 0; k < others.size(); ++k) {
			const double dx = others[k].first - x, dy = others[k].second - y;
			if (dx * dx + dy * dy < 6000.0 * 6000.0) return TRUE;
		}
		return FALSE;
	};
	if (e != nullptr) {
		std::vector<GXParkedView> theirs;
		m_host->conquestParked(e->getPlayerIndex(), theirs);
		std::vector<std::pair<double, double> > mine;
		for (size_t i = 0; i < parked.size(); ++i) if (!parked[i].structure) mine.push_back(std::make_pair(parked[i].ax, parked[i].ay));
		for (size_t i = 0; i < theirs.size(); ++i) if (theirs[i].hasGoal && !theirs[i].structure) foesMarching.push_back(std::make_pair(theirs[i].ax, theirs[i].ay));
		for (size_t i = 0; i < theirs.size(); ++i) {
			const GXParkedView &u = theirs[i];
			if (!u.hasGoal || u.structure) continue;
			if (engaged(u.ax, u.ay, mine)) continue;
			const double dx = u.gx - u.ax, dy = u.gy - u.ay, len = sqrt(dx * dx + dy * dy);
			// (an army the commander raised has no speed of its own: a column on the roads, ~25 km/h)
			Real speed = u.speed > 1.0f ? u.speed * 0.75f : 28.0f;
			speed = speed < 8.0f ? 8.0f : speed > 90.0f ? 90.0f : speed;
			const double step = speed * seconds * (s_fast > 0.0 ? s_fast : 1.0);
			if (len <= 200.0) continue;					// there: its arrival is worked out (enemyArrivals)
			const double go = len - 150.0 < step ? len - 150.0 : step;
			m_host->conquestParkedMove(u.index, u.ax + dx / len * go, u.ay + dy / len * go, TRUE, u.gx, u.gy);
			// the player warned: an enemy army 2 km from a place of his (once in 20 s)
			if (len < 8000.0 && now - m_lastApproachNotice > 20 * kSecond) {
				for (size_t t = 0; t < m_towns.size(); ++t) {
					const Town &town = m_towns[t];
					const double tx = u.gx - town.ax, ty = u.gy - town.ay;
					if (town.owner != OWNER_PLAYER || tx * tx + ty * ty > (double)town.radius * town.radius) continue;
					m_lastApproachNotice = now;
					UnicodeString text;
					text.format(L"WARNING: an enemy army is 2 km from %ls!  Defend it - or it falls.", town.name.c_str());
					notice(text, 7);
					break;
				}
			}
			if (i == 0 && (now / kSecond) % 10 == 0)
				log("conquest: an enemy army marching at %.0f,%.0f, %.0f to go (%d on the map)", u.ax, u.ay, len, (Int)theirs.size());
		}
	}
	std::vector<Int> arrived(m_towns.size(), 0);		// units that came to an enemy town's edge this second
	for (size_t i = 0; i < parked.size(); ++i) {
		const GXParkedView &u = parked[i];
		if (!u.hasGoal || u.structure) continue;
		if (engaged(u.ax, u.ay, foesMarching)) continue;		// in a field battle: it holds its ground
		const double dx = u.gx - u.ax, dy = u.gy - u.ay, len = sqrt(dx * dx + dy * dy);
		// its own top speed, three quarters of it (the map's way is straight, the real one winds and climbs); one
		// parked before its speed was kept: by its kind
		Real speed = u.speed > 1.0f ? u.speed * 0.75f : (u.infantry ? kInfantrySpeed : kVehicleSpeed);
		speed = speed < 8.0f ? 8.0f : speed > 90.0f ? 90.0f : speed;
		// the railway: each station of the player's a quarter faster on the map (at most a half)
		speed *= 1.0f + 0.25f * (Real)(stations < 2 ? stations : 2);
		const double step = speed * seconds * (s_fast > 0.0 ? s_fast : 1.0);
		double nx = u.ax, ny = u.ay;
		Bool going = TRUE;
		if (len <= step || len < 80.0) { nx = u.gx; ny = u.gy; going = FALSE; }
		else { nx = u.ax + dx / len * step; ny = u.ay + dy / len * step; }
		// an enemy town not in the window: stop at its edge, and wait there. One inside it that marches AWAY from it to a
		// goal elsewhere goes on out (a town taken round it: the squad gone from home, a counterattack took the town it was
		// still leaving, and it stood there for good); one heading in or through it still waits.
		for (size_t t = 0; t < m_towns.size() && going; ++t) {
			const Town &town = m_towns[t];
			if (town.owner != OWNER_ENEMY || town.inWindow) continue;
			const double edge = town.radius * 1.3;
			const double tx = nx - town.ax, ty = ny - town.ay;
			if (tx * tx + ty * ty > edge * edge) continue;
			const double ux = u.ax - town.ax, uy = u.ay - town.ay;
			if (ux * ux + uy * uy <= edge * edge) {
				const double gx = u.gx - town.ax, gy = u.gy - town.ay;
				if (gx * gx + gy * gy > edge * edge && tx * tx + ty * ty > ux * ux + uy * uy) continue;	// leaving it: on
				nx = u.ax; ny = u.ay;																				// already there: it waits
			}
			else ++arrived[t];																								// comes there now
			going = FALSE;
		}
		if (!going && (nx != u.gx || ny != u.gy)) {
			m_host->conquestParkedMove(u.index, nx, ny, TRUE, u.gx, u.gy);	// waits at the town (goes on once it is taken)
			continue;
		}
		m_host->conquestParkedMove(u.index, nx, ny, going, u.gx, u.gy);
	}
	// the player told: an army has come to an enemy town and waits (the fight is when the camera goes there)
	for (size_t t = 0; t < arrived.size(); ++t) {
		if (arrived[t] == 0) continue;
		if (now - m_lastArrivalNotice < 8 * kSecond) continue;
		m_lastArrivalNotice = now;
		UnicodeString text;
		text.format(L"Your units have come to %ls and wait at its edge - click it on the map (M) to fight there.", m_towns[t].name.c_str());
		notice(text, 8);
		log("conquest: %d units came to %s", arrived[t], m_towns[t].nameUtf8.c_str());
	}
}

// ------------------------------------------------------------------------------------------------ input
Bool GXConquest::mapInput(const GameMessage *msg)
{
	GXConquest *self = s_current;
	if (self == nullptr || !self->m_active || self->m_host == nullptr || msg == nullptr || TheTacticalView == nullptr) return FALSE;
	const GameMessage::Type type = msg->getType();
	if (type == GameMessage::MSG_RAW_KEY_DOWN || type == GameMessage::MSG_RAW_KEY_UP) {
		if (msg->getArgument(0)->integer != KEY_M) return FALSE;
		const Int state = msg->getArgument(1)->integer;
		if (type == GameMessage::MSG_RAW_KEY_DOWN && (state & KEY_STATE_AUTOREPEAT) == 0) {
			if (self->m_mapAlpha > 0.5f) {
				// closing: the pin off, and the camera below the fade if it is up there
				self->m_mapPinned = FALSE;
				self->m_camWant = 0.0f;
				const Real maxH = TheGlobalData->m_maxCameraHeight;
				if (TheTacticalView->getHeightAboveGround() > kMapFadeFrom && maxH > 1.0f)
					TheTacticalView->setZoom(kMapFadeFrom * 0.8f / maxH);
			} else {
				self->mapPinRegion();
			}
		}
		return TRUE;
	}
	if (type <= GameMessage::MSG_RAW_MOUSE_BEGIN || type >= GameMessage::MSG_RAW_MOUSE_END) return FALSE;
	if (self->m_mapAlpha < 0.5f) {		// mostly the game: its own - but the wheel eased (camWheel)
		if (type == GameMessage::MSG_RAW_MOUSE_WHEEL && msg->getArgumentCount() >= 2) return self->camWheel(msg->getArgument(1)->real);
		return FALSE;
	}
	const ICoord2D at = msg->getArgument(0)->pixel;
	self->m_mouseX = at.x;
	self->m_mouseY = at.y;
	const Real s = self->mapScale();
	switch (type) {
		case GameMessage::MSG_RAW_MOUSE_POSITION:
		case GameMessage::MSG_RAW_MOUSE_LEFT_DRAG:
			if (self->m_mapDragging) {
				if (abs(at.x - self->m_mapDownX) + abs(at.y - self->m_mapDownY) > 4) self->m_mapDragged = TRUE;
				if (self->m_mapDragged) {
					self->m_mapFollow = FALSE;
					self->m_mapCx = self->m_mapDownCx - (double)(at.x - self->m_mapDownX) * s;
					self->m_mapCy = self->m_mapDownCy + (double)(at.y - self->m_mapDownY) * s;
				}
			}
			self->m_mapHover = self->mapTownAt(at.x, at.y);
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN:
			self->m_mapDragging = TRUE;
			self->m_mapDragged = FALSE;
			self->m_mapDownX = at.x;
			self->m_mapDownY = at.y;
			self->m_mapDownCx = self->m_mapCx;
			self->m_mapDownCy = self->m_mapCy;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP:
			if (self->m_mapDragging && !self->m_mapDragged && self->mapSelectArmy(at.x, at.y)) {
				self->m_mapDragging = FALSE;		// an army picked: the camera stays
				return TRUE;
			}
			if (self->m_mapDragging && !self->m_mapDragged) {
				const Int town = self->mapTownAt(at.x, at.y);
				double ax = 0.0, ay = 0.0;
				if (town >= 0) { ax = self->m_towns[town].ax; ay = self->m_towns[town].ay; }
				else self->screenToMap((Real)at.x, (Real)at.y, &ax, &ay);
				self->mapLookAt(ax, ay);
			}
			self->m_mapDragging = FALSE;
			return TRUE;
		case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP: {
			const Int town = self->mapTownAt(at.x, at.y);
			double ax = 0.0, ay = 0.0;
			if (town >= 0) { ax = self->m_towns[town].ax; ay = self->m_towns[town].ay; }
			else self->screenToMap((Real)at.x, (Real)at.y, &ax, &ay);
			self->mapOrder(ax, ay, town);
			return TRUE;
		}
		case GameMessage::MSG_RAW_MOUSE_WHEEL: {
			const Real spin = msg->getArgumentCount() >= 2 ? msg->getArgument(1)->real : 0.0f;
			const Real maxH = TheGlobalData->m_maxCameraHeight;
			const Real h = TheTacticalView->getHeightAboveGround();
			const Real half = (Real)(self->m_settings.conquestRegionKm > 0 ? self->m_settings.conquestRegionKm : 15) * 4000.0f;
			const Real maxZoom = 3.0f * half / screenH() / (kMapFadeTo * kMapMatch / screenW());
			// (the height the camera is going to, while the wheel's last notches ease it there)
			const Real camTo = self->m_camWant > 0.0f ? self->m_camWant : h;
			const Real zoomNow = self->m_mapZoomWant > 0.0f ? self->m_mapZoomWant : self->m_mapZoom;
			if (spin < 0.0f) {		// toward the user: out
				if (!self->m_mapPinned && camTo < kMapFadeTo * 0.999f && h < maxH * 0.97f) return self->camWheel(spin);		// the camera rises first
				Real z = zoomNow * powf(1.3f, -spin * wheelBoost());		// (27/11/2026: 1.2 -> 1.3 a notch, faster spun)
				if (z > maxZoom) z = maxZoom < 1.0f ? 1.0f : maxZoom;
				self->m_mapZoomWant = z;
				self->m_zoomAnchorX = at.x;		// the place under the cursor stays under it
				self->m_zoomAnchorY = at.y;
				self->m_zoomAnchored = TRUE;
				return TRUE;
			}
			if (spin > 0.0f) {		// in
				if (zoomNow > 1.001f) {
					Real z = zoomNow / powf(1.3f, spin * wheelBoost());
					self->m_mapZoomWant = z < 1.0f ? 1.0f : z;
					self->m_zoomAnchorX = at.x;
					self->m_zoomAnchorY = at.y;
					self->m_zoomAnchored = TRUE;
					return TRUE;
				}
				// down into the game WHERE THE CURSOR IS on the map (not back where the map was opened)
				if (!self->mapDescendTo(at.x, at.y)) return TRUE;		// far off: the jump there (the ground comes first)
				if (self->m_mapPinned) {		// the pin off: the camera takes the wheel from here (down: the map fades)
					self->m_mapPinned = FALSE;
					self->m_camWant = 0.0f;
					if (h < kMapFadeTo && maxH > 1.0f) TheTacticalView->setZoom(kMapFadeTo / maxH);
					return TRUE;
				}
				return self->camWheel(spin);
			}
			return TRUE;
		}
		default:
			return TRUE;		// the other buttons: the map's, while it is up
	}
}

// ------------------------------------------------------------------------------------------------ the picture
/** R_REGIONMAP: <ddddHHI> its box (world units, absolute), its size, the raw length; then the RGB rows, deflated. */
void GXConquest::regionMapReply(unsigned int rid, const std::string &body)
{
	Picture *p = !m_active ? nullptr : rid == m_picture.rid ? &m_picture : rid == m_detail.rid ? &m_detail : nullptr;
	if (p == nullptr) {
		log("conquest: a district map's picture not taken (rid %u, %u bytes)", rid, (unsigned)body.size());
		return;
	}
	if (p == &m_detail) m_detailWaiting = FALSE;
	const char *bad = p->take(body);
	if (bad != nullptr)
		log("conquest: a district map's picture not taken: %s", bad);
	else
		log("conquest: the district map's %s - %d x %d, %.1f km across", p == &m_detail ? "detail" : "picture", p->w, p->h,
			(p->nx1 - p->nx0) / 4000.0);
}

const char *GXConquest::Picture::take(const std::string &body)
{
	if (body.size() < 44) return "too short";
	double box[4];
	unsigned short pw = 0, ph = 0;
	unsigned int raw = 0;
	memcpy(box, body.data(), 32);
	memcpy(&pw, body.data() + 32, 2);
	memcpy(&ph, body.data() + 34, 2);
	memcpy(&raw, body.data() + 36, 4);
	if (pw == 0 || ph == 0 || pw > 4096 || ph > 4096 || raw != (unsigned int)pw * ph * 3) return "a bad head";
	std::vector<unsigned char> data(raw);
	if (!GXWorldInflate((const unsigned char *)body.data() + 40, body.size() - 40, data.data(), raw)) return "damaged";
	rgb.swap(data);
	w = pw;
	h = ph;
	// the box goes with the texture: kept apart until make() (the old picture stays where it was meanwhile)
	nx0 = box[0]; ny0 = box[1]; nx1 = box[2]; ny1 = box[3];
	return nullptr;
}

/** R_PREBAKE: <IIB> chunks on disk, of how many, the state (0 running, 1 done, 2 stopped). */
void GXConquest::prebakeReply(unsigned int rid, const std::string &body)
{
	if (!m_active || rid != m_bakeRid || body.size() < 9) return;
	unsigned int done = 0, total = 0;
	memcpy(&done, body.data(), 4);
	memcpy(&total, body.data() + 4, 4);
	const Int state = (Int)(unsigned char)body[8];
	if (state != m_bakeState) log("conquest: the region made ahead - %u / %u chunks, state %d", done, total, state);
	m_bakeDone = done;
	m_bakeTotal = total;
	m_bakeState = state;
}

/** Its texture, made on the render thread the first time the map is drawn after the picture came. */
void GXConquest::Picture::make()
{
	if (rgb.empty()) return;
	TextureClass *tex = MSGNEW("TextureClass") TextureClass(w, h, WW3D_FORMAT_X8R8G8B8, MIP_LEVELS_1);
	SurfaceClass *surface = tex != nullptr ? tex->Get_Surface_Level() : nullptr;
	if (surface == nullptr) {
		if (tex != nullptr) REF_PTR_RELEASE(tex);
		rgb.clear();
		return;
	}
	SurfaceClass::SurfaceDescription desc;
	surface->Get_Description(desc);
	int pitch = 0;
	void *bits = surface->Lock(&pitch);
	const unsigned int bpp = Get_Bytes_Per_Pixel(desc.Format);
	if (bits != nullptr) {
		for (Int y = 0; y < h; ++y) {
			const unsigned char *row = &rgb[(size_t)y * w * 3];
			for (Int x = 0; x < w; ++x) {
				const Color c = GameMakeColor(row[3 * x], row[3 * x + 1], row[3 * x + 2], 255);
				surface->Draw_Pixel(x, y, ARGB_Color_To_WW3D_Color(desc.Format, c), bpp, bits, pitch);
			}
		}
		surface->Unlock();
	}
	REF_PTR_RELEASE(surface);
	release();		// the old picture (its rgb is the new one's, kept)
	texture = tex;
	image = newInstance(Image);
	Region2D uv;
	uv.lo.x = 0.0f; uv.lo.y = 0.0f;
	uv.hi.x = 1.0f; uv.hi.y = 1.0f;
	image->setStatus(IMAGE_STATUS_RAW_TEXTURE);
	image->setRawTextureData(texture);
	image->setUV(&uv);
	image->setTextureWidth(w);
	image->setTextureHeight(h);
	ICoord2D size;
	size.x = w;
	size.y = h;
	image->setImageSize(&size);
	x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
	std::vector<unsigned char>().swap(rgb);		// the texture has it now
}

void GXConquest::Picture::release()
{
	if (image != nullptr) { deleteInstance(image); image = nullptr; }
	if (texture != nullptr) REF_PTR_RELEASE(texture);
	texture = nullptr;
}

/** Protocol 8: while the map is zoomed in past what the region's picture shows sharp, a picture of the few km round
its middle (the server draws it from the street-level tiles: buildings, streets); asked again when the middle has
moved a quarter of the way out of the last one, one at a time, at most every 1.5 s. */
void GXConquest::askDetail()
{
	if (m_host == nullptr || m_host->conquestServerProtocol() < 8 || !m_picture.ready()) return;
	const UnsignedInt now = TheGameLogic->getFrame();
	if (m_detailWaiting && now - m_detailAskedAt > 20 * kSecond) m_detailWaiting = FALSE;		// no answer (an error)
	if (m_detailWaiting) return;
	if (m_detailAskedAt != 0 && now - m_detailAskedAt < 3 * kSecond / 2) return;
	const double regionPx = (m_picture.x1 - m_picture.x0) / (double)(m_picture.w > 0 ? m_picture.w : 1);
	if ((double)mapScale() > regionPx * 0.25) return;		// the region's picture is sharp enough
	const double kHalf = 2000.0 * 4.0;		// 2 km each way (world units)
	if (m_detailAskedAt != 0) {
		const double dx = m_mapCx - m_detailCx, dy = m_mapCy - m_detailCy;
		if (fabs(dx) < kHalf * 0.25 && fabs(dy) < kHalf * 0.25) return;
	}
	std::string body;
	const unsigned short km = (unsigned short)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15), size = 2048;
	const unsigned short halfM = 2000;
	body.append((const char *)&km, 2);
	body.append((const char *)&size, 2);
	body.append((const char *)&m_mapCx, 8);
	body.append((const char *)&m_mapCy, 8);
	body.append((const char *)&halfM, 2);
	m_detail.rid = m_host->conquestSend(M_REGIONMAP, body);
	m_detailWaiting = TRUE;
	m_detailAskedAt = now;
	m_detailCx = m_mapCx;
	m_detailCy = m_mapCy;
}

// ------------------------------------------------------------------------------------------------ drawing
void GXConquest::mapEnd()
{
	m_picture.release();
	m_detail.release();
	std::vector<unsigned char>().swap(m_picture.rgb);
	std::vector<unsigned char>().swap(m_detail.rgb);
	m_pictureAsked = FALSE;
	m_detailWaiting = FALSE;
	m_detailAskedAt = 0;
	freePool(m_mapNames);
	freePool(m_mapInfo);
	freePool(m_mapArmies);
	freePool(m_mapFoes);
	if (m_mapTitle != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_mapTitle);
	if (m_mapHelp != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_mapHelp);
	if (m_mapAttack != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_mapAttack);
	m_mapTitle = m_mapHelp = m_mapAttack = nullptr;
	m_mapAlpha = 0.0f;
	m_mapPinned = FALSE;
}

void GXConquest::drawMap()
{
	if (TheDisplay == nullptr || m_host == nullptr || TheGameLogic == nullptr) return;
	s_mapDrawnAt = std::chrono::steady_clock::now();
	const Real A = m_mapAlpha;
	const Real W = screenW(), H = screenH();
	const Real s = mapScale();
	const UnsignedInt now = TheGameLogic->getFrame();
	Player *me = player();
	const double half = (double)(m_settings.conquestRegionKm > 0 ? m_settings.conquestRegionKm : 15) * 4000.0;
	const double homeX = m_towns.empty() ? m_mapCx : m_towns[0].ax, homeY = m_towns.empty() ? m_mapCy : m_towns[0].ay;

	// the ground: outside the region darker. While the map fades in, the 3D view shows through: the ground's own
	// colour comes last (its cube), the lands' colours first
	const Real G = A * A * A;
	// fully up it is opaque: the 3D scene under it is not drawn then (mapCoversScreen), nothing old may show through
	TheDisplay->drawFillRect(0, 0, (Int)W, (Int)H, withAlpha(A >= 1.0f ? 0xFF182018u : 0xF0182018u, G));
	// the region's picture (REGIONMAP: its land, water, roads and hills), when the server sent it
	// and over it, zoomed in, the sharper picture of the few km round the middle (askDetail)
	m_picture.make();
	m_detail.make();
	askDetail();
	const Bool picture = m_picture.ready();
	for (Int k = 0; k < 2; ++k) {
		const Picture &p = k == 0 ? m_picture : m_detail;
		if (!p.ready()) continue;
		if (k == 1 && (double)s > (p.x1 - p.x0) / (double)(p.w > 0 ? p.w : 1) * 4.0) continue;	// too small to matter
		Real px0 = 0.0f, py0 = 0.0f, px1 = 0.0f, py1 = 0.0f;
		mapToScreen(p.x0, p.y1, &px0, &py0);		// north-west
		mapToScreen(p.x1, p.y0, &px1, &py1);		// south-east
		if (px1 < 0.0f || py1 < 0.0f || px0 > W || py0 > H) continue;
		TheDisplay->drawImage(p.image, (Int)px0, (Int)py0, (Int)px1, (Int)py1, withAlpha(0xFFFFFFFFu, G));
	}
	TheDisplay->beginBatch();

	// THE LANDS: each cell of the screen belongs to the town nearest it (a bigger town reaches further), within the
	// region; the cells drawn in runs along each row, the borders where the town changes (darker where the owner does)
	const Int cell = 10;
	const Int cols = (Int)W / cell + 1, rows = (Int)H / cell + 1;
	// (cells x towns is ~1.5 million distances at 110 towns: kept while the view stays put, and a town's square root
	// taken only when it can beat the best so far - the same answer)
	if (m_landOwner.size() != (size_t)(cols * rows) || m_landCols != cols || m_landRows != rows || m_landCx != m_mapCx ||
			m_landCy != m_mapCy || m_landScale != s || m_landTowns != m_towns.size()) {
		m_landOwner.assign((size_t)(cols * rows), -1);
		m_landCols = cols;
		m_landRows = rows;
		m_landCx = m_mapCx;
		m_landCy = m_mapCy;
		m_landScale = s;
		m_landTowns = m_towns.size();
		for (Int r = 0; r < rows; ++r) {
			for (Int c = 0; c < cols; ++c) {
				double ax = 0.0, ay = 0.0;
				screenToMap((Real)(c * cell + cell / 2), (Real)(r * cell + cell / 2), &ax, &ay);
				const double hx = ax - homeX, hy = ay - homeY;
				if (hx * hx + hy * hy > half * half * 1.1) continue;
				Int best = -1;
				double bestD = 1.0e30;
				for (size_t t = 0; t < m_towns.size(); ++t) {
					// d = distance - reach beats bestD only while distance < bestD + reach
					const double reach = m_towns[t].radius * 0.8, lim = bestD + reach;
					if (lim <= 0.0) continue;
					const double dx = ax - m_towns[t].ax, dy = ay - m_towns[t].ay, d2 = dx * dx + dy * dy;
					if (d2 >= lim * lim) continue;
					bestD = sqrt(d2) - reach;
					best = (Int)t;
				}
				m_landOwner[(size_t)(r * cols + c)] = best;
			}
		}
	}
	const std::vector<Int> &owner = m_landOwner;
	auto landColour = [&](Int t) -> UnsignedInt {
		if (t < 0) return 0u;
		const Town &town = m_towns[(size_t)t];
		// neighbours a shade apart, so each town's land shows
		static const UnsignedInt kPlayer[3] = { 0x902860C8u, 0x903474DCu, 0x90204FAAu };
		static const UnsignedInt kEnemy[3] = { 0x90A02828u, 0x90B83A30u, 0x90842020u };
		if (town.holder >= 0) return 0x90C8A020u;
		return town.owner == OWNER_PLAYER ? kPlayer[t % 3] : kEnemy[t % 3];
	};
	for (Int r = 0; r < rows; ++r) {
		Int c = 0;
		while (c < cols) {
			const Int t = owner[(size_t)(r * cols + c)];
			Int e = c + 1;
			while (e < cols && owner[(size_t)(r * cols + e)] == t) ++e;
			if (t >= 0) {
				// the region's ground under the colour (a little lighter than outside); over the picture a thinner colour
				if (!picture) TheDisplay->drawFillRect(c * cell, r * cell, (e - c) * cell, cell, withAlpha(0xFF2E3B2Cu, G));
				const UnsignedInt colour = landColour(t);
				TheDisplay->drawFillRect(c * cell, r * cell, (e - c) * cell, cell,
					withAlpha(picture ? (colour & 0x00FFFFFFu) | 0x44000000u : colour, A));
			} else if (picture) {
				TheDisplay->drawFillRect(c * cell, r * cell, (e - c) * cell, cell, withAlpha(0xA0101410u, G));	// outside: dimmed
			}
			c = e;
		}
	}
	for (Int r = 0; r < rows; ++r) {
		for (Int c = 0; c < cols; ++c) {
			const Int t = owner[(size_t)(r * cols + c)];
			const Int right = c + 1 < cols ? owner[(size_t)(r * cols + c + 1)] : t;
			const Int down = r + 1 < rows ? owner[(size_t)((r + 1) * cols + c)] : t;
			if (right != t) {
				const Bool sides = t < 0 || right < 0 || m_towns[(size_t)t].owner != m_towns[(size_t)right].owner;
				TheDisplay->drawLine((c + 1) * cell, r * cell, (c + 1) * cell, (r + 1) * cell, sides ? 2.0f : 1.0f,
					withAlpha(sides ? 0xFF101010u : 0xA0181818u, A));
			}
			if (down != t) {
				const Bool sides = t < 0 || down < 0 || m_towns[(size_t)t].owner != m_towns[(size_t)down].owner;
				TheDisplay->drawLine(c * cell, (r + 1) * cell, (c + 1) * cell, (r + 1) * cell, sides ? 2.0f : 1.0f,
					withAlpha(sides ? 0xFF101010u : 0xA0181818u, A));
			}
		}
	}

	// a kilometre grid, faint
	{
		const double km = 4000.0;
		double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
		screenToMap(0.0f, H, &x0, &y0);
		screenToMap(W, 0.0f, &x1, &y1);
		if ((x1 - x0) / km < 80.0) {
			for (double gx = floor(x0 / km) * km; gx <= x1; gx += km) {
				Real sx = 0.0f, sy = 0.0f;
				mapToScreen(gx, y0, &sx, &sy);
				TheDisplay->drawLine((Int)sx, 0, (Int)sx, (Int)H, 1.0f, withAlpha(0x18FFFFFFu, A));
			}
			for (double gy = floor(y0 / km) * km; gy <= y1; gy += km) {
				Real sx = 0.0f, sy = 0.0f;
				mapToScreen(x0, gy, &sx, &sy);
				TheDisplay->drawLine(0, (Int)sy, (Int)W, (Int)sy, 1.0f, withAlpha(0x18FFFFFFu, A));
			}
		}
	}

	// the roadblocks seen (zoomed in): small red crosses at the town's entrances
	if (s < 60.0f) {
		for (size_t i = 0; i < m_towns.size(); ++i) {
			const Town &t = m_towns[i];
			if (t.owner != OWNER_ENEMY) continue;
			for (size_t k = 0; k + 1 < t.blocks.size(); k += 2) {
				Real x = 0.0f, y = 0.0f;
				mapToScreen(t.blocks[k], t.blocks[k + 1], &x, &y);
				TheDisplay->drawLine((Int)x - 5, (Int)y - 5, (Int)x + 5, (Int)y + 5, 3.0f, withAlpha(0xFF200808u, A));
				TheDisplay->drawLine((Int)x - 5, (Int)y + 5, (Int)x + 5, (Int)y - 5, 3.0f, withAlpha(0xFF200808u, A));
				TheDisplay->drawLine((Int)x - 4, (Int)y - 4, (Int)x + 4, (Int)y + 4, 1.5f, withAlpha(0xFFFF4030u, A));
				TheDisplay->drawLine((Int)x - 4, (Int)y + 4, (Int)x + 4, (Int)y - 4, 1.5f, withAlpha(0xFFFF4030u, A));
			}
		}
	}

	// the counterattack due: a red arrow from its town to its target, and the enemy's army on it, marching in as
	// the warning runs out
	Int attackX = -10000, attackY = -10000;
	if (m_attack.target >= 0 && m_attack.from >= 0 && now < m_attack.arriveAt) {
		Real x0, y0, x1, y1;
		mapToScreen(m_towns[(size_t)m_attack.from].ax, m_towns[(size_t)m_attack.from].ay, &x0, &y0);
		mapToScreen(m_towns[(size_t)m_attack.target].ax, m_towns[(size_t)m_attack.target].ay, &x1, &y1);
		TheDisplay->drawLine((Int)x0, (Int)y0, (Int)x1, (Int)y1, 4.0f, withAlpha(0xE0FF3020u, A));
		const Real dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
		if (len > 1.0f) {
			const Real ux = dx / len, uy = dy / len;
			for (Int k = -1; k <= 1; k += 2) {
				const Real hx = x1 - ux * 18.0f + (Real)k * uy * 10.0f, hy = y1 - uy * 18.0f - (Real)k * ux * 10.0f;
				TheDisplay->drawLine((Int)x1, (Int)y1, (Int)hx, (Int)hy, 4.0f, withAlpha(0xE0FF3020u, A));
			}
			// the army: from its town to the target's edge over the warning
			const Real span = (Real)(m_attack.arriveAt > m_attack.warnAt ? m_attack.arriveAt - m_attack.warnAt : 1);
			Real f = (Real)(now - m_attack.warnAt) / span;
			f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
			const Real edge = m_towns[(size_t)m_attack.target].radius * 1.3f / s;		// pixels short of its middle
			const Real reach = len > edge ? len - edge : 0.0f;
			const Real ax = x0 + ux * reach * f, ay = y0 + uy * reach * f;
			TheDisplay->drawFillRect((Int)ax - 9, (Int)ay - 9, 18, 18, withAlpha(0xFF000000u, A));
			TheDisplay->drawFillRect((Int)ax - 7, (Int)ay - 7, 14, 14, withAlpha(0xFFE03020u, A));
			attackX = (Int)ax;
			attackY = (Int)ay;
		}
	}

	// THE ARMIES: the player's units - in the game and parked - gathered by the kilometre square they stand in
	struct Army { double x = 0.0, y = 0.0; Int n = 0, selected = 0, going = 0; double gx = 0.0, gy = 0.0; };
	std::map<long long, Army> armies;
	auto add = [&](double ax, double ay, Bool selected, Bool going, double gx, double gy) {
		Army &a = armies[armyKey(ax, ay)];
		a.x += ax; a.y += ay; ++a.n;
		if (selected) ++a.selected;
		if (going) { ++a.going; a.gx = gx; a.gy = gy; }
	};
	if (me != nullptr) {
		for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
			if (o->getControllingPlayer() != me || o->isKindOf(KINDOF_STRUCTURE) || o->isKindOf(KINDOF_PROJECTILE) ||
					o->getAIUpdateInterface() == nullptr || o->isEffectivelyDead() || o->isContained()) continue;
			double ax = 0.0, ay = 0.0;
			m_host->conquestToAbsolute(*o->getPosition(), &ax, &ay);
			AIUpdateInterface *ai = o->getAIUpdateInterface();
			double gx = 0.0, gy = 0.0;
			Bool going = ai->isMoving() && ai->getGoalPosition() != nullptr;
			if (going) m_host->conquestToAbsolute(*ai->getGoalPosition(), &gx, &gy);
			add(ax, ay, o->getDrawable() != nullptr && o->getDrawable()->isSelected(), going, gx, gy);
		}
		std::vector<GXParkedView> parked;
		m_host->conquestParked(me->getPlayerIndex(), parked);
		for (size_t i = 0; i < parked.size(); ++i) {
			if (parked[i].structure) continue;
			add(parked[i].ax, parked[i].ay, parked[i].selected, parked[i].hasGoal, parked[i].gx, parked[i].gy);
		}
	}
	growPool(m_mapArmies, armies.size(), 14);
	m_mapArmyHits.clear();
	size_t armyIndex = 0;
	struct ArmyLabel { Int x, y; size_t s; };
	std::vector<ArmyLabel> armyLabels;
	for (std::map<long long, Army>::iterator it = armies.begin(); it != armies.end(); ++it) {
		Army &a = it->second;
		a.x /= a.n; a.y /= a.n;
		Real x = 0.0f, y = 0.0f;
		mapToScreen(a.x, a.y, &x, &y);
		if (a.going > 0) {
			Real gx = 0.0f, gy = 0.0f;
			mapToScreen(a.gx, a.gy, &gx, &gy);
			TheDisplay->drawLine((Int)x, (Int)y, (Int)gx, (Int)gy, 2.0f, withAlpha(0xC080C0FFu, A));
			TheDisplay->drawFillRect((Int)gx - 3, (Int)gy - 3, 6, 6, withAlpha(0xFF80C0FFu, A));
		}
		const Int r = 7;
		m_mapArmyHits.push_back({ (Int)x, (Int)y, it->first });
		TheDisplay->drawFillRect((Int)x - r - 2, (Int)y - r - 2, 2 * r + 4, 2 * r + 4, withAlpha(a.selected > 0 ? 0xFFFFE040u : 0xFF000000u, A));
		TheDisplay->drawFillRect((Int)x - r, (Int)y - r, 2 * r, 2 * r, withAlpha(0xFF3C82FFu, A));
		if (armyIndex < m_mapArmies.size()) {
			UnicodeString n;
			n.format(L"%d", a.n);
			m_mapArmies[armyIndex]->setText(n);
			armyLabels.push_back({ (Int)x + r + 4, (Int)y - 8, armyIndex });
			++armyIndex;
		}
	}

	// THE ENEMY'S ARMIES on the move (its commander's): red, by the kilometre square, an arrow to where they go. Seen
	// within 4 km of the player's places and armies - everywhere with a radio mast of his
	Player *enemyPlayer = enemy();
	std::vector<ArmyLabel> foeLabels;
	if (enemyPlayer != nullptr && me != nullptr) {
		std::vector<GXParkedView> theirs;
		m_host->conquestParked(enemyPlayer->getPlayerIndex(), theirs);
		std::vector<std::pair<double, double> > eyes;
		for (size_t i = 0; i < m_towns.size(); ++i) if (m_towns[i].owner == OWNER_PLAYER) eyes.push_back(std::make_pair(m_towns[i].ax, m_towns[i].ay));
		for (std::map<long long, Army>::iterator it = armies.begin(); it != armies.end(); ++it) eyes.push_back(std::make_pair(it->second.x, it->second.y));
		const Bool all = intel();
		std::map<long long, Army> foes;
		for (size_t k = 0; k < theirs.size(); ++k) {
			const GXParkedView &u = theirs[k];
			if (u.structure || !u.hasGoal) continue;		// (a garrison sits in its town: the town tells of it)
			Bool seen = all;
			for (size_t q = 0; q < eyes.size() && !seen; ++q) {
				const double dx = eyes[q].first - u.ax, dy = eyes[q].second - u.ay;
				seen = dx * dx + dy * dy < 16000.0 * 16000.0;
			}
			if (!seen) continue;
			Army &a = foes[armyKey(u.ax, u.ay)];
			a.x += u.ax; a.y += u.ay; ++a.n;
			++a.going; a.gx = u.gx; a.gy = u.gy;
		}
		growPool(m_mapFoes, foes.size(), 14);
		size_t foeIndex = 0;
		for (std::map<long long, Army>::iterator it = foes.begin(); it != foes.end(); ++it) {
			Army &a = it->second;
			a.x /= a.n; a.y /= a.n;
			Real x = 0.0f, y = 0.0f, gx = 0.0f, gy = 0.0f;
			mapToScreen(a.x, a.y, &x, &y);
			mapToScreen(a.gx, a.gy, &gx, &gy);
			TheDisplay->drawLine((Int)x, (Int)y, (Int)gx, (Int)gy, 2.0f, withAlpha(0xC0FF4030u, A));
			const Int r = 7;
			const UnsignedInt pulse = (now / 4) % 2 == 0 ? 0xFFFFFFFFu : 0xFF000000u;
			TheDisplay->drawFillRect((Int)x - r - 2, (Int)y - r - 2, 2 * r + 4, 2 * r + 4, withAlpha(pulse, A));
			TheDisplay->drawFillRect((Int)x - r, (Int)y - r, 2 * r, 2 * r, withAlpha(0xFFE02818u, A));
			if (foeIndex < m_mapFoes.size()) {
				UnicodeString n;
				n.format(L"%d", a.n);
				m_mapFoes[foeIndex]->setText(n);
				foeLabels.push_back({ (Int)x + r + 4, (Int)y - 8, foeIndex });
				++foeIndex;
			}
		}
	}

	// THE TOWNS: a square by their size, their owner's colour (yellow: changing hands), the one under the mouse ringed
	growPool(m_mapNames, m_towns.size(), 15);
	growPool(m_mapInfo, m_towns.size(), 12);
	struct TownLabel { Int x, y; size_t i; };
	std::vector<TownLabel> townLabels;
	for (size_t i = 0; i < m_towns.size(); ++i) {
		const Town &t = m_towns[i];
		Real x = 0.0f, y = 0.0f;
		mapToScreen(t.ax, t.ay, &x, &y);
		if (x < -100.0f || y < -100.0f || x > W + 100.0f || y > H + 100.0f) continue;
		Int r = 5 + (Int)(sqrtf((Real)t.people) / 14.0f);
		r = r > 16 ? 16 : r;
		const UnsignedInt fill = t.holder >= 0 ? 0xFFFFD030u : t.owner == OWNER_PLAYER ? 0xFF4C8CFFu : 0xFFE03C30u;
		// cut off from its owner's supply lines: a yellow frame, blinking
		if (t.cutOff && (now / 8) % 2 == 0) {
			const Int c = (t.site != SITE_NONE ? 9 : r) + 6;
			TheDisplay->drawOpenRect((Int)x - c, (Int)y - c, 2 * c, 2 * c, 2.0f, withAlpha(0xFFFFE040u, A));
		}
		if (t.site != SITE_NONE) {
			// a site: a diamond in its owner's colour, its kind's mark in it
			const Int d = 9;
			if ((Int)i == m_mapHover) TheDisplay->drawFillRect((Int)x - d - 3, (Int)y - d - 3, 2 * d + 6, 2 * d + 6, withAlpha(0x60FFFFFFu, A));
			// filled row by row (no triangles in the 2D batch): the black outline whole first, the colour over it
			for (Int k = 0; k <= d + 1; ++k) {
				TheDisplay->drawFillRect((Int)x - k, (Int)y - d - 1 + k, 2 * k, 1, withAlpha(0xFF000000u, A));
				TheDisplay->drawFillRect((Int)x - k, (Int)y + d + 1 - k, 2 * k, 1, withAlpha(0xFF000000u, A));
			}
			for (Int k = 1; k <= d; ++k) {
				TheDisplay->drawFillRect((Int)x - k, (Int)y - d + k, 2 * k, 1, withAlpha(fill, A));
				TheDisplay->drawFillRect((Int)x - k, (Int)y + d - k, 2 * k, 1, withAlpha(fill, A));
			}
			static const UnsignedInt kMark[SITE_KINDS] = { 0, 0xFFFFF040u, 0xFFFFFFFFu, 0xFF40FF40u, 0xFFC08040u, 0xFFFF4060u,
				0xFF60E0FFu, 0xFF202020u };
			TheDisplay->drawFillRect((Int)x - 3, (Int)y - 3, 6, 6, withAlpha(kMark[t.site], A));
			if (i < m_mapNames.size()) townLabels.push_back({ (Int)x, (Int)y + d + 3, i });
			continue;
		}
		if ((Int)i == m_mapHover) TheDisplay->drawFillRect((Int)x - r - 5, (Int)y - r - 5, 2 * r + 10, 2 * r + 10, withAlpha(0xFFFFFFFFu, A));
		// a BOSS town still the enemy's: a double gold frame round its square
		if (t.boss >= 0 && t.owner == OWNER_ENEMY) {
			TheDisplay->drawOpenRect((Int)x - r - 6, (Int)y - r - 6, 2 * r + 12, 2 * r + 12, 2.0f, withAlpha(0xFFFFB020u, A));
			TheDisplay->drawOpenRect((Int)x - r - 10, (Int)y - r - 10, 2 * r + 20, 2 * r + 20, 1.0f, withAlpha(0xFFFFB020u, A));
		}
		TheDisplay->drawFillRect((Int)x - r - 2, (Int)y - r - 2, 2 * r + 4, 2 * r + 4, withAlpha(0xFF000000u, A));
		TheDisplay->drawFillRect((Int)x - r, (Int)y - r, 2 * r, 2 * r, withAlpha(fill, A));
		if (i == 0) TheDisplay->drawFillRect((Int)x - 2, (Int)y - 2, 4, 4, withAlpha(0xFFFFFFFFu, A));	// the start
		if (i < m_mapNames.size()) townLabels.push_back({ (Int)x, (Int)y + r + 3, i });
	}
	// THE BASE away (its buildings in the pocket, still working): a little house per kilometre square - a click picks
	// its producing buildings in turn (their command bar builds; what they make comes out here, on the map)
	m_mapBaseHits.clear();
	if (me != nullptr) {
		std::vector<GXPocketView> pocket;
		m_host->conquestPocket(me->getPlayerIndex(), pocket);
		std::map<long long, std::pair<double, double> > bases;
		std::map<long long, Int> counts;
		for (size_t k = 0; k < pocket.size(); ++k) {
			const long long key = armyKey(pocket[k].ax, pocket[k].ay);
			std::pair<double, double> &b = bases[key];
			b.first += pocket[k].ax; b.second += pocket[k].ay;
			++counts[key];
		}
		for (std::map<long long, std::pair<double, double> >::iterator it = bases.begin(); it != bases.end(); ++it) {
			const Int n = counts[it->first];
			Real x = 0.0f, y = 0.0f;
			mapToScreen(it->second.first / n, it->second.second / n, &x, &y);
			y -= 22.0f;		// above the town's square
			m_mapBaseHits.push_back({ (Int)x, (Int)y, it->first });
			const UnsignedInt pulse = (now / 3) % 20 < 10 ? 0xFFFFFFFFu : 0xFFB8D8FFu;
			TheDisplay->drawFillRect((Int)x - 10, (Int)y - 6, 20, 15, withAlpha(0xFF000000u, A));
			TheDisplay->drawFillRect((Int)x - 8, (Int)y - 4, 16, 11, withAlpha(0xFF3C82FFu, A));
			TheDisplay->drawLine((Int)x - 11, (Int)y - 5, (Int)x, (Int)y - 14, 3.0f, withAlpha(pulse, A));		// the roof
			TheDisplay->drawLine((Int)x, (Int)y - 14, (Int)x + 11, (Int)y - 5, 3.0f, withAlpha(pulse, A));
			TheDisplay->drawFillRect((Int)x - 2, (Int)y + 1, 4, 6, withAlpha(0xFFFFFFFFu, A));						// the door
		}
	}
	// where the camera is going after a click: a pulsing frame until the ground there is in
	if (m_mapHold) {
		Real x = 0.0f, y = 0.0f;
		mapToScreen(m_mapHoldX, m_mapHoldY, &x, &y);
		const Int pulse = 14 + (Int)((now / 2) % 12);
		TheDisplay->drawOpenRect((Int)x - pulse, (Int)y - pulse, 2 * pulse, 2 * pulse, 3.0f, withAlpha(0xFFFFFFFFu, A));
		TheDisplay->drawOpenRect((Int)x - pulse - 3, (Int)y - pulse - 3, 2 * pulse + 6, 2 * pulse + 6, 1.0f, withAlpha(0xFF000000u, A));
	}
	TheDisplay->endBatch();

	// the texts (after the batch: each its own texture)
	for (size_t k = 0; k < townLabels.size(); ++k) {
		const Town &t = m_towns[townLabels[k].i];
		// a site's name only zoomed in or under the mouse (two dozen more names would bury the towns')
		if (t.site != SITE_NONE && !(s < 60.0f || (Int)townLabels[k].i == m_mapHover)) continue;
		DisplayString *name = m_mapNames[townLabels[k].i];
		const Bool bossHere = t.boss >= 0 && t.owner == OWNER_ENEMY;
		if (bossHere) {
			UnicodeString bossName;
			bossName.format(L"%ls - BOSS", t.name.c_str());
			name->setText(bossName);
		}
		else name->setText(UnicodeString(t.name.c_str()));
		const UnsignedInt colour = t.holder >= 0 ? 0xFFFFE060u : t.owner == OWNER_PLAYER ? 0xFFB8D4FFu : bossHere ? 0xFFFFB020u : 0xFFFFC0B8u;
		name->draw(townLabels[k].x - name->getWidth() / 2, townLabels[k].y, withAlpha(colour, A), withAlpha(0xFF000000u, A));
		// what is known of it: the enemy seen in it, or what it pays
		UnicodeString info;
		if (t.holder >= 0) info.format(L"changing hands: %d s", (Int)((20 * kSecond - (now - t.holdSince)) / kSecond) + 1);
		else if (t.site != SITE_NONE) info.format(L"%ls  -  %ls%ls", siteName(t.site), t.owner == OWNER_PLAYER ? L"yours" : kArmyName[t.faction],
			t.owner != OWNER_PLAYER && t.seenUnits >= 0 ? L" (scouted)" : L"");
		else if (t.owner == OWNER_PLAYER && t.cutOff) info.format(L"%d people  CUT OFF: +$%d/min", t.people, (50 + t.people / 20) / 2);
		else if (t.owner == OWNER_PLAYER) info.format(L"%d people  +$%d/min", t.people, 50 + t.people / 20);
		else if (bossHere && t.seenUnits >= 0) info.format(L"%ls: %d units, %d buildings - his builder for you", bossTitle(t.boss), t.seenUnits,
			t.seenBuildings);
		else if (bossHere) info.format(L"%ls - fortified; take it: his builder is yours", bossTitle(t.boss));
		else if (t.seenUnits >= 0) info.format(L"%ls: %d units, %d buildings", kArmyName[t.faction], t.seenUnits, t.seenBuildings);
		else info.format(L"%d people  %ls  ?", t.people, kArmyName[t.faction]);
		// the second line only zoomed in, or for the town under the mouse (else they pile up)
		if (townLabels[k].i < m_mapInfo.size() && (s < 40.0f || (Int)townLabels[k].i == m_mapHover)) {
			DisplayString *line = m_mapInfo[townLabels[k].i];
			line->setText(info);
			line->draw(townLabels[k].x - line->getWidth() / 2, townLabels[k].y + 17, withAlpha(0xFFD8D8D8u, A), withAlpha(0xFF000000u, A));
		}
	}
	if (attackX > -10000) {		// the enemy army's size and the seconds left
		if (m_mapAttack == nullptr) m_mapAttack = newString(14);
		if (m_mapAttack != nullptr) {
			UnicodeString n;
			n.format(L"%d  -  %d s", m_attack.size, (Int)((m_attack.arriveAt - now) / kSecond) + 1);
			m_mapAttack->setText(n);
			m_mapAttack->draw(attackX + 12, attackY - 8, withAlpha(0xFFFF9080u, A), withAlpha(0xFF000000u, A));
		}
	}
	for (size_t k = 0; k < armyLabels.size(); ++k) {
		m_mapArmies[armyLabels[k].s]->draw(armyLabels[k].x, armyLabels[k].y, withAlpha(0xFFFFFFFFu, A), withAlpha(0xFF000000u, A));
	}
	for (size_t k = 0; k < foeLabels.size(); ++k) {
		m_mapFoes[foeLabels[k].s]->draw(foeLabels[k].x, foeLabels[k].y, withAlpha(0xFFFF8070u, A), withAlpha(0xFF000000u, A));
	}
	if (m_mapTitle == nullptr) m_mapTitle = newString(18);
	if (m_mapHelp == nullptr) m_mapHelp = newString(13);
	if (m_mapTitle != nullptr) {
		Int mine = 0, towns = 0, sitesMine = 0, sites = 0;
		for (size_t i = 0; i < m_towns.size(); ++i) {
			const Bool site = m_towns[i].site != SITE_NONE;
			(site ? sites : towns) += 1;
			if (m_towns[i].owner == OWNER_PLAYER) (site ? sitesMine : mine) += 1;
		}
		UnicodeString title;
		if (sites > 0) title.format(L"THE DISTRICT  -  towns %d / %d, sites %d / %d yours  -  $%d a minute", mine, towns, sitesMine, sites, m_income);
		else title.format(L"THE DISTRICT  -  %d of %d towns yours  -  $%d a minute", mine, towns, m_income);
		m_mapTitle->setText(title);
		m_mapTitle->draw((Int)(W * 0.5f) - m_mapTitle->getWidth() / 2, 12, withAlpha(0xFFFFFFFFu, A), withAlpha(0xFF000000u, A));
	}
	if (m_mapHelp != nullptr) {
		if (m_mapHold) m_mapHelp->setText(UnicodeString(L"the camera is going there - its ground is coming..."));
		else m_mapHelp->setText(UnicodeString(L"click: go there    click an army: pick it    right click: send the picked units    drag: move    wheel: zoom    M: map on / off"));
		m_mapHelp->draw((Int)(W * 0.5f) - m_mapHelp->getWidth() / 2, (Int)H - 195, withAlpha(0xFFE0E0E0u, A), withAlpha(0xFF000000u, A));
	}
}

#endif	// RTS_ZEROHOUR
