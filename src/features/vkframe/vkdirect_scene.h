#pragma once

/* Wave 150C.2: Pure-Vulkan 1.2 Full Fallout 4 Single-NIF / .BTO Scene Bridge (zero OpenGL, zero QOpenGLContext).
 * Supports .bgsm/.bgem/.pbrm (embedded & external), all alpha/blend/depth/decal/X-ray modes, skinning & morphs,
 * particles & particle generators (twin 18), procedural lightning (twin 19), skybox (twin 17), and vkedovl overlays. */

#include "gl/glcontext.hpp"

#include <string>

class GLView;
class Scene;
class Matrix4;
class Vector3;

//! Paint `scene` directly onto the active Vulkan view slot with zero OpenGL calls.
bool wwVkDirectPaintScene( GLView * directView, Scene * scene, const Matrix4 & proj, const Matrix4 & viewMat,
	const Vector3 & viewPos, const float clearRgba[4],
	const NifSkopeOpenGLContext::GlobalUniforms & globalUbo, std::string & why );

//! Clear CPU-side path->texture handle memoization (call on shutdown / directFree / model change).
void wwVkDirectSceneClearCache();
