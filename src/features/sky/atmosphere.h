#ifndef WW_ATMOSPHERE_H
#define WW_ATMOSPHERE_H

/* lane ATMO1: the physical sky, the atmosphere's one owner (notes/atmores1/RESEARCH.md sec. 6). Hillaire 2020 LUTs
 * (transmittance, multiple scattering, sky-view) drawn as fragment passes (GL 4.1: no compute), the sky's pixels and
 * the sun disc. Row Scene > Sky > Physical Sky: Off / Low / Medium / High / Ultra, ships Off (Off = the weather dome).
 * Pin WW_ATMO (tier name or 0..4), red WW_ATMO_RED = noozone | noms | nohaze. Offline gates:
 * tests/features/sky/atmo_model.py (published numbers, Monte Carlo), tests/features/sky/atmo_lut_check.py (the GPU LUTs).
 * Later lanes read the LUTs and the CPU transmittance below: ATMO2 (air), SKYGI1 (probes), NIGHT1 (moon, stars). */

#include <QString>
#include <cstdint>

class Scene;
class Renderer;

int wwAtmoTier();
void wwAtmoSetTier( int tier );	//!< refused while WW_ATMO pins it
bool wwAtmoPinned();

struct WwAtmoInputs
{
	float sunW[3] = { 0, 0, 1 };	//!< world, TO the sun; below the horizon at night
	float moonW[3] = { 0, 0, 1 };
	bool moonUp = false;
	float sunLum = 1.0f;	//!< the weather's Day sunlight luminance (linear x the image space's sunlight scale)
	float moonLum = 0.0f;	//!< the Night sunlight luminance (the engine's night key light is the moon's)
	float fogFar = 0.0f, fogMax = 0.0f, fogMid = 0.0f, fogRange = 10000.0f;	//!< game units; fogFar 0 = no haze
	float camZ = 0.0f;	//!< game units
	float camFogZ = 0.0f;	//!< lane FIX1101A (moon): the camera's height in the fog frame (over the lookdev ground), game units
	bool disc = true;	//!< the sun disc (the Sun row)
	float exposure = 1.0f;
	int viewTransform = 0;
	float tint[17][3] = {};	//!< lane SKYA (ATMOCHECK1): the weather dome's linear color at atmomath.h's tint elevations
	bool tintOk = false;	//!< the table is filled (the dome resolved); else Weather Tint draws the physical color
	float recNight[2] = { 0.0f, 0.0f };	//!< MODULES1 R7: the record's night sky: sky x (1 - [0]) + the tint table x [1] (needs tintOk)
	bool capture = false;	//!< lane SKYA (SKYGI1): the probes' sky capture; no timing, no exposure read-back, no air
	bool discs = false;	//!< lane SKYDISC1: our sun disc (limb darkening at every tier, a hue-keeping cap)
};

//! draws the sky full screen in place of the dome; false when it cannot (the caller falls back to the dome)
bool wwAtmoDrawSky( Scene * scene, const WwAtmoInputs & in, QString * line );

//! the consumers' side (valid after a drawn frame, 0 otherwise): RGBA16F textures of the current context
unsigned wwAtmoTransmittanceTex();
unsigned wwAtmoMultiScatterTex();
unsigned wwAtmoSkyViewTex();

//! lane CLOUD2: the last drawn (non-capture) sky's frame values, for the volume clouds; valid = false otherwise
struct WwAtmoFrame
{
	bool valid = false;
	float sunW[3] = { 0, 0, 1 }, moonW[3] = { 0, 0, 1 };	//!< world, TO the light, normalised
	float sunK = 0.0f, moonK = 0.0f;	//!< scene units per unit LUT radiance (moonK 0 = the moon is down)
	float moonKey = 0.0f;	//!< MODULES1 round 10: moonK without the night sky's factor (the moon's direct light is not lifted)
	float camR = 0.0f;	//!< km from the planet's centre, as the sky-view tables were drawn
	float haze[3] = { 0.0f, 1.0f, 0.0f };
	unsigned trans = 0, sunView = 0, moonView = 0;
	int viewW = 0, viewH = 0;
	unsigned long long frame = 0;	//!< wwAtmoApFrame's count when drawn
	float moonDiscAir = 1.0f;	//!< lane FIX1101A (moon): our globe's gain through the air (gl/moonlight.h discAirGain)
	bool tintOn = false;	//!< lane SKYDISC1: the Weather Tint drawn, with its table (the moon redraws the sky behind it)
	float tint[17][3] = {};
	float recNight[2] = { 0.0f, 0.0f };	//!< MODULES1 R7: as drawn (0 0 = none); the table above is filled when [1] > 0
};
const WwAtmoFrame & wwAtmoFrame();
/*! lane VKFAR2 G2: the sky's pixels once more on GL, as this frame's held Vulkan crossing would have drawn them (its flush
 *  failed: nothing of it drew). The program keeps its uniforms; the LUTs and the viewport are this frame's. False: no
 *  sky went to Vulkan this frame */
bool wwAtmoSkyGlAgain( Renderer * r );
//! MODULES1 M8: the drawn sky's colour just above the horizon, scene units (false with no sky drawn)
bool wwAtmoHorizon( float out[3] );
/*! NIGHTHAZE1: the haze's glow (emissive radiance a thick haze reaches) and the last-resort inscattering overrides, in
 *  scene units as the last sky frame drew them, for the near air (cellvolair.cpp). lightW = world, TO the sun (up) or
 *  the moon. False when all are 0 (the near air adds nothing). */
struct WwAtmoAirExtras
{
	float glow[3] = { 0, 0, 0 }, inscatter[3] = { 0, 0, 0 }, dir[3] = { 0, 0, 0 }, lightW[3] = { 0, 0, 1 };
	float dirExp = 4.0f, dirStartM = 0.0f;
};
bool wwAtmoAirExtras( WwAtmoAirExtras & o );
//! MODULES1 10b-4: the drawn sky's night floor (the airglow x the night sky's floor gain) at the zenith, scene units,
//! as the last sky frame drew it; unit = scene units per unit floor. False with no sky drawn or no floor.
bool wwAtmoNightFloorScene( float out[3], float * unit );
/*! MODULES1 round 10 (bungo 11-11: "our physical sky is meant to be used day and night"): ONE night sky, the physical
 *  one, shown brighter by one readable-night factor. The stage (lookdevstage.cpp computeLight) sets it per light; every
 *  reader of the sky's scattered light takes the same gain: the drawn sky and the probes' capture (wwAtmoDrawSky), the
 *  RTXGI miss sky (rtddgicell.cpp), the ambient axes, the night air and the far horizon (lookdevstage.cpp), the 2D cloud
 *  layers (cloudvol.cpp). The moon's direct light is never lifted. mode 0 = on, 1 = the red WW_NIGHTSKY_RED=physical
 *  (gain 1), 2 = the red WW_NIGHTSKY_RED=record (gain 1 + the record dome's crossfade, round 7). */
struct WwNightSky
{
	int mode = 1;
	float gain = 1.0f;	//!< on the moon's scattered light: 1 + (factor - 1) x share
	float floorGain = 1.0f;	//!< on the night floor (airglow): the same rule in the moon's own unit
	float share = 0.0f;	//!< the night's share of the light, 0 by day
	float stops = 2.0f;	//!< WW_NIGHTSKY_STOPS: stops under the weather's Day key
	float factor = 1.0f;	//!< the full factor at night share 1
	float lightK = 0.0f;	//!< the light's own unit (luminance of the key / the air's transmittance toward it), 0 = unknown
	float phase = 1.0f;	//!< the moon's phase share the factor cancels
};
void wwAtmoSetNightSky( const WwNightSky & n );
const WwNightSky & wwAtmoNightSky();
enum { WwNsDrawn = 0, WwNsVolumes, WwNsAmbient, WwNsAir, WwNsProbes, WwNsFar, WwNsClouds, WwNsCount };
//! a consumer reports the unit (scene units per unit sky) and the level it took; prints the one `night sky:` line on a change
void wwAtmoNightSkyGot( int who, float unit, float level );
//! SHAFTS1b: where the last sky's haze rung came from: "recx", "clearday" (a clear weather's aerosol) or "record"
const char * wwAtmoHazeSource();

//! the CPU transmittance (the LUT's math) from height km along cos zenith, haze from the last drawn frame
void wwAtmoTransmittance( float heightKm, float cosZenith, float out[3] );
//! lane WEATHERRECX4: the luminance transmittance of the clear-day reference air at the zenith (atmosphere.sunIlluminance)
float wwAtmoClearZenithTransmittance();

/* lane SKYA (ATMO2): the aerial perspective (Hillaire 2020 sec. 5.4), a froxel volume over the view built with the
 * sky's own medium and LUTs, read by every surface through lookdev_fog.glsl's wwFog (near geometry, the far LOD, the
 * far cards: one linear frame). Row Render > Scene > Aerial Perspective: Off / On, ships Off, needs Physical Sky on.
 * Pin WW_ATMO_AP (0/1), red WW_ATMO_AP_RED = nosunt | double. With the cell fog on, the fog keeps only the share
 * the air has not already taken (combined transmittance = min of the two: no haze counted twice). */
int wwAtmoAp();
void wwAtmoSetAp( int on );	//!< refused while WW_ATMO_AP pins it
bool wwAtmoApPinned();
void wwAtmoApFrame();	//!< the frame's start: last frame's volume is no longer valid
bool wwAtmoApActive();	//!< this frame drew a volume (Renderer then picks the fog program with the Fog row off)
void wwAtmoApUniforms( Scene * scene );	//!< the current program's atAp* uniforms and its sampler (unit AtmoAp)

/* lane SKYA (ATMOSUN1): the key light and the ambient coloured by the air (Hillaire 2020 sec. 4: the sun's light at
 * the ground = its light at the top of the air x the transmittance toward it). Row Render > Scene > Sunlight From Sky:
 * Off / Tint (the weather's brightness, the air's colour) / Full (the air's colour and brightness); ships Off, needs
 * Physical Sky on. Pin WW_ATMO_SUN (off|tint|full or 0..2), red WW_ATMO_SUN_RED = flat (a low sun no warmer). */
int wwAtmoSun();	//!< the row: 0 Off / 1 Tint / 2 Full
void wwAtmoSetSun( int mode );	//!< refused while WW_ATMO_SUN pins it
bool wwAtmoSunPinned();
int wwAtmoSunKey();	//!< 0 when it changes nothing; else a memo key of the mode and red (lookdevstage's light cache)
//! the light toward cos zenith muLight (the sun, or the moon by night); fog = the weather fog's Far, Max, Height Mid,
//! Height Range; keyLum45 = the weather's Day (Night) key luminance. False (nothing changed) when the row is Off.
bool wwAtmoKeyLight( float muLight, const float fog[4], float keyLum45, float sun[3], float amb[3], float dalc[6][3] );

/* lane SKYA (NIGHT1): the moon's phase in its light (Krisciunas & Schaefer 1991: a quarter moon ~0.09 of the full),
 * the night key light and the sky's moonlight both; the stars and the moon disc dimmed and reddened toward the
 * horizon by the air (T(mu) / T(zenith)). Row Render > Scene > Moon Phase and Stars: Off / On, ships Off, needs
 * Physical Sky on. Pin WW_ATMO_NIGHT (0/1), red WW_ATMO_NIGHT_RED = nophase | noext. The phase is the engine's
 * (esmweather wwMoonPhase on the game day). */
int wwAtmoNight();
void wwAtmoSetNight( int on );	//!< refused while WW_ATMO_NIGHT pins it
bool wwAtmoNightPinned();
bool wwAtmoNightOn();	//!< the row on and the Physical Sky on
int wwAtmoNightKey( int phase );	//!< 0 when off; else a memo key of the phase and red (lookdevstage's light cache)
float wwAtmoMoonFactor( int phase );	//!< the moon's light against the full moon's (1 when off)
/* lane SKYDISC1 (bungo 10-27): with the Physical Sky on, our sun disc (real size, limb darkened, colour through the air,
 * no glare card) and our moon globe (NASA albedo + relief, lit from the sun's direction, earthshine) replace the vanilla
 * sun quad, glare and moon billboards; Physical Sky Off = the vanilla sun and moons as before. No row of its own. Red
 * WW_ATMO_DISC_RED = vanilla (the old disc and the moon billboards with the Physical Sky on) | nophase (the moon lit as
 * full whatever the sun). The moon's light follows the drawn moon's phase angle (wwAtmoMoonFactorDeg). */
bool wwAtmoDiscs();	//!< the Physical Sky on and the red not "vanilla"
bool wwAtmoDiscRed( const char * word );
float wwAtmoMoonFactorDeg( float alphaDeg );	//!< wwAtmoMoonFactor at a phase angle in degrees (1 when off)
void wwAtmoStarExtinction( float mu, float out[3] );	//!< T(mu) / T(1) from the drawn sky's haze (1 when off)

/* lane SKYA (EXPO1): the eye adaptation counts the sky. The imagespace measure averages the cell-lit pixels only;
 * with this row on, the rest of the frame counts at the sky's mean over the upper hemisphere (solid-angle weighted,
 * from the sky-view tables read back a frame late), in the sky pass's scene units. Row Render > Scene > Exposure From
 * Sky: Off / On, ships Off, needs Physical Sky on. Pin WW_ATMO_EXPO (0/1), red WW_ATMO_EXPO_RED = skyzero | zenithw. */
int wwAtmoExpo();
void wwAtmoSetExpo( int on );	//!< refused while WW_ATMO_EXPO pins it
bool wwAtmoExpoPinned();
//! the adapted mean: sceneMean over `counted` of `total` pixels, the rest at the sky's mean (sceneMean when off)
float wwAtmoAdapted( float sceneMean, int counted, int total );
/* lane SKY2B (EXPO2): the same from the measure's quarter mip (rgb = light, a = the lit share): the sky's share of each
 * texel is looked up along that texel's own ray, so only the sky in view counts. Red WW_ATMO_EXPO_RED=hemi = EXPO1. */
float wwAtmoAdaptedInView( Scene * scene, float sceneMean, const float * px, int qw, int qh );

/* lane SKYA (ATMOCHECK1): the Sky Color row. Physical = the model's color (today's); Weather Tint keeps the physical
 * sky's luminance (the light, the exposure and the bloom see the same brightness) and takes the weather's own sky
 * colors at each elevation (the dome's Horizon / Sky-Lower / Sky-Upper blend). Row Render > Scene > Sky Color, ships
 * Physical, needs Physical Sky on. Pin WW_ATMO_TINT (physical|weather or 0/1), red WW_ATMO_TINT_RED = flat. */
int wwAtmoTint();
void wwAtmoSetTint( int mode );	//!< refused while WW_ATMO_TINT pins it
bool wwAtmoTintPinned();
bool wwAtmoTintRedFlat();	//!< the red: the horizon's color at every elevation (the gradient lost)
//! SKY2B (SKYTINT2) red WW_ATMO_TINT_RED=physical: the aerial perspective and the ambient keep the physical color
bool wwAtmoTintRedPhysical();
/* LATE 7: this hour's weather sky (Sky-Upper, linear) is green-dominant and yellow (G >= R, G >= B, B < 0.75 G,
 * B < R): the 11 radstorm / Glowing Sea weathers of the 107 (notes/modules1/tools/glowsky_census.py). Such a sky
 * draws Weather Tint unless WW_ATMO_TINT pins the row; red WW_ATMO_TINT_RED=noglow. */
void wwAtmoSetGlowSky( bool glow );
//! the Sky Color the frame draws: the row, or Weather Tint under a glowing sky
int wwAtmoTintDrawn();

/* lane SKYA (SKYGI1): the probes' sky light from the physical sky. The probe bake's sky term (src/features/gi/probesky.h, lane
 * SKYPIC1) integrates a 6-face capture of the drawn sky; with this row on and Physical Sky on, the capture draws the
 * physical sky (its sky-view LUTs, no sun disc: the sun is the bake's own term) in place of the weather dome. Row
 * Render > Scene > GI Sky From Physical Sky: Off / On, ships Off; Off (or Physical Sky Off) = today's capture, key
 * and bake byte for byte. Pin WW_ATMO_GI (0/1), red WW_ATMO_GI_RED = dome (the row on, the dome still captured). */
int wwAtmoGi();
void wwAtmoSetGi( int on );	//!< refused while WW_ATMO_GI pins it
bool wwAtmoGiPinned();
bool wwAtmoGiActive();	//!< the row on and Physical Sky on: the capture takes the physical sky
bool wwAtmoGiRedDome();
bool wwAtmoGiRedCamZ();	//!< SKY3 red: the capture from the view camera's height, not the probes'
/*! MODULES1 R6-12 b: the Sun and Moon Size row, 0 Physical (the true angular sizes) / 1 Medium (round 10: the
 *  moon 4 degrees across, the sun the same share of the way to its Game size) / 2 Game (the record's own discs) /
 *  3 Large (Game x 1.5); pin WW_ATMO_BODYSIZE (physical, medium, game, large or 0..3); ships Medium. A value stored
 *  before round 10 reads one step smaller (old Game = Medium, old Large = Game). The drawn disc and its glare only: the light,
 *  the shadows' penumbra and the sky never read it. */
int wwAtmoBodySize();
void wwAtmoSetBodySize( int v );	//!< refused while WW_ATMO_BODYSIZE pins it
//! the game's own discs (tan of the half-angle: the record's quad x the art's disc share); the stage hands them per frame
void wwAtmoSetBodyGame( float sunTanHalf, float moonTanHalf );
//! the drawn disc's radius over the true one (1 = Physical)
float wwAtmoBodyScale( bool moon );

QString wwAtmoSummary();

/* lane FIX1101A (atmo, LATE ITEM 15c cause 10): a test camera white balance for bungo's three-way sheet (not a default).
 * WW_CELL_WB (read per call, live): empty / off = 1, 1, 1 (the shipped picture, the shader multiplies by exactly 1);
 * day45 = balanced to the 45-degree sun's daylight through the last drawn sky's air, gain = lum(T45) / T45 per channel
 * (the weather's neutral Day key is that sun: a 45-degree sun then lights a white wall white); "r,g,b" = explicit gains.
 * cell_lights.glsl cellImageSpace multiplies the exposed linear light by it (uniform cellIsWbD = gain - 1). */
//! Wave 150D.3B: pure-Vulkan native atmosphere LUT & aerial-perspective keys (zero GL)
struct WwAtmoNativeKeys
{
	bool valid = false;
	std::uintptr_t transKey = 0, msKey = 0, sunViewKey = 0, moonViewKey = 0, apKey = 0;
	int viewW = 0, viewH = 0;
	int apW = 0, apH = 0, apN = 0;
	float apMaxKm = 16.0f, apKmPerView = 0.0f, apCamR = 0.0f;
	float apProj[4] = {};
	float apDouble = 0.0f;
	int apSkyRule = 4;
};
WwAtmoNativeKeys wwAtmoNativeKeys();
std::uintptr_t wwAtmoApNativeKey();
std::uintptr_t wwAtmoTransNativeKey();
//! pure-Vulkan native physical sky pass (globalUboBytes: 336B GlobalUniforms; viewMat 3x3 / projMat 4x4 optional)
bool wwAtmoDrawSkyNative( Scene * scene, const WwAtmoInputs & in, const void * globalUboBytes,
	const float viewMat[9] = nullptr, const float projMat[16] = nullptr, QString * line = nullptr );

void wwAtmoWbGain( float out[3] );

#endif
