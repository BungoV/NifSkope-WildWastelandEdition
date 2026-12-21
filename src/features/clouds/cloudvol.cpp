#include "cloudvol.h"
#include "cloudmap.h"
#include "cloudnoise.h"
#include "cloudvolmath.h"
#include "cloudshadowmath.h"	// RestTau: the column-profile map's light space
#include "clouddeckmath.h"	// lane SKYLIGHT1: the deck's light on the ground
#include "cloudrecx14math.h"	// lane CLOUDRECX1
#include "cloudcaljobs.h"	// lane PERFFIX3: the coverage tables off the GL thread
#include "cloudfly.h"
#include "cloudlightning.h"	// lane CLOUD6f: the storm's lightning inside the clouds
#include "cloudbolt.h"	// Wave 282D: the drawn channel of a cloud-to-ground strike (Fusion BoltVSPS)
#include "features/vkframe/vkbolt.h"	// Wave 282D: the strips' pass (lane VKOBJ15) draws the channel
#include "features/vkframe/vkobjmesh.h"	// Wave 282D: directTexUpload (the channel's across profile)
#include "gl/lookdevstage.h"
#include "features/weather/weathergen.h"
#include "features/sky/atmosphere.h"
#include "features/sky/atmomath.h"
#include "features/exposure/cellhdr.h"
#include "features/water/cellunderwater.h"	// lane WATERUNDER3: no clouds over a camera under water
#include "features/vkframe/vkpresent.h"	// lane VKSHARE1: the march + history targets on the present device
#include "features/vkframe/vkairinject.h"	// Wave 150D.3B: FxNativePack
#include "features/vkframe/vkcloudshadow.h"	// RestTau: the column-profile map through the cloud shadow's pass
#include "cloudinshare.h"	// lane VKCLOUD10: the noise volumes on the present device
#include "wwswitch.h"
#include "wwsyncred.h"	// lane PERFFIX6: ^WW_SYNC_RED
#include "gl/glscene.h"
#include "gl/renderer.h"
#include "harnesswindow.h"

#include <QDebug>	// lane VKFAR2: the "vk cloudfront:" line
#include <QFile>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

// lane CLOUD2: the volume clouds (cloudvol.h). The march, resolve and composite are res/shaders/cloud_*.frag.

bool wwLookdevDeckColour( float out[3], float horizon[3] );	// Wave 282I: gl/lookdevstage.cpp (declared here: lookdevstage.h has many includers)
bool wwLookdevGlowRows( float sun[3], float amb[3], float tint[3], float & glow );	// gl/lookdevstage.cpp: Fusion's glowing deck inputs

namespace
{

using WwAtmoMath::kUnitKm;
namespace V = WwCloudVolMath;

constexpr const char * kKey = "Settings/Render/Scene/Volume Clouds";
constexpr const char * kVarKey = "Settings/Render/Scene/Cloud Variety";	// lane CLOUD5
constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP

struct Preset
{
	int div;	// history = viewport / div per axis
	int steps, taps;
	float lightKm, maxKm;
};

// Med 1/4 res 48 steps 3 taps; High 64 / 6; Ultra 1/2 res 96 / 6 (BRIEF_CLOUD2)
const Preset & preset( int tier )
{
	static const Preset p[5] = { { 4, 48, 3, 1.0f, 60.0f }, { 4, 48, 3, 1.0f, 60.0f }, { 4, 48, 3, 1.0f, 60.0f },
		{ 4, 64, 6, 1.2f, 80.0f }, { 2, 96, 6, 1.2f, 100.0f } };
	return p[std::clamp( tier, 0, 4 )];
}

const char * tierName( int t )
{
	static const char * n[5] = { "off", "low", "medium", "high", "ultra" };
	return n[std::clamp( t, 0, 4 )];
}

struct CvState
{
	bool init = false;
	quint64 liveGen = 0;
	int tier = 0;
	bool pinned = false;
	QString last;
	// Low: the colour the 2D layers take this frame (valid while lowFrame == the sky's frame)
	float low[3] = { 1, 1, 1 };
	bool lowOk = false;
	unsigned long long lowFrame = ~0ull;
	// the sky irradiance memo (atmomath skyIrradiance costs ~1 ms)
	int irrKey[4] = { -999, 0, 0, 0 };
	float irr[3] = { 0, 0, 0 };
	double drawnSecs = 0.0;	// lane CLOUD2C: the clock of the last draw (the bind hands readers its wind)
	int variety = 0;	// lane CLOUD5: the Cloud Variety row
	bool varietyPinned = false;
	int accum = 0;	// lane CLOUDBAND1: Cloud Accumulation (WW_CLOUDVOL_ACCUM)
	int ambDark = 0;	// lane CLOUDBAND1 (b): the sky's ambient through the cloud above (WW_CLOUDVOL_AMBDARK)
	int profileSet = 1;	// lane CLOUD6d: one cloud profile set per weather (WW_CLOUDVOL_PROFILESET)
	int moveClamp = 1;	// lane CLOUD6g: Move Clamp (WW_CLOUDVOL_MOVECLAMP)
	int changeClamp = 1;	// lane CLOUD6g: Change Clamp (WW_CLOUDVOL_CHANGECLAMP)
	int typeRule = 1;	// lane CLOUDTYPE2: the cloud type's storm signal = the thunder sounds (WW_CLOUDVOL_TYPERULE)
	int histAge = 1;	// lane CLOUD6h: History Age (WW_CLOUDVOL_HISTAGE)
	int litClamp = 1;	// lane CLOUD6h: Lit Clamp (WW_CLOUDVOL_LITCLAMP)
	int topColumn = 1;	// lane CLOUDLIGHT1: the top light's slab without reads (WW_CLOUDVOL_TOPCOLUMN)
	int moreSteps = 1;	// lane CLOUDSTEPS1: Medium 60 / High 80 steps (WW_CLOUDVOL_MORESTEPS)
};

CvState & cs()
{
	static CvState s;
	if ( !s.init || wwSwitchMovedFor( s.liveGen, { "WW_CLOUDVOL" } ) ) {
		s.init = true;
		s.liveGen = wwSwitchGen();
		s.pinned = false;
		const QString e = wwEnvStr( "WW_CLOUDVOL" ).trimmed().toLower();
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
			// Wave 257: Default volumetric clouds to Medium (2) when unset so Fallout 4 weather clouds render out of the box.
			s.tier = std::clamp( QSettings().value( QLatin1StringView( kKey ), 2 ).toInt(), 0, 4 );
		}
		// lane CLOUD5: Cloud Variety, its own pin; a harness run measures what it pins (Off)
		s.varietyPinned = false;
		const QString v = wwEnvStr( "WW_CLOUDVOL_VARIETY" ).trimmed().toLower();
		if ( !v.isEmpty() ) {
			s.variety = ( v == QLatin1StringView( "1" ) || v == QLatin1StringView( "on" ) ) ? 1 : 0;
			s.varietyPinned = true;
		} else if ( wwHarnessRun() ) {
			s.variety = 0;
			s.varietyPinned = true;
		} else {
			s.variety = QSettings().value( QLatin1StringView( kVarKey ), 0 ).toInt() != 0 ? 1 : 0;
		}
		/* lane CLOUDBAND1 (bungo 10-30 "the clouds have banding"): Cloud Accumulation; a set is live (this block re-reads
		 * on any WW_CLOUDVOL* move). On: blue noise step offsets and the fresh march accumulated into the clamped history
		 * (cloud_march_a / cloud_fly_a / cloud_resolve_a); Off draws the old programs unchanged.
		 * lane CLOUDBAND2: the DEFAULT (harness runs too); WW_CLOUDVOL_ACCUM=0 / off is the old path, kept as the red. */
		const QByteArray a = wwEnvStr( "WW_CLOUDVOL_ACCUM" ).trimmed().toLower().toLatin1();
		s.accum = V::defaultOnSwitch( a.constData() ) ? 1 : 0;
		/* lane CLOUDBAND1 (b), RDR2's darker sky light inside thick cloud: the march's ambient through the column above
		 * (cloud_march_step.glsl cvAmbDark; gate tests/features/clouds/cloudamb_check.py), live. Off: the height ramp.
		 * lane CLOUDBAND2: the DEFAULT; WW_CLOUDVOL_AMBDARK=0 / off is the old ramp, kept as the red (as is RED=flatamb). */
		const QByteArray ad = wwEnvStr( "WW_CLOUDVOL_AMBDARK" ).trimmed().toLower().toLatin1();
		s.ambDark = V::defaultOnSwitch( ad.constData() ) ? 1 : 0;
		/* lane CLOUD6d (RDR2: one height-LUT slice per weather, Bauer 2019 slide 16): the weather's cloud type everywhere
		 * in its sky (cloudmath.h lowTypeOf oneSet), the DEFAULT, live; WW_CLOUDVOL_PROFILESET=0 / off = CLOUD5's swing */
		const QByteArray ps = wwEnvStr( "WW_CLOUDVOL_PROFILESET" ).trimmed().toLower().toLatin1();
		s.profileSet = V::defaultOnSwitch( ps.constData() ) ? 1 : 0;
		/* lane CLOUD6g (CLOUDBAND1 leftover), both the DEFAULT, live, gated by tests/features/clouds/cloudstale_check.py:
		 * Move Clamp: a reprojected (not marched) pixel the camera moved takes its history clamped to this frame's 3x3
		 * march box (cloud_resolve.frag cvMoveBox; Off and Accumulation alike); =0 / RED=staleread = the old read.
		 * Change Clamp: a fresh pixel whose 9 march texels disagree with the history there restarts its accumulation
		 * (cvAccReset); =0 / RED=looseclamp = CLOUDBAND1's clamp alone. */
		const QByteArray mc = wwEnvStr( "WW_CLOUDVOL_MOVECLAMP" ).trimmed().toLower().toLatin1();
		s.moveClamp = V::defaultOnSwitch( mc.constData() ) ? 1 : 0;
		const QByteArray cc = wwEnvStr( "WW_CLOUDVOL_CHANGECLAMP" ).trimmed().toLower().toLatin1();
		s.changeClamp = V::defaultOnSwitch( cc.constData() ) ? 1 : 0;
		/* lane CLOUDTYPE2: the Low band's type reads the weather's thunder sounds (cloudmath.h lowTypeOf), the DEFAULT,
		 * live; WW_CLOUDVOL_TYPERULE=0 / off = CLOUD5's DATA thunder byte (never 0 in vanilla: every rain a storm) */
		const QByteArray trule = wwEnvStr( "WW_CLOUDVOL_TYPERULE" ).trimmed().toLower().toLatin1();
		s.typeRule = V::defaultOnSwitch( trule.constData() ) ? 1 : 0;
		/* lane CLOUD6h (CLOUD6g leftovers), both the DEFAULT, live, gated by tests/features/clouds/cloudage_check.py, acting with
		 * Accumulation + Change Clamp: History Age (the depth target's .g = frames since the trace's last march; an old
		 * trace that disagrees with this frame's march takes the march) =0 / RED=noage; Lit Clamp (Change Clamp compares
		 * the light too: a sun move) =0 / RED=litblind */
		const QByteArray ha = wwEnvStr( "WW_CLOUDVOL_HISTAGE" ).trimmed().toLower().toLatin1();
		s.histAge = V::defaultOnSwitch( ha.constData() ) ? 1 : 0;
		const QByteArray lc = wwEnvStr( "WW_CLOUDVOL_LITCLAMP" ).trimmed().toLower().toLatin1();
		s.litClamp = V::defaultOnSwitch( lc.constData() ) ? 1 : 0;
		/* lane CLOUDLIGHT1, a cheaper lit sample: CLOUD2C's top light takes the slab under the sample as uniform at its
		 * density down to the band's base (cloud_march_step.glsl cvTopOn 2: no read, 3 / 6 fewer a lit sample), the
		 * DEFAULT, live; =0 / RED=toptaps = the taps down. Gate tests/features/clouds/cloudlight_check.py. */
		const QByteArray tc = wwEnvStr( "WW_CLOUDVOL_TOPCOLUMN" ).trimmed().toLower().toLatin1();
		s.topColumn = V::defaultOnSwitch( tc.constData() ) ? 1 : 0;
		/* lane CLOUDSTEPS1: the saved reads buy steps at main's cost (cloudvolmath.h marchSteps: Medium 48 -> 60, High
		 * 64 -> 80, only while the column is on), the DEFAULT, live; =0 / RED=oldsteps = the preset's steps.
		 * Gate tests/features/clouds/cloudsteps_check.py. */
		const QByteArray ms = wwEnvStr( "WW_CLOUDVOL_MORESTEPS" ).trimmed().toLower().toLatin1();
		s.moreSteps = V::defaultOnSwitch( ms.constData() ) ? 1 : 0;
	}
	return s;
}

bool red( const char * word )
{
	const QString r = wwEnvStr( "WW_CLOUDVOL_RED" ).trimmed().toLower();
	for ( const QString & w : r.split( QChar( ',' ), Qt::SkipEmptyParts ) )
		if ( w.trimmed() == QLatin1StringView( word ) )
			return true;
	return false;
}

/* Wave 282H: a band's albedo tint the way Fusion Shaders treats a weather's colours (VolumetricCloudsCommon.hlsli
 * VcAmbientUp: "a blue-dominant one then desaturates by 70 %, a tinted weather ambient keeps its tint"). Fusion's march
 * takes no layer-colour tint at all (grey 0.99 albedo); ours keeps CLOUD1's chroma rule for a deliberately coloured
 * weather (a radstorm's green) but a blue-dominant layer colour is the 2D layer's painted sky, which the march already
 * lights with the blue sky: tinting the body with it as well turned CommonwealthOvercast's deck cyan. Blue-dominant
 * shares go to the tint's own luminance (fully at blue / max(r, g) >= 1.33, Fusion's x4). Red bluetint: as before. */
void bandTint( const float in[3], float out[3] )
{
	out[0] = in[0];
	out[1] = in[1];
	out[2] = in[2];
	if ( red( "bluetint" ) || !( in[2] > 1e-6f ) )
		return;
	const float blue = std::clamp( ( in[2] - std::max( in[0], in[1] ) ) / in[2] * 4.0f, 0.0f, 1.0f );
	const float l = 0.2126f * in[0] + 0.7152f * in[1] + 0.0722f * in[2];
	for ( int c = 0; c < 3; c++ )
		out[c] = in[c] + ( l - in[c] ) * blue;
}

struct Tgt	// a colour (RGBA16F) + depth (R32F) pair in one FBO
{
	GLuint fbo = 0, col = 0, dep = 0;
	int w = 0, h = 0;
	bool shared = false, refused = false;	// lane VKSHARE1: col / dep live on the present device (keys key, key + 1)
	std::uintptr_t key = 0;
	unsigned long long made = 0;	// rebuilds (the contents are new)
};

struct CvGpu
{
	WwCloudInShare::Vol shape, detail;	// lane VKCLOUD10: shared targets while the view is on Vulkan
	WwCloudInShare::Vol fusMap, disp, heightLut, evo, dev;	// Milestone A (bungo1): 2048^2 map, 128^2 disp, 64x16 LUT, 512^2 evo, 128^2 dev
	std::shared_ptr<char> inKeys{ new char[8], std::default_delete<char[]>() };	// [0]shape,[1]detail,[2]blue,[3]fusMap,[4]disp,[5]lut,[6]evo,[7]dev
	float lastLifePhase = -1e9f, lastDevCover = -1.0f, lastDevType = -1.0f, lastDevClosure = -1.0f;
	std::vector<std::uint8_t> evoCpu;
	double prevCloudSecs = -1.0;	// Milestone B: per-frame wind drift dt for Reconstruct
	Tgt march, hist[2];
	int cur = 0;
	bool histOk = false;
	unsigned long long frame = 0;
	float prevCam[9] = {}, prevProj[4] = {}, prevKm[3] = {};
	GLuint q[4] = { 0, 0, 0, 0 };
	bool pending[2] = { false, false };
	int qcur = 0;
	double ms = -1.0;
	int frames = 0;
	/* the calibration memo (lane CLOUD5: + the Cloud Variety tables, the Low band at its type anchors and the Mid band);
	 * lane PERFFIX3: each a slot whose table a worker builds (cloudcaljobs.h), the old one kept until it is ready */
	WwCloudCalJobs::Slot calSlot[2], varSlot;
	GLuint blue = 0;	// lane CLOUD5 round 2: the variety march's step offsets (EA's FAST blue noise sheet), 0 = IGN
	std::uintptr_t blueKey = 0;	// Wave 150D.3B: native sharedTarget key for blue noise sheet
	bool blueTried = false;
	unsigned long long accFrom = 0;	// lane CLOUDBAND1: g.frame when the history last began (accumAlpha's cycles)
	// lane CLOUD2B: the scene's depth (wwCloudVolSceneDepth, before the tone map) and what the pass over the scene needs
	bool drewNow = false;	// the volume drew in this frame's backdrop
	GLuint sceneTex = 0;	// the linear frame's farthest window depth (cellhdr.cpp owns it)
	std::uintptr_t sceneKey = 0;	// Wave 150D.3B: native sharedTarget key for scene depth
	int sceneW = 0, sceneH = 0;
	unsigned long long sceneFrame = ~0ull;	// g.frame at the grab
	float sceneZ[3] = {};	// projection [2][2], [3][2]; km per view unit
	int frontHist = 0;
	float frontProj[4] = {}, frontExposure = 1.0f;
	int frontVt = 0;
	bool redo = false;	// lane CLOUD2C: this frame's march had no depth of this frame: run it again after the scene
	float ci[24] = {};	// Wave 280B: the high ice sheet's cvCi0..cvCiTz for the backdrop pass (ci[3] = on)
	std::uintptr_t restKey = 0;	// RestTau: the column-profile map's shared target (restTauBuild)
	bool restMade = false;
	unsigned long long restBuilds = 0;
	std::string restWhy;	// the last refusal, empty = drawn
};

QHash<Renderer *, CvGpu> & gpus()
{
	static QHash<Renderer *, CvGpu> g;
	return g;
}

//! the two noise volumes, built once a process (all cores, ~0.3 s), shared by every context's upload
const std::vector<std::uint8_t> & noise( bool detail )
{
	static const std::vector<std::uint8_t> s = WwCloudNoise::shapeVolume();
	static const std::vector<std::uint8_t> d = WwCloudNoise::detailVolume();
	return detail ? d : s;
}

//! Milestone A (bungo1): generated assets built once a process on all cores
const std::vector<std::uint8_t> & fusBaseVol()
{
	static const std::vector<std::uint8_t> v = WwCloudNoise::Bungo1::baseVolume();
	return v;
}
const std::vector<std::uint8_t> & fusDetailVol()
{
	static const std::vector<std::uint8_t> v = WwCloudNoise::Bungo1::detailVolume();
	return v;
}
const std::vector<std::uint8_t> & fusCloudMap()
{
	static const std::vector<std::uint8_t> v = WwCloudNoise::Bungo1::cloudMap();
	return v;
}
const std::vector<std::uint8_t> & fusDispMap()
{
	static const std::vector<std::uint8_t> v = WwCloudNoise::Bungo1::displacementMap();
	return v;
}
const std::vector<float> & fusHeightLut()
{
	static const std::vector<float> v = WwCloudNoise::Bungo1::heightLut();
	return v;
}

/* lane VKSHARE1: while the view is on Vulkan (WW_VKVIEW=1, its size settled) the march and history targets live on the
 * present device (WwVkPresent::sharedTarget), so a Vulkan clouds-in-front pass can read and write them with no copy;
 * GL draws and reads the same names as before. Red WW_VKVIEW_CLOUD_RED=1 (or a refusal): GL's own textures. */
bool ensure( NifSkopeOpenGLContext::GLFunctions * fn, Tgt & t, int w, int h )
{
	static std::uintptr_t nextKey = 0x434C0000u;	// "CL": two keys a target
	const bool asked = WwVkPresent::shareWanted( "WW_VKVIEW_CLOUD_RED" );
	if ( !asked )
		t.refused = false;	// asked again later: one more try
	const bool want = asked && !t.refused;
	const bool live = t.shared && WwVkPresent::sharedTargetIs( t.key, t.col ) && WwVkPresent::sharedTargetIs( t.key + 1, t.dep );
	if ( t.shared && !live )
		t.col = t.dep = 0;	// a shutdown dropped them (their GL names with them)
	if ( t.fbo && t.w == w && t.h == h && t.shared == want && ( !t.shared || live ) )
		return true;
	t.made++;	// new contents: the caller's history starts again
	if ( !t.fbo )
		fn->glGenFramebuffers( 1, &t.fbo );
	const bool wasShared = t.shared;
	if ( t.shared ) {
		WwVkPresent::sharedTargetDrop( t.key );
		WwVkPresent::sharedTargetDrop( t.key + 1 );
		t.col = t.dep = 0;
		t.shared = false;
	}
	if ( want ) {
		if ( !t.key ) {
			t.key = nextKey;
			nextKey += 2;
		}
		unsigned c = 0, d = 0;
		std::string why;
		if ( WwVkPresent::sharedTarget( t.key, 0, w, h, 1, GL_RGBA16F, c, why )
			&& WwVkPresent::sharedTarget( t.key + 1, 0, w, h, 1, GL_RG32F, d, why ) ) {
			for ( GLuint * tex : { &t.col, &t.dep } )
				if ( *tex )
					fn->glDeleteTextures( 1, tex );
			t.col = c;
			t.dep = d;
			t.shared = true;
		} else {
			WwVkPresent::sharedTargetDrop( t.key );
			t.refused = true;
			std::fprintf( stderr, "cloudvol: %dx%d targets stay GL's own (shared target refused: %s)\n", w, h, why.c_str() );
		}
	}
	if ( t.shared != wasShared || ( t.shared && ( t.w != w || t.h != h ) ) )
		std::fprintf( stderr, "cloudvol: %dx%d march / history target %s\n", w, h,
			t.shared ? "on the present device (shared with GL)" : "back on GL's own textures" );
	auto make = [&]( GLuint & tex, GLenum fmt, GLenum chans ) {
		if ( t.shared ) {	// the shared name: only the sampling state is GL's
			fn->glBindTexture( GL_TEXTURE_2D, tex );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
			fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
			return;
		}
		if ( tex )
			fn->glDeleteTextures( 1, &tex );
		fn->glGenTextures( 1, &tex );
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( fmt ), w, h, 0, chans, GL_FLOAT, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	};
	make( t.col, GL_RGBA16F, GL_RGBA );
	make( t.dep, GL_RG32F, GL_RG );	// lane CLOUD6h: .r = the depth (km, every reader), .g = the trace's age (History Age)
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, t.fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.col, 0 );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, t.dep, 0 );
	const GLenum two[2] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
	fn->glDrawBuffers( 2, two );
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

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, CvGpu & g, int slot, bool wait )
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
	g.ms = b > a ? double( b - a ) * 1e-6 : 0.0;
	g.pending[slot] = false;
	if ( ++g.frames % 120 == 1 )
		fprintf( stderr, "cloudvol: gpu %.4f ms\n", g.ms );
}

//! the map's bands in km (z above world z = 0), shared by the march and wwCloudVolBindDensity
struct Bands
{
	float baseKm[3], topKm[3], density[3], coverage[3], sheet;
	float rect[4];
	bool mapBound;
	float tint[3][3];	// lane CLOUD2B: CLOUD1's band tints (the march only; not in cloud_common's struct)
	bool variety;	// lane CLOUD5: the *_v twins and their uniforms (cvVarA, cvVarB, cvCalT)
	V::Variety var;
	float typeMax;	// the tallest type the sky holds (the light taps' reach, the ambient span)
};

Bands bandsOf( const WwCloudMap & m )
{
	Bands b{};
	/* lane CLOUD5: Cloud Variety from the map (the type per weather; the map raised the Low top already). Red nocurl:
	 * the detail read not displaced */
	b.variety = wwCloudVolVarietyOn() && m.variety;
	if ( b.variety ) {
		b.var.type = std::clamp( m.band[0].type, 0.0f, 1.0f );
		b.var.spread = std::max( m.band[0].typeSpread, 0.0f );
		b.var.depthKm = std::max( m.band[0].depthZ * kUnitKm, 0.05f );
		b.var.curlKm = red( "nocurl" ) ? 0.0f : V::kVarCurlKm;
		b.typeMax = std::min( 1.0f, b.var.type + b.var.spread );
		if ( m.recx14.anvil >= 0.0f )	// lane CLOUDRECX1: clouds.layers.<n>.anvil over the Low band (SPEC.md 1.4)
			b.var.anvil = m.recx14.anvil;
	}
	for ( int i = 0; i < 3; i++ ) {
		b.baseKm[i] = m.band[i].baseZ * kUnitKm;
		b.topKm[i] = std::max( m.band[i].topZ * kUnitKm, b.baseKm[i] + 1e-3f );
		b.density[i] = m.band[i].layers > 0 ? m.band[i].density : 0.0f;
		b.coverage[i] = m.band[i].coverage;
		bandTint( m.band[i].tint, b.tint[i] );
		for ( int c = 0; c < 3; c++ )
			b.tint[i][c] = red( "notint" ) ? 1.0f : b.tint[i][c];
	}
	b.sheet = m.band[0].sheet;
	const float he = std::max( m.halfExtent * kUnitKm, 1e-3f );
	b.rect[0] = m.centerX * kUnitKm - he;
	b.rect[1] = m.centerY * kUnitKm - he;
	b.rect[2] = 1.0f / ( 2.0f * he );
	b.mapBound = ( m.tex != 0 || wwCloudMapNativeKey() != 0 ) && !m.stub;
	b.rect[3] = b.mapBound ? 1.0f : 0.0f;
	return b;
}

/* lane PERFFIX3: the tables' jobs, one store a process (a table is a function of its inputs alone); red
 * WW_CLOUDVOL_RED=gltables builds them on the GL thread as before */
WwCloudCalJobs::Jobs & calJobs()
{
	static WwCloudCalJobs::Jobs j;
	return j;
}

WwCloudCalJobs::Mode calMode()
{
	return red( "gltables" ) ? WwCloudCalJobs::Mode::Sync : WwCloudCalJobs::Mode::Async;
}

//! the coverage tables of the Low and Mid bands for these heights, memoised (~10 ms a band on a change; PERFFIX3: a worker's)
void calibrated( CvGpu & g, const Bands & b, float out[2 * V::kCalN] )
{
	namespace J = WwCloudCalJobs;
	const bool noCal = red( "nocal" );
	for ( int band = 0; band < 2; band++ ) {
		const float base = b.baseKm[band], top = b.topKm[band], dens = b.density[band], sheet = band == 0 ? b.sheet : 0.0f;
		const J::Bits qkey = { std::uint32_t( std::lround( base * 50.0f ) ), std::uint32_t( std::lround( top * 50.0f ) ),
			std::uint32_t( std::lround( dens * 100.0f ) ), std::uint32_t( std::lround( sheet * 32.0f ) ), std::uint32_t( noCal ) };
		J::Bits exact;
		J::put( exact, band );
		J::put( exact, base );
		J::put( exact, top );
		J::put( exact, dens );
		J::put( exact, sheet );
		J::put( exact, int( noCal ) );
		g.calSlot[band].update( calJobs(), qkey, exact, [band, base, top, dens, sheet, noCal]() {
			J::Table t( V::kCalN );
			V::calibrate( noise( false ).data(), WwCloudNoise::kShapeN, noise( true ).data(), WwCloudNoise::kDetailN, band,
				base, top, dens, sheet, noCal, t.data() );
			return t;
		}, calMode() );
		const J::Table & t = g.calSlot[band].table();
		std::copy( t.begin(), t.end(), out + band * V::kCalN );
	}
}

/* lane CLOUD5: the Cloud Variety tables: the Low band at the kVarCal type anchors (calT, cvCalT) and the Mid band (cvCal's
 * second half), the variety density's own column opacity (cloudvolmath.h varCalibrate). 14 tables on a change of the
 * band's heights, density or the reds (the weather's type and swing are not inputs: they pick a blend) */
void calibratedVariety( CvGpu & g, const Bands & b, float calT[V::kVarCal * V::kCalN], float cal[2 * V::kCalN] )
{
	namespace J = WwCloudCalJobs;
	const bool noCal = red( "nocal" );
	const J::Bits qkey = { std::uint32_t( std::lround( b.baseKm[0] * 50.0f ) ), std::uint32_t( std::lround( b.var.depthKm * 50.0f ) ),
		std::uint32_t( std::lround( b.density[0] * 100.0f ) ), std::uint32_t( std::lround( b.baseKm[1] * 50.0f ) ),
		std::uint32_t( std::lround( b.topKm[1] * 50.0f ) ), std::uint32_t( std::lround( b.density[1] * 100.0f ) ),
		std::uint32_t( std::lround( b.var.curlKm * 1000.0f ) ), std::uint32_t( std::lround( b.var.erode * 1000.0f ) ),
		std::uint32_t( std::lround( b.var.anvil * 100.0f ) ), std::uint32_t( std::lround( b.var.towerKm * 50.0f ) ), 1,
		std::uint32_t( noCal ) };
	// the inputs varCalibrate reads (cloudvolmath.h): the variety's depth, tower, erosion, curl, anvil and both bands
	const V::Variety var = b.var;
	const float lo[3] = { b.baseKm[0], b.topKm[0], b.density[0] }, mid[3] = { b.baseKm[1], b.topKm[1], b.density[1] };
	J::Bits exact;
	for ( float v : { var.depthKm, var.towerKm, var.erode, var.curlKm, var.anvil, lo[0], lo[1], lo[2], mid[0], mid[1], mid[2] } )
		J::put( exact, v );
	J::put( exact, int( noCal ) );
	const J::Got got = g.varSlot.update( calJobs(), qkey, exact, [var, lo0 = lo[0], lo1 = lo[1], lo2 = lo[2], mid0 = mid[0],
		mid1 = mid[1], mid2 = mid[2], noCal]() {
		// 14 tables, each on its own thread (each the same function of the same inputs as before, in its own slice)
		const V::VarVolumes vol{ noise( false ).data(), WwCloudNoise::kShapeN, noise( true ).data(), WwCloudNoise::kDetailN };
		J::Table t( ( V::kVarCal + 1 ) * V::kCalN );
		std::vector<std::thread> th;
		for ( int k = 0; k <= V::kVarCal; k++ )
			th.emplace_back( [&, k]() {
				if ( k < V::kVarCal )
					V::varCalibrate( vol, var, 0, V::varCalT( k ), lo0, lo1, lo2, noCal, t.data() + k * V::kCalN );
				else
					V::varCalibrate( vol, var, 1, 0.0f, mid0, mid1, mid2, noCal, t.data() + k * V::kCalN );
			} );
		for ( std::thread & x : th )
			x.join();
		return t;
	}, calMode() );
	if ( got == J::Got::Fresh )	// the CPU cost a weather change or a camera's climb pays, and where: the hold's notes carry it
		fprintf( stderr, "cloudvol: variety tables %.1f ms %s (GL thread waited %.1f ms, the old tables stood in %d frames) (low depth %.2f km, mid %.2f..%.2f km)\n",
			g.varSlot.lastMs(), calMode() == J::Mode::Sync ? "on the GL thread (red gltables)" : "on workers",
			calMode() == J::Mode::Sync ? g.varSlot.lastMs() : g.varSlot.waitedMs(), g.varSlot.keptFrames(),
			double( var.depthKm ), double( mid[0] ), double( mid[1] ) );
	const J::Table & t = g.varSlot.table();
	std::copy( t.begin(), t.begin() + V::kVarCal * V::kCalN, calT );
	std::copy( t.begin() + V::kVarCal * V::kCalN, t.end(), cal + V::kCalN );
}

/* lane CLOUD5: the light taps' reach under Cloud Variety: the weather's tallest type sets it (Bauer 2019, RDR2: the
 * sun sample's distance is a weather parameter), so a 7 km tower's base sees the column above it (its dark, flat base
 * comes from that depth and the multiple-scattering floor, cvTdif, nothing painted). Red shortlight: the preset's */
float varLightKm( const Bands & b, const Preset & pr )
{
	if ( red( "shortlight" ) )
		return pr.lightKm;
	return V::varLightKm( b.typeMax, b.var.depthKm, b.var.towerKm, pr.lightKm );
}

//! the ambient's height ramp span (cloud_march.frag lo .. hi) with the Low band at its own depth, not the towers' top
float varAmbKm( const Bands & b )
{
	const float top0 = b.baseKm[0] + b.var.depthKm;
	float lo = std::min( b.baseKm[0], b.baseKm[1] ), hi = std::max( top0, b.topKm[1] );
	if ( b.density[0] <= 0.0f )
		lo = b.baseKm[1];
	if ( b.density[1] <= 0.0f )
		hi = top0;
	return std::max( hi - lo, 1e-3f );
}

//! cloud_common.glsl's uniforms and samplers on the current program
void densityUniforms( Renderer * r, NifSkopeOpenGLContext::Program * p, CvGpu & g, const Bands & b, const WwCloudMap & m,
	float windKm, int unit, float evolveKm = 0.0f )
{
	auto fn = r->fn;
	p->uni3f( "cvBands.baseKm", b.baseKm[0], b.baseKm[1], b.baseKm[2] );
	p->uni3f( "cvBands.topKm", b.topKm[0], b.topKm[1], b.topKm[2] );
	p->uni3f( "cvBands.density", b.density[0], b.density[1], b.density[2] );
	p->uni3f( "cvBands.coverage", b.coverage[0], b.coverage[1], b.coverage[2] );
	p->uni1f( "cvBands.sheet", b.sheet );
	p->uni4f( "cvBands.mapRect", FloatVector4( b.rect[0], b.rect[1], b.rect[2], b.rect[3] ) );
	p->uni3f( "cvBands.windKm", windKm, 0.0f, evolveKm );	// lane CLOUDRECX1: z = clouds.evolution (0 = still, today)
	float cal[2 * V::kCalN];
	calibrated( g, b, cal );
	if ( b.variety ) {	// lane CLOUD5: the twins' uniforms (an old program has no cvVarA: never set there)
		float calT[V::kVarCal * V::kCalN];
		calibratedVariety( g, b, calT, cal );
		p->uni1fv( "cvCalT", calT, V::kVarCal * V::kCalN );
		p->uni4f( "cvVarA", FloatVector4( b.var.type, b.var.spread, b.var.swing, b.var.depthKm ) );
		p->uni4f( "cvVarB", FloatVector4( b.var.towerKm, b.var.erode, b.var.curlKm, b.var.anvil ) );
	}
	p->uni1fv( "cvCal", cal, 2 * V::kCalN );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit ) );
	fn->glBindTexture( GL_TEXTURE_3D, g.shape.tex );
	p->uni1i( "cvShape", unit );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit + 1 ) );
	fn->glBindTexture( GL_TEXTURE_3D, g.detail.tex );
	p->uni1i( "cvDetail", unit + 1 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + unit + 2 ) );
	fn->glBindTexture( GL_TEXTURE_2D, b.mapBound ? m.tex : 0 );
	p->uni1i( "cvMap", unit + 2 );
}

bool ensureNoise( Renderer * r, CvGpu & g )
{
	// lane VKCLOUD10: shared targets while the view is on Vulkan (the march and the fly bake read them in place); red
	// WW_VKVIEW_CLOUDIN_RED=1 (or the view on GL): GL's own textures, the old upload
	const bool want = WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDIN_RED" );
	const std::uintptr_t k = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
	const bool s = WwCloudInShare::ensureVol( r->fn, g.shape, k, noise( false ).data(), WwCloudNoise::kShapeN, want, "cvShape" );
	const bool d = WwCloudInShare::ensureVol( r->fn, g.detail, k + 1, noise( true ).data(), WwCloudNoise::kDetailN, want, "cvDetail" );
	return s && d;
}

/* lane CLOUD5 round 2: EA's FAST spatiotemporal blue noise (res/ssgi, BSD-3; cellssgi.cpp loads the same sheet), 64 slices
 * of 128 x 128 RG8 stacked in y. Missing: the variety march keeps IGN (cvBlueSlice -1) and says so once. */
void ensureBlue( Renderer * r, CvGpu & g )
{
	if ( g.blueTried )
		return;
	g.blueTried = true;
	QFile file( QStringLiteral( ":/ssgi/fast_2uges.rg8" ) );
	const QByteArray b = file.open( QIODevice::ReadOnly ) ? file.readAll() : QByteArray();
	if ( b.size() != 128 * 8192 * 2 ) {
		std::fprintf( stderr, "cloudvol: blue noise sheet missing, the variety march keeps IGN\n" );
		return;
	}
	auto fn = r->fn;
	fn->glGenTextures( 1, &g.blue );
	fn->glBindTexture( GL_TEXTURE_2D, g.blue );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 1 );
	fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RG8, 128, 8192, 0, GL_RG, GL_UNSIGNED_BYTE, b.constData() );
	fn->glPixelStorei( GL_UNPACK_ALIGNMENT, 4 );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0 );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
}

//! the camera this frame: world columns (right, up, back), the projection's terms, the eye in km
struct Cam
{
	float m[9];	// column-major mat3: d_world = M x d_view
	float proj[4];
	float km[3];
};

Cam cameraOf( Scene * scene )
{
	Cam c{};
	if ( WwVkPresent::viewIsNative() || !scene->renderer ) {
		const Transform & vt = scene->view;
		for ( int col = 0; col < 3; col++ )
			for ( int row = 0; row < 3; row++ )
				c.m[col * 3 + row] = vt.rotation( col, row );
		const FloatVector4 * pm = scene->activeProjection();
		if ( pm ) {
			c.proj[0] = pm[0][0];
			c.proj[1] = pm[1][1];
			c.proj[2] = pm[2][0];
			c.proj[3] = pm[2][1];
		}
	} else {
		const auto & vm = scene->renderer->globalUniforms->viewMatrix;	// vm[column][row], world to view
		for ( int col = 0; col < 3; col++ )
			for ( int row = 0; row < 3; row++ )
				c.m[col * 3 + row] = vm[row][col];	// the transpose: view to world
		const auto & pm = scene->renderer->globalUniforms->projectionMatrix;	// pm[column][row]
		c.proj[0] = pm[0][0];
		c.proj[1] = pm[1][1];
		c.proj[2] = pm[2][0];
		c.proj[3] = pm[2][1];
	}
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float eye[3] = { 0, 0, 0 };
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			eye[i] -= vt.rotation( j, i ) * vt.translation[j] / sc;
	for ( int i = 0; i < 3; i++ )
		c.km[i] = eye[i] * kUnitKm;
	// Wave 278C: Clamp eye altitude >= 2 m above sea level (matching atmosphere.cpp:2177) so orbiting
	// below Z=0 never causes cvSphereGnd(o.z < 0) to miss the planet and march through the Earth's core.
	if ( c.km[2] < 0.002f )
		c.km[2] = 0.002f;
	// Wave 277: Rotate cloud dome around world +Z by envRotDeg (equivalent to rotating view rays & eye by -envRotDeg)
	const float envDeg = wwLookdevEnvRotation();
	if ( std::fabs( envDeg ) > 1e-4f ) {
		const float rad = -envDeg * ( 3.14159265358979323846f / 180.0f );
		const float cs = std::cos( rad ), sn = std::sin( rad );
		for ( int col = 0; col < 3; col++ ) {
			const float rx = c.m[col * 3 + 0], ry = c.m[col * 3 + 1];
			c.m[col * 3 + 0] = rx * cs - ry * sn;
			c.m[col * 3 + 1] = rx * sn + ry * cs;
		}
		const float ex = c.km[0], ey = c.km[1];
		c.km[0] = ex * cs - ey * sn;
		c.km[1] = ex * sn + ey * cs;
	}
	return c;
}

void setMat3( Renderer * r, NifSkopeOpenGLContext::Program * p, const char * name, const float m[9] )
{
	const int l = p->uniLocation( name );
	if ( l >= 0 )
		r->fn->glUniformMatrix3fv( l, 1, GL_FALSE, m );
}

//! the sky's mean radiance over the upper hemisphere per unit key light (E / pi), memoised by the key's elevation
void skyAmbient( CvState & s, float mus, const float haze[3], float out[3] )
{
	const int key[4] = { int( std::lround( mus * 256.0f ) ), int( std::lround( haze[0] * 1e4f ) ),
		int( std::lround( haze[1] * 1e3f ) ), int( std::lround( haze[2] * 1e3f ) ) };
	if ( std::memcmp( key, s.irrKey, sizeof( key ) ) ) {
		std::memcpy( s.irrKey, key, sizeof( key ) );
		WwAtmoMath::skyIrradiance( std::clamp( mus, -0.3f, 1.0f ), haze, s.irr );
	}
	for ( int c = 0; c < 3; c++ )
		out[c] = s.irr[c] / WwAtmoMath::kPi;
}

//! the key light: the sun while it is above -0.1 (twilight), else the moon when it is up
bool keyLight( const WwAtmoFrame & f, float w[3], float & k )
{
	if ( f.sunW[2] > -0.1f || f.moonK <= 0.0f ) {
		std::copy( f.sunW, f.sunW + 3, w );
		k = f.sunK;
	} else {
		std::copy( f.moonW, f.moonW + 3, w );
		k = f.moonKey;	// MODULES1 round 10: the moon's direct light, without the night sky's factor
	}
	return k > 0.0f;
}

//! lane CLOUD2C: one frame's march + resolve inputs, kept so the pair can run again once this frame's scene depth exists
struct CvRedo
{
	bool ok = false;
	Bands b{};
	Cam cam{};
	float keyW[3] = {}, keyK = 0.0f, amb[3] = {};
	float deckAp[4] = { 0.0f, 1.0f, 1.0f, 0.0f };	// SKYLIGHT1 round 2: cloud_march.frag cvDeckAp
	float deckHz[4] = { 1.0f, 1.0f, 1.0f, 0.0f };	// Wave 282H: cvDeckHz (horizon chroma, closing share)
	float deckL = 0.0f;	// Wave 282H: cvDeckL.x (the light under the deck, luminance)
	float deckHaze = 0.0f;	// Wave 282I: cvDeckL.y (VcApplyAir's closing haze share)
	float fus[4] = { 0.0f, 0.0f, 0.0f, 0.0f };	// Wave 282I: cvFus (on, buried, closing, deck mean tau)
	float fusDn[4] = { 0.0f, 0.0f, 0.0f, 0.0f };	// Wave 282I: cvFusDn (L_dn, deck share)
	float fusDeck[4] = { 0.0f, 0.0f, 0.0f, 1.0f };	// Wave 282I: cvFusDeck (deckC; w < 0 = red noan; |w| 2 = Wave 317 sun steps)
	float deckAbs[3] = { 0.0f, 0.0f, 0.0f }, hzAbs[3] = { 0.0f, 0.0f, 0.0f };	// Wave 282I: Fusion's DeckColour, Horizon (log)
	float hazeAbs = 0.0f;	// Wave 282I: cvDeckL.z (Fusion's absolute horizon luminance for the closing haze; 0 = ap's)
	float glow[4] = { 1.0f, 1.0f, 1.0f, 0.0f };	// cvGlow: rgb the engine sun's chroma (luminance 1), w Fusion's keepEngineTint; 0 = off
	float glowW = 0.0f, glowGain = 1.0f;	// the weather's glow and the ambient's luminance gain (log)
	// Milestone A (bungo1): 3-layer weather parameters packed for LooseUniforms
	struct Bungo1Pack
	{
		float layer[3][4] = {};	// base, top, cover, density (m, m, 0..1, rel)
		float layerType[4] = {};	// midStreak, mainType, midForm, closure
		float layerOn[4] = {};	// on1, on2, on3, nimbostratus
		float wind01[4] = {}, wind2[4] = {};
		float windDir01[4] = {}, windDir2[4] = {};
		float drift2[4] = {};
		float main0[4] = {}, main1[4] = {};
		float low0[4] = {};
		float mid0[4] = {}, mid1[4] = {}, mid2[4] = {};
		float shape0[4] = {};	// x=1 bungo1 on (0=red oldshape), y=0.05/m extinction, z=flags, w=0
	} bungo1;
	int tier = 0, hw = 1, hh = 1, mw = 1, mh = 1, stride = 1, cur = 0, prev = 1;
	float phase[2] = {}, frameNo = 0.0f;
	int blueSlice = 0;	// lane CLOUD5 round 2: the blue noise slice of this 16-frame refresh cycle
	bool accum = false;	// lane CLOUDBAND1: the *_a twins (Cloud Accumulation)
	float accAlpha = 1.0f;	// the fresh march's weight (cloudvolmath.h accumAlpha; 1 = none)
	bool ambDark = false;	// lane CLOUDBAND1 (b): cvAmbDark
	bool moveClamp = false;	// lane CLOUD6g: cvMoveClamp
	bool changeClamp = false;	// lane CLOUD6g: cvAccReset = kChangeReset
	bool histAge = false;	// lane CLOUD6h: cvHistAge = kHistAgeOld
	bool litClamp = false;	// lane CLOUD6h: cvLitReset = kLitReset
	bool topColumn = false;	// lane CLOUDLIGHT1: cvTopOn 2
	bool moreSteps = false;	// lane CLOUDSTEPS1: cloudvolmath.h marchSteps
	bool ultraSteps = false;	// lane CLOUDSTEPS2: Ultra 128 (RED=ultra96 = 96)
	double secs = 0.0;
	bool histOn = false;
	float prevCam[9] = {}, prevProj[4] = {}, prevKm[3] = {};
	// Milestone B: half-res sparse trace + Reconstruct state
	bool recOn = false, still = false;
	float recDriftKm[3][2] = {};
	unsigned long long traceFrame = 0;
};

QHash<Renderer *, CvRedo> & redos()
{
	static QHash<Renderer *, CvRedo> d;
	return d;
}

/* lane VKAIR1 (row L6): while capture is set, marchPass and resolvePass set their programs up as for GL's draw and hand
 * the bound textures and uniforms to t instead of drawing (cvOnVulkan runs both on the present device, one crossing) */
struct CvVk
{
	bool capture = false, ok = true;
	std::string why;
	WwVkPresent::CloudRun t;
};

CvVk & cvVk()
{
	static CvVk v;
	return v;
}

//! lane VKCLOUD2: the fly march's samplers as cloud_fly_ps / cloud_fly_a_ps's t0.. (reflected; t7 cvBlue only in _a)
void cvVkCatchFly( NifSkopeOpenGLContext::GLFunctions * fn, GLuint prog, bool accum )
{
	CvVk & v = cvVk();
	static const char * const kName[WwVkPresent::kFlyTex] = {
		"cvShape", "cvDetail", "cvMap", "cvTrans", "cvSunView", "cvMoonView", "cvScene", "cvBlue", "cfSdf" };
	static const int kType[WwVkPresent::kFlyTex] = { 1, 1, 0, 0, 0, 0, 0, 0, 1 };
	static char twin[2][WwVkPresent::kFlyTex];
	const int a = accum ? 1 : 0;
	v.t.fly = true;
	for ( int k = 0; k < WwVkPresent::kFlyTex && v.ok; k++ ) {
		WwVkPresent::FxTex & x = v.t.tex[k];
		x = WwVkPresent::FxTex();
		if ( k == 7 && !accum )
			continue;	// the plain fly has no cvBlue: the slot reads the zero 2D texture
		v.ok = WwVkPresent::fxTexOf( fn, prog, kName[k], kType[k], x, v.why );
		x.twin = reinterpret_cast<std::uintptr_t>( &twin[a][k] );
		x.still = k <= 1 || k == 7;	// the noise volumes and the blue noise sheet: made once; the box's field moves
	}
	if ( accum )
		WwVkPresent::fxPack( fn, prog, WwVkPresent::kT_fly_a, int( std::size( WwVkPresent::kT_fly_a ) ), v.t.march );
	else
		WwVkPresent::fxPack( fn, prog, WwVkPresent::kT_fly, int( std::size( WwVkPresent::kT_fly ) ), v.t.march );
}

//! the march program's samplers as its HLSL t0.. (cloud_march_ps / cloud_march_a_ps: + cvBlue at t3)
void cvVkCatchMarch( NifSkopeOpenGLContext::GLFunctions * fn, GLuint prog, bool accum )
{
	CvVk & v = cvVk();
	static const char * const kName[2][8] = {
		{ "cvMap", "cvShape", "cvDetail", "cvSunView", "cvMoonView", "cvScene", "cvTrans", nullptr },
		{ "cvMap", "cvShape", "cvDetail", "cvBlue", "cvSunView", "cvMoonView", "cvScene", "cvTrans" } };
	static const int kType[2][8] = { { 0, 1, 1, 0, 0, 0, 0, 0 }, { 0, 1, 1, 0, 0, 0, 0, 0 } };
	static char twin[2][8];
	const int a = accum ? 1 : 0;
	for ( int k = 0; k < 8 && kName[a][k] && v.ok; k++ ) {
		WwVkPresent::FxTex & x = v.t.tex[k];
		v.ok = WwVkPresent::fxTexOf( fn, prog, kName[a][k], kType[a][k], x, v.why );
		x.twin = reinterpret_cast<std::uintptr_t>( &twin[a][k] );
		x.still = k == 1 || k == 2 || ( accum && k == 3 );	// the noise volumes and the blue noise sheet: made once
	}
	if ( accum )
		WwVkPresent::fxPack( fn, prog, WwVkPresent::kT_march_a, int( std::size( WwVkPresent::kT_march_a ) ), v.t.march );
	else
		WwVkPresent::fxPack( fn, prog, WwVkPresent::kT_march, int( std::size( WwVkPresent::kT_march ) ), v.t.march );
}

//! the march: one fragment a history pixel of this frame's phase, ended at the scene when sceneTex is set (g.sceneZ)
bool marchPass(Renderer * r, CvGpu & g, const CvRedo & d, const WwAtmoFrame & f, const WwCloudMap & m, GLuint sceneTex )
{
	auto fn = r->fn;
	const bool fly = wwCloudFlyActive( r );	// lane CLOUD4: the march with the fly-through box
	const bool var = d.b.variety;	// lane CLOUD5: the Cloud Variety twins
	// lane CLOUDBAND1: Cloud Accumulation's twins take blue noise offsets (the variety twins have them already)
	const bool acc = d.accum && !var, blue = var || d.accum;
	NifSkopeOpenGLContext::Program * p = r->useProgram( var ? ( fly ? "cloud_fly_v.prog" : "cloud_march_v.prog" )
														   : acc ? ( fly ? "cloud_fly_a.prog" : "cloud_march_a.prog" )
														   : ( fly ? "cloud_fly.prog" : "cloud_march.prog" ) );
	if ( !p )
		return false;
	const Preset & pr = preset( d.tier );
	const bool noOct = red( "nooctaves" ), noMs = noOct || red( "noms" );
	// lane CLOUDRECX1: clouds.dropletRadius sets the phase's diameter (unset: today's 20 um)
	const V::Droplet drop = V::dropletParams( m.recx14.dropletUm > 0.0f ? m.recx14.dropletUm : V::kDropletUm );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.march.fbo );
	fn->glViewport( 0, 0, d.mw, d.mh );
	densityUniforms( r, p, g, d.b, m, V::windKm( d.secs ), 0, WwCloudRecx14::evolveKm( d.secs, m.recx14.evolutionMin ) );
	fn->glActiveTexture( GL_TEXTURE3 );
	fn->glBindTexture( GL_TEXTURE_2D, f.trans );
	p->uni1i( "cvTrans", 3 );
	fn->glActiveTexture( GL_TEXTURE4 );
	fn->glBindTexture( GL_TEXTURE_2D, f.sunView );
	p->uni1i( "cvSunView", 4 );
	fn->glActiveTexture( GL_TEXTURE5 );
	fn->glBindTexture( GL_TEXTURE_2D, f.moonView );
	p->uni1i( "cvMoonView", 5 );
	p->uni2f( "cvViewSize", float( f.viewW ), float( f.viewH ) );
	p->uni1f( "cvCamR", f.camR );
	p->uni3f( "cvSunW", f.sunW[0], f.sunW[1], f.sunW[2] );
	p->uni3f( "cvMoonW", f.moonW[0], f.moonW[1], f.moonW[2] );
	p->uni1f( "cvSunK", f.sunK );
	p->uni1f( "cvMoonK", f.moonKey );
	p->uni3f( "cvKeyW", d.keyW[0], d.keyW[1], d.keyW[2] );
	p->uni1f( "cvKeyK", d.keyK );
	setMat3( r, p, "cvCam", d.cam.m );
	p->uni4f( "cvProj", FloatVector4( d.cam.proj[0], d.cam.proj[1], d.cam.proj[2], d.cam.proj[3] ) );
	p->uni3f( "cvCamKm", d.cam.km[0], d.cam.km[1], d.cam.km[2] );
	p->uni2f( "cvHistSize", float( d.hw ), float( d.hh ) );
	p->uni1f( "cvStride", float( d.stride ) );
	p->uni2f( "cvPhase", d.phase[0], d.phase[1] );
	p->uni1i( "cvSteps", V::marchSteps( d.tier, pr.steps, d.moreSteps, d.ultraSteps ) );	// lane CLOUDSTEPS1 + 2
	p->uni1i( "cvTaps", pr.taps );
	p->uni1i( "cvOctaves", noOct ? 1 : 4 );
	p->uni1f( "cvLightKm", var ? varLightKm( d.b, pr ) : pr.lightKm );
	if ( var )
		p->uni1f( "cvAmbKm", varAmbKm( d.b ) );
	if ( blue ) {
		// lane CLOUD5 round 2: the step offsets from one blue noise slice a refresh cycle; red ign: CLOUD2's IGN (the stripes)
		fn->glActiveTexture( GL_TEXTURE8 );
		fn->glBindTexture( GL_TEXTURE_2D, g.blue );
		p->uni1i( "cvBlue", 8 );
		p->uni1i( "cvBlueSlice", g.blue && !red( "ign" ) ? d.blueSlice : -1 );
	}
	p->uni4f( "cvPhasePrm", FloatVector4( drop.gHg, drop.gD, drop.alpha, drop.wD ) );
	/* lane CLOUDRECX1 (SPEC.md 1.4): the ice phase's share per band (0 = the droplet phase, today) and the shafts under the
	 * Low band: x their density (extinction / kSigma), y where they end (km), z 1 = virga (they thin out), 0 = none */
	p->uni3f( "cvIce", m.band[0].ice, m.band[1].ice, m.band[2].ice );
	p->uni4f( "cvShaft", FloatVector4( m.recx14.shaftSigma / V::kSigma, m.recx14.shaftZ * kUnitKm, m.recx14.virga ? 1.0f : 0.0f, 0.0f ) );
	p->uni3f( "cvAmb", d.amb[0], d.amb[1], d.amb[2] );
	p->uni1f( "cvAmbOn", 1.0f );
	p->uni1f( "cvApOn", 1.0f );
	p->uni4f( "cvDeckAp", FloatVector4( d.deckAp[0], d.deckAp[1], d.deckAp[2], d.deckAp[3] ) );	// SKYLIGHT1 round 2
	p->uni1f( "cvKnee", red( "notone" ) ? 0.0f : 1.6f );	// Wave 282A: the Vulkan twins' cvKnee (capture hands it on); GL's cloud_march.frag has no cvKnee (not ported, a no-op there)
	p->uni1f( "cvFrame", d.frameNo );
	p->uni1f( "cvMaxKm", pr.maxKm );
	p->uni1f( "cvSlab", 0.0f );
	p->uni1i( "cvProbe", 0 );
	p->uni1f( "cvMsOn", noMs ? 0.0f : 1.0f );
	p->uni1f( "cvMsG", V::msMeanCosine( drop ) );
	{	// lane MODULES1: the droplets' red absorption (cloudvolmath.h waterAbsorbK); red nowater: none (before)
		float wk[3] = { 0.0f, 0.0f, 0.0f };
		if ( !red( "nowater" ) )
			V::waterAbsorbK( m.recx14.dropletUm > 0.0f ? m.recx14.dropletUm : V::kDropletUm, V::msMeanCosine( drop ), wk );
		p->uni3f( "cvWaterK", wk[0], wk[1], wk[2] );
	}
	// lane CLOUD2C: the light the cloud below reflects up; lane CLOUDLIGHT1: 2 = its slab as the column under the sample
	// (no read, the default), 1 = CLOUD2C's taps down (WW_CLOUDVOL_TOPCOLUMN=0 / RED=toptaps)
	p->uni1f( "cvTopOn", red( "notop" ) ? 0.0f : d.topColumn ? 2.0f : 1.0f );
	p->uni1f( "cvAmbDark", d.ambDark && !red( "flatamb" ) ? 1.0f : 0.0f );	// lane CLOUDBAND1 (b); red flatamb: the ramp
	// lane CLOUDLOOK1: literal names (the location cache keys on the name's address; a heap name per loop set all three
	// through cvTint[0]). Red tintname: the old heap names.
	static const char * const kTint[3] = { "cvTint[0]", "cvTint[1]", "cvTint[2]" };
	for ( int i = 0; i < 3; i++ ) {
		if ( red( "tintname" ) ) {
			const QByteArray n = QByteArrayLiteral( "cvTint[" ) + QByteArray::number( i ) + ']';
			p->uni3f( n.constData(), d.b.tint[i][0], d.b.tint[i][1], d.b.tint[i][2] );	// uniname-red
		} else {
			p->uni3f( kTint[i], d.b.tint[i][0], d.b.tint[i][1], d.b.tint[i][2] );
		}
	}
	{	// lane NIGHTHAZE1: clouds.albedo, the haze's shared source (atmomath.h HazeOptics); red greyalbedo: 0.99 grey
		const float * ca = WwAtmoMath::hazeOptics().cloudAlbedo;
		const bool grey = red( "greyalbedo" );
		p->uni3f( "cvAlbedoD", grey ? 0.0f : ca[0] - 0.99f, grey ? 0.0f : ca[1] - 0.99f, grey ? 0.0f : ca[2] - 0.99f );
	}
	fn->glActiveTexture( GL_TEXTURE6 );
	fn->glBindTexture( GL_TEXTURE_2D, sceneTex );
	p->uni1i( "cvScene", 6 );
	p->uni4f( "cvSceneZ", FloatVector4( g.sceneZ[0], g.sceneZ[1], g.sceneZ[2], sceneTex ? 1.0f : 0.0f ) );
	if ( fly )
		wwCloudFlyUniforms( r, p, 7 );
	if ( cvVk().capture && fly )
		cvVkCatchFly( fn, p->id, acc );	// lane VKCLOUD2: the march with the fly-through box
	else if ( cvVk().capture )
		cvVkCatchMarch( fn, p->id, acc );	// lane VKAIR1: the present device draws it (cvOnVulkan)
	else
		quad( r );
	r->stopProgram();
	if ( fly )
		wwCloudFlyRelease( r, 7 );
	if ( blue ) {
		fn->glActiveTexture( GL_TEXTURE8 );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	return true;
}

//! the resolve into this frame's history (it reads only the other one, so running it twice gives the same history)
bool resolvePass( Renderer * r, CvGpu & g, const CvRedo & d )
{
	auto fn = r->fn;
	NifSkopeOpenGLContext::Program * p = r->useProgram( d.accum ? "cloud_resolve_a.prog" : "cloud_resolve.prog" );
	if ( !p )
		return false;
	fn->glBindFramebuffer( GL_FRAMEBUFFER, g.hist[d.cur].fbo );
	fn->glViewport( 0, 0, d.hw, d.hh );
	const GLuint tex[4] = { g.march.col, g.march.dep, g.hist[d.prev].col, g.hist[d.prev].dep };
	for ( int u = 0; u < 4; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, tex[u] );
	}
	p->uni1i( "cvMarch", 0 );
	p->uni1i( "cvMarchDepth", 1 );
	p->uni1i( "cvPrev", 2 );
	p->uni1i( "cvPrevDepth", 3 );
	p->uni2f( "cvHistSize", float( d.hw ), float( d.hh ) );
	p->uni1f( "cvStride", float( d.stride ) );
	p->uni2f( "cvPhase", d.phase[0], d.phase[1] );
	setMat3( r, p, "cvCam", d.cam.m );
	p->uni4f( "cvProj", FloatVector4( d.cam.proj[0], d.cam.proj[1], d.cam.proj[2], d.cam.proj[3] ) );
	p->uni3f( "cvCamKm", d.cam.km[0], d.cam.km[1], d.cam.km[2] );
	setMat3( r, p, "cvPrevCam", d.prevCam );
	p->uni4f( "cvPrevProj", FloatVector4( d.prevProj[0], d.prevProj[1], d.prevProj[2], d.prevProj[3] ) );
	p->uni3f( "cvPrevCamKm", d.prevKm[0], d.prevKm[1], d.prevKm[2] );
	p->uni1f( "cvHistOn", d.histOn ? 1.0f : 0.0f );
	p->uni1f( "cvReproj", red( "noreproj" ) ? 0.0f : 1.0f );
	p->uni1f( "cvMoveClamp", d.moveClamp ? 1.0f : 0.0f );	// lane CLOUD6g: set on every draw (a program keeps uniforms)
	if ( d.accum ) {	// lane CLOUDBAND1: reds noaccum (weight 1) and noclamp (the history unclamped)
		p->uni1f( "cvAccAlpha", red( "noaccum" ) ? 1.0f : d.accAlpha );
		p->uni1f( "cvAccClamp", red( "noclamp" ) ? 0.0f : 1.0f );
		p->uni1f( "cvAccReset", d.changeClamp ? V::kChangeReset : 0.0f );	// lane CLOUD6g: Change Clamp
		p->uni1f( "cvAccResetSd", V::kChangeResetSd );
		p->uni1f( "cvHistAge", d.histAge ? V::kHistAgeOld : 0.0f );	// lane CLOUD6h: History Age + Lit Clamp, every draw
		p->uni1f( "cvAgeK", V::kAgeChangeK );
		p->uni1f( "cvLitReset", d.litClamp ? V::kLitReset : 0.0f );
		p->uni1f( "cvLitFloor", V::kLitFloor );
	}
	if ( cvVk().capture ) {	// lane VKAIR1: the present device draws it (cvOnVulkan)
		if ( d.accum )
			WwVkPresent::fxPack( fn, p->id, WwVkPresent::kT_resolve_a, int( std::size( WwVkPresent::kT_resolve_a ) ), cvVk().t.resolve );
		else
			WwVkPresent::fxPack( fn, p->id, WwVkPresent::kT_resolve, int( std::size( WwVkPresent::kT_resolve ) ), cvVk().t.resolve );
	} else {
		quad( r );
	}
	r->stopProgram();
	return true;
}

/* lane VKAIR1 (row L6): the march and the resolve on the present device into the shared march / history targets, one
 * crossing (the programs set up as GL's, their state read back). false: GL draws both (the reason counted in the
 * "vk clouds:" line, one a 5 s window). Cloud Variety stays GL's (cloud_march_v has no Vulkan twin). The fly-through box's march
 * draws on Vulkan through its twins (cloud_fly / cloud_fly_a, lanes VKCLOUD2 + VKCLOUD3: tests/vkframe/cloudview.sh cloud_f /
 * cloud_fa); red WW_VKVIEW_CLOUDFLY_RED=1 keeps it on GL. */
bool cvOnVulkan( Renderer * r, CvGpu & g, const CvRedo & d, const WwAtmoFrame & f, const WwCloudMap & m, GLuint sceneTex )
{
	static std::string said;
	static auto at = std::chrono::steady_clock::now() - std::chrono::seconds( 10 );
	static WwVkPresent::FxStat sum;
	static int flyRuns = 0, flyGl = 0;	// lane VKCLOUD2: the frames the fly-through box was drawn, by route
	static std::string flyWhy;
	auto say = [&]() {
		const WwVkPresent::FxStat st = WwVkPresent::takeCloudStat();
		sum.runs += st.runs;
		sum.gl += st.gl;
		sum.fails += st.fails;
		sum.cpuMs += st.cpuMs;
		sum.maxMs = std::max( sum.maxMs, st.maxMs );
		sum.copies += st.copies;
		sum.inPlace |= st.inPlace;
		sum.pipelines = st.pipelines;
		sum.buildMs = st.buildMs;
		if ( !st.glWhy.empty() )
			sum.glWhy = st.glWhy;
		if ( !st.failWhy.empty() )
			sum.failWhy = st.failWhy;
		const auto now = std::chrono::steady_clock::now();
		if ( std::chrono::duration<double>( now - at ).count() < 5.0 )
			return;
		char line[512];
		if ( sum.runs > 0 )
			std::snprintf( line, sizeof( line ), "vk clouds: on Vulkan %d frames (march + resolve, one crossing; %d pipelines built in %.1f ms; "
				"%d input copies, read in place: %s; drawing thread %.3f ms, max %.3f)", sum.runs, sum.pipelines, sum.buildMs, sum.copies,
				WwCloudInShare::inPlaceNames( sum.inPlace ).c_str(), sum.cpuMs / sum.runs, sum.maxMs );
		else
			std::snprintf( line, sizeof( line ), "vk clouds: on Vulkan wanted, 0 frames drawn" );
		std::string s = line;
		if ( sum.gl > 0 )
			s += ", on GL " + std::to_string( sum.gl ) + " frames (last: " + sum.glWhy + ")";
		if ( sum.fails > 0 )
			s += ", refused " + std::to_string( sum.fails ) + " (last: " + sum.failWhy + ")";
		if ( s != said || sum.runs > 0 ) {
			std::fprintf( stderr, "%s\n", s.c_str() );
			said = s;
		}
		if ( flyRuns + flyGl > 0 ) {
			std::string fl = "vk cloudfly: the fly-through box on Vulkan " + std::to_string( flyRuns ) + " frames, on GL "
				+ std::to_string( flyGl );
			if ( flyGl > 0 )
				fl += " (last: " + flyWhy + ")";
			std::fprintf( stderr, "%s\n", fl.c_str() );
		}
		flyRuns = flyGl = 0;
		at = now;
		sum = WwVkPresent::FxStat();
	};
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_CLOUD_RED" ) )
		return false;	// GL's (red or the view not on Vulkan): ensure() said where the targets live
	bool drew = false;
	const bool flyOn = wwCloudFlyActive( r );	// lane VKCLOUD2: the march with the box
	std::string glWhy;
	if ( !g.march.shared || !g.hist[0].shared || !g.hist[1].shared ) {
		WwVkPresent::cloudOnGl( ( glWhy = "the march / history targets are GL's own" ).c_str() );
	} else if ( flyOn && wwEnvInt( "WW_VKVIEW_CLOUDFLY_RED" ) == 1 ) {	// lane VKCLOUD3: the red keeps the box's march on GL
		WwVkPresent::cloudOnGl( ( glWhy = "the fly-through box (red WW_VKVIEW_CLOUDFLY_RED=1)" ).c_str() );
	} else if ( d.b.variety ) {
		WwVkPresent::cloudOnGl( ( glWhy = "Cloud Variety (no Vulkan twin of cloud_march_v)" ).c_str() );
	} else {
		CvVk & v = cvVk();
		v.t = WwVkPresent::CloudRun();
		v.ok = true;
		v.why.clear();
		v.capture = true;
		const bool set = marchPass( r, g, d, f, m, sceneTex ) && resolvePass( r, g, d );
		v.capture = false;
		if ( !set ) {
			WwVkPresent::cloudOnGl( ( glWhy = "a cloud program did not link" ).c_str() );
		} else if ( !v.ok ) {
			WwVkPresent::cloudOnGl( ( glWhy = v.why ).c_str() );
		} else {
			v.t.accum = d.accum;
			v.t.mw = d.mw;
			v.t.mh = d.mh;
			v.t.hw = d.hw;
			v.t.hh = d.hh;
			v.t.cur = d.cur;
			v.t.marchKey = g.march.key;
			v.t.histKey[0] = g.hist[0].key;
			v.t.histKey[1] = g.hist[1].key;
			drew = WwVkPresent::cloudRun( v.t, glWhy );
		}
	}
	if ( flyOn ) {
		( drew ? flyRuns : flyGl )++;
		if ( !drew )
			flyWhy = glWhy;
	}
	say();
	return drew;
}

//! the march then the resolve: on the present device when it takes them (cvOnVulkan), else GL's draws; 0 ok, 1 the march's
//! program did not link, 2 the resolve's
int marchResolve( Renderer * r, CvGpu & g, const CvRedo & d, const WwAtmoFrame & f, const WwCloudMap & m, GLuint sceneTex )
{
	if ( cvOnVulkan( r, g, d, f, m, sceneTex ) )
		return 0;
	if ( !marchPass( r, g, d, f, m, sceneTex ) )
		return 1;
	return resolvePass( r, g, d ) ? 0 : 2;
}

//! lane CLOUD2C: the GL state the passes after the scene change, put back as found when it goes out of scope
struct GlKeep
{
	NifSkopeOpenGLContext::GLFunctions * fn;
	GLint draw = 0, read = 0, active = 0, vp[4] = { 0, 0, 1, 1 };
	GLint bf[4] = { GL_ONE, GL_ZERO, GL_ONE, GL_ZERO };
	GLint sf = GL_ALWAYS, sref = 0, smask = ~0, swrite = ~0, sop[3] = { GL_KEEP, GL_KEEP, GL_KEEP };
	bool depth, blend, cull, scissor, stencil;
	GLboolean depthMask = GL_TRUE;

	explicit GlKeep( NifSkopeOpenGLContext::GLFunctions * f ) : fn( f )
	{
		fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &draw );
		fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &read );
		fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &active );
		fn->glGetIntegerv( GL_VIEWPORT, vp );
		fn->glGetIntegerv( GL_BLEND_SRC_RGB, &bf[0] );
		fn->glGetIntegerv( GL_BLEND_DST_RGB, &bf[1] );
		fn->glGetIntegerv( GL_BLEND_SRC_ALPHA, &bf[2] );
		fn->glGetIntegerv( GL_BLEND_DST_ALPHA, &bf[3] );
		fn->glGetIntegerv( GL_STENCIL_FUNC, &sf );
		fn->glGetIntegerv( GL_STENCIL_REF, &sref );
		fn->glGetIntegerv( GL_STENCIL_VALUE_MASK, &smask );
		fn->glGetIntegerv( GL_STENCIL_WRITEMASK, &swrite );
		fn->glGetIntegerv( GL_STENCIL_FAIL, &sop[0] );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_FAIL, &sop[1] );
		fn->glGetIntegerv( GL_STENCIL_PASS_DEPTH_PASS, &sop[2] );
		depth = fn->glIsEnabled( GL_DEPTH_TEST );
		blend = fn->glIsEnabled( GL_BLEND );
		cull = fn->glIsEnabled( GL_CULL_FACE );
		scissor = fn->glIsEnabled( GL_SCISSOR_TEST );
		stencil = fn->glIsEnabled( GL_STENCIL_TEST );
		fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
		fn->glDisable( GL_DEPTH_TEST );
		fn->glDisable( GL_BLEND );
		fn->glDisable( GL_CULL_FACE );
		fn->glDisable( GL_SCISSOR_TEST );
		fn->glDisable( GL_STENCIL_TEST );
		fn->glDepthMask( GL_FALSE );
	}
	~GlKeep()
	{
		for ( int u = 6; u >= 0; u-- ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glBindTexture( GL_TEXTURE_3D, 0 );
		}
		fn->glActiveTexture( GLenum( active ) );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( draw ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( read ) );
		fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
		fn->glBlendFuncSeparate( GLenum( bf[0] ), GLenum( bf[1] ), GLenum( bf[2] ), GLenum( bf[3] ) );
		fn->glStencilFunc( GLenum( sf ), sref, GLuint( smask ) );
		fn->glStencilMask( GLuint( swrite ) );
		fn->glStencilOp( GLenum( sop[0] ), GLenum( sop[1] ), GLenum( sop[2] ) );
		auto set = [this]( GLenum cap, bool on ) { if ( on ) fn->glEnable( cap ); else fn->glDisable( cap ); };
		set( GL_DEPTH_TEST, depth );
		set( GL_BLEND, blend );
		set( GL_CULL_FACE, cull );
		set( GL_SCISSOR_TEST, scissor );
		set( GL_STENCIL_TEST, stencil );
		fn->glDepthMask( depthMask );
	}
};

//! lane CLOUD2C: the march + resolve of this frame again, ended at this frame's scene depth (g.sceneTex)
void redoWithDepth( Renderer * r, CvGpu & g )
{
	if ( !g.redo || !g.sceneTex )
		return;
	g.redo = false;
	const auto it = redos().constFind( r );
	const WwAtmoFrame & f = wwAtmoFrame();
	const WwCloudMap & m = wwCloudMap();
	if ( it == redos().constEnd() || !it->ok || !f.valid || !m.valid )
		return;
	GlKeep keep( r->fn );
	marchResolve( r, g, *it, f, m, g.sceneTex );	// lane VKAIR1: on the present device when it takes them
}

/* lane CLOUD6f (CLOUDBAND1 leftover, RDR2 gap f; Bauer 2019 slide 40: a strike is a point light inside the cloud, added to
 * the scattering): in a storm weather (a thunder SNAM, lookdevstage wwLookdevLightning) a flash lights the volume from
 * inside. The march is not touched (a lit sample already reads 10-16 densities, CLOUD6c): cloud_composite.frag adds the
 * diffusion field of the strike at the clouds' mean depth (the history's depth target), every frame at screen res.
 * Timing: the clouds' clock (view.cloudSeconds, pinned by WW_LOOKDEV_CLOUDTIME, so rows repeat), cloudlightning.h's
 * slots. Switch WW_CLOUD_LIGHTNING (live; on by default; 0 / off = off), red WW_CLOUD_LIGHTNING_RED=1 = today's composite.
 * No storm, between flashes, or off: cvLtOn 0, the composite draws as before bit for bit (tests/spells/
 * cloudlightning_check.py gate I). */
struct CvLightning
{
	bool on = false;	// a flash lights the clouds this frame
	float share = 0.0f, level = 0.0f;
	double nextS = -1.0;	// the next strike's start on the clouds' clock (-1 = none / no storm)
	const char * state = "nostorm";
	WwCloudLightning::Field f;
	float col[3] = {};	// cvLtCol: colour x share x level x power x f.norm x the Low band's tint
	// lane LIGHTNING2: the schedule (LIGHTNINGFREQ1) and what the ground / the 2D layers need (LIGHTNINGSKY1)
	bool law = false;	// the DATA frequency law (WW_LIGHTNING_FREQ); false = CLOUD6f's 8 s / 75 %
	unsigned freq = 255;	// DATA byte 10 of the storm weather
	double everyS = -1.0;	// the schedule's mean time between strikes
	float baseKm = 0.0f, sigma = 0.0f, gain = 0.0f;
	float lin[3] = {};	// the colour, luminance 1, x the Low band's tint
	double strikeS = -1.0;	// Wave 282D: the flashing strike's start (keys its drawn channel, cloudbolt.h)
	float sunK = 0.0f;	// Wave 282D: the key's scale the flash was sized against (the channel's radiance unit)
};

/* lane LIGHTNING2 (LIGHTNINGFREQ1): WW_LIGHTNING_FREQ (live) = the strikes follow the WTHR DATA frequency byte and the
 * fade bytes scale their chance (cloudlightning.h freqSchedule); its red WW_LIGHTNING_FREQ_RED (any value but 0) =
 * CLOUD6f's own 8 s / 75 % schedule, the share on the brightness.
 * FIX1031B review: OFF unless set to 1 / on / true / yes. The byte's direction is sourced (255 = rarest), the linear
 * 2 s-slot rate is ours (no game law read): it would turn the vanilla rains' flash from every 10.7 s into every 102 s and
 * the radstorms' into every 4.2 s, a look change with no game-match gate (CLOUDVARDEF1's rule: stays Off until one). */
bool lightningFreqLaw()
{
	const QString r = wwEnvStr( "WW_LIGHTNING_FREQ_RED" ).trimmed();
	if ( !r.isEmpty() && r != QLatin1StringView( "0" ) )
		return false;
	const QByteArray v = wwEnvStr( "WW_LIGHTNING_FREQ" ).trimmed().toLower().toLatin1();
	return v == "1" || v == "on" || v == "true" || v == "yes";
}

/* lane LIGHTNING2 (LIGHTNINGSKY1): WW_LIGHTNING_SKY (live; on unless 0 / off / false / no) = the flash also lights the
 * 2D cloud layers (Volume Clouds Off / Low) and the exterior cell's DALC (terrain, objects, the air); its red
 * WW_LIGHTNING_SKY_RED (any value but 0) or the switch off = the volume clouds alone (CLOUD6f). */
bool lightningSkyOn()
{
	const QString r = wwEnvStr( "WW_LIGHTNING_SKY_RED" ).trimmed();
	if ( !r.isEmpty() && r != QLatin1StringView( "0" ) )
		return false;
	const QByteArray v = wwEnvStr( "WW_LIGHTNING_SKY" ).trimmed().toLower().toLatin1();
	return WwCloudLightning::switchOn( v.constData() );
}

//! WW_CLOUD_LIGHTNING (cloudvolmath.h defaultOnSwitch: on unless 0 / off / false / no) and its red (any value but 0)
bool lightningSwitch( bool & isRed )
{
	const QString r = wwEnvStr( "WW_CLOUD_LIGHTNING_RED" ).trimmed();
	isRed = !r.isEmpty() && r != QLatin1StringView( "0" );
	const QByteArray v = wwEnvStr( "WW_CLOUD_LIGHTNING" ).trimmed().toLower().toLatin1();
	return !isRed && WwCloudLightning::switchOn( v.constData() );
}

float srgbByteToLinear( float c )
{
	return c <= 0.04045f ? c / 12.92f : std::pow( ( c + 0.055f ) / 1.055f, 2.4f );
}

//! the flash of the Low band baseKm .. topKm at a relative density (lane LIGHTNING2: one function for every reader)
CvLightning lightningAt( float baseKm, float topKm, float density, const float tint[3], const float camKm[3], double secs,
	float sunK )
{
	namespace L = WwCloudLightning;
	CvLightning lt;
	bool isRed = false;
	if ( !lightningSwitch( isRed ) ) {
		lt.state = isRed ? "RED" : "off";
		return lt;
	}
	float rgb[3] = { 0, 0, 0 };
	quint32 seed = 0;
	unsigned freq = 255;
	if ( !wwLookdevLightning( lt.share, rgb, seed, &freq ) || lt.share <= 0.0f )
		return lt;	// "nostorm"
	// lane LIGHTNING2 (LIGHTNINGFREQ1): the DATA frequency law, or CLOUD6f's schedule (the red)
	lt.law = lightningFreqLaw();
	lt.freq = freq;
	const L::Schedule sc = lt.law ? L::freqSchedule( lt.share, freq ) : L::oldSchedule( lt.share );
	lt.everyS = L::meanIntervalS( sc );
	lt.gain = sc.gain;
	lt.nextS = L::nextStrikeS( secs, seed, sc );
	if ( density <= 0.0f || topKm <= baseKm ) {
		lt.state = "nolow";
		return lt;
	}
	L::Strike s;
	lt.level = L::levelAt( secs, seed, sc, &s );
	if ( lt.level <= 0.0f ) {
		lt.state = "dark";
		return lt;
	}
	// the Lightning Color's hue (sRGB bytes, decoded; luminance 1: the brightness is kFlashUnder's)
	float lin[3], lum = 0.0f;
	for ( int c = 0; c < 3; c++ )
		lin[c] = srgbByteToLinear( rgb[c] );
	lum = 0.2126f * lin[0] + 0.7152f * lin[1] + 0.0722f * lin[2];
	if ( lum <= 1e-4f ) {	// a storm with a black colour: white light
		lin[0] = lin[1] = lin[2] = 1.0f;
		lum = 1.0f;
	}
	const float src[3] = { camKm[0] + s.offKm[0], camKm[1] + s.offKm[1], baseKm + L::kSourceHf * ( topKm - baseKm ) };
	const float sigma = V::kSigma * density;
	lt.f = L::fieldOf( sigma, V::kAlbedo, V::msMeanCosine( V::dropletParams( V::kDropletUm ) ), baseKm, topKm, src );
	// the old schedule's gain is the share (CLOUD6f's k, the same product in the same order)
	const float k = sc.gain * lt.level * L::powerFor( lt.f, baseKm, sigma, sunK ) * lt.f.norm;
	for ( int c = 0; c < 3; c++ ) {
		lt.col[c] = k * lin[c] / lum * tint[c];
		lt.lin[c] = lin[c] / lum * tint[c];
	}
	lt.baseKm = baseKm;
	lt.sigma = sigma;
	lt.strikeS = s.startS;
	lt.sunK = sunK;
	lt.on = k > 0.0f;
	lt.state = lt.on ? "flash" : "dark";
	return lt;
}

CvLightning lightningOf( const Bands & b, const float camKm[3], double secs, float sunK )
{
	return lightningAt( b.baseKm[0], b.topKm[0], b.density[0], b.tint[0], camKm, secs, sunK );
}

/* lane LIGHTNING2 (LIGHTNINGSKY1): the frame's clock and camera, noted by whichever sky pass drew (the volume or the 2D
 * layers), so the cell's ambient (wwLightningGround, called per program setup) takes the same strike */
struct LtFrame
{
	bool valid = false;
	double secs = 0.0;
	float camKm[3] = {};
	quint64 serial = 0;	// bumps on every note: one per sky pass, so a memo keyed on it is a per-frame memo
};

LtFrame & ltFrame()
{
	static LtFrame f;
	return f;
}

void noteLightningFrame( double secs, const float camKm[3] )
{
	LtFrame & f = ltFrame();
	f.valid = true;
	f.secs = secs;
	std::copy( camKm, camKm + 3, f.camKm );
	f.serial++;
}

//! the Low band the flash lives in outside the volume: the cloud map's (as bandsOf) when there is one (its Low band may
//! be empty: no flash), else (Cloud Map off) the default slab
void lowBandForFlash( float & baseKm, float & topKm, float & density, float tint[3] )
{
	const WwCloudMap & m = wwCloudMap();
	if ( m.valid ) {
		const Bands b = bandsOf( m );
		baseKm = b.baseKm[0];
		topKm = b.topKm[0];
		density = b.density[0];
		std::copy( b.tint[0], b.tint[0] + 3, tint );
		return;
	}
	baseKm = WwCloudLightning::kDefBaseKm;
	topKm = WwCloudLightning::kDefTopKm;
	density = 1.0f;
	tint[0] = tint[1] = tint[2] = 1.0f;
}

//! this frame's flash per renderer (the passes over the scene after the backdrop take the backdrop's)
QHash<Renderer *, CvLightning> & lightnings()
{
	static QHash<Renderer *, CvLightning> l;
	return l;
}

//! cloud_composite.frag's flash uniforms; cvLtOn is set on EVERY draw (a program keeps its uniforms between draws)
void lightningUniforms( Renderer * r, NifSkopeOpenGLContext::Program * p, const CvLightning & lt, const float cam[9],
	const float km[3], const float proj[4] )
{
	p->uni1i( "cvLtOn", lt.on ? 1 : 0 );
	if ( !lt.on )
		return;
	p->uni4f( "cvLtSrc", FloatVector4( lt.f.src[0], lt.f.src[1], lt.f.src[2], lt.f.invDelta ) );
	p->uni4f( "cvLtPrm", FloatVector4( lt.f.r0sq, lt.f.mirLo, lt.f.mirHi, lt.f.flux ) );
	p->uni3f( "cvLtCol", lt.col[0], lt.col[1], lt.col[2] );
	setMat3( r, p, "cvCam", cam );
	p->uni3f( "cvCamKm", km[0], km[1], km[2] );
	p->uni4f( "cvProj", FloatVector4( proj[0], proj[1], proj[2], proj[3] ) );
}

/* lane VKFAR2 (row P8): mode 2 drawn on the present device (vkcloudfront.inc: the tone frame's colour + stencil, the
 * history read where it is shared, the scene depth copied into a twin), the program's uniforms already set. true: drawn;
 * false: GL draws its quad (the reason on "vk cloudfront:"). Red WW_VKVIEW_CLOUDFRONT_RED=1 keeps GL's */
bool frontOnVulkan( Renderer * r, NifSkopeOpenGLContext::Program * p, const GlKeep & keep )
{
	auto fn = r->fn;
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line ) {
		if ( line == said )
			return;
		said = line;
		at = std::chrono::steady_clock::now();
		qInfo().noquote() << line;
	};
	const GLuint color = wwCellHdrVkToneColor( GLuint( keep.draw ) );
	if ( !color || !WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDFRONT_RED" ) ) {
		say( QStringLiteral( "vk cloudfront: on GL (red WW_VKVIEW_CLOUDFRONT_RED=1, the view not on Vulkan or not the tone frame)" ) );
		return false;
	}
	static WwVkPresent::CloudFrontRun t;
	t = WwVkPresent::CloudFrontRun();
	std::string why;
	bool drew = false;
	static const char * const kName[3] = { "cvHist", "cvHistDepth", "cvScene" };
	static char twin[3];
	bool ok = true;
	for ( int k = 0; k < 3 && ok; k++ ) {
		ok = WwVkPresent::fxTexOf( fn, p->id, kName[k], 0, t.tex[k], why );
		t.tex[k].twin = reinterpret_cast<std::uintptr_t>( &twin[k] );
	}
	if ( !ok ) {
		WwVkPresent::cloudFrontOnGl( why.c_str() );
	} else {
		WwVkPresent::fxPack( fn, p->id, WwVkPresent::kT_cloudfront, int( sizeof( WwVkPresent::kT_cloudfront ) / sizeof( WwVkPresent::kT_cloudfront[0] ) ), t.loose );
		wwCellHdrFrameSize( t.w, t.h );
		fn->glGetIntegerv( GL_SAMPLES, &t.samples );
		std::memcpy( t.vp, keep.vp, sizeof( t.vp ) );
		t.color = color;
		drew = WwVkPresent::cloudFrontRun( t, why );
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeCloudFrontStat();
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
	if ( std::chrono::duration<double>( std::chrono::steady_clock::now() - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk cloudfront: on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk cloudfront: on Vulkan %1 frames (%2x%3 x%4, cvFront 2 into the tone frame's stencil-1 samples, one draw, "
				"one crossing; %5 pipelines built in %6 ms; %7 input copies; drawing thread %8 ms, max %9)" ).arg( sum.runs )
				.arg( t.w ).arg( t.h ).arg( t.samples ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.copies )
				.arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk cloudfront: on Vulkan wanted, 0 frames drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 frames (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		said.clear();
		say( line );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

//! the history over the scene where the clouds' mean depth is in front of it (cloud_composite.frag cvFront): mode 1 in
//! display space (exposure, view transform; blend SRC_ALPHA), mode 2 linear light into the cell frame's stencil-1 pixels
void frontPass( Renderer * r, CvGpu & g, int mode )
{
	NifSkopeOpenGLContext::Program * p = r->useProgram( "cloud_composite.prog" );
	if ( !p )
		return;
	auto fn = r->fn;
	GlKeep keep( fn );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( keep.draw ) );
	const GLuint tex[3] = { g.hist[g.frontHist].col, g.hist[g.frontHist].dep, g.sceneTex };
	for ( int u = 0; u < 3; u++ ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, tex[u] );
	}
	p->uni1i( "cvHist", 0 );
	p->uni1i( "cvHistDepth", 1 );
	p->uni1i( "cvScene", 2 );
	p->uni1i( "cvFront", mode );
	p->uni4f( "cvSceneZ", FloatVector4( g.sceneZ[0], g.sceneZ[1], g.sceneZ[2], 1.0f ) );
	p->uni4f( "cvProj", FloatVector4( g.frontProj[0], g.frontProj[1], g.frontProj[2], g.frontProj[3] ) );
	p->uni4f( "cvRect", FloatVector4( float( keep.vp[0] ), float( keep.vp[1] ), 1.0f / float( keep.vp[2] ), 1.0f / float( keep.vp[3] ) ) );
	p->uni1f( "sceneExposure", g.frontExposure );
	p->uni1i( "viewTransform", g.frontVt );
	// lane CLOUD6f: the backdrop's flash over the scene too (g.prevCam / prevKm hold this frame's camera after a draw)
	const auto lit = lightnings().constFind( r );
	lightningUniforms( r, p, lit != lightnings().constEnd() ? *lit : CvLightning(), g.prevCam, g.prevKm, g.frontProj );
	if ( mode == 2 && frontOnVulkan( r, p, keep ) ) {  // lane VKFAR2 (row P8)
		r->stopProgram();
		return;
	}
	fn->glEnable( GL_BLEND );
	if ( mode == 2 ) {
		// the cell's linear light only (stencil 1, cellhdr.cpp): the tone map takes those pixels; the others pass as written
		fn->glBlendFuncSeparate( GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE );
		fn->glEnable( GL_STENCIL_TEST );
		fn->glStencilMask( 0 );
		fn->glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
		fn->glStencilFunc( GL_EQUAL, 1, 0x03 );
	} else {
		fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE );
	}
	quad( r );
	r->stopProgram();
}

//! the projection terms the depth decode needs (cloud_march.frag cvSceneZ)
void sceneZOf( Scene * scene, CvGpu & g )
{
	const FloatVector4 * pm = scene->activeProjection();
	const float sc = scene->view.scale != 0.0f ? scene->view.scale : 1.0f;
	if ( pm ) {
		g.sceneZ[0] = pm[2][2];
		g.sceneZ[1] = pm[3][2];
	}
	g.sceneZ[2] = kUnitKm / sc;
}

//! Wave 150D.3B: pure-Vulkan native target allocation (zero GL calls)
bool ensureNative( Tgt & t, int w, int h )
{
	static std::uintptr_t nextNativeKey = 0x434C8000u;
	if ( !t.key ) {
		t.key = nextNativeKey;
		nextNativeKey += 2;
	}
	const bool live = t.shared && t.w == w && t.h == h
		&& WwVkPresent::sharedTargetIs( t.key, 0 ) && WwVkPresent::sharedTargetIs( t.key + 1, 0 );
	if ( live )
		return true;
	t.made++;
	std::string why;
	if ( !WwVkPresent::sharedTargetNative( t.key, 0, w, h, 1, GL_RGBA16F, why )
		|| !WwVkPresent::sharedTargetNative( t.key + 1, 0, w, h, 1, 0x8814u /* GL_RGBA32F */, why ) ) {
		WwVkPresent::sharedTargetDrop( t.key );
		WwVkPresent::sharedTargetDrop( t.key + 1 );
		t.shared = false;
		return false;
	}
	t.shared = true;
	t.w = w;
	t.h = h;
	return true;
}

bool ensureNoiseNative( CvGpu & g )
{
	const std::uintptr_t k = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
	if ( red( "oldshape" ) ) {
		const bool s = WwCloudInShare::ensureVolNative( g.shape, k, noise( false ).data(), WwCloudNoise::kShapeN, "cvShape" );
		const bool d = WwCloudInShare::ensureVolNative( g.detail, k + 1, noise( true ).data(), WwCloudNoise::kDetailN, "cvDetail" );
		return s && d;
	}
	namespace B = WwCloudNoise::Bungo1;
	const bool s = WwCloudInShare::ensureVolRgbaNative( g.shape, k, fusBaseVol().data(), B::kBaseN, "cvShape" );
	const bool d = WwCloudInShare::ensureVolRgbaNative( g.detail, k + 1, fusDetailVol().data(), B::kDetailN, "cvDetail" );
	const bool m = WwCloudInShare::ensureTex2DNative( g.fusMap, k + 3, fusCloudMap().data(), fusCloudMap().size(), B::kMapN, B::kMapN, 0x8058u, "cvFusMap" );
	const bool dp = WwCloudInShare::ensureTex2DNative( g.disp, k + 4, fusDispMap().data(), fusDispMap().size(), B::kDispN, B::kDispN, 0x8058u, "cvDisp" );
	const bool lut = WwCloudInShare::ensureTex2DNative( g.heightLut, k + 5, fusHeightLut().data(), fusHeightLut().size() * sizeof( float ), B::kLutH, B::kLutT, 0x8814u /* GL_RGBA32F */, "cvHeightLut" );
	return s && d && m && dp && lut;
}

bool ensureEvoDevNative( CvGpu & g, const CvRedo::Bungo1Pack & bp )
{
	if ( bp.shape0[0] <= 0.5f )
		return true;
	namespace B = WwCloudNoise::Bungo1;
	const std::uintptr_t k = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
	const float lifePhase = bp.wind2[3];
	const bool evoLive = g.evo.shared && WwVkPresent::sharedTargetIs( k + 6, 0 );
	const bool needEvo = !evoLive || g.evoCpu.empty() || std::fabs( lifePhase - g.lastLifePhase ) > 0.002f;
	if ( needEvo ) {
		g.evoCpu = B::evolveMap( fusCloudMap().data(), B::kMapN, B::kEvoN, lifePhase );
		if ( !WwCloudInShare::ensureTex2DNative( g.evo, k + 6, g.evoCpu.data(), g.evoCpu.size(), B::kEvoN, B::kEvoN, 0x8058u, "cvEvo", true ) )
			return false;
		g.lastLifePhase = lifePhase;
		g.lastDevCover = -1.0f;
	}
	const float mainCover = bp.layer[1][2], mainType = bp.layerType[1], closure = bp.layerType[3];
	const bool devLive = g.dev.shared && WwVkPresent::sharedTargetIs( k + 7, 0 );
	const bool needDev = !devLive || std::fabs( mainCover - g.lastDevCover ) > 0.002f
		|| std::fabs( mainType - g.lastDevType ) > 0.002f || std::fabs( closure - g.lastDevClosure ) > 0.002f;
	if ( needDev ) {
		const auto devCpu = B::developMap( g.evoCpu.data(), B::kEvoN, fusCloudMap().data(), B::kMapN, mainCover, mainType, closure );
		if ( !WwCloudInShare::ensureTex2DNative( g.dev, k + 7, devCpu.data(), devCpu.size() * sizeof( std::uint16_t ), B::kDevN, B::kDevN, 0x822Fu /* GL_RG16F */, "cvDev", true ) )
			return false;
		g.lastDevCover = mainCover;
		g.lastDevType = mainType;
		g.lastDevClosure = closure;
	}
	return true;
}

//! Milestone A (bungo1): ResolveLayers + ClassClouds + Blend (VolumetricCloudsModel.h:91-134, 379-536)
void resolveBungo1( const WwCloudMap & m, double secs, CvRedo::Bungo1Pack & out )
{
	out = CvRedo::Bungo1Pack();
	const bool on = !red( "oldshape" );
	out.shape0[0] = on ? 1.0f : 0.0f;
	out.shape0[1] = 0.05f;	// Light.extinction = 0.05/m = 50/km
	out.shape0[2] = float( 1u | 8u );	// kVcLightReuse | kVcDevelopment
	if ( !on )
		return;
	struct WRow
	{
		float cover[3] = { 0.02f, 0.15f, 0.25f };
		float type[3] = { 0.3f, 0.85f, 0.4f };
		float heightOffset = 300.0f;
		float thickness = 0.6f;
		float density = 1.0f;
		float nimbostratus = 0.0f;
		float storm = 0.0f;
	};
	auto rowOf = []( const char * cls ) -> WRow {
		WRow w;
		auto set = [&]( float c1, float c2, float c3, float y2, float off, float thick, float nim, float st ) {
			w.cover[0] = c1; w.cover[1] = c2; w.cover[2] = c3;
			w.type[0] = 0.3f; w.type[1] = y2; w.type[2] = 0.4f;
			w.heightOffset = off; w.thickness = thick; w.nimbostratus = nim; w.storm = st;
		};
		if ( !cls ) return w;
		if ( std::strcmp( cls, "radstorm" ) == 0 ) { set( 0.55f, 0.98f, 0.55f, 0.30f, -300.0f, 1.4f, 0.7f, 0.5f ); }
		else if ( std::strcmp( cls, "storm" ) == 0 ) { set( 0.60f, 0.99f, 0.50f, 0.50f, -400.0f, 1.6f, 0.9f, 1.0f ); }
		else if ( std::strcmp( cls, "rain" ) == 0 || std::strcmp( cls, "drizzle" ) == 0 ) { set( 0.55f, 0.97f, 0.60f, 0.15f, -300.0f, 1.3f, 0.6f, 0.0f ); w.density = 1.3f; }
		else if ( std::strcmp( cls, "snow" ) == 0 ) { set( 0.40f, 0.93f, 0.50f, 0.10f, -200.0f, 1.1f, 0.4f, 0.0f ); }
		else if ( std::strcmp( cls, "smoke" ) == 0 ) { set( 0.75f, 1.00f, 0.50f, 0.35f, -700.0f, 1.5f, 0.5f, 0.6f ); }
		else if ( std::strcmp( cls, "fog" ) == 0 || std::strcmp( cls, "mist" ) == 0 ) { set( 0.70f, 0.85f, 0.30f, 0.10f, -600.0f, 0.8f, 0.2f, 0.0f ); }
		else if ( std::strcmp( cls, "duststorm" ) == 0 ) { set( 0.85f, 0.95f, 0.20f, 0.05f, -800.0f, 0.7f, 0.2f, 0.0f ); }
		else if ( std::strcmp( cls, "overcast" ) == 0 || std::strcmp( cls, "polluted" ) == 0 || std::strcmp( cls, "dust" ) == 0 ) { set( 0.30f, 0.95f, 0.50f, 0.20f, -150.0f, 1.0f, 0.0f, 0.0f ); }
		else { set( 0.02f, 0.15f, 0.25f, 0.85f, 300.0f, 0.6f, 0.0f, 0.0f ); }
		return w;
	};
	WwWeatherGen::In gin[2];
	quint32 gid[2] = {};
	float gpct = 1.0f;
	const int gn = wwLookdevWeatherGen( gin, gid, gpct );
	WRow w;
	if ( gn >= 1 ) {
		const WRow cur = rowOf( WwWeatherGen::classify( gin[0].edid, gin[0].flags, gin[0].precipType, gin[0].thunder ) );
		if ( gn >= 2 ) {
			const WRow prev = rowOf( WwWeatherGen::classify( gin[1].edid, gin[1].flags, gin[1].precipType, gin[1].thunder ) );
			const float t = std::clamp( gpct, 0.0f, 1.0f );
			auto lp = [&]( float a, float b ) { return a + ( b - a ) * t; };
			for ( int i = 0; i < 3; ++i ) {
				w.cover[i] = lp( prev.cover[i], cur.cover[i] );
				w.type[i] = lp( prev.type[i], cur.type[i] );
			}
			w.heightOffset = lp( prev.heightOffset, cur.heightOffset );
			w.thickness = lp( prev.thickness, cur.thickness );
			w.density = lp( prev.density, cur.density );
			w.nimbostratus = lp( prev.nimbostratus, cur.nimbostratus );
			w.storm = lp( prev.storm, cur.storm );
		} else {
			w = cur;
		}
	}
	// ResolveLayers with bungo1 defaults (VolumetricCloudsSettings.h + VolumetricCloudsModel.h:476-536)
	const float off = w.heightOffset;
	float base[3] = { 450.0f + off, 1500.0f + off, 4500.0f + 0.5f * off + 1000.0f };
	float top[3] = { base[0] + 550.0f, base[1] + 2500.0f * w.thickness, base[2] + 2250.0f * 0.45f };
	const float cov[3] = { std::clamp( w.cover[0], 0.0f, 1.0f ), std::clamp( w.cover[1], 0.0f, 1.0f ), std::clamp( w.cover[2] * 0.10f, 0.0f, 1.0f ) };
	const float dens[3] = { 0.6f, std::max( w.density, 0.0f ), 0.10f };	// Mid 0.10 x 50/km = 5/km
	for ( int i = 0; i < 3; ++i ) {
		const float lift = std::max( base[i], 150.0f ) - base[i];
		base[i] += lift;
		top[i] = std::max( top[i] + lift, base[i] + 1.0f );
		out.layer[i][0] = base[i];
		out.layer[i][1] = top[i];
		out.layer[i][2] = cov[i];
		out.layer[i][3] = dens[i];
	}
	auto smooth01 = []( float a, float b, float x ) {
		const float t = std::clamp( ( x - a ) / ( b - a ), 0.0f, 1.0f );
		return t * t * ( 3.0f - 2.0f * t );
	};
	const float closure = smooth01( 0.70f, 1.0f, cov[1] );
	out.layerType[0] = 0.0f;	// midStreak
	out.layerType[1] = std::clamp( w.type[1], 0.0f, 1.0f );
	out.layerType[2] = 0.0f;	// midForm
	out.layerType[3] = closure;
	out.layerOn[0] = 1.0f;
	out.layerOn[1] = 1.0f;
	out.layerOn[2] = 1.0f;
	out.layerOn[3] = std::clamp( w.nimbostratus, 0.0f, 1.0f );
	// Wind & evolution (VolumetricCloudsModel.h:629-731)
	auto bearing = []( float deg, float d[2] ) {
		const float r = deg * 0.017453292f;
		d[0] = std::sin( r );
		d[1] = std::cos( r );
	};
	float wdir[3][2];
	bearing( 35.0f - 15.0f, wdir[0] );
	bearing( 35.0f, wdir[1] );
	bearing( 35.0f + 40.0f, wdir[2] );
	const double wspd[3] = { 12.0, 12.0, 12.0 * 1.6 };
	auto wrapM = []( double v ) -> float {
		constexpr double W = 288000.0;
		return float( v - std::floor( ( v + 0.5 * W ) / W ) * W );
	};
	out.wind01[0] = wrapM( double( wdir[0][0] ) * wspd[0] * secs );
	out.wind01[1] = wrapM( double( wdir[0][1] ) * wspd[0] * secs );
	out.wind01[2] = wrapM( double( wdir[1][0] ) * wspd[1] * secs );
	out.wind01[3] = wrapM( double( wdir[1][1] ) * wspd[1] * secs );
	const float lifeMin = m.recx14.evolutionMin > 0.0f ? std::clamp( m.recx14.evolutionMin, 1.0f, 1440.0f ) : 25.0f;
	const double lifeRaw = secs / ( double( lifeMin ) * 60.0 );
	out.wind2[0] = wrapM( double( wdir[2][0] ) * wspd[2] * secs );
	out.wind2[1] = wrapM( double( wdir[2][1] ) * wspd[2] * secs );
	out.wind2[2] = wrapM( wspd[1] * secs );
	out.wind2[3] = float( lifeRaw - std::floor( lifeRaw / 4096.0 ) * 4096.0 );
	out.windDir01[0] = wdir[0][0]; out.windDir01[1] = wdir[0][1];
	out.windDir01[2] = wdir[1][0]; out.windDir01[3] = wdir[1][1];
	out.windDir2[0] = wdir[2][0]; out.windDir2[1] = wdir[2][1];
	out.windDir2[2] = 0.02f;	// shear
	out.windDir2[3] = std::clamp( w.storm, 0.0f, 1.0f );
	out.drift2[0] = 0.0f; out.drift2[1] = 0.0f; out.drift2[2] = 0.0f;
	out.drift2[3] = out.layerType[1];	// convection
	out.main0[0] = 1.2f; out.main0[1] = 1.0f; out.main0[2] = 500.0f; out.main0[3] = 0.32f;
	out.main1[0] = 0.05f; out.main1[1] = 0.10f; out.main1[2] = 0.15f; out.main1[3] = 1.0f;
	out.low0[0] = 1.0f; out.low0[1] = 3.0f;
	out.low0[2] = std::max( base[2] - top[1], 0.0f );	// DevelopmentReach
	out.low0[3] = 1.0f;	// development on
	out.mid0[0] = 9000.0f; out.mid0[1] = 0.32f; out.mid0[2] = 0.62f; out.mid0[3] = 0.30f;
	out.mid1[0] = 0.25f; out.mid1[1] = 0.35f; out.mid1[2] = 0.15f; out.mid1[3] = 0.0f;
	const float iceTop = std::clamp( std::max( m.band[1].ice, m.band[2].ice ), 0.0f, 1.0f );
	const float iceOth = std::clamp( m.band[0].ice, 0.0f, 1.0f );
	out.mid2[0] = 450.0f; out.mid2[1] = 100.0f; out.mid2[2] = 1600.0f;
	out.mid2[3] = std::round( iceTop * 1000.0f ) + iceOth * 0.999f;
}

void ensureBlueNative( CvGpu & g )
{
	const std::uintptr_t k = reinterpret_cast<std::uintptr_t>( g.inKeys.get() ) + 2;
	if ( g.blueKey && WwVkPresent::sharedTargetIs( g.blueKey, 0 ) )
		return;
	if ( g.blueTried && !g.blueKey )
		return;
	g.blueTried = true;
	QFile file( QStringLiteral( ":/ssgi/fast_2uges.rg8" ) );
	const QByteArray b = file.open( QIODevice::ReadOnly ) ? file.readAll() : QByteArray();
	if ( b.size() != 128 * 8192 * 2 ) {
		std::fprintf( stderr, "cloudvol: blue noise sheet missing, native march keeps IGN\n" );
		return;
	}
	std::string why;
	if ( !WwVkPresent::sharedTargetNative( k, 0, 128, 8192, 1, GL_RG8, why )
		|| !WwVkPresent::sharedUploadNative( k, b.constData(), size_t( b.size() ), 0, 0, false, why ) ) {
		WwVkPresent::sharedTargetDrop( k );
		return;
	}
	g.blueKey = k;
}

struct CvFastPack
{
	std::uint8_t * out = nullptr;
	int outBytes = 0;

	static const WwVkPresent::FxField * findField( const WwVkPresent::FxField * tab, int n, const char * name )
	{
		for ( int i = 0; i < n; i++ )
			if ( std::strcmp( tab[i].name, name ) == 0 )
				return &tab[i];
		return nullptr;
	}
	void i1( const WwVkPresent::FxField * f, int v ) const
	{
		if ( !f || f->offset + 4 > outBytes )
			return;
		if ( f->isInt ) {
			std::int32_t x = v;
			std::memcpy( out + f->offset, &x, 4 );
		} else {
			float x = float( v );
			std::memcpy( out + f->offset, &x, 4 );
		}
	}
	void f1( const WwVkPresent::FxField * f, float v ) const
	{
		if ( !f || f->offset + 4 > outBytes )
			return;
		if ( f->isInt ) {
			std::int32_t x = int( v );
			std::memcpy( out + f->offset, &x, 4 );
		} else {
			std::memcpy( out + f->offset, &v, 4 );
		}
	}
	void f2( const WwVkPresent::FxField * f, float a, float b ) const
	{
		if ( !f || f->offset + 8 > outBytes )
			return;
		const float v[2] = { a, b };
		std::memcpy( out + f->offset, v, std::size_t( std::min( 2, f->words ) ) * 4u );
	}
	void f3( const WwVkPresent::FxField * f, float a, float b, float c ) const
	{
		if ( !f || f->offset + 12 > outBytes )
			return;
		const float v[3] = { a, b, c };
		std::memcpy( out + f->offset, v, std::size_t( std::min( 3, f->words ) ) * 4u );
	}
	void f4( const WwVkPresent::FxField * f, float a, float b, float c, float d ) const
	{
		if ( !f || f->offset + 16 > outBytes )
			return;
		const float v[4] = { a, b, c, d };
		std::memcpy( out + f->offset, v, std::size_t( std::min( 4, f->words ) ) * 4u );
	}
	void fvArr( const WwVkPresent::FxField * f, const float * v, int wordsPerElem, int count ) const
	{
		if ( !f || !v )
			return;
		const int c = std::min( count, f->count );
		const int w = std::min( wordsPerElem, f->words );
		const int stride = 16 * ( f->cols > 0 ? f->cols : 1 );
		for ( int e = 0; e < c; e++ ) {
			const int off = f->offset + e * stride;
			if ( off + w * 4 > outBytes )
				break;
			std::memcpy( out + off, v + e * wordsPerElem, std::size_t( w ) * 4u );
		}
	}
	void m3( const WwVkPresent::FxField * f, const float * colMajor ) const
	{
		if ( !f || !colMajor || f->cols <= 0 )
			return;
		const int nc = std::min( 3, f->cols );
		const int nr = std::min( 3, f->words );
		for ( int c = 0; c < nc; c++ ) {
			const int off = f->offset + 16 * c;
			if ( off + nr * 4 > outBytes )
				break;
			std::memcpy( out + off, colMajor + c * 3, std::size_t( nr ) * 4u );
		}
	}
};

/* Wave 282H: Fusion Shaders' closing deck (notes/autorun1219/fusion/res/Effects/VolumetricClouds/VolumetricCloudsCommon.hlsli):
 * as the main layer's cover closes, Fusion stops lighting the deck as a field of clouds under a clear blue sky.
 *  - VcDeckClosing = smoothstep(0.70, 0.95, cover): the air in front of the clouds goes to the weather's horizon colour
 *    (VcApplyAir lerps to its haze), so no Rayleigh-blue air is drawn in front of a closed deck. Ours: cvDeckHz, the
 *    horizon row's chroma at the in-scatter's own luminance (Fusion's colours are engine units, the march's are not).
 *  - VcAmbientUp: from smoothstep(0.50, 0.95, cover) the sky light on the clouds takes the engine ambient's chroma at
 *    its own luminance and loses 70 % of its blue. Ours: on d.amb, the DALC's up face as the engine ambient.
 *  - VcSource step 7: the tone knee's reference rises to the deck's light, max(Lum(Lup), Lum(deckC)) by the closing
 *    share. Ours: cvDeckL, the light under the deck the march already builds for the air (keyH tKey + amb tSky).
 * Not ported: the multiple-scatter term toward the engine's deck colour (deckC min(msDeck / msBase, 2)), the rest-tau
 * floor and the buried near-occlusion fade. Red nodeck: all of it off (the Wave 282G march). */
void deckClosing( const WwAtmoFrame & f, const float keyW[3], float keyK, float cover, CvRedo & d )
{
	auto sstep = []( float a, float b, float x ) { const float t = std::clamp( ( x - a ) / ( b - a ), 0.0f, 1.0f ); return t * t * ( 3.0f - 2.0f * t ); };
	auto lum = []( const float v[3] ) { return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2]; };
	d.deckHz[0] = d.deckHz[1] = d.deckHz[2] = 1.0f;
	d.deckHz[3] = 0.0f;
	d.deckL = 0.0f;
	if ( red( "nodeck" ) || !( cover > 0.5f ) )
		return;
	const float closing = sstep( 0.70f, 0.95f, cover ), closingAmb = sstep( 0.50f, 0.95f, cover );
	{	// VcAmbientUp on the sky light the march takes (luminance kept)
		float dalc[6][3];
		const float l = lum( d.amb );
		if ( l > 0.0f && wwLookdevDalc( dalc ) && lum( dalc[4] ) > 1e-6f ) {
			const float k = l / lum( dalc[4] );
			for ( int c = 0; c < 3; c++ )
				d.amb[c] += ( dalc[4][c] * k - d.amb[c] ) * closingAmb;
		}
		const float bmax = std::max( d.amb[0], d.amb[1] ), l2 = lum( d.amb );
		const float blue = d.amb[2] > 1e-9f ? std::clamp( ( d.amb[2] - bmax ) / d.amb[2] * 4.0f, 0.0f, 1.0f ) : 0.0f;
		for ( int c = 0; c < 3; c++ )
			d.amb[c] += ( l2 - d.amb[c] ) * 0.7f * blue * closingAmb;
	}
	float hz[3], lo[3], up[3];
	if ( closing > 0.0f && wwLookdevWaterSky( hz, lo, up ) && lum( hz ) > 1e-6f ) {
		const float l = lum( hz );
		for ( int c = 0; c < 3; c++ )
			d.deckHz[c] = red( "deckgrey" ) ? 1.0f : hz[c] / l;	// red deckgrey: a grey horizon
		d.deckHz[3] = closing;
	}
	if ( closing > 0.0f ) {	// the light under the deck, as the march's air term builds it (keyH tKey + amb tSky)
		float tk[3], und[3];
		WwAtmoMath::cpuTrans( std::max( d.cam.km[2], 0.0f ), keyW[2], f.haze, false, tk );
		for ( int c = 0; c < 3; c++ ) {
			const float keyH = tk[c] * keyK * std::max( keyW[2], 0.0f ) / 3.14159265f;
			und[c] = d.deckAp[3] > 0.5f ? keyH * d.deckAp[1] + d.amb[c] * d.deckAp[2] : keyH + d.amb[c];
		}
		d.deckL = lum( und );
		d.deckHz[3] = closing;
	}
}

/* Wave 282I: Fusion's VcSource in the march (VolumetricCloudsCommon.hlsli 991-1067; the shader's cvFusSource). The march's
 * per-sample light becomes Fusion's: its phase (0.78 HG 0.75 + back lobe + glow), its delta-Eddington multiple scatter,
 * the near occlusion an = exp(-1.2 tauN) (faded out as the main cover buries the sample, smoothstep(0.93, 0.98, cover)),
 * the sky light up and the ground bounce down blended by height and by the depths above and below, and under a closing
 * deck the multiple scatter toward the deck's own light, deckC min(msDeck / msBase, 2), where msBase is the model's light
 * at the base of the deck's mean column (Fusion: ring texel 261; ours: wwCloudDeckThrough's tauMean, the same 16-column
 * mean). Units: deckC = the light under the deck as 282H builds it (keyH tKey + amb tSky) in the upper sky's chroma;
 * L_dn = Fusion's ground bounce, 0.15 / pi x (pi L_sky + E mu0) under the deck x ambientBelow 0.7 (VanillaSkyLightOf).
 * Fusion's main-layer closure (LayerType.w, the side light's off switch) is smoothstep(0.70, 1, cover) (Wave 317).
 * Reds: oursrc (the 282H march), nobury, nodeckms, noground, noan. Measured: notes/autorun1219/oracle/cloud_oracle.cpp. */
void fusionSource( const WwAtmoFrame & f, const float keyW[3], float keyK, float cover, CvRedo & d )
{
	auto sstep = []( float a, float b, float x ) { const float t = std::clamp( ( x - a ) / ( b - a ), 0.0f, 1.0f ); return t * t * ( 3.0f - 2.0f * t ); };
	auto lum = []( const float v[3] ) { return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2]; };
	d.fus[0] = red( "oursrc" ) ? 0.0f : 1.0f;
	d.fus[1] = red( "nobury" ) ? 0.0f : sstep( 0.93f, 0.98f, cover );
	float dk[4];
	const bool deck = keyW[2] > 0.0f && wwCloudDeckThrough( keyW[2], dk );
	d.fus[2] = ( deck && !red( "nodeckms" ) ) ? d.deckHz[3] : 0.0f;	// VcDeckClosing x (deckRing.x > 0)
	float tauM = deck ? dk[3] : 0.0f;
	if ( deck && d.bungo1.shape0[0] > 0.5f ) {
		// Milestone A (bungo1): RingTex[261].y is the mean vertical optical depth of the bungo1 3-layer deck (not the legacy 1.5 km deck)
		const float ext = d.bungo1.shape0[1];
		float bTau = 0.0f;
		if ( d.bungo1.layerOn[1] > 0.5f && d.bungo1.layer[1][2] > 0.0f && d.bungo1.layer[1][3] > 0.0f ) {
			const float depth = std::max( d.bungo1.layer[1][1] - d.bungo1.layer[1][0], 1.0f );
			const float c = d.bungo1.layer[1][2], y = d.bungo1.layerType[1], dens = d.bungo1.layer[1][3];
			float cD = ( 0.15f + 0.35f * c ) * ( 1.0f - y ) + y;
			cD = cD + ( 0.85f - cD ) * sstep( 0.93f, 0.98f, c ) * ( 1.0f - y );
			bTau += ext * dens * ( 0.55f * depth * cD ) * std::pow( std::max( cD, 0.05f ), 0.6f ) * ( 0.75f + 0.25f * y ) * 0.85f;
		}
		if ( d.bungo1.layerOn[0] > 0.5f && d.bungo1.layer[0][2] > 0.0f && d.bungo1.layer[0][3] > 0.0f ) {
			const float depth = std::max( d.bungo1.layer[0][1] - d.bungo1.layer[0][0], 1.0f );
			bTau += ext * d.bungo1.layer[0][3] * ( 0.25f * depth ) * ( 0.7f * d.bungo1.layer[0][2] + 0.5f * d.bungo1.layerOn[3] );
		}
		tauM = std::max( bTau, 0.1f );
	}
	d.fus[3] = tauM;
	float tk[3], und[3];
	WwAtmoMath::cpuTrans( std::max( d.cam.km[2], 0.0f ), keyW[2], f.haze, false, tk );
	for ( int c = 0; c < 3; c++ ) {
		const float keyH = tk[c] * keyK * std::max( keyW[2], 0.0f ) / 3.14159265f;
		und[c] = d.deckAp[3] > 0.5f ? keyH * d.deckAp[1] + d.amb[c] * d.deckAp[2] : keyH + d.amb[c];
		d.fusDn[c] = red( "noground" ) ? 0.0f : 0.7f * 0.15f * und[c];
	}
	// the side light's off switch: Fusion's LayerType.w = the main layer's closure, smoothstep(0.70, 1, cover)
	// (VolumetricCloudsModel.h kDeckClose; it is NOT VcDeckClosing's 0.70..0.95). Red closeshare: the closing share (282I).
	d.fusDn[3] = red( "closeshare" ) ? d.deckHz[3] : sstep( 0.70f, 1.0f, cover );
	// deckC: grey at the light under the deck (default). Fusion's is DeckColour, the upper sky with every live cloud
	// layer's colour blended over it at 0.75 (VolumetricClouds.h; lookdevstage wwLookdevDeckColour), absolute
	// (colour^2.2 x sky scale): the Overcast's layers are steel blue (PNAM day 99,129,160), the Radstorm's green.
	// Its chroma grafted on our luminance drew the Overcast deck sky-blue (2026-12-20 p_Ov hi 121,177,227).
	// Opt-in words: deckabs = Fusion's absolute DeckColour; deckchroma = its chroma at our luminance. Both logged.
	const float L = lum( und );
	float dc[3], hzA[3];
	const bool dcOk = wwLookdevDeckColour( dc, hzA ) && lum( dc ) > 1e-6f;
	const int mode = !dcOk ? 0 : red( "deckabs" ) ? 2 : red( "deckchroma" ) ? 1 : 0;
	for ( int c = 0; c < 3; c++ ) {
		d.fusDeck[c] = mode == 2 ? dc[c] : mode == 1 ? L * dc[c] / lum( dc ) : L;
		d.deckAbs[c] = dcOk ? dc[c] : 0.0f;
		d.hzAbs[c] = dcOk ? hzA[c] : 0.0f;
	}
	// VcApplyAir's haze colour is Horizon (absolute); opt-in hazeabs: its luminance in place of the in-scatter's
	d.hazeAbs = red( "hazeabs" ) ? lum( d.hzAbs ) : 0.0f;
	// w's sign is red noan; its size picks the sun march: 2 = Wave 317's Fusion steps (VcLightDepths: 30 m doubling, the
	// cone, reach 0.03 (2^n - 1) km), 1 = the 282I quadratic taps over cvLightKm (red fuslight); 3 = the Fusion steps
	// with Wave 317f's coarser noise mip on the steps past the third (Fusion gVcLightLod; red nolightlod = 2); 4 = that
	// and Wave 317i: those far steps skip the detail erosion as Fusion's do (VcSigma detail = i < iLightDetail; red
	// nodetailskip = 3)
	d.fusDeck[3] = ( red( "noan" ) ? -1.0f : 1.0f ) * ( red( "fuslight" ) ? 1.0f : red( "nolightlod" ) ? 2.0f : red( "nodetailskip" ) ? 3.0f : 4.0f );
	d.deckHaze = ( d.fus[0] > 0.5f && !red( "nohaze" ) ) ? d.deckHz[3] : 0.0f;	// VcApplyAir's ta under the closing deck
}

/* Fusion's glowing deck (radstorm glow 0.5, blast zone 0.7; VolumetricClouds.h ResolveLight, VolumetricCloudsModel.h
 * GlowAmbient). Fusion lights such a deck with the engine's own colours: keepEngineTint = clamp(2 glow) drops the clear
 * air's tint from the sun, which is then the weather's Sunlight row (^2.2), and the engine ambient (gamma) moves toward the
 * weather's tint (Fog Near + Fog Far + Sky Upper) at a luminance no lower than 0.45, by glow, before its ^2.2. Our light
 * is physical and in scene units, so units are not grafted: the key keeps its luminance and takes the Sunlight row's
 * chroma by keepEngineTint (cvGlow, in the shader); the ambient keeps its luminance x Fusion's own luminance gain (a
 * ratio, glowed over unglowed engine ambient, at most 16) and takes the glowed ambient's chroma. Before deckClosing,
 * so the deck terms see it. Red noglow: none (the march as before, byte for byte). */
void glowDeck( CvRedo & d )
{
	auto lum = []( const float v[3] ) { return 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2]; };
	d.glow[0] = d.glow[1] = d.glow[2] = 1.0f;
	d.glow[3] = 0.0f;
	d.glowW = 0.0f;
	d.glowGain = 1.0f;
	float sunG[3], ambG[3], tintG[3], glow = 0.0f;
	if ( red( "noglow" ) || !wwLookdevGlowRows( sunG, ambG, tintG, glow ) )
		return;
	glow = std::clamp( glow, 0.0f, 1.0f );
	d.glowW = glow;
	float sunL[3];
	for ( int c = 0; c < 3; c++ )
		sunL[c] = std::pow( sunG[c], 2.2f );
	const float ls = lum( sunL );
	if ( ls > 1e-6f ) {
		for ( int c = 0; c < 3; c++ )
			d.glow[c] = std::min( sunL[c] / ls, 8.0f );
		d.glow[3] = std::clamp( 2.0f * glow, 0.0f, 1.0f );
	}
	const float lt = lum( tintG );
	if ( !( lt > 1e-4f ) )
		return;
	float a0[3], a1[3];
	const float target = std::max( lum( ambG ), 0.45f );	// Fusion kGlowLuma
	for ( int c = 0; c < 3; c++ ) {
		a0[c] = std::pow( ambG[c], 2.2f );
		a1[c] = std::pow( std::max( ambG[c] + ( tintG[c] / lt * target - ambG[c] ) * glow, 0.0f ), 2.2f );
	}
	const float l0 = lum( a0 ), l1 = lum( a1 );
	if ( !( l1 > 1e-6f ) )
		return;
	d.glowGain = l0 > 1e-6f ? std::clamp( l1 / l0, 1.0f, 16.0f ) : 1.0f;
	const float L = lum( d.amb ) * d.glowGain;
	for ( int c = 0; c < 3; c++ )
		d.amb[c] = L * a1[c] / l1;
}

struct CvMarchFields
{
	const WwVkPresent::FxField *cvCal, *baseKm, *topKm, *density, *coverage, *sheet, *mapRect, *windKm;
	const WwVkPresent::FxField *viewSize, *camR, *sunW, *moonW, *sunK, *moonK, *keyW, *keyK;
	const WwVkPresent::FxField *cam, *proj, *camKm, *histSize, *stride, *phase, *steps, *taps, *octaves, *lightKm;
	const WwVkPresent::FxField *blueSlice, *phasePrm, *ice, *shaft, *amb, *ambOn, *apOn, *deckAp;
	const WwVkPresent::FxField *frame, *maxKm, *slab, *probe, *msOn, *msG, *waterK, *topOn, *ambDark;
	const WwVkPresent::FxField *tint, *albedoD, *sceneZ, *knee, *powder, *deckHz, *deckL, *fus, *fusDn, *fusDeck, *glow;
	const WwVkPresent::FxField *atRay, *atMieS, *atMieE, *atHaze, *atOzone, *atG, *atHazeAlbedo, *atHazeSpec, *atMsOld;
	const WwVkPresent::FxField *restE1, *restE2, *restR, *restP;	// RestTau
	const WwVkPresent::FxField *fusLayer, *fusLayerType, *fusLayerOn, *fusWind01, *fusWind2, *fusWindDir01, *fusWindDir2;
	const WwVkPresent::FxField *fusDrift2, *fusMain0, *fusMain1, *fusLow0, *fusMid0, *fusMid1, *fusMid2, *fusShape0;
	const WwVkPresent::FxField *trace0, *trace2;

	static CvMarchFields build( const WwVkPresent::FxField * tab, int n )
	{
		auto F = [&]( const char * nm ) { return CvFastPack::findField( tab, n, nm ); };
		return {
			F( "cvCal" ), F( "cvBands.baseKm" ), F( "cvBands.topKm" ), F( "cvBands.density" ), F( "cvBands.coverage" ),
			F( "cvBands.sheet" ), F( "cvBands.mapRect" ), F( "cvBands.windKm" ),
			F( "cvViewSize" ), F( "cvCamR" ), F( "cvSunW" ), F( "cvMoonW" ), F( "cvSunK" ), F( "cvMoonK" ), F( "cvKeyW" ), F( "cvKeyK" ),
			F( "cvCam" ), F( "cvProj" ), F( "cvCamKm" ), F( "cvHistSize" ), F( "cvStride" ), F( "cvPhase" ),
			F( "cvSteps" ), F( "cvTaps" ), F( "cvOctaves" ), F( "cvLightKm" ),
			F( "cvBlueSlice" ), F( "cvPhasePrm" ), F( "cvIce" ), F( "cvShaft" ), F( "cvAmb" ), F( "cvAmbOn" ), F( "cvApOn" ), F( "cvDeckAp" ),
			F( "cvFrame" ), F( "cvMaxKm" ), F( "cvSlab" ), F( "cvProbe" ), F( "cvMsOn" ), F( "cvMsG" ), F( "cvWaterK" ), F( "cvTopOn" ), F( "cvAmbDark" ),
			F( "cvTint" ), F( "cvAlbedoD" ), F( "cvSceneZ" ), F( "cvKnee" ), F( "cvPowder" ), F( "cvDeckHz" ), F( "cvDeckL" ), F( "cvFus" ), F( "cvFusDn" ), F( "cvFusDeck" ), F( "cvGlow" ),
			F( "atRay" ), F( "atMieS" ), F( "atMieE" ), F( "atHaze" ), F( "atOzone" ), F( "atG" ), F( "atHazeAlbedo" ), F( "atHazeSpec" ), F( "atMsOld" ),
			F( "cvRestE1" ), F( "cvRestE2" ), F( "cvRestR" ), F( "cvRestP" ),
			F( "cvFusLayer" ), F( "cvFusLayerType" ), F( "cvFusLayerOn" ), F( "cvFusWind01" ), F( "cvFusWind2" ), F( "cvFusWindDir01" ), F( "cvFusWindDir2" ),
			F( "cvFusDrift2" ), F( "cvFusMain0" ), F( "cvFusMain1" ), F( "cvFusLow0" ), F( "cvFusMid0" ), F( "cvFusMid1" ), F( "cvFusMid2" ), F( "cvFusShape0" ),
			F( "cvTrace0" ), F( "cvTrace2" )
		};
	}
	static const CvMarchFields & get( bool accum )
	{
		static const CvMarchFields f0 = build( WwVkPresent::kT_march, int( std::size( WwVkPresent::kT_march ) ) );
		static const CvMarchFields f1 = build( WwVkPresent::kT_march_a, int( std::size( WwVkPresent::kT_march_a ) ) );
		return accum ? f1 : f0;
	}
};

struct CvResolveFields
{
	const WwVkPresent::FxField *histSize, *stride, *phase, *cam, *proj, *camKm;
	const WwVkPresent::FxField *prevCam, *prevProj, *prevCamKm, *histOn, *reproj, *moveClamp;
	const WwVkPresent::FxField *accAlpha, *accClamp, *accReset, *accResetSd, *histAge, *ageK, *litReset, *litFloor;
	const WwVkPresent::FxField *rec0, *recSceneZ, *recDrift01, *recDrift2, *recLayer;

	static CvResolveFields build( const WwVkPresent::FxField * tab, int n )
	{
		auto F = [&]( const char * nm ) { return CvFastPack::findField( tab, n, nm ); };
		return {
			F( "cvHistSize" ), F( "cvStride" ), F( "cvPhase" ), F( "cvCam" ), F( "cvProj" ), F( "cvCamKm" ),
			F( "cvPrevCam" ), F( "cvPrevProj" ), F( "cvPrevCamKm" ), F( "cvHistOn" ), F( "cvReproj" ), F( "cvMoveClamp" ),
			F( "cvAccAlpha" ), F( "cvAccClamp" ), F( "cvAccReset" ), F( "cvAccResetSd" ), F( "cvHistAge" ), F( "cvAgeK" ), F( "cvLitReset" ), F( "cvLitFloor" ),
			F( "cvRec0" ), F( "cvRecSceneZ" ), F( "cvRecDrift01" ), F( "cvRecDrift2" ), F( "cvRecLayer" )
		};
	}
	static const CvResolveFields & get( bool accum )
	{
		static const CvResolveFields f0 = build( WwVkPresent::kT_resolve, int( std::size( WwVkPresent::kT_resolve ) ) );
		static const CvResolveFields f1 = build( WwVkPresent::kT_resolve_a, int( std::size( WwVkPresent::kT_resolve_a ) ) );
		return accum ? f1 : f0;
	}
};

struct CvFrontFields
{
	const WwVkPresent::FxField *rect, *exposure, *vt, *front, *sceneZ, *proj;
	const WwVkPresent::FxField *ltOn, *ltSrc, *ltPrm, *ltCol, *cam, *camKm;
	const WwVkPresent::FxField *ci[6];	// Wave 280B: cvCi0, cvCi1, cvCi2, cvCiE, cvCiL, cvCiTz

	static const CvFrontFields & get()
	{
		static const CvFrontFields f = []() {
			auto F = [&]( const char * nm ) {
				return CvFastPack::findField( WwVkPresent::kT_cloudfront, int( std::size( WwVkPresent::kT_cloudfront ) ), nm );
			};
			return CvFrontFields {
				F( "cvRect" ), F( "sceneExposure" ), F( "viewTransform" ), F( "cvFront" ), F( "cvSceneZ" ), F( "cvProj" ),
				F( "cvLtOn" ), F( "cvLtSrc" ), F( "cvLtPrm" ), F( "cvLtCol" ), F( "cvCam" ), F( "cvCamKm" ),
				{ F( "cvCi0" ), F( "cvCi1" ), F( "cvCi2" ), F( "cvCiE" ), F( "cvCiL" ), F( "cvCiTz" ) }
			};
		}();
		return f;
	}
};

/* RestTau: Fusion Shaders' column-profile map (VolumetricCloudsShadowMapCS.hlsl BuildMap, VolumetricCloudsShadowMap.h
 * RecordPoints), drawn through the cloud shadow's own pass (cloud_shadowmap_ps csMode 4) over the march's own density
 * (the same noise, calibration and wind), one line per texel toward the key light. The march reads it as the rest of the
 * sun path past its sun steps (cvRestTau), where the old estimate was the last step's density over the rest of the
 * slant. Out: cvRestE1, cvRestE2, cvRestR, cvRestP (16 floats); false = off (red norest, no Fusion source, no shared
 * noise, the pass refused): the march keeps the old estimate. */
bool restTauBuild( CvGpu & g, const CvRedo & d, const WwCloudMap & m, const float cal[2 * V::kCalN], std::uintptr_t shapeK,
	std::uintptr_t detailK, std::uintptr_t mapK, float out[16] )
{
	namespace M = WwCloudShadowMath;
	std::fill( out, out + 16, 0.0f );
	if ( red( "norest" ) || d.fus[0] < 0.5f || !shapeK || !detailK )
		return false;
	// the live ranges, merged, highest first (bungo1 3 layers when enabled, else legacy Low+Mid bands)
	float rg[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
	int nr = 0;
	if ( d.bungo1.shape0[0] > 0.5f ) {
		float raw[3][2];
		int nraw = 0;
		for ( int l = 2; l >= 0; l-- ) {
			if ( d.bungo1.layerOn[l] < 0.5f || d.bungo1.layer[l][2] <= 0.0f || d.bungo1.layer[l][3] <= 0.0f )
				continue;
			const float bKm = d.bungo1.layer[l][0] * 0.001f;
			const float tKm = ( d.bungo1.layer[l][1] + ( l == 1 && d.bungo1.low0[3] > 0.5f ? d.bungo1.low0[2] : 0.0f ) ) * 0.001f;
			if ( tKm > bKm ) {
				raw[nraw][0] = bKm;
				raw[nraw][1] = tKm;
				nraw++;
			}
		}
		// sort highest top first and merge overlapping into <= 2 ranges
		for ( int i = 0; i < nraw; i++ )
			for ( int j = i + 1; j < nraw; j++ )
				if ( raw[j][1] > raw[i][1] )
					std::swap( raw[i], raw[j] );
		for ( int i = 0; i < nraw; i++ ) {
			if ( nr > 0 && raw[i][1] >= rg[nr - 1][0] ) {
				rg[nr - 1][0] = std::min( rg[nr - 1][0], raw[i][0] );
			} else if ( nr < 2 ) {
				rg[nr][0] = raw[i][0];
				rg[nr][1] = raw[i][1];
				nr++;
			} else {
				rg[1][0] = std::min( rg[1][0], raw[i][0] );
			}
		}
	} else {
		for ( int b = 1; b >= 0; b-- ) {
			if ( d.b.density[b] <= 0.0f || d.b.topKm[b] <= d.b.baseKm[b] )
				continue;
			rg[nr][0] = d.b.baseKm[b];
			rg[nr][1] = d.b.topKm[b];
			nr++;
		}
		if ( nr == 2 && rg[1][1] > rg[0][1] )
			std::swap( rg[0], rg[1] );
		if ( nr == 2 && rg[1][1] >= rg[0][0] ) {	// overlapping: one range
			rg[0][0] = std::min( rg[0][0], rg[1][0] );
			rg[1][0] = rg[1][1] = 0.0f;
			nr = 1;
		}
	}
	if ( nr == 0 )
		return false;
	float H = 0.0f;
	for ( int i = 0; i < nr; i++ )
		H += rg[i][1] - rg[i][0];
	const float s1 = nr == 1 ? 0.5f * H : rg[0][1] - rg[0][0];
	const float s2 = nr == 1 ? 0.75f * H : s1 + 0.5f * ( rg[1][1] - rg[1][0] );
	// the map: kRestN texels over twice the march's reach, centred on the eye's key line (snapped, cloudshadowmath.h)
	constexpr int kRestN = 256;
	const Preset & pr = preset( d.tier );
	const M::Basis lb = M::basis( d.keyW, false );
	const double eyeKm[3] = { d.cam.km[0], d.cam.km[1], d.cam.km[2] };
	const M::Fit lf = M::fit( eyeKm, 2.0 * double( pr.maxKm ), kRestN, lb );
	if ( !g.restKey )
		g.restKey = reinterpret_cast<std::uintptr_t>( new char );
	std::string why;
	if ( !g.restMade || !WwVkPresent::sharedTargetIs( g.restKey, 0 ) ) {
		if ( !WwVkPresent::sharedTargetNative( g.restKey, 0, kRestN, kRestN, 1, 0x881Au /* GL_RGBA16F */, why, 1 ) ) {
			g.restWhy = why;
			return false;
		}
		g.restMade = true;
	}
	WwVkPresent::CloudShadowRun t;
	t.n = kRestN;
	t.row0 = 0;
	t.rows = kRestN;
	t.key = g.restKey;
	t.tex[0].type = 1;
	t.tex[0].shared = shapeK;
	t.tex[0].sampler = WwVkPresent::kFxMipRepeat;
	t.tex[1].type = 1;
	t.tex[1].shared = detailK;
	t.tex[1].sampler = WwVkPresent::kFxMipRepeat;
	t.tex[2].type = 0;
	t.tex[2].shared = mapK;
	t.tex[2].sampler = WwVkPresent::kFxLinearClamp;
	if ( d.bungo1.shape0[0] > 0.5f ) {
		const std::uintptr_t kN = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
		const std::uintptr_t fk[5] = { g.fusMap.shared ? kN + 3 : 0, g.disp.shared ? kN + 4 : 0,
			g.heightLut.shared ? kN + 5 : 0, g.evo.shared ? kN + 6 : 0, g.dev.shared ? kN + 7 : 0 };
		const int fs[5] = { WwVkPresent::kFxLinearRepeat, WwVkPresent::kFxLinearRepeat,
			WwVkPresent::kFxLinearClamp, WwVkPresent::kFxLinearRepeat, WwVkPresent::kFxLinearRepeat };
		for ( int i = 0; i < 5; i++ ) {
			t.fusTex[i].type = 0;
			t.fusTex[i].shared = fk[i];
			t.fusTex[i].sampler = fs[i];
		}
	}
	WwVkPresent::FxNativePack pk( WwVkPresent::kT_cloudshadow, int( std::size( WwVkPresent::kT_cloudshadow ) ), t.loose, sizeof( t.loose ) );
	for ( int i = 0; i < 2 * V::kCalN; i++ )
		pk.setF( "cvCal", cal[i], i );
	pk.setFv( "cvBands.baseKm", d.b.baseKm, 3 );
	pk.setFv( "cvBands.topKm", d.b.topKm, 3 );
	pk.setFv( "cvBands.density", d.b.density, 3 );
	pk.setFv( "cvBands.coverage", d.b.coverage, 3 );
	pk.setF( "cvBands.sheet", d.b.sheet );
	pk.setFv( "cvBands.mapRect", d.b.rect, 4 );
	const float wind[3] = { V::windKm( d.secs ), 0.0f, WwCloudRecx14::evolveKm( d.secs, m.recx14.evolutionMin ) };
	pk.setFv( "cvBands.windKm", wind, 3 );
	const float e1[3] = { float( lb.e1[0] ), float( lb.e1[1] ), float( lb.e1[2] ) };
	const float e2[3] = { float( lb.e2[0] ), float( lb.e2[1] ), float( lb.e2[2] ) };
	const float sv[3] = { float( lb.s[0] ), float( lb.s[1] ), float( lb.s[2] ) };
	const float fitV[4] = { float( lf.a0 ), float( lf.b0 ), float( lf.extentKm ), float( lf.texelKm() ) };
	const float szV[2] = { float( kRestN ), float( kRestN ) };
	const float fsV[3] = { s1, s2, H };
	const float rangesV[4] = { rg[0][0], rg[0][1], rg[1][0], rg[1][1] };
	pk.setFv( "csE1", e1, 3 );
	pk.setFv( "csE2", e2, 3 );
	pk.setFv( "csS", sv, 3 );
	pk.setFv( "csFit", fitV, 4 );
	pk.setFv( "csSize", szV, 2 );
	pk.setI( "csMode", 4 );
	pk.setI( "csSteps", 0 );
	pk.setFv( "csFs", fsV, 3 );
	pk.setI( "csSheetN", 0 );
	pk.setFv( "csSheetP", rangesV, 4 );
	pk.setF( "csUnitKm", float( kUnitKm ) );
	for ( int i = 0; i < 3; i++ )
		pk.setFv( "cvFusLayer", d.bungo1.layer[i], 4, i );
	pk.setFv( "cvFusLayerType", d.bungo1.layerType, 4 );
	pk.setFv( "cvFusLayerOn", d.bungo1.layerOn, 4 );
	pk.setFv( "cvFusWind01", d.bungo1.wind01, 4 );
	pk.setFv( "cvFusWind2", d.bungo1.wind2, 4 );
	pk.setFv( "cvFusWindDir01", d.bungo1.windDir01, 4 );
	pk.setFv( "cvFusWindDir2", d.bungo1.windDir2, 4 );
	pk.setFv( "cvFusDrift2", d.bungo1.drift2, 4 );
	pk.setFv( "cvFusMain0", d.bungo1.main0, 4 );
	pk.setFv( "cvFusMain1", d.bungo1.main1, 4 );
	pk.setFv( "cvFusLow0", d.bungo1.low0, 4 );
	pk.setFv( "cvFusMid0", d.bungo1.mid0, 4 );
	pk.setFv( "cvFusMid1", d.bungo1.mid1, 4 );
	pk.setFv( "cvFusMid2", d.bungo1.mid2, 4 );
	pk.setFv( "cvFusShape0", d.bungo1.shape0, 4 );
	if ( !WwVkPresent::cloudShadowRun( t, why ) ) {
		g.restWhy = why;
		return false;
	}
	g.restWhy.clear();
	g.restBuilds++;
	out[0] = e1[0], out[1] = e1[1], out[2] = e1[2], out[3] = fitV[0];
	out[4] = e2[0], out[5] = e2[1], out[6] = e2[2], out[7] = fitV[1];
	for ( int i = 0; i < 4; i++ )
		out[8 + i] = rangesV[i];
	out[12] = fitV[2], out[13] = s1, out[14] = s2, out[15] = red( "norestup" ) ? -H : H;	// Wave 317j: the sign = no tauUp rest
	return true;
}

bool runCloudNative( CvGpu & g, const CvRedo & d, const WwAtmoFrame & f, const WwCloudMap & m, std::uintptr_t sceneDepthKey )
{
	WwVkPresent::CloudRun t;
	t.accum = d.accum;
	t.fly = false;
	t.mw = d.mw;
	t.mh = d.mh;
	t.hw = d.hw;
	t.hh = d.hh;
	t.cur = d.cur;
	t.marchKey = g.march.key;
	t.histKey[0] = g.hist[0].key;
	t.histKey[1] = g.hist[1].key;

	const WwAtmoNativeKeys ak = wwAtmoNativeKeys();
	const std::uintptr_t mapK = d.b.mapBound ? wwCloudMapNativeKey() : 0;
	const std::uintptr_t kNoise = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
	const std::uintptr_t shapeK = g.shape.shared ? kNoise : 0;
	const std::uintptr_t detailK = g.detail.shared ? ( kNoise + 1 ) : 0;
	auto setTex = []( WwVkPresent::FxTex & x, std::uintptr_t key, int type, int sampler ) {
		x = WwVkPresent::FxTex();
		x.type = type;
		x.shared = key;
		x.sampler = sampler;
	};
	if ( d.accum ) {
		setTex( t.tex[0], mapK, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[1], shapeK, 1, WwVkPresent::kFxMipRepeat );
		setTex( t.tex[2], detailK, 1, WwVkPresent::kFxMipRepeat );
		setTex( t.tex[3], g.blueKey, 0, WwVkPresent::kFxNearestClamp );
		setTex( t.tex[4], ak.sunViewKey, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[5], ak.moonViewKey, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[6], sceneDepthKey, 0, WwVkPresent::kFxNearestClamp );
		setTex( t.tex[7], ak.transKey, 0, WwVkPresent::kFxLinearClamp );
	} else {
		setTex( t.tex[0], mapK, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[1], shapeK, 1, WwVkPresent::kFxMipRepeat );
		setTex( t.tex[2], detailK, 1, WwVkPresent::kFxMipRepeat );
		setTex( t.tex[3], ak.sunViewKey, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[4], ak.moonViewKey, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[5], sceneDepthKey, 0, WwVkPresent::kFxNearestClamp );
		setTex( t.tex[6], ak.transKey, 0, WwVkPresent::kFxLinearClamp );
	}

	const Preset & pr = preset( d.tier );
	const bool noOct = red( "nooctaves" ), noMs = noOct || red( "noms" );
	const V::Droplet drop = V::dropletParams( m.recx14.dropletUm > 0.0f ? m.recx14.dropletUm : V::kDropletUm );
	float cal[2 * V::kCalN];
	calibrated( g, d.b, cal );
	ensureEvoDevNative( g, d.bungo1 );
	float rest[16];
	const bool restOn = restTauBuild( g, d, m, cal, shapeK, detailK, mapK, rest );
	const int restSlot = d.accum ? 8 : 7;
	setTex( t.tex[restSlot], restOn ? g.restKey : 0, 0, WwVkPresent::kFxLinearClamp );
	if ( d.bungo1.shape0[0] > 0.5f ) {
		setTex( t.tex[restSlot + 1], g.fusMap.shared ? kNoise + 3 : 0, 0, WwVkPresent::kFxLinearRepeat );
		setTex( t.tex[restSlot + 2], g.disp.shared ? kNoise + 4 : 0, 0, WwVkPresent::kFxLinearRepeat );
		setTex( t.tex[restSlot + 3], g.heightLut.shared ? kNoise + 5 : 0, 0, WwVkPresent::kFxLinearClamp );
		setTex( t.tex[restSlot + 4], g.evo.shared ? kNoise + 6 : 0, 0, WwVkPresent::kFxLinearRepeat );
		setTex( t.tex[restSlot + 5], g.dev.shared ? kNoise + 7 : 0, 0, WwVkPresent::kFxLinearRepeat );
	}
	setTex( t.tex[restSlot + 6], d.histOn ? ( g.hist[d.prev].key + 1 ) : 0, 0, WwVkPresent::kFxNearestClamp );
	setTex( t.resolveScene, sceneDepthKey, 0, WwVkPresent::kFxNearestClamp );
	{	// one line a change: whether the march reads the column profile, and over what
		static std::string lastRest;
		char rb[256];
		if ( restOn )
			std::snprintf( rb, sizeof( rb ), "cloudvol: resttau on, map %.0f km, ranges %.2f..%.2f + %.2f..%.2f km, s1 %.2f s2 %.2f H %.2f",
				rest[12], rest[8], rest[9], rest[10], rest[11], rest[13], rest[14], rest[15] );
		else
			std::snprintf( rb, sizeof( rb ), "cloudvol: resttau off (%s)", red( "norest" ) ? "red norest" : d.fus[0] < 0.5f ? "no Fusion source"
				: !shapeK || !detailK ? "the noise is not shared" : !g.restWhy.empty() ? g.restWhy.c_str() : "no live band" );
		if ( lastRest != rb ) {
			lastRest = rb;
			std::fprintf( stderr, "%s\n", rb );
		}
	}

	std::memset( t.march, 0, sizeof( t.march ) );
	const CvMarchFields & mf = CvMarchFields::get( d.accum );
	const CvFastPack mp { t.march, int( sizeof( t.march ) ) };
	mp.fvArr( mf.cvCal, cal, 1, 2 * V::kCalN );
	mp.f3( mf.baseKm, d.b.baseKm[0], d.b.baseKm[1], d.b.baseKm[2] );
	mp.f3( mf.topKm, d.b.topKm[0], d.b.topKm[1], d.b.topKm[2] );
	mp.f3( mf.density, d.b.density[0], d.b.density[1], d.b.density[2] );
	mp.f3( mf.coverage, d.b.coverage[0], d.b.coverage[1], d.b.coverage[2] );
	mp.f1( mf.sheet, d.b.sheet );
	mp.f4( mf.mapRect, d.b.rect[0], d.b.rect[1], d.b.rect[2], d.b.rect[3] );
	mp.f3( mf.windKm, V::windKm( d.secs ), 0.0f, WwCloudRecx14::evolveKm( d.secs, m.recx14.evolutionMin ) );
	mp.f2( mf.viewSize, float( f.viewW ), float( f.viewH ) );
	mp.f1( mf.camR, f.camR );
	mp.f3( mf.sunW, f.sunW[0], f.sunW[1], f.sunW[2] );
	mp.f3( mf.moonW, f.moonW[0], f.moonW[1], f.moonW[2] );
	mp.f1( mf.sunK, f.sunK );
	mp.f1( mf.moonK, f.moonKey );
	mp.f3( mf.keyW, d.keyW[0], d.keyW[1], d.keyW[2] );
	mp.f1( mf.keyK, d.keyK );
	mp.m3( mf.cam, d.cam.m );
	mp.f4( mf.proj, d.cam.proj[0], d.cam.proj[1], d.cam.proj[2], d.cam.proj[3] );
	mp.f3( mf.camKm, d.cam.km[0], d.cam.km[1], d.cam.km[2] );
	mp.f2( mf.histSize, float( d.hw ), float( d.hh ) );
	mp.f1( mf.stride, float( d.stride ) );
	mp.f2( mf.phase, d.phase[0], d.phase[1] );
	mp.i1( mf.steps, V::marchSteps( d.tier, pr.steps, d.moreSteps, d.ultraSteps ) );
	mp.i1( mf.taps, pr.taps );
	mp.i1( mf.octaves, noOct ? 1 : 4 );
	mp.f1( mf.lightKm, pr.lightKm );
	if ( d.accum )
		mp.i1( mf.blueSlice, g.blueKey && !red( "ign" ) ? d.blueSlice : -1 );
	mp.f4( mf.phasePrm, drop.gHg, drop.gD, drop.alpha, drop.wD );
	mp.f3( mf.ice, m.band[0].ice, m.band[1].ice, m.band[2].ice );
	mp.f4( mf.shaft, m.recx14.shaftSigma / V::kSigma, m.recx14.shaftZ * kUnitKm, m.recx14.virga ? 1.0f : 0.0f, 0.0f );
	mp.f3( mf.amb, d.amb[0], d.amb[1], d.amb[2] );
	mp.f1( mf.ambOn, 1.0f );
	mp.f1( mf.apOn, red( "noap" ) ? 0.0f : 1.0f );	// Wave 282H: red noap, no air in front of the clouds
	mp.f4( mf.deckAp, d.deckAp[0], d.deckAp[1], d.deckAp[2], d.deckAp[3] );
	mp.f4( mf.deckHz, d.deckHz[0], d.deckHz[1], d.deckHz[2], d.deckHz[3] );	// Wave 282H
	mp.f4( mf.deckL, d.deckL, d.deckHaze, d.hazeAbs, 0.0f );
	mp.f4( mf.fus, d.fus[0], d.fus[1], d.fus[2], d.fus[3] );	// Wave 282I
	mp.f4( mf.fusDn, d.fusDn[0], d.fusDn[1], d.fusDn[2], d.fusDn[3] );
	mp.f4( mf.fusDeck, d.fusDeck[0], d.fusDeck[1], d.fusDeck[2], d.fusDeck[3] );
	mp.f4( mf.glow, d.glow[0], d.glow[1], d.glow[2], d.glow[3] );	// Fusion's glowing deck (glowDeck)
	mp.f4( mf.restE1, rest[0], rest[1], rest[2], rest[3] );	// RestTau (cvRestP.x 0 = off: the old estimate)
	mp.f4( mf.restE2, rest[4], rest[5], rest[6], rest[7] );
	mp.f4( mf.restR, rest[8], rest[9], rest[10], rest[11] );
	mp.f4( mf.restP, rest[12], rest[13], rest[14], rest[15] );
	{
		float layFlat[12];
		for ( int i = 0; i < 3; i++ )
			for ( int c = 0; c < 4; c++ )
				layFlat[i * 4 + c] = d.bungo1.layer[i][c];
		mp.fvArr( mf.fusLayer, layFlat, 4, 3 );
		mp.f4( mf.fusLayerType, d.bungo1.layerType[0], d.bungo1.layerType[1], d.bungo1.layerType[2], d.bungo1.layerType[3] );
		mp.f4( mf.fusLayerOn, d.bungo1.layerOn[0], d.bungo1.layerOn[1], d.bungo1.layerOn[2], d.bungo1.layerOn[3] );
		mp.f4( mf.fusWind01, d.bungo1.wind01[0], d.bungo1.wind01[1], d.bungo1.wind01[2], d.bungo1.wind01[3] );
		mp.f4( mf.fusWind2, d.bungo1.wind2[0], d.bungo1.wind2[1], d.bungo1.wind2[2], d.bungo1.wind2[3] );
		mp.f4( mf.fusWindDir01, d.bungo1.windDir01[0], d.bungo1.windDir01[1], d.bungo1.windDir01[2], d.bungo1.windDir01[3] );
		mp.f4( mf.fusWindDir2, d.bungo1.windDir2[0], d.bungo1.windDir2[1], d.bungo1.windDir2[2], d.bungo1.windDir2[3] );
		mp.f4( mf.fusDrift2, d.bungo1.drift2[0], d.bungo1.drift2[1], d.bungo1.drift2[2], d.bungo1.drift2[3] );
		mp.f4( mf.fusMain0, d.bungo1.main0[0], d.bungo1.main0[1], d.bungo1.main0[2], d.bungo1.main0[3] );
		mp.f4( mf.fusMain1, d.bungo1.main1[0], d.bungo1.main1[1], d.bungo1.main1[2], d.bungo1.main1[3] );
		mp.f4( mf.fusLow0, d.bungo1.low0[0], d.bungo1.low0[1], d.bungo1.low0[2], d.bungo1.low0[3] );
		mp.f4( mf.fusMid0, d.bungo1.mid0[0], d.bungo1.mid0[1], d.bungo1.mid0[2], d.bungo1.mid0[3] );
		mp.f4( mf.fusMid1, d.bungo1.mid1[0], d.bungo1.mid1[1], d.bungo1.mid1[2], d.bungo1.mid1[3] );
		mp.f4( mf.fusMid2, d.bungo1.mid2[0], d.bungo1.mid2[1], d.bungo1.mid2[2], d.bungo1.mid2[3] );
		mp.f4( mf.fusShape0, d.bungo1.shape0[0], d.bungo1.shape0[1], d.bungo1.shape0[2], d.bungo1.shape0[3] );
		mp.f4( mf.trace0, float( d.hw ), float( d.hh ), float( d.stride ), float( d.traceFrame & 0xFFFFu ) );
		mp.f4( mf.trace2, d.recOn ? 1.0f : 0.0f, ( d.still || !d.histOn ) ? 1.0f : 0.0f, float( d.mw ), float( d.mh ) );
	}
	mp.f1( mf.frame, d.frameNo );
	mp.f1( mf.maxKm, pr.maxKm );
	mp.f1( mf.slab, 0.0f );
	mp.i1( mf.probe, 0 );
	mp.f1( mf.msOn, noMs ? 0.0f : 1.0f );
	mp.f1( mf.msG, V::msMeanCosine( drop ) );
	float wk[3] = { 0.0f, 0.0f, 0.0f };
	if ( !red( "nowater" ) )
		V::waterAbsorbK( m.recx14.dropletUm > 0.0f ? m.recx14.dropletUm : V::kDropletUm, V::msMeanCosine( drop ), wk );
	mp.f3( mf.waterK, wk[0], wk[1], wk[2] );
	mp.f1( mf.topOn, red( "notop" ) ? 0.0f : d.topColumn ? 2.0f : 1.0f );
	mp.f1( mf.ambDark, d.ambDark && !red( "flatamb" ) ? 1.0f : 0.0f );
	// Wave 282A: Fusion's cloud tone knee (VcSource step 7, spec start value 1.6): a sample's light past 1.6 x the sky's
	// light at the clouds (cvAmb) is compressed logarithmically; red notone = off
	mp.f1( mf.knee, red( "notone" ) ? 0.0f : 1.6f );
	// Wave 282C: Fusion's powder (VcSource, Light1.z = 0.2, Schneider & Vos 2015) on the single scatter: thin sun-ward
	// edges darken by up to the weight; red nopowder = off
	mp.f1( mf.powder, red( "nopowder" ) ? 0.0f : 0.2f );
	float tintArr[9] = {
		d.b.tint[0][0], d.b.tint[0][1], d.b.tint[0][2],
		d.b.tint[1][0], d.b.tint[1][1], d.b.tint[1][2],
		d.b.tint[2][0], d.b.tint[2][1], d.b.tint[2][2] };
	mp.fvArr( mf.tint, tintArr, 3, 3 );
	{
		const float * ca = WwAtmoMath::hazeOptics().cloudAlbedo;
		const bool grey = red( "greyalbedo" );
		mp.f3( mf.albedoD, grey ? 0.0f : ca[0] - 0.99f, grey ? 0.0f : ca[1] - 0.99f, grey ? 0.0f : ca[2] - 0.99f );
	}
	mp.f4( mf.sceneZ, g.sceneZ[0], g.sceneZ[1], g.sceneZ[2], sceneDepthKey ? 1.0f : 0.0f );
	{
		const float * ray = WwAtmoMath::rayK(), * oz = WwAtmoMath::ozoneK();
		const WwAtmoMath::HazeOptics & ho = WwAtmoMath::hazeOptics();
		mp.f3( mf.atRay, ray[0], ray[1], ray[2] );
		mp.f1( mf.atMieS, WwAtmoMath::kMieS );
		mp.f1( mf.atMieE, WwAtmoMath::kMieE );
		mp.f3( mf.atHaze, f.haze[0], f.haze[1], f.haze[2] );
		mp.f3( mf.atOzone, oz[0], oz[1], oz[2] );
		mp.f1( mf.atG, ho.g );
		mp.f3( mf.atHazeAlbedo, ho.albedo[0], ho.albedo[1], ho.albedo[2] );
		mp.f3( mf.atHazeSpec, ho.spec[0], ho.spec[1], ho.spec[2] );
		mp.f1( mf.atMsOld, 0.0f );
	}

	std::memset( t.resolve, 0, sizeof( t.resolve ) );
	const CvResolveFields & rf = CvResolveFields::get( d.accum );
	const CvFastPack rp { t.resolve, int( sizeof( t.resolve ) ) };
	rp.f2( rf.histSize, float( d.hw ), float( d.hh ) );
	rp.f1( rf.stride, float( d.stride ) );
	rp.f2( rf.phase, d.phase[0], d.phase[1] );
	rp.m3( rf.cam, d.cam.m );
	rp.f4( rf.proj, d.cam.proj[0], d.cam.proj[1], d.cam.proj[2], d.cam.proj[3] );
	rp.f3( rf.camKm, d.cam.km[0], d.cam.km[1], d.cam.km[2] );
	rp.m3( rf.prevCam, d.prevCam );
	rp.f4( rf.prevProj, d.prevProj[0], d.prevProj[1], d.prevProj[2], d.prevProj[3] );
	rp.f3( rf.prevCamKm, d.prevKm[0], d.prevKm[1], d.prevKm[2] );
	rp.f1( rf.histOn, d.histOn ? 1.0f : 0.0f );
	rp.f1( rf.reproj, red( "noreproj" ) ? 0.0f : 1.0f );
	rp.f1( rf.moveClamp, d.moveClamp ? 1.0f : 0.0f );
	if ( d.accum ) {
		rp.f1( rf.accAlpha, red( "noaccum" ) ? 1.0f : d.accAlpha );
		rp.f1( rf.accClamp, red( "noclamp" ) ? 0.0f : 1.0f );
		rp.f1( rf.accReset, d.changeClamp ? V::kChangeReset : 0.0f );
		rp.f1( rf.accResetSd, V::kChangeResetSd );
		rp.f1( rf.histAge, d.histAge ? V::kHistAgeOld : 0.0f );
		rp.f1( rf.ageK, V::kAgeChangeK );
		rp.f1( rf.litReset, d.litClamp ? V::kLitReset : 0.0f );
		rp.f1( rf.litFloor, V::kLitFloor );
	}
	{
		const float pixAngle = ( d.cam.proj[1] > 1e-6f && d.hh > 0 ) ? ( 2.0f / ( d.cam.proj[1] * float( d.hh ) ) ) : 0.002f;
		rp.f4( rf.rec0, d.recOn ? 1.0f : 0.0f, float( d.stride ), pixAngle, 0.04f );
		rp.f4( rf.recSceneZ, g.sceneZ[0], g.sceneZ[1], g.sceneZ[2], sceneDepthKey ? 1.0f : 0.0f );
		rp.f4( rf.recDrift01, d.recDriftKm[0][0], d.recDriftKm[0][1], d.recDriftKm[1][0], d.recDriftKm[1][1] );
		rp.f4( rf.recDrift2, d.recDriftKm[2][0], d.recDriftKm[2][1], float( d.mw ), float( d.mh ) );
		float recLay[12] = {};
		for ( int i = 0; i < 3; i++ ) {
			const bool act = d.bungo1.shape0[0] > 0.5f
				? ( d.bungo1.layerOn[i] > 0.5f && d.bungo1.layer[i][2] > 0.0f && d.bungo1.layer[i][3] > 0.0f )
				: ( i < 2 && d.b.density[i] > 0.0f && d.b.topKm[i] > d.b.baseKm[i] );
			recLay[i * 4 + 0] = d.bungo1.shape0[0] > 0.5f ? ( d.bungo1.layer[i][0] * 0.001f ) : ( i < 2 ? d.b.baseKm[i] : 0.0f );
			recLay[i * 4 + 1] = d.bungo1.shape0[0] > 0.5f ? ( d.bungo1.layer[i][1] * 0.001f ) : ( i < 2 ? d.b.topKm[i] : 0.0f );
			recLay[i * 4 + 2] = act ? 1.0f : 0.0f;
			recLay[i * 4 + 3] = 0.0f;
		}
		rp.fvArr( rf.recLayer, recLay, 4, 3 );
	}

	{	// the march's bands and coverage tables, once a change (a sky that draws nothing says which input is empty)
		static std::string lastBands;
		char buf[1536];
		std::snprintf( buf, sizeof( buf ),
			"cloudvol: native bands low %.2f..%.2f km d %.2f cov %.3f | mid %.2f..%.2f km d %.2f cov %.3f | sheet %.3f"
			" | cal low @.25 %.3f @.5 %.3f @.95 %.3f @1 %.3f | deckAp on %.0f cover %.3f tKey %.3f tSky %.3f | amb %.3g,%.3g,%.3g keyK %.3g"
			" | deck closing %.2f hz %.2f,%.2f,%.2f under %.3g | low tint %.2f,%.2f,%.2f"
			" | fusion src %.0f buried %.2f deckms %.2f tauM %.3g dn %.3g,%.3g,%.3g deckC %.3g,%.3g,%.3g deckAbs %.3g,%.3g,%.3g hzAbs %.3g,%.3g,%.3g deckLum %.3g | glow %.2f key %.2f,%.2f,%.2f keep %.2f gain %.3g | bungo1 %.0f L1 %.0f..%.0f c%.2f L2 %.0f..%.0f c%.2f y%.2f L3 %.0f..%.0f c%.2f\n",
			double( d.b.baseKm[0] ), double( d.b.topKm[0] ), double( d.b.density[0] ), double( d.b.coverage[0] ),
			double( d.b.baseKm[1] ), double( d.b.topKm[1] ), double( d.b.density[1] ), double( d.b.coverage[1] ),
			double( d.b.sheet ), double( V::calAt( cal, 0.25f ) ), double( V::calAt( cal, 0.5f ) ),
			double( V::calAt( cal, 0.95f ) ), double( V::calAt( cal, 1.0f ) ), double( d.deckAp[3] ), double( d.deckAp[0] ),
			double( d.deckAp[1] ), double( d.deckAp[2] ), double( d.amb[0] ), double( d.amb[1] ), double( d.amb[2] ),
			double( d.keyK ), double( d.deckHz[3] ), double( d.deckHz[0] ), double( d.deckHz[1] ), double( d.deckHz[2] ),
			double( d.deckL ), double( d.b.tint[0][0] ), double( d.b.tint[0][1] ), double( d.b.tint[0][2] ),
			double( d.fus[0] ), double( d.fus[1] ), double( d.fus[2] ), double( d.fus[3] ), double( d.fusDn[0] ),
			double( d.fusDn[1] ), double( d.fusDn[2] ), double( d.fusDeck[0] ), double( d.fusDeck[1] ), double( d.fusDeck[2] ),
			double( d.deckAbs[0] ), double( d.deckAbs[1] ), double( d.deckAbs[2] ), double( d.hzAbs[0] ), double( d.hzAbs[1] ),
			double( d.hzAbs[2] ), double( 0.2126f * d.fusDeck[0] + 0.7152f * d.fusDeck[1] + 0.0722f * d.fusDeck[2] ),
			double( d.glowW ), double( d.glow[0] ), double( d.glow[1] ), double( d.glow[2] ), double( d.glow[3] ), double( d.glowGain ),
			double( d.bungo1.shape0[0] ), double( d.bungo1.layer[0][0] ), double( d.bungo1.layer[0][1] ), double( d.bungo1.layer[0][2] ),
			double( d.bungo1.layer[1][0] ), double( d.bungo1.layer[1][1] ), double( d.bungo1.layer[1][2] ), double( d.bungo1.layerType[1] ),
			double( d.bungo1.layer[2][0] ), double( d.bungo1.layer[2][1] ), double( d.bungo1.layer[2][2] ) );
		if ( lastBands != buf ) {
			lastBands = buf;
			fputs( buf, stderr );
		}
	}
	std::string why;
	return WwVkPresent::cloudRun( t, why );
}

/* Wave 280B: the Fusion Shaders high ice sheet (CirrusModel.h ClassCirrus / Resolve / WindOf, CirrusSheet.hlsli's light)
 * for the composite's backdrop pass: one sheet at 9 km (or 500 m over the High band's top), a Pleasant weather's cover
 * 0.30 (cirrus-leaning type 0.45) x the default amount 0.6, dropped under a closing main deck (smooth 0.93..0.98); Rainy,
 * Snow and Cloudy weathers have none (Fusion's ahead-of-the-front cover needs the previous weather: not ported). The high
 * wind turned 30 degrees from the deck's and 2.5x faster, its offsets wrapped at 96 km; the slower field drifts 15 % less.
 * WW_CLOUDVOL_RED=nocirrus: no sheet. */
void cirrusOf( CvGpu & g, const WwAtmoFrame & f, const float keyW[3], float keyK, const float amb[3], const Bands & b,
	double secs, const float camKm[3], float p11, int viewH )
{
	std::fill( std::begin( g.ci ), std::end( g.ci ), 0.0f );
	if ( red( "nocirrus" ) )
		return;
	unsigned flags = 0, thunder = 0;
	int sounds = 0, precip = 0;
	wwLookdevWeatherClass( flags, thunder, &sounds, &precip );
	constexpr unsigned kPleasant = 1, kRainy = 4, kSnow = 8;	// cloudmath.h kWx*
	const bool clear = ( flags & kPleasant ) && !( flags & ( kRainy | kSnow ) ) && sounds <= 0;
	if ( !clear )
		return;
	float mainCover = 0.0f;
	for ( int i = 0; i < 3; i++ )
		mainCover = std::max( mainCover, b.coverage[i] );
	const auto smooth = []( float e0, float e1, float x ) {
		const float t = std::clamp( ( x - e0 ) / ( e1 - e0 ), 0.0f, 1.0f );
		return t * t * ( 3.0f - 2.0f * t );
	};
	const float cover = std::clamp( 0.30f * 0.6f, 0.0f, 1.0f ) * ( 1.0f - smooth( 0.93f, 0.98f, mainCover ) );
	if ( cover <= 1e-3f )
		return;
	const float altM = std::clamp( std::max( 9000.0f, b.topKm[2] * 1000.0f + 500.0f ), 6500.0f, 13000.0f );
	const float altKm = altM * 0.001f, h0Km = std::max( camKm[2], 0.0f );
	if ( h0Km >= altKm )
		return;
	// the high wind (CirrusModel.h WindOf): the deck's run along +x (the march's windKm.x), turned and scaled
	const double run = double( V::windKm( secs ) ) * 1000.0 * 2.5;
	const auto wrap = []( double v ) { return float( v - std::floor( v / 96000.0 ) * 96000.0 ); };
	const float turn = 30.0f * 3.14159265f / 180.0f;
	// the key at the sheet: the transmittance from the sheet toward it x the key's level (the march's atTrans x cvKeyK)
	float tk[3], tg[3], tc[3], ta[3], sc[3], sa[3];
	WwAtmoMath::cpuTrans( altKm, keyW[2], f.haze, false, tk );
	WwAtmoMath::cpuTrans( 0.0f, keyW[2], f.haze, false, tg );
	WwAtmoMath::cpuTrans( h0Km, 1.0f, f.haze, false, tc );
	WwAtmoMath::cpuTrans( altKm, 1.0f, f.haze, false, ta );
	/* the share of the sky's light that comes from beyond the sheet (the scatterers' optical depth above it over the
	 * camera's; no ozone: it absorbs, it does not scatter): the sheet hides only that share of the sky this pass blends
	 * over. Fusion puts the air in front back with its aerial-perspective LUT; the composite has none, and (1 - T) x the
	 * air's transmittance greyed the sky behind the sheet (~70 % of the zenith's light is below 9 km). */
	WwAtmoMath::cpuTrans( h0Km, 1.0f, f.haze, true, sc );
	WwAtmoMath::cpuTrans( altKm, 1.0f, f.haze, true, sa );
	float tauB = 0.0f, tauF = 0.0f;	// the scatterers' zenith optical depth beyond the sheet and between it and the camera
	for ( int c = 0; c < 3; c++ ) {
		const float b = -std::log( std::max( sa[c], 1e-6f ) ), all = -std::log( std::max( sc[c], 1e-6f ) );
		tauB += b / 3.0f;
		tauF += std::max( all - b, 0.0f ) / 3.0f;
	}
	float E[3], L[3], Tz[3];
	for ( int c = 0; c < 3; c++ ) {
		E[c] = tk[c] * keyK;
		// the sky's light from above and the lit ground's (albedo 0.2) from below: 0.5 (L_up + L_ground)
		const float ground = 0.2f * ( tg[c] * keyK * std::max( keyW[2], 0.0f ) / 3.14159265f + amb[c] );
		L[c] = 0.5f * ( amb[c] + ground );
		Tz[c] = std::clamp( tc[c] / std::max( ta[c], 1e-6f ), 0.0f, 1.0f );
	}
	const float pixRad = 2.0f * std::atan( 1.0f / std::max( p11, 1e-4f ) ) / float( std::max( viewH, 1 ) );
	float * o = g.ci;
	o[0] = cover; o[1] = 0.45f; o[2] = altM; o[3] = 1.0f;
	o[4] = std::cos( turn ); o[5] = std::sin( turn ); o[6] = wrap( run ); o[7] = wrap( run * 0.85 );
	o[8] = keyW[0]; o[9] = keyW[1]; o[10] = keyW[2]; o[11] = pixRad;
	o[12] = E[0]; o[13] = E[1]; o[14] = E[2]; o[15] = tauF;
	o[16] = L[0]; o[17] = L[1]; o[18] = L[2]; o[19] = tauB;
	o[20] = Tz[0]; o[21] = Tz[1]; o[22] = Tz[2];
	// Wave 282B: the sheet's tone knee reference (CirrusSheet.hlsli: VcSource step 7 against the same sky light, Lup =
	// amb, the march's cvAmb); 0 = off (red notone)
	o[23] = red( "notone" ) ? 0.0f
		: std::max( 0.2126f * amb[0] + 0.7152f * amb[1] + 0.0722f * amb[2], 1e-6f * keyK );
}

bool frontNative( CvGpu & g, const CvLightning & lt, const float cam[9], const float km[3], std::uintptr_t sceneDepthKey, int w, int h, int samples )
{
	if ( !g.hist[g.frontHist].shared || w <= 0 || h <= 0 )
		return false;
	WwVkPresent::CloudFrontRun t;
	t.w = w;
	t.h = h;
	t.samples = std::max( 1, samples );
	t.red = ( sceneDepthKey == 0 ) ? 1 : 0; // Wave 277v: sky backdrop pass (no geometry yet) skips stencil==1 test
	t.vp[0] = 0;
	t.vp[1] = 0;
	t.vp[2] = w;
	t.vp[3] = h;
	t.tex[0].type = 0;
	t.tex[0].shared = g.hist[g.frontHist].key;
	t.tex[0].sampler = WwVkPresent::kFxLinearClamp;
	t.tex[1].type = 0;
	t.tex[1].shared = g.hist[g.frontHist].key + 1;
	t.tex[1].sampler = WwVkPresent::kFxLinearClamp;
	t.tex[2].type = 0;
	// Wave 259: Bind valid dummy R32F history depth when sceneDepthKey == 0 (sceneZ.w == 0 ignores it) so fxSlot never refuses k=2.
	t.tex[2].shared = sceneDepthKey ? sceneDepthKey : ( g.hist[g.frontHist].key + 1 );
	t.tex[2].sampler = WwVkPresent::kFxNearestClamp;
	std::memset( t.loose, 0, sizeof( t.loose ) );
	const CvFrontFields & ff = CvFrontFields::get();
	const CvFastPack fp { t.loose, int( sizeof( t.loose ) ) };
	fp.f4( ff.rect, 0.0f, 0.0f, 1.0f / float( w ), 1.0f / float( h ) );
	fp.f1( ff.exposure, g.frontExposure );
	fp.i1( ff.vt, g.frontVt );
	fp.i1( ff.front, 2 );
	// Wave 280C: w 2 (WW_CLOUDVOL_RED=notapdepth) is the pass over the scene with the old taps (no depth compatibility)
	fp.f4( ff.sceneZ, g.sceneZ[0], g.sceneZ[1], g.sceneZ[2], sceneDepthKey ? ( red( "notapdepth" ) ? 2.0f : 1.0f ) : 0.0f );
	fp.f4( ff.proj, g.frontProj[0], g.frontProj[1], g.frontProj[2], g.frontProj[3] );
	fp.i1( ff.ltOn, lt.on ? 1 : 0 );
	fp.m3( ff.cam, cam );
	fp.f3( ff.camKm, km[0], km[1], km[2] );
	if ( lt.on ) {
		fp.f4( ff.ltSrc, lt.f.src[0], lt.f.src[1], lt.f.src[2], lt.f.invDelta );
		fp.f4( ff.ltPrm, lt.f.r0sq, lt.f.mirLo, lt.f.mirHi, lt.f.flux );
		fp.f3( ff.ltCol, lt.col[0], lt.col[1], lt.col[2] );
	}
	if ( sceneDepthKey == 0 && g.ci[3] > 0.5f ) {	// Wave 280B: the high ice sheet, the backdrop pass only
		for ( int i = 0; i < 6; i++ )
			fp.f4( ff.ci[i], g.ci[4 * i], g.ci[4 * i + 1], g.ci[4 * i + 2], g.ci[4 * i + 3] );
	}
	std::string why;
	const bool ok = WwVkPresent::cloudFrontRun( t, why );
	if ( !ok ) {
		static std::string sLastWhy;
		if ( why != sLastWhy ) {
			sLastWhy = why;
			std::fprintf( stderr, "volclouds frontNative FAIL: %s\n", why.c_str() );
		}
	}
	return ok;
}

QString refusal( CvState & s, const QString & why )
{
	s.last = QStringLiteral( "volclouds:refused(%1)" ).arg( why );
	return s.last;
}

} // namespace

int wwCloudVolTier()
{
	return cs().tier;
}

void wwCloudVolSetTier( int tier )
{
	CvState & s = cs();
	if ( s.pinned )
		return;
	s.tier = std::clamp( tier, 0, 4 );
	QSettings().setValue( QLatin1StringView( kKey ), s.tier );
}

bool wwCloudVolPinned()
{
	return cs().pinned;
}

int wwCloudVolVariety()
{
	return cs().variety;
}

void wwCloudVolSetVariety( int on )
{
	CvState & s = cs();
	if ( s.varietyPinned )
		return;
	s.variety = on ? 1 : 0;
	QSettings().setValue( QLatin1StringView( kVarKey ), s.variety );
}

bool wwCloudVolVarietyPinned()
{
	return cs().varietyPinned;
}

bool wwCloudVolVarietyOn()
{
	const CvState & s = cs();
	return s.variety != 0 && s.tier >= 2;
}

bool wwCloudVolTablesPending()
{
	for ( const CvGpu & g : gpus() )
		if ( g.calSlot[0].pending() || g.calSlot[1].pending() || g.varSlot.pending() )
			return true;
	return false;
}

bool wwCloudVolProfileSet()
{
	return cs().profileSet != 0 && !red( "typemix" );	// lane CLOUD6d: the red typemix = CLOUD5's type swing
}

bool wwCloudVolTypeRule()
{
	return cs().typeRule != 0 && !red( "thunderbyte" );	// lane CLOUDTYPE2: the red thunderbyte = CLOUD5's rule
}

bool wwCloudVolPrecipRule()
{
	return wwCloudVolTypeRule() && !red( "rainflag" );	// lane CLOUDTYPE3: the red rainflag = CLOUDTYPE2
}

void wwLightningFrameBegin()
{
	ltFrame().valid = false;
}

bool wwLightningSky( Scene * scene, double secs, float unitK, WwLightningSky & out )
{
	out = WwLightningSky();
	if ( !scene || ( !scene->renderer && !WwVkPresent::viewIsNative() ) || !lightningSkyOn() )
		return false;
	const Cam cam = cameraOf( scene );
	noteLightningFrame( secs, cam.km );
	float base = 0.0f, top = 0.0f, dens = 0.0f, tint[3];
	lowBandForFlash( base, top, dens, tint );
	const CvLightning lt = lightningAt( base, top, dens, tint, cam.km, secs, unitK );
	if ( !lt.on )
		return false;
	out.on = true;
	const float src[4] = { lt.f.src[0], lt.f.src[1], lt.f.src[2], lt.f.invDelta };
	const float prm[4] = { lt.f.r0sq, lt.f.mirLo, lt.f.mirHi, lt.f.flux };
	std::copy( src, src + 4, out.src );
	std::copy( prm, prm + 4, out.prm );
	std::copy( lt.col, lt.col + 3, out.col );
	out.deckKm = WwCloudLightning::deckKm( lt.baseKm, lt.sigma );
	std::copy( cam.km, cam.km + 3, out.camKm );
	out.level = lt.level;
	return true;
}

float wwCloudLayerDeckKm()
{
	float base = 0.0f, top = 0.0f, dens = 0.0f, tint[3];
	lowBandForFlash( base, top, dens, tint );
	return base;
}

bool wwLightningGround( float add[6][3] )
{
	struct Memo
	{
		bool have = false, on = false;
		quint64 serial = 0;
		float add[6][3] = {};
	};
	static Memo memo;
	for ( int a = 0; a < 6; a++ )
		for ( int c = 0; c < 3; c++ )
			add[a][c] = 0.0f;
	const LtFrame & fr = ltFrame();
	if ( !fr.valid || !lightningSkyOn() )
		return false;
	/* called per program setup: the strike is the frame's (the clock and camera the sky pass noted), so memoise on the
	 * note's serial; the switches, the weather and its share are read again on each new frame */
	if ( !( memo.have && memo.serial == fr.serial ) ) {
		memo.have = true;
		memo.serial = fr.serial;
		float base = 0.0f, top = 0.0f, dens = 0.0f, tint[3];
		lowBandForFlash( base, top, dens, tint );
		const CvLightning lt = lightningAt( base, top, dens, tint, fr.camKm, fr.secs, 1.0f );
		memo.on = lt.on;
		if ( lt.on ) {
			float e[6];
			WwCloudLightning::groundDalc( lt.f, lt.baseKm, lt.sigma, fr.camKm, e );
			const float k = lt.gain * lt.level;
			memo.on = false;
			for ( int a = 0; a < 6; a++ )
				for ( int c = 0; c < 3; c++ ) {
					memo.add[a][c] = k * e[a] * lt.lin[c];
					memo.on = memo.on || memo.add[a][c] > 0.0f;
				}
		}
	}
	if ( !memo.on )
		return false;
	for ( int a = 0; a < 6; a++ )
		for ( int c = 0; c < 3; c++ )
			add[a][c] = memo.add[a][c];
	return true;
}

bool wwCloudVolLowColour( float out[3] )
{
	CvState & s = cs();
	// MODULES1 round 10: red WW_CLOUDVOL_RED=vanillalit (live): the 2D layers keep the record's cloud colours
	if ( s.tier != 1 || red( "vanillalit" ) )
		return false;
	const WwAtmoFrame & f = wwAtmoFrame();
	if ( !f.valid )
		return false;
	if ( s.lowFrame != f.frame ) {
		s.lowFrame = f.frame;
		float w[3], k = 0.0f;
		s.lowOk = keyLight( f, w, k );
		if ( s.lowOk ) {
			const WwCloudMap & m = wwCloudMap();
			const float baseKm = m.valid ? std::max( m.band[0].baseZ * kUnitKm, 0.0f ) : 1.5f;
			float T[3], E[3];
			WwAtmoMath::cpuTrans( baseKm, w[2], f.haze, false, T );
			skyAmbient( s, w[2], f.haze, E );
			for ( float & e : E )
				e *= WwAtmoMath::kPi;	// lowColour takes the irradiance
			/* MODULES1 round 10: by night the layers' sky share takes the lifted night sky (the frame's moonK = the
			 * drawn sky's unit x the one factor); the key share keeps the moon's direct light */
			const float skyK = ( f.sunW[2] > -0.1f || f.moonK <= 0.0f ) ? k : f.moonK;
			V::lowColour( k, T, w[2], skyK, E, s.low );
			wwAtmoNightSkyGot( WwNsClouds, skyK / WwAtmoMath::kPi, 0.2126f * s.low[0] + 0.7152f * s.low[1] + 0.0722f * s.low[2] );
			if ( m.valid ) {
				float lt[3];
				bandTint( m.band[0].tint, lt );	// Wave 282H: blue-dominant shares grey (as the march)
				for ( int c = 0; c < 3; c++ )
					s.low[c] *= red( "notint" ) ? 1.0f : lt[c];	// lane CLOUD2B: CLOUD1's Low band tint
			}
		}
	}
	if ( s.lowOk )
		std::copy( s.low, s.low + 3, out );
	return s.lowOk;
}

static float g_apUnder[4] = { 1.0f, 1.0f, 1.0f, 0.0f };	// Wave 317n: rgb + on, filled by the native redo below

bool wwCloudDeckApUnder( float out[3] )
{
	if ( g_apUnder[3] < 0.5f || !wwCloudMap().valid || wwEnvStr( "WW_ATMO_AP_RED" ).trimmed().toLower() == QLatin1StringView( "nodeck" ) )
		return false;
	std::copy( g_apUnder, g_apUnder + 3, out );
	return true;
}

bool wwCloudDeckThrough( float mu0, float out[4] )
{
	const WwCloudMap & m = wwCloudMap();
	if ( !m.valid )
		return false;
	const Bands b = bandsOf( m );
	WwCloudDeck::Band d[2];
	for ( int k = 0; k < 2; k++ ) {
		// the tables' key quantised (0.1 km, density 0.1, sheet 1/32): a weather fade rebuilds them a few times, not per frame
		d[k].baseKm = std::round( b.baseKm[k] * 10.0f ) / 10.0f;
		d[k].topKm = std::max( std::round( b.topKm[k] * 10.0f ) / 10.0f, d[k].baseKm + 0.1f );
		d[k].density = std::round( b.density[k] * 10.0f ) / 10.0f;
		d[k].sheet = k == 0 ? std::round( b.sheet * 32.0f ) / 32.0f : 0.0f;
		d[k].cov = std::round( std::clamp( b.coverage[k], 0.0f, 1.0f ) * 100.0f ) / 100.0f;
	}
	if ( !WwCloudDeck::bandOn( d[0] ) && !WwCloudDeck::bandOn( d[1] ) )
		return false;
	struct Memo
	{
		float shapeKey[2][4] = { { -1, -1, -1, -1 }, { -1, -1, -1, -1 } };
		float cal[2][V::kCalN] = {};
		float covKey[2] = { -1, -1 }, muKey = -1;
		WwCloudDeck::Through t;
	};
	static Memo memo;
	const std::vector<std::uint8_t> & sh = noise( false ), & de = noise( true );
	bool redo = false;
	for ( int k = 0; k < 2; k++ ) {
		const float key[4] = { d[k].baseKm, d[k].topKm, d[k].density, d[k].sheet };
		if ( WwCloudDeck::bandOn( d[k] ) && !std::equal( key, key + 4, memo.shapeKey[k] ) ) {
			WwCloudDeck::bandCal( sh.data(), WwCloudNoise::kShapeN, de.data(), WwCloudNoise::kDetailN, k, d[k], memo.cal[k] );
			std::copy( key, key + 4, memo.shapeKey[k] );
			redo = true;
		}
		if ( !WwCloudDeck::bandOn( d[k] ) )
			d[k].cov = 0.0f;
		redo = redo || d[k].cov != memo.covKey[k];
		memo.covKey[k] = d[k].cov;
	}
	const float mu = std::round( std::clamp( mu0, 0.02f, 1.0f ) * 100.0f ) / 100.0f;
	if ( redo || mu != memo.muKey ) {
		const float * const cal[2] = { memo.cal[0], memo.cal[1] };
		memo.t = WwCloudDeck::through( sh.data(), WwCloudNoise::kShapeN, de.data(), WwCloudNoise::kDetailN, d, cal, mu );
		memo.muKey = mu;
	}
	out[0] = memo.t.cover;
	out[1] = memo.t.tKey;
	out[2] = memo.t.tSky;
	out[3] = memo.t.tauMean;
	return true;
}

float wwCloudDeckOnAxes( float ax[6][3], int up, const float sunHorizC[3], float mu0, float rhoG, bool pi, const char * who )
{
	WW_SWITCH_STATIC( bool, deckRed, wwEnvStr( "WW_SKY_CLOUDDECK_RED" ).trimmed() == QLatin1StringView( "1" ) );
	float dk[4];
	if ( deckRed || mu0 <= 0.0f || !wwCloudDeckThrough( mu0, dk ) )
		return 0.0f;
	const WwCloudDeck::Through t = { dk[0], dk[1], dk[2], dk[3] };
	WW_SWITCH_STATIC( bool, floorRed, wwEnvStr( "WW_SKY_CLOUDDECK_RED" ).trimmed() == QLatin1StringView( "floor" ) );
	const float x = WwCloudDeck::overAxes( ax, up, t, sunHorizC, rhoG, pi, floorRed );
	// the line on change only (per caller; the stage's light is read many times a frame): cover, through, x and up to 1e-3
	static QHash<const void *, quint64> said;
	auto q = []( float v ) { return quint64( std::clamp( std::lround( double( v ) * 1000.0 ), 0L, 65535L ) ); };
	const quint64 key = q( dk[0] ) | q( dk[1] ) << 16 | q( dk[2] ) << 32 | q( x * 0.1f ) << 48;
	if ( said.value( who, ~quint64( 0 ) ) != key ) {
		said.insert( who, key );
		fprintf( stderr, "sky deck: %s cover %.3f tau %.2f sun through %.3f sky through %.3f -> up x%.3f = %.4f %.4f %.4f floor=%s"
			" (red WW_SKY_CLOUDDECK_RED=1, =floor)\n", who, double( dk[0] ), double( dk[3] ), double( dk[1] ), double( dk[2] ),
			double( x ), double( ax[up][0] ), double( ax[up][1] ), double( ax[up][2] ),
			floorRed ? "clear sky (red)" : "clear sky x (1 - cover)" );
	}
	return x;
}

bool wwCloudVolBindDensity( Scene * scene, int firstUnit )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || cs().tier < 2 )
		return false;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * p = r->getCurrentProgram();
	const WwCloudMap & m = wwCloudMap();
	if ( !p || !m.valid )
		return false;
	CvGpu & g = gpus()[r];
	if ( !ensureNoise( r, g ) )
		return false;
	// lane CLOUD2C: the wind the last draw used, so a reader's clouds (CLOUD3's shadows) move with the drawn ones
	densityUniforms( r, p, g, bandsOf( m ), m, V::readerWindKm( cs().drawnSecs, red( "wind0" ) ), firstUnit,
		red( "wind0" ) ? 0.0f : WwCloudRecx14::evolveKm( cs().drawnSecs, m.recx14.evolutionMin ) );
	r->fn->glActiveTexture( GL_TEXTURE0 );
	return true;
}

bool wwCloudVolBindDensityAt( Scene * scene, int firstUnit, double secs )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || cs().tier < 2 )
		return false;
	Renderer * r = scene->renderer;
	NifSkopeOpenGLContext::Program * p = r->getCurrentProgram();
	const WwCloudMap & m = wwCloudMap();
	if ( !p || !m.valid )
		return false;
	CvGpu & g = gpus()[r];
	if ( !ensureNoise( r, g ) )
		return false;
	densityUniforms( r, p, g, bandsOf( m ), m, V::windKm( secs ), firstUnit, WwCloudRecx14::evolveKm( secs, m.recx14.evolutionMin ) );
	r->fn->glActiveTexture( GL_TEXTURE0 );
	return true;
}

bool wwCloudVolDraw( Scene * scene, const WwCloudVolView & view, QStringList & drew )
{
	CvState & s = cs();
	if ( s.tier <= 0 )
		return false;
	if ( s.tier == 1 ) {
		float c[3];
		drew << ( wwCloudVolLowColour( c )
			? QStringLiteral( "volclouds:low(2d layers lit by the model, %1 %2 %3)" ).arg( double( c[0] ), 0, 'g', 4 )
				.arg( double( c[1] ), 0, 'g', 4 ).arg( double( c[2] ), 0, 'g', 4 )
			: QStringLiteral( "volclouds:low(no physical sky: the weather's colour)" ) );
		// MODULES1 10c: where the Fusion Shaders cloud model is active on this tier
		drew.last() += QStringLiteral( " fusion=2d_layers(scatter: the clouds: line; shadow sheets: the cloudshadow: line)" );
		return false;
	}
	if ( view.capture )
		return false;	// the probes' capture keeps the 2D layers (the history is the view's)
	if ( WwVkPresent::viewIsNative() ) {
		if ( !scene ) {
			drew << refusal( s, QStringLiteral( "no scene" ) );
			return false;
		}
		const WwAtmoFrame & f = wwAtmoFrame();
		if ( !f.valid ) {
			drew << refusal( s, QStringLiteral( "Physical Sky off" ) );
			return false;
		}
		const WwCloudMap & m = wwCloudMapUpdate( scene );
		if ( !m.valid ) {
			drew << refusal( s, QStringLiteral( "Cloud Map off or no weather" ) );
			return false;
		}
		float keyW[3], keyK = 0.0f;
		keyLight( f, keyW, keyK );
		const float envDegCloud = wwLookdevEnvRotation();
		if ( std::fabs( envDegCloud ) > 1e-4f ) {
			const float rad = -envDegCloud * ( 3.14159265358979323846f / 180.0f );
			const float cs = std::cos( rad ), sn = std::sin( rad );
			const float kx = keyW[0], ky = keyW[1];
			keyW[0] = kx * cs - ky * sn;
			keyW[1] = kx * sn + ky * cs;
		}
		static float sPrevEnvDegCloud = 0.0f;
		CvGpu & g = gpus()[nullptr];
		if ( std::fabs( envDegCloud - sPrevEnvDegCloud ) > 1e-3f ) {
			sPrevEnvDegCloud = envDegCloud;
			g.histOk = false;
		}
		if ( !ensureNoiseNative( g ) ) {
			drew << refusal( s, QStringLiteral( "native noise upload" ) );
			return false;
		}
		ensureBlueNative( g );
		int vw = 0, vh = 0;
		WwVkPresent::toneFrameSize( vw, vh );
		if ( vw <= 0 || vh <= 0 )
			WwVkPresent::viewSize( vw, vh );
		if ( vw <= 0 || vh <= 0 ) {
			vw = std::max( 1, f.viewW );
			vh = std::max( 1, f.viewH );
		}
		const Preset & pr = preset( s.tier );
		const bool oldRes = red( "oldresolve" );
		const bool everyPixel = wwHarnessRun() || red( "everypixel" );
		const int div = oldRes ? pr.div : ( s.tier >= 2 ? 2 : pr.div );
		const int stride = everyPixel ? 1 : ( oldRes ? 4 : ( s.tier >= 4 ? 4 : 6 ) );
		const int hw = std::max( 1, ( vw + div - 1 ) / div ), hh = std::max( 1, ( vh + div - 1 ) / div );
		const int mw = ( hw + stride - 1 ) / stride, mh = ( hh + stride - 1 ) / stride;
		const unsigned long long histMade = g.hist[0].made + g.hist[1].made;
		bool ok = ensureNative( g.march, mw, mh ) && ensureNative( g.hist[0], hw, hh ) && ensureNative( g.hist[1], hw, hh );
		const bool sized = g.hist[0].made + g.hist[1].made == histMade;
		const Cam cam = cameraOf( scene );
		const float jump = std::hypot( cam.km[0] - g.prevKm[0], cam.km[1] - g.prevKm[1], cam.km[2] - g.prevKm[2] );
		const bool histOn = ok && sized && g.histOk && jump < 2.0f;
		const int frameNo = everyPixel ? 0 : int( g.frame % 16 );
		static const int bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
		const int slot = everyPixel ? 0 : bayer[frameNo];
		const float phase[2] = { float( slot % 4 ), float( slot / 4 ) };
		const Bands b = bandsOf( m );
		const bool noDepth = red( "nodepth" ), firstPaint = red( "firstpaint" );
		const bool sceneOn = !noDepth && ( firstPaint || !everyPixel ) && g.sceneKey && g.sceneW == vw && g.sceneH == vh
			&& g.sceneFrame == g.frame;
		g.redo = !sceneOn && !noDepth && !firstPaint;
		g.drewNow = false;
		float amb[3];
		skyAmbient( s, keyW[2], f.haze, amb );
		for ( float & a : amb )
			a *= keyK;
		CvRedo & d = redos()[nullptr];
		d.ok = false;
		d.b = b;
		d.cam = cam;
		std::copy( keyW, keyW + 3, d.keyW );
		d.keyK = keyK;
		std::copy( amb, amb + 3, d.amb );
		{
			float dk[4];
			const bool on = !red( "apdeck" ) && keyW[2] > 0.0f && wwCloudDeckThrough( keyW[2], dk );
			d.deckAp[0] = on ? dk[0] : 0.0f;
			d.deckAp[1] = on ? dk[1] : 1.0f;
			d.deckAp[2] = on ? dk[2] : 1.0f;
			d.deckAp[3] = on ? 1.0f : 0.0f;
			/* Wave 317n: the same factor for the aerial perspective's table (atmosphere.cpp), which lit the air under a
			 * closed deck with the clear sun: the radstorm's 2.5 km haze drew the whole sky and the far land white */
			const float lo = b.coverage[0] > 0.0f ? b.baseKm[0] : b.baseKm[1];
			g_apUnder[3] = 0.0f;
			if ( on && cam.km[2] < lo ) {
				float tk[3];
				WwAtmoMath::cpuTrans( std::max( cam.km[2], 0.0f ), keyW[2], f.haze, false, tk );
				for ( int c = 0; c < 3; c++ ) {
					const float keyH = tk[c] * keyK * std::max( keyW[2], 0.0f ) / 3.14159265f, clr = keyH + amb[c];
					const float und = keyH * dk[1] + amb[c] * dk[2];
					g_apUnder[c] = clr > 1e-9f ? ( 1.0f - dk[0] ) + dk[0] * std::clamp( und / clr, 0.0f, 1.0f ) : 1.0f;
				}
				g_apUnder[3] = 1.0f;
			}
		}
		resolveBungo1( m, view.cloudSeconds, d.bungo1 );	// Milestone A (bungo1): 3-layer weather mapping
		const float deckCov = d.bungo1.shape0[0] > 0.5f ? d.bungo1.layer[1][2] : b.coverage[0];
		glowDeck( d );	// Fusion's glowing deck: the radstorm's engine sun and glowed ambient (red noglow)
		deckClosing( f, keyW, keyK, deckCov, d );	// Wave 282H: Fusion's closing deck (red nodeck)
		fusionSource( f, keyW, keyK, deckCov, d );	// Wave 282I: Fusion's VcSource (red oursrc)
		d.tier = s.tier;
		d.hw = hw;
		d.hh = hh;
		d.mw = mw;
		d.mh = mh;
		d.stride = stride;
		d.cur = g.cur;
		d.prev = 1 - g.cur;
		std::copy( phase, phase + 2, d.phase );
		d.frameNo = everyPixel ? 0.0f : float( g.frame % 64 );
		d.blueSlice = everyPixel ? 0 : int( ( g.frame / 16 ) % 64 );
		d.accum = s.accum != 0;
		d.ambDark = s.ambDark != 0;
		d.moveClamp = s.moveClamp != 0 && !red( "staleread" );
		d.changeClamp = s.changeClamp != 0 && !red( "looseclamp" );
		d.histAge = s.histAge != 0 && !red( "noage" );
		d.litClamp = s.litClamp != 0 && !red( "litblind" );
		d.topColumn = s.topColumn != 0 && !red( "toptaps" );
		d.moreSteps = s.moreSteps != 0 && d.topColumn && !red( "oldsteps" );
		d.ultraSteps = d.moreSteps && !red( "ultra96" );
		if ( !histOn )
			g.accFrom = g.frame;
		d.accAlpha = everyPixel ? 1.0f : V::accumAlpha( static_cast<long long>( ( g.frame - g.accFrom ) / 16 ) );
		d.secs = view.cloudSeconds;
		d.recOn = !oldRes;
		d.traceFrame = everyPixel ? 0ull : g.frame;
		{
			bool camSame = histOn;
			if ( camSame ) {
				for ( int i = 0; i < 9; i++ )
					if ( std::fabs( cam.m[i] - g.prevCam[i] ) > 1e-6f ) camSame = false;
				for ( int i = 0; i < 3; i++ )
					if ( std::fabs( cam.km[i] - g.prevKm[i] ) > 1e-6f ) camSame = false;
			}
			d.still = camSame;
			const double dtSec = ( g.prevCloudSecs >= 0.0 && view.cloudSeconds >= g.prevCloudSecs )
				? std::min( view.cloudSeconds - g.prevCloudSecs, 2.0 ) : 0.0;
			g.prevCloudSecs = view.cloudSeconds;
			const double wspd[3] = { 0.012, 0.012, 0.012 * 1.6 };	// km/s
			d.recDriftKm[0][0] = float( double( d.bungo1.windDir01[0] ) * wspd[0] * dtSec );
			d.recDriftKm[0][1] = float( double( d.bungo1.windDir01[1] ) * wspd[0] * dtSec );
			d.recDriftKm[1][0] = float( double( d.bungo1.windDir01[2] ) * wspd[1] * dtSec );
			d.recDriftKm[1][1] = float( double( d.bungo1.windDir01[3] ) * wspd[1] * dtSec );
			d.recDriftKm[2][0] = float( double( d.bungo1.windDir2[0] ) * wspd[2] * dtSec );
			d.recDriftKm[2][1] = float( double( d.bungo1.windDir2[1] ) * wspd[2] * dtSec );
		}
		d.histOn = histOn;
		std::copy( g.prevCam, g.prevCam + 9, d.prevCam );
		std::copy( g.prevProj, g.prevProj + 4, d.prevProj );
		std::copy( g.prevKm, g.prevKm + 3, d.prevKm );

		if ( ok )
			ok = runCloudNative( g, d, f, m, sceneOn ? g.sceneKey : 0 );
		d.ok = ok;
		if ( ok ) {
			const CvLightning lt = lightningOf( b, cam.km, view.cloudSeconds, f.sunK );
			lightnings()[nullptr] = lt;
			noteLightningFrame( view.cloudSeconds, cam.km );
			g.drewNow = true;
			g.frontHist = d.cur;
			std::copy( cam.proj, cam.proj + 4, g.frontProj );
			g.frontExposure = view.exposure;
			g.frontVt = view.viewTransform;
			s.drawnSecs = view.cloudSeconds;
			g.cur = d.prev;
			g.histOk = true;
			g.frame++;
			std::copy( cam.m, cam.m + 9, g.prevCam );
			std::copy( cam.proj, cam.proj + 4, g.prevProj );
			std::copy( cam.km, cam.km + 3, g.prevKm );
			int tw = 0, th = 0;
			WwVkPresent::toneFrameSize( tw, th );
			if ( tw > 0 && th > 0 ) {
				cirrusOf( g, f, keyW, keyK, amb, b, view.cloudSeconds, cam.km, cam.proj[1], th );
				frontNative( g, lt, g.prevCam, g.prevKm, 0, tw, th, 1 );
			}
		} else {
			g.redo = false;
			g.histOk = false;
		}
		s.last = ok
			? QStringLiteral( "volclouds:%1(native,hist=%2x%3,march=%4x%5)" )
				.arg( QLatin1StringView( tierName( s.tier ) ) ).arg( hw ).arg( hh ).arg( mw ).arg( mh )
			: refusal( s, QStringLiteral( "native cloudRun failed" ) );
		drew << s.last;
		return ok;
	}
	if ( !scene || !scene->renderer ) {
		drew << refusal( s, QStringLiteral( "no renderer" ) );
		return false;
	}
	const WwAtmoFrame & f = wwAtmoFrame();
	if ( !f.valid ) {
		drew << refusal( s, QStringLiteral( "Physical Sky off" ) );
		return false;
	}
	const WwCloudMap & m = wwCloudMapUpdate( scene );
	if ( !m.valid ) {
		drew << refusal( s, QStringLiteral( "Cloud Map off or no weather" ) );
		return false;
	}
	float keyW[3], keyK = 0.0f;
	keyLight( f, keyW, keyK );

	Renderer * r = scene->renderer;
	auto fn = r->fn;
	CvGpu & g = gpus()[r];
	if ( !ensureNoise( r, g ) ) {
		drew << refusal( s, QStringLiteral( "noise upload" ) );
		return false;
	}
	ensureBlue( r, g );
	GLint vp[4] = { 0, 0, 1, 1 };
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	const Preset & pr = preset( s.tier );
	// a harness run marches every pixel (stride 1, phase 0, no jitter): the same inputs give the same picture
	const bool everyPixel = wwHarnessRun() || red( "everypixel" );
	const int stride = everyPixel ? 1 : 4;
	const int hw = std::max( 1, ( vp[2] + pr.div - 1 ) / pr.div ), hh = std::max( 1, ( vp[3] + pr.div - 1 ) / pr.div );
	const int mw = ( hw + stride - 1 ) / stride, mh = ( hh + stride - 1 ) / stride;

	GLint prevDraw = 0, prevRead = 0, prevActive = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasBlend = fn->glIsEnabled( GL_BLEND );
	const bool wasCull = fn->glIsEnabled( GL_CULL_FACE ), wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	const bool wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
	GLboolean depthMask = GL_TRUE;
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_SCISSOR_TEST );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );

	if ( !g.q[0] )
		fn->glGenQueries( 4, g.q );
	timeRead( fn, g, 1 - g.qcur, false );
	timeRead( fn, g, g.qcur, true );
	fn->glQueryCounter( g.q[g.qcur * 2], kTimestamp );

	const unsigned long long histMade = g.hist[0].made + g.hist[1].made;
	bool ok = ensure( fn, g.march, mw, mh ) && ensure( fn, g.hist[0], hw, hh ) && ensure( fn, g.hist[1], hw, hh );
	const bool sized = g.hist[0].made + g.hist[1].made == histMade;	// lane VKSHARE1: also a move to / from the present device
	QString why = ok ? QString() : QStringLiteral( "framebuffer incomplete" );
	const Cam cam = cameraOf( scene );
	const float jump = std::hypot( cam.km[0] - g.prevKm[0], cam.km[1] - g.prevKm[1], cam.km[2] - g.prevKm[2] );
	const bool histOn = ok && sized && g.histOk && jump < 2.0f;
	const int frameNo = everyPixel ? 0 : int( g.frame % 16 );
	// 4x4 Bayer order: consecutive frames land far apart in the block
	static const int bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
	const int slot = everyPixel ? 0 : bayer[frameNo];
	const float phase[2] = { float( slot % 4 ), float( slot / 4 ) };
	const Bands b = bandsOf( m );
	/* lane CLOUD2B: the last frame's scene depth ends the march (grabbed right after the last draw, same viewport).
	 * lane CLOUD2C: a harness paint never takes the last paint's depth (the first paint has none, so a fresh open and a
	 * live set differed): the pair runs again after the scene with this frame's depth (wwCloudVolSceneDepth,
	 * wwCloudVolLookdevFront); a live view does that only while it has no depth yet. Red firstpaint: CLOUD2B's order. */
	const bool noDepth = red( "nodepth" ), firstPaint = red( "firstpaint" );
	const bool sceneOn = !noDepth && ( firstPaint || !everyPixel ) && g.sceneTex && g.sceneW == vp[2] && g.sceneH == vp[3]
		&& g.sceneFrame == g.frame;
	g.redo = !sceneOn && !noDepth && !firstPaint;
	g.drewNow = false;
	float amb[3];
	skyAmbient( s, keyW[2], f.haze, amb );
	for ( float & a : amb )
		a *= keyK;
	CvRedo & d = redos()[r];
	d.ok = false;
	d.b = b;
	d.cam = cam;
	std::copy( keyW, keyW + 3, d.keyW );
	d.keyK = keyK;
	std::copy( amb, amb + 3, d.amb );
	{	// SKYLIGHT1 round 2: the deck over the eye lights the air in front of it (cloud_march.frag cvDeckAp); red apdeck
		float dk[4];
		const bool on = !red( "apdeck" ) && keyW[2] > 0.0f && wwCloudDeckThrough( keyW[2], dk );
		d.deckAp[0] = on ? dk[0] : 0.0f;
		d.deckAp[1] = on ? dk[1] : 1.0f;
		d.deckAp[2] = on ? dk[2] : 1.0f;
		d.deckAp[3] = on ? 1.0f : 0.0f;
	}
	d.tier = s.tier;
	d.hw = hw;
	d.hh = hh;
	d.mw = mw;
	d.mh = mh;
	d.stride = stride;
	d.cur = g.cur;
	d.prev = 1 - g.cur;
	std::copy( phase, phase + 2, d.phase );
	d.frameNo = everyPixel ? 0.0f : float( g.frame % 64 );
	d.blueSlice = everyPixel ? 0 : int( ( g.frame / 16 ) % 64 );	// one slice for all 16 phases: the picture is one slice
	/* lane CLOUDBAND1: the accumulation's weight by refresh cycle since the history began (a reset, a resize, a jump);
	 * a harness run marches every pixel every frame, so it takes each march whole (weight 1: a picture of its pins) */
	d.accum = s.accum != 0;
	d.ambDark = s.ambDark != 0;
	d.moveClamp = s.moveClamp != 0 && !red( "staleread" );	// lane CLOUD6g
	d.changeClamp = s.changeClamp != 0 && !red( "looseclamp" );
	d.histAge = s.histAge != 0 && !red( "noage" );	// lane CLOUD6h
	d.litClamp = s.litClamp != 0 && !red( "litblind" );
	d.topColumn = s.topColumn != 0 && !red( "toptaps" );	// lane CLOUDLIGHT1
	d.moreSteps = s.moreSteps != 0 && d.topColumn && !red( "oldsteps" );	// lane CLOUDSTEPS1: only with the column (its cost)
	d.ultraSteps = d.moreSteps && !red( "ultra96" );	// lane CLOUDSTEPS2: Ultra 96 -> 128 at main's reads
	if ( !histOn )
		g.accFrom = g.frame;
	d.accAlpha = everyPixel ? 1.0f : V::accumAlpha( static_cast<long long>( ( g.frame - g.accFrom ) / 16 ) );
	d.secs = view.cloudSeconds;
	d.histOn = histOn;
	std::copy( g.prevCam, g.prevCam + 9, d.prevCam );
	std::copy( g.prevProj, g.prevProj + 4, d.prevProj );
	std::copy( g.prevKm, g.prevKm + 3, d.prevKm );

	if ( ok )	// lane CLOUD4: the fly-through box over the camera (its own FBO; the march binds its own after)
		wwCloudFlyPrepare( scene, cam.km, view.cloudSeconds );
	// 1. the march: one fragment a history pixel of this frame's phase; 2. the resolve into this frame's history
	const int failed = ok ? marchResolve( r, g, d, f, m, sceneOn ? g.sceneTex : 0 ) : 0;	// lane VKAIR1: Vulkan or GL
	if ( failed == 1 ) {
		ok = false;
		why = b.variety ? QStringLiteral( "cloud_march_v.prog did not link" )
			: d.accum ? QStringLiteral( "cloud_march_a.prog did not link" ) : QStringLiteral( "cloud_march.prog did not link" );
	}
	if ( failed == 2 ) {
		ok = false;
		why = d.accum ? QStringLiteral( "cloud_resolve_a.prog did not link" ) : QStringLiteral( "cloud_resolve.prog did not link" );
	}
	d.ok = ok;
	if ( !ok )
		g.redo = false;
	const int cur = d.cur, prev = d.prev;
	// 3. the composite over the sky, in the caller's framebuffer
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
	if ( ok ) {
		NifSkopeOpenGLContext::Program * p = r->useProgram( "cloud_composite.prog" );
		if ( p ) {
			fn->glActiveTexture( GL_TEXTURE0 );
			fn->glBindTexture( GL_TEXTURE_2D, g.hist[cur].col );
			p->uni1i( "cvHist", 0 );
			p->uni4f( "cvRect", FloatVector4( float( vp[0] ), float( vp[1] ), 1.0f / float( vp[2] ), 1.0f / float( vp[3] ) ) );
			p->uni1f( "sceneExposure", view.exposure );
			p->uni1i( "viewTransform", view.viewTransform );
			p->uni1i( "cvFront", 0 );
			// lane CLOUD6f: a storm's flash inside the clouds (cvLtOn 0 otherwise: the composite as before)
			const CvLightning lt = lightningOf( b, cam.km, view.cloudSeconds, f.sunK );
			lightnings()[r] = lt;
			noteLightningFrame( view.cloudSeconds, cam.km );	// lane LIGHTNING2: the cell's ambient takes this strike
			if ( lt.on ) {
				fn->glActiveTexture( GL_TEXTURE1 );
				fn->glBindTexture( GL_TEXTURE_2D, g.hist[cur].dep );
				p->uni1i( "cvHistDepth", 1 );
			}
			lightningUniforms( r, p, lt, cam.m, cam.km, cam.proj );
			fn->glEnable( GL_BLEND );
			fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE );	// as the 2D layers
			quad( r );
			fn->glDisable( GL_BLEND );
			r->stopProgram();
		} else {
			ok = false;
			why = QStringLiteral( "cloud_composite.prog did not link" );
		}
	}
	for ( int u = 6; u >= 0; u-- ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
		fn->glBindTexture( GL_TEXTURE_3D, 0 );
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
	fn->glQueryCounter( g.q[g.qcur * 2 + 1], kTimestamp );
	g.pending[g.qcur] = true;
	g.qcur = 1 - g.qcur;

	if ( ok ) {
		// what wwCloudVolFront needs after the scene drew
		g.drewNow = true;
		g.frontHist = cur;
		std::copy( cam.proj, cam.proj + 4, g.frontProj );
		g.frontExposure = view.exposure;
		g.frontVt = view.viewTransform;
		s.drawnSecs = view.cloudSeconds;	// lane CLOUD2C: the bind hands readers this clock's wind
		g.cur = prev;
		g.histOk = true;
		g.frame++;
		std::copy( cam.m, cam.m + 9, g.prevCam );
		std::copy( cam.proj, cam.proj + 4, g.prevProj );
		std::copy( cam.km, cam.km + 3, g.prevKm );
	} else {
		g.histOk = false;
	}
	// memory: noise 128^3 + mips, 32^3 + mips; two histories and the march, 12 bytes a pixel each
	const double mb = ( 128.0 * 128 * 128 * 8 / 7 + 32.0 * 32 * 32 * 8 / 7 + ( 2.0 * hw * hh + double( mw ) * mh ) * 12.0 ) / 1048576.0;
	QString reds;
	for ( const char * w : { "noreproj", "nooctaves", "nocal", "everypixel", "noms", "nodepth", "notint", "notop", "wind0",
			  "display", "firstpaint", "lookdevback", "tintname", "fuslight", "nolightlod", "nodetailskip", "norestup", "closeshare" } )
		if ( red( w ) )
			reds += QStringLiteral( ",RED=%1" ).arg( QLatin1StringView( w ) );
	if ( b.variety ) {	// lane CLOUD5: the echo a row's notes need to prove the twins drew (absent when Off)
		for ( const char * w : { "nocurl", "shortlight", "ign" } )
			if ( red( w ) )
				reds += QStringLiteral( ",RED=%1" ).arg( QLatin1StringView( w ) );
		reds += QStringLiteral( ",variety=type %1+-%2 lowtop %3km light %4km" ).arg( double( b.var.type ), 0, 'f', 3 )
			.arg( double( b.var.spread ), 0, 'f', 3 ).arg( double( b.topKm[0] - b.baseKm[0] ), 0, 'f', 2 )
			.arg( double( varLightKm( b, pr ) ), 0, 'f', 2 );
		// lane CLOUD6d: the echo a row's notes need (the profile set, or the old type swing as the red)
		reds += wwCloudVolProfileSet() ? QStringLiteral( ",profileset=one" ) : QStringLiteral( ",RED=typemix" );
		reds += wwCloudVolTypeRule() ? QStringLiteral( ",typerule=thundersound" ) : QStringLiteral( ",RED=thunderbyte" );	// lane CLOUDTYPE2
		if ( wwCloudVolTypeRule() )	// lane CLOUDTYPE3
			reds += wwCloudVolPrecipRule() ? QStringLiteral( ",precip=mnam" ) : QStringLiteral( ",RED=rainflag" );
	}
	if ( d.accum ) {	// lane CLOUDBAND1: the echo a row's notes need to prove the accumulation drew (absent when Off)
		for ( const char * w : { "noaccum", "noclamp" } )
			if ( red( w ) )
				reds += QStringLiteral( ",RED=%1" ).arg( QLatin1StringView( w ) );
		if ( !b.variety && red( "ign" ) )
			reds += QStringLiteral( ",RED=ign" );
		reds += QStringLiteral( ",accum=%1%2" ).arg( double( d.accAlpha ), 0, 'f', 3 )
			.arg( g.blue ? QString() : QStringLiteral( " (no blue noise: IGN)" ) );
	} else {
		reds += QStringLiteral( ",RED=accumoff" );	// lane CLOUDBAND2: the old path is the red now (WW_CLOUDVOL_ACCUM=0)
	}
	// lane CLOUD6g: the echoes a row's notes need (Change Clamp acts only with Accumulation)
	reds += d.moveClamp ? QStringLiteral( ",moveclamp=box" ) : QStringLiteral( ",RED=staleread" );
	if ( d.accum )
		reds += d.changeClamp ? QStringLiteral( ",changeclamp=%1+%2sd" ).arg( double( V::kChangeReset ), 0, 'f', 4 )
			.arg( double( V::kChangeResetSd ), 0, 'f', 2 )
			: QStringLiteral( ",RED=looseclamp" );
	if ( d.accum ) {	// lane CLOUD6h: the echoes a row's notes need
		reds += d.histAge ? QStringLiteral( ",histage=%1x%2" ).arg( double( V::kHistAgeOld ), 0, 'f', 0 )
			.arg( double( V::kAgeChangeK ), 0, 'f', 2 ) : QStringLiteral( ",RED=noage" );
		reds += d.litClamp ? QStringLiteral( ",litclamp=%1" ).arg( double( V::kLitReset ), 0, 'f', 3 )
			: QStringLiteral( ",RED=litblind" );
	}
	reds += d.topColumn ? QStringLiteral( ",topcolumn=on" ) : QStringLiteral( ",RED=toptaps" );	// lane CLOUDLIGHT1
	if ( !d.moreSteps && ( s.tier == 2 || s.tier == 3 || s.tier == 4 ) )	// lane CLOUDSTEPS1: the step count is in steps=; the red named
		reds += QStringLiteral( ",RED=oldsteps" );
	else if ( d.moreSteps && !d.ultraSteps && s.tier == 4 )	// lane CLOUDSTEPS2
		reds += QStringLiteral( ",RED=ultra96" );
	if ( d.ambDark )	// lane CLOUDBAND1 (b): the echo a row's notes need
		reds += red( "flatamb" ) ? QStringLiteral( ",RED=flatamb" ) : QStringLiteral( ",ambdark=column" );
	else
		reds += QStringLiteral( ",RED=ambdarkoff" );	// lane CLOUDBAND2: the old ramp is the red (WW_CLOUDVOL_AMBDARK=0)
	if ( ok && lightnings().contains( r ) ) {	// lane CLOUD6f: the flash's state, the next strike on the clouds' clock
		const CvLightning & lt = lightnings()[r];
		const QString st = QLatin1StringView( lt.state );
		reds += st == QLatin1StringView( "RED" ) ? QStringLiteral( ",RED=lightning" )
			: lt.share > 0.0f ? QStringLiteral( ",lightning=%1 %2 share %3 next %4s" ).arg( st ).arg( double( lt.level ), 0, 'f', 3 )
				.arg( double( lt.share ), 0, 'f', 2 ).arg( lt.nextS, 0, 'f', 2 )
			: QStringLiteral( ",lightning=%1" ).arg( st );
		if ( lt.share > 0.0f )	// lane LIGHTNING2: the schedule (the DATA law, or CLOUD6f's: the red)
			reds += lt.law ? QStringLiteral( ",lightfreq=%1 every %2s" ).arg( lt.freq ).arg( lt.everyS, 0, 'f', 1 )
				: QStringLiteral( ",lightfreq=off" );	// FIX1031B: the DATA law ships Off (opt-in WW_LIGHTNING_FREQ=1)
		reds += lightningSkyOn() ? QStringLiteral( ",lightsky=on" ) : QStringLiteral( ",RED=lightsky" );
	}
	// lane CLOUD2C: clip = which scene depth ends the march (last = the last paint's, this = this paint's, after the scene)
	const QString clip = sceneOn ? QStringLiteral( "last" ) : g.redo ? QStringLiteral( "this" ) : QStringLiteral( "none" );
	s.last = ok ? QStringLiteral( "volclouds:%1(hist=%2x%3,march=%4x%5,steps=%6,taps=%7,key=%8,map=%9,mem=%10MB,clip=%11,"
								  "wind=%12km/s%13)" )
			.arg( QLatin1StringView( tierName( s.tier ) ) ).arg( hw ).arg( hh ).arg( mw ).arg( mh ).arg( V::marchSteps( s.tier, pr.steps, d.moreSteps, d.ultraSteps ) ).arg( pr.taps )
			.arg( keyK == f.sunK ? QStringLiteral( "sun" ) : QStringLiteral( "moon" ) )
			.arg( m.stub ? QStringLiteral( "stub" ) : QString::number( m.size ) ).arg( mb, 0, 'f', 1 ).arg( clip )
			.arg( double( V::kWindKmS ), 0, 'g', 3 ).arg( reds )
		: refusal( s, why );
	if ( ok && wwCloudFlyTier() > 0 )	// lane CLOUD4
		s.last += QStringLiteral( " fly=" ) + wwCloudFlySummary();
	if ( ok ) {	// SKYLIGHT1 round 2: the path drawing the volume, the cover it reads and where the bands sit
		const float he = m.halfExtent * kUnitKm;
		s.last += QStringLiteral( " path=%1 cover=low %2 mid %3 (map texels x%4) heights=%5 base %6 km square=%7,%8 km +-%9"
								  " apdeck=%10" )
			.arg( wwCloudFlyTier() > 0 ? QStringLiteral( "cloud_fly(march + fly grid)" ) : QStringLiteral( "cloud_march" ) )
			.arg( double( m.band[0].coverage ), 0, 'f', 3 ).arg( double( m.band[1].coverage ), 0, 'f', 3 )
			.arg( double( m.band[0].coverK ), 0, 'f', 3 )
			.arg( wwCloudFlyWorldHeights() ? QStringLiteral( "world" ) : QStringLiteral( "eye" ) )
			.arg( double( m.band[0].baseZ * kUnitKm ), 0, 'f', 2 )
			.arg( double( m.centerX * kUnitKm ), 0, 'f', 1 ).arg( double( m.centerY * kUnitKm ), 0, 'f', 1 ).arg( double( he ), 0, 'f', 0 )
			.arg( d.deckAp[3] > 0.5f ? QStringLiteral( "cover %1 key through %2 sky through %3" ).arg( double( d.deckAp[0] ), 0, 'f', 3 )
					.arg( double( d.deckAp[1] ), 0, 'f', 3 ).arg( double( d.deckAp[2] ), 0, 'f', 3 )
				: red( "apdeck" ) ? QStringLiteral( "RED" ) : QStringLiteral( "none" ) );
	}
	if ( ok )	// MODULES1 10c: the volume tiers have no counterpart in the Fusion Shaders cloud model
		s.last += QStringLiteral( " fusion=none(the volume tiers have no Fusion Shaders counterpart: left as they are)" );
	drew << s.last;
	return ok;
}

void wwCloudVolSceneDepth( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() ) {
		if ( !scene )
			return;
		int w = 0, h = 0;
		WwVkPresent::toneFrameSize( w, h );
		if ( w > 0 && h > 0 )
			wwCloudVolSceneDepthNative( scene, WwVkPresent::toneFrameDsKey(), w, h );
		return;
	}
	if ( !scene || !scene->renderer || !gpus().contains( scene->renderer ) )
		return;
	Renderer * r = scene->renderer;
	CvGpu & g = gpus()[r];
	g.sceneTex = 0;
	if ( cs().tier < 2 || !g.drewNow || red( "nodepth" ) ) {
		g.redo = false;
		return;
	}
	g.sceneTex = wwCellHdrDepthMax( scene );
	if ( !g.sceneTex ) {
		g.redo = false;
		return;
	}
	wwCellHdrFrameSize( g.sceneW, g.sceneH );
	g.sceneFrame = g.frame;	// the next draw's frame number: a live march reads it one frame late
	sceneZOf( scene, g );
	redoWithDepth( r, g );	// lane CLOUD2C: a harness paint, or the first: this frame's depth ends the march
	/* lane CLOUD2C: the clouds in front of the scene go into the linear frame before the tone map, so the cell's
	 * imagespace treats them as it treats the terrain behind them. Red display: CLOUD2B's pass after the tone map. */
	if ( !red( "display" ) ) {
		frontPass( r, g, 2 );
		g.drewNow = false;
	}
}

void wwCloudVolFront( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || !gpus().contains( scene->renderer ) )
		return;
	CvGpu & g = gpus()[scene->renderer];
	const bool go = g.drewNow && g.sceneTex && !red( "nodepth" ) && !wwCellUnderwaterHidesClouds();
	g.drewNow = false;
	if ( go ) {
		WwVkPresent::toneFlush();	// lane VKPOST2: blended over the tone-mapped view
		frontPass( scene->renderer, g, 1 );	// the red display (CLOUD2B); red nodepth: behind all geometry, as CLOUD2
	}
}

void wwCloudVolLookdevFront( Scene * scene )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || !gpus().contains( scene->renderer ) )
		return;
	Renderer * r = scene->renderer;
	CvGpu & g = gpus()[r];
	const bool drew = g.drewNow;
	g.drewNow = false;
	g.sceneTex = 0;
	if ( !drew || cs().tier < 2 || red( "nodepth" ) || red( "lookdevback" ) || !scene->grabEffectDepth()
		|| !scene->fxDepthTexId ) {
		g.redo = false;
		return;	// red lookdevback: CLOUD2B's single-NIF order (the volume behind all geometry)
	}
	g.sceneTex = scene->fxDepthTexId;	// the opaque depth the soft effects read (Scene::grabEffectDepth)
	g.sceneW = scene->fxDepthTexW;
	g.sceneH = scene->fxDepthTexH;
	g.sceneFrame = g.frame;
	sceneZOf( scene, g );
	redoWithDepth( r, g );
	frontPass( r, g, 1 );	// display space, as every other lookdev draw over the backdrop
}

WwCloudVolNativeKeys wwCloudVolNativeKeys()
{
	WwCloudVolNativeKeys out;
	const auto it = gpus().constFind( nullptr );
	if ( it == gpus().constEnd() )
		return out;
	const CvGpu & g = *it;
	const std::uintptr_t kNoise = reinterpret_cast<std::uintptr_t>( g.inKeys.get() );
	out.shapeKey = g.shape.shared ? kNoise : 0;
	out.detailKey = g.detail.shared ? ( kNoise + 1 ) : 0;
	out.blueKey = g.blueKey;
	if ( g.histOk && g.hist[g.frontHist].shared ) {
		out.histColKey = g.hist[g.frontHist].key;
		out.histDepKey = g.hist[g.frontHist].key + 1;
		out.histW = g.hist[g.frontHist].w;
		out.histH = g.hist[g.frontHist].h;
		out.valid = true;
	}
	return out;
}

/* Wave 282D: the drawn channel of a cloud-to-ground strike (cloudbolt.h, Fusion VolumetricCloudsBoltVSPS) into the tone
 * frame over the scene, depth tested against it, blended ONE + ONE (vkbolt's strips' pass: SRC_ALPHA / ONE at alpha 1).
 * Red WW_CLOUDVOL_RED=nobolt: no channel (the flash lights the clouds alone, as before). Pure-Vulkan view only. */
static void boltNative( Scene * scene, const CvGpu & g, const CvLightning & lt, int w, int h )
{
	namespace B = WwCloudBolt;
	static QString said;
	auto say = [&]( const QString & line ) {
		if ( line != said ) {
			said = line;
			std::fprintf( stderr, "volclouds bolt: %s\n", qPrintable( line ) );
		}
	};
	if ( red( "nobolt" ) || !lt.on || lt.strikeS < 0.0 || lt.sunK <= 0.0f || !scene ) {
		if ( !red( "nobolt" ) && !lt.on )
			say( QStringLiteral( "dark (share %1, next strike %2 s)" ).arg( double( lt.share ), 0, 'f', 2 ).arg( lt.nextS, 0, 'f', 3 ) );
		return;
	}
	const std::uint32_t key = B::keyOf( lt.strikeS );
	if ( !B::groundStrike( key ) ) {
		say( QStringLiteral( "in-cloud strike at %1 s (no channel; next strike %2 s)" ).arg( lt.strikeS, 0, 'f', 3 ).arg( lt.nextS, 0, 'f', 3 ) );
		return;
	}
	const FloatVector4 * pm = scene->activeProjection();
	if ( !pm )
		return;
	// the profile across the strip, once (64 x 1 RGBA8)
	static std::uint64_t profile = 0;
	if ( !profile ) {
		static std::uint8_t texels[B::kProfileN * 4];
		B::profileTexels( texels );
		WwVkPresent::DirectTexMip mip;
		mip.data = texels;
		mip.bytes = sizeof( texels );
		mip.w = B::kProfileN;
		mip.h = 1;
		std::string why;
		profile = WwVkPresent::directTexUpload( 0x57570b017ull, 37u /* R8G8B8A8_UNORM */, B::kProfileN, 1, 1, false, &mip, 1, nullptr,
			false, why );
		if ( !profile ) {
			say( QStringLiteral( "the profile texture failed: %1" ).arg( QString::fromStdString( why ) ) );
			return;
		}
	}
	// the camera: eye (world units), rotation world -> view, scale (cameraOf's)
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float eye[3] = { 0, 0, 0 };
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			eye[i] -= vt.rotation( j, i ) * vt.translation[j] / sc;
	const float mPerUnit = kUnitKm * 1000.0f;
	// the strike in world km (cameraOf turns the clouds' frame by -envDeg about +Z: turn it back)
	float sx = lt.f.src[0], sy = lt.f.src[1];
	const float envDeg = wwLookdevEnvRotation();
	if ( std::fabs( envDeg ) > 1e-4f ) {
		const float rad = -envDeg * ( 3.14159265358979323846f / 180.0f );
		const float cs = std::cos( rad ), sn = std::sin( rad );
		const float x = sx, y = sy;
		sx = x * cs + y * sn;
		sy = -x * sn + y * cs;
	}
	// the channel in metres, camera-relative: from the deck's base over the strike to the ground (world z 0)
	const float eyeM[3] = { eye[0] * mPerUnit, eye[1] * mPerUnit, eye[2] * mPerUnit };
	const float strikeM[2] = { sx * 1000.0f - eyeM[0], sy * 1000.0f - eyeM[1] };
	const float from[3] = { strikeM[0], strikeM[1], lt.baseKm * 1000.0f - eyeM[2] };
	float to[3];
	B::groundEnd( strikeM, key, to );
	to[2] -= eyeM[2];
	static std::vector<std::vector<B::Node>> channels;
	static std::uint32_t builtFor = 0;
	static float builtFrom[3] = {};
	if ( builtFor != key || builtFrom[0] != from[0] || builtFrom[1] != from[1] || builtFrom[2] != from[2] ) {
		B::build( from, to, key, channels );
		builtFor = key;
		std::memcpy( builtFrom, from, sizeof( builtFrom ) );
	}
	const float mToView = sc / mPerUnit;
	auto toView = [&]( const float p[3], float o[3] ) {
		for ( int i = 0; i < 3; i++ )
			o[i] = sc * ( vt.rotation( i, 0 ) * p[0] + vt.rotation( i, 1 ) * p[1] + vt.rotation( i, 2 ) * p[2] ) / mPerUnit;
	};
	const float p11 = pm[1][1];
	const float pixAngle = 2.0f * std::atan( 1.0f / std::max( p11, 1e-4f ) ) / float( std::max( h, 1 ) );
	/* the radiance: Fusion's 40 x the pulse x SunColor, the KEY light (the sun, at night the moon: a white surface under
	 * it shows E / pi, so the core is 40 pi x that surface); ours 40 x the pulse x the march's key (keyLight: the sun
	 * above -0.1, else the moon's direct light). Linear, like the front composite's front 2 output: the frame's one tone
	 * map applies the exposure. */
	(void)g;
	const auto rd = redos().constFind( nullptr );
	const float keyK = rd != redos().constEnd() && rd->keyK > 0.0f ? rd->keyK : lt.sunK;
	const float radiance = B::kRadiance * std::min( lt.level * lt.gain, 2.0f ) * keyK;
	static std::vector<float> pos, col, uv;
	const int n = B::strips( channels, toView, mToView, pixAngle, radiance, pos, col, uv );
	if ( n < 3 )
		return;
	static WwVkPresent::BoltRun t;
	t = WwVkPresent::BoltRun();
	t.w = w;
	t.h = h;
	t.vp[0] = 0;
	t.vp[1] = 0;
	t.vp[2] = w;
	t.vp[3] = h;
	t.color = 0u;
	t.n = n;
	t.pos = pos.data();
	t.col = col.data();
	t.uv = uv.data();
	NifSkopeOpenGLContext::GlobalUniforms gu {};
	std::memcpy( &gu.projectionMatrix[0][0], pm, sizeof( FloatVector4 ) * 4 );
	gu.toneMapScale = 1.0f;
	gu.brightnessScale = 1.0f;
	gu.viewportDimensions[2] = w;
	gu.viewportDimensions[3] = h;
	std::memcpy( t.global, &gu, std::min<std::size_t>( sizeof( gu ), sizeof( t.global ) ) );
	static const float kIdentity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };	// the vertices are in view space
	std::memcpy( t.vsLoose, kIdentity, sizeof( kIdentity ) );
	for ( int k = 0; k < 2; k++ ) {	// t0 the profile; t1 (GreyscaleMap, unread: the palette flags are 0) the same view
		t.tex[k].directTexHandle = profile;
		t.tex[k].sampler = WwVkPresent::kFxLinearClamp;
	}
	t.depthFunc = 0x0203;	// GL_LEQUAL: vkbolt flips it for Reverse-Z
	t.cullFace = 0;
	auto rowOf = [&]( const float p[3] ) {	// the window row (0 = top) and the clip w of a channel point
		float v[3];
		toView( p, v );
		float c[4];
		for ( int r = 0; r < 4; r++ )
			c[r] = pm[0][r] * v[0] + pm[1][r] * v[1] + pm[2][r] * v[2] + pm[3][r];
		return QStringLiteral( "row %1 w %2 z/w %3" ).arg( c[3] > 0.0f ? ( 0.5f - 0.5f * c[1] / c[3] ) * float( h ) : -1.0f, 0, 'f', 1 )
			.arg( double( c[3] ), 0, 'g', 4 ).arg( c[3] != 0.0f ? double( c[2] / c[3] ) : 0.0, 0, 'g', 4 );
	};
	std::string why;
	// the line changes with the strike and the camera, not the pulse (which changes every frame of the strokes)
	if ( WwVkPresent::boltRun( t, why ) )
		say( QStringLiteral( "[top %1; ground %2] " ).arg( rowOf( from ), rowOf( to ) ) + QStringLiteral( "channel at %1 s: %2 vertices, strike %3,%4 km" ).arg( lt.strikeS, 0, 'f', 3 ).arg( n )
				.arg( double( sx ), 0, 'f', 2 ).arg( double( sy ), 0, 'f', 2 )
				+ QStringLiteral( ", key %1 (day %2), deck base %3 km, eye %4 km" ).arg( double( keyK ), 0, 'g', 4 ).arg( double( lt.sunK ), 0, 'g', 4 )
					.arg( double( lt.baseKm ), 0, 'f', 3 ).arg( double( eyeM[2] ) / 1000.0, 0, 'f', 3 ) );
	else
		say( QStringLiteral( "refused: %1" ).arg( QString::fromStdString( why ) ) );
}

void wwCloudVolSceneDepthNative( Scene * scene, std::uintptr_t sceneDepthKey, int w, int h )
{
	if ( !scene || !gpus().contains( nullptr ) )
		return;
	CvGpu & g = gpus()[nullptr];
	g.sceneKey = 0;
	if ( cs().tier < 2 || !g.drewNow || red( "nodepth" ) || !sceneDepthKey || w <= 0 || h <= 0 ) {
		g.redo = false;
		return;
	}
	// Wave 278: For small standalone NIFs far below the cloud deck (e.g. < 500 m vs 1.8 km cloud base),
	// no cloud can ever appear in front of scene geometry — skip the 4x MSAA depth resolve + second frontNative pass.
	if ( !g.redo ) {
		const WwCloudMap & cm = wwCloudMap();
		const BoundSphere bs = scene->bounds();
		const float sceneTopZ = bs.center[2] + bs.radius;
		const float cloudBaseZ = cm.valid ? std::min( cm.band[0].baseZ, cm.band[1].baseZ ) : 126000.0f;
		if ( bs.radius < 20000.0f && sceneTopZ + 5000.0f < cloudBaseZ ) {
			g.drewNow = false;
			return;
		}
	}
	// Wave 150D / 151B: resolve MSAA HDR depth into a 1x shared D24S8 target only when samples > 1 (VUID-02699)
	int dw = 0, dh = 0, dSamples = 1;
	unsigned int dFmt = 0;
	const bool isMsaa = wwCellHdrDepthSpec( scene, dw, dh, dSamples, dFmt ) && dSamples > 1;
	if ( isMsaa ) {
		static int g_cloudSceneDepth1xKey = 0;
		const std::uintptr_t resolvedKey = reinterpret_cast<std::uintptr_t>( &g_cloudSceneDepth1xKey );
		std::string resWhy;
		if ( WwVkPresent::sharedTargetNative( resolvedKey, 0, w, h, 1, 0x88F0u, resWhy )
			&& WwVkPresent::sharedCopyOrResolveNative( sceneDepthKey, resolvedKey, true, resWhy ) )
			g.sceneKey = resolvedKey;
		else
			g.sceneKey = sceneDepthKey;
	} else {
		g.sceneKey = sceneDepthKey;
	}
	g.sceneW = w;
	g.sceneH = h;
	g.sceneFrame = g.frame;
	sceneZOf( scene, g );
	if ( g.redo ) {
		g.redo = false;
		const auto it = redos().constFind( nullptr );
		const WwAtmoFrame & f = wwAtmoFrame();
		const WwCloudMap & m = wwCloudMap();
		if ( it != redos().constEnd() && it->ok && f.valid && m.valid )
			runCloudNative( g, *it, f, m, g.sceneKey );
	}
	if ( !red( "display" ) ) {
		const auto lit = lightnings().constFind( nullptr );
		frontNative( g, lit != lightnings().constEnd() ? *lit : CvLightning(), g.prevCam, g.prevKm, g.sceneKey, w, h, 1 );
		boltNative( scene, g, lit != lightnings().constEnd() ? *lit : CvLightning(), w, h );	// Wave 282D
		g.drewNow = false;
	}
}
