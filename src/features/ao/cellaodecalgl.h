/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef CELLAODECALGL_H
#define CELLAODECALGL_H

/* Draws the baked AO decal copies into a full-size R32F multiplier target after the AO opaque pass;
 * cellGiE multiplies the probe term by it. WW_CELL_AODECAL_RED=add, WW_CELL_AODECAL_DUMP=<file>: debug switches. */

#include <QString>

#include <cstdint>
#include <memory>

class Scene;
struct AoDecalSet;

//! the cell document's decal copies (null: none); the relight that built the copy-free grid publishes them
void wwCellAoDecalPublish( const void * nif, std::shared_ptr<const AoDecalSet> set );
bool wwCellAoDecalHas( const void * nif );
//! the document has decal copies AND the AO decals row is on (the shared opaque pass is then needed)
bool wwCellAoDecalWanted( const void * nif );
/*! called by wwCellAoPass after the opaque pass, its framebuffer still bound: gbufTex (view normal, linear depth),
 *  depthRb (its depth-stencil), W x H. Returns the R32F target's texture, 0 when no decal ran this frame. Lane VKAO3: depthTex,
 *  depthRb is the AO pass's shared texture (format depthFmt, sharedTarget key depthKey): the pass may run on the present device. */
unsigned wwCellAoDecalRun( Scene * scene, unsigned gbufTex, unsigned depthRb, int W, int H, bool depthTex = false, unsigned depthFmt = 0,
	std::uintptr_t depthKey = 0 );
//! Native Vulkan (Wave 150D.3A): zero-GL AO decal pass; returns R32F target sharedTarget key (0 if none).
std::uintptr_t wwCellAoDecalRunNative( Scene * scene, std::uintptr_t gbufKey, std::uintptr_t depthKey, int W, int H );
std::uintptr_t wwCellAoDecalNativeKey();
QString wwCellAoDecalEcho();

#endif // CELLAODECALGL_H
