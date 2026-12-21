#pragma once

/* Wave 150D.2 / 150D.4: Pure-Vulkan 1.2 Cell View Scene, G-Buffer & Full Pipeline Orchestrator (zero OpenGL, zero QOpenGLContext).
 * Designed to be #included in src/glview.cpp right after features/vkframe/vkdirect_scene.inc. */

#include "gl/renderer.h"

#include <cstdint>
#include <string>

class GLView;
class Matrix4;
class Scene;
class Vector3;

// Per-frame Cell View scene-global uniforms & native Vulkan resource keys (populated by Cell View passes before near draws)
struct WwVkCellFrameGlobals
{
	// b1 wwShadowFrame (256B std140 CsmFrameBlock)
	const void * shadowFrameUbo = nullptr;
	std::size_t shadowFrameBytes = 0;

	// Viewport dimensions & perspective projection diagonal (for *Rect & contact shadows)
	int viewW = 0;
	int viewH = 0;
	int gbufW = 0;
	int gbufH = 0;
	bool isPersp = true;
	float projDiag[4] = {};

	// Feature enables
	bool rtGiOn = false;          // select _rt Cell View PS variants (DDGI + ReSTIR)
	bool csmOn = false;           // select CSM Cell View twins (3, 6, 8)
	bool ssrPrevStencil = false;  // write stencil bit 0x01 during G-buffer pass
	bool hdrActive = false;       // true when native HDR toneFrame is active

	// Native sharedTarget / farTwin / farTexelBuffer keys (0 = fallback 1x1 typed view / zero texel buffer)
	std::uintptr_t cellLightsBufKey = 0;
	std::uintptr_t cellFarSlotsBufKey = 0;
	std::uintptr_t cellFarRecsBufKey = 0;
	std::uintptr_t cellClusterBufKey = 0;
	std::uintptr_t cellShadowCubeKey = 0;
	std::uintptr_t cellSpecMapKey = 0;
	std::uintptr_t gbufKey = 0;
	std::uintptr_t gbufDepthKey = 0;
	std::uintptr_t aoKey = 0;
	std::uintptr_t aoDecalKey = 0;
	std::uintptr_t ssgiKey = 0;
	std::uintptr_t ssrKey = 0;
	std::uintptr_t ssrRawKey = 0;
	std::uintptr_t csmMapKey = 0;
	std::uintptr_t ussTerrKey = 0;
	std::uintptr_t ussContactKey = 0;
	std::uintptr_t ussCloudKey = 0;
	std::uintptr_t atApKey = 0;
	std::uintptr_t volTexKey = 0;
	std::uintptr_t volTileKey = 0;
	std::uintptr_t volAirTerrKey = 0;
	std::uintptr_t volAirRainKey = 0;
	std::uintptr_t volAirNoiseKey = 0;
	std::uintptr_t waterInfoIndexKey = 0;
	std::uintptr_t waterInfoAtlasKey = 0;
	std::uintptr_t waterInfoBodiesKey = 0;
	std::uintptr_t waterFlowIndexKey = 0;
	std::uintptr_t waterFlowAtlasKey = 0;
	std::uintptr_t landShoreIndexKey = 0;
	std::uintptr_t landShoreAtlasKey = 0;
	std::uintptr_t rainCoverKey = 0;
	std::uintptr_t landLodDiffTwinKey = 0;

	// Core Cell View lighting / DALC / exposure / fog scalars (packed into PS b31 LooseUniforms)
	bool cellOn = true;
	bool cellInterior = false;
	bool cellHasDir = true;
	bool cellHasDalc = false;
	bool cellExtDalc = false;
	bool cellIsOn = true;
	bool cellIsLinear = true;
	bool cellIsLutOn = false;
	bool cellIsVanCurve = false;
	float cellIsExposure = 1.0f;
	float cellIsE = 7.0f;
	float cellIsAdapted = 0.25f;
	float cellIsCine[3] = { 1.0f, 1.0f, 1.0f };
	float cellIsTint[4] = { 0.0f, 1.0f, 1.0f, 1.0f };
	int cellIsRed = 0;
	float cellIsWbD[3] = { 0.0f, 0.0f, 0.0f };
	float cellSunScale = 1.0f;
	float cellSkyVis = 1.0f;
	int cellRed = 0;
	float cellFxEmitK = 0.0f;
	float cellFxUnlitK = 0.0f;
	float cellLightPhys[4] = {};
	float cellLightPhysB[4] = {};
	float cellDirTo[3] = { 0.0f, 0.0f, 1.0f };
	float cellDirColor[3] = { 1.0f, 1.0f, 1.0f };
	float cellDalc[12] = {};  // 3 x vec4
	float cellCenter[3] = {};
	int cellLightCount = 0;
	bool cellClusterOn = false;
	float cellClusterDims[4] = {};
	float cellClusterOrigin[2] = {};
	float cellClusterDepth[4] = {};
	float cellClusterLog[2] = {};
	int cellClusterBase = 0;
	bool cellShadowOn = false;
	float cellShadowTexel = 0.0f;
	bool ussOn = false;
	bool ussCsmOn = false;
	bool ussContactOn = false;
	float ussContactInvSize[2] = { 0.0f, 0.0f };
	bool ussCloudOn = false;
	float ussCloudFromView[16] = {};
	float ussCloudFar[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
	bool cellAoOn = false;
	bool cellSsgiOn = false;
	bool cellSsrOn = false;
	bool cellAoDecalOn = false;

	// Fog & VolAir & Aerial Perspective & Far Sway
	bool fogOn = false;
	float fogUnit = 1.0f;
	float fogK[24] = {};
	float fogSun[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
	float fogSunColour[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	float fogNight[4] = {};
	float fogNightHue = 0.0f;

	bool volOn = false;
	bool volFarClamp = false;
	float volSlices[4] = {};
	float volFar[4] = {};
	float volPack[4] = {};
	float volPackDims[4] = {};
	float volAirMed[4] = {};
	float volAirLayer[4] = {};
	float volAirGround[4] = {};
	float volAirTerrU[4] = {};
	float volAirTerrV[4] = {};
	float volAirTerrFU[4] = {};
	float volAirTerrFV[4] = {};
	float volAirTerrRef = 0.0f;
	int volAirFlags = 0;
	int volProbe = 0;
	int volFogBlend = 0;

	bool atApOn = false;
	int atApN = 1;
	float atApMaxKm = 16.0f;
	float atApKmPerView = 0.0f;
	float atApCamR = 0.0f;
	float atApProj[4] = {};
	float atApDouble = 0.0f;
	int atApSkyRule = 4;

	float farSwayAmp = 0.0f;
	float farSwayTime = 0.0f;
	float farSwayBlock[4] = {};
};

// Cache current frame's GlobalUniforms & Cell View globals so ao.cpp's wwVkCellRenderGbuf callback can render cleanly
void wwVkCellSetFrameContext( const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, const WwVkCellFrameGlobals & globals );
WwVkCellFrameGlobals & wwVkCellFrameGlobals();

// Cross-worker G-buffer callback (called by ao.cpp when WwVkPresent::viewIsNative()):
// renders all opaque near Cell View shapes with LooseUniforms.cellProbe = 20 into RGBA32F + D24S8 in ONE native Vulkan pass.
bool wwVkCellRenderGbuf( Scene * scene, std::uintptr_t gbufKey, std::uintptr_t gbufDepthKey, int w, int h, std::string & why );

// Cross-worker SSR/SSGI linear scene donor pass (called by cellssr.cpp when !usePrev in Pure-Vulkan):
// reuses AO G-buffer depth (LOAD_OP_LOAD, depthWrite=false) and renders opaque shapes with cellProbe = 60 into RGBA32F.
bool wwVkCellRenderSsrScene( Scene * scene, std::uintptr_t sceneKey, std::uintptr_t depthKey, int w, int h, std::string & why );

// Pure-Vulkan batched near Cell View geometry pass targeting native toneFrame (hdrTarget=true) or view slot (hdrTarget=false).
bool wwVkCellPaintNearGeometry( Scene * scene, bool opaquePass, bool blendedPass, bool hdrTarget, const float clearRgba[4], std::string & why );

// Full Pure-Vulkan 1.2 Cell View frame orchestrator (0 QOpenGLContext, 0 GL calls).
bool wwVkCellPaintScene( GLView * view, Scene * scene, const Matrix4 & proj, const Matrix4 & viewMat,
	const Vector3 & viewPos, const float clearRgba[4],
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, bool shView, bool dvView, std::string & why );
