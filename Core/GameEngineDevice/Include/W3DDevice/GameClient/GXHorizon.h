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

// FILE: GXHorizon.h //////////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 20/11/2026 World Exploration's horizon: the real land past the streamed window, out
// to ~40 km, coarse - hills and valleys in the colours of what covers them, bluer with distance.
//
// The world server sends grids of heights and land cover (worldserver/farterrain.py, M_FARTERRAIN); GXWorldStream hands
// them here. A grid becomes a mesh on a worker thread (positions, the colour of its cover lit by the map's sun, the curve
// of the Earth; its outer band bent onto the next coarser level, so the two meet without a step); the game thread only
// uploads it. The haze is the scene's fog (setHaze), the same on the near world and here. It is drawn after the tactical view's scene, at the
// far depth without writing depth: the real terrain and everything else always hide it, and its own cells are drawn
// from the far ones in (rings round the camera), which is the right overlap for a height field. Nothing of it is game
// logic; a shift of the window only moves it.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

class CameraClass;
struct GXAudioAltitude;

namespace GXHorizon
{
	/// 0: 80 m a cell, ~5 km each way; 1: 320 m, ~20 km; 2: 1.3 km, ~40 km - each round a hole where the finer one lies
	/// (27/11/2026, the owner: "to infinity" - 3: 5.1 km a cell, ~165 km; 4: 20 km, ~650 km: past them the Earth's curve
	/// - the land drops d^2/2R - hides everything anyway, even from the 13,000 of the Debug menu's ceiling)
	enum { LEVELS = 5 };

	/// How a grid is coloured and placed; taken with the grid (the mesh is made from a copy, on the worker).
	struct Look
	{
		UnsignedInt palette[256];		///< land cover class (ESA WorldCover) -> 0x00RRGGBB
		Real toSun[3][3];						///< up to three lights: the direction toward each
		Real diffuse[3][3];
		Int lights;
		Real ambient[3];
		Real earthRadius;						///< world units (the land drops d^2 / 2R with distance)
	};

	void setActive(Bool on);				///< drawn or not (the grids are kept)
	Bool isActive();						///< World Exploration's horizon is on (its world is up)
	void reset();										///< a world ends or starts: everything goes
	/// The window's south-west chunk (grid chunks): a grid at chunk (ccx, ccy) is drawn (ccx - winCx) chunks east of
	/// the window's origin. A shift only moves the meshes.
	void setWindow(Real chunkUnits, Int cellsPerChunk, Int winCx, Int winCy);
	/// How far inside its edge the ground begins to run into the far land's picture, chunks; 0: as everywhere. reset() forgets it
	void setEdgeBand(Real chunks);
	/// A grid came: n x n samples `step` terrain cells apart round the south-west corner of chunk (ccx, ccy), heights in
	/// world z, rows south to north.
	void submit(Int level, Int ccx, Int ccy, Int step, Int n, const float *heights, const unsigned char *cover, const Look &look);
	Bool has(Int level);						///< a mesh of that level is drawn (or on its way)
	/// SATELLITE (ZeroHourEarth 27/11/2026; worldserver/satellite.py: Sentinel-2 cloudless 2023 by EOX, CC BY-NC-SA 4.0):
	/// the picture of a level's grid from above, size x size RGB (a power of two), rows south to north, spanning the
	/// grid's vertices exactly. Drawn over the level, lit by its own light, while the level's grid is that one.
	/// water (protocol 18): size x size, 255 where the picture shows water, or nullptr - see THE WATER
	void submitSatellite(Int level, Int ccx, Int ccy, Int step, Int n, Int size, const unsigned char *rgb, const unsigned char *water = nullptr);
	/// THE WATER (12/12/2026, the owner: "water made everywhere in the world", "and a gentle overlay so that it is not one
	/// monotonous texture, some 20 %"): the game's own water on the far land's rivers, lakes and seas, where the satellite shows
	/// them - and the satellite through it by a fifth, in patches some hundred metres wide (more here, less there, as wind lies
	/// on water); the window's own water likewise (waterVertex), so nothing shows where one ends and the other begins.
	Bool waterMixed();							///< waterVertex has something to say (the far land is on, with its first picture)
	UnsignedInt waterVertex(Real x, Real y, UnsignedInt diffuse);	///< the window's water at (x, y): its colour, the satellite in it
	Bool satelliteShown();					///< a picture is on the horizon now (its attribution is due on screen)
	/// A crater's blast mark on the far levels (ZeroHourEarth 03/12/2026): centre in absolute world units (the window's
	/// origin plus winCx chunks), the mark's whole radius, its seed (the ragged edge). Until reset; the oldest go past 32.
	void addBurn(double ax, double ay, Real radius, UnsignedInt seed);
	/// The tactical view, right after its scene (W3DView::drawView): at the far depth (viewport MinZ = MaxZ = 1), so only
	/// where nothing was drawn. Not in the water's sky pass: the scene draws the water object only while its bounds are
	/// in view, and the horizon is wanted in every view.
	void drawAfterScene(CameraClass &camera);
	/// The far land's depth alone (12/12/2026, for GXFarBuildings: a hill hides a tower behind it), `drop` world units under the
	/// land as it is drawn - its two fine levels, with the camera as it is, after this frame's drawLevels.
	void drawLandDepth(CameraClass &camera, Real drop);
	/// (28/11/2026) The tactical view arms its camera before its scene; the scene draws the far land and the clouds'
	/// shadows (drawGroundShadows, drawAfterScene) once its opaque world and water are in, before its translucent things
	/// and particles - so smoke covers the far land. drawArmedFarLand draws them if armed for that camera (nullptr: any;
	/// the view's fallback after the scene, when the scene's pass did not get there) and disarms.
	void armFarLand(CameraClass *camera);
	void drawArmedFarLand(CameraClass *camera);
	/// (13/12/2026) the houses of it, before the trees and the shadows: those fall on them, and they cast theirs.
	void drawArmedHouses(CameraClass *camera);
	/// the cloud deck after the scene - unless drawArmedFarLand already drew it, from under the deck, before the smoke
	void drawCloudsAfterScene(CameraClass &camera);

	/// THE FAR VIEW (ZeroHourEarth 27/11/2026): the camera high above the ground - the window's own detail (every tree,
	/// building, terrain tile: 10 fps over a 6.4 km window) gives way to the far land (level 0 covers the window, its
	/// satellite picture over it). 0 below 6000 world units, 1 from 10500 (~2.6 km) - drawFarView alone - and between,
	/// smoothly: the scene, then drawFarViewOver with that much of the far land.
	Real farViewAmount(Real heightAboveGround);
	Real farViewLast();							///< the amount this frame's view used (0 off the world); the clouds follow it
	/// (6/12/2026) where it takes over: FALSE ~1.5..2.6 km (the light one), TRUE ~3..4.5 km (GXWorldSettings::farViewHigh)
	void setFarViewHigh(Bool high);
	/// THE CLOUDS (ZeroHourEarth 27/11/2026, the owner: clouds up high, "as realistic as possible"): a deck of cumulus
	/// ~1.75 km over the ground (7000 units up, 600 m thick; overcast: a flatter, thinner, closed deck), made of
	/// horizontal slices of one cloud field (the higher a slice, the less of the field it holds: flat bases, domed tops),
	/// each lit by the map's sun through the cloud above it toward the sun (bright tops, grey bases), moved by a wind and
	/// worn at the edges by a second, slower field (they change shape); their shadows on the far land. The textures are
	/// made on a thread of their own. cover: 0 clear (none), 1 few, 2 scattered, 3 overcast (TIME & LOOK).
	void setClouds(Int cover, const Look &look, Real unitsPerMetre);
	/// The deck, after the tactical view's scene and the far land (W3DView::drawView): under it, at the far depth (only
	/// where nothing was drawn); in or over it, over everything. ZHE_CLOUDS=0: none.
	void drawClouds(CameraClass &camera);
	/// The clouds' shadows on the window's own ground (its terrain shaders know no clouds): a sheet over it that darkens
	/// what is under it. After the tactical view's scene, before the far land; from ~750 m up (zoomed out).
	void drawGroundShadows(CameraClass &camera);
	/// Inside a cloud: its white over the screen (how much: where the eye is in the cloud field). 2D, after the 3D view,
	/// under the HUD (GXWorldStream::drawOverlay).
	void drawCloudPassage();
	/// THE GLOBE (ZeroHourEarth 28/11/2026, the owner: "zoom out and see the whole world"). Past the camera's ceiling the
	/// wheel takes the eye on up (the orbit: the game's own camera stays at its ceiling; only the far view's draw takes
	/// the raised eye), backward along the look to ~20,000 km, turning toward the Earth's middle as it goes. The sky
	/// darkens to space with stars; the Earth is a sphere in one satellite picture of it all (protocol 11, GLOBE) with
	/// a thin atmosphere round its rim; the far land, the clouds and the haze give way to it.
	void setGeo(double anchorLat, double anchorLon);	///< the grid's anchor: world x = -winCx chunks there (latLonAt)
	Int globeWidthWanted();					///< the picture asked for: 4096 x 2048 (the iPad: 2048 x 1024)
	void submitGlobe(Int width, Int height, const unsigned char *rgbNorthToSouth);
	/// THE ZOOM (ZeroHourEarth 12/12/2026, the owner: "the passage through the clouds is not smooth"): the game's camera up to its
	/// ceiling and the orbit over it are ONE height, in the camera's own units (View's height above the ground), moved by one
	/// spring. They were two, each with its own pace and its own step of the wheel: the eye stood still at the ceiling for a
	/// second and the picture then jumped to four times the height (tools/gametest.py measures it).
	/// zoomWheel: a notch (spin < 0: out) from `height`, the height the camera is wanted at -> where it is wanted now. A notch is
	/// `notch` of the height near the ground (1.1) and up to 1.4 from ~15 km up. FALSE: not taken (no world).
	Bool zoomWheel(Real spin, Real notch, Real height, Real ceiling, Real *wanted);
	/// (12/12/2026, the owner: "let me move faster up there") how many times a scroll's step, of the camera's height and the orbit over it
	Real scrollScale(Real height, Real viewWidth);
	// (13/12/2026) THE GATE over the clouds: while it is shut the eye comes down to it and waits (the place under it is loading);
	// an eye already under it is left alone. Heights are the camera's units, the part over its ceiling in them.
	Real gateHeight();
	void setGate(Bool shut);
	Bool gateHeld();								///< the eye waits there now
	Real zoomHeight();							///< the height now
	void zoomTo(Real total);				///< go there, as the wheel would
	Int wheelTurns();								///< one up at every turn of the wheel
	/// A point of the world on the screen while the eye is over the camera's ceiling. FALSE: not over it (the view's own answer
	/// holds); *in: it is in the picture.
	Bool farToScreen(const Coord3D &at, Int *sx, Int *sy, Bool *in);
	/// W3DView's zoom, once a draw: the camera's height now, wanted, its ceiling -> where the spring puts it (the rest of the
	/// height goes to the orbit). FALSE: it has arrived.
	Bool zoomStep(Real height, Real wanted, Real ceiling, Real dt, Real *to);
	/// The game's camera raised by the orbit, for the scene while the far view is still fading in over it (`camera` itself when
	/// there is no orbit).
	CameraClass *raisedCamera(CameraClass &camera);
	Real orbitHeight();							///< world units the eye is over the game's camera (0: none)
	Real eyeHeightMetres();					///< the far view's eye over the ground, metres (-1: the far view is off)
	/// The sound of height (GameAudio.h gxAudioAltitude, set by GXWorldStream): the eye over the ground in metres - the
	/// far view's (the orbit's too) or, near the ground, the game camera's -, how deep it is in a cloud, the deck's cover.
	/// Last frame's drawing, so a frame late; FALSE without a tactical view.
	Bool audioAltitude(GXAudioAltitude *out);
	void drawFarViewOver(CameraClass &camera, Real amount);
	/// Instead of the scene: the haze's colour, the depth cleared, the levels (the camera applied first).
	void drawFarView(CameraClass &camera);
	// ZeroHourEarth 05/12/2026 (the owner: the mushroom over the satellite picture too): the particles (smoke, fire, a nuke's
	// mushroom) over the far land. While it fades in over the scene the scene leaves them out (particlesLate) and they are
	// drawn after the far land's overlay, so it does not cover them; drawn whole, the far view draws them itself.
	void setParticlesLate(Bool late);
	// ZeroHourEarth 05/12/2026 (the owner: the nuke's flash was a stutter - the script fade steps with the logic, 133 ms a
	// step in the nuke's slow motion): a white flash on real time, eased in and out; flashValue: its strength now (0..1)
	void flash(Real strength);
	Real flashValue();
	Bool particlesLate();
	void drawParticles(CameraClass &camera);

	/// The haze: the tactical scene's fog (the engine's linear vertex fog, by distance from the eye), clear at the eye
	/// and all haze at `visibilityUnits`. The scene fogs its meshes, the terrain its own passes (ShaderClass's forced
	/// fog), the horizon its cells: one curve for all, so nothing shows where one ends and the next begins. Off: no fog.
	void setHaze(Bool on, UnsignedInt rgb, Real visibilityUnits);

	/// The drawn ground's edge band (HeightMapRenderObjClass::renderHorizonEdge): when level 0 is drawn, the ground's
	/// last stretch is painted over in the horizon's colours there, more toward its edge, so the ground ends in exactly
	/// what the horizon starts with. Begin sets the stages for the rectangle the ground covers (world units) and says how
	/// wide the band is; the caller draws the tiles that reach into it, then calls End.
	Bool edgeFadeWanted();
	Bool edgeFadeBegin(CameraClass &camera, Real x0, Real y0, Real x1, Real y1, Real &band);
	void edgeFadeEnd();
}
