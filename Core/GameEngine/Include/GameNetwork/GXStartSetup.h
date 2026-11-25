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

// GeneralsX: (desync-commander-1123) THE LOBBY SETUP A MATCH SIMULATES, AS ONE NUMBER.
//
// Every lobby field the simulation reads, and nothing it does not: two peers whose setups hash alike start the same game. It
// is NOT a hash of GameInfoToAsciiString - that string also carries the writer's net prefix, every seat's address, port, NAT
// behaviour, accept and has-map flags (none of which the simulation reads), and it comes back empty on overflow.
// Used by the out-of-sync report (its "setup:" line) and by the start-options check (a peer that would start on stale
// lobby options). Engine-free, so scripts/test/start-setup-test.cpp proves it alone; GameInfo.cpp fills it
// (gxStartSetupFromGame).
//
// Hashed, in order: the portable map path (lower-cased), map CRC, map size, map contents mask, map data hash, seed, CRC interval,
// superweapon restriction, starting cash, old factions only, the stress option, host cheats on/off, the Pro Rules mask; then per slot: state
// (AI difficulty / human), colour, player template (observer included), start position, team - an open or closed seat is
// all zero (the countdown closes open seats). The map's NAME is in: a same-bytes copy under another name changes name-keyed
// lookups (water), so it must refuse, not start.
// Left out on purpose: names, lobby name, addresses, ports, NAT, accept, has-map, use-stats, AI colour mode (replay only)
// and the admin mask (its own authoritative copy rides MSG_GAME_START).
// GeneralsX: (lobby-start-0981f) The Pro Rules mask is IN, although its own authoritative copy rides
// MSG_GAME_START too: an accept is a player's yes to the rules it saw, so an accept for the old mask must not count after the
// host changes it (net-kill-gates.sh stale-pro-rules). A joiner adopts the start's mask before it hashes its copy
// (LANAPIhandlers.cpp handleGameStart), so the start's own check is unchanged; the out-of-sync report's setup hash carries it.

#pragma once

#include <cstddef>
#include <cstring>

enum { GX_START_SETUP_SEATS = 34, GX_START_SETUP_MAP_MAX = 260 };

struct GXStartSetupSeat
{
	int state;		///< SlotState
	int color;
	int playerTemplate;
	int startPos;
	int team;
};

struct GXStartSetup
{
	char map[GX_START_SETUP_MAP_MAX];	///< the PORTABLE map path; hashed lower-cased
	unsigned mapCrc;
	unsigned mapSize;
	unsigned mapContents;
	unsigned mapDataHash;
	unsigned seed;
	unsigned crcInterval;
	unsigned superweapons;
	unsigned cash;
	unsigned oldFactionsOnly;
	unsigned stress;					///< FNV-1a 32 of the stress option's own text form, 0 when off
	unsigned hostCheats;
	unsigned proRules;					///< GXProRules mask, 0 = off
	GXStartSetupSeat seats[GX_START_SETUP_SEATS];
};

inline unsigned gxStartSetupMix(unsigned h, unsigned v)
{
	for (int i = 0; i < 4; ++i)
	{
		h ^= (v >> (8 * i)) & 0xFFu;
		h *= 16777619u;					// FNV-1a 32 prime
	}
	return h;
}

/// FNV-1a 32 over the fields above. Unused seats must be zeroed by the caller (gxStartSetupFromGame memsets the struct).
inline unsigned gxStartSetupHash(const GXStartSetup &s)
{
	unsigned h = 2166136261u;			// FNV-1a 32 offset basis
	for (size_t i = 0; i < sizeof(s.map) && s.map[i] != '\0'; ++i)
	{
		const char c = s.map[i];
		h ^= (unsigned char)((c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c);
		h *= 16777619u;
	}
	const unsigned fields[] = { s.mapCrc, s.mapSize, s.mapContents, s.mapDataHash, s.seed, s.crcInterval, s.superweapons,
		s.cash, s.oldFactionsOnly, s.stress, s.hostCheats, s.proRules };
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
		h = gxStartSetupMix(h, fields[i]);
	for (int i = 0; i < GX_START_SETUP_SEATS; ++i)
	{
		const GXStartSetupSeat &t = s.seats[i];
		h = gxStartSetupMix(h, (unsigned)t.state);
		h = gxStartSetupMix(h, (unsigned)t.color);
		h = gxStartSetupMix(h, (unsigned)t.playerTemplate);
		h = gxStartSetupMix(h, (unsigned)t.startPos);
		h = gxStartSetupMix(h, (unsigned)t.team);
	}
	return h;
}
