/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef HLOD_VK_H
#define HLOD_VK_H

//! Wave 149A: Headless Vulkan 1.2 + Hardware RT (VK_KHR_ray_query) compute backend for HLOD baking.
//! Reuses bakert.cpp's Vulkan 1.2 device (zero OpenGL context / zero window required, works in -no-gui lodgen).

#include <QtGlobal>
#include <cstdint>

//! Toggle CPU-only fallback (--no-gpu); default false (headless Vulkan 1.2 + RT active when available).
void hlodVkSetForceCpu( bool force );
bool hlodVkForceCpu();

//! True when bakert's headless Vulkan 1.2 compute device is live (and not forced to CPU).
bool hlodVkAvailable();

//! True when VK_KHR_acceleration_structure + VK_KHR_ray_query hardware RT cores are active.
bool hlodVkHasRt();

//! Active Vulkan device name (empty when unavailable).
const char * hlodVkDeviceName();

//! Vulkan 1.2 compute BC7 encoder (0xAARRGGBB, w x h, weights R/G/B/A <= 500 -> ((w+3)/4)*((h+3)/4)*16 B).
//! Returns false when < 256 blocks or Vulkan unavailable (caller falls back to CPU).
bool hlodVkEncodeBc7( const quint32 * argbPx, int w, int h, const int wt[4], quint8 * outBlocks );

//! Compact std430 BVH node (32 B = 2 x vec4) for pure Vulkan 1.2 compute fallback.
struct HlodVkBvhNode
{
	float bmin[3];
	int32_t leftOrFirst;  //!< left child when count <= 0, else first tri index
	float bmax[3];
	int32_t countOrNegR;  //!< tri count when > 0, else -right child index
};
static_assert( sizeof( HlodVkBvhNode ) == 32, "HlodVkBvhNode must match std430 2xvec4" );

//! Compact std430 pre-permuted BVH triangle (48 B = 3 x vec4) for pure Vulkan 1.2 compute fallback.
struct HlodVkBvhTri
{
	float p0[3];
	int32_t clusterId;
	float e1[3]; //!< p1 - p0
	int32_t category;
	float e2[3]; //!< p2 - p0
	int32_t pad;
};
static_assert( sizeof( HlodVkBvhTri ) == 48, "HlodVkBvhTri must match std430 3xvec4" );

//! Vertex AO query input (32 B = 2 x vec4, std430).
struct HlodVkVertIn
{
	float p[3];
	float pad0;
	float n[3];
	int32_t onlyClusterId; //!< < 0 = all clusters, >= 0 = self-cluster only (Wave 148)
};
static_assert( sizeof( HlodVkVertIn ) == 32, "HlodVkVertIn must match std430 2xvec4" );

//! Exterior point light input (32 B = 2 x vec4, std430).
struct HlodVkLight
{
	float x, y, z, radius;
	float r, g, b, intensity;
	float dx, dy, dz, cone; //!< Wave 229: world dir (+X rotated), cone: <-1.5 omni, -1 hemi, >=-0.5 spot cosHalfFov
};
static_assert( sizeof( HlodVkLight ) == 48, "HlodVkLight must match std430 3xvec4" );

//! Covered texel input for 24-ray bent normal + AO + chunkLights shadow rays (80 B = 5 x vec4, std430).
struct HlodVkTexelIn
{
	float pc[3];
	int32_t wantCl;
	float nc[3];
	uint32_t pxPy; //!< (px & 0xFFFF) | (py << 16)
	float bren[3];
	int32_t isSharedP;
	float tren[3];
	float srcAo;
	float alb[3];
	float pad;
};
static_assert( sizeof( HlodVkTexelIn ) == 80, "HlodVkTexelIn must match std430 5xvec4" );

//! Covered texel output (32 B = 2 x vec4, std430).
struct HlodVkTexelOut
{
	float bentX;   //!< [0, 1] tangent-space bent normal X along Bren
	float bentY;   //!< [0, 1] tangent-space bent normal Y along Tren
	float aoMacro; //!< [0, 1] 24-ray distance-falloff hemisphere visibility
	float litFlag; //!< 1.0 if lightRGB > 1e-3 else 0.0
	float lightR;
	float lightG;
	float lightB;
	float skyVis;  //!< Wave 229: [0, 1] 32-ray long-range upper-hemisphere (+Z) sky visibility
};
static_assert( sizeof( HlodVkTexelOut ) == 32, "HlodVkTexelOut must match std430 2xvec4" );

struct HlodVkScene;

//! Upload a chunk's triangle geometry ONCE to Vulkan 1.2 (builds GPU BLAS+TLAS when RT available,
//! else uploads BVH-SSBO fallback). Returns nullptr if Vulkan unavailable or upload fails.
HlodVkScene * hlodVkCreateScene( const float * triVerts3x3, const int32_t * triClusterIds, int triCount,
	const HlodVkBvhNode * bvhNodes, int nodeCount, const HlodVkBvhTri * bvhTris, int bvhTriCount );

//! Release all GPU buffers & acceleration structures owned by `sc`.
void hlodVkDestroyScene( HlodVkScene * sc );

//! Trace 16-ray cosine Fibonacci hemisphere vertex AO (origin=P+N*6, tMin=2, tMax=160, ao=0.68+0.32*(1-hits/16)).
bool hlodVkVertexAo( HlodVkScene * sc, const HlodVkVertIn * verts, int vertCount, float * outAo );

//! Trace 24-ray R2-jittered distance-falloff bent normal + AO + chunkLights shadow rays (TDR-safe <= 512K batches).
bool hlodVkBakeBentAoAndLights( HlodVkScene * sc, const HlodVkTexelIn * texels, int texelCount,
	const HlodVkLight * lights, int lightCount, HlodVkTexelOut * outTexels );

//! Batch primary-surface ray input (32 B = 2 x vec4, std430).
struct HlodVkPrimaryRay
{
	float ox, oy, oz, tMin;
	float dx, dy, dz, tMax;
};
static_assert( sizeof( HlodVkPrimaryRay ) == 32, "HlodVkPrimaryRay must match std430 2xvec4" );

//! Batch primary-surface closest-hit output (16 B = 1 x vec4, std430).
struct HlodVkPrimaryHit
{
	int32_t triIdx; //!< -1 on miss, else 0-based primitive index in triVerts3x3
	float u, v, t;  //!< barycentrics (u, v) and ray hit distance t (tMax on miss)
};
static_assert( sizeof( HlodVkPrimaryHit ) == 16, "HlodVkPrimaryHit must match std430 1xvec4" );

//! Trace batch primary-surface closest-hit rays against `sc`'s existing BLAS+TLAS (TDR-safe <= 1M rays/batch).
//! Returns false when hardware RT is unavailable on `sc` (caller falls back to CPU BVH).
bool hlodVkTracePrimaryBatch( HlodVkScene * sc, const HlodVkPrimaryRay * rays, int rayCount, HlodVkPrimaryHit * outHits );

#endif
