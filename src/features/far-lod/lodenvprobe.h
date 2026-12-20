#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <vector>

struct LodoLibrary;
struct LodiHeader;
struct LodiTable;

/*! Wave 292 (#5): Coarse Worldspace 32x32 Octahedral Distant Reflection Probe Grid (`.lodprb` v1)
 *  Horizon / RDR2 / Cyberpunk style:
 *   - 1 probe per `cellStep x cellStep` cell block (default 8x8 cells = 32,768 FO4 units)
 *   - 32x32 RGBA16F octahedral map + full mip chain (32 -> 16 -> 8 -> 4 -> 2 -> 1 = 1,365 texels/probe)
 *   - RGB = distant terrain & skyline silhouette radiance; A = sky hit mask (1 = open sky, 0 = blocked)
 *     so Fusion Shaders dynamically composites live weather/time-of-day sky at runtime.
 *   - Serves 4 runtime roles from ONE ~1-2 MB file:
 *       1) Far water & rain puddle reflections (mip 0-1)
 *       2) SSR & D3D12 DXR miss-ray fallback (no bright skybox leaks)
 *       3) Rough specular IBL for distant LODs & metal roofs (roughness -> mip)
 *       4) Regional colored bounce GI (mip 3-5, 4x4 / 2x2 / 1x1) */

struct LodEnvProbeGrid {
	FsLod::EnvProbeGridHeader header{};
	std::vector<quint16> rgba16f; //!< [probeIdx * texelsPerProbe * 4 + texel * 4 + c] (IEEE 754 half)
	quint32 skyTexels = 0;
	quint32 terrainHitTexels = 0;
	quint32 skylineHitTexels = 0;
};

struct LodEnvProbeConfig {
	int cellStep = 8;              //!< 1 probe per 8x8 cells (32,768 u)
	int probeDim = 32;             //!< 32x32 octahedral base mip (power of 2)
	float probeHeightOffset = 768.0f; //!< ~11 m above local terrain Z (clears ground bushes/rocks)
	float maxRayDistFo4 = 196608.0f;  //!< ~2.8 km horizon raymarch reach
	int raySteps = 36;             //!< logarithmic terrain march steps per direction
};

//! Bake a coarse 32x32 octahedral reflection probe grid from `.lodl` terrain (+ optional `.lodo`/`.lodi` skyline).
bool lodEnvProbeBake( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	const LodEnvProbeConfig & cfg, LodEnvProbeGrid & outGrid, QString * errorOut = nullptr,
	const LodiHeader * optLodiHdr = nullptr );

//! Sample the probe grid at `(worldX, worldY)` along unit direction `(dx, dy, dz)` with `roughness` in [0..1].
//! Returns RGBA (RGB = horizon radiance, A = sky hit mask [0..1]) via bilinear grid + mip interpolation.
void lodEnvProbeSample( const LodEnvProbeGrid & grid, float worldX, float worldY,
	float dx, float dy, float dz, float roughness, float outRgba[4] );

//! Serialize / validate CRC32-verified `.lodprb` v1 container.
bool lodEnvProbeWrite( const QString & outPath, const LodEnvProbeGrid & grid, QString * errorOut = nullptr );
bool lodEnvProbeRead( const QString & inPath, LodEnvProbeGrid & outGrid, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodEnvProbeRunSelfTest( QString & logOut );
