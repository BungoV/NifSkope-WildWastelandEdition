/* Wave 150D.2 / 150D.4 / 151B: Pure-Vulkan 1.2 Cell View Scene, G-Buffer & Full Pipeline Orchestrator (zero OpenGL, zero QOpenGLContext).
 * Included into src/glview.cpp right after features/vkframe/vkdirect_scene.inc. */
#include "features/vkframe/vkcell_scene.h"
#include "features/vkframe/vkobjmesh.h"
#include "features/vkframe/vkedovl.h"
#include "features/vkframe/vkpresent.h"
#include "features/vkframe/vkrtbuf.h"

int wwLandSplatDbg();	// src/gl/renderer.cpp (Wave 282G: the blended-ground edge guard's red and probe, natively too)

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
#include "features/far-lod/cellfarinst.h"	// item 3 (LOD plan 10.1): CellFarInst::vcAoType, GL's farVcAo for a far shape
#include "features/far-lod/lodpreview.h"
#include "features/shared/cellpasstime.h"
#include "io/material.h"
#include "io/pbrmfile.h"
#include "model/nifmodel.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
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

// ============================================================================
// Wave 151B Lane 2: Pre-Resolved Integer-Offset Uniform Layout (0 string lookups/draw)
// ============================================================================

struct CellLooseSlot
{
	std::uint32_t off = UINT32_MAX;
	std::uint32_t stride = 0u;
	std::uint32_t matStride = 0u;
	bool valid() const { return off != UINT32_MAX; }
};

inline void putFloat( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, float v )
{
	if ( s.off != UINT32_MAX && s.off + 4u <= buf.size() )
		std::memcpy( buf.data() + s.off, &v, 4u );
}

inline void putInt( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, std::int32_t v )
{
	if ( s.off != UINT32_MAX && s.off + 4u <= buf.size() )
		std::memcpy( buf.data() + s.off, &v, 4u );
}

inline void putBool( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, bool v )
{
	putInt( buf, s, v ? 1 : 0 );
}

inline void putVec2( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, float x, float y )
{
	if ( s.off != UINT32_MAX && s.off + 8u <= buf.size() ) {
		const float v[2] = { x, y };
		std::memcpy( buf.data() + s.off, v, 8u );
	}
}

inline void putVec3( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, float x, float y, float z )
{
	if ( s.off != UINT32_MAX && s.off + 12u <= buf.size() ) {
		const float v[3] = { x, y, z };
		std::memcpy( buf.data() + s.off, v, 12u );
	}
}

inline void putVec4( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, float x, float y, float z, float w )
{
	if ( s.off != UINT32_MAX && s.off + 16u <= buf.size() ) {
		const float v[4] = { x, y, z, w };
		std::memcpy( buf.data() + s.off, v, 16u );
	}
}

inline void putUVec4( std::vector<std::uint8_t> & buf, const CellLooseSlot & s,
	std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t w )
{
	if ( s.off != UINT32_MAX && s.off + 16u <= buf.size() ) {
		const std::uint32_t v[4] = { x, y, z, w };
		std::memcpy( buf.data() + s.off, v, 16u );
	}
}

inline void putVec4Arr( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, int idx,
	float x, float y, float z, float w )
{
	if ( s.off == UINT32_MAX )
		return;
	const std::uint32_t elemStride = s.stride >= 16u ? s.stride : 16u;
	const std::uint32_t off = s.off + std::uint32_t( idx ) * elemStride;
	if ( off + 16u <= buf.size() ) {
		const float v[4] = { x, y, z, w };
		std::memcpy( buf.data() + off, v, 16u );
	}
}

inline void putMat3( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, const Matrix & mat )
{
	if ( s.off == UINT32_MAX )
		return;
	const std::uint32_t colStride = s.matStride >= 12u ? s.matStride : 16u;
	const float * d = mat.data();
	for ( std::uint32_t c = 0u; c < 3u; c++ ) {
		const std::uint32_t off = s.off + c * colStride;
		if ( off + 12u <= buf.size() )
			std::memcpy( buf.data() + off, d + c * 3u, 12u );
	}
}

inline void putMat4( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, const Matrix4 & mat )
{
	if ( s.off == UINT32_MAX )
		return;
	const std::uint32_t colStride = s.matStride >= 16u ? s.matStride : 16u;
	const float * d = mat.data();
	for ( std::uint32_t c = 0u; c < 4u; c++ ) {
		const std::uint32_t off = s.off + c * colStride;
		if ( off + 16u <= buf.size() )
			std::memcpy( buf.data() + off, d + c * 4u, 16u );
	}
}

inline void putMat4Ptr( std::vector<std::uint8_t> & buf, const CellLooseSlot & s, const float * d )
{
	if ( s.off == UINT32_MAX || !d )
		return;
	const std::uint32_t colStride = s.matStride >= 16u ? s.matStride : 16u;
	for ( std::uint32_t c = 0u; c < 4u; c++ ) {
		const std::uint32_t off = s.off + c * colStride;
		if ( off + 16u <= buf.size() )
			std::memcpy( buf.data() + off, d + c * 4u, 16u );
	}
}

struct CellVsOff
{
	CellLooseSlot modelViewMatrix;
	CellLooseSlot normalMatrix;
	CellLooseSlot vertexColorOverride;
	CellLooseSlot farSwayAmp;
	CellLooseSlot farSwayTime;
	CellLooseSlot farSwayBlock;
	CellLooseSlot lodTreeAnim;
	CellLooseSlot farVcAo;
};

struct CellPsOff
{
	// Frame-global uniforms (stamped once per pass into template buffer)
	CellLooseSlot fxDistScale;
	CellLooseSlot cellRow;
	CellLooseSlot fogView;
	CellLooseSlot fogDistScale;
	CellLooseSlot cellOn;
	CellLooseSlot cellInterior;
	CellLooseSlot cellHasDir;
	CellLooseSlot cellHasDalc;
	CellLooseSlot cellExtDalc;
	CellLooseSlot cellDalc;
	CellLooseSlot cellIsOn;
	CellLooseSlot cellIsLinear;
	CellLooseSlot cellIsLutOn;
	CellLooseSlot cellIsVanCurve;
	CellLooseSlot cellIsExposure;
	CellLooseSlot cellIsE;
	CellLooseSlot cellIsAdapted;
	CellLooseSlot cellIsCine;
	CellLooseSlot cellIsTint;
	CellLooseSlot cellIsRed;
	CellLooseSlot cellIsWbD;
	CellLooseSlot cellSunScale;
	CellLooseSlot cellSkyVis;
	CellLooseSlot cellRed;
	CellLooseSlot cellFxEmitK;
	CellLooseSlot cellFxUnlitK;
	CellLooseSlot cellLightPhys;
	CellLooseSlot cellLightPhysB;
	CellLooseSlot cellDirTo;
	CellLooseSlot cellDirColor;
	CellLooseSlot cellCenter;
	CellLooseSlot cellLightCount;
	CellLooseSlot cellClusterOn;
	CellLooseSlot cellClusterDims;
	CellLooseSlot cellClusterOrigin;
	CellLooseSlot cellClusterDepth;
	CellLooseSlot cellClusterLog;
	CellLooseSlot cellClusterBase;
	CellLooseSlot cellShadowOn;
	CellLooseSlot cellShadowTexel;
	CellLooseSlot ussOn;
	CellLooseSlot ussCsmOn;
	CellLooseSlot ussContactOn;
	CellLooseSlot ussContactInvSize;
	CellLooseSlot ussCloudOn;
	CellLooseSlot ussCloudFromView;
	CellLooseSlot ussCloudFar;
	CellLooseSlot cellAoOn;
	CellLooseSlot cellAoRect;
	CellLooseSlot cellAoEarly;
	CellLooseSlot cellAoDecalOn;
	CellLooseSlot cellAoDecalRect;
	CellLooseSlot cellSsgiOn;
	CellLooseSlot cellSsgiRect;
	CellLooseSlot cellSsgiK;
	CellLooseSlot cellSsgiRed;
	CellLooseSlot cellSsrOn;
	CellLooseSlot cellSsrRect;
	CellLooseSlot cellSsrMat;
	CellLooseSlot cellCtOn;
	CellLooseSlot cellCtProj;
	CellLooseSlot cellCtRect;
	CellLooseSlot cellCtRed;
	CellLooseSlot wwDecalGbufOn;
	CellLooseSlot wwDecalGbufRect;
	CellLooseSlot volRect;
	CellLooseSlot fogOn;
	CellLooseSlot fogUnit;
	CellLooseSlot fogK;
	CellLooseSlot fogSun;
	CellLooseSlot fogSunColour;
	CellLooseSlot fogNight;
	CellLooseSlot fogNightHue;
	CellLooseSlot volOn;
	CellLooseSlot volFarClamp;
	CellLooseSlot volSlices;
	CellLooseSlot volFar;
	CellLooseSlot volPack;
	CellLooseSlot volPackDims;
	CellLooseSlot volAirMed;
	CellLooseSlot volAirLayer;
	CellLooseSlot volAirGround;
	CellLooseSlot volAirTerrU;
	CellLooseSlot volAirTerrV;
	CellLooseSlot volAirTerrFU;
	CellLooseSlot volAirTerrFV;
	CellLooseSlot volAirTerrRef;
	CellLooseSlot volAirFlags;
	CellLooseSlot volProbe;
	CellLooseSlot volFogBlend;
	CellLooseSlot atAp;
	CellLooseSlot atApProj;
	CellLooseSlot atApDouble;
	CellLooseSlot atApSkyRule;
	CellLooseSlot cellProbe;
	CellLooseSlot cellProbeGain;
	CellLooseSlot wwSplitX;
	CellLooseSlot wwFlatChannel;

	// Per-shape common uniforms
	CellLooseSlot normalMatrix;
	CellLooseSlot vertexColorOverride;
	CellLooseSlot alphaFlags;
	CellLooseSlot alphaThreshold;
	CellLooseSlot doubleSided;
	CellLooseSlot landSplat;
	CellLooseSlot landSplatDbg;
	CellLooseSlot wwMipBias;
	CellLooseSlot wwMulDecal;
	CellLooseSlot wwDecalPom;
	CellLooseSlot wwDecalAngle;
	CellLooseSlot wwDecalMapped;
	CellLooseSlot uvScale;
	CellLooseSlot uvOffset;
	CellLooseSlot alpha;

	// PBRM uniforms (twins 5, 6)
	CellLooseSlot pbrFeatures;
	CellLooseSlot pbrV7Swizzle;
	CellLooseSlot pbrV7Routing0;
	CellLooseSlot pbrV7Routing1;
	CellLooseSlot pbrCoatParams;
	CellLooseSlot pbrCoatColor;
	CellLooseSlot pbrBaseWeight;
	CellLooseSlot pbrFuzzParams;
	CellLooseSlot pbrFuzzRoughness;
	CellLooseSlot pbrSpecV6;
	CellLooseSlot pbrSpecWeight;
	CellLooseSlot pbrF0;
	CellLooseSlot pbrSpecTint;
	CellLooseSlot pbrIorMax;
	CellLooseSlot pbrDiffuseRoughness;
	CellLooseSlot pbrBaseColor;
	CellLooseSlot pbrOpacity;
	CellLooseSlot pbrRoughness;
	CellLooseSlot pbrMetallic;
	CellLooseSlot pbrAo;
	CellLooseSlot pbrNormalStrength;
	CellLooseSlot hasHlodBentNormalBA;
	CellLooseSlot hasHlodSkyVisMap;
	CellLooseSlot pbrEmissiveColor;
	CellLooseSlot pbrEmissiveIntensity;
	CellLooseSlot pbrEmissiveMask;
	CellLooseSlot pbrEmissiveMapColor;
	CellLooseSlot pbrEmissiveMapMask;
	CellLooseSlot pbrComposition;
	CellLooseSlot pbrGlobalOpacity;
	CellLooseSlot pbrAlphaThreshold;
	CellLooseSlot pbrAlphaConst;
	CellLooseSlot baseIsSrgbTex;
	CellLooseSlot emissiveIsSrgbTex;
	CellLooseSlot specIsSrgbTex;

	// BSLighting uniforms (twins 2, 3)
	CellLooseSlot hasModelSpaceNormals;
	CellLooseSlot hasGlowMap;
	CellLooseSlot hasEmit;
	CellLooseSlot hasSoftlight;
	CellLooseSlot hasBacklight;
	CellLooseSlot hasRimlight;
	CellLooseSlot hasTintColor;
	CellLooseSlot hasDetailMask;
	CellLooseSlot hasTintMask;
	CellLooseSlot hasCubeMap;
	CellLooseSlot hasCubeMask;
	CellLooseSlot hasEnvMask;
	CellLooseSlot hasSpecularMap;
	CellLooseSlot hasHeightMap;
	CellLooseSlot greyscaleColor;
	CellLooseSlot useGloss;
	CellLooseSlot specColor;
	CellLooseSlot specGlossiness;
	CellLooseSlot specStrength;
	CellLooseSlot fresnelPower;
	CellLooseSlot paletteScale;
	CellLooseSlot subsurfaceRolloff;
	CellLooseSlot rimPower;
	CellLooseSlot backlightPower;
	CellLooseSlot lightingEffect1;
	CellLooseSlot lightingEffect2;
	CellLooseSlot glowColor;
	CellLooseSlot glowMult;
	CellLooseSlot tintColor;
	CellLooseSlot envReflection;
	CellLooseSlot cellCubeMat;
	CellLooseSlot editorBrdf;
	CellLooseSlot lodTreeAnim;
	CellLooseSlot doRefraction;
	CellLooseSlot refractionStrength;
	CellLooseSlot innerScale;
	CellLooseSlot innerThickness;
	CellLooseSlot outerRefraction;
	CellLooseSlot outerReflection;

	// BSEffect uniforms (twins 7, 8, 10)
	CellLooseSlot hasSourceTexture;
	CellLooseSlot hasGreyscaleMap;
	CellLooseSlot hasNormalMap;
	CellLooseSlot greyscaleAlpha;
	CellLooseSlot useFalloff;
	CellLooseSlot hasRGBFalloff;
	CellLooseSlot hasWeaponBlood;
	CellLooseSlot falloffParams;
	CellLooseSlot falloffDepth;
	CellLooseSlot lightingInfluence;
	CellLooseSlot envMaskR;
	CellLooseSlot envNormalAlphaRed;
	CellLooseSlot fLumEmittance;

	// TexturingProperty uniforms (twin 15)
	CellLooseSlot tex0UvCenter;
	CellLooseSlot tex0UvScale;
	CellLooseSlot tex0UvOffset;
	CellLooseSlot tex0UvRotation;
	CellLooseSlot tex0CoordSet;
	CellLooseSlot tex0TextureUnit;
};

struct CellTwinLayout
{
	bool valid = false;
	std::uint32_t vsBytes = 0u;
	std::uint32_t psBytes = 0u;
	CellVsOff vs;
	CellPsOff ps;
};

const CellTwinLayout & cellLayoutForTwin( int twin, bool rt )
{
	static std::unordered_map<int, CellTwinLayout> cache;
	const int key = ( twin << 1 ) | ( rt ? 1 : 0 );
	auto it = cache.find( key );
	if ( it != cache.end() )
		return it->second;

	CellTwinLayout lay;
	std::vector<WwVkPresent::DirectUniformMember> psMembers, vsMembers;
	if ( WwVkPresent::directLooseLayout( twin, psMembers, lay.psBytes, &vsMembers, &lay.vsBytes, rt ) ) {
		lay.valid = true;
		std::unordered_map<std::string, std::size_t> vsIdx, psIdx;
		vsIdx.reserve( vsMembers.size() );
		psIdx.reserve( psMembers.size() );
		for ( std::size_t i = 0; i < vsMembers.size(); i++ )
			vsIdx.emplace( vsMembers[i].name, i );
		for ( std::size_t i = 0; i < psMembers.size(); i++ )
			psIdx.emplace( psMembers[i].name, i );

		auto findSlot = []( const std::vector<WwVkPresent::DirectUniformMember> & members,
			const std::unordered_map<std::string, std::size_t> & idx, const char * name ) -> CellLooseSlot {
			auto f = idx.find( name );
			if ( f == idx.end() )
				return {};
			const auto & m = members[f->second];
			return CellLooseSlot{ m.offset, m.stride, m.matStride };
		};

		auto vsS = [&]( const char * name ) { return findSlot( vsMembers, vsIdx, name ); };
		auto psS = [&]( const char * name ) { return findSlot( psMembers, psIdx, name ); };

		lay.vs.modelViewMatrix = vsS( "modelViewMatrix" );
		lay.vs.normalMatrix = vsS( "normalMatrix" );
		lay.vs.vertexColorOverride = vsS( "vertexColorOverride" );
		lay.vs.farSwayAmp = vsS( "farSwayAmp" );
		lay.vs.farSwayTime = vsS( "farSwayTime" );
		lay.vs.farSwayBlock = vsS( "farSwayBlock" );
		lay.vs.lodTreeAnim = vsS( "lodTreeAnim" );
		lay.vs.farVcAo = vsS( "farVcAo" );

		lay.ps.fxDistScale = psS( "fxDistScale" );
		lay.ps.cellRow = psS( "cellRow" );
		lay.ps.fogView = psS( "fogView" );
		lay.ps.fogDistScale = psS( "fogDistScale" );
		lay.ps.cellOn = psS( "cellOn" );
		lay.ps.cellInterior = psS( "cellInterior" );
		lay.ps.cellHasDir = psS( "cellHasDir" );
		lay.ps.cellHasDalc = psS( "cellHasDalc" );
		lay.ps.cellExtDalc = psS( "cellExtDalc" );
		lay.ps.cellDalc = psS( "cellDalc" );
		lay.ps.cellIsOn = psS( "cellIsOn" );
		lay.ps.cellIsLinear = psS( "cellIsLinear" );
		lay.ps.cellIsLutOn = psS( "cellIsLutOn" );
		lay.ps.cellIsVanCurve = psS( "cellIsVanCurve" );
		lay.ps.cellIsExposure = psS( "cellIsExposure" );
		lay.ps.cellIsE = psS( "cellIsE" );
		lay.ps.cellIsAdapted = psS( "cellIsAdapted" );
		lay.ps.cellIsCine = psS( "cellIsCine" );
		lay.ps.cellIsTint = psS( "cellIsTint" );
		lay.ps.cellIsRed = psS( "cellIsRed" );
		lay.ps.cellIsWbD = psS( "cellIsWbD" );
		lay.ps.cellSunScale = psS( "cellSunScale" );
		lay.ps.cellSkyVis = psS( "cellSkyVis" );
		lay.ps.cellRed = psS( "cellRed" );
		lay.ps.cellFxEmitK = psS( "cellFxEmitK" );
		lay.ps.cellFxUnlitK = psS( "cellFxUnlitK" );
		lay.ps.cellLightPhys = psS( "cellLightPhys" );
		lay.ps.cellLightPhysB = psS( "cellLightPhysB" );
		lay.ps.cellDirTo = psS( "cellDirTo" );
		lay.ps.cellDirColor = psS( "cellDirColor" );
		lay.ps.cellCenter = psS( "cellCenter" );
		lay.ps.cellLightCount = psS( "cellLightCount" );
		lay.ps.cellClusterOn = psS( "cellClusterOn" );
		lay.ps.cellClusterDims = psS( "cellClusterDims" );
		lay.ps.cellClusterOrigin = psS( "cellClusterOrigin" );
		lay.ps.cellClusterDepth = psS( "cellClusterDepth" );
		lay.ps.cellClusterLog = psS( "cellClusterLog" );
		lay.ps.cellClusterBase = psS( "cellClusterBase" );
		lay.ps.cellShadowOn = psS( "cellShadowOn" );
		lay.ps.cellShadowTexel = psS( "cellShadowTexel" );
		lay.ps.ussOn = psS( "ussOn" );
		lay.ps.ussCsmOn = psS( "ussCsmOn" );
		lay.ps.ussContactOn = psS( "ussContactOn" );
		lay.ps.ussContactInvSize = psS( "ussContactInvSize" );
		lay.ps.ussCloudOn = psS( "ussCloudOn" );
		lay.ps.ussCloudFromView = psS( "ussCloudFromView" );
		lay.ps.ussCloudFar = psS( "ussCloudFar" );
		lay.ps.cellAoOn = psS( "cellAoOn" );
		lay.ps.cellAoRect = psS( "cellAoRect" );
		lay.ps.cellAoEarly = psS( "cellAoEarly" );
		lay.ps.cellAoDecalOn = psS( "cellAoDecalOn" );
		lay.ps.cellAoDecalRect = psS( "cellAoDecalRect" );
		lay.ps.cellSsgiOn = psS( "cellSsgiOn" );
		lay.ps.cellSsgiRect = psS( "cellSsgiRect" );
		lay.ps.cellSsgiK = psS( "cellSsgiK" );
		lay.ps.cellSsgiRed = psS( "cellSsgiRed" );
		lay.ps.cellSsrOn = psS( "cellSsrOn" );
		lay.ps.cellSsrRect = psS( "cellSsrRect" );
		lay.ps.cellSsrMat = psS( "cellSsrMat" );
		lay.ps.cellCtOn = psS( "cellCtOn" );
		lay.ps.cellCtProj = psS( "cellCtProj" );
		lay.ps.cellCtRect = psS( "cellCtRect" );
		lay.ps.cellCtRed = psS( "cellCtRed" );
		lay.ps.wwDecalGbufOn = psS( "wwDecalGbufOn" );
		lay.ps.wwDecalGbufRect = psS( "wwDecalGbufRect" );
		lay.ps.volRect = psS( "volRect" );
		lay.ps.fogOn = psS( "fogOn" );
		lay.ps.fogUnit = psS( "fogUnit" );
		lay.ps.fogK = psS( "fogK" );
		lay.ps.fogSun = psS( "fogSun" );
		lay.ps.fogSunColour = psS( "fogSunColour" );
		lay.ps.fogNight = psS( "fogNight" );
		lay.ps.fogNightHue = psS( "fogNightHue" );
		lay.ps.volOn = psS( "volOn" );
		lay.ps.volFarClamp = psS( "volFarClamp" );
		lay.ps.volSlices = psS( "volSlices" );
		lay.ps.volFar = psS( "volFar" );
		lay.ps.volPack = psS( "volPack" );
		lay.ps.volPackDims = psS( "volPackDims" );
		lay.ps.volAirMed = psS( "volAirMed" );
		lay.ps.volAirLayer = psS( "volAirLayer" );
		lay.ps.volAirGround = psS( "volAirGround" );
		lay.ps.volAirTerrU = psS( "volAirTerrU" );
		lay.ps.volAirTerrV = psS( "volAirTerrV" );
		lay.ps.volAirTerrFU = psS( "volAirTerrFU" );
		lay.ps.volAirTerrFV = psS( "volAirTerrFV" );
		lay.ps.volAirTerrRef = psS( "volAirTerrRef" );
		lay.ps.volAirFlags = psS( "volAirFlags" );
		lay.ps.volProbe = psS( "volProbe" );
		lay.ps.volFogBlend = psS( "volFogBlend" );
		lay.ps.atAp = psS( "atAp" );
		lay.ps.atApProj = psS( "atApProj" );
		lay.ps.atApDouble = psS( "atApDouble" );
		lay.ps.atApSkyRule = psS( "atApSkyRule" );
		lay.ps.cellProbe = psS( "cellProbe" );
		lay.ps.cellProbeGain = psS( "cellProbeGain" );
		lay.ps.wwSplitX = psS( "wwSplitX" );
		lay.ps.wwFlatChannel = psS( "wwFlatChannel" );

		lay.ps.normalMatrix = psS( "normalMatrix" );
		lay.ps.vertexColorOverride = psS( "vertexColorOverride" );
		lay.ps.alphaFlags = psS( "alphaFlags" );
		lay.ps.alphaThreshold = psS( "alphaThreshold" );
		lay.ps.doubleSided = psS( "doubleSided" );
		lay.ps.landSplat = psS( "landSplat" );
		lay.ps.landSplatDbg = psS( "landSplatDbg" );
		lay.ps.wwMipBias = psS( "wwMipBias" );
		lay.ps.wwMulDecal = psS( "wwMulDecal" );
		lay.ps.wwDecalPom = psS( "wwDecalPom" );
		lay.ps.wwDecalAngle = psS( "wwDecalAngle" );
		lay.ps.wwDecalMapped = psS( "wwDecalMapped" );
		lay.ps.uvScale = psS( "uvScale" );
		lay.ps.uvOffset = psS( "uvOffset" );
		lay.ps.alpha = psS( "alpha" );

		lay.ps.pbrFeatures = psS( "pbrFeatures" );
		lay.ps.pbrV7Swizzle = psS( "pbrV7Swizzle" );
		lay.ps.pbrV7Routing0 = psS( "pbrV7Routing0" );
		lay.ps.pbrV7Routing1 = psS( "pbrV7Routing1" );
		lay.ps.pbrCoatParams = psS( "pbrCoatParams" );
		lay.ps.pbrCoatColor = psS( "pbrCoatColor" );
		lay.ps.pbrBaseWeight = psS( "pbrBaseWeight" );
		lay.ps.pbrFuzzParams = psS( "pbrFuzzParams" );
		lay.ps.pbrFuzzRoughness = psS( "pbrFuzzRoughness" );
		lay.ps.pbrSpecV6 = psS( "pbrSpecV6" );
		lay.ps.pbrSpecWeight = psS( "pbrSpecWeight" );
		lay.ps.pbrF0 = psS( "pbrF0" );
		lay.ps.pbrSpecTint = psS( "pbrSpecTint" );
		lay.ps.pbrIorMax = psS( "pbrIorMax" );
		lay.ps.pbrDiffuseRoughness = psS( "pbrDiffuseRoughness" );
		lay.ps.pbrBaseColor = psS( "pbrBaseColor" );
		lay.ps.pbrOpacity = psS( "pbrOpacity" );
		lay.ps.pbrRoughness = psS( "pbrRoughness" );
		lay.ps.pbrMetallic = psS( "pbrMetallic" );
		lay.ps.pbrAo = psS( "pbrAo" );
		lay.ps.pbrNormalStrength = psS( "pbrNormalStrength" );
		lay.ps.hasHlodBentNormalBA = psS( "hasHlodBentNormalBA" );
		lay.ps.hasHlodSkyVisMap = psS( "hasHlodSkyVisMap" );
		lay.ps.pbrEmissiveColor = psS( "pbrEmissiveColor" );
		lay.ps.pbrEmissiveIntensity = psS( "pbrEmissiveIntensity" );
		lay.ps.pbrEmissiveMask = psS( "pbrEmissiveMask" );
		lay.ps.pbrEmissiveMapColor = psS( "pbrEmissiveMapColor" );
		lay.ps.pbrEmissiveMapMask = psS( "pbrEmissiveMapMask" );
		lay.ps.pbrComposition = psS( "pbrComposition" );
		lay.ps.pbrGlobalOpacity = psS( "pbrGlobalOpacity" );
		lay.ps.pbrAlphaThreshold = psS( "pbrAlphaThreshold" );
		lay.ps.pbrAlphaConst = psS( "pbrAlphaConst" );
		lay.ps.baseIsSrgbTex = psS( "baseIsSrgbTex" );
		lay.ps.emissiveIsSrgbTex = psS( "emissiveIsSrgbTex" );
		lay.ps.specIsSrgbTex = psS( "specIsSrgbTex" );

		lay.ps.hasModelSpaceNormals = psS( "hasModelSpaceNormals" );
		lay.ps.hasGlowMap = psS( "hasGlowMap" );
		lay.ps.hasEmit = psS( "hasEmit" );
		lay.ps.hasSoftlight = psS( "hasSoftlight" );
		lay.ps.hasBacklight = psS( "hasBacklight" );
		lay.ps.hasRimlight = psS( "hasRimlight" );
		lay.ps.hasTintColor = psS( "hasTintColor" );
		lay.ps.hasDetailMask = psS( "hasDetailMask" );
		lay.ps.hasTintMask = psS( "hasTintMask" );
		lay.ps.hasCubeMap = psS( "hasCubeMap" );
		lay.ps.hasCubeMask = psS( "hasCubeMask" );
		lay.ps.hasEnvMask = psS( "hasEnvMask" );
		lay.ps.hasSpecularMap = psS( "hasSpecularMap" );
		lay.ps.hasHeightMap = psS( "hasHeightMap" );
		lay.ps.greyscaleColor = psS( "greyscaleColor" );
		lay.ps.useGloss = psS( "useGloss" );
		lay.ps.specColor = psS( "specColor" );
		lay.ps.specGlossiness = psS( "specGlossiness" );
		lay.ps.specStrength = psS( "specStrength" );
		lay.ps.fresnelPower = psS( "fresnelPower" );
		lay.ps.paletteScale = psS( "paletteScale" );
		lay.ps.subsurfaceRolloff = psS( "subsurfaceRolloff" );
		lay.ps.rimPower = psS( "rimPower" );
		lay.ps.backlightPower = psS( "backlightPower" );
		lay.ps.lightingEffect1 = psS( "lightingEffect1" );
		lay.ps.lightingEffect2 = psS( "lightingEffect2" );
		lay.ps.glowColor = psS( "glowColor" );
		lay.ps.glowMult = psS( "glowMult" );
		lay.ps.tintColor = psS( "tintColor" );
		lay.ps.envReflection = psS( "envReflection" );
		lay.ps.cellCubeMat = psS( "cellCubeMat" );
		lay.ps.editorBrdf = psS( "editorBrdf" );
		lay.ps.lodTreeAnim = psS( "lodTreeAnim" );
		lay.ps.doRefraction = psS( "doRefraction" );
		lay.ps.refractionStrength = psS( "refractionStrength" );
		lay.ps.innerScale = psS( "innerScale" );
		lay.ps.innerThickness = psS( "innerThickness" );
		lay.ps.outerRefraction = psS( "outerRefraction" );
		lay.ps.outerReflection = psS( "outerReflection" );

		lay.ps.hasSourceTexture = psS( "hasSourceTexture" );
		lay.ps.hasGreyscaleMap = psS( "hasGreyscaleMap" );
		lay.ps.hasNormalMap = psS( "hasNormalMap" );
		lay.ps.greyscaleAlpha = psS( "greyscaleAlpha" );
		lay.ps.useFalloff = psS( "useFalloff" );
		lay.ps.hasRGBFalloff = psS( "hasRGBFalloff" );
		lay.ps.hasWeaponBlood = psS( "hasWeaponBlood" );
		lay.ps.falloffParams = psS( "falloffParams" );
		lay.ps.falloffDepth = psS( "falloffDepth" );
		lay.ps.lightingInfluence = psS( "lightingInfluence" );
		lay.ps.envMaskR = psS( "envMaskR" );
		lay.ps.envNormalAlphaRed = psS( "envNormalAlphaRed" );
		lay.ps.fLumEmittance = psS( "fLumEmittance" );

		lay.ps.tex0UvCenter = psS( "textures[0].uvCenter" );
		lay.ps.tex0UvScale = psS( "textures[0].uvScale" );
		lay.ps.tex0UvOffset = psS( "textures[0].uvOffset" );
		lay.ps.tex0UvRotation = psS( "textures[0].uvRotation" );
		lay.ps.tex0CoordSet = psS( "textures[0].coordSet" );
		lay.ps.tex0TextureUnit = psS( "textures[0].textureUnit" );
	}
	return cache.emplace( key, std::move( lay ) ).first->second;
}

// Interned texture slot IDs (Wave 151B Lane 1 API — 0 std::string allocs per draw)
struct CellTexSlots
{
	std::uint16_t BaseMap = 0u;
	std::uint16_t NormalMap = 0u;
	std::uint16_t RmaosMap = 0u;
	std::uint16_t EmissiveMap = 0u;
	std::uint16_t SpecColorMap = 0u;
	std::uint16_t TintMaskMap = 0u;
	std::uint16_t HlodSkyVisMap = 0u;
	std::uint16_t GlowMap = 0u;
	std::uint16_t LightMask = 0u;
	std::uint16_t GreyscaleMap = 0u;
	std::uint16_t DetailMask = 0u;
	std::uint16_t HeightMap = 0u;
	std::uint16_t CubeMap = 0u;
	std::uint16_t EnvironmentMap = 0u;
	std::uint16_t TintMask = 0u;
	std::uint16_t InnerMap = 0u;
	std::uint16_t SpecularMap = 0u;
	std::uint16_t BacklightMap = 0u;
	std::uint16_t textureUnits0 = 0u;
};

const CellTexSlots & cellTexSlots()
{
	static const CellTexSlots s = []() {
		CellTexSlots t;
		t.BaseMap = WwVkPresent::directInternTexSlot( "BaseMap" );
		t.NormalMap = WwVkPresent::directInternTexSlot( "NormalMap" );
		t.RmaosMap = WwVkPresent::directInternTexSlot( "RmaosMap" );
		t.EmissiveMap = WwVkPresent::directInternTexSlot( "EmissiveMap" );
		t.SpecColorMap = WwVkPresent::directInternTexSlot( "SpecColorMap" );
		t.TintMaskMap = WwVkPresent::directInternTexSlot( "TintMaskMap" );
		t.HlodSkyVisMap = WwVkPresent::directInternTexSlot( "HlodSkyVisMap" );
		t.GlowMap = WwVkPresent::directInternTexSlot( "GlowMap" );
		t.LightMask = WwVkPresent::directInternTexSlot( "LightMask" );
		t.GreyscaleMap = WwVkPresent::directInternTexSlot( "GreyscaleMap" );
		t.DetailMask = WwVkPresent::directInternTexSlot( "DetailMask" );
		t.HeightMap = WwVkPresent::directInternTexSlot( "HeightMap" );
		t.CubeMap = WwVkPresent::directInternTexSlot( "CubeMap" );
		t.EnvironmentMap = WwVkPresent::directInternTexSlot( "EnvironmentMap" );
		t.TintMask = WwVkPresent::directInternTexSlot( "TintMask" );
		t.InnerMap = WwVkPresent::directInternTexSlot( "InnerMap" );
		t.SpecularMap = WwVkPresent::directInternTexSlot( "SpecularMap" );
		t.BacklightMap = WwVkPresent::directInternTexSlot( "BacklightMap" );
		t.textureUnits0 = WwVkPresent::directInternTexSlot( "textureUnits[0]" );
		return t;
	}();
	return s;
}

int pickCellTwin( const Shape * sh, bool csmOn )
{
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	if ( !sp )
		return 15;
	if ( sp->pbrmValid && pbrmMode() != PbrmModeLegacy )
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
	if ( sh->verts.isEmpty() || ( sh->triangles.isEmpty() && sh->indices32.isEmpty() ) )
		return true;
	if ( wwCellWaterWanted( const_cast<Scene *>( scene ), sh->id() ) ) {
		outIsWater = true;
		return false;
	}
	return false;
}

// ============================================================================
// Wave 151B Lane 2: Single-Walk Per-Frame CellFrameCache
// ============================================================================

struct CellFrameCache
{
	struct ShapeItem
	{
		Shape * sh = nullptr;
		int twin = 2;
		DirectAlphaState ast;
		bool isLandSplat = false;
		bool culled = false;
		std::uint32_t rangeOff = 0u;
		std::uint32_t rangeCnt = 0u;
	};
	Scene * scene = nullptr;
	bool active = false;
	bool csmOn = false;
	std::vector<ShapeItem> opaque;
	std::vector<ShapeItem> landSplat;
	std::vector<ShapeItem> blended;
	std::vector<Shape *> water;
	std::vector<Particles *> particles;
	std::vector<ProcLightningController *> bolts;
	std::vector<std::uint32_t> cullRangesPool;
	std::vector<std::uint32_t> tmpCullRanges;

	void reset( Scene * sc, bool csm )
	{
		scene = sc;
		csmOn = csm;
		opaque.clear();
		landSplat.clear();
		blended.clear();
		water.clear();
		particles.clear();
		bolts.clear();
		cullRangesPool.clear();
	}
};

CellFrameCache & cellFrameCache()
{
	static CellFrameCache s;
	return s;
}

// Wave 151C: Conservative 6-plane Gribb-Hartmann view-frustum planes extracted from OpenGL column-major Matrix4 proj
struct CellFrustumPlanes
{
	float p[6][4] = {};
	bool valid = false;

	static CellFrustumPlanes fromProj( const Matrix4 & m )
	{
		CellFrustumPlanes f;
		// Matrix4::operator()(col, row) is column-major (niftypes.cpp:377): row r is (m(0,r), m(1,r), m(2,r), m(3,r))
		const float r0[4] = { m( 0, 0 ), m( 1, 0 ), m( 2, 0 ), m( 3, 0 ) };
		const float r1[4] = { m( 0, 1 ), m( 1, 1 ), m( 2, 1 ), m( 3, 1 ) };
		const float r2[4] = { m( 0, 2 ), m( 1, 2 ), m( 2, 2 ), m( 3, 2 ) };
		const float r3[4] = { m( 0, 3 ), m( 1, 3 ), m( 2, 3 ), m( 3, 3 ) };
		auto setPlane = [&]( int i, const float a[4], const float b[4], float signB ) {
			const float px = a[0] + signB * b[0];
			const float py = a[1] + signB * b[1];
			const float pz = a[2] + signB * b[2];
			const float pw = a[3] + signB * b[3];
			const float len = std::sqrt( px * px + py * py + pz * pz );
			if ( len > 1.0e-8f && std::isfinite( len ) ) {
				const float inv = 1.0f / len;
				f.p[i][0] = px * inv;
				f.p[i][1] = py * inv;
				f.p[i][2] = pz * inv;
				f.p[i][3] = pw * inv;
			} else {
				f.p[i][0] = f.p[i][1] = f.p[i][2] = 0.0f;
				f.p[i][3] = 1.0f;
			}
		};
		setPlane( 0, r3, r0, +1.0f ); // left
		setPlane( 1, r3, r0, -1.0f ); // right
		setPlane( 2, r3, r1, +1.0f ); // bottom
		setPlane( 3, r3, r1, -1.0f ); // top
		const float z0[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		setPlane( 4, r3, r2, -1.0f ); // near (Reverse-Z [0,1]: z_clip <= w_clip)
		setPlane( 5, r2, z0,  0.0f ); // far  (Reverse-Z [0,1]: z_clip >= 0)
		f.valid = true;
		return f;
	}

	bool sphereVisible( const BoundSphere & bs, float radiusMargin = 1.15f ) const
	{
		if ( !valid || !std::isfinite( bs.radius ) || bs.radius <= 0.0f || bs.radius > 1.0e6f )
			return true;
		const float cx = bs.center[0];
		const float cy = bs.center[1];
		const float cz = bs.center[2];
		if ( !std::isfinite( cx ) || !std::isfinite( cy ) || !std::isfinite( cz ) )
			return true;
		const float r = bs.radius * radiusMargin;
		for ( int i = 0; i < 6; i++ ) {
			if ( p[i][0] * cx + p[i][1] * cy + p[i][2] * cz + p[i][3] < -r )
				return false;
		}
		return true;
	}
};

// Walk scene->roots recursively respecting parent Node::isHidden() and presorted child order (matches Node::drawShapes).
// When preCullOpaque is true, runs wwCellCullCamera ONCE per opaque shape and drops fully culled shapes for all 3 passes.
void walkCellNode( Scene * scene, Node * node, bool csmOn, bool wantOpaque, bool wantBlended, bool wantWater,
	bool preCullOpaque, const CellFrustumPlanes * waterFrustum, CellFrameCache & out )
{
	if ( !node || node->isHidden() )
		return;
	if ( auto * sh = dynamic_cast<Shape *>( node ) ) {
		bool isWater = false;
		if ( cellShapeSkipped( scene, sh, isWater ) )
			return;
		if ( isWater ) {
			if ( wantWater ) {
				// Wave 151C: Frustum + camera-cull offscreen water shapes so Concord skips all 66 FarLOD water quads
				if ( waterFrustum && waterFrustum->valid ) {
					const BoundSphere viewBs = sh->viewTrans() * sh->bounds();
					if ( !waterFrustum->sphereVisible( viewBs, 1.15f ) )
						return;
				}
				if ( preCullOpaque ) {
					out.tmpCullRanges.clear();
					if ( wwCellCullCamera( scene, sh, sh->id(), std::int64_t( sh->triangles.size() ), out.tmpCullRanges )
						&& out.tmpCullRanges.empty() )
					{
						return;
					}
				}
				out.water.push_back( sh );
			}
			return;
		}
		const int twin = pickCellTwin( sh, csmOn );
		const int matTwin = ( twin == 5 || twin == 6 ) ? 4 : twin;
		const DirectAlphaState ast = resolveShapeAlphaState( scene, sh, matTwin );
		if ( ast.blendOn ) {
			// Wave 151C: Additive terrain ATXT landSplat layers MUST draw at the end of PassTime::Opaque
			// (before PassTime::Water snapshots waterScene and writes water depth), otherwise underwater
			// quad boundaries with differing BTXT vs ATXT weights show a 1px vertical seam.
			const bool isLandSplat = wwCellLandIs( scene->nifModel, sh->id() );
			if ( isLandSplat ) {
				if ( wantOpaque ) {
					CellFrameCache::ShapeItem item;
					item.sh = sh;
					item.twin = twin;
					item.ast = ast;
					item.isLandSplat = true;
					if ( preCullOpaque ) {
						out.tmpCullRanges.clear();
						item.culled = wwCellCullCamera( scene, sh, sh->id(), std::int64_t( sh->triangles.size() ), out.tmpCullRanges );
						if ( item.culled && out.tmpCullRanges.empty() )
							return;
						if ( item.culled ) {
							item.rangeOff = std::uint32_t( out.cullRangesPool.size() );
							item.rangeCnt = std::uint32_t( out.tmpCullRanges.size() );
							out.cullRangesPool.insert( out.cullRangesPool.end(), out.tmpCullRanges.begin(), out.tmpCullRanges.end() );
						}
					}
					out.landSplat.push_back( item );
				}
			} else if ( wantBlended ) {
				CellFrameCache::ShapeItem item;
				item.sh = sh;
				item.twin = twin;
				item.ast = ast;
				if ( preCullOpaque ) {
					out.tmpCullRanges.clear();
					item.culled = wwCellCullCamera( scene, sh, sh->id(), std::int64_t( sh->triangles.size() ), out.tmpCullRanges );
					if ( item.culled && out.tmpCullRanges.empty() )
						return;
					if ( item.culled ) {
						item.rangeOff = std::uint32_t( out.cullRangesPool.size() );
						item.rangeCnt = std::uint32_t( out.tmpCullRanges.size() );
						out.cullRangesPool.insert( out.cullRangesPool.end(), out.tmpCullRanges.begin(), out.tmpCullRanges.end() );
					}
				}
				out.blended.push_back( item );
			}
		} else if ( wantOpaque ) {
			CellFrameCache::ShapeItem item;
			item.sh = sh;
			item.twin = twin;
			item.ast = ast;
			if ( preCullOpaque ) {
				out.tmpCullRanges.clear();
				item.culled = wwCellCullCamera( scene, sh, sh->id(), std::int64_t( sh->triangles.size() ), out.tmpCullRanges );
				if ( item.culled && out.tmpCullRanges.empty() )
					return;
				if ( item.culled ) {
					item.rangeOff = std::uint32_t( out.cullRangesPool.size() );
					item.rangeCnt = std::uint32_t( out.tmpCullRanges.size() );
					out.cullRangesPool.insert( out.cullRangesPool.end(), out.tmpCullRanges.begin(), out.tmpCullRanges.end() );
				}
			}
			out.opaque.push_back( item );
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
		walkCellNode( scene, child, csmOn, wantOpaque, wantBlended, wantWater, preCullOpaque, waterFrustum, out );
	if ( wantBlended ) {
		if ( ProcLightningController * pl = node->lightning() )
			out.bolts.push_back( pl );
	}
}

void buildCellFrameCache( Scene * scene, bool csmOn, bool wantOpaque, bool wantBlended, bool wantWater,
	bool preCull, const Matrix4 * projForWaterCull, CellFrameCache & out )
{
	out.reset( scene, csmOn );
	CellFrustumPlanes waterFrustum;
	const CellFrustumPlanes * wfPtr = nullptr;
	if ( wantWater && projForWaterCull ) {
		waterFrustum = CellFrustumPlanes::fromProj( *projForWaterCull );
		wfPtr = &waterFrustum;
	}
	for ( Node * root : scene->roots.list() )
		walkCellNode( scene, root, csmOn, wantOpaque, wantBlended, wantWater, preCull, wfPtr, out );
	if ( wantBlended && out.blended.size() > 1 ) {
		// glscene.cpp:822-875 (FXD1): decals draw first; stable_sort preserves welded cell bucket order
		std::stable_sort( out.blended.begin(), out.blended.end(),
			[]( const CellFrameCache::ShapeItem & a, const CellFrameCache::ShapeItem & b ) {
				const bool da = a.sh->wwDecalDrawsFirst();
				const bool db = b.sh->wwDecalDrawsFirst();
				if ( da != db )
					return da;
				return a.sh->viewTrans().translation[2] < b.sh->viewTrans().translation[2];
			} );
	}
}

// ============================================================================
// Wave 151B Lane 2: Per-Shape Material & Texture Handle Cache
// ============================================================================

struct CellShapeMatEntry
{
	std::uint64_t dataGen = 0u;
	int shapeId = -1;
	int vertCount = 0;
	int triCount = 0;
	const BSShaderLightingProperty * sp = nullptr;
	std::uint32_t optionsMask = 0u;
	int twin = -1;

	std::uint64_t meshHandle = 0u;
	FloatVector4 vco { 0.0f, 0.0f, 0.0f, 0.0f };
	bool isDecal = false;
	bool landSplat = false;
	bool ssrMatFlag = false;
	int mulDecal = 0;
	bool hasDecalPom = false;
	float pomSc = 0.0f;
	float pomSteps = 0.0f;
	bool decalAngle = false;
	bool decalMapped = false;
	bool hasXemi = false;
	float xemi[3] = { 0.0f, 0.0f, 0.0f };

	// Cached texture resolution flags & interned slot arrays
	bool hasCube = false;
	bool ownCube = false;
	bool cubeIsSrgb = false;
	bool specOn = false;
	bool hasModelSpaceNormals = false;
	bool hasSrc = false;
	bool hasGs = false;
	bool hasNrm = false;
	bool hasEnvM = false;
	bool hasTp0 = false;
	std::uint8_t matKind = 0u; // 0=none, 1=pbrm, 2=bslighting, 3=bseffect, 4=texturing

	std::array<WwVkPresent::DirectTexSlotBind, 12> fullSlots {};
	std::uint32_t fullSlotCount = 0u;
	std::array<WwVkPresent::DirectTexSlotBind, 4> gbufSlots {};
	std::uint32_t gbufSlotCount = 0u;
};

struct CellShapeMatCacheStore
{
	const NifModel * nif = nullptr;
	std::uint64_t gen = 0u;
	std::unordered_map<const Shape *, CellShapeMatEntry> entries;

	void sync( const NifModel * curNif, std::uint64_t curGen )
	{
		if ( curNif != nif || curGen != gen || entries.size() > 32768u ) {
			entries.clear();
			nif = curNif;
			gen = curGen;
		}
	}
};

CellShapeMatCacheStore & cellShapeMatCache()
{
	static CellShapeMatCacheStore s;
	return s;
}

std::uint32_t cellSceneOptionsMask( const Scene * scene )
{
	std::uint32_t m = 0u;
	if ( !scene || scene->hasOption( Scene::DoLighting ) )        m |= ( 1u << 0 );
	if ( !scene || scene->hasOption( Scene::DoSpecular ) )        m |= ( 1u << 1 );
	if ( !scene || scene->hasOption( Scene::DoGlow ) )            m |= ( 1u << 2 );
	if ( !scene || scene->hasOption( Scene::DoMaterialTint ) )    m |= ( 1u << 3 );
	if ( !scene || scene->hasOption( Scene::DoDetailTextures ) )  m |= ( 1u << 4 );
	if ( !scene || scene->hasOption( Scene::DoNormalMap ) )       m |= ( 1u << 5 );
	if ( !scene || scene->hasOption( Scene::DoCubeMapping ) )     m |= ( 1u << 6 );
	if ( !scene || scene->hasOption( Scene::DoParallax ) )        m |= ( 1u << 7 );
	if ( !scene || scene->hasOption( Scene::DoGloss ) )           m |= ( 1u << 8 );
	if ( !scene || scene->hasOption( Scene::DoBlending ) )        m |= ( 1u << 9 );
	if ( scene && scene->editorBrdf )                             m |= ( 1u << 10 );
	if ( scene && scene->showRefraction )                         m |= ( 1u << 11 );
	if ( scene && scene->selecting )                              m |= ( 1u << 12 );
	if ( wwLookOn( WwLook::DecalParallax ) )                      m |= ( 1u << 13 );
	return m;
}

const CellShapeMatEntry & resolveCellShapeMat( Scene * scene, Shape * sh, int twin, std::uint32_t optMask, std::string & why )
{
	auto & store = cellShapeMatCache();
	auto & e = store.entries[sh];
	const BSShaderLightingProperty * sp = sh->wwShaderLighting();
	const int sid = sh->id();
	const int vc = sh->verts.size();
	const int tc = !sh->indices32.isEmpty() ? int( sh->indices32.size() / 3 ) : int( sh->triangles.size() );
	if ( e.meshHandle != 0u && e.dataGen == sh->wwDataGen && e.shapeId == sid && e.vertCount == vc
		&& e.triCount == tc && e.sp == sp && e.optionsMask == optMask && e.twin == twin )
	{
		return e;
	}

	e = CellShapeMatEntry{};
	e.dataGen = sh->wwDataGen;
	e.shapeId = sid;
	e.vertCount = vc;
	e.triCount = tc;
	e.sp = sp;
	e.optionsMask = optMask;
	e.twin = twin;

	e.meshHandle = uploadShapeMesh( sh, false, why );
	if ( e.meshHandle == 0u )
		return e;

	const NifModel * nif = scene->nifModel;
	const CellTexSlots & ts = cellTexSlots();
	const std::uint8_t defClamp = sp ? clampModeByte( sp->clampMode ) : 3u;

	auto pushFull = [&]( std::uint16_t slotId, std::uint64_t h, std::uint8_t clamp ) {
		if ( h != 0u && slotId != 0u && e.fullSlotCount < e.fullSlots.size() )
			e.fullSlots[e.fullSlotCount++] = WwVkPresent::DirectTexSlotBind{ slotId, h, clamp };
	};
	auto pushGbuf = [&]( std::uint16_t slotId, std::uint64_t h, std::uint8_t clamp ) {
		if ( h != 0u && slotId != 0u && e.gbufSlotCount < e.gbufSlots.size() )
			e.gbufSlots[e.gbufSlotCount++] = WwVkPresent::DirectTexSlotBind{ slotId, h, clamp };
	};
	auto addTex = [&]( std::uint16_t slotId, const QString & path, std::uint8_t clamp, bool cube = false, bool forGbuf = false ) -> bool {
		const std::uint64_t h = directTexForPath( nif, path, cube );
		if ( h != 0u ) {
			pushFull( slotId, h, clamp );
			if ( forGbuf )
				pushGbuf( slotId, h, clamp );
			return true;
		}
		return false;
	};

	const int matTwin = ( twin == 5 || twin == 6 ) ? 4 : twin;
	e.vco = computeVertexColorOverride( scene, sh, sp, matTwin );
	e.isDecal = ( twin == 8 || twin == 10 || sh->wwSurfaceDecal() );

	const Material * shapeMat = ( sp && sp->getMaterial() && sp->getMaterial()->isValid() ) ? sp->getMaterial() : nullptr;
	e.ssrMatFlag = shapeMat && shapeMat->isShaderMaterial() && shapeMat->hasEnvironmentMapping()
		&& ( ( shapeMat->commonShaderFlags1() & 0x0040U ) != 0U );
	e.landSplat = scene && wwCellLandIs( scene->nifModel, sid );
	if ( shapeMat && shapeMat->hasAlphaBlend() && ( !scene || scene->hasOption( Scene::DoBlending ) )
		&& shapeMat->alphaSourceBlend() == 4u )
	{
		e.mulDecal = shapeMat->alphaDestinationBlend() == 1u ? 1 : shapeMat->alphaDestinationBlend() == 2u ? 2 : 0;
	}
	if ( scene ) {
		if ( wwLookOn( WwLook::DecalParallax ) && wwCellDecalPomFor( scene->nifModel, sid, e.pomSc, e.pomSteps ) )
			e.hasDecalPom = true;
		if ( wwCellDecalAngleFor( scene->nifModel, sid ) ) {
			e.decalAngle = true;
			e.decalMapped = wwCellDecalMappedFor( scene->nifModel, sid );
			e.vco = FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f );
		}
	}

	const bool doLight = !scene || scene->hasOption( Scene::DoLighting );
	const bool doNormal = doLight && ( !scene || scene->hasOption( Scene::DoNormalMap ) );
	const bool doParallax = !scene || scene->hasOption( Scene::DoParallax );

	if ( sp && ( twin == 5 || twin == 6 ) ) {
		e.matKind = 1u;
		const auto * lspMsn = sh->wwLightingShader();
		e.hasModelSpaceNormals = doNormal && lspMsn
			&& const_cast<BSLightingShaderProperty *>( lspMsn )->hasSF1( ShaderFlags::SLSF1_Model_Space_Normals );
		const PbrmMaterial & m = sp->pbrm;
		if ( ( m.v7Routing0[0] & 1u ) != 0u ) {
			const std::uint32_t v7Slots[PbrmMaterial::kV7MaxTextures] = {
				ts.BaseMap, ts.NormalMap, ts.RmaosMap, ts.EmissiveMap, ts.SpecColorMap, ts.TintMaskMap
			};
			for ( int ti = 0; ti < PbrmMaterial::kV7MaxTextures; ti++ ) {
				if ( ti < m.v7TextureCount && m.v7Textures[ti].enabled && !m.v7Textures[ti].lookupPath.isEmpty() )
					addTex( v7Slots[ti], m.v7Textures[ti].lookupPath, defClamp, false, true );
			}
		} else {
			if ( m.baseColor.enabled && !m.baseColor.lookupPath.isEmpty() )
				addTex( ts.BaseMap, m.baseColor.lookupPath, defClamp, false, true );
			if ( m.normal.enabled && !m.normal.lookupPath.isEmpty() )
				addTex( ts.NormalMap, m.normal.lookupPath, defClamp, false, true );
			if ( m.rmaos.enabled && !m.rmaos.lookupPath.isEmpty() )
				addTex( ts.RmaosMap, m.rmaos.lookupPath, defClamp );
			if ( m.emissive.enabled && !m.emissive.lookupPath.isEmpty() )
				addTex( ts.EmissiveMap, m.emissive.lookupPath, defClamp );
			if ( m.specularColor.enabled && !m.specularColor.lookupPath.isEmpty() )
				addTex( ts.SpecColorMap, m.specularColor.lookupPath, defClamp );
			if ( m.tintMask.enabled && !m.tintMask.lookupPath.isEmpty() )
				addTex( ts.TintMaskMap, m.tintMask.lookupPath, defClamp );
		}
		if ( m.hlodSkyVis.enabled && m.hlodSkyVis.pathValid && !m.hlodSkyVis.lookupPath.isEmpty() )
			addTex( ts.HlodSkyVisMap, m.hlodSkyVis.lookupPath, defClamp );
	} else if ( const auto * lsp = sh->wwLightingShader() ) {
		e.matKind = 2u;
		auto * lspMut = const_cast<BSLightingShaderProperty *>( lsp );
		addTex( ts.BaseMap, lsp->fileName( 0 ), defClamp, false, true );
		addTex( ts.NormalMap, lsp->fileName( 1 ), defClamp, false, true );
		if ( lsp->hasGlowMap )
			addTex( ts.GlowMap, lsp->fileName( 2 ), defClamp );
		if ( lsp->bsVersion >= 155u )
			addTex( ts.LightMask, lsp->fileName( 2 ), defClamp );
		if ( lsp->greyscaleColor )
			addTex( ts.GreyscaleMap, lsp->fileName( 3 ), 0u );
		if ( lsp->hasDetailMask )
			addTex( ts.DetailMask, lsp->fileName( 3 ), defClamp );
		if ( lsp->hasHeightMap )
			addTex( ts.HeightMap, lsp->fileName( 3 ), defClamp, false, doParallax );
		const QString ownCubePath = lsp->fileName( 4 );
		std::uint64_t cubeHandle = 0u;
		if ( !ownCubePath.isEmpty() ) {
			cubeHandle = directTexForPath( nif, ownCubePath, true );
			e.ownCube = ( cubeHandle != 0u );
		}
		if ( cubeHandle == 0u && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 130u ) ) {
			const QString cubePath = defaultCubePathFor( lsp->bsVersion );
			if ( !cubePath.isEmpty() )
				cubeHandle = directTexForPath( nif, cubePath, true );
		}
		e.hasCube = ( cubeHandle != 0u );
		if ( e.hasCube ) {
			pushFull( ts.CubeMap, cubeHandle, 0u );
			e.cubeIsSrgb = e.ownCube && directTexIsSrgb( cubeHandle );
		}
		if ( lsp->useEnvironmentMask )
			addTex( ts.EnvironmentMap, lsp->fileName( 5 ), defClamp );
		if ( lsp->hasTintMask )
			addTex( ts.TintMask, lsp->fileName( 6 ), defClamp );
		if ( lsp->hasMultiLayerParallax )
			addTex( ts.InnerMap, lsp->fileName( 6 ), defClamp );
		addTex( ts.SpecularMap, lsp->fileName( 7 ), defClamp );
		if ( lsp->hasBacklight )
			addTex( ts.BacklightMap, lsp->fileName( 7 ), defClamp );

		e.hasModelSpaceNormals = doNormal && lspMut->hasSF1( ShaderFlags::SLSF1_Model_Space_Normals );
		e.specOn = ( shapeMat && shapeMat->isShaderMaterial() )
			? static_cast<const ShaderMaterial *>( shapeMat )->specularEnabled()
			: lspMut->hasSF1( ShaderFlags::SLSF1_Specular );
		if ( scene && wwCellXemiFor( scene->nifModel, sid, e.xemi ) )
			e.hasXemi = true;
	} else if ( const auto * esp = dynamic_cast<const BSEffectShaderProperty *>( sp ) ) {
		e.matKind = 3u;
		e.hasSrc = esp->hasSourceTexture && addTex( ts.BaseMap, esp->fileName( 0 ), defClamp, false, true );
		e.hasGs = esp->hasGreyscaleMap && addTex( ts.GreyscaleMap, esp->fileName( 1 ), 0u );
		QString cubePath = esp->fileName( 2 );
		if ( cubePath.isEmpty() && esp->hasEnvironmentMap )
			cubePath = defaultCubePathFor( esp->bsVersion );
		e.hasCube = esp->hasEnvironmentMap && !cubePath.isEmpty() && addTex( ts.CubeMap, cubePath, 0u, true );
		e.hasNrm = esp->hasNormalMap && addTex( ts.NormalMap, esp->fileName( 3 ), defClamp, false, true );
		e.hasEnvM = esp->hasEnvironmentMask && addTex( ts.SpecularMap, esp->fileName( 4 ), defClamp );
	} else if ( twin == 15 ) {
		e.matKind = 4u;
		if ( const auto * tp = sh->findProperty<TexturingProperty>() ) {
			const QString basePath = tp->fileName( 0 );
			e.hasTp0 = !basePath.isEmpty() && addTex( ts.textureUnits0, basePath, 3u, false, true );
		}
	}

	return e;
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
	addShared( "ussContactMap", g.ussContactKey, 0, 0, false );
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

void stampCellFrameUniformsFast( const CellTwinLayout & lay,
	std::vector<std::uint8_t> & vsBuf, std::vector<std::uint8_t> & psBuf,
	const Scene * scene, const WwVkCellFrameGlobals & g, int probeMode, bool isBlended, bool isDecal )
{
	const CellPsOff & P = lay.ps;
	const CellVsOff & V = lay.vs;

	// world = R^T (posView - t) / sc (matches celllights.cpp:2022-2031 & lookdev fogView)
	if ( scene ) {
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		putFloat( psBuf, P.fxDistScale, 1.0f / sc );
		for ( int k = 0; k < 3; k++ ) {
			float w = 0.0f;
			for ( int j = 0; j < 3; j++ )
				w -= vt.rotation( j, k ) * vt.translation[j];
			putVec4Arr( psBuf, P.cellRow, k, vt.rotation( 0, k ) / sc,
				vt.rotation( 1, k ) / sc, vt.rotation( 2, k ) / sc, w / sc );
		}
		float zr[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		for ( int k = 0; k < 3; k++ ) {
			zr[k] = vt.rotation( k, 2 ) / sc;
			zr[3] -= vt.rotation( k, 2 ) * vt.translation[k] / sc;
		}
		if ( !g.cellInterior ) {
			float gzFrame = 0.0f, gxyFrame[2] = { 0.0f, 0.0f }, ghFrame = 0.0f;
			wwLookdevGroundFrame( const_cast<Scene *>( scene ), gzFrame, gxyFrame, ghFrame );
			zr[3] -= gzFrame;
		}
		putVec4( psBuf, P.fogView, zr[0], zr[1], zr[2], zr[3] );
		putFloat( psBuf, P.fogDistScale, 1.0f / sc );
	}

	putBool( psBuf, P.cellOn, g.cellOn );
	putBool( psBuf, P.cellInterior, g.cellInterior );
	putBool( psBuf, P.cellHasDir, g.cellHasDir );
	putBool( psBuf, P.cellHasDalc, g.cellHasDalc );
	putBool( psBuf, P.cellExtDalc, g.cellExtDalc );
	for ( int c = 0; c < 3; c++ ) {
		putVec4Arr( psBuf, P.cellDalc, c,
			g.cellDalc[c * 4 + 0], g.cellDalc[c * 4 + 1], g.cellDalc[c * 4 + 2], g.cellDalc[c * 4 + 3] );
	}
	putBool( psBuf, P.cellIsOn, g.cellIsOn );
	putBool( psBuf, P.cellIsLinear, g.cellIsLinear );
	putBool( psBuf, P.cellIsLutOn, g.cellIsLutOn );
	putBool( psBuf, P.cellIsVanCurve, g.cellIsVanCurve );
	putFloat( psBuf, P.cellIsExposure, g.cellIsExposure );
	putFloat( psBuf, P.cellIsE, g.cellIsE );
	putFloat( psBuf, P.cellIsAdapted, g.cellIsAdapted );
	putVec3( psBuf, P.cellIsCine, g.cellIsCine[0], g.cellIsCine[1], g.cellIsCine[2] );
	putVec4( psBuf, P.cellIsTint, g.cellIsTint[0], g.cellIsTint[1], g.cellIsTint[2], g.cellIsTint[3] );
	putInt( psBuf, P.cellIsRed, g.cellIsRed );
	putVec3( psBuf, P.cellIsWbD, g.cellIsWbD[0], g.cellIsWbD[1], g.cellIsWbD[2] );
	putFloat( psBuf, P.cellSunScale, g.cellSunScale );
	putFloat( psBuf, P.cellSkyVis, g.cellSkyVis );
	putInt( psBuf, P.cellRed, g.cellRed );
	putFloat( psBuf, P.cellFxEmitK, g.cellFxEmitK );
	putFloat( psBuf, P.cellFxUnlitK, g.cellFxUnlitK );
	putVec4( psBuf, P.cellLightPhys, g.cellLightPhys[0], g.cellLightPhys[1], g.cellLightPhys[2], g.cellLightPhys[3] );
	putVec4( psBuf, P.cellLightPhysB, g.cellLightPhysB[0], g.cellLightPhysB[1], g.cellLightPhysB[2], g.cellLightPhysB[3] );
	putVec3( psBuf, P.cellDirTo, g.cellDirTo[0], g.cellDirTo[1], g.cellDirTo[2] );
	putVec3( psBuf, P.cellDirColor, g.cellDirColor[0], g.cellDirColor[1], g.cellDirColor[2] );
	putVec3( psBuf, P.cellCenter, g.cellCenter[0], g.cellCenter[1], g.cellCenter[2] );
	putInt( psBuf, P.cellLightCount, g.cellLightCount );
	putBool( psBuf, P.cellClusterOn, g.cellClusterOn );
	if ( g.cellClusterOn ) {
		putVec4( psBuf, P.cellClusterDims, g.cellClusterDims[0], g.cellClusterDims[1], g.cellClusterDims[2], g.cellClusterDims[3] );
		putVec2( psBuf, P.cellClusterOrigin, g.cellClusterOrigin[0], g.cellClusterOrigin[1] );
		putVec4( psBuf, P.cellClusterDepth, g.cellClusterDepth[0], g.cellClusterDepth[1], g.cellClusterDepth[2], g.cellClusterDepth[3] );
		putVec2( psBuf, P.cellClusterLog, g.cellClusterLog[0], g.cellClusterLog[1] );
		putInt( psBuf, P.cellClusterBase, g.cellClusterBase );
	}
	putBool( psBuf, P.cellShadowOn, g.cellShadowOn );
	putFloat( psBuf, P.cellShadowTexel, g.cellShadowTexel );
	putBool( psBuf, P.ussOn, g.ussOn );
	putBool( psBuf, P.ussCsmOn, g.ussCsmOn );
	putBool( psBuf, P.ussContactOn, g.ussContactOn );
	putVec2( psBuf, P.ussContactInvSize, g.ussContactInvSize[0], g.ussContactInvSize[1] );
	putBool( psBuf, P.ussCloudOn, g.ussCloudOn );
	if ( g.ussCloudOn ) {
		putMat4Ptr( psBuf, P.ussCloudFromView, g.ussCloudFromView );
		putVec4( psBuf, P.ussCloudFar, g.ussCloudFar[0], g.ussCloudFar[1], g.ussCloudFar[2], g.ussCloudFar[3] );
	}

	const float invW = g.viewW > 0 ? 1.0f / float( g.viewW ) : 0.0f;
	const float invH = g.viewH > 0 ? 1.0f / float( g.viewH ) : 0.0f;
	const bool aoHere = ( probeMode == 0 ) && g.cellAoOn && ( !isBlended || isDecal );
	const bool aoDecalHere = ( probeMode == 0 ) && g.cellAoDecalOn && ( !isBlended || isDecal );
	const bool ssgiHere = ( probeMode == 0 ) && g.cellSsgiOn && !isBlended;
	const bool ssrHere = ( probeMode == 0 ) && g.cellSsrOn && !isBlended;
	putBool( psBuf, P.cellAoOn, aoHere );
	putVec4( psBuf, P.cellAoRect, 0.0f, 0.0f, invW, invH );
	putInt( psBuf, P.cellAoEarly, ( probeMode == 20 ) ? 1 : 0 );
	putBool( psBuf, P.cellAoDecalOn, aoDecalHere );
	putVec4( psBuf, P.cellAoDecalRect, 0.0f, 0.0f, 0.0f, 0.0f );
	putBool( psBuf, P.cellSsgiOn, ssgiHere );
	putVec4( psBuf, P.cellSsgiRect, 0.0f, 0.0f, invW, invH );
	putVec2( psBuf, P.cellSsgiK, 1.0f, 1.0f );
	putInt( psBuf, P.cellSsgiRed, 0 );
	putBool( psBuf, P.cellSsrOn, ssrHere );
	putVec4( psBuf, P.cellSsrRect, 0.0f, 0.0f, invW, invH );
	putBool( psBuf, P.cellSsrMat, false );
	const bool ctHere = ( probeMode == 0 ) && ( g.gbufKey != 0 ) && g.isPersp && ( !isBlended || isDecal ) && wwLookOn( WwLook::ContactLocal );
	const bool dgHere = ( probeMode == 0 ) && isDecal && ( g.gbufKey != 0 );
	const float gw = float( g.gbufW > 0 ? g.gbufW : g.viewW );
	const float gh = float( g.gbufH > 0 ? g.gbufH : g.viewH );
	putBool( psBuf, P.cellCtOn, ctHere );
	if ( ctHere ) {
		putVec4( psBuf, P.cellCtProj, g.projDiag[0], g.projDiag[1], g.projDiag[2], g.projDiag[3] );
		putVec4( psBuf, P.cellCtRect, 0.0f, 0.0f, gw, gh );
		putInt( psBuf, P.cellCtRed, 0 );
	}
	putBool( psBuf, P.wwDecalGbufOn, dgHere );
	if ( dgHere )
		putVec4( psBuf, P.wwDecalGbufRect, 0.0f, 0.0f, gw, gh );
	putVec4( psBuf, P.volRect, 0.0f, 0.0f, invW, invH );
	putBool( psBuf, P.fogOn, g.fogOn );
	putFloat( psBuf, P.fogUnit, g.fogUnit );
	for ( int k = 0; k < 6; k++ ) {
		putVec4Arr( psBuf, P.fogK, k,
			g.fogK[k * 4 + 0], g.fogK[k * 4 + 1], g.fogK[k * 4 + 2], g.fogK[k * 4 + 3] );
	}
	putVec4( psBuf, P.fogSun, g.fogSun[0], g.fogSun[1], g.fogSun[2], g.fogSun[3] );
	putVec4( psBuf, P.fogSunColour, g.fogSunColour[0], g.fogSunColour[1], g.fogSunColour[2], g.fogSunColour[3] );
	putVec4( psBuf, P.fogNight, g.fogNight[0], g.fogNight[1], g.fogNight[2], g.fogNight[3] );
	putFloat( psBuf, P.fogNightHue, g.fogNightHue );
	putBool( psBuf, P.volOn, g.volOn );
	putBool( psBuf, P.volFarClamp, g.volFarClamp );
	putVec4( psBuf, P.volSlices, g.volSlices[0], g.volSlices[1], g.volSlices[2], g.volSlices[3] );
	putVec4( psBuf, P.volFar, g.volFar[0], g.volFar[1], g.volFar[2], g.volFar[3] );
	putVec4( psBuf, P.volPack, g.volPack[0], g.volPack[1], g.volPack[2], g.volPack[3] );
	putVec4( psBuf, P.volPackDims, g.volPackDims[0], g.volPackDims[1], g.volPackDims[2], g.volPackDims[3] );
	putVec4( psBuf, P.volAirMed, g.volAirMed[0], g.volAirMed[1], g.volAirMed[2], g.volAirMed[3] );
	putVec4( psBuf, P.volAirLayer, g.volAirLayer[0], g.volAirLayer[1], g.volAirLayer[2], g.volAirLayer[3] );
	putVec4( psBuf, P.volAirGround, g.volAirGround[0], g.volAirGround[1], g.volAirGround[2], g.volAirGround[3] );
	putVec4( psBuf, P.volAirTerrU, g.volAirTerrU[0], g.volAirTerrU[1], g.volAirTerrU[2], g.volAirTerrU[3] );
	putVec4( psBuf, P.volAirTerrV, g.volAirTerrV[0], g.volAirTerrV[1], g.volAirTerrV[2], g.volAirTerrV[3] );
	putVec4( psBuf, P.volAirTerrFU, g.volAirTerrFU[0], g.volAirTerrFU[1], g.volAirTerrFU[2], g.volAirTerrFU[3] );
	putVec4( psBuf, P.volAirTerrFV, g.volAirTerrFV[0], g.volAirTerrFV[1], g.volAirTerrFV[2], g.volAirTerrFV[3] );
	putFloat( psBuf, P.volAirTerrRef, g.volAirTerrRef );
	putInt( psBuf, P.volAirFlags, g.volAirFlags );
	putInt( psBuf, P.volProbe, g.volProbe );
	putInt( psBuf, P.volFogBlend, g.volFogBlend );
	putVec4( psBuf, P.atAp, g.atApOn ? 1.0f : 0.0f, g.atApMaxKm, g.atApOn ? g.atApKmPerView : 0.0f,
		g.atApOn ? float( std::max( g.atApN, 1 ) ) : 1.0f );
	putVec4( psBuf, P.atApProj, g.atApProj[0], g.atApProj[1], g.atApProj[2], g.atApProj[3] );
	putFloat( psBuf, P.atApDouble, g.atApDouble );
	putInt( psBuf, P.atApSkyRule, g.atApSkyRule );
	putInt( psBuf, P.cellProbe, probeMode );
	putFloat( psBuf, P.cellProbeGain, 1.0f );
	putFloat( psBuf, P.wwSplitX, ( probeMode == 0 || probeMode == 6 ) ? g_wwVkSplitX : -1.0f );
	putInt( psBuf, P.wwFlatChannel, g_wwVkFlatChannel );

	putFloat( vsBuf, V.farSwayAmp, g.farSwayAmp );
	putFloat( vsBuf, V.farSwayTime, g.farSwayTime );
	putVec4( vsBuf, V.farSwayBlock, g.farSwayBlock[0], g.farSwayBlock[1], g.farSwayBlock[2], g.farSwayBlock[3] );
}

// Per-pass template cache (stamped ONCE per (twin, rt, probeMode, isBlended, isDecal) per pass)
struct CellPassTemplate
{
	std::uint32_t key = UINT32_MAX;
	std::uint32_t passStamp = 0u;
	std::vector<std::uint8_t> vsTpl;
	std::vector<std::uint8_t> psTpl;
};

struct CellPassScratch
{
	std::uint32_t passStamp = 0u;
	std::array<CellPassTemplate, 16> tpls {};
	std::vector<std::uint8_t> vsBuf;
	std::vector<std::uint8_t> psBuf;
	std::vector<FloatVector4> bonePalette;
	std::uint32_t optionsMask = 0u;
	float mipBias = 0.0f;

	void beginPass( const Scene * scene )
	{
		if ( ++passStamp == 0u ) {
			for ( auto & t : tpls )
				t.passStamp = 0u;
			passStamp = 1u;
		}
		optionsMask = cellSceneOptionsMask( scene );
		mipBias = wwTaa2MipBias();
	}

	const CellPassTemplate & getTemplate( const CellTwinLayout & lay, int twin, bool rtVariant,
		int probeMode, bool isBlended, bool isDecal, const Scene * scene, const WwVkCellFrameGlobals & fg )
	{
		const std::uint32_t key = ( std::uint32_t( twin & 0xFF ) << 12 )
			| ( std::uint32_t( rtVariant ? 1u : 0u ) << 11 )
			| ( std::uint32_t( probeMode & 0xFF ) << 2 )
			| ( std::uint32_t( isBlended ? 1u : 0u ) << 1 )
			| std::uint32_t( isDecal ? 1u : 0u );
		CellPassTemplate * freeSlot = nullptr;
		for ( auto & t : tpls ) {
			if ( t.passStamp == passStamp && t.key == key )
				return t;
			if ( !freeSlot && t.passStamp != passStamp )
				freeSlot = &t;
		}
		CellPassTemplate & dst = freeSlot ? *freeSlot : tpls[0];
		dst.key = key;
		dst.passStamp = passStamp;
		dst.vsTpl.assign( lay.vsBytes, std::uint8_t( 0 ) );
		dst.psTpl.assign( lay.psBytes, std::uint8_t( 0 ) );
		stampCellFrameUniformsFast( lay, dst.vsTpl, dst.psTpl, scene, fg, probeMode, isBlended, isDecal );
		return dst;
	}
};

CellPassScratch & cellPassScratch()
{
	static CellPassScratch s;
	return s;
}

void emitCellShapeFast( Scene * scene, const CellFrameCache::ShapeItem & item,
	const std::vector<std::uint32_t> & cullRangesPool,
	const WwVkCellFrameGlobals & fg, int twin, bool rtVariant, int probeMode,
	std::uint32_t stencilRef, std::uint32_t stencilWriteMask, CellPassScratch & scratch, std::string & why )
{
	Shape * sh = item.sh;
	const CellShapeMatEntry & mat = resolveCellShapeMat( scene, sh, twin, scratch.optionsMask, why );
	if ( mat.meshHandle == 0u )
		return;

	const CellTwinLayout & lay = cellLayoutForTwin( twin, rtVariant );
	if ( !lay.valid )
		return;

	const DirectAlphaState & ast = item.ast;
	// Land splat layers are additive terrain surfaces drawn in PassTime::Opaque; keep opaque AO/SSGI/SSR/contact flags.
	const bool tplBlended = ast.blendOn && !item.isLandSplat;
	const CellPassTemplate & tpl = scratch.getTemplate( lay, twin, rtVariant, probeMode, tplBlended, mat.isDecal, scene, fg );

	scratch.vsBuf.resize( tpl.vsTpl.size() );
	if ( !tpl.vsTpl.empty() )
		std::memcpy( scratch.vsBuf.data(), tpl.vsTpl.data(), tpl.vsTpl.size() );
	scratch.psBuf.resize( tpl.psTpl.size() );
	if ( !tpl.psTpl.empty() )
		std::memcpy( scratch.psBuf.data(), tpl.psTpl.data(), tpl.psTpl.size() );

	const CellVsOff & V = lay.vs;
	const CellPsOff & P = lay.ps;
	auto & vsBuf = scratch.vsBuf;
	auto & psBuf = scratch.psBuf;

	const Transform mvTrans = sh->viewTrans();
	putMat4( vsBuf, V.modelViewMatrix, mvTrans.toMatrix4() );
	putMat3( vsBuf, V.normalMatrix, mvTrans.rotation );
	putMat3( psBuf, P.normalMatrix, mvTrans.rotation );

	const void * bonePtr = nullptr;
	std::size_t boneBytes = 0u;
	if ( sh->wwGpuSkinned() ) {
		const auto & src = sh->wwBoneTransforms();
		auto & bp = scratch.bonePalette;
		bp.assign( 256u * 3u, FloatVector4( 0.0f ) );
		for ( std::size_t bi = 0; bi < 256u; bi++ ) {
			bp[bi * 3u + 0u] = FloatVector4( 1.0f, 0.0f, 0.0f, 0.0f );
			bp[bi * 3u + 1u] = FloatVector4( 0.0f, 1.0f, 0.0f, 0.0f );
			bp[bi * 3u + 2u] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
		}
		const std::size_t copyVecs = std::min<std::size_t>( src.size(), 256u * 3u );
		if ( copyVecs > 0 )
			std::memcpy( bp.data(), src.data(), copyVecs * sizeof( FloatVector4 ) );
		bonePtr = bp.data();
		boneBytes = bp.size() * sizeof( FloatVector4 );
	}

	WwVkPresent::DirectDraw d;
	d.twin = twin;
	d.rtVariant = rtVariant;
	d.meshHandle = mat.meshHandle;
	d.firstIndex = 0u;
	d.indexCount = !sh->indices32.isEmpty() ? std::uint32_t( sh->indices32.size() ) : ( std::uint32_t( sh->triangles.size() ) * 3u );
	// Wave 151B Lane 1: pass-level GlobalUniforms bound via directSetPassGlobalUbo()
	d.globalUbo = nullptr;
	d.globalBytes = 0u;
	d.boneUbo = bonePtr;
	d.boneBytes = boneBytes;
	d.twoSided = ast.twoSided;
	d.depthTest = ast.depthTest;
	d.depthWrite = ( probeMode == 20 ) ? true : ( probeMode == 60 ) ? false : ast.depthWrite;
	d.depthFunc = ( probeMode == 60 ) ? 6u : ast.depthFunc;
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

	putVec4( vsBuf, V.vertexColorOverride, mat.vco[0], mat.vco[1], mat.vco[2], mat.vco[3] );
	putVec4( psBuf, P.vertexColorOverride, mat.vco[0], mat.vco[1], mat.vco[2], mat.vco[3] );
	/* item 3 (LOD plan 10.1, near/far AO, 2026-12-20): a far LOD shape's baked grey goes where GL's run sends it
	 * (bsshape.cpp CellFarInst::vcAoType -> cellfarinst.cpp vcAoUniform -> fo4_default_vs farVcAo): the flat far copy's
	 * grey (type 1) to the one AO rule (wwFarAo, cell_ao.glsl cellAoShared), the far ground's mask-sheet B (type 2) to
	 * the ambient's sky occlusion (wwFarSkyVis). This walk never wrote farVcAo, so it stayed 0 and the grey tinted the
	 * albedo: squared in linear light and on the sun as well -- far land 3.0-3.2x darker than with the AO row off,
	 * where GL darkens the ambient alone. Written for every shape (0 elsewhere: the scratch block is reused).
	 * Red WW_LODL_AO_RED=albedo: w 1, the grey stays in the vertex colour (the look before this); =nopbr on PBR. */
	{
		auto key01 = []( const char * name ) {
			bool ok = false;
			const float v = wwEnvStr( name ).trimmed().toFloat( &ok );
			return ok ? std::clamp( v, 0.0f, 1.0f ) : 1.0f;
		};
		WW_SWITCH_STATIC( float, vcAoMax, key01( "WW_LODL_AO_MAX" ) );
		WW_SWITCH_STATIC( float, vcSkyMax, key01( "WW_LODL_SKY_MAX" ) );
		WW_SWITCH_STATIC( QByteArray, vcRed, wwEnv( "WW_LODL_AO_RED" ).trimmed() );
		int vcType = V.farVcAo.valid() ? CellFarInst::vcAoType( sh->getName() ) : 0;
		if ( vcType && mat.matKind == 1u && vcRed == "nopbr" )
			vcType = 0;
		putVec4( vsBuf, V.farVcAo, vcAoMax, vcSkyMax, float( vcType ), vcRed == "albedo" ? 1.0f : 0.0f );
	}
	putInt( psBuf, P.alphaFlags, ast.alphaFlags );
	putFloat( psBuf, P.alphaThreshold, ast.alphaThreshold );
	putBool( psBuf, P.doubleSided, ast.twoSided );
	putBool( psBuf, P.landSplat, mat.landSplat );
	putFloat( psBuf, P.wwMipBias, scratch.mipBias );

	const BSShaderLightingProperty * sp = mat.sp;
	const bool isGbuf = ( probeMode == 20 );

	if ( isGbuf ) {
		// Fast G-Buffer pass (probeMode == 20): minimal textures (BaseMap, NormalMap, HeightMap) & geometry/cutout uniforms only
		d.texSlots = mat.gbufSlotCount ? mat.gbufSlots.data() : nullptr;
		d.texSlotCount = mat.gbufSlotCount;
		if ( mat.matKind == 1u && sp ) {
			const PbrmMaterial & m = sp->pbrm;
			putInt( psBuf, P.pbrFeatures, std::int32_t( m.features ) );
			putInt( psBuf, P.pbrV7Swizzle, std::int32_t( m.v7Swizzle ) );
			putUVec4( psBuf, P.pbrV7Routing0, m.v7Routing0[0], m.v7Routing0[1], m.v7Routing0[2], m.v7Routing0[3] );
			putUVec4( psBuf, P.pbrV7Routing1, m.v7Routing1[0], m.v7Routing1[1], m.v7Routing1[2], m.v7Routing1[3] );
			putFloat( psBuf, P.pbrOpacity, m.opacity );
			putFloat( psBuf, P.pbrNormalStrength, m.normalStrength );
			putBool( psBuf, P.hasModelSpaceNormals, mat.hasModelSpaceNormals );
			putInt( psBuf, P.pbrComposition, std::clamp( m.composition, 0, 7 ) );
			putFloat( psBuf, P.pbrGlobalOpacity, m.globalOpacity );
			putFloat( psBuf, P.pbrAlphaThreshold, m.alphaThreshold );
			putBool( psBuf, P.pbrAlphaConst, m.alphaSourceConstant );
			putVec2( psBuf, P.uvScale, sp->uvScale.x, sp->uvScale.y );
			putVec2( psBuf, P.uvOffset, sp->uvOffset.x, sp->uvOffset.y );
			const auto * lsp = sh->wwLightingShader();
			putFloat( psBuf, P.alpha, lsp ? lsp->alpha : 1.0f );
		} else if ( mat.matKind == 2u ) {
			const auto * lsp = sh->wwLightingShader();
			if ( lsp ) {
				const bool doParallax = ( scratch.optionsMask & ( 1u << 7 ) ) != 0u;
				putVec2( psBuf, P.uvScale, lsp->uvScale.x, lsp->uvScale.y );
				putVec2( psBuf, P.uvOffset, lsp->uvOffset.x, lsp->uvOffset.y );
				putBool( psBuf, P.hasModelSpaceNormals, mat.hasModelSpaceNormals );
				putBool( psBuf, P.hasHeightMap, lsp->hasHeightMap && doParallax );
				putFloat( psBuf, P.alpha, lsp->alpha );
				const bool treeAnim = sh->wwTreeAnim();
				putBool( psBuf, P.lodTreeAnim, treeAnim );
				putBool( vsBuf, V.lodTreeAnim, treeAnim );
			}
		} else if ( mat.matKind == 4u && mat.hasTp0 ) {
			putVec2( psBuf, P.tex0UvCenter, 0.5f, 0.5f );
			putVec2( psBuf, P.tex0UvScale, 1.0f, 1.0f );
			putVec2( psBuf, P.tex0UvOffset, 0.0f, 0.0f );
			putFloat( psBuf, P.tex0UvRotation, 0.0f );
			putInt( psBuf, P.tex0CoordSet, 0 );
			putInt( psBuf, P.tex0TextureUnit, 1 );
		}
	} else {
		// Full shading / SSR scene pass
		d.texSlots = mat.fullSlotCount ? mat.fullSlots.data() : nullptr;
		d.texSlotCount = mat.fullSlotCount;

		putBool( psBuf, P.cellSsrMat, mat.ssrMatFlag );
		putInt( psBuf, P.landSplatDbg, wwLandSplatDbg() );	// Wave 282G: guard / red edgepass / probe edge as GL sets it (was 0)
		if ( mat.mulDecal != 0 )
			putInt( psBuf, P.wwMulDecal, mat.mulDecal );
		if ( mat.hasDecalPom )
			putVec2( psBuf, P.wwDecalPom, mat.pomSc, mat.pomSteps );
		if ( mat.decalAngle ) {
			putBool( psBuf, P.wwDecalAngle, true );
			putBool( psBuf, P.wwDecalMapped, mat.decalMapped );
		}

		const bool doLight = ( scratch.optionsMask & ( 1u << 0 ) ) != 0u;
		const bool doSpec = ( scratch.optionsMask & ( 1u << 1 ) ) != 0u;
		const bool doGlow = ( scratch.optionsMask & ( 1u << 2 ) ) != 0u;
		const bool useMaterialTint = ( scratch.optionsMask & ( 1u << 3 ) ) != 0u;
		const bool useDetailTextures = ( scratch.optionsMask & ( 1u << 4 ) ) != 0u;
		const bool doNormal = doLight && ( ( scratch.optionsMask & ( 1u << 5 ) ) != 0u );
		const bool doCube = doLight && ( ( scratch.optionsMask & ( 1u << 6 ) ) != 0u );
		const bool doParallax = ( scratch.optionsMask & ( 1u << 7 ) ) != 0u;
		const bool doGloss = ( scratch.optionsMask & ( 1u << 8 ) ) != 0u;

		if ( mat.matKind == 1u && sp ) {
			const PbrmMaterial & m = sp->pbrm;
			putInt( psBuf, P.pbrFeatures, std::int32_t( m.features ) );
			putInt( psBuf, P.pbrV7Swizzle, std::int32_t( m.v7Swizzle ) );
			putUVec4( psBuf, P.pbrV7Routing0, m.v7Routing0[0], m.v7Routing0[1], m.v7Routing0[2], m.v7Routing0[3] );
			putUVec4( psBuf, P.pbrV7Routing1, m.v7Routing1[0], m.v7Routing1[1], m.v7Routing1[2], m.v7Routing1[3] );
			putVec4( psBuf, P.pbrCoatParams, m.coatWeight, m.coatRoughness, m.coatIor, m.coatDarkening );
			putVec3( psBuf, P.pbrCoatColor, srgbToLinearScalar( m.coatColor[0] ),
				srgbToLinearScalar( m.coatColor[1] ), srgbToLinearScalar( m.coatColor[2] ) );
			putFloat( psBuf, P.pbrBaseWeight, m.baseWeight );
			putVec4( psBuf, P.pbrFuzzParams, srgbToLinearScalar( m.fuzzColor[0] ),
				srgbToLinearScalar( m.fuzzColor[1] ), srgbToLinearScalar( m.fuzzColor[2] ), m.fuzzWeight );
			putFloat( psBuf, P.pbrFuzzRoughness, m.fuzzRoughness );
			putBool( psBuf, P.pbrSpecV6, true );
			putFloat( psBuf, P.pbrSpecWeight, m.specularWeight );
			putFloat( psBuf, P.pbrF0, std::min( pbrmIorF0( m.specularIor ), 1.0f ) );
			putVec3( psBuf, P.pbrSpecTint, srgbToLinearScalar( m.specularTint[0] ),
				srgbToLinearScalar( m.specularTint[1] ), srgbToLinearScalar( m.specularTint[2] ) );
			putFloat( psBuf, P.pbrIorMax, m.specularIorMax );
			putFloat( psBuf, P.pbrDiffuseRoughness, m.diffuseRoughness );
			putVec3( psBuf, P.pbrBaseColor, m.baseColorRGB[0], m.baseColorRGB[1], m.baseColorRGB[2] );
			putFloat( psBuf, P.pbrOpacity, m.opacity );
			putFloat( psBuf, P.pbrRoughness, m.roughness );
			putFloat( psBuf, P.pbrMetallic, m.metallic );
			putFloat( psBuf, P.pbrAo, m.ao );
			putFloat( psBuf, P.pbrNormalStrength, m.normalStrength );
			putBool( psBuf, P.hasHlodBentNormalBA, m.hlodBentNormalInNormalBA );
			putBool( psBuf, P.hasHlodSkyVisMap, m.hlodSkyVis.enabled && m.hlodSkyVis.pathValid && !m.hlodSkyVis.lookupPath.isEmpty() );
			putBool( psBuf, P.hasModelSpaceNormals, mat.hasModelSpaceNormals );
			putVec3( psBuf, P.pbrEmissiveColor, m.emissiveRGB[0], m.emissiveRGB[1], m.emissiveRGB[2] );
			putFloat( psBuf, P.pbrEmissiveIntensity, m.emissiveIntensity );
			putFloat( psBuf, P.pbrEmissiveMask, m.emissiveMask );
			putBool( psBuf, P.pbrEmissiveMapColor, !m.overrideEmissiveColor );
			putBool( psBuf, P.pbrEmissiveMapMask, !m.overrideEmissiveMask );
			putInt( psBuf, P.pbrComposition, std::clamp( m.composition, 0, 7 ) );
			putFloat( psBuf, P.pbrGlobalOpacity, m.globalOpacity );
			putFloat( psBuf, P.pbrAlphaThreshold, m.alphaThreshold );
			putBool( psBuf, P.pbrAlphaConst, m.alphaSourceConstant );
			putBool( psBuf, P.baseIsSrgbTex, false );
			putBool( psBuf, P.emissiveIsSrgbTex, false );
			putBool( psBuf, P.specIsSrgbTex, false );
			putVec2( psBuf, P.uvScale, sp->uvScale.x, sp->uvScale.y );
			putVec2( psBuf, P.uvOffset, sp->uvOffset.x, sp->uvOffset.y );
			const auto * lsp = sh->wwLightingShader();
			putFloat( psBuf, P.alpha, lsp ? lsp->alpha : 1.0f );
		} else if ( mat.matKind == 2u ) {
			const auto * lsp = sh->wwLightingShader();
			if ( lsp ) {
				putVec2( psBuf, P.uvScale, lsp->uvScale.x, lsp->uvScale.y );
				putVec2( psBuf, P.uvOffset, lsp->uvOffset.x, lsp->uvOffset.y );
				putBool( psBuf, P.hasModelSpaceNormals, mat.hasModelSpaceNormals );
				putBool( psBuf, P.hasGlowMap, lsp->hasGlowMap );
				putBool( psBuf, P.hasEmit, lsp->hasEmittance );
				putBool( psBuf, P.hasSoftlight, lsp->hasSoftlight );
				putBool( psBuf, P.hasBacklight, lsp->hasBacklight );
				putBool( psBuf, P.hasRimlight, lsp->hasRimlight );
				putBool( psBuf, P.hasTintColor, lsp->hasTintColor && useMaterialTint );
				putBool( psBuf, P.hasDetailMask, lsp->hasDetailMask && useDetailTextures );
				putBool( psBuf, P.hasTintMask, lsp->hasTintMask && useMaterialTint );
				putBool( psBuf, P.hasCubeMap, mat.hasCube && doCube && ( lsp->hasEnvironmentMap || lsp->bsVersion >= 151u ) );
				putBool( psBuf, P.hasCubeMask, lsp->useEnvironmentMask );
				putBool( psBuf, P.hasEnvMask, lsp->useEnvironmentMask );
				putBool( psBuf, P.hasSpecularMap, lsp->hasSpecularMap );
				putBool( psBuf, P.hasHeightMap, lsp->hasHeightMap && doParallax );
				putBool( psBuf, P.greyscaleColor, lsp->greyscaleColor && useMaterialTint );
				putBool( psBuf, P.useGloss, doGloss );
				putVec3( psBuf, P.specColor, lsp->specularColor.red(), lsp->specularColor.green(), lsp->specularColor.blue() );
				putFloat( psBuf, P.specGlossiness, lsp->specularGloss );
				putFloat( psBuf, P.specStrength, ( doSpec && doLight ) ? lsp->specularStrength : 0.0f );
				putFloat( psBuf, P.fresnelPower, lsp->fresnelPower );
				putFloat( psBuf, P.paletteScale, lsp->paletteScale );
				putFloat( psBuf, P.subsurfaceRolloff, lsp->lightingEffect1 );
				putFloat( psBuf, P.rimPower, lsp->rimPower );
				putFloat( psBuf, P.backlightPower, lsp->hasBacklight ? lsp->backlightPower : 0.0f );
				putFloat( psBuf, P.lightingEffect1, lsp->lightingEffect1 );
				putFloat( psBuf, P.lightingEffect2, lsp->lightingEffect2 );
				if ( mat.hasXemi )
					putVec3( psBuf, P.glowColor, mat.xemi[0], mat.xemi[1], mat.xemi[2] );
				else
					putVec3( psBuf, P.glowColor, lsp->emissiveColor.red(), lsp->emissiveColor.green(), lsp->emissiveColor.blue() );
				const float effGlow = ( doGlow && doLight && ( lsp->hasEmittance || lsp->bsVersion >= 151u ) ) ? lsp->emissiveMult : 0.0f;
				putFloat( psBuf, P.glowMult, effGlow );
				if ( lsp->hasTintColor && useMaterialTint )
					putVec3( psBuf, P.tintColor, lsp->tintColor.red(), lsp->tintColor.green(), lsp->tintColor.blue() );
				putFloat( psBuf, P.envReflection, lsp->bsVersion < 151u ? lsp->environmentReflection : 1.0f );
				{
					const float decodeMode = mat.ownCube ? ( mat.cubeIsSrgb ? 3.0f : 1.0f ) : 0.0f;
					putVec4( psBuf, P.cellCubeMat, ( mat.specOn && doSpec && doLight ) ? lsp->specularStrength : 0.0f,
						lsp->specularGloss, decodeMode, 0.0f );
				}
				putFloat( psBuf, P.alpha, lsp->alpha );
				putBool( psBuf, P.editorBrdf, ( scratch.optionsMask & ( 1u << 10 ) ) != 0u );
				const bool treeAnim = sh->wwTreeAnim();
				putBool( psBuf, P.lodTreeAnim, treeAnim );
				putBool( vsBuf, V.lodTreeAnim, treeAnim );
				const bool doRefr = probeMode == 0 && lsp->hasRefraction
					&& ( ( scratch.optionsMask & ( 1u << 11 ) ) != 0u )
					&& ( ( scratch.optionsMask & ( 1u << 12 ) ) == 0u );
				putBool( psBuf, P.doRefraction, doRefr );
				if ( doRefr ) {
					d.needsRefractionCopy = true;
					putFloat( psBuf, P.refractionStrength, lsp->refractionStrength );
				}
				if ( lsp->hasMultiLayerParallax && useDetailTextures ) {
					putVec2( psBuf, P.innerScale, lsp->innerTextureScale.x, lsp->innerTextureScale.y );
					putFloat( psBuf, P.innerThickness, lsp->innerThickness );
					putFloat( psBuf, P.outerRefraction, lsp->outerRefractionStrength );
					putFloat( psBuf, P.outerReflection, lsp->outerReflectionStrength );
				}
			}
		} else if ( mat.matKind == 3u && sp ) {
			const auto * esp = static_cast<const BSEffectShaderProperty *>( sp );
			static const WwFxEnvMask kEnvMaskMode = wwFxEnvMaskRule( std::getenv( "WW_FX_ENVMASK_RED" ) );
			static const bool kEnvNormAlpha = wwFxEnvNormalAlphaRule( std::getenv( "WW_FX_NORMALA_RED" ) );
			const float effRefl = ( esp->hasEnvironmentMap && doCube && kEnvMaskMode != WwFxEnvMask::None )
				? esp->environmentReflection : 0.0f;
			putVec2( psBuf, P.uvScale, esp->uvScale.x, esp->uvScale.y );
			putVec2( psBuf, P.uvOffset, esp->uvOffset.x, esp->uvOffset.y );
			putBool( psBuf, P.hasSourceTexture, esp->hasSourceTexture && mat.hasSrc );
			putBool( psBuf, P.hasGreyscaleMap, esp->hasGreyscaleMap && mat.hasGs );
			putBool( psBuf, P.hasCubeMap, esp->hasEnvironmentMap && mat.hasCube );
			putBool( psBuf, P.hasNormalMap, esp->hasNormalMap && doNormal && mat.hasNrm );
			putBool( psBuf, P.hasEnvMask, esp->hasEnvironmentMask && mat.hasEnvM );
			putBool( psBuf, P.greyscaleAlpha, esp->greyscaleAlpha );
			putBool( psBuf, P.greyscaleColor, esp->greyscaleColor && useMaterialTint );
			putBool( psBuf, P.useFalloff, esp->useFalloff );
			putBool( psBuf, P.hasRGBFalloff, esp->hasRGBFalloff );
			putBool( psBuf, P.hasWeaponBlood, esp->hasWeaponBlood );
			putVec4( psBuf, P.glowColor, esp->emissiveColor.red(), esp->emissiveColor.green(),
				esp->emissiveColor.blue(), esp->emissiveColor.alpha() );
			putFloat( psBuf, P.glowMult, doGlow ? esp->emissiveMult : 0.0f );
			putVec4( psBuf, P.falloffParams, esp->falloff.startAngle, esp->falloff.stopAngle,
				esp->falloff.startOpacity, esp->falloff.stopOpacity );
			putFloat( psBuf, P.falloffDepth, esp->falloff.softDepth );
			putFloat( psBuf, P.lightingInfluence, esp->lightingInfluence );
			putFloat( psBuf, P.envReflection, effRefl );
			putBool( psBuf, P.envMaskR, kEnvMaskMode == WwFxEnvMask::R );
			putBool( psBuf, P.envNormalAlphaRed, !kEnvNormAlpha );
			putFloat( psBuf, P.fLumEmittance, esp->lumEmittance );
			putFloat( psBuf, P.alpha, esp->getAlpha() );
		} else if ( mat.matKind == 4u && mat.hasTp0 ) {
			putVec2( psBuf, P.tex0UvCenter, 0.5f, 0.5f );
			putVec2( psBuf, P.tex0UvScale, 1.0f, 1.0f );
			putVec2( psBuf, P.tex0UvOffset, 0.0f, 0.0f );
			putFloat( psBuf, P.tex0UvRotation, 0.0f );
			putInt( psBuf, P.tex0CoordSet, 0 );
			putInt( psBuf, P.tex0TextureUnit, 1 );
		}
	}

	d.vsLooseUbo = vsBuf.empty() ? nullptr : vsBuf.data();
	d.vsLooseBytes = vsBuf.size();
	d.looseUbo = psBuf.empty() ? nullptr : psBuf.data();
	d.looseBytes = psBuf.size();

	if ( item.culled ) {
		const std::uint32_t end = item.rangeOff + item.rangeCnt;
		for ( std::uint32_t k = item.rangeOff; k + 1u < end; k += 2u ) {
			if ( cullRangesPool[k + 1u] == 0u )
				continue;
			d.firstIndex = cullRangesPool[k] * 3u;
			d.indexCount = cullRangesPool[k + 1u] * 3u;
			WwVkPresent::directDraw( d );
		}
	} else {
		WwVkPresent::directDraw( d );
	}
}

bool drawCellWaterShapesNative( Scene * scene, const std::vector<Shape *> & waterShapes,
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const WwVkCellFrameGlobals & fg,
	std::uintptr_t rayColorKey = 0, std::uintptr_t rayDepthKey = 0 )
{
	if ( waterShapes.empty() )
		return false;
	bool drewFirst = false;
	for ( Shape * sh : waterShapes ) {
		if ( !sh || sh->verts.isEmpty() || sh->triangles.isEmpty() )
			continue;
		const float * attrs[10] = {};
		sh->wwVertexAttrs( attrs );
		if ( !attrs[0] )
			continue;
		WwWaterNativeDraw wd;
		wd.colorKey = rayColorKey;
		wd.rayDepthKey = rayDepthKey;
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
	return drewFirst;
}

void syncCellCaches( const Scene * scene )
{
	static std::uint64_t sCellSeenGen = 0u;
	const std::uint64_t curGen = WwVkPresent::directCacheGen();
	if ( curGen != sCellSeenGen ) {
		directTexPathCache().clear();
		directTexSrgbCache().clear();
		directMeshHandleCache().clear();
		sCellSeenGen = curGen;
	}
	cellShapeMatCache().sync( scene ? scene->nifModel : nullptr, curGen );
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

void emitCellGroundPlane( Scene * scene, const WwVkCellFrameGlobals & fg, CellPassScratch & scratch,
	int probeMode, bool rtVariant, std::uint32_t stencilRef, std::uint32_t stMask, std::string & why )
{
	if ( !scene || !wwLookdevGround() || scene->selecting || scene->hasVisMode( Scene::VisSilhouette ) )
		return;
	const int gtwin = ( probeMode == 20 ) ? 2 : ( fg.csmOn ? 3 : 2 );
	const CellTwinLayout & glay = cellLayoutForTwin( gtwin, rtVariant );
	const std::uint64_t gmh = ensureDirectGroundQuadMesh( why );
	if ( !glay.valid || gmh == 0u )
		return;
	const CellPassTemplate & gtpl = scratch.getTemplate( glay, gtwin, rtVariant, probeMode, false, false, scene, fg );
	scratch.vsBuf = gtpl.vsTpl;
	scratch.psBuf = gtpl.psTpl;
	const CellVsOff & GV = glay.vs;
	const CellPsOff & GP = glay.ps;
	Transform gt;
	gt.scale = directGroundPlaneHalf( scene );
	gt.translation = Vector3( 0.0f, 0.0f, -0.05f );
	const Transform mvTrans = scene->view * gt;
	putMat4( scratch.vsBuf, GV.modelViewMatrix, mvTrans.toMatrix4() );
	putMat3( scratch.vsBuf, GV.normalMatrix, scene->view.rotation );
	putMat3( scratch.psBuf, GP.normalMatrix, scene->view.rotation );
	putVec4( scratch.vsBuf, GV.vertexColorOverride, 1.0f, 1.0f, 1.0f, 1.0f );
	putVec4( scratch.psBuf, GP.vertexColorOverride, 1.0f, 1.0f, 1.0f, 1.0f );
	putInt( scratch.psBuf, GP.pbrFeatures, 0 );
	putInt( scratch.psBuf, GP.pbrV7Swizzle, 0 );
	putUVec4( scratch.psBuf, GP.pbrV7Routing0, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu );
	putUVec4( scratch.psBuf, GP.pbrV7Routing1, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u );
	putVec4( scratch.psBuf, GP.pbrCoatParams, 0.0f, 0.0f, 1.5f, 0.0f );
	putVec3( scratch.psBuf, GP.pbrCoatColor, 1.0f, 1.0f, 1.0f );
	putFloat( scratch.psBuf, GP.pbrBaseWeight, 1.0f );
	putVec4( scratch.psBuf, GP.pbrFuzzParams, 0.0f, 0.0f, 0.0f, 0.0f );
	putFloat( scratch.psBuf, GP.pbrFuzzRoughness, 0.5f );
	putFloat( scratch.psBuf, GP.pbrOpacity, 1.0f );
	putFloat( scratch.psBuf, GP.pbrNormalStrength, 1.0f );
	putInt( scratch.psBuf, GP.pbrComposition, 0 );
	putFloat( scratch.psBuf, GP.pbrGlobalOpacity, 1.0f );
	putFloat( scratch.psBuf, GP.pbrAlphaThreshold, 0.0f );
	putBool( scratch.psBuf, GP.pbrAlphaConst, true );
	putBool( scratch.psBuf, GP.doubleSided, true );
	putBool( scratch.psBuf, GP.landSplat, false );
	putFloat( scratch.psBuf, GP.alpha, 1.0f );
	putVec2( scratch.psBuf, GP.uvScale, 1.0f, 1.0f );
	putVec2( scratch.psBuf, GP.uvOffset, 0.0f, 0.0f );
	if ( probeMode != 20 ) {
		float grgb[3] = { 0.34f, 0.35f, 0.37f };
		wwLookdevGroundColor( grgb );
		putBool( scratch.psBuf, GP.pbrSpecV6, true );
		putFloat( scratch.psBuf, GP.pbrSpecWeight, 0.35f );
		putFloat( scratch.psBuf, GP.pbrF0, 0.04f );
		putVec3( scratch.psBuf, GP.pbrSpecTint, 1.0f, 1.0f, 1.0f );
		putFloat( scratch.psBuf, GP.pbrIorMax, 1.5f );
		putFloat( scratch.psBuf, GP.pbrDiffuseRoughness, 0.0f );
		putVec3( scratch.psBuf, GP.pbrBaseColor, srgbToLinearScalar( grgb[0] ),
			srgbToLinearScalar( grgb[1] ), srgbToLinearScalar( grgb[2] ) );
		putFloat( scratch.psBuf, GP.pbrRoughness, 0.85f );
		putFloat( scratch.psBuf, GP.pbrMetallic, 0.0f );
		putFloat( scratch.psBuf, GP.pbrAo, 1.0f );
	}
	WwVkPresent::DirectDraw gd;
	gd.twin = gtwin;
	gd.rtVariant = rtVariant;
	gd.meshHandle = gmh;
	gd.indexCount = 6u;
	gd.twoSided = true;
	gd.depthTest = true;
	gd.depthWrite = true;
	gd.depthFunc = 6u; // GEQUAL (Reverse-Z)
	gd.blendOn = false;
	if ( stMask != 0u ) {
		gd.stencilTest = true;
		gd.stencilRef = stencilRef;
		gd.stencilWriteMask = stMask;
		gd.stencilCompareMask = 0xFFu;
		gd.stencilCompareOp = 7u;
		gd.stencilPassOp = 2u;
	}
	gd.vsLooseUbo = scratch.vsBuf.empty() ? nullptr : scratch.vsBuf.data();
	gd.vsLooseBytes = scratch.vsBuf.size();
	gd.looseUbo = scratch.psBuf.empty() ? nullptr : scratch.psBuf.data();
	gd.looseBytes = scratch.psBuf.size();
	WwVkPresent::directDraw( gd );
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
	syncCellCaches( scene );

	CellFrameCache localCache;
	CellFrameCache & fc = ( cellFrameCache().active && cellFrameCache().scene == scene ) ? cellFrameCache() : localCache;
	if ( &fc == &localCache )
		buildCellFrameCache( scene, false, true, false, false, true, nullptr, localCache );

	if ( !WwVkPresent::directBeginGbuf( gbufKey, gbufDepthKey, w, h, C.globals.ssrPrevStencil, why, true ) )
		return false;
	WwVkPresent::directSetPassGlobalUbo( &C.globalUbo, sizeof( C.globalUbo ) );

	CellPassScratch & scratch = cellPassScratch();
	scratch.beginPass( scene );
	emitCellGroundPlane( scene, C.globals, scratch, 20, false, 0u, 0u, why );
	for ( const CellFrameCache::ShapeItem & it : fc.opaque ) {
		if ( it.twin == 7 || it.twin == 8 || it.twin == 10 )
			continue;  // skip effects/decals in opaque G-buffer pass
		const int gbufTwin = ( it.twin == 3 ) ? 2 : ( it.twin == 6 ) ? 5 : it.twin;
		emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, gbufTwin, false, 20, 0u, 0u, scratch, why );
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
	syncCellCaches( scene );

	CellFrameCache localCache;
	CellFrameCache & fc = ( cellFrameCache().active && cellFrameCache().scene == scene ) ? cellFrameCache() : localCache;
	if ( &fc == &localCache )
		buildCellFrameCache( scene, C.globals.csmOn, true, false, false, true, nullptr, localCache );

	pushCellFrameGlobalsToDirect( C.globals );
	if ( !WwVkPresent::directBeginGbuf( sceneKey, depthKey, w, h, false, why, false ) ) {
		WwVkPresent::directClearFrameGlobals();
		return false;
	}
	WwVkPresent::directSetPassGlobalUbo( &C.globalUbo, sizeof( C.globalUbo ) );

	CellPassScratch & scratch = cellPassScratch();
	scratch.beginPass( scene );
	emitCellGroundPlane( scene, C.globals, scratch, 60, false, 0u, 0u, why );
	for ( const CellFrameCache::ShapeItem & it : fc.opaque ) {
		if ( it.twin == 7 || it.twin == 8 || it.twin == 10 )
			continue;
		emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, it.twin, false, 60, 0u, 0u, scratch, why );
	}
	for ( const CellFrameCache::ShapeItem & it : fc.landSplat ) {
		if ( it.twin == 7 || it.twin == 8 || it.twin == 10 )
			continue;
		emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, it.twin, false, 60, 0u, 0u, scratch, why );
	}
	const bool ok = WwVkPresent::directEnd( why );
	WwVkPresent::directClearFrameGlobals();
	return ok;
}

bool wwVkCellRenderSsrWaterRays( Scene * scene, std::uintptr_t wrayKey, std::uintptr_t depthKey, int w, int h, std::string & why )
{
	if ( !scene || !scene->nifModel || !wrayKey || !depthKey || w < 1 || h < 1 )
		return false;
	const CellSceneCtx & C = cellSceneCtx();
	if ( !C.valid )
		return false;
	CellFrameCache localCache;
	CellFrameCache & fc = ( cellFrameCache().active && cellFrameCache().scene == scene ) ? cellFrameCache() : localCache;
	if ( &fc == &localCache )
		buildCellFrameCache( scene, C.globals.csmOn, false, false, true, true, nullptr, localCache );
	if ( fc.water.empty() )
		return false;
	// Clear wrayKey to (0,0,0,0) while preserving opaque depthKey so non-water pixels stay 0
	if ( !WwVkPresent::directBeginGbuf( wrayKey, depthKey, w, h, true, why, false ) )
		return false;
	if ( !WwVkPresent::directEnd( why ) )
		return false;
	return drawCellWaterShapesNative( scene, fc.water, C.globalUbo, C.globals, wrayKey, depthKey );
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
	syncCellCaches( scene );

	CellFrameCache localCache;
	CellFrameCache & fc = ( cellFrameCache().active && cellFrameCache().scene == scene ) ? cellFrameCache() : localCache;
	if ( &fc == &localCache )
		buildCellFrameCache( scene, C.globals.csmOn, opaquePass, blendedPass, false, true, nullptr, localCache );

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
	WwVkPresent::directSetPassGlobalUbo( &C.globalUbo, sizeof( C.globalUbo ) );

	auto cellStencilRef = []( int twin ) -> std::uint32_t {
		// renderer.cpp:1028-1031: 1 = linear cell program or cell effect; 2 = non-cell sRGB program
		const bool isCellLin = ( twin == 2 || twin == 3 || twin == 5 || twin == 6 || twin == 7 || twin == 8 || twin == 10 );
		return isCellLin ? 1u : 2u;
	};
	const std::uint32_t stMask = hdrTarget ? 0x03u : 0u;

	CellPassScratch & scratch = cellPassScratch();
	scratch.beginPass( scene );

	if ( opaquePass ) {
		emitCellGroundPlane( scene, C.globals, scratch, 0, C.globals.rtGiOn,
			hdrTarget ? cellStencilRef( 2 ) : 0u, stMask, why );
		for ( const CellFrameCache::ShapeItem & it : fc.opaque )
			emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, it.twin, C.globals.rtGiOn, 0,
				hdrTarget ? cellStencilRef( it.twin ) : 0u, stMask, scratch, why );
		for ( const CellFrameCache::ShapeItem & it : fc.landSplat )
			emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, it.twin, C.globals.rtGiOn, 0,
				hdrTarget ? cellStencilRef( it.twin ) : 0u, stMask, scratch, why );
	}
	if ( blendedPass ) {
		for ( const CellFrameCache::ShapeItem & it : fc.blended ) {
			emitCellShapeFast( scene, it, fc.cullRangesPool, C.globals, it.twin, C.globals.rtGiOn, 0,
				hdrTarget ? cellStencilRef( it.twin ) : 0u, stMask, scratch, why );
		}
		for ( Particles * p : fc.particles )
			emitDirectParticles( scene, p, C.globalUbo, why, hdrTarget, C.globals.cellFxUnlitK );
		const Matrix4 viewMat = scene->view.toMatrix4();
		for ( ProcLightningController * pl : fc.bolts )
			emitDirectBolt( scene, pl, viewMat, C.globalUbo, why, hdrTarget, C.globals.cellFxUnlitK );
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
	static const bool sCellStageProf = ( std::getenv( "WW_CELL_PASSTIME" ) != nullptr && std::getenv( "WW_CELL_PASSTIME" )[0] == '1' );
	struct CellStageProf {
		double sum[16] = {};
		int n = 0;
	};
	static CellStageProf sProf;
	using Clk = std::chrono::steady_clock;
	Clk::time_point tPrev = sCellStageProf ? Clk::now() : Clk::time_point {};
	auto markStage = [&]( int idx ) {
		if ( !sCellStageProf )
			return;
		const Clk::time_point now = Clk::now();
		sProf.sum[idx] += std::chrono::duration<double, std::milli>( now - tPrev ).count();
		tPrev = now;
	};

	// 1. Pre-geometry world & shadow/GI passes (0 GL when WwVkPresent::viewIsNative())
	if ( wwLookdevActive() ) {
		PassTime::Scope pt( PassTime::SunShadows );
		wwSunShadowPass( scene );
	}
	markStage( 0 ); // sunShadow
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
	markStage( 1 ); // cellSh+probe+gi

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
		std::memcpy( fg.fogNight, ln.fogNight, sizeof( fg.fogNight ) );
		fg.fogNightHue = ln.fogNightHue;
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
	fg.ussCloudOn = ( fg.ussCloudKey != 0 )
		&& wwCloudShadowNativeParams( scene, fg.ussCloudFromView, fg.ussCloudFar, false, 0.0f );
	fg.cellSpecMapKey = wwCellReflProbeNativeKey( scene );
	CellFarGround::pass( scene );
	{
		const WwFarSway fs = wwCellFarLodSway( scene );
		fg.farSwayAmp = fs.amp;
		fg.farSwayTime = fs.time;
		std::memcpy( fg.farSwayBlock, fs.block, sizeof( fg.farSwayBlock ) );
	}
	wwVkCellSetFrameContext( globalUbo, fg );

	// Wave 151B Lane 2 + 151C: Single scene-root walk + camera frustum cull per frame (including water), reused across G-buf, SSR, Opaque, Water & Blended
	CellFrameCache & fc = cellFrameCache();
	buildCellFrameCache( scene, fg.csmOn, true, true, true, true, &proj, fc );
	markStage( 2 ); // pack+cull
	fc.active = true;
	struct FrameCacheGuard
	{
		CellFrameCache & c;
		~FrameCacheGuard() { c.active = false; }
	} fcGuard { fc };

	// 3. Screen-space pre-passes (AO G-buffer via wwVkCellRenderGbuf, ReSTIR, Ocean, SSR, Contact, SSGI, VolAir, ReflProbes)
	const bool cellPasses = !scene->selecting;
	PassTime::begin( PassTime::Obscurance );
	wwCellAoPass( scene, cellPasses );
	PassTime::end( PassTime::Obscurance );
	markStage( 3 ); // ao+gbuf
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
	markStage( 4 ); // ssr
	PassTime::begin( PassTime::Contact );
	wwContactShadowPass( scene );
	PassTime::end( PassTime::Contact );
	markStage( 5 ); // contact
	PassTime::begin( PassTime::Ssgi );
	wwCellSsgiPass( scene, cellPasses );
	PassTime::end( PassTime::Ssgi );
	markStage( 6 ); // ssgi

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
			fg.ussContactInvSize[0] = 1.0f / float( std::max( aoKeys.w, 1 ) );
			fg.ussContactInvSize[1] = 1.0f / float( std::max( aoKeys.h, 1 ) );
		}
		fg.aoDecalKey = aoKeys.decalKey ? aoKeys.decalKey : wwCellAoDecalNativeKey();
		fg.cellAoDecalOn = ( fg.aoDecalKey != 0 );
	}
	{
		int ctFullW = 0, ctFullH = 0;
		if ( std::uintptr_t ctKey = wwContactShadowNativeKey( ctFullW, ctFullH ) ) {
			fg.ussContactKey = ctKey;
			fg.ussContactOn = true;
			fg.ussContactInvSize[0] = 1.0f / float( std::max( ctFullW, 1 ) );
			fg.ussContactInvSize[1] = 1.0f / float( std::max( ctFullH, 1 ) );
		}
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
	markStage( 7 ); // volAir
	PassTime::begin( PassTime::ReflProbes );
	wwCellReflProbePass( scene, cellPasses );
	PassTime::end( PassTime::ReflProbes );
	fg.cellSpecMapKey = wwCellReflProbeNativeKey( scene );
	markStage( 8 ); // reflProbe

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
			std::memcpy( fg.volAirTerrU, vs.volAirTerrU, sizeof( fg.volAirTerrU ) );
			std::memcpy( fg.volAirTerrV, vs.volAirTerrV, sizeof( fg.volAirTerrV ) );
			std::memcpy( fg.volAirTerrFU, vs.volAirTerrFU, sizeof( fg.volAirTerrFU ) );
			std::memcpy( fg.volAirTerrFV, vs.volAirTerrFV, sizeof( fg.volAirTerrFV ) );
			fg.volAirTerrRef = vs.volAirTerrRef;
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
	markStage( 9 ); // sky+hdrBeg+airSky

	// 7. Batched Pure-Vulkan near opaque pass -> Far tree cards -> Native Water -> Blended/Effects/Particles/Bolts
	if ( hdr ) {
		PassTime::begin( PassTime::Opaque );
		if ( !wwVkCellPaintNearGeometry( scene, true, false, true, bgClear, why ) ) {
			wwCellHdrEnd( scene );
			return false;
		}
		PassTime::end( PassTime::Opaque );
		markStage( 10 ); // opaque

		// Far tree impostor cards (lit, drawn after opaque so smoke/blended effects sort in front!)
		if ( !shView ) {
			PassTime::begin( PassTime::FarCards );
			wwCellFarLodCards( scene, true, true );
			PassTime::end( PassTime::FarCards );
		}

		// Native Vulkan Water surfaces (after opaque & far cards, before translucent effects)
		if ( !fc.water.empty() ) {
			PassTime::begin( PassTime::Water );
			drawCellWaterShapesNative( scene, fc.water, globalUbo, fg );
			PassTime::end( PassTime::Water );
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
		if ( !fc.water.empty() ) {
			PassTime::begin( PassTime::Water );
			drawCellWaterShapesNative( scene, fc.water, globalUbo, fg );
			PassTime::end( PassTime::Water );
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
		markStage( 11 ); // sorted+cloudsFront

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
		markStage( 12 ); // toneEnd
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
	markStage( 13 ); // post+taa+flush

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
	markStage( 14 ); // edOvl
	if ( sCellStageProf && ++sProf.n >= 120 ) {
		const double inv = 1.0 / double( sProf.n );
		double tot = 0.0;
		for ( int i = 0; i < 15; i++ ) tot += sProf.sum[i];
		std::fprintf( stderr,
			"vk cell stages (mean of %d, tot %.2f ms): sunSh=%.2f cellSh=%.2f pack=%.2f ao=%.2f ssr=%.2f ct=%.2f ssgi=%.2f air=%.2f probe=%.2f sky=%.2f opaq=%.2f cldF=%.2f tone=%.2f post=%.2f ovl=%.2f\n",
			sProf.n, tot * inv,
			sProf.sum[0]*inv, sProf.sum[1]*inv, sProf.sum[2]*inv, sProf.sum[3]*inv, sProf.sum[4]*inv,
			sProf.sum[5]*inv, sProf.sum[6]*inv, sProf.sum[7]*inv, sProf.sum[8]*inv, sProf.sum[9]*inv,
			sProf.sum[10]*inv, sProf.sum[11]*inv, sProf.sum[12]*inv, sProf.sum[13]*inv, sProf.sum[14]*inv );
		sProf = {};
	}
	static int sCellLogCnt = 0;
	if ( ++sCellLogCnt <= 5 || ( sCellLogCnt % 30 ) == 0 ) {
		std::fprintf( stderr, "vk pure cell: frame=%d %dx%d hdr=%d ao=%d ssr=%d ssgi=%d vol=%d ap=%d csm=%d fog=%d lights=%d (0 GL calls)\n",
			sCellLogCnt, vw, vh, int( hdr ), int( fg.cellAoOn ), int( fg.cellSsrOn ), int( fg.cellSsgiOn ),
			int( fg.volOn ), int( fg.atApOn ), int( fg.csmOn ), int( fg.fogOn ), fg.cellLightCount );
	}
	return true;
}
