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

// FILE: GXUnitView.h /////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 27/11/2026 World Exploration: PLAYING AS ONE UNIT - third person (behind it) and
// first person (its eyes), V to switch (RTS -> third -> first -> RTS) on the selected unit. WASD walks or drives it
// along the view, the cursor is the sight (left button fires at what is under it, right button held zooms), the view
// turns as the cursor goes towards the screen's edge (Q / E too), the wheel sets the third person's distance. The
// camera is View.h's gxCameraEye; the orders are the game's own (move, attack), as a click gives them.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Common/GameType.h"
#include "Lib/BaseType.h"

class GameMessage;
class Object;
class DisplayString;

class GXUnitView
{
public:
	enum Mode { OFF, THIRD, FIRST };

	void update();				///< every logic frame (GXWorldStream::update): the orders
	void drawHud();				///< every draw (drawOverlay): the sight, the line of help
	void end();						///< the world closes: the RTS camera back
	Bool active() const { return m_mode != OFF; }

	static Bool input(const GameMessage *msg);	///< gxWorldUnitInput (GameClient.cpp): TRUE takes the message
	static Bool eye(Coord3D *eye, Coord3D *dir, Real *fov);	///< gxCameraEye (View.h)

private:
	void setMode(Mode mode, Object *unit);
	Object *unit() const;
	void steer(Real dt);
	void say(const wchar_t *text);

	Mode m_mode = OFF;
	ObjectID m_unit = INVALID_ID;
	Real m_yaw = 0.0f, m_pitch = 0.0f;		///< the view's direction (radians; yaw from +x, pitch up)
	Real m_fov = 0.0f;										///< eased towards the mode's (zoom: narrower)
	Real m_distance = 1.0f;								///< the third person's distance, by the wheel
	Bool m_zoom = FALSE, m_firing = FALSE;
	// the weapon's look (first person): its recoil, the sight's spread, the hit marker, the shot's flash
	Real m_kick = 0.0f;										///< the recoil's lift of the view (radians), easing back
	Real m_spread = 0.0f;									///< the sight's gap (pixels), wider moving and firing
	double m_shotAt = -10.0, m_hitAt = -10.0;	///< when the last shot went, when the last one hit (seconds)
	ObjectID m_hitTarget = INVALID_ID;		///< what the last shot went at (its health then), watched a moment for a hit
	Real m_hitHealth = 0.0f;
	double m_hitWatchUntil = 0.0;
	Bool m_barHidden = FALSE;							///< the control bar put away for the first person's mouselook
	Real m_bob = 0.0f;										///< the walk's sway of the weapon (its phase)
	DisplayString *m_ammo = nullptr;
	Bool barrelView(const Object *u) const;
	void onShot(Object *u, Object *target);	///< a shot went: the recoil, the spread, a hit watched for	///< a vehicle's first person: from behind its turret, its gun in view
	Coord3D m_eyePos = { 0.0f, 0.0f, 0.0f }, m_eyeDir = { 1.0f, 0.0f, 0.0f };	///< the sight's ray, as last drawn
	Bool m_eyeValid = FALSE;
	ObjectID m_lockTarget = INVALID_ID;		///< an aircraft's lock: what it is on, and how far (1: locked)
	Real m_lockProgress = 0.0f;
	Bool scopeView(const Object *u) const;
	Real m_scopeFov = 0.0f;								///< the scope's field of view as the wheel set it (0: its default)	///< a sniper: the right button looks through his scope
	Bool m_turretAimed = FALSE;						///< its turret was turned to the sight (let go with the button)
	Real m_flyHeight = 0.0f;							///< an aircraft's height, Space / C (0: its own)
	Bool m_looking = FALSE;								///< mouselook: the cursor hidden, back in the middle every draw
	Bool m_lookPrimed = FALSE;						///< the cursor was put in the middle last draw (its offset now is the move)
	Bool lookWanted() const;
	void setLooking(Bool on);
	Bool m_moving = FALSE;
	Int m_moveKeys = 0;										///< the WASD held at the last order
	UnsignedInt m_lastMoveOrder = 0, m_lastFireOrder = 0;
	ObjectID m_fireTarget = INVALID_ID;
	Coord3D m_firePoint = { 0.0f, 0.0f, 0.0f };
	Bool m_hidUnit = FALSE;
	DisplayString *m_help = nullptr;

	static GXUnitView *s_current;
};
