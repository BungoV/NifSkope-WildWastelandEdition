#ifndef CELLWATER_H
#define CELLWATER_H

#include "cellblockmap.h"

#include <QString>

#include <string_view>

class Scene;
struct WwWaterRecord;

/*! The game's water in the cell view: water planes and placed water meshes, registered with their WATR record,
 *  draw through fo4_water.prog (the game's water pixel shader term for term) while the Cell lights row is on.
 *  WW_CELL_WATER=0 draws them plainly; WW_CELL_WATER_RED=<term>, _PROBE=<n> and _DUMP=<file> are debug aids. */

//! A new scene for this document: its table is emptied.
void wwCellWaterBegin( const void * nif );
//! The written shape `block` is a water surface of record `rec`.
//! lane SHORE2: `farMask` = far water that discards the samples the .lodl calls dry (WW_CELL_FARWATER_RED=nomask)
void wwCellWaterShape( const void * nif, int block, const WwWaterRecord & rec, bool farMask = false );
// lane CELLSTREAM1: a streamed cell let go of this block (it is about to be reused)
void wwCellWaterForget( const void * nif, int block );
//! lane LIVESET3: the document's blocks were renumbered (a live set removed or moved some)
void wwCellWaterRemap( const void * nif, const WwBlockMap & m );
//! Lane FARSEA1 (endlesssea.h): the registered shape `block` is the endless sea sheet: the bake's box (x0, y0, x1, y1),
//! the sea level, the rim's distance and the sea body's id in the water lookup
void wwCellWaterEndless( const void * nif, int block, const float box[4], float seaZ, float reach, quint32 seaId );
//! Lane FARSEA1: the document's endless sea sheet (-1 none) and what wwCellWaterEndless gave it
int wwCellWaterEndlessBlock( const void * nif, float box[4], float & seaZ, float & reach, quint32 & seaId );
//! True when `block` draws as water this frame (the row on, not pinned off, a registered water shape).
bool wwCellWaterWanted( Scene * scene, int block );
/*! Lane FARWATER1: `block` is far water whose dry mask cannot apply yet -- the .lodl lookup is still building
 *  (WATERDATA1's thread, ~2 s at an open): it is not drawn at all, rather than drawn whole over the dry land the
 *  mask would cut away (SHORE2's leftover). Red: WW_CELL_FARWATER_RED=early (drawn whole while it builds). */
bool wwCellWaterHeld( Scene * scene, int block );
//! Lane FARWATER1: a sheet was held since the last ask; the view repaints until the lookup lands.
bool wwCellWaterWantsRepaint();
//! `block` is a registered water surface (row or not): it never casts a sun shadow, as in the game.
bool wwCellWaterIsShape( const void * nif, int block );
//! lane WATERLOOK1: the document registered any water shape (the ocean pass builds only then)
bool wwCellWaterHasShapes( const void * nif );
//! lane WATERLOOK1: the shore foam's drive (the weather's wind as 1-20 m/s, 5 with none; the sea swell in m)
void wwCellWaterDrive( float & windMs, float & swellM );
/*! lane WATERLOOK1 step 14: the sea constants the water and the land's Wave run-up row share: waterSurfK (period s,
 *  breaker index, waves a group, foam opacity), waterShoreK2 (wind m/s, sea swell m, river fetch cap m, full-foam
 *  height m), waterShoreK3 (fresh-water foam persistence, breaker index, lap line opacity, lap line onset m) */
void wwCellWaterSurfConsts( float surfK[4], float shoreK2[4], float shoreK3[4] );
//! the Water row (WW/CellWater, default on as before); the pin WW_CELL_WATER wins
bool wwCellWaterOn();
void wwCellWaterSetOn( bool on );
//! With fo4_water.prog bound for `block`: the record, the sky, the textures. False = draw it the old way.
bool wwCellWaterUniforms( Scene * scene, int block, int firstTextureUnit );
/*! lane VKWATER3 (row G5): at the shape's draw, after wwCellWaterUniforms armed it: the water drawn on the present device
 *  into the shared tone frame (true: GL draws nothing), else false and GL draws it (the reason in the `vk water:` line) */
bool wwCellWaterVkDraw( int indexCount );
/*! DEBUGVIEW1 item 5: once a frame (wwEndlessSeaFollow): the water draws of the last frame per tier (near, far map,
 *  endless sea), each tier's far fade distance and the far colour law; one "water tiers:" line when they change */
void wwCellWaterTierFrame();
//! the water just set up writes linear light into the cell view's HDR frame (the renderer marks its
//! pixels for the one tone map, cellhdr.h). False for its probes and its reflection-ray pass (raw data).
bool wwCellWaterWritesLinear();
//! a water surface of this scene draws as water and its WATR's SSR flag is set (cellssr.h).
bool wwCellWaterSsrWanted( Scene * scene );
/*! lane WATERCOMBINE1 (2026-10-27): every water look row below draws through ONE twin, fo4_waterlook.prog (all four
 *  defines compiled in), and each look reads its own uniform (waterDepthOn, waterCauOn, waterShoreOn bits 1 edge and
 *  2 foam, waterWavesOn), so any set of ticks draws all of them together. All rows off = fo4_water.prog, its machine
 *  code unchanged. Probes 32/33 depth, 34 swell, 35/36 caustics, 37 shore (fo4_water.frag's header).
 *  lane WATERDEPTH1 (2026-10-27): the Water depth colour row (WwLook::WaterDepth, pin WW_CELL_WATER_DEPTH):
 *  the depth colour from the baked bed depth (res/shaders/features/water/water_depth.glsl) where the frame has
 *  no scene behind the water, pure water's absorption (Pope & Fry 1997) on the game's ramp, and the far colour
 *  letting the body through by 1 - F. Off = fo4_water.prog as before. Red WW_CELL_WATER_DEPTH_RED=flat | noabsorb |
 *  nearest; probes WW_CELL_WATER_PROBE=32 (the depth used) and 33 (who wins). */
/*! lane WATERCAUSTICS1 (2026-10-27): the Water caustics row (WwLook::WaterCaustics, pin WW_CELL_WATER_CAUSTICS):
 *  the sun's caustics on the drawn bed
 *  under a baked water body (res/shaders/features/water/water_caustics.glsl), on the world clock, faded by depth, pure water's
 *  absorption and the sun's cascades. Red WW_CELL_WATER_CAUSTICS_RED=nofade | noshadow | still | flat | lattice
 *  (CAUSTICPATTERN1: the old four-sine law); probes WW_CELL_WATER_PROBE=35 (the factor / 2) and 36 (the net's E / 8,
 *  envelope, sun share). CAUSTICPATTERN1 (10-27): the pattern is a warped, animated Voronoi net of thin filaments,
 *  two octaves, the bed's mean light kept (notes causticpattern1). */
/*! lane WATERLOOK1 step 8 (WATERCOLOR1, 2026-10-27): the Water clear colour row (WwLook::WaterClear, pin
 *  WW_CELL_WATER_CLEAR): the water's own absorption and lit in-scatter by body class in place of the WATR's depth ramp
 *  and silt (res/shaders/features/water/water_clear.glsl): the clear sea turquoise over sand at 1-3 m, blue past about 10 m; lakes
 *  greener, rivers brown-green. Red WW_CELL_WATER_CLEAR_RED=noscatter | nodown | fast. */
/*! lane WATERLOOK1 step 10 (WATERSKYVIS1, 2026-10-27): the Water sky visibility row (WwLook::WaterSkyVis, pin
 *  WW_CELL_WATER_SKYVIS): the water's sky reflection read on the probe sky grid's open-sky share along the reflected
 *  lobe, the sun's glare along the sun (res/shaders/features/water/water_skyvis.glsl): water under a bridge or a pier is darker than
 *  open water at the same angle. The row packs the sky grid into cellGi as SPECOCC1 does (celllights.cpp).
 *  Red WW_CELL_WATER_SKYVIS_RED=one (visibility 1) | nosun. */
/*! lane WATERLOOK1 step 11 (WATERSURF1, 2026-10-27): the Surf row (WwLook::WaterSurf, pin WW_CELL_WATER_SURF): shore
 *  waves on baked seas (res/shaders/features/water/water_surf.glsl), normal and foam only. The shore distance is their phase, the
 *  travel time integrated on the dispersion relation over the local beach slope; they shoal, steepen and break at
 *  0.78 of the depth, with a foam trail behind each broken crest; groups and an along-shore noise break the
 *  regularity. Red WW_CELL_WATER_SURF_RED=noshoal | nobreak | regular | alias (combinable). */
/*! lane WATERLOOK1 step 12 (WATERCONTACT1, 2026-10-27): the Contact foam row (WwLook::WaterContact, pin
 *  WW_CELL_WATER_CONTACT): foam where waves strike anything standing in baked water (res/shaders/features/water/water_contact.glsl).
 *  The contact distance comes from the depth behind the pixel; each strike lays foam that drifts out and decays, so
 *  rings pulse out once a wave period; the strength follows the shore foam's energy rule (calm: a thin lap line at
 *  most); banks stay with the Shore foam row. Red WW_CELL_WATER_CONTACT_RED=nodepth | flat | still | noshorecut. */
/*! lane WATERLOOK1 step 15 (WATERFLOW1, 2026-10-27): the River foam row (WwLook::WaterRiverFoam, pin
 *  WW_CELL_WATER_RIVERFOAM): foam streaks on baked rivers, laid along the baked flow and carried downstream by it
 *  (res/shaders/features/water/water_riverfoam.glsl). The moving water makes the foam; it gathers where the flow converges and thins
 *  where it spreads. Red WW_CELL_WATER_RIVERFOAM_RED=nodiv | still | iso | alias (combinable). */
/*! lane WATERLOOK1 step 16 (WATERUNDER2, 2026-10-27): the Underwater light row (WwLook::WaterUnderLight, pin
 *  WW_CELL_WATER_UNDERLIGHT). The surface seen from below shows the air only inside Snell's window (the exact
 *  water-to-air Fresnel, total reflection past 48.6 deg, where it mirrors the water's own colour); the underwater pass
 *  (cellunderwater.h) takes the Water clear colour's coefficients and draws a meniscus at the waterline.
 *  Red WW_CELL_WATER_UNDERLIGHT_RED=nosnell | nomeniscus | nocolor (combinable). */
const char * wwCellWaterProgram();
//! lane WATERCOMBINE1: any water look row is on (the water draws with fo4_waterlook.prog)
bool wwCellWaterLookOn();
//! any water program (the looks' twin or the default)
inline bool wwIsCellWaterProgramName( std::string_view n )
{
	return n == "fo4_water.prog" || n == "fo4_waterlook.prog" || n == "fo4_waterlookd.prog"
		|| n == "fo4_waterlookp.prog" || n == "fo4_waterlookdp.prog"	// lane WATERFIX7: the probe twins
		|| n == "fo4_waterlookm.prog";	// lane FIX1101A: the Medium preset's twin (and every flat ray pass)
}
//! One census line: how many shapes and records this document registered.
QString wwCellWaterEcho( const void * nif );
/*! Lane WATERSHORE1: the Water soft edge and Shore foam rows: res/shaders/features/water/water_shore.glsl in fo4_waterlook.prog,
 *  read from the baked shore plane (cellwaterinfo.h), near and far alike.
 *    WW_CELL_WATER_EDGE=0|1, WW_CELL_WATER_FOAM=0|1   the rows' pins (celllooks.h)
 *    WW_CELL_WATER_SHORE_RED=nearest                  both read the nearest 128 u texel only (the staircase)
 *    WW_CELL_WATER_PROBE=37                           (edge, foam, shore distance / 1024) at each water pixel
 *                                                     (WATERCOMBINE1: was 32, which the depth probe holds) */
//! Lane WATERUNDER1: the registered record of WATR `form` in this document (else its first one); false = none.
bool wwCellWaterRecordOf( const void * nif, quint32 form, WwWaterRecord & rec );
/*! Lane WATERUNDER1: the lowest registered water surface above world (x, y, z) whose polygon holds (x, y) and that is
 *  at most `maxDepth` above z: its height and record. Lane WATERUNDER5 (gl/waterplanefit.h): the shape's triangles,
 *  not its bounding box; the height of its mean plane, not its highest vertex; and false (`roofed` set) when a
 *  non-water surface crosses the segment from z up to the water (a room below it). `sea` = the record is the
 *  worldspace's default water. `oldRule` = WATERUNDER1's box and top vertex, no room test (the red). Cached per
 *  document, re-measured when its water shapes change. */
bool wwCellWaterPlaneOver( Scene * scene, float x, float y, float z, float maxDepth, float & height, WwWaterRecord & rec,
	bool oldRule = false, bool * sea = nullptr, bool * roofed = nullptr, bool roofOnly = false );
//! Lane WATERUNDER5: the worldspace's default WATR for this document (0 = none, an interior)
void wwCellWaterSetDefault( const void * nif, quint32 form );

//! Native Vulkan (Wave 150D.3A): zero-GL water draw entry point for vkcell_scene.inc.
struct WwVkCellFrameGlobals;
struct WwWaterNativeDraw
{
	const void * posPtr = nullptr;      //!< float3 positions
	long long posBytes = 0;
	const void * normPtr = nullptr;     //!< optional float3 normals
	long long normBytes = 0;
	const void * uvPtr = nullptr;       //!< optional float2 UVs
	long long uvBytes = 0;
	const void * idxPtr = nullptr;      //!< uint16 triangle indices
	long long idxBytes = 0;
	int indexCount = 0;
	int baseVertex = 0;
	const void * globalUboPtr = nullptr;
	long long globalUboBytes = 0;
	const void * shadowUboPtr = nullptr;
	long long shadowUboBytes = 0;
	float modelView[16] = {};
	float normalMat[9] = {};
	std::uintptr_t colorKey = 0;        //!< optional ray-pass RGBA32F target key (0: tone frame)
	std::uintptr_t rayDepthKey = 0;     //!< optional ray-pass depth-stencil target key (0: tone frame)
	std::uintptr_t ssrRawKey = 0;       //!< optional native SSR raw reflection key
	std::uintptr_t ssrFinKey = 0;       //!< optional native SSR final reflection key
	std::uint64_t noiseTex[3] = { 0u, 0u, 0u }; //!< directTexUpload handles for WATR noise layers 0..2
	const WwVkCellFrameGlobals * frameGlobals = nullptr; //!< active Cell View frame lighting/fog/atmo/CSM globals
	bool reuseSceneSnapshot = false;    //!< true for shapes 2..N of the same frame (reuses once-per-frame color+depth resolve)
};
bool wwCellWaterNoisePaths( const void * nif, int block, QString outPaths[3] );
bool wwCellWaterNativeDraw( Scene * scene, int block, const WwWaterNativeDraw & d );

#endif
