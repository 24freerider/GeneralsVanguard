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

// FILE: GXEarthSkirmish.h ////////////////////////////////////////////////////////////////////////
// GeneralsX @feature ZeroHourEarth 12/12/2026 EARTH SKIRMISH (HANDOFF/SKIRMISH.md): the SOLO PLAY column's own skirmish on
// a real place. It is the game's skirmish screen (SkirmishGameOptionsMenu.cpp: players, colours, armies, teams, cash) with
// its own saved settings ("EarthSkirmish.ini"), where the map is a place on Earth: SELECT PLACE opens a screen that finds
// the place, shows its arena from above and takes the starts by clicks. PLAY GAME has the world server prepare the match
// (worldserver/skirmish.py) and then starts it as any skirmish. Everything does nothing while the stock skirmish is open.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"

class GameWindow;
struct GXWorldSettings;
class UserPreferences;

namespace GXEarthSkirmish
{
	// ---- the main menu
	void mainMenuInit( GameWindow *parentMainMenu );		///< the button under SKIRMISH; the Earth skirmish is over
	void mainMenuUpdate();
	void mainMenuShutdown();
	Bool isMenuButton( GameWindow *control );
	void choose( Bool earth );													///< which skirmish the screen about to open is

	// ---- the skirmish screen
	Bool active();																			///< it is the Earth skirmish's
	AsciiString preferencesFile();											///< its settings' file
	void lobbyOpening();																///< before anything is read: the settings, the map's entry
	AsciiString lobbyMap();															///< the match's map (GameInfo::setMap)
	void lobbySlotsRead();															///< the saved players are in: their starts within the place's
	void lobbyBuild( GameWindow *screen );							///< its gadgets are made: ours among them
	void lobbyClosed();
	void save( UserPreferences &prefs );
	Bool selected( GameWindow *control );								///< a button of ours was pressed and handled
	Bool hasPlace();																		///< a place is chosen
	void selectPlace();																	///< SELECT PLACE
	Bool start();																				///< PLAY GAME: the match is being prepared (FALSE: it cannot, the player was told)
	/// (12/12/2026) An arena of so many chunks as the player last chose to look at one: fog, light, START AS. A match played from its
	/// file takes it, whichever menu it was started in (GXWorldStream::enterPacked).
	GXWorldSettings matchSettings( Int window );
	enum Event { EVENT_NONE, EVENT_START, EVENT_CANCELLED };
	Event lobbyUpdate();																///< every frame; EVENT_START: the world is in, start the game
}
