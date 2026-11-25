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

/// Once per GameClient::update. Returns at once unless GX_BENCH_OUT is set; then flies the benchmark camera, counts logic ticks,
/// and at the end of the window writes the result file and quits.
void gxBenchmarkUpdate();

/// W3DDisplay::draw, after a frame reached the screen (beside gxReplayDiagFrameDrawn). One timestamp while measuring.
void gxBenchmarkFrameDrawn();
