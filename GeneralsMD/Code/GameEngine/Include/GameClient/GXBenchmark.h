/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 TheSuperHackers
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

// GeneralsX: The launcher's "Run benchmark" - the engine half. See GXBenchmark.cpp.

#pragma once

#include "GameClient/GXBenchmarkShots.h"
#include "GameClient/GXBenchmarkStats.h"

/// Once per GameClient::update. Returns at once unless GX_BENCH_OUT is set; then flies the benchmark camera, counts logic ticks,
/// and at the end of the window writes the result file and quits.
void gxBenchmarkUpdate();

/// W3DDisplay::draw, after a frame reached the screen (beside gxReplayDiagFrameDrawn). One timestamp while measuring.
void gxBenchmarkFrameDrawn();

/// GeneralsX: What the benchmark's readout and results card draw (GXBenchmarkHud.inl, in
/// InGameUI.cpp's unit): a copy of the state, read-only, so the drawing never reaches into the measurement.
struct GXBenchHudView
{
	enum Phase { WARMING, MEASURING, CARD };
	Phase phase = WARMING;
	bool on = true;				///< false with GX_BENCH_HUD=0: draw nothing (the overlay-cost off arm)
	int shot = 0;				///< the shot on screen while MEASURING
	float progress = 0.0f;		///< 0..1 through the measured window
	int secondsLeft = 0;		///< WARMING: until the window opens; MEASURING: of the window; CARD: until the launcher is back
	int fps = -1, tps = -1;		///< the last whole wall second; -1 before the first
	int units = -1;				///< the armies' live units; -1 before they spawned
	int logicHz = 0;
	// CARD
	const char *status = "";	///< "complete", "stopped" or "timeout"
	float cardAge = 0.0f;		///< seconds since the card opened
	GXBenchSummary sum;
	double shotFps[ GX_BENCH_SHOTS ] = {};	///< 0 = the window never reached that shot
	int seats = 0, armyUnits = 0;
	int simulatedSeconds = 0, windowSeconds = 0;	///< how much of the battle the window got through, and its length
};

/// nullptr unless a benchmark is on screen.
const GXBenchHudView *gxBenchmarkHudView();

/// ToggleQuitMenu (Esc): TRUE = the benchmark took it - a running benchmark stops ("stopped", with what was measured), the
/// results card closes. FALSE = no benchmark here, the quit menu as always.
bool gxBenchmarkEsc();

/// The readout's own CPU time this frame, summed into the "[GXBENCH] hud:" log line (the overlay's cost).
void gxBenchmarkHudCost( long long ns );
