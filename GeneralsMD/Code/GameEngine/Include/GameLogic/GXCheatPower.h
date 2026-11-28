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

// FILE: GXCheatPower.h ///////////////////////////////////////////////////////////////////////////
// GeneralsX: MSG_GX_CHEAT_FIRE_POWER - fire a general's power or superweapon as a player, the way its own module
// would, with no cooldown, science or building.
//
// Every such power is a module on a CARRIER (the Command Center, the silo, the Scud Storm). The palette does not call
// that module - it would spend the carrier's cooldown, and it refuses while the carrier is unpowered or a silo door is
// shut - it does what the module does, from the module's own data:
// * OCLSpecialPower (A-10, carpet bombs, fuel-air bomb, napalm, artillery, paradrops, anthrax, EMP, mines, nuke ...):
//   the same OCL, the same CreateLocation, the same adjust-to-passable, the same view object. The OCL's source object is
//   the player's own carrier when they have one (the planes come from the same edge, the nuke leaves the same silo),
//   else their first structure, else their first object.
// * SpectreGunshipDeploymentUpdate: the module's own gunship creation, then the gunship's own power.
// * Which general's version and which level: the order may name the CARRIER template (a general's
//   Command Center, silo, Scud Storm: its module data is that general's version) and the LEVEL as a science (the
//   command button's own list: Artillery Barrage 1/2/3, the MOAB for the fuel-air bomb). The level picks the module's
//   UpgradeOCL for that science, else its default OCL (level 1), or the Spectre module whose ExtraRequiredScience it is.
//   Neither given = the player's own carrier and sciences, as before.
// * A power whose OCL fires a weapon FROM the carrier itself - the Scud Storm (its building attacks with its own
//   weapon), the nuclear and cruise missiles (fired out of the silo) - fires the player's OWN working building of that
//   carrier through its real module when they have one (its countdown restarts). Without one it comes in from OFF THE
//   MAP: a hidden launcher at the map edge farthest from the target fires the carrier's own
//   missiles, one per shot of its OCL, at the weapon's own scatter pattern around the target, owned by the player (kills
//   are theirs: the launcher outlives the flight), with a marker on every aim point until its missile lands. The Scud
//   Storm's (its OCL attacks with the building's weapon) ripples as the real one does: the launcher
//   fires a real copy of that weapon by its own PreAttackDelay, DelayBetweenShots and random ScatterTarget order
//   (gxPowerVolleysUpdate); a silo's single missile leaves at once, as the silo's does.
// * The particle cannons (a beam the building drives) fire only through the player's OWN building, through its real
//   module, and are refused when they have none.
//   Its Spawned-list row tracks nothing: the missiles or the beam come later and belong to the building (their producer),
//   so the list cannot tell them from the building's next real shot. Accepted limit.
// Decided from simulation state only (ThingFactory order, the player's objects and sciences, the order's arguments), so
// every peer agrees. The markers are display only.
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include "Common/AsciiString.h"

#include "Common/Science.h"

#include <vector>

class Player;
class Snapshot;
class SpecialPowerTemplate;
class ThingTemplate;
struct Coord3D;

enum GXPowerFire
{
	GX_POWER_FIRED = 0,
	GX_POWER_NO_CARRIER,			///< no template carries this power in a way the palette can fire
	GX_POWER_NEEDS_OWN,				///< only the player's own building can fire it, and they have none
	GX_POWER_NO_SOURCE,				///< the player owns no object at all to fire from
	GX_POWER_OWN_DISABLED,		///< their own building exists but is disabled or paused (unpowered, hacked ...)
	GX_POWER_OFFMAP						///< fired from off the map: they have no working building of that carrier
};

/// The order's "auto" level: the player's own sciences pick it.
#define GX_POWER_LEVEL_AUTO ((ScienceType)-1)

/// Did the shot happen (from a building, or from off the map)?
inline Bool gxPowerFired( Int result ) { return result == GX_POWER_FIRED || result == GX_POWER_OFFMAP; }

/// What gxFirePowerAs would do, without doing it. The Powers tab greys an icon from this, and the handler fires on it.
/// carrier: the general's building whose module data to use (nullptr = the player's own, else the first in the data);
/// level: the science that picks the level (GX_POWER_LEVEL_AUTO = the player's own sciences).
Int gxPowerFireCheck( const Player *owner, const SpecialPowerTemplate *sp, const ThingTemplate *carrier = nullptr,
	ScienceType level = GX_POWER_LEVEL_AUTO );

/// Fire sp at target as owner. GX_POWER_FIRED / GX_POWER_OFFMAP or the refusal; nothing happens on a refusal.
Int gxFirePowerAs( Player *owner, const SpecialPowerTemplate *sp, const Coord3D &target, const ThingTemplate *carrier = nullptr,
	ScienceType level = GX_POWER_LEVEL_AUTO );

/// What the last gxFirePowerAs fired, for the [GXPOWER] log: the carrier template, the OCL (or "" for a module), shots.
struct GXPowerShot
{
	AsciiString carrier;
	AsciiString ocl;
	Int shots;
	GXPowerShot() : shots( 0 ) {}
};
const GXPowerShot &gxLastPowerShot();

/// The sciences carrier's module for sp picks a level by (its UpgradeOCLs, its Spectre levels), in the data's order. The
/// Powers tab adds them to the command button's own list, which some generals' buttons lack (the Air Force fuel-air bomb).
void gxPowerLevels( const SpecialPowerTemplate *sp, const ThingTemplate *carrier, std::vector<ScienceType> &out );

/// One building template that carries a power the palette can fire, per (side, power): the first in ThingFactory
/// order that is not a cinematic, Boss or Generals' Challenge copy - or, when preferred is given, the first it says yes
/// for if the first does not (the Powers tab: the one a dozer builds). The Powers tab lists every general's from this.
struct GXPowerCarrier
{
	AsciiString side;											///< the template's side ("AmericaAirForceGeneral", "GLA" ...)
	const SpecialPowerTemplate *power;
	const ThingTemplate *carrier;
};
void gxPowerCarriers( std::vector<GXPowerCarrier> &out, Bool (*preferred)( const ThingTemplate * ) = nullptr );

/// The off-map Scud Storms' volleys (simulation): each fires its next missile when its weapon is ready, once per logic
/// frame on every peer, after the frame's orders. Saved in CHUNK_GXCheatPower (TheGXCheatPowerState).
void gxPowerVolleysUpdate( void );
extern Snapshot *TheGXCheatPowerState;

/// The off-map shot's markers: kept up to date once per logic frame, and dropped at a match's end - with the volleys.
void gxPowerMarkersUpdate( void );
void gxPowerMarkersReset( void );

/// REVEAL STEALTH (MSG_GX_CHEAT_REVEAL_STEALTH, wh1ter0se 1e90): while a player's flag is on, every stealthed object on the map
/// that is not that player's ally is detected, as a detector of theirs covering the whole map would detect it - the same
/// objects StealthDetectorUpdate picks (garrisoned stealth riders too), the same detection (a disguise drops, as it does
/// for a real detector). Detection is one status bit per object in this engine, so - as with a real detector - every
/// other enemy of the owner sees what it detects too. Simulation state: the flags are saved in CHUNK_GXCheatPower and
/// emptied by GameLogic::reset; a replay rebuilds them from the orders.
/// gxSetStealthRevealed: TRUE when the flag changed (an order that changes nothing is not announced).
Bool gxSetStealthRevealed( Player *player, Bool reveal );
/// The whole-map detector's ping, once per logic frame on every peer after the frame's orders (it acts every
/// GX_STEALTH_REVEAL_RATE frames; a Reveal acts at once). After Hide, detection lapses within that many frames.
void gxStealthRevealUpdate( void );
void gxStealthRevealReset( void );

/// The side of the first template that carries sp in a way the palette can fire (a cinematic or Boss template only when
/// nothing else does), or "" when none: the Powers tab groups icons by it ("America...", "China...", "GLA...").
AsciiString gxPowerCarrierSide( const SpecialPowerTemplate *sp );

/// One line for a refusal code, for the Debug menu and the [GXPOWER] log.
const char *gxPowerFireWhy( Int result );
