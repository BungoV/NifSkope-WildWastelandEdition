#pragma once

/* Wave 150B.2: Pure-Vulkan 1.2 offscreen R32_UINT object/triangle/vertex/node picking.
 * Renders directly from CPU float3 vertex / uint16 index arrays into a persistent R32_UINT + D32_SFLOAT
 * target with a 1x1 scissor at the cursor pixel and reads back 4 bytes via vkCmdCopyImageToBuffer.
 * Zero OpenGL, zero QOpenGLFramebufferObject, works headless too. */

#include <cstddef>
#include <cstdint>
#include <string>

namespace WwVkPresent
{

struct PickMesh
{
	const float * verts = nullptr;       // tightly packed float3 (x, y, z)
	std::size_t vertCount = 0;
	const std::uint16_t * idx = nullptr; // triangles (3 * triCount), null for points
	std::size_t indexCount = 0;
	float mvp[16] = {};                  // column-major GL Proj * View * Model
	std::uint32_t baseId = 0;
	bool triMode = false;                // tris: (baseId & 0x7FFF) | (SV_PrimitiveID << 15); points: baseId + SV_VertexID
	bool points = false;                 // true: POINT_LIST, false: TRIANGLE_LIST
	float pointSize = 6.0f;
};

bool pickBegin( int w, int h, int px, int py, std::string & why );
void pickDraw( const PickMesh & m );
bool pickFinish( std::int32_t & outId, std::string & why );
void pickFree();

}  // namespace WwVkPresent
