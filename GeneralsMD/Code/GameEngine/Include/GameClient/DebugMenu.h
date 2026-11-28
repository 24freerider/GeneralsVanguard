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

// FILE: DebugMenu.h ///////////////////////////////////////////////////////////////////////////////
// Desc:   Code-built Debug overlay: stats, live player panel, LAN-safe cheats, camera tuning,
//         config and saves
///////////////////////////////////////////////////////////////////////////////////////////////////

/*
** Debug overlay for shell and in-game: an off-stack WindowLayout built with CodeGui, not a Shell screen.
** Cheats are MSG_GX_CHEAT_* network orders (band 1000..1999) run on one stamped frame; peers must run the same binary.
** A second human makes every peer refuse them (gxCheatsAllowed), unless the sender is a relay-proven admin.
** Spawn/delete has its own pane; both panes share one target player.
*/

#pragma once

// USER INCLUDES //////////////////////////////////////////////////////////////
#include "Lib/BaseType.h"

class ThingTemplate;

void DebugMenuOpen  ( void );		///< build (if needed) and show the overlay
void DebugMenuClose ( void );		///< destroy it; safe to call from inside its own button handler
void DebugMenuToggle( void );		///< open if closed, close if open — for the floating button
Bool DebugMenuIsOpen( void );
void DebugMenuForgetTarget( void );	///< GeneralsX: a new match starts with no remembered cheat target (GameClient::reset)
/// GeneralsX: does the Debug menu hold the cursor - an armed power, or Spawn's ghost (click-to-place)? The spectator HUD then
/// lets a map click and Esc reach it.
Bool DebugMenuHoldsCursor( void );
/// GeneralsX: the spectator HUD hands a battlefield left press on: TRUE while the Debug menu holds the cursor, and the press
/// is then its own - the shot or the spawn, or swallowed if an Esc / right-click earlier in the same batch cancelled it. Call
/// once per press.
Bool DebugMenuTakesPress( void );
/// GeneralsX: does a dozer build it (a DOZER_CONSTRUCT command button names it)? The Powers tab's choice between two
/// templates of one general that carry the same power (gxPowerCarriers' preferred).
Bool DebugMenuDozerBuilds( const ThingTemplate *t );

/// Refresh the live readouts. Driven by the overlay's own draw func so the screen is self-contained,
/// but exposed so a per-frame owner (GameClient::update) can drive it too. Idempotent and throttled.
void DebugMenuUpdate( void );

#if defined(GX_TEST_INSTRUMENTS)
/// GeneralsX: GX_TEST_POWERPAL="<frame>:<step>,..." (powers, spawned, close, arm) - drives the Powers / Spawned tabs for
/// a rendered picture run, a TEST INSTRUMENT. Called every client frame by GameClient::update.
void DebugMenuTestScript( void );
#endif
