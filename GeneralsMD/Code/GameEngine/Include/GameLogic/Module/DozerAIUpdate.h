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

// FILE: DozerAIUpdate.h //////////////////////////////////////////////////////////////////////////
// Author: Colin Day, February 2002
// Desc:   Dozer AI behavior
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

// USER INCLUDES //////////////////////////////////////////////////////////////////////////////////
#include "GameLogic/Module/AIUpdate.h"

// FORWARD REFERENCES /////////////////////////////////////////////////////////////////////////////
class AudioEventRTS;

//-------------------------------------------------------------------------------------------------
/** The Dozer primary state machine */
//-------------------------------------------------------------------------------------------------
class DozerPrimaryStateMachine : public StateMachine
{

	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( DozerPrimaryStateMachine, "DozerPrimaryStateMachine" );

public:

  DozerPrimaryStateMachine( Object *owner );
	// virtual destructor prototypes provided by memory pool object

	//-----------------------------------------------------------------------------------------------
	// state transition conditions
	static Bool isBuildMostImportant( State *thisState, void* userData );
	static Bool isRepairMostImportant( State *thisState, void* userData );
	static Bool isFortifyMostImportant( State *thisState, void* userData );

protected:
	// snapshot interface
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;
};


//-------------------------------------------------------------------------------------------------
/** Dozer behaviors that use action sub state machines */
//-------------------------------------------------------------------------------------------------
enum DozerTask CPP_11(: Int) // These enums are saved in the game save file, so DO NOT renumber them. jba.
{
	DOZER_TASK_INVALID = -1,

	DOZER_TASK_BUILD,												///< go build something
	DOZER_TASK_REPAIR,											///< go repair something
	DOZER_TASK_FORTIFY,											///< go fortify something

	DOZER_NUM_TASKS,												// keep this last
	DOZER_TASK_FIRST = 0,
};

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
enum DozerDockPoint CPP_11(: Int)	 // These enums are saved in the game save file, so DO NOT renumber them. jba.
{
	DOZER_DOCK_POINT_START	= 0,
	DOZER_DOCK_POINT_ACTION	= 1,
	DOZER_DOCK_POINT_END		= 2,

	DOZER_NUM_DOCK_POINTS
};

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
enum DozerBuildSubTask CPP_11(: Int)  // These enums are saved in the game save file, so DO NOT renumber them. jba.
{
	DOZER_SELECT_BUILD_DOCK_LOCATION		= 0,
	DOZER_MOVING_TO_BUILD_DOCK_LOCATION	=	1,
	DOZER_DO_BUILD_AT_DOCK							= 2
};

// ------------------------------------------------------------------------------------------------
/** GeneralsX: A builder keeps the one dock point newTask chose for a BUILD task. When the path
	* search cannot reach it (a pinched cell between two packed buildings, upstream TheSuperHackers #2157), the move ends
	* short, the action machine sends the builder back to the SAME point, and that repeats every ~62 frames for ever: the
	* scaffold sits at 0% with an idle-looking dozer.
	* This tracks the short arrivals of a builder that is not disabled, at a dock point with no cell it could stand on within
	* its arrival tolerance (DozerAIUpdate::isUnusableDockPoint) - anything else keeps retail behaviour untouched. A first
	* one keeps retail behaviour (retry the point); a second in a row at the same
	* place asks for a new point chosen from where the builder stands, as a resume order would. Only when that has not
	* reached a dock point after DOZER_MAX_BUILD_REPICKS re-picks AND DOZER_BUILD_GIVE_UP_SECONDS since the first one does
	* the builder give the task up (the scaffold stays for a later order), so a blockage that clears within that time
	* never costs the order. Saved with the dozer/worker (xfer version 3); never part of the game CRC. */
// ------------------------------------------------------------------------------------------------
enum { DOZER_MAX_BUILD_REPICKS = 3, DOZER_BUILD_GIVE_UP_SECONDS = 30 };

struct DozerBuildStallTracker
{
	enum Verdict
	{
		RETRY,		///< retail: go back to the same dock point
		REPICK,		///< choose the dock point again from here
		GIVE_UP		///< cancel the task, keep the scaffold
	};

	DozerBuildStallTracker() { reset(); }
	void reset() { m_shortAt.zero(); m_shortValid = FALSE; m_repicks = 0; m_firstRepickFrame = 0; }
	Verdict onShortArrival( const Coord3D &here, UnsignedInt frame );	///< a BUILD move ended short of its dock point at 'here'
	void xfer( Xfer *xfer );

	Coord3D m_shortAt;		///< where the last BUILD move ended short
	Bool m_shortValid;		///< m_shortAt holds a short arrival not yet answered by a re-pick
	Int m_repicks;				///< re-picks since this task last reached a dock point
	UnsignedInt m_firstRepickFrame;	///< logic frame of the first of those re-picks
};

// ------------------------------------------------------------------------------------------------
/** This is no longer a leaf behavior.  Someone else needs to combine this
	* with another major AIUpdate.  So provide an interface to satisfy the people
	* who look this up by name. */
// ------------------------------------------------------------------------------------------------
class DozerAIInterface
{

	// This is no longer a leaf behavior.  Someone else needs to combine this
	// with another major AIUpdate.  So provide an interface to satisfy the people
	// who look this up by name.

public:

	virtual void onDelete() = 0;

	virtual Real getRepairHealthPerSecond() const = 0;	///< get health to repair per second
	virtual Real getBoredTime() const = 0;							///< how long till we're bored
	virtual Real getBoredRange() const = 0;							///< when we're bored, we look this far away to do things

	// methods to override for the dozer behaviors
	// GeneralsX: queueBehind (SHIFT_PLACE_BUILDINGS, Common/GXProRules.h) - make and pay the site, but leave this builder on its
	// current build and the site with no builder: it waits for the builder to be free (DozerPrimaryIdleState).
	virtual Object *construct( const ThingTemplate *what,
														 const Coord3D *pos, Real angle,
														 Player *owningPlayer,
														 Bool isRebuild, Bool queueBehind = FALSE ) = 0;


	// get task information
	virtual DozerTask getMostRecentCommand() = 0;				///< return task that was most recently issued
	virtual Bool isTaskPending( DozerTask task ) = 0;					///< is there a desire to do the requested task
	virtual ObjectID getTaskTarget( DozerTask task ) = 0;			///< get target of task
	virtual Bool isAnyTaskPending() = 0;								///< is there any dozer task pending

	virtual DozerTask getCurrentTask() const = 0;							///< return the current task we're doing
	// the following should only be used from inside the Dozer state machine!
	// !!! *DO NOT CALL THIS AND SET THE TASK DIRECTLY TO AFFECT BEHAVIOR* !!! ///
	virtual void setCurrentTask( DozerTask task ) = 0;				///< set the current task of the dozer

	virtual Bool getIsRebuild() = 0;										///< get whether or not this is a rebuild.

	// task actions
	virtual void newTask( DozerTask task, Object *target ) = 0;	///< set a desire to do the requested task
	virtual void cancelTask( DozerTask task, Bool rememberTask = false ) = 0;	///< cancel this task from the queue, if it's the current task the dozer will stop working on it. Can remember the cancelled task for resumption.
	virtual void cancelAllTasks() = 0;													///< cancel all tasks from the queue, if it's the current task the dozer will stop working on it

	// internal methods to manage behavior from within the dozer state machine
	virtual void internalTaskComplete( DozerTask task ) = 0;					///< set a dozer task as successfully completed
	virtual void internalCancelTask( DozerTask task ) = 0;						///< cancel this task from the dozer
	virtual void internalTaskCompleteOrCancelled( DozerTask task ) = 0;	///< this is called when tasks are cancelled or completed
	// GeneralsX: see DozerBuildStallTracker (upstream TheSuperHackers #2157)
	virtual Bool onBuildMoveEndedShort() = 0;	///< a BUILD move ended short of its dock point; TRUE = the task was given up
	virtual void onBuildMoveArrived() = 0;		///< a BUILD move reached its dock point

	/** return a dock point for the action and task (if valid) ... note it can return nullptr
	if no point has been set for the combination of task and point */
	virtual const Coord3D* getDockPoint( DozerTask task, DozerDockPoint point ) = 0;

	virtual void setBuildSubTask( DozerBuildSubTask subTask ) = 0;
	virtual DozerBuildSubTask getBuildSubTask() = 0;

	// repairing
	virtual Bool canAcceptNewRepair( Object *obj ) = 0;
	virtual void createBridgeScaffolding( Object *bridgeTower ) = 0;
	virtual void removeBridgeScaffolding( Object *bridgeTower ) = 0;

	virtual void startBuildingSound( const AudioEventRTS *sound, ObjectID constructionSiteID ) = 0;
	virtual void finishBuildingSound() = 0;

};

// ------------------------------------------------------------------------------------------------
/** NOTE: If you edit module data you must do it in both the Dozer *AND* the Worker */
// ------------------------------------------------------------------------------------------------
class DozerAIUpdateModuleData : public AIUpdateModuleData
{

public:

	DozerAIUpdateModuleData();

	// !!!
	// !!! NOTE: If you edit module data you must do it in both the Dozer *AND* the Worker !!!
	// !!!

	Real m_repairHealthPercentPerSecond;	///< how many health points per second the dozer repairs at
	Real m_boredTime;											///< after this many frames, a dozer will try to find something to do on its own
	Real m_boredRange;										///< range the dozers try to auto repair when they're bored

	static void buildFieldParse( MultiIniFieldParse &p );

};

//-------------------------------------------------------------------------------------------------
/** The Dozer AI Update interface.  Dozers are workers that are capable of building all the
	* structures available to a player, as well as repairing building, and fortifying
	* civilian structures */
//-------------------------------------------------------------------------------------------------
class DozerAIUpdate : public AIUpdateInterface, public DozerAIInterface
{

	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( DozerAIUpdate, "DozerAIUpdate" )
	MAKE_STANDARD_MODULE_MACRO_WITH_MODULE_DATA( DozerAIUpdate, DozerAIUpdateModuleData )

public:
	static Bool findGoodBuildOrRepairPosition(const Object* me, const Object* target, Coord3D& positionOut);
	static Object* findGoodBuildOrRepairPositionAndTarget(Object* me, Object* target, Coord3D& positionOut);
	static Bool isUnusableDockPoint(Object* me, const Coord3D& pos);	///< GeneralsX: see DozerBuildStallTracker

public:

	DozerAIUpdate( Thing *thing, const ModuleData* moduleData );
	// virtual destructor prototype provided by memory pool declaration

	virtual DozerAIInterface* getDozerAIInterface() override {return this;}
	virtual const DozerAIInterface* getDozerAIInterface() const override {return this;}

	virtual void onDelete() override;
	virtual void onDisabledEdge(Bool nowDisabled) override;

	//
	// module data methods ... this is LAME, multiple inheritance off an interface with replicated
	// data and code, ick!
	// NOTE: If you edit module data you must do it in both the Dozer *AND* the Worker
	//
	virtual Real getRepairHealthPerSecond() const override;	///< get health to repair per second
	virtual Real getBoredTime() const override;							///< how long till we're bored
	virtual Real getBoredRange() const override;							///< when we're bored, we look this far away to do things

	// methods to override for the dozer behaviors
	virtual Object* construct( const ThingTemplate *what,
														 const Coord3D *pos, Real angle,
														 Player *owningPlayer,
														 Bool isRebuild, Bool queueBehind = FALSE ) override;	///< construct an object


	// get task information
	virtual DozerTask getMostRecentCommand() override;				///< return task that was most recently issued
	virtual Bool isTaskPending( DozerTask task ) override;					///< is there a desire to do the requested task
	virtual ObjectID getTaskTarget( DozerTask task ) override;			///< get target of task
	virtual Bool isAnyTaskPending() override;								///< is there any dozer task pending
	virtual DozerTask getCurrentTask() const override { return m_currentTask; }	///< return the current task we're doing
	virtual void setCurrentTask( DozerTask task ) override { m_currentTask = task; }	///< set the current task of the dozer

	virtual Bool getIsRebuild() override { return m_isRebuild; }	///< get whether or not this building is a rebuild.

	// task actions
	virtual void newTask( DozerTask task, Object *target ) override;	///< set a desire to do the requested task
	virtual void cancelTask( DozerTask task, Bool rememberTask = false ) override;							///< cancel this task from the queue, if it's the current task the dozer will stop working on it
	virtual void cancelAllTasks() override;													///< cancel all tasks from the queue, if it's the current task the dozer will stop working on it

	// internal methods to manage behavior from within the dozer state machine
	virtual void internalTaskComplete( DozerTask task ) override;					///< set a dozer task as successfully completed
	virtual void internalCancelTask( DozerTask task ) override;						///< cancel this task from the dozer
	virtual void internalTaskCompleteOrCancelled( DozerTask task ) override;	///< this is called when tasks are cancelled or completed
	virtual Bool onBuildMoveEndedShort() override;	///< see DozerAIInterface
	virtual void onBuildMoveArrived() override { m_buildStall.reset(); }

	/** return a dock point for the action and task (if valid) ... note it can return nullptr
	if no point has been set for the combination of task and point */
	virtual const Coord3D* getDockPoint( DozerTask task, DozerDockPoint point ) override;

	virtual void setBuildSubTask( DozerBuildSubTask subTask ) override { m_buildSubTask = subTask; };
	virtual DozerBuildSubTask getBuildSubTask() override { return m_buildSubTask; }

	virtual UpdateSleepTime update() override;											///< the update entry point

	// repairing
	virtual Bool canAcceptNewRepair( Object *obj ) override;
	virtual void createBridgeScaffolding( Object *bridgeTower ) override;
	virtual void removeBridgeScaffolding( Object *bridgeTower ) override;

	virtual void startBuildingSound( const AudioEventRTS *sound, ObjectID constructionSiteID ) override;
	virtual void finishBuildingSound() override;

	//
	// the following methods must be overridden so that if a player issues a command the dozer
	// can exit the internal state machine and do whatever the player says
	//
	virtual void aiDoCommand(const AICommandParms* parms) override;
	virtual Bool gxMoveOrderIgnoresPosition() const override { return FALSE; }	// GeneralsX: its aiDoCommand comes first, see AIUpdateInterface


protected:

	virtual void privateRepair( Object *obj, CommandSourceType cmdSource ) override;	///< repair the target
	virtual void privateResumeConstruction( Object *obj, CommandSourceType cmdSource ) override;  ///< resume construction on obj

	virtual void setPreviousTask(DozerTask task);					///< set the previous task
	virtual void resumePreviousTask();									///< resume the previous task if there was one
	virtual void clearPreviousTask();									///< clear the previous task

	struct DozerTaskInfo
	{
		DozerTaskInfo()
		{
			m_targetObjectID = INVALID_ID;
			m_taskOrderFrame = 0;
		}

		ObjectID m_targetObjectID;				///< target object ID of task
		UnsignedInt m_taskOrderFrame;			///< logic frame we decided we wanted to do this task
	} m_task[ DOZER_NUM_TASKS ];				///< tasks we want to do indexed by DozerTask

	DozerPrimaryStateMachine *m_dozerMachine;  ///< the custom state machine for Dozer behavior
	DozerTask m_currentTask;						///< current task the dozer is attending to (if any)
	DozerTask m_previousTask;						///< previous task the dozer was attending to (if any)
	DozerTaskInfo m_previousTaskInfo;		///< info on the previous task the dozer was attending to (if any)
	AudioEventRTS	m_buildingSound;			///< sound is pulled from the object we are building!
	Bool m_isRebuild;										///< is this a rebuild of a previous building?

	//
	// the following info array can be used if we want to have more complicated approaches
	// to our target depending on our task
	//
	struct DozerDockPointInfo
	{
		Bool valid;						///< this point has been set and is valid
		Coord3D location;			///< WORLD location
	} m_dockPoint[ DOZER_NUM_TASKS ][ DOZER_NUM_DOCK_POINTS ];

	DozerBuildSubTask m_buildSubTask;		///< for building and actually docking for the build
	DozerBuildStallTracker m_buildStall;	///< GeneralsX: short arrivals of the BUILD move

private:

	void createMachines();		///< create our behavior machines we need

};

// GeneralsX: SHIFT_PLACE_BUILDINGS (Common/GXProRules.h) - an order given to a human's builder by hand ends its Shift list: its queued
// sites become ordinary abandoned foundations (DozerAIUpdate.cpp). Nothing without the match's rule.
void gxEndShiftList( Object *builder );
// GeneralsX: SHIFT_PLACE_BUILDINGS - TRUE while `builder` has queued sites waiting for it (DozerAIUpdate.cpp).
Bool gxHasShiftList( const Object *builder );
