#include "features/clouds/cloudshadow.h"
#include "features/clouds/cloudshadowmath.h"
#include "features/clouds/cloudfusionlaw.h"	// MODULES1 10b-7: the map mode's law and its constants
#include "features/clouds/cloudsheetmath.h"	// MODULES1 10c: the sheets of that model, the host half
#include "features/weather/weatherrecx.h"	// MODULES1 10c: the weather .recx clouds block feeds the law
#include "features/clouds/cloudmap.h"
#include "features/clouds/cloudvol.h"
#include "features/clouds/cloudfly.h"	// SKYLIGHT1 round 3: where the bands sit (the anchor line)
#include "features/sky/atmomath.h"
#include "gl/cellunits.h"
#include "gl/celluniform.h"	// lane CELLUNI2
#include "gl/celllights.h"
#include "gl/glscene.h"
#include "gl/lookdevstage.h"
#include "gl/renderer.h"
#include "harnesswindow.h"
#include "wwswitch.h"

#include <QElapsedTimer>
#include <QHash>
#include <QSettings>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "features/clouds/cloudshadowslice.h"	// lane PERFFIX3: the time-sliced rebuild
#include "features/vkframe/vkcloudshadow.h"	// lane VKCLOUD3: the map's rows on the Vulkan view
#include "features/vkframe/vkairinject.h"	// Wave 150D.3B: FxNativePack for zero-GL native b31 packing

#include <chrono>
#include <string>

// lane CLOUD3: the clouds' Beer shadow map (cloudshadow.h). The build is res/shaders/features/clouds/cloud_shadowmap.frag.

namespace
{

namespace M = WwCloudShadowMath;
constexpr const char * kKey = "Settings/Render/Scene/Cloud Shadows";
constexpr GLenum kTimeElapsed = 0x88BF;	// GL_TIME_ELAPSED
constexpr double kSigma = 40.0;	// cloud_common.glsl kCvSigma
constexpr int kAmortize = 16;	// a refresh rebuilds size/16 rows a frame (a full rebuild when the fit moves)
constexpr int kGiEvery = 30;	// frames between the probe GI's readbacks

struct Preset
{
	int size, steps;
	bool tail;	// the far air's cloud taps (the aerial perspective)
};

// Low 512 from the map; Medium 512 / 12 steps; High 1024 / 16; Ultra 1024 / 16 + the air tail (BRIEF_CLOUD3)
const Preset & preset( int tier )
{
	static const Preset p[5] = { { 512, 12, false }, { 512, 0, false }, { 512, 12, false }, { 1024, 16, false },
		{ 1024, 16, true } };
	return p[std::clamp( tier, 0, 4 )];
}

const char * tierName( int t )
{
	static const char * n[5] = { "off", "low", "medium", "high", "ultra" };
	return n[std::clamp( t, 0, 4 )];
}

struct CsState
{
	bool init = false;
	quint64 liveGen = 0;
	int tier = 0;
	bool pinned = false;
	bool follow = false;	// MODULES1 10b-1: no stored step, the row follows the clouds' own step
	int chosen = 0;	// the row's own step (1..4), 0 = none; the step in use is never under the clouds' own
	QString last;
	std::atomic<float> gi{ 1.0f };
};

CsState & cs()
{
	static CsState s;
	if ( !s.init || wwSwitchMovedFor( s.liveGen, { "WW_CLOUDSHADOW", "WW_CLOUDVOL" } ) ) {
		s.init = true;
		s.liveGen = wwSwitchGen();
		s.pinned = false;
		s.follow = false;
		const QString e = wwEnvStr( "WW_CLOUDSHADOW" ).trimmed().toLower();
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
			/* MODULES1 round 10 (bungo 11-11: "Cloud shadows always need to be on"): with no saved choice and no pin
			 * the row starts at the clouds' own step (Volume Clouds Low or Off, the 2D layers: Low, the Cloud Map's
			 * field; Medium and up: the same step). It was Off: red WW_CLOUDSHADOW_DEFAULT_RED=1. A saved choice stays. */
			/* MODULES1 10b-1: a stored 0 no longer means Off. The row's lowest choice is "Follows Clouds": stored 0 (an
			 * Off saved by an older build included) and no stored value both follow the clouds' own step, every frame.
			 * Off is left only as the pin WW_CLOUDSHADOW=off, a harness scope, or the red (stored 0 = Off again). */
			s.tier = std::clamp( QSettings().value( QLatin1StringView( kKey ), 0 ).toInt(), 0, 4 );
			s.follow = s.tier == 0 && wwEnvStr( "WW_CLOUDSHADOW_DEFAULT_RED" ).trimmed() != QLatin1StringView( "1" );
			s.chosen = s.tier;
		}
	}
	if ( s.follow )
		s.tier = std::clamp( wwCloudVolTier(), 1, 4 );
	else if ( !s.pinned && s.chosen > 0 && wwEnvStr( "WW_CLOUDSHADOW_DEFAULT_RED" ).trimmed() != QLatin1StringView( "1" ) )
		s.tier = std::max( s.chosen, std::clamp( wwCloudVolTier(), 1, 4 ) );	// a chosen step is a floor: at least the clouds' own
	return s;
}

bool red( const char * word )
{
	const QString r = wwEnvStr( "WW_CLOUDSHADOW_RED" ).trimmed().toLower();
	for ( const QString & w : r.split( QChar( ',' ), Qt::SkipEmptyParts ) )
		if ( w.trimmed() == QLatin1StringView( word ) )
			return true;
	return false;
}

namespace SH = WwCloudSheetMath;
static_assert( WwCellUnit::CloudSheetBlend == WwCellUnit::CloudSheetBase + SH::kMaxSheets, "the sheets' units are one run" );

// MODULES1 10c: the sheets law's inputs: the weather .recx clouds block (weatherrecx.h) over cloudfusionlaw.h
struct LawIn
{
	float opacity = WwCloudFusionLaw::kOpacity, strength = WwCloudFusionLaw::kStrength;
	float exponent = WwCloudFusionLaw::kLayerDensity, deck = WwCloudFusionLaw::kDeckUnits;
	bool file[4] = {};
};

LawIn lawIn()
{
	LawIn l;
	if ( red( "norecx" ) )
		return l;
	const WwWeatherRecx & wx = wwWeatherRecx();
	if ( wx.shadowOpacity >= 0.0f ) {
		l.opacity = std::clamp( wx.shadowOpacity, 0.0f, 1.0f );
		l.file[0] = true;
	}
	if ( wx.shadowStrength >= 0.0f ) {
		l.strength = std::clamp( wx.shadowStrength, 0.0f, 8.0f );
		l.file[1] = true;
	}
	if ( wx.shadowLayerDensity >= 0.0f ) {	// percent: the exponent on a layer's alpha = 100 / percent
		l.exponent = 100.0f / std::clamp( wx.shadowLayerDensity, 25.0f, 400.0f );
		l.file[2] = true;
	}
	if ( wx.shadowDeck >= 0.0f ) {	// metres -> world units
		l.deck = std::clamp( wx.shadowDeck, 200.0f, 20000.0f ) * 0.001f / WwAtmoMath::kUnitKm;
		l.file[3] = true;
	}
	return l;
}

// MODULES1 10c: the sheets of this frame's map rows (cloud_shadowmap.frag csSheet*); n 0 = 10b's band law
struct SheetSet
{
	int n = 0, taps = 1;
	bool hex = false;
	float a[SH::kMaxSheets][4] = {}, b[SH::kMaxSheets][4] = {}, c[SH::kMaxSheets][4] = {};
	QString sig;	//!< a change of it rebuilds the map whole (the casting layers, their textures, taps, hex)
	QString note;	//!< the status line's part
};

/*! one sheet a weather cloud layer: the layer's dome mesh is fitted as a flat sheet (cloudsheetmath.h fit), the
 *  highest shell sits at the deck, the others at their share; the densest layers cast (the step's count). The
 *  layers' textures are bound here (units CloudSheetBase.., CloudSheetBlend.. during a weather change). The scroll
 *  and the alphas are this frame's: the rolling rows follow them (as the band law follows the Cloud Map). */
SheetSet sheetsOf( Scene * scene, Renderer * r, const CsState & s, const LawIn & law, GLint units )
{
	SheetSet o;
	auto none = [&o]( const QString & why ) {
		o.n = 0;
		o.sig.clear();
		o.note = QStringLiteral( " sheets=0(band_law_of_10b:%1)" ).arg( why );
		return o;
	};
	if ( red( "bandsheets" ) )
		return none( QStringLiteral( "red=bandsheets" ) );
	if ( units < WwCellUnit::CloudSheetBlend + SH::kMaxSheets )
		return none( QStringLiteral( "too_few_texture_units" ) );
	QVector<WwCloudLayerIn> layers;
	QString key, why;
	float eye[3] = {};
	if ( !wwLookdevCloudLayers( scene, layers, key, eye, &why ) )
		return none( QStringLiteral( "no_layers," ) + why );
	if ( layers.isEmpty() )
		return none( QStringLiteral( "no_active_layer" ) );
	static QString fitKey;
	static SH::Fit fits[32];
	static float zmax = 0.0f;
	static unsigned tick = 0;
	if ( fitKey != key || ( zmax <= 0.0f && ++tick % 60 == 0 ) ) {	// per weather (and again while no mesh fitted)
		fitKey = key;
		zmax = 0.0f;
		for ( int i = 0; i < 32; i++ ) {
			WwCloudLayerIn io;
			io.layer = i;
			fits[i] = SH::Fit();
			if ( wwLookdevCloudMesh( scene, io ) && io.pos && io.uv && io.nv > 0 )
				fits[i] = SH::fit( io.pos, io.uv, io.col, io.nv );
			if ( fits[i].valid )
				zmax = std::max( zmax, fits[i].zenithHeight );
		}
	}
	const bool noDensity = red( "nodensity" );
	const float ex = noDensity ? 1.0f : law.exponent;
	SH::Candidate cand[32];
	const WwCloudLayerIn * by[32] = {};
	int nc = 0;
	QStringList rej;
	for ( const WwCloudLayerIn & L : std::as_const( layers ) ) {
		if ( L.layer < 0 || L.layer > 31 || by[L.layer] )
			continue;
		const SH::Fit & f = fits[L.layer];
		if ( !f.valid ) {
			rej << QStringLiteral( "L%1:%2" ).arg( L.layer ).arg( QLatin1StringView( SH::rejectName( f.reject ) ) );
			continue;
		}
		by[L.layer] = &L;
		cand[nc++] = { L.layer, f.capAlpha * SH::layerAlpha( L.alpha, ex ) };
	}
	const QString rejNote = rej.isEmpty() ? QString() : QStringLiteral( " rejected=" ) + rej.join( QChar( ',' ) );
	// the step: the model's own default (Medium) while the row follows the clouds, else the row's step
	const int step = s.follow ? 2 : std::clamp( s.tier, 1, 4 );
	SH::Axes ax = SH::preset( step );
	const bool noTaps = red( "notaps" ), noHex = red( "nohex" ), noScroll = red( "noscroll" );
	if ( noTaps )
		ax.taps = 1;
	if ( noHex )
		ax.hex = false;
	int pick[SH::kMaxSheets];
	const int n = SH::select( cand, nc, ax.layers, pick );
	if ( n <= 0 )
		return none( QStringLiteral( "no_layer_fits_a_sheet" ) + rejNote );
	auto fn = r->fn;
	const float unitKm = WwAtmoMath::kUnitKm;
	QStringList parts;
	GLint minf = 0;
	o.sig = QStringLiteral( "%1/%2/%3" ).arg( n ).arg( ax.taps ).arg( ax.hex ? 1 : 0 );
	for ( int i = 0; i < n; i++ ) {
		const WwCloudLayerIn & L = *by[pick[i]];
		const SH::Fit & f = fits[L.layer];
		const float alt = SH::altitude( f.zenithHeight, zmax, law.deck );
		float off[2];
		if ( !SH::worldMap( f, alt, o.a[i], off ) )
			return none( QStringLiteral( "L%1:no_world_map" ).arg( L.layer ) + rejNote );
		o.b[i][0] = off[0] + ( noScroll ? 0.0f : L.uvOffset[0] );
		o.b[i][1] = off[1] + ( noScroll ? 0.0f : L.uvOffset[1] );
		o.b[i][2] = alt * unitKm;
		o.b[i][3] = std::clamp( f.capAlpha * SH::layerAlpha( L.alpha, ex ), 0.0f, 1.0f );
		o.c[i][1] = SH::kHexCellsPerTile;
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CloudSheetBase + i ) );
		if ( scene->bindTexture( QStringView( L.tex ), true ) <= 0 )
			return none( QStringLiteral( "L%1:texture_did_not_resolve" ).arg( L.layer ) + rejNote );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
		if ( i == 0 )
			fn->glGetTexParameteriv( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &minf );
		bool blend = false;
		if ( L.texBlend > 0.0f && !L.tex2.isEmpty() ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CloudSheetBlend + i ) );
			if ( scene->bindTexture( QStringView( L.tex2 ), true ) > 0 ) {
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT );
				fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT );
				blend = true;
				o.c[i][0] = std::clamp( L.texBlend, 0.0f, 1.0f );
			}
		}
		o.sig += QChar( '|' ) + QString::number( L.layer ) + QChar( ':' ) + L.tex + QChar( ':' ) + ( blend ? L.tex2 : QString() );
		parts << QStringLiteral( "L%1@%2km:a=%3" ).arg( L.layer ).arg( double( o.b[i][2] ), 0, 'f', 2 )
			.arg( double( o.b[i][3] ), 0, 'f', 2 );
	}
	o.n = n;
	o.taps = ax.taps;
	o.hex = ax.hex;
	auto src = [&law]( int i ) { return law.file[i] ? QStringLiteral( "file" ) : QStringLiteral( "default" ); };
	QStringList reds;
	for ( const char * w : { "notaps", "nohex", "nodensity", "norecx", "noscroll" } )
		if ( red( w ) )
			reds << QLatin1StringView( w );
	o.note = QStringLiteral( " sheets=%1/%2[%3]" ).arg( n ).arg( nc ).arg( parts.join( QChar( ',' ) ) )
		+ QStringLiteral( " taps=%1 hex=%2 exponent=%3(%4)" ).arg( ax.taps ).arg( ax.hex ? 1 : 0 ).arg( double( ex ), 0, 'f', 3 )
			.arg( noDensity ? QStringLiteral( "red=nodensity" ) : QStringLiteral( "applied" ) )
		+ QStringLiteral( " step=%1(%2)" ).arg( QLatin1StringView( SH::presetName( step ) ) )
			.arg( s.follow ? QStringLiteral( "the_model_default_while_following" ) : QStringLiteral( "row_step" ) )
		+ QStringLiteral( " penumbra=sun_disc(tan_radius=%1,from=eye_height) parallax=texel_sun_line anchor=world"
			" above_receiver=map_height_ramp mips=%2" ).arg( double( SH::kTanSunRadius ), 0, 'f', 5 )
			.arg( minf >= 0x2700 && minf <= 0x2703 ? QStringLiteral( "yes" ) : QStringLiteral( "no" ) )
		+ QStringLiteral( " values=opacity:%1(%2),strength:%3(%4)" ).arg( double( law.opacity ), 0, 'f', 2 ).arg( src( 0 ) )
			.arg( double( law.strength ), 0, 'f', 2 ).arg( src( 1 ) )
		+ QStringLiteral( ",layerDensity_exponent:%1(%2),deck_km:%3(%4)" ).arg( double( law.exponent ), 0, 'f', 3 ).arg( src( 2 ) )
			.arg( double( law.deck * unitKm ), 0, 'f', 3 ).arg( src( 3 ) )
		+ ( reds.isEmpty() ? QString() : QStringLiteral( " reds=" ) + reds.join( QChar( ',' ) ) ) + rejNote;
	return o;
}

struct CsGpu
{
	QString sheetSig;	// MODULES1 10c: the sheets the front map was built with
	GLuint fbo = 0, tex = 0;
	// lane PERFFIX3: the back map, built size/16 rows a frame under a moved fit, then swapped in (cloudshadowslice.h)
	GLuint fbo2 = 0, tex2 = 0;
	/* lane VKCLOUD3: while the view is on Vulkan both maps are shared targets of the present device (keys: one byte each
	 * for the renderer's life; sh: the name is the device's, dropped there, never deleted here); swapped with the maps */
	std::uintptr_t key = 0, key2 = 0;
	bool sh = false, sh2 = false;
	bool shareAsk = false;
	WwCloudShadowSlice::State sl;
	M::Basis backBasis{};
	M::Fit backFit{};
	double backLightFromWorld[16] = {};
	quint64 swaps = 0;
	int size = 0;
	bool valid = false;	// every row built under the fit below
	int mode = 0;	// 1 volume, 2 map
	bool redVertical = false;
	bool variety = false;	// lane CLOUD5: built over the Cloud Variety density
	M::Basis basis{};
	M::Fit fit{};
	double lightFromWorld[16] = {};
	quint64 builds = 0;
	float far[3] = { 1, 0.1f, 0 };
	// timing
	GLuint q[2] = { 0, 0 };
	bool pending[2] = { false, false };
	int qcur = 0;
	bool qFull[2] = { false, false };
	double msRows = -1.0, msFull = -1.0;
	quint64 timed = 0;
	// the probe GI's readback
	GLuint pbo = 0;
	GLsync fence = nullptr;
	quint64 fenceBuild = 0;
	int fenceN = 0;
	double fenceZKm = 0.0;
	quint64 frame = 0;
	// lane SEAMCLOUD1: the far value's readback (25 texels spread over the map's inner square), -1 = none yet
	GLuint pboFar = 0;
	GLsync fenceFar = nullptr;
	quint64 fenceFarBuild = 0;
	float farMean = -1.0f;
};

QHash<Renderer *, CsGpu> & gpus()
{
	static QHash<Renderer *, CsGpu> g;
	return g;
}

Renderer * g_last = nullptr;	// the renderer of the last pass (wwCloudShadowValid)

bool ensureOne( NifSkopeOpenGLContext::GLFunctions * fn, GLuint & fbo, GLuint & tex, std::uintptr_t & key, bool & sh, bool share, int n )
{
	if ( !fbo )
		fn->glGenFramebuffers( 1, &fbo );
	if ( sh ) {	// lane VKCLOUD3: the present device's name (or one a shutdown already dropped): not ours to delete
		if ( WwVkPresent::sharedTargetIs( key, tex ) )
			WwVkPresent::sharedTargetDrop( key );
		tex = 0;
		sh = false;
	} else if ( tex ) {
		fn->glDeleteTextures( 1, &tex );
	}
	if ( share ) {
		if ( !key )
			key = reinterpret_cast<std::uintptr_t>( new char );
		unsigned t = 0;
		std::string why;
		sh = WwVkPresent::sharedTarget( key, 0, n, n, 1, GL_RGBA16F, t, why, 1 );
		if ( sh )
			tex = t;
		else
			qInfo().noquote() << "vk cloudshadow: the map stays GL's (" << QString::fromStdString( why ) << ")";
	}
	if ( !sh ) {
		fn->glGenTextures( 1, &tex );
		fn->glBindTexture( GL_TEXTURE_2D, tex );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA16F, n, n, 0, GL_RGBA, GL_FLOAT, nullptr );
	} else {
		fn->glBindTexture( GL_TEXTURE_2D, tex );
	}
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
	fn->glBindTexture( GL_TEXTURE_2D, 0 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, fbo );
	fn->glFramebufferTexture2D( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0 );
	const GLenum one = GL_COLOR_ATTACHMENT0;
	fn->glDrawBuffers( 1, &one );
	return fn->glCheckFramebufferStatus( GL_FRAMEBUFFER ) == GL_FRAMEBUFFER_COMPLETE;
}

bool ensure( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g, int n )
{
	// lane VKCLOUD3: a flipped wish (WW_VKVIEW, red WW_VKVIEW_CLOUDSHADOW_RED=1) or a shared map a shutdown dropped: made again
	const bool share = WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDSHADOW_RED" );
	const bool lost = ( g.sh && !WwVkPresent::sharedTargetIs( g.key, g.tex ) ) || ( g.sh2 && !WwVkPresent::sharedTargetIs( g.key2, g.tex2 ) );
	if ( g.fbo && g.fbo2 && g.size == n && g.shareAsk == share && !lost )
		return true;
	g.shareAsk = share;
	// lane PERFFIX3: the front and the back map (a new size: both made again, the front rebuilt whole)
	const bool ok = ensureOne( fn, g.fbo, g.tex, g.key, g.sh, share, n ) && ensureOne( fn, g.fbo2, g.tex2, g.key2, g.sh2, share, n );
	g.size = n;
	g.valid = false;
	return ok;
}

void quad( Renderer * r )
{
	static const float q[12] = { -1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0 };
	static const std::uint16_t idx[6] = { 0, 1, 2, 2, 1, 3 };
	const float * attrs = q;
	r->drawShape( 4, 3, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, &attrs, idx );
}

/* lane VKCLOUD3: the slice's rows drawn on the present device (vkcloudshadow.inc; WW_VKVIEW=1, red
 * WW_VKVIEW_CLOUDSHADOW_RED=1: GL's quad). cloud_shadowmap's uniforms are set and its units bound as for GL's quad and read
 * back. true: drawn there (GL draws nothing, no timing query); false: GL's quad (the reason on "vk cloudshadow:") */
bool vkRows( NifSkopeOpenGLContext::GLFunctions * fn, NifSkopeOpenGLContext::Program * p, const CsGpu & g, bool intoBack, int n,
	int row0, int rows, bool variety, int mode, int sheetN )
{
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line ) {
		if ( line == said )
			return;
		said = line;
		at = std::chrono::steady_clock::now();
		qInfo().noquote() << line;
	};
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_CLOUDSHADOW_RED" ) ) {
		say( QStringLiteral( "vk cloudshadow: on GL (red WW_VKVIEW_CLOUDSHADOW_RED=1 or the view not on Vulkan)" ) );
		return false;
	}
	static WwVkPresent::CloudShadowRun t;
	t = WwVkPresent::CloudShadowRun();
	std::string why;
	bool drew = false;
	const GLuint tex = intoBack ? g.tex2 : g.tex;
	const std::uintptr_t key = intoBack ? g.key2 : g.key;
	const bool shared = intoBack ? g.sh2 : g.sh;
	if ( variety ) {
		WwVkPresent::cloudShadowOnGl( "Cloud Variety: cloud_shadowmap_v has no Vulkan twin" );
	} else if ( !shared || !WwVkPresent::sharedTargetIs( key, tex ) ) {
		WwVkPresent::cloudShadowOnGl( "the map is GL's own (not a shared target)" );
	} else {
		t.n = n;
		t.row0 = row0;
		t.rows = rows;
		t.key = key;
		/* cloud_shadowmap_view_ps's t64..t66, t67[8], t75[8]; the sheets are read in place through the texture cache's twins
		 * (textures/sky/: gltex.cpp wwSkyTexTwin). Only what this mode samples is read: the volume's noise in mode 1 (made
		 * once: still), the sheets below csSheetN in mode 3; the other slots keep the zero texture (stale units are not read) */
		static const char * const kName[3] = { "cvShape", "cvDetail", "cvMap" };
		static const int kType[3] = { 1, 1, 0 };
		static char twin[3 + 2 * WwVkPresent::kCloudShadowSheets];
		bool ok = true;
		for ( int k = 0; k < 3 && ok; k++ ) {
			if ( k < 2 && mode != 1 )
				continue;
			ok = WwVkPresent::fxTexOf( fn, p->id, kName[k], kType[k], t.tex[k], why );
			t.tex[k].twin = reinterpret_cast<std::uintptr_t>( &twin[k] );
			t.tex[k].still = k < 2;
		}
		for ( int i = 0; i < ( mode == 3 ? std::min( sheetN, WwVkPresent::kCloudShadowSheets ) : 0 ) && ok; i++ ) {
			const std::string a = "csSheetTex[" + std::to_string( i ) + "]", b = "csSheetTex2[" + std::to_string( i ) + "]";
			ok = WwVkPresent::fxTexOf( fn, p->id, a.c_str(), 0, t.sheet[i], why )
				&& WwVkPresent::fxTexOf( fn, p->id, b.c_str(), 0, t.sheet2[i], why );
			t.sheet[i].twin = reinterpret_cast<std::uintptr_t>( &twin[3 + i] );
			t.sheet2[i].twin = reinterpret_cast<std::uintptr_t>( &twin[3 + WwVkPresent::kCloudShadowSheets + i] );
		}
		if ( !ok ) {
			WwVkPresent::cloudShadowOnGl( why.c_str() );
		} else {
			WwVkPresent::fxPack( fn, p->id, WwVkPresent::kT_cloudshadow, int( std::size( WwVkPresent::kT_cloudshadow ) ), t.loose );
			drew = WwVkPresent::cloudShadowRun( t, why );
		}
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeCloudShadowStat();
	static WwVkPresent::FxStat sum;
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.copies += st.copies;
	sum.refusedPacks += st.refusedPacks;	// here: sheets read in place through the texture cache's twins
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	if ( std::chrono::duration<double>( std::chrono::steady_clock::now() - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk cloudshadow: on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk cloudshadow: on Vulkan %1 runs (%2x%2 RGBA16F map, LOAD + the slice's scissor, one draw, one crossing; "
				"%3 pipelines built in %4 ms; %5 input copies; %6 sheets read in place; drawing thread %7 ms, max %8)" ).arg( sum.runs )
				.arg( n ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.copies ).arg( sum.refusedPacks )
				.arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk cloudshadow: on Vulkan wanted, 0 runs drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 runs (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		said.clear();
		say( line );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

//! world (game units) from view: Q = R^T (p - t) / sc, as shadowset.cpp's ussWorldFromView
void worldFromView( const Transform & vt, double m[16] )
{
	const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
	for ( int i = 0; i < 3; i++ ) {
		double k = 0.0;
		for ( int j = 0; j < 3; j++ ) {
			m[j * 4 + i] = double( vt.rotation( j, i ) ) / sc;
			k -= double( vt.rotation( j, i ) ) * double( vt.translation[j] );
		}
		m[12 + i] = k / sc;
	}
	m[3] = m[7] = m[11] = 0.0;
	m[15] = 1.0;
}

//! the map mode's cloud_common.glsl band uniforms (cloudvol.cpp bandsOf, the same numbers); windKm 0: the map
//! mode reads coverage only (the wind moves only the noise). Mode 1 gets the drawn wind from wwCloudVolBindDensity.
void mapUniforms( Renderer * r, NifSkopeOpenGLContext::Program * p, const WwCloudMap & m )
{
	auto fn = r->fn;
	const float u = WwAtmoMath::kUnitKm;
	float base[3], top[3], dens[3];
	for ( int i = 0; i < 3; i++ ) {
		base[i] = m.band[i].baseZ * u;
		top[i] = std::max( m.band[i].topZ * u, base[i] + 1e-3f );
		dens[i] = m.band[i].layers > 0 ? m.band[i].density : 0.0f;
	}
	p->uni3f( "cvBands.baseKm", base[0], base[1], base[2] );
	p->uni3f( "cvBands.topKm", top[0], top[1], top[2] );
	p->uni3f( "cvBands.density", dens[0], dens[1], dens[2] );
	p->uni3f( "cvBands.coverage", m.band[0].coverage, m.band[1].coverage, m.band[2].coverage );
	p->uni1f( "cvBands.sheet", m.band[0].sheet );
	const float he = std::max( m.halfExtent * u, 1e-3f );
	const bool bound = m.tex != 0 && !m.stub;
	p->uni4f( "cvBands.mapRect", FloatVector4( m.centerX * u - he, m.centerY * u - he, 1.0f / ( 2.0f * he ), bound ? 1.0f : 0.0f ) );
	p->uni3f( "cvBands.windKm", 0.0f, 0.0f, 0.0f );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CloudBuildMap ) );
	fn->glBindTexture( GL_TEXTURE_2D, bound ? m.tex : 0 );
	p->uni1i( "cvMap", WwCellUnit::CloudBuildMap );
	// the 3D samplers are unused here, but a sampler left on unit 0 beside another type fails the draw's validation
	p->uni1i( "cvShape", WwCellUnit::CloudBuildShape );
	p->uni1i( "cvDetail", WwCellUnit::CloudBuildDetail );
}

void timeRead( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g, int slot )
{
	if ( !g.pending[slot] )
		return;
	GLuint avail = 0;
	fn->glGetQueryObjectuiv( g.q[slot], GL_QUERY_RESULT_AVAILABLE, &avail );
	if ( !avail )
		return;
	GLuint64 ns = 0;
	fn->glGetQueryObjectui64v( g.q[slot], GL_QUERY_RESULT, &ns );
	( g.qFull[slot] ? g.msFull : g.msRows ) = double( ns ) * 1e-6;
	g.pending[slot] = false;
	if ( ++g.timed % 120 == 1 )
		std::fprintf( stderr, "cloudshadow: gpu rows %.4f ms full %.4f ms (size %d)\n", g.msRows, g.msFull, g.size );
}

//! the probe GI's factor: the mean receiver transmittance over a 5x5 block at the eye, from the last readback
void giRead( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g, CsState & s )
{
	if ( !g.fence )
		return;
	const GLenum w = fn->glClientWaitSync( g.fence, 0, 0 );
	if ( w != GL_ALREADY_SIGNALED && w != GL_CONDITION_SATISFIED )
		return;
	fn->glDeleteSync( g.fence );
	g.fence = nullptr;
	if ( g.fenceBuild != g.builds || !g.valid || g.fenceN <= 0 )
		return;	// the map moved since: the next readback
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pbo );
	const auto * px = static_cast<const float *>( fn->glMapBufferRange( GL_PIXEL_PACK_BUFFER, 0,
		GLsizeiptr( g.fenceN * 4 * sizeof( float ) ), GL_MAP_READ_BIT ) );
	if ( px ) {
		double sum = 0.0;
		for ( int i = 0; i < g.fenceN; i++ )
			sum += M::receiverT( px + i * 4, g.fenceZKm );
		fn->glUnmapBuffer( GL_PIXEL_PACK_BUFFER );
		const double T = sum / g.fenceN;
		const float pub = s.gi.load();
		// 1/32 steps with hysteresis: every change relights the probes (probesky.cpp), so small drifts must not
		if ( std::fabs( T - double( pub ) ) > 1.5 / 32.0 )
			s.gi.store( float( std::clamp( std::round( T * 32.0 ) / 32.0, 0.0, 1.0 ) ) );
	}
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
}

void giIssue( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g, const double eyeW[3] )
{
	const double * L = g.lightFromWorld;
	const double u = L[0] * eyeW[0] + L[4] * eyeW[1] + L[8] * eyeW[2] + L[12];
	const double v = L[1] * eyeW[0] + L[5] * eyeW[1] + L[9] * eyeW[2] + L[13];
	if ( u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0 )
		return;
	const int n = g.size;
	const int x0 = std::clamp( int( u * n ) - 2, 0, n - 5 ), y0 = std::clamp( int( v * n ) - 2, 0, n - 5 );
	if ( !g.pbo ) {
		fn->glGenBuffers( 1, &g.pbo );
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pbo );
		fn->glBufferData( GL_PIXEL_PACK_BUFFER, GLsizeiptr( 25 * 4 * sizeof( float ) ), nullptr, GL_STREAM_READ );
	}
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pbo );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
	fn->glReadBuffer( GL_COLOR_ATTACHMENT0 );
	fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
	fn->glReadPixels( x0, y0, 5, 5, GL_RGBA, GL_FLOAT, nullptr );
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
	g.fence = fn->glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
	g.fenceBuild = g.builds;
	g.fenceN = 25;
	g.fenceZKm = eyeW[2] * double( WwAtmoMath::kUnitKm );
}

/* lane SEAMCLOUD1: the far value from the map itself. Past the map the receivers took the bands' statistical law
 * (bandFarT, or the sheets law on the bands' mean cover), not the law the map was built with, so the same sky read one
 * value inside the map and another past it. Now: the mean of receiverT over a 5 x 5 grid spread over the map's inner
 * 80 %, at the ground (0 km), read back like the GI's. Red WW_CLOUDSHADOW_RED=farbands: the old far value. */
constexpr int kFarGrid = 5;

void farRead( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g )
{
	if ( !g.fenceFar )
		return;
	const GLenum w = fn->glClientWaitSync( g.fenceFar, 0, 0 );
	if ( w != GL_ALREADY_SIGNALED && w != GL_CONDITION_SATISFIED )
		return;
	fn->glDeleteSync( g.fenceFar );
	g.fenceFar = nullptr;
	if ( g.fenceFarBuild != g.builds || !g.valid )
		return;
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pboFar );
	const int nT = kFarGrid * kFarGrid;
	const auto * px = static_cast<const float *>( fn->glMapBufferRange( GL_PIXEL_PACK_BUFFER, 0,
		GLsizeiptr( nT * 4 * sizeof( float ) ), GL_MAP_READ_BIT ) );
	if ( px ) {
		double sum = 0.0;
		for ( int i = 0; i < nT; i++ )
			sum += M::receiverT( px + i * 4, 0.0 );
		fn->glUnmapBuffer( GL_PIXEL_PACK_BUFFER );
		g.farMean = float( sum / nT );
	}
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
}

void farIssue( NifSkopeOpenGLContext::GLFunctions * fn, CsGpu & g )
{
	const int n = g.size;
	if ( n < kFarGrid )
		return;
	if ( !g.pboFar ) {
		fn->glGenBuffers( 1, &g.pboFar );
		fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pboFar );
		fn->glBufferData( GL_PIXEL_PACK_BUFFER, GLsizeiptr( kFarGrid * kFarGrid * 4 * sizeof( float ) ), nullptr, GL_STREAM_READ );
	}
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, g.pboFar );
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, g.fbo );
	fn->glReadBuffer( GL_COLOR_ATTACHMENT0 );
	fn->glPixelStorei( GL_PACK_ALIGNMENT, 4 );
	for ( int j = 0; j < kFarGrid; j++ )
		for ( int i = 0; i < kFarGrid; i++ ) {
			const int x = std::clamp( int( ( 0.1 + 0.8 * ( i + 0.5 ) / kFarGrid ) * n ), 0, n - 1 );
			const int y = std::clamp( int( ( 0.1 + 0.8 * ( j + 0.5 ) / kFarGrid ) * n ), 0, n - 1 );
			fn->glReadPixels( x, y, 1, 1, GL_RGBA, GL_FLOAT,
				reinterpret_cast<void *>( std::uintptr_t( ( j * kFarGrid + i ) * 4 * sizeof( float ) ) ) );
		}
	fn->glBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
	g.fenceFar = fn->glFenceSync( GL_SYNC_GPU_COMMANDS_COMPLETE, 0 );
	g.fenceFarBuild = g.builds;
}

void status( CsState & s, const QString & line )
{
	if ( line == s.last )
		return;
	s.last = line;
	std::fprintf( stderr, "cloudshadow: %s\n", qPrintable( line ) );
}

} // namespace

int wwCloudShadowTier()
{
	return cs().tier;
}

void wwCloudShadowSetTier( int tier )
{
	CsState & s = cs();
	if ( s.pinned )
		return;
	s.tier = std::clamp( tier, 0, 4 );
	QSettings().setValue( QLatin1StringView( kKey ), s.tier );
	s.follow = s.tier == 0 && wwEnvStr( "WW_CLOUDSHADOW_DEFAULT_RED" ).trimmed() != QLatin1StringView( "1" );
	s.chosen = s.tier;
}

int wwCloudShadowChoice()
{
	const CsState & s = cs();
	return s.pinned ? s.tier : s.follow ? 0 : s.chosen;
}

bool wwCloudShadowPinned()
{
	return cs().pinned;
}

bool wwCloudShadowValid()
{
	if ( cs().tier <= 0 )
		return false;
	if ( WwVkPresent::viewIsNative() ) {
		auto it = gpus().constFind( nullptr );
		return it != gpus().constEnd() && it->valid;
	}
	if ( !g_last )
		return false;
	auto it = gpus().constFind( g_last );
	return it != gpus().constEnd() && it->valid;
}

std::uintptr_t wwCloudShadowNativeKey()
{
	if ( !WwVkPresent::viewIsNative() || cs().tier <= 0 )
		return 0;
	auto it = gpus().constFind( nullptr );
	return ( it != gpus().constEnd() && it->valid && it->sh ) ? it->key : 0;
}

bool wwCloudShadowNativeParams( Scene * scene, float cloudFromView[16], float cloudFar[4], bool volume, float airAmb )
{
	if ( !WwVkPresent::viewIsNative() || !scene || cs().tier <= 0 || ( volume && red( "noinject" ) ) )
		return false;
	auto it = gpus().constFind( nullptr );
	if ( it == gpus().constEnd() || !it->valid || !it->sh || !it->key )
		return false;
	double wfv[16], cfv[16];
	worldFromView( scene->view, wfv );
	M::mul( it->lightFromWorld, wfv, cfv );
	for ( int i = 0; i < 16; i++ )
		cloudFromView[i] = float( cfv[i] );
	cloudFar[0] = it->far[0];
	cloudFar[1] = it->far[1];
	cloudFar[2] = it->far[2];
	cloudFar[3] = airAmb;
	return true;
}

float wwCloudShadowGiFactor()
{
	CsState & s = cs();
	if ( s.tier <= 0 || red( "nogi" ) )
		return 1.0f;
	return s.gi.load();
}

QString wwCloudShadowSummary()
{
	return cs().last;
}

bool wwCloudShadowPending()
{
	if ( cs().tier <= 0 )
		return false;
	for ( const CsGpu & g : gpus() )
		if ( g.valid && g.sl.backActive )
			return true;
	return false;
}

namespace
{
/* lane EMPTY240 R7-5: build 80's first paint spent 135.4 ms CPU in the cloud-shadow part (and 466.4 ms GPU in the sun
 * cascades zone round it). A pass that takes over 20 ms names its parts (at most 8 lines): the cloud map, the
 * target (state reads and the map's FBO), the program (a first link), the inputs (density, uniforms, sheets) and
 * the draws (the rest). A line only; no behaviour changes. */
struct CsSlowParts
{
	QElapsedTimer clock;
	qint64 at[6] = { -1, -1, -1, -1, -1, -1 };	// EMPTY240 R10-5: + the draw, + the gi/far issues
	CsSlowParts() { clock.start(); }
	void mark( int i ) { at[i] = clock.nsecsElapsed(); }
	~CsSlowParts()
	{
		static int said = 0;
		const qint64 end = clock.nsecsElapsed();
		if ( said >= 8 || end < 20000000 )
			return;
		said++;
		double part[7];
		qint64 prev = 0;
		for ( int i = 0; i < 6; i++ ) {
			const qint64 t = at[i] < 0 ? prev : at[i];
			part[i] = double( t - prev ) * 1e-6;
			prev = t;
		}
		part[6] = double( end - prev ) * 1e-6;
		std::fprintf( stderr, "cloud shadow slow: %.1f ms CPU = map %.1f + target %.1f + program %.1f + inputs %.1f + "
			"draw %.1f + gi/far issue %.1f + after (restore, law and status lines) %.1f (R7-5, R10-5: the parts of a pass "
			"over 20 ms; a part not reached reads 0)\n", double( end ) * 1e-6,
			part[0], part[1], part[2], part[3], part[4], part[5], part[6] );
	}
};
}	// namespace

void wwCloudShadowPass( Scene * scene )
{
	CsState & s = cs();
	if ( !scene || scene->selecting )
		return;
	if ( WwVkPresent::viewIsNative() ) {
		CsGpu & g = gpus()[nullptr];
		auto offN = [&]( const QString & why ) {
			g.valid = false;
			s.gi.store( 1.0f );
			status( s, why );
		};
		if ( s.tier <= 0 )
			return offN( QStringLiteral( "off" ) );
		if ( !wwLookdevActive() )
			return offN( QStringLiteral( "refused(no weather-lit view)" ) );
		const WwCellLighting * cl = wwCellLightsFor( scene->nifModel );
		if ( cl && cl->interior && !( wwCellSunlitNow( cl ) && wwCellSkyLitNow( cl ) ) )
			return offN( QStringLiteral( "refused(interior)" ) );
		float sunTo[3], disc[3];
		wwLookdevShadowLight( sunTo, disc );
		if ( disc[2] <= 0.0f )
			return offN( QStringLiteral( "refused(the light is under the horizon)" ) );
		const WwCloudMap & m = wwCloudMapUpdate( scene );
		const std::uintptr_t mapK = wwCloudMapNativeKey();
		if ( !m.valid || !mapK )
			return offN( QStringLiteral( "refused(needs the Cloud Map row)" ) );
		const Preset & pr = preset( s.tier );
		const bool redV = red( "vertical" ), every = red( "everyframe" );
		g.frame++;
		const M::Basis b = M::basis( sunTo, redV );
		double wfv[16];
		worldFromView( scene->view, wfv );
		const double eyeW[3] = { wfv[12], wfv[13], wfv[14] };
		const double unitKm = double( WwAtmoMath::kUnitKm );
		const double eyeKm[3] = { eyeW[0] * unitKm, eyeW[1] * unitKm, eyeW[2] * unitKm };
		const double extKm = m.halfExtent > 0.0f ? 2.0 * double( m.halfExtent ) * unitKm : 48.0;
		const M::Fit f = M::fit( eyeKm, extKm, pr.size, b );
		if ( !g.key )
			g.key = reinterpret_cast<std::uintptr_t>( new char );
		std::string vkWhy;
		if ( g.size != pr.size || !g.sh || !WwVkPresent::sharedTargetIs( g.key, 0 ) ) {
			if ( !WwVkPresent::sharedTargetNative( g.key, 0, pr.size, pr.size, 1, 0x881Au /* GL_RGBA16F */, vkWhy, 1 ) )
				return offN( QStringLiteral( "refused(%1)" ).arg( QString::fromStdString( vkWhy ) ) );
			g.size = pr.size;
			g.sh = true;
			g.valid = false;
		}
		const LawIn law = lawIn();
		const int mode = red( "beer" ) ? 2 : 3;
		const bool moved = f.a0 != g.fit.a0 || f.b0 != g.fit.b0 || f.extentKm != g.fit.extentKm || M::angleDeg( b.s, g.basis.s ) > 0.25;
		if ( every || !g.valid || moved || g.mode != mode ) {
			g.basis = b;
			g.fit = f;
			g.mode = mode;
			g.redVertical = redV;
			M::lightFromWorld( b, f, unitKm, g.lightFromWorld );
			WwVkPresent::CloudShadowRun t;
			t.n = pr.size;
			t.row0 = 0;
			t.rows = pr.size;
			t.key = g.key;
			t.tex[2].type = 0;
			t.tex[2].shared = mapK;
			t.tex[2].sampler = WwVkPresent::kFxLinearClamp;
			WwVkPresent::FxNativePack pk( WwVkPresent::kT_cloudshadow, int( std::size( WwVkPresent::kT_cloudshadow ) ), t.loose, sizeof( t.loose ) );
			const float uk = float( unitKm );
			const float baseKm[3] = { m.band[0].baseZ * uk, m.band[1].baseZ * uk, m.band[2].baseZ * uk };
			const float topKm[3] = { m.band[0].topZ * uk, m.band[1].topZ * uk, m.band[2].topZ * uk };
			const float dens[3] = { m.band[0].layers > 0 ? m.band[0].density : 0.0f, m.band[1].layers > 0 ? m.band[1].density : 0.0f,
				m.band[2].layers > 0 ? m.band[2].density : 0.0f };
			const float cov[3] = { m.band[0].coverage, m.band[1].coverage, m.band[2].coverage };
			const float rect[4] = { m.centerX * uk, m.centerY * uk, m.halfExtent * uk, m.band[0].coverK };
			const float e1[3] = { float( b.e1[0] ), float( b.e1[1] ), float( b.e1[2] ) };
			const float e2[3] = { float( b.e2[0] ), float( b.e2[1] ), float( b.e2[2] ) };
			const float sv[3] = { float( b.s[0] ), float( b.s[1] ), float( b.s[2] ) };
			const float fitV[4] = { float( f.a0 ), float( f.b0 ), float( f.extentKm ), float( f.texelKm() ) };
			const float szV[2] = { float( pr.size ), float( pr.size ) };
			const float fsV[3] = { law.opacity, law.strength, WwCloudFusionLaw::kSheetThinKm };
			pk.setFv( "cvBands.baseKm", baseKm, 3 );
			pk.setFv( "cvBands.topKm", topKm, 3 );
			pk.setFv( "cvBands.density", dens, 3 );
			pk.setFv( "cvBands.coverage", cov, 3 );
			pk.setF( "cvBands.sheet", m.band[0].sheet );
			pk.setFv( "cvBands.mapRect", rect, 4 );
			pk.setFv( "csE1", e1, 3 );
			pk.setFv( "csE2", e2, 3 );
			pk.setFv( "csS", sv, 3 );
			pk.setFv( "csFit", fitV, 4 );
			pk.setFv( "csSize", szV, 2 );
			pk.setI( "csMode", mode );
			pk.setI( "csSteps", pr.steps );
			pk.setFv( "csFs", fsV, 3 );
			pk.setI( "csSheetN", 0 );
			pk.setF( "csUnitKm", uk );
			if ( !WwVkPresent::cloudShadowRun( t, vkWhy ) )
				return offN( QStringLiteral( "refused(%1)" ).arg( QString::fromStdString( vkWhy ) ) );
			g.valid = true;
			g.builds++;
		}
		const float cov2[2] = { m.band[0].coverage, m.band[1].coverage };
		const float thick2[2] = { std::max( m.band[0].topZ - m.band[0].baseZ, 0.0f ) * WwAtmoMath::kUnitKm,
			std::max( m.band[1].topZ - m.band[1].baseZ, 0.0f ) * WwAtmoMath::kUnitKm };
		const float dens2[2] = { m.band[0].layers > 0 ? m.band[0].density : 0.0f, m.band[1].layers > 0 ? m.band[1].density : 0.0f };
		g.far[0] = float( M::bandFarT( cov2, thick2, dens2, g.basis.s[2], kSigma ) );
		if ( mode == 3 ) {
			float kept = 1.0f;
			for ( int i = 0; i < 2; i++ )
				if ( dens2[i] > 0.0f && thick2[i] > 0.0f )
					kept *= 1.0f - std::clamp( cov2[i], 0.0f, 1.0f );
			g.far[0] = WwCloudFusionLaw::mask( kept, law.opacity, law.strength );
		}
		g.far[1] = 0.1f;
		g.far[2] = pr.tail ? 1.0f : 0.0f;
		status( s, QStringLiteral( "on(native-vk,tier=%1,size=%2,far_t=%3)" ).arg( QLatin1StringView( tierName( s.tier ) ) )
			.arg( pr.size ).arg( double( g.far[0] ), 0, 'f', 3 ) );
		return;
	}
	if ( !scene->renderer )
		return;
	CsSlowParts slow;	// R7-5
	Renderer * r = scene->renderer;
	g_last = r;
	CsGpu & g = gpus()[r];
	auto off = [&]( const QString & why ) {
		g.valid = false;
		s.gi.store( 1.0f );
		status( s, why );
	};
	if ( s.tier <= 0 )
		return off( QStringLiteral( "off" ) );
	if ( !wwLookdevActive() )
		return off( QStringLiteral( "refused(no weather-lit view)" ) );
	const WwCellLighting * cl = wwCellLightsFor( scene->nifModel );
	// lane INTSKY1: a sunlit interior with the live weather takes the clouds' shadows through its openings
	if ( cl && cl->interior && !( wwCellSunlitNow( cl ) && wwCellSkyLitNow( cl ) ) )
		return off( QStringLiteral( "refused(interior)" ) );
	float sunTo[3], disc[3];
	wwLookdevShadowLight( sunTo, disc );
	if ( disc[2] <= 0.0f )
		return off( QStringLiteral( "refused(the light is under the horizon)" ) );
	const WwCloudMap & m = wwCloudMapUpdate( scene );
	slow.mark( 0 );
	if ( !m.valid )
		return off( QStringLiteral( "refused(needs the Cloud Map row)" ) );
	auto fn = r->fn;
	static GLint units = 0;
	if ( !units )
		fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units );
	if ( units <= WwCellUnit::CloudBuildMap )
		return off( QStringLiteral( "refused(too few texture units)" ) );
	const Preset & pr = preset( s.tier );
	const bool redV = red( "vertical" ), every = red( "everyframe" );
	g.frame++;

	// the fit: the sun and the eye's line; it moves only on a snap step or a 0.25 deg sun turn
	const M::Basis b = M::basis( sunTo, redV );
	double wfv[16];
	worldFromView( scene->view, wfv );
	const double eyeW[3] = { wfv[12], wfv[13], wfv[14] };
	const double unitKm = double( WwAtmoMath::kUnitKm );
	const double eyeKm[3] = { eyeW[0] * unitKm, eyeW[1] * unitKm, eyeW[2] * unitKm };
	const double extKm = m.halfExtent > 0.0f ? 2.0 * double( m.halfExtent ) * unitKm : 48.0;
	const M::Fit f = M::fit( eyeKm, extKm, pr.size, b );

	GLint prevDraw = 0, prevRead = 0, prevActive = 0, prevTex = 0, vp[4], sb[4];
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );
	fn->glGetIntegerv( GL_VIEWPORT, vp );
	fn->glGetIntegerv( GL_SCISSOR_BOX, sb );
	const bool wasDepth = fn->glIsEnabled( GL_DEPTH_TEST ), wasBlend = fn->glIsEnabled( GL_BLEND );
	const bool wasCull = fn->glIsEnabled( GL_CULL_FACE ), wasScissor = fn->glIsEnabled( GL_SCISSOR_TEST );
	const bool wasStencil = fn->glIsEnabled( GL_STENCIL_TEST );
	GLboolean depthMask = GL_TRUE, cmask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
	fn->glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, cmask );
	bool sheetBound = false;	// MODULES1 10c: the sheets' units were touched
	auto restore = [&]() {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
		fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
		fn->glViewport( vp[0], vp[1], vp[2], vp[3] );
		fn->glScissor( sb[0], sb[1], sb[2], sb[3] );
		for ( int u : { int( WwCellUnit::CloudBuildMap ), int( WwCellUnit::CloudBuildDetail ), int( WwCellUnit::CloudBuildShape ) } ) {
			fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
			fn->glBindTexture( GL_TEXTURE_2D, 0 );
			fn->glBindTexture( GL_TEXTURE_3D, 0 );
		}
		if ( sheetBound )
			for ( int u = WwCellUnit::CloudSheetBase; u < WwCellUnit::CloudSheetBlend + SH::kMaxSheets; u++ ) {
				fn->glActiveTexture( GLenum( GL_TEXTURE0 + u ) );
				fn->glBindTexture( GL_TEXTURE_2D, 0 );
			}
		fn->glActiveTexture( GLenum( prevActive ) );
		( wasDepth ? fn->glEnable( GL_DEPTH_TEST ) : fn->glDisable( GL_DEPTH_TEST ) );
		( wasBlend ? fn->glEnable( GL_BLEND ) : fn->glDisable( GL_BLEND ) );
		( wasCull ? fn->glEnable( GL_CULL_FACE ) : fn->glDisable( GL_CULL_FACE ) );
		( wasScissor ? fn->glEnable( GL_SCISSOR_TEST ) : fn->glDisable( GL_SCISSOR_TEST ) );
		( wasStencil ? fn->glEnable( GL_STENCIL_TEST ) : fn->glDisable( GL_STENCIL_TEST ) );
		fn->glDepthMask( depthMask );
		fn->glColorMask( cmask[0], cmask[1], cmask[2], cmask[3] );
	};
	fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
	const bool fboOk = ensure( fn, g, pr.size );
	fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
	slow.mark( 1 );
	if ( !fboOk ) {
		restore();
		return off( QStringLiteral( "refused(the map's target is incomplete)" ) );
	}
	if ( !g.q[0] )
		fn->glGenQueries( 2, g.q );
	timeRead( fn, g, 0 );
	timeRead( fn, g, 1 );
	giRead( fn, g, s );
	farRead( fn, g );

	// lane CLOUD5: Cloud Variety on, the twin over the variety density (wwCloudVolBindDensity sets its uniforms)
	const bool variety = wwCloudVolVarietyOn() && m.variety;
	NifSkopeOpenGLContext::Program * p = r->useProgram( variety ? "cloud_shadowmap_v.prog" : "cloud_shadowmap.prog" );
	slow.mark( 2 );
	if ( !p ) {
		restore();
		return off( variety ? QStringLiteral( "refused(cloud_shadowmap_v.prog did not link)" )
							: QStringLiteral( "refused(cloud_shadowmap.prog did not link)" ) );
	}
	// the volume's density at Medium and up (it needs the Volume Clouds row at Medium or up), else the map's coverage
	/* MODULES1 10b-7: the map mode's law is the Fusion Shaders sheets law (mode 3, cloudfusionlaw.h); the old Beer
	 * law of the map mode (mode 2) is the red WW_CLOUDSHADOW_RED=beer. The volume mode has no counterpart there. */
	const bool beerRed = red( "beer" );
	int mode = beerRed ? 2 : 3;
	if ( pr.steps > 0 && wwCloudVolBindDensity( scene, WwCellUnit::CloudBuildShape ) )
		mode = 1;
	else
		mapUniforms( r, p, m );
	/* MODULES1 10c: the map mode's sheets (one a cloud layer, the rest of the Fusion Shaders model); none = 10b's
	 * band law. The volume mode has no counterpart in that model and is left as it is. */
	const LawIn law = lawIn();
	SheetSet sheets;
	if ( mode == 3 ) {
		sheetBound = true;
		sheets = sheetsOf( scene, r, s, law, units );
	} else {
		sheets.note = mode == 1
			? QStringLiteral( " sheets=0(volume_mode: the volume tiers have no Fusion Shaders counterpart, left as they are)" )
			: QStringLiteral( " sheets=0(red=beer)" );
	}
	slow.mark( 3 );
	/* lane PERFFIX3: a hard change rebuilds the front whole (as before); a moved fit or sun builds the back size/16
	 * rows a frame under the new fit while the receivers keep the front, then swaps (cloudshadowslice.h). Red
	 * WW_CLOUDSHADOW_RED=fullmove: a move rebuilds the front whole at once (CLOUD3) */
	namespace SL = WwCloudShadowSlice;
	const bool hard = every || !g.valid || g.mode != mode || g.redVertical != redV || g.variety != variety
		|| g.sheetSig != sheets.sig;
	const bool moved = f.a0 != g.fit.a0 || f.b0 != g.fit.b0 || f.extentKm != g.fit.extentKm || M::angleDeg( b.s, g.basis.s ) > 0.25;
	if ( !g.valid )
		g.sl.frontValid = false;
	const int n = g.size;
	const SL::Step st = SL::plan( g.sl, hard, moved, n, std::max( 1, n / kAmortize ), red( "fullmove" ) );
	const bool full = st.fullNow;
	if ( full ) {
		g.basis = b;
		g.fit = f;
		g.mode = mode;
		g.redVertical = redV;
		g.variety = variety;
		g.sheetSig = sheets.sig;
		M::lightFromWorld( b, f, unitKm, g.lightFromWorld );
	}
	if ( st.startBack ) {
		g.backBasis = b;
		g.backFit = f;
		M::lightFromWorld( b, f, unitKm, g.backLightFromWorld );
	}
	const bool intoBack = st.into == SL::Into::Back;
	const int row0 = st.row0;
	const int rowN = st.rows;

	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, intoBack ? g.fbo2 : g.fbo );
	fn->glViewport( 0, 0, n, n );
	fn->glDisable( GL_DEPTH_TEST );
	fn->glDisable( GL_BLEND );
	fn->glDisable( GL_CULL_FACE );
	fn->glDisable( GL_STENCIL_TEST );
	fn->glDepthMask( GL_FALSE );
	fn->glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	fn->glEnable( GL_SCISSOR_TEST );
	fn->glScissor( 0, row0, n, rowN );
	const M::Basis & bb = intoBack ? g.backBasis : g.basis;
	const M::Fit & bf = intoBack ? g.backFit : g.fit;
	p->uni3f( "csE1", float( bb.e1[0] ), float( bb.e1[1] ), float( bb.e1[2] ) );
	p->uni3f( "csE2", float( bb.e2[0] ), float( bb.e2[1] ), float( bb.e2[2] ) );
	p->uni3f( "csS", float( bb.s[0] ), float( bb.s[1] ), float( bb.s[2] ) );
	p->uni4f( "csFit", FloatVector4( float( bf.a0 ), float( bf.b0 ), float( bf.extentKm ), float( bf.texelKm() ) ) );
	p->uni2f( "csSize", float( n ), float( n ) );
	p->uni1i( "csMode", mode );
	p->uni3f( "csFs", law.opacity, law.strength, WwCloudFusionLaw::kSheetThinKm );
	{	// MODULES1 10c: the sheets (csSheetN 0: the band law, or another mode); the samplers always get their own units
		int su[SH::kMaxSheets], su2[SH::kMaxSheets];
		FloatVector4 sa[SH::kMaxSheets], sbv[SH::kMaxSheets], sc[SH::kMaxSheets];
		for ( int i = 0; i < SH::kMaxSheets; i++ ) {
			su[i] = WwCellUnit::CloudSheetBase + i;
			su2[i] = WwCellUnit::CloudSheetBlend + i;
			sa[i] = FloatVector4( sheets.a[i][0], sheets.a[i][1], sheets.a[i][2], sheets.a[i][3] );
			sbv[i] = FloatVector4( sheets.b[i][0], sheets.b[i][1], sheets.b[i][2], sheets.b[i][3] );
			sc[i] = FloatVector4( sheets.c[i][0], sheets.c[i][1], sheets.c[i][2], sheets.c[i][3] );
		}
		p->uni1iv( "csSheetTex", su, SH::kMaxSheets );
		p->uni1iv( "csSheetTex2", su2, SH::kMaxSheets );
		p->uni4fv( "csSheetA", sa, SH::kMaxSheets );
		p->uni4fv( "csSheetB", sbv, SH::kMaxSheets );
		p->uni4fv( "csSheetC", sc, SH::kMaxSheets );
		p->uni1i( "csSheetN", mode == 3 ? sheets.n : 0 );
		/* lane SEAMCLOUD1: the penumbra's receiver height is the world's datum (0 km, the bands' heights' zero), not the
		 * eye's: the sun disc's blur on the ground no longer changes as the eye climbs. Red eyepenumbra: the eye's. */
		p->uni4f( "csSheetP", FloatVector4( float( sheets.taps ), sheets.hex ? 1.0f : 0.0f, SH::kTanSunRadius,
			red( "eyepenumbra" ) ? float( eyeKm[2] ) : 0.0f ) );
		p->uni1f( "csUnitKm", float( unitKm ) );
	}
	p->uni1i( "csSteps", std::max( pr.steps, 1 ) );
	// lane VKCLOUD3: the rows on the present device when the map is its shared target (no GL timing query that run)
	const bool onVk = vkRows( fn, p, g, intoBack, n, row0, rowN, variety, mode, sheets.n );
	const int slot = g.qcur;
	const bool timing = !onVk && !g.pending[slot];
	if ( timing )
		fn->glBeginQuery( kTimeElapsed, g.q[slot] );
	if ( !onVk )
		quad( r );
	if ( timing ) {
		fn->glEndQuery( kTimeElapsed );
		g.pending[slot] = true;
		g.qFull[slot] = full;
		g.qcur = 1 - g.qcur;
	}
	r->stopProgram();
	slow.mark( 4 );	// EMPTY240 R10-5
	if ( st.swap ) {	// lane PERFFIX3: the back is whole: the receivers take it (and its fit) from now
		std::swap( g.fbo, g.fbo2 );
		std::swap( g.tex, g.tex2 );
		std::swap( g.key, g.key2 );	// lane VKCLOUD3: the shared targets' keys and flags go with their maps
		std::swap( g.sh, g.sh2 );
		g.basis = g.backBasis;
		g.fit = g.backFit;
		std::copy( g.backLightFromWorld, g.backLightFromWorld + 16, g.lightFromWorld );
		g.swaps++;
		g.builds++;
	}
	g.valid = true;
	if ( full )
		g.builds++;
	const M::Basis & cb = g.basis;
	if ( !red( "nogi" ) && !g.fence && g.frame % kGiEvery == 0 )
		giIssue( fn, g, eyeW );
	if ( !g.fenceFar && ( g.frame % kGiEvery == kGiEvery / 2 || g.farMean < 0.0f ) )
		farIssue( fn, g );	// lane SEAMCLOUD1
	slow.mark( 5 );	// EMPTY240 R10-5
	restore();

	// the far value: the bands' statistical transmittance at this sun; the edge fade; Ultra's air taps
	const float cov[2] = { m.band[0].coverage, m.band[1].coverage };
	const float thick[2] = { std::max( m.band[0].topZ - m.band[0].baseZ, 0.0f ) * WwAtmoMath::kUnitKm,
		std::max( m.band[1].topZ - m.band[1].baseZ, 0.0f ) * WwAtmoMath::kUnitKm };
	const float dens[2] = { m.band[0].layers > 0 ? m.band[0].density : 0.0f, m.band[1].layers > 0 ? m.band[1].density : 0.0f };
	g.far[0] = float( M::bandFarT( cov, thick, dens, cb.s[2], kSigma ) );
	if ( mode == 3 ) {	// past the map: the same sheets law on the bands' mean cover
		float kept = 1.0f;
		for ( int i = 0; i < 2; i++ )
			if ( dens[i] > 0.0f && thick[i] > 0.0f )
				kept *= 1.0f - std::clamp( cov[i], 0.0f, 1.0f );
		g.far[0] = WwCloudFusionLaw::mask( kept, law.opacity, law.strength );
	}
	const float farBands = g.far[0];
	const bool farOld = red( "farbands" ) || g.farMean < 0.0f;
	if ( !farOld )
		g.far[0] = g.farMean;	// lane SEAMCLOUD1: the map's own law past the map
	g.far[1] = 0.1f;
	g.far[2] = pr.tail ? 1.0f : 0.0f;
	{	// lane SEAMCLOUD1: one line on change (0.01 steps)
		const QString l = QStringLiteral( "law: penumbra_ref=%1 far=%2 far_t=%3 bands_far_t=%4 [WW_CLOUDSHADOW_RED=eyepenumbra,farbands]" )
			.arg( red( "eyepenumbra" ) ? QStringLiteral( "eye(red,%1km)" ).arg( eyeKm[2], 0, 'f', 2 ) : QStringLiteral( "world(0km)" ) )
			.arg( farOld ? ( red( "farbands" ) ? QStringLiteral( "bands(red)" ) : QStringLiteral( "bands(no_readback_yet)" ) )
				: QStringLiteral( "map_mean(%1x%1 texels,inner_80pct,ground)" ).arg( kFarGrid ) )
			.arg( double( g.far[0] ), 0, 'f', 2 ).arg( double( farBands ), 0, 'f', 2 );
		static QString saidL;
		if ( l != saidL ) {
			saidL = l;
			std::fprintf( stderr, "cloudshadow %s\n", qPrintable( l ) );
		}
	}
	status( s, QStringLiteral( "on tier=%1 mode=%2 size=%3 side_km=%4 texel_m=%5 sun=%6,%7,%8 far_t=%9 gi=%10 mem_mb=%11%12%13 field=%14 choice=%15 law=%16 light=key(sun_by_day,moon_by_night) receivers=terrain,objects,far_lod,water,effects,air" )
		.arg( QLatin1StringView( tierName( s.tier ) ) ).arg( mode == 1 ? QStringLiteral( "volume" ) : QStringLiteral( "map" ) )
		.arg( n ).arg( g.fit.extentKm, 0, 'f', 1 ).arg( g.fit.texelKm() * 1000.0, 0, 'f', 1 )
		.arg( cb.s[0], 0, 'f', 3 ).arg( cb.s[1], 0, 'f', 3 ).arg( cb.s[2], 0, 'f', 3 ).arg( double( g.far[0] ), 0, 'f', 3 )
		.arg( double( s.gi.load() ), 0, 'f', 4 ).arg( double( n ) * n * 16.0 / ( 1024.0 * 1024.0 ), 0, 'f', 1 )
		.arg( redV ? QStringLiteral( " red=vertical" ) : QString() )
		.arg( red( "fullmove" ) ? QStringLiteral( " red=fullmove" ) : QStringLiteral( " sliced=%1" ).arg( g.swaps ) )
		// MODULES1 round 10: the field the map was built from (the 2D layers and their shadows are one field)
		.arg( mode == 1 ? QStringLiteral( "cloud_density" ) : QStringLiteral( "cloud_map_2d_layers" ) )
		// MODULES1 10b-1 / 10b-7: who chose the step, and which law darkened the map
		.arg( s.pinned ? QStringLiteral( "pinned" ) : s.follow ? QStringLiteral( "follows(clouds_step)" ) : QStringLiteral( "explicit(row_step=%1,never_under_clouds_step)" ).arg( s.chosen ) )
		.arg( mode == 3 ? QStringLiteral( "fusion(sheets,opacity=%1,strength=%2)" )
				.arg( double( law.opacity ), 0, 'f', 2 ).arg( double( law.strength ), 0, 'f', 2 )
			: mode == 2 ? QStringLiteral( "beer(red)" ) : QStringLiteral( "beer(volume_march,sigma=%1/km)" ).arg( double( kSigma ), 0, 'f', 0 ) ) + sheets.note );
	{	/* SKYLIGHT1 round 3 (bungo: a dark area around him, shadows vanish as he nears them): where the field the shadow
		 * is cast from lies on the world, on every change of 0.1 km. The volume mode reads the cloud map (its square laid
		 * on the world, cloudmap.cpp laid=world), the sheets the same layers by the same fit; the bands' heights are
		 * metres above sea level unless heights=eye. */
		const double uk = double( WwAtmoMath::kUnitKm );
		const QString a = QStringLiteral( "anchor: field=%1 cloud map square %2,%3 km +-%4 km heights=%5 low base %6 km cover %7 "
			"density %8 | shadow map %9 km around the eye %10,%11 km (outside: far_t %12)" )
			.arg( mode == 1 ? QStringLiteral( "cloud_density(map laid on the world)" ) : mode == 3 ? QStringLiteral( "sheets(world fit)" )
				: QStringLiteral( "map(red beer)" ) )
			.arg( double( m.centerX ) * uk, 0, 'f', 1 ).arg( double( m.centerY ) * uk, 0, 'f', 1 ).arg( double( m.halfExtent ) * uk, 0, 'f', 0 )
			.arg( wwCloudFlyWorldHeights() ? QStringLiteral( "world" ) : QStringLiteral( "eye" ) )
			.arg( double( m.band[0].baseZ ) * uk, 0, 'f', 2 ).arg( double( m.band[0].coverage ), 0, 'f', 3 )
			.arg( double( m.band[0].density ), 0, 'f', 2 ).arg( g.fit.extentKm, 0, 'f', 1 )
			.arg( eyeKm[0], 0, 'f', 1 ).arg( eyeKm[1], 0, 'f', 1 ).arg( double( g.far[0] ), 0, 'f', 3 );
		static QString saidA;
		if ( a != saidA ) {
			saidA = a;
			std::fprintf( stderr, "cloudshadow %s\n", qPrintable( a ) );
		}
	}
}

void wwCloudShadowUniforms( Scene * scene, NifSkopeOpenGLContext::Program * prog, bool volume, float airAmb )
{
	if ( WwVkPresent::viewIsNative() || !scene || !scene->renderer || !prog || prog->uniLocation( "ussCloudOn" ) < 0 )
		return;
	Renderer * r = scene->renderer;
	auto it = gpus().find( r );
	const bool valid = cs().tier > 0 && it != gpus().end() && it->valid;
	// red noinject keeps the clouds out of the fog's air (the shafts go); surfaces still take them
	const bool on = valid && !( volume && red( "noinject" ) );
	prog->uni1i( "ussCloudOn", on ? 1 : 0 );
	auto fn = r->fn;
	WwCellUni::Units<std::remove_pointer_t<decltype( fn )>> u( fn, wwCellUniDsa() );	// lane CELLUNI2: no query with DSA
	u.bind( WwCellUnit::CloudShadow, GL_TEXTURE_2D, on ? it->tex : 0 );
	u.done();
	prog->uni1i( "ussCloudMap", WwCellUnit::CloudShadow );
	if ( !on )
		return;
	double wfv[16], cfv[16];
	worldFromView( scene->view, wfv );
	M::mul( it->lightFromWorld, wfv, cfv );
	float mf[16];
	for ( int i = 0; i < 16; i++ )
		mf[i] = float( cfv[i] );
	const int l = prog->uniLocation( "ussCloudFromView" );
	if ( l >= 0 ) {
		fn->glUniformMatrix4fv( l, 1, GL_FALSE, mf );
		WwCellUni::wrote( prog->wwUni, l, 1 );	// lane CELLUNI2: a raw write
	}
	prog->uni4f( "ussCloudFar", FloatVector4( it->far[0], it->far[1], it->far[2], airAmb ) );
}
