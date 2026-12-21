/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "features/air/cellvolair.h"
#include "features/air/cellvolairkeys.h"
#include "features/air/cellvolairshare.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "wwsyncwait.h"	// lane EMPTY240 R4-2: the env strata's read-back by name
#include "features/weather/wxoverride.h"	// lane MODULES1 item 12: live air overrides
#include "gl/cellunits.h"

#include "features/air/airbouncelamp.h"	// lane AIRBOUNCE1: the lamps' floor-bounce law
#include "features/air/airmslamp.h"	// lane AIRMS1: the lamps' multiple-scattering law
#include "features/air/airlampatlas.h"	// lane MODULES1 route (a): the lamps' shadows in the air
#include "features/lights/cellclustergl.h"	// lane AIRPERF1 A6: the surfaces' light lists' echo (what the air walks)
#include "features/air/airfarspread.h"	// lane AIRPERF1 A4: the far grid's refresh over its frames
#include "features/air/airrecxfit.h"	// lane AIRPERF1 A8: the air under the entry's physicalWeather switch
#include "features/weather/recxphysical.h"	// lane AIRPERF1 A8: the switch
#include "features/weather/weatherrecx.h"	// lane AIRPERF1 A8: the file's visibility, the sky's own number
#include "features/gi/rtddgicell.h"	// lane MODULES1 route (b): the lamps' shadows traced on the volume's BVH
#include "features/sky/atmomath.h"	// lane CLOUD6e: kUnitKm, the cloud map's units
#include "features/sky/atmosphere.h"	// SHAFTS1b: the aerial perspective's haze, for the no-double-count fit
#include "features/air/cellairzone.h"	// lane AIRZONE1: the hand-placed volumes' fog and particle blocks
#include "features/clouds/cloudmap.h"	// lane CLOUD6e: the rain fog follows the Low band's coverage
#include "features/clouds/cloudshadow.h"	// Wave 317p: the clouds' shadow in the native air
#include "features/weather/rainfogmath.h"	// lane CLOUD6e: the rain fog's law
#include "features/weather/weatherrecxwire.h"	// lane WEATHERRECX4: the wired weather keys
#include "gl/cellgrass.h"	// lane FOGWIND1: the game's wind angle, shared with the grass
#include "cellworldanim.h"	// MODULES1: the cell world clock (live in test windows too)
#include "features/exposure/cellhdr.h"
#include "gl/celllights.h"
#include "gl/celluniform.h"	// lane CELLUNI3: the units bound without a unit ask
#include "gl/celllooks.h"	// lane GAPLOOK1
#include "features/shared/cellpasstime.h"
#include "features/post/cellpost.h"
#include "features/reflections/cellssr.h"
#include "gl/fogterrain.h"	// lane FOGTERRAIN1: the ground layer on the low-pass terrain
#include "gl/glscene.h"
#include "gl/glshape.h"	// lane CLOUDLOOK1: the shapes' spheres (vaShapesTop)
#include "gl/lookdevstage.h"
#include "gl/renderer.h"
#include "features/shadows/shadowset.h"	// lane FARGRID1: the terrain map
#include "features/shadows/sunshadow.h"
#include "features/weather/esmweather.h"
#include "harnesswindow.h"
#include "recx.h"
#include "features/air/fognoise.h"	// MODULES1 part 19: the lumps' texture file
#include "features/water/endlesssea.h"	// FARWATER1 round 2: the sky band over the endless sea
#include "features/vkframe/vkpresent.h"	// lane VKAIR1: the sky's air on the present device
#include "features/vkframe/vkfog.h"	// lane VKFAR2: the integrate on the present device
#include "features/vkframe/vkairinject.h"	// lane VKAIR5: the air inject's stage 0 on the present device
#include "features/vkframe/vkairtemporal.h"	// lane VKAIR14: the air inject's stage 1 (the temporal reader) on the present device
#include "features/vkframe/vkairlamp.h"	// lane VKAIR16: the air's stage 4 (the lamp volume's walk) on the present device

const void * wwGlobalUboBytes( const NifSkopeOpenGLContext * ctx );	// glcontext.cpp: b0's bytes (lane VKAIR1)

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

quint64 wwGlPaintCount();	// glview.cpp (lane PERFFIX3: the entry note's paint)

/* ---- lane VOLAIR1: the air (cellvolair.h, res/shaders/features/air/cell_volair.frag) ---- */
namespace
{

constexpr int kVolTexUnit = WwCellUnit::AirVol;	// the integrated volume the surfaces read (sampler3D); the table: cellunits.h
constexpr int kInjectUnit = WwCellUnit::AirInject;		// stage 2 reads stage 1
constexpr int kClusterUnit = WwCellUnit::AirCluster;	// the optimisation (coordinator 10-14): the clusters' light lists (isamplerBuffer),
constexpr int kGbufUnit = WwCellUnit::AirGbuf;		// lane AO1's g-buffer (stage 0 reads its depth)
constexpr int kTileUnit = WwCellUnit::AirTile;		// and stage 0's per-column ray distances (stage 1 reads them); off below AirTile + 1 units
constexpr int kClusterCols = 8;		// a light cluster: 8 x 8 froxel columns x 8 slices
constexpr int kClusterSlices = 8;
constexpr int kColumnPx = 12;		// a froxel column: 12 x 12 pixels (the default grid; lane PERFFIX3: vaGridOf)
constexpr int kSlices = 64;

/* lane PERFFIX3: the near grid's quality preset (WW_CELL_AIR_GRID / QSettings WW/VolAirGrid, live): 0 the grid as before
 * (12 px columns, 64 slices = Low), 1 Low, 2 Medium 8 px x 64, 3 High 8 px x 128, 4 Ultra 8 px x 128 (Ultra's plan adds
 * the temporal reuse, WW_CELL_VOLAIR_TEMPORAL, on by default since PERFHUNT2's 11-03 show). At 1080p: 160x90x64, 240x135x64, 240x135x128
 * (the F4FS plan's Low/Med/High; perfres1101/B/fog.md section 4). */
struct VaGrid
{
	int px, slices;
};
constexpr VaGrid vaGridOf( int preset )
{
	return preset == 2 ? VaGrid { 8, 64 } : preset >= 3 ? VaGrid { 8, 128 } : VaGrid { kColumnPx, kSlices };
}
constexpr float kNearMin = 16.0f;	// game units

// the reds (gates only): 1 off (computed, not applied), 2 gioff, 4 flat, 8 noshadow, 16 nolights, 32 wrongmed,
// 64 blendnear, 128 farfit, 256 physcol, 512 nosunt, 1024 froxonly, 2048 oldsun (celllights.cpp reads it: the air off the exterior sun and sky),
// 4096 dropcluster (every cluster list drops its nearest light), 8192 nearskip (the depth skip behind the column's NEAREST
// surface, undilated), 1048576 zcolour (the depth skip's columns from the obscurance pass's colour, as before 10-16),
// 2097152 nofarclamp (the surfaces' lookup not clamped to their column's farthest opaque distance, as before 10-16)
struct VaState
{
	bool loaded = false;
	quint64 liveGen = 0;	// lane TESTDRIVER1: the switch generation last read
	bool on = false, pinned = false;
	int farTier = 0;	// lane FARGRID1: the Far Air row, 0 Off .. 4 Ultra (the pin WW_CELL_AIR_FAR wins)
	bool farPinned = false;
	bool farOffRed = false;	// SHAFTS1b red WW_CELL_AIR_RED=faroff: the far air ships Off again (today's rule)
	bool apStackRed = false;	// SHAFTS1b red WW_CELL_AIR_RED=apstack: the air keeps the sky's haze share (today's rule)
	const char * farSrc = "default";
	int red = 0;
	bool shellStep = false;	// SKY2 red WW_CELL_AIR_RED=shellstep: the old law (no air volume, the GI shell's edge one voxel wide)
	bool noAirVol = false;	// SKY2 red WW_CELL_AIR_RED=noairvol: no air volume, the shell read over the probes' reach (the stopgap)
	bool sphereTop = false;	// lane CLOUDLOOK1 red WW_CELL_AIR_RED=spheretop: the air's top at the scene sphere's (the veil)
	/* lane FIX1101A (atmo, LATE ITEM 14/18 fog-sun fault): red WW_CELL_AIR_RED=suncolumn = the sun through the WHOLE fitted
	 * column to the scene's top (FOGSUN1 as it was): Foggy noon at c3 Ts 0.026, no shafts, the ground's sun erased. Off
	 * (shipped): only the derived ground layer dims the sun (the band IS the records' fog, whose sun the record's colour is) */
	bool sunColumn = false;
	// lane FIX1101A (bungo 11-01, fog not shadowed): red WW_CELL_AIR_RED=envhue = the env share (sky, GI, ambient) painted
	// with the fog-sun glare hue too, as before (cell_airmed.glsl airEnvColourEnv); shipped: the glare hue on the sun's share only
	bool envHue = false;
	// lane FARCITYWASH1 (bungo 11-02, far city washed out): red WW_CELL_AIR_RED=veilphys = the sky-lit share of the air at
	// its physical level, as before; shipped: brought down to the records' fog colour where brighter (cell_volair.frag airVeilK)
	bool veilPhys = false;
	// lane NIGHTHAZE1: red WW_CELL_AIR_RED=greyalbedo = the grey air (albedo 1 in every colour); shipped: the sky haze's
	// albedo per colour (atmomath.h hazeAirAlbedo, cell_volair.frag airAlbedoD), so near fog and far haze match
	bool greyAlbedo = false;
	// Wave 317r red WW_CELL_AIR_RED=rawfogk: the native packs send the records' raw fog K (fogUnit 1), as before
	bool rawFogK = false;
	QString albedoNote = QStringLiteral( "grey" );
	/* lane FOGLEAK1 (fog lit where no light reaches; only under the loader's WW_CELL_FOGLEAK, cell_volair.frag
	 * WW_AIR_LEAK): reds WW_CELL_AIR_RED= 1 dalcenv (the env share the flat weather ambient), 2 nosungate (the sun past
	 * the cascades unshadowed), 4 lightleak (unshadowed lights / the pixel ReSTIR ratio in the air), 8 nofartailshadow
	 * (the far grid's tail without the sun's shadow), 16 nointsungate (lane INTGI1: an unlit interior's directional in
	 * the air without the volume's gate, as before), 32 envscale (lane FOGENV1: the env at the read's own E / pi scale,
	 * not the flat ambient x the read over the volume's open field), 64 sun8 (FOGLEAK1-COST: the sun's sky visibility
	 * from all 8 probes of the walk, not the heaviest one's tile), 256 sunheavy (MODULES1 AUDIT 3: the heaviest probe's
	 * tile everywhere, not the sun's shadow map inside the cascades and all 8 probes in their fade band) */
	int leakRed = 0;
	// lane DARKAIR1 red WW_CELL_AIR_RED=openenv: outdoors the air's ambient share unoccluded (the flat weather ambient),
	// as before; shipped: x the sky the ray-traced volume sees up from the froxel (cell_volair.frag airSkyView)
	bool openEnv = false;
	// lane PERFFIX3 reds (WW_CELL_AIR_RED=ask / sunpcf / f32): the uniforms and the GL state asked from the driver, the
	// sun's shadow in the air through the surfaces' filter, the volumes RGBA32F; each the pass as before
	bool askRed = false, sunPcf = false, f32 = false;
	// lane SHAFTS1: the air's sun shadow one hardware-compared tap (sharper shafts, cheaper); red
	// WW_CELL_AIR_SHADOW_RED=soft = the surfaces' 32-tap disc as before (cell_volair.frag volSunTap)
	bool airSoft = false;
	// lane AIRBEAD1: the tap reads twice a sub-step (its 1/4 and 3/4 points; thin beams bead less along the ray).
	// Default on (bungo 11-03, +0.07 ms on the Medium grid); red WW_CELL_AIR_SHADOW=mid = one read at the middle, as
	// before (cell_volair.frag volSunBead, tests/features/air/shafts B and C)
	bool bead = true;
	int grid = 0;	// lane PERFFIX3: the near grid preset (vaGridOf)
	// lane PERFFIX3: this pass's uniform reads from the mirror / asked from GL / mirror != GL (WW_SETUP_MEMO_CHECK=1);
	// state: 1 the entry state from the frame's note, 0 asked
	int mirrorKept = 0, mirrorAsked = 0, mirrorStale = 0, stateNoted = 0, stateStale = 0;
	int terms = 15;
	int probe = 0;
	int fogBlend = 0;	// WW_CELL_VOLAIR_FOGBLEND=1 (option B, test only): the game's fog drawn over the lit air
	int tricubic = 0;	// WW_CELL_VOLAIR_TRICUBIC=1 (FOGTRICUBIC1, bungo 10-21): the surfaces' B-spline froxel read; off until he rules
	int opt = 3;		// WW_CELL_AIR_OPT (gates): 1 clustered lights, 2 the conservative depth skip; 0 the full loop
	QString dump;
	bool temporal = false;
	int shiftFrame = -1;
	float shift[3] = { 0, 0, 0 };
	int settleLeft = 0;			// temporal: paints still owed after a change (interactive windows)
	bool settlePending = false;
	bool inPass = false;
	QString last = QStringLiteral( "off" );
};

VaState & vs()
{
	static VaState s;
	// lane TESTDRIVER1: a live set of these switches re-reads them (pins and or-ed reds back to their defaults first)
	if ( !s.loaded || wwSwitchMovedFor( s.liveGen, { "WW_CELL_AIR", "WW_CELL_VOLAIR" } ) ) {
		s.loaded = true;
		s.liveGen = wwSwitchGen();
		{
			const VaState d {};
			s.pinned = d.pinned;
			s.farPinned = d.farPinned;
			s.red = d.red;
			s.shellStep = d.shellStep;
			s.noAirVol = d.noAirVol;
			s.sphereTop = d.sphereTop;
			s.sunColumn = d.sunColumn;
			s.envHue = d.envHue;
			s.veilPhys = d.veilPhys;
			s.greyAlbedo = d.greyAlbedo;
			s.rawFogK = d.rawFogK;
			s.leakRed = d.leakRed;
			s.openEnv = d.openEnv;
			s.askRed = d.askRed;
			s.sunPcf = d.sunPcf;
			s.f32 = d.f32;
			s.airSoft = d.airSoft;
			s.bead = d.bead;
			s.terms = d.terms;
			s.opt = d.opt;
		}
		const QByteArray pin = wwEnv( "WW_CELL_AIR" );
		if ( !pin.isEmpty() ) {
			s.pinned = true;
			s.on = pin.trimmed() != "0";
		} else {
			s.on = QSettings().value( QStringLiteral( "WW/VolAir" ), false ).toBool();
		}
		s.airSoft = wwEnv( "WW_CELL_AIR_SHADOW_RED" ).trimmed() == "soft";	// lane SHAFTS1
		s.bead = wwEnv( "WW_CELL_AIR_SHADOW" ).trimmed() != "mid";	// lane AIRBEAD1 (red: mid)
		for ( const QByteArray & t : wwEnv( "WW_CELL_AIR_RED" ).split( ',' ) ) {
			const QByteArray r = t.trimmed();
			s.shellStep = s.shellStep || r == "shellstep";
			s.noAirVol = s.noAirVol || r == "noairvol";
			s.sphereTop = s.sphereTop || r == "spheretop";
			s.sunColumn = s.sunColumn || r == "suncolumn";	// lane FIX1101A
			s.envHue = s.envHue || r == "envhue";	// lane FIX1101A
			s.veilPhys = s.veilPhys || r == "veilphys";	// lane FARCITYWASH1
			s.greyAlbedo = s.greyAlbedo || r == "greyalbedo";	// lane NIGHTHAZE1
			s.rawFogK = s.rawFogK || r == "rawfogk";	// Wave 317r
			s.openEnv = s.openEnv || r == "openenv";	// lane DARKAIR1
			s.farOffRed = s.farOffRed || r == "faroff";	// SHAFTS1b
			s.apStackRed = s.apStackRed || r == "apstack";	// SHAFTS1b
			s.leakRed |= r == "dalcenv" ? 1 : r == "nosungate" ? 2 : r == "lightleak" ? 4 : r == "nofartailshadow" ? 8
				: r == "nointsungate" ? 16 : r == "envscale" ? 32 : r == "sun8" ? 64 : r == "intratio" ? 128 : r == "sunheavy" ? 256 : 0;	// lane FOGLEAK1, INTGI1, FOGENV1
			s.askRed = s.askRed || r == "ask";
			s.sunPcf = s.sunPcf || r == "sunpcf";
			s.f32 = s.f32 || r == "f32";
			s.red |= r == "off" ? 1 : r == "gioff" ? 2 : r == "flat" ? 4 : r == "noshadow" ? 8 : r == "nolights" ? 16
				: r == "wrongmed" ? 32 : r == "blendnear" ? 64 : r == "farfit" ? 128 : r == "physcol" ? 256 : r == "nosunt" ? 512 : r == "froxonly" ? 1024 : r == "oldsun" ? 2048
				: r == "dropcluster" ? 4096 : r == "nearskip" ? 8192 : r == "noground" ? 16384 : r == "nosidecar" ? 32768 : r == "nosky" ? 65536 : r == "fxfog" ? 131072 : r == "lightmid" ? 262144 : r == "bluescatter" ? 524288 : r == "zcolour" ? 1048576 : r == "nofarclamp" ? 2097152 : r == "roomstep" ? 4194304
				: r == "echoall" ? 8388608
				: r == "farnoterr" ? 16777216 : r == "farseam" ? 33554432 : r == "farjitter" ? 67108864	// lane FARGRID1: the far reds
				: r == "histstale" ? 134217728 : r == "oldint" ? 268435456 : r == "noearly" ? 536870912 : r == "noskip" ? 1073741824 : 0;
			// BATCH1: PERF2's oldint/noearly/noskip moved off FARGRID1's far reds (2^24..2^26) to 2^28..2^30
			// lane PERF2: echoall moved off 4194304 (VOLAIR1's roomstep); oldint the O(S^2) integrate, noearly no empty-air
			// early out, noskip recomputes unchanged frames, histstale (temporal gates) never refreshes the history
		}
		// lane PERF2: temporal reuse (one fresh stratum a frame + the history). PERFHUNT2 show 11-03: ships ON (Concord and
		// Memory Den stills within the repeat noise; a pan's frames 6-8 read twice the still noise, 30 levels at most).
		// WW_CELL_VOLAIR_TEMPORAL=0 or the red brings the 4 sub-steps back
		s.temporal = wwEnv( "WW_CELL_VOLAIR_TEMPORAL" ).trimmed() != "0"
			&& qEnvironmentVariableIntValue( "WW_CELL_VOLAIR_TEMPORAL_RED" ) != 1;
		// gates only: from path frame N the air sees every placed light moved by (dx, dy, dz) world units: "N,dx,dy,dz"
		const QList<QByteArray> sh = qgetenv( "WW_CELL_AIR_LIGHTSHIFT" ).split( ',' );
		if ( sh.size() == 4 ) {
			s.shiftFrame = sh[0].toInt();
			for ( int k = 0; k < 3; k++ )
				s.shift[k] = sh[k + 1].toFloat();
		}
		const QByteArray opt = wwEnv( "WW_CELL_AIR_OPT" ).trimmed();
		if ( !opt.isEmpty() )
			s.opt = opt.toInt() & 3;
		const QByteArray terms = wwEnv( "WW_CELL_AIR_TERMS" ).trimmed();
		if ( !terms.isEmpty() )
			s.terms = terms.toInt() & 15;
		s.probe = wwEnvInt( "WW_CELL_AIR_PROBE" );
		s.fogBlend = wwEnvInt( "WW_CELL_VOLAIR_FOGBLEND" ) == 1 ? 1 : 0;
		s.tricubic = wwEnvInt( "WW_CELL_VOLAIR_TRICUBIC" ) == 1 ? 1 : 0;
		if ( s.fogBlend && ( s.red & 64 ) )
			s.fogBlend = 2;	// red blendnear: the fog colour by the air's own 1 - T, no start distance (must fail B)
		/* SHAFTS1b (bungo's floating ridge): the far air ships on at Medium (2), so the air reaches the far LOD ridge with
		 * default settings; a saved row still wins. Red faroff: Off whatever the row says (today's rule). */
		const QVariant farRow = QSettings().value( QStringLiteral( "WW/VolAirFar" ) );
		s.farTier = std::clamp( farRow.isValid() ? farRow.toInt() : 2, 0, 4 );	// lane FARGRID1
		s.farSrc = farRow.isValid() ? "row" : "default";
		if ( s.farOffRed ) {
			s.farTier = 0;
			s.farSrc = "red";
		}
		const QByteArray farPin = wwEnv( "WW_CELL_AIR_FAR" ).trimmed();	// lane FARGRID1: the pin wins
		if ( !farPin.isEmpty() ) {
			s.farPinned = true;
			s.farTier = std::clamp( farPin.toInt(), 0, 4 );
			s.farSrc = "pin";
		}
		s.dump = QString::fromLocal8Bit( wwEnv( "WW_CELL_AIR_DUMP" ) );
		s.grid = std::clamp( QSettings().value( QStringLiteral( "WW/VolAirGrid" ), 0 ).toInt(), 0, 4 );	// lane PERFFIX3
		const QByteArray gridPin = wwEnv( "WW_CELL_AIR_GRID" ).trimmed().toLower();
		if ( !gridPin.isEmpty() )
			s.grid = gridPin == "low" ? 1 : gridPin == "medium" ? 2 : gridPin == "high" ? 3 : gridPin == "ultra" ? 4
				: std::clamp( gridPin.toInt(), 0, 4 );
	}
	return s;
}

/* lane FOGDRIFT1: the near air's drifting lumps (cellvolair.h). One tileable 64^3 R8 noise built once; its exact texel
 * mean and largest deviation go to the shader, so the factor 1 + a (n - mean) / span keeps the mean density. */
constexpr int kNoiseUnit = WwCellUnit::AirNoise;
constexpr int kNoiseN = 64;
constexpr float kDriftTile = 4096.0f;	// the base octave's tile, game units (~58 m); the detail octave's is 0.45 of it
constexpr float kDriftDetail = 0.45f;
constexpr float kDriftAmp = 0.95f;	// the density factor spans 0.05 .. 1.95 at the texture's extremes (std ~0.2)
constexpr float kDriftFade0 = 2000.0f, kDriftFade1 = 8000.0f;	// full strength to fade0, smooth air past fade1 (no shimmer)
constexpr float kDriftSpeed = 400.0f;	// units per second at the weather's full wind speed (DATA byte 255)

struct VaDrift
{
	bool loaded = false, on = false, pinned = false;
	quint64 liveGen = 0;		// fix TDFIX2: a live set of WW_CELL_FOGDRIFT* re-reads them
	int red = 0;				// 2 smooth (no noise), 3 wobble (the pre-FOGWIND1 wind law), 4 nosun, 5 onesun, 6 puffonly, 7 codenoise
	float amp = 0.0f;			// lane WEATHERBLEND4: the last air pass's amplitude (0: smooth), for the surfaces and the puffs
	bool timePinned = false;
	double tPin = 0.0;
	QElapsedTimer clock;
	double tDone = 0.0;			// the offsets are integrated up to this time
	float ofs[2][3] = {};		// the two octaves' offsets, world units
	float vel[2] = { 0, 0 };	// the eased wind velocity (units / s)
	bool moving = false;		// the last pass drew moving lumps (the view keeps repainting)
	std::vector<quint8> tex;
	float mean = 0.5f, span = 0.5f;
	int texN = 0;				// MODULES1 part 19: tex's edge (texels a side)
	QString texWant, texFrom;	// the source key last resolved, and what tex holds ("code" or the file's path)
	QString note = QStringLiteral( "off" );
};

VaDrift & vd()
{
	static VaDrift d;
	if ( !d.loaded || wwSwitchMovedFor( d.liveGen, { "WW_CELL_FOGDRIFT" } ) ) {
		d.loaded = true;
		d.liveGen = wwSwitchGen();
		d.pinned = false;	// back to the defaults before the re-read
		d.timePinned = false;
		d.tPin = 0.0;
		// lane WEATHERBLEND5 (SHOTPASS1 D12): a live set starts the wind's offsets from 0, as a fresh launch does
		d.tDone = 0.0;
		d.vel[0] = d.vel[1] = 0.0f;
		std::fill( &d.ofs[0][0], &d.ofs[0][0] + 6, 0.0f );
		d.clock.invalidate();
		const QByteArray pin = qgetenv( "WW_CELL_FOGDRIFT" ).trimmed();
		if ( !pin.isEmpty() ) {
			d.pinned = true;
			d.on = pin != "0";
		} else {
			d.on = QSettings().value( QStringLiteral( "WW/VolAirDrift" ), false ).toBool();
		}
		const QByteArray red = qgetenv( "WW_CELL_FOGDRIFT_RED" ).trimmed();
		d.red = red == "smooth" ? 2 : red == "wobble" ? 3 : red == "nosun" ? 4 : red == "onesun" ? 5 : red == "puffonly" ? 6 : red == "codenoise" ? 7 : 0;	// 5, 6: WEATHERBLEND5; 7: MODULES1 part 19
		bool ok = false;
		const double t = qEnvironmentVariable( "WW_CELL_FOGDRIFT_T" ).toDouble( &ok );
		if ( ok ) {	// a fixed clock (the shots' frames): the drift integrated from 0 to t in fixed steps
			d.timePinned = true;
			d.tPin = std::max( t, 0.0 );
		} else if ( !wwCellClockLive() ) {	// red WW_CELL_CLOCK_RED=harness: the drift holds
			d.timePinned = true;
		}
	}
	return d;
}

// lane WEATHERBLEND5: the shaders' volAirDriftRed (lookdev_fog.glsl): 1 the sun's column at one point, 2 a lamp's path at the puff
int vaDriftRedBits( const VaDrift & d )
{
	return d.red == 5 ? 1 : d.red == 6 ? 2 : 0;
}

// MODULES1 part 19 red codenoise: the texture generated in code, as before the file (fognoise.h wrote the file from it)
void vaNoiseBuild( VaDrift & d )
{
	WwFogNoise::build( d.tex );
	WwFogNoise::stats( d.tex, d.mean, d.span );
	d.texN = WwFogNoise::kN;
}

/* MODULES1 part 19: the lumps' texture. The weather's groundFog "noiseTexture" (a path under Data\Textures), else the
 * shipped default; the first .recx root holding the file wins. False: neither found or neither a cubic R8 volume .dds
 * (the caller builds the code noise). `why` names the source or the miss. */
bool vaNoiseLoad( const QStringList & roots, const QString & link, VaDrift & d, QString & why )
{
	static const QString kDefault = QStringLiteral( "FO4CS/Fog/GroundFogNoise.dds" );
	why.clear();
	for ( int pick = 0; pick < 2; pick++ ) {
		QString rel = pick == 0 ? link : kDefault;
		if ( rel.isEmpty() )
			continue;
		rel.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
		while ( rel.startsWith( QLatin1Char( '/' ) ) )
			rel.remove( 0, 1 );
		if ( rel.startsWith( QLatin1String( "textures/" ), Qt::CaseInsensitive ) )
			rel.remove( 0, 9 );
		bool refused = false;
		for ( const QString & r : roots ) {
			const QString p = r + QStringLiteral( "/Textures/" ) + rel;
			QFile f( p );
			if ( !f.open( QIODevice::ReadOnly ) )
				continue;
			refused = true;
			const QByteArray b = f.readAll();
			int n = 0;
			std::vector<std::uint8_t> tex;
			if ( !WwFogNoise::ddsRead( reinterpret_cast<const std::uint8_t *>( b.constData() ), std::size_t( b.size() ), n, tex ) ) {
				why += QStringLiteral( "%1 refused(not a cubic R8 volume .dds) " ).arg( p );
				break;
			}
			d.tex.assign( tex.begin(), tex.end() );
			WwFogNoise::stats( d.tex, d.mean, d.span );
			d.texN = n;
			d.texFrom = p;
			why += pick == 0 ? QStringLiteral( "linked " ) : QStringLiteral( "default " );
			why += p;
			return true;
		}
		if ( !refused )
			why += QStringLiteral( "%1 not found " ).arg( rel );
	}
	return false;
}

/* the wind's offsets at time t (fixed steps of at most 1/30 s; a pinned clock restarts from 0, run to run identical).
 * FOGWIND1: the game's wind, a steady bearing (the grass's angle, 0 = +X counter-clockwise) at speed x magnitude; the
 * game's turbulence only sways plants. Red wobble: the old law (range/turbulence wobble and gust, 0 = +Y clockwise).
 * The velocity eases toward its target (2 s), so a weather change never jumps. The detail octave moves 1.35x faster. */
void vaDriftAdvance( VaDrift & d, double t, const float w[5] )
{
	if ( t < d.tDone ) {
		d.tDone = 0.0;
		d.vel[0] = d.vel[1] = 0.0f;
		std::fill( &d.ofs[0][0], &d.ofs[0][0] + 6, 0.0f );
	}
	if ( !d.timePinned && t - d.tDone > 1.0 )
		d.tDone = t - 1.0;	// an idle window: carry on from a second ago, no catch-up loop
	const double twoPi = 6.283185307179586;
	const double M = w[0] / 255.0, dir = w[1] / 255.0 * twoPi, range = w[2] / 255.0 * 0.5 * twoPi, T = w[3] / 255.0;
	const float gameA = wwGameWindAngle( quint8( w[1] ), w[4] );	// WEATHERBLEND3: + the range offset
	const int steps = int( std::ceil( ( t - d.tDone ) * 30.0 ) );
	const double dt = steps > 0 ? ( t - d.tDone ) / steps : 0.0;
	for ( int s = 0; s < steps; s++ ) {
		const double e = 1.0 - std::exp( -dt / 2.0 );
		double vx, vy;
		if ( d.red == 3 ) {
			const double u = d.tDone + dt * ( s + 0.5 );
			const double a = dir + 0.5 * range * ( 0.6 * std::sin( twoPi * u / 23.0 ) + 0.4 * std::sin( twoPi * u / 9.1 ) );
			const double gust = std::max( 0.0, 1.0 + T * ( 0.35 * std::sin( twoPi * u / 7.3 ) + 0.25 * std::sin( twoPi * u / 3.1 ) ) );
			const double v = kDriftSpeed * M * gust;
			vx = v * std::sin( a );
			vy = v * std::cos( a );
		} else {
			const double v = kDriftSpeed * M;
			vx = v * std::cos( double( gameA ) );
			vy = v * std::sin( double( gameA ) );
		}
		d.vel[0] += float( ( vx - d.vel[0] ) * e );
		d.vel[1] += float( ( vy - d.vel[1] ) * e );
		for ( int o = 0; o < 2; o++ ) {
			// wrapped at the octave's own tile: the texture repeats there, so the wrap is seamless
			const float k = float( dt ) * ( o ? 1.35f : 1.0f ), tile = kDriftTile * ( o ? kDriftDetail : 1.0f );
			d.ofs[o][0] = std::fmod( d.ofs[o][0] + d.vel[0] * k, tile );
			d.ofs[o][1] = std::fmod( d.ofs[o][1] + d.vel[1] * k, tile );
			if ( o )
				d.ofs[o][2] = std::fmod( d.ofs[o][2] + 0.15f * std::hypot( d.vel[0], d.vel[1] ) * k, tile );
		}
	}
	d.tDone = t;
}

/* lane FARGRID1: the far grid's presets (cellvolair.h). Fixed sizes, not tied to the screen; 1 game unit = 1.43 cm, so
 * 1 km = 69,930 units. The end is also never past where the near grid would have ended (the medium's farD). */
struct VaFarPreset
{
	int cols, rows, slices;
	float endKm;
	int refresh;	// frames between rebuilds of an unchanged view (the terrain map's amortized sweep lands)
};
constexpr VaFarPreset kFarPresets[5] = {
	{ 0, 0, 0, 0.0f, 0 },
	{ 64, 36, 16, 4.0f, 32 },		// Low
	{ 96, 54, 24, 8.0f, 16 },		// Medium
	{ 160, 88, 32, 12.0f, 8 },		// High
	{ 240, 132, 48, 16.0f, 4 },		// Ultra
};
constexpr float kUnitsPerKm = 69930.07f;
constexpr float kFarHandoff = 17578.0f;	// the near grid's end with the far grid on: 250 m (RDR2's near range, < 160 m)

struct VaGpu
{
	GLuint inject = 0, integ = 0, fbo = 0;
	int cols = 0, rows = 0, slices = 0;
	int texW = 0, texH = 0, texD = 0;	// lane FARGRID1: the packed volume (the near grid, then the far grid's layers)
	int farCols = 0, farRows = 0, farSlices = 0;
	bool farOn = false;
	float farStart = 0.0f, farLog = 1.0f;
	std::vector<float> farKey;	// what the far grid was built from (the view, the sun, the medium)
	float rfKey[5] = { 0, 0, 0, 0, 0 };	// lane CLOUD6e: the rain fog this frame (on, sigma, base, coverage, map size)
	QString rfNote = QStringLiteral( "off" );
	// lane RAINFOG2: the rain fog the surfaces' and the sky's tails read (lookdev_fog.glsl wwAirRainTau; on false: none)
	struct RainTail
	{
		bool on = false;
		float law[4] = { 0, 0, 0, 0 }, edge[3] = { 0, 0, 0 }, xf[16] = {};	// edge: coverage past the map, edge band, segments
		GLuint tex = 0;
	} rfTail;
	int farAge = 0;
	int farBuilds = 0;
	GLuint farQ[2] = { 0, 0 };
	bool farQPending = false;
	double farGpuMs = -1.0;
	const void * doc = nullptr;
	bool ready = false;
	float near = kNearMin, logRatio = 1.0f;
	float med[4] = { 0, 0, 0, 0 };	// the medium the pass drew (airMed), for the surfaces' sun (FOGSUN1)
	float layer[4] = { 0, 0, 0, 0 }, ground[4] = { 0, 0, 0, 0 };	// its near band and ground layer (airLayer, airGround)
	int unitsOk = -1;
	bool optUnitsOk = false;
	GLuint clBuf = 0, clTex = 0, tile = 0;	// the clusters' lists; stage 0's per-column distances (RG32F)
	int tileCols = 0, tileRows = 0;
	bool tileValid = false;	// stage 0 wrote this frame's column distances (the surfaces clamp to them)
	GLuint zTex = 0, zFbo = 0, zSrc = 0;	// stage 0's depth: a copy of the obscurance pass's depth buffer (10-16)
	int zW = 0, zH = 0;
	bool tileShared = false, zShared = false;	// lane VKAIR5: the tile and stage 0's depth made on the present device
	GLuint carry[2] = { 0, 0 };	// lane PERF2: the O(S) integrate's running (L, T), ping-pong between its draws (RGBA32F)
	int mrtOk = -1;				// 8 draw buffers and colour attachments (else the O(S^2) integrate)
	// lane PERF2, temporal: the strata (cols x rows x 4 slices, stratum p at layers p x slices ..), ping-pong; the
	// last pass's view (posView = sc R world + t: rows sc R | t) and grid
	GLuint hist[2] = { 0, 0 };
	int histCur = 0, histCols = 0, histRows = 0, histSlices = 0;
	int histStrata = 0;	// MODULES1 item 8: 6 = the four strata + the env walk's two (envspread), 4 = red
	bool half = false;	// lane PERFFIX3: the volumes are RGBA16F (WW_CELL_AIR_RED=f32: RGBA32F, as before)
	// lane VKFAR2: the inject asked on the present device (the integrate there), and made there
	bool injectAsk = false, injectShared = false;
	// lane PERFFIX3: the stages whose framebuffer was found complete for this layout of targets (bit per site; asked once)
	int fbOk = 0;
	std::uint64_t fbLayout = 0;
	bool histOk = false;
	double prevV[3][4] = {};
	float prevGrid[4] = { 0, 0, 0, 0 }, prevScale = 0.0f;
	unsigned frame = 0;
	int tmode = 0;
	// lane MODULES1 part 25 (LampVol): the lamps' history (RGBA16F: steady rgb, N) and this frame's lamp term (RGBA32F:
	// rgb, the light-set hash), cols x rows x kSlices, ping-pong on histCur; the blue-noise mask (R8 2D array, once)
	GLuint lvHist[2] = { 0, 0 }, lvNow[2] = { 0, 0 }, stbn = 0;
	int lvCols = 0, lvRows = 0;
	bool lvOk = false, stbnTried = false;
	// lane VOLAIRPATH1: the path frame this history last drew (-1 none), the path run it belongs to, and the state
	// that frame started from (a repaint of the same frame redoes it from the same history)
	int pathDone = -1;
	unsigned pathGen = 0;
	struct {
		int histCur;
		bool histOk;
		double prevV[3][4];
		float prevGrid[4], prevScale;
	} pathSnap = {};
	// lane VOLPART1: the frame's phase and cascades, for the particles lit by the same law (wwVolPartUniforms; the
	// medium is med / layer / ground above)
	float phase[3][4] = {};
	float gi[4] = {};
	bool csm = false;
	GLuint noise = 0;	// lane FOGDRIFT1: the drift's noise (R8, repeat)
	GLuint terr = 0;	// lane FOGTERRAIN1: the low-pass terrain (R32F, clamp)
	std::uint64_t terrGen = 0;
	QString terrNote = QStringLiteral( "off" );
	bool terrOn = false;	// lane FOGTERRAIN2: the pass stood on the grid; the surfaces and particles read the same
	float terrXf[4] = { 0, 0, 0, 0 }, terrRef = 0.0f;
	float terrFineXf[4] = { 0, -1, 0, -1 };	// lane FOGTERRAIN3: layer 1's rows (uv -1: no fine level)
	VaVkKeys vkKeys;	// lane VKAIR7: the shared targets' keys (a QHash move keeps them; tests/vkframe/airkeys.sh)
	// lane VKAIR11: stage 1's inputs made on the present device (cellvolairshare.h; tests/vkframe/airshare.sh)
	VaShareState histSh[2], lvNowSh[2], lvHistSh[2], stbnSh, noiseSh, terrSh;
};

/* THE CLUSTERED LIGHTS (coordinator 10-14). The inject evaluates the placed lights once per froxel, at the middle of
 * its slice on its column's centre ray (since LAMPAIR2: over the slice's stretch [t0, t1]), and adds nothing at or past its radius
 * (cell_volair.frag airRest: d >= radius). A cluster (kClusterCols x kClusterCols columns x kClusterSlices slices)
 * lists the lights whose sphere can reach one of its points: the points' view-space box (exact: a point is dir x t
 * with t > 0, so each coordinate is extreme at the cluster's near or far slice EDGE) against the light's
 * centre in view space and its radius over the view's smallest stretch (world = R view + T: |R v| >= s_min |v|), padded
 * for the GPU's float error. Lists keep the ascending buffer order: the sum adds the same terms in the same order.
 * The buffer: per cluster (offset, count), then the indices. */
double vaSigmaMin( const double R[3][3] )
{
	// the smallest eigenvalue of R^T R (symmetric 3 x 3, closed form), its square root
	double A[3][3];
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			A[i][j] = R[0][i] * R[0][j] + R[1][i] * R[1][j] + R[2][i] * R[2][j];
	const double p1 = A[0][1] * A[0][1] + A[0][2] * A[0][2] + A[1][2] * A[1][2];
	const double q = ( A[0][0] + A[1][1] + A[2][2] ) / 3.0;
	double emin;
	if ( p1 <= 1e-30 * std::max( q * q, 1e-300 ) ) {
		emin = std::min( { A[0][0], A[1][1], A[2][2] } );
	} else {
		const double p2 = ( A[0][0] - q ) * ( A[0][0] - q ) + ( A[1][1] - q ) * ( A[1][1] - q ) + ( A[2][2] - q ) * ( A[2][2] - q ) + 2.0 * p1;
		const double p = std::sqrt( p2 / 6.0 );
		double B[3][3];
		for ( int i = 0; i < 3; i++ )
			for ( int j = 0; j < 3; j++ )
				B[i][j] = ( A[i][j] - ( i == j ? q : 0.0 ) ) / p;
		const double detB = B[0][0] * ( B[1][1] * B[2][2] - B[1][2] * B[2][1] ) - B[0][1] * ( B[1][0] * B[2][2] - B[1][2] * B[2][0] )
			+ B[0][2] * ( B[1][0] * B[2][1] - B[1][1] * B[2][0] );
		const double rr = std::clamp( detB / 2.0, -1.0, 1.0 );
		const double phi = std::acos( rr ) / 3.0;
		emin = q + 2.0 * p * std::cos( phi + 2.0 * 3.14159265358979323846 / 3.0 );
	}
	return std::sqrt( std::max( emin, 0.0 ) ) * ( 1.0 - 1e-6 );
}

struct VaClusters
{
	std::vector<GLint> buf;
	int ncx = 0, ncy = 0, ncz = 0, refs = 0, nonEmpty = 0;
};

bool vaBuildClusters( VaClusters & out, const std::vector<float> & spheres, const float rowV[3][4], float distScale,
	int cols, int rows, float nearD, float logRatio, float p00, float p11, bool dropRed, int kSlices )
{
	const int n = int( spheres.size() / 4 );
	double R[3][3], T[3];
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ )
			R[i][j] = double( rowV[i][j] );
		T[i] = double( rowV[i][3] );
	}
	const double det = R[0][0] * ( R[1][1] * R[2][2] - R[1][2] * R[2][1] ) - R[0][1] * ( R[1][0] * R[2][2] - R[1][2] * R[2][0] )
		+ R[0][2] * ( R[1][0] * R[2][1] - R[1][1] * R[2][0] );
	const double sMin = vaSigmaMin( R );
	if ( !( std::abs( det ) > 1e-30 ) || !( sMin > 0.0 ) || !( distScale > 0.0f ) || n <= 0 )
		return false;
	double I[3][3];
	I[0][0] = ( R[1][1] * R[2][2] - R[1][2] * R[2][1] ) / det;
	I[0][1] = ( R[0][2] * R[2][1] - R[0][1] * R[2][2] ) / det;
	I[0][2] = ( R[0][1] * R[1][2] - R[0][2] * R[1][1] ) / det;
	I[1][0] = ( R[1][2] * R[2][0] - R[1][0] * R[2][2] ) / det;
	I[1][1] = ( R[0][0] * R[2][2] - R[0][2] * R[2][0] ) / det;
	I[1][2] = ( R[0][2] * R[1][0] - R[0][0] * R[1][2] ) / det;
	I[2][0] = ( R[1][0] * R[2][1] - R[1][1] * R[2][0] ) / det;
	I[2][1] = ( R[0][1] * R[2][0] - R[0][0] * R[2][1] ) / det;
	I[2][2] = ( R[0][0] * R[1][1] - R[0][1] * R[1][0] ) / det;
	// the lights in view space, the radius over the smallest stretch, padded (the GPU's P and d are float)
	std::vector<double> lv( size_t( n ) * 4 );
	for ( int i = 0; i < n; i++ ) {
		const float * s = &spheres[size_t( i ) * 4];
		const double d[3] = { double( s[0] ) - T[0], double( s[1] ) - T[1], double( s[2] ) - T[2] };
		double * o = &lv[size_t( i ) * 4];
		for ( int a = 0; a < 3; a++ )
			o[a] = I[a][0] * d[0] + I[a][1] * d[1] + I[a][2] * d[2];
		const double wl = std::sqrt( double( s[0] ) * s[0] + double( s[1] ) * s[1] + double( s[2] ) * s[2] );
		o[3] = ( std::max( double( s[3] ), 0.0 ) * 1.001 + 2.0 + 1e-5 * wl ) / sMin;
	}
	// the slices' EDGES (view units along the ray), the columns' centre directions (view space): the shader's.
	// lane VOLAIR1 10-15: since LAMPAIR2 a light is sampled over the slice's whole stretch [t0, t1], not at its middle, so
	// a cluster's box runs from its first slice's near edge to its last slice's far edge (the middles culled a lamp that
	// reached only the outer half of a boundary slice: the opt gate's Q on slices 16, 23-24, 31-32 at Memory Den).
	std::vector<double> te( size_t( kSlices ) + 1 );
	for ( int k = 0; k <= kSlices; k++ )
		te[size_t( k )] = double( nearD ) * std::exp( double( logRatio ) * double( k ) / double( kSlices ) ) / double( distScale );
	std::vector<double> dir( size_t( cols ) * size_t( rows ) * 3 );
	for ( int r = 0; r < rows; r++ )
		for ( int c = 0; c < cols; c++ ) {
			const double nx = ( double( c ) + 0.5 ) / double( cols ) * 2.0 - 1.0, ny = ( double( r ) + 0.5 ) / double( rows ) * 2.0 - 1.0;
			const double v[3] = { nx / double( p00 ), ny / double( p11 ), -1.0 };
			const double l = std::sqrt( v[0] * v[0] + v[1] * v[1] + 1.0 );
			double * o = &dir[( size_t( r ) * size_t( cols ) + size_t( c ) ) * 3];
			for ( int a = 0; a < 3; a++ )
				o[a] = v[a] / l;
		}
	out.ncx = ( cols + kClusterCols - 1 ) / kClusterCols;
	out.ncy = ( rows + kClusterCols - 1 ) / kClusterCols;
	out.ncz = ( kSlices + kClusterSlices - 1 ) / kClusterSlices;
	const int ncl = out.ncx * out.ncy * out.ncz;
	out.buf.assign( size_t( ncl ) * 2, 0 );
	out.refs = out.nonEmpty = 0;
	std::vector<GLint> list;
	for ( int cz = 0; cz < out.ncz; cz++ ) {
		const double ta = te[size_t( cz * kClusterSlices )];
		const double tb = te[size_t( std::min( kSlices, ( cz + 1 ) * kClusterSlices ) )];
		for ( int cy = 0; cy < out.ncy; cy++ )
			for ( int cx = 0; cx < out.ncx; cx++ ) {
				double lo[3] = { 1e300, 1e300, 1e300 }, hi[3] = { -1e300, -1e300, -1e300 };
				for ( int r = cy * kClusterCols; r < std::min( rows, ( cy + 1 ) * kClusterCols ); r++ )
					for ( int c = cx * kClusterCols; c < std::min( cols, ( cx + 1 ) * kClusterCols ); c++ ) {
						const double * d = &dir[( size_t( r ) * size_t( cols ) + size_t( c ) ) * 3];
						for ( int a = 0; a < 3; a++ ) {
							lo[a] = std::min( { lo[a], d[a] * ta, d[a] * tb } );
							hi[a] = std::max( { hi[a], d[a] * ta, d[a] * tb } );
						}
					}
				const double padP = 1e-5 * tb + 1e-3;	// the GPU's slice middles and directions are float
				for ( int a = 0; a < 3; a++ ) {
					lo[a] -= padP;
					hi[a] += padP;
				}
				list.clear();
				int nearest = -1;
				double nearestD = 1e300;
				for ( int i = 0; i < n; i++ ) {
					const double * o = &lv[size_t( i ) * 4];
					double d2 = 0.0;
					for ( int a = 0; a < 3; a++ ) {
						const double e = o[a] < lo[a] ? lo[a] - o[a] : o[a] > hi[a] ? o[a] - hi[a] : 0.0;
						d2 += e * e;
					}
					if ( d2 < o[3] * o[3] ) {
						if ( d2 < nearestD ) {
							nearestD = d2;
							nearest = int( list.size() );
						}
						list.push_back( GLint( i ) );
					}
				}
				if ( dropRed && nearest >= 0 )
					list.erase( list.begin() + nearest );	// red dropcluster: a reaching light left out
				const int ci = ( cz * out.ncy + cy ) * out.ncx + cx;
				out.buf[size_t( ci ) * 2] = GLint( out.buf.size() );
				out.buf[size_t( ci ) * 2 + 1] = GLint( list.size() );
				out.buf.insert( out.buf.end(), list.begin(), list.end() );
				out.refs += int( list.size() );
				out.nonEmpty += list.empty() ? 0 : 1;
			}
	}
	return true;
}

QHash<const void *, VaGpu> & vaGpus()
{
	static QHash<const void *, VaGpu> g;
	return g;
}

// lane VOLAIRPATH1: the camera path's frame (wwCellVolAirSetPath), -1 no path running; the run count moves when a
// path run ends, so the next run starts a fresh history
static int vaPathFrame = -1;
static unsigned vaPathGen = 0;

void vaAlloc3D( NifSkopeOpenGLContext::GLFunctions * fn, GLuint & tex, int w, int h, int d, bool linear, bool half )
{
	if ( !tex )
		fn->glGenTextures( 1, &tex );
	fn->glBindTexture( GL_TEXTURE_3D, tex );
	fn->glTexImage3D( GL_TEXTURE_3D, 0, half ? GL_RGBA16F : GL_RGBA32F, w, h, d, 0, GL_RGBA, GL_FLOAT, nullptr );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
}

/* the phase uniforms from a packed god-ray record (air rgb, fwd rgb, back rgb, fwd g, back g, intensity). Lane VOLAIR1
 * 10-15 (bungo: "our fog is what vanilla has as the color"): the air adds no hue of its own. Each lobe's weight is
 * its luminance on all three channels, so the haze's colour comes from the fog records alone (airEnvColour) and a
 * placed light keeps its own colour in the air. The records' coloured weights (the air lobe is blue) took a warm
 * lamp's hue out of its halo. Red bluescatter (coloured = true): the records' coloured weights, as before. */
struct VaPhase
{
	float w[3][4] = {};	// rgb weight, w = g
	float gi[4] = {};	// rgb tint (the three weights summed), w = the luminance-weighted g
};

/* Lane FOGMATCH1 (2026-11-02, bungo: "never seen our fog lit by the sun the way" The Division 2 shows it). The GDRY
 * records' lobes are nearly flat at low sun (FoggySunrise into/away the sun 5.4, FoggySunset 2.5; notes/fogmatch1/
 * tools/phase_model.py), while fog and haze are water droplets: Mie, strongly forward (HG g ~0.85 for 5-20 um, Jendersie
 * & d'Eon 2023). WW_CELL_AIR_PHASE=mie: a two-lobe droplet phase, forward g (WW_CELL_AIR_PHASE_G, 0.85) weight 0.9 + a
 * back g -0.4 weight 0.1 (the glory side), grey weights (the hue stays the fog records' and the light's). Normalised:
 * the air scatters the same total, only its direction changes. Off / WW_CELL_AIR_PHASE=records (the red): as before. */
static bool vaPhaseMieOn()
{
	return wwEnvStr( "WW_CELL_AIR_PHASE" ).trimmed() == QLatin1String( "mie" );
}

static float vaPhaseMieG()
{
	bool ok = false;
	const float g = wwEnvStr( "WW_CELL_AIR_PHASE_G" ).toFloat( &ok );
	return ( ok && g > 0.0f && g < 0.99f ) ? g : 0.85f;
}

static void vaPhaseMie( VaPhase & p )
{
	if ( !vaPhaseMieOn() )
		return;
	const float g = vaPhaseMieG();
	const float wf = 0.9f, wb = 0.1f, gb = -0.4f;
	for ( int c = 0; c < 3; c++ ) {
		p.w[0][c] = 0.0f;
		p.w[1][c] = wf;
		p.w[2][c] = wb;
		p.gi[c] = 1.0f;
	}
	p.w[0][3] = 0.0f;
	p.w[1][3] = g;
	p.w[2][3] = gb;
	p.gi[3] = wf * g + wb * gb;
}

bool vaPhaseRecordHue()
{
	WW_SWITCH_STATIC( bool, rec, wwEnvStr( "WW_CELL_AIR_PHASE_RED" ) == QLatin1String( "recordhue" ) );
	return rec;
}

VaPhase vaPhase( const float m[12], bool coloured )
{
	VaPhase p;
	const float lumK[3] = { 0.2126f, 0.7152f, 0.0722f };
	float tot[3];
	for ( int c = 0; c < 3; c++ )
		tot[c] = m[c] + m[3 + c] + m[6 + c];
	const float lum = tot[0] * lumK[0] + tot[1] * lumK[1] + tot[2] * lumK[2];
	const float inv = lum > 1e-6f ? 1.0f / lum : 0.0f;
	for ( int k = 0; k < 3; k++ )
		for ( int c = 0; c < 3; c++ )
			p.w[k][c] = m[k * 3 + c] * inv;
	if ( !coloured )
		for ( int k = 0; k < 3; k++ ) {
			const float l = p.w[k][0] * lumK[0] + p.w[k][1] * lumK[1] + p.w[k][2] * lumK[2];
			p.w[k][0] = p.w[k][1] = p.w[k][2] = l;
		}
	p.w[0][3] = 0.0f;
	p.w[1][3] = m[9];
	p.w[2][3] = m[10];
	auto lumOf = [&]( int k ) { return p.w[k][0] * lumK[0] + p.w[k][1] * lumK[1] + p.w[k][2] * lumK[2]; };
	for ( int c = 0; c < 3; c++ )
		p.gi[c] = p.w[0][c] + p.w[1][c] + p.w[2][c];
	p.gi[3] = lumOf( 1 ) * m[9] + lumOf( 2 ) * m[10];	// the air's g is 0; the lobes' luminances sum to 1
	vaPhaseMie( p );
	return p;
}

/* the medium fitted to the fog records in force (cellvolair.h): sigma0 (per game unit), zb, 1 / H (0: uniform), the
 * full distance, the far edge of the slices. The red wrongmed: twice the density and no height falloff (the "one
 * exponential" law); the red farfit: the density fitted at the full distance alone (the street-range air too thin). */
struct VaMedium
{
	float sigma0 = 0.0f, zb = 0.0f, invH = 0.0f, dFull = 0.0f, farD = 0.0f;
	bool band = false;
	bool apCut = false;	// SHAFTS1b: the sky's haze share taken off (the aerial perspective drawn)
	float sStreet = 0.0f, apShare = 0.0f;	// AIRPERF1 A7: the record's street fit alone; the sky's haze the fit was given
};

// lane AIRPERF1 A7 red (live): WW_CELL_AIR_FIT_RED=apcut = the fit before (the sky's haze taken off the street fit)
bool vaFitCutRed()
{
	WW_SWITCH_STATIC( bool, cut, wwEnvStr( "WW_CELL_AIR_FIT_RED" ) == QLatin1String( "apcut" ) );
	return cut;
}

/* lane AIRPERF1 A8 red (live): WW_CELL_AIR_FIT_RED=wthr = the rule before the physicalWeather switch (the record's
 * fit is the air's density whatever the .recx says, a file's ground layer divided back out of the street); apcut,
 * the older fit, implies it */
bool vaFitWthrRed()
{
	WW_SWITCH_STATIC( bool, old, wwEnvStr( "WW_CELL_AIR_FIT_RED" ) == QLatin1String( "wthr" )
		|| wwEnvStr( "WW_CELL_AIR_FIT_RED" ) == QLatin1String( "apcut" ) );
	return old;
}

// the game's fog alpha at distance d and fog-frame height z (lookdev_fog.glsl wwFogEval, the same formula)
double vaGameAlpha( const float K[6][4], double d, double z )
{
	const double ramp = d * K[0][0] - K[0][2];
	const double f = std::min( std::max( ramp, 0.0 ), 1.0 );
	const double p0 = std::min( std::max( z * K[5][0] - K[5][2], 0.0 ), 1.0 );
	const double p1 = std::min( std::max( z * K[5][1] - K[5][3], 0.0 ), 1.0 );
	const double hb = p0 + ( p1 - p0 ) * f;
	const double mx = K[2][3];
	const double clampT = ramp > 0.75 ? std::min( ( f - 0.75 ) * 4.0 * ( 1.0 - mx ) + mx, 1.0 ) : mx;
	const double escape = ramp < 0.015 ? f * 66.666672 : 1.0;
	const double I = f > 0.0 ? std::min( clampT, std::pow( f, double( K[1][3] ) ) ) : 0.0;
	return ( hb * K[3][3] + ( 1.0 - hb ) ) * I * escape;
}

/* the density: least squares in optical depth against the game's fog over the street range (64 log-spaced distances
 * from 500 to 5000 units, below the height band, none past the curve's end ramp (ramp 0.75), alpha at most the
 * records' max, which is all the air ever reaches), sigma0 = sum(d tau) / sum(d^2) with tau = -ln(1 - alpha), never
 * thinner than the far-end fit (1 - exp(-sigma0 dFull) = min(max, 0.99)) unless the record's curve ends inside the
 * street range (an interior's short steep curve; there the street fit alone). The slices end where the air reaches that
 * opacity (tau_max / sigma0, at most dFull), so what lies beyond keeps the game's 1 - max showing through. */
// measurement pin (bungo 10-16): WW_CELL_AIR_DENSITY=<x> scales the air's density (bungo's live fog slider).
// MODULES1 round 4 F1b: it multiplies the FINAL medium, once, after the ground layer is derived (vaKeepStreet
// renormalised an early pin back to the game's anchor density, so the slider barely moved the street).
float vaDensPin()
{
	WW_SWITCH_STATIC( float, densPin, wwEnvIsSet( "WW_CELL_AIR_DENSITY" ) ? wwEnv( "WW_CELL_AIR_DENSITY" ).toFloat() : 1.0f );
	return densPin;
}
bool vaDensPinEarly()
{
	WW_SWITCH_STATIC( bool, early, wwEnvStr( "WW_CELL_AIR_DENSITY_RED" ) == QLatin1String( "early" ) );
	return early;
}

VaMedium vaFit( const float K[6][4], bool wrong, bool farFit, float apPerUnit = 0.0f )
{
	VaMedium m;
	m.dFull = ( 1.0f + K[0][2] ) / K[0][0];
	const float mx = std::min( std::max( K[2][3], 0.0f ), 0.99f );
	const float tauMax = mx > 0.0f ? -std::log( 1.0f - mx ) : 0.0f;
	const float sFar = m.dFull > 0.0f ? tauMax / m.dFull : 0.0f;
	const float k5y = K[5][1], k5w = K[5][3], top = K[3][3];
	if ( k5y > 1e-9f && top > 0.0f && top < 1.0f ) {
		const float z0 = k5w / k5y, z1 = ( 1.0f + k5w ) / k5y;
		m.zb = z0;
		m.invH = -std::log( std::max( top, 1e-3f ) ) / std::max( z1 - z0, 1e-3f );
		m.band = true;
	}
	double num = 0.0, den = 0.0;
	const double zLow = m.band ? double( m.zb ) - 10.0 : 0.0;
	const double knee = ( 0.75 + K[0][2] ) / K[0][0];	// past it the game's own end ramp to 1 (clampT), not the air
	for ( int i = 0; i < 64; i++ ) {
		const double d = 500.0 * std::pow( 10.0, i / 63.0 );
		if ( d > knee && i > 0 )
			break;
		const double a = std::min( std::max( vaGameAlpha( K, d, zLow ), 0.0 ), std::max( double( mx ), 1e-4 ) );
		num += d * -std::log( 1.0 - a );
		den += d * d;
	}
	const float sStreet = den > 0.0 ? float( num / den ) : 0.0f;
	m.sigma0 = farFit ? sFar : ( knee <= 5000.0 ? sStreet : std::max( sFar, sStreet ) );	// curve ends in the street range: street alone
	/* SHAFTS1b (bungo's c3 haze): with the aerial perspective drawn, the sky's medium already holds the haze rung taken
	 * from this same fog record (atmosphere.cpp hazeFromFog), apPerUnit its ground extinction. The far-end floor is
	 * the sky's then (the air past the street is its), and the air keeps only the street fit's share above the sky's:
	 * one count of the record's haze, not the air's on top of the sky's. Red apstack: today's fit. */
	/* lane AIRPERF1 A7 (bungo 11-11, CommonwealthFoggy at Goodneighbor h22 far too thin): the surfaces take the MIN of
	 * the two transmittances (atmo_apfog.glsl: the air keeps only the share the sky's air has not taken, and its
	 * light is scaled to that share). Taking the sky's haze off the fit as well counted it out twice: the eye saw
	 * max(street - sky, sky), not the record's street, and wherever the sky's haze was half the street fit or more
	 * (Foggy: 19.5 /km fitted, 9.8 /km in the sky from the 400 m visibility) the air's own light (lamps, shafts) was
	 * scaled to nothing. Now the air keeps the record's whole street fit and the min alone counts the haze once; the
	 * far-end floor stays the sky's. One rule for every weather: a clear one changes by its thin sky haze only
	 * (0.11 /km) and never passes its record's street fit. Offline: notes/modules1/airperf1/tools/a7_fit_twin.py.
	 * Red WW_CELL_AIR_FIT_RED=apcut (live): the cut, as before. */
	m.sStreet = sStreet;
	m.apShare = farFit ? 0.0f : apPerUnit;
	if ( apPerUnit > 0.0f && !farFit ) {
		m.apCut = vaFitCutRed();
		m.sigma0 = m.apCut ? std::max( sStreet - apPerUnit, 0.0f ) : sStreet;
	}
	m.farD = m.dFull;
	if ( m.sigma0 > sFar && m.sigma0 > 0.0f )
		m.farD = std::min( m.dFull, tauMax / m.sigma0 );
	if ( wrong ) {
		m.sigma0 *= 2.0f;
		m.invH = 0.0f;
		m.band = false;
	}
	// red WW_CELL_AIR_DENSITY_RED=early: the pin scales the fit here, so the derived layer's visibility reads it
	if ( vaDensPinEarly() && vaDensPin() > 0.0f )
		m.sigma0 *= vaDensPin();
	return m;
}

/* THE GROUND LAYER (bungo 10-14). The density is one height law everywhere, so mountains and the far LOD kilometres
 * away get the same air as the street, with no seam and a closed-form column (cell_volair.frag airCol):
 *   rho(z) = (1 - w) B(z; zb, Hb) + w B(z; zn, Hn) + s B(z; zg, Hg),   B(z; z0, H) = min(1, exp(-(z - z0) / H))
 * zb, Hb the records' far band (vaFit); zn, Hn their near band, w its share; s, Hg the ground layer a .recx file
 * gives (groundFog: strength, thickness), anchored at the near band's middle (else the frame's ground, 0). With no
 * file the layer is the records' alone (s = 0); w = s = 0 draws exactly the far-band medium. */
struct VaLayer
{
	float w = 0.0f, zn = 0.0f, invHn = 0.0f;	// the near band's share, its base, 1 / its scale height
	float s = 0.0f, zg = 0.0f, invHg = 0.0f;	// the ground layer: strength (x sigma0), anchor, 1 / thickness
	QString recx = QStringLiteral( "none" );	// the census: rung:file of the entry applied, or why none
	QString conflict;	// "conflict: <losers>" (one provider claimed it twice) or "overrides: <losers>", "" when alone
	bool derived = false;	// FOGHEIGHT1: the layer came from the record (vaDerived): the caller keeps the street density
	bool physKey = false, phys = false;	// AIRPERF1 A8: the entry's physicalWeather switch as written; as applied (red wthr: off)
	QString noiseLink;		// MODULES1 part 19: the entry's groundFog "noiseTexture" ("": the shipped default)
	QStringList noiseRoots;	// the .recx roots it resolves under ("": the shipped files' only)
};

double vaB( double z, double z0, double invH )
{
	return invH > 0.0 ? std::min( 1.0, std::exp( -( z - z0 ) * invH ) ) : 1.0;
}

/* the near band's share w: the records' fog is the near band close to the eye and the far band far off (wwFogEval's
 * hb); the air has one density for every distance, so w is the share that fits the game's alpha best over the whole
 * curve (48 log-spaced distances from 500 units to its end ramp) at 24 heights across both bands and a quarter of
 * their span past them, sigma0 held; least squares on alpha, w on a grid of 1/50. 0 when the bands are the same. */
void vaNearShare( const float K[6][4], const VaMedium & M, VaLayer & L )
{
	const float k5x = K[5][0], k5z = K[5][2], top = K[3][3];
	if ( !M.band || !( k5x > 1e-9f ) || !( M.sigma0 > 0.0f ) || !( top > 0.0f && top < 1.0f ) )
		return;
	const float n0 = k5z / k5x, n1 = ( 1.0f + k5z ) / k5x;
	L.zn = n0;
	L.invHn = -std::log( std::max( top, 1e-3f ) ) / std::max( n1 - n0, 1e-3f );
	if ( std::fabs( L.zn - M.zb ) < 0.5f && std::fabs( L.invHn - M.invH ) <= 1e-4f * M.invH )
		return;
	static float lastK[24] = {};
	static float lastW = 0.0f, lastS = 0.0f;	// AIRPERF1 A7: the share is fitted with sigma0 held, so it is keyed on it too
	static bool have = false;
	if ( have && lastS == M.sigma0 && std::equal( &K[0][0], &K[0][0] + 24, lastK ) ) {
		L.w = lastW;
		return;
	}
	const double b1 = M.zb - std::log( std::max( double( top ), 1e-3 ) ) / M.invH;
	const double lo = std::min( double( n0 ), double( M.zb ) ), hi = std::max( double( n1 ), b1 );
	const double span = std::max( hi - lo, 1.0 );
	const double mx = std::min( std::max( double( K[2][3] ), 1e-4 ), 0.99 );
	const double knee = ( 0.75 + K[0][2] ) / K[0][0];
	const double dEnd = std::max( std::min( knee, double( M.dFull ) ), 600.0 );
	double game[24][48];
	double zs[24], ds[48];
	for ( int j = 0; j < 24; j++ )
		zs[j] = lo - 0.25 * span + 1.5 * span * j / 23.0;
	for ( int i = 0; i < 48; i++ )
		ds[i] = 500.0 * std::pow( dEnd / 500.0, i / 47.0 );
	for ( int j = 0; j < 24; j++ )
		for ( int i = 0; i < 48; i++ )
			game[j][i] = std::min( std::max( vaGameAlpha( K, ds[i], zs[j] ), 0.0 ), mx );
	double bestE = -1.0;
	for ( int k = 0; k <= 50; k++ ) {
		const double w = k / 50.0;
		double e = 0.0;
		for ( int j = 0; j < 24; j++ ) {
			const double rho = ( 1.0 - w ) * vaB( zs[j], M.zb, M.invH ) + w * vaB( zs[j], n0, L.invHn );
			for ( int i = 0; i < 48; i++ ) {
				const double a = std::min( 1.0 - std::exp( -double( M.sigma0 ) * rho * ds[i] ), mx ) - game[j][i];
				e += a * a;
			}
		}
		if ( bestE < 0.0 || e < bestE - 1e-12 ) {
			bestE = e;
			L.w = float( w );
		}
	}
	std::copy( &K[0][0], &K[0][0] + 24, lastK );
	lastW = L.w;
	lastS = M.sigma0;
	have = true;
}

/* one groundFog value at the hour: the block's own, or, when its "hours" object keys the value ("6": {"strength":
 * 5}), linear between the keyed hours around the clock (one key: that value all day) */
double vaRecxValue( const QJsonObject & g, const QString & key, double hour, double def )
{
	const double base = g.value( key ).toDouble( def );
	const QJsonObject hrs = g.value( QStringLiteral( "hours" ) ).toObject();
	std::vector<std::pair<double, double>> keys;
	for ( auto it = hrs.begin(); it != hrs.end(); ++it ) {
		bool ok = false;
		const double h = it.key().toDouble( &ok );
		const QJsonValue v = it.value().toObject().value( key );
		if ( ok && v.isDouble() )
			keys.emplace_back( std::fmod( std::fmod( h, 24.0 ) + 24.0, 24.0 ), v.toDouble() );
	}
	if ( keys.empty() )
		return base;
	std::sort( keys.begin(), keys.end() );
	if ( keys.size() == 1 )
		return keys[0].second;
	hour = std::fmod( std::fmod( hour, 24.0 ) + 24.0, 24.0 );
	for ( size_t i = 0; i < keys.size(); i++ ) {
		const auto & a = keys[i];
		const auto & b = keys[( i + 1 ) % keys.size()];
		double span = b.first - a.first, t = hour - a.first;
		if ( span <= 0.0 )
			span += 24.0;
		if ( t < 0.0 )
			t += 24.0;
		if ( t <= span )
			return a.second + ( b.second - a.second ) * ( t / span );
	}
	return base;
}

/* the census, once per load order (stderr): every loaded weather, the file and rung its groundFog comes from, or
 * none; then the count matched */
void vaRecxCensus( const QStringList & files, const QString & dataDir )
{
	static QString said;
	const QString key = files.join( QLatin1Char( ';' ) ) + QLatin1Char( '|' ) + dataDir;
	if ( key == said )
		return;
	said = key;
	const QStringList roots = wwRecxRoots( files, dataDir );
	const QVector<WwWeatherEntry> all = wwLookdevWeathers();
	int matched = 0;
	for ( const WwWeatherEntry & e : all ) {
		const quint32 lid = ( e.formID >> 24 ) == 0xFEu ? ( e.formID & 0xFFFu ) : ( e.formID & 0xFFFFFFu );
		const WwRecxHit h = wwRecxFind( roots, files, QStringLiteral( "Weathers" ), QStringLiteral( "weather" ), e.ownerFile, lid,
			e.edid, QStringLiteral( "groundFog" ) );
		matched += h.ok ? 1 : 0;
		std::fprintf( stderr, "recx census: %s %s|0x%08X -> %s\n", qPrintable( e.edid ), qPrintable( e.ownerFile ), lid,
			h.ok ? qPrintable( h.rung + QLatin1Char( ':' ) + h.file ) : "none" );
	}
	std::fprintf( stderr, "recx census: %d weathers, %d matched, roots %s\n", int( all.size() ), matched,
		qPrintable( roots.join( QLatin1Char( ';' ) ) ) );
}

// how far the ground layer has burnt off at this hour, 0..1 (GAPLOOK1 FOGEXTRAS; red noon: burnt at every hour)
double vaBurnt( double hour )
{
	unsigned char tn[4];
	wwLookdevClimateTnam( tn );
	const bool red = wwEnvStr( "WW_CELL_AIR_BURNOFF_RED" ) == QLatin1String( "noon" );
	const double rise = ( tn[0] + tn[1] ) / 12.0, set = tn[3] / 6.0 + 1.0;
	auto smooth = []( double x ) { x = std::clamp( x, 0.0, 1.0 ); return x * x * ( 3.0 - 2.0 * x ); };
	return red ? 1.0 : smooth( ( hour - rise ) / 3.5 ) * ( 1.0 - smooth( ( hour - set ) / 2.0 ) );
}

// lane FOGHEIGHT1: with no groundFog entry, a layer from the weather's own street fog (formula + sources:
// notes/fogheight1/RESULTS.md). V = 3 / sigma0 (Koschmieder); fog (V < 1 km) puts 85 % of the street air in a
// 60 m layer, haze (V > 5 km) 50 % in 1.2 km; vaKeepStreet then keeps the game's density at the anchor.
void vaDerived( const VaMedium & M, const QString & why, VaLayer & L )
{
	L.recx = why;
	if ( !wwLookOn( WwLook::GroundFogDerived ) || !( M.sigma0 > 0.0f ) )
		return;
	if ( wwEnvStr( "WW_CELL_AIR_GROUND_DERIVED_RED" ) == QLatin1String( "drop" ) ) {	// red: the layer dropped
		L.recx += QStringLiteral( " derived(red drop)" );
		return;
	}
	const double upm = double( kUnitsPerKm ) / 1000.0;
	const double vis = 3.0 / ( double( M.sigma0 ) * upm );	// metres
	double t = std::clamp( ( std::log( vis ) - std::log( 1000.0 ) ) / ( std::log( 5000.0 ) - std::log( 1000.0 ) ), 0.0, 1.0 );
	t = t * t * ( 3.0 - 2.0 * t );
	const double share = 0.85 + ( 0.5 - 0.85 ) * t;
	const double thickM = std::exp( std::log( 60.0 ) + ( std::log( 1200.0 ) - std::log( 60.0 ) ) * t );
	double str = share / ( 1.0 - share ), thick = thickM * upm;
	const double burnt = wwLookOn( WwLook::GroundBurnOff ) ? vaBurnt( wwLookdevHour() ) : 0.0;
	str *= 1.0 - burnt;
	thick *= 1.0 - 0.75 * burnt;
	L.derived = true;
	L.s = float( str );
	L.invHg = float( 1.0 / thick );
	L.recx = QStringLiteral( "derived(V %1 m share %2 thickness %3 m strength %4 burn-off %5) %6" )
		.arg( vis, 0, 'f', 0 ).arg( share, 0, 'f', 3 ).arg( thick / upm, 0, 'f', 0 ).arg( str, 0, 'f', 3 )
		.arg( burnt, 0, 'f', 2 ).arg( why );
}

// a ground layer keeps the game's density at its anchor: sigma0 x rho(zg) is what it was without the layer.
// MODULES1 R5A-2 (bungo b60 11-10, Memory Den street fog much thicker than 10-31): a FILE layer (Fusion Shaders'
// CommonwealthFoggy.recx, 61 m x3) stacked on the game's fitted density, so the street took 1 + s = 4x the game's
// Foggy night fog; on 10-31 the older 11 m file gave way to the derived layer, which kept it (1.00x). The file now
// shapes the layer (thickness, strength = ground over aloft) and the game's fog sets the street. Red
// WW_CELL_AIR_STREET_RED=stack: a file layer adds on top. Census: recx=... street=kept|stack.
void vaKeepStreet( VaMedium & M, VaLayer & G )
{
	auto b = []( float z, float z0, float ih ) { return ih > 0.0f ? std::min( 1.0f, std::exp( -( z - z0 ) * ih ) ) : 1.0f; };
	const float rb = ( 1.0f - G.w ) * b( G.zg, M.zb, M.invH ) + G.w * b( G.zg, G.zn, G.invHn );
	if ( !( G.s > 0.0f ) || !( G.invHg > 0.0f ) )
		return;
	// lane AIRPERF1 A8: under the entry's physicalWeather switch the file's layer is ADDED (the spec's "added on top":
	// strength is no longer divided back out of the street); airrecxfit.h layerBaseFactor
	const bool onTop = !G.derived && G.phys;
	const bool stack = !G.derived && wwEnvStr( "WW_CELL_AIR_STREET_RED" ) == QLatin1String( "stack" );
	M.sigma0 *= airrecx::layerBaseFactor( rb, G.s, onTop || stack );
	G.recx += onTop ? QStringLiteral( " street=ontop" ) : stack ? QStringLiteral( " street=stack" ) : QStringLiteral( " street=kept" );
}

// the ground layer of the Lookdev weather from its .recx entry (recx.h); red nosidecar: the files ignored
void vaGround( const float K[6][4], const VaMedium & M, bool interior, bool ignoreFiles, VaLayer & L )
{
	const float k5x = K[5][0];
	L.zg = k5x > 1e-9f ? ( 0.5f + K[5][2] ) / k5x : 0.0f;
	if ( interior ) {
		L.recx = QStringLiteral( "none(interior)" );
		return;
	}
	if ( ignoreFiles ) {
		vaDerived( M, QStringLiteral( "none(red nosidecar)" ), L );
		return;
	}
	quint32 formID = 0;
	QString edid, owner, dataDir;
	QStringList files;
	if ( !wwLookdevWeatherId( formID, edid, owner, files, dataDir ) ) {
		L.recx = QStringLiteral( "none(no weather)" );
		return;
	}
	const quint32 localId = ( formID >> 24 ) == 0xFEu ? ( formID & 0xFFFu ) : ( formID & 0xFFFFFFu );
	vaRecxCensus( files, dataDir );
	L.noiseRoots = wwRecxRoots( files, dataDir );
	const WwRecxHit hit = wwRecxFind( L.noiseRoots, files, QStringLiteral( "Weathers" ), QStringLiteral( "weather" ),
		owner, localId, edid, QStringLiteral( "groundFog" ) );
	if ( !hit.ok ) {
		vaDerived( M, QStringLiteral( "none(no entry for %1|0x%2 %3)" ).arg( owner ).arg( localId, 8, 16, QLatin1Char( '0' ) ).arg( edid ), L );
		return;
	}
	L.recx = hit.rung + QLatin1Char( ':' ) + hit.file.section( QLatin1Char( '/' ), -3 );
	L.physKey = wwRecxPhysicalWeather( hit.entry );	// AIRPERF1 A8: the switch of the entry the layer came from
	L.phys = L.physKey && !vaFitWthrRed();
	if ( !hit.overridden.isEmpty() )
		L.conflict = QStringLiteral( "%1 %2" ).arg( hit.conflict ? QStringLiteral( "conflict:" ) : QStringLiteral( "overrides:" ),
			hit.overridden.join( QStringLiteral( ", " ) ) );
	const QJsonObject g = hit.block;
	// MODULES1 part 19: "noiseTexture" (any case) links the lumps' texture; a block with only that keeps the derived layer
	bool layerKeys = false;
	for ( auto it = g.begin(); it != g.end(); ++it ) {
		if ( it.key().compare( QStringLiteral( "noiseTexture" ), Qt::CaseInsensitive ) == 0 )
			L.noiseLink = it.value().toString().trimmed();
		else if ( it.key() == QStringLiteral( "thickness" ) || it.key() == QStringLiteral( "strength" ) || it.key() == QStringLiteral( "hours" ) )
			layerKeys = true;
	}
	if ( !layerKeys ) {
		const QString rung = L.recx;
		vaDerived( M, rung + QStringLiteral( "(noiseTexture only)" ), L );
		return;
	}
	const double hour = wwLookdevHour();
	// lane MODULES1 round 4 (bungo ".recx owns weather"): an authored groundFog field always wins; the weather's derived
	// layer only fills a field the file leaves out. Red WW_CELL_AIR_RECX_RED=derivedwins: FOGHEIGHT2's law (a file
	// thinner than the derived layer gives way to it whole; a missing field reads 0).
	const bool derivedWins = wwEnvStr( "WW_CELL_AIR_RECX_RED" ) == QLatin1String( "derivedwins" );
	double thick = vaRecxValue( g, QStringLiteral( "thickness" ), hour, -1.0 );
	double str = vaRecxValue( g, QStringLiteral( "strength" ), hour, -1.0 );
	const bool fileThick = thick >= 0.0, fileStr = str >= 0.0;
	QString srcThick = QLatin1String( fileThick ? "file" : "none" ), srcStr = QLatin1String( fileStr ? "file" : "none" );
	if ( !derivedWins && ( !fileThick || !fileStr ) ) {
		VaLayer D;
		D.zg = L.zg;
		vaDerived( M, QString(), D );
		if ( D.derived && D.invHg > 0.0f ) {
			if ( !fileThick ) {
				thick = 1.0 / double( D.invHg );
				srcThick = QStringLiteral( "derived" );
			}
			if ( !fileStr ) {
				str = double( D.s );
				srcStr = QStringLiteral( "derived" );
			}
		}
	}
	thick = std::max( thick, 0.0 );
	str = std::max( str, 0.0 );
	const QString srcNote = QStringLiteral( "(thickness=%1 strength=%2)" ).arg( srcThick, srcStr );
	if ( !( thick > 0.0 ) || !( str > 0.0 ) || !( M.sigma0 > 0.0f ) ) {
		L.recx += QStringLiteral( "(thickness %1 strength %2: no layer)" ).arg( thick ).arg( str ) + srcNote;
		return;
	}
	L.s = float( str );
	L.invHg = float( 1.0 / thick );
	// lane GAPLOOK1 (FOGEXTRAS): a file without hour keys burns off after sunrise (notes/fog-layer-and-fogmap-research.md
	// section 0: gone 2-5 h after sunrise, the top coming down; pooling again from about 1 h after sunset)
	if ( wwLookOn( WwLook::GroundBurnOff ) && g.value( QStringLiteral( "hours" ) ).toObject().isEmpty() ) {
		const double burnt = vaBurnt( hour );
		// a derived field already carries the derived law's own burn-off
		if ( fileStr || derivedWins )
			L.s = float( str * ( 1.0 - burnt ) );
		if ( fileThick || derivedWins )
			L.invHg = float( 1.0 / ( thick * ( 1.0 - 0.75 * burnt ) ) );
		L.recx += QStringLiteral( "(burn-off %1)" ).arg( burnt, 0, 'f', 2 );
	}
	L.recx += srcNote;
	// lane FOGHEIGHT2 (bungo 10-27 "the fog is uniform everywhere"): the FO4CS groundFog files shipped for every vanilla
	// weather are a 4-12 m skin, so with them the air above the street stayed flat. A file layer THINNER than the
	// weather's derived layer now gives way to it (the derived law keeps the game's street density); a file that asks
	// for a layer at least as thick (a weather mod's own fog) still wins. Red WW_CELL_AIR_GROUND_DERIVED_RED=filewins:
	// any file wins (FOGHEIGHT1's precedence).
	// Round 4: only under the derivedwins red.
	if ( derivedWins && wwEnvStr( "WW_CELL_AIR_GROUND_DERIVED_RED" ) != QLatin1String( "filewins" ) && L.invHg > 0.0f ) {
		VaLayer D;
		D.zg = L.zg;
		vaDerived( M, QString(), D );
		if ( D.derived && D.invHg > 0.0f && D.invHg < L.invHg ) {
			const double upm = double( kUnitsPerKm ) / 1000.0;
			const double fileM = 1.0 / ( double( L.invHg ) * upm ), derM = 1.0 / ( double( D.invHg ) * upm );
			L.recx = D.recx.trimmed() + QStringLiteral( " over a thinner file (%1 m < %2 m) %3" )
				.arg( fileM, 0, 'f', 1 ).arg( derM, 0, 'f', 0 ).arg( L.recx );
			L.s = D.s;
			L.invHg = D.invHg;
			L.derived = true;
		}
	}
}

}	// namespace

/* lane FOGLEAK1: WW_CELL_FOGLEAK=1 compiles the leak fix into the programs (glcontext.cpp Shader::load injects the
 * define): the air's env share from the ray-traced volume, its sun gated by the volume's sky visibility past the
 * cascades, the placed lights through the volume's depth, the far grid's tail shadowed. Off (the default until bungo
 * looks): not a line of it compiled. Read at each shader load: a launch key (a set needs a shader reload) */
/* lane MUSGI1 round 4 (bungo 11-03, the white veil under the Museum roof): compiled by default now, and LIVE only in a
 * sunlit interior; everywhere else every fix's red bit is set (vaLeakBits), so the old path runs in the same program.
 * A sunlit interior's air without it took the weather's full DALC cube at every froxel (the RT GI never reached the
 * air): a flat sky-lit veil under the roof. WW_CELL_FOGLEAK=1 = live everywhere, as before; =0 = not compiled (the old
 * programs); red WW_CELL_AIR_INTLEAK_RED=1 = a sunlit interior's air as before (the flat DALC) */
bool wwFogLeakShaderDefine()
{
	return wwEnv( "WW_CELL_FOGLEAK" ).trimmed() != "0";
}

namespace {
int vaLeakBits( const WwCellLighting * L, int leakRed )
{
	if ( wwEnv( "WW_CELL_FOGLEAK" ).trimmed() == "1" )
		return leakRed;
	const bool live = L && L->interior && wwCellAsOutdoor( L ) && wwEnv( "WW_CELL_AIR_INTLEAK_RED" ).trimmed() != "1";
	return live ? leakRed : ( leakRed | 1 | 2 | 4 | 8 | 16 );
}

// MODULES1 10b-3: the env strata's read-back at the cards cellfxlit.cpp names (wwVolAirEnvProbeSet / Say)
struct VaEnvProbe
{
	int n = 0;
	bool dirty = false, held = false, cardOn = false;
	float world[3][3] = {};
	int state[3] = { 0, 0, 0 };	// 0 not read yet, 1 outside the air's grid, 2 read, 3 read: no walk stored there
	int cell[3][3] = {};
	float fade[3] = {}, r[3] = {};
};
VaEnvProbe & vaEnvProbe()
{
	static VaEnvProbe p;
	return p;
}
int vpFxSoftSeen = 0;	// the volumetric cards set up since the last ask: 1 one with the soft fade on, 2 one with it off
}	// namespace

// lane AIRBOUNCE1: the lamps' floor bounce in the air (src/gl/glcontext.cpp injects WW_CELL_AIR_BOUNCE; read per load)
bool wwAirBounceShaderDefine()
{
	return wwEnv( "WW_CELL_AIR_BOUNCE_LAMPS" ).trimmed() == "1";
}

/* lane DARKAIR1: the air's sky visibility (cell_volair.frag airSkyView) is compiled into the program by default
 * (DARKAIR2, bungo 11-03); WW_CELL_AIR_SKYVIEW=0 leaves not a line of it compiled, and the red WW_CELL_AIR_RED=openenv
 * keeps the flat ambient at run time. Read at each shader load, like WW_CELL_FOGLEAK */
bool wwAirSkyViewShaderDefine()
{
	return wwEnv( "WW_CELL_AIR_SKYVIEW" ).trimmed() != "0";
}

bool wwVolAirWantsSettle()
{
	VaState & s = vs();
	if ( !s.temporal || wwHarnessRun() || s.settleLeft <= 0 )
		return false;
	s.settleLeft--;
	s.settlePending = true;
	return true;
}

bool wwVolAirOn()
{
	return vs().on;
}

// lane FOGGI1: the sun gate (cell_volair.frag airSunGate) unless WW_CELL_FOGGI_RED carries "sun"
static bool foggiSunRed()
{
	for ( const QString & t : wwEnvStr( "WW_CELL_FOGGI_RED" ).split( QLatin1Char( ',' ) ) )
		if ( t.trimmed() == QLatin1String( "sun" ) )
			return true;
	return false;
}

bool wwVolAirSunGateWanted()
{
	return vs().on && !foggiSunRed();
}

void wwCellVolAirSetPath( int frame )
{
	if ( frame < 0 && vaPathFrame >= 0 )
		vaPathGen++;
	vaPathFrame = frame;
}

void wwVolAirSetOn( bool on )
{
	VaState & s = vs();
	if ( s.pinned )
		return;
	s.on = on;
	QSettings().setValue( QStringLiteral( "WW/VolAir" ), on );
}

int wwVolAirFarTier()
{
	return vs().farTier;
}

void wwVolAirSetFarTier( int tier )
{
	VaState & s = vs();
	if ( s.farPinned )
		return;
	s.farTier = std::clamp( tier, 0, 4 );
	QSettings().setValue( QStringLiteral( "WW/VolAirFar" ), s.farTier );
}

bool wwVolAirDriftOn()
{
	return vd().on;
}

void wwVolAirSetDriftOn( bool on )
{
	VaDrift & d = vd();
	if ( d.pinned )
		return;
	d.on = on;
	QSettings().setValue( QStringLiteral( "WW/VolAirDrift" ), on );
}

bool wwVolAirWantsRepaint()
{
	VaDrift & d = vd();
	const bool want = d.moving && vs().on && d.on && !d.timePinned && wwCellClockLive();
	d.moving = false;
	return want;
}

QString wwVolAirSummary()
{
	return QStringLiteral( "volair=" ) + vs().last;
}

// the air's state on stderr whenever it changes (a shot's notes say whether the air was drawn, and why not)
static void vaEcho()
{
	static QString said;
	const VaState & s = vs();
	const QString now = QStringLiteral( "volair=%1 fogblend=%2 tricubic=%3" ).arg( s.last ).arg( s.fogBlend ).arg( s.tricubic );
	/* lane PERF1: said again only when more than the frame's own timings changed (buildms, ms): a line to a redirected
	 * stderr every frame stalled the frame ~280 ms (measured). Red echoall: every frame, as before. */
	static const QRegularExpression timings( QStringLiteral( " (buildms|ms)=[-0-9.]+" ) );
	QString key = now;
	key.remove( timings );
	if ( key != said || ( s.red & 8388608 ) ) {
		said = key;
		std::fprintf( stderr, "cell air: %s\n", qPrintable( now ) );
	}
}

static void vaPassInner( Scene * scene, bool run );

/* lane FIX1101A (moon, LATE ITEM 24d(2)): the medium the last air pass drew with, for the sky's disc gain
 * (gl/moonlight.h discAirGain): stale after a second without a pass (the air off) */
struct VaPub
{
	float med[4] = {}, layer[4] = {}, ground[2] = {};
	QElapsedTimer t;
};

static VaPub & vaPub()
{
	static VaPub p;
	return p;
}

/* MODULES1 10c: red WW_CELL_AIR_THINSRC_RED=1: a column too thin for the volume's T gives its tail no light, as before
 * (lookdev_fog.glsl wwAirThinJ, volAirFlags 32768) */
static bool vaThinSrcRed()
{
	WW_SWITCH_STATIC( bool, red, wwEnv( "WW_CELL_AIR_THINSRC_RED" ).trimmed() == "1" );
	return red;
}

/* MODULES1 G3 (bungo 11-09 items 6, 10e: the lit fog far brighter than the sunlit land beside it): the ground layer
 * took the sun out of the surfaces' direct beam (flag 128) and nothing gave it back, so under its column the land kept
 * a few percent of the sun while the air over it stayed fully lit. What the column scatters forward now reaches the
 * surfaces as soft light (lookdev_fog.glsl wwVolAirSunTD). The air's phase g rides in volAirGround.w as 1 + g.
 * Red WW_CELL_AIR_SUNDIF_RED=1: 0 there, the direct beam alone, as before */
static bool vaSunDifRed()
{
	WW_SWITCH_STATIC( bool, red, wwEnv( "WW_CELL_AIR_SUNDIF_RED" ).trimmed() == "1" );
	return red;
}

// wwVolAirSunTD's soft share on the CPU (delta-Eddington + the low-sun divisor; notes/modules1/tools/g3_sundif_mc.py)
static double vaSunDif( double tau, double mu, double g )
{
	const double gp = g / ( 1.0 + g ), tp = ( 1.0 - g * g ) * tau, g1 = 0.75 * ( 1.0 - gp ), td = std::exp( -tau / mu );
	double tt = 1.0 - ( g1 * tp + ( 0.25 * ( 2.0 - 3.0 * gp * mu ) - g1 * mu ) * ( 1.0 - std::exp( -tp / mu ) ) ) / ( 1.0 + g1 * tp );
	tt /= 1.0 + 0.035 * std::max( g, 0.0 ) * ( 1.0 / mu - 1.0 ) * ( 1.0 - td );
	return std::max( tt - td, 0.0 );
}

// MODULES1 M12 (G4b, G5): lookdev_fog.glsl wwAirColOne on the CPU, for the column line (vaColumnEcho)
static double vaColOne( double lo, double hi, double z0, double invH )
{
	if ( hi <= lo )
		return 0.0;
	if ( invH <= 0.0 )
		return hi - lo;
	const double below = std::max( std::min( hi, z0 ) - lo, 0.0 );
	const double a = std::max( lo, z0 );
	if ( hi <= a )
		return below;
	const double w = hi - a, u = w * invH;
	const double e1 = u < 1e-3 ? 1.0 - u * ( 0.5 - u / 6.0 ) : ( 1.0 - std::exp( -u ) ) / u;
	return below + std::exp( -( a - z0 ) * invH ) * w * e1;
}

/* MODULES1 M12 (G4b, G5; bungo 11-09 items 6, 23:22): the air's height profile and the sun through it, said when the
 * medium changes (a weather change): the band's base and scale height, the top and its falloff, the ground layer's anchor,
 * thickness and strength, whether the layer follows the terrain grid (FOGTERRAIN2) or one height; the optical depth
 * straight up from the ground anchor (the shipped sun's: the ground layer alone, flag 128; the whole band beside it) and
 * the direct sun's transmittance exp(-tau / mu) at sun heights mu 1, 0.5, 0.2, 0.05 (lookdev_fog.glsl wwVolAirSunT);
 * the band's optical depth along the horizon over 1 km at the anchor (70028 units). Telemetry only. */
static void vaColumnEcho( const float med[4], const float layer[4], const float ground[4], bool terr, bool sunColumn )
{
	static float said[13] = { -1.0f };
	const float key[13] = { med[0], med[1], med[2], med[3], layer[0], layer[1], layer[2], layer[3], ground[0], ground[1],
		ground[2], terr ? 1.0f : 0.0f, sunColumn ? 1.0f : 0.0f };
	bool same = true;
	for ( int i = 0; i < 13; i++ )
		same = same && std::fabs( key[i] - said[i] ) <= 1e-4f * std::max( 1.0f, std::fabs( key[i] ) );
	if ( same || !( med[0] > 0.0f ) )
		return;
	std::copy( key, key + 13, said );
	const double s0 = med[0], zb = med[1], invH = med[2], top = med[3], zg = ground[0];
	const double end = ground[2] > 0.0f ? top + 16.0 / double( ground[2] ) : top;
	const double tauLayer = layer[3] > 0.0f ? s0 * double( layer[3] ) * vaColOne( zg, top, zg, double( ground[1] ) ) : 0.0;
	const double tauBand = s0 * vaColOne( zg, end, zb, invH );
	const double tauSun = sunColumn ? tauBand : tauLayer;
	const double rhoG = std::min( 1.0, std::exp( -( zg - zb ) * invH ) );
	std::fprintf( stderr, "air column: base %.0f scale height %.0f top %.0f (falloff %.0f), ground layer at %.0f thick %.0f "
		"strength %.3f near share %.3f (%s) | tau up: sun's %.4f (%s), whole band %.4f | sun T at mu 1 %.3f, 0.5 %.3f, "
		"0.2 %.3f, 0.05 %.3f | band tau along the horizon per km at the anchor %.3f\n", zb, invH > 0.0 ? 1.0 / invH : 0.0, top,
		ground[2] > 0.0f ? 1.0 / double( ground[2] ) : 0.0, zg, ground[1] > 0.0f ? 1.0 / double( ground[1] ) : 0.0,
		double( layer[3] ), double( layer[0] ), terr ? "follows the terrain grid" : "one height", tauSun,
		sunColumn ? "the whole column, red suncolumn" : "the ground layer", tauBand, std::exp( -tauSun ),
		std::exp( -tauSun / 0.5 ), std::exp( -tauSun / 0.2 ), std::exp( -tauSun / 0.05 ), s0 * rhoG * 70028.0 );
	/* MODULES1 G3: the soft share of the sun under that column, and the land vs the lit air for the same sun (sun 30
	 * degrees up, per unit of the sun's light): a level land of albedo 0.18 with and without the soft share, the air
	 * clear of the layer scattering once (pi x HG(g), single lobe) to the side and toward the sun */
	const bool difOn = ground[3] > 0.0f;
	const double gPh = difOn ? double( ground[3] ) - 1.0 : 0.0, mu = 0.5, td = std::exp( -tauSun / mu );
	auto dif = [&]( double m ) { return difOn ? vaSunDif( tauSun, m, gPh ) : 0.0; };
	auto hgPi = [&]( double c ) { return ( 1.0 - gPh * gPh ) / ( 4.0 * std::pow( 1.0 + gPh * gPh - 2.0 * gPh * c, 1.5 ) ); };
	const double landNow = 0.18 * mu * ( td + dif( mu ) ), landWas = 0.18 * mu * td;
	const double side = hgPi( 0.0 ), toSun = hgPi( std::sqrt( 1.0 - mu * mu ) );
	std::fprintf( stderr, "air sun soft: %s, phase g %.2f | soft share at mu 1 %.3f, 0.5 %.3f, 0.2 %.3f | sun 30 deg up, per "
		"unit sun: land %.4f (direct only %.4f) | air single scattering side %.3f, toward the sun %.3f | air:land side %.1f "
		"(direct only %.1f)\n", difOn ? "on" : "red WW_CELL_AIR_SUNDIF_RED=1 (the direct beam alone)", gPh, dif( 1.0 ),
		dif( 0.5 ), dif( 0.2 ), landNow, landWas, side, toSun, side / std::max( landNow, 1e-9 ), side / std::max( landWas, 1e-9 ) );
}

// MODULES1 G4: lookdev_fog.glsl wwAirColLaw on the CPU (the ground layer at its one height, not the terrain grid)
static double vaColLaw( double lo, double hi, const float med[4], const float layer[4], const float ground[4] )
{
	const double top = med[3];
	double up = 0.0;
	if ( ground[2] > 0.0f && hi > top ) {	// wwAirRhoLaw at the top x the falloff's column
		double r = med[2] > 0.0f ? std::min( 1.0, std::exp( -( top - med[1] ) * med[2] ) ) : 1.0;
		if ( layer[0] > 0.0f )
			r = ( 1.0 - layer[0] ) * r + layer[0] * ( layer[2] > 0.0f ? std::min( 1.0, std::exp( -( top - layer[1] ) * layer[2] ) ) : 1.0 );
		if ( layer[3] > 0.0f )
			r += layer[3] * ( ground[1] > 0.0f ? std::min( 1.0, std::exp( -( top - ground[0] ) * ground[1] ) ) : 1.0 );
		up = r * vaColOne( std::max( lo, top ), hi, top, ground[2] );
	}
	hi = std::min( hi, top );
	double c = vaColOne( lo, hi, med[1], med[2] );
	if ( layer[0] > 0.0f )
		c = ( 1.0 - layer[0] ) * c + layer[0] * vaColOne( lo, hi, layer[1], layer[2] );
	if ( layer[3] > 0.0f )
		c += layer[3] * vaColOne( lo, hi, ground[0], ground[1] );
	return c + up;
}

/* MODULES1 G4 (bungo 11-09 items 5, 10b, 12: "sky and clouds visible, fog thickness permitting"): what shows of the sky
 * and of the 12 vanilla layers from the camera. The layers draw into the backdrop at the deck, past the air's end; the
 * sky pass (cell_volsky.frag) lays the air over the backdrop as sky x T + the air's light, T = exp(-sigma0 x the
 * column from the camera to the air's end / sin(elevation)) -- the same T for every layer at that elevation, no cover
 * of its own. Said when the medium changes or the camera moves 5 % of the air's height. Telemetry only. */
static void vaSkyEcho( const float med[4], const float layer[4], const float ground[4], float zc )
{
	static float said[6] = { -1.0f };
	static float saidZ = 1e30f;
	const float key[6] = { med[0], med[1], med[2], med[3], layer[3], ground[0] };
	bool same = true;
	for ( int i = 0; i < 6; i++ )
		same = same && std::fabs( key[i] - said[i] ) <= 1e-4f * std::max( 1.0f, std::fabs( key[i] ) );
	const double end = ground[2] > 0.0f ? double( med[3] ) + 16.0 / double( ground[2] ) : double( med[3] );
	const double span = std::max( end - std::min( double( ground[0] ), double( med[1] ) ), 1.0 );
	if ( !( med[0] > 0.0f ) || ( same && std::fabs( double( zc ) - double( saidZ ) ) < 0.05 * span ) )
		return;
	std::copy( key, key + 6, said );
	saidZ = zc;
	const double tau = zc < end ? double( med[0] ) * vaColLaw( zc, end, med, layer, ground ) : 0.0;
	auto T = [&]( double deg ) { return std::exp( -tau / std::sin( deg * 0.017453292519943295 ) ); };
	std::fprintf( stderr, "air sky: camera %+.0f over the ground layer's anchor (%s the top %.0f, end %.0f) | optical depth "
		"straight up %.3f | the sky's and every vanilla cloud layer's T through the air at 90 deg %.3f, 30 %.3f, 10 %.3f, "
		"3 %.4f | sky x T + the air's light (cell_volsky.frag), no cover of its own\n", double( zc ) - double( ground[0] ),
		zc < med[3] ? "under" : zc < end ? "in the falloff over" : "above the end of", double( med[3] ), end, tau, T( 90.0 ),
		T( 30.0 ), T( 10.0 ), T( 3.0 ) );
}

bool wwVolAirMediumNow( float med[4], float layer[4], float ground[2] )
{
	const VaPub & p = vaPub();
	if ( !p.t.isValid() || p.t.elapsed() > 1000 || !( p.med[0] > 0.0f ) )
		return false;
	std::copy( p.med, p.med + 4, med );
	std::copy( p.layer, p.layer + 4, layer );
	std::copy( p.ground, p.ground + 2, ground );
	return true;
}

static int vaFrameSerial = 0;

// lane FOGPERF1: the pass's CPU stage by stage; a mark adds the time since the previous mark to its stage
struct VaCpuMarks
{
	bool on = false;
	qint64 t = 0;
	void start()
	{
		on = PassTime::on();
		if ( on )
			t = PassTime::nowNs();
	}
	void mark( int sub )
	{
		if ( !on )
			return;
		const qint64 n = PassTime::nowNs();
		PassTime::cpuSubAdd( sub, n - t );
		t = n;
	}
};
static VaCpuMarks vaCpu;

int wwVolAirFrameSerial()
{
	return vaFrameSerial;
}

void wwVolAirPass( Scene * scene, bool run )
{
	WW_SWITCH_STATIC( bool, prof, wwEnvInt( "WW_CELL_AIR_PROF" ) == 1 );	// lane PERF1: where the pass's CPU goes
	QElapsedTimer pt;
	pt.start();
	vaFrameSerial++;
	vaCpu.start();
	vaPassInner( scene, run );
	vaCpu.mark( PassTime::CpuAirTail );
	for ( int k : { PassTime::AirPre, PassTime::AirFar, PassTime::AirPost } )
		PassTime::subEnd( k );	// no-ops unless an early return left one open
	const qint64 tInner = pt.nsecsElapsed();
	if ( run || !vs().on )	// MODULES1 M8: the air off is said too (the log kept noon's "Day,Day" phase at 3 AM)
		vaEcho();
	vaCpu.mark( PassTime::CpuAirEcho );
	if ( prof )
		std::fprintf( stderr, "air prof: inner %.3f ms echo %.3f ms\n", double( tInner ) * 1e-6, double( pt.nsecsElapsed() - tInner ) * 1e-6 );
}

/* lane CLOUDLOOK1: the medium's top = the scene's highest point, taken as the highest top of a visible shape's own
 * sphere (the far LOD left out, as Scene::bounds does). The scene's sphere is a union: its top sat a radius over its
 * centre, ~1 km over the ground on a cell set, and the sky's air (cell_volsky, optical depth ~3 up that column) laid a
 * uniform veil over the clouds. Cached per document, shape count and scene sphere. Red spheretop: the union's top. */
static float vaShapesTop( Scene * scene, const BoundSphere & bs )
{
	static const void * doc = nullptr;
	static qsizetype count = -1;
	static float key[4] = {}, top = 0.0f;
	const float k[4] = { bs.center[0], bs.center[1], bs.center[2], bs.radius };
	if ( doc == scene->nifModel && count == scene->shapes.size() && std::equal( k, k + 4, key ) )
		return top;
	doc = scene->nifModel;
	count = scene->shapes.size();
	std::copy( k, k + 4, key );
	float t = -std::numeric_limits<float>::infinity();
	int used = 0;
	for ( Shape * sh : scene->shapes ) {
		if ( !sh || !sh->isVisible() )
			continue;
		bool far = false;
		for ( const Node * n = sh; n && !far; n = n->parentNode() )
			far = n->getName().startsWith( QLatin1String( "FarLOD" ) );
		if ( far )
			continue;
		const BoundSphere b = sh->bounds();
		if ( !( b.radius > 0.0f ) )
			continue;
		t = std::max( t, b.center[2] + b.radius );
		used++;
	}
	const float u = bs.center[2] + bs.radius;
	top = used ? std::min( t, u ) : u;	// never above the union's: it bounds every shape
	// Wave 278: Quantize top to 32-unit steps so animated skeletal meshes don't jitter zTop & spam stderr every frame
	top = std::ceil( top / 32.0f ) * 32.0f;
	static float sLastLoggedTop = -1.0e30f;
	if ( std::fabs( top - sLastLoggedTop ) > 1.0f ) {
		sLastLoggedTop = top;
		qInfo().noquote() << QStringLiteral( "cell air top: %1 (the highest of %2 shapes' spheres; the scene sphere's %3)" )
			.arg( double( top ), 0, 'f', 1 ).arg( used ).arg( double( u ), 0, 'f', 1 );
	}
	return top;
}

/* lane CLOUD6e (RDR2 gap e, Bauer 2019 slide 19): the rain fog under the rain clouds (gl/rainfogmath.h the law,
 * cell_rainfog.glsl the read). rfOn 1 while the loaded weather rains (WTHR MNAM, a change weighs both weathers),
 * outdoors, with CLOUD1's map built (the Cloud Map row). WW_CLOUD_RAINFOG (on unless 0 / off / false / no) and the
 * red WW_CLOUD_RAINFOG_RED=old (today's air) re-read on a set. Returns the echo; key = what the far grid keys on. */
static QString vaRainFog( Scene * scene, NifSkopeOpenGLContext::Program * prog, bool interior, float key[5],
	VaGpu::RainTail & tail )
{
	namespace RF = WwRainFog;
	std::fill( key, key + 5, 0.0f );
	tail = VaGpu::RainTail();
	WW_SWITCH_STATIC( bool, rfSwitch, RF::switchOn( wwEnv( "WW_CLOUD_RAINFOG" ).trimmed().toLower().constData() ) );
	WW_SWITCH_STATIC( bool, rfRed, RF::redOn( wwEnv( "WW_CLOUD_RAINFOG_RED" ).trimmed().toLower().constData() ) );
	// lane RAINFOG2: the tails (WW_CLOUD_RAINFOG_TAIL, red _RED), the snow law (WW_CLOUD_SNOWFOG, red _RED), the rate from
	// the precipitation shader (WW_PRECIP_SPGD, red _RED=rate; gl/precipmath.h spgdRedBits)
	WW_SWITCH_STATIC( bool, rfTailOn, RF::switchOn( wwEnv( "WW_CLOUD_RAINFOG_TAIL" ).trimmed().toLower().constData() )
		&& !RF::redOn( wwEnv( "WW_CLOUD_RAINFOG_TAIL_RED" ).trimmed().toLower().constData() ) );
	WW_SWITCH_STATIC( bool, snowOn, RF::switchOn( wwEnv( "WW_CLOUD_SNOWFOG" ).trimmed().toLower().constData() )
		&& !RF::redOn( wwEnv( "WW_CLOUD_SNOWFOG_RED" ).trimmed().toLower().constData() ) );
	WW_SWITCH_STATIC( int, spgdRed, WwPrecip::spgdRedBits( wwEnv( "WW_PRECIP_SPGD" ).trimmed().toLower().constData(),
		wwEnv( "WW_PRECIP_SPGD_RED" ).trimmed().toLower().constData() ) );
	// lane FIX1031B clouds: the whole rain's extinction (Marshall-Palmer, gl/rainfogmath.h mpSigmaPerKm); the red
	// WW_CLOUD_RAINFOG_RED=mono the 2-mm drops' law (CLOUD6e), =today that and no tails (main 5422be6c)
	WW_SWITCH_STATIC( int, rfWords, RF::redWords( wwEnv( "WW_CLOUD_RAINFOG_RED" ).trimmed().toLower().constData() ) );
	const bool mono = ( rfWords & RF::RedMono ) != 0;
	const bool tailOn = rfTailOn && !( rfWords & RF::RedNoTail );
	int ptype[2] = { -2, -2 };
	float pdens[2] = { -1.0f, -1.0f };
	unsigned pflags[2] = { 0u, 0u };
	bool blending = false;
	float pct = 1.0f;
	const bool have = wwLookdevWeatherPrecip( ptype, pdens, pflags, blending, pct );
	double scale[2] = { 1.0, 1.0 };
	if ( !( spgdRed & WwPrecip::SpgdRedRate ) )
		for ( int i = 0; i < 2; i++ )
			scale[i] = WwPrecip::spgdRateScale( pdens[i] );
	double rscale[2] = { scale[0], scale[1] };	// the rain's: Marshall-Palmer's sigma goes as rate^0.63
	if ( !mono )
		for ( int i = 0; i < 2; i++ )
			rscale[i] = RF::mpRateFactor( scale[i] );
	double rainShare = 0.0, snowShare = 0.0;
	if ( have ) {
		RF::shares( ptype, scale, blending, double( pct ), snowOn, rainShare, snowShare );
		if ( !mono ) {	// the rain at its own factor, the snow as before
			double unused = 0.0;
			RF::shares( ptype, rscale, blending, double( pct ), snowOn, rainShare, unused );
		}
	}
	const double share = rainShare + snowShare;
	const WwCloudMap & m = wwCloudMap();
	const WwCloudBandInfo & low = m.band[WwCloudLow];
	QString why;
	if ( !rfSwitch )
		why = QStringLiteral( "off" );
	else if ( rfRed )
		why = QStringLiteral( "RED(old)" );
	else if ( interior )
		why = QStringLiteral( "none(interior)" );
	else if ( !have )
		why = QStringLiteral( "none(no weather)" );
	else if ( !( share > 0.0 ) )
		why = QStringLiteral( "none(no rain)" );
	else if ( !m.valid || !m.tex || !( m.halfExtent > 0.0f ) || low.layers <= 0 )
		why = QStringLiteral( "none(no cloud map)" );
	const bool on = why.isEmpty();
	prog->uni1i( "rfOn", on ? 1 : 0 );
	// the sampler always gets its own unit: an unset sampler2D on unit 0 beside the pass's other types drops the draw
	auto fn = scene->renderer->fn;
	WwCellUni::Units<std::remove_pointer_t<decltype( fn )>> u( fn, wwCellUniDsa() );
	u.bind( WwCellUnit::CloudBuildMap, GL_TEXTURE_2D, on ? m.tex : 0 );
	u.done();
	prog->uni1i( "rfMap", WwCellUnit::CloudBuildMap );
	if ( !on )
		return why;
	// view -> world (game units): Q = R^T (p - t) / sc (cloudshadow.cpp worldFromView), then the map's (u, v) and the
	// height below the Low base in km
	const Transform & vt = scene->view;
	const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
	const double ku = double( WwAtmoMath::kUnitKm );
	const double he = double( m.halfExtent );
	double A[3][4];
	for ( int i = 0; i < 3; i++ ) {
		double b = 0.0;
		for ( int j = 0; j < 3; j++ ) {
			A[i][j] = double( vt.rotation( j, i ) ) / sc;
			b -= double( vt.rotation( j, i ) ) * double( vt.translation[j] );
		}
		A[i][3] = b / sc;
	}
	double R[3][4];
	for ( int j = 0; j < 4; j++ ) {
		R[0][j] = A[0][j] / ( 2.0 * he );
		R[1][j] = A[1][j] / ( 2.0 * he );
		R[2][j] = -A[2][j] * ku;
	}
	R[0][3] += 0.5 - double( m.centerX ) / ( 2.0 * he );
	R[1][3] += 0.5 - double( m.centerY ) / ( 2.0 * he );
	R[2][3] += double( low.baseZ ) * ku;
	float mf[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 4; j++ )
			mf[j * 4 + i] = float( R[i][j] );
	const int l = prog->uniLocation( "rfFromView" );
	if ( l >= 0 ) {
		fn->glUniformMatrix4fv( l, 1, GL_FALSE, mf );
		WwCellUni::wrote( prog->wwUni, l, 1 );	// lane CELLUNI2: a raw write
	}
	// lane RAINFOG2: rain (x its rate scale) and snow (its own law) in one extinction under the Low band; no snow and
	// scale 1: CLOUD6e's number exactly (defaultSigmaPerKm() x share)
	// FIX1031B: the rain at Marshall-Palmer's law unless the red mono
	const double rainKm = mono ? RF::defaultSigmaPerKm() : RF::defaultMpSigmaPerKm();
	// lane WEATHERRECX4: x precipitation.fogExtinctionScale (unset: the rate law alone)
	const double sigmaKm = WwRecxWire::precipFog( snowShare > 0.0 ? rainKm * rainShare + RF::defaultSnowSigmaPerKm() * snowShare
											: rainKm * share, wwWeatherRecx().precipFogExtinction );
	prog->uni4f( "rfLaw", FloatVector4( float( sigmaKm * ku ), float( RF::kBaseExcess ), float( 1.0 / RF::kFalloffKm ),
		float( 1.0 / RF::kAboveKm ) ) );
	prog->uni2f( "rfFar", std::clamp( low.coverage, 0.0f, 1.0f ), float( RF::kEdgeFade ) );
	const float k[5] = { 1.0f, float( sigmaKm ), low.baseZ, low.coverage, m.halfExtent };
	std::copy( k, k + 5, key );
	if ( tailOn ) {	// the surfaces' and the sky's tails read the same law (wwVolAirUniforms)
		tail.on = true;
		const float lw[4] = { float( sigmaKm * ku ), float( RF::kBaseExcess ), float( 1.0 / RF::kFalloffKm ), float( 1.0 / RF::kAboveKm ) };
		std::copy( lw, lw + 4, tail.law );
		tail.edge[0] = std::clamp( low.coverage, 0.0f, 1.0f );
		tail.edge[1] = float( RF::kEdgeFade );
		tail.edge[2] = float( RF::kTailSegments );
		std::copy( mf, mf + 16, tail.xf );
		tail.tex = m.tex;
	}
	return QStringLiteral( "on(share=%1 sigma=%2/km base=%3 cov=%4 map=%5%6)" ).arg( share, 0, 'f', 3 ).arg( sigmaKm, 0, 'f', 4 )
		.arg( double( low.baseZ ), 0, 'f', 0 ).arg( double( low.coverage ), 0, 'f', 3 ).arg( m.size )
		.arg( m.stub ? QStringLiteral( " stub" ) : QString() )
		+ QStringLiteral( " rain=%1 snow=%2%3 tail=%4 law=%5" ).arg( rainShare, 0, 'f', 3 ).arg( snowShare, 0, 'f', 3 )
		.arg( snowOn ? QString() : QStringLiteral( "(snow as rain)" ) ).arg( tailOn ? QStringLiteral( "on" ) : QStringLiteral( "off" ) )
		.arg( mono ? QStringLiteral( "mono(RED)" ) : QStringLiteral( "marshall-palmer" ) );
}

/* lane VKAIR5: the `vk airinject:` line (one a 5 s window, or when it changes off Vulkan): runs = stage 0 draws with the
 * view on Vulkan, drawn = by the twin, gl = refused to GL (glWhy the last), copies = volGbuf copies (0 on the shared depth),
 * ms = the drawing thread's mean a run; RED when WW_VKVIEW_AIRINJECT_RED=1 keeps GL */
struct VaAiSay
{
	int runs = 0, drawn = 0;
	double at = 0.0;
	QString said;
};

static VaAiSay & vaAiSay()
{
	static VaAiSay s;
	return s;
}

static void vaAiSayLine( bool wanted )
{
	VaAiSay & A = vaAiSay();
	const bool red = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRINJECT_RED" ) == 1;
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk airinject: on GL (%1)%2" )
			.arg( red ? QStringLiteral( "red" ) : QStringLiteral( "the view not on Vulkan" ) )
			.arg( red ? QStringLiteral( " [RED WW_VKVIEW_AIRINJECT_RED=1]" ) : QString() );
		if ( line != A.said ) {
			A.said = line;
			qInfo().noquote() << line;
		}
		A.runs = A.drawn = 0;
		return;
	}
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	const double now = double( clock.elapsed() );
	if ( now - A.at < 5000.0 && !A.said.isEmpty() && !A.said.contains( QStringLiteral( "on GL (" ) ) )
		return;
	A.at = now;
	const WwVkPresent::AirInjectStat st = WwVkPresent::takeAirInjectStat();
	QString line = QStringLiteral( "vk airinject: runs=%1 drawn=%2 gl=%3 copies=%4 ms=%5" )
		.arg( A.runs ).arg( A.drawn ).arg( st.gl ).arg( st.copies )
		.arg( st.runs > 0 ? st.cpuMs / st.runs : 0.0, 0, 'f', 3 );
	if ( !st.glWhy.empty() )
		line += QStringLiteral( " glWhy=%1" ).arg( QString::fromStdString( st.glWhy ) );
	A.said = line;
	A.runs = A.drawn = 0;
	qInfo().noquote() << line;
}

/* lane VKAIR14: the `vk airtemporal:` line (one a 5 s window, or when it changes off Vulkan): runs = stage 1 temporal passes
 * with its inputs shared, drawn = by the twin (64 layers, one crossing), gl = refused to GL (glWhy the last), copies /
 * bufCopies = inputs copied (0 when every input is shared), ms = the drawing thread's mean a run; RED when
 * WW_VKVIEW_AIRTEMPORAL_RED=1 keeps GL */
static VaAiSay & vaAtSay()
{
	static VaAiSay s;
	return s;
}

static void vaAtSayLine( bool wanted )
{
	VaAiSay & A = vaAtSay();
	const bool red = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRTEMPORAL_RED" ) == 1;
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk airtemporal: on GL (%1)%2" )
			.arg( red ? QStringLiteral( "red" ) : QStringLiteral( "the view not on Vulkan" ) )
			.arg( red ? QStringLiteral( " [RED WW_VKVIEW_AIRTEMPORAL_RED=1]" ) : QString() );
		if ( line != A.said ) {
			A.said = line;
			qInfo().noquote() << line;
		}
		A.runs = A.drawn = 0;
		return;
	}
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	const double now = double( clock.elapsed() );
	if ( now - A.at < 5000.0 && !A.said.isEmpty() && !A.said.contains( QStringLiteral( "on GL (" ) ) )
		return;
	A.at = now;
	const WwVkPresent::AirTemporalStat st = WwVkPresent::takeAirTemporalStat();
	QString line = QStringLiteral( "vk airtemporal: runs=%1 drawn=%2 gl=%3 copies=%4 bufCopies=%5 ms=%6" )
		.arg( A.runs ).arg( A.drawn ).arg( st.gl ).arg( st.copies ).arg( st.bufCopies )
		.arg( st.runs > 0 ? st.cpuMs / st.runs : 0.0, 0, 'f', 3 );
	if ( !st.glWhy.empty() )
		line += QStringLiteral( " glWhy=%1" ).arg( QString::fromStdString( st.glWhy ) );
	A.said = line;
	A.runs = A.drawn = 0;
	qInfo().noquote() << line;
}

/* lane VKAIR20: the `vk airfar:` line (one a 5 s window, or when it changes off Vulkan): runs = the far grid's stage-1 runs
 * with stage 1's inputs shared, drawn = by the twin (the run's layers, one crossing), gl = refused to GL (glWhy the last),
 * copies / bufCopies = inputs copied (0 when every input is shared), ms = the drawing thread's mean a run; RED when
 * WW_VKVIEW_AIRFAR_RED=1 keeps GL */
static VaAiSay & vaAfSay()
{
	static VaAiSay s;
	return s;
}

static void vaAfSayLine( bool wanted )
{
	VaAiSay & A = vaAfSay();
	const bool red = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRFAR_RED" ) == 1;
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk airfar: on GL (%1)%2" )
			.arg( red ? QStringLiteral( "red" ) : QStringLiteral( "stage 1's inputs not shared" ) )
			.arg( red ? QStringLiteral( " [RED WW_VKVIEW_AIRFAR_RED=1]" ) : QString() );
		if ( line != A.said ) {
			A.said = line;
			qInfo().noquote() << line;
		}
		A.runs = A.drawn = 0;
		return;
	}
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	const double now = double( clock.elapsed() );
	if ( now - A.at < 5000.0 && !A.said.isEmpty() && !A.said.contains( QStringLiteral( "on GL (" ) ) )
		return;
	A.at = now;
	const WwVkPresent::AirTemporalStat st = WwVkPresent::takeAirFarStat();
	QString line = QStringLiteral( "vk airfar: runs=%1 drawn=%2 gl=%3 layers=%4 copies=%5 bufCopies=%6 ms=%7" )
		.arg( A.runs ).arg( A.drawn ).arg( st.gl ).arg( st.draws ).arg( st.copies ).arg( st.bufCopies )
		.arg( st.runs > 0 ? st.cpuMs / st.runs : 0.0, 0, 'f', 3 );
	if ( !st.glWhy.empty() )
		line += QStringLiteral( " glWhy=%1" ).arg( QString::fromStdString( st.glWhy ) );
	A.said = line;
	A.runs = A.drawn = 0;
	qInfo().noquote() << line;
}

/* lane VKAIR21: the `vk airplain:` line (one a 5 s window, or when it changes off Vulkan): runs = the near grid's stage-1 runs
 * with temporal off and stage 1's inputs shared, drawn = by the twin (64 layers, one crossing), gl = refused to GL (glWhy the
 * last), copies / bufCopies = inputs copied (0 when every input is shared), ms = the drawing thread's mean a run; RED when
 * WW_VKVIEW_AIRPLAIN_RED=1 keeps GL */
static VaAiSay & vaApSay()
{
	static VaAiSay s;
	return s;
}

static void vaApSayLine( bool wanted )
{
	VaAiSay & A = vaApSay();
	const bool red = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRPLAIN_RED" ) == 1;
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk airplain: on GL (%1)%2" )
			.arg( red ? QStringLiteral( "red" ) : QStringLiteral( "stage 1's inputs not shared" ) )
			.arg( red ? QStringLiteral( " [RED WW_VKVIEW_AIRPLAIN_RED=1]" ) : QString() );
		if ( line != A.said ) {
			A.said = line;
			qInfo().noquote() << line;
		}
		A.runs = A.drawn = 0;
		return;
	}
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	const double now = double( clock.elapsed() );
	if ( now - A.at < 5000.0 && !A.said.isEmpty() && !A.said.contains( QStringLiteral( "on GL (" ) ) )
		return;
	A.at = now;
	const WwVkPresent::AirTemporalStat st = WwVkPresent::takeAirPlainStat();
	QString line = QStringLiteral( "vk airplain: runs=%1 drawn=%2 gl=%3 layers=%4 copies=%5 bufCopies=%6 ms=%7" )
		.arg( A.runs ).arg( A.drawn ).arg( st.gl ).arg( st.draws ).arg( st.copies ).arg( st.bufCopies )
		.arg( st.runs > 0 ? st.cpuMs / st.runs : 0.0, 0, 'f', 3 );
	if ( !st.glWhy.empty() )
		line += QStringLiteral( " glWhy=%1" ).arg( QString::fromStdString( st.glWhy ) );
	A.said = line;
	A.runs = A.drawn = 0;
	qInfo().noquote() << line;
}

/* lane VKAIR16: the `vk airlamp:` line (one a 5 s window, or when it changes off Vulkan): runs = stage 4 walks with its
 * inputs shared, drawn = by the twin (64 slices, two outs, one crossing), gl = refused to GL (glWhy the last), copies /
 * bufCopies = inputs copied (0 / the light list when every image is shared), ms = the drawing thread's mean a run; RED when
 * WW_VKVIEW_AIRLAMP_RED=1 keeps GL and stage 4's GL-own inputs */
static VaAiSay & vaAlSay()
{
	static VaAiSay s;
	return s;
}

static void vaAlSayLine( bool wanted )
{
	VaAiSay & A = vaAlSay();
	const bool redLamp = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRLAMP_RED" ) == 1;
	const bool redTemporal = qEnvironmentVariableIntValue( "WW_VKVIEW_AIRTEMPORAL_RED" ) == 1;	// s4Share needs stage 1's shares
	const bool red = redLamp || redTemporal;
	if ( !wanted ) {
		const QString line = QStringLiteral( "vk airlamp: on GL (%1)%2" )
			.arg( red ? QStringLiteral( "red" ) : QStringLiteral( "the view not on Vulkan" ) )
			.arg( redLamp ? QStringLiteral( " [RED WW_VKVIEW_AIRLAMP_RED=1]" )
				: redTemporal ? QStringLiteral( " [RED WW_VKVIEW_AIRTEMPORAL_RED=1]" ) : QString() );
		if ( line != A.said ) {
			A.said = line;
			qInfo().noquote() << line;
		}
		A.runs = A.drawn = 0;
		return;
	}
	static QElapsedTimer clock;
	if ( !clock.isValid() )
		clock.start();
	const double now = double( clock.elapsed() );
	if ( now - A.at < 5000.0 && !A.said.isEmpty() && !A.said.contains( QStringLiteral( "on GL (" ) ) )
		return;
	A.at = now;
	const WwVkPresent::AirLampStat st = WwVkPresent::takeAirLampStat();
	QString line = QStringLiteral( "vk airlamp: runs=%1 drawn=%2 gl=%3 copies=%4 bufCopies=%5 ms=%6" )
		.arg( A.runs ).arg( A.drawn ).arg( st.gl ).arg( st.copies ).arg( st.bufCopies )
		.arg( st.runs > 0 ? st.cpuMs / st.runs : 0.0, 0, 'f', 3 );
	if ( !st.glWhy.empty() )
		line += QStringLiteral( " glWhy=%1" ).arg( QString::fromStdString( st.glWhy ) );
	A.said = line;
	A.runs = A.drawn = 0;
	qInfo().noquote() << line;
}

static void vaPassInner( Scene * scene, bool run )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return;
	VaState & s = vs();
	Renderer * r = scene->renderer;
	VaGpu & g = vaGpus()[r];
	g.ready = false;
	if ( !s.on ) {
		s.last = QStringLiteral( "off" );
		return;
	}
	if ( !run )
		return;
	if ( r->globalUniforms->projectionMatrix[3][3] == 1.0f ) {
		s.last = QStringLiteral( "refused(orthographic)" );
		return;
	}
	auto fn = r->fn;
	if ( g.unitsOk < 0 ) {
		GLint units = 0;
		fn->glGetIntegerv( GL_MAX_TEXTURE_IMAGE_UNITS, &units );
		g.unitsOk = units > kInjectUnit ? 1 : 0;
		g.optUnitsOk = units > kTileUnit;
	}
	if ( !g.unitsOk ) {
		s.last = QStringLiteral( "refused(texture units)" );
		return;
	}
	QElapsedTimer timer;
	// lane FOGPERF1: its glFinish pair serializes the frame into the air zone's GPU ms; =0 turns it off in a row
	const bool timed = !s.dump.isEmpty()
		|| ( wwEnvIsSet( "WW_CELL_AIR_TIME" ) && wwEnvStr( "WW_CELL_AIR_TIME" ) != QLatin1String( "0" ) );
	if ( timed ) {
		fn->glFinish();
		timer.start();
	}
	PassTime::subBegin( PassTime::AirPre );

	GLint prevFbo = 0, prevRead = 0, vp[4] = { 0, 0, 1, 1 }, prevActive = 0;
	GLboolean depthMask = GL_TRUE, colorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
	bool wasDepth = false, wasCull = false, wasBlend = false, wasScissor = false, wasStencil = false;
	s.mirrorKept = s.mirrorAsked = s.mirrorStale = s.stateNoted = s.stateStale = 0;
	// lane PERFFIX3: the state the obscurance pass asked this paint (SSR, contact and SSGI restore it), else asked
	const WwCellUni::EntryNote & en = WwCellUni::entryNote();
	const bool noted = !s.askRed && en.frame != 0 && en.frame == wwGlPaintCount();
	if ( noted ) {
		s.stateNoted = 1;
		prevFbo = en.draw;
		prevRead = en.read;
		std::copy( en.vp, en.vp + 4, vp );
		prevActive = en.active;
		depthMask = en.depthMask;
		std::copy( en.colorMask, en.colorMask + 4, colorMask );
		wasDepth = en.depth;
		wasCull = en.cull;
		wasBlend = en.blend;
		wasScissor = en.scissor;
		wasStencil = en.stencil;
	}
	if ( !noted || wwSetupMemoChecking() ) {
		GLint aFbo = 0, aRead = 0, aVp[4] = { 0, 0, 1, 1 }, aActive = 0;
		GLboolean aDepthMask = GL_TRUE, aColorMask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &aFbo );
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &aRead );
		fn->glGetIntegerv( GL_VIEWPORT, aVp );
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &aActive );
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &aDepthMask );
		fn->glGetBooleanv( GL_COLOR_WRITEMASK, aColorMask );
		const bool aDepth = fn->glIsEnabled( GL_DEPTH_TEST ), aCull = fn->glIsEnabled( GL_CULL_FACE );
		const bool aBlend = fn->glIsEnabled( GL_BLEND ), aScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
		const bool aStencil = fn->glIsEnabled( GL_STENCIL_TEST );
		if ( noted )	// WW_SETUP_MEMO_CHECK=1: the note against the driver (the driver's state is used)
			s.stateStale = ( aFbo != prevFbo || aRead != prevRead || std::memcmp( aVp, vp, sizeof aVp ) != 0 || aActive != prevActive
				|| aDepthMask != depthMask || std::memcmp( aColorMask, colorMask, 4 ) != 0 || aDepth != wasDepth || aCull != wasCull
				|| aBlend != wasBlend || aScissor != wasScissor || aStencil != wasStencil ) ? 1 : 0;
		prevFbo = aFbo;
		prevRead = aRead;
		std::copy( aVp, aVp + 4, vp );
		prevActive = aActive;
		depthMask = aDepthMask;
		std::copy( aColorMask, aColorMask + 4, colorMask );
		wasDepth = aDepth;
		wasCull = aCull;
		wasBlend = aBlend;
		wasScissor = aScissor;
		wasStencil = aStencil;
	}
	auto restore = [&]() {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevFbo ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
		fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
		fn->glDepthMask( depthMask );
		if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
		if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
		if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
		if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST ); else fn->glDisable( GL_SCISSOR_TEST );
		if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
		fn->glActiveTexture( GLenum( prevActive ) );
	};

	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_volair.prog" );
	if ( !prog ) {
		s.last = QStringLiteral( "refused(cell_volair.prog did not link)" );
		restore();
		return;
	}
	// the setters the surfaces get, on this program: the fog records (weather or, indoors, the cell's), the cascades,
	// the cell's lights, its GI and its ambient
	/* lane PERFFIX3: the setters' values from the program's CPU mirror (celluniform.h Mirror), never glGetUniform*: each
	 * ask was a driver round trip, the first one draining the threaded driver's queue (Memory Den air-state 21-205 ms CPU,
	 * a 5-7 ms GPU gap in air-post; perfres1101/B/fog.md 2.1). A location the mirror has not seen (the first frame, a raw
	 * write) is asked, as before; WW_SETUP_MEMO_CHECK=1 asks every one and counts a mirror that differs (mirrorStale).
	 * Red WW_CELL_AIR_RED=ask: every value asked, as before. */
	if ( s.askRed && prog->wwMirror.on )
		prog->wwMirror.reset();	// off, it records nothing: a later on must not read values from before
	prog->wwMirror.on = !s.askRed;
	s.inPass = true;
	wwLookdevFogUniforms( scene );
	wwSunShadowUniforms( scene );
	wwCellLightsUniforms( scene );
	s.inPass = false;
	const bool memoCheck = wwSetupMemoChecking();
	auto uniI = [&]( const char * n ) {
		GLint v = 0;
		const int l = prog->uniLocation( n );
		if ( l < 0 )
			return v;
		if ( !s.askRed && prog->wwMirror.get( l, WwCellUni::K1i, &v, 1 ) ) {
			s.mirrorKept++;
			if ( memoCheck ) {
				GLint a = 0;
				fn->glGetUniformiv( prog->id, l, &a );
				s.mirrorStale += a != v ? 1 : 0;
				v = a;
			}
			return v;
		}
		s.mirrorAsked++;
		fn->glGetUniformiv( prog->id, l, &v );
		return v;
	};
	auto uniF = [&]( const char * n, int i, float * o, int cnt ) {
		std::fill( o, o + cnt, 0.0f );
		const int l = i < 0 ? prog->uniLocation( n ) : prog->uniLocation( n, i );
		if ( l < 0 )
			return;
		if ( !s.askRed && prog->wwMirror.get( l, WwCellUni::K4f, o, cnt ) ) {
			s.mirrorKept++;
			if ( memoCheck ) {
				float a[16] = {};
				fn->glGetUniformfv( prog->id, l, a );
				s.mirrorStale += std::memcmp( a, o, size_t( std::min( cnt, 4 ) ) * 4 ) != 0 ? 1 : 0;
				std::copy( a, a + std::min( cnt, 4 ), o );
			}
			return;
		}
		s.mirrorAsked++;
		fn->glGetUniformfv( prog->id, l, o );
	};
	QString sunGateNote = QStringLiteral( "off" );	// lane FOGGI1: the sun gate's echo
	if ( !uniI( "fogOn" ) ) {
		r->stopProgram();
		s.last = QStringLiteral( "refused(no fog records: the Fog row, Lookdev's weather or the interior's fog)" );
		restore();
		return;
	}
	float K[6][4], fogView[4], fogSun[4], fogSunCol[4], distScale = 1.0f;
	for ( int k = 0; k < 6; k++ )
		uniF( "fogK[%d]", k, K[k], 4 );
	uniF( "fogView", -1, fogView, 4 );
	uniF( "fogSun", -1, fogSun, 4 );
	uniF( "fogSunColour", -1, fogSunCol, 4 );
	uniF( "fogDistScale", -1, &distScale, 1 );
	if ( !( K[0][0] > 0.0f ) ) {
		r->stopProgram();
		s.last = QStringLiteral( "refused(fog scale %1)" ).arg( double( K[0][0] ) );
		restore();
		return;
	}
	vaCpu.mark( PassTime::CpuAirState );
	const float apHazeKm = wwAtmoApActive() && wwAtmoFrame().valid ? wwAtmoFrame().haze[0] : 0.0f;	// SHAFTS1b
	VaMedium M = vaFit( K, ( s.red & 32 ) != 0, ( s.red & 128 ) != 0,
		s.apStackRed ? 0.0f : apHazeKm / kUnitsPerKm );
	/* lane AIRPERF1 A8 (bungo 11-11: "our recx needs to override these things", one switch for the physically based
	 * weather): with the atmosphere entry's physicalWeather switch on and its visibility from the file, the air's base
	 * density is that visibility's (Koschmieder less clear air, the sky's own number), even over height, and the
	 * record's fog distances, power, max and height bands are no fit target, clamp or floor for it. Outdoors only.
	 * Switch off or absent: the record's fit above, unchanged. Red WW_CELL_AIR_FIT_RED=wthr. */
	bool physAtmoKey = false, physBase = false;
	float physVisM = -1.0f;
	{
		const WwWeatherRecx & wr = wwWeatherRecx();
		const WwCellLighting * Lp = wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr;
		physAtmoKey = wr.on && wwRecxSourceIsFile( wr.sources, "physicalWeather" );
		physVisM = wr.on && wwRecxSourceIsFile( wr.sources, "visibility" ) ? wr.visibilityM : -1.0f;
		physBase = physAtmoKey && physVisM > 0.0f && !vaFitWthrRed() && !( Lp && Lp->interior ) && !( s.red & ( 32 | 128 ) );
		if ( physBase ) {
			M.sigma0 = airrecx::baseSigmaPerUnit( physVisM, WwAtmoMath::kRay[1] + WwAtmoMath::kMieE, kUnitsPerKm );
			M.apCut = false;
			M.band = false;
			M.invH = 0.0f;
			M.farD = airrecx::reach( M.sigma0 );
			if ( vaDensPinEarly() && vaDensPin() > 0.0f )
				M.sigma0 *= vaDensPin();
		}
	}
	{	// lane WEATHERRECX4: atmosphere.volumetric.extinctionScale / viewDistance (unset: today's numbers; the live
		// overrides below still win)
		const WwWeatherRecx & wr = wwWeatherRecx();
		M.sigma0 = WwRecxWire::volExtinction( M.sigma0, wr.volExtinctionScale );
		M.farD = WwRecxWire::volViewDistance( M.farD, wr.volViewDistanceM, kUnitsPerKm / 1000.0f );
	}
	{	// lane MODULES1 item 12: the live air overrides (per km and metres, as the Scene window shows them)
		const float unitsPerM = kUnitsPerKm / 1000.0f;
		M.sigma0 = wwWxOv( WwWx::AirDensity, M.sigma0 * kUnitsPerKm ) / kUnitsPerKm;
		const float hM = wwWxOv( WwWx::AirHeightScale, M.invH > 0.0f ? 1.0f / ( M.invH * unitsPerM ) : 0.0f );
		M.invH = hM > 0.0f ? 1.0f / ( hM * unitsPerM ) : 0.0f;
	}
	/* lane LIGHTBOOTH1 (the light test booth; a harness pin, never a user toggle): WW_CELL_BOOTH_AIR = <sigma0 per
	 * unit> replaces the fitted medium with EVEN air of that density at every height (no band, no ground layer), so a
	 * fixture's glow is measured in the same air wherever it stands. The slices end where the air reaches 99%
	 * opacity (4.6 / sigma0, held between 2000 and 20000 units), or at <far> when given as "<sigma0>,<far>": a short
	 * far end makes the 64 slices thin near the fixture (the booth's measuring runs). Unset: the fitted medium. */
	const QStringList boothArg = wwEnvStr( "WW_CELL_BOOTH_AIR" ).split( QLatin1Char( ',' ) );
	const float boothAir = boothArg.value( 0 ).toFloat();
	if ( boothAir > 0.0f ) {
		M.sigma0 = boothAir;
		M.invH = 0.0f;
		M.band = false;
		const float boothFar = boothArg.value( 1 ).toFloat();
		M.farD = boothFar > 0.0f ? std::min( std::max( boothFar, 256.0f ), 20000.0f )
								 : std::min( std::max( 4.6f / boothAir, 2000.0f ), 20000.0f );
		static bool said = false;
		if ( !said ) {
			said = true;
			std::fprintf( stderr, "cell air booth: even air sigma0 %g, slices to %g\n", double( boothAir ), double( M.farD ) );
		}
	}
	const WwCellLighting * L = wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr;
	/* lane FARGRID1: with the far grid on (outdoors, and only where the air reaches past the handoff), the near grid
	 * ends at the handoff and the far grid runs from there to min(the preset's end, the medium's farD); the tail as
	 * before past it. Red farseam: the far grid starts 30 % past the near grid's end (a gap of air: the seam gate's red). */
	const VaFarPreset & fp = kFarPresets[std::clamp( s.farTier, 0, 4 )];
	const float farEnd = std::min( fp.endKm * kUnitsPerKm, M.farD );
	// MODULES1 M1 (11-10 audit, physical reason): the far grid is the land past the cells; an interior has no land past its walls
	const bool farOn = s.farTier > 0 && !( L && L->interior ) && farEnd > kFarHandoff * 2.0f;
	const float farStart = kFarHandoff * ( ( s.red & 33554432 ) ? 1.3f : 1.0f );
	// the slices: exponential from 16 units to where the air reaches the records' max opacity (vaFit)
	const float farD = farOn ? kFarHandoff : std::max( M.farD, kNearMin * 4.0f );
	const float nearD = kNearMin;
	const float logRatio = std::log( farD / nearD );
	// the medium's top: the scene's highest point, in the fog's height frame (world z - the frame's ground)
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float camZw = 0.0f;
	for ( int j = 0; j < 3; j++ )
		camZw -= vt.rotation( j, 2 ) * vt.translation[j] / sc;
	const BoundSphere bs = scene->bounds();
	const float topW = s.sphereTop ? bs.center[2] + bs.radius : vaShapesTop( scene, bs );
	WW_SWITCH_STATIC( bool, topFallRed, wwEnv( "WW_CELL_AIR_TOPFALL_RED" ).trimmed() == "1" );
	// Step 3 (bungo1 30-volumetric-fog-shafts §4.3): anchor exterior fog ceiling to weather haze height (H_fog)
	// instead of local loaded-cell vaShapesTop + 120 m collapse, so distant Radstorm/Foggy hills stay fogged.
	// Red WW_CELL_AIR_TOPFALL_RED=1: legacy vaShapesTop + hard top.
	const WwAtmoFrame & afTop = wwAtmoFrame();
	const float weatherTop = ( afTop.valid && afTop.haze[1] > 0.0f )
		? std::clamp( ( afTop.haze[2] + afTop.haze[1] ) * kUnitsPerKm, 0.35f * kUnitsPerKm, 1.20f * kUnitsPerKm )
		: ( 0.50f * kUnitsPerKm );
	const float localTop = topW + fogView[3] - camZw;
	const float zTop = boothAir > 0.0f ? 1.0e6f
		: ( topFallRed || ( L && L->interior ) ) ? localTop : std::max( localTop, weatherTop );
	const float fallH = ( afTop.valid && afTop.haze[1] > 0.0f )
		? std::max( 0.25f * kUnitsPerKm, afTop.haze[1] * kUnitsPerKm ) : ( 0.35f * kUnitsPerKm );
	const float invTopH = topFallRed || boothAir > 0.0f || ( L && L->interior ) ? 0.0f : ( 1.0f / fallH );

	// the phase: indoors the cell's god-ray record, outdoors the weather's, else the fallback
	float med[12] = { 0.60f, 1.52f, 3.31f, 2, 2, 2, 1, 1, 1, 0.75f, 0, 1 };
	QString medNote = QStringLiteral( "fallback" );
	if ( L && L->interior ) {
		std::copy( L->godRay, L->godRay + 12, med );
		medNote = L->godRayNote;
	} else if ( !wwLookdevGodRays( med, &medNote ) ) {
		medNote = QStringLiteral( "fallback (no weather)" );
	}
	if ( vaPhaseMieOn() )	// lane FOGMATCH1: the droplet phase replaces the record's lobes (its hue is unchanged)
		medNote += QStringLiteral( " mie(g %1 w 0.9, back -0.4 w 0.1)" ).arg( double( vaPhaseMieG() ), 0, 'f', 2 );
	/* MODULES1 round 4 F2 (bungo 11-10, brown haze on a clear day): the haze takes its colour from the light falling on
	 * it, never from the god-ray record: the lobes keep the record's shape (g, weights) at a neutral hue. Red
	 * WW_CELL_AIR_PHASE_RED=recordhue (or the bluescatter red): the record's hue on the lobes. */
	const bool recordHue = ( s.red & 524288 ) != 0 || vaPhaseRecordHue();
	medNote += recordHue ? QStringLiteral( " hue=record" ) : QStringLiteral( " hue=neutral" );
	medNote += wwNightHazeNote();	// FARWATER1 late item 3: the night haze's tint
	VaPhase ph = vaPhase( med, recordHue );
	ph.gi[3] = wwWxOv( WwWx::AirPhaseG, ph.gi[3] );	// lane MODULES1 item 12: live phase g and tint
	{
		const float was[3] = { ph.gi[0], ph.gi[1], ph.gi[2] };
		wwWxOv3( WwWx::AirTint, ph.gi );
		for ( int c = 0; c < 3; c++ )	// the lobes' weights follow the tint
			for ( int k = 0; k < 3; k++ )
				ph.w[k][c] *= was[c] > 1e-6f ? ph.gi[c] / was[c] : 0.0f;
	}
	// the ground layer (vaNearShare, vaGround); red noground: the far band alone, as before it
	VaLayer G;
	if ( boothAir > 0.0f ) {
		G.recx = QStringLiteral( "none(booth even air)" );
	} else if ( !( s.red & 16384 ) ) {
		vaNearShare( K, M, G );
		vaGround( K, M, L && L->interior, ( s.red & 32768 ) != 0, G );
		vaKeepStreet( M, G );	// FOGHEIGHT1: the street keeps the game's density, the air above thins
	} else {
		G.recx = QStringLiteral( "none(red noground)" );
	}
	{	// F1b: the density pin on the final medium (band, derived and authored layer alike: rho scales with sigma0)
		const float before = M.sigma0;
		const bool late = !vaDensPinEarly() && boothAir <= 0.0f && vaDensPin() > 0.0f;
		if ( late )
			M.sigma0 *= vaDensPin();
		medNote += QStringLiteral( " dens=%1%2 sigma0 %3->%4" ).arg( double( vaDensPin() ), 0, 'g', 4 )
			.arg( vaDensPinEarly() ? QStringLiteral( "(red early)" ) : late ? QString() : QStringLiteral( "(off)" ) )
			.arg( double( before ), 0, 'g', 6 ).arg( double( M.sigma0 ), 0, 'g', 6 );
	}
	if ( invTopH > 0.0f ) {	// MODULES1 G2: the fix's telemetry, in the census line: the top's density, the column above it
		const auto band = []( float z, float z0, float invH ) { return invH > 0.0f ? std::min( 1.0f, std::exp( -( z - z0 ) * invH ) ) : 1.0f; };
		float rTop = band( zTop, M.zb, M.invH );
		if ( G.w > 0.0f )
			rTop = ( 1.0f - G.w ) * rTop + G.w * band( zTop, G.zn, G.invHn );
		if ( G.s > 0.0f )
			rTop += G.s * band( zTop, G.zg, G.invHg );
		const float odUp = M.sigma0 * rTop / invTopH;
		medNote += QStringLiteral( " topfall=on(H=%1 rho_top=%2 od_up=%3 T_up=%4)" ).arg( double( 1.0f / invTopH ), 0, 'f', 1 )
			.arg( double( rTop ), 0, 'f', 4 ).arg( double( odUp ), 0, 'f', 4 ).arg( double( std::exp( -odUp ) ), 0, 'f', 4 );
		// MODULES1 10c: the heights above the top between which a level column over the near grid is too thin for the
		// volume's T (an optical depth under 0.02) and its tail takes the grid's light over the law's depth
		const float odLevel = M.sigma0 * rTop * farD;
		medNote += vaThinSrcRed() ? QStringLiteral( " thinsrc=red(no source)" )
			: QStringLiteral( " thinsrc=on(level od at top %1, thin from +%2 to +%3)" ).arg( double( odLevel ), 0, 'g', 4 )
				.arg( double( std::max( 0.0f, std::log( odLevel / 0.02f ) ) / invTopH ), 0, 'f', 0 )
				.arg( double( std::min( 16.0f, std::max( 0.0f, std::log( odLevel / 1.0e-7f ) ) ) / invTopH ), 0, 'f', 0 );
	} else {
		medNote += topFallRed ? QStringLiteral( " topfall=red(hard top)" ) : QStringLiteral( " topfall=off(indoors)" );
	}
	{
		static QString saidRecx;
		const QString now = G.recx + ( G.conflict.isEmpty() ? QString() : QStringLiteral( " " ) + G.conflict );
		if ( now != saidRecx ) {
			saidRecx = now;
			std::fprintf( stderr, "cell air recx: %s\n", qPrintable( now ) );
		}
	}

	const int W = std::max( vp[2], 1 ), H = std::max( vp[3], 1 );
	// lane PERFFIX3: the near grid's preset (0 / Low = the grid as before: 12 px, 64 slices)
	const VaGrid grid = vaGridOf( s.grid );
	/* lane AIRPERF1 A2: the near grid's slice count of the 128-slice presets by a live key, to time and to judge:
	 * WW_CELL_AIR_SLICES=64 / 96 (unset or 128 = the preset's own count, the rule before). Offline
	 * (notes/modules1/airperf1/tools/slices_twin.py) 128 slices buy nothing in the thin ground layer (64 reads it within
	 * 0.3 of an 8-bit step) and 1 to 2 steps where a surface cuts a sun shaft's edge inside a slice */
	WW_SWITCH_STATIC( QString, slicesKey, wwEnv( "WW_CELL_AIR_SLICES" ).trimmed() );
	const int slicesAsk = slicesKey == QLatin1String( "64" ) ? 64 : slicesKey == QLatin1String( "96" ) ? 96 : 0;
	const int kColumnPx = grid.px, kSlices = slicesAsk && grid.slices > 64 ? slicesAsk : grid.slices;
	const int cols = ( W + kColumnPx - 1 ) / kColumnPx, rows = ( H + kColumnPx - 1 ) / kColumnPx;
	// lane FARGRID1: one volume, the far grid's layers after the near grid's (no new sampler on the surfaces)
	const int texW = farOn ? std::max( cols, fp.cols ) : cols, texH = farOn ? std::max( rows, fp.rows ) : rows;
	const int texD = kSlices + ( farOn ? fp.slices : 0 );
	const bool half = !s.f32;	// lane PERFFIX3: RGBA16F volumes (red f32: RGBA32F, as before)
	/* lane VKFAR2: the integrate on the present device wants the inject there too (red WW_VKVIEW_FOG_RED=1: GL's own, GL's
	 * integrate); a red flipped live, or a shutdown that dropped the shared names, makes the volumes again */
	const std::uintptr_t injectKey = g.vkKeys.at( VaVkKeys::Inject );
	const bool fogShare = WwVkPresent::shareWanted( "WW_VKVIEW_AIR_RED" ) && WwVkPresent::shareWanted( "WW_VKVIEW_FOG_RED" );
	if ( g.cols != cols || g.rows != rows || g.slices != kSlices || !g.inject || g.texW != texW || g.texH != texH || g.texD != texD
		|| g.half != half || g.injectAsk != fogShare || ( g.injectShared && !WwVkPresent::sharedTargetIs( injectKey, g.inject ) ) ) {
		/* lane VKAIR1 (row L5): while the view is on Vulkan the integrated volume is a shared target of the present
		 * device, so the sky's air reads it there with no copy (red WW_VKVIEW_AIR_RED=1, or a refusal: GL's own, as before) */
		const std::uintptr_t integKey = g.vkKeys.at( VaVkKeys::Integ );
		bool integShared = false;
		if ( WwVkPresent::shareWanted( "WW_VKVIEW_AIR_RED" ) ) {
			if ( g.integ && !WwVkPresent::sharedTargetIs( integKey, g.integ ) ) {
				fn->glDeleteTextures( 1, &g.integ );
				g.integ = 0;
			}
			unsigned t = 0;
			std::string why;
			integShared = WwVkPresent::sharedTarget( integKey, 1, texW, texH, texD, half ? GL_RGBA16F : GL_RGBA32F, t, why, 1 );
			if ( integShared ) {
				g.integ = t;
				fn->glBindTexture( GL_TEXTURE_3D, t );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0 );
				fn->glBindTexture( GL_TEXTURE_3D, 0 );
			} else {
				qInfo().noquote() << "vk air: the integrated volume stays GL's (" << QString::fromStdString( why ) << ")";
			}
		}
		if ( !integShared ) {
			if ( WwVkPresent::sharedTargetIs( integKey, g.integ ) ) {
				g.integ = 0;	// the present device's name: dropped there, not deleted here
				WwVkPresent::sharedTargetDrop( integKey );
			}
			vaAlloc3D( fn, g.integ, texW, texH, texD, true, half );
		}
		// the slices' transmittance needs float32 (16F: 5e-4 a step near 1); lane VKFAR2: shared beside a shared integ
		g.injectAsk = fogShare;
		if ( g.injectShared && !WwVkPresent::sharedTargetIs( injectKey, g.inject ) )
			g.inject = 0;	// a shutdown dropped the shared name: not ours to delete (GL may have handed it out again)
		g.injectShared = false;
		if ( fogShare && integShared ) {
			if ( g.inject && !WwVkPresent::sharedTargetIs( injectKey, g.inject ) ) {
				fn->glDeleteTextures( 1, &g.inject );
				g.inject = 0;
			}
			unsigned t = 0;
			std::string why;
			g.injectShared = WwVkPresent::sharedTarget( injectKey, 1, texW, texH, texD, GL_RGBA32F, t, why, 1 );
			if ( g.injectShared ) {
				g.inject = t;
				fn->glBindTexture( GL_TEXTURE_3D, t );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0 );
				fn->glBindTexture( GL_TEXTURE_3D, 0 );
			} else {
				qInfo().noquote() << "vk fog: the inject stays GL's (" << QString::fromStdString( why ) << ")";
			}
		}
		if ( !g.injectShared ) {
			if ( WwVkPresent::sharedTargetIs( injectKey, g.inject ) ) {
				g.inject = 0;	// the present device's name: dropped there, not deleted here
				WwVkPresent::sharedTargetDrop( injectKey );
			}
			vaAlloc3D( fn, g.inject, texW, texH, texD, false, false );
		}
		g.half = half;
		if ( !g.fbo )
			fn->glGenFramebuffers( 1, &g.fbo );
		for ( GLuint & c : g.carry ) {
			if ( !c )
				fn->glGenTextures( 1, &c );
			fn->glBindTexture( GL_TEXTURE_2D, c );
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA32F, cols, rows, 0, GL_RGBA, GL_FLOAT, nullptr );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
		}
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		g.cols = cols;
		g.rows = rows;
		g.slices = kSlices;
		g.texW = texW;
		g.texH = texH;
		g.texD = texD;
		g.farKey.clear();	// a new volume holds no far grid
	}
	if ( g.mrtOk < 0 ) {
		GLint bufs = 0, atts = 0;
		fn->glGetIntegerv( GL_MAX_DRAW_BUFFERS, &bufs );
		fn->glGetIntegerv( GL_MAX_COLOR_ATTACHMENTS, &atts );
		g.mrtOk = bufs >= 8 && atts >= 8 ? 1 : 0;
	}
	// lane PERF2, temporal: not with red lightmid (its single light sample has no strata)
	const bool temporal = s.temporal && g.mrtOk == 1 && !( s.red & 262144 );
	QString apNote;	// lane AIRPERF1: the frame-cost rules' echo (appended to the `cell air:` line)
	/* MODULES1 item 8: the leak walk's env read (airLeakEnv, the 8 probes round each froxel: 9.0 ms of a 13.8 ms
	 * inject, Goodneighbor night, all on) rides the temporal history as two more strata: a froxel walks one frame in
	 * four (2 x 2 columns, offset by layer and frame) and reuses the reprojected walk otherwise, as the sun's strata do.
	 * Red WW_CELL_AIR_ENVSPREAD_RED=1: the walk every froxel every frame, four strata, as before */
	WW_SWITCH_STATIC( bool, envSpreadRed, wwEnv( "WW_CELL_AIR_ENVSPREAD_RED" ).trimmed() == "1" );
	const int strata = envSpreadRed ? 4 : 6;
	apNote += kSlices == grid.slices ? QStringLiteral( " slices=%1(preset)" ).arg( kSlices )
		: QStringLiteral( " slices=%1(key, preset %2)" ).arg( kSlices ).arg( grid.slices );	// AIRPERF1 A2
	/* lane VKAIR11: while the |3 reader runs on Vulkan (vaStage1Reader; red WW_VKVIEW_AIRTEMPORAL_RED) stage 1's inputs are
	 * shared targets of the present device, made and filled by the helper (cellvolairshare.h); otherwise GL's own, the
	 * calls as before (a shared one dropped first, its sizes forgotten so the old check makes it again) */
	const bool s1Share = vaStage1Reader() && WwVkPresent::shareWanted( "WW_VKVIEW_AIRTEMPORAL_RED" );
	/* lane VKAIR14 / VKAIR16: stage 4 (the lamp volume's walk) on Vulkan: its own inputs (the blue noise, the lamp history)
	 * are shared targets while its reader runs (vaStage4Reader; red WW_VKVIEW_AIRLAMP_RED keeps GL and GL's own inputs); the
	 * lamp volume stage 1 reads (lvNow) rides s1Share */
	const bool s4Share = vaStage4Reader() && s1Share && WwVkPresent::shareWanted( "WW_VKVIEW_AIRLAMP_RED" );
	/* lane VKAIR20: the far grid's stage 1 on the present device (vkairtemporal.inc, AirTemporalRun::far) while stage 1's
	 * inputs are shared (s1Share); red WW_VKVIEW_AIRFAR_RED=1 keeps GL's loop */
	const bool afShare = s1Share && WwVkPresent::shareWanted( "WW_VKVIEW_AIRFAR_RED" );
	/* lane VKAIR21: the near grid's stage 1 with temporal off on the present device (AirTemporalRun::plain) while stage 1's
	 * inputs are shared; red WW_VKVIEW_AIRPLAIN_RED=1 keeps GL's loop */
	const bool apShare = s1Share && WwVkPresent::shareWanted( "WW_VKVIEW_AIRPLAIN_RED" );
	if ( s1Share && temporal ) {
		const VaShareSpec hs { 1, GL_RGBA32F, GL_RGBA, GL_FLOAT, cols, rows, strata * kSlices, true, false };
		int made = 0;
		for ( int i = 0; i < 2; i++ )
			made |= vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::Hist0 + i ), hs, true, g.hist[i], g.histSh[i] );
		if ( made ) {
			g.histCols = cols;
			g.histRows = rows;
			g.histSlices = kSlices;
			g.histStrata = strata;
			g.histOk = false;
		}
	}
	if ( !s1Share )
		for ( int i = 0; i < 2; i++ )
			if ( vaShareRelease( g.vkKeys.at( VaVkKeys::Hist0 + i ), g.hist[i], g.histSh[i] ) )
				g.histCols = 0;
	if ( !s1Share && temporal && ( !g.hist[0] || g.histCols != cols || g.histRows != rows || g.histSlices != kSlices
		|| g.histStrata != strata ) ) {
		for ( GLuint & h : g.hist )
			vaAlloc3D( fn, h, cols, rows, strata * kSlices, true, false );
		g.histCols = cols;
		g.histRows = rows;
		g.histSlices = kSlices;
		g.histStrata = strata;
		g.histOk = false;
	}
	if ( !temporal || g.doc != scene->nifModel )
		g.histOk = false;	// another document: its history is not this one's
	/* lane MODULES1 part 25 (LampVol, notes/foggrid22a/HANDBACK.md): the placed lights' in-scatter is its own stage (4),
	 * one blue-noise sample a froxel a frame into a history, before the inject reads it. Temporal only (it rides the
	 * strata's ping-pong and reprojection). Red WW_CELL_AIR_LAMPS_RED (live): pixel = the inject's own lamp loop, as
	 * before; else a comma list of gates: white (the twin's hash, not the mask), noramp (a = the floor only), onemiss (one
	 * sample on a miss), blendflicker (the flickering lamps into the history too), nohash (no light-set rejection), nochord (MODULES1 R5A-4: every lamp at the froxel's one sample
	 * point, not on its own chord) */
	const QByteArray lampRedS = wwEnv( "WW_CELL_AIR_LAMPS_RED" ).trimmed().toLower();
	const bool lampPixel = lampRedS == "pixel";
	const int lampRed = ( lampRedS.contains( "white" ) ? 1 : 0 ) | ( lampRedS.contains( "noramp" ) ? 2 : 0 )
		| ( lampRedS.contains( "onemiss" ) ? 4 : 0 ) | ( lampRedS.contains( "blendflicker" ) ? 8 : 0 ) | ( lampRedS.contains( "nohash" ) ? 16 : 0 )
		| ( lampRedS.contains( "nochord" ) ? 32 : 0 )
		| ( lampRedS.contains( "walkempty" ) ? 64 : 0 );	// AIRPERF1 A3: the stage on froxels with an empty lamp list too
	apNote += QStringLiteral( " lampempty=%1" ).arg( lampPixel ? "n/a(pixel)" : ( lampRed & 80 ) ? "walk(red)" : "skip" );
	if ( !s4Share && vaShareRelease( g.vkKeys.at( VaVkKeys::Stbn ), g.stbn, g.stbnSh ) )
		g.stbnTried = false;	// lane VKAIR11: a shared mask dropped, GL's own made again
	if ( s4Share && temporal && !lampPixel && ( !g.stbnTried || g.stbn ) ) {
		g.stbnTried = true;
		const VaShareSpec ss { 2, GL_R8, GL_RED, GL_UNSIGNED_BYTE, 128, 128, 64, false, true };
		if ( vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::Stbn ), ss, true, g.stbn, g.stbnSh ) ) {
			QFile mf( QStringLiteral( ":/air/stbn_scalar_128x128x64.r8" ) );
			const QByteArray mask = mf.open( QIODevice::ReadOnly ) ? mf.readAll() : QByteArray();
			if ( mask.size() == 128 * 128 * 64 ) {
				fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g.stbn );
				fn->glTexSubImage3D( GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 128, 128, 64, GL_RED, GL_UNSIGNED_BYTE, mask.constData() );
				fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
			} else if ( !vaShareRelease( g.vkKeys.at( VaVkKeys::Stbn ), g.stbn, g.stbnSh ) ) {
				fn->glDeleteTextures( 1, &g.stbn );
				g.stbn = 0;
			}
		}
	}
	if ( !s4Share && temporal && !lampPixel && !g.stbnTried ) {
		g.stbnTried = true;
		QFile mf( QStringLiteral( ":/air/stbn_scalar_128x128x64.r8" ) );
		const QByteArray mask = mf.open( QIODevice::ReadOnly ) ? mf.readAll() : QByteArray();
		if ( mask.size() == 128 * 128 * 64 ) {	// 64 slices of 128 rows of 128 bytes, x fastest (res/air/README.md)
			fn->glGenTextures( 1, &g.stbn );
			fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g.stbn );
			fn->glTexImage3D( GL_TEXTURE_2D_ARRAY, 0, GL_R8, 128, 128, 64, 0, GL_RED, GL_UNSIGNED_BYTE, mask.constData() );
			fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_REPEAT );
			fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_REPEAT );
			fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0 );
			fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
		}
	}
	const bool lampVol = temporal && !lampPixel && g.stbn != 0;
	if ( s1Share && lampVol ) {
		const VaShareSpec hs { 1, GL_RGBA16F, GL_RGBA, GL_FLOAT, cols, rows, kSlices, false, false };
		const VaShareSpec ns { 1, GL_RGBA32F, GL_RGBA, GL_FLOAT, cols, rows, kSlices, false, false };
		int made = 0;
		for ( int i = 0; i < 2; i++ ) {
			if ( s4Share )
				made |= vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::LvHist0 + i ), hs, true, g.lvHist[i], g.lvHistSh[i] );
			made |= vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::LvNow0 + i ), ns, true, g.lvNow[i], g.lvNowSh[i] );
		}
		if ( made ) {
			if ( s4Share ) {	// lane VKAIR14: else GL's lvHist below sets the size it was made for
				g.lvCols = cols;
				g.lvRows = rows;
			}
			g.lvOk = false;
		}
	}
	for ( int i = 0; i < 2; i++ )
		if ( ( !s4Share && vaShareRelease( g.vkKeys.at( VaVkKeys::LvHist0 + i ), g.lvHist[i], g.lvHistSh[i] ) )
			| ( !s1Share && vaShareRelease( g.vkKeys.at( VaVkKeys::LvNow0 + i ), g.lvNow[i], g.lvNowSh[i] ) ) )
			g.lvCols = 0;
	if ( !s4Share && lampVol && ( !g.lvHist[0] || g.lvCols != cols || g.lvRows != rows ) ) {
		for ( int i = 0; i < 2; i++ ) {
			vaAlloc3D( fn, g.lvHist[i], cols, rows, kSlices, false, true );
			if ( !s1Share )
				vaAlloc3D( fn, g.lvNow[i], cols, rows, kSlices, false, false );	// 32-bit: the hash's 24 bits exact
		}
		g.lvCols = cols;
		g.lvRows = rows;
		g.lvOk = false;
	}
	if ( !lampVol )
		g.lvOk = false;
	{
		static QByteArray lampSaid;
		const QByteArray say = lampVol ? QByteArray( "froxel" )
			: QByteArray( "pixel (" ) + ( lampPixel ? "red" : !temporal ? "not temporal" : "no mask" ) + ")";
		if ( say != lampSaid ) {
			lampSaid = say;
			std::fprintf( stderr, "cell air lamps: %s\n", say.constData() );
		}
	}
	/* lane VOLAIRPATH1: a camera path keys the history on its frame, so every repeat of a path draws the same strata
	 * from the same history: a run's first frame (or a step back) starts a fresh history, a repaint of the same frame
	 * redoes it from the state that frame started from, and the stratum is the frame's (volQ = frame & 3). No path
	 * running: one step a paint, as before */
	const int pathFrame = temporal ? vaPathFrame : -1;
	if ( pathFrame >= 0 ) {
		auto & ps = g.pathSnap;
		const bool fresh = g.pathDone < 0 || g.pathGen != vaPathGen || pathFrame < g.pathDone;
		if ( fresh ) {
			g.histOk = false;
			g.histCur = 0;
			std::fill( &g.prevV[0][0], &g.prevV[0][0] + 12, 0.0 );
			std::fill( g.prevGrid, g.prevGrid + 4, 0.0f );
			g.prevScale = 0.0f;
		}
		if ( !fresh && pathFrame == g.pathDone ) {
			g.histCur = ps.histCur;
			g.histOk = ps.histOk;
			std::copy( &ps.prevV[0][0], &ps.prevV[0][0] + 12, &g.prevV[0][0] );
			std::copy( ps.prevGrid, ps.prevGrid + 4, g.prevGrid );
			g.prevScale = ps.prevScale;
		} else {
			ps.histCur = g.histCur;
			ps.histOk = g.histOk;
			std::copy( &g.prevV[0][0], &g.prevV[0][0] + 12, &ps.prevV[0][0] );
			std::copy( g.prevGrid, g.prevGrid + 4, ps.prevGrid );
			ps.prevScale = g.prevScale;
		}
		g.frame = unsigned( pathFrame );
	} else {
		g.pathDone = -1;
	}

	// red flat: one cube for every froxel, the GI grid's mean per axis
	float flat[6][3] = {};
	const WwCellGi * gi = L ? wwCellGiFor( scene->nifModel ) : nullptr;
	if ( gi && ( s.red & 4 ) ) {
		const size_t per = size_t( gi->dims[0] ) * size_t( gi->dims[1] ) * size_t( gi->dims[2] );
		for ( int a = 0; a < 6; a++ ) {
			double sum[3] = { 0, 0, 0 };
			size_t n = 0;
			for ( size_t v = 0; v < per && ( size_t( a ) * per + v ) * 4 + 3 < gi->rgba.size(); v++ ) {
				const float * p = &gi->rgba[( size_t( a ) * per + v ) * 4];
				if ( p[3] > 0.01f ) {
					for ( int c = 0; c < 3; c++ )
						sum[c] += double( p[c] / p[3] );
					n++;
				}
			}
			for ( int c = 0; c < 3 && n; c++ )
				flat[a][c] = float( sum[c] / double( n ) );
		}
	}

	const auto & pm = r->globalUniforms->projectionMatrix;
	const float p00 = pm[0][0], p11 = pm[1][1];
	// lane MODULES1 route (a): the lamps' shadows in the air from the atlas (features/air/airlampatlas.h); its draw takes
	// its own program, so this one is bound again. The samplers always get their own units (a shadow and a plain
	// sampler on one unit refuse the draw)
	int lampN = 0, lampVis = 0;
	{
		float camW[3];
		for ( int k = 0; k < 3; k++ ) {
			camW[k] = 0.0f;
			for ( int j = 0; j < 3; j++ )
				camW[k] -= vt.rotation( j, k ) * vt.translation[j] / sc;
		}
		wwAirLampAtlasShare( s1Share && wwFogLeakShaderDefine() && rtddgiCellShaderDefine() );	// lane VKAIR17: only a WW_AIR_LEAK program (FOGLEAK + RTDDGI) samples the atlas; stage 1 and 4 read it (s4Share implies s1Share)
		lampN = wwAirLampAtlasFrame( scene, L, camW, p11, H, farD );
		// route (b): the shadowed share a froxel traced on the DDGI volume's BVH; its cubeless lamps read it (mode 2)
		if ( wwAirLampVisMode() == 2 && rtddgiAirRaysFrame( scene, cols, rows, kSlices, nearD, logRatio, distScale ) )
			lampVis = 2;
		prog = r->useProgram( "cell_volair.prog" );
		if ( !prog ) {
			s.last = QStringLiteral( "refused(cell_volair.prog did not link)" );
			restore();
			return;
		}
		prog->uni1i( "volLampVis", lampVis == 2 ? 2 : ( lampN > 0 ? 1 : 0 ) );
		prog->uni1i( "volLampRays", WwCellUnit::AirLampRays );
		prog->uni1i( "volLampN", lampN );
		WW_SWITCH_STATIC( bool, lampPcfRed, wwEnv( "WW_CELL_AIR_LAMPPCF_RED" ).trimmed() == "1" );	// part 18: one atlas tap
		WW_SWITCH_STATIC( bool, nsLampOff, wwEnv( "WW_AIR_NSLAMP_OFF" ).trimmed() == "1" );	// part 24 probe: no air from lamps without the shadow flag
		prog->uni1i( "volLampAtlasRed", ( wwAirLampAtlasRed() & 1 ) | ( lampPcfRed ? 2 : 0 ) | ( wwAirAtlasAllRed() ? 4 : 0 ) | ( nsLampOff ? 8 : 0 ) );
		prog->uni1i( "volLampAtlas", WwCellUnit::AirLampAtlas );
		prog->uni1i( "volLampTable", WwCellUnit::AirLampTable );
		prog->uni1i( "volLampNow", WwCellUnit::AirLampNow );	// part 25 (LampVol): own units, never shared
		prog->uni1i( "volLampHist", WwCellUnit::AirLampHist );
		prog->uni1i( "volStbn", WwCellUnit::AirStbn );
		prog->uni1i( "volLampRed", lampRed );
		prog->uni1i( "volLampVol", 0 );
	}
	const bool csm = wwSunShadowWanted( scene );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kVolTexUnit ) );
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
	prog->uni1i( "volInject", kInjectUnit );
	prog->uni1i( "volTex", kVolTexUnit );
	prog->uni1b( "volOn", false );
	fn->glUniform3i( prog->uniLocation( "volDims" ), cols, rows, kSlices );
	prog->uni2f( "volProj", p00, p11 );
	prog->uni4f( "volSlices", FloatVector4( nearD, logRatio, float( kSlices ), 1.0f ) );
	prog->uni4f( "airMed", FloatVector4( M.sigma0, M.zb, M.invH, zTop ) );
	prog->uni4f( "airLayer", FloatVector4( G.w, G.zn, G.invHn, G.s ) );
	prog->uni4f( "airGround", FloatVector4( G.zg, G.invHg, invTopH, 0.0f ) );	// MODULES1 G2: z = 1 / the top's falloff height
	prog->uni1b( "airSunLayer", !s.sunColumn );	// lane FIX1101A: the sun dimmed by the ground layer only (cell_airmed.glsl airTupSun)
	prog->uni1b( "airEnvFogHue", !s.envHue );	// lane FIX1101A: the env share without the sun glare hue (airEnvColourEnv)
	prog->uni1b( "volVeil", !s.veilPhys );	// lane FARCITYWASH1: the sky-lit share at most the records' fog (airVeilK)
	float alb[3] = { 1.0f, 1.0f, 1.0f };
	if ( !s.greyAlbedo )
		WwAtmoMath::hazeAirAlbedo( alb );
	prog->uni3f( "airAlbedoD", alb[0] - 1.0f, alb[1] - 1.0f, alb[2] - 1.0f );	// lane NIGHTHAZE1
	s.albedoNote = s.greyAlbedo ? QStringLiteral( "grey(red)" )
		: QStringLiteral( "%1,%2,%3" ).arg( double( alb[0] ), 0, 'f', 3 ).arg( double( alb[1] ), 0, 'f', 3 ).arg( double( alb[2] ), 0, 'f', 3 );
	{	// lane NIGHTHAZE1: the haze's glow and the last-resort overrides, the sky's own values (atmosphere.cpp); the red
		// greyalbedo: none (the near air as before)
		WwAtmoAirExtras ax;
		const bool axOn = !s.greyAlbedo && wwAtmoAirExtras( ax );
		prog->uni1i( "airXOn", axOn ? 1 : 0 );
		if ( axOn ) {
			float lv[3];
			for ( int i = 0; i < 3; i++ )
				lv[i] = vt.rotation( i, 0 ) * ax.lightW[0] + vt.rotation( i, 1 ) * ax.lightW[1] + vt.rotation( i, 2 ) * ax.lightW[2];
			const float ll = std::sqrt( lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2] );
			prog->uni3f( "airEmit", ax.glow[0], ax.glow[1], ax.glow[2] );
			prog->uni3f( "airInsc", ax.inscatter[0], ax.inscatter[1], ax.inscatter[2] );
			prog->uni3f( "airDirC", ax.dir[0], ax.dir[1], ax.dir[2] );
			prog->uni3f( "airDirV", lv[0] / std::max( ll, 1e-6f ), lv[1] / std::max( ll, 1e-6f ), lv[2] / std::max( ll, 1e-6f ) );
			prog->uni1f( "airDirExp", ax.dirExp );
			prog->uni1f( "airDirStart", ax.dirStartM * 0.001f / WwAtmoMath::kUnitKm );
		}
		s.albedoNote += axOn ? QStringLiteral( " glow=%1,%2,%3%4" ).arg( double( ax.glow[0] ), 0, 'g', 3 ).arg( double( ax.glow[1] ), 0, 'g', 3 )
			.arg( double( ax.glow[2] ), 0, 'g', 3 ).arg( ax.inscatter[0] + ax.inscatter[1] + ax.inscatter[2] + ax.dir[0] + ax.dir[1] + ax.dir[2] > 0.0f
				? QStringLiteral( " override" ) : QString() ) : QString();
	}
	if ( !( s.red & 65536 ) ) {	// lane FIX1101A (moon): the medium the sky's disc gain reads (none under the red nosky)
		VaPub & pub = vaPub();
		const float m4[4] = { M.sigma0, M.zb, M.invH, zTop }, l4[4] = { G.w, G.zn, G.invHn, G.s };
		std::copy( m4, m4 + 4, pub.med );
		std::copy( l4, l4 + 4, pub.layer );
		pub.ground[0] = G.zg;
		pub.ground[1] = G.invHg;
		pub.t.start();
	}
	{
		/* lane FOGTERRAIN1: the ground layer stands on the low-pass terrain (cell_airmed.glsl airGroundAt): its anchor
		 * rises by the local ground over the fog frame's ground. Exteriors with a layer and a published grid only;
		 * red WW_FOG_TERRAIN_RED=absolute: the absolute anchor */
		const WwFogTerrGrid & tg = wwFogTerrainGrid();
		float gz = 0.0f, gxy[2] = { 0.0f, 0.0f }, gh = 0.0f;
		const bool exterior = !( L && L->interior );
		const bool want = wwFogTerrainWanted();
		if ( want && exterior )
			wwLookdevGroundFrame( scene, gz, gxy, gh );
		if ( want && exterior && G.s > 0.0f )
			wwFogTerrainRequest();	// lane FOGTERRAIN2: the grid's own job runs while asked (shadowset.cpp fogTerrainFrame)
		if ( g.terr && tg.nx == 0 && g.terrGen != tg.gen ) {	// the job retired or the set emptied: free the 4 MB
			if ( !vaShareRelease( g.vkKeys.at( VaVkKeys::Terr ), g.terr, g.terrSh ) )	// VKAIR11: a shared one is the present device's
				fn->glDeleteTextures( 1, &g.terr );
			g.terr = 0;
			g.terrGen = tg.gen;
		}
		const bool flat = tg.gen != 0 && wwFogTerrainFlatAt( tg, gz );
		const bool on = want && exterior && G.s > 0.0f && tg.gen != 0 && tg.nx > 1 && tg.ny > 1 && !flat;
		g.terrOn = on;
		if ( on ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirTerrain ) );
			if ( s1Share ) {	// lane VKAIR11 / Wave 256: 3-layer array (coarse H, fine H, water/wetness mask)
				const VaShareSpec ts { 2, GL_R32F, GL_RED, GL_FLOAT, tg.nx, tg.ny, 3, true, false };
				if ( vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::Terr ), ts, true, g.terr, g.terrSh ) )
					g.terrGen = 0;
			} else if ( vaShareRelease( g.vkKeys.at( VaVkKeys::Terr ), g.terr, g.terrSh ) )
				g.terrGen = 0;
			if ( !g.terr )
				fn->glGenTextures( 1, &g.terr );
			// lane FOGTERRAIN3 / Wave 256: 3-layer array: 0 coarse H, 1 fine H, 2 water/wetness mask (0..1)
			const bool fine = tg.fnx == tg.nx && tg.F.size() == tg.H.size();
			const bool hasWet = tg.W.size() == tg.H.size();
			fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g.terr );
			if ( g.terrGen != tg.gen ) {
				if ( !g.terrSh.shared )	// shared storage is immutable: filled below
					fn->glTexImage3D( GL_TEXTURE_2D_ARRAY, 0, GL_R32F, tg.nx, tg.ny, 3, 0, GL_RED, GL_FLOAT, nullptr );
				fn->glTexSubImage3D( GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, tg.nx, tg.ny, 1, GL_RED, GL_FLOAT, tg.H.data() );
				fn->glTexSubImage3D( GL_TEXTURE_2D_ARRAY, 0, 0, 0, 1, tg.nx, tg.ny, 1, GL_RED, GL_FLOAT,
					fine ? tg.F.data() : tg.H.data() );
				std::vector<float> zeroWet;
				if ( !hasWet )
					zeroWet.assign( tg.H.size(), 0.0f );
				fn->glTexSubImage3D( GL_TEXTURE_2D_ARRAY, 0, 0, 0, 2, tg.nx, tg.ny, 1, GL_RED, GL_FLOAT,
					hasWet ? tg.W.data() : zeroWet.data() );
				fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
				fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
				fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
				fn->glTexParameteri( GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0 );
				g.terrGen = tg.gen;
			}
			prog->uni1i( "airTerr", WwCellUnit::AirTerrain );
			wwFogTerrainXf( tg, false, g.terrXf );
			wwFogTerrainXf( tg, fine, g.terrFineXf );
			if ( !fine )
				wwFogTerrainXf( WwFogTerrGrid(), false, g.terrFineXf );
			g.terrRef = gz;
			prog->uni4f( "airTerrXf", FloatVector4( g.terrXf[0], g.terrXf[1], g.terrXf[2], g.terrXf[3] ) );
			prog->uni4f( "airTerrFineXf", FloatVector4( g.terrFineXf[0], g.terrFineXf[1], g.terrFineXf[2], g.terrFineXf[3] ) );
			prog->uni1f( "airTerrRef", gz );
		}
		prog->uni1i( "airTerrOn", on ? 1 : 0 );
		g.terrNote = on ? QStringLiteral( "on(%1x%2 cell=%3 sigma=%4 ref=%5 job shapes=%6 ms=%7)" ).arg( tg.nx ).arg( tg.ny )
				.arg( tg.cell, 0, 'f', 0 ).arg( kFogTerrSigma, 0, 'f', 0 ).arg( double( gz ), 0, 'f', 1 ).arg( tg.shapes )
				.arg( tg.ms, 0, 'f', 0 )
				// lane FOGTERRAIN3: the fine level's texels (0: none) and the water shapes / raster texels it raised
				+ QStringLiteral( " fine=%1 water=%2 wet=%3" ).arg( tg.fnx == tg.nx ? tg.fnx : 0 ).arg( tg.water ).arg( tg.wet )
			: !want ? QStringLiteral( "off(red absolute)" ) : !exterior ? QStringLiteral( "off(interior)" )
			: !( G.s > 0.0f ) ? QStringLiteral( "off(no ground layer)" ) : flat ? QStringLiteral( "off(flat at the frame's ground)" )
			: QStringLiteral( "off(no terrain heights yet)" );
	}
	g.rfNote = vaRainFog( scene, prog, L && L->interior, g.rfKey, g.rfTail );	// lane CLOUD6e: the rain fog (both grids; RAINFOG2: and the tails)
	prog->uni1b( "volCsm", csm );
	prog->uni1b( "volSunAir", !s.sunPcf );	// lane PERFFIX3: the air's own sun read (cell_volair.frag airSunVis); red sunpcf
	prog->uni1b( "volSunTap", !s.airSoft );	// lane SHAFTS1: one tap; red WW_CELL_AIR_SHADOW_RED=soft
	prog->uni1b( "volSunBead", s.bead );	// lane AIRBEAD1: two reads a sub-step (WW_CELL_AIR_SHADOW=bead)
	prog->uni1i( "volRed", s.red & ~1 );
	/* lane MUSGI1: a sunlit interior's air takes the volume's own E / pi (bit 32), as its surfaces do: the open-field
	 * ratio measures a froxel against an open probe no froxel under a roof stands near, and its clamp at 2 pinned the
	 * lamp-lit and moon-lit air of ConcordMuseum01 to 2 x the sky ambient everywhere (a flat veil). Red
	 * WW_CELL_AIR_RED=intratio (bit 128) keeps FOGENV1's ratio indoors */
	const bool intDirect = L && L->interior && wwCellAsOutdoor( L ) && ( s.leakRed & 128 ) == 0;
	prog->uni1i( "volLeakRed", ( vaLeakBits( L, s.leakRed ) & ~128 ) | ( intDirect ? 32 : 0 ) );	// lane FOGLEAK1 (only a WW_CELL_FOGLEAK program holds it)
	prog->uni1i( "volEnvOccRed", s.openEnv ? 1 : 0 );	// lane DARKAIR1 (only a WW_CELL_RTDDGI program without FOGLEAK holds it)
	prog->uni1f( "volShell", s.shellStep ? 0.0f : 1.0f );
	if ( s.shellStep || s.noAirVol )
		prog->uni1b( "cellGiAirOn", false );	// wwCellLightsUniforms turned it on
	prog->uni1i( "volTerms", s.terms );
	prog->uni1i( "volFarMode", farOn ? 1 : 0 );	// lane FARGRID1: the near pass
	prog->uni1i( "volLayerBase", 0 );
	prog->uni1f( "volJitter", 0.0f );

	/* lane PERF2, temporal: this view (rows sc R | t) and the map from it to the last pass's view,
	 * last = sc' R' R^T (y - t) / sc + t'. Mode 2 when nothing moved (the history read at the same froxel) */
	double curV[3][4];
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ )
			curV[i][j] = double( vt.rotation( i, j ) ) * double( sc );
		curV[i][3] = double( vt.translation[i] );
	}
	const float curGrid[4] = { p00, p11, nearD, logRatio };
	g.tmode = 0;
	if ( temporal ) {
		bool same = g.histOk;
		for ( int i = 0; i < 3 && same; i++ )
			for ( int j = 0; j < 4 && same; j++ )
				same = curV[i][j] == g.prevV[i][j];
		for ( int k = 0; k < 4 && same; k++ )
			same = curGrid[k] == g.prevGrid[k];
		same = same && distScale == g.prevScale;
		g.tmode = same ? 2 : 1;
		float rep[3][4];
		const double s0 = double( sc );
		for ( int i = 0; i < 3; i++ ) {
			double off = g.prevV[i][3];
			for ( int j = 0; j < 3; j++ ) {
				// (sc' R' R^T / sc)[i][j] = sum_k prevV[i][k] curV[j][k] / sc^2
				double m = 0.0;
				for ( int k = 0; k < 3; k++ )
					m += g.prevV[i][k] * curV[j][k];
				m /= s0 * s0;
				rep[i][j] = float( m );
				off -= m * curV[j][3];
			}
			rep[i][3] = float( off );
		}
		for ( int i = 0; i < 3; i++ )
			prog->uni4f_l( prog->uniLocation( "volReproj[%d]", i ), FloatVector4( rep[i][0], rep[i][1], rep[i][2], rep[i][3] ) );
		prog->uni4f( "volPrevGrid", FloatVector4( g.prevGrid[0], g.prevGrid[1], g.prevGrid[2] > 0.0f ? g.prevGrid[2] : 1.0f,
			g.prevGrid[3] > 0.0f ? g.prevGrid[3] : 1.0f ) );
		prog->uni1f( "volPrevScale", g.prevScale );
	}
	prog->uni1i( "volTemporal", g.tmode );
	prog->uni1i( "volQ", int( g.frame & 3u ) );
	{
		// MODULES1 step 5: the sun read of the fresh stratum steps by the golden ratio each refresh, into a running mean
		// (1/4 with a still camera, 1/2 while it moves); red WW_CELL_AIR_SUNJIT_RED=1: the middle, no mean (live)
		const bool red = wwEnv( "WW_CELL_AIR_SUNJIT_RED" ).trimmed() == "1";
		/* lane AIRPERF1 A3: with the camera standing, a layer refreshes its sun / light strata every second 4-frame cycle
		 * (even layers one cycle, odd layers the next) and reads its history in the other: whole draws rest. The jitter
		 * series step once per refresh of a layer (cyc), so each layer still walks the whole series. The running mean
		 * keeps its weight, so a light that changes under a still camera settles in twice the frames. A moving camera
		 * refreshes every cycle, as before. WW_CELL_AIR_SUNRATE=1: the red, every cycle; =2: always every second */
		WW_SWITCH_STATIC( QString, sunRateKey, wwEnv( "WW_CELL_AIR_SUNRATE" ).trimmed() );
		const int sunRate = !temporal || sunRateKey == QLatin1String( "1" ) ? 1 : sunRateKey == QLatin1String( "2" ) || g.tmode == 2 ? 2 : 1;
		const unsigned cyc = ( g.frame >> 2 ) / unsigned( sunRate );
		fn->glUniform2i( prog->uniLocation( "volSunRate" ), sunRate, int( ( g.frame >> 2 ) % unsigned( sunRate ) ) );
		apNote += QStringLiteral( " sunrate=%1%2" ).arg( sunRate ).arg( sunRateKey == QLatin1String( "1" ) ? "(red)" : "" );
		const double k = double( cyc ) * 0.6180339887498949;
		prog->uni1f( "volSunJit", red ? 0.0f : float( k - std::floor( k ) ) - 0.5f );
		prog->uni1f( "volSunBlend", red ? 1.0f : g.tmode == 2 ? 0.25f : 0.5f );
		// part 18: the fresh stratum's sun and lamp samples move inside the column each refresh, Halton (2, 3), into the
		// same running mean (notes/modules1/research/fog_temporal.md); red WW_CELL_AIR_JITTER_RED=1: the centre
		WW_SWITCH_STATIC( bool, jitRed, wwEnv( "WW_CELL_AIR_JITTER_RED" ).trimmed() == "1" );
		auto halton = []( unsigned i, unsigned b ) {
			float f = 1.0f, r = 0.0f;
			for ( ; i > 0; i /= b ) {
				f /= float( b );
				r += f * float( i % b );
			}
			return r;
		};
		const unsigned hi = ( cyc & 15u ) + 1u;
		prog->uni2f( "volJitXY", jitRed || g.tmode == 0 ? 0.0f : halton( hi, 2 ) - 0.5f, jitRed || g.tmode == 0 ? 0.0f : halton( hi, 3 ) - 0.5f );
	}
	prog->uni1b( "volHistOk", temporal && g.histOk );
	prog->uni1i( "volHist", kInjectUnit );
	prog->uni1i( "volHistStrata", temporal ? g.histStrata : 4 );	// MODULES1 item 8: the env walk's strata 4, 5
	prog->uni1i( "volEnvSpread", temporal && g.histStrata == 6 ? 1 : 0 );
	/* lane AIRPERF1 A1: item 8's 2 x 2 column phase put a walking froxel in every pixel quad, and the GPU then runs the
	 * walk's code for the whole quad group: offline (notes/modules1/airperf1/tools/envrate_bench.py) it saved 7 % of the
	 * walk, not 75 %. The walk's frame is now the LAYER's: every froxel of a layer walks on the same frame (one draw
	 * either walks or reads its history), one frame in 8 while the camera stands (nothing can drift), one in 4 while it
	 * moves (the reprojected walk is at most 3 frames old, as item 8's). Same froxels, same history, same answer on a
	 * still camera. WW_CELL_AIR_ENVRATE=dither: the red, item 8's phase; =4 / =8: that rate always */
	{
		WW_SWITCH_STATIC( QString, envRateKey, wwEnv( "WW_CELL_AIR_ENVRATE" ).trimmed() );
		const bool spread = temporal && g.histStrata == 6;
		const int rate = envRateKey == QLatin1String( "dither" ) ? 0 : envRateKey == QLatin1String( "4" ) ? 4
			: envRateKey == QLatin1String( "8" ) ? 8 : g.tmode == 2 ? 8 : 4;
		fn->glUniform2i( prog->uniLocation( "volEnvRate" ), rate, rate ? int( g.frame % unsigned( rate ) ) : 0 );
		apNote += !spread ? QStringLiteral( " envwalk=every-froxel(%1)" ).arg( temporal ? "red envspread" : "no history" )
			: rate ? QStringLiteral( " envwalk=layer/%1" ).arg( rate ) : QStringLiteral( " envwalk=dither/4(red)" );
	}
	{
		const int pf = wwCellPostPathFrame();
		const bool shifted = s.shiftFrame >= 0 && pf >= s.shiftFrame;
		prog->uni3f( "volLightShift", shifted ? s.shift[0] : 0.0f, shifted ? s.shift[1] : 0.0f, shifted ? s.shift[2] : 0.0f );
	}
	/* lane FOGDRIFT1: the near grid's drifting lumps. Exteriors drift; an interior only when it shows the sky (CELL DATA
	 * bit 7), a sealed one stays smooth (amplitude 0: the same froxels as the row off). No wind: lumps, standing still. */
	VaDrift & dr = vd();
	float driftAmp = 0.0f;
	float wind[5] = { 0, 0, 0, 0, 0 };
	const bool hasWind = wwLookdevWind( wind );
	{
		static GLint combined = -1;
		if ( combined < 0 )
			fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &combined );
		// MODULES1 M1 (11-10 audit, physical reason): only a sealed room has no wind; every exterior and open interior drifts
		const bool sealed = L && L->interior && !L->showSky;
		dr.moving = false;
		if ( !dr.on ) {
			dr.note = QStringLiteral( "off" );
		} else if ( dr.red == 2 ) {
			dr.note = QStringLiteral( "smooth(red)" );
		} else if ( !uniI( "cellOn" ) || combined <= kNoiseUnit ) {
			dr.note = QStringLiteral( "none(no cell lights or texture units)" );
		} else if ( sealed ) {
			dr.note = QStringLiteral( "still(sealed interior)" );
		} else if ( G.noiseLink.isEmpty() && dr.red != 7 && wwEnv( "WW_FOG_NOISE_DEFAULT_RED" ).trimmed() != "1" ) {
			// part 22: a weather without groundFog noiseTexture has no lumps (red WW_FOG_NOISE_DEFAULT_RED=1: the shipped default)
			if ( dr.note != QLatin1String( "none(unset)" ) )
				std::fprintf( stderr, "cell fog noise: none (unset)\n" );
			dr.note = QStringLiteral( "none(unset)" );
		} else {
			// MODULES1 part 19: the texture is the weather's linked .dds, else the shipped default (red codenoise: the code's)
			static const QStringList shippedRoots = wwRecxRoots( QStringList(), QString() );
			const QStringList & noiseRoots = G.noiseRoots.isEmpty() ? shippedRoots : G.noiseRoots;
			const QString want = dr.red == 7 ? QStringLiteral( "code" ) : G.noiseLink + QLatin1Char( '|' ) + noiseRoots.join( QLatin1Char( '|' ) );
			bool upload = !g.noise;
			if ( dr.tex.empty() || want != dr.texWant ) {
				dr.texWant = want;
				const QString was = dr.texFrom;
				QString why = QStringLiteral( "red codenoise" );
				if ( dr.red == 7 || !vaNoiseLoad( noiseRoots, G.noiseLink, dr, why ) ) {
					vaNoiseBuild( dr );
					dr.texFrom = QStringLiteral( "code" );
				}
				if ( dr.texFrom != was ) {
					upload = true;
					std::fprintf( stderr, "cell fog noise: %s (%s; %d^3 mean %.6f span %.6f)\n", qPrintable( dr.texFrom ),
						qPrintable( why.trimmed() ), dr.texN, double( dr.mean ), double( dr.span ) );
				}
			}
			if ( s1Share ) {	// lane VKAIR11: the present device's; made again -> uploaded again
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + kNoiseUnit ) );
				const VaShareSpec ns { 1, GL_R8, GL_RED, GL_UNSIGNED_BYTE, dr.texN, dr.texN, dr.texN, true, true };
				if ( vaShareEnsure( fn, g.vkKeys.at( VaVkKeys::Noise ), ns, true, g.noise, g.noiseSh ) )
					upload = true;
			} else if ( vaShareRelease( g.vkKeys.at( VaVkKeys::Noise ), g.noise, g.noiseSh ) )
				upload = true;
			if ( upload ) {
				if ( !g.noise )
					fn->glGenTextures( 1, &g.noise );
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + kNoiseUnit ) );
				fn->glBindTexture( GL_TEXTURE_3D, g.noise );
				fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
				if ( g.noiseSh.shared )
					fn->glTexSubImage3D( GL_TEXTURE_3D, 0, 0, 0, 0, dr.texN, dr.texN, dr.texN, GL_RED, GL_UNSIGNED_BYTE, dr.tex.data() );
				else
					fn->glTexImage3D( GL_TEXTURE_3D, 0, GL_R8, dr.texN, dr.texN, dr.texN, 0, GL_RED, GL_UNSIGNED_BYTE, dr.tex.data() );
				fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
				for ( GLenum w : { GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R } )
					fn->glTexParameteri( GL_TEXTURE_3D, w, GL_REPEAT );
				fn->glTexParameteri( GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0 );
			}
			const bool blows = hasWind && wind[0] > 0;
			if ( blows ) {
				if ( !dr.clock.isValid() )
					dr.clock.start();
				double t = dr.timePinned ? dr.tPin : double( dr.clock.nsecsElapsed() ) * 1e-9;
				// lane FOGVID1: WW_CELL_FOGDRIFT_PATH=1 runs the pinned clock along a WW_RENDER_PATH (frame k at T + k / fps)
				if ( dr.timePinned && wwEnvInt( "WW_CELL_FOGDRIFT_PATH" ) > 0 && wwCellPostPathFps() > 0.0f )
					t += double( wwCellPostPathFrame() ) / double( wwCellPostPathFps() );
				vaDriftAdvance( dr, t, wind );
			}
			dr.moving = blows;
			driftAmp = kDriftAmp / std::max( dr.span, 1e-3f );
			dr.note = QStringLiteral( "on(law=%8 wind=%1 dir=%2 range=%3%9 turb=%4 speed=%5 t=%6%7)" )
				.arg( hasWind ? wind[0] / 255.0 : 0.0, 0, 'f', 3 ).arg( wind[1] / 255.0 * 360.0, 0, 'f', 1 )
				.arg( wind[2] / 255.0 * 180.0, 0, 'f', 1 ).arg( wind[3] / 255.0, 0, 'f', 3 )
				.arg( double( std::hypot( dr.vel[0], dr.vel[1] ) ), 0, 'f', 1 ).arg( dr.tDone, 0, 'f', 3 )
				.arg( !blows ? QStringLiteral( " still(no wind)" ) : QString() )
				.arg( dr.red == 3 ? QStringLiteral( "wobble(red)" ) : QStringLiteral( "game" ) )
				.arg( QStringLiteral( " offset=%1" ).arg( double( wind[4] ), 0, 'f', 2 ) );
		}
	}
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kNoiseUnit ) );
	fn->glBindTexture( GL_TEXTURE_3D, driftAmp > 0.0f ? g.noise : 0 );
	prog->uni1i( "volNoise", kNoiseUnit );
	prog->uni4f( "volDrift", FloatVector4( driftAmp, kDriftFade0, 1.0f / ( kDriftFade1 - kDriftFade0 ), dr.mean ) );
	prog->uni1b( "volDriftSun", dr.red != 4 );	// lane WEATHERBLEND4: the sun's column drifts too (red nosun: not)
	prog->uni1i( "volAirDriftRed", vaDriftRedBits( dr ) );	// lane WEATHERBLEND5: red onesun
	dr.amp = driftAmp;
	for ( int o = 0; o < 2; o++ )
		prog->uni4f_l( prog->uniLocation( "volDriftOfs[%d]", o ), FloatVector4( dr.ofs[o][0], dr.ofs[o][1], dr.ofs[o][2],
			1.0f / ( kDriftTile * ( o ? kDriftDetail : 1.0f ) ) ) );
	wwAirZoneUniforms( scene );	// lane AIRZONE1: the hand-placed volumes' fog (a no-op without the Air zones define)

	/* THE OPTIMISATION (coordinator 10-14; WW_CELL_AIR_OPT, default both): 1 the clustered lights (vaBuildClusters),
	 * 2 the conservative depth skip: stage 0 writes, per froxel column, the farthest and the nearest ray distance of
	 * lane AO1's opaque depth over the column's pixels (one pixel of margin; empty pixels: unbounded); stage 1 skips a
	 * froxel whose PREVIOUS slice already starts past the farthest distance of the column and its 8 neighbours (the
	 * apply's bilinear and its two slices never read it) and writes (0, 1) there, so the integrate stays continuous.
	 * No opaque pass this frame: no skip. The units are always distinct (a sampler2D and an isamplerBuffer on one unit
	 * is a draw-time error). */
	vaCpu.mark( PassTime::CpuAirSetup );
	prog->uni1i( "volClusters", kClusterUnit );
	prog->uni1i( "volGbuf", kGbufUnit );
	prog->uni1i( "volTile", kTileUnit );
	VaClusters cl;
	bool clOn = false;
	double clMs = 0.0;
	// lane GAPLOOK1 (LIGHTSYS-4): the air walks the surfaces' lists (bound by wwCellLightsUniforms above), no build of its own
	// lane FOGPERF1: on with the fog; where the surfaces bound no lists (their clustering off) the air builds its own
	const bool surfCl = wwLookOn( WwLook::AirClusters ) && uniI( "cellClusterOn" );
	prog->uni1b( "volSurfClusters", surfCl );
	prog->uni2f( "volSurfPx", float( vp[2] ) / float( std::max( cols, 1 ) ), float( vp[3] ) / float( std::max( rows, 1 ) ) );
	prog->uni1b( "volSurfRed", surfCl && wwEnvStr( "WW_CELL_AIR_CLUSTERS_RED" ) == QLatin1String( "drop" ) );
	// lane GAPLOOK1 (FOGEXTRAS): the sun's scattering octaves a = b = c = 1/2 (Oz 2013's); red hard: shadows not lifted
	prog->uni4f( "volMs", wwLookOn( WwLook::AirMultiScatter ) ? FloatVector4( 0.5f, 0.5f, 0.5f,
		wwEnvStr( "WW_CELL_AIR_MS_RED" ) == QLatin1String( "hard" ) ? 0.0f : 1.0f ) : FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
	// lane FOGGI1: the sun gate (the far pass keeps it: one program); its evidence, as the shader will read it
	const bool sunGate = !foggiSunRed();
	prog->uni1b( "volSunRoom", sunGate );
	{
		float skyBase = 0.0f;
		uniF( "cellSpecSkyBase", -1, &skyBase, 1 );
		// MODULES1 M1 (11-10 audit, physical reason): cellInterior is an UNSUNLIT interior (a sunlit one reads 0 and gates as an
		// exterior); its directional is the lighting template's, not a sun, so it has no sun to gate
		sunGateNote = !sunGate ? QStringLiteral( "off(red sun)" ) : uniI( "cellInterior" ) ? QStringLiteral( "off(interior)" )
			: QStringLiteral( "on(rooms=%1 sky=%2)" ).arg( uniI( "cellGiOn" ) && uniI( "cellGiRooms" ) ? 1 : 0 )
				.arg( uniI( "cellGiOn" ) && uniI( "cellGiSky" ) && skyBase >= 1.0f ? 1 : 0 );
	}
	// lane GLAREBLOW1: the octaves' a capped by the air's own re-scatter chance (src/features/air/airmsweight.h); red off: a = 1/2
	const bool msMedium = wwEnvStr( "WW_CELL_GLAREBLOW_RED" ) != QLatin1String( "off" );
	prog->uni1b( "volMsMedium", msMedium );
	// MODULES1 R5A-3: the sun's diffusion term in thick air (cell_volair.frag airMsDiffuse); red WW_CELL_AIR_MS_RED=single
	const bool msDiff = wwLookOn( WwLook::AirMultiScatter ) && wwEnvStr( "WW_CELL_AIR_MS_RED" ) != QLatin1String( "single" );
	prog->uni1b( "volMsDiff", msDiff );
	// lane AIRMS1 (AIR-MS-LAMPS): the placed lights' orders >= 2 (WW_CELL_AIR_MS_LAMPS=1, off by default); red off: the term 0
	const bool msLampOn = wwEnvStr( "WW_CELL_AIR_MS_LAMPS" ) == QLatin1String( "1" );
	const bool msLampRed = msLampOn && wwEnvStr( "WW_CELL_AIR_MS_LAMPS_RED" ) == QLatin1String( "off" );
	prog->uni4f( "volMsLamp", msLampOn && !msLampRed ? FloatVector4( airmslamp::kK0, airmslamp::kK1, airmslamp::kA, airmslamp::kS )
		: FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
	// lane AIRBOUNCE1 (AIR-LAMPS-BOUNCE): the placed lights' floor bounce (WW_CELL_AIR_BOUNCE_LAMPS=1, off by default: the
	// loader's WW_CELL_AIR_BOUNCE program holds the term, the off program is the base's); red off: the term 0
	const bool gndLampOn = wwAirBounceShaderDefine();
	const bool gndLampRed = gndLampOn && wwEnvStr( "WW_CELL_AIR_BOUNCE_LAMPS_RED" ) == QLatin1String( "off" );
	prog->uni4f( "volGndLamp", gndLampOn && !gndLampRed
		? FloatVector4( airbouncelamp::kK * airbouncelamp::kAlbedo, airbouncelamp::kM, airbouncelamp::kSb, airbouncelamp::kFloor )
		: FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
	if ( !surfCl && ( s.opt & 1 ) && g.optUnitsOk && ( s.terms & 2 ) && !( s.red & 16 ) && uniI( "cellOn" ) ) {
		const std::vector<float> * sp = wwCellLightSpheres( scene );
		const int nL = uniI( "cellLightCount" );
		float rowV[3][4];
		for ( int k = 0; k < 3; k++ )
			uniF( "cellRow[%d]", k, rowV[k], 4 );
		QElapsedTimer ct;
		ct.start();
		if ( sp && nL > 0 && int( sp->size() / 4 ) == nL
			&& vaBuildClusters( cl, *sp, rowV, distScale, cols, rows, nearD, logRatio, p00, p11, ( s.red & 4096 ) != 0, kSlices ) ) {
			if ( !g.clBuf ) {
				fn->glGenBuffers( 1, &g.clBuf );
				fn->glGenTextures( 1, &g.clTex );
			}
			fn->glBindBuffer( GL_TEXTURE_BUFFER, g.clBuf );
			fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( cl.buf.size() * sizeof( GLint ) ), cl.buf.data(), GL_STREAM_DRAW );
			fn->glBindBuffer( GL_TEXTURE_BUFFER, 0 );
			clOn = true;
		}
		clMs = double( ct.nsecsElapsed() ) / 1.0e6;
	}
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kClusterUnit ) );
	fn->glBindTexture( GL_TEXTURE_BUFFER, clOn ? g.clTex : 0 );
	if ( clOn )
		fn->glTexBuffer( GL_TEXTURE_BUFFER, GL_R32I, g.clBuf );
	fn->glUniform4i( prog->uniLocation( "volClusterDims" ), clOn ? cl.ncx : 0, cl.ncy, kClusterCols, kClusterSlices );
	vaCpu.mark( PassTime::CpuAirClusters );
	WwCellAoTargets ao;
	/* 10-16: stage 0 runs whenever the obscurance pass is there, the skip or not: the surfaces clamp their lookup to the
	 * column's farthest opaque distance (lookdev_fog.glsl wwVolAirAt), so every mode reads the same froxels. */
	const bool tileOn = ( ( s.opt & 2 ) || !( s.red & 2097152 ) ) && g.optUnitsOk && wwCellAoTargets( scene, ao ) && ao.gbuf
		&& ao.w > 0 && ao.h > 0;
	const bool depthOn = tileOn && ( s.opt & 2 );
	g.tileValid = false;
	/* lane VKAIR5: while the view is on Vulkan (WW_VKVIEW_AIRINJECT_RED unset) the tile and stage 0's depth are shared
	 * targets of the present device: the inject's twin (vkairinject.h) draws the tile in place reading the depth in place.
	 * A red flipped live, or a shutdown that dropped the shared names, makes them again (GL's own: the calls as before) */
	const std::uintptr_t tileKey = g.vkKeys.at( VaVkKeys::Tile ), zKey = g.vkKeys.at( VaVkKeys::Z );
	const bool aiShare = WwVkPresent::shareWanted( "WW_VKVIEW_AIRINJECT_RED" );
	if ( tileOn && ( g.tileCols != cols || g.tileRows != rows || !g.tile || g.tileShared != aiShare
		|| ( g.tileShared && !WwVkPresent::sharedTargetIs( tileKey, g.tile ) ) ) ) {
		if ( g.tileShared ) {
			if ( WwVkPresent::sharedTargetIs( tileKey, g.tile ) )
				WwVkPresent::sharedTargetDrop( tileKey );
			g.tile = 0;	// the present device's name: dropped there (or by a shutdown), not deleted here
			g.tileShared = false;
		}
		if ( aiShare ) {
			if ( g.tile ) {
				fn->glDeleteTextures( 1, &g.tile );
				g.tile = 0;
			}
			unsigned t = 0;
			std::string why;
			g.tileShared = WwVkPresent::sharedTarget( tileKey, 0, cols, rows, 1, GL_RG32F, t, why );
			if ( g.tileShared )
				g.tile = t;
			else
				qInfo().noquote() << "vk airinject: the tile stays GL's (" << QString::fromStdString( why ) << ")";
		}
		if ( !g.tileShared ) {
			if ( !g.tile )
				fn->glGenTextures( 1, &g.tile );
			fn->glBindTexture( GL_TEXTURE_2D, g.tile );
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RG32F, cols, rows, 0, GL_RG, GL_FLOAT, nullptr );
		} else {
			fn->glBindTexture( GL_TEXTURE_2D, g.tile );
		}
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
		g.tileCols = cols;
		g.tileRows = rows;
	}
	/* 10-16: stage 0 bounds the columns by the obscurance pass's DEPTH buffer, not its colour. Every depth-tested
	 * fragment of the frame lies at or before that depth (the pass writes depth for the opaque cell-lit draws only, a
	 * subset of the frame's depth writers), while its colour also takes draws that write no depth: a lamp's edge, a
	 * trim drawn over the wall behind it. The wall's fragment, past the colour's distance, read froxels the skip had
	 * left empty (the Z gate's 3 px). Red zcolour: the colour's alpha, as before. */
	const bool zDepth = tileOn && !( s.red & 1048576 ) && ao.depthRb;
	if ( zDepth ) {
		if ( !g.zTex || g.zW != ao.w || g.zH != ao.h || g.zShared != aiShare
			|| ( g.zShared && !WwVkPresent::sharedTargetIs( zKey, g.zTex ) ) ) {
			if ( g.zShared ) {	// lane VKAIR5: as the tile's
				if ( WwVkPresent::sharedTargetIs( zKey, g.zTex ) )
					WwVkPresent::sharedTargetDrop( zKey );
				g.zTex = 0;
				g.zShared = false;
			}
			if ( aiShare ) {
				if ( g.zTex ) {
					fn->glDeleteTextures( 1, &g.zTex );
					g.zTex = 0;
				}
				unsigned t = 0;
				std::string why;
				g.zShared = WwVkPresent::sharedTarget( zKey, 0, ao.w, ao.h, 1, GL_DEPTH24_STENCIL8, t, why );
				if ( g.zShared )
					g.zTex = t;
				else
					qInfo().noquote() << "vk airinject: stage 0's depth stays GL's (" << QString::fromStdString( why ) << ")";
			}
			if ( !g.zShared ) {
				if ( !g.zTex )
					fn->glGenTextures( 1, &g.zTex );
				fn->glBindTexture( GL_TEXTURE_2D, g.zTex );
				// the obscurance pass's own format (celllights.cpp): a depth blit needs the same on both sides
				fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, ao.w, ao.h, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, nullptr );
			} else {
				fn->glBindTexture( GL_TEXTURE_2D, g.zTex );
			}
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
			if ( !g.zFbo )
				fn->glGenFramebuffers( 1, &g.zFbo );
			fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.zFbo );
			fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, g.zTex, 0 );
			g.zW = ao.w;
			g.zH = ao.h;
		}
		if ( !g.zSrc )
			fn->glGenFramebuffers( 1, &g.zSrc );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.zSrc );
		if ( ao.depthTex )	// lane VKAO3: the AO pass's shared depth texture (the view on Vulkan)
			fn->glFramebufferTexture2D( GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, GLuint( ao.depthRb ), 0 );
		else
			fn->glFramebufferRenderbuffer( GL_READ_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GLuint( ao.depthRb ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, g.zFbo );
		fn->glBlitFramebuffer( 0, 0, ao.w, ao.h, 0, 0, ao.w, ao.h, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, 0 );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, 0 );
	}
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kGbufUnit ) );
	fn->glBindTexture( GL_TEXTURE_2D, zDepth ? g.zTex : tileOn ? GLuint( ao.gbuf ) : 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kTileUnit ) );
	fn->glBindTexture( GL_TEXTURE_2D, tileOn ? g.tile : 0 );
	prog->uni1i( "volGbufZ", zDepth ? 1 : 0 );
	prog->uni2f( "volProjZ", pm[2][2], pm[3][2] );
	prog->uni1i( "volDepthSkip", depthOn ? ( ( s.red & 8192 ) ? 2 : 1 ) : 0 );
	if ( tileOn )
		fn->glUniform2i( prog->uniLocation( "volGbufSize" ), ao.w, ao.h );
	for ( int k = 0; k < 3; k++ )
		prog->uni4f_l( prog->uniLocation( "volPhase[%d]", k ), FloatVector4( ph.w[k][0], ph.w[k][1], ph.w[k][2], ph.w[k][3] ) );
	prog->uni4f( "volGi", FloatVector4( ph.gi[0], ph.gi[1], ph.gi[2], ph.gi[3] ) );
	for ( int a = 0; a < 6; a++ )
		prog->uni3f_l( prog->uniLocation( "volFlat[%d]", a ), flat[a][0], flat[a][1], flat[a][2] );

	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.fbo );
	fn->glViewport( 0, 0, cols, rows );
	bool complete = true;
	/* lane PERFFIX3: each stage's glCheckFramebufferStatus is a driver round trip, every frame. Completeness follows the
	 * targets' formats and sizes alone, so a site is asked once per layout (red ask, WW_SETUP_MEMO_CHECK=1: every frame) */
	{
		std::uint64_t lay = 1469598103934665603ull;
		for ( std::uint64_t v : { std::uint64_t( g.texW ), std::uint64_t( g.texH ), std::uint64_t( g.texD ), std::uint64_t( g.half ),
				std::uint64_t( g.tileCols ), std::uint64_t( g.tileRows ), std::uint64_t( g.histCols ), std::uint64_t( g.histRows ),
				std::uint64_t( g.histSlices ), std::uint64_t( temporal ), std::uint64_t( g.mrtOk ), std::uint64_t( g.inject ),
				std::uint64_t( g.integ ), std::uint64_t( g.tile ), std::uint64_t( g.hist[0] ), std::uint64_t( g.hist[1] ),
				std::uint64_t( g.lvHist[0] ), std::uint64_t( g.lvHist[1] ), std::uint64_t( g.lvNow[0] ), std::uint64_t( g.lvNow[1] ) } )
			lay = ( lay ^ v ) * 1099511628211ull;
		if ( lay != g.fbLayout ) {
			g.fbLayout = lay;
			g.fbOk = 0;
		}
	}
	const bool fbAsk = s.askRed || wwSetupMemoChecking();
	auto fbComplete = [&]( int site ) {
		if ( !fbAsk && ( g.fbOk & ( 1 << site ) ) )
			return true;
		const bool ok = fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
		g.fbOk = ok ? ( g.fbOk | ( 1 << site ) ) : ( g.fbOk & ~( 1 << site ) );
		return ok;
	};
	PassTime::subEnd( PassTime::AirPre );
	if ( tileOn ) {
		// stage 0: the columns' opaque distances (the tile off its unit while it is the target)
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kTileUnit ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g.tile, 0 );
		if ( !fbComplete( 0 ) ) {
			complete = false;
		} else {
			prog->uni1i( "volStage", 0 );
			prog->uni1i( "volLayer", 0 );
			PassTime::subBegin( PassTime::AirTile );
			/* lane VKAIR5: on Vulkan the twin draws the quad into the shared tile (GL's program, uniforms and volGbuf as set
			 * above); a refusal (named in the vk airinject line) draws on GL */
			bool aiVk = false;
			if ( aiShare ) {
				std::string why;
				if ( !g.tileShared || !WwVkPresent::sharedTargetIs( tileKey, g.tile ) )
					why = "the tile is not a shared target";
				else {
					WwVkPresent::AirInjectRun run;
					run.prog = prog->id;
					run.wwDefs = prog->wwDefs;
					run.rt = prog->wwDefs.find( "WW_CELL_RTDDGI" ) != std::string::npos;
					run.cols = cols;
					run.rows = rows;
					run.tileKey = tileKey;
					aiVk = WwVkPresent::airInjectRun( run, *fn, why );
				}
				if ( !aiVk )
					WwVkPresent::airInjectOnGl( why.c_str() );
				vaAiSay().runs++;
				vaAiSay().drawn += aiVk ? 1 : 0;
			}
			if ( !aiVk )
				r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			PassTime::subEnd( PassTime::AirTile );
			g.tileValid = true;
		}
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0 );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kTileUnit ) );
		fn->glBindTexture( GL_TEXTURE_2D, g.tile );
	}
	vaCpu.mark( PassTime::CpuAirTile );
	/* lane MODULES1 part 25 (LampVol): stage 4, the lamps' in-scatter a froxel: last frame's pair (the term + its hash,
	 * the history) on AirLampNow / AirLampHist, this frame's pair the targets; then the inject reads this frame's term on
	 * AirLampNow. A framebuffer refusal falls back to the inject's own lamp loop (volLampVol 0), not to no air */
	bool lampRan = false;
	if ( lampVol && complete ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirLampNow ) );
		fn->glBindTexture( GL_TEXTURE_3D, g.lvNow[g.histCur] );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirLampHist ) );
		fn->glBindTexture( GL_TEXTURE_3D, g.lvHist[g.histCur] );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirStbn ) );
		fn->glBindTexture( GL_TEXTURE_2D_ARRAY, g.stbn );
		prog->uni1i( "volStage", 4 );
		prog->uni1b( "volLampHistOk", g.histOk && g.lvOk );
		prog->uni1f( "volLampA", g.tmode == 1 ? 0.2f : 0.1f );
		prog->uni1i( "volFrame", int( g.frame ) );
		const GLenum bufs[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
		fn->glDrawBuffers( 2, bufs );
		PassTime::subBegin( PassTime::AirLampVol );
		lampRan = true;
		/* lane VKAIR16: while stage 4's inputs are shared the walk draws its 64 slices on the present device (vkairlamp.inc:
		 * GL's program, uniforms and units as set above, one crossing, both outs); a refusal (named in the vk airlamp line)
		 * draws GL's loop. GL's tail below runs either way */
		bool alVk = false;
		if ( s4Share ) {
			std::string why;
			const int oi = g.histCur ^ 1;
			const std::uintptr_t histKey = g.vkKeys.at( VaVkKeys::LvHist0 + oi ), nowKey = g.vkKeys.at( VaVkKeys::LvNow0 + oi );
			if ( !WwVkPresent::sharedTargetIs( histKey, g.lvHist[oi] ) )
				why = "the out lvHist is not a shared target";
			else if ( !WwVkPresent::sharedTargetIs( nowKey, g.lvNow[oi] ) )
				why = "the out lvNow is not a shared target";
			else {
				WwVkPresent::AirLampRun run;
				run.prog = prog->id;
				run.wwDefs = prog->wwDefs;
				run.rt = prog->wwDefs.find( "WW_CELL_RTDDGI" ) != std::string::npos;
				run.cols = cols;
				run.rows = rows;
				run.slices = kSlices;
				run.histOutKey = histKey;
				run.nowOutKey = nowKey;
				alVk = WwVkPresent::airLampRun( run, *fn, why );
			}
			if ( !alVk )
				WwVkPresent::airLampOnGl( why.c_str() );
			vaAlSay().runs++;
			vaAlSay().drawn += alVk ? 1 : 0;
		}
		for ( int k = 0; k < kSlices && !alVk; k++ ) {
			fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.lvHist[g.histCur ^ 1], 0, k );
			fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, g.lvNow[g.histCur ^ 1], 0, k );
			if ( k == 0 && !fbComplete( 5 ) ) {
				lampRan = false;
				break;
			}
			prog->uni1i( "volLayer", k );
			r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
		}
		PassTime::subEnd( PassTime::AirLampVol );
		fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0 );
		const GLenum first = GL_COLOR_ATTACHMENT0;
		fn->glDrawBuffers( 1, &first );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirLampNow ) );
		fn->glBindTexture( GL_TEXTURE_3D, lampRan ? g.lvNow[g.histCur ^ 1] : 0 );
	}
	prog->uni1i( "volLampVol", lampRan ? 1 : 0 );
	// lane PERF2: the O(S) integrate (stage 3, 7 layers a draw); red oldint: stage 2, every layer re-summed from 0
	const bool oneSum = g.mrtOk == 1 && !( s.red & 268435456 );
	/* lane VKFAR2: while the view is on Vulkan the integrate (stages 2 / 3) is a compute pass there (vkfog.inc,
	 * volair_integ_cs.hlsl), one crossing a grid, into the shared volume; a refusal draws GL's integrate this frame */
	const std::uintptr_t integKeyF = g.vkKeys.at( VaVkKeys::Integ );
	const bool fogVk = g.injectShared && WwVkPresent::sharedTargetIs( injectKey, g.inject )
		&& WwVkPresent::sharedTargetIs( integKeyF, g.integ );
	if ( fogShare && !fogVk )
		WwVkPresent::fogOnGl( "the inject or the integrated volume is not a shared target" );
	auto fogRun = [&]( int cc, int rr, int base, int layers ) {
		WwVkPresent::FogIntegRun t;
		t.inject = injectKey;
		t.integ = integKeyF;
		t.injectTex = g.inject;
		t.integTex = g.integ;
		t.f32 = !half;
		t.grid[0] = WwVkPresent::FogGrid { cc, rr, base, layers };
		std::string why;
		if ( WwVkPresent::fogIntegRun( t, why ) )
			return true;
		WwVkPresent::fogOnGl( why.c_str() );
		return false;
	};
	for ( int stage = 1; stage <= 2 && complete; stage++ ) {
		prog->uni1i( "volStage", stage == 2 && oneSum ? 3 : stage );
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + kInjectUnit ) );
		fn->glBindTexture( GL_TEXTURE_3D, stage == 2 ? g.inject : temporal ? g.hist[g.histCur] : 0 );
		PassTime::subBegin( stage == 1 ? PassTime::AirInject : PassTime::AirIntegrate );
		/* lane VKAIR14: while stage 1's inputs are shared the |3 reader draws the 64 layers on the present device
		 * (vkairtemporal.inc: GL's program, uniforms and units as set above, one crossing); a refusal (named in the
		 * vk airtemporal line) draws GL's loop */
		bool atVk = false;
		if ( stage == 1 && temporal && s1Share ) {
			std::string why;
			const int oi = g.histCur ^ 1;
			const std::uintptr_t outKey = g.vkKeys.at( VaVkKeys::Hist0 + oi );
			if ( !g.injectShared || !WwVkPresent::sharedTargetIs( injectKey, g.inject ) )
				why = "the inject is not a shared target";
			else if ( !WwVkPresent::sharedTargetIs( outKey, g.hist[oi] ) )
				why = "the out history is not a shared target";
			else {
				WwVkPresent::AirTemporalRun run;
				run.prog = prog->id;
				run.wwDefs = prog->wwDefs;
				run.rt = prog->wwDefs.find( "WW_CELL_RTDDGI" ) != std::string::npos;
				run.cols = cols;
				run.rows = rows;
				run.slices = kSlices;
				run.strata = g.histStrata;
				run.injectKey = injectKey;
				run.histOutKey = outKey;
				atVk = WwVkPresent::airTemporalRun( run, *fn, why );
			}
			if ( !atVk )
				WwVkPresent::airTemporalOnGl( why.c_str() );
			vaAtSay().runs++;
			vaAtSay().drawn += atVk ? 1 : 0;
		}
		/* lane VKAIR21: stage 1 with temporal off (s.temporal off, the MRT refused, red 262144) draws its 64 layers on the
		 * present device while the inject is shared (vkairtemporal.inc's plain instance: GL's program, uniforms and units as set
		 * above, one crossing); a refusal (named in the vk airplain line) draws GL's loop in the last else */
		bool apVk = false;
		if ( stage == 1 && !temporal && apShare ) {
			std::string why;
			if ( !g.injectShared || !WwVkPresent::sharedTargetIs( injectKey, g.inject ) )
				why = "the inject is not a shared target";
			else {
				WwVkPresent::AirTemporalRun run;
				run.prog = prog->id;
				run.wwDefs = prog->wwDefs;
				run.rt = prog->wwDefs.find( "WW_CELL_RTDDGI" ) != std::string::npos;
				run.cols = cols;
				run.rows = rows;
				run.slices = kSlices;
				run.strata = 0;
				run.injectKey = injectKey;
				run.histOutKey = 0;
				run.far = true;
				run.plain = true;
				run.base = 0;
				run.k0 = 0;
				run.k1 = kSlices;
				apVk = WwVkPresent::airTemporalRun( run, *fn, why );
			}
			if ( !apVk )
				WwVkPresent::airPlainOnGl( why.c_str() );
			vaApSay().runs++;
			vaApSay().drawn += apVk ? 1 : 0;
		}
		if ( atVk || apVk ) {
			// lane VKAIR14: the inject and the other history written on the present device (VKAIR21: or the inject alone)
		} else if ( stage == 1 && temporal ) {
			// lane PERF2, temporal: the inject at attachment 0, the four strata of this layer into the other history
			const GLuint out = g.hist[g.histCur ^ 1];
			const GLenum bufs[7] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2, GL_COLOR_ATTACHMENT3,
				GL_COLOR_ATTACHMENT4, GL_COLOR_ATTACHMENT5, GL_COLOR_ATTACHMENT6 };
			const int ns = g.histStrata;	// MODULES1 item 8: 6 with the env walk's strata, 4 = red envspread
			fn->glDrawBuffers( 1 + ns, bufs );
			for ( int k = 0; k < kSlices; k++ ) {
				fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.inject, 0, k );
				for ( int p = 0; p < ns; p++ )
					fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GLenum( GL_COLOR_ATTACHMENT1 + p ), out, 0, p * kSlices + k );
				if ( k == 0 && !fbComplete( 1 ) ) {
					complete = false;
					break;
				}
				prog->uni1i( "volLayer", k );
				r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			}
			for ( int p = 1; p <= ns; p++ )
				fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GLenum( GL_COLOR_ATTACHMENT0 + p ), GL_TEXTURE_2D, 0, 0 );
			const GLenum first = GL_COLOR_ATTACHMENT0;
			fn->glDrawBuffers( 1, &first );
		} else if ( stage == 2 && fogVk && fogRun( cols, rows, 0, kSlices ) ) {
			// lane VKFAR2: the near grid summed on Vulkan
		} else if ( stage == 2 && oneSum ) {
			prog->uni1i( "volCarry", kGbufUnit );
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + kGbufUnit ) );
			for ( int k = 0, c = 0; k < kSlices; k += 7, c++ ) {
				const int n = std::min( 7, kSlices - k );
				GLenum bufs[8];
				for ( int i = 0; i < 7; i++ ) {
					fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GLenum( GL_COLOR_ATTACHMENT0 + i ), i < n ? g.integ : 0, 0, i < n ? k + i : 0 );
					bufs[i] = i < n ? GLenum( GL_COLOR_ATTACHMENT0 + i ) : GLenum( GL_NONE );
				}
				fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT7, GL_TEXTURE_2D, g.carry[( c + 1 ) & 1], 0 );
				bufs[7] = GL_COLOR_ATTACHMENT7;
				fn->glDrawBuffers( 8, bufs );
				fn->glBindTexture( GL_TEXTURE_2D, g.carry[c & 1] );
				if ( k == 0 && !fbComplete( 2 ) ) {
					complete = false;
					break;
				}
				prog->uni1i( "volLayer", k );
				prog->uni1i( "volCount", n );
				r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			}
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			for ( int i = 1; i < 8; i++ )
				fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GLenum( GL_COLOR_ATTACHMENT0 + i ), GL_TEXTURE_2D, 0, 0 );
			const GLenum first = GL_COLOR_ATTACHMENT0;
			fn->glDrawBuffers( 1, &first );
		} else {
			for ( int k = 0; k < kSlices; k++ ) {
				fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, stage == 1 ? g.inject : g.integ, 0, k );
				if ( k == 0 && !fbComplete( stage == 1 ? 3 : 4 ) ) {
					complete = false;
					break;
				}
				prog->uni1i( "volLayer", k );
				r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
			}
		}
		PassTime::subEnd( stage == 1 ? PassTime::AirInject : PassTime::AirIntegrate );
		vaCpu.mark( stage == 1 ? PassTime::CpuAirInject : PassTime::CpuAirInteg );
	}
	prog->uni1i( "volLampVol", 0 );	// part 25: the far grid has no placed lights
	/* lane FARGRID1: THE FAR GRID. The same program and medium on a fixed grid from the handoff to farEnd: the sun
	 * (shadowed by airFarVis: the cascades where they reach, the terrain's shadow-height map, the clouds' input) and
	 * the sky's ambient; no placed lights, no GI grid (neither reaches 250 m), no depth skip. Rebuilt when what it is
	 * built from moves, else every `refresh` frames (the terrain sweep lands in slices); a still view rebuilds the
	 * same numbers: no crawl. Red farjitter: a per-frame slice offset, rebuilt every frame (the stability gate's red). */
	g.farOn = false;
	if ( farOn && complete ) {
		PassTime::subBegin( PassTime::AirFar );
		if ( !g.farQ[0] )
			fn->glGenQueries( 2, g.farQ );
		if ( g.farQPending ) {
			GLuint avail = 0;
			fn->glGetQueryObjectuiv( g.farQ[1], GL_QUERY_RESULT_AVAILABLE, &avail );
			if ( avail || timed ) {
				GLuint64 t0 = 0, t1 = 0;
				fn->glGetQueryObjectui64v( g.farQ[0], GL_QUERY_RESULT, &t0 );
				fn->glGetQueryObjectui64v( g.farQ[1], GL_QUERY_RESULT, &t1 );
				g.farGpuMs = double( t1 - t0 ) / 1.0e6;
				g.farQPending = false;
			}
		}
		std::vector<float> key;
		for ( int i = 0; i < 3; i++ )
			for ( int j = 0; j < 3; j++ )
				key.push_back( vt.rotation( i, j ) );
		key.insert( key.end(), { vt.translation[0], vt.translation[1], vt.translation[2], sc, p00, p11, M.sigma0, M.zb,
			M.invH, zTop, G.w, G.zn, G.invHn, G.s, G.zg, G.invHg, farStart, farEnd, float( s.farTier ), float( s.terms ),
			float( s.red ), csm ? 1.0f : 0.0f } );
		for ( int k = 0; k < 6; k++ )
			key.insert( key.end(), K[k], K[k] + 4 );
		key.insert( key.end(), g.rfKey, g.rfKey + 5 );	// lane CLOUD6e: the rain fog (the map's drift lands at the refresh)
		float sunV[4];
		for ( const char * n : { "cellDirTo", "cellDirColor", "fogSun", "fogSunColour" } ) {
			uniF( n, -1, sunV, 4 );
			key.insert( key.end(), sunV, sunV + 4 );
		}
		WwTerrainShadowMap tm;
		if ( wwTerrainShadowMap( tm ) )
			key.insert( key.end(), { float( tm.tex ), float( tm.elevDeg ), float( tm.azDeg ), float( tm.x0 ), float( tm.y0 ) } );
		const bool jitter = ( s.red & 67108864 ) != 0;
		/* lane AIRPERF1 A4: the refresh of an UNCHANGED view (every `refresh` frames, 8 ms in one frame) is spread over
		 * those frames: each injects a run of layers, the last one sums them all (airfarspread.h; the surfaces read only
		 * the sum, so they keep the last whole grid until then). A changed view (camera, sun, medium) rebuilds whole
		 * in its own frame, as before. Red WW_CELL_AIR_FARSPREAD_RED=1 (live): the whole refresh in one frame */
		WW_SWITCH_STATIC( bool, farSpreadRed, wwEnv( "WW_CELL_AIR_FARSPREAD_RED" ).trimmed() == "1" );
		const bool farMoved = jitter || key != g.farKey;
		const bool farSpread = !farSpreadRed && !farMoved && fp.refresh >= 2;
		const airfar::Share farShare = farSpread ? airfar::spreadShare( g.farAge++, fp.refresh, fp.slices )
			: airfar::Share { 0, fp.slices, true };
		apNote += farSpreadRed ? QStringLiteral( " farspread=off(red)" ) : fp.refresh < 2 ? QStringLiteral( " farspread=off(refresh 1)" )
			: QStringLiteral( " farspread=on(%1 frames, %2)" ).arg( fp.refresh ).arg( farMoved ? "view moved: whole" : "still: in runs" );
		const bool rebuild = farMoved || farSpread || ++g.farAge >= fp.refresh;
		bool farOk = true;
		if ( rebuild ) {
			const float farLog = std::log( farEnd / farStart );
			if ( !g.farQPending )
				fn->glQueryCounter( g.farQ[0], GL_TIMESTAMP );
			fn->glUniform3i( prog->uniLocation( "volDims" ), fp.cols, fp.rows, fp.slices );
			prog->uni4f( "volSlices", FloatVector4( farStart, farLog, float( fp.slices ), 1.0f ) );
			prog->uni1i( "volFarMode", 3 | ( ( s.red & 16777216 ) ? 4 : 0 ) );
			prog->uni1i( "volLayerBase", kSlices );
			if ( lampVis == 2 )
				prog->uni1i( "volLampVis", lampN > 0 ? 1 : 0 );	// route (b) traces the near grid only
			prog->uni1i( "volTemporal", 0 );	// BATCH1: PERF2's history is the near grid's only
			prog->uni1b( "volHistOk", false );
			prog->uni1i( "volTerms", s.terms & 9 );
			prog->uni1i( "volDepthSkip", 0 );
			prog->uni4f( "volDrift", FloatVector4( 0.0f, kDriftFade0, 1.0f, dr.mean ) );	// lane FOGDRIFT1: the far air stays smooth
			fn->glUniform4i( prog->uniLocation( "volClusterDims" ), 0, 0, kClusterCols, kClusterSlices );
			static quint32 frame = 0;
			prog->uni1f( "volJitter", jitter ? float( ( ++frame * 2654435761u ) >> 8 ) / 16777216.0f - 0.5f : 0.0f );
			fn->glViewport( 0, 0, fp.cols, fp.rows );
			for ( int stage = 1; stage <= 2 && farOk; stage++ ) {
				if ( stage == 2 && farShare.sum && fogVk && fogRun( fp.cols, fp.rows, kSlices, fp.slices ) )
					break;	// lane VKFAR2: the far grid summed on Vulkan
				prog->uni1i( "volStage", stage );
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + kInjectUnit ) );
				fn->glBindTexture( GL_TEXTURE_3D, stage == 2 ? g.inject : 0 );
				const int k0 = stage == 1 ? farShare.inj0 : farShare.sum ? 0 : fp.slices, k1 = stage == 1 ? farShare.inj1 : fp.slices;	// AIRPERF1 A4
				/* lane VKAIR20: stage 1's run of layers on the present device (GL's program, uniforms and units as set above, one
				 * crossing); a refusal (named in the vk airfar line) draws GL's loop; an empty run (the sum frame) asks nothing */
				bool afVk = false;
				if ( stage == 1 && afShare && k1 > k0 ) {
					std::string why;
					if ( !fogVk )
						why = "the inject or the integrated volume is not a shared target";
					else {
						WwVkPresent::AirTemporalRun run;
						run.prog = prog->id;
						run.wwDefs = prog->wwDefs;
						run.rt = prog->wwDefs.find( "WW_CELL_RTDDGI" ) != std::string::npos;
						run.cols = fp.cols;
						run.rows = fp.rows;
						run.slices = fp.slices;
						run.injectKey = injectKey;
						run.far = true;
						run.base = kSlices;
						run.k0 = k0;
						run.k1 = k1;
						afVk = WwVkPresent::airTemporalRun( run, *fn, why );
					}
					if ( !afVk )
						WwVkPresent::airFarOnGl( why.c_str() );
					vaAfSay().runs++;
					vaAfSay().drawn += afVk ? 1 : 0;
				}
				for ( int k = k0; k < k1 && !afVk; k++ ) {
					fn->glFramebufferTextureLayer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, stage == 1 ? g.inject : g.integ, 0, kSlices + k );
					if ( k == k0 && !fbComplete( stage == 1 ? 5 : 6 ) ) {
						farOk = false;
						break;
					}
					prog->uni1i( "volLayer", k );
					r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
				}
			}
			if ( !g.farQPending ) {
				fn->glQueryCounter( g.farQ[1], GL_TIMESTAMP );
				g.farQPending = true;
			}
			if ( timed && g.farQPending ) {
				GLuint64 t0 = 0, t1 = 0;
				fn->glGetQueryObjectui64v( g.farQ[0], GL_QUERY_RESULT, &t0 );
				fn->glGetQueryObjectui64v( g.farQ[1], GL_QUERY_RESULT, &t1 );
				g.farGpuMs = double( t1 - t0 ) / 1.0e6;
				g.farQPending = false;
			}
			g.farKey = farOk ? key : std::vector<float>();
			if ( farShare.sum || !farOk ) {	// AIRPERF1 A4: a run of layers is not a build yet
				g.farAge = 0;
				g.farBuilds++;
			}
		}
		g.farOn = farOk;
		g.farCols = fp.cols;
		g.farRows = fp.rows;
		g.farSlices = fp.slices;
		g.farStart = farStart;
		g.farLog = std::log( farEnd / farStart );
		PassTime::subEnd( PassTime::AirFar );
		vaCpu.mark( PassTime::CpuAirFar );
	}
	WwVkPresent::fogSay( fogShare, "red WW_VKVIEW_FOG_RED=1 or WW_VKVIEW_AIR_RED=1, or the view not on Vulkan" );	// lane VKFAR2
	vaAiSayLine( aiShare );	// lane VKAIR5
	vaAtSayLine( s1Share );	// lane VKAIR14
	vaAfSayLine( afShare );	// lane VKAIR20
	vaApSayLine( apShare );	// lane VKAIR21
	vaAlSayLine( s4Share );	// lane VKAIR16
	PassTime::subBegin( PassTime::AirPost );
	// the numbers the dump echoes, read before the program stops
	float cellRowV[3][4], cellDirColV[3] = { 0, 0, 0 }, cellDirToV[3] = { 0, 0, 0 };
	for ( int k = 0; k < 3; k++ )
		uniF( "cellRow[%d]", k, cellRowV[k], 4 );
	uniF( "cellDirColor", -1, cellDirColV, 3 );
	uniF( "cellDirTo", -1, cellDirToV, 3 );
	const int cellOnV = uniI( "cellOn" ), cellHasDirV = uniI( "cellHasDir" ), cellLightCountV = uniI( "cellLightCount" );
	const int cellGiOnV = uniI( "cellGiOn" ), cellHasDalcV = uniI( "cellHasDalc" ), cellExtDalcV = uniI( "cellExtDalc" );
	const int cellGiAirOnV = uniI( "cellGiAirOn" );
	r->stopProgram();
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kInjectUnit ) );
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kNoiseUnit ) );
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kClusterUnit ) );
	fn->glBindTexture( GL_TEXTURE_BUFFER, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kGbufUnit ) );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + kTileUnit ) );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirTerrain ) );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirLampNow ) );	// part 25
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirLampHist ) );
	fn->glBindTexture( GL_TEXTURE_3D, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirStbn ) );
	fn->glBindTexture( GL_TEXTURE_2D_ARRAY, 0 );
	if ( !complete ) {
		s.last = QStringLiteral( "refused(froxel framebuffer incomplete)" );
		restore();
		return;
	}
	g.ready = true;
	g.doc = scene->nifModel;
	if ( temporal ) {
		g.histCur ^= 1;
		g.histOk = true;
		g.lvOk = lampRan;	// part 25: the lamps' history is this frame's only if stage 4 drew it
		g.frame++;
		if ( pathFrame >= 0 ) {
			g.pathDone = pathFrame;
			g.pathGen = vaPathGen;
		}
		std::copy( &curV[0][0], &curV[0][0] + 12, &g.prevV[0][0] );
		std::copy( curGrid, curGrid + 4, g.prevGrid );
		g.prevScale = distScale;
		// an interactive window paints until every stratum is fresh (3 more frames after a paint of its own)
		if ( s.settlePending )
			s.settlePending = false;
		else
			s.settleLeft = lampRan ? 8 : 3;	// part 25: the lamps' history ramp (N 4 -> 12) needs more frames than the strata
	}
	g.near = nearD;
	g.logRatio = logRatio;
	g.med[0] = M.sigma0;
	g.med[1] = M.zb;
	g.med[2] = M.invH;
	g.med[3] = zTop;
	const float layerV[4] = { G.w, G.zn, G.invHn, G.s }, groundV[4] = { G.zg, G.invHg, invTopH,
		vaSunDifRed() ? 0.0f : 1.0f + std::clamp( ph.gi[3], -0.9f, 0.9f ) };	// MODULES1 G3: w = 1 + the phase g
	std::copy( layerV, layerV + 4, g.layer );
	std::copy( groundV, groundV + 4, g.ground );
	vaSkyEcho( g.med, g.layer, g.ground, fogView[3] );	// MODULES1 G4: the camera's sky through the air
	std::copy( &ph.w[0][0], &ph.w[0][0] + 12, &g.phase[0][0] );	// lane VOLPART1
	std::copy( ph.gi, ph.gi + 4, g.gi );
	g.csm = csm;
	double ms = -1.0;
	if ( timed ) {
		fn->glFinish();
		ms = double( timer.nsecsElapsed() ) / 1.0e6;
	}
	s.last = QStringLiteral( "on(%1x%2x%3 near=%4 far=%5 sigma0=%6 zb=%7 H=%8 top=%9 phase=%10 tint=%11,%12,%13 lights=%14 "
		"gi=%15 csm=%16 terms=%17 red=%18 ms=%19 octaves=%20 lampms=%21 lampgnd=%22)" )
		.arg( cols ).arg( rows ).arg( kSlices ).arg( double( nearD ), 0, 'f', 1 ).arg( double( farD ), 0, 'f', 1 )
		.arg( double( M.sigma0 ), 0, 'g', 6 ).arg( double( M.zb ), 0, 'f', 1 )
		.arg( M.invH > 0.0f ? QString::number( double( 1.0f / M.invH ), 'f', 1 ) : QStringLiteral( "uniform" ) )
		.arg( double( zTop ), 0, 'f', 1 ).arg( medNote )
		.arg( double( ph.gi[0] ), 0, 'f', 4 ).arg( double( ph.gi[1] ), 0, 'f', 4 ).arg( double( ph.gi[2] ), 0, 'f', 4 )
		.arg( cellLightCountV ).arg( cellGiOnV ).arg( csm ? 1 : 0 ).arg( s.terms ).arg( s.red ).arg( ms, 0, 'f', 3 )
		.arg( !wwLookOn( WwLook::AirMultiScatter ) ? QStringLiteral( "off" )
			: ( msMedium ? QStringLiteral( "medium" ) : QStringLiteral( "half(red)" ) )
				+ ( msDiff ? QStringLiteral( " msdiff=on" ) : QStringLiteral( " msdiff=single(red)" ) ) )
		.arg( !msLampOn ? QStringLiteral( "off" ) : msLampRed ? QStringLiteral( "off(red)" ) : QStringLiteral( "on" ) )
		.arg( !gndLampOn ? QStringLiteral( "off" ) : gndLampRed ? QStringLiteral( "off(red)" ) : QStringLiteral( "on" ) );
	// the optimisation's echo: the mode, the clusters (all / non-empty / mean list over the non-empty), the CPU build,
	// the depth skip (0 off, 1 on, 2 the red)
	/* lane AIRPERF1 A6: the list numbers are those of the lists the air WALKS. With the surfaces' clustered lists on
	 * (volSurfClusters) the air builds none of its own, and this line printed clusters=0 nonempty=0 meanlist=0.00 as
	 * if it looped every light: now lists=surfaces(...) with the surfaces' own numbers (their build's echo; nonempty is
	 * refs / mean list, to the echo's one decimal). lists=air: the air's own clusters; lists=flat: every light a froxel */
	int lsClusters = clOn ? cl.ncx * cl.ncy * cl.ncz : 0, lsNonEmpty = clOn ? cl.nonEmpty : 0;
	double lsMean = clOn && cl.nonEmpty ? double( cl.refs ) / double( cl.nonEmpty ) : 0.0;
	QString listTag = clOn ? QStringLiteral( "air" ) : QStringLiteral( "flat(%1 lights a froxel)" ).arg( cellLightCountV );
	if ( surfCl ) {
		static const QRegularExpression re( QStringLiteral( "cell cluster: (\\d+)x(\\d+) tiles of \\d+ px x (\\d+) slices, (\\d+) lights, "
			"refs (\\d+), mean list ([0-9.]+), max list (\\d+), clusters over the cap (\\d+)" ) );
		const QRegularExpressionMatch m = re.match( wwCellClusterEcho() );
		listTag = QStringLiteral( "surfaces(no echo yet)" );
		if ( m.hasMatch() ) {
			lsClusters = m.captured( 1 ).toInt() * m.captured( 2 ).toInt() * m.captured( 3 ).toInt();
			lsMean = m.captured( 6 ).toDouble();
			lsNonEmpty = lsMean > 0.0 ? int( m.captured( 5 ).toDouble() / lsMean + 0.5 ) : 0;
			listTag = QStringLiteral( "surfaces(tiles=%1x%2x%3 lights=%4 refs=%5 maxlist=%6 overcap=%7)" ).arg( m.captured( 1 ), m.captured( 2 ),
				m.captured( 3 ), m.captured( 4 ), m.captured( 5 ), m.captured( 7 ), m.captured( 8 ) );
		}
	}
	const QString optNote = QStringLiteral( "opt=%1 lists=" ).arg( s.opt ) + listTag
		+ QStringLiteral( " clusters=%2 nonempty=%3 meanlist=%4 buildms=%5 depthskip=%6 zsource=%7 farclamp=%8 temporal=%9" )
		.arg( lsClusters ).arg( lsNonEmpty )
		.arg( lsMean, 0, 'f', 2 ).arg( clMs, 0, 'f', 3 )
		.arg( depthOn ? ( ( s.red & 8192 ) ? 2 : 1 ) : 0 )
		.arg( !tileOn ? QStringLiteral( "none" ) : zDepth ? QStringLiteral( "depth" ) : QStringLiteral( "colour" ) )
		.arg( g.tileValid && !( s.red & 2097152 ) ? 1 : 0 )
		.arg( g.tmode )	// lane PERF2: 0 the 4 sub-steps, 1 temporal reprojected, 2 temporal, camera unchanged
		+ ( g.pathDone >= 0 ? QStringLiteral( " histpath=%1" ).arg( g.pathDone ) : QString() );	// VOLAIRPATH1
	// the ground layer's echo: what was applied (the near share, the strength, thickness and anchor) and its source
	const QString groundNote = QStringLiteral( "nearw=%1 ground=%2 thick=%3 zg=%4 terrain=%7 recx=%5%6" )
		.arg( double( G.w ), 0, 'f', 2 ).arg( double( G.s ), 0, 'g', 4 )
		.arg( G.invHg > 0.0f ? double( 1.0f / G.invHg ) : 0.0, 0, 'f', 1 ).arg( double( G.zg ), 0, 'f', 1 )
		.arg( QString( G.recx ).replace( QLatin1Char( ' ' ), QLatin1Char( '_' ) ) )
		.arg( G.conflict.isEmpty() ? QString() : G.conflict.startsWith( QStringLiteral( "conflict:" ) ) ? QStringLiteral( " recxconflict=1" )
			: QStringLiteral( " recxoverride=1" ) ).arg( g.terrNote );
	// lane FARGRID1: the far grid's echo (the grid, its range, builds, GPU ms of its last build, the volumes' bytes)
	const double volMb = double( g.texW ) * g.texH * g.texD * 16.0 * 2.0 / ( 1024.0 * 1024.0 );
	const QString farNote = QStringLiteral( "farsrc=%1 " ).arg( QLatin1StringView( s.farSrc ) ) + ( !farOn ? QStringLiteral( "far=off(tier=%1%2)" ).arg( s.farTier )
			.arg( s.farTier > 0 ? QStringLiteral( " handoff=%1 end=%2" ).arg( double( kFarHandoff ), 0, 'f', 0 ).arg( double( farEnd ), 0, 'f', 0 ) : QString() )
		: QStringLiteral( "far=on(tier=%1 %2x%3x%4 start=%5 end=%6 refresh=%7 builds=%8 gpums=%9 volmb=%10 terrain=%11)" )
			.arg( s.farTier ).arg( fp.cols ).arg( fp.rows ).arg( fp.slices ).arg( double( farStart ), 0, 'f', 0 )
			.arg( double( farEnd ), 0, 'f', 0 ).arg( fp.refresh ).arg( g.farBuilds ).arg( g.farGpuMs, 0, 'f', 3 )
			.arg( volMb, 0, 'f', 1 ).arg( [] { WwTerrainShadowMap t; return wwTerrainShadowMap( t ) ? 1 : 0; }() ) );
	// SHAFTS1b census: the ground extinction each medium holds and the clear-day visibility they leave (Koschmieder
	// 3.912 / beta; the surfaces see the larger of the two, atmo_apfog.glsl's min of the transmittances)
	const double airKm = double( M.sigma0 ) * kUnitsPerKm, apKm = apHazeKm > 0.0f ? double( apHazeKm + WwAtmoMath::kRay[1] + WwAtmoMath::kMieE ) : 0.0;
	const QString hazeNote = QStringLiteral( "haze=(src=%6 air=%1/km ap=%2/km vis=%3km apcut=%4%5)" ).arg( airKm, 0, 'f', 3 )
		.arg( apKm, 0, 'f', 3 ).arg( 3.912 / std::max( std::max( airKm, apKm ), 1e-4 ), 0, 'f', 1 ).arg( M.apCut ? 1 : 0 )
		.arg( s.apStackRed ? QStringLiteral( ",RED=apstack" ) : QString() ).arg( QLatin1StringView( wwAtmoHazeSource() ) );
	/* lane AIRPERF1 A7 telemetry: the air at the STREET (haze=(air=...) is the density aloft, under a ground layer a
	 * quarter of the street's), the record's street fit, the sky's share, and the air's transmittance against the
	 * record's fog (1 - alpha) at 500 / 1000 / 2000 / 4000 units; light = the share of the air's own light the min
	 * with the sky's air leaves at 2000 units (0 = the air is not seen at all) */
	QString fitNote;
	{
		const double rhoSt = ( 1.0 - G.w ) * vaB( G.zg, M.zb, M.invH ) + G.w * vaB( G.zg, G.zn, G.invHn ) + G.s;
		const double stU = double( M.sigma0 ) * rhoSt, zLow = M.band ? double( M.zb ) - 10.0 : 0.0;
		fitNote = QStringLiteral( " fit=(rule=%1 street=%2/km record=%3/km sky=%4/km T air/game" )
			.arg( M.apCut ? QStringLiteral( "apcut(red)" ) : M.apShare > 0.0f ? QStringLiteral( "full" ) : QStringLiteral( "full(no sky share)" ) )
			.arg( stU * kUnitsPerKm, 0, 'f', 3 ).arg( double( M.sStreet ) * kUnitsPerKm, 0, 'f', 3 ).arg( apKm, 0, 'f', 3 );
		for ( const double d : { 500.0, 1000.0, 2000.0, 4000.0 } )
			fitNote += QStringLiteral( " %1:%2/%3" ).arg( d, 0, 'f', 0 ).arg( std::exp( -stU * d ), 0, 'f', 3 )
				.arg( 1.0 - vaGameAlpha( K, d, zLow ), 0, 'f', 3 );
		const double tA = std::exp( -stU * 2000.0 ), tS = std::exp( -apKm / kUnitsPerKm * 2000.0 );
		fitNote += QStringLiteral( " light=%1)" ).arg( tA < 1.0 ? ( 1.0 - std::min( 1.0, tA / tS ) ) / ( 1.0 - tA ) : 0.0, 0, 'f', 2 );
		/* lane AIRPERF1 A8 telemetry: the physicalWeather switch of the two entries, who decides each part (record |
		 * recx), the file's numbers as read and the density they give: base aloft, at the layer's floor, and T there */
		fitNote += QStringLiteral( " phys=(switch=atmosphere:%1,groundFog:%2%3 base=%4 vis=%5m base=%6/km layer=%7 strength=%8 thickness=%9" )
			.arg( physAtmoKey ? "on" : "off" ).arg( G.physKey ? "on" : "off" ).arg( vaFitWthrRed() ? QStringLiteral( ",RED=wthr" ) : QString() )
			.arg( physBase ? "recx" : "record" ).arg( double( physVisM ), 0, 'f', 0 ).arg( double( M.sigma0 ) * kUnitsPerKm, 0, 'f', 3 )
			.arg( G.derived || !( G.s > 0.0f ) ? "record" : G.phys ? "recx(ontop)" : "recx(street kept)" )
			.arg( double( G.s ), 0, 'g', 4 ).arg( G.invHg > 0.0f ? double( 1.0f / G.invHg ) : 0.0, 0, 'f', 0 )
			+ QStringLiteral( " heights=%1 colours=record street=%2/km T" ).arg( physBase ? "recx(even)" : "record" ).arg( stU * kUnitsPerKm, 0, 'f', 3 );
		for ( const double d : { 500.0, 1000.0, 2000.0, 4000.0 } )
			fitNote += QStringLiteral( " %1:%2" ).arg( d, 0, 'f', 0 ).arg( std::exp( -stU * d ), 0, 'f', 4 );
		fitNote += QStringLiteral( ")" );
	}
	s.last.chop( 1 );
	s.last += QStringLiteral( " " ) + optNote + QStringLiteral( " " ) + groundNote + QStringLiteral( " " ) + farNote + QStringLiteral( " " ) + hazeNote + fitNote
		+ ( dr.on ? QStringLiteral( " drift=" ) + dr.note : QString() ) + QStringLiteral( " sungate=" ) + sunGateNote
		+ QStringLiteral( " rainfog=" ) + g.rfNote
		+ QStringLiteral( " fogleak=%1(red=%2)" ).arg( !wwFogLeakShaderDefine() ? "off" : vaLeakBits( L, s.leakRed ) == s.leakRed ? "live" : "compiled,old-path" ).arg( vaLeakBits( L, s.leakRed ) ) +QStringLiteral( " intenv=%1" ).arg( L && L->interior && wwCellAsOutdoor( L ) ? ( ( s.leakRed & 128 ) ? "ratio(red)" : "direct" ) : "n/a" )	// lane FOGLEAK1
		+ QStringLiteral( " veil=%1" ).arg( s.veilPhys ? "phys" : "record" )	// lane FARCITYWASH1
		+ QStringLiteral( " albedo=" ) + s.albedoNote	// lane NIGHTHAZE1
		+ QStringLiteral( " fogleak=%1(red=%2)" ).arg( wwFogLeakShaderDefine() ? "on" : "off" ).arg( s.leakRed )	// lane FOGLEAK1
		+ QStringLiteral( " envocc=%1" ).arg( !wwAirSkyViewShaderDefine() ? "off" : s.openEnv ? "red(open)" : "sky" )	// lane DARKAIR1
		// lane PERFFIX3: the grid preset, the integrated volume's format, the sun's read in the air, the uniform reads
		// (from the mirror / asked / mirror stale under WW_SETUP_MEMO_CHECK=1) and the entry state (noted / asked, stale)
		+ QStringLiteral( " grid=%1 vol=%2 sunread=%3 reads=%4/%5/%6 state=%7%8" ).arg( s.grid ).arg( g.half ? "16f" : "32f" )
			.arg( s.sunPcf ? "pcf(red)" : s.airSoft ? "air(soft red)" : s.bead ? "air(tap x2)" : "air(tap)" ).arg( s.mirrorKept ).arg( s.mirrorAsked ).arg( s.mirrorStale )
			.arg( s.stateNoted ? "noted" : "asked" ).arg( s.stateStale ? QStringLiteral( "(stale)" ) : QString() )
		+ apNote	// lane AIRPERF1
		+ QStringLiteral( ")" );

	{	// MODULES1 10b-3: the env strata at the cards cellfxlit.cpp named (one texel each: a new set, then every 600 frames)
		VaEnvProbe & ep = vaEnvProbe();
		ep.held = temporal && g.histStrata == 6 && g.hist[g.histCur] != 0;
		if ( ep.n > 0 && ep.held && ( ep.dirty || g.frame % 600u == 0u ) ) {
			ep.dirty = false;
			const Transform & pv = scene->view;
			fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
			for ( int i = 0; i < ep.n; i++ ) {
				const Vector3 q = pv * Vector3( ep.world[i][0], ep.world[i][1], ep.world[i][2] );
				const float d = q.length();
				ep.state[i] = 1;
				if ( !( q[2] < 0.0f ) || d <= nearD )
					continue;
				const float pu = 0.5f + 0.5f * p00 * q[0] / -q[2], pv2 = 0.5f + 0.5f * p11 * q[1] / -q[2];
				const float fk = std::log( d / nearD ) / logRatio * float( kSlices );
				if ( pu < 0.0f || pu >= 1.0f || pv2 < 0.0f || pv2 >= 1.0f || fk >= float( kSlices ) )
					continue;
				const int x = std::min( int( pu * float( cols ) ), cols - 1 ), y = std::min( int( pv2 * float( rows ) ), rows - 1 );
				const int k = std::min( int( fk ), kSlices - 1 );
				float h0[4] = { 0.0f, 0.0f, 0.0f, 0.0f }, h1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				WwSync::Wait wwWait( WwSync::ReadPixels );	// a new set, then every 600 frames
				fn->glFramebufferTextureLayer( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.hist[g.histCur], 0, 4 * kSlices + k );
				fn->glReadPixels( x, y, 1, 1, GL_RGBA, GL_FLOAT, h0 );
				fn->glFramebufferTextureLayer( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, g.hist[g.histCur], 0, 5 * kSlices + k );
				fn->glReadPixels( x, y, 1, 1, GL_RGBA, GL_FLOAT, h1 );
				ep.cell[i][0] = x;
				ep.cell[i][1] = y;
				ep.cell[i][2] = k;
				ep.fade[i] = h0[3];
				ep.r[i] = h1[1];
				ep.state[i] = h1[2] > 0.9999f ? 2 : 3;
			}
		}
	}
	/* WW_CELL_AIR_DUMP=<file>: int32 cols rows slices; the injected and the integrated volumes (cols x rows RGBA float
	 * per layer, layer 0 first, bottom row first); <file>.txt the numbers an independent rebuild needs */
	if ( !s.dump.isEmpty() ) {
		// lane PERF2 gates: WW_CELL_AIR_DUMP_FRAMES=1 keeps one file per camera-path frame (<file>.<frame>)
		WW_SWITCH_STATIC( bool, perFrame, qEnvironmentVariableIntValue( "WW_CELL_AIR_DUMP_FRAMES" ) == 1 );
		const int pf = wwCellPostPathFrame();
		QFile f( perFrame && pf >= 0 ? s.dump + QStringLiteral( ".%1" ).arg( pf, 3, 10, QLatin1Char( '0' ) ) : s.dump );
		if ( f.open( QIODevice::WriteOnly ) ) {
			const qint32 hd[3] = { cols, rows, kSlices };
			f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
			std::vector<float> layer( size_t( cols ) * size_t( rows ) * 4 );
			fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
			fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
			for ( GLuint tex : { g.inject, g.integ } )
				for ( int k = 0; k < kSlices; k++ ) {
					fn->glFramebufferTextureLayer( GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, tex, 0, k );
					fn->glReadPixels( 0, 0, cols, rows, GL_RGBA, GL_FLOAT, layer.data() );
					f.write( reinterpret_cast<const char *>( layer.data() ), qint64( layer.size() * sizeof( float ) ) );
				}
		}
		QFile t( s.dump + QStringLiteral( ".txt" ) );
		if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			auto v = [&]( const float * a, int n ) { QStringList l; for ( int i = 0; i < n; i++ ) l << QString::number( double( a[i] ), 'g', 9 ); return l.join( ' ' ); };
			const float airV[4] = { M.sigma0, M.zb, M.invH, zTop };
			const float sl[2] = { nearD, logRatio }, pr[2] = { p00, p11 };
			QString o;
			o += QStringLiteral( "dims %1 %2 %3\nviewport %4 %5 %6 %7\n" ).arg( cols ).arg( rows ).arg( kSlices ).arg( vp[0] ).arg( vp[1] ).arg( W ).arg( H );
			o += QStringLiteral( "slices %1\nproj %2\n" ).arg( v( sl, 2 ), v( pr, 2 ) );
			for ( int k = 0; k < 6; k++ )
				o += QStringLiteral( "fogK%1 %2\n" ).arg( k ).arg( v( K[k], 4 ) );
			o += QStringLiteral( "fogView %1\nfogSun %2\nfogSunColour %3\nfogDistScale %4\n" ).arg( v( fogView, 4 ), v( fogSun, 4 ), v( fogSunCol, 4 ), v( &distScale, 1 ) );
			o += QStringLiteral( "airMed %1\nband %2\nsceneTopW %3\ncamZw %4\n" ).arg( v( airV, 4 ) ).arg( M.band ? 1 : 0 )
				.arg( double( topW ), 0, 'g', 9 ).arg( double( camZw ), 0, 'g', 9 );
			o += QStringLiteral( "medium %1\n" ).arg( v( med, 12 ) );
			for ( int k = 0; k < 3; k++ )
				o += QStringLiteral( "phase%1 %2\n" ).arg( k ).arg( v( ph.w[k], 4 ) );
			o += QStringLiteral( "gi %1\n" ).arg( v( ph.gi, 4 ) );
			o += QStringLiteral( "cellOn %1\ncellInterior %2\ncellHasDir %3\ncellLightCount %4\ncellGiOn %5\ncellHasDalc %6\ncellExtDalc %7\n" )
				.arg( cellOnV ).arg( L && L->interior ? 1 : 0 ).arg( cellHasDirV ).arg( cellLightCountV ).arg( cellGiOnV )
				.arg( cellHasDalcV ).arg( cellExtDalcV );
			o += QStringLiteral( "cellGiAirOn %1\n" ).arg( cellGiAirOnV );
			for ( int k = 0; k < 3; k++ )
				o += QStringLiteral( "cellRow%1 %2\n" ).arg( k ).arg( v( cellRowV[k], 4 ) );
			o += QStringLiteral( "cellDirColor %1\ncellDirTo %2\n" ).arg( v( cellDirColV, 3 ), v( cellDirToV, 3 ) );
			o += QStringLiteral( "csm %1\nterms %2\nred %3\nmedNote %4\nms %5\n" ).arg( csm ? 1 : 0 )
				.arg( s.terms ).arg( s.red ).arg( medNote ).arg( ms, 0, 'f', 3 );
			o += QStringLiteral( "opt %1\n" ).arg( optNote );
			// lane FOGDRIFT1: the density factor 1 + amp x fade x (a + 0.5 fade b) / 1.5, a b = noise - mean (cell_volair.frag airDrift)
			o += QStringLiteral( "drift %1 amp %2 mean %3 span %4 fade %5 %6 tile %7 %8 ofs %9 %10 %11 %12 %13 %14\n" ).arg( dr.note )
				.arg( double( driftAmp ), 0, 'g', 9 ).arg( double( dr.mean ), 0, 'g', 9 ).arg( double( dr.span ), 0, 'g', 9 )
				.arg( double( kDriftFade0 ) ).arg( double( kDriftFade1 ) ).arg( double( kDriftTile ) ).arg( double( kDriftTile * kDriftDetail ) )
				.arg( double( dr.ofs[0][0] ), 0, 'g', 9 ).arg( double( dr.ofs[0][1] ), 0, 'g', 9 ).arg( double( dr.ofs[0][2] ), 0, 'g', 9 )
				.arg( double( dr.ofs[1][0] ), 0, 'g', 9 ).arg( double( dr.ofs[1][1] ), 0, 'g', 9 ).arg( double( dr.ofs[1][2] ), 0, 'g', 9 );
			o += QStringLiteral( "airLayer %1\nairGround %2\nrecx %3\nrecxConflict %4\n" ).arg( v( layerV, 4 ), v( groundV, 4 ), G.recx,
				G.conflict.isEmpty() ? QStringLiteral( "none" ) : G.conflict );
			// lane LAMPAIR1: every light the air sees (world pos, radius, linear colour with fade, spot cos, shape,
			// shadow kind, DATA constant/scalar/exponent, the placed ref (0: an effect's light))
			if ( L )
				for ( qsizetype i = 0; i < L->lights.size(); i++ ) {
					const WwCellLight & l = L->lights.at( i );
					float dim, off[3];	// lane LIGHTFLICKER1: this frame's flicker, as the light buffer holds it
					wwCellFlickerOf( scene->nifModel, i, &dim, off );
					const float a[13] = { l.pos[0] + off[0], l.pos[1] + off[1], l.pos[2] + off[2], l.radius, l.color[0] * dim,
						l.color[1] * dim, l.color[2] * dim,
						l.spot ? l.cosOuter : -2.0f, float( l.shape ), float( l.shadow ), l.bias, l.scale, l.exponent };
					o += QStringLiteral( "light %1 %2 %3\n" ).arg( i ).arg( v( a, 13 ) ).arg( l.ref, 8, 16, QLatin1Char( '0' ) );
				}
			t.write( o.toUtf8() );
		}
	}
	restore();
}

/* volAirFlags (lookdev_fog.glsl): what the surfaces' and the sky's air reads do (the reds clear a bit); lane VKFAR2:
 * one helper for wwVolAirUniforms and wwVolAirShareOf */
static int vaAirFlagsOf( Scene * scene, const VaState & s, const VaGpu & g, bool terr )
{
	// part 18 (bungo 11-06, the blocks in his crop): RDR2's single dithered froxel tap, TAA resolves it (Bauer 2019 slides 48,
	// 57; notes/modules1/research/fog_temporal.md); red WW_CELL_AIR_DITHER_RED=1: the plain read at the pixel's own column
	WW_SWITCH_STATIC( bool, ditherRed, wwEnv( "WW_CELL_AIR_DITHER_RED" ).trimmed() == "1" );
	WW_SWITCH_STATIC( bool, aboveRed, wwEnv( "WW_CELL_AIR_ABOVE_RED" ).trimmed() == "1" );	// MODULES1 item 18
	WW_SWITCH_STATIC( bool, groundEndRed, wwEnv( "WW_CELL_AIR_GROUNDEND_RED" ).trimmed() == "1" );
	WW_SWITCH_STATIC( bool, curveRed, wwEnv( "WW_CELL_AIR_CURVE_RED" ).trimmed() == "1" );
	return ( ( s.red & 512 ) ? 0 : 1 ) | ( ( s.red & 1024 ) ? 0 : 2 ) | ( ( s.red & 256 ) ? 0 : 4 )
		| ( ( s.red & 65536 ) ? 0 : 8 ) | ( ( s.red & 131072 ) ? 0 : 16 ) | ( s.tricubic ? 32 : 0 ) | ( terr ? 64 : 0 )
		| ( s.sunColumn ? 0 : 128 )	// lane FIX1101A: 128 = the surfaces' sun dimmed by the ground layer only
		| ( ( vaLeakBits( scene && wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr, s.leakRed ) & 8 ) ? 0 : 256 )	// lane FOGLEAK1: 256 = the far grid's tail takes the sun's shadow (WW_CELL_FOGLEAK only)
		| ( ditherRed ? 0 : 512 | int( ( g.frame & 15u ) << 10 ) )	// part 18: 512 = the dithered froxel read, bits 10-13 its frame
		| ( aboveRed ? 0 : 16384 )	// MODULES1 item 18: 16384 = a downward tail still above the air's top is clear
		| ( vaThinSrcRed() ? 0 : 32768 )	// MODULES1 10c: 32768 = a too-thin column's tail takes the grid's light over the law's depth
		| ( groundEndRed ? 0 : 65536 )	// MODULES1 M5: 65536 = a downward sky ray ends at the ground
		| ( curveRed ? 0 : 131072 );	// lane SKYSEA1: 131072 = the sky ray's air over the curved ground
}

void wwVolAirUniforms( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return;
	VaState & s = vs();
	if ( s.inPass )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "volOn" ) < 0 )
		return;
	VaGpu & g = vaGpus()[r];
	const bool on = s.on && g.ready && g.doc == scene->nifModel && g.unitsOk > 0;
	prog->uni1b( "volOn", on );
	if ( g.unitsOk <= 0 )
		return;
	// bound whether or not this draw reads it (a sampler left on unit 0 would sit beside BaseMap)
	WwCellUni::Units<std::remove_pointer_t<decltype( r->fn )>> u( r->fn, wwCellUniDsa() );	// lane CELLUNI3: no ask with DSA
	u.section();
	u.bind( kVolTexUnit, GL_TEXTURE_3D, on ? g.integ : 0 );
	// 10-16: and stage 0's column distances, the lookup's clamp (red nofarclamp: none)
	const bool clamp = on && g.tileValid && !( s.red & 2097152 );
	u.bind( kTileUnit, GL_TEXTURE_2D, clamp ? g.tile : 0 );
	// lane FOGTERRAIN2: the pass's terrain grid, so the far tail, the sky and the sun stand on the same ground
	const int terrLoc = prog->uniLocation( "volAirTerr" );
	const bool terr = on && g.terrOn && g.terr && terrLoc >= 0;
	if ( terrLoc >= 0 ) {
		u.bind( WwCellUnit::AirTerrain, GL_TEXTURE_2D_ARRAY, terr ? g.terr : 0 );
		prog->uni1i_l( terrLoc, WwCellUnit::AirTerrain );
	}
	// MODULES1 10b-3: the env strata the air kept, for a lit card's sky share (cell_volpart.glsl vpAmbKeep)
	const int envLoc = prog->uniLocation( "volEnvHist" );
	if ( envLoc >= 0 ) {
		const bool envRed = wwEnvStr( "WW_CELL_FXLOCAL_RED" ).split( ',' ).contains( QStringLiteral( "noleakfade" ) );
		const bool env = on && g.histOk && g.histStrata == 6 && g.hist[g.histCur] != 0 && !envRed;
		u.bind( WwCellUnit::AirEnvHist, GL_TEXTURE_3D, env ? g.hist[g.histCur] : 0 );
		prog->uni1i_l( envLoc, WwCellUnit::AirEnvHist );
		prog->uni4f( "volEnvGrid", FloatVector4( float( g.histCols ), float( g.histRows ), float( g.histSlices ), env ? 1.0f : 0.0f ) );
		vaEnvProbe().cardOn = env;
	}
	// lane WEATHERBLEND4: the air's drift noise, for the sun's column and the puffs (lookdev_fog.glsl wwAirDriftAt)
	const int noiseLoc = prog->uniLocation( "volAirNoise" );
	const VaDrift & dr = vd();
	const bool drift = on && dr.amp > 0.0f && dr.red != 4 && g.noise;
	if ( noiseLoc >= 0 ) {
		u.bind( kNoiseUnit, GL_TEXTURE_3D, drift ? g.noise : 0 );
		prog->uni1i_l( noiseLoc, kNoiseUnit );
	}
	// lane RAINFOG2: the rain fog in the tails past the grids and the sky's (lookdev_fog.glsl wwAirRainTau); the map the
	// air pass read this frame (CLOUD6e's unit)
	const int rainLoc = prog->uniLocation( "volAirRainMap" );
	const bool rainTail = on && g.rfTail.on && g.rfTail.tex;
	if ( rainLoc >= 0 ) {
		u.bind( WwCellUnit::CloudBuildMap, GL_TEXTURE_2D, rainTail ? g.rfTail.tex : 0 );
		prog->uni1i_l( rainLoc, WwCellUnit::CloudBuildMap );
	}
	u.done();
	if ( rainLoc >= 0 || prog->uniLocation( "volAirRain" ) >= 0 ) {
		const VaGpu::RainTail & rt = g.rfTail;
		prog->uni4f( "volAirRain", rainTail ? FloatVector4( rt.law[0], rt.law[1], rt.law[2], rt.law[3] ) : FloatVector4( 0.0f, 0.0f, 1.0f, 1.0f ) );
		prog->uni4f( "volAirRainFar", FloatVector4( rt.edge[0], rt.edge[1], rainTail ? rt.edge[2] : 0.0f, 0.0f ) );
		const int xl = prog->uniLocation( "volAirRainXf" );
		if ( xl >= 0 && rainTail ) {
			r->fn->glUniformMatrix4fv( xl, 1, GL_FALSE, rt.xf );
			WwCellUni::wrote( prog->wwUni, xl, 1 );	// lane CELLUNI2: a raw write
		}
	}
	prog->uni1i( "volTex", kVolTexUnit );
	prog->uni1i( "volTile", kTileUnit );
	prog->uni1i( "volFarClamp", clamp ? 1 : 0 );
	if ( noiseLoc >= 0 ) {	// lane WEATHERBLEND4: the noise's uvw at a view point, per octave, as the air pass's airDrift
		prog->uni4f( "volAirDrift", FloatVector4( drift ? dr.amp : 0.0f, kDriftFade0, 1.0f / ( kDriftFade1 - kDriftFade0 ), dr.mean ) );
		prog->uni1i( "volAirDriftRed", vaDriftRedBits( dr ) );	// lane WEATHERBLEND5: reds onesun, puffonly
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		for ( int o = 0; o < 2; o++ ) {
			const float w = 1.0f / ( kDriftTile * ( o ? kDriftDetail : 1.0f ) );
			for ( int k = 0; k < 3; k++ ) {	// world = dot(row.xyz, posView) + row.w (celllights.cpp cellRow); uvw = (world - ofs) w
				float t = 0.0f;
				for ( int j = 0; j < 3; j++ )
					t -= vt.rotation( j, k ) * vt.translation[j];
				prog->uni4f_l( prog->uniLocation( "volAirDriftUv[%d]", o * 3 + k ), FloatVector4( vt.rotation( 0, k ) / sc * w,
					vt.rotation( 1, k ) / sc * w, vt.rotation( 2, k ) / sc * w, ( t / sc - dr.ofs[o][k] ) * w ) );
			}
		}
	}
	if ( !on )
		return;
	if ( terr ) {
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		float row[2][4];
		for ( int k = 0; k < 2; k++ ) {	// celllights.cpp cellRow: world = dot(row.xyz, posView) + row.w
			float w = 0.0f;
			for ( int j = 0; j < 3; j++ )
				w -= vt.rotation( j, k ) * vt.translation[j];
			row[k][0] = vt.rotation( 0, k ) / sc;
			row[k][1] = vt.rotation( 1, k ) / sc;
			row[k][2] = vt.rotation( 2, k ) / sc;
			row[k][3] = w / sc;
		}
		float U[4], V[4];
		wwFogTerrainViewRows( row[0], row[1], g.terrXf, U, V );
		prog->uni4f( "volAirTerrU", FloatVector4( U[0], U[1], U[2], U[3] ) );
		prog->uni4f( "volAirTerrV", FloatVector4( V[0], V[1], V[2], V[3] ) );
		wwFogTerrainViewRows( row[0], row[1], g.terrFineXf, U, V );	// lane FOGTERRAIN3: the fine level's
		prog->uni4f( "volAirTerrFU", FloatVector4( U[0], U[1], U[2], U[3] ) );
		prog->uni4f( "volAirTerrFV", FloatVector4( V[0], V[1], V[2], V[3] ) );
		prog->uni1f( "volAirTerrRef", g.terrRef );
	}
	GLint vp[4] = { 0, 0, 1, 1 };
	WwCellUni::viewport( r->fn, vp );	// lane CELLUNI3: once per armed setup-memo epoch
	prog->uni4f_l( prog->uniLocation( "volRect" ), FloatVector4( float( vp[0] ), float( vp[1] ),
		1.0f / float( std::max( vp[2], 1 ) ), 1.0f / float( std::max( vp[3], 1 ) ) ) );
	prog->uni4f( "volSlices", FloatVector4( g.near, g.logRatio, float( g.slices ), ( s.red & 1 ) ? 0.0f : 1.0f ) );
	prog->uni1i( "volProbe", s.probe );
	prog->uni1i( "volFogBlend", s.fogBlend );
	// lane FARGRID1: the packed volume's layout (volFar.w 0: the near grid alone, the lookups as before)
	prog->uni4f( "volFar", FloatVector4( g.farStart, g.farLog, float( g.farSlices ), g.farOn ? 1.0f : 0.0f ) );
	const float tw = float( std::max( g.texW, 1 ) ), th = float( std::max( g.texH, 1 ) );
	prog->uni4f( "volPack", FloatVector4( float( g.cols ) / tw, float( g.rows ) / th, float( g.farCols ) / tw, float( g.farRows ) / th ) );
	prog->uni4f( "volPackDims", FloatVector4( tw, th, float( std::max( g.texD, 1 ) ), float( g.slices ) ) );
	// FOGSUN1: the surfaces' sun through the air (lookdev_fog.glsl wwVolAirSunT); red nosunt: the sun not dimmed
	// and the far tail past the froxels (lookdev_fog.glsl wwVolAirAt): the medium and what is on (the reds clear a bit)
	const int ml = prog->uniLocation( "volAirMed" );
	if ( ml >= 0 )
		prog->uni4f_l( ml, FloatVector4( g.med[0], g.med[1], g.med[2], g.med[3] ) );
	const int ll = prog->uniLocation( "volAirLayer" );
	if ( ll >= 0 )
		prog->uni4f_l( ll, FloatVector4( g.layer[0], g.layer[1], g.layer[2], g.layer[3] ) );
	const int gloc = prog->uniLocation( "volAirGround" );
	if ( gloc >= 0 )
		prog->uni4f_l( gloc, FloatVector4( g.ground[0], g.ground[1], g.ground[2], g.ground[3] ) );
	const int fl = prog->uniLocation( "volAirFlags" );	// the bits: vaAirFlagsOf
	// MODULES1 M5: 65536 = a downward sky ray's air ends at the ground (lookdev_fog.glsl wwVolAirSky); red: never ends
	WW_SWITCH_STATIC( bool, groundEndRed, wwEnv( "WW_CELL_AIR_GROUNDEND_RED" ).trimmed() == "1" );
	// lane SKYSEA1: 131072 = a sky ray's air column over the curved ground (lookdev_fog.glsl wwAirCurvedTau); red: flat
	WW_SWITCH_STATIC( bool, curveRed, wwEnv( "WW_CELL_AIR_CURVE_RED" ).trimmed() == "1" );
	{
		static int saidC = -1;
		if ( fl >= 0 && saidC != int( curveRed ) ) {
			saidC = int( curveRed );
			fprintf( stderr, "air sky curve: %s\n", curveRed
				? "off, flat ground: rows near eye level read the air's own colour (red WW_CELL_AIR_CURVE_RED=1)"
				: "on, a sky ray's air over the curved ground (R 6371 km): a near-level ray dips and leaves, no horizon band (lane SKYSEA1)" );
		}
	}
	{
		static int said = -1;
		if ( fl >= 0 && said != int( groundEndRed ) ) {
			said = int( groundEndRed );
			fprintf( stderr, "air sky ground end: %s (ground anchor %.1f, top %.1f)\n", groundEndRed
				? "off, a downward sky ray never leaves the air (red WW_CELL_AIR_GROUNDEND_RED=1)"
				: "on, a downward sky ray ends at the ground", double( g.ground[0] ), double( g.med[3] ) );
		}
	}
	if ( fl >= 0 )
		vaColumnEcho( g.med, g.layer, g.ground, terr, s.sunColumn );	// MODULES1 M12 (G4b, G5)
	if ( fl >= 0 )
		prog->uni1i_l( fl, vaAirFlagsOf( scene, s, g, terr ) );
}

// lane VKFAR2: the finished volume and its numbers for a reader on the present device (cellvolair.h), as set above
bool wwVolAirShareOf( Scene * scene, WwVolAirShare & o )
{
	o = WwVolAirShare();
	const bool native = WwVkPresent::viewIsNative();
	if ( !scene || ( !native && !scene->renderer ) )
		return false;
	VaState & s = vs();
	auto it = vaGpus().find( native ? nullptr : scene->renderer );
	if ( it == vaGpus().end() )
		return false;
	VaGpu & g = it.value();
	o.on = s.on && g.ready && g.doc == scene->nifModel && ( native || ( g.unitsOk > 0 && g.integ != 0 ) );
	if ( !o.on )
		return false;
	o.integKey = g.vkKeys.at( VaVkKeys::Integ );
	o.integTex = native ? 0u : g.integ;
	o.integShared = WwVkPresent::sharedTargetIs( o.integKey, native ? 0u : g.integ );
	o.half = g.half;
	o.texW = g.texW;
	o.texH = g.texH;
	o.texD = g.texD;
	o.cols = g.cols;
	o.rows = g.rows;
	o.slices = g.slices;
	const float sl[4] = { g.near, g.logRatio, float( g.slices ), ( s.red & 1 ) ? 0.0f : 1.0f };
	const float fr[4] = { g.farStart, g.farLog, float( g.farSlices ), g.farOn ? 1.0f : 0.0f };
	const float tw = float( std::max( g.texW, 1 ) ), th = float( std::max( g.texH, 1 ) );
	const float pk[4] = { float( g.cols ) / tw, float( g.rows ) / th, float( g.farCols ) / tw, float( g.farRows ) / th };
	const float pd[4] = { tw, th, float( std::max( g.texD, 1 ) ), float( g.slices ) };
	for ( int i = 0; i < 4; i++ ) {
		o.volSlices[i] = sl[i];
		o.volFar[i] = fr[i];
		o.volPack[i] = pk[i];
		o.volPackDims[i] = pd[i];
		o.volAirMed[i] = g.med[i];
		o.volAirLayer[i] = g.layer[i];
		o.volAirGround[i] = g.ground[i];
	}
	const bool terrLive = g.terrOn && ( native ? WwVkPresent::sharedTargetIs( g.vkKeys.at( VaVkKeys::Terr ), 0 ) : ( g.terr != 0 ) );
	o.volAirFlags = vaAirFlagsOf( scene, s, g, terrLive );
	if ( terrLive ) {
		const Transform & vt = scene->view;
		const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
		float row[2][4];
		for ( int k = 0; k < 2; k++ ) {
			float wv = 0.0f;
			for ( int j = 0; j < 3; j++ )
				wv -= vt.rotation( j, k ) * vt.translation[j];
			row[k][0] = vt.rotation( 0, k ) / sc;
			row[k][1] = vt.rotation( 1, k ) / sc;
			row[k][2] = vt.rotation( 2, k ) / sc;
			row[k][3] = wv / sc;
		}
		wwFogTerrainViewRows( row[0], row[1], g.terrXf, o.volAirTerrU, o.volAirTerrV );
		wwFogTerrainViewRows( row[0], row[1], g.terrFineXf, o.volAirTerrFU, o.volAirTerrFV );
		o.volAirTerrRef = g.terrRef;
	}
	o.volProbe = s.probe;
	o.volFogBlend = s.fogBlend;
	o.volFarClamp = g.tileValid && !( s.red & 2097152 );
	o.tileTex = o.volFarClamp ? g.tile : 0;
	o.frame = g.frame;
	return true;
}

/* lane VKLIGHT1 r2: WW_CELL_AIR_APPLY_DUMP=<existing folder>: once, what cell_volsky reads as its draw sees it, for the
 * offline Vulkan gate (tests/vklight/frag_jobs.py). uniforms.txt: one line per active uniform (array elements apart),
 * `name gltype v0 v1 ...` (glGetUniformfv: ints as floats). <sampler>.bin per bound 2D / 3D / 2D-array sampler: int32
 * w h d, then RGBA float per texel, layer 0 and row 0 first (glGetTexImage of the texture on the sampler's unit).
 * Read only: no binding is changed except the active unit and the pack buffer, both put back. */
template<typename F>
static void vaApplyDump( F * fn, GLuint progId )
{
	WW_SWITCH_STATIC( QString, dir, QString::fromLocal8Bit( wwEnv( "WW_CELL_AIR_APPLY_DUMP" ) ).trimmed() );
	static bool done = false;
	if ( dir.isEmpty() || done )
		return;
	done = true;
	GLint n = 0, len = 0, unitWas = GL_TEXTURE0, packWas = 0;
	fn->glGetProgramiv( progId, GL_ACTIVE_UNIFORMS, &n );
	fn->glGetProgramiv( progId, GL_ACTIVE_UNIFORM_MAX_LENGTH, &len );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &unitWas );
	fn->glGetIntegerv( GL_PIXEL_PACK_BUFFER_BINDING, &packWas );
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
	std::vector<char> nm( size_t( std::max( len, 1 ) ) + 1 );
	QString o;
	int texs = 0;
	for ( GLint i = 0; i < n; i++ ) {
		GLint size = 0;
		GLenum type = 0;
		GLsizei got = 0;
		fn->glGetActiveUniform( progId, GLuint( i ), GLsizei( nm.size() ), &got, &size, &type, nm.data() );
		QByteArray base( nm.data(), got );
		if ( base.endsWith( "[0]" ) )
			base.chop( 3 );
		int cnt = 1;
		switch ( type ) {
		case GL_FLOAT_VEC2: case GL_INT_VEC2: case GL_BOOL_VEC2: cnt = 2; break;
		case GL_FLOAT_VEC3: case GL_INT_VEC3: case GL_BOOL_VEC3: cnt = 3; break;
		case GL_FLOAT_VEC4: case GL_INT_VEC4: case GL_BOOL_VEC4: case GL_FLOAT_MAT2: cnt = 4; break;
		case GL_FLOAT_MAT3: cnt = 9; break;
		case GL_FLOAT_MAT4: cnt = 16; break;
		default: break;
		}
		for ( GLint e = 0; e < std::max( size, 1 ); e++ ) {
			const QByteArray at = size > 1 ? base + '[' + QByteArray::number( e ) + ']' : base;
			const GLint l = fn->glGetUniformLocation( progId, at.constData() );
			if ( l < 0 )
				continue;
			float v[16] = {};
			fn->glGetUniformfv( progId, l, v );
			o += QString::fromLatin1( at ) + QStringLiteral( " 0x%1" ).arg( type, 4, 16, QLatin1Char( '0' ) );
			for ( int k = 0; k < cnt; k++ )
				o += QLatin1Char( ' ' ) + QString::number( double( v[k] ), 'g', 9 );
			o += QLatin1Char( '\n' );
			GLenum target = 0, query = 0;
			if ( type == GL_SAMPLER_2D ) { target = GL_TEXTURE_2D; query = GL_TEXTURE_BINDING_2D; }
			else if ( type == GL_SAMPLER_3D ) { target = GL_TEXTURE_3D; query = GL_TEXTURE_BINDING_3D; }
			else if ( type == GL_SAMPLER_2D_ARRAY ) { target = GL_TEXTURE_2D_ARRAY; query = GL_TEXTURE_BINDING_2D_ARRAY; }
			if ( !target )
				continue;
			GLint unit = 0, tex = 0, w = 0, h = 0, d = 1;
			fn->glGetUniformiv( progId, l, &unit );
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
			fn->glGetIntegerv( query, &tex );
			if ( !tex )
				continue;
			fn->glGetTexLevelParameteriv( target, 0, GL_TEXTURE_WIDTH, &w );
			fn->glGetTexLevelParameteriv( target, 0, GL_TEXTURE_HEIGHT, &h );
			if ( target != GL_TEXTURE_2D )
				fn->glGetTexLevelParameteriv( target, 0, GL_TEXTURE_DEPTH, &d );
			std::vector<float> px( size_t( w ) * size_t( h ) * size_t( d ) * 4 );
			fn->glGetTexImage( target, 0, GL_RGBA, GL_FLOAT, px.data() );
			QFile f( dir + QLatin1Char( '/' ) + QString::fromLatin1( at ) + QStringLiteral( ".bin" ) );
			if ( f.open( QIODevice::WriteOnly ) ) {
				const qint32 hd[3] = { w, h, d };
				f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
				f.write( reinterpret_cast<const char *>( px.data() ), qint64( px.size() * sizeof( float ) ) );
				texs++;
			}
		}
	}
	fn->glActiveTexture( GLenum( unitWas ) );
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, GLuint( packWas ) );
	QFile t( dir + QStringLiteral( "/uniforms.txt" ) );
	if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) )
		t.write( o.toUtf8() );
	fprintf( stderr, "air apply dump: %d uniforms, %d textures -> %s\n", int( n ), texs, qPrintable( dir ) );
}

/* lane VOLAIR1 (bungo 10-14, cellvolair.h): the sky through the air. The far tower stood out against a sky the air never
 * touched. cell_volsky.prog over the pixels no draw reaches: before the scene, into the linear frame (stencil 1, the
 * resolve composites it over the backdrop by its coverage, cell_hdr.frag mode 2); in a probe frame, after the scene, the
 * raw probe on the far-plane pixels (stencil 2: written back as is). */
/* lane VKAIR1 (row L5): the sky's air quad on the present device into the tone frame and its stencil, the program's
 * uniforms (b0 the global buffer's bytes, b31 packed by kT_volsky) and its bound textures read from GL as set above.
 * false: GL draws its quad (the reason counted and said in the "vk air:" line, one a 5 s window) */
bool vaSkyOnVulkan( Renderer * r, NifSkopeOpenGLContext::Program * prog, VaGpu & g, bool overSky )
{
	auto fn = r->fn;
	GLint drawFb = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFb );
	const GLuint color = wwCellHdrVkToneColor( GLuint( drawFb ) );
	if ( !color )
		return false;	// not the present device's tone frame: GL's, as before
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line, bool timed ) {
		const auto now = std::chrono::steady_clock::now();
		if ( line == said || ( timed && std::chrono::duration<double>( now - at ).count() < 5.0 && said.startsWith( QStringLiteral( "vk air: on V" ) ) ) )
			return;
		said = line;
		at = now;
		qInfo().noquote() << line;
	};
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_AIR_RED" ) ) {
		say( QStringLiteral( "vk air: on GL (red WW_VKVIEW_AIR_RED=1 or the view not on Vulkan)" ), false );
		return false;
	}
	static WwVkPresent::VolSkyRun t;
	t = WwVkPresent::VolSkyRun();
	std::string why;
	bool drew = false;
	const void * ubo = wwGlobalUboBytes( r );
	if ( !wwFogLeakShaderDefine() ) {
		WwVkPresent::volSkyOnGl( "WW_CELL_FOGLEAK=0: GL's program is not the Vulkan pass's twin" );
	} else if ( !ubo ) {
		WwVkPresent::volSkyOnGl( "the global uniform buffer's bytes are not known for this context" );
	} else {
		wwCellHdrFrameSize( t.w, t.h );
		GLint vp[4] = {};
		fn->glGetIntegerv( GL_VIEWPORT, vp );
		std::memcpy( t.vp, vp, sizeof( t.vp ) );
		t.color = color;
		t.overSky = overSky;
		// cell_volsky_ps's t0..t6 (vkframe_spirv.sh)
		static const char * const kName[7] = { "atApTex", "volAirTerr", "volAirRainMap", "volTex", "volTile", "atSkyTransTex", "volAirNoise" };
		static const int kType[7] = { 1, 2, 0, 1, 0, 0, 1 };
		static char twin[7];
		const std::uintptr_t integKey = g.vkKeys.at( VaVkKeys::Integ );
		bool ok = true;
		for ( int k = 0; k < 7 && ok; k++ ) {
			ok = WwVkPresent::fxTexOf( fn, prog->id, kName[k], kType[k], t.tex[k], why );
			t.tex[k].twin = reinterpret_cast<std::uintptr_t>( &twin[k] );
			if ( k == 3 && WwVkPresent::sharedTargetIs( integKey, t.tex[k].tex ) )
				t.tex[k].shared = integKey;	// the integrated volume: read where it is
		}
		if ( !ok ) {
			WwVkPresent::volSkyOnGl( why.c_str() );
		} else {
			std::memcpy( t.global, ubo, sizeof( t.global ) );
			WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_volsky, int( std::size( WwVkPresent::kT_volsky ) ), t.loose );
			drew = WwVkPresent::volSkyRun( t, why );
		}
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeVolSkyStat();
	static WwVkPresent::FxStat sum;
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.copies += st.copies;
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	const auto now = std::chrono::steady_clock::now();
	if ( std::chrono::duration<double>( now - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk air: on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk air: on Vulkan %1 frames (cell_volsky_ps into the tone frame + stencil, one crossing; %2 pipelines built in %3 ms; "
				"%4 input copies; drawing thread %5 ms, max %6)" ).arg( sum.runs ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 )
				.arg( sum.copies ).arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk air: on Vulkan wanted, 0 frames drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		say( line, false );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

void wwVolAirSkyDraw( Scene * scene, bool probes )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || scene->selecting )
		return;
	VaState & s = vs();
	if ( s.inPass )
		return;
	WW_SWITCH_STATIC( bool, fogProbeFrame, [] {
		const auto p = wwEnv( "WW_LOOKDEV_FOGPROBE" ).split( ',' );
		return p.size() >= 3 && p[2].trimmed().toFloat() > 8.5f;
	}() );
	const bool probeFrame = s.probe == 1 || s.probe == 2 || fogProbeFrame;
	if ( probes != probeFrame )
		return;
	Renderer * r = scene->renderer;
	VaGpu & g = vaGpus()[r];
	const bool hdr = wwCellHdrActive();
	static QString said;
	auto note = [&]( const QString & line ) {
		if ( line != said ) {
			said = line;
			qInfo().noquote() << "cell air sky:" << line;
		}
	};
	if ( !( s.on && g.ready && g.doc == scene->nifModel && g.unitsOk > 0 ) ) {
		note( QStringLiteral( "off (no air this frame)" ) );
		return;
	}
	if ( s.red & 1 ) {
		note( QStringLiteral( "off (red off: the game's fog)" ) );
		return;
	}
	if ( !wwLookdevFogWanted( scene ) ) {
		note( QStringLiteral( "off (the fog row is off)" ) );
		return;
	}
	if ( !probes && ( s.red & 65536 ) ) {
		note( QStringLiteral( "off (red nosky: the sky without the air)" ) );
		return;
	}
	if ( !probes && !hdr ) {
		note( QStringLiteral( "off (no linear frame: the sky's air composites through the cell's one tone map)" ) );
		return;
	}
	NifSkopeOpenGLContext::Program * prog = r->useProgram( "cell_volsky.prog" );
	if ( !prog ) {
		note( QStringLiteral( "refused (no cell_volsky.prog)" ) );
		return;
	}
	wwLookdevFogUniforms( scene );	// fogOn, the view and the sun; wwVolAirUniforms: the volume, the medium, the flags
	prog->uni1i( "volSkyMode", probes ? 1 : 0 );
	prog->uni1b( "volSkyOn", !( s.red & 65536 ) );
	// FARWATER1 round 2: the band's far-plane point as the flat air frame sees the curved earth while the sea pushes the far plane
	const bool skySea = wwEndlessSeaReach( scene ) > 0.0f && wwEndlessSeaAirFlat();
	prog->uni1b( "volSkySea", skySea );
	auto fn = r->fn;
	GLboolean colorMask[4], depthMask = GL_TRUE;
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasBlend = fn->glIsEnabled( GL_BLEND );
	const bool wasCull = fn->glIsEnabled( GL_CULL_FACE ), wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
	const bool wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	GLint prevDepthFunc = GL_LESS;
	fn->glGetIntegerv( GL_DEPTH_FUNC, &prevDepthFunc );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glDepthMask( GL_FALSE );
	if ( probes ) {
		fn->glEnable( GL_DEPTH_TEST );
		fn->glDepthFunc( GL_LEQUAL );	// the fragment's depth is 1.0: only the pixels no opaque draw reached
	} else {
		fn->glDisable( GL_DEPTH_TEST );	// under everything: the scene's draws replace it where they land
	}
	if ( hdr ) {
		fn->glEnable( GL_STENCIL_TEST );
		fn->glStencilMask( 0x03 );
		fn->glStencilFunc( GL_ALWAYS, probes ? 2 : 1, 0xFF );
		fn->glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
	} else {
		fn->glDisable( GL_STENCIL_TEST );
	}
	/* lane PERFFIX3 (item 2): the sky already in the linear frame (WW_SKY_LINEAR): the air over it in linear light,
	 * sky x T + L (the pass writes L and 1 - T), the frame's alpha kept; the tone map then takes the sum once */
	const bool overSky = !probes && wwCellHdrSkyIn();
	GLint bSrc = GL_ONE, bDst = GL_ZERO, bSrcA = GL_ONE, bDstA = GL_ZERO;
	if ( overSky ) {
		fn->glGetIntegerv( GL_BLEND_SRC_RGB, &bSrc );
		fn->glGetIntegerv( GL_BLEND_DST_RGB, &bDst );
		fn->glGetIntegerv( GL_BLEND_SRC_ALPHA, &bSrcA );
		fn->glGetIntegerv( GL_BLEND_DST_ALPHA, &bDstA );
		fn->glEnable( GL_BLEND );
		fn->glBlendFuncSeparate( GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE );
	}
	static const float quad[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = quad;
	if ( !probes )
		vaApplyDump( fn, prog->id );	// lane VKLIGHT1 r2: WW_CELL_AIR_APPLY_DUMP
	// lane VKAIR1 (row L5): the tone frame shared with the present device: the same quad on Vulkan (false: GL's)
	if ( probes || !vaSkyOnVulkan( r, prog, g, overSky ) )
		r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
	r->stopProgram();
	if ( overSky )
		fn->glBlendFuncSeparate( GLenum( bSrc ), GLenum( bDst ), GLenum( bSrcA ), GLenum( bDstA ) );
	fn->glDepthFunc( GLenum( prevDepthFunc ) );
	if ( wasDepth ) fn->glEnable( GL_DEPTH_TEST ); else fn->glDisable( GL_DEPTH_TEST );
	if ( wasBlend ) fn->glEnable( GL_BLEND ); else fn->glDisable( GL_BLEND );
	if ( wasCull ) fn->glEnable( GL_CULL_FACE ); else fn->glDisable( GL_CULL_FACE );
	if ( wasScissor ) fn->glEnable( GL_SCISSOR_TEST );
	if ( wasStencil ) fn->glEnable( GL_STENCIL_TEST ); else fn->glDisable( GL_STENCIL_TEST );
	fn->glColorMask( colorMask[0], colorMask[1], colorMask[2], colorMask[3] );
	fn->glDepthMask( depthMask );
	note( probes ? QStringLiteral( "probes (red nosky %1)" ).arg( ( s.red & 65536 ) ? 1 : 0 )
		: ( overSky ? QStringLiteral( "through the air (linear frame, over the sky in the frame: sky x T + L)" )
		: QStringLiteral( "through the air (linear frame, composited by 1 - T over the backdrop)" ) )
		+ ( skySea ? QStringLiteral( "; band over the endless sea: the far-plane point in the flat air frame (+ g^2 / 2R), no column clamp (red WW_ENDLESS_SEA_RED=air)" )
			: wwEndlessSeaReach( scene ) > 0.0f ? QStringLiteral( "; band over the endless sea: RED air (the far-plane point under the flat ground)" ) : QString() ) );
}

/* ---- lane VOLPART1: volumetric particles (cellvolair.h, res/shaders/features/particles/particles.frag) ---- */
namespace
{
struct VpState
{
	bool loaded = false;
	bool on = false, pinned = false;
	int red = 0;
	quint64 liveGen = 0;	// fix TDFIX2: a live set of WW_CELL_VOLPART* re-reads them
};

VpState & vps()
{
	static VpState s;
	if ( !s.loaded || wwSwitchMovedFor( s.liveGen, { "WW_CELL_VOLPART" } ) ) {
		s.loaded = true;
		s.liveGen = wwSwitchGen();
		s.pinned = false;	// back to the defaults before the re-read (the reds are or-ed)
		s.red = 0;
		const QByteArray pin = qgetenv( "WW_CELL_VOLPART" );
		if ( !pin.isEmpty() ) {
			s.pinned = true;
			s.on = pin.trimmed() != "0";
		} else {
			s.on = QSettings().value( QStringLiteral( "WW/VolPart" ), false ).toBool();
		}
		for ( const QByteArray & t : qgetenv( "WW_CELL_VOLPART_RED" ).split( ',' ) ) {
			const QByteArray r = t.trimmed();
			s.red |= r == "flat" ? 1 : r == "nothick" ? 2 : r == "nosoft" ? 4 : r == "nolights" ? 8 : r == "white" ? 16
				: r == "nofog" ? 32 : r == "noshadow" ? 64 : r == "noedge" ? 128 : r == "nophase" ? 256 : r == "nonear" ? 512
				: r == "flatloop" ? 1024 : 0;	// lane INTERIORPERF1: flatloop = every light per pixel (no cluster list)
		}
	}
	return s;
}
}	// namespace

bool wwVolPartOn()
{
	return vps().on;
}

namespace
{
int vpFxFlags = 0;	// the effect card being set up: 1 a volumetric card, 2 its soft fade on (depth ALWAYS)
}

void wwVolPartFxSet( int flags )
{
	vpFxFlags = flags;
	if ( flags & 1 )
		vpFxSoftSeen |= ( flags & 2 ) ? 1 : 2;
}

int wwVolPartFx()
{
	return vpFxFlags;
}

QString wwVolPartFxSoftSay()
{
	const int seen = vpFxSoftSeen;
	vpFxSoftSeen = 0;
	// one rule for every volumetric card (renderer.cpp): the scene depth grabbed and no red (WW_CELL_VOLPART_RED nosoft)
	return QStringLiteral( "depth soft fade (the card reads the scene's depth, drawn with no depth test): %1" )
		.arg( seen == 1 ? QStringLiteral( "ON for every volumetric card set up" ) : seen == 2 ? QStringLiteral( "OFF for every volumetric card set up" )
			: seen == 3 ? QStringLiteral( "ON for some, OFF for some" ) : QStringLiteral( "no volumetric card set up yet" ) );
}

void wwVolAirEnvProbeSet( const float ( *world )[3], int n )
{
	VaEnvProbe & ep = vaEnvProbe();
	n = std::clamp( n, 0, 3 );
	bool same = n == ep.n;
	for ( int i = 0; i < n && same; i++ )
		for ( int c = 0; c < 3; c++ )
			same = same && world[i][c] == ep.world[i][c];
	if ( same )
		return;
	ep.n = n;
	ep.dirty = true;
	for ( int i = 0; i < n; i++ ) {
		ep.state[i] = 0;
		for ( int c = 0; c < 3; c++ )
			ep.world[i][c] = world[i][c];
	}
}

QString wwVolAirEnvProbeSay( int i )
{
	const VaEnvProbe & ep = vaEnvProbe();
	if ( i < 0 || i >= ep.n )
		return QString();
	if ( !ep.held )
		return QStringLiteral( "ambient kept: air 1.00, card 1.00 (the air holds no env strata this frame)" );
	if ( ep.state[i] == 0 )
		return QStringLiteral( "ambient kept: not read yet" );
	if ( ep.state[i] == 1 )
		return QStringLiteral( "ambient kept: outside the air's grid, card 1.00" );
	// the shader's airAmbKeep (cell_airmed.glsl) on the texel both the froxel and the card read
	const float keep = ep.state[i] == 3 ? 1.0f : ep.r[i] >= 0.0f ? 1.0f - ep.fade[i] + ep.fade[i] * ep.r[i] : 1.0f - ep.fade[i];
	return QStringLiteral( "ambient kept (x the weather ambient after the GI's sky share): air %1, card %2 (froxel %3,%4,%5: leak fade %6, open-field share %7%8%9)" )
		.arg( double( keep ), 0, 'f', 2 ).arg( double( ep.cardOn ? keep : 1.0f ), 0, 'f', 2 )
		.arg( ep.cell[i][0] ).arg( ep.cell[i][1] ).arg( ep.cell[i][2] )
		.arg( double( ep.fade[i] ), 0, 'f', 2 ).arg( double( ep.r[i] ), 0, 'f', 2 )
		.arg( ep.state[i] == 3 ? QStringLiteral( ", no walk stored" ) : QString() )
		.arg( ep.cardOn ? QString() : QStringLiteral( "; the card does not read the strata: RED WW_CELL_FXLOCAL_RED=noleakfade or none bound" ) );
}

bool wwVolPartHidden()
{
	WW_SWITCH_STATIC( bool, hide, qEnvironmentVariableIntValue( "WW_CELL_VOLPART_HIDE" ) == 1 );	// lane LIVESET1: follows a live set
	return hide;
}

bool wwFakeAirRed()
{
	WW_SWITCH_STATIC( bool, keep, wwEnvStr( "WW_CELL_FAKEAIR_RED" ) == QLatin1String( "keep" ) );
	return keep;
}

bool wwFakeAirHidden()
{
	// lane MUSGI1 round 4: WW_CELL_FAKEAIR_HIDE=1 (a measurement key) hides them with our air off too
	WW_SWITCH_STATIC( bool, force, wwEnvStr( "WW_CELL_FAKEAIR_HIDE" ) == QLatin1String( "1" ) );
	const bool hide = ( wwVolAirOn() && !wwFakeAirRed() ) || force;
	static int was = -1;
	if ( was != int( hide ) ) {	// telemetry: each change of the rule's answer
		was = int( hide );
		qInfo( "cell fake air: cards %s (our air %s%s)", hide ? "hidden" : "drawn", wwVolAirOn() ? "on" : "off",
			wwFakeAirRed() ? ", red keep" : "" );
	}
	return hide;
}

void wwVolPartSetOn( bool on )
{
	VpState & s = vps();
	if ( s.pinned )
		return;
	s.on = on;
	QSettings().setValue( QStringLiteral( "WW/VolPart" ), on );
}

int wwVolPartRed()
{
	return vps().red;
}

bool wwVolPartUniforms( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer )
		return false;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	if ( !prog || prog->uniLocation( "volPart" ) < 0 )
		return false;
	const VpState & s = vps();
	prog->uni1i( "volPart", s.on ? 1 : 0 );
	prog->uni1i( "volPartDump", 0 );
	if ( !s.on )
		return false;
	wwVolPartMediumUniforms( scene );
	return true;
}

void wwVolPartMediumUniforms( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || !scene->renderer->getCurrentProgram() )
		return;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * prog = r->getCurrentProgram();
	const VpState & s = vps();
	// the air's medium and phase this frame; no air drawn: a clear medium (the light alone) and the phase the air
	// would take (the cell's god-ray record indoors, the weather's outdoors, else the fallback)
	const VaGpu & g = vaGpus()[r];
	const bool air = vs().on && g.ready && g.doc == scene->nifModel;
	VaPhase fb;
	if ( !air ) {
		const WwCellLighting * L = wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr;
		float med[12] = { 0.60f, 1.52f, 3.31f, 2, 2, 2, 1, 1, 1, 0.75f, 0, 1 };
		if ( L && L->interior )
			std::copy( L->godRay, L->godRay + 12, med );
		else
			wwLookdevGodRays( med, nullptr );
		fb = vaPhase( med, ( vs().red & 524288 ) != 0 || vaPhaseRecordHue() );	// F2: neutral hue unless the red
	}
	prog->uni4f( "airMed", air ? FloatVector4( g.med[0], g.med[1], g.med[2], g.med[3] ) : FloatVector4( 0.0f, 0.0f, 0.0f, 1e30f ) );
	// the landed air's layered law (its near band, its ground layer) and its GPU reds (roomstep, physcol), as the pass
	prog->uni4f( "airLayer", air ? FloatVector4( g.layer[0], g.layer[1], g.layer[2], g.layer[3] ) : FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
	prog->uni4f( "airGround", air ? FloatVector4( g.ground[0], g.ground[1], g.ground[2], g.ground[3] ) : FloatVector4( 0.0f, 0.0f, 0.0f, 0.0f ) );
	prog->uni1b( "airSunLayer", !vs().sunColumn );	// lane FIX1101A: the puffs' sun as the air's (cell_airmed.glsl airTupSun)
	prog->uni1b( "airEnvFogHue", !vs().envHue );	// lane FIX1101A (unused by the puffs today; airEnvColourEnv)
	// lane FOGTERRAIN2: the ground layer stands on the pass's terrain grid (cell_volpart.glsl vpLight airGroundAt)
	const bool terr = air && g.terrOn && g.terr;
	const int terrLoc = prog->uniLocation( "airTerr" );
	if ( terrLoc >= 0 ) {
		GLint prevActive = 0;
		r->fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
		r->fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::AirTerrain ) );
		r->fn->glBindTexture( GL_TEXTURE_2D_ARRAY, terr ? g.terr : 0 );
		r->fn->glActiveTexture( GLenum( prevActive ) );
		prog->uni1i_l( terrLoc, WwCellUnit::AirTerrain );
	}
	prog->uni1i( "airTerrOn", terr ? 1 : 0 );
	if ( terr ) {
		prog->uni4f( "airTerrXf", FloatVector4( g.terrXf[0], g.terrXf[1], g.terrXf[2], g.terrXf[3] ) );
		prog->uni4f( "airTerrFineXf", FloatVector4( g.terrFineXf[0], g.terrFineXf[1], g.terrFineXf[2], g.terrFineXf[3] ) );
		prog->uni1f( "airTerrRef", g.terrRef );
	}
	prog->uni1i( "volRed", vs().red & ~1 );
	prog->uni1f( "volShell", vs().shellStep ? 0.0f : 1.0f );
	for ( int k = 0; k < 3; k++ ) {
		const float * w = air ? g.phase[k] : fb.w[k];
		prog->uni4f_l( prog->uniLocation( "volPhase[%d]", k ), FloatVector4( w[0], w[1], w[2], w[3] ) );
	}
	const float * gi = air ? g.gi : fb.gi;
	prog->uni4f( "volGi", FloatVector4( gi[0], gi[1], gi[2], gi[3] ) );
	prog->uni1b( "volCsm", air ? g.csm : wwSunShadowWanted( scene ) );
	prog->uni1i( "volTerms", vs().terms );
	prog->uni1b( "volVeil", air && !vs().veilPhys );	// FARCITYWASH1-PART: the air's veil on the puffs (red veilphys)
	prog->uni1i( "volPartRed", s.red );
	wwAirZoneUniforms( scene );	// lane AIRZONE1: the hand-placed volumes' particles block (a no-op without the Air zones define)
}

QString wwVolPartSummary()
{
	const VpState & s = vps();
	return QStringLiteral( "volpart=%1%2 red=%3" ).arg( s.on ? QStringLiteral( "on" ) : QStringLiteral( "off" ) )
		.arg( s.pinned ? QStringLiteral( "(pinned)" ) : QString() ).arg( s.red );
}

WwVolAirNativeKeys wwVolAirNativeKeys( Scene * scene )
{
	WwVolAirNativeKeys out;
	if ( !scene )
		return out;
	const VaState & s = vs();
	auto it = vaGpus().constFind( nullptr );
	if ( it == vaGpus().constEnd() )
		return out;
	const VaGpu & g = *it;
	if ( !( s.on && g.ready && g.doc == scene->nifModel ) )
		return out;
	const std::uintptr_t integK = g.vkKeys.at( VaVkKeys::Integ );
	if ( !WwVkPresent::sharedTargetIs( integK, 0 ) )
		return out;
	out.on = true;
	out.integKey = integK;
	out.farClamp = g.tileValid && !( s.red & 2097152 );
	out.tileKey = out.farClamp && WwVkPresent::sharedTargetIs( g.vkKeys.at( VaVkKeys::Tile ), 0 ) ? g.vkKeys.at( VaVkKeys::Tile ) : 0;
	out.terrKey = g.terrOn && WwVkPresent::sharedTargetIs( g.vkKeys.at( VaVkKeys::Terr ), 0 ) ? g.vkKeys.at( VaVkKeys::Terr ) : 0;
	out.rainKey = g.rfTail.on ? wwCloudMapNativeKey() : 0;
	out.noiseKey = WwVkPresent::sharedTargetIs( g.vkKeys.at( VaVkKeys::Noise ), 0 ) ? g.vkKeys.at( VaVkKeys::Noise ) : 0;
	out.envHistKey = 0;
	out.cols = g.cols;
	out.rows = g.rows;
	out.slices = g.slices;
	out.texW = g.texW;
	out.texH = g.texH;
	out.texD = g.texD;
	out.half = g.half;
	return out;
}

bool wwVolAirPassNative( Scene * scene, const void * globalUboBytes, const void * shadowUboBytes,
	std::uintptr_t depthKey, bool run )
{
	if ( !scene || !globalUboBytes )
		return false;
	VaState & s = vs();
	VaGpu & g = vaGpus()[nullptr];
	g.ready = false;
	if ( !s.on ) {
		s.last = QStringLiteral( "off" );
		return false;
	}
	if ( !run )
		return false;
	const FloatVector4 * pm = scene->activeProjection();
	if ( !pm || pm[3][3] == 1.0f ) {
		s.last = QStringLiteral( "refused(orthographic)" );
		return false;
	}
	int W = 0, H = 0;
	WwVkPresent::toneFrameSize( W, H );
	if ( W <= 0 || H <= 0 )
		WwVkPresent::viewSize( W, H );
	if ( W <= 0 || H <= 0 )
		return false;

	WwFog fog;
	const WwCellLighting * L = wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr;
	const bool haveFog = wwLookdevFogNow( fog );
	if ( !haveFog || !( fog.K[0][0] > 0.0f ) ) {
		s.last = QStringLiteral( "refused(no fog records)" );
		return false;
	}
	const float apHazeKm = wwAtmoApActive() && wwAtmoFrame().valid ? wwAtmoFrame().haze[0] : 0.0f;
	VaMedium M = vaFit( fog.K, ( s.red & 32 ) != 0, ( s.red & 128 ) != 0,
		s.apStackRed ? 0.0f : apHazeKm / kUnitsPerKm );
	{
		// Wave 278N: Port physBase (RECX physicalWeather + visibility) from wwVolAirPass so Pure Vulkan
		// derives M.sigma0 from the .recx visibility (Koschmieder) instead of falling back to vanilla ESM
		// fog distances (which were 10x too dense on CommonwealthOvercast and buried overcast clouds!).
		const WwWeatherRecx & wr = wwWeatherRecx();
		const bool physAtmoKey = wr.on && wwRecxSourceIsFile( wr.sources, "physicalWeather" );
		const float physVisM = wr.on && wwRecxSourceIsFile( wr.sources, "visibility" ) ? wr.visibilityM : -1.0f;
		const bool physBase = physAtmoKey && physVisM > 0.0f && !vaFitWthrRed() && !( L && L->interior ) && !( s.red & ( 32 | 128 ) );
		if ( physBase ) {
			M.sigma0 = airrecx::baseSigmaPerUnit( physVisM, WwAtmoMath::kRay[1] + WwAtmoMath::kMieE, kUnitsPerKm );
			M.apCut = false;
			M.band = false;
			M.invH = 0.0f;
			M.farD = airrecx::reach( M.sigma0 );
			if ( vaDensPinEarly() && vaDensPin() > 0.0f )
				M.sigma0 *= vaDensPin();
		}
		M.sigma0 = WwRecxWire::volExtinction( M.sigma0, wr.volExtinctionScale );
		M.farD = WwRecxWire::volViewDistance( M.farD, wr.volViewDistanceM, kUnitsPerKm / 1000.0f );
		const float unitsPerM = kUnitsPerKm / 1000.0f;
		M.sigma0 = wwWxOv( WwWx::AirDensity, M.sigma0 * kUnitsPerKm ) / kUnitsPerKm;
		const float hM = wwWxOv( WwWx::AirHeightScale, M.invH > 0.0f ? 1.0f / ( M.invH * unitsPerM ) : 0.0f );
		M.invH = hM > 0.0f ? 1.0f / ( hM * unitsPerM ) : 0.0f;
	}
	const float nearD = kNearMin;
	// Wave 259: Match Fusion Shaders extended exterior froxel reach on large .lodh vistas so lit fog doesn't pop off at mid-range.
	const float extMinFar = ( L && L->interior ) ? ( kNearMin * 4.0f ) : 32768.0f;
	const float farD = std::max( M.farD, extMinFar );
	const float logRatio = std::log( farD / nearD );

	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float camZw = 0.0f;
	for ( int j = 0; j < 3; j++ )
		camZw -= vt.rotation( j, 2 ) * vt.translation[j] / sc;
	float gzFrame = 0.0f, gxyFrame[2] = { 0.0f, 0.0f }, ghFrame = 0.0f;
	if ( !( L && L->interior ) )
		wwLookdevGroundFrame( scene, gzFrame, gxyFrame, ghFrame );
	const float fogView[4] = { vt.rotation( 0, 2 ) / sc, vt.rotation( 1, 2 ) / sc, vt.rotation( 2, 2 ) / sc, camZw - gzFrame };
	const float distScale = 1.0f / sc;
	const BoundSphere bs = scene->bounds();
	const float topW = s.sphereTop ? bs.center[2] + bs.radius : vaShapesTop( scene, bs );
	WW_SWITCH_STATIC( bool, topFallRed, wwEnv( "WW_CELL_AIR_TOPFALL_RED" ).trimmed() == "1" );
	// Step 3 (bungo1 30-volumetric-fog-shafts §4.3): anchor exterior fog ceiling to weather haze height (H_fog)
	// instead of local loaded-cell vaShapesTop + 120 m collapse, so distant Radstorm/Foggy hills stay fogged.
	const WwAtmoFrame & afTop = wwAtmoFrame();
	const float weatherTop = ( afTop.valid && afTop.haze[1] > 0.0f )
		? std::clamp( ( afTop.haze[2] + afTop.haze[1] ) * kUnitsPerKm, 0.35f * kUnitsPerKm, 1.20f * kUnitsPerKm )
		: ( 0.50f * kUnitsPerKm );
	const float localTop = topW - gzFrame;
	const float zTop = ( topFallRed || ( L && L->interior ) ) ? localTop : std::max( localTop, weatherTop );
	const float fallH = ( afTop.valid && afTop.haze[1] > 0.0f )
		? std::max( 0.25f * kUnitsPerKm, afTop.haze[1] * kUnitsPerKm ) : ( 0.35f * kUnitsPerKm );
	const float invTopH = topFallRed || ( L && L->interior ) ? 0.0f : ( 1.0f / fallH );

	float medRec[12] = { 0.60f, 1.52f, 3.31f, 2, 2, 2, 1, 1, 1, 0.75f, 0, 1 };
	if ( L && L->interior )
		std::copy( L->godRay, L->godRay + 12, medRec );
	else
		wwLookdevGodRays( medRec, nullptr );
	const bool recordHue = ( s.red & 524288 ) != 0 || vaPhaseRecordHue();
	VaPhase ph = vaPhase( medRec, recordHue );
	VaLayer G;
	if ( !( s.red & 16384 ) ) {
		vaNearShare( fog.K, M, G );
		vaGround( fog.K, M, L && L->interior, ( s.red & 32768 ) != 0, G );
		vaKeepStreet( M, G );
	}
	const VaGrid grid = vaGridOf( s.grid );
	const int cols = std::max( 1, ( W + grid.px - 1 ) / grid.px );
	const int rows = std::max( 1, ( H + grid.px - 1 ) / grid.px );
	const int slices = grid.slices;
	const bool half = !s.f32;
	const std::uintptr_t injectKey = g.vkKeys.at( VaVkKeys::Inject );
	const std::uintptr_t integKey = g.vkKeys.at( VaVkKeys::Integ );
	const std::uintptr_t tileKey = g.vkKeys.at( VaVkKeys::Tile );

	std::string why;
	if ( !WwVkPresent::sharedTargetIs( injectKey, 0 ) || g.texW != cols || g.texH != rows || g.texD != slices || g.half != half ) {
		if ( !WwVkPresent::sharedTargetNative( injectKey, 1, cols, rows, slices, GL_RGBA32F, why ) ) {
			s.last = QStringLiteral( "refused(native inject: %1)" ).arg( QString::fromStdString( why ) );
			return false;
		}
		if ( !WwVkPresent::sharedTargetNative( integKey, 1, cols, rows, slices, half ? GL_RGBA16F : GL_RGBA32F, why ) ) {
			s.last = QStringLiteral( "refused(native integ: %1)" ).arg( QString::fromStdString( why ) );
			return false;
		}
	}
	const bool haveTile = depthKey != 0 && WwVkPresent::sharedTargetNative( tileKey, 0, cols, rows, 1, GL_RG32F, why );

	float sunDir[3] = { 0, 0, 1 }, sunDiff[4] = { 1, 1, 1, 1 }, sunAmb[4] = {};
	wwLookdevLight( sunDir, sunDiff, sunAmb );
	float sunView[3] = {};
	for ( int i = 0; i < 3; i++ )
		sunView[i] = vt.rotation( i, 0 ) * sunDir[0] + vt.rotation( i, 1 ) * sunDir[1] + vt.rotation( i, 2 ) * sunDir[2];
	const float airMedV[4] = { M.sigma0, M.zb, M.invH, zTop };
	const float airLayerV[4] = { G.w, G.zn, G.invHn, G.s };
	const float airGroundV[4] = { G.zg, G.invHg, invTopH, vaSunDifRed() ? 0.0f : 1.0f + ph.gi[3] };
	const WwAtmoNativeKeys ak = wwAtmoNativeKeys();

	const std::uintptr_t terrKey = g.vkKeys.at( VaVkKeys::Terr );
	{
		const WwFogTerrGrid & tg = wwFogTerrainGrid();
		float gz = 0.0f, gxy[2] = { 0.0f, 0.0f }, gh = 0.0f;
		const bool exterior = !( L && L->interior );
		const bool wantTerr = wwFogTerrainWanted();
		if ( wantTerr && exterior )
			wwLookdevGroundFrame( scene, gz, gxy, gh );
		if ( wantTerr && exterior && G.s > 0.0f )
			wwFogTerrainRequest();
		const bool flat = tg.gen != 0 && wwFogTerrainFlatAt( tg, gz );
		bool terrOn = wantTerr && exterior && G.s > 0.0f && tg.gen != 0 && tg.nx > 1 && tg.ny > 1 && !flat;
		if ( terrOn ) {
			const bool fine = tg.fnx == tg.nx && tg.F.size() == tg.H.size();
			const bool hasWet = tg.W.size() == tg.H.size();
			const bool needUpload = ( g.terrGen != tg.gen ) || !WwVkPresent::sharedTargetIs( terrKey, 0 );
			if ( needUpload ) {
				std::string twhy;
				const std::size_t layerBytes = tg.H.size() * sizeof( float );
				std::vector<float> zeroWet;
				if ( !hasWet )
					zeroWet.assign( tg.H.size(), 0.0f );
				const bool okAlloc = WwVkPresent::sharedTargetNative( terrKey, 2, tg.nx, tg.ny, 3, GL_R32F, twhy );
				const bool okL0 = okAlloc && WwVkPresent::sharedUploadNative( terrKey, tg.H.data(), layerBytes, 0, 0, false, twhy );
				const bool okL1 = okL0 && WwVkPresent::sharedUploadNative( terrKey, fine ? tg.F.data() : tg.H.data(), layerBytes, 0, 1, false, twhy );
				const bool okL2 = okL1 && WwVkPresent::sharedUploadNative( terrKey, hasWet ? tg.W.data() : zeroWet.data(), layerBytes, 0, 2, false, twhy );
				if ( okL2 )
					g.terrGen = tg.gen;
				else
					terrOn = false;
			}
			if ( terrOn ) {
				wwFogTerrainXf( tg, false, g.terrXf );
				wwFogTerrainXf( tg, fine, g.terrFineXf );
				if ( !fine )
					wwFogTerrainXf( WwFogTerrGrid(), false, g.terrFineXf );
				g.terrRef = gz;
			}
		}
		g.terrOn = terrOn;
		g.terrNote = terrOn
			? QStringLiteral( "on(native %1x%2 cell=%3 ref=%4 shapes=%5 water=%6 wet=%7)" )
				.arg( tg.nx ).arg( tg.ny ).arg( tg.cell, 0, 'f', 0 ).arg( double( gz ), 0, 'f', 1 )
				.arg( tg.shapes ).arg( tg.water ).arg( tg.wet )
			: !wantTerr ? QStringLiteral( "off(red absolute)" )
			: !exterior ? QStringLiteral( "off(interior)" )
			: !( G.s > 0.0f ) ? QStringLiteral( "off(no ground layer)" )
			: flat ? QStringLiteral( "off(flat)" )
			: QStringLiteral( "off(no terrain heights)" );
	}

	WwCellLightsNative ln;
	const bool haveLights = wwCellLightsNativeUpdate( scene, ln ) && ln.lightsBufKey != 0 && ln.lightCount > 0;

	/* Wave 317p (cell -15,17, Rain h14, 5822 u over the sea: a 151/227/255 line on the sea's horizon, the band's colour
	 * = the far air's own light): the GL air took the clouds' shadow (shadowset.cpp wwCloudShadowUniforms, volume), the
	 * native one never did, so its sun shone under a closed deck (airSun: volCsm 0 -> airCloudShadow -> ussCloudT 1).
	 * Stage 1 now reads the same map the cell's surfaces do; the cloud shadow's red noinject keeps it out, as on GL */
	float cloudFv[16] = {}, cloudFar[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
	const std::uintptr_t cloudKey = wwCloudShadowNativeKey();
	const bool cloudOn = cloudKey != 0 && wwCloudShadowNativeParams( scene, cloudFv, cloudFar, true, 0.3f );
	float natAlb[3] = { 1.0f, 1.0f, 1.0f };
	if ( !s.greyAlbedo )
		WwAtmoMath::hazeAirAlbedo( natAlb );
	WwAtmoAirExtras natAx;
	const bool natAxOn = !s.greyAlbedo && wwAtmoAirExtras( natAx );
	float natAxV[3] = { 0.0f, 0.0f, 1.0f };
	if ( natAxOn ) {
		float lv[3];
		for ( int i = 0; i < 3; i++ )
			lv[i] = vt.rotation( i, 0 ) * natAx.lightW[0] + vt.rotation( i, 1 ) * natAx.lightW[1] + vt.rotation( i, 2 ) * natAx.lightW[2];
		const float ll = std::max( std::sqrt( lv[0] * lv[0] + lv[1] * lv[1] + lv[2] * lv[2] ), 1e-6f );
		for ( int i = 0; i < 3; i++ )
			natAxV[i] = lv[i] / ll;
	}

	/* Wave 317r: the fog's K rows as the frame draws them (lookdevstage.cpp wwLookdevFogDrawnK: colours in the light's units,
	 * on the sky horizon's step) and fogUnit with them, as GL's air read them off the program. Sent raw, the records' 0..1
	 * colours tinted the env share with their own hue (a cyan line on the sea's horizon under rain) and put the veil's rec
	 * a light unit under its open. Red WW_CELL_AIR_RED=rawfogk: the records' K, fogUnit 1 */
	float drawnK[6][4];
	float drawnUnit = 1.0f;
	const bool drawnOk = !s.rawFogK && wwLookdevFogDrawnK( drawnK, &drawnUnit );
	if ( !drawnOk ) {
		std::memcpy( drawnK, fog.K, sizeof drawnK );
		drawnUnit = 1.0f;
	}
	auto packCommon = [&]( WwVkPresent::FxNativePack & pk, int stage ) {
		pk.i1( "fogOn", 1 );
		pk.i1( "ussCloudOn", cloudOn ? 1 : 0 );
		if ( cloudOn ) {
			pk.m4( "ussCloudFromView", cloudFv );
			pk.f4( "ussCloudFar", cloudFar[0], cloudFar[1], cloudFar[2], cloudFar[3] );
		}
		pk.f4v( "fogK", &drawnK[0][0], 6 );
		pk.f4( "fogView", fogView[0], fogView[1], fogView[2], fogView[3] );
		pk.f1( "fogDistScale", distScale );
		pk.f4( "fogSun", sunView[0], sunView[1], sunView[2], 0.0f );
		pk.f4( "fogSunColour", sunDiff[0], sunDiff[1], sunDiff[2], 0.0f );
		pk.f1( "fogUnit", drawnUnit );
		pk.f4( "airMed", airMedV[0], airMedV[1], airMedV[2], airMedV[3] );
		pk.f4( "airLayer", airLayerV[0], airLayerV[1], airLayerV[2], airLayerV[3] );
		pk.f4( "airGround", airGroundV[0], airGroundV[1], airGroundV[2], airGroundV[3] );
		pk.i1( "airTerrOn", g.terrOn ? 1 : 0 );
		if ( g.terrOn ) {
			pk.f4( "airTerrXf", g.terrXf[0], g.terrXf[1], g.terrXf[2], g.terrXf[3] );
			pk.f4( "airTerrFineXf", g.terrFineXf[0], g.terrFineXf[1], g.terrFineXf[2], g.terrFineXf[3] );
			pk.f1( "airTerrRef", g.terrRef );
		}
		pk.i1( "airSunLayer", s.sunColumn ? 0 : 1 );
		pk.i1( "airEnvFogHue", s.envHue ? 0 : 1 );
		/* Wave 317p: two of GL's air terms the native pack dropped (read as 0): the haze albedo (NIGHTHAZE1) and the haze's
		 * glow / overrides; red greyalbedo as on GL. Wave 317r: the third, the veil (volVeil, FARCITYWASH1), on the drawn K
		 * above. On the records' raw K its rec sat a light unit under its open and took the sea's horizon under rain to black
		 * (9/10/10, cell -15,17 h14); on the drawn K it greys Overcast's far sea, leaves Clear (h14, h23) and Rain h14 within
		 * a run's noise, and takes Rain h23 down 0.6 of a level at the horizon. Off with red veilphys, and with the raw K (rawfogk / no weather) */
		pk.i1( "volVeil", ( s.veilPhys || !drawnOk ) ? 0 : 1 );
		pk.f3( "airAlbedoD", natAlb[0] - 1.0f, natAlb[1] - 1.0f, natAlb[2] - 1.0f );
		pk.i1( "airXOn", natAxOn ? 1 : 0 );
		if ( natAxOn ) {
			pk.f3( "airEmit", natAx.glow[0], natAx.glow[1], natAx.glow[2] );
			pk.f3( "airInsc", natAx.inscatter[0], natAx.inscatter[1], natAx.inscatter[2] );
			pk.f3( "airDirC", natAx.dir[0], natAx.dir[1], natAx.dir[2] );
			pk.f3( "airDirV", natAxV[0], natAxV[1], natAxV[2] );
			pk.f1( "airDirExp", natAx.dirExp );
			pk.f1( "airDirStart", natAx.dirStartM * 0.001f / WwAtmoMath::kUnitKm );
		}
		pk.i1( "volRed", s.red & ~1 );
		pk.f4v( "volPhase", &ph.w[0][0], 3 );
		pk.f4( "volGi", ph.gi[0], ph.gi[1], ph.gi[2], ph.gi[3] );
		pk.i1( "volStage", stage );
		pk.i1( "volLayer", 0 );
		const int dims[3] = { cols, rows, slices };
		pk.setIv( "volDims", dims, 3 );
		pk.f2( "volProj", pm[0][0], pm[1][1] );
		pk.f2( "volProjZ", pm[2][2], pm[3][2] );
		pk.f4( "volSlices", nearD, logRatio, float( slices ), 1.0f );
		pk.i1( "volTerms", s.terms );
		pk.i1( "volCsm", 0 );
		pk.i1( "volDepthSkip", haveTile ? 1 : 0 );
		pk.i1( "volGbufZ", 1 );
		pk.i2( "volGbufSize", W, H );
		pk.i1( "cellOn", 1 );
		pk.i1( "cellInterior", L && L->interior ? 1 : 0 );
		pk.i1( "cellLightCount", haveLights ? ln.lightCount : 0 );
		if ( haveLights ) {
			pk.f4( "cellLightPhys", ln.cellLightPhys[0], ln.cellLightPhys[1], ln.cellLightPhys[2], ln.cellLightPhys[3] );
			pk.f4( "cellLightPhysB", ln.cellLightPhysB[0], ln.cellLightPhysB[1], ln.cellLightPhysB[2], ln.cellLightPhysB[3] );
			pk.i1( "cellRed", ln.cellRed );
			if ( ln.fogScaleBase >= 0 ) {
				pk.i1( "cellFogScaleOn", 1 );
				pk.i1( "cellFogScaleBase", ln.fogScaleBase );
			}
		}
		pk.i1( "cellHasDir", 1 );
		pk.f3( "cellDirColor", sunDiff[0], sunDiff[1], sunDiff[2] );
		pk.f3( "cellDirTo", sunDir[0], sunDir[1], sunDir[2] ); // Wave 253: world-space sun dir (not sunView!) so VolAir sun scattering aligns with the sun
		pk.f1( "cellSunScale", wwLookdevSunlightScale() );
		// Wave 260: Pack cellExtDalc + cellDalc (not just volFlat) so wantAmb / cellAmbient() scatters sky & moonlight
		// into exterior froxel fog instead of attenuating the scene to pitch black at high fog density.
		if ( ln.cellHasDalc || ln.cellExtDalc ) {
			pk.i1( "cellHasDalc", ln.cellHasDalc ? 1 : 0 );
			pk.i1( "cellExtDalc", ln.cellExtDalc ? 1 : 0 );
			pk.f4v( "cellDalc", ln.cellDalc, 3 );
		}
		float dalc[6][3] = {};
		if ( wwLookdevDalc( dalc ) ) {
			if ( !( ln.cellHasDalc || ln.cellExtDalc ) )
				pk.i1( "cellHasDalc", 1 );
			float fl[18];
			for ( int a = 0; a < 6; a++ )
				for ( int c = 0; c < 3; c++ )
					fl[a * 3 + c] = dalc[a][c];
			pk.f3v( "volFlat", fl, 6 );
		}
		for ( int k = 0; k < 3; k++ ) {
			float wv = 0.0f;
			for ( int j = 0; j < 3; j++ )
				wv -= vt.rotation( j, k ) * vt.translation[j];
			pk.f4( "cellRow", vt.rotation( 0, k ) / sc, vt.rotation( 1, k ) / sc, vt.rotation( 2, k ) / sc, wv / sc, k );
		}
	};

	if ( haveTile ) {
		WwVkPresent::AirInjectRun ir;
		ir.rt = false;
		ir.wwDefs = WwVkPresent::airInjectKey( false );
		ir.cols = cols;
		ir.rows = rows;
		ir.tileKey = tileKey;
		ir.native.globalUbo = globalUboBytes;
		ir.native.globalBytes = WwVkPresent::kFxGlobalBytes;
		ir.native.shadowUbo = shadowUboBytes;
		ir.native.shadowBytes = shadowUboBytes ? 256 : 0;
		ir.native.addImg( "volGbuf", depthKey, 0x2600, 0x2600 );
		if ( cloudOn )
			ir.native.addImg( "ussCloudMap", cloudKey );	// Wave 317p: packCommon says ussCloudOn here too
		WwVkPresent::WaterRun & wr = WwVkPresent::airInjectScratch();
		wr = WwVkPresent::WaterRun();
		std::memset( wr.psLoose, 0, sizeof( wr.psLoose ) );
		wr.psBytes = WwVkPresent::kT_airinjectPsBytes;
		WwVkPresent::FxNativePack pk( WwVkPresent::kT_airinjectPs, int( std::size( WwVkPresent::kT_airinjectPs ) ),
			wr.psLoose, wr.psBytes );
		packCommon( pk, 0 );
		g.tileValid = WwVkPresent::airInjectRunState( ir, wr, why );
	} else {
		g.tileValid = false;
	}

	{
		WwVkPresent::AirTemporalRun tr;
		tr.rt = false;
		tr.wwDefs = WwVkPresent::airTemporalKey( false );
		tr.cols = cols;
		tr.rows = rows;
		tr.slices = slices;
		tr.strata = 0;
		tr.injectKey = injectKey;
		tr.far = true;
		tr.plain = true;
		tr.base = 0;
		tr.k0 = 0;
		tr.k1 = slices;
		tr.native.globalUbo = globalUboBytes;
		tr.native.globalBytes = WwVkPresent::kFxGlobalBytes;
		tr.native.shadowUbo = shadowUboBytes;
		tr.native.shadowBytes = shadowUboBytes ? 256 : 0;
		if ( g.tileValid )
			tr.native.addImg( "volTile", tileKey, 0x2600, 0x2600 );
		if ( ak.transKey )
			tr.native.addImg( "atSkyTransTex", ak.transKey );
		if ( g.terrOn )
			tr.native.addImg( "airTerr", terrKey );
		if ( cloudOn )
			tr.native.addImg( "ussCloudMap", cloudKey );	// Wave 317p
		if ( haveLights )
			tr.native.addBuf( "cellLights", ln.lightsBufKey );
		WwVkPresent::WaterRun & wr = WwVkPresent::airTemporalScratch( true, true );
		wr = WwVkPresent::WaterRun();
		std::memset( wr.psLoose, 0, sizeof( wr.psLoose ) );
		wr.psBytes = WwVkPresent::kT_airinjectPsBytes;
		WwVkPresent::FxNativePack pk( WwVkPresent::kT_airinjectPs, int( std::size( WwVkPresent::kT_airinjectPs ) ),
			wr.psLoose, wr.psBytes );
		packCommon( pk, 1 );
		if ( !WwVkPresent::airTemporalRunState( tr, wr, why ) ) {
			s.last = QStringLiteral( "refused(native stage1: %1)" ).arg( QString::fromStdString( why ) );
			return false;
		}
	}

	{
		WwVkPresent::FogIntegRun fi;
		fi.inject = injectKey;
		fi.integ = integKey;
		fi.f32 = !half;
		fi.grid[0] = { cols, rows, 0, slices };
		if ( !WwVkPresent::fogIntegRun( fi, why ) ) {
			s.last = QStringLiteral( "refused(native integ: %1)" ).arg( QString::fromStdString( why ) );
			return false;
		}
	}

	g.cols = cols;
	g.rows = rows;
	g.slices = slices;
	g.texW = cols;
	g.texH = rows;
	g.texD = slices;
	g.farOn = false;
	g.farCols = g.farRows = g.farSlices = 0;
	g.half = half;
	g.near = nearD;
	g.logRatio = logRatio;
	std::copy( airMedV, airMedV + 4, g.med );
	std::copy( airLayerV, airLayerV + 4, g.layer );
	std::copy( airGroundV, airGroundV + 4, g.ground );
	for ( int k = 0; k < 3; k++ )
		std::copy( ph.w[k], ph.w[k] + 4, g.phase[k] );
	std::copy( ph.gi, ph.gi + 4, g.gi );
	g.csm = false;
	g.doc = scene->nifModel;
	g.ready = true;
	g.frame++;

	VaPub & pub = vaPub();
	std::copy( g.med, g.med + 4, pub.med );
	std::copy( g.layer, g.layer + 4, pub.layer );
	std::copy( g.ground, g.ground + 2, pub.ground );
	pub.t.start();

	s.last = QStringLiteral( "on(native,%1x%2x%3,terr=%4)" ).arg( cols ).arg( rows ).arg( slices ).arg( g.terrNote );
	{
		static QString sLastNote;
		const QString cur = QStringLiteral( "terr=%1 sigma0=%2 invH=%3 G.s=%4 invHg=%5 zTop=%6" )
			.arg( g.terrNote )
			.arg( double( M.sigma0 ), 0, 'g', 4 )
			.arg( double( M.invH ), 0, 'g', 4 )
			.arg( double( G.s ), 0, 'f', 3 )
			.arg( double( G.invHg ), 0, 'g', 4 )
			.arg( double( zTop ), 0, 'f', 0 );
		if ( cur != sLastNote ) {
			sLastNote = cur;
			std::fprintf( stderr, "volair native: %s\n", qPrintable( cur ) );
		}
	}
	return true;
}

bool wwVolAirSkyDrawNative( Scene * scene, const void * globalUboBytes, bool probes )
{
	if ( !scene || !globalUboBytes || scene->selecting || probes )
		return false;
	VaState & s = vs();
	if ( s.inPass || !s.on || ( s.red & 1 ) || ( s.red & 65536 ) || !wwLookdevFogWanted( scene ) || !wwCellHdrActive() )
		return false;
	auto it = vaGpus().find( nullptr );
	if ( it == vaGpus().end() )
		return false;
	VaGpu & g = *it;
	if ( !g.ready || g.doc != scene->nifModel )
		return false;
	int w = 0, h = 0;
	WwVkPresent::toneFrameSize( w, h );
	if ( w <= 0 || h <= 0 )
		return false;

	WwFog fog;
	if ( !wwLookdevFogNow( fog ) )
		return false;
	const WwAtmoNativeKeys ak = wwAtmoNativeKeys();
	const WwVolAirNativeKeys vk = wwVolAirNativeKeys( scene );
	if ( !vk.on )
		return false;

	WwVkPresent::VolSkyRun t;
	t.w = w;
	t.h = h;
	t.vp[0] = 0;
	t.vp[1] = 0;
	t.vp[2] = w;
	t.vp[3] = h;
	t.overSky = wwCellHdrSkyIn();
	std::memcpy( t.global, globalUboBytes, sizeof( t.global ) );

	auto setSlot = []( WwVkPresent::FxTex & x, std::uintptr_t key, int type, int sampler ) {
		x = WwVkPresent::FxTex();
		x.type = type;
		x.shared = key;
		x.sampler = sampler;
	};
	setSlot( t.tex[0], ak.apKey, 1, WwVkPresent::kFxLinearClamp );
	setSlot( t.tex[1], vk.terrKey, 2, WwVkPresent::kFxLinearClamp );
	setSlot( t.tex[2], vk.rainKey, 0, WwVkPresent::kFxLinearClamp );
	setSlot( t.tex[3], vk.integKey, 1, WwVkPresent::kFxLinearClamp );
	setSlot( t.tex[4], vk.tileKey, 0, WwVkPresent::kFxNearestClamp );
	setSlot( t.tex[5], ak.transKey, 0, WwVkPresent::kFxLinearClamp );
	setSlot( t.tex[6], vk.noiseKey, 1, WwVkPresent::kFxLinearRepeat );

	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float camZw = 0.0f;
	for ( int j = 0; j < 3; j++ )
		camZw -= vt.rotation( j, 2 ) * vt.translation[j] / sc;
	float gzFrame = 0.0f, gxyFrame[2] = { 0.0f, 0.0f }, ghFrame = 0.0f;
	const WwCellLighting * Lsky = wwCellLightsWanted( scene ) ? wwCellLightsFor( scene->nifModel ) : nullptr;
	if ( !( Lsky && Lsky->interior ) )
		wwLookdevGroundFrame( scene, gzFrame, gxyFrame, ghFrame );
	float sunDir[3] = { 0, 0, 1 }, sunDiff[4] = { 1, 1, 1, 1 }, sunAmb[4] = {};
	wwLookdevLight( sunDir, sunDiff, sunAmb );
	float sunView[3] = {};
	for ( int i = 0; i < 3; i++ )
		sunView[i] = vt.rotation( i, 0 ) * sunDir[0] + vt.rotation( i, 1 ) * sunDir[1] + vt.rotation( i, 2 ) * sunDir[2];

	WwVkPresent::FxNativePack pk( WwVkPresent::kT_volsky, int( std::size( WwVkPresent::kT_volsky ) ), t.loose );
	pk.i1( "fogOn", 1 );
	{	// Wave 317r: the fog's K as the frame draws it, as in the air pass (red WW_CELL_AIR_RED=rawfogk: the records' K)
		float dK[6][4];
		float dU = 1.0f;
		if ( vs().rawFogK || !wwLookdevFogDrawnK( dK, &dU ) ) {
			std::memcpy( dK, fog.K, sizeof dK );
			dU = 1.0f;
		}
		pk.f4v( "fogK", &dK[0][0], 6 );
		pk.f1( "fogUnit", dU );
	}
	pk.f4( "fogView", vt.rotation( 0, 2 ) / sc, vt.rotation( 1, 2 ) / sc, vt.rotation( 2, 2 ) / sc, camZw - gzFrame );
	pk.f1( "fogDistScale", 1.0f / sc );
	pk.f4( "fogSun", sunView[0], sunView[1], sunView[2], 0.0f );
	pk.f4( "fogSunColour", sunDiff[0], sunDiff[1], sunDiff[2], 0.0f );
	{
		float fn[4] = {}, fnh = 0.0f, dome = 0.0f;
		wwLookdevFogNightNow( fn, fnh, dome );
		pk.f4( "fogNight", fn[0], fn[1], fn[2], fn[3] );
		pk.f1( "fogNightHue", fnh );
		pk.f1( "volSkyDome", dome );
	}
	pk.i1( "volOn", 1 );
	pk.f4( "volRect", 0.0f, 0.0f, 1.0f / float( w ), 1.0f / float( h ) );
	pk.i1( "volFarClamp", vk.farClamp ? 1 : 0 );
	pk.f4( "volSlices", g.near, g.logRatio, float( g.slices ), 1.0f );
	pk.i1( "volProbe", s.probe );
	pk.i1( "volFogBlend", s.fogBlend );
	pk.f4( "volFar", g.farStart, g.farLog, float( g.farSlices ), g.farOn ? 1.0f : 0.0f );
	const float tw = float( std::max( g.texW, 1 ) ), th = float( std::max( g.texH, 1 ) );
	pk.f4( "volPack", float( g.cols ) / tw, float( g.rows ) / th, float( g.farCols ) / tw, float( g.farRows ) / th );
	pk.f4( "volPackDims", tw, th, float( std::max( g.texD, 1 ) ), float( g.slices ) );
	pk.f4( "volAirMed", g.med[0], g.med[1], g.med[2], g.med[3] );
	pk.f4( "volAirLayer", g.layer[0], g.layer[1], g.layer[2], g.layer[3] );
	pk.f4( "volAirGround", g.ground[0], g.ground[1], g.ground[2], g.ground[3] );
	const bool terrSky = ( vk.terrKey != 0 );
	pk.i1( "volAirFlags", vaAirFlagsOf( scene, s, g, terrSky ) );
	if ( terrSky ) {
		float row[2][4];
		for ( int k = 0; k < 2; k++ ) {
			float wv = 0.0f;
			for ( int j = 0; j < 3; j++ )
				wv -= vt.rotation( j, k ) * vt.translation[j];
			row[k][0] = vt.rotation( 0, k ) / sc;
			row[k][1] = vt.rotation( 1, k ) / sc;
			row[k][2] = vt.rotation( 2, k ) / sc;
			row[k][3] = wv / sc;
		}
		float U[4], V[4];
		wwFogTerrainViewRows( row[0], row[1], g.terrXf, U, V );
		pk.f4( "volAirTerrU", U[0], U[1], U[2], U[3] );
		pk.f4( "volAirTerrV", V[0], V[1], V[2], V[3] );
		wwFogTerrainViewRows( row[0], row[1], g.terrFineXf, U, V );
		pk.f4( "volAirTerrFU", U[0], U[1], U[2], U[3] );
		pk.f4( "volAirTerrFV", V[0], V[1], V[2], V[3] );
		pk.f1( "volAirTerrRef", g.terrRef );
	}
	pk.i1( "volSkyMode", 0 );
	pk.i1( "volSkyOn", 1 );
	pk.i1( "volSkySea", wwEndlessSeaReach( scene ) > 0.0f && wwEndlessSeaAirFlat() ? 1 : 0 );
	// Wave 278M: Pack Aerial Perspective (atAp / atApProj / atApDouble / atApSkyRule) so volsky_view_ps
	// computes the AP residual instead of double-counting the atmosphere and erasing volumetric clouds.
	const bool apOn = ak.valid && ( ak.apKey != 0 ) && wwAtmoApActive();
	pk.f4( "atAp", apOn ? 1.0f : 0.0f, ak.apMaxKm, apOn ? ak.apKmPerView : 0.0f, apOn ? float( std::max( ak.apN, 1 ) ) : 1.0f );
	pk.f4( "atApProj", ak.apProj[0], ak.apProj[1], ak.apProj[2], ak.apProj[3] );
	pk.f1( "atApDouble", ak.apDouble );
	pk.i1( "atApSkyRule", ak.apSkyRule );
	const WwAtmoFrame & af = wwAtmoFrame();
	if ( af.valid ) {
		const float * ray = WwAtmoMath::rayK(), * oz = WwAtmoMath::ozoneK();
		const WwAtmoMath::HazeOptics & ho = WwAtmoMath::hazeOptics();
		pk.f1( "atSkyCamR", af.camR );
		pk.f3( "atRay", ray[0], ray[1], ray[2] );
		pk.f1( "atMieS", WwAtmoMath::kMieS );
		pk.f1( "atMieE", WwAtmoMath::kMieE );
		pk.f3( "atHaze", af.haze[0], af.haze[1], af.haze[2] );
		pk.f3( "atOzone", oz[0], oz[1], oz[2] );
		pk.f1( "atG", ho.g );
		pk.f3( "atHazeAlbedo", ho.albedo[0], ho.albedo[1], ho.albedo[2] );
		pk.f3( "atHazeSpec", ho.spec[0], ho.spec[1], ho.spec[2] );
		pk.f1( "atMsOld", 0.0f );
	}
	std::string why;
	return WwVkPresent::volSkyRun( t, why );
}
