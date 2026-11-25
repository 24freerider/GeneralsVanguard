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

#include "Common/GlobalData.h"
#include "Common/KindOf.h"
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
#include "GameLogic/Module/UpdateModule.h"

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
	// never reads them; a peer without a shadow manager or a UI keeps none.
	struct Marker
	{
		ObjectID missile;
		RadiusDecal decal;		///< RadiusDecal cannot be copied: markers live on the heap, one each
	};
	std::vector<Marker *> s_markers;

	void addMarker( ObjectID missile, const Coord3D &at )
	{
		if( TheInGameUI == nullptr || ThePlayerList == nullptr || ThePlayerList->getLocalPlayer() == nullptr )
			return;
		const RadiusDecalTemplate &tmpl = TheInGameUI->gxRadiusCursorTemplate( RADIUSCURSOR_SUPERWEAPON_SCATTER_AREA );
		Marker *m = new Marker;
		m->missile = missile;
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

	/// The off-map shot: the carrier's own missiles from a hidden launcher at the map edge farthest from
	/// the target, the way the China Artillery Barrage comes in. Each missile is made and launched the way
	/// WeaponTemplate::fireWeaponTemplate makes a projectile, with the launcher as the firer, so its damage and kills are
	/// the launcher's - the owner's (the launcher outlives the flight). Aim points: the weapon's own ScatterTarget pattern
	/// (the Scud Storm's nine) around the target, in order, the extra shots at the centre - no random number drawn.
	/// Returns how many missiles it launched; none (a mod's projectile without a projectile update) fires nothing at all.
	Int fireOffMap( Player *owner, const SpecialPowerTemplate *sp, const GXSourceWeapon &w, const Coord3D &aim )
	{
		const ThingTemplate *launcherTemplate = TheThingFactory->findTemplate( TheGlobalData->m_specialPowerViewObjectName );
		const ThingTemplate *missileTemplate = w.weapon->getProjectileTemplate();
		Object *launcher = ( launcherTemplate != nullptr && missileTemplate != nullptr )
			? TheThingFactory->newObject( launcherTemplate, owner->getDefaultTeam() ) : nullptr;
		if( launcher == nullptr )
			return 0;

		Coord3D target = aim;
		target.z = TheTerrainLogic->getGroundHeight( target.x, target.y );
		Coord3D from = TheTerrainLogic->findFarthestEdgePoint( &target );
		from.z += 300.0f;	// OCLSpecialPower.cpp CREATE_ABOVE_LOCATION_HEIGHT, as the artillery's CREATE_AT_EDGE_FARTHEST_FROM_TARGET
		const Real heading = WWMath::Atan2( target.y - from.y, target.x - from.x );
		launcher->setShroudClearingRange( 0.0f );	// it reveals nothing at the edge; the view object below reveals the target
		launcher->setOrientation( heading );
		static NameKeyType key_DeletionUpdate = NAMEKEY( "DeletionUpdate" );
		DeletionUpdate *del = (DeletionUpdate *)launcher->findUpdateModule( key_DeletionUpdate );
		if( del != nullptr )
			del->setLifetimeRange( LOGICFRAMES_PER_SECOND * 90, LOGICFRAMES_PER_SECOND * 90 );	// longer than any flight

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
		s_lastShot.shots = fireOffMap( owner, sp, plan.weapon, target );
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

void gxPowerCarriers( std::vector<GXPowerCarrier> &out )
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
			Bool seen = FALSE;
			for( size_t k = 0; k < out.size() && !seen; ++k )
				seen = out[ k ].power == sp && out[ k ].side.compare( final->getDefaultOwningSide() ) == 0;
			if( seen )
				continue;
			GXPowerCarrier c;
			c.side = final->getDefaultOwningSide();
			c.power = sp;
			c.carrier = final;
			out.push_back( c );
		}
	}
}

void gxPowerMarkersUpdate( void )
{
	if( s_markers.empty() || TheGameLogic == nullptr )
		return;
	for( size_t i = 0; i < s_markers.size(); )
	{
		const Object *missile = TheGameLogic->findObjectByID( s_markers[ i ]->missile );
		if( missile == nullptr || missile->isEffectivelyDead() )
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
}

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
