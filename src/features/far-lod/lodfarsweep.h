#pragma once

#include <QString>
#include <QtGlobal>
#include <vector>

/*! O(N) Dual-Hull Analytic Far-Shadow Sweep (FO4CS LOD Plan §10.2 #5).
 *  Mirrors Garden-Engine's FarShadowSweep / FarShadowUpperHull algorithm in FO4 world units:
 *  replaces O(pixels x steps) heightmap raymarching with a sun-aligned upper convex hull
 *  sweep including Earth curvature (cw^2 = w^2 / (2 * R_earth)) and dual hulls:
 *    - Solid hull: terrain + opaque buildings
 *    - Band hull: elevated highways, bridges, and tree canopies (bandTop / bandBottom) */

struct LodFarSweepSample {
	double w = 0.0;            //!< distance along sun-aligned scanline (increasing toward sun)
	double solidHeight = 0.0;  //!< terrain + solid building height (FO4 units)
	double bandTop = 0.0;      //!< canopy / bridge top height
	double bandBottom = 0.0;   //!< canopy / bridge bottom height
	bool hasSolid = true;
	bool hasBand = false;
	bool masked = false;
};

struct LodFarSweepQuery {
	int firstSampleIndex = 0;  //!< first sample index strictly toward sun from receiver
	double w = 0.0;            //!< receiver coordinate along scanline
	double receiverZ = 0.0;    //!< receiver world Z
};

struct LodFarSweepResult {
	double solidShadowZ = -1e30; //!< effective shadow height cast at receiver by solid hull
	double bandShadowZ = -1e30;  //!< effective shadow height cast at receiver by band hull
	bool solidOccluded = false;  //!< true if solidShadowZ > receiverZ
	bool bandOccluded = false;   //!< true if receiver falls in band shadow
};

struct LodFarSweepConstants {
	static constexpr double kFo4UnitsPerMetre = 69.99125;
	static constexpr double kEarthRadiusMetres = 6371000.0;
	static constexpr double kEarthRadiusFo4 = kEarthRadiusMetres * kFo4UnitsPerMetre;
	static constexpr double kCurvatureFo4 = 1.0 / ( 2.0 * kEarthRadiusFo4 );
};

//! Solve an entire sun-aligned scanline in O(N log H) using segmented upper convex hulls.
std::vector<LodFarSweepResult> lodFarSweepSolveRow(
	const std::vector<LodFarSweepSample> & samples,
	const std::vector<LodFarSweepQuery> & queries,
	double tanSunElevation,
	bool useEarthCurvature = true,
	int segments = 8 );

//! Self-test gate (invoked via farsweep-selftest). Returns 0 on PASS, 1 on FAIL.
int lodFarSweepRunSelfTest( QString & logOut );
