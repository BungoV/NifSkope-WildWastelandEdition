/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef HLODREMESH_H
#define HLODREMESH_H

#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

/*! Wave 138: Exterior LIGH placement passed to hlodRemeshChunkFromBto for quarter-res _e.dds lightmapping. */
struct HlodBakeLight
{
	float x = 0.0f, y = 0.0f, z = 0.0f;
	float radius = 0.0f;
	float r = 1.0f, g = 1.0f, b = 1.0f; // normalized [0, 1]
	float intensity = 1.0f;
	float dx = 1.0f, dy = 0.0f, dz = 0.0f; //!< Wave 229: world direction (local +X rotated by REFR)
	float cone = -2.0f;                    //!< <-1.5 omni, -1.0 hemisphere, >=-0.5 spot cos(fov/2)
	bool noOrb = false;                    //!< Wave 266: suppress floating billboard orb in .lodh lightDots
	bool forceOrb = false;                 //!< Wave 270: explicit point emitter (LNAM lens flare, warm fire, .nifx, recx orb=true)
};

/*! Wave 147: Global worldspace OBND density context for world-normalized adaptive Po2 atlas sizing
 *  (both 1:1 square and 2:1 non-square rungs anchored to the densest & sparsest chunks on the map). */
struct HlodWorldDensityCtx
{
	bool valid = false;
	int dim = 8;
	double worldMinArea = 0.0;    //!< Lowest non-trivial chunk weighted OBND area on map (u^2)
	double worldMedArea = 0.0;    //!< Median non-trivial chunk weighted OBND area on map (u^2)
	double worldMaxArea = 0.0;    //!< Densest chunk weighted OBND area on map (u^2)
	double chunkArea = 0.0;       //!< This chunk's weighted OBND area (u^2)
	int totalNonEmptyChunks = 0;  //!< Count of non-trivial dim x dim chunks across the worldspace
	int maxChunkX = 0;            //!< Grid X of the densest chunk on the map (diagnostic)
	int maxChunkY = 0;            //!< Grid Y of the densest chunk on the map (diagnostic)
};

/*! Wave 148: One placed instance of a shared-UV prototype (exact world coordinates & 3x3 rotation matrix). */
struct HlodProtoInstance
{
	float pos[3] = { 0.0f, 0.0f, 0.0f };
	float rot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }; //!< row-major 3x3 Matrix::operator()(r, c)
	float scale = 1.0f;
	quint64 xespKey = 0; //!< (enableParent << 1) | enableOpposite
};

/*! Wave 148: Repeated Prop/Rock prototype whose canonical mesh is simplified, UV-packed, and self-baked ONCE
 *  and stamped onto all N placed instances with shared atlas UVs & rotated world TBN (0 extra draw calls!). */
struct HlodProtoGroup
{
	int protoId = -1;
	quint8 category = 2; //!< 1 = rock, 2 = prop
	float maxScale = 1.0f;
	std::vector<HlodProtoInstance> instances; //!< instances[0] is the canonical placement emitted in pre-remesh BTO
};

/*! Wave 149B: Direct in-memory pre-remesh geometry bucket (bypasses throwaway NifModel DOM + fp16 BTO round-trip). */
struct HlodRawBucket
{
	std::vector<float> pos;      //!< 3 floats/vert, world-space fp32 (already scaled by dim + chunkOrigin)
	std::vector<float> nrm;      //!< 3 floats/vert, unit world normal
	std::vector<float> tan;      //!< 3 floats/vert, FO4 Tangent (dP/dv)
	std::vector<float> uv;       //!< 2 floats/vert
	std::vector<quint8> col;     //!< optional 4 bytes/vert RGBA (empty if !hasVCol)
	std::vector<quint32> idx;    //!< 3 indices/tri (32-bit, zero 65535-vert cap!)
	QString tex0, tex1, tex7, matName, g2pTex, glowTex;
	QString category;            //!< "", "arch", "rock", "prop", "bakeonly"
	quint64 xespKey = 0;         //!< (enableParent << 1) | enableOpposite
	int protoId = -1;            //!< >= 0 for Wave 148 canonical prototype
	float smoothness = 0.5f;
	float specMult = 1.0f;
	float g2pScale = 1.0f;
	float emitColor[3] = { 0.0f, 0.0f, 0.0f };
	float emitMult = 0.0f;
	bool g2pFlag = false;
	bool ownEmit = false;
	bool glowFlag = false;
	bool hasAlpha = false;
	bool isOpeningDecal = false;
	bool hasVCol = false;
};

struct HlodCanopyTree
{
	float x = 0.0f, y = 0.0f;
	float radius = 240.0f, height = 420.0f;
	float r = 0.22f, g = 0.24f, b = 0.12f;
};

struct HlodRawSource
{
	float chunkOrigin[3] = { 0.0f, 0.0f, 0.0f };
	int dim = 8;
	quint32 headerVer = 0x14020007U;
	quint32 userVer = 12U;
	quint32 bsVer = 130U;
	std::vector<HlodRawBucket> buckets;
	std::vector<HlodCanopyTree> canopyTrees;
};

/*! Options for the Wave 80 FO76-parity watertight outer-shell HLOD remesher
 *  and multi-threaded 3D BVH PBR atlas baker (`NifSkope -no-gui hlod-remesh`). */
struct HlodRemeshOptions
{
	QString inputNif;           //!< Source near-geometry NIF (FO4 bs_ver=130 or FO76 bs_ver=155)
	QString outputNif;          //!< Output single-shape HLOD NIF
	QString atlasBase;          //!< Output DDS path prefix (writes _d.dds, _n.dds, _s.dds [+ _l.dds, _r.dds for FO76])
	QString dataRoot;           //!< Loose Data folder for textures/materials lookup
	QStringList resources;      //!< Additional BA2 archives or Data directories (searched in order)
	int tier = 8;               //!< HLOD tier: 8, 16, or 32
	int targetTris = 0;         //!< Override QEM target triangle count (0 = tier default: 10k/2.2k/800)
	int atlasW = 0;             //!< Override atlas width (0 = tier default: 1024/512/512)
	int atlasH = 0;             //!< Override atlas height (0 = tier default: 1024/512/256)
	float voxelSize = 0.0f;     //!< Override voxel size in world units (0 = tier default: 24/48/96u)
	QString uvMode = QStringLiteral( "xatlas" ); //!< "xatlas" (conformal charts, tris <= 120k, square atlas) or "cardinal"
	bool emitPbrm = false;      //!< Wave 123: emit full .pbrm v6 + _rmaos.dds (+ optional _e.dds) alongside _d/_n/_s
};

/*! Run the 5-stage watertight outer-shell HLOD remesher + PBR atlas baker:
 *  1. Sparse voxelization + exterior 6-connected BFS + 2x2 checkerboard repair + greeble suppression
 *  2. Hermite Dual Contouring with regularized 3x3 QEF sharp-corner solver
 *  3. Bilateral wall plane-snap + manifold Garland-Heckbert plane-quadric QEM simplification
 *  4. 6-cardinal planar UV unwrap + skyline shelf atlas packer
 *  5. Multi-threaded 3D BVH CastFromOutside 2x2 SSAA PBR atlas transfer + 24-pass dilation + DDS export */
bool hlodRemeshNif( const HlodRemeshOptions & opts, QString * report, QString * error );

/*! Per-cluster constant-voxel-size watertight HLOD chunk remesher for FO4 `.BTO` chunks (dim >= 8).
 *  Partitions chunk geometry into spatial building clusters (<= 300 voxels per cluster, constant
 *  24u/48u/96u world voxels at LOD8/16/32), runs Hermite QEF + Manifold QEM per cluster, then
 *  packs 1 combined FO4 PBR atlas (`<atlasBaseOut>_d/_n/_s.dds`) and overwrites `btoPath` as
 *  a single watertight `BSTriShape` `.BTO` preserving exact chunk-local `(Translation, Scale=dim)`. */
bool hlodRemeshChunkFromBto( const QString & btoPath, const QString & atlasBaseOut,
	const QString & dataRoot, const QStringList & resources, int dim,
	QString * reportOut, QString * errOut,
	const std::function<bool( float, float, float & )> & terrainZFn = {},
	bool emitPbrm = false,
	const std::vector<HlodBakeLight> & chunkLights = {},
	float waterZ = -1e30f,
	const HlodWorldDensityCtx * worldDensity = nullptr,
	const std::vector<HlodProtoGroup> * protoGroups = nullptr,
	HlodRawSource * rawSource = nullptr );

/*! CLI entry point for `NifSkope -no-gui hlod-remesh ...`. */
int hlodRemeshCli( const QStringList & args );

#endif
