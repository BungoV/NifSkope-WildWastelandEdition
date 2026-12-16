/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef WW_SUNSHADOW_H
#define WW_SUNSHADOW_H

/* Cascaded sun shadows (lane CSM1; the law is
 * scratchpad/pbrprep1_20260924/spec_cascaded_shadows.md, read from Todd's treat).
 *
 * Lookdev only, perspective only, one Shadows row in the Scene popup (ships OFF,
 * persisted, harness-isolated). The light is the lookdev sun as it is SHADED: the
 * same floored direction the lighting uses (spec 2.7 -- at night the same light,
 * the moon is visual only), so the hour row moves the shadows live.
 *
 * Fit (spec 2.1-2.3): three cascades, far = 800 / 3000 / D (D = the shadow
 * distance, code default 3000); slice i spans [i ? far[i-1] - 100 : camNear,
 * far[i] + 100] of planar view depth. Light basis right = normalize(L x Y),
 * up = normalize(right x L) with L = the light's TRAVEL direction. The slice
 * corners go to light space relative to the camera (z + 15000); the texel is
 * ceil(extent / map) above half a unit per texel, else 1/n with n = floor(map /
 * extent); the light origin and the box's low corner are floored onto that texel;
 * the viewport is floor(extent / texel) texels; near 150, far = max z + 150.
 * Caster pass (spec 2.6): D16 texture array, 3 layers, glPolygonOffset(6, 12),
 * back faces culled (double-sided shapes drawn unculled), the ground quad included.
 * Receiver (spec 2.4/2.5, res/shaders/features/shadows/ww_sunshadow.glsl): the 16-tap Poisson
 * kernel, radius 3 texels, bilinear PCF per tap; cascade pair by view depth, a
 * smoothstep blend over 100 units past each split, the distance fade s^4; the
 * factor multiplies the SUN's diffuse and specular only.
 *
 * Byte identity: the receiving code lives only in the variant programs
 * pbrm_csm.prog and lookdev_ground_csm.prog (WW_SUNSHADOW defined), swapped in by
 * name while a draw receives. Shadows OFF never builds a map and never swaps.
 *
 * Divergences, stated: legacy (non-PBR) shapes cast but do not receive; alpha-test
 * cutouts cast what their base map's alpha test keeps (lane VOLAIR1, 10-15; they cast solid before,
 * red WW_CSM_RED=atsolid); every caster draws both faces and surface decals cast nothing of their own,
 * in every cell (lane MODULES1 M1, 11-10, after INTSKY1's sunlit interiors; reds WW_CSM_RED=onesided,
 * decalscast outdoors, WW_INTSKY_RED=onesided, decals indoors); GPU-skinned casters are skinned on the CPU for the map; an
 * orthographic view draws no shadows; the right/top edge of the light window is
 * l' + viewport x texel (INFERRED; the spec floors it separately, <= 1 quantum).
 *
 * Pins: WW_LOOKDEV_SHADOWS=0|1 (the row), WW_CSM_DISTANCE=<D>, WW_CSM_MAP=<px>,
 * WW_CSM_PROBE=1 (hard single tap of the selected cascade, raw grey) | 2 (cascade
 * colour debug: red / green / blue over the shaded picture) | 3 (the filtered
 * factor with the seam blend, no fade, raw grey) | 4 (the final factor, raw grey) |
 * 5 (the selection as numbers: R = cascade A / 2, G = cascade B / 2, B = blend);
 * WW_CSM_FORCE=<0..1> (the receiver returns that factor: the wiring test of the sites).
 * Reds (WW_CSM_RED=<a,b>): flipsun, nofloor, nosnap, onecascade, wrongsplit,
 * nobias, bigbias (600-unit receiver offset), noblend, nofade, diffonly, factorhalf (Shadows OFF still swaps in the
 * variant and halves the sun: the OFF-identity gate must refuse it).
 * Echo: wwSunShadowSummary() -> "csm=on map=.. D=.. L=.. c0=(zn,zf,texel,n,vw,vh,
 * pb,l,b,far) ... camrows=<camera right>|<camera up> m0..m2=<the 16 floats uploaded
 * as csmMat[i], column-major>" in the PBRM census line (written at a shape's first
 * draw), and WW_CSM_ECHO=<absolute path> holds the same line for the LAST pass run,
 * i.e. the grabbed frame once the render hook's camera pin has taken. */

#include <QString>

#include <cstddef>
#include <cstdint>

class Scene;

//! true while this draw receives: the map was built this frame for this view
bool wwSunShadowWanted( Scene * scene );
//! MODULES1 R6-8: the WW_CSM_PROBE value (0 off)
int wwSunShadowProbeMode();
//! the caster pass: renders the three cascade maps (GLView calls it before the background)
void wwSunShadowPass( Scene * scene );
//! the receiver uniforms of the renderer's CURRENT program; a no-op without csmMap
void wwSunShadowUniforms( Scene * scene );
//! one line for the census: the fit of the last pass, or why none was built
QString wwSunShadowSummary();
//! lane LIVESET1: the casters were rebuilt live: the held cascade layers and caster tracks start over
void wwSunShadowForget();
/*! lane SHADOWSHIMMER1: the parts of the stable sun shadows taken back to today's path by the red
 *  WW_SUN_SHADOW_STABLE_RED = old (all) | fit,kernel,bias: bit 1 CSM1's box fit, 2 the screen + frame kernel rotation,
 *  4 the CSM1 caster/receiver bias without the normal offset. 0 = all stable (the default).
 *  lane SHADOWSHIMMER2 adds sway (8: the far trees' casters stand still while the trees sway), terr (16: the terrain
 *  penumbra and the air tail rotate by the screen pixel) and offbias (32: Cascade Quality Off on CSM1's spec bias);
 *  old / all = 63. */
int wwSunShadowStableRed();

//! Wave 150D.4: Zero-GL native sun shadow & shadow-set state + b1 wwShadowFrame UBO pointer
struct WwSunShadowNative
{
	bool csmOn = false;
	std::uintptr_t csmMapKey = 0;
	bool ussOn = false;
	bool ussCsmOn = false;
	bool ussContactOn = false;
	std::uintptr_t ussTerrKey = 0;
	std::uintptr_t ussContactKey = 0;
	const void * shadowFrameUbo = nullptr;
	std::size_t shadowFrameBytes = 0;
};
bool wwSunShadowNativeState( Scene * scene, WwSunShadowNative & out );

#endif
