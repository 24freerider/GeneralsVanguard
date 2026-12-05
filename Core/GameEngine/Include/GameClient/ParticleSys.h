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

// ParticleSys.h //////////////////////////////////////////////////////////////////////////////////
// Particle System type definitions
// Author: Michael S. Booth, November 2001
///////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Common/AsciiString.h"
#include "Common/GameMemory.h"
#include "Common/GameType.h"
#include "Common/Snapshot.h"
#include "Common/SubsystemInterface.h"
#include "GameClient/ClientRandomValue.h"

#include "WWMath/matrix3d.h"		///< @todo Replace with our own matrix library
#include "Common/STLTypedefs.h"


/// @todo Once the client framerate is decoupled, the frame counters within will have to become time-based

class Particle;
class ParticleSystem;
class ParticleSystemManager;
class Drawable;
class Object;
struct FieldParse;
class INI;
class DebugWindowDialog;		// really ParticleEditorDialog
class RenderInfoClass;			// ick

enum ParticleSystemID CPP_11(: Int)
{
	INVALID_PARTICLE_SYSTEM_ID = 0
};

constexpr const UnsignedInt INVALID_VOLUME_PARTICLE_DEPTH = 0; //The volume depth is not initialized
constexpr const UnsignedInt DEFAULT_VOLUME_PARTICLE_DEPTH = 1; //The Default is not to do the volume thing!
constexpr const UnsignedInt MIN_VOLUME_PARTICLE_DEPTH = 2;
constexpr const UnsignedInt OPTIMUM_VOLUME_PARTICLE_DEPTH = 6;
constexpr const UnsignedInt MAX_VOLUME_PARTICLE_DEPTH = 16;

// TheSuperHackers @info The X and Y angles are not necessary for particles because there are only 2 placement modes:
// Billboard (always facing camera) and Ground Aligned, which overwrite any rotations on the X and Y axis by design.
// Therefore particles can only be rotated on the Z axis. Zero Hour never had X and Y angles, but Generals did.
#define PARTICLE_USE_XY_ROTATION (0)

//--------------------------------------------------------------------------------------------------------------

enum { MAX_KEYFRAMES=8 };

struct Keyframe
{
	Real value;
	UnsignedInt frame;
};

struct RGBColorKeyframe
{
	RGBColor color;
	UnsignedInt frame;
};

enum ParticlePriorityType CPP_11(: Int)
{
	INVALID_PRIORITY = 0,
	PARTICLE_PRIORITY_LOWEST = 1,
//	FLUFF = PARTICLE_PRIORITY_LOWEST,		///< total and absolute fluff
//	DEBRIS,		///< debris related particles
//	NATURE,	///< neato effects we just might see in the world
//	WEAPON,		///< Weapons firing and flying in the air
//	DAMAGE,		///< taking damage/dying explosions
//	SPECIAL,	///< super special top priority like a superweapon

	WEAPON_EXPLOSION = PARTICLE_PRIORITY_LOWEST,
	SCORCHMARK,
	DUST_TRAIL,
	BUILDUP,
	DEBRIS_TRAIL,
	UNIT_DAMAGE_FX,
	DEATH_EXPLOSION,
	SEMI_CONSTANT,
	CONSTANT,
	WEAPON_TRAIL,
	AREA_EFFECT,
	CRITICAL,				///< super special top priority like a superweapon
	ALWAYS_RENDER,	///< used for logically important display (not just fluff), so must never be culled, regardless of particle cap, lod, etc
	// !!! *Noting* goes here ... special is the top priority !!!
	NUM_PARTICLE_PRIORITIES,
	PARTICLE_PRIORITY_HIGHEST = NUM_PARTICLE_PRIORITIES - 1,
};

/**
 * This structure is filled out and passed to the constructor of a Particle to initialize it
 */
class ParticleInfo : public Snapshot
{

public:

	ParticleInfo();

	Coord3D m_vel;															///< initial velocity
	Coord3D m_pos;															///< initial position
	Coord3D m_emitterPos;												///< position of the emitter
	Real m_velDamping;													///< velocity damping coefficient

#if PARTICLE_USE_XY_ROTATION
	Real m_angleX;															///< initial angle around X axis
	Real m_angleY;															///< initial angle around Y axis
#endif
	Real m_angleZ;															///< initial angle around Z axis
#if PARTICLE_USE_XY_ROTATION
	Real m_angularRateX;												///< initial angle around X axis
	Real m_angularRateY;												///< initial angle around Y axis
#endif
	Real m_angularRateZ;												///< initial angle around Z axis
	Real m_angularDamping;											///< angular velocity damping coefficient

	UnsignedInt m_lifetime;											///< lifetime of this particle

	Real m_size;																///< size of the particle
	Real m_sizeRate;														///< rate of change of size
	Real m_sizeRateDamping;											///< damping of size change rate

	Keyframe m_alphaKey[ MAX_KEYFRAMES ];
	RGBColorKeyframe m_colorKey[ MAX_KEYFRAMES ];

	Real m_colorScale;													///< color "scaling" coefficient

	Real m_windRandomness;											///< multiplier for wind randomness per particle

	Bool m_particleUpTowardsEmitter;						///< if this is true, then the 0.0 Z rotation should actually
																							///< correspond to the direction of the emitter.

protected:

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

};


/**
 * An individual particle created by a ParticleSystem.
 * NOTE: Particles cannot exist without a parent particle system.
 */
class Particle : public MemoryPoolObject,
								 public ParticleInfo
{

	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( Particle, "ParticlePool" )

public:

	Particle( ParticleSystem *system, const ParticleInfo *data );

	Bool update();												///< update this particle's behavior - return false if dead
	void doWindMotion();									///< do wind motion (if present) from particle system

	void applyForce( const Coord3D *force );		///< add the given acceleration

	const Coord3D *getPosition() { return &m_pos; }
	Real getSize() { return m_size; }
	Real getAngle() { return m_angleZ; }
	Real getAlpha() { return m_alpha; }
	const RGBColor *getColor() { return &m_color; }
	void setColor( RGBColor *color ) { m_color = *color; }

	Bool isInvisible();										///< return true if this particle is invisible
	Bool isCulled () {return m_isCulled;}				///< return true if the particle falls off the edge of the screen
	void setIsCulled (Bool enable) { m_isCulled = enable;}		///< set particle to not visible because it's outside view frustum

	void controlParticleSystem( ParticleSystem *sys ) { m_systemUnderControl = sys; }
	void detachControlledParticleSystem() { m_systemUnderControl = nullptr; }

	// get priority of this particle ... which is the priority of the system it belongs to
	ParticlePriorityType getPriority();

	UnsignedInt getPersonality() { return m_personality; };
	void setPersonality(UnsignedInt p) { m_personality = p; };

protected:

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

	void computeAlphaRate();							///< compute alpha rate to get to next key
	void computeColorRate();							///< compute color change to get to next key

public:
	// GeneralsX @feature ZeroHourEarth 28/11/2026: where it was, how big and how opaque, at its update before the last
	// (Particle::update) - the draw blends from them to the current by the render phase, so particles move smoothly
	// while the logic ticks slower than the screen draws (World Exploration's slow motion: 7.5 updates a second)
	Coord3D						m_gxPrevPos;
	Real							m_gxPrevSize;
	Real							m_gxPrevAlpha;
	Particle *				m_systemNext;
	Particle *				m_systemPrev;
	Particle *				m_overallNext;
	Particle *				m_overallPrev;

protected:
	ParticleSystem *	m_system;										///< the particle system this particle belongs to
	UnsignedInt				m_personality;							    ///< each new particle assigned a number one higher than the previous

	// most of the particle data is derived from ParticleInfo

	Coord3D						m_accel;														///< current acceleration
	Coord3D						m_lastPos;													///< previous position
	UnsignedInt				m_lifetimeLeft;									///< lifetime remaining, if zero -> destroy
	UnsignedInt				m_createTimestamp;							///< frame this particle was created

	Real							m_alpha;																///< current alpha of this particle
	Real							m_alphaRate;														///< current rate of alpha change
	Int								m_alphaTargetKey;												///< next index into key array

	RGBColor					m_color;														///< current color of this particle
	RGBColor					m_colorRate;												///< current rate of color change
	Int								m_colorTargetKey;												///< next index into key array


	Bool							m_isCulled;														///< status of particle relative to screen bounds
	// GeneralsX: Union tag: TRUE from a load's xfer until loadPostProcess, while the union holds the
	// saved ID rather than a pointer. Ports upstream PR #3579 (68d1668ab).
	// Upstream reference: Caball009, PR #3579 https://github.com/TheSuperHackers/GeneralsGameCode/pull/3579
	Bool							m_xferSystemUnderControl;							///< union tag to signal which field is active for systemUnderControl

public:
	Bool							m_inSystemList;
	Bool							m_inOverallList;

	union
	{
		ParticleSystemID	m_xferSystemUnderControlID;	///< xfer uses IDs to store pointers and looks them up after
		ParticleSystem *	m_systemUnderControl;			///< the particle system attached to this particle (not the system that created us)
	};

};

/**
 * All of the properties of a particle system, used by both ParticleSystemTemplates
 * and ParticleSystem classes.
 */
class ParticleSystemInfo : public Snapshot
{

public:

	ParticleSystemInfo();												///< to set defaults.

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

	Bool m_isOneShot;														///< if true, destroy system after one burst has occurred

	enum ParticleShaderType
	{
		INVALID_SHADER=0, ADDITIVE, ALPHA, ALPHA_TEST, MULTIPLY,
		PARTICLE_SHADER_TYPE_COUNT
	}
	m_shaderType;																///< how this particle is rendered

	enum ParticleType
	{
		INVALID_TYPE=0, PARTICLE, DRAWABLE, STREAK, VOLUME_PARTICLE, SMUDGE, ///< is a particle a 2D-screen-facing particle, or a Drawable, or a Segment in a streak?
		PARTICLE_TYPE_COUNT
	}
	m_particleType;

	AsciiString m_particleTypeName;							///< if PARTICLE, texture filename, if DRAWABLE, Drawable name

#if PARTICLE_USE_XY_ROTATION
	GameClientRandomVariable m_angleX;										///< initial angle around X axis
	GameClientRandomVariable m_angleY;										///< initial angle around Y axis
#endif
	GameClientRandomVariable m_angleZ;										///< initial angle around Z axis
#if PARTICLE_USE_XY_ROTATION
	GameClientRandomVariable m_angularRateX;							///< initial angle around X axis
	GameClientRandomVariable m_angularRateY;							///< initial angle around Y axis
#endif
	GameClientRandomVariable m_angularRateZ;							///< initial angle around Z axis
	GameClientRandomVariable m_angularDamping;						///< angular velocity damping coefficient

	GameClientRandomVariable m_velDamping;								///< velocity damping factor

	GameClientRandomVariable m_lifetime;									///< lifetime of emitted particles
	UnsignedInt m_systemLifetime;								///< lifetime of the particle system

	GameClientRandomVariable m_startSize;									///< initial size of emitted particles
	GameClientRandomVariable m_startSizeRate;							///< change in start size of emitted particles
	GameClientRandomVariable m_sizeRate;									///< rate of change of size
	GameClientRandomVariable m_sizeRateDamping;						///< damping of size change


	UnsignedInt m_volumeParticleDepth;								///< how many layers deep to draw the particle, if >1

	struct RandomKeyframe
	{
		GameClientRandomVariable var;												///< the range of values at this keyframe
		UnsignedInt frame;												///< the frame number
	};


	RandomKeyframe m_alphaKey[ MAX_KEYFRAMES ];
	RGBColorKeyframe m_colorKey[ MAX_KEYFRAMES ];	///< color of particle

	typedef Int Color;

	void tintAllColors( Color tintColor );

	GameClientRandomVariable m_colorScale;								///< color coefficient

	GameClientRandomVariable m_burstDelay;								///< time between particle emissions
	GameClientRandomVariable m_burstCount;								///< number of particles emitted per burst

	GameClientRandomVariable m_initialDelay;							///< delay before particles begin emitting

	Coord3D m_driftVelocity;										///< additional velocity added to all particles
	Real m_gravity;															///< gravity acceleration (global Z) for particles in this system

	AsciiString m_slaveSystemName;							///< if non-empty, create a system whose particles track this system's
	Coord3D m_slavePosOffset;										///< positional offset of slave particles relative to master's

	AsciiString m_attachedSystemName;						///< if non-empty, create a system attached to each particle of this system

	//-------------------------------------------------------
	// The direction and speed at which particles are emitted
	enum EmissionVelocityType
	{
		INVALID_VELOCITY=0, ORTHO, SPHERICAL, HEMISPHERICAL, CYLINDRICAL, OUTWARD,
		EMISSION_VELOCITY_TYPE_COUNT
	}
	m_emissionVelocityType;

	ParticlePriorityType m_priority;

	union
	{
		struct
		{
			GameClientRandomVariable x;												///< initial speed of particle along X axis
			GameClientRandomVariable y;												///< initial speed of particle along Y axis
			GameClientRandomVariable z;												///< initial speed of particle along Z axis
		}
		ortho;

		struct
		{
			GameClientRandomVariable speed;										///< initial speed of particle along random radial direction
		}
		spherical, hemispherical;

		struct
		{
			GameClientRandomVariable radial;									///< initial speed of particle in the disk
			GameClientRandomVariable normal;									///< initial speed of particle perpendicular to disk
		}
		cylindrical;

		struct
		{
			GameClientRandomVariable speed;										///< speed outward from emission volume
			GameClientRandomVariable otherSpeed;							///< speed along "other" axis, such as cylinder length
		}
		outward;
	}
	m_emissionVelocity;

	//----------------------------------------------------------
	// The volume of space where particles are initially created
	// Note that the volume is relative to the system's position and orientation
	enum EmissionVolumeType
	{
		INVALID_VOLUME=0, POINT, LINE, BOX, SPHERE, CYLINDER,
		EMISSION_VOLUME_TYPE_COUNT
	}
	m_emissionVolumeType;												///< the type of volume where particles are created

	union emissionVolumeUnion
	{
		// point just uses system's position

		// line
		struct
		{
			Coord3D start, end;
		}
		line;

		// box
		struct
		{
			Coord3D halfSize;
		}
		box;

		// sphere
		struct
		{
			Real radius;
		}
		sphere;

		// cylinder
		struct
		{
			Real radius;
			Real length;
		}
		cylinder;
	}
	m_emissionVolume;														///< the dimensions of the emission volume

	Bool m_isEmissionVolumeHollow;							///< if true, only create particles at boundary of volume

	enum ParticleAlignmentType CPP_11(: Int)
	{
		PARTICLE_ALIGNMENT_BILLBOARD = 0,
		PARTICLE_ALIGNMENT_XYPLANAR,
		PARTICLE_ALIGNMENT_TYPE_COUNT
	};
	ParticleAlignmentType m_particleAlignment;		///< align particles toward the camera or with the XY plane.
	Bool m_isEmitAboveGroundOnly;								///< if true, only emit particles when the system is above ground.
	Bool m_isParticleUpTowardsEmitter;					///< if true, align the up direction to be towards the emitter.

	enum WindMotion
	{
		WIND_MOTION_INVALID = 0,
		WIND_MOTION_NOT_USED,
		WIND_MOTION_PING_PONG,
		WIND_MOTION_CIRCULAR,

		WIND_MOTION_COUNT
	};
	WindMotion m_windMotion;				///< motion of the wind angle updating
	Real m_windAngle;								///< angle of the "wind" associated with this system
	Real m_windAngleChange;					///< current how fast the angle changes (higher=faster change)
	Real m_windAngleChangeMin;			///< min for angle change
	Real m_windAngleChangeMax;			///< max for angle change
	Real m_windMotionStartAngle;						///< (for ping pong) angle 1 of the ping pong
	Real m_windMotionStartAngleMin;					///< (for ping pong) min angle for angle 1
	Real m_windMotionStartAngleMax;					///< (for ping pong) max angle for angle 1
	Real m_windMotionEndAngle;							///< (for ping pong) angle 2 of the ping pong
	Real m_windMotionEndAngleMin;						///< (for ping pong) min angle for angle 2
	Real m_windMotionEndAngleMax;						///< (for ping pong) max angel for angle 2
	Byte m_windMotionMovingToEndAngle;			///< (for ping pong) TRUE if we're moving "towards" the end angle

};

//--------------------------------------------------------------------------------------------------------------

#ifdef DEFINE_PARTICLE_SYSTEM_NAMES

/**** NOTE: These MUST be kept in sync with the enumerations above *****/

static const char *const ParticleShaderTypeNames[] =
{
	"NONE", "ADDITIVE", "ALPHA", "ALPHA_TEST", "MULTIPLY", nullptr
};
static_assert(ARRAY_SIZE(ParticleShaderTypeNames) == ParticleSystemInfo::PARTICLE_SHADER_TYPE_COUNT + 1, "Incorrect array size");

static const char *const ParticleTypeNames[] =
{
	"NONE", "PARTICLE", "DRAWABLE", "STREAK", "VOLUME_PARTICLE", "SMUDGE", nullptr
};
static_assert(ARRAY_SIZE(ParticleTypeNames) == ParticleSystemInfo::PARTICLE_TYPE_COUNT + 1, "Incorrect array size");

static const char *const EmissionVelocityTypeNames[] =
{
	"NONE", "ORTHO", "SPHERICAL", "HEMISPHERICAL", "CYLINDRICAL", "OUTWARD", nullptr
};
static_assert(ARRAY_SIZE(EmissionVelocityTypeNames) == ParticleSystemInfo::EMISSION_VELOCITY_TYPE_COUNT + 1, "Incorrect array size");

static const char *const EmissionVolumeTypeNames[] =
{
	"NONE", "POINT", "LINE", "BOX", "SPHERE", "CYLINDER", nullptr
};
static_assert(ARRAY_SIZE(EmissionVolumeTypeNames) == ParticleSystemInfo::EMISSION_VOLUME_TYPE_COUNT + 1, "Incorrect array size");

static const char *const ParticlePriorityNames[] =
{
	"NONE", "WEAPON_EXPLOSION","SCORCHMARK","DUST_TRAIL","BUILDUP","DEBRIS_TRAIL","UNIT_DAMAGE_FX","DEATH_EXPLOSION","SEMI_CONSTANT","CONSTANT","WEAPON_TRAIL","AREA_EFFECT","CRITICAL", "ALWAYS_RENDER", nullptr
};
static_assert(ARRAY_SIZE(ParticlePriorityNames) == NUM_PARTICLE_PRIORITIES + 1, "Incorrect array size");

static const char *const GroundAlignmentTypeNames[] =
{
	"No", "Yes", nullptr
};
static_assert(ARRAY_SIZE(GroundAlignmentTypeNames) == ParticleSystemInfo::PARTICLE_ALIGNMENT_TYPE_COUNT + 1, "Incorrect array size");

static const char *const WindMotionNames[] =
{
	"NONE", "Unused", "PingPong", "Circular", nullptr
};
static_assert(ARRAY_SIZE(WindMotionNames) == ParticleSystemInfo::WIND_MOTION_COUNT + 1, "Incorrect array size");

#endif

/**
 * A ParticleSystemTemplate, used by the ParticleSystemManager to instantiate ParticleSystems.
 */
class ParticleSystemTemplate : public MemoryPoolObject, protected ParticleSystemInfo
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( ParticleSystemTemplate, "ParticleSystemTemplatePool" )

public:
	ParticleSystemTemplate( const AsciiString &name );

	void validate();

	const AsciiString& getName() const { return m_name; }

	// This function was made const because of update modules' module data being all const.
	ParticleSystem *createSlaveSystem( Bool createSlaves = TRUE ) const ;					///< if returns non-null, it is a slave system for use

	const FieldParse *getFieldParse() const { return m_fieldParseTable; }	///< Parsing from INI access
	static void parseRGBColorKeyframe( INI* ini, void *instance, void *store, const void* /*userData*/ );
	static void parseRandomKeyframe( INI* ini, void *instance, void *store, const void* /*userData*/ );
	static void parseRandomRGBColor( INI* ini, void *instance, void *store, const void* /*userData*/ );
	static void parseRandomRGBColorRate( INI* ini, void *instance, void *store, const void* /*userData*/ );

protected:
	friend class ParticleSystemManager;					///< @todo remove this friendship
	friend class ParticleSystem;								///< @todo remove this friendship

	// These friendships are naughty but necessary for particle editing.
	friend class DebugWindowDialog;							///< @todo remove this friendship when no longer editing particles
	friend void _updateAsciiStringParmsToSystem(ParticleSystemTemplate *particleTemplate);
	friend void _updateAsciiStringParmsFromSystem(ParticleSystemTemplate *particleTemplate);
	friend void _writeSingleParticleSystem( File *out, ParticleSystemTemplate *templ );

	static const FieldParse m_fieldParseTable[];			///< the parse table for INI definition

protected:
	AsciiString								m_name;													///< the name of this template

	// This has to be mutable because of the delayed initialization thing in createSlaveSystem
	mutable const ParticleSystemTemplate *m_slaveTemplate;		///< if non-null, use this to create a slave system

	// template attribute data inherited from ParticleSystemInfo class
};

/**
 * A particle system, responsible for creating Particles.
 * If a particle system has finished, but still has particles "in the air", it must wait
 * before destroying itself in order to ensure everything can be cleaned up if the system
 * is reset.
 */
class ParticleSystem : public MemoryPoolObject,
											 public ParticleSystemInfo
{

	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( ParticleSystem, "ParticleSystemPool" )

public:

	ParticleSystem( const ParticleSystemTemplate *sysTemplate,
									ParticleSystemID id,
									Bool createSlaves );			///< create a particle system from a template and assign it this ID

	ParticleSystemID getSystemID() const { return m_systemID; }	///< get unique system ID

	void setPosition( const Coord3D *pos );			///< set the position of the particle system
	void getPosition( Coord3D *pos );				///< get the position of the particle system
	void setLocalTransform( const Matrix3D *matrix );	///< set the system's local transform
	void rotateLocalTransformX( Real x );				///< rotate local transform matrix
	void rotateLocalTransformY( Real y );				///< rotate local transform matrix
	void rotateLocalTransformZ( Real z );				///< rotate local transform matrix
	// GeneralsX: render-split step 6: out of line and deferred like the other operations - a model's
	// bone-attached systems are repositioned by AnimatedParticleSysBoneClientUpdate, which StealthUpdate can run inside the tick.
	void setSkipParentXfrm(Bool enable); ///<disable transforming particle system with parent matrix.

	const Coord3D *getDriftVelocity() { return &m_driftVelocity; }	///< get the drift velocity of the system

	void attachToDrawable( const Drawable *draw );							///< attach this particle system to a Drawable
	void attachToObject( const Object *obj );									///< attach this particle system to an Object

	virtual Bool update( Int localPlayerIndex );								///< update this particle system, return false if dead
	void updateWindMotion();							///< update wind motion

	void setControlParticle( Particle *p );			///< set control particle

	void start();													///< (re)start a stopped particle system
	void stop();													///< stop a particle system from emitting
	void destroy();												///< stop emitting, and wait for particles to die, then destroy self

	// GeneralsX: render-split step 6: the multiplier setters and trigger() are out of line and
	// deferred like every other operation on a published system (ParticleSys.cpp).
	void setVelocityMultiplier( const Coord3D *value );	///< set the velocity multiplier coefficient
	const Coord3D *getVelocityMultiplier() { return &m_velCoeff; }					///< get the velocity multiplier coefficient

	void setBurstCountMultiplier( Real value );
	Real getBurstCountMultiplier() { return m_countCoeff; }

	void setBurstDelayMultiplier( Real value );
	Real getBurstDelayMultiplier() { return m_delayCoeff; }

	void setSizeMultiplier( Real value );
	Real getSizeMultiplier() { return m_sizeCoeff; }

	/// Force a burst of particles to be emitted immediately.
	void trigger ();

	// GeneralsX: Both setters take LOGIC frames (every caller converts msec or a
	// logic duration) and store particle updates, which run on the 30 Hz legacy cadence. See ParticleSys.cpp.
	void setInitialDelay( UnsignedInt logicFrames );

	const AsciiString& getParticleTypeName() const { return m_particleTypeName; }	///< return the name of the particles
	Bool isUsingParticles() const { return m_particleType == PARTICLE; }
	Bool isUsingDrawables() const { return m_particleType == DRAWABLE; }
	Bool isUsingStreak() const { return m_particleType == STREAK; }
	Bool isUsingSmudge() const { return m_particleType == SMUDGE; }
	Bool isUsingVolumeParticles() const { return m_particleType == VOLUME_PARTICLE; }
	UnsignedInt getVolumeParticleDepth() const { return m_volumeParticleDepth; }

	ParticleAlignmentType getParticleAlignment() const { return m_particleAlignment; }
	Bool isFieldParticle() const { return m_particleAlignment != PARTICLE_ALIGNMENT_BILLBOARD; }

	ParticleShaderType getShaderType() const { return m_shaderType; }

	void setSlave( ParticleSystem *slave );			///< set a slave system for us
	ParticleSystem *getSlave() { return m_slaveSystem; }
	void setMaster( ParticleSystem *master );  ///< make this a slave with a master
	ParticleSystem *getMaster() { return m_masterSystem; }
	const Coord3D *getSlavePositionOffset() { return &m_slavePosOffset; }

	void setSystemLifetime( UnsignedInt logicFrames ); ///< not the particle life, the system!... Lorenzen
	void setLifetimeRange( Real min, Real max );
	Bool isSystemForever() const {return m_isForever;}

	UnsignedInt getStartFrame() { return m_startTimestamp; }	///< return frame when this system was created
	Bool isDestroyed() const { return m_isDestroyed; }

	void setSaveable( Bool b );
	Bool isSaveable() const { return m_isSaveable; }

	/// called when the particle this system is controlled by dies
	void detachControlParticle( Particle *p ) { m_controlParticle = nullptr; }

	/// called to merge two systems info. If slaveNeedsFullPromotion is true, then the slave needs to be aware of how many particles
	/// to generate as well.
	static ParticleInfo mergeRelatedParticleSystems( ParticleSystem *masterParticleSystem, ParticleSystem *slaveParticleSystem, Bool slaveNeedsFullPromotion);

	/// @todo Const this (MSB)
	const ParticleSystemTemplate *getTemplate() { return m_template; }	///< get the template used to create this system

	// @todo Const this jkmcd
	Particle *getFirstParticle() { return m_systemParticlesHead; }

	void addParticle( Particle *particleToAdd );
	/// when a particle dies, it calls this method - ONLY FOR USE BY PARTICLE
	void removeParticle( Particle *p );
	UnsignedInt getParticleCount() const { return m_particleCount; }

	ObjectID getAttachedObject() { return m_attachedToObjectID; }
	DrawableID getAttachedDrawable() { return m_attachedToDrawableID; }

	// Access to dynamically changing part of a particle system.
	// GeneralsX: render-split step 6: out of line, so the simulation's per-tick resize of a
	// published system (FirestormDynamicGeometryInfoUpdate) is deferred like the other operations (ParticleSys.cpp).
	void setEmissionVolumeSphereRadius( Real newRadius );
	void setEmissionVolumeCylinderRadius( Real newRadius );
	EmissionVolumeType getEmisionVolumeType() const { return m_emissionVolumeType; }
	ParticlePriorityType getPriority() const { return m_priority; }

	// Access to wind motion
	Real getWindAngle() { return m_windAngle; }
	WindMotion getWindMotion() { return m_windMotion; }

protected:

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

	virtual Particle *createParticle( const ParticleInfo *data,
																		ParticlePriorityType priority,
																		Bool forceCreate = FALSE );	///< factory method for particles


	const ParticleInfo *generateParticleInfo( Int particleNum, Int particleCount );	///< generate a new, random set of ParticleInfo
	const Coord3D *computeParticlePosition();		///< compute a position based on emission properties
	const Coord3D *computeParticleVelocity( const Coord3D *pos );	///< compute a velocity vector based on emission properties
	const Coord3D *computePointOnUnitSphere();	///< compute a random point on a unit sphere

protected:
	Particle *				m_systemParticlesHead;
	Particle *				m_systemParticlesTail;

	UnsignedInt				m_particleCount;								///< current count of particles for this system
	ParticleSystemID	m_systemID;											///< unique id given to this system from the particle system manager

	DrawableID				m_attachedToDrawableID;					///< if non-zero, system is parented to this Drawable
	ObjectID					m_attachedToObjectID;						///< if non-zero, system is parented to this Object

	Matrix3D					m_localTransform;								///< local orientation & position of system
	Matrix3D					m_transform;										///< composite transform of parent Drawable and local

	UnsignedInt				m_burstDelayLeft;								///< when zero, emit a particle burst
	UnsignedInt				m_delayLeft;										///< decremented until zero

	UnsignedInt				m_startTimestamp;								///< timestamp when this particle system was (re)started
	UnsignedInt				m_systemLifetimeLeft;						///< lifetime remaining for entire particle system
	UnsignedInt				m_personalityStore;							///< increments each time it is assigned to each new particle
																										///< so that each particle gets an ever greater number

	Real							m_accumulatedSizeBonus;					///< For a system that wants to make particles start bigger and bigger.  StartSizeRate

	Coord3D						m_velCoeff;											///< scalar value multiplied by all velocity parameters
	Real							m_countCoeff;										///< scalar value multiplied by burst count
	Real							m_delayCoeff;										///< scalar value multiplied by burst delay
	Real							m_sizeCoeff;										///< scalar value multiplied by initial size

	Coord3D						m_pos;													///< this is the position to emit at.
	Coord3D						m_lastPos;											///< this is the previous position we emitted at.

	ParticleSystem *	m_slaveSystem;									///< if non-null, another system this one has control of
	ParticleSystemID	m_slaveSystemID;								///< id of slave system (if present)

	ParticleSystem *	m_masterSystem;									///< if non-null, the system that controls this one
	ParticleSystemID	m_masterSystemID;								///< master system id (if present);

	const ParticleSystemTemplate *	m_template;						///< the template this system was constructed from
	Particle *											m_controlParticle;		///< if non-null, this system is controlled by this particle

	Bool							m_isLocalIdentity;										///< if true, the matrix can be ignored
	Bool							m_isIdentity;													///< if true, the matrix can be ignored
	Bool							m_isForever;													///< System has infinite lifetime
	Bool							m_isStopped;													///< if stopped, do not emit particles
	Bool							m_isDestroyed;												///< are we destroyed and waiting for particles to die
	Bool							m_isFirstPos;													///< true if this system hasn't been drawn before.
	Bool							m_isSaveable;													///< true if this system should be saved/loaded
	Bool							m_skipParentXfrm;											///< true if this system is already in world space.

	// GeneralsX: Own node in ParticleSystemManager::m_allParticleSystemList,
	// so retiring a system erases in O(1) instead of a std::find over every live system.
	friend class ParticleSystemManager;
	std::list<ParticleSystem *>::iterator m_managerListIt;
	Bool							m_inManagerList;

	// GeneralsX: render-split step 6 (GXRenderSplit.h, ParticleSys.cpp): a system created inside
	// the tick window is STAGED - constructed, ID taken, pointer returned, but in none of the manager's lists until the
	// window's replay publishes it. An operation the simulation side calls on a PUBLISHED system is queued by ID.
	template <typename Apply> Bool gxDefer( const Apply &apply, Bool movesPosition = FALSE );	///< TRUE: queued, do not apply now
	void gxTrace( UnsignedInt op, const void *args, size_t bytes ) const;	///< [GXRSPART], probe only
	unsigned long			m_gxMovedInWindow;							///< probe only: the window serial a position change was queued in
	unsigned long			m_gxPublishedBy;								///< the GXRenderSplit replay that published it, 0 = published at creation

	// the actual particle system data is inherited from ParticleSystemInfo

};


//--------------------------------------------------------------------------------------------------------------
/**
 * The particle system manager, responsible for maintaining all ParticleSystems
 */
class ParticleSystemManager : public SubsystemInterface,
															public Snapshot
{

public:

	typedef std::list<ParticleSystem*> ParticleSystemList;
	typedef ParticleSystemList::iterator ParticleSystemListIt;
	typedef std::hash_map<ParticleSystemID, ParticleSystem *, rts::hash<ParticleSystemID>, rts::equal_to<ParticleSystemID>/**/> ParticleSystemIDMap;
	typedef std::hash_map<AsciiString, ParticleSystemTemplate *, rts::hash<AsciiString>, rts::equal_to<AsciiString>/**/> TemplateMap;

	ParticleSystemManager();
	virtual ~ParticleSystemManager() override;

	virtual void init() override;									///< initialize the manager
	virtual void reset() override;									///< reset the manager and all particle systems
	virtual void update() override;								///< update all particle systems

	virtual Int getOnScreenParticleCount() = 0;   ///< returns the number of particles on screen
  virtual void setOnScreenParticleCount(int count);

	ParticleSystemTemplate *findTemplate( const AsciiString &name ) const;
	ParticleSystemTemplate *findParentTemplate( const AsciiString &name, int parentNum ) const;
	ParticleSystemTemplate *newTemplate( const AsciiString &name );
	/// GeneralsX: a map.ini (INI_LOAD_CREATE_OVERRIDES) is about to parse into this template; undoOverrideLoads() undoes it
	void noteOverrideLoad( ParticleSystemTemplate *sysTemplate, Bool created );
	/// GeneralsX: put every template back as before the map's map.ini (GameEngine::resetSubsystems, after resetAll)
	void undoOverrideLoads();

	/// given a template, instantiate a particle system
	// GeneralsX: Virtual in both CRC modes: ParticleSystemManagerDummy overrides it so a headless
	// peer keeps its templates loaded but never creates a system (see the dummy below).
	virtual ParticleSystem *createParticleSystem( const ParticleSystemTemplate *sysTemplate, Bool createSlaves = TRUE );

	/** given a template, instantiate a particle system.
		if attachTo is not null, attach the particle system to the given object.
		return the particle system's ID, NOT its pointer.
	*/
	ParticleSystemID createAttachedParticleSystemID( const ParticleSystemTemplate *sysTemplate,
																				Object* attachTo,
																				Bool createSlaves = TRUE );

	/// find a particle system given a unique system identifier
	ParticleSystem *findParticleSystem( ParticleSystemID id );

	/// destroy the particle system with the given id (if it still exists)
	void destroyParticleSystemByID(ParticleSystemID id);

	/// return iterators to the particle system template
	TemplateMap::iterator beginParticleSystemTemplate() { return m_templateMap.begin(); }
	TemplateMap::iterator endParticleSystemTemplate() { return m_templateMap.end(); }
	TemplateMap::const_iterator beginParticleSystemTemplate() const { return m_templateMap.begin(); }
	TemplateMap::const_iterator endParticleSystemTemplate() const { return m_templateMap.end(); }

	/// destroy attached systems to object
	void destroyAttachedSystems( Object *obj );

	void setLocalPlayerIndex(Int index)	{m_localPlayerIndex=index;}
	void addParticle( Particle *particleToAdd, ParticlePriorityType priority );
	void removeParticle( Particle *particleToRemove );
	Int removeOldestParticles( UnsignedInt count, ParticlePriorityType priorityCap );
	UnsignedInt getParticleCount() const { return m_particleCount; }

	UnsignedInt getFieldParticleCount()     const { return m_fieldParticleCount; }

	UnsignedInt getParticleSystemCount() const { return m_particleSystemCount; }

	// @todo const this jkmcd
	ParticleSystemList &getAllParticleSystems() { return m_allParticleSystemList; }

	// GeneralsX: The systems a draw pass can take particles from: every system in
	// m_allParticleSystemList that is not drawable-based and held a particle when the list was last built, in list
	// order. The draw pass walked every live system each rendered frame, and most hold no particle at that moment, so
	// the list-node and system loads of those empty systems were most of W3DParticleSystemManager::doParticles on the
	// Mini. Particles only appear and systems only go away on the 30 Hz particle update (or a load), so between two
	// updates this list is reused. It is rebuilt when marked dirty: when a system is removed (it may be in the list)
	// and when a system gains its first particle (it may be missing). So it always holds every system that has a
	// particle, and never a deleted one. A listed system that has since emptied is walked and skipped as before.
	const std::vector<ParticleSystem *> &getRenderableSystems();
	void markRenderableSystemsDirty() { m_renderableSystemsDirty = TRUE; }

	virtual void doParticles(RenderInfoClass &rinfo) = 0;
	virtual void queueParticleRender() = 0;

	virtual void preloadAssets( TimeOfDay timeOfDay );

	// these are only for use by particle systems to link and unlink themselves
	void friend_addParticleSystem( ParticleSystem *particleSystemToAdd );
	void friend_removeParticleSystem( ParticleSystem *particleSystemToRemove );

	// GeneralsX: render-split step 6: systems created inside the tick window wait here, private to
	// the simulation side, until the window's replay publishes them in creation order (GXRenderSplit.h). Only particle
	// systems call these.
	void gxStage( ParticleSystem *sys );
	Bool gxUnstage( ParticleSystem *sys );	///< a staged system is being deleted (a reset): FALSE if it was not staged
	UnsignedInt gxEpoch() const { return m_gxEpoch; }	///< bumped by reset(): operations queued before it are dropped

protected:

	// snapshot methods
	virtual void crc( Xfer *xfer ) override;
	virtual void xfer( Xfer *xfer ) override;
	virtual void loadPostProcess() override;

	Particle *m_allParticlesHead[ NUM_PARTICLE_PRIORITIES ];
	Particle *m_allParticlesTail[ NUM_PARTICLE_PRIORITIES ];

	ParticleSystemID m_uniqueSystemID;					///< unique system ID to assign to each system created

	ParticleSystemList m_allParticleSystemList;

	UnsignedInt m_particleCount;
	UnsignedInt m_fieldParticleCount; ///< this does not need to be xfered, since it is evaluated every frame
	UnsignedInt m_particleSystemCount;
	Int m_onScreenParticleCount;                ///< number of particles displayed on screen per frame
	UnsignedInt m_lastLogicFrameUpdate;
	Int m_localPlayerIndex;	///<used to tell particle systems which particles can be skipped due to player shroud status

private:
	TemplateMap m_templateMap;		///< a hash map of all particle system templates
	std::vector< std::pair<ParticleSystemTemplate*, ParticleSystemTemplate*> > m_overrideBackups;	///< GeneralsX: (live, pristine copy) per template a map.ini overwrote
	std::vector<ParticleSystemTemplate*> m_overrideAdded;		///< GeneralsX: templates a map.ini created (still in the map)
	std::vector<ParticleSystemTemplate*> m_overrideRetired;	///< GeneralsX: created templates undoOverrideLoads() took out; freed only in the destructor
	ParticleSystemIDMap m_systemMap; ///< a hash map of all particle systems
	std::vector<ParticleSystem *> m_renderableSystems;	///< see getRenderableSystems
	Bool m_renderableSystemsDirty;

	// GeneralsX: render-split step 6 (see gxStage)
	void gxPublish( ParticleSystemID id, UnsignedInt epoch );
	void gxDestroyAttached( ObjectID id, unsigned long skipPublishedBy );
	ParticleSystemIDMap m_gxStaged;	///< created inside the tick window, not published yet (by ID: O(1) publish and lookup)
	UnsignedInt m_gxEpoch;
};

// TheSuperHackers @feature bobtista 31/01/2026
// ParticleSystemManager that does nothing. Used for Headless Mode.
// Does not load particle system templates and does not create particle systems.
class ParticleSystemManagerDummy : public ParticleSystemManager
{
public:
	// GeneralsX: The retail-compatible arm in BOTH modes. Upstream's
	// RETAIL_COMPATIBLE_CRC=0 arm skipped init() here, so a headless peer loaded no particle templates while every
	// rendering peer did: weapon/object INI then resolved each particle reference to nullptr on the headless side only
	// (a DEBUG_ASSERTCRASH per reference in debug builds, INI::parseParticleSystemTemplate), and a headless host - the
	// standing lobby host is one - would hold different template pointers from its players. Loading them, as every
	// shipped GeneralsX build has done, keeps both kinds of peer alike; systems are still never created here.
	// The creation of particle systems needs to be handled explicitly,
	// because they're not destroyed in the update function anymore.
	virtual ParticleSystem* createParticleSystem(const ParticleSystemTemplate* sysTemplate, Bool createSlaves = TRUE) override { return nullptr; }

	// Must not overload init to keep loading the particle system templates,
	// which are unfortunately needed to preserve the correct logic crc.
	// GeneralsX @bugfix fbraz 04/05/2026 Prevent headless replay from entering full particle update path.
	virtual void update() override {}

	virtual Bool isXferEnabled() const override { return FALSE; }

	virtual Int getOnScreenParticleCount() override { return 0; }
	virtual void doParticles(RenderInfoClass &rinfo) override {}
	virtual void queueParticleRender() override {}

protected:
	virtual void crc( Xfer *xfer ) override {}
	virtual void xfer( Xfer *xfer ) override {}
	virtual void loadPostProcess() override {}
};

/// The particle system manager singleton
extern ParticleSystemManager *TheParticleSystemManager;

class DebugDisplayInterface;
extern void ParticleSystemDebugDisplay( DebugDisplayInterface *dd, void *, FILE *fp = nullptr );
