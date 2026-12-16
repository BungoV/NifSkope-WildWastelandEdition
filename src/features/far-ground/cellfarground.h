#ifndef WW_CELLFARGROUND_H
#define WW_CELLFARGROUND_H

/* lane FARDRAW1 (bungo 10-26): the far ring 0's ground, drawn live per pixel from the bake's .lodl weights (the
 * splat) with the .lodg/.lodd decals on top, instead of the baked sheet. Two decal options behind one Show-menu row:
 *   Baked                   -- the baked sheet, as before (the default; the twin programs are never chosen)
 *   Live, shader decals     -- each pixel looks its decals up in a 512-unit bin list (fo4_cellfgl / fo4_cellcsmfgl)
 *   Live, cached pages      -- lane FARPAGES1: the layers + decals painted once into a BC1 page a cell, in two pools by
 *                              distance; a few pages a frame, nearest first; a cell with no page shows the sheet and fades
 *                              to its page (fo4_cellfgp / fo4_cellcsmfgp). "Far ground pages" Low/Medium/High = near/far
 *                              sides 256/128, 512/256, 1024/512 px a cell, near split k = 2, 1, 0.5 screen pixels a texel.
 * Pins WW_CELL_FARGROUND=baked|lookup|cached, WW_CELL_FARGROUND_QUALITY=low|medium|high (ultra reads as high); red
 * WW_CELL_FARGROUND_RED=nodecals (no decals) | baked (the twins never chosen) | oldpages (FARDRAW1's decal-only pages
 * over the live splat, fo4_cellfgc) | nocompress (RGBA8 pools), all live; nostream (a streamed open prepares
 * nothing) is read at the far append (a cell open or a far rebuild).
 * Not covered: normals stay the sheet's, no .loda AO, the PBR route keeps the sheet. Streamed opens (VKFAR14): uncut,
 * every ring-0 cell, crossings only hide and show the shapes (cellfgcut.h). */

#include "gl/glcontext.hpp"

#include <QString>
#include <QStringList>

class EsmWorld;
class Scene;

namespace CellFarGround
{
int mode();				// 0 baked, 1 lookup, 2 cached
void setMode( int m );
bool modePinned();
int quality();			// 0..2
void setQuality( int q );
bool qualityPinned();

//! At the far field's append, after ring 0's terrain: blocks [blockFirst, blockLast) are its shapes, the ring
//! rect and its cut in cells. Reads the grid and the decal records (CPU); pictures load on first use.
//! uncut (a streamed open): every cell drawn, the cut only centres the cached pages.
void prepare( const void * nif, const EsmWorld & world, const QString & lodlPath, int blockFirst, int blockLast,
	int rx0, int ry0, int rx1, int ry1, int cx0, int cy0, int cx1, int cy1, bool uncut, QStringList * notes );
void forget( const void * nif );
//! The twin a ring-0 shape draws with: 0 none (the baked sheet), 1 lookup, 2 old pages (red), 3 cached pages.
int twinFor( const void * nif, int block );
//! True for a ring-0 terrain shape, whatever the option (the GPU zone far-ground-draw).
bool ring0( const void * nif, int block );
//! True while cached pages are still painting or fading in (the view keeps drawing frames).
bool wantsFrames( Scene * scene );
//! Per frame, before the draws: uploads, stamps and frees by mode (a GL context is current).
void pass( Scene * scene );
//! A twin program's textures and uniforms (every draw of one).
void uniforms( Scene * scene, NifSkopeOpenGLContext::Program * prog );
/* lane VKFAR3 (row G3): a ring-0 shape's draw on the Vulkan view (WW_VKVIEW=1; red WW_VKVIEW_FARGROUND_RED=1): the
 * shader-decals twin (fo4_cellcsmfgl) into the shared tone frame, the shape's element range (idxOff bytes, baseVertex).
 * True: drawn on the present device; false: GL draws it, the reason in the `vk farground:` line. */
bool vkDraw( Scene * scene, NifSkopeOpenGLContext::Program * prog, int block, int indexCount, long long idxOff, int baseVertex );
/* lane VKFAR4 (batching): vkDraw queues the tile; vkFlush draws the queued tiles in one crossing (the end of the shapes'
 * walk, before the queues' flush, before the bindless arena moves); vkFlushBefore: before any other shape's draw */
void vkFlush();
void vkFlushBefore( Scene * scene, int block );

//! Wave 150D.3C: native Vulkan keys for zero-GL Cell View (vkcell_scene.inc)
struct NativeKeys
{
	std::uintptr_t gridKey = 0, ltexKey = 0, atlasKey = 0, cellTabKey = 0, poolNearKey = 0, poolFarKey = 0;
	std::uintptr_t recsBufKey = 0, idsBufKey = 0, binKey = 0;
	int mode = 0;
	int nx = 0, ny = 0, ncx = 0, ncy = 0, gx0 = 0, gy0 = 0, spc = 32;
	float ox = 0.0f, oy = 0.0f;
};
NativeKeys nativeKeys( const void * nif );
}

#endif
