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
