/* Lane VKFRAME1 (2026-11-12, PRESENT FIRST): GL's finished frame presented through a Vulkan swapchain (vkpresent.h).
 * The core (present / shutdown) has no Qt in it: tests/vkframe/present.cpp builds it with WW_VKPRESENT_NO_QT and
 * times it against SwapBuffers, and checks the presented image against GL's back buffer. */

#ifndef NOMINMAX  // the pch defines it
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "features/vkframe/vkpresent.h"
#include "features/vkframe/vkedovl.h"   // Wave 150B: pure-Vulkan 3D editor overlays (vkedovl.inc)
#include "features/vkframe/vkpick.h"    // Wave 150B.2: pure-Vulkan R32_UINT picking (vkpick.inc)
#include "features/vkframe/vkobjmesh.h" // Wave 150C: pure-Vulkan 1.2 direct asset & scene renderer (vkobjmesh.inc)
#include "features/gi/vkasyncrule.h"  // Wave 150B: unified device async compute family pick (pure header, no Qt/GL)
#include "features/vkframe/vkobjtex.h"  // lane VKOBJ3: shutdown() lets the cache's BC twins go
#include "features/vkframe/vkobjpipe.h"  // lane VKOBJ4: shutdown() frees the bl twins' pipelines
#include "features/vkframe/csmpoolcap.h"  // lane CRASH1116: the cascades' mesh pool sizes

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include "features/vkframe/tone_view_vs.spv.h"  // round 11: the tone pass on the view (vkframe_spirv.sh)
#include "features/vkframe/tone_view_ps.spv.h"
#include "features/vkframe/taa_view_mv_cs.spv.h"  // lane VKSHARE1: the Modern temporal AA on the view
#include "features/vkframe/taa_view_resolve_cs.spv.h"
#include "features/vkframe/taa_view_rcas_ps.spv.h"
#include "features/vkframe/bloom_down.spv.h"  // lane VKBLOOM1: the Fusion Shaders bloom and the measure in the tone pass
#include "features/vkframe/bloom_hold.spv.h"
#include "features/vkframe/bloom_up.spv.h"
#include "features/vkframe/bloom_src.spv.h"
#include "features/vkframe/bloom_comb.spv.h"
#include "features/vkframe/bloom_back.spv.h"
#include "features/vkframe/measure_q.spv.h"
#include "features/vkframe/sky_view_ps.spv.h"  // lane VKSKY1: the cell sky on the tone frame
#include "features/vkframe/light_ao_gbuf.spv.h"  // lane VKLIGHT1: AO, contact shadows, the SSGI cast
#include "features/vkframe/light_ao_mip.spv.h"
#include "features/vkframe/light_ao_raw.spv.h"
#include "features/vkframe/light_ao_blur.spv.h"
#include "features/vkframe/light_ao_blurf.spv.h"
#include "features/vkframe/light_contact.spv.h"
#include "features/vkframe/light_ssgi.spv.h"
#include "features/vkframe/light_aox_z.spv.h"  // lane VKFAR3: the ported AO methods (XeGTAO, GTAO)
#include "features/vkframe/light_aox_xe.spv.h"
#include "features/vkframe/light_aox_r8.spv.h"
#include "features/vkframe/light_ocean_spec.spv.h"  // lane VKWATER4 (row G5): the ultra ocean (ocean_vk.hlsl stages 1-6)
#include "features/vkframe/light_ocean_fft.spv.h"
#include "features/vkframe/light_ocean_finbc.spv.h"
#include "features/vkframe/light_ocean_find.spv.h"
#include "features/vkframe/light_ocean_mipbc.spv.h"
#include "features/vkframe/light_ocean_mipd.spv.h"
#include "features/vkframe/light_ocean_finbca.spv.h"  // stages 7-10: the same into the shared arrays in place
#include "features/vkframe/light_ocean_finda.spv.h"
#include "features/vkframe/light_ocean_mipbca.spv.h"
#include "features/vkframe/light_ocean_mipda.spv.h"
#include "features/vkframe/light_gihalf.spv.h"  // lane VKFAR3 (A1 b): the screen GI's DDGI read
#include "features/vkframe/light_cfar_min.spv.h"  // lane VKSHADOW3: the far contact tier (contactfar_vk.hlsl stages 1-3)
#include "features/vkframe/light_cfar_march.spv.h"
#include "features/vkframe/light_cfar_comp.spv.h"
// lane VKLIGHT2: the reflections' stages (ssr_vk.hlsl SSR_LIVE; w = the water look)
#include "features/vkframe/ssr_view_s1.spv.h"
#include "features/vkframe/ssr_view_s1w.spv.h"
#include "features/vkframe/ssr_view_s2.spv.h"
#include "features/vkframe/ssr_view_s2w.spv.h"
#include "features/vkframe/ssr_view_s3.spv.h"
#include "features/vkframe/ssr_view_s4.spv.h"
#include "features/vkframe/ssr_view_s5.spv.h"
#include "features/vkframe/csm_view_vs.spv.h"  // lane VKSHADOW1
#include "features/vkframe/csm_remap_view_vs.spv.h"  // lane VKSHADOW6: the cascade cache's Scroll remap
#include "features/vkframe/csm_remap_view_ps.spv.h"
#include "features/vkframe/csm_at_view_vs.spv.h"  // lane VKSHADOW8: the cascades' alpha-tested casters
#include "features/vkframe/csm_at_view_ps.spv.h"
#include "features/vkframe/csm_sway_view_vs.spv.h"  // lane VKSHADOW10: the cascades' swaying casters
// lane VKAIR1: the air over the sky (cell_volsky), the clouds' march + resolve (and their accumulation twins)
#include "features/vkframe/volsky_view_ps.spv.h"
#include "features/vkframe/cloud_march_view_ps.spv.h"
#include "features/vkframe/cloud_march_a_view_ps.spv.h"
#include "features/vkframe/cloud_resolve_view_ps.spv.h"
#include "features/vkframe/cloud_resolve_a_view_ps.spv.h"
// lane VKCLOUD2: the march with the fly-through box (cloud_fly / cloud_fly_a)
#include "features/vkframe/cloud_fly_view_ps.spv.h"
#include "features/vkframe/cloud_fly_a_view_ps.spv.h"
#include "features/vkframe/cloud_flybake_view_ps.spv.h"  // lane VKCLOUD5: the fly box's bake (vkcloudflybake.inc)
#include "features/vkframe/cloud_flysdf_view_ps.spv.h"
// lane VKFAR1: the far bulb dots as instanced quads (cell_fardots)
#include "features/vkframe/fardots_view_vs.spv.h"
#include "features/vkframe/fardots_view_ps.spv.h"
#include "features/vkframe/fogbloom_view_ps.spv.h"  // lane VKFAR2 (row P4b): the fog bloom's own pass (vkfogbloom.inc)
#include "features/vkframe/cloud_shadowmap_view_ps.spv.h"  // lane VKCLOUD3: the cloud shadow map's build (vkcloudshadow.inc)
#include "features/vkframe/vkcloudshadow.h"
#include "features/vkframe/cloudmap_view_vs.spv.h"  // lane VKCLOUD4: the cloud map's build (vkcloudmap.inc)
#include "features/vkframe/cloudmap_view_ps.spv.h"
#include "features/vkframe/vkcloudmap.h"
#include "features/vkframe/depthmax_view_ps.spv.h"  // lane VKSMALL2: the frame's farthest depth (vkdepthmax.inc)
#include "features/vkframe/vkdepthmax.h"
#include "features/vkframe/vrs_rate_view_ps.spv.h"  // lane VKSMALL3: the shading rate images (vkvrs.inc)
#include "features/vkframe/vkvrs.h"
#include "features/vkframe/fxres_down_view_ps.spv.h"  // lane VKSMALL5: the soft-effect layer's two passes (vkfxres.inc)
#include "features/vkframe/fxres_comp_view_ps.spv.h"
#include "features/vkframe/vkfxres.h"
#include "features/vkframe/cloud_composite_view_ps.spv.h"  // lane VKFAR2 (row P8): the clouds in front (vkcloudfront.inc)
// lane VKFAR2 (row L8 slice 1): rain / snow as a record pass + instanced quads (vkprecip.inc)
#include "features/vkframe/precip_view_cs.spv.h"
#include "features/vkframe/precip_view_vs.spv.h"
#include "features/vkframe/precip_view_ps.spv.h"
#include "features/vkframe/precip_look_view_cs.spv.h"  // slice 3: the precipitation look
#include "features/vkframe/precip_look_view_vs.spv.h"
#include "features/vkframe/precip_look_view_ps.spv.h"
#include "features/vkframe/precip_lit_view_cs.spv.h"  // slice 2b: the sun on the particles
#include "features/vkframe/precip_lit_rt_view_cs.spv.h"  // lane VKFAR11: the same in GL's ReSTIR variant
#include "features/vkframe/ddgi_atlas_fetch_cs.spv.h"  // lane VKFAR3: the DDGI atlas read through its texel view (gates)
#include "features/vkframe/vkfarcards.h"  // lane VKFAR1 round 2: the far cards' inputs (vkfarcards.inc)
#include "features/vkframe/obj_depth_vs.spv.h"  // lane VKOBJ1

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

namespace
{

// GL, by number and by pointer (no GL header: the Qt build and the harness each have their own)
using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLbitfield = unsigned int;
using GLubyte = unsigned char;
using GLuint64 = unsigned long long;
constexpr GLenum kTexture2D = 0x0DE1, kRgba8 = 0x8058, kScissorTest = 0x0C11, kReadFb = 0x8CA8, kDrawFb = 0x8CA9,
	kReadFbBinding = 0x8CAA, kDrawFbBinding = 0x8CA6, kColorAttach0 = 0x8CE0, kColorBit = 0x4000, kNearest = 0x2600,
	kTexMinFilter = 0x2801, kTexMagFilter = 0x2800, kTexBinding2D = 0x8069, kLayoutGeneral = 0x958D,
	kHandleOpaqueWin32 = 0x9587, kDedicated = 0x9581, kNumDeviceUuids = 0x9596, kDeviceUuid = 0x9597,
	kFbComplete = 0x8CD5, kSyncGpuDone = 0x9117, kAlreadySignaled = 0x911A, kConditionSatisfied = 0x911C,
	kTexture2DMs = 0x9100, kDepth24Stencil8 = 0x88F0, kDepthStencilAttach = 0x821A, kFramebuffer = 0x8D40,
	kTexBinding2DMs = 0x9104, kRgba16f = 0x881A, kRgba32f = 0x8814, kDsTexMode = 0x90EA, kStencilIndex = 0x1901;
// lane VKSHARE1: volumes and layered targets, and the single-channel formats the cloud / TAA targets use
constexpr GLenum kTexture3D = 0x806F, kTexBinding3D = 0x806A, kTexture2DArray = 0x8C1A, kTexBinding2DArray = 0x8C1D,
	kGlRg32f = 0x8230, kGlRg16f = 0x822F, kGlR32f = 0x822E, kGlR8 = 0x8229, kGlRg8 = 0x822B, kGlRg16 = 0x822C;
constexpr GLenum kDepth16 = 0x81A5;  // lane VKSHADOW1: the sun cascades' D16 2D array
constexpr GLenum kGlR11fG11fB10f = 0x8C3A;  // lane VKFAR17: the reflection probe atlas
constexpr GLenum kTextureCubeArray = 0x9009, kTexBindingCubeArray = 0x900A;  // lane VKFAR6 (L8 term 5): the lamps' D16 cubes
constexpr GLenum kDepth24 = 0x81A6, kDepth32f = 0x8CAC;  // lane VKOBJ1: the objects' prepass (X8_D24 / D32F, multisample)
constexpr GLenum kGlR32ui = 0x8236, kGlRg32ui = 0x823C, kGlR8ui = 0x8232;  // lane VKWATER2: the water's index / atlas lookups
constexpr GLenum kGlRgba32ui = 0x8D70, kGlRgba16ui = 0x8D76;  // lane VKFAR3: the far ground's grid / cached-page cell table
constexpr GLenum kDepth32fS8 = 0x8CAD;  // lane VKWATER2: waterDepth's copy on a float depth frame (D32F_S8)
constexpr GLuint64 kTimeoutIgnored = ~0ull;

struct Gl
{
	void * ctx = nullptr;
	bool ok = false;
	void( WINAPI * getIntegerv )( GLenum, GLint * ) = nullptr;
	GLenum( WINAPI * getError )() = nullptr;
	void( WINAPI * enable )( GLenum ) = nullptr;
	void( WINAPI * disable )( GLenum ) = nullptr;
	unsigned char( WINAPI * isEnabled )( GLenum ) = nullptr;
	void( WINAPI * flush )() = nullptr;
	void( WINAPI * finish )() = nullptr;
	void( WINAPI * genTextures )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteTextures )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * bindTexture )( GLenum, GLuint ) = nullptr;
	void( WINAPI * texParameteri )( GLenum, GLenum, GLint ) = nullptr;
	void( WINAPI * genFramebuffers )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteFramebuffers )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * bindFramebuffer )( GLenum, GLuint ) = nullptr;
	void( WINAPI * framebufferTexture2D )( GLenum, GLenum, GLenum, GLuint, GLint ) = nullptr;
	GLenum( WINAPI * checkFramebufferStatus )( GLenum ) = nullptr;
	void( WINAPI * blitFramebuffer )( GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum ) = nullptr;
	// GL 4.5 (optional): the resolve with no binding asked or changed
	void( WINAPI * blitNamedFramebuffer )( GLuint, GLuint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum ) = nullptr;
	void( WINAPI * createMemoryObjects )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteMemoryObjects )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * memoryObjectParameteriv )( GLuint, GLenum, const GLint * ) = nullptr;
	void( WINAPI * importMemoryWin32Handle )( GLuint, GLuint64, GLenum, void * ) = nullptr;
	void( WINAPI * texStorageMem2D )( GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64 ) = nullptr;
	void( WINAPI * genSemaphores )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteSemaphores )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * importSemaphoreWin32Handle )( GLuint, GLenum, void * ) = nullptr;
	void( WINAPI * waitSemaphore )( GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum * ) = nullptr;
	void( WINAPI * signalSemaphore )( GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum * ) = nullptr;
	void( WINAPI * getUnsignedBytei )( GLenum, GLuint, GLubyte * ) = nullptr;
	// GL 3.2 (optional): the fence the worker's GL context waits before it signals Vulkan (build 88)
	void *( WINAPI * fenceSync )( GLenum, GLbitfield ) = nullptr;
	void( WINAPI * deleteSync )( void * ) = nullptr;
	// round 10 (optional): the view's multisample images (the view on Vulkan)
	void( WINAPI * texStorageMem2DMultisample )( GLenum, GLsizei, GLenum, GLsizei, GLsizei, unsigned char, GLuint, GLuint64 ) = nullptr;
	// lane VKSHARE1 (optional): 3D and 2D-array shared targets
	void( WINAPI * texStorageMem3D )( GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLuint, GLuint64 ) = nullptr;
	// lane VKSHARE1 (optional, GL 4.3): TAA's velocity and mask into their shared copies
	void( WINAPI * copyImageSubData )( GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint, GLsizei,
		GLsizei, GLsizei ) = nullptr;
	// lane VKSHADOW1 (optional): the cascade draws' vertex and index buffers, Vulkan memory GL copies its pool into
	void( WINAPI * createBuffers )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteBuffers )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * namedBufferStorageMem )( GLuint, std::intptr_t, GLuint, GLuint64 ) = nullptr;
	void( WINAPI * copyNamedBufferSubData )( GLuint, GLuint, std::intptr_t, std::intptr_t, std::intptr_t ) = nullptr;
	// lane VKOBJ4 (optional, GL 4.5): the light stores' writes (objBlTexelStoreWrite; the staging buffer if a store refuses SubData)
	void( WINAPI * namedBufferSubData )( GLuint, std::intptr_t, std::intptr_t, const void * ) = nullptr;
	void( WINAPI * namedBufferData )( GLuint, std::intptr_t, const void *, GLenum ) = nullptr;
};

template <class F> void load( F & f, WwVkPresent::GlProc gp, const char * name )
{
	f = reinterpret_cast<F>( gp( name ) );
}

bool loadGl( Gl & g, WwVkPresent::GlProc gp, std::string & why )
{
	load( g.getIntegerv, gp, "glGetIntegerv" );
	load( g.getError, gp, "glGetError" );
	load( g.enable, gp, "glEnable" );
	load( g.disable, gp, "glDisable" );
	load( g.isEnabled, gp, "glIsEnabled" );
	load( g.flush, gp, "glFlush" );
	load( g.finish, gp, "glFinish" );
	load( g.genTextures, gp, "glGenTextures" );
	load( g.deleteTextures, gp, "glDeleteTextures" );
	load( g.bindTexture, gp, "glBindTexture" );
	load( g.texParameteri, gp, "glTexParameteri" );
	load( g.genFramebuffers, gp, "glGenFramebuffers" );
	load( g.deleteFramebuffers, gp, "glDeleteFramebuffers" );
	load( g.bindFramebuffer, gp, "glBindFramebuffer" );
	load( g.framebufferTexture2D, gp, "glFramebufferTexture2D" );
	load( g.checkFramebufferStatus, gp, "glCheckFramebufferStatus" );
	load( g.blitFramebuffer, gp, "glBlitFramebuffer" );
	load( g.blitNamedFramebuffer, gp, "glBlitNamedFramebuffer" );
	load( g.createMemoryObjects, gp, "glCreateMemoryObjectsEXT" );
	load( g.deleteMemoryObjects, gp, "glDeleteMemoryObjectsEXT" );
	load( g.memoryObjectParameteriv, gp, "glMemoryObjectParameterivEXT" );
	load( g.importMemoryWin32Handle, gp, "glImportMemoryWin32HandleEXT" );
	load( g.texStorageMem2D, gp, "glTexStorageMem2DEXT" );
	load( g.genSemaphores, gp, "glGenSemaphoresEXT" );
	load( g.deleteSemaphores, gp, "glDeleteSemaphoresEXT" );
	load( g.importSemaphoreWin32Handle, gp, "glImportSemaphoreWin32HandleEXT" );
	load( g.waitSemaphore, gp, "glWaitSemaphoreEXT" );
	load( g.signalSemaphore, gp, "glSignalSemaphoreEXT" );
	load( g.getUnsignedBytei, gp, "glGetUnsignedBytei_vEXT" );
	load( g.fenceSync, gp, "glFenceSync" );
	load( g.deleteSync, gp, "glDeleteSync" );
	load( g.texStorageMem2DMultisample, gp, "glTexStorageMem2DMultisampleEXT" );
	load( g.texStorageMem3D, gp, "glTexStorageMem3DEXT" );
	load( g.copyImageSubData, gp, "glCopyImageSubData" );
	load( g.createBuffers, gp, "glCreateBuffers" );
	load( g.deleteBuffers, gp, "glDeleteBuffers" );
	load( g.namedBufferStorageMem, gp, "glNamedBufferStorageMemEXT" );
	load( g.copyNamedBufferSubData, gp, "glCopyNamedBufferSubData" );
	load( g.namedBufferSubData, gp, "glNamedBufferSubData" );
	load( g.namedBufferData, gp, "glNamedBufferData" );
	g.ok = g.getIntegerv && g.getError && g.enable && g.disable && g.isEnabled && g.flush && g.genTextures && g.deleteTextures
		&& g.bindTexture && g.texParameteri && g.genFramebuffers && g.deleteFramebuffers && g.bindFramebuffer
		&& g.framebufferTexture2D && g.checkFramebufferStatus && g.blitFramebuffer && g.createMemoryObjects
		&& g.deleteMemoryObjects && g.memoryObjectParameteriv && g.importMemoryWin32Handle && g.texStorageMem2D
		&& g.genSemaphores && g.deleteSemaphores && g.importSemaphoreWin32Handle && g.waitSemaphore && g.signalSemaphore
		&& g.getUnsignedBytei;
	if ( !g.ok )
		why = "no GL memory / semaphore import (a GL_EXT_memory_object / GL_EXT_semaphore entry point is missing)";
	return g.ok;
}

#define VKP( fn ) PFN_##fn fn = nullptr
struct Vk
{
	bool tried = false, ok = false;
	std::string why;
	HMODULE lib = nullptr;
	VkInstance inst = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice dev = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	std::uint32_t family = UINT32_MAX;
	// Wave 150B: unified Vulkan 1.2 device (graphics+present + async compute + RT ray query)
	VkQueue computeQueue = VK_NULL_HANDLE;
	std::uint32_t computeFamily = UINT32_MAX;
	bool computeAsync = false;
	bool rt = false;
	bool hasSwapchain = false;
	bool win32Share = false;
	std::uint64_t scratchAlign = 256;
	std::string deviceName;
	std::string queueWhy;
	std::uint8_t uuid[VK_UUID_SIZE] = {};
	std::uint8_t driverUuid[VK_UUID_SIZE] = {};  // lane VKFAR3: a Vulkan-to-Vulkan import matches device AND driver
	VkPhysicalDeviceMemoryProperties mem {};
	VkCommandPool pool = VK_NULL_HANDLE;
	VKP( vkGetInstanceProcAddr ); VKP( vkCreateInstance ); VKP( vkEnumeratePhysicalDevices );
	VKP( vkGetPhysicalDeviceProperties2 ); VKP( vkGetPhysicalDeviceQueueFamilyProperties ); VKP( vkGetPhysicalDeviceMemoryProperties );
	VKP( vkGetPhysicalDeviceFormatProperties ); VKP( vkCreateDevice ); VKP( vkGetDeviceProcAddr );
	VKP( vkGetPhysicalDeviceImageFormatProperties );
	VKP( vkCreateWin32SurfaceKHR ); VKP( vkDestroySurfaceKHR ); VKP( vkGetPhysicalDeviceSurfaceSupportKHR );
	VKP( vkGetPhysicalDeviceSurfaceCapabilitiesKHR ); VKP( vkGetPhysicalDeviceSurfaceFormatsKHR );
	VKP( vkGetPhysicalDeviceSurfacePresentModesKHR );
	VKP( vkGetDeviceQueue ); VKP( vkDeviceWaitIdle ); VKP( vkCreateSwapchainKHR ); VKP( vkDestroySwapchainKHR );
	VKP( vkGetSwapchainImagesKHR ); VKP( vkAcquireNextImageKHR ); VKP( vkQueuePresentKHR ); VKP( vkQueueSubmit );
	VKP( vkCreateImage ); VKP( vkDestroyImage ); VKP( vkGetImageMemoryRequirements ); VKP( vkAllocateMemory ); VKP( vkFreeMemory );
	VKP( vkBindImageMemory ); VKP( vkGetMemoryWin32HandleKHR ); VKP( vkCreateSemaphore ); VKP( vkDestroySemaphore );
	VKP( vkGetSemaphoreWin32HandleKHR ); VKP( vkCreateFence ); VKP( vkDestroyFence ); VKP( vkWaitForFences ); VKP( vkResetFences );
	VKP( vkGetFenceStatus );
	VKP( vkCreateCommandPool ); VKP( vkAllocateCommandBuffers ); VKP( vkFreeCommandBuffers ); VKP( vkBeginCommandBuffer );
	VKP( vkEndCommandBuffer ); VKP( vkResetCommandBuffer ); VKP( vkCmdPipelineBarrier ); VKP( vkCmdBlitImage );
	VKP( vkCreateBuffer ); VKP( vkDestroyBuffer ); VKP( vkGetBufferMemoryRequirements ); VKP( vkBindBufferMemory );
	VKP( vkMapMemory ); VKP( vkUnmapMemory ); VKP( vkCmdCopyImageToBuffer ); VKP( vkCmdResolveImage ); VKP( vkCmdCopyImage );
	// round 11: the tone pass on the view (a render pass of the present device)
	bool sampleShading = false;  // the device feature SV_SampleIndex needs (enabled when offered)
	bool dualSrcBlend = false;   // lane VKWATER4 (L7): the underwater pass's SRC1_COLOR blend (enabled when offered)
	VKP( vkGetPhysicalDeviceFeatures );
	VKP( vkCreateImageView ); VKP( vkDestroyImageView ); VKP( vkCreateSampler ); VKP( vkDestroySampler );
	VKP( vkCreateDescriptorSetLayout ); VKP( vkDestroyDescriptorSetLayout ); VKP( vkCreateDescriptorPool );
	VKP( vkDestroyDescriptorPool ); VKP( vkAllocateDescriptorSets ); VKP( vkUpdateDescriptorSets );
	VKP( vkCreatePipelineLayout ); VKP( vkDestroyPipelineLayout ); VKP( vkCreateShaderModule ); VKP( vkDestroyShaderModule );
	VKP( vkCreateGraphicsPipelines ); VKP( vkDestroyPipeline ); VKP( vkCreateRenderPass ); VKP( vkDestroyRenderPass );
	VKP( vkCreateFramebuffer ); VKP( vkDestroyFramebuffer ); VKP( vkCmdBeginRenderPass ); VKP( vkCmdEndRenderPass );
	VKP( vkCmdBindPipeline ); VKP( vkCmdBindDescriptorSets ); VKP( vkCmdPushConstants ); VKP( vkCmdDraw );
	VKP( vkCmdSetViewport ); VKP( vkCmdSetScissor ); VKP( vkCmdCopyBufferToImage );
	VKP( vkCreatePipelineCache ); VKP( vkDestroyPipelineCache ); VKP( vkGetPipelineCacheData );
	// lane VKSHARE1: the temporal AA's compute passes on the view (rg32f vectors need the extended storage formats)
	bool storageExt = false;
	bool float64 = false;  // lane VKLIGHT1: the AO raw kernel's integer-exact doubles (AoCommon.hlsli)
	VKP( vkCmdDispatch ); VKP( vkCreateComputePipelines );
	// lane VKSHADOW1: the sun cascades' depth draws (indexed indirect, GL's polygon offset as the depth bias)
	bool depthBiasClamp = false, multiDrawIndirect = false, firstInstance = false;
	bool depthClamp = false, independentBlend = false;  // lane VKAO3: the AO decals' box (GL_DEPTH_CLAMP) and per-attachment masks
	VKP( vkCmdBindVertexBuffers ); VKP( vkCmdBindIndexBuffer ); VKP( vkCmdDrawIndexedIndirect ); VKP( vkCmdSetDepthBias );
	// lane VKAIR1: the air's stencil reference, the zero textures' clear
	VKP( vkCmdSetStencilReference ); VKP( vkCmdClearColorImage );
	// Wave 150D.1: native depth/stencil clear, buffer copy, and Vulkan 1.2 RenderPass2 depth resolve
	VKP( vkCmdClearDepthStencilImage ); VKP( vkCmdCopyBuffer );
	VKP( vkCreateRenderPass2 ); VKP( vkCmdBeginRenderPass2 ); VKP( vkCmdEndRenderPass2 );
	VKP( vkCmdDrawIndexed );  // lane VKFAR2 G2: the stars' mesh and the moon's quad
	// lane VKFLIGHT18: fxWork's crossings timed on the GPU (TOP / BOTTOM timestamps); tsPeriod 0: no timestamps on the queue
	VKP( vkCreateQueryPool ); VKP( vkCmdResetQueryPool ); VKP( vkCmdWriteTimestamp ); VKP( vkGetQueryPoolResults );
	float tsPeriod = 0.0f;
	// lane VKOBJ1: GL's clip z in [-w, w] for the objects' perspective prepass (VK_EXT_depth_clip_control)
	bool clipControl = false;
	// lane VKFAR2 G2: GL's single-sample backdrop on a multisampled frame (VK_EXT_sample_locations: every sample at the centre)
	VkSampleCountFlags centreSamples = 0;
	VKP( vkEnumerateDeviceExtensionProperties ); VKP( vkGetPhysicalDeviceFeatures2 );
	// lane VKOBJ2: the bindless maps as descriptor indexing (vkbindless.inc), the row by BaseInstance, GL's anisotropy
	bool descIndexing = false, drawParams = false, anisotropy = false;
	std::uint32_t blImageCap = 0, blSamplerCap = 0;
	float maxAniso = 1.0f;
	bool tess = false;  // lane VKWATER2: tessellationShader (the water's fo4_waterlookd / dp twin)
	VkFormat nativeDsFmt = VK_FORMAT_D24_UNORM_S8_UINT;  // Reverse-Z: D32_SFLOAT_S8_UINT when supported, else D24_UNORM_S8_UINT
};
#undef VKP

inline VkCompareOp reverseZCompareOp( VkCompareOp op )
{
	switch ( op ) {
	case VK_COMPARE_OP_LESS:             return VK_COMPARE_OP_GREATER;
	case VK_COMPARE_OP_LESS_OR_EQUAL:    return VK_COMPARE_OP_GREATER_OR_EQUAL;
	case VK_COMPARE_OP_GREATER:          return VK_COMPARE_OP_LESS;
	case VK_COMPARE_OP_GREATER_OR_EQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
	default:                             return op;
	}
}

/* build 87: with 3 slots GL's queue waited (vkDone) on the present of 3 frames back, and the frame cap fence then
 * waited 0.72 ms on that GL work. 5 slots, and GL no longer waits on Vulkan at all: the drawing thread checks the slot's
 * fence (almost always long signaled) before GL writes into it */
constexpr int kSlots = 5;

struct Slot
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE, acquired = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	GLuint tex = 0, memObj = 0, fbo = 0, glDoneGl = 0, vkDoneGl = 0;
	bool used = false;     // GL waits vkDone before its next blit
	bool pending = false;  // the fence is armed
	bool glWaited = false;  // build 91: the worker saw GL's fence done on the CPU: no GL signal, Vulkan waits no semaphore
};

struct Chain
{
	HWND parent = nullptr, child = nullptr;
	void * glCtx = nullptr;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkSwapchainKHR swap = VK_NULL_HANDLE;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkExtent2D extent {};
	VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
	bool vsync = false, rebuild = false, native = false;  // Wave 150C: native = pure-Vulkan zero-GL swapchain slots
	std::vector<VkImage> images;
	std::vector<VkSemaphore> renderDone;  // one per swapchain image (the present waits it)
	Slot slot[kSlots];
	int w = 0, h = 0;
	std::uint64_t frame = 0;
	std::vector<std::uint8_t> * capture = nullptr;
	/* build 88: GL's signal to Vulkan (a submit: 0.16 ms of the drawing thread with the blit) is sent by a GL context of
	 * the worker's own, sharing GL's objects, on a hidden 1x1 window with GL's pixel format; the drawing thread fences */
	HWND sigWnd = nullptr;
	HDC sigDc = nullptr;
	HGLRC sigCtx = nullptr;
	bool sigTried = false;
	std::string sigWhy;  // why the signal stays on the drawing thread
};

/* Round 10, the view on Vulkan (WW_VKVIEW=1): GL draws the view into images the present device made (MS colour RGBA8
 * + depth / stencil D24S8, the back buffer's format), not into its back buffer; the worker resolves the colour into the
 * ring slot on Vulkan and the drawing thread's GL blit goes. The ring holds 3 views: GL draws view v only once the
 * present that read it (3 frames back) is done (its slot's fence). One GL FBO name for every view (its attachments
 * change): a pass that remembers the frame's FBO across frames still finds it. */
constexpr int kViewSlots = 3;

struct ViewSlot
{
	VkImage color = VK_NULL_HANDLE, ds = VK_NULL_HANDLE;
	VkDeviceMemory colorMem = VK_NULL_HANDLE, dsMem = VK_NULL_HANDLE;
	VkImageView colorView = VK_NULL_HANDLE, dsView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE;  // Wave 150B: borrowed into shareds() for Single-NIF
	GLuint colorTex = 0, dsTex = 0, colorObj = 0, dsObj = 0;
	int reader = -1;  // the present ring slot that read it last (-1: none yet)
	bool resolved = false;  // Wave 150B.2: true once vkPart() submitted resolve/copy+HUD into ch().slot[reader].img for this draw
};

struct View
{
	void * glCtx = nullptr;
	bool native = false;     // Wave 150C: pure-Vulkan device-local view (zero GL_EXT_memory_object / QOpenGLContext)
	int w = 0, h = 0, samples = 0;
	GLuint fbo = 0;
	ViewSlot slot[kViewSlots];
	std::uint64_t frame = 0;
	int cur = -1;            // drawn this frame, not yet presented
	int lastSlot = -1;       // Wave 150B: most recently begun slot (kept after present() for readViewFrame)
	double mb = 0.0, makeMs = 0.0;
	int busy = 0;            // views whose last present was still running when GL wanted them (since the last take)
	double waitMs = 0.0;
	std::string failWhy;     // the last make that failed (the route stays off at that shape)
	int failW = 0, failH = 0, failS = 0;
	std::uint64_t gen = 0;   // round 11: one more each make (the tone pass's framebuffers follow it)
};

View & view()
{
	static View v;
	return v;
}

/* build 91: who tells Vulkan that GL's frame is done. 0 = the drawing thread's GL signal (0.07-0.16 ms there); 1 = the
 * worker's GL context signals after a GPU wait on the drawing thread's fence (build 88: build 90 read the passes up
 * 1.40 to 1.50, a second context's GPU work); 2 = the worker's GL context waits that fence on the CPU and Vulkan's
 * submit waits nothing (no GL work from a second context). WW_VKPRESENT_SIGNAL, or the Vulkan Present Signal row */
constexpr int kSignalDefault = 2;
int & signalRoute()
{
	static int route = kSignalDefault;
	return route;
}

Vk & vk()
{
	static Vk v;
	return v;
}
Chain & ch()
{
	static Chain c;
	return c;
}
Gl & gl()
{
	static Gl g;
	return g;
}
WwVkPresent::Stat & stat()
{
	static WwVkPresent::Stat s;
	return s;
}

double nowMs()
{
	using C = std::chrono::steady_clock;
	return std::chrono::duration<double, std::milli>( C::now().time_since_epoch() ).count();
}

/* lane VKWATER4: a 1 s wait on a pass's last fence (pending: its last submit). Anything but VK_SUCCESS (a timeout, a lost
 * device) means its commands may still run: false, why (also on stderr); the caller keeps its pending flag and leaves
 * the frame to GL. Red WW_VKFENCE_RED=<site>[,<site>...] (gates only) fakes VK_TIMEOUT at those sites, pending or not. */
bool fenceDone( VkFence fence, bool pending, const char * site, std::string & why )
{
	const bool fake = WwVkPresent::fenceRed( site );
	if ( !pending && !fake )
		return true;
	Vk & v = vk();
	const VkResult r = fake ? VK_TIMEOUT : v.vkWaitForFences( v.dev, 1, &fence, VK_TRUE, 1000000000ull );
	if ( r == VK_SUCCESS )
		return true;
	why = WwVkPresent::fenceMiss( site, int( r ) );
	return false;
}

const char * modeName( VkPresentModeKHR m )
{
	switch ( m ) {
	case VK_PRESENT_MODE_MAILBOX_KHR: return "MAILBOX";
	case VK_PRESENT_MODE_IMMEDIATE_KHR: return "IMMEDIATE";
	case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO_RELAXED";
	default: return "FIFO";
	}
}

std::uint32_t memType( std::uint32_t bits, VkMemoryPropertyFlags want )
{
	const Vk & v = vk();
	for ( std::uint32_t i = 0; i < v.mem.memoryTypeCount; i++ )
		if ( ( bits & ( 1u << i ) ) && ( v.mem.memoryTypes[i].propertyFlags & want ) == want )
			return i;
	return UINT32_MAX;
}

// GL's GPU, by GL_EXT_memory_object's device UUIDs (none read: the first discrete device)
bool glUuid( std::uint8_t out[VK_UUID_SIZE] )
{
	Gl & g = gl();
	GLint n = 0;
	g.getIntegerv( kNumDeviceUuids, &n );
	if ( n < 1 )
		return false;
	g.getUnsignedBytei( kDeviceUuid, 0, out );
	return true;
}

bool makeDevice( std::string & why, bool headless = false, bool wantAsync = true )
{
	Vk & v = vk();
	if ( v.tried ) {
		if ( v.ok && !headless && ( !v.hasSwapchain || !v.win32Share ) ) {
			why = "the device lacks swapchain / win32 export entry points";
			return false;
		}
		why = v.why;
		return v.ok;
	}
	v.tried = true;
	auto fail = [&]( const char * w ) {
		v.why = w;
		why = v.why;
		return false;
	};
	v.lib = LoadLibraryA( "vulkan-1.dll" );
	if ( !v.lib )
		return fail( "no vulkan-1.dll" );
	v.vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>( GetProcAddress( v.lib, "vkGetInstanceProcAddr" ) );
	if ( !v.vkGetInstanceProcAddr )
		return fail( "vulkan-1.dll has no vkGetInstanceProcAddr" );
	v.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>( v.vkGetInstanceProcAddr( nullptr, "vkCreateInstance" ) );
	VkApplicationInfo app { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	app.pApplicationName = "NifSkope WW";
	app.apiVersion = VK_API_VERSION_1_2;
	const char * iext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
	VkInstanceCreateInfo ici { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	ici.pApplicationInfo = &app;
	ici.enabledExtensionCount = 2;
	ici.ppEnabledExtensionNames = iext;
	if ( !v.vkCreateInstance || v.vkCreateInstance( &ici, nullptr, &v.inst ) != VK_SUCCESS ) {
		if ( !headless )
			return fail( "vkCreateInstance (surface + win32 surface) failed" );
		ici.enabledExtensionCount = 0;
		ici.ppEnabledExtensionNames = nullptr;
		if ( !v.vkCreateInstance || v.vkCreateInstance( &ici, nullptr, &v.inst ) != VK_SUCCESS )
			return fail( "vkCreateInstance failed" );
	}
#define LI( fn ) v.fn = reinterpret_cast<PFN_##fn>( v.vkGetInstanceProcAddr( v.inst, #fn ) )
	LI( vkEnumeratePhysicalDevices ); LI( vkGetPhysicalDeviceProperties2 ); LI( vkGetPhysicalDeviceQueueFamilyProperties );
	LI( vkGetPhysicalDeviceMemoryProperties ); LI( vkGetPhysicalDeviceFormatProperties ); LI( vkCreateDevice ); LI( vkGetDeviceProcAddr );
	LI( vkGetPhysicalDeviceImageFormatProperties );
	LI( vkCreateWin32SurfaceKHR ); LI( vkDestroySurfaceKHR ); LI( vkGetPhysicalDeviceSurfaceSupportKHR );
	LI( vkGetPhysicalDeviceSurfaceCapabilitiesKHR ); LI( vkGetPhysicalDeviceSurfaceFormatsKHR );
	LI( vkGetPhysicalDeviceSurfacePresentModesKHR ); LI( vkGetPhysicalDeviceFeatures );
	LI( vkEnumerateDeviceExtensionProperties ); LI( vkGetPhysicalDeviceFeatures2 );
#undef LI
	std::uint8_t want[VK_UUID_SIZE] = {};
	const bool haveUuid = !headless && gl().ok && glUuid( want );
	std::uint32_t n = 0;
	v.vkEnumeratePhysicalDevices( v.inst, &n, nullptr );
	std::vector<VkPhysicalDevice> pds( n );
	if ( n )
		v.vkEnumeratePhysicalDevices( v.inst, &n, pds.data() );
	auto hasExtName = []( const std::vector<VkExtensionProperties> & ep, const char * name ) {
		for ( const VkExtensionProperties & e : ep )
			if ( std::strcmp( e.extensionName, name ) == 0 )
				return true;
		return false;
	};
	int bestScore = -1;
	for ( VkPhysicalDevice p : pds ) {
		VkPhysicalDeviceIDProperties id { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
		VkPhysicalDeviceProperties2 pp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		pp.pNext = &id;
		v.vkGetPhysicalDeviceProperties2( p, &pp );
		if ( pp.properties.apiVersion < VK_API_VERSION_1_1 )
			continue;
		if ( haveUuid ) {
			if ( std::memcmp( id.deviceUUID, want, VK_UUID_SIZE ) != 0 )
				continue;
			v.phys = p;
			v.deviceName = pp.properties.deviceName;
			std::memcpy( v.uuid, id.deviceUUID, VK_UUID_SIZE );
			std::memcpy( v.driverUuid, id.driverUUID, VK_UUID_SIZE );
			break;
		}
		// Headless or no GL UUID: score matching bakert.cpp ((rt ? 4 : 0) + (discrete ? 2 : 0) + (integrated ? 1 : 0))
		bool rtCand = false;
		if ( pp.properties.apiVersion >= VK_API_VERSION_1_2 && v.vkEnumerateDeviceExtensionProperties && v.vkGetPhysicalDeviceFeatures2 ) {
			std::uint32_t ne = 0;
			v.vkEnumerateDeviceExtensionProperties( p, nullptr, &ne, nullptr );
			std::vector<VkExtensionProperties> ep( ne );
			if ( ne )
				v.vkEnumerateDeviceExtensionProperties( p, nullptr, &ne, ep.data() );
			const bool rtExts = hasExtName( ep, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME )
				&& hasExtName( ep, VK_KHR_RAY_QUERY_EXTENSION_NAME )
				&& hasExtName( ep, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME );
			if ( rtExts ) {
				VkPhysicalDeviceRayQueryFeaturesKHR rq { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
				VkPhysicalDeviceAccelerationStructureFeaturesKHR as { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
				VkPhysicalDeviceVulkan12Features v12q { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
				v12q.pNext = &as;
				as.pNext = &rq;
				VkPhysicalDeviceFeatures2 f2 { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
				f2.pNext = &v12q;
				v.vkGetPhysicalDeviceFeatures2( p, &f2 );
				rtCand = rq.rayQuery == VK_TRUE && as.accelerationStructure == VK_TRUE && v12q.bufferDeviceAddress == VK_TRUE;
			}
		}
		const int score = ( rtCand ? 4 : 0 ) + ( pp.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 0 )
			+ ( pp.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1 : 0 );
		if ( score > bestScore ) {
			bestScore = score;
			v.phys = p;
			v.deviceName = pp.properties.deviceName;
			std::memcpy( v.uuid, id.deviceUUID, VK_UUID_SIZE );
			std::memcpy( v.driverUuid, id.driverUUID, VK_UUID_SIZE );
		}
	}
	if ( !v.phys )
		return fail( haveUuid ? "no Vulkan device on GL's GPU (device UUID)" : "no Vulkan 1.1+ GPU" );
	v.vkGetPhysicalDeviceMemoryProperties( v.phys, &v.mem );
	std::uint32_t nq = 0;
	v.vkGetPhysicalDeviceQueueFamilyProperties( v.phys, &nq, nullptr );
	std::vector<VkQueueFamilyProperties> qf( nq );
	v.vkGetPhysicalDeviceQueueFamilyProperties( v.phys, &nq, qf.data() );
	for ( std::uint32_t i = 0; i < nq && v.family == UINT32_MAX; i++ )
		if ( qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT )	// the blit needs a graphics queue; the present support is asked per surface
			v.family = i;
	if ( v.family == UINT32_MAX ) {
		if ( headless ) {
			for ( std::uint32_t i = 0; i < nq && v.family == UINT32_MAX; i++ )
				if ( qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT )
					v.family = i;
		}
		if ( v.family == UINT32_MAX )
			return fail( "no graphics / compute queue family" );
	}
	// Wave 150B: pick dedicated async compute family (matching bakert.cpp / vkasyncrule.h)
	{
		std::vector<std::uint32_t> fl( nq ), ts( nq );
		for ( std::uint32_t k = 0; k < nq; k++ ) {
			fl[k] = qf[k].queueFlags;
			ts[k] = qf[k].timestampValidBits;
		}
		const char * ar = std::getenv( "WW_VKASYNC_RED" );
		const vkasync::Pick pk = vkasync::pickFamily( fl.data(), ts.data(), nq, wantAsync, ar && !std::strcmp( ar, "1" ) );
		v.computeFamily = pk.family >= 0 ? std::uint32_t( pk.family ) : v.family;
		v.computeAsync = pk.why == vkasync::Why::Async;
		v.queueWhy = vkasync::whyText( pk.why );
	}
	const float prios[2] = { 1.0f, 1.0f };
	VkDeviceQueueCreateInfo qis[2] = {
		{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO }
	};
	std::uint32_t qciCount = 1;
	bool secondOnSameFamily = false;
	qis[0].queueFamilyIndex = v.family;
	qis[0].queueCount = 1;
	qis[0].pQueuePriorities = prios;
	if ( v.computeFamily != v.family ) {
		qis[1].queueFamilyIndex = v.computeFamily;
		qis[1].queueCount = 1;
		qis[1].pQueuePriorities = prios;
		qciCount = 2;
	} else if ( qf[v.family].queueCount >= 2 ) {
		qis[0].queueCount = 2;
		secondOnSameFamily = true;
	}

	std::vector<const char *> dext;
	bool hasSampleLoc = false;
	bool hasRtExts = false;
	// lane VKOBJ1: depth clip control when offered (the objects' prepass refuses without it)
	VkPhysicalDeviceDepthClipControlFeaturesEXT clipFeat { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT };
	if ( v.vkEnumerateDeviceExtensionProperties && v.vkGetPhysicalDeviceFeatures2 ) {
		std::uint32_t ne = 0;
		v.vkEnumerateDeviceExtensionProperties( v.phys, nullptr, &ne, nullptr );
		std::vector<VkExtensionProperties> ep( ne );
		v.vkEnumerateDeviceExtensionProperties( v.phys, nullptr, &ne, ep.data() );
		v.hasSwapchain = hasExtName( ep, VK_KHR_SWAPCHAIN_EXTENSION_NAME );
		v.win32Share = hasExtName( ep, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME )
			&& hasExtName( ep, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME );
		if ( v.hasSwapchain )
			dext.push_back( VK_KHR_SWAPCHAIN_EXTENSION_NAME );
		if ( v.win32Share ) {
			dext.push_back( VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME );
			dext.push_back( VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME );
		}
		if ( !headless && ( !v.hasSwapchain || !v.win32Share ) )
			return fail( "the GPU lacks swapchain / win32 external memory / semaphore extensions" );
		const bool has = hasExtName( ep, VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME );
		hasSampleLoc = hasExtName( ep, VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME );
		const bool budget = hasExtName( ep, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME );
		hasRtExts = hasExtName( ep, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME )
			&& hasExtName( ep, VK_KHR_RAY_QUERY_EXTENSION_NAME )
			&& hasExtName( ep, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME );
		if ( budget )  // lane VKOBJ4 item 2: the bloom chain's frame checks the heap's budget (vkframe.cpp makeFrame)
			dext.push_back( VK_EXT_MEMORY_BUDGET_EXTENSION_NAME );
		if ( has ) {
			VkPhysicalDeviceFeatures2 f2 { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
			f2.pNext = &clipFeat;
			v.vkGetPhysicalDeviceFeatures2( v.phys, &f2 );
			v.clipControl = clipFeat.depthClipControl == VK_TRUE;
		}
	} else {
		v.hasSwapchain = true;
		v.win32Share = true;
		dext.push_back( VK_KHR_SWAPCHAIN_EXTENSION_NAME );
		dext.push_back( VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME );
		dext.push_back( VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME );
	}
	if ( v.clipControl )
		dext.push_back( VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME );
	clipFeat.pNext = nullptr;
	if ( hasSampleLoc ) {  // lane VKFAR2 G2: the sample counts that take custom positions (the sky bodies' pipelines)
		VkPhysicalDeviceSampleLocationsPropertiesEXT slp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT };
		VkPhysicalDeviceProperties2 pp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		pp.pNext = &slp;
		v.vkGetPhysicalDeviceProperties2( v.phys, &pp );
		v.centreSamples = slp.sampleLocationSampleCounts;
		dext.push_back( VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME );
	}
	// round 11: the tone pass's fragment shader reads SV_SampleIndex (the SampleRateShading capability)
	VkPhysicalDeviceFeatures offered {}, en {};
	if ( v.vkGetPhysicalDeviceFeatures )
		v.vkGetPhysicalDeviceFeatures( v.phys, &offered );
	en.sampleRateShading = offered.sampleRateShading;
	v.sampleShading = offered.sampleRateShading == VK_TRUE;
	en.dualSrcBlend = offered.dualSrcBlend;
	v.dualSrcBlend = offered.dualSrcBlend == VK_TRUE;
	en.shaderStorageImageExtendedFormats = offered.shaderStorageImageExtendedFormats;
	v.storageExt = offered.shaderStorageImageExtendedFormats == VK_TRUE;
	en.shaderFloat64 = offered.shaderFloat64;
	v.float64 = offered.shaderFloat64 == VK_TRUE;
	// lane VKFAR1 round 2: the far cards' BC sheets and shadow cube arrays (vkfarcards.inc reads what is offered)
	en.textureCompressionBC = offered.textureCompressionBC;
	en.imageCubeArray = offered.imageCubeArray;
	en.depthBiasClamp = offered.depthBiasClamp;  // lane VKSHADOW1: GL's glPolygonOffsetClamp twin
	v.depthBiasClamp = offered.depthBiasClamp == VK_TRUE;
	en.multiDrawIndirect = offered.multiDrawIndirect;
	v.multiDrawIndirect = offered.multiDrawIndirect == VK_TRUE;
	en.drawIndirectFirstInstance = offered.drawIndirectFirstInstance;
	v.firstInstance = offered.drawIndirectFirstInstance == VK_TRUE;
	en.depthClamp = offered.depthClamp;  // lane VKAO3: vkaodecal.inc refuses by name without them
	v.depthClamp = offered.depthClamp == VK_TRUE;
	en.independentBlend = offered.independentBlend;
	v.independentBlend = offered.independentBlend == VK_TRUE;
	// lane VKOBJ2: descriptor indexing + draw parameters for the bindless maps, GL's anisotropic filtering
	en.samplerAnisotropy = offered.samplerAnisotropy;
	v.anisotropy = offered.samplerAnisotropy == VK_TRUE;
	en.tessellationShader = offered.tessellationShader;  // lane VKWATER2: the water's tessellated twin
	v.tess = offered.tessellationShader == VK_TRUE;
	en.geometryShader = offered.geometryShader;  // Wave 150D: SPIR-V Geometry capability (VUID-01091)
	// Wave 150B: wireframe / grid / overlay line rendering
	en.fillModeNonSolid = offered.fillModeNonSolid;
	en.wideLines = offered.wideLines;

	// Wave 150B: consolidate Vulkan 1.2 core features (descriptorIndexing + bufferDeviceAddress) into ONE
	// VkPhysicalDeviceVulkan12Features struct (Vulkan 1.2 forbids mixing it with separate 1.2 feature structs);
	// shaderDrawParameters is a Vulkan 1.1 feature struct so chaining it alongside Vulkan12Features is spec-legal.
	VkPhysicalDeviceVulkan12Features v12En { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
	VkPhysicalDeviceShaderDrawParametersFeatures sdpEn { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES };
	VkPhysicalDeviceAccelerationStructureFeaturesKHR asEn { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
	VkPhysicalDeviceRayQueryFeaturesKHR rqEn { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
	bool enableV12 = false;
	{
		VkPhysicalDeviceProperties2 pp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		v.vkGetPhysicalDeviceProperties2( v.phys, &pp );
		v.maxAniso = pp.properties.limits.maxSamplerAnisotropy;
		v.tsPeriod = pp.properties.limits.timestampComputeAndGraphics ? pp.properties.limits.timestampPeriod : 0.0f;
		{
			VkFormatProperties dsFp {};
			v.vkGetPhysicalDeviceFormatProperties( v.phys, VK_FORMAT_D32_SFLOAT_S8_UINT, &dsFp );
			const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
			v.nativeDsFmt = ( ( dsFp.optimalTilingFeatures & need ) == need )
				? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D24_UNORM_S8_UINT;
		}
		if ( pp.properties.apiVersion >= VK_API_VERSION_1_2 && v.vkGetPhysicalDeviceFeatures2 ) {
			VkPhysicalDeviceVulkan12Features v12Q { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
			VkPhysicalDeviceShaderDrawParametersFeatures sdpQ { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES };
			VkPhysicalDeviceAccelerationStructureFeaturesKHR asQ { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
			VkPhysicalDeviceRayQueryFeaturesKHR rqQ { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
			v12Q.pNext = &sdpQ;
			if ( hasRtExts ) {
				sdpQ.pNext = &asQ;
				asQ.pNext = &rqQ;
			}
			VkPhysicalDeviceFeatures2 f2 { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
			f2.pNext = &v12Q;
			v.vkGetPhysicalDeviceFeatures2( v.phys, &f2 );
			VkPhysicalDeviceDescriptorIndexingProperties ixp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES };
			VkPhysicalDeviceAccelerationStructurePropertiesKHR asp { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
			pp.pNext = &ixp;
			if ( hasRtExts )
				ixp.pNext = &asp;
			v.vkGetPhysicalDeviceProperties2( v.phys, &pp );
			v.drawParams = sdpQ.shaderDrawParameters == VK_TRUE;
			sdpEn.shaderDrawParameters = sdpQ.shaderDrawParameters;
			v.descIndexing = v12Q.runtimeDescriptorArray && v12Q.shaderSampledImageArrayNonUniformIndexing
				&& v12Q.descriptorBindingPartiallyBound && v12Q.descriptorBindingSampledImageUpdateAfterBind
				&& v12Q.descriptorBindingUpdateUnusedWhilePending;
			if ( v.descIndexing ) {
				v12En.runtimeDescriptorArray = v12En.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
				v12En.descriptorBindingPartiallyBound = v12En.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
				v12En.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
				v.blSamplerCap = std::min( { ixp.maxDescriptorSetUpdateAfterBindSamplers, ixp.maxPerStageDescriptorUpdateAfterBindSamplers, 256u } );
				v.blImageCap = std::min( { ixp.maxDescriptorSetUpdateAfterBindSampledImages,
					ixp.maxPerStageDescriptorUpdateAfterBindSampledImages, 65536u } );
				if ( v.blImageCap + v.blSamplerCap > ixp.maxPerStageUpdateAfterBindResources )
					v.blImageCap = ixp.maxPerStageUpdateAfterBindResources > v.blSamplerCap
						? ixp.maxPerStageUpdateAfterBindResources - v.blSamplerCap : 0u;
				v.descIndexing = v.blImageCap >= 2 && v.blSamplerCap >= 2;
				if ( !v.descIndexing ) {
					v12En.runtimeDescriptorArray = v12En.shaderSampledImageArrayNonUniformIndexing = VK_FALSE;
					v12En.descriptorBindingPartiallyBound = v12En.descriptorBindingSampledImageUpdateAfterBind = VK_FALSE;
					v12En.descriptorBindingUpdateUnusedWhilePending = VK_FALSE;
				}
			}
			v.rt = hasRtExts && rqQ.rayQuery == VK_TRUE && asQ.accelerationStructure == VK_TRUE && v12Q.bufferDeviceAddress == VK_TRUE;
			std::fprintf( stderr, "vk rt probe: rt=%d hasExts=%d rayQuery=%d accel=%d bda=%d\n",
				v.rt ? 1 : 0, hasRtExts ? 1 : 0, int( rqQ.rayQuery ), int( asQ.accelerationStructure ), int( v12Q.bufferDeviceAddress ) );
			if ( v.rt ) {
				v12En.bufferDeviceAddress = VK_TRUE;
				asEn.accelerationStructure = VK_TRUE;
				rqEn.rayQuery = VK_TRUE;
				v.scratchAlign = std::max<std::uint64_t>( asp.minAccelerationStructureScratchOffsetAlignment, 1 );
				dext.push_back( VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME );
				dext.push_back( VK_KHR_RAY_QUERY_EXTENSION_NAME );
				dext.push_back( VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME );
			}
			enableV12 = v.descIndexing || v.rt;
		}
	}
	VkDeviceCreateInfo di { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	di.pEnabledFeatures = &en;
	di.queueCreateInfoCount = qciCount;
	di.pQueueCreateInfos = qis;
	di.enabledExtensionCount = std::uint32_t( dext.size() );
	di.ppEnabledExtensionNames = dext.data();
	void * chain = v.clipControl ? static_cast<void *>( &clipFeat ) : nullptr;
	if ( v.rt ) {
		rqEn.pNext = chain;
		asEn.pNext = &rqEn;
		chain = &asEn;
	}
	if ( v.drawParams ) {
		sdpEn.pNext = chain;
		chain = &sdpEn;
	}
	if ( enableV12 ) {
		v12En.pNext = chain;
		chain = &v12En;
	}
	di.pNext = chain;
	if ( v.vkCreateDevice( v.phys, &di, nullptr, &v.dev ) != VK_SUCCESS )
		return fail( "vkCreateDevice (unified Vulkan 1.2 device) failed" );
#define LD( fn ) v.fn = reinterpret_cast<PFN_##fn>( v.vkGetDeviceProcAddr( v.dev, #fn ) )
	LD( vkGetDeviceQueue ); LD( vkDeviceWaitIdle ); LD( vkCreateSwapchainKHR ); LD( vkDestroySwapchainKHR );
	LD( vkGetSwapchainImagesKHR ); LD( vkAcquireNextImageKHR ); LD( vkQueuePresentKHR ); LD( vkQueueSubmit );
	LD( vkCreateImage ); LD( vkDestroyImage ); LD( vkGetImageMemoryRequirements ); LD( vkAllocateMemory ); LD( vkFreeMemory );
	LD( vkBindImageMemory ); LD( vkGetMemoryWin32HandleKHR ); LD( vkCreateSemaphore ); LD( vkDestroySemaphore );
	LD( vkGetSemaphoreWin32HandleKHR ); LD( vkCreateFence ); LD( vkDestroyFence ); LD( vkWaitForFences ); LD( vkResetFences );
	LD( vkGetFenceStatus );
	LD( vkCreateCommandPool ); LD( vkAllocateCommandBuffers ); LD( vkFreeCommandBuffers ); LD( vkBeginCommandBuffer );
	LD( vkEndCommandBuffer ); LD( vkResetCommandBuffer ); LD( vkCmdPipelineBarrier ); LD( vkCmdBlitImage );
	LD( vkCreateBuffer ); LD( vkDestroyBuffer ); LD( vkGetBufferMemoryRequirements ); LD( vkBindBufferMemory );
	LD( vkMapMemory ); LD( vkUnmapMemory ); LD( vkCmdCopyImageToBuffer ); LD( vkCmdResolveImage ); LD( vkCmdCopyImage );
	LD( vkCreateImageView ); LD( vkDestroyImageView ); LD( vkCreateSampler ); LD( vkDestroySampler );
	LD( vkCreateDescriptorSetLayout ); LD( vkDestroyDescriptorSetLayout ); LD( vkCreateDescriptorPool );
	LD( vkDestroyDescriptorPool ); LD( vkAllocateDescriptorSets ); LD( vkUpdateDescriptorSets );
	LD( vkCreatePipelineLayout ); LD( vkDestroyPipelineLayout ); LD( vkCreateShaderModule ); LD( vkDestroyShaderModule );
	LD( vkCreateGraphicsPipelines ); LD( vkDestroyPipeline ); LD( vkCreateRenderPass ); LD( vkDestroyRenderPass );
	LD( vkCreateFramebuffer ); LD( vkDestroyFramebuffer ); LD( vkCmdBeginRenderPass ); LD( vkCmdEndRenderPass );
	LD( vkCmdBindPipeline ); LD( vkCmdBindDescriptorSets ); LD( vkCmdPushConstants ); LD( vkCmdDraw );
	LD( vkCmdSetViewport ); LD( vkCmdSetScissor ); LD( vkCmdCopyBufferToImage );
	LD( vkCreatePipelineCache ); LD( vkDestroyPipelineCache ); LD( vkGetPipelineCacheData );
	LD( vkCmdDispatch ); LD( vkCreateComputePipelines );
	LD( vkCmdBindVertexBuffers ); LD( vkCmdBindIndexBuffer ); LD( vkCmdDrawIndexedIndirect ); LD( vkCmdSetDepthBias );
	LD( vkCmdSetStencilReference ); LD( vkCmdClearColorImage );
	LD( vkCmdClearDepthStencilImage ); LD( vkCmdCopyBuffer );
	LD( vkCreateRenderPass2 ); LD( vkCmdBeginRenderPass2 ); LD( vkCmdEndRenderPass2 );
	LD( vkCmdDrawIndexed );
	LD( vkCreateQueryPool ); LD( vkCmdResetQueryPool ); LD( vkCmdWriteTimestamp ); LD( vkGetQueryPoolResults );
#undef LD
	v.hasSwapchain = v.hasSwapchain && v.vkCreateSwapchainKHR != nullptr;
	v.win32Share = v.win32Share && v.vkGetMemoryWin32HandleKHR != nullptr && v.vkGetSemaphoreWin32HandleKHR != nullptr;
	if ( !headless && ( !v.hasSwapchain || !v.win32Share ) )
		return fail( "the device lacks a swapchain / win32 export entry point" );
	v.vkGetDeviceQueue( v.dev, v.family, 0, &v.queue );
	if ( v.computeFamily != v.family )
		v.vkGetDeviceQueue( v.dev, v.computeFamily, 0, &v.computeQueue );
	else if ( secondOnSameFamily )
		v.vkGetDeviceQueue( v.dev, v.family, 1, &v.computeQueue );
	else
		v.computeQueue = v.queue;
	VkCommandPoolCreateInfo pci { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pci.queueFamilyIndex = v.family;
	if ( v.vkCreateCommandPool( v.dev, &pci, nullptr, &v.pool ) != VK_SUCCESS )
		return fail( "vkCreateCommandPool failed" );
	v.ok = true;
	return true;
}

// the child window: over the view's client area, transparent to the mouse (HTTRANSPARENT: the view under it, same
// thread, takes the click), never activated, no erase (the swapchain fills it)
LRESULT CALLBACK childProc( HWND h, UINT m, WPARAM wp, LPARAM lp )
{
	switch ( m ) {
	case WM_NCHITTEST:
		return HTTRANSPARENT;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT:
		ValidateRect( h, nullptr );
		return 0;
	default:
		return DefWindowProcW( h, m, wp, lp );
	}
}

HWND makeChild( HWND parent, int w, int h )
{
	static ATOM cls = 0;
	if ( !cls ) {
		WNDCLASSEXW wc { sizeof( wc ) };
		wc.lpfnWndProc = childProc;
		wc.hInstance = GetModuleHandleW( nullptr );
		wc.lpszClassName = L"WwVkPresentChild";
		cls = RegisterClassExW( &wc );
		if ( !cls && GetLastError() == ERROR_CLASS_ALREADY_EXISTS )
			cls = 1;
	}
	return CreateWindowExW( WS_EX_NOPARENTNOTIFY, L"WwVkPresentChild", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_DISABLED,
		0, 0, w, h, parent, nullptr, GetModuleHandleW( nullptr ), nullptr );
}

/* the present worker (build 85: the present held the drawing thread 1.09 ms a frame): the Vulkan half (fence, acquire,
 * the flipped blit, submit, present) runs on its own thread; GL hands it the slot once its signal is flushed. The queue
 * and the swapchain are the worker's alone until drain() returns: every rebuild and teardown drains first. */
bool vkPart( int k, int w, int h, int vs, std::string & why, bool & rebuild, WwVkPresent::Split & sp );

struct Work
{
	int k = 0, w = 0, h = 0;
	int vs = -1;  // round 10: the view GL drew this frame (resolved on Vulkan into slot k); -1: GL blitted into slot k
	void * sync = nullptr;  // build 88: the worker's GL context waits this fence, then signals sem (null: signaled already)
	GLuint sem = 0, tex = 0;
	bool cpuWait = false;  // build 91: wait the fence on the CPU, no GL signal (signalRoute 2)
	HDC dc = nullptr;  // k < 0: the worker takes ctx current and keeps it (null ctx: lets its context go)
	HGLRC ctx = nullptr;
	bool tone = false;  // round 11 (k = -1): record and submit the tone pass on the view (toneWork)
	bool taa = false;   // lane VKSHARE1 (k = -1): the temporal AA's passes on the view (taaWork); shares tone's counters
	bool merge = false; // lane VKPOST2 (k = -1): the deferred tone pass, then the TAA, one crossing (mergeWork)
	bool sky = false;   // lane VKSKY1 (k = -1): the cell sky into the tone frame (skyWork); shares tone's counters
	int light = -1;     // lane VKLIGHT1 (k = -1): this LightPass's dispatches (lightWork); shares tone's counters
	bool ssr = false;   // lane VKLIGHT2 (k = -1): the reflections' stages (ssrWork); shares tone's counters
	bool ( *fn )( std::string & ) = nullptr;  // lane VKSHADOW1 (k = -1): a pass's own record + submit; shares tone's counters
	bool ( *fnArg )( void *, std::string & ) = nullptr;  // lane VKOBJ4 item 2 (k = -1): onWorker's job, fn's counters
	void * arg = nullptr;
	bool fx = false;    // lane VKAIR1 (k = -1): the air's sky pass or the clouds' march + resolve (fxWork); tone's counters
};

// round 11: the tone pass's record + submit, on the worker (the queue is the worker's)
bool toneWork( std::string & why );
bool taaWork( std::string & why );
bool mergeWork( std::string & why );
bool skyWork( std::string & why );
void skyDrop();
bool lightWork( int pass, std::string & why );
void lightDrop();
bool ssrWork( std::string & why );
void ssrDrop();
void csmDrop();  // lane VKSHADOW1
void lampDrop();  // lane VKLAMP1 (vklamp.inc)
bool fxWork( std::string & why );
void fxDrop();
bool farRecord( std::string & why );  // lane VKFAR1 (vkfardots.inc): fxWork's kind 2
bool fcRecord( std::string & why );   // lane VKFAR2 (vkfarcardsdraw.inc): fxWork's kind 3
void farDotsFree();                   // Wave 303 (vkfardots.inc): release FarDots Vulkan handles on shutdown
void fcDrawDrop();                    // Wave 150D.4: view-slot pass / pipes cleanup
bool waterRecord( std::string & why );  // lane VKWATER3 (vkwater.inc): fxWork's kind 4 (VKFAR2: and 5, the far LOD rings)
bool fbRecord( std::string & why );  // lane VKFAR2 (vkfogbloom.inc): fxWork's kind 6, the fog bloom
bool cfRecord( std::string & why );  // lane VKFAR2 (vkcloudfront.inc): fxWork's kind 7, the clouds in front
bool precipRecord( std::string & why );  // lane VKFAR2 (vkprecip.inc): fxWork's kind 8, rain / snow
bool underRecord( std::string & why );  // lane VKWATER4 (vkunder.inc): fxWork's kind 10, the underwater fog
bool taRecord( std::string & why );  // lane VKFAR7 (vktaareactive.inc): fxWork's kind 11, the TAA mask's reactive pass
bool csRecord( std::string & why );  // lane VKCLOUD3 (vkcloudshadow.inc): fxWork's kind 12, the cloud shadow map's build
bool cmRecord( std::string & why );  // lane VKCLOUD4 (vkcloudmap.inc): fxWork's kind 13, the cloud map's build
bool dmRecord( std::string & why );  // lane VKSMALL2 (vkdepthmax.inc): fxWork's kind 14, the frame's farthest depth
bool vrsRecord( std::string & why );  // lane VKSMALL3 (vkvrs.inc): fxWork's kind 15, the shading rate images
bool fxresRecord( std::string & why );  // lane VKSMALL5 (vkfxres.inc): fxWork's kind 16, the soft-effect layer
bool boltRecord( std::string & why );  // lane VKOBJ15 (vkbolt.inc): fxWork's kind 17, the lightning strips' preview
bool flyBakeRecord( std::string & why );  // lane VKCLOUD5 (vkcloudflybake.inc): fxWork's kind 19, the fly box's bake
void flyBakeDrop();  // lane VKCLOUD5 (vkcloudflybake.inc): the bake's slice views and framebuffers
void waterDrop();
void underDrop();  // lane VKWATER4 (vkunder.inc)
void objVelDrop();  // lane VKOBJ12 (vkobjvel.inc)
void camVelDrop();  // lane VKOBJ18 (vkcamvel.inc)
void objDrop();  // lane VKOBJ1
void blFree();  // lane VKOBJ2
void fogDrop();  // lane VKFAR2 (vkfog.inc): the air's integrate
void fgPaintDrop();  // lane VKGROUND7 (vkfgpaint.inc): the far ground paint's views and framebuffers
void ddgiFreeAll();  // lane VKFAR3 (vkddgi.inc): the DDGI atlas imports and the fetch pipeline

struct Worker
{
	std::mutex m;
	std::condition_variable cv, idle;
	std::deque<Work> q;
	std::thread::id threadId {};
	bool started = false, busy = false, rebuild = false;
	bool inFlight[kSlots] = {};  // queued or running: its vkDone signal is not submitted yet
	WwVkPresent::Split split;
	bool bindOk = false, lastOk = true;
	std::string bindWhy, lastWhy;
	std::uint64_t toneDone = 0;  // round 11: tone jobs the worker finished (submitted, or failed: toneOk)
	bool toneOk = true;
	std::string toneWhy;
};

Worker & wk()
{
	static Worker * w = new Worker;  // never destroyed: the detached thread waits on it until the process ends
	return *w;
}

// the worker's GL context: current on the worker thread from its bind job to its release job
struct SigGl
{
	HGLRC ctx = nullptr;
	void( WINAPI * waitSync )( void *, GLbitfield, GLuint64 ) = nullptr;
	void( WINAPI * deleteSync )( void * ) = nullptr;
	GLenum( WINAPI * clientWaitSync )( void *, GLbitfield, GLuint64 ) = nullptr;
	void( WINAPI * signalSemaphore )( GLuint, GLuint, const GLuint *, GLuint, const GLuint *, const GLenum * ) = nullptr;
};

bool sigBind( SigGl & sg, HDC dc, HGLRC ctx, std::string & why )
{
	if ( !wglMakeCurrent( dc, ctx ) ) {
		why = "wglMakeCurrent on the worker failed (error " + std::to_string( GetLastError() ) + ")";
		sg = SigGl();
		return false;
	}
	sg.ctx = ctx;
	sg.waitSync = reinterpret_cast<decltype( sg.waitSync )>( wglGetProcAddress( "glWaitSync" ) );
	sg.deleteSync = reinterpret_cast<decltype( sg.deleteSync )>( wglGetProcAddress( "glDeleteSync" ) );
	sg.clientWaitSync = reinterpret_cast<decltype( sg.clientWaitSync )>( wglGetProcAddress( "glClientWaitSync" ) );
	sg.signalSemaphore = reinterpret_cast<decltype( sg.signalSemaphore )>( wglGetProcAddress( "glSignalSemaphoreEXT" ) );
	if ( sg.waitSync && sg.deleteSync && sg.clientWaitSync && sg.signalSemaphore )
		return true;
	why = "no glWaitSync / glClientWaitSync / glSignalSemaphoreEXT in the worker's GL context";
	wglMakeCurrent( nullptr, nullptr );
	sg = SigGl();
	return false;
}

void workerLoop()
{
	Worker & W = wk();
	{
		std::lock_guard<std::mutex> lk( W.m );
		W.threadId = std::this_thread::get_id();
	}
	SigGl sg;
	for ( ;; ) {
		Work j;
		{
			std::unique_lock<std::mutex> lk( W.m );
			W.cv.wait( lk, [&W]() { return !W.q.empty(); } );
			j = W.q.front();
			W.q.pop_front();
			W.busy = true;
		}
		if ( j.fn || j.fnArg ) {  // lane VKSHADOW1: a pass that brings its own work function (the sun cascades)
			std::string why;
			const bool ok = j.fnArg ? j.fnArg( j.arg, why ) : j.fn( why );
			{
				std::lock_guard<std::mutex> lk( W.m );
				W.toneDone++;
				W.toneOk = ok;
				W.toneWhy = why;
				W.busy = false;
			}
			W.idle.notify_all();
			continue;
		}
		if ( j.tone || j.taa || j.merge || j.sky || j.ssr || j.light >= 0 || j.fx ) {
			std::string why;
			const bool ok = j.fx ? fxWork( why ) : j.light >= 0 ? lightWork( j.light, why )
				: j.ssr ? ssrWork( why ) : j.merge ? mergeWork( why ) : j.sky ? skyWork( why ) : j.taa ? taaWork( why ) : toneWork( why );
			{
				std::lock_guard<std::mutex> lk( W.m );
				W.toneDone++;
				W.toneOk = ok;
				W.toneWhy = why;
				W.busy = false;
			}
			W.idle.notify_all();
			continue;
		}
		if ( j.k < 0 ) {
			std::string why;
			bool ok = true;
			if ( j.ctx )
				ok = sigBind( sg, j.dc, j.ctx, why );
			else if ( sg.ctx ) {
				wglMakeCurrent( nullptr, nullptr );
				sg = SigGl();
			}
			{
				std::lock_guard<std::mutex> lk( W.m );
				W.bindOk = ok;
				W.bindWhy = why;
				W.busy = false;
			}
			W.idle.notify_all();
			continue;
		}
		const double t0 = nowMs();
		std::string why;
		bool rebuild = false, ok = false;
		WwVkPresent::Split one;
		if ( j.sync && !sg.ctx ) {
			why = "the worker has no GL context: GL's signal was not sent";
			rebuild = true;
		} else {
			if ( j.sync && j.cpuWait ) {  // build 91: GL's frame done, seen on the CPU; nothing goes to the GPU from here
				const double ts = nowMs();
				const GLenum r = sg.clientWaitSync( j.sync, 0, 1000000000ull );
				sg.deleteSync( j.sync );
				if ( r != kAlreadySignaled && r != kConditionSatisfied )
					why = "glClientWaitSync returned " + std::to_string( r ) + " (the frame went on)";
				one.signalMs = nowMs() - ts;
			} else if ( j.sync ) {  // build 88: GL's frame fence (a GPU wait, in order), then the signal Vulkan's submit waits
				const double ts = nowMs();
				const GLenum general = kLayoutGeneral;
				sg.waitSync( j.sync, 0, kTimeoutIgnored );
				sg.deleteSync( j.sync );
				sg.signalSemaphore( j.sem, 0, nullptr, 1, &j.tex, &general );
				one.signalMs = nowMs() - ts;
			}
			ok = vkPart( j.k, j.w, j.h, j.vs, why, rebuild, one );
		}
		const double ms = nowMs() - t0;
		{
			std::lock_guard<std::mutex> lk( W.m );
			WwVkPresent::Split & s = W.split;
			s.n++;
			s.signalMs += one.signalMs;
			s.fenceMs += one.fenceMs;
			s.acquireMs += one.acquireMs;
			s.recordMs += one.recordMs;
			s.submitMs += one.submitMs;
			s.presentMs += one.presentMs;
			s.totalMs += ms;
			s.maxMs = std::max( s.maxMs, ms );
			if ( !ok ) {
				s.failed++;
				s.why = why;
			}
			W.rebuild = W.rebuild || rebuild;
			W.lastOk = ok;
			W.lastWhy = why;
			W.busy = false;
			W.inFlight[j.k] = false;
		}
		W.idle.notify_all();
	}
}

void hand( const Work & j )
{
	Worker & W = wk();
	{
		std::lock_guard<std::mutex> lk( W.m );
		if ( !W.started ) {
			W.started = true;
			std::thread( workerLoop ).detach();
		}
		if ( j.k >= 0 )
			W.inFlight[j.k] = true;
		W.q.push_back( j );
	}
	W.cv.notify_one();
}

void waitSlot( int k )
{
	Worker & W = wk();
	std::unique_lock<std::mutex> lk( W.m );
	W.idle.wait( lk, [&W, k]() { return !W.inFlight[k]; } );
}

void drain()
{
	Worker & W = wk();
	std::unique_lock<std::mutex> lk( W.m );
	// Wave 278F: Never self-deadlock when a worker-thread callback (e.g. ptHostDrawWorker -> makeImageNative)
	// calls nativeOneShot() -> drain() while W.busy == true on the worker thread itself!
	if ( W.threadId == std::this_thread::get_id() )
		return;
	W.idle.wait( lk, [&W]() { return W.q.empty() && !W.busy; } );
}

// lane VKFLIGHT4 item 1: the view's QPainter overlay on Vulkan (vkoverlay.inc)
void ovPresent( int k, VkImage img, bool view );
bool ovOn( int k );
void ovRecord( VkCommandBuffer cmd, int k, VkImage img );

bool takeRebuild()
{
	Worker & W = wk();
	std::lock_guard<std::mutex> lk( W.m );
	const bool r = W.rebuild;
	W.rebuild = false;
	return r;
}

WwVkPresent::Split takeWorkerSplit()
{
	Worker & W = wk();
	std::lock_guard<std::mutex> lk( W.m );
	const WwVkPresent::Split s = W.split;
	W.split = WwVkPresent::Split();
	return s;
}

void dropSlots( bool glAlive )
{
	Vk & v = vk();
	Chain & c = ch();
	Gl & g = gl();
	for ( Slot & s : c.slot ) {
		std::string fw;
		if ( !fenceDone( s.fence, s.pending, "slot drop", fw ) ) {
			// its blit may still read the slot: the slot's GL and Vulkan objects are left (a leak beats freeing them in use)
			s = Slot();
			continue;
		}
		if ( glAlive ) {
			if ( s.fbo )
				g.deleteFramebuffers( 1, &s.fbo );
			if ( s.tex )
				g.deleteTextures( 1, &s.tex );
			if ( s.memObj )
				g.deleteMemoryObjects( 1, &s.memObj );
			if ( s.glDoneGl )
				g.deleteSemaphores( 1, &s.glDoneGl );
			if ( s.vkDoneGl )
				g.deleteSemaphores( 1, &s.vkDoneGl );
		}
		for ( VkSemaphore * x : { &s.glDone, &s.vkDone, &s.acquired } )
			if ( *x )
				v.vkDestroySemaphore( v.dev, *x, nullptr );
		if ( s.fence )
			v.vkDestroyFence( v.dev, s.fence, nullptr );
		if ( s.cmd )
			v.vkFreeCommandBuffers( v.dev, v.pool, 1, &s.cmd );
		if ( s.img )
			v.vkDestroyImage( v.dev, s.img, nullptr );
		if ( s.mem )
			v.vkFreeMemory( v.dev, s.mem, nullptr );
		s = Slot();
	}
}

void dropSwap( bool keepOld, VkSwapchainKHR * old )
{
	Vk & v = vk();
	Chain & c = ch();
	for ( VkSemaphore s : c.renderDone )
		v.vkDestroySemaphore( v.dev, s, nullptr );
	c.renderDone.clear();
	c.images.clear();
	if ( keepOld && old )
		*old = c.swap;
	else if ( c.swap )
		v.vkDestroySwapchainKHR( v.dev, c.swap, nullptr );
	c.swap = VK_NULL_HANDLE;
}

// the worker's GL context goes (the worker lets it go first: a context current on another thread is not deleted)
void dropSig( Chain & c )
{
	if ( c.sigCtx ) {
		Work j;
		j.k = -1;
		hand( j );
		drain();
		wglDeleteContext( c.sigCtx );
	}
	if ( c.sigDc )
		ReleaseDC( c.sigWnd, c.sigDc );
	if ( c.sigWnd )
		DestroyWindow( c.sigWnd );
	c.sigCtx = nullptr;
	c.sigDc = nullptr;
	c.sigWnd = nullptr;
}

// GL current: the worker's GL context, sharing GL's (the slot textures, the semaphores, the fence), bound once and checked
bool makeSig( Chain & c, std::string & why )
{
	HDC mdc = wglGetCurrentDC();
	HGLRC mctx = wglGetCurrentContext();
	const int pf = mdc ? GetPixelFormat( mdc ) : 0;
	if ( !pf || !mctx ) {
		why = "GL's window has no pixel format";
		return false;
	}
	PIXELFORMATDESCRIPTOR pfd {};
	DescribePixelFormat( mdc, pf, sizeof( pfd ), &pfd );
	static const bool registered = []() {
		WNDCLASSA wc {};
		wc.style = CS_OWNDC;
		wc.lpfnWndProc = DefWindowProcA;
		wc.hInstance = GetModuleHandleA( nullptr );
		wc.lpszClassName = "WwVkPresentSignal";
		return RegisterClassA( &wc ) != 0;
	}();
	( void ) registered;
	c.sigWnd = CreateWindowExA( WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "WwVkPresentSignal", "", WS_POPUP, 0, 0, 1, 1, nullptr,
		nullptr, GetModuleHandleA( nullptr ), nullptr );
	c.sigDc = c.sigWnd ? GetDC( c.sigWnd ) : nullptr;
	if ( !c.sigDc || !SetPixelFormat( c.sigDc, pf, &pfd ) ) {
		why = "the signal window took no pixel format (error " + std::to_string( GetLastError() ) + ")";
		dropSig( c );
		return false;
	}
	using CreateCtx = HGLRC( WINAPI * )( HDC, HGLRC, const int * );
	const auto create = reinterpret_cast<CreateCtx>( wglGetProcAddress( "wglCreateContextAttribsARB" ) );
	c.sigCtx = create ? create( c.sigDc, mctx, nullptr ) : nullptr;
	if ( !c.sigCtx ) {
		c.sigCtx = wglCreateContext( c.sigDc );
		if ( c.sigCtx && !wglShareLists( mctx, c.sigCtx ) ) {
			wglDeleteContext( c.sigCtx );
			c.sigCtx = nullptr;
		}
	}
	if ( !c.sigCtx ) {
		why = "no GL context sharing GL's objects (error " + std::to_string( GetLastError() ) + ")";
		dropSig( c );
		return false;
	}
	Work j;
	j.k = -1;
	j.dc = c.sigDc;
	j.ctx = c.sigCtx;
	hand( j );
	drain();
	bool ok = false;
	{
		Worker & W = wk();
		std::lock_guard<std::mutex> lk( W.m );
		ok = W.bindOk;
		why = W.bindWhy;
	}
	if ( !ok )
		dropSig( c );
	return ok;
}

void dropAll( bool glAlive )
{
	Vk & v = vk();
	Chain & c = ch();
	drain();
	dropSig( c );
	if ( v.ok ) {
		v.vkDeviceWaitIdle( v.dev );
		dropSlots( glAlive && !c.native );
		dropSwap( false, nullptr );
		if ( c.surface )
			v.vkDestroySurfaceKHR( v.inst, c.surface, nullptr );
	}
	if ( c.child )
		DestroyWindow( c.child );
	c = Chain();
}

bool exportSem( VkSemaphore & s, GLuint & gs, std::string & why )
{
	Vk & v = vk();
	Gl & g = gl();
	VkExportSemaphoreCreateInfo ex { VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO };
	ex.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkSemaphoreCreateInfo si { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	si.pNext = &ex;
	if ( v.vkCreateSemaphore( v.dev, &si, nullptr, &s ) != VK_SUCCESS ) {
		why = "vkCreateSemaphore (exportable) failed";
		return false;
	}
	VkSemaphoreGetWin32HandleInfoKHR gi { VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR };
	gi.semaphore = s;
	gi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE hd = nullptr;
	if ( v.vkGetSemaphoreWin32HandleKHR( v.dev, &gi, &hd ) != VK_SUCCESS || !hd ) {
		why = "vkGetSemaphoreWin32HandleKHR failed";
		return false;
	}
	g.genSemaphores( 1, &gs );
	while ( g.getError() != 0 ) {}
	g.importSemaphoreWin32Handle( gs, kHandleOpaqueWin32, hd );
	const GLenum err = g.getError();	// before the close (see makeSlot)
	CloseHandle( hd );
	if ( err != 0 ) {
		why = "the GL import of a semaphore failed (GL error " + std::to_string( err ) + ")";
		return false;
	}
	return true;
}

// lane VKWATER4: the last oneShot's result (submit, wait, reset: the first that failed), for the failure lines
VkResult & oneShotResult()
{
	static VkResult r = VK_SUCCESS;
	return r;
}

/* lane VKOBJ5: a missed wait (red WW_VKFENCE_RED=oneshot, faked after the real wait) prints fenceMiss's `vk fence:` line
 * and returns false: the caller refuses, the frame stays on GL. Its callers free the command buffer and the fence (or
 * record into them again) right after, so a real miss waits the device idle first: neither is freed or reused in flight */
bool oneShot( VkCommandBuffer cmd, VkFence fence )
{
	Vk & v = vk();
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	VkResult r = v.vkQueueSubmit( v.queue, 1, &si, fence );
	if ( r == VK_SUCCESS ) {
		r = v.vkWaitForFences( v.dev, 1, &fence, VK_TRUE, 1000000000ull );
		const bool real = r != VK_SUCCESS;
		if ( WwVkPresent::fenceRed( "oneshot" ) )
			r = VK_TIMEOUT;
		if ( r != VK_SUCCESS ) {
			WwVkPresent::fenceMiss( "oneshot", int( r ) );
			if ( real )
				v.vkDeviceWaitIdle( v.dev );
			v.vkResetFences( v.dev, 1, &fence );
			oneShotResult() = r;
			return false;
		}
	}
	if ( r == VK_SUCCESS )
		r = v.vkResetFences( v.dev, 1, &fence );
	oneShotResult() = r;
	return r == VK_SUCCESS;
}

// a ring slot: an RGBA8 image GL imported (its frame lands there), its two semaphores, its fence and command buffer
bool makeSlot( Slot & s, int w, int h, std::string & why )
{
	Vk & v = vk();
	Gl & g = gl();
	VkExternalMemoryImageCreateInfo ext { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
	ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.pNext = &ext;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	ci.mipLevels = 1;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	// every use GL's texture could have (vkframe.cpp imgUsage's single-sample set): the import fails with fewer
	ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
		| VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &s.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (a ring image) failed";
		return false;
	}
	VkMemoryRequirements r;
	v.vkGetImageMemoryRequirements( v.dev, s.img, &r );
	VkMemoryDedicatedAllocateInfo ded { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	ded.image = s.img;
	VkExportMemoryAllocateInfo exp { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	exp.pNext = &ded;
	exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.pNext = &exp;
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &s.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, s.img, s.mem, 0 ) != VK_SUCCESS ) {
		why = "no exportable device memory for a ring image";
		return false;
	}
	VkSemaphoreCreateInfo si { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if ( v.vkCreateSemaphore( v.dev, &si, nullptr, &s.acquired ) != VK_SUCCESS || v.vkCreateFence( v.dev, &fi, nullptr, &s.fence ) != VK_SUCCESS
		|| v.vkAllocateCommandBuffers( v.dev, &cai, &s.cmd ) != VK_SUCCESS ) {
		why = "a ring slot's semaphore / fence / command buffer failed";
		return false;
	}
	// GENERAL from the start (both sides keep it there: GL's semaphores name GL_LAYOUT_GENERAL_EXT)
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( s.cmd, &bi );
	VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = s.img;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	v.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
	v.vkEndCommandBuffer( s.cmd );
	if ( !oneShot( s.cmd, s.fence ) ) {
		why = "the ring image's first layout change failed";
		return false;
	}
	VkMemoryGetWin32HandleInfoKHR mi { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
	mi.memory = s.mem;
	mi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE mh = nullptr;
	if ( v.vkGetMemoryWin32HandleKHR( v.dev, &mi, &mh ) != VK_SUCCESS || !mh ) {
		why = "vkGetMemoryWin32HandleKHR failed";
		return false;
	}
	while ( g.getError() != 0 ) {}
	GLint was = 0;
	g.getIntegerv( kTexBinding2D, &was );
	g.createMemoryObjects( 1, &s.memObj );
	const GLint one = 1;
	g.memoryObjectParameteriv( s.memObj, kDedicated, &one );
	g.importMemoryWin32Handle( s.memObj, GLuint64( r.size ), kHandleOpaqueWin32, mh );
	// read GL's error BEFORE the handle closes: glGetError waits for the driver's thread, which imports the handle
	// later (closed first: GL_OUT_OF_MEMORY on every import, 5070 Ti 11-12)
	const GLenum errImport = g.getError();
	CloseHandle( mh );
	g.genTextures( 1, &s.tex );
	g.bindTexture( kTexture2D, s.tex );
	g.texStorageMem2D( kTexture2D, 1, kRgba8, w, h, s.memObj, 0 );
	const GLenum errStorage = g.getError();
	g.texParameteri( kTexture2D, kTexMinFilter, GLint( kNearest ) );
	g.texParameteri( kTexture2D, kTexMagFilter, GLint( kNearest ) );
	g.bindTexture( kTexture2D, GLuint( was ) );
	GLint rd = 0, dr = 0;
	g.getIntegerv( kReadFbBinding, &rd );
	g.getIntegerv( kDrawFbBinding, &dr );
	g.genFramebuffers( 1, &s.fbo );
	g.bindFramebuffer( kDrawFb, s.fbo );
	g.framebufferTexture2D( kDrawFb, kColorAttach0, kTexture2D, s.tex, 0 );
	const GLenum st = g.checkFramebufferStatus( kDrawFb );
	g.bindFramebuffer( kReadFb, GLuint( rd ) );
	g.bindFramebuffer( kDrawFb, GLuint( dr ) );
	const GLenum err = g.getError();
	if ( errImport || errStorage || err != 0 || st != kFbComplete ) {
		why = "the GL import of a ring image failed (GL error at the import " + std::to_string( errImport ) + ", the storage "
			+ std::to_string( errStorage ) + ", the framebuffer " + std::to_string( err ) + ", its status " + std::to_string( st ) + "; " + std::to_string( r.size ) + " bytes, memory type "
			+ std::to_string( ai.memoryTypeIndex ) + " of 0x" + std::to_string( r.memoryTypeBits ) + ")";
		return false;
	}
	return exportSem( s.glDone, s.glDoneGl, why ) && exportSem( s.vkDone, s.vkDoneGl, why );
}

// Wave 150C: pure-Vulkan device-local ring slot (zero GL_EXT_memory_object / GL_EXT_semaphore / GL context)
bool makeSlotNative( Slot & s, int w, int h, std::string & why )
{
	Vk & v = vk();
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	ci.mipLevels = 1;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
		| VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &s.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (native ring image) failed";
		return false;
	}
	VkMemoryRequirements r {};
	v.vkGetImageMemoryRequirements( v.dev, s.img, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &s.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, s.img, s.mem, 0 ) != VK_SUCCESS ) {
		why = "device memory (native ring image) failed";
		return false;
	}
	VkSemaphoreCreateInfo si { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if ( v.vkCreateSemaphore( v.dev, &si, nullptr, &s.acquired ) != VK_SUCCESS || v.vkCreateFence( v.dev, &fi, nullptr, &s.fence ) != VK_SUCCESS
		|| v.vkAllocateCommandBuffers( v.dev, &cai, &s.cmd ) != VK_SUCCESS ) {
		why = "native ring slot semaphore / fence / command buffer failed";
		return false;
	}
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( s.cmd, &bi );
	VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = s.img;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	v.vkCmdPipelineBarrier( s.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
	v.vkEndCommandBuffer( s.cmd );
	if ( !oneShot( s.cmd, s.fence ) ) {
		why = "initial layout transition (native ring image) failed";
		return false;
	}
	s.glWaited = true;
	return true;
}

// lane VKAIR9: a gate-only red (tests/vkframe/slice3d.cpp), never set by the app: 3D images made without 2D_ARRAY_COMPATIBLE
int & sharedSliceRed()
{
	static int r = 0;
	return r;
}

/* round 10: one image the present device makes and GL imports (the view's colour or depth / stencil), GENERAL on both
 * sides; samples 1 = a plain 2D texture. The route's other shared targets (the LUT, TAA's history and vectors, the
 * overlay) take the same steps: this is the one place they are written. Lane VKSHARE1: type 3D (d deep) or a 2D array
 * (layers), single-sample, GL_TEXTURE_3D / GL_TEXTURE_2D_ARRAY through glTexStorageMem3DEXT; one mip level always. */
bool makeShared( VkImage & img, VkDeviceMemory & mem, GLuint & tex, GLuint & obj, VkFormat fmt, GLenum glFmt, int samples, int w,
	int h, bool depth, double & mb, std::string & why, VkImageType type = VK_IMAGE_TYPE_2D, int d = 1, int layers = 1, int levels = 1,
	bool cube = false,  // lane VKOBJ4: a cube array (layers = 6 per cube; GL_TEXTURE_CUBE_MAP_ARRAY), the lamps' shadow cubes
	bool * slices = nullptr )  // lane VKAIR9: out, a 3D colour image whose slices take 2D views (render targets)
{
	levels = ( samples == 1 && !depth ) ? std::max( levels, 1 ) : 1;  // lanes VKLIGHT1 / VKAIR1: a mipped 2D, 2D array or 3D input
	Vk & v = vk();
	Gl & g = gl();
	const bool is3d = type == VK_IMAGE_TYPE_3D, layered = !is3d && layers > 1;
	const bool depthOnly = fmt == VK_FORMAT_D16_UNORM  // lane VKSHADOW1: the sun cascades (a layered D16 is allowed)
		|| fmt == VK_FORMAT_X8_D24_UNORM_PACK32 || fmt == VK_FORMAT_D32_SFLOAT;  // lane VKOBJ1: the objects' prepass
	if ( ( is3d || layered ) && ( samples != 1 || ( depth && !( layered && depthOnly ) ) || !g.texStorageMem3D ) ) {
		why = !g.texStorageMem3D ? "no glTexStorageMem3DEXT (a 3D / layered shared target)" : "a 3D / layered shared target is single-sample colour or D16 only";
		return false;
	}
	d = is3d ? std::max( d, 1 ) : 1;
	layers = is3d ? 1 : std::max( layers, 1 );
	levels = ( samples == 1 && !depth ) ? std::max( levels, 1 ) : 1;  // lane VKAIR1: a mip chain (the clouds' noise volumes)
	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	// every use GL's texture could have (the import fails with fewer); multisample storage is optional: never asked
	VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
		| ( depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT );
	if ( samples == 1 && !depth )
		usage |= VK_IMAGE_USAGE_STORAGE_BIT;
	if ( cube && ( is3d || w != h || layers % 6 ) ) {
		why = "a cube array is square, 2D and six layers a cube";
		return false;
	}
	VkImageCreateFlags flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
	// lane VKAIR9: a 3D colour image is 2D_ARRAY_COMPATIBLE, so one slice can be a colour attachment (GL's
	// glFramebufferTextureLayer on a 3D texture: the air inject and its history strata); dropped only when the device
	// refuses the format with it (then the slices are sampled / copied only)
	if ( is3d && !depth && !sharedSliceRed() )
		flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
	VkImageFormatProperties ip {};
	auto offered = [&]() {
		return v.vkGetPhysicalDeviceImageFormatProperties( v.phys, fmt, type, VK_IMAGE_TILING_OPTIMAL, usage, flags, &ip ) == VK_SUCCESS
			&& ( ip.sampleCounts & sc ) && ip.maxExtent.width >= std::uint32_t( w ) && ip.maxExtent.height >= std::uint32_t( h )
			&& ip.maxExtent.depth >= std::uint32_t( d ) && ip.maxArrayLayers >= std::uint32_t( layers ) && ip.maxMipLevels >= std::uint32_t( levels );
	};
	bool ok = offered();
	if ( !ok && ( usage & VK_IMAGE_USAGE_STORAGE_BIT ) ) {  // a format without storage (R8 / RG16F on some devices): sampled only
		usage &= ~VkImageUsageFlags( VK_IMAGE_USAGE_STORAGE_BIT );
		ok = offered();
		if ( !ok )
			usage |= VK_IMAGE_USAGE_STORAGE_BIT;
	}
	if ( !ok && ( flags & VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT ) ) {  // lane VKAIR9: the old 3D image (no slice views)
		flags &= ~VkImageCreateFlags( VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT );
		ok = offered();
		if ( !ok && ( usage & VK_IMAGE_USAGE_STORAGE_BIT ) ) {
			usage &= ~VkImageUsageFlags( VK_IMAGE_USAGE_STORAGE_BIT );
			ok = offered();
		}
	}
	if ( !ok ) {
		why = std::string( depth ? "depth / stencil" : "colour" ) + " format " + std::to_string( int( fmt ) ) + " at " + std::to_string( samples )
			+ " samples (" + ( is3d ? "3D" : cube ? "cube array" : layered ? "2D array" : "2D" ) + ") is not offered by the device";
		return false;
	}
	VkExternalMemoryImageCreateInfo ext { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
	ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.pNext = &ext;
	ci.flags = flags;
	ci.imageType = type;
	ci.format = fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), std::uint32_t( d ) };
	ci.mipLevels = std::uint32_t( levels );
	ci.arrayLayers = std::uint32_t( layers );
	ci.samples = sc;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = usage;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &img ) != VK_SUCCESS ) {
		why = "vkCreateImage (a view image) failed";
		return false;
	}
	VkMemoryRequirements r;
	v.vkGetImageMemoryRequirements( v.dev, img, &r );
	VkMemoryDedicatedAllocateInfo ded { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	ded.image = img;
	VkExportMemoryAllocateInfo exp { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	exp.pNext = &ded;
	exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.pNext = &exp;
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, img, mem, 0 ) != VK_SUCCESS ) {
		why = "no exportable device memory for a view image";
		return false;
	}
	mb += double( r.size ) / 1048576.0;
	// UNDEFINED -> GENERAL once, in a command buffer of its own
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	bool laid = false;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = img;
		b.subresourceRange = { VkImageAspectFlags( depthOnly ? VK_IMAGE_ASPECT_DEPTH_BIT
			: depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT ),
			0, std::uint32_t( levels ), 0, std::uint32_t( layers ) };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		v.vkEndCommandBuffer( cmd );
		laid = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( !laid ) {
		why = "a view image's first layout change failed (VkResult " + std::to_string( int( oneShotResult() ) ) + ")";
		return false;
	}
	VkMemoryGetWin32HandleInfoKHR mi { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
	mi.memory = mem;
	mi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE mh = nullptr;
	if ( v.vkGetMemoryWin32HandleKHR( v.dev, &mi, &mh ) != VK_SUCCESS || !mh ) {
		why = "vkGetMemoryWin32HandleKHR (a view image) failed";
		return false;
	}
	const GLenum target = is3d ? kTexture3D : cube ? kTextureCubeArray : layered ? kTexture2DArray : samples > 1 ? kTexture2DMs : kTexture2D;
	while ( g.getError() != 0 ) {}
	GLint was = 0;
	g.getIntegerv( is3d ? kTexBinding3D : cube ? kTexBindingCubeArray : layered ? kTexBinding2DArray : samples > 1 ? kTexBinding2DMs : kTexBinding2D,
		&was );
	g.createMemoryObjects( 1, &obj );
	const GLint one = 1;
	g.memoryObjectParameteriv( obj, kDedicated, &one );
	g.importMemoryWin32Handle( obj, GLuint64( r.size ), kHandleOpaqueWin32, mh );
	const GLenum errImport = g.getError();  // before the close (makeSlot)
	CloseHandle( mh );
	g.genTextures( 1, &tex );
	g.bindTexture( target, tex );
	if ( samples > 1 )
		g.texStorageMem2DMultisample( target, samples, glFmt, w, h, 1, obj, 0 );
	else {
		if ( is3d || layered )
			g.texStorageMem3D( target, levels, glFmt, w, h, is3d ? d : layers, obj, 0 );
		else
			g.texStorageMem2D( target, levels, glFmt, w, h, obj, 0 );
		g.texParameteri( target, kTexMinFilter, GLint( kNearest ) );
		g.texParameteri( target, kTexMagFilter, GLint( kNearest ) );
	}
	const GLenum errStorage = g.getError();
	g.bindTexture( target, GLuint( was ) );
	if ( errImport || errStorage ) {
		why = std::string( "the GL import of a view image failed (GL error at the import " ) + std::to_string( errImport )
			+ ", the storage " + std::to_string( errStorage ) + "; " + std::to_string( r.size ) + " bytes)";
		return false;
	}
	if ( slices )
		*slices = ( flags & VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT ) != 0;
	return true;
}

// round 11: the tone pass's framebuffers and image views of the view ring (defined with the tone pass)
void toneFbsDrop();
void taaFbsDrop();  // lane VKSHARE1: the temporal AA's copy-back framebuffers over the same ring

// the views go (GL alive: its textures, memory objects and FBO too); the caller drained the worker
/* lane VKSHARE1: the keyed single-sample targets other passes keep on the present device (sharedTarget): GL draws and
 * reads them by their GL names as before; a Vulkan pass finds the image by its key (sharedFind) */
struct Shared
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkImageView attView = VK_NULL_HANDLE;  // lane VKOBJ4 open item 3: a stencil format's depth and stencil view (a render pass attachment)
	GLuint tex = 0, obj = 0;
	void * glCtx = nullptr;
	int type = 0, w = 0, h = 0, d = 0, levels = 1;
	int samples = 1;  // lane VKOBJ1: the objects' multisample depth
	GLenum glFmt = 0;
	VkFormat fmt = VK_FORMAT_UNDEFINED;
	double mb = 0.0;
	bool borrowed = false;  // lane VKOBJ4 open item 3: another owner's images (the tone frame), found by key, never freed here
	bool slices = false;  // lane VKAIR9: a 3D colour target made 2D_ARRAY_COMPATIBLE (sliceView works)
};

std::map<std::uintptr_t, Shared> & shareds()
{
	static std::map<std::uintptr_t, Shared> m;
	return m;
}

WwVkPresent::SharedStat & sharedStat()
{
	static WwVkPresent::SharedStat s;
	return s;
}

VkFormat vkFormatOf( GLenum f, bool & depth )
{
	depth = f == kDepth24Stencil8 || f == kDepth16 || f == kDepth24 || f == kDepth32f || f == kDepth32fS8;
	switch ( f ) {
	case kDepth16: return VK_FORMAT_D16_UNORM;  // lane VKSHADOW1
	case kDepth24: return VK_FORMAT_X8_D24_UNORM_PACK32;  // lane VKOBJ1 (EXT_external_objects' pairing)
	case kDepth32f: return VK_FORMAT_D32_SFLOAT;
	case kRgba16f: return VK_FORMAT_R16G16B16A16_SFLOAT;
	case kRgba32f: return VK_FORMAT_R32G32B32A32_SFLOAT;
	case kRgba8: return VK_FORMAT_R8G8B8A8_UNORM;
	case 0x8C43: return VK_FORMAT_R8G8B8A8_SRGB;  // lane VKFLIGHT7: SRGB8_ALPHA8, the env cube (sampled with the decode on)
	case kGlRg32f: return VK_FORMAT_R32G32_SFLOAT;
	case kGlRg16f: return VK_FORMAT_R16G16_SFLOAT;
	case kGlR32f: return VK_FORMAT_R32_SFLOAT;
	case kGlR8: return VK_FORMAT_R8_UNORM;
	case kGlRg8: return VK_FORMAT_R8G8_UNORM;
	case kGlRg16: return VK_FORMAT_R16G16_UNORM;  // lane VKFAR9: the shadow set's ussTerrMap
	case kDepth24Stencil8: return VK_FORMAT_D24_UNORM_S8_UINT;
	case kDepth32fS8: return VK_FORMAT_D32_SFLOAT_S8_UINT;  // lane VKWATER2
	case kGlR32ui: return VK_FORMAT_R32_UINT;  // lane VKWATER2: waterInfoAtlas / FlowAtlas / SkyIndex
	case kGlRg32ui: return VK_FORMAT_R32G32_UINT;  // waterInfoIndex / FlowIndex
	case kGlR8ui: return VK_FORMAT_R8_UINT;  // waterSkyAtlas
	case kGlRgba32ui: return VK_FORMAT_R32G32B32A32_UINT;  // lane VKFAR3: fgGrid
	case kGlRgba16ui: return VK_FORMAT_R16G16B16A16_UINT;  // lane VKFAR3: fgCells
	case kGlR11fG11fB10f: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;  // lane VKFAR17: the probe atlas (R in the low bits on both)
	default: return VK_FORMAT_UNDEFINED;
	}
}

// the caller drained the worker and waited the device idle
void sharedFree( Shared & s, bool glAlive )
{
	Vk & v = vk();
	if ( s.borrowed ) {  // the owner frees them
		s = Shared();
		return;
	}
	if ( glAlive ) {
		if ( s.tex )
			gl().deleteTextures( 1, &s.tex );
		if ( s.obj )
			gl().deleteMemoryObjects( 1, &s.obj );
	}
	if ( s.view )
		v.vkDestroyImageView( v.dev, s.view, nullptr );
	if ( s.attView )
		v.vkDestroyImageView( v.dev, s.attView, nullptr );
	if ( s.img )
		v.vkDestroyImage( v.dev, s.img, nullptr );
	if ( s.mem )
		v.vkFreeMemory( v.dev, s.mem, nullptr );
	s = Shared();
}

const Shared * sharedFind( std::uintptr_t key )
{
	auto it = shareds().find( key );
	void * wantCtx = view().native ? nullptr : gl().ctx;
	return it != shareds().end() && it->second.glCtx == wantCtx ? &it->second : nullptr;
}

/* lane VKAIR9: a 2D colour view of slice z of a 3D shared target (level 0), a render pass attachment as GL's
 * glFramebufferTextureLayer( 3D, z ); the caller destroys it. Refused unless the image was made 2D_ARRAY_COMPATIBLE. */
VkImageView sliceView( const Shared & s, int z, std::string & why )
{
	if ( s.type != 1 || !s.img ) {
		why = "a slice view of a shared target that is not 3D";
		return VK_NULL_HANDLE;
	}
	if ( !s.slices ) {
		why = "the 3D shared target was made without 2D_ARRAY_COMPATIBLE (no slice view)";
		return VK_NULL_HANDLE;
	}
	if ( z < 0 || z >= s.d ) {
		why = "slice " + std::to_string( z ) + " of a 3D shared target " + std::to_string( s.d ) + " deep";
		return VK_NULL_HANDLE;
	}
	Vk & v = vk();
	VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = s.img;
	ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ci.format = s.fmt;
	ci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, std::uint32_t( z ), 1 };
	VkImageView out = VK_NULL_HANDLE;
	if ( v.vkCreateImageView( v.dev, &ci, nullptr, &out ) != VK_SUCCESS ) {
		why = "vkCreateImageView (a 3D slice) failed";
		return VK_NULL_HANDLE;
	}
	return out;
}

// Wave 150B: forward declarations for makeView() borrowed shareds() registration
std::uint64_t & sharedGen();
VkImageView imageView( VkImage img, VkImageViewType type, VkFormat fmt, VkImageAspectFlags aspect, std::uint32_t levels = 1,
	std::uint32_t layers = 1 );

void dropView( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	View & V = view();
	toneFbsDrop();
	taaFbsDrop();
	WwVkPresent::edOvlFree();
	WwVkPresent::directFbsDrop();
	const bool glClean = glAlive && !V.native;
	bool sharedMoved = false;
	for ( ViewSlot & s : V.slot ) {
		sharedMoved = shareds().erase( reinterpret_cast<std::uintptr_t>( &s.color ) ) > 0 || sharedMoved;
		sharedMoved = shareds().erase( reinterpret_cast<std::uintptr_t>( &s.ds ) ) > 0 || sharedMoved;
		if ( glClean ) {
			for ( GLuint * t : { &s.colorTex, &s.dsTex } )
				if ( *t )
					g.deleteTextures( 1, t );
			for ( GLuint * o : { &s.colorObj, &s.dsObj } )
				if ( *o )
					g.deleteMemoryObjects( 1, o );
		}
		for ( VkImageView * iv : { &s.colorView, &s.dsView, &s.depthView } )
			if ( *iv )
				v.vkDestroyImageView( v.dev, *iv, nullptr );
		for ( VkImage * i : { &s.color, &s.ds } )
			if ( *i )
				v.vkDestroyImage( v.dev, *i, nullptr );
		for ( VkDeviceMemory * m : { &s.colorMem, &s.dsMem } )
			if ( *m )
				v.vkFreeMemory( v.dev, *m, nullptr );
		s = ViewSlot();
	}
	if ( sharedMoved )
		sharedGen()++;
	if ( glClean && V.fbo )
		g.deleteFramebuffers( 1, &V.fbo );
	V.fbo = 0;
	V.native = false;
	V.w = V.h = V.samples = 0;
	V.cur = -1;
	V.lastSlot = -1;
	V.mb = 0.0;
	V.glCtx = nullptr;
}

// the ring of views at w x h x samples (the back buffer's shape), each slot's FBO completeness asked once here
bool makeView( int w, int h, int samples, std::string & why )
{
	Vk & v = vk();
	Gl & g = gl();
	View & V = view();
	const double t0 = nowMs();
	drain();
	v.vkDeviceWaitIdle( v.dev );
	dropView( !V.native && V.glCtx == g.ctx );
	if ( samples > 1 && !g.texStorageMem2DMultisample ) {
		why = "no glTexStorageMem2DMultisampleEXT";
		return false;
	}
	V.native = false;
	V.glCtx = g.ctx;
	for ( ViewSlot & s : V.slot ) {
		if ( !makeShared( s.color, s.colorMem, s.colorTex, s.colorObj, VK_FORMAT_R8G8B8A8_UNORM, kRgba8, samples, w, h, false, V.mb, why )
			|| !makeShared( s.ds, s.dsMem, s.dsTex, s.dsObj, VK_FORMAT_D24_UNORM_S8_UINT, kDepth24Stencil8, samples, w, h, true, V.mb, why ) ) {
			dropView( true );
			return false;
		}
		s.colorView = imageView( s.color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		s.dsView = imageView( s.ds, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
		s.depthView = imageView( s.ds, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT );
		if ( !s.colorView || !s.dsView || !s.depthView ) {
			why = "vkCreateImageView (view slot) failed";
			dropView( true );
			return false;
		}
	}
	GLint rd = 0, dr = 0;
	g.getIntegerv( kReadFbBinding, &rd );
	g.getIntegerv( kDrawFbBinding, &dr );
	g.genFramebuffers( 1, &V.fbo );
	g.bindFramebuffer( kFramebuffer, V.fbo );
	const GLenum target = samples > 1 ? kTexture2DMs : kTexture2D;
	GLenum st = kFbComplete;
	for ( ViewSlot & s : V.slot ) {
		g.framebufferTexture2D( kFramebuffer, kColorAttach0, target, s.colorTex, 0 );
		g.framebufferTexture2D( kFramebuffer, kDepthStencilAttach, target, s.dsTex, 0 );
		const GLenum one = g.checkFramebufferStatus( kFramebuffer );
		if ( one != kFbComplete )
			st = one;
	}
	g.bindFramebuffer( kReadFb, GLuint( rd ) );
	g.bindFramebuffer( kDrawFb, GLuint( dr ) );
	const GLenum err = g.getError();
	if ( st != kFbComplete || err != 0 ) {
		why = "the view's framebuffer is not complete (status " + std::to_string( st ) + ", GL error " + std::to_string( err ) + ")";
		dropView( true );
		return false;
	}
	V.w = w;
	V.h = h;
	V.samples = samples;
	// Wave 150B: register view slots as borrowed entries in shareds() so objBlFrameRead() accepts viewFbo() in Single-NIF mode
	for ( ViewSlot & s : V.slot ) {
		Shared sc;
		sc.borrowed = true;
		sc.img = s.color;
		sc.view = s.colorView;
		sc.attView = VK_NULL_HANDLE;
		sc.tex = s.colorTex;
		sc.glCtx = V.glCtx;
		sc.w = w;
		sc.h = h;
		sc.samples = samples;
		sc.glFmt = kRgba8;
		sc.fmt = VK_FORMAT_R8G8B8A8_UNORM;
		shareds()[reinterpret_cast<std::uintptr_t>( &s.color )] = sc;

		Shared sd;
		sd.borrowed = true;
		sd.img = s.ds;
		sd.view = s.depthView;
		sd.attView = s.dsView;
		sd.tex = s.dsTex;
		sd.glCtx = V.glCtx;
		sd.w = w;
		sd.h = h;
		sd.samples = samples;
		sd.glFmt = kDepth24Stencil8;
		sd.fmt = VK_FORMAT_D24_UNORM_S8_UINT;
		shareds()[reinterpret_cast<std::uintptr_t>( &s.ds )] = sd;
	}
	sharedGen()++;
	V.makeMs = nowMs() - t0;
	V.gen++;
	return true;
}

// Wave 150D.1: Vulkan format helpers & one-shot native submit helper
bool vkFormatHasStencil( VkFormat fmt )
{
	return fmt == VK_FORMAT_D24_UNORM_S8_UINT || fmt == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

std::size_t vkBytesPerTexel( VkFormat fmt )
{
	switch ( fmt ) {
	case VK_FORMAT_R8_UNORM:
	case VK_FORMAT_R8_UINT: return 1;
	case VK_FORMAT_R8G8_UNORM:
	case VK_FORMAT_D16_UNORM: return 2;
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_R16G16_SFLOAT:
	case VK_FORMAT_R16G16_UNORM:
	case VK_FORMAT_R32_SFLOAT:
	case VK_FORMAT_R32_UINT:
	case VK_FORMAT_R32_SINT:
	case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
	case VK_FORMAT_D32_SFLOAT:
	case VK_FORMAT_X8_D24_UNORM_PACK32:
	case VK_FORMAT_D24_UNORM_S8_UINT: return 4;
	case VK_FORMAT_R16G16B16A16_SFLOAT:
	case VK_FORMAT_R16G16B16A16_UINT:
	case VK_FORMAT_R32G32_SFLOAT:
	case VK_FORMAT_R32G32_UINT:
	case VK_FORMAT_D32_SFLOAT_S8_UINT: return 8;
	case VK_FORMAT_R32G32B32A32_SFLOAT:
	case VK_FORMAT_R32G32B32A32_UINT:
	case VK_FORMAT_R32G32B32A32_SINT: return 16;
	default: return 0;
	}
}

template <class Fn>
bool nativeOneShot( Fn && record, std::string & why )
{
	Vk & v = vk();
	if ( !v.ok ) {
		why = "the present device is not ready";
		return false;
	}
	drain();
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) != VK_SUCCESS || v.vkCreateFence( v.dev, &fi, nullptr, &fence ) != VK_SUCCESS ) {
		if ( fence )
			v.vkDestroyFence( v.dev, fence, nullptr );
		if ( cmd )
			v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
		why = "command buffer / fence (native one-shot) failed";
		return false;
	}
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( cmd, &bi );
	const bool recOk = record( cmd );
	const bool endOk = recOk && ( v.vkEndCommandBuffer( cmd ) == VK_SUCCESS );
	const bool ok = endOk && oneShot( cmd, fence );
	v.vkDestroyFence( v.dev, fence, nullptr );
	v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( !ok && why.empty() )
		why = "native one-shot submit failed";
	return ok;
}

// Wave 278D: ring-buffered async submit for per-frame native clears/copies/resolves/mipgen.
// Eliminates synchronous vkWaitForFences GPU pipeline drains and per-call cmd/fence alloc/free.
struct NativeRing
{
	static constexpr int kSlots = 16;
	struct Deferred
	{
		VkFramebuffer fb = VK_NULL_HANDLE;
		VkRenderPass rp = VK_NULL_HANDLE;
		VkImageView iv = VK_NULL_HANDLE;
		VkImage img = VK_NULL_HANDLE;
		VkDeviceMemory mem = VK_NULL_HANDLE;
		VkBuffer buf = VK_NULL_HANDLE;
	};
	VkCommandBuffer cmd[kSlots] = {};
	VkFence fence[kSlots] = {};
	bool pending[kSlots] = {};
	Deferred defer[kSlots] = {};
	int slot = 0;
	bool made = false;
};

NativeRing & nativeRing()
{
	static NativeRing r;
	return r;
}

void nativeRingFreeDeferred( NativeRing::Deferred & d )
{
	Vk & v = vk();
	if ( !v.dev ) {
		d = {};
		return;
	}
	if ( d.fb ) v.vkDestroyFramebuffer( v.dev, d.fb, nullptr );
	if ( d.rp ) v.vkDestroyRenderPass( v.dev, d.rp, nullptr );
	if ( d.iv ) v.vkDestroyImageView( v.dev, d.iv, nullptr );
	if ( d.img ) v.vkDestroyImage( v.dev, d.img, nullptr );
	if ( d.buf ) v.vkDestroyBuffer( v.dev, d.buf, nullptr );
	if ( d.mem ) v.vkFreeMemory( v.dev, d.mem, nullptr );
	d = {};
}

void nativeRingDrop()
{
	Vk & v = vk();
	NativeRing & R = nativeRing();
	if ( !R.made )
		return;
	drain();
	if ( v.dev )
		v.vkDeviceWaitIdle( v.dev );
	for ( int i = 0; i < NativeRing::kSlots; i++ ) {
		nativeRingFreeDeferred( R.defer[i] );
		if ( R.fence[i] && v.dev )
			v.vkDestroyFence( v.dev, R.fence[i], nullptr );
		R.fence[i] = VK_NULL_HANDLE;
		R.pending[i] = false;
	}
	if ( R.cmd[0] && v.dev && v.pool )
		v.vkFreeCommandBuffers( v.dev, v.pool, NativeRing::kSlots, R.cmd );
	for ( int i = 0; i < NativeRing::kSlots; i++ )
		R.cmd[i] = VK_NULL_HANDLE;
	R.slot = 0;
	R.made = false;
}

template <class Fn>
bool nativeAsync( Fn && record, std::string & why, NativeRing::Deferred defer = {} )
{
	Vk & v = vk();
	if ( !v.ok ) {
		nativeRingFreeDeferred( defer );
		why = "the present device is not ready";
		return false;
	}
	drain();
	NativeRing & R = nativeRing();
	if ( !R.made ) {
		VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
		cai.commandPool = v.pool;
		cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cai.commandBufferCount = NativeRing::kSlots;
		if ( v.vkAllocateCommandBuffers( v.dev, &cai, R.cmd ) != VK_SUCCESS ) {
			nativeRingFreeDeferred( defer );
			why = "command buffer ring (native async) failed";
			return false;
		}
		VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		for ( int i = 0; i < NativeRing::kSlots; i++ ) {
			if ( v.vkCreateFence( v.dev, &fi, nullptr, &R.fence[i] ) != VK_SUCCESS ) {
				R.made = true;
				nativeRingDrop();
				nativeRingFreeDeferred( defer );
				why = "fence ring (native async) failed";
				return false;
			}
			R.pending[i] = false;
			R.defer[i] = {};
		}
		R.slot = 0;
		R.made = true;
	}
	const int s = R.slot;
	R.slot = ( R.slot + 1 ) % NativeRing::kSlots;
	if ( R.pending[s] ) {
		VkResult wr = v.vkWaitForFences( v.dev, 1, &R.fence[s], VK_TRUE, 1000000000ull );
		if ( wr != VK_SUCCESS )
			v.vkDeviceWaitIdle( v.dev );
		v.vkResetFences( v.dev, 1, &R.fence[s] );
		R.pending[s] = false;
		nativeRingFreeDeferred( R.defer[s] );
	}
	VkCommandBuffer cmd = R.cmd[s];
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( cmd, &bi ) != VK_SUCCESS ) {
		nativeRingFreeDeferred( defer );
		why = "vkBeginCommandBuffer (native async) failed";
		return false;
	}
	const bool recOk = record( cmd );
	const bool endOk = recOk && ( v.vkEndCommandBuffer( cmd ) == VK_SUCCESS );
	if ( !endOk ) {
		nativeRingFreeDeferred( defer );
		if ( why.empty() )
			why = "native async record failed";
		return false;
	}
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, R.fence[s] ) != VK_SUCCESS ) {
		nativeRingFreeDeferred( defer );
		why = "vkQueueSubmit (native async) failed";
		return false;
	}
	R.pending[s] = true;
	R.defer[s] = defer;
	return true;
}

// Wave 150D.1: generalized pure-Vulkan device-local image (2D, 3D+2D_ARRAY_COMPATIBLE, 2D_ARRAY, CUBE, CUBE_ARRAY; GENERAL layout)
bool makeImageNativeEx( VkImage & img, VkDeviceMemory & mem, VkFormat fmt, int samples, int w, int h, int d, int layers, int levels,
	VkImageType imgType, bool depth, bool cube, bool * slicesOut, double & mb, std::string & why )
{
	Vk & v = vk();
	if ( slicesOut )
		*slicesOut = false;
	VkFormatProperties fp {};
	v.vkGetPhysicalDeviceFormatProperties( v.phys, fmt, &fp );
	const bool srgbFmt = fmt == VK_FORMAT_R8G8B8A8_SRGB || fmt == VK_FORMAT_B8G8R8A8_SRGB;
	VkImageCreateFlags flags = ( cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0 ) | ( srgbFmt ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0 );
	VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	if ( depth ) {
		usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	} else {
		const bool wantColorAtt = ( fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ) != 0;
		const bool wantStorage = samples == 1 && ( fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT ) != 0;
		if ( imgType == VK_IMAGE_TYPE_3D ) {
			VkImageFormatProperties ip {};
			const VkImageUsageFlags testU = usage | ( wantColorAtt ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0 )
				| ( wantStorage ? VK_IMAGE_USAGE_STORAGE_BIT : 0 );
			if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, fmt, imgType, VK_IMAGE_TILING_OPTIMAL, testU,
					flags | VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT, &ip ) == VK_SUCCESS ) {
				flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
				usage = testU;
			} else if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, fmt, imgType, VK_IMAGE_TILING_OPTIMAL,
					usage | ( wantColorAtt ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0 ), flags | VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT, &ip ) == VK_SUCCESS ) {
				flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
				if ( wantColorAtt )
					usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			} else {
				if ( wantStorage )
					usage |= VK_IMAGE_USAGE_STORAGE_BIT;
			}
		} else {
			if ( wantColorAtt )
				usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			if ( wantStorage ) {
				VkImageFormatProperties ip {};
				if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, fmt, imgType, VK_IMAGE_TILING_OPTIMAL,
						usage | VK_IMAGE_USAGE_STORAGE_BIT, flags, &ip ) == VK_SUCCESS )
					usage |= VK_IMAGE_USAGE_STORAGE_BIT;
			}
		}
	}
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.flags = flags;
	ci.imageType = imgType;
	ci.format = fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), std::uint32_t( imgType == VK_IMAGE_TYPE_3D ? d : 1 ) };
	ci.mipLevels = std::uint32_t( std::max( levels, 1 ) );
	ci.arrayLayers = std::uint32_t( std::max( layers, 1 ) );
	ci.samples = VkSampleCountFlagBits( std::max( samples, 1 ) );
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = usage;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &img ) != VK_SUCCESS ) {
		why = "vkCreateImage (native image) failed";
		return false;
	}
	VkMemoryRequirements r {};
	v.vkGetImageMemoryRequirements( v.dev, img, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, img, mem, 0 ) != VK_SUCCESS ) {
		why = "device memory (native image) failed";
		return false;
	}
	mb += double( r.size ) / ( 1024.0 * 1024.0 );
	const VkImageAspectFlags aspect = depth
		? ( vkFormatHasStencil( fmt ) ? VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) : VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT ) )
		: VkImageAspectFlags( VK_IMAGE_ASPECT_COLOR_BIT );
	const bool ok = nativeOneShot( [&]( VkCommandBuffer cmd ) {
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = img;
		b.subresourceRange = { aspect, 0, ci.mipLevels, 0, ci.arrayLayers };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		return true;
	}, why );
	if ( !ok ) {
		why = "initial layout transition (native image) failed";
		return false;
	}
	if ( slicesOut )
		*slicesOut = ( flags & VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT ) != 0;
	return true;
}

// Wave 150C: pure-Vulkan device-local 2D image wrapper (GENERAL layout, zero Win32 export / GL_EXT_memory_object)
bool makeImageNative( VkImage & img, VkDeviceMemory & mem, VkFormat fmt, int samples, int w, int h, bool depth,
	double & mb, std::string & why )
{
	return makeImageNativeEx( img, mem, fmt, samples, w, h, 1, 1, 1, VK_IMAGE_TYPE_2D, depth, false, nullptr, mb, why );
}

// Wave 150C: pure-Vulkan zero-GL ring of views (device-local RGBA8 + D24S8 + image views, zero GL interop)
bool makeViewNative( int w, int h, int samples, std::string & why )
{
	Vk & v = vk();
	View & V = view();
	const double t0 = nowMs();
	drain();
	v.vkDeviceWaitIdle( v.dev );
	dropView( !V.native && gl().ok && V.glCtx == gl().ctx );
	V.native = true;
	V.glCtx = nullptr;
	V.fbo = 0;
	for ( ViewSlot & s : V.slot ) {
		if ( !makeImageNative( s.color, s.colorMem, VK_FORMAT_R8G8B8A8_UNORM, samples, w, h, false, V.mb, why )
			|| !makeImageNative( s.ds, s.dsMem, v.nativeDsFmt, samples, w, h, true, V.mb, why ) ) {
			dropView( false );
			return false;
		}
		s.colorView = imageView( s.color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		s.dsView = imageView( s.ds, VK_IMAGE_VIEW_TYPE_2D, v.nativeDsFmt, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
		s.depthView = imageView( s.ds, VK_IMAGE_VIEW_TYPE_2D, v.nativeDsFmt, VK_IMAGE_ASPECT_DEPTH_BIT );
		if ( !s.colorView || !s.dsView || !s.depthView ) {
			why = "vkCreateImageView (native view slot) failed";
			dropView( false );
			return false;
		}
	}
	V.w = w;
	V.h = h;
	V.samples = samples;
	for ( ViewSlot & s : V.slot ) {
		Shared sc;
		sc.borrowed = true;
		sc.img = s.color;
		sc.view = s.colorView;
		sc.attView = VK_NULL_HANDLE;
		sc.tex = 0;
		sc.glCtx = nullptr;
		sc.w = w;
		sc.h = h;
		sc.samples = samples;
		sc.glFmt = kRgba8;
		sc.fmt = VK_FORMAT_R8G8B8A8_UNORM;
		shareds()[reinterpret_cast<std::uintptr_t>( &s.color )] = sc;

		Shared sd;
		sd.borrowed = true;
		sd.img = s.ds;
		sd.view = s.depthView;
		sd.attView = s.dsView;
		sd.tex = 0;
		sd.glCtx = nullptr;
		sd.w = w;
		sd.h = h;
		sd.samples = samples;
		sd.glFmt = ( v.nativeDsFmt == VK_FORMAT_D32_SFLOAT_S8_UINT ) ? kDepth32fS8 : kDepth24Stencil8;
		sd.fmt = v.nativeDsFmt;
		shareds()[reinterpret_cast<std::uintptr_t>( &s.ds )] = sd;
	}
	sharedGen()++;
	V.makeMs = nowMs() - t0;
	V.gen++;
	return true;
}

/* Round 11, stage 1: the cell tone map (cell_hdr.frag modes 0, 2, 1) as a render pass of the present device into the
 * view slot GL draws this frame. GL draws the linear frame into images made here (toneFrame: RGBA16F + D24S8 at the
 * view's samples). The crossing: GL signals A (the frame, the view slot, the measure), the worker's submit waits A and
 * signals B, GL waits B before its next pass on the view; the drawing thread waits the worker's submit first (GL may
 * wait a binary semaphore only after its signal is submitted). The LUT goes up from the CPU bytes GL uploads (16^3,
 * 16 KB), not through a GL import; the fog bloom's R8 is read where fogBloomRun drew it (lane VKFAR2). Lane VKBLOOM1: the Fusion Shaders bloom (its chain as
 * compute dispatches, then mode 3 over the backdrop) and the exposure measure run in the same command buffer. */
// lane VKBLOOM1: one image of the bloom chain (device-local, or shared when GL reads it: the combine, the measure)
struct BloomImg
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkImageView layer[8] = {};  // the ring's layers, each a 2D storage view
	GLuint tex = 0, obj = 0;
	int w = 0, h = 0, layers = 1, samples = 1, levels = 1;
};
struct ToneBloomState
{
	bool made = false, broken = false;
	std::string brokenWhy;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline pipe[7] = {};  // down, hold, up, src, comb, measure_q (vkframe.cpp's order), back (the backdrop's resolve)
	// per chain shape (W x H, the mips' dims); the frame's views are in the sets: made again with the frame
	int W = 0, H = 0, mips = 0, dims[WwVkPresent::kToneBloomMips][2] = {};
	BloomImg src, ring, comb, mip[WwVkPresent::kToneBloomMips], up[WwVkPresent::kToneBloomMips];
	BloomImg lod;  // lane VKFAR2: the top's mips (ToneBloom::lod), made at the first lod frame of this shape
	VkDescriptorPool pool = VK_NULL_HANDLE;
	VkDescriptorSet down[WwVkPresent::kToneBloomMips] = {}, downRing[8] = {}, hold = VK_NULL_HANDLE,
		upSet[WwVkPresent::kToneBloomMips] = {}, srcSet = VK_NULL_HANDLE, combSet = VK_NULL_HANDLE;
	VkImage setFrame = VK_NULL_HANDLE;  // the frame image the sets hold
	bool fresh = false;   // made this run: the layouts change in the pass, the hold starts again
	double mb = 0.0;
	// the measure's quarter target (shared: GL blurs it) and its host read buffer
	BloomImg meas;
	BloomImg measFill;  // 1 x 1, 2 layers: the measure set's unused bindings (the measure runs without the chain)
	VkDescriptorPool measPool = VK_NULL_HANDLE;
	VkDescriptorSet measSet = VK_NULL_HANDLE;
	VkBuffer read = VK_NULL_HANDLE;
	VkDeviceMemory readMem = VK_NULL_HANDLE;
	float * readPtr = nullptr;
	bool measFresh = false;
	double measMb = 0.0;
	/* the backdrop mode 3 reads: the view slot copied (backMs: RGBA8, its samples), resolved by bloom_back.hlsl into back
	 * (RGBA16F, as GL's blit resolve keeps the mean); backFill: its set's unused bindings */
	BloomImg back, backMs, backFill;
	VkDescriptorPool backPool = VK_NULL_HANDLE;
	VkDescriptorSet backSet = VK_NULL_HANDLE;
	double backMb = 0.0;
	// this frame's draw (the drawing thread writes it before the hand, the worker reads it)
	bool on = false, backdrop = false;
	int measQw = 0, measQh = 0;
	WwVkPresent::ToneBloom job;
	std::uint64_t runs = 0, records = 0, measRecord = 0;
	bool measRan = false, measHave = false, measDone = false;
	int measW = 0, measH = 0;
};
/* the deferred crossing's GL names: the frame, its depth, the view slot, the measure, the fog bloom and the measure's
 * quarter (7), lane VKFAR2 P9's flare depth twin and up to kFlareTexMax sprite twins (vkflare.inc), P7's velocity and mask
 * twins (vkpost7.inc) */
constexpr int kFlareTexMax = 16;
constexpr int kToneDefMax = 10 + kFlareTexMax;
struct Tone
{
	void * glCtx = nullptr;
	bool native = false;  // Wave 150D.1: pure-Vulkan device-local HDR tone frame (zero GL interop)
	int w = 0, h = 0, samples = 0;
	VkImage color = VK_NULL_HANDLE, ds = VK_NULL_HANDLE;
	VkDeviceMemory colorMem = VK_NULL_HANDLE, dsMem = VK_NULL_HANDLE;
	GLuint colorTex = 0, dsTex = 0, colorObj = 0, dsObj = 0;
	VkImageView colorView = VK_NULL_HANDLE, stencilView = VK_NULL_HANDLE;
	VkImageView dsView = VK_NULL_HANDLE;  // lane VKAIR1: depth + stencil, the air pass's stencil attachment
	VkImageView depthView = VK_NULL_HANDLE;  // lane VKFAR2: the depth alone, sampled (the fog bloom's per-sample depth)
	double frameMb = 0.0;
	// the measure's bloom, copied by GL into an image of this device (RGBA32F, 1 sample) when it changes
	int mw = 0, mh = 0;
	VkImage measure = VK_NULL_HANDLE;
	VkDeviceMemory measureMem = VK_NULL_HANDLE;
	GLuint measureTex = 0, measureObj = 0, copyFb[2] = {};
	GLuint measureSrc = 0;  // GL's bloom texture attached to copyFb[0] (its completeness asked once per name)
	VkImageView measureView = VK_NULL_HANDLE;
	double measureMb = 0.0;
	std::uint64_t measureGen = 0;
	bool measureHave = false;
	// made once on the device
	bool made = false, broken = false;
	std::string brokenWhy;
	VkSampler sampler = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE, ps = VK_NULL_HANDLE;
	VkImage dummy = VK_NULL_HANDLE, lut = VK_NULL_HANDLE;
	VkDeviceMemory dummyMem = VK_NULL_HANDLE, lutMem = VK_NULL_HANDLE, stagingMem = VK_NULL_HANDLE;
	VkImageView dummyView = VK_NULL_HANDLE, lutView = VK_NULL_HANDLE;
	VkBuffer staging = VK_NULL_HANDLE;
	std::uint8_t * stagingPtr = nullptr;
	double fixedMb = 0.0;
	std::uint64_t lutGen = 0;
	bool lutCopy = false;  // the worker copies the staging buffer into the LUT before the pass
	bool lutHave = false;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;  // the GL context the two semaphores were imported into
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	static constexpr int kToneRing = 3;
	VkCommandBuffer cmdRing[kToneRing] = {};
	VkFence fenceRing[kToneRing] = {};
	VkDescriptorSet setRing[kToneRing] = {};
	bool pendingRing[kToneRing] = {};
	bool descDirtyRing[kToneRing] = { true, true, true };
	bool boundMeasureRing[kToneRing] = {};
	VkImageView boundMeasViewRing[kToneRing] = {};
	VkImageView boundCombRing[kToneRing] = {}, boundBackRing[kToneRing] = {}, boundFogRing[kToneRing] = {};
	std::uint64_t boundFogGenRing[kToneRing] = {};
	int ringIdx = 0;
	int measRingIdx = 0;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;  // mirrors pendingRing[ringIdx] for legacy checks
	std::uint64_t handed = 0;
	VkPipelineCache cache = VK_NULL_HANDLE;
	std::string cachePath;
	// per sample count
	int pipeSamples = 0;
	VkRenderPass pass = VK_NULL_HANDLE;
	// 0: no depth test; 1: GREATER (an opaque draw's depth); 2: LEQUAL + premultiplied blend; lane VKBLOOM1, mode 3's
	// glow added (ONE, ONE): 3 no depth test, 4 LEQUAL
	VkPipeline pipe[5] = {};
	int pipelines = 0;
	double buildMs = 0.0;
	// per view slot (made again with the view ring)
	VkImageView vColor[kViewSlots] = {}, vDs[kViewSlots] = {};
	VkFramebuffer fb[kViewSlots] = {};
	std::uint64_t fbGen = 0;
	bool descDirty = true;
	// this frame's draw: written by the drawing thread before the hand, read by the worker
	int slot = -1;
	int vp[4] = {};
	bool splitSky = false, sorted = true;
	WwVkPresent::ToneJob job;
	WwVkPresent::ToneStat st;  // since the last take
	/* lane VKPOST2: the merged crossing. A deferred pass is recorded state only: GL's signal goes with the TAA's (one
	 * crossing), or toneFlush sends it alone when a GL pass needs the view first. mergeHint: the last TAA ran on Vulkan
	 * right after a tone pass; backoff: frames without deferring after a flush; red WW_VKVIEW_MERGE_RED=1 never defers */
	bool deferred = false, ranSinceTaa = false, mergeHint = false, mergeRed = false, subOk = false;
	int backoff = 0;
	GLuint defTex[kToneDefMax] = {};  // lane VKBLOOM1: + the combine and the measure's quarter target; VKFAR2 P9: + the flares'
	GLuint defN = 0;
	ToneBloomState bloom;  // lane VKBLOOM1
};

Tone & tone()
{
	static Tone t;
	return t;
}

VkImageView imageView( VkImage img, VkImageViewType type, VkFormat fmt, VkImageAspectFlags aspect, std::uint32_t levels,
	std::uint32_t layers )
{
	Vk & v = vk();
	VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = img;
	ci.viewType = type;
	ci.format = fmt;
	ci.subresourceRange = { aspect, 0, levels, 0, layers };
	VkImageView out = VK_NULL_HANDLE;
	if ( v.vkCreateImageView( v.dev, &ci, nullptr, &out ) != VK_SUCCESS )
		return VK_NULL_HANDLE;
	return out;
}

// an image only this device reads (the LUT, the dummy), device-local
bool makeLocal( VkImage & img, VkDeviceMemory & mem, VkImageType type, VkFormat fmt, int w, int h, int d, double & mb )
{
	Vk & v = vk();
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = type;
	ci.format = fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), std::uint32_t( d ) };
	ci.mipLevels = 1;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &img ) != VK_SUCCESS )
		return false;
	VkMemoryRequirements r;
	v.vkGetImageMemoryRequirements( v.dev, img, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, img, mem, 0 ) != VK_SUCCESS )
		return false;
	mb += double( r.size ) / 1048576.0;
	return true;
}

void toneFbsDrop()
{
	Vk & v = vk();
	Tone & T = tone();
	for ( int k = 0; k < kViewSlots; k++ ) {
		if ( T.fb[k] )
			v.vkDestroyFramebuffer( v.dev, T.fb[k], nullptr );
		for ( VkImageView * iv : { &T.vColor[k], &T.vDs[k] } )
			if ( *iv )
				v.vkDestroyImageView( v.dev, *iv, nullptr );
		T.fb[k] = VK_NULL_HANDLE;
		T.vColor[k] = T.vDs[k] = VK_NULL_HANDLE;
	}
	T.fbGen = 0;
}

void tonePipesDrop()
{
	Vk & v = vk();
	Tone & T = tone();
	toneFbsDrop();
	for ( VkPipeline & p : T.pipe ) {
		if ( p )
			v.vkDestroyPipeline( v.dev, p, nullptr );
		p = VK_NULL_HANDLE;
	}
	if ( T.pass )
		v.vkDestroyRenderPass( v.dev, T.pass, nullptr );
	T.pass = VK_NULL_HANDLE;
	T.pipeSamples = 0;
	T.pipelines = 0;
}

// the measure's copy goes (GL alive: its texture, memory object and copy FBOs too); the caller waited the device
void toneMeasureDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Tone & T = tone();
	if ( glAlive ) {
		if ( T.measureTex )
			g.deleteTextures( 1, &T.measureTex );
		if ( T.measureObj )
			g.deleteMemoryObjects( 1, &T.measureObj );
		if ( T.copyFb[0] )
			g.deleteFramebuffers( 2, T.copyFb );
	}
	if ( T.measureView )
		v.vkDestroyImageView( v.dev, T.measureView, nullptr );
	if ( T.measure )
		v.vkDestroyImage( v.dev, T.measure, nullptr );
	if ( T.measureMem )
		v.vkFreeMemory( v.dev, T.measureMem, nullptr );
	T.measureTex = T.measureObj = T.copyFb[0] = T.copyFb[1] = T.measureSrc = 0;
	T.measureView = VK_NULL_HANDLE;
	T.measure = VK_NULL_HANDLE;
	T.measureMem = VK_NULL_HANDLE;
	T.mw = T.mh = 0;
	T.measureMb = 0.0;
	T.measureHave = false;
	T.descDirty = true;
}

void toneCacheSave();

// lane VKBLOOM1: one bloom image goes (GL alive: its texture and memory object too); the caller waited the device
void bloomImgDrop( BloomImg & I, bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	if ( glAlive ) {
		if ( I.tex )
			g.deleteTextures( 1, &I.tex );
		if ( I.obj )
			g.deleteMemoryObjects( 1, &I.obj );
	}
	for ( VkImageView & iv : I.layer )
		if ( iv )
			v.vkDestroyImageView( v.dev, iv, nullptr );
	if ( I.view )
		v.vkDestroyImageView( v.dev, I.view, nullptr );
	if ( I.img )
		v.vkDestroyImage( v.dev, I.img, nullptr );
	if ( I.mem )
		v.vkFreeMemory( v.dev, I.mem, nullptr );
	I = BloomImg();
}

VkImageView layerView( VkImage img, VkImageViewType type, VkFormat fmt, int base, int count )
{
	Vk & v = vk();
	VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = img;
	ci.viewType = type;
	ci.format = fmt;
	ci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, std::uint32_t( base ), std::uint32_t( count ) };
	VkImageView out = VK_NULL_HANDLE;
	if ( v.vkCreateImageView( v.dev, &ci, nullptr, &out ) != VK_SUCCESS )
		return VK_NULL_HANDLE;
	return out;
}

/* lane VKBLOOM1: a chain image only this device reads (device-local; layers > 1: the ring, a 2D array view and a 2D view
 * per layer), left UNDEFINED (bloomGeneral lays it out) */
bool bloomLocal( BloomImg & I, VkFormat fmt, VkImageUsageFlags usage, int w, int h, int layers, double & mb, int samples = 1,
	int levels = 1 )
{
	Vk & v = vk();
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	ci.mipLevels = std::uint32_t( levels );
	ci.arrayLayers = std::uint32_t( layers );
	ci.samples = VkSampleCountFlagBits( samples );
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = usage;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &I.img ) != VK_SUCCESS )
		return false;
	VkMemoryRequirements r;
	v.vkGetImageMemoryRequirements( v.dev, I.img, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &I.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, I.img, I.mem, 0 ) != VK_SUCCESS )
		return false;
	mb += double( r.size ) / 1048576.0;
	I.w = w;
	I.h = h;
	I.layers = layers;
	I.samples = samples;
	I.levels = levels;
	I.view = levels > 1 ? imageView( I.img, VK_IMAGE_VIEW_TYPE_2D, fmt, VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( levels ) )
		: layerView( I.img, layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, fmt, 0, layers );
	if ( !I.view )
		return false;
	for ( int l = 0; layers > 1 && l < layers && l < 8; l++ )
		if ( !( I.layer[l] = layerView( I.img, VK_IMAGE_VIEW_TYPE_2D, fmt, l, 1 ) ) )
			return false;
	return true;
}

// lane VKBLOOM1: the device-local chain images UNDEFINED -> GENERAL once (a submit of its own, waited: once per shape)
bool bloomGeneral( const std::vector<const BloomImg *> & imgs )
{
	Vk & v = vk();
	std::vector<VkImageMemoryBarrier> bars;
	for ( const BloomImg * I : imgs ) {
		if ( !I->img )
			continue;
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = I->img;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, std::uint32_t( I->levels ), 0, std::uint32_t( I->layers ) };
		bars.push_back( b );
	}
	if ( bars.empty() )
		return true;
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	bool laid = false;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
			std::uint32_t( bars.size() ), bars.data() );
		v.vkEndCommandBuffer( cmd );
		laid = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	return laid;
}

// lane VKBLOOM1: the chain (and its sets), the measure's target and read buffer, the backdrop go; the caller waited the device
void toneBloomFree( bool glAlive )
{
	Vk & v = vk();
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	bloomImgDrop( B.src, glAlive );
	bloomImgDrop( B.ring, glAlive );
	bloomImgDrop( B.comb, glAlive );
	bloomImgDrop( B.lod, glAlive );
	for ( int i = 0; i < WwVkPresent::kToneBloomMips; i++ ) {
		bloomImgDrop( B.mip[i], glAlive );
		bloomImgDrop( B.up[i], glAlive );
	}
	if ( B.pool )
		v.vkDestroyDescriptorPool( v.dev, B.pool, nullptr );
	B.pool = VK_NULL_HANDLE;
	B.W = B.H = B.mips = 0;
	B.setFrame = VK_NULL_HANDLE;
	B.mb = 0.0;
	bloomImgDrop( B.meas, glAlive );
	bloomImgDrop( B.measFill, glAlive );
	if ( B.measPool )
		v.vkDestroyDescriptorPool( v.dev, B.measPool, nullptr );
	B.measPool = VK_NULL_HANDLE;
	B.measSet = VK_NULL_HANDLE;
	if ( B.read ) {
		v.vkUnmapMemory( v.dev, B.readMem );
		v.vkDestroyBuffer( v.dev, B.read, nullptr );
	}
	if ( B.readMem )
		v.vkFreeMemory( v.dev, B.readMem, nullptr );
	B.read = VK_NULL_HANDLE;
	B.readMem = VK_NULL_HANDLE;
	B.readPtr = nullptr;
	B.measW = B.measH = 0;
	B.measHave = B.measRan = false;
	B.measMb = 0.0;
	bloomImgDrop( B.back, glAlive );
	bloomImgDrop( B.backMs, glAlive );
	bloomImgDrop( B.backFill, glAlive );
	if ( B.backPool )
		v.vkDestroyDescriptorPool( v.dev, B.backPool, nullptr );
	B.backPool = VK_NULL_HANDLE;
	B.backSet = VK_NULL_HANDLE;
	B.backMb = 0.0;
	B.on = B.backdrop = false;
	B.measQw = B.measQh = 0;
	T.descDirty = true;
}

// lane VKBLOOM1: the set layout (BloomBindingsVk.hlsli, 8 bindings), the pipeline layout and the six compute pipelines, once
bool toneBloomStatic( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	if ( B.made )
		return true;
	if ( !v.vkCmdDispatch || !v.vkCreateComputePipelines ) {
		why = "no vkCmdDispatch / vkCreateComputePipelines";
		return false;
	}
	const VkDescriptorType t[8] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
		VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
		VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
	VkDescriptorSetLayoutBinding b[8] = {};
	for ( std::uint32_t k = 0; k < 8; k++ )
		b[k] = VkDescriptorSetLayoutBinding { k, t[k], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = 8;
	lci.pBindings = b;
	VkPushConstantRange pcr { VK_SHADER_STAGE_COMPUTE_BIT, 0, 48 };  // vkframe.cpp's Job
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &B.dsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &B.dsl ) != VK_SUCCESS
		|| v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &B.layout ) != VK_SUCCESS ) {
		why = "the bloom's set / pipeline layout failed";
		return false;
	}
	const std::uint32_t * code[7] = { vkframe_bloom_down_spv, vkframe_bloom_hold_spv, vkframe_bloom_up_spv, vkframe_bloom_src_spv,
		vkframe_bloom_comb_spv, vkframe_measure_q_spv, vkframe_bloom_back_spv };
	const size_t bytes[7] = { sizeof( vkframe_bloom_down_spv ), sizeof( vkframe_bloom_hold_spv ), sizeof( vkframe_bloom_up_spv ),
		sizeof( vkframe_bloom_src_spv ), sizeof( vkframe_bloom_comb_spv ), sizeof( vkframe_measure_q_spv ), sizeof( vkframe_bloom_back_spv ) };
	for ( int k = 0; k < 7; k++ ) {
		VkShaderModuleCreateInfo mi { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		mi.codeSize = bytes[k];
		mi.pCode = code[k];
		VkShaderModule m = VK_NULL_HANDLE;
		if ( v.vkCreateShaderModule( v.dev, &mi, nullptr, &m ) != VK_SUCCESS ) {
			why = "the bloom's shader module " + std::to_string( k ) + " failed";
			return false;
		}
		VkComputePipelineCreateInfo pc { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
		pc.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", nullptr };
		pc.layout = B.layout;
		const VkResult r = v.vkCreateComputePipelines( v.dev, T.cache, 1, &pc, nullptr, &B.pipe[k] );
		v.vkDestroyShaderModule( v.dev, m, nullptr );
		if ( r != VK_SUCCESS ) {
			why = "vkCreateComputePipelines (the bloom's kernel " + std::to_string( k ) + ") failed";
			return false;
		}
	}
	toneCacheSave();
	B.made = true;
	return true;
}

// lane VKBLOOM1: every binding of one set (0-2 sampled, 3 the sampler, 4 storage, 5-6 the frame, 7 the RGBA32F target)
void bloomWriteSet( VkDescriptorSet set, VkImageView src, VkImageView mip, VkImageView ring, VkImageView dst, VkImageView out32,
	VkImageView frame = VK_NULL_HANDLE )
{
	Vk & v = vk();
	Tone & T = tone();
	const VkImageView views[8] = { src, mip, ring, VK_NULL_HANDLE, dst, frame ? frame : T.colorView, T.stencilView, out32 };
	VkDescriptorImageInfo ii[8] = {};
	VkWriteDescriptorSet wr[8] = {};
	for ( std::uint32_t k = 0; k < 8; k++ ) {
		ii[k].imageLayout = k == 3 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
		ii[k].imageView = views[k];
		ii[k].sampler = k == 3 ? T.sampler : VK_NULL_HANDLE;
		wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		wr[k].dstSet = set;
		wr[k].dstBinding = k;
		wr[k].descriptorCount = 1;
		wr[k].descriptorType = k == 3 ? VK_DESCRIPTOR_TYPE_SAMPLER
			: ( k == 4 || k == 7 ) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		wr[k].pImageInfo = &ii[k];
	}
	v.vkUpdateDescriptorSets( v.dev, 8, wr, 0, nullptr );
}

/* lane VKBLOOM1: the chain for this shape (source, ring, mips, ups as RGBA16F on this device alone; the combine RGBA32F
 * shared, GL may read it) and its sets over the frame's views. The caller waited the last pass and drained the worker. */
bool toneBloomChain( const WwVkPresent::ToneBloom & b, std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	const int W = T.w, H = T.h, n = b.mips;
	bool same = B.pool && B.W == W && B.H == H && B.mips == n && B.setFrame == T.color;
	for ( int i = 0; same && i < n; i++ )
		same = B.dims[i][0] == b.dims[i][0] && B.dims[i][1] == b.dims[i][1];
	if ( same )
		return true;
	if ( n < 1 || n > WwVkPresent::kToneBloomMips ) {
		why = "no mip chain";
		return false;
	}
	// the measure and the backdrop stay; the chain goes
	const bool glAlive = !view().native;
	bloomImgDrop( B.src, glAlive );
	bloomImgDrop( B.ring, glAlive );
	bloomImgDrop( B.comb, glAlive );
	bloomImgDrop( B.lod, glAlive );
	for ( int i = 0; i < WwVkPresent::kToneBloomMips; i++ ) {
		bloomImgDrop( B.mip[i], glAlive );
		bloomImgDrop( B.up[i], glAlive );
	}
	if ( B.pool )
		v.vkDestroyDescriptorPool( v.dev, B.pool, nullptr );
	B.pool = VK_NULL_HANDLE;
	B.mb = 0.0;
	B.setFrame = VK_NULL_HANDLE;
	const VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT;
	const VkImageUsageFlags use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	bool ok = bloomLocal( B.src, f16, use, W, H, 1, B.mb ) && bloomLocal( B.ring, f16, use, b.dims[0][0], b.dims[0][1], 8, B.mb );
	for ( int i = 0; ok && i < n; i++ ) {
		B.dims[i][0] = b.dims[i][0];
		B.dims[i][1] = b.dims[i][1];
		ok = bloomLocal( B.mip[i], f16, use, b.dims[i][0], b.dims[i][1], 1, B.mb );
		if ( ok && i + 1 < n )
			ok = bloomLocal( B.up[i], f16, use, b.dims[i][0], b.dims[i][1], 1, B.mb );
	}
	if ( !ok ) {
		why = "the bloom chain's images failed";
		return false;
	}
	std::vector<const BloomImg *> lay { &B.src, &B.ring };
	for ( int i = 0; i < n; i++ ) {
		lay.push_back( &B.mip[i] );
		lay.push_back( &B.up[i] );
	}
	if ( !bloomGeneral( lay ) ) {
		why = "the bloom chain's first layout change failed";
		return false;
	}
	const bool madeComb = view().native
		? makeImageNative( B.comb.img, B.comb.mem, VK_FORMAT_R32G32B32A32_SFLOAT, 1, W, H, false, B.mb, why )
		: makeShared( B.comb.img, B.comb.mem, B.comb.tex, B.comb.obj, VK_FORMAT_R32G32B32A32_SFLOAT, kRgba32f, 1, W, H, false, B.mb, why );
	if ( !madeComb ) {
		why = "the bloom combine's shared target: " + why;
		return false;
	}
	B.comb.w = W;
	B.comb.h = H;
	B.comb.view = imageView( B.comb.img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	if ( !B.comb.view ) {
		why = "the bloom combine's view failed";
		return false;
	}
	const int sets = n + 8 + 1 + n + 2;
	VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, std::uint32_t( 5 * sets ) }, { VK_DESCRIPTOR_TYPE_SAMPLER,
		std::uint32_t( sets ) }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, std::uint32_t( 2 * sets ) } };
	VkDescriptorPoolCreateInfo dp { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	dp.maxSets = std::uint32_t( sets );
	dp.poolSizeCount = 3;
	dp.pPoolSizes = ps;
	std::vector<VkDescriptorSetLayout> lays( size_t( sets ), B.dsl );
	std::vector<VkDescriptorSet> all( static_cast<size_t>( sets ) );
	if ( v.vkCreateDescriptorPool( v.dev, &dp, nullptr, &B.pool ) != VK_SUCCESS ) {
		why = "the bloom's descriptor pool failed";
		return false;
	}
	VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	ai.descriptorPool = B.pool;
	ai.descriptorSetCount = std::uint32_t( sets );
	ai.pSetLayouts = lays.data();
	if ( v.vkAllocateDescriptorSets( v.dev, &ai, all.data() ) != VK_SUCCESS ) {
		why = "the bloom's descriptor sets failed";
		return false;
	}
	// vkframe.cpp makeChain's sets; every binding written (the frame's views, the combine as the RGBA32F target)
	const VkImageView src = B.src.view, ring = B.ring.view, c32 = B.comb.view;
	int k = 0;
	for ( int i = 0; i < n; i++ ) {
		B.down[i] = all[size_t( k++ )];
		bloomWriteSet( B.down[i], i == 0 ? src : B.mip[i - 1].view, src, ring, B.mip[i].view, c32 );
	}
	for ( int l = 0; l < 8; l++ ) {
		B.downRing[l] = all[size_t( k++ )];
		bloomWriteSet( B.downRing[l], src, src, ring, B.ring.layer[l], c32 );
	}
	B.hold = all[size_t( k++ )];
	bloomWriteSet( B.hold, src, src, ring, B.mip[0].view, c32 );
	for ( int level = 0; level + 1 < n; level++ ) {
		B.upSet[level] = all[size_t( k++ )];
		const VkImageView acc = level + 2 == n ? B.mip[n - 1].view : B.up[level + 1].view;
		bloomWriteSet( B.upSet[level], B.mip[level].view, acc, ring, B.up[level].view, c32 );
	}
	B.srcSet = all[size_t( k++ )];
	bloomWriteSet( B.srcSet, src, src, ring, src, c32 );
	B.combSet = all[size_t( k++ )];
	const VkImageView top = n == 1 ? B.mip[0].view : B.up[0].view;
	bloomWriteSet( B.combSet, top, top, ring, src, c32 );
	B.W = W;
	B.H = H;
	B.mips = n;
	B.setFrame = T.color;
	B.fresh = true;
	T.descDirty = true;
	std::fprintf( stderr, "vk view: bloom chain made %dx%d, %d mips (%.1f MB; the Fusion Shaders bloom in the tone pass)\n", W, H, n,
		B.mb );
	return true;
}

/* lane VKBLOOM1: the measure's quarter target (RGBA32F, shared: GL blurs it into the measure's bloom) and its host read
 * buffer; the measure set's target written again. The caller waited the last pass and drained the worker. */
bool toneBloomMeasure( int qw, int qh, std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	if ( B.meas.img && B.measW == qw && B.measH == qh && B.read && B.measSet )
		return true;
	bloomImgDrop( B.meas, !view().native );
	bloomImgDrop( B.measFill, !view().native );
	if ( B.measPool )
		v.vkDestroyDescriptorPool( v.dev, B.measPool, nullptr );
	B.measPool = VK_NULL_HANDLE;
	B.measSet = VK_NULL_HANDLE;
	if ( B.read ) {
		v.vkUnmapMemory( v.dev, B.readMem );
		v.vkDestroyBuffer( v.dev, B.read, nullptr );
	}
	if ( B.readMem )
		v.vkFreeMemory( v.dev, B.readMem, nullptr );
	B.read = VK_NULL_HANDLE;
	B.readMem = VK_NULL_HANDLE;
	B.readPtr = nullptr;
	B.measHave = false;
	B.measMb = 0.0;
	B.measW = B.measH = 0;
	const bool madeMeas = view().native
		? makeImageNative( B.meas.img, B.meas.mem, VK_FORMAT_R32G32B32A32_SFLOAT, 1, qw, qh, false, B.measMb, why )
		: makeShared( B.meas.img, B.meas.mem, B.meas.tex, B.meas.obj, VK_FORMAT_R32G32B32A32_SFLOAT, kRgba32f, 1, qw, qh, false, B.measMb, why );
	if ( !madeMeas ) {
		why = "the measure's shared target: " + why;
		bloomImgDrop( B.meas, !view().native );
		return false;
	}
	B.meas.w = qw;
	B.meas.h = qh;
	B.meas.view = imageView( B.meas.img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = VkDeviceSize( qw ) * VkDeviceSize( qh ) * 16;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bool ok = B.meas.view && v.vkCreateBuffer( v.dev, &bci, nullptr, &B.read ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, B.read, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT );
		if ( ai.memoryTypeIndex == UINT32_MAX )
			ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &B.readMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, B.read, B.readMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, B.readMem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
		B.readPtr = static_cast<float *>( p );
		B.measMb += double( br.size ) / 1048576.0;
	}
	if ( !ok || !B.readPtr ) {
		why = "the measure's view / read buffer failed";
		return false;
	}
	// its own set (measure_q.hlsl reads the frame, writes binding 7); the bindings it does not read hold a 1 x 1 fill
	ok = bloomLocal( B.measFill, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT, 1, 1, 2, B.measMb )
		&& bloomGeneral( { &B.measFill } );
	if ( ok ) {
		VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 1 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 } };
		VkDescriptorPoolCreateInfo dp { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		dp.maxSets = 1;
		dp.poolSizeCount = 3;
		dp.pPoolSizes = ps;
		ok = v.vkCreateDescriptorPool( v.dev, &dp, nullptr, &B.measPool ) == VK_SUCCESS;
		VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		ai.descriptorPool = B.measPool;
		ai.descriptorSetCount = 1;
		ai.pSetLayouts = &B.dsl;
		ok = ok && v.vkAllocateDescriptorSets( v.dev, &ai, &B.measSet ) == VK_SUCCESS;
	}
	if ( !ok ) {
		why = "the measure's descriptor set failed";
		return false;
	}
	const VkImageView fill = B.measFill.layer[0];
	bloomWriteSet( B.measSet, fill, fill, B.measFill.view, fill, B.meas.view );
	B.measW = qw;
	B.measH = qh;
	std::fprintf( stderr, "vk view: exposure measure target made %dx%d RGBA32F (read back in the tone pass's command buffer)\n", qw, qh );
	return true;
}

/* lane VKBLOOM1: the backdrop mode 3 reads (cellhdr.cpp's backdropCopy: the view resolved into RGBA16F by a blit): the
 * view slot's copy (RGBA8, its samples), the resolve's target (RGBA16F) and bloom_back.hlsl's set. The caller drained. */
bool toneBloomBack( int samples, std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	const bool glAlive = !view().native;
	bloomImgDrop( B.back, glAlive );
	bloomImgDrop( B.backMs, glAlive );
	bloomImgDrop( B.backFill, glAlive );
	if ( B.backPool )
		v.vkDestroyDescriptorPool( v.dev, B.backPool, nullptr );
	B.backPool = VK_NULL_HANDLE;
	B.backSet = VK_NULL_HANDLE;
	B.backMb = 0.0;
	const VkFormat f16 = VK_FORMAT_R16G16B16A16_SFLOAT;
	const VkImageUsageFlags use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
	bool ok = bloomLocal( B.backMs, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, T.w, T.h, 1,
				  B.backMb, samples )
		&& bloomLocal( B.back, f16, use, T.w, T.h, 1, B.backMb ) && bloomLocal( B.backFill, f16, use, 1, 1, 2, B.backMb )
		&& bloomGeneral( { &B.backMs, &B.back, &B.backFill } );
	if ( ok ) {
		VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 1 },
			{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 } };
		VkDescriptorPoolCreateInfo dp { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		dp.maxSets = 1;
		dp.poolSizeCount = 3;
		dp.pPoolSizes = ps;
		ok = v.vkCreateDescriptorPool( v.dev, &dp, nullptr, &B.backPool ) == VK_SUCCESS;
		VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		ai.descriptorPool = B.backPool;
		ai.descriptorSetCount = 1;
		ai.pSetLayouts = &B.dsl;
		ok = ok && v.vkAllocateDescriptorSets( v.dev, &ai, &B.backSet ) == VK_SUCCESS;
	}
	if ( !ok ) {
		why = "the backdrop's images / set failed";
		return false;
	}
	const VkImageView fill = B.backFill.layer[0];
	bloomWriteSet( B.backSet, fill, fill, B.backFill.view, B.back.view, fill, B.backMs.view );
	return true;
}

std::uint64_t & sharedGen();
char kToneShareColor, kToneShareDs;  // lane VKOBJ4 open item 3: the tone frame's keys among the shared targets (their addresses)

/* lane VKOBJ4 open item 3: the tone frame (where the tone and the bloom read the cell frame) joins the shared targets as
 * borrowed entries, so objBlFrameRead finds GL's draw framebuffer over it and objBlShade draws into it: one frame for GL,
 * the cell runs on Vulkan, the tone and the bloom. Off: the entries go (the images stay the tone's). */
void toneShare( bool on )
{
	Tone & T = tone();
	const std::uintptr_t keys[2] = { reinterpret_cast<std::uintptr_t>( &kToneShareColor ), reinterpret_cast<std::uintptr_t>( &kToneShareDs ) };
	bool moved = false;
	for ( std::uintptr_t k : keys )
		moved = shareds().erase( k ) > 0 || moved;
	if ( on && T.color && T.ds && T.colorView && T.dsView ) {
		for ( int i = 0; i < 2; i++ ) {
			Shared s;
			s.borrowed = true;
			s.img = i ? T.ds : T.color;
			s.view = i ? ( T.depthView ? T.depthView : T.dsView ) : T.colorView;
			s.attView = i ? T.dsView : VK_NULL_HANDLE;
			s.tex = i ? T.dsTex : T.colorTex;
			s.glCtx = T.native ? nullptr : T.glCtx;
			s.w = T.w;
			s.h = T.h;
			s.samples = T.samples;
			const VkFormat dsFmt = T.native ? vk().nativeDsFmt : VK_FORMAT_D24_UNORM_S8_UINT;
			const VkFormat colFmt = T.native ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
			s.glFmt = i ? ( dsFmt == VK_FORMAT_D32_SFLOAT_S8_UINT ? kDepth32fS8 : kDepth24Stencil8 ) : ( T.native ? kRgba32f : kRgba16f );
			s.fmt = i ? dsFmt : colFmt;
			shareds()[keys[i]] = s;
		}
		moved = true;
	}
	if ( moved )
		sharedGen()++;
}

inline VkFormat activeDsFormat()
{
	return ( view().native || tone().native ) ? vk().nativeDsFmt : VK_FORMAT_D24_UNORM_S8_UINT;
}

inline VkFormat activeToneColorFormat()
{
	// Wave 273: Physical Light Units writes cd/m2 up to ~1e7 on the sun disc (and bright speculars);
	// RGBA16F clamped/overflowed at 65504 cd/m2 (~3.5 exposed), starving physical solar glare/bloom.
	return ( view().native || tone().native ) ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
}

// the shared frame goes (GL alive: its textures and memory objects too); the caller waited the device
void toneFrameFree( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Tone & T = tone();
	const bool glClean = glAlive && !T.native;
	toneShare( false );  // lane VKOBJ4 open item 3: the borrowed entries go before the images
	WwVkPresent::directFbsDrop();  // Wave 150D.2: drop borrowed toneFrame VkFramebuffers before destroying views (VUID-01026)
	if ( glClean ) {
		for ( GLuint * t : { &T.colorTex, &T.dsTex } )
			if ( *t )
				g.deleteTextures( 1, t );
		for ( GLuint * o : { &T.colorObj, &T.dsObj } )
			if ( *o )
				g.deleteMemoryObjects( 1, o );
	}
	for ( VkImageView * iv : { &T.colorView, &T.stencilView, &T.dsView, &T.depthView } )
		if ( *iv )
			v.vkDestroyImageView( v.dev, *iv, nullptr );
	for ( VkImage * i : { &T.color, &T.ds } )
		if ( *i )
			v.vkDestroyImage( v.dev, *i, nullptr );
	for ( VkDeviceMemory * m : { &T.colorMem, &T.dsMem } )
		if ( *m )
			v.vkFreeMemory( v.dev, *m, nullptr );
	toneMeasureDrop( glClean );
	toneBloomFree( glClean );
	T.colorTex = T.dsTex = T.colorObj = T.dsObj = 0;
	T.colorView = T.stencilView = T.dsView = T.depthView = VK_NULL_HANDLE;
	T.color = T.ds = VK_NULL_HANDLE;
	T.colorMem = T.dsMem = VK_NULL_HANDLE;
	T.w = T.h = T.samples = 0;
	T.frameMb = 0.0;
	T.glCtx = nullptr;
	T.native = false;
	T.descDirty = true;
}

// the pipeline cache: read from the file the Qt part names (none: an empty cache), written after a build
void toneCacheSave()
{
	Vk & v = vk();
	Tone & T = tone();
	if ( !T.cache || T.cachePath.empty() )
		return;
	size_t n = 0;
	if ( v.vkGetPipelineCacheData( v.dev, T.cache, &n, nullptr ) != VK_SUCCESS || !n )
		return;
	std::vector<char> data( n );
	if ( v.vkGetPipelineCacheData( v.dev, T.cache, &n, data.data() ) != VK_SUCCESS )
		return;
	if ( FILE * f = std::fopen( T.cachePath.c_str(), "wb" ) ) {
		std::fwrite( data.data(), 1, n, f );
		std::fclose( f );
	}
}

/* the device-time parts (once): sampler, set layout, pool + set, pipeline layout, shader modules, pipeline cache, the
 * dummy and the LUT images, the LUT's staging buffer, the two semaphores, the command buffer and its fence. The caller
 * drained the worker (the dummy's first fill is a submit). */
bool toneStatic( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	if ( T.made )
		return true;
	VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	// lane VKFAR2: GL_LINEAR_MIPMAP_LINEAR over the top's mips (the lod tent); every other read is SampleLevel 0 of one level
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.maxLod = 1000.0f;
	if ( v.vkCreateSampler( v.dev, &sci, nullptr, &T.sampler ) != VK_SUCCESS ) {
		why = "vkCreateSampler (the tone pass) failed";
		return false;
	}
	VkDescriptorSetLayoutBinding b[8] = {};
	for ( std::uint32_t k = 0; k < 8; k++ ) {
		b[k].binding = k;
		b[k].descriptorType = k == 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		b[k].descriptorCount = 1;
		b[k].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = 8;
	lci.pBindings = b;
	VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, std::uint32_t( 7 * Tone::kToneRing ) },
		{ VK_DESCRIPTOR_TYPE_SAMPLER, std::uint32_t( Tone::kToneRing ) } };
	VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = std::uint32_t( Tone::kToneRing );
	pci.poolSizeCount = 2;
	pci.pPoolSizes = ps;
	if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &T.dsl ) != VK_SUCCESS
		|| v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &T.dpool ) != VK_SUCCESS ) {
		why = "the tone pass's descriptor set layout / pool failed";
		return false;
	}
	VkDescriptorSetLayout dsls[Tone::kToneRing];
	for ( int i = 0; i < Tone::kToneRing; i++ )
		dsls[i] = T.dsl;
	VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = T.dpool;
	dai.descriptorSetCount = std::uint32_t( Tone::kToneRing );
	dai.pSetLayouts = dsls;
	VkPushConstantRange pcr { VK_SHADER_STAGE_FRAGMENT_BIT, 0, std::uint32_t( sizeof( WwVkPresent::ToneJob ) ) };
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &T.dsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pcr;
	if ( v.vkAllocateDescriptorSets( v.dev, &dai, T.setRing ) != VK_SUCCESS
		|| v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &T.layout ) != VK_SUCCESS ) {
		why = "the tone pass's descriptor set / pipeline layout failed";
		return false;
	}
	T.set = T.setRing[0];
	VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	mci.codeSize = sizeof( vkframe_tone_view_vs_spv );
	mci.pCode = vkframe_tone_view_vs_spv;
	const bool vsOk = v.vkCreateShaderModule( v.dev, &mci, nullptr, &T.vs ) == VK_SUCCESS;
	mci.codeSize = sizeof( vkframe_tone_view_ps_spv );
	mci.pCode = vkframe_tone_view_ps_spv;
	if ( !vsOk || v.vkCreateShaderModule( v.dev, &mci, nullptr, &T.ps ) != VK_SUCCESS ) {
		why = "the tone pass's shader modules failed";
		return false;
	}
	std::vector<char> seed;
	if ( !T.cachePath.empty() ) {
		if ( FILE * f = std::fopen( T.cachePath.c_str(), "rb" ) ) {
			char buf[65536];
			size_t n = 0;
			while ( ( n = std::fread( buf, 1, sizeof( buf ), f ) ) > 0 )
				seed.insert( seed.end(), buf, buf + n );
			std::fclose( f );
		}
	}
	VkPipelineCacheCreateInfo cci { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
	cci.initialDataSize = seed.size();
	cci.pInitialData = seed.empty() ? nullptr : seed.data();
	if ( v.vkCreatePipelineCache( v.dev, &cci, nullptr, &T.cache ) != VK_SUCCESS ) {
		cci.initialDataSize = 0;  // a stale file: start empty
		cci.pInitialData = nullptr;
		if ( v.vkCreatePipelineCache( v.dev, &cci, nullptr, &T.cache ) != VK_SUCCESS )
			T.cache = VK_NULL_HANDLE;
	}
	if ( !makeLocal( T.dummy, T.dummyMem, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, T.fixedMb )
		|| !makeLocal( T.lut, T.lutMem, VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, 16, 16, 16, T.fixedMb ) ) {
		why = "the tone pass's dummy / LUT image failed";
		return false;
	}
	T.dummyView = imageView( T.dummy, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
	T.lutView = imageView( T.lut, VK_IMAGE_VIEW_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = 16 * 16 * 16 * 4;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VkMemoryRequirements br {};
	bool staged = v.vkCreateBuffer( v.dev, &bci, nullptr, &T.staging ) == VK_SUCCESS;
	if ( staged ) {
		v.vkGetBufferMemoryRequirements( v.dev, T.staging, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		staged = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &T.stagingMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, T.staging, T.stagingMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, T.stagingMem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
		T.stagingPtr = static_cast<std::uint8_t *>( p );
	}
	if ( !staged || !T.dummyView || !T.lutView ) {
		why = "the tone pass's LUT staging buffer / image views failed";
		return false;
	}
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = std::uint32_t( Tone::kToneRing );
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, T.cmdRing ) != VK_SUCCESS ) {
		why = "the tone pass's command buffers failed";
		return false;
	}
	for ( int i = 0; i < Tone::kToneRing; i++ ) {
		if ( v.vkCreateFence( v.dev, &fi, nullptr, &T.fenceRing[i] ) != VK_SUCCESS ) {
			why = "the tone pass's fence failed";
			return false;
		}
		T.pendingRing[i] = false;
		T.descDirtyRing[i] = true;
	}
	T.ringIdx = 0;
	T.measRingIdx = 0;
	T.cmd = T.cmdRing[0];
	T.fence = T.fenceRing[0];
	// the dummy and the LUT: GENERAL, zero (a zero dummy reads as "no bloom", "no fog gain")
	std::memset( T.stagingPtr, 0, size_t( bci.size ) );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( T.cmd, &bi );
	VkImageMemoryBarrier ib[2] = { { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }, { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER } };
	for ( int k = 0; k < 2; k++ ) {
		ib[k].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ib[k].newLayout = VK_IMAGE_LAYOUT_GENERAL;
		ib[k].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		ib[k].srcQueueFamilyIndex = ib[k].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		ib[k].image = k ? T.lut : T.dummy;
		ib[k].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	}
	v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, ib );
	VkBufferImageCopy c[2] = {};
	c[0].imageSubresource = c[1].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	c[0].imageExtent = { 1, 1, 1 };
	c[1].imageExtent = { 16, 16, 16 };
	v.vkCmdCopyBufferToImage( T.cmd, T.staging, T.dummy, VK_IMAGE_LAYOUT_GENERAL, 1, &c[0] );
	v.vkCmdCopyBufferToImage( T.cmd, T.staging, T.lut, VK_IMAGE_LAYOUT_GENERAL, 1, &c[1] );
	for ( int k = 0; k < 2; k++ ) {
		ib[k].oldLayout = ib[k].newLayout;
		ib[k].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		ib[k].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	}
	v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, ib );
	v.vkEndCommandBuffer( T.cmd );
	if ( !oneShot( T.cmd, T.fence ) ) {
		why = "the tone pass's first fill failed";
		return false;
	}
	T.made = true;
	return true;
}

// the crossing's two semaphores go (GL alive: GL's names too); the caller waited the device
void toneSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Tone & T = tone();
	if ( glAlive )
		for ( GLuint * s : { &T.glDoneGl, &T.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &T.glDone, &T.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	T.glDoneGl = T.vkDoneGl = 0;
	T.glDone = T.vkDone = VK_NULL_HANDLE;
	T.semCtx = nullptr;
}

// the crossing's semaphores, imported into the GL context current (made again when that context changes)
bool toneSems( std::string & why )
{
	Gl & g = gl();
	Tone & T = tone();
	if ( T.glDone && T.semCtx == g.ctx )
		return true;
	toneSemsDrop( false );  // another context's names: that context went
	if ( !exportSem( T.glDone, T.glDoneGl, why ) || !exportSem( T.vkDone, T.vkDoneGl, why ) ) {
		toneSemsDrop( true );
		return false;
	}
	T.semCtx = g.ctx;
	return true;
}

// the render pass (LOAD / STORE, GENERAL) and the three pipelines at the view's samples
bool tonePipes( int samples, std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	if ( T.pass && T.pipeSamples == samples )
		return true;
	if ( samples > 1 && !v.sampleShading ) {
		why = "the device offers no sampleRateShading (the pass reads SV_SampleIndex)";
		return false;
	}
	tonePipesDrop();
	const double t0 = nowMs();
	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	VkAttachmentDescription at[2] = {};
	at[0].format = VK_FORMAT_R8G8B8A8_UNORM;
	at[1].format = activeDsFormat();
	for ( VkAttachmentDescription & a : at ) {
		a.samples = sc;
		a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
	}
	const VkAttachmentReference cr { 0, VK_IMAGE_LAYOUT_GENERAL }, dr { 1, VK_IMAGE_LAYOUT_GENERAL };
	VkSubpassDescription sp {};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.colorAttachmentCount = 1;
	sp.pColorAttachments = &cr;
	sp.pDepthStencilAttachment = &dr;
	VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rci.attachmentCount = 2;
	rci.pAttachments = at;
	rci.subpassCount = 1;
	rci.pSubpasses = &sp;
	if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &T.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (the tone pass) failed";
		return false;
	}
	VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
	st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	st[0].module = T.vs;
	st[0].pName = "main";
	st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	st[1].module = T.ps;
	st[1].pName = "main";
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = sc;
	ms.sampleShadingEnable = samples > 1 ? VK_TRUE : VK_FALSE;  // per sample, as GL's gl_SampleID read makes it
	ms.minSampleShading = 1.0f;
	VkPipelineDepthStencilStateCreateInfo dss[3] = { { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO } };
	dss[1].depthTestEnable = dss[2].depthTestEnable = VK_TRUE;  // never written: the quad at the far plane (z = 0 in Reverse-Z) only tests
	dss[1].depthCompareOp = VK_COMPARE_OP_LESS;
	dss[2].depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
	VkPipelineColorBlendAttachmentState cb[3] = {};
	cb[0].colorWriteMask = cb[1].colorWriteMask = cb[2].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
		| VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	cb[1].blendEnable = VK_TRUE;  // mode 2: premultiplied over the backdrop (GL_ONE, GL_ONE_MINUS_SRC_ALPHA)
	cb[1].srcColorBlendFactor = cb[1].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	cb[1].dstColorBlendFactor = cb[1].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	cb[1].colorBlendOp = cb[1].alphaBlendOp = VK_BLEND_OP_ADD;
	cb[2].blendEnable = VK_TRUE;  // lane VKBLOOM1, mode 3: the glow added (GL_ONE, GL_ONE)
	cb[2].srcColorBlendFactor = cb[2].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	cb[2].dstColorBlendFactor = cb[2].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	cb[2].colorBlendOp = cb[2].alphaBlendOp = VK_BLEND_OP_ADD;
	VkPipelineColorBlendStateCreateInfo cbs[3] = { { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO }, { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO } };
	for ( int k = 0; k < 3; k++ ) {
		cbs[k].attachmentCount = 1;
		cbs[k].pAttachments = &cb[k];
	}
	const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 2;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp[5] = {};
	const int dsOf[5] = { 0, 1, 2, 0, 2 }, cbOf[5] = { 0, 0, 1, 2, 2 };
	for ( int k = 0; k < 5; k++ ) {
		gp[k].sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		gp[k].stageCount = 2;
		gp[k].pStages = st;
		gp[k].pVertexInputState = &vi;
		gp[k].pInputAssemblyState = &ia;
		gp[k].pViewportState = &vps;
		gp[k].pRasterizationState = &rs;
		gp[k].pMultisampleState = &ms;
		gp[k].pDepthStencilState = &dss[dsOf[k]];
		gp[k].pColorBlendState = &cbs[cbOf[k]];
		gp[k].pDynamicState = &dy;
		gp[k].layout = T.layout;
		gp[k].renderPass = T.pass;
	}
	if ( v.vkCreateGraphicsPipelines( v.dev, T.cache, 5, gp, nullptr, T.pipe ) != VK_SUCCESS ) {
		why = "vkCreateGraphicsPipelines (the tone pass, " + std::to_string( samples ) + " samples) failed";
		return false;
	}
	T.pipeSamples = samples;
	T.pipelines = 5;
	T.buildMs = nowMs() - t0;
	toneCacheSave();
	return true;
}

// the framebuffers over the view ring's slots (made again when the ring is)
bool toneFbs( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	View & V = view();
	if ( T.fb[0] && T.fbGen == V.gen )
		return true;
	toneFbsDrop();
	for ( int k = 0; k < kViewSlots; k++ ) {
		T.vColor[k] = imageView( V.slot[k].color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		T.vDs[k] = imageView( V.slot[k].ds, VK_IMAGE_VIEW_TYPE_2D, V.native ? v.nativeDsFmt : VK_FORMAT_D24_UNORM_S8_UINT,
			VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
		const VkImageView att[2] = { T.vColor[k], T.vDs[k] };
		VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fci.renderPass = T.pass;
		fci.attachmentCount = 2;
		fci.pAttachments = att;
		fci.width = std::uint32_t( V.w );
		fci.height = std::uint32_t( V.h );
		fci.layers = 1;
		if ( !att[0] || !att[1] || v.vkCreateFramebuffer( v.dev, &fci, nullptr, &T.fb[k] ) != VK_SUCCESS ) {
			toneFbsDrop();
			why = "the tone pass's framebuffer over a view failed";
			return false;
		}
	}
	T.fbGen = V.gen;
	return true;
}

// lane VKBLOOM1: harness only (tests/vkframe/toneview.cpp's reds, must FAIL); 1 = mode 3 not drawn, 2 = the measure not
// dispatched, 3 = mode 3 reads no backdrop, 4 (lane VKFAR2) = the lod tent reads level 0 only
int bloomRedTest = 0;
/* lane VKFAR2 P9: the lens-flare sprites queued into a deferred tone pass (vkflare.inc): the table's upload before the pass,
 * the sprites after the modes. Harness only (toneview.cpp's flare reds, must FAIL): 1 = drawn before the modes, 2 = the
 * depth ignored (no occlusion) */
int flareRedTest = 0;
void flToneReset();
void flRecordPre( VkCommandBuffer cmd );
bool flRecordIn( VkCommandBuffer cmd );
/* lane VKFAR2 P7: cellpost.cpp's post passes queued into a deferred tone pass (vkpost7.inc), recorded before the flare (GL's
 * order: the post passes, then the flare, then the TAA). Harness only (toneview.cpp's P7 reds, must FAIL): 1 = the resolve
 * takes sample 0, 2 = the DoF blur skipped, 3 = the lens gather skipped, 4 = the vectors zero, 5 = the object blur's tile
 * passes skipped, 6 = the fused pass replaced by the plain blur, 7 = all 16 kernels built on this queue (the old first-queue
 * stall) */
int postRedTest = 0;
void p7ToneReset();
bool p7Record( VkCommandBuffer cmd, const VkRenderPassBeginInfo & rbi );

// the worker: record the LUT's copy (when new) and the pass into this frame's view slot (toneWork submits it)
bool toneRecord( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	View & V = view();
	if ( T.slot < 0 || !T.fb[T.slot] ) {
		why = "no view slot to draw into";
		return false;
	}
	v.vkResetFences( v.dev, 1, &T.fence );
	v.vkResetCommandBuffer( T.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( T.cmd, &bi );
	if ( T.lutCopy ) {
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = T.lut;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		VkBufferImageCopy c {};
		c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		c.imageExtent = { 16, 16, 16 };
		v.vkCmdCopyBufferToImage( T.cmd, T.staging, T.lut, VK_IMAGE_LAYOUT_GENERAL, 1, &c );
		b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		T.lutCopy = false;
	}
	flRecordPre( T.cmd );  // lane VKFAR2 P9: the queued flare sprites' table
	ToneBloomState & B = T.bloom;
	if ( B.on || B.measQw > 0 ) {
		/* lane VKBLOOM1: vkframe.cpp runBloom's dispatches on this command buffer, from the shared frame GL just drew (the
		 * semaphore's wait + this barrier): the source, the exposure measure, down / hold / up, the combine. The tone draws
		 * read the combine; GL reads the combine and the measure after B */
		VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mb.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0,
			nullptr );
		struct Pc
		{
			float params[4];
			float spare[4];
			std::int32_t ints[4];
		};
		auto dispatch = [&]( int pipe, VkDescriptorSet set, int w, int h, const Pc & j, int group ) {
			v.vkCmdBindPipeline( T.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, B.pipe[pipe] );
			v.vkCmdBindDescriptorSets( T.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, B.layout, 0, 1, &set, 0, nullptr );
			v.vkCmdPushConstants( T.cmd, B.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( Pc ) ), &j );
			v.vkCmdDispatch( T.cmd, std::uint32_t( ( w + group - 1 ) / group ), std::uint32_t( ( h + group - 1 ) / group ), 1 );
			VkMemoryBarrier cb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			cb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			cb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &cb, 0, nullptr,
				0, nullptr );
		};
		const WwVkPresent::ToneBloom & b = B.job;
		if ( B.on ) {  // the source (bloom_src.hlsl)
			Pc j {};
			j.params[0] = b.exposure;
			j.params[1] = b.impulseX;
			j.params[2] = b.impulseY;
			j.params[3] = b.impulse;
			j.ints[0] = b.on ? 1 : 0;
			dispatch( 3, B.srcSet, B.W, B.H, j, 8 );
		}
		if ( B.measQw > 0 && bloomRedTest != 2 ) {  // the measure (measure_q.hlsl): 4 x 4 quarter texels a group
			const Pc j {};
			dispatch( 5, B.measSet, B.measQw, B.measQh, j, 4 );
		}
		if ( B.on ) {
			const int n = B.mips;
			for ( int i = 0; i < n; i++ ) {
				Pc j {};
				j.params[0] = b.thr;
				j.params[1] = b.knee;
				j.params[2] = i == 0 ? 1.0f : 0.0f;
				j.params[3] = 1.0f;
				j.ints[0] = b.red;
				if ( i == 0 && b.hold ) {
					dispatch( 0, B.downRing[b.holdK & 7], B.dims[0][0], B.dims[0][1], j, 8 );
					Pc h {};
					h.ints[1] = b.holdK;
					h.ints[2] = b.holdN;
					dispatch( 1, B.hold, B.dims[0][0], B.dims[0][1], h, 8 );
				} else {
					dispatch( 0, B.down[i], B.dims[i][0], B.dims[i][1], j, 8 );
				}
			}
			for ( int offset = n - 1; offset > 0; offset-- ) {
				const int level = offset - 1;
				Pc j {};
				j.params[0] = b.radius;
				j.params[1] = b.srcW[level];
				j.params[2] = b.accW[level];
				j.params[3] = b.dispersion;
				dispatch( 2, B.upSet[level], B.dims[level][0], B.dims[level][1], j, 8 );
			}
			if ( b.lod && B.lod.img ) {
				/* lane VKFAR2: Bloom Mip under the fog bloom: no combine; cell_hdr.frag reads the top's mips per sample
				 * (cellbloom.cpp's glGenerateMipmap, levels 0-3), so the top goes to level 0 and each level is a linear blit
				 * of the one above (GL's sizes: max(1, size >> level)) */
				const BloomImg & top = n == 1 ? B.mip[0] : B.up[0];
				VkMemoryBarrier tb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
				tb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
				tb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
				v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &tb, 0, nullptr, 0, nullptr );
				VkImageCopy cp {};
				cp.srcSubresource = cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
				cp.extent = { std::uint32_t( B.dims[0][0] ), std::uint32_t( B.dims[0][1] ), 1 };
				v.vkCmdCopyImage( T.cmd, top.img, VK_IMAGE_LAYOUT_GENERAL, B.lod.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
				for ( int l = 1; l < B.lod.levels; l++ ) {
					tb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					tb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
					v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &tb, 0, nullptr, 0,
						nullptr );
					VkImageBlit bl {};
					bl.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( l - 1 ), 0, 1 };
					bl.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( l ), 0, 1 };
					bl.srcOffsets[1] = { std::max( 1, B.dims[0][0] >> ( l - 1 ) ), std::max( 1, B.dims[0][1] >> ( l - 1 ) ), 1 };
					bl.dstOffsets[1] = { std::max( 1, B.dims[0][0] >> l ), std::max( 1, B.dims[0][1] >> l ), 1 };
					v.vkCmdBlitImage( T.cmd, B.lod.img, VK_IMAGE_LAYOUT_GENERAL, B.lod.img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR );
				}
				tb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				tb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
					| VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &tb, 0, nullptr, 0, nullptr );
			} else {
				Pc j {};  // the final tent once per pixel (bloom_comb.hlsl), lod 0 of the top; the tone pass weighs it
				j.params[0] = b.radius;
				j.params[2] = b.dispersion;
				dispatch( 4, B.combSet, B.W, B.H, j, 8 );
			}
			B.records++;
		}
		if ( B.measQw > 0 ) {  // the measure's texels into the host buffer: read at the next frame (toneMeasureTake)
			mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0,
				nullptr );
			VkBufferImageCopy c {};
			c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			c.imageExtent = { std::uint32_t( B.measQw ), std::uint32_t( B.measQh ), 1 };
			v.vkCmdCopyImageToBuffer( T.cmd, B.meas.img, VK_IMAGE_LAYOUT_GENERAL, B.read, 1, &c );
			mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
		}
		mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
		v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
			| VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
	}
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = T.pass;
	rbi.framebuffer = T.fb[T.slot];
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( V.w ), std::uint32_t( V.h ) } };
	v.vkCmdBeginRenderPass( T.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
	// GL's window rows are the image's rows (no flip: GL's row 0 and Vulkan's row 0 are the same texels)
	const VkViewport vp { float( T.vp[0] ), float( T.vp[1] ), float( T.vp[2] ), float( T.vp[3] ), 0.0f, 1.0f };
	const VkRect2D sc { { T.vp[0], T.vp[1] }, { std::uint32_t( T.vp[2] ), std::uint32_t( T.vp[3] ) } };
	v.vkCmdSetViewport( T.cmd, 0, 1, &vp );
	v.vkCmdSetScissor( T.cmd, 0, 1, &sc );
	v.vkCmdBindDescriptorSets( T.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, T.layout, 0, 1, &T.set, 0, nullptr );
	auto draw = [&]( int p, int mode, int test, int ref ) {
		WwVkPresent::ToneJob j = T.job;
		j.ints[0] = ( j.ints[0] & ~( ( 3 << 16 ) | ( 3 << 20 ) | ( 3 << 24 ) ) ) | ( mode << 16 ) | ( test << 20 ) | ( ref << 24 );
		v.vkCmdBindPipeline( T.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, T.pipe[p] );
		v.vkCmdPushConstants( T.cmd, T.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, std::uint32_t( sizeof( j ) ), &j );
		v.vkCmdDraw( T.cmd, 3, 1, 0, 0 );
	};
	if ( flareRedTest == 1 && flRecordIn( T.cmd ) ) {  // the red: the sprites under the modes
		v.vkCmdSetViewport( T.cmd, 0, 1, &vp );
		v.vkCmdSetScissor( T.cmd, 0, 1, &sc );
		v.vkCmdBindDescriptorSets( T.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, T.layout, 0, 1, &T.set, 0, nullptr );
	}
	// cellhdr.cpp's quads: mode 0 where an opaque draw reached (GREATER), mode 2 over the far plane, mode 1 stencil 2
	if ( T.splitSky ) {
		draw( 1, 0, 1, 1 );
		draw( 2, 2, 1, 1 );
	} else {
		// When sky is drawn into the HDR linear frame (!splitSky), sky pixels have stencil 0 (when volAir is off)
		// or stencil 1 (when volAir sky pass ran). Keep all pixels with stencil != 2 so Physical Sky + Clouds
		// remain visible even when Volumetric Fog is OFF or Fog Density == 0%.
		draw( 0, 0, T.sorted ? 2 : 0, 2 );
	}
	if ( T.sorted )
		draw( 0, 1, 1, 2 );
	if ( B.on && T.sorted && bloomRedTest != 1 ) {
		/* lane VKBLOOM1: cellhdr.cpp's mode-3 tail, the glow over the pixels mode 0 did not take (added, GL_ONE / GL_ONE):
		 * stencil not 1 everywhere, then (split sky) the 1s at the far plane. First the view as mode 3 finds it, resolved
		 * (GLAREBLOW2's backdrop: the pass ends, the resolve, the pass again with its contents loaded) */
		if ( B.backdrop ) {
			v.vkCmdEndRenderPass( T.cmd );
			VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
				nullptr, 0, nullptr );
			/* every sample copied, then their mean in half float (bloom_back.hlsl) as GL's blit resolve into RGBA16F keeps it:
			 * an RGBA8 resolve rounds the mean to 8 bits, and the vanilla curve's shoulder turned that into 199 levels */
			VkImageCopy cp {};
			cp.srcSubresource = cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			cp.extent = { std::uint32_t( B.backMs.w ), std::uint32_t( B.backMs.h ), 1 };
			v.vkCmdCopyImage( T.cmd, V.slot[T.slot].color, VK_IMAGE_LAYOUT_GENERAL, B.backMs.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
			mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0,
				nullptr );
			const std::int32_t noJob[12] = {};
			v.vkCmdBindPipeline( T.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, B.pipe[6] );
			v.vkCmdBindDescriptorSets( T.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, B.layout, 0, 1, &B.backSet, 0, nullptr );
			v.vkCmdPushConstants( T.cmd, B.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( noJob ) ), noJob );
			v.vkCmdDispatch( T.cmd, std::uint32_t( ( B.back.w + 7 ) / 8 ), std::uint32_t( ( B.back.h + 7 ) / 8 ), 1 );
			mb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			v.vkCmdPipelineBarrier( T.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
			v.vkCmdBeginRenderPass( T.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
			v.vkCmdSetViewport( T.cmd, 0, 1, &vp );
			v.vkCmdSetScissor( T.cmd, 0, 1, &sc );
			v.vkCmdBindDescriptorSets( T.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, T.layout, 0, 1, &T.set, 0, nullptr );
		}
		draw( 3, 3, 2, 1 );
		if ( T.splitSky )
			draw( 4, 3, 1, 1 );
	}
	p7Record( T.cmd, rbi );  // lane VKFAR2 P7: cellpost.cpp's DoF / motion blur / object blur (ends and begins the pass again)
	if ( flareRedTest != 1 )
		flRecordIn( T.cmd );  // lane VKFAR2 P9: celllensflare.cpp's sprites over the toned view, before the TAA
	v.vkCmdEndRenderPass( T.cmd );
	if ( v.vkEndCommandBuffer( T.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the tone pass) failed";
		return false;
	}
	return true;
}

// the tone pass alone between A and B
bool toneWork( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	if ( !toneRecord( why ) )
		return false;
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &T.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &T.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &T.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, T.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the tone pass) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

/* Lane VKSHARE1: the Modern temporal AA (gametaa.cpp, tier High) on the view. GL blits the frame's colour and depth into
 * shared targets (sharedTarget) and clears the lock on a history reset, as before; the crossing has the tone pass's
 * shape: GL signals A, the worker's ONE submit waits A, runs the camera vectors (compute), the resolve (compute) and the
 * RCAS copy-back (a raster pass into the view slot, every sample the pixel's value, as GL's quad), signals B; GL waits B
 * before its next pass on the view. */
struct Taa
{
	bool made = false, broken = false;
	std::string brokenWhy;
	VkSampler linear = VK_NULL_HANDLE, point = VK_NULL_HANDLE;
	VkDescriptorSetLayout rdsl = VK_NULL_HANDLE, pdsl = VK_NULL_HANDLE;  // the resolve's 11 bindings; the PostFx shim's 8
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet rset[2] = {}, mvSet = VK_NULL_HANDLE, rcasSet = VK_NULL_HANDLE;  // rset[wr]: writes history wr
	VkImageView rHeld[2][10] = {}, mvHeld[2] = {}, rcasHeld = VK_NULL_HANDLE;  // what each set holds
	std::uint64_t heldGen = 0;
	VkPipelineLayout rlayout = VK_NULL_HANDLE, playout = VK_NULL_HANDLE;
	VkShaderModule mvCs = VK_NULL_HANDLE, resolveCs = VK_NULL_HANDLE, vs = VK_NULL_HANDLE, ps = VK_NULL_HANDLE;
	VkPipeline mvPipe = VK_NULL_HANDLE, resolvePipe = VK_NULL_HANDLE;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;
	// per sample count: the copy-back's render pass and pipeline
	int pipeSamples = 0;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline rcasPipe = VK_NULL_HANDLE;
	int pipelines = 0;
	double buildMs = 0.0;
	// per view slot (made again with the view ring)
	VkImageView vColor[kViewSlots] = {};
	VkFramebuffer fb[kViewSlots] = {};
	std::uint64_t fbGen = 0;
	// this frame's passes: written by the drawing thread before the hand, read by the worker
	int slot = -1, w = 0, h = 0, wr = 0;
	WwVkPresent::TaaJob job;
	WwVkPresent::PfxJob mvJob, rcasJob;
	WwVkPresent::TaaStat st;  // since the last take
	// lane VKPOST2: the colour from the view slot on Vulkan (merged crossing: GL skipped its colour blit), into cur
	bool fromView = false;
	VkImage curImg = VK_NULL_HANDLE;
};

Taa & taa()
{
	static Taa t;
	return t;
}

// bumped whenever a keyed shared target is made or goes: a descriptor set holding its view is written again
std::uint64_t & sharedGen()
{
	static std::uint64_t n = 1;
	return n;
}

/* lane VKFLIGHT13: the frame count the twin runners' copy memo keys on (vkwater.inc twinCopyKept). 0: no memo, every run copies
 * (the gates' default); frame() and toneRun move it once a frame each, objCellCopiesStale (a depth grab) too */
std::uint64_t & twinCopyEpoch()
{
	static std::uint64_t n = 0;
	return n;
}

void taaFbsDrop()
{
	Vk & v = vk();
	Taa & A = taa();
	for ( int k = 0; k < kViewSlots; k++ ) {
		if ( A.fb[k] )
			v.vkDestroyFramebuffer( v.dev, A.fb[k], nullptr );
		if ( A.vColor[k] )
			v.vkDestroyImageView( v.dev, A.vColor[k], nullptr );
		A.fb[k] = VK_NULL_HANDLE;
		A.vColor[k] = VK_NULL_HANDLE;
	}
	A.fbGen = 0;
}

/* the device-time parts (once): two samplers, the two set layouts, pool + 4 sets, two pipeline layouts, the shader
 * modules, the two compute pipelines, the command buffer and its fence. No submit. */
bool taaStatic( std::string & why )
{
	Vk & v = vk();
	Taa & A = taa();
	if ( A.made )
		return true;
	if ( !v.vkCmdDispatch || !v.vkCreateComputePipelines ) {
		why = "no vkCmdDispatch / vkCreateComputePipelines";
		return false;
	}
	const double t0 = nowMs();
	VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.maxLod = 0.0f;
	const bool linOk = v.vkCreateSampler( v.dev, &sci, nullptr, &A.linear ) == VK_SUCCESS;
	sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
	if ( !linOk || v.vkCreateSampler( v.dev, &sci, nullptr, &A.point ) != VK_SUCCESS ) {
		why = "vkCreateSampler (the temporal AA) failed";
		return false;
	}
	// TaaBindingsVk.hlsli: 0-6 sampled, 7 sampler, 8-10 storage; PostFxBindingsVk.hlsli: 0-4 sampled, 5-6 samplers, 7 storage
	VkDescriptorSetLayoutBinding rb[11] = {}, pb[8] = {};
	for ( std::uint32_t k = 0; k < 11; k++ ) {
		rb[k].binding = k;
		rb[k].descriptorType = k < 7 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : k == 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		rb[k].descriptorCount = 1;
		rb[k].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	for ( std::uint32_t k = 0; k < 8; k++ ) {
		pb[k].binding = k;
		pb[k].descriptorType = k < 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : k < 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
		pb[k].descriptorCount = 1;
		pb[k].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = 11;
	lci.pBindings = rb;
	const bool rOk = v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &A.rdsl ) == VK_SUCCESS;
	lci.bindingCount = 8;
	lci.pBindings = pb;
	const bool pOk = rOk && v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &A.pdsl ) == VK_SUCCESS;
	VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * 7 + 2 * 5 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 * 1 + 2 * 2 },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * 3 + 2 * 1 } };
	VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = 4;
	pci.poolSizeCount = 3;
	pci.pPoolSizes = ps;
	if ( !pOk || v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &A.dpool ) != VK_SUCCESS ) {
		why = "the temporal AA's descriptor set layouts / pool failed";
		return false;
	}
	const VkDescriptorSetLayout layouts[4] = { A.rdsl, A.rdsl, A.pdsl, A.pdsl };
	VkDescriptorSet sets[4] = {};
	VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = A.dpool;
	dai.descriptorSetCount = 4;
	dai.pSetLayouts = layouts;
	const VkPushConstantRange rpc { VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( WwVkPresent::TaaJob ) ) };
	const VkPushConstantRange ppc { VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
		std::uint32_t( sizeof( WwVkPresent::PfxJob ) ) };
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &A.rdsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &rpc;
	const bool lOk = v.vkAllocateDescriptorSets( v.dev, &dai, sets ) == VK_SUCCESS
		&& v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &A.rlayout ) == VK_SUCCESS;
	plci.pSetLayouts = &A.pdsl;
	plci.pPushConstantRanges = &ppc;
	if ( !lOk || v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &A.playout ) != VK_SUCCESS ) {
		why = "the temporal AA's descriptor sets / pipeline layouts failed";
		return false;
	}
	A.rset[0] = sets[0];
	A.rset[1] = sets[1];
	A.mvSet = sets[2];
	A.rcasSet = sets[3];
	auto module = [&]( const std::uint32_t * code, size_t bytes, VkShaderModule & out ) {
		VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		mci.codeSize = bytes;
		mci.pCode = code;
		return v.vkCreateShaderModule( v.dev, &mci, nullptr, &out ) == VK_SUCCESS;
	};
	if ( !module( vkframe_taa_view_mv_cs_spv, sizeof( vkframe_taa_view_mv_cs_spv ), A.mvCs )
		|| !module( vkframe_taa_view_resolve_cs_spv, sizeof( vkframe_taa_view_resolve_cs_spv ), A.resolveCs )
		|| !module( vkframe_tone_view_vs_spv, sizeof( vkframe_tone_view_vs_spv ), A.vs )
		|| !module( vkframe_taa_view_rcas_ps_spv, sizeof( vkframe_taa_view_rcas_ps_spv ), A.ps ) ) {
		why = "the temporal AA's shader modules failed";
		return false;
	}
	VkComputePipelineCreateInfo cp[2] = { { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO }, { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO } };
	for ( int k = 0; k < 2; k++ ) {
		cp[k].stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cp[k].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cp[k].stage.module = k ? A.resolveCs : A.mvCs;
		cp[k].stage.pName = "main";
		cp[k].layout = k ? A.rlayout : A.playout;
	}
	VkPipeline pipes[2] = {};
	if ( v.vkCreateComputePipelines( v.dev, tone().cache, 2, cp, nullptr, pipes ) != VK_SUCCESS ) {
		why = "vkCreateComputePipelines (the temporal AA's vectors / resolve) failed";
		return false;
	}
	A.mvPipe = pipes[0];
	A.resolvePipe = pipes[1];
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if ( v.vkCreateFence( v.dev, &fi, nullptr, &A.fence ) != VK_SUCCESS || v.vkAllocateCommandBuffers( v.dev, &cai, &A.cmd ) != VK_SUCCESS ) {
		why = "the temporal AA's fence / command buffer failed";
		return false;
	}
	A.pipelines = 2;
	A.buildMs = nowMs() - t0;
	toneCacheSave();
	A.made = true;
	return true;
}

// the crossing's two semaphores go (GL alive: GL's names too); the caller waited the device
void taaSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Taa & A = taa();
	if ( glAlive )
		for ( GLuint * s : { &A.glDoneGl, &A.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &A.glDone, &A.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	A.glDoneGl = A.vkDoneGl = 0;
	A.glDone = A.vkDone = VK_NULL_HANDLE;
	A.semCtx = nullptr;
}

bool taaSems( std::string & why )
{
	Gl & g = gl();
	Taa & A = taa();
	if ( A.glDone && A.semCtx == g.ctx )
		return true;
	taaSemsDrop( false );  // another context's names: that context went
	if ( !exportSem( A.glDone, A.glDoneGl, why ) || !exportSem( A.vkDone, A.vkDoneGl, why ) ) {
		taaSemsDrop( true );
		return false;
	}
	A.semCtx = g.ctx;
	return true;
}

// the copy-back's render pass (one RGBA8 colour, LOAD / STORE, GENERAL) and pipeline at the view's samples
bool taaPipes( int samples, std::string & why )
{
	Vk & v = vk();
	Taa & A = taa();
	if ( A.pass && A.pipeSamples == samples )
		return true;
	taaFbsDrop();
	if ( A.rcasPipe )
		v.vkDestroyPipeline( v.dev, A.rcasPipe, nullptr );
	if ( A.pass )
		v.vkDestroyRenderPass( v.dev, A.pass, nullptr );
	A.rcasPipe = VK_NULL_HANDLE;
	A.pass = VK_NULL_HANDLE;
	A.pipeSamples = 0;
	const double t0 = nowMs();
	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	VkAttachmentDescription at {};
	at.format = VK_FORMAT_R8G8B8A8_UNORM;
	at.samples = sc;
	at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
	const VkAttachmentReference cr { 0, VK_IMAGE_LAYOUT_GENERAL };
	VkSubpassDescription sp {};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.colorAttachmentCount = 1;
	sp.pColorAttachments = &cr;
	VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rci.attachmentCount = 1;
	rci.pAttachments = &at;
	rci.subpassCount = 1;
	rci.pSubpasses = &sp;
	if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &A.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (the temporal AA's copy-back) failed";
		return false;
	}
	VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
	st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	st[0].module = A.vs;
	st[0].pName = "main";
	st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	st[1].module = A.ps;
	st[1].pName = "main";
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = sc;  // once a pixel: every covered sample takes the value (GL's copy quad)
	VkPipelineColorBlendAttachmentState cb {};
	cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cbs.attachmentCount = 1;
	cbs.pAttachments = &cb;
	const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 2;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gp.stageCount = 2;
	gp.pStages = st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vps;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pColorBlendState = &cbs;
	gp.pDynamicState = &dy;
	gp.layout = A.playout;
	gp.renderPass = A.pass;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &A.rcasPipe ) != VK_SUCCESS ) {
		why = "vkCreateGraphicsPipelines (the temporal AA's copy-back, " + std::to_string( samples ) + " samples) failed";
		return false;
	}
	A.pipeSamples = samples;
	A.pipelines = 3;
	A.buildMs += nowMs() - t0;
	toneCacheSave();
	return true;
}

// the copy-back's framebuffers over the view ring's colour (made again when the ring is)
bool taaFbs( std::string & why )
{
	Vk & v = vk();
	Taa & A = taa();
	View & V = view();
	if ( A.fb[0] && A.fbGen == V.gen )
		return true;
	taaFbsDrop();
	for ( int k = 0; k < kViewSlots; k++ ) {
		A.vColor[k] = imageView( V.slot[k].color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fci.renderPass = A.pass;
		fci.attachmentCount = 1;
		fci.pAttachments = &A.vColor[k];
		fci.width = std::uint32_t( V.w );
		fci.height = std::uint32_t( V.h );
		fci.layers = 1;
		if ( !A.vColor[k] || v.vkCreateFramebuffer( v.dev, &fci, nullptr, &A.fb[k] ) != VK_SUCCESS ) {
			taaFbsDrop();
			why = "the temporal AA's framebuffer over a view failed";
			return false;
		}
	}
	A.fbGen = V.gen;
	return true;
}

// lane VKPOST2: harness only; 1 = the merged crossing skips the view's colour into cur (the gate's red, must FAIL)
int mergeRedTest = 0;

// the worker: the vectors, the resolve and the copy-back into this frame's view slot (taaWork / mergeWork submit it)
bool taaRecord( std::string & why )
{
	Vk & v = vk();
	Taa & A = taa();
	if ( A.slot < 0 || !A.fb[A.slot] ) {
		why = "no view slot to draw into";
		return false;
	}
	v.vkResetFences( v.dev, 1, &A.fence );
	v.vkResetCommandBuffer( A.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( A.cmd, &bi );
	if ( A.fromView && mergeRedTest != 1 ) {
		/* 1. the frame's colour: the view slot (the tone pass just drew it, earlier in submission order) resolved into cur,
		 * what GL's colour blit did (glBlitFramebuffer MS -> 1 sample, NEAREST, the whole view) */
		const ViewSlot & vsl = view().slot[A.slot];
		VkMemoryBarrier in { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		in.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		in.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( A.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &in, 0, nullptr, 0, nullptr );
		if ( view().samples > 1 ) {
			VkImageResolve r {};
			r.srcSubresource = r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			r.extent = { std::uint32_t( A.w ), std::uint32_t( A.h ), 1 };
			v.vkCmdResolveImage( A.cmd, vsl.color, VK_IMAGE_LAYOUT_GENERAL, A.curImg, VK_IMAGE_LAYOUT_GENERAL, 1, &r );
		} else {
			VkImageBlit b {};
			b.srcSubresource = b.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			b.srcOffsets[1] = b.dstOffsets[1] = { A.w, A.h, 1 };
			v.vkCmdBlitImage( A.cmd, vsl.color, VK_IMAGE_LAYOUT_GENERAL, A.curImg, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST );
		}
		VkMemoryBarrier out { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		out.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		out.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		v.vkCmdPipelineBarrier( A.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &out, 0, nullptr, 0, nullptr );
	}
	const std::uint32_t gx = std::uint32_t( ( A.w + 7 ) / 8 ), gy = std::uint32_t( ( A.h + 7 ) / 8 );
	VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	// 2. the camera vectors (game_taa_mv.frag's twin) from the shared depth
	v.vkCmdBindPipeline( A.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, A.mvPipe );
	v.vkCmdBindDescriptorSets( A.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, A.playout, 0, 1, &A.mvSet, 0, nullptr );
	v.vkCmdPushConstants( A.cmd, A.playout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
		std::uint32_t( sizeof( A.mvJob ) ), &A.mvJob );
	v.vkCmdDispatch( A.cmd, gx, gy, 1 );
	v.vkCmdPipelineBarrier( A.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
	// 3b. the resolve (taa2.frag's twin): the next history, the picture, the lock
	v.vkCmdBindPipeline( A.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, A.resolvePipe );
	v.vkCmdBindDescriptorSets( A.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, A.rlayout, 0, 1, &A.rset[A.wr], 0, nullptr );
	v.vkCmdPushConstants( A.cmd, A.rlayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( A.job ) ), &A.job );
	v.vkCmdDispatch( A.cmd, gx, gy, 1 );
	v.vkCmdPipelineBarrier( A.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
	// 4b. the picture back through RCAS into the view (taa2_rcas.frag's quad)
	View & V = view();
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = A.pass;
	rbi.framebuffer = A.fb[A.slot];
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( V.w ), std::uint32_t( V.h ) } };
	v.vkCmdBeginRenderPass( A.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
	const VkViewport vp { 0.0f, 0.0f, float( A.w ), float( A.h ), 0.0f, 1.0f };
	const VkRect2D sc { { 0, 0 }, { std::uint32_t( A.w ), std::uint32_t( A.h ) } };
	v.vkCmdSetViewport( A.cmd, 0, 1, &vp );
	v.vkCmdSetScissor( A.cmd, 0, 1, &sc );
	v.vkCmdBindPipeline( A.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, A.rcasPipe );
	v.vkCmdBindDescriptorSets( A.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, A.playout, 0, 1, &A.rcasSet, 0, nullptr );
	v.vkCmdPushConstants( A.cmd, A.playout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
		std::uint32_t( sizeof( A.rcasJob ) ), &A.rcasJob );
	v.vkCmdDraw( A.cmd, 3, 1, 0, 0 );
	v.vkCmdEndRenderPass( A.cmd );
	if ( v.vkEndCommandBuffer( A.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the temporal AA) failed";
		return false;
	}
	return true;
}

// the TAA alone between A and B
bool taaWork( std::string & why )
{
	Vk & v = vk();
	Taa & A = taa();
	if ( !taaRecord( why ) )
		return false;
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &A.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &A.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &A.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, A.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the temporal AA) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

/* lane VKPOST2: the deferred tone pass and the TAA in ONE crossing. Submit 1 waits the TAA's GL signal (it covers the
 * tone frame's names too) and runs the tone pass (its own fence); submit 2 resolves the view into cur behind a full
 * barrier (taaRecord, fromView), runs the TAA and signals B. subOk tells the drawing thread the tone fence is armed. */
bool mergeWork( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	Taa & A = taa();
	T.subOk = false;
	if ( !toneRecord( why ) || !taaRecord( why ) )
		return false;
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &A.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &T.cmd;
	VkResult r = v.vkQueueSubmit( v.queue, 1, &si, T.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the merged crossing's tone pass) returned " + std::to_string( int( r ) );
		return false;
	}
	T.subOk = true;
	VkSubmitInfo sa { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	sa.commandBufferCount = 1;
	sa.pCommandBuffers = &A.cmd;
	sa.signalSemaphoreCount = native ? 0 : 1;
	sa.pSignalSemaphores = native ? nullptr : &A.vkDone;
	r = v.vkQueueSubmit( v.queue, 1, &sa, A.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the merged crossing's TAA) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

bool makeSwap( int w, int h, std::string & why )
{
	Vk & v = vk();
	Chain & c = ch();
	VkBool32 can = VK_FALSE;
	v.vkGetPhysicalDeviceSurfaceSupportKHR( v.phys, v.family, c.surface, &can );
	if ( !can ) {
		why = "the graphics family cannot present to the window";
		return false;
	}
	VkSurfaceCapabilitiesKHR caps {};
	v.vkGetPhysicalDeviceSurfaceCapabilitiesKHR( v.phys, c.surface, &caps );
	if ( ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT ) == 0 ) {
		why = "the swapchain images take no transfer writes (the blit)";
		return false;
	}
	std::uint32_t nf = 0;
	v.vkGetPhysicalDeviceSurfaceFormatsKHR( v.phys, c.surface, &nf, nullptr );
	std::vector<VkSurfaceFormatKHR> fs( nf );
	v.vkGetPhysicalDeviceSurfaceFormatsKHR( v.phys, c.surface, &nf, fs.data() );
	// UNORM, as GL's own back buffer: the bytes go to the screen as GL wrote them (no sRGB encode on the way)
	VkSurfaceFormatKHR pick { VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
	for ( VkFormat want : { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM } )
		for ( const VkSurfaceFormatKHR & f : fs )
			if ( pick.format == VK_FORMAT_UNDEFINED && f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR )
				pick = f;
	if ( pick.format == VK_FORMAT_UNDEFINED ) {
		why = "the window offers no 8-bit UNORM swapchain format";
		return false;
	}
	VkFormatProperties fp {};
	v.vkGetPhysicalDeviceFormatProperties( v.phys, pick.format, &fp );
	if ( ( fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT ) == 0 ) {
		why = "the swapchain format takes no blit";
		return false;
	}
	std::uint32_t nm = 0;
	v.vkGetPhysicalDeviceSurfacePresentModesKHR( v.phys, c.surface, &nm, nullptr );
	std::vector<VkPresentModeKHR> ms( nm );
	v.vkGetPhysicalDeviceSurfacePresentModesKHR( v.phys, c.surface, &nm, ms.data() );
	auto has = [&]( VkPresentModeKHR m ) { return std::find( ms.begin(), ms.end(), m ) != ms.end(); };
	c.mode = VK_PRESENT_MODE_FIFO_KHR;
	if ( !c.vsync ) {
		if ( has( VK_PRESENT_MODE_MAILBOX_KHR ) )
			c.mode = VK_PRESENT_MODE_MAILBOX_KHR;
		else if ( has( VK_PRESENT_MODE_IMMEDIATE_KHR ) )
			c.mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
	}
	std::uint32_t count = std::max( caps.minImageCount + 1, 4u );	// 4: MAILBOX's acquire never waits on a held image
	if ( caps.maxImageCount )
		count = std::min( count, caps.maxImageCount );
	VkExtent2D ext { std::uint32_t( w ), std::uint32_t( h ) };
	if ( caps.currentExtent.width != UINT32_MAX )
		ext = caps.currentExtent;
	if ( !ext.width || !ext.height ) {
		why = "the window has no area";
		return false;
	}
	VkSwapchainKHR old = VK_NULL_HANDLE;
	dropSwap( true, &old );
	VkSwapchainCreateInfoKHR sci { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
	sci.surface = c.surface;
	sci.minImageCount = count;
	sci.imageFormat = pick.format;
	sci.imageColorSpace = pick.colorSpace;
	sci.imageExtent = ext;
	sci.imageArrayLayers = 1;
	sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | ( caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT );
	sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	sci.preTransform = caps.currentTransform;
	sci.compositeAlpha = ( caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
		: VkCompositeAlphaFlagBitsKHR( caps.supportedCompositeAlpha & ( ~caps.supportedCompositeAlpha + 1 ) );
	sci.presentMode = c.mode;
	sci.clipped = VK_TRUE;
	sci.oldSwapchain = old;
	const VkResult r = v.vkCreateSwapchainKHR( v.dev, &sci, nullptr, &c.swap );
	if ( old )
		v.vkDestroySwapchainKHR( v.dev, old, nullptr );
	if ( r != VK_SUCCESS ) {
		why = "vkCreateSwapchainKHR failed (" + std::to_string( int( r ) ) + ")";
		c.swap = VK_NULL_HANDLE;
		return false;
	}
	c.format = pick.format;
	c.extent = ext;
	std::uint32_t ni = 0;
	v.vkGetSwapchainImagesKHR( v.dev, c.swap, &ni, nullptr );
	c.images.resize( ni );
	v.vkGetSwapchainImagesKHR( v.dev, c.swap, &ni, c.images.data() );
	VkSemaphoreCreateInfo si { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	c.renderDone.assign( ni, VK_NULL_HANDLE );
	for ( VkSemaphore & s : c.renderDone )
		if ( v.vkCreateSemaphore( v.dev, &si, nullptr, &s ) != VK_SUCCESS ) {
			why = "vkCreateSemaphore (render done) failed";
			return false;
		}
	stat().builds++;
	return true;
}

// the child window, surface, swapchain and ring at w x h; rebuilt on a new size, window, GL context or vsync
bool ensure( HWND parent, int w, int h, bool vsync, std::string & why )
{
	Vk & v = vk();
	Chain & c = ch();
	Gl & g = gl();
	void * ctx = g.ctx;
	if ( c.parent && ( c.native || c.parent != parent || c.glCtx != ctx || !IsWindow( c.child ) ) )
		dropAll( !c.native && c.glCtx == ctx );
	if ( !c.child ) {
		c.parent = parent;
		c.glCtx = ctx;
		c.native = false;
		c.child = makeChild( parent, w, h );
		if ( !c.child ) {
			why = "the present child window was not made (error " + std::to_string( GetLastError() ) + ")";
			return false;
		}
		c.rebuild = true;
	}
	if ( c.w != w || c.h != h || c.vsync != vsync || !c.swap )
		c.rebuild = true;
	if ( !c.rebuild )
		return true;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	SetWindowPos( c.child, HWND_TOP, 0, 0, w, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW );
	c.vsync = vsync;
	if ( c.w != w || c.h != h || !c.slot[0].img ) {
		dropSlots( true );
		for ( Slot & s : c.slot )
			if ( !makeSlot( s, w, h, why ) )
				return false;
	}
	c.w = w;
	c.h = h;
	if ( !c.surface ) {
		VkWin32SurfaceCreateInfoKHR sci { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
		sci.hinstance = GetModuleHandleW( nullptr );
		sci.hwnd = c.child;
		if ( v.vkCreateWin32SurfaceKHR( v.inst, &sci, nullptr, &c.surface ) != VK_SUCCESS ) {
			why = "vkCreateWin32SurfaceKHR failed";
			return false;
		}
	}
	if ( !makeSwap( w, h, why ) )
		return false;
	c.rebuild = false;
	return true;
}

// Wave 150C: pure-Vulkan zero-GL swapchain & ring setup (zero GL context, zero GL_EXT_memory_object / GL_EXT_semaphore)
bool ensureNative( HWND parent, int w, int h, bool vsync, std::string & why )
{
	Vk & v = vk();
	Chain & c = ch();
	if ( c.parent && ( !c.native || c.parent != parent || !IsWindow( c.child ) ) )
		dropAll( !c.native && gl().ok && c.glCtx == gl().ctx );
	if ( !c.child ) {
		c.parent = parent;
		c.glCtx = nullptr;
		c.native = true;
		c.child = makeChild( parent, w, h );
		if ( !c.child ) {
			why = "the present child window was not made (error " + std::to_string( GetLastError() ) + ")";
			return false;
		}
		c.rebuild = true;
	}
	if ( c.w != w || c.h != h || c.vsync != vsync || !c.swap )
		c.rebuild = true;
	if ( !c.rebuild )
		return true;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	SetWindowPos( c.child, HWND_TOP, 0, 0, w, h, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW );
	c.vsync = vsync;
	if ( c.w != w || c.h != h || !c.slot[0].img ) {
		dropSlots( false );
		for ( Slot & s : c.slot )
			if ( !makeSlotNative( s, w, h, why ) )
				return false;
	}
	c.w = w;
	c.h = h;
	if ( !c.surface ) {
		VkWin32SurfaceCreateInfoKHR sci { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
		sci.hinstance = GetModuleHandleW( nullptr );
		sci.hwnd = c.child;
		if ( v.vkCreateWin32SurfaceKHR( v.inst, &sci, nullptr, &c.surface ) != VK_SUCCESS ) {
			why = "vkCreateWin32SurfaceKHR failed";
			return false;
		}
	}
	if ( !makeSwap( w, h, why ) )
		return false;
	c.rebuild = false;
	return true;
}

// GL's entry points for the context current (loaded again when it changes)
bool glCurrent( WwVkPresent::GlProc gp, std::string & why )
{
	Gl & g = gl();
	void * ctx = reinterpret_cast<void *>( wglGetCurrentContext() );
	if ( !ctx ) {
		why = "no GL context current";
		return false;
	}
	if ( g.ctx != ctx ) {
		Gl fresh;
		if ( !loadGl( fresh, gp, why ) )
			return false;
		fresh.ctx = ctx;
		g = fresh;
	}
	return true;
}

}  // namespace

namespace WwVkPresent
{

bool fenceRed( const char * site )
{
	static const std::string red = [] {
		const char * e = std::getenv( "WW_VKFENCE_RED" );
		return e && *e ? "," + std::string( e ) + "," : std::string();
	}();
	return !red.empty() && red.find( "," + std::string( site ) + "," ) != std::string::npos;
}

std::string fenceMiss( const char * site, int vkResult )
{
	const std::string why = std::string( "the last " ) + site + " run's fence wait returned VkResult "
		+ std::to_string( vkResult ) + ( vkResult == int( VK_TIMEOUT ) ? " (timed out after 1 s)" : "" )
		+ ": its commands may still run, this frame stays on GL";
	std::fprintf( stderr, "vk fence: %s\n", why.c_str() );
	return why;
}

const Stat & last()
{
	return stat();
}

void captureNext( std::vector<std::uint8_t> * out )
{
	drain();  // the worker reads capture in vkPart
	ch().capture = out;
}

void shutdown()
{
	tone().deferred = false;  // lane VKPOST2: a deferred pass is dropped with its frame
	if ( ch().parent || ch().child )
		dropAll( !ch().native && gl().ok );
	if ( view().glCtx || view().native ) {
		drain();
		vk().vkDeviceWaitIdle( vk().dev );
		dropView( !view().native && gl().ok && view().glCtx == gl().ctx );
	}
	// round 11: the tone frame and the crossing's semaphores (GL's names); the pipelines and the LUT stay with the device
	Tone & T = tone();
	if ( T.color || T.colorTex || T.glDone ) {
		drain();
		vk().vkDeviceWaitIdle( vk().dev );
		T.pending = false;
		for ( int i = 0; i < Tone::kToneRing; i++ ) T.pendingRing[i] = false;
		toneFrameFree( gl().ok && T.glCtx == gl().ctx );
		toneSemsDrop( gl().ok && T.semCtx == gl().ctx );
	}
	csmDrop();  // lane VKSHADOW1: the cascades' layer views go before the shared arrays they view
	lampDrop();  // lane VKLAMP1: the lamp cubes' layer views go before the shared cube array
	objDrop();  // lane VKOBJ1: the prepass framebuffer goes before the shared depth it holds
	fogDrop();  // lane VKFAR2: the integrate's set goes before the shared volumes it views
	fgPaintDrop();  // lane VKGROUND7: the paint's framebuffers go before its shared scratch and blocks
	objBlPipeFree();  // lane VKOBJ4: the bl twins' pipelines (their layouts name the table's)
	WwVkPresent::edOvlFree();  // Wave 150B: pure-Vulkan 3D editor overlays
	WwVkPresent::pickFree();   // Wave 150B.2: pure-Vulkan R32_UINT picking
	WwVkPresent::directFree(); // Wave 150C: pure-Vulkan direct mesh/tex/scene renderer
	WwVkPresent::directPathTraceFree(); // Wave 164C: pure-Vulkan 1.2 progressive path tracer
	ddgiFreeAll();  // lane VKFAR3: the DDGI atlas imports (bakert keeps its own buffer)
	blFree();  // lane VKOBJ2: the bindless table's set and samplers (it holds the shared targets' views)
	// lane VKSHARE1: the keyed shared targets (their owners see sharedTargetIs false and make GL's own again)
	if ( !shareds().empty() ) {
		drain();
		vk().vkDeviceWaitIdle( vk().dev );
		for ( auto & kv : shareds() )
			sharedFree( kv.second, !view().native && gl().ok && kv.second.glCtx && kv.second.glCtx == gl().ctx );
		shareds().clear();
		sharedStat().mb = 0.0;
		sharedGen()++;
	}
	// lane VKOBJ3: the texture cache's BC twins keep their GL names (the cache deletes them); farCardsFree frees the rest
	if ( const int ot = objTexFree() )
		std::fprintf( stderr, "vk objtex: shutdown, %d cache twins handed to farCardsFree (GL names kept)\n", ot );
	farCardsFree( gl().ok );  // lane VKFAR1 round 2: the far cards' twins
	farDotsFree();            // Wave 303: release FarDots pipelines/buffers/descriptors (fixes VUID-01026)
	// the temporal AA's crossing semaphores (GL's names); its pipelines stay with the device
	Taa & A = taa();
	if ( A.glDone || A.pending ) {
		drain();
		vk().vkDeviceWaitIdle( vk().dev );
		A.pending = false;
		taaSemsDrop( gl().ok && A.semCtx == gl().ctx );
	}
	lightDrop();  // lane VKLIGHT1: AO / contact / SSGI images, pipelines and semaphores
	skyDrop();  // lane VKSKY1: the sky's crossing semaphores and framebuffer
	ssrDrop();  // lane VKLIGHT2: the reflections' crossing semaphores
	fxDrop();   // lane VKAIR1: the air's and the clouds' crossing semaphores and framebuffers
	nativeRingDrop();
	waterDrop();  // lane VKWATER3: the water draw's buffers (GL's names); pipelines and samplers stay with the device
	underDrop();  // lane VKWATER4 (L7): the underwater draw's framebuffer, depth view and host buffer
	objVelDrop();  // lane VKOBJ12: the TAA inputs' step 3 framebuffer and host buffers
	camVelDrop();  // lane VKOBJ18: the TAA inputs' step 2 framebuffer and host buffers
	flyBakeDrop();  // lane VKCLOUD5: the fly bake's slice views and framebuffers
}

bool viewBegin( int w, int h, int samples, GlProc gp, std::string & why )
{
	View & V = view();
	V.cur = -1;
	if ( w < 1 || h < 1 ) {
		why = "the window has no area";
		return false;
	}
	samples = std::max( samples, 1 );
	if ( !glCurrent( gp, why ) || !makeDevice( why ) )
		return false;
	Gl & g = gl();
	if ( !V.failWhy.empty() && V.failW == w && V.failH == h && V.failS == samples ) {
		why = V.failWhy;
		return false;
	}
	if ( V.native || V.w != w || V.h != h || V.samples != samples || !V.fbo || V.glCtx != g.ctx ) {
		if ( !makeView( w, h, samples, why ) ) {
			V.failWhy = why;
			V.failW = w;
			V.failH = h;
			V.failS = samples;
			return false;
		}
		V.failWhy.clear();
	}
	const int vs = int( V.frame++ % kViewSlots );
	ViewSlot & s = V.slot[vs];
	// the present that read this view last (kViewSlots frames back): submitted by the worker, then its fence
	if ( s.reader >= 0 ) {
		const double tw = nowMs();
		waitSlot( s.reader );
		Vk & v = vk();
		Slot & p = ch().slot[s.reader];
		const bool busy = p.pending && p.fence && v.vkGetFenceStatus( v.dev, p.fence ) != VK_SUCCESS;
		V.busy += busy ? 1 : 0;
		const bool done = fenceDone( p.fence, busy, "view", why );
		V.waitMs += nowMs() - tw;
		if ( !done )
			return false;  // s.reader kept: the next use of this slot waits again
		s.reader = -1;
	}
	const GLenum target = V.samples > 1 ? kTexture2DMs : kTexture2D;
	g.bindFramebuffer( kFramebuffer, V.fbo );
	g.framebufferTexture2D( kFramebuffer, kColorAttach0, target, s.colorTex, 0 );
	g.framebufferTexture2D( kFramebuffer, kDepthStencilAttach, target, s.dsTex, 0 );
	s.resolved = false;
	V.cur = vs;
	V.lastSlot = vs;
	return true;
}

struct FrameGpuTimer
{
	VkQueryPool pool = VK_NULL_HANDLE;
	VkCommandBuffer startCmd[kViewSlots] = {};
	VkFence startFence[kViewSlots] = {};
	bool startPending[kViewSlots] = {};
	bool started[kViewSlots] = {};
	bool pending[kViewSlots] = {};
	bool broken = false;
	std::atomic<double> lastMs { -1.0 };
};

FrameGpuTimer & frameGpuTimer()
{
	static FrameGpuTimer s;
	return s;
}

bool frameGpuBeginWorker( void * arg, std::string & )
{
	const int vs = *static_cast<const int *>( arg );
	if ( vs < 0 || vs >= kViewSlots )
		return false;
	Vk & v = vk();
	FrameGpuTimer & T = frameGpuTimer();
	if ( T.broken || !v.dev || !v.pool || v.tsPeriod <= 0.0f
		|| !v.vkCreateQueryPool || !v.vkCmdResetQueryPool || !v.vkCmdWriteTimestamp || !v.vkGetQueryPoolResults )
		return false;
	if ( !T.pool ) {
		VkQueryPoolCreateInfo qi { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
		qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
		qi.queryCount = std::uint32_t( kViewSlots * 2 );
		if ( v.vkCreateQueryPool( v.dev, &qi, nullptr, &T.pool ) != VK_SUCCESS ) {
			T.broken = true;
			return false;
		}
		VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
		cai.commandPool = v.pool;
		cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cai.commandBufferCount = std::uint32_t( kViewSlots );
		if ( v.vkAllocateCommandBuffers( v.dev, &cai, T.startCmd ) != VK_SUCCESS ) {
			T.broken = true;
			return false;
		}
		VkFenceCreateInfo fci { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		for ( int i = 0; i < kViewSlots; i++ ) {
			if ( v.vkCreateFence( v.dev, &fci, nullptr, &T.startFence[i] ) != VK_SUCCESS ) {
				T.broken = true;
				return false;
			}
		}
	}
	if ( T.startPending[vs] ) {
		v.vkWaitForFences( v.dev, 1, &T.startFence[vs], VK_TRUE, 1000000000ull );
		v.vkResetFences( v.dev, 1, &T.startFence[vs] );
		T.startPending[vs] = false;
	}
	if ( T.pending[vs] ) {
		std::uint64_t t[2] = {};
		if ( v.vkGetQueryPoolResults( v.dev, T.pool, std::uint32_t( vs * 2 ), 2, sizeof( t ), t, sizeof( t[0] ),
				VK_QUERY_RESULT_64_BIT ) == VK_SUCCESS && t[1] >= t[0] ) {
			const double ms = double( t[1] - t[0] ) * double( v.tsPeriod ) * 1e-6;
			if ( ms >= 0.0 && ms < 10000.0 )
				T.lastMs.store( ms, std::memory_order_relaxed );
		}
		T.pending[vs] = false;
	}
	VkCommandBuffer cmd = T.startCmd[vs];
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( cmd, &bi ) != VK_SUCCESS )
		return false;
	v.vkCmdResetQueryPool( cmd, T.pool, std::uint32_t( vs * 2 ), 2 );
	v.vkCmdWriteTimestamp( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, T.pool, std::uint32_t( vs * 2 ) );
	if ( v.vkEndCommandBuffer( cmd ) != VK_SUCCESS )
		return false;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, T.startFence[vs] ) != VK_SUCCESS )
		return false;
	T.startPending[vs] = true;
	T.started[vs] = true;
	return true;
}

bool viewBeginNative( int w, int h, int samples, std::string & why )
{
	View & V = view();
	V.cur = -1;
	if ( w < 1 || h < 1 ) {
		why = "the window has no area";
		return false;
	}
	samples = std::max( samples, 1 );
	if ( !makeDevice( why, true ) )
		return false;
	if ( !V.failWhy.empty() && V.failW == w && V.failH == h && V.failS == samples ) {
		why = V.failWhy;
		return false;
	}
	if ( !V.native || V.w != w || V.h != h || V.samples != samples || !V.slot[0].color ) {
		if ( !makeViewNative( w, h, samples, why ) ) {
			V.failWhy = why;
			V.failW = w;
			V.failH = h;
			V.failS = samples;
			return false;
		}
		V.failWhy.clear();
	}
	const int vs = int( V.frame++ % kViewSlots );
	ViewSlot & s = V.slot[vs];
	if ( s.reader >= 0 ) {
		const double tw = nowMs();
		waitSlot( s.reader );
		Vk & v = vk();
		Slot & p = ch().slot[s.reader];
		const bool busy = p.pending && p.fence && v.vkGetFenceStatus( v.dev, p.fence ) != VK_SUCCESS;
		V.busy += busy ? 1 : 0;
		const bool done = fenceDone( p.fence, busy, "view native", why );
		V.waitMs += nowMs() - tw;
		if ( !done )
			return false;
		s.reader = -1;
	}
	s.resolved = false;
	V.cur = vs;
	V.lastSlot = vs;
	if ( vk().tsPeriod > 0.0f && !frameGpuTimer().broken ) {
		int slotArg = vs;
		std::string tsWhy;
		onWorker( frameGpuBeginWorker, &slotArg, tsWhy );
	}
	return true;
}

double lastFrameGpuMs()
{
	return frameGpuTimer().lastMs.load( std::memory_order_relaxed );
}

bool viewIsNative()
{
	return view().native;
}

int viewSamples()
{
	return std::max( view().samples, 1 );
}

bool viewSize( int & w, int & h )
{
	const View & V = view();
	w = V.w;
	h = V.h;
	return V.w > 0 && V.h > 0;
}

bool readViewFrame( std::vector<std::uint8_t> & rgbaOut, int & wOut, int & hOut, std::string & why )
{
	rgbaOut.clear();
	wOut = hOut = 0;
	Vk & v = vk();
	View & V = view();
	if ( !v.ok || V.w < 1 || V.h < 1 ) {
		why = "no active Vulkan view";
		return false;
	}
	const bool midFrame = V.cur >= 0;
	const int vs = midFrame ? V.cur : V.lastSlot;
	if ( vs < 0 || vs >= kViewSlots || !V.slot[vs].color ) {
		why = "no drawn Vulkan view slot";
		return false;
	}
	if ( midFrame ) {
		toneFlush( nullptr );
		if ( !V.native ) {
			Gl & g = gl();
			if ( g.ok && reinterpret_cast<void *>( wglGetCurrentContext() ) == g.ctx ) {
				if ( g.finish )
					g.finish();
				else if ( g.flush )
					g.flush();
			}
		}
	}
	drain();
	v.vkDeviceWaitIdle( v.dev );

	const int w = V.w, h = V.h;
	const ViewSlot & vw = V.slot[vs];
	// Post-present: if vkPart() submitted the resolved + HUD-blended RGBA8 image into the present ring slot, read it directly.
	VkImage srcImg = VK_NULL_HANDLE;
	bool needResolve = false;
	if ( !midFrame && vw.resolved && vw.reader >= 0 && vw.reader < kSlots ) {
		const Chain & c = ch();
		if ( c.w == w && c.h == h && c.slot[vw.reader].img )
			srcImg = c.slot[vw.reader].img;
	}
	if ( !srcImg ) {
		srcImg = vw.color;
		needResolve = V.samples > 1;
	}

	const VkDeviceSize bytes = VkDeviceSize( w ) * VkDeviceSize( h ) * 4;
	VkImage tmpImg = VK_NULL_HANDLE;
	VkDeviceMemory tmpMem = VK_NULL_HANDLE;
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory bufMem = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	auto cleanup = [&]() {
		if ( fence )
			v.vkDestroyFence( v.dev, fence, nullptr );
		if ( cmd )
			v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
		if ( buf )
			v.vkDestroyBuffer( v.dev, buf, nullptr );
		if ( bufMem )
			v.vkFreeMemory( v.dev, bufMem, nullptr );
		if ( tmpImg )
			v.vkDestroyImage( v.dev, tmpImg, nullptr );
		if ( tmpMem )
			v.vkFreeMemory( v.dev, tmpMem, nullptr );
	};

	if ( needResolve ) {
		VkImageCreateInfo ici { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = VK_FORMAT_R8G8B8A8_UNORM;
		ici.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		if ( v.vkCreateImage( v.dev, &ici, nullptr, &tmpImg ) != VK_SUCCESS ) {
			cleanup();
			why = "vkCreateImage (readViewFrame resolve) failed";
			return false;
		}
		VkMemoryRequirements mr {};
		v.vkGetImageMemoryRequirements( v.dev, tmpImg, &mr );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = mr.size;
		ai.memoryTypeIndex = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
		if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &tmpMem ) != VK_SUCCESS
			|| v.vkBindImageMemory( v.dev, tmpImg, tmpMem, 0 ) != VK_SUCCESS ) {
			cleanup();
			why = "device memory (readViewFrame resolve) failed";
			return false;
		}
	}

	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = bytes;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if ( v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) != VK_SUCCESS ) {
		cleanup();
		why = "vkCreateBuffer (readViewFrame staging) failed";
		return false;
	}
	VkMemoryRequirements bmr {};
	v.vkGetBufferMemoryRequirements( v.dev, buf, &bmr );
	VkMemoryAllocateInfo bai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	bai.allocationSize = bmr.size;
	bai.memoryTypeIndex = memType( bmr.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT );
	if ( bai.memoryTypeIndex == UINT32_MAX )
		bai.memoryTypeIndex = memType( bmr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
	if ( bai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &bai, nullptr, &bufMem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, buf, bufMem, 0 ) != VK_SUCCESS ) {
		cleanup();
		why = "host-visible staging memory (readViewFrame) failed";
		return false;
	}

	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) != VK_SUCCESS || v.vkCreateFence( v.dev, &fi, nullptr, &fence ) != VK_SUCCESS ) {
		cleanup();
		why = "command buffer / fence (readViewFrame) failed";
		return false;
	}

	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( cmd, &bi );
	VkImage copySrc = srcImg;
	VkImageLayout copySrcLayout = VK_IMAGE_LAYOUT_GENERAL;
	if ( needResolve ) {
		VkImageMemoryBarrier b[2] = { { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }, { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER } };
		b[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		b[0].oldLayout = b[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b[0].srcQueueFamilyIndex = b[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b[0].image = srcImg;
		b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b[1].srcAccessMask = 0;
		b[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b[1].srcQueueFamilyIndex = b[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b[1].image = tmpImg;
		b[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b );
		VkImageResolve rs {};
		rs.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		rs.dstSubresource = rs.srcSubresource;
		rs.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
		v.vkCmdResolveImage( cmd, srcImg, VK_IMAGE_LAYOUT_GENERAL, tmpImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rs );
		VkImageMemoryBarrier t { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		t.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		t.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		t.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		t.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		t.srcQueueFamilyIndex = t.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		t.image = tmpImg;
		t.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &t );
		copySrc = tmpImg;
		copySrcLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	} else {
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		b.oldLayout = b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = srcImg;
		b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
	}
	VkBufferImageCopy cp {};
	cp.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	cp.imageExtent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	v.vkCmdCopyImageToBuffer( cmd, copySrc, copySrcLayout, buf, 1, &cp );
	v.vkEndCommandBuffer( cmd );

	if ( !oneShot( cmd, fence ) ) {
		cleanup();
		why = "oneShot submit (readViewFrame) failed";
		return false;
	}

	void * mapped = nullptr;
	if ( v.vkMapMemory( v.dev, bufMem, 0, bytes, 0, &mapped ) != VK_SUCCESS || !mapped ) {
		cleanup();
		why = "vkMapMemory (readViewFrame) failed";
		return false;
	}
	// Flip rows vertically: view slot row 0 is bottom (GL orientation), caller expects top-row-first RGBA8.
	rgbaOut.resize( static_cast<std::size_t>( bytes ) );
	const std::size_t rowBytes = static_cast<std::size_t>( w ) * 4;
	const auto * srcRows = static_cast<const std::uint8_t *>( mapped );
	for ( int y = 0; y < h; y++ )
		std::memcpy( rgbaOut.data() + static_cast<std::size_t>( h - 1 - y ) * rowBytes,
			srcRows + static_cast<std::size_t>( y ) * rowBytes, rowBytes );
	v.vkUnmapMemory( v.dev, bufMem );
	cleanup();
	wOut = w;
	hOut = h;
	return true;
}

unsigned viewFbo()
{
	return view().cur >= 0 ? view().fbo : 0u;
}

bool viewRescue()
{
	toneFlush( nullptr );  // lane VKPOST2: a deferred tone pass goes before the view is read
	View & V = view();
	Gl & g = gl();
	if ( V.cur < 0 || !V.fbo || !g.ok )
		return false;
	V.cur = -1;
	g.disable( kScissorTest );
	g.bindFramebuffer( kReadFb, V.fbo );
	g.bindFramebuffer( kDrawFb, 0 );
	g.blitFramebuffer( 0, 0, V.w, V.h, 0, 0, V.w, V.h, kColorBit, kNearest );
	g.bindFramebuffer( kFramebuffer, 0 );
	return true;
}

ViewStat takeViewStat()
{
	View & V = view();
	ViewStat s;
	s.on = V.fbo != 0 || V.native;
	s.w = V.w;
	s.h = V.h;
	s.samples = V.samples;
	s.views = kViewSlots;
	s.mb = V.mb;
	s.makeMs = V.makeMs;
	s.busy = V.busy;
	s.waitMs = V.waitMs;
	s.why = V.failWhy;
	V.busy = 0;
	V.waitMs = 0.0;
	return s;
}

void viewDrop()
{
	View & V = view();
	if ( !V.glCtx && !V.native )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	{
		FrameGpuTimer & T = frameGpuTimer();
		for ( int i = 0; i < kViewSlots; i++ ) {
			T.started[i] = false;
			T.pending[i] = false;
		}
	}
	dropView( !V.native && gl().ok && V.glCtx == gl().ctx );
}

bool toneFrame( int w, int h, int samples, unsigned & color, unsigned & ds, std::string & why )
{
	Tone & T = tone();
	Gl & g = gl();
	Vk & v = vk();
	color = ds = 0;
	if ( !v.ok || !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) {
		why = "the present device or GL's entry points are not ready (the view is not on Vulkan in this context)";
		return false;
	}
	if ( T.broken ) {
		why = T.brokenWhy;
		return false;
	}
	samples = std::max( samples, 1 );
	if ( samples < 2 ) {
		why = "1 sample: the pass reads the frame as Texture2DMS (a multisample image only)";
		return false;
	}
	if ( samples > 1 && !g.texStorageMem2DMultisample ) {
		why = "no glTexStorageMem2DMultisampleEXT";
		return false;
	}
	drain();  // the first fills below are submits; the queue is the worker's
	v.vkDeviceWaitIdle( v.dev );
	T.pending = false;
	for ( int i = 0; i < Tone::kToneRing; i++ ) T.pendingRing[i] = false;
	toneFrameFree( T.glCtx == g.ctx );
	if ( !toneStatic( why ) || !toneSems( why ) )
		return false;
	T.glCtx = g.ctx;
	if ( !makeShared( T.color, T.colorMem, T.colorTex, T.colorObj, VK_FORMAT_R16G16B16A16_SFLOAT, kRgba16f, samples, w, h, false, T.frameMb, why )
		|| !makeShared( T.ds, T.dsMem, T.dsTex, T.dsObj, VK_FORMAT_D24_UNORM_S8_UINT, kDepth24Stencil8, samples, w, h, true, T.frameMb, why ) ) {
		toneFrameFree( true );
		return false;
	}
	// the stencil as GL's cell_hdr.frag reads it (usampler2DMS), and the pass's two views of the frame
	GLint was = 0;
	g.getIntegerv( kTexBinding2DMs, &was );
	g.bindTexture( kTexture2DMs, T.dsTex );
	g.texParameteri( kTexture2DMs, kDsTexMode, GLint( kStencilIndex ) );
	g.bindTexture( kTexture2DMs, GLuint( was ) );
	T.colorView = imageView( T.color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	T.stencilView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_STENCIL_BIT );
	const GLenum err = g.getError();
	T.dsView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
	T.depthView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT );
	if ( !T.colorView || !T.stencilView || !T.dsView || !T.depthView || err != 0 ) {
		why = "the tone frame's views / stencil mode failed (GL error " + std::to_string( err ) + ")";
		toneFrameFree( true );
		return false;
	}
	T.w = w;
	T.h = h;
	T.samples = samples;
	T.descDirty = true;
	toneShare( true );  // lane VKOBJ4 open item 3: the cell runs on Vulkan draw into this frame
	sharedGen()++;  // lane VKWATER4: a view kept of the frame (vkunder's msView) is keyed on it, the image handle can come back
	color = T.colorTex;
	ds = T.dsTex;
	return true;
}

bool toneFrameNative( int w, int h, int samples, std::string & why )
{
	Tone & T = tone();
	Vk & v = vk();
	if ( !v.ok ) {
		why = "the present device is not ready (native toneFrame)";
		return false;
	}
	if ( T.broken ) {
		why = T.brokenWhy;
		return false;
	}
	samples = std::max( samples, 1 );
	if ( w < 1 || h < 1 ) {
		why = "native toneFrame: empty size";
		return false;
	}
	if ( T.native && T.color && T.ds && T.colorView && T.dsView && T.w == w && T.h == h && T.samples == samples )
		return true;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	T.pending = false;
	for ( int i = 0; i < Tone::kToneRing; i++ ) T.pendingRing[i] = false;
	toneFrameFree( !T.native && gl().ok && T.glCtx == gl().ctx );
	if ( !toneStatic( why ) )
		return false;
	T.native = true;
	T.glCtx = nullptr;
	if ( !makeImageNative( T.color, T.colorMem, VK_FORMAT_R32G32B32A32_SFLOAT, samples, w, h, false, T.frameMb, why )
		|| !makeImageNative( T.ds, T.dsMem, v.nativeDsFmt, samples, w, h, true, T.frameMb, why ) ) {
		toneFrameFree( false );
		return false;
	}
	T.colorView = imageView( T.color, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	T.stencilView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, v.nativeDsFmt, VK_IMAGE_ASPECT_STENCIL_BIT );
	T.dsView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, v.nativeDsFmt, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT );
	T.depthView = imageView( T.ds, VK_IMAGE_VIEW_TYPE_2D, v.nativeDsFmt, VK_IMAGE_ASPECT_DEPTH_BIT );
	if ( !T.colorView || !T.stencilView || !T.dsView || !T.depthView ) {
		why = "native toneFrame views failed";
		toneFrameFree( false );
		return false;
	}
	T.w = w;
	T.h = h;
	T.samples = samples;
	T.descDirty = true;
	toneShare( true );
	sharedGen()++;
	return true;
}

bool toneFrameIsNative()
{
	const Tone & T = tone();
	return T.native && view().native && T.color != VK_NULL_HANDLE && T.colorView != VK_NULL_HANDLE;
}

std::uintptr_t toneFrameColorKey()
{
	return reinterpret_cast<std::uintptr_t>( &kToneShareColor );
}

std::uintptr_t toneFrameDsKey()
{
	return reinterpret_cast<std::uintptr_t>( &kToneShareDs );
}

bool toneFrameClearNative( const float rgba[4], float depth, std::uint32_t stencil, std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	if ( !T.native || !T.color || !T.ds ) {
		why = "no native toneFrame to clear";
		return false;
	}
	if ( !v.vkCmdClearColorImage || !v.vkCmdClearDepthStencilImage ) {
		why = "missing vkCmdClear* entry points";
		return false;
	}
	return nativeAsync( [&]( VkCommandBuffer cmd ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		VkClearColorValue cc {};
		if ( rgba )
			std::memcpy( cc.float32, rgba, 16 );
		const VkImageSubresourceRange cr { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		v.vkCmdClearColorImage( cmd, T.color, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &cr );
		const float revDepth = ( depth == 1.0f ) ? 0.0f : depth;
		const VkClearDepthStencilValue ds { revDepth, stencil };
		const VkImageSubresourceRange dr { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 };
		v.vkCmdClearDepthStencilImage( cmd, T.ds, VK_IMAGE_LAYOUT_GENERAL, &ds, 1, &dr );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		return true;
	}, why );
}

bool toneFrameCopyDepthToViewNative( std::string & why )
{
	Vk & v = vk();
	Tone & T = tone();
	View & V = view();
	if ( !T.native || !T.ds || !V.native || V.cur < 0 || !V.slot[V.cur].ds ) {
		why = "no native toneFrame or active native view slot for depth copy";
		return false;
	}
	if ( T.w != V.w || T.h != V.h || T.samples != V.samples ) {
		why = "native toneFrame depth size/samples mismatch with view";
		return false;
	}
	VkImage dstDs = V.slot[V.cur].ds;
	return nativeAsync( [&]( VkCommandBuffer cmd ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		VkImageCopy cp {};
		cp.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 };
		cp.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 };
		cp.extent = { std::uint32_t( T.w ), std::uint32_t( T.h ), 1 };
		v.vkCmdCopyImage( cmd, T.ds, VK_IMAGE_LAYOUT_GENERAL, dstDs, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		return true;
	}, why );
}

bool toneFrameIs( unsigned color )
{
	const Tone & T = tone();
	if ( T.native && view().native )
		return T.color != VK_NULL_HANDLE && T.colorView != VK_NULL_HANDLE;
	return color && T.colorTex == color && T.glCtx == gl().ctx;
}

bool toneFrameSize( int & w, int & h )
{
	const Tone & T = tone();
	const bool live = ( T.native && view().native ) ? ( T.color != VK_NULL_HANDLE ) : ( T.colorTex && T.glCtx == gl().ctx );
	w = live ? T.w : 0;
	h = live ? T.h : 0;
	return live;
}

void toneFrameDrop()
{
	Tone & T = tone();
	T.deferred = false;  // lane VKPOST2: the frame it would draw from goes
	if ( !T.color && !T.colorTex )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	T.pending = false;
	for ( int i = 0; i < Tone::kToneRing; i++ ) T.pendingRing[i] = false;
	toneFrameFree( !T.native && gl().ok && T.glCtx == gl().ctx );
}

bool sharedTarget( std::uintptr_t key, int type, int w, int h, int d, unsigned glFmt, unsigned & tex, std::string & why, int levels,
	int samples )
{
	Gl & g = gl();
	Vk & v = vk();
	SharedStat & st = sharedStat();
	tex = 0;
	auto fail = [&]( const std::string & r ) {
		why = r;
		st.fails++;
		st.failWhy = r;
		return false;
	};
	if ( !v.ok || !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) )
		return fail( "the present device or GL's entry points are not ready in this context" );
	if ( w < 1 || h < 1 || type < 0 || type > 3 || ( type == 3 && w != h ) )
		return fail( "a shared target of size " + std::to_string( w ) + "x" + std::to_string( h ) + " type " + std::to_string( type ) );
	bool depth = false;
	const VkFormat fmt = vkFormatOf( GLenum( glFmt ), depth );
	if ( fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no shared twin" );
	d = type == 0 ? 1 : std::max( d, 1 );
	samples = std::max( samples, 1 );
	if ( samples > 1 && type != 0 )
		return fail( "a multisample shared target is 2D only" );
	if ( type == 3 && d % 6 )  // L8 term 5: the lamps' D16 cubes; lane VKFAR17: colour too (the probe relight's rpAlb / rpNd)
		return fail( "a shared cube array is six layers a cube (" + std::to_string( d ) + " layers)" );
	levels = depth || samples > 1 ? 1 : std::max( levels, 1 );
	auto it = shareds().find( key );
	if ( it != shareds().end() ) {
		Shared & s = it->second;
		if ( s.glCtx == g.ctx && s.type == type && s.w == w && s.h == h && s.d == d && s.glFmt == glFmt && s.levels == levels
			&& s.samples == samples ) {
			tex = s.tex;
			return true;
		}
	}
	drain();  // the first layout change below is a submit; the queue is the worker's
	v.vkDeviceWaitIdle( v.dev );
	if ( it != shareds().end() ) {
		WwVkPresent::directFbsDrop();
		st.mb -= it->second.mb;
		sharedFree( it->second, it->second.glCtx == g.ctx );
		shareds().erase( it );
		st.dropped++;
	}
	Shared s;
	const VkImageType vt = type == 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	const int layers = type >= 2 ? d : 1;  // lane VKOBJ4: type 3 = a cube array of d layers, 6 a cube (farTwin's count)
	if ( !makeShared( s.img, s.mem, s.tex, s.obj, fmt, GLenum( glFmt ), samples, w, h, depth, s.mb, why, vt, type == 1 ? d : 1, layers, levels,
			type == 3, &s.slices ) ) {
		sharedFree( s, true );
		return fail( why );
	}
	const VkImageViewType viewType = type == 1 ? VK_IMAGE_VIEW_TYPE_3D : type == 2 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
		: type == 3 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	s.view = imageView( s.img, viewType, fmt, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( levels ),
		std::uint32_t( layers ) );
	if ( !s.view ) {
		sharedFree( s, true );
		return fail( "a shared target's image view failed" );
	}
	if ( fmt == VK_FORMAT_D24_UNORM_S8_UINT || fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ) {
		s.attView = imageView( s.img, viewType, fmt, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1, std::uint32_t( layers ) );
		if ( !s.attView ) {
			sharedFree( s, true );
			return fail( "a shared target's depth / stencil view failed" );
		}
	}
	s.glCtx = g.ctx;
	s.type = type;
	s.w = w;
	s.h = h;
	s.d = d;
	s.levels = levels;
	s.samples = samples;
	s.glFmt = GLenum( glFmt );
	s.fmt = fmt;
	st.made++;
	st.mb += s.mb;
	tex = s.tex;
	shareds()[key] = s;
	sharedGen()++;
	return true;
}

bool sharedTargetNative( std::uintptr_t key, int type, int w, int h, int d, unsigned glFmt, std::string & why, int levels, int samples )
{
	Vk & v = vk();
	SharedStat & st = sharedStat();
	auto fail = [&]( const std::string & r ) {
		why = r;
		st.fails++;
		st.failWhy = r;
		return false;
	};
	if ( !v.ok )
		return fail( "the present device is not ready (native shared target)" );
	if ( w < 1 || h < 1 || type < 0 || type > 4 || ( ( type == 3 || type == 4 ) && w != h ) )
		return fail( "a native shared target of size " + std::to_string( w ) + "x" + std::to_string( h ) + " type " + std::to_string( type ) );
	bool depth = false;
	VkFormat fmt = vkFormatOf( GLenum( glFmt ), depth );
	if ( fmt == VK_FORMAT_D24_UNORM_S8_UINT )
		fmt = v.nativeDsFmt;
	if ( fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no native shared target" );
	d = type == 0 ? 1 : type == 4 ? 6 : std::max( d, 1 );
	samples = std::max( samples, 1 );
	if ( samples > 1 && type != 0 )
		return fail( "a multisample native shared target is 2D only" );
	if ( type == 3 && d % 6 )
		return fail( "a native cube array is six layers a cube (" + std::to_string( d ) + " layers)" );
	levels = depth || samples > 1 ? 1 : std::max( levels, 1 );
	auto it = shareds().find( key );
	if ( it != shareds().end() ) {
		Shared & s = it->second;
		if ( !s.borrowed && s.glCtx == nullptr && s.tex == 0 && s.type == type && s.w == w && s.h == h && s.d == d
			&& s.glFmt == glFmt && s.levels == levels && s.samples == samples )
			return true;
	}
	drain();
	v.vkDeviceWaitIdle( v.dev );
	if ( it != shareds().end() ) {
		WwVkPresent::directFbsDrop();
		st.mb -= it->second.mb;
		sharedFree( it->second, !view().native && gl().ok && it->second.glCtx && it->second.glCtx == gl().ctx );
		shareds().erase( it );
		st.dropped++;
	}
	Shared s;
	const VkImageType imgType = type == 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
	const int layers = type >= 2 ? d : 1;
	const bool cube = ( type == 3 || type == 4 );
	if ( !makeImageNativeEx( s.img, s.mem, fmt, samples, w, h, type == 1 ? d : 1, layers, levels, imgType, depth, cube, &s.slices, s.mb, why ) ) {
		sharedFree( s, false );
		return fail( why );
	}
	const VkImageViewType viewType = type == 1 ? VK_IMAGE_VIEW_TYPE_3D : type == 2 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
		: type == 3 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : type == 4 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
	s.view = imageView( s.img, viewType, fmt, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( levels ),
		std::uint32_t( layers ) );
	if ( !s.view ) {
		sharedFree( s, false );
		return fail( "a native shared target's image view failed" );
	}
	if ( vkFormatHasStencil( fmt ) ) {
		s.attView = imageView( s.img, viewType, fmt, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 1, std::uint32_t( layers ) );
		if ( !s.attView ) {
			sharedFree( s, false );
			return fail( "a native shared target's depth/stencil view failed" );
		}
	}
	s.glCtx = nullptr;
	s.tex = 0;
	s.type = type;
	s.w = w;
	s.h = h;
	s.d = d;
	s.levels = levels;
	s.samples = samples;
	s.glFmt = GLenum( glFmt );
	s.fmt = fmt;
	st.made++;
	st.mb += s.mb;
	shareds()[key] = s;
	sharedGen()++;
	return true;
}

bool sharedUploadSubNative( std::uintptr_t key, int level, int x, int y, int z, int w, int h, int d,
	const void * data, std::size_t bytes, std::string & why )
{
	Vk & v = vk();
	const Shared * s = sharedFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native shared target of that key";
		return false;
	}
	if ( !data || !bytes || w < 1 || h < 1 || d < 1 || level < 0 || level >= s->levels ) {
		why = "sharedUploadSubNative: invalid rect or level";
		return false;
	}
	bool isDepth = false;
	vkFormatOf( s->glFmt, isDepth );
	const std::size_t bpp = vkBytesPerTexel( s->fmt );
	const std::size_t need = std::size_t( w ) * std::size_t( h ) * std::size_t( d ) * bpp;
	if ( !bpp || bytes < need ) {
		why = "sharedUploadSubNative: unsupported format or short buffer";
		return false;
	}
	VkBuffer stg = VK_NULL_HANDLE;
	VkDeviceMemory stgMem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = VkDeviceSize( need );
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &stg ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, stg, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &stgMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, stg, stgMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, stgMem, 0, VkDeviceSize( need ), 0, &p ) == VK_SUCCESS && p != nullptr;
		if ( ok ) {
			std::memcpy( p, data, need );
			v.vkUnmapMemory( v.dev, stgMem );
		}
	}
	if ( ok ) {
		const VkImageAspectFlags aspect = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		ok = nativeOneShot( [&]( VkCommandBuffer cmd ) {
			VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
			pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
			VkBufferImageCopy c {};
			c.imageSubresource = { aspect, std::uint32_t( level ), std::uint32_t( s->type >= 2 ? z : 0 ),
				std::uint32_t( s->type >= 2 ? d : 1 ) };
			c.imageOffset = { x, y, s->type == 1 ? z : 0 };
			c.imageExtent = { std::uint32_t( w ), std::uint32_t( h ), std::uint32_t( s->type == 1 ? d : 1 ) };
			v.vkCmdCopyBufferToImage( cmd, stg, s->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c );
			VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
			return true;
		}, why );
	}
	if ( stg )
		v.vkDestroyBuffer( v.dev, stg, nullptr );
	if ( stgMem )
		v.vkFreeMemory( v.dev, stgMem, nullptr );
	if ( !ok && why.empty() )
		why = "sharedUploadSubNative failed";
	return ok;
}

bool sharedUploadNative( std::uintptr_t key, const void * data, std::size_t bytes, int mip, int zLayer, bool genMips, std::string & why )
{
	Vk & v = vk();
	const Shared * s = sharedFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native shared target of that key";
		return false;
	}
	if ( !data || !bytes || mip < 0 || mip >= s->levels ) {
		why = "sharedUploadNative: invalid data or mip";
		return false;
	}
	const int lw = std::max( s->w >> mip, 1 );
	const int lh = std::max( s->h >> mip, 1 );
	const int ldFull = s->type == 1 ? std::max( s->d >> mip, 1 ) : s->type >= 2 ? s->d : 1;
	const int zOff = zLayer >= 0 ? zLayer : 0;
	const int ld = zLayer >= 0 ? 1 : ldFull;
	if ( zOff < 0 || zOff + ld > ldFull ) {
		why = "sharedUploadNative: zLayer out of range";
		return false;
	}
	// 3D CPU 2x2x2 box mipgen (e.g. cloudinshare.h 128^3 R8 noise — avoids 3D BLIT_DST limitations)
	if ( genMips && mip == 0 && s->levels > 1 && s->type == 1 && zLayer < 0 ) {
		if ( s->fmt == VK_FORMAT_R8_UNORM || s->fmt == VK_FORMAT_R8G8B8A8_UNORM ) {
			const int ch = s->fmt == VK_FORMAT_R8_UNORM ? 1 : 4;
			const std::size_t n0 = std::size_t( lw ) * std::size_t( lh ) * std::size_t( ld ) * std::size_t( ch );
			if ( bytes < n0 ) {
				why = "sharedUploadNative (3D mips): short buffer";
				return false;
			}
			std::vector<std::vector<std::uint8_t>> mipsData( static_cast<std::size_t>( s->levels ) );
			mipsData[0].assign( static_cast<const std::uint8_t *>( data ), static_cast<const std::uint8_t *>( data ) + n0 );
			std::size_t totalBytes = ( n0 + 15u ) & ~std::size_t( 15u );
			int pw = lw, ph = lh, pd = ld;
			for ( int l = 1; l < s->levels; l++ ) {
				const int nw = std::max( pw >> 1, 1 ), nh = std::max( ph >> 1, 1 ), nd = std::max( pd >> 1, 1 );
				auto & dst = mipsData[std::size_t( l )];
				const auto & src = mipsData[std::size_t( l - 1 )];
				dst.resize( std::size_t( nw ) * std::size_t( nh ) * std::size_t( nd ) * std::size_t( ch ) );
				for ( int z = 0; z < nd; z++ ) {
					const int z0 = std::min( z * 2, pd - 1 ), z1 = std::min( z * 2 + 1, pd - 1 );
					for ( int y = 0; y < nh; y++ ) {
						const int y0 = std::min( y * 2, ph - 1 ), y1 = std::min( y * 2 + 1, ph - 1 );
						for ( int x = 0; x < nw; x++ ) {
							const int x0 = std::min( x * 2, pw - 1 ), x1 = std::min( x * 2 + 1, pw - 1 );
							for ( int c = 0; c < ch; c++ ) {
								auto at = [&]( int ix, int iy, int iz ) -> std::uint32_t {
									return src[( ( std::size_t( iz ) * std::size_t( ph ) + std::size_t( iy ) ) * std::size_t( pw ) + std::size_t( ix ) ) * std::size_t( ch ) + std::size_t( c )];
								};
								const std::uint32_t sum = at( x0, y0, z0 ) + at( x1, y0, z0 ) + at( x0, y1, z0 ) + at( x1, y1, z0 )
									+ at( x0, y0, z1 ) + at( x1, y0, z1 ) + at( x0, y1, z1 ) + at( x1, y1, z1 );
								dst[( ( std::size_t( z ) * std::size_t( nh ) + std::size_t( y ) ) * std::size_t( nw ) + std::size_t( x ) ) * std::size_t( ch ) + std::size_t( c )]
									= std::uint8_t( ( sum + 4u ) >> 3 );
							}
						}
					}
				}
				totalBytes += ( dst.size() + 15u ) & ~std::size_t( 15u );
				pw = nw; ph = nh; pd = nd;
			}
			VkBuffer stg = VK_NULL_HANDLE;
			VkDeviceMemory stgMem = VK_NULL_HANDLE;
			VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
			bci.size = VkDeviceSize( totalBytes );
			bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
			std::vector<VkBufferImageCopy> copies;
			bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &stg ) == VK_SUCCESS;
			if ( ok ) {
				VkMemoryRequirements br {};
				v.vkGetBufferMemoryRequirements( v.dev, stg, &br );
				VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
				ai.allocationSize = br.size;
				ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
				void * p = nullptr;
				ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &stgMem ) == VK_SUCCESS
					&& v.vkBindBufferMemory( v.dev, stg, stgMem, 0 ) == VK_SUCCESS
					&& v.vkMapMemory( v.dev, stgMem, 0, VkDeviceSize( totalBytes ), 0, &p ) == VK_SUCCESS && p != nullptr;
				if ( ok ) {
					std::size_t off = 0;
					for ( int l = 0; l < s->levels; l++ ) {
						const auto & m = mipsData[std::size_t( l )];
						std::memcpy( static_cast<std::uint8_t *>( p ) + off, m.data(), m.size() );
						VkBufferImageCopy c {};
						c.bufferOffset = VkDeviceSize( off );
						c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( l ), 0, 1 };
						c.imageExtent = { std::uint32_t( std::max( s->w >> l, 1 ) ), std::uint32_t( std::max( s->h >> l, 1 ) ),
							std::uint32_t( std::max( s->d >> l, 1 ) ) };
						copies.push_back( c );
						off += ( m.size() + 15u ) & ~std::size_t( 15u );
					}
					v.vkUnmapMemory( v.dev, stgMem );
				}
			}
			if ( ok ) {
				ok = nativeOneShot( [&]( VkCommandBuffer cmd ) {
					VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
					pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
					v.vkCmdCopyBufferToImage( cmd, stg, s->img, VK_IMAGE_LAYOUT_GENERAL, std::uint32_t( copies.size() ), copies.data() );
					VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
					v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
					return true;
				}, why );
			}
			if ( stg )
				v.vkDestroyBuffer( v.dev, stg, nullptr );
			if ( stgMem )
				v.vkFreeMemory( v.dev, stgMem, nullptr );
			return ok;
		}
	}
	if ( !sharedUploadSubNative( key, mip, 0, 0, zOff, lw, lh, ld, data, bytes, why ) )
		return false;
	if ( genMips && mip == 0 && s->levels > 1 && s->type != 1 ) {
		VkFormatProperties fp {};
		v.vkGetPhysicalDeviceFormatProperties( v.phys, s->fmt, &fp );
		if ( ( fp.optimalTilingFeatures & ( VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT ) )
			== ( VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT ) ) {
			const std::uint32_t baseLayer = std::uint32_t( s->type >= 2 ? zOff : 0 );
			const std::uint32_t layerCnt = std::uint32_t( s->type >= 2 ? ld : 1 );
			return nativeAsync( [&]( VkCommandBuffer cmd ) {
				int sw = lw, sh = lh;
				for ( int l = 1; l < s->levels; l++ ) {
					const int dw = std::max( sw >> 1, 1 ), dh = std::max( sh >> 1, 1 );
					VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
					mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
					v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
					VkImageBlit bl {};
					bl.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( l - 1 ), baseLayer, layerCnt };
					bl.srcOffsets[1] = { sw, sh, 1 };
					bl.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( l ), baseLayer, layerCnt };
					bl.dstOffsets[1] = { dw, dh, 1 };
					v.vkCmdBlitImage( cmd, s->img, VK_IMAGE_LAYOUT_GENERAL, s->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR );
					sw = dw; sh = dh;
				}
				VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
				post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
				return true;
			}, why );
		}
	}
	return true;
}

bool sharedClearNative( std::uintptr_t key, const float rgba[4], std::string & why )
{
	Vk & v = vk();
	const Shared * s = sharedFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native shared target of that key to clear";
		return false;
	}
	bool isDepth = false;
	vkFormatOf( s->glFmt, isDepth );
	const std::uint32_t layers = std::uint32_t( s->type >= 2 ? std::max( s->d, 1 ) : 1 );
	return nativeAsync( [&]( VkCommandBuffer cmd ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		if ( isDepth ) {
			const VkImageAspectFlags asp = vkFormatHasStencil( s->fmt )
				? VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) : VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT );
			const VkClearDepthStencilValue ds { rgba ? rgba[0] : 0.0f, rgba ? std::uint32_t( rgba[1] ) : 0u };
			const VkImageSubresourceRange r { asp, 0, std::uint32_t( std::max( s->levels, 1 ) ), 0, layers };
			v.vkCmdClearDepthStencilImage( cmd, s->img, VK_IMAGE_LAYOUT_GENERAL, &ds, 1, &r );
		} else {
			VkClearColorValue cc {};
			if ( rgba )
				std::memcpy( cc.float32, rgba, 16 );
			const VkImageSubresourceRange r { VK_IMAGE_ASPECT_COLOR_BIT, 0, std::uint32_t( std::max( s->levels, 1 ) ), 0, layers };
			v.vkCmdClearColorImage( cmd, s->img, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &r );
		}
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		return true;
	}, why );
}

bool sharedCopyNative( std::uintptr_t dstKey, int dstLevel, int dstLayer, int dstX, int dstY,
	std::uintptr_t srcKey, int srcLevel, int srcLayer, int srcX, int srcY, int w, int h,
	bool depthAspect, bool resolve, std::string & why )
{
	Vk & v = vk();
	View & V = view();
	if ( !v.ok || w < 1 || h < 1 ) {
		why = "sharedCopyNative: device not ready or empty rect";
		return false;
	}
	struct ImgRef
	{
		VkImage img = VK_NULL_HANDLE;
		VkImageView attView = VK_NULL_HANDLE;
		VkFormat fmt = VK_FORMAT_UNDEFINED;
		int w = 0, h = 0, samples = 1, levels = 1, layers = 1;
	};
	auto lookup = [&]( std::uintptr_t k, ImgRef & out ) -> bool {
		if ( k == 0 ) {
			if ( !V.native || V.cur < 0 )
				return false;
			ViewSlot & vs = V.slot[V.cur];
			out.img = depthAspect ? vs.ds : vs.color;
			out.attView = depthAspect ? vs.dsView : vs.colorView;
			out.fmt = depthAspect ? ( V.native ? v.nativeDsFmt : VK_FORMAT_D24_UNORM_S8_UINT ) : VK_FORMAT_R8G8B8A8_UNORM;
			out.w = V.w;
			out.h = V.h;
			out.samples = std::max( V.samples, 1 );
			out.levels = 1;
			out.layers = 1;
			return out.img != VK_NULL_HANDLE;
		}
		const Shared * s = sharedFind( k );
		if ( !s || !s->img )
			return false;
		out.img = s->img;
		out.attView = s->attView ? s->attView : s->view;
		out.fmt = s->fmt;
		out.w = s->w;
		out.h = s->h;
		out.samples = std::max( s->samples, 1 );
		out.levels = std::max( s->levels, 1 );
		out.layers = s->type >= 2 ? std::max( s->d, 1 ) : 1;
		return true;
	};
	ImgRef src, dst;
	if ( !lookup( srcKey, src ) || !lookup( dstKey, dst ) ) {
		why = "sharedCopyNative: missing source or destination target";
		return false;
	}
	( void ) resolve;
	// Strictly gate MSAA resolve on src.samples > 1 && dst.samples == 1 to satisfy VUID-03180 / VUID-00257 / VUID-00259
	const bool doResolve = ( src.samples > 1 && dst.samples == 1 );
	if ( doResolve && depthAspect ) {
		// Vulkan 1.2 core depth/stencil resolve (SAMPLE_ZERO matches glBlitFramebuffer GL_NEAREST)
		if ( !v.vkCreateRenderPass2 || !v.vkCmdBeginRenderPass2 || !v.vkCmdEndRenderPass2 ) {
			why = "sharedCopyNative: missing Vulkan 1.2 RenderPass2 for MSAA depth resolve";
			return false;
		}
		if ( !src.attView || !dst.attView ) {
			why = "sharedCopyNative: missing attachment views for MSAA depth resolve";
			return false;
		}
		if ( src.levels != 1 || src.layers != 1 ) {
			why = "sharedCopyNative: MSAA depth resolve requires single-mip single-layer source";
			return false;
		}
		const bool hasSt = vkFormatHasStencil( src.fmt ) && vkFormatHasStencil( dst.fmt );
		const bool sameSize = ( src.fmt == dst.fmt && src.w == dst.w && src.h == dst.h
			&& dst.levels == 1 && dst.layers == 1
			&& srcX == 0 && srcY == 0 && dstX == 0 && dstY == 0
			&& w == src.w && h == src.h && srcLevel == 0 && dstLevel == 0 && srcLayer == 0 && dstLayer == 0 );
		if ( !sameSize && src.fmt != dst.fmt ) {
			VkFormatProperties sfp {}, dfp {};
			v.vkGetPhysicalDeviceFormatProperties( v.phys, src.fmt, &sfp );
			v.vkGetPhysicalDeviceFormatProperties( v.phys, dst.fmt, &dfp );
			if ( !( sfp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT )
				|| !( dfp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT ) ) {
				why = "sharedCopyNative: mismatched depth formats cannot be blitted";
				return false;
			}
		}
		VkImage tmpImg = VK_NULL_HANDLE;
		VkDeviceMemory tmpMem = VK_NULL_HANDLE;
		VkImageView tmpAttView = VK_NULL_HANDLE;
		double tmpMb = 0.0;
		if ( !sameSize ) {
			if ( !makeImageNative( tmpImg, tmpMem, src.fmt, 1, src.w, src.h, true, tmpMb, why ) )
				return false;
			tmpAttView = imageView( tmpImg, VK_IMAGE_VIEW_TYPE_2D, src.fmt,
				vkFormatHasStencil( src.fmt ) ? VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT )
				: VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT ) );
			if ( !tmpAttView ) {
				v.vkDestroyImage( v.dev, tmpImg, nullptr );
				v.vkFreeMemory( v.dev, tmpMem, nullptr );
				why = "sharedCopyNative: tmp resolve depth view failed";
				return false;
			}
		}
		VkAttachmentDescription2 atts[2] = {};
		for ( int i = 0; i < 2; i++ )
			atts[i].sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
		atts[0].format = src.fmt;
		atts[0].samples = VkSampleCountFlagBits( src.samples );
		atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[0].stencilLoadOp = hasSt ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[0].stencilStoreOp = hasSt ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts[0].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		atts[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		atts[1].format = src.fmt;
		atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
		atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		atts[1].stencilStoreOp = hasSt ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		atts[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
		atts[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		VkAttachmentReference2 dsRef { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 0, VK_IMAGE_LAYOUT_GENERAL, 0 };
		VkAttachmentReference2 dsResRef { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 1, VK_IMAGE_LAYOUT_GENERAL, 0 };
		VkSubpassDescriptionDepthStencilResolve dsRes { VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE };
		dsRes.depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
		dsRes.stencilResolveMode = hasSt ? VK_RESOLVE_MODE_SAMPLE_ZERO_BIT : VK_RESOLVE_MODE_NONE;
		dsRes.pDepthStencilResolveAttachment = &dsResRef;
		VkSubpassDescription2 sub { VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2 };
		sub.pNext = &dsRes;
		sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sub.pDepthStencilAttachment = &dsRef;
		VkRenderPassCreateInfo2 rpci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2 };
		rpci.attachmentCount = 2;
		rpci.pAttachments = atts;
		rpci.subpassCount = 1;
		rpci.pSubpasses = &sub;
		VkRenderPass rp = VK_NULL_HANDLE;
		VkFramebuffer fb = VK_NULL_HANDLE;
		bool ok = v.vkCreateRenderPass2( v.dev, &rpci, nullptr, &rp ) == VK_SUCCESS;
		if ( ok ) {
			const VkImageView views[2] = { src.attView, sameSize ? dst.attView : tmpAttView };
			VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
			fci.renderPass = rp;
			fci.attachmentCount = 2;
			fci.pAttachments = views;
			fci.width = std::uint32_t( src.w );
			fci.height = std::uint32_t( src.h );
			fci.layers = 1;
			ok = v.vkCreateFramebuffer( v.dev, &fci, nullptr, &fb ) == VK_SUCCESS;
		}
		if ( ok ) {
			NativeRing::Deferred def {};
			def.fb = fb;
			def.rp = rp;
			def.iv = tmpAttView;
			def.img = tmpImg;
			def.mem = tmpMem;
			fb = VK_NULL_HANDLE;
			rp = VK_NULL_HANDLE;
			tmpAttView = VK_NULL_HANDLE;
			tmpImg = VK_NULL_HANDLE;
			tmpMem = VK_NULL_HANDLE;
			ok = nativeAsync( [&]( VkCommandBuffer cmd ) {
				VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
				pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
				pre.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
					VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
				VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
				rbi.renderPass = def.rp;
				rbi.framebuffer = def.fb;
				rbi.renderArea = { { 0, 0 }, { std::uint32_t( src.w ), std::uint32_t( src.h ) } };
				VkSubpassBeginInfo sbi { VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO, nullptr, VK_SUBPASS_CONTENTS_INLINE };
				VkSubpassEndInfo sei { VK_STRUCTURE_TYPE_SUBPASS_END_INFO };
				v.vkCmdBeginRenderPass2( cmd, &rbi, &sbi );
				v.vkCmdEndRenderPass2( cmd, &sei );
				if ( !sameSize ) {
					VkMemoryBarrier mid { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
					mid.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
					mid.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
					v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
						0, 1, &mid, 0, nullptr, 0, nullptr );
					if ( src.fmt == dst.fmt ) {
						VkImageCopy cp {};
						cp.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
						cp.srcOffset = { srcX, srcY, 0 };
						cp.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, std::uint32_t( dstLevel ), std::uint32_t( dstLayer ), 1 };
						cp.dstOffset = { dstX, dstY, 0 };
						cp.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
						v.vkCmdCopyImage( cmd, def.img, VK_IMAGE_LAYOUT_GENERAL, dst.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
					} else {
						VkImageBlit bl {};
						bl.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
						bl.srcOffsets[0] = { srcX, srcY, 0 };
						bl.srcOffsets[1] = { srcX + w, srcY + h, 1 };
						bl.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, std::uint32_t( dstLevel ), std::uint32_t( dstLayer ), 1 };
						bl.dstOffsets[0] = { dstX, dstY, 0 };
						bl.dstOffsets[1] = { dstX + w, dstY + h, 1 };
						v.vkCmdBlitImage( cmd, def.img, VK_IMAGE_LAYOUT_GENERAL, dst.img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_NEAREST );
					}
				}
				VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
				post.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
				post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
				return true;
			}, why, def );
		}
		if ( fb )
			v.vkDestroyFramebuffer( v.dev, fb, nullptr );
		if ( rp )
			v.vkDestroyRenderPass( v.dev, rp, nullptr );
		if ( tmpAttView )
			v.vkDestroyImageView( v.dev, tmpAttView, nullptr );
		if ( tmpImg )
			v.vkDestroyImage( v.dev, tmpImg, nullptr );
		if ( tmpMem )
			v.vkFreeMemory( v.dev, tmpMem, nullptr );
		return ok;
	}
	if ( !doResolve && src.samples != dst.samples ) {
		why = "sharedCopyNative: incompatible sample counts (" + std::to_string( src.samples ) + " -> " + std::to_string( dst.samples ) + ")";
		return false;
	}
	if ( !doResolve && src.fmt != dst.fmt ) {
		if ( src.samples > 1 ) {
			why = "sharedCopyNative: cannot blit mismatched formats on multisample images";
			return false;
		}
		VkFormatProperties sfp {}, dfp {};
		v.vkGetPhysicalDeviceFormatProperties( v.phys, src.fmt, &sfp );
		v.vkGetPhysicalDeviceFormatProperties( v.phys, dst.fmt, &dfp );
		if ( !( sfp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT )
			|| !( dfp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT ) ) {
			why = "sharedCopyNative: mismatched formats lack BLIT_SRC/BLIT_DST";
			return false;
		}
	}
	const VkImageAspectFlags asp = depthAspect
		? ( ( src.fmt == dst.fmt && vkFormatHasStencil( src.fmt ) )
			? VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) : VkImageAspectFlags( VK_IMAGE_ASPECT_DEPTH_BIT ) )
		: VkImageAspectFlags( VK_IMAGE_ASPECT_COLOR_BIT );
	return nativeAsync( [&]( VkCommandBuffer cmd ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		if ( doResolve ) {
			VkImageResolve r {};
			r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( srcLevel ), std::uint32_t( srcLayer ), 1 };
			r.srcOffset = { srcX, srcY, 0 };
			r.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( dstLevel ), std::uint32_t( dstLayer ), 1 };
			r.dstOffset = { dstX, dstY, 0 };
			r.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
			v.vkCmdResolveImage( cmd, src.img, VK_IMAGE_LAYOUT_GENERAL, dst.img, VK_IMAGE_LAYOUT_GENERAL, 1, &r );
		} else if ( src.fmt == dst.fmt ) {
			VkImageCopy cp {};
			cp.srcSubresource = { asp, std::uint32_t( srcLevel ), std::uint32_t( srcLayer ), 1 };
			cp.srcOffset = { srcX, srcY, 0 };
			cp.dstSubresource = { asp, std::uint32_t( dstLevel ), std::uint32_t( dstLayer ), 1 };
			cp.dstOffset = { dstX, dstY, 0 };
			cp.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
			v.vkCmdCopyImage( cmd, src.img, VK_IMAGE_LAYOUT_GENERAL, dst.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
		} else {
			VkImageBlit bl {};
			bl.srcSubresource = { asp, std::uint32_t( srcLevel ), std::uint32_t( srcLayer ), 1 };
			bl.srcOffsets[0] = { srcX, srcY, 0 };
			bl.srcOffsets[1] = { srcX + w, srcY + h, 1 };
			bl.dstSubresource = { asp, std::uint32_t( dstLevel ), std::uint32_t( dstLayer ), 1 };
			bl.dstOffsets[0] = { dstX, dstY, 0 };
			bl.dstOffsets[1] = { dstX + w, dstY + h, 1 };
			v.vkCmdBlitImage( cmd, src.img, VK_IMAGE_LAYOUT_GENERAL, dst.img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_NEAREST );
		}
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		return true;
	}, why );
}

bool sharedCopyOrResolveNative( std::uintptr_t srcKey, std::uintptr_t dstKey, bool isDepth, std::string & why )
{
	View & V = view();
	int w = 0, h = 0, srcSamples = 1, dstSamples = 1;
	if ( srcKey == 0 ) {
		if ( !V.native || V.cur < 0 ) {
			why = "no active native view slot for copy/resolve";
			return false;
		}
		w = V.w; h = V.h; srcSamples = std::max( V.samples, 1 );
	} else {
		const Shared * s = sharedFind( srcKey );
		if ( !s ) {
			why = "missing source native shared target";
			return false;
		}
		w = s->w; h = s->h; srcSamples = std::max( s->samples, 1 );
	}
	if ( dstKey == 0 ) {
		if ( !V.native || V.cur < 0 ) {
			why = "no active native view slot for copy/resolve dst";
			return false;
		}
		w = std::min( w, V.w ); h = std::min( h, V.h ); dstSamples = std::max( V.samples, 1 );
	} else {
		const Shared * d = sharedFind( dstKey );
		if ( !d ) {
			why = "missing destination native shared target";
			return false;
		}
		w = std::min( w, d->w ); h = std::min( h, d->h ); dstSamples = std::max( d->samples, 1 );
	}
	return sharedCopyNative( dstKey, 0, 0, 0, 0, srcKey, 0, 0, 0, 0, w, h, isDepth, srcSamples > 1 && dstSamples == 1, why );
}

bool sharedReadbackNative( std::uintptr_t key, int x, int y, int w, int h, std::vector<std::uint8_t> & out, std::string & why )
{
	Vk & v = vk();
	const Shared * s = sharedFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native shared target of that key for readback";
		return false;
	}
	if ( x < 0 || y < 0 || w < 1 || h < 1 || x + w > s->w || y + h > s->h ) {
		why = "sharedReadbackNative: rect out of bounds";
		return false;
	}
	bool isDepth = false;
	vkFormatOf( s->glFmt, isDepth );
	const std::size_t bpp = vkBytesPerTexel( s->fmt );
	const std::size_t bytes = std::size_t( w ) * std::size_t( h ) * bpp;
	if ( !bpp || !bytes ) {
		why = "sharedReadbackNative: unsupported format";
		return false;
	}
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = VkDeviceSize( bytes );
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS;
	}
	if ( ok ) {
		const VkImageAspectFlags asp = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
		ok = nativeOneShot( [&]( VkCommandBuffer cmd ) {
			VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
			pre.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
			VkBufferImageCopy c {};
			c.imageSubresource = { asp, 0, 0, 1 };
			c.imageOffset = { x, y, 0 };
			c.imageExtent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
			v.vkCmdCopyImageToBuffer( cmd, s->img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &c );
			return true;
		}, why );
	}
	if ( ok ) {
		void * p = nullptr;
		ok = v.vkMapMemory( v.dev, mem, 0, VkDeviceSize( bytes ), 0, &p ) == VK_SUCCESS && p != nullptr;
		if ( ok ) {
			out.assign( static_cast<const std::uint8_t *>( p ), static_cast<const std::uint8_t *>( p ) + bytes );
			v.vkUnmapMemory( v.dev, mem );
		}
	}
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	if ( mem )
		v.vkFreeMemory( v.dev, mem, nullptr );
	if ( !ok && why.empty() )
		why = "sharedReadbackNative failed";
	return ok;
}

bool sharedTargetIs( std::uintptr_t key, unsigned tex )
{
	const Shared * s = sharedFind( key );
	if ( !s || !s->view )
		return false;
	return view().native ? ( s->glCtx == nullptr ) : ( tex != 0 && s->tex == tex );
}

void sharedTargetDrop( std::uintptr_t key )
{
	auto it = shareds().find( key );
	if ( it == shareds().end() )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	WwVkPresent::directFbsDrop();
	sharedStat().mb -= it->second.mb;
	sharedStat().dropped++;
	sharedFree( it->second, !view().native && gl().ok && it->second.glCtx && it->second.glCtx == gl().ctx );
	shareds().erase( it );
	sharedGen()++;
}

SharedStat takeSharedStat()
{
	SharedStat s = sharedStat();
	s.live = int( shareds().size() );
	sharedStat().made = sharedStat().dropped = sharedStat().fails = 0;
	return s;
}

static void fillDeviceInfo( const Vk & v, Device & out )
{
	out.instance = v.inst;
	out.physical = v.phys;
	out.device = v.dev;
	out.queue = v.queue;
	out.getDeviceProcAddr = reinterpret_cast<void *>( v.vkGetDeviceProcAddr );
	out.getInstanceProcAddr = reinterpret_cast<void *>( v.vkGetInstanceProcAddr );
	out.computeQueue = v.computeQueue;
	out.family = v.family;
	out.computeFamily = v.computeFamily;
	out.computeAsync = v.computeAsync;
	out.rt = v.rt;
	out.float64 = v.float64;
	out.win32Share = v.win32Share;
	out.scratchAlign = v.scratchAlign;
	std::memcpy( out.uuid, v.uuid, 16 );
	std::memcpy( out.driverUuid, v.driverUuid, 16 );
	out.deviceName = v.deviceName;
	out.queueWhy = v.queueWhy;
}

bool shareDevice( GlProc gp, Device & out, std::string & why )
{
	if ( !glCurrent( gp, why ) || !makeDevice( why, false, true ) )
		return false;
	fillDeviceInfo( vk(), out );
	return true;
}

bool shareDeviceHeadless( Device & out, std::string & why, bool wantAsync )
{
	if ( !makeDevice( why, true, wantAsync ) )
		return false;
	fillDeviceInfo( vk(), out );
	return true;
}

bool onWorker( bool ( *fn )( void * arg, std::string & why ), void * arg, std::string & why )
{
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.fnArg = fn;
	j.arg = arg;
	hand( j );
	std::unique_lock<std::mutex> lk( W.m );
	W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
	why = W.toneWhy;
	return W.toneOk;
}

bool borrowTarget( std::uintptr_t key, const Borrow & b, std::string & why )
{
	const Vk & v = vk();
	if ( !v.ok || static_cast<VkDevice>( b.device ) != v.dev )
		return why = "the image is another device's, not the present device's", false;
	bool depth = false;
	const VkFormat fmt = vkFormatOf( GLenum( b.glFmt ), depth );
	if ( fmt == VK_FORMAT_UNDEFINED || !b.image || !b.view || !b.tex || ( depth && !b.attView ) )
		return why = "no image, view, GL name or known format", false;
	const auto it = shareds().find( key );
	if ( it != shareds().end() && !it->second.borrowed )
		return why = "the key holds a target of its own", false;
	Shared s;
	s.borrowed = true;
	s.img = static_cast<VkImage>( b.image );
	s.view = static_cast<VkImageView>( b.view );
	s.attView = depth ? static_cast<VkImageView>( b.attView ) : VK_NULL_HANDLE;
	s.tex = b.tex;
	s.glCtx = reinterpret_cast<void *>( wglGetCurrentContext() );
	s.w = b.w;
	s.h = b.h;
	s.samples = std::max( 1, b.samples );
	s.glFmt = GLenum( b.glFmt );
	s.fmt = fmt;
	shareds()[key] = s;
	sharedGen()++;
	return true;
}

void borrowDrop( std::uintptr_t key )
{
	const auto it = shareds().find( key );
	if ( it == shareds().end() || !it->second.borrowed )
		return;
	drain();  // the owner frees the image next: nothing queued or in flight may still use it
	if ( vk().ok )
		vk().vkDeviceWaitIdle( vk().dev );
	shareds().erase( it );
	sharedGen()++;
}

/* the tone pass's crossing alone (GL current): GL signals A with the deferred names, the worker submits, GL waits B.
 * false: why (nothing signals B: GL does not wait it) */
static bool toneCross( std::string & w )
{
	Tone & T = tone();
	Gl & g = gl();
	const bool native = view().native;
	GLenum lay[kToneDefMax];
	if ( !native ) {
		for ( GLenum & l : lay )
			l = kLayoutGeneral;
		g.signalSemaphore( T.glDoneGl, 0, nullptr, T.defN, T.defTex, lay );
		g.flush();  // Vulkan's wait sees GL's signal only once it is flushed
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.tone = true;
	hand( j );
	bool ok = false;
	{
		// GL may wait Vulkan's signal only once its submit is in the queue
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( !ok )
		return false;
	if ( !native )
		g.waitSemaphore( T.vkDoneGl, 0, nullptr, T.defN, T.defTex, lay );
	T.pending = true;
	T.pendingRing[T.ringIdx] = true;
	if ( T.bloom.measHave )
		T.measRingIdx = T.ringIdx;
	return true;
}

bool tonePending()
{
	return tone().deferred;
}

bool toneFlush( std::string * why )
{
	Tone & T = tone();
	if ( !T.deferred )
		return true;
	// a GL pass needs the view before the TAA's crossing: this one crosses alone, the next frames do not defer
	T.deferred = false;
	T.mergeHint = false;
	T.backoff = 120;
	T.st.flushed++;
	std::string w = "the GL context changed under a deferred pass (dropped)";
	if ( ( view().native || T.semCtx == gl().ctx ) && toneCross( w ) )
		return true;
	T.broken = true;
	T.brokenWhy = "the tone pass broke (deferred, crossing alone): " + w;
	T.st.fails++;
	T.st.failWhy = T.brokenWhy;
	if ( why )
		*why = T.brokenWhy;
	return false;
}

bool toneRun( const ToneRun & t, std::string & why )
{
	Tone & T = tone();
	View & V = view();
	Gl & g = gl();
	Vk & v = vk();
	const bool native = V.native;
	const double t0 = nowMs();
	twinCopyEpoch()++;  // lane VKFLIGHT13: the frame's end: the next draws copy their GL inputs again
	toneFlush( nullptr );  // never two deferred passes
	auto refuse = [&]( const std::string & w ) {
		why = w;
		T.st.fails++;
		T.st.failWhy = w;
		return false;
	};
	// the pass for good off after a failed submit or build (no retry each frame); toneFrame says it too
	auto breakOff = [&]( const std::string & w ) {
		T.broken = true;
		T.brokenWhy = "the tone pass broke: " + w;
		return refuse( T.brokenWhy );
	};
	if ( T.broken )
		return refuse( T.brokenWhy );
	if ( native ) {
		if ( !v.ok || !T.native || !T.color || !T.made )
			return refuse( "no native tone frame" );
		if ( V.cur < 0 )
			return refuse( "the native view is not bound this frame" );
	} else {
		if ( !g.ok || !T.colorTex || T.glCtx != g.ctx || !T.made || T.semCtx != g.ctx )
			return refuse( "no shared tone frame in this GL context" );
		if ( V.cur < 0 || !V.fbo )
			return refuse( "the view is not bound this frame" );
	}
	if ( V.samples != T.samples || T.w > V.w || T.h > V.h )
		return refuse( "the tone frame's shape is not the view's" );
	const std::int32_t f = t.job.ints[0];
	// lane VKFAR2: the fog bloom's shared R8 (fogBloomRun drew it on this device), read per sample at binding 5
	const Shared * fogS = nullptr;
	if ( f & ( 1 << 9 ) ) {
		fogS = t.fogKey ? sharedFind( t.fogKey ) : nullptr;
		if ( !fogS || ( !native && ( !t.fogTex || fogS->tex != t.fogTex ) ) )
			return refuse( "the fog bloom drew on GL (no shared target to read)" );
		if ( fogS->fmt != VK_FORMAT_R8_UNORM || fogS->samples != T.samples || fogS->w != T.w || fogS->h != T.h || !fogS->view )
			return refuse( "the fog bloom's shared target is not the tone frame's shape" );
	}
	const bool bloomOn = ( f & ( 1 << 7 ) ) != 0, backOn = ( f & ( 1 << 11 ) ) != 0;
	if ( ( bloomOn || backOn ) != ( t.bloom != nullptr ) || ( backOn && !bloomOn ) )
		return refuse( "the Fusion Shaders bloom's flags and its job do not agree (GL's bloom)" );
	const bool lutOn = ( f & ( 1 << 5 ) ) != 0, measureOn = ( f & ( 1 << 6 ) ) != 0;
	if ( lutOn && !t.lut && !( T.lutHave && T.lutGen == t.lutGen ) )
		return refuse( "the LUT is on but no LUT bytes" );
	const Shared * measNativeS = ( native && measureOn && t.measureKey ) ? sharedFind( t.measureKey ) : nullptr;
	if ( measureOn && ( native ? ( !measNativeS || !measNativeS->view ) : ( !t.measure || t.measureW < 1 || t.measureH < 1 ) ) )
		return refuse( "the measure is on but no measure texture" );
	// 3-slot command/fence/descriptor ring: wait only on slot from 3 frames ago (0.000 ms CPU stall!)
	ToneBloomState & B = T.bloom;
	T.ringIdx = ( T.ringIdx + 1 ) % Tone::kToneRing;
	T.cmd = T.cmdRing[T.ringIdx];
	T.fence = T.fenceRing[T.ringIdx];
	T.set = T.setRing[T.ringIdx];
	if ( std::string fw; !fenceDone( T.fenceRing[T.ringIdx], T.pendingRing[T.ringIdx], "tone", fw ) )
		return refuse( fw );
	if ( T.pendingRing[T.ringIdx] ) {
		T.pendingRing[T.ringIdx] = false;
		if ( B.measHave && T.measRingIdx == T.ringIdx )
			B.measDone = true;  // lane VKBLOOM1: its read buffer is filled (toneMeasureTake)
	}
	T.pending = false;
	std::string w;
	if ( !tonePipes( V.samples, w ) || !toneFbs( w ) )
		return breakOff( w );
	if ( lutOn && t.lut && ( !T.lutHave || T.lutGen != t.lutGen ) ) {
		for ( int k = 0; k < 16 * 16 * 16; k++ ) {
			T.stagingPtr[k * 4 + 0] = t.lut[k * 3 + 0];
			T.stagingPtr[k * 4 + 1] = t.lut[k * 3 + 1];
			T.stagingPtr[k * 4 + 2] = t.lut[k * 3 + 2];
			T.stagingPtr[k * 4 + 3] = 255;
		}
		T.lutCopy = true;
		T.lutHave = true;
		T.lutGen = t.lutGen;
	}
	if ( measureOn && !native ) {
		if ( !T.measureTex || T.mw != t.measureW || T.mh != t.measureH ) {
			drain();  // makeShared's layout change is a submit
			toneMeasureDrop( true );
			if ( !makeShared( T.measure, T.measureMem, T.measureTex, T.measureObj, VK_FORMAT_R32G32B32A32_SFLOAT, kRgba32f, 1, t.measureW,
					t.measureH, false, T.measureMb, w ) ) {
				toneMeasureDrop( true );
				return refuse( w );
			}
			T.measureView = imageView( T.measure, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
			g.genFramebuffers( 2, T.copyFb );
			g.bindFramebuffer( kDrawFb, T.copyFb[1] );
			g.framebufferTexture2D( kDrawFb, kColorAttach0, kTexture2D, T.measureTex, 0 );
			g.bindFramebuffer( kDrawFb, t.drawFb );
			T.mw = t.measureW;
			T.mh = t.measureH;
			T.descDirty = true;
		}
		if ( T.measureSrc != t.measure ) {
			// a new GL bloom texture: attached once, its completeness asked once (an RGB32F upload is not renderable everywhere)
			g.bindFramebuffer( kReadFb, T.copyFb[0] );
			g.framebufferTexture2D( kReadFb, kColorAttach0, kTexture2D, t.measure, 0 );
			const GLenum st = g.checkFramebufferStatus( kReadFb );
			g.bindFramebuffer( kReadFb, t.readFb );
			if ( st != kFbComplete ) {
				T.measureSrc = 0;
				return refuse( "GL's measure bloom cannot be read through a framebuffer (status " + std::to_string( st ) + ")" );
			}
			T.measureSrc = t.measure;
			T.measureHave = false;
		}
		if ( !T.measureHave || T.measureGen != t.measureGen ) {
			// GL's bloom into the shared copy (nearest, same size; the caller turned GL's scissor off); the
			// frame's bindings go back as the caller named them
			g.bindFramebuffer( kReadFb, T.copyFb[0] );
			g.bindFramebuffer( kDrawFb, T.copyFb[1] );
			g.blitFramebuffer( 0, 0, T.mw, T.mh, 0, 0, T.mw, T.mh, kColorBit, kNearest );
			g.bindFramebuffer( kReadFb, t.readFb );
			g.bindFramebuffer( kDrawFb, t.drawFb );
			T.measureHave = true;
			T.measureGen = t.measureGen;
		}
	}
	/* lane VKBLOOM1: the Fusion Shaders bloom (cellbloom.cpp's job) and the exposure measure (cellhdr.cpp's ask) recorded
	 * in this pass's command buffer: their images made once per shape (the worker drained first: makeShared submits) */
	B.on = B.backdrop = false;
	B.measQw = B.measQh = 0;
	B.measRan = false;
	const bool measAsk = t.measQw > 0 && t.measQh > 0 && !B.broken;
	bool bloomFresh = false;
	if ( t.bloom || measAsk ) {
		const WwVkPresent::ToneBloom * b = t.bloom;
		if ( B.broken )
			return refuse( B.brokenWhy );
		bool same = B.made && ( !b || ( B.pool && B.W == T.w && B.H == T.h && B.mips == b->mips && B.setFrame == T.color ) );
		for ( int i = 0; same && b && i < b->mips; i++ )
			same = B.dims[i][0] == b->dims[i][0] && B.dims[i][1] == b->dims[i][1];
		if ( measAsk && ( !B.meas.img || !B.measSet || B.measW != t.measQw || B.measH != t.measQh ) )
			same = false;
		const int backS = view().samples;
		const bool backNew = backOn && ( !B.back.img || !B.backSet || B.back.w != T.w || B.back.h != T.h || B.backMs.samples != backS );
		if ( backNew )
			same = false;
		if ( !same ) {
			drain();
			std::string bw;
			bool ok = toneBloomStatic( bw ) && ( !measAsk || toneBloomMeasure( t.measQw, t.measQh, bw ) ) && ( !b || toneBloomChain( *b, bw ) );
			if ( ok && backNew ) {
				ok = toneBloomBack( backS, bw );
				T.descDirty = true;
			}
			if ( !ok ) {
				B.broken = true;
				B.brokenWhy = "the bloom in the tone pass broke: " + bw;
				return refuse( B.brokenWhy );
			}
		}
		if ( b && b->lod && !B.lod.img ) {
			// lane VKFAR2: the top's mips, levels 0-3 as GL's MAX_LEVEL 3 (fewer when the top is that small)
			drain();
			const int lw = b->dims[0][0], lh = b->dims[0][1];
			int levels = 1;
			while ( levels < 4 && ( std::max( lw, lh ) >> levels ) > 0 )
				levels++;
			bool ok = bloomLocal( B.lod, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
				| VK_IMAGE_USAGE_TRANSFER_DST_BIT, lw, lh, 1, B.mb, 1, levels );
			if ( ok )
				ok = bloomGeneral( { &B.lod } );
			if ( !ok ) {
				bloomImgDrop( B.lod, !native );
				B.broken = true;
				B.brokenWhy = "the bloom in the tone pass broke: the top's mips failed";
				return refuse( B.brokenWhy );
			}
		}
		if ( b ) {
			B.job = *b;
			bloomFresh = B.fresh;
			if ( B.fresh )
				B.job.holdN = 1;  // a new ring: its other layers hold nothing yet
			B.fresh = false;
			B.on = true;
			B.backdrop = backOn;
		}
		if ( measAsk && B.measSet && B.readPtr ) {
			B.measQw = t.measQw;
			B.measQh = t.measQh;
		}
	}
	const VkImageView measImgView = native ? ( measNativeS ? measNativeS->view : VK_NULL_HANDLE ) : T.measureView;
	const bool measureBound = measureOn && measImgView;
	if ( T.descDirty ) {
		for ( int i = 0; i < Tone::kToneRing; i++ )
			T.descDirtyRing[i] = true;
		T.descDirty = false;
	}
	const int rs = T.ringIdx;
	const bool lodOn = B.on && B.job.lod && B.lod.view;
	const VkImageView combView = lodOn ? B.lod.view : B.on && B.comb.view ? B.comb.view : T.dummyView;
	const VkImageView backView = B.backdrop && B.back.view && bloomRedTest != 3 ? B.back.view : T.dummyView;
	const VkImageView fogView = fogS ? fogS->view : T.colorView;  // off: any multisample view (the shader does not read it)
	if ( T.descDirtyRing[rs] || T.boundMeasureRing[rs] != measureBound || T.boundMeasViewRing[rs] != measImgView
		|| T.boundCombRing[rs] != combView || T.boundBackRing[rs] != backView || T.boundFogRing[rs] != fogView
		|| ( ( fogS || measNativeS ) && T.boundFogGenRing[rs] != sharedGen() ) ) {
		const VkImageView views[7] = { T.colorView, T.stencilView, combView, measureBound ? measImgView : T.dummyView, T.lutView,
			fogView, backView };
		VkDescriptorImageInfo ii[8] = {};
		VkWriteDescriptorSet wr[8] = {};
		for ( std::uint32_t k = 0; k < 8; k++ ) {
			ii[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			if ( k < 7 )
				ii[k].imageView = views[k];
			else
				ii[k].sampler = T.sampler;
			wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			wr[k].dstSet = T.set;
			wr[k].dstBinding = k;
			wr[k].descriptorCount = 1;
			wr[k].descriptorType = k == 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			wr[k].pImageInfo = &ii[k];
		}
		v.vkUpdateDescriptorSets( v.dev, 8, wr, 0, nullptr );
		T.descDirtyRing[rs] = false;
		T.boundMeasureRing[rs] = measureBound;
		T.boundMeasViewRing[rs] = measImgView;
		T.boundCombRing[rs] = combView;
		T.boundBackRing[rs] = backView;
		T.boundFogRing[rs] = fogView;
		T.boundFogGenRing[rs] = sharedGen();
	}
	T.slot = V.cur;
	if ( t.vp[2] > 0 && t.vp[3] > 0 ) {
		for ( int k = 0; k < 4; k++ )
			T.vp[k] = t.vp[k];
	} else {
		T.vp[0] = T.vp[1] = 0;
		T.vp[2] = T.w;
		T.vp[3] = T.h;
	}
	T.splitSky = t.splitSky;
	T.sorted = t.sorted;
	T.job = t.job;
	if ( fogS && t.fogRed == 1 )
		T.job.ints[0] &= ~std::int32_t( 1 << 9 );  // the red: the target ignored (gain 1)
	if ( lodOn ) {
		// lane VKFAR2: cellIsFoBloomParams x / z / w and cellIsFoBloomFrame for the per-sample lod tent (red 4: lod 0)
		T.job.ints[0] |= std::int32_t( 1 << 8 );
		T.job.ints[3] = std::int32_t( B.W | ( B.H << 16 ) );
		T.job.tent[0] = B.job.radius;
		T.job.tent[1] = B.job.dispersion;
		T.job.tent[2] = bloomRedTest == 4 ? 0.0f : B.job.perPixel;
		T.job.tent[3] = 0.0f;
	}
	// GL's frame (and the view's depth GL blitted) done -> the worker's pass -> GL's later passes on the view
	flToneReset();  // lane VKFAR2 P9: no sprites until celllensflare.cpp queues this frame's
	p7ToneReset();  // lane VKFAR2 P7: no post passes until cellpost.cpp queues this frame's
	T.defN = 0;
	if ( !native ) {
		T.defTex[0] = T.colorTex;
		T.defTex[1] = T.dsTex;
		T.defTex[2] = V.slot[V.cur].colorTex;
		T.defTex[3] = V.slot[V.cur].dsTex;
		T.defN = 4u;
		if ( measureBound )
			T.defTex[T.defN++] = T.measureTex;
		if ( fogS )
			T.defTex[T.defN++] = fogS->tex;
		if ( B.measQw > 0 )
			T.defTex[T.defN++] = B.meas.tex;  // lane VKBLOOM1: GL blurs the measure's quarter target at the next frame
	}
	if ( T.backoff > 0 )
		T.backoff--;
	if ( T.mergeHint && !T.mergeRed && T.backoff == 0 ) {
		// lane VKPOST2: no crossing now; the TAA's carries this pass (or toneFlush, before a GL pass on the view)
		T.deferred = true;
		T.st.deferred++;
	} else if ( !toneCross( w ) ) {
		B.on = false;
		B.measQw = B.measQh = 0;
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws its quads this frame
	}
	if ( B.on ) {
		B.runs += bloomFresh ? 2 : 1;  // a new chain: cellbloom.cpp sees a gap and starts its hold again
		T.st.bloom++;
	}
	if ( B.measQw > 0 ) {
		T.st.measure++;
		B.measRan = B.measHave = true;
		B.measDone = false;
		B.measRecord++;
		/* Wave 281C (FOUND, NOT FIXED): toneCross armed this slot's fence above but tags the measure's slot only while
		 * measHave was already set, and measHave is set just here, so outside a TAA merge every take comes back "never
		 * submitted" (WW_IS_MEASURE_ECHO=1: take code 5) and the camera stays on the incident seed. Tagging the slot here
		 * (if !T.deferred: T.measRingIdx = T.ringIdx) makes the meter live, but its reading is not the shown frame (noon:
		 * sky p97 ~9700, median 6.65 under a 47758 lux incident; dusk converges ~4.5 EV over): fix the reading first. */
	}
	T.ranSinceTaa = true;
	const double ms = nowMs() - t0;
	T.st.runs++;
	T.st.cpuMs += ms;
	T.st.maxMs = std::max( T.st.maxMs, ms );
	return true;
}

bool toneBloomReady()
{
	const Tone & T = tone();
	const bool hasFrame = T.native ? ( view().native && T.color != VK_NULL_HANDLE ) : ( T.colorTex != 0 );
	return vk().ok && T.made && !T.broken && !T.bloom.broken && hasFrame && T.samples > 1 && vk().vkCmdDispatch
		&& vk().vkCreateComputePipelines;
}

std::uint64_t toneBloomRuns()
{
	return tone().bloom.runs;
}

bool toneMeasureRan()
{
	return tone().bloom.measRan;
}

int toneMeasureTake( const float *& px, int & qw, int & qh, unsigned & tex )
{
	Tone & T = tone();
	ToneBloomState & B = T.bloom;
	px = nullptr;
	qw = qh = 0;
	tex = 0;
	// Wave 281C: why a take came back empty (WW_IS_MEASURE_ECHO=1), once per change
	static const bool sEcho = qEnvironmentVariableIntValue( "WW_IS_MEASURE_ECHO" ) == 1;
	static int sSaid = -1;
	auto why = [&]( int code ) {
		if ( sEcho && code != sSaid ) {
			sSaid = code;
			std::fprintf( stderr, "tone measure take: %d (1 no measure, 2 broken, 3 no read, 4 no target, 5 never submitted; "
				"have %d done %d deferred %d ring %d pending %d native %d)\n", code, int( B.measHave ), int( B.measDone ),
				int( T.deferred ), T.measRingIdx, int( T.pendingRing[T.measRingIdx] ), int( view().native ) );
		}
	};
	if ( !B.measHave || B.broken || !B.readPtr || ( view().native ? !B.meas.img : !B.meas.tex ) ) {
		why( !B.measHave ? 1 : B.broken ? 2 : !B.readPtr ? 3 : 4 );
		return 0;
	}
	bool done = B.measDone;
	if ( !done && T.deferred )
		return -1;  // its pass waits for the TAA's crossing
	if ( !done && T.pendingRing[T.measRingIdx] ) {
		const VkResult r = vk().vkGetFenceStatus( vk().dev, T.fenceRing[T.measRingIdx] );
		if ( r != VK_SUCCESS )
			return r == VK_NOT_READY ? -1 : 0;
		done = true;
	}
	if ( !done )
		why( 5 );
	B.measHave = false;
	if ( !done )
		return 0;  // its pass never went in (a failed submit): the caller measures on GL
	px = B.readPtr;
	qw = B.measW;
	qh = B.measH;
	tex = B.meas.tex;
	return 1;
}

void toneOnGl( const char * why )
{
	WwVkPresent::glGuard( "tone", 1 );  // lane VKFLIGHT4: the view GL guard
	Tone & T = tone();
	T.st.gl++;
	T.st.glWhy = why ? why : "";
}

ToneStat takeToneStat()
{
	Tone & T = tone();
	ToneStat s = T.st;
	s.mb = T.frameMb + T.measureMb + T.fixedMb + T.bloom.mb + T.bloom.measMb + T.bloom.backMb;
	s.pipelines = T.pipelines;
	s.buildMs = T.buildMs;
	if ( T.broken && s.failWhy.empty() )
		s.failWhy = T.brokenWhy;
	T.st = ToneStat();
	return s;
}

void toneCachePath( const std::string & path )
{
	tone().cachePath = path;
}

bool taaRun( const TaaRun & t, std::string & why )
{
	Taa & A = taa();
	View & V = view();
	Gl & g = gl();
	Vk & v = vk();
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		A.st.fails++;
		A.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		A.broken = true;
		A.brokenWhy = "the temporal AA on Vulkan broke: " + w;
		return refuse( A.brokenWhy );
	};
	if ( A.broken )
		return refuse( A.brokenWhy );
	const bool native = V.native;
	if ( native ) {
		if ( !v.ok )
			return refuse( "the present device is not ready (native TAA)" );
		if ( V.cur < 0 )
			return refuse( "the native view is not bound this frame" );
	} else {
		if ( !v.ok || !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) )
			return refuse( "the present device or GL's entry points are not ready in this context" );
		if ( V.cur < 0 || !V.fbo )
			return refuse( "the view is not bound this frame" );
	}
	if ( V.w != t.w || V.h != t.h )
		return refuse( "the frame is not the view's size" );
	if ( !v.storageExt )
		return refuse( "the device lacks shaderStorageImageExtendedFormats (the vectors' RG32F store)" );
	if ( t.wr < 0 || t.wr > 1 )
		return refuse( "a history index out of 0..1" );
	/* lane VKOBJ14: High and Ultra (the all-on route) draw here; the resolve reads the tier from the job and the RCAS its
	 * stops from rcasJob. Low / Medium copy back without RCAS (GL). Red WW_VKVIEW_TAA_TIER_RED=1: the old High-only guard. */
	{
		const char * tr = std::getenv( "WW_VKVIEW_TAA_TIER_RED" );
		const bool oldGuard = tr && tr[0] == '1';
		if ( oldGuard ? t.job.ints[0] != 3 : ( t.job.ints[0] < 3 || t.job.ints[0] > 4 ) )
			return refuse( oldGuard ? "the tier is not High (red WW_VKVIEW_TAA_TIER_RED=1: the old guard)"
				: "the tier is not High or Ultra (" + std::to_string( t.job.ints[0] ) + ")" );
		if ( !( t.rcasJob.c[0][0] > 0.0f ) )
			return refuse( "no RCAS strength (High and Ultra sharpen)" );
	}
	// lane VKPOST2: the merged crossing takes the colour from the view (GL skipped its blit) behind the deferred tone pass
	Tone & T = tone();
	const bool merge = t.colorFromView;
	if ( merge && !T.deferred )
		return refuse( "the colour from the view, but no deferred tone pass" );
	if ( !merge )
		toneFlush( nullptr );
	auto storable = [&]( VkFormat f ) {
		VkFormatProperties fp {};
		v.vkGetPhysicalDeviceFormatProperties( v.phys, f, &fp );
		return ( fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT ) != 0;
	};
	static const bool formatsOk = storable( VK_FORMAT_R32G32_SFLOAT ) && storable( VK_FORMAT_R16G16B16A16_SFLOAT )
		&& storable( VK_FORMAT_R8G8B8A8_UNORM );
	if ( !formatsOk )
		return refuse( "RG32F / RGBA16F / RGBA8 storage is not offered by the device" );
	// every target this frame's passes touch, shared in this context
	const std::uintptr_t keys[9] = { t.cur, t.depth, t.mv, t.pic, t.hist[0], t.hist[1], t.lock[0], t.lock[1], 0 };
	const Shared * s[8] = {};
	void * wantCtx = native ? nullptr : g.ctx;
	for ( int k = 0; k < 8; k++ ) {
		s[k] = sharedFind( keys[k] );
		if ( !s[k] || s[k]->glCtx != wantCtx || !s[k]->view || s[k]->w != t.w || s[k]->h != t.h )
			return refuse( "a TAA target is not shared in this context at the frame's size (key " + std::to_string( k ) + ")" );
	}
	const Shared & sCur = *s[0], & sDepth = *s[1], & sMv = *s[2], & sPic = *s[3];
	const Shared * sHist[2] = { s[4], s[5] }, * sLock[2] = { s[6], s[7] };
	if ( sMv.fmt != VK_FORMAT_R32G32_SFLOAT || sPic.fmt != VK_FORMAT_R8G8B8A8_UNORM || sHist[0]->fmt != VK_FORMAT_R16G16B16A16_SFLOAT
		|| sLock[0]->fmt != VK_FORMAT_R16G16B16A16_SFLOAT || sDepth.glFmt != kDepth24Stencil8 )
		return refuse( "a TAA target's format is not the pass's" );
	if ( merge && sCur.fmt != VK_FORMAT_R8G8B8A8_UNORM )
		return refuse( "the colour target is not RGBA8 (the view's resolve needs the same format)" );
	const int inputs = t.job.ints[3];
	if ( !native && ( inputs & 3 ) && !g.copyImageSubData )
		return refuse( "TAAINPUTS1's velocity / mask are on but no glCopyImageSubData" );
	// the last run is done before its command buffer and sets are written again
	if ( std::string fw; !fenceDone( A.fence, A.pending, "taa", fw ) )
		return refuse( fw );
	A.pending = false;
	std::string w;
	if ( !taaStatic( w ) || ( !native && !taaSems( w ) ) || !taaPipes( V.samples, w ) || !taaFbs( w ) )
		return breakOff( w );
	// TAAINPUTS1's velocity and mask: native reads shared targets in place; GL copies into shared twins
	GLuint velTex = 0, maskTex = 0;
	const Shared * sVel = nullptr, * sMask = nullptr;
	if ( inputs & 1 ) {
		if ( native ) {
			sVel = t.velKey ? sharedFind( t.velKey ) : nullptr;
			if ( !sVel || !sVel->view )
				return refuse( "native TAA velocity target missing" );
		} else {
			if ( !t.vel || !t.velKey || !sharedTarget( t.velKey, 0, t.w, t.h, 1, kGlRg16f, velTex, w ) )
				return refuse( "the velocity's shared twin: " + ( w.empty() ? std::string( "no texture" ) : w ) );
			g.copyImageSubData( t.vel, kTexture2D, 0, 0, 0, 0, velTex, kTexture2D, 0, 0, 0, 0, t.w, t.h, 1 );
			sVel = sharedFind( t.velKey );
		}
	}
	if ( inputs & 2 ) {
		if ( native ) {
			sMask = t.maskKey ? sharedFind( t.maskKey ) : nullptr;
			if ( !sMask || !sMask->view )
				return refuse( "native TAA mask target missing" );
		} else {
			if ( !t.mask || !t.maskKey || !sharedTarget( t.maskKey, 0, t.w, t.h, 1, kRgba8, maskTex, w ) )
				return refuse( "the mask's shared twin: " + ( w.empty() ? std::string( "no texture" ) : w ) );
			g.copyImageSubData( t.mask, kTexture2D, 0, 0, 0, 0, maskTex, kTexture2D, 0, 0, 0, 0, t.w, t.h, 1 );
			sMask = sharedFind( t.maskKey );
		}
	}
	// the sets, written again when a view in them changed (a remade target) or a shared target came or went
	const int wr = t.wr, rd = wr ^ 1;
	const VkImageView rViews[10] = { sCur.view, sHist[rd]->view, sMv.view, sDepth.view, sLock[rd]->view, sVel ? sVel->view : sMv.view,
		sMask ? sMask->view : sMv.view, sHist[wr]->view, sPic.view, sLock[wr]->view };
	const bool genMoved = A.heldGen != sharedGen();
	if ( genMoved || std::memcmp( rViews, A.rHeld[wr], sizeof( rViews ) ) != 0 ) {
		VkDescriptorImageInfo ii[11] = {};
		VkWriteDescriptorSet ws[11] = {};
		for ( std::uint32_t k = 0; k < 11; k++ ) {
			ii[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			if ( k == 7 )
				ii[k].sampler = A.linear;
			else
				ii[k].imageView = rViews[k < 7 ? k : k - 1];
			ws[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			ws[k].dstSet = A.rset[wr];
			ws[k].dstBinding = k;
			ws[k].descriptorCount = 1;
			ws[k].descriptorType = k < 7 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : k == 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			ws[k].pImageInfo = &ii[k];
		}
		v.vkUpdateDescriptorSets( v.dev, 11, ws, 0, nullptr );
		std::memcpy( A.rHeld[wr], rViews, sizeof( rViews ) );
	}
	// the PostFx shim's sets: the vectors (T0 the depth, out 7 the vectors) and the copy-back (T0 the picture, 7 the same)
	auto pfxSet = [&]( VkDescriptorSet set, VkImageView t0v, VkImageView outv ) {
		VkDescriptorImageInfo ii[8] = {};
		VkWriteDescriptorSet ws[8] = {};
		for ( std::uint32_t k = 0; k < 8; k++ ) {
			ii[k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			if ( k == 5 || k == 6 )
				ii[k].sampler = k == 5 ? A.linear : A.point;
			else
				ii[k].imageView = k == 7 ? outv : t0v;
			ws[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			ws[k].dstSet = set;
			ws[k].dstBinding = k;
			ws[k].descriptorCount = 1;
			ws[k].descriptorType = k < 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : k < 7 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			ws[k].pImageInfo = &ii[k];
		}
		v.vkUpdateDescriptorSets( v.dev, 8, ws, 0, nullptr );
	};
	if ( genMoved || A.mvHeld[0] != sDepth.view || A.mvHeld[1] != sMv.view ) {
		pfxSet( A.mvSet, sDepth.view, sMv.view );
		A.mvHeld[0] = sDepth.view;
		A.mvHeld[1] = sMv.view;
	}
	if ( genMoved || A.rcasHeld != sPic.view ) {
		pfxSet( A.rcasSet, sPic.view, sPic.view );
		A.rcasHeld = sPic.view;
	}
	if ( genMoved ) {
		// the other history slot's set holds old views too: written again on its frame
		std::memset( A.rHeld[rd], 0, sizeof( A.rHeld[rd] ) );
		A.heldGen = sharedGen();
	}
	A.slot = V.cur;
	A.w = t.w;
	A.h = t.h;
	A.wr = wr;
	A.job = t.job;
	A.mvJob = t.mvJob;
	A.rcasJob = t.rcasJob;
	A.fromView = merge;
	A.curImg = sCur.img;
	// GL's blits (colour, depth), the lock clears and the inputs' copies done -> the worker's passes -> GL's later passes
	GLuint tex[40] = {};
	GLenum lay[40] = {};
	GLuint nTex = 0;
	if ( !native ) {
		tex[0] = sCur.tex; tex[1] = sDepth.tex; tex[2] = sMv.tex; tex[3] = sPic.tex;
		tex[4] = sHist[0]->tex; tex[5] = sHist[1]->tex; tex[6] = sLock[0]->tex; tex[7] = sLock[1]->tex;
		tex[8] = V.slot[V.cur].colorTex;
		nTex = 9;
		if ( velTex )
			tex[nTex++] = velTex;
		if ( maskTex )
			tex[nTex++] = maskTex;
		if ( merge ) {
			for ( GLuint k = 0; k < T.defN; k++ ) {
				if ( std::find( tex, tex + nTex, T.defTex[k] ) == tex + nTex )
					tex[nTex++] = T.defTex[k];
			}
		}
		for ( GLenum & l : lay )
			l = kLayoutGeneral;
		g.signalSemaphore( A.glDoneGl, 0, nullptr, nTex, tex, lay );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.taa = !merge;
	j.merge = merge;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( merge ) {
		T.deferred = false;
		T.pending = T.subOk;  // the tone fence is armed once its submit went in
		T.pendingRing[T.ringIdx] = T.subOk;
		if ( T.subOk && T.bloom.measHave )
			T.measRingIdx = T.ringIdx;
	}
	if ( !ok ) {
		if ( merge ) {
			// the tone map of this frame is lost too: both stages off for good, GL's own from the next frame
			T.broken = true;
			T.brokenWhy = "the tone pass broke (merged crossing): " + w;
		}
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL runs its passes this frame
	}
	if ( !native )
		g.waitSemaphore( A.vkDoneGl, 0, nullptr, nTex, tex, lay );
	A.pending = true;
	if ( merge )
		A.st.merged++;
	T.mergeHint = merge || T.ranSinceTaa;
	T.ranSinceTaa = false;
	const double ms = nowMs() - t0;
	A.st.runs++;
	A.st.cpuMs += ms;
	A.st.maxMs = std::max( A.st.maxMs, ms );
	return true;
}

void taaOnGl( const char * why )
{
	WwVkPresent::glGuard( "taa", 1 );  // lane VKFLIGHT4: the view GL guard
	Taa & A = taa();
	A.st.gl++;
	A.st.glWhy = why ? why : "";
}

TaaStat takeTaaStat()
{
	Taa & A = taa();
	TaaStat s = A.st;
	s.pipelines = A.pipelines;
	s.buildMs = A.buildMs;
	if ( A.broken && s.failWhy.empty() )
		s.failWhy = A.brokenWhy;
	A.st = TaaStat();
	return s;
}

bool present( void * hwnd, int w, int h, bool vsync, GlProc gp, std::string & why )
{
	const double t0 = nowMs();
	Gl & g = gl();
	void * ctx = reinterpret_cast<void *>( wglGetCurrentContext() );
	if ( !ctx ) {
		why = "no GL context current";
		return false;
	}
	if ( g.ctx != ctx ) {
		Gl fresh;
		if ( !loadGl( fresh, gp, why ) )
			return false;
		fresh.ctx = ctx;
		g = fresh;
	}
	toneFlush( nullptr );  // lane VKPOST2: a deferred tone pass no TAA took crosses before the present reads the view
	if ( w < 1 || h < 1 ) {
		why = "the window has no area";
		return false;
	}
	if ( !makeDevice( why ) )
		return false;
	Vk & v = vk();
	Chain & c = ch();
	// a window / size that failed once is not tried again each frame (the reason stays the answer until either moves)
	static std::string failWhy;
	static HWND failHwnd = nullptr;
	static int failW = 0, failH = 0;
	if ( !failWhy.empty() && failHwnd == HWND( hwnd ) && failW == w && failH == h ) {
		why = failWhy;
		return false;
	}
	if ( takeRebuild() )
		c.rebuild = true;
	if ( !ensure( HWND( hwnd ), w, h, vsync, why ) ) {
		failWhy = why;
		failHwnd = HWND( hwnd );
		failW = w;
		failH = h;
		dropAll( true );
		return false;
	}
	failWhy.clear();
	( void ) v;
	if ( !c.sigTried ) {
		c.sigTried = true;
		makeSig( c, c.sigWhy );
	}
	const int k = int( c.frame++ % kSlots );
	Slot & s = c.slot[k];
	/* the worker has submitted this slot's last Vulkan half, and that read of the slot is done (its fence): GL then
	 * writes the slot with no GPU wait on Vulkan (the frame cap fence measures GL's own work only) */
	const double tw = nowMs();
	waitSlot( k );
	const bool busy = s.pending && v.vkGetFenceStatus( v.dev, s.fence ) != VK_SUCCESS;
	if ( !fenceDone( s.fence, busy, "present", why ) )
		return false;  // GL swaps this frame; the slot's next use waits again
	const double waited = nowMs() - tw;
	/* GL: resolve the back buffer into the slot, signal (GENERAL both sides). Nothing is asked: with
	 * glBlitNamedFramebuffer no binding changes, and the scissor test is switched off without asking (glIsEnabled
	 * cost 0.13-0.20 ms on build 87, a wait for the driver's own thread); the paint sets its own scissor */
	const double tq = nowMs();
	GLint rd = 0, dr = 0;
	if ( !g.blitNamedFramebuffer ) {
		g.getIntegerv( kReadFbBinding, &rd );
		g.getIntegerv( kDrawFbBinding, &dr );
	}
	const double tg = nowMs();
	const GLenum general = kLayoutGeneral;
	/* round 10, the view on Vulkan: GL drew the frame into view vs (viewBegin); the worker resolves it into the slot on
	 * Vulkan, so no GL blit here. Size mismatch (a view made at another size): the old blit from the back buffer */
	View & V = view();
	const int vs = V.cur >= 0 && V.w == w && V.h == h ? V.cur : -1;
	V.cur = -1;
	ovPresent( k, s.img, vs >= 0 );  // lane VKFLIGHT4: the frame's QPainter overlay into the free slot (the worker blends it)
	GLuint sigTex = s.tex;
	if ( vs >= 0 ) {
		V.slot[vs].reader = k;
		V.slot[vs].resolved = false;
		sigTex = V.slot[vs].colorTex;
	} else if ( g.blitNamedFramebuffer ) {
		g.disable( kScissorTest );
		g.blitNamedFramebuffer( 0, s.fbo, 0, 0, w, h, 0, 0, w, h, kColorBit, kNearest );
	} else {
		g.disable( kScissorTest );
		g.bindFramebuffer( kReadFb, 0 );
		g.bindFramebuffer( kDrawFb, s.fbo );
		g.blitFramebuffer( 0, 0, w, h, 0, 0, w, h, kColorBit, kNearest );
		g.bindFramebuffer( kReadFb, GLuint( rd ) );
		g.bindFramebuffer( kDrawFb, GLuint( dr ) );
	}
	const double tb = nowMs();
	/* build 88: the signal is a submit of the whole frame (0.16 ms of the drawing thread with the blit): the worker's GL
	 * context sends it after a GPU wait on this fence; here only the fence and the flush that sends it */
	void * sync = nullptr;
	const int route = signalRoute();
	if ( c.sigCtx && g.fenceSync && g.deleteSync && route != 0 )
		sync = g.fenceSync( kSyncGpuDone, 0 );
	if ( !sync )
		g.signalSemaphore( s.glDoneGl, 0, nullptr, 1, &sigTex, &general );
	s.glWaited = sync && route == 2;
	const double tf = nowMs();
	g.flush();  // Vulkan's wait (or the worker's fence wait) sees GL's work only once it is flushed
	const double tv = nowMs();
	s.used = true;
	// Vulkan: on the present worker; a capture (the harness's picture) waits for it here
	Stat & st = stat();
	const bool capture = c.capture != nullptr;
	st.worker = sync || !capture;
	if ( st.worker ) {
		Work j;
		j.k = k;
		j.w = w;
		j.h = h;
		j.sync = sync;
		j.sem = s.glDoneGl;
		j.tex = sigTex;
		j.cpuWait = s.glWaited;
		j.vs = vs;
		hand( j );
		if ( capture ) {
			drain();
			Worker & W = wk();
			std::lock_guard<std::mutex> lk( W.m );
			if ( !W.lastOk ) {
				why = W.lastWhy;
				return false;
			}
		}
	} else {
		drain();
		bool rebuild = false;
		Split one;
		const bool ok = vkPart( k, w, h, vs, why, rebuild, one );
		if ( rebuild )
			c.rebuild = true;
		if ( !ok )
			return false;
	}
	st.ms = nowMs() - t0;
	st.waitMs = waited;
	st.stateMs = tg - tq;
	st.blitMs = tb - tg;
	st.glMs = tf - tb;
	st.flushMs = tv - tf;
	st.sigWorker = sync != nullptr;
	st.sigWait = s.glWaited;
	st.sigWhy = c.sigCtx ? std::string() : c.sigWhy;
	st.dsa = g.blitNamedFramebuffer != nullptr;
	st.busy = busy;
	st.view = vs >= 0;
	st.mode = modeName( c.mode );
	st.images = int( c.images.size() );
	st.w = int( c.extent.width );
	st.h = int( c.extent.height );
	return true;
}

bool presentNative( void * hwnd, int w, int h, bool vsync, std::string & why )
{
	const double t0 = nowMs();
	if ( !hwnd || w < 1 || h < 1 ) {
		why = "no window or zero size";
		return false;
	}
	if ( !makeDevice( why, true ) )
		return false;
	Vk & v = vk();
	if ( !v.hasSwapchain || !v.vkCreateWin32SurfaceKHR ) {
		why = "the device lacks swapchain / win32 surface entry points";
		return false;
	}
	// Wave 279J: Detect minimize/restore on the root window (child QWindow::isExposed() stays
	// true on Windows even when minimized) and consume worker-flagged VK_ERROR_OUT_OF_DATE_KHR
	// rebuilds in presentNative(), so minimize/restore or DWM resets always rebuild cleanly.
	const HWND rootWnd = GetAncestor( reinterpret_cast<HWND>( hwnd ), GA_ROOT );
	static bool sWasIconic = false;
	if ( rootWnd && IsIconic( rootWnd ) ) {
		sWasIconic = true;
		return true;
	}
	if ( sWasIconic ) {
		sWasIconic = false;
		ch().rebuild = true;
	}
	if ( takeRebuild() )
		ch().rebuild = true;
	if ( !ensureNative( reinterpret_cast<HWND>( hwnd ), w, h, vsync, why ) )
		return false;
	toneFlush( nullptr );  // Wave 150D.1: flush any deferred native tone pass (e.g. TAA off) before presenting view slot
	Chain & c = ch();
	const int k = int( c.frame++ % kSlots );
	Slot & s = c.slot[k];
	const double tw = nowMs();
	waitSlot( k );
	const bool busy = s.pending && v.vkGetFenceStatus( v.dev, s.fence ) != VK_SUCCESS;
	if ( !fenceDone( s.fence, busy, "present native", why ) )
		return false;
	const double waited = nowMs() - tw;
	View & V = view();
	const int vs = V.cur >= 0 && V.w == w && V.h == h ? V.cur : -1;
	V.cur = -1;
	if ( vs < 0 ) {
		why = "no active native Vulkan view slot";
		return false;
	}
	ovPresent( k, s.img, true );
	V.slot[vs].reader = k;
	V.slot[vs].resolved = false;
	s.glWaited = true;
	s.used = true;
	Stat & st = stat();
	const bool capture = c.capture != nullptr;
	st.worker = !capture;
	if ( st.worker ) {
		Work j;
		j.k = k;
		j.w = w;
		j.h = h;
		j.sync = nullptr;
		j.sem = 0;
		j.tex = 0;
		j.cpuWait = true;
		j.vs = vs;
		hand( j );
	} else {
		drain();
		bool rebuild = false;
		Split one;
		const bool ok = vkPart( k, w, h, vs, why, rebuild, one );
		if ( rebuild )
			c.rebuild = true;
		if ( !ok )
			return false;
	}
	st.ms = nowMs() - t0;
	st.waitMs = waited;
	st.stateMs = 0.0;
	st.blitMs = 0.0;
	st.glMs = 0.0;
	st.flushMs = 0.0;
	st.sigWorker = false;
	st.sigWait = true;
	st.sigWhy.clear();
	st.dsa = false;
	st.busy = busy;
	st.view = true;
	st.mode = modeName( c.mode );
	st.images = int( c.images.size() );
	st.w = int( c.extent.width );
	st.h = int( c.extent.height );
	return true;
}

Split takeSplit()
{
	return takeWorkerSplit();
}

namespace
{
const char *& routeWord()
{
	static const char * r = "gl swap";
	return r;
}
}  // namespace

const char * routeName()
{
	return routeWord();
}

}  // namespace WwVkPresent

// lane VKSKY1: the cell sky on the tone frame (row G's first pass), its own crossing like the temporal AA's
namespace
{
struct Sky
{
	bool made = false, broken = false;
	std::string brokenWhy;
	VkSampler linear = VK_NULL_HANDLE;
	static constexpr int kSkyRing = 3;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkDescriptorSet setRing[kSkyRing] = {};
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE, ps = VK_NULL_HANDLE;
	VkBuffer ubo = VK_NULL_HANDLE;  // b0 at 0, b31 at kSkyLooseAt (3-slot ring)
	VkDeviceMemory uboMem = VK_NULL_HANDLE;
	std::uint8_t * uboPtr = nullptr;
	VkDeviceSize uboStride = 0;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkCommandBuffer cmdRing[kSkyRing] = {};
	VkFence fence = VK_NULL_HANDLE;
	VkFence fenceRing[kSkyRing] = {};
	bool pending = false;
	bool pendingRing[kSkyRing] = {};
	int ringIdx = 0;
	int pipeSamples = 0;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline pipe = VK_NULL_HANDLE;
	int pipelines = 0;
	double buildMs = 0.0;
	VkFramebuffer fb = VK_NULL_HANDLE;  // cached over (T.colorView, S.pass, T.w, T.h)
	VkImageView fbView = VK_NULL_HANDLE;
	VkRenderPass fbPass = VK_NULL_HANDLE;
	int fbW = 0, fbH = 0;
	int w = 0, h = 0, vp[4] = {};
	WwVkPresent::SkyStat st;
	// lane VKFAR2 G2: this frame's LUTs (GL's names, their twins, the views) for the bodies; held: the crossing waits for them
	GLuint lutGl[4] = {}, lutTwin[4] = {};
	VkImageView lutView[4] = {};
	bool held = false;
};
constexpr VkDeviceSize kSkyLooseAt = 512;  // past b0 (336), on any minUniformBufferOffsetAlignment up to 256

// lane VKFAR2 G2 (vkskybody.inc): the bodies' side of the sky's pass
bool skyBodiesTakeArm();                          // the backdrop armed the bodies (cleared)
void skyBodyTexNames( std::vector<GLuint> & out );  // the twins the joined bodies sample (the crossing's lists)
void skyBodyRecord( VkCommandBuffer cmd );        // their draws, after the sky's triangle (the worker)
void skyBodiesDone();                             // the crossing went or failed: nothing joined any more

Sky & sky()
{
	static Sky s;
	return s;
}

// the device-time parts (once): the sampler, the set layout, pool + set, the pipeline layout, both modules, the uniform
// buffer (host-coherent, mapped), the command buffer and its fence
bool skyStatic( std::string & why )
{
	Vk & v = vk();
	Sky & S = sky();
	if ( S.made )
		return true;
	const double t0 = nowMs();
	VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };  // GL's LUTs: LINEAR, CLAMP_TO_EDGE, one level
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.maxLod = 0.0f;
	if ( v.vkCreateSampler( v.dev, &sci, nullptr, &S.linear ) != VK_SUCCESS ) {
		why = "vkCreateSampler (the sky) failed";
		return false;
	}
	// sky_view_ps.spv.h: b0 / b31 uniform buffers, t0-3 at 64-67, s0-3 at 128-131 (vkframe_spirv.sh's shifts)
	VkDescriptorSetLayoutBinding b[10] = {};
	const std::uint32_t num[10] = { 0, 31, 64, 65, 66, 67, 128, 129, 130, 131 };
	for ( int k = 0; k < 10; k++ ) {
		b[k].binding = num[k];
		b[k].descriptorType = k < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : k < 6 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
		b[k].descriptorCount = 1;
		b[k].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	}
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = 10;
	lci.pBindings = b;
	VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2u * Sky::kSkyRing },
		{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 4u * Sky::kSkyRing },
		{ VK_DESCRIPTOR_TYPE_SAMPLER, 4u * Sky::kSkyRing } };
	VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = Sky::kSkyRing;
	pci.poolSizeCount = 3;
	pci.pPoolSizes = ps;
	if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &S.dsl ) != VK_SUCCESS
		|| v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &S.dpool ) != VK_SUCCESS ) {
		why = "the sky's descriptor set layout / pool failed";
		return false;
	}
	VkDescriptorSetLayout dsls[Sky::kSkyRing];
	for ( int r = 0; r < Sky::kSkyRing; r++ )
		dsls[r] = S.dsl;
	VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = S.dpool;
	dai.descriptorSetCount = Sky::kSkyRing;
	dai.pSetLayouts = dsls;
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &S.dsl;
	if ( v.vkAllocateDescriptorSets( v.dev, &dai, S.setRing ) != VK_SUCCESS
		|| v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &S.layout ) != VK_SUCCESS ) {
		why = "the sky's descriptor set / pipeline layout failed";
		return false;
	}
	S.set = S.setRing[0];
	auto module = [&]( const std::uint32_t * code, size_t bytes, VkShaderModule & out ) {
		VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		mci.codeSize = bytes;
		mci.pCode = code;
		return v.vkCreateShaderModule( v.dev, &mci, nullptr, &out ) == VK_SUCCESS;
	};
	if ( !module( vkframe_tone_view_vs_spv, sizeof( vkframe_tone_view_vs_spv ), S.vs )
		|| !module( vkframe_sky_view_ps_spv, sizeof( vkframe_sky_view_ps_spv ), S.ps ) ) {
		why = "the sky's shader modules failed";
		return false;
	}
	S.uboStride = ( ( kSkyLooseAt + VkDeviceSize( WwVkPresent::kSkyLooseBytes ) ) + 255ull ) & ~255ull;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = S.uboStride * VkDeviceSize( Sky::kSkyRing );
	bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	bool mapped = v.vkCreateBuffer( v.dev, &bci, nullptr, &S.ubo ) == VK_SUCCESS;
	if ( mapped ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, S.ubo, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		mapped = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &S.uboMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, S.ubo, S.uboMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, S.uboMem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
		S.uboPtr = static_cast<std::uint8_t *>( p );
	}
	if ( !mapped || !S.uboPtr ) {
		why = "the sky's uniform buffer failed";
		return false;
	}
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = Sky::kSkyRing;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, S.cmdRing ) != VK_SUCCESS ) {
		why = "the sky's command buffer ring failed";
		return false;
	}
	for ( int r = 0; r < Sky::kSkyRing; r++ ) {
		if ( v.vkCreateFence( v.dev, &fi, nullptr, &S.fenceRing[r] ) != VK_SUCCESS ) {
			why = "the sky's fence ring failed";
			return false;
		}
		S.pendingRing[r] = false;
	}
	S.ringIdx = 0;
	S.cmd = S.cmdRing[0];
	S.fence = S.fenceRing[0];
	S.buildMs = nowMs() - t0;
	S.made = true;
	return true;
}

void skySemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Sky & S = sky();
	if ( glAlive )
		for ( GLuint * s : { &S.glDoneGl, &S.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &S.glDone, &S.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	S.glDoneGl = S.vkDoneGl = 0;
	S.glDone = S.vkDone = VK_NULL_HANDLE;
	S.semCtx = nullptr;
}

bool skySems( std::string & why )
{
	Gl & g = gl();
	Sky & S = sky();
	if ( S.glDone && S.semCtx == g.ctx )
		return true;
	skySemsDrop( false );  // another context's names: that context went
	if ( !exportSem( S.glDone, S.glDoneGl, why ) || !exportSem( S.vkDone, S.vkDoneGl, why ) ) {
		skySemsDrop( true );
		return false;
	}
	S.semCtx = g.ctx;
	return true;
}

// the render pass (one RGBA16F colour at the frame's samples, LOAD / STORE, GENERAL) and the pipeline: one fragment a
// pixel writes every covered sample, as GL's quad does; no depth or stencil (GL draws the quad with both tests off)
bool skyPipes( int samples, std::string & why )
{
	Vk & v = vk();
	Sky & S = sky();
	if ( S.pass && S.pipeSamples == samples )
		return true;
	if ( S.pipe )
		v.vkDestroyPipeline( v.dev, S.pipe, nullptr );
	if ( S.pass )
		v.vkDestroyRenderPass( v.dev, S.pass, nullptr );
	S.pipe = VK_NULL_HANDLE;
	S.pass = VK_NULL_HANDLE;
	S.pipeSamples = 0;
	const double t0 = nowMs();
	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	VkAttachmentDescription at {};
	at.format = activeToneColorFormat();
	at.samples = sc;
	at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
	const VkAttachmentReference cr { 0, VK_IMAGE_LAYOUT_GENERAL };
	VkSubpassDescription sp {};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.colorAttachmentCount = 1;
	sp.pColorAttachments = &cr;
	VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rci.attachmentCount = 1;
	rci.pAttachments = &at;
	rci.subpassCount = 1;
	rci.pSubpasses = &sp;
	if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &S.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (the sky) failed";
		return false;
	}
	VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
	st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	st[0].module = S.vs;
	st[0].pName = "main";
	st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	st[1].module = S.ps;
	st[1].pName = "main";
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = sc;
	VkPipelineColorBlendAttachmentState cb {};
	cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cbs.attachmentCount = 1;
	cbs.pAttachments = &cb;
	const VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 2;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gp.stageCount = 2;
	gp.pStages = st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vps;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pColorBlendState = &cbs;
	gp.pDynamicState = &dy;
	gp.layout = S.layout;
	gp.renderPass = S.pass;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &S.pipe ) != VK_SUCCESS ) {
		why = "vkCreateGraphicsPipelines (the sky, " + std::to_string( samples ) + " samples) failed";
		return false;
	}
	S.pipeSamples = samples;
	S.pipelines = 1;
	S.buildMs += nowMs() - t0;
	toneCacheSave();
	return true;
}

// the worker: the sky's triangle into the tone frame, waiting GL's signal, signalling back, with the fence
bool skyWork( std::string & why )
{
	Vk & v = vk();
	Sky & S = sky();
	if ( !S.fb ) {
		why = "no framebuffer over the tone frame";
		return false;
	}
	v.vkResetFences( v.dev, 1, &S.fence );
	v.vkResetCommandBuffer( S.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( S.cmd, &bi );
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = S.pass;
	rbi.framebuffer = S.fb;
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( S.w ), std::uint32_t( S.h ) } };
	v.vkCmdBeginRenderPass( S.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
	// GL's viewport rows from the bottom = the image's rows from the top in memory: no flip (FragCoord.y = GL's)
	const VkViewport vp { float( S.vp[0] ), float( S.vp[1] ), float( S.vp[2] ), float( S.vp[3] ), 0.0f, 1.0f };
	const int x0 = std::clamp( S.vp[0], 0, S.w ), y0 = std::clamp( S.vp[1], 0, S.h );
	const int x1 = std::clamp( S.vp[0] + S.vp[2], 0, S.w ), y1 = std::clamp( S.vp[1] + S.vp[3], 0, S.h );
	const VkRect2D sc { { x0, y0 }, { std::uint32_t( std::max( x1 - x0, 0 ) ), std::uint32_t( std::max( y1 - y0, 0 ) ) } };
	v.vkCmdSetViewport( S.cmd, 0, 1, &vp );
	v.vkCmdSetScissor( S.cmd, 0, 1, &sc );
	v.vkCmdBindPipeline( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.pipe );
	v.vkCmdBindDescriptorSets( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.layout, 0, 1, &S.set, 0, nullptr );
	v.vkCmdDraw( S.cmd, 3, 1, 0, 0 );
	skyBodyRecord( S.cmd );  // lane VKFAR2 G2: the stars and the moon globe that joined, in GL's order
	v.vkCmdEndRenderPass( S.cmd );
	if ( v.vkEndCommandBuffer( S.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the sky) failed";
		return false;
	}
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &S.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &S.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &S.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, S.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the sky) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

// shutdown: the crossing's semaphores (GL's names) and the framebuffer; the pipelines stay with the device
void skyDrop()
{
	Sky & S = sky();
	bool anyPending = S.pending;
	for ( int r = 0; r < Sky::kSkyRing; r++ )
		anyPending = anyPending || S.pendingRing[r];
	if ( !S.glDone && !anyPending && !S.fb )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	S.pending = false;
	for ( int r = 0; r < Sky::kSkyRing; r++ )
		S.pendingRing[r] = false;
	S.held = false;
	skyBodiesDone();
	if ( S.fb )
		vk().vkDestroyFramebuffer( vk().dev, S.fb, nullptr );
	S.fb = VK_NULL_HANDLE;
	S.fbView = VK_NULL_HANDLE;
	S.fbPass = VK_NULL_HANDLE;
	S.fbW = S.fbH = 0;
	skySemsDrop( gl().ok && S.semCtx == gl().ctx );
}

/* the crossing: GL's frame so far and the LUT copies (and the bodies' twins) signalled -> the worker's sky and bodies ->
 * GL waits. false: why; nothing signals vkDone (GL does not wait it) */
bool skyCross( std::string & why )
{
	Sky & S = sky();
	Gl & g = gl();
	const bool native = view().native;
	std::vector<GLuint> tex;
	std::vector<GLenum> lay;
	if ( !native ) {
		tex = { tone().colorTex, S.lutTwin[0], S.lutTwin[1], S.lutTwin[2], S.lutTwin[3] };
		skyBodyTexNames( tex );
		lay.assign( tex.size(), kLayoutGeneral );
		g.signalSemaphore( S.glDoneGl, 0, nullptr, GLuint( tex.size() ), tex.data(), lay.data() );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.sky = true;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		why = W.toneWhy;
	}
	S.held = false;
	skyBodiesDone();
	if ( !ok )
		return false;
	if ( !native )
		g.waitSemaphore( S.vkDoneGl, 0, nullptr, GLuint( tex.size() ), tex.data(), lay.data() );
	S.pending = true;
	S.pendingRing[S.ringIdx] = true;
	return true;
}
}  // namespace

namespace WwVkPresent
{
bool skyRun( const SkyRun & t, std::string & why )
{
	Sky & S = sky();
	Tone & T = tone();
	Gl & g = gl();
	Vk & v = vk();
	const bool native = view().native;
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.st.fails++;
		S.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		S.broken = true;
		S.brokenWhy = "the sky on Vulkan broke: " + w;
		return refuse( S.brokenWhy );
	};
	const bool hold = skyBodiesTakeArm();  // lane VKFAR2 G2
	if ( S.held ) {  // a held crossing never sent (nothing was signalled): dropped, it drew nothing
		S.held = false;
		skyBodiesDone();
		S.st.flushFails++;
		S.st.bodyWhy = "a held sky crossing was never flushed (dropped)";
	}
	if ( S.broken )
		return refuse( S.brokenWhy );
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) )
		return refuse( "the present device or GL's entry points are not ready in this context" );
	if ( !toneFrameIs( t.color ) || !T.colorView )
		return refuse( "the draw target is not the shared tone frame" );
	if ( T.w != t.w || T.h != t.h )
		return refuse( "the sky's size is not the tone frame's" );
	if ( t.vp[2] < 1 || t.vp[3] < 1 )
		return refuse( "an empty viewport" );
	if ( !native && !g.copyImageSubData )
		return refuse( "no glCopyImageSubData (the LUTs' copies into their shared twins)" );
	std::string w;
	if ( !skyStatic( w ) || ( !native && !skySems( w ) ) || !skyPipes( T.samples, w ) )
		return breakOff( w );
	// Wave 278P: 3-slot ring eliminates per-frame synchronous GPU fence stall in skyRun
	S.ringIdx = ( S.ringIdx + 1 ) % Sky::kSkyRing;
	S.cmd = S.cmdRing[S.ringIdx];
	S.fence = S.fenceRing[S.ringIdx];
	S.set = S.setRing[S.ringIdx];
	if ( std::string fw; !fenceDone( S.fenceRing[S.ringIdx], S.pendingRing[S.ringIdx], "sky", fw ) )
		return refuse( fw );
	S.pendingRing[S.ringIdx] = false;
	// the four LUTs: native reads shared targets in place; GL copies into shared twins
	GLuint lutTex[4] = {};
	const Shared * sLut[4] = {};
	for ( int k = 0; k < 4; k++ ) {
		if ( native ) {
			sLut[k] = t.lutKey[k] ? sharedFind( t.lutKey[k] ) : nullptr;
			if ( !sLut[k] || !sLut[k]->view )
				return refuse( "a native sky LUT (" + std::to_string( k ) + ") has no view" );
		} else {
			if ( !t.lut[k] || !t.lutKey[k] || !sharedTarget( t.lutKey[k], 0, t.lutW[k], t.lutH[k], 1, kRgba16f, lutTex[k], w ) )
				return refuse( "a LUT's shared twin (" + std::to_string( k ) + "): " + ( w.empty() ? std::string( "no texture" ) : w ) );
			sLut[k] = sharedFind( t.lutKey[k] );
			if ( !sLut[k] || !sLut[k]->view )
				return refuse( "a LUT's shared twin has no view" );
		}
	}
	if ( !native )
		for ( int k = 0; k < 4; k++ )
			g.copyImageSubData( t.lut[k], kTexture2D, 0, 0, 0, 0, lutTex[k], kTexture2D, 0, 0, 0, 0, t.lutW[k], t.lutH[k], 1 );
	// the framebuffer over the frame (made again each run: the tone frame may be remade between runs)
	// Wave 278P: Cache framebuffer over (T.colorView, S.pass, T.w, T.h)
	if ( !S.fb || S.fbView != T.colorView || S.fbPass != S.pass || S.fbW != T.w || S.fbH != T.h ) {
		for ( int r = 0; r < Sky::kSkyRing; r++ ) {
			if ( S.pendingRing[r] ) {
				std::string fw;
				fenceDone( S.fenceRing[r], true, "sky fb", fw );
				S.pendingRing[r] = false;
			}
		}
		if ( S.fb )
			v.vkDestroyFramebuffer( v.dev, S.fb, nullptr );
		S.fb = VK_NULL_HANDLE;
		VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fci.renderPass = S.pass;
		fci.attachmentCount = 1;
		fci.pAttachments = &T.colorView;
		fci.width = std::uint32_t( T.w );
		fci.height = std::uint32_t( T.h );
		fci.layers = 1;
		if ( v.vkCreateFramebuffer( v.dev, &fci, nullptr, &S.fb ) != VK_SUCCESS )
			return breakOff( "the sky's framebuffer over the tone frame failed" );
		S.fbView = T.colorView;
		S.fbPass = S.pass;
		S.fbW = T.w;
		S.fbH = T.h;
	}
	// the uniforms and the set (the fence above: the GPU no longer reads either)
	const VkDeviceSize uboBase = VkDeviceSize( S.ringIdx ) * S.uboStride;
	std::memcpy( S.uboPtr + uboBase, t.global, size_t( kSkyGlobalBytes ) );
	std::memcpy( S.uboPtr + uboBase + kSkyLooseAt, t.loose, size_t( kSkyLooseBytes ) );
	VkDescriptorBufferInfo bi[2] = { { S.ubo, uboBase, VkDeviceSize( kSkyGlobalBytes ) }, { S.ubo, uboBase + kSkyLooseAt, VkDeviceSize( kSkyLooseBytes ) } };
	VkDescriptorImageInfo ii[8] = {};
	VkWriteDescriptorSet ws[10] = {};
	// HLSL t0 atTransTex, t1 atMsTex, t2 atSunView, t3 atMoonView = SkyRun's lut 0, 1, 2, 3
	for ( int k = 0; k < 10; k++ ) {
		ws[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[k].dstSet = S.set;
		ws[k].descriptorCount = 1;
		if ( k < 2 ) {
			ws[k].dstBinding = k ? 31 : 0;
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			ws[k].pBufferInfo = &bi[k];
		} else if ( k < 6 ) {
			ii[k - 2].imageView = sLut[k - 2]->view;
			ii[k - 2].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			ws[k].dstBinding = std::uint32_t( 64 + k - 2 );
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			ws[k].pImageInfo = &ii[k - 2];
		} else {
			ii[k - 2].sampler = S.linear;
			ws[k].dstBinding = std::uint32_t( 128 + k - 6 );
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			ws[k].pImageInfo = &ii[k - 2];
		}
	}
	v.vkUpdateDescriptorSets( v.dev, 10, ws, 0, nullptr );
	S.w = t.w;
	S.h = t.h;
	std::memcpy( S.vp, t.vp, sizeof( S.vp ) );
	for ( int k = 0; k < 4; k++ ) {
		S.lutGl[k] = t.lut[k];
		S.lutTwin[k] = lutTex[k];
		S.lutView[k] = sLut[k]->view;
	}
	// lane VKFAR2 G2: armed, the crossing waits for the bodies (skyBodiesFlush sends it); else it goes now
	if ( hold ) {
		S.held = true;
	} else if ( !skyCross( w ) ) {
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws its quad this frame
	}
	const double ms = nowMs() - t0;
	S.st.runs++;
	S.st.cpuMs += ms;
	S.st.maxMs = std::max( S.st.maxMs, ms );
	return true;
}

void skyOnGl( const char * why )
{
	WwVkPresent::glGuard( "sky", 1 );  // lane VKFLIGHT4: the view GL guard
	Sky & S = sky();
	S.st.gl++;
	S.st.glWhy = why ? why : "";
}

SkyStat takeSkyStat()
{
	Sky & S = sky();
	SkyStat s = S.st;
	s.pipelines = S.pipelines;
	s.buildMs = S.buildMs;
	if ( S.broken && s.failWhy.empty() )
		s.failWhy = S.brokenWhy;
	S.st = SkyStat();
	return s;
}
}  // namespace WwVkPresent

// lane VKAIR1 (rows L5, L6): the air's sky pass (cell_volsky) and the clouds' march + resolve as Vulkan fragment passes,
// one crossing a pass on the present worker. Inputs GL owns go over as shared twins (a level each, glCopyImageSubData).
namespace
{
enum FxProgId { kFxVolsky, kFxMarch, kFxMarchA, kFxResolve, kFxResolveA, kFxFly, kFxFlyA, kFxProgs };
constexpr int kFxMaxTex = WwVkPresent::kCloudMaxTex;
constexpr VkDeviceSize kFxLooseAt = 512;  // b31 past b0 (336), on any minUniformBufferOffsetAlignment up to 256

struct FxProg
{
	static constexpr int kProgRing = 4;
	const std::uint32_t * code = nullptr;
	size_t bytes = 0;
	int ntex = 0, looseBytes = 0;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkDescriptorSet setRing[kProgRing] = {};
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule ps = VK_NULL_HANDLE;
	VkBuffer ubo = VK_NULL_HANDLE;  // b0 at 0, b31 at kFxLooseAt (4-slot ring)
	VkDeviceMemory uboMem = VK_NULL_HANDLE;
	std::uint8_t * uboPtr = nullptr;
	VkDeviceSize uboStride = 0;
	int ringIdx = 0;
	VkPipeline pipe[2] = {};  // the air: [0] no blend, [1] premultiplied over the sky; the clouds: [0]
	int pipeSamples = 0;
};

struct Fx
{
	bool made = false, broken[2] = {};
	std::string brokenWhy[2];
	VkSampler smp[WwVkPresent::kFxSamplers] = {};
	VkShaderModule vs = VK_NULL_HANDLE;
	FxProg prog[kFxProgs];
	// zero textures for an unbound slot (GL's unbound unit reads 0, 0, 0, 1): a 2D (also as a 1-layer array) and a 3D
	VkImage dummy2 = VK_NULL_HANDLE, dummy3 = VK_NULL_HANDLE;
	VkDeviceMemory dummy2Mem = VK_NULL_HANDLE, dummy3Mem = VK_NULL_HANDLE;
	VkImageView d2 = VK_NULL_HANDLE, d2a = VK_NULL_HANDLE, d3 = VK_NULL_HANDLE;
	double dummyMb = 0.0;
	VkRenderPass airPass = VK_NULL_HANDLE, cloudPass = VK_NULL_HANDLE;
	int airSamples = 0;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	static constexpr int kFxRing = 12;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;
	VkCommandBuffer cmdRing[kFxRing] = {};
	VkFence fenceRing[kFxRing] = {};
	bool pendingRing[kFxRing] = {};
	int ringSlot = 0;
	int kindSlot[32] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
		-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
	// this run's job, written by the drawing thread before the hand
	int kind = 0;  // 0 the air, 1 the clouds, 2 the far dots (lane VKFAR1), 3 the far cards (lane VKFAR2), 4 the water draw (lane VKWATER3), 6 the fog bloom (lane VKFAR2), 8 rain / snow (lane VKFAR2), 9 the far ground (lane VKFAR3), 10 the underwater fog (lane VKWATER4), 11 the TAA mask's reactive pass (lane VKFAR7), 12 the cloud shadow map (lane VKCLOUD3), 13 the cloud map (lane VKCLOUD4), 14 the farthest depth (lane VKSMALL2), 15 the shading rate images (lane VKSMALL3), 16 the soft-effect layer (lane VKSMALL5), 17 the lightning strips' preview (lane VKOBJ15), 18 far ground mode 2 (lane VKGROUND3), 19 the fly box's bake (lane VKCLOUD5), 21 / 22 the far LOD rings' RT / DG twins (lane VKFAR26), 23 / 24 the far ground's RT / DG twins (lane VKGROUND11)
	VkFramebuffer fbAir = VK_NULL_HANDLE, fbM = VK_NULL_HANDLE, fbR = VK_NULL_HANDLE;
	VkFramebuffer fbAirRing[kFxRing] = {}, fbMRing[kFxRing] = {}, fbRRing[kFxRing] = {};
	int w = 0, h = 0, vp[4] = {}, stencilRef = 1, march = kFxMarch, resolve = kFxResolve, mw = 0, mh = 0, hw = 0, hh = 0;
	bool blend = false, skipMarch = false;
	int pipelines = 0;
	double buildMs = 0.0;
	WwVkPresent::FxStat st[2];
	std::map<std::uintptr_t, std::pair<GLuint, std::uint64_t>> still;  // twin key -> the source copied, at which sharedGen
	// lane VKFLIGHT18: fxWork's GPU time by kind (TOP to BOTTOM of the crossing's command buffer, after GL's semaphore), read
	// at the next fxWork (its fence waited by then; not ready: the sample is dropped and counted)
	VkQueryPool ts = VK_NULL_HANDLE;
	int tsKind = -1;
	std::mutex gpuLock;
	double gpuMs[32] = {};
	int gpuN[32] = {}, gpuMiss = 0;
};

Fx & fx()
{
	static Fx f;
	return f;
}

bool fxModule( const std::uint32_t * code, size_t bytes, VkShaderModule & out )
{
	Vk & v = vk();
	VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	mci.codeSize = bytes;
	mci.pCode = code;
	return v.vkCreateShaderModule( v.dev, &mci, nullptr, &out ) == VK_SUCCESS;
}

// the device-time parts (once): samplers, the zero textures, per program its set, layout, module and uniform buffer
bool fxStatic( std::string & why )
{
	Vk & v = vk();
	Fx & F = fx();
	if ( F.made )
		return true;
	const double t0 = nowMs();
	// GL's sampling states of the inputs: LUTs / volumes LINEAR CLAMP, the tile NEAREST, the noise trilinear REPEAT
	for ( int k = 0; k < WwVkPresent::kFxSamplers; k++ ) {
		const bool nearest = k == WwVkPresent::kFxNearestClamp || k == WwVkPresent::kFxNearestRepeat;
		const bool mipped = k == WwVkPresent::kFxMipRepeat || k == WwVkPresent::kFxMipRepeatAniso || k == WwVkPresent::kFxMipClamp;
		const bool repeat = k == WwVkPresent::kFxLinearRepeat || ( mipped && k != WwVkPresent::kFxMipClamp ) || k == WwVkPresent::kFxNearestRepeat;
		VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = sci.minFilter = nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
		sci.mipmapMode = mipped ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.maxLod = mipped ? VK_LOD_CLAMP_NONE : 0.0f;
		if ( k == WwVkPresent::kFxMipRepeatAniso && v.anisotropy ) {  // lane VKWATER2: GL's aniso 16 (VKOBJ2's feature)
			sci.anisotropyEnable = VK_TRUE;
			sci.maxAnisotropy = std::min( 16.0f, v.maxAniso );
		}
		if ( v.vkCreateSampler( v.dev, &sci, nullptr, &F.smp[k] ) != VK_SUCCESS ) {
			why = "vkCreateSampler (the air / clouds) failed";
			return false;
		}
	}
	F.prog[kFxVolsky].code = vkframe_volsky_view_ps_spv;
	F.prog[kFxVolsky].bytes = sizeof( vkframe_volsky_view_ps_spv );
	F.prog[kFxVolsky].ntex = 7;
	F.prog[kFxVolsky].looseBytes = WwVkPresent::kT_volskyBytes;
	F.prog[kFxMarch].code = vkframe_cloud_march_view_ps_spv;
	F.prog[kFxMarch].bytes = sizeof( vkframe_cloud_march_view_ps_spv );
	F.prog[kFxMarch].ntex = 14;	// Milestone B: + t13 cvPrevAux
	F.prog[kFxMarch].looseBytes = WwVkPresent::kT_marchBytes;
	F.prog[kFxMarchA].code = vkframe_cloud_march_a_view_ps_spv;
	F.prog[kFxMarchA].bytes = sizeof( vkframe_cloud_march_a_view_ps_spv );
	F.prog[kFxMarchA].ntex = 15;	// Milestone B: + t14 cvPrevAux
	F.prog[kFxMarchA].looseBytes = WwVkPresent::kT_march_aBytes;
	F.prog[kFxResolve].code = vkframe_cloud_resolve_view_ps_spv;
	F.prog[kFxResolve].bytes = sizeof( vkframe_cloud_resolve_view_ps_spv );
	F.prog[kFxResolve].ntex = 5;	// Milestone B: + t4 cvScene
	F.prog[kFxResolve].looseBytes = WwVkPresent::kT_resolveBytes;
	F.prog[kFxResolveA].code = vkframe_cloud_resolve_a_view_ps_spv;
	F.prog[kFxResolveA].bytes = sizeof( vkframe_cloud_resolve_a_view_ps_spv );
	F.prog[kFxResolveA].ntex = 5;	// Milestone B: + t4 cvScene
	F.prog[kFxResolveA].looseBytes = WwVkPresent::kT_resolve_aBytes;
	F.prog[kFxFly].code = vkframe_cloud_fly_view_ps_spv;
	F.prog[kFxFly].bytes = sizeof( vkframe_cloud_fly_view_ps_spv );
	F.prog[kFxFly].ntex = WwVkPresent::kFlyTex;
	F.prog[kFxFly].looseBytes = WwVkPresent::kT_flyBytes;
	F.prog[kFxFlyA].code = vkframe_cloud_fly_a_view_ps_spv;
	F.prog[kFxFlyA].bytes = sizeof( vkframe_cloud_fly_a_view_ps_spv );
	F.prog[kFxFlyA].ntex = WwVkPresent::kFlyTex;
	F.prog[kFxFlyA].looseBytes = WwVkPresent::kT_fly_aBytes;
	if ( !fxModule( vkframe_tone_view_vs_spv, sizeof( vkframe_tone_view_vs_spv ), F.vs ) ) {
		why = "the air / clouds' vertex module failed";
		return false;
	}
	for ( FxProg & P : F.prog ) {
		// b0 / b31 uniform buffers, t0.. at 64.., s0.. at 128.. (vkframe_spirv.sh's shifts)
		VkDescriptorSetLayoutBinding b[2 + 2 * kFxMaxTex] = {};
		const int nb = 2 + 2 * P.ntex;
		for ( int k = 0; k < nb; k++ ) {
			b[k].binding = k < 2 ? ( k ? 31u : 0u ) : k < 2 + P.ntex ? std::uint32_t( 64 + k - 2 ) : std::uint32_t( 128 + k - 2 - P.ntex );
			b[k].descriptorType = k < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : k < 2 + P.ntex ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLER;
			b[k].descriptorCount = 1;
			b[k].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		}
		VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
		lci.bindingCount = std::uint32_t( nb );
		lci.pBindings = b;
		VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2u * FxProg::kProgRing },
			{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, std::uint32_t( P.ntex ) * FxProg::kProgRing },
			{ VK_DESCRIPTOR_TYPE_SAMPLER, std::uint32_t( P.ntex ) * FxProg::kProgRing } };
		VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		pci.maxSets = FxProg::kProgRing;
		pci.poolSizeCount = 3;
		pci.pPoolSizes = ps;
		if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &P.dsl ) != VK_SUCCESS
			|| v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &P.dpool ) != VK_SUCCESS ) {
			why = "the air / clouds' descriptor set layout / pool failed";
			return false;
		}
		VkDescriptorSetLayout dsls[FxProg::kProgRing];
		for ( int r = 0; r < FxProg::kProgRing; r++ )
			dsls[r] = P.dsl;
		VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		dai.descriptorPool = P.dpool;
		dai.descriptorSetCount = FxProg::kProgRing;
		dai.pSetLayouts = dsls;
		VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		plci.setLayoutCount = 1;
		plci.pSetLayouts = &P.dsl;
		if ( v.vkAllocateDescriptorSets( v.dev, &dai, P.setRing ) != VK_SUCCESS
			|| v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &P.layout ) != VK_SUCCESS ) {
			why = "the air / clouds' descriptor set / pipeline layout failed";
			return false;
		}
		P.set = P.setRing[0];
		if ( !fxModule( P.code, P.bytes, P.ps ) ) {
			why = "the air / clouds' fragment module failed";
			return false;
		}
		P.uboStride = ( ( kFxLooseAt + VkDeviceSize( P.looseBytes ) ) + 255ull ) & ~255ull;
		VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
		bci.size = P.uboStride * VkDeviceSize( FxProg::kProgRing );
		bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
		bool mapped = v.vkCreateBuffer( v.dev, &bci, nullptr, &P.ubo ) == VK_SUCCESS;
		if ( mapped ) {
			VkMemoryRequirements br {};
			v.vkGetBufferMemoryRequirements( v.dev, P.ubo, &br );
			VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
			ai.allocationSize = br.size;
			ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
			void * p = nullptr;
			mapped = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &P.uboMem ) == VK_SUCCESS
				&& v.vkBindBufferMemory( v.dev, P.ubo, P.uboMem, 0 ) == VK_SUCCESS
				&& v.vkMapMemory( v.dev, P.uboMem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
			P.uboPtr = static_cast<std::uint8_t *>( p );
		}
		if ( !mapped || !P.uboPtr ) {
			why = "the air / clouds' uniform buffer failed";
			return false;
		}
		std::memset( P.uboPtr, 0, size_t( bci.size ) );
	}
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = std::uint32_t( Fx::kFxRing );
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, F.cmdRing ) != VK_SUCCESS ) {
		why = "the air / clouds' command buffers failed";
		return false;
	}
	for ( int r = 0; r < Fx::kFxRing; r++ ) {
		if ( v.vkCreateFence( v.dev, &fi, nullptr, &F.fenceRing[r] ) != VK_SUCCESS ) {
			why = "the air / clouds' fences failed";
			return false;
		}
		F.pendingRing[r] = false;
	}
	F.ringSlot = 0;
	F.cmd = F.cmdRing[0];
	F.fence = F.fenceRing[0];
	for ( int & ks : F.kindSlot )
		ks = -1;
	// the zero textures, cleared once to (0, 0, 0, 1) and left GENERAL (the queue is the worker's: drained first)
	if ( !makeLocal( F.dummy2, F.dummy2Mem, VK_IMAGE_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1, F.dummyMb )
		|| !makeLocal( F.dummy3, F.dummy3Mem, VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 1, F.dummyMb ) ) {
		why = "the air / clouds' zero textures failed";
		return false;
	}
	F.d2 = imageView( F.dummy2, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	F.d2a = imageView( F.dummy2, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	F.d3 = imageView( F.dummy3, VK_IMAGE_VIEW_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT );
	if ( !F.d2 || !F.d2a || !F.d3 ) {
		why = "the air / clouds' zero texture views failed";
		return false;
	}
	drain();
	v.vkResetCommandBuffer( F.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( F.cmd, &bi );
	const VkImageSubresourceRange rr { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageMemoryBarrier ib[2] = { { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }, { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER } };
	for ( int k = 0; k < 2; k++ ) {
		ib[k].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		ib[k].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		ib[k].newLayout = VK_IMAGE_LAYOUT_GENERAL;
		ib[k].srcQueueFamilyIndex = ib[k].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		ib[k].image = k ? F.dummy3 : F.dummy2;
		ib[k].subresourceRange = rr;
	}
	v.vkCmdPipelineBarrier( F.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, ib );
	VkClearColorValue zero {};
	zero.float32[3] = 1.0f;
	v.vkCmdClearColorImage( F.cmd, F.dummy2, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rr );
	v.vkCmdClearColorImage( F.cmd, F.dummy3, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rr );
	VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
	mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	v.vkCmdPipelineBarrier( F.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
	if ( v.vkEndCommandBuffer( F.cmd ) != VK_SUCCESS || !oneShot( F.cmd, F.fence ) ) {
		why = "the air / clouds' zero texture clear failed";
		return false;
	}
	F.buildMs = nowMs() - t0;
	F.made = true;
	return true;
}

void fxSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Fx & F = fx();
	if ( glAlive )
		for ( GLuint * s : { &F.glDoneGl, &F.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &F.glDone, &F.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	F.glDoneGl = F.vkDoneGl = 0;
	F.glDone = F.vkDone = VK_NULL_HANDLE;
	F.semCtx = nullptr;
}

bool fxSems( std::string & why )
{
	if ( view().native )
		return true;
	Gl & g = gl();
	Fx & F = fx();
	if ( F.glDone && F.semCtx == g.ctx )
		return true;
	fxSemsDrop( false );  // another context's names: that context went
	if ( !exportSem( F.glDone, F.glDoneGl, why ) || !exportSem( F.vkDone, F.vkDoneGl, why ) ) {
		fxSemsDrop( true );
		return false;
	}
	F.semCtx = g.ctx;
	return true;
}

// one pipeline: the tone frame's vertex triangle, the program's fragment, cull none, dynamic viewport + scissor
bool fxPipe( FxProg & P, VkRenderPass pass, int samples, int outs, bool air, bool blend, VkPipeline & out, std::string & why )
{
	Vk & v = vk();
	const VkSampleCountFlagBits sc = VkSampleCountFlagBits( samples );
	VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
		{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
	st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	st[0].module = fx().vs;
	st[0].pName = "main";
	st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	st[1].module = P.ps;
	st[1].pName = "main";
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = sc;
	// the air: GL's state in wwVolAirSkyDraw: no depth test or write; stencil ALWAYS, REPLACE, write mask 0x03, the
	// reference dynamic (1; the gate's red 2)
	VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	ds.stencilTestEnable = VK_TRUE;
	ds.front.failOp = ds.front.depthFailOp = VK_STENCIL_OP_KEEP;
	ds.front.passOp = VK_STENCIL_OP_REPLACE;
	ds.front.compareOp = VK_COMPARE_OP_ALWAYS;
	ds.front.compareMask = 0xFF;
	ds.front.writeMask = 0x03;
	ds.back = ds.front;
	VkPipelineColorBlendAttachmentState cb[2] = {};
	for ( VkPipelineColorBlendAttachmentState & c : cb )
		c.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
	if ( blend ) {  // glBlendFuncSeparate( ONE, ONE_MINUS_SRC_ALPHA, ZERO, ONE )
		cb[0].blendEnable = VK_TRUE;
		cb[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
		cb[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		cb[0].colorBlendOp = VK_BLEND_OP_ADD;
		cb[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
		cb[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		cb[0].alphaBlendOp = VK_BLEND_OP_ADD;
	}
	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	cbs.attachmentCount = std::uint32_t( outs );
	cbs.pAttachments = cb;
	const VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_STENCIL_REFERENCE };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = air ? 3 : 2;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gp.stageCount = 2;
	gp.pStages = st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vps;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pDepthStencilState = air ? &ds : nullptr;
	gp.pColorBlendState = &cbs;
	gp.pDynamicState = &dy;
	gp.layout = P.layout;
	gp.renderPass = pass;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &out ) != VK_SUCCESS ) {
		why = std::string( "vkCreateGraphicsPipelines (" ) + ( air ? "the air" : "the clouds" ) + ") failed";
		return false;
	}
	fx().pipelines++;
	return true;
}

/* the render passes: the air's (the tone frame's RGBA16F colour + its D24S8, the frame's samples, LOAD / STORE, GENERAL)
 * and the clouds' (RGBA16F + RG32F, 1 sample, LOAD / STORE, GENERAL; the march and the resolve share it) */
bool fxPasses( int samples, std::string & why )
{
	Vk & v = vk();
	Fx & F = fx();
	const double t0 = nowMs();
	bool built = false;
	if ( !F.airPass || F.airSamples != samples ) {
		for ( VkPipeline & p : F.prog[kFxVolsky].pipe )
			if ( p ) {
				v.vkDestroyPipeline( v.dev, p, nullptr );
				p = VK_NULL_HANDLE;
			}
		if ( F.airPass )
			v.vkDestroyRenderPass( v.dev, F.airPass, nullptr );
		F.airPass = VK_NULL_HANDLE;
		F.airSamples = 0;
		VkAttachmentDescription at[2] = {};
		at[0].format = activeToneColorFormat();
		at[1].format = activeDsFormat();
		for ( VkAttachmentDescription & a : at ) {
			a.samples = VkSampleCountFlagBits( samples );
			a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			a.storeOp = a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
			a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		}
		const VkAttachmentReference cr { 0, VK_IMAGE_LAYOUT_GENERAL }, dr { 1, VK_IMAGE_LAYOUT_GENERAL };
		VkSubpassDescription sp {};
		sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sp.colorAttachmentCount = 1;
		sp.pColorAttachments = &cr;
		sp.pDepthStencilAttachment = &dr;
		VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rci.attachmentCount = 2;
		rci.pAttachments = at;
		rci.subpassCount = 1;
		rci.pSubpasses = &sp;
		if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &F.airPass ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (the air) failed";
			return false;
		}
		FxProg & P = F.prog[kFxVolsky];
		if ( !fxPipe( P, F.airPass, samples, 1, true, false, P.pipe[0], why ) || !fxPipe( P, F.airPass, samples, 1, true, true, P.pipe[1], why ) )
			return false;
		F.airSamples = samples;
		built = true;
	}
	if ( !F.cloudPass ) {
		VkAttachmentDescription at[2] = {};
		at[0].format = VK_FORMAT_R16G16B16A16_SFLOAT;
		at[1].format = VK_FORMAT_R32G32B32A32_SFLOAT;	// Milestone B: RGBA32F aux (D_km, sceneDist_km, flashW, hp/fill)
		for ( VkAttachmentDescription & a : at ) {
			a.samples = VK_SAMPLE_COUNT_1_BIT;
			a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		}
		const VkAttachmentReference cr[2] = { { 0, VK_IMAGE_LAYOUT_GENERAL }, { 1, VK_IMAGE_LAYOUT_GENERAL } };
		VkSubpassDescription sp {};
		sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sp.colorAttachmentCount = 2;
		sp.pColorAttachments = cr;
		VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rci.attachmentCount = 2;
		rci.pAttachments = at;
		rci.subpassCount = 1;
		rci.pSubpasses = &sp;
		if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &F.cloudPass ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (the clouds) failed";
			return false;
		}
		for ( int k = kFxMarch; k < kFxProgs; k++ )
			if ( !fxPipe( F.prog[k], F.cloudPass, 1, 2, false, false, F.prog[k].pipe[0], why ) )
				return false;
		built = true;
	}
	if ( built ) {
		F.buildMs += nowMs() - t0;
		toneCacheSave();
	}
	return true;
}

void fxDraw( FxProg & P, VkPipeline pipe, VkFramebuffer fb, VkRenderPass pass, int fw, int fh, const int vp[4], int stencilRef )
{
	Vk & v = vk();
	Fx & F = fx();
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = pass;
	rbi.framebuffer = fb;
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( fw ), std::uint32_t( fh ) } };
	v.vkCmdBeginRenderPass( F.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
	// GL's viewport rows from the bottom = the image's rows from the top in memory: no flip (FragCoord.y = GL's)
	const VkViewport vpt { float( vp[0] ), float( vp[1] ), float( vp[2] ), float( vp[3] ), 0.0f, 1.0f };
	const int x0 = std::clamp( vp[0], 0, fw ), y0 = std::clamp( vp[1], 0, fh );
	const int x1 = std::clamp( vp[0] + vp[2], 0, fw ), y1 = std::clamp( vp[1] + vp[3], 0, fh );
	const VkRect2D sc { { x0, y0 }, { std::uint32_t( std::max( x1 - x0, 0 ) ), std::uint32_t( std::max( y1 - y0, 0 ) ) } };
	v.vkCmdSetViewport( F.cmd, 0, 1, &vpt );
	v.vkCmdSetScissor( F.cmd, 0, 1, &sc );
	v.vkCmdBindPipeline( F.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe );
	if ( stencilRef >= 0 )
		v.vkCmdSetStencilReference( F.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, std::uint32_t( stencilRef ) );
	v.vkCmdBindDescriptorSets( F.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P.layout, 0, 1, &P.set, 0, nullptr );
	v.vkCmdDraw( F.cmd, 3, 1, 0, 0 );
	v.vkCmdEndRenderPass( F.cmd );
}

// lane VKFLIGHT18: the last crossing's GPU ms into its kind, then this crossing's TOP timestamp (fxWork, after Begin)
static void fxStampBegin()
{
	Vk & v = vk();
	Fx & F = fx();
	if ( !F.ts && v.tsPeriod > 0.0f && v.vkCreateQueryPool && v.vkCmdWriteTimestamp && v.vkCmdResetQueryPool && v.vkGetQueryPoolResults ) {
		VkQueryPoolCreateInfo qi { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
		qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
		qi.queryCount = 2;
		if ( v.vkCreateQueryPool( v.dev, &qi, nullptr, &F.ts ) != VK_SUCCESS ) {
			F.ts = VK_NULL_HANDLE;
			v.tsPeriod = 0.0f;
		}
	}
	if ( !F.ts )
		return;
	if ( F.tsKind >= 0 ) {
		std::uint64_t t[2] = {};
		const bool got = v.vkGetQueryPoolResults( v.dev, F.ts, 0, 2, sizeof( t ), t, sizeof( t[0] ), VK_QUERY_RESULT_64_BIT ) == VK_SUCCESS
			&& t[1] >= t[0];
		std::lock_guard<std::mutex> lk( F.gpuLock );
		if ( got ) {
			F.gpuMs[F.tsKind & 31] += double( t[1] - t[0] ) * double( v.tsPeriod ) * 1e-6;
			F.gpuN[F.tsKind & 31]++;
		} else
			F.gpuMiss++;
		F.tsKind = -1;
	}
	v.vkCmdResetQueryPool( F.cmd, F.ts, 0, 2 );
	v.vkCmdWriteTimestamp( F.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, F.ts, 0 );
}

// the worker: the air's triangle into the tone frame, or the march then the resolve, waiting GL's signal, signalling back
bool fxWork( std::string & why )
{
	Vk & v = vk();
	Fx & F = fx();
	v.vkResetFences( v.dev, 1, &F.fence );
	v.vkResetCommandBuffer( F.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( F.cmd, &bi );
	const bool nativeBarrier = view().native;
	if ( nativeBarrier ) {
		// Wave 278D: GPU-only barrier between back-to-back Fx ring submissions (zero CPU fence stall between passes)
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
			| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
		v.vkCmdPipelineBarrier( F.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
	}
	if ( !nativeBarrier )
		fxStampBegin();
	if ( F.kind == 0 ) {
		if ( !F.fbAir ) {
			v.vkEndCommandBuffer( F.cmd );
			why = "no framebuffer over the tone frame";
			return false;
		}
		FxProg & P = F.prog[kFxVolsky];
		fxDraw( P, P.pipe[F.blend ? 1 : 0], F.fbAir, F.airPass, F.w, F.h, F.vp, F.stencilRef );
	} else if ( F.kind == 2 ) {  // lane VKFAR1: the far dots
		if ( !farRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 3 ) {  // lane VKFAR2: the far cards
		if ( !fcRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 4 || F.kind == 5 || F.kind == 9 || F.kind == 18 || F.kind == 21 || F.kind == 22 || F.kind == 23 || F.kind == 24 || F.kind == 25 || F.kind == 26 ) {  // lane VKGROUND18: 25 / 26 mode 2's RT / DG; lane VKGROUND3: 18 far ground mode 2; lane VKWATER3: the shaded water draw; lane VKFAR2: 5 the far LOD rings; lane VKFAR3: 9 the far ground; VKFAR26: 21 / 22 the rings' RT / DG twins
		if ( !waterRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 6 ) {  // lane VKFAR2 (row P4b): the fog bloom's target
		if ( !fbRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 7 ) {  // lane VKFAR2 (row P8): the clouds in front of the scene
		if ( !cfRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 8 ) {  // lane VKFAR2 (row L8): rain / snow
		if ( !precipRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 10 ) {  // lane VKWATER4 (L7): the underwater fog, its per-pixel and per-sample draws
		if ( !underRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 11 ) {  // lane VKFAR7: the TAA mask's reactive pass
		if ( !taRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 12 ) {  // lane VKCLOUD3: the cloud shadow map's build
		if ( !csRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 13 ) {  // lane VKCLOUD4: the cloud map's build
		if ( !cmRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 14 ) {  // lane VKSMALL2: the frame's farthest depth (cellhdr.cpp depthMaxMake)
		if ( !dmRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 15 ) {  // lane VKSMALL3: the shading rate images (cellvrs.cpp wwCellVrsBuild)
		if ( !vrsRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 16 ) {  // lane VKSMALL5: the soft-effect layer (cellfxres.cpp steps 1 and 3)
		if ( !fxresRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 17 ) {  // lane VKOBJ15: the lightning strips' preview
		if ( !boltRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else if ( F.kind == 19 ) {  // lane VKCLOUD5: the fly box's bake, one render pass a slice
		if ( !flyBakeRecord( why ) ) {
			v.vkEndCommandBuffer( F.cmd );
			return false;
		}
	} else {
		if ( !F.fbR || ( !F.skipMarch && !F.fbM ) ) {
			v.vkEndCommandBuffer( F.cmd );
			why = "no framebuffer over the clouds' targets";
			return false;
		}
		if ( !F.skipMarch ) {
			const int vm[4] = { 0, 0, F.mw, F.mh };
			fxDraw( F.prog[F.march], F.prog[F.march].pipe[0], F.fbM, F.cloudPass, F.mw, F.mh, vm, -1 );
			VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };  // the march's targets written -> the resolve reads them
			mb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			v.vkCmdPipelineBarrier( F.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0,
				nullptr, 0, nullptr );
		}
		const int vr[4] = { 0, 0, F.hw, F.hh };
		fxDraw( F.prog[F.resolve], F.prog[F.resolve].pipe[0], F.fbR, F.cloudPass, F.hw, F.hh, vr, -1 );
	}
	if ( F.ts && !nativeBarrier )
		v.vkCmdWriteTimestamp( F.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, F.ts, 1 );
	if ( v.vkEndCommandBuffer( F.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the air / clouds) failed";
		return false;
	}
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &F.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &F.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &F.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, F.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the air / clouds) returned " + std::to_string( int( r ) );
		return false;
	}
	if ( F.ts && !nativeBarrier )
		F.tsKind = F.kind;
	return true;
}

// shutdown: the crossing's semaphores (GL's names) and the framebuffers; the pipelines stay with the device
void fxDrop()
{
	Fx & F = fx();
	bool anyPending = F.pending;
	for ( int r = 0; r < Fx::kFxRing; r++ )
		anyPending = anyPending || F.pendingRing[r];
	if ( !F.glDone && !anyPending && !F.fbAir && !F.fbM && !F.fbR )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	F.pending = false;
	for ( int r = 0; r < Fx::kFxRing; r++ )
		F.pendingRing[r] = false;
	for ( int & ks : F.kindSlot )
		ks = -1;
	for ( int r = 0; r < Fx::kFxRing; r++ ) {
		for ( VkFramebuffer * fb : { &F.fbAirRing[r], &F.fbMRing[r], &F.fbRRing[r] } ) {
			if ( *fb )
				vk().vkDestroyFramebuffer( vk().dev, *fb, nullptr );
			*fb = VK_NULL_HANDLE;
		}
	}
	F.fbAir = F.fbM = F.fbR = VK_NULL_HANDLE;
	F.still.clear();
	fcDrawDrop();
	fxSemsDrop( gl().ok && F.semCtx == gl().ctx );
}

// a framebuffer over views (made again each run: the targets may be remade between runs)
bool fxFb( VkFramebuffer & fb, VkRenderPass pass, const VkImageView * views, int n, int w, int h )
{
	Vk & v = vk();
	if ( fb )
		v.vkDestroyFramebuffer( v.dev, fb, nullptr );
	fb = VK_NULL_HANDLE;
	VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
	fci.renderPass = pass;
	fci.attachmentCount = std::uint32_t( n );
	fci.pAttachments = views;
	fci.width = std::uint32_t( w );
	fci.height = std::uint32_t( h );
	fci.layers = 1;
	return v.vkCreateFramebuffer( v.dev, &fci, nullptr, &fb ) == VK_SUCCESS;
}

// the GL names a crossing hands over (the frame, the targets, every twin), each once
struct FxNames
{
	static constexpr GLuint kMax = 256;  // lane VKFAR2: the far cards' sheets (4 a card set) and texel buffers
	GLuint tex[kMax] = {};
	GLenum lay[kMax] = {};
	GLuint n = 0;
	GLuint buf[32] = {};
	GLuint nb = 0;
	bool full = false;  // a name did not fit: the caller refuses (GL would not hand it over)
	void add( GLuint t )
	{
		if ( !t )
			return;
		for ( GLuint k = 0; k < n; k++ )
			if ( tex[k] == t )
				return;
		if ( n >= kMax ) {
			full = true;
			return;
		}
		tex[n] = t;
		lay[n++] = kLayoutGeneral;
	}
	void addBuf( GLuint b )
	{
		if ( !b )
			return;
		for ( GLuint k = 0; k < nb; k++ )
			if ( buf[k] == b )
				return;
		if ( nb >= 32 ) {
			full = true;
			return;
		}
		buf[nb++] = b;
	}
};

// Wave 150D.1: forward helpers implemented in vkobjmesh.inc
VkImageView directTexViewOf( std::uint64_t handle );
VkSampler directTexSamplerOf( int clampMode );

/* one texture slot: a directTexUpload handle, a shared target read as is, a GL texture copied (each level) into its
 * shared twin, or the zero texture of the slot's type. view: what the set binds; GL's name goes into names */
bool fxSlot( const WwVkPresent::FxTex & t, VkImageView & view, FxNames & names, int & copies, std::string & why )
{
	Gl & g = gl();
	Fx & F = fx();
	if ( t.directTexHandle ) {
		view = directTexViewOf( t.directTexHandle );
		if ( !view ) {
			why = "a direct texture input has no view";
			return false;
		}
		return true;
	}
	if ( t.shared ) {
		const Shared * s = sharedFind( t.shared );
		if ( !s || !s->view ) {
			why = "a shared input has no view";
			return false;
		}
		view = s->view;
		if ( s->tex )
			names.add( s->tex );
		return true;
	}
	if ( !t.tex ) {
		view = t.type == 1 ? F.d3 : t.type == 2 ? F.d2a : F.d2;
		return true;
	}
	if ( WwVkPresent::viewIsNative() ) {
		why = "native mode fxSlot requires shared key or directTexHandle (not raw GL texture)";
		return false;
	}
	if ( !t.twin ) {
		why = "an input with no twin key";
		return false;
	}
	GLuint twin = 0;
	if ( !WwVkPresent::sharedTarget( t.twin, t.type, t.w, t.h, t.d, t.glFmt, twin, why, t.levels ) )
		return false;
	const Shared * s = sharedFind( t.twin );
	if ( !s || !s->view ) {
		why = "an input's twin has no view";
		return false;
	}
	if ( s->levels != std::max( t.levels, 1 ) ) {
		why = "an input's twin has " + std::to_string( s->levels ) + " levels, the input " + std::to_string( t.levels );
		return false;
	}
	view = s->view;
	names.add( twin );
	const std::uint64_t gen = sharedGen();
	auto it = F.still.find( t.twin );
	if ( t.still && it != F.still.end() && it->second.first == t.tex && it->second.second == gen )
		return true;  // a still source already in this twin
	const GLenum target = t.type == 1 ? kTexture3D : t.type == 2 ? kTexture2DArray : kTexture2D;
	for ( int l = 0; l < std::max( t.levels, 1 ); l++ ) {
		const int lw = std::max( t.w >> l, 1 ), lh = std::max( t.h >> l, 1 );
		const int ld = t.type == 1 ? std::max( t.d >> l, 1 ) : t.type == 2 ? t.d : 1;
		g.copyImageSubData( t.tex, target, l, 0, 0, 0, twin, target, l, 0, 0, 0, lw, lh, ld );
	}
	copies++;
	F.still[t.twin] = { t.tex, gen };
	return true;
}

void fxWrite( FxProg & P, const VkImageView * views, const int * smp, const std::uint8_t * global, const std::uint8_t * loose )
{
	Vk & v = vk();
	Fx & F = fx();
	P.ringIdx = ( P.ringIdx + 1 ) % FxProg::kProgRing;
	P.set = P.setRing[P.ringIdx];
	const VkDeviceSize uboBase = VkDeviceSize( P.ringIdx ) * P.uboStride;
	if ( global )
		std::memcpy( P.uboPtr + uboBase, global, size_t( WwVkPresent::kFxGlobalBytes ) );
	std::memcpy( P.uboPtr + uboBase + kFxLooseAt, loose, size_t( P.looseBytes ) );
	VkDescriptorBufferInfo bi[2] = { { P.ubo, uboBase, VkDeviceSize( WwVkPresent::kFxGlobalBytes ) },
		{ P.ubo, uboBase + kFxLooseAt, VkDeviceSize( P.looseBytes ) } };
	VkDescriptorImageInfo ii[2 * kFxMaxTex] = {};
	VkWriteDescriptorSet ws[2 + 2 * kFxMaxTex] = {};
	const int n = 2 + 2 * P.ntex;
	for ( int k = 0; k < n; k++ ) {
		ws[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[k].dstSet = P.set;
		ws[k].descriptorCount = 1;
		if ( k < 2 ) {
			ws[k].dstBinding = k ? 31 : 0;
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			ws[k].pBufferInfo = &bi[k];
		} else if ( k < 2 + P.ntex ) {
			ii[k - 2].imageView = views[k - 2];
			ii[k - 2].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			ws[k].dstBinding = std::uint32_t( 64 + k - 2 );
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			ws[k].pImageInfo = &ii[k - 2];
		} else {
			const int s = smp[k - 2 - P.ntex];
			ii[k - 2].sampler = F.smp[std::clamp( s, 0, int( WwVkPresent::kFxSamplers ) - 1 )];
			ws[k].dstBinding = std::uint32_t( 128 + k - 2 - P.ntex );
			ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
			ws[k].pImageInfo = &ii[k - 2];
		}
	}
	v.vkUpdateDescriptorSets( v.dev, std::uint32_t( n ), ws, 0, nullptr );
}

// GL's work so far signalled -> the worker's job -> GL waits; false: the worker's reason (nothing signals back)
bool fxCross( FxNames & names, std::string & why )
{
	Gl & g = gl();
	Fx & F = fx();
	const bool native = view().native;
	if ( !native ) {
		if ( names.full ) {
			why = "more GL names than a crossing hands over";
			return false;
		}
		g.signalSemaphore( F.glDoneGl, names.nb, names.buf, names.n, names.tex, names.lay );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.fx = true;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		why = W.toneWhy;
	}
	if ( !ok )
		return false;
	if ( !native )
		g.waitSemaphore( F.vkDoneGl, names.nb, names.buf, names.n, names.tex, names.lay );
	F.pending = true;
	F.pendingRing[F.ringSlot] = true;
	if ( F.kind >= 0 && F.kind < 32 )
		F.kindSlot[F.kind] = F.ringSlot;
	return true;
}

// Wave 278D: Advance Fx command-buffer ring and wait ONLY on (a) the ring slot we are about to reuse (4 passes old)
// and (b) the last slot of the SAME pass `kind` (so its UBO/descriptor set/framebuffer is idle). Zero intra-frame CPU stalls!
bool fxWaitSlot( int kind, const char * site, std::string & why )
{
	Fx & F = fx();
	if ( !F.made )
		return true;
	if ( !view().native ) {
		if ( !fenceDone( F.fence, F.pending, site, why ) )
			return false;
		F.pending = false;
		F.pendingRing[F.ringSlot] = false;
		return true;
	}
	const int next = ( F.ringSlot + 1 ) % Fx::kFxRing;
	if ( F.pendingRing[next] ) {
		if ( !fenceDone( F.fenceRing[next], true, site, why ) )
			return false;
		F.pendingRing[next] = false;
	}
	// Wave 278P/Q: kind 0 (volSky), kind 1 (clouds), and kind 7 (cloudfront) use 4-slot UBO/set rings
	// and per-slot framebuffers, so they never need to wait on the previous frame's same-kind GPU fence!
	if ( kind >= 2 && kind != 7 && kind < 32 ) {
		const int ks = F.kindSlot[kind];
		if ( ks >= 0 && ks < Fx::kFxRing && F.pendingRing[ks] ) {
			if ( !fenceDone( F.fenceRing[ks], true, site, why ) )
				return false;
			F.pendingRing[ks] = false;
		}
	}
	F.ringSlot = next;
	F.cmd = F.cmdRing[next];
	F.fence = F.fenceRing[next];
	F.pending = false;
	return true;
}

// the checks and the device-time parts both passes share; false: why (refused) or broken (the pass breaks off)
bool fxBegin( int which, bool & broken, std::string & why )
{
	Fx & F = fx();
	Gl & g = gl();
	Vk & v = vk();
	const bool native = view().native;
	broken = false;
	if ( F.broken[which] ) {
		why = F.brokenWhy[which];
		return false;
	}
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) ) {
		why = "the present device or GL's entry points are not ready in this context";
		return false;
	}
	if ( !native && !g.copyImageSubData ) {
		why = "no glCopyImageSubData (the inputs' copies into their shared twins)";
		return false;
	}
	const int samples = tone().samples > 0 ? tone().samples : std::max( F.airSamples, 1 );
	if ( !fxStatic( why ) || ( !native && !fxSems( why ) ) || !fxPasses( samples, why ) ) {
		broken = true;
		return false;
	}
	// Wave 278D: ring-buffered fence wait per kind (which 0 = volSky, 1 = cloudRun)
	if ( !fxWaitSlot( which, "fx", why ) )
		return false;
	return true;
}

std::uintptr_t farSharedOf( unsigned tex );  // vkfardots.inc (lane VKCLOUD8: cloudRun reads shared inputs in place)
}  // namespace

namespace WwVkPresent
{
bool volSkyRun( const VolSkyRun & t, std::string & why )
{
	Fx & F = fx();
	Tone & T = tone();
	FxStat & S = F.st[0];
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.fails++;
		S.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		F.broken[0] = true;
		F.brokenWhy[0] = "the air on Vulkan broke: " + w;
		return refuse( F.brokenWhy[0] );
	};
	if ( !toneFrameIs( t.color ) || !T.colorView || !T.dsView )
		return refuse( "the draw target is not the shared tone frame" );
	if ( T.w != t.w || T.h != t.h )
		return refuse( "the air's size is not the tone frame's" );
	if ( t.vp[2] < 1 || t.vp[3] < 1 )
		return refuse( "an empty viewport" );
	std::string w;
	bool broken = false;
	if ( !fxBegin( 0, broken, w ) )
		return broken ? breakOff( w ) : refuse( w );
	if ( F.airSamples != T.samples )
		return breakOff( "the air's pipelines are not at the frame's sample count" );
	FxNames names;
	names.add( T.colorTex );
	names.add( T.dsTex );
	VkImageView views[kFxMaxTex] = {};
	int smp[kFxMaxTex] = {};
	for ( int k = 0; k < 7; k++ ) {
		if ( !fxSlot( t.tex[k], views[k], names, S.copies, w ) )
			return refuse( "the air's input t" + std::to_string( k ) + ": " + w );
		smp[k] = t.tex[k].sampler;
	}
	const VkImageView att[2] = { T.colorView, T.dsView };
	if ( !fxFb( F.fbAirRing[F.ringSlot], F.airPass, att, 2, T.w, T.h ) )
		return breakOff( "the air's framebuffer over the tone frame failed" );
	F.fbAir = F.fbAirRing[F.ringSlot];
	fxWrite( F.prog[kFxVolsky], views, smp, t.global, t.loose );
	F.kind = 0;
	F.w = t.w;
	F.h = t.h;
	std::memcpy( F.vp, t.vp, sizeof( F.vp ) );
	F.stencilRef = ( t.red & 1 ) ? 2 : 1;
	F.blend = t.overSky && !( t.red & 2 );
	if ( !fxCross( names, w ) )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws its quad this frame
	const double ms = nowMs() - t0;
	S.runs++;
	S.cpuMs += ms;
	S.maxMs = std::max( S.maxMs, ms );
	return true;
}

void volSkyOnGl( const char * why )
{
	WwVkPresent::glGuard( "volSky", 1 );  // lane VKFLIGHT4: the view GL guard
	FxStat & S = fx().st[0];
	S.gl++;
	S.glWhy = why ? why : "";
}

FxStat takeVolSkyStat()
{
	Fx & F = fx();
	FxStat s = F.st[0];
	s.pipelines = F.pipelines;
	s.buildMs = F.buildMs;
	if ( F.broken[0] && s.failWhy.empty() )
		s.failWhy = F.brokenWhy[0];
	F.st[0] = FxStat();
	return s;
}

bool cloudRun( const CloudRun & t, std::string & why )
{
	Fx & F = fx();
	FxStat & S = F.st[1];
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.fails++;
		S.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		F.broken[1] = true;
		F.brokenWhy[1] = "the clouds on Vulkan broke: " + w;
		return refuse( F.brokenWhy[1] );
	};
	if ( t.mw < 1 || t.mh < 1 || t.hw < 1 || t.hh < 1 || t.cur < 0 || t.cur > 1 )
		return refuse( "the clouds' sizes or history index" );
	const Shared * mc = sharedFind( t.marchKey ), * md = sharedFind( t.marchKey + 1 );
	const Shared * hc = sharedFind( t.histKey[t.cur] ), * hd = sharedFind( t.histKey[t.cur] + 1 );
	const Shared * pc = sharedFind( t.histKey[t.cur ^ 1] ), * pd = sharedFind( t.histKey[t.cur ^ 1] + 1 );
	if ( !t.marchKey || !mc || !md || !hc || !hd || !pc || !pd )
		return refuse( "the march / history targets are not shared" );
	if ( mc->w < t.mw || mc->h < t.mh || md->w != mc->w || md->h != mc->h || hc->w != t.hw || hc->h != t.hh || hd->w != t.hw || hd->h != t.hh )
		return refuse( "the march / history targets' sizes are not the passes'" );
	std::string w;
	bool broken = false;
	if ( !fxBegin( 1, broken, w ) )
		return broken ? breakOff( w ) : refuse( w );
	const int mp = t.fly ? ( t.accum ? kFxFlyA : kFxFly ) : t.accum ? kFxMarchA : kFxMarch, rp = t.accum ? kFxResolveA : kFxResolve;
	FxProg & M = F.prog[mp];
	FxProg & R = F.prog[rp];
	FxNames names;
	for ( const Shared * s : { mc, md, hc, hd, pc, pd } )
		names.add( s->tex );
	const bool skip = ( t.red & 4 ) != 0;
	if ( !skip ) {
		VkImageView views[kFxMaxTex] = {};
		int smp[kFxMaxTex] = {};
		for ( int k = 0; k < M.ntex; k++ ) {
			// lane VKCLOUD8: a GL name that IS a shared target of this context (the fly's cfSdf = cloudfly's vol[pub]) is read
			// where it is, as precip / fog bloom / clouds front do; another shape keeps the copy
			FxTex x = t.tex[k];
			if ( !x.shared && x.tex && !( t.red & 32 ) ) {
				const std::uintptr_t sk = farSharedOf( x.tex );
				const Shared * s = sk ? sharedFind( sk ) : nullptr;
				if ( s && s->type == x.type && s->samples == 1 && s->levels == std::max( x.levels, 1 ) )
					x.shared = sk;
			}
			if ( !fxSlot( x, views[k], names, S.copies, w ) )
				return refuse( "the march's input t" + std::to_string( k ) + ": " + w );
			smp[k] = x.sampler;
			if ( x.shared ) {  // lane VKCLOUD10: which inputs were read in place (the "vk clouds:" line names them)
				const int s0 = t.fly ? 0 : 1, mapAt = t.fly ? 2 : 0;
				S.inPlace |= k == s0 ? kInShape : k == s0 + 1 ? kInDetail : k == mapAt ? kInMap
					: t.fly && k == WwVkPresent::kFlyTex - 1 ? kInField : 0u;
			}
		}
		const int sh = t.fly ? 0 : 1;  // cvShape's slot (the fly: shape detail map ..., the march: map shape detail ...)
		if ( t.red & 2 ) {  // red: the shape and the detail swapped
			std::swap( views[sh], views[sh + 1] );
			std::swap( smp[sh], smp[sh + 1] );
		}
		if ( t.fly && ( t.red & 8 ) ) {  // red (lane VKCLOUD2): the box's distance field and the shape noise swapped
			std::swap( views[0], views[WwVkPresent::kFlyTex - 1] );
			std::swap( smp[0], smp[WwVkPresent::kFlyTex - 1] );
		}
		const VkImageView att[2] = { mc->view, md->view };
		if ( !fxFb( F.fbMRing[F.ringSlot], F.cloudPass, att, 2, mc->w, mc->h ) )
			return breakOff( "the march's framebuffer failed" );
		F.fbM = F.fbMRing[F.ringSlot];
		fxWrite( M, views, smp, nullptr, t.march );
	}
	{
		// HLSL resolve t0 cvMarch, t1 cvMarchDepth, t2 cvPrevDepth, t3 cvPrev; resolve_a t0 cvMarch, t1 cvPrevDepth,
		// t2 cvMarchDepth, t3 cvPrev (GL's units: the march's colour, depth, the other history's colour, depth)
		VkImageView march = mc->view, marchD = md->view, prev = pc->view, prevD = pd->view;
		if ( t.red & 1 ) {  // red: the march and the history swapped
			std::swap( march, prev );
			std::swap( marchD, prevD );
		}
		VkImageView sceneV = F.d2;
		if ( t.resolveScene.shared || t.resolveScene.tex || t.resolveScene.directTexHandle ) {
			if ( !fxSlot( t.resolveScene, sceneV, names, S.copies, w ) )
				return refuse( "the resolve's input t4 cvScene: " + w );
		}
		const VkImageView views[5] = { march, t.accum ? prevD : marchD, t.accum ? marchD : prevD, prev, sceneV };
		const int smp[5] = { kFxLinearClamp, kFxLinearClamp, kFxLinearClamp, kFxLinearClamp, kFxNearestClamp };
		const VkImageView att[2] = { hc->view, hd->view };
		if ( !fxFb( F.fbRRing[F.ringSlot], F.cloudPass, att, 2, t.hw, t.hh ) )
			return breakOff( "the resolve's framebuffer failed" );
		F.fbR = F.fbRRing[F.ringSlot];
		fxWrite( R, views, smp, nullptr, t.resolve );
	}
	F.kind = 1;
	F.march = mp;
	F.resolve = rp;
	F.mw = t.mw;
	F.mh = t.mh;
	F.hw = t.hw;
	F.hh = t.hh;
	F.skipMarch = skip;
	if ( !fxCross( names, w ) )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws both passes this frame
	const double ms = nowMs() - t0;
	S.runs++;
	S.cpuMs += ms;
	S.maxMs = std::max( S.maxMs, ms );
	return true;
}

void cloudOnGl( const char * why )
{
	WwVkPresent::glGuard( "cloud", 1 );  // lane VKFLIGHT4: the view GL guard
	FxStat & S = fx().st[1];
	S.gl++;
	S.glWhy = why ? why : "";
}

FxStat takeCloudStat()
{
	Fx & F = fx();
	FxStat s = F.st[1];
	s.pipelines = F.pipelines;
	s.buildMs = F.buildMs;
	if ( F.broken[1] && s.failWhy.empty() )
		s.failWhy = F.brokenWhy[1];
	F.st[1] = FxStat();
	return s;
}
}  // namespace WwVkPresent

#include "features/vkframe/vkfardots.inc"  // lane VKFAR1 (row G3): the far bulb dots on the view
#include "features/vkframe/vkfarcards.inc"  // lane VKFAR1 round 2: the far cards' inputs
#include "features/vkframe/vkfarcardsdraw.inc"  // lane VKFAR2: the far cards drawn on the view
#include "features/vkframe/vkfogbloom.inc"  // lane VKFAR2 (row P4b): the fog bloom's own pass
#include "features/vkframe/vkcloudfront.inc"  // lane VKFAR2 (row P8): the clouds in front of the scene
#include "features/vkframe/vkcloudflybake.inc"  // lane VKCLOUD5: the fly-through box's bake
#include "features/vkframe/vkprecip.inc"  // lane VKFAR2 (row L8 slice 1): rain / snow on the view

// lane VKLIGHT1: AO, the contact shadow lines and the SSGI cast as compute on the present device (vkpresent.h LightRun)
namespace
{
constexpr int kLightSets = 32;  // dispatches one pass may record (AO 8; the ocean 1 + 14 + 2 + 14 = 31)

struct LightImg
{
	VkImage img = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE, view0 = VK_NULL_HANDLE;  // every level (sampled) / level 0 (storage)
	GLuint tex = 0, obj = 0;
	int w = 0, h = 0, levels = 0;
	unsigned glFmt = 0;
	bool borrowed = false;  // lane VKWATER4: a shared target's level (img / tex are the owner's; only the view is ours)
	int level = 0;
	std::uint64_t gen = 0;  // sharedGen() when the view was made
};

// lane VKWATER4: the water draws' ocean inputs, for the `vk ocean:` line (say) and the harness (take)
struct OceanWaterTally
{
	WwVkPresent::OceanWaterStat say, take;
};
OceanWaterTally & oceanWater()
{
	static OceanWaterTally t;
	return t;
}

struct LightPassState
{
	static constexpr int kLightRing = 2;
	bool broken = false;
	bool shares = false;  // lane VKWATER4: this run binds shared targets (a closing compute -> any-stage read barrier)
	std::string brokenWhy;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet set[kLightRing][kLightSets] = {};
	VkCommandBuffer cmd[kLightRing] = {};
	VkFence fence[kLightRing] = {};
	bool pending[kLightRing] = {};
	int ring = 0;
	int curSlot = 0;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr, * imgCtx = nullptr;
	VkBuffer buf[kLightRing] = {};
	VkDeviceMemory bufMem[kLightRing] = {};
	void * bufPtr[kLightRing] = {};
	VkDeviceSize bufBytes[kLightRing] = {};
	VkBuffer ubo[kLightRing] = {};  // binding 31 (lane VKFAR3: GL's uniforms for LightGiHalf), host-coherent like buf
	VkDeviceMemory uboMem[kLightRing] = {};
	void * uboPtr[kLightRing] = {};
	VkDeviceSize uboBytes[kLightRing] = {};
	std::vector<LightImg> img;
	std::vector<WwVkPresent::LightDispatch> d;  // what the worker records (written while the fence is done)
	WwVkPresent::LightStat st;
};

struct Light
{
	bool made = false, failed = false;
	std::string failWhy;
	VkSampler samp[2] = {};  // binding 5 linear, 6 nearest (clamp to edge, GL's mip rule)
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline pipe[WwVkPresent::LightKernels] = {};
	int pipelines = 0;
	double buildMs = 0.0;
	LightImg dummy;  // 1x1 for unbound sampled slots
	void * dummyCtx = nullptr;
	// lane VKFAR3: binding 44's stand-in (16 zero RGBA32F texels) when a set has no DDGI atlas; the Vk table has no
	// buffer-view entry points, so they are looked up here
	PFN_vkCreateBufferView createBv = nullptr;
	PFN_vkDestroyBufferView destroyBv = nullptr;
	VkBuffer texelDummy = VK_NULL_HANDLE;
	VkDeviceMemory texelDummyMem = VK_NULL_HANDLE;
	VkBufferView texelDummyView = VK_NULL_HANDLE;
	LightPassState p[WwVkPresent::LightPasses];
};

Light & light()
{
	static Light L;
	return L;
}

VkFormat lightVkFormat( unsigned glFmt )
{
	switch ( glFmt ) {
	case 0x8814: return VK_FORMAT_R32G32B32A32_SFLOAT;  // RGBA32F
	case 0x881A: return VK_FORMAT_R16G16B16A16_SFLOAT;  // RGBA16F
	case 0x8230: return VK_FORMAT_R32G32_SFLOAT;        // RG32F
	case 0x822F: return VK_FORMAT_R16G16_SFLOAT;        // RG16F
	case 0x822E: return VK_FORMAT_R32_SFLOAT;           // R32F
	case 0x822D: return VK_FORMAT_R16_SFLOAT;           // R16F
	case 0x8229: return VK_FORMAT_R8_UNORM;             // R8
	case 0x822B: return VK_FORMAT_R8G8_UNORM;           // RG8
	case 0x8058: return VK_FORMAT_R8G8B8A8_UNORM;       // RGBA8
	default: return VK_FORMAT_UNDEFINED;
	}
}

void lightImgDrop( LightImg & x, bool glAlive )
{
	Vk & v = vk();
	if ( x.borrowed ) {  // the image is the shared target's owner's
		if ( x.view )
			v.vkDestroyImageView( v.dev, x.view, nullptr );
		x = LightImg();
		return;
	}
	if ( glAlive ) {
		if ( x.tex )
			gl().deleteTextures( 1, &x.tex );
		if ( x.obj )
			gl().deleteMemoryObjects( 1, &x.obj );
	}
	if ( x.view0 && x.view0 != x.view )
		v.vkDestroyImageView( v.dev, x.view0, nullptr );
	if ( x.view )
		v.vkDestroyImageView( v.dev, x.view, nullptr );
	if ( x.img )
		v.vkDestroyImage( v.dev, x.img, nullptr );
	if ( x.mem )
		v.vkFreeMemory( v.dev, x.mem, nullptr );
	x = LightImg();
}

// a shared twin of GL's texture (makeShared, every level) and its views
bool lightImgMake( LightImg & x, unsigned glFmt, int w, int h, int levels, std::string & why )
{
	Vk & v = vk();
	const VkFormat fmt = lightVkFormat( glFmt );
	if ( fmt == VK_FORMAT_UNDEFINED ) {
		why = "GL format " + std::to_string( glFmt ) + " has no Vulkan twin here";
		return false;
	}
	double mb = 0.0;
	const bool native = view().native;
	const bool made = native
		? makeImageNativeEx( x.img, x.mem, fmt, 1, w, h, 1, 1, levels, VK_IMAGE_TYPE_2D, false, false, nullptr, mb, why )
		: makeShared( x.img, x.mem, x.tex, x.obj, fmt, GLenum( glFmt ), 1, w, h, false, mb, why, VK_IMAGE_TYPE_2D, 1, 1, levels );
	if ( !made ) {
		lightImgDrop( x, !native );
		return false;
	}
	auto view = [&]( int n, VkImageView & out ) {
		VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
		ci.image = x.img;
		ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		ci.format = fmt;
		ci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, std::uint32_t( n ), 0, 1 };
		return v.vkCreateImageView( v.dev, &ci, nullptr, &out ) == VK_SUCCESS;
	};
	if ( !view( levels, x.view ) || ( levels > 1 && !view( 1, x.view0 ) ) ) {
		lightImgDrop( x, !native );
		why = "vkCreateImageView (a light image) failed";
		return false;
	}
	if ( levels <= 1 )
		x.view0 = x.view;
	x.w = w;
	x.h = h;
	x.levels = levels;
	x.glFmt = glFmt;
	return true;
}

// a host-coherent, mapped buffer of `usage`, grown on demand (bindings 9 and 31, the texel stand-in); the GPU is done with
// the old one when called
bool lightHostBuf( VkBuffer & buf, VkDeviceMemory & mem, void *& ptr, VkDeviceSize & have, VkDeviceSize bytes,
	VkBufferUsageFlags usage )
{
	Vk & v = vk();
	if ( buf && have >= bytes )
		return true;
	if ( mem ) {
		v.vkUnmapMemory( v.dev, mem );
		v.vkFreeMemory( v.dev, mem, nullptr );
	}
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	buf = VK_NULL_HANDLE;
	mem = VK_NULL_HANDLE;
	ptr = nullptr;
	have = 0;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = bytes;
	bci.usage = usage;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, mem, 0, VK_WHOLE_SIZE, 0, &ptr ) == VK_SUCCESS;
	}
	if ( !ok || !ptr )
		return false;
	have = bytes;
	return true;
}

// lane VKFAR3: the set's bindings (LightBindingsVk.hlsli's 0..9, then gihalf_vk.hlsl's on DXC's default numbering)
constexpr std::uint32_t kLightUbo = 31, kLightAtlas = 44, kLightGbuf = 46, kLightBindings = 13;

// once per device: the samplers, the set layout (LightBindingsVk.hlsli), the pipeline layout (a 128-byte push block) and
// the seven kernels (the AO raw kernel only with shaderFloat64)
bool lightStatic( std::string & why )
{
	Vk & v = vk();
	Light & L = light();
	if ( L.made )
		return true;
	if ( L.failed ) {
		why = L.failWhy;
		return false;
	}
	auto fail = [&]( const std::string & w ) {
		L.failed = true;
		L.failWhy = why = w;
		return false;
	};
	const double t0 = nowMs();
	for ( int s = 0; s < 2; s++ ) {
		VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
		sci.magFilter = sci.minFilter = s == 0 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
		sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		sci.maxLod = VK_LOD_CLAMP_NONE;
		if ( v.vkCreateSampler( v.dev, &sci, nullptr, &L.samp[s] ) != VK_SUCCESS )
			return fail( "vkCreateSampler (the light passes) failed" );
	}
	VkDescriptorSetLayoutBinding b[kLightBindings] = {};
	for ( std::uint32_t i = 0; i < kLightBindings; i++ ) {
		b[i].binding = i < 10 ? i : i == 10 ? kLightUbo : i == 11 ? kLightAtlas : kLightGbuf;
		b[i].descriptorType = i < 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : i < 7 ? VK_DESCRIPTOR_TYPE_SAMPLER
			: i < 9 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : i == 9 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
			: i == 10 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : i == 11 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		b[i].descriptorCount = 1;
		b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	// binding 44's stand-in: 16 zero RGBA32F texels and their view
	L.createBv = reinterpret_cast<PFN_vkCreateBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkCreateBufferView" ) );
	L.destroyBv = reinterpret_cast<PFN_vkDestroyBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkDestroyBufferView" ) );
	{
		void * p = nullptr;
		VkDeviceSize have = 0;
		if ( !L.createBv || !L.destroyBv
			|| !lightHostBuf( L.texelDummy, L.texelDummyMem, p, have, 256, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT ) )
			return fail( "the light passes' texel-buffer stand-in failed" );
		std::memset( p, 0, 256 );
		VkBufferViewCreateInfo bv { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
		bv.buffer = L.texelDummy;
		bv.format = VK_FORMAT_R32G32B32A32_SFLOAT;
		bv.range = VK_WHOLE_SIZE;
		if ( L.createBv( v.dev, &bv, nullptr, &L.texelDummyView ) != VK_SUCCESS )
			return fail( "vkCreateBufferView (the light passes' stand-in) failed" );
	}
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = kLightBindings;
	lci.pBindings = b;
	const VkPushConstantRange pr { VK_SHADER_STAGE_COMPUTE_BIT, 0, 128 };
	if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &L.dsl ) != VK_SUCCESS )
		return fail( "the light passes' descriptor set layout failed" );
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &L.dsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pr;
	if ( v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &L.layout ) != VK_SUCCESS )
		return fail( "the light passes' pipeline layout failed" );
	struct Code { const std::uint32_t * p; size_t bytes; };
	const Code code[WwVkPresent::LightKernels] = { { vkframe_light_ao_gbuf_spv, sizeof( vkframe_light_ao_gbuf_spv ) },
		{ vkframe_light_ao_mip_spv, sizeof( vkframe_light_ao_mip_spv ) }, { vkframe_light_ao_raw_spv, sizeof( vkframe_light_ao_raw_spv ) },
		{ vkframe_light_ao_blur_spv, sizeof( vkframe_light_ao_blur_spv ) }, { vkframe_light_ao_blurf_spv, sizeof( vkframe_light_ao_blurf_spv ) },
		{ vkframe_light_contact_spv, sizeof( vkframe_light_contact_spv ) }, { vkframe_light_ssgi_spv, sizeof( vkframe_light_ssgi_spv ) },
		{ vkframe_light_aox_z_spv, sizeof( vkframe_light_aox_z_spv ) }, { vkframe_light_aox_xe_spv, sizeof( vkframe_light_aox_xe_spv ) },
		{ vkframe_light_aox_r8_spv, sizeof( vkframe_light_aox_r8_spv ) },
		{ vkframe_light_ocean_spec_spv, sizeof( vkframe_light_ocean_spec_spv ) }, { vkframe_light_ocean_fft_spv, sizeof( vkframe_light_ocean_fft_spv ) },
		{ vkframe_light_ocean_finbc_spv, sizeof( vkframe_light_ocean_finbc_spv ) }, { vkframe_light_ocean_find_spv, sizeof( vkframe_light_ocean_find_spv ) },
		{ vkframe_light_ocean_mipbc_spv, sizeof( vkframe_light_ocean_mipbc_spv ) }, { vkframe_light_ocean_mipd_spv, sizeof( vkframe_light_ocean_mipd_spv ) },
		{ vkframe_light_ocean_finbca_spv, sizeof( vkframe_light_ocean_finbca_spv ) }, { vkframe_light_ocean_finda_spv, sizeof( vkframe_light_ocean_finda_spv ) },
		{ vkframe_light_ocean_mipbca_spv, sizeof( vkframe_light_ocean_mipbca_spv ) }, { vkframe_light_ocean_mipda_spv, sizeof( vkframe_light_ocean_mipda_spv ) },
		{ vkframe_light_gihalf_spv, sizeof( vkframe_light_gihalf_spv ) },
		{ vkframe_light_cfar_min_spv, sizeof( vkframe_light_cfar_min_spv ) }, { vkframe_light_cfar_march_spv, sizeof( vkframe_light_cfar_march_spv ) },
		{ vkframe_light_cfar_comp_spv, sizeof( vkframe_light_cfar_comp_spv ) } };
	for ( int k = 0; k < WwVkPresent::LightKernels; k++ ) {
		if ( k == WwVkPresent::LightAoRaw && !v.float64 )
			continue;  // AO refuses with the reason
		VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		mci.codeSize = code[k].bytes;
		mci.pCode = code[k].p;
		VkShaderModule m = VK_NULL_HANDLE;
		if ( v.vkCreateShaderModule( v.dev, &mci, nullptr, &m ) != VK_SUCCESS )
			return fail( "a light kernel's shader module (" + std::to_string( k ) + ") failed" );
		VkComputePipelineCreateInfo cp { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
		cp.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
		cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cp.stage.module = m;
		cp.stage.pName = "main";
		cp.layout = L.layout;
		const VkResult r = v.vkCreateComputePipelines( v.dev, tone().cache, 1, &cp, nullptr, &L.pipe[k] );
		v.vkDestroyShaderModule( v.dev, m, nullptr );
		if ( r != VK_SUCCESS )
			return fail( "vkCreateComputePipelines (light kernel " + std::to_string( k ) + ") returned " + std::to_string( int( r ) ) );
		L.pipelines++;
	}
	L.buildMs = nowMs() - t0;
	L.made = true;
	toneCacheSave();
	return true;
}

// a pass's pool (kLightSets sets), command buffer and fence, once
bool lightPassMake( LightPassState & P, std::string & why )
{
	Vk & v = vk();
	Light & L = light();
	if ( P.dpool )
		return true;
	const std::uint32_t totalSets = LightPassState::kLightRing * kLightSets;
	const VkDescriptorPoolSize ps[6] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 6 * totalSets }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 * totalSets },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * totalSets }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, totalSets },
		{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, totalSets }, { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, totalSets } };
	VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = totalSets;
	pci.poolSizeCount = 6;
	pci.pPoolSizes = ps;
	VkDescriptorSetLayout lay[kLightSets];
	for ( VkDescriptorSetLayout & l : lay )
		l = L.dsl;
	VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorSetCount = kLightSets;
	dai.pSetLayouts = lay;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = LightPassState::kLightRing;
	if ( v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &P.dpool ) != VK_SUCCESS ) {
		why = "a light pass's descriptor pool failed";
		return false;
	}
	dai.descriptorPool = P.dpool;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, P.cmd ) != VK_SUCCESS ) {
		why = "a light pass's command buffers failed";
		return false;
	}
	for ( int r = 0; r < LightPassState::kLightRing; r++ ) {
		P.pending[r] = false;
		if ( v.vkAllocateDescriptorSets( v.dev, &dai, P.set[r] ) != VK_SUCCESS
			|| v.vkCreateFence( v.dev, &fi, nullptr, &P.fence[r] ) != VK_SUCCESS ) {
			why = "a light pass's sets / fence failed";
			return false;
		}
	}
	return true;
}

// binding 9: host-coherent, mapped, grown on demand (the slot's fence is done when called)
bool lightBuf( LightPassState & P, int rslot, VkDeviceSize bytes, std::string & why )
{
	if ( !lightHostBuf( P.buf[rslot], P.bufMem[rslot], P.bufPtr[rslot], P.bufBytes[rslot], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT ) ) {
		why = "a light pass's storage buffer failed";
		return false;
	}
	return true;
}

void lightSemsDrop( LightPassState & P, bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	if ( glAlive )
		for ( GLuint * s : { &P.glDoneGl, &P.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &P.glDone, &P.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	P.glDoneGl = P.vkDoneGl = 0;
	P.glDone = P.vkDone = VK_NULL_HANDLE;
	P.semCtx = nullptr;
}

bool lightSems( LightPassState & P, std::string & why )
{
	Gl & g = gl();
	if ( P.glDone && P.semCtx == g.ctx )
		return true;
	lightSemsDrop( P, false );
	if ( !exportSem( P.glDone, P.glDoneGl, why ) || !exportSem( P.vkDone, P.vkDoneGl, why ) ) {
		lightSemsDrop( P, true );
		return false;
	}
	P.semCtx = g.ctx;
	return true;
}

// the worker: the pass's dispatches (each bind, push, dispatch, then a compute -> compute / transfer barrier)
bool lightWork( int pass, std::string & why )
{
	Vk & v = vk();
	Light & L = light();
	if ( pass < 0 || pass >= WwVkPresent::LightPasses ) {
		why = "no such light pass";
		return false;
	}
	LightPassState & P = L.p[pass];
	const int rslot = P.curSlot;
	VkCommandBuffer cmd = P.cmd[rslot];
	VkFence fence = P.fence[rslot];
	v.vkResetFences( v.dev, 1, &fence );
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( cmd, &bi );
	for ( size_t k = 0; k < P.d.size(); k++ ) {
		const WwVkPresent::LightDispatch & d = P.d[k];
		v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, L.pipe[d.kernel] );
		v.vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, L.layout, 0, 1, &P.set[rslot][k], 0, nullptr );
		v.vkCmdPushConstants( cmd, L.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 128, d.pc );
		const LightImg & o = P.img[size_t( d.out0 )];
		if ( d.gx > 0 )
			v.vkCmdDispatch( cmd, std::uint32_t( d.gx ), std::uint32_t( std::max( d.gy, 1 ) ), 1 );
		else
			v.vkCmdDispatch( cmd, std::uint32_t( ( o.w + 7 ) / 8 ), std::uint32_t( ( o.h + 7 ) / 8 ), 1 );
		VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 1, &mb, 0, nullptr, 0, nullptr );
	}
	const bool native = view().native;
	if ( P.shares || native ) {  // lane VKWATER4 / Wave 150D.1: shared targets are read in place by later work on this queue
		VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr );
	}
	if ( v.vkEndCommandBuffer( cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (a light pass) failed";
		return false;
	}
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &P.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &P.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (a light pass) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

// shutdown: every pass's images, semaphores, buffers and sets, then the shared parts (a later device builds them again)
void lightDrop()
{
	Vk & v = vk();
	Light & L = light();
	bool any = L.made || L.dummy.img || L.texelDummy;
	for ( const LightPassState & P : L.p )
		any = any || P.dpool || P.glDone || !P.img.empty();
	if ( !any || !v.dev )
		return;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	const bool glOk = gl().ok;
	for ( LightPassState & P : L.p ) {
		for ( LightImg & x : P.img )
			lightImgDrop( x, glOk && P.imgCtx == gl().ctx );
		lightSemsDrop( P, glOk && P.semCtx == gl().ctx );
		for ( int r = 0; r < LightPassState::kLightRing; r++ ) {
			if ( P.bufMem[r] ) {
				v.vkUnmapMemory( v.dev, P.bufMem[r] );
				v.vkFreeMemory( v.dev, P.bufMem[r], nullptr );
			}
			if ( P.buf[r] )
				v.vkDestroyBuffer( v.dev, P.buf[r], nullptr );
			if ( P.uboMem[r] ) {
				v.vkUnmapMemory( v.dev, P.uboMem[r] );
				v.vkFreeMemory( v.dev, P.uboMem[r], nullptr );
			}
			if ( P.ubo[r] )
				v.vkDestroyBuffer( v.dev, P.ubo[r], nullptr );
			if ( P.cmd[r] )
				v.vkFreeCommandBuffers( v.dev, v.pool, 1, &P.cmd[r] );
			if ( P.fence[r] )
				v.vkDestroyFence( v.dev, P.fence[r], nullptr );
		}
		if ( P.dpool )
			v.vkDestroyDescriptorPool( v.dev, P.dpool, nullptr );
	}
	lightImgDrop( L.dummy, glOk && L.dummyCtx == gl().ctx );
	if ( L.texelDummyView && L.destroyBv )
		L.destroyBv( v.dev, L.texelDummyView, nullptr );
	if ( L.texelDummyMem ) {
		v.vkUnmapMemory( v.dev, L.texelDummyMem );
		v.vkFreeMemory( v.dev, L.texelDummyMem, nullptr );
	}
	if ( L.texelDummy )
		v.vkDestroyBuffer( v.dev, L.texelDummy, nullptr );
	for ( VkPipeline & p : L.pipe )
		if ( p )
			v.vkDestroyPipeline( v.dev, p, nullptr );
	if ( L.layout )
		v.vkDestroyPipelineLayout( v.dev, L.layout, nullptr );
	if ( L.dsl )
		v.vkDestroyDescriptorSetLayout( v.dev, L.dsl, nullptr );
	for ( VkSampler s : L.samp )
		if ( s )
			v.vkDestroySampler( v.dev, s, nullptr );
	L = Light();
}
}  // namespace

namespace WwVkPresent
{
bool lightRun( const LightRun & t, std::string & why )
{
	Light & L = light();
	Gl & g = gl();
	Vk & v = vk();
	const double t0 = nowMs();
	if ( t.pass < 0 || t.pass >= LightPasses ) {
		why = "no such light pass";
		return false;
	}
	LightPassState & P = L.p[t.pass];
	auto refuse = [&]( const std::string & w ) {
		why = w;
		P.st.fails++;
		P.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		P.broken = true;
		P.brokenWhy = "on Vulkan broke: " + w;
		return refuse( P.brokenWhy );
	};
	const bool native = view().native;
	void * wantCtx = native ? nullptr : g.ctx;
	if ( P.broken )
		return refuse( P.brokenWhy );
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) )
		return refuse( "the present device or GL's entry points are not ready in this context" );
	if ( !native && !g.copyImageSubData )
		return refuse( "no glCopyImageSubData (the copies into and out of the shared twins)" );
	if ( !v.storageExt )
		return refuse( "the device lacks shaderStorageImageExtendedFormats (r32f / rg32f / r8 targets)" );
	if ( t.d.empty() || t.d.size() > size_t( kLightSets ) )
		return refuse( "a dispatch list of " + std::to_string( t.d.size() ) + " (1.." + std::to_string( kLightSets ) + ")" );
	const int ni = int( t.img.size() );
	for ( const LightImage & x : t.img ) {
		if ( x.w < 1 || x.h < 1 || x.levels < 1 || lightVkFormat( x.glFmt ) == VK_FORMAT_UNDEFINED
			|| ( !native && ( x.in || x.out ) && !x.tex ) || ( native && ( x.in || x.out ) ) )
			return refuse( "an image entry (size, levels, format " + std::to_string( x.glFmt ) + " or texture)" );
		if ( x.out && x.levels > 1 )
			return refuse( "a mipped output" );
		if ( x.tiles < 0 || ( x.tiles > 0 && ( !x.out || x.in || x.w % x.tiles || x.outLevel < 0 ) ) )
			return refuse( "a tiled output (an output only, its width a multiple of its tiles)" );
		if ( x.share ) {  // lane VKWATER4 / Wave 150D.1: a shared target's level (or full mip chain in native mode) in place
			const Shared * s = sharedFind( x.share );
			if ( x.in || x.out || x.tiles || ( !native && x.levels != 1 ) )
				return refuse( "a shared-target entry is never copied (no in / out / tiles; one level)" );
			if ( !s || s->glCtx != wantCtx || s->type == 1 || s->samples != 1 || s->glFmt != x.glFmt
				|| x.outLevel < 0 || x.outLevel + x.levels > s->levels )
				return refuse( "a shared-target entry (missing, another context, 3D, multisample, its format or level)" );
			const int n = s->type == 2 ? s->d : 1;
			if ( x.w != std::max( s->w >> x.outLevel, 1 ) * n || x.h != std::max( s->h >> x.outLevel, 1 ) )
				return refuse( "a shared-target entry's size (its level's width x layers, height)" );
		}
	}
	for ( const LightDispatch & d : t.d ) {
		if ( d.kernel < 0 || d.kernel >= LightKernels || d.out0 < 0 || d.out0 >= ni || d.out1 >= ni )
			return refuse( "a dispatch's kernel or target" );
		for ( int s : d.t )
			if ( s >= ni )
				return refuse( "a dispatch's sampled image" );
		if ( d.kernel == LightAoRaw && !v.float64 )
			return refuse( "the device lacks shaderFloat64 (the AO raw kernel's doubles)" );
		if ( d.kernel == LightGiHalf && d.t[0] < 0 )
			return refuse( "the screen GI's dispatch has no g-buffer (t[0])" );
	}
	// lane VKFAR3: the screen GI reads the DDGI atlas in place (the cascades' buffer on this device, ddgiAtlasView)
	VkBufferView atlas = VK_NULL_HANDLE;
	if ( std::any_of( t.d.begin(), t.d.end(), []( const LightDispatch & d ) { return d.kernel == LightGiHalf; } ) ) {
		if ( !t.ddgiKey )
			return refuse( "the screen GI's dispatch without a DDGI atlas key" );
		atlas = reinterpret_cast<VkBufferView>( std::uintptr_t( ddgiAtlasView( t.ddgiKey ) ) );
		if ( !atlas )
			return refuse( "no DDGI atlas on the present device under the key" );
	}
	// 2-slot async ring: wait only on slot rslot (2 frames ago); wait on other slot too if P.img views must be destroyed
	const int rslot = P.ring;
	P.ring = ( P.ring + 1 ) % LightPassState::kLightRing;
	P.curSlot = rslot;
	if ( std::string fw; !fenceDone( P.fence[rslot], P.pending[rslot], "light", fw ) )
		return refuse( fw );
	P.pending[rslot] = false;
	auto waitOtherLightSlot = [&]() {
		const int other = 1 - rslot;
		if ( P.pending[other] && P.fence[other] ) {
			std::string fw;
			fenceDone( P.fence[other], P.pending[other], "light other", fw );
			P.pending[other] = false;
		}
	};
	std::string w;
	if ( !lightStatic( w ) || !lightPassMake( P, w ) || ( !native && !lightSems( P, w ) ) )
		return breakOff( w );
	for ( const LightDispatch & d : t.d )
		if ( !L.pipe[d.kernel] )
			return breakOff( "no pipeline for light kernel " + std::to_string( d.kernel ) );
	if ( !L.dummy.img || L.dummyCtx != wantCtx ) {
		waitOtherLightSlot();
		lightImgDrop( L.dummy, !native && L.dummyCtx == g.ctx );
		if ( !lightImgMake( L.dummy, 0x881A, 1, 1, 1, w ) )
			return breakOff( "the unbound slots' image: " + w );
		L.dummyCtx = wantCtx;
	}
	// the twins (made on first use; a size, format or level change remakes one)
	if ( P.imgCtx != wantCtx ) {
		waitOtherLightSlot();
		for ( LightImg & x : P.img )
			lightImgDrop( x, false );  // another context's names: that context went
		P.img.clear();
		P.imgCtx = wantCtx;
	}
	if ( size_t( ni ) < P.img.size() ) {
		waitOtherLightSlot();
		for ( size_t i = size_t( ni ); i < P.img.size(); i++ )
			lightImgDrop( P.img[i], !native );
	}
	P.img.resize( size_t( ni ) );
	P.shares = false;
	for ( int i = 0; i < ni; i++ ) {
		const LightImage & x = t.img[size_t( i )];
		LightImg & y = P.img[size_t( i )];
		bool target = false;
		for ( const LightDispatch & d : t.d )
			target = target || d.out0 == i || d.out1 == i;
		if ( x.share ) {  // lane VKWATER4: a view of the shared target's level(s) (every layer), remade when any target moved
			const Shared & s = *sharedFind( x.share );
			P.shares = true;
			P.st.shared++;
			if ( y.borrowed && y.img == s.img && y.gen == sharedGen() && y.level == x.outLevel && y.levels == x.levels && y.glFmt == x.glFmt )
				continue;
			waitOtherLightSlot();
			lightImgDrop( y, !native );
			const std::uint32_t n = std::uint32_t( s.type == 2 ? s.d : 1 );
			if ( target ) {  // makeShared keeps storage use only when the device offers it with every other use
				VkImageFormatProperties ip {};
				const VkImageUsageFlags use = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
					| VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;
				if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, s.fmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, use, 0, &ip ) != VK_SUCCESS
					|| ip.maxArrayLayers < n || ip.maxMipLevels < std::uint32_t( s.levels ) )
					return refuse( "shared target format " + std::to_string( x.glFmt ) + " takes no storage use on the device" );
			}
			VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
			ci.image = s.img;
			ci.viewType = s.type == 2 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
			ci.format = s.fmt;
			ci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, std::uint32_t( x.outLevel ), std::uint32_t( x.levels ), 0, n };
			if ( v.vkCreateImageView( v.dev, &ci, nullptr, &y.view ) != VK_SUCCESS ) {
				y = LightImg();
				return refuse( "a shared target's level view failed" );
			}
			y.borrowed = true;
			y.img = s.img;
			y.view0 = y.view;
			y.tex = s.tex;
			y.w = x.w;
			y.h = x.h;
			y.levels = x.levels;
			y.glFmt = x.glFmt;
			y.level = x.outLevel;
			y.gen = sharedGen();
			continue;
		}
		if ( !y.borrowed && y.img && y.w == x.w && y.h == x.h && y.levels == x.levels && y.glFmt == x.glFmt )
			continue;
		waitOtherLightSlot();
		lightImgDrop( y, !native );
		if ( target ) {  // a storage target: the format must take storage use (makeShared drops it quietly)
			VkImageFormatProperties ip {};
			if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, lightVkFormat( x.glFmt ), VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
					VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, &ip ) != VK_SUCCESS )
				return breakOff( "GL format " + std::to_string( x.glFmt ) + " takes no storage use on the device" );
		}
		if ( !lightImgMake( y, x.glFmt, x.w, x.h, x.levels, w ) )
			return breakOff( "a shared twin: " + w );
	}
	// GL's inputs into the twins (every level)
	if ( !native ) {
		for ( int i = 0; i < ni; i++ ) {
			const LightImage & x = t.img[size_t( i )];
			if ( !x.in )
				continue;
			for ( int m = 0; m < x.levels; m++ ) {
				g.copyImageSubData( x.tex, kTexture2D, m, 0, 0, 0, P.img[size_t( i )].tex, kTexture2D, m, 0, 0, 0, std::max( x.w >> m, 1 ),
					std::max( x.h >> m, 1 ), 1 );
				P.st.copies++;
			}
		}
	}
	// binding 9 (256 zero bytes when the pass has no table)
	const VkDeviceSize bytes = std::max<VkDeviceSize>( 256, VkDeviceSize( t.buf.size() ) );
	if ( !lightBuf( P, rslot, bytes, w ) )
		return breakOff( w );
	std::memset( P.bufPtr[rslot], 0, size_t( bytes ) );
	if ( !t.buf.empty() )
		std::memcpy( P.bufPtr[rslot], t.buf.data(), t.buf.size() );
	// binding 31 (lane VKFAR3: GL's uniforms for the screen GI; 256 zero bytes otherwise)
	const VkDeviceSize uboBytes = std::max<VkDeviceSize>( 256, VkDeviceSize( t.ubo.size() ) );
	if ( !lightHostBuf( P.ubo[rslot], P.uboMem[rslot], P.uboPtr[rslot], P.uboBytes[rslot], uboBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT ) )
		return breakOff( "a light pass's uniform buffer failed" );
	std::memset( P.uboPtr[rslot], 0, size_t( uboBytes ) );
	if ( !t.ubo.empty() )
		std::memcpy( P.uboPtr[rslot], t.ubo.data(), t.ubo.size() );
	// one set a dispatch
	const VkDescriptorBufferInfo sbi { P.buf[rslot], 0, VK_WHOLE_SIZE };
	const VkDescriptorBufferInfo ubi { P.ubo[rslot], 0, VK_WHOLE_SIZE };
	for ( size_t k = 0; k < t.d.size(); k++ ) {
		const LightDispatch & d = t.d[k];
		const bool gi = d.kernel == LightGiHalf;
		VkDescriptorImageInfo ii[kLightBindings] = {};
		VkWriteDescriptorSet wr[kLightBindings] = {};
		const VkBufferView texel = gi ? atlas : L.texelDummyView;
		for ( std::uint32_t i = 0; i < kLightBindings; i++ ) {
			wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			wr[i].dstSet = P.set[rslot][k];
			wr[i].dstBinding = i < 10 ? i : i == 10 ? kLightUbo : i == 11 ? kLightAtlas : kLightGbuf;
			wr[i].descriptorCount = 1;
			if ( i == 10 ) {
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
				wr[i].pBufferInfo = &ubi;
			} else if ( i == 11 ) {
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
				wr[i].pTexelBufferView = &texel;
			} else if ( i == 12 ) {  // binding 46, the screen GI's g-buffer = its t[0]
				ii[i] = { VK_NULL_HANDLE, gi ? P.img[size_t( d.t[0] )].view : L.dummy.view, VK_IMAGE_LAYOUT_GENERAL };
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				wr[i].pImageInfo = &ii[i];
			} else if ( i < 5 ) {
				ii[i] = { VK_NULL_HANDLE, d.t[i] >= 0 ? P.img[size_t( d.t[i] )].view : L.dummy.view, VK_IMAGE_LAYOUT_GENERAL };
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				wr[i].pImageInfo = &ii[i];
			} else if ( i < 7 ) {
				ii[i] = { L.samp[i - 5], VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
				wr[i].pImageInfo = &ii[i];
			} else if ( i < 9 ) {  // an unbound out1 aliases out0 (a kernel without LPX_OUT1 never reads binding 8)
				const int o = i == 8 && d.out1 >= 0 ? d.out1 : d.out0;
				ii[i] = { VK_NULL_HANDLE, P.img[size_t( o )].view0, VK_IMAGE_LAYOUT_GENERAL };
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				wr[i].pImageInfo = &ii[i];
			} else {
				wr[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				wr[i].pBufferInfo = &sbi;
			}
		}
		v.vkUpdateDescriptorSets( v.dev, kLightBindings, wr, 0, nullptr );
	}
	P.d = t.d;
	std::vector<GLuint> tex;
	std::vector<GLenum> lay;
	GLuint glBuf = 0u, nb = 0u;
	if ( !native ) {
		for ( int i = 0; i < ni; i++ )
			if ( P.img[size_t( i )].tex && std::find( tex.begin(), tex.end(), P.img[size_t( i )].tex ) == tex.end() )
				tex.push_back( P.img[size_t( i )].tex );
		const GLuint nt = GLuint( tex.size() );
		lay.assign( tex.size(), kLayoutGeneral );
		glBuf = atlas ? GLuint( t.ddgiGlBuf ) : 0u;
		nb = glBuf ? 1u : 0u;
		g.signalSemaphore( P.glDoneGl, nb, nb ? &glBuf : nullptr, nt, tex.data(), lay.data() );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.light = t.pass;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( !ok )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws its stages this frame
	if ( !native ) {
		g.waitSemaphore( P.vkDoneGl, nb, nb ? &glBuf : nullptr, GLuint( tex.size() ), tex.data(), lay.data() );
		for ( int i = 0; i < ni; i++ ) {
			const LightImage & x = t.img[size_t( i )];
			if ( x.out && x.tiles > 0 ) {  // lane VKWATER4: a strip of tiles into the layers of GL's 2D array
				const int tw = x.w / x.tiles;
				for ( int l = 0; l < x.tiles; l++ ) {
					g.copyImageSubData( P.img[size_t( i )].tex, kTexture2D, 0, l * tw, 0, 0, x.tex, kTexture2DArray, x.outLevel, 0, 0, l, tw, x.h, 1 );
					P.st.copies++;
				}
			} else if ( x.out ) {
				g.copyImageSubData( P.img[size_t( i )].tex, kTexture2D, 0, 0, 0, 0, x.tex, kTexture2D, 0, 0, 0, 0, x.w, x.h, 1 );
				P.st.copies++;
			}
		}
	}
	P.pending[rslot] = true;
	const double ms = nowMs() - t0;
	P.st.runs++;
	P.st.cpuMs += ms;
	P.st.maxMs = std::max( P.st.maxMs, ms );
	return true;
}

void lightOnGl( int pass, const char * why )
{
	if ( pass < 0 || pass >= LightPasses )
		return;
	LightStat & s = light().p[pass].st;
	s.gl++;
	s.glWhy = why ? why : "";
}

OceanWaterStat takeOceanWaterStat()
{
	const OceanWaterStat s = oceanWater().take;
	oceanWater().take = OceanWaterStat();
	return s;
}

LightStat takeLightStat( int pass )
{
	if ( pass < 0 || pass >= LightPasses )
		return LightStat();
	Light & L = light();
	LightPassState & P = L.p[pass];
	LightStat s = P.st;
	s.pipelines = L.pipelines;
	s.buildMs = L.buildMs;
	if ( P.broken && s.failWhy.empty() )
		s.failWhy = P.brokenWhy;
	P.st = LightStat();
	return s;
}
}  // namespace WwVkPresent

// lane VKLIGHT2: the reflections' full-screen stages (row L4) as compute, their own crossing like the sky's
namespace
{
enum SsrPipe { kSsrS1, kSsrS1w, kSsrS2, kSsrS2w, kSsrS3, kSsrS4, kSsrS5, kSsrPipes };
struct SsrPc
{
	float c[7][4];
	std::int32_t i[4];
};
static_assert( sizeof( SsrPc ) == 128, "ssr_vk.hlsl's LpxJob" );
struct SsrJob
{
	int pipe = 0, set = 0, gx = 0, gy = 0;
};
struct Ssr
{
	static constexpr int kSsrRing = 2;
	bool made = false, broken = false;
	std::string brokenWhy;
	VkSampler linear = VK_NULL_HANDLE, point = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkDescriptorSet set[kSsrRing][5] = {};  // per ring slot x dispatch: stage 5, 1, 2, 3, 4
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline pipe[kSsrPipes] = {};
	VkBuffer buf = VK_NULL_HANDLE;  // LpxBuf: 256B per ring slot (rows 0..2 ssrPrevRot, row 3 ssrPrevProj/prevOn)
	VkDeviceMemory bufMem = VK_NULL_HANDLE;
	float * bufPtr = nullptr;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	VkCommandBuffer cmd[kSsrRing] = {};
	VkFence fence[kSsrRing] = {};
	bool pending[kSsrRing] = {};
	int ring = 0;
	int curSlot = 0;
	int pipelines = 0;
	double buildMs = 0.0;
	SsrPc pc {};
	SsrJob jobs[5];
	int nJobs = 0;
	// Wave 150D.1: native depth mip -> atlas copy recorded inside ssrWork (zero GL copyImageSubData)
	bool nativeAtlasCopy = false;
	VkImage nativeMipImg[4] = {};
	int nativeMipW[4] = {}, nativeMipH[4] = {}, nativeMipOff[4] = {};
	VkImage nativeAtlasImg = VK_NULL_HANDLE;
	WwVkPresent::SsrStat st;
};

Ssr & ssrS()
{
	static Ssr s;
	return s;
}

// the device-time parts (once): samplers, the set layout (LightBindingsVk.hlsli + binding 10), 5 sets, the layout, the 7
// pipelines (the tone cache), the table buffer, the command buffer and its fence
bool ssrStatic( std::string & why )
{
	Vk & v = vk();
	Ssr & S = ssrS();
	if ( S.made )
		return true;
	const double t0 = nowMs();
	VkSamplerCreateInfo sci { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
	sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sci.maxLod = 0.0f;
	sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
	const bool sOk = v.vkCreateSampler( v.dev, &sci, nullptr, &S.linear ) == VK_SUCCESS;
	sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
	if ( !sOk || v.vkCreateSampler( v.dev, &sci, nullptr, &S.point ) != VK_SUCCESS ) {
		why = "vkCreateSampler (the reflections) failed";
		return false;
	}
	// 0-4 and 10 sampled, 5 / 6 samplers, 7 the storage target, 9 the table (8 unused by ssr_vk.hlsl)
	const std::uint32_t num[10] = { 0, 1, 2, 3, 4, 10, 5, 6, 7, 9 };
	VkDescriptorSetLayoutBinding b[10] = {};
	for ( int k = 0; k < 10; k++ ) {
		b[k].binding = num[k];
		b[k].descriptorType = k < 6 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : k < 8 ? VK_DESCRIPTOR_TYPE_SAMPLER
			: k == 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		b[k].descriptorCount = 1;
		b[k].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
	}
	VkDescriptorSetLayoutCreateInfo lci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	lci.bindingCount = 10;
	lci.pBindings = b;
	VkDescriptorPoolSize ps[4] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 30 * Ssr::kSsrRing }, { VK_DESCRIPTOR_TYPE_SAMPLER, 10 * Ssr::kSsrRing },
		{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * Ssr::kSsrRing }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 * Ssr::kSsrRing } };
	VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pci.maxSets = 5 * Ssr::kSsrRing;
	pci.poolSizeCount = 4;
	pci.pPoolSizes = ps;
	if ( v.vkCreateDescriptorSetLayout( v.dev, &lci, nullptr, &S.dsl ) != VK_SUCCESS
		|| v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &S.dpool ) != VK_SUCCESS ) {
		why = "the reflections' descriptor set layout / pool failed";
		return false;
	}
	VkDescriptorSetLayout dsls[5] = { S.dsl, S.dsl, S.dsl, S.dsl, S.dsl };
	VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
	dai.descriptorPool = S.dpool;
	dai.descriptorSetCount = 5;
	dai.pSetLayouts = dsls;
	const VkPushConstantRange pr { VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( SsrPc ) ) };
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.setLayoutCount = 1;
	plci.pSetLayouts = &S.dsl;
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pr;
	bool setsOk = true;
	for ( int r = 0; r < Ssr::kSsrRing; r++ )
		setsOk = setsOk && v.vkAllocateDescriptorSets( v.dev, &dai, S.set[r] ) == VK_SUCCESS;
	if ( !setsOk || v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &S.layout ) != VK_SUCCESS ) {
		why = "the reflections' descriptor sets / pipeline layout failed";
		return false;
	}
	struct Code
	{
		const std::uint32_t * p;
		size_t bytes;
	};
	const Code code[kSsrPipes] = { { vkframe_ssr_view_s1_spv, sizeof( vkframe_ssr_view_s1_spv ) },
		{ vkframe_ssr_view_s1w_spv, sizeof( vkframe_ssr_view_s1w_spv ) }, { vkframe_ssr_view_s2_spv, sizeof( vkframe_ssr_view_s2_spv ) },
		{ vkframe_ssr_view_s2w_spv, sizeof( vkframe_ssr_view_s2w_spv ) }, { vkframe_ssr_view_s3_spv, sizeof( vkframe_ssr_view_s3_spv ) },
		{ vkframe_ssr_view_s4_spv, sizeof( vkframe_ssr_view_s4_spv ) }, { vkframe_ssr_view_s5_spv, sizeof( vkframe_ssr_view_s5_spv ) } };
	for ( int k = 0; k < kSsrPipes; k++ ) {
		VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		mci.codeSize = code[k].bytes;
		mci.pCode = code[k].p;
		VkShaderModule m = VK_NULL_HANDLE;
		if ( v.vkCreateShaderModule( v.dev, &mci, nullptr, &m ) != VK_SUCCESS ) {
			why = "the reflections' shader module " + std::to_string( k ) + " failed";
			return false;
		}
		VkComputePipelineCreateInfo cp { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
		cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		cp.stage.module = m;
		cp.stage.pName = "main";
		cp.layout = S.layout;
		const VkResult r = v.vkCreateComputePipelines( v.dev, tone().cache, 1, &cp, nullptr, &S.pipe[k] );
		v.vkDestroyShaderModule( v.dev, m, nullptr );
		if ( r != VK_SUCCESS ) {
			why = "vkCreateComputePipelines (the reflections, " + std::to_string( k ) + ") failed";
			return false;
		}
		S.pipelines++;
	}
	toneCacheSave();
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = 256u * Ssr::kSsrRing;
	bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
	bool mapped = v.vkCreateBuffer( v.dev, &bci, nullptr, &S.buf ) == VK_SUCCESS;
	if ( mapped ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, S.buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		mapped = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &S.bufMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, S.buf, S.bufMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, S.bufMem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS;
		S.bufPtr = static_cast<float *>( p );
	}
	if ( !mapped || !S.bufPtr ) {
		why = "the reflections' table buffer failed";
		return false;
	}
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = Ssr::kSsrRing;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, S.cmd ) != VK_SUCCESS ) {
		why = "the reflections' command buffers failed";
		return false;
	}
	for ( int r = 0; r < Ssr::kSsrRing; r++ ) {
		S.pending[r] = false;
		if ( v.vkCreateFence( v.dev, &fi, nullptr, &S.fence[r] ) != VK_SUCCESS ) {
			why = "the reflections' fences failed";
			return false;
		}
	}
	S.buildMs = nowMs() - t0;
	S.made = true;
	return true;
}

void ssrSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Ssr & S = ssrS();
	if ( glAlive )
		for ( GLuint * s : { &S.glDoneGl, &S.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &S.glDone, &S.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	S.glDoneGl = S.vkDoneGl = 0;
	S.glDone = S.vkDone = VK_NULL_HANDLE;
	S.semCtx = nullptr;
}

bool ssrSems( std::string & why )
{
	Gl & g = gl();
	Ssr & S = ssrS();
	if ( S.glDone && S.semCtx == g.ctx )
		return true;
	ssrSemsDrop( false );
	if ( !exportSem( S.glDone, S.glDoneGl, why ) || !exportSem( S.vkDone, S.vkDoneGl, why ) ) {
		ssrSemsDrop( true );
		return false;
	}
	S.semCtx = g.ctx;
	return true;
}

// the worker: the recorded dispatches in GL's order, a compute barrier between each, waiting GL's signal, with the fence
bool ssrWork( std::string & why )
{
	Vk & v = vk();
	Ssr & S = ssrS();
	const int rslot = S.curSlot;
	VkCommandBuffer cmd = S.cmd[rslot];
	VkFence fence = S.fence[rslot];
	v.vkResetFences( v.dev, 1, &fence );
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( cmd, &bi );
	if ( S.nativeAtlasCopy && S.nativeAtlasImg ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		for ( int m = 0; m < 4; m++ ) {
			if ( !S.nativeMipImg[m] )
				continue;
			VkImageCopy cp {};
			cp.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			cp.dstOffset = { S.nativeMipOff[m], 0, 0 };
			cp.extent = { std::uint32_t( S.nativeMipW[m] ), std::uint32_t( S.nativeMipH[m] ), 1 };
			v.vkCmdCopyImage( cmd, S.nativeMipImg[m], VK_IMAGE_LAYOUT_GENERAL, S.nativeAtlasImg, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
		}
		VkMemoryBarrier mid { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mid.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		mid.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mid, 0, nullptr, 0, nullptr );
	}
	v.vkCmdPushConstants( cmd, S.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, std::uint32_t( sizeof( SsrPc ) ), &S.pc );
	for ( int k = 0; k < S.nJobs; k++ ) {
		const SsrJob & j = S.jobs[k];
		if ( k ) {
			VkMemoryBarrier mb { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
			mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
				nullptr, 0, nullptr );
		}
		v.vkCmdBindPipeline( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.pipe[j.pipe] );
		v.vkCmdBindDescriptorSets( cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S.layout, 0, 1, &S.set[rslot][j.set], 0, nullptr );
		v.vkCmdDispatch( cmd, std::uint32_t( ( j.gx + 7 ) / 8 ), std::uint32_t( ( j.gy + 7 ) / 8 ), 1 );
	}
	if ( v.vkEndCommandBuffer( cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the reflections) failed";
		return false;
	}
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &S.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &S.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the reflections) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

// shutdown: the crossing's semaphores (GL's names); the pipelines stay with the device
void ssrDrop()
{
	Ssr & S = ssrS();
	const bool anyPend = S.pending[0] || S.pending[1];
	if ( !S.glDone && !anyPend )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	S.pending[0] = S.pending[1] = false;
	ssrSemsDrop( gl().ok && S.semCtx == gl().ctx );
}
}  // namespace

namespace WwVkPresent
{
bool ssrRun( const SsrRun & t, std::string & why )
{
	Ssr & S = ssrS();
	Gl & g = gl();
	Vk & v = vk();
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.st.fails++;
		S.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		S.broken = true;
		S.brokenWhy = "the reflections on Vulkan broke: " + w;
		return refuse( S.brokenWhy );
	};
	const bool native = view().native;
	if ( S.broken )
		return refuse( S.brokenWhy );
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) )
		return refuse( "the present device or GL's entry points are not ready in this context" );
	if ( !t.stage5 && !t.march )
		return refuse( "no stage asked" );
	if ( t.W < 1 || t.H < 1 || t.hw != ( t.W + 1 ) / 2 || t.hh != ( t.H + 1 ) / 2 )
		return refuse( "the pass's sizes" );
	if ( !native && !g.copyImageSubData )
		return refuse( "no glCopyImageSubData (the inputs' copies into their twins)" );
	if ( native ) {
		if ( !t.gbufKey || ( t.prevOn && !t.prevKey ) || ( t.march && ( !t.mipKey[1] || !t.mipKey[2] || !t.mipKey[3] || !t.mipKey[4] ) ) )
			return refuse( "a native SSR input key is missing" );
	} else {
		if ( !t.gbuf || ( t.prevOn && !t.prev ) || ( t.march && ( !t.mip[1] || !t.mip[2] || !t.mip[3] || !t.mip[4] ) ) )
			return refuse( "an input texture is missing" );
	}
	if ( t.prevOn && t.prevFmt != kRgba16f && t.prevFmt != kRgba32f )
		return refuse( "the previous frame's format " + std::to_string( t.prevFmt ) + " has no twin" );
	const int rslot = S.ring;
	S.ring = ( S.ring + 1 ) % Ssr::kSsrRing;
	S.curSlot = rslot;
	if ( std::string fw; !fenceDone( S.fence[rslot], S.pending[rslot], "ssr", fw ) )
		return refuse( fw );
	S.pending[rslot] = false;
	std::string w;
	if ( !ssrStatic( w ) || ( !native && !ssrSems( w ) ) )
		return breakOff( w );
	// the shared targets the caller made (sharedTarget / sharedTargetNative)
	auto viewOf = [&]( std::uintptr_t key, unsigned tex ) -> VkImageView {
		const Shared * s = sharedFind( key );
		return s && ( native || ( tex && s->tex == tex ) ) ? s->view : VK_NULL_HANDLE;
	};
	const VkImageView vScene = viewOf( t.sceneKey, t.scene );
	if ( !vScene )
		return refuse( "the scene target is not shared" );
	VkImageView vRay = VK_NULL_HANDLE, vRaw = VK_NULL_HANDLE, vAcross = VK_NULL_HANDLE, vFin = VK_NULL_HANDLE;
	if ( t.march ) {
		vRay = viewOf( t.rayKey, t.ray );
		vRaw = viewOf( t.rawKey, t.raw );
		vAcross = viewOf( t.acrossKey, t.across );
		vFin = viewOf( t.finKey, t.fin );
		if ( !vRay || !vRaw || !vAcross || !vFin )
			return refuse( "a half-size target is not shared" );
	}
	const VkImageView vWray = t.haveWater ? viewOf( t.wrayKey, t.wray ) : VK_NULL_HANDLE;
	if ( t.haveWater && !vWray )
		return refuse( "the water's ray target is not shared" );
	GLuint gbufTw = 0, atlasTw = 0, prevTw = 0;
	int atlasW = 0, off[4] = {};
	S.nativeAtlasCopy = false;
	S.nativeAtlasImg = VK_NULL_HANDLE;
	if ( t.march ) {
		for ( int m = 1; m < 5; m++ ) {
			off[m - 1] = atlasW;
			atlasW += t.mipW[m];
		}
	}
	VkImageView vGbuf = VK_NULL_HANDLE, vAtlas = VK_NULL_HANDLE, vPrev = VK_NULL_HANDLE;
	if ( native ) {
		vGbuf = viewOf( t.gbufKey, 0 );
		if ( t.march ) {
			if ( atlasW < 1 || t.mipH[1] < 1 || !sharedTargetNative( t.atlasKey, 0, atlasW, t.mipH[1], 1, kGlR32f, w ) )
				return refuse( "the native depth mips' atlas: " + w );
			const Shared * sa = sharedFind( t.atlasKey );
			if ( !sa || !sa->img || !sa->view )
				return refuse( "the native depth mips' atlas has no view" );
			vAtlas = sa->view;
			S.nativeAtlasImg = sa->img;
			for ( int m = 1; m < 5; m++ ) {
				const Shared * sm = sharedFind( t.mipKey[m] );
				if ( !sm || !sm->img )
					return refuse( "native SSR depth mip missing" );
				S.nativeMipImg[m - 1] = sm->img;
				S.nativeMipW[m - 1] = t.mipW[m];
				S.nativeMipH[m - 1] = t.mipH[m];
				S.nativeMipOff[m - 1] = off[m - 1];
			}
			S.nativeAtlasCopy = true;
		} else {
			vAtlas = vGbuf;
		}
		vPrev = t.prevOn ? viewOf( t.prevKey, 0 ) : vGbuf;
		if ( !vGbuf || !vAtlas || !vPrev )
			return refuse( "a native SSR input has no view" );
	} else {
		if ( !sharedTarget( t.gbufKey, 0, t.W, t.H, 1, kRgba32f, gbufTw, w ) )
			return refuse( "the g-buffer's twin: " + w );
		if ( t.march && ( atlasW < 1 || t.mipH[1] < 1 || !sharedTarget( t.atlasKey, 0, atlasW, t.mipH[1], 1, kGlR32f, atlasTw, w ) ) )
			return refuse( "the depth mips' atlas: " + w );
		if ( t.prevOn && !sharedTarget( t.prevKey, 0, t.W, t.H, 1, t.prevFmt, prevTw, w ) )
			return refuse( "the previous frame's twin: " + w );
		vGbuf = viewOf( t.gbufKey, gbufTw );
		vAtlas = t.march ? viewOf( t.atlasKey, atlasTw ) : vGbuf;
		vPrev = t.prevOn ? viewOf( t.prevKey, prevTw ) : vGbuf;
		if ( !vGbuf || !vAtlas || !vPrev )
			return refuse( "a twin has no view" );
		g.copyImageSubData( t.gbuf, kTexture2D, 0, 0, 0, 0, gbufTw, kTexture2D, 0, 0, 0, 0, t.W, t.H, 1 );
		if ( t.march )
			for ( int m = 1; m < 5; m++ )
				g.copyImageSubData( t.mip[m], kTexture2D, 0, 0, 0, 0, atlasTw, kTexture2D, 0, off[m - 1], 0, 0, t.mipW[m], t.mipH[m], 1 );
		if ( t.prevOn )
			g.copyImageSubData( t.prev, kTexture2D, 0, 0, 0, 0, prevTw, kTexture2D, 0, 0, 0, 0, t.W, t.H, 1 );
	}
	// the push block and the table (the fence above: the GPU no longer reads either)
	std::memcpy( S.pc.c, t.c, sizeof( t.c ) );
	for ( int m = 0; m < 4; m++ )
		S.pc.c[6][m] = float( off[m] + ( ( t.red & 1 ) ? 1 : 0 ) );
	for ( int k = 0; k < 4; k++ )
		S.pc.i[k] = t.i[k];
	const bool untransposed = ( t.red & 2 ) != 0;
	float * slotBuf = S.bufPtr + std::size_t( rslot ) * 64u;
	for ( int k = 0; k < 3; k++ ) {
		for ( int c = 0; c < 3; c++ )
			slotBuf[k * 4 + c] = untransposed ? t.prevM[k * 3 + c] : t.prevM[c * 3 + k];
		slotBuf[k * 4 + 3] = t.prevT[k];
	}
	slotBuf[12] = t.prevProj[0];
	slotBuf[13] = t.prevProj[1];
	slotBuf[14] = t.prevOn ? 1.0f : 0.0f;
	slotBuf[15] = 0.0f;
	// the sets: stage 5 / 1 / 2 / 3 / 4; T3 the stage before (stage 5 and 1: a dummy), an absent input the g-buffer's view
	const VkImageView src[5] = { vGbuf, vGbuf, vRay, vRaw, vAcross };
	const VkImageView out[5] = { vScene, vRay, vRaw, vAcross, vFin };
	VkDescriptorImageInfo ii[5][9] = {};
	VkDescriptorBufferInfo bi { S.buf, VkDeviceSize( rslot ) * 256u, 64 };
	VkWriteDescriptorSet ws[5 * 10] = {};
	int nw = 0;
	for ( int s = 0; s < 5; s++ ) {
		if ( !out[s] )
			continue;
		const VkImageView sampled[6] = { vGbuf, vAtlas, vScene, src[s], vWray ? vWray : vGbuf, vPrev };
		const std::uint32_t num[6] = { 0, 1, 2, 3, 4, 10 };
		for ( int k = 0; k < 9; k++ ) {
			VkWriteDescriptorSet & x = ws[nw++];
			x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			x.dstSet = S.set[rslot][s];
			x.descriptorCount = 1;
			x.pImageInfo = &ii[s][k];
			ii[s][k].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
			if ( k < 6 ) {
				x.dstBinding = num[k];
				x.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				ii[s][k].imageView = sampled[k];
			} else if ( k < 8 ) {
				x.dstBinding = std::uint32_t( k - 1 );
				x.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
				ii[s][k].sampler = k == 6 ? S.linear : S.point;
			} else {
				x.dstBinding = 7;
				x.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				ii[s][k].imageView = out[s];
			}
		}
		VkWriteDescriptorSet & x = ws[nw++];
		x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		x.dstSet = S.set[rslot][s];
		x.dstBinding = 9;
		x.descriptorCount = 1;
		x.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		x.pBufferInfo = &bi;
	}
	v.vkUpdateDescriptorSets( v.dev, std::uint32_t( nw ), ws, 0, nullptr );
	// GL's order: stage 5 (the bounce's donor, full size), then 1-4 at half size
	const bool look = t.waterLook && !( t.red & 4 );
	S.nJobs = 0;
	if ( t.stage5 && !( t.red & 8 ) )
		S.jobs[S.nJobs++] = { kSsrS5, 0, t.W, t.H };
	if ( t.march ) {
		S.jobs[S.nJobs++] = { look ? kSsrS1w : kSsrS1, 1, t.hw, t.hh };
		S.jobs[S.nJobs++] = { look ? kSsrS2w : kSsrS2, 2, t.hw, t.hh };
		S.jobs[S.nJobs++] = { kSsrS3, 3, t.hw, t.hh };
		S.jobs[S.nJobs++] = { kSsrS4, 4, t.hw, t.hh };
	}
	// GL's scene pass, water's rays and the copies done -> the worker's stages -> GL's readers
	GLuint tex[10] = {};
	GLenum lay[10] = {};
	int n = 0;
	if ( !native ) {
		for ( GLuint x : { GLuint( t.scene ), GLuint( gbufTw ), GLuint( atlasTw ), GLuint( prevTw ), GLuint( t.haveWater ? t.wray : 0 ),
				 GLuint( t.march ? t.ray : 0 ), GLuint( t.march ? t.raw : 0 ), GLuint( t.march ? t.across : 0 ), GLuint( t.march ? t.fin : 0 ) } )
			if ( x ) {
				tex[n] = x;
				lay[n++] = kLayoutGeneral;
			}
		g.signalSemaphore( S.glDoneGl, 0, nullptr, GLuint( n ), tex, lay );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.ssr = true;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( !ok )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL runs its stages this frame
	if ( !native )
		g.waitSemaphore( S.vkDoneGl, 0, nullptr, GLuint( n ), tex, lay );
	S.pending[rslot] = true;
	const double ms = nowMs() - t0;
	S.st.runs++;
	S.st.cpuMs += ms;
	S.st.maxMs = std::max( S.st.maxMs, ms );
	return true;
}

void ssrOnGl( const char * why )
{
	WwVkPresent::glGuard( "ssr", 1 );  // lane VKFLIGHT4: the view GL guard
	Ssr & S = ssrS();
	S.st.gl++;
	S.st.glWhy = why ? why : "";
}

SsrStat takeSsrStat()
{
	Ssr & S = ssrS();
	SsrStat s = S.st;
	s.pipelines = S.pipelines;
	s.buildMs = S.buildMs;
	if ( S.broken && s.failWhy.empty() )
		s.failWhy = S.brokenWhy;
	S.st = SsrStat();
	return s;
}
}  // namespace WwVkPresent

// lane VKSHADOW1: the sun cascades' queued solid casters on the present device (plan row G6), one crossing after GL's pass
namespace
{
struct CsmBuf
{
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkDeviceSize cap = 0;
	void * ptr = nullptr;      // a host-visible one, mapped
	GLuint gl = 0, obj = 0;    // an exported one: GL's buffer over the same memory
	void * glCtx = nullptr;
};
struct CsmFb
{
	std::uintptr_t key = 0;
	int layer = 0, w = 0, h = 0;
	VkImageView view = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
};
// lane VKSHADOW4: a per-draw caster's place in the mesh pool (vklamp.inc LampPlace's law; that file comes later in this TU)
struct CsmPlace
{
	std::uint64_t gen = 0;
	std::uint32_t firstIndex = 0, verts = 0, indices = 0;
	std::int32_t baseVertex = 0;
	bool uv = false;  // lane VKSHADOW8: its uvs copied into muv
	bool wind = false;  // lane VKSHADOW10: its wind weights copied into mwind
};
struct Csm
{
	bool made = false, broken = false;
	std::string brokenWhy;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline pipe[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };  // 0 back faces culled, 1 two-sided
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;
	CsmBuf pos, idx, mats, cmds;
	CsmBuf mpos, midx;                          // lane VKSHADOW4: the mesh pool (host-visible, Vulkan's own)
	std::map<std::uintptr_t, CsmPlace> pool;    // key -> place in mpos / midx
	std::uint64_t posUsed = 0, idxUsed = 0;
	std::vector<std::uint32_t> mcmd;            // per mesh draw: index count, instances, first index, vertex offset, matrix
	std::vector<CsmFb> fbs;
	std::uint64_t fbGen = 0;
	std::vector<WwVkPresent::CsmDraw> d;
	std::vector<int> dFb;  // per draw: its framebuffer in fbs
	int pipelines = 0;
	double buildMs = 0.0;
	WwVkPresent::CsmStat st;
	// lane VKSHADOW6: the Scroll remap's pipeline (its own layout: one sampled image, a fragment push block) and its set,
	// written when the scratch's view or the shared generation moves; rmRed = the gates-only GL_ALWAYS pipeline
	VkDescriptorSetLayout rmDsl = VK_NULL_HANDLE;
	VkPipelineLayout rmLayout = VK_NULL_HANDLE;
	VkShaderModule rmVs = VK_NULL_HANDLE, rmPs = VK_NULL_HANDLE;
	VkPipeline rmPipe = VK_NULL_HANDLE;
	VkDescriptorPool rmPool = VK_NULL_HANDLE;
	VkDescriptorSet rmSet = VK_NULL_HANDLE;
	VkImageView rmView = VK_NULL_HANDLE;
	std::uint64_t rmGen = 0;
	bool rmRed = false;
	// lane VKSHADOW8: the alpha-tested casters (csm_at_view_vs / _ps): the uvs beside mpos (8 bytes a vertex at the same
	// base vertex), their pipelines (0 culled, 1 two-sided; the map + its sampler, push 64 vertex + 24 fragment bytes) and
	// kCsmAtSets sets made once, one a distinct map a run (written each run: the last run is done); dSet = per draw (none: solid)
	CsmBuf muv;
	VkDescriptorSetLayout atDsl = VK_NULL_HANDLE;
	VkPipelineLayout atLayout = VK_NULL_HANDLE;
	VkShaderModule atVs = VK_NULL_HANDLE, atPs = VK_NULL_HANDLE;
	VkPipeline atPipe[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
	VkDescriptorPool atPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> atSets, dSet;
	// lane VKSHADOW10: the swaying casters (csm_sway_view_vs, no fragment stage): the wind weights beside mpos (4 bytes a
	// vertex at the same base vertex, binding 3) and their pipelines (0 culled, 1 two-sided; push kCsmSwayPush vertex bytes)
	CsmBuf mwind;
	VkPipelineLayout swLayout = VK_NULL_HANDLE;
	VkShaderModule swVs = VK_NULL_HANDLE;
	VkPipeline swPipe[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
	VkImage clearDepthImg = VK_NULL_HANDLE;
	int clearDepthLayers = 0;
};
constexpr std::uint32_t kCsmCmdBytes = 20;
constexpr std::uint32_t kCsmAtPush = 24;   // lane VKSHADOW8: uvScale, uvOffset, alpha, alphaThreshold (after the 64-byte clip)
constexpr std::uint32_t kCsmAtSets = 256;  // lane VKSHADOW8: distinct alpha maps a run
constexpr std::uint32_t kCsmSwayPush = 128;  // lane VKSHADOW10: clip, viewMatrix columns + block centre, block w / amp / time
constexpr std::uint32_t kCsmRemapPush = 28;  // lane VKSHADOW6: layer, srcX, srcY, srcW, srcH, zScale, zBias  // GpuDriven::DrawCmd = VkDrawIndexedIndirectCommand

Csm & csmS()
{
	static Csm s;
	return s;
}

// the device-time parts (once): the pipeline layout (one 64-byte vertex push block), the module, the render pass (one
// D16 attachment, LOAD / STORE, GENERAL), both pipelines, the command buffer and its fence
bool csmStatic( std::string & why )
{
	Vk & v = vk();
	Csm & S = csmS();
	if ( S.made )
		return true;
	const double t0 = nowMs();
	VkPushConstantRange pr { VK_SHADER_STAGE_VERTEX_BIT, 0, 64 };
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pr;
	VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	mci.codeSize = sizeof( vkframe_csm_view_vs_spv );
	mci.pCode = vkframe_csm_view_vs_spv;
	if ( v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &S.layout ) != VK_SUCCESS
		|| v.vkCreateShaderModule( v.dev, &mci, nullptr, &S.vs ) != VK_SUCCESS ) {
		why = "the cascades' pipeline layout / shader module failed";
		return false;
	}
	VkAttachmentDescription at {};
	at.format = VK_FORMAT_D16_UNORM;
	at.samples = VK_SAMPLE_COUNT_1_BIT;
	at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
	const VkAttachmentReference dr { 0, VK_IMAGE_LAYOUT_GENERAL };
	VkSubpassDescription sp {};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.pDepthStencilAttachment = &dr;
	VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
	rci.attachmentCount = 1;
	rci.pAttachments = &at;
	rci.subpassCount = 1;
	rci.pSubpasses = &sp;
	if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &S.pass ) != VK_SUCCESS ) {
		why = "vkCreateRenderPass (the cascades) failed";
		return false;
	}
	VkPipelineShaderStageCreateInfo st { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
	st.stage = VK_SHADER_STAGE_VERTEX_BIT;
	st.module = S.vs;
	st.pName = "main";
	// binding 0: the pool's vec3 positions; binding 1: one model-view matrix per caster (baseInstance), GL columns at 1-4
	const VkVertexInputBindingDescription vb[2] = { { 0, 12, VK_VERTEX_INPUT_RATE_VERTEX }, { 1, 64, VK_VERTEX_INPUT_RATE_INSTANCE } };
	const VkVertexInputAttributeDescription va[5] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
		{ 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
		{ 3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32 }, { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48 } };
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = 2;
	vi.pVertexBindingDescriptions = vb;
	vi.vertexAttributeDescriptionCount = 5;
	vi.pVertexAttributeDescriptions = va;
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	// no y flip: GL's window rows from the bottom are the image's rows from the top, so GL's CCW front is Vulkan's CW
	rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
	rs.depthBiasEnable = VK_TRUE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = VK_TRUE;
	ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	const VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 3;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gp.stageCount = 1;
	gp.pStages = &st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vps;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pDepthStencilState = &ds;
	gp.pColorBlendState = &cbs;
	gp.pDynamicState = &dy;
	gp.layout = S.layout;
	gp.renderPass = S.pass;
	for ( int k = 0; k < 2; k++ ) {
		rs.cullMode = k ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
		if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &S.pipe[k] ) != VK_SUCCESS ) {
			why = std::string( "vkCreateGraphicsPipelines (the cascades, " ) + ( k ? "two-sided" : "culled" ) + ") failed";
			return false;
		}
	}
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if ( v.vkCreateFence( v.dev, &fi, nullptr, &S.fence ) != VK_SUCCESS || v.vkAllocateCommandBuffers( v.dev, &cai, &S.cmd ) != VK_SUCCESS ) {
		why = "the cascades' fence / command buffer failed";
		return false;
	}
	// lane VKSHADOW6: the Scroll remap (csm_remap_view_vs / _ps): no vertex data, cull and bias off, LEQUAL (GL draws it
	// GL_ALWAYS onto a fresh clear before its casters: the same minimum); gates-only red WW_VKCSM_REMAP_RED=1: GL_ALWAYS
	{
		const VkDescriptorSetLayoutBinding rb { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
		VkDescriptorSetLayoutCreateInfo dci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
		dci.bindingCount = 1;
		dci.pBindings = &rb;
		const VkPushConstantRange rpr { VK_SHADER_STAGE_FRAGMENT_BIT, 0, kCsmRemapPush };
		VkShaderModuleCreateInfo rvm { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }, rpm { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		rvm.codeSize = sizeof( vkframe_csm_remap_view_vs_spv );
		rvm.pCode = vkframe_csm_remap_view_vs_spv;
		rpm.codeSize = sizeof( vkframe_csm_remap_view_ps_spv );
		rpm.pCode = vkframe_csm_remap_view_ps_spv;
		const VkDescriptorPoolSize rps { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 };
		VkDescriptorPoolCreateInfo rdp { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		rdp.maxSets = 1;
		rdp.poolSizeCount = 1;
		rdp.pPoolSizes = &rps;
		if ( v.vkCreateDescriptorSetLayout( v.dev, &dci, nullptr, &S.rmDsl ) != VK_SUCCESS
			|| v.vkCreateShaderModule( v.dev, &rvm, nullptr, &S.rmVs ) != VK_SUCCESS
			|| v.vkCreateShaderModule( v.dev, &rpm, nullptr, &S.rmPs ) != VK_SUCCESS
			|| v.vkCreateDescriptorPool( v.dev, &rdp, nullptr, &S.rmPool ) != VK_SUCCESS ) {
			why = "the cascades' remap set layout / shader modules / descriptor pool failed";
			return false;
		}
		VkPipelineLayoutCreateInfo rl { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		rl.setLayoutCount = 1;
		rl.pSetLayouts = &S.rmDsl;
		rl.pushConstantRangeCount = 1;
		rl.pPushConstantRanges = &rpr;
		VkDescriptorSetAllocateInfo rai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		rai.descriptorPool = S.rmPool;
		rai.descriptorSetCount = 1;
		rai.pSetLayouts = &S.rmDsl;
		if ( v.vkCreatePipelineLayout( v.dev, &rl, nullptr, &S.rmLayout ) != VK_SUCCESS
			|| v.vkAllocateDescriptorSets( v.dev, &rai, &S.rmSet ) != VK_SUCCESS ) {
			why = "the cascades' remap pipeline layout / descriptor set failed";
			return false;
		}
		VkPipelineShaderStageCreateInfo rst[2] = { st, st };
		rst[0].module = S.rmVs;
		rst[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		rst[1].module = S.rmPs;
		VkPipelineVertexInputStateCreateInfo rvi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		const char * e = std::getenv( "WW_VKCSM_REMAP_RED" );
		S.rmRed = e && std::atoi( e ) == 1;
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.depthBiasEnable = VK_FALSE;
		ds.depthCompareOp = S.rmRed ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_LESS_OR_EQUAL;
		gp.stageCount = 2;
		gp.pStages = rst;
		gp.pVertexInputState = &rvi;
		gp.layout = S.rmLayout;
		if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &S.rmPipe ) != VK_SUCCESS ) {
			why = "vkCreateGraphicsPipelines (the cascades' remap) failed";
			return false;
		}
	}
	// lane VKSHADOW8: the alpha-tested casters (csm_at_view_vs / _ps, lookdev_csmdepth_at's twin): the casters' state plus
	// the uvs (binding 2, location 5) and the alpha test; the map and its sampler at set 0 bindings 0 / 1
	{
		const VkDescriptorSetLayoutBinding ab[2] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			{ 1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr } };
		VkDescriptorSetLayoutCreateInfo dci { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
		dci.bindingCount = 2;
		dci.pBindings = ab;
		const VkPushConstantRange apr[2] = { { VK_SHADER_STAGE_VERTEX_BIT, 0, 64 }, { VK_SHADER_STAGE_FRAGMENT_BIT, 64, kCsmAtPush } };
		VkShaderModuleCreateInfo avm { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }, apm { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		avm.codeSize = sizeof( vkframe_csm_at_view_vs_spv );
		avm.pCode = vkframe_csm_at_view_vs_spv;
		apm.codeSize = sizeof( vkframe_csm_at_view_ps_spv );
		apm.pCode = vkframe_csm_at_view_ps_spv;
		const VkDescriptorPoolSize aps[2] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kCsmAtSets }, { VK_DESCRIPTOR_TYPE_SAMPLER, kCsmAtSets } };
		VkDescriptorPoolCreateInfo adp { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
		adp.maxSets = kCsmAtSets;
		adp.poolSizeCount = 2;
		adp.pPoolSizes = aps;
		if ( v.vkCreateDescriptorSetLayout( v.dev, &dci, nullptr, &S.atDsl ) != VK_SUCCESS
			|| v.vkCreateShaderModule( v.dev, &avm, nullptr, &S.atVs ) != VK_SUCCESS
			|| v.vkCreateShaderModule( v.dev, &apm, nullptr, &S.atPs ) != VK_SUCCESS
			|| v.vkCreateDescriptorPool( v.dev, &adp, nullptr, &S.atPool ) != VK_SUCCESS ) {
			why = "the cascades' alpha set layout / shader modules / descriptor pool failed";
			return false;
		}
		VkPipelineLayoutCreateInfo al { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		al.setLayoutCount = 1;
		al.pSetLayouts = &S.atDsl;
		al.pushConstantRangeCount = 2;
		al.pPushConstantRanges = apr;
		const std::vector<VkDescriptorSetLayout> sl( kCsmAtSets, S.atDsl );
		VkDescriptorSetAllocateInfo aai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		aai.descriptorPool = S.atPool;
		aai.descriptorSetCount = kCsmAtSets;
		aai.pSetLayouts = sl.data();
		S.atSets.assign( kCsmAtSets, VK_NULL_HANDLE );
		if ( v.vkCreatePipelineLayout( v.dev, &al, nullptr, &S.atLayout ) != VK_SUCCESS
			|| v.vkAllocateDescriptorSets( v.dev, &aai, S.atSets.data() ) != VK_SUCCESS ) {
			why = "the cascades' alpha pipeline layout / descriptor sets failed";
			return false;
		}
		VkPipelineShaderStageCreateInfo ast[2] = { st, st };
		ast[0].module = S.atVs;
		ast[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		ast[1].module = S.atPs;
		const VkVertexInputBindingDescription avb[3] = { vb[0], vb[1], { 2, 8, VK_VERTEX_INPUT_RATE_VERTEX } };
		const VkVertexInputAttributeDescription ava[6] = { va[0], va[1], va[2], va[3], va[4], { 5, 2, VK_FORMAT_R32G32_SFLOAT, 0 } };
		VkPipelineVertexInputStateCreateInfo avi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		avi.vertexBindingDescriptionCount = 3;
		avi.pVertexBindingDescriptions = avb;
		avi.vertexAttributeDescriptionCount = 6;
		avi.pVertexAttributeDescriptions = ava;
		rs.depthBiasEnable = VK_TRUE;  // the remap above turned bias off and its compare may be the red's
		ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		gp.stageCount = 2;
		gp.pStages = ast;
		gp.pVertexInputState = &avi;
		gp.layout = S.atLayout;
		for ( int k = 0; k < 2; k++ ) {
			rs.cullMode = k ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
			if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &S.atPipe[k] ) != VK_SUCCESS ) {
				why = std::string( "vkCreateGraphicsPipelines (the cascades' alpha test, " ) + ( k ? "two-sided" : "culled" ) + ") failed";
				return false;
			}
		}
	}
	// lane VKSHADOW10: the swaying casters (csm_sway_view_vs, lookdev_csmdepth.vert's far wind): the casters' state plus the
	// wind weights (binding 3, location 5), vertex stage only like the solid pipelines
	{
		const VkPushConstantRange spr { VK_SHADER_STAGE_VERTEX_BIT, 0, kCsmSwayPush };
		VkShaderModuleCreateInfo svm { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
		svm.codeSize = sizeof( vkframe_csm_sway_view_vs_spv );
		svm.pCode = vkframe_csm_sway_view_vs_spv;
		VkPipelineLayoutCreateInfo sl { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		sl.pushConstantRangeCount = 1;
		sl.pPushConstantRanges = &spr;
		if ( v.vkCreateShaderModule( v.dev, &svm, nullptr, &S.swVs ) != VK_SUCCESS
			|| v.vkCreatePipelineLayout( v.dev, &sl, nullptr, &S.swLayout ) != VK_SUCCESS ) {
			why = "the cascades' sway shader module / pipeline layout failed";
			return false;
		}
		VkPipelineShaderStageCreateInfo sst = st;
		sst.module = S.swVs;
		const VkVertexInputBindingDescription svb[3] = { vb[0], vb[1], { 3, 4, VK_VERTEX_INPUT_RATE_VERTEX } };
		const VkVertexInputAttributeDescription sva[6] = { va[0], va[1], va[2], va[3], va[4], { 5, 3, VK_FORMAT_R32_SFLOAT, 0 } };
		VkPipelineVertexInputStateCreateInfo svi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
		svi.vertexBindingDescriptionCount = 3;
		svi.pVertexBindingDescriptions = svb;
		svi.vertexAttributeDescriptionCount = 6;
		svi.pVertexAttributeDescriptions = sva;
		rs.depthBiasEnable = VK_TRUE;
		ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		gp.stageCount = 1;
		gp.pStages = &sst;
		gp.pVertexInputState = &svi;
		gp.layout = S.swLayout;
		for ( int k = 0; k < 2; k++ ) {
			rs.cullMode = k ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
			if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &S.swPipe[k] ) != VK_SUCCESS ) {
				why = std::string( "vkCreateGraphicsPipelines (the cascades' sway, " ) + ( k ? "two-sided" : "culled" ) + ") failed";
				return false;
			}
		}
	}
	S.pipelines = 7;
	S.buildMs = nowMs() - t0;
	toneCacheSave();
	S.made = true;
	return true;
}

void csmSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Csm & S = csmS();
	if ( glAlive )
		for ( GLuint * s : { &S.glDoneGl, &S.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &S.glDone, &S.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	S.glDoneGl = S.vkDoneGl = 0;
	S.glDone = S.vkDone = VK_NULL_HANDLE;
	S.semCtx = nullptr;
}

bool csmSems( std::string & why )
{
	Gl & g = gl();
	Csm & S = csmS();
	if ( S.glDone && S.semCtx == g.ctx )
		return true;
	csmSemsDrop( false );  // another context's names: that context went
	if ( !exportSem( S.glDone, S.glDoneGl, why ) || !exportSem( S.vkDone, S.vkDoneGl, why ) ) {
		csmSemsDrop( true );
		return false;
	}
	S.semCtx = g.ctx;
	return true;
}

// the GPU no longer reads the buffer (the caller waited the fence)
void csmBufFree( CsmBuf & b, bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	if ( glAlive && b.gl )
		g.deleteBuffers( 1, &b.gl );
	if ( glAlive && b.obj )
		g.deleteMemoryObjects( 1, &b.obj );
	if ( b.buf )
		v.vkDestroyBuffer( v.dev, b.buf, nullptr );
	if ( b.mem )
		v.vkFreeMemory( v.dev, b.mem, nullptr );  // unmaps a mapped one
	b = CsmBuf();
}

/* a buffer of at least need bytes (grown by doubling): exported = device-local memory GL imports as a buffer of its own
 * (the pool's copy target), else host-visible and mapped (the matrices and commands). what names the owner in a failure
 * (lane VKLAMP2: the lamp cubes say their own) */
bool csmBuf( CsmBuf & b, VkDeviceSize need, bool exported, VkBufferUsageFlags usage, std::string & why,
	const char * what = "the cascades" )
{
	Vk & v = vk();
	Gl & g = gl();
	if ( exported && view().native )
		exported = false;
	if ( b.buf && b.cap >= need && ( exported ? ( b.glCtx == g.ctx && b.gl != 0 ) : ( b.ptr != nullptr ) ) )
		return true;
	csmBufFree( b, b.gl != 0 && !view().native && b.glCtx == g.ctx );
	const VkDeviceSize cap = WwCsmPool::bufCap( need );
	VkExternalMemoryBufferCreateInfo ext { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
	ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.pNext = exported ? &ext : nullptr;
	bci.size = cap;
	bci.usage = usage | ( exported ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0 );
	if ( v.vkCreateBuffer( v.dev, &bci, nullptr, &b.buf ) != VK_SUCCESS ) {
		why = std::string( "vkCreateBuffer (" ) + what + ") failed";
		return false;
	}
	VkMemoryRequirements r {};
	v.vkGetBufferMemoryRequirements( v.dev, b.buf, &r );
	VkMemoryDedicatedAllocateInfo ded { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	ded.buffer = b.buf;
	VkExportMemoryAllocateInfo exp { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	exp.pNext = &ded;
	exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.pNext = exported ? &exp : nullptr;
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, exported ? VkMemoryPropertyFlags( VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT )
		: VkMemoryPropertyFlags( VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT ) );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &b.mem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, b.buf, b.mem, 0 ) != VK_SUCCESS ) {
		why = std::string( "no memory for a buffer of " ) + what;
		return false;
	}
	b.cap = cap;
	if ( !exported ) {
		if ( v.vkMapMemory( v.dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.ptr ) != VK_SUCCESS || !b.ptr ) {
			why = std::string( "vkMapMemory (a buffer of " ) + what + ") failed";
			return false;
		}
		return true;
	}
	VkMemoryGetWin32HandleInfoKHR mi { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
	mi.memory = b.mem;
	mi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE mh = nullptr;
	if ( v.vkGetMemoryWin32HandleKHR( v.dev, &mi, &mh ) != VK_SUCCESS || !mh ) {
		why = std::string( "vkGetMemoryWin32HandleKHR (a buffer of " ) + what + ") failed";
		return false;
	}
	while ( g.getError() != 0 ) {}
	g.createMemoryObjects( 1, &b.obj );
	const GLint one = 1;
	g.memoryObjectParameteriv( b.obj, kDedicated, &one );
	g.importMemoryWin32Handle( b.obj, GLuint64( r.size ), kHandleOpaqueWin32, mh );
	const GLenum errImport = g.getError();
	CloseHandle( mh );
	g.createBuffers( 1, &b.gl );
	g.namedBufferStorageMem( b.gl, std::intptr_t( cap ), b.obj, 0 );
	const GLenum errStorage = g.getError();
	b.glCtx = g.ctx;
	if ( errImport || errStorage || !b.gl ) {
		why = std::string( "the GL import of a buffer of " ) + what + " failed (GL error at the import " + std::to_string( errImport ) + ", the storage "
			+ std::to_string( errStorage ) + ")";
		return false;
	}
	return true;
}

void csmFbsDrop()
{
	Vk & v = vk();
	Csm & S = csmS();
	for ( CsmFb & f : S.fbs ) {
		if ( f.fb )
			v.vkDestroyFramebuffer( v.dev, f.fb, nullptr );
		if ( f.view )
			v.vkDestroyImageView( v.dev, f.view, nullptr );
	}
	S.fbs.clear();
}

// the framebuffer over one layer of a shared target (kept until a shared target is made or goes: sharedGen)
int csmFb( std::uintptr_t key, int layer, std::string & why )
{
	Vk & v = vk();
	Csm & S = csmS();
	for ( std::size_t k = 0; k < S.fbs.size(); k++ )
		if ( S.fbs[k].key == key && S.fbs[k].layer == layer )
			return int( k );
	const Shared * sh = sharedFind( key );
	if ( !sh || !sh->img || sh->fmt != VK_FORMAT_D16_UNORM ) {
		why = "a cascade target is not a shared D16 array";
		return -1;
	}
	CsmFb f;
	f.key = key;
	f.layer = layer;
	f.w = sh->w;
	f.h = sh->h;
	VkImageViewCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	ci.image = sh->img;
	ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	ci.format = VK_FORMAT_D16_UNORM;
	ci.subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, std::uint32_t( layer ), 1 };
	if ( v.vkCreateImageView( v.dev, &ci, nullptr, &f.view ) != VK_SUCCESS ) {
		why = "a cascade layer's image view failed";
		return -1;
	}
	VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
	fci.renderPass = S.pass;
	fci.attachmentCount = 1;
	fci.pAttachments = &f.view;
	fci.width = std::uint32_t( f.w );
	fci.height = std::uint32_t( f.h );
	fci.layers = 1;
	if ( v.vkCreateFramebuffer( v.dev, &fci, nullptr, &f.fb ) != VK_SUCCESS ) {
		v.vkDestroyImageView( v.dev, f.view, nullptr );
		why = "a cascade layer's framebuffer failed";
		return -1;
	}
	S.fbs.push_back( f );
	return int( S.fbs.size() ) - 1;
}

// the worker: every layer's draws in one render pass each (depth-only LEQUAL: the order does not matter), GL's signal
// waited, signalled back, with the fence
// gates only (shadowview): 1 = the key alone (the generation not compared), 2 = grow without copying the kept meshes again
int csmPoolRed()
{
	const char * e = std::getenv( "WW_VKCSM_POOL_RED" );
	return e ? std::atoi( e ) : 0;
}

/* lane VKSHADOW4: the meshes the run's mesh draws use into the pool (the last run is done: fenceDone), vklamp.inc lampPool's
 * law. A kept mesh (key, sizes and gen equal) is served where it sits; a miss is appended; when the misses do not fit, the
 * pool repacks: emptied, grown to twice the run's meshes when they need it, and every mesh of the run copied again */
bool csmPool( const WwVkPresent::CsmRun & t, int red, std::string & why )
{
	Csm & S = csmS();
	std::vector<char> used( t.nMeshes, 0 );
	bool any = false;
	for ( const WwVkPresent::CsmDraw & D : t.d )
		for ( std::uint32_t k = D.mesh ? D.first : 0; D.mesh && k < D.first + D.n; k++ ) {
			used[t.mdraws[4 * std::size_t( k )]] = 1;
			any = true;
		}
	if ( !any )
		return true;
	auto kept = [&]( const WwVkPresent::CsmMesh & m, bool count ) {
		const auto it = S.pool.find( m.key );
		if ( it == S.pool.end() || it->second.verts != m.verts || it->second.indices != m.indices )
			return false;
		if ( it->second.gen == m.gen )
			return true;
		if ( count )
			( red == 1 ? S.st.redSkips : S.st.regen )++;
		return red == 1;
	};
	std::uint64_t liveV = 0, liveI = 0, missV = 0, missI = 0;
	// lane VKSHADOW10: the wind weight (a vec4 colour's alpha) of each vertex into mwind at the mesh's base vertex
	auto putWind = [&S]( std::int32_t baseVertex, const WwVkPresent::CsmMesh & me ) {
		float * o = static_cast<float *>( S.mwind.ptr ) + std::size_t( baseVertex );
		for ( std::uint32_t i = 0; i < me.verts; i++ )
			o[i] = me.wind[4 * std::size_t( i ) + 3];
	};
	for ( std::size_t m = 0; m < t.nMeshes; m++ ) {
		if ( !used[m] )
			continue;
		const WwVkPresent::CsmMesh & me = t.meshes[m];
		liveV += me.verts;
		liveI += me.indices;
		if ( !kept( me, true ) ) {
			missV += me.verts;
			missI += me.indices;
		}
	}
	// lane CRASH1116: the vertices must fit the uvs and the wind too (11-16 flight: positions held 2796202, uvs 2097152)
	if ( !S.mpos.buf || !S.midx.buf || !S.muv.buf || !S.mwind.buf
		|| S.posUsed + missV > WwCsmPool::vertCap( S.mpos.cap, S.muv.cap, S.mwind.cap ) || S.idxUsed + missI > S.midx.cap / 4 ) {
		S.st.repacks++;
		if ( red != 2 ) {
			S.pool.clear();
			S.posUsed = S.idxUsed = 0;
		}
		const std::uint64_t needV = 2 * ( red == 2 ? S.posUsed + missV : liveV ), needI = 2 * ( red == 2 ? S.idxUsed + missI : liveI );
		if ( !csmBuf( S.mpos, VkDeviceSize( needV ) * 12, false, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, why, "the cascades' mesh positions" )
			|| !csmBuf( S.midx, VkDeviceSize( needI ) * 4, false, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, why, "the cascades' mesh indices" )
			|| !csmBuf( S.muv, VkDeviceSize( needV ) * 8, false, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, why, "the cascades' mesh uvs" )
			|| !csmBuf( S.mwind, VkDeviceSize( needV ) * 4, false, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, why, "the cascades' mesh wind" ) ) {
			S.pool.clear();
			S.posUsed = S.idxUsed = 0;
			return false;
		}
	}
	for ( std::size_t m = 0; m < t.nMeshes; m++ ) {
		if ( !used[m] )
			continue;
		const WwVkPresent::CsmMesh & me = t.meshes[m];
		if ( kept( me, false ) ) {
			S.st.hits++;
			CsmPlace & kp = S.pool[me.key];  // lane VKSHADOW8: a kept mesh an alpha-tested draw now wants the uvs of
			if ( me.uv && !kp.uv ) {
				std::memcpy( static_cast<char *>( S.muv.ptr ) + std::size_t( kp.baseVertex ) * 8, me.uv, std::size_t( me.verts ) * 8 );
				kp.uv = true;
			}
			if ( me.wind && !kp.wind ) {  // lane VKSHADOW10: a kept mesh a sway draw now wants the wind weights of
				putWind( kp.baseVertex, me );
				kp.wind = true;
			}
			continue;
		}
		CsmPlace p;
		p.gen = me.gen;
		p.verts = me.verts;
		p.indices = me.indices;
		p.baseVertex = std::int32_t( S.posUsed );
		p.firstIndex = std::uint32_t( S.idxUsed );
		std::memcpy( static_cast<char *>( S.mpos.ptr ) + std::size_t( S.posUsed ) * 12, me.pos, std::size_t( me.verts ) * 12 );
		std::uint32_t * dstIdx = static_cast<std::uint32_t *>( S.midx.ptr ) + std::size_t( S.idxUsed );
		if ( me.idx32 ) {
			std::memcpy( dstIdx, me.idx32, std::size_t( me.indices ) * 4 );
		} else {
			for ( std::uint32_t ii = 0; ii < me.indices; ii++ )
				dstIdx[ii] = std::uint32_t( me.idx[ii] );
		}
		S.posUsed += me.verts;
		S.idxUsed += me.indices;
		p.uv = me.uv != nullptr;  // lane VKSHADOW8: the uvs at the same base vertex
		if ( p.uv )
			std::memcpy( static_cast<char *>( S.muv.ptr ) + std::size_t( p.baseVertex ) * 8, me.uv, std::size_t( me.verts ) * 8 );
		p.wind = me.wind != nullptr;  // lane VKSHADOW10: the colours' alpha at the same base vertex
		if ( p.wind )
			putWind( p.baseVertex, me );
		S.pool[me.key] = p;
		S.st.copies++;
		S.st.copyKb += double( std::size_t( me.verts ) * 12 + std::size_t( me.indices ) * 2 ) / 1024.0;
	}
	return true;
}

bool csmWork( std::string & why )
{
	Vk & v = vk();
	Csm & S = csmS();
	v.vkResetFences( v.dev, 1, &S.fence );
	v.vkResetCommandBuffer( S.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( S.cmd, &bi );
	if ( S.clearDepthImg != VK_NULL_HANDLE && S.clearDepthLayers > 0 && v.vkCmdClearDepthStencilImage ) {
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( S.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		const VkClearDepthStencilValue clr { 1.0f, 0u };
		const VkImageSubresourceRange rng { VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, std::uint32_t( S.clearDepthLayers ) };
		v.vkCmdClearDepthStencilImage( S.cmd, S.clearDepthImg, VK_IMAGE_LAYOUT_GENERAL, &clr, 1u, &rng );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		v.vkCmdPipelineBarrier( S.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
	}
	const VkBuffer vbs[2] = { S.pos.buf, S.mats.buf }, mvbs[4] = { S.mpos.buf, S.mats.buf, S.muv.buf, S.mwind.buf };  // VKSHADOW8: 2 = uvs, VKSHADOW10: 3 = wind
	const VkDeviceSize vbo[4] = { 0, 0, 0, 0 };
	for ( std::size_t f = 0; f < S.fbs.size(); f++ ) {
		const CsmFb & F = S.fbs[f];
		bool any = false;
		for ( int df : S.dFb )
			any = any || df == int( f );
		if ( !any )
			continue;
		VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
		rbi.renderPass = S.pass;
		rbi.framebuffer = F.fb;
		rbi.renderArea = { { 0, 0 }, { std::uint32_t( F.w ), std::uint32_t( F.h ) } };
		v.vkCmdBeginRenderPass( S.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
		VkDescriptorSet boundSet = VK_NULL_HANDLE;  // lane VKSHADOW8: the alpha-tested draws' map set bound
		int bound = -1, form = -1;  // form: 0 the queue's pool, 1 the mesh pool (lane VKSHADOW4), the same pipelines
		for ( std::size_t k = 0; k < S.d.size(); k++ ) {
			if ( S.dFb[k] != int( f ) )
				continue;
			const WwVkPresent::CsmDraw & D = S.d[k];
			if ( D.remap ) {  // lane VKSHADOW6: the Scroll remap (its own pipeline and layout; the casters push their block per draw)
				if ( bound != 2 ) {
					v.vkCmdBindPipeline( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.rmPipe );
					v.vkCmdBindDescriptorSets( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.rmLayout, 0, 1, &S.rmSet, 0, nullptr );
				}
				bound = 2;
				const VkViewport vp { 0.0f, 0.0f, float( D.vw ), float( D.vh ), 0.0f, 1.0f };
				const VkRect2D sc { { 0, 0 }, { std::uint32_t( F.w ), std::uint32_t( F.h ) } };
				v.vkCmdSetViewport( S.cmd, 0, 1, &vp );
				v.vkCmdSetScissor( S.cmd, 0, 1, &sc );
				v.vkCmdSetDepthBias( S.cmd, 0.0f, 0.0f, 0.0f );
				std::uint32_t pc[7] = { std::uint32_t( D.src ), std::uint32_t( D.srcX ), std::uint32_t( D.srcY ), std::uint32_t( D.srcW ),
					std::uint32_t( D.srcH ), 0, 0 };
				std::memcpy( &pc[5], &D.zScale, 4 );
				std::memcpy( &pc[6], &D.zBias, 4 );
				v.vkCmdPushConstants( S.cmd, S.rmLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, kCsmRemapPush, pc );
				v.vkCmdDraw( S.cmd, 3, 1, 0, 0 );
				continue;
			}
			// lane VKSHADOW8: an alpha-tested draw (its map's set) takes pipelines 3 / 4 (2 is the remap)
			const VkDescriptorSet set = S.dSet[k];
			const int p = ( D.cull ? 0 : 1 ) + ( set ? 3 : D.sway ? 5 : 0 );  // lane VKSHADOW10: a sway draw takes 5 / 6
			if ( p != bound )
				v.vkCmdBindPipeline( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, set ? S.atPipe[p - 3] : D.sway ? S.swPipe[p - 5] : S.pipe[p] );
			if ( set && ( set != boundSet || p != bound ) )
				v.vkCmdBindDescriptorSets( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.atLayout, 0, 1, &set, 0, nullptr );
			boundSet = set;
			bound = p;
			if ( int( D.mesh ) != form ) {
				form = int( D.mesh );
				v.vkCmdBindVertexBuffers( S.cmd, 0, D.mesh ? 4 : 2, D.mesh ? mvbs : vbs, vbo );
				v.vkCmdBindIndexBuffer( S.cmd, D.mesh ? S.midx.buf : S.idx.buf, 0,
					D.mesh ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16 );
			}
			const VkViewport vp { 0.0f, 0.0f, float( D.vw ), float( D.vh ), 0.0f, 1.0f };
			VkRect2D sc { { 0, 0 }, { std::uint32_t( F.w ), std::uint32_t( F.h ) } };
			if ( D.sc[2] > D.sc[0] ) {
				const int x0 = std::clamp( D.sc[0], 0, F.w ), y0 = std::clamp( D.sc[1], 0, F.h );
				const int x1 = std::clamp( D.sc[2], 0, F.w ), y1 = std::clamp( D.sc[3], 0, F.h );
				sc = { { x0, y0 }, { std::uint32_t( std::max( x1 - x0, 0 ) ), std::uint32_t( std::max( y1 - y0, 0 ) ) } };
			}
			v.vkCmdSetViewport( S.cmd, 0, 1, &vp );
			v.vkCmdSetScissor( S.cmd, 0, 1, &sc );
			v.vkCmdSetDepthBias( S.cmd, D.unit, D.clamp, D.slope );  // glPolygonOffset( slope, unit ): the same D16 law
			if ( D.sway ) {  // lane VKSHADOW10: clip, viewMatrix's columns with the block centre in .w, block w / amp / time
				float sp[32] = {};
				std::memcpy( sp, D.clip, 64 );
				for ( int c = 0; c < 3; c++ ) {
					for ( int r = 0; r < 3; r++ )
						sp[16 + 4 * c + r] = D.swayView[3 * c + r];
					sp[16 + 4 * c + 3] = D.swayBlock[c];
				}
				sp[28] = D.swayBlock[3];
				sp[29] = D.swayAmp;
				sp[30] = D.swayTime;
				v.vkCmdPushConstants( S.cmd, S.swLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, kCsmSwayPush, sp );
			} else {
				v.vkCmdPushConstants( S.cmd, set ? S.atLayout : S.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, D.clip );
			}
			if ( set ) {
				const float ap[6] = { D.uvScale[0], D.uvScale[1], D.uvOffset[0], D.uvOffset[1], D.atAlpha, D.atRef };
				v.vkCmdPushConstants( S.cmd, S.atLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 64, kCsmAtPush, ap );
			}
			if ( D.mesh ) {
				for ( std::uint32_t k = D.first; k < D.first + D.n; k++ ) {
					const std::uint32_t * c = &S.mcmd[5 * std::size_t( k )];
					v.vkCmdDrawIndexed( S.cmd, c[0], c[1], c[2], std::int32_t( c[3] ), c[4] );
				}
			} else if ( v.multiDrawIndirect ) {
				for ( std::uint32_t at = 0; at < D.n; at += 65535u )
					v.vkCmdDrawIndexedIndirect( S.cmd, S.cmds.buf, VkDeviceSize( D.first + at ) * kCsmCmdBytes,
						std::min( D.n - at, 65535u ), kCsmCmdBytes );
			} else {
				for ( std::uint32_t at = 0; at < D.n; at++ )
					v.vkCmdDrawIndexedIndirect( S.cmd, S.cmds.buf, VkDeviceSize( D.first + at ) * kCsmCmdBytes, 1, kCsmCmdBytes );
			}
		}
		v.vkCmdEndRenderPass( S.cmd );
	}
	if ( S.clearDepthImg != VK_NULL_HANDLE ) {
		VkMemoryBarrier fin { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		fin.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		fin.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
		v.vkCmdPipelineBarrier( S.cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &fin, 0, nullptr, 0, nullptr );
	}
	if ( v.vkEndCommandBuffer( S.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the cascades) failed";
		return false;
	}
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &S.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &S.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &S.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, S.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the cascades) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

// shutdown: the crossing's semaphores and the buffers (GL's names), the framebuffers; the pipelines stay with the device
void csmDrop()
{
	Csm & S = csmS();
	if ( !S.glDone && !S.pending && S.fbs.empty() && !S.pos.buf && !S.mats.buf && !S.mpos.buf )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	S.pending = false;
	csmFbsDrop();
	S.fbGen = 0;
	for ( CsmBuf * b : { &S.pos, &S.idx, &S.mats, &S.cmds, &S.mpos, &S.midx, &S.muv, &S.mwind } )
		csmBufFree( *b, gl().ok && b->glCtx == gl().ctx );
	S.pool.clear();
	S.posUsed = S.idxUsed = 0;
	csmSemsDrop( gl().ok && S.semCtx == gl().ctx );
}
bool csmAtTex( unsigned name, VkImageView & view, VkSampler & smp, std::string & why );  // lane VKSHADOW8 (after vkflare.inc)
bool csmAtTexCheck( unsigned name, std::string & why );  // lane VKSHADOW9 (after vkflare.inc)
}  // namespace

namespace WwVkPresent
{
std::string csmRefusal()
{
	Vk & v = vk();
	Gl & g = gl();
	const bool native = view().native;
	if ( csmS().broken )
		return csmS().brokenWhy;
	if ( !v.ok || ( !native && !g.ok ) )
		return "the present device or GL's entry points are not ready";
	if ( !native && ( !g.createBuffers || !g.deleteBuffers || !g.namedBufferStorageMem || !g.copyNamedBufferSubData ) )
		return "no glNamedBufferStorageMemEXT / glCopyNamedBufferSubData (the pool's copy)";
	if ( !native && !g.texStorageMem3D )
		return "no glTexStorageMem3DEXT (the shared D16 arrays)";
	if ( !v.firstInstance )
		return "no drawIndirectFirstInstance (the casters' matrices by baseInstance)";
	return std::string();
}

bool csmRun( const CsmRun & t, std::string & why )
{
	Csm & S = csmS();
	Gl & g = gl();
	Vk & v = vk();
	const bool native = view().native;
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.st.fails++;
		S.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		S.broken = true;
		S.brokenWhy = "the cascades on Vulkan broke: " + w;
		return refuse( S.brokenWhy );
	};
	if ( S.broken )
		return refuse( S.brokenWhy );
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) )
		return refuse( "the present device or GL's entry points are not ready in this context" );
	if ( const std::string no = csmRefusal(); !no.empty() )
		return refuse( no );
	if ( t.d.empty() )
		return true;  // nothing queued this pass
	// lane VKSHADOW4: each form is checked when a draw uses it (a run may be mesh draws only, or queue draws only)
	bool queue = false, meshes = false, remaps = false;
	int nRemap = 0;
	for ( const CsmDraw & D : t.d ) {
		( D.remap ? remaps : D.mesh ? meshes : queue ) = true;
		nRemap += D.remap ? 1 : 0;
	}
	if ( ( queue || meshes ) && ( !t.mats || !t.nMats ) )
		return refuse( "no matrices" );
	// lane VKSHADOW6: the remaps' source, a shared D16 array of at least the targets' layers, and their source layers
	const Shared * scr = remaps ? sharedFind( t.scratchKey ) : nullptr;
	if ( remaps && ( ( !native && !t.scratch ) || !t.scratchKey || !sharedTargetIs( t.scratchKey, t.scratch ) || !scr || !scr->view
					   || scr->fmt != VK_FORMAT_D16_UNORM || scr->type != 2 || scr->d < t.layers ) )
		return refuse( "the remaps' scratch is not a shared D16 array" );
	for ( const CsmDraw & D : t.d )
		if ( D.remap && ( D.src < 0 || D.src >= scr->d || D.srcW < 0 || D.srcH < 0 ) )
			return refuse( "a remap's source layer or old window is out of range" );
	if ( queue && ( ( native ? ( !t.posData || !t.idxData ) : ( !t.pos || !t.idx ) ) || !t.posBytes || !t.idxBytes || !t.cmds || !t.nCmds ) )
		return refuse( "no pool or commands" );
	if ( meshes && ( !t.meshes || !t.nMeshes || !t.mdraws || !t.nMDraws ) )
		return refuse( "no meshes or mesh draws" );
	for ( std::size_t k = 0; meshes && k < t.nMDraws; k++ ) {
		const std::uint32_t * m = &t.mdraws[4 * k];
		if ( m[0] >= t.nMeshes || m[1] >= t.nMats || !t.meshes[m[0]].pos || ( !t.meshes[m[0]].idx && !t.meshes[m[0]].idx32 )
			|| std::uint64_t( m[2] ) + m[3] > t.meshes[m[0]].indices )
			return refuse( "a mesh draw's mesh, matrix or indices are out of range" );
	}
	for ( const CsmDraw & D : t.d ) {
		if ( D.target < 0 || D.target > 1 || ( !native && !t.tex[D.target] ) || !t.key[D.target] || D.layer < 0 || D.layer >= t.layers )
			return refuse( "a draw names no shared target layer" );
		if ( std::size_t( D.first ) + D.n > ( D.mesh ? t.nMDraws : t.nCmds ) || D.vw < 1 || D.vh < 1 )
			return refuse( "a draw's commands or viewport are out of range" );
		if ( D.clamp != 0.0f && !v.depthBiasClamp )
			return refuse( "no depthBiasClamp (glPolygonOffsetClamp's twin)" );
	}
	for ( int k = 0; k < 2; k++ )
		if ( ( native ? t.key[k] != 0 : t.tex[k] != 0 ) && !sharedTargetIs( t.key[k], t.tex[k] ) )
			return refuse( "a cascade target is not the shared one" );
	// lane VKSHADOW8: an alpha-tested draw is a mesh draw, and every mesh it draws carries its uvs
	bool alphas = false;
	for ( const CsmDraw & D : t.d ) {
		if ( !D.atTex && !D.atDirectTex && !D.atFarTwinKey )
			continue;
		alphas = true;
		if ( !D.mesh || D.remap )
			return refuse( "an alpha-tested draw that is not a mesh draw" );
		for ( std::uint32_t k = D.first; k < D.first + D.n; k++ )
			if ( !t.meshes[t.mdraws[4 * std::size_t( k )]].uv )
				return refuse( "alpha uv: an alpha-tested draw's mesh has no uvs" );
	}
	// lane VKSHADOW10: a sway draw is a plain mesh draw (not alpha-tested), and every mesh it draws carries its wind weights
	int nSway = 0;
	for ( const CsmDraw & D : t.d ) {
		if ( !D.sway )
			continue;
		nSway++;
		if ( !D.mesh || D.remap || D.atTex || D.atDirectTex || D.atFarTwinKey )
			return refuse( "a sway draw that is not a plain mesh draw" );
		for ( std::uint32_t k = D.first; k < D.first + D.n; k++ )
			if ( !t.meshes[t.mdraws[4 * std::size_t( k )]].wind )
				return refuse( "sway wind: a sway draw's mesh has no wind weights" );
	}
	// the last run is done before its command buffer, buffers and framebuffers are touched again
	if ( std::string fw; !fenceDone( S.fence, S.pending, "csm", fw ) )
		return refuse( fw );
	S.pending = false;
	std::string w;
	if ( !csmStatic( w ) || ( !native && !csmSems( w ) ) )
		return breakOff( w );
	if ( S.fbGen != sharedGen() ) {
		csmFbsDrop();
		S.fbGen = sharedGen();
	}
	S.d = t.d;
	S.clearDepthImg = VK_NULL_HANDLE;
	S.clearDepthLayers = 0;
	if ( native && t.clearDepth && t.key[0] ) {
		if ( const Shared * sh0 = sharedFind( t.key[0] ); sh0 && sh0->img ) {
			S.clearDepthImg = sh0->img;
			S.clearDepthLayers = std::max( t.layers, 1 );
		}
	}
	S.dFb.assign( t.d.size(), -1 );
	for ( std::size_t k = 0; k < t.d.size(); k++ ) {
		S.dFb[k] = csmFb( t.key[t.d[k].target], t.d[k].layer, w );
		if ( S.dFb[k] < 0 )
			return breakOff( w );
	}
	// lane VKSHADOW8 / Wave 150D.1: alpha-tested maps (native directTexUpload handles or GL BC twins)
	S.dSet.assign( t.d.size(), VK_NULL_HANDLE );
	int nAlpha = 0, nAlphaTex = 0, nQAlpha = 0;
	if ( alphas ) {
		if ( !native && !objTexFlush( w ) )
			return refuse( "the alpha maps' twins: " + w );
		std::map<std::uint64_t, VkDescriptorSet> sets;
		for ( std::size_t k = 0; k < t.d.size(); k++ ) {
			const std::uint64_t keyId = t.d[k].atFarTwinKey ? ( std::uint64_t( t.d[k].atFarTwinKey ) | ( 1ull << 62 ) )
				: t.d[k].atDirectTex ? ( t.d[k].atDirectTex | ( 1ull << 63 ) ) : std::uint64_t( t.d[k].atTex );
			if ( !keyId )
				continue;
			auto it = sets.find( keyId );
			if ( it == sets.end() ) {
				if ( sets.size() >= kCsmAtSets )
					return refuse( "more than " + std::to_string( kCsmAtSets ) + " alpha maps in one run" );
				VkImageView iv = VK_NULL_HANDLE;
				VkSampler sm = VK_NULL_HANDLE;
				if ( t.d[k].atFarTwinKey ) {
					const Shared * fsh = farTwinFind( t.d[k].atFarTwinKey );
					iv = fsh ? fsh->view : VK_NULL_HANDLE;
					sm = directTexSamplerOf( 3 );
					if ( !iv || !sm )
						return refuse( "native far-twin alpha caster map missing" );
				} else if ( t.d[k].atDirectTex ) {
					iv = directTexViewOf( t.d[k].atDirectTex );
					sm = directTexSamplerOf( 3 );
					if ( !iv || !sm )
						return refuse( "native alpha caster map missing" );
				} else if ( !csmAtTex( t.d[k].atTex, iv, sm, w ) ) {
					return refuse( w );
				}
				const VkDescriptorSet set = S.atSets[sets.size()];
				const VkDescriptorImageInfo ii[2] = { { VK_NULL_HANDLE, iv, VK_IMAGE_LAYOUT_GENERAL },
					{ sm, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED } };
				VkWriteDescriptorSet wr[2] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET } };
				for ( int b = 0; b < 2; b++ ) {
					wr[b].dstSet = set;
					wr[b].dstBinding = std::uint32_t( b );
					wr[b].descriptorCount = 1;
					wr[b].descriptorType = b ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					wr[b].pImageInfo = &ii[b];
				}
				v.vkUpdateDescriptorSets( v.dev, 2, wr, 0, nullptr );
				it = sets.emplace( keyId, set ).first;
			}
			S.dSet[k] = it->second;
			nAlpha++;
			nQAlpha += t.d[k].queued ? 1 : 0;
		}
		nAlphaTex = int( sets.size() );
	}
	// lane VKSHADOW6: the remap's set names the scratch's view (the last run is done: fenceDone above)
	if ( remaps && ( scr->view != S.rmView || S.rmGen != sharedGen() ) ) {
		const VkDescriptorImageInfo ii { VK_NULL_HANDLE, scr->view, VK_IMAGE_LAYOUT_GENERAL };
		VkWriteDescriptorSet wr { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
		wr.dstSet = S.rmSet;
		wr.dstBinding = 0;
		wr.descriptorCount = 1;
		wr.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		wr.pImageInfo = &ii;
		v.vkUpdateDescriptorSets( v.dev, 1, &wr, 0, nullptr );
		S.rmView = scr->view;
		S.rmGen = sharedGen();
	}
	// lane VKSHADOW5: queue draws after a mesh draw in one render pass (csmWork rebinds the queue's buffers for them)
	int requeues = 0;
	{
		std::vector<int> formAt;
		for ( std::size_t k = 0; k < t.d.size(); k++ ) {
			if ( t.d[k].remap )
				continue;  // lane VKSHADOW6: a remap binds no vertex buffers
			const std::size_t fb = std::size_t( S.dFb[k] );
			if ( formAt.size() <= fb )
				formAt.resize( fb + 1, -1 );
			requeues += formAt[fb] == 1 && !t.d[k].mesh ? 1 : 0;
			formAt[fb] = int( t.d[k].mesh );
		}
	}
	if ( ( queue
			 && ( !csmBuf( S.pos, VkDeviceSize( t.posBytes ), true, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, w )
				 || !csmBuf( S.idx, VkDeviceSize( t.idxBytes ), true, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, w )
				 || !csmBuf( S.cmds, VkDeviceSize( t.nCmds ) * kCsmCmdBytes, false, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, w ) ) )
		|| !csmBuf( S.mats, VkDeviceSize( std::max<std::size_t>( t.nMats, 1 ) ) * 64, false, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, w ) )
		return breakOff( w );
	if ( meshes && !csmPool( t, csmPoolRed(), w ) )
		return breakOff( w );
	if ( t.nMats )
		std::memcpy( S.mats.ptr, t.mats, t.nMats * 64 );
	if ( queue )
		std::memcpy( S.cmds.ptr, t.cmds, t.nCmds * kCsmCmdBytes );
	// lane VKSHADOW4: the mesh draws resolved against the pool (the worker reads S.mcmd)
	S.mcmd.assign( meshes ? 5 * t.nMDraws : 0, 0 );
	int mdrawn = 0;
	for ( std::size_t k = 0; meshes && k < t.nMDraws; k++ ) {
		const std::uint32_t * m = &t.mdraws[4 * k];
		const CsmPlace & p = S.pool[t.meshes[m[0]].key];
		std::uint32_t * c = &S.mcmd[5 * k];
		c[0] = m[3];
		c[1] = 1;
		c[2] = p.firstIndex + m[2];
		c[3] = std::uint32_t( p.baseVertex );
		c[4] = m[1];
	}
	for ( const CsmDraw & D : t.d )
		mdrawn += D.mesh ? int( D.n ) : 0;
	// the pool into its twins (native: host-visible memcpy; GL: copyNamedBufferSubData), then worker submit
	if ( queue ) {
		if ( native ) {
			std::memcpy( S.pos.ptr, t.posData, t.posBytes );
			std::memcpy( S.idx.ptr, t.idxData, t.idxBytes );
		} else {
			g.copyNamedBufferSubData( GLuint( t.pos ), S.pos.gl, 0, 0, std::intptr_t( t.posBytes ) );
			g.copyNamedBufferSubData( GLuint( t.idx ), S.idx.gl, 0, 0, std::intptr_t( t.idxBytes ) );
		}
	}
	GLuint bufs[2] = { S.pos.gl, S.idx.gl };
	const GLuint nb = ( !native && queue ) ? 2 : 0;  // a mesh-only run shares no buffer with GL
	GLuint tex[3] = {};
	GLenum lay[3] = { kLayoutGeneral, kLayoutGeneral, kLayoutGeneral };
	GLuint nt = 0;
	if ( !native ) {
		for ( int k = 0; k < 2; k++ )
			if ( t.tex[k] )
				tex[nt++] = GLuint( t.tex[k] );
		if ( remaps )
			tex[nt++] = GLuint( t.scratch );  // lane VKSHADOW6: GL's blits into the scratch before, its next blits after
		g.signalSemaphore( S.glDoneGl, nb, bufs, nt, tex, lay );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.fn = csmWork;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( !ok )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws the queues this pass
	if ( !native )
		g.waitSemaphore( S.vkDoneGl, nb, bufs, nt, tex, lay );
	S.pending = true;
	const double ms = nowMs() - t0;
	S.st.runs++;
	S.st.draws += int( t.d.size() );
	S.st.cmds += queue ? int( t.nCmds ) : 0;
	S.st.mdraws += mdrawn;
	S.st.requeues += requeues;
	S.st.remaps += nRemap;
	S.st.remapRed += S.rmRed ? nRemap : 0;
	S.st.alphaDraws += nAlpha;
	S.st.alphaTex += nAlphaTex;
	S.st.swayDraws += nSway;
	S.st.qAlphaDraws += nQAlpha;
	S.st.cpuMs += ms;
	S.st.maxMs = std::max( S.st.maxMs, ms );
	return true;
}

bool csmAtTexOk( unsigned name, std::string & why )
{
	return csmAtTexCheck( name, why );
}

void csmOnGl( const char * why )
{
	WwVkPresent::glGuard( "csm", 1 );  // lane VKFLIGHT4: the view GL guard
	Csm & S = csmS();
	S.st.gl++;
	S.st.glWhy = why ? why : "";
}

CsmStat takeCsmStat()
{
	Csm & S = csmS();
	CsmStat s = S.st;
	s.pipelines = S.pipelines;
	s.buildMs = S.buildMs;
	if ( S.broken && s.failWhy.empty() )
		s.failWhy = S.brokenWhy;
	S.st = CsmStat();
	return s;
}
}  // namespace WwVkPresent

// ---- lane VKOBJ1 (plan row G4, slice 1): the objects' opaque depth prepass into the shared multisample depth target
namespace
{
struct ObjPipes
{
	VkFormat fmt = VK_FORMAT_UNDEFINED;
	int samples = 0;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipeline pipe[3][2] = {};  // [red][0 culled, 1 two-sided]; red 0 = GL's state, 1 depth test off, 2 GL's winding unmapped
};
struct Obj
{
	bool broken = false;
	std::string brokenWhy;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE;
	std::vector<ObjPipes> sets;
	VkSemaphore glDone = VK_NULL_HANDLE, vkDone = VK_NULL_HANDLE;
	GLuint glDoneGl = 0, vkDoneGl = 0;
	void * semCtx = nullptr;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;
	CsmBuf pos, idx, mats, cmds;
	// the framebuffer over the shared target (remade when a shared target is made or goes: sharedGen)
	std::uintptr_t fbKey = 0;
	std::uint64_t fbGen = 0;
	VkFramebuffer fb = VK_NULL_HANDLE;
	// this run
	const ObjPipes * set = nullptr;
	int w = 0, h = 0, red = 0;
	std::uint32_t split = 0, n = 0;
	float clip[16] = {};
	float unit = 0.0f, slope = 0.0f;
	int pipelines = 0;
	double buildMs = 0.0;
	WwVkPresent::ObjStat st;
};

Obj & objS()
{
	static Obj s;
	return s;
}

// the layout (one 64-byte vertex push block), the module, the command buffer and its fence (once)
bool objStatic( std::string & why )
{
	Vk & v = vk();
	Obj & S = objS();
	if ( S.layout )
		return true;
	VkPushConstantRange pr { VK_SHADER_STAGE_VERTEX_BIT, 0, 64 };
	VkPipelineLayoutCreateInfo plci { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
	plci.pushConstantRangeCount = 1;
	plci.pPushConstantRanges = &pr;
	VkShaderModuleCreateInfo mci { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
	mci.codeSize = sizeof( vkframe_obj_depth_vs_spv );
	mci.pCode = vkframe_obj_depth_vs_spv;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	if ( v.vkCreateShaderModule( v.dev, &mci, nullptr, &S.vs ) != VK_SUCCESS || v.vkCreateFence( v.dev, &fi, nullptr, &S.fence ) != VK_SUCCESS
		|| v.vkAllocateCommandBuffers( v.dev, &cai, &S.cmd ) != VK_SUCCESS
		|| v.vkCreatePipelineLayout( v.dev, &plci, nullptr, &S.layout ) != VK_SUCCESS ) {
		why = "the objects' prepass layout / module / fence / command buffer failed";
		return false;
	}
	return true;
}

/* the render pass (one depth attachment at the frame's samples, LOAD / STORE, GENERAL: GL cleared it) and the pipeline
 * of red r and cull state c for this format and sample count, made when first asked */
VkPipeline objPipe( VkFormat fmt, int samples, int r, int c, VkRenderPass & pass, std::string & why )
{
	Vk & v = vk();
	Obj & S = objS();
	ObjPipes * P = nullptr;
	for ( ObjPipes & p : S.sets )
		if ( p.fmt == fmt && p.samples == samples )
			P = &p;
	const double t0 = nowMs();
	if ( !P ) {
		ObjPipes np;
		np.fmt = fmt;
		np.samples = samples;
		VkAttachmentDescription at {};
		at.format = fmt;
		at.samples = VkSampleCountFlagBits( samples );
		at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		const VkAttachmentReference dr { 0, VK_IMAGE_LAYOUT_GENERAL };
		VkSubpassDescription sp {};
		sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sp.pDepthStencilAttachment = &dr;
		VkRenderPassCreateInfo rci { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
		rci.attachmentCount = 1;
		rci.pAttachments = &at;
		rci.subpassCount = 1;
		rci.pSubpasses = &sp;
		if ( v.vkCreateRenderPass( v.dev, &rci, nullptr, &np.pass ) != VK_SUCCESS ) {
			why = "vkCreateRenderPass (the objects' prepass) failed";
			return VK_NULL_HANDLE;
		}
		S.sets.push_back( np );
		P = &S.sets.back();
	}
	pass = P->pass;
	if ( P->pipe[r][c] )
		return P->pipe[r][c];
	VkPipelineShaderStageCreateInfo st { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
	st.stage = VK_SHADER_STAGE_VERTEX_BIT;
	st.module = S.vs;
	st.pName = "main";
	// binding 0: the pool's vec3 positions; binding 1: one model-view matrix per occluder (baseInstance), GL columns at 1-4
	const VkVertexInputBindingDescription vb[2] = { { 0, 12, VK_VERTEX_INPUT_RATE_VERTEX }, { 1, 64, VK_VERTEX_INPUT_RATE_INSTANCE } };
	const VkVertexInputAttributeDescription va[5] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
		{ 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
		{ 3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32 }, { 4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48 } };
	VkPipelineVertexInputStateCreateInfo vi { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
	vi.vertexBindingDescriptionCount = 2;
	vi.pVertexBindingDescriptions = vb;
	vi.vertexAttributeDescriptionCount = 5;
	vi.pVertexAttributeDescriptions = va;
	VkPipelineInputAssemblyStateCreateInfo ia { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	// GL's clip z in [-w, w] as GL maps it (a perspective w: halving in the shader would round differently)
	VkPipelineViewportDepthClipControlCreateInfoEXT cc { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT };
	cc.negativeOneToOne = VK_TRUE;
	VkPipelineViewportStateCreateInfo vps { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
	vps.pNext = &cc;
	vps.viewportCount = vps.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	// no y flip: GL's window rows from the bottom are the image's rows from the top, so GL's CCW front is Vulkan's CW
	rs.frontFace = r == 2 ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
	rs.cullMode = c ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
	rs.depthBiasEnable = VK_TRUE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
	ms.rasterizationSamples = VkSampleCountFlagBits( samples );
	VkPipelineDepthStencilStateCreateInfo ds { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
	ds.depthTestEnable = VK_TRUE;
	ds.depthWriteEnable = VK_TRUE;
	ds.depthCompareOp = r == 1 ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_LESS_OR_EQUAL;
	VkPipelineColorBlendStateCreateInfo cbs { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
	const VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS };
	VkPipelineDynamicStateCreateInfo dy { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
	dy.dynamicStateCount = 3;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo gp { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
	gp.stageCount = 1;
	gp.pStages = &st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vps;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pDepthStencilState = &ds;
	gp.pColorBlendState = &cbs;
	gp.pDynamicState = &dy;
	gp.layout = S.layout;
	gp.renderPass = P->pass;
	if ( v.vkCreateGraphicsPipelines( v.dev, tone().cache, 1, &gp, nullptr, &P->pipe[r][c] ) != VK_SUCCESS ) {
		why = std::string( "vkCreateGraphicsPipelines (the objects' prepass, " ) + ( c ? "two-sided" : "culled" ) + ") failed";
		return VK_NULL_HANDLE;
	}
	S.pipelines++;
	S.buildMs += nowMs() - t0;
	toneCacheSave();
	return P->pipe[r][c];
}

void objSemsDrop( bool glAlive )
{
	Vk & v = vk();
	Gl & g = gl();
	Obj & S = objS();
	if ( glAlive )
		for ( GLuint * s : { &S.glDoneGl, &S.vkDoneGl } )
			if ( *s )
				g.deleteSemaphores( 1, s );
	for ( VkSemaphore * s : { &S.glDone, &S.vkDone } )
		if ( *s )
			v.vkDestroySemaphore( v.dev, *s, nullptr );
	S.glDoneGl = S.vkDoneGl = 0;
	S.glDone = S.vkDone = VK_NULL_HANDLE;
	S.semCtx = nullptr;
}

bool objSems( std::string & why )
{
	Gl & g = gl();
	Obj & S = objS();
	if ( S.glDone && S.semCtx == g.ctx )
		return true;
	objSemsDrop( false );  // another context's names: that context went
	if ( !exportSem( S.glDone, S.glDoneGl, why ) || !exportSem( S.vkDone, S.vkDoneGl, why ) ) {
		objSemsDrop( true );
		return false;
	}
	S.semCtx = g.ctx;
	return true;
}

void objFbDrop()
{
	Obj & S = objS();
	if ( S.fb )
		vk().vkDestroyFramebuffer( vk().dev, S.fb, nullptr );
	S.fb = VK_NULL_HANDLE;
	S.fbKey = 0;
}

// the worker: both spans in one render pass (depth-only LEQUAL: the order does not matter), GL's signal waited, ours back
bool objWork( std::string & why )
{
	Vk & v = vk();
	Obj & S = objS();
	v.vkResetFences( v.dev, 1, &S.fence );
	v.vkResetCommandBuffer( S.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( S.cmd, &bi );
	VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
	rbi.renderPass = S.set->pass;
	rbi.framebuffer = S.fb;
	rbi.renderArea = { { 0, 0 }, { std::uint32_t( S.w ), std::uint32_t( S.h ) } };
	v.vkCmdBeginRenderPass( S.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
	const VkBuffer vbs[2] = { S.pos.buf, S.mats.buf };
	const VkDeviceSize vbo[2] = { 0, 0 };
	v.vkCmdBindVertexBuffers( S.cmd, 0, 2, vbs, vbo );
	v.vkCmdBindIndexBuffer( S.cmd, S.idx.buf, 0, VK_INDEX_TYPE_UINT16 );
	const VkViewport vp { 0.0f, 0.0f, float( S.w ), float( S.h ), 0.0f, 1.0f };
	const VkRect2D sc { { 0, 0 }, { std::uint32_t( S.w ), std::uint32_t( S.h ) } };
	v.vkCmdSetViewport( S.cmd, 0, 1, &vp );
	v.vkCmdSetScissor( S.cmd, 0, 1, &sc );
	v.vkCmdSetDepthBias( S.cmd, S.unit, 0.0f, S.slope );  // glPolygonOffset( slope, unit )
	v.vkCmdPushConstants( S.cmd, S.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 64, S.clip );
	const std::uint32_t span[2][2] = { { 0, S.split }, { S.split, S.n } };
	for ( int c = 0; c < 2; c++ ) {
		if ( span[c][1] <= span[c][0] )
			continue;
		v.vkCmdBindPipeline( S.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.set->pipe[S.red][c] );
		if ( v.multiDrawIndirect ) {
			for ( std::uint32_t at = span[c][0]; at < span[c][1]; at += 65535u )
				v.vkCmdDrawIndexedIndirect( S.cmd, S.cmds.buf, VkDeviceSize( at ) * kCsmCmdBytes, std::min( span[c][1] - at, 65535u ),
					kCsmCmdBytes );
		} else {
			for ( std::uint32_t at = span[c][0]; at < span[c][1]; at++ )
				v.vkCmdDrawIndexedIndirect( S.cmd, S.cmds.buf, VkDeviceSize( at ) * kCsmCmdBytes, 1, kCsmCmdBytes );
		}
	}
	v.vkCmdEndRenderPass( S.cmd );
	if ( v.vkEndCommandBuffer( S.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (the objects' prepass) failed";
		return false;
	}
	const bool native = view().native;
	const VkPipelineStageFlags waitAt = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.waitSemaphoreCount = native ? 0 : 1;
	si.pWaitSemaphores = native ? nullptr : &S.glDone;
	si.pWaitDstStageMask = native ? nullptr : &waitAt;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &S.cmd;
	si.signalSemaphoreCount = native ? 0 : 1;
	si.pSignalSemaphores = native ? nullptr : &S.vkDone;
	const VkResult r = v.vkQueueSubmit( v.queue, 1, &si, S.fence );
	if ( r != VK_SUCCESS ) {
		why = "vkQueueSubmit (the objects' prepass) returned " + std::to_string( int( r ) );
		return false;
	}
	return true;
}

// shutdown: the crossing's semaphores, the buffers (GL's names), the framebuffer; pipelines stay with the device
void objDrop()
{
	Obj & S = objS();
	if ( !S.glDone && !S.pending && !S.fb && !S.pos.buf && !S.mats.buf )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	S.pending = false;
	objFbDrop();
	S.fbGen = 0;
	for ( CsmBuf * b : { &S.pos, &S.idx, &S.mats, &S.cmds } )
		csmBufFree( *b, gl().ok && b->glCtx == gl().ctx );
	objSemsDrop( gl().ok && S.semCtx == gl().ctx );
}
}  // namespace

namespace WwVkPresent
{
std::string objRefusal()
{
	Vk & v = vk();
	Gl & g = gl();
	const bool native = view().native;
	if ( objS().broken )
		return objS().brokenWhy;
	if ( !v.ok || ( !native && !g.ok ) )
		return "the present device or GL's entry points are not ready";
	if ( !v.clipControl )
		return "no VK_EXT_depth_clip_control (GL's clip z in [-w, w])";
	if ( !native && ( !g.createBuffers || !g.deleteBuffers || !g.namedBufferStorageMem || !g.copyNamedBufferSubData ) )
		return "no glNamedBufferStorageMemEXT / glCopyNamedBufferSubData (the pool's copy)";
	if ( !native && !g.texStorageMem2DMultisample )
		return "no glTexStorageMem2DMultisampleEXT (the shared multisample depth)";
	if ( !v.firstInstance )
		return "no drawIndirectFirstInstance (the occluders' matrices by baseInstance)";
	return std::string();
}

bool objRun( const ObjRun & t, std::string & why )
{
	Obj & S = objS();
	Gl & g = gl();
	Vk & v = vk();
	const bool native = view().native;
	const double t0 = nowMs();
	auto refuse = [&]( const std::string & w ) {
		why = w;
		S.st.fails++;
		S.st.failWhy = w;
		return false;
	};
	auto breakOff = [&]( const std::string & w ) {
		S.broken = true;
		S.brokenWhy = "the objects' prepass on Vulkan broke: " + w;
		return refuse( S.brokenWhy );
	};
	if ( S.broken )
		return refuse( S.brokenWhy );
	if ( !v.ok || ( !native && ( !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) ) ) )
		return refuse( "the present device or GL's entry points are not ready in this context" );
	if ( const std::string no = objRefusal(); !no.empty() )
		return refuse( no );
	if ( !t.nCmds )
		return true;  // nothing to draw: clear is the pass
	if ( ( native ? ( !t.posData || !t.idxData ) : ( !t.pos || !t.idx ) ) || !t.posBytes || !t.idxBytes || !t.mats || !t.nMats || !t.cmds
		|| t.split > t.nCmds || t.red < 0 || t.red > 2 )
		return refuse( "no pool, matrices or commands" );
	const Shared * sh = sharedFind( t.key );
	if ( ( !native && !t.tex ) || !sharedTargetIs( t.key, t.tex ) || !sh || sh->w != t.w || sh->h != t.h || sh->samples != t.samples
		|| ( sh->fmt != VK_FORMAT_X8_D24_UNORM_PACK32 && sh->fmt != VK_FORMAT_D32_SFLOAT && sh->fmt != VK_FORMAT_D16_UNORM ) )
		return refuse( "the prepass target is not the shared depth one" );
	// the last run is done before its command buffer, buffers and framebuffer are touched again
	if ( std::string fw; !fenceDone( S.fence, S.pending, "obj", fw ) )
		return refuse( fw );
	S.pending = false;
	std::string w;
	if ( !objStatic( w ) || ( !native && !objSems( w ) ) )
		return breakOff( w );
	VkRenderPass pass = VK_NULL_HANDLE;
	for ( int c = 0; c < 2; c++ )
		if ( !objPipe( sh->fmt, t.samples, t.red, c, pass, w ) )
			return breakOff( w );
	for ( const ObjPipes & p : S.sets )
		if ( p.fmt == sh->fmt && p.samples == t.samples )
			S.set = &p;
	if ( S.fbGen != sharedGen() || S.fbKey != t.key || !S.fb ) {
		objFbDrop();
		VkFramebufferCreateInfo fci { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
		fci.renderPass = pass;
		fci.attachmentCount = 1;
		fci.pAttachments = &sh->view;
		fci.width = std::uint32_t( t.w );
		fci.height = std::uint32_t( t.h );
		fci.layers = 1;
		if ( v.vkCreateFramebuffer( v.dev, &fci, nullptr, &S.fb ) != VK_SUCCESS )
			return breakOff( "the prepass framebuffer failed" );
		S.fbKey = t.key;
		S.fbGen = sharedGen();
	}
	if ( !csmBuf( S.pos, VkDeviceSize( t.posBytes ), true, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, w )
		|| !csmBuf( S.idx, VkDeviceSize( t.idxBytes ), true, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, w )
		|| !csmBuf( S.mats, VkDeviceSize( t.nMats ) * 64, false, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, w )
		|| !csmBuf( S.cmds, VkDeviceSize( t.nCmds ) * kCsmCmdBytes, false, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, w ) )
		return breakOff( w );
	std::memcpy( S.mats.ptr, t.mats, t.nMats * 64 );
	std::memcpy( S.cmds.ptr, t.cmds, t.nCmds * kCsmCmdBytes );
	S.w = t.w;
	S.h = t.h;
	S.red = t.red;
	S.split = std::uint32_t( t.split );
	S.n = std::uint32_t( t.nCmds );
	std::memcpy( S.clip, t.clip, sizeof( S.clip ) );
	// NV GL's float-depth unit is 2^(e-23), Vulkan's 2^(e-24) (measured: GL's offset is twice Vulkan's at every exponent;
	// the slope term and the UNORM units agree)
	S.unit = sh->fmt == VK_FORMAT_D32_SFLOAT ? 2.0f * t.unit : t.unit;
	S.slope = t.slope;
	// the pool into its twins (every run: GL appends and compacts it), then GL's clear -> the worker -> GL's Hi-Z
	if ( native ) {
		std::memcpy( S.pos.ptr, t.posData, t.posBytes );
		std::memcpy( S.idx.ptr, t.idxData, t.idxBytes );
	} else {
		g.copyNamedBufferSubData( GLuint( t.pos ), S.pos.gl, 0, 0, std::intptr_t( t.posBytes ) );
		g.copyNamedBufferSubData( GLuint( t.idx ), S.idx.gl, 0, 0, std::intptr_t( t.idxBytes ) );
	}
	GLuint bufs[2] = { S.pos.gl, S.idx.gl };
	GLuint tex = GLuint( t.tex );
	GLenum lay = kLayoutGeneral;
	if ( !native ) {
		g.signalSemaphore( S.glDoneGl, 2, bufs, 1, &tex, &lay );
		g.flush();
	}
	Worker & W = wk();
	std::uint64_t want = 0;
	{
		std::lock_guard<std::mutex> lk( W.m );
		want = W.toneDone + 1;
	}
	Work j;
	j.k = -1;
	j.fn = objWork;
	hand( j );
	bool ok = false;
	{
		std::unique_lock<std::mutex> lk( W.m );
		W.idle.wait( lk, [&W, want]() { return W.toneDone >= want; } );
		ok = W.toneOk;
		w = W.toneWhy;
	}
	if ( !ok )
		return breakOff( w );  // nothing signals vkDone: GL does not wait it; GL draws the prepass this frame
	if ( !native )
		g.waitSemaphore( S.vkDoneGl, 2, bufs, 1, &tex, &lay );
	S.pending = true;
	const double ms = nowMs() - t0;
	S.st.runs++;
	S.st.cmds += int( t.nCmds );
	S.st.twoSided += int( t.nCmds - t.split );
	S.st.cpuMs += ms;
	S.st.maxMs = std::max( S.st.maxMs, ms );
	return true;
}

void objOnGl( const char * why )
{
	WwVkPresent::glGuard( "obj", 1 );  // lane VKFLIGHT4: the view GL guard
	Obj & S = objS();
	S.st.gl++;
	S.st.glWhy = why ? why : "";
}

ObjStat takeObjStat()
{
	Obj & S = objS();
	ObjStat s = S.st;
	s.pipelines = S.pipelines;
	s.buildMs = S.buildMs;
	if ( S.broken && s.failWhy.empty() )
		s.failWhy = S.brokenWhy;
	S.st = ObjStat();
	return s;
}
}  // namespace WwVkPresent

#include "features/vkframe/vkbindless.inc"  // lane VKOBJ2: the bindless maps as descriptor indexing
#include "features/vkframe/vkobjtex.inc"  // lane VKOBJ3: the texture cache's BC twins and their handles in the table
#include "features/vkframe/vkskybody.inc"  // lane VKFAR2 G2: the stars and the moon globe in the sky's pass
#include "features/vkframe/vkfog.inc"  // lane VKFAR2: the air's integrate (the froxel volume) on the view
#include "features/vkframe/vkflare.inc"  // lane VKFAR2 P9: the lens-flare sprites in the deferred tone pass
#include "features/vkframe/vkpost7.inc"  // lane VKFAR2 P7: DoF, motion blur and object blur in the deferred tone pass
#include "features/vkframe/vkobjpipe.inc"  // lane VKOBJ4: the bl twins' shaded pipelines (row G4 slice 4)
#include "features/vkframe/vkddgi.inc"  // lane VKFAR3: the DDGI probe atlas imported from bakert's device
#include "features/vkframe/vkrtbuf.inc"  // lane VKBUF1: cellDdgiAtlas / cellRestir on the present device by name
#include "features/vkframe/vkoverlay.inc"  // lane VKFLIGHT4: the view's QPainter overlay blended on Vulkan
#include "features/vkframe/vkglguard.inc"  // lane VKFLIGHT4: the Vulkan view's GL guard

namespace WwVkPresent
{
void logGuardNow( const char * tag )
{
	long long gN = 0;
	int gM = 0;
	const std::string gLine = glGuardTake( &gN, &gM );
	const ObjBlRunStat & rs = opS().st;
	std::fprintf( stderr,
		"vk guard [%s]: %s | route=%s | objbl runs=%d draws=%d cmds=%d cells=%d twins=%d gl=%d fails=%d%s%s%s%s\n",
		tag && *tag ? tag : "now",
		gLine.c_str(),
		routeName(),
		rs.runs, rs.draws, rs.cmds, rs.cells, rs.twins, rs.gl, rs.fails,
		rs.glWhy.empty() ? "" : " glWhy=",
		rs.glWhy.empty() ? "" : rs.glWhy.c_str(),
		( rs.fails > 0 && !rs.failWhy.empty() ) ? " failWhy=" : "",
		( rs.fails > 0 && !rs.failWhy.empty() ) ? rs.failWhy.c_str() : "" );
	std::fflush( stderr );
}
}  // namespace WwVkPresent

namespace
{
void * csmGlProc( const char * name )
{
	return reinterpret_cast<void *>( wglGetProcAddress( name ) );
}

// lane VKSHADOW8: an alpha-tested caster's map (CsmDraw::atTex): the texture cache's BC twin with GL's own sampler state,
// resolved as the flare's sprite maps are (vkflare.inc flTex). Lane VKSHADOW9 (R1): anisotropy 1, as GL's alpha test
// samples it (features/shadows/shadowatsampler.h); NV GL's anisotropic footprint is not Vulkan's (VKSHADOW8)
bool csmAtTex( unsigned name, VkImageView & view, VkSampler & smp, std::string & why )
{
	view = VK_NULL_HANDLE;
	smp = VK_NULL_HANDLE;
	auto it = ot().twins.find( GLuint( name ) );
	const Shared * s = it == ot().twins.end() ? nullptr : farTwinFind( it->second.key );
	if ( !s || !s->view || s->type != 0 ) {
		why = "an alpha caster's map " + std::to_string( name ) + " has no Vulkan twin (not block-compressed)";
		return false;
	}
	WwVkPresent::BlSampler bs;
	BlSmpKey k;
	std::string w;
	if ( !WwVkPresent::blSamplerRead( name, bs, csmGlProc, w ) ) {
		why = "an alpha caster's map " + std::to_string( name ) + ": " + w;
		return false;
	}
	if ( blIsSrgb( s->fmt ) && bs.srgbDecode == 0x8A4A ) {
		why = "an alpha caster's map " + std::to_string( name ) + ": an sRGB map with its decode skipped";
		return false;
	}
	bs.aniso = 1.0f;
	blSwizzleNorm( s->fmt, bs );
	if ( !blSamplerKey( bs, k, w ) || !( smp = sbSampler( k, w ) ) ) {
		why = "an alpha caster's map " + std::to_string( name ) + ": " + w;
		return false;
	}
	view = s->view;
	return true;
}
// lane VKSHADOW9: csmAtTex's refusals without its sampler work, asked when the app records an alpha caster (a map no twin
// takes keeps that caster on GL instead of refusing the whole run)
bool csmAtTexCheck( unsigned name, std::string & why )
{
	auto it = ot().twins.find( GLuint( name ) );
	const Shared * s = it == ot().twins.end() ? nullptr : farTwinFind( it->second.key );
	if ( !s || !s->view || s->type != 0 ) {
		why = "no Vulkan twin (not block-compressed)";
		return false;
	}
	WwVkPresent::BlSampler bs;
	if ( !WwVkPresent::blSamplerRead( name, bs, csmGlProc, why ) )
		return false;
	if ( blIsSrgb( s->fmt ) && bs.srgbDecode == 0x8A4A ) {
		why = "an sRGB map with its decode skipped";
		return false;
	}
	return true;
}
}  // namespace

namespace
{

// the Vulkan half of slot k's frame: the fence of its last use, the next swapchain image, the flipped blit, present
bool vkPart( int k, int w, int h, int vs, std::string & why, bool & rebuild, WwVkPresent::Split & sp )
{
	Vk & v = vk();
	Chain & c = ch();
	Slot & s = c.slot[k];
	ViewSlot * vw = vs >= 0 ? &view().slot[vs] : nullptr;
	const int vSamples = view().samples;
	const double tw = nowMs();
	if ( !fenceDone( s.fence, s.pending, "present worker", why ) ) {
		sp.fenceMs += nowMs() - tw;
		// the fence still belongs to the last submit: GL's signal is carried by an empty batch with no fence
		if ( !s.glWaited ) {
			const VkPipelineStageFlags st = VK_PIPELINE_STAGE_TRANSFER_BIT;
			VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
			si.waitSemaphoreCount = 1;
			si.pWaitSemaphores = &s.glDone;
			si.pWaitDstStageMask = &st;
			v.vkQueueSubmit( v.queue, 1, &si, VK_NULL_HANDLE );
		}
		return false;
	}
	if ( s.pending ) {
		v.vkResetFences( v.dev, 1, &s.fence );
		s.pending = false;
	}
	sp.fenceMs += nowMs() - tw;
	// Vulkan: the next swapchain image, the flipped blit (GL's row 0 is the bottom), present
	std::uint32_t idx = 0;
	const double ta = nowMs();
	VkResult ar = v.vkAcquireNextImageKHR( v.dev, c.swap, 100000000ull, s.acquired, VK_NULL_HANDLE, &idx );
	sp.acquireMs += nowMs() - ta;
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	const VkPipelineStageFlags stages[2] = { VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT };
	if ( ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR ) {
		// GL's signal is still owed a wait: an empty batch carries it (and the fence the next use checks)
		si.waitSemaphoreCount = s.glWaited ? 0 : 1;
		si.pWaitSemaphores = &s.glDone;
		si.pWaitDstStageMask = stages;
		s.pending = v.vkQueueSubmit( v.queue, 1, &si, s.fence ) == VK_SUCCESS;
		rebuild = true;
		why = "vkAcquireNextImageKHR returned " + std::to_string( int( ar ) );
		return false;
	}
	const double tr = nowMs();
	VkCommandBuffer cmd = s.cmd;
	v.vkResetCommandBuffer( cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	v.vkBeginCommandBuffer( cmd, &bi );
	VkImageMemoryBarrier b[2] = { { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }, { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER } };
	b[0].srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	b[0].oldLayout = b[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
	b[0].srcQueueFamilyIndex = b[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b[0].image = s.img;
	b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImage src = s.img;
	// lane VKFLIGHT4: the view's QPainter overlay is blended in the slot (a single-sample view is copied there first)
	const bool ovBlend = vw && ovOn( k );
	VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	if ( vw && ( vSamples > 1 || ovBlend ) ) {
		/* round 10: GL's multisample view resolved here into the slot (GL's blit before): the view's GL writes before
		 * the transfer read, the slot's last read (the blit of kSlots frames back) before the resolve's write */
		VkImageMemoryBarrier r2[2] = { b[0], b[0] };
		r2[0].image = vw->color;
		r2[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		r2[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, r2 );
		if ( vSamples > 1 ) {
			VkImageResolve rs {};
			rs.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			rs.dstSubresource = rs.srcSubresource;
			rs.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
			v.vkCmdResolveImage( cmd, vw->color, VK_IMAGE_LAYOUT_GENERAL, s.img, VK_IMAGE_LAYOUT_GENERAL, 1, &rs );
		} else {
			VkImageCopy cp {};
			cp.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			cp.dstSubresource = cp.srcSubresource;
			cp.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
			v.vkCmdCopyImage( cmd, vw->color, VK_IMAGE_LAYOUT_GENERAL, s.img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );
		}
		b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		if ( ovBlend ) {
			ovRecord( cmd, k, s.img );
			b[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			srcStage |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
		}
	} else if ( vw ) {
		src = vw->color;  // a single-sample view: the flipped blit reads it as it is
		b[0].image = src;
		srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	}
	b[1] = b[0];
	b[1].srcAccessMask = 0;
	b[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	b[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b[1].image = c.images[idx];
	v.vkCmdPipelineBarrier( cmd, srcStage, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b );
	const int bw = std::min( w, int( c.extent.width ) ), bh = std::min( h, int( c.extent.height ) );
	VkImageBlit r {};
	r.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
	r.dstSubresource = r.srcSubresource;
	r.srcOffsets[0] = { 0, h, 0 };
	r.srcOffsets[1] = { bw, h - bh, 1 };
	r.dstOffsets[0] = { 0, 0, 0 };
	r.dstOffsets[1] = { bw, bh, 1 };
	v.vkCmdBlitImage( cmd, src, VK_IMAGE_LAYOUT_GENERAL, c.images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_NEAREST );
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory bufMem = VK_NULL_HANDLE;
	const VkDeviceSize bytes = VkDeviceSize( c.extent.width ) * c.extent.height * 4;
	VkImageLayout at = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	if ( c.capture ) {
		VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
		bci.size = bytes;
		bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
		VkMemoryRequirements mr {};
		if ( v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS ) {
			v.vkGetBufferMemoryRequirements( v.dev, buf, &mr );
			VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
			ai.allocationSize = mr.size;
			ai.memoryTypeIndex = memType( mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
			if ( v.vkAllocateMemory( v.dev, &ai, nullptr, &bufMem ) == VK_SUCCESS )
				v.vkBindBufferMemory( v.dev, buf, bufMem, 0 );
		}
		VkImageMemoryBarrier t = b[1];
		t.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		t.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		t.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		t.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &t );
		VkBufferImageCopy cp {};
		cp.imageSubresource = r.dstSubresource;
		cp.imageExtent = { c.extent.width, c.extent.height, 1 };
		v.vkCmdCopyImageToBuffer( cmd, c.images[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &cp );
		at = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	}
	VkImageMemoryBarrier p = b[1];
	p.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	p.dstAccessMask = 0;
	p.oldLayout = at;
	p.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &p );
	{
		WwVkPresent::FrameGpuTimer & T = WwVkPresent::frameGpuTimer();
		if ( vs >= 0 && vs < kViewSlots && T.pool && T.started[vs] && v.vkCmdWriteTimestamp ) {
			v.vkCmdWriteTimestamp( cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, T.pool, std::uint32_t( vs * 2 + 1 ) );
			T.started[vs] = false;
			T.pending[vs] = true;
		}
	}
	v.vkEndCommandBuffer( cmd );
	const VkSemaphore waits[2] = { s.acquired, s.glDone };
	si.waitSemaphoreCount = s.glWaited ? 1 : 2;  // build 91: GL's frame seen done on the CPU: the image's wait only
	si.pWaitSemaphores = waits;
	si.pWaitDstStageMask = stages;
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	si.signalSemaphoreCount = 1;  // the present's only (GL checks the fence, not vkDone: no GPU wait on Vulkan)
	si.pSignalSemaphores = &c.renderDone[idx];
	sp.recordMs += nowMs() - tr;
	const double ts = nowMs();
	const VkResult sr = v.vkQueueSubmit( v.queue, 1, &si, s.fence );
	sp.submitMs += nowMs() - ts;
	if ( sr != VK_SUCCESS ) {
		why = "vkQueueSubmit (the present blit) failed";
		rebuild = true;
		return false;
	}
	s.pending = true;
	if ( vw && ( vSamples > 1 || ovBlend ) )
		vw->resolved = true;
	VkPresentInfoKHR pi { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &c.renderDone[idx];
	pi.swapchainCount = 1;
	pi.pSwapchains = &c.swap;
	pi.pImageIndices = &idx;
	const double tp = nowMs();
	const VkResult pr = v.vkQueuePresentKHR( v.queue, &pi );
	sp.presentMs += nowMs() - tp;
	if ( pr == VK_SUBOPTIMAL_KHR || pr == VK_ERROR_OUT_OF_DATE_KHR )
		rebuild = true;
	if ( c.capture ) {
		if ( std::string fw; !fenceDone( s.fence, true, "capture", fw ) ) {
			// the copy may still run: its buffer is left (a leak beats freeing it in use), no picture this frame
			c.capture->clear();
			c.capture = nullptr;
			why = fw;
			return false;
		}
		void * m = nullptr;
		c.capture->assign( size_t( bytes ), 0 );
		if ( bufMem && v.vkMapMemory( v.dev, bufMem, 0, bytes, 0, &m ) == VK_SUCCESS ) {
			std::memcpy( c.capture->data(), m, size_t( bytes ) );
			v.vkUnmapMemory( v.dev, bufMem );
		}
		if ( c.format == VK_FORMAT_R8G8B8A8_UNORM )	// the caller reads BGRA
			for ( size_t i = 0; i + 3 < c.capture->size(); i += 4 )
				std::swap( ( *c.capture )[i], ( *c.capture )[i + 2] );
		if ( buf )
			v.vkDestroyBuffer( v.dev, buf, nullptr );
		if ( bufMem )
			v.vkFreeMemory( v.dev, bufMem, nullptr );
		c.capture = nullptr;
	}
	if ( pr != VK_SUCCESS && pr != VK_SUBOPTIMAL_KHR ) {
		why = "vkQueuePresentKHR returned " + std::to_string( int( pr ) );
		return false;
	}
	sp.n = 1;
	return true;
}

}  // namespace

#ifndef WW_VKPRESENT_NO_QT
#include "framepacer.h"   // wwVsyncOn
#include "harnesswindow.h"   // wwHarnessSettingsSuffix
#include "version.h"
#include "wwswitch.h"

#include <QDebug>
#include <QImage>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLPaintDevice>
#include <QWindow>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>

#include <memory>

namespace WwVkPresent
{

namespace
{
void * qtProc( const char * name )
{
	QOpenGLContext * q = QOpenGLContext::currentContext();
	return q ? reinterpret_cast<void *>( q->getProcAddress( name ) ) : nullptr;
}

// WW_VKPRESENT_RED=1 (live), or Settings > Ray tracing device > Vulkan Present unticked (read again each second).
// Build 91: the signal route, WW_VKPRESENT_SIGNAL=0|1|2 (live), else the Vulkan Present Signal row (signalRoute)
bool wanted( QString & off )
{
	if ( wwEnvInt( "WW_VKPRESENT_RED" ) == 1 ) {
		off = QStringLiteral( "red WW_VKPRESENT_RED=1" );
		return false;
	}
	static double at = -1.0e9;
	static bool row = true;
	static int routeRow = kSignalDefault;
	const double now = nowMs();
	if ( now - at >= 1000.0 ) {
		at = now;
		QSettings s( "NifTools", "NifSkope " + NifSkopeVersion::rawToMajMin( NIFSKOPE_VERSION ) + wwHarnessSettingsSuffix() );
		row = s.value( "Settings/Nif/Vulkan Present", true ).toBool();
		routeRow = s.value( "Settings/Nif/Vulkan Present Signal", kSignalDefault ).toInt();
	}
	const int route = wwEnvIsSet( "WW_VKPRESENT_SIGNAL" ) ? wwEnvInt( "WW_VKPRESENT_SIGNAL" ) : routeRow;
	signalRoute() = route >= 0 && route <= 2 ? route : kSignalDefault;
	if ( !row )
		off = QStringLiteral( "the Vulkan Present row is off" );
	return row;
}

/* Wave 150B: the Vulkan view is ON by default (WW_VKVIEW=0 or red WW_VKVIEW_RED=1 forces the old route). */
bool viewWanted( QString & off )
{
	if ( wwEnvInt( "WW_VKVIEW_RED" ) == 1 ) {
		off = QStringLiteral( "red WW_VKVIEW_RED=1" );
		return false;
	}
	if ( wwEnvIsSet( "WW_VKVIEW" ) && wwEnvInt( "WW_VKVIEW" ) == 0 ) {
		off = QStringLiteral( "WW_VKVIEW=0" );
		return false;
	}
	return true;
}

// QPainter through the view's FBO (QOpenGLWindow's own paint device binds the back buffer)
class ViewPaintDevice : public QOpenGLPaintDevice
{
public:
	explicit ViewPaintDevice( const QSize & s ) : QOpenGLPaintDevice( s ) {}
	void ensureActiveTarget() override
	{
		if ( QOpenGLContext * q = QOpenGLContext::currentContext() )
			q->functions()->glBindFramebuffer( GL_FRAMEBUFFER, viewFbo() );
	}
};

/* lane VKFLIGHT4: the QPainter overlay into a CPU image (top row first, premultiplied: what vkoverlay.inc's blend reads),
 * cleared only where the last frame left ink. nullptr = GL paints it into the view, counted (overlayGl) with its reason.
 * WW_VKOVERLAY_RED: 8 = GL paints it (the old route); bits 1 / 2 / 4 go to the blend (no flip, R and B swapped,
 * straight alpha) */
QImage & overlayImage()
{
	static QImage img;
	return img;
}

QImage * overlayTarget( QWindow * w, const QSize & size )
{
	const int red = wwEnvInt( "WW_VKOVERLAY_RED" );
	if ( red == 8 && !view().native ) {
		overlayGl( "red WW_VKOVERLAY_RED=8" );
		return nullptr;
	}
	std::string why;
	if ( !overlayReady( why ) ) {
		overlayGl( why );
		return nullptr;
	}
	QImage & img = overlayImage();
	if ( img.size() != size ) {
		img = QImage( size, QImage::Format_ARGB32_Premultiplied );
		if ( img.isNull() ) {
			overlayGl( "the overlay image failed" );
			return nullptr;
		}
		img.fill( Qt::transparent );
	} else {
		int x = 0, y = 0, bw = 0, bh = 0;
		overlayLastBox( x, y, bw, bh );
		for ( int r = y; bw > 0 && r < y + bh && r < img.height(); r++ )
			std::memset( reinterpret_cast<std::uint32_t *>( img.scanLine( r ) ) + x, 0, size_t( std::min( bw, img.width() - x ) ) * 4 );
	}
	img.setDevicePixelRatio( w->devicePixelRatio() );
	return &img;
}
}  // namespace

void painterDone( QPaintDevice * pd )
{
	QImage & img = overlayImage();
	if ( pd != &img )
		return;
	const int red = wwEnvInt( "WW_VKOVERLAY_RED" );
	overlaySet( reinterpret_cast<const std::uint32_t *>( img.constBits() ), img.width(), img.height(), int( img.bytesPerLine() / 4 ),
		std::uint32_t( red > 0 && red < 8 ? red : 0 ) );
}

QPaintDevice * painterTarget( QWindow * w )
{
	static std::unique_ptr<ViewPaintDevice> dev;
	static QOpenGLContext * devCtx = nullptr;
	const bool vkActive = viewFbo() != 0 || ( view().native && view().cur >= 0 );
	const QSize size = vkActive
		? QSize( view().w, view().h )
		: QSize( std::max( int( w->width() * w->devicePixelRatio() + 0.5 ), 1 ),
			std::max( int( w->height() * w->devicePixelRatio() + 0.5 ), 1 ) );
	if ( vkActive ) {
		if ( QImage * img = overlayTarget( w, size ) )
			return img;
		if ( view().native )
			return nullptr;
	}
	if ( !QOpenGLContext::currentContext() )
		return nullptr;
	if ( !dev || dev->size() != size || devCtx != QOpenGLContext::currentContext() ) {
		dev = std::make_unique<ViewPaintDevice>( size );
		devCtx = QOpenGLContext::currentContext();
	}
	dev->setDevicePixelRatio( w->devicePixelRatio() );
	return dev.get();
}

bool toneWanted()
{
	static bool pathSet = false;
	if ( !pathSet ) {  // before the first toneFrame (the pipeline cache is read once, at the device-time make)
		pathSet = true;
		QString dir = QStandardPaths::writableLocation( QStandardPaths::CacheLocation );
		if ( dir.isEmpty() )
			dir = QDir::tempPath();
		QDir().mkpath( dir );
		toneCachePath( ( dir + QStringLiteral( "/vkpresent_tone" ) + wwHarnessSettingsSuffix() + QStringLiteral( ".bin" ) ).toLocal8Bit().toStdString() );
	}
	if ( wwEnvInt( "WW_VKVIEW_TONE_RED" ) == 1 )
		return false;
	tone().mergeRed = wwEnvInt( "WW_VKVIEW_MERGE_RED" ) == 1;  // lane VKPOST2: two crossings again (tone, then TAA)
	QString off;
	return viewWanted( off ) && ( viewFbo() != 0 || view().native );
}

bool shareKept( const char * redEnv )
{
	if ( redEnv && wwEnvInt( redEnv ) == 1 )
		return false;
	QString off;
	return viewWanted( off );
}

bool shareWanted( const char * redEnv )
{
	if ( redEnv && wwEnvInt( redEnv ) == 1 )
		return false;
	QString off;
	return viewWanted( off ) && ( viewFbo() != 0 || view().native );
}

// lane VKLIGHT1: the route line of one light pass, one a 5 s window while it is wanted on Vulkan
void lightSay( int pass, bool wanted, const char * glWhy )
{
	if ( pass < 0 || pass >= LightPasses )
		return;
	static const char * const kName[LightPasses] = { "ao", "contact", "ssgi", "ocean", "gihalf", "contactfar" };
	static const char * const kWhat[LightPasses] = { "ao_vk: 4 mips, raw, across, fin, or aox_vk: a ported method's stages; gbuf on GL",
		"contact_vk: the shadow lines",
		"ssgi_vk: the cast", "ocean_vk: spectrum, 14 FFT stages, layers, 7 mips",
		"gihalf_vk: the DDGI cascades' read in place; the volume mask on GL",
		"contactfar_vk: the min by 4, the march, the resolve by min into the near mask" };
	static QString said[LightPasses];
	static double at[LightPasses] = {};
	const QString head = QStringLiteral( "vk %1: " ).arg( QLatin1String( kName[pass] ) );
	if ( !wanted ) {
		const QString line = head + QStringLiteral( "on GL (%1)" ).arg( QString::fromUtf8( glWhy ? glWhy : "" ) );
		if ( line != said[pass] ) {
			said[pass] = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const double now = nowMs();
	if ( now - at[pass] < 5000.0 && said[pass].startsWith( head + QStringLiteral( "on V" ) ) )
		return;
	at[pass] = now;
	const LightStat st = takeLightStat( pass );
	QString line;
	if ( st.runs > 0 )
		line = head + QStringLiteral( "on Vulkan %1 frames (%2, one crossing; %3 pipelines built in %4 ms; drawing thread %5 ms, max %6)" )
			.arg( st.runs ).arg( QLatin1String( kWhat[pass] ) ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = head + QStringLiteral( "on Vulkan wanted, 0 frames run" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( st.fails ).arg( QString::fromStdString( st.failWhy ) );
	if ( pass == LightOcean ) {  // lane VKWATER4: texture copies per frame, the pass's own plus the water twins' ocean inputs
		const OceanWaterStat ws = oceanWater().say;
		oceanWater().say = OceanWaterStat();
		const int n = std::max( st.runs, 1 );
		line += QStringLiteral( "; copies per frame %1 (pass %2, water twins %3), shared %4 in place" )
			.arg( double( st.copies + ws.copies ) / n, 0, 'f', 1 ).arg( double( st.copies ) / n, 0, 'f', 1 )
			.arg( double( ws.copies ) / n, 0, 'f', 1 ).arg( double( st.shared + ws.shared ) / n, 0, 'f', 1 );
	}
	said[pass] = line;
	qInfo().noquote() << line;
}

// lane VKSHADOW1: the sun cascades' route line, one a 5 s window while they are wanted on Vulkan
void csmSay( bool wanted, const char * glWhy )
{
	static QString said;
	static double at = 0.0;
	const QString head = QStringLiteral( "vk csm: " );
	if ( !wanted ) {
		const QString line = head + QStringLiteral( "on GL (%1)" ).arg( QString::fromUtf8( glWhy ? glWhy : "" ) );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const double now = nowMs();
	if ( now - at < 5000.0 && said.startsWith( head + QStringLiteral( "on V" ) ) )
		return;
	at = now;
	const CsmStat st = takeCsmStat();
	// lane VKSHADOW5: the mesh pool (per-draw casters, the ground quad), summed since the last line
	const QString pool = st.mdraws > 0 || st.copies > 0
		? QStringLiteral( "; mesh pool since the last line: %1 mesh draws, %2 copied (%3 KiB), %4 kept, %5 regen, %6 repacks, %7 requeues" )
			  .arg( st.mdraws ).arg( st.copies ).arg( st.copyKb, 0, 'f', 1 ).arg( st.hits ).arg( st.regen ).arg( st.repacks ).arg( st.requeues )
		: QString();
	QString line;
	if ( st.runs > 0 )
		line = head + QStringLiteral( "on Vulkan %1 passes (queued solid + two-sided casters, %2 draws, %3 commands; one crossing; "
			"%4 pipelines built in %5 ms; drawing thread %6 ms, max %7)" )
			.arg( st.runs ).arg( st.draws ).arg( st.cmds ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = head + QStringLiteral( "on Vulkan wanted, 0 passes run" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 passes (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( st.fails ).arg( QString::fromStdString( st.failWhy ) );
	if ( st.remaps > 0 )  // lane VKSHADOW6: the cache's Scroll remaps drawn in the crossing
		line += QStringLiteral( ", %1 cache remaps" ).arg( st.remaps );
	if ( st.alphaDraws > 0 )  // lane VKSHADOW9: alpha-tested casters drawn in the crossing, their base maps
		line += QStringLiteral( ", %1 alpha draws (%2 base maps)" ).arg( st.alphaDraws ).arg( st.alphaTex );
	if ( st.swayDraws > 0 )  // lane VKSHADOW10: swaying casters drawn in the crossing
		line += QStringLiteral( ", %1 sway draws" ).arg( st.swayDraws );
	if ( st.qAlphaDraws > 0 )  // lane VKSHADOW11: alpha-tested casters from the QAlpha queue drawn in the crossing
		line += QStringLiteral( ", %1 queued alpha draws" ).arg( st.qAlphaDraws );
	line += pool;
	said = line;
	qInfo().noquote() << line;
}

void objSay( bool wanted, const char * glWhy )
{
	static QString said;
	static double at = 0.0;
	const QString head = QStringLiteral( "vk obj: " );
	if ( !wanted ) {
		const QString line = head + QStringLiteral( "prepass on GL (%1)" ).arg( QString::fromUtf8( glWhy ? glWhy : "" ) );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const double now = nowMs();
	if ( now - at < 5000.0 && said.startsWith( head + QStringLiteral( "prepass on V" ) ) )
		return;
	at = now;
	const ObjStat st = takeObjStat();
	QString line;
	if ( st.runs > 0 )
		line = head + QStringLiteral( "prepass on Vulkan %1 frames (%2 commands, %3 two-sided; one crossing; %4 pipelines built in "
			"%5 ms; drawing thread %6 ms, max %7)" )
			.arg( st.runs ).arg( st.cmds ).arg( st.twoSided ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = head + QStringLiteral( "prepass on Vulkan wanted, 0 frames run" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( st.fails ).arg( QString::fromStdString( st.failWhy ) );
	said = line;
	qInfo().noquote() << line;
}

// lane VKFAR2: the air's integrate's route line, one a 5 s window while it is wanted on Vulkan
void fogSay( bool wanted, const char * glWhy )
{
	static QString said;
	static double at = 0.0;
	const QString head = QStringLiteral( "vk fog: " );
	if ( !wanted ) {
		const QString line = head + QStringLiteral( "integrate on GL (%1)" ).arg( QString::fromUtf8( glWhy ? glWhy : "" ) );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const double now = nowMs();
	if ( now - at < 5000.0 && said.startsWith( head + QStringLiteral( "integrate on V" ) ) )
		return;
	at = now;
	const FogStat st = takeFogStat();
	QString line;
	if ( st.runs > 0 )
		line = head + QStringLiteral( "integrate on Vulkan %1 crossings (%2 grid dispatches, the volume shared; "
			"%3 pipelines built in %4 ms; drawing thread %5 ms, max %6)" )
			.arg( st.runs ).arg( st.dispatches ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = head + QStringLiteral( "integrate on Vulkan wanted, 0 frames run" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( st.fails ).arg( QString::fromStdString( st.failWhy ) );
	said = line;
	qInfo().noquote() << line;
}

// lane VKFAR2 (row L8): rain / snow's route line, one a 5 s window while it is wanted on Vulkan
void precipSay( bool wanted, const char * glWhy )
{
	static QString said;
	static double at = 0.0;
	const QString head = QStringLiteral( "vk precip: " );
	if ( !wanted ) {
		const QString line = head + QStringLiteral( "runs on GL (%1)" ).arg( QString::fromUtf8( glWhy ? glWhy : "" ) );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const double now = nowMs();
	if ( now - at < 5000.0 && said.startsWith( head + QStringLiteral( "runs on V" ) ) )
		return;
	at = now;
	const FxStat st = takePrecipStat();
	QString line;
	if ( st.runs > 0 )
		line = head + QStringLiteral( "runs on Vulkan %1 (a record pass + instanced quads into the tone frame + stencil, one crossing "
			"a run; %2 pipelines built in %3 ms; %4 input copies; drawing thread %5 ms, max %6)" )
			.arg( st.runs ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 ).arg( st.copies )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = head + QStringLiteral( "runs on Vulkan wanted, 0 run" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 runs (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2; %3 packs on refused runs, 0 when the refusals come first)" )
			.arg( st.fails ).arg( QString::fromStdString( st.failWhy ) ).arg( st.refusedPacks );
	said = line;
	qInfo().noquote() << line;
}

bool frame( QWindow * w, const std::function<void()> & paint, QOpenGLContext * glCtx )
{
	twinCopyEpoch()++;  // lane VKFLIGHT13: a new frame: the twins copy their GL inputs again
	static QString said;
	static QSize baseSize;
	static double winAt = 0.0, winSum = 0.0, winMax = 0.0, winWait = 0.0, winState = 0.0, winBlit = 0.0, winGl = 0.0,
		winFlush = 0.0;
	static int winN = 0, winBusy = 0;
	static std::uint64_t builtSaid = 0;
	auto say = [&]( const QString & line ) {
		if ( line != said ) {
			said = line;
			qInfo().noquote() << "vk present:" << line;
		}
	};
	static QString routeSaid, viewWhy;
	static double sizeAt = 0.0;
	static bool viewLast = false, viewMade = false;
	static int winView = 0;
	auto sayRoute = [&]( const QString & line ) {
		if ( line != routeSaid ) {
			routeSaid = line;
			qInfo().noquote() << "vk post route:" << line;
		}
	};
	QString off;
	const bool on = wanted( off );
	if ( !on ) {
		if ( ch().child || viewMade ) {
			if ( glCtx && glCtx->isValid() )
				glCtx->makeCurrent( w );
			shutdown();
			viewMade = viewLast = false;
		}
		routeWord() = "gl swap";
		say( QStringLiteral( "off (%1): GL's SwapBuffers" ).arg( off ) );
		sayRoute( QStringLiteral( "gl swap (the Vulkan present is off): GL draws its back buffer" ) );
		return false;
	}
	const qreal dpr = w->devicePixelRatio();
	const QSize ds( int( w->width() * dpr + 0.5 ), int( w->height() * dpr + 0.5 ) );
	const bool nativeMode = ( glCtx == nullptr );
	const bool renderShot = wwEnvIsSet( "WW_RENDER_SHOT" ) || wwEnvIsSet( "WW_FRAME_SHOTS" );
	if ( ( !w->isExposed() && !( nativeMode && renderShot ) ) || ds.width() < 1 || ds.height() < 1 ) {
		if ( ch().swap )
			ch().rebuild = true;
		viewLast = false;
		return false;
	}
	if ( !baseSize.isValid() ) {
		// Wave 150B: first valid expose goes straight to Vulkan without skipping frame 1 or waiting 500 ms
		baseSize = ds;
		sizeAt = nowMs() - 1000.0;
	} else if ( ds != baseSize ) {
		baseSize = ds;
		sizeAt = ( renderShot || nativeMode ) ? ( nowMs() - 1000.0 ) : nowMs();
		if ( !renderShot && !nativeMode ) {
			viewLast = false;  // interactive resize: let GL fallback paint until size settles
			return false;
		}
	}
	if ( nativeMode ) {
		// Wave 150C: pure-Vulkan zero-GL path (no QOpenGLContext, no GL_EXT_memory_object / GL_EXT_semaphore)
		std::string vwhy;
		const int samples = std::max( w->format().samples(), 1 );
		if ( !viewBeginNative( ds.width(), ds.height(), samples, vwhy ) ) {
			say( QStringLiteral( "native view failed (%1)" ).arg( QString::fromStdString( vwhy ) ) );
			viewLast = false;
			return false;
		}
		viewMade = viewLast = true;
		viewWhy.clear();
		paint();
		std::string why;
		if ( !presentNative( reinterpret_cast<void *>( w->winId() ), ds.width(), ds.height(), wwVsyncOn(), why ) ) {
			say( QStringLiteral( "native present failed (%1)" ).arg( QString::fromStdString( why ) ) );
			return false;
		}
	} else {
		if ( !glCtx->makeCurrent( w ) ) {
			viewLast = false;
			return false;
		}
		/* round 10: the view on Vulkan once an interactive resize has held 500 ms (immediate on first expose & render shots) */
		QString viewOff;
		bool viewOn = viewWanted( viewOff );
		if ( viewOn && !renderShot && nowMs() - sizeAt < 500.0 ) {
			viewOn = false;
			viewOff = QStringLiteral( "the size is still moving" );
		}
		if ( !viewOn && viewMade && viewOff != QStringLiteral( "the size is still moving" ) ) {
			viewDrop();
			viewMade = false;
		}
		if ( viewOn ) {
			std::string vwhy;
			const int samples = std::max( glCtx->format().samples(), 1 );
			viewOn = viewBegin( ds.width(), ds.height(), samples, qtProc, vwhy );
			if ( viewOn )
				viewMade = true;
			else
				viewOff = QStringLiteral( "refused: %1" ).arg( QString::fromStdString( vwhy ) );
		}
		if ( !viewOn && viewLast )
			glCtx->functions()->glBindFramebuffer( GL_FRAMEBUFFER, 0 );
		viewLast = viewOn;
		viewWhy = viewOff;
		paint();
		std::string why;
		if ( !present( reinterpret_cast<void *>( w->winId() ), ds.width(), ds.height(), wwVsyncOn(), qtProc, why ) ) {
			say( QStringLiteral( "failed (%1): GL's SwapBuffers this frame" ).arg( QString::fromStdString( why ) ) );
			viewRescue();
			glCtx->swapBuffers( w );
			return true;
		}
	}
	routeWord() = last().view ? "vk view" : "vk present";
	winView += last().view ? 1 : 0;
	const Stat & st = last();
	if ( st.builds != builtSaid ) {
		builtSaid = st.builds;
		say( QStringLiteral( "swapchain %1x%2, mode %3, %4 images, own device on GL's GPU (build %5)" )
			.arg( st.w ).arg( st.h ).arg( QLatin1String( st.mode ) ).arg( st.images ).arg( st.builds ) );
	}
	winSum += st.ms;
	winWait += st.waitMs;
	winState += st.stateMs;
	winBlit += st.blitMs;
	winGl += st.glMs;
	winFlush += st.flushMs;
	winBusy += st.busy ? 1 : 0;
	winMax = std::max( winMax, st.ms );
	winN++;
	const double now = nowMs();
	if ( now - winAt >= 5000.0 ) {
		const Split sp = takeSplit();
		if ( winAt > 0.0 && winN > 0 ) {
			qInfo().noquote() << QStringLiteral( "vk present: %1 ms (max %2, slot wait %3), mode %4, %5 images, %6x%7, %8 frames, "
				"%9 slots, %10 reused while Vulkan still read them" )
				.arg( winSum / winN, 0, 'f', 3 ).arg( winMax, 0, 'f', 3 ).arg( winWait / winN, 0, 'f', 3 )
				.arg( QLatin1String( st.mode ) ).arg( st.images ).arg( st.w ).arg( st.h ).arg( winN ).arg( kSlots ).arg( winBusy );
			// the drawing thread's share by part, and the worker's (its ms are off the drawing thread)
			const double n = std::max( sp.n, 1 );
			const QString how = QStringLiteral( "%1, signal route %2" )
				.arg( st.view ? QStringLiteral( "view on Vulkan: no GL blit, the worker resolves (record)" )
					: st.dsa ? QStringLiteral( "named blit" ) : QStringLiteral( "bound blit" ) )
				.arg( st.sigWait ? QStringLiteral( "2 worker CPU wait, no GL signal" ) : st.sigWorker
					? QStringLiteral( "1 worker GL signal" ) : st.sigWhy.empty() ? QStringLiteral( "0 drawing thread GL signal" )
					: QStringLiteral( "0 drawing thread GL signal (%1)" ).arg( QString::fromStdString( st.sigWhy ) ) );
			qInfo().noquote() << QStringLiteral( "vk present split: drawing thread slot wait %1 + GL state %2 + blit %3 + %4 %5 + "
				"flush %6 ms (%7); worker %8 ms (max %9) = GL signal %10 + fence %11 + acquire %12 + record %13 + submit %14 + "
				"present %15, %16 frames, %17 failed%18" )
				.arg( winWait / winN, 0, 'f', 3 ).arg( winState / winN, 0, 'f', 3 ).arg( winBlit / winN, 0, 'f', 3 )
				.arg( st.sigWorker ? QLatin1String( "fence" ) : QLatin1String( "GL signal" ) ).arg( winGl / winN, 0, 'f', 3 )
				.arg( winFlush / winN, 0, 'f', 3 ).arg( how )
				.arg( sp.totalMs / n, 0, 'f', 3 ).arg( sp.maxMs, 0, 'f', 3 ).arg( sp.signalMs / n, 0, 'f', 3 )
				.arg( sp.fenceMs / n, 0, 'f', 3 )
				.arg( sp.acquireMs / n, 0, 'f', 3 ).arg( sp.recordMs / n, 0, 'f', 3 ).arg( sp.submitMs / n, 0, 'f', 3 )
				.arg( sp.presentMs / n, 0, 'f', 3 ).arg( sp.n ).arg( sp.failed )
				.arg( sp.failed ? QStringLiteral( " (last: %1)" ).arg( QString::fromStdString( sp.why ) ) : QString() );
			/* round 10: which route carried the frame, and what still runs on GL before it. The view on Vulkan is the
			 * step every later move stands on: the tone map's backdrop and depth are its images on the present device */
			const ViewStat vs = takeViewStat();
			/* round 11: the stages on the present device and the ones still on GL; each stage's red puts it back on GL
			 * (stage 1, the tone map: WW_VKVIEW_TONE_RED=1) */
			const ToneStat ts = takeToneStat();
			QString tone;
			if ( ts.runs > 0 ) {
				tone = QStringLiteral( "tone map on Vulkan %1 frames (a render pass of the present device into the view: %2 "
					"pipelines built in %3 ms, %4 MB frame + measure + LUT, drawing thread %5 ms, max %6)" )
					.arg( ts.runs ).arg( ts.pipelines ).arg( ts.buildMs, 0, 'f', 1 ).arg( ts.mb, 0, 'f', 1 )
					.arg( ts.cpuMs / ts.runs, 0, 'f', 3 ).arg( ts.maxMs, 0, 'f', 3 );
				// lane VKBLOOM1: the Fusion Shaders bloom and the exposure measure in the same command buffer
				tone += QStringLiteral( "; bloom in the pass %1 frames (%2), measure in the pass %3 frames (%4)" )
					.arg( ts.bloom )
					.arg( wwEnvInt( "WW_VKVIEW_BLOOM_RED" ) == 1 ? QStringLiteral( "red WW_VKVIEW_BLOOM_RED=1" )
						: ::tone().bloom.broken ? QString::fromStdString( ::tone().bloom.brokenWhy ) : QStringLiteral( "on" ) )
					.arg( ts.measure )
					.arg( wwEnvInt( "WW_IS_MEASURE_VK_RED" ) == 1 ? QStringLiteral( "red WW_IS_MEASURE_VK_RED=1" ) : QStringLiteral( "on" ) );
				if ( ts.gl > 0 )
					tone +=QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( ts.gl ).arg( QString::fromStdString( ts.glWhy ) );
				if ( ts.fails > 0 )
					tone += QStringLiteral( ", %1 refused (last: %2)" ).arg( ts.fails ).arg( QString::fromStdString( ts.failWhy ) );
			} else {
				tone = QStringLiteral( "tone map on GL (%1)" )
					.arg( wwEnvInt( "WW_VKVIEW_TONE_RED" ) == 1 ? QStringLiteral( "red WW_VKVIEW_TONE_RED=1" )
						: ts.fails > 0 ? QString::fromStdString( ts.failWhy )
						: ts.gl > 0 ? QString::fromStdString( ts.glWhy ) : QStringLiteral( "no HDR cell frame asked for it" ) );
			}
			// lane VKSHARE1: the keyed targets on the present device (the clouds' march + history: red WW_VKVIEW_CLOUD_RED=1)
			const SharedStat ss = takeSharedStat();
			QString shared = QStringLiteral( "%1 targets shared on the present device, %2 MB; %3 made, %4 dropped" )
				.arg( ss.live ).arg( ss.mb, 0, 'f', 1 ).arg( ss.made ).arg( ss.dropped );
			if ( ss.fails > 0 )
				shared += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( ss.fails ).arg( QString::fromStdString( ss.failWhy ) );
			if ( wwEnvInt( "WW_VKVIEW_CLOUD_RED" ) == 1 )
				shared += QStringLiteral( "; the clouds' own: red WW_VKVIEW_CLOUD_RED=1" );
			// lane VKSHARE1: the Modern temporal AA's vectors, resolve and copy-back (red WW_VKVIEW_TAA_RED=1)
			const TaaStat as = takeTaaStat();
			QString taa;
			if ( as.runs > 0 ) {
				taa = QStringLiteral( "TAA on Vulkan %1 frames (vectors + resolve + RCAS copy-back, one crossing: %2 pipelines built in "
					"%3 ms, drawing thread %4 ms, max %5; GL keeps the colour / depth blits and the lock clears)" )
					.arg( as.runs ).arg( as.pipelines ).arg( as.buildMs, 0, 'f', 1 ).arg( as.cpuMs / as.runs, 0, 'f', 3 )
					.arg( as.maxMs, 0, 'f', 3 );
				// lane VKPOST2: frames whose TAA crossing also carried the tone pass (GL's colour blit skipped)
				taa += QStringLiteral( "; tone + TAA in one crossing %1 frames, tone deferred %2, of those crossed alone %3 (%4)" )
					.arg( as.merged ).arg( ts.deferred ).arg( ts.flushed )
					.arg( ::tone().mergeRed ? QStringLiteral( "red WW_VKVIEW_MERGE_RED=1" ) : QStringLiteral( "merge on" ) );
				if ( as.gl > 0 )
					taa += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( as.gl ).arg( QString::fromStdString( as.glWhy ) );
				if ( as.fails > 0 )
					taa += QStringLiteral( ", %1 refused (last: %2)" ).arg( as.fails ).arg( QString::fromStdString( as.failWhy ) );
			} else {
				taa = QStringLiteral( "TAA on GL (%1%2)" )
					.arg( wwEnvInt( "WW_VKVIEW_TAA_RED" ) == 1 ? QStringLiteral( "red WW_VKVIEW_TAA_RED=1" )
						: as.fails > 0 ? QString::fromStdString( as.failWhy )
						: as.gl > 0 ? QString::fromStdString( as.glWhy ) : QStringLiteral( "the Modern TAA did not run" ) )
					.arg( as.gl > 0 ? QStringLiteral( ", %1 frames" ).arg( as.gl ) : QString() );
			}
			/* lane VKFLIGHT4: the QPainter overlay (F3 line, pass timers, labels, gizmo) painted into a CPU image and
			 * blended on Vulkan over the view (vkoverlay.inc); gl counts the frames painterTarget handed GL the view */
			const OverlayStat os = takeOverlayStat();
			QString ovRoute = QStringLiteral( "vk overlay: drawn %1, gl %2" ).arg( os.drawn ).arg( os.gl );
			if ( os.gl > 0 )
				ovRoute += QStringLiteral( " (last: %1)" ).arg( QString::fromStdString( os.glWhy ) );
			ovRoute += QStringLiteral( ", lost %1" ).arg( os.lost );
			if ( os.lost > 0 )
				ovRoute += QStringLiteral( " (last: %1)" ).arg( QString::fromStdString( os.lostWhy ) );
			ovRoute += QStringLiteral( ", refused %1" ).arg( os.refused );
			if ( os.refused > 0 )
				ovRoute += QStringLiteral( " (last: %1)" ).arg( QString::fromStdString( os.refusedWhy ) );
			ovRoute += QStringLiteral( ", empty %1, box %2x%3 max, scan %4 ms" ).arg( os.empty ).arg( os.boxW ).arg( os.boxH )
				.arg( os.scanMs, 0, 'f', 3 );
			if ( winView > 0 || os.drawn > 0 || os.gl > 0 )
				qInfo().noquote() << ovRoute;
			/* lane VKFLIGHT4: the GL guard, taken every window (empties it), said while the view ran on Vulkan; ready =
			 * 0 draws, 0 passes. It counts the routes' OnGl calls, not PassTime zones (countDraw also counts Vulkan draws) */
			{
				long long gN = 0;
				int gM = 0;
				const std::string gLine = glGuardTake( &gN, &gM );
				if ( winView > 0 )
					qInfo().noquote() << QString::fromStdString( gLine );
			}
			if ( winView > 0 ) {
				routeSaid.clear();  // one a window while it runs
				sayRoute( QStringLiteral( "vk view, %1 of %2 frames: GL draws the view into the present device's images (%3x%4 "
					"MS%5 RGBA8 + D24S8, %6 views, %7 MB, made in %8 ms), the worker resolves on Vulkan (no GL blit: drawing "
					"thread present %9 ms); %10 views still read when GL wanted them (wait %11 ms); bakert hop none (the view is "
					"made on the present device); %12; shared (%13); still on GL into the view: the tone when the fog bloom drew on GL "
					"(and the Fusion Shaders bloom's mode 3 under WW_VKVIEW_BLOOM_RED=1), the editor overlays "
					"(paintEditorOverlays, drawOverlays); the QPainter overlay: %14; %15" )
					.arg( winView ).arg( winN ).arg( vs.w ).arg( vs.h ).arg( vs.samples ).arg( vs.views ).arg( vs.mb, 0, 'f', 1 )
					.arg( vs.makeMs, 0, 'f', 1 ).arg( winSum / winN, 0, 'f', 3 ).arg( vs.busy ).arg( vs.waitMs, 0, 'f', 3 )
					.arg( tone ).arg( shared ).arg( ovRoute ).arg( taa ) );
			} else {
				sayRoute( QStringLiteral( "vk present (old route: GL draws its back buffer, GL blits it into the slot; view on "
					"Vulkan off: %1)" ).arg( viewWhy ) );
			}
		}
		winView = 0;
		winAt = now;
		winSum = winMax = winWait = winState = winBlit = winGl = winFlush = 0.0;
		winBusy = 0;
		winN = 0;
	}
	return true;
}

}  // namespace WwVkPresent
#endif

#include "features/vkframe/vkwater.inc"  // lane VKWATER1: the water's route and census (row G5)
#include "features/vkframe/vkfarground.inc"  // lane VKFAR3: the far ground's ring-0 terrain (row G3)
#include "features/vkframe/vkfarlodrt.inc"  // lane VKFAR26: the far LOD rings' RT GI twins (fxWork kinds 21 / 22)
#include "features/vkframe/vkfargroundrt.inc"  // lane VKGROUND11: the far ground's RT GI twins (fxWork kinds 23 / 24)
#include "features/vkframe/vkunder.inc"  // lane VKWATER4 (L7): the underwater fog on the view
#include "features/vkframe/vktaareactive.inc"  // lane VKFAR7: the TAA mask's reactive pass (taainputs.cpp pass 4)
#include "features/vkframe/vklamp.inc"  // lane VKLAMP1: the lamps' plain shadow cubes (celllamps.cpp)
#include "features/vkframe/vkobjvel.inc"  // lane VKOBJ12: the TAA inputs' step 3 (taa_objvel) on the view
#include "features/vkframe/vkcamvel.inc"  // lane VKOBJ18: the TAA inputs' step 2 (game_taa_mv, the camera's vectors) on the view
#include "features/vkframe/vkbolt.inc"  // lane VKOBJ15: the lightning strips' preview (census row 146)
#include "features/vkframe/vkcloudshadow.inc"  // lane VKCLOUD3: the cloud shadow map's build (cloudshadow.cpp)
#include "features/vkframe/vkcloudmap.inc"  // lane VKCLOUD4: the cloud map's build (cloudmap.cpp)
#include "features/vkframe/vkdepthmax.inc"  // lane VKSMALL2: the frame's farthest depth (cellhdr.cpp depthMaxMake)
#include "features/vkframe/vkvrs.inc"  // lane VKSMALL3: the shading rate images (cellvrs.cpp wwCellVrsBuild)
#include "features/vkframe/vkfxres.inc"  // lane VKSMALL5: the soft-effect layer (cellfxres.cpp wwCellFxResDraw)
#include "features/vkframe/vkreflrelight.inc"  // lane VKFAR19: the reflection probe relight into the shared atlas
#include "features/vkframe/vkreflcapture.inc"  // lane VKFAR22: the reflection probes' G-buffer capture into the shared cubes
#include "features/vkframe/vkaodecal.inc"  // lane VKAO3: the baked AO decals (cellaodecalgl.cpp)
#include "features/vkframe/vkvolmask.inc"  // lane VKAO4: the GI volume mask (ao.cpp giVolMaskPass)
#include "features/vkframe/vkairinject.inc"  // lane VKAIR5: the air inject's stage 0 (cellvolair.cpp vaPassInner)
#include "features/vkframe/vkfgpaint.inc"  // lane VKGROUND7: the far ground's cached-page paint (cellfarground.cpp paintJobs)
#include "features/vkframe/vkairtemporal.inc"  // lane VKAIR14: the air inject's stage 1, the temporal reader (cellvolair.cpp vaPassInner)
#include "features/vkframe/vkairlamp.inc"  // lane VKAIR16: the air's stage 4, the lamp volume's walk (cellvolair.cpp vaPassInner)
#include "features/vkframe/vkedovl.inc"    // Wave 150B: pure-Vulkan 3D editor overlays (lines, points, alpha tris)
#include "features/vkframe/vkpick.inc"     // Wave 150B.2: pure-Vulkan R32_UINT picking (blocks, tris, verts, nodes, Havok)
#include "features/vkframe/vkobjmesh.inc"  // Wave 150C: pure-Vulkan 1.2 direct asset & scene renderer
#include "features/vkframe/vkpathtrace.inc"  // Wave 163C + 164C: progressive Vulkan 1.2 VK_KHR_ray_query path tracer

namespace
{

struct PtHostState
{
	bool triedInit = false;
	bool ready = false;
	std::uint64_t sceneHash = 0;

	// 1x RGBA8 storage+sampled intermediate image so Path Tracing works on BOTH 1x AND MSAA 4x ViewSlot targets
	VkImage outImg = VK_NULL_HANDLE;
	VkDeviceMemory outMem = VK_NULL_HANDLE;
	VkImageView outView = VK_NULL_HANDLE;
	int outW = 0, outH = 0;

	// Dedicated 1-set descriptor pool reusing taa().pdsl + taa().rcasPipe (sharpness=0 = exact 1:1 MSAA blit!)
	VkDescriptorPool blitPool = VK_NULL_HANDLE;
	VkDescriptorSet blitSet = VK_NULL_HANDLE;
	VkImageView blitBoundView = VK_NULL_HANDLE;

	// Dedicated one-shot command buffer + fence on the Vulkan worker thread
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
};

PtHostState & ptHost()
{
	static PtHostState * p = new PtHostState;
	return *p;
}

void ptHostDropOut( PtHostState & P )
{
	Vk & v = vk();
	if ( v.dev ) {
		if ( P.outView ) v.vkDestroyImageView( v.dev, P.outView, nullptr );
		if ( P.outImg )  v.vkDestroyImage( v.dev, P.outImg, nullptr );
		if ( P.outMem )  v.vkFreeMemory( v.dev, P.outMem, nullptr );
	}
	P.outView = VK_NULL_HANDLE;
	P.outImg = VK_NULL_HANDLE;
	P.outMem = VK_NULL_HANDLE;
	P.outW = P.outH = 0;
	P.blitBoundView = VK_NULL_HANDLE;
}

bool ptHostEnsureInitWorker( void *, std::string & why )
{
	PtHostState & P = ptHost();
	if ( P.ready && WwVkPathTrace::isAvailable() )
		return true;
	Vk & v = vk();
	if ( !v.ok || !v.dev ) {
		why = "Vulkan device not initialized";
		return false;
	}
	if ( !v.rt ) {
		why = "VK_KHR_ray_query / VK_KHR_acceleration_structure not available on this GPU";
		return false;
	}
	P.triedInit = true;
	WwVkPathTrace::DeviceHandles dh {};
	dh.phys = v.phys;
	dh.dev = v.dev;
	dh.queue = v.queue;
	dh.pool = v.pool;
	dh.getDeviceProcAddr = v.vkGetDeviceProcAddr;
	dh.memProps = v.mem;
	dh.scratchAlign = v.scratchAlign;
	dh.rtSupported = v.rt;
	if ( !WwVkPathTrace::init( dh, why ) ) {
		P.ready = false;
		return false;
	}
	if ( !P.cmd ) {
		VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
		cai.commandPool = v.pool;
		cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		cai.commandBufferCount = 1;
		if ( v.vkAllocateCommandBuffers( v.dev, &cai, &P.cmd ) != VK_SUCCESS ) {
			why = "vkAllocateCommandBuffers (path trace host) failed";
			return false;
		}
	}
	if ( !P.fence ) {
		VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		if ( v.vkCreateFence( v.dev, &fi, nullptr, &P.fence ) != VK_SUCCESS ) {
			why = "vkCreateFence (path trace host) failed";
			return false;
		}
	}
	P.ready = true;
	return true;
}

struct PtSetSceneArg
{
	std::uint64_t sceneHash = 0;
	const WwVkPresent::PathTraceMesh * meshes = nullptr;
	std::size_t count = 0;
};

bool ptHostSetSceneWorker( void * raw, std::string & why )
{
	auto * arg = static_cast<PtSetSceneArg *>( raw );
	if ( !ptHostEnsureInitWorker( nullptr, why ) )
		return false;
	PtHostState & P = ptHost();
	if ( arg->sceneHash != 0 && P.sceneHash == arg->sceneHash && WwVkPathTrace::stats().hasScene )
		return true;

	std::vector<WwVkPathTrace::SceneMesh> conv;
	conv.reserve( arg->count );
	for ( std::size_t i = 0; i < arg->count; i++ ) {
		const WwVkPresent::PathTraceMesh & src = arg->meshes[i];
		WwVkPathTrace::SceneMesh dst {};
		dst.mesh.verts = src.verts;
		dst.mesh.norms = src.norms;
		dst.mesh.tangents = src.tangents;
		dst.mesh.bitangents = src.bitangents;
		dst.mesh.colors = src.colors;
		dst.mesh.uv0 = src.uv0;
		dst.mesh.vertCount = src.vertCount;
		dst.mesh.indices = src.indices;
		dst.mesh.indices32 = src.indices32;
		dst.mesh.indexCount = src.indexCount;
		dst.hasTransform = src.hasTransform;
		std::memcpy( dst.transform, src.transform, sizeof( dst.transform ) );
		std::memcpy( dst.mat.baseColor, src.mat.baseColor, sizeof( dst.mat.baseColor ) );
		dst.mat.opacity = src.mat.opacity;
		std::memcpy( dst.mat.emissive, src.mat.emissive, sizeof( dst.mat.emissive ) );
		dst.mat.roughness = src.mat.roughness;
		dst.mat.metallic = src.mat.metallic;
		dst.mat.specWeight = src.mat.specWeight;
		dst.mat.ior = src.mat.ior;
		std::memcpy( dst.mat.specTint, src.mat.specTint, sizeof( dst.mat.specTint ) );
		dst.mat.normalStrength = src.mat.normalStrength;
		dst.mat.uvScale[0] = src.mat.uvScale[0];
		dst.mat.uvScale[1] = src.mat.uvScale[1];
		dst.mat.uvOffset[0] = src.mat.uvOffset[0];
		dst.mat.uvOffset[1] = src.mat.uvOffset[1];
		dst.mat.ao = src.mat.ao;
		dst.mat.alphaThreshold = src.mat.alphaThreshold;
		dst.mat.v7Swizzle = src.mat.v7Swizzle;
		dst.mat.specularIorMax = src.mat.specularIorMax;
		std::memcpy( dst.mat.v7Routing0, src.mat.v7Routing0, sizeof( dst.mat.v7Routing0 ) );
		std::memcpy( dst.mat.v7Routing1, src.mat.v7Routing1, sizeof( dst.mat.v7Routing1 ) );
		std::memcpy( dst.mat.coatParams, src.mat.coatParams, sizeof( dst.mat.coatParams ) );
		std::memcpy( dst.mat.coatColor, src.mat.coatColor, sizeof( dst.mat.coatColor ) );
		dst.mat.baseWeight = src.mat.baseWeight;
		std::memcpy( dst.mat.fuzzColor, src.mat.fuzzColor, sizeof( dst.mat.fuzzColor ) );
		dst.mat.fuzzWeight = src.mat.fuzzWeight;
		dst.mat.flags = src.mat.flags;
		dst.mat.baseTexView = src.mat.baseTexHandle ? directTexViewOf( src.mat.baseTexHandle ) : VK_NULL_HANDLE;
		dst.mat.rmaosTexView = src.mat.rmaosTexHandle ? directTexViewOf( src.mat.rmaosTexHandle ) : VK_NULL_HANDLE;
		dst.mat.normalTexView = src.mat.normalTexHandle ? directTexViewOf( src.mat.normalTexHandle ) : VK_NULL_HANDLE;
		dst.mat.emissiveTexView = src.mat.emissiveTexHandle ? directTexViewOf( src.mat.emissiveTexHandle ) : VK_NULL_HANDLE;
		dst.mat.extraTex4View = src.mat.extraTex4Handle ? directTexViewOf( src.mat.extraTex4Handle ) : VK_NULL_HANDLE;
		dst.mat.extraTex5View = src.mat.extraTex5Handle ? directTexViewOf( src.mat.extraTex5Handle ) : VK_NULL_HANDLE;
		conv.push_back( dst );
	}
	if ( !WwVkPathTrace::setScene( conv.data(), conv.size(), why ) ) {
		P.sceneHash = 0;
		return false;
	}
	P.sceneHash = arg->sceneHash;
	return true;
}

bool ptHostDrawWorker( void * raw, std::string & why )
{
	const auto * frame = static_cast<const WwVkPresent::PathTraceFrame *>( raw );
	if ( !ptHostEnsureInitWorker( nullptr, why ) )
		return false;
	Vk & v = vk();
	View & V = view();
	PtHostState & P = ptHost();
	if ( V.cur < 0 || V.cur >= kViewSlots || V.w <= 0 || V.h <= 0 || !V.slot[V.cur].color ) {
		why = "directPathTraceDraw: no active Vulkan view slot";
		return false;
	}
	const int w = V.w;
	const int h = V.h;

	// Ensure 1x RGBA8 storage+sampled intermediate image matches current view size
	if ( !P.outImg || P.outW != w || P.outH != h ) {
		v.vkDeviceWaitIdle( v.dev );
		ptHostDropOut( P );
		double dummyMb = 0.0;
		if ( !makeImageNative( P.outImg, P.outMem, VK_FORMAT_R8G8B8A8_UNORM, 1, w, h, false, dummyMb, why ) )
			return false;
		P.outView = imageView( P.outImg, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT );
		if ( !P.outView ) {
			ptHostDropOut( P );
			why = "vkCreateImageView (path trace out) failed";
			return false;
		}
		P.outW = w;
		P.outH = h;
	}

	const int splitX = std::max( 0, std::min( frame->splitStartX, w ) );
	const bool needPassBlit = ( V.samples > 1 || splitX > 0 );
	if ( needPassBlit ) {
		if ( !taaStatic( why ) || !taaPipes( V.samples, why ) || !taaFbs( why ) )
			return false;
		Taa & A = taa();
		if ( !P.blitPool ) {
			const VkDescriptorPoolSize ps[3] = {
				{ VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5 },
				{ VK_DESCRIPTOR_TYPE_SAMPLER,       2 },
				{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 }
			};
			VkDescriptorPoolCreateInfo pci { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
			pci.maxSets = 1;
			pci.poolSizeCount = 3;
			pci.pPoolSizes = ps;
			if ( v.vkCreateDescriptorPool( v.dev, &pci, nullptr, &P.blitPool ) != VK_SUCCESS ) {
				why = "vkCreateDescriptorPool (path trace blit) failed";
				return false;
			}
			VkDescriptorSetAllocateInfo dai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
			dai.descriptorPool = P.blitPool;
			dai.descriptorSetCount = 1;
			dai.pSetLayouts = &A.pdsl;
			if ( v.vkAllocateDescriptorSets( v.dev, &dai, &P.blitSet ) != VK_SUCCESS ) {
				why = "vkAllocateDescriptorSets (path trace blit) failed";
				return false;
			}
		}
		if ( P.blitBoundView != P.outView ) {
			VkDescriptorImageInfo imgs[8] {};
			VkWriteDescriptorSet ws[8] {};
			for ( std::uint32_t k = 0; k < 8; k++ ) {
				ws[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				ws[k].dstSet = P.blitSet;
				ws[k].dstBinding = k;
				ws[k].descriptorCount = 1;
				ws[k].pImageInfo = &imgs[k];
				if ( k < 5 ) {
					ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					imgs[k] = { VK_NULL_HANDLE, P.outView, VK_IMAGE_LAYOUT_GENERAL };
				} else if ( k < 7 ) {
					ws[k].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
					imgs[k] = { k == 5 ? A.linear : A.point, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
				} else {
					ws[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
					imgs[k] = { VK_NULL_HANDLE, P.outView, VK_IMAGE_LAYOUT_GENERAL };
				}
			}
			v.vkUpdateDescriptorSets( v.dev, 8, ws, 0, nullptr );
			P.blitBoundView = P.outView;
		}
	}

	WwVkPathTrace::CamParams cam {};
	std::memcpy( cam.pos,     frame->camPos,     sizeof( cam.pos ) );
	std::memcpy( cam.forward, frame->camForward, sizeof( cam.forward ) );
	std::memcpy( cam.right,   frame->camRight,   sizeof( cam.right ) );
	std::memcpy( cam.up,      frame->camUp,      sizeof( cam.up ) );
	cam.exposure = frame->exposure;
	cam.tonemapMode = frame->tonemapMode;

	WwVkPathTrace::SkyParams sky {};
	std::memcpy( sky.sunDir,      frame->sunDir,      sizeof( sky.sunDir ) );
	sky.sunIntensity = frame->sunIntensity;
	std::memcpy( sky.sunColor,    frame->sunColor,    sizeof( sky.sunColor ) );
	std::memcpy( sky.skyZenith,   frame->skyZenith,   sizeof( sky.skyZenith ) );
	sky.envExposure = frame->envExposure;
	std::memcpy( sky.skyHorizon,  frame->skyHorizon,  sizeof( sky.skyHorizon ) );
	std::memcpy( sky.groundColor, frame->groundColor, sizeof( sky.groundColor ) );

	v.vkResetFences( v.dev, 1, &P.fence );
	v.vkResetCommandBuffer( P.cmd, 0 );
	VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	if ( v.vkBeginCommandBuffer( P.cmd, &bi ) != VK_SUCCESS ) {
		why = "vkBeginCommandBuffer (path trace) failed";
		return false;
	}

	// 1. Dispatch Vulkan 1.2 VK_KHR_ray_query progressive path tracer into P.outImg
	if ( !WwVkPathTrace::traceFrameWithView( P.cmd, P.outImg, P.outView,
			std::uint32_t( w ), std::uint32_t( h ),
			VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
			cam, frame->bounces, frame->spp, sky, why ) )
	{
		v.vkEndCommandBuffer( P.cmd );
		return false;
	}

	ViewSlot & vsl = V.slot[V.cur];

	// 2. When full-screen Path Traced (no preceding directDraw), clear Reverse-Z depth so edOvlFlush overlays draw cleanly
	if ( splitX <= 0 && vsl.ds ) {
		const VkClearDepthStencilValue clrDs { 0.0f, 0u };
		const VkImageSubresourceRange dsRange { VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1 };
		v.vkCmdClearDepthStencilImage( P.cmd, vsl.ds, VK_IMAGE_LAYOUT_GENERAL, &clrDs, 1, &dsRange );
	}

	// 3. Composite P.outImg into active ViewSlot::color (fast copy for 1x full-screen; MSAA/split fullscreen pass otherwise)
	if ( !needPassBlit ) {
		VkImageMemoryBarrier b2[2] {};
		b2[0].sType = b2[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
		b2[0].oldLayout = b2[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b2[1].oldLayout = b2[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b2[0].srcQueueFamilyIndex = b2[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b2[1].srcQueueFamilyIndex = b2[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b2[0].image = P.outImg;
		b2[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b2[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		b2[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		b2[1].image = vsl.color;
		b2[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		b2[1].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		b2[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( P.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b2 );

		VkImageCopy cp {};
		cp.srcSubresource = cp.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
		cp.extent = { std::uint32_t( w ), std::uint32_t( h ), 1u };
		v.vkCmdCopyImage( P.cmd, P.outImg, VK_IMAGE_LAYOUT_GENERAL, vsl.color, VK_IMAGE_LAYOUT_GENERAL, 1, &cp );

		VkMemoryBarrier mbPost { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mbPost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		mbPost.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		v.vkCmdPipelineBarrier( P.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			0, 1, &mbPost, 0, nullptr, 0, nullptr );
	} else if ( splitX < w ) {
		Taa & A = taa();
		VkMemoryBarrier mbPre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		mbPre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		mbPre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		v.vkCmdPipelineBarrier( P.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
			0, 1, &mbPre, 0, nullptr, 0, nullptr );

		VkRenderPassBeginInfo rbi { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
		rbi.renderPass = A.pass;
		rbi.framebuffer = A.fb[V.cur];
		rbi.renderArea = { { 0, 0 }, { std::uint32_t( w ), std::uint32_t( h ) } };
		v.vkCmdBeginRenderPass( P.cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE );
		const VkViewport vp { 0.0f, 0.0f, float( w ), float( h ), 0.0f, 1.0f };
		const VkRect2D sc { { splitX, 0 }, { std::uint32_t( w - splitX ), std::uint32_t( h ) } };
		v.vkCmdSetViewport( P.cmd, 0, 1, &vp );
		v.vkCmdSetScissor( P.cmd, 0, 1, &sc );
		v.vkCmdBindPipeline( P.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, A.rcasPipe );
		v.vkCmdBindDescriptorSets( P.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, A.playout, 0, 1, &P.blitSet, 0, nullptr );
		WwVkPresent::PfxJob passthrough {}; // sharpness = 0.0, rcasLinear = 0 -> exact 1:1 passthrough copy
		v.vkCmdPushConstants( P.cmd, A.playout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
			0, std::uint32_t( sizeof( passthrough ) ), &passthrough );
		v.vkCmdDraw( P.cmd, 3, 1, 0, 0 );
		v.vkCmdEndRenderPass( P.cmd );
	}

	if ( v.vkEndCommandBuffer( P.cmd ) != VK_SUCCESS ) {
		why = "vkEndCommandBuffer (path trace) failed";
		return false;
	}
	VkSubmitInfo si { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	si.commandBufferCount = 1;
	si.pCommandBuffers = &P.cmd;
	if ( v.vkQueueSubmit( v.queue, 1, &si, P.fence ) != VK_SUCCESS ) {
		why = "vkQueueSubmit (path trace) failed";
		return false;
	}
	v.vkWaitForFences( v.dev, 1, &P.fence, VK_TRUE, UINT64_MAX );
	return true;
}

bool ptHostDropWorker( void *, std::string & )
{
	Vk & v = vk();
	PtHostState & P = ptHost();
	if ( v.dev )
		v.vkDeviceWaitIdle( v.dev );
	WwVkPathTrace::shutdown();
	ptHostDropOut( P );
	if ( v.dev ) {
		if ( P.blitPool ) v.vkDestroyDescriptorPool( v.dev, P.blitPool, nullptr );
		if ( P.fence )    v.vkDestroyFence( v.dev, P.fence, nullptr );
		if ( P.cmd )      v.vkFreeCommandBuffers( v.dev, v.pool, 1, &P.cmd );
	}
	P.blitPool = VK_NULL_HANDLE;
	P.blitSet = VK_NULL_HANDLE;
	P.fence = VK_NULL_HANDLE;
	P.cmd = VK_NULL_HANDLE;
	P.sceneHash = 0;
	P.ready = false;
	P.triedInit = false;
	return true;
}

} // namespace

namespace WwVkPresent
{

bool directPathTraceAvailable()
{
	std::string why;
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	return vk().ok && vk().rt;
}

bool directPathTraceSetScene( std::uint64_t sceneHash, const PathTraceMesh * meshes, std::size_t meshCount, std::string & why )
{
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	if ( !vk().rt ) {
		why = "VK_KHR_ray_query not available";
		return false;
	}
	if ( sceneHash != 0 && ptHost().ready && ptHost().sceneHash == sceneHash && WwVkPathTrace::stats().hasScene )
		return true;
	PtSetSceneArg arg { sceneHash, meshes, meshCount };
	return onWorker( ptHostSetSceneWorker, &arg, why );
}

void directPathTraceReset()
{
	WwVkPathTrace::resetAccum();
}

std::uint32_t directPathTraceFrames()
{
	return WwVkPathTrace::accumFrames();
}

bool directPathTraceDraw( const PathTraceFrame & frame, std::string & why )
{
	if ( !vk().dev && !makeDevice( why, true ) )
		return false;
	if ( !vk().rt ) {
		why = "VK_KHR_ray_query not available";
		return false;
	}
	PathTraceFrame copy = frame;
	return onWorker( ptHostDrawWorker, &copy, why );
}

void directPathTraceFree()
{
	if ( !ptHost().triedInit && !ptHost().ready && !ptHost().outImg && !ptHost().blitPool )
		return;
	std::string why;
	if ( vk().dev )
		onWorker( ptHostDropWorker, nullptr, why );
}

} // namespace WwVkPresent
