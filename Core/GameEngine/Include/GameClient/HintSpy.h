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

// FILE: HintSpy.h ///////////////////////////////////////////////////////////
// Author: Steven Johnson, Dec 2001

#pragma once

#include "GameClient/InGameUI.h"

//-----------------------------------------------------------------------------
class HintSpyTranslator : public GameMessageTranslator
{
public:
	virtual GameMessageDisposition translateGameMessage(const GameMessage *msg) override;
	virtual ~HintSpyTranslator() override { }
};

// GeneralsX: a rally point this machine has sent and logic has not run yet. In a network match logic runs it a run-ahead
// later, and until then the flag and the line stayed where they were; they go where the player clicked at once (Reforged
// 44d69189, Olcay Seygan). nullptr unless one is waiting on logic for this building. Client only: logic reads none of it.
const Coord3D *gxPendingRallyPoint( ObjectID building );
// What a building's rally flag and line show: the one waiting on logic, else the building's own.
inline const Coord3D *gxRallyPointToShow( ObjectID building, const Coord3D *own )
{
	const Coord3D *pending = gxPendingRallyPoint( building );
	return pending != nullptr ? pending : own;
}
void gxPendingRallyReset();	///< InGameUI::reset: a new match or a load starts with none
