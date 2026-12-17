/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef CELLVOLAIR_H
#define CELLVOLAIR_H

#include <QString>

#include <cstdint>
#include <functional>

class Scene;

/*! VOLUMETRIC AIR (lane VOLAIR1, absorbs lane VOLFOG1's lit fog): ONE participating medium, "air", that both hides
 *  the scene (extinction) and glows with the light that is really there (in-scattering). While it is on, the game's
 *  distance fog is not drawn: the air IS the fog.
 *
 *  The medium: sigma_t(z) = sigma0 x rho(z), rho(z) = min(1, exp(-(z - zb) / H)), single-scatter albedo 1. Fitted to
 *  the fog records in force (the weather's outdoors, the cell's indoors), no hand dial:
 *    sigma0: least squares in optical depth against the game's fog over the street range (64 log-spaced
 *            distances, 500 to 5000 units, below the band): sigma0 = sum(d tau) / sum(d^2), tau = -ln(1 - alpha);
 *            never thinner than the far-end fit 1 - exp(-sigma0 x dFull) = min(max, 0.99), except where the
 *            record's curve ends inside the street range (its knee, ramp 0.75, under 5000 units: an interior's
 *            short steep curve), where the street fit alone holds (the red farfit keeps the far-end fit alone: the
 *            street-range air ~1/10 of the game's, halos and shafts too faint to see)
 *    height: the game's fog weight runs from 1 below its height band (the far pair, z0..z1) to K3.w above it; the
 *            air falls off over the same band: zb = z0, H = (z1 - z0) / -ln(K3.w); no band: uniform (H infinite).
 *  The optical depth of any straight segment is closed form (flat below zb, exponential above).
 *
 *  The light J the air scatters toward the eye (display units, pi x radiance, as the surfaces):
 *    1 the directional light (outdoors the weather's sun x its cascade shadow x the air's transmittance up to the
 *      scene's top; indoors the lighting template's) x the phase
 *    2 every placed light (colour x radial curve x cone x its shadow cube x the air's transmittance to it) x phase
 *    4 the probe GI (glowing effects -- neon -- are in it: they emit in the bake) read as L0 + L1 of the six-axis cube
 *    8 the ambient (sky outdoors, the cell's indoors) read as L0 + L1, on the share the GI grid does not cover
 *  The phase: the god-ray record in force (air Rayleigh + forward and back Henyey-Greenstein lobes, their colours
 *  normalised to a luminance of 1).
 *  The colour of the sky's share (1, 4, 8): the records' (owner's ruling 10-14) -- the game's own fog colour at the
 *  froxel's distance and height (near / far / high colours by hour) mixed toward the fog-sun colour as the game mixes
 *  it, at unit luminance; the physics gives its brightness and direction. The placed lights keep their own colours.
 *
 *  The passes (portable: same terms in FO4CS): a froxel volume, columns of 12 x 12 pixels x 64 slices exponential
 *  from 16 units to farD, where the air reaches min(max, 0.99) (tau_max / sigma0, at most dFull).
 *    inject     per froxel: 4 equal sub-steps; each adds T x J x (1 - exp(-tau)) and multiplies T by exp(-tau) (exact
 *               for J constant over the sub-step, any density). The sun is evaluated per sub-step, the rest once a
 *               froxel. rgb = the slice's light from its near edge, a = the slice's transmittance.
 *    integrate  front to back: L_k = L_(k-1) + T_(k-1) x inj_k.rgb, T_k = T_(k-1) x inj_k.a.
 *    apply      a surface at distance d: colour x T(d) + L(d) (lookdev_fog.glsl wwFog), linear in log-depth.
 *    far tail   past farD (mountains, the far LOD): closed form, no new number. The light per unit optical depth J
 *               of the last slices, held; T_tail = exp(-sigma0 x col(z0, z1) / |dz|) along the rest of the ray (flat:
 *               sigma0 x length), L += T(farD) x J x (1 - T_tail), J recoloured by the record colour's ratio there.
 *               Continuous at farD; a mountain top (thinner air above the band) hazes less than its foot.
 *  The surfaces' sun (FOGSUN1): the directional light on every lit surface outdoors x the air's transmittance up the
 *  sun ray, exp(-sigma0 x col(z, top) / max(mu, 0.02)), mu = the sun's height (lookdev_fog.glsl wwVolAirSunT).
 *  Temporal reuse (lane PERF2, as shipped games reuse past fog frames; on by default since PERFHUNT2's 11-03 show:
 *  WW_CELL_VOLAIR_TEMPORAL=0 or WW_CELL_VOLAIR_TEMPORAL_RED=1 the 4 sub-steps): one of the four strata a frame is fresh
 *  (its sun and placed-light samples), the other three are the history reprojected to the froxel's centre last frame;
 *  the medium, GI and ambient exact every frame. A froxel missing history takes all four; a still camera holds the
 *  4-sub-step sum after 4 frames, and an interactive window paints until it does.
 *  Cost (coordinator 10-14), both on by default, the picture unchanged: clustered lights (per 8 x 8 columns x 8
 *  slices the lights whose sphere can reach one of its froxel points, ascending: the inject walks that list, not every
 *  light) and the conservative depth skip (stage 0: per column the farthest opaque ray distance from lane AO1's
 *  g-buffer; a froxel whose previous slice starts past the farthest of the column and its neighbours is never read
 *  by the apply and holds (0, 1)); no opaque pass that frame: no skip.
 *
 *  The fold "Volumetric Air" (Scene window): the row ships OFF (QSettings WW/VolAir); the pin WW_CELL_AIR=0|1 wins.
 *  Gates only: WW_CELL_AIR_RED=off (computed, not applied) | gioff | flat | noshadow | nolights | wrongmed | blendnear
 *  (with FOGBLEND=1) | farfit | physcol | nosunt (surfaces keep the full sun) | froxonly (no far tail) | nosky (the sky without the air) | fxfog (effects and particles keep the game's fog alone) | lightmid (placed lights taken once at the slice middle) | bluescatter (the records' coloured scatter weights: the air adds a blue hue) (comma
 *  list; also oldsun (the air lit by the fog-sun glare, no sky DALC), dropcluster (every cluster list loses its
 *  nearest light), nearskip (the skip behind the column's nearest surface)), WW_CELL_AIR_OPT=0..3 (1 clusters, 2 the
 *  depth skip; 0 the unoptimised path), WW_CELL_AIR_TERMS=<mask> (1 directional, 2 placed lights, 4 GI, 8 ambient), WW_CELL_AIR_PROBE=1 (the light
 *  term L alone, raw) | 2 (the transmittance T, grey), WW_CELL_AIR_DUMP=<file> (the volumes and the numbers),
 *  WW_CELL_AIR_TIME=1 (the pass's ms in the census).
 *  Test only, until bungo picks: WW_CELL_VOLAIR_FOGBLEND=1 (option B) draws the game's fog over the lit air with its
 *  own alpha, so it adds only past the fog's start distance; unset or 0 = option A (the real light only). */
void wwVolAirPass( Scene * scene, bool run );
//! the uniforms of the renderer's CURRENT program (a no-op without `volOn`); the sampler is bound always
void wwVolAirUniforms( Scene * scene );
/*! the sky through the air (bungo 10-14: the far tower stood out against a sky the air never touched). The sky is a
 *  surface at infinite distance: the froxels, then the far tail run to the end of the air (lookdev_fog.glsl
 *  wwVolAirSky). probes false: before the scene draw, into the linear frame (cell_volsky.prog under everything; the
 *  resolve lays the fog colour at infinity over the backdrop by 1 - T). probes true: after the scene draw, in a probe
 *  frame (WW_CELL_AIR_PROBE 1 / 2, WW_LOOKDEV_FOGPROBE 9 / 10) the raw probe on the far-plane pixels (the far gates' sky
 *  marker (1, 1, 1)). Gates only: WW_CELL_AIR_RED=nosky (the sky without the air, as before). */
void wwVolAirSkyDraw( Scene * scene, bool probes );
//! the row (ships off); the pin WW_CELL_AIR wins
bool wwVolAirOn();
/*! lane FOGGI1: the air's sun gate -- indoors (the GI's room labels) with no open sky toward the sun (the probe sky grid,
 *  SPECOCC1's slot), a sample's sun in-scatter is what the shadow map says is lit, never the 1 of its fade, of no
 *  cascades or of the multiple-scattering lift. On with the air; red WW_CELL_FOGGI_RED=sun: the sun as before. True also
 *  asks celllights.cpp to pack the sky slot. */
bool wwVolAirSunGateWanted();
//! lane PERF2: true while the temporal air owes a still window paints (never in a harness)
bool wwVolAirWantsSettle();
void wwVolAirSetOn( bool on );
/*! lane FARGRID1: THE FAR GRID (the row "Far Air" under Volumetric Air: Off / Low / Medium / High / Ultra, ships Off,
 *  QSettings WW/VolAirFar; the pin WW_CELL_AIR_FAR=0..4 wins). Outdoors, the near grid then ends at 250 m (17,578 units)
 *  and a second, fixed grid (not tied to the screen) carries the SAME medium, phase, sun and sky from there to
 *  min(the preset end, the medium's farD); the closed-form tail as before past it. Its sun is shadowed by the cascades
 *  where they reach and the terrain's shadow-height map (TERRSHADOW1; the Terrain Shadows row), times the clouds' input
 *  (cell_volair.frag airCloudShadow, 1 until ATMORES1). No placed lights, no GI grid. Both grids share one volume (the
 *  far grid's layers after the near grid's), so the surfaces gain no sampler; Off draws exactly as before.
 *  Presets (cols x rows x slices, end, rebuild of an unchanged view every N frames): Low 64x36x16 4 km 32, Medium
 *  96x54x24 8 km 16, High 160x88x32 12 km 8, Ultra 240x132x48 16 km 4. Every input a weather owns comes from the
 *  records the near grid reads (fog distances and powers, sun and sky colours by hour, the god-ray phase).
 *  Reds (WW_CELL_AIR_RED): farnoterr (the far grid ignores the terrain), farseam (it starts 30 % past the near grid's
 *  end), farjitter (a per-frame slice offset). Echo: far=on(tier ... gpums ... volmb ...) in the air's census. */
int wwVolAirFarTier();
void wwVolAirSetFarTier( int tier );
/*! lane FOGDRIFT1: DRIFTING FOG (bungo 10-22, after RDR2). The near grid's density x a tileable 64^3 noise (two
 *  octaves, tiles 4096 and 1843 units) that the weather's wind carries along at the game's steady bearing and speed
 *  (FOGWIND1: the grass's angle; the game's range and turbulence never move the wind field); no wind = still lumps. The factor keeps the mean density (1 + a (n - mean) / span) and fades to 1
 *  from 2000 to 8000 units; the far grid and the tail stay smooth. Every in-scatter term (sun, sky, GI, the placed
 *  lights) scatters by the same noisy sub-step, so a lamp's glow brightens and dims as the lumps pass. Exteriors drift;
 *  an interior only when it shows the sky; a sealed one is drawn exactly as with the row off.
 *  The row "Fog Drift" under Volumetric Air ships OFF (QSettings WW/VolAirDrift; the pin WW_CELL_FOGDRIFT=0|1 wins).
 *  WW_CELL_FOGDRIFT_RED=smooth (no noise) | wobble (the old wobbling, gusting law) | nosun | onesun | puffonly; WW_CELL_FOGDRIFT_T=<s>
 *  pins the clock (a harness pins t = 0). Echo: drift=on(law wind dir range turb speed t) in the census; the dump's "drift". */
bool wwVolAirDriftOn();
void wwVolAirSetDriftOn( bool on );
//! the view repaints while the fog drifts (never in a harness or with the clock pinned)
bool wwVolAirWantsRepaint();
//! lane VOLAIRPATH1: the camera path runner's frame (-1 after the run); the air temporal (WW_CELL_VOLAIR_TEMPORAL)
//! keys its history on it, so a path's frames repeat exactly. No path running: nothing changes
void wwCellVolAirSetPath( int frame );
//! census echo: "volair=on(...)" or why none was drawn
QString wwVolAirSummary();
//! lane FIX1101A (moon, 24d(2)): the last air pass's medium (airMed, airLayer, airGround.xy); false when no pass ran in
//! the last second (the air off) or under the red nosky. gl/moonlight.h discAirGain reads it for the sun disc and moon.
bool wwVolAirMediumNow( float med[4], float layer[4], float ground[2] );
/*! lane VKFAR2 (plan rows L5, P4b, L8): the finished froxel volume and the numbers that read it, for a reader on the
 *  present device. integKey finds the volume there (WwVkPresent::sharedFind, a 3D image: RGBA16F, half false RGBA32F)
 *  when integShared; the rest are the uniforms wwVolAirUniforms sets on a GL reader (lookdev_fog.glsl wwVolAirAt /
 *  wwVolAirSunT / wwVolAirSky), with the same values and the same names in the comments. false: no air this frame
 *  (on false; the reader's volOn = false) */
struct WwVolAirShare
{
	bool on = false;
	std::uintptr_t integKey = 0;	//!< the volume's sharedTarget key (vkpresent.h)
	unsigned integTex = 0;	//!< GL's name (volTex)
	bool integShared = false, half = true;
	int texW = 0, texH = 0, texD = 0;	//!< the packed volume: the near grid's layers, then the far grid's
	int cols = 0, rows = 0, slices = 0;	//!< the near grid
	float volSlices[4] = {};	//!< near, log(far / near), slices, 1 (0: the red's linear slices)
	float volFar[4] = {};	//!< the far grid: start, log(end / start), slices, on
	float volPack[4] = {}, volPackDims[4] = {};
	float volAirMed[4] = {}, volAirLayer[4] = {}, volAirGround[4] = {};
	float volAirTerrU[4] = {}, volAirTerrV[4] = {};
	float volAirTerrFU[4] = {}, volAirTerrFV[4] = {};
	float volAirTerrRef = 0.0f;
	int volAirFlags = 0, volProbe = 0, volFogBlend = 0;
	bool volFarClamp = false;	//!< the tile clamp is read (volTile = tileTex)
	unsigned tileTex = 0;
	unsigned frame = 0;	//!< the air pass's frame counter (volAirFlags bits 10-13 are its low bits)
};
bool wwVolAirShareOf( Scene * scene, WwVolAirShare & out );

/*! VOLUMETRIC PARTICLES (lane VOLPART1): a particle system the cell lights (steam, smoke, fog puffs) is a little
 *  piece of the air. In particles_cell.prog (res/shaders/features/particles/particles.frag, the law written out there):
 *    lit    DIRECTLY per pixel at the sprite's own point from the very list the air reads (the directional light x its
 *           cascade shadow, every placed light x its cone x its shadow cube x the air's transmittance to it, the GI
 *           and the ambient as six-axis cubes): thin = the air's phase (per unit opacity the air's own J), thick = a
 *           wrapped diffuse at the puff's normal (its normal map turned by the sprite's rotation, else a sphere);
 *           alpha as thickness: single-scatter share 1 - a, wrap 1 - a. Never lit from the integrated volume.
 *    seen   through the INTEGRATED froxel volume between it and the eye (colour x T + L, as every surface), so steam
 *           and air fade alike (the game's fog as before while the air is off)
 *    soft   a ball round the sprite's plane against the opaque pass's depth: no hard line where it meets a surface
 *  The row "Volumetric Particles" (Scene window) ships OFF (QSettings WW/VolPart); the pin WW_CELL_VOLPART=0|1 wins.
 *  Off, the particles draw exactly as before. Gates only: WW_CELL_VOLPART_RED=flat | nothick | nosoft | nolights |
 *  white | nofog | noshadow | noedge |
 *  nophase | nonear (comma list), WW_CELL_VOLPART_DUMP=<file> (each lit system's per-particle probe, appended:
 *  glparticles.cpp), WW_CELL_VOLPART_HIDE=1 (no particle or volumetric card
 *  drawn: the gates' plate). */
bool wwVolPartOn();
void wwVolPartSetOn( bool on );
int wwVolPartRed();
//! the uniforms of the renderer's CURRENT program (particles_cell.prog); true while on
bool wwVolPartUniforms( Scene * scene );
//! lane WEATHERLOOK1 B: the air's medium, phase and terms on the CURRENT program whatever the row (the precipitation
//! program lights its flakes with cell_volpart.glsl's vpLight); wwVolPartUniforms calls it while on
void wwVolPartMediumUniforms( Scene * scene );
QString wwVolPartSummary();
//! the effect card the renderer just set up (fo4_effectcell.prog, read by BSShape's draw): 0 not volumetric, else
//! 1 a volumetric lit card | 2 its soft fade is on (drawn with no depth test: the fade is the occlusion)
void wwVolPartFxSet( int flags );
int wwVolPartFx();
/*! MODULES1 10b-3: the air's env strata (leak fade, open-field share) at up to three world points, read back from the
 *  froxel history after the air pass (one texel each; on a new set, then every 600 frames). Say( i ) = what the air
 *  kept of the flat ambient there and what a lit card keeps (the same texel through the same law, or 1 under the red
 *  WW_CELL_FXLOCAL_RED=noleakfade / with no strata). FxSoftSay = the volumetric cards' depth soft fade since the last ask. */
void wwVolAirEnvProbeSet( const float ( *world )[3], int n );
QString wwVolAirEnvProbeSay( int i );
QString wwVolPartFxSoftSay();
//! gates only: WW_CELL_VOLPART_HIDE=1, no volumetric particle or card drawn (the plate)
bool wwVolPartHidden();
//! lane MUSGI1: the game's fake fog / shaft cards (cell buckets named "FakeAir ...", gl/fakeair.h) hide while our
//! Volumetric Air is on; WW_CELL_FAKEAIR_RED=keep draws them
bool wwFakeAirHidden();
bool wwFakeAirRed();
//! gates only (WW_CELL_VOLPART_DUMP): a volumetric effect card's probe, drawn again by draw() with the CURRENT
//! program (fo4_effectcell.prog); appended to the dump as system "fx:<name>"
void wwVolPartFxDump( Scene * scene, const std::function<void()> & draw, int block, const QString & name );
//! gates only: counts the air's pass calls (one a frame); the particle probe keeps the last frame's alone
int wwVolAirFrameSerial();

/*! Wave 150D.3B: native Vulkan sharedTarget keys & zero-GL entry points for Volumetric Air. */
struct WwVolAirNativeKeys
{
	bool on = false;
	std::uintptr_t integKey = 0;   //!< 3D RGBA16F/RGBA32F integrated froxel volume (volTex)
	std::uintptr_t tileKey = 0;    //!< 2D RG32F per-column depth tile (volTile)
	std::uintptr_t terrKey = 0;    //!< 2D-array R32F terrain height grid (volAirTerr)
	std::uintptr_t rainKey = 0;    //!< 2D cloud/rain map (volAirRainMap)
	std::uintptr_t noiseKey = 0;   //!< 3D R8 drift noise (volAirNoise)
	std::uintptr_t envHistKey = 0; //!< 3D env strata history (volEnvHist)
	int cols = 0, rows = 0, slices = 0;
	int texW = 0, texH = 0, texD = 0;
	bool half = true;
	bool farClamp = false;
};
WwVolAirNativeKeys wwVolAirNativeKeys( Scene * scene );
bool wwVolAirPassNative( Scene * scene, const void * globalUboBytes, const void * shadowUboBytes,
	std::uintptr_t depthKey, bool run );
bool wwVolAirSkyDrawNative( Scene * scene, const void * globalUboBytes, bool probes );

#endif
