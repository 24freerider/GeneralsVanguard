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


// WorldHeightMap.h
// Class to encapsulate height map.
// Author: John Ahlquist, April 2001

#pragma once

#include "Lib/BaseType.h"
#include "WWLib/refcount.h"
#include "WWMath/vector3.h"
#include "W3DDevice/GameClient/TileData.h"
#include "Common/MapObject.h"

#include "Common/STLTypedefs.h"
typedef std::vector<ICoord2D> VecICoord2D;


/** MapObject class
Not ref counted.  Do not store pointers to this class.  */

#define VERTEX_BUFFER_TILE_LENGTH 32 //tiles of side length 32 (grid of 33x33 vertices).
#define VERTS_IN_BLOCK_ROW (VERTEX_BUFFER_TILE_LENGTH + 1)
#define HEIGHTMAP_VERTEX_NUM (VERTEX_BUFFER_TILE_LENGTH * 2 * VERTEX_BUFFER_TILE_LENGTH * 2)
#define HEIGHTMAP_POLYGON_NUM (VERTEX_BUFFER_TILE_LENGTH * VERTEX_BUFFER_TILE_LENGTH * 2)

#define K_MIN_HEIGHT  0
#define K_MAX_HEIGHT  255

// GeneralsX @feature ZeroHourEarth 13/11/2026 Terrain heights are no longer bytes.
//
// A height sample used to be an UnsignedByte: 256 steps of MAP_HEIGHT_SCALE (0.625 world units), so no map could
// have more than 159 units of relief - about 40 m at the 1:1 scale real-world maps use - and every slope was a
// staircase of 0.625-unit steps. A sample is now a float in the SAME unit (world z = sample * MAP_HEIGHT_SCALE),
// so every existing use of "getHeight() * MAP_HEIGHT_SCALE" means what it always meant, a byte map loads to the
// very same heights, and nothing bounds the relief or quantizes it any more. K_MIN_HEIGHT / K_MAX_HEIGHT remain
// the range of a BYTE map (the editor's sliders); they are not limits of the terrain.
//
// HeightMapData version 5 has two layouts (see WorldHeightMap::readHeightSamples), told apart by the Int that
// follows the boundaries: GeneralsX's own (0.9.74+) puts a height scale multiplier k (1..MAP_HEIGHT_SCALE_K_MAX)
// there and keeps byte samples; Zero Hour Earth's puts dataSize there (always far more than any k) and follows it
// with a format, a scale and an offset and 16-bit or float samples. Either is read into floats in units of
// MAP_HEIGHT_SCALE, k folded in, so after loading every map has k = 1. Versions 1 to 4 are bytes, as before.
typedef Real HeightSample;
#ifndef K_HEIGHT_MAP_VERSION_5
#define K_HEIGHT_MAP_VERSION_5 5		// GeneralsX's k, or Zero Hour Earth's 16-bit or float samples
#endif
#define K_HEIGHT_FORMAT_U16 1				// world z = zOffset + sample * zScale
#define K_HEIGHT_FORMAT_F32 2				// world z = sample
/// No terrain is higher than this (in samples). For "start a minimum search above everything".
#define K_HEIGHT_SAMPLE_CEILING 1.0e9f

#define NUM_SOURCE_TILES 1024
#define NUM_BLEND_TILES 16192
#define NUM_CLIFF_INFO 32384
#define FLAG_VAL 0x7ADA0000

// For backwards compatiblity.
#define TEX_PATH_LEN 256


/// Struct in memory.
typedef struct {
	Int globalTextureClass;
	Int firstTile;
	Int numTiles;
	Int width;
	Int isBlendEdgeTile; ///< True if the texture contains blend edges.
	AsciiString name;
	ICoord2D positionInTexture;
} TXTextureClass;

typedef enum {POS_X, POS_Y, NEG_X, NEG_Y} TVDirection;
/// Struct in memory.
typedef struct {
	Real	u0, v0;	 // Upper left uv
	Real	u1, v1;	 // Lower left uv
	Real	u2, v2;	 // Lower right uv
	Real	u3, v3;	 // Upper right uv
	Bool  flip;
	Bool	mutant;  // Mutant mapping needed to get this to fit.
	Short tileIndex; // Tile texture.
} TCliffInfo;

#define NUM_TEXTURE_CLASSES 256

class TerrainType;


class TextureClass;
class ChunkInputStream;
class InputStream;
class OutputStream;
class DataChunkInput;
struct DataChunkInfo;
class TerrainTextureClass;
class AlphaTerrainTextureClass;
class AlphaEdgeTextureClass;

#define NUM_ALPHA_TILES 12

class WorldHeightMap : public RefCountClass,
                       public WorldHeightMapInterfaceClass
{
	friend class TerrainTextureClass;
	friend class AlphaTerrainTextureClass;
	friend class AlphaEdgeTextureClass;

#define NO_EVAL_TILING_MODES

public:

	struct DrawArea
	{
		Int originX;
		Int originY;
		Int sizeX;
		Int sizeY;
	};

#ifdef EVAL_TILING_MODES
	enum {TILE_4x4, TILE_6x6, TILE_8x8} m_tileMode;
#endif
	enum {
		NORMAL_DRAW_WIDTH = 1 + 4*VERTEX_BUFFER_TILE_LENGTH,
		NORMAL_DRAW_HEIGHT = 1 + 4*VERTEX_BUFFER_TILE_LENGTH,
		LOW_ANGLE_DRAW_WIDTH = 1 + (NORMAL_DRAW_WIDTH-1) * 2,
		LOW_ANGLE_DRAW_HEIGHT = 1 + (NORMAL_DRAW_HEIGHT-1) * 2,
	};

protected:
	Int m_width;				///< Height map width.
	Int m_height;				///< Height map height (y size of array).
	Int m_borderSize;		///< Non-playable border area.
	VecICoord2D m_boundaries;	///< the in-game boundaries
	Int m_dataSize;			///< size of m_data.
	HeightSample *m_data;	///< array of z(height) values in the height map, in units of MAP_HEIGHT_SCALE.
	HeightSample m_minSample = 0.0f;	///< no sample of m_data is below this
	HeightSample m_maxSample = 0.0f;	///< no sample of m_data is above this
	/// GeneralsX's height scale multiplier k and MAP_HEIGHT_SCALE * k. GeneralsX @feature ZeroHourEarth: the float
	/// samples hold k already (readHeightSamples folds it in), so once a map is read these are always 1 and
	/// MAP_HEIGHT_SCALE, and every "getHeight() * getHeightScale()" is the world z.
	Int m_heightScaleK;
	Real m_heightScale;

  UnsignedByte *m_seismicUpdateFlag;  ///< array of bits to prevent ovelapping physics-update regions from doubling effects on shared cells
  UnsignedInt   m_seismicUpdateWidth; ///< width of the array holding SeismicUpdateFlags
  Real         *m_seismicZVelocities; ///< how fast is the dirt rising/falling at this location

  UnsignedByte *m_cellFlipState;	///< array of bits to indicate the flip state of each cell.
	Int m_flipStateWidth;			///< with of the array holding cellFlipState
	UnsignedByte *m_cellCliffState;	///< array of bits to indicate the cliff state of each cell.


	/// Texture indices.
	Short  *m_tileNdxes;  ///< matches m_Data, indexes into m_SourceTiles.
	Short  *m_blendTileNdxes;  ///< matches m_Data, indexes into m_blendedTiles.  0 means no blend info.
	Short  *m_cliffInfoNdxes;  ///< matches m_Data, indexes into m_cliffInfo.	 0 means no cliff info.
	Short  *m_extraBlendTileNdxes;  ///< matches m_Data, indexes into m_extraBlendedTiles.  0 means no blend info.


	Int m_numBitmapTiles;	// Number of tiles initialized from bitmaps in m_SourceTiles.
	Int m_numEdgeTiles;	// Number of tiles initialized from bitmaps in m_SourceTiles.
	Int m_numBlendedTiles;	// Number of blended tiles created from bitmap tiles.

	TileData			*m_sourceTiles[NUM_SOURCE_TILES];	///< Tiles for m_textureClasses
	TileData			*m_edgeTiles[NUM_SOURCE_TILES];	///< Tiles for m_textureClasses

	TBlendTileInfo	m_blendedTiles[NUM_BLEND_TILES];
	TBlendTileInfo	m_extraBlendedTiles[NUM_BLEND_TILES];

	TCliffInfo	m_cliffInfo[NUM_CLIFF_INFO];
	Int m_numCliffInfo; ///< Number of cliffInfo's used in m_cliffInfo.

	// Texture classes.  There is one texture class for each bitmap read in.
	// A class may have more than one tile.  For example, if the grass bitmap is
	// 128x128, it creates 4 64x64 tiles, so the grass texture class will have 4 tiles.
	int m_numTextureClasses;
	TXTextureClass m_textureClasses[NUM_TEXTURE_CLASSES];

	// GeneralsX: getTerrainTypeAt's cache: the TerrainType each texture class's name resolves
	// to, filled on first use. A class's name is read once, when the map loads, so the answer can never change.
	TerrainType *m_terrainTypeOfClass[NUM_TEXTURE_CLASSES] = {};
	Bool m_terrainTypeOfClassSet[NUM_TEXTURE_CLASSES] = {};
	Int textureClassAt(Real x, Real y) const;	///< the texture class under (x, y), -1 for none

	// Edge Texture classes.  There is one texture class for each bitmap read in.
	// An edge class will normally have 4 tiles.
	int m_numEdgeTextureClasses;
	TXTextureClass m_edgeTextureClasses[NUM_TEXTURE_CLASSES];

	/** The actual texture used to render the 3d mesh.  Note that it is
	 basically m_SourceTiles laid out in rows, so by itself it is not useful.
	 Use GetUVData to get the mapping info for height cells to map into the
	 texture. */
	TerrainTextureClass *m_terrainTex;
	Int	m_terrainTexHeight; /// Height of m_terrainTex allocated.
	/** The texture that contains the alpha edge tiles that get blended on
			top of the base texture. getAlphaUVData does the mapping. */
	AlphaTerrainTextureClass *m_alphaTerrainTex;
	Int	m_alphaTexHeight; /// Height of m_alphaTerrainTex allocated.

	/** The texture that contains custom blend edge tiles. */
	AlphaEdgeTextureClass *m_alphaEdgeTex;
	Int	m_alphaEdgeHeight; /// Height of m_alphaEdgeTex allocated.

	/// Drawing info - re the part of the map that is being drawn.
	Int m_drawOriginX;
	Int m_drawOriginY;
	Int m_drawWidthX;
	Int m_drawHeightY;

	/// Tiles that hold the alpha channel info.
	static TileData *m_alphaTiles[NUM_ALPHA_TILES];


protected:
	TileData *getSourceTile(UnsignedInt ndx) { if (ndx<NUM_SOURCE_TILES) return(m_sourceTiles[ndx]); return(nullptr); };
	TileData *getEdgeTile(UnsignedInt ndx) { if (ndx<NUM_SOURCE_TILES) return(m_edgeTiles[ndx]); return(nullptr); };
	/// UV mapping data for a cell to map into the terrain texture.
	void getUVForNdx(Int ndx, float *minU, float *minV, float *maxU, float*maxV);
	Bool getUVForTileIndex(Int ndx, Short tileNdx, float U[4], float V[4]);
	Int getTextureClassFromNdx(Int tileNdx);
	void readTexClass(TXTextureClass *texClass, TileData **tileData);
	Int updateTileTexturePositions(Int *edgeHeight); ///< Places each tile in the texture.
	void initCliffFlagsFromHeights();
	void setCellCliffFlagFromHeights(Int xIndex, Int yIndex);

protected:	 // file reader callbacks.
	static Bool ParseHeightMapDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	Bool ParseHeightMapData(DataChunkInput &file, DataChunkInfo *info, void *userData);
	static Bool ParseSizeOnlyInChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	Bool ParseSizeOnly(DataChunkInput &file, DataChunkInfo *info, void *userData);
	static Bool ParseBlendTileDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	Bool ParseBlendTileData(DataChunkInput &file, DataChunkInfo *info, void *userData);
	static Bool ParseWorldDictDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	static Bool ParseObjectsDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	static Bool ParseObjectDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);
	Bool ParseObjectData(DataChunkInput &file, DataChunkInfo *info, void *userData, Bool readDict);
	static Bool ParseLightingDataChunk(DataChunkInput &file, DataChunkInfo *info, void *userData);

protected:
	WorldHeightMap();			///< Simple constructor for WorldHeightMapEdit class.
	void freeParsedData();		///< GeneralsX: the arrays and tiles a chunk parse allocates (the destructor, and a refused load)

public: // constructors/destructors
	WorldHeightMap(ChunkInputStream *pFile, Bool bHMapOnly=false);	// read from file.
	virtual ~WorldHeightMap() override;			// destroy.

public:  // Boundary info
	const VecICoord2D& getAllBoundaries() const { return m_boundaries; }

public:  // height map info.
	static Int getMinHeightValue() {return K_MIN_HEIGHT;}
	static Int getMaxHeightValue() {return K_MAX_HEIGHT;}

	HeightSample *getDataPtr() {return m_data;}
	Real getHeightScale() const {return m_heightScale;}	///< world units per sample: MAP_HEIGHT_SCALE once read (k folded in)
	Int getHeightScaleK() const {return m_heightScaleK;}	///< 1 once read (k folded into the samples)
	Int getDataSize() const {return m_dataSize;}	///< number of samples in getDataPtr()

	/// GeneralsX @feature ZeroHourEarth 13/11/2026 Bounds of the samples, for boxes around "all of the terrain"
	/// (ray casts, shadows) now that it is not 0..255. Conservative: a lowered or raised sample widens them at
	/// once, they only tighten again in recomputeSampleRange().
	HeightSample getMinSample() const {return m_minSample;}
	HeightSample getMaxSample() const {return m_maxSample;}
	void recomputeSampleRange();

	// GeneralsX @feature ZeroHourEarth 13/11/2026 THE STREAMING WINDOW (World Exploration, GXWorldStream.cpp).
	//
	// In an open world this height map is a window that slides over the planet: the map keeps its size, its
	// content scrolls as the player drives, and the strip that scrolled in is written from a chunk the world
	// server sent. All coordinates are array cells (border included); nothing here touches render resources -
	// the caller tells the terrain render object afterwards.
	//
	/// Index of the texture class named `name` in this map's palette (BlendTileData), or -1.
	Int streamFindTextureClass(const char *name) const;
	/// Slide the content: afterwards cell (x, y) holds what (x + dx, y + dy) held. Cells that scrolled in from
	/// outside repeat the nearest old edge until their chunk is written, so the ground never shows a hole.
	void streamScroll(Int dx, Int dy);
	/// Write world-space heights (z in world units, row by row from y0 up) into the w * h block at (x0, y0).
	void streamWriteHeights(Int x0, Int y0, Int w, Int h, const Real *worldZ);
	/// Texture the w * h block of cells at (x0, y0): cls[] indexes classToTexture[] (a streamFindTextureClass
	/// result per ground class; -1 = leave the cell as it is). No blends: one base tile per cell.
	void streamWriteGround(Int x0, Int y0, Int w, Int h, const UnsignedByte *cls, const Int *classToTexture, Int numClasses);
	/// Recompute the cliff flags of the cells in [x0, x1] x [y0, y1] from the heights (after writing them).
	void streamRecomputeCliffs(Int x0, Int y0, Int x1, Int y1);
	/// Soft edges between textures in [x0, x1] x [y0, y1], as World Builder's automatic blend makes them: a cell next
	/// to a texture of higher priority (priority[] per texture class of this map, -1 = never blends) gets that texture
	/// blended over it from that side or corner. Returns the number of cells blended.
	Int streamBlendGround(Int x0, Int y0, Int x1, Int y1, const Int *priority, Int numClasses);
	Int streamTextureClassOfCell(Int x, Int y) const;	///< the texture class of a cell's base tile, or -1
	/// GeneralsX @feature ZeroHourEarth 20/11/2026 The average colour of a texture class (its tiles mipped to one pixel),
	/// 0..1; FALSE when the class has no tiles. The horizon colours far land with it, so it matches the ground near by.
	Bool streamTextureClassColor(Int textureClass, Real rgb[3]);

	/// GeneralsX @feature ZeroHourEarth 13/11/2026 Reads the dataSize samples of a HeightMapData chunk of any version,
	/// from just after its dataSize field, into a new[] array. The caller has checked dataSize against the map size.
	/// heightScaleK: GeneralsX's k from the k layout of version 5 (1 otherwise), multiplied into every sample;
	/// zheLayout: the Zero Hour Earth layout of version 5 (format, scale, offset after dataSize).
	static HeightSample *readHeightSamples(DataChunkInput &file, DataChunkInfo *info, Int dataSize, Int heightScaleK, Bool zheLayout);
	/// GeneralsX @feature ZeroHourEarth Reads the header ints of a HeightMapData chunk that follow the boundaries:
	/// k (GeneralsX's version 5 layout only) and dataSize, telling the two version 5 layouts apart by the first Int.
	static void readHeightHeader(DataChunkInput &file, DataChunkInfo *info, Int &dataSize, Int &heightScaleK, Bool &zheLayout);


	Int getXExtent() const {return m_width;}	///<number of vertices in x
	Int getYExtent() const {return m_height;}	///<number of vertices in y

	Region2D getDrawRegion2D();

	Int getDrawOrgX() {return m_drawOriginX;}
	Int getDrawOrgY() {return m_drawOriginY;}

	Int getDrawWidth() {return m_drawWidthX;}
	Int getDrawHeight() {return m_drawHeightY;}
	void setDrawWidth(Int width) {DEBUG_ASSERTCRASH(width <= m_width, ("Draw width must not exceed map width")); m_drawWidthX = width;}
	void setDrawHeight(Int height) {DEBUG_ASSERTCRASH(height <= m_height, ("Draw height must not exceed map height")); m_drawHeightY = height;}
	virtual Int getBorderSize() override {return m_borderSize;}
  Int getBorderSizeInline() const { return m_borderSize; }
	/// Get height with the offset that HeightMapRenderObjClass uses built in.
	HeightSample getDisplayHeight(Int x, Int y) { return m_data[x+m_drawOriginX+m_width*(y+m_drawOriginY)];}

	/// Get height in normal coordinates.
	HeightSample getHeight(Int xIndex, Int yIndex)
	{
		Int ndx = (yIndex*m_width)+xIndex;
		if ((ndx>=0) && (ndx<m_dataSize) && m_data)
			return(m_data[ndx]);
		else
			return(0);
	};

	void getUVForBlend(Int edgeClass, Region2D *range);

	DrawArea createDrawArea(Int xOrg, Int yOrg);
	Bool setDrawArea(const DrawArea& drawArea);
	Bool setDrawOrg(Int xOrg, Int yOrg);

	static void freeListOfMapObjects();

	Int getTextureClassNoBlend(Int xIndex, Int yIndex, Bool baseClass=false);
	Int getTextureClass(Int xIndex, Int yIndex, Bool baseClass=false);
	TXTextureClass getTextureFromIndex( Int textureIndex );

public:  // tile and texture info.
	void setTextureLOD(Int lod);	///< set maximum lod level sent to the hardware.
	TextureClass *getTerrainTexture();  //< generates if needed and returns the terrain texture
	TextureClass *getAlphaTerrainTexture(); //< generates if needed and returns alpha terrain texture
	TextureClass *getEdgeTerrainTexture(); //< generates if needed and returns blend edge texture
	/// UV mapping data for a cell to map into the terrain texture.  Returns true if the textures had to be stretched for cliffs.
	Bool getUVData(Int xIndex, Int yIndex, float U[4], float V[4]);
	Bool getFlipState(Int xIndex, Int yIndex) const;
	///Faster version of above function without all the safety checks - For people that do checks externally.
	Bool getQuickFlipState(Int xIndex, Int yIndex) const
	{
		return m_cellFlipState[yIndex*m_flipStateWidth + (xIndex >> 3)] & (1<<(xIndex&0x7));
	}

	void setFlipState(Int xIndex, Int yIndex, Bool value);
	void clearFlipStates();
	Bool getCliffState(Int xIndex, Int yIndex) const;
	Bool getExtraAlphaUVData(Int xIndex, Int yIndex, float U[4], float V[4], UnsignedByte alpha[4], Bool *flip, Bool *cliff);
	/// UV mapping data for a cell to map into the alpha terrain texture.
	void getAlphaUVData(Int xIndex, Int yIndex, float U[4], float V[4], UnsignedByte alpha[4], Bool *flip);
	void getTerrainColorAt(Real x, Real y, RGBColor *pColor);
	AsciiString getTerrainNameAt(Real x, Real y);
	TerrainType *getTerrainTypeAt(Real x, Real y);	///< TheTerrainTypes->findTerrain(getTerrainNameAt(x, y)), cached per texture class
	Bool isCliffMappedTexture(Int xIndex, Int yIndex);


  Bool getSeismicUpdateFlag(Int xIndex, Int yIndex) const;
  void setSeismicUpdateFlag(Int xIndex, Int yIndex, Bool value);
  void clearSeismicUpdateFlags() ;
  virtual Real getSeismicZVelocity(Int xIndex, Int yIndex) const override;
  virtual void setSeismicZVelocity(Int xIndex, Int yIndex, Real value) override;
  void fillSeismicZVelocities( Real value );
  virtual Real getBilinearSampleSeismicZVelocity( Int x, Int y) override;



public:  // Flat tile texture info.
	TerrainTextureClass *getFlatTexture(Int xCell, Int yCell, Int cellWidth, Int pixelsPerCell);  //< generates and returns the terrain texture

	static void setupAlphaTiles();
	UnsignedByte *getPointerToTileData(Int xIndex, Int yIndex, Int width);
	Bool getRawTileData(Short tileNdx, Int width, UnsignedByte *buffer, Int bufLen);
	UnsignedByte *getRGBAlphaDataForWidth(Int width, TBlendTileInfo *pBlend);

public:  // modify height value
	void setRawHeight(Int xIndex, Int yIndex, HeightSample height) {
		Int ndx = (yIndex*m_width)+xIndex;
		if ((ndx>=0) && (ndx<m_dataSize) && m_data) {
			m_data[ndx]=height;
			if (height < m_minSample) m_minSample = height;
			if (height > m_maxSample) m_maxSample = height;
		}
	};
public: // Read tile utilities. jba [7/9/2003]
	static Bool readTiles(InputStream *pStrm, TileData **tiles, Int numRows);
	static Int countTiles(InputStream *pStrm, Bool *halfTile=nullptr);

protected:
	void setCliffState(Int xIndex, Int yIndex, Bool state);

};
