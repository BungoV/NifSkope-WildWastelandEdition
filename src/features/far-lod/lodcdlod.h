#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <vector>

/*! Wave 291 (#5): GPU CDLOD / Geometry Clipmap Terrain Ring Pyramid with Analytical Morphing
 *  (Frostbite / Horizon / RDR2 style):
 *   - Concentric power-of-2 rings around camera from 50 m to 20+ km
 *   - Constant screen-space triangle density (~4-8 px/tri everywhere)
 *   - Analytical crack-free vertex morphing: odd grid vertices morph smoothly to exact
 *     midpoint of their even neighbors as `morphFactor` goes 0 -> 1 across [morphStart, morphEnd]. */

struct LodCdlodConfig {
	int ringCount = 7;              //!< 7 rings covers ~128 u -> ~8192 u spacing (> 260,000 u radius)
	int gridDim = 65;               //!< 65x65 vertices per ring (64x64 quads, power-of-2+1)
	float baseSpacingFo4 = 128.0f;  //!< finest ring vertex step (~1.8 m)
	float morphStartRatio = 0.65f;  //!< morph begins at 65% of ring half-extent
	float morphEndRatio = 0.95f;    //!< morph reaches 1.0 at 95% of ring half-extent (before outer seam)
};

//! Build the concentric CDLOD ring descriptor table for GPU uniform upload.
std::vector<FsLod::CdlodRingDesc> lodCdlodBuildRings( const LodCdlodConfig & cfg = LodCdlodConfig() );

//! Compute analytical CDLOD morph factor in [0, 1] for a vertex at distance `dist` from camera in `ring`.
float lodCdlodMorphFactor( const FsLod::CdlodRingDesc & ring, float dist );

//! Apply exact analytical CDLOD grid morphing to a ring vertex `(gx, gy)` -> `(outX, outY)` in world space.
//! When `morphFactor == 1.0`, every odd vertex snaps onto the exact midpoint of its two even neighbors
//! (guaranteeing zero T-junction cracks against the next coarser ring!).
void lodCdlodMorphGridVertex( int gx, int gy, float ringOriginX, float ringOriginY,
	float spacing, float morphFactor, float & outX, float & outY );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodCdlodRunSelfTest( QString & logOut );

// ============================================================================
// Wave 292 (#3): Adaptive Terrain Geometric Error Quadtree (.loderr v1)
// ============================================================================

struct LodTerrainErrorTree {
	FsLod::TerrainErrorHeader header{};
	std::vector<FsLod::TerrainErrorNode> nodes; //!< level 0 (finest gridDim x gridDim) .. root (1x1)
	quint32 flatLeafCount = 0;                  //!< leaves with maxError <= 1.0 FO4 unit
	float maxWorldError = 0.0f;
	float leafWorldSize = 8192.0f;              //!< world units per leaf patch (scales for FO76 & 512x512+ maps)
};

struct LodAdaptivePatchStats {
	quint32 uniformLeafPatches = 0;   //!< total leaves if subdivided uniformly
	quint32 adaptivePatches = 0;      //!< patches actually emitted by error-guided quadtree
	quint32 flatSkippedPatches = 0;   //!< leaves collapsed because maxError <= tolerance
	float triangleSavingsPct = 0.0f;  //!< 100 * (1 - adaptive / uniform)
};

//! Build an adaptive CDLOD terrain error quadtree from a row-major heightfield `heights[w * h]`.
bool lodTerrainErrorBuildFromHeightfield( const float * heights, int w, int h,
	int minCellX, int minCellY, int leafGridDim, LodTerrainErrorTree & outTree,
	float flatWaterZ = -1e30f );

//! Bake an adaptive `.loderr` v1 terrain error quadtree directly from a Fusion Shaders `.lodl` file.
bool lodTerrainErrorBakeFromLodl( const QString & lodlPath, LodTerrainErrorTree & outTree,
	QString * errorOut = nullptr );

//! Serialize / validate CRC32-verified `.loderr` v1 container.
bool lodTerrainErrorWrite( const QString & outPath, const LodTerrainErrorTree & tree, QString * errorOut = nullptr );
bool lodTerrainErrorRead( const QString & inPath, LodTerrainErrorTree & outTree, QString * errorOut = nullptr );

//! Evaluate an adaptive error-bounded quadtree cut from camera `(camX, camY, camZ)`.
void lodCdlodSelectAdaptivePatches( const LodTerrainErrorTree & tree,
	float camX, float camY, float camZ, float screenErrorPx, float focalPx,
	LodAdaptivePatchStats & statsOut );
