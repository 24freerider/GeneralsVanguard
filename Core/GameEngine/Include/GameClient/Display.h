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

// FILE: Display.h ////////////////////////////////////////////////////////////
// The graphics display singleton
// Author: Michael S. Booth, March 2001

#pragma once

#include "Common/SubsystemInterface.h"
#include "GameClient/Color.h"
#include "GameClient/GameFont.h"
#include "GameClient/GXLogicPhase.h"
#include "GameClient/View.h"

enum ScreenshotFormat
{
	SCREENSHOT_JPEG,
	SCREENSHOT_PNG,

	SCREENSHOT_FORMAT_COUNT
};

constexpr const Int DEFAULT_JPEG_QUALITY = 80;

struct ShroudLevel
{
	Short m_currentShroud;		///< A Value of 1 means shrouded.  0 is not.  Negative is the count of people looking.
	Short m_activeShroudLevel;///< A Value of 0 means passive shroud.  Positive is the count of people shrouding.
};

class VideoBuffer;
class VideoStreamInterface;
class DebugDisplayInterface;
class Radar;
class Image;
class DisplayString;
enum StaticGameLODLevel CPP_11(: Int);
/**
 * The Display class implements the Display interface
 */
class Display : public SubsystemInterface
{

public:
	enum DrawImageMode
	{
		DRAW_IMAGE_SOLID,
		DRAW_IMAGE_GRAYSCALE,		//draw image without blending and ignoring alpha
		DRAW_IMAGE_ALPHA,		//alpha blend the image into frame buffer
		DRAW_IMAGE_ADDITIVE,	//additive blend the image into frame buffer
		DRAW_IMAGE_ALPHA_NEAREST	// GeneralsX: DRAW_IMAGE_ALPHA sampled with the point filter - pixel art magnified by a whole number,
														// every texel a crisp block. The game's W3DDisplay honours it; any other Display draws it as DRAW_IMAGE_ALPHA.
	};

	typedef void (DebugDisplayCallback)( DebugDisplayInterface *debugDisplay, void *userData, FILE *fp );

	Display();
	virtual ~Display() override;

	virtual void init() override { };																///< Initialize
	virtual void reset() override;																		///< Reset system
	virtual void update() override;																	///< Update system

	//---------------------------------------------------------------------------------------
	// Display attribute methods
	virtual void setWidth( UnsignedInt width );										///< Sets the width of the display
	virtual void setHeight( UnsignedInt height );									///< Sets the height of the display
	virtual UnsignedInt getWidth() { return m_width; }			///< Returns the width of the display
	virtual UnsignedInt getHeight() { return m_height; }		///< Returns the height of the display
	virtual void setBitDepth( UnsignedInt bitDepth ) { m_bitDepth = bitDepth; }
	virtual UnsignedInt getBitDepth() { return m_bitDepth; }
	virtual void setWindowed( Bool windowed ) { m_windowed = windowed; }  ///< set windowed/fullscreen flag
	virtual Bool getWindowed() { return m_windowed; }				///< return widowed/fullscreen flag
	virtual Bool getViewportRect( Int& x, Int& y, Int& width, Int& height ) const { return FALSE; }  ///< pillarbox/letterbox viewport in logical pixels
	virtual Bool getWindowSize( Int& width, Int& height, Int& pixelWidth, Int& pixelHeight ) const { return FALSE; }  ///< OS window in logical points and in pixels (they differ on HiDPI)
	virtual Bool setDisplayMode( UnsignedInt xres, UnsignedInt yres, UnsignedInt bitdepth, Bool windowed );	///<sets screen resolution/mode
	virtual Int getDisplayModeCount() {return 0;}	///<return number of display modes/resolutions supported by video card.
	virtual void getDisplayModeDescription(Int modeIndex, Int *xres, Int *yres, Int *bitDepth) {}	///<return description of mode
 	virtual void setGamma(Real gamma, Real bright, Real contrast, Bool calibrate) {};
	virtual Bool testMinSpecRequirements(Bool *videoPassed, Bool *cpuPassed, Bool *memPassed,StaticGameLODLevel *idealVideoLevel=nullptr, Real *cpuTime=nullptr) {*videoPassed=*cpuPassed=*memPassed=true; return true;}
	virtual void doSmartAssetPurgeAndPreload(const char* usageFileName) = 0;
#if defined(RTS_DEBUG)
	virtual void dumpAssetUsage(const char* mapname) = 0;
#endif

	//---------------------------------------------------------------------------------------
	// View management
	virtual void attachView( View *view );												///< Attach the given view to the world
	virtual View *getFirstView() { return m_viewList; }				///< Return the first view of the world
	virtual View *getNextView( View *view )
	{
		if( view )
			return view->getNextView();
		return nullptr;
	}

	virtual void drawViews();																///< Render all views of the world
	static UnsignedInt getDrawViewsCount();									///< GeneralsX: drawViews() calls since start (probe for scene-gated screens)
	virtual void updateViews ();															///< Updates state of world views
	virtual void stepViews(); ///< Update views for every fixed time step

	virtual VideoBuffer*	createVideoBuffer() = 0;							///< Create a video buffer that can be used for this display

	//---------------------------------------------------------------------------------------
	// Drawing management
	virtual void setClipRegion( IRegion2D *region ) = 0;	///< Set clip rectangle for 2D draw operations.
	virtual	Bool isClippingEnabled() = 0;
	virtual	void enableClipping( Bool onoff ) = 0;

	// TheSuperHackers @performance Batching 2D draw operations to reduce state changes and draw call overhead.
	virtual void beginBatch(); 									///< start batching 2D draw operations.
	virtual void endBatch();   									///< stop batching and flush pending 2D draw operations.
	virtual void flush();      									///< flush pending 2D draw operations without ending the batch.
	virtual Bool isBatching() const { return m_isBatching; }	///< returns true if currently batching 2D draw operations.

	virtual void step() {}; ///< Do one fixed time step
	virtual void draw() override;																		///< Redraw the entire display
	virtual void setTimeOfDay( TimeOfDay tod ) = 0;								///< Set the time of day for this display
	virtual void createLightPulse( const Coord3D *pos, const RGBColor *color, Real innerRadius,Real attenuationWidth,
																 UnsignedInt increaseFrameTime, UnsignedInt decayFrameTime//, Bool donut = FALSE
																 ) = 0;

	/// draw a line on the display in pixel coordinates with the specified color
	virtual void drawLine( Int startX, Int startY, Int endX, Int endY,
												 Real lineWidth, UnsignedInt lineColor ) = 0;
	/// draw a line on the display in pixel coordinates with the specified 2 colors
	virtual void drawLine( Int startX, Int startY, Int endX, Int endY,
												 Real lineWidth, UnsignedInt lineColor1, UnsignedInt lineColor2 ) = 0;
	/// draw a rect border on the display in pixel coordinates with the specified color
	virtual void drawOpenRect( Int startX, Int startY, Int width, Int height,
														 Real lineWidth, UnsignedInt lineColor ) = 0;
	/// draw a filled rect on the display in pixel coords with the specified color
	virtual void drawFillRect( Int startX, Int startY, Int width, Int height,
														 UnsignedInt color ) = 0;

	/// Draw a percentage of a rectangle, much like a clock
	virtual void drawRectClock(Int startX, Int startY, Int width, Int height, Int percent, UnsignedInt color) = 0;
	virtual void drawRemainingRectClock(Int startX, Int startY, Int width, Int height, Int percent, UnsignedInt color) = 0;

	/// draw an image fit within the screen coordinates
	virtual void drawImage( const Image *image, Int startX, Int startY,
													Int endX, Int endY, Color color = 0xFFFFFFFF, DrawImageMode mode=DRAW_IMAGE_ALPHA) = 0;

	/// draw a video buffer fit within the screen coordinates
	virtual void drawScaledVideoBuffer( VideoBuffer *buffer, VideoStreamInterface *stream ) = 0;
	virtual void drawVideoBuffer( VideoBuffer *buffer, Int startX, Int startY,
													Int endX, Int endY ) = 0;

	/// FullScreen video playback
	virtual void playMovie( AsciiString movieName );
	virtual void stopMovie();
	virtual Bool isMoviePlaying();

	/// Register debug display callback
	virtual void setDebugDisplayCallback( DebugDisplayCallback *callback, void *userData = nullptr  );
	virtual DebugDisplayCallback *getDebugDisplayCallback();

	virtual void setShroudLevel(Int x, Int y, CellShroudStatus setting ) = 0;	  ///< set shroud
	virtual void clearShroud() = 0;														///< empty the entire shroud
	virtual void setBorderShroudLevel(UnsignedByte level) = 0;	///<color that will appear in unused border terrain.

#if defined(RTS_DEBUG)
	virtual void dumpModelAssets(const char *path) = 0;	///< dump all used models/textures to a file.
#endif
	virtual void preloadModelAssets( AsciiString model ) = 0;	///< preload model asset
	virtual void preloadTextureAssets( AsciiString texture ) = 0;	///< preload texture asset
	// GeneralsX: load an image's texture the way drawImage asks for it, so a later first draw finds it cached
	// (the first-frame warm-up in ControlBar.cpp).
	virtual void gxWarmImageTexture( const Image *image ) {}
	// GeneralsX: A2: compile every graphics pipeline the renderer has recorded, now. The first
	// call starts it; every call returns how many compiles are still pending (0 = nothing to wait for, or no
	// warm-up on this renderer). LoadScreen::update waits on it at 100%.
	virtual UnsignedInt warmPipelines() { return 0; }

	virtual void takeScreenShot(ScreenshotFormat format, Int jpegQuality = DEFAULT_JPEG_QUALITY) = 0;			///< saves screenshot in specified format
	virtual void toggleMovieCapture() = 0;							///< starts saving frames to an avi or frame sequence
	virtual void toggleLetterBox() = 0;										///< enabled letter-boxed display
	virtual void enableLetterBox(Bool enable) = 0;						///< forces letter-boxed display on/off
	virtual Bool isLetterBoxFading() { return FALSE; }	///< returns true while letterbox fades in/out
	virtual Bool isLetterBoxed() { return FALSE; }	//WST 10/2/2002. Added query interface

	virtual void setCinematicText( AsciiString string ) { m_cinematicText = string; }
	virtual void setCinematicFont( GameFont *font ) { m_cinematicFont = font; }
	// The caption is a WALL-CLOCK deadline (it was decremented per RENDERED frame; scripts specify a frame count).
	// A logic-frame stamp is wrong HERE: in scripted cinematics the logic frame does not advance while time is
	// frozen and W3DDisplay::draw spins its camera loop in one iteration, so the caption would never expire.
	// The setter keeps its frames-shaped signature (ScriptActions is digested) and converts once, here.
	virtual void setCinematicTextFrames( Int frames );

	virtual Real getAverageFPS() = 0;	///< returns the average FPS.
	virtual Real getCurrentFPS() = 0;	///< returns the current FPS.
	virtual Int getLastFrameDrawCalls() = 0;  ///< returns the number of draw calls issued in the previous frame

	// GeneralsX: The render interpolation phase (GXLogicPhase.h): 0 = the previous logic
	// frame, 1 = the current one. Exactly 1.0f whenever every draw gets a tick, on a headless peer (never updated) and
	// under GX_INTERP=0, so those draw what they always drew. Render-only: nothing that feeds the simulation reads it.
	Real getLogicPhase() const { return m_logicPhase.value(); }
	// TRUE while the phase is not pinned to 1, so the coming draws may blend, even when this one's alpha reached exactly 1
	// (a draw just before a late tick). FALSE on a headless peer, under GX_INTERP=0 and whenever every draw gets a tick.
	Bool isInterpolationActive() const { return m_logicPhase.interpolating(); }
	void updateLogicPhase();	///< once per GameClient::update, before anything is drawn
	void noteLogicTick( UnsignedInt frame );	///< GameClient::setFrame, at the start of every logic update
	// TRUE from updateLogicPhase() until the next logic update starts: the client is drawing. A drawable's interpolation
	// snapshot may only be refreshed then, never from a query made in the middle of a logic update.
	Bool isRenderPhase() const { return m_renderPhase; }
	// GeneralsX: TRUE while the window is minimised or (iOS) the app is in the background; set by W3DDisplay::draw. The
	// Tab boards then show this PC at 0 fps (getBoardFps).
	Bool isDrawSuspended() const { return m_drawSuspended; }
	// GeneralsX: This PC's FPS cell on the Tab boards - its own row, and every other player's row for it (sent with the
	// run-ahead metrics, ConnectionManager): ONE number for this PC wherever it is shown. Frames DRAWN per second
	// (getDrawnFps), the readout's own figure while it runs (two samples of a moving average a second apart read as two
	// answers - 120 beside 104 on the Mini), and 0 while nothing is drawn (isDrawSuspended).
	Int getBoardFps();
	// The average counts every main-loop iteration (it feeds the network rate negotiation, where a tick catch-up pass is
	// real capacity), so the share that skipped its draw for catch-up comes off here (FramePacer::getCatchUpPassFraction).
	Int getDrawnFps();
	void noteReadoutFps( Int fps );	///< the fps readout (InGameUI, the Network Stats panel's Perf row), while it shows one

protected:
	virtual void onBeginBatch() { }
	virtual void onEndBatch() { }
	virtual void onFlush() { }

	virtual void deleteViews();   ///< delete all views
	UnsignedInt m_width, m_height;			///< Dimensions of the display
	UnsignedInt m_bitDepth;							///< bit depth of the display
	Bool m_windowed;										///< TRUE when windowed, FALSE when fullscreen
	Bool m_isBatching;
	View *m_viewList;										///< All of the views into the world

	// Cinematic text data
	AsciiString m_cinematicText;        ///< string of the cinematic text that should be displayed
	GameFont *m_cinematicFont;           ///< font for cinematic text
	UnsignedInt m_cinematicTextDeadline; ///< timeGetTime() after which the cinematic text stops showing

	// Video playback data
	VideoBuffer						*m_videoBuffer;						///< Video playback buffer
	VideoStreamInterface	*m_videoStream;						///< Video stream;
	AsciiString						 m_currentlyPlayingMovie;	///< The currently playing video. Used to notify TheScriptEngine of completed videos.

	// Debug display data
	DebugDisplayInterface *m_debugDisplay;					///< Actual debug display
	DebugDisplayCallback	*m_debugDisplayCallback;	///< Code to update the debug display
	void									*m_debugDisplayUserData;	///< Data for debug display update handler
	Real	m_letterBoxFadeLevel;	///<tracks the current alpha level for fading letter-boxed mode in/out.
	Bool	m_letterBoxEnabled;		///<current state of letterbox
	UnsignedInt	m_letterBoxFadeStartTime;		///< time of letterbox fade start

	GXLogicPhase m_logicPhase;
	Bool m_renderPhase;
	Bool m_drawSuspended;
	Int m_readoutFps;					///< -1 = the readout has published nothing
	UnsignedInt m_readoutFpsMs;
};

// the singleton
extern Display *TheDisplay;

extern void StatDebugDisplay( DebugDisplayInterface *dd, void *, FILE *fp = nullptr );

//Necessary for display resolution confirmation dialog box
//Holds the previous and current display settings
typedef struct _DisplaySettings
{
	Int xRes;  //Resolution width
	Int yRes;  //Resolution height
	Int bitDepth; //Color Depth
	Bool windowed; //Window mode TRUE: we're windowed, FALSE: we're not windowed
} DisplaySettings;
