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

// PRO RULES: Zero Hour Reforged's tournament rule set, with each rule a host toggle of its own
// and every other player seeing which are on. The lobby carries the set as "PR=<hex mask>" in the options string (GameInfo.cpp);
// GameLogic copies it once at the start of a new game (GameLogic::getGxProRules), and every rule asks that copy at the door the
// build buttons and the computer players share. Absent = off, so an ordinary lobby's string and game are what they were.
//
// This file holds only what needs no engine: the bits, the wire value, the names each rule matches, the derrick-group count and
// the build-button batch, so scripts/test/pro-rules-test.sh can hold every decision to account. The name tables, the derrick-group
// count and the batch sizes are from Zero Hour Reforged (olcayseygan/CnCGeneralsZH-Reforged 5fe3e798, Common/RTS/Player.cpp and
// GameClient/ControlBar.h, GPL-3.0-or-later, Copyright Olcay Seygan), re-shaped to take plain strings; the per-rule switches are ours,
// and so is NO_SUPERWEAPONS.

#pragma once

#include <ctype.h>
#include <stdio.h>
#include <string.h>

namespace GXProRules
{
	enum : unsigned
	{
		NO_PARTICLE_CANNON				= 1u << 0,	///< the Superweapon General keeps one (Reforged rules 1, 10)
		NO_SCUD_STORM							= 1u << 1,	///< (3)
		SILENT_NUKE_SILO					= 1u << 2,	///< the silo still sells its upgrades; its missile never fires (2, 11)
		NO_AURORA									= 1u << 3,	///< the Air Force General's Alpha Aurora too (4, 5)
		NO_TACTICAL_NUKE_MIG			= 1u << 4,	///< (6)
		NO_DEMO_BIKE							= 1u << 5,	///< a Terrorist cannot board a Combat Cycle (7)
		NO_MICROWAVE_SCAFFOLD			= 1u << 6,	///< a Microwave Tank cannot subdue a building under construction (8)
		NO_BUILD_NEAR_ENEMY				= 1u << 7,	///< no foundation within ENEMY_CLEARANCE of an enemy building (9)
		NO_SUICIDE_BOMB						= 1u << 8,	///< the Demolition General's upgrade (12)
		NO_NEUTRON_SHELLS					= 1u << 9,	///< (13)
		NO_STEALTH_COMANCHE				= 1u << 10,	///< (14)
		CARPET_BOMB_RANK_3				= 1u << 11,	///< the Carpet Bomb only from rank CARPET_BOMB_MIN_RANK (15)
		TWO_DEFENCES_PER_DERRICK	= 1u << 12,	///< DEFENCES_PER_DERRICK own towers per derrick group (16)
		/// Reforged's batch build (not one of its numbered rules: it is always on there). Client only - the button sends that many
		/// of the stock queue orders, so the simulation sees what as many single clicks send (buildBatch). GitHub issue #4.
		SHIFT_PRODUCTION_QUEUE		= 1u << 13,
		NO_SUPERWEAPONS						= 1u << 14,	///< ours: every superweapon structure, the Superweapon General's cannon too
		/// Reforged's Shift placement (always on there, GitHub issue #2): a human's builder, given a Shift placement while it is on a
		/// build, is not taken off it; the site is made and paid at once and waits, with no builder, until that builder is free
		/// (BuildAssistant::buildObjectNow, DozerPrimaryIdleState). Simulation: the 4th argument of MSG_DOZER_CONSTRUCT.
		SHIFT_PLACE_BUILDINGS			= 1u << 15,
		ALL												= 0xFFFFu,	///< Reforged's 17 = tunnels uncapped: nothing to enforce
		/// Saves: the rules the first saves that carry a mask (GameLogic 12, SkirmishGameInfo 7) were written with - all a reader of
		/// those versions knows. A mask with any other bit saves one version later, which such a reader refuses (needsNewerSave).
		SAVE_V1_ALL								= 0x1FFFu
	};

	enum
	{
		COUNT = 16,
		WIRE_MAX = 16,										///< "FFFF" + NUL fits; the room "PR=FFFFFFFF;" needs is in LANAPI.h's budget
		ENEMY_CLEARANCE = 300,						///< past the 225 a Patriot or a Stinger Site reaches on the ground
		DERRICK_GROUP_RADIUS = 300,				///< derricks this close are one group; a tower this close to one counts against it
		DEFENCES_PER_DERRICK = 2,
		CARPET_BOMB_MIN_RANK = 3,
		// SHIFT_PRODUCTION_QUEUE: Reforged's three batches (GameClient/ControlBar.h, olcayseygan 5fe3e798 = d896270545 30/11)
		SHIFT_BATCH = 5,
		CTRL_BATCH = 20,
		CTRL_SHIFT_BATCH = 100
	};

	inline int countOn( unsigned mask )
	{
		int n = 0;
		for( mask &= ALL; mask != 0; mask &= mask - 1 )
			++n;
		return n;
	}

	/// The "PR=" value for `mask`: upper-case hex, no leading zero. Returns its length, or 0 when there is nothing to write
	/// (mask 0, a bit this build does not know, or `cap` too small) - the writer then leaves the key out.
	inline int format( unsigned mask, char *out, int cap )
	{
		if( out == nullptr || cap <= 0 )
			return 0;
		out[ 0 ] = '\0';
		if( mask == 0 || ( mask & ~(unsigned)ALL ) != 0 )
			return 0;
		const int n = snprintf( out, (size_t)cap, "%X", mask );
		if( n <= 0 || n >= cap )
		{
			out[ 0 ] = '\0';
			return 0;
		}
		return n;
	}

	/// Read a "PR=" value of exactly `len` characters. Strict, because the writer is a remote host: only the one spelling
	/// format() writes - non-zero, upper-case hex, no leading zero, at most 8 digits, no bit this build does not know - or
	/// false and `*mask` untouched. A rule a newer host knows and this build does not would otherwise be dropped silently and
	/// the two would play different games.
	inline bool parse( const char *value, int len, unsigned *mask )
	{
		if( value == nullptr || mask == nullptr || len < 1 || len > 8 || value[ 0 ] == '0' )
			return false;
		unsigned v = 0;
		for( int i = 0; i < len; ++i )
		{
			const char c = value[ i ];
			unsigned d;
			if( c >= '0' && c <= '9' )
				d = (unsigned)( c - '0' );
			else if( c >= 'A' && c <= 'F' )
				d = (unsigned)( c - 'A' + 10 );
			else
				return false;
			v = ( v << 4 ) | d;
		}
		if( v == 0 || ( v & ~(unsigned)ALL ) != 0 )
			return false;
		*mask = v;
		return true;
	}

	// ---- the lobby's words ----
	inline const char *labelId( int i )
	{
		static const char *const ids[ COUNT ] = { "GUI:GXProRule1", "GUI:GXProRule2", "GUI:GXProRule3", "GUI:GXProRule4",
			"GUI:GXProRule5", "GUI:GXProRule6", "GUI:GXProRule7", "GUI:GXProRule8", "GUI:GXProRule9", "GUI:GXProRule10",
			"GUI:GXProRule11", "GUI:GXProRule12", "GUI:GXProRule13", "GUI:GXProRule14",
			"GUI:GXProRule15", "GUI:GXProRule16" };
		return ( i >= 0 && i < COUNT ) ? ids[ i ] : "GUI:GXProRules";
	}
	inline const char *tooltipId( int i )
	{
		static const char *const ids[ COUNT ] = { "TOOLTIP:GXProRule1", "TOOLTIP:GXProRule2", "TOOLTIP:GXProRule3",
			"TOOLTIP:GXProRule4", "TOOLTIP:GXProRule5", "TOOLTIP:GXProRule6", "TOOLTIP:GXProRule7", "TOOLTIP:GXProRule8",
			"TOOLTIP:GXProRule9", "TOOLTIP:GXProRule10", "TOOLTIP:GXProRule11", "TOOLTIP:GXProRule12", "TOOLTIP:GXProRule13",
			"TOOLTIP:GXProRule14", "TOOLTIP:GXProRule15", "TOOLTIP:GXProRule16" };
		return ( i >= 0 && i < COUNT ) ? ids[ i ] : "TOOLTIP:GXProRules";
	}
	inline const char *englishLabel( int i )
	{
		static const char *const text[ COUNT ] = {
			"No Particle Cannon (Superweapon General keeps one)",
			"No SCUD Storm",
			"Nuke silo: upgrades only, no missile",
			"No Aurora Bomber",
			"No Tactical Nuke MiGs",
			"No demo bike",
			"Microwave can't freeze a scaffold",
			"No building near enemy buildings",
			"No Suicide Bomb upgrade",
			"No Neutron Shells",
			"No Stealth Comanche",
			"Carpet Bomb from rank 3",
			"Two defences per oil derrick",
			"Shift-click queues 5 units",
			"No superweapons",
			"Shift places buildings in a row" };
		return ( i >= 0 && i < COUNT ) ? text[ i ] : "Pro Rules";
	}
	inline const char *englishTip( int i )
	{
		static const char *const text[ COUNT ] = {
			"Nobody may build a Particle Cannon. The USA Superweapon General may stand one.",
			"Nobody may build a SCUD Storm.",
			"The Nuclear Missile silo still builds and sells Nuclear Tanks, Uranium Shells and Neutron Shells, but its missile never fires.",
			"Nobody may build an Aurora Bomber, the Air Force General's Alpha Aurora included.",
			"The Nuke General's MiGs cannot be upgraded with Tactical Nukes.",
			"A Terrorist cannot climb onto a Combat Cycle. The Demolition General's own bike keeps its rider.",
			"A Microwave Tank cannot freeze a building that is still going up.",
			"No foundation may go down within 300 of an enemy building: no walling a base in with scaffolds, no towers in its yard.",
			"The Demolition General cannot buy the Suicide Bomb upgrade.",
			"Nobody may buy Neutron Shells.",
			"The Air Force General cannot buy the Stealth Comanche upgrade.",
			"The Carpet Bomb cannot be used before its owner reaches rank 3.",
			"At most two of your own Patriots, Gattling Cannons or Stinger Sites by each oil derrick; derricks within 300 of each other share two.",
			"On a unit's build button Shift queues 5, Ctrl 20 and Ctrl+Shift up to 100, as far as the queue and the money go. Right-click with the same keys takes as many back out.",
			"Nobody may build any superweapon: Particle Cannon, SCUD Storm, Nuclear Missile or any general's own. The Superweapon General gets none, and China loses the silo's upgrades.",
			"Hold Shift while placing a building to place more. Each is paid when placed, and the same Dozer or Worker finishes what it is on, then builds the rest in the order you placed them." };
		return ( i >= 0 && i < COUNT ) ? text[ i ] : "Tournament rules the host switches on one by one.";
	}

	// ---- SHIFT_PRODUCTION_QUEUE: the build button's batch (client only) ----
	/// How many units one click on a build button asks for (and one right-click takes back out). 1 with the rule off, whatever is held.
	inline int buildBatch( unsigned mask, bool shift, bool ctrl )
	{
		if( ( mask & SHIFT_PRODUCTION_QUEUE ) == 0 )
			return 1;
		if( ctrl )
			return shift ? CTRL_SHIFT_BATCH : CTRL_BATCH;
		return shift ? SHIFT_BATCH : 1;
	}

	/// How many queue orders to send for `wanted`: no more than the queue has room for (`queued` of `queueCap`) or the bank pays
	/// for at `cost` each - the first click past either is the one a single click would have refused. The logic checks each order
	/// again (ProductionUpdate::queueCreateUnit), so a player limit the button cannot see still stops the rest.
	inline int batchOrders( int wanted, int queued, int queueCap, unsigned money, int cost )
	{
		const int n = wanted < queueCap - queued ? wanted : queueCap - queued;
		if( n <= 0 )
			return 0;
		if( cost > 0 && (unsigned)n > money / (unsigned)cost )
			return (int)( money / (unsigned)cost );
		return n;
	}

	// ---- names (from Reforged's Player.cpp tables, 5fe3e798) ----
	inline bool endsWithNoCase( const char *s, const char *suffix )
	{
		if( s == nullptr || suffix == nullptr )
			return false;
		const size_t n = strlen( s ), k = strlen( suffix );
		if( k > n )
			return false;
		for( size_t i = 0; i < k; ++i )
			if( tolower( (unsigned char)s[ n - k + i ] ) != tolower( (unsigned char)suffix[ i ] ) )
				return false;
		return true;
	}
	inline bool equalsNoCase( const char *a, const char *b )
	{
		if( a == nullptr || b == nullptr )
			return false;
		for( ; *a != '\0' && *b != '\0'; ++a, ++b )
			if( tolower( (unsigned char)*a ) != tolower( (unsigned char)*b ) )
				return false;
		return *a == *b;
	}

	/// Every general's Particle Cannon is one family: the Superweapon General's allowance counts them all.
	inline bool isParticleCannon( const char *name ) { return endsWithNoCase( name, "ParticleCannonUplink" ); }

	/// What Pro Rules cap `thingName` at for a player of `playerTemplateName`: -1 no cap of theirs, 0 banned, 1 one standing.
	/// `superweaponFlagged` = the template's MaxSimultaneousOfType is DeterminedBySuperweaponRestriction: a Particle Cannon or a
	/// SCUD Storm is only ever one of those, so a non-superweapon that happens to end the same way is never touched. A general's
	/// copy is the faction's name with a prefix (SupW_, AirF_, Lazr_, Chem_...), so every rule matches the ending they share.
	/// NO_SUPERWEAPONS asks the flag alone, no name: it is the set the stock "Limit Superweapons" caps, and every FS_SUPERWEAPON
	/// template the shipped INI carries is in it (25 templates, 06/12/2026, listed in pro-rules-test.cpp). It comes first, so the
	/// Superweapon General's one cannon goes too.
	inline int thingCap( unsigned mask, const char *thingName, const char *playerTemplateName, bool superweaponFlagged )
	{
		if( mask == 0 || thingName == nullptr )
			return -1;
		if( superweaponFlagged && ( mask & NO_SUPERWEAPONS ) != 0 )
			return 0;
		if( ( mask & NO_AURORA ) != 0 && endsWithNoCase( thingName, "JetAurora" ) )
			return 0;
		if( superweaponFlagged && ( mask & NO_PARTICLE_CANNON ) != 0 && endsWithNoCase( thingName, "ParticleCannonUplink" ) )
			return equalsNoCase( playerTemplateName, "FactionAmericaSuperWeaponGeneral" ) ? 1 : 0;
		if( superweaponFlagged && ( mask & NO_SCUD_STORM ) != 0 && endsWithNoCase( thingName, "ScudStorm" ) )
			return 0;
		// the demo bike the computer trains ready-made: a Combat Cycle whose built-in rider is a Terrorist. The
		// Demolition General's own bike (Demo_GLAVehicleCombatBike) keeps its Terrorist, as Reforged's 2.8.0 fix keeps it.
		if( ( mask & NO_DEMO_BIKE ) != 0 && endsWithNoCase( thingName, "CombatBikeTerrorist" ) )
			return 0;
		return -1;
	}

	/// A save holding this mask needs the version after the first mask-carrying one (GameLogic 13, SkirmishGameInfo 8): a reader of
	/// the first would load a rule it does not know as no rule at all.
	inline bool needsNewerSave( unsigned mask ) { return ( mask & ~(unsigned)SAVE_V1_ALL ) != 0; }

	inline bool bansUpgrade( unsigned mask, const char *upgradeName )
	{
		return upgradeName != nullptr && (
			( ( mask & NO_TACTICAL_NUKE_MIG ) != 0 && equalsNoCase( upgradeName, "Upgrade_ChinaTacticalNukeMig" ) ) ||
			( ( mask & NO_SUICIDE_BOMB ) != 0 && equalsNoCase( upgradeName, "Demo_Upgrade_SuicideBomb" ) ) ||
			( ( mask & NO_NEUTRON_SHELLS ) != 0 && equalsNoCase( upgradeName, "Upgrade_ChinaNeutronShells" ) ) ||
			( ( mask & NO_STEALTH_COMANCHE ) != 0 && equalsNoCase( upgradeName, "AirF_Upgrade_StealthComanche" ) ) );
	}

	/// The demo bike: a Combat Cycle with a Terrorist in the saddle.
	inline bool bansRider( unsigned mask, const char *riderTemplateName )
	{
		return ( mask & NO_DEMO_BIKE ) != 0 && endsWithNoCase( riderTemplateName, "InfantryTerrorist" );
	}

	inline bool isOilDerrick( const char *name ) { return equalsNoCase( name, "TechOilDerrick" ); }

	inline bool isDerrickDefense( const char *name )
	{
		return endsWithNoCase( name, "AmericaPatriotBattery" ) || endsWithNoCase( name, "ChinaGattlingCannon" )
			|| endsWithNoCase( name, "GLAStingerSite" );
	}

	inline bool withinDerrickGroupRadius( float ax, float ay, float bx, float by )
	{
		const float dx = ax - bx, dy = ay - by, r = (float)DERRICK_GROUP_RADIUS;
		return dx * dx + dy * dy <= r * r;
	}

	/// The towers standing by the fullest derrick group a foundation at (x, y) would join. A group is every derrick reachable
	/// from another in steps of the radius; the spot joins each group with a derrick within the radius of it, and each such group
	/// is counted alone (a spot between two separate groups is judged by the fuller). A tower counts for a group when it
	/// stands within the radius of any of its derricks. -1 when no derrick is near the spot (nothing to limit). The caller's order
	/// is the same on every peer; the answer does not depend on it. At most MAX_DERRICKS are grouped (no map comes close).
	enum { MAX_DERRICKS = 256 };
	inline int countDerrickGroupDefenses( float x, float y, const float *derricks, int derrickCount, const float *defenses,
		int defenseCount )
	{
		if( derricks == nullptr || derrickCount <= 0 )
			return -1;
		if( derrickCount > MAX_DERRICKS )
			derrickCount = MAX_DERRICKS;
		int group[ MAX_DERRICKS ];
		for( int i = 0; i < derrickCount; ++i )
			group[ i ] = -1;
		int frontier[ MAX_DERRICKS ];
		int best = -1, groups = 0;
		for( int seed = 0; seed < derrickCount; ++seed )
		{
			if( group[ seed ] >= 0 || !withinDerrickGroupRadius( x, y, derricks[ 2 * seed ], derricks[ 2 * seed + 1 ] ) )
				continue;
			const int g = groups++;
			int top = 0;
			group[ seed ] = g;
			frontier[ top++ ] = seed;
			while( top > 0 )
			{
				const int from = frontier[ --top ];
				for( int i = 0; i < derrickCount; ++i )
					if( group[ i ] < 0 && withinDerrickGroupRadius( derricks[ 2 * from ], derricks[ 2 * from + 1 ], derricks[ 2 * i ],
							derricks[ 2 * i + 1 ] ) )
					{
						group[ i ] = g;
						frontier[ top++ ] = i;
					}
			}
			int count = 0;
			for( int d = 0; defenses != nullptr && d < defenseCount; ++d )
				for( int i = 0; i < derrickCount; ++i )
					if( group[ i ] == g && withinDerrickGroupRadius( defenses[ 2 * d ], defenses[ 2 * d + 1 ], derricks[ 2 * i ],
							derricks[ 2 * i + 1 ] ) )
					{
						++count;
						break;
					}
			if( count > best )
				best = count;
		}
		return best;
	}
}
