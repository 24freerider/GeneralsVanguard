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

// FILE: W3DScene.h ///////////////////////////////////////////////////////////
//
// Scene manger for display using W3DDispaly.  A scene manager can customize
// the rendering process, culling, material passes ...
//
// Author: Colin Day, April 2001
//
///////////////////////////////////////////////////////////////////////////////

#pragma once

// SYSTEM INCLUDES ////////////////////////////////////////////////////////////

// USER INCLUDES //////////////////////////////////////////////////////////////
#include "WW3D2/scene.h"
#include "WW3D2/rinfo.h"
#include "WW3D2/coltest.h"
#include "WW3D2/lightenvironment.h"
#include <vector>

///////////////////////////////////////////////////////////////////////////////
// PROTOTYPES /////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
class W3DDynamicLight;
class LightClass;
class Drawable;
struct DrawableInfo;
enum CustomScenePassModes CPP_11(: Int);
class MaterialPassClass;
class W3DShroudMaterialPassClass;
class W3DMaskMaterialPassClass;
//-----------------------------------------------------------------------------
// RTS3DScene
//-----------------------------------------------------------------------------
/** Scene management for 3D RTS game */
//-----------------------------------------------------------------------------
class RTS3DScene : public SimpleSceneClass, public SubsystemInterface
{

public:

	RTS3DScene();  ///< RTSScene constructor
	virtual ~RTS3DScene() override;  ///< RTSScene destructor

	/// ray picking against objects in scene
	Bool castRay(RayCollisionTestClass & raytest, Bool testAll, Int collisionType);

	/// customizable renderer for the RTS3DScene
	virtual void	Customized_Render( RenderInfoClass &rinfo ) override;
	virtual void	Visibility_Check(CameraClass * camera) override;
	virtual void  Render(RenderInfoClass & rinfo) override;

	void setCustomPassMode (CustomScenePassModes mode) {m_customPassMode = mode;}
	CustomScenePassModes getCustomPassMode ()	{return m_customPassMode;}

	void Flush(RenderInfoClass & rinfo);	//draw queued up models.
	/// Drawing control method
	void drawTerrainOnly(Bool draw) {m_drawTerrainOnly = draw;};

	/// Drawing control method
	void renderSpecificDrawables(RenderInfoClass &rinfo, Int numDrawables, Drawable **theDrawables) ;

	/// Lighting methods
	void addDynamicLight(W3DDynamicLight * obj);
	void removeDynamicLight(W3DDynamicLight * obj);
	RefRenderObjListClass *getDynamicLights() {return &m_dynamicLightList;};
	W3DDynamicLight *getADynamicLight();
	void setGlobalLight(LightClass *pLight,Int lightIndex=0);
	LightEnvironmentClass &getDefaultLightEnv() {return m_defaultLightEnv;}
	// GeneralsX: Replaces createLightsIterator()/destroyLightsIterator(): callers
	// build a RefRenderObjListIterator on the stack over this list.
	// Upstream reference: Mauller, PR #2646
	// https://github.com/TheSuperHackers/GeneralsGameCode/pull/2646
	RefRenderObjListClass* getLightList() { return &LightList; }

	virtual void init() override {}
	virtual void update() override {}
	virtual void draw() override;
	virtual void reset() override {}
	void doRender(CameraClass * cam);

protected:
	void renderOneObject(RenderInfoClass &rinfo, RenderObjClass *robj, Int localPlayerIndex);
	// GeneralsX: R-CPU 1f: the objects flushOccludedObjectsIntoStencil renders, collected on
	// the GXParallel workers first and replayed here in order (W3DScene.cpp, GX_COLLECTPAR).
	void gxCollectRun(RenderInfoClass &rinfo, Int localPlayerIndex);
	void gxRenderCollected(RenderInfoClass &rinfo, RenderObjClass *robj, Int localPlayerIndex);
public:
	// GeneralsX: R-CPU 1f parallel object collection: renderOneObject's two halves.
	// prepareOneObject (main thread, in render order) reads the drawable and asks the object's shroud status - a query
	// that writes simulation caches - and returns FALSE where renderOneObject returned before lighting anything;
	// renderPreparedObject lights and renders from what it captured, never touching the drawable, so it can run on a
	// collection worker (onWorker: the tree walk records instead of linking into shared lists; W3DScene.cpp).
	struct GxObjPrep
	{
		Drawable *draw;
		DrawableInfo *drawInfo;
		const Vector3 *tintColor;
		const Vector3 *selectionColor;
		Real heatOpacity;		///< getSecondMaterialPassOpacity
		Int stealthLook;
		Int ss;					///< ObjectShroudStatus
		Bool drawableHidden;
		Bool image3d;
		Bool infantry;
		Bool dynamicLights;
		// Set by a collection batch only (gxCollectRun): the root's bounding sphere, computed on the main thread in its
		// serial place (HLodClass::Get_Bounding_Sphere re-evaluates a bounding-box helper bone through the motion on every
		// call, and a compressed motion's decode cache is shared), and "LightList was empty right after this object's own
		// shroud query" - what the serial walk would have lit it with.
		Bool sphValid;
		Bool noSceneLights;
		SphereClass sph;
	};
	Bool prepareOneObject(RenderObjClass *robj, Int localPlayerIndex, GxObjPrep &p);
	void renderPreparedObject(RenderInfoClass &rinfo, RenderObjClass *robj, const GxObjPrep &p, Bool onWorker);
protected:
	void updateFixedLightEnvironments(RenderInfoClass & rinfo);
	void flushTranslucentObjects(RenderInfoClass & rinfo);
	void flushOccludedObjects(RenderInfoClass & rinfo);
	void flagOccludedObjects(CameraClass * camera);
	void flushOccludedObjectsIntoStencil(RenderInfoClass & rinfo);
	void updatePlayerColorPasses();

protected:
	RefRenderObjListClass	m_dynamicLightList;
	Bool									m_drawTerrainOnly;
	LightClass						*m_globalLight[LightEnvironmentClass::MAX_LIGHTS];				///< The global directional light (sun, moon) Applies to objects.
	LightClass						*m_scratchLight; ///< a workspace for copying global lights and modifying // MLorenzen
	Vector3 m_infantryAmbient;	///<scene ambient modified to make infantry easier to see
	LightClass						*m_infantryLight[LightEnvironmentClass::MAX_LIGHTS];	///< The global direction light modified to make infantry easier to see.
	Real									m_gxInfantryLightScale;	///< GeneralsX S3: GXInfantryLight / GX_INFANTRY_LIGHT; > 0 replaces InfantryLight*Scale, 0 = retail
	Int m_numGlobalLights;			///<number of global lights
	LightEnvironmentClass	m_defaultLightEnv;		///<default light environment applied to objects without custom/dynamic lighting.
	Vector3								m_defaultLightEnvAmbient;	///< the scene ambient m_defaultLightEnv was built from
	Bool									m_defaultLightEnvValid;		///< TRUE only while the default pass that built m_defaultLightEnv renders
	std::vector<W3DDynamicLight *>	m_enabledDynamicLights;	///< the enabled lights of m_dynamicLightList, in order; see Customized_Render
	Bool									m_enabledDynamicLightsValid;	///< TRUE from Customized_Render's frame updates to the end of Flush
	LightEnvironmentClass	m_foggedLightEnv;		///<default light environment applied to objects without custom/dynamic lighting.

	W3DShroudMaterialPassClass	*m_shroudMaterialPass;	///< Custom render pass which applies shrouds to objects
	W3DMaskMaterialPassClass *m_maskMaterialPass;			///< Custom render pass applied to entire scene used to mask out pixels.
	MaterialPassClass *m_heatVisionMaterialPass;			///< Custom render passed applied on top of objects with heatvision effect.
	MaterialPassClass *m_heatVisionOnlyPass;					///< Custom render pass applied in place of regular pass on objects with heat vision effect.
	MaterialPassClass *m_frenzyMaterialPass;					///< Custom render pass applied in place of regular pass on objects with FRENZY effect.
	///Custom rendering passes for each possible player color on the map
	MaterialPassClass *m_occludedMaterialPass[MAX_PLAYER_COUNT];
	CustomScenePassModes m_customPassMode;					///< flag used to force a non-standard rendering of scene.
	Int m_translucentObjectsCount;	///< number of translucent objects to render this frame.
	RenderObjClass **m_translucentObjectsBuffer;	///< queue of current frame's translucent objects.
	Int m_occludedObjectsCount;	///<number of objects in current frame that need special rendering because occluded.
	RenderObjClass **m_potentialOccluders;	///<objects which may block other objects from being visible
	RenderObjClass **m_potentialOccludees;	///<objects which may be blocked from visibility by other objects.
	RenderObjClass **m_nonOccludersOrOccludees;	///<objects which are neither bockers or blockees (small rocks, shrubs, etc.).
	Int m_numPotentialOccluders;
	Int m_numPotentialOccludees;
	Int m_numNonOccluderOrOccludee;

	CameraClass *m_camera;
};

//-----------------------------------------------------------------------------
// RTS2DScene
//-----------------------------------------------------------------------------
/** Scene management for 2D overlay on top of 3D scene */
//-----------------------------------------------------------------------------
class RTS2DScene : public SimpleSceneClass, public SubsystemInterface
{
public:

	RTS2DScene();
	virtual ~RTS2DScene() override;

	/// customizable renderer for the RTS2DScene
	virtual void Customized_Render( RenderInfoClass &rinfo ) override;
	virtual void init() override {}
	virtual void update() override {}
	virtual void draw() override;
	virtual void reset() override {}
	void doRender(CameraClass * cam);

protected:

	RenderObjClass *m_status;
	CameraClass *m_camera;
};

//-----------------------------------------------------------------------------
// RTS3DInterfaceScene
//-----------------------------------------------------------------------------
/** Scene management for 3D interface overlay on top of 3D scene */
//-----------------------------------------------------------------------------
class RTS3DInterfaceScene : public SimpleSceneClass
{
public:

	RTS3DInterfaceScene();
	virtual ~RTS3DInterfaceScene() override;

	/// customizable renderer for the RTS3DInterfaceScene
	virtual void Customized_Render( RenderInfoClass &rinfo ) override;
};

// GeneralsX: [GXDRAWCHECK] (W3DScene.cpp): a new match, a loaded save or the menu is
// coming - the detector starts its next match clean. Called from W3DDisplay::reset (GameClient::reset).
void gxDrawCheckReset();
