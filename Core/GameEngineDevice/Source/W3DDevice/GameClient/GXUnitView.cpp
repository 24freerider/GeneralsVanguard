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
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameFont.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/Mouse.h"
#include "GameClient/View.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"		// NO_MAX_SHOTS_LIMIT
#include "Common/GameEngine.h"

#include <chrono>
#include <cmath>
#include <cstdlib>

extern Bool gxWorldKeyHeld(Int key);										// GameClient.cpp
extern Bool (*gxWorldUnitInput)(const GameMessage *msg);	// GameClient.cpp

GXUnitView *GXUnitView::s_current = nullptr;

namespace
{
const Real kPi = 3.14159265f;
const Real kFovFirst = 70.0f * kPi / 180.0f, kFovFirstZoom = 24.0f * kPi / 180.0f;	// horizontal
const Real kFovThird = 60.0f * kPi / 180.0f, kFovThirdZoom = 32.0f * kPi / 180.0f;
const Real kPitchLo = -40.0f * kPi / 180.0f, kPitchHi = 35.0f * kPi / 180.0f;
const Real kTurnRate = 160.0f * kPi / 180.0f;		// a second, the cursor at the screen's very edge
const Real kPitchRate = 70.0f * kPi / 180.0f;
const Real kKeyTurnRate = 110.0f * kPi / 180.0f;	// Q / E
const Real kDeadX = 0.30f, kDeadY = 0.40f;				// of the half screen: the cursor aims there, the view stands

// ZHE_UNITVIEW=1 (a test aid, nobody at the keys): at 15 s the player's first unit in third person, W held 18..24 s with
// the view turning (Q) 20..22 s, first person at 25 s, fire at the nearest enemy 27..31 s
const Bool s_test = getenv("ZHE_UNITVIEW") != nullptr && getenv("ZHE_UNITVIEW")[0] == '1';
Real s_testSecond = 0.0f;

Bool held(Int key)
{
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

void GXUnitView::setMode(Mode mode, Object *u)
{
	// the unit seen again (first person hid it)
	Object *was = unit();
	if (m_hidUnit && was != nullptr && was->getDrawable() != nullptr) was->getDrawable()->setDrawableHidden(FALSE);
	m_hidUnit = FALSE;
	if (mode == OFF || u == nullptr) {
		if (m_mode != OFF && was != nullptr && was->getAIUpdateInterface() != nullptr && (m_moving || m_firing))
			was->getAIUpdateInterface()->aiIdle(CMD_FROM_PLAYER);
		m_mode = OFF;
		m_unit = INVALID_ID;
		m_moving = m_firing = m_zoom = FALSE;
		gxCameraEye = nullptr;
		gxWorldUnitInput = &GXUnitView::input;		// (V still comes here)
		return;
	}
	if (m_mode == OFF || u->getID() != m_unit) {
		m_yaw = u->getOrientation();
		m_pitch = -8.0f * kPi / 180.0f;
		m_distance = 1.0f;
		m_fov = 0.0f;
	}
	m_mode = mode;
	m_unit = u->getID();
	m_fireTarget = INVALID_ID;
	if (mode == FIRST && u->getDrawable() != nullptr && !u->getDrawable()->isDrawableEffectivelyHidden()) {
		u->getDrawable()->setDrawableHidden(TRUE);		// its own body is not in its own eyes
		m_hidUnit = TRUE;
	}
	if (mode == FIRST) m_pitch = 0.0f;
	gxCameraEye = &GXUnitView::eye;
}

void GXUnitView::end()
{
	setMode(OFF, nullptr);
	if (m_help != nullptr && TheDisplayStringManager != nullptr) TheDisplayStringManager->freeDisplayString(m_help);
	m_help = nullptr;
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
		return key == KEY_W || key == KEY_A || key == KEY_S || key == KEY_D || key == KEY_Q || key == KEY_E;
	}
	if (self->m_mode == OFF) return FALSE;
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
			if (self->m_mode == THIRD) {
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
/** The view turns by the cursor at the screen's edge (and Q / E): per draw, by the time since the last one. */
void GXUnitView::steer(Real dt)
{
	if (TheMouse == nullptr || TheDisplay == nullptr) return;
	const Real w = (Real)TheDisplay->getWidth(), h = (Real)TheDisplay->getHeight();
	const MouseIO *m = TheMouse->getMouseStatus();
	if (m != nullptr && w > 1.0f && h > 1.0f && TheGameEngine != nullptr && TheGameEngine->isActive()) {
		const Real nx = ((Real)m->pos.x - w * 0.5f) / (w * 0.5f), ny = ((Real)m->pos.y - h * 0.5f) / (h * 0.5f);
		const Real slow = m_zoom ? 0.35f : 1.0f;		// aiming through the zoom: finer
		m_yaw -= edgeRate(nx, kDeadX) * kTurnRate * slow * dt;
		m_pitch -= edgeRate(ny, kDeadY) * kPitchRate * slow * dt;
	}
	if (held(KEY_Q)) m_yaw += kKeyTurnRate * dt;
	if (held(KEY_E)) m_yaw -= kKeyTurnRate * dt;
	m_pitch = m_pitch < kPitchLo ? kPitchLo : m_pitch > kPitchHi ? kPitchHi : m_pitch;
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
	const Real cp = cosf(self->m_pitch);
	Coord3D f;
	f.x = cosf(self->m_yaw) * cp;
	f.y = sinf(self->m_yaw) * cp;
	f.z = sinf(self->m_pitch);
	const Bool first = self->m_mode == FIRST;
	// the field of view eases to the mode's (the zoom in and out)
	const Real want = first ? (self->m_zoom ? kFovFirstZoom : kFovFirst) : (self->m_zoom ? kFovThirdZoom : kFovThird);
	if (self->m_fov <= 0.0f) self->m_fov = want;
	self->m_fov += (want - self->m_fov) * (1.0f - expf(-12.0f * dt));
	if (first) {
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
			for (Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject()) {
				if (o->getControllingPlayer() == me && !o->isKindOf(KINDOF_STRUCTURE) && o->getAIUpdateInterface() != nullptr &&
						!o->isKindOf(KINDOF_PROJECTILE) && !o->isEffectivelyDead()) {
					setMode(THIRD, o);
					fprintf(stderr, "[WORLD] unit view: test - third person on %s\n", o->getTemplate()->getName().str());
					break;
				}
			}
		}
		if (since == 25 * LOGICFRAMES_PER_SECOND && m_mode == THIRD) setMode(FIRST, unit());
		m_firing = s_testSecond >= 27.0f && s_testSecond < 31.0f && m_mode != OFF;
		if (m_mode != OFF && since % LOGICFRAMES_PER_SECOND == 0 && unit() != nullptr)
			fprintf(stderr, "[WORLD] unit view: test %.0f s - mode %d, at %.0f,%.0f, yaw %.0f, moving %d, firing %d\n", s_testSecond,
				(Int)m_mode, unit()->getPosition()->x, unit()->getPosition()->y, m_yaw * 180.0f / kPi, (Int)m_moving, (Int)m_firing);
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
	if (m_firing && TheTacticalView != nullptr && TheMouse != nullptr) {
		// what is under the sight: a unit or a building - attacked; else the ground there (fired at, as a forced attack)
		if (frame - m_lastFireOrder >= 5) {
			m_lastFireOrder = frame;
			const ICoord2D at = TheMouse->getMouseStatus()->pos;
			Drawable *d = TheTacticalView->pickDrawable(&at, TRUE, (PickType)(PICK_TYPE_SELECTABLE | PICK_TYPE_FORCEATTACKABLE));
			Object *target = d != nullptr ? d->getObject() : nullptr;
			if (target != nullptr && target != u && !target->isEffectivelyDead()) {
				if (target->getID() != m_fireTarget) {
					ai->aiAttackObject(target, NO_MAX_SHOTS_LIMIT, CMD_FROM_PLAYER);
					m_fireTarget = target->getID();
				}
			} else {
				Coord3D ground;
				if (TheTacticalView->screenToTerrain(&at, &ground)) {
					const Real dx = ground.x - m_firePoint.x, dy = ground.y - m_firePoint.y;
					if (m_fireTarget != INVALID_ID || dx * dx + dy * dy > 15.0f * 15.0f) {
						ai->aiAttackPosition(&ground, NO_MAX_SHOTS_LIMIT, CMD_FROM_PLAYER);
						m_firePoint = ground;
						m_fireTarget = INVALID_ID;
					}
				}
			}
		}
		m_moving = FALSE;		// it stands and fires (the game's units aim standing)
		m_moveKeys = -1;
		return;
	}
	if (m_fireTarget != INVALID_ID || m_moveKeys == -1) {
		// the button let go: the attack called off
		ai->aiIdle(CMD_FROM_PLAYER);
		m_fireTarget = INVALID_ID;
		m_firePoint.x = m_firePoint.y = 1.0e9f;
		m_moveKeys = 0;
	}
	// WASD along the view: W ahead, S back, A / D to the side
	const Int keys = (held(KEY_W) ? 1 : 0) | (held(KEY_S) ? 2 : 0) | (held(KEY_A) ? 4 : 0) | (held(KEY_D) ? 8 : 0);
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
	if (m_mode == OFF || TheDisplay == nullptr || TheMouse == nullptr) return;
	// the sight at the cursor: four short bars round a gap, red over a unit it would attack
	const ICoord2D at = TheMouse->getMouseStatus()->pos;
	const UnsignedInt c = m_firing ? 0xFFFF5040u : 0xE0FFFFFFu, shade = 0x90000000u;
	const Int g = m_zoom ? 4 : 6, l = m_zoom ? 10 : 8;
	for (Int pass = 0; pass < 2; ++pass) {
		const Int o = pass == 0 ? 1 : 0;
		const UnsignedInt col = pass == 0 ? shade : c;
		TheDisplay->drawFillRect(at.x - g - l + o, at.y - 1 + o, l, 2, col);
		TheDisplay->drawFillRect(at.x + g + o, at.y - 1 + o, l, 2, col);
		TheDisplay->drawFillRect(at.x - 1 + o, at.y - g - l + o, 2, l, col);
		TheDisplay->drawFillRect(at.x - 1 + o, at.y + g + o, 2, l, col);
	}
	if (m_help == nullptr && TheDisplayStringManager != nullptr && TheFontLibrary != nullptr) {
		m_help = TheDisplayStringManager->newDisplayString();
		if (m_help != nullptr) m_help->setFont(TheFontLibrary->getFont(AsciiString("Arial"), 13, TRUE));
	}
	if (m_help != nullptr) {
		m_help->setText(UnicodeString(m_mode == FIRST
			? L"FIRST PERSON   WASD move   cursor aims, to the edge turns (Q/E)   left button fire   right button zoom   V: back to RTS"
			: L"THIRD PERSON   WASD move   cursor aims, to the edge turns (Q/E)   left button fire   right button zoom   wheel distance   V: first person"));
		m_help->draw(TheDisplay->getWidth() / 2 - m_help->getWidth() / 2, 128, 0xFFFFE080u, 0xFF000000u);
	}
}

#endif // RTS_ZEROHOUR
