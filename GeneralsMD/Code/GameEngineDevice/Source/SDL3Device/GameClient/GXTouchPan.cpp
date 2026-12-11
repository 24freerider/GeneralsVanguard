/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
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

// Android: one finger dragged across the map moves the camera, the ground following the finger.
//
// A layer IN FRONT of the gesture translator in SDL3GameEngine.cpp, which is left exactly as upstream has it (that file
// is in the SimID source digest). An SDL event filter holds back a lone finger until it is known what it does:
//   - it lifts quickly: the held events go on unchanged (a tap: select / command),
//   - it rests: after HOLD_MS they go on unchanged (then dragging draws the selection box, a long rest right-clicks),
//   - it moves on the open map: its events are swallowed and the camera follows it (GXTouchPanUpdate, main thread),
//   - a second finger lands: everything goes on unchanged (pinch zoom, two-finger tap = right click).
// Options.ini GXTouchOneFingerPan = no turns the layer off: every event goes straight through, the stock scheme.
// Render-side only: it moves the view, which the simulation never reads.

#ifdef __ANDROID__

#include "SDL3Device/GameClient/GXTouchPan.h"
#include "SDL3Device/GameClient/SDL3Mouse.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/InGameUI.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

namespace {

enum Phase {
	IDLE,       // no finger down
	HOLD,       // one finger down, its events held back
	CANDIDATE,  // it moved: the main thread decides whether that is over the map
	PAN,        // moving the camera; its events are swallowed
	PASS        // anything else, until every finger is up: events go straight through
};

const Uint64 HOLD_MS = 250;           // a finger resting this long is a press: hand it on
const float DEAD_ZONE_POINTS = 10.0f; // travel that makes a finger a drag

std::mutex s_lock;
std::atomic<int> s_enabled(-1);       // -1 until the main thread has read Options.ini
thread_local bool t_replaying = false;

Phase s_phase = IDLE;
int s_fingers = 0;
SDL_FingerID s_finger = 0;
SDL_WindowID s_window = 0;
std::vector<SDL_Event> s_held;
SDL_Event s_downEvent;
float s_downX = 0.0f, s_downY = 0.0f;       // normalised 0..1
float s_curX = 0.0f, s_curY = 0.0f;
float s_appliedX = 0.0f, s_appliedY = 0.0f; // where the camera last followed the finger
Uint64 s_downTicks = 0;

// Hands events on through the normal queue. The filter sees them again on this thread and lets them pass.
void replay(const std::vector<SDL_Event> &events)
{
	t_replaying = true;
	for (SDL_Event e : events)
		SDL_PushEvent(&e);
	t_replaying = false;
}

void releaseHeld()
{
	std::vector<SDL_Event> events;
	events.swap(s_held);
	replay(events);
}

bool windowPoints(SDL_WindowID id, float nx, float ny, float &x, float &y)
{
	SDL_Window *window = SDL_GetWindowFromID(id);
	int w = 0, h = 0;
	if (window == nullptr || !SDL_GetWindowSize(window, &w, &h) || w <= 0 || h <= 0)
		return false;
	x = nx * (float)w;
	y = ny * (float)h;
	return true;
}

// The game-resolution pixel under a normalised touch point (the gesture translator's own mapping).
bool gamePoint(float nx, float ny, ICoord2D &out)
{
	float x = 0.0f, y = 0.0f;
	if (!windowPoints(s_window, nx, ny, x, y))
		return false;
	int sx = (int)x, sy = (int)y;
	SDL3Mouse::windowToGame((int)x, (int)y, s_window, sx, sy);
	out.x = sx;
	out.y = sy;
	return true;
}

bool cameraFree()
{
	if (TheTacticalView == nullptr || TheInGameUI == nullptr || TheWindowManager == nullptr)
		return false;
	if (TheShell != nullptr && TheShell->isShellActive())
		return false;
	return TheInGameUI->getPendingPlaceType() == nullptr && !TheTacticalView->isDoingScriptedCamera();
}

// Over the open map? As InGameUI's mouse-over test: only see-through windows leave the map exposed.
bool overMap(float nx, float ny)
{
	ICoord2D p;
	if (!cameraFree() || !gamePoint(nx, ny, p))
		return false;
	for (GameWindow *w = TheWindowManager->getWindowUnderCursor(p.x, p.y); w != nullptr; w = w->winGetParent()) {
		if (!BitIsSet(w->winGetStatus(), WIN_STATUS_SEE_THRU))
			return false;
	}
	return true;
}

// Moves the camera so the ground under the last followed point goes under the finger. Both points are read through the
// same camera, so a frame whose view has not recalculated yet still adds up.
void follow()
{
	ICoord2D from, to;
	if (!gamePoint(s_appliedX, s_appliedY, from) || !gamePoint(s_curX, s_curY, to))
		return;
	s_appliedX = s_curX;
	s_appliedY = s_curY;
	if (from.x == to.x && from.y == to.y)
		return;
	Coord3D a, b;
	if (!TheTacticalView->screenToTerrain(&from, &a) || !TheTacticalView->screenToTerrain(&to, &b))
		return;
	Coord3D pos = TheTacticalView->getPosition();
	pos.x += a.x - b.x;
	pos.y += a.y - b.y;
	pos.z = 0.0f; // on the ground, so lookAt keeps x/y as given
	TheTacticalView->lookAt(&pos);
}

bool SDLCALL filter(void *, SDL_Event *event)
{
	if (t_replaying || s_enabled.load() != 1)
		return true;
	if (event->type != SDL_EVENT_FINGER_DOWN && event->type != SDL_EVENT_FINGER_MOTION &&
	    event->type != SDL_EVENT_FINGER_UP && event->type != SDL_EVENT_FINGER_CANCELED)
		return true;

	std::lock_guard<std::mutex> guard(s_lock);
	const SDL_TouchFingerEvent &f = event->tfinger;
	const bool mine = (f.fingerID == s_finger);

	switch (event->type) {
	case SDL_EVENT_FINGER_DOWN:
		++s_fingers;
		if (s_phase == IDLE && s_fingers == 1) {
			s_phase = HOLD;
			s_finger = f.fingerID;
			s_window = f.windowID;
			s_downX = s_curX = f.x;
			s_downY = s_curY = f.y;
			s_downTicks = SDL_GetTicks();
			s_downEvent = *event;
			s_held.assign(1, *event);
			return false;
		}
		if (s_phase == HOLD || s_phase == CANDIDATE) {
			releaseHeld();      // queued ahead of this second finger
			s_phase = PASS;
			return true;
		}
		if (s_phase == PAN) {
			// A second finger during a pan: the translator gets the first one now, where it is, and does its pinch.
			SDL_Event down = s_downEvent;
			down.tfinger.x = s_curX;
			down.tfinger.y = s_curY;
			down.tfinger.timestamp = event->tfinger.timestamp;
			replay(std::vector<SDL_Event>(1, down));
			s_phase = PASS;
			return true;
		}
		return true;

	case SDL_EVENT_FINGER_MOTION:
		if (!mine)
			return true;
		if (s_phase == HOLD || s_phase == CANDIDATE) {
			s_curX = f.x;
			s_curY = f.y;
			s_held.push_back(*event);
			float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
			if (s_phase == HOLD && windowPoints(s_window, s_downX, s_downY, x0, y0) &&
			    windowPoints(s_window, f.x, f.y, x1, y1) &&
			    SDL_fabsf(x1 - x0) + SDL_fabsf(y1 - y0) >= DEAD_ZONE_POINTS) {
				s_phase = CANDIDATE;
			}
			return false;
		}
		if (s_phase == PAN) {
			s_curX = f.x;
			s_curY = f.y;
			return false;
		}
		return true;

	default: // up / canceled
		if (s_fingers > 0)
			--s_fingers;
		if (mine && (s_phase == HOLD || s_phase == CANDIDATE)) {
			s_held.push_back(*event);  // a tap: down, motions, up, as they came
			releaseHeld();
			s_phase = s_fingers > 0 ? PASS : IDLE;
			s_finger = 0;
			return false;
		}
		if (mine && s_phase == PAN) {
			s_phase = s_fingers > 0 ? PASS : IDLE;
			s_finger = 0;
			return false;
		}
		if (s_fingers == 0) {
			s_phase = IDLE;
			s_finger = 0;
		}
		return true;
	}
}

} // namespace

void GXTouchPanInstall()
{
	SDL_SetEventFilter(filter, nullptr);
}

void GXTouchPanUpdate()
{
	if (s_enabled.load() < 0) {
		if (TheGlobalData == nullptr)
			return;
		OptionPreferences prefs;
		s_enabled.store(prefs.getBool("GXTouchOneFingerPan", TRUE) ? 1 : 0);
		fprintf(stderr, "[GXTOUCH] one-finger map scroll %s\n", s_enabled.load() ? "on" : "off");
	}
	if (s_enabled.load() != 1)
		return;

	std::lock_guard<std::mutex> guard(s_lock);
	switch (s_phase) {
	case HOLD:
		if (SDL_GetTicks() - s_downTicks >= HOLD_MS) {
			releaseHeld(); // a press: the translator takes it from here (drag = selection box)
			s_phase = PASS;
		}
		break;
	case CANDIDATE:
		if (overMap(s_downX, s_downY)) {
			s_held.clear();
			s_appliedX = s_downX;
			s_appliedY = s_downY;
			s_phase = PAN;
			follow();
		} else {
			releaseHeld(); // the control bar, a menu, a slider: a mouse drag as before
			s_phase = PASS;
		}
		break;
	case PAN:
		if (cameraFree())
			follow();
		break;
	default:
		break;
	}
}

#endif // __ANDROID__
