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

// FILE: GXCheatPalette.h /////////////////////////////////////////////////////////////////////////
// GeneralsX: the Debug menu's Powers tab and Spawned list - the rules, as pure functions over plain values, so
// scripts/test/power-palette-test.sh runs the code the simulation runs. No engine types here.
//
// * gxPowerFireAs: who MSG_GX_CHEAT_FIRE_POWER fires as. Neutral (index 0) may fire ("world strikes"); an observer is
//   refused (observers share one Player and own nothing); a defeated player's strike is the Neutral player's, as a
//   spawn aimed at one is (GameLogic::gxSpawnGoesNeutral).
// * GXCheatLedgerRow / gxLedgerRowHas: every applied spawn and power, one row each, with the object ids its handler
//   created. Object ids are allocated one after another (GameLogic::allocateObjectID), so a handler's objects are the
//   range [firstId, endId). A POWER row also owns what its own objects produce later (the paratroopers a cargo plane
//   drops, the bombs a B-52 releases: DeliverPayload sets their producer to the plane), one hop - never a spawn row,
//   whose spawned War Factory would otherwise claim every tank it ever builds.
// * gxLedgerCountable: "still there" for the readout - alive and not a projectile, a parachute or an inert helper
//   (the power's view object).
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <vector>

enum GXPowerFireAs
{
	GX_POWER_REFUSE = -1,		///< out of range, or an observer
	GX_POWER_AS_TARGET = 0,	///< fire as the named player (Neutral included)
	GX_POWER_AS_NEUTRAL = 1	///< the named player is defeated: the Neutral player fires it
};

/// index: the order's argument 0; playerCount: ThePlayerList->getPlayerCount(); the two flags are that player's.
inline int gxPowerFireAs( int index, int playerCount, bool isObserver, bool isActive )
{
	if( index < 0 || index >= playerCount )
		return GX_POWER_REFUSE;
	if( index == 0 )
		return GX_POWER_AS_TARGET;		// the Neutral player itself; never "active" in Player's sense
	if( isObserver )
		return GX_POWER_REFUSE;
	return isActive ? GX_POWER_AS_TARGET : GX_POWER_AS_NEUTRAL;
}

enum GXLedgerKind
{
	GX_LEDGER_SPAWN = 0,
	GX_LEDGER_POWER = 1
};

struct GXCheatLedgerRow
{
	int						serial;			///< 1, 2, 3 ... in this match; what a removal order names (an index would shift at the cap)
	unsigned int	frame;			///< logic frame the order applied on
	int						kind;				///< GXLedgerKind
	int						what;				///< template id (spawn) or special power id (power)
	int						count;			///< units asked for (spawn) or 1 (power)
	int						aimedAt;		///< the order's argument 0
	int						owner;			///< the player that owns what was made (Neutral for a defeated target)
	int						sender;			///< the player index the order came from
	unsigned int	firstId;		///< first object id the handler created
	unsigned int	endId;			///< one past the last
	unsigned int	level;			///< a power's level as its science's name id (GXWireId.h); 0 = the player's own
};

/// Is the object (id, producer id) one of row's? 0 is INVALID_ID and never a member.
inline bool gxLedgerRowHas( const GXCheatLedgerRow &row, unsigned int id, unsigned int producerId )
{
	if( id != 0 && id >= row.firstId && id < row.endId )
		return true;
	return row.kind == GX_LEDGER_POWER && producerId != 0 && producerId >= row.firstId && producerId < row.endId;
}

/// Counted as "still there" in the Spawned list.
inline bool gxLedgerCountable( bool effectivelyDead, bool destroyed, bool projectile, bool parachute, bool inert )
{
	return !effectivelyDead && !destroyed && !projectile && !parachute && !inert;
}

/// Which rows a DELETE_OBJECTS ledger order names: rowArg > 0 is the row with that serial (any sender may name any row -
/// the gate already decided they may cheat at all); rowArg <= 0 is every row THIS sender made ("Remove all I spawned").
inline bool gxLedgerRowNamed( const GXCheatLedgerRow &row, int rowArg, int sender )
{
	return rowArg > 0 ? row.serial == rowArg : row.sender == sender;
}

/// Cap on rows kept. The oldest drops first; its objects can then no longer be removed from the list.
enum { GX_CHEAT_LEDGER_MAX_ROWS = 100 };

/// The match's ledger. Simulation state on every peer, filled by the cheat handlers on the frame they apply, emptied
/// by GameLogic::reset. Not saved: a loaded game starts with an empty list. Defined in GameLogicDispatch.cpp.
struct GXCheatLedger
{
	std::vector<GXCheatLedgerRow> rows;
	int nextSerial;
	bool battleCheatApplied;	///< an admin cheat that changes the battle applied in a match with a second human
	GXCheatLedger() : nextSerial( 1 ), battleCheatApplied( false ) {}
	void reset() { rows.clear(); nextSerial = 1; battleCheatApplied = false; }
	/// Append a row (serial assigned here), dropping the oldest past the cap.
	void add( GXCheatLedgerRow row )
	{
		row.serial = nextSerial++;
		if( rows.size() >= (size_t)GX_CHEAT_LEDGER_MAX_ROWS )
			rows.erase( rows.begin() );
		rows.push_back( row );
	}
};

GXCheatLedger &gxCheatLedger();
