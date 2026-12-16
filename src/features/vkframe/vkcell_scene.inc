/* Wave 150D.2 / 150D.4: Pure-Vulkan 1.2 Cell View Scene, G-Buffer & Full Pipeline Orchestrator (zero OpenGL, zero QOpenGLContext).
 * Included into src/glview.cpp right after features/vkframe/vkdirect_scene.inc. */
#include "features/vkframe/vkcell_scene.h"
#include "features/vkframe/vkobjmesh.h"
#include "features/vkframe/vkedovl.h"
#include "features/vkframe/vkpresent.h"
#include "features/vkframe/vkrtbuf.h"

#include "gl/glscene.h"
#include "gl/glshape.h"
#include "gl/bsshape.h"
#include "gl/glproperty.h"
#include "gl/glnode.h"
#include "gl/controllers.h"
#include "gl/celllights.h"
#include "gl/celllooks.h"
#include "gl/lookdevstage.h"
#include "features/particles/glparticles.h"
#include "features/near/cellcull.h"
#include "features/lights/lights.h"
#include "features/lights/cellclustergl.h"
#include "features/lights/cellfxlit.h"
#include "cellsplat.h"
#include "features/shadows/sunshadow.h"
#include "features/shadows/shadowset.h"
#include "features/gi/rtddgicell.h"
#include "features/gi/probesky.h"
#include "features/gi/cellssgi.h"
#include "features/ao/ao.h"
#include "features/ao/cellaodecalgl.h"
#include "features/reflections/cellssr.h"
#include "features/reflections/cellreflprobe.h"
#include "features/water/cellocean.h"
#include "features/water/cellwater.h"
#include "features/water/cellwaterinfo.h"
#include "features/water/cellunderwater.h"
#include "features/sky/atmosphere.h"
#include "features/air/cellvolair.h"
#include "features/clouds/cloudvol.h"
#include "features/clouds/cloudshadow.h"
#include "features/weather/cellprecip.h"
#include "features/exposure/cellhdr.h"
#include "features/post/celllensflare.h"
#include "features/post/cellpost.h"
#include "features/post/taainputs.h"
#include "features/post/gametaa.h"
#include "features/far-ground/cellfarground.h"
#include "features/far-lod/cellfarlod.h"
#include "features/far-lod/lodpreview.h"
#include "features/shared/cellpasstime.h"
#include "io/material.h"
#include "io/pbrmfile.h"
#include "model/nifmodel.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace
{

struct CellSceneCtx
{
	NifSkopeOpenGLContext::GlobalUniforms globalUbo {};
	WwVkCellFrameGlobals globals {};
	bool valid = false;
};

CellSceneCtx & cellSceneCtx()
{
	static CellSceneCtx s;
	return s;
}

const DirectTwinLayout & cellLayoutForTwin( int twin, bool rt )
{
	static std::unordered_map<int, DirectTwinLayout> cache;
	const int key = ( twin << 1 ) | ( rt ? 1 : 0 );
	auto it = cache.find( key );
	if ( it != cache.end() )
		return it->second;
	DirectTwinLayout lay;
	if ( WwVkPresent::directLooseLayout( twin, lay.psMembers, lay.psBytes, &lay.vsMembers, &lay.vsBytes, rt ) ) {
		lay.valid = true;
		for ( std::size_t i = 0; i < lay.psMembers.size(); i++ )
			lay.psIndex.emplace( lay.psMembers[i].name, i );
		for ( std::size_t i = 0; i < lay.vsMembers.size(); i++ )
			lay.vsIndex.emplace( lay.vsMembers[i].name, i );
	}
	return cache.emplace( key, std::move( lay ) ).first->second;
}

int pickCellTwin( const Shape * sh, bool csmOn )
{
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	if ( !sp )
		return 15;
	if ( sp->pbrmValid )
		return csmOn ? 6 : 5;
	if ( dynamic_cast<const BSEffectShaderProperty *>( sp ) != nullptr ) {
		const bool isDecal = sh->wwSurfaceDecal();
		if ( isDecal )
			return csmOn ? 8 : 10;
		return 7;
	}
	return csmOn ? 3 : 2;
}

// Match BSShape::drawShapes filters exactly so Pure-Vulkan never double-draws hidden/marker/FakeAir/water/farInst shapes
bool cellShapeSkipped( const Scene * scene, const Shape * sh, bool & outIsWater )
{
	outIsWater = false;
	if ( !sh || sh->isHidden() )
		return true;
	const QString & nm = sh->getName();
	if ( !scene->hasOption( Scene::ShowMarkers ) && nm.contains( QLatin1StringView( "EditorMarker" ) ) )
		return true;
	if ( nm.contains( QLatin1StringView( "FakeAir " ) ) && wwFakeAirHidden() )
		return true;
	if ( nm.startsWith( QLatin1StringView( "FarLOD " ) ) && LodPreview::ringHides( nm ) )
		return true;
	if ( scene->flatGrey && !scene->selecting )
		return true;
	if ( wwCellWaterHeld( const_cast<Scene *>( scene ), sh->id() ) )
		return true;
	if ( sh->verts.isEmpty() || sh->triangles.isEmpty() )
		return true;
	if ( wwCellWaterWanted( const_cast<Scene *>( scene ), sh->id() ) ) {
		outIsWater = true;
		return false;
	}
	return false;
}

struct CellCollectedLists
{
	struct ShapeItem
	{
		Shape * sh = nullptr;
		int twin = 2;
		DirectAlphaState ast;
	};
	std::vector<ShapeItem> opaque;
	std::vector<ShapeItem> blended;
	std::vector<Shape *> water;
	std::vector<Particles *> particles;
	std::vector<ProcLightningController *> bolts;
};

// Walk scene->roots recursively respecting parent Node::isHidden() and presorted child order (matches Node::drawShapes)
void walkCellNode( Scene * scene, Node * node, bool csmOn, bool wantOpaque, bool wantBlended, bool wantWater,
	CellCollectedLists & out )
{
	if ( !node || node->isHidden() )
		return;
	if ( auto * sh = dynamic_cast<Shape *>( node ) ) {
		bool isWater = false;
		if ( cellShapeSkipped( scene, sh, isWater ) )
			return;
		if ( isWater ) {
			if ( wantWater )
				out.water.push_back( sh );
			return;
		}
		const int twin = pickCellTwin( sh, csmOn );
		const int matTwin = ( twin == 5 || twin == 6 ) ? 4 : twin;
		const DirectAlphaState ast = resolveShapeAlphaState( scene, sh, matTwin );
		if ( ast.blendOn ) {
			if ( wantBlended )
				out.blended.push_back( CellCollectedLists::ShapeItem{ sh, twin, ast } );
		} else if ( wantOpaque ) {
			out.opaque.push_back( CellCollectedLists::ShapeItem{ sh, twin, ast } );
		}
		return;
	}
	if ( wantBlended && scene->showParticles ) {
		if ( auto * p = dynamic_cast<Particles *>( node ); p && p->liveCount() > 0 ) {
			out.particles.push_back( p );
			return;
		}
	}
	for ( Node * child : node->getChildren().list() )
		walkCellNode( scene, child, csmOn, wantOpaque, wantBlended, wantWater, out );
	if ( wantBlended ) {
		if ( ProcLightningController * pl = node->lightning() )
			out.bolts.push_back( pl );
	}
}

void pushCellFrameGlobalsToDirect( const WwVkCellFrameGlobals & g )
{
	WwVkPresent::DirectFrameGlobals fg;
	fg.shadowUbo = g.shadowFrameUbo;
	fg.shadowBytes = g.shadowFrameBytes;

	auto addShared = [&]( const char * name, std::uintptr_t sk, std::uintptr_t fk = 0, std::uint8_t clamp = 0, bool nearest = false ) {
		if ( sk || fk )
			fg.sharedImages.push_back( WwVkPresent::DirectSharedTexBind{ name, sk, fk, clamp, nearest } );
	};
	auto addTbuf = [&]( const char * name, std::uintptr_t bk, int rtSlot = -1 ) {
		if ( bk || rtSlot >= 0 )
			fg.texelBufs.push_back( WwVkPresent::DirectTexelBufBind{ name, bk, rtSlot } );
	};

	addTbuf( "cellLights", g.cellLightsBufKey );
	addTbuf( "cellFarSlots", g.cellFarSlotsBufKey );
	addTbuf( "cellFarRecs", g.cellFarRecsBufKey );
	addTbuf( "cellCluster", g.cellClusterBufKey );
	if ( g.rtGiOn ) {
		addTbuf( "cellDdgiAtlas", 0, WwVkPresent::kRtBufDdgiAtlas );
		addTbuf( "cellRestir", 0, WwVkPresent::kRtBufRestir );
	}

	addShared( "cellShadow", g.cellShadowCubeKey, 0, 0, false );
	addShared( "CellSpecMap", g.cellSpecMapKey, 0, 0, false );
	addShared( "cellCtGbuf", g.gbufKey, 0, 0, true );
	addShared( "cellAo", g.aoKey, 0, 0, false ); // cell_ao.glsl: bilinear half-res AO
	addShared( "cellAoDecal", g.aoDecalKey, 0, 0, false );
	addShared( "cellSsgi", g.ssgiKey, 0, 0, false );
	addShared( "cellSsr", g.ssrKey, 0, 0, false );
	addShared( "csmMap", g.csmMapKey, 0, 0, false );
	addShared( "ussTerrMap", g.ussTerrKey, 0, 0, false );
	addShared( "ussContactMap", g.ussContactKey, 0, 0, true );
	addShared( "ussCloudMap", g.ussCloudKey, 0, 0, false );
	addShared( "atApTex", g.atApKey, 0, 0, false );
	addShared( "volTex", g.volTexKey, 0, 0, false );
	addShared( "volTile", g.volTileKey, 0, 0, true );
	addShared( "volAirTerr", g.volAirTerrKey, 0, 0, false );
	addShared( "volAirRainMap", g.volAirRainKey, 0, 0, false );
	addShared( "volAirNoise", g.volAirNoiseKey, 0, 0, false );
	addShared( "waterInfoIndex", g.waterInfoIndexKey, 0, 0, true );
	addShared( "waterInfoAtlas", g.waterInfoAtlasKey, 0, 0, true );
	addShared( "waterInfoBodies", g.waterInfoBodiesKey, 0, 0, true );
	addShared( "waterFlowIndex", g.waterFlowIndexKey, 0, 0, true );
	addShared( "waterFlowAtlas", g.waterFlowAtlasKey, 0, 0, true );
	addShared( "landShoreIndex", g.landShoreIndexKey, 0, 0, true );
	addShared( "landShoreAtlas", g.landShoreAtlasKey, 0, 0, true );
	addShared( "rainCover", g.rainCoverKey, 0, 0, false );
	addShared( "LandLodDiff", 0, g.landLodDiffTwinKey, 0, false );

	WwVkPresent::directSetFrameGlobals( fg );
}

void stampCellFrameUniforms( LoosePacker & vsPack, LoosePacker & psPack, const Scene * scene,
	const WwVkCellFrameGlobals & g, int probeMode, bool isBlended, bool isDecal )
{
	// world = R^T (posView - t) / sc (matches celllights.cpp:2022-2031 & lookdev fogView)
	if ( scene ) {
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		psPack.setFloat( "fxDistScale", 1.0f / sc );
		for ( int k = 0; k < 3; k++ ) {
			float w = 0.0f;
			for ( int j = 0; j < 3; j++ )
				w -= vt.rotation( j, k ) * vt.translation[j];
			psPack.setVec4Arr( "cellRow", k, vt.rotation( 0, k ) / sc,
				vt.rotation( 1, k ) / sc, vt.rotation( 2, k ) / sc, w / sc );
		}
		float zr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		for ( int k = 0; k < 3; k++ ) {
			zr[k] = vt.rotation( k, 2 ) / sc;
			zr[3] -= vt.rotation( k, 2 ) * vt.translation[k] / sc;
		}
		psPack.setVec4( "fogView", zr[0], zr[1], zr[2], zr[3] );
		psPack.setFloat( "fogDistScale", 1.0f / sc );
	}

	psPack.setBool( "cellOn", g.cellOn );
	psPack.setBool( "cellInterior", g.cellInterior );
	psPack.setBool( "cellHasDir", g.cellHasDir );
	psPack.setBool( "cellHasDalc", g.cellHasDalc );
	psPack.setBool( "cellExtDalc", g.cellExtDalc );
	for ( int c = 0; c < 3; c++ ) {
		psPack.setVec4Arr( "cellDalc", c,
			g.cellDalc[c * 4 + 0], g.cellDalc[c * 4 + 1], g.cellDalc[c * 4 + 2], g.cellDalc[c * 4 + 3] );
	}
	psPack.setBool( "cellIsOn", g.cellIsOn );
	psPack.setBool( "cellIsLinear", g.cellIsLinear );
	psPack.setBool( "cellIsLutOn", g.cellIsLutOn );
	psPack.setBool( "cellIsVanCurve", g.cellIsVanCurve );
	psPack.setFloat( "cellIsExposure", g.cellIsExposure );
	psPack.setFloat( "cellIsE", g.cellIsE );
	psPack.setFloat( "cellIsAdapted", g.cellIsAdapted );
	psPack.setVec3( "cellIsCine", g.cellIsCine[0], g.cellIsCine[1], g.cellIsCine[2] );
	psPack.setVec4( "cellIsTint", g.cellIsTint[0], g.cellIsTint[1], g.cellIsTint[2], g.cellIsTint[3] );
	psPack.setInt( "cellIsRed", g.cellIsRed );
	psPack.setVec3( "cellIsWbD", g.cellIsWbD[0], g.cellIsWbD[1], g.cellIsWbD[2] );
	psPack.setFloat( "cellSunScale", g.cellSunScale );
	psPack.setFloat( "cellSkyVis", g.cellSkyVis );
	psPack.setInt( "cellRed", g.cellRed );
	psPack.setFloat( "cellFxEmitK", g.cellFxEmitK );
	psPack.setFloat( "cellFxUnlitK", g.cellFxUnlitK );
	psPack.setVec4( "cellLightPhys", g.cellLightPhys[0], g.cellLightPhys[1], g.cellLightPhys[2], g.cellLightPhys[3] );
	psPack.setVec4( "cellLightPhysB", g.cellLightPhysB[0], g.cellLightPhysB[1], g.cellLightPhysB[2], g.cellLightPhysB[3] );
	psPack.setVec3( "cellDirTo", g.cellDirTo[0], g.cellDirTo[1], g.cellDirTo[2] );
	psPack.setVec3( "cellDirColor", g.cellDirColor[0], g.cellDirColor[1], g.cellDirColor[2] );
	psPack.setVec3( "cellCenter", g.cellCenter[0], g.cellCenter[1], g.cellCenter[2] );
	psPack.setInt( "cellLightCount", g.cellLightCount );
	psPack.setBool( "cellClusterOn", g.cellClusterOn );
	if ( g.cellClusterOn ) {
		psPack.setVec4( "cellClusterDims", g.cellClusterDims[0], g.cellClusterDims[1], g.cellClusterDims[2], g.cellClusterDims[3] );
		psPack.setVec2( "cellClusterOrigin", g.cellClusterOrigin[0], g.cellClusterOrigin[1] );
		psPack.setVec4( "cellClusterDepth", g.cellClusterDepth[0], g.cellClusterDepth[1], g.cellClusterDepth[2], g.cellClusterDepth[3] );
		psPack.setVec2( "cellClusterLog", g.cellClusterLog[0], g.cellClusterLog[1] );
		psPack.setInt( "cellClusterBase", g.cellClusterBase );
	}
	psPack.setBool( "cellShadowOn", g.cellShadowOn );
	psPack.setFloat( "cellShadowTexel", g.cellShadowTexel );
	psPack.setBool( "ussOn", g.ussOn );
	psPack.setBool( "ussCsmOn", g.ussCsmOn );
	psPack.setBool( "ussContactOn", g.ussContactOn );
	psPack.setBool( "ussCloudOn", g.ussCloudOn );

	const float invW = g.viewW > 0 ? 1.0f / float( g.viewW ) : 0.0f;
	const float invH = g.viewH > 0 ? 1.0f / float( g.viewH ) : 0.0f;
	const bool aoHere = ( probeMode == 0 ) && g.cellAoOn && ( !isBlended || isDecal );
	const bool aoDecalHere = ( probeMode == 0 ) && g.cellAoDecalOn && ( !isBlended || isDecal );
	const bool ssgiHere = ( probeMode == 0 ) && g.cellSsgiOn && !isBlended;
	const bool ssrHere = ( probeMode == 0 ) && g.cellSsrOn && !isBlended;
	psPack.setBool( "cellAoOn", aoHere );
	psPack.setVec4( "cellAoRect", 0.0f, 0.0f, invW, invH );
	psPack.setInt( "cellAoEarly", ( probeMode == 20 ) ? 1 : 0 );
	psPack.setBool( "cellAoDecalOn", aoDecalHere );
	psPack.setVec4( "cellAoDecalRect", 0.0f, 0.0f, 0.0f, 0.0f );
	psPack.setBool( "cellSsgiOn", ssgiHere );
	psPack.setVec4( "cellSsgiRect", 0.0f, 0.0f, invW, invH );
	psPack.setVec2( "cellSsgiK", 1.0f, 1.0f );
	psPack.setInt( "cellSsgiRed", 0 );
	psPack.setBool( "cellSsrOn", ssrHere );
	psPack.setVec4( "cellSsrRect", 0.0f, 0.0f, invW, invH );
	psPack.setBool( "cellSsrMat", false );
	const bool ctHere = ( probeMode == 0 ) && ( g.gbufKey != 0 ) && g.isPersp && ( !isBlended || isDecal ) && wwLookOn( WwLook::ContactLocal );
	const bool dgHere = ( probeMode == 0 ) && isDecal && ( g.gbufKey != 0 );
	const float gw = float( g.gbufW > 0 ? g.gbufW : g.viewW );
	const float gh = float( g.gbufH > 0 ? g.gbufH : g.viewH );
	psPack.setBool( "cellCtOn", ctHere );
	if ( ctHere ) {
		psPack.setVec4( "cellCtProj", g.projDiag[0], g.projDiag[1], g.projDiag[2], g.projDiag[3] );
		psPack.setVec4( "cellCtRect", 0.0f, 0.0f, gw, gh );
		psPack.setInt( "cellCtRed", 0 );
	}
	psPack.setBool( "wwDecalGbufOn", dgHere );
	if ( dgHere )
		psPack.setVec4( "wwDecalGbufRect", 0.0f, 0.0f, gw, gh );
	psPack.setVec4( "volRect", 0.0f, 0.0f, invW, invH );
	psPack.setBool( "fogOn", g.fogOn );
	psPack.setFloat( "fogUnit", g.fogUnit );
	for ( int k = 0; k < 6; k++ ) {
		psPack.setVec4Arr( "fogK", k,
			g.fogK[k * 4 + 0], g.fogK[k * 4 + 1], g.fogK[k * 4 + 2], g.fogK[k * 4 + 3] );
	}
	psPack.setVec4( "fogSun", g.fogSun[0], g.fogSun[1], g.fogSun[2], g.fogSun[3] );
	psPack.setVec4( "fogSunColour", g.fogSunColour[0], g.fogSunColour[1], g.fogSunColour[2], g.fogSunColour[3] );
	psPack.setBool( "volOn", g.volOn );
	psPack.setBool( "volFarClamp", g.volFarClamp );
	psPack.setVec4( "volSlices", g.volSlices[0], g.volSlices[1], g.volSlices[2], g.volSlices[3] );
	psPack.setVec4( "volFar", g.volFar[0], g.volFar[1], g.volFar[2], g.volFar[3] );
	psPack.setVec4( "volPack", g.volPack[0], g.volPack[1], g.volPack[2], g.volPack[3] );
	psPack.setVec4( "volPackDims", g.volPackDims[0], g.volPackDims[1], g.volPackDims[2], g.volPackDims[3] );
	psPack.setVec4( "volAirMed", g.volAirMed[0], g.volAirMed[1], g.volAirMed[2], g.volAirMed[3] );
	psPack.setVec4( "volAirLayer", g.volAirLayer[0], g.volAirLayer[1], g.volAirLayer[2], g.volAirLayer[3] );
	psPack.setVec4( "volAirGround", g.volAirGround[0], g.volAirGround[1], g.volAirGround[2], g.volAirGround[3] );
	psPack.setInt( "volAirFlags", g.volAirFlags );
	psPack.setInt( "volProbe", g.volProbe );
	psPack.setInt( "volFogBlend", g.volFogBlend );
	psPack.setVec4( "atAp", g.atApOn ? 1.0f : 0.0f, g.atApMaxKm, g.atApOn ? g.atApKmPerView : 0.0f,
		g.atApOn ? float( std::max( g.atApN, 1 ) ) : 1.0f );
	psPack.setVec4( "atApProj", g.atApProj[0], g.atApProj[1], g.atApProj[2], g.atApProj[3] );
	psPack.setFloat( "atApDouble", g.atApDouble );
	psPack.setInt( "atApSkyRule", g.atApSkyRule );
	psPack.setInt( "cellProbe", probeMode );
	psPack.setFloat( "cellProbeGain", 1.0f );

	vsPack.setFloat( "farSwayAmp", g.farSwayAmp );
	vsPack.setFloat( "farSwayTime", g.farSwayTime );
	vsPack.setVec4( "farSwayBlock", g.farSwayBlock[0], g.farSwayBlock[1], g.farSwayBlock[2], g.farSwayBlock[3] );
}

void emitCellShape( Scene * scene, Shape * sh,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const WwVkCellFrameGlobals & fg,
	const DirectAlphaState & ast, int twin, bool rtVariant, int probeMode, std::uint32_t stencilRef, std::uint32_t stencilWriteMask, std::string & why )
{
	// Run exact Cell View frustum / Previs / distance culling BEFORE touching VRAM or descriptors!
	std::vector<std::uint32_t> cullRanges;
	const bool culled = wwCellCullCamera( scene, sh, sh->id(), std::int64_t( sh->triangles.size() ), cullRanges );
	if ( culled && cullRanges.empty() )
		return;

	const std::uint64_t meshHandle = uploadShapeMesh( sh, false, why );
	if ( meshHandle == 0u )
		return;

	const DirectTwinLayout & lay = cellLayoutForTwin( twin, rtVariant );
	if ( !lay.valid )
		return;

	LoosePacker vsPack( lay.vsMembers, lay.vsIndex, lay.vsBytes );
	LoosePacker psPack( lay.psMembers, lay.psIndex, lay.psBytes );

	const Transform mvTrans = sh->viewTrans();
	vsPack.setMat4( "modelViewMatrix", mvTrans.toMatrix4() );
	vsPack.setMat3( "normalMatrix", mvTrans.rotation );
	psPack.setMat3( "normalMatrix", mvTrans.rotation );

	std::vector<FloatVector4> bonePalette;
	if ( sh->wwGpuSkinned() ) {
		const auto & src = sh->wwBoneTransforms();
		bonePalette.resize( 256u * 3u, FloatVector4( 0.0f ) );
		for ( std::size_t bi = 0; bi < 256u; bi++ ) {
			bonePalette[bi * 3u + 0u] = FloatVector4( 1.0f, 0.0f, 0.0f, 0.0f );
			bonePalette[bi * 3u + 1u] = FloatVector4( 0.0f, 1.0f, 0.0f, 0.0f );
			bonePalette[bi * 3u + 2u] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
		}
		const std::size_t copyVecs = std::min<std::size_t>( src.size(), 256u * 3u );
		if ( copyVecs > 0 )
			std::memcpy( bonePalette.data(), src.data(), copyVecs * sizeof( FloatVector4 ) );
	}

	WwVkPresent::DirectDraw d;
	d.twin = twin;
	d.rtVariant = rtVariant;
	d.meshHandle = meshHandle;
	d.firstIndex = 0u;
	d.indexCount = std::uint32_t( sh->triangles.size() ) * 3u;
	d.globalUbo = &globalUbo;
	d.globalBytes = sizeof( globalUbo );
	if ( !bonePalette.empty() ) {
		d.boneUbo = bonePalette.data();
		d.boneBytes = bonePalette.size() * sizeof( FloatVector4 );
	}
	d.twoSided = ast.twoSided;
	d.depthTest = ast.depthTest;
	d.depthWrite = ( probeMode == 20 ) ? true : ( probeMode == 60 ) ? false : ast.depthWrite;
	d.depthFunc = ( probeMode == 60 ) ? 3u : ast.depthFunc;
	d.depthBias = ast.depthBias;
	if ( stencilWriteMask != 0u ) {
		d.stencilTest = true;
		d.stencilRef = stencilRef;
		d.stencilWriteMask = stencilWriteMask;
		d.stencilCompareMask = 0xFFu;
		d.stencilCompareOp = 7u; // VK_COMPARE_OP_ALWAYS
		d.stencilPassOp = 2u;    // VK_STENCIL_OP_REPLACE
	}
	d.blendOn = ( probeMode == 20 || probeMode == 60 ) ? false : ast.blendOn;
	d.srcColor = ast.srcColor;
	d.dstColor = ast.dstColor;
	d.srcAlpha = ast.srcAlpha;
	d.dstAlpha = ast.dstAlpha;
	d.useBlendConst = ast.useBlendConst;
	std::memcpy( d.blendConst, ast.blendConst, sizeof( d.blendConst ) );
	d.wireframe = false;

	const NifModel * nif = scene->nifModel;
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	const std::uint8_t defClamp = sp ? clampModeByte( sp->clampMode ) : 3u;

	auto addTex = [&]( const char * name, const QString & path, std::uint8_t clamp, bool cube = false ) -> bool {
		const std::uint64_t h = directTexForPath( nif, path, cube );
		if ( h != 0u ) {
			d.textures.push_back( WwVkPresent::DirectTexBind{ name, h, clamp } );
			return true;
		}
		return false;
	};

	const int matTwin = ( twin == 5 || twin == 6 ) ? 4 : twin;
	const FloatVector4 vco = computeVertexColorOverride( scene, sh, sp, matTwin );
	vsPack.setVec4( "vertexColorOverride", vco[0], vco[1], vco[2], vco[3] );
	psPack.setVec4( "vertexColorOverride", vco[0], vco[1], vco[2], vco[3] );
	psPack.setInt( "alphaFlags", ast.alphaFlags );
	psPack.setFloat( "alphaThreshold", ast.alphaThreshold );
	psPack.setBool( "doubleSided", ast.twoSided );

	const bool isDecal = ( twin == 8 || twin == 10 || sh->wwSurfaceDecal() );
	stampCellFrameUniforms( vsPack, psPack, scene, fg, probeMode, ast.blendOn, isDecal );

	// Per-shape Cell View parity flags (renderer.cpp:2547-2598, bsshape.cpp:769)
	const Material * shapeMat = ( sp && sp->getMaterial() && sp->getMaterial()->isValid() ) ? sp->getMaterial() : nullptr;
	const bool ssrMatFlag = shapeMat && shapeMat->isShaderMaterial() && shapeMat->hasEnvironmentMapping()
		&& ( ( shapeMat->commonShaderFlags1() & 0x0040U ) != 0U );
	psPack.setBool( "cellSsrMat", ssrMatFlag );
	psPack.setBool( "landSplat", scene && wwCellLandIs( scene->nifModel, sh->id() ) );
	psPack.setInt( "landSplatDbg", 0 );
	psPack.setFloat( "wwMipBias", wwTaa2MipBias() );
	if ( shapeMat && shapeMat->hasAlphaBlend() && ( !scene || scene->hasOption( Scene::DoBlending ) )
		&& shapeMat->alphaSourceBlend() == 4u ) {
		const int mulMode = shapeMat->alphaDestinationBlend() == 1u ? 1 : shapeMat->alphaDestinationBlend() == 2u ? 2 : 0;
		psPack.setInt( "wwMulDecal", mulMode );
	}
	if ( scene ) {
		float pomSc = 0.0f, pomSteps = 0.0f;
		if ( wwLookOn( WwLook::DecalParallax ) && wwCellDecalPomFor( scene->nifModel, sh->id(), pomSc, pomSteps ) )
			psPack.setVec2( "wwDecalPom", pomSc, pomSteps );
		if ( wwCellDecalAngleFor( scene->nifModel, sh->id() ) ) {
			psPack.setBool( "wwDecalAngle", true );
			psPack.setBool( "wwDecalMapped", wwCellDecalMappedFor( scene->nifModel, sh->id() ) );
			vsPack.setVec4( "vertexColorOverride", 0.0f, 0.0f, 0.0f, 0.0f );
			psPack.setVec4( "vertexColorOverride", 0.0f, 0.0f, 0.0f, 0.0f );
		}
	}

	const bool doLight = !scene || scene->hasOption( Scene::DoLighting );
	const bool doSpec = !scene || scene->hasOption( Scene::DoSpecular );
	const bool doGlow = !scene || scene->hasOption( Scene::DoGlow );

	if ( sp && ( twin == 5 || twin == 6 ) ) {
		const PbrmMaterial & m = sp->pbrm;
		if ( m.baseColor.enabled && !m.baseColor.lookupPath.isEmpty() )
			addTex( "BaseMap", m.baseColor.lookupPath, defClamp );
		if ( m.normal.enabled && !m.normal.lookupPath.isEmpty() )
			addTex( "NormalMap", m.normal.lookupPath, defClamp );
		if ( m.rmaos.enabled && !m.rmaos.lookupPath.isEmpty() )
			addTex( "RmaosMap", m.rmaos.lookupPath, defClamp );
		if ( m.emissive.enabled && !m.emissive.lookupPath.isEmpty() )
			addTex( "EmissiveMap", m.emissive.lookupPath, defClamp );
		if ( m.specularColor.enabled && !m.specularColor.lookupPath.isEmpty() )
			addTex( "SpecColorMap", m.specularColor.lookupPath, defClamp );
		if ( m.tintMask.enabled && !m.tintMask.lookupPath.isEmpty() )
			addTex( "TintMaskMap", m.tintMask.lookupPath, defClamp );

		psPack.setInt( "pbrFeatures", std::int32_t( m.features ) );
		psPack.setBool( "pbrSpecV6", true );
		psPack.setFloat( "pbrSpecWeight", m.specularWeight );
		psPack.setFloat( "pbrF0", std::min( pbrmIorF0( m.specularIor ), 1.0f ) );
		psPack.setVec3( "pbrSpecTint", srgbToLinearScalar( m.specularTint[0] ),
			srgbToLinearScalar( m.specularTint[1] ), srgbToLinearScalar( m.specularTint[2] ) );
		psPack.setFloat( "pbrIorMax", m.specularIorMax );
		psPack.setFloat( "pbrDiffuseRoughness", m.diffuseRoughness );
		psPack.setVec3( "pbrBaseColor", m.baseColorRGB[0], m.baseColorRGB[1], m.baseColorRGB[2] );
		psPack.setFloat( "pbrOpacity", m.opacity );
		psPack.setFloat( "pbrRoughness", m.roughness );
		psPack.setFloat( "pbrMetallic", m.metallic );
		psPack.setFloat( "pbrAo", m.ao );
		psPack.setFloat( "pbrNormalStrength", m.normalStrength );
		psPack.setBool( "hasHlodBentNormalBA", m.hlodBentNormalInNormalBA );
		psPack.setVec3( "pbrEmissiveColor", m.emissiveRGB[0], m.emissiveRGB[1], m.emissiveRGB[2] );
		psPack.setFloat( "pbrEmissiveIntensity", m.emissiveIntensity );
		psPack.setFloat( "pbrEmissiveMask", m.emissiveMask );
		psPack.setBool( "pbrEmissiveMapColor", !m.overrideEmissiveColor );
		psPack.setBool( "pbrEmissiveMapMask", !m.overrideEmissiveMask );
		psPack.setInt( "pbrComposition", std::clamp( m.composition, 0, 7 ) );
		psPack.setFloat( "pbrGlobalOpacity", m.globalOpacity );
		psPack.setFloat( "pbrAlphaThreshold", m.alphaThreshold );
		psPack.setBool( "pbrAlphaConst", m.alphaSourceConstant );
		psPack.setBool( "baseIsSrgbTex", false );
		psPack.setBool( "emissiveIsSrgbTex", false );
		psPack.setBool( "specIsSrgbTex", false );
		psPack.setVec2( "uvScale", sp->uvScale.x, sp->uvScale.y );
		psPack.setVec2( "uvOffset", sp->uvOffset.x, sp->uvOffset.y );
		const auto * lsp = sh->wwLightingShader();
		psPack.setFloat( "alpha", lsp ? lsp->alpha : 1.0f );
	} else if ( const auto * lsp = sh->wwLightingShader() ) {
		auto * lspMut = const_cast<BSLightingShaderProperty *>( lsp );
		addTex( "BaseMap", lsp->fileName( 0 ), defClamp );
		addTex( "NormalMap", lsp->fileName( 1 ), defClamp );
		if ( lsp->hasGlowMap )
			addTex( "GlowMap", lsp->fileName( 2 ), defClamp );
		if ( lsp->bsVersion >= 155u )
			addTex( "LightMask", lsp->fileName( 2 ), defClamp );
		if ( lsp->greyscaleColor )
			addTex( "GreyscaleMap", lsp->fileName( 3 ), 0u );
		if ( lsp->hasDetailMask )
			addTex( "DetailMask", lsp->fileName( 3 ), defClamp );
		if ( lsp->hasHeightMap )
			addTex( "HeightMap", lsp->fileName( 3 ), defClamp );
		const QString ownCubePath = lsp->fileName( 4 );
		QString cubePath = ownCubePath;
		bool ownCube = false;
		std::uint64_t cubeHandle = 0u;
		if ( !ownCubePath.isEmpty() ) {
			cubeHandle = directTexForPath( nif, ownCubePath, true );
			ownCube = ( cubeHandle != 0u );
		}
		if ( cubeHandle == 0u && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 130u ) ) {
			cubePath = defaultCubePathFor( lsp->bsVersion );
			if ( !cubePath.isEmpty() )
				cubeHandle = directTexForPath( nif, cubePath, true );
		}
		const bool hasCube = ( cubeHandle != 0u );
		if ( hasCube )
			d.textures.push_back( WwVkPresent::DirectTexBind{ "CubeMap", cubeHandle, 0u } );
		if ( lsp->useEnvironmentMask )
			addTex( "EnvironmentMap", lsp->fileName( 5 ), defClamp );
		if ( lsp->hasTintMask )
			addTex( "TintMask", lsp->fileName( 6 ), defClamp );
		if ( lsp->hasMultiLayerParallax )
			addTex( "InnerMap", lsp->fileName( 6 ), defClamp );
		addTex( "SpecularMap", lsp->fileName( 7 ), defClamp );
		if ( lsp->hasBacklight )
			addTex( "BacklightMap", lsp->fileName( 7 ), defClamp );

		const bool useMaterialTint = !scene || scene->hasOption( Scene::DoMaterialTint );
		const bool useDetailTextures = !scene || scene->hasOption( Scene::DoDetailTextures );
		const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
		const bool doCube = doLight && ( !scene || scene->hasOption( Scene::DoCubeMapping ) );
		const bool doParallax = !scene || scene->hasOption( Scene::DoParallax );
		const bool doGloss = !scene || scene->hasOption( Scene::DoGloss );

		psPack.setVec2( "uvScale", lsp->uvScale.x, lsp->uvScale.y );
		psPack.setVec2( "uvOffset", lsp->uvOffset.x, lsp->uvOffset.y );
		psPack.setBool( "hasModelSpaceNormals", doNormal && lspMut->hasSF1( ShaderFlags::SLSF1_Model_Space_Normals ) );
		psPack.setBool( "hasGlowMap", lsp->hasGlowMap );
		psPack.setBool( "hasEmit", lsp->hasEmittance );
		psPack.setBool( "hasSoftlight", lsp->hasSoftlight );
		psPack.setBool( "hasBacklight", lsp->hasBacklight );
		psPack.setBool( "hasRimlight", lsp->hasRimlight );
		psPack.setBool( "hasTintColor", lsp->hasTintColor && useMaterialTint );
		psPack.setBool( "hasDetailMask", lsp->hasDetailMask && useDetailTextures );
		psPack.setBool( "hasTintMask", lsp->hasTintMask && useMaterialTint );
		psPack.setBool( "hasCubeMap", hasCube && doCube && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 151u ) );
		psPack.setBool( "hasCubeMask", lsp->useEnvironmentMask );
		psPack.setBool( "hasEnvMask", lsp->useEnvironmentMask );
		psPack.setBool( "hasSpecularMap", lsp->hasSpecularMap );
		psPack.setBool( "hasHeightMap", lsp->hasHeightMap && doParallax );
		psPack.setBool( "greyscaleColor", lsp->greyscaleColor && useMaterialTint );
		psPack.setBool( "useGloss", doGloss );
		psPack.setVec3( "specColor", lsp->specularColor.red(), lsp->specularColor.green(), lsp->specularColor.blue() );
		psPack.setFloat( "specGlossiness", lsp->specularGloss );
		psPack.setFloat( "specStrength", ( doSpec && doLight ) ? lsp->specularStrength : 0.0f );
		psPack.setFloat( "fresnelPower", lsp->fresnelPower );
		psPack.setFloat( "paletteScale", lsp->paletteScale );
		psPack.setFloat( "subsurfaceRolloff", lsp->lightingEffect1 );
		psPack.setFloat( "rimPower", lsp->rimPower );
		psPack.setFloat( "backlightPower", lsp->hasBacklight ? lsp->backlightPower : 0.0f );
		psPack.setFloat( "lightingEffect1", lsp->lightingEffect1 );
		psPack.setFloat( "lightingEffect2", lsp->lightingEffect2 );
		float xemi[3];
		if ( scene && wwCellXemiFor( scene->nifModel, sh->id(), xemi ) )
			psPack.setVec3( "glowColor", xemi[0], xemi[1], xemi[2] );
		else
			psPack.setVec3( "glowColor", lsp->emissiveColor.red(), lsp->emissiveColor.green(), lsp->emissiveColor.blue() );
		const float effGlow = ( doGlow && doLight && ( lsp->hasEmittance || lsp->bsVersion >= 151u ) ) ? lsp->emissiveMult : 0.0f;
		psPack.setFloat( "glowMult", effGlow );
		if ( lsp->hasTintColor && useMaterialTint )
			psPack.setVec3( "tintColor", lsp->tintColor.red(), lsp->tintColor.green(), lsp->tintColor.blue() );
		psPack.setFloat( "envReflection", lsp->bsVersion < 151u ? lsp->environmentReflection : 1.0f );
		{
			// renderer.cpp:2887 (CUBE1): cellCubeMat enables interior/exterior own-cubemap reflections
			const bool specOn = ( shapeMat && shapeMat->isShaderMaterial() )
				? static_cast<const ShaderMaterial *>( shapeMat )->specularEnabled()
				: lspMut->hasSF1( ShaderFlags::SLSF1_Specular );
			const float decodeMode = ownCube ? ( directTexIsSrgb( cubeHandle ) ? 3.0f : 1.0f ) : 0.0f;
			psPack.setVec4( "cellCubeMat", ( specOn && doSpec && doLight ) ? lsp->specularStrength : 0.0f,
				lsp->specularGloss, decodeMode, 0.0f );
		}
		psPack.setFloat( "alpha", lsp->alpha );
		psPack.setBool( "editorBrdf", scene && scene->editorBrdf );
		psPack.setBool( "lodTreeAnim", sh->wwTreeAnim() );
		vsPack.setBool( "lodTreeAnim", sh->wwTreeAnim() );
		const bool doRefr = probeMode == 0 && lsp->hasRefraction && scene && scene->showRefraction && !scene->selecting;
		psPack.setBool( "doRefraction", doRefr );
		if ( doRefr ) {
			d.needsRefractionCopy = true;
			psPack.setFloat( "refractionStrength", lsp->refractionStrength );
		}
		if ( lsp->hasMultiLayerParallax && useDetailTextures ) {
			psPack.setVec2( "innerScale", lsp->innerTextureScale.x, lsp->innerTextureScale.y );
			psPack.setFloat( "innerThickness", lsp->innerThickness );
			psPack.setFloat( "outerRefraction", lsp->outerRefractionStrength );
			psPack.setFloat( "outerReflection", lsp->outerReflectionStrength );
		}
	} else if ( const auto * esp = dynamic_cast<const BSEffectShaderProperty *>( sp ) ) {
		const bool hasSrc = esp->hasSourceTexture && addTex( "BaseMap", esp->fileName( 0 ), defClamp );
		const bool hasGs = esp->hasGreyscaleMap && addTex( "GreyscaleMap", esp->fileName( 1 ), 0u );
		QString cubePath = esp->fileName( 2 );
		if ( cubePath.isEmpty() && esp->hasEnvironmentMap )
			cubePath = defaultCubePathFor( esp->bsVersion );
		const bool hasCube = esp->hasEnvironmentMap && !cubePath.isEmpty() && addTex( "CubeMap", cubePath, 0u, true );
		const bool hasNrm = esp->hasNormalMap && addTex( "NormalMap", esp->fileName( 3 ), defClamp );
		const bool hasEnvM = esp->hasEnvironmentMask && addTex( "SpecularMap", esp->fileName( 4 ), defClamp );
		const bool useMaterialTint = !scene || scene->hasOption( Scene::DoMaterialTint );
		const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
		const bool doCube = doLight && ( !scene || scene->hasOption( Scene::DoCubeMapping ) );
		const WwFxEnvMask envMaskMode = wwFxEnvMaskRule( std::getenv( "WW_FX_ENVMASK_RED" ) );
		const bool envNormAlpha = wwFxEnvNormalAlphaRule( std::getenv( "WW_FX_NORMALA_RED" ) );
		const float effRefl = ( esp->hasEnvironmentMap && doCube && envMaskMode != WwFxEnvMask::None )
			? esp->environmentReflection : 0.0f;

		psPack.setVec2( "uvScale", esp->uvScale.x, esp->uvScale.y );
		psPack.setVec2( "uvOffset", esp->uvOffset.x, esp->uvOffset.y );
		psPack.setBool( "hasSourceTexture", esp->hasSourceTexture && hasSrc );
		psPack.setBool( "hasGreyscaleMap", esp->hasGreyscaleMap && hasGs );
		psPack.setBool( "hasCubeMap", esp->hasEnvironmentMap && hasCube );
		psPack.setBool( "hasNormalMap", esp->hasNormalMap && doNormal && hasNrm );
		psPack.setBool( "hasEnvMask", esp->hasEnvironmentMask && hasEnvM );
		psPack.setBool( "greyscaleAlpha", esp->greyscaleAlpha );
		psPack.setBool( "greyscaleColor", esp->greyscaleColor && useMaterialTint );
		psPack.setBool( "useFalloff", esp->useFalloff );
		psPack.setBool( "hasRGBFalloff", esp->hasRGBFalloff );
		psPack.setBool( "hasWeaponBlood", esp->hasWeaponBlood );
		psPack.setVec4( "glowColor", esp->emissiveColor.red(), esp->emissiveColor.green(),
			esp->emissiveColor.blue(), esp->emissiveColor.alpha() );
		psPack.setFloat( "glowMult", doGlow ? esp->emissiveMult : 0.0f );
		psPack.setVec4( "falloffParams", esp->falloff.startAngle, esp->falloff.stopAngle,
			esp->falloff.startOpacity, esp->falloff.stopOpacity );
		psPack.setFloat( "falloffDepth", esp->falloff.softDepth );
		psPack.setFloat( "lightingInfluence", esp->lightingInfluence );
		psPack.setFloat( "envReflection", effRefl );
		psPack.setBool( "envMaskR", envMaskMode == WwFxEnvMask::R );
		psPack.setBool( "envNormalAlphaRed", !envNormAlpha );
		psPack.setFloat( "fLumEmittance", esp->lumEmittance );
		psPack.setFloat( "alpha", esp->getAlpha() );
	} else if ( twin == 15 ) {
		if ( const auto * tp = sh->findProperty<TexturingProperty>() ) {
			const QString basePath = tp->fileName( 0 );
			if ( !basePath.isEmpty() && addTex( "textureUnits[0]", basePath, 3u ) ) {
				psPack.setVec2( "textures[0].uvCenter", 0.5f, 0.5f );
				psPack.setVec2( "textures[0].uvScale", 1.0f, 1.0f );
				psPack.setVec2( "textures[0].uvOffset", 0.0f, 0.0f );
				psPack.setFloat( "textures[0].uvRotation", 0.0f );
				psPack.setInt( "textures[0].coordSet", 0 );
				psPack.setInt( "textures[0].textureUnit", 1 );
			}
		}
	}

	d.vsLooseUbo = vsPack.buf.empty() ? nullptr : vsPack.buf.data();
	d.vsLooseBytes = vsPack.buf.size();
	d.looseUbo = psPack.buf.empty() ? nullptr : psPack.buf.data();
	d.looseBytes = psPack.buf.size();

	if ( culled ) {
		for ( std::size_t k = 0; k + 1 < cullRanges.size(); k += 2 ) {
			if ( cullRanges[k + 1] == 0u )
				continue;
			d.firstIndex = cullRanges[k] * 3u;
			d.indexCount = cullRanges[k + 1] * 3u;
			WwVkPresent::directDraw( d );
		}
	} else {
		WwVkPresent::directDraw( d );
	}
}

void drawCellWaterShapesNative( Scene * scene, const std::vector<Shape *> & waterShapes,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const WwVkCellFrameGlobals & fg )
{
	if ( waterShapes.empty() )
		return;
	bool drewFirst = false;
	for ( Shape * sh : waterShapes ) {
		if ( !sh || sh->verts.isEmpty() || sh->triangles.isEmpty() )
			continue;
		const float * attrs[10] = {};
		sh->wwVertexAttrs( attrs );
		if ( !attrs[0] )
			continue;
		WwWaterNativeDraw wd;
		wd.reuseSceneSnapshot = drewFirst;
		wd.posPtr = attrs[0];
		wd.posBytes = static_cast<long long>( sh->verts.size() ) * 12LL;
		if ( attrs[2] ) {
			wd.normPtr = attrs[2];
			wd.normBytes = static_cast<long long>( sh->verts.size() ) * 12LL;
		}
		if ( attrs[7] ) {
			wd.uvPtr = attrs[7];
			wd.uvBytes = static_cast<long long>( sh->verts.size() ) * 8LL;
		}
		wd.idxPtr = sh->triangles.constData();
		wd.idxBytes = static_cast<long long>( sh->triangles.size() ) * 6LL;
		wd.indexCount = int( sh->triangles.size() ) * 3;
		wd.baseVertex = 0;
		wd.globalUboPtr = &globalUbo;
		wd.globalUboBytes = static_cast<long long>( sizeof( globalUbo ) );
		wd.shadowUboPtr = fg.shadowFrameUbo;
		wd.shadowUboBytes = static_cast<long long>( fg.shadowFrameBytes );
		const Transform mv = sh->viewTrans();
		const Matrix4 mvM = mv.toMatrix4();
		std::memcpy( wd.modelView, mvM.data(), sizeof( wd.modelView ) );
		std::memcpy( wd.normalMat, mv.rotation.data(), sizeof( wd.normalMat ) );
		wd.ssrRawKey = fg.ssrRawKey;
		wd.ssrFinKey = fg.ssrKey;
		QString noisePaths[3];
		if ( wwCellWaterNoisePaths( scene->nifModel, sh->id(), noisePaths ) ) {
			for ( int k = 0; k < 3; k++ ) {
				const QString np = noisePaths[k].isEmpty() ? QStringLiteral( "#FF8080FF" ) : noisePaths[k];
				wd.noiseTex[k] = directTexForPath( scene->nifModel, np );
			}
		} else {
			const std::uint64_t flatH = directTexForPath( scene->nifModel, QStringLiteral( "#FF8080FF" ) );
			wd.noiseTex[0] = wd.noiseTex[1] = wd.noiseTex[2] = flatH;
		}
		wd.frameGlobals = &fg;
		if ( wwCellWaterNativeDraw( scene, sh->id(), wd ) )
			drewFirst = true;
	}
}

}  // namespace

void wwVkCellSetFrameContext( const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const WwVkCellFrameGlobals & globals )
{
	CellSceneCtx & C = cellSceneCtx();
	C.globalUbo = globalUbo;
	C.globals = globals;
	C.valid = true;
}

WwVkCellFrameGlobals & wwVkCellFrameGlobals()
{
	return cellSceneCtx().globals;
}

bool wwVkCellRenderGbuf( Scene * scene, std::uintptr_t gbufKey, std::uintptr_t gbufDepthKey, int w, int h, std::string & why )
{
	if ( !scene || !scene->nifModel ) {
		why = "wwVkCellRenderGbuf: no active scene";
		return false;
	}
	const CellSceneCtx & C = cellSceneCtx();
	if ( !C.valid ) {
		why = "wwVkCellRenderGbuf: frame context not initialized";
		return false;
	}
	static std::uint64_t sCellSeenGen = 0u;
	const std::uint64_t curGen = WwVkPresent::directCacheGen();
	if ( curGen != sCellSeenGen ) {
		directTexPathCache().clear();
		directTexSrgbCache().clear();
		directMeshHandleCache().clear();
		sCellSeenGen = curGen;
	}

	CellCollectedLists lists;
	for ( Node * root : scene->roots.list() )
		walkCellNode( scene, root, false, true, false, false, lists );

	if ( !WwVkPresent::directBeginGbuf( gbufKey, gbufDepthKey, w, h, C.globals.ssrPrevStencil, why, true ) )
		return false;

	for ( const CellCollectedLists::ShapeItem & it : lists.opaque ) {
		if ( it.twin == 7 || it.twin == 8 || it.twin == 10 )
			continue;  // skip effects/decals in opaque G-buffer pass
		emitCellShape( scene, it.sh, C.globalUbo, C.globals, it.ast, it.twin, false, 20, 0u, 0u, why );
	}

	return WwVkPresent::directEnd( why );
}

bool wwVkCellRenderSsrScene( Scene * scene, std::uintptr_t sceneKey, std::uintptr_t depthKey, int w, int h, std::string & why )
{
	if ( !scene || !scene->nifModel ) {
		why = "wwVkCellRenderSsrScene: no active scene";
		return false;
	}
	const CellSceneCtx & C = cellSceneCtx();
	if ( !C.valid ) {
		why = "wwVkCellRenderSsrScene: frame context not initialized";
		return false;
	}
	CellCollectedLists lists;
	for ( Node * root : scene->roots.list() )
		walkCellNode( scene, root, C.globals.csmOn, true, false, false, lists );

	pushCellFrameGlobalsToDirect( C.globals );
	if ( !WwVkPresent::directBeginGbuf( sceneKey, depthKey, w, h, false, why, false ) ) {
		WwVkPresent::directClearFrameGlobals();
		return false;
	}
	for ( const CellCollectedLists::ShapeItem & it : lists.opaque ) {
		if ( it.twin == 7 || it.twin == 8 || it.twin == 10 )
			continue;
		emitCellShape( scene, it.sh, C.globalUbo, C.globals, it.ast, it.twin, false, 60, 0u, 0u, why );
	}
	const bool ok = WwVkPresent::directEnd( why );
	WwVkPresent::directClearFrameGlobals();
	return ok;
}

bool wwVkCellPaintNearGeometry( Scene * scene, bool opaquePass, bool blendedPass, bool hdrTarget, const float clearRgba[4], std::string & why )
{
	if ( !scene || !scene->nifModel ) {
		why = "wwVkCellPaintNearGeometry: no active scene";
		return false;
	}
	const CellSceneCtx & C = cellSceneCtx();
	if ( !C.valid ) {
		why = "wwVkCellPaintNearGeometry: frame context not initialized";
		return false;
	}
	static std::uint64_t sCellSeenGen = 0u;
	const std::uint64_t curGen = WwVkPresent::directCacheGen();
	if ( curGen != sCellSeenGen ) {
		directTexPathCache().clear();
		directTexSrgbCache().clear();
		directMeshHandleCache().clear();
		sCellSeenGen = curGen;
	}

	CellCollectedLists lists;
	for ( Node * root : scene->roots.list() )
		walkCellNode( scene, root, C.globals.csmOn, opaquePass, blendedPass, false, lists );

	if ( blendedPass ) {
		// glscene.cpp:822-875 (FXD1): decals draw first; stable_sort preserves welded cell bucket order
		std::stable_sort( lists.blended.begin(), lists.blended.end(),
			[]( const CellCollectedLists::ShapeItem & a, const CellCollectedLists::ShapeItem & b ) {
				const bool da = a.sh->wwDecalDrawsFirst();
				const bool db = b.sh->wwDecalDrawsFirst();
				if ( da != db )
					return da;
				return a.sh->viewTrans().translation[2] < b.sh->viewTrans().translation[2];
			} );
	}

	pushCellFrameGlobalsToDirect( C.globals );

	const float zeroClear[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	const float * useClear = clearRgba ? clearRgba : zeroClear;
	const bool begun = hdrTarget
		? WwVkPresent::directBeginHdr( false, zeroClear, why )
		: WwVkPresent::directBegin( useClear, why, clearRgba != nullptr );
	if ( !begun ) {
		WwVkPresent::directClearFrameGlobals();
		return false;
	}

	auto cellStencilRef = []( int twin ) -> std::uint32_t {
		// renderer.cpp:1028-1031: 1 = linear cell program or cell effect; 2 = non-cell sRGB program
		const bool isCellLin = ( twin == 2 || twin == 3 || twin == 5 || twin == 6 || twin == 7 || twin == 8 || twin == 10 );
		return isCellLin ? 1u : 2u;
	};
	const std::uint32_t stMask = hdrTarget ? 0x03u : 0u;

	if ( opaquePass ) {
		for ( const CellCollectedLists::ShapeItem & it : lists.opaque )
			emitCellShape( scene, it.sh, C.globalUbo, C.globals, it.ast, it.twin, C.globals.rtGiOn, 0,
				hdrTarget ? cellStencilRef( it.twin ) : 0u, stMask, why );
	}
	if ( blendedPass ) {
		for ( const CellCollectedLists::ShapeItem & it : lists.blended ) {
			emitCellShape( scene, it.sh, C.globalUbo, C.globals, it.ast, it.twin, C.globals.rtGiOn, 0,
				hdrTarget ? cellStencilRef( it.twin ) : 0u, stMask, why );
		}
		for ( Particles * p : lists.particles )
			emitDirectParticles( scene, p, C.globalUbo, why, hdrTarget, C.globals.cellFxUnlitK );
		const Matrix4 viewMat = scene->view.toMatrix4();
		for ( ProcLightningController * pl : lists.bolts )
			emitDirectBolt( scene, pl, viewMat, C.globalUbo, why, hdrTarget );
		scene->pendingBolts.clear();
	}

	const bool ok = WwVkPresent::directEnd( why );
	WwVkPresent::directClearFrameGlobals();
	return ok;
}

bool wwVkCellPaintScene( GLView * view, Scene * scene, const Matrix4 & proj, const Matrix4 & viewMat,
	const Vector3 & viewPos, const float clearRgba[4],
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, bool shView, bool dvView, std::string & why )
{
	( void ) viewMat;
	( void ) viewPos;
	if ( !scene || !scene->nifModel ) {
		why = "wwVkCellPaintScene: no active scene or NIF model";
		return false;
	}

	int vw = 0, vh = 0;
	if ( !WwVkPresent::viewSize( vw, vh ) || vw < 1 || vh < 1 ) {
		why = "wwVkCellPaintScene: no active Vulkan view size";
		return false;
	}

	// 1. Pre-geometry world & shadow/GI passes (0 GL when WwVkPresent::viewIsNative())
	if ( wwLookdevActive() ) {
		PassTime::Scope pt( PassTime::SunShadows );
		wwSunShadowPass( scene );
	}
	PassTime::begin( PassTime::CellShadows );
	wwCellShadowPass( scene );
	PassTime::end( PassTime::CellShadows );
	{
		PassTime::Zone wwZone( "probe sky" );
		probeSkyTick( scene, scene->nifModel, view );
	}
	{
		PassTime::Zone wwZone( "gi frame" );
		rtddgiCellFrame( scene );
	}

	// 2. Pack Cell View lights, DALC, clusters, lamp shadows, sun shadows & reflection probes
	WwVkCellFrameGlobals fg {};
	fg.viewW = vw;
	fg.viewH = vh;
	fg.isPersp = ( proj( 3, 3 ) != 1.0f );
	fg.projDiag[0] = proj( 0, 0 );
	fg.projDiag[1] = proj( 1, 1 );
	fg.projDiag[2] = proj( 2, 0 );
	fg.projDiag[3] = proj( 2, 1 );
	fg.ssrPrevStencil = wwCellSsrPrevStencil();
	WwCellLightsNative ln {};
	if ( wwCellLightsNativeUpdate( scene, ln ) ) {
		fg.cellLightsBufKey = ln.lightsBufKey;
		fg.cellFarSlotsBufKey = ln.farSlotsBufKey;
		fg.cellFarRecsBufKey = ln.farRecsBufKey;
		fg.cellLightCount = ln.lightCount;
		fg.cellOn = ln.cellOn;
		fg.cellInterior = ln.cellInterior;
		fg.cellHasDir = ln.cellHasDir;
		fg.cellHasDalc = ln.cellHasDalc;
		fg.cellExtDalc = ln.cellExtDalc;
		fg.cellIsOn = ln.cellIsOn;
		fg.cellIsLinear = ln.cellIsLinear;
		fg.cellIsLutOn = ln.cellIsLutOn;
		fg.cellIsVanCurve = ln.cellIsVanCurve;
		fg.cellIsExposure = ln.cellIsExposure;
		fg.cellIsE = ln.cellIsE;
		fg.cellIsAdapted = ln.cellIsAdapted;
		std::memcpy( fg.cellIsCine, ln.cellIsCine, sizeof( fg.cellIsCine ) );
		std::memcpy( fg.cellIsTint, ln.cellIsTint, sizeof( fg.cellIsTint ) );
		fg.cellIsRed = ln.cellIsRed;
		std::memcpy( fg.cellIsWbD, ln.cellIsWbD, sizeof( fg.cellIsWbD ) );
		fg.cellSunScale = ln.cellSunScale;
		fg.cellSkyVis = ln.cellSkyVis;
		fg.cellRed = ln.cellRed;
		fg.cellFxEmitK = ln.cellFxEmitK;
		fg.cellFxUnlitK = ln.cellFxUnlitK;
		std::memcpy( fg.cellLightPhys, ln.cellLightPhys, sizeof( fg.cellLightPhys ) );
		std::memcpy( fg.cellLightPhysB, ln.cellLightPhysB, sizeof( fg.cellLightPhysB ) );
		std::memcpy( fg.cellDirTo, ln.cellDirTo, sizeof( fg.cellDirTo ) );
		std::memcpy( fg.cellDirColor, ln.cellDirColor, sizeof( fg.cellDirColor ) );
		std::memcpy( fg.cellDalc, ln.cellDalc, sizeof( fg.cellDalc ) );
		std::memcpy( fg.cellCenter, ln.cellCenter, sizeof( fg.cellCenter ) );
		fg.fogOn = ln.fogOn;
		fg.fogUnit = ln.fogUnit;
		std::memcpy( fg.fogK, ln.fogK, sizeof( fg.fogK ) );
		std::memcpy( fg.fogSun, ln.fogSun, sizeof( fg.fogSun ) );
		std::memcpy( fg.fogSunColour, ln.fogSunColour, sizeof( fg.fogSunColour ) );
	}
	WwCellClusterNative cn {};
	if ( wwCellClusterNativeUpdate( scene, cn ) ) {
		fg.cellClusterBufKey = cn.bufKey;
		fg.cellClusterOn = cn.on;
		std::memcpy( fg.cellClusterDims, cn.dims, sizeof( fg.cellClusterDims ) );
		std::memcpy( fg.cellClusterOrigin, cn.origin, sizeof( fg.cellClusterOrigin ) );
		std::memcpy( fg.cellClusterDepth, cn.depth, sizeof( fg.cellClusterDepth ) );
		std::memcpy( fg.cellClusterLog, cn.log, sizeof( fg.cellClusterLog ) );
		fg.cellClusterBase = cn.base;
	}
	fg.cellShadowCubeKey = wwCellShadowCubeNativeKey( scene, fg.cellShadowOn, fg.cellShadowTexel );
	WwSunShadowNative sn {};
	if ( wwSunShadowNativeState( scene, sn ) ) {
		fg.csmOn = sn.csmOn;
		fg.csmMapKey = sn.csmMapKey;
		fg.ussOn = sn.ussOn;
		fg.ussCsmOn = sn.ussCsmOn;
		fg.ussContactOn = sn.ussContactOn;
		fg.ussTerrKey = sn.ussTerrKey;
		fg.ussContactKey = sn.ussContactKey;
		fg.shadowFrameUbo = sn.shadowFrameUbo;
		fg.shadowFrameBytes = sn.shadowFrameBytes;
	}
	fg.ussCloudKey = wwCloudShadowNativeKey();
	fg.ussCloudOn = ( fg.ussCloudKey != 0 );
	fg.cellSpecMapKey = wwCellReflProbeNativeKey( scene );
	CellFarGround::pass( scene );
	{
		const WwFarSway fs = wwCellFarLodSway( scene );
		fg.farSwayAmp = fs.amp;
		fg.farSwayTime = fs.time;
		std::memcpy( fg.farSwayBlock, fs.block, sizeof( fg.farSwayBlock ) );
	}
	wwVkCellSetFrameContext( globalUbo, fg );

	// 3. Screen-space pre-passes (AO G-buffer via wwVkCellRenderGbuf, ReSTIR, Ocean, SSR, Contact, SSGI, VolAir, ReflProbes)
	const bool cellPasses = !scene->selecting;
	PassTime::begin( PassTime::Obscurance );
	wwCellAoPass( scene, cellPasses );
	PassTime::end( PassTime::Obscurance );
	{
		PassTime::Zone wwZone( "restir" );
		rtddgiRestirPass( scene );
	}
	{
		PassTime::Zone wwZone( "restirgi" );
		rtddgiRestirGiPass( scene );
	}
	PassTime::begin( PassTime::Water );
	wwCellOceanPass( scene, cellPasses );
	PassTime::end( PassTime::Water );
	PassTime::begin( PassTime::Reflections );
	wwCellSsrPass( scene, cellPasses );
	PassTime::end( PassTime::Reflections );
	PassTime::begin( PassTime::Contact );
	wwContactShadowPass( scene );
	PassTime::end( PassTime::Contact );
	PassTime::begin( PassTime::Ssgi );
	wwCellSsgiPass( scene, cellPasses );
	PassTime::end( PassTime::Ssgi );

	// Pull AO/SSR/SSGI native keys so VolAir & near shading bind live outputs
	WwCellAoNativeKeys aoKeys {};
	if ( wwCellAoNativeKeys( scene, aoKeys ) ) {
		fg.gbufKey = aoKeys.gbufKey;
		fg.gbufDepthKey = aoKeys.depthKey;
		fg.gbufW = aoKeys.w;
		fg.gbufH = aoKeys.h;
		fg.aoKey = aoKeys.aoKey;
		fg.cellAoOn = ( aoKeys.aoKey != 0 );
		if ( aoKeys.ctKey ) {
			fg.ussContactKey = aoKeys.ctKey;
			fg.ussContactOn = true;
		}
		fg.aoDecalKey = aoKeys.decalKey ? aoKeys.decalKey : wwCellAoDecalNativeKey();
		fg.cellAoDecalOn = ( fg.aoDecalKey != 0 );
	}
	fg.ssgiKey = wwCellSsgiNativeKey( scene );
	fg.cellSsgiOn = ( fg.ssgiKey != 0 );
	WwCellSsrNativeKeys ssrKeys {};
	if ( wwCellSsrNativeKeys( scene, ssrKeys ) ) {
		fg.ssrKey = ssrKeys.finKey;
		fg.ssrRawKey = ssrKeys.rawKey;
		fg.cellSsrOn = ( ssrKeys.finKey != 0 );
	}

	PassTime::begin( PassTime::Air );
	wwVolAirPassNative( scene, &globalUbo, fg.shadowFrameUbo, fg.gbufDepthKey, cellPasses );
	PassTime::end( PassTime::Air );
	PassTime::begin( PassTime::ReflProbes );
	wwCellReflProbePass( scene, cellPasses );
	PassTime::end( PassTime::ReflProbes );
	fg.cellSpecMapKey = wwCellReflProbeNativeKey( scene );

	// 4. Always clear native view slot first so background/sky behind stencil-0 pixels is deterministic
	float bgClear[4] = { clearRgba[0], clearRgba[1], clearRgba[2], clearRgba[3] };
	if ( shView ) {
		bgClear[0] = bgClear[1] = bgClear[2] = 0.5f;
		bgClear[3] = 1.0f;
	} else if ( dvView ) {
		bgClear[0] = bgClear[1] = bgClear[2] = 0.0f;
		bgClear[3] = 1.0f;
	}
	{
		std::string clrWhy;
		if ( WwVkPresent::directBegin( bgClear, clrWhy ) )
			WwVkPresent::directEnd( clrWhy );
	}

	// 5. Sky/Atmosphere/Clouds backdrop (before HDR when !wwLookdevSkyLinearOn(), inside HDR when wwLookdevSkyLinearOn())
	const bool isPersp = ( proj( 3, 3 ) != 1.0f );
	const bool skyLinear = wwLookdevSkyLinearOn();
	if ( !skyLinear && wwLookdevActive() && isPersp && !shView && !dvView ) {
		PassTime::begin( PassTime::Background );
		wwLookdevDrawBackgroundNative( scene, &globalUbo, scene->view.rotation.data(), proj.data(), false );
		PassTime::end( PassTime::Background );
	}

	// 6. Begin native HDR linear frame (uses viewSamples() >= 1, never forced to 2!)
	PassTime::begin( PassTime::Background );
	const bool hdr = wwCellHdrBegin( scene );
	fg.hdrActive = hdr;
	fg.cellIsLinear = fg.cellIsOn && hdr;

	if ( hdr && skyLinear && wwLookdevActive() && isPersp && !shView && !dvView )
		wwLookdevDrawBackgroundNative( scene, &globalUbo, scene->view.rotation.data(), proj.data(), true );

	// Refresh Atmosphere AP / VolAir / WaterInfo / RainCover keys AFTER sky & air passes
	{
		const WwAtmoNativeKeys ak = wwAtmoNativeKeys();
		fg.atApKey = ak.apKey;
		fg.atApOn = ak.valid && ( ak.apKey != 0 ) && wwAtmoApActive();
		fg.atApN = std::max( ak.apN, 1 );
		fg.atApMaxKm = ak.apMaxKm;
		fg.atApKmPerView = ak.apKmPerView;
		fg.atApCamR = ak.apCamR;
		std::memcpy( fg.atApProj, ak.apProj, sizeof( fg.atApProj ) );
		fg.atApDouble = ak.apDouble;
		fg.atApSkyRule = ak.apSkyRule;
	}
	{
		const WwVolAirNativeKeys vk = wwVolAirNativeKeys( scene );
		WwVolAirShare vs {};
		if ( vk.on && wwVolAirShareOf( scene, vs ) && vs.on ) {
			fg.volOn = true;
			fg.volTexKey = vk.integKey ? vk.integKey : vs.integKey;
			fg.volTileKey = vk.tileKey;
			fg.volAirTerrKey = vk.terrKey;
			fg.volAirRainKey = vk.rainKey;
			fg.volAirNoiseKey = vk.noiseKey;
			fg.volFarClamp = vs.volFarClamp;
			std::memcpy( fg.volSlices, vs.volSlices, sizeof( fg.volSlices ) );
			std::memcpy( fg.volFar, vs.volFar, sizeof( fg.volFar ) );
			std::memcpy( fg.volPack, vs.volPack, sizeof( fg.volPack ) );
			std::memcpy( fg.volPackDims, vs.volPackDims, sizeof( fg.volPackDims ) );
			std::memcpy( fg.volAirMed, vs.volAirMed, sizeof( fg.volAirMed ) );
			std::memcpy( fg.volAirLayer, vs.volAirLayer, sizeof( fg.volAirLayer ) );
			std::memcpy( fg.volAirGround, vs.volAirGround, sizeof( fg.volAirGround ) );
			fg.volAirFlags = vs.volAirFlags;
			fg.volProbe = vs.volProbe;
			fg.volFogBlend = vs.volFogBlend;
		}
	}
	{
		WwWaterInfoNative wi {};
		if ( wwCellWaterInfoNative( scene->nifModel, wi ) ) {
			fg.waterInfoIndexKey = wi.infoIndexKey;
			fg.waterInfoAtlasKey = wi.infoAtlasKey;
			fg.waterInfoBodiesKey = wi.infoBodiesKey;
			fg.waterFlowIndexKey = wi.flowIndexKey;
			fg.waterFlowAtlasKey = wi.flowAtlasKey;
			fg.landShoreIndexKey = wi.landIndexKey;
			fg.landShoreAtlasKey = wi.landAtlasKey;
		}
	}
	fg.rainCoverKey = wwCellPrecipRainCoverNativeKey( scene, nullptr );
	wwVkCellSetFrameContext( globalUbo, fg );

	if ( hdr )
		wwVolAirSkyDrawNative( scene, &globalUbo, false );
	PassTime::end( PassTime::Background );

	// 7. Batched Pure-Vulkan near opaque pass -> Far tree cards -> Native Water -> Blended/Effects/Particles/Bolts
	if ( hdr ) {
		PassTime::begin( PassTime::Opaque );
		if ( !wwVkCellPaintNearGeometry( scene, true, false, true, bgClear, why ) ) {
			wwCellHdrEnd( scene );
			return false;
		}
		PassTime::end( PassTime::Opaque );

		// Far tree impostor cards (lit, drawn after opaque so smoke/blended effects sort in front!)
		if ( !shView ) {
			PassTime::begin( PassTime::FarCards );
			wwCellFarLodCards( scene, true, true );
			PassTime::end( PassTime::FarCards );
		}

		// Native Vulkan Water surfaces (after opaque & far cards, before translucent effects)
		{
			CellCollectedLists waterList;
			for ( Node * root : scene->roots.list() )
				walkCellNode( scene, root, fg.csmOn, false, false, true, waterList );
			if ( !waterList.water.empty() ) {
				PassTime::begin( PassTime::Water );
				drawCellWaterShapesNative( scene, waterList.water, globalUbo, fg );
				PassTime::end( PassTime::Water );
			}
		}

		PassTime::begin( PassTime::Sorted );
		if ( !wwVkCellPaintNearGeometry( scene, false, true, true, bgClear, why ) ) {
			wwCellHdrEnd( scene );
			return false;
		}
		PassTime::end( PassTime::Sorted );
	} else {
		PassTime::begin( PassTime::Opaque );
		if ( !wwVkCellPaintNearGeometry( scene, true, false, false, nullptr, why ) )
			return false;
		PassTime::end( PassTime::Opaque );
		if ( !shView ) {
			PassTime::begin( PassTime::FarCards );
			wwCellFarLodCards( scene, false, false );
			PassTime::end( PassTime::FarCards );
		}
		PassTime::begin( PassTime::Sorted );
		if ( !wwVkCellPaintNearGeometry( scene, false, true, false, nullptr, why ) )
			return false;
		PassTime::end( PassTime::Sorted );
	}

	// 8. Linear-frame overlays, clouds-in-front, underwater & HDR tone map + bloom resolve
	if ( hdr ) {
		PassTime::begin( PassTime::FarCards );
		wwCellFarDotsDraw( scene );
		PassTime::end( PassTime::FarCards );

		PassTime::begin( PassTime::Precip );
		wwCellPrecipDrawNative( scene, &globalUbo, fg.shadowFrameUbo );
		PassTime::end( PassTime::Precip );

		PassTime::begin( PassTime::Clouds );
		wwCloudVolSceneDepthNative( scene, wwCellHdrDepthNativeKey(), vw, vh );
		PassTime::end( PassTime::Clouds );

		PassTime::begin( PassTime::Underwater );
		wwCellUnderwaterPass( scene );
		PassTime::end( PassTime::Underwater );

		{
			PassTime::Scope pt( PassTime::Post );
			wwCellPostApplyLinear( scene );
		}

		PassTime::begin( PassTime::ToneMap );
		wwCellHdrEnd( scene );
		PassTime::end( PassTime::ToneMap );
	}

	// 9. Post-tonemap passes (TAA inputs, Post7 DoF/MotionBlur, Lens Flares, TAA Resolve, Tone Flush)
	{
		PassTime::Scope pt( PassTime::Post );
		if ( !wwGameTaaInputsRan() )
			wwTaaInputsPass( scene );
		if ( !shView && !dvView ) {
			wwCellPostApply( scene );
			wwCellLensFlareDraw( scene );
			wwGameTaaResolve( scene );
		}
	}
	WwVkPresent::toneFlush();

	// 10. Pure-Vulkan 3D Editor Overlays (grid, nodes, havok, markers, selection)
	if ( !scene->selecting ) {
		WwVkPresent::edOvlBegin( proj.data(), scene->currentGLPointSize );
		scene->vkEdOvlActive = true;
		scene->drawGrid();
		scene->drawOverlays();
		scene->vkEdOvlActive = false;
		std::string ovlWhy;
		WwVkPresent::edOvlFlush( ovlWhy );
	}
	static int sCellLogCnt = 0;
	if ( ++sCellLogCnt <= 5 || ( sCellLogCnt % 30 ) == 0 ) {
		std::fprintf( stderr, "vk pure cell: frame=%d %dx%d hdr=%d ao=%d ssr=%d ssgi=%d vol=%d ap=%d csm=%d fog=%d lights=%d (0 GL calls)\n",
			sCellLogCnt, vw, vh, int( hdr ), int( fg.cellAoOn ), int( fg.cellSsrOn ), int( fg.cellSsgiOn ),
			int( fg.volOn ), int( fg.atApOn ), int( fg.csmOn ), int( fg.fogOn ), fg.cellLightCount );
	}
	return true;
}
