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

// FILE: GXCheatPower.cpp /////////////////////////////////////////////////////////////////////////
// GeneralsX: see GameLogic/GXCheatPower.h.
///////////////////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/GameState.h"		// SC_INVALID_DATA: a save naming a weapon this data lacks
#include "Common/GlobalData.h"
#include "Common/KindOf.h"
#include "Common/Snapshot.h"
#include "Common/Xfer.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/SpecialPower.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Team.h"
#include "GameClient/ControlBar.h"		// COMMAND_FIRED_BY_SCRIPT, as ScriptActions fires a power
#include "GameClient/InGameUI.h"			// the off-map shot's markers: the game's own scatter-area cursor (display only)
#include "GameClient/RadiusDecal.h"	// SpectreGunshipDeploymentUpdate.h uses it and does not include it
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/GXCheatPower.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/Module/DeletionUpdate.h"
#include "GameLogic/Module/OCLSpecialPower.h"
#include "GameLogic/Module/SpecialPowerModule.h"
#include "GameLogic/Module/SpectreGunshipDeploymentUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectCreationList.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/Module/SpecialPowerCompletionDie.h"
#include "GameLogic/Module/StealthUpdate.h"			// Reveal stealth: markAsDetected
#include "GameLogic/Module/ContainModule.h"			// Reveal stealth: a garrison's stealthed riders
#include "GameClient/Drawable.h"									// Reveal stealth: the detector's heat-vision look (display only)
#include "GameLogic/Module/UpdateModule.h"

#include <algorithm>
#include <vector>

namespace
{
	enum CarrierKind
	{
		CARRIER_NONE = 0,
		CARRIER_OCL,			///< OCLSpecialPower: fired from its data, any source object
		CARRIER_OCL_OWN,	///< OCLSpecialPower whose OCL attacks with the source's own weapon (Scud Storm)
		CARRIER_SPECTRE,	///< SpectreGunshipDeploymentUpdate: the gunship is made here
		CARRIER_OWN				///< any other power module (the particle cannons): only the player's own building
	};

	struct Carrier
	{
		Int kind;
		const ModuleData *data;
		Carrier() : kind( CARRIER_NONE ), data( nullptr ) {}
	};

	// The power modules a template may carry a shortcut power with that are not OCL / Spectre (SpecialPowerModule.h's
	// subclasses register under these INI names). Their data derives from SpecialPowerModuleData.
	Bool isPlainPowerModule( const AsciiString &name )
	{
		return name.compare( "SpecialPowerModule" ) == 0 || name.compare( "SpecialAbility" ) == 0;
	}

	/// How tmpl carries sp, if it does. OCL and Spectre win over a plain module on the same template (the Command
	/// Center has both a SpecialPowerModule and the Spectre deployment modules for the Spectre). Among Spectre levels, the
	/// one whose extra science is the asked level; with no level asked the first whose extra science owner has, else the
	/// first - what initiateIntentToDoSpecialPower would pick, minus the science it may not have.
	Carrier carrierOf( const ThingTemplate *tmpl, const SpecialPowerTemplate *sp, const Player *owner,
										 ScienceType level = GX_POWER_LEVEL_AUTO )
	{
		Carrier best;
		// A carrier is a BUILDING (a Command Center, a silo, a Scud Storm). The aircraft a power sends carry its template
		// too - the Spectre gunship fires its own copy, a B-52 drops its bombs with USE_OWNER_OBJECT - and taken as the
		// carrier they would make the gunship's module, or the source object itself, the "aircraft".
		if( tmpl == nullptr || sp == nullptr || !tmpl->isKindOf( KINDOF_STRUCTURE ) )
			return best;
		const ModuleInfo &mi = tmpl->getBehaviorModuleInfo();
		const ModuleData *firstSpectre = nullptr;
		for( Int i = 0; i < mi.getCount(); ++i )
		{
			const AsciiString name = mi.getNthName( i );
			const ModuleData *data = mi.getNthData( i );
			if( data == nullptr )
				continue;
			if( name.compare( "OCLSpecialPower" ) == 0 )
			{
				const OCLSpecialPowerModuleData *d = static_cast<const OCLSpecialPowerModuleData *>( data );
				if( d->m_specialPowerTemplate != sp )
					continue;
				best.kind = ( d->m_defaultOCL != nullptr && d->m_defaultOCL->gxUsesSourceWeapon() ) ? CARRIER_OCL_OWN : CARRIER_OCL;
				best.data = data;
				return best;
			}
			if( name.compare( "SpectreGunshipDeploymentUpdate" ) == 0 )
			{
				const SpectreGunshipDeploymentUpdateModuleData *d = static_cast<const SpectreGunshipDeploymentUpdateModuleData *>( data );
				if( d->m_specialPowerTemplate != sp )
					continue;
				if( firstSpectre == nullptr )
					firstSpectre = data;
				const Bool picked = ( level != GX_POWER_LEVEL_AUTO ) ? d->m_extraRequiredScience == level
					: owner != nullptr && ( d->m_extraRequiredScience == SCIENCE_INVALID || owner->hasScience( d->m_extraRequiredScience ) );
				if( picked )
				{
					best.kind = CARRIER_SPECTRE;
					best.data = data;
					return best;
				}
				continue;
			}
			if( isPlainPowerModule( name ) && static_cast<const SpecialPowerModuleData *>( data )->m_specialPowerTemplate == sp )
			{
				best.kind = CARRIER_OWN;
				best.data = data;
			}
		}
		if( firstSpectre != nullptr )
		{
			best.kind = CARRIER_SPECTRE;
			best.data = firstSpectre;
		}
		return best;
	}

	struct ObjectScan
	{
		const SpecialPowerTemplate *sp;
		const ThingTemplate *want;	///< the asked carrier, or nullptr
		Object *ownCarrier;		///< lowest id building carrying sp that can fire now: not a scaffold, not disabled, not paused
		Object *ownAny;				///< lowest id building carrying sp, not a scaffold
		Object *ownExact;			///< ownCarrier, of the asked carrier's template when one is asked
		Object *ownAnyExact;	///< ownAny, of the asked carrier's template when one is asked
		Object *firstStructure;	///< lowest id structure, not a scaffold
		Object *firstObject;		///< lowest id anything
	};

	Bool lower( const Object *candidate, const Object *current )
	{
		return current == nullptr || candidate->getID() < current->getID();
	}

	void scanOne( Object *obj, void *userData )
	{
		ObjectScan *scan = static_cast<ObjectScan *>( userData );
		if( obj == nullptr || obj->isEffectivelyDead() || obj->isDestroyed() )
			return;
		const Bool scaffold = obj->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION );
		if( lower( obj, scan->firstObject ) )
			scan->firstObject = obj;
		if( !scaffold && obj->isKindOf( KINDOF_STRUCTURE ) && lower( obj, scan->firstStructure ) )
			scan->firstStructure = obj;
		SpecialPowerModuleInterface *spm = ( !scaffold && obj->isKindOf( KINDOF_STRUCTURE ) ) ? obj->getSpecialPowerModule( scan->sp ) : nullptr;
		if( spm == nullptr )
			return;
		if( lower( obj, scan->ownAny ) )
			scan->ownAny = obj;
		const Bool exact = scan->want == nullptr || obj->getTemplate()->isEquivalentTo( scan->want );
		if( exact && lower( obj, scan->ownAnyExact ) )
			scan->ownAnyExact = obj;
		// An EMP'd or unpowered building, or a module a script paused, fires nothing (SpecialPowerModule::
		// doSpecialPowerAtLocation): a younger working one is the carrier then.
		if( obj->isDisabled() || static_cast<SpecialPowerModule *>( spm )->gxIsPaused() )
			return;
		if( lower( obj, scan->ownCarrier ) )
			scan->ownCarrier = obj;
		if( exact && lower( obj, scan->ownExact ) )
			scan->ownExact = obj;
	}

	/// The OCL a level fires: the module's UpgradeOCL for that science, else its default (level 1). With no level asked,
	/// OCLSpecialPower::findOCL for owner's sciences.
	const ObjectCreationList *oclFor( const OCLSpecialPowerModuleData *d, const Player *owner, ScienceType level )
	{
		for( size_t i = 0; i < d->m_upgradeOCL.size(); ++i )
		{
			const Bool picked = ( level != GX_POWER_LEVEL_AUTO ) ? d->m_upgradeOCL[ i ].m_science == level
				: owner->hasScience( d->m_upgradeOCL[ i ].m_science );
			if( picked )
				return d->m_upgradeOCL[ i ].m_ocl;
		}
		return d->m_defaultOCL;
	}

	/// The palette's plan for one shot: the module data, the source object, and why not.
	struct Plan
	{
		Int result;
		Carrier carrier;
		const ThingTemplate *carrierTemplate;
		const ObjectCreationList *ocl;		///< CARRIER_OCL / CARRIER_OCL_OWN: the level's OCL
		GXSourceWeapon weapon;						///< what an OCL fires from its carrier, if it does (the off-map shot fires it)
		Object *source;
		Plan() : result( GX_POWER_NO_CARRIER ), carrierTemplate( nullptr ), ocl( nullptr ), source( nullptr ) {}
	};

	/// Can an off-map launcher fire this? A missile, and a view object to launch it from. No template lookup here: the
	/// Powers tab runs this plan on the host alone, and a name lookup can mint a NameKey on one peer (fireOffMap looks the
	/// launcher up, on every peer, and refuses if the data lacks it).
	Bool offMapPossible( const GXSourceWeapon &w )
	{
		return w.weapon != nullptr && w.shots > 0 && w.weapon->getProjectileTemplate() != nullptr
			&& !TheGlobalData->m_specialPowerViewObjectName.isEmpty();
	}

	Plan planShot( const Player *owner, const SpecialPowerTemplate *sp, const ThingTemplate *asked, ScienceType level )
	{
		Plan plan;
		if( owner == nullptr || sp == nullptr || TheThingFactory == nullptr )
			return plan;

		ObjectScan scan = { sp, asked, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
		owner->iterateObjects( scanOne, &scan );
		Object *own = ( scan.ownCarrier != nullptr ) ? scan.ownCarrier : scan.ownAny;

		if( asked != nullptr )
		{
			// The asked general's building: its own module data (the map's version of it).
			plan.carrierTemplate = static_cast<const ThingTemplate *>( asked->getFinalOverride() );
			plan.carrier = carrierOf( plan.carrierTemplate, sp, owner, level );
		}
		else
		{
			// The player's own carrier: the real module's data, from the real object's template.
			if( own != nullptr )
			{
				plan.carrierTemplate = own->getTemplate();
				plan.carrier = carrierOf( plan.carrierTemplate, sp, owner, level );
			}
			// Otherwise the first template carrying it: the player's own side first, then anything but a cinematic, Boss or
			// Generals' Challenge copy, then anything. ThingFactory's list order is the same on every peer running the same data.
			for( Int pass = 0; pass < 3 && plan.carrier.kind == CARRIER_NONE; ++pass )
			{
				for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t != nullptr; t = t->friend_getNextTemplate() )
				{
					if( pass == 0 && t->getDefaultOwningSide().compare( owner->getSide() ) != 0 )
						continue;
					if( pass < 2 && ( t->getName().startsWith( "CINE_" ) || t->getName().startsWith( "Boss_" ) || t->getName().startsWith( "GC_" ) ) )
						continue;
					// The map's own version of it, if its map.ini overrides the template.
					const ThingTemplate *final = static_cast<const ThingTemplate *>( t->getFinalOverride() );
					const Carrier c = carrierOf( final, sp, owner, level );
					if( c.kind != CARRIER_NONE )
					{
						plan.carrier = c;
						plan.carrierTemplate = final;
						break;
					}
				}
			}
		}

		if( plan.carrier.kind == CARRIER_OCL || plan.carrier.kind == CARRIER_OCL_OWN )
		{
			plan.ocl = oclFor( static_cast<const OCLSpecialPowerModuleData *>( plan.carrier.data ), owner, level );
			if( plan.ocl != nullptr )
				plan.ocl->gxSourceWeapon( plan.carrierTemplate, &plan.weapon );
		}

		switch( plan.carrier.kind )
		{
			case CARRIER_NONE:
				plan.result = GX_POWER_NO_CARRIER;
				return plan;
			case CARRIER_OWN:
				// A beam the building drives (the particle cannons): their own building - of the asked general when one is asked
				// (another general's cannon fires ITS beam), else of any - or nothing.
				if( scan.ownExact == nullptr )
				{
					plan.result = ( scan.ownAnyExact != nullptr ) ? GX_POWER_OWN_DISABLED : GX_POWER_NEEDS_OWN;
					return plan;
				}
				plan.source = scan.ownExact;
				break;
			default:
				// A weapon fired FROM the carrier (the Scud Storm's, the silo's missile): their own working building of that
				// carrier fires it; without one it comes in from off the map. Anything else fires from their own
				// building, else their first structure, else their first object (the planes' edge, the gunship's).
				if( plan.carrier.kind == CARRIER_OCL_OWN || plan.weapon.weapon != nullptr )
				{
					if( scan.ownExact != nullptr )
					{
						plan.source = scan.ownExact;
						break;
					}
					plan.result = offMapPossible( plan.weapon ) ? GX_POWER_OFFMAP
						: ( scan.ownAny != nullptr ? GX_POWER_OWN_DISABLED : GX_POWER_NEEDS_OWN );
					return plan;
				}
				plan.source = own != nullptr ? own
					: ( scan.firstStructure != nullptr ? scan.firstStructure : scan.firstObject );
				break;
		}
		plan.result = ( plan.source != nullptr ) ? GX_POWER_FIRED : GX_POWER_NO_SOURCE;
		return plan;
	}

	GXPowerShot s_lastShot;

	// The off-map shot's markers (display only): one decal per aim point, until the missile aimed there is gone. The logic
	// never reads them; a peer without a shadow manager or a UI keeps none. A Scud Storm's volley marks all its points at
	// once: such a marker waits for its missile (launcher + point; missile INVALID until that point is fired), and goes
	// with the volley if it never comes.
	struct Marker
	{
		ObjectID missile;
		ObjectID launcher;		///< a volley's marker: its launcher, and the pattern point it marks
		Int point;
		RadiusDecal decal;		///< RadiusDecal cannot be copied: markers live on the heap, one each
	};
	std::vector<Marker *> s_markers;

	void addMarker( ObjectID missile, const Coord3D &at, ObjectID launcher = INVALID_ID, Int point = -1 )
	{
		if( TheInGameUI == nullptr || ThePlayerList == nullptr || ThePlayerList->getLocalPlayer() == nullptr )
			return;
		const RadiusDecalTemplate &tmpl = TheInGameUI->gxRadiusCursorTemplate( RADIUSCURSOR_SUPERWEAPON_SCATTER_AREA );
		Marker *m = new Marker;
		m->missile = missile;
		m->launcher = launcher;
		m->point = point;
		// Every player sees it: the template is the aiming player's own cursor, so it is drawn for the local player.
		tmpl.createRadiusDecal( at, 24.0f, ThePlayerList->getLocalPlayer(), m->decal );
		s_markers.push_back( m );
	}

	/// SpecialPowerModule::createViewObject, for the owner: the reveal a power gives at its target for a while.
	void createViewObject( Player *owner, const SpecialPowerTemplate *sp, const Coord3D &where )
	{
		const Real range = sp->getViewObjectRange();
		const UnsignedInt duration = sp->getViewObjectDuration();
		if( range == 0 || duration == 0 || TheGlobalData->m_specialPowerViewObjectName.isEmpty() )
			return;
		const ThingTemplate *viewTemplate = TheThingFactory->findTemplate( TheGlobalData->m_specialPowerViewObjectName );
		if( viewTemplate == nullptr )
			return;
		Object *view = TheThingFactory->newObject( viewTemplate, owner->getDefaultTeam() );
		if( view == nullptr )
			return;
		view->setPosition( &where );
		view->setShroudClearingRange( range );
		static NameKeyType key_DeletionUpdate = NAMEKEY( "DeletionUpdate" );
		DeletionUpdate *del = (DeletionUpdate *)view->findUpdateModule( key_DeletionUpdate );
		if( del != nullptr )
			del->setLifetimeRange( duration, duration );
	}

	/// OCLSpecialPower::doSpecialPowerAtLocation from its data, with source as the module's object and ocl the level's.
	void fireOCL( Player *owner, const SpecialPowerTemplate *sp, const OCLSpecialPowerModuleData *d,
								const ObjectCreationList *ocl, Object *source, const Coord3D &aim )
	{
		Coord3D target = aim;
		if( d->m_isOCLAdjustPositionToPassable && ThePartitionManager != nullptr )
		{
			FindPositionOptions fp;
			fp.flags = FPF_CLEAR_CELLS_ONLY;
			fp.maxRadius = 500.0f;	// OCLSpecialPower.cpp MAX_ADJUST_RADIUS
			if( !ThePartitionManager->findPositionAround( &target, &fp, &target ) )
				target = aim;
		}

		Coord3D from;
		switch( d->m_createLoc )
		{
			case CREATE_AT_EDGE_NEAR_SOURCE:
				from = TheTerrainLogic->findClosestEdgePoint( source->getPosition() );
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE );
				break;
			case CREATE_AT_EDGE_NEAR_TARGET:
				from = TheTerrainLogic->findClosestEdgePoint( &target );
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE );
				break;
			case CREATE_AT_EDGE_FARTHEST_FROM_TARGET:
				from = TheTerrainLogic->findFarthestEdgePoint( &target );
				from.z += 300.0f;	// OCLSpecialPower.cpp CREATE_ABOVE_LOCATION_HEIGHT
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE );
				break;
			case CREATE_AT_LOCATION:
				from = target;
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE );
				break;
			case USE_OWNER_OBJECT:
				from = target;
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE, false );
				break;
			case CREATE_ABOVE_LOCATION:
				from = target;
				from.z += 300.0f;
				ObjectCreationList::create( ocl, source, &from, &target, INVALID_ANGLE );
				break;
		}
		createViewObject( owner, sp, target );
	}

	/// The off-map shot's hidden launcher: a view object owned by the player, at the map edge farthest from
	/// the target, the way the China Artillery Barrage comes in, facing it. target gets the ground height under aim.
	Object *makeLauncher( Player *owner, const GXSourceWeapon &w, const Coord3D &aim, Coord3D *target, Coord3D *from )
	{
		const ThingTemplate *launcherTemplate = TheThingFactory->findTemplate( TheGlobalData->m_specialPowerViewObjectName );
		const ThingTemplate *missileTemplate = w.weapon->getProjectileTemplate();
		Object *launcher = ( launcherTemplate != nullptr && missileTemplate != nullptr )
			? TheThingFactory->newObject( launcherTemplate, owner->getDefaultTeam() ) : nullptr;
		if( launcher == nullptr )
			return nullptr;
		*target = aim;
		target->z = TheTerrainLogic->getGroundHeight( target->x, target->y );
		*from = TheTerrainLogic->findFarthestEdgePoint( target );
		from->z += 300.0f;	// OCLSpecialPower.cpp CREATE_ABOVE_LOCATION_HEIGHT, as the artillery's CREATE_AT_EDGE_FARTHEST_FROM_TARGET
		launcher->setShroudClearingRange( 0.0f );	// it reveals nothing at the edge; the view object reveals the target
		launcher->setOrientation( WWMath::Atan2( target->y - from->y, target->x - from->x ) );
		launcher->setPosition( from );
		static NameKeyType key_DeletionUpdate = NAMEKEY( "DeletionUpdate" );
		DeletionUpdate *del = (DeletionUpdate *)launcher->findUpdateModule( key_DeletionUpdate );
		if( del != nullptr )
			del->setLifetimeRange( LOGICFRAMES_PER_SECOND * 90, LOGICFRAMES_PER_SECOND * 90 );	// longer than any flight
		return launcher;
	}

	/// The off-map shot of a power that fires a weapon out of its carrier ONCE (the nuke and cruise missile silos' FireWeapon:
	/// one missile, now, as the silo does). Each missile is made and launched the way WeaponTemplate::fireWeaponTemplate makes
	/// a projectile, with the launcher as the firer, so its damage and kills are the launcher's - the owner's (the launcher
	/// outlives the flight). Aim points: the weapon's own ScatterTarget pattern around the target, in order, the extra shots at
	/// the centre - no random number drawn. Returns how many missiles it launched; none (a mod's projectile without a
	/// projectile update) fires nothing at all.
	Int fireOffMap( Player *owner, const SpecialPowerTemplate *sp, const GXSourceWeapon &w, const Coord3D &aim )
	{
		Coord3D target, from;
		Object *launcher = makeLauncher( owner, w, aim, &target, &from );
		if( launcher == nullptr )
			return 0;
		const ThingTemplate *missileTemplate = w.weapon->getProjectileTemplate();
		const Real heading = WWMath::Atan2( target.y - from.y, target.x - from.x );
		const std::vector<Coord2D> &pattern = w.weapon->getScatterTargetsVector();
		const Real scalar = w.weapon->getScatterTargetScalar();
		Int launched = 0;
		for( Int i = 0; i < w.shots; ++i )
		{
			Coord3D at = target;
			if( i < (Int)pattern.size() )
			{
				at.x += pattern[ i ].x * scalar;
				at.y += pattern[ i ].y * scalar;
				at.z = TheTerrainLogic->getGroundHeight( at.x, at.y );
			}
			// Side by side along the edge, as DeliverPayload spaces a formation, so the volley reads as one.
			Coord3D pos = from;
			const Real side = (Real)( ( i + 1 ) / 2 ) * 40.0f * ( ( i % 2 ) ? 1.0f : -1.0f );
			pos.x += -WWMath::Sin( heading ) * side;
			pos.y += WWMath::Cos( heading ) * side;
			launcher->setPosition( &pos );

			Object *missile = TheThingFactory->newObject( missileTemplate, owner->getDefaultTeam() );
			if( missile == nullptr )
				continue;
			missile->setProducer( launcher );
			if( owner->getNumBattlePlansActive() > 0 )
				owner->applyBattlePlanBonusesForObject( missile );
			SpecialPowerCompletionDie *die = missile->findSpecialPowerCompletionDie();
			if( die != nullptr )
				die->setCreator( INVALID_ID );
			ProjectileUpdateInterface *pui = nullptr;
			for( BehaviorModule **u = missile->getBehaviorModules(); *u != nullptr && pui == nullptr; ++u )
				pui = ( *u )->getProjectileUpdateInterface();
			if( pui == nullptr )
			{
				TheGameLogic->destroyObject( missile );
				continue;
			}
			pui->projectileLaunchAtObjectOrPosition( nullptr, &at, launcher, PRIMARY_WEAPON, 0, w.weapon,
				w.weapon->getProjectileExhaust( LEVEL_REGULAR ) );
			addMarker( missile->getID(), at );
			++launched;
		}
		if( launched == 0 )
		{
			TheGameLogic->destroyObject( launcher );		// nothing to launch: no shot, no view
			return 0;
		}
		// The silo's missile leaves its launcher on its first update, from where the launcher is then: the volley's centre.
		launcher->setPosition( &from );
		createViewObject( owner, sp, target );
		return launched;
	}

	/// An off-map Scud Storm. The real Storm's OCL makes
	/// the building's AI attack the point NumberOfShots times, so ITS WEAPON paces the volley: the PreAttackDelay, then
	/// DelayBetweenShots between missiles, each to an unused ScatterTarget point picked at random, the clip reloading as it
	/// would. A Volley is that weapon - a real Weapon of the carrier's template - fired from the hidden launcher by the same
	/// status the AI waits on (gxPowerVolleysUpdate, once per logic frame). Simulation state: saved in CHUNK_GXCheatPower,
	/// emptied by GameLogic::reset. The launcher removed (the Spawned list's Remove) ends it.
	struct Volley
	{
		ObjectID launcher;
		Weapon *weapon;				///< owned: deleteInstance when the volley ends
		Coord3D target;
		Int shots;						///< the OCL's NumberOfShots
		Int fired;
		Bool primed;					///< preFireWeapon ran for the next shot (its PreAttackDelay, if it has one, is under way)
		Volley() : launcher( INVALID_ID ), weapon( nullptr ), shots( 0 ), fired( 0 ), primed( FALSE ) { target.zero(); }
	};
	std::vector<Volley> s_volleys;

	void dropVolley( size_t i )
	{
		deleteInstance( s_volleys[ i ].weapon );
		s_volleys.erase( s_volleys.begin() + i );		// erase, not swap: the order is the same on every peer and in a save
	}

	/// Start an off-map Scud Storm: the launcher, the view at the target, a marker on every aim point, and the weapon loaded
	/// with its pre-attack begun, as the silo's attack begins. Returns the shots it will fire (0: nothing to fire from).
	Int startVolley( Player *owner, const SpecialPowerTemplate *sp, const GXSourceWeapon &w, const Coord3D &aim )
	{
		Coord3D target, from;
		Object *launcher = ( TheWeaponStore != nullptr ) ? makeLauncher( owner, w, aim, &target, &from ) : nullptr;
		if( launcher == nullptr )
			return 0;
		if( launcher->getDrawable() == nullptr )	// privateFireWeapon counts the firer's barrels through it
		{
			TheGameLogic->destroyObject( launcher );
			return 0;
		}
		Volley v;
		v.launcher = launcher->getID();
		v.weapon = TheWeaponStore->allocateNewWeapon( w.weapon, PRIMARY_WEAPON );
		v.target = target;
		v.shots = w.shots;
		v.weapon->loadAmmoNow( launcher );
		v.weapon->preFireWeapon( launcher, nullptr );
		v.primed = TRUE;
		s_volleys.push_back( v );

		const std::vector<Coord2D> &pattern = w.weapon->getScatterTargetsVector();
		const Real scalar = w.weapon->getScatterTargetScalar();
		for( Int i = 0; i < (Int)pattern.size() && i < w.shots; ++i )
		{
			Coord3D at = target;
			at.x += pattern[ i ].x * scalar;
			at.y += pattern[ i ].y * scalar;
			at.z = TheTerrainLogic->getGroundHeight( at.x, at.y );
			addMarker( INVALID_ID, at, v.launcher, i );
		}
		createViewObject( owner, sp, target );
		return w.shots;
	}

	/// SpectreGunshipDeploymentUpdate::initiateIntentToDoSpecialPower's gunship, owned by owner.
	Bool fireSpectre( Player *owner, const SpecialPowerTemplate *sp, const SpectreGunshipDeploymentUpdateModuleData *d,
										Object *source, const Coord3D &target )
	{
		const ThingTemplate *gunshipTemplate = TheThingFactory->findTemplate( d->m_gunshipTemplateName );
		Object *gunship = ( gunshipTemplate != nullptr ) ? TheThingFactory->newObject( gunshipTemplate, owner->getDefaultTeam() ) : nullptr;
		if( gunship == nullptr )
			return FALSE;
		gunship->setProducer( source );

		Coord3D from;
		switch( d->m_createLoc )
		{
			case CREATE_GUNSHIP_AT_EDGE_NEAR_SOURCE:				from = TheTerrainLogic->findClosestEdgePoint( source->getPosition() ); break;
			case CREATE_GUNSHIP_AT_EDGE_FARTHEST_FROM_SOURCE:	from = TheTerrainLogic->findFarthestEdgePoint( source->getPosition() ); break;
			case CREATE_GUNSHIP_AT_EDGE_NEAR_TARGET:				from = TheTerrainLogic->findClosestEdgePoint( &target ); break;
			default:																				from = TheTerrainLogic->findFarthestEdgePoint( &target ); break;
		}
		// Further off the map, as the module does, so nobody sees it hover and accelerate.
		Coord3D delta = target;
		delta.sub( from );
		const Real dist = delta.length();
		delta.normalize();
		from.x = target.x - delta.x * ( dist + d->m_gunshipOrbitRadius );
		from.y = target.y - delta.y * ( dist + d->m_gunshipOrbitRadius );
		from.z = ( gunship->getAI() != nullptr && gunship->getAI()->getCurLocomotor() != nullptr )
			? gunship->getAI()->getCurLocomotor()->getPreferredHeight() : 0.0f;
		gunship->setPosition( &from );
		gunship->setOrientation( WWMath::Atan2( target.y - from.y, target.x - from.x ) );

		SpecialPowerModuleInterface *spm = gunship->getSpecialPowerModule( sp );
		if( spm != nullptr )
		{
			SpecialPowerModule *module = (SpecialPowerModule *)spm;
			module->markSpecialPowerTriggered( &target );
			module->doSpecialPowerAtLocation( &target, INVALID_ANGLE, 0 );
		}
		// Not selected for its owner, as the module does for a player's own click: the admin fired it, not them.
		return TRUE;
	}
}

Int gxPowerFireCheck( const Player *owner, const SpecialPowerTemplate *sp, const ThingTemplate *carrier, ScienceType level )
{
	return planShot( owner, sp, carrier, level ).result;
}

Int gxFirePowerAs( Player *owner, const SpecialPowerTemplate *sp, const Coord3D &target, const ThingTemplate *carrier,
	ScienceType level )
{
	const Plan plan = planShot( owner, sp, carrier, level );
	s_lastShot = GXPowerShot();
	if( plan.carrierTemplate != nullptr )
		s_lastShot.carrier = plan.carrierTemplate->getName();
	if( plan.ocl != nullptr )
		s_lastShot.ocl = TheObjectCreationListStore->gxNameOf( plan.ocl );
	if( !gxPowerFired( plan.result ) )
		return plan.result;

	if( plan.result == GX_POWER_OFFMAP )
	{
		// The Scud Storm's Attack nugget: its weapon paces the volley (startVolley); a silo's one missile leaves now.
		s_lastShot.shots = ( plan.carrier.kind == CARRIER_OCL_OWN ) ? startVolley( owner, sp, plan.weapon, target )
			: fireOffMap( owner, sp, plan.weapon, target );
		return s_lastShot.shots > 0 ? GX_POWER_OFFMAP : GX_POWER_NEEDS_OWN;
	}

	s_lastShot.shots = 1;
	switch( plan.carrier.kind )
	{
		case CARRIER_OCL:
			fireOCL( owner, sp, static_cast<const OCLSpecialPowerModuleData *>( plan.carrier.data ), plan.ocl, plan.source, target );
			break;
		case CARRIER_SPECTRE:
			if( !fireSpectre( owner, sp, static_cast<const SpectreGunshipDeploymentUpdateModuleData *>( plan.carrier.data ), plan.source, target ) )
				return GX_POWER_NO_CARRIER;
			break;
		case CARRIER_OCL_OWN:	// the Scud Storm: its own module, so its weapon, its countdown and its warnings are the real ones
		case CARRIER_OWN:
		{
			// The building's own module, as a script fires it: it aims, fires and restarts its countdown.
			SpecialPowerModuleInterface *spm = plan.source->getSpecialPowerModule( sp );
			if( spm == nullptr )
				return GX_POWER_NEEDS_OWN;
			spm->doSpecialPowerAtLocation( &target, INVALID_ANGLE, COMMAND_FIRED_BY_SCRIPT );
			break;
		}
	}
	return GX_POWER_FIRED;
}

const GXPowerShot &gxLastPowerShot()
{
	return s_lastShot;
}

void gxPowerLevels( const SpecialPowerTemplate *sp, const ThingTemplate *carrier, std::vector<ScienceType> &out )
{
	out.clear();
	if( sp == nullptr || carrier == nullptr )
		return;
	const ModuleInfo &mi = carrier->getBehaviorModuleInfo();
	for( Int i = 0; i < mi.getCount(); ++i )
	{
		const AsciiString name = mi.getNthName( i );
		const ModuleData *data = mi.getNthData( i );
		if( data == nullptr )
			continue;
		if( name.compare( "OCLSpecialPower" ) == 0 && static_cast<const OCLSpecialPowerModuleData *>( data )->m_specialPowerTemplate == sp )
		{
			const OCLSpecialPowerModuleData *d = static_cast<const OCLSpecialPowerModuleData *>( data );
			for( size_t k = 0; k < d->m_upgradeOCL.size(); ++k )
				if( d->m_upgradeOCL[ k ].m_science != SCIENCE_INVALID )
					out.push_back( d->m_upgradeOCL[ k ].m_science );
		}
		else if( name.compare( "SpectreGunshipDeploymentUpdate" ) == 0 )
		{
			const SpectreGunshipDeploymentUpdateModuleData *d = static_cast<const SpectreGunshipDeploymentUpdateModuleData *>( data );
			if( d->m_specialPowerTemplate == sp && d->m_extraRequiredScience != SCIENCE_INVALID )
				out.push_back( d->m_extraRequiredScience );
		}
	}
}

void gxPowerCarriers( std::vector<GXPowerCarrier> &out, Bool (*preferred)( const ThingTemplate * ) )
{
	out.clear();
	if( TheThingFactory == nullptr )
		return;
	for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t != nullptr; t = t->friend_getNextTemplate() )
	{
		const AsciiString &name = t->getName();
		if( name.startsWith( "CINE_" ) || name.startsWith( "Boss_" ) || name.startsWith( "GC_" ) )
			continue;
		const ThingTemplate *final = static_cast<const ThingTemplate *>( t->getFinalOverride() );
		if( !final->isKindOf( KINDOF_STRUCTURE ) )
			continue;
		const ModuleInfo &mi = final->getBehaviorModuleInfo();
		for( Int i = 0; i < mi.getCount(); ++i )
		{
			const AsciiString module = mi.getNthName( i );
			const ModuleData *data = mi.getNthData( i );
			if( data == nullptr || !( module.compare( "OCLSpecialPower" ) == 0 || module.compare( "SpectreGunshipDeploymentUpdate" ) == 0
					|| isPlainPowerModule( module ) ) )
				continue;
			// SpectreGunshipDeploymentUpdate's data is not a SpecialPowerModuleData: read each through its own type.
			const SpecialPowerTemplate *sp = ( module.compare( "SpectreGunshipDeploymentUpdate" ) == 0 )
				? static_cast<const SpectreGunshipDeploymentUpdateModuleData *>( data )->m_specialPowerTemplate
				: static_cast<const SpecialPowerModuleData *>( data )->m_specialPowerTemplate;
			if( sp == nullptr || carrierOf( final, sp, nullptr ).kind == CARRIER_NONE )
				continue;
			Int seen = -1;
			for( size_t k = 0; k < out.size() && seen < 0; ++k )
				if( out[ k ].power == sp && out[ k ].side.compare( final->getDefaultOwningSide() ) == 0 )
					seen = (Int)k;
			if( seen >= 0 )
			{
				// Two of one side carry it (the Laser general's Lazr_AmericaLaserCannonUplink and the
				// Lazr_AmericaParticleCannonUplink its dozer builds): the one the side builds, so an asked carrier of kind
				// CARRIER_OWN is the template the player's own building has (FOLLOWUP_debug-powers-laser-cannon-0991).
				if( preferred != nullptr && preferred( final ) && !preferred( out[ seen ].carrier ) )
					out[ seen ].carrier = final;
				continue;
			}
			GXPowerCarrier c;
			c.side = final->getDefaultOwningSide();
			c.power = sp;
			c.carrier = final;
			out.push_back( c );
		}
	}
}

void gxPowerVolleysUpdate( void )
{
	if( s_volleys.empty() || TheGameLogic == nullptr )
		return;
	for( size_t i = 0; i < s_volleys.size(); )
	{
		Volley &v = s_volleys[ i ];
		Object *launcher = TheGameLogic->findObjectByID( v.launcher );
		// isDestroyed: the Spawned list's Remove destroys the launcher at the frame's end, after this.
		if( v.fired >= v.shots || launcher == nullptr || launcher->isEffectivelyDead() || launcher->isDestroyed()
				|| launcher->getDrawable() == nullptr )
		{
			dropVolley( i );
			continue;
		}
		// What the silo's attack waits on (AIAttackFireWeaponState): ready, then the pre-attack (PER_CLIP: the first shot of
		// a clip), then the shot. getStatus also ends a reload or the wait between shots.
		if( v.weapon->getStatus() == READY_TO_FIRE && !v.primed )
		{
			v.weapon->preFireWeapon( launcher, nullptr );
			v.primed = TRUE;
		}
		if( v.weapon->getStatus() != READY_TO_FIRE )
		{
			++i;
			continue;
		}
		const std::vector<Int> unused = v.weapon->gxScatterTargetsUnused();	// a copy: the shot takes one of them
		const Coord3D target = v.target;
		ObjectID missileId = INVALID_ID;
		v.weapon->fireWeapon( launcher, &target, &missileId );
		++v.fired;
		v.primed = FALSE;
		Object *missile = TheGameLogic->findObjectByID( missileId );
		if( missile != nullptr )
		{
			// Its launcher has no power module: the missile would report the power done to the scripts as the launcher's
			// (WeaponTemplate::fireWeaponTemplate), which the one-frame shot never did.
			SpecialPowerCompletionDie *die = missile->findSpecialPowerCompletionDie();
			if( die != nullptr )
				die->setCreator( INVALID_ID );
			// The launcher outlives the flight: kills credited to it are the owner's.
			static NameKeyType key_DeletionUpdate = NAMEKEY( "DeletionUpdate" );
			DeletionUpdate *del = (DeletionUpdate *)launcher->findUpdateModule( key_DeletionUpdate );
			if( del != nullptr )
				del->setLifetimeRange( LOGICFRAMES_PER_SECOND * 90, LOGICFRAMES_PER_SECOND * 90 );
			// Display only: the marker of the point this shot took is now its missile's. The clip's last shot reloads it and
			// refills the list (privateFireWeapon): its point is then the one that was left.
			const std::vector<Int> &left = v.weapon->gxScatterTargetsUnused();
			const Bool refilled = unused.size() == 1 && left.size() > 1;
			for( size_t k = 0; k < unused.size(); ++k )
			{
				if( !refilled && std::find( left.begin(), left.end(), unused[ k ] ) != left.end() )
					continue;
				for( size_t m = 0; m < s_markers.size(); ++m )
					if( s_markers[ m ]->launcher == v.launcher && s_markers[ m ]->point == unused[ k ] && s_markers[ m ]->missile == INVALID_ID )
						s_markers[ m ]->missile = missileId;
			}
		}
		fprintf( stderr, "[GXPOWER] volley frame=%u shot=%d/%d missile=%u launcher=%u\n", (unsigned)TheGameLogic->getFrame(),
			v.fired, v.shots, (unsigned)missileId, (unsigned)v.launcher );
		fflush( stderr );
		++i;
	}
}

void gxPowerMarkersUpdate( void )
{
	if( s_markers.empty() || TheGameLogic == nullptr )
		return;
	for( size_t i = 0; i < s_markers.size(); )
	{
		const Object *missile = TheGameLogic->findObjectByID( s_markers[ i ]->missile );
		Bool waiting = FALSE;		// a volley's point not fired yet, its volley still going
		for( size_t k = 0; missile == nullptr && s_markers[ i ]->missile == INVALID_ID && k < s_volleys.size() && !waiting; ++k )
			waiting = s_volleys[ k ].launcher == s_markers[ i ]->launcher;
		if( !waiting && ( missile == nullptr || missile->isEffectivelyDead() ) )
		{
			delete s_markers[ i ];		// its decal goes with it (~RadiusDecal)
			s_markers[ i ] = s_markers.back();
			s_markers.pop_back();
			continue;
		}
		s_markers[ i ]->decal.update();
		++i;
	}
}

void gxPowerMarkersReset( void )
{
	for( size_t i = 0; i < s_markers.size(); ++i )
		delete s_markers[ i ];
	s_markers.clear();
	while( !s_volleys.empty() )
		dropVolley( s_volleys.size() - 1 );
}

// REVEAL STEALTH: who has it on, by player index. Written only by the synchronised handler and GameLogic::reset; saved below.
static Bool s_stealthRevealed[ MAX_PLAYER_COUNT ] = { FALSE };
// How often the whole-map detector pings: a detector's DetectionRate. Each ping holds detection until the next one.
static const UnsignedInt GX_STEALTH_REVEAL_RATE = LOGICFRAMES_PER_SECOND / 4;

// What StealthDetectorUpdate::update does, for a detector of viewer's whose range is the whole map: every object on the map
// that is stealthed, or a garrison hiding stealthed riders, and not viewer's ally - the same filters, the same marks. Left
// out: its feedback (radar event, EVA, "stealth unit discovered", the ping particles and sound) - per object across a whole
// map that is noise, and the cheat's own notice says what happened.
static void gxStealthRevealSweep( Player *viewer )
{
	const Team *eyes = viewer->getDefaultTeam();
	if( eyes == nullptr || ThePartitionManager == nullptr )
		return;
	SimpleObjectIterator *iter = ThePartitionManager->iterateAllObjects();
	MemoryPoolObjectHolder hold( iter );
	for( Object *them = iter->first(); them != nullptr; them = iter->next() )
	{
		if( them->isEffectivelyDead() || them->isOffMap() || them->getTeam() == nullptr )
			continue;
		ContainModuleInterface *contain = them->getContain();
		const Bool hidesRiders = contain != nullptr && contain->isGarrisonable() && contain->getStealthUnitsContained();
		// Object::getRelationship's own rules: an undetected defector is everyone's ally.
		if( ( !them->testStatus( OBJECT_STATUS_STEALTHED ) && !hidesRiders ) || them->getIsUndetectedDefector()
				|| eyes->getRelationship( them->getTeam() ) == ALLIES )
			continue;
		StealthUpdate *stealth = them->getStealth();
		if( stealth != nullptr )
		{
			stealth->markAsDetected( GX_STEALTH_REVEAL_RATE + 1 );
			Drawable *draw = them->getDrawable();
			if( draw != nullptr && !them->isKindOf( KINDOF_MINE ) )
				draw->setSecondMaterialPassOpacity( 1.0f );		// the detector's heat-vision look (display only)
			continue;
		}
		if( !hidesRiders )
			continue;
		const ContainedItemsList *riders = contain->getContainedItemsList();
		for( ContainedItemsList::const_iterator it = riders->begin(); it != riders->end(); ++it )
		{
			Object *rider = *it;
			StealthUpdate *riderStealth = rider->getStealth();
			if( riderStealth != nullptr && rider->getControllingPlayer() != viewer && rider->getTeam() != nullptr
					&& !rider->getIsUndetectedDefector() && eyes->getRelationship( rider->getTeam() ) != ALLIES )
				riderStealth->markAsDetected( GX_STEALTH_REVEAL_RATE + 2 );
		}
	}
}

Bool gxSetStealthRevealed( Player *player, Bool reveal )
{
	const Int idx = ( player != nullptr ) ? player->getPlayerIndex() : -1;
	if( idx < 0 || idx >= MAX_PLAYER_COUNT || s_stealthRevealed[ idx ] == reveal )
		return FALSE;
	s_stealthRevealed[ idx ] = reveal;
	if( reveal )
		gxStealthRevealSweep( player );		// at once, not at the next ping
	return TRUE;
}

void gxStealthRevealUpdate( void )
{
	if( TheGameLogic == nullptr || ThePlayerList == nullptr || TheGameLogic->getFrame() % GX_STEALTH_REVEAL_RATE != 0 )
		return;
	for( Int i = 0; i < ThePlayerList->getPlayerCount() && i < MAX_PLAYER_COUNT; ++i )
	{
		Player *p = s_stealthRevealed[ i ] ? ThePlayerList->getNthPlayer( i ) : nullptr;
		// A player out of the game detects nothing: an observer already sees every stealthed unit (StealthUpdate's own rule).
		if( p != nullptr && p->isPlayerActive() )
			gxStealthRevealSweep( p );
	}
}

void gxStealthRevealReset( void )
{
	memset( s_stealthRevealed, 0, sizeof( s_stealthRevealed ) );
}

// CHUNK_GXCheatPower: the off-map Scud Storms still firing. In no crc(): what they fire is objects, which the CRC sees.
class GXCheatPowerState : public Snapshot
{
protected:
	virtual void crc( Xfer * ) override {}
	/** Version Info:
		* 1: Initial version - a count, then per volley the launcher, the target, shots, fired, primed, the weapon's template
		*    name and the weapon (Weapon::xfer)
		* 2: first, MAX_PLAYER_COUNT Bools: who has Reveal stealth on (a version 1 save leaves them all off) */
	virtual void xfer( Xfer *xfer ) override
	{
		XferVersion currentVersion = 2;
		XferVersion version = currentVersion;
		xfer->xferVersion( &version, currentVersion );
		if( version >= 2 )
		{
			static_assert( MAX_PLAYER_COUNT == 40, "version 2 holds MAX_PLAYER_COUNT flags - bump the version" );
			for( Int i = 0; i < MAX_PLAYER_COUNT; ++i )
				xfer->xferBool( &s_stealthRevealed[ i ] );
		}
		UnsignedShort count = (UnsignedShort)s_volleys.size();
		xfer->xferUnsignedShort( &count );
		if( xfer->getXferMode() == XFER_LOAD )
		{
			while( !s_volleys.empty() )
				dropVolley( s_volleys.size() - 1 );
			for( UnsignedShort i = 0; i < count; ++i )
			{
				Volley v;
				xfer->xferObjectID( &v.launcher );
				xfer->xferCoord3D( &v.target );
				xfer->xferInt( &v.shots );
				xfer->xferInt( &v.fired );
				xfer->xferBool( &v.primed );
				AsciiString name;
				xfer->xferAsciiString( &name );
				const WeaponTemplate *tmpl = ( TheWeaponStore != nullptr ) ? TheWeaponStore->findWeaponTemplate( name ) : nullptr;
				if( tmpl == nullptr )
					throw SC_INVALID_DATA;
				v.weapon = TheWeaponStore->allocateNewWeapon( tmpl, PRIMARY_WEAPON );
				s_volleys.push_back( v );		// owned by the list before the xfer below can throw
				xfer->xferSnapshot( s_volleys.back().weapon );
			}
			return;
		}
		for( size_t i = 0; i < s_volleys.size(); ++i )
		{
			Volley &v = s_volleys[ i ];
			xfer->xferObjectID( &v.launcher );
			xfer->xferCoord3D( &v.target );
			xfer->xferInt( &v.shots );
			xfer->xferInt( &v.fired );
			xfer->xferBool( &v.primed );
			AsciiString name = v.weapon->getTemplate()->getName();
			xfer->xferAsciiString( &name );
			xfer->xferSnapshot( v.weapon );
		}
	}
	virtual void loadPostProcess() override
	{
		for( size_t i = 0; i < s_volleys.size(); ++i )
			s_volleys[ i ].weapon->gxLoadPostProcess();		// as WeaponSet does for an object's weapons
	}
};
static GXCheatPowerState s_gxCheatPowerState;
Snapshot *TheGXCheatPowerState = &s_gxCheatPowerState;

AsciiString gxPowerCarrierSide( const SpecialPowerTemplate *sp )
{
	if( sp == nullptr || TheThingFactory == nullptr )
		return AsciiString::TheEmptyString;
	for( Int pass = 0; pass < 2; ++pass )
	{
		for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t != nullptr; t = t->friend_getNextTemplate() )
		{
			if( pass == 0 && ( t->getName().startsWith( "CINE_" ) || t->getName().startsWith( "Boss_" ) ) )
				continue;
			if( carrierOf( static_cast<const ThingTemplate *>( t->getFinalOverride() ), sp, nullptr ).kind != CARRIER_NONE )
				return t->getDefaultOwningSide();
		}
	}
	return AsciiString::TheEmptyString;
}

const char *gxPowerFireWhy( Int result )
{
	switch( result )
	{
		case GX_POWER_FIRED:					return "fired";
		case GX_POWER_NO_CARRIER:			return "no building or unit in this game data carries that power";
		case GX_POWER_NEEDS_OWN:			return "only that player's own building can fire it, and they have none";
		case GX_POWER_NO_SOURCE:			return "that player owns nothing to fire it from";
		case GX_POWER_OWN_DISABLED:		return "that player's building for it is disabled (unpowered, hacked or paused)";
		case GX_POWER_OFFMAP:					return "fired from off the map (no building of their own for it)";
	}
	return "refused";
}
