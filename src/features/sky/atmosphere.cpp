#include "features/sky/atmosphere.h"
#include "features/sky/atmomath.h"
#include "features/weather/weatherrecx.h"	// lane WX1: the weather .recx atmosphere block
#include "features/weather/weatherrecxmath.h"	// SHAFTS1b: hazeFromVisibility for the clear-day aerosol
#include "features/weather/weatherrecxwire.h"	// lane WEATHERRECX4: atmosphere.multiScattering
#include "features/clouds/cloudmath.h"
#include "features/clouds/cloudvol.h"	// Wave 317n: the deck's light under it, for the aerial perspective	// SHAFTS1b: the WTHR class flags
#include "gl/lookdevstage.h"	// SHAFTS1b: the Lookdev weather's class
#include "features/sky/skydisc.h"
#include "features/sky/moonlight.h"	// lane FIX1101A (moon): the disc's gain through the air
#include "features/exposure/physunits.h"	// lane PHYSUNITS1: real units
#include "features/air/cellvolair.h"	// lane FIX1101A (moon): the air's medium for that gain
#include "wwswitch.h"
#include "features/shared/glstatememo.h"	// lane EMPTY240 R11-2: the sky's state reads kept
#include "features/shared/camunired.h"	// lane EMPTY240 R12-1: the sun key's red kept
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED
#include "wwsyncwait.h"	// lane EMPTY240 R4-2: the waits by name
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI3: the units bound without a unit ask
#include "gl/glscene.h"
#include "gl/renderer.h"
#include "harnesswindow.h"

#include <QHash>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <string>

#include "features/exposure/cellhdr.h"	// lane VKSKY1: wwCellHdrVkToneColor, wwCellHdrFrameSize
#include "features/vkframe/vkpresent.h"	// lane VKSKY1: the sky on the present device
#include "features/vkframe/vkobjmesh.h"	// Wave 151A: directCacheGen() teardown guard for AtNative

//! lane VKSKY1 (glcontext.cpp): the bytes the global uniform buffer holds for this context, null when not known
const void * wwGlobalUboBytes( const NifSkopeOpenGLContext * ctx );

// lane ATMO1: the physical sky (atmosphere.h). The constants are Hillaire 2020's Earth (tests/features/sky/atmo_model.py).

namespace
{

using namespace WwAtmoMath;	// lane SKYA: the constants and the CPU math, shared with the offline unit test

/* lane WEATHERRECX1 (bungo 11-06: light comes only from the physical sky and its scattering): the Physical Sky (Ultra),
 * Aerial Perspective, Sunlight From Sky (Full), Moon Phase and Stars and GI Sky rows ship ON, under new keys so an old
 * stored OFF does not stick. Red WW_WEATHER_RECORD_RED: sky = the Weather Tint sky colour, sun = Sunlight From Sky
 * off, ambient = GI Sky off (the record's painted light, as before) */
constexpr const char * kKey = "Settings/Render/Scene/Physical Sky 2";
constexpr const char * kApKey = "Settings/Render/Scene/Aerial Perspective 2";
constexpr const char * kSunKey = "Settings/Render/Scene/Sunlight From Sky 2";	// lane SKYA (ATMOSUN1)
constexpr const char * kNightKey = "Settings/Render/Scene/Moon Phase and Stars 2";	// lane SKYA (NIGHT1)
constexpr int kTierDef = 4, kApDef = 1, kSunDef = 2, kNightDef = 1, kGiDef = 1;	// lane WEATHERRECX1
constexpr const char * kExpoKey = "Settings/Render/Scene/Exposure From Sky";	// lane SKYA (EXPO1)
constexpr const char * kTintKey = "Settings/Render/Scene/Sky Color";	// lane SKYA (ATMOCHECK1)
constexpr const char * kGiKey = "Settings/Render/Scene/GI Sky From Physical Sky 2";	// lane SKYA (SKYGI1)
constexpr const char * kBodyKey = "Settings/Render/Scene/Sun and Moon Size";	// MODULES1 R6-12 b
constexpr int kBodyDef = 1;	// Medium (MODULES1 round 10; it was Game, now step 2)
static_assert( kTintN == 17, "WwAtmoInputs::tint and atmo_sky.frag atTint[17]" );
constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP
constexpr int kTransW = 256, kTransH = 64;
/* lane SKYA (ATMO2): the aerial-perspective volume's reach. A Fallout 4 worldspace is ~4 km across (64 cells of
 * 58.5 m) and its far LOD a few km more: 16 km covers it with slice 0's centre at 4 m (quadratic slices) */
// Wave 261: 32 km (~2.24M game units) covers Fallout 76's ~16.5 km corner-to-corner map diagonal with 2x headroom.
constexpr float kApMaxKm = 32.0f;
// the disc's display cap (scene units): bloom (post) still sees a bright disc, never an unbounded one
constexpr float kDiscCap = 48.0f;

struct AtState
{
	bool init = false;
	quint64 liveGen = 0;
	int tier = 0;
	bool pinned = false;
	float haze[3] = { 0.0f, 1.0f, 0.0f };	// last drawn: ground extinction /km, scale height km, plateau top km
	float discAirLast[2] = { 1.0f, 1.0f };	// lane FIX1101A (moon): the sun disc's and our globe's gain through the air
	QString last = QStringLiteral( "off" );
	int ap = 0;	// lane SKYA (ATMO2): the Aerial Perspective row, 0 Off / 1 On (pin WW_ATMO_AP)
	bool apPinned = false;
	int sun = 0;	// lane SKYA (ATMOSUN1): the Sunlight From Sky row, 0 Off / 1 Tint / 2 Full (pin WW_ATMO_SUN)
	bool sunPinned = false;
	int night = 0;	// lane SKYA (NIGHT1): the Moon Phase and Stars row, 0 Off / 1 On (pin WW_ATMO_NIGHT)
	bool nightPinned = false;
	float extHaze[4] = { -1.0f, -1.0f, -1.0f, -1.0f };	// NIGHT1: the haze (+ red) the extinction table was built for
	float ext[33][3] = {};	// T(mu) / T(1) at mu = 0, 1/32 .. 1
	int expo = 0;	// lane SKYA (EXPO1): the Exposure From Sky row, 0 Off / 1 On (pin WW_ATMO_EXPO)
	bool expoPinned = false;
	float skyMean = -1.0f;	// EXPO1: the sky's mean luminance over the upper hemisphere, scene units (< 0 = none)
	quint64 frame = 0, skyFrame = 0;	// EXPO1: the frame count (wwAtmoApFrame) and the frame skyMean was read in
	int tint = 0;	// lane SKYA (ATMOCHECK1): the Sky Color row, 0 Physical / 1 Weather Tint (pin WW_ATMO_TINT)
	bool tintPinned = false;
	bool tintDrawn = false;	// SKY2B (SKYTINT2): the last sky drew Weather Tint (the dome resolved): the ambient keeps the weather's color
	bool tintEnv = false;	// LATE 7: WW_ATMO_TINT is set (a pin keeps its value even under a glowing sky)
	bool glowSky = false;	// LATE 7: this hour's weather sky is one the physical model cannot make (wwAtmoSetGlowSky)
	int gi = 0;	// lane SKYA (SKYGI1): the GI Sky From Physical Sky row, 0 Off / 1 On (pin WW_ATMO_GI)
	bool giPinned = false;
	int bodySize = 0;	// MODULES1 R6-12 b: the Sun and Moon Size row (pin WW_ATMO_BODYSIZE)
	bool bodySizePinned = false;
	float gameSun = 0.0f, gameMoon = 0.0f;	// the game's own discs, tan of the half-angle (0 = not handed yet)
};

//! lane SKYA: one row's value from its pin (already read by the caller: the survey needs literal names), a harness
//! run (0, pinned) or its QSettings key
int rowValue( const QString & pin, const char * key, const QStringList & names, bool & pinned, int def = 0 )
{
	const QString e = pin.trimmed().toLower();
	pinned = true;
	if ( !e.isEmpty() ) {
		bool ok = false;
		const int v = e.toInt( &ok );
		if ( ok )
			return std::clamp( v, 0, int( names.size() ) - 1 );
		const int i = int( names.indexOf( e ) );
		return i >= 0 ? i : 0;
	}
	if ( wwHarnessRun() )
		return 0;
	pinned = false;
	return std::clamp( QSettings().value( QLatin1StringView( key ), def ).toInt(), 0, int( names.size() ) - 1 );
}

AtState & as()
{
	static AtState s;
	if ( !s.init || wwSwitchMovedFor( s.liveGen, { "WW_ATMO" } ) ) {
		s.init = true;
		s.liveGen = wwSwitchGen();
		s.pinned = false;
		const QString e = wwEnvStr( "WW_ATMO" ).trimmed().toLower();
		if ( !e.isEmpty() ) {
			bool ok = false;
			const int v = e.toInt( &ok );
			s.tier = ok ? std::clamp( v, 0, 4 )
				: e == QLatin1StringView( "low" ) ? 1 : e == QLatin1StringView( "medium" ) ? 2
				: e == QLatin1StringView( "high" ) ? 3 : e == QLatin1StringView( "ultra" ) ? 4 : 0;
			s.pinned = true;
		} else if ( wwHarnessRun() ) {
			s.tier = 0;	// a harness measures what it pins
			s.pinned = true;
		} else {
			s.tier = std::clamp( QSettings().value( QLatin1StringView( kKey ), kTierDef ).toInt(), 0, 4 );
		}
		// lane SKYA (ATMO2): the Aerial Perspective row (the prefix above re-reads it live)
		const QString a = wwEnvStr( "WW_ATMO_AP" ).trimmed().toLower();
		s.apPinned = true;
		if ( !a.isEmpty() )
			s.ap = ( a == QLatin1StringView( "1" ) || a == QLatin1StringView( "on" ) ) ? 1 : 0;
		else if ( wwHarnessRun() )
			s.ap = 0;
		else {
			s.apPinned = false;
			s.ap = QSettings().value( QLatin1StringView( kApKey ), kApDef ).toInt() ? 1 : 0;
		}
		// lane SKYA: the rows after ATMO2 (the same prefix re-reads them live)
		s.sun = rowValue( wwEnvStr( "WW_ATMO_SUN" ), kSunKey, { "off", "tint", "full" }, s.sunPinned, kSunDef );
		s.night = rowValue( wwEnvStr( "WW_ATMO_NIGHT" ), kNightKey, { "off", "on" }, s.nightPinned, kNightDef );
		s.expo = rowValue( wwEnvStr( "WW_ATMO_EXPO" ), kExpoKey, { "off", "on" }, s.expoPinned );
		s.tint = rowValue( wwEnvStr( "WW_ATMO_TINT" ), kTintKey, { "physical", "weather" }, s.tintPinned );
		s.tintEnv = !wwEnvStr( "WW_ATMO_TINT" ).trimmed().isEmpty();
		s.gi = rowValue( wwEnvStr( "WW_ATMO_GI" ), kGiKey, { "off", "on" }, s.giPinned, kGiDef );
		s.bodySize = rowValue( wwEnvStr( "WW_ATMO_BODYSIZE" ), kBodyKey, { "physical", "medium", "game", "large" }, s.bodySizePinned, kBodyDef );
		// lane WEATHERRECX1: the record reds hand a light channel back to the WTHR record (an unpinned row only)
		const unsigned rr = wwWeatherRecordChannels( wwEnvStr( "WW_WEATHER_RECORD_RED" ) );
		if ( ( rr & WwRecSky ) && !s.tintPinned )
			s.tint = 1;
		if ( ( rr & WwRecSun ) && !s.sunPinned )
			s.sun = 0;
		if ( ( rr & WwRecAmbient ) && !s.giPinned )
			s.gi = 0;
	}
	return s;
}

// lane EMPTY240 R11-2: the reds' words taken once a live set (build 86 trimmed and lowered them ~20 times a frame)
bool red( const char * word )
{
	WW_SWITCH_STATIC( QString, w, wwEnvStr( "WW_ATMO_RED" ).trimmed().toLower() );
	return w == QLatin1StringView( word );
}

/* LATE 7 (bungo: the radstorm is not green): the Sky Color the frame draws. A glowing sky (the radstorms, the
 * Glowing Sea: wwAtmoSetGlowSky) takes Weather Tint whatever the row says, so the record's sky, air and ambient
 * colors are drawn, not the physical blue; a WW_ATMO_TINT pin keeps its value. Red WW_ATMO_TINT_RED=noglow. */
int tintNow( const AtState & s )
{
	if ( s.tint > 0 )
		return s.tint;
	const bool glow = s.glowSky && !s.tintEnv
		&& wwEnvStr( "WW_ATMO_TINT_RED" ).trimmed().toLower() != QLatin1StringView( "noglow" );
	return glow ? 1 : 0;
}

//! lane SKYA (ATMO2): the aerial perspective's reds: nosunt (the in-scatter ignores the sun's transmittance), double
//! (the cell fog laid over the full aerial perspective: the haze counted twice)
bool apRed( const char * word )
{
	return wwEnvStr( "WW_ATMO_AP_RED" ).trimmed().toLower() == QLatin1StringView( word );
}

/* SHAFTS1b (manager ruling 11-03, bungo's c3 haze): the fog record is the game's art fog, not a measurement. A clear
 * weather (WTHR class Pleasant only, no precipitation) takes the haze rung from a physical aerosol instead: clear
 * continental noon, 30 km visibility (Mie extinction ~0.11 /km over the clear air's 0.018). A weather .recx
 * atmosphere.visibility (metres, recx/SPEC.md) still wins; every other weather keeps the record's fog. Red
 * WW_CELL_AIR_RED=recordhaze: the record for every weather (today's rule). */
constexpr float kClearDayVisM = 45000.0f;	// bungo1 AtmosphereMath.h kClearDayVisibilityM (spec 20 4.1; was 30 km)
//! lane WEATHERRECX4: atMsOn = atmosphere.multiScattering (1 unset; 0 under the red noms, which wins)
float msOnOf( bool noMs )
{
	return WwRecxWire::multiScatter( noMs ? 0.0f : 1.0f, wwWeatherRecx().multiScattering );
}
const char * g_hazeSrc = "record";
float g_airglow = 1.0f;	// lane WEATHERRECX1: atmosphere.airglow (the hazeType's; 1 = the night floor as before)
WwNightSky g_night;	// MODULES1 round 10: the one night sky's factor (atmosphere.h)
float g_nsUnit[WwNsCount] = {}, g_nsLevel[WwNsCount] = {};

void clearDayHaze( float haze[3], bool recordHasFog )
{
	g_hazeSrc = "record";
	const bool recordRed = wwEnvStr( "WW_CELL_AIR_RED" ).toLower().split( QLatin1Char( ',' ) ).contains( QStringLiteral( "recordhaze" ) );
	unsigned f = 0, th = 0;
	int precip = 0;
	if ( !recordRed && wwLookdevWeatherClass( f, th, nullptr, &precip ) && ( f & WwCloudMath::kWxPleasant )
		&& !( f & ( WwCloudMath::kWxCloudy | WwCloudMath::kWxRainy | WwCloudMath::kWxSnow ) ) && precip == 0 ) {
		haze[0] = WwWeatherRecxMath::hazeFromVisibility( kClearDayVisM, kRay[1] + kMieE );
		g_hazeSrc = "clearday";
	}
	wwWeatherRecxHaze( haze, recordHasFog, kRay[1] + kMieE );
	const WwWeatherRecx & r = wwWeatherRecx();
	if ( r.on && r.visibilityM >= 0.0f && !( r.recordFirst && recordHasFog ) )
		g_hazeSrc = "recx";
	/* lane WEATHERRECX1: the haze's make-up from the .recx (hazeType at its humidity; SPEC.md 1.3): albedo per channel,
	 * the Angstrom slope on the extinction (550 nm unchanged: visibility stays the only thickness), g, airglow. None
	 * (row off, red fog): the grey haze before 1.3 */
	HazeOptics & ho = hazeOptics();
	ho = HazeOptics();
	ho.greyMs = red( "greyms" );	// NIGHTHAZE1: the CPU twin's old grey haze scatter (atmomath.h skyMedium)
	ho.rgb680 = red( "rgb680" );	// SKYLIGHT1: the medium at 680 / 550 / 440 nm (atmomath.h kRayBand)
	g_airglow = 1.0f;
	float alb[3], ang = 0.0f, g = kMieG, glow = 1.0f;
	if ( wwWeatherRecxHazeOptics( alb, ang, g, glow ) ) {
		const float * lambda = hazeLambda();	// SKYLIGHT1: the band's aerosol wavelength (red rgb680: 680 nm)
		for ( int c = 0; c < 3; c++ ) {
			ho.albedo[c] = std::clamp( alb[c], 0.0f, 1.0f );
			ho.spec[c] = std::pow( lambda[c] / 550.0f, -ang );
		}
		ho.g = std::clamp( g, 0.0f, 0.95f );
		g_airglow = std::clamp( glow, 0.0f, 10.0f );
	}
	/* NIGHTHAZE1 (bungo 11-11, UE's volumetric fog): the colour filters and the last-resort overrides, one source for
	 * the sky, the near air (cellvolair.cpp) and the clouds (cloudvol.cpp). The glow unset = the airglow excess as the
	 * 557.7 nm line (the night floor's law as before); red WW_ATMO_RED=glowgrey: no glow */
	if ( g_airglow > 1.0f )
		for ( int c = 0; c < 3; c++ )
			ho.glow[c] = ( g_airglow - 1.0f ) * kGreenLine5577[c];
	float fg[3], ca[3], ins[3], dir[3], dExp = 4.0f, dStart = 0.0f;
	if ( wwWeatherRecxAirFilters( fg, ca, ins, dir, dExp, dStart ) ) {
		ho.glowSet = fg[0] >= 0.0f;
		for ( int c = 0; c < 3; c++ ) {
			if ( ho.glowSet )
				ho.glow[c] = fg[c];
			ho.cloudAlbedo[c] = std::clamp( ca[c], 0.0f, 1.0f );
			ho.inscatter[c] = ins[c];
			ho.dir[c] = dir[c];
		}
		ho.dirExp = dExp;
		ho.dirStart = dStart;
	}
	if ( red( "glowgrey" ) ) {
		ho.glowSet = false;
		ho.glow[0] = ho.glow[1] = ho.glow[2] = 0.0f;
	}
	// one line when the filters move, one per override a file sets (bungo: "for very special cases, so mostly unused")
	static QString lastF, lastI, lastD;
	const QString lf = QStringLiteral( "air filters: haze albedo %1,%2,%3 glow %4,%5,%6 (%7) clouds.albedo %8,%9,%10 "
		"(sky, near air and clouds read these; red WW_ATMO_RED=glowgrey)" ).arg( double( ho.albedo[0] ), 0, 'f', 3 )
		.arg( double( ho.albedo[1] ), 0, 'f', 3 ).arg( double( ho.albedo[2] ), 0, 'f', 3 ).arg( double( ho.glow[0] ), 0, 'g', 4 )
		.arg( double( ho.glow[1] ), 0, 'g', 4 ).arg( double( ho.glow[2] ), 0, 'g', 4 )
		.arg( ho.glowSet ? QStringLiteral( "file" ) : QStringLiteral( "hazeType airglow" ) )
		.arg( double( ho.cloudAlbedo[0] ), 0, 'f', 3 ).arg( double( ho.cloudAlbedo[1] ), 0, 'f', 3 )
		.arg( double( ho.cloudAlbedo[2] ), 0, 'f', 3 );
	if ( lf != lastF ) {
		lastF = lf;
		fprintf( stderr, "%s\n", qPrintable( lf ) );
	}
	const QString li = ho.inscatter[0] + ho.inscatter[1] + ho.inscatter[2] > 0.0f
		? QStringLiteral( "air override: inscatterColor %1,%2,%3 set by the weather file (a flat colour the fog adds, sky "
			"haze and near air; last resort)" ).arg( double( ho.inscatter[0] ), 0, 'g', 4 ).arg( double( ho.inscatter[1] ), 0, 'g', 4 )
			.arg( double( ho.inscatter[2] ), 0, 'g', 4 ) : QString();
	if ( li != lastI ) {
		lastI = li;
		if ( !li.isEmpty() )
			fprintf( stderr, "%s\n", qPrintable( li ) );
	}
	const QString ld = ho.dir[0] + ho.dir[1] + ho.dir[2] > 0.0f
		? QStringLiteral( "air override: directionalInscatter %1,%2,%3 exponent %4 start %5 m set by the weather file (a glow "
			"around the sun or moon, sky haze and near air; last resort)" ).arg( double( ho.dir[0] ), 0, 'g', 4 )
			.arg( double( ho.dir[1] ), 0, 'g', 4 ).arg( double( ho.dir[2] ), 0, 'g', 4 ).arg( double( ho.dirExp ), 0, 'g', 4 )
			.arg( double( ho.dirStart ), 0, 'g', 6 ) : QString();
	if ( ld != lastD ) {
		lastD = ld;
		if ( !ld.isEmpty() )
			fprintf( stderr, "%s\n", qPrintable( ld ) );
	}
}

//! lane SKYA (NIGHT1): nophase (the moon's light at every phase = the full moon's), noext (the stars and the moon disc
//! not dimmed toward the horizon)
bool nightRed( const char * word )
{
	WW_SWITCH_STATIC( QString, w, wwEnvStr( "WW_ATMO_NIGHT_RED" ).trimmed().toLower() );
	return w == QLatin1StringView( word );
}

//! lane SKYA (EXPO1): skyzero (the sky counted as nothing), zenithw (the hemisphere mean not weighted by solid angle)
bool expoRed( const char * word )
{
	WW_SWITCH_STATIC( QString, w, wwEnvStr( "WW_ATMO_EXPO_RED" ).trimmed().toLower() );
	return w == QLatin1StringView( word );
}

struct Target
{
	GLuint tex = 0, fbo = 0;
	int w = 0, h = 0;
};

struct Volume	// lane SKYA (ATMO2): the aerial-perspective froxels, RGBA16F 3D, one FBO a slice at a time
{
	GLuint tex = 0, fbo = 0;
	int w = 0, h = 0, n = 0;
	bool valid = false;	// drawn this frame (wwAtmoApFrame clears it)
	bool layered = false;	// lane PERFFIX3: the last build was one layered draw (false: a draw a slice)
	bool layeredRefused = false;	// lane PERFFIX3: the layered target was incomplete once: a draw a slice from then on
	float view[9] = {};	// the view rotation and projection it was built for: other views (probes) read none
	float proj[4] = {};	// P00, P11, P20, P21
	float kmPerView = 0.0f;
	float camR = 0.0f;	// km from the planet's centre (the sky's air reads the transmittance LUT from here)
	GLuint attached = 0;	// lane EMPTY240 R11-2: the texture the layered target holds and passed its status check (0: none)
};

struct AtGpu
{
	Target trans, ms, sunView, moonView;
	Volume ap;
	QString transKey, msKey;
	GLuint q[4] = { 0, 0, 0, 0 };	// two timestamp pairs, read a frame late
	bool pending[2] = { false, false };
	int cur = 0;
	double ms_ = -1.0;
	int frames = 0;
	// lane SKYA (EXPO1): the sun's and the moon's sky-view tables read back a frame late (no stall), with the scales
	// and the size they were drawn with
	GLuint pbo[2] = { 0, 0 };
	GLsync fence = nullptr;
	bool skyPending = false;	// lane PERFFIX6: the fence polled not done (the read buffers in flight)
	int rbW = 0, rbH = 0;
	float rbSunK = 0.0f, rbMoonK = 0.0f, rbCamR = 0.0f;
	float rbLight[2][3] = {};	// SKY2B (EXPO2): the sun's and the moon's directions the queued tables were drawn for
	// EXPO2: CPU copies of the last read-back tables, so the measure can look up the sky pixels actually in view
	std::vector<float> tab[2];
	int tabW = 0, tabH = 0;
	float tabK[2] = { 0.0f, 0.0f }, tabCamR = 0.0f, tabLight[2][3] = {};
	quint64 tabFrame = 0;
	quint64 rbDue = 0;	// lane EMPTY240 R10-2: the frame the next read-back may be queued at
	bool timed = false;	// lane EMPTY240 R10-2: this draw took the timer pair
};

/* lane EMPTY240 R10-2: build 83 queued the sky-view read-back (orphan + glGetTexImage, map, copy, the 24 x 24 mean) and
 * the sky's timer pair every frame (sky 0.77 ms CPU). The tables feed the exposure, which adapts over seconds: a read-back
 * every 4th frame, the timer pair 1 frame in 8; the readers' stale window grows to match. Red WW_SKYREAD_RED=1: every frame */
bool skyReadRed()
{
	const bool r = wwEnvInt( "WW_SKYREAD_RED" ) == 1;
	static int said = -1;
	if ( said != int( r ) ) {
		said = int( r );
		fprintf( stderr, "atmo read-back: the sky-view tables every %s frame, the timer pair %s%s\n", r ? "" : "4th",
			r ? "every frame" : "1 frame in 8", r ? " (WW_SKYREAD_RED=1)" : "" );
	}
	return r;
}

quint64 skyReadEvery()
{
	return skyReadRed() ? 1u : 4u;
}

QHash<Renderer *, AtGpu> & gpus()
{
	static QHash<Renderer *, AtGpu> g;
	return g;
}

AtGpu * g_last = nullptr;
WwAtmoFrame g_frame;	// lane CLOUD2

bool ensure( NifSkopeOpenGLContext::GLFunctions * fn, Target & t, int w, int h )
{
	if ( t.tex && t.w == w && t.h == h )
		return true;
	if ( !t.fbo )
		fn->glGenFramebuffers( 1, &t.fbo );
	if ( t.tex )
		fn->glDeleteTextures( 1, &t.tex );
	fn->glGenTextures( 1, &t.tex );
	fn->glBindTexture( GL_TEXTURE_2D, t.tex );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0 );
	const GLenum one = GL_COLOR_ATTACHMENT0;
	fn->glDrawBuffers( 1, &one );
	t.w = w;
	t.h = h;
	return fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
}

void quad( Renderer * r )
{
	static const float q[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = q;
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
}

float g_ozone = 1.0f;	// lane WX1: atmosphere.ozone of the drawn sky (1 = the record's air, exact)

void medium( NifSkopeOpenGLContext::Program * p, const float haze[3], bool noOzone )
{
	const float * ray = rayK(), * oz = ozoneK();	// SKYLIGHT1: the band medium (red WW_ATMO_RED=rgb680: kRay / kOzone)
	p->uni3f( "atRay", ray[0], ray[1], ray[2] );
	p->uni1f( "atMieS", kMieS );
	p->uni1f( "atMieE", kMieE );
	const HazeOptics & ho = hazeOptics();	// lane WEATHERRECX1: the weather .recx haze (clearDayHaze sets it)
	p->uni1f( "atG", ho.g );
	p->uni3f( "atHazeAlbedo", ho.albedo[0], ho.albedo[1], ho.albedo[2] );
	p->uni3f( "atHazeSpec", ho.spec[0], ho.spec[1], ho.spec[2] );
	if ( noOzone )
		p->uni3f( "atOzone", 0.0f, 0.0f, 0.0f );
	else
		p->uni3f( "atOzone", oz[0] * g_ozone, oz[1] * g_ozone, oz[2] * g_ozone );
	p->uni3f( "atHaze", haze[0], haze[1], haze[2] );
	// lane FIX1101A (atmo): the MS LUT's sqrt height rows + 40 packed steps (red msold: linear rows, 20 uniform), read
	// and written by every pass that takes this medium; the night floor (red nofloor: none), read by atmo_sky only
	p->uni1f( "atMsOld", red( "msold" ) ? 1.0f : 0.0f );
	const float nsF = g_night.floorGain;	// MODULES1 round 10: the night sky's factor on the floor
	if ( red( "nofloor" ) )
		p->uni3f( "atFloor", 0.0f, 0.0f, 0.0f );
	else if ( hazeOptics().glowSet ) {	// NIGHTHAZE1: the file's hazeGlow in place of the airglow excess
		const HazeOptics & ho = hazeOptics();
		const float b = std::min( g_airglow, 1.0f );
		p->uni3f( "atFloor", ( kNightFloor[0] * b + kNightFloorLum * ho.glow[0] ) * nsF, ( kNightFloor[1] * b + kNightFloorLum * ho.glow[1] ) * nsF,
			( kNightFloor[2] * b + kNightFloorLum * ho.glow[2] ) * nsF );
	} else if ( g_airglow <= 1.0f || red( "glowgrey" ) )
		p->uni3f( "atFloor", kNightFloor[0] * g_airglow * nsF, kNightFloor[1] * g_airglow * nsF, kNightFloor[2] * g_airglow * nsF );	// WEATHERRECX1: x airglow
	else {	// MODULES1: the natural floor + the excess as the 557.7 nm green line (atmomath.h kGreenLine5577)
		const float ex = kNightFloorLum * ( g_airglow - 1.0f );
		p->uni3f( "atFloor", ( kNightFloor[0] + ex * kGreenLine5577[0] ) * nsF, ( kNightFloor[1] + ex * kGreenLine5577[1] ) * nsF,
			( kNightFloor[2] + ex * kGreenLine5577[2] ) * nsF );
	}
}

void bindTex( NifSkopeOpenGLContext::GLFunctions * fn, NifSkopeOpenGLContext::Program * p, int unit, const char * name, GLuint tex )
{
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, tex );
	p->uni1i( name, unit );
}

/* lane VKSKY1 (row G, the sky first): the sky's quad on the present device into the tone frame. The uniforms GL's program
 * holds go over as atmo_sky_ps.hlsl's two blocks: b0 = the bytes the global buffer holds (glcontext.cpp), b31 packed from
 * the program's mirror at the reflected offsets (vkpresent.h kSkyFields; glGetUniform only on a miss). false: GL's quad. */
bool skyOnVulkan( Renderer * r, NifSkopeOpenGLContext::Program * p, GLuint color, const GLint vp[4], const AtGpu & g,
	const float tint[17][3], std::string & why )
{
	const void * ubo = wwGlobalUboBytes( r );
	if ( !ubo ) {
		why = "the global uniform buffer's bytes are not known for this context";
		return false;
	}
	WwVkPresent::SkyRun t;
	wwCellHdrFrameSize( t.w, t.h );
	std::memcpy( t.vp, vp, sizeof( t.vp ) );
	t.color = color;
	const Target * lut[4] = { &g.trans, &g.ms, &g.sunView, &g.moonView };	// the HLSL's t0..t3
	for ( int k = 0; k < 4; k++ ) {
		t.lut[k] = lut[k]->tex;
		t.lutW[k] = lut[k]->w;
		t.lutH[k] = lut[k]->h;
		t.lutKey[k] = reinterpret_cast<std::uintptr_t>( lut[k] );
	}
	std::memcpy( t.global, ubo, sizeof( t.global ) );
	auto fn = r->fn;
	for ( const WwVkPresent::SkyField & f : WwVkPresent::kSkyFields ) {
		std::uint8_t * at = t.loose + f.offset;
		if ( f.count > 1 ) {	// atTint[17]: written raw (glUniform3fv), so the caller's copy of what GL holds
			for ( int i = 0; i < f.count; i++ )
				std::memcpy( at + i * 16, tint[i], 12 );
			continue;
		}
		const int l = p->uniLocation( f.name );
		if ( l < 0 )
			continue;	// not in the program: GL reads 0 there too
		if ( !p->wwMirror.get( l, f.isInt ? WwCellUni::K1i : WwCellUni::K4f, at, f.words ) ) {
			if ( f.isInt )
				fn->glGetUniformiv( p->id, l, reinterpret_cast<GLint *>( at ) );
			else
				fn->glGetUniformfv( p->id, l, reinterpret_cast<GLfloat *>( at ) );
		}
	}
	return WwVkPresent::skyRun( t, why );
}

// lane VKFAR2 G2: this frame's sky as it went to Vulkan (on: skyRun took it), for a GL redraw when its held crossing fails
struct SkyAgain
{
	bool on = false;
	GLint vp[4] = {};
	GLuint lut[4] = {};  // units 0..3: atTransTex, atSunView, atMoonView, atMsTex (step 3's bindTex)
};

SkyAgain & skyAgain()
{
	static SkyAgain a;
	return a;
}

// lane VKSKY1: the route's line, one a 5 s window while the sky is wanted on Vulkan
void skyVkSay( bool wanted, const char * glWhy )
{
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk sky: on GL (%1)" ).arg( QString::fromUtf8( glWhy ) );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
		return;
	}
	const auto now = std::chrono::steady_clock::now();
	if ( std::chrono::duration<double>( now - at ).count() < 5.0 && !said.isEmpty() && said.startsWith( QStringLiteral( "vk sky: on V" ) ) )
		return;
	at = now;
	const WwVkPresent::SkyStat st = WwVkPresent::takeSkyStat();
	QString line;
	if ( st.runs > 0 )
		line = QStringLiteral( "vk sky: on Vulkan %1 frames (atmo_sky_ps into the tone frame, one crossing; %2 pipeline built in %3 ms; "
			"drawing thread %4 ms, max %5)" ).arg( st.runs ).arg( st.pipelines ).arg( st.buildMs, 0, 'f', 1 )
			.arg( st.cpuMs / st.runs, 0, 'f', 3 ).arg( st.maxMs, 0, 'f', 3 );
	else
		line = QStringLiteral( "vk sky: on Vulkan wanted, 0 frames drawn" );
	if ( st.gl > 0 )
		line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( st.gl ).arg( QString::fromStdString( st.glWhy ) );
	if ( st.fails > 0 )
		line += QStringLiteral( ", %1 refused to GL (last: %2)" ).arg( st.fails ).arg( QString::fromStdString( st.failWhy ) );
	// lane VKFAR2 G2: the stars and the moon globe in the sky's pass (red WW_VKVIEW_SKYBODY_RED=1: on GL, no crossing held)
	if ( wwEnvInt( "WW_VKVIEW_SKYBODY_RED" ) == 1 )
		line += QStringLiteral( "; bodies on GL (red WW_VKVIEW_SKYBODY_RED=1)" );
	else
		line += QStringLiteral( "; bodies in its pass: stars %1, moon %2" ).arg( st.stars ).arg( st.moons );
	if ( st.bodyGl > 0 )
		line += QStringLiteral( ", %1 bodies refused to GL (last: %2)" ).arg( st.bodyGl ).arg( QString::fromStdString( st.bodyWhy ) );
	if ( st.flushFails > 0 )
		line += QStringLiteral( ", %1 held crossings failed or dropped (the sky and bodies redrawn on GL)" ).arg( st.flushFails );
	said = line;
	qInfo().noquote() << line;
}

// the haze rung, the CPU transmittance and lum(): src/features/sky/atmomath.h (moved there by lane SKYA, unchanged)

void norm( float v[3] )
{
	const float l = std::sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
	for ( int c = 0; c < 3; c++ )
		v[c] = l > 1e-9f ? v[c] / l : ( c == 2 ? 1.0f : 0.0f );
}

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, AtGpu & g, int slot, bool wait )
{
	if ( !g.pending[slot] )
		return;
	if ( !wait || !wwSyncRed() ) {	// lane PERFFIX6: an unfinished query is read next frame
		GLuint avail = 0;
		fn->glGetQueryObjectuiv( g.q[slot * 2 + 1], GL_QUERY_RESULT_AVAILABLE, &avail );
		if ( !avail )
			return;
	}
	GLuint64 a = 0, b = 0;
	fn->glGetQueryObjectui64v( g.q[slot * 2], GL_QUERY_RESULT, &a );
	fn->glGetQueryObjectui64v( g.q[slot * 2 + 1], GL_QUERY_RESULT, &b );
	g.ms_ = b > a ? double( b - a ) * 1e-6 : 0.0;
	g.pending[slot] = false;
	if ( ++g.frames % 120 == 1 )
		fprintf( stderr, "atmo: gpu %.4f ms\n", g.ms_ );
}

const char * tierName( int t )
{
	static const char * n[5] = { "Off", "Low", "Medium", "High", "Ultra" };
	return n[std::clamp( t, 0, 4 )];
}

/* lane SKYA (ATMO2): the aerial-perspective volume (atmo_ap.frag) over the current view's frustum, every frame (the
 * camera and the sun move). Froxels per tier: Low 16x16x16, Medium 32x32x16, High 32x32x32, Ultra 64x64x32. The
 * caller has saved the framebuffer, the viewport and the state; the transmittance and MS LUTs are this frame's. */
bool buildAp( Scene * scene, AtGpu & g, int msN, float camR, const float sunW[3], const float moonW[3], float sunK,
	float moonK, bool noOzone, bool noMs, const float ( *tint )[3] )
{
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	const AtState & s = as();
	const auto & gu = *r->globalUniforms;
	if ( gu.projectionMatrix[3][3] == 1.0f )
		return false;	// orthographic: no frustum to slice
	const int w = s.tier >= 4 ? 64 : s.tier >= 2 ? 32 : 16;
	const int n = s.tier >= 3 ? 32 : 16;
	Volume & v = g.ap;
	if ( !v.tex || v.w != w || v.h != w || v.n != n ) {
		if ( !v.fbo )
			fn->glGenFramebuffers( 1, &v.fbo );
		if ( v.tex )
			fn->glDeleteTextures( 1, &v.tex );
		fn->glGenTextures( 1, &v.tex );
		fn->glBindTexture( GL_TEXTURE_3D, v.tex );
		fn->glTexImage3D( GL_TEXTURE_3D, 0, GL_RGBA16F, w, w, n, 0, GL_RGBA, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0 );
		fn->glBindTexture( GL_TEXTURE_3D, 0 );
		v.w = v.h = w;
		v.n = n;
		v.attached = 0;
	}
	/* lane PERFFIX3 (item 1): every slice in ONE layered draw (atmo_apl.prog: gl_Layer from the geometry shader, the
	 * whole 3D texture attached layered), not a draw and a glFramebufferTextureLayer re-attach per slice. Same maths per
	 * froxel (the slice index arrives as a flat input instead of a uniform). Red WW_ATMO_AP_RED=slices: a draw a slice;
	 * a refused layered program or target falls back to it too. */
	const bool layeredWanted = !apRed( "slices" ) && !v.layeredRefused;
	auto p = layeredWanted ? r->useProgram( "atmo_apl.prog" ) : nullptr;
	const bool layered = p != nullptr;
	if ( !p )
		p = r->useProgram( "atmo_ap.prog" );
	if ( !p )
		return false;
	v.layered = layered;
	// the frustum's world rays (atmo_sky.frag's: view ray ((x + P20) / P00, (y + P21) / P11, -1), world = vr x viewMatrix)
	const float P00 = gu.projectionMatrix[0][0], P11 = gu.projectionMatrix[1][1];
	const float P20 = gu.projectionMatrix[2][0], P21 = gu.projectionMatrix[2][1];
	auto ray = [&]( float x, float y, float o[3] ) {
		const float vr[3] = { ( x + P20 ) / P00, ( y + P21 ) / P11, -1.0f };
		for ( int c = 0; c < 3; c++ )
			o[c] = vr[0] * gu.viewMatrix[c][0] + vr[1] * gu.viewMatrix[c][1] + vr[2] * gu.viewMatrix[c][2];
	};
	float f0[3], fx[3], fy[3];
	ray( -1.0f, -1.0f, f0 );
	ray( 1.0f, -1.0f, fx );
	ray( -1.0f, 1.0f, fy );
	for ( int c = 0; c < 3; c++ ) {
		fx[c] -= f0[c];
		fy[c] -= f0[c];
	}
	fn->glBindFramebuffer( GL_FRAMEBUFFER, v.fbo );
	glViewport( 0, 0, w, w );
	medium( p, s.haze, noOzone );
	p->uni2f( "atMsSize", float( msN ), float( msN ) );
	p->uni3f( "atApDims", float( w ), float( w ), float( n ) );
	p->uni1f( "atApMaxKm", kApMaxKm );
	p->uni3f( "atFrustum0", f0[0], f0[1], f0[2] );
	p->uni3f( "atFrustumX", fx[0], fx[1], fx[2] );
	p->uni3f( "atFrustumY", fy[0], fy[1], fy[2] );
	p->uni1f( "atCamR", camR );
	p->uni3f( "atSunW", sunW[0], sunW[1], sunW[2] );
	p->uni3f( "atMoonW", moonW[0], moonW[1], moonW[2] );
	p->uni1f( "atSunK", sunK );
	p->uni1f( "atMoonK", moonK );
	p->uni1f( "atMsOn", msOnOf( noMs ) );
	p->uni1f( "atApNoSunT", apRed( "nosunt" ) ? 1.0f : 0.0f );
	// SKY2B (SKYTINT2): under Weather Tint the haze in front of distant geometry takes the dome's color like the sky
	p->uni1f( "atTintOn", tint ? 1.0f : 0.0f );
	const GLint tintLoc = p->uniLocation( "atTint" );
	if ( tint && tintLoc >= 0 )
		fn->glUniform3fv( tintLoc, kTintN, &tint[0][0] );
	bindTex( fn, p, 0, "atTransTex", g.trans.tex );
	bindTex( fn, p, 1, "atMsTex", g.ms.tex );
	const GLenum one = GL_COLOR_ATTACHMENT0;
	bool ok = true;
	if ( layered ) {
		/* lane EMPTY240 R11-2: attached and its status asked once a texture (build 86 did both every frame); red
		 * WW_GLSTATE_MEMO_RED=1: every frame */
		if ( v.attached != v.tex || wwGlStateMemoRed() ) {
			fn->glFramebufferTexture( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, v.tex, 0 );
			fn->glDrawBuffers( 1, &one );
			ok = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
			v.attached = ok ? v.tex : 0;
		}
		if ( ok ) {
			quad( r );	// atApDims.z slices, one geometry invocation each
		} else {
			v.layered = false;
			v.layeredRefused = true;	// this frame keeps no volume; the next builds a slice a draw
			fprintf( stderr, "atmo: the layered aerial-perspective target is incomplete; a draw a slice from now on\n" );
		}
	}
	if ( !layered )
		v.attached = 0;	// a slice a draw re-attaches
	for ( int k = 0; k < n && ok && !layered; k++ ) {
		fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, v.tex, 0, k );
		if ( k == 0 ) {
			fn->glDrawBuffers( 1, &one );
			ok = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
			if ( !ok )
				break;
		}
		p->uni1f( "atApSlice", float( k ) );
		quad( r );
	}
	r->stopProgram();
	if ( !ok )
		return false;
	for ( int c = 0; c < 3; c++ )
		for ( int k = 0; k < 3; k++ )
			v.view[c * 3 + k] = gu.viewMatrix[c][k];
	v.proj[0] = P00;
	v.proj[1] = P11;
	v.proj[2] = P20;
	v.proj[3] = P21;
	const float sc = scene->view.scale != 0.0f ? scene->view.scale : 1.0f;
	v.kmPerView = kUnitKm / sc;
	v.camR = camR;
	v.valid = true;
	return true;
}

//! Wave 150D.3B: IEEE 754 float32 -> float16 for RGBA16F native LUT uploads
static std::uint16_t f32ToF16( float x )
{
	std::uint32_t u = 0;
	std::memcpy( &u, &x, 4 );
	const std::uint32_t sign = ( u >> 16 ) & 0x8000u;
	std::int32_t exp = std::int32_t( ( u >> 23 ) & 0xFFu ) - 127 + 15;
	std::uint32_t mant = u & 0x7FFFFFu;
	if ( exp <= 0 ) {
		if ( exp < -10 )
			return std::uint16_t( sign );
		mant = ( mant | 0x800000u ) >> std::uint32_t( 1 - exp );
		return std::uint16_t( sign | ( ( mant + 0x1000u ) >> 13 ) );
	}
	if ( exp >= 31 )
		return std::uint16_t( sign | 0x7BFFu );
	const std::uint32_t rounded = ( std::uint32_t( exp ) << 10 ) + ( ( mant + 0x1000u ) >> 13 );
	return std::uint16_t( sign | ( rounded >= 0x7C00u ? 0x7BFFu : rounded ) );
}

struct AtNative
{
	char transTag = 0, msTag = 0, sunTag = 0, moonTag = 0, apTag = 0;
	std::uint64_t cacheGen = 0;
	std::uint64_t sunGen = 0, moonGen = 0;
	std::uint64_t meanSunGen = 0, meanMoonGen = 0;
	float meanSunK = -1.0f, meanMoonK = -1.0f, meanCamRq = -1.0f, meanVal = 0.0f;
	bool meanZenith = false, meanValid = false;
	float transKey[7] = { -1, -1, -1, -1, -1, -1, -1 };
	float sunKey[8] = { -9, -9, -9, -9, -9, -9, -9, -9 };
	float moonKey[8] = { -9, -9, -9, -9, -9, -9, -9, -9 };
	float apKey[27] = {};	// Wave 317n: + the deck's under-light (3) + bungo1 overcast cover (1)
	bool transReady = false, sunReady = false, moonReady = false, apValid = false, apUploaded = false;
	int vw = 0, vh = 0, msN = 0;
	std::vector<float> tab[2];
	std::vector<std::uint16_t> sunF16, moonF16, apData;
	float tabK[2] = {}, tabLight[2][3] = {}, tabCamR = 0.0f;
	quint64 tabFrame = 0;
	WwAtmoNativeKeys keys;
};

static AtNative & atNative()
{
	static AtNative n;
	return n;
}

static void skyUvToDir( float u, float v, float r, float lightZ, float out[3] )
{
	const float vh = std::sqrt( std::max( 0.0f, r * r - kRb * kRb ) );
	const float beta = std::acos( std::clamp( vh / r, -1.0f, 1.0f ) );
	const float zh = kPi - beta;
	float za = 0.0f;
	if ( v < 0.5f ) {
		const float c = 1.0f - 2.0f * v;
		za = zh * ( 1.0f - c * c );
	} else {
		const float c = 2.0f * v - 1.0f;
		za = zh + beta * c * c;
	}
	const float cosAz = std::clamp( 1.0f - 2.0f * u * u, -1.0f, 1.0f );
	const float sinAz = std::sqrt( std::max( 0.0f, 1.0f - cosAz * cosAz ) );
	const float sz = std::sin( za );
	(void)lightZ;
	out[0] = sz * cosAz;
	out[1] = sz * sinAz;
	out[2] = std::cos( za );
}

static float fogShareOf( float fogFarU, float fogMax )
{
	if ( fogFarU <= 0.0f || fogMax <= 0.0f )
		return 0.0f;
	const float dM = fogFarU * kUnitKm * 1000.0f;
	const float t = std::clamp( ( dM - 250.0f ) / ( 1500.0f - 250.0f ), 0.0f, 1.0f );
	return 1.0f - t * t * ( 3.0f - 2.0f * t );
}

static float fogWhiteZenithDepthOf( float share, const float haze[3] )
{
	if ( !( share > 0.0f ) )
		return 0.0f;
	const float y = 1.0f - std::clamp( share, 0.0f, 1.0f );
	const float t = std::clamp( 0.5f - std::sin( std::asin( std::clamp( 1.0f - 2.0f * y, -1.0f, 1.0f ) ) / 3.0f ), 0.0f, 1.0f );
	const float dM = 250.0f + 1250.0f * t;
	const float columnKm = std::max( haze[2], 0.0f ) + std::max( haze[1], 0.0f );
	return std::clamp( columnKm * 1000.0f / std::max( dM, 1.0f ), 0.0f, 64.0f );
}

static void buildSkyViewCpu( const SkyTables & T, const float haze[3], float ozone, float camR, const float lightW[3],
	int vw, int vh, std::vector<float> & rgba, std::vector<std::uint16_t> & f16, const float * nightFloor = nullptr )
{
	rgba.assign( std::size_t( vw ) * std::size_t( vh ) * 4u, 0.0f );
	f16.assign( std::size_t( vw ) * std::size_t( vh ) * 4u, 0u );
	const float lightZ = std::clamp( lightW[2], -1.0f, 1.0f );
	const float s[3] = { std::sqrt( std::max( 0.0f, 1.0f - lightZ * lightZ ) ), 0.0f, lightZ };
	// bungo1 SkyViewLutCS.hlsl:24-29: van Rhijn night airglow floor baked into SkyView LUT (table units)
	float nightW = 0.0f;
	if ( nightFloor && nightFloor[1] >= 1e-6f ) {
		const float nt = std::clamp( ( 0.04f - lightZ ) / 0.10f, 0.0f, 1.0f );
		nightW = nt * nt * ( 3.0f - 2.0f * nt );
	}
	skyRows( vh, [&]( int j ) {
		const float v = ( float( j ) + 0.5f ) / float( vh );
		for ( int i = 0; i < vw; i++ ) {
			const float u = ( float( i ) + 0.5f ) / float( vw );
			float dir[3];
			skyUvToDir( u, v, camR, lightZ, dir );
			double L[3] = { 0.0, 0.0, 0.0 };
			skyMarch( T, haze, ozone, camR, dir, s, L );
			if ( nightW > 0.0f ) {
				const float hzLift = 1.4f + ( 0.7f - 1.4f ) * std::pow( std::clamp( dir[2], 0.0f, 1.0f ), 0.55f );
				for ( int c = 0; c < 3; c++ )
					L[c] = std::max( L[c], double( nightFloor[c] * hzLift * nightW ) );
			}
			const std::size_t at = ( std::size_t( j ) * std::size_t( vw ) + std::size_t( i ) ) * 4u;
			rgba[at + 0] = float( L[0] );
			rgba[at + 1] = float( L[1] );
			rgba[at + 2] = float( L[2] );
			rgba[at + 3] = 1.0f;
			f16[at + 0] = f32ToF16( rgba[at + 0] );
			f16[at + 1] = f32ToF16( rgba[at + 1] );
			f16[at + 2] = f32ToF16( rgba[at + 2] );
			f16[at + 3] = f32ToF16( 1.0f );
		}
	} );
}

static void packSkyField( std::uint8_t * loose, const char * name, const void * src, int words )
{
	for ( const WwVkPresent::SkyField & f : WwVkPresent::kSkyFields ) {
		if ( std::strcmp( f.name, name ) == 0 ) {
			const int w = std::min( words, f.words );
			std::memcpy( loose + f.offset, src, std::size_t( w ) * 4u );
			return;
		}
	}
}

}	// namespace

int wwAtmoTier()
{
	return as().tier;
}

void wwAtmoSetTier( int tier )
{
	AtState & s = as();
	if ( s.pinned )
		return;
	s.tier = std::clamp( tier, 0, 4 );
	QSettings().setValue( QLatin1StringView( kKey ), s.tier );
}

bool wwAtmoPinned()
{
	return as().pinned;
}

bool wwAtmoDrawSky( Scene * scene, const WwAtmoInputs & in, QString * line )
{
	if ( WwVkPresent::viewIsNative() )
		return wwAtmoDrawSkyNative( scene, in, nullptr, nullptr, nullptr, line );
	AtState & s = as();
	if ( s.tier <= 0 || !scene || !scene->renderer )
		return false;
	Renderer * r = scene->renderer;
	auto fn = r->fn;
	AtGpu & g = gpus()[r];
	/* lane EMPTY240 R11-2: build 86 drained the error queue every frame and nothing here reads it after (ensure() asks
	 * glCheckFramebufferStatus); a probe capture keeps it. Red WW_GLSTATE_MEMO_RED=1: every frame */
	if ( in.capture || wwGlStateMemoRed() ) {
		while ( fn->glGetError() != GL_NO_ERROR ) {
		}
	}
	if ( !g.q[0] )
		fn->glGenQueries( 4, g.q );
	g.timed = false;
	if ( !in.capture ) {	// SKYGI1: the probes' capture is not a frame (its six faces would scramble the timer pairs)
		timeRead( fn, g, 1 - g.cur, false );
		timeRead( fn, g, g.cur, true );
		g.timed = skyReadRed() || s.frame % 8 == 0;	// lane EMPTY240 R10-2
		if ( g.timed )
			fn->glQueryCounter( g.q[g.cur * 2], kTimestamp );
	}

	const int vw = s.tier == 1 ? 96 : s.tier == 4 ? 256 : 192;
	const int vh = s.tier == 1 ? 54 : s.tier == 4 ? 144 : 108;
	const int msN = s.tier == 1 ? 16 : 32;
	const bool noOzone = red( "noozone" ), noMs = red( "noms" );
	// lane SKY2B (SKYSTRIPE1): rays that end on the planet see its lit ground; the red "noground" brings back the black
	// earth (a dark band under the horizon from a high camera). The red "perpixel" marches every sky pixel (SKYBLUR1).
	const bool noGround = red( "noground" ), perPixel = red( "perpixel" );
	hazeFromFog( in.fogFar, in.fogMax, in.fogMid, in.fogRange, red( "nohaze" ), s.haze );
	// lane WX1: a weather .recx visibility / hazeHeight wins over the fog-derived haze (Weather .recx row)
	if ( !red( "nohaze" ) )
		clearDayHaze( s.haze, in.fogFar > 0.0f && in.fogMax > 0.0f );	// SHAFTS1b: clear day, then the .recx
	g_ozone = wwWeatherRecxOzone();
	const float hKm = std::clamp( in.camZ * kUnitKm, 0.002f, 80.0f );
	const float camR = kRb + hKm;
	float sunW[3] = { in.sunW[0], in.sunW[1], in.sunW[2] };
	float moonW[3] = { in.moonW[0], in.moonW[1], in.moonW[2] };
	norm( sunW );
	norm( moonW );
	// bungo1 NeutralTransmittance45 (spec 20 4.4, S1-2): clear-day ground T45 only so hazy weathers never over-brighten sunK
	float t45[3];
	if ( red( "hazek" ) ) {
		cpuTrans( 0.0f, 0.70710678f, s.haze, noOzone, t45, g_ozone );
	} else {
		const float ref[3] = { WwWeatherRecxMath::hazeFromVisibility( kClearDayVisM, kRay[1] + kMieE ), 1.2f, 0.0f };
		cpuTrans( 0.002f, 0.70710678f, ref, noOzone, t45, 1.0f );
	}
	float tl = std::max( 1e-4f, lum( t45 ) );
	/* lane PHYSUNITS1: real units. in.sunLum is the top-of-atmosphere sun over pi (lookdevstage.cpp), the sky's LUTs are per
	 * unit sun irradiance, so sunK = E0 and nothing divides by the 45-degree transmittance; the ground's sun is E0 x T(mu). */
	const bool phys = wwPhysSkyOn();
	if ( phys )
		tl = 1.0f;
	const float sunK = kPi * in.sunLum / tl;
	/* MODULES1 round 10: the night sky's factor. By night the moon's unit is the light's own (lightK, the unit the RTXGI
	 * volumes and the ambient axes take), so the drawn sky and the volumes are one sky by construction; x gain. moonKey
	 * keeps the unlifted unit for the readers of the moon's direct light (the volume clouds' key). */
	const WwNightSky & ns = g_night;
	const bool nsOn = ns.mode == 0 && in.moonUp && ns.lightK > 0.0f;
	const float moonKey = !in.moonUp ? 0.0f
		: kPi * ( nsOn ? ( in.moonLum / tl ) * ( 1.0f - ns.share ) + ns.lightK * ns.share : in.moonLum / tl );
	const float moonK = moonKey * ( ns.mode == 0 ? ns.gain : 1.0f );
	wwAtmoNightSkyGot( in.capture ? WwNsProbes : WwNsDrawn, moonK / kPi, moonK / kPi );

	GLint prevDraw = 0, prevRead = 0, prevActive = 0, vp[4] = { 0, 0, 1, 1 };
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	/* lane EMPTY240 R11-2: the active unit, the five enables and the depth mask kept for the frame's sky (glstatememo.h;
	 * the targets and the viewport follow a resize, still asked); a probe capture asks. Red WW_GLSTATE_MEMO_RED=1 */
	static QHash<const void *, WwGlMemo<GLint, 7>> stMemos;
	WwGlMemo<GLint, 7> * st = in.capture ? nullptr : &stMemos[r];
	GLint now[7] = { GL_TEXTURE0, 0, 0, 0, 0, 0, 1 };
	if ( !st || st->due() ) {
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &now[0] );
		now[1] = fn->glIsEnabled( GL_DEPTH_TEST ) ? 1 : 0;
		now[2] = fn->glIsEnabled( GL_BLEND ) ? 1 : 0;
		now[3] = fn->glIsEnabled( GL_CULL_FACE ) ? 1 : 0;
		now[4] = fn->glIsEnabled( GL_SCISSOR_TEST ) ? 1 : 0;
		now[5] = fn->glIsEnabled( GL_STENCIL_TEST ) ? 1 : 0;
		GLboolean dm = GL_TRUE;
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &dm );
		now[6] = dm ? 1 : 0;
		if ( st )
			st->keep( now, "atmosphere sky" );
	} else {
		std::memcpy( now, st->v, sizeof now );
	}
	prevActive = now[0];
	const bool wasDepth = now[1] != 0, wasBlend = now[2] != 0, wasCull = now[3] != 0, wasScissor = now[4] != 0;
	const bool wasStencil = now[5] != 0;
	const GLboolean depthMask = now[6] ? GL_TRUE : GL_FALSE;
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );

	QString why;
	bool ok = ensure( fn, g.trans, kTransW, kTransH ) && ensure( fn, g.ms, msN, msN ) && ensure( fn, g.sunView, vw, vh )
		&& ensure( fn, g.moonView, vw, vh );
	if ( !ok )
		why = QStringLiteral( "a LUT target is incomplete" );
	/* lane EMPTY240 R11-2: the keys' text made again only when their numbers move (build 86 formatted both every frame);
	 * the same text from the same numbers, so the LUTs redraw exactly when they did */
	static float keyIn[7] = { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };
	static QString hazeKeyMade, msKeyMade;
	const float keyNow[7] = { s.haze[0], s.haze[1], s.haze[2], noOzone ? 1.0f : 0.0f, g_ozone,
		float( ( red( "msold" ) ? 1 : 0 ) | ( hazeOptics().rgb680 ? 2 : 0 ) ), float( msN ) };
	if ( hazeKeyMade.isEmpty() || std::memcmp( keyNow, keyIn, sizeof keyIn ) != 0 ) {
		std::memcpy( keyIn, keyNow, sizeof keyIn );
		hazeKeyMade = QString( "%1,%2,%3,%4" ).arg( double( s.haze[0] ), 0, 'g', 6 ).arg( double( s.haze[1] ), 0, 'g', 6 )
			.arg( double( s.haze[2] ), 0, 'g', 6 ).arg( noOzone )
			+ ( g_ozone != 1.0f ? QStringLiteral( ",oz%1" ).arg( double( g_ozone ) ) : QString() )
			+ ( red( "msold" ) ? QStringLiteral( ",msold" ) : QString() )	// lane FIX1101A (atmo): the red's LUT is another table
			+ ( hazeOptics().rgb680 ? QStringLiteral( ",rgb680" ) : QString() );	// SKYLIGHT1: the old medium's tables
		msKeyMade = hazeKeyMade + QString( "|%1" ).arg( msN );
	}
	const QString & hazeKey = hazeKeyMade;
	// 1. transmittance and multiple scattering: only when the medium moves (weather, hour through the fog keys)
	if ( ok && g.transKey != hazeKey ) {
		auto p = r->useProgram( "atmo_transmittance.prog" );
		ok = p != nullptr;
		if ( p ) {
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.trans.fbo );
			glViewport( 0, 0, kTransW, kTransH );
			medium( p, s.haze, noOzone );
			quad( r );
			r->stopProgram();
			g.transKey = hazeKey;
			g.msKey.clear();
		} else {
			why = QStringLiteral( "atmo_transmittance.prog did not link" );
		}
	}
	const QString & msKey = msKeyMade;
	if ( ok && g.msKey != msKey ) {
		auto p = r->useProgram( "atmo_ms.prog" );
		ok = p != nullptr;
		if ( p ) {
			fn->glBindFramebuffer( GL_FRAMEBUFFER, g.ms.fbo );
			glViewport( 0, 0, msN, msN );
			medium( p, s.haze, noOzone );
			p->uni2f( "atMsSize", float( msN ), float( msN ) );
			bindTex( fn, p, 0, "atTransTex", g.trans.tex );
			quad( r );
			r->stopProgram();
			g.msKey = msKey;
		} else {
			why = QStringLiteral( "atmo_ms.prog did not link" );
		}
	}
	// 2. the sky-view LUTs, every frame (the sun moves): the sun's, and the moon's while it is up
	auto view = [&]( Target & t, const float l[3] ) {
		auto p = r->useProgram( "atmo_skyview.prog" );
		if ( !p )
			return false;
		fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
		glViewport( 0, 0, vw, vh );
		medium( p, s.haze, noOzone );
		p->uni2f( "atMsSize", float( msN ), float( msN ) );
		p->uni2f( "atViewSize", float( vw ), float( vh ) );
		p->uni1f( "atCamR", camR );
		p->uni1f( "atLightMu", l[2] );
		p->uni1f( "atMsOn", msOnOf( noMs ) );
		p->uni1f( "atGround", noGround ? 0.0f : 1.0f );
		bindTex( fn, p, 0, "atTransTex", g.trans.tex );
		bindTex( fn, p, 1, "atMsTex", g.ms.tex );
		quad( r );
		r->stopProgram();
		return true;
	};
	if ( ok && !view( g.sunView, sunW ) ) {
		ok = false;
		why = QStringLiteral( "atmo_skyview.prog did not link" );
	}
	if ( ok && moonK > 0.0f )
		view( g.moonView, moonW );
	// 2a. lane SKYA (EXPO1): the last frame's read-back tables give the sky's mean; this frame's are queued
	/* lane PERFFIX6 (PHASE 2): a zero-timeout poll; the GPU not past it yet: the tables stay last frame's, nothing new is
	 * queued (the read buffers are still in flight) and the read is tried again next frame. Red ^WW_SYNC_RED=1: the wait */
	if ( g.fence && !in.capture && !wwSyncRed()
		&& fn->glClientWaitSync( g.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 0 ) == GL_TIMEOUT_EXPIRED )
		g.skyPending = true;
	else if ( g.fence && !in.capture ) {
		g.skyPending = false;
		{
			WwSync::Wait wwWait( WwSync::ClientWait );	// lane EMPTY240 R4-2: instant unless the red
			fn->glClientWaitSync( g.fence, GL_SYNC_FLUSH_COMMANDS_BIT, GLuint64( 1000000000 ) );
		}
		fn->glDeleteSync( g.fence );
		g.fence = nullptr;
		const GLsizeiptr bytes = GLsizeiptr( size_t( g.rbW ) * size_t( g.rbH ) * 4 * sizeof( float ) );
		float mean = 0.0f;
		bool got = true;
		for ( int t = 0; t < ( g.rbMoonK > 0.0f ? 2 : 1 ); t++ ) {
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pbo[t] );
			const auto * px = static_cast<const float *>( fn->glMapBufferRange( GL_PIXEL_PACK_BUFFER, 0, bytes, GL_MAP_READ_BIT ) );
			if ( px ) {
				mean += ( t ? g.rbMoonK : g.rbSunK ) * skyViewMeanLum( px, g.rbW, g.rbH, g.rbCamR, expoRed( "zenithw" ) );
				g.tab[t].assign( px, px + size_t( g.rbW ) * size_t( g.rbH ) * 4 );
			}
			got = got && px;
			fn->glUnmapBuffer( GL_PIXEL_PACK_BUFFER );
		}
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		if ( got ) {
			s.skyMean = mean;
			s.skyFrame = s.frame;
			g.tabW = g.rbW;
			g.tabH = g.rbH;
			g.tabCamR = g.rbCamR;
			g.tabK[0] = g.rbSunK;
			g.tabK[1] = g.rbMoonK;
			std::copy( &g.rbLight[0][0], &g.rbLight[0][0] + 6, &g.tabLight[0][0] );
			g.tabFrame = s.frame;
		}
	}
	if ( ok && s.expo > 0 && !in.capture && !g.skyPending && ( s.frame >= g.rbDue || s.frame + 64 < g.rbDue ) ) {
		g.rbDue = s.frame + skyReadEvery();	// lane EMPTY240 R10-2
		if ( !g.pbo[0] )
			fn->glGenBuffers( 2, g.pbo );
		GLint prevTex = 0;
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
		for ( int t = 0; t < ( moonK > 0.0f ? 2 : 1 ); t++ ) {
			fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pbo[t] );
			fn->glBufferData( GL_PIXEL_PACK_BUFFER, GLsizeiptr( size_t( vw ) * size_t( vh ) * 4 * sizeof( float ) ), nullptr,
				GL_STREAM_READ );
			fn->glBindTexture( GL_TEXTURE_2D, t ? g.moonView.tex : g.sunView.tex );
			fn->glGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, nullptr );
		}
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		g.fence = fn->glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
		g.rbW = vw;
		g.rbH = vh;
		g.rbSunK = sunK;
		g.rbMoonK = moonK;
		g.rbCamR = camR;
		std::copy( sunW, sunW + 3, g.rbLight[0] );
		std::copy( moonW, moonW + 3, g.rbLight[1] );
	}
	// 2b. lane SKYA (ATMO2): the aerial-perspective volume over this view's frustum (Hillaire 2020 sec. 5.4)
	QString apLine;	// empty while the row is off: the sky line stays ATMO1's
	if ( !in.capture )	// SKYGI1: a capture face keeps the frame's volume
		g.ap.valid = false;
	if ( ok && s.ap > 0 && !in.capture ) {
		const bool tintAp = tintNow( s ) > 0 && in.tintOk && !wwAtmoTintRedPhysical();
		const bool built = buildAp( scene, g, msN, camR, sunW, moonW, sunK, moonK, noOzone, noMs, tintAp ? in.tint : nullptr );
		apLine = built ? QString( "ap=%1x%2x%3@%4km" ).arg( g.ap.w ).arg( g.ap.h ).arg( g.ap.n ).arg( double( kApMaxKm ), 0, 'f', 0 )
				+ ( g.ap.layered ? QStringLiteral( "/layered" ) : QStringLiteral( "/slices" ) )	// lane PERFFIX3
			: QStringLiteral( "ap=refused(atmo_ap.prog or its target)" );
	}

	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	glViewport( vp[0], vp[1], vp[2], vp[3] );
	/* lane FIX1101A (moon, LATE ITEM 24d(2)): the sun disc and our moon globe end, under the air's composite, dimmed as
	 * their light is (the sky's own air x the ground layer), not by the bands on top (gl/moonlight.h discAirGain).
	 * Red WW_ATMO_DISC_RED=airband: gain 1 (the bands dim the disc again, as before). A capture has no air over it. */
	float discAir[2] = { 1.0f, 1.0f };
	{
		float med[4], layer[4], ground[2];
		if ( !in.capture && !wwAtmoDiscRed( "airband" ) && wwVolAirMediumNow( med, layer, ground ) ) {
			const float * lights[2] = { sunW, moonW };
			for ( int b = 0; b < 2; b++ ) {
				float t[3];
				cpuTrans( hKm, lights[b][2], s.haze, noOzone, t, g_ozone );
				const float tSky = ( t[0] + t[1] + t[2] ) / 3.0f;	// cell_volsky.frag's tSky
				discAir[b] = wwmoon::discAirGain( in.camFogZ, lights[b][2], tSky, med, layer, ground );
			}
		}
		s.discAirLast[0] = discAir[0];
		s.discAirLast[1] = discAir[1];
	}
	// 3. the sky's pixels
	if ( ok ) {
		auto p = r->useProgram( "atmo_sky.prog" );
		if ( p ) {
			/* lane VKSKY1: the frame is the present device's tone frame and the view is on Vulkan (red WW_VKVIEW_SKY_RED=1:
			 * GL's quad): the setters below also fill the program's mirror, which skyOnVulkan reads */
			const GLuint vkColor = in.capture ? 0u : wwCellHdrVkToneColor( GLuint( prevDraw ) );
			const bool vkWant = vkColor && WwVkPresent::shareWanted( "WW_VKVIEW_SKY_RED" );
			if ( vkWant )
				p->wwMirror.on = true;
			medium( p, s.haze, noOzone );
			bindTex( fn, p, 0, "atTransTex", g.trans.tex );
			bindTex( fn, p, 1, "atSunView", g.sunView.tex );
			bindTex( fn, p, 2, "atMoonView", g.moonView.tex );
			bindTex( fn, p, 3, "atMsTex", g.ms.tex );
			p->uni2f( "atMsSize", float( msN ), float( msN ) );
			p->uni1f( "atMsOn", msOnOf( noMs ) );
			p->uni1f( "atGround", noGround ? 0.0f : 1.0f );
			p->uni1f( "atPerPixel", perPixel ? 1.0f : 0.0f );
			p->uni2f( "atViewSize", float( vw ), float( vh ) );
			p->uni4f( "atRect", FloatVector4( float( vp[0] ), float( vp[1] ), 1.0f / float( std::max( vp[2], 1 ) ),
				1.0f / float( std::max( vp[3], 1 ) ) ) );
			p->uni1f( "atCamR", camR );
			p->uni3f( "atSunW", sunW[0], sunW[1], sunW[2] );
			p->uni3f( "atMoonW", moonW[0], moonW[1], moonW[2] );
			p->uni1f( "atSunK", sunK );
			p->uni1f( "atMoonK", moonK );
			p->uni1f( "atLimb", ( s.tier >= 3 || in.discs ) ? 1.0f : 0.0f );
			p->uni1f( "atDiscCap", in.disc ? ( phys ? wwphys::kDiscCap : kDiscCap ) : 0.0f );
			p->uni1f( "atSunSize", wwAtmoBodyScale( false ) );	// MODULES1 R6-12 b
			p->uni1f( "atDiscHue", in.discs ? 1.0f : 0.0f );	// SKYDISC1: 0 = the per-channel min() as before
			p->uni1f( "atDiscAir", discAir[0] );	// lane FIX1101A (moon): the disc's gain through the air
			p->uni1f( "sceneExposure", in.exposure );
			p->uni1i( "viewTransform", in.viewTransform );
			// lane SKYA (ATMOCHECK1): the Sky Color row's Weather Tint (atWeatherTint); 0 = the physical color, as before
			const bool tintOn = tintNow( s ) > 0 && in.tintOk;
			s.tintDrawn = tintOn;
			p->uni1f( "atTintOn", tintOn ? 1.0f : 0.0f );
			const GLint tintLoc = p->uniLocation( "atTint" );
			const bool recOn = in.tintOk && in.recNight[1] > 0.0f;	// MODULES1 R7: the record's night sky (lookdevstage.cpp computeLight)
			p->uni2f( "atRecNight", recOn ? in.recNight[0] : 0.0f, recOn ? in.recNight[1] : 0.0f );
			{	// NIGHTHAZE1: the last-resort inscattering overrides in the sky's haze (0 = off, the shader skips them)
				const HazeOptics & ho = hazeOptics();
				const bool up = sunW[2] > 0.0f;
				const float key = up ? sunK : moonK;
				p->uni3f( "atInscatter", sunK * ho.inscatter[0], sunK * ho.inscatter[1], sunK * ho.inscatter[2] );
				p->uni3f( "atDirIns", key * ho.dir[0], key * ho.dir[1], key * ho.dir[2] );
				p->uni3f( "atDirL", up ? sunW[0] : moonW[0], up ? sunW[1] : moonW[1], up ? sunW[2] : moonW[2] );
				p->uni1f( "atDirExp", ho.dirExp );
			}
			static float tintHeld[kTintN][3] = {};	// lane VKSKY1: what GL's atTint holds (a raw write; 0 until the first)
			if ( ( tintOn || recOn ) && tintLoc >= 0 ) {
				fn->glUniform3fv( tintLoc, kTintN, &in.tint[0][0] );
				std::memcpy( tintHeld, in.tint, sizeof( tintHeld ) );
			}
			bool vkDrew = false;
			if ( vkWant ) {
				std::string vkWhy;
				if ( perPixel ) {
					WwVkPresent::skyOnGl( "the per-pixel march red (WW_ATMO_RED=perpixel)" );
				} else {
					vkDrew = skyOnVulkan( r, p, vkColor, vp, g, tintHeld, vkWhy );
				}
				skyVkSay( true, nullptr );
			} else if ( vkColor ) {
				skyVkSay( false, "red WW_VKVIEW_SKY_RED=1 or the view not on Vulkan" );
			}
			if ( !vkDrew )
				quad( r );
			{	// lane VKFAR2 G2: what a failed held crossing redraws on GL (wwAtmoSkyGlAgain)
				SkyAgain & again = skyAgain();
				again.on = vkDrew;
				std::memcpy( again.vp, vp, sizeof( again.vp ) );
				again.lut[0] = g.trans.tex;
				again.lut[1] = g.sunView.tex;
				again.lut[2] = g.moonView.tex;
				again.lut[3] = g.ms.tex;
			}
			r->stopProgram();
		} else {
			ok = false;
			why = QStringLiteral( "atmo_sky.prog did not link" );
		}
	}
	for ( int u = 3; u >= 0; u-- ) {	// SKY2B: unit 3 = the sky pass's MS table
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	fn->glActiveTexture( GLenum( prevActive ) );
	if ( wasDepth )
		fn->glEnable( GL_DEPTH_TEST );
	if ( wasBlend )
		fn->glEnable( GL_BLEND );
	if ( wasCull )
		fn->glEnable( GL_CULL_FACE );
	if ( wasScissor )
		fn->glEnable( GL_SCISSOR_TEST );
	if ( wasStencil )
		fn->glEnable( GL_STENCIL_TEST );
	fn->glDepthMask( depthMask );
	if ( !in.capture && g.timed ) {	// lane EMPTY240 R10-2: 1 frame in 8
		fn->glQueryCounter( g.q[g.cur * 2 + 1], kTimestamp );
		g.pending[g.cur] = true;
		g.cur = 1 - g.cur;
	}
	g_last = ok ? &g : nullptr;
	if ( !in.capture ) {	// lane CLOUD2: what the volume clouds light with
		WwAtmoFrame & f = g_frame;
		f.valid = ok;
		std::copy( sunW, sunW + 3, f.sunW );
		std::copy( moonW, moonW + 3, f.moonW );
		f.sunK = sunK;
		f.moonK = moonK;
		f.moonKey = moonKey;
		f.camR = camR;
		std::copy( s.haze, s.haze + 3, f.haze );
		f.trans = g.trans.tex;
		f.sunView = g.sunView.tex;
		f.moonView = moonK > 0.0f ? g.moonView.tex : g.sunView.tex;
		f.viewW = vw;
		f.viewH = vh;
		f.frame = s.frame;
		f.moonDiscAir = discAir[1];	// lane FIX1101A (moon): our globe's gain through the air
		f.tintOn = s.tintDrawn && ok;
		const bool recOn = ok && in.tintOk && in.recNight[1] > 0.0f;	// MODULES1 R7
		f.recNight[0] = recOn ? in.recNight[0] : 0.0f;
		f.recNight[1] = recOn ? in.recNight[1] : 0.0f;
		if ( f.tintOn || recOn )
			std::copy( &in.tint[0][0], &in.tint[0][0] + kTintN * 3, &f.tint[0][0] );
	}

	const float sunEl = std::asin( std::clamp( sunW[2], -1.0f, 1.0f ) ) * 180.0f / kPi;
	QString reds;
	for ( const char * w : { "noozone", "noms", "nohaze", "msold", "nofloor" } )	// FIX1101A (atmo): msold, nofloor
		if ( red( w ) )
			reds = QStringLiteral( ",RED=%1" ).arg( QLatin1StringView( w ) );
	for ( const char * w : { "nosunt", "double", "skyclamp", "apband", "bandfar", "bandfull" } )
		if ( apRed( w ) )
			reds += QStringLiteral( ",AP_RED=%1" ).arg( QLatin1StringView( w ) );
	if ( in.discs )
		reds += wwAtmoDiscRed( "nophase" ) ? QStringLiteral( ",discs=ours,DISC_RED=nophase" ) : QStringLiteral( ",discs=ours" );
	// lane FIX1101A (moon): the sun disc's / our globe's gain through the air (1 = none: no air, or the red airband)
	reds += QStringLiteral( ",disc_air=%1/%2%3" ).arg( double( discAir[0] ), 0, 'f', 3 ).arg( double( discAir[1] ), 0, 'f', 3 )
		.arg( wwAtmoDiscRed( "airband" ) ? QStringLiteral( ",DISC_RED=airband" ) : QString() );
	if ( tintNow( s ) > 0 )	// lane SKYA (ATMOCHECK1); LATE 7: a glowing sky too
		reds += in.tintOk ? ( wwAtmoTintRedFlat() ? QStringLiteral( ",tint=weather,TINT_RED=flat" )
			: wwAtmoTintRedPhysical() ? QStringLiteral( ",tint=weather,TINT_RED=physical" ) : QStringLiteral( ",tint=weather(ap,amb)" ) )
			: QStringLiteral( ",tint=refused(no dome)" );
	if ( in.recNight[1] > 0.0f )	// MODULES1 R7: the record's night sky as drawn
		reds += !in.tintOk ? QStringLiteral( ",nightsky=refused(no dome)" )
			: in.recNight[0] > 0.0f ? QString( ",nightsky=record(x%1)" ).arg( double( in.recNight[1] ), 0, 'f', 3 )
			: QString( ",nightsky=game(+record x%1,zenith +%2)" ).arg( double( in.recNight[1] ), 0, 'f', 3 )
				.arg( double( ( 0.2126f * in.tint[16][0] + 0.7152f * in.tint[16][1] + 0.0722f * in.tint[16][2] ) * in.recNight[1] ), 0, 'g', 3 );
	s.last = ok ? QString( "physical(tier=%1,view=%2x%3,ms=%4,haze=%5/km@%6km,sun_elev=%7,k=%8,moon=%9%10)" )
			.arg( QLatin1StringView( tierName( s.tier ) ) ).arg( vw ).arg( vh ).arg( msN )
			.arg( double( s.haze[0] ), 0, 'f', 3 ).arg( double( s.haze[1] ), 0, 'f', 3 ).arg( double( sunEl ), 0, 'f', 1 )
			.arg( double( sunK / kPi ), 0, 'f', 3 ).arg( moonK > 0.0f ? QStringLiteral( "up" ) : QStringLiteral( "down" ) ).arg( reds )
			+ ( apLine.isEmpty() ? QString() : QStringLiteral( "," ) + apLine )
		: QString( "physical:refused(%1)" ).arg( why );
	if ( line )
		*line = s.last;
	return ok;
}

unsigned wwAtmoTransmittanceTex()
{
	return g_last ? g_last->trans.tex : 0;
}

unsigned wwAtmoMultiScatterTex()
{
	return g_last ? g_last->ms.tex : 0;
}

const WwAtmoFrame & wwAtmoFrame()
{
	return g_frame;
}

bool wwAtmoSkyGlAgain( Renderer * r )
{
	SkyAgain & a = skyAgain();
	if ( !a.on || !r )
		return false;
	a.on = false;
	auto fn = r->fn;
	auto p = r->useProgram( "atmo_sky.prog" );
	if ( !p )
		return false;
	// step 3's state: no depth, blend, cull, scissor or stencil; the scissor and stencil come back as they were
	const bool wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST ), wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );
	glViewport( a.vp[0], a.vp[1], a.vp[2], a.vp[3] );
	for ( int u = 0; u < 4; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, a.lut[u] );
	}
	quad( r );
	r->stopProgram();
	for ( int u = 3; u >= 0; u-- ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	if ( wasScissor )
		fn->glEnable( GL_SCISSOR_TEST );
	if ( wasStencil )
		fn->glEnable( GL_STENCIL_TEST );
	return true;
}

const char * wwAtmoHazeSource()
{
	return g_hazeSrc;
}

unsigned wwAtmoSkyViewTex()
{
	return g_last ? g_last->sunView.tex : 0;
}

void wwAtmoTransmittance( float heightKm, float cosZenith, float out[3] )
{
	cpuTrans( heightKm, cosZenith, as().haze, red( "noozone" ), out, g_ozone );
}

float wwAtmoClearZenithTransmittance()
{
	static float memo = -1.0f;
	if ( memo < 0.0f ) {	// the clear-day reference air (kClearDayVisM, the hazek reference above), sea level, ozone x1
		const float ref[3] = { WwWeatherRecxMath::hazeFromVisibility( kClearDayVisM, kRay[1] + kMieE ), 1.2f, 0.0f };
		float t[3];
		cpuTrans( 0.0f, 1.0f, ref, false, t );
		memo = lum( t );
	}
	return memo;
}

int wwAtmoAp()
{
	return as().ap;
}

void wwAtmoSetAp( int on )
{
	AtState & s = as();
	if ( s.apPinned )
		return;
	s.ap = on ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kApKey ), s.ap );
}

bool wwAtmoApPinned()
{
	return as().apPinned;
}

int wwAtmoSun()
{
	return as().sun;
}

void wwAtmoSetSun( int mode )
{
	AtState & s = as();
	if ( s.sunPinned )
		return;
	s.sun = std::clamp( mode, 0, 2 );
	QSettings().setValue( QLatin1StringView( kSunKey ), s.sun );
}

bool wwAtmoSunPinned()
{
	return as().sunPinned;
}

int wwAtmoSunKey()
{
	const AtState & s = as();
	// lane SKY2B (SKYAFIX1): the red nohaze changes the key's haze too, so it moves the key (a live set kept the old one)
	// lane EMPTY240 R12-1: the red read once per switch generation (red WW_CAMUNI_RED=envkeys: per call)
	WW_SWITCH_STATIC( bool, flat, wwEnvStr( "WW_ATMO_SUN_RED" ).trimmed().toLower() == QLatin1StringView( "flat" ) );
	const bool isFlat = wwCamUniRed( "envkeys" ) ? wwEnvStr( "WW_ATMO_SUN_RED" ).trimmed().toLower() == QLatin1StringView( "flat" )
		: flat;
	return s.tier > 0 ? s.sun + 3 * isFlat + 6 * red( "nohaze" ) : 0;
}

int wwAtmoNight()
{
	return as().night;
}

void wwAtmoSetNight( int on )
{
	AtState & s = as();
	if ( s.nightPinned )
		return;
	s.night = on ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kNightKey ), s.night );
}

bool wwAtmoNightPinned()
{
	return as().nightPinned;
}

bool wwAtmoNightOn()
{
	const AtState & s = as();
	return s.tier > 0 && s.night > 0;
}

int wwAtmoNightKey( int phase )
{
	return wwAtmoNightOn() ? 1 + ( phase & 7 ) + 8 * int( nightRed( "nophase" ) ) : 0;
}

float wwAtmoMoonFactor( int phase )
{
	return wwAtmoNightOn() ? moonPhaseFactor( phase, nightRed( "nophase" ) ) : 1.0f;
}

bool wwAtmoDiscRed( const char * word )
{
	WW_SWITCH_STATIC( QString, w, wwEnvStr( "WW_ATMO_DISC_RED" ).trimmed().toLower() );	// lane EMPTY240 R11-2
	return w == QLatin1StringView( word );
}

bool wwAtmoDiscs()
{
	return as().tier > 0 && !wwAtmoDiscRed( "vanilla" );
}

float wwAtmoMoonFactorDeg( float alphaDeg )
{
	return ( wwAtmoNightOn() && !nightRed( "nophase" ) ) ? float( wwskydisc::ksFactor( alphaDeg ) ) : 1.0f;
}

void wwAtmoStarExtinction( float mu, float out[3] )
{
	out[0] = out[1] = out[2] = 1.0f;
	AtState & s = as();
	if ( !wwAtmoNightOn() )
		return;
	const float key[4] = { s.haze[0], s.haze[1], s.haze[2], nightRed( "noext" ) ? 1.0f : 0.0f };
	if ( !std::equal( key, key + 4, s.extHaze ) ) {
		std::copy( key, key + 4, s.extHaze );
		for ( int i = 0; i <= 32; i++ )
			starExtinction( float( i ) / 32.0f, s.haze, key[3] > 0.0f, s.ext[i] );
	}
	const float x = std::clamp( mu, 0.0f, 1.0f ) * 32.0f;
	const int i = std::min( int( x ), 31 );
	const float t = x - float( i );
	for ( int c = 0; c < 3; c++ )
		out[c] = s.ext[i][c] * ( 1.0f - t ) + s.ext[i + 1][c] * t;
}

bool wwAtmoKeyLight( float muLight, const float fog[4], float keyLum45, float sun[3], float amb[3], float dalc[6][3] )
{
	const AtState & s = as();
	if ( s.tier <= 0 || ( s.sun <= 0 && !wwPhysSkyOn() ) )	// lane PHYSUNITS1: real units take the air's key always
		return false;
	const bool flat = wwEnvStr( "WW_ATMO_SUN_RED" ).trimmed().toLower() == QLatin1StringView( "flat" );
	float haze[3];
	hazeFromFog( fog[0], fog[1], fog[2], fog[3], red( "nohaze" ), haze );
	if ( !red( "nohaze" ) )
		clearDayHaze( haze, fog[0] > 0.0f && fog[1] > 0.0f );	// lane WX1; SHAFTS1b: clear day, then the .recx
	/* lane PHYSUNITS1: keyLum45 is the top-of-atmosphere light over pi; the key is that x T(mu) (Full), so sunLight's
	 * division by the 45-degree transmittance is undone here */
	const bool phys = wwPhysSkyOn();
	if ( phys ) {
		float t45[3];
		cpuTrans( 0.0f, 0.70710678f, haze, false, t45 );
		keyLum45 *= std::max( 1e-4f, lum( t45 ) );
	}
	float rows[7][3];
	std::copy( amb, amb + 3, rows[0] );
	for ( int a = 0; a < 6; a++ )
		std::copy( dalc[a], dalc[a] + 3, rows[1 + a] );
	const float was[3] = { sun[0], sun[1], sun[2] };
	// SKY2B (SKYTINT2): under Weather Tint the ambient (and the DALC) keeps the weather's own color; the sun is still tinted
	const bool tintAmb = tintNow( s ) > 0 && s.tintDrawn && !wwAtmoTintRedPhysical();
	skyKeyLight( phys ? 2 : s.sun, muLight, haze, keyLum45, flat, sun, rows, tintAmb ? 0 : 7 );
	std::copy( rows[0], rows[0] + 3, amb );
	for ( int a = 0; a < 6; a++ )
		std::copy( rows[1 + a], rows[1 + a] + 3, dalc[a] );
	// stderr: every change of the light's inputs (SKY2B: every 240th call printed a stale mu beside a live hour change)
	static float last[4] = { -9.0f, -9.0f, -9.0f, -9.0f };
	const float now[4] = { muLight, float( s.sun ) + ( flat ? 4.0f : 0.0f ) + ( tintAmb ? 8.0f : 0.0f ), haze[0], keyLum45 };
	if ( !std::equal( now, now + 4, last ) ) {
		std::copy( now, now + 4, last );
		fprintf( stderr, "atmo sun: mode=%s%s%s mu=%.3f key %.4f,%.4f,%.4f -> %.4f,%.4f,%.4f amb -> %.4f,%.4f,%.4f\n",
			s.sun == 2 ? "full" : "tint", flat ? ",RED=flat" : "", tintAmb ? ",amb=weather" : "", double( muLight ), double( was[0] ), double( was[1] ),
			double( was[2] ), double( sun[0] ), double( sun[1] ), double( sun[2] ), double( amb[0] ), double( amb[1] ),
			double( amb[2] ) );
	}
	return true;
}

void wwAtmoWbGain( float out[3] )
{
	out[0] = out[1] = out[2] = 1.0f;
	const QString e = wwEnvStr( "WW_CELL_WB" ).trimmed().toLower();
	if ( e.isEmpty() || e == QLatin1StringView( "off" ) || e == QLatin1StringView( "0" ) )
		return;
	QString how;
	if ( e == QLatin1StringView( "day45" ) ) {
		const AtState & s = as();
		float t45[3];
		cpuTrans( 0.0f, 0.70710678f, s.haze, false, t45, g_ozone );	// the last drawn sky's air (clear air before one)
		const float l = lum( t45 );
		for ( int c = 0; c < 3; c++ )
			out[c] = t45[c] > 1e-6f ? l / t45[c] : 1.0f;
		how = QStringLiteral( "day45(haze=%1/km@%2km)" ).arg( double( s.haze[0] ), 0, 'f', 3 ).arg( double( s.haze[1] ), 0, 'f', 3 );
	} else {
		const QStringList p = e.split( QChar( ',' ) );
		if ( p.size() == 3 )
			for ( int c = 0; c < 3; c++ )
				out[c] = std::clamp( p.at( c ).toFloat(), 0.05f, 20.0f );
		how = QStringLiteral( "explicit" );
	}
	static float last[3] = { -1.0f, -1.0f, -1.0f };
	if ( !std::equal( out, out + 3, last ) ) {
		std::copy( out, out + 3, last );
		fprintf( stderr, "cell wb: %s gain=%.4f,%.4f,%.4f\n", qPrintable( how ), double( out[0] ), double( out[1] ), double( out[2] ) );
	}
}

void wwAtmoApFrame()
{
	for ( AtGpu & g : gpus() )
		g.ap.valid = false;
	atNative().apValid = false;
	atNative().keys.apKey = 0;
	g_frame.valid = false;	// lane CLOUD2: this frame's sky refills it
	as().frame++;
}

int wwAtmoGi()
{
	return as().gi;
}

// ---- MODULES1 R6-12 b: the Sun and Moon Size row ----
int wwAtmoBodySize()
{
	return as().bodySize;
}

void wwAtmoSetBodySize( int v )
{
	AtState & s = as();
	if ( s.bodySizePinned )
		return;
	s.bodySize = std::clamp( v, 0, 3 );
	QSettings().setValue( QLatin1StringView( kBodyKey ), s.bodySize );
}

float wwAtmoBodyScale( bool moon )
{
	const AtState & s = as();
	const float game = moon ? s.gameMoon : s.gameSun;
	if ( s.bodySize <= 0 || !( game > 0.0f ) )
		return 1.0f;
	const float real = float( std::tan( ( moon ? wwskydisc::kMoonHalfDeg : wwskydisc::kSunHalfDeg ) * wwskydisc::kRad ) );
	// never under the true size; the bound keeps a broken record from filling the sky (a disc 30 degrees across)
	const float full = std::clamp( game * ( s.bodySize == 3 ? 1.5f : 1.0f ) / real, 1.0f, 58.0f );
	if ( s.bodySize != 1 )
		return full;
	/* MODULES1 round 10 (bungo 11-11: "ours was way too small", the game's "too big"): Medium. The moon 4 degrees
	 * across (never over the game's own); the sun the same share, in log size, of the way from its true size to the
	 * game's (moon x7.70 of x27.44 = 0.616 of the way; the sun x4.72 ^ 0.616 = x2.60, 1.39 degrees). */
	const float moonGame = s.gameMoon > 0.0f
		? std::clamp( s.gameMoon / float( std::tan( wwskydisc::kMoonHalfDeg * wwskydisc::kRad ) ), 1.0f, 58.0f ) : 1.0f;
	const float moonMed = std::min( float( std::tan( 2.0 * wwskydisc::kRad ) / std::tan( wwskydisc::kMoonHalfDeg * wwskydisc::kRad ) ), moonGame );
	if ( moon )
		return moonMed;
	const float p = moonGame > 1.0001f ? std::log( moonMed ) / std::log( moonGame ) : 1.0f;
	return std::pow( full, p );
}

void wwAtmoSetBodyGame( float sunTanHalf, float moonTanHalf )
{
	AtState & s = as();
	s.gameSun = sunTanHalf;
	s.gameMoon = moonTanHalf;
	static QString said;
	const char * names[4] = { "Physical", "Medium (moon 4 deg)", "Game", "Large (Game x 1.5)" };
	const double ks = wwAtmoBodyScale( false ), km = wwAtmoBodyScale( true );
	const double ts = std::tan( wwskydisc::kSunHalfDeg * wwskydisc::kRad ), tm = std::tan( wwskydisc::kMoonHalfDeg * wwskydisc::kRad );
	const QString line = QStringLiteral( "sky bodies size: row %1%2; sun disc drawn %3 deg across (true %4, x%5), moon %6 deg (true %7, x%8); the game's own: sun %9 deg, moon %10 deg (the record's quad x the art's disc share); disc and glare only, the light reads the true sizes (red: the row's Physical, WW_ATMO_BODYSIZE=physical)" )
		.arg( QLatin1String( names[std::clamp( s.bodySize, 0, 3 )] ), s.bodySizePinned ? QStringLiteral( " (PINNED)" ) : QString() )
		.arg( 2.0 * std::atan( ts * ks ) / wwskydisc::kRad, 0, 'f', 2 ).arg( 2.0 * wwskydisc::kSunHalfDeg, 0, 'f', 3 ).arg( ks, 0, 'f', 2 )
		.arg( 2.0 * std::atan( tm * km ) / wwskydisc::kRad, 0, 'f', 2 ).arg( 2.0 * wwskydisc::kMoonHalfDeg, 0, 'f', 3 ).arg( km, 0, 'f', 2 )
		.arg( 2.0 * std::atan( double( sunTanHalf ) ) / wwskydisc::kRad, 0, 'f', 2 ).arg( 2.0 * std::atan( double( moonTanHalf ) ) / wwskydisc::kRad, 0, 'f', 2 );
	if ( line != said ) {
		said = line;
		fprintf( stderr, "%s\n", qPrintable( line ) );
	}
}

void wwAtmoSetGi( int on )
{
	AtState & s = as();
	if ( s.giPinned )
		return;
	s.gi = on ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kGiKey ), s.gi );
}

bool wwAtmoGiPinned()
{
	return as().giPinned;
}

bool wwAtmoGiActive()
{
	const AtState & s = as();
	return s.gi > 0 && s.tier > 0;
}

/* FIX1101A (LATE ITEM 15d): the physical sky's irradiance on the six world axes for the ray-traced GI's sky (sun toward
 * sunTo, sun irradiance 1, the last drawn haze; kept while sun, haze and height stand).
 * GISKYTWIN: the drawn sky's own model (atmomath skyIrradianceAxesDrawn: its transmittance + MS tables at this tier's
 * size, its 30-step march with MS) from hKm (the probes' height), within 0.6 % of the GPU sky (tests/features/sky/gisky twin).
 * The old single-scatter twin read +Z R/B 0.87 where the drawn sky reads 0.53: launch key WW_CELL_RTDDGI_SKYTWIN_RED=1
 * keeps it (skyIrradianceAxes, from the ground, the exact haze). The twin takes the haze in 2 % steps, so its tables
 * (~70-300 ms on 8 threads) rebuild only on a step; a new sun or height alone is ~3 ms.
 * False while Physical Sky is off or the sun is under the horizon (the weather's ambient stays the GI's sky then). */
/* the drawn sky's CPU tables (atmomath skyTablesBuild), one set for the GI's sky and the fog's horizon (MODULES1 M8):
 * both key them on the same 2 % haze steps and tier, so they rebuild once per step, not once per caller */
static SkyTables & drawnTables()
{
	static SkyTables t;
	return t;
}

bool wwAtmoGiSkyTwinRed()
{
	static const bool red = wwEnvStr( "WW_CELL_RTDDGI_SKYTWIN_RED" ).trimmed() == QLatin1StringView( "1" );
	return red;
}

bool wwAtmoGiSkyAxes( const float sunTo[3], float out[6][3], float * trans, float hKm )
{
	const AtState & s = as();
	if ( s.tier <= 0 || sunTo[2] <= 0.0f )
		return false;
	const bool twinRed = wwAtmoGiSkyTwinRed();
	const int msN = s.tier == 1 ? 16 : 32;
	auto q2 = []( float x ) { return x > 1e-4f ? std::exp( std::round( std::log( x ) * 50.0f ) / 50.0f ) : x; };
	const float hq[3] = { twinRed ? s.haze[0] : q2( s.haze[0] ), twinRed ? s.haze[1] : q2( s.haze[1] ),
		twinRed ? s.haze[2] : std::round( s.haze[2] * 100.0f ) / 100.0f };
	const float h = twinRed ? 0.0f : std::round( std::clamp( hKm, 0.002f, 80.0f ) * 1000.0f ) / 1000.0f;
	static float key[11] = { -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f, -9.0f };
	static float memo[6][3], memoT[3];
	SkyTables & tables = drawnTables();
	const float now[11] = { sunTo[0], sunTo[1], sunTo[2], hq[0], hq[1], hq[2], h, g_ozone, float( msN ), twinRed ? 1.0f : 0.0f,
		hazeOpticsStamp() };	// NIGHTHAZE1: a new hazeType re-reads the twin
	if ( !std::equal( now, now + 11, key ) ) {
		std::copy( now, now + 11, key );
		if ( twinRed )
			skyIrradianceAxes( sunTo, s.haze, memo );
		else
			skyIrradianceAxesDrawn( sunTo, hq, h, g_ozone, tables, memo, msN );
		cpuTrans( 0.0f, sunTo[2], s.haze, false, memoT );   // GITRUTH1: the sun's own transmittance (the absolute level)
	}
	if ( trans )
		std::copy( memoT, memoT + 3, trans );
	for ( int a = 0; a < 6; a++ )
		for ( int c = 0; c < 3; c++ )
			out[a][c] = memo[a][c];
	return true;
}

/* MODULES1 M8 (bungo 11-10, 3 AM: a hard bright-blue horizon line against a black sky): the drawn sky's colour just
 * above the horizon (elevation 0.57 deg, the mean of 16 azimuths) in scene units, as atmo_sky.frag draws it: the sun's
 * and the moon's scatter (sunK, moonK of the last drawn frame), the night floor seen slant, the Weather Tint. The fog's
 * far colours take it (lookdevstage.cpp wwLookdevFogUniforms). False before a sky is drawn or with the sky off. */
void wwAtmoSetNightSky( const WwNightSky & n )
{
	g_night = n;
}

const WwNightSky & wwAtmoNightSky()
{
	return g_night;
}

void wwAtmoNightSkyGot( int who, float unit, float level )
{
	if ( who < 0 || who >= WwNsCount )
		return;
	g_nsUnit[who] = unit;
	g_nsLevel[who] = level;
	// the line follows the DRAWN sky's report (once a frame, after the light was computed); 2 % steps
	if ( who != WwNsDrawn )
		return;
	auto q = []( float x ) { return x > 1e-12f ? int( std::lround( std::log( x ) * 50.0f ) ) : -99999; };
	const WwNightSky & n = g_night;
	static int key[2 * WwNsCount + 4] = { -1 };
	int now[2 * WwNsCount + 4];
	for ( int i = 0; i < WwNsCount; i++ ) {
		now[2 * i] = q( g_nsUnit[i] );
		now[2 * i + 1] = q( g_nsLevel[i] );
	}
	now[2 * WwNsCount] = n.mode;
	now[2 * WwNsCount + 1] = q( n.gain );
	now[2 * WwNsCount + 2] = q( n.floorGain );
	now[2 * WwNsCount + 3] = int( std::lround( n.share * 50.0f ) );
	if ( std::equal( now, now + 2 * WwNsCount + 4, key ) )
		return;
	std::copy( now, now + 2 * WwNsCount + 4, key );
	const double dv = g_nsUnit[WwNsVolumes] > 0.0f ? double( g_nsUnit[WwNsDrawn] / g_nsUnit[WwNsVolumes] ) : 0.0;
	fprintf( stderr, "night sky: %s factor x%.4g at this light x%.4g (%.3g stops under the Day key, the moon's phase share %.3g cancelled; night share %.2f, floor x%.4g); "
		"unit x gain each reader took: drawn sky %.5g, probes' capture %.5g, RTXGI miss sky %.5g (level +Z %.5g), ambient axes %.5g (level +Z %.5g), "
		"night air %.5g, far horizon %.5g, 2D clouds %.5g; drawn : RTXGI %.4f (bar 0.95..1.05; 0 = no volume yet); "
		"reds WW_NIGHTSKY_RED=physical (no factor) / record (the record dome's crossfade), WW_NIGHTSKY_STOPS (live)\n",
		n.mode == 0 ? "physical sky x one factor" : n.mode == 1 ? "RED WW_NIGHTSKY_RED=physical:" : "RED WW_NIGHTSKY_RED=record:",
		double( n.factor ), double( n.gain ), double( n.stops ), double( n.phase ), double( n.share ), double( n.floorGain ),
		double( g_nsUnit[WwNsDrawn] ), double( g_nsUnit[WwNsProbes] ), double( g_nsUnit[WwNsVolumes] ), double( g_nsLevel[WwNsVolumes] ),
		double( g_nsUnit[WwNsAmbient] ), double( g_nsLevel[WwNsAmbient] ), double( g_nsLevel[WwNsAir] ), double( g_nsLevel[WwNsFar] ),
		double( g_nsLevel[WwNsClouds] ), dv );
}

//! the night floor per unit sun irradiance: atmosphere.cpp medium()'s atFloor, atmo_sky.frag's slant shell
static void nightFloorRgb( float fl[3] )
{
	fl[0] = fl[1] = fl[2] = 0.0f;
	if ( red( "nofloor" ) )
		return;
	if ( hazeOptics().glowSet ) {	// NIGHTHAZE1: as medium()'s atFloor
		const float b = std::min( g_airglow, 1.0f );
		for ( int c = 0; c < 3; c++ )
			fl[c] = kNightFloor[c] * b + kNightFloorLum * hazeOptics().glow[c];
	} else if ( g_airglow <= 1.0f || red( "glowgrey" ) ) {
		for ( int c = 0; c < 3; c++ )
			fl[c] = kNightFloor[c] * g_airglow;
	} else {
		const float ex = kNightFloorLum * ( g_airglow - 1.0f );
		for ( int c = 0; c < 3; c++ )
			fl[c] = kNightFloor[c] + ex * kGreenLine5577[c];
	}
}

bool wwAtmoNightFloorScene( float out[3], float * unit )
{
	const WwAtmoFrame & f = g_frame;
	if ( !f.valid || as().tier <= 0 || f.sunK <= 0.0f )
		return false;
	float fl[3];
	nightFloorRgb( fl );
	for ( int c = 0; c < 3; c++ )
		out[c] = f.sunK * fl[c] * g_night.floorGain;
	if ( unit )
		*unit = f.sunK * g_night.floorGain;
	return out[0] + out[1] + out[2] > 0.0f;
}

bool wwAtmoAirExtras( WwAtmoAirExtras & o )
{
	const WwAtmoFrame & f = g_frame;
	const HazeOptics & ho = hazeOptics();
	o = WwAtmoAirExtras();
	if ( !f.valid || as().tier <= 0 || f.sunK <= 0.0f )
		return false;
	const float u = f.sunK * g_night.floorGain * kNightFloorLum;
	const bool up = f.sunW[2] > 0.0f;
	const float key = up ? f.sunK : f.moonK;
	for ( int c = 0; c < 3; c++ ) {
		o.glow[c] = u * ho.glow[c];
		o.inscatter[c] = f.sunK * ho.inscatter[c];
		o.dir[c] = key * ho.dir[c];
		o.lightW[c] = up ? f.sunW[c] : f.moonW[c];
	}
	o.dirExp = ho.dirExp;
	o.dirStartM = ho.dirStart;
	return o.glow[0] + o.glow[1] + o.glow[2] + o.inscatter[0] + o.inscatter[1] + o.inscatter[2] + o.dir[0] + o.dir[1] + o.dir[2] > 0.0f;
}

bool wwAtmoHorizon( float out[3] )
{
	const WwAtmoFrame & f = g_frame;
	const AtState & s = as();
	if ( !f.valid || s.tier <= 0 || f.camR <= 0.0f )
		return false;
	const int msN = s.tier == 1 ? 16 : 32;
	auto q2 = []( float x ) { return x > 1e-4f ? std::exp( std::round( std::log( x ) * 50.0f ) / 50.0f ) : x; };
	const float hq[3] = { q2( f.haze[0] ), q2( f.haze[1] ), std::round( f.haze[2] * 100.0f ) / 100.0f };
	static float key[15] = { -9.0f };
	static float memo[3];
	const float now[15] = { f.sunW[0], f.sunW[1], f.sunW[2], f.moonW[0], f.moonW[1], f.moonW[2], f.sunK, f.moonK, f.camR,
		hq[0], hq[1], hq[2], g_ozone * 64.0f + float( msN ), g_night.floorGain, hazeOpticsStamp() };
	if ( !std::equal( now, now + 15, key ) ) {
		std::copy( now, now + 15, key );
		SkyTables & T = drawnTables();
		skyTablesBuild( hq, g_ozone, msN, T );
		constexpr float vz = 0.01f;
		const float ch = std::sqrt( 1.0f - vz * vz );
		double acc[3] = { 0, 0, 0 }, accM[3] = { 0, 0, 0 };
		constexpr int NA = 16;
		for ( int a = 0; a < NA; a++ ) {
			const float az = ( float( a ) + 0.5f ) * 2.0f * float( kPi ) / float( NA );
			const float v[3] = { ch * std::cos( az ), ch * std::sin( az ), vz };
			double L[3];
			skyMarch( T, hq, g_ozone, f.camR, v, f.sunW, L );
			for ( int c = 0; c < 3; c++ )
				acc[c] += double( f.sunK ) * L[c];
			if ( f.moonK > 0.0f ) {
				skyMarch( T, hq, g_ozone, f.camR, v, f.moonW, L );
				for ( int c = 0; c < 3; c++ )
					accM[c] += double( f.moonK ) * L[c];
			}
		}
		float fl[3];
		nightFloorRgb( fl );
		float tr[3];
		cpuTrans( f.camR - kRb, vz, hq, red( "noozone" ), tr, g_ozone );
		const float vr = 1.0f / std::sqrt( std::max( 1.0f - 0.97226f * ( 1.0f - vz * vz ), 0.02f ) );
		float fp[3];
		for ( int c = 0; c < 3; c++ ) {
			fp[c] = f.sunK * fl[c] * g_night.floorGain * vr * tr[c];
			memo[c] = float( ( acc[c] + accM[c] ) / NA ) + fp[c];
		}
		/* NIGHTHAZE1: the haze's light at night, by part, when it moves 5 % or the haze changes (the fog's night colour
		 * is this horizon: lookdevstage.cpp fogNight) */
		static float lastL = -1.0f, lastStamp = -1.0f;
		const float l = 0.2126f * memo[0] + 0.7152f * memo[1] + 0.0722f * memo[2];
		if ( f.sunW[2] < 0.0f && ( std::fabs( l - lastL ) > 0.05f * std::max( lastL, 1e-12f ) || now[14] != lastStamp ) ) {
			lastL = l;
			lastStamp = now[14];
			const HazeOptics & ho = hazeOptics();
			fprintf( stderr, "night haze: horizon %.4g,%.4g,%.4g = moon %.4g,%.4g,%.4g + sun %.4g,%.4g,%.4g + floor %.4g,%.4g,%.4g;"
				" haze albedo %.3f,%.3f,%.3f scatter %s (red WW_ATMO_RED=greyms)\n",
				double( memo[0] ), double( memo[1] ), double( memo[2] ), accM[0] / NA, accM[1] / NA, accM[2] / NA,
				acc[0] / NA, acc[1] / NA, acc[2] / NA, double( fp[0] ), double( fp[1] ), double( fp[2] ),
				double( ho.albedo[0] ), double( ho.albedo[1] ), double( ho.albedo[2] ), ho.greyMs ? "grey(red)" : "per-colour" );
		}
	}
	std::copy( memo, memo + 3, out );
	if ( f.tintOn || f.recNight[1] > 0.0f ) {	// atmo_sky.frag atRecNight, then atWeatherTint, at the same elevation
		const float t = std::sqrt( std::asin( 0.01f ) * 57.29578f / 90.0f ) * 16.0f;
		const int i = std::min( int( t ), 15 );
		float w[3];
		for ( int c = 0; c < 3; c++ )
			w[c] = f.tint[i][c] + ( f.tint[i + 1][c] - f.tint[i][c] ) * ( t - float( i ) );
		for ( int c = 0; c < 3; c++ )	// MODULES1 R7: the record's night sky
			out[c] = out[c] * ( 1.0f - f.recNight[0] ) + w[c] * f.recNight[1];
		const float lw = 0.2126f * w[0] + 0.7152f * w[1] + 0.0722f * w[2];
		const float lc = 0.2126f * out[0] + 0.7152f * out[1] + 0.0722f * out[2];
		if ( f.tintOn && lw > 1e-8f )
			for ( int c = 0; c < 3; c++ )
				out[c] = w[c] * lc / lw;
	}
	return true;
}

bool wwAtmoGiRedDome()
{
	return wwEnvStr( "WW_ATMO_GI_RED" ).trimmed().toLower() == QLatin1StringView( "dome" );
}

bool wwAtmoGiRedCamZ()
{
	return wwEnvStr( "WW_ATMO_GI_RED" ).trimmed().toLower() == QLatin1StringView( "camz" );
}

int wwAtmoTint()
{
	return as().tint;
}

void wwAtmoSetTint( int mode )
{
	AtState & s = as();
	if ( s.tintPinned )
		return;
	s.tint = mode ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kTintKey ), s.tint );
}

bool wwAtmoTintPinned()
{
	return as().tintPinned;
}

bool wwAtmoTintRedFlat()
{
	return wwEnvStr( "WW_ATMO_TINT_RED" ).trimmed().toLower() == QLatin1StringView( "flat" );
}

void wwAtmoSetGlowSky( bool glow )
{
	as().glowSky = glow;
}

int wwAtmoTintDrawn()
{
	return tintNow( as() );
}

bool wwAtmoTintRedPhysical()
{
	return wwEnvStr( "WW_ATMO_TINT_RED" ).trimmed().toLower() == QLatin1StringView( "physical" );
}

int wwAtmoExpo()
{
	return as().expo;
}

void wwAtmoSetExpo( int on )
{
	AtState & s = as();
	if ( s.expoPinned )
		return;
	s.expo = on ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kExpoKey ), s.expo );
}

bool wwAtmoExpoPinned()
{
	return as().expoPinned;
}

float wwAtmoAdapted( float sceneMean, int counted, int total )
{
	const AtState & s = as();
	// the sky read within the last two frames only (an interior, or the Physical Sky just turned off: the scene alone)
	if ( s.tier <= 0 || s.expo <= 0 || s.skyMean < 0.0f || total <= 0 || s.frame > s.skyFrame + 1 + skyReadEvery() )
		return sceneMean;
	const float a = adaptedWithSky( sceneMean, float( counted ) / float( total ), s.skyMean, expoRed( "skyzero" ) );
	// stderr: when the cover or the sky's mean moves by 1 % (SKY2B: every 600th call hid the live set's own value)
	static float lastCover = -1.0f, lastSky = -1.0f;
	const float cover = float( counted ) / float( std::max( total, 1 ) );
	if ( std::fabs( cover - lastCover ) > 0.01f || std::fabs( s.skyMean - lastSky ) > 0.01f * std::max( lastSky, 1e-6f ) ) {
		lastCover = cover;
		lastSky = s.skyMean;
		fprintf( stderr, "atmo expo: scene %.5f cover %.3f sky %.5f -> %.5f%s\n", double( sceneMean ),
			double( counted ) / double( total ), double( s.skyMean ), double( a ),
			expoRed( "skyzero" ) ? ",RED=skyzero" : expoRed( "zenithw" ) ? ",RED=zenithw" : "" );
	}
	return a;
}

float wwAtmoAdaptedInView( Scene * scene, float sceneMean, const float * px, int qw, int qh )
{
	double cover = 0.0;
	for ( size_t i = 0; i < size_t( qw ) * size_t( qh ); i++ )
		cover += px[i * 4 + 3] > 0.0f ? double( px[i * 4 + 3] ) : 0.0;
	const int counted = int( std::lround( cover ) ), total = qw * qh;
	const AtState & s = as();
	if ( WwVkPresent::viewIsNative() )
		return wwAtmoAdapted( sceneMean, counted, total );
	// the red "hemi" (and no table, no camera) keeps EXPO1: the sky at its whole upper hemisphere's mean
	if ( expoRed( "hemi" ) || !scene || !scene->renderer || s.tier <= 0 || s.expo <= 0 || total <= 0 )
		return wwAtmoAdapted( sceneMean, counted, total );
	auto it = gpus().find( scene->renderer );
	const auto & gu = *scene->renderer->globalUniforms;
	if ( it == gpus().end() || it->tab[0].empty() || s.frame > it->tabFrame + 1 + skyReadEvery() || gu.projectionMatrix[3][3] == 1.0f )
		return wwAtmoAdapted( sceneMean, counted, total );
	const AtGpu & g = *it;
	// the frustum's corner rays (buildAp's): the measure's texel (x, y) looks along f0 + fx x/qw + fy y/qh
	const float P00 = gu.projectionMatrix[0][0], P11 = gu.projectionMatrix[1][1];
	const float P20 = gu.projectionMatrix[2][0], P21 = gu.projectionMatrix[2][1];
	auto ray = [&]( float x, float y, float o[3] ) {
		const float vr[3] = { ( x + P20 ) / P00, ( y + P21 ) / P11, -1.0f };
		for ( int c = 0; c < 3; c++ )
			o[c] = vr[0] * gu.viewMatrix[c][0] + vr[1] * gu.viewMatrix[c][1] + vr[2] * gu.viewMatrix[c][2];
	};
	float f0[3], fx[3], fy[3];
	ray( -1.0f, -1.0f, f0 );
	ray( 1.0f, -1.0f, fx );
	ray( -1.0f, 1.0f, fy );
	for ( int c = 0; c < 3; c++ ) {
		fx[c] -= f0[c];
		fy[c] -= f0[c];
	}
	std::vector<float> share( static_cast<size_t>( total ) );
	for ( size_t i = 0; i < share.size(); i++ )
		share[i] = 1.0f - std::clamp( px[i * 4 + 3], 0.0f, 1.0f );
	const float * tabs[2] = { g.tab[0].data(), g.tabK[1] > 0.0f && !g.tab[1].empty() ? g.tab[1].data() : nullptr };
	const float inView = skyMeanInView( share.data(), qw, qh, f0, fx, fy, tabs, g.tabK, g.tabLight, g.tabW, g.tabH, g.tabCamR );
	const float sky = inView >= 0.0f ? inView : 0.0f;
	const float a = adaptedWithSky( sceneMean, float( counted ) / float( total ), sky, expoRed( "skyzero" ) );
	static float lastCover = -1.0f, lastSky = -1.0f;
	const float cv = float( counted ) / float( total );
	if ( std::fabs( cv - lastCover ) > 0.01f || std::fabs( sky - lastSky ) > 0.01f * std::max( lastSky, 1e-6f ) ) {
		lastCover = cv;
		lastSky = sky;
		fprintf( stderr, "atmo expo: scene %.5f cover %.3f sky in view %.5f (hemisphere %.5f) -> %.5f%s\n", double( sceneMean ),
			double( cv ), double( sky ), double( s.skyMean ), double( a ), expoRed( "skyzero" ) ? ",RED=skyzero" : "" );
	}
	return a;
}

bool wwAtmoApActive()
{
	const AtState & s = as();
	if ( s.ap <= 0 || s.tier <= 0 )
		return false;
	if ( WwVkPresent::viewIsNative() )
		return atNative().apValid && atNative().keys.apKey != 0;
	for ( const AtGpu & g : gpus() )
		if ( g.ap.valid )
			return true;
	return false;
}

void wwAtmoApUniforms( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "atAp" ) < 0 )
		return;
	const AtState & s = as();
	auto it = gpus().find( r );
	const Volume * v = it != gpus().end() ? &it->ap : nullptr;
	bool on = v && v->valid && s.ap > 0 && s.tier > 0 && !scene->selecting;
	if ( on ) {
		// only the view the volume was built for (a reflection probe's face or a capture reads none)
		const auto & gu = *r->globalUniforms;
		for ( int c = 0; c < 3 && on; c++ )
			for ( int k = 0; k < 3 && on; k++ )
				on = v->view[c * 3 + k] == gu.viewMatrix[c][k];
		on = on && v->proj[0] == gu.projectionMatrix[0][0] && v->proj[1] == gu.projectionMatrix[1][1]
			&& v->proj[2] == gu.projectionMatrix[2][0] && v->proj[3] == gu.projectionMatrix[2][1];
	}
	// bound whether or not this draw reads it (a sampler left on unit 0 would sit beside BaseMap)
	WwCellUni::Units<std::remove_pointer_t<decltype( r->fn )>> u( r->fn, wwCellUniDsa() );	// lane CELLUNI3: no ask with DSA
	u.section();
	u.bind( WwCellUnit::AtmoAp, GL_TEXTURE_3D, on ? v->tex : 0 );
	u.done();
	prog->uni1i( "atApTex", WwCellUnit::AtmoAp );
	prog->uni4f( "atAp", FloatVector4( on ? 1.0f : 0.0f, kApMaxKm, on ? v->kmPerView : 0.0f, on ? float( v->n ) : 1.0f ) );
	if ( prog->uniLocation( "atSkyTransTex" ) >= 0 ) {
		// the sky's air (cell_volsky.frag): the physical sky already holds the air along its ray to space, so the
		// Volumetric Air over it keeps only its residual (atmo_apfog.glsl); the ray's transmittance from this LUT
		u.bind( WwCellUnit::AtmoTrans, GL_TEXTURE_2D, on ? it->trans.tex : 0 );
		u.done();
		prog->uni1i( "atSkyTransTex", WwCellUnit::AtmoTrans );
		prog->uni1f( "atSkyCamR", on ? v->camR : 0.0f );
		// lane HORIZONBAND1: the sky's horizon band (atmo_skyband.glsl); the red skyclamp = the clamp before it (live)
		// lane FIX1101A (atmo, the night horizon stripe): rule 2 (shipped) colours the band with what a black surface at
		// the far plane gets through the surfaces' own fog path; red apband = rule 1 (the aerial perspective's colour alone)
		/* MODULES1 item 18: rule 3 (shipped) ends the band's fog path where a ray under the horizon meets the ground,
		 * not at the far plane under it (a high camera saw black under the horizon); red WW_ATMO_AP_RED=bandfar = rule 2 */
		prog->uni1i( "atApSkyRule", apRed( "skyclamp" ) ? 0 : apRed( "apband" ) ? 1 : apRed( "bandfar" ) ? 2 : apRed( "bandfull" ) ? 3 : 4 );
		/* MODULES1 round 10: rule 4 (shipped) scales the band's cover by the air the far land under it has
		 * (1 - the far fog path's transmittance) and takes that path's own light: no fog, no band; red bandfull = rule 3 */
	}
	if ( !on )
		return;
	prog->uni4f( "atApProj", FloatVector4( v->proj[0], v->proj[1], v->proj[2], v->proj[3] ) );
	prog->uni1f( "atApDouble", apRed( "double" ) ? 1.0f : 0.0f );
}

QString wwAtmoSummary()
{
	const AtState & s = as();
	return s.tier <= 0 ? QStringLiteral( "off" ) : s.last;
}

WwAtmoNativeKeys wwAtmoNativeKeys()
{
	const AtNative & n = atNative();
	if ( !n.keys.valid || n.cacheGen != WwVkPresent::directCacheGen() )
		return WwAtmoNativeKeys();
	if ( !WwVkPresent::sharedTargetIs( n.keys.transKey, 0 ) || !WwVkPresent::sharedTargetIs( n.keys.msKey, 0 )
		|| !WwVkPresent::sharedTargetIs( n.keys.sunViewKey, 0 ) || !WwVkPresent::sharedTargetIs( n.keys.moonViewKey, 0 ) )
		return WwAtmoNativeKeys();
	WwAtmoNativeKeys out = n.keys;
	if ( !n.apValid || !out.apKey || !WwVkPresent::sharedTargetIs( out.apKey, 0 ) )
		out.apKey = 0;
	return out;
}

std::uintptr_t wwAtmoApNativeKey()
{
	const AtNative & n = atNative();
	if ( !n.apValid || n.cacheGen != WwVkPresent::directCacheGen() || !n.keys.apKey )
		return 0;
	return WwVkPresent::sharedTargetIs( n.keys.apKey, 0 ) ? n.keys.apKey : 0;
}

std::uintptr_t wwAtmoTransNativeKey()
{
	const AtNative & n = atNative();
	if ( !n.transReady || n.cacheGen != WwVkPresent::directCacheGen() || !n.keys.transKey )
		return 0;
	return WwVkPresent::sharedTargetIs( n.keys.transKey, 0 ) ? n.keys.transKey : 0;
}

bool wwAtmoDrawSkyNative( Scene * scene, const WwAtmoInputs & in, const void * globalUboBytes,
	const float viewMat[9], const float projMat[16], QString * line )
{
	AtState & s = as();
	if ( s.tier <= 0 || !scene || !WwVkPresent::viewIsNative() )
		return false;
	int frameW = 0, frameH = 0;
	if ( !WwVkPresent::viewSize( frameW, frameH ) || frameW < 1 || frameH < 1 )
		return false;
	const int msN = s.tier == 1 ? 16 : 32;
	const int vw = s.tier == 1 ? 64 : 96;
	const int vh = s.tier == 1 ? 36 : 54;
	const bool noOzone = red( "noozone" ), noMs = red( "noms" ), noGround = red( "noground" );
	hazeFromFog( in.fogFar, in.fogMax, in.fogMid, in.fogRange, red( "nohaze" ), s.haze );
	if ( !red( "nohaze" ) )
		clearDayHaze( s.haze, in.fogFar > 0.0f && in.fogMax > 0.0f );
	g_ozone = wwWeatherRecxOzone();
	const float hKm = std::clamp( in.camZ * kUnitKm, 0.002f, 80.0f );
	const float camR = kRb + hKm;
	float sunW[3] = { in.sunW[0], in.sunW[1], in.sunW[2] };
	float moonW[3] = { in.moonW[0], in.moonW[1], in.moonW[2] };
	norm( sunW );
	norm( moonW );
	// bungo1 NeutralTransmittance45 (spec 20 4.4, S1-2): clear-day ground T45 only so hazy weathers never over-brighten sunK
	float t45[3];
	if ( red( "hazek" ) ) {
		cpuTrans( 0.0f, 0.70710678f, s.haze, noOzone, t45, g_ozone );
	} else {
		const float ref[3] = { WwWeatherRecxMath::hazeFromVisibility( kClearDayVisM, kRay[1] + kMieE ), 1.2f, 0.0f };
		cpuTrans( 0.002f, 0.70710678f, ref, noOzone, t45, 1.0f );
	}
	float tl = std::max( 1e-4f, lum( t45 ) );
	const bool phys = wwPhysSkyOn();
	if ( phys )
		tl = 1.0f;
	const float sunK = kPi * in.sunLum / tl;
	const WwNightSky & ns = g_night;
	const bool nsOn = ns.mode == 0 && in.moonUp && ns.lightK > 0.0f;
	const float moonKey = !in.moonUp ? 0.0f
		: kPi * ( nsOn ? ( in.moonLum / tl ) * ( 1.0f - ns.share ) + ns.lightK * ns.share : in.moonLum / tl );
	const float moonK = moonKey * ( ns.mode == 0 ? ns.gain : 1.0f );
	wwAtmoNightSkyGot( in.capture ? WwNsProbes : WwNsDrawn, moonK / kPi, moonK / kPi );

	AtNative & N = atNative();
	const std::uint64_t cacheGen = WwVkPresent::directCacheGen();
	if ( N.cacheGen != cacheGen ) {
		N.cacheGen = cacheGen;
		N.transReady = N.sunReady = N.moonReady = N.apValid = N.apUploaded = N.meanValid = false;
		N.keys = WwAtmoNativeKeys();
	}
	const std::uintptr_t kTrans = reinterpret_cast<std::uintptr_t>( &N.transTag );
	const std::uintptr_t kMs = reinterpret_cast<std::uintptr_t>( &N.msTag );
	const std::uintptr_t kSun = reinterpret_cast<std::uintptr_t>( &N.sunTag );
	const std::uintptr_t kMoon = reinterpret_cast<std::uintptr_t>( &N.moonTag );
	const std::uintptr_t kAp = reinterpret_cast<std::uintptr_t>( &N.apTag );
	constexpr unsigned kRgba16f = 0x881Au;
	std::string vkWhy;

	// 1. Transmittance + Multi-scatter LUTs (rebuilt only on medium change or device teardown)
	const float tKey[7] = { s.haze[0], s.haze[1], s.haze[2], noOzone ? 0.0f : g_ozone, float( msN ),
		hazeOpticsStamp(), red( "msold" ) ? 1.0f : 0.0f };
	SkyTables & T = drawnTables();
	if ( !N.transReady || !WwVkPresent::sharedTargetIs( kTrans, 0 ) || !WwVkPresent::sharedTargetIs( kMs, 0 )
		|| !std::equal( tKey, tKey + 7, N.transKey ) ) {
		skyTablesBuild( s.haze, noOzone ? 0.0f : g_ozone, msN, T );
		std::vector<std::uint16_t> f16( std::size_t( kTransW ) * std::size_t( kTransH ) * 4u );
		for ( int i = 0; i < kTransW * kTransH; i++ ) {
			f16[std::size_t( i ) * 4 + 0] = f32ToF16( T.trans[std::size_t( i ) * 3 + 0] );
			f16[std::size_t( i ) * 4 + 1] = f32ToF16( T.trans[std::size_t( i ) * 3 + 1] );
			f16[std::size_t( i ) * 4 + 2] = f32ToF16( T.trans[std::size_t( i ) * 3 + 2] );
			f16[std::size_t( i ) * 4 + 3] = f32ToF16( 1.0f );
		}
		bool okT = WwVkPresent::sharedTargetNative( kTrans, 0, kTransW, kTransH, 1, kRgba16f, vkWhy )
			&& WwVkPresent::sharedUploadNative( kTrans, f16.data(), f16.size() * 2u, 0, -1, false, vkWhy );
		std::vector<std::uint16_t> m16( std::size_t( msN ) * std::size_t( msN ) * 4u );
		for ( int i = 0; i < msN * msN; i++ ) {
			m16[std::size_t( i ) * 4 + 0] = f32ToF16( T.ms[std::size_t( i ) * 3 + 0] );
			m16[std::size_t( i ) * 4 + 1] = f32ToF16( T.ms[std::size_t( i ) * 3 + 1] );
			m16[std::size_t( i ) * 4 + 2] = f32ToF16( T.ms[std::size_t( i ) * 3 + 2] );
			m16[std::size_t( i ) * 4 + 3] = f32ToF16( 1.0f );
		}
		okT = okT && WwVkPresent::sharedTargetNative( kMs, 0, msN, msN, 1, kRgba16f, vkWhy )
			&& WwVkPresent::sharedUploadNative( kMs, m16.data(), m16.size() * 2u, 0, -1, false, vkWhy );
		if ( !okT )
			return false;
		std::copy( tKey, tKey + 7, N.transKey );
		N.msN = msN;
		N.transReady = true;
		N.sunReady = N.moonReady = false;
	}

	// 2. Sun & Moon sky-view LUTs (quantize camR to 10 m so tiny Z wobble never rebuilds LUTs every frame)
	float lutFloor[3] = {};
	nightFloorRgb( lutFloor );
	for ( int c = 0; c < 3; c++ )
		lutFloor[c] *= g_night.floorGain;
	const bool bakeLutFloor = ( lutFloor[1] >= 1e-6f ) && ( sunW[2] < 0.04f );
	const float camRq = std::round( camR * 100.0f ) * 0.01f;
	const float sKey[8] = { sunW[2], camRq, s.haze[0], s.haze[1], s.haze[2], float( vw ), float( vh ),
		tKey[5] + ( bakeLutFloor ? lutFloor[1] * 1e4f : 0.0f ) };
	if ( !N.sunReady || !WwVkPresent::sharedTargetIs( kSun, 0 ) || !std::equal( sKey, sKey + 8, N.sunKey ) ) {
		buildSkyViewCpu( T, s.haze, noOzone ? 0.0f : g_ozone, camRq, sunW, vw, vh, N.tab[0], N.sunF16,
			bakeLutFloor ? lutFloor : nullptr );
		if ( !WwVkPresent::sharedTargetNative( kSun, 0, vw, vh, 1, kRgba16f, vkWhy )
			|| !WwVkPresent::sharedUploadNative( kSun, N.sunF16.data(), N.sunF16.size() * 2u, 0, -1, false, vkWhy ) )
			return false;
		std::copy( sKey, sKey + 8, N.sunKey );
		N.vw = vw;
		N.vh = vh;
		N.sunReady = true;
		N.sunGen++;
		N.meanValid = false;
	}
	const float mKey[8] = { moonW[2], camRq, s.haze[0], s.haze[1], s.haze[2], float( vw ), float( vh ), moonK > 0.0f ? 1.0f : 0.0f };
	if ( !N.moonReady || !WwVkPresent::sharedTargetIs( kMoon, 0 ) || !std::equal( mKey, mKey + 8, N.moonKey ) ) {
		if ( moonK > 0.0f ) {
			buildSkyViewCpu( T, s.haze, noOzone ? 0.0f : g_ozone, camRq, moonW, vw, vh, N.tab[1], N.moonF16 );
		} else {
			N.tab[1].assign( std::size_t( vw ) * std::size_t( vh ) * 4u, 0.0f );
			N.moonF16.assign( std::size_t( vw ) * std::size_t( vh ) * 4u, 0u );
		}
		if ( !WwVkPresent::sharedTargetNative( kMoon, 0, vw, vh, 1, kRgba16f, vkWhy )
			|| !WwVkPresent::sharedUploadNative( kMoon, N.moonF16.data(), N.moonF16.size() * 2u, 0, -1, false, vkWhy ) )
			return false;
		std::copy( mKey, mKey + 8, N.moonKey );
		N.moonReady = true;
		N.moonGen++;
		N.meanValid = false;
	}
	if ( !in.capture && !N.tab[0].empty() ) {
		const bool zenithw = expoRed( "zenithw" );
		if ( !N.meanValid || N.meanSunGen != N.sunGen || N.meanMoonGen != N.moonGen
			|| N.meanSunK != sunK || N.meanMoonK != moonK || N.meanCamRq != camRq || N.meanZenith != zenithw ) {
			float mean = sunK * skyViewMeanLum( N.tab[0].data(), vw, vh, camRq, zenithw );
			if ( moonK > 0.0f && !N.tab[1].empty() )
				mean += moonK * skyViewMeanLum( N.tab[1].data(), vw, vh, camRq, zenithw );
			N.meanVal = mean;
			N.meanSunGen = N.sunGen;
			N.meanMoonGen = N.moonGen;
			N.meanSunK = sunK;
			N.meanMoonK = moonK;
			N.meanCamRq = camRq;
			N.meanZenith = zenithw;
			N.meanValid = true;
		}
		s.skyMean = N.meanVal;
		wwPhysNoteSkyLum( s.skyMean );
		s.skyFrame = s.frame;
		N.tabCamR = camR;
		N.tabK[0] = sunK;
		N.tabK[1] = moonK;
		std::copy( sunW, sunW + 3, N.tabLight[0] );
		std::copy( moonW, moonW + 3, N.tabLight[1] );
		N.tabFrame = s.frame;
	}

	// 2b. Optional Aerial Perspective 3D LUT (16x16x16 RGBA16F) — dirty-gated + persistent buffer, zero per-frame thread spawns
	if ( !in.capture && s.ap > 0 && viewMat && projMat && projMat[15] != 1.0f ) {
		const int apW = 16, apN = 16;
		const float P00 = projMat[0], P11 = projMat[5], P20 = projMat[8], P21 = projMat[9];
		if ( std::fabs( P00 ) > 1e-6f && std::fabs( P11 ) > 1e-6f ) {
			const float oz = noOzone ? 0.0f : g_ozone;
			const float gPhase = hazeOptics().g;
			// Wave 278P: Exclude TAA subpixel jitter (P20/P21) from AP cache key and check persistent N.apUploaded
			// (N.apValid is cleared every frame by wwAtmoApFrame(), which previously busted the AP cache every frame!).
			/* Wave 317n: the air in front of a closed deck is lit by the deck's diffuse light, not the clear sun (cloud_march's
			 * cvDeckAp, the same factor): the radstorm's 2.5 km haze under a tau-27 deck drew the sky and far land white.
			 * Red WW_ATMO_AP_RED=nodeck */
			float apU[3] = { 1.0f, 1.0f, 1.0f };
			wwCloudDeckApUnder( apU );
			// bungo1 ParityFarFogCS.hlsl:345-350: overcast AP desaturation & damping under heavy cloud cover
			float deckInfo[4] = {};
			const float deckCover = wwCloudDeckThrough( std::max( sunW[2], 0.0f ), deckInfo ) ? deckInfo[0] : 0.0f;
			const float ovT = std::clamp( ( deckCover - 0.35f ) / ( 0.92f - 0.35f ), 0.0f, 1.0f );
			const float overcast = apRed( "nodeck" ) ? 0.0f : ( ovT * ovT * ( 3.0f - 2.0f * ovT ) );
			const float apCur[27] = {
				viewMat[0], viewMat[1], viewMat[2], viewMat[3], viewMat[4], viewMat[5], viewMat[6], viewMat[7], viewMat[8],
				P00, P11, 0.0f, 0.0f, sunW[0], sunW[1], sunW[2], camRq, s.haze[0], s.haze[1], s.haze[2], oz, sunK, gPhase,
				apU[0], apU[1], apU[2], overcast
			};
			const bool apHit = N.apUploaded && WwVkPresent::sharedTargetIs( kAp, 0 ) && std::equal( apCur, apCur + 27, N.apKey );
			bool apOk = apHit;
			if ( !apHit ) {
				auto ray = [&]( float x, float y, float o[3] ) {
					const float vr[3] = { ( x + P20 ) / P00, ( y + P21 ) / P11, -1.0f };
					for ( int c = 0; c < 3; c++ )
						o[c] = vr[0] * viewMat[c * 3 + 0] + vr[1] * viewMat[c * 3 + 1] + vr[2] * viewMat[c * 3 + 2];
				};
				float f0[3], fx[3], fy[3];
				ray( -1.0f, -1.0f, f0 );
				ray( 1.0f, -1.0f, fx );
				ray( -1.0f, 1.0f, fy );
				for ( int c = 0; c < 3; c++ ) {
					fx[c] -= f0[c];
					fy[c] -= f0[c];
				}
				const std::size_t apElems = std::size_t( apW ) * std::size_t( apW ) * std::size_t( apN ) * 4u;
				if ( N.apData.size() != apElems )
					N.apData.resize( apElems, 0u );
				for ( int sl = 0; sl < apN; sl++ ) {
					const float uSl = ( float( sl ) + 0.5f ) / float( apN );
					const float dEnd = kApMaxKm * uSl * uSl;
					for ( int j = 0; j < apW; j++ ) {
						const float fyv = ( float( j ) + 0.5f ) / float( apW );
						for ( int i = 0; i < apW; i++ ) {
							const float fxv = ( float( i ) + 0.5f ) / float( apW );
							float dir[3] = { f0[0] + fx[0] * fxv + fy[0] * fyv, f0[1] + fx[1] * fxv + fy[1] * fyv, f0[2] + fx[2] * fxv + fy[2] * fyv };
							norm( dir );
							const float cvs = dir[0] * sunW[0] + dir[1] * sunW[1] + dir[2] * sunW[2];
							const float pr = 3.0f / ( 16.0f * kPi ) * ( 1.0f + cvs * cvs );
							const float pm = miePhase( gPhase, cvs );
							double thr[3] = { 1, 1, 1 }, L[3] = { 0, 0, 0 };
							// 16 quadratic-packed steps eliminate 3.75 km step aliasing in 2.5 km Radstorm haze
							constexpr int kSteps = 16;
							float t0 = 0.0f;
							for ( int st = 0; st < kSteps; st++ ) {
								const float a1 = float( st + 1 ) / float( kSteps );
								const float t1 = dEnd * a1 * a1;
								const float dt = t1 - t0;
								const float t = t0 + 0.5f * dt;
								t0 = t1;
								const float p[3] = { dir[0] * t, dir[1] * t, camRq + dir[2] * t };
								const float rp = std::sqrt( p[0] * p[0] + p[1] * p[1] + p[2] * p[2] );
								const float mus = ( p[0] * sunW[0] + p[1] * sunW[1] + p[2] * sunW[2] ) / rp;
								float rs[3], ms[3], e[3], Ts[3], M[3];
								skyMedium( rp - kRb, s.haze, oz, rs, ms, e );
								skyTrans( T, rp, mus, Ts );
								skyMs( T, rp, mus, M );
								for ( int c = 0; c < 3; c++ ) {
									const double S = double( Ts[c] ) * ( rs[c] * pr + ms[c] * pm ) + double( M[c] ) * ( rs[c] + ms[c] );
									const double Tst = std::exp( -double( e[c] ) * dt );
									L[c] += thr[c] * S * ( 1.0 - Tst ) / std::max( double( e[c] ), 1e-9 );
									thr[c] *= Tst;
								}
							}
							const float Tavg = float( ( thr[0] + thr[1] + thr[2] ) / 3.0 );
							float sR = float( L[0] ) * sunK * apU[0];
							float sG = float( L[1] ) * sunK * apU[1];
							float sB = float( L[2] ) * sunK * apU[2];
							if ( overcast > 0.0f ) {
								const float airLum = 0.2126f * sR + 0.7152f * sG + 0.0722f * sB;
								const float desat = overcast * 0.65f;
								const float dim = 1.0f - 0.60f * overcast;
								sR = ( sR + ( airLum - sR ) * desat ) * dim;
								sG = ( sG + ( airLum - sG ) * desat ) * dim;
								sB = ( sB + ( airLum - sB ) * desat ) * dim;
							}
							const std::size_t at = ( ( std::size_t( sl ) * std::size_t( apW ) + std::size_t( j ) ) * std::size_t( apW ) + std::size_t( i ) ) * 4u;
							N.apData[at + 0] = f32ToF16( sR );
							N.apData[at + 1] = f32ToF16( sG );
							N.apData[at + 2] = f32ToF16( sB );
							N.apData[at + 3] = f32ToF16( std::clamp( Tavg, 0.0f, 1.0f ) );
						}
					}
				}
				apOk = WwVkPresent::sharedTargetNative( kAp, 1, apW, apW, apN, kRgba16f, vkWhy )
					&& WwVkPresent::sharedUploadNative( kAp, N.apData.data(), N.apData.size() * 2u, 0, -1, false, vkWhy );
				if ( apOk ) {
					std::copy( apCur, apCur + 27, N.apKey );
					N.apUploaded = true;
				}
			}
			N.apValid = apOk;
			if ( apOk ) {
				N.keys.apKey = kAp;
				N.keys.apW = apW;
				N.keys.apH = apW;
				N.keys.apN = apN;
				N.keys.apMaxKm = kApMaxKm;
				const float sc = scene->view.scale != 0.0f ? scene->view.scale : 1.0f;
				N.keys.apKmPerView = kUnitKm / sc;
				N.keys.apCamR = camR;
				N.keys.apProj[0] = P00;
				N.keys.apProj[1] = P11;
				N.keys.apProj[2] = P20;
				N.keys.apProj[3] = P21;
				N.keys.apDouble = apRed( "double" ) ? 1.0f : 0.0f;
				N.keys.apSkyRule = apRed( "skyclamp" ) ? 0 : apRed( "apband" ) ? 1 : apRed( "bandfar" ) ? 2 : apRed( "bandfull" ) ? 3 : 4;
			}
		} else {
			N.apValid = false;
		}
	} else {
		N.apValid = false;
	}

	float discAir[2] = { 1.0f, 1.0f };
	{
		float med[4], layer[4], ground[2];
		if ( !in.capture && !wwAtmoDiscRed( "airband" ) && wwVolAirMediumNow( med, layer, ground ) ) {
			const float * lights[2] = { sunW, moonW };
			for ( int b = 0; b < 2; b++ ) {
				float tr[3];
				cpuTrans( hKm, lights[b][2], s.haze, noOzone, tr, g_ozone );
				const float tSky = ( tr[0] + tr[1] + tr[2] ) / 3.0f;
				discAir[b] = wwmoon::discAirGain( in.camFogZ, lights[b][2], tSky, med, layer, ground );
			}
		}
		s.discAirLast[0] = discAir[0];
		s.discAirLast[1] = discAir[1];
	}

	// 3. Draw sky into native toneFrame via WwVkPresent::skyRun
	bool ok = true;
	if ( !in.capture && globalUboBytes ) {
		WwVkPresent::SkyRun sr;
		sr.w = frameW;
		sr.h = frameH;
		sr.vp[0] = 0;
		sr.vp[1] = 0;
		sr.vp[2] = frameW;
		sr.vp[3] = frameH;
		sr.color = 0;
		sr.lutKey[0] = kTrans;
		sr.lutKey[1] = kMs;
		sr.lutKey[2] = kSun;
		sr.lutKey[3] = kMoon;
		sr.lutW[0] = kTransW;
		sr.lutH[0] = kTransH;
		sr.lutW[1] = msN;
		sr.lutH[1] = msN;
		sr.lutW[2] = vw;
		sr.lutH[2] = vh;
		sr.lutW[3] = vw;
		sr.lutH[3] = vh;
		std::memcpy( sr.global, globalUboBytes, sizeof( sr.global ) );

		const HazeOptics & ho = hazeOptics();
		const float * ray = rayK();
		const float * ozK = ozoneK();
		const float oz[3] = { noOzone ? 0.0f : ozK[0] * g_ozone, noOzone ? 0.0f : ozK[1] * g_ozone, noOzone ? 0.0f : ozK[2] * g_ozone };
		float fl[3] = {};
		if ( !( bakeLutFloor && sunW[2] <= -0.06f ) ) {
			nightFloorRgb( fl );
			for ( int c = 0; c < 3; c++ )
				fl[c] *= g_night.floorGain;
		}
		const float viewSz[2] = { float( vw ), float( vh ) };
		const float msSz[2] = { float( msN ), float( msN ) };
		const float rect[4] = { 0.0f, 0.0f, 1.0f / float( frameW ), 1.0f / float( frameH ) };
		const float zero = 0.0f, one = 1.0f;
		const float msOn = msOnOf( noMs ), gnd = noGround ? 0.0f : 1.0f;
		const float limb = ( s.tier >= 3 || in.discs ) ? 1.0f : 0.0f;
		const float discCap = in.disc ? ( phys ? wwphys::kDiscCap : kDiscCap ) : 0.0f;
		const float sunSz = wwAtmoBodyScale( false );
		const float discHue = in.discs ? 1.0f : 0.0f;
		const float msOld = red( "msold" ) ? 1.0f : 0.0f;
		const bool tintOn = tintNow( s ) > 0 && in.tintOk;
		s.tintDrawn = tintOn;
		const float tintOnF = tintOn ? 1.0f : 0.0f;
		const bool recOn = in.tintOk && in.recNight[1] > 0.0f;
		const float recN[2] = { recOn ? in.recNight[0] : 0.0f, recOn ? in.recNight[1] : 0.0f };
		const bool up = sunW[2] > 0.0f;
		const float key = up ? sunK : moonK;
		const float ins[3] = { sunK * ho.inscatter[0], sunK * ho.inscatter[1], sunK * ho.inscatter[2] };
		const float dirIns[3] = { key * ho.dir[0], key * ho.dir[1], key * ho.dir[2] };
		const float * dirL = up ? sunW : moonW;
		const float mieS = kMieS, mieE = kMieE;

		packSkyField( sr.loose, "atHaze", s.haze, 3 );
		packSkyField( sr.loose, "atRay", ray, 3 );
		packSkyField( sr.loose, "atMieS", &mieS, 1 );
		packSkyField( sr.loose, "atHazeSpec", ho.spec, 3 );
		packSkyField( sr.loose, "atHazeAlbedo", ho.albedo, 3 );
		packSkyField( sr.loose, "atMieE", &mieE, 1 );
		packSkyField( sr.loose, "atOzone", oz, 3 );
		packSkyField( sr.loose, "atMsOld", &msOld, 1 );
		packSkyField( sr.loose, "atG", &ho.g, 1 );
		packSkyField( sr.loose, "sceneExposure", &in.exposure, 1 );
		packSkyField( sr.loose, "viewTransform", &in.viewTransform, 1 );
		packSkyField( sr.loose, "atCamR", &camR, 1 );
		packSkyField( sr.loose, "atViewSize", viewSz, 2 );
		for ( int i = 0; i < kTintN; i++ )
			std::memcpy( sr.loose + 112 + i * 16, in.tint[i], 12 );
		packSkyField( sr.loose, "atRect", rect, 4 );
		packSkyField( sr.loose, "atPerPixel", &zero, 1 );
		packSkyField( sr.loose, "atSunK", &sunK, 1 );
		packSkyField( sr.loose, "atMsSize", msSz, 2 );
		packSkyField( sr.loose, "atMsOn", &msOn, 1 );
		packSkyField( sr.loose, "atGround", &gnd, 1 );
		packSkyField( sr.loose, "atSunW", sunW, 3 );
		packSkyField( sr.loose, "atMoonK", &moonK, 1 );
		packSkyField( sr.loose, "atMoonW", moonW, 3 );
		packSkyField( sr.loose, "atFloor", fl, 3 );
		packSkyField( sr.loose, "atRecNight", recN, 2 );
		packSkyField( sr.loose, "atTintOn", &tintOnF, 1 );
		packSkyField( sr.loose, "atInscatter", ins, 3 );
		packSkyField( sr.loose, "atDirIns", dirIns, 3 );
		packSkyField( sr.loose, "atDirL", dirL, 3 );
		packSkyField( sr.loose, "atDirExp", &ho.dirExp, 1 );
		packSkyField( sr.loose, "atSunSize", &sunSz, 1 );
		packSkyField( sr.loose, "atLimb", &limb, 1 );
		packSkyField( sr.loose, "atDiscAir", &discAir[0], 1 );
		packSkyField( sr.loose, "atDiscHue", &discHue, 1 );
		packSkyField( sr.loose, "atDiscCap", &discCap, 1 );
		// bungo1 BSSkyShaderSky.hlsl:157-199 fog-white sky blend (packed into offsets 564..575 of kSkyLooseBytes=576)
		static_assert( WwVkPresent::kSkyLooseBytes >= 576, "atmo_sky_ps LooseUniforms fog-white tail" );
		const float fwShare = fogShareOf( in.fogFar, in.fogMax );
		const float fwK = 1.0f;
		const float fwTau = fogWhiteZenithDepthOf( fwShare, s.haze );
		std::memcpy( sr.loose + 564, &fwShare, 4u );
		std::memcpy( sr.loose + 568, &fwK, 4u );
		std::memcpy( sr.loose + 572, &fwTau, 4u );
		(void)one;
		ok = WwVkPresent::skyRun( sr, vkWhy );
		skyVkSay( true, nullptr );
	}

	N.keys.valid = ok;
	N.keys.transKey = kTrans;
	N.keys.msKey = kMs;
	N.keys.sunViewKey = kSun;
	N.keys.moonViewKey = kMoon;
	N.keys.viewW = vw;
	N.keys.viewH = vh;

	if ( !in.capture ) {
		WwAtmoFrame & f = g_frame;
		f.valid = ok;
		std::copy( sunW, sunW + 3, f.sunW );
		std::copy( moonW, moonW + 3, f.moonW );
		f.sunK = sunK;
		f.moonK = moonK;
		f.moonKey = moonKey;
		f.camR = camR;
		std::copy( s.haze, s.haze + 3, f.haze );
		f.trans = 0;
		f.sunView = 0;
		f.moonView = 0;
		f.viewW = vw;
		f.viewH = vh;
		f.frame = s.frame;
		f.moonDiscAir = discAir[1];
		f.tintOn = s.tintDrawn && ok;
		const bool recOn = ok && in.tintOk && in.recNight[1] > 0.0f;
		f.recNight[0] = recOn ? in.recNight[0] : 0.0f;
		f.recNight[1] = recOn ? in.recNight[1] : 0.0f;
		if ( f.tintOn || recOn )
			std::copy( &in.tint[0][0], &in.tint[0][0] + kTintN * 3, &f.tint[0][0] );
	}
	s.last = ok ? QStringLiteral( "physical(native-vk,view=%1x%2,ms=%3)" ).arg( vw ).arg( vh ).arg( msN )
		: QStringLiteral( "physical:refused(%1)" ).arg( QString::fromStdString( vkWhy ) );
	if ( line )
		*line = s.last;
	return ok;
}
