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

// FILE: GXWorldExploreMenu.cpp ///////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 13/11/2026 The main menu's WORLD EXPLORATION entry and its screen.
//
// The button is created in code next to SOLO PLAY (CodeGuiButtonLike: the same art and animation) and
// the six stock buttons are re-pitched to make room, so no .wnd file changes. Pressing it opens a
// small code-built screen: type a place, Search, pick one of the places found - that is the spawn
// point - and Start. The world server (GameClient/GXWorldStream.h) does the searching and downloads
// the first window; when it is in memory the base map is started like any single player map.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/GXWorldStream.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/NameKeyGenerator.h"
#include "GameClient/CodeGui.h"
#include "GameClient/Color.h"
#include "GameClient/Gadget.h"
#include "GameClient/GadgetCheckBox.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GadgetSlider.h"
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"

#include <cstdio>
#include <cstring>

// MainMenu.cpp: fade the menu out and start `mapName` as a single player game
extern void setupGameStart(AsciiString mapName, GameDifficulty diff);

static const char *const kStockColumn[] =
{
	"MainMenu.wnd:ButtonSinglePlayer", "MainMenu.wnd:ButtonMultiplayer", "MainMenu.wnd:ButtonLoadReplay",
	"MainMenu.wnd:ButtonOptions", "MainMenu.wnd:ButtonCredits", "MainMenu.wnd:ButtonExit"
};
static const Int kStockCount = ARRAY_SIZE(kStockColumn);

static GameWindow *s_mainParent = nullptr;
static GameWindow *s_template = nullptr;			///< SOLO PLAY: our button mirrors its visibility
static GameWindow *s_button = nullptr;
static GameWindow *s_screen = nullptr;				///< the search screen's root, null while closed
static GameWindow *s_entry = nullptr;
static GameWindow *s_list = nullptr;
static GameWindow *s_status = nullptr;
static GameWindow *s_search = nullptr;
static GameWindow *s_start = nullptr;
static GameWindow *s_back = nullptr;
static Int s_shownSerial = -1;
static Bool s_starting = FALSE;								///< Start was pressed: waiting for the first window
static NameKeyType s_buttonID = NAMEKEY_INVALID;

// the dev / sandbox settings (kept for the session of the game; GXWorldSettings has the defaults)
static GXWorldSettings s_settings;
static GameWindow *s_grid = nullptr;					///< cycles the window size
static GameWindow *s_mode = nullptr;					///< cycles RTS / free camera <-> test vehicle
static GameWindow *s_follow = nullptr;
static GameWindow *s_layerBuildings = nullptr;
static GameWindow *s_layerRoads = nullptr;
static GameWindow *s_layerTrees = nullptr;
static GameWindow *s_debugOverlay = nullptr;
static GameWindow *s_wireframe = nullptr;
static GameWindow *s_zombie = nullptr;				///< ZOMBIE MODE: OFF / ON (the Humvee only)
static GameWindow *s_worldView = nullptr;			///< WORLD: REVEALED / GREY / BLACK
static GameWindow *s_darkLabel = nullptr;
static GameWindow *s_darkSlider = nullptr;		///< 0..100 % darker
static GameWindow *s_capLabel = nullptr;
static GameWindow *s_capSlider = nullptr;			///< the zombies alive at once, in steps of kCapStep
static GameWindow *s_keyDriving = nullptr;		///< the arrows drive the followed Humvee
static const Int kCapStep = 50;
static const Int kCapMin = 50, kCapMax = 3000;
static const Int kGridSizes[] = { 5, 7, 9, 11, 13, 25 };		// 25: the 4 km world (GXWorldStream.cpp, THE BIG WINDOW)

static void closeScreen();
static void showSliderLabels();

// NUKE CONFIG: a panel of its own over the screen, the zombie run's nuke and mega nuke; kept in the user data folder
// (WorldExplorationNuke.ini) from one start of the game to the next
enum { NK_DAMAGE, NK_BLAST, NK_CRATER, NK_DEPTH, NK_RELOAD, NK_FIELDS };
static const struct { const WideChar *name; Int min, max, step; } kNukeField[NK_FIELDS] =
{
	{ L"Damage", 1000, 50000, 500 },
	{ L"Blast reach", 20, 400, 5 },
	{ L"Crater radius", 0, 250, 5 },
	{ L"Crater depth", 1, 80, 1 },
	{ L"Reload", 1, 30, 1 },
};
static const char *const kNukeKey[NK_FIELDS] = { "damage", "blast", "crater", "depth", "reload" };
static GameWindow *s_nukeButton = nullptr;		///< the screen's NUKE CONFIG
static GameWindow *s_nukePanel = nullptr;
static GameWindow *s_nukeDefaults = nullptr;
static GameWindow *s_nukeBack = nullptr;
static GameWindow *s_nukeLabel[GX_NUKE_COUNT][NK_FIELDS];
static GameWindow *s_nukeSlider[GX_NUKE_COUNT][NK_FIELDS];
static GameWindow *s_nukeReady[GX_NUKE_COUNT];
static Bool s_nukeLoaded = FALSE;
static void closeNukePanel();

//-------------------------------------------------------------------------------------------------
static void showSettings()
{
	if (s_grid != nullptr)
	{
		UnicodeString text;
		text.format(L"GRID: %dx%d (~%.1f km)", s_settings.window, s_settings.window, s_settings.window * 0.16f);
		GadgetButtonSetText(s_grid, text);
	}
	if (s_mode != nullptr)
		GadgetButtonSetText(s_mode, UnicodeString(s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE ?
			L"MODE: TEST VEHICLE (HUMVEE)" : L"MODE: RTS / FREE CAMERA"));
	if (s_follow != nullptr)
		s_follow->winEnable(s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE);
	if (s_layerTrees != nullptr)
		GadgetButtonSetText(s_layerTrees, UnicodeString(s_settings.treeMode == GXWorldSettings::TREES_OFF ? L"TREES: OFF" :
			s_settings.treeMode == GXWorldSettings::TREES_UNLIMITED ? L"TREES: UNLIMITED" : L"TREES: OPTIMIZED"));
	const Bool vehicle = s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE;
	if (s_zombie != nullptr)
	{
		GadgetButtonSetText(s_zombie, UnicodeString(!vehicle ? L"ZOMBIE MODE: HUMVEE ONLY" :
			s_settings.zombieMode ? L"ZOMBIE MODE: ON" : L"ZOMBIE MODE: OFF"));
		s_zombie->winEnable(vehicle);
	}
	if (s_worldView != nullptr)
		GadgetButtonSetText(s_worldView, UnicodeString(s_settings.worldView == GXWorldSettings::VIEW_GREY ? L"WORLD: GREY (FOG)" :
			s_settings.worldView == GXWorldSettings::VIEW_BLACK ? L"WORLD: BLACK (UNEXPLORED)" : L"WORLD: REVEALED"));
	if (s_capSlider != nullptr)
		s_capSlider->winEnable(vehicle && s_settings.zombieMode);
	showSliderLabels();
}

//-------------------------------------------------------------------------------------------------
static void showSliderLabels()
{
	if (s_darkLabel != nullptr)
	{
		UnicodeString text;
		text.format(L"World darkness: %d%%", s_settings.darkness);
		GadgetStaticTextSetText(s_darkLabel, text);
	}
	if (s_capLabel != nullptr)
	{
		UnicodeString text;
		text.format(L"Zombie limit (alive at once): %d", s_settings.zombieCap);
		GadgetStaticTextSetText(s_capLabel, text);
	}
}

//-------------------------------------------------------------------------------------------------
static void readSettings()
{
	if (s_follow) s_settings.followCamera = GadgetCheckBoxIsChecked(s_follow);
	if (s_layerBuildings) s_settings.buildings = GadgetCheckBoxIsChecked(s_layerBuildings);
	if (s_layerRoads) s_settings.roads = GadgetCheckBoxIsChecked(s_layerRoads);
	s_settings.trees = s_settings.treeMode != GXWorldSettings::TREES_OFF;
	if (s_debugOverlay) s_settings.debugOverlay = GadgetCheckBoxIsChecked(s_debugOverlay);
	if (s_wireframe) s_settings.wireframe = GadgetCheckBoxIsChecked(s_wireframe);
	if (s_keyDriving) s_settings.keyDriving = GadgetCheckBoxIsChecked(s_keyDriving);
	if (s_darkSlider) s_settings.darkness = GadgetSliderGetPosition(s_darkSlider);
	if (s_capSlider) s_settings.zombieCap = GadgetSliderGetPosition(s_capSlider) * kCapStep;
	if (s_settings.zombieCap < kCapMin) s_settings.zombieCap = kCapMin;
	if (s_settings.zombieCap > kCapMax) s_settings.zombieCap = kCapMax;
}

//-------------------------------------------------------------------------------------------------
// NUKE CONFIG
static Int &nukeField(GXNukeConfig &c, Int f)
{
	switch (f)
	{
		case NK_DAMAGE: return c.damage;
		case NK_BLAST: return c.blastMeters;
		case NK_CRATER: return c.craterMeters;
		case NK_DEPTH: return c.craterDepthMeters;
		default: return c.reloadMinutes;
	}
}

static void clampNuke(GXNukeConfig &c)
{
	for (Int f = 0; f < NK_FIELDS; ++f)
	{
		Int &v = nukeField(c, f);
		if (v < kNukeField[f].min) v = kNukeField[f].min;
		if (v > kNukeField[f].max) v = kNukeField[f].max;
	}
}

static AsciiString nukeFilePath()
{
	AsciiString path = TheGlobalData != nullptr ? TheGlobalData->getPath_UserData() : AsciiString::TheEmptyString;
	if (path.isNotEmpty() && path.getCharAt(path.getLength() - 1) != '\\' && path.getCharAt(path.getLength() - 1) != '/')
		path.concat('\\');
	path.concat("WorldExplorationNuke.ini");
	return path;
}

/** nuke0.damage = 7000 ... nuke1.ready = 1: what is not in the file keeps its default */
static void loadNukeConfig()
{
	FILE *f = fopen(nukeFilePath().str(), "r");
	if (f == nullptr)
		return;
	char line[256];
	while (fgets(line, sizeof(line), f) != nullptr)
	{
		Int n = -1, value = 0;
		char key[64] = { 0 };
		if (sscanf(line, " nuke%d.%63[a-z] = %d", &n, key, &value) != 3 || n < 0 || n >= GX_NUKE_COUNT)
			continue;
		GXNukeConfig &c = s_settings.nuke[n];
		if (strcmp(key, "ready") == 0)
			c.readyAtStart = value != 0;
		for (Int k = 0; k < NK_FIELDS; ++k)
			if (strcmp(key, kNukeKey[k]) == 0)
				nukeField(c, k) = value;
		clampNuke(c);
	}
	fclose(f);
}

static void saveNukeConfig()
{
	FILE *f = fopen(nukeFilePath().str(), "w");
	if (f == nullptr)
		return;
	fprintf(f, "; World Exploration, NUKE CONFIG (zombie run): nuke0 = the nuke, nuke1 = the mega nuke\n");
	fprintf(f, "; damage in the middle, blast / crater / depth in metres, reload in minutes, ready = ready at the start\n");
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		GXNukeConfig &c = s_settings.nuke[n];
		for (Int k = 0; k < NK_FIELDS; ++k)
			fprintf(f, "nuke%d.%s = %d\n", n, kNukeKey[k], nukeField(c, k));
		fprintf(f, "nuke%d.ready = %d\n", n, c.readyAtStart ? 1 : 0);
	}
	fclose(f);
}

static void showNukeLabels()
{
	static const WideChar *const kUnit[NK_FIELDS] = { L"", L" m", L" m", L" m", L" min" };
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		for (Int k = 0; k < NK_FIELDS; ++k)
		{
			if (s_nukeLabel[n][k] == nullptr)
				continue;
			const Int v = nukeField(s_settings.nuke[n], k);
			UnicodeString text;
			if (k == NK_CRATER && v == 0)
				text.format(L"%ls: none", kNukeField[k].name);
			else
				text.format(L"%ls: %d%ls", kNukeField[k].name, v, kUnit[k]);
			GadgetStaticTextSetText(s_nukeLabel[n][k], text);
		}
	}
}

/** the panel's controls into s_settings.nuke */
static void readNukePanel()
{
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		for (Int k = 0; k < NK_FIELDS; ++k)
			if (s_nukeSlider[n][k] != nullptr)
				nukeField(s_settings.nuke[n], k) = GadgetSliderGetPosition(s_nukeSlider[n][k]) * kNukeField[k].step;
		if (s_nukeReady[n] != nullptr)
			s_settings.nuke[n].readyAtStart = GadgetCheckBoxIsChecked(s_nukeReady[n]);
		clampNuke(s_settings.nuke[n]);
	}
}

/** s_settings.nuke into the panel's controls */
static void showNukePanel()
{
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		for (Int k = 0; k < NK_FIELDS; ++k)
			if (s_nukeSlider[n][k] != nullptr)
				GadgetSliderSetPosition(s_nukeSlider[n][k], nukeField(s_settings.nuke[n], k) / kNukeField[k].step);
		if (s_nukeReady[n] != nullptr)
			GadgetCheckBoxSetChecked(s_nukeReady[n], s_settings.nuke[n].readyAtStart);
	}
	showNukeLabels();
}

static WindowMsgHandledType nukeSystem(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	switch (msg)
	{
		case GWM_INPUT_FOCUS:
			if (mData1 == TRUE)
				*(Bool *)mData2 = TRUE;
			return MSG_HANDLED;

		case GBM_SELECTED:
		{
			GameWindow *control = (GameWindow *)mData1;
			if (control == s_nukeBack)
				closeNukePanel();
			else if (control == s_nukeDefaults)
			{
				for (Int n = 0; n < GX_NUKE_COUNT; ++n)
					s_settings.nuke[n] = gxDefaultNuke(n);
				showNukePanel();
			}
			else
				readNukePanel();		// a check box
			return MSG_HANDLED;
		}

		default:
			break;
	}
	return MSG_IGNORED;
}

static void openNukePanel()
{
	if (s_nukePanel != nullptr || s_screen == nullptr)
		return;
	const Int w = CodeGuiScaleX(560), h = CodeGuiScaleY(470);
	const Int x = (CodeGuiScreenW() - w) / 2, y = (CodeGuiScreenH() - h) / 2;
	s_nukePanel = CodeGuiPanel(nullptr, x, y, w, h, nukeSystem, "GXWorldExplore:NukePanel", WIN_STATUS_ABOVE);
	if (s_nukePanel == nullptr)
		return;
	const Int pad = CodeGuiScaleX(16);
	const Int row = CodeGuiAtLeast(CodeGuiScaleY(26), 22);
	Int cy = CodeGuiScaleY(12);
	CodeGuiLabel(s_nukePanel, pad, cy, w - 2 * pad, row, nullptr, L"NUKE CONFIG", TRUE, 16, TRUE);
	cy += row + CodeGuiScaleY(4);
	CodeGuiLabel(s_nukePanel, pad, cy, w - 2 * pad, row, nullptr,
		L"Zombie run: the Humvee's nuke (bottom button) and mega nuke (above it). Used from the next run.", FALSE, 11);
	cy += row + CodeGuiScaleY(6);
	const Int colW = (w - 3 * pad) / 2;
	static const WideChar *const kTitle[GX_NUKE_COUNT] = { L"NUKE", L"MEGA NUKE" };
	static const char *const kIds[GX_NUKE_COUNT][NK_FIELDS][2] =
	{
		{ { "GXNuke:L00", "GXNuke:S00" }, { "GXNuke:L01", "GXNuke:S01" }, { "GXNuke:L02", "GXNuke:S02" },
			{ "GXNuke:L03", "GXNuke:S03" }, { "GXNuke:L04", "GXNuke:S04" } },
		{ { "GXNuke:L10", "GXNuke:S10" }, { "GXNuke:L11", "GXNuke:S11" }, { "GXNuke:L12", "GXNuke:S12" },
			{ "GXNuke:L13", "GXNuke:S13" }, { "GXNuke:L14", "GXNuke:S14" } },
	};
	Int bottom = cy;
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		const Int x0 = pad + n * (colW + pad);
		Int ry = cy;
		CodeGuiLabel(s_nukePanel, x0, ry, colW, row, nullptr, kTitle[n], FALSE, 12, TRUE);
		ry += row + CodeGuiScaleY(2);
		for (Int k = 0; k < NK_FIELDS; ++k)
		{
			s_nukeLabel[n][k] = CodeGuiLabel(s_nukePanel, x0, ry, colW, row, kIds[n][k][0], L"", FALSE, 11);
			ry += row;
			s_nukeSlider[n][k] = CodeGuiHSlider(s_nukePanel, x0, ry, colW, row, kIds[n][k][1],
				kNukeField[k].min / kNukeField[k].step, kNukeField[k].max / kNukeField[k].step);
			ry += row + CodeGuiScaleY(4);
		}
		s_nukeReady[n] = CodeGuiCheckbox(s_nukePanel, x0, ry, colW, row, n == 0 ? "GXNuke:Ready0" : "GXNuke:Ready1",
			L"Ready at the start", s_settings.nuke[n].readyAtStart);
		ry += row;
		if (ry > bottom) bottom = ry;
	}
	cy = bottom + CodeGuiScaleY(12);
	const Int btnW = CodeGuiScaleX(150);
	s_nukeDefaults = CodeGuiButton(s_nukePanel, pad, cy, btnW, row, "GXNuke:Defaults", L"DEFAULTS",
		L"Nuke: twice the game's. Mega nuke: four times the game's.");
	s_nukeBack = CodeGuiButton(s_nukePanel, w - pad - btnW, cy, btnW, row, "GXNuke:Back", L"BACK");
	showNukePanel();
	TheWindowManager->winSetModal(s_nukePanel);
}

static void closeNukePanel()
{
	if (s_nukePanel == nullptr)
		return;
	readNukePanel();
	saveNukeConfig();
	TheWindowManager->winUnsetModal(s_nukePanel);
	TheWindowManager->winDestroy(s_nukePanel);
	s_nukePanel = s_nukeDefaults = s_nukeBack = nullptr;
	for (Int n = 0; n < GX_NUKE_COUNT; ++n)
	{
		s_nukeReady[n] = nullptr;
		for (Int k = 0; k < NK_FIELDS; ++k)
			s_nukeLabel[n][k] = s_nukeSlider[n][k] = nullptr;
	}
	if (s_screen != nullptr)
		TheWindowManager->winSetFocus(s_screen);
}

//-------------------------------------------------------------------------------------------------
/** ZHE_AUTOSTART's companions, so a test can pick the settings with nobody at the mouse:
	ZHE_WINDOW=<odd n>  ZHE_SPAWN=vehicle|free  ZHE_FOLLOW=0|1  ZHE_OVERLAY=0|1  ZHE_NOBUILDINGS=1  ZHE_NOROADS=1 */
static void settingsFromEnvironment()
{
	const char *v;
	if ((v = getenv("ZHE_WINDOW")) != nullptr && atoi(v) >= 3)
		s_settings.window = atoi(v) | 1;
	if ((v = getenv("ZHE_SPAWN")) != nullptr)
		s_settings.spawnMode = (v[0] == 'v' || v[0] == 'V') ? GXWorldSettings::SPAWN_VEHICLE : GXWorldSettings::SPAWN_FREE_CAMERA;
	if ((v = getenv("ZHE_FOLLOW")) != nullptr)
		s_settings.followCamera = v[0] != '0';
	if ((v = getenv("ZHE_OVERLAY")) != nullptr)
		s_settings.debugOverlay = v[0] == '1';
	if ((v = getenv("ZHE_NOBUILDINGS")) != nullptr && v[0] == '1')
		s_settings.buildings = FALSE;
	if ((v = getenv("ZHE_NOROADS")) != nullptr && v[0] == '1')
		s_settings.roads = FALSE;
	// ZHE_TREES=off|optimized|unlimited
	if ((v = getenv("ZHE_TREES")) != nullptr && v[0] != '\0')
		s_settings.treeMode = (v[0] == 'o' && v[1] == 'f') ? GXWorldSettings::TREES_OFF :
			(v[0] == 'u' || v[0] == 'U') ? GXWorldSettings::TREES_UNLIMITED : GXWorldSettings::TREES_OPTIMIZED;
	s_settings.trees = s_settings.treeMode != GXWorldSettings::TREES_OFF;
	// ZHE_ZOMBIES=1  ZHE_WORLDVIEW=revealed|grey|black  ZHE_DARKNESS=<0..100>  ZHE_ZOMBIECAP=<n>
	if ((v = getenv("ZHE_ZOMBIES")) != nullptr)
		s_settings.zombieMode = v[0] == '1';
	if ((v = getenv("ZHE_WORLDVIEW")) != nullptr && v[0] != '\0')
		s_settings.worldView = (v[0] == 'g' || v[0] == 'G') ? GXWorldSettings::VIEW_GREY :
			(v[0] == 'b' || v[0] == 'B') ? GXWorldSettings::VIEW_BLACK : GXWorldSettings::VIEW_REVEALED;
	if ((v = getenv("ZHE_DARKNESS")) != nullptr && v[0] != '\0')
		s_settings.darkness = atoi(v) < 0 ? 0 : atoi(v) > 100 ? 100 : atoi(v);
	if ((v = getenv("ZHE_ZOMBIECAP")) != nullptr && atoi(v) > 0)
		s_settings.zombieCap = atoi(v) < kCapMin ? kCapMin : atoi(v) > kCapMax ? kCapMax : atoi(v);
}

//-------------------------------------------------------------------------------------------------
static void fillPlaces()
{
	if (s_list == nullptr || TheWorldStream == nullptr)
		return;
	GadgetListBoxReset(s_list);
	const Color white = GameMakeColor(255, 255, 255, 255);
	for (Int i = 0; i < TheWorldStream->getPlaceCount(); ++i)
	{
		const GXWorldPlace *p = TheWorldStream->getPlace(i);
		UnicodeString line;
		line.format(L"%ls", p->name.str());
		GadgetListBoxAddEntryText(s_list, line, white, -1, 0);
	}
	if (TheWorldStream->getPlaceCount() > 0)
		GadgetListBoxSetSelected(s_list, 0);
	s_shownSerial = TheWorldStream->getSearchSerial();
}

//-------------------------------------------------------------------------------------------------
static void doSearch()
{
	if (TheWorldStream == nullptr || s_entry == nullptr || s_starting)
		return;
	UnicodeString query = GadgetTextEntryGetText(s_entry);
	query.trim();
	if (query.isEmpty())
		return;
	TheWorldStream->search(query);
}

//-------------------------------------------------------------------------------------------------
static void doStart()
{
	if (TheWorldStream == nullptr || s_list == nullptr || s_starting)
		return;
	Int selected = -1;
	GadgetListBoxGetSelected(s_list, &selected);
	if (selected < 0 || selected >= TheWorldStream->getPlaceCount())
		return;
	readSettings();
	TheWorldStream->setSettings(s_settings);
	TheWorldStream->open(selected);
	s_starting = TRUE;
}

//-------------------------------------------------------------------------------------------------
static WindowMsgHandledType screenSystem(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	switch (msg)
	{
		case GWM_INPUT_FOCUS:
			if (mData1 == TRUE)
				*(Bool *)mData2 = TRUE;
			return MSG_HANDLED;

		case GBM_SELECTED:
		{
			GameWindow *control = (GameWindow *)mData1;
			if (control == s_search)
				doSearch();
			else if (control == s_start)
				doStart();
			else if (control == s_grid)
			{
				Int next = kGridSizes[0];
				for (Int i = 0; i < (Int)ARRAY_SIZE(kGridSizes); ++i)
					if (kGridSizes[i] == s_settings.window)
						next = kGridSizes[(i + 1) % ARRAY_SIZE(kGridSizes)];
				s_settings.window = next;
				showSettings();
			}
			else if (control == s_layerTrees)
			{
				s_settings.treeMode = (s_settings.treeMode + 1) % 3;
				s_settings.trees = s_settings.treeMode != GXWorldSettings::TREES_OFF;
				showSettings();
			}
			else if (control == s_mode)
			{
				s_settings.spawnMode = s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE ?
					GXWorldSettings::SPAWN_FREE_CAMERA : GXWorldSettings::SPAWN_VEHICLE;
				showSettings();
			}
			else if (control == s_zombie)
			{
				s_settings.zombieMode = !s_settings.zombieMode;
				showSettings();
			}
			else if (control == s_worldView)
			{
				s_settings.worldView = (s_settings.worldView + 1) % 3;
				showSettings();
			}
			else if (control == s_nukeButton)
			{
				readSettings();
				openNukePanel();
			}
			else if (control == s_back)
			{
				if (TheWorldStream != nullptr)
					TheWorldStream->cancel();
				closeScreen();
			}
			else
				readSettings();		// one of the check boxes
			return MSG_HANDLED;
		}

		case GEM_EDIT_DONE:
			doSearch();
			return MSG_HANDLED;

		case GLM_DOUBLE_CLICKED:
			doStart();
			return MSG_HANDLED;

		default:
			break;
	}
	return MSG_IGNORED;
}

//-------------------------------------------------------------------------------------------------
static void openScreen()
{
	if (s_screen != nullptr || TheWorldStream == nullptr)
		return;
	TheWorldStream->connect();
	if (!s_nukeLoaded)
	{
		loadNukeConfig();		// NUKE CONFIG as it was left last time
		s_nukeLoaded = TRUE;
	}

	const Int w = CodeGuiScaleX(560), h = CodeGuiScaleY(590);
	const Int x = (CodeGuiScreenW() - w) / 2, y = (CodeGuiScreenH() - h) / 2;
	s_screen = CodeGuiPanel(nullptr, x, y, w, h, screenSystem, "GXWorldExplore:Screen", WIN_STATUS_ABOVE);
	if (s_screen == nullptr)
		return;
	const Int pad = CodeGuiScaleX(16);
	const Int row = CodeGuiAtLeast(CodeGuiScaleY(26), 22);
	Int cy = CodeGuiScaleY(12);
	CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"WORLD EXPLORATION", TRUE, 16, TRUE);
	cy += row + CodeGuiScaleY(6);
	CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"Where on Earth do you want to start? Type a town, a street or a mountain.", FALSE, 11);
	cy += row + CodeGuiScaleY(2);
	const Int searchW = CodeGuiScaleX(110);
	s_entry = CodeGuiTextEntry(s_screen, pad, cy, w - 3 * pad - searchW, row, "GXWorldExplore:Query", 120, 12);
	s_search = CodeGuiButton(s_screen, w - pad - searchW, cy, searchW, row, "GXWorldExplore:Search", L"SEARCH");
	cy += row + CodeGuiScaleY(10);
	CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"Spawn point:", FALSE, 11);
	cy += row;
	const Int settingsH = 8 * row + CodeGuiScaleY(8 * 6);
	const Int listH = h - cy - 2 * row - settingsH - CodeGuiScaleY(34);
	s_list = CodeGuiListbox(s_screen, pad, cy, w - 2 * pad, listH, "GXWorldExplore:Places", 12, FALSE, TRUE, 11);
	cy += listH + CodeGuiScaleY(8);

	// dev / sandbox settings
	CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"Settings (Ctrl+F9 in the game: free camera, Ctrl+F10: debug overlay)", FALSE, 11);
	cy += row + CodeGuiScaleY(4);
	const Int half = (w - 3 * pad) / 2, third = (w - 2 * pad) / 3;
	s_grid = CodeGuiButton(s_screen, pad, cy, half, row, "GXWorldExplore:Grid", L"GRID",
		L"Chunks a side of the streamed area (one chunk = 160 m). A bigger window costs memory and shift time.");
	s_mode = CodeGuiButton(s_screen, 2 * pad + half, cy, half, row, "GXWorldExplore:Mode", L"MODE",
		L"RTS / free camera: the world streams around where the camera looks. Test vehicle: drive a Humvee.");
	cy += row + CodeGuiScaleY(6);
	s_follow = CodeGuiCheckbox(s_screen, pad, cy, third, row, "GXWorldExplore:Follow", L"Camera follows vehicle", s_settings.followCamera);
	s_layerBuildings = CodeGuiCheckbox(s_screen, pad + third, cy, third, row, "GXWorldExplore:Buildings", L"Buildings", s_settings.buildings);
	s_layerRoads = CodeGuiCheckbox(s_screen, pad + 2 * third, cy, third, row, "GXWorldExplore:Roads", L"Roads", s_settings.roads);
	cy += row + CodeGuiScaleY(6);
	s_layerTrees = CodeGuiButton(s_screen, pad, cy, third, row, "GXWorldExplore:Trees", L"TREES",
		L"Optimized: every tree near the camera, a third of them farther out. Unlimited: every tree and bush of the area (slower).");
	s_debugOverlay = CodeGuiCheckbox(s_screen, pad + third, cy, third, row, "GXWorldExplore:Overlay", L"Debug overlay", s_settings.debugOverlay);
	s_wireframe = CodeGuiCheckbox(s_screen, pad + 2 * third, cy, third, row, "GXWorldExplore:Wireframe", L"Wireframe", s_settings.wireframe);
	cy += row + CodeGuiScaleY(6);
	s_zombie = CodeGuiButton(s_screen, pad, cy, half, row, "GXWorldExplore:Zombie", L"ZOMBIE MODE",
		L"Humvee only: zombies come out of the houses around you. Kill them for money, buy infantry and upgrades from the Humvee.");
	s_worldView = CodeGuiButton(s_screen, 2 * pad + half, cy, half, row, "GXWorldExplore:WorldView", L"WORLD",
		L"Revealed: everything visible. Grey: fog everywhere but near your units. Black: what you have not explored yet is black.");
	cy += row + CodeGuiScaleY(6);
	s_keyDriving = CodeGuiCheckbox(s_screen, pad, cy, w - 2 * pad, row, "GXWorldExplore:KeyDriving",
		L"Arrow keys drive the Humvee (camera locked on it): Up ahead, Left / Right steer, Down reverse", s_settings.keyDriving);
	cy += row + CodeGuiScaleY(6);
	s_darkLabel =CodeGuiLabel(s_screen, pad, cy, half, row, "GXWorldExplore:DarkLabel", L"", FALSE, 11);
	s_capLabel = CodeGuiLabel(s_screen, 2 * pad + half, cy, half, row, "GXWorldExplore:CapLabel", L"", FALSE, 11);
	cy += row;
	s_darkSlider = CodeGuiHSlider(s_screen, pad, cy, half, row, "GXWorldExplore:Dark", 0, 100);
	s_capSlider = CodeGuiHSlider(s_screen, 2 * pad + half, cy, half, row, "GXWorldExplore:Cap", kCapMin / kCapStep, kCapMax / kCapStep);
	if (s_darkSlider != nullptr) GadgetSliderSetPosition(s_darkSlider, s_settings.darkness);
	if (s_capSlider != nullptr) GadgetSliderSetPosition(s_capSlider, s_settings.zombieCap / kCapStep);
	cy += row + CodeGuiScaleY(8);
	showSettings();
	s_status = CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, "GXWorldExplore:Status", L"", FALSE, 11);
	cy += row + CodeGuiScaleY(6);
	const Int btnW = CodeGuiScaleX(150);
	s_back = CodeGuiButton(s_screen, pad, cy, btnW, row, "GXWorldExplore:Back", L"BACK");
	s_nukeButton = CodeGuiButton(s_screen, (w - btnW) / 2, cy, btnW, row, "GXWorldExplore:Nuke", L"NUKE CONFIG",
		L"The zombie run's nuke and mega nuke: damage, blast reach, crater, reload.");
	s_start = CodeGuiButton(s_screen, w - pad - btnW, cy, btnW, row, "GXWorldExplore:Start", L"START");

	s_shownSerial = -1;
	s_starting = FALSE;
	TheWindowManager->winSetModal(s_screen);
	if (s_entry != nullptr)
		TheWindowManager->winSetFocus(s_entry);
	if (TheWorldStream->getPlaceCount() > 0)
		fillPlaces();
}

//-------------------------------------------------------------------------------------------------
static void closeScreen()
{
	if (s_screen == nullptr)
		return;
	closeNukePanel();
	s_nukeButton = nullptr;
	TheWindowManager->winUnsetModal(s_screen);
	TheWindowManager->winDestroy(s_screen);
	s_screen = s_entry = s_list = s_status = s_search = s_start = s_back = nullptr;
	s_grid = s_mode = s_follow = s_layerBuildings = s_layerRoads = s_layerTrees = s_debugOverlay = s_wireframe = nullptr;
	s_zombie = s_worldView = s_darkLabel = s_darkSlider = s_capLabel = s_capSlider = s_keyDriving = nullptr;
	s_starting = FALSE;
	if (s_mainParent != nullptr)
		TheWindowManager->winSetFocus(s_mainParent);
}

//-------------------------------------------------------------------------------------------------
void GXWorldExploreMenuInit(GameWindow *parentMainMenu, GameWindow *buttonSinglePlayer)
{
	s_mainParent = parentMainMenu;
	s_template = buttonSinglePlayer;
	s_button = nullptr;
	s_screen = nullptr;
	if (TheWorldStream == nullptr || parentMainMenu == nullptr || buttonSinglePlayer == nullptr)
		return;

	// MainMenuInit runs again over the same windows (the shell re-inits the menu without destroying it): the
	// column is already seven rows and our button is in it. Take it back; laying the column out twice would
	// squeeze it to nothing.
	GameWindow *existing = TheWindowManager->winGetWindowFromId(parentMainMenu, TheNameKeyGenerator->nameToKey("GXWorldExplore:Button"));
	if (existing != nullptr)
	{
		s_button = existing;
		s_buttonID = (NameKeyType)s_button->winGetWindowId();
		return;
	}

	// The stock column: six buttons at an even pitch. Seven go into the same band.
	GameWindow *column[kStockCount];
	Int top = 0, bottom = 0, left = 0, width = 0, height = 0;
	for (Int i = 0; i < kStockCount; ++i)
	{
		column[i] = TheWindowManager->winGetWindowFromId(parentMainMenu, TheNameKeyGenerator->nameToKey(kStockColumn[i]));
		if (column[i] == nullptr || column[i]->winGetParent() != buttonSinglePlayer->winGetParent())
			return;		// not the layout this was written for: leave the menu alone
		Int x, y, w, h;
		column[i]->winGetPosition(&x, &y);
		column[i]->winGetSize(&w, &h);
		if (i == 0) { top = y; left = x; width = w; height = h; }
		if (y + h > bottom) bottom = y + h;
	}
	Int secondY = 0, dummy = 0;
	column[1]->winGetPosition(&dummy, &secondY);
	const Int gap = secondY - (top + height);
	if (gap < 0 || bottom <= top)
		return;
	const Int rows = kStockCount + 1;
	const Int newHeight = (bottom - top - gap * (rows - 1)) / rows;
	if (newHeight < 12)
		return;
	const Int pitch = newHeight + gap;
	// SOLO PLAY, WORLD EXPLORATION, then the rest
	column[0]->winSetSize(width, newHeight);
	column[0]->winSetPosition(left, top);
	for (Int i = 1; i < kStockCount; ++i)
	{
		Int x, y;
		column[i]->winGetPosition(&x, &y);
		column[i]->winSetSize(width, newHeight);
		column[i]->winSetPosition(x, top + (i + 1) * pitch);
	}
	s_button = CodeGuiButtonLike(buttonSinglePlayer, kStockColumn[0], "GXWorldExplore:Button",
		left, top + pitch, width, newHeight, L"WORLD EXPLORATION");
	if (s_button != nullptr)
	{
		s_buttonID = (NameKeyType)s_button->winGetWindowId();
		s_button->winHide(buttonSinglePlayer->winIsHidden());
	}
}

//-------------------------------------------------------------------------------------------------
void GXWorldExploreMenuUpdate()
{
	if (TheWorldStream == nullptr)
		return;
	if (s_button != nullptr && s_template != nullptr)
	{
		// in the top-level menu exactly when SOLO PLAY is
		const Bool hide = s_template->winIsHidden();
		if (s_button->winIsHidden() != hide)
			s_button->winHide(hide);
	}
	// ZHE_AUTOSTART=<place>: open the screen, search the place and start at the first hit, once, with no click.
	// "Play OpenWorld.cmd <place>" sets it; the automated tests drive the whole path with it.
	static Int s_auto = -1;		// -1 unread, 0 off / done, 1 open the screen, 2 search, 3 wait for places
	static UnicodeString s_autoPlace;
	if (s_auto < 0)
	{
		const char *env = getenv("ZHE_AUTOSTART");
		s_auto = (env != nullptr && env[0] != '\0') ? 1 : 0;
		if (s_auto)
		{
			s_autoPlace.translate(AsciiString(env));
			settingsFromEnvironment();
		}
	}
	if (s_auto == 1 && s_button != nullptr && !s_button->winIsHidden())
	{
		openScreen();
		s_auto = s_screen != nullptr ? 2 : 0;
	}

	if (s_screen == nullptr)
		return;

	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (s_auto == 2 && state == GXWorldStreamInterface::STATE_READY)
	{
		TheWorldStream->search(s_autoPlace);
		s_auto = 3;
	}
	else if (s_auto == 3 && state == GXWorldStreamInterface::STATE_READY && TheWorldStream->getSearchSerial() != s_shownSerial)
	{
		fillPlaces();
		s_auto = 0;
		doStart();
	}
	if (TheWorldStream->getSearchSerial() != s_shownSerial)
		fillPlaces();

	if (s_status != nullptr)
	{
		UnicodeString text = TheWorldStream->getStatusText();
		if (state == GXWorldStreamInterface::STATE_OFFLINE)
			text = UnicodeString(L"The world server is not running. Start the game with \"Play OpenWorld.cmd\".");
		else if (state == GXWorldStreamInterface::STATE_OPENING)
			text.format(L"Downloading the world around the spawn point... %d%%", (Int)(TheWorldStream->getOpenProgress() * 100.0f));
		GadgetStaticTextSetText(s_status, text);
	}
	if (s_darkSlider != nullptr || s_capSlider != nullptr)
	{
		readSettings();			// the sliders' labels follow them as they are dragged
		showSliderLabels();
	}
	if (s_nukePanel != nullptr)
	{
		readNukePanel();
		showNukeLabels();
	}
	const Bool idle = state == GXWorldStreamInterface::STATE_READY || state == GXWorldStreamInterface::STATE_SESSION_READY;
	if (s_search != nullptr) s_search->winEnable(idle && !s_starting);
	if (s_start != nullptr) s_start->winEnable(idle && !s_starting && TheWorldStream->getPlaceCount() > 0);

	if (s_starting)
	{
		// the state as it is now: doStart() above may have just opened the session (OPENING) in this very update
		const GXWorldStreamInterface::State now = TheWorldStream->getState();
		if (now == GXWorldStreamInterface::STATE_SESSION_READY)
		{
			const AsciiString map = TheWorldStream->getBaseMapPath();
			closeScreen();
			setupGameStart(map, DIFFICULTY_NORMAL);
		}
		else if (now != GXWorldStreamInterface::STATE_OPENING)
		{
			s_starting = FALSE;		// the open failed: the status line says why
		}
	}
}

//-------------------------------------------------------------------------------------------------
Bool GXWorldExploreMenuSelected(GameWindow *control)
{
	if (control == nullptr || control != s_button)
		return FALSE;
	openScreen();
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
void GXWorldExploreMenuShutdown()
{
	closeScreen();
	// the button belongs to the main menu's layout and is destroyed with it
	s_button = nullptr;
	s_template = nullptr;
	s_mainParent = nullptr;
}
