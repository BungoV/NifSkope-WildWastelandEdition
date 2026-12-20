#pragma once

#include <QString>
#include <QtGlobal>
#include <cstdint>
#include <vector>

/*! Conservative per-cell exterior occluder baker & binary container (FO4CS LOD Plan §10.2 #4).
 *  Mirrors Garden-Engine's ExteriorOccluderBaker contract in FO4 world units (69.99125 u/m):
 *  strips foliage/glass/fences/clutter/decals, selects largest opaque triangles up to
 *  4096 tris / 8192 verts per cell, welds vertices on a 0.02 m grid, and writes a compact
 *  `.lodocc` v1 file ready for frame-0 Reverse-Z Hi-Z pre-seeding in Vulkan or D3D12. */

struct LodOccluderRefInput {
	QString baseType;           //!< "STAT", "SCOL", "Static", "StaticCollection"
	QString modelPath;          //!< normalised or raw NIF path
	float boundsRadiusFo4 = 0.0f;
	bool initiallyEnabled = true;
	bool editorMarker = false;
	bool lodProxy = false;
	bool hasLight = false;
	bool hasWater = false;
	bool hasTeleport = false;
	bool hasDecal = false;
	bool hasFoliage = false;
};

struct LodOccluderMesh {
	std::vector<float> vertices;      //!< packed x, y, z (3 floats per vertex)
	std::vector<quint16> indices;     //!< 3 indices per triangle (<= 8192 verts fits uint16)

	int vertexCount() const { return int( vertices.size() / 3 ); }
	int triangleCount() const { return int( indices.size() / 3 ); }
	bool empty() const { return indices.size() < 3; }
};

struct LodOccluderCellEntry {
	qint16 cellX = 0;
	qint16 cellY = 0;
	float aabbMin[3] = { 0.0f, 0.0f, 0.0f };
	float aabbMax[3] = { 0.0f, 0.0f, 0.0f };
	LodOccluderMesh mesh;
};

struct LodOccluderConfig {
	static constexpr float kFo4UnitsPerMetre = 69.99125f;
	static constexpr float kMinBoundsRadiusFo4 = 2.5f * kFo4UnitsPerMetre;
	static constexpr float kMinTriangleAreaSqFo4 = 0.04f * kFo4UnitsPerMetre * kFo4UnitsPerMetre;
	static constexpr float kVertexWeldQuantumFo4 = 0.02f * kFo4UnitsPerMetre;
	static constexpr float kTerrainVerticalBiasFo4 = -0.15f * kFo4UnitsPerMetre;
	static constexpr float kInwardNormalShrinkFo4 = 0.08f * kFo4UnitsPerMetre;
	static constexpr int kMaxTrianglesPerCell = 4096;
	static constexpr int kMaxVerticesPerCell = 8192;
	static constexpr int kMinTrianglesToEmit = 4;

	int maxTriangles = kMaxTrianglesPerCell;
	int maxVertices = kMaxVerticesPerCell;
	float minTriangleAreaSqFo4 = kMinTriangleAreaSqFo4;
	float weldQuantumFo4 = kVertexWeldQuantumFo4;
	float inwardShrinkFo4 = kInwardNormalShrinkFo4;
	int minTrianglesToEmit = kMinTrianglesToEmit;
};

bool lodOccluderIsEligibleRef( const LodOccluderRefInput & input );
bool lodOccluderIsEligibleModelPath( const QString & modelPath, bool allowLodPath = false );
bool lodOccluderIsEligibleOpaqueMaterial( bool alphaTested, bool transmissive );

//! Build one cell's conservative occluder mesh from world-space triangle corners (9 floats per triangle).
LodOccluderMesh lodOccluderBuildMesh( const std::vector<float> & triCornersXyz,
	const LodOccluderConfig & cfg = LodOccluderConfig() );

//! Write / read `.lodocc` v1 binary occluder pack (CRC32-verified).
bool lodOccluderWrite( const QString & path, const std::vector<LodOccluderCellEntry> & cells, QString * errorOut = nullptr );
bool lodOccluderRead( const QString & path, std::vector<LodOccluderCellEntry> & cellsOut, QString * errorOut = nullptr );

//! Bake per-cell conservative occluders directly from an existing `.lodo` + `.lodi` native bake.
bool lodOccluderBakeFromFiles( const QString & lodoPath, const QString & lodiPath, const QString & outPath,
	const LodOccluderConfig & cfg = LodOccluderConfig(), QString * summaryOut = nullptr, QString * errorOut = nullptr );

//! Self-test gate (invoked via occluder-selftest). Returns 0 on PASS, 1 on FAIL.
int lodOccluderRunSelfTest( QString & logOut );
