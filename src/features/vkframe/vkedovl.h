#pragma once

/* Wave 150B: Pure-Vulkan 3D editor overlay batch renderer (lines, points, translucent triangles)
 * over the active Vulkan view slot (view().slot[view().cur]), using vkframe_edovl_{vs,ps}_spv. */

#include <cstddef>
#include <cstdint>
#include <string>

namespace WwVkPresent
{

struct EdOvlVert
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	std::uint32_t rgba = 0xFFFFFFFFu;
};
static_assert( sizeof( EdOvlVert ) == 16, "EdOvlVert matches edovl_vs 16-byte vertex stride" );

enum EdOvlKind : int
{
	EdOvlLinesDepth = 0,
	EdOvlLinesXray = 1,
	EdOvlPointsDepth = 2,
	EdOvlPointsXray = 3,
	EdOvlTrisAlpha = 4,
	EdOvlKinds = 5
};

//! Start a 3D overlay batch for the current frame with GL column-major MVP and point size in pixels.
void edOvlBegin( const float mvp[16], float pointSize = 4.0f );
//! Change the active point size (in pixels) for subsequent EdOvlPoints* pushes in the current batch.
void edOvlSetPointSize( float pointSize );
//! Track X-ray (depth-test off / ALWAYS) state for subsequent overlay draws without querying GL.
void edOvlSetXray( bool xray );
bool edOvlGetXray();
//! Enable/disable depth bias (polygon offset) for subsequent EdOvlTrisAlpha pushes in the current batch.
void edOvlSetDepthBias( bool bias );
//! Append vertices to one of the 5 overlay primitive queues (depth/xray lines, depth/xray points, alpha tris).
void edOvlPush( EdOvlKind kind, const EdOvlVert * verts, std::size_t count );
//! Append filled object triangles to render as a Blender-style GPU stencil silhouette outline (width in pixels).
void edOvlPushOutline( const EdOvlVert * verts, std::size_t count, float widthPx = 2.0f );
//! Record and submit all queued batches onto the current Vulkan view slot on the present worker.
bool edOvlFlush( std::string & why );
//! Release all Vulkan resources held by the 3D editor overlay module (called on shutdown / dropView).
void edOvlFree();

}  // namespace WwVkPresent
