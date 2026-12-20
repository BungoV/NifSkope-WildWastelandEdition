#pragma once

#include <QString>
#include <QtGlobal>
#include <vector>

/*! Outer horizon ring fill & skirt generator (FO4CS LOD Plan §10.1 #8).
 *  Closes the ~19.5-cell authored -352 u false-sea rim measured on Commonwealth's W/N/S
 *  edges (HRING1/HRING1b) while preserving the real east coast, and builds a low-cost
 *  outer horizon skirt mesh stitched to the playable/lodl perimeter. */

struct LodHorizonFillConfig {
	float waterLevelFo4 = 450.0f;         //!< Commonwealth default water level
	float seabedCeilingFo4 = -200.0f;     //!< heights <= this on W/N/S outer rim count as false seabed
	int maxRimSamples = 700;              //!< scan depth inward from W/N/S (~21.8 cells at 32 samples/cell)
	float falloffExponent = 1.35f;        //!< gentle natural taper toward outer edge
	float outerEdgeHeightRatio = 0.55f;   //!< fraction of border elevation kept at outer rim
	bool preserveEastCoast = true;        //!< never fill the real Atlantic east coast
};

struct LodHorizonFillStats {
	int samplesFilled = 0;
	int westFilled = 0;
	int northFilled = 0;
	int southFilled = 0;
};

struct LodHorizonSkirtMesh {
	std::vector<float> vertices;          //!< packed x, y, z (3 floats per vertex)
	std::vector<quint32> indices;         //!< 3 indices per triangle
	int vertexCount() const { return int( vertices.size() / 3 ); }
	int triangleCount() const { return int( indices.size() / 3 ); }
};

//! Fill flat authored false-sea rims on W/N/S of a north-up row-major height grid (gridW x gridH).
LodHorizonFillStats lodHorizonFillGrid( std::vector<float> & heights, int gridW, int gridH,
	const LodHorizonFillConfig & cfg = LodHorizonFillConfig() );

//! Build a watertight outer horizon ring skirt extending `outerRadiusFo4` beyond the grid bounds.
LodHorizonSkirtMesh lodHorizonBuildSkirt( const std::vector<float> & heights, int gridW, int gridH,
	float originX, float originY, float sampleSpacingFo4,
	float outerExtendFo4 = 262144.0f, float outerZ = 0.0f, int ringSubdiv = 4, int edgeStride = 16 );

//! Self-test gate (invoked via horizon-selftest). Returns 0 on PASS, 1 on FAIL.
int lodHorizonRunSelfTest( QString & logOut );
