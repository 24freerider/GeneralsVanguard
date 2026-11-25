/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 GeneralsX contributors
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

// HOST CHEATS: a lobby setting that gives the HOST's slot the tools a relay-proven admin slot has. Not a
// second permission system: the host signs its cheat orders with its own per-match key (GameClient/GXAdminKey.h), the
// start stamps that key beside the admins' (LANAPI.h GXHostCheatWire), and the simulation adds slot 0 to the slots it
// accepts signed orders from - only when the match settings say so. Every peer and a replay decide from the same mask,
// keys and order bytes. The relay-proven admin mask itself is never touched. Test: scripts/test/host-cheats-test.sh.

#pragma once

#include "Common/GXAdminOrder.h"

#include <string.h>

enum { GX_HOST_CHEAT_SLOT = 0 };	///< the host's slot (GameInfo::amIHost): the only one host cheats ever add

inline bool gxHostKeyIsSet( const unsigned char key[32] )
{
	unsigned char any = 0;
	for( int i = 0; key != NULL && i < 32; ++i )
		any |= key[i];
	return any != 0;
}

/// The slots a match accepts signed cheat orders from: `adminMask` (the relay-proven admins, their keys already in
/// `keys`) plus the host's slot when `hostCheats` is on and the start stamped `hostKey`. A host that is already an admin
/// keeps its relay-proven key. Off returns `adminMask` and leaves `keys` alone: exactly the rule without host cheats.
inline unsigned long long gxHostCheatsFold( unsigned long long adminMask, unsigned char keys[][32], bool hostCheats,
                                            const unsigned char hostKey[32] )
{
	const unsigned long long hostBit = 1ull << GX_HOST_CHEAT_SLOT;
	if( !hostCheats || !gxHostKeyIsSet( hostKey ) || ( adminMask & hostBit ) != 0 )
		return adminMask;
	memcpy( keys[GX_HOST_CHEAT_SLOT], hostKey, 32 );
	return adminMask | hostBit;
}

/// A joiner's decision on a start's host-cheat word (LANAPI::handleGameStart): TRUE to refuse the start. The start must
/// say exactly what the joiner's own lobby copy says - on with the very key it announced ("HX=<key>"), or off - so no
/// start delayed from an earlier match (a rejoin resets the start-nonce history) or forged can run this peer on another
/// setting than the host's: a mismatch either way is refused, never adopted.
inline bool gxHostCheatStartRefused( bool startOn, const unsigned char startKey[32], bool lobbyOn,
                                     const unsigned char lobbyKey[32] )
{
	if( startOn != lobbyOn )
		return true;
	return startOn && ( startKey == NULL || lobbyKey == NULL || memcmp( startKey, lobbyKey, 32 ) != 0 );
}

/// GameLogic::gxAdminOrderAccepted's decision: the slot whose stamped key verifies this order, or -1. Every slot in
/// `mask` that `isSender(slot)` says the order's sender occupies is tried, lowest first; `payloadFor(slot, &p)` builds
/// the bytes that slot would have signed (the payload binds the slot, so at most one verifies). On a hit the slot's
/// last sequence number becomes `seq`, so the same order cannot run twice.
template <class IsSender, class PayloadFor>
inline int gxSignedCheatSlot( unsigned long long mask, const unsigned char keys[][32], unsigned int lastSeq[], int slots,
                              unsigned int seq, const unsigned char sig[64], IsSender isSender, PayloadFor payloadFor )
{
	for( int slot = 0; slot < slots && slot < 64; ++slot )
	{
		if( ( mask & ( 1ull << slot ) ) == 0 || !isSender( slot ) )
			continue;
		GXAdminPayload payload;
		payloadFor( slot, &payload );
		if( !gxAdminOrderDecide( &payload, keys[slot], sig, seq, lastSeq[slot] ) )
			continue;
		lastSeq[slot] = seq;
		return slot;
	}
	return -1;
}
