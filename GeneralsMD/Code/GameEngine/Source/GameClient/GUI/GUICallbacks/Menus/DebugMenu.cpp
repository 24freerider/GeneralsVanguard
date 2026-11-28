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

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: DebugMenu.cpp /////////////////////////////////////////////////////////////////////////////
// Desc:   Code-built Debug overlay: stats, live player panel, LAN-safe cheats, camera tuning,
//         config and saves
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/RandomValue.h"	// GeneralsX: GetGameLogicRandomSeed - the remembered cheat target is per match
#include "Common/ArchiveFile.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/Energy.h"
#include "Common/FileSystem.h"
#include "Common/FramePacer.h"
#include "Common/GameCommon.h"
#include "Common/GameEngine.h"
#include "Common/GameState.h"
#include "Common/GameUtility.h"
#include "Common/GlobalData.h"
#include "Common/LocalFileSystem.h"
#include "Common/MessageStream.h"
#include "Common/Money.h"
#include "Common/MultiplayerSettings.h"
#include "Common/NameKeyGenerator.h"
#include "Common/OptionPreferences.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/PlayerTemplate.h"
#include "Common/Recorder.h"
#include "Common/Radar.h"
#include "Common/ThingFactory.h"
#include "Common/ThingSort.h"
#include "Common/ThingTemplate.h"
#include "Common/GXCheatPalette.h"	// GeneralsX: the Spawned list ledger (read only)
#include "Common/SpecialPower.h"

#include "GameClient/CodeGui.h"
#include "GameClient/CodeGuiSearchField.h"
#include "GameClient/CommandXlat.h"
#include "GameClient/ControlBar.h"	// GeneralsX: the Powers tab shows the command bar's own buttons
#include "GameClient/GameText.h"
#include "GameClient/DebugMenu.h"
#include "GameClient/GXDebugIntelGate.h"	// who may read other players' state off this menu
#include "GameClient/GXSpectatorFeed.h"
#include "GameClient/GXAdminKey.h"	// the admin's match key, for the refusal line
#include "GameClient/Display.h"
#include "GameClient/Gadget.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GadgetSlider.h"
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GameWindowTransitions.h"
#include "GameClient/GUICallbacks.h"
#include "GameClient/InGameUI.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/Mouse.h"
#include "GameClient/SaveLoadFeedback.h"
#include "GameClient/Shell.h"
#include "GameClient/View.h"
#include "GameClient/GXHostCamera.h"
#include "GameClient/WindowLayout.h"

#include "GameNetwork/GameInfo.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/GXCheatPower.h"	// GeneralsX: which powers a player can fire from the Powers tab
#include "GameClient/GadgetComboBox.h"	// GeneralsX: the Spawn / Powers target drop-downs
#include "GameClient/Image.h"						// GeneralsX: the rank chevrons on the Spawn tab (TheMappedImageCollection)
#include "GameClient/GXImageVariant.h"			// GeneralsX: which chevron set (retail / @133 / @200) the render height picks
#include "GameLogic/Object.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"

#include "GameNetwork/NetworkDefs.h"
#include "GameNetwork/NetworkInterface.h"	// TheNetwork: the local slot an admin order is signed as

#include <algorithm>

//-------------------------------------------------------------------------------------------------
// Layout, in the 800x600 authoring space the stock .wnd files use. CodeGuiScale* maps it onto the
// real backbuffer; runtime-created windows get none of the parser's CREATIONRESOLUTION scaling.
//-------------------------------------------------------------------------------------------------
enum
{
	DBG_PANEL_X			=  60, DBG_PANEL_Y		=  40,
	DBG_PANEL_W			= 680, DBG_PANEL_H		= 520,
	DBG_PAD					=  12,
	DBG_TITLE_H			=  22,
	DBG_TAB_Y				=  40, DBG_TAB_H			=  26, DBG_TAB_GAP = 6,
	DBG_CONTENT_Y		=  76,
	DBG_LINE_H			=  20,
	DBG_ROW_H				=  30,
	DBG_BTN_H				=  28,
	DBG_FOOTER_BTN_W = 130, DBG_FOOTER_BTN_H = 30
};

// Spawn is its OWN tab, not another block on Cheats.
//
// The panes are a fixed contentH = 520 - 76 - 40*... == 390 authoring-Y units tall, and the Cheats
// pane already ran to 354 of them. A template picker needs a listbox, a search row, two steppers and
// four action buttons - roughly another 200. Squeezing that in would have put controls PAST the
// bottom of the pane, and a child outside its parent's rect is not merely ugly: winPointInWindow
// hit-tests against the parent first, so an off-pane button is invisible AND unclickable.
enum
{
	DBG_TAB_STATS = 0,
	DBG_TAB_PLAYERS,
	DBG_TAB_CHEATS,
	DBG_TAB_SPAWN,
	DBG_TAB_POWERS,		// GeneralsX: the general's powers and superweapons
	DBG_TAB_SPAWNED,	// GeneralsX: what the cheats made this match, and what is still there
	DBG_TAB_CAMERA,
	DBG_TAB_CONFIG,
	DBG_TAB_SAVES,
	DBG_TAB_COUNT
};

enum { DBG_NUM_STAT_LINES = 9 };
enum { DBG_NUM_SLIDERS = 5 };

/// One row per player slot. MAX_PLAYER_COUNT is 16 (GameCommon.h); the neutral player is skipped, so
/// this is always one row more than we can fill, which costs eight windows and buys not having to
/// care whether a map ever ships with a full sixteen.
enum { DBG_PL_ROWS = MAX_PLAYER_COUNT };
enum { DBG_PL_COLS = 8 };

/// Read-only config report and the pref editor share one refresh; both are capped so a fat install
/// cannot spend a second building a listbox nobody scrolls to the bottom of.
enum { DBG_MAX_REPORT_ROWS = 200 };

/// How many template rows the picker will actually put in the listbox at once.
///
/// Not a cosmetic cap. GadgetListBoxAddEntryText allocates a DisplayString per row and calls
/// setText on it, which lays the glyphs out immediately (GadgetListBox.cpp addEntry), and the list
/// is rebuilt on EVERY keystroke of the search field. Zero Hour ships a few thousand Object
/// templates, so an uncapped refill would re-lay out thousands of strings per character typed.
/// Anything past the cap is reported as a "... N more" row instead, which is also the honest UI:
/// if the answer is off the end of two hundred rows, scrolling is not how you were going to find it.
enum { DBG_MAX_SPAWN_ROWS = 200 };

/// The handler's own clamp, GX_CHEAT_MAX_SPAWN_COUNT in GameLogicDispatch.cpp. Mirrored here rather
/// than shared because that constant is a file static in a .cpp; the UI clamps so the user sees the
/// real number they are about to get instead of silently asking for more than the wire will honour.
enum { DBG_MAX_SPAWN_COUNT = 50 };

//-------------------------------------------------------------------------------------------------
static const WideChar *s_tabLabels[ DBG_TAB_COUNT ] =
{
	L"Stats", L"Players", L"Cheats", L"Spawn", L"Powers", L"Spawned", L"Camera", L"Config", L"Saves"
};

/// Count ladder for the spawn/delete stepper. A plain +1/-1 step would be forty taps to reach the
/// ceiling on a touch screen; this is the same "step one preset" idiom the render-cap buttons on the
/// Stats tab already use. The last rung IS DBG_MAX_SPAWN_COUNT, so the top of the ladder is exactly
/// the wire's ceiling and the UI can never ask for a number the handler will quietly reduce.
static const Int s_spawnCountSteps[] = { 1, 2, 3, 4, 5, 10, 15, 20, 25, 30, 40, DBG_MAX_SPAWN_COUNT };
enum { DBG_NUM_SPAWN_COUNTS = sizeof( s_spawnCountSteps ) / sizeof( s_spawnCountSteps[0] ) };

struct DebugSliderSpec
{
	const char		 *idName;
	const WideChar *label;
	const char		 *prefKey;
	Int							minVal;
	Int							maxVal;
	Int							defVal;
};

// Ranges and pref keys are carried over verbatim from the Extras screen (ExtrasMenu.cpp), which is
// still shipped and still works; this screen is the new home for the same five settings.
static const DebugSliderSpec s_sliderSpecs[ DBG_NUM_SLIDERS ] =
{
	// Max up to the whole map (the view stops there; 50000 bounds the setting), min down to 5: beyond the launcher's
	// 1000 / 50, so Apply marks a pair outside that range (View::setPrefDebugCameraHeights) and it holds across a restart.
	// The pitch row is 20-60, or 5-90 while Uncap pitch is on (setPitchSliderRange). Defaults restore Generals Online's
	// 310 / 100.
	{ "DebugMenu:SliderMaxCameraHeight", L"Max camera height",	"MaxCameraHeight",	View::CameraMaxHeightLo, View::DebugCameraMaxHeightHi, 310 },
	{ "DebugMenu:SliderMinCameraHeight", L"Min camera height",	"MinCameraHeight",	View::DebugCameraMinHeightLo, View::CameraMinHeightHi, 100 },
	{ "DebugMenu:SliderCameraPitch",		 L"Camera pitch",				"CameraPitch",	View::CameraPitchLo, View::CameraPitchHi,  37 },
	{ "DebugMenu:SliderScrollSpeed",		 L"Scroll speed",				"ScrollFactor",							  1,  200, 100 },
	{ "DebugMenu:SliderDrawDistance",		 L"Draw distance",			"TerrainDrawDistanceScale",	100,  200, 105 }
};

//-------------------------------------------------------------------------------------------------
// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------
static WindowLayout			*s_layout			= nullptr;
static GameWindow				*s_root				= nullptr;
static GameWinDrawFunc	 s_rootDraw		= nullptr;		///< chained; see debugMenuRootDraw

static GameWindow *s_tabButton[ DBG_TAB_COUNT ]	= { nullptr };
static GameWindow *s_tabPanel [ DBG_TAB_COUNT ]	= { nullptr };
static Int				 s_activeTab									= DBG_TAB_STATS;
// The text field the player typed in, kept while its tab is up - see debugMenuRootDraw.
static GameWindow *s_keyboardKept = nullptr;

static GameWindow *s_buttonBack			= nullptr;

// Stats
static GameWindow *s_statLine[ DBG_NUM_STAT_LINES ] = { nullptr };

// Stats - frame pacing block
static GameWindow *s_fpsRenderValue			= nullptr;
static GameWindow *s_fpsLogicValue			= nullptr;
static GameWindow *s_fpsSpeedValue			= nullptr;
static GameWindow *s_fpsNote						= nullptr;
static GameWindow *s_buttonRenderFpsDown	= nullptr;
static GameWindow *s_buttonRenderFpsUp		= nullptr;
static GameWindow *s_buttonLogicFpsDown		= nullptr;
static GameWindow *s_buttonLogicFpsUp			= nullptr;
static GameWindow *s_ffValue						= nullptr;	// fast forward (changeFastForward)
static GameWindow *s_buttonFastForwardDown	= nullptr;
static GameWindow *s_buttonFastForwardUp		= nullptr;

// Cheats
static GameWindow *s_cheatStatus		= nullptr;
static GameWindow *s_cheatResult		= nullptr;
static GameWindow *s_buttonGiveCash	= nullptr;
static GameWindow *s_buttonReveal		= nullptr;

// Cheats - target selection and the networked actions
static GameWindow *s_listCheatTarget	= nullptr;
static GameWindow *s_cheatTargetInfo	= nullptr;
static GameWindow *s_entryCashAmount	= nullptr;
static GameWindow *s_buttonSetCash		= nullptr;
static GameWindow *s_buttonUnreveal		= nullptr;
static GameWindow *s_buttonRevealStealth	= nullptr;
static GameWindow *s_buttonHideStealth	= nullptr;
static GameWindow *s_buttonForceRadar	= nullptr;
static GameWindow *s_buttonKillPlayer	= nullptr;
static GameWindow *s_buttonKillUnits	= nullptr;
static GameWindow *s_buttonKillAll		= nullptr;

/// Listbox row -> player index. Same pattern as s_prefRowKeys: the listbox item-data slot is a raw
/// void* and must not be handed anything with a lifetime.
static std::vector<Int> s_cheatTargetIndex;

/// GeneralsX: The target last picked, which SURVIVES closing the menu:
/// nullifyControls throws the list away, and a fresh list used to pre-select the local player - for
/// a spectator an observer, whose spawns became civilians. Kept by name key with the match's seed, so another match
/// starts fresh. Never touched by nullifyControls.
static NameKeyType s_cheatPickKey = NAMEKEY_INVALID;
static UnsignedInt s_cheatPickSeed = 0;

/// The remembered target, when it belongs to the match being played: GameClient::reset forgets it between matches
/// (DebugMenuForgetTarget), the seed is a second guard.
static Bool cheatPickRemembered( void )
{
	return s_cheatPickKey != NAMEKEY_INVALID && s_cheatPickSeed == GetGameLogicRandomSeed();
}

static void debugPowerForget( void );

void DebugMenuForgetTarget( void )
{
	s_cheatPickKey = NAMEKEY_INVALID;
	s_cheatPickSeed = 0;
	debugPowerForget();		// GeneralsX: an armed power is this match's; the next one starts with none
}

/// Change detection for the target listbox. Rebuilding a listbox four times a second would reset the
/// selection under the user's finger, so the list is only rebuilt when the roster actually changed.
/// NameKeyType is an Int, so this caches integers - never Player pointers, which would dangle across
/// a match transition and be compared after the fact.
static Int					s_cheatRosterCount							= -1;
static NameKeyType	s_cheatRosterKey[ MAX_PLAYER_COUNT ]	= { NAMEKEY_INVALID };

/// Client-side radar force. See toggleForceRadar() for why this is not a cheat message.
/// s_forceRadarShown is what the button's label currently says (-1 == unknown, i.e. freshly built);
/// GadgetButtonSetText posts a GGM_SET_LABEL, so it is only worth doing when the state changed.
static Bool s_forceRadar			= FALSE;
static Int	s_forceRadarShown	= -1;

// Spawn tab
//
// A searchable template picker, since typing exact names on a phone is impractical.
// The selection is stored as the INI name, not a template id or row index: ids are reassigned on data reload.
struct DebugSpawnEntry
{
	AsciiString		name;						///< the INI Object name; the selection's backing value
	UnicodeString	label;					///< display name, falling back to the INI name
	AsciiString		search;					///< lowercased "label name", so one strstr filters on both
	Bool					spawnable;			///< survived debugTemplateLooksSpawnable()
	Bool					hasDisplayName;	///< FALSE when label IS the INI name, so the row does not say it twice
};

/// Every template in the factory, sorted, built once per screen lifetime. Holds ALL of them with a
/// per-entry flag rather than only the spawnable ones, so the "Show all" toggle costs no rebuild.
static std::vector<DebugSpawnEntry>	s_spawnCatalog;
static Bool													s_spawnCatalogBuilt	= FALSE;

/// Listbox row -> index into s_spawnCatalog. Same pattern as s_cheatTargetIndex and s_prefRowKeys:
/// the listbox's own item-data slot is a raw void* that must not be handed anything with a lifetime.
/// A -1 marks the trailing "... N more" row, which is text, not a template.
static std::vector<Int> s_spawnRowIndex;

static AsciiString s_spawnPick;										///< INI name of the armed template, "" for none
static Bool				 s_spawnShowAll	= FALSE;				///< FALSE == apply the sanity filter
static Int				 s_spawnCountIdx = 0;						///< index into s_spawnCountSteps
static Int				 s_spawnVet			= (Int)LEVEL_REGULAR;

static CodeGuiSearchField s_spawnSearch;
// The search text, held across a teardown. s_spawnSearch
// itself cannot hold it: reset() clears m_filter because the field's window pointers die with
// the pane, so the text has to live somewhere that outlives the layout.
static UnicodeString s_spawnSearchSaved;

static GameWindow *s_listSpawnTemplate		= nullptr;
static GameWindow *s_spawnTargetInfo			= nullptr;
static GameWindow *s_spawnPickLabel				= nullptr;
static GameWindow *s_spawnCountValue			= nullptr;
static GameWindow *s_spawnVetValue				= nullptr;	///< the rank chevrons (a plain window drawing SCVeter1..3), hidden for Regular
static Int				 s_spawnVetSlotX = 0, s_spawnVetSlotY = 0, s_spawnVetSlotW = 0, s_spawnVetSlotH = 0;	///< the slot between the arrows
static GameWindow *s_spawnResult					= nullptr;
static GameWindow *s_buttonSpawnScope			= nullptr;
static GameWindow *s_buttonSpawnCountDown	= nullptr;
static GameWindow *s_buttonSpawnCountUp		= nullptr;
static GameWindow *s_buttonSpawnVetPrev		= nullptr;
static GameWindow *s_buttonSpawnVetNext		= nullptr;
static GameWindow *s_buttonSpawn					= nullptr;
static GameWindow *s_buttonSpawnDelete		= nullptr;
static GameWindow *s_buttonSpawnDeleteType	= nullptr;
static GameWindow *s_buttonSpawnDeleteAll		= nullptr;

// Powers tab (GeneralsX, wh1ter0se 2ed5 + a8a5): every general's power and superweapon that has a map target, one general at a
// time (all twelve: USA, Air Force, Laser, Superweapon, China, Tank, Nuke, Infantry, GLA, Toxin, Stealth, Demolition).
// One ROW per power: the command bar's own icon, its name in plain words, and a button per level where it has levels
// (Artillery Barrage 1/2/3: the sciences on its command button). A level the game names on its own (the MOAB, the fuel-air
// bomb's) is a row of its own. Pointers into the ControlBar / SpecialPowerStore / ThingFactory data, which outlive this
// screen; the catalog is rebuilt per screen lifetime like the spawn catalog.
enum { DBG_POWER_LEVELS = 3 };
struct DebugPowerEntry
{
	const SpecialPowerTemplate	*power;
	const CommandButton					*button;
	const ThingTemplate					*carrier;		///< the general's building whose module data the shot uses
	Int													generalIndex;	///< into s_powerGenerals
	Int													faction;		///< 0 USA, 1 China, 2 GLA, 3 other
	AsciiString									side;
	UnicodeString								label;			///< plain words, e.g. "A-10 Strike", "MOAB"
	UnicodeString								general;		///< e.g. "Air Force General"
	ScienceType									levels[ DBG_POWER_LEVELS ];	///< the level buttons' sciences, lowest first
	Int													levelCount;	///< 0: no levels (fires with the player's own sciences)
};
struct DebugPowerGeneral
{
	AsciiString		side;		///< the PlayerTemplate's side, as the carriers' DefaultOwningSide
	UnicodeString	name;		///< its display name ("Air Force General")
	UnicodeString	chip;		///< the picker's word ("Air Force"; the faction's own general keeps the faction's name)
	Int						faction;
};
enum { DBG_MAX_POWERS = 256, DBG_POWER_ROWS = 16, DBG_MAX_GENERALS = 16, DBG_POWER_FACTIONS = 3 };
static std::vector<DebugPowerEntry>		s_powerCatalog;			///< every general's rows
static std::vector<DebugPowerGeneral>	s_powerGenerals;
static Bool													s_powerCatalogBuilt = FALSE;
static Int					s_powerGeneral			= -1;	///< the general shown; -1 = the fire-as player's own at the next build
static Int					s_powerRowEntry[ DBG_POWER_ROWS ];	///< the catalog row each visible row shows; -1 = empty
static GameWindow *s_powerButton[ DBG_POWER_ROWS ] = { nullptr };	///< a row's icon: fires its top level (one of the two below)
static GameWindow *s_powerIconButton[ DBG_POWER_ROWS ] = { nullptr };	///< the command bar's own button, with the power's image
static GameWindow *s_powerTextButton[ DBG_POWER_ROWS ] = { nullptr };	///< the menu's button with the name: a power with no image
static GameWindow *s_powerRowLabel[ DBG_POWER_ROWS ] = { nullptr };
static GameWindow *s_powerLevelButton[ DBG_POWER_ROWS ][ DBG_POWER_LEVELS ] = { { nullptr } };
static GameWindow *s_powerGeneralButton[ DBG_MAX_GENERALS ] = { nullptr };	///< parallel to s_powerGenerals, this faction's shown
static GameWindow *s_powerFactionButton[ DBG_POWER_FACTIONS ] = { nullptr };
static GameWindow *s_powerMoreLabel		= nullptr;
static Int					s_powerButtonCount	= 0;
static Int					s_powerShownAs			= -2;	///< who the greying was last computed for; -2 = never
static GameWindow *s_powerAsLabel			= nullptr;
static GameWindow *s_buttonPowerAs		= nullptr;

// GeneralsX: ONE target for Cheats, Spawn and Powers. The Cheats tab's list stays the source
// of truth (selectedCheatTarget); the Spawn and Powers tabs get a drop-down that sets that list's selection; every tab shows
// the target BIG, in the player's own colour, with the reason on its own line beneath. Powers also says, per greyed icon,
// why that player cannot fire it (tooltip, and the footer while the mouse is over it).
enum { DBG_TARGET_POINT = 15 };												///< the big line's face; the notes stay at 12
static GameWindow *s_cheatTargetBig		= nullptr;
static GameWindow *s_spawnTargetBig		= nullptr;
static GameWindow *s_powerTargetBig		= nullptr;
static GameWindow *s_targetPick[ 2 ]	= { nullptr, nullptr };		///< the Spawn (0) and Powers (1) drop-downs
static UnicodeString s_powerReasonText[ DBG_MAX_POWERS ];				///< per icon: why it is grey, naming the player; empty = it fires
static Int				 s_powerReasonCode[ DBG_MAX_POWERS ]	= { 0 };	///< the fire-check code the tooltip was last written for
static const Player *s_powerShownOwner	= nullptr;								///< ... and the owner it was written for
static Int				 s_powerHoverIcon		= -1;											///< the icon whose reason the footer shows; -1 = none
static UnicodeString s_powerHoverText;														///< ... and the text it shows for it
static const WideChar *DBG_POWER_FOOTER = L"Greyed = that player cannot fire it here; hold the mouse over an icon for the reason.";
static void debugTargetPickersFill( void );
static GameWindow *s_powerResult			= nullptr;
static Bool				 s_powerAsNeutral		= FALSE;	///< fire as the Neutral player (a "world strike") instead of the target

// The armed power, which OUTLIVES the menu: picking an icon closes the menu and hands the cursor to the map. Cleared by a
// shot (unless Shift is held), ESC, a right-click, another command taking the cursor, and GameClient::reset.
static const SpecialPowerTemplate	*s_armedPower		= nullptr;
static const CommandButton				*s_armedButton	= nullptr;
static const ThingTemplate				*s_armedCarrier	= nullptr;	///< the general's version (MSG_GX_CHEAT_FIRE_POWER argument 3)
static ScienceType								 s_armedLevel		= SCIENCE_INVALID;	///< the level's science (argument 4); INVALID = their own
static Int												 s_armedAs			= -1;
static UnicodeString							 s_armedLabel;
static Bool												 s_eatLeft			= FALSE;	///< swallow the rest of the click the shot took
static Bool												 s_eatRight			= FALSE;	///< swallow the release of the cancelling right-click
static Bool												 s_eatEscUp			= FALSE;	///< swallow the key-up of the cancelling Esc
static Bool												 s_pressHanded	= FALSE;	///< the spectator HUD passed this left press on (DebugMenuTakesPress)
// GeneralsX: Spawn's click-to-place: what the cursor's ghost will spawn, decided when Spawn was pressed - the
// menu (and its target list) is closed by the time the click comes.
static const ThingTemplate				*s_spawnArmed		= nullptr;
static Int												 s_spawnArmedTarget = -1;
static Int												 s_spawnArmedCount	= 0;
static Int												 s_spawnArmedVet		= 0;
static UnsignedInt								 s_spawnArmedSelection = 0;	///< InGameUI's selection revision when it armed
static UnicodeString							 s_spawnArmedLabel;

// Spawned tab (GeneralsX, wh1ter0se ec4a): the match's cheat ledger (Common/GXCheatPalette.h), live.
static GameWindow *s_listSpawned						= nullptr;
static GameWindow *s_spawnedInfo						= nullptr;
static GameWindow *s_spawnedResult					= nullptr;
static GameWindow *s_buttonSpawnedRemove		= nullptr;
static GameWindow *s_buttonSpawnedRemoveMine	= nullptr;
static std::vector<Int>						s_spawnedRowSerial;	///< listbox row -> ledger serial
static std::vector<UnicodeString>	s_spawnedRowText;		///< what the rows say now, so an unchanged list is not rebuilt

// Players tab - a grid of labels, because CodeGuiListbox hard-codes one column.
static GameWindow *s_plCell[ DBG_PL_COLS ][ DBG_PL_ROWS ] = { { nullptr } };
static Bool s_plColDirty[ DBG_PL_COLS ] = { FALSE };		///< a cell's text changed: refit the column's face (debugPlayersFitColumns)
static Int s_plPointSize = 0;														///< the table's own face, what a column steps down from
static Int				 s_plRowsShown												= 0;
static GameWindow *s_plRefusal													= nullptr;	///< over the first row, shown only while the table is withheld
// Rows that fit, then scroll: s_plVisible is however many fit the pane (worked out when the tab is built); the rest scroll
// by whole rows - the arrows, or the wheel over the tab.
static Int				 s_plVisible													= DBG_PL_ROWS;
static Int				 s_plTop															= 0;
static GameWindow *s_plRange														= nullptr;
static GameWindow *s_plNote															= nullptr;	///< the footer note; whole footer, or beside the scroll controls
static Int				 s_plNoteWide													= 0;
static Int				 s_plNoteNarrow												= 0;
static Int				 s_plNotePoint												= 12;
static Int				 s_plNoteScrolls											= -1;				///< the width the note has now: -1 unset, 0 wide, 1 narrow
static GameWindow *s_buttonPlUp													= nullptr;
static GameWindow *s_buttonPlDown												= nullptr;

// Camera (the five ported Extras sliders)
static GameWindow *s_slider[ DBG_NUM_SLIDERS ]			= { nullptr };
static GameWindow *s_sliderValue[ DBG_NUM_SLIDERS ]	= { nullptr };
static GameWindow *s_buttonCamDefaults	= nullptr;
static GameWindow *s_buttonCamApply			= nullptr;
static GameWindow *s_buttonUncapPitch		= nullptr;
static Bool				 s_uncapPitch					= FALSE;	///< the toggle as shown; written by Apply (View::setPrefCameraPitchUncapped)
static GameWindow *s_cameraNote				= nullptr;	///< the tab's foot line; says when a match caps the heights
static void refreshCameraNote( void );

// Config
static GameWindow *s_listResolved			= nullptr;
static GameWindow *s_listPrefs				= nullptr;
static GameWindow *s_entryPrefValue		= nullptr;
static GameWindow *s_buttonCfgRefresh	= nullptr;
static GameWindow *s_buttonPrefSet		= nullptr;
static GameWindow *s_buttonPrefSave		= nullptr;

// Saves
static GameWindow *s_listSaves				= nullptr;
static GameWindow *s_entrySaveDesc		= nullptr;
static GameWindow *s_buttonSaveRefresh	= nullptr;
static GameWindow *s_buttonSaveLoad			= nullptr;
static GameWindow *s_buttonSaveHere			= nullptr;

static OptionPreferences *s_pref = nullptr;
// What Camera Apply does with the pitch - see ExtrasMenu.cpp's PitchEdit.
enum PitchEdit { PITCH_UNTOUCHED, PITCH_MOVED, PITCH_DEFAULTS };
static PitchEdit s_pitchEdit = PITCH_UNTOUCHED;

/// Row index -> pref key. The listbox item data slot only holds a void*, and an AsciiString's
/// buffer is refcounted, so parking a raw str() pointer in there would dangle on the next refresh.
static std::vector<AsciiString> s_prefRowKeys;

static UnsignedInt s_lastRefreshMs	= 0;
static Bool				 s_configLoaded		= FALSE;		///< the resolved report is built lazily, it walks the archives

//-------------------------------------------------------------------------------------------------
// COLOUR ONLY WHERE IT MEANS SOMETHING. Every glyph here is already the one bold overlay face
// (codeGuiOverlayFamily), so weight cannot rank anything; brightness and colour do it instead. Three tiers: labels and help
// muted, values in the theme's white, the theme's gold for where you are (title, headings, the active tab, your own row).
// Four state colours and nothing else: green = ally / it worked, amber = refused / warning, red = enemy / bad / dead,
// muted = out of the game. Nothing animates: the overlay is opened and tabbed through all day, so every state is instant.
//-------------------------------------------------------------------------------------------------
static const Color DBG_MUTED				= GameMakeColor( 146, 160, 190, 255 );
static const Color DBG_GOOD					= GameMakeColor( 118, 218, 128, 255 );
static const Color DBG_WARN					= GameMakeColor( 255, 182,  72, 255 );
static const Color DBG_BAD					= GameMakeColor( 255,  92,  80, 255 );
static const Color DBG_ENEMY				= GameMakeColor( 190, 120, 116, 255 );	///< quiet: in a free-for-all every row is an enemy, so
																																		///< the exceptions (you, ally, DEAD) carry the colour
static const Color DBG_RULE					= GameMakeColor(  90, 110, 170, 200 );	///< the panel border's blue
static const Color DBG_ZEBRA				= GameMakeColor( 255, 255, 255,  14 );
static const Color DBG_HOVER				= GameMakeColor( 255, 255, 255,  34 );	///< clearly above the zebra; red text keeps ~4.5:1 on it
static const Color DBG_SELF_BAND		= GameMakeColor( 255, 220,  60,  34 );	///< the theme's gold, faint
static const Color DBG_TAB_ACTIVE		= GameMakeColor(  38,  50,  82, 255 );
static const Color DBG_DANGER_BG		= GameMakeColor(  58,  22,  26, 255 );
static const Color DBG_DANGER_EDGE	= GameMakeColor( 206,  86,  76, 255 );
static const Color DBG_DANGER_HOT		= GameMakeColor(  92,  32,  34, 255 );
static const Color DBG_DANGER_HOTEDGE	= GameMakeColor( 255, 132, 118, 255 );
static const Color DBG_DANGER_DOWN	= GameMakeColor( 206,  64,  52, 255 );

/// Stats lines are a muted label and a bright value now, not one string padded with spaces in a proportional face.
static GameWindow *s_statValue[ DBG_NUM_STAT_LINES ] = { nullptr };

/// What each shown Players row is, for the bands drawn under it (debugMenuDrawDecor). Written by refreshPlayersTab.
enum DebugRowKind { DBG_ROW_OTHER = 0, DBG_ROW_SELF, DBG_ROW_OUT };
static UnsignedByte s_plRowKind[ DBG_PL_ROWS ] = { 0 };
static Int					s_plStep	 = 0;		///< row pitch in device pixels, set when the tab is built
static Int					s_plTableW = 0;		///< from the first column's left edge to the last one's right edge

/// A hairline under a heading, drawn while its pane is up. Up to DBG_MAX_RULES; filled at build, cleared by nullifyControls.
enum { DBG_MAX_RULES = 8 };
struct DebugRule { GameWindow *win; Int tab; };
static DebugRule	s_rule[ DBG_MAX_RULES ];
static Int				s_ruleCount = 0;

//-------------------------------------------------------------------------------------------------
// FORWARD DECLARATIONS ///////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------
static WindowMsgHandledType DebugMenuSystem( GameWindow *window, UnsignedInt msg,
																						 WindowMsgData mData1, WindowMsgData mData2 );
static WindowMsgHandledType DebugMenuInput( GameWindow *window, UnsignedInt msg,
																						WindowMsgData mData1, WindowMsgData mData2 );

//-------------------------------------------------------------------------------------------------
// LOOK - the colour roles above, applied. Text colour is passed to DisplayString::draw each frame, so changing it re-lays out
// nothing; these are two stores per call and safe at the 4 Hz refresh.
//-------------------------------------------------------------------------------------------------
static void debugTextColor( GameWindow *win, Color color )
{
	if( win != nullptr )
		win->winSetEnabledTextColors( color, CodeGuiGetTheme().textShadow );
}

/// A label that explains rather than reports: help lines, field names, notes.
static GameWindow *debugMuted( GameWindow *win )
{
	debugTextColor( win, DBG_MUTED );
	return win;
}

/// A section heading on pane `tab`: gold, with a hairline under it while the pane is up.
/// A one-line note: its face stepped down until the text fits the label's width on one line. W3DStaticText wraps a line
/// that reaches width - 10, and a label one line tall shows only the first line - at 800x600 the Cheats, Spawn, Powers and
/// Spawned notes all ended mid-sentence ("... a few", "... Spawn is", "The list starts").
static GameWindow *debugFitLine( GameWindow *win )
{
	if( win != nullptr )
	{
		Int w = 0, h = 0;
		win->winGetSize( &w, &h );
		CodeGuiFitTextWidth( win, w - 11 );
	}
	return win;
}

/// Set a one-line note's text and refit it, from the pane's 12 points every time so a shorter text gets the face back.
/// An unchanged text is left alone: most of these are rewritten every refresh.
static void debugSetLine( GameWindow *win, const UnicodeString &text, Int fromPoint = 12 )
{
	if( win == nullptr || GadgetStaticTextGetText( win ).compare( text ) == 0 )
		return;
	GadgetStaticTextSetText( win, text );
	Int w = 0, h = 0;
	win->winGetSize( &w, &h );
	CodeGuiFitTextWidth( win, w - 11, fromPoint );
}

/// The Players footer note: the whole footer while nothing scrolls, the room beside the range and arrows while something
/// does, its face stepped down from the tab's own point size each time so it grows back when the controls go. Called
/// from every path a refresh can take, the withheld-table one included, and once at build.
static void debugPlayersNoteFit( Bool scrolls )
{
	if( s_plNote == nullptr || s_plNoteScrolls == ( scrolls ? 1 : 0 ) )
		return;
	const Int noteW = scrolls ? s_plNoteNarrow : s_plNoteWide;
	Int w = 0, h = 0;
	s_plNote->winGetSize( &w, &h );
	s_plNote->winSetSize( noteW, h );
	CodeGuiFitTextWidth( s_plNote, noteW - 11, s_plNotePoint );
	s_plNoteScrolls = scrolls ? 1 : 0;
}

static GameWindow *debugHeading( GameWindow *win, Int tab )
{
	debugTextColor( win, CodeGuiGetTheme().accent );
	if( win != nullptr && s_ruleCount < DBG_MAX_RULES )
	{
		s_rule[ s_ruleCount ].win = win;
		s_rule[ s_ruleCount ].tab = tab;
		++s_ruleCount;
	}
	return win;
}

/// An action that destroys or takes away, on every peer: red-edged, and red when pressed - not the theme's gold, which says "go".
/// Disabled keeps the theme's grey, so a greyed danger button reads as unavailable, not as a warning.
static void debugStyleDanger( GameWindow *btn )
{
	if( btn == nullptr )
		return;
	GadgetButtonSetEnabledColor								( btn, DBG_DANGER_BG );
	GadgetButtonSetEnabledBorderColor					( btn, DBG_DANGER_EDGE );
	GadgetButtonSetHiliteColor								( btn, DBG_DANGER_HOT );
	GadgetButtonSetHiliteBorderColor					( btn, DBG_DANGER_HOTEDGE );
	GadgetButtonSetEnabledSelectedColor				( btn, DBG_DANGER_DOWN );
	GadgetButtonSetEnabledSelectedBorderColor	( btn, CodeGuiGetTheme().textNormal );
	GadgetButtonSetHiliteSelectedColor				( btn, DBG_DANGER_DOWN );
	GadgetButtonSetHiliteSelectedBorderColor	( btn, CodeGuiGetTheme().textNormal );
}

/// The active tab is DISABLED (selectTab: it must not take a press or keep a touch's hilite), and disabled used to draw it in
/// the theme's grey - "you are here" read as "unavailable". A tab button is only ever disabled for being the active one, so its
/// disabled look IS the active look: gold label, gold edge, a lifted fill, and a gold bar under it (debugMenuDrawDecor).
static void debugStyleTab( GameWindow *btn )
{
	if( btn == nullptr )
		return;
	const CodeGuiTheme &theme = CodeGuiGetTheme();
	GadgetButtonSetDisabledColor							( btn, DBG_TAB_ACTIVE );
	GadgetButtonSetDisabledBorderColor				( btn, theme.accent );
	GadgetButtonSetDisabledSelectedColor			( btn, DBG_TAB_ACTIVE );
	GadgetButtonSetDisabledSelectedBorderColor( btn, theme.accent );
	btn->winSetDisabledTextColors( theme.accent, theme.textShadow );
}

/// The result lines say what happened to the last press; the first word decides the colour.
static Color debugResultColor( const UnicodeString &text )
{
	if( text.startsWith( L"Sent" ) || text.startsWith( L"Radar forced" ) )
		return DBG_GOOD;
	if( text.startsWith( L"Refused" ) || text.startsWith( L"Disabled" ) || text.startsWith( L"Pick" )
			|| text.startsWith( L"Template" ) )
		return DBG_WARN;
	return CodeGuiGetTheme().textNormal;
}

//-------------------------------------------------------------------------------------------------
/** May we issue a SYNCHRONISED cheat from here?
	*
	* Cheats are messages in the 1000..1999 network band, sent with an execution frame and re-delivered on every peer.
	* This tests only where appending a message is illegal; deliberately NOT TheNetwork or getGameMode(). */
//-------------------------------------------------------------------------------------------------
static const WideChar *debugSyncedCheatsRefusal( void )
{
	if( TheGameLogic == nullptr || ThePlayerList == nullptr || TheMessageStream == nullptr )
		return L"no live match";

	// GameMessage's constructor dereferences ThePlayerList->getLocalPlayer() unconditionally
	// (MessageStream.cpp:54). A null there is a release-build crash, not an assert.
	if( ThePlayerList->getLocalPlayer() == nullptr )
		return L"no local player";

	if( TheGameLogic->isInGame() == FALSE )
		return L"no live match";
	if( TheGameLogic->isInShellGame() )
		return L"shell map, not a match";

	// A replay feeds TheCommandList straight from the recording; an injected order would be a
	// divergence from the file rather than a cheat.
	if( TheGameLogic->isInReplayGame() )
		return L"this is a replay";

	// Any peer's cheat orders replicate correctly, but with a second human in the match the simulation refuses
	// them (GameLogic::gxCheatsAllowed); this mirrors that so the buttons say so. A relay-proven admin is exempt.
	// Uses the NETWORK slot orders are signed with (Network.cpp gxSealAdminOrder): observers share one Player.
	const Int localSlot = ( TheNetwork != nullptr ) ? (Int)TheNetwork->getLocalPlayerID() : -1;
	const Bool adminSlot = localSlot >= 0 && localSlot < MAX_SLOTS && ( TheGameLogic->getGxAdminSlotMask() & ( (UnsignedInt64)1 << localSlot ) ) != 0;
	// GeneralsX: HOST CHEATS - the host of a match whose lobby turned Host Cheats on is in that mask too (startNewGame).
	if( !GameLogic::gxCheatsAllowed() && !adminSlot )
		return L"more than one human in this match - only the server's admins, and the host when the lobby turned Host Cheats on, may cheat";
	// An admin slot signs its orders with this match's key (GameClient/GXAdminKey.h); without one, every peer would
	// refuse them, so say so instead of sending.
	if( !GameLogic::gxCheatsAllowed() && !gxAdminKeyState().matchOk )
		return L"you may cheat in this match, but this client holds no key for it";

	return nullptr;
}

//-------------------------------------------------------------------------------------------------
/** Client-only debug toggles - the radar force-on and the read-only player panel.
	*
	* Nothing behind this gate touches logic state, so a network game is not a reason to refuse ON SYNC GROUNDS.
	* It is on FAIRNESS grounds: what these tools show is what the fog of war and
	* the build order hide, so anything that reads ANOTHER player's state also asks debugOthersRefusal() below. */
//-------------------------------------------------------------------------------------------------
static Bool debugClientToolsAllowed( void )
{
	return ( TheGameLogic != nullptr && TheGameLogic->isInGame() &&
					 TheGameLogic->isInShellGame() == FALSE &&
					 ThePlayerList != nullptr && ThePlayerList->getLocalPlayer() != nullptr );
}

//-------------------------------------------------------------------------------------------------
/** May this menu show OTHER players' state? Null when it may, else the reason.
	*
	* Asked by everything here that reads another player: the Players tab, Force radar, the Cheats and Spawn target lines'
	* cash / power / counts, the Stats tab's world counts and a Random enemy's real general in the target list. The rule
	* and its reasoning are GXDebugIntelGate.h: a replay, an observer seat, a defeated player, a game that is not a
	* network game, or a network game with no second human. A player still playing against another human is refused.
	* Read per call: a defeat flips it mid-match. */
//-------------------------------------------------------------------------------------------------
static const WideChar *debugOthersRefusal( void )
{
	const Bool playback = TheRecorder != nullptr && TheRecorder->isPlaybackMode();
	const Bool network = TheNetwork != nullptr || ( TheGameLogic != nullptr && TheGameLogic->isInMultiplayerGame() );
	const Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;
	if( GXDebugIntel::mayShowOthersFor( playback, network, GameLogic::gxCheatsAllowed(), local ) )
		return nullptr;
	return L"you are playing a network match against another human (it opens to a spectator, a defeated player or a replay)";
}

/// May this menu show p's own economy and counts? Your own always; anyone else's only where debugOthersRefusal() allows.
static Bool debugMayShowPlayer( const Player *p )
{
	if( p != nullptr && ThePlayerList != nullptr && p == ThePlayerList->getLocalPlayer() )
		return TRUE;
	return debugOthersRefusal() == nullptr;
}

//-------------------------------------------------------------------------------------------------
/** Echo one line of cheat feedback.
	*
	* Written to BOTH result labels, because the Cheats pane and the Spawn pane are separate hidden
	* containers and only one of them is on screen at a time. beginCheatOrder()'s refusals ("not in a
	* live match", "pick a target player first") come through here, so a Spawn button that declined
	* has to be able to say so on the pane the user is actually looking at. Writing the label of a
	* hidden pane is free - GadgetStaticTextSetText only re-lays out a DisplayString. */
//-------------------------------------------------------------------------------------------------
static void setCheatResult( const UnicodeString &text )
{
	const Color color = debugResultColor( text );
	if( s_cheatResult )
	{
		debugSetLine( s_cheatResult, text );
		debugTextColor( s_cheatResult, color );
	}
	if( s_spawnResult )
	{
		debugSetLine( s_spawnResult, text );
		debugTextColor( s_spawnResult, color );
	}
}

//-------------------------------------------------------------------------------------------------
// CAMERA TAB - the ported Extras sliders /////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static void refreshUncapPitchLabel( void )
{
	if( s_buttonUncapPitch )
		GadgetButtonSetText( s_buttonUncapPitch, s_uncapPitch
			? UnicodeString( L"Uncap pitch: on" ) : UnicodeString( L"Uncap pitch: off" ) );
}

//-------------------------------------------------------------------------------------------------
/** The pitch row's range follows the Uncap pitch toggle. GSM_SET_MIN_MAX puts the thumb at the new minimum, so the
	* position is put back, pinned into the new range; returns TRUE when pinning moved it. */
static Bool setPitchSliderRange( Bool uncapped )
{
	GameWindow *slider = s_slider[2];
	if( slider == nullptr || TheWindowManager == nullptr )
		return FALSE;
	const Int lo = uncapped ? View::DebugCameraPitchLo : View::CameraPitchLo;
	const Int hi = uncapped ? View::DebugCameraPitchHi : View::CameraPitchHi;
	const Int was = GadgetSliderGetPosition( slider );
	TheWindowManager->winSendSystemMsg( slider, GSM_SET_MIN_MAX, lo, hi );
	const Int now = was < lo ? lo : ( was > hi ? hi : was );
	GadgetSliderSetPosition( slider, now );
	return now != was;
}

//-------------------------------------------------------------------------------------------------
static void refreshSliderValueLabel( Int i )
{
	// GadgetSliderGetPosition null-checks the SliderData but NOT the window (GadgetSlider.h), so the
	// window test has to happen out here.
	if( i < 0 || i >= DBG_NUM_SLIDERS || s_slider[i] == nullptr || s_sliderValue[i] == nullptr )
		return;

	UnicodeString txt;
	txt.format( L"%d", GadgetSliderGetPosition( s_slider[i] ) );
	GadgetStaticTextSetText( s_sliderValue[i], txt );
}

//-------------------------------------------------------------------------------------------------
static void loadSlidersFromPrefs( void )
{
	if( s_pref == nullptr )
		return;

	// Same conversions the Extras screen used: the two scale factors live as 0..2 reals in the pref
	// file and as integer percents on the slider.
	// Rounded, and draw distance through View's resolver - see the
	// matching note in ExtrasMenu.cpp. Truncating opened the shipped 1.05 as 104. Still read from
	// s_pref, so a Config-tab edit of the key reaches the slider and Camera Apply keeps it.
	const Int values[ DBG_NUM_SLIDERS ] =
	{
		(Int)View::getPrefMaxCameraHeight( *s_pref ),		// not the pref getter: it never allows the Debug range
		(Int)View::getPrefMinCameraHeight( *s_pref ),
		(Int)( View::getPrefCameraPitch( *s_pref ) + 0.5f ),		// see ExtrasMenuInit
		(Int)( s_pref->getScrollFactor() * 100.0f + 0.5f ),
		(Int)( View::getPrefTerrainDrawDistanceScale( *s_pref ) * 100.0f + 0.5f )
	};

	s_uncapPitch = View::getPrefCameraPitchUncapped( *s_pref );
	setPitchSliderRange( s_uncapPitch );
	refreshUncapPitchLabel();
	for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
	{
		if( s_slider[i] )
			GadgetSliderSetPosition( s_slider[i], values[i] );
		refreshSliderValueLabel( i );
	}
	// The pitch slider now shows the file, not a move the player made (a Config-tab edit lands here too).
	s_pitchEdit = PITCH_UNTOUCHED;
	refreshCameraNote();
}

//-------------------------------------------------------------------------------------------------
/** Apply the sliders to the running game and to the preference file.
	*
	* Writing TheWritableGlobalData is what makes the change visible now; writing the pref map is what
	* survives the session. Both halves are carried over from ExtrasMenu::saveExtras(). */
//-------------------------------------------------------------------------------------------------
static void applySlidersToPrefs( void )
{
	if( s_pref == nullptr || TheWritableGlobalData == nullptr )
		return;

	// Read before the loop below resets it: whether this Apply carries a pitch the player moved or reset.
	const Bool pitchEdited = s_pitchEdit != PITCH_UNTOUCHED;

	// Uncap pitch first: the pitch reader below (View::getPrefCameraPitch) and the whole-map max follow it.
	const Bool wasUncapped = View::isCameraPitchUncapped();
	View::setPrefCameraPitchUncapped( *s_pref, s_uncapPitch );
	View::setCameraPitchUncapped( s_uncapPitch );

	for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
	{
		if( s_slider[i] == nullptr )
			continue;

		const Int val = GadgetSliderGetPosition( s_slider[i] );
		if( val <= 0 )
			continue;

		AsciiString prefString;

		switch( i )
		{
			case 0:
				TheWritableGlobalData->m_maxCameraHeight = (Real)val;
				prefString.format( "%d", val );
				break;
			case 1:
				TheWritableGlobalData->m_minCameraHeight = (Real)val;
				prefString.format( "%d", val );
				break;
			case 2:
				// Through View's one writer, and only for a slider the
				// player moved or reset - it may remove the key, so it bypasses the shared assignment below.
				// See saveExtras in ExtrasMenu.cpp.
				if( s_pitchEdit == PITCH_DEFAULTS )
					View::clearPrefCameraPitch( *s_pref );
				else if( s_pitchEdit == PITCH_MOVED )
					View::setPrefCameraPitch( *s_pref, val );
				s_pitchEdit = PITCH_UNTOUCHED;
				continue;
			case 3:
				// ScrollFactor is stored as an integer percent; OptionPreferences::getScrollFactor
				// divides by 100 on the way back out.
				TheWritableGlobalData->m_keyboardScrollFactor = val / 100.0f;
				prefString.format( "%d", val );
				break;
			case 4:
				// Write the draw-distance scale as the real it is.
				// View::getPrefTerrainDrawDistanceScale() atof's the string and takes only 1.00-2.00, so the
				// raw slider percent ("105") would be ignored on reopen and the slider would not keep its place.
				TheWritableGlobalData->m_terrainDrawDistanceScale = val / 100.0f;
				prefString.format( "%.2f", val / 100.0f );
				break;
			default:
				continue;
		}

		(*s_pref)[ s_sliderSpecs[i].prefKey ] = prefString;
	}

	// Mark the pair when it leaves the launcher's range, so startup keeps it
	// instead of clamping it back to 1000 / 50 (View.cpp, getPrefMaxCameraHeight).
	if( s_slider[0] != nullptr && s_slider[1] != nullptr )
		View::setPrefDebugCameraHeights( *s_pref, TheWritableGlobalData->m_minCameraHeight, TheWritableGlobalData->m_maxCameraHeight );

	// Push the camera settings into the live view.
	// The view does not read TheGlobalData per frame. View::View snapshots the height limits
	// (View.cpp:99-100) and the default pitch (View.cpp:104) at construction, and W3DView only
	// recomputes them inside setCameraHeightAboveGroundLimitsToDefault/setDefaultPitch. Writing
	// the global alone left these three sliders with no visible effect until the next GameLogic
	// reset re-created the view. OptionsMenu.cpp:891 re-applies the limits the same way after a
	// resolution change.
	if( TheTacticalView != nullptr )
	{
		TheTacticalView->setCameraHeightAboveGroundLimitsToDefault();
		TheTacticalView->setDefaultPitch( DEG_TO_RADF( View::getPrefCameraPitch( *s_pref ) ) );

		// Keep the camera height, pinned into the new limits, so it moves now. setZoom( getZoom() ) is not a
		// round trip (lifts the camera ~44% per Apply); setHeightAboveGround is the wheel's own clamp.
		// Then setZoom( height / max above ground ) re-bases the zoom on the new limits.
		// Both stay out of the shell's scripted camera. A changed pitch goes live the same way.
		if( TheGameLogic != nullptr && TheGameLogic->isInGame() && !TheGameLogic->isInShellGame() )
		{
			TheTacticalView->setHeightAboveGround( TheTacticalView->getHeightAboveGround() );
			const Real maxAbove = TheTacticalView->getZoomReferenceHeight();	// setZoom's own scale
			if( maxAbove > 0.0f )
				TheTacticalView->setZoom( TheTacticalView->getHeightAboveGround() / maxAbove );
			if( pitchEdited )
				TheTacticalView->setPitch( TheTacticalView->getDefaultPitch() );
			// Uncap pitch turned off: a tilt past the player's range made while it was on comes back inside it now.
			if( wasUncapped && !s_uncapPitch )
			{
				Real pitchLo, pitchHi;
				View::getPlayerPitchRange( &pitchLo, &pitchHi );
				const Real pitchNow = TheTacticalView->getPitch();
				if( pitchNow < pitchLo || pitchNow > pitchHi )
					TheTacticalView->setPitch( pitchNow < pitchLo ? pitchLo : pitchHi );
			}
		}
	}

	s_pref->write();
	refreshCameraNote();
}

//-------------------------------------------------------------------------------------------------
static void setSliderDefaults( void )
{
	s_uncapPitch = FALSE;
	setPitchSliderRange( FALSE );
	refreshUncapPitchLabel();
	for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
	{
		// Pitch shows the data default, rounded, and Camera Apply removes
		// the choice; the table's 37 was stored as a choice below the default.
		const Int def = ( i == 2 ) ? (Int)( TheGlobalData->m_cameraPitch + 0.5f ) : s_sliderSpecs[i].defVal;
		if( s_slider[i] )
			GadgetSliderSetPosition( s_slider[i], def );
		refreshSliderValueLabel( i );
	}
	s_pitchEdit = PITCH_DEFAULTS;
}

//-------------------------------------------------------------------------------------------------
// CONFIG TAB /////////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

struct DebugProbeDir
{
	const char *directory;
	const char *mask;
};

// ArchiveFileSystem keeps m_archiveFileMap protected and exposes no way to enumerate the archives it
// loaded, so the loaded set is recovered by asking which archive actually provides a file. These
// four directories are the ones that matter when a screen or a rule misbehaves, and they are the
// only ones small enough to walk interactively: the override test below stats the local disk once
// per file, so a probe over Art\W3D (10k+ entries) would stall the frame for the better part of a
// second. They cover INI*.big, Window*.big, Maps*.big, the text archives, and every Patch*.big that
// shadows one of them.
static const DebugProbeDir s_probeDirs[] =
{
	{ "Data\\INI\\",	"*.ini" },
	{ "Window\\",			"*.wnd" },
	{ "Maps\\",				"*.map" },
	{ "Data\\",				"*.csf" }
};
enum { DBG_NUM_PROBE_DIRS = sizeof( s_probeDirs ) / sizeof( s_probeDirs[0] ) };

//-------------------------------------------------------------------------------------------------
static void addReportLine( Int &rows, const UnicodeString &text, Color color )
{
	if( s_listResolved == nullptr || rows >= DBG_MAX_REPORT_ROWS )
		return;

	GadgetListBoxAddEntryText( s_listResolved, text, color, -1 );
	++rows;
}

//-------------------------------------------------------------------------------------------------
/** Build the read-only "what actually resolved" report.
	*
	* Two questions, one walk. Which archives are live (an archive is live if it wins at least one
	* probed file), and what shadows what: FileSystem::doesFileExist consults TheLocalFileSystem
	* first, so a loose file on disk takes instance 0 and pushes every archive copy down one; below
	* that, instance N of getArchiveFile() is the Nth archive providing the same path, in the order
	* the multimap holds them. Anything with more than one provider is an override. */
//-------------------------------------------------------------------------------------------------
static void refreshResolvedConfig( void )
{
	if( s_listResolved == nullptr )
		return;

	GadgetListBoxReset( s_listResolved );

	const CodeGuiTheme &theme = CodeGuiGetTheme();
	Int rows = 0;

	if( TheArchiveFileSystem == nullptr )
	{
		addReportLine( rows, UnicodeString( L"TheArchiveFileSystem is not up yet." ), theme.textNormal );
		s_configLoaded = TRUE;
		return;
	}

	typedef std::map<AsciiString, Int> ArchiveHitMap;
	ArchiveHitMap winners;						// archive name -> number of probed files it wins
	std::vector<UnicodeString> overrides;
	Int probedFiles = 0;

	for( Int d = 0; d < DBG_NUM_PROBE_DIRS; ++d )
	{
		FilenameList files;
		TheArchiveFileSystem->getFileListInDirectory( AsciiString::TheEmptyString,
																									AsciiString( s_probeDirs[d].directory ),
																									AsciiString( s_probeDirs[d].mask ),
																									files, TRUE );

		for( FilenameListIter it = files.begin(); it != files.end(); ++it )
		{
			const AsciiString &path = *it;
			++probedFiles;

			// Instance 0 is the winner as far as the archives are concerned; a loose file on disk beats
			// all of them and is reported separately because it is the single most confusing override.
			ArchiveFile *winner = TheArchiveFileSystem->getArchiveFile( path, 0 );
			if( winner == nullptr )
				continue;

			winners[ winner->getName() ]++;

			const Bool loose = ( TheLocalFileSystem != nullptr &&
													 TheLocalFileSystem->doesFileExist( path.str() ) );
			ArchiveFile *shadowed = TheArchiveFileSystem->getArchiveFile( path, 1 );

			if( loose == FALSE && shadowed == nullptr )
				continue;
			if( (Int)overrides.size() >= DBG_MAX_REPORT_ROWS )
				continue;

			UnicodeString line;
			if( loose )
				line.format( L"%S  <-  loose file on disk  (over %S)", path.str(), winner->getName().str() );
			else
				line.format( L"%S  <-  %S  (over %S)", path.str(), winner->getName().str(),
										 shadowed->getName().str() );
			overrides.push_back( line );
		}
	}

	UnicodeString line;

	line.format( L"ARCHIVES PROVIDING CONTENT  (%d probed files)", probedFiles );
	addReportLine( rows, line, theme.accent );

	for( ArchiveHitMap::const_iterator a = winners.begin(); a != winners.end(); ++a )
	{
		line.format( L"  %S   %d file(s) win", a->first.str(), a->second );
		addReportLine( rows, line, theme.textNormal );
	}

	line.format( L"OVERRIDES  (%d)", (Int)overrides.size() );
	addReportLine( rows, line, theme.accent );

	if( overrides.empty() )
		addReportLine( rows, UnicodeString( L"  nothing is being shadowed" ), theme.textNormal );

	for( size_t o = 0; o < overrides.size(); ++o )
		addReportLine( rows, overrides[o], theme.textNormal );

	// The handful of resolved values this screen can actually change, so the read-only pane and the
	// editable pane can be compared side by side.
	if( TheGlobalData )
	{
		addReportLine( rows, UnicodeString( L"RESOLVED CAMERA / TERRAIN VALUES" ), theme.accent );

		line.format( L"  MaxCameraHeight            %.1f", TheGlobalData->m_maxCameraHeight );
		addReportLine( rows, line, theme.textNormal );
		line.format( L"  MinCameraHeight            %.1f", TheGlobalData->m_minCameraHeight );
		addReportLine( rows, line, theme.textNormal );
		// The view's, not TheGlobalData's: a chosen pitch lives in the view (see View::init).
		line.format( L"  CameraPitch                %.1f", TheTacticalView != nullptr
			? RAD_TO_DEGF( TheTacticalView->getDefaultPitch() ) : TheGlobalData->m_cameraPitch );
		addReportLine( rows, line, theme.textNormal );
		line.format( L"  KeyboardScrollFactor       %.2f", TheGlobalData->m_keyboardScrollFactor );
		addReportLine( rows, line, theme.textNormal );
		line.format( L"  TerrainDrawDistanceScale   %.2f", TheGlobalData->m_terrainDrawDistanceScale );
		addReportLine( rows, line, theme.textNormal );
	}

	s_configLoaded = TRUE;
}

//-------------------------------------------------------------------------------------------------
/** Fill the editable pane from the live preference map.
	*
	* OptionPreferences IS a std::map<AsciiString,AsciiString> (UserPreferences derives from it), so
	* this is the real resolved user config, not a curated copy of it. */
//-------------------------------------------------------------------------------------------------
static void refreshPrefList( void )
{
	if( s_listPrefs == nullptr )
		return;

	GadgetListBoxReset( s_listPrefs );
	s_prefRowKeys.clear();

	if( s_pref == nullptr )
		return;

	const CodeGuiTheme &theme = CodeGuiGetTheme();

	for( OptionPreferences::const_iterator it = s_pref->begin(); it != s_pref->end(); ++it )
	{
		UnicodeString line;
		line.format( L"%S = %S", it->first.str(), it->second.str() );

		const Int row = GadgetListBoxAddEntryText( s_listPrefs, line, theme.textNormal, -1 );
		if( row < 0 )
			break;		// listbox is full; listLength is a hard cap

		s_prefRowKeys.push_back( it->first );
	}
}

//-------------------------------------------------------------------------------------------------
static void onPrefRowSelected( void )
{
	if( s_listPrefs == nullptr || s_entryPrefValue == nullptr || s_pref == nullptr )
		return;

	Int sel = -1;
	GadgetListBoxGetSelected( s_listPrefs, &sel );
	if( sel < 0 || sel >= (Int)s_prefRowKeys.size() )
		return;

	UnicodeString value;
	value.translate( (*s_pref)[ s_prefRowKeys[sel] ] );
	GadgetTextEntrySetText( s_entryPrefValue, value );
}

//-------------------------------------------------------------------------------------------------
static void applyPrefEdit( void )
{
	if( s_listPrefs == nullptr || s_entryPrefValue == nullptr || s_pref == nullptr )
		return;

	Int sel = -1;
	GadgetListBoxGetSelected( s_listPrefs, &sel );
	if( sel < 0 || sel >= (Int)s_prefRowKeys.size() )
		return;

	const AsciiString key = s_prefRowKeys[sel];

	AsciiString value;
	value.translate( GadgetTextEntryGetText( s_entryPrefValue ) );
	(*s_pref)[ key ] = value;

	// Keep the two panes honest with each other: the row text is stale the instant the map changes,
	// and the sliders share four of these keys.
	refreshPrefList();
	if( sel < (Int)s_prefRowKeys.size() )
		GadgetListBoxSetSelected( s_listPrefs, sel );
	loadSlidersFromPrefs();
}

//-------------------------------------------------------------------------------------------------
// SAVES TAB //////////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static void refreshSaveList( void )
{
	if( s_listSaves == nullptr || TheGameState == nullptr )
		return;

	// SLLT_LOAD_ONLY so the list is purely the files on disk; the "new save game" pseudo-row the
	// save layouts prepend carries null item data and would just be a dead row here.
	TheGameState->populateSaveGameListbox( s_listSaves, SLLT_LOAD_ONLY );
}

//-------------------------------------------------------------------------------------------------
/** Load the selected save.
	*
	* Mirrors PopupSaveLoad::doLoadGame(), including the two different preambles: from the shell the
	* logic has to be told a single-player game is starting, from inside a game the quit menu has to
	* go away first. The overlay is torn down before the load because loadGame resets the engine. */
//-------------------------------------------------------------------------------------------------
static void doLoadSelectedSave( void )
{
	if( s_listSaves == nullptr || TheGameState == nullptr || TheGameLogic == nullptr )
		return;

	Int sel = -1;
	GadgetListBoxGetSelected( s_listSaves, &sel );
	if( sel < 0 )
		return;

	AvailableGameInfo *info = (AvailableGameInfo *)GadgetListBoxGetItemData( s_listSaves, sel );
	if( info == nullptr )
		return;

	// Copy before the teardown: the item data points into GameState's available-games list, which
	// clearAvailableGames() frees, and loadGame takes it by value for exactly that reason.
	AvailableGameInfo gameInfo = *info;

	// before anything is torn down; see SaveLoadFeedback.cpp
	if( gateSaveLoad( gameInfo.filename, doLoadSelectedSave ) )
		return;

	DebugMenuClose();

	if( TheShell != nullptr && TheShell->isShellActive() == FALSE )
	{
		destroyQuitMenu();
	}
	else
	{
		if( TheTransitionHandler )
		{
			TheTransitionHandler->remove( "MainMenuLoadReplayMenu" );
			TheTransitionHandler->remove( "MainMenuLoadReplayMenuBack" );
		}
		TheGameLogic->prepareNewGame( GAME_SINGLE_PLAYER, DIFFICULTY_NORMAL, 0 );
	}

	const SaveCode loadResult = TheGameState->loadGame( gameInfo );
	presentLoadResult( loadResult, gameInfo.filename );
	if( loadResult != SC_OK )
	{
		if( TheGameLogic->isInGame() )
			TheGameLogic->clearGameData( FALSE );
		TheGameEngine->reset();
		TheShell->showShell( TRUE );
	}
}

//-------------------------------------------------------------------------------------------------
/** Save-anywhere.
	*
	* GameState::saveGame() itself has no notion of "you may only save between missions" - that rule
	* lives entirely in the PopupSaveLoad UI, which only ever offers SLLT_SAVE_ONLY at a mission
	* boundary. Passing an empty filename makes it mint the next Save000N.sav itself. */
//-------------------------------------------------------------------------------------------------
static void doSaveHere( void )
{
	if( TheGameState == nullptr || TheGameLogic == nullptr )
		return;

	if( TheGameLogic->isInGame() == FALSE || TheGameLogic->isInShellGame() ||
			TheGameLogic->isInReplayGame() )
		return;

	// see SaveLoadFeedback.cpp
	if( refuseNetworkMatchSave() )
		return;

	UnicodeString desc;
	if( s_entrySaveDesc )
		desc = GadgetTextEntryGetText( s_entrySaveDesc );
	if( desc.isEmpty() )
		desc = UnicodeString( L"Debug save" );

	presentSaveResult( TheGameState->saveGame( AsciiString::TheEmptyString, desc, SAVE_FILE_TYPE_NORMAL ) );
	refreshSaveList();
}

// CHEATS: every cheat below is a network order aimed at a CHOSEN player.
// The target travels as a PLAYER INDEX, the one identifier lockstep-identical on every peer; the net slot is
// overwritten by the sender's. Index 0 is the neutral player and handlers refuse it, so targets start at 1.

/// Does this viewer see the REAL colours (a replay, an observer seat, a defeated player - the HUD's own gxViewerMaySeeFeed test)
/// rather than the apparent ones a player still playing gets? Read per call: defeat flips it mid-match.
static Bool debugViewerSeesReal( void )
{
	Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;
	return GXSpectatorFeed::viewerMaySeeFeedFor( TheRecorder != nullptr && TheRecorder->isPlaybackMode(), local );
}
/// What debugViewerSeesReal() said when the target list was last built; the list is rebuilt when it changes (a defeat).
static Int s_cheatViewerSeesReal = -1;
/// Likewise debugOthersRefusal() == nullptr, which decides the rows' general:
/// a list built where it was allowed must not survive into a match where it is not.
static Int s_cheatOthersShown = -1;

//-------------------------------------------------------------------------------------------------
/** Would the target listbox come out different from what is in it right now?
	*
	* The roster only changes at newGame, but this screen survives a match transition, so the list has
	* to notice. Comparing NameKeyTypes rather than Player pointers is deliberate: a cached Player* is
	* dangling the moment PlayerList is rebuilt, and comparing a dangling pointer is exactly the class
	* of bug this whole screen keeps tripping over. NameKeyType is a 32-bit int. */
//-------------------------------------------------------------------------------------------------
static Bool cheatRosterChanged( void )
{
	if( ThePlayerList == nullptr )
		return FALSE;								// nothing to build from; refreshCheatTargets would bail anyway

	const Int count = ThePlayerList->getPlayerCount();
	if( count != s_cheatRosterCount )
		return TRUE;
	if( (Int)debugViewerSeesReal() != s_cheatViewerSeesReal )
		return TRUE;								// the row colours depend on it: a defeated player now sees the real ones
	if( (Int)( debugOthersRefusal() == nullptr ) != s_cheatOthersShown )
		return TRUE;								// the rows' general depends on it (debugFactionName)

	for( Int i = 0; i < count && i < MAX_PLAYER_COUNT; ++i )
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		const NameKeyType key = ( p != nullptr ) ? p->getPlayerNameKey() : NAMEKEY_INVALID;
		if( key != s_cheatRosterKey[i] )
			return TRUE;
	}

	return FALSE;
}

//-------------------------------------------------------------------------------------------------
/** The colour a player row is drawn in, as the GX spectator rows draw it (GXSpectatorHud.inl applyApparent):
	* a PLAYER still playing sees every other player's colour the way retail's Diplomacy screen shows it
	* (GameSlot::getApparentColor - an enemy who picked Random keeps the Random swatch); a replay viewer, observer,
	* defeated player or the row's own owner sees the real one. Lifted 35% toward white (InGameUI brightenForText) so the
	* dark palette entries stay readable on the debug panel's dark ground. */
//-------------------------------------------------------------------------------------------------
static Color debugRowColor( Player *p )
{
	Color c = p->getPlayerColor();
	Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;
	// The HUD's own viewer test (InGameUI gxViewerMaySeeFeed): a replay, an observer seat or a DEFEATED player sees the real
	// colours - isPlayerObserver() alone misses the defeated one.
	const Bool spectator = debugViewerSeesReal();
	const Bool apparent = local != nullptr && !spectator && p != local;
	if( apparent && TheGameInfo != nullptr && TheMultiplayerSettings != nullptr )
	{
		Int slot = -1;
		for( Int s = 0; s < MAX_SLOTS; ++s )
			if( ThePlayerList->getPlayerFromSlotIndex( s ) == p ) { slot = s; break; }
		const GameSlot *gs = ( slot >= 0 ) ? TheGameInfo->getConstSlot( slot ) : nullptr;
		// No lobby slot (Generals Challenge registers only the local one): keep the player's own colour - getColor( -1 )
		// would answer the Random swatch for every map-defined opponent.
		const MultiplayerColorDefinition *cd = ( gs != nullptr ) ? TheMultiplayerSettings->getColor( gs->getApparentColor() ) : nullptr;
		if( cd != nullptr )
			c = cd->getColor();
	}
	UnsignedByte r = 0, g = 0, b = 0, a = 255;
	GameGetColorComponents( c, &r, &g, &b, &a );
	const Real k = 0.35f;
	return GameMakeColor( (Int)( r + ( 255 - r ) * k ), (Int)( g + ( 255 - g ) * k ), (Int)( b + ( 255 - b ) * k ), a );
}

//-------------------------------------------------------------------------------------------------
/** The general a target-list row names. The real one where debugOthersRefusal()
	* allows it; otherwise, for anyone but you, the lobby slot's apparent one (GameSlot::getApparentPlayerTemplateDisplayName:
	* an enemy who picked Random stays "Random", as on retail's Diplomacy screen). A player with no lobby slot keeps the
	* real one, as debugRowColor keeps its colour. */
//-------------------------------------------------------------------------------------------------
static UnicodeString debugFactionName( const Player *p, const PlayerTemplate *pt )
{
	const Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;
	if( p != local && TheGameInfo != nullptr && debugOthersRefusal() != nullptr )
	{
		for( Int s = 0; s < MAX_SLOTS; ++s )
		{
			if( ThePlayerList->getPlayerFromSlotIndex( s ) != p )
				continue;
			const GameSlot *gs = TheGameInfo->getConstSlot( s );
			if( gs != nullptr )
				return gs->getApparentPlayerTemplateDisplayName();
			break;
		}
	}
	return pt->getDisplayName();
}

//-------------------------------------------------------------------------------------------------
/** Rebuild the target list, preserving the selection by player index.
	*
	* Mirrors refreshPrefList(): GadgetListBoxReset, then GadgetListBoxAddEntryText per row with a
	* parallel index vector. Only called when cheatRosterChanged() says so - rebuilding at 4 Hz would
	* clear the selection out from under the user between aiming and pressing. */
//-------------------------------------------------------------------------------------------------
static void refreshCheatTargets( void )
{
	if( s_listCheatTarget == nullptr || ThePlayerList == nullptr )
		return;

	Int keep = -1;
	GadgetListBoxGetSelected( s_listCheatTarget, &keep );
	const Int keptIndex = ( keep >= 0 && keep < (Int)s_cheatTargetIndex.size() )
												? s_cheatTargetIndex[keep] : -1;

	GadgetListBoxReset( s_listCheatTarget );
	s_cheatTargetIndex.clear();

	Player *local = ThePlayerList->getLocalPlayer();
	const Int count = ThePlayerList->getPlayerCount();

	s_cheatRosterCount = count;
	s_cheatViewerSeesReal = (Int)debugViewerSeesReal();
	s_cheatOthersShown = (Int)( debugOthersRefusal() == nullptr );
	for( Int i = 0; i < MAX_PLAYER_COUNT; ++i )
	{
		Player *p = ( i < count ) ? ThePlayerList->getNthPlayer( i ) : nullptr;
		s_cheatRosterKey[i] = ( p != nullptr ) ? p->getPlayerNameKey() : NAMEKEY_INVALID;
	}

	for( Int i = 1; i < count; ++i )				// 0 is neutral, the handlers refuse it
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		if( p == nullptr )
			continue;

		// An unused slot is a live Player with a null template. Offering it as a target would just be
		// a button that silently does nothing.
		const PlayerTemplate *pt = p->getPlayerTemplate();
		if( pt == nullptr )
			continue;

		UnicodeString name = p->getPlayerDisplayName();
		if( name.isEmpty() )
			name.translate( p->getPlayerName() );

		UnicodeString line;
		line.format( L"%d   %s   -   %s   %s%s", i, name.str(), debugFactionName( p, pt ).str(),
								 ( p->getPlayerType() == PLAYER_HUMAN ) ? L"human" : L"AI",
								 ( p == local ) ? L"   (you)" : L"" );

		const Int row = GadgetListBoxAddEntryText( s_listCheatTarget, line, debugRowColor( p ), -1 );
		if( row < 0 )
			break;										// listbox is full; listLength is a hard cap

		s_cheatTargetIndex.push_back( i );
	}

	// Restore the previous target - this list's, or the one picked before the menu was last closed in this match -
	// or pre-select the local player on a fresh list when it is still playing. A spectator or a defeated player gets NO
	// row: selectedCheatTarget() then falls back to themselves, where Spawn and every other order are refused with a
	// clear line, so nothing is aimed at a live player they did not pick. An IMPLICIT target on a
	// screen with a "Defeat player" button is a bad idea: this way the highlighted row always says who is about to be hit.
	Int want = keptIndex;
	for( size_t r = 0; want < 0 && cheatPickRemembered() && r < s_cheatTargetIndex.size(); ++r )
	{
		const Player *p = ThePlayerList->getNthPlayer( s_cheatTargetIndex[r] );
		if( p != nullptr && p->getPlayerNameKey() == s_cheatPickKey )
			want = s_cheatTargetIndex[r];
	}
	if( want < 0 && local != nullptr && local->isPlayerActive() )
		want = (Int)local->getPlayerIndex();

	for( size_t r = 0; r < s_cheatTargetIndex.size(); ++r )
	{
		if( s_cheatTargetIndex[r] == want )
		{
			GadgetListBoxSetSelected( s_listCheatTarget, (Int)r );
			break;
		}
	}
	debugTargetPickersFill();		// the Spawn and Powers drop-downs show the same rows and the same pick
}

//-------------------------------------------------------------------------------------------------
/** The player every cheat below aims at, read at press time rather than tracked through GLM_ events.
	*
	* Falls back to the local player so the screen is still useful before anything is picked - which is
	* also what makes the three converted buttons behave like they used to out of the box. */
//-------------------------------------------------------------------------------------------------
static Int selectedCheatTarget( void )
{
	Int sel = -1;
	if( s_listCheatTarget )
		GadgetListBoxGetSelected( s_listCheatTarget, &sel );

	if( sel >= 0 && sel < (Int)s_cheatTargetIndex.size() )
	{
		// Remembered for the next time the menu opens in this match (s_cheatPickKey).
		const Player *p = ( ThePlayerList != nullptr ) ? ThePlayerList->getNthPlayer( s_cheatTargetIndex[sel] ) : nullptr;
		if( p != nullptr )
		{
			s_cheatPickKey = p->getPlayerNameKey();
			s_cheatPickSeed = GetGameLogicRandomSeed();
		}
		return s_cheatTargetIndex[sel];
	}

	if( ThePlayerList == nullptr )
		return -1;

	Player *local = ThePlayerList->getLocalPlayer();
	return ( local != nullptr ) ? (Int)local->getPlayerIndex() : -1;
}

//-------------------------------------------------------------------------------------------------
// The shared target's presentation (see the s_targetPick note at the top).
//-------------------------------------------------------------------------------------------------
static void refreshCheatTargetInfo( void );
static void refreshSpawnTarget( void );
static void refreshPowersTab( void );

/// The target as a Player, or null: nobody (index <= 0) or out of range.
static Player *debugTargetPlayer( Int index )
{
	if( ThePlayerList == nullptr || index <= 0 || index >= ThePlayerList->getPlayerCount() )
		return nullptr;
	return ThePlayerList->getNthPlayer( index );
}

/// "<full name>  -  <faction or general>  (you)" at the big face in the player's OWN colour; `none` in the warning colour.
static void debugTargetBig( GameWindow *big, Player *p, const WideChar *none )
{
	if( big == nullptr )
		return;
	if( p == nullptr )
	{
		debugSetLine( big, UnicodeString( none ), DBG_TARGET_POINT );
		debugTextColor( big, DBG_WARN );
		return;
	}
	UnicodeString name = p->getPlayerDisplayName();
	if( name.isEmpty() )
		name.translate( p->getPlayerName() );
	const PlayerTemplate *pt = p->getPlayerTemplate();
	const Player *local = ThePlayerList->getLocalPlayer();
	UnicodeString text;
	text.format( L"%s  -  %s%s", name.str(), ( pt != nullptr ) ? debugFactionName( p, pt ).str() : L"?",
							 ( p == local ) ? L"  (you)" : L"" );
	debugSetLine( big, text, DBG_TARGET_POINT );
	debugTextColor( big, debugRowColor( p ) );
}

/// A tab's target drop-down: the Cheats list's rows in the players' colours (debugTargetPickersFill), one pick for all.
static GameWindow *debugTargetPickerBuild( GameWindow *pane, Int x, Int y, Int w, const char *idName, Int slot )
{
	GameWindow *pick = CodeGuiComboBox( pane, x, y, w, CodeGuiAtLeast( CodeGuiScaleY( 22 ), 22 ), idName, 10, 64, FALSE );
	s_targetPick[ slot ] = pick;
	return pick;
}

/// Both drop-downs show the EFFECTIVE target (selectedCheatTarget: the list's row, or you when no row is picked - a second
/// click on the picked row clears it, and the list's letter keys move it without GLM_SELECTED),
/// so they are re-synced on every refresh, not only on a click. No row for it: the combo shows nothing.
static Bool s_targetSyncing = FALSE;		///< a programmatic SetSelectedPos emits GCM_SELECTED: not a pick

static void debugTargetPickersSync( void )
{
	const Int target = selectedCheatTarget();
	Int sel = -1;
	for( size_t r = 0; r < s_cheatTargetIndex.size(); ++r )
		if( s_cheatTargetIndex[r] == target )
		{
			sel = (Int)r;
			break;
		}
	s_targetSyncing = TRUE;
	for( Int k = 0; k < 2; ++k )
	{
		if( s_targetPick[k] == nullptr )
			continue;
		Int shown = -1;
		GadgetComboBoxGetSelectedPos( s_targetPick[k], &shown );
		if( shown == sel )
			continue;
		GadgetComboBoxSetSelectedPos( s_targetPick[k], sel, TRUE );		// dontHide: a refresh never closes a list the user opened
		if( sel < 0 )
			GadgetComboBoxSetText( s_targetPick[k], UnicodeString::TheEmptyString );	// -1 clears the row but not the caption
	}
	s_targetSyncing = FALSE;
}

/// Rebuild both drop-downs from the Cheats list's rows (where that list is rebuilt), then show its pick.
static void debugTargetPickersFill( void )
{
	for( Int k = 0; k < 2; ++k )
	{
		GameWindow *pick = s_targetPick[k];
		if( pick == nullptr || ThePlayerList == nullptr )
			continue;
		// A list open across a roster rebuild would select a replacement row on release: drop a mouse grab held by the
		// picker or its list, then close it, before the rows change.
		for( GameWindow *g = TheWindowManager->winGetGrabWindow(); g != nullptr; g = g->winGetParent() )
			if( g == pick )
			{
				TheWindowManager->winSetGrabWindow( nullptr );
				break;
			}
		GadgetComboBoxHideList( pick );
		GadgetComboBoxReset( pick );
		for( size_t r = 0; r < s_cheatTargetIndex.size(); ++r )
		{
			Player *p = ThePlayerList->getNthPlayer( s_cheatTargetIndex[r] );
			if( p == nullptr )
			{
				GadgetComboBoxAddEntry( pick, UnicodeString( L"?" ), DBG_MUTED );
				continue;
			}
			const PlayerTemplate *pt = p->getPlayerTemplate();
			UnicodeString name = p->getPlayerDisplayName();
			if( name.isEmpty() )
				name.translate( p->getPlayerName() );
			UnicodeString line;
			line.format( L"%s - %s%s", name.str(), ( pt != nullptr ) ? debugFactionName( p, pt ).str() : L"?",
									 ( p == ThePlayerList->getLocalPlayer() ) ? L" (you)" : L"" );
			GadgetComboBoxAddEntry( pick, line, debugRowColor( p ) );
		}
	}
	debugTargetPickersSync();
}

/// A drop-down was used: the Cheats list says the same, then every tab's lines follow.
static void debugTargetPicked( GameWindow *pick )
{
	if( s_targetSyncing )
		return;			// our own SetSelectedPos echoing back: writing it to the list would turn a fallback into a pick
	Int pos = -1;
	GadgetComboBoxGetSelectedPos( pick, &pos );
	if( s_listCheatTarget == nullptr || pos < 0 || pos >= (Int)s_cheatTargetIndex.size() )
		return;
	GadgetListBoxSetSelected( s_listCheatTarget, pos );
	debugTargetPickersSync();
	refreshCheatTargetInfo();
	refreshSpawnTarget();
	s_powerShownAs = -2;
	refreshPowersTab();
}

//-------------------------------------------------------------------------------------------------
static UnicodeString cheatTargetName( Int index )
{
	UnicodeString name;

	if( ThePlayerList == nullptr || index <= 0 || index >= ThePlayerList->getPlayerCount() )
		return name;

	Player *p = ThePlayerList->getNthPlayer( index );
	if( p == nullptr )
		return name;

	name = p->getPlayerDisplayName();
	if( name.isEmpty() )
		name.translate( p->getPlayerName() );

	return name;
}

//-------------------------------------------------------------------------------------------------
/** Why a target takes no order but reveal, or null when it does.
	* Observer FIRST: Player::initFromTemplate sets m_isPlayerDead = m_observer, so an observer also
	* reads as dead and would otherwise be called "defeated". */
//-------------------------------------------------------------------------------------------------
static const WideChar *cheatTargetInactiveWord( const Player *p )
{
	if( p == nullptr || p->isPlayerActive() )
		return nullptr;
	return p->isPlayerObserver() ? L"observing" : L"defeated";
}

//-------------------------------------------------------------------------------------------------
/** May a cheat order of this type be sent now, and at which target player? FALSE explains itself in the result line.
	* Spawn's click-to-place asks this when it arms (the menu still open: its target list is the answer) and sends later. */
//-------------------------------------------------------------------------------------------------
static Bool cheatOrderTarget( GameMessage::Type type, Int &targetOut )
{
	targetOut = -1;

	const WideChar *refusal = debugSyncedCheatsRefusal();
	if( refusal != nullptr )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", refusal );
		setCheatResult( msg );
		return FALSE;
	}

	const Int target = selectedCheatTarget();
	if( target <= 0 )
	{
		setCheatResult( L"Pick a target player first." );
		return FALSE;
	}
	// GeneralsX: An observer or a defeated player aims at nobody by default (refreshCheatTargets): with no row picked,
	// the fallback to themselves would make Spawn civilians they never asked for.
	{
		Int sel = -1;
		if( s_listCheatTarget != nullptr )
			GadgetListBoxGetSelected( s_listCheatTarget, &sel );
		const Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;
		if( sel < 0 && local != nullptr && !local->isPlayerActive() )
		{
			setCheatResult( L"Pick a target player on the Cheats tab first." );
			return FALSE;
		}
	}

	// A DEFEATED OR OBSERVING TARGET TAKES NO ORDER BUT REVEAL. A status line reading "0 units, 0 buildings  DEAD" must not still accept "Give cash" (money into a player who can never spend it). isPlayerActive() is the engine's own "alive and not observing" (Player.h), the same test the status line prints DEAD from.
	// Reveal / Re-shroud stay allowed: showing a defeated player the map is how they watch the rest. So does Spawn at a DEFEATED player: the simulation makes its units civilians (the Neutral player's, vehicles unmanned) instead of refusing it (GameLogic::gxSpawnGoesNeutral). Spawn at an OBSERVER is refused, as the simulation refuses it. Delete and the rest stay refused.
	if( type == GameMessage::MSG_GX_CHEAT_SPAWN_UNIT )
	{
		const Player *p = ( ThePlayerList != nullptr ) ? ThePlayerList->getNthPlayer( target ) : nullptr;
		if( p != nullptr && p->isPlayerObserver() )
		{
			UnicodeString refused;
			refused.format( L"Refused: %s is observing - observers share one player and cannot own units. Pick a player on the Cheats tab.",
											cheatTargetName( target ).str() );
			setCheatResult( refused );
			return FALSE;
		}
	}
	if( type != GameMessage::MSG_GX_CHEAT_REVEAL_MAP && type != GameMessage::MSG_GX_CHEAT_SPAWN_UNIT )
	{
		const Player *p = ( ThePlayerList != nullptr ) ? ThePlayerList->getNthPlayer( target ) : nullptr;
		if( const WideChar *inactive = cheatTargetInactiveWord( p ) )
		{
			UnicodeString refused;
			refused.format( L"Refused: %s is %s - only Reveal / Re-shroud%s still apply.",
											cheatTargetName( target ).str(), inactive,
											( p != nullptr && !p->isPlayerObserver() ) ? L" and Spawn (as civilians)" : L"" );
			setCheatResult( refused );
			return FALSE;
		}
	}
	targetOut = target;
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
/** Open a cheat order and append argument 0, the target player index.
	*
	* One place owns the argument-0 contract so a new cheat cannot get it wrong. Returns null and
	* explains itself in the result line if the order may not be sent; the caller then appends the
	* rest of ITS arguments, in the exact order and count the handler checks with gxCheatArgsOk(). */
//-------------------------------------------------------------------------------------------------
static GameMessage *beginCheatOrder( GameMessage::Type type, Int &targetOut )
{
	if( !cheatOrderTarget( type, targetOut ) )
		return nullptr;
	GameMessage *msg = TheMessageStream->appendMessage( type );
	if( msg == nullptr )
	{
		targetOut = -1;
		return nullptr;
	}
	msg->appendIntegerArgument( targetOut );
	return msg;
}

//-------------------------------------------------------------------------------------------------
/** Say "sent", never "done".
	*
	* In a LAN game the effect lands m_runAhead frames after the tap, on the sender's own screen too -
	* that lateness IS the proof the order went round-trip instead of being applied locally. Claiming
	* success here would make the normal case read as a bug. */
//-------------------------------------------------------------------------------------------------
static void setCheatOrderSent( const WideChar *what, Int target )
{
	UnicodeString msg;
	msg.format( L"Sent: %s -> %s (player %d). Lands in a few frames.",
							what, cheatTargetName( target ).str(), target );
	setCheatResult( msg );
}

//-------------------------------------------------------------------------------------------------
/** How much cash the two money buttons move. Negative is legal and means "take it away". */
//-------------------------------------------------------------------------------------------------
static Int cheatCashAmount( void )
{
	if( s_entryCashAmount == nullptr )
		return 10000;

	AsciiString text;
	text.translate( GadgetTextEntryGetText( s_entryCashAmount ) );
	text.trim();
	if( text.isEmpty() )
		return 10000;

	return atoi( text.str() );
}

//-------------------------------------------------------------------------------------------------
static void gxGiveMoney( void )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_GIVE_MONEY, target );
	if( msg == nullptr )
		return;

	const Int amount = cheatCashAmount();
	msg->appendIntegerArgument( amount );

	DEBUG_LOG(( "DebugMenu: sent GIVE_MONEY %d to player %d", amount, target ));

	UnicodeString what;
	what.format( L"%s $%d", ( amount < 0 ) ? L"take" : L"give", ( amount < 0 ) ? -amount : amount );
	setCheatOrderSent( what.str(), target );
}

//-------------------------------------------------------------------------------------------------
static void gxSetMoney( void )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_SET_MONEY, target );
	if( msg == nullptr )
		return;

	const Int amount = cheatCashAmount();
	msg->appendIntegerArgument( amount );

	DEBUG_LOG(( "DebugMenu: sent SET_MONEY %d for player %d", amount, target ));

	UnicodeString what;
	what.format( L"set cash to $%d", ( amount < 0 ) ? 0 : amount );
	setCheatOrderSent( what.str(), target );
}

//-------------------------------------------------------------------------------------------------
/** Reveal or re-shroud the TARGET player's map.
	*
	* Two explicit buttons rather than one toggle, on purpose: the "is it revealed" flag lives in the
	* logic handler (it has to - PartitionCell::addLooker is a counter, not a flag) and the client has
	* no way to read it back, so a client-side toggle would drift out of step with the truth the first
	* time two peers pressed it. Two idempotent orders cannot drift.
	*
	* Revealing SOMEONE ELSE'S map is real and is in the CRC, but it repaints nothing on your machine -
	* PartitionCell::addLooker only pushes to TheDisplay/TheRadar for the observed-or-local index. To
	* see through the fog yourself, target yourself. */
//-------------------------------------------------------------------------------------------------
static void gxRevealMap( Bool reveal )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_REVEAL_MAP, target );
	if( msg == nullptr )
		return;

	msg->appendBooleanArgument( reveal );

	DEBUG_LOG(( "DebugMenu: sent REVEAL_MAP %d for player %d", (Int)reveal, target ));
	setCheatOrderSent( reveal ? L"reveal map" : L"re-shroud map", target );
}

//-------------------------------------------------------------------------------------------------
/** Reveal stealth / Hide stealth for the TARGET player (MSG_GX_CHEAT_REVEAL_STEALTH; GameLogic/GXCheatPower.h).
	* Two explicit buttons for gxRevealMap's reason: the flag lives in the simulation and two idempotent orders cannot
	* drift. A defeated or observing target is refused (beginCheatOrder), as the simulation refuses it: an observer
	* already sees every stealthed unit. */
//-------------------------------------------------------------------------------------------------
static void gxRevealStealth( Bool reveal )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_REVEAL_STEALTH, target );
	if( msg == nullptr )
		return;

	msg->appendBooleanArgument( reveal );

	DEBUG_LOG(( "DebugMenu: sent REVEAL_STEALTH %d for player %d", (Int)reveal, target ));
	setCheatOrderSent( reveal ? L"reveal stealth" : L"hide stealth", target );
}

//-------------------------------------------------------------------------------------------------
/** Defeat the target player: hand the assets to a living mutual ally, then killPlayer().
	*
	* There is no Player::setDefeated - defeat is DERIVED. VictoryConditions::update polls
	* hasSinglePlayerBeenDefeated() on every peer every frame and does the rest itself: the banner, the
	* permanent reveal for the dead player, the AI slot's last frame, the score screen, observer mode.
	* All we owe it is a synchronised kill. */
//-------------------------------------------------------------------------------------------------
static void gxKillPlayer( Bool transferToAlly )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_KILL_PLAYER, target );
	if( msg == nullptr )
		return;

	msg->appendBooleanArgument( transferToAlly );

	DEBUG_LOG(( "DebugMenu: sent KILL_PLAYER (ally transfer %d) for player %d",
		(Int)transferToAlly, target ));
	setCheatOrderSent( L"defeat", target );
}

//-------------------------------------------------------------------------------------------------
static void gxKillObjects( Bool includeStructures )
{
	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_KILL_OBJECTS, target );
	if( msg == nullptr )
		return;

	msg->appendBooleanArgument( includeStructures );

	DEBUG_LOG(( "DebugMenu: sent KILL_OBJECTS (structures %d) for player %d",
		(Int)includeStructures, target ));
	setCheatOrderSent( includeStructures ? L"kill units and buildings" : L"kill units", target );
}

//-------------------------------------------------------------------------------------------------
// SPAWN TAB - the template picker /////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
/** Would spawning this template produce something a human would recognise as a unit?
	* Drop templates with no draw module, KINDOF_DRAWABLE_ONLY, in-flight-only objects, and editor buckets
	* ES_SYSTEM, ES_AUDIO, ES_TEST, ES_FOR_REVIEW, ES_ROAD, ES_WAYPOINT. ES_NONE is kept; m_editorSorting is
	* range-checked first because the constructor never initialises it. */
//-------------------------------------------------------------------------------------------------
static Bool debugTemplateLooksSpawnable( const ThingTemplate *tmpl )
{
	if( tmpl == nullptr )
		return FALSE;

	if( tmpl->getDrawModuleInfo().getCount() == 0 )
		return FALSE;

	if( tmpl->isKindOf( KINDOF_DRAWABLE_ONLY ) )
		return FALSE;

	// GeneralsX: nothing a player can play: a wreck (ChinaTankDragonDeadHull and the other HULK / DEBRIS
	// objects), a cinematic-only copy (CINE_) or the Boss general's challenge-only set (Boss_). "Show: all" still lists them.
	if( tmpl->isKindOf( KINDOF_HULK ) || tmpl->getEditorSorting() == ES_DEBRIS
			|| tmpl->getName().startsWith( "CINE_" ) || tmpl->getName().startsWith( "Boss_" ) )
		return FALSE;

	if( tmpl->isKindOf( KINDOF_PROJECTILE ) ||
			tmpl->isKindOf( KINDOF_SMALL_MISSILE ) ||
			tmpl->isKindOf( KINDOF_BALLISTIC_MISSILE ) ||
			tmpl->isKindOf( KINDOF_PARACHUTE ) )
		return FALSE;

	const Int sort = (Int)tmpl->getEditorSorting();
	if( sort > (Int)ES_NONE && sort < (Int)ES_NUM_SORTING_TYPES )
	{
		if( sort == (Int)ES_SYSTEM || sort == (Int)ES_AUDIO || sort == (Int)ES_TEST ||
				sort == (Int)ES_FOR_REVIEW || sort == (Int)ES_ROAD || sort == (Int)ES_WAYPOINT )
			return FALSE;
	}

	return TRUE;
}

//-------------------------------------------------------------------------------------------------
/// Alphabetical by the searchable key, which starts with the display label - so the list reads in
/// the order of the text the user is actually looking at.
static bool debugSpawnEntryLess( const DebugSpawnEntry &a, const DebugSpawnEntry &b )
{
	return strcmp( a.search.str(), b.search.str() ) < 0;
}

//-------------------------------------------------------------------------------------------------
/** Walk the ThingFactory once and cache every template.
	*
	* The factory's list is a singly linked chain built by PREPENDING (ThingFactory::addTemplate), so
	* raw iteration order is reverse INI parse order - unusable as a browse order. Hence the sort.
	*
	* Built lazily on the first visit to the pane and thrown away by nullifyControls(), i.e. once per
	* screen lifetime. That is also the correctness argument for not caching template POINTERS or IDS
	* here: ThingFactory::reset() deletes override templates and renumbers, and a match transition -
	* which is exactly what tears this screen down - is when that happens. */
//-------------------------------------------------------------------------------------------------
static void buildSpawnCatalog( void )
{
	s_spawnCatalog.clear();
	s_spawnCatalogBuilt = TRUE;			// set even on the early-out, so we do not re-walk every tick

	if( TheThingFactory == nullptr )
		return;

	Int spawnableCount = 0;

	for( const ThingTemplate *tmpl = TheThingFactory->firstTemplate();
			 tmpl != nullptr;
			 tmpl = tmpl->friend_getNextTemplate() )
	{
		if( tmpl->getName().isEmpty() )
			continue;

		DebugSpawnEntry entry;
		entry.name			= tmpl->getName();
		entry.label			= tmpl->getDisplayName();
		entry.spawnable	= debugTemplateLooksSpawnable( tmpl );

		// "Has a display name" is not the same as "the field was set". DisplayName is parsed with
		// INI::parseAndTranslateLabel, which runs the label through TheGameText->fetch, and fetch
		// hands back the literal string MISSING: 'OBJECT:Foo' when the CSF has no such entry
		// (GameText.cpp) rather than failing. Rows reading MISSING: '...' would be worse than
		// useless as a browse label, so that counts as not having one.
		entry.hasDisplayName = ( entry.label.isEmpty() == FALSE ) &&		// no isNotEmpty on UnicodeString
													 ( entry.label.startsWithNoCase( L"MISSING:" ) == FALSE );

		if( entry.hasDisplayName == FALSE )
			entry.label.translate( entry.name );		// no usable OBJECT: string; the INI name it is

		if( entry.spawnable )
			++spawnableCount;

		// One lowercase ASCII haystack covering BOTH names, so a single strstr per row per keystroke
		// filters on either. Lossy for a localised display name in a non-Latin script - translate()
		// is single-byte - but the INI name is always ASCII, so such a template stays findable.
		entry.search.translate( entry.label );
		entry.search.concat( ' ' );
		entry.search.concat( entry.name );
		entry.search.toLower();

		s_spawnCatalog.push_back( entry );
	}

	std::sort( s_spawnCatalog.begin(), s_spawnCatalog.end(), debugSpawnEntryLess );

	// Belt and braces for a rule that cannot be verified against shipped data from here. If the
	// filter hid absolutely everything, the pane would be an empty box with no hint that a toggle
	// exists - strictly worse than the text box this replaces. Fall open instead.
	if( spawnableCount == 0 && s_spawnCatalog.empty() == FALSE )
		s_spawnShowAll = TRUE;
}

//-------------------------------------------------------------------------------------------------
static void refreshSpawnPickLabel( void )
{
	if( s_spawnPickLabel == nullptr )
		return;

	if( s_spawnPick.isEmpty() )
	{
		GadgetStaticTextSetText( s_spawnPickLabel,
			UnicodeString( L"Picked: nothing yet - tap a row above." ) );
		debugTextColor( s_spawnPickLabel, DBG_MUTED );
		return;
	}

	UnicodeString text;
	text.format( L"Picked: %S", s_spawnPick.str() );
	GadgetStaticTextSetText( s_spawnPickLabel, text );
	debugTextColor( s_spawnPickLabel, CodeGuiGetTheme().accent );
}

//-------------------------------------------------------------------------------------------------
static void refreshSpawnCountLabel( void )
{
	if( s_spawnCountValue == nullptr )
		return;

	// Range-checked even though both step handlers clamp: this reads a file-static index into a
	// fixed array from a draw-driven path, and the cost of being wrong is an out-of-bounds read.
	const Int idx = ( s_spawnCountIdx >= 0 && s_spawnCountIdx < DBG_NUM_SPAWN_COUNTS )
										? s_spawnCountIdx : 0;

	UnicodeString text;
	text.format( L"%d", s_spawnCountSteps[ idx ] );
	GadgetStaticTextSetText( s_spawnCountValue, text );
}

//-------------------------------------------------------------------------------------------------
/** The Veterancy slot's own draw: its enabled image (the rank chevrons refreshSpawnVetLabel set) over the whole window with
	* DRAW_IMAGE_ALPHA_NEAREST - the point filter, so a whole-number magnification of the pixel art keeps every texel a crisp
	* block. The default window draw samples bilinear, which is the blur the stretched chevrons had. */
//-------------------------------------------------------------------------------------------------
static void spawnVetChevronDraw( GameWindow *window, WinInstanceData *instData )
{
	const Image *image = window->winGetEnabledImage( 0 );
	if( image == nullptr || TheDisplay == nullptr )
		return;
	Int x = 0, y = 0, w = 0, h = 0;
	window->winGetScreenPosition( &x, &y );
	window->winGetSize( &w, &h );
	TheDisplay->drawImage( image, x, y, x + w, y + h, 0xFFFFFFFF, Display::DRAW_IMAGE_ALPHA_NEAREST );
}

//-------------------------------------------------------------------------------------------------
static void refreshSpawnVetLabel( void )
{
	if( s_spawnVetValue == nullptr )
		return;

	// Labelled from the engine's own table rather than four hardcoded strings, so the pane cannot
	// drift from the enum the wire argument carries. GameCommon.cpp asserts the array is LEVEL_COUNT
	// long plus a null, and s_spawnVet is clamped to LEVEL_FIRST..LEVEL_LAST everywhere it is set.
	const Bool inRange = ( s_spawnVet >= (Int)LEVEL_FIRST && s_spawnVet <= (Int)LEVEL_LAST );
	const char *name = inRange ? TheVeterancyNames[ s_spawnVet ] : "?";

	// The chevrons the game draws over a unit of that rank (Drawable::drawVeterancy): none for Regular (level 0), one to three
	// for Veteran / Elite / Heroic. The name stays as the tooltip. The SAME art as the world: above 1080p the
	// hand-drawn SCVeterN@133 / @200 set (!GXUIHD.big), picked by the render height with the pips' rule (GXImageVariant.h) and
	// only when all three ranks are present; retail's 5-wide atlas sprite otherwise.
	//
	UnicodeString tip;
	tip.format( L"%S - the rank the spawned units start with", name );
	if( s_spawnVetValue->winGetInstanceData() != nullptr )
		s_spawnVetValue->winGetInstanceData()->setTooltipText( tip );
	const Image *image = nullptr;
	if( inRange && s_spawnVet > 0 && TheMappedImageCollection != nullptr )
	{
		Bool present[GX_PIP_VARIANTS];
		for( Int v = 0; v < GX_PIP_VARIANTS; ++v )
		{
			present[v] = TRUE;
			for( Int lv = 1; lv <= (Int)LEVEL_LAST && present[v]; ++lv )
			{
				AsciiString hdName;
				hdName.format( "SCVeter%d@%d", lv, GX_PIP_VARIANT_PCT[v] );
				present[v] = TheMappedImageCollection->findImageByName( hdName ) != nullptr;
			}
		}
		const Int variant = gxPickPipVariant( gxPipPickHeight(), present );
		AsciiString imageName;
		if( variant >= 0 )
			imageName.format( "SCVeter%d@%d", s_spawnVet, GX_PIP_VARIANT_PCT[variant] );
		else
			imageName.format( "SCVeter%d", s_spawnVet );
		image = TheMappedImageCollection->findImageByName( imageName );
	}
	if( image == nullptr )
	{
		s_spawnVetValue->winHide( TRUE );
		return;
	}
	// Magnified by the largest WHOLE number that fits the slot (3x for retail's 5x11 at 1080p, 4x for the 7x15 at 1440p) and drawn
	// by spawnVetChevronDraw with the point filter, so every texel is a crisp block: the window IS the art's size times the scale,
	// and nothing is resampled at a fractional ratio - stretching the 5x11 to the slot's height was the blur. Shrunk, aspect
	// kept, only if the slot is smaller than the art; centred between the arrows (27/11: 1:1 read as a tiny mark).
	Int w = image->getImageWidth(), h = image->getImageHeight();
	if( w > 0 && h > 0 )
	{
		const Int scale = CodeGuiAtLeast( std::min( s_spawnVetSlotW / w, s_spawnVetSlotH / h ), 1 );
		w *= scale;
		h *= scale;
	}
	if( h > s_spawnVetSlotH && h > 0 )
	{
		w = ( s_spawnVetSlotH * w ) / h;
		h = s_spawnVetSlotH;
	}
	if( w > s_spawnVetSlotW && w > 0 )
	{
		h = ( s_spawnVetSlotW * h ) / w;
		w = s_spawnVetSlotW;
	}
	s_spawnVetValue->winSetSize( CodeGuiAtLeast( w, 1 ), CodeGuiAtLeast( h, 1 ) );
	s_spawnVetValue->winSetPosition( s_spawnVetSlotX + ( s_spawnVetSlotW - w ) / 2, s_spawnVetSlotY + ( s_spawnVetSlotH - h ) / 2 );
	s_spawnVetValue->winSetStatus( WIN_STATUS_IMAGE );
	s_spawnVetValue->winSetEnabledImage( 0, image );
	s_spawnVetValue->winHide( FALSE );
}

//-------------------------------------------------------------------------------------------------
/** Refill the picker from the catalog, honouring the search filter and the scope toggle.
	*
	* Runs on every keystroke, so the per-row work is one strstr against a pre-lowercased key. The
	* armed template is re-selected by NAME rather than by row, and - importantly - is NOT cleared
	* when it filters out: narrowing the search to find something else and then clearing the box must
	* not silently disarm the button you were about to press. */
//-------------------------------------------------------------------------------------------------
static void repopulateSpawnList( void )
{
	if( s_listSpawnTemplate == nullptr )
		return;

	AsciiString filter;
	filter.translate( s_spawnSearch.getFilter() );
	filter.trim();
	filter.toLower();

	GadgetListBoxReset( s_listSpawnTemplate );
	s_spawnRowIndex.clear();

	const CodeGuiTheme &theme = CodeGuiGetTheme();

	Int matched	= 0;
	Int shown		= 0;
	Int keptRow	= -1;

	for( size_t i = 0; i < s_spawnCatalog.size(); ++i )
	{
		const DebugSpawnEntry &entry = s_spawnCatalog[i];

		if( s_spawnShowAll == FALSE && entry.spawnable == FALSE )
			continue;
		if( filter.isNotEmpty() && strstr( entry.search.str(), filter.str() ) == nullptr )
			continue;

		++matched;
		if( shown >= DBG_MAX_SPAWN_ROWS )
			continue;								// keep counting, stop drawing - see DBG_MAX_SPAWN_ROWS

		// The INI name is echoed next to the display name on purpose: it is the value the order
		// actually carries, and seeing it is how anyone learns the name for a script or a log line.
		UnicodeString line;
		if( entry.hasDisplayName )
			line.format( L"%s   -   %S", entry.label.str(), entry.name.str() );
		else
			line = entry.label;

		const Int row = GadgetListBoxAddEntryText( s_listSpawnTemplate, line, theme.textNormal, -1 );
		if( row < 0 )
			break;									// listbox is full; listLength is a hard cap

		s_spawnRowIndex.push_back( (Int)i );
		if( entry.name.compare( s_spawnPick ) == 0 )
			keptRow = row;

		++shown;
	}

	if( matched > shown )
	{
		UnicodeString more;
		more.format( L"... and %d more. Type in Search to narrow the list.", matched - shown );
		if( GadgetListBoxAddEntryText( s_listSpawnTemplate, more, theme.textDisabled, -1 ) >= 0 )
			s_spawnRowIndex.push_back( -1 );		// text, not a template
	}
	else if( matched == 0 )
	{
		// An empty box explains nothing, and the three reasons it can be empty want three different
		// answers: no data loaded at all, a filter that matched nothing, or the sanity filter hiding
		// the thing being looked for.
		UnicodeString none;
		if( s_spawnCatalog.empty() )
			none = UnicodeString( L"No templates loaded - the game data is not up yet." );
		else if( s_spawnShowAll )
			none.format( L"Nothing matches. Clear the search to see all %d templates.",
									 (Int)s_spawnCatalog.size() );
		else
			none = UnicodeString( L"Nothing matches. Clear the search, or press \"Show: all\" - "
														L"this list hides templates that cannot sensibly be spawned." );

		if( GadgetListBoxAddEntryText( s_listSpawnTemplate, none, theme.textDisabled, -1 ) >= 0 )
			s_spawnRowIndex.push_back( -1 );
	}

	if( keptRow >= 0 )
	{
		GadgetListBoxSetSelected( s_listSpawnTemplate, keptRow );
		GadgetListBoxSetTopVisibleEntry( s_listSpawnTemplate, CodeGuiAtLeast( keptRow - 3, 0 ) );
	}

	refreshSpawnPickLabel();
}

//-------------------------------------------------------------------------------------------------
static void spawnSearchChanged( CodeGuiSearchField *field )
{
	repopulateSpawnList();
}

//-------------------------------------------------------------------------------------------------
/** A row was tapped. Arm the template it names, or ignore the "... and N more" footer row. */
//-------------------------------------------------------------------------------------------------
static void onSpawnRowSelected( void )
{
	if( s_listSpawnTemplate == nullptr )
		return;

	Int sel = -1;
	GadgetListBoxGetSelected( s_listSpawnTemplate, &sel );
	if( sel < 0 || sel >= (Int)s_spawnRowIndex.size() )
		return;

	const Int cat = s_spawnRowIndex[ sel ];
	if( cat < 0 || cat >= (Int)s_spawnCatalog.size() )
		return;										// the footer row - leave the previous pick armed

	s_spawnPick = s_spawnCatalog[ cat ].name;
	refreshSpawnPickLabel();
}

//-------------------------------------------------------------------------------------------------
/** Resolve the armed INI name to a live template, or explain why not.
	*
	* check == FALSE: findTemplate asserts on a miss otherwise, and a name that stopped resolving
	* because the data was reloaded under us is an expected outcome here, not a bug. Called BEFORE the
	* message is opened, so a miss cannot leave a half-built order on the stream. */
//-------------------------------------------------------------------------------------------------
static const ThingTemplate *spawnPickedTemplate( void )
{
	if( TheThingFactory == nullptr )
		return nullptr;

	if( s_spawnPick.isEmpty() )
	{
		setCheatResult( L"Pick a template from the list first." );
		return nullptr;
	}

	const ThingTemplate *tmpl = TheThingFactory->findTemplate( s_spawnPick, FALSE );
	if( tmpl == nullptr )
	{
		UnicodeString msg;
		msg.format( L"Template %S is gone - the game data reloaded. Pick it again.", s_spawnPick.str() );
		setCheatResult( msg );
	}

	return tmpl;
}

//-------------------------------------------------------------------------------------------------
static Int spawnCount( void )
{
	if( s_spawnCountIdx < 0 || s_spawnCountIdx >= DBG_NUM_SPAWN_COUNTS )
		return 1;
	return s_spawnCountSteps[ s_spawnCountIdx ];
}

#if defined(GX_TEST_INSTRUMENTS)
//-------------------------------------------------------------------------------------------------
/** TEST INSTRUMENT (GX_TEST_POWERPAL spawn=): spawn N of the picked template at the camera look-at point, with no click -
	* what the Spawn button did before it became click-to-place (armSpawn), on the TARGET player's default team.
	* The template id and position are resolved here and sent on the wire: there is no string argument type,
	* and reading the view in the handler would desync. Count and veterancy are optional trailing arguments, always
	* both appended in this order (the handler reads each only when present, so sending one alone is not expressible). */
//-------------------------------------------------------------------------------------------------
static void gxSpawnUnit( void )
{
	if( TheTacticalView == nullptr )
		return;

	const ThingTemplate *tmpl = spawnPickedTemplate();
	if( tmpl == nullptr )
		return;

	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_SPAWN_UNIT, target );
	if( msg == nullptr )
		return;

	const Coord3D pos		= TheTacticalView->getPosition();
	const Int     count	= spawnCount();

	msg->appendIntegerArgument( (Int)tmpl->getTemplateID() );
	msg->appendLocationArgument( pos );
	msg->appendIntegerArgument( count );
	msg->appendIntegerArgument( s_spawnVet );

	DEBUG_LOG(( "DebugMenu: sent SPAWN_UNIT template %d x%d vet %d at %.1f,%.1f for player %d",
		(Int)tmpl->getTemplateID(), count, s_spawnVet, pos.x, pos.y, target ));

	// Say "as civilians" when the simulation will give them to the Neutral player.
	const Bool neutral = ThePlayerList != nullptr && GameLogic::gxSpawnGoesNeutral( ThePlayerList->getNthPlayer( target ) );
	UnicodeString what;
	what.format( L"spawn %d x %S (%S)%s", count, s_spawnPick.str(),
							 ( s_spawnVet >= (Int)LEVEL_FIRST && s_spawnVet <= (Int)LEVEL_LAST )
								 ? TheVeterancyNames[ s_spawnVet ] : "?",
							 neutral ? L" as civilians (Neutral)" : L"" );
	setCheatOrderSent( what.str(), target );
}
#endif

//-------------------------------------------------------------------------------------------------
/** Remove objects the target player owns. The handler's sentinels (templateID <= 0 = every type, count <= 0 = all)
	* are reached via three buttons: Delete, Delete all of type, Delete everything.
	* Destroy, not kill: destroyObject leaves no wreckage, death EVA or score kill. */
//-------------------------------------------------------------------------------------------------
static void gxDeleteObjects( Bool anyType, Bool allOfThem )
{
	Int templateID = 0;								// 0 == the handler's "every type" sentinel

	if( anyType == FALSE )
	{
		const ThingTemplate *tmpl = spawnPickedTemplate();
		if( tmpl == nullptr )
			return;
		templateID = (Int)tmpl->getTemplateID();
	}

	Int target = -1;
	GameMessage *msg = beginCheatOrder( GameMessage::MSG_GX_CHEAT_DELETE_OBJECTS, target );
	if( msg == nullptr )
		return;

	const Int count = allOfThem ? 0 : spawnCount();		// 0 == the handler's "all of them" sentinel

	msg->appendIntegerArgument( templateID );
	msg->appendIntegerArgument( count );

	DEBUG_LOG(( "DebugMenu: sent DELETE_OBJECTS template %d (0=any) count %d (0=all) for player %d",
		templateID, count, target ));

	UnicodeString what;
	if( anyType )
		what = UnicodeString( L"delete EVERYTHING owned" );
	else if( allOfThem )
		what.format( L"delete every %S", s_spawnPick.str() );
	else
		what.format( L"delete %d x %S", count, s_spawnPick.str() );

	setCheatOrderSent( what.str(), target );
}

//-------------------------------------------------------------------------------------------------
// GeneralsX: POWERS TAB.
//
// Every general's power and superweapon with a map target, shown with the command bar's own button. Pick one and the menu
// closes; the cursor is the power's own (InGameUI::setGUICommand with the real CommandButton: its cursor and its radius
// decal), and the next click on the map sends ONE MSG_GX_CHEAT_FIRE_POWER - the same gate as every cheat here, fired in the
// simulation the way the power's own module would (GameLogic/GXCheatPower.h). ESC or a right-click cancels; Shift keeps it
// armed for another shot.
//-------------------------------------------------------------------------------------------------

/// The button's own name without its hotkey marker ("&A-10 Strike" -> "A-10 Strike"), or the power's INI name.
static UnicodeString debugPowerLabel( const CommandButton *button, const SpecialPowerTemplate *power )
{
	UnicodeString label;
	if( button != nullptr && button->getTextLabel().isNotEmpty() && TheGameText != nullptr )
		label = TheGameText->fetch( button->getTextLabel() );
	if( label.isEmpty() || label.startsWithNoCase( L"MISSING:" ) )
		label.translate( power->getName() );
	UnicodeString clean;
	for( const WideChar *c = label.str(); *c != 0; ++c )
		if( *c != L'&' )
			clean.concat( *c );
	return clean;
}

static Int debugPowerFaction( const AsciiString &side )
{
	if( side.startsWith( "America" ) )	return 0;
	if( side.startsWith( "China" ) )		return 1;
	if( side.startsWith( "GLA" ) )			return 2;
	return 3;
}

static bool debugPowerEntryLess( const DebugPowerEntry &a, const DebugPowerEntry &b )
{
	if( a.generalIndex != b.generalIndex )
		return a.generalIndex < b.generalIndex;
	const Int byName = wcscmp( a.label.str(), b.label.str() );
	if( byName != 0 )
		return byName < 0;
	return a.levelCount > b.levelCount;
}

/// A level the game names on its own, shown as a row of its own: its plain name. Trade-off: one entry (the MOAB has no
/// display name in the data); add a line when another named level turns up. Compared by the science's own name, never by
/// looking the name up: a lookup mints a NameKey on this peer alone where the data lacks it (a desync hazard).
static const WideChar *debugPowerNamedLevel( ScienceType science )
{
	if( TheScienceStore != nullptr && science != SCIENCE_INVALID
			&& TheScienceStore->getInternalNameForScience( science ).compareNoCase( "SCIENCE_MOAB" ) == 0 )
		return L"MOAB";
	return nullptr;
}

/// The twelve generals (every playable PlayerTemplate), USA then China then GLA, each faction's own general first.
static void buildPowerGenerals( void )
{
	s_powerGenerals.clear();
	if( ThePlayerTemplateStore == nullptr )
		return;
	for( Int faction = 0; faction < DBG_POWER_FACTIONS; ++faction )
	{
		UnicodeString factionName;		///< the faction's own general's name ("USA"), cut from its generals' chips
		for( Int pass = 0; pass < 2; ++pass )
		{
			for( Int i = 0; i < ThePlayerTemplateStore->getPlayerTemplateCount(); ++i )
			{
				const PlayerTemplate *pt = ThePlayerTemplateStore->getNthPlayerTemplate( i );
				if( pt == nullptr || !pt->isPlayableSide() || debugPowerFaction( pt->getSide() ) != faction )
					continue;
				// The faction's own general: its side names no general ("America", "China", "GLA"). Not side == base side: the
				// stock USA template is Side America, BaseSide USA, and was taken for a general.
				const Bool factionsOwn = strstr( pt->getSide().str(), "General" ) == nullptr;
				if( ( pass == 0 ) != ( factionsOwn != FALSE ) || (Int)s_powerGenerals.size() >= DBG_MAX_GENERALS )
					continue;
				DebugPowerGeneral g;
				g.side = pt->getSide();
				g.name = pt->getDisplayName();
				g.faction = faction;
				// "USA Air Force (General)" -> "Air Force": the chip sits beside its faction's own, and the row is narrow (at
				// 800x600 "USA Super Weapon" shrank to an unreadable face). The faction's own general keeps its name ("USA").
				const WideChar *full = g.name.str();
				Int from = 0, to = (Int)wcslen( full );
				const WideChar *suffix = L" General";
				const Int k = (Int)wcslen( suffix );
				if( to > k && wcscmp( full + to - k, suffix ) == 0 )
					to -= k;
				if( pass == 1 && !factionName.isEmpty() )
				{
					const Int f = (Int)wcslen( factionName.str() );
					if( to > f + 1 && wcsncmp( full, factionName.str(), f ) == 0 && full[ f ] == L' ' )
						from = f + 1;
				}
				for( Int c = from; c < to; ++c )
					g.chip.concat( full[ c ] );
				if( pass == 0 && factionName.isEmpty() )
					factionName = g.name;
				s_powerGenerals.push_back( g );
			}
		}
	}
}

/// Does a dozer build it (a DOZER_CONSTRUCT command button names it)? Of two templates of one general that carry the same
/// power, the Powers tab's row uses that one: the player's own building is of it (FOLLOWUP_debug-powers-laser-cannon-0991:
/// the Laser general's Lazr_AmericaLaserCannonUplink is built by nobody, its dozer builds Lazr_AmericaParticleCannonUplink).
Bool DebugMenuDozerBuilds( const ThingTemplate *t )
{
	if( t == nullptr || TheControlBar == nullptr )
		return FALSE;
	for( const CommandButton *b = TheControlBar->getCommandButtons(); b != nullptr; b = b->getNext() )
		if( b->getCommandType() == GUI_COMMAND_DOZER_CONSTRUCT && b->getThingTemplate() != nullptr
				&& b->getThingTemplate()->isEquivalentTo( t ) )
			return TRUE;
	return FALSE;
}

static void buildPowerCatalog( void )
{
	s_powerCatalog.clear();
	s_powerCatalogBuilt = TRUE;
	buildPowerGenerals();
	if( TheControlBar == nullptr )
		return;

	// Which building carries which power for which general: the simulation's own walk (GameLogic/GXCheatPower.h).
	std::vector<GXPowerCarrier> carriers;
	gxPowerCarriers( carriers, DebugMenuDozerBuilds );

	for( Int g = 0; g < (Int)s_powerGenerals.size(); ++g )
	{
		// This general's powers, one per power, each with the sciences of EVERY button that fires it (the Air Force's
		// fuel-air bomb buttons list none; the regular ones list the MOAB).
		std::vector<DebugPowerEntry> mine;
		std::vector< std::vector<ScienceType> > sciences;
		for( const CommandButton *b = TheControlBar->getCommandButtons(); b != nullptr; b = b->getNext() )
		{
			const SpecialPowerTemplate *sp = b->getSpecialPowerTemplate();
			if( sp == nullptr || b->getButtonImage() == nullptr )
				continue;
			// A general's power or superweapon (the side bar's, or one bought with a science), aimed at the ground.
			if( !sp->isShortcutPower() && sp->getRequiredScience() == SCIENCE_INVALID )
				continue;
			if( !BitIsSet( b->getOptions(), NEED_TARGET_POS ) || BitIsSet( b->getOptions(), COMMAND_OPTION_NEED_OBJECT_TARGET ) )
				continue;
			if( b->getCommandType() != GUI_COMMAND_SPECIAL_POWER_FROM_SHORTCUT && b->getCommandType() != GUI_COMMAND_SPECIAL_POWER )
				continue;
			const ThingTemplate *carrier = nullptr;
			for( size_t c = 0; c < carriers.size() && carrier == nullptr; ++c )
				if( carriers[c].power == sp && carriers[c].side.compare( s_powerGenerals[g].side ) == 0 )
					carrier = carriers[c].carrier;
			if( carrier == nullptr )
				continue;		// not this general's

			size_t at = mine.size();
			for( size_t i = 0; i < mine.size(); ++i )
				if( mine[i].power == sp )
					at = i;
			if( at == mine.size() )
			{
				DebugPowerEntry e;
				e.power = sp;
				e.button = b;
				e.carrier = carrier;
				e.generalIndex = g;
				e.side = s_powerGenerals[g].side;
				e.faction = s_powerGenerals[g].faction;
				e.general = s_powerGenerals[g].name;
				e.levelCount = 0;
				mine.push_back( e );
				sciences.push_back( std::vector<ScienceType>() );
			}
			// The side bar's button wins over a building's own (its look and name).
			else if( b->getCommandType() == GUI_COMMAND_SPECIAL_POWER_FROM_SHORTCUT
							 && mine[at].button->getCommandType() != GUI_COMMAND_SPECIAL_POWER_FROM_SHORTCUT )
				mine[at].button = b;
			// The button's sciences are the power's levels, lowest first ("These will cause the buttons to change icons").
			const ScienceVec &list = b->getScienceVec();
			for( size_t k = 0; k < list.size(); ++k )
				if( std::find( sciences[at].begin(), sciences[at].end(), list[k] ) == sciences[at].end() )
					sciences[at].push_back( list[k] );
		}

		for( size_t i = 0; i < mine.size(); ++i )
		{
			// A level the module picks by that no button lists (mod data) still gets its button, after the listed ones.
			std::vector<ScienceType> moduleLevels;
			gxPowerLevels( mine[i].power, mine[i].carrier, moduleLevels );
			for( size_t k = 0; k < moduleLevels.size(); ++k )
				if( std::find( sciences[i].begin(), sciences[i].end(), moduleLevels[k] ) == sciences[i].end() )
					sciences[i].push_back( moduleLevels[k] );

			DebugPowerEntry e = mine[i];
			e.label = debugPowerLabel( e.button, e.power );
			// A named level (the MOAB) is a row of its own; the rest are this row's level buttons.
			std::vector<ScienceType> named;
			for( size_t k = 0; k < sciences[i].size(); ++k )
			{
				if( debugPowerNamedLevel( sciences[i][k] ) != nullptr )
					named.push_back( sciences[i][k] );
				else if( e.levelCount < DBG_POWER_LEVELS )
					e.levels[ e.levelCount++ ] = sciences[i][k];
			}
			s_powerCatalog.push_back( e );
			for( size_t k = 0; k < named.size(); ++k )
			{
				DebugPowerEntry n = e;
				n.label = UnicodeString( debugPowerNamedLevel( named[k] ) );
				n.levels[0] = named[k];
				n.levelCount = 1;
				s_powerCatalog.push_back( n );
			}
		}
	}
	std::sort( s_powerCatalog.begin(), s_powerCatalog.end(), debugPowerEntryLess );		// by general, then by name
	if( s_powerCatalog.size() > (size_t)DBG_MAX_POWERS )
		s_powerCatalog.resize( DBG_MAX_POWERS );
}

/// Who a shot from this tab fires as: Neutral when asked, else the player picked on the Cheats tab (or yourself).
static Int debugPowerAsIndex( void )
{
	return s_powerAsNeutral ? 0 : selectedCheatTarget();
}

static void setPowerResult( const UnicodeString &text )
{
	if( s_powerResult )
		debugSetLine( s_powerResult, text );
}

/// The general a fresh tab shows: the fire-as player's own (their side), else the first.
static Int debugPowerDefaultGeneral( void )
{
	const Int as = debugPowerAsIndex();
	const Player *p = ( ThePlayerList != nullptr && as > 0 && as < ThePlayerList->getPlayerCount() ) ? ThePlayerList->getNthPlayer( as ) : nullptr;
	for( Int g = 0; p != nullptr && g < (Int)s_powerGenerals.size(); ++g )
		if( s_powerGenerals[g].side.compare( p->getSide() ) == 0 )
			return g;
	return s_powerGenerals.empty() ? -1 : 0;
}

/// Fill the rows with the shown general's powers, and the picker with its faction's generals (the shown one disabled:
/// "you are here", as the tab row does).
static void fillPowerRows( void )
{
	if( s_powerGeneral < 0 || s_powerGeneral >= (Int)s_powerGenerals.size() )
		s_powerGeneral = debugPowerDefaultGeneral();
	const Int faction = ( s_powerGeneral >= 0 ) ? s_powerGenerals[ s_powerGeneral ].faction : -1;

	for( Int f = 0; f < DBG_POWER_FACTIONS; ++f )
		if( s_powerFactionButton[f] != nullptr )
			s_powerFactionButton[f]->winEnable( f != faction );
	for( Int g = 0; g < (Int)s_powerGenerals.size() && g < DBG_MAX_GENERALS; ++g )
	{
		if( s_powerGeneralButton[g] == nullptr )
			continue;
		const Bool mine = s_powerGenerals[g].faction == faction;
		s_powerGeneralButton[g]->winHide( !mine );
		s_powerGeneralButton[g]->winEnable( g != s_powerGeneral );
	}

	Int row = 0, notShown = 0;
	for( size_t i = 0; i < s_powerCatalog.size(); ++i )
	{
		const DebugPowerEntry &e = s_powerCatalog[i];
		if( e.generalIndex != s_powerGeneral )
			continue;
		if( row >= DBG_POWER_ROWS || s_powerButton[row] == nullptr )
		{
			++notShown;
			continue;
		}
		s_powerRowEntry[row] = (Int)i;
		// EA's placeholder art (the unused Crate Drop has it) draws a black tile: such a row shows its name instead.
		// Trade-off: the one placeholder name in the retail data; add one if a mod ships another.
		const Image *art = e.button->getButtonImage();
		const Bool noArt = art == nullptr || art->getName().compareNoCase( "SCTempDefaultCommand" ) == 0 || s_powerIconButton[row] == nullptr;
		if( s_powerIconButton[row] != nullptr )
			s_powerIconButton[row]->winHide( TRUE );
		if( s_powerTextButton[row] != nullptr )
			s_powerTextButton[row]->winHide( TRUE );
		s_powerButton[row] = noArt ? s_powerTextButton[row] : s_powerIconButton[row];
		if( s_powerButton[row] == nullptr )
			continue;
		if( noArt )
		{
			Int w = 0, h = 0;
			s_powerButton[row]->winGetSize( &w, &h );
			GadgetButtonSetText( s_powerButton[row], e.label );
			CodeGuiFitTextWidth( s_powerButton[row], w - CodeGuiScaleX( 6 ), 12 );
		}
		else
			GadgetButtonSetEnabledImage( s_powerButton[row], art );
		UnicodeString tip;
		if( e.levelCount > 1 )
			tip.format( L"%s - %s. Fires level %d; the buttons on the right pick a level.", e.label.str(), e.general.str(), e.levelCount );
		else
			tip.format( L"%s - %s", e.label.str(), e.general.str() );
		s_powerButton[row]->winSetTooltip( tip );
		s_powerButton[row]->winHide( FALSE );
		if( s_powerRowLabel[row] != nullptr )
		{
			s_powerRowLabel[row]->winHide( FALSE );
			debugSetLine( s_powerRowLabel[row], e.label );
		}
		for( Int k = 0; k < DBG_POWER_LEVELS; ++k )
		{
			GameWindow *lv = s_powerLevelButton[row][k];
			if( lv == nullptr )
				continue;
			lv->winHide( !( e.levelCount > 1 && k < e.levelCount ) );
			UnicodeString t;
			t.format( L"%s level %d", e.label.str(), k + 1 );
			lv->winSetTooltip( t );
		}
		++row;
	}
	const Int shown = row;
	for( ; row < DBG_POWER_ROWS; ++row )
	{
		s_powerRowEntry[row] = -1;
		if( s_powerIconButton[row] != nullptr )
			s_powerIconButton[row]->winHide( TRUE );
		if( s_powerTextButton[row] != nullptr )
			s_powerTextButton[row]->winHide( TRUE );
		if( s_powerRowLabel[row] != nullptr )
			s_powerRowLabel[row]->winHide( TRUE );
		for( Int k = 0; k < DBG_POWER_LEVELS; ++k )
			if( s_powerLevelButton[row][k] != nullptr )
				s_powerLevelButton[row][k]->winHide( TRUE );
	}
	if( s_powerMoreLabel != nullptr )
	{
		UnicodeString more;
		if( notShown > 0 )
			more.format( L"%d more powers do not fit on this tab.", notShown );
		else if( shown == 0 && !s_powerCatalog.empty() )
			more = UnicodeString( L"This general has no power aimed at the map in this game's data." );
		s_powerMoreLabel->winHide( more.isEmpty() );
		debugSetLine( s_powerMoreLabel, more );
	}
	s_powerShownAs = -2;	// the greying is for the rows now shown
}

/// Grey every row the chosen player cannot fire (gxPowerFireCheck is the simulation's own plan, run read-only, for the
/// row's general and level), and say who the shot fires as. Cheap enough at the menu's 4 Hz: one walk of that player's
/// objects per row.
static void refreshPowersTab( void )
{
	if( ThePlayerList == nullptr )
		return;
	debugTargetPickersSync();
	const Int as = debugPowerAsIndex();
	Player *p = ( as >= 0 && as < ThePlayerList->getPlayerCount() ) ? ThePlayerList->getNthPlayer( as ) : nullptr;
	const Int rule = gxPowerFireAs( as, ThePlayerList->getPlayerCount(), p != nullptr && p->isPlayerObserver(),
		p != nullptr && p->isPlayerActive() );
	const Player *owner = ( rule == GX_POWER_AS_NEUTRAL ) ? ThePlayerList->getNeutralPlayer() : ( rule == GX_POWER_AS_TARGET ? p : nullptr );
	const Bool mayCheat = debugSyncedCheatsRefusal() == nullptr;

	// The big line = who the shot fires as, in their colour; the note beneath = what to do or why nothing can fire
	//
	{
		static const WideChar *hint = L"Pick a power, then click the map. Esc or right-click cancels. Hold Shift to keep firing.";
		UnicodeString line;
		if( !mayCheat )
		{
			debugTargetBig( s_powerTargetBig, nullptr, L"Powers are disabled" );
			line.format( L"Refused: %s.", debugSyncedCheatsRefusal() );
		}
		else if( owner == nullptr )
		{
			debugTargetBig( s_powerTargetBig, nullptr, L"No target - pick a player below to fire as them" );
			line = UnicodeString( L"Every icon is grey because an observer owns nothing to fire from. Or fire as Neutral (the As button)." );
		}
		else if( as == 0 )
		{
			if( s_powerTargetBig != nullptr )
			{
				debugSetLine( s_powerTargetBig, UnicodeString( L"Neutral  -  a world strike that belongs to no player" ), DBG_TARGET_POINT );
				debugTextColor( s_powerTargetBig, CodeGuiGetTheme().accent );
			}
			line = UnicodeString( hint );
		}
		else if( rule == GX_POWER_AS_NEUTRAL )
		{
			debugTargetBig( s_powerTargetBig, p, L"" );
			line.format( L"%s is defeated, so the shot fires as Neutral. %s", cheatTargetName( as ).str(), hint );
		}
		else
		{
			debugTargetBig( s_powerTargetBig, p, L"" );
			line = UnicodeString( hint );
		}
		debugSetLine( s_powerAsLabel, line );
		debugTextColor( s_powerAsLabel, ( !mayCheat || owner == nullptr ) ? DBG_WARN : DBG_MUTED );
	}

	// Per icon: grey it when that player cannot fire it, and say WHY in plain words naming the player (the tooltip now,
	// the footer while the mouse is over it: GBM_MOUSE_ENTERING). Rewritten only when the owner or the code changed.
	UnicodeString who;
	if( owner != nullptr )
		who = ( as == 0 || rule == GX_POWER_AS_NEUTRAL ) ? UnicodeString( L"Neutral" ) : cheatTargetName( as );
	for( Int i = 0; i < DBG_POWER_ROWS; ++i )
	{
		if( s_powerButton[i] == nullptr || s_powerRowEntry[i] < 0 || s_powerRowEntry[i] >= (Int)s_powerCatalog.size() )
			continue;
		const DebugPowerEntry &e = s_powerCatalog[ s_powerRowEntry[i] ];
		const ScienceType level = ( e.levelCount > 0 ) ? e.levels[ e.levelCount - 1 ] : GX_POWER_LEVEL_AUTO;
		const Int code = ( !mayCheat ) ? -2 : ( owner == nullptr ) ? -1 : (Int)gxPowerFireCheck( owner, e.power, e.carrier, level );
		const Bool can = ( code >= 0 && gxPowerFired( code ) );
		if( ( ( s_powerButton[i]->winGetStatus() & WIN_STATUS_ENABLED ) != 0 ) != ( can != FALSE ) )
			s_powerButton[i]->winEnable( can );
		// The name says it too: a greyed white icon (the particle cannon's beam) looks like a live one.
		debugTextColor( s_powerRowLabel[i], can ? CodeGuiGetTheme().textNormal : DBG_MUTED );
		for( Int k = 0; k < DBG_POWER_LEVELS; ++k )
			if( s_powerLevelButton[i][k] != nullptr && ( ( s_powerLevelButton[i][k]->winGetStatus() & WIN_STATUS_ENABLED ) != 0 ) != ( can != FALSE ) )
				s_powerLevelButton[i][k]->winEnable( can );
		if( as == s_powerShownAs && owner == s_powerShownOwner && code == s_powerReasonCode[i] )
			continue;		// the owner too: a picked player who is defeated keeps `as` while the shot moves to Neutral
		s_powerReasonCode[i] = code;
		UnicodeString &why = s_powerReasonText[i];
		switch( code )
		{
			case (Int)GX_POWER_FIRED:				why.clear(); break;
			case (Int)GX_POWER_OFFMAP:			why.clear(); break;	// fires: from off the map (said by the footer's "ready" line)
			case -2:											why.format( L"Refused: %s.", debugSyncedCheatsRefusal() ); break;
			case -1:											why = UnicodeString( L"No target: an observer owns nothing to fire from - pick a player above" ); break;
			case (Int)GX_POWER_NEEDS_OWN:		why.format( L"%s has no %s - the beam needs its own building", who.str(), e.label.str() ); break;
			case (Int)GX_POWER_NO_SOURCE:		why.format( L"%s owns nothing to fire from", who.str() ); break;
			case (Int)GX_POWER_OWN_DISABLED:	why.format( L"%s's %s building is disabled right now (unpowered, hacked or paused)", who.str(), e.label.str() ); break;
			case (Int)GX_POWER_NO_CARRIER:	why.format( L"Nothing %s owns, or could own, fires %s this way", who.str(), e.label.str() ); break;
			default:											why.format( L"%s cannot fire %s here", who.str(), e.label.str() ); break;
		}
		UnicodeString tip = e.label;
		if( !e.general.isEmpty() )
		{
			tip.concat( L" - " );
			tip.concat( e.general );
		}
		if( !why.isEmpty() )
		{
			tip.concat( L" : " );
			tip.concat( why );
		}
		if( s_powerButton[i]->winGetInstanceData() != nullptr )
			s_powerButton[i]->winGetInstanceData()->setTooltipText( tip );
	}
	s_powerShownAs = as;
	s_powerShownOwner = owner;

	// The footer while the mouse is over an icon: that icon's reason (or "ready"). A DISABLED icon takes no mouse messages
	// (winEnable(FALSE) drops it from the hit test), so this tick asks the mouse where it is
	// instead. Leaving every icon restores the default line, but only over a hover line of ours: a shot's own result
	// (setPowerResult from armPower / firePowerAt) stays until the next hover.
	// Not while the picker's list is open (its rows hang over the icons: the grab is the picker's) or the mouse is on the
	// picker itself; and rewritten when the icon OR its text changed - the target can change under a still pointer
	//
	Int over = -1;
	Bool pickerBusy = FALSE;
	for( GameWindow *g = TheWindowManager->winGetGrabWindow(); g != nullptr && !pickerBusy; g = g->winGetParent() )
		pickerBusy = ( g == s_targetPick[1] );
	if( TheMouse != nullptr && !pickerBusy )
	{
		const ICoord2D &m = TheMouse->getMouseStatus()->pos;
		if( s_targetPick[1] == nullptr || !s_targetPick[1]->winPointInWindow( m.x, m.y ) )
			for( Int i = 0; i < s_powerButtonCount && over < 0; ++i )
			{
				// The row: its icon, its name and its level buttons.
				Bool in = s_powerButton[i] != nullptr && !s_powerButton[i]->winIsHidden() && s_powerButton[i]->winPointInWindow( m.x, m.y );
				in = in || ( s_powerRowLabel[i] != nullptr && !s_powerRowLabel[i]->winIsHidden() && s_powerRowLabel[i]->winPointInWindow( m.x, m.y ) );
				for( Int k = 0; k < DBG_POWER_LEVELS && !in; ++k )
					in = s_powerLevelButton[i][k] != nullptr && !s_powerLevelButton[i][k]->winIsHidden() && s_powerLevelButton[i][k]->winPointInWindow( m.x, m.y );
				if( in )
					over = i;
			}
	}
	UnicodeString footer;
	if( over >= 0 && s_powerRowEntry[over] >= 0 && s_powerRowEntry[over] < (Int)s_powerCatalog.size() )
	{
		const DebugPowerEntry &e = s_powerCatalog[ s_powerRowEntry[over] ];
		if( !s_powerReasonText[over].isEmpty() )
			footer = s_powerReasonText[over];
		else if( s_powerReasonCode[over] == (Int)GX_POWER_OFFMAP )
			footer.format( L"%s - %s: no building of theirs, so it comes in from off the map. Click the icon, then the map",
										 e.label.str(), e.general.str() );
		else
			footer.format( L"%s%s%s - ready: click the icon, then the map", e.label.str(), e.general.isEmpty() ? L"" : L" - ", e.general.str() );
	}
	if( over != s_powerHoverIcon || ( over >= 0 && footer.compare( s_powerHoverText ) != 0 ) )
	{
		if( over >= 0 )
			setPowerResult( footer );
		else if( s_powerHoverIcon >= 0 )
			setPowerResult( UnicodeString( DBG_POWER_FOOTER ) );
		s_powerHoverIcon = over;
		s_powerHoverText = footer;
	}
}

static void disarmPower( Bool clearCursor )
{
	if( clearCursor && s_armedButton != nullptr && TheInGameUI != nullptr && TheInGameUI->getGUICommand() == s_armedButton )
		TheInGameUI->setGUICommand( nullptr );
	if( TheInGameUI != nullptr )
		TheInGameUI->gxSetFreeAimCommand( nullptr );
	s_armedPower = nullptr;
	s_armedButton = nullptr;
	s_armedCarrier = nullptr;
	s_armedLevel = SCIENCE_INVALID;
	s_armedAs = -1;
}

/// Spawn's ghost off the cursor (clearGhost: and out of InGameUI's placement, when it is still ours).
static void disarmSpawn( Bool clearGhost )
{
	if( clearGhost && s_spawnArmed != nullptr && TheInGameUI != nullptr && TheInGameUI->gxIsPlacingFree()
			&& TheInGameUI->getPendingPlaceType() == s_spawnArmed )
		TheInGameUI->placeBuildAvailable( nullptr, nullptr );
	s_spawnArmed = nullptr;
	s_spawnArmedTarget = -1;
}

/// Whatever the Debug menu holds the cursor for - a power or Spawn - is off.
static void disarmCursor( Bool clear )
{
	disarmPower( clear );
	disarmSpawn( clear );
}

static void debugPowerForget( void )
{
	disarmCursor( FALSE );
	s_eatLeft = FALSE;
	s_eatRight = FALSE;
	s_eatEscUp = FALSE;
	s_pressHanded = FALSE;
}

static void powerNotice( const UnicodeString &text )
{
	if( TheInGameUI != nullptr )
		TheInGameUI->messageNoFormat( text );
}

/// A row's icon (level -1: its top level) or one of its level buttons was clicked: arm it and give the cursor to the map.
static void armPower( Int row, Int level )
{
	if( row < 0 || row >= DBG_POWER_ROWS || s_powerRowEntry[row] < 0 || s_powerRowEntry[row] >= (Int)s_powerCatalog.size()
			|| TheInGameUI == nullptr )
		return;
	if( const WideChar *refusal = debugSyncedCheatsRefusal() )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", refusal );
		setPowerResult( msg );
		return;
	}
	// A COPY: DebugMenuClose below runs nullifyControls, which empties s_powerCatalog.
	const DebugPowerEntry e = s_powerCatalog[ s_powerRowEntry[row] ];
	if( level < 0 || level >= e.levelCount )
		level = e.levelCount - 1;
	disarmPower( TRUE );
	s_armedPower = e.power;
	s_armedButton = e.button;
	s_armedCarrier = e.carrier;
	s_armedLevel = ( level >= 0 ) ? e.levels[ level ] : SCIENCE_INVALID;
	s_armedAs = debugPowerAsIndex();
	if( e.levelCount > 1 )
		s_armedLabel.format( L"%s %d (%s)", e.label.str(), level + 1, e.general.str() );
	else
		s_armedLabel.format( L"%s (%s)", e.label.str(), e.general.str() );

	disarmSpawn( TRUE );
	DebugMenuClose();
	TheInGameUI->gxSetFreeAimCommand( e.button );	// no selected unit carries it: the decal is the power's own radius
	TheInGameUI->setGUICommand( e.button );		// the power's own cursor and radius decal

	UnicodeString line;
	line.format( L"%s: click the map to fire as %s. Esc or right-click cancels, Shift keeps it armed.", s_armedLabel.str(),
							 s_armedAs == 0 ? L"Neutral" : cheatTargetName( s_armedAs ).str() );
	powerNotice( line );
}

static void firePowerAt( const Coord3D &where )
{
	if( const WideChar *refusal = debugSyncedCheatsRefusal() )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", refusal );
		powerNotice( msg );
		return;
	}
	GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_GX_CHEAT_FIRE_POWER );
	if( msg == nullptr )
		return;
	msg->appendIntegerArgument( s_armedAs );
	msg->appendIntegerArgument( (Int)s_armedPower->getID() );
	msg->appendLocationArgument( where );
	msg->appendIntegerArgument( s_armedCarrier != nullptr ? (Int)s_armedCarrier->getTemplateID() : 0 );
	// The level as its science's name id, not the ScienceType (this process's NameKey): 0 = the player's own.
	msg->appendIntegerArgument( ( s_armedLevel != SCIENCE_INVALID && TheScienceStore != nullptr )
		? (Int)TheScienceStore->getWireIdForScience( s_armedLevel ) : 0 );
	DEBUG_LOG(( "DebugMenu: sent FIRE_POWER %s as player %d at %.1f,%.1f", s_armedPower->getName().str(), s_armedAs, where.x, where.y ));

	UnicodeString line;
	line.format( L"Sent: %s as %s. Lands in a few frames.", s_armedLabel.str(),
							 s_armedAs == 0 ? L"Neutral" : cheatTargetName( s_armedAs ).str() );
	powerNotice( line );
}

/// Spawn: the menu closes and the cursor carries the picked unit's ghost - InGameUI's own
/// build-placement ghost, untinted (gxPlaceFree: no builder to check legality against) - until a click on the map spawns the
/// count there (the translator below), or Esc / right-click cancel. The order, target, count and rank are fixed now.
static void armSpawn( void )
{
	const ThingTemplate *tmpl = spawnPickedTemplate();
	Int target = -1;
	if( tmpl == nullptr || TheInGameUI == nullptr || TheTacticalView == nullptr
			|| !cheatOrderTarget( GameMessage::MSG_GX_CHEAT_SPAWN_UNIT, target ) )
		return;
	disarmCursor( TRUE );
	TheInGameUI->setGUICommand( nullptr );		// a command the player had pending would own the next press (spawnHeld)
	s_spawnArmed = tmpl;
	s_spawnArmedTarget = target;
	s_spawnArmedCount = spawnCount();
	s_spawnArmedVet = s_spawnVet;
	s_spawnArmedSelection = TheInGameUI->getSelectionRevision();
	const Bool neutral = ThePlayerList != nullptr && GameLogic::gxSpawnGoesNeutral( ThePlayerList->getNthPlayer( target ) );
	UnicodeString name = tmpl->getDisplayName();
	if( name.isEmpty() || name.startsWithNoCase( L"MISSING:" ) )
		name.translate( tmpl->getName() );
	s_spawnArmedLabel.format( L"%d x %s for %s%s", s_spawnArmedCount, name.str(), cheatTargetName( target ).str(),
		neutral ? L" (as civilians)" : L"" );

	DebugMenuClose();
	TheInGameUI->gxPlaceFree( tmpl );

	UnicodeString line;
	line.format( L"Spawn %s: click the map to place them. Esc or right-click cancels, Shift keeps it armed.", s_spawnArmedLabel.str() );
	powerNotice( line );
}

static void spawnAt( const Coord3D &where )
{
	if( const WideChar *refusal = debugSyncedCheatsRefusal() )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", refusal );
		powerNotice( msg );
		return;
	}
	GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_GX_CHEAT_SPAWN_UNIT );
	if( msg == nullptr )
		return;
	msg->appendIntegerArgument( s_spawnArmedTarget );
	msg->appendIntegerArgument( (Int)s_spawnArmed->getTemplateID() );
	msg->appendLocationArgument( where );
	msg->appendIntegerArgument( s_spawnArmedCount );
	msg->appendIntegerArgument( s_spawnArmedVet );
	DEBUG_LOG(( "DebugMenu: sent SPAWN_UNIT template %d x%d vet %d at %.1f,%.1f for player %d (placed)",
		(Int)s_spawnArmed->getTemplateID(), s_spawnArmedCount, s_spawnArmedVet, where.x, where.y, s_spawnArmedTarget ));
#if defined(GX_TEST_INSTRUMENTS)
	fprintf( stderr, "[GXPOWERPAL] frame %u spawn placed at %.0f,%.0f: %s x%d for player %d\n",
		TheGameLogic != nullptr ? (unsigned)TheGameLogic->getFrame() : 0u, where.x, where.y, s_spawnArmed->getName().str(),
		s_spawnArmedCount, s_spawnArmedTarget );
	fflush( stderr );
#endif
	UnicodeString line;
	line.format( L"Sent: spawn %s. Lands in a few frames.", s_spawnArmedLabel.str() );
	powerNotice( line );
}

/// Does the Debug menu still hold the cursor (InGameUI may have moved on: a command bar button, a building to place)?
static Bool powerHeld( void )
{
	return s_armedPower != nullptr && s_armedButton != nullptr && TheInGameUI != nullptr && TheInGameUI->getGUICommand() == s_armedButton;
}

/// ...and Spawn's: its placement, with no GUI command over it (Place Beacon's hotkey sets one and leaves the placement: the
/// next press is the beacon's), and the selection as it was when it armed (a selection hotkey only
/// clears the GUI command, ControlBar::onDrawableSelected, and leaves a builderless placement).
/// A revision, not the change's frame: in a paused match two changes share one logic frame.
static Bool spawnHeld( void )
{
	return s_spawnArmed != nullptr && TheInGameUI != nullptr && TheInGameUI->gxIsPlacingFree()
		&& TheInGameUI->getPendingPlaceType() == s_spawnArmed && TheInGameUI->getGUICommand() == nullptr
		&& TheInGameUI->getSelectionRevision() == s_spawnArmedSelection;
}

/// The map side of the Powers tab: after the windows (a click on the command bar or a menu is theirs), before the meta
/// map (ESC is ours while armed, not the options menu). Passes everything through while nothing is armed.
class GXPowerPaletteTranslator : public GameMessageTranslator
{
public:
	virtual GameMessageDisposition translateGameMessage( const GameMessage *msg ) override
	{
		const GameMessage::Type t = msg->getType();
		// A fresh press starts a fresh click: a release the windows took (over the command bar, say) never reached us, and
		// a flag left set would swallow the NEXT click's release and leave a drag or a scroll stuck.
		if( t == GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN || t == GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK )
			s_eatLeft = FALSE;
		if( t == GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN || t == GameMessage::MSG_RAW_MOUSE_RIGHT_DOUBLE_CLICK )
			s_eatRight = FALSE;
		const Bool escKey = ( t == GameMessage::MSG_RAW_KEY_DOWN || t == GameMessage::MSG_RAW_KEY_UP ) && msg->getArgument( 0 )->integer == KEY_ESC;
		if( escKey && t == GameMessage::MSG_RAW_KEY_DOWN && ( msg->getArgument( 1 )->integer & KEY_STATE_AUTOREPEAT ) == 0 )
			s_eatEscUp = FALSE;
		// A press the spectator HUD handed on (DebugMenuTakesPress) is ours whatever happened since: an Esc or a right-click
		// earlier in this batch may have cancelled the shot, and passed on it would begin a selection drag whose release the HUD
		// has already drained.
		const Bool press = t == GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN || t == GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK;
		const Bool handed = press && s_pressHanded;
		if( press )
			s_pressHanded = FALSE;
		const Bool armed = s_armedPower != nullptr || s_spawnArmed != nullptr;
		const Bool leftFamily = t == GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP
			|| ( !armed && t == GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK )
			|| t == GameMessage::MSG_RAW_MOUSE_LEFT_DRAG || t == GameMessage::MSG_MOUSE_LEFT_CLICK || t == GameMessage::MSG_MOUSE_LEFT_DOUBLE_CLICK;
		if( s_eatLeft && leftFamily )
		{
			if( t == GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_UP )
				s_eatLeft = FALSE;
			return DESTROY_MESSAGE;
		}
		if( s_eatRight && ( t == GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP || t == GameMessage::MSG_MOUSE_RIGHT_CLICK ) )
		{
			if( t == GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_UP )
				s_eatRight = FALSE;
			return DESTROY_MESSAGE;
		}
		// The cancelling Esc's key-up is ours too, or an Esc bound on its release would act on it.
		if( s_eatEscUp && escKey && t == GameMessage::MSG_RAW_KEY_UP )
		{
			s_eatEscUp = FALSE;
			return DESTROY_MESSAGE;
		}
		if( !armed )
		{
			if( !handed )
				return KEEP_MESSAGE;
			s_eatLeft = TRUE;
			return DESTROY_MESSAGE;
		}

		// Something else took the cursor (a command bar button, a selection hotkey, a building to place): the shot or the
		// spawn is off, quietly.
		const Bool spawn = s_spawnArmed != nullptr;
		if( spawn ? !spawnHeld() : !powerHeld() )
		{
			// The ghost goes too when its placement is still ours (a GUI command took the press); another placement or
			// command keeps what it set.
			if( spawn )
				disarmSpawn( TRUE );
			else
				disarmPower( FALSE );
			if( !handed )
				return KEEP_MESSAGE;
			s_eatLeft = TRUE;
			return DESTROY_MESSAGE;
		}
		const WideChar *cancelled = spawn ? L"Spawn cancelled." : L"Power cancelled.";

		switch( t )
		{
			case GameMessage::MSG_RAW_MOUSE_LEFT_BUTTON_DOWN:
			case GameMessage::MSG_RAW_MOUSE_LEFT_DOUBLE_CLICK:	// a quick second shot with Shift held arrives as this
			{
				Coord3D where;
				const ICoord2D pixel = msg->getArgument( 0 )->pixel;
				s_eatLeft = TRUE;
				if( TheTacticalView == nullptr || !TheTacticalView->screenToTerrain( &pixel, &where ) )
					return DESTROY_MESSAGE;
				if( spawn )
					spawnAt( where );
				else
					firePowerAt( where );
				const Bool keep = msg->getArgumentCount() > 1 && ( msg->getArgument( 1 )->integer & KEY_STATE_SHIFT ) != 0;
				if( !keep )
					disarmCursor( TRUE );
				return DESTROY_MESSAGE;
			}
			case GameMessage::MSG_RAW_MOUSE_RIGHT_BUTTON_DOWN:
			case GameMessage::MSG_RAW_MOUSE_RIGHT_DOUBLE_CLICK:
				s_eatRight = TRUE;
				disarmCursor( TRUE );
				powerNotice( UnicodeString( cancelled ) );
				return DESTROY_MESSAGE;
			case GameMessage::MSG_RAW_KEY_DOWN:
				if( msg->getArgument( 0 )->integer == KEY_ESC )
				{
					s_eatEscUp = TRUE;
					disarmCursor( TRUE );
					powerNotice( UnicodeString( cancelled ) );
					return DESTROY_MESSAGE;
				}
				return KEEP_MESSAGE;
			default:
				return KEEP_MESSAGE;
		}
	}
	virtual ~GXPowerPaletteTranslator() override {}
};

/// The cursor side, attached after the command translator (70) and before the hint spy (100): the mouse-over hints are made
/// by the selection translator (50), after the palette above has run, and the command translator then calls the cursor
/// invalid - no selected unit carries this power. Every point is a valid
/// target, so its invalid hint goes and a valid one takes its place: the power's own cursor, as a player's command bar shows.
class GXPowerPaletteHintTranslator : public GameMessageTranslator
{
public:
	virtual GameMessageDisposition translateGameMessage( const GameMessage *msg ) override
	{
		if( !powerHeld() )		// a power's cursor only: Spawn's ghost is InGameUI's placement, with its own cursor
			return KEEP_MESSAGE;
		switch( msg->getType() )
		{
			case GameMessage::MSG_INVALID_GUICOMMAND_HINT:
				return DESTROY_MESSAGE;
			case GameMessage::MSG_MOUSEOVER_DRAWABLE_HINT:
			case GameMessage::MSG_MOUSEOVER_LOCATION_HINT:
				TheMessageStream->appendMessage( GameMessage::MSG_VALID_GUICOMMAND_HINT );
#if defined(GX_TEST_INSTRUMENTS)
				if( m_hintLogged != s_armedPower )		// once per arm: the picture run's proof the cursor is the power's own
				{
					m_hintLogged = s_armedPower;
					fprintf( stderr, "[GXPOWERPAL] frame %u cursor: valid target (%s) for %s\n",
						TheGameLogic != nullptr ? (unsigned)TheGameLogic->getFrame() : 0u, s_armedButton->getCursorName().str(),
						s_armedPower->getName().str() );
					fflush( stderr );
				}
#endif
				return KEEP_MESSAGE;		// the hint spy still wants it (its own mouse-over work)
			default:
				return KEEP_MESSAGE;
		}
	}
	virtual ~GXPowerPaletteHintTranslator() override {}
#if defined(GX_TEST_INSTRUMENTS)
private:
	const SpecialPowerTemplate *m_hintLogged = nullptr;
#endif
};

GameMessageTranslator *gxNewPowerPaletteTranslator( void )
{
	return MSGNEW( "GameClientSubsystem" ) GXPowerPaletteTranslator;
}

GameMessageTranslator *gxNewPowerPaletteHintTranslator( void )
{
	return MSGNEW( "GameClientSubsystem" ) GXPowerPaletteHintTranslator;
}

Bool DebugMenuHoldsCursor( void )
{
	return powerHeld() || spawnHeld();
}

Bool DebugMenuTakesPress( void )
{
	if( !DebugMenuHoldsCursor() )
		return FALSE;
	s_pressHanded = TRUE;
	return TRUE;
}

#if defined(GX_TEST_INSTRUMENTS)
static void selectTab( Int tab );

// GeneralsX: GX_TEST_POWERPAL="<frame>:<step>,..." - a TEST INSTRUMENT for the picture run (scripts/test/powers-palette-shots.sh).
// A tab's name (stats, players, ... saves, as on its button) opens the menu on that tab; close closes it; arm presses the A-10's
// icon (armPower, the click handler's own call) and prints "[GXPOWERPAL] test ready: armed" so the driver's REAL mouse click
// can fire it through the translator.
void DebugMenuTestScript( void )
{
	static UnsignedInt s_frame[16];
	static char s_step[16][64];
	static Int s_count = -1, s_at = 0;
	if( s_count < 0 )
	{
		s_count = 0;
		const char *v = getenv( "GX_TEST_POWERPAL" );
		unsigned f = 0; int n = 0;
		// A step runs to the next comma: gen=<side> and arm=<power>[:<level>] carry '=', '_', ':' and digits.
		while( v != nullptr && s_count < 16 && sscanf( v, "%u:%63[A-Za-z0-9=_:]%n", &f, s_step[s_count], &n ) == 2 )
		{
			s_frame[s_count++] = f;
			v += n;
			if( *v != ',' )
				break;
			++v;
		}
	}
	if( s_at >= s_count || TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGameLogic->isLoadingMap()
			|| TheGameLogic->getFrame() < s_frame[ s_at ] )
		return;
	const char *step = s_step[ s_at++ ];
	Int tab = -1;
	for( Int i = 0; i < DBG_TAB_COUNT && tab < 0; ++i )
	{
		AsciiString name;
		name.translate( UnicodeString( s_tabLabels[i] ) );
		if( name.compareNoCase( step ) == 0 )
			tab = i;
	}
	if( tab >= 0 )
	{
		DebugMenuOpen();
		selectTab( tab );
	}
	else if( strcmp( step, "close" ) == 0 )
		DebugMenuClose();
	else if( strcmp( step, "vet" ) == 0 )
	{
		// The picture run's rank step: Regular -> Veteran -> Elite -> Heroic -> Regular, what the > button does.
		s_spawnVet = ( s_spawnVet >= (Int)LEVEL_LAST ) ? (Int)LEVEL_FIRST : s_spawnVet + 1;
		refreshSpawnVetLabel();
	}
	else if( strcmp( step, "target" ) == 0 )
	{
		// The picture run's "a player as the target": the first row of the Cheats list that is a live, non-observer player
		// other than you, picked the way the drop-downs pick (debugTargetPicked's path), so every tab shows it.
		if( s_listCheatTarget != nullptr && ThePlayerList != nullptr )
		{
			if( s_cheatTargetIndex.empty() || cheatRosterChanged() )
				refreshCheatTargets();		// a step before any target tab was opened, or a roster that moved since
			for( size_t r = 0; r < s_cheatTargetIndex.size(); ++r )
			{
				Player *p = ThePlayerList->getNthPlayer( s_cheatTargetIndex[r] );
				if( p == nullptr || p->isPlayerObserver() || !p->isPlayerActive() )
					continue;
				const PlayerTemplate *pt = p->getPlayerTemplate();
				if( pt != nullptr && pt->getSide().compareNoCase( "Civilian" ) == 0 )
					continue;		// the map's civilian player is not the picture's "a player"
				GadgetListBoxSetSelected( s_listCheatTarget, (Int)r );
				debugTargetPickersSync();
				refreshCheatTargetInfo();
				refreshSpawnTarget();
				s_powerShownAs = -2;
				refreshPowersTab();
				break;
			}
		}
	}
	else if( strcmp( step, "target=civ" ) == 0 )
	{
		// GeneralsX: the map's civilian player as the target.
		if( s_listCheatTarget != nullptr && ThePlayerList != nullptr )
		{
			if( s_cheatTargetIndex.empty() || cheatRosterChanged() )
				refreshCheatTargets();
			for( size_t r = 0; r < s_cheatTargetIndex.size(); ++r )
			{
				const Player *p = ThePlayerList->getNthPlayer( s_cheatTargetIndex[r] );
				const PlayerTemplate *pt = ( p != nullptr ) ? p->getPlayerTemplate() : nullptr;
				if( pt == nullptr || pt->getSide().compareNoCase( "Civilian" ) != 0 )
					continue;
				GadgetListBoxSetSelected( s_listCheatTarget, (Int)r );
				debugTargetPickersSync();
				refreshCheatTargetInfo();
				refreshSpawnTarget();
				break;
			}
		}
	}
	else if( strcmp( step, "asneutral" ) == 0 )
	{
		// GeneralsX: the Powers tab's As button set to Neutral, as its click does.
		s_powerAsNeutral = TRUE;
		if( s_buttonPowerAs != nullptr )
			GadgetButtonSetText( s_buttonPowerAs, UnicodeString( L"As: Neutral" ) );
		s_powerShownAs = -2;
		refreshPowersTab();
	}
	else if( strncmp( step, "press=", 6 ) == 0 )
	{
		// GeneralsX: press=revealstealth|hidestealth: what a click on that Cheats-tab button sends its
		// owner (GadgetPushButton's GBM_SELECTED), so the menu's own handler runs - the Reveal stealth picture run.
		GameWindow *b = ( strcmp( step + 6, "revealstealth" ) == 0 ) ? s_buttonRevealStealth
			: ( strcmp( step + 6, "hidestealth" ) == 0 ) ? s_buttonHideStealth : nullptr;
		if( b != nullptr && b->winGetInstanceData() != nullptr )
			TheWindowManager->winSendSystemMsg( b->winGetInstanceData()->getOwner(), GBM_SELECTED, (WindowMsgData)b, 0 );
		fprintf( stderr, "[GXPOWERPAL] frame %u press %s: %s\n", (unsigned)TheGameLogic->getFrame(), step + 6,
			b != nullptr ? "sent" : "no such button" );
	}
	else if( strcmp( step, "state" ) == 0 )
	{
		// GeneralsX: is a power (or Spawn) still armed (the Esc check: armed, a real Esc, then this says armed=0)?
		fprintf( stderr, "[GXPOWERPAL] frame %u state armed=%d\n", (unsigned)TheGameLogic->getFrame(), DebugMenuHoldsCursor() ? 1 : 0 );
	}
	else if( strncmp( step, "spawn=", 6 ) == 0 )
	{
		// GeneralsX: spawn=<template>[:<count>] - pick the template and the count, then the Spawn button's own call.
		AsciiString want( step + 6 );
		Int count = 1;
		const char *colon = strchr( want.str(), ':' );
		if( colon != nullptr )
		{
			count = atoi( colon + 1 );
			AsciiString name;
			for( const char *c = want.str(); c != colon; ++c )
				name.concat( *c );
			want = name;
		}
		s_spawnPick = want;
		for( Int i = 0; i < DBG_NUM_SPAWN_COUNTS; ++i )
			if( s_spawnCountSteps[i] <= count )
				s_spawnCountIdx = i;
		gxSpawnUnit();
	}
	else if( strncmp( step, "armspawn=", 9 ) == 0 )
	{
		// GeneralsX: armspawn=<template>[:<count>] - pick them, then the Spawn button's own call (armSpawn): the menu closes
		// and the ghost rides the cursor; the driver's REAL click places them.
		AsciiString want( step + 9 );
		Int count = 1;
		const char *colon = strchr( want.str(), ':' );
		if( colon != nullptr )
		{
			count = atoi( colon + 1 );
			AsciiString name;
			for( const char *c = want.str(); c != colon; ++c )
				name.concat( *c );
			want = name;
		}
		s_spawnPick = want;
		for( Int i = 0; i < DBG_NUM_SPAWN_COUNTS; ++i )
			if( s_spawnCountSteps[i] <= count )
				s_spawnCountIdx = i;
		armSpawn();
	}
	else if( strncmp( step, "selsame=", 8 ) == 0 )
	{
		// GeneralsX: selsame=<template>: a selection change, Spawn armed, a second selection change, all
		// in ONE logic frame - a paused match's case. stamp_held is the old frame-stamp check on
		// that state (1 = it would have kept Spawn armed), armed is the shipping check (must be 0).
		Drawable *pick[2] = { nullptr, nullptr };
		const Player *me = ThePlayerList != nullptr ? ThePlayerList->getLocalPlayer() : nullptr;
		for( Int pass = 0; pass < 2 && pick[1] == nullptr; ++pass )
			for( Object *o = TheGameLogic->getFirstObject(); o != nullptr && pick[1] == nullptr; o = o->getNextObject() )
				if( o->getDrawable() != nullptr && !o->isEffectivelyDead() && ( pass == 1 || o->getControllingPlayer() == me )
						&& o->getDrawable() != pick[0] )
					pick[ pick[0] == nullptr ? 0 : 1 ] = o->getDrawable();
		const UnsignedInt f0 = TheGameLogic->getFrame();
		if( pick[1] != nullptr )
		{
			TheInGameUI->deselectAllDrawables();
			TheInGameUI->selectDrawable( pick[0] );
			s_spawnPick = AsciiString( step + 8 );
			s_spawnCountIdx = 0;
			armSpawn();
			const UnsignedInt stampAtArm = TheInGameUI->getFrameSelectionChanged();
			const Int armedAtArm = DebugMenuHoldsCursor() ? 1 : 0;
			TheInGameUI->selectDrawable( pick[1] );
			const UnsignedInt f1 = TheGameLogic->getFrame();
			const Int stampHeld = TheInGameUI->getFrameSelectionChanged() == stampAtArm ? 1 : 0;
			const Int armed = DebugMenuHoldsCursor() ? 1 : 0;
			// PASS needs the P2 state really built (one frame, Spawn armed, the old stamp unchanged) AND the shipping check off;
			// anything else is VACUOUS (the case was not built) or FAIL (built, and Spawn stayed armed) - review batch-0992.
			const char *verdict = ( f1 != f0 || armedAtArm != 1 || stampHeld != 1 ) ? "VACUOUS" : ( armed == 0 ? "PASS" : "FAIL" );
			fprintf( stderr, "[GXPOWERPAL] frame %u selsame frames=%u,%u armed_at_arm=%d stamp_held=%d armed=%d verdict=%s\n",
				(unsigned)f1, (unsigned)f0, (unsigned)f1, armedAtArm, stampHeld, armed, verdict );
		}
		else
			fprintf( stderr, "[GXPOWERPAL] frame %u selsame no two drawables to select\n", (unsigned)f0 );
	}
	else if( strcmp( step, "spawnprobe" ) == 0 )
	{
		// GeneralsX: where did the last Spawned-list spawn row land? The mean position of its units still alive.
		const GXCheatLedger &ledger = gxCheatLedger();
		for( size_t r = ledger.rows.size(); r-- > 0; )
		{
			if( ledger.rows[r].kind != GX_LEDGER_SPAWN )
				continue;
			Int n = 0;
			Real x = 0.0f, y = 0.0f;
			for( Object *o = TheGameLogic->getFirstObject(); o != nullptr; o = o->getNextObject() )
				if( !o->isEffectivelyDead() && gxLedgerRowHas( ledger.rows[r], (unsigned)o->getID(), (unsigned)o->getProducerID() ) )
				{
					++n;
					x += o->getPosition()->x;
					y += o->getPosition()->y;
				}
			fprintf( stderr, "[GXPOWERPAL] frame %u spawnprobe row=%d what=%d count=%d alive=%d mean=%.0f,%.0f\n",
				(unsigned)TheGameLogic->getFrame(), ledger.rows[r].serial, ledger.rows[r].what, ledger.rows[r].count, n,
				n > 0 ? x / n : 0.0f, n > 0 ? y / n : 0.0f );
			break;
		}
	}
	else if( strncmp( step, "gen=", 4 ) == 0 )
	{
		// GeneralsX: show a general's rows (gen=<PlayerTemplate side>, e.g. gen=AmericaAirForceGeneral) - the pictures.
		for( Int g = 0; g < (Int)s_powerGenerals.size(); ++g )
			if( s_powerGenerals[g].side.compare( step + 4 ) == 0 )
			{
				s_powerGeneral = g;
				fillPowerRows();
				refreshPowersTab();
			}
	}
	else if( strcmp( step, "arm" ) == 0 || strncmp( step, "arm=", 4 ) == 0 )
	{
		// arm: the A-10; arm=<power>[:<level 1-3>] - a row of the general shown (gen= first), e.g. arm=SuperweaponScudStorm.
		AsciiString want( strcmp( step, "arm" ) == 0 ? "SuperweaponA10ThunderboltMissileStrike" : step + 4 );
		Int level = -1;
		const char *colon = strchr( want.str(), ':' );
		if( colon != nullptr )
		{
			level = atoi( colon + 1 ) - 1;
			AsciiString name;
			for( const char *c = want.str(); c != colon; ++c )
				name.concat( *c );
			want = name;
		}
		if( strcmp( step, "arm" ) == 0 )
			for( Int g = 0; g < (Int)s_powerGenerals.size(); ++g )
				if( s_powerGenerals[g].side.compare( "America" ) == 0 && s_powerGeneral != g )
				{
					s_powerGeneral = g;
					fillPowerRows();
				}
		for( Int r = 0; r < DBG_POWER_ROWS; ++r )
			if( s_powerRowEntry[r] >= 0 && s_powerCatalog[ s_powerRowEntry[r] ].power->getName().compare( want ) == 0 )
			{
				armPower( r, level );
				break;
			}
	}
	// The Spawn pane's result line after a spawn step: what the click would have told the player.
	AsciiString said;
	if( strncmp( step, "spawn=", 6 ) == 0 && s_spawnResult != nullptr )
		said.translate( GadgetStaticTextGetText( s_spawnResult ) );
	fprintf( stderr, "[GXPOWERPAL] frame %u step %s%s%s%s\n", (unsigned)TheGameLogic->getFrame(), step,
		( strncmp( step, "arm", 3 ) == 0 && ( s_armedPower != nullptr || s_spawnArmed != nullptr ) ) ? " - test ready: armed" : "",
		said.isEmpty() ? "" : " - said: ", said.str() );
	fflush( stderr );
}
#endif

//-------------------------------------------------------------------------------------------------
// GeneralsX: SPAWNED TAB.
// The rows are the simulation's own ledger (Common/GXCheatPalette.h) - the same on every peer - read here; Remove
// sends a DELETE_OBJECTS ledger order through the same gate as every cheat.
//-------------------------------------------------------------------------------------------------

static UnicodeString debugLedgerWhat( const GXCheatLedgerRow &row )
{
	UnicodeString what;
	if( row.kind == GX_LEDGER_SPAWN )
	{
		const ThingTemplate *t = ( TheThingFactory != nullptr && row.what > 0 && row.what <= 0xFFFF )
			? TheThingFactory->findByTemplateID( (UnsignedShort)row.what ) : nullptr;
		if( t == nullptr )
			what = UnicodeString( L"(unknown unit)" );
		else
		{
			what = t->getDisplayName();
			if( what.isEmpty() || what.startsWithNoCase( L"MISSING:" ) )
				what.translate( t->getName() );
		}
		UnicodeString counted;
		counted.format( L"%d x %s", row.count, what.str() );
		return counted;
	}
	// The level it fired at (the ledger keeps its name id): a named row (the MOAB) by its name, a numbered one as "<name> <n>"
	// else the power's first row.
	for( size_t i = 0; row.level != 0 && TheScienceStore != nullptr && i < s_powerCatalog.size(); ++i )
	{
		const DebugPowerEntry &e = s_powerCatalog[i];
		if( (Int)e.power->getID() != row.what )
			continue;
		for( Int k = 0; k < e.levelCount; ++k )
		{
			if( TheScienceStore->getWireIdForScience( e.levels[k] ) != row.level )
				continue;
			if( e.levelCount == 1 )
				return e.label;
			UnicodeString leveled;
			leveled.format( L"%s %d", e.label.str(), k + 1 );
			return leveled;
		}
	}
	for( size_t i = 0; i < s_powerCatalog.size(); ++i )
		if( (Int)s_powerCatalog[i].power->getID() == row.what )
			return s_powerCatalog[i].label;
	const SpecialPowerTemplate *sp = ( TheSpecialPowerStore != nullptr )
		? TheSpecialPowerStore->findSpecialPowerTemplateByID( (UnsignedInt)row.what ) : nullptr;
	what.translate( sp != nullptr ? sp->getName() : AsciiString( "(unknown power)" ) );
	return what;
}

static void refreshSpawnedTab( void )
{
	if( s_listSpawned == nullptr || TheGameLogic == nullptr || ThePlayerList == nullptr )
		return;
	if( !s_powerCatalogBuilt )
		buildPowerCatalog();		// for the powers' own names

	const Bool visible = debugSyncedCheatsRefusal() == nullptr || debugOthersRefusal() == nullptr;
	const GXCheatLedger &ledger = gxCheatLedger();

	std::vector<Int> alive( ledger.rows.size(), 0 );
	if( visible )
	{
		for( Object *obj = TheGameLogic->getFirstObject(); obj != nullptr; obj = obj->getNextObject() )
		{
			if( !gxLedgerCountable( obj->isEffectivelyDead(), obj->isDestroyed(),
						obj->isKindOf( KINDOF_PROJECTILE ) || obj->isKindOf( KINDOF_SMALL_MISSILE ) || obj->isKindOf( KINDOF_BALLISTIC_MISSILE ),
						obj->isKindOf( KINDOF_PARACHUTE ), obj->isKindOf( KINDOF_INERT ) ) )
				continue;
			for( size_t r = 0; r < ledger.rows.size(); ++r )
				if( gxLedgerRowHas( ledger.rows[r], (unsigned int)obj->getID(), (unsigned int)obj->getProducerID() ) )
				{
					++alive[r];
					break;
				}
		}
	}

	std::vector<UnicodeString> text;
	std::vector<Int> serial;
	if( !visible )
		text.push_back( UnicodeString( L"Hidden: only someone who may cheat in this match, a spectator or a replay sees this list." ) );
	else if( ledger.rows.empty() )
		text.push_back( UnicodeString( L"Nothing spawned or fired yet this match. The Spawn and Powers tabs fill this list." ) );
	for( size_t r = 0; visible && r < ledger.rows.size(); ++r )
	{
		const GXCheatLedgerRow &row = ledger.rows[ r ];
		const UnsignedInt secs = row.frame / LOGICFRAMES_PER_SECOND;
		Player *owner = ThePlayerList->getNthPlayer( row.owner );
		UnicodeString who = ( owner != nullptr ) ? owner->getPlayerDisplayName() : UnicodeString( L"?" );
		if( row.owner == 0 || who.isEmpty() )
			who = UnicodeString( L"Neutral" );
		UnicodeString line;
		line.format( L"%2u:%02u   %s   for %s   %d still there", secs / 60, secs % 60, debugLedgerWhat( row ).str(), who.str(), alive[r] );
		text.push_back( line );
		serial.push_back( row.serial );
	}

	if( s_buttonSpawnedRemoveMine )
		s_buttonSpawnedRemoveMine->winEnable( visible && debugSyncedCheatsRefusal() == nullptr && !ledger.rows.empty() );

	Bool same = text.size() == s_spawnedRowText.size();
	for( size_t i = 0; same && i < text.size(); ++i )
		same = text[i].compare( s_spawnedRowText[i] ) == 0;
	if( same )
		return;

	// Rebuild, keeping the picked row by its serial (rows above it may have dropped at the cap).
	Int keep = -1, keepSerial = -1;
	GadgetListBoxGetSelected( s_listSpawned, &keep );
	if( keep >= 0 && keep < (Int)s_spawnedRowSerial.size() )
		keepSerial = s_spawnedRowSerial[ keep ];
	GadgetListBoxReset( s_listSpawned );
	const CodeGuiTheme &theme = CodeGuiGetTheme();
	for( size_t i = 0; i < text.size(); ++i )
		GadgetListBoxAddEntryText( s_listSpawned, text[i], serial.empty() ? theme.textDisabled : theme.textNormal, -1 );
	s_spawnedRowText = text;
	s_spawnedRowSerial = serial;
	for( size_t i = 0; i < serial.size(); ++i )
		if( serial[i] == keepSerial )
			GadgetListBoxSetSelected( s_listSpawned, (Int)i );
}

/// serial > 0: that row's survivors; 0: every row you made.
static void removeSpawned( Int serial )
{
	if( const WideChar *refusal = debugSyncedCheatsRefusal() )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", refusal );
		debugSetLine( s_spawnedResult, msg );
		return;
	}
	const Player *local = ThePlayerList->getLocalPlayer();
	GameMessage *msg = TheMessageStream->appendMessage( GameMessage::MSG_GX_CHEAT_DELETE_OBJECTS );
	if( msg == nullptr || local == nullptr )
		return;
	msg->appendIntegerArgument( local->getPlayerIndex() );	// a label only in this mode
	msg->appendIntegerArgument( 0 );
	msg->appendIntegerArgument( 0 );
	msg->appendIntegerArgument( serial );
	if( s_spawnedResult )
		debugSetLine( s_spawnedResult, serial > 0
			? UnicodeString( L"Sent: remove what is left of that row. Gone in a few frames." )
			: UnicodeString( L"Sent: remove everything you spawned or fired. Gone in a few frames." ) );
}

//-------------------------------------------------------------------------------------------------
/** Force the LOCAL minimap on. Client-side, no message, cannot desync.
	* Without a Command Center localPlayerHasRadar() is false and the minimap draws black.
	* Not TheRadar->hide( idx, FALSE ): Radar::reset() keeps m_radarHidden, so it would stomp doRadarDisable(). */
//-------------------------------------------------------------------------------------------------
static void applyForceRadar( Bool on )
{
	if( TheRadar == nullptr || ThePlayerList == nullptr )
		return;

	Player *local = ThePlayerList->getLocalPlayer();
	if( local == nullptr )
		return;

	TheRadar->forceOn( local->getPlayerIndex(), on );
}

//-------------------------------------------------------------------------------------------------
static void toggleForceRadar( void )
{
	if( debugClientToolsAllowed() == FALSE )
	{
		setCheatResult( L"Refused: not in a live match." );
		return;
	}

	// A radar the player never built is an advantage over the other humans.
	const WideChar *hidden = debugOthersRefusal();
	if( hidden != nullptr )
	{
		UnicodeString msg;
		msg.format( L"Refused: %s.", hidden );
		setCheatResult( msg );
		return;
	}

	s_forceRadar = !s_forceRadar;
	applyForceRadar( s_forceRadar );

	if( TheRadar )
		TheRadar->refreshObjects();

	setCheatResult( s_forceRadar
		? UnicodeString( L"Radar forced on for you. Local only - nothing was sent." )
		: UnicodeString( L"Radar force released." ) );
}

//-------------------------------------------------------------------------------------------------
// LIVE READOUTS //////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
/** One walk of the object list, sixteen buckets.
	*
	* The Stats tab already walked every object in the world once
	* per 250ms tick and already called getControllingPlayer() and isKindOf(KINDOF_STRUCTURE) on each
	* one. Bucketing that same pass by player index feeds the Players tab and the cheat target readout
	* for free.
	*
	* The alternative - Player::countObjects - walks a player's whole object list PER CALL, and the
	* shipped observer panel needs four of them per player. Sixteen rows would be sixty-four full
	* walks per refresh for numbers this single pass already has. Do not reintroduce it. */
//-------------------------------------------------------------------------------------------------
struct DebugPlayerTally
{
	Int units    [ MAX_PLAYER_COUNT ];		///< alive, not a structure, not a projectile or inert prop
	Int buildings[ MAX_PLAYER_COUNT ];		///< alive, KINDOF_STRUCTURE
	Int totalObjects;
	Int deadObjects;
	Int localUnits;											///< the Stats tab's historical "Your units"
	Int localStructures;
	Int otherUnits;											///< the Stats tab's historical "Other players' units"
};
static DebugPlayerTally s_tally;

//-------------------------------------------------------------------------------------------------
static void refreshObjectTally( void )
{
	memset( &s_tally, 0, sizeof( s_tally ) );

	if( TheGameLogic == nullptr )
		return;

	// Same guard as the walk this replaces. It runs from the draw pass so it cannot land inside a
	// logic update, but a load or a clearGameData spans frames.
	const Bool objectListStable = TheGameLogic->isInGame() &&
																TheGameLogic->isLoadingMap()       == FALSE &&
																TheGameLogic->isLoadingSave()      == FALSE &&
																TheGameLogic->isClearingGameData() == FALSE;
	if( objectListStable == FALSE )
		return;

	const Player *local = ( ThePlayerList != nullptr ) ? ThePlayerList->getLocalPlayer() : nullptr;

	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		++s_tally.totalObjects;

		if( obj->isEffectivelyDead() )
		{
			++s_tally.deadObjects;
			continue;
		}

		const Bool isStructure = obj->isKindOf( KINDOF_STRUCTURE );

		// The three legacy Stats counters are reproduced exactly, including that an object with no controlling player lands in "other players' units".
		const Player *owner = obj->getControllingPlayer();
		if( local != nullptr && owner == local )
		{
			if( isStructure )
				++s_tally.localStructures;
			else
				++s_tally.localUnits;
		}
		else if( isStructure == FALSE )
		{
			++s_tally.otherUnits;
		}

		if( owner == nullptr )
			continue;

		const Int idx = owner->getPlayerIndex();
		if( idx < 0 || idx >= MAX_PLAYER_COUNT )
			continue;

		if( isStructure )
		{
			++s_tally.buildings[ idx ];
		}
		else if( obj->isKindOf( KINDOF_PROJECTILE ) == FALSE && obj->isKindOf( KINDOF_INERT ) == FALSE )
		{
			// Per-player "units" excludes shells in flight and scenery props, which is what someone
			// reading a roster means by the word. The Stats tab's counter above deliberately does not.
			++s_tally.units[ idx ];
		}
	}
}

//-------------------------------------------------------------------------------------------------
static void setStatLine( Int i, const WideChar *label, const UnicodeString &value, Color valueColor )
{
	if( i < 0 || i >= DBG_NUM_STAT_LINES )
		return;
	if( s_statLine[i] )
		GadgetStaticTextSetText( s_statLine[i], UnicodeString( label ) );
	if( s_statValue[i] )
	{
		GadgetStaticTextSetText( s_statValue[i], value );
		debugTextColor( s_statValue[i], valueColor );
	}
}

/// Measured render fps against the LOGIC rate, or a lower cap: white while it holds 90% of that, amber under 90%, red under
/// half. Only a falling number gets a colour. Not against a cap above the logic rate: a
/// frame below the logic rate is what slows the match, because the engine ticks at most once per rendered frame, while 70 fps
/// under a 144 cap only means a 60-120 Hz screen or a busy GPU - painting that red would make every 60 Hz display a warning.
static Color debugFpsColor( Real fps )
{
	Int target = (Int)LOGICFRAMES_PER_SECOND;
	if( TheFramePacer != nullptr && TheFramePacer->isActualFramesPerSecondLimitEnabled() )
	{
		const Int cap = TheFramePacer->getFramesPerSecondLimit();
		if( cap > 0 && cap < target )
			target = cap;
	}
	if( fps >= target * 0.9f )
		return CodeGuiGetTheme().textNormal;
	return ( fps >= target * 0.5f ) ? DBG_WARN : DBG_BAD;
}

//-------------------------------------------------------------------------------------------------
static void setPlayerCell( Int col, Int row, const UnicodeString &text )
{
	if( col < 0 || col >= DBG_PL_COLS || row < 0 || row >= DBG_PL_ROWS || s_plCell[col][row] == nullptr
			|| GadgetStaticTextGetText( s_plCell[col][row] ).compare( text ) == 0 )
		return;
	GadgetStaticTextSetText( s_plCell[col][row], text );
	s_plColDirty[ col ] = TRUE;
}

/// A cell one row tall shows only the first line of a wrapped text - at 800x600 "Observer" for "Observer (you)", TYPE "huma",
/// CASH without its "(+N/m)" (FOLLOWUP_0982-debug-ui-800x600 item 4). A column whose text changed takes, from the table's
/// own face down, the face its widest shown cell needs to stay on one line - one face per column, as the loading screen
/// does - with the row's text re-centred in that face's height.
static void debugPlayersFitColumns( void )
{
	if( TheWindowManager == nullptr || s_plPointSize <= 0 )
		return;
	for( Int c = 0; c < DBG_PL_COLS; ++c )
	{
		if( !s_plColDirty[ c ] )
			continue;
		s_plColDirty[ c ] = FALSE;
		GameFont *face = nullptr;
		for( Int r = 0; r < s_plRowsShown && r < DBG_PL_ROWS; ++r )
		{
			GameWindow *cell = s_plCell[c][r];
			if( cell == nullptr || GadgetStaticTextGetText( cell ).isEmpty() )
				continue;
			Int w = 0, h = 0;
			cell->winGetSize( &w, &h );
			CodeGuiFitTextWidth( cell, w - 11, s_plPointSize );
			GameFont *f = cell->winGetFont();
			if( f != nullptr && ( face == nullptr || f->pointSize < face->pointSize ) )
				face = f;
		}
		if( face == nullptr )
			continue;
		const Int margin = CodeGuiAtLeast( ( s_plStep - TheWindowManager->winFontHeight( face ) ) / 2, 0 );
		for( Int r = 0; r < DBG_PL_ROWS; ++r )
		{
			if( s_plCell[c][r] == nullptr )
				continue;
			if( s_plCell[c][r]->winGetFont() != face )
				s_plCell[c][r]->winSetFont( face );
			( (TextData *)s_plCell[c][r]->winGetUserData() )->topMargin = margin;
		}
	}
}

//-------------------------------------------------------------------------------------------------
/// How many rows the Players tab lists: every player but the neutral one and unused slots. 0 before a match.
static Int countListedPlayers( void )
{
	if( ThePlayerList == nullptr )
		return 0;
	Player *neutral = ThePlayerList->getNeutralPlayer();
	const Int count = ThePlayerList->getPlayerCount();
	Int total = 0;
	for( Int i = 0; i < count; ++i )
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		if( p != nullptr && p != neutral && p->getPlayerTemplate() != nullptr )
			++total;
	}
	return total;
}

//-------------------------------------------------------------------------------------------------
/** The live player panel. Client-only, writes nothing; shows nothing unless debugOthersRefusal() allows it.
	* Every accessor is an O(1) member read. Never use Player::getCurrentEnemy() (writes AI state, diverges targeting),
	* ScoreKeeper::calculateScore() (dirties save state) or okToPlayRadarEdgeSound (queues audio; use hasRadar()). */
//-------------------------------------------------------------------------------------------------
static void refreshPlayersTab( void )
{
	const WideChar *hidden = debugOthersRefusal();
	if( s_plRefusal != nullptr )
	{
		s_plRefusal->winHide( hidden == nullptr );
		if( hidden != nullptr )
		{
			UnicodeString msg;
			msg.format( L"Hidden: %s.", hidden );
			GadgetStaticTextSetText( s_plRefusal, msg );
		}
	}

	if( ThePlayerList == nullptr || hidden != nullptr )
	{
		for( Int r = 0; r < s_plRowsShown; ++r )
			for( Int c = 0; c < DBG_PL_COLS; ++c )
				setPlayerCell( c, r, UnicodeString::TheEmptyString );
		s_plRowsShown = 0;
		s_plTop = 0;
		if( s_plRange != nullptr )
			GadgetStaticTextSetText( s_plRange, UnicodeString::TheEmptyString );
		if( s_buttonPlUp != nullptr )
			s_buttonPlUp->winHide( TRUE );
		if( s_buttonPlDown != nullptr )
			s_buttonPlDown->winHide( TRUE );
		debugPlayersNoteFit( FALSE );
		return;
	}

	// Player*, not const Player*: getPlayerDisplayName() is non-const and has no const overload.
	Player *local   = ThePlayerList->getLocalPlayer();
	Player *neutral = ThePlayerList->getNeutralPlayer();
	const Int count = ThePlayerList->getPlayerCount();

	UnicodeString text;
	Int row = 0;

	// How many rows are there to show, so the scroll position can be clamped before anything is written.
	const Int total = countListedPlayers();
	if( s_plTop > total - s_plVisible )
		s_plTop = total - s_plVisible;
	if( s_plTop < 0 )
		s_plTop = 0;

	Int seen = 0;
	for( Int i = 0; i < count && row < s_plVisible; ++i )
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		if( p == nullptr || p == neutral )
			continue;

		const PlayerTemplate *pt = p->getPlayerTemplate();
		if( pt == nullptr )
			continue;											// unused slot

		if( seen++ < s_plTop )
			continue;											// scrolled past

		const Int idx = p->getPlayerIndex();

		// What the row IS decides its colours (see the palette note at the top): out of the
		// game (observer or defeated) greys the whole row, your own row gets the gold band, and only the cells that carry a state
		// are coloured - relation, a power deficit, a human among AIs. Everything else stays the theme's white.
		const Color plain			= CodeGuiGetTheme().textNormal;
		const Bool observer		= p->isPlayerObserver();
		const Bool out				= observer || !p->isPlayerActive();
		s_plRowKind[ row ]		= (UnsignedByte)( p == local ? DBG_ROW_SELF : ( out ? DBG_ROW_OUT : DBG_ROW_OTHER ) );
		const Color body			= out ? DBG_MUTED : plain;

		text = p->getPlayerDisplayName();
		if( text.isEmpty() )
			text.translate( p->getPlayerName() );
		if( p == local )
			text.concat( L"  (you)" );
		setPlayerCell( 0, row, text );

		// The player's own colour, so a row is identifiable at a glance the same way the minimap is - unless they are out of
		// the game, when the whole row greys.
		debugTextColor( s_plCell[0][row], out ? DBG_MUTED : debugRowColor( p ) );

		setPlayerCell( 1, row, pt->getDisplayName() );
		debugTextColor( s_plCell[1][row], body );

		if( p->getPlayerType() == PLAYER_HUMAN )
			text = UnicodeString( L"human" );
		else
			text.format( L"AI %s", p->isSkirmishAIPlayer() ? L"skm" : L"scr" );
		setPlayerCell( 2, row, text );
		debugTextColor( s_plCell[2][row], p->getPlayerType() == PLAYER_HUMAN ? body : DBG_MUTED );	// the humans stand out

		const Money *money = p->getMoney();
		text.format( L"%u  (+%u/m)", money ? money->countMoney() : 0,
								 money ? money->getCashPerMinute() : 0 );
		setPlayerCell( 3, row, text );
		debugTextColor( s_plCell[3][row], body );

		const Energy *energy = p->getEnergy();
		const Int prod = energy ? energy->getProduction()  : 0;
		const Int cons = energy ? energy->getConsumption() : 0;
		text.format( L"%d/%d %+d", prod, cons, prod - cons );
		setPlayerCell( 4, row, text );
		// Red only for a deficit (low power slows production and switches defences off); no grid at all is muted.
		debugTextColor( s_plCell[4][row], ( !out && prod < cons ) ? DBG_BAD : ( ( out || ( prod == 0 && cons == 0 ) ) ? DBG_MUTED : plain ) );

		text.format( L"%d", s_tally.units[ idx ] );
		setPlayerCell( 5, row, text );
		debugTextColor( s_plCell[5][row], ( out || s_tally.units[ idx ] == 0 ) ? DBG_MUTED : plain );
		text.format( L"%d", s_tally.buildings[ idx ] );
		setPlayerCell( 6, row, text );
		debugTextColor( s_plCell[6][row], ( out || s_tally.buildings[ idx ] == 0 ) ? DBG_MUTED : plain );

		// STATE names the exception, not the rule: "alive" sat on every row and buried the one that said DEAD.
		const WideChar *rel = L"neutral";
		Color relColor = DBG_MUTED;
		if( p == local )
		{
			rel = L"you";
			relColor = CodeGuiGetTheme().accent;
		}
		else if( local != nullptr && local->getRelationship( p->getDefaultTeam() ) == ALLIES )
		{
			rel = L"ally";
			relColor = DBG_GOOD;
		}
		else if( local != nullptr && local->getRelationship( p->getDefaultTeam() ) == ENEMIES )
		{
			rel = L"enemy";
			relColor = DBG_ENEMY;
		}

		if( observer )
			text = UnicodeString( L"observer" );
		else
			text.format( L"%s%s%s", out ? L"DEAD " : L"", rel, p->hasRadar() ? L"  R" : L"" );
		setPlayerCell( 7, row, text );
		debugTextColor( s_plCell[7][row], observer ? DBG_MUTED : ( out ? DBG_BAD : relColor ) );

		++row;
	}

	// Only clear what was actually written last time. Blanking sixteen rows of eight labels every
	// tick would re-lay out 128 DisplayStrings four times a second for no reason.
	for( Int blank = row; blank < s_plRowsShown; ++blank )
		for( Int c = 0; c < DBG_PL_COLS; ++c )
			setPlayerCell( c, blank, UnicodeString::TheEmptyString );

	s_plRowsShown = row;
	debugPlayersFitColumns();

	// "1-16 of 33" and the arrows, only while there is something to scroll to.
	const Bool scrolls = ( total > s_plVisible );
	debugPlayersNoteFit( scrolls );		// the footer note gives them their room only then
	if( s_plRange != nullptr )
	{
		if( scrolls )
			text.format( L"%d-%d of %d", s_plTop + 1, s_plTop + row, total );
		else
			text = UnicodeString::TheEmptyString;
		GadgetStaticTextSetText( s_plRange, text );
	}
	if( s_buttonPlUp != nullptr )
		s_buttonPlUp->winHide( !scrolls );
	if( s_buttonPlDown != nullptr )
		s_buttonPlDown->winHide( !scrolls );
}

/// Scroll the Players tab by `by` rows; the next refresh clamps it and redraws.
static void scrollPlayersTab( Int by )
{
	s_plTop += by;
	if( s_plTop < 0 )
		s_plTop = 0;
	refreshPlayersTab();
}

//-------------------------------------------------------------------------------------------------
/** One line describing whoever the cheat buttons are currently aimed at. */
//-------------------------------------------------------------------------------------------------
static void refreshCheatTargetInfo( void )
{
	const Int target = selectedCheatTarget();
	Player *p = debugTargetPlayer( target );
	debugTargetBig( s_cheatTargetBig, p, L"No target - pick a player in the list above" );
	if( s_cheatTargetInfo == nullptr )
		return;

	if( p == nullptr )
	{
		debugSetLine( s_cheatTargetInfo, UnicodeString( L"Every order below needs a target." ) );
		debugTextColor( s_cheatTargetInfo, DBG_MUTED );
		return;
	}

	const Money  *money  = p->getMoney();
	const Energy *energy = p->getEnergy();
	const Int     tally  = ( target < MAX_PLAYER_COUNT ) ? target : 0;

	// Another player's cash, power and counts only where debugOthersRefusal() allows.
	UnicodeString state;
	if( debugMayShowPlayer( p ) )
		state.format( L"$%u   power %d/%d   %d units, %d buildings",
									money ? money->countMoney() : 0,
									energy ? energy->getProduction() : 0,
									energy ? energy->getConsumption() : 0,
									s_tally.units[ tally ], s_tally.buildings[ tally ] );
	else
		state = UnicodeString( L"(cash, power and counts hidden in this match)" );

	UnicodeString text;
	const WideChar *inactive = cheatTargetInactiveWord( p );
	text.format( L"%s   %s%s",
							 state.str(),
							 inactive == nullptr ? L"alive" : ( p->isPlayerObserver() ? L"OBSERVER" : L"DEAD" ),
							 inactive == nullptr ? L"" : ( p->isPlayerObserver() ? L" - only Reveal / Re-shroud apply (observers cannot own units)"
								 : L" - only Reveal / Re-shroud and Spawn (as civilians) apply" ) );

	debugSetLine( s_cheatTargetInfo, text );
	debugTextColor( s_cheatTargetInfo, inactive == nullptr ? CodeGuiGetTheme().textNormal : DBG_WARN );
}

//-------------------------------------------------------------------------------------------------
/** The Spawn pane's copy of "who is this aimed at".
	*
	* Reads the SAME selection the Cheats pane owns - selectedCheatTarget() - rather than adding a
	* second target list. The Cheats pane's listbox is hidden while this pane is up, not destroyed, so
	* the selection is live; what the pane cannot do is show it, hence this line and the pointer back
	* to where it is changed. Two target lists on one screen would be a guaranteed source of "I set it
	* to player 3 and it hit player 2". */
//-------------------------------------------------------------------------------------------------
static void refreshSpawnTarget( void )
{
	// This pane has no equivalent of the Cheats pane's status line, so it carries the "why is
	// everything greyed" answer here rather than leaving four dead buttons unexplained. Asked before
	// the target, because a replay has a perfectly good target and still refuses every order.
	const Int target = selectedCheatTarget();
	Player *p = debugTargetPlayer( target );
	debugTargetPickersSync();		// before any return: a refused match still shows who is picked
	// The fallback target (no row picked: you) when you are defeated or observing is NOT a target the order handler will
	// accept (beginCheatOrder wants an explicit pick then), so say "no target" rather than promise civilians (-B).
	{
		Int picked = -1;
		if( s_listCheatTarget != nullptr )
			GadgetListBoxGetSelected( s_listCheatTarget, &picked );
		if( picked < 0 && p != nullptr && ( !p->isPlayerActive() || p->isPlayerObserver() ) )
			p = nullptr;
	}
	const WideChar *spawnRefusal = debugSyncedCheatsRefusal();
	if( spawnRefusal != nullptr )
	{
		debugTargetBig( s_spawnTargetBig, p, L"Spawn is disabled" );
		UnicodeString msg;
		msg.format( L"Disabled (%s). Spawn and Delete stay greyed.", spawnRefusal );
		debugSetLine( s_spawnTargetInfo, msg );
		debugTextColor( s_spawnTargetInfo, DBG_WARN );
		return;
	}

	debugTargetBig( s_spawnTargetBig, p, L"No target - pick a player on the right" );
	if( s_spawnTargetInfo == nullptr )
		return;

	if( p == nullptr )
	{
		debugSetLine( s_spawnTargetInfo, UnicodeString( L"Spawn needs a target: the drop-down here, or the Cheats tab's list." ) );
		debugTextColor( s_spawnTargetInfo, DBG_WARN );
		return;
	}

	const Int tally = ( target < MAX_PLAYER_COUNT ) ? target : 0;

	UnicodeString text;
	const WideChar *inactive = cheatTargetInactiveWord( p );
	// Spawn stays live and makes civilians - the Neutral player's, vehicles unmanned -
	// when the target is DEFEATED (GameLogic::gxSpawnGoesNeutral); an OBSERVER target is refused. Both
	// said here, before the click. Delete still refuses either. GeneralsX: Whether YOU are observing or defeated no
	// longer matters: the target owns what you spawn.
	if( p->isPlayerObserver() )
		text = UnicodeString( L"Observing - observers cannot own units, so Spawn is refused. Pick a player instead." );
	else if( inactive != nullptr )
		text = UnicodeString( L"Defeated - what you spawn will be civilians (Neutral); Delete stays greyed." );
	else if( debugMayShowPlayer( p ) )
		text.format( L"Owns %d units, %d buildings. Pick a template, set how many and how veteran, then Spawn or Delete.",
								 s_tally.units[ tally ], s_tally.buildings[ tally ] );
	else		// debugOthersRefusal()
		text = UnicodeString( L"Counts hidden in this match. Pick a template, set how many and how veteran, then Spawn or Delete." );

	debugSetLine( s_spawnTargetInfo, text );
	debugTextColor( s_spawnTargetInfo, inactive == nullptr ? CodeGuiGetTheme().textNormal : DBG_WARN );
}

//-------------------------------------------------------------------------------------------------
/** Frame pacing readout.
	*
	* The two values are not independent and the failure mode of treating them as if they were is
	* silent. GameEngine::canUpdateRegularGameLogic() ticks the simulation once per RENDERED frame
	* whenever the logic time scale is off - or is sitting at or above the render cap, which is the
	* same thing as far as that test is concerned - so raising the render cap on its own does not
	* make the game smoother, it makes it run at renderFps/30 times normal speed. Hence the third
	* line: the fps pair is diagnostic, the resulting game speed is the answer. */
//-------------------------------------------------------------------------------------------------
static void refreshFpsReadout( void )
{
	if( TheFramePacer == nullptr )
		return;

	const Int  maxRenderFps		= TheFramePacer->getFramesPerSecondLimit();
	const Int  logicFps				= TheFramePacer->getLogicTimeScaleFps();
	const Bool logicEnabled		= TheFramePacer->isLogicTimeScaleEnabled();
	const Bool renderUncapped	= ( maxRenderFps >= (Int)RenderFpsPreset::UncappedFpsValue );

	// Exactly the test canUpdateRegularGameLogic() makes. "Enabled" alone is not enough: a scale at
	// or above the render cap can never gate anything, so the time accumulator is skipped entirely
	// and the logic falls back to one tick per rendered frame.
	const Bool logicFollowsRender = ( logicEnabled == FALSE || logicFps >= maxRenderFps );

	UnicodeString text;

	if( s_fpsRenderValue )
	{
		if( renderUncapped )
			text = UnicodeString( L"Uncapped" );
		else if( TheFramePacer->isActualFramesPerSecondLimitEnabled() == FALSE )
			text.format( L"%d   (limiter off, running uncapped)", maxRenderFps );
		else
			text.format( L"%d", maxRenderFps );

		GadgetStaticTextSetText( s_fpsRenderValue, text );
	}

	if( s_fpsLogicValue )
	{
		// Ignore*: this line reports the configured scale, so it must not read 0.00 just because a
		// cutscene has time frozen or the network is stalling. Those two are the Game speed line's
		// business, and answering them in both places at once is what makes a readout unreadable.
		const Real ratio = TheFramePacer->getActualLogicTimeScaleRatio(
			FramePacer::IgnoreFrozenTime | FramePacer::IgnoreHaltedGame );

		if( TheNetwork != nullptr )
			text.format( L"fixed by the network match   ratio %.2f", ratio );
		else if( logicFollowsRender )
			text.format( L"off - follows render   (stored %d)", logicFps );
		else
			text.format( L"%d   ratio %.2f", logicFps, ratio );

		GadgetStaticTextSetText( s_fpsLogicValue, text );
	}

	if( s_fpsSpeedValue )
	{
		// The answer line: gold while fast forward runs on purpose, amber when the match is off normal speed by itself.
		Color speedColor = CodeGuiGetTheme().textNormal;
		if( TheFramePacer->isFastForwardActive() )
		{
			text.format( L"fast forward: logic paced at %d Hz", TheFramePacer->getFastForwardTickFps() );
			speedColor = CodeGuiGetTheme().accent;
		}
		else if( TheNetwork != nullptr )
		{
			text = UnicodeString( L"paced by the network host" );
		}
		else if( TheFramePacer->isTimeFrozen() || TheFramePacer->isGameHalted() )
		{
			text = UnicodeString( L"0.00x - time is frozen" );
			speedColor = DBG_WARN;
		}
		else
		{
			// One logic tick always advances a fixed 1/30s of simulated time. What changes is how
			// often a tick is allowed, so the speed multiple is simply tick rate over the base rate.
			const Real tickFps = logicFollowsRender ? TheFramePacer->getUpdateFps() : (Real)logicFps;
			const Real speed = tickFps / LOGICFRAMES_PER_SECONDS_REAL;
			text.format( L"%.2fx normal   (logic ticks at %.0f Hz, base is %d)",
									 speed, tickFps, (Int)LOGICFRAMES_PER_SECOND );
			if( speed > 1.05f || speed < 0.95f )
				speedColor = DBG_WARN;
		}

		GadgetStaticTextSetText( s_fpsSpeedValue, text );
		debugTextColor( s_fpsSpeedValue, speedColor );
	}

	if( s_ffValue )
	{
		const WideChar *refusal = gxFastForwardRefusal();
		const Int speed = TheFramePacer->getFastForward();
		if( refusal != nullptr )
		{
			text = UnicodeString( L"off - " );
			text.concat( refusal );
		}
		else if( speed <= 1 )
			text = UnicodeString( L"1x" );
		else if( TheFramePacer->getFastForwardAchieved() > 0.0f )
			text.format( L"%dx   achieved %.1fx", speed, (double)TheFramePacer->getFastForwardAchieved() );
		else
			text.format( L"%dx", speed );
		GadgetStaticTextSetText( s_ffValue, text );
		debugTextColor( s_ffValue, refusal != nullptr ? DBG_MUTED
																	: ( speed > 1 ? CodeGuiGetTheme().accent : CodeGuiGetTheme().textNormal ) );
		if( s_buttonFastForwardDown )	s_buttonFastForwardDown->winEnable( refusal == nullptr );
		if( s_buttonFastForwardUp )		s_buttonFastForwardUp->winEnable( refusal == nullptr );
	}

	if( s_fpsNote )
	{
		const Bool runningFast = ( TheNetwork == nullptr && logicFollowsRender && maxRenderFps > (Int)LOGICFRAMES_PER_SECOND );
		debugTextColor( s_fpsNote, runningFast ? DBG_WARN : DBG_MUTED );
		if( TheNetwork != nullptr )
			text = UnicodeString( L"Logic time scale is refused in a network match: both peers must step the same way." );
		else if( logicFollowsRender && maxRenderFps > (Int)LOGICFRAMES_PER_SECOND )
			text = UnicodeString( L"The match is running fast. Step the logic time scale below the render cap." );
		else if( logicFollowsRender )
			text = UnicodeString( L"Logic time scale is off, so the simulation runs at render speed." );
		else
			text = UnicodeString( L"Logic time scale paces the simulation; the render cap only buys smoothness." );

		debugSetLine( s_fpsNote, text );
	}
}

//-------------------------------------------------------------------------------------------------
void DebugMenuUpdate( void )
{
	if( s_layout == nullptr || s_root == nullptr )
		return;

	// Four refreshes a second. Walking every object in the world once per rendered frame would be a
	// measurable cost in exactly the situation the readout exists to diagnose.
	const UnsignedInt now = timeGetTime();
	if( s_lastRefreshMs != 0 && ( now - s_lastRefreshMs ) < 250 )
		return;
	s_lastRefreshMs = now;

	// Cheats can become legal or illegal without the screen closing (start a skirmish with the
	// overlay up), so the gate is re-evaluated here rather than once at build time.
	const WideChar *refusal = debugSyncedCheatsRefusal();
	const Bool cheats = ( refusal == nullptr );
	const Bool client = debugClientToolsAllowed();
	const Bool others = ( debugOthersRefusal() == nullptr );	// Force radar + the readouts below

	// Say why the row is dead before it is clicked. A guest in a
	// LAN game sees seven greyed buttons and no reason; the result line is otherwise only written on
	// a click, which a disabled button never delivers. Only written while refusing, so it does not
	// stomp the outcome text of a cheat that just went through.
	if( refusal != nullptr && s_cheatResult != nullptr )
	{
		UnicodeString msg;
		msg.format( L"Disabled: %s.", refusal );
		debugSetLine( s_cheatResult, msg );		// one line at 800x600 too
		debugTextColor( s_cheatResult, DBG_WARN );
	}

	// Grey what beginCheatOrder() would refuse for a defeated or
	// observing target, so the row says so before it is clicked. No target: left to beginCheatOrder.
	const Int cheatTarget = selectedCheatTarget();
	const Player *targetPlayer = ( cheatTarget > 0 && ThePlayerList != nullptr ) ? ThePlayerList->getNthPlayer( cheatTarget ) : nullptr;
	// The reason is shown on the two target lines (refreshCheatTargetInfo / refreshSpawnTarget), NOT on
	// the result line: this runs every 250 ms and would overwrite a Reveal's "Sent:".
	const Bool orders = cheats && cheatTargetInactiveWord( targetPlayer ) == nullptr;

	if( s_buttonGiveCash )		s_buttonGiveCash->winEnable( orders );
	if( s_buttonSetCash )			s_buttonSetCash->winEnable( orders );
	if( s_buttonReveal )			s_buttonReveal->winEnable( cheats );
	if( s_buttonUnreveal )		s_buttonUnreveal->winEnable( cheats );
	if( s_buttonRevealStealth )	s_buttonRevealStealth->winEnable( orders );
	if( s_buttonHideStealth )	s_buttonHideStealth->winEnable( orders );
	if( s_buttonKillPlayer )	s_buttonKillPlayer->winEnable( orders );
	if( s_buttonKillUnits )		s_buttonKillUnits->winEnable( orders );
	if( s_buttonKillAll )			s_buttonKillAll->winEnable( orders );
	if( s_buttonSpawn )				s_buttonSpawn->winEnable( cheats );	// a target out of the game gets civilians
	if( s_buttonForceRadar )	s_buttonForceRadar->winEnable( client && others );

	// The Spawn pane's three Delete buttons ride the same gate as the orders above (Spawn is set above, on `cheats`).
	// The steppers, the scope toggle and the picker are pure client state and stay live, so the pane
	// can be set up before a match starts and fired the moment one does.
	if( s_buttonSpawnDelete )			s_buttonSpawnDelete->winEnable( orders );
	if( s_buttonSpawnDeleteType )	s_buttonSpawnDeleteType->winEnable( orders );
	if( s_buttonSpawnDeleteAll )	s_buttonSpawnDeleteAll->winEnable( orders );

	if( s_cheatStatus )
	{
		debugSetLine( s_cheatStatus, cheats
			? UnicodeString( L"Cheats are sent as network orders: they apply on EVERY peer, a few frames late." )
			: UnicodeString( L"Disabled: no live match, or this is a replay (an injected order would diverge from the file)." ) );
		debugTextColor( s_cheatStatus, cheats ? DBG_MUTED : DBG_WARN );
	}

	// Radar::newMap calls reset(), which clears m_radarForceOn, so the force dies on every map
	// transition. Re-assert it rather than making the user notice and press the button again. Only
	// ever asserted, never cleared: pushing FALSE every tick would stomp the forceOn that
	// VictoryConditions sets for a locally defeated player.
	//
	// ...and never into a match debugOthersRefusal() refuses: a force switched on in
	// a skirmish used to come back in the next online match while this screen was up. There the flag is dropped instead
	// (the button then reads "Force radar" again). No forceOn( FALSE ): the match's own Radar::newMap -> reset() clears any
	// force taken before it (prepareNewGame sets the LAN / internet mode first, so this already refuses by then), and FALSE
	// would stomp a map script's own forceOn.
	if( others == FALSE )
		s_forceRadar = FALSE;
	else if( s_forceRadar )
		applyForceRadar( TRUE );

	if( s_buttonForceRadar && s_forceRadarShown != (Int)s_forceRadar )
	{
		GadgetButtonSetText( s_buttonForceRadar, s_forceRadar
			? UnicodeString( L"Radar: forced" )
			: UnicodeString( L"Force radar" ) );
		s_forceRadarShown = (Int)s_forceRadar;
	}

	if( s_buttonSaveHere )
	{
		const Bool canSave = ( TheGameLogic != nullptr && TheGameLogic->isInGame() &&
													 TheGameLogic->isInShellGame() == FALSE &&
													 TheGameLogic->isInReplayGame() == FALSE );
		s_buttonSaveHere->winEnable( canSave );
	}

	// changeLogicTimeScale() returns false without doing anything while TheNetwork is up, and joining
	// or leaving a match does not close this screen. A button that silently does nothing reads as a
	// broken button, so it is greyed for as long as the refusal stands. The render cap is untouched
	// by that rule - it is purely local presentation - so it stays live.
	const Bool logicScaleAllowed = ( TheNetwork == nullptr );
	if( s_buttonLogicFpsDown )	s_buttonLogicFpsDown->winEnable( logicScaleAllowed );
	if( s_buttonLogicFpsUp )		s_buttonLogicFpsUp->winEnable( logicScaleAllowed );

	// GeneralsX: the Powers tab greys by the picked player, read off the Cheats pane's list (refreshed like the Spawn pane's).
	if( s_activeTab == DBG_TAB_POWERS )
	{
		if( cheatRosterChanged() )
			refreshCheatTargets();
		refreshPowersTab();
		return;
	}
	if( s_activeTab == DBG_TAB_SPAWNED )
	{
		refreshSpawnedTab();
		return;
	}

	// The object walk is shared by four panes, so it happens once and only for a pane that wants it.
	if( s_activeTab != DBG_TAB_STATS && s_activeTab != DBG_TAB_PLAYERS &&
			s_activeTab != DBG_TAB_CHEATS && s_activeTab != DBG_TAB_SPAWN )
		return;

	refreshObjectTally();

	if( s_activeTab == DBG_TAB_CHEATS || s_activeTab == DBG_TAB_SPAWN )
	{
		// The roster only changes at newGame, but this screen outlives a match, so notice when it does.
		// Rebuilding unconditionally would clear the selection four times a second.
		//
		// Done for the Spawn pane too even though its listbox is not the one being rebuilt: the target
		// is READ off the Cheats pane's list, so a roster that changed while the user sat on Spawn
		// would leave the parallel index vector naming players that no longer exist.
		if( cheatRosterChanged() )
			refreshCheatTargets();

		if( s_activeTab == DBG_TAB_SPAWN )
			refreshSpawnTarget();
		else
			refreshCheatTargetInfo();
		return;
	}

	if( s_activeTab == DBG_TAB_PLAYERS )
	{
		refreshPlayersTab();
		return;
	}

	refreshFpsReadout();

	UnicodeString line;
	Int n = 0;
	const Color plain = CodeGuiGetTheme().textNormal;

	const Real fps = TheDisplay ? TheDisplay->getAverageFPS() : 0.0f;
	line.format( L"%.1f", fps );
	setStatLine( n++, L"Render FPS", line, debugFpsColor( fps ) );

	line.format( L"%d x %d", CodeGuiScreenW(), CodeGuiScreenH() );
	setStatLine( n++, L"Display", line, plain );

	if( TheGameLogic == nullptr )
	{
		for( ; n < DBG_NUM_STAT_LINES; ++n )
			setStatLine( n, L"", UnicodeString::TheEmptyString, plain );
		return;
	}

	line.format( L"%S", toString( TheGameLogic->getGameMode() ) );
	setStatLine( n++, L"Game mode", line, plain );

	line.format( L"%u", TheGameLogic->getFrame() );
	setStatLine( n++, L"Logic frame", line, plain );

	// refreshObjectTally() above did the walk these four lines used to do inline, and reproduces all
	// four counters exactly - including the quirk that an object with no controlling player is
	// counted under "other players' units".
	// The world total less your own is the other players' army, so both totals ride
	// debugOthersRefusal() like the Players tab does; your own two lines stay.
	if( others )
		line.format( L"%d  (%d effectively dead)", s_tally.totalObjects, s_tally.deadObjects );
	else
		line = UnicodeString( L"hidden in this match" );
	setStatLine( n++, L"Objects in world", line, others ? plain : DBG_MUTED );
	line.format( L"%d", s_tally.localUnits );
	setStatLine( n++, L"Your units", line, plain );
	line.format( L"%d", s_tally.localStructures );
	setStatLine( n++, L"Your structures", line, plain );
	if( others )
		line.format( L"%d", s_tally.otherUnits );
	else
		line = UnicodeString( L"hidden in this match" );
	setStatLine( n++, L"Other players' units", line, others ? plain : DBG_MUTED );

	line.format( L"%d", ( ThePlayerList != nullptr ) ? ThePlayerList->getPlayerCount() : 0 );
	setStatLine( n++, L"Players", line, plain );

	for( ; n < DBG_NUM_STAT_LINES; ++n )
		setStatLine( n, L"", UnicodeString::TheEmptyString, plain );
}

//-------------------------------------------------------------------------------------------------
// The active tab's text field, or nullptr for a tab without one. A field that is hidden or disabled is not offered:
// winSetFocus would bounce off it every frame.
static GameWindow *debugMenuKeyboardHome( void )
{
	GameWindow *home = nullptr;
	switch( s_activeTab )
	{
		case DBG_TAB_SPAWN:		home = s_spawnSearch.getEntry(); break;
		case DBG_TAB_CHEATS:	home = s_entryCashAmount; break;
		case DBG_TAB_CONFIG:	home = s_entryPrefValue; break;
		case DBG_TAB_SAVES:		home = s_entrySaveDesc; break;
		default: break;
	}
	if( home == nullptr || home->winIsHidden() || !home->winGetEnabled() )
		return nullptr;
	return home;
}

//-------------------------------------------------------------------------------------------------
/** Root draw func.
	*
	* The overlay is off the shell stack on purpose, so nothing in Shell::update ticks it. drawWindow
	* paints a window before its children, so refreshing the labels from here lands in the same frame
	* they are drawn, and the original default draw is chained rather than replaced. */
//-------------------------------------------------------------------------------------------------
/** What colour alone cannot do: a gold bar under the active tab, a hairline under each
	* heading, and on the Players tab the row bands - a faint zebra so a row can be followed across eight columns, the gold band
	* and edge bar on your own row, and a brighter band under the pointer. Painted from the root's draw, which runs after the
	* panel fill and before every child, so all of it sits under the text. A few fill rects per frame and no state: instant on
	* every change, as a tool opened many times a day should be. */
static void debugMenuDrawDecor( void )
{
	if( TheWindowManager == nullptr || s_activeTab < 0 || s_activeTab >= DBG_TAB_COUNT )
		return;
	const CodeGuiTheme &theme = CodeGuiGetTheme();
	Int x = 0, y = 0, w = 0, h = 0;

	GameWindow *tab = s_tabButton[ s_activeTab ];
	if( tab != nullptr )
	{
		tab->winGetScreenPosition( &x, &y );
		tab->winGetSize( &w, &h );
		const Int bar = CodeGuiAtLeast( CodeGuiScaleY( 2 ), 2 );
		TheWindowManager->winFillRect( theme.accent, 1.0f, x, y + h + 1, x + w, y + h + 1 + bar );
	}

	for( Int i = 0; i < s_ruleCount; ++i )
	{
		if( s_rule[i].tab != s_activeTab || s_rule[i].win == nullptr )
			continue;
		s_rule[i].win->winGetScreenPosition( &x, &y );
		s_rule[i].win->winGetSize( &w, &h );
		TheWindowManager->winFillRect( DBG_RULE, 1.0f, x, y + h, x + w, y + h + 1 );
	}

	if( s_activeTab != DBG_TAB_PLAYERS || s_plCell[0][0] == nullptr || s_plStep <= 0 )
		return;

	s_plCell[0][0]->winGetScreenPosition( &x, &y );
	const Int left	= x - CodeGuiScaleX( 4 );
	const Int right	= x + s_plTableW + CodeGuiScaleX( 2 );
	TheWindowManager->winFillRect( DBG_RULE, 1.0f, left, y - 1, right, y );		// under the header

	// The hovered row. Not on iOS: a touch leaves the pointer where it lifted, which would pin a band to the last tap.
	Int hover = -1;
#if !( defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE )
	if( TheMouse != nullptr )
	{
		const ICoord2D &m = TheMouse->getMouseStatus()->pos;
		if( m.x >= left && m.x < right && m.y >= y && m.y < y + s_plRowsShown * s_plStep )
			hover = ( m.y - y ) / s_plStep;
	}
#endif

	for( Int r = 0; r < s_plRowsShown && r < DBG_PL_ROWS; ++r )
	{
		const Int top = y + r * s_plStep;
		if( s_plRowKind[r] == DBG_ROW_SELF )
		{
			TheWindowManager->winFillRect( DBG_SELF_BAND, 1.0f, left, top, right, top + s_plStep );
			TheWindowManager->winFillRect( theme.accent, 1.0f, left - CodeGuiAtLeast( CodeGuiScaleX( 2 ), 3 ), top, left, top + s_plStep );
		}
		else if( ( r & 1 ) != 0 )
		{
			TheWindowManager->winFillRect( DBG_ZEBRA, 1.0f, left, top, right, top + s_plStep );
		}
		if( r == hover )
			TheWindowManager->winFillRect( DBG_HOVER, 1.0f, left, top, right, top + s_plStep );
	}
}

static void debugMenuRootDraw( GameWindow *window, WinInstanceData *instData )
{
	if( s_rootDraw )
		s_rootDraw( window, instData );

	debugMenuDrawDecor();

	// The overlay keeps the keyboard while drawn: switchToContext drops focus on its root, which would send
	// Escape and hotkeys to the game. Focus that went somewhere real (chat, message box) is left alone.
	// A used text field keeps the keyboard while its tab is up, but is never grabbed before the first click (iOS).
	// Cost: arrow keys no longer move through those lists once the field has been used.
	if( TheWindowManager != nullptr )
	{
		GameWindow *focus = TheWindowManager->winGetFocus();
		GameWindow *modal = TheWindowManager->winGetModal();
		GameWindow *home = debugMenuKeyboardHome();
		if( home != nullptr && focus == home )
			s_keyboardKept = home;
		else if( s_keyboardKept != home )
			s_keyboardKept = nullptr;
		const Bool focusInOverlay = focus == nullptr || focus == s_root || ( s_root != nullptr && s_root->winIsChild( focus ) );
		if( modal == nullptr && s_keyboardKept != nullptr && focus != s_keyboardKept && focusInOverlay
				&& !( focus != nullptr && BitIsSet( focus->winGetStyle(), GWS_ENTRY_FIELD ) ) )
			TheWindowManager->winSetFocus( s_keyboardKept );
		if( TheWindowManager->winGetFocus() == nullptr )
			TheWindowManager->winSetFocus( modal != nullptr ? modal : s_root );
	}

	DebugMenuUpdate();
}

//-------------------------------------------------------------------------------------------------
// TAB SWITCHING //////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static void selectTab( Int tab )
{
	if( tab < 0 || tab >= DBG_TAB_COUNT )
		return;

	s_activeTab = tab;

	for( Int i = 0; i < DBG_TAB_COUNT; ++i )
	{
		if( s_tabPanel[i] )
			s_tabPanel[i]->winHide( i != tab );

		// The tab button for the visible pane is disabled so it reads as "you are here". Colour alone
		// would not survive the hilite state a touch leaves behind.
		if( s_tabButton[i] )
			s_tabButton[i]->winEnable( i != tab );
	}

	// The archive walk is not cheap, so it happens the first time the pane is actually looked at.
	if( tab == DBG_TAB_CONFIG && s_configLoaded == FALSE )
	{
		refreshResolvedConfig();
		refreshPrefList();
	}
	else if( tab == DBG_TAB_SAVES )
	{
		refreshSaveList();
	}
	else if( tab == DBG_TAB_SPAWN )
	{
		// Walking a few thousand templates and sorting them is not something to do at screen-open time
		// for a pane nobody may visit, so the catalog is built on first sight - the same lazy rule the
		// Config pane's archive walk uses. Thrown away by nullifyControls(), hence once per lifetime.
		if( s_spawnCatalogBuilt == FALSE )
		{
			buildSpawnCatalog();
			repopulateSpawnList();
		}

		s_lastRefreshMs = 0;
		DebugMenuUpdate();
	}
	else if( tab == DBG_TAB_POWERS || tab == DBG_TAB_SPAWNED )
	{
		s_spawnedRowText.clear();		// repaint the list now
		s_lastRefreshMs = 0;
		DebugMenuUpdate();
	}
	else if( tab == DBG_TAB_PLAYERS || tab == DBG_TAB_CHEATS )
	{
		// Fill the pane now instead of showing an empty grid for up to a quarter of a second. Clearing
		// the throttle stamp is what lets the tick body run out of turn; it re-stamps itself.
		s_lastRefreshMs = 0;
		DebugMenuUpdate();
	}

	// Hiding a pane that contained the focused text entry clears m_keyboardFocus outright
	// (GameWindowManager::windowHiding), which would silently kill the ESC handler. Take it back.
	if( TheWindowManager && s_root )
		TheWindowManager->winSetFocus( s_root );
}

//-------------------------------------------------------------------------------------------------
// CONSTRUCTION ///////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static void nullifyControls( void )
{
	s_keyboardKept = nullptr;
	s_root					= nullptr;
	s_rootDraw			= nullptr;
	s_buttonBack		= nullptr;

	for( Int i = 0; i < DBG_TAB_COUNT; ++i )
	{
		s_tabButton[i]	= nullptr;
		s_tabPanel[i]		= nullptr;
	}
	for( Int i = 0; i < DBG_NUM_STAT_LINES; ++i )
	{
		s_statLine[i] = nullptr;
		s_statValue[i] = nullptr;
	}
	// The decor reads these every frame; a freed heading or a stale row count would draw at a dead window's position.
	for( Int i = 0; i < DBG_MAX_RULES; ++i )
	{
		s_rule[i].win = nullptr;
		s_rule[i].tab = -1;
	}
	s_ruleCount = 0;
	s_plStep = 0;
	s_plTableW = 0;
	for( Int r = 0; r < DBG_PL_ROWS; ++r )
		s_plRowKind[r] = DBG_ROW_OTHER;

	// GeneralsX: the Powers and Spawned tabs. The armed power is NOT cleared here: it outlives the menu by design.
	for( Int i = 0; i < DBG_POWER_ROWS; ++i )
	{
		s_powerButton[i] = nullptr;
		s_powerIconButton[i] = nullptr;
		s_powerTextButton[i] = nullptr;
		s_powerRowLabel[i] = nullptr;
		s_powerRowEntry[i] = -1;
		for( Int k = 0; k < DBG_POWER_LEVELS; ++k )
			s_powerLevelButton[i][k] = nullptr;
	}
	for( Int i = 0; i < DBG_MAX_GENERALS; ++i )
		s_powerGeneralButton[i] = nullptr;
	for( Int i = 0; i < DBG_POWER_FACTIONS; ++i )
		s_powerFactionButton[i] = nullptr;
	s_powerMoreLabel		= nullptr;
	s_powerButtonCount	= 0;
	s_powerCatalog.clear();
	s_powerGenerals.clear();	// s_powerGeneral stays: the next opening shows the same general
	s_powerCatalogBuilt	= FALSE;
	s_powerAsLabel			= nullptr;
	s_buttonPowerAs			= nullptr;
	s_cheatTargetBig		= nullptr;
	s_spawnTargetBig		= nullptr;
	s_powerTargetBig		= nullptr;
	s_targetPick[0]			= nullptr;
	s_targetPick[1]			= nullptr;
	for( Int i = 0; i < DBG_MAX_POWERS; ++i )
	{
		s_powerReasonText[i].clear();
		s_powerReasonCode[i] = 0;
	}
	s_powerShownOwner = nullptr;
	s_powerHoverIcon = -1;
	s_powerHoverText.clear();
	s_powerResult				= nullptr;
	s_listSpawned				= nullptr;
	s_spawnedInfo				= nullptr;
	s_spawnedResult			= nullptr;
	s_buttonSpawnedRemove			= nullptr;
	s_buttonSpawnedRemoveMine	= nullptr;
	s_spawnedRowSerial.clear();
	s_spawnedRowText.clear();

	s_fpsRenderValue			= nullptr;
	s_fpsLogicValue				= nullptr;
	s_fpsSpeedValue				= nullptr;
	s_fpsNote							= nullptr;
	s_buttonRenderFpsDown	= nullptr;
	s_buttonRenderFpsUp		= nullptr;
	s_buttonLogicFpsDown	= nullptr;
	s_buttonLogicFpsUp		= nullptr;
	s_ffValue							= nullptr;
	s_buttonFastForwardDown	= nullptr;
	s_buttonFastForwardUp	= nullptr;

	for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
	{
		s_slider[i]				= nullptr;
		s_sliderValue[i]	= nullptr;
	}

	s_cheatStatus					= nullptr;
	s_cheatResult					= nullptr;
	s_buttonGiveCash			= nullptr;
	s_buttonReveal				= nullptr;

	// The targeted-cheat and player-panel controls. Every one of
	// these MUST be here: GameWindowManager::reset() runs winDestroyAll() on every match transition
	// without going through DebugMenuClose, and the next DebugMenuUpdate would then write through the
	// freed windows. A non-null freed pointer passes every guard in this file.
	s_listCheatTarget			= nullptr;
	s_cheatTargetInfo			= nullptr;
	s_entryCashAmount			= nullptr;
	s_buttonSetCash				= nullptr;
	s_buttonUnreveal			= nullptr;
	s_buttonRevealStealth	= nullptr;
	s_buttonHideStealth		= nullptr;
	s_buttonForceRadar		= nullptr;
	s_buttonKillPlayer		= nullptr;
	s_buttonKillUnits			= nullptr;
	s_buttonKillAll				= nullptr;

	for( Int c = 0; c < DBG_PL_COLS; ++c )
		for( Int r = 0; r < DBG_PL_ROWS; ++r )
			s_plCell[c][r] = nullptr;
	s_plRowsShown = 0;
	s_plRefusal = nullptr;
	s_plVisible = DBG_PL_ROWS;
	s_plTop = 0;
	s_plRange = nullptr;
	s_plNote = nullptr;
	s_plNoteScrolls = -1;
	s_buttonPlUp = nullptr;
	s_buttonPlDown = nullptr;

	s_cheatTargetIndex.clear();
	s_cheatRosterCount = -1;					// forces a rebuild of the target list on the next tick
	for( Int i = 0; i < MAX_PLAYER_COUNT; ++i )
		s_cheatRosterKey[i] = NAMEKEY_INVALID;

	// The Spawn pane. Same rule as the block above: every one of
	// these is written unconditionally by the next DebugMenuUpdate, and a freed pointer is not null.
	s_listSpawnTemplate			= nullptr;
	s_spawnTargetInfo				= nullptr;
	s_spawnPickLabel				= nullptr;
	s_spawnCountValue				= nullptr;
	s_spawnVetValue					= nullptr;
	s_spawnResult						= nullptr;
	s_buttonSpawn						= nullptr;
	s_buttonSpawnScope			= nullptr;
	s_buttonSpawnCountDown	= nullptr;
	s_buttonSpawnCountUp		= nullptr;
	s_buttonSpawnVetPrev		= nullptr;
	s_buttonSpawnVetNext		= nullptr;
	s_buttonSpawnDelete			= nullptr;
	s_buttonSpawnDeleteType	= nullptr;
	s_buttonSpawnDeleteAll	= nullptr;

	// The search field holds three raw window pointers of its own and does NOT own them - the pane's
	// layout destroys them. reset() is how it forgets them; see the lifetime note in
	// CodeGuiSearchField.h. Skipping this is the same dangle as any pointer above.
	s_spawnSearchSaved = s_spawnSearch.getFilter();
	s_spawnSearch.reset();

	// The catalog caches template NAMES, which are safe to hold, but the whole point of rebuilding is
	// that ThingFactory::reset() runs on the same match transition that gets us here and can add,
	// remove and renumber templates. s_spawnRowIndex must go with it or it would index a shorter
	// vector on the next tap.
	s_spawnCatalog.clear();
	s_spawnRowIndex.clear();
	s_spawnCatalogBuilt = FALSE;

	// The armed pick survives, like the steppers beside it. A stale pick (template gone after a data reload)
	// is handled at the consumer: findTemplate returns null and the spawn path says to pick it again.

	// s_forceRadar is deliberately NOT cleared: it mirrors engine state that outlives this screen, and
	// the tick re-asserts it after Radar::reset(). It is only released when the user presses the
	// button again. The LABEL state is cleared, because the next button is a brand new window.
	s_forceRadarShown = -1;

	s_buttonCamDefaults		= nullptr;
	s_buttonCamApply			= nullptr;
	s_buttonUncapPitch		= nullptr;
	s_cameraNote					= nullptr;
	s_listResolved				= nullptr;
	s_listPrefs						= nullptr;
	s_entryPrefValue			= nullptr;
	s_buttonCfgRefresh		= nullptr;
	s_buttonPrefSet				= nullptr;
	s_buttonPrefSave			= nullptr;
	s_listSaves						= nullptr;
	s_entrySaveDesc				= nullptr;
	s_buttonSaveRefresh		= nullptr;
	s_buttonSaveLoad			= nullptr;
	s_buttonSaveHere			= nullptr;

	s_prefRowKeys.clear();
	s_configLoaded	= FALSE;
	s_lastRefreshMs	= 0;
}

//-------------------------------------------------------------------------------------------------
static void buildStatsTab( GameWindow *pane, Int paneW )
{
	const Int pad		= CodeGuiScaleX( DBG_PAD );
	const Int lineH	= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int step	= CodeGuiAtLeast( CodeGuiScaleY( 22 ), 15 );
	const Int innerW	= paneW - pad * 2;

	// Name and value in two columns - the value column lines up with the pacing values
	// below - instead of one string padded with spaces, which a proportional face never lined up. The name label keeps the
	// full width it had: "Other players' units" is 159 px at 800x600 and would wrap in a 160-unit cell. The value column
	// starts after that widest name MEASURED in the face the names wear, never before the 164 units the pacing rows use:
	// at 800x600 the 164 came 5 px short of the name and "units32" read as one word.
	for( Int i = 0; i < DBG_NUM_STAT_LINES; ++i )
		s_statLine[i] = debugMuted( CodeGuiLabel( pane, pad, i * step, innerW, lineH, nullptr, L"", FALSE, 12 ) );
	Int statValueX = pad + CodeGuiScaleX( 164 );
	if( s_statLine[0] != nullptr )
	{
		const Int afterWidest = pad + CodeGuiTextWidth( s_statLine[0], L"Other players' units" ) + CodeGuiAtLeast( CodeGuiScaleX( 8 ), 6 );
		if( afterWidest > statValueX )
			statValueX = afterWidest;
	}
	for( Int i = 0; i < DBG_NUM_STAT_LINES; ++i )
		s_statValue[i] = CodeGuiLabel( pane, statValueX, i * step, pad + innerW - statValueX, lineH, nullptr, L"", FALSE, 12 );

	// Frame pacing. This lives on Stats rather than Config because the two knobs are only
	// meaningful next to the measured render FPS above them, and because the pair has to be read
	// together: the render cap alone decides nothing about how fast the match plays.
	const Int btnH			= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int labelW		= CodeGuiScaleX( 160 );
	const Int valueX		= statValueX;
	const Int stepBtnW	= CodeGuiScaleX( 70 );
	const Int minusX		= pad + CodeGuiScaleX( 404 );
	const Int plusX			= pad + CodeGuiScaleX( 480 );
	const Int valueW		= minusX - valueX - CodeGuiScaleX( 8 );

	Int y = DBG_NUM_STAT_LINES * step + CodeGuiScaleY( 8 );
	debugHeading( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"FRAME PACING", FALSE, 12 ), DBG_TAB_STATS );

	y += CodeGuiScaleY( 24 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 4 ), labelW, lineH,
								nullptr, L"Max render FPS", FALSE, 12 ) );
	s_fpsRenderValue = CodeGuiLabel( pane, valueX, y + CodeGuiScaleY( 4 ),
																	 valueW, lineH, nullptr, L"", FALSE, 12 );
	s_buttonRenderFpsDown = CodeGuiButton( pane, minusX, y, stepBtnW, btnH,
																				 "DebugMenu:ButtonRenderFpsDown", L"-",
																				 L"Step the render cap down one preset" );
	s_buttonRenderFpsUp = CodeGuiButton( pane, plusX, y, stepBtnW, btnH,
																			 "DebugMenu:ButtonRenderFpsUp", L"+",
																			 L"Step the render cap up one preset" );

	y += CodeGuiScaleY( 34 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 4 ), labelW, lineH,
								nullptr, L"Logic time scale", FALSE, 12 ) );
	s_fpsLogicValue = CodeGuiLabel( pane, valueX, y + CodeGuiScaleY( 4 ),
																	valueW, lineH, nullptr, L"", FALSE, 12 );
	s_buttonLogicFpsDown = CodeGuiButton( pane, minusX, y, stepBtnW, btnH,
																				"DebugMenu:ButtonLogicFpsDown", L"-",
																				L"Step the simulation rate down 5 fps" );
	s_buttonLogicFpsUp = CodeGuiButton( pane, plusX, y, stepBtnW, btnH,
																			"DebugMenu:ButtonLogicFpsUp", L"+",
																			L"Step the simulation rate up 5 fps" );

	// Fast forward: 1x 2x 3x 4x 5x 10x, only while this player is the match's only
	// human (changeFastForward says why not otherwise, and the buttons grey on the same refusal).
	y += CodeGuiScaleY( 34 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 4 ), labelW, lineH,
								nullptr, L"Fast forward", FALSE, 12 ) );
	s_ffValue = CodeGuiLabel( pane, valueX, y + CodeGuiScaleY( 4 ),
														valueW, lineH, nullptr, L"", FALSE, 12 );
	s_buttonFastForwardDown = CodeGuiButton( pane, minusX, y, stepBtnW, btnH,
																					 "DebugMenu:ButtonFastForwardDown", L"-",
																					 L"Slower: 10x 5x 4x 3x 2x 1x" );
	s_buttonFastForwardUp = CodeGuiButton( pane, plusX, y, stepBtnW, btnH,
																				 "DebugMenu:ButtonFastForwardUp", L"+",
																				 L"Faster: 1x 2x 3x 4x 5x 10x - only with no other human in the match" );

	// The line that answers the question the other two only pose.
	y += CodeGuiScaleY( 36 );
	debugMuted( CodeGuiLabel( pane, pad, y, labelW, lineH, nullptr, L"Game speed", FALSE, 12 ) );
	s_fpsSpeedValue = CodeGuiLabel( pane, valueX, y,
																	pad + innerW - valueX, lineH, nullptr, L"", FALSE, 12 );

	y += CodeGuiScaleY( 20 );
	s_fpsNote = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );
}

//-------------------------------------------------------------------------------------------------
/** The live player panel.
	*
	* A grid of labels rather than a listbox, because CodeGuiListbox hard-codes listboxData.columns = 1
	* and a multi-column listbox is simply not reachable from code. Columns are authoring-space and the
	* last one must end at or before 632: the pane is already inset by pad on both sides of a panel
	* that was itself inset by pad, so the usable width is paneW - 2*pad == 680 - 4*12. */
//-------------------------------------------------------------------------------------------------
static void buildPlayersTab( GameWindow *pane, Int paneW )
{
	const Int pad		= CodeGuiScaleX( DBG_PAD );
	const Int innerW	= paneW - pad * 2;

	// EVERY player at once. The tab is built
	// each time the menu opens, so the match's player count is known here. Header line + footer line take two steps; if the
	// players do not fit at the normal step, the step shrinks until they do - but not below a readable floor - and the face
	// steps down to the largest that fits the row. Only a pane too short even at the floor scrolls (the arrows).
	Int paneW2 = 0, paneH = 0;
	pane->winGetSize( &paneW2, &paneH );
	// Only a table that may be shown is fitted to the roster: a withheld one keeps the normal step, or its layout would tell
	// the player how many sides there are. The tab is rebuilt at every open, so a later grant fits it then.
	Int wanted = ( debugOthersRefusal() == nullptr ) ? countListedPlayers() : 0;
	if( wanted > DBG_PL_ROWS )
		wanted = DBG_PL_ROWS;
	Int step			= CodeGuiAtLeast( CodeGuiScaleY( 20 ), 14 );
	Int lineH			= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	Int pointSize	= 12;
	if( wanted > 0 && ( wanted + 2 ) * step > paneH )
	{
		step = CodeGuiAtLeast( paneH / ( wanted + 2 ), CodeGuiAtLeast( CodeGuiScaleY( 10 ), 14 ) );
		if( lineH > step )
			lineH = step;
		// The largest face (12 down to 7) whose line fits the row, measured on a throwaway label: the overlay picks its own
		// family, so only a label made the same way knows the height.
		for( ; pointSize > 7; --pointSize )
		{
			GameWindow *probe = CodeGuiLabel( pane, 0, 0, 1, 1, nullptr, L"", FALSE, pointSize );
			const Int fontH = ( probe != nullptr ) ? TheWindowManager->winFontHeight( probe->winGetFont() ) : 0;
			if( probe != nullptr )
				TheWindowManager->winDestroy( probe );
			if( fontH > 0 && fontH <= step )
				break;
		}
	}
	s_plVisible = paneH / step - 2;
	if( s_plVisible > DBG_PL_ROWS )
		s_plVisible = DBG_PL_ROWS;
	if( s_plVisible < 1 )
		s_plVisible = 1;
	s_plTop = 0;

	// FACTION and CASH wrapped onto the next row at 1920x1080 ("USA Super Weapon General",
	// "238800 (+104000/m)"): the columns scale with the screen's width, the face with its height, so a 4:3 screen has the least
	// room. Widths are sized for 4:3 from the 1920x1080 text; STATE, POWER and the counts gave up what they did not use.
	static const Int colX[ DBG_PL_COLS ] = {   0, 104, 240, 284, 400, 468, 502, 536 };
	static const Int colW[ DBG_PL_COLS ] = { 100, 132,  40, 112,  64,  30,  30,  96 };
	static const WideChar *hdr[ DBG_PL_COLS ] =
		{ L"PLAYER", L"FACTION", L"TYPE", L"CASH", L"POWER", L"U", L"B", L"STATE" };

	// Every cell is a whole row tall with its line pushed down to the middle, so the bands
	// debugMenuDrawDecor paints under a row (zebra, your own, the hovered one) sit evenly round the text. A top margin, not
	// centredVertically: a name too long for its column at 800x600 wraps, and centring the wrapped block would clip both lines
	// where the margin keeps the first one whole.
	s_plStep = step;
	s_plPointSize = pointSize;
	for( Int c = 0; c < DBG_PL_COLS; ++c )
		s_plColDirty[ c ] = TRUE;
	s_plTableW = CodeGuiScaleX( colX[ DBG_PL_COLS - 1 ] + colW[ DBG_PL_COLS - 1 ] );
	Int rowMargin = 0;
	for( Int c = 0; c < DBG_PL_COLS; ++c )
	{
		GameWindow *head = CodeGuiLabel( pane, pad + CodeGuiScaleX( colX[c] ), 0,
																		 CodeGuiScaleX( colW[c] ), step, nullptr, hdr[c], FALSE, pointSize );
		if( head == nullptr )
			continue;
		debugTextColor( head, CodeGuiGetTheme().accent );
		if( c == 0 )
			rowMargin = CodeGuiAtLeast( ( step - TheWindowManager->winFontHeight( head->winGetFont() ) ) / 2, 0 );
		( (TextData *)head->winGetUserData() )->topMargin = rowMargin;
	}

	for( Int r = 0; r < s_plVisible; ++r )
	{
		for( Int c = 0; c < DBG_PL_COLS; ++c )
		{
			s_plCell[c][r] = CodeGuiLabel( pane, pad + CodeGuiScaleX( colX[c] ), ( r + 1 ) * step,
																		 CodeGuiScaleX( colW[c] ), step, nullptr, L"", FALSE, pointSize );
			if( s_plCell[c][r] != nullptr )
				( (TextData *)s_plCell[c][r]->winGetUserData() )->topMargin = rowMargin;
		}
	}

	// Why the table is empty (refreshPlayersTab). One label across the first row,
	// which is blank whenever this shows, so the two never overlap.
	s_plRefusal = CodeGuiLabel( pane, pad, step, innerW, lineH, nullptr, L"", FALSE, pointSize );
	if( s_plRefusal != nullptr )
		s_plRefusal->winHide( TRUE );

	// Footer line: the note on the left, the scroll controls on the right (the last column ends at 632). The note takes
	// the whole footer until the range and arrows show (refreshPlayersTab gives them their room then): with the room always
	// reserved it was cut at "Shows" at 800x600 with nothing to scroll.
	const Int arrowW = CodeGuiScaleX( 30 );
	const Int rangeW = CodeGuiScaleX( 92 );
	const Int footY	 = ( s_plVisible + 1 ) * step;
	s_plNoteWide		= innerW;
	s_plNoteNarrow	= innerW - rangeW - arrowW * 2 - CodeGuiScaleX( 8 );
	s_plNotePoint		= pointSize;
	s_plNoteScrolls	= -1;
	s_plNote = debugMuted( CodeGuiLabel( pane, pad, footY, s_plNoteWide, lineH, nullptr,
								L"Read-only, nothing is sent. POWER = produced/used. R = radar. Shows what the fog hides.",
								FALSE, pointSize ) );
	debugPlayersNoteFit( FALSE );
	s_plRange = debugMuted( CodeGuiLabel( pane, innerW + pad - rangeW - arrowW * 2 - CodeGuiScaleX( 4 ), footY, rangeW, lineH,
														nullptr, L"", FALSE, pointSize ) );
	s_buttonPlUp = CodeGuiButton( pane, innerW + pad - arrowW * 2 - CodeGuiScaleX( 2 ), footY, arrowW, lineH,
																"DebugMenu:ButtonPlayersUp", L"^", L"Scroll the player list up (or use the mouse wheel)" );
	s_buttonPlDown = CodeGuiButton( pane, innerW + pad - arrowW, footY, arrowW, lineH,
																	"DebugMenu:ButtonPlayersDown", L"v", L"Scroll the player list down (or use the mouse wheel)" );
	if( s_buttonPlUp != nullptr )
		s_buttonPlUp->winHide( TRUE );
	if( s_buttonPlDown != nullptr )
		s_buttonPlDown->winHide( TRUE );
}

//-------------------------------------------------------------------------------------------------
static void buildCheatsTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int fieldH	= CodeGuiAtLeast( CodeGuiScaleY( 22 ), 22 );
	const Int innerW	= paneW - pad * 2;

	Int y = 0;
	s_cheatStatus = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );

	y += CodeGuiScaleY( 22 );
	debugFitLine( debugMuted( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr,
								L"Target player - every order below is aimed at this one, on every machine.",
								FALSE, 12 ) ) );

	y += CodeGuiScaleY( 22 );
	s_listCheatTarget = CodeGuiListbox( pane, pad, y, innerW, CodeGuiScaleY( 104 ),
																			"DebugMenu:ListCheatTarget", MAX_PLAYER_COUNT, FALSE, TRUE, 10 );

	// The target, big and in their colour, then what applies to them.
	y += CodeGuiScaleY( 110 );
	s_cheatTargetBig = CodeGuiLabel( pane, pad, y, innerW, CodeGuiAtLeast( CodeGuiScaleY( 24 ), 22 ), nullptr, L"", FALSE, DBG_TARGET_POINT, TRUE );
	y += CodeGuiScaleY( 26 );
	s_cheatTargetInfo = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );

	// Money. One amount field feeds both buttons; a negative amount is a legal way to take cash away.
	y += CodeGuiScaleY( 26 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 2 ), CodeGuiScaleX( 70 ), lineH,
								nullptr, L"Amount", FALSE, 12 ) );
	s_entryCashAmount = CodeGuiTextEntry( pane, pad + CodeGuiScaleX( 74 ), y, CodeGuiScaleX( 110 ), fieldH,
																				"DebugMenu:EntryCashAmount", 12 );
	s_buttonGiveCash = CodeGuiButton( pane, pad + CodeGuiScaleX( 192 ), y - CodeGuiScaleY( 3 ),
																		CodeGuiScaleX( 110 ), btnH,
																		"DebugMenu:ButtonGiveCash", L"Give cash",
																		L"Add the amount to the target's account (negative takes it away)" );
	s_buttonSetCash = CodeGuiButton( pane, pad + CodeGuiScaleX( 310 ), y - CodeGuiScaleY( 3 ),
																	 CodeGuiScaleX( 110 ), btnH,
																	 "DebugMenu:ButtonSetCash", L"Set cash",
																	 L"Replace the target's account with the amount" );

	y += CodeGuiScaleY( 34 );
	s_buttonReveal = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 120 ), btnH,
																	"DebugMenu:ButtonRevealMap", L"Reveal map",
																	L"Permanently reveal the shroud for the target player" );
	s_buttonUnreveal = CodeGuiButton( pane, pad + CodeGuiScaleX( 126 ), y, CodeGuiScaleX( 120 ), btnH,
																		"DebugMenu:ButtonUnrevealMap", L"Re-shroud",
																		L"Undo the reveal and put the fog back" );
	s_buttonForceRadar = CodeGuiButton( pane, pad + CodeGuiScaleX( 252 ), y, CodeGuiScaleX( 130 ), btnH,
																			"DebugMenu:ButtonForceRadar", L"Force radar",
																			L"Light YOUR minimap with no Command Center. Local only, nothing is sent" );
	s_buttonKillPlayer = CodeGuiButton( pane, pad + CodeGuiScaleX( 390 ), y, CodeGuiScaleX( 140 ), btnH,
																			"DebugMenu:ButtonKillPlayer", L"Defeat player",
																			L"Destroy everything the target owns, handing it to a living ally first" );

	// Reveal / Hide stealth under Reveal map / Re-shroud, the same widths: the two reveal pairs read as one block.
	y += CodeGuiScaleY( 34 );
	s_buttonRevealStealth = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 120 ), btnH,
																				 "DebugMenu:ButtonRevealStealth", L"Reveal stealth",
																				 L"The target detects every stealthed unit and building on the map, as a detector would. Its enemies see them too" );
	s_buttonHideStealth = CodeGuiButton( pane, pad + CodeGuiScaleX( 126 ), y, CodeGuiScaleX( 120 ), btnH,
																			 "DebugMenu:ButtonHideStealth", L"Hide stealth",
																			 L"Undo Reveal stealth: stealthed units hide again unless a real detector sees them" );

	y += CodeGuiScaleY( 34 );
	s_buttonKillUnits = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 140 ), btnH,
																		 "DebugMenu:ButtonKillUnits", L"Kill units",
																		 L"Kill the target's units and leave the buildings standing" );
	s_buttonKillAll = CodeGuiButton( pane, pad + CodeGuiScaleX( 148 ), y, CodeGuiScaleX( 190 ), btnH,
																	 "DebugMenu:ButtonKillAll", L"Kill units + buildings",
																	 L"Kill everything the target owns" );

	// The spawn text box used to be here. It is now a searchable
	// picker on its own pane, because a control that only works if you can type "AmericaVehicleHumvee"
	// exactly is not a control on a touch device. The pointer line stays so the button does not just
	// vanish for anyone who knew where it was.
	y += CodeGuiScaleY( 34 );
	debugFitLine( debugMuted( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr,
								L"Spawning and deleting units moved to the Spawn tab - it has a searchable list.",
								FALSE, 12 ) ) );

	y += CodeGuiScaleY( 22 );
	s_cheatResult = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );

	// The three orders that destroy are red; everything else on the pane is reversible.
	debugStyleDanger( s_buttonKillPlayer );
	debugStyleDanger( s_buttonKillUnits );
	debugStyleDanger( s_buttonKillAll );
}

//-------------------------------------------------------------------------------------------------
/** The spawn/delete pane.
	* Vertical budget is 390 authoring units, offsets run through CodeGuiScaleY; a child past it is clipped
	* and unhittable. The last control ends at 380, so additions must come out of the listbox.
	* CodeGuiSearchField::create() builds itself above the listbox and shrinks it: create it right after the listbox. */
//-------------------------------------------------------------------------------------------------
static void buildSpawnTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int innerW	= paneW - pad * 2;

	// The target: big, in their colour, with the drop-down that picks it (the same pick as the Cheats tab) and, beneath,
	// what applies to them. The old "Pick a template ..." hint lives in that note now.
	Int y = 0;
	const Int pickW = CodeGuiScaleX( 250 );
	s_spawnTargetBig = CodeGuiLabel( pane, pad, y, innerW - pickW - CodeGuiScaleX( 8 ), CodeGuiAtLeast( CodeGuiScaleY( 24 ), 22 ),
																	 nullptr, L"", FALSE, DBG_TARGET_POINT, TRUE );
	debugTargetPickerBuild( pane, pad + innerW - pickW, y, pickW, "DebugMenu:ComboSpawnTarget", 0 );

	y += CodeGuiScaleY( 28 );
	s_spawnTargetInfo = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );

	// listLength has to clear DBG_MAX_SPAWN_ROWS plus the trailing "... and N more" row, or the cap
	// would be enforced by GadgetListBoxAddEntryText returning -1 instead of by us, and the footer
	// row - the only thing that says the list was truncated - would be the entry that got dropped.
	y = CodeGuiScaleY( 52 );
	s_listSpawnTemplate = CodeGuiListbox( pane, pad, y, innerW, CodeGuiScaleY( 182 ),
																				"DebugMenu:ListSpawnTemplate",
																				DBG_MAX_SPAWN_ROWS + 2, FALSE, TRUE, 10 );

	// reset() before create(), per the lifetime rule in CodeGuiSearchField.h: winDestroy only QUEUES a
	// window, so reopening this screen in the frame it closed would otherwise still see a live-looking
	// entry pointer here and skip construction entirely.
	s_spawnSearch.reset();
	s_spawnSearch.create( s_listSpawnTemplate, spawnSearchChanged,
												"DebugMenu:EntrySpawnSearch", "DebugMenu:ButtonSpawnSearchClear" );

	// Put the search text back, like the armed pick and the
	// active tab. reset() above wipes m_filter, so without this the box comes back empty and the
	// list unfiltered every time the screen is reopened - the same complaint as the other two.
	//
	// setFilter rather than writing the gadget text: m_filter is what repopulateSpawnList reads,
	// and the two have to move together or the box shows a search the list is not applying.
	// It fires no callback, so nothing is ACTED on here - repopulateSpawnList below is what
	// re-applies it, on the normal path, once the catalog exists.
	if( !s_spawnSearchSaved.isEmpty() )
		s_spawnSearch.setFilter( s_spawnSearchSaved );

	// Picked line and the escape hatch for the sanity filter, on one row.
	y = CodeGuiScaleY( 238 );
	s_spawnPickLabel = CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 4 ), CodeGuiScaleX( 456 ), lineH,
																	 nullptr, L"", FALSE, 12 );
	s_buttonSpawnScope = CodeGuiButton( pane, pad + CodeGuiScaleX( 464 ), y,
																			CodeGuiScaleX( 168 ), btnH,
																			"DebugMenu:ButtonSpawnScope", L"",
																			L"Spawnable hides templates with no model, and the engine's system objects. "
																			L"All shows every Object in the INI." );

	// Count and veterancy.
	y = CodeGuiScaleY( 272 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 4 ), CodeGuiScaleX( 52 ), lineH,
								nullptr, L"Count", FALSE, 12 ) );
	s_buttonSpawnCountDown = CodeGuiButton( pane, pad + CodeGuiScaleX( 56 ), y,
																					CodeGuiScaleX( 34 ), btnH,
																					"DebugMenu:ButtonSpawnCountDown", L"-",
																					L"Fewer" );
	s_spawnCountValue = CodeGuiLabel( pane, pad + CodeGuiScaleX( 94 ), y + CodeGuiScaleY( 4 ),
																		CodeGuiScaleX( 44 ), lineH, nullptr, L"1", TRUE, 12 );
	s_buttonSpawnCountUp = CodeGuiButton( pane, pad + CodeGuiScaleX( 142 ), y,
																				CodeGuiScaleX( 34 ), btnH,
																				"DebugMenu:ButtonSpawnCountUp", L"+",
																				L"More, up to 50 - the ceiling the order handler enforces" );

	// From 184, 92 wide: at 76 units "Veterancy" reached the `<` button at 800x600 (W3DStaticText wraps a line that
	// reaches width - 10, and the second line is hidden). The + button ends at 176.
	debugFitLine( debugMuted( CodeGuiLabel( pane, pad + CodeGuiScaleX( 184 ), y + CodeGuiScaleY( 4 ), CodeGuiScaleX( 92 ), lineH,
								nullptr, L"Veterancy", FALSE, 12 ) ) );
	s_buttonSpawnVetPrev = CodeGuiButton( pane, pad + CodeGuiScaleX( 280 ), y,
																				CodeGuiScaleX( 34 ), btnH,
																				"DebugMenu:ButtonSpawnVetPrev", L"<",
																				L"Previous rank" );
	// The rank as the game's own yellow chevrons (the SCVeter1..3 decals a veteran unit wears), none for Regular, the name
	// as the tooltip. A plain window that draws its enabled image once refreshSpawnVetLabel sets one; its slot is
	// remembered so the chevrons keep their own aspect, centred between the arrows.
	s_spawnVetSlotX = pad + CodeGuiScaleX( 318 );
	s_spawnVetSlotY = y + CodeGuiScaleY( 2 );
	s_spawnVetSlotW = CodeGuiScaleX( 96 );
	s_spawnVetSlotH = btnH - CodeGuiScaleY( 4 );
	s_spawnVetValue = CodeGuiPanel( pane, s_spawnVetSlotX, s_spawnVetSlotY, s_spawnVetSlotW, s_spawnVetSlotH,
																	nullptr, "DebugMenu:SpawnVetRank", 0 );
	if( s_spawnVetValue != nullptr )
		s_spawnVetValue->winSetDrawFunc( spawnVetChevronDraw );	// point-sampled whole-number magnification, see refreshSpawnVetLabel
	s_buttonSpawnVetNext = CodeGuiButton( pane, pad + CodeGuiScaleX( 418 ), y,
																				CodeGuiScaleX( 34 ), btnH,
																				"DebugMenu:ButtonSpawnVetNext", L">",
																				L"Next rank" );

	// The three delete buttons exist so the wire's two sentinels - "every type" and "all of them" -
	// are named actions instead of magic zeroes the user has to know to type.
	y = CodeGuiScaleY( 306 );
	s_buttonSpawn = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 96 ), btnH,
																 "DebugMenu:ButtonSpawnUnit", L"Spawn",
																 L"Create Count of the picked template on the target's team" );
	s_buttonSpawnDelete = CodeGuiButton( pane, pad + CodeGuiScaleX( 104 ), y,
																			 CodeGuiScaleX( 96 ), btnH,
																			 "DebugMenu:ButtonSpawnDelete", L"Delete",
																			 L"Remove Count of the picked template - the oldest ones - from the target. "
																			 L"No explosion, no wreckage, no score: they just stop existing" );
	s_buttonSpawnDeleteType = CodeGuiButton( pane, pad + CodeGuiScaleX( 208 ), y,
																					 CodeGuiScaleX( 160 ), btnH,
																					 "DebugMenu:ButtonSpawnDeleteType", L"Delete all of type",
																					 L"Remove EVERY one of the picked template the target owns, ignoring Count" );
	s_buttonSpawnDeleteAll = CodeGuiButton( pane, pad + CodeGuiScaleX( 376 ), y,
																					CodeGuiScaleX( 160 ), btnH,
																					"DebugMenu:ButtonSpawnDeleteAll", L"Delete everything",
																					L"Remove EVERY object the target owns, units and buildings, of every type" );

	// The line the old text box never had: nothing on screen said where the units come out.
	//
	// The 36-unit gap below the button row rather than the 34 the Cheats pane uses is deliberate.
	// CodeGuiScaleY shrinks the gaps on a short backbuffer but CodeGuiAtLeast floors btnH at 26
	// device pixels, so the rows close up faster than the buttons do; the extra couple of units buys
	// back most of that. The last control still ends at 384 of the 390 available.
	y = CodeGuiScaleY( 342 );
	debugFitLine( debugMuted( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr,
								L"Spawn, then click the map: the units land there, spread into a ring. Esc cancels. "
								L"Delete ignores it.", FALSE, 12 ) ) );

	y = CodeGuiScaleY( 364 );
	s_spawnResult = CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"", FALSE, 12 );

	debugStyleDanger( s_buttonSpawnDelete );
	debugStyleDanger( s_buttonSpawnDeleteType );
	debugStyleDanger( s_buttonSpawnDeleteAll );

	// Initial label state. The scope button's text is only ever written here and in its own handler,
	// so it needs no per-tick refresh and no "what does it currently say" shadow variable.
	if( s_buttonSpawnScope )
		GadgetButtonSetText( s_buttonSpawnScope, s_spawnShowAll
			? UnicodeString( L"Show: all" ) : UnicodeString( L"Show: spawnable" ) );
	refreshSpawnCountLabel();
	refreshSpawnVetLabel();
	refreshSpawnPickLabel();
}

//-------------------------------------------------------------------------------------------------
/** GeneralsX: the Powers tab. Icons are the command bar's own buttons: each copies the look of ControlBar.wnd's first
	* command button (its frame and its hilite / pushed overlays) and shows the power's ButtonImage, so the palette reads as
	* the side bar does. Grouped USA / China / GLA in rows; the name is the game's own tooltip on hover. */
//-------------------------------------------------------------------------------------------------
/** GeneralsX: the Powers tab's list: the general picker - the three factions, then the picked faction's
	* four generals - and the rows of the picked general's powers, two columns, each [icon] name [1][2][3]. Built once per
	* screen with every slot; fillPowerRows puts a general in them. */
//-------------------------------------------------------------------------------------------------
static void buildPowerList( GameWindow *pane, Int pad, Int innerW, Int lineH, Int top, Int bottom )
{
	static const WideChar *s_factionName[ DBG_POWER_FACTIONS ] = { L"USA", L"China", L"GLA" };
	const Int gap = CodeGuiScaleX( 4 );
	const Int chipH = CodeGuiAtLeast( CodeGuiScaleY( 24 ), 20 );

	// The picker: [USA][China][GLA]  [the faction's own][Air Force][Laser][Superweapon]
	const Int factionW = CodeGuiScaleX( 64 );
	Int x = pad;
	for( Int f = 0; f < DBG_POWER_FACTIONS; ++f )
	{
		s_powerFactionButton[f] = CodeGuiButton( pane, x, top, factionW, chipH, nullptr, s_factionName[f],
			L"Show this faction's generals" );
		x += factionW + gap;
	}
	x += CodeGuiScaleX( 8 );
	const Int generalsX = x;
	const Int generalW = ( pad + innerW - generalsX - gap * 3 ) / 4;
	Int slot[ DBG_POWER_FACTIONS ] = { 0, 0, 0 };
	for( Int g = 0; g < (Int)s_powerGenerals.size() && g < DBG_MAX_GENERALS; ++g )
	{
		const Int f = s_powerGenerals[g].faction;
		if( f < 0 || f >= DBG_POWER_FACTIONS )
			continue;
		UnicodeString tip;
		tip.format( L"Show the %s's powers", s_powerGenerals[g].name.str() );
		s_powerGeneralButton[g] = CodeGuiButton( pane, generalsX + slot[f] * ( generalW + gap ), top, generalW, chipH, nullptr,
			s_powerGenerals[g].chip.str(), tip.str() );
		CodeGuiFitTextWidth( s_powerGeneralButton[g], generalW - CodeGuiScaleX( 8 ) );
		++slot[f];
	}

	// The command bar's own button, for its look. Present in a match; without it the icons keep the menu's button frame.
	GameWindow *tmpl = ( TheWindowManager != nullptr )
		? TheWindowManager->winGetWindowFromId( nullptr, TheNameKeyGenerator->nameToKey( "ControlBar.wnd:ButtonCommand01" ) ) : nullptr;

	// The rows: two columns of DBG_POWER_ROWS / 2.
	const Int rowsTop = top + chipH + CodeGuiScaleY( 8 );
	const Int perColumn = DBG_POWER_ROWS / 2;
	const Int rowH = ( bottom - rowsTop ) / perColumn;
	const Int iconH = rowH - CodeGuiScaleY( 3 ), iconW = iconH * 44 / 34;	// the command bar's icon shape
	const Int colGap = CodeGuiScaleX( 12 );
	const Int colW = ( innerW - colGap ) / 2;
	const Int levelW = CodeGuiScaleX( 24 );
	for( Int r = 0; r < DBG_POWER_ROWS; ++r )
	{
		const Int cx = pad + ( r / perColumn ) * ( colW + colGap );
		const Int y = rowsTop + ( r % perColumn ) * rowH;
		AsciiString id;
		id.format( "DebugMenu:ButtonPower%02d", r );
		GameWindow *btn = ( tmpl != nullptr ) ? CodeGuiButtonLike( tmpl, pane, id.str(), cx, y, iconW, iconH, L"", L"" )
			: CodeGuiButton( pane, cx, y, iconW, iconH, id.str(), L"", L"" );
		if( btn != nullptr && tmpl != nullptr && BitIsSet( tmpl->winGetStatus(), WIN_STATUS_USE_OVERLAY_STATES ) )
			btn->winSetStatus( WIN_STATUS_USE_OVERLAY_STATES );
		s_powerIconButton[r] = btn;
		s_powerButton[r] = btn;
		s_powerTextButton[r] = CodeGuiButton( pane, cx, y, iconW, iconH, nullptr, L"", L"" );
		const Int levelsX = cx + colW - DBG_POWER_LEVELS * levelW - ( DBG_POWER_LEVELS - 1 ) * gap;
		const Int labelX = cx + iconW + CodeGuiScaleX( 6 );
		s_powerRowLabel[r] = CodeGuiLabel( pane, labelX, y + ( iconH - lineH ) / 2, levelsX - labelX - gap, lineH, nullptr, L"", FALSE, 12 );
		for( Int k = 0; k < DBG_POWER_LEVELS; ++k )
		{
			UnicodeString digit;
			digit.format( L"%d", k + 1 );
			// nullptr ids: clicks are matched by pointer, and a name would mint a NameKey on the host alone.
			s_powerLevelButton[r][k] = CodeGuiButton( pane, levelsX + k * ( levelW + gap ), y + ( iconH - chipH ) / 2, levelW, chipH,
				nullptr, digit.str(), L"" );
		}
		s_powerRowEntry[r] = -1;
	}
	s_powerButtonCount = DBG_POWER_ROWS;
	s_powerMoreLabel = CodeGuiLabel( pane, pad, bottom - lineH, innerW, lineH, nullptr, L"", FALSE, 12 );

	if( s_powerCatalog.empty() )
		debugFitLine( CodeGuiLabel( pane, pad, rowsTop, innerW, lineH, nullptr,
									L"No powers loaded - the game data or the command bar is not up yet. Reopen the menu in a match.", FALSE, 12 ) );
	fillPowerRows();
}

//-------------------------------------------------------------------------------------------------
static void buildPowersTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int innerW	= paneW - pad * 2;

	if( !s_powerCatalogBuilt )
		buildPowerCatalog();

	// The top band (y 0..62 authoring units; the grouped icon list is from y 64): the target big
	// in their colour; the drop-down that picks it (the same pick as Cheats and Spawn) with the As button beside it; the
	// note beneath = the hint, or why nothing fires.
	const Int asW = CodeGuiScaleX( 168 ), pickW = CodeGuiScaleX( 250 );
	s_powerTargetBig = CodeGuiLabel( pane, pad, 0, innerW, CodeGuiAtLeast( CodeGuiScaleY( 24 ), 22 ), nullptr, L"", FALSE, DBG_TARGET_POINT, TRUE );
	debugTargetPickerBuild( pane, pad, CodeGuiScaleY( 26 ), pickW, "DebugMenu:ComboPowerTarget", 1 );
	s_buttonPowerAs = CodeGuiButton( pane, pad + innerW - asW, CodeGuiScaleY( 24 ), asW, btnH,
																	 "DebugMenu:ButtonPowerAs", s_powerAsNeutral ? L"As: Neutral" : L"As: picked player",
																	 L"Fire as the picked player, or as Neutral: a strike that belongs to no player" );
	// The note starts under the As button (24 + its 28 = 52) - at y 50 it took the button's bottom clicks.
	const Int noteY = CodeGuiScaleY( 24 ) + btnH + CodeGuiScaleY( 2 );
	s_powerAsLabel = CodeGuiLabel( pane, pad, noteY, innerW, lineH, nullptr, L"", FALSE, 12 );

	buildPowerList( pane, pad, innerW, lineH, noteY + lineH + CodeGuiScaleY( 4 ), CodeGuiScaleY( 356 ) );

	s_powerResult = debugFitLine( CodeGuiLabel( pane, pad, CodeGuiScaleY( 364 ), innerW, lineH, nullptr, DBG_POWER_FOOTER, FALSE, 12 ) );
	s_powerShownAs = -2;
	s_powerHoverIcon = -1;
	// LAST in the pane's child list = first in the hit test: the drop-down's open list hangs over the headings and icons
	// below it, which would otherwise take its clicks. Keep this after every control of the tab.
	if( s_targetPick[1] != nullptr )
		s_targetPick[1]->winBringToTop();
}

//-------------------------------------------------------------------------------------------------
/** GeneralsX: the Spawned tab - one row per spawn and power this match, with what is still there. */
//-------------------------------------------------------------------------------------------------
static void buildSpawnedTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int innerW	= paneW - pad * 2;

	s_spawnedInfo = debugFitLine( CodeGuiLabel( pane, pad, 0, innerW, lineH, nullptr,
																L"Every spawn and power this match: when, what, for whom, and how many are still there.", FALSE, 12 ) );
	s_listSpawned = CodeGuiListbox( pane, pad, CodeGuiScaleY( 24 ), innerW, CodeGuiScaleY( 258 ), "DebugMenu:ListSpawned",
																	GX_CHEAT_LEDGER_MAX_ROWS + 4, FALSE, TRUE, 10 );
	s_buttonSpawnedRemove = CodeGuiButton( pane, pad, CodeGuiScaleY( 292 ), CodeGuiScaleX( 200 ), btnH,
																				 "DebugMenu:ButtonSpawnedRemove", L"Remove survivors",
																				 L"Remove what is still there from the picked row. No explosion, no wreckage, no score" );
	s_buttonSpawnedRemoveMine = CodeGuiButton( pane, pad + CodeGuiScaleX( 208 ), CodeGuiScaleY( 292 ), CodeGuiScaleX( 200 ), btnH,
																						 "DebugMenu:ButtonSpawnedRemoveMine", L"Remove all I spawned",
																						 L"Remove what is still there from every row you made" );
	debugFitLine( CodeGuiLabel( pane, pad, CodeGuiScaleY( 328 ), innerW, lineH, nullptr,
								L"Counts are live: a removed or destroyed unit drops out. The list starts empty after a saved game is loaded.", FALSE, 12 ) );
	s_spawnedResult = CodeGuiLabel( pane, pad, CodeGuiScaleY( 364 ), innerW, lineH, nullptr, L"", FALSE, 12 );
	s_spawnedRowText.clear();
	s_spawnedRowSerial.clear();
}

//-------------------------------------------------------------------------------------------------
static void buildCameraTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int rowH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_ROW_H ), 20 );
	const Int labelW	= CodeGuiScaleX( 200 );
	const Int sliderW	= CodeGuiScaleX( 260 );
	const Int valueW	= CodeGuiScaleX( 70 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );

	Int y = 0;
	for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
	{
		debugMuted( CodeGuiLabel( pane, pad, y, labelW, lineH, nullptr, s_sliderSpecs[i].label, FALSE, 12 ) );

		s_slider[i] = CodeGuiHSlider( pane, pad + labelW, y, sliderW, lineH,
																	s_sliderSpecs[i].idName,
																	s_sliderSpecs[i].minVal, s_sliderSpecs[i].maxVal );

		s_sliderValue[i] = CodeGuiLabel( pane, pad + labelW + sliderW + CodeGuiScaleX( 12 ), y,
																		 valueW, lineH, nullptr, L"0", FALSE, 12 );
		y += rowH;
	}

	y += CodeGuiScaleY( 12 );
	s_buttonCamDefaults = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 130 ), btnH,
																			 "DebugMenu:ButtonCameraDefaults", L"Defaults",
																			 L"Restore the shipped values" );
	s_buttonCamApply = CodeGuiButton( pane, pad + CodeGuiScaleX( 140 ), y, CodeGuiScaleX( 130 ), btnH,
																		"DebugMenu:ButtonCameraApply", L"Apply",
																		L"Apply now and write to Options.ini" );
	s_buttonUncapPitch = CodeGuiButton( pane, pad + CodeGuiScaleX( 280 ), y, CodeGuiScaleX( 150 ), btnH,
																			"DebugMenu:ButtonUncapPitch", L"Uncap pitch: off",
																			L"Camera pitch 5-90 instead of 20-60 (not with another human in the match)" );

	y += CodeGuiScaleY( 36 );
	s_cameraNote = debugMuted( CodeGuiLabel( pane, pad, y, paneW - pad * 2, lineH, nullptr,
															 L"Scroll speed and draw distance are percentages.", FALSE, 12 ) );
}

//-------------------------------------------------------------------------------------------------
// In a multiplayer match the camera heights stay within the wire's range - the
// host's pair, or this machine's clamped to it (GXHostCamera::effectiveLimits) - so a Debug pair past the player's range
// is saved but cannot apply there. Say so on the tab instead of letting Apply look like it did.
// The Debug range also applies to the one human in a multiplayer match (GXHostCamera::debugRangeAllowed),
// and in a game the note says from which Max camera height this map is whole on screen.
static void refreshCameraNote( void )
{
	if( s_cameraNote == nullptr )
		return;
	if( !GXHostCamera::debugRangeAllowed() )
	{
		GadgetStaticTextSetText( s_cameraNote,
			UnicodeString( L"With another human: 100-1000 / 50-300 or host's; pitch 20-60." ) );	// one line at 800x600
		debugTextColor( s_cameraNote, DBG_WARN );	// a cap that overrides Apply is worth seeing
		return;
	}
	const Real whole = ( TheTacticalView != nullptr && TheGameLogic != nullptr && TheGameLogic->isInGame()
		&& !TheGameLogic->isInShellGame() ) ? TheTacticalView->getWholeMapCameraHeightSetting() : 0.0f;
	UnicodeString txt;
	if( whole > 0.0f )
		txt.format( L"Whole map from Max camera height %d on this map.", ( (Int)whole / 100 + 1 ) * 100 );
	else
		txt = L"Scroll speed and draw distance are percentages.";
	GadgetStaticTextSetText( s_cameraNote, txt );
	debugTextColor( s_cameraNote, DBG_MUTED );
}

//-------------------------------------------------------------------------------------------------
static void buildConfigTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( 26 ), 24 );
	const Int fieldH	= CodeGuiAtLeast( CodeGuiScaleY( 22 ), 22 );
	const Int innerW	= paneW - pad * 2;

	Int y = 0;
	debugHeading( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr,
								L"Resolved (read-only): loaded archives and what shadows what", FALSE, 12 ), DBG_TAB_CONFIG );

	y += CodeGuiScaleY( 22 );
	s_listResolved = CodeGuiListbox( pane, pad, y, innerW, CodeGuiScaleY( 140 ),
																	 "DebugMenu:ListResolved", DBG_MAX_REPORT_ROWS, FALSE, TRUE, 10 );

	y += CodeGuiScaleY( 146 );
	s_buttonCfgRefresh = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 130 ), btnH,
																			"DebugMenu:ButtonConfigRefresh", L"Rescan",
																			L"Walk the archives again" );

	y += CodeGuiScaleY( 34 );
	debugHeading( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr,
								L"User preferences (editable): pick a row, edit, Set, then Save", FALSE, 12 ), DBG_TAB_CONFIG );

	y += CodeGuiScaleY( 22 );
	s_listPrefs = CodeGuiListbox( pane, pad, y, innerW, CodeGuiScaleY( 100 ),
																"DebugMenu:ListPrefs", 256, FALSE, TRUE, 10 );

	y += CodeGuiScaleY( 106 );
	s_entryPrefValue = CodeGuiTextEntry( pane, pad, y, CodeGuiScaleX( 300 ), fieldH,
																			 "DebugMenu:EntryPrefValue", 128 );
	s_buttonPrefSet = CodeGuiButton( pane, pad + CodeGuiScaleX( 310 ), y - CodeGuiScaleY( 2 ),
																	 CodeGuiScaleX( 100 ), btnH,
																	 "DebugMenu:ButtonPrefSet", L"Set",
																	 L"Write the value into the live preference map" );
	s_buttonPrefSave = CodeGuiButton( pane, pad + CodeGuiScaleX( 420 ), y - CodeGuiScaleY( 2 ),
																		CodeGuiScaleX( 100 ), btnH,
																		"DebugMenu:ButtonPrefSave", L"Save",
																		L"Write Options.ini to disk" );
}

//-------------------------------------------------------------------------------------------------
static void buildSavesTab( GameWindow *pane, Int paneW )
{
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int lineH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_LINE_H ), 14 );
	const Int btnH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_BTN_H ), 26 );
	const Int fieldH	= CodeGuiAtLeast( CodeGuiScaleY( 22 ), 22 );
	const Int innerW	= paneW - pad * 2;

	Int y = 0;
	debugHeading( CodeGuiLabel( pane, pad, y, innerW, lineH, nullptr, L"Save games", FALSE, 12 ), DBG_TAB_SAVES );

	y += CodeGuiScaleY( 22 );
	s_listSaves = CodeGuiListbox( pane, pad, y, innerW, CodeGuiScaleY( 230 ),
																"DebugMenu:ListSaves", 128, FALSE, TRUE, 10 );

	y += CodeGuiScaleY( 238 );
	debugMuted( CodeGuiLabel( pane, pad, y + CodeGuiScaleY( 2 ), CodeGuiScaleX( 100 ), lineH,
								nullptr, L"Description", FALSE, 12 ) );
	s_entrySaveDesc = CodeGuiTextEntry( pane, pad + CodeGuiScaleX( 110 ), y, CodeGuiScaleX( 320 ), fieldH,
																			"DebugMenu:EntrySaveDesc", 64 );

	y += CodeGuiScaleY( 32 );
	s_buttonSaveRefresh = CodeGuiButton( pane, pad, y, CodeGuiScaleX( 110 ), btnH,
																			 "DebugMenu:ButtonSaveRefresh", L"Refresh",
																			 L"Re-read the save directory" );
	s_buttonSaveLoad = CodeGuiButton( pane, pad + CodeGuiScaleX( 120 ), y, CodeGuiScaleX( 110 ), btnH,
																		"DebugMenu:ButtonSaveLoad", L"Load",
																		L"Load the selected save" );
	s_buttonSaveHere = CodeGuiButton( pane, pad + CodeGuiScaleX( 240 ), y, CodeGuiScaleX( 140 ), btnH,
																		"DebugMenu:ButtonSaveHere", L"Save here",
																		L"Save the running game at this exact point" );
}

//-------------------------------------------------------------------------------------------------
static Bool buildDebugScreen( void )
{
	const Int px = CodeGuiScaleX( DBG_PANEL_X );
	const Int py = CodeGuiScaleY( DBG_PANEL_Y );
	const Int pw = CodeGuiScaleX( DBG_PANEL_W );
	const Int ph = CodeGuiScaleY( DBG_PANEL_H );

	// WIN_STATUS_ABOVE: last draw pass and first hit-test pass, so the overlay sits over the Options
	// sheet in the shell AND over the control bar in a running match.
	s_ruleCount = 0;		// the headings below register their hairlines afresh
	s_root = CodeGuiPanel( nullptr, px, py, pw, ph,
												 DebugMenuSystem, "DebugMenu:Root", WIN_STATUS_ABOVE );
	if( s_root == nullptr )
		return FALSE;

	s_root->winSetInputFunc( DebugMenuInput );		// ESC
	s_rootDraw = s_root->winGetDrawFunc();
	s_root->winSetDrawFunc( debugMenuRootDraw );

	// X and Y are scaled independently, so the two paddings are not interchangeable: on a 16:9
	// backbuffer CodeGuiScaleX(12) and CodeGuiScaleY(12) differ by roughly a factor of two, and
	// mixing them is what makes the footer collide with the content pane.
	const Int pad			= CodeGuiScaleX( DBG_PAD );
	const Int padY		= CodeGuiScaleY( DBG_PAD );
	const Int titleH	= CodeGuiAtLeast( CodeGuiScaleY( DBG_TITLE_H ), 18 );
	const Int tabH		= CodeGuiAtLeast( CodeGuiScaleY( DBG_TAB_H ), 24 );
	const Int tabGap	= CodeGuiScaleX( DBG_TAB_GAP );
	const Int footerH	= CodeGuiAtLeast( CodeGuiScaleY( DBG_FOOTER_BTN_H ), 30 );
	const Int innerW	= pw - pad * 2;

	// All child coordinates are PARENT-relative; winCreate stores m_region relative to the parent.
	debugTextColor( CodeGuiLabel( s_root, pad, padY, innerW, titleH, "DebugMenu:Title", L"DEBUG", TRUE, 16 ),
									CodeGuiGetTheme().accent );

	const Int tabY = CodeGuiScaleY( DBG_TAB_Y );
	const Int tabW = ( innerW - tabGap * ( DBG_TAB_COUNT - 1 ) ) / DBG_TAB_COUNT;
	for( Int i = 0; i < DBG_TAB_COUNT; ++i )
	{
		AsciiString id;
		id.format( "DebugMenu:Tab%d", i );
		s_tabButton[i] = CodeGuiButton( s_root, pad + i * ( tabW + tabGap ), tabY, tabW, tabH,
																		id.str(), s_tabLabels[i] );
		debugStyleTab( s_tabButton[i] );
	}
	// One face for the whole row: each label fitted to its button (nine tabs at 800x600 clipped "Spawned" to "$pawned"),
	// then every tab takes the smallest face any of them needed, so the row reads as one row.
	{
		const Int tabRoom = tabW - CodeGuiAtLeast( CodeGuiScaleX( 8 ), 6 );
		GameFont *rowFont = nullptr;
		for( Int i = 0; i < DBG_TAB_COUNT; ++i )
		{
			if( s_tabButton[i] == nullptr )
				continue;
			CodeGuiFitTextWidth( s_tabButton[i], tabRoom );
			GameFont *font = s_tabButton[i]->winGetFont();
			if( font != nullptr && ( rowFont == nullptr || font->pointSize < rowFont->pointSize ) )
				rowFont = font;
		}
		for( Int i = 0; rowFont != nullptr && i < DBG_TAB_COUNT; ++i )
			if( s_tabButton[i] != nullptr && s_tabButton[i]->winGetFont() != rowFont )
				s_tabButton[i]->winSetFont( rowFont );
	}

	const Int contentY = CodeGuiScaleY( DBG_CONTENT_Y );
	const Int contentH = ph - contentY - footerH - padY * 2;

	// One SEE_THRU container per tab. SEE_THRU suppresses only its own fill, children still draw, and
	// hiding the container hides and un-hit-tests the whole pane in one call. Each pane carries
	// DebugMenuSystem so its children's GBM_/GLM_/GSM_ messages land in the same handler as the
	// root's - gogoGadget* sets owner == the parent you pass, not the screen root.
	for( Int i = 0; i < DBG_TAB_COUNT; ++i )
	{
		AsciiString id;
		id.format( "DebugMenu:Pane%d", i );
		s_tabPanel[i] = CodeGuiPanel( s_root, pad, contentY, innerW, contentH,
																	DebugMenuSystem, id.str(), WIN_STATUS_SEE_THRU );
		if( s_tabPanel[i] == nullptr )
			return FALSE;
	}

	buildStatsTab  ( s_tabPanel[ DBG_TAB_STATS   ], innerW );
	buildPlayersTab( s_tabPanel[ DBG_TAB_PLAYERS ], innerW );
	buildCheatsTab ( s_tabPanel[ DBG_TAB_CHEATS  ], innerW );
	buildSpawnTab  ( s_tabPanel[ DBG_TAB_SPAWN   ], innerW );
	if( s_targetPick[0] != nullptr )
		s_targetPick[0]->winBringToTop();		// its open list hangs over the search field and the template list
	buildPowersTab ( s_tabPanel[ DBG_TAB_POWERS  ], innerW );
	buildSpawnedTab( s_tabPanel[ DBG_TAB_SPAWNED ], innerW );
	buildCameraTab ( s_tabPanel[ DBG_TAB_CAMERA  ], innerW );
	buildConfigTab ( s_tabPanel[ DBG_TAB_CONFIG  ], innerW );
	buildSavesTab  ( s_tabPanel[ DBG_TAB_SAVES   ], innerW );

	// A sensible default so "Give cash" does something useful on the first tap, and so an empty field
	// is a deliberate act rather than the initial state. cheatCashAmount() falls back to the same
	// number if it is cleared.
	if( s_entryCashAmount )
		GadgetTextEntrySetText( s_entryCashAmount, UnicodeString( L"10000" ) );

	s_buttonBack = CodeGuiButton( s_root,
																pw - pad - CodeGuiScaleX( DBG_FOOTER_BTN_W ),
																ph - padY - footerH,
																CodeGuiScaleX( DBG_FOOTER_BTN_W ), footerH,
																"DebugMenu:ButtonBack", L"Back", L"Close the debug screen" );

	return TRUE;
}

//-------------------------------------------------------------------------------------------------
// PUBLIC API /////////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
void DebugMenuOpen( void )
{
	if( TheWindowManager == nullptr )
		return;

	if( s_layout != nullptr )		// already open - just raise it
	{
		s_layout->hide( FALSE );
		s_layout->bringForward();
		TheWindowManager->winSetFocus( s_root );
		return;
	}

	if( s_pref == nullptr )
		s_pref = NEW OptionPreferences;

	if( buildDebugScreen() == FALSE )
	{
		if( s_root )
			TheWindowManager->winDestroy( s_root );
		nullifyControls();
		return;
	}

	s_layout = CodeGuiMakeLayout( s_root );
	if( s_layout == nullptr )
	{
		TheWindowManager->winDestroy( s_root );
		nullifyControls();
		return;
	}

	loadSlidersFromPrefs();
	// Re-open on the tab you were last on, not always on Stats.
	//
	// s_activeTab is file-scope and already survives the screen being torn down - the state was
	// there all along, and this one line threw it away on every open. It starts at DBG_TAB_STATS,
	// so a fresh session is unchanged.
	//
	// Safe as a RESTORE, which is the rule that matters here: selectTab only shows and hides panes,
	// enables the tab buttons, and lazily populates a list the pane is about to display. It applies
	// nothing, spawns nothing and saves nothing, so re-entering on Cheats or Spawn cannot take an
	// action on the user's behalf. Its range check also makes a bad value harmless.
	selectTab( s_activeTab );
	DebugMenuUpdate();

	s_layout->hide( FALSE );
	s_layout->bringForward();

	// The line the old Extras screen never had. Without it winProcessKey has no m_keyboardFocus and
	// ESC can never reach DebugMenuInput. The root has no WIN_STATUS_NO_FOCUS and DebugMenuSystem
	// answers GWM_INPUT_FOCUS, so this actually sticks.
	TheWindowManager->winSetFocus( s_root );
}

//-------------------------------------------------------------------------------------------------
void DebugMenuClose( void )
{
	if( s_layout == nullptr )
		return;

	// Deferred winDestroy all the way down, so this is safe from inside one of our own handlers.
	CodeGuiDestroyLayout( s_layout );
	nullifyControls();

	if( s_pref )
	{
		delete s_pref;
		s_pref = nullptr;
	}

	// Hand the keyboard back. Nothing else will: winSetFocus leaves m_keyboardFocus null once the
	// focused window is destroyed. A null result here is fine, it just clears focus.
	if( TheWindowManager )
	{
		GameWindow *opts = TheWindowManager->winGetWindowFromId(
			nullptr, (Int)TheNameKeyGenerator->nameToKey( "OptionsMenu.wnd:OptionsMenuParent" ) );
		TheWindowManager->winSetFocus( opts );
	}
}

//-------------------------------------------------------------------------------------------------
Bool DebugMenuIsOpen( void )
{
	return s_layout != nullptr;
}

//-------------------------------------------------------------------------------------------------
void DebugMenuToggle( void )
{
	if( DebugMenuIsOpen() )
		DebugMenuClose();
	else
		DebugMenuOpen();
}

//-------------------------------------------------------------------------------------------------
// CALLBACKS //////////////////////////////////////////////////////////////////////////////////////
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static WindowMsgHandledType DebugMenuSystem( GameWindow *window, UnsignedInt msg,
																						 WindowMsgData mData1, WindowMsgData mData2 )
{
	switch( msg )
	{
		// ------------------------------------------------------------------------------------------
		case GWM_DESTROY:
		{
			// GameWindowManager::reset() runs winDestroyAll() without calling DebugMenuClose, which would leave
			// s_layout and ~30 control pointers dangling. Full teardown inside a destroy is safe: winDestroy returns early.
			if( window == s_root )
			{
				nullifyControls();
				CodeGuiDestroyLayout( s_layout );		// idempotent here; also nulls s_layout
				if( s_pref )
				{
					delete s_pref;
					s_pref = nullptr;
				}
			}
			return MSG_HANDLED;
		}

		// ------------------------------------------------------------------------------------------
		case GWM_INPUT_FOCUS:
		{
			// Mandatory. winSetFocus walks up asking each window whether it wants focus and resets
			// m_keyboardFocus to null if nobody says yes.
			if( mData1 == TRUE )
				*(Bool *)mData2 = TRUE;
			return MSG_HANDLED;
		}

		// ------------------------------------------------------------------------------------------
		case GBM_SELECTED:
		{
			GameWindow *control = (GameWindow *)mData1;

			// FIRST, before anything compares this control against one of ours. The search field's
			// clear button is code-created and belongs to the field, not to this screen; offering the
			// message to the field up here is what keeps it out of the comparisons below. Returns TRUE
			// only when it was in fact that button.
			if( s_spawnSearch.handleSystemMsg( msg, control ) )
				return MSG_HANDLED;

			if( control != nullptr && control == s_buttonPlUp )
			{
				scrollPlayersTab( -1 );
				return MSG_HANDLED;
			}
			if( control != nullptr && control == s_buttonPlDown )
			{
				scrollPlayersTab( 1 );
				return MSG_HANDLED;
			}

			for( Int i = 0; i < DBG_TAB_COUNT; ++i )
			{
				if( control == s_tabButton[i] )
				{
					selectTab( i );
					return MSG_HANDLED;
				}
			}

			if( control == s_buttonBack )
			{
				DebugMenuClose();
				return MSG_HANDLED;
			}
			// GeneralsX: the Powers tab's rows, level buttons, general picker and switch; the Spawned tab's two buttons.
			for( Int i = 0; control != nullptr && i < s_powerButtonCount; ++i )
			{
				for( Int k = -1; k < DBG_POWER_LEVELS; ++k )
				{
					if( control == ( k < 0 ? s_powerButton[i] : s_powerLevelButton[i][k] ) )
					{
						armPower( i, k );		// closes the menu: return before touching anything of it
						return MSG_HANDLED;
					}
				}
			}
			for( Int f = 0; control != nullptr && f < DBG_POWER_FACTIONS; ++f )
			{
				if( control != s_powerFactionButton[f] )
					continue;
				for( Int g = 0; g < (Int)s_powerGenerals.size(); ++g )
					if( s_powerGenerals[g].faction == f )
					{
						s_powerGeneral = g;		// the faction's own general: listed first
						break;
					}
				fillPowerRows();
				refreshPowersTab();
				return MSG_HANDLED;
			}
			for( Int g = 0; control != nullptr && g < (Int)s_powerGenerals.size() && g < DBG_MAX_GENERALS; ++g )
			{
				if( control != s_powerGeneralButton[g] )
					continue;
				s_powerGeneral = g;
				fillPowerRows();
				refreshPowersTab();
				return MSG_HANDLED;
			}
			if( control == s_buttonPowerAs )
			{
				s_powerAsNeutral = !s_powerAsNeutral;
				GadgetButtonSetText( s_buttonPowerAs, s_powerAsNeutral ? UnicodeString( L"As: Neutral" ) : UnicodeString( L"As: picked player" ) );
				refreshPowersTab();
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnedRemove )
			{
				Int sel = -1;
				GadgetListBoxGetSelected( s_listSpawned, &sel );
				if( sel >= 0 && sel < (Int)s_spawnedRowSerial.size() )
					removeSpawned( s_spawnedRowSerial[ sel ] );
				else if( s_spawnedResult )
					GadgetStaticTextSetText( s_spawnedResult, UnicodeString( L"Pick a row first." ) );
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnedRemoveMine )
			{
				removeSpawned( 0 );
				return MSG_HANDLED;
			}
			// All of these append to TheMessageStream and return. None of them touch logic state directly, which is why none of them is gated to single-player. The one exception is the radar force, which is pure presentation on this machine and is therefore gated on debugClientToolsAllowed() and on debugOthersRefusal() (toggleForceRadar).
			if( control == s_buttonGiveCash )
			{
				gxGiveMoney();
				return MSG_HANDLED;
			}
			if( control == s_buttonSetCash )
			{
				gxSetMoney();
				return MSG_HANDLED;
			}
			if( control == s_buttonReveal )
			{
				gxRevealMap( TRUE );
				return MSG_HANDLED;
			}
			if( control == s_buttonUnreveal )
			{
				gxRevealMap( FALSE );
				return MSG_HANDLED;
			}
			if( control == s_buttonRevealStealth )
			{
				gxRevealStealth( TRUE );
				return MSG_HANDLED;
			}
			if( control == s_buttonHideStealth )
			{
				gxRevealStealth( FALSE );
				return MSG_HANDLED;
			}
			if( control == s_buttonForceRadar )
			{
				toggleForceRadar();
				return MSG_HANDLED;
			}
			if( control == s_buttonKillPlayer )
			{
				gxKillPlayer( TRUE );			// hand the assets to a living mutual ally, like surrender
				return MSG_HANDLED;
			}
			if( control == s_buttonKillUnits )
			{
				gxKillObjects( FALSE );
				return MSG_HANDLED;
			}
			if( control == s_buttonKillAll )
			{
				gxKillObjects( TRUE );
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawn )
			{
				armSpawn();		// closes the menu: return before touching anything of it
				return MSG_HANDLED;
			}
			// The three deletes differ only in which of the handler's two sentinels they use.
			if( control == s_buttonSpawnDelete )
			{
				gxDeleteObjects( FALSE, FALSE );		// picked type, Count of them
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnDeleteType )
			{
				gxDeleteObjects( FALSE, TRUE );			// picked type, all of them
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnDeleteAll )
			{
				gxDeleteObjects( TRUE, TRUE );			// every type, all of them
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnScope )
			{
				s_spawnShowAll = !s_spawnShowAll;
				GadgetButtonSetText( control, s_spawnShowAll
					? UnicodeString( L"Show: all" ) : UnicodeString( L"Show: spawnable" ) );
				repopulateSpawnList();
				return MSG_HANDLED;
			}
			// The count ladder is clamped at both ends rather than wrapping: "+" past the top must not
			// silently drop the user back to 1 when the number they wanted was 50.
			if( control == s_buttonSpawnCountDown )
			{
				if( s_spawnCountIdx > 0 )
					--s_spawnCountIdx;
				refreshSpawnCountLabel();
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnCountUp )
			{
				if( s_spawnCountIdx < DBG_NUM_SPAWN_COUNTS - 1 )
					++s_spawnCountIdx;
				refreshSpawnCountLabel();
				return MSG_HANDLED;
			}
			// Veterancy WRAPS, unlike the count: it is a four-item cycle with no natural extreme, and
			// two buttons that go dead at the ends of a four-item list read as broken.
			if( control == s_buttonSpawnVetPrev )
			{
				s_spawnVet = ( s_spawnVet <= (Int)LEVEL_FIRST ) ? (Int)LEVEL_LAST : s_spawnVet - 1;
				refreshSpawnVetLabel();
				return MSG_HANDLED;
			}
			if( control == s_buttonSpawnVetNext )
			{
				s_spawnVet = ( s_spawnVet >= (Int)LEVEL_LAST ) ? (Int)LEVEL_FIRST : s_spawnVet + 1;
				refreshSpawnVetLabel();
				return MSG_HANDLED;
			}
			// The four frame pacing steps call the same two CommandXlat functions the MSG_META_* key
			// handlers do rather than poking TheFramePacer, so button and key cannot drift apart: the
			// enable-flag toggle, the render-cap ceiling and the network refusal stay in one place.
			// The readout is refreshed here rather than waiting for the next 250ms tick, so a tap
			// reads as having done something even when the step lands on the same preset.
			if( control == s_buttonRenderFpsDown )
			{
				changeMaxRenderFps( FpsValueChange_Decrease );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonRenderFpsUp )
			{
				changeMaxRenderFps( FpsValueChange_Increase );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonLogicFpsDown )
			{
				changeLogicTimeScale( FpsValueChange_Decrease );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonLogicFpsUp )
			{
				changeLogicTimeScale( FpsValueChange_Increase );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonFastForwardDown )
			{
				changeFastForward( FpsValueChange_Decrease );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonFastForwardUp )
			{
				changeFastForward( FpsValueChange_Increase );
				refreshFpsReadout();
				return MSG_HANDLED;
			}
			if( control == s_buttonCamDefaults )
			{
				setSliderDefaults();
				return MSG_HANDLED;
			}
			if( control == s_buttonCamApply )
			{
				applySlidersToPrefs();
				refreshPrefList();
				return MSG_HANDLED;
			}
			if( control == s_buttonUncapPitch )
			{
				s_uncapPitch = !s_uncapPitch;
				if( setPitchSliderRange( s_uncapPitch ) )
					s_pitchEdit = PITCH_MOVED;	// pinned into 20-60: Apply writes what the slider now shows
				refreshUncapPitchLabel();
				refreshSliderValueLabel( 2 );
				return MSG_HANDLED;
			}
			if( control == s_buttonCfgRefresh )
			{
				refreshResolvedConfig();
				refreshPrefList();
				return MSG_HANDLED;
			}
			if( control == s_buttonPrefSet )
			{
				applyPrefEdit();
				return MSG_HANDLED;
			}
			if( control == s_buttonPrefSave )
			{
				if( s_pref )
					s_pref->write();
				return MSG_HANDLED;
			}
			if( control == s_buttonSaveRefresh )
			{
				refreshSaveList();
				return MSG_HANDLED;
			}
			if( control == s_buttonSaveLoad )
			{
				doLoadSelectedSave();
				return MSG_HANDLED;
			}
			if( control == s_buttonSaveHere )
			{
				doSaveHere();
				return MSG_HANDLED;
			}
			break;
		}

		// ------------------------------------------------------------------------------------------
		case GSM_SLIDER_TRACK:
		case GSM_SLIDER_DONE:
		{
			GameWindow *control = (GameWindow *)mData1;
			for( Int i = 0; i < DBG_NUM_SLIDERS; ++i )
			{
				if( control == s_slider[i] )
				{
					refreshSliderValueLabel( i );
					if( i == 2 )
						s_pitchEdit = PITCH_MOVED;	// a move the player made, see applySlidersToPrefs
					return MSG_HANDLED;
				}
			}
			break;
		}

		// ------------------------------------------------------------------------------------------
		// ------------------------------------------------------------------------------------------
		// The Spawn / Powers target drop-downs: one pick for every tab (debugTargetPicked).
		case GCM_SELECTED:
		{
			GameWindow *control = (GameWindow *)mData1;
			if( control != nullptr && ( control == s_targetPick[0] || control == s_targetPick[1] ) )
			{
				debugTargetPicked( control );
				return MSG_HANDLED;
			}
			break;
		}

		// ------------------------------------------------------------------------------------------
		case GLM_SELECTED:
		case GLM_DOUBLE_CLICKED:
		{
			GameWindow *control = (GameWindow *)mData1;
			if( control == s_listPrefs )
			{
				onPrefRowSelected();
				return MSG_HANDLED;
			}
			if( control == s_listCheatTarget )
			{
				// Update the readout on the tap rather than up to 250ms later, so picking a row reads as
				// having done something. The tally is whatever the last tick measured, which is exactly
				// what the row would have shown anyway. The drop-downs on Spawn and Powers follow.
				refreshCheatTargetInfo();
				debugTargetPickersSync();
				return MSG_HANDLED;
			}
			if( control == s_listSpawnTemplate )
			{
				onSpawnRowSelected();
				return MSG_HANDLED;
			}
			if( control == s_listSaves && msg == GLM_DOUBLE_CLICKED )
			{
				doLoadSelectedSave();
				return MSG_HANDLED;
			}
			break;
		}

		// ------------------------------------------------------------------------------------------
		// GadgetTextEntryInput posts these to the entry's OWNER - which gogoGadgetTextEntry set to the
		// pane we passed as parent, so they arrive here - on every accepted character and on Return.
		// This is the only route the search field has to notice typing. Anything that is not its entry
		// falls through to MSG_IGNORED, which is what the cash, pref and save-description fields want:
		// they are read at press time, not tracked.
		case GEM_UPDATE_TEXT:
		case GEM_EDIT_DONE:
		{
			if( s_spawnSearch.handleSystemMsg( msg, (GameWindow *)mData1 ) )
				return MSG_HANDLED;
			break;
		}

		default:
			break;
	}

	return MSG_IGNORED;
}

//-------------------------------------------------------------------------------------------------
static WindowMsgHandledType DebugMenuInput( GameWindow *window, UnsignedInt msg,
																						WindowMsgData mData1, WindowMsgData mData2 )
{
	if( msg == GWM_CHAR )
	{
		const UnsignedByte key		= (UnsignedByte)mData1;
		const UnsignedByte state	= (UnsignedByte)mData2;

		if( key == KEY_ESC )
		{
			if( BitIsSet( state, KEY_STATE_UP ) )
				DebugMenuClose();
			return MSG_HANDLED;
		}

		// Swallow every other key too. The overlay owns the keyboard while it is up, and the
		// in-game hotkeys underneath would otherwise fire from typing into the spawn field.
		return MSG_HANDLED;
	}

	// A target drop-down's list is open: let GWM_MOUSE_POS through. The window manager closes its "lone window" (the open
	// list) whenever a mouse message is HANDLED by a window outside it, and neither the arrow button nor the list handles
	// mouse motion, so our claim below would close the list on the first move (-A). The cursor
	// concern below does not apply while a list is dropped over the panel.
	if( msg == GWM_MOUSE_POS )
		for( Int k = 0; k < 2; ++k )
		{
			GameWindow *list = ( s_targetPick[k] != nullptr ) ? GadgetComboBoxGetListBox( s_targetPick[k] ) : nullptr;
			if( list != nullptr && !list->winIsHidden() )
				return MSG_IGNORED;
		}

	// Consume mouse input: WIN_STATUS_ABOVE only wins the hit-test, so MSG_IGNORED let taps reach the world.
	// GWM_MOUSE_POS must be claimed too, or the cursor changes shape over units hidden behind the panel.
	switch( msg )
	{
		case GWM_LEFT_DOWN:
		case GWM_LEFT_UP:
		case GWM_LEFT_DRAG:
		case GWM_LEFT_DOUBLE_CLICK:
		case GWM_MIDDLE_DOWN:
		case GWM_MIDDLE_UP:
		case GWM_MIDDLE_DRAG:
		case GWM_MIDDLE_DOUBLE_CLICK:
		case GWM_RIGHT_DOWN:
		case GWM_RIGHT_UP:
		case GWM_RIGHT_DRAG:
		case GWM_RIGHT_DOUBLE_CLICK:
		case GWM_MOUSE_POS:
		case GWM_MOUSE_ENTERING:
		case GWM_MOUSE_LEAVING:
		case GWM_WHEEL_UP:
		case GWM_WHEEL_DOWN:
			if( s_activeTab == DBG_TAB_PLAYERS && ( msg == GWM_WHEEL_UP || msg == GWM_WHEEL_DOWN ) )
				scrollPlayersTab( msg == GWM_WHEEL_UP ? -1 : 1 );
			return MSG_HANDLED;

		default:
			break;
	}

	return MSG_IGNORED;
}
