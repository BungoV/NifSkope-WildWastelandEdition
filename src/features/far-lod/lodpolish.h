#pragma once

#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;

/*! FusionSkope LOD Polish Modules (LOD Plan §10.1 #2, #6, #7):
 *  1. TerrainConform per-vertex foundation snap deltas (§10.1 #7)
 *  2. Collapse-map geomorph vertex deltas across .lodo ladder levels (§10.1 #6)
 *  3. Automated impostor card tone/albedo calibration (§10.1 #2) */

// ---- §10.1 #7: TerrainConform per-vertex vertical snap deltas ----
struct LodTerrainConformStats {
	int verticesProcessed = 0;
	int verticesConformed = 0;
	float maxAbsDelta = 0.0f;
	float meanAbsDelta = 0.0f;
};

//! Compute per-vertex vertical TerrainConform deltas against a north-up heightfield grid.
//! Vertices within `blendHeightFo4` of the mesh's lowest Z snap smoothly toward `terrainZ(wx, wy)`
//! clamped to `[-maxSnapFo4, +maxSnapFo4]` so cliffside/hillside buildings never float or sink.
LodTerrainConformStats lodComputeTerrainConformDeltas(
	const std::vector<float> & worldPosXyz,
	const std::vector<float> & heightsNorthUp, int gridW, int gridH,
	float originX, float originY, float sampleSpacingFo4,
	float blendHeightFo4, float maxSnapFo4,
	std::vector<float> & outDeltaZ );

// ---- §10.1 #6: Collapse-map geomorph data for .lodo cluster ladders ----
struct LodGeomorphDelta {
	float dx = 0.0f;
	float dy = 0.0f;
	float dz = 0.0f;
	float morphWeight = 0.0f; // 0 = root / locked, 1 = full morph toward parent
};

struct LodGeomorphStats {
	quint32 totalVertices = 0;
	quint32 morphedVertices = 0;
	quint32 rootVertices = 0;
	float maxDelta = 0.0f;
	float meanDelta = 0.0f;
};

//! Build per-vertex collapse-map geomorph deltas from every non-root cluster vertex in `lib`
//! to its nearest vertex in the consuming parent cluster range `[parentFirst, parentFirst + parentCount)`.
LodGeomorphStats lodBuildCollapseGeomorph( const LodoLibrary & lib,
	std::vector<LodGeomorphDelta> & outDeltas );

//! Write/read CRC32-verified `.lodgeo` v1 geomorph sidecar beside `.lodo`.
bool lodGeomorphWrite( const QString & outPath, const std::vector<LodGeomorphDelta> & deltas, QString * errorOut = nullptr );
bool lodGeomorphRead( const QString & inPath, std::vector<LodGeomorphDelta> & deltasOut, QString * errorOut = nullptr );

// ---- §10.1 #2: Automated impostor tone / albedo calibration ----
struct LodImpostorToneCalib {
	float gainR = 1.0f;
	float gainG = 1.0f;
	float gainB = 1.0f;
	float beforeMeanLuma = 0.0f;
	float targetMeanLuma = 0.0f;
	float afterMeanLuma = 0.0f;
	int coveredPixels = 0;
};

//! Measure covered pixels (`alpha >= alphaThreshold`, default 160 per CARDS 4) in an RGBA8
//! impostor sheet and apply clamped per-channel RGB gain `[0.5, 2.0]` to match target mesh albedo.
LodImpostorToneCalib lodCalibrateImpostorTone(
	std::vector<quint8> & rgba8Pixels,
	float targetMeanR, float targetMeanG, float targetMeanB,
	quint8 alphaThreshold = 160u );

// ---- Wave 294 (#5): Canopy optical thickness / transmittance into existing _rmaos.A / _gsaos.A ----
struct LodCanopyThicknessStats {
	int coveredPixels = 0;
	float meanRimSubsurface = 0.0f;
	float meanCoreSubsurface = 0.0f;
};

//! Modulate an impostor mask sheet's existing subsurface alpha (`rmaosRgba[i*4 + 3]`) by
//! optical transmittance `exp(-extinctionK * thickness)` with ZERO new channels or VRAM.
//! If `optThickness01` is null, computes normalized 2-pass chamfer distance-from-silhouette
//! optical thickness from `alphaCoverage` (thin outer rim leaves stay bright; dense inner core/trunk darkens).
LodCanopyThicknessStats lodModulateCanopyThicknessSubsurface(
	std::vector<quint8> & rmaosRgba,
	const std::vector<quint8> & alphaCoverage,
	int width, int height,
	float extinctionK = 2.4f,
	quint8 alphaThreshold = 128u,
	const std::vector<float> * optThickness01 = nullptr );

//! Self-test gate (invoked via polish-selftest and lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodPolishRunSelfTest( QString & logOut );
