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

// FILE: GXEarthSkirmish.cpp //////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 EARTH SKIRMISH: see GXEarthSkirmish.h. Four parts: the main menu's button;
// the settings and the match's map entry; the skirmish screen's own gadgets; SELECT PLACE (the picker) and the waiting
// panel while the world server prepares the match. The arena, its picture and where a base fits come from the world server
// (GXWorldStream.h, GXArena; protocol 14).
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameClient/GXEarthSkirmish.h"

#include "Common/GameCommon.h"
#include "Common/GlobalData.h"
#include "Common/NameKeyGenerator.h"
#include "Common/PlayerTemplate.h"
#include "Common/QuotedPrintable.h"
#include "Common/UserPreferences.h"
#include "GameClient/ClientInstance.h"
#include "GameClient/ClientRandomValue.h"
#include "GameClient/CodeGui.h"
#include "GameClient/Color.h"
#include "GameClient/Display.h"
#include "GameClient/DisplayString.h"
#include "GameClient/DisplayStringManager.h"
#include "GameClient/Gadget.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetPushButton.h"
#include "GameClient/GadgetStaticText.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameWindow.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GameWindowTransitions.h"
#include "GameClient/GXWorldStream.h"
#include "GameClient/Image.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/MapUtil.h"
#include "GameClient/MessageBox.h"
#include "GameClient/Shell.h"
#include "GameNetwork/GameInfo.h"

#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

// SkirmishGameOptionsMenu.cpp: the screen follows the match's map and the slots
extern void skirmishPositionStartSpots();
extern void skirmishUpdateSlotList();
// GXWorldExploreMenu.cpp: the look the player chose there (haze, clouds, trees, the dev switches)
extern const GXWorldSettings &GXWorldExploreSettings();

namespace
{

const Int kMostStarts = 12;									// as the world server (skirmish.py, MOST)
const Int kWindows[] = { 7, 11, 13, 17, 21, 25, 31 };		// the arena's sizes it knows (TARGET_M)
const WideChar *const kWindowNames[] = { L"1.1 KM", L"1.8 KM", L"2.1 KM", L"2.7 KM", L"3.4 KM", L"4.0 KM", L"5.0 KM" };
const Int kSizesInRow = 4;
const Int kWants[] = { 2, 3, 4, 5, 6, 8, 10, 12 };			// SUGGEST's numbers (any other one: click a start more, or one away)
const Real kChunkUnits = 640.0f;									// 64 cells of 10 units: 160 m
const Real kUnitsPerMetre = 4.0f;
const Real kBaseSide = 260.0f * kUnitsPerMetre;		// a base's square (skirmish.py, PAD), for a saved arena's picture

typedef std::vector<GXArenaPoint> Starts;

/// A match's place: what is played, or what the picker is at
struct Choice
{
	Bool chosen;
	GXWorldPlace place;
	Int window, cx0, cy0;
	Starts starts;						///< map units from the arena's corner
	Starts docks;							///< each start's supply dock, once the server said where
	Int mine;									///< the player's start
	AsciiString saved;				///< (12/12/2026) its map among the player's own (SAVE ARENA): played from there, no server. Empty: the server makes it
	AsciiString savedName;		///< ... and that map's name (the settings' file)
	Choice() : chosen(FALSE), window(13), cx0(0), cy0(0), mine(0) { place.lat = place.lon = 0.0; }
	Real side() const { return window * kChunkUnits; }
};

Bool s_earth = FALSE;										///< the skirmish screen is ours
Choice s_choice;
Int s_startView = GXWorldSettings::START_COMMANDER;
Int s_worldView = GXWorldSettings::VIEW_REVEALED;
Int s_timeOfDay = 2;

// ---- the main menu
GameWindow *s_menuTemplate = nullptr, *s_menuButton = nullptr;

// ---- the skirmish screen
GameWindow *s_lobby = nullptr;
GameWindow *s_startAs = nullptr, *s_fog = nullptr, *s_time = nullptr;
GameWindow *s_line[4] = {};							///< the lines beside them
GameWindow *s_honour[11] = {};					///< the battle honours, kept hidden (the screen's fade shows windows by name)
Bool s_askedForLobby = FALSE;						///< the saved place's arena was asked for, for the preview
Int s_lobbySerial = -1, s_lobbyCheck = -1;
GameWindow *s_keep = nullptr;						///< SAVE ARENA
Bool s_go = FALSE;											///< PLAY GAME of a saved arena: nothing to prepare

// ---- (17/12/2026) SKIRMISH from the world: its match comes here, is played, and the player goes back into the world
Int s_world = 0;												///< 0 none, 1 to the screen, 2 its slots to fill, 3 handed over, 4 back from the match
Bool s_worldStarted = FALSE;						///< PLAY GAME went through
Choice s_worldChoice;
Int s_worldAi = 1;
Bool s_worldLobby = FALSE;

//-------------------------------------------------------------------------------------------------
GameWindow *stockWindow(const char *name)
{
	AsciiString full;
	full.format("SkirmishGameOptionsMenu.wnd:%s", name);
	return TheWindowManager->winGetWindowFromId(s_lobby, TheNameKeyGenerator->nameToKey(full));
}

/// A stock gadget to another place of the 800 x 600 layout
void moveTo(GameWindow *w, Int loX, Int loY, Int hiX, Int hiY)
{
	if (w == nullptr) return;
	Int x, y, width, height, px = 0, py = 0;
	CodeGuiMapAuthoredRect(loX, loY, hiX, hiY, &x, &y, &width, &height);
	if (w->winGetParent() != nullptr) w->winGetParent()->winGetScreenPosition(&px, &py);
	w->winSetPosition(x - px, y - py);
	w->winSetSize(width, height);
}

UnicodeString shortName(const GXWorldPlace &place)
{
	std::wstring name(place.name.str());
	const size_t comma = name.find(L',');
	if (comma != std::wstring::npos) name.resize(comma);
	return UnicodeString(name.c_str());
}

Bool samePlace(const GXWorldPlace &a, const GXWorldPlace &b) { return a.lat == b.lat && a.lon == b.lon; }

/// The stream holds this choice's arena (its picture can be shown)
Bool arenaIs(const Choice &c)
{
	if (TheWorldStream == nullptr || !c.chosen || !c.saved.isEmpty()) return FALSE;
	const GXArena &a = TheWorldStream->getArena();
	return a.valid && a.window == c.window && a.cx0 == c.cx0 && a.cy0 == c.cy0 && samePlace(a.place, c.place);
}

Real apart(const GXArenaPoint &a, const GXArenaPoint &b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)); }

// ------------------------------------------------------------------------------------------------ the match's map
AsciiString mapOf(Int window)
{
	AsciiString path;
	path.format("Maps\\WorldExploration%dS\\WorldExploration%dS.map", window, window);		// GXWorldStream::getBaseMapPath
	return path;
}

void forgetMap();

/// What GameInfo::setMap takes: a saved arena's own map, else the one the server writes
AsciiString matchMap() { return s_choice.saved.isEmpty() ? mapOf(s_choice.window) : s_choice.saved; }

/// A saved arena as a choice. FALSE: the map has none, or not one of these sizes
Bool choiceOf(const AsciiString &map, Choice *c)
{
	GXPackedArena a;
	if (TheWorldStream == nullptr || !TheWorldStream->readPackedArena(map, &a)) return FALSE;
	Bool known = FALSE;
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) known = known || kWindows[i] == a.window;
	if (!known || a.starts.size() < 2 || a.starts.size() > (size_t)kMostStarts) return FALSE;
	*c = Choice();
	c->chosen = TRUE;
	c->place = a.place;
	c->window = a.window;
	c->cx0 = a.cx0; c->cy0 = a.cy0;
	c->starts = a.starts;
	c->docks = a.docks;
	c->saved = map;
	c->savedName = a.name;
	return TRUE;
}

/// The map's entry among the game's maps: its players, starts and docks (the file itself comes with PLAY GAME)
void enterMap()
{
	if (TheMapCache == nullptr) return;
	if (!s_choice.saved.isEmpty()) {		// (it has its own, as every map of the player's)
		forgetMap();
		return;
	}
	const AsciiString path = mapOf(s_choice.window);
	AsciiString key = path;
	key.toLower();
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) {
		AsciiString other = mapOf(kWindows[i]);
		other.toLower();
		if (other != key) TheMapCache->erase(other);
	}
	MapMetaData &md = (*TheMapCache)[key];
	md.m_displayName = UnicodeString(L"No place yet");
	if (s_choice.chosen)
		md.m_displayName.format(L"%ls, %.1f km", shortName(s_choice.place).str(), s_choice.window * 0.16f);
	md.m_extent.lo.x = md.m_extent.lo.y = md.m_extent.lo.z = 0.0f;
	md.m_extent.hi.x = md.m_extent.hi.y = s_choice.side();
	md.m_extent.hi.z = 0.0f;
	md.m_numPlayers = s_choice.chosen ? (Int)s_choice.starts.size() : 0;
	md.m_isMultiplayer = TRUE;
	md.m_isOfficial = TRUE;
	md.m_doesExist = TRUE;
	md.m_filesize = 0;
	md.m_CRC = 0;
	md.m_timestamp.m_lowTimeStamp = md.m_timestamp.m_highTimeStamp = 0;
	md.m_waypoints.clear();
	for (Int i = 0; i < md.m_numPlayers; ++i) {
		AsciiString name;
		name.format("Player_%d_Start", i + 1);
		Coord3D at = { s_choice.starts[i].x, s_choice.starts[i].y, 0.0f };
		md.m_waypoints[name] = at;
	}
	md.m_waypoints.m_numStartSpots = md.m_numPlayers;
	md.m_supplyPositions.clear();
	md.m_techPositions.clear();
	for (size_t i = 0; i < s_choice.docks.size(); ++i) {
		Coord3D at = { s_choice.docks[i].x, s_choice.docks[i].y, 0.0f };
		md.m_supplyPositions.push_back(at);
	}
	md.m_fileName = path;
	md.m_filePathOnDisk = path;
}

/// Gone from the game's maps: the stock screens list them
void forgetMap()
{
	if (TheMapCache == nullptr) return;
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) {
		AsciiString key = mapOf(kWindows[i]);
		key.toLower();
		TheMapCache->erase(key);
	}
}

/// gxMapPreviewOf (MapUtil.h): the arena from above is the match's map picture, here and on the load screen
Image *previewOf(const AsciiString &mapName)
{
	if (!s_earth || TheWorldStream == nullptr || !s_choice.saved.isEmpty() || mapName.compareNoCase(mapOf(s_choice.window)) != 0) return nullptr;
	return arenaIs(s_choice) ? TheWorldStream->getArenaImage(FALSE) : nullptr;
}

// ------------------------------------------------------------------------------------------------ the screen's look
void setLine(Int i, const UnicodeString &text)
{
	if (s_line[i] != nullptr && GadgetStaticTextGetText(s_line[i]) != text) GadgetStaticTextSetText(s_line[i], text);
}

void showOptions()
{
	static const WideChar *const viewNames[] = { L"START AS: COMMANDER", L"START AS: THIRD PERSON", L"START AS: FIRST PERSON" };
	static const WideChar *const fogNames[] = { L"FOG OF WAR: OFF", L"FOG OF WAR: ON", L"FOG OF WAR: ON, MAP BLACK" };
	static const WideChar *const timeNames[] = { L"TIME: THE MAP'S OWN", L"TIME: MORNING", L"TIME: AFTERNOON", L"TIME: EVENING", L"TIME: NIGHT" };
	if (s_startAs != nullptr) GadgetButtonSetText(s_startAs, UnicodeString(viewNames[s_startView]));
	if (s_fog != nullptr) GadgetButtonSetText(s_fog, UnicodeString(fogNames[s_worldView]));
	if (s_time != nullptr) GadgetButtonSetText(s_time, UnicodeString(timeNames[s_timeOfDay]));
	setLine(0, UnicodeString(s_startView == GXWorldSettings::START_COMMANDER ? L"Commander: the camera above your base, as always." :
		s_startView == GXWorldSettings::START_THIRD ? L"Third person: you begin in a light vehicle of your army, seen from behind (keyboard and mouse)." :
		L"First person: you begin in a light vehicle of your army, through its own eyes (keyboard and mouse)."));
	setLine(1, UnicodeString(L"In the match: V plays the selected unit, V again changes the view."));
	setLine(2, UnicodeString(L"Click a number on the map to change who starts there."));
	if (s_keep != nullptr) {
		GadgetButtonSetText(s_keep, UnicodeString(s_choice.saved.isEmpty() ? L"SAVE ARENA" : L"ARENA SAVED"));
		s_keep->winEnable(s_choice.chosen && s_choice.saved.isEmpty());
	}
}

/// What the world server does, for the screen's last line
void showServer()
{
	UnicodeString text;
	if (!s_choice.saved.isEmpty())
		text = UnicodeString(L"A saved arena: it is played from your maps, the world server is not needed.");
	else if (TheWorldStream == nullptr || TheWorldStream->getState() == GXWorldStreamInterface::STATE_OFFLINE)
		text = UnicodeString(L"The world server is not running. Start the game with \"Play OpenWorld.cmd\".");
	else if (!s_choice.chosen)
		text = UnicodeString(L"Press SELECT PLACE and choose where on Earth to fight.");
	else if (!arenaIs(s_choice))
		text = TheWorldStream->getArenaStatus();
	setLine(3, text);
}

void refreshLobby()
{
	if (s_lobby == nullptr || TheSkirmishGameInfo == nullptr) return;
	enterMap();
	TheSkirmishGameInfo->setMap(matchMap());
	const MapMetaData *md = s_choice.saved.isEmpty() || TheMapCache == nullptr ? nullptr : TheMapCache->findMap(s_choice.saved);
	TheSkirmishGameInfo->setMapCRC(md != nullptr ? md->m_CRC : 0);
	TheSkirmishGameInfo->setMapSize(md != nullptr ? md->m_filesize : 0);
	TheSkirmishGameInfo->getSlot(0)->setMapAvailability(TRUE);
	skirmishPositionStartSpots();
	skirmishUpdateSlotList();
	showOptions();
}

/// The place's starts given out: the player his own, an opponent on each of the others
void playersToStarts()
{
	GameInfo *game = TheSkirmishGameInfo;
	if (game == nullptr) return;
	const Int n = (Int)s_choice.starts.size();
	const Bool watches = game->getSlot(0)->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER;
	game->getSlot(0)->setStartPos(watches ? -1 : s_choice.mine);
	Int next = 0;
	for (Int i = 1; i < MAX_SLOTS; ++i) {
		GameSlot *slot = game->getSlot(i);
		if (slot == nullptr) continue;
		if (i >= n) {
			slot->setState(SLOT_CLOSED);
			slot->setStartPos(-1);
			continue;
		}
		if (!slot->isAI()) slot->setState(SLOT_MED_AI);
		if (!watches && next == s_choice.mine) ++next;
		slot->setStartPos(next++);
	}
}

/// The player's start: the one he took, or a free one drawn now - the world is prepared round it. -1: he watches
Int drawStart()
{
	GameSlot *me = TheSkirmishGameInfo->getSlot(0);
	if (me->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER) return -1;
	Int mine = me->getStartPos();
	if (mine >= 0 && mine < (Int)s_choice.starts.size()) return mine;
	std::vector<Int> free;
	for (Int p = 0; p < (Int)s_choice.starts.size(); ++p) {
		Bool taken = FALSE;
		for (Int i = 1; i < MAX_SLOTS; ++i) {
			const GameSlot *slot = TheSkirmishGameInfo->getConstSlot(i);
			taken = taken || (slot != nullptr && slot->isAI() && slot->getStartPos() == p);
		}
		if (!taken) free.push_back(p);
	}
	mine = free.empty() ? 0 : free[GameClientRandomValue(0, (Int)free.size() - 1)];
	me->setStartPos(mine);
	return mine;
}

// ------------------------------------------------------------------------------------------------ SELECT PLACE
struct Picker
{
	GameWindow *panel, *entry, *search, *list, *map, *status, *back, *use, *less, *suggest, *more, *clear, *own;
	GameWindow *size[ARRAY_SIZE(kWindows)];
	DisplayString *number[kMostStarts], *note;
	Choice at;
	Int want;											///< SUGGEST's number of starts
	Bool pending, keep;						///< an arena is asked for; the starts stay where they are if they can
	Bool failed, checked;					///< the last one failed; the server has said how the starts are
	Int arenaSerial, checkSerial, searchSerial;
	Bool filling;									///< the list is being filled: its selection is not the player's
	Int press;										///< the start the button went down on, -1 the ground, -2 none
	Bool dragged;
	Int pressX, pressY;
	Bool hover, ghost;
	GXArenaPoint ghostAt;					///< where a click would put a start
	Int panX, panY;							///< the map dragged: its picture so many pixels off its frame (until the new arena is here)
	Bool right;								///< the right button drags it
	Bool wantsMore;							///< the server found fewer starts than were asked for
	UnicodeString said;						///< the status line as it is
	std::vector<AsciiString> saved;		///< the saved arenas' maps: the list's rows under the places found
	Picker() { clearAll(); }
	void clearAll()
	{
		panel = entry = search = list = map = status = back = use = less = suggest = more = clear = own = nullptr;
		for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) size[i] = nullptr;
		for (Int i = 0; i < kMostStarts; ++i) number[i] = nullptr;
		note = nullptr;
		want = 2;
		pending = keep = failed = checked = filling = dragged = hover = ghost = FALSE;
		arenaSerial = checkSerial = searchSerial = -1;
		press = -2;
		pressX = pressY = panX = panY = 0;
		right = wantsMore = FALSE;
		said.clear();
		saved.clear();
	}
};
Picker s_pick;

void pickerClose();
void pickerDrop();

//-------------------------------------------------------------------------------------------------
Bool pickerShown() { return arenaIs(s_pick.at); }

void pickerAsk(GXWorldStreamInterface::ArenaMove move, Bool here, Bool keep, Int east = 0, Int north = 0)
{
	s_pick.pending = TRUE;
	s_pick.failed = s_pick.checked = s_pick.wantsMore = FALSE;
	s_pick.keep = keep;
	s_pick.ghost = FALSE;
	// (at.cx0, cy0 stay the old ones until the answer: pickerArena moves the starts by the difference)
	TheWorldStream->askArena(s_pick.at.place, s_pick.at.window, move == GXWorldStreamInterface::ARENA_STAYS ? 0 : s_pick.want, move, here,
		s_pick.at.cx0 + east, s_pick.at.cy0 + north);
}

/// The starts changed: what the server says to them (each one's ground and supply dock)
void pickerCheck()
{
	s_pick.checked = FALSE;
	s_pick.at.docks.clear();
	if (s_pick.at.starts.size() >= 2 && TheWorldStream->arenaAtServer()) TheWorldStream->checkStarts(s_pick.at.starts);
}

Int nextWant(Int want, Int way)
{
	Int best = want;
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWants); ++i) {
		if (way > 0 && kWants[i] > want) return kWants[i];
		if (way < 0 && kWants[i] < want) best = kWants[i];
	}
	return best;
}

void pickerLabels()
{
	UnicodeString text;
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) {
		text.format(kWindows[i] == s_pick.at.window ? L"[ %ls ]" : L"%ls", kWindowNames[i]);
		if (s_pick.size[i] != nullptr) GadgetButtonSetText(s_pick.size[i], text);
	}
	text.format(L"SUGGEST %d STARTS", s_pick.want);
	if (s_pick.suggest != nullptr) GadgetButtonSetText(s_pick.suggest, text);
	if (s_pick.at.starts.empty()) text = UnicodeString(L"YOUR START: -");
	else text.format(L"YOUR START: %d", s_pick.at.mine + 1);
	if (s_pick.own != nullptr) GadgetButtonSetText(s_pick.own, text);
}

void pickerSay(const UnicodeString &text)
{
	if (s_pick.status == nullptr || s_pick.said == text) return;
	s_pick.said = text;
	GadgetStaticTextSetText(s_pick.status, text);
}

void pickerFill()
{
	s_pick.searchSerial = TheWorldStream->getSearchSerial();
	if (s_pick.list == nullptr) return;
	s_pick.filling = TRUE;
	GadgetListBoxReset(s_pick.list);
	for (Int i = 0; i < TheWorldStream->getPlaceCount(); ++i) {
		UnicodeString line = TheWorldStream->getPlace(i)->name;
		GadgetListBoxAddEntryText(s_pick.list, line, GameMakeColor(255, 255, 255, 255), -1, 0);
	}
	for (size_t i = 0; i < s_pick.saved.size(); ++i) {
		Choice c;
		UnicodeString line;
		if (choiceOf(s_pick.saved[i], &c)) line.format(L"SAVED: %ls, %.1f km, %d starts", shortName(c.place).str(), c.window * 0.16f, (Int)c.starts.size());
		GadgetListBoxAddEntryText(s_pick.list, line, GameMakeColor(150, 230, 120, 255), -1, 0);
	}
	s_pick.filling = FALSE;
}

/// The arenas among the player's maps
void pickerFindSaved()
{
	s_pick.saved.clear();
	if (TheMapCache == nullptr) return;
	TheMapCache->updateCache();			// (one copied in by hand is here too)
	Choice c;
	for (MapCache::const_iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
		if (!it->second.m_isOfficial && choiceOf(it->first, &c)) s_pick.saved.push_back(it->first);
}

/// A saved arena of the list: as it is - another size, or SUGGEST, makes a new one of its place
void pickerSaved(Int index)
{
	Choice c;
	if (index < 0 || index >= (Int)s_pick.saved.size() || !choiceOf(s_pick.saved[index], &c)) return;
	s_pick.at = c;
	s_pick.pending = s_pick.failed = s_pick.wantsMore = s_pick.hover = s_pick.ghost = s_pick.dragged = FALSE;
	s_pick.checked = TRUE;
	s_pick.press = -2;
	s_pick.panX = s_pick.panY = 0;
	s_pick.want = (Int)c.starts.size();
	pickerLabels();
}

/// A place of the list: its arena, the starts suggested
void pickerPlace(Int index)
{
	if (index >= TheWorldStream->getPlaceCount()) {
		pickerSaved(index - TheWorldStream->getPlaceCount());
		return;
	}
	const GXWorldPlace *place = TheWorldStream->getPlace(index);
	if (place == nullptr || (s_pick.at.chosen && s_pick.at.saved.isEmpty() && samePlace(*place, s_pick.at.place) && !s_pick.failed)) return;
	s_pick.at.saved.clear();
	s_pick.at.place = *place;
	s_pick.at.chosen = TRUE;
	s_pick.at.starts.clear();
	s_pick.at.docks.clear();
	s_pick.at.mine = 0;
	pickerAsk(GXWorldStreamInterface::ARENA_FOR_TWO, FALSE, FALSE);
	pickerLabels();
}

void pickerSearch()
{
	if (s_pick.entry == nullptr) return;
	UnicodeString query = GadgetTextEntryGetText(s_pick.entry);
	query.trim();
	if (query.isEmpty()) return;
	TheWorldStream->search(query);
}

/// The nearest ground a base's middle may be on, away from the other starts (`but`: the one being moved)
Bool snap(const GXArenaPoint &to, Int but, GXArenaPoint *at)
{
	const GXArena &a = TheWorldStream->getArena();
	if (!a.valid || a.maskSide <= 0) return FALSE;
	const Real cell = a.cell();
	const Int reach = (Int)(a.side * 0.2f / cell) + 1;
	const Int ci = (Int)(to.x / cell), cj = (Int)(to.y / cell);
	Real best = 1.0e30f;
	for (Int j = cj - reach < 0 ? 0 : cj - reach; j <= cj + reach && j < a.maskSide; ++j)
		for (Int i = ci - reach < 0 ? 0 : ci - reach; i <= ci + reach && i < a.maskSide; ++i) {
			if (!a.mask[(size_t)j * a.maskSide + i]) continue;
			GXArenaPoint p;
			p.x = (i + 0.5f) * cell; p.y = (j + 0.5f) * cell;
			const Real d = apart(p, to);
			if (d >= best) continue;
			Bool free = TRUE;
			for (size_t k = 0; k < s_pick.at.starts.size() && free; ++k)
				if ((Int)k != but && apart(p, s_pick.at.starts[k]) < a.apart + 1.0f) free = FALSE;
			if (!free) continue;
			best = d;
			*at = p;
		}
	return best < 1.0e29f;
}

/// The arena came: the starts the server suggests, or those there were (the arena's corner may have moved)
void pickerArena()
{
	const GXArena &a = TheWorldStream->getArena();
	s_pick.arenaSerial = a.serial;
	if (!s_pick.pending || !samePlace(a.place, s_pick.at.place) || a.window != s_pick.at.window) return;
	s_pick.pending = FALSE;
	s_pick.panX = s_pick.panY = 0;
	Starts starts;
	if (s_pick.keep) {
		Int mine = 0;
		for (size_t i = 0; i < s_pick.at.starts.size(); ++i) {
			GXArenaPoint p = s_pick.at.starts[i];
			p.x += (s_pick.at.cx0 - a.cx0) * kChunkUnits;
			p.y += (s_pick.at.cy0 - a.cy0) * kChunkUnits;
			Bool good = a.fits(p.x, p.y);
			for (size_t k = 0; k < starts.size() && good; ++k) good = apart(p, starts[k]) >= a.apart;
			if (!good) continue;
			if ((Int)i == s_pick.at.mine) mine = (Int)starts.size();
			starts.push_back(p);
		}
		s_pick.at.mine = mine;
	}
	if (starts.size() < 2) {
		starts = a.suggested;
		s_pick.at.mine = 0;
	}
	s_pick.at.cx0 = a.cx0; s_pick.at.cy0 = a.cy0;
	s_pick.at.starts = starts;
	s_pick.wantsMore = !s_pick.keep && (Int)starts.size() < s_pick.want;
	if ((Int)starts.size() > s_pick.want) s_pick.want = (Int)starts.size();
	pickerCheck();
	pickerLabels();
}

// ---- its map: drawn, and clicked
void mapFrame(Int *x, Int *y, Int *side)
{
	Int w = 0, h = 0;
	s_pick.map->winGetScreenPosition(x, y);
	s_pick.map->winGetSize(&w, &h);
	*side = w < h ? w : h;
}

GXArenaPoint pointUnder(Int sx, Int sy)
{
	Int x, y, side;
	mapFrame(&x, &y, &side);
	GXArenaPoint p;
	p.x = (sx - x) * s_pick.at.side() / side;
	p.y = (side - 1 - (sy - y)) * s_pick.at.side() / side;
	return p;
}

Int startUnder(const GXArenaPoint &p)
{
	const Real half = TheWorldStream->getArena().base * 0.5f;
	for (size_t i = 0; i < s_pick.at.starts.size(); ++i)
		if (fabsf(p.x - s_pick.at.starts[i].x) <= half && fabsf(p.y - s_pick.at.starts[i].y) <= half) return (Int)i;
	return -1;
}

void removeStart(Int i)
{
	s_pick.at.starts.erase(s_pick.at.starts.begin() + i);
	if (i < s_pick.at.mine) --s_pick.at.mine;
	else if (i == s_pick.at.mine) s_pick.at.mine = 0;
	pickerCheck();
	pickerLabels();
}

void hoverAt(Int sx, Int sy)
{
	const GXArenaPoint p = pointUnder(sx, sy);
	s_pick.hover = TRUE;
	const Int moving = s_pick.press >= 0 && s_pick.dragged ? s_pick.press : -1;
	if (moving < 0 && (startUnder(p) >= 0 || (Int)s_pick.at.starts.size() >= kMostStarts)) s_pick.ghost = FALSE;
	else s_pick.ghost = snap(p, moving, &s_pick.ghostAt);
}

/** THE MAP DRAGGED (12/12/2026, the owner: the map could not be moved): the arena goes over the land by whole chunks, the starts
stay where they are on the Earth - those still inside. The picture follows the hand, and stands there until the new one is here. */
void panTo(Int dx, Int dy)
{
	Int x, y, side;
	mapFrame(&x, &y, &side);
	const Int most = side * 9 / 10;
	s_pick.panX = dx < -most ? -most : dx > most ? most : dx;
	s_pick.panY = dy < -most ? -most : dy > most ? most : dy;
	s_pick.hover = s_pick.ghost = FALSE;
}

void panDone()
{
	Int x, y, side;
	mapFrame(&x, &y, &side);
	const Real chunk = (Real)side / s_pick.at.window;
	const Int right = (Int)floorf(s_pick.panX / chunk + 0.5f), down = (Int)floorf(s_pick.panY / chunk + 0.5f);
	s_pick.panX = (Int)(right * chunk);
	s_pick.panY = (Int)(down * chunk);
	if (right != 0 || down != 0) pickerAsk(GXWorldStreamInterface::ARENA_STAYS, TRUE, TRUE, -right, down);
}

WindowMsgHandledType mapInput(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	const Int sx = LOLONGTOSHORT((UnsignedInt)mData1), sy = HILONGTOSHORT((UnsignedInt)mData1);
	if (msg == GWM_MOUSE_LEAVING) {
		s_pick.hover = s_pick.ghost = FALSE;
		return MSG_HANDLED;
	}
	if (s_pick.pending || !pickerShown()) return msg == GWM_LEFT_DOWN || msg == GWM_LEFT_UP || msg == GWM_RIGHT_UP ? MSG_HANDLED : MSG_IGNORED;
	switch (msg)
	{
		case GWM_LEFT_DOWN:
		case GWM_RIGHT_DOWN:
			s_pick.right = msg == GWM_RIGHT_DOWN;
			s_pick.press = s_pick.right ? -1 : startUnder(pointUnder(sx, sy));
			s_pick.dragged = FALSE;
			s_pick.pressX = sx; s_pick.pressY = sy;
			return MSG_HANDLED;

		case GWM_LEFT_DRAG:
		case GWM_RIGHT_DRAG:
		case GWM_NONE:
			if (s_pick.press >= -1 && !s_pick.dragged) {
				const Int slack = CodeGuiAtLeast(CodeGuiScaleY(5), 5);
				s_pick.dragged = abs(sx - s_pick.pressX) > slack || abs(sy - s_pick.pressY) > slack;
			}
			if (s_pick.press == -1 && s_pick.dragged) panTo(sx - s_pick.pressX, sy - s_pick.pressY);
			else hoverAt(sx, sy);
			return MSG_HANDLED;

		case GWM_LEFT_UP:
		{
			const Int press = s_pick.press;
			const Bool dragged = s_pick.dragged;
			GXArenaPoint at;
			if (press == -1 && dragged) {
				s_pick.press = -2;
				s_pick.dragged = FALSE;
				panDone();
				return MSG_HANDLED;
			}
			if (press >= 0 && press < (Int)s_pick.at.starts.size()) {
				if (!dragged) removeStart(press);						// a click on a start: away with it
				else if (snap(pointUnder(sx, sy), press, &at)) {
					s_pick.at.starts[press] = at;
					pickerCheck();
				}
			} else if (press == -1 && (Int)s_pick.at.starts.size() < kMostStarts && snap(pointUnder(sx, sy), -1, &at)) {
				s_pick.at.starts.push_back(at);
				if (s_pick.at.starts.size() >= 2) s_pick.want = (Int)s_pick.at.starts.size();
				pickerCheck();
				pickerLabels();
			}
			s_pick.press = -2;
			s_pick.dragged = FALSE;
			hoverAt(sx, sy);
			return MSG_HANDLED;
		}

		case GWM_RIGHT_UP:
		{
			const Bool dragged = s_pick.right && s_pick.dragged;
			s_pick.press = -2;
			s_pick.dragged = s_pick.right = FALSE;
			if (dragged) {
				panDone();
				return MSG_HANDLED;
			}
			const Int i = startUnder(pointUnder(sx, sy));
			if (i >= 0) removeStart(i);
			hoverAt(sx, sy);
			return MSG_HANDLED;
		}

		case GWM_MOUSE_POS:						// (with a button held GWM_LEFT_DRAG comes instead: one let go outside the map ends here)
			if (s_pick.press == -1 && s_pick.dragged) {
				s_pick.press = -2;
				s_pick.dragged = s_pick.right = FALSE;
				panDone();
				return MSG_HANDLED;
			}
			s_pick.press = -2;
			s_pick.dragged = FALSE;
			hoverAt(sx, sy);
			return MSG_HANDLED;

		default:
			break;
	}
	return MSG_IGNORED;
}

void drawNote(const UnicodeString &text, Int x, Int y, Int side)
{
	if (s_pick.note == nullptr || text.isEmpty()) return;
	s_pick.note->setWordWrap(side * 8 / 10);
	s_pick.note->setText(text);
	Int w = 0, h = 0;
	s_pick.note->getSize(&w, &h);
	const Int pad = h / 2 + 4;
	TheDisplay->drawFillRect(x + (side - w) / 2 - pad, y + (side - h) / 2 - pad, w + 2 * pad, h + 2 * pad, GameMakeColor(0, 0, 0, 190));
	s_pick.note->draw(x + (side - w) / 2, y + (side - h) / 2, GameMakeColor(255, 255, 255, 255), GameMakeColor(0, 0, 0, 255));
}

void mapDraw(GameWindow *window, WinInstanceData *instData)
{
	Int x, y, side;
	mapFrame(&x, &y, &side);
	const Bool shown = pickerShown();
	const Bool saved = !s_pick.at.saved.isEmpty();
	Image *image = shown ? TheWorldStream->getArenaImage(TRUE) : saved ? getMapPreviewImage(s_pick.at.saved) : nullptr;
	const Int dx = shown ? s_pick.panX : 0, dy = shown ? s_pick.panY : 0;
	if (image == nullptr || dx != 0 || dy != 0) TheDisplay->drawFillRect(x, y, side, side, GameMakeColor(14, 18, 26, 255));
	if (image != nullptr) {
		IRegion2D frame;
		frame.lo.x = x; frame.lo.y = y; frame.hi.x = x + side; frame.hi.y = y + side;
		const Bool clipped = TheDisplay->isClippingEnabled();
		if (dx != 0 || dy != 0) { TheDisplay->setClipRegion(&frame); TheDisplay->enableClipping(TRUE); }
		TheDisplay->drawImage(image, x + dx, y + dy, x + dx + side, y + dy + side);
		if (dx != 0 || dy != 0) TheDisplay->enableClipping(clipped);
	}
	TheDisplay->drawOpenRect(x - 1, y - 1, side + 2, side + 2, 1.0f, CodeGuiGetTheme().fieldBorder);

	if (shown || saved) {
		const Real scale = side / s_pick.at.side();
		const Int base = (Int)((shown ? TheWorldStream->getArena().base : kBaseSide) * scale);
		const Real thick = side > 900 ? 3.0f : 2.0f;
		auto px = [&](Real ux) { return x + dx + (Int)(ux * scale); };
		auto py = [&](Real uy) { return y + dy + side - 1 - (Int)(uy * scale); };
		// (a dragged map's: only what is whole in the frame)
		auto inside = [&](Int cx, Int cy, Int size) { return cx - size / 2 >= x && cy - size / 2 >= y && cx + size / 2 <= x + side && cy + size / 2 <= y + side; };
		const Int dock = CodeGuiAtLeast(side / 90, 6);
		for (size_t i = 0; i < s_pick.at.docks.size(); ++i) {
			if (!inside(px(s_pick.at.docks[i].x), py(s_pick.at.docks[i].y), dock)) continue;
			TheDisplay->drawFillRect(px(s_pick.at.docks[i].x) - dock / 2, py(s_pick.at.docks[i].y) - dock / 2, dock, dock, GameMakeColor(255, 170, 20, 255));
			TheDisplay->drawOpenRect(px(s_pick.at.docks[i].x) - dock / 2, py(s_pick.at.docks[i].y) - dock / 2, dock, dock, 1.0f, GameMakeColor(0, 0, 0, 255));
		}
		const Int bad = shown && s_pick.checked && !TheWorldStream->getCheck().ok ? TheWorldStream->getCheck().bad : -1;
		for (size_t i = 0; i < s_pick.at.starts.size() && i < (size_t)kMostStarts; ++i) {
			const Bool moving = s_pick.dragged && s_pick.press == (Int)i;
			const Color color = (Int)i == bad ? GameMakeColor(255, 200, 40, 255) : (Int)i == s_pick.at.mine ? GameMakeColor(70, 130, 255, moving ? 110 : 255) :
				GameMakeColor(255, 60, 50, moving ? 110 : 255);
			const Int cx = px(s_pick.at.starts[i].x), cy = py(s_pick.at.starts[i].y);
			if (!inside(cx, cy, base)) continue;
			TheDisplay->drawOpenRect(cx - base / 2, cy - base / 2, base, base, thick, color);
			Int w = 0, h = 0;
			if (s_pick.number[i] != nullptr) s_pick.number[i]->getSize(&w, &h);
			const Int box = (w > h ? w : h) + 6;
			TheDisplay->drawFillRect(cx - box / 2, cy - box / 2, box, box, GameMakeColor(0, 0, 0, 220));
			TheDisplay->drawOpenRect(cx - box / 2, cy - box / 2, box, box, thick, color);
			if (s_pick.number[i] != nullptr) s_pick.number[i]->draw(cx - w / 2, cy - h / 2, GameMakeColor(255, 255, 255, 255), GameMakeColor(0, 0, 0, 255));
		}
		if (s_pick.hover && s_pick.ghost && !s_pick.pending)
			TheDisplay->drawOpenRect(px(s_pick.ghostAt.x) - base / 2, py(s_pick.ghostAt.y) - base / 2, base, base, thick, GameMakeColor(255, 255, 255, 220));
	}
	if (s_pick.pending) {
		if (shown) TheDisplay->drawFillRect(x, y, side, side, GameMakeColor(0, 0, 0, 120));
		drawNote(TheWorldStream->getArenaStatus(), x, y, side);
	} else if (!shown && !saved) {
		drawNote(s_pick.failed ? TheWorldStream->getArenaStatus() : UnicodeString(L"Search for a place on the left. Its map comes here."), x, y, side);
	}
}

// ---- its buttons
void pickerUse()
{
	if (s_pick.at.starts.size() < 2 || s_pick.pending || (!pickerShown() && s_pick.at.saved.isEmpty())) return;
	s_choice = s_pick.at;
	s_choice.chosen = TRUE;
	pickerClose();
	playersToStarts();
	s_lobbySerial = TheWorldStream->getArena().serial;
	s_askedForLobby = TRUE;
	refreshLobby();
}

WindowMsgHandledType pickerSystem(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	switch (msg)
	{
		case GWM_INPUT_FOCUS:
			if (mData1 == TRUE) *(Bool *)mData2 = TRUE;
			return MSG_HANDLED;

		case GBM_SELECTED:
		{
			GameWindow *control = (GameWindow *)mData1;
			if (control == s_pick.back) { pickerClose(); return MSG_HANDLED; }
			if (control == s_pick.use) { pickerUse(); return MSG_HANDLED; }
			if (control == s_pick.search) { pickerSearch(); return MSG_HANDLED; }
			if (control == s_pick.less) s_pick.want = nextWant(s_pick.want, -1);
			else if (control == s_pick.more) s_pick.want = nextWant(s_pick.want, 1);
			else if (control == s_pick.suggest) {
				const Bool here = pickerShown() || !s_pick.at.saved.isEmpty();
				s_pick.at.saved.clear();
				if (s_pick.at.chosen && !s_pick.pending) pickerAsk(GXWorldStreamInterface::ARENA_FOR_ALL, here, FALSE);
			} else if (control == s_pick.clear) {
				if (!s_pick.at.saved.isEmpty()) return MSG_HANDLED;
				s_pick.at.starts.clear();
				s_pick.at.mine = 0;
				pickerCheck();
			} else if (control == s_pick.own) {
				if (!s_pick.at.starts.empty()) s_pick.at.mine = (s_pick.at.mine + 1) % (Int)s_pick.at.starts.size();
			} else {
				for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i)
					if (control == s_pick.size[i] && s_pick.at.window != kWindows[i] && !s_pick.pending) {
						// about the same place, the starts where they are if they still fit
						s_pick.at.window = kWindows[i];
						s_pick.at.saved.clear();
						if (s_pick.at.chosen) pickerAsk(GXWorldStreamInterface::ARENA_FOR_TWO, FALSE, TRUE);
					}
			}
			pickerLabels();
			return MSG_HANDLED;
		}

		case GLM_SELECTED:
		case GLM_DOUBLE_CLICKED:
			if ((GameWindow *)mData1 == s_pick.list && !s_pick.filling) {
				Int selected = -1;
				GadgetListBoxGetSelected(s_pick.list, &selected);
				if (selected >= 0) pickerPlace(selected);
			}
			return MSG_HANDLED;

		case GEM_EDIT_DONE:
			pickerSearch();
			return MSG_HANDLED;

		default:
			break;
	}
	return MSG_IGNORED;
}

/// ESC: back
WindowMsgHandledType escInput(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	if (msg != GWM_CHAR || (UnsignedByte)mData1 != KEY_ESC) return MSG_IGNORED;
	if (BitIsSet((UnsignedByte)mData2, KEY_STATE_UP)) TheWindowManager->winSendSystemMsg(window, GBM_SELECTED, (WindowMsgData)s_pick.back, 0);
	return MSG_HANDLED;
}

GameFont *noteFont(Int pointSize) { return TheWindowManager->winFindFont("Arial", pointSize, TRUE); }

void pickerOpen()
{
	if (s_pick.panel != nullptr || TheWorldStream == nullptr) return;
	TheWorldStream->connect();
	s_pick.clearAll();
	s_pick.at = s_choice;

	// the arena's square as tall as the screen lets it, what is asked beside it on the left
	const Int W = CodeGuiScreenW(), H = CodeGuiScreenH();
	const Int pad = CodeGuiScaleY(16), gap = CodeGuiScaleY(5);
	const Int row = CodeGuiAtLeast(CodeGuiScaleY(24), 20);
	const Int smallPt = CodeGuiAtLeast(CodeGuiScaleY(8), 9);
	const Int h = H * 94 / 100;
	const Int top = pad / 2 + row + gap;
	Int side = h - top - pad;
	Int left = CodeGuiScaleY(380);
	const Int least = CodeGuiScaleY(290);
	if (3 * pad + left + side > W * 97 / 100) left = W * 97 / 100 - 3 * pad - side;
	if (left < least) { left = least; side = W * 97 / 100 - 3 * pad - left; }
	const Int w = 3 * pad + left + side;
	s_pick.panel = CodeGuiPanel(nullptr, (W - w) / 2, (H - h) / 2, w, h, pickerSystem, "GXEarthSkirmish:Picker", WIN_STATUS_ABOVE);
	if (s_pick.panel == nullptr) return;
	GameWindow *p = s_pick.panel;
	p->winSetInputFunc(escInput);
	CodeGuiLabel(p, pad, pad / 2, w - 2 * pad, row, nullptr, L"SELECT PLACE", TRUE, CodeGuiAtLeast(CodeGuiScaleY(15), 16), TRUE);
	Int y = top;
	CodeGuiRetailLabel(p, pad, y, left, row, nullptr, L"Where on Earth? A town, a street or a mountain:");
	y += row;
	const Int searchW = left * 28 / 100;
	s_pick.entry = CodeGuiRetailTextEntry(p, pad, y, left - searchW - gap, row, "GXEarthSkirmish:Query", 120);
	s_pick.search = CodeGuiRetailButton(p, pad + left - searchW, y, searchW, row, "GXEarthSkirmish:Search", L"SEARCH");
	y += row + gap;
	// what is under the list is of a fixed height; the list takes the rest
	const Int helpRow = CodeGuiScaleY(15);
	const Int sizes = (Int)ARRAY_SIZE(kWindows), sizeRows = (sizes + kSizesInRow - 1) / kSizesInRow;
	static const WideChar *const help[] = {
		L"Green: a base fits here (260 x 260 m without houses, water or steep ground).",
		L"Drag the map: the arena moves over the land, the starts stay where they are.",
		L"Click the map: a start, on the nearest ground that fits (the white square).",
		L"Click a start again: it goes away. Drag it: it moves.",
		L"As many players as starts: 2 to 12, at least 450 m apart.",
		L"Orange: each start's supply dock." };
	const Int under = row + (row + gap) * (2 + sizeRows) + gap + helpRow * (Int)ARRAY_SIZE(help) + gap + row * 2 + gap + row + pad;
	const Int listH = h - y - under - gap;
	s_pick.list = CodeGuiListbox(p, pad, y, left, listH, "GXEarthSkirmish:Places", 12, FALSE, TRUE, CodeGuiAtLeast(CodeGuiScaleY(9), 10));
	y += listH + gap;
	CodeGuiRetailLabel(p, pad, y, left, row, nullptr, L"Arena:");
	y += row;
	static const char *const sizeIds[] = { "GXEarthSkirmish:Size0", "GXEarthSkirmish:Size1", "GXEarthSkirmish:Size2", "GXEarthSkirmish:Size3",
		"GXEarthSkirmish:Size4", "GXEarthSkirmish:Size5", "GXEarthSkirmish:Size6" };
	static_assert(ARRAY_SIZE(sizeIds) == ARRAY_SIZE(kWindows) && ARRAY_SIZE(kWindowNames) == ARRAY_SIZE(kWindows), "a size's button and name");
	for (Int i = 0; i < sizes; ++i) {
		const Int inRow = i / kSizesInRow < sizeRows - 1 ? kSizesInRow : sizes - (sizeRows - 1) * kSizesInRow;
		const Int sizeW = (left - (inRow - 1) * gap) / inRow;
		s_pick.size[i] = CodeGuiRetailButton(p, pad + i % kSizesInRow * (sizeW + gap), y + i / kSizesInRow * (row + gap), sizeW, row, sizeIds[i], kWindowNames[i],
			i < kSizesInRow ? L"The arena's side. A bigger one has room for more players and takes longer to prepare." :
			L"The arena's side. The big ones are for 6 to 12 players: up to a minute to prepare at a new place, and more work for the computer during the match.");
	}
	y += (row + gap) * sizeRows;
	const Int stepW = row * 3 / 2;
	s_pick.less = CodeGuiRetailButton(p, pad, y, stepW, row, "GXEarthSkirmish:Less", L"-");
	s_pick.suggest = CodeGuiRetailButton(p, pad + stepW + gap, y, left - 2 * (stepW + gap), row, "GXEarthSkirmish:Suggest", L"SUGGEST STARTS",
		L"That many starts where bases fit, far from each other. The arena moves a little when they would not fit in it.");
	s_pick.more = CodeGuiRetailButton(p, pad + left - stepW, y, stepW, row, "GXEarthSkirmish:More", L"+");
	y += row + gap;
	const Int half = (left - gap) / 2;
	s_pick.clear = CodeGuiRetailButton(p, pad, y, half, row, "GXEarthSkirmish:Clear", L"CLEAR ALL");
	s_pick.own = CodeGuiRetailButton(p, pad + half + gap, y, half, row, "GXEarthSkirmish:Own", L"YOUR START",
		L"Which start is yours (blue). The skirmish screen can change it too.");
	y += row + 2 * gap;
	for (Int i = 0; i < (Int)ARRAY_SIZE(help); ++i, y += helpRow) CodeGuiLabel(p, pad, y, left, helpRow, nullptr, help[i], FALSE, smallPt);
	y += gap;
	s_pick.status = CodeGuiLabel(p, pad, y, left, row * 2, "GXEarthSkirmish:Status", L"", FALSE, CodeGuiAtLeast(CodeGuiScaleY(10), 11), TRUE);
	if (s_pick.status != nullptr) s_pick.status->winSetEnabledTextColors(GameMakeColor(150, 230, 120, 255), GameMakeColor(0, 0, 0, 255));
	y = h - pad - row;
	s_pick.back = CodeGuiRetailButton(p, pad, y, half, row, "GXEarthSkirmish:Back", L"BACK");
	s_pick.use = CodeGuiRetailButton(p, pad + half + gap, y, half, row, "GXEarthSkirmish:Use", L"USE THIS PLACE");

	s_pick.map = CodeGuiPanel(p, 2 * pad + left, top, side, side, pickerSystem, "GXEarthSkirmish:Map");
	if (s_pick.map != nullptr) {
		s_pick.map->winSetDrawFunc(mapDraw);
		s_pick.map->winSetInputFunc(mapInput);
	}
	if (TheDisplayStringManager != nullptr) {
		for (Int i = 0; i < kMostStarts; ++i) {
			s_pick.number[i] = TheDisplayStringManager->newDisplayString();
			if (s_pick.number[i] == nullptr) continue;
			UnicodeString text;
			text.format(L"%d", i + 1);
			s_pick.number[i]->setFont(noteFont(CodeGuiAtLeast(side / 62, 10)));
			s_pick.number[i]->setText(text);
		}
		s_pick.note = TheDisplayStringManager->newDisplayString();
		if (s_pick.note != nullptr) s_pick.note->setFont(noteFont(CodeGuiAtLeast(CodeGuiScaleY(10), 12)));
	}

	TheWindowManager->winSetModal(p);
	if (s_pick.entry != nullptr) TheWindowManager->winSetFocus(s_pick.entry);
	s_pick.arenaSerial = TheWorldStream->getArena().serial;
	s_pick.checkSerial = TheWorldStream->getCheck().serial;
	pickerFindSaved();
	pickerFill();
	if (s_pick.at.starts.size() >= 2) s_pick.want = (Int)s_pick.at.starts.size();
	// the place being played is here already; the server let it go when it was played, so it is asked for again
	if (!s_pick.at.saved.isEmpty()) s_pick.checked = TRUE;
	else if (s_pick.at.chosen) {
		if (pickerShown() && TheWorldStream->arenaAtServer()) pickerCheck();
		else pickerAsk(GXWorldStreamInterface::ARENA_STAYS, TRUE, TRUE);
	}
	pickerLabels();
}

void pickerDrop()
{
	if (TheDisplayStringManager != nullptr) {
		for (Int i = 0; i < kMostStarts; ++i)
			if (s_pick.number[i] != nullptr) TheDisplayStringManager->freeDisplayString(s_pick.number[i]);
		if (s_pick.note != nullptr) TheDisplayStringManager->freeDisplayString(s_pick.note);
	}
	s_pick.clearAll();
}

void pickerClose()
{
	if (s_pick.panel == nullptr) return;
	TheWindowManager->winUnsetModal(s_pick.panel);
	TheWindowManager->winDestroy(s_pick.panel);
	if (s_pick.map != nullptr) {		// (destroyed at the frame's end)
		s_pick.map->winSetDrawFunc(nullptr);
		s_pick.map->winSetInputFunc(nullptr);
	}
	pickerDrop();
	s_askedForLobby = FALSE;				// the screen's preview is the played place's again
	if (s_lobby != nullptr) TheWindowManager->winSetFocus(s_lobby);
}

void pickerUpdate()
{
	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (TheWorldStream->getSearchSerial() != s_pick.searchSerial) {
		pickerFill();
		if (TheWorldStream->getPlaceCount() > 0) {			// the first one found, at once
			s_pick.filling = TRUE;
			GadgetListBoxSetSelected(s_pick.list, 0);
			s_pick.filling = FALSE;
			pickerPlace(0);
		}
	}
	if (!s_pick.at.saved.isEmpty()) {		// (an answer about the place looked at before is not the saved arena's)
		s_pick.arenaSerial = TheWorldStream->getArena().serial;
		s_pick.checkSerial = TheWorldStream->getCheck().serial;
	}
	if (TheWorldStream->getArena().serial != s_pick.arenaSerial) pickerArena();
	if (s_pick.pending && !TheWorldStream->arenaBusy()) {
		s_pick.pending = FALSE;
		s_pick.failed = TRUE;
		s_pick.panX = s_pick.panY = 0;
	}
	const GXArenaCheck &check = TheWorldStream->getCheck();
	if (check.serial != s_pick.checkSerial) {
		s_pick.checkSerial = check.serial;
		s_pick.checked = TRUE;
		s_pick.at.docks = check.docks;
	}

	const Bool idle = state == GXWorldStreamInterface::STATE_READY || state == GXWorldStreamInterface::STATE_SESSION_READY;
	const Bool shown = pickerShown(), saved = !s_pick.at.saved.isEmpty();
	const Int n = (Int)s_pick.at.starts.size();
	if (s_pick.search != nullptr) s_pick.search->winEnable(idle);
	if (s_pick.suggest != nullptr) s_pick.suggest->winEnable(s_pick.at.chosen && !s_pick.pending && state != GXWorldStreamInterface::STATE_OFFLINE);
	if (s_pick.use != nullptr) s_pick.use->winEnable(saved || (shown && !s_pick.pending && n >= 2 && s_pick.checked && check.ok));
	if (s_pick.clear != nullptr) s_pick.clear->winEnable(!saved);
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i)		// (a saved one stays as it is without the server)
		if (s_pick.size[i] != nullptr) s_pick.size[i]->winEnable(!saved || state != GXWorldStreamInterface::STATE_OFFLINE);

	UnicodeString text, part;
	if (saved)
		text.format(L"A saved arena, %d starts: played from your maps, without the world server. Another size or SUGGEST makes a new one here.", n);
	else if (state == GXWorldStreamInterface::STATE_OFFLINE)
		text = UnicodeString(s_pick.saved.empty() ? L"The world server is not running. Start the game with \"Play OpenWorld.cmd\"." :
			L"The world server is not running: pick one of your saved arenas.");
	else if (state == GXWorldStreamInterface::STATE_SEARCHING) text = UnicodeString(L"Searching...");
	else if (s_pick.pending) text.format(L"%ls\nA new place takes 10 to 60 seconds, a big arena the longest.", TheWorldStream->getArenaStatus().str());
	else if (s_pick.failed) text = TheWorldStream->getArenaStatus();
	else if (!shown) text = TheWorldStream->getStatusText();
	else if (n < 2) text = UnicodeString(TheWorldStream->getArena().suggested.empty() && n == 0 ?
		L"No room for two bases here. Try a bigger arena or another place." : L"Click at least 2 starts on the green ground.");
	else if (s_pick.checked && !check.ok) text = check.why;
	else {
		const GXArena &a = TheWorldStream->getArena();
		if (s_pick.wantsMore && n < s_pick.want) text.format(L"%d starts: more do not fit here.", n);
		else text.format(L"%d starts, every base fits.", n);
		if (a.movedMetres > 100.0f) { part.format(L" The arena's middle is %d m from the place.", (Int)(a.movedMetres + 0.5f)); text.concat(part); }
		if (a.incomplete > 0) { part.format(L" %d squares still wait for map data.", a.incomplete); text.concat(part); }
	}
	pickerSay(text);
}

// ------------------------------------------------------------------------------------------------ the match is prepared
GameWindow *s_wait = nullptr, *s_waitText = nullptr, *s_waitNow = nullptr, *s_waitCancel = nullptr;
Bool s_waitFailed = FALSE, s_waitCancelled = FALSE;
Bool s_waitSaving = FALSE;		///< SAVE ARENA: the panel waits for the file, not for a match

WindowMsgHandledType waitSystem(GameWindow *window, UnsignedInt msg, WindowMsgData mData1, WindowMsgData mData2)
{
	if (msg == GWM_INPUT_FOCUS) {
		if (mData1 == TRUE) *(Bool *)mData2 = TRUE;
		return MSG_HANDLED;
	}
	if (msg == GBM_SELECTED) {
		if ((GameWindow *)mData1 == s_waitNow) TheWorldStream->startNow();
		else if ((GameWindow *)mData1 == s_waitCancel) s_waitCancelled = TRUE;
		return MSG_HANDLED;
	}
	return MSG_IGNORED;
}

void waitOpen(Bool saving)
{
	const Int W = CodeGuiScreenW(), H = CodeGuiScreenH();
	const Int pad = CodeGuiScaleY(18), gap = CodeGuiScaleY(8), row = CodeGuiAtLeast(CodeGuiScaleY(26), 22);
	const Int w = CodeGuiScaleY(520), textH = CodeGuiScaleY(56);
	const Int h = pad + row + gap + textH + gap + row + pad;
	s_wait = CodeGuiPanel(nullptr, (W - w) / 2, (H - h) / 2, w, h, waitSystem, "GXEarthSkirmish:Wait", WIN_STATUS_ABOVE);
	if (s_wait == nullptr) return;
	CodeGuiLabel(s_wait, pad, pad, w - 2 * pad, row, nullptr, saving ? L"SAVING THE ARENA" : L"PREPARING THE MATCH", TRUE, CodeGuiAtLeast(CodeGuiScaleY(15), 16), TRUE);
	s_waitText = CodeGuiLabel(s_wait, pad, pad + row + gap, w - 2 * pad, textH, "GXEarthSkirmish:WaitText", L"", FALSE, CodeGuiAtLeast(CodeGuiScaleY(10), 11));
	const Int btnW = CodeGuiScaleY(170);
	s_waitCancel = CodeGuiRetailButton(s_wait, pad, h - pad - row, btnW, row, "GXEarthSkirmish:WaitCancel", L"CANCEL");
	s_waitNow = CodeGuiRetailButton(s_wait, w - pad - btnW, h - pad - row, btnW, row, "GXEarthSkirmish:WaitNow", L"START NOW",
		L"The whole arena is in: go now. What is missing (the land beyond it) comes during the match.");
	if (s_waitNow != nullptr) s_waitNow->winEnable(FALSE);
	if (s_waitNow != nullptr) s_waitNow->winHide(saving);
	s_waitFailed = s_waitCancelled = FALSE;
	s_waitSaving = saving;
	TheWindowManager->winSetModal(s_wait);
	TheWindowManager->winSetFocus(s_wait);
}

void waitClose()
{
	if (s_wait == nullptr) return;
	TheWindowManager->winUnsetModal(s_wait);
	TheWindowManager->winDestroy(s_wait);
	s_wait = s_waitText = s_waitNow = s_waitCancel = nullptr;
	if (s_lobby != nullptr) TheWindowManager->winSetFocus(s_lobby);
}

/// SAVE ARENA's: the file comes, is written among the player's maps, and the match is that map's from now on
void waitSaving()
{
	const GXWorldStreamInterface::PackState state = TheWorldStream->getPackState();
	if (s_waitCancelled) {
		waitClose();
		TheWorldStream->leaveArena();			// (the server stops)
		s_askedForLobby = FALSE;
		return;
	}
	if (state == GXWorldStreamInterface::PACK_DONE) {
		waitClose();
		Choice c;
		if (choiceOf(TheWorldStream->getPackedMap(), &c)) {
			c.mine = s_choice.mine;
			s_choice = c;
		}
		refreshLobby();
		return;
	}
	if (state == GXWorldStreamInterface::PACK_FAILED && !s_waitFailed) {
		s_waitFailed = TRUE;
		if (s_waitCancel != nullptr) GadgetButtonSetText(s_waitCancel, UnicodeString(L"BACK"));
	}
	const UnicodeString text = TheWorldStream->getPackStatus();
	if (s_waitText != nullptr && GadgetStaticTextGetText(s_waitText) != text) GadgetStaticTextSetText(s_waitText, text);
}

/// SAVE ARENA
void keepArena()
{
	if (!s_choice.chosen || !s_choice.saved.isEmpty() || s_wait != nullptr) return;
	TheWorldStream->packMatch(s_choice.place, s_choice.window, s_choice.cx0, s_choice.cy0, s_choice.starts);
	waitOpen(TRUE);
}

GXEarthSkirmish::Event waitUpdate()
{
	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (s_waitSaving) {
		waitSaving();
		return GXEarthSkirmish::EVENT_NONE;
	}
	if (s_waitCancelled) {
		waitClose();
		TheWorldStream->cancel();
		s_askedForLobby = FALSE;
		return GXEarthSkirmish::EVENT_CANCELLED;
	}
	if (s_waitFailed) return GXEarthSkirmish::EVENT_NONE;		// its line says why; CANCEL goes back
	if (state == GXWorldStreamInterface::STATE_SESSION_READY) {
		waitClose();
		return GXEarthSkirmish::EVENT_START;
	}
	UnicodeString text = TheWorldStream->getStatusText();
	if (state != GXWorldStreamInterface::STATE_OPENING) {
		s_waitFailed = TRUE;
		if (state == GXWorldStreamInterface::STATE_OFFLINE) text = UnicodeString(L"The world server stopped. Start the game with \"Play OpenWorld.cmd\".");
		if (s_waitCancel != nullptr) GadgetButtonSetText(s_waitCancel, UnicodeString(L"BACK"));
	}
	if (s_waitText != nullptr && GadgetStaticTextGetText(s_waitText) != text) GadgetStaticTextSetText(s_waitText, text);
	if (s_waitNow != nullptr) s_waitNow->winEnable(!s_waitFailed && TheWorldStream->canStartNow());
	return GXEarthSkirmish::EVENT_NONE;
}

// ------------------------------------------------------------------------------------------------ the settings
AsciiString pointsText(const Starts &points)
{
	AsciiString text, part;
	for (size_t i = 0; i < points.size(); ++i) {
		part.format("%s%.1f,%.1f", i > 0 ? ";" : "", points[i].x, points[i].y);
		text.concat(part);
	}
	return text;
}

Starts pointsOf(const AsciiString &text)
{
	Starts points;
	const char *s = text.str();
	while (*s != '\0' && points.size() < (size_t)kMostStarts) {
		char *end = nullptr;
		GXArenaPoint p;
		p.x = (Real)strtod(s, &end);
		if (end == s || *end != ',') break;
		s = end + 1;
		p.y = (Real)strtod(s, &end);
		if (end == s) break;
		points.push_back(p);
		s = *end == ';' ? end + 1 : end;
		if (*end != ';') break;
	}
	return points;
}

/// The look of a match, as the player left it
void loadLook(const UserPreferences &prefs)
{
	s_startView = prefs.getInt("EarthStartAs", GXWorldSettings::START_COMMANDER);
	if (s_startView < 0 || s_startView > 2) s_startView = 0;
	s_worldView = prefs.getInt("EarthFog", GXWorldSettings::VIEW_REVEALED);
	if (s_worldView < 0 || s_worldView > 2) s_worldView = 0;
	s_timeOfDay = prefs.getInt("EarthTimeOfDay", 2);
	if (s_timeOfDay < 0 || s_timeOfDay > 4) s_timeOfDay = 2;
}

void load(const UserPreferences &prefs)
{
	loadLook(prefs);
	Choice c;
	// a saved arena, by its name alone (the folder of the maps may move)
	const AsciiString saved = TheWorldStream->findPackedMap(prefs.getAsciiString("EarthSaved", AsciiString::TheEmptyString));
	if (!saved.isEmpty() && choiceOf(saved, &c)) {
		c.mine = prefs.getInt("EarthMine", 0);
		if (c.mine < 0 || c.mine >= (Int)c.starts.size()) c.mine = 0;
		s_choice = c;
		return;
	}
	c.place.lat = strtod(prefs.getAsciiString("EarthLat", "0").str(), nullptr);
	c.place.lon = strtod(prefs.getAsciiString("EarthLon", "0").str(), nullptr);
	c.place.name = QuotedPrintableToUnicodeString(prefs.getAsciiString("EarthPlace", AsciiString::TheEmptyString));
	c.window = prefs.getInt("EarthWindow", 13);
	c.cx0 = prefs.getInt("EarthChunkX", 0);
	c.cy0 = prefs.getInt("EarthChunkY", 0);
	c.starts = pointsOf(prefs.getAsciiString("EarthStarts", AsciiString::TheEmptyString));
	c.docks = pointsOf(prefs.getAsciiString("EarthDocks", AsciiString::TheEmptyString));
	c.mine = prefs.getInt("EarthMine", 0);
	Bool known = FALSE;
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i) known = known || kWindows[i] == c.window;
	c.chosen = known && !c.place.name.isEmpty() && c.starts.size() >= 2;
	for (size_t i = 0; i < c.starts.size(); ++i)
		if (c.starts[i].x < 0.0f || c.starts[i].y < 0.0f || c.starts[i].x > c.side() || c.starts[i].y > c.side()) c.chosen = FALSE;
	if (c.mine < 0 || c.mine >= (Int)c.starts.size()) c.mine = 0;
	s_choice = c.chosen ? c : Choice();
}

// ------------------------------------------------------------------------------------------------ a test aid
// ZHE_EARTHSKIRMISH=<place>: the whole way with nobody at the mouse - the skirmish screen, SELECT PLACE, the place searched, an
// arena of ZHE_WINDOW chunks and ZHE_SKIRMISH_PLAYERS starts, USE THIS PLACE, PLAY GAME (<place> = saved: the last match's
// place and players again, PLAY GAME alone). ZHE_MENUHOLD=picker|lobby: it stays
// there (a picture of the menu). ZHE_PACKARENA=1: SAVE ARENA first, and the match is played from the file.
// ZHE_SKIRMISH_ARMY=<PlayerTemplate>|observer, ZHE_SKIRMISH_AI=easy|medium|hard, ZHE_SKIRMISH_MONEY=<n>
Int s_auto = -1;				///< -1 unread, 0 off or done, 1 the main menu, 2 the picker, 3 its starts, 4 PLAY GAME, 5 ... once the arena is saved
Int s_autoPlayers = 2;
Bool s_autoAsked = FALSE, s_autoPanned = FALSE;

Bool autoHold(const char *where)
{
	const char *hold = getenv("ZHE_MENUHOLD");
	return hold != nullptr && strcmp(hold, where) == 0;
}

void autoSlots()
{
	const char *army = getenv("ZHE_SKIRMISH_ARMY"), *ai = getenv("ZHE_SKIRMISH_AI"), *money = getenv("ZHE_SKIRMISH_MONEY");
	if (army != nullptr && army[0] != '\0')
		TheSkirmishGameInfo->getSlot(0)->setPlayerTemplate(strcmp(army, "observer") == 0 ? PLAYERTEMPLATE_OBSERVER :
			ThePlayerTemplateStore->getTemplateNumByName(AsciiString(army)));
	playersToStarts();
	for (Int i = 1; i < (Int)s_choice.starts.size(); ++i) {
		GameSlot *slot = TheSkirmishGameInfo->getSlot(i);
		slot->setState(ai != nullptr && ai[0] == 'e' ? SLOT_EASY_AI : ai != nullptr && ai[0] == 'h' ? SLOT_BRUTAL_AI : SLOT_MED_AI);
		slot->setPlayerTemplate(PLAYERTEMPLATE_RANDOM);
		slot->setTeamNumber(-1);
	}
	if (money != nullptr && atoi(money) > 0) {
		Money cash;
		cash.deposit((UnsignedInt)atoi(money), FALSE, FALSE);
		TheSkirmishGameInfo->setStartingCash(cash);
	}
	refreshLobby();
}

void autoStep()
{
	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (!TheShell->isAnimFinished() || !TheTransitionHandler->isFinished()) return;
	if (s_auto == 2 && strcmp(getenv("ZHE_EARTHSKIRMISH"), "saved") == 0 && !s_choice.saved.isEmpty()) {		// (no server needed)
		s_auto = 0;
		if (!autoHold("lobby")) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)stockWindow("ButtonStart"), 0);
		return;
	}
	if (state != GXWorldStreamInterface::STATE_READY && state != GXWorldStreamInterface::STATE_SESSION_READY) return;
	if (!TheWorldStream->arenaKnown()) return;
	if (s_auto == 2) {
		const char *window = getenv("ZHE_WINDOW"), *players = getenv("ZHE_SKIRMISH_PLAYERS");
		if (strcmp(getenv("ZHE_EARTHSKIRMISH"), "saved") == 0) {
			if (!s_choice.chosen) { s_auto = 0; return; }
			if (!arenaIs(s_choice)) return;		// (its picture is asked for by the screen)
			s_auto = 0;
			if (!autoHold("lobby")) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)stockWindow("ButtonStart"), 0);
			return;
		}
		s_choice = Choice();
		pickerOpen();
		if (s_pick.panel == nullptr) return;
		for (Int i = 0; window != nullptr && i < (Int)ARRAY_SIZE(kWindows); ++i)
			if (kWindows[i] == atoi(window)) s_pick.at.window = kWindows[i];
		if (players != nullptr && atoi(players) >= 2) s_autoPlayers = atoi(players) < kMostStarts ? atoi(players) : kMostStarts;
		s_pick.want = s_autoPlayers;
		UnicodeString place;
		place.translate(AsciiString(getenv("ZHE_EARTHSKIRMISH")));
		GadgetTextEntrySetText(s_pick.entry, place);
		pickerLabels();
		pickerSearch();
		s_autoAsked = FALSE;
		s_auto = 3;
	} else if (s_auto == 3) {
		if (s_pick.panel == nullptr) { s_auto = 0; return; }
		if (!s_pick.at.chosen || s_pick.pending || !s_pick.checked || !pickerShown()) return;
		if ((Int)s_pick.at.starts.size() < s_autoPlayers && !s_autoAsked) {		// SUGGEST: the arena moves until they fit
			s_autoAsked = TRUE;
			s_pick.want = s_autoPlayers;
			pickerAsk(GXWorldStreamInterface::ARENA_FOR_ALL, TRUE, FALSE);
			return;
		}
		// ZHE_MENUPAN=<x>,<y>: the map dragged once by so many hundredths of its side
		const char *pan = getenv("ZHE_MENUPAN");
		if (pan != nullptr && strchr(pan, ',') != nullptr && !s_autoPanned) {
			s_autoPanned = TRUE;
			Int x, y, side;
			mapFrame(&x, &y, &side);
			panTo(atoi(pan) * side / 100, atoi(strchr(pan, ',') + 1) * side / 100);
			panDone();
			return;
		}
		if (autoHold("picker")) { s_auto = 0; return; }
		pickerUse();
		s_auto = 4;
	} else if (s_auto == 4) {
		s_auto = 0;
		autoSlots();
		if (getenv("ZHE_PACKARENA") != nullptr && getenv("ZHE_PACKARENA")[0] == '1') {
			keepArena();
			s_auto = 5;
			return;
		}
		if (!autoHold("lobby")) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)stockWindow("ButtonStart"), 0);
	} else if (s_auto == 5) {
		s_auto = 0;
		if (s_choice.saved.isEmpty()) return;
		if (!autoHold("lobby")) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)stockWindow("ButtonStart"), 0);
	}
}

/// SKIRMISH from the world on this screen: its slots filled and PLAY GAME pressed; after the match, back into the world.
/// TRUE: nothing else this frame
Bool worldStep()
{
	if (!TheShell->isAnimFinished() || !TheTransitionHandler->isFinished()) return TRUE;
	if (s_world == 4) {
		s_world = 0;
		s_worldStarted = FALSE;
		GXWorldExploreReturn(s_worldChoice.place);
		GameWindow *back = stockWindow("ButtonBack");
		if (back != nullptr) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)back, 0);
		return TRUE;
	}
	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if ((state != GXWorldStreamInterface::STATE_READY && state != GXWorldStreamInterface::STATE_SESSION_READY) || !TheWorldStream->arenaKnown())
		return FALSE;
	s_world = 3;
	s_worldStarted = FALSE;
	playersToStarts();
	const SlotState ai = s_worldAi <= 0 ? SLOT_EASY_AI : s_worldAi >= 2 ? SLOT_BRUTAL_AI : SLOT_MED_AI;
	for (Int i = 1; i < (Int)s_choice.starts.size() && i < MAX_SLOTS; ++i)
		TheSkirmishGameInfo->getSlot(i)->setState(ai);
	refreshLobby();
	if (!s_worldLobby) TheWindowManager->winSendSystemMsg(s_lobby, GBM_SELECTED, (WindowMsgData)stockWindow("ButtonStart"), 0);
	return TRUE;
}

} // namespace

Int GXEarthSkirmishWindow()
{
	UserPreferences prefs;
	prefs.load(GXEarthSkirmish::preferencesFile());
	const Int window = prefs.getInt("EarthWindow", 13);
	for (Int i = 0; i < (Int)ARRAY_SIZE(kWindows); ++i)
		if (kWindows[i] == window) return window;
	return 13;
}

void GXEarthSkirmishFromWorld(const GXWorldPlace &place, Int window, Int cx0, Int cy0, const std::vector<GXArenaPoint> &starts, Int mine, Int ai, Bool lobby)
{
	Choice c;
	c.chosen = starts.size() >= 2;
	c.place = place;
	c.window = window;
	c.cx0 = cx0;
	c.cy0 = cy0;
	c.starts = starts;
	c.mine = mine >= 0 && mine < (Int)starts.size() ? mine : 0;
	s_worldChoice = c;
	s_worldAi = ai;
	s_worldLobby = lobby;
	s_world = c.chosen ? 1 : 0;
	s_worldStarted = FALSE;
}

// ------------------------------------------------------------------------------------------------ the main menu
void GXEarthSkirmish::mainMenuInit(GameWindow *parentMainMenu)
{
	s_earth = FALSE;
	gxMapPreviewOf = nullptr;
	forgetMap();
	s_menuTemplate = s_menuButton = nullptr;
	if (TheWorldStream == nullptr || parentMainMenu == nullptr) return;
	// (MainMenuInit runs again over the same windows: the button is there already)
	GameWindow *skirmish = TheWindowManager->winGetWindowFromId(parentMainMenu, TheNameKeyGenerator->nameToKey("MainMenu.wnd:ButtonSkirmish"));
	if (skirmish == nullptr) return;
	s_menuButton = TheWindowManager->winGetWindowFromId(parentMainMenu, TheNameKeyGenerator->nameToKey("GXEarthSkirmish:Button"));
	s_menuTemplate = skirmish;
	if (s_menuButton != nullptr) return;

	// SOLO PLAY's column: the campaigns, the challenge, SKIRMISH, and BACK. Ours goes under SKIRMISH: some layouts have a free
	// row there, in the others the column is pitched closer (as GXWorldExploreMenuInit does with the first column)
	static const char *const names[] = { "MainMenu.wnd:ButtonUSA", "MainMenu.wnd:ButtonGLA", "MainMenu.wnd:ButtonChina",
		"MainMenu.wnd:ButtonChallenge", "MainMenu.wnd:ButtonSkirmish", "MainMenu.wnd:ButtonSingleBack" };
	struct Row { GameWindow *w; Int x, y, width, height; };
	std::vector<Row> column;
	for (Int i = 0; i < (Int)ARRAY_SIZE(names); ++i) {
		Row r;
		r.w = TheWindowManager->winGetWindowFromId(parentMainMenu, TheNameKeyGenerator->nameToKey(names[i]));
		if (r.w == nullptr || r.w->winGetParent() != skirmish->winGetParent()) continue;
		r.w->winGetPosition(&r.x, &r.y);
		r.w->winGetSize(&r.width, &r.height);
		size_t k = 0;
		while (k < column.size() && column[k].y <= r.y) ++k;
		column.insert(column.begin() + k, r);
	}
	size_t own = 0;
	while (own < column.size() && column[own].w != skirmish) ++own;
	if (own == 0 || own >= column.size()) return;
	const Row at = column[own];
	const Int gap = at.y - (column[own - 1].y + column[own - 1].height);
	if (gap < 0) return;
	Int x = at.x, y = at.y + at.height + gap, height = at.height;
	if (own + 1 < column.size() && y + height + gap / 2 > column[own + 1].y) {
		const Int top = column[0].y, bottom = column.back().y + column.back().height, rows = (Int)column.size() + 1;
		height = (bottom - top - gap * (rows - 1)) / rows;
		if (height < 12) return;
		for (size_t i = 0; i < column.size(); ++i) {
			const Int k = (Int)i + (i > own ? 1 : 0);
			column[i].w->winSetSize(column[i].width, height);
			column[i].w->winSetPosition(column[i].x, top + k * (height + gap));
		}
		y = top + ((Int)own + 1) * (height + gap);
	}
	s_menuButton = CodeGuiButtonLike(skirmish, "MainMenu.wnd:ButtonSkirmish", "GXEarthSkirmish:Button", x, y, at.width, height, L"EARTH SKIRMISH");
	if (s_menuButton != nullptr) s_menuButton->winHide(skirmish->winIsHidden());
}

void GXEarthSkirmish::mainMenuUpdate()
{
	if (s_world == 1 && TheShell->isAnimFinished() && TheTransitionHandler->isFinished()) {
		GameWindow *solo = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("MainMenu.wnd:ButtonSinglePlayer"));
		if (solo != nullptr && !solo->winIsHidden()) {
			s_world = 2;
			choose(TRUE);
			TheShell->push("Menus/SkirmishGameOptionsMenu.wnd");
			return;
		}
	}
	if (s_auto < 0) {
		const char *place = getenv("ZHE_EARTHSKIRMISH");
		s_auto = place != nullptr && place[0] != '\0' && TheWorldStream != nullptr ? 1 : 0;
	}
	if (s_auto == 1 && TheShell->isAnimFinished() && TheTransitionHandler->isFinished()) {
		GameWindow *solo = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("MainMenu.wnd:ButtonSinglePlayer"));
		if (solo != nullptr && !solo->winIsHidden()) {
			s_auto = 2;
			choose(TRUE);
			TheShell->push("Menus/SkirmishGameOptionsMenu.wnd");
			return;
		}
	}
	if (s_menuButton == nullptr || s_menuTemplate == nullptr) return;
	const Bool hide = s_menuTemplate->winIsHidden();
	if (s_menuButton->winIsHidden() != hide) s_menuButton->winHide(hide);
}

void GXEarthSkirmish::mainMenuShutdown() { s_menuButton = s_menuTemplate = nullptr; }

Bool GXEarthSkirmish::isMenuButton(GameWindow *control) { return control != nullptr && control == s_menuButton; }

void GXEarthSkirmish::choose(Bool earth) { s_earth = earth && TheWorldStream != nullptr; }

// ------------------------------------------------------------------------------------------------ the skirmish screen
Bool GXEarthSkirmish::active() { return s_earth; }

AsciiString GXEarthSkirmish::preferencesFile()
{
	AsciiString name("EarthSkirmish.ini");
	if (rts::ClientInstance::getInstanceId() > 1u) name.format("EarthSkirmish_Instance%.2u.ini", rts::ClientInstance::getInstanceId());
	return name;
}

void GXEarthSkirmish::lobbyOpening()
{
	if (!s_earth) return;
	TheWorldStream->connect();
	gxMapPreviewOf = previewOf;
	const Choice before = s_choice;
	UserPreferences prefs;
	prefs.load(preferencesFile());
	load(prefs);
	if (s_world == 2) s_choice = s_worldChoice;						// SKIRMISH from the world
	else if (s_world == 3 && s_worldStarted) s_world = 4;
	// (back from a match: the very same place, to the last bit - its picture is still here)
	if (before.chosen && s_choice.chosen && before.window == s_choice.window && before.cx0 == s_choice.cx0 && before.cy0 == s_choice.cy0 &&
			fabs(before.place.lat - s_choice.place.lat) < 1.0e-7 && fabs(before.place.lon - s_choice.place.lon) < 1.0e-7)
		s_choice.place = before.place;
	s_askedForLobby = s_go = FALSE;
	s_lobbySerial = s_lobbyCheck = -1;
	enterMap();
}

AsciiString GXEarthSkirmish::lobbyMap() { return matchMap(); }

void GXEarthSkirmish::lobbySlotsRead()
{
	if (!s_earth || TheSkirmishGameInfo == nullptr) return;
	const Int n = s_choice.chosen ? (Int)s_choice.starts.size() : 0;
	for (Int i = 0; i < MAX_SLOTS; ++i) {
		GameSlot *slot = TheSkirmishGameInfo->getSlot(i);
		if (slot != nullptr && slot->getStartPos() >= n) slot->setStartPos(-1);
	}
	TheSkirmishGameInfo->getSlot(0)->setMapAvailability(TRUE);
}

void GXEarthSkirmish::lobbyBuild(GameWindow *screen)
{
	if (!s_earth || screen == nullptr) return;
	s_lobby = screen;
	GameWindow *title = stockWindow("StaticTextTitle");
	if (title != nullptr) {
		moveTo(title, 46, 43, 500, 79);
		GadgetStaticTextSetText(title, UnicodeString(L"EARTH SKIRMISH"));
	}
	GameWindow *selectMap = stockWindow("ButtonSelectMap");
	if (selectMap != nullptr) GadgetButtonSetText(selectMap, UnicodeString(L"SELECT PLACE"));

	// the map's picture is a square here, as wide as its column; what is under it goes down: the two buttons, the two limits
	moveTo(stockWindow("MapWindow"), 583, 115, 747, 273);
	moveTo(stockWindow("TextEntryMapDisplay"), 570, 274, 754, 295);
	moveTo(selectMap, 581, 296, 747, 318);
	moveTo(stockWindow("CheckboxLimitSuperweapons"), 593, 344, 745, 364);
	moveTo(stockWindow("CheckboxLimitArmies"), 593, 365, 745, 385);
	if (selectMap != nullptr) {
		// (back from a match the screen's init runs again over the same windows: it is there already)
		s_keep = TheWindowManager->winGetWindowFromId(screen, TheNameKeyGenerator->nameToKey("GXEarthSkirmish:Keep"));
		if (s_keep == nullptr) {
			Int kx, ky, kw, kh, ox, oy;
			selectMap->winGetParent()->winGetScreenPosition(&ox, &oy);
			CodeGuiMapAuthoredRect(581, 320, 747, 342, &kx, &ky, &kw, &kh);
			s_keep = CodeGuiRetailButton(selectMap->winGetParent(), kx - ox, ky - oy, kw, kh, "GXEarthSkirmish:Keep", L"SAVE ARENA",
				L"Keeps this arena among your maps: it can be played again without the world server, here or in SKIRMISH.");
			if (s_keep != nullptr) s_keep->winSetOwner(screen);
		}
	}

	// the battle honours' place is the Earth's: how to start, the fog, the light
	GameWindow *left = stockWindow("StaticTextBestStreak"), *right = stockWindow("ListboxInfo");
	static const char *const honours[] = { "StaticTextBestStreak", "StaticTextBestStreakValue", "StaticTextStreak", "StaticTextStreakValue",
		"StaticTextWins", "StaticTextWinsValue", "StaticTextLosses", "StaticTextLossesValue", "ListboxInfo", "StaticTextBattleHonors", "ButtonReset" };
	for (Int i = 0; i < (Int)ARRAY_SIZE(honours); ++i) {
		s_honour[i] = stockWindow(honours[i]);
		if (s_honour[i] != nullptr) s_honour[i]->winHide(TRUE);
	}
	if (left == nullptr || right == nullptr) return;

	// as deep among their neighbours as what they stand for: the starting cash's list opens over them
	auto under = [](GameWindow *w, GameWindow *aheadOf) {
		if (w == nullptr) return;
		TheWindowManager->unlinkChildWindow(w);
		TheWindowManager->insertWindowAheadOf(w, aheadOf);
	};
	// (back from a match the screen's init runs again over the same windows: ours are there already)
	auto there = [&](const char *id) { return TheWindowManager->winGetWindowFromId(screen, TheNameKeyGenerator->nameToKey(id)); };
	Int x, y, width, height, px, py;
	struct Option { GameWindow **w; const char *id; const WideChar *tip; };
	const Option options[] = {
		{ &s_startAs, "GXEarthSkirmish:StartAs", L"How the match begins for you. V changes it at any time." },
		{ &s_fog, "GXEarthSkirmish:Fog", L"Off: you see everything. On: grey where none of your units look. Map black: what you have not seen yet is black, the land beyond the arena too." },
		{ &s_time, "GXEarthSkirmish:Time", L"The light, sky and water of the match." } };
	left->winGetParent()->winGetScreenPosition(&px, &py);
	for (Int i = 0; i < 3; ++i) {
		*options[i].w = there(options[i].id);
		if (*options[i].w != nullptr) continue;
		CodeGuiMapAuthoredRect(64, 396 + i * 34, 285, 422 + i * 34, &x, &y, &width, &height);
		*options[i].w = CodeGuiRetailButton(left->winGetParent(), x - px, y - py, width, height, options[i].id, L"", options[i].tip);
		if (*options[i].w != nullptr) {
			(*options[i].w)->winSetOwner(screen);
			under(*options[i].w, left);
		}
	}
	right->winGetParent()->winGetScreenPosition(&px, &py);
	static const char *const lineIds[] = { "GXEarthSkirmish:Line0", "GXEarthSkirmish:Line1", "GXEarthSkirmish:Line2", "GXEarthSkirmish:Line3" };
	for (Int i = 0; i < 4; ++i) {
		s_line[i] = there(lineIds[i]);
		if (s_line[i] != nullptr) continue;
		CodeGuiMapAuthoredRect(308, 393 + i * 26, 742, 418 + i * 26, &x, &y, &width, &height);
		s_line[i] = CodeGuiLabel(right->winGetParent(), x - px, y - py, width, height, lineIds[i], L"", FALSE, CodeGuiAtLeast(CodeGuiScaleY(8), 9));
		under(s_line[i], right);
	}
	if (s_line[3] != nullptr) s_line[3]->winSetEnabledTextColors(GameMakeColor(255, 190, 80, 255), GameMakeColor(0, 0, 0, 255));
	showOptions();
}

void GXEarthSkirmish::lobbyClosed()
{
	if (s_pick.panel != nullptr) pickerClose();
	waitClose();
	s_lobby = s_startAs = s_fog = s_time = s_keep = nullptr;
	for (Int i = 0; i < 4; ++i) s_line[i] = nullptr;
	for (Int i = 0; i < (Int)ARRAY_SIZE(s_honour); ++i) s_honour[i] = nullptr;
	if (s_earth && TheWorldStream != nullptr) TheWorldStream->leaveArena();		// (nothing when a match takes it over)
	if (s_world == 3 && !s_worldStarted) s_world = 0;		// (left without a match: the next screen is an ordinary one)
}

void GXEarthSkirmish::save(UserPreferences &prefs)
{
	if (!s_earth) return;
	prefs.setInt("EarthStartAs", s_startView);
	prefs.setInt("EarthFog", s_worldView);
	prefs.setInt("EarthTimeOfDay", s_timeOfDay);
	if (!s_choice.chosen) return;
	AsciiString text;
	prefs.setAsciiString("EarthSaved", s_choice.saved.isEmpty() ? AsciiString::TheEmptyString : s_choice.savedName);
	text.format("%.9f", s_choice.place.lat);
	prefs.setAsciiString("EarthLat", text);
	text.format("%.9f", s_choice.place.lon);
	prefs.setAsciiString("EarthLon", text);
	prefs.setAsciiString("EarthPlace", UnicodeStringToQuotedPrintable(s_choice.place.name));
	prefs.setInt("EarthWindow", s_choice.window);
	prefs.setInt("EarthChunkX", s_choice.cx0);
	prefs.setInt("EarthChunkY", s_choice.cy0);
	prefs.setAsciiString("EarthStarts", pointsText(s_choice.starts));
	prefs.setAsciiString("EarthDocks", pointsText(s_choice.docks));
	prefs.setInt("EarthMine", s_choice.mine);
}

Bool GXEarthSkirmish::selected(GameWindow *control)
{
	if (!s_earth || control == nullptr) return FALSE;
	if (control == s_keep) {
		keepArena();
		return TRUE;
	}
	if (control == s_startAs) s_startView = (s_startView + 1) % 3;
	else if (control == s_fog) s_worldView = (s_worldView + 1) % 3;
	else if (control == s_time) s_timeOfDay = (s_timeOfDay + 1) % 5;
	else return FALSE;
	showOptions();
	return TRUE;
}

Bool GXEarthSkirmish::hasPlace() { return s_choice.chosen; }

void GXEarthSkirmish::selectPlace() { if (s_earth) pickerOpen(); }

Bool GXEarthSkirmish::start()
{
	if (!s_earth || TheSkirmishGameInfo == nullptr) return FALSE;
	if (!s_choice.chosen) {
		pickerOpen();
		return FALSE;
	}
	if (!s_choice.saved.isEmpty()) {		// (12/12/2026) all of it is in its file
		UnicodeString why;
		if (!TheWorldStream->checkPackedArena(s_choice.saved, &why)) {
			MessageBoxOk(UnicodeString(L"EARTH SKIRMISH"), why, nullptr);
			return FALSE;
		}
		drawStart();
		s_go = TRUE;			// (lobbyUpdate says so)
		return TRUE;
	}
	const GXWorldStreamInterface::State state = TheWorldStream->getState();
	if (state == GXWorldStreamInterface::STATE_OFFLINE || !TheWorldStream->arenaKnown()) {
		MessageBoxOk(UnicodeString(L"EARTH SKIRMISH"), UnicodeString(state == GXWorldStreamInterface::STATE_OFFLINE ?
			L"The world server is not running. Start the game with \"Play OpenWorld.cmd\"." :
			L"The world server is an older one. Close it and start the game again with \"Play OpenWorld.cmd\"."), nullptr);
		return FALSE;
	}
	const Int mine = drawStart();
	TheWorldStream->setSettings(matchSettings(s_choice.window));
	TheWorldStream->openMatch(s_choice.place, s_choice.window, s_choice.cx0, s_choice.cy0, s_choice.starts, mine);
	if (TheWorldStream->getState() != GXWorldStreamInterface::STATE_OPENING) {
		MessageBoxOk(UnicodeString(L"EARTH SKIRMISH"), UnicodeString(L"The world server is busy. Try again in a moment."), nullptr);
		return FALSE;
	}
	waitOpen(FALSE);
	if (s_world == 3) s_worldStarted = TRUE;
	return TRUE;
}

GXWorldSettings GXEarthSkirmish::matchSettings(Int window)
{
	if (!s_earth) {				// (the stock skirmish on a saved arena: as the Earth skirmish was last left)
		UserPreferences prefs;
		prefs.load(preferencesFile());
		loadLook(prefs);
	}
	const GameInfo *game = TheGameInfo != nullptr ? TheGameInfo : TheSkirmishGameInfo;
	const GameSlot *me = game != nullptr && game->getLocalSlotNum() >= 0 ? game->getConstSlot(game->getLocalSlotNum()) : nullptr;
	GXWorldSettings settings = GXWorldExploreSettings();
	settings.skirmishMode = TRUE;
	settings.window = window;
	settings.buildings = settings.roads = settings.trees = TRUE;
	if (settings.buildingMode == GXWorldSettings::BUILDINGS_OFF) settings.buildingMode = GXWorldSettings::BUILDINGS_FAR;
	if (settings.treeMode == GXWorldSettings::TREES_OFF) settings.treeMode = GXWorldSettings::TREES_OPTIMIZED;
	settings.worldView = s_worldView;
	settings.timeOfDay = s_timeOfDay;
	settings.startView = me == nullptr || me->getPlayerTemplate() == PLAYERTEMPLATE_OBSERVER ? GXWorldSettings::START_COMMANDER : s_startView;
	return settings;
}

GXEarthSkirmish::Event GXEarthSkirmish::lobbyUpdate()
{
	if (!s_earth || s_lobby == nullptr || TheWorldStream == nullptr) return EVENT_NONE;
	for (Int i = 0; i < (Int)ARRAY_SIZE(s_honour); ++i)
		if (s_honour[i] != nullptr && !s_honour[i]->winIsHidden()) s_honour[i]->winHide(TRUE);
	const GXWorldStreamInterface::State state = TheWorldStream->getState();		// (the messages are read here)
	if (s_go) {
		s_go = FALSE;
		return EVENT_START;
	}
	if (s_wait != nullptr) return waitUpdate();
	if ((s_world == 2 || s_world == 4) && worldStep()) return EVENT_NONE;
	if (s_auto >= 2) autoStep();
	if (s_pick.panel != nullptr) {
		pickerUpdate();
		return EVENT_NONE;
	}
	// the place's picture for the screen: what is here already, or asked for once the server answers
	const Int serial = TheWorldStream->getArena().serial;
	if (arenaIs(s_choice)) {
		if (serial != s_lobbySerial) {
			s_lobbySerial = serial;
			if (TheWorldStream->arenaAtServer()) TheWorldStream->checkStarts(s_choice.starts);		// the docks, for the picture
			refreshLobby();
		}
	} else if (s_choice.chosen && s_choice.saved.isEmpty() && !s_askedForLobby && state == GXWorldStreamInterface::STATE_READY && TheWorldStream->arenaKnown()) {
		s_askedForLobby = TRUE;
		TheWorldStream->askArena(s_choice.place, s_choice.window, 0, GXWorldStreamInterface::ARENA_STAYS, TRUE, s_choice.cx0, s_choice.cy0);
	}
	const GXArenaCheck &check = TheWorldStream->getCheck();
	if (check.serial != s_lobbyCheck) {
		s_lobbyCheck = check.serial;
		if (check.ok && check.docks.size() == s_choice.starts.size() && arenaIs(s_choice)) {
			s_choice.docks = check.docks;
			refreshLobby();
		}
	}
	showServer();
	return EVENT_NONE;
}
