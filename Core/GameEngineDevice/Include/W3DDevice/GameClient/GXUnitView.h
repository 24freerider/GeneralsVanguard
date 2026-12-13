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
class FXList;

class GXUnitView
{
public:
	enum Mode { OFF, THIRD, FIRST };

	void update();				///< every logic frame (GXWorldStream::update): the orders
	void drawHud();				///< every draw (drawOverlay): the sight, the line of help
	void end();						///< the world closes: the RTS camera back
	Bool active() const { return m_mode != OFF; }
	/// the unit played as (nullptr: the RTS camera) - the streamed world's centre while it is played (28/11/2026)
	Object *viewed() const { return m_mode != OFF ? unit() : nullptr; }
	void play(Bool first, Object *unit) { setMode(first ? FIRST : THIRD, unit); }		///< as V does (a skirmish's START AS; 12/12/2026)

	static Bool input(const GameMessage *msg);	///< gxWorldUnitInput (GameClient.cpp): TRUE takes the message
	static Bool eye(Coord3D *eye, Coord3D *dir, Real *fov);	///< gxCameraEye (View.h)
	static Bool ear(Coord3D *ear, Coord3D *forward);				///< gxAudioEar (View.h): the microphone, as the view last drew
	static Bool hideBar(const Object *obj);									///< gxHideHealthBarOf (View.h): the unit played as
	static Bool fireFX(const Object *source, const FXList *fx, Real speed, const Coord3D *target, Real radius);	///< g_gxFireFX (Weapon.h)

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
	Bool m_attackPose = FALSE;						///< the unit is set attacking and aiming (its weapon held up) while it fires
	// the weapon's look (first person): its recoil, the sight's spread, the hit marker, the shot's flash
	Real m_kick = 0.0f;										///< the recoil's lift of the view (radians), easing back
	Real m_spread = 0.0f;									///< the sight's gap (pixels), wider moving and firing
	double m_shotAt = -10.0, m_hitAt = -10.0;	///< when the last shot went, when the last one hit (seconds)
	ObjectID m_hitTarget = INVALID_ID;		///< what the last shot went at (its health then), watched a moment for a hit
	Real m_hitHealth = 0.0f;
	double m_hitWatchUntil = 0.0;
	Bool m_barHidden = FALSE;							///< the control bar put away for the first person's mouselook
	Real m_bob = 0.0f;										///< the walk's sway of the weapon (its phase)
	Bool m_podsHeld = FALSE;		///< F was held (the rocket pods' weapon locked) last frame
	DisplayString *m_ammo = nullptr;
	DisplayString *m_ammoSlot[3] = { nullptr, nullptr, nullptr };	///< an aircraft's: each weapon's rounds and reload (29/11/2026)
	DisplayString *m_hpName = nullptr, *m_hpValue = nullptr;	///< the health's line: the unit's name, its hit points
	DisplayString *m_level = nullptr;			///< its level and experience under the health (GXUnitLevels; 4/12/2026)
	Bool m_triggerWas = FALSE;					///< the left button was down last update (a new click)
	Bool m_shotQueued = FALSE;					///< an aircraft's click not fired yet (its missile waits for the weapon)
	UnsignedInt m_lastMissileFrame = 0;	///< an aircraft's last missile (held: one each kMissileHoldSeconds)
	Bool barrelView(const Object *u) const;
	void onShot(Object *u, Object *target);	///< a shot went: the recoil, the spread, a hit watched for	///< a vehicle's first person: from behind its turret, its gun in view
	Coord3D m_eyePos = { 0.0f, 0.0f, 0.0f }, m_eyeDir = { 1.0f, 0.0f, 0.0f };	///< the sight's ray, as last drawn
	Bool m_eyeValid = FALSE;
	Real m_muzzleNX = 0.0f, m_muzzleNY = 0.0f;	///< the first person's gun picture's muzzle on screen (-1..1, y up), as last drawn
	Bool m_muzzleValid = FALSE;
	ObjectID m_lockTarget = INVALID_ID;		///< an aircraft's lock: what it is on, and how far (1: locked)
	Real m_lockProgress = 0.0f;
	Bool scopeView(const Object *u) const;
	Real m_scopeFov = 0.0f;								///< the scope's field of view as the wheel set it (0: its default)	///< a sniper: the right button looks through his scope
	Bool m_turretAimed = FALSE;						///< its turret was turned to the sight (let go with the button)
	Real m_flyHeight = 0.0f;							///< an aircraft's height, Space / C (0: its own)
	Bool m_handDriven = FALSE;
	Bool m_handMoving = FALSE;							///< ... and moving (its setting off idles its AI)							///< a dozer moved by hand (no pathfinder) since the last frame
	Int m_helpDozer = 0;									///< which help line m_help holds (0: none yet)
	Real m_speedScale = 1.0f;							///< an aircraft's speed, Shift + wheel: times its own (0.5..4; 28/11/2026)
	// SLOW MOTION (6/12/2026, the owner: "Shift + lock on: slow motion"): an aircraft's Shift + right button slows the game
	void slowMotion(Real dt, const Object *u);		///< every draw (eye): eased in and out in real time
	void slowMotionRelease();							///< the game's speed as it was (left the unit, the world closed)
	Real m_slow = 0.0f;									///< 0 full speed .. 1 fully slowed
	Bool m_slowOwned = FALSE;							///< the frame pacer's speed is this one's (saved below)
	Int m_slowPrevFps = 0, m_slowSetFps = 0;			///< the pacer's before; the one last set (another's change ends it)
	Bool m_slowPrevEnabled = FALSE;
	UnsignedInt m_reloadAt[3] = { 0, 0, 0 };	///< an aircraft's empty weapon slot is full again at this frame (0: none due)
	static Bool flies(const Object *u);		///< an aircraft, or anything on wings, thrust or hover
	static Bool isTank(const Object *u);	///< a ground vehicle with its weapon on a turret: WASD the hull, the mouse the turret
	static Bool aimsHigh(const Object *u);	///< its weapon's turret tilts: the view may look up at aircraft
	static Bool placing();								///< a building is being placed: the mouse and the cursor are the game's
	Bool m_turretHeld = FALSE;						///< a tank's turret AI is off, its turret turned by the mouse
	void releaseTurret(Object *u);				///< its turret AI on again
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
