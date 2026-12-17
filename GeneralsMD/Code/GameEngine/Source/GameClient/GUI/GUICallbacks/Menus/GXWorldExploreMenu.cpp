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
#include "Common/MessageStream.h"
#include "Common/Money.h"
#include "Common/NameKeyGenerator.h"
#include "Common/PlayerTemplate.h"
#include "Common/RandomValue.h"
#include "Common/SkirmishPreferences.h"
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
#include "GameLogic/GameLogic.h"
#include "GameNetwork/GameInfo.h"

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
static Bool s_startNowShown = FALSE;		///< s_start says START NOW (the world prepared, its middle in)
static GameWindow *s_back = nullptr;
static Int s_shownSerial = -1;
static Bool s_starting = FALSE;								///< Start was pressed: waiting for the first window
static NameKeyType s_buttonID = NAMEKEY_INVALID;

// the settings (kept for the session of the game; GXWorldSettings has the defaults), on four tabs under the place
static GXWorldSettings s_settings;
/// The player's choices (GXEarthSkirmish.cpp takes the look and the dev switches from them)
const GXWorldSettings &GXWorldExploreSettings() { return s_settings; }
enum { TAB_WORLD = 0, TAB_HUMVEE, TAB_CONQUEST, TAB_FRONTLINE, TAB_LOOK, TAB_DEV, TAB_COUNT };
static Int s_tab = TAB_WORLD;
static GameWindow *s_tabs[TAB_COUNT] = {};		///< the tab buttons
static GameWindow *s_pages[TAB_COUNT] = {};		///< each tab's page: a see-through panel, one shown at a time
// WORLD: what the world is made of
static GameWindow *s_grid = nullptr;					///< cycles the window size
static GameWindow *s_layerBuildings = nullptr;
static GameWindow *s_layerRoads = nullptr;
static GameWindow *s_layerTrees = nullptr;		///< cycles OFF / OPTIMIZED / UNLIMITED
static GameWindow *s_horizon = nullptr;			///< the far land past the window (GXHorizon)
static GameWindow *s_traffic = nullptr;			///< civilian cars on the roads
static GameWindow *s_ambience = nullptr;			///< the sounds of the place
static GameWindow *s_farView = nullptr;			///< SATELLITE FROM: 2.6 / 4.5 km
static GameWindow *s_events = nullptr;			///< the events on the map: off / rare / normal / frequent
// HUMVEE: playing as the test vehicle (off: RTS / free camera), and the zombie run that needs it
static GameWindow *s_mode = nullptr;					///< HUMVEE MODE: ON (test vehicle) / OFF (RTS / free camera)
static GameWindow *s_follow = nullptr;				///< the camera follows the test vehicle
static GameWindow *s_keyDriving = nullptr;		///< the arrows drive the followed Humvee
// TIME & LOOK
static GameWindow *s_timeOfDay = nullptr;		///< cycles MAP'S OWN / MORNING / AFTERNOON / EVENING / NIGHT
static GameWindow *s_worldView = nullptr;			///< WORLD: REVEALED / GREY / BLACK
static GameWindow *s_darkLabel = nullptr;
static GameWindow *s_darkSlider = nullptr;		///< 0..100 % darker
static GameWindow *s_haze = nullptr;					///< HAZE: ON / OFF
static GameWindow *s_hazeLabel = nullptr;
static GameWindow *s_hazeSlider = nullptr;		///< 0..100: thin .. thick
static GameWindow *s_clouds = nullptr;				///< cycles CLEAR / FEW / SCATTERED / OVERCAST
// (HUMVEE) the zombie run
static GameWindow *s_zombie = nullptr;				///< ZOMBIE MODE: OFF / ON (turning it on turns the Humvee mode on)
static GameWindow *s_zombieNote = nullptr;
static GameWindow *s_zDifficulty = nullptr;		///< cycles EASY / NORMAL / HARD
static GameWindow *s_zArea = nullptr;				///< cycles 1 KM / 500 M
static GameWindow *s_nukePrice = nullptr;			///< NUKE: $2000 / FREE
static GameWindow *s_capLabel = nullptr;
static GameWindow *s_capSlider = nullptr;			///< the zombies alive at once, in steps of kCapStep
// CONQUEST (GXConquest.cpp): the towns round the start are the enemy's
static GameWindow *s_conquest = nullptr;			///< CONQUEST MODE: ON / OFF (on: the RTS camera, no zombies)
static GameWindow *s_cArmy = nullptr;				///< YOUR ARMY: USA / CHINA / GLA
static GameWindow *s_cEnemy = nullptr;				///< ENEMY: GLA / CHINA / USA / MIXED
static GameWindow *s_cDifficulty = nullptr;		///< EASY / NORMAL / HARD
static GameWindow *s_cStart = nullptr;				///< START: BASE + $5000 / SQUAD + $2000
static GameWindow *s_cRegion = nullptr;			///< REGION: 10 / 15 / 25 / 50 KM
static GameWindow *s_cCounter = nullptr;			///< COUNTERATTACKS: ON / OFF
static GameWindow *s_cCapLabel = nullptr;
static GameWindow *s_cCapSlider = nullptr;		///< the enemy's units at once, in steps of kCapStep
// FRONTLINE (GXFrontLine.cpp): two armies on two front lines across the place, the player plays one unit
static GameWindow *s_front = nullptr;				///< FRONTLINE MODE: ON / OFF
static GameWindow *s_fUnits = nullptr;				///< BATTLE SIZE: 200 / 400 / 700 / 1000
static GameWindow *s_fBases = nullptr;				///< BASES A SIDE: 2..5
static GameWindow *s_fExplore = nullptr;			///< WORLD EXPLORATION: OFF (the fixed battlefield, the AREA) / ON
static GameWindow *s_fNote = nullptr;
static GameWindow *s_fCraters = nullptr;
static GameWindow *s_smallCull = nullptr;
static GameWindow *s_satFields = nullptr;
static GameWindow *s_powerLines = nullptr;
static GameWindow *s_nukeStyle = nullptr;		///< NUKE: CLASSIC / SUCTION (the dozer's nuke, every mode)		///< BATTLE CRATERS: every blast digs into the fixed battlefield
static const Int kFrontUnits[] = { 200, 400, 700, 1000 };
// DEVELOPER
static GameWindow *s_debugOverlay = nullptr;
static GameWindow *s_wireframe = nullptr;
static const Int kCapStep = 50;
static const Int kCapMin = 50, kCapMax = 3000;
static const Int kConquestCapMax = 1000;
// 25: the 4 km world (GXWorldStream.cpp, THE BIG WINDOW); 41 / 51: 6.4 / 8 km (ZeroHourEarth 27/11/2026)
static const Int kGridSizes[] = { 5, 7, 9, 11, 13, 25, 41, 51 };
static const WideChar *const kTabNames[TAB_COUNT] = { L"WORLD", L"HUMVEE", L"CONQUEST", L"FRONTLINE", L"LOOK", L"DEV" };

static void closeScreen();
static void showSliderLabels();

//-------------------------------------------------------------------------------------------------
static void setToggle(GameWindow *button, const WideChar *name, Bool on)
{
	if (button == nullptr)
		return;
	UnicodeString text;
	text.format(L"%ls: %ls", name, on ? L"ON" : L"OFF");
	GadgetButtonSetText(button, text);
}

//-------------------------------------------------------------------------------------------------
static void showSettings()
{
	const Bool vehicle = s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE;
	// the tabs: the open one marked, its page shown
	for (Int t = 0; t < TAB_COUNT; ++t)
	{
		if (s_tabs[t] != nullptr)
		{
			UnicodeString text;
			text.format(t == s_tab ? L"[ %ls ]" : L"%ls", kTabNames[t]);
			GadgetButtonSetText(s_tabs[t], text);
		}
		if (s_pages[t] != nullptr)
			s_pages[t]->winHide(t != s_tab);
	}
	// WORLD
	if (s_grid != nullptr)
	{
		UnicodeString text;
		text.format(L"AREA: %d x %d CHUNKS (%.1f KM)", s_settings.window, s_settings.window, s_settings.window * 0.16f);
		GadgetButtonSetText(s_grid, text);
	}
	setToggle(s_mode, L"HUMVEE MODE", vehicle);
	if (s_layerBuildings != nullptr)
		GadgetButtonSetText(s_layerBuildings, UnicodeString(s_settings.buildingMode == GXWorldSettings::BUILDINGS_OFF ? L"BUILDINGS: OFF" :
			s_settings.buildingMode == GXWorldSettings::BUILDINGS_NEAR ? L"BUILDINGS: NEAR" : L"BUILDINGS: WHOLE AREA"));
	setToggle(s_layerRoads, L"ROADS", s_settings.roads);
	if (s_layerTrees != nullptr)
		GadgetButtonSetText(s_layerTrees, UnicodeString(s_settings.treeMode == GXWorldSettings::TREES_OFF ? L"TREES: OFF" :
			s_settings.treeMode == GXWorldSettings::TREES_UNLIMITED ? L"TREES: UNLIMITED" : L"TREES: OPTIMIZED"));
	setToggle(s_horizon, L"HORIZON (650 KM)", s_settings.horizon);
	setToggle(s_traffic, L"TRAFFIC", s_settings.traffic && s_settings.roads);
	if (s_traffic != nullptr) s_traffic->winEnable(s_settings.roads);
	setToggle(s_ambience, L"AMBIENT SOUNDS", s_settings.ambience);
	if (s_farView != nullptr)
		GadgetButtonSetText(s_farView, UnicodeString(s_settings.farViewHigh ? L"SATELLITE FROM: 4.5 KM" : L"SATELLITE FROM: 2.6 KM"));
	if (s_nukeStyle != nullptr)
		GadgetButtonSetText(s_nukeStyle, UnicodeString(s_settings.nukeStyle == GXWorldSettings::NUKE_SUCTION ? L"NUKE: SUCTION" : L"NUKE: CLASSIC"));
	if (s_events != nullptr)
	{
		static const WideChar *const freq[] = { L"OFF", L"RARE", L"NORMAL", L"FREQUENT" };
		const Int f = s_settings.mapEvents >= 0 && s_settings.mapEvents <= 3 ? s_settings.mapEvents : 2;
		UnicodeString text;
		text.format(L"EVENTS: %ls", freq[f]);
		GadgetButtonSetText(s_events, text);
		s_events->winEnable(!s_settings.frontLineMode && !(s_settings.zombieMode && s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE));
	}
	setToggle(s_follow, L"CAMERA FOLLOWS HUMVEE", s_settings.followCamera);
	setToggle(s_keyDriving, L"ARROW KEYS DRIVE", s_settings.keyDriving);
	if (s_follow != nullptr) s_follow->winEnable(vehicle);
	if (s_keyDriving != nullptr) s_keyDriving->winEnable(vehicle);
	// TIME & LOOK
	if (s_timeOfDay != nullptr)
	{
		static const WideChar *const names[] = { L"THE MAP'S OWN", L"MORNING", L"AFTERNOON", L"EVENING", L"NIGHT" };
		const Int t = s_settings.timeOfDay >= 0 && s_settings.timeOfDay <= 4 ? s_settings.timeOfDay : 0;
		UnicodeString text;
		text.format(L"TIME OF DAY: %ls", names[t]);
		GadgetButtonSetText(s_timeOfDay, text);
	}
	if (s_worldView != nullptr)
		GadgetButtonSetText(s_worldView, UnicodeString(s_settings.worldView == GXWorldSettings::VIEW_GREY ? L"WORLD: GREY (FOG)" :
			s_settings.worldView == GXWorldSettings::VIEW_BLACK ? L"WORLD: BLACK (UNEXPLORED)" : L"WORLD: REVEALED"));
	setToggle(s_haze, L"HAZE", s_settings.haze);
	if (s_hazeSlider != nullptr)
		s_hazeSlider->winEnable(s_settings.haze);
	if (s_clouds != nullptr)
	{
		static const WideChar *const names[] = { L"CLEAR", L"FEW", L"SCATTERED", L"OVERCAST" };
		UnicodeString text;
		text.format(L"CLOUDS: %ls", names[s_settings.clouds >= 0 && s_settings.clouds <= 3 ? s_settings.clouds : 2]);
		GadgetButtonSetText(s_clouds, text);
	}
	// ZOMBIE MODE
	setToggle(s_zombie, L"ZOMBIE MODE", s_settings.zombieMode && vehicle);
	if (s_zombieNote != nullptr)
		GadgetStaticTextSetText(s_zombieNote, UnicodeString(vehicle ? L"Zombies leave the houses near you; kills pay for upgrades." :
			L"Off: RTS / free camera. Zombie mode turns the Humvee on."));
	if (s_capSlider != nullptr)
		s_capSlider->winEnable(vehicle && s_settings.zombieMode);
	{
		const Bool zombies = vehicle && s_settings.zombieMode;
		static const WideChar *const diff[] = { L"EASY", L"NORMAL", L"HARD" };
		const Int d = s_settings.zombieDifficulty >= 0 && s_settings.zombieDifficulty <= 2 ? s_settings.zombieDifficulty : 1;
		UnicodeString text;
		if (s_zDifficulty != nullptr)
		{
			text.format(L"DIFFICULTY: %ls", diff[d]);
			GadgetButtonSetText(s_zDifficulty, text);
			s_zDifficulty->winEnable(zombies);
		}
		if (s_zArea != nullptr)
		{
			// ZeroHourEarth 23/11/2026: the zombie run has no areas any more (a town holds its residents): the button is hidden
			s_zArea->winHide(TRUE);
		}
		if (s_nukePrice != nullptr)
		{
			GadgetButtonSetText(s_nukePrice, UnicodeString(s_settings.nukeFree ? L"NUKE: FREE" : L"NUKE: $2000"));
			s_nukePrice->winEnable(zombies);
		}
	}
	// CONQUEST
	{
		const Bool on = s_settings.conquestMode;
		static const WideChar *const armies[] = { L"USA", L"CHINA", L"GLA" };
		static const WideChar *const enemies[] = { L"GLA", L"CHINA", L"USA", L"MIXED" };
		static const WideChar *const diff[] = { L"EASY", L"NORMAL", L"HARD" };
		UnicodeString text;
		setToggle(s_conquest, L"CONQUEST MODE", on);
		if (s_cArmy != nullptr) { text.format(L"YOUR ARMY: %ls", armies[s_settings.conquestArmy % 3]); GadgetButtonSetText(s_cArmy, text); s_cArmy->winEnable(on); }
		if (s_cEnemy != nullptr) { text.format(L"ENEMY: %ls", enemies[s_settings.conquestEnemy % 4]); GadgetButtonSetText(s_cEnemy, text); s_cEnemy->winEnable(on); }
		if (s_cDifficulty != nullptr) { text.format(L"DIFFICULTY: %ls", diff[s_settings.conquestDifficulty % 3]); GadgetButtonSetText(s_cDifficulty, text); s_cDifficulty->winEnable(on); }
		if (s_cStart != nullptr)
		{
			GadgetButtonSetText(s_cStart, UnicodeString(s_settings.conquestStart == GXWorldSettings::START_SQUAD ? L"START: SQUAD + $2000" : L"START: BASE + $5000"));
			s_cStart->winEnable(on);
		}
		if (s_cRegion != nullptr) { text.format(L"REGION: %d KM", s_settings.conquestRegionKm); GadgetButtonSetText(s_cRegion, text); s_cRegion->winEnable(on); }
		setToggle(s_cCounter, L"COUNTERATTACKS", s_settings.conquestCounter);
		if (s_cCounter != nullptr) s_cCounter->winEnable(on);
		if (s_cCapSlider != nullptr) s_cCapSlider->winEnable(on);
	}
	// FRONTLINE
	{
		const Bool on = s_settings.frontLineMode;
		UnicodeString text;
		setToggle(s_front, L"FRONTLINE MODE", on);
		if (s_fUnits != nullptr)
		{
			text.format(L"BATTLE SIZE: %d UNITS%ls", s_settings.frontLineUnits, s_settings.frontLineUnits >= 1000 ? L" (STRONG PC)" : L"");
			GadgetButtonSetText(s_fUnits, text);
			s_fUnits->winEnable(on);
		}
		if (s_fBases != nullptr)
		{
			text.format(L"BASES A SIDE: %d", s_settings.frontLineBases);
			GadgetButtonSetText(s_fBases, text);
			s_fBases->winEnable(on);
		}
		setToggle(s_fExplore, L"WORLD EXPLORATION", s_settings.frontLineExplore);
		if (s_fExplore != nullptr) s_fExplore->winEnable(on);
		setToggle(s_fCraters, L"CRATERS", s_settings.battleCraters);	// (the DEV page: every mode - 6/12/2026)
		setToggle(s_smallCull, L"SKIP TINY FAR OBJECTS", s_settings.smallCull);
		setToggle(s_satFields, L"SATELLITE GROUND", s_settings.satFields);
		setToggle(s_powerLines, L"POWER LINES", s_settings.powerLines);
		if (s_fNote != nullptr)
		{
			UnicodeString note;
			const Real km = (s_settings.window < 25 ? 25 : s_settings.window) * 0.16f;
			if (s_settings.frontLineExplore) note = L"The world streams on: the battle is the same, keep the size lower.";
			else note.format(L"A %.1f x %.1f km battlefield (WORLD tab: AREA) round the place you pick - its middle is the objective.", km, km);
			GadgetStaticTextSetText(s_fNote, note);
		}
	}
	// DEVELOPER
	setToggle(s_debugOverlay, L"DEBUG OVERLAY", s_settings.debugOverlay);
	setToggle(s_wireframe, L"WIREFRAME", s_settings.wireframe);
	showSliderLabels();
}

//-------------------------------------------------------------------------------------------------
static void showSliderLabels()
{
	if (s_darkLabel != nullptr)
	{
		UnicodeString text;
		text.format(L"Darkness: %d%% (the HUD stays bright)", s_settings.darkness);
		GadgetStaticTextSetText(s_darkLabel, text);
	}
	if (s_hazeLabel != nullptr)
	{
		UnicodeString text;
		if (s_settings.haze)
			text.format(L"Haze %d%%: all haze at %.0f km", s_settings.hazeStrength, s_settings.hazeVisibilityMetres() / 1000.0f);
		else
			text = L"Haze off: clear air";
		GadgetStaticTextSetText(s_hazeLabel, text);
	}
	if (s_capLabel != nullptr)
	{
		UnicodeString text;
		text.format(L"Zombies alive at once: %d", s_settings.zombieCap);
		GadgetStaticTextSetText(s_capLabel, text);
	}
	if (s_cCapLabel != nullptr)
	{
		UnicodeString text;
		text.format(L"Enemy units at once: %d", s_settings.conquestEnemyCap);
		GadgetStaticTextSetText(s_cCapLabel, text);
	}
}

//-------------------------------------------------------------------------------------------------
static void readSettings()
{
	// the toggles change s_settings when pressed (screenSystem); only the sliders are read
	s_settings.trees = s_settings.treeMode != GXWorldSettings::TREES_OFF;
	s_settings.buildings = s_settings.buildingMode != GXWorldSettings::BUILDINGS_OFF;
	if (s_darkSlider) s_settings.darkness = GadgetSliderGetPosition(s_darkSlider);
	if (s_hazeSlider) s_settings.hazeStrength = GadgetSliderGetPosition(s_hazeSlider);
	if (s_capSlider) s_settings.zombieCap = GadgetSliderGetPosition(s_capSlider) * kCapStep;
	if (s_settings.zombieCap < kCapMin) s_settings.zombieCap = kCapMin;
	if (s_settings.zombieCap > kCapMax) s_settings.zombieCap = kCapMax;
	if (s_cCapSlider) s_settings.conquestEnemyCap = GadgetSliderGetPosition(s_cCapSlider) * kCapStep;
	if (s_settings.conquestEnemyCap < kCapMin) s_settings.conquestEnemyCap = kCapMin;
	if (s_settings.conquestEnemyCap > kConquestCapMax) s_settings.conquestEnemyCap = kConquestCapMax;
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
		s_settings.buildingMode = GXWorldSettings::BUILDINGS_OFF;
	// ZHE_FARBUILDINGS=0: the town only round the camera (no models past it)
	if ((v = getenv("ZHE_FARBUILDINGS")) != nullptr && v[0] == '0' && s_settings.buildingMode == GXWorldSettings::BUILDINGS_FAR)
		s_settings.buildingMode = GXWorldSettings::BUILDINGS_NEAR;
	s_settings.buildings = s_settings.buildingMode != GXWorldSettings::BUILDINGS_OFF;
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
	// ZHE_HORIZON=0|1: the far land past the window
	if ((v = getenv("ZHE_HORIZON")) != nullptr && v[0] != '\0')
		s_settings.horizon = v[0] != '0';
	// ZHE_MENUTAB=world|humvee|look|dev: the tab the screen opens on (a test aid for pictures of it)
	if ((v = getenv("ZHE_MENUTAB")) != nullptr && v[0] != '\0')
		s_tab = v[0] == 'h' ? TAB_HUMVEE : v[0] == 'c' ? TAB_CONQUEST : v[0] == 'f' ? TAB_FRONTLINE : v[0] == 'l' ? TAB_LOOK : v[0] == 'd' ? TAB_DEV : TAB_WORLD;
	// ZHE_CONQUEST=1  ZHE_CARMY=usa|china|gla  ZHE_CENEMY=gla|china|usa|mixed  ZHE_CSTART=base|squad  ZHE_CREGION=<km>
	// ZHE_CDIFF=easy|normal|hard (the conquest mode, for tests)
	if ((v = getenv("ZHE_CONQUEST")) != nullptr && v[0] != '\0')
	{
		s_settings.conquestMode = v[0] == '1';
		if (s_settings.conquestMode) { s_settings.zombieMode = FALSE; s_settings.spawnMode = GXWorldSettings::SPAWN_FREE_CAMERA; }
	}
	if ((v = getenv("ZHE_CARMY")) != nullptr && v[0] != '\0')
		s_settings.conquestArmy = (v[0] == 'c' || v[0] == 'C') ? GXWorldSettings::ARMY_CHINA : (v[0] == 'g' || v[0] == 'G') ? GXWorldSettings::ARMY_GLA : GXWorldSettings::ARMY_USA;
	if ((v = getenv("ZHE_CENEMY")) != nullptr && v[0] != '\0')
		s_settings.conquestEnemy = (v[0] == 'c' || v[0] == 'C') ? GXWorldSettings::ENEMY_CHINA : (v[0] == 'u' || v[0] == 'U') ? GXWorldSettings::ENEMY_USA :
			(v[0] == 'm' || v[0] == 'M') ? GXWorldSettings::ENEMY_MIXED : GXWorldSettings::ENEMY_GLA;
	if ((v = getenv("ZHE_CSTART")) != nullptr && v[0] != '\0')
		s_settings.conquestStart = (v[0] == 's' || v[0] == 'S') ? GXWorldSettings::START_SQUAD : GXWorldSettings::START_BASE;
	if ((v = getenv("ZHE_CREGION")) != nullptr && atoi(v) > 0)
		s_settings.conquestRegionKm = atoi(v);
	if ((v = getenv("ZHE_CDIFF")) != nullptr && v[0] != '\0')
		s_settings.conquestDifficulty = (v[0] == 'e' || v[0] == 'E') ? GXWorldSettings::Z_EASY : (v[0] == 'h' || v[0] == 'H') ?
			GXWorldSettings::Z_HARD : GXWorldSettings::Z_NORMAL;
	// ZHE_FRONTLINE=1  ZHE_FLUNITS=<n>  ZHE_FLBASES=2..5  ZHE_FLEXPLORE=0|1 (the FrontLine, for tests)
	if ((v = getenv("ZHE_FRONTLINE")) != nullptr && v[0] != '\0')
	{
		s_settings.frontLineMode = v[0] == '1';
		if (s_settings.frontLineMode) { s_settings.zombieMode = FALSE; s_settings.conquestMode = FALSE; s_settings.spawnMode = GXWorldSettings::SPAWN_FREE_CAMERA; }
	}
	if ((v = getenv("ZHE_FLUNITS")) != nullptr && atoi(v) > 0)
		s_settings.frontLineUnits = atoi(v) < 40 ? 40 : atoi(v) > 2000 ? 2000 : atoi(v);
	if ((v = getenv("ZHE_FLBASES")) != nullptr && atoi(v) > 0)
		s_settings.frontLineBases = atoi(v) < 2 ? 2 : atoi(v) > 5 ? 5 : atoi(v);
	// ZHE_EVENTS=0..3 (the events on the map: off, rare, normal, frequent)
	if ((v = getenv("ZHE_EVENTS")) != nullptr && v[0] >= '0' && v[0] <= '3')
		s_settings.mapEvents = v[0] - '0';
	if ((v = getenv("ZHE_FLEXPLORE")) != nullptr && v[0] != '\0')
		s_settings.frontLineExplore = v[0] == '1';
	// ZHE_FLCRATERS=0|1: the battle's craters in the ground
	if ((v = getenv("ZHE_FLCRATERS")) != nullptr && v[0] != '\0')
		s_settings.battleCraters = v[0] == '1';
	// ZHE_SMALLCULL=0|1: the tiny far models skipped (W3DScene)
	if ((v = getenv("ZHE_SMALLCULL")) != nullptr && v[0] != '\0')
		s_settings.smallCull = v[0] == '1';
	// ZHE_SATFIELDS=0|1: the fields coloured by the satellite (TerrainTex GXGround_Sat*)
	if ((v = getenv("ZHE_SATFIELDS")) != nullptr && v[0] != '\0')
		s_settings.satFields = v[0] == '1';
	// ZHE_POWERLINES=0|1: the power lines (pylons, poles, wires)
	if ((v = getenv("ZHE_POWERLINES")) != nullptr && v[0] != '\0')
		s_settings.powerLines = v[0] == '1';
	// ZHE_FARVIEW_HIGH=0|1: SATELLITE FROM 2.6 / 4.5 km
	if ((v = getenv("ZHE_FARVIEW_HIGH")) != nullptr && v[0] != '\0')
		s_settings.farViewHigh = v[0] == '1';
	// ZHE_NUKESTYLE=classic|suction (or 0|1): the dozer's nuke's look
	if ((v = getenv("ZHE_NUKESTYLE")) != nullptr && v[0] != '\0')
		s_settings.nukeStyle = (v[0] == 's' || v[0] == 'S' || v[0] == '1') ? GXWorldSettings::NUKE_SUCTION : GXWorldSettings::NUKE_CLASSIC;
	// ZHE_TIMEOFDAY=map|morning|afternoon|evening|night
	if ((v = getenv("ZHE_TIMEOFDAY")) != nullptr && v[0] != '\0')
		s_settings.timeOfDay = (v[0] == 'm' && v[1] == 'o') ? 1 : v[0] == 'a' ? 2 : v[0] == 'e' ? 3 : v[0] == 'n' ? 4 : 0;
	// ZHE_TRAFFIC=0|1: civilian cars on the roads; ZHE_AMBIENCE=0|1: the sounds of the place
	if ((v = getenv("ZHE_TRAFFIC")) != nullptr && v[0] != '\0')
		s_settings.traffic = v[0] != '0';
	if ((v = getenv("ZHE_AMBIENCE")) != nullptr && v[0] != '\0')
		s_settings.ambience = v[0] != '0';
	// ZHE_ZDIFF=easy|normal|hard  ZHE_NUKEFREE=0|1  ZHE_ZAREA=<metres> (the zombie run; any size for a test)
	if ((v = getenv("ZHE_ZDIFF")) != nullptr && v[0] != '\0')
		s_settings.zombieDifficulty = (v[0] == 'e' || v[0] == 'E') ? GXWorldSettings::Z_EASY : (v[0] == 'h' || v[0] == 'H') ?
			GXWorldSettings::Z_HARD : GXWorldSettings::Z_NORMAL;
	if ((v = getenv("ZHE_NUKEFREE")) != nullptr && v[0] != '\0')
		s_settings.nukeFree = v[0] == '1';
	if ((v = getenv("ZHE_ZAREA")) != nullptr && atoi(v) >= 100)
		s_settings.zombieAreaMetres = atoi(v);
	// ZHE_CLOUDCOVER=clear|few|scattered|overcast (ZHE_CLOUDS=0 turns the clouds off in the renderer itself)
	if ((v = getenv("ZHE_CLOUDCOVER")) != nullptr && v[0] != '\0')
		s_settings.clouds = v[0] == 'c' || v[0] == '0' ? 0 : v[0] == 'f' || v[0] == '1' ? 1 : v[0] == 'o' || v[0] == '3' ? 3 : v[0] == 's' || v[0] == '2' ? 2 : 1;
	// ZHE_HAZE=off|<0..100>: the haze off, or on at that strength
	if ((v = getenv("ZHE_HAZE")) != nullptr && v[0] != '\0')
	{
		s_settings.haze = !(v[0] == 'o' || v[0] == 'O');
		if (s_settings.haze)
			s_settings.hazeStrength = atoi(v) < 0 ? 0 : atoi(v) > 100 ? 100 : atoi(v);
	}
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
static Bool s_askFamous = FALSE;		// the list is empty: ask for the famous places once the server is there
static Bool s_reopen = FALSE;			// TRAVEL (GXWorldStream.cpp): the main menu opens this screen by itself

void GXWorldExploreReopen() { s_reopen = TRUE; }

// (17/12/2026) SKIRMISH from the world (GXEarthSkirmish.cpp): after its match, back into the world at the same place
static Int s_returnStep = 0;				// 1 the main menu, 2 the screen open: search, 3 the answer: in
static Int s_returnSerial = -1;
static GXWorldPlace s_returnPlace;

void GXWorldExploreReturn(const GXWorldPlace &place)
{
	s_returnPlace = place;
	s_returnStep = 1;
}

static void doSearch()
{
	s_askFamous = FALSE;
	if (TheWorldStream == nullptr || s_entry == nullptr || s_starting)
		return;
	UnicodeString query = GadgetTextEntryGetText(s_entry);
	query.trim();
	TheWorldStream->search(query);		// (12/12/2026: empty - the famous places, worldserver/famous.py)
}

//-------------------------------------------------------------------------------------------------
/** GeneralsX @feature ZeroHourEarth 12/12/2026 THE SKIRMISH (the prototype: ZHE_SKIRMISH=1, HANDOFF/SKIRMISH.md). The
match's lobby, without its screen: the player (USA) on the map's first start, the stock medium AI (China) on the second,
10 000 each. The main menu fades out and then starts it (GXWorldExploreStartSkirmish, from MainMenu's doGameStart).
	ZHE_SKIRMISH_ARMY / ZHE_SKIRMISH_ENEMY=<PlayerTemplate>  ZHE_SKIRMISH_AI=easy|medium|hard  ZHE_SKIRMISH_MONEY=<n> */
static Bool s_skirmishPending = FALSE;

static Bool skirmishWanted()
{
	const char *v = getenv("ZHE_SKIRMISH");
	return v != nullptr && v[0] == '1';
}

static Int armyFromEnvironment(const char *name, const char *otherwise)
{
	const char *v = getenv(name);
	const Int wanted = v != nullptr && v[0] != '\0' ? ThePlayerTemplateStore->getTemplateNumByName(AsciiString(v)) : -1;
	return wanted >= 0 ? wanted : ThePlayerTemplateStore->getTemplateNumByName(AsciiString(otherwise));
}

static void prepareSkirmish(const AsciiString &map)
{
	// as the skirmish screen opens its lobby (SkirmishGameOptionsMenuInit)
	if (TheSkirmishGameInfo == nullptr)
		TheSkirmishGameInfo = NEW SkirmishGameInfo;
	else if (TheSkirmishGameInfo->isInGame())
		TheSkirmishGameInfo->endGame();
	TheSkirmishGameInfo->init();
	TheSkirmishGameInfo->clearSlotList();
	TheSkirmishGameInfo->reset();
	TheSkirmishGameInfo->setLocalIP(TheSkirmishGameInfo->getSlot(0)->getIP());
	TheSkirmishGameInfo->enterGame();

	SkirmishPreferences prefs;
	GameSlot player;
	player.setState(SLOT_PLAYER, prefs.getUserName());
	player.setPlayerTemplate(armyFromEnvironment("ZHE_SKIRMISH_ARMY", "FactionAmerica"));
	player.setStartPos(0);
	TheSkirmishGameInfo->setSlot(0, player);

	const char *ai = getenv("ZHE_SKIRMISH_AI");
	GameSlot enemy;
	enemy.setState(ai != nullptr && ai[0] == 'e' ? SLOT_EASY_AI : ai != nullptr && ai[0] == 'h' ? SLOT_BRUTAL_AI : SLOT_MED_AI);
	enemy.setPlayerTemplate(armyFromEnvironment("ZHE_SKIRMISH_ENEMY", "FactionChina"));
	enemy.setStartPos(1);
	TheSkirmishGameInfo->setSlot(1, enemy);

	const char *money = getenv("ZHE_SKIRMISH_MONEY");
	Money cash;
	cash.deposit(money != nullptr && atoi(money) > 0 ? (UnsignedInt)atoi(money) : 10000u, FALSE, FALSE);
	TheSkirmishGameInfo->setStartingCash(cash);
	TheSkirmishGameInfo->setMap(map);
	s_skirmishPending = TRUE;
}

/** The menu has faded out: the match, if one waits (FALSE: none, an ordinary game start). */
Bool GXWorldExploreStartSkirmish()
{
	if (!s_skirmishPending || TheSkirmishGameInfo == nullptr)
		return FALSE;
	s_skirmishPending = FALSE;
	TheWritableGlobalData->m_pendingFile.clear();
	TheWritableGlobalData->m_mapName = TheSkirmishGameInfo->getMap();
	TheSkirmishGameInfo->stampAiColours();
	TheSkirmishGameInfo->startGame(0);
	InitRandom(TheSkirmishGameInfo->getSeed());
	GameMessage *msg = TheMessageStream->appendMessage(GameMessage::MSG_NEW_GAME);
	msg->appendIntegerArgument(GAME_SKIRMISH);
	msg->appendIntegerArgument(DIFFICULTY_NORMAL);		// (each AI has its own)
	msg->appendIntegerArgument(0);
	msg->appendIntegerArgument(LOGICFRAMES_PER_SECOND);	// the game speed: normal (GameLogic::onNewGame)
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
static void doStart()
{
	if (TheWorldStream == nullptr || s_list == nullptr)
		return;
	if (s_starting)
	{
		// (11/12/2026) START NOW: in with what is in, the rest comes while it runs
		if (TheWorldStream->canStartNow())
			TheWorldStream->startNow();
		return;
	}
	Int selected = -1;
	GadgetListBoxGetSelected(s_list, &selected);
	if (selected < 0 || selected >= TheWorldStream->getPlaceCount())
		return;
	readSettings();
	s_settings.skirmishMode = skirmishWanted();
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
				// zombies need the Humvee: turning the mode on picks it
				const Bool on = !(s_settings.zombieMode && s_settings.spawnMode == GXWorldSettings::SPAWN_VEHICLE);
				s_settings.zombieMode = on;
				if (on)
				{
					s_settings.spawnMode = GXWorldSettings::SPAWN_VEHICLE;
					s_settings.conquestMode = FALSE;
					s_settings.frontLineMode = FALSE;
				}
				showSettings();
			}
			else if (control == s_conquest)
			{
				// the conquest is an RTS game: the free camera, no zombies
				s_settings.conquestMode = !s_settings.conquestMode;
				if (s_settings.conquestMode)
				{
					s_settings.zombieMode = FALSE;
					s_settings.frontLineMode = FALSE;
					s_settings.spawnMode = GXWorldSettings::SPAWN_FREE_CAMERA;
				}
				showSettings();
			}
			else if (control == s_front)
			{
				// the FrontLine: the free camera, no zombies, no conquest
				s_settings.frontLineMode = !s_settings.frontLineMode;
				if (s_settings.frontLineMode)
				{
					s_settings.zombieMode = FALSE;
					s_settings.conquestMode = FALSE;
					s_settings.spawnMode = GXWorldSettings::SPAWN_FREE_CAMERA;
				}
				showSettings();
			}
			else if (control == s_fUnits)
			{
				Int next = kFrontUnits[0];
				for (Int i = 0; i < (Int)ARRAY_SIZE(kFrontUnits); ++i)
					if (kFrontUnits[i] == s_settings.frontLineUnits)
						next = kFrontUnits[(i + 1) % ARRAY_SIZE(kFrontUnits)];
				s_settings.frontLineUnits = next;
				showSettings();
			}
			else if (control == s_fBases) { s_settings.frontLineBases = s_settings.frontLineBases >= 5 ? 2 : s_settings.frontLineBases + 1; showSettings(); }
			else if (control == s_fExplore) { s_settings.frontLineExplore = !s_settings.frontLineExplore; showSettings(); }
			else if (control == s_fCraters) { s_settings.battleCraters = !s_settings.battleCraters; showSettings(); }
			else if (control == s_smallCull) { s_settings.smallCull = !s_settings.smallCull; showSettings(); }
			else if (control == s_satFields) { s_settings.satFields = !s_settings.satFields; showSettings(); }
			else if (control == s_powerLines) { s_settings.powerLines = !s_settings.powerLines; showSettings(); }
			else if (control == s_nukeStyle) { s_settings.nukeStyle = s_settings.nukeStyle == GXWorldSettings::NUKE_SUCTION ? GXWorldSettings::NUKE_CLASSIC : GXWorldSettings::NUKE_SUCTION; showSettings(); }
			else if (control == s_cArmy) { s_settings.conquestArmy = (s_settings.conquestArmy + 1) % 3; showSettings(); }
			else if (control == s_cEnemy) { s_settings.conquestEnemy = (s_settings.conquestEnemy + 1) % 4; showSettings(); }
			else if (control == s_cDifficulty) { s_settings.conquestDifficulty = (s_settings.conquestDifficulty + 1) % 3; showSettings(); }
			else if (control == s_cStart) { s_settings.conquestStart = 1 - s_settings.conquestStart; showSettings(); }
			else if (control == s_cRegion)
			{
				// ZeroHourEarth 27/11/2026: 50 km (the owner) - 48 towns, the map's picture 2048 px
				s_settings.conquestRegionKm = s_settings.conquestRegionKm < 15 ? 15 : s_settings.conquestRegionKm < 25 ? 25 :
					s_settings.conquestRegionKm < 50 ? 50 : 10;
				showSettings();
			}
			else if (control == s_cCounter) { s_settings.conquestCounter = !s_settings.conquestCounter; showSettings(); }
			else if (control == s_zDifficulty)
			{
				s_settings.zombieDifficulty = (s_settings.zombieDifficulty + 1) % 3;
				showSettings();
			}
			else if (control == s_zArea)
			{
				s_settings.zombieAreaMetres = s_settings.zombieAreaMetres >= 1000 ? 500 : 1000;
				showSettings();
			}
			else if (control == s_nukePrice)
			{
				s_settings.nukeFree = !s_settings.nukeFree;
				showSettings();
			}
			else if (control == s_worldView)
			{
				s_settings.worldView = (s_settings.worldView + 1) % 3;
				showSettings();
			}
			else if (control == s_clouds)
			{
				s_settings.clouds = (s_settings.clouds + 1) % 4;
				showSettings();
			}
			else if (control == s_timeOfDay)
			{
				s_settings.timeOfDay = (s_settings.timeOfDay + 1) % 5;
				showSettings();
			}
			else if (control == s_back)
			{
				if (TheWorldStream != nullptr)
					TheWorldStream->cancel();
				closeScreen();
			}
			else
			{
				// a tab, or one of the ON / OFF toggles
				for (Int t = 0; t < TAB_COUNT; ++t)
					if (control == s_tabs[t])
						s_tab = t;
				if (control == s_layerBuildings)
				{
					s_settings.buildingMode = (s_settings.buildingMode + 1) % 3;
					s_settings.buildings = s_settings.buildingMode != GXWorldSettings::BUILDINGS_OFF;
				}
				else if (control == s_layerRoads) s_settings.roads = !s_settings.roads;
				else if (control == s_horizon) s_settings.horizon = !s_settings.horizon;
				else if (control == s_haze) s_settings.haze = !s_settings.haze;
				else if (control == s_traffic) s_settings.traffic = !s_settings.traffic;
				else if (control == s_ambience) s_settings.ambience = !s_settings.ambience;
				else if (control == s_farView) s_settings.farViewHigh = !s_settings.farViewHigh;
				else if (control == s_events) s_settings.mapEvents = (s_settings.mapEvents + 1) % 4;
				else if (control == s_follow) s_settings.followCamera = !s_settings.followCamera;
				else if (control == s_keyDriving) s_settings.keyDriving = !s_settings.keyDriving;
				else if (control == s_debugOverlay) s_settings.debugOverlay = !s_settings.debugOverlay;
				else if (control == s_wireframe) s_settings.wireframe = !s_settings.wireframe;
				readSettings();
				showSettings();
			}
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

	// in the 800 x 600 authoring space (CodeGuiScale*), centred; the retail-look controls take the game's own art and
	// fonts, which follow the resolution (the plain ones kept an 11-point face: tiny at 4K)
	const Int pad = CodeGuiScaleX(18);
	const Int gap = CodeGuiScaleY(6);
	const Int row = CodeGuiAtLeast(CodeGuiScaleY(26), 22);
	const Int textPt = CodeGuiAtLeast(CodeGuiScaleY(10), 11);
	const Int listH = CodeGuiScaleY(112);
	const Int pageH = 5 * (row + gap);
	const Int top = CodeGuiScaleY(12), bottom = CodeGuiScaleY(16);
	// as tall as what is in it: title, question, search, places, tabs, page, status, buttons
	const Int w = CodeGuiScaleX(600);
	const Int h = top + (row + gap) + row + (row + gap) + listH + 2 * gap + (row + gap) + pageH + gap + (row + gap) + row + bottom;
	const Int x = (CodeGuiScreenW() - w) / 2, y = (CodeGuiScreenH() - h) / 2;
	s_screen = CodeGuiPanel(nullptr, x, y, w, h, screenSystem, "GXWorldExplore:Screen", WIN_STATUS_ABOVE);
	if (s_screen == nullptr)
		return;
	Int cy = top;
	CodeGuiLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"WORLD EXPLORATION", TRUE, CodeGuiAtLeast(CodeGuiScaleY(15), 16), TRUE);
	cy += row + gap;
	CodeGuiRetailLabel(s_screen, pad, cy, w - 2 * pad, row, nullptr, L"Type a town, a street or a mountain - or pick a famous place below:");
	cy += row;
	const Int searchW = CodeGuiScaleX(120);
	s_entry = CodeGuiRetailTextEntry(s_screen, pad, cy, w - 2 * pad - searchW - gap, row, "GXWorldExplore:Query", 120);
	s_search = CodeGuiRetailButton(s_screen, w - pad - searchW, cy, searchW, row, "GXWorldExplore:Search", L"SEARCH");
	cy += row + gap;
	s_list =CodeGuiListbox(s_screen, pad, cy, w - 2 * pad, listH, "GXWorldExplore:Places", 12, FALSE, TRUE, textPt);
	cy += listH + 2 * gap;

	// the tabs, and under them the page of the open one
	const Int tabW = (w - 2 * pad - (TAB_COUNT - 1) * gap) / TAB_COUNT;
	static const char *const tabIds[TAB_COUNT] = { "GXWorldExplore:TabWorld", "GXWorldExplore:TabHumvee", "GXWorldExplore:TabConquest", "GXWorldExplore:TabFront", "GXWorldExplore:TabLook", "GXWorldExplore:TabDev" };
	for (Int t = 0; t < TAB_COUNT; ++t)
		s_tabs[t] = CodeGuiRetailButton(s_screen, pad + t * (tabW + gap), cy, tabW, row, tabIds[t], kTabNames[t]);
	cy += row + gap;
	static const char *const pageIds[TAB_COUNT] = { "GXWorldExplore:PageWorld", "GXWorldExplore:PageHumvee", "GXWorldExplore:PageConquest", "GXWorldExplore:PageFront", "GXWorldExplore:PageLook", "GXWorldExplore:PageDev" };
	for (Int t = 0; t < TAB_COUNT; ++t)
		s_pages[t] = CodeGuiPanel(s_screen, 0, cy, w, pageH, screenSystem, pageIds[t], WIN_STATUS_SEE_THRU);
	const Int half = (w - 2 * pad - gap) / 2, col2 = pad + half + gap;
	auto at = [&](Int r) { return r * (row + gap); };

	// WORLD: what the world is made of
	GameWindow *p = s_pages[TAB_WORLD];
	s_grid = CodeGuiRetailButton(p, pad, at(0), w - 2 * pad, row, "GXWorldExplore:Grid", L"AREA",
		L"Chunks a side of the streamed area (one chunk = 160 m). A bigger area costs memory and shift time.");
	s_layerBuildings = CodeGuiRetailButton(p, pad, at(1), half, row, "GXWorldExplore:Buildings", L"BUILDINGS",
		L"Near: the town only around the camera. Whole area: past that, out to the area's edge, its buildings stand as models (slower on weak devices).");
	s_layerRoads = CodeGuiRetailButton(p, col2, at(1), half, row, "GXWorldExplore:Roads", L"ROADS");
	s_layerTrees = CodeGuiRetailButton(p, pad, at(2), half, row, "GXWorldExplore:Trees", L"TREES",
		L"Optimized: every tree near the camera, a third of them farther out. Unlimited: every tree and bush of the area (slower).");
	s_horizon = CodeGuiRetailButton(p, col2, at(2), half, row, "GXWorldExplore:Horizon", L"HORIZON",
		L"The real land past the streamed area, out to about 40 km: hills and valleys in their colours, bluer far away.");
	s_traffic = CodeGuiRetailButton(p, pad, at(3), half, row, "GXWorldExplore:Traffic", L"TRAFFIC",
		L"Civilian cars drive the roads around the camera, on the right-hand lane, and people walk the footways.");
	s_ambience = CodeGuiRetailButton(p, col2, at(3), half, row, "GXWorldExplore:Ambience", L"AMBIENT SOUNDS",
		L"The sounds of the place around the camera: water, meadows, dogs in town, owls at night, wind up high.");
	s_events = CodeGuiRetailButton(p, pad, at(4), half, row, "GXWorldExplore:Events", L"EVENTS",
		L"Every few minutes something happens near you: a downed pilot to reach, an enemy convoy to stop, a SCUD to destroy. Not in the FrontLine nor the zombie run.");
	s_farView = CodeGuiRetailButton(p, col2, at(4), half, row, "GXWorldExplore:FarView", L"SATELLITE FROM",
		L"How high the camera goes before the buildings, trees and units give way to the satellite picture. 4.5 km: the whole area drawn in detail up there (needs a strong PC).");

	// HUMVEE: the test vehicle and everything that goes with it, the zombie run too
	p = s_pages[TAB_HUMVEE];
	s_mode = CodeGuiRetailButton(p, pad, at(0), half, row, "GXWorldExplore:Mode", L"HUMVEE MODE",
		L"On: you drive a Humvee and the world streams around it. Off: the RTS / free camera.");
	s_zombie = CodeGuiRetailButton(p, col2, at(0), half, row, "GXWorldExplore:Zombie", L"ZOMBIE MODE",
		L"Zombies come out of the houses around you. Kill them for money, buy infantry and upgrades from the Humvee.");
	s_follow = CodeGuiRetailButton(p, pad, at(1), half, row, "GXWorldExplore:Follow", L"FOLLOW",
		L"The camera stays locked on the Humvee (Ctrl+F9 frees it).");
	s_keyDriving = CodeGuiRetailButton(p, col2, at(1), half, row, "GXWorldExplore:KeyDriving", L"ARROWS",
		L"Camera locked on the Humvee: Up drives ahead, Left / Right steer, Down reverses.");
	s_zDifficulty = CodeGuiRetailButton(p, pad, at(2), half, row, "GXWorldExplore:ZDifficulty", L"DIFFICULTY",
		L"Zombie run. Easy: $1000 to start, half the kills an area wants, the harder zombies later. Hard: $300, half as many again, sooner.");
	s_nukePrice = CodeGuiRetailButton(p, col2, at(2), half, row, "GXWorldExplore:NukePrice", L"NUKE",
		L"Zombie run: the Humvee's nuke costs $2000 a launch, or nothing.");
	s_zArea = CodeGuiRetailButton(p, pad, at(3), half, row, "GXWorldExplore:ZArea", L"AREA",
		L"Zombie run: the side of an area. You stay in it until you have killed as many zombies as it has buildings.");
	s_capLabel = CodeGuiRetailLabel(p, col2, at(3), half, row, "GXWorldExplore:CapLabel", L"");
	s_capSlider = CodeGuiHSlider(p, pad, at(4), w - 2 * pad, row, "GXWorldExplore:Cap", kCapMin / kCapStep, kCapMax / kCapStep);

	// CONQUEST: the towns round the start are the enemy's - take them
	p = s_pages[TAB_CONQUEST];
	s_conquest = CodeGuiRetailButton(p, pad, at(0), half, row, "GXWorldExplore:Conquest", L"CONQUEST MODE",
		L"The real towns around the start belong to the enemy. Take them: each pays you by its people. RTS camera, no zombies.");
	s_cArmy = CodeGuiRetailButton(p, col2, at(0), half, row, "GXWorldExplore:CArmy", L"YOUR ARMY",
		L"Whose army you lead: USA, China or GLA.");
	s_cEnemy = CodeGuiRetailButton(p, pad, at(1), half, row, "GXWorldExplore:CEnemy", L"ENEMY",
		L"Whose units hold the towns. Mixed: each town its own.");
	s_cDifficulty = CodeGuiRetailButton(p, col2, at(1), half, row, "GXWorldExplore:CDifficulty", L"DIFFICULTY",
		L"Easy: smaller garrisons, rare counterattacks. Hard: bigger garrisons, frequent and bigger counterattacks.");
	s_cStart = CodeGuiRetailButton(p, pad, at(2), half, row, "GXWorldExplore:CStart", L"START",
		L"Base: a command centre, a dozer and $5000 - build a base. Squad: a few units and $2000, no base.");
	s_cRegion = CodeGuiRetailButton(p, col2, at(2), half, row, "GXWorldExplore:CRegion", L"REGION",
		L"The towns within this distance of the start (at most 24, the biggest).");
	s_cCounter = CodeGuiRetailButton(p, pad, at(3), half, row, "GXWorldExplore:CCounter", L"COUNTERATTACKS",
		L"The enemy sends groups to take your towns back - you are warned before they arrive.");
	s_cCapLabel = CodeGuiRetailLabel(p, col2, at(3), half, row, "GXWorldExplore:CCapLabel", L"");
	s_cCapSlider = CodeGuiHSlider(p, pad, at(4), w - 2 * pad, row, "GXWorldExplore:CCap", kCapMin / kCapStep, kConquestCapMax / kCapStep);

	// FRONTLINE: two armies fight across the place; you play one unit
	p = s_pages[TAB_FRONTLINE];
	s_front = CodeGuiRetailButton(p, pad, at(0), half, row, "GXWorldExplore:Front", L"FRONTLINE MODE",
		L"USA against GLA: both armies stand on two front lines across the place, their bases behind. The middle is the objective; the HQ falling ends it.");
	s_fUnits = CodeGuiRetailButton(p, col2, at(0), half, row, "GXWorldExplore:FUnits", L"BATTLE SIZE",
		L"Both sides' units at once. 1000 needs a strong PC (the game slows down, it does not drop frames).");
	s_fBases = CodeGuiRetailButton(p, pad, at(1), half, row, "GXWorldExplore:FBases", L"BASES A SIDE",
		L"The HQ and the field bases behind each line: small ones with barracks, medium with a war factory, the HQ with an airfield.");
	s_fExplore = CodeGuiRetailButton(p, col2, at(1), half, row, "GXWorldExplore:FExplore", L"WORLD EXPLORATION",
		L"Off: a fixed battlefield (the WORLD tab's AREA), the land beyond it on the horizon. On: the world streams on as always (slower).");
	s_fNote = CodeGuiRetailLabel(p, pad, at(2), w - 2 * pad, row, "GXWorldExplore:FNote", L"");
	CodeGuiRetailLabel(p, pad, at(3), w - 2 * pad, row, nullptr, L"V plays the selected unit; the dozer at your HQ builds anything it can.");

	// TIME & LOOK
	p = s_pages[TAB_LOOK];
	s_timeOfDay = CodeGuiRetailButton(p, pad, at(0), half, row, "GXWorldExplore:TimeOfDay", L"TIME OF DAY",
		L"The light, sky and water of that time of day for the whole run.");
	s_worldView = CodeGuiRetailButton(p, col2, at(0), half, row, "GXWorldExplore:WorldView", L"WORLD",
		L"Revealed: everything visible. Grey: fog everywhere but near your units. Black: what you have not explored yet is black.");
	s_haze = CodeGuiRetailButton(p, pad, at(1), half, row, "GXWorldExplore:Haze", L"HAZE",
		L"The air's haze: far land, buildings and the horizon fade into it, so the end of the streamed area does not show.");
	s_hazeLabel = CodeGuiRetailLabel(p, col2, at(1), half, row, "GXWorldExplore:HazeLabel", L"");
	s_hazeSlider = CodeGuiHSlider(p, pad, at(2), w - 2 * pad, row, "GXWorldExplore:HazeStrength", 0, 100);
	s_darkLabel = CodeGuiRetailLabel(p, pad, at(3), half, row, "GXWorldExplore:DarkLabel", L"");
	s_clouds = CodeGuiRetailButton(p, col2, at(3), half, row, "GXWorldExplore:Clouds", L"CLOUDS",
		L"The clouds about 1.75 km up: you fly through them when you zoom far out, and their shadows lie on the land.");
	s_darkSlider = CodeGuiHSlider(p, pad, at(4), w - 2 * pad, row, "GXWorldExplore:Dark", 0, 100);

	// DEVELOPER
	p = s_pages[TAB_DEV];
	s_debugOverlay = CodeGuiRetailButton(p, pad, at(0), half, row, "GXWorldExplore:Overlay", L"DEBUG OVERLAY",
		L"Chunk borders on the ground, the camera's GPS and what is loaded (Ctrl+F10 in the game).");
	s_wireframe = CodeGuiRetailButton(p, col2, at(0), half, row, "GXWorldExplore:Wireframe", L"WIREFRAME");
	CodeGuiRetailLabel(p, pad, at(1), w - 2 * pad, row, nullptr, L"Ctrl+F9 free camera, Ctrl+F10 overlay, PgUp / PgDn tilt. Logs: ZHE_FPSLOG=1, ZHE_TRACE=1.");
	s_powerLines = CodeGuiRetailButton(p, pad, at(2), half, row, "GXWorldExplore:PowerLines", L"POWER LINES",
		L"Pylons and poles where OpenStreetMap's power lines run, concrete poles along village streets, and the wires between them; a fallen pylon drops its wires. Off: plain street lamps, no lines.");
	s_nukeStyle = CodeGuiRetailButton(p, pad, at(3), half, row, "GXWorldExplore:NukeStyle", L"NUKE",
		L"How the dozer's nuke looks, in every mode. Classic: the mushroom. Suction: the smoke around it is drawn into a column that pushes the glowing cap up (no particle limit: dearer).");
	// (6/12/2026, the owner: "craters on/off in DEV, and everywhere") from the FrontLine page: every mode now
	s_fCraters = CodeGuiRetailButton(p, col2, at(3), half, row, "GXWorldExplore:FCraters", L"CRATERS",
		L"Every shell, rocket and bomb digs a crater into the ground, in every mode; they add up into a torn land and stay when you come back.");
	s_smallCull = CodeGuiRetailButton(p, pad, at(4), half, row, "GXWorldExplore:SmallCull", L"SKIP TINY FAR OBJECTS",
		L"Models smaller than about 2 pixels on the screen are not drawn: far houses, fences and props seen from the air. Fewer draws, the same picture.");
	s_satFields = CodeGuiRetailButton(p, col2, at(4), half, row, "GXWorldExplore:SatFields", L"SATELLITE GROUND",
		L"The fields take their colours from the satellite picture (green crops, yellow grain, brown ploughland); close up the field texture adds its grain.");

	if (s_darkSlider != nullptr) GadgetSliderSetPosition(s_darkSlider, s_settings.darkness);
	if (s_hazeSlider != nullptr) GadgetSliderSetPosition(s_hazeSlider, s_settings.hazeStrength);
	if (s_capSlider != nullptr) GadgetSliderSetPosition(s_capSlider, s_settings.zombieCap / kCapStep);
	if (s_cCapSlider != nullptr) GadgetSliderSetPosition(s_cCapSlider, s_settings.conquestEnemyCap / kCapStep);
	cy += pageH + gap;
	showSettings();
	s_status = CodeGuiRetailLabel(s_screen, pad, cy, w - 2 * pad, row, "GXWorldExplore:Status", L"");
	cy += row + gap;
	const Int btnW = CodeGuiScaleX(160);
	s_back = CodeGuiRetailButton(s_screen, pad, cy, btnW, row, "GXWorldExplore:Back", L"BACK");
	s_start = CodeGuiRetailButton(s_screen, w - pad - btnW, cy, btnW, row, "GXWorldExplore:Start", L"START");

	s_shownSerial = -1;
	s_starting = FALSE;
	s_startNowShown = FALSE;
	TheWindowManager->winSetModal(s_screen);
	if (s_entry != nullptr)
		TheWindowManager->winSetFocus(s_entry);
	if (TheWorldStream->getPlaceCount() > 0)
		fillPlaces();
	else
		s_askFamous = TRUE;
}

//-------------------------------------------------------------------------------------------------
static void closeScreen()
{
	if (s_screen == nullptr)
		return;
	TheWindowManager->winUnsetModal(s_screen);
	TheWindowManager->winDestroy(s_screen);
	s_screen = s_entry = s_list = s_status = s_search = s_start = s_back = nullptr;
	s_grid = s_mode = s_follow = s_layerBuildings = s_layerRoads = s_layerTrees = s_debugOverlay = s_wireframe = nullptr;
	s_zombie = s_worldView = s_darkLabel = s_darkSlider = s_capLabel = s_capSlider = s_keyDriving = s_horizon = nullptr;
	s_timeOfDay = s_zombieNote = s_haze = s_hazeLabel = s_hazeSlider = s_traffic = s_ambience = s_clouds = s_events = s_farView = nullptr;
	s_zDifficulty = s_zArea = s_nukePrice = nullptr;
	s_conquest = s_cArmy = s_cEnemy = s_cDifficulty = s_cStart = s_cRegion = s_cCounter = s_cCapLabel = s_cCapSlider = nullptr;
	s_front = s_fUnits = s_fBases = s_fExplore = s_fNote = s_fCraters = s_nukeStyle = s_smallCull = s_satFields = s_powerLines = nullptr;
	for (Int t = 0; t < TAB_COUNT; ++t)
		s_tabs[t] = s_pages[t] = nullptr;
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

	if (s_reopen && s_button != nullptr && !s_button->winIsHidden())
	{
		s_reopen = FALSE;
		openScreen();
		s_askFamous = TRUE;
	}
	if (s_returnStep == 1 && s_button != nullptr && !s_button->winIsHidden())
	{
		openScreen();
		s_askFamous = FALSE;
		s_returnStep = s_screen != nullptr ? 2 : 0;
	}

	if (s_screen == nullptr)
		return;

	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (s_returnStep == 2 && !s_starting && state == GXWorldStreamInterface::STATE_READY)
	{
		// the place's name to its first comma (the whole line of the list is not a search)
		UnicodeString name;
		const WideChar *text = s_returnPlace.name.str();
		for (Int i = 0; text != nullptr && text[i] != 0 && text[i] != L','; ++i) name.concat(text[i]);
		s_askFamous = FALSE;
		s_returnSerial = TheWorldStream->getSearchSerial();
		TheWorldStream->search(name);
		s_returnStep = 3;
	}
	else if (s_returnStep == 3 && state == GXWorldStreamInterface::STATE_READY && TheWorldStream->getSearchSerial() != s_returnSerial)
	{
		s_returnStep = 0;
		fillPlaces();
		Int best = -1;
		Real bestFar = 0.05f;		// (degrees: the very place, or none)
		for (Int i = 0; i < TheWorldStream->getPlaceCount(); ++i)
		{
			const GXWorldPlace *p = TheWorldStream->getPlace(i);
			const Real off = (Real)(fabs(p->lat - s_returnPlace.lat) + fabs(p->lon - s_returnPlace.lon));
			if (off < bestFar) { bestFar = off; best = i; }
		}
		if (best >= 0 && s_list != nullptr)
		{
			GadgetListBoxSetSelected(s_list, best);
			doStart();
		}
	}
	if (s_askFamous && s_auto == 0 && !s_starting && (state == GXWorldStreamInterface::STATE_READY || state == GXWorldStreamInterface::STATE_SESSION_READY))
	{
		s_askFamous = FALSE;
		TheWorldStream->search(UnicodeString::TheEmptyString);
	}
	if (s_auto == 2 && state == GXWorldStreamInterface::STATE_READY)
	{
		TheWorldStream->search(s_autoPlace);
		s_auto = 3;
	}
	else if (s_auto == 3 && state == GXWorldStreamInterface::STATE_READY && TheWorldStream->getSearchSerial() != s_shownSerial)
	{
		fillPlaces();
		s_auto = 0;
		// ZHE_MENUHOLD=1: a test aid - stay on the screen (a picture of the menu), no start
		const char *hold = getenv("ZHE_MENUHOLD");
		if (hold == nullptr || hold[0] != '1')
			doStart();
	}
	if (TheWorldStream->getSearchSerial() != s_shownSerial)
		fillPlaces();

	if (s_status != nullptr)
	{
		UnicodeString text = TheWorldStream->getStatusText();
		if (state == GXWorldStreamInterface::STATE_OFFLINE)
			text = UnicodeString(L"The world server is not running. Start the game with \"Play OpenWorld.cmd\".");
		else if (state == GXWorldStreamInterface::STATE_OPENING && text.isEmpty())
			text.format(L"Downloading the world around the spawn point... %d%%", (Int)(TheWorldStream->getOpenProgress() * 100.0f));
		GadgetStaticTextSetText(s_status, text);
	}
	if (s_darkSlider != nullptr || s_capSlider != nullptr)
	{
		readSettings();			// the sliders' labels follow them as they are dragged
		showSliderLabels();
	}
	const Bool idle = state == GXWorldStreamInterface::STATE_READY || state == GXWorldStreamInterface::STATE_SESSION_READY;
	if (s_search != nullptr) s_search->winEnable(idle && !s_starting);
	// (11/12/2026) while the world is prepared, START is START NOW once the middle is in
	const Bool startNow = s_starting && state == GXWorldStreamInterface::STATE_OPENING && TheWorldStream->canStartNow();
	if (s_start != nullptr)
	{
		s_start->winEnable((idle && !s_starting && TheWorldStream->getPlaceCount() > 0) || startNow);
		if (s_startNowShown != startNow)
		{
			s_startNowShown = startNow;
			GadgetButtonSetText(s_start, UnicodeString(startNow ? L"START NOW" : L"START"));
		}
	}

	if (s_starting)
	{
		// the state as it is now: doStart() above may have just opened the session (OPENING) in this very update
		const GXWorldStreamInterface::State now = TheWorldStream->getState();
		if (now == GXWorldStreamInterface::STATE_SESSION_READY)
		{
			const AsciiString map = TheWorldStream->getBaseMapPath();
			closeScreen();
			s_skirmishPending = FALSE;
			if (TheWorldStream->getSettings().skirmish())
				prepareSkirmish(map);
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
