/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "features/far-lod/impostordraw.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store

#include "gamemanager.h"
#include "gl/celllights.h"
#include "features/clouds/cloudshadow.h"	// lane DEBUGVIEW1 item 2: the cards' sun under the clouds
#include "features/shadows/sunshadow.h"	// Wave 256: CSM shadow map occlusion on impostors
#include "features/sky/atmosphere.h"	// Wave 251: aerial perspective (atApTex) parity on Pure-Vulkan impostors
#include "features/air/cellvolair.h"	// Wave 251: volumetric air (volTex) parity on Pure-Vulkan impostors
#include "features/exposure/cellhdr.h"
#include "features/shared/cellpasstime.h"
#include "gl/cellunits.h"
#include "gl/lookdevstage.h"
#include "gl/glscene.h"
#include "gl/gltex.h"
#include "gl/wwuploadcap.h"	// lane EMPTY240 R6-5: array-layer sheets in the paint's upload budget
#include "features/far-lod/impostorpick.h"
#include "features/far-lod/lodgenparallel.h"
#include "features/far-lod/lodpreview.h"
#include "gl/renderer.h"
#include "impostorcard.h"
#include "model/nifmodel.h"
#include "features/vkframe/vkfarcards.h"	// lane VKFAR2 (row G3): the far cards on the Vulkan view
#include "features/vkframe/vkobjmesh.h"	// Wave 151A: directCacheGen() teardown guard for nativeSheetTwin

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QOpenGLContext>
#include <QTextStream>

#include <gli.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>

const void * wwGlobalUboBytes( const NifSkopeOpenGLContext * ctx );	// glcontext.cpp: b0's bytes (lane VKAIR1)
bool wwFogLeakShaderDefine();	// glcontext.cpp: WW_CELL_FOGLEAK in the cell programs (the Vulkan twin's define)
// the other loader defines impostor_cellinstez.frag's source takes (glcontext.cpp Shader::load); the twin has none of them
int wwCellGiVis();
bool wwCellPrtOn();
bool rtddgiCellShaderDefine();
bool rtddgiRestirShaderDefine();
bool rtddgiRestirGiShaderDefine();
bool wwDebugViewShaderDefine();

/* WW_IMPOSTOR_TRACE -- a bracket trace for THIS draw path, written with the
 * file closed again at every step so a segfault cannot lose the last line.
 *
 * It exists because the shipped exe is stripped (`nm` reports "no symbols"), so
 * a gdb backtrace of a crash in here is a column of `?? ()` and says nothing.
 * Off by default and costing one already-read environment flag per call; it
 * writes beside the application, never into the scene. Delete it only once the
 * path it brackets has a gate that would fail without it. */
namespace {
void wwImpostorTrace( const char * where )
{
	WW_SWITCH_STATIC( bool, on, wwEnvIsSet( "WW_IMPOSTOR_TRACE" ) );
	if ( !on )
		return;
	QFile f( QCoreApplication::applicationDirPath() + QStringLiteral( "/ww_impostor_trace.log" ) );
	if ( f.open( QIODevice::Append | QIODevice::Text ) ) {
		QTextStream( &f ) << where << "\n";
		f.close();
	}
}
}

/* ---------------------------------------------------------------------------
 * SPACES, once, so nothing below has to guess.
 *
 * The card's numbers (`center`, `half`) come out of the `.lodm` in the base
 * object's own model space. This preview draws the card in the scene's WORLD
 * space with `worldOffset` added, and hands the shader `scene->view` as
 * `modelViewMatrix`, exactly the way every other shape in this renderer is
 * drawn (`glshape.cpp:659`). So "model space" in the two shaders means the
 * scene's world space, and a card opened on its own sits at the origin.
 *
 * The camera's position in that space is what the frame choice needs, and
 * `scene->view` is world -> view. A Transform is R*s*p + t with R orthonormal,
 * so the eye (view-space origin) is at `R^T * (-t) / s` in world space.
 * ------------------------------------------------------------------------- */

namespace {

//! The unit quad the card is drawn as: -1..1 in x and y, z unused. The vertex
//! stage turns it into the card's rectangle; it is never scaled here.
const float kQuadPos[12] = {
	-1.0f, -1.0f, 0.0f,
	 1.0f, -1.0f, 0.0f,
	-1.0f,  1.0f, 0.0f,
	 1.0f,  1.0f, 0.0f
};
const float kQuadUv[8] = {
	0.0f, 1.0f,
	1.0f, 1.0f,
	0.0f, 0.0f,
	1.0f, 0.0f
};
const std::uint16_t kQuadIdx[6] = { 0, 1, 2, 2, 1, 3 };

/* attrMask: one nibble per attribute LOCATION, the component count.
 * location 0 = vertexPosition, 3 floats  -> nibble 0 = 3
 * location 7 = multiTexCoord0, 2 floats  -> nibble 7 = 2 -> 2 << 28 */
const std::uint64_t kQuadAttrMask = 3ULL | ( 2ULL << 28 );

//! The camera's position in the scene's world space.
Vector3 eyeWorld( const Scene * scene )
{
	const Transform & v = scene->view;
	Vector3 t = v.translation;
	Vector3 e = v.rotation.inverted() * Vector3( -t[0], -t[1], -t[2] );
	if ( v.scale != 0.0f )
		e = e / v.scale;
	return e;
}

/*! ONE LAYER OF A `cardArray`'s SHEETS AS A 2D TEXTURE (lane FARLOD2).
 *
 *  A cardArray's sheets are DX10 texture arrays (`legacy.256x1024` holds 8
 *  layers), and the texture cache cannot serve one: `GLI_create_texture`
 *  handles 2D and cube targets only, and the sheet's game path
 *  ("data\FO4CSLOD\...") is not a `textures/` name the stack can answer. So the
 *  far LOD's atlas-served cards loaded and then drew 0 -- every card refused at
 *  "the colour sheet did not bind". The shaders sample `sampler2D`, so the
 *  layer the set names is uploaded on its own as a 2D texture with its whole
 *  stored mip chain (the shader's `cardMipCap` still caps it): the same texels
 *  the game samples from that layer, nothing resampled.
 *
 *  Cached per GL context, file and layer -- a refusal too, so 19,705 cards a
 *  frame do not re-read a file that failed once. */
int sheetWaits = 0;	// lane EMPTY240 R6-5: array layers left for a later paint by the upload budget, all so far

/* lane EMPTY240 R7-4: build 80's `far sheets: 111 array layers made from 111 file reads`: R6-5 kept only the file just
 * read, and a set's sheets (colour, normal, mask, emissive) are four files bound in turn, so the next layer never found
 * its file. The last 4 files read are held now; they go after 8 far-card draws that made no layer. Red
 * WW_SHEETHOLD_RED=1: the last file only, build 80. */
struct SheetHeld
{
	QString file;
	gli::texture tex;
};
SheetHeld sheetHeld[4];
int sheetHeldNext = 0, sheetsIdle = 0;

GLuint arrayLayerTexture( Scene * scene, const QString & file, int layer, QString * err )
{
	struct Entry { GLuint id = 0; QString err; };
	static QHash< QString, Entry > cache;
	const QString key = QStringLiteral( "%1|%2|%3" )
			.arg( quintptr( QOpenGLContext::currentContext() ) ).arg( file.toLower() ).arg( layer );
	const auto it = cache.constFind( key );
	if ( it != cache.constEnd() ) {
		if ( err )
			*err = it->err;
		return it->id;
	}
	/* lane EMPTY240 R6-5: build 78's first paint spent 461 ms CPU in far-cards for 37 draws. Each layer read and decoded
	 * its whole DDS file again (8 layers = 8 reads) and uploaded it outside the paint's upload budget. The file just
	 * decoded now serves its next layers, every layer is charged to the budget, and past it a layer waits a paint (its
	 * set waits with it). Red WW_FARSHEETCAP_RED=1: a read per layer, no budget (build 78). Line `far sheets:`. */
	const bool capRed = wwEnvInt( "WW_FARSHEETCAP_RED" ) == 1;
	if ( !capRed && WwUp::spent() ) {
		sheetWaits++;
		sheetsIdle = 0;	// R7-4: a layer waits a paint, its file stays held
		WwUp::deferTex();
		if ( err )
			*err = QStringLiteral( "waits a paint (the upload budget)" );
		return 0;
	}
	static const int holdN = wwEnvInt( "WW_SHEETHOLD_RED" ) == 1 ? 1 : 4;	// R7-4
	sheetsIdle = 0;
	static int saidMade = 0, made = 0, reads = 0;
	static double madeMs = 0.0;
	static QElapsedTimer sinceSaid;
	QElapsedTimer took;
	took.start();
	WwUp::Charge wwUpCharge( !capRed );
	Entry e;
	do {
		gli::texture t;
		for ( int h = 0; !capRed && h < holdN; h++ )
			if ( !sheetHeld[h].tex.empty() && sheetHeld[h].file == file )
				t = sheetHeld[h].tex;	// the next layer of a file held: no second read and decode
		if ( t.empty() ) {
			QFile f( file );
			if ( !f.open( QIODevice::ReadOnly ) ) {
				e.err = QStringLiteral( "cannot open %1" ).arg( file );
				break;
			}
			const QByteArray bytes = f.readAll();
			t = gli::load_dds( bytes.constData(), std::size_t( bytes.size() ) );
			reads++;
			if ( !capRed ) {
				SheetHeld & h = sheetHeld[sheetHeldNext++ % holdN];
				h.file = file;
				h.tex = t;
			}
		}
		if ( t.empty() ) {
			e.err = QStringLiteral( "%1 is not a DDS this build reads" ).arg( file );
			break;
		}
		if ( layer < 0 || std::size_t( layer ) >= t.layers() || t.faces() != 1 ) {
			e.err = QStringLiteral( "%1 has %2 layers and %3 faces, layer %4 asked for" )
					.arg( file ).arg( t.layers() ).arg( t.faces() ).arg( layer );
			break;
		}
		gli::gl glp( gli::gl::PROFILE_GL33 );
		const gli::gl::format fmt = glp.translate( t.format(), t.swizzles() );
		auto * fn = scene->renderer->fn;
		fn->glGenTextures( 1, &e.id );
		fn->glBindTexture( GL_TEXTURE_2D, e.id );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0 );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint( t.levels() ) - 1 );
		const bool one = gli::component_count( t.format() ) == 1;
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, fmt.Swizzles[0] );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, one ? fmt.Swizzles[0] : fmt.Swizzles[1] );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, one ? fmt.Swizzles[0] : fmt.Swizzles[2] );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, one ? GLint( GL_ONE ) : fmt.Swizzles[3] );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		for ( std::size_t level = 0; level < t.levels(); level++ ) {
			const auto ext = t.extent( level );
			if ( gli::is_compressed( t.format() ) )
				fn->glCompressedTexImage2D( GL_TEXTURE_2D, GLint( level ), GLenum( fmt.Internal ), ext.x, ext.y, 0,
						GLsizei( t.size( level ) ), t.data( std::size_t( layer ), 0, level ) );
			else
				fn->glTexImage2D( GL_TEXTURE_2D, GLint( level ), GLint( fmt.Internal ), ext.x, ext.y, 0,
						GLenum( fmt.External ), GLenum( fmt.Type ), t.data( std::size_t( layer ), 0, level ) );
			if ( !capRed )
				WwUp::Charge::addBytes( qint64( t.size( level ) ) );
		}
		if ( !capRed )
			WwUp::texMade();
		made++;
	} while ( false );
	cache.insert( key, e );
	madeMs += double( took.nsecsElapsed() ) * 1e-6;
	if ( made != saidMade && ( !sinceSaid.isValid() || sinceSaid.elapsed() >= 1000 ) ) {
		saidMade = made;
		sinceSaid.start();
		qInfo().noquote() << QStringLiteral( "far sheets: %1 array layers made from %2 file reads in %3 ms, %4 waited a "
			"paint for the upload budget (red WW_FARSHEETCAP_RED=1: a read per layer, no budget, build 78; R7-4: the last 4 "
			"files held, red WW_SHEETHOLD_RED=1: the last one, build 80)" )
			.arg( made ).arg( reads ).arg( madeMs, 0, 'f', 1 ).arg( sheetWaits );
	}
	if ( err )
		*err = e.err;
	return e.id;
}

//! An array-layer sheet's texture: the file beside the .lodm, else an absolute resolved path. 0 = none.
GLuint layerSheetId( Scene * scene, const ImpostorSheet & sheet, int layer )
{
	QString file = sheet.localPath;
	if ( file.isEmpty() || !QFileInfo::exists( file ) )
		file = ( !sheet.resolved.isEmpty() && QFileInfo( sheet.resolved ).isAbsolute() ) ? sheet.resolved : QString();
	return file.isEmpty() ? 0 : arrayLayerTexture( scene, file, layer, nullptr );
}

//! Bind one sheet to `unit` and tell the program. Returns false when the
//! texture cache could not produce it, which the caller REPORTS.
//! `layer` >= 0: the sheet is a cardArray's texture array (lane FARLOD2).
bool bindSheet( Scene * scene, NifSkopeOpenGLContext::Program * prog,
				const char * uniform, const ImpostorSheet & sheet, int unit, int layer = -1 );

/* lane PERFLOAD1 P2: outdoors the far cards take the hour's DALC ambient and the hour's sun through cellLit, like the
 * near trees (impostor_oct.frag). Red WW_CELL_FARLOD_RED=cardlight: the viewport's sun + NAM0 ambient, as before. */
static bool wwCardLightRed()
{
	WW_SWITCH_STATIC( bool, red, !wwSwitchEcho( "far cards take the hour's light", wwEnv( "WW_CELL_FARLOD_RED" ) != "cardlight" ) );
	return red;
}

/* lane DEBUGVIEW1 item 2 (bungo's glowing far trees under CommonwealthOvercast): the card's sun is cut by the clouds' shadow
 * and the air's transmittance as the near trees' (impostor_oct.frag cardCloudT); before, it was never cut. Red
 * WW_CELL_FARLOD_RED=cardsun: the uncut sun. */
static bool wwCardSunRed()
{
	WW_SWITCH_STATIC( bool, red, !wwSwitchEcho( "far cards' sun through the clouds' shadow and the air (DEBUGVIEW1; red WW_CELL_FARLOD_RED=cardsun)",
		wwEnv( "WW_CELL_FARLOD_RED" ) != "cardsun" ) );
	return red;
}

/* lane PERF1: the card pass's state, bound once (ImpostorDraw::batchBegin). A street frame drew ~5,000
 * cards at ~40 us each, mostly re-binding the same program, uniforms and sheets (four file checks and a
 * key string per card for an array-layer sheet). */
struct CardBatch
{
	bool on = false;
	NifSkopeOpenGLContext::Program * prog = nullptr;	// bound, with the pass-wide uniforms and state set
	const char * progName = nullptr;
	const ImpostorCardSet * set = nullptr;				// whose sheets are bound now
	bool haveColour = false, haveNormal = false;
	Vector3 eye;
	QHash< const ImpostorSheet *, GLuint > layerIds;	// an array-layer sheet's texture, resolved once
};

CardBatch & cardBatch()
{
	static CardBatch b;
	return b;
}

bool batchRedPerDraw()
{
	WW_SWITCH_STATIC( bool, v, wwEnv( "WW_IMPOSTOR_RED" ) == "perdraw" );
	return v;
}

bool bindSheet( Scene * scene, NifSkopeOpenGLContext::Program * prog,
				const char * uniform, const ImpostorSheet & sheet, int unit, int layer )
{
	const GLint loc = prog->uniLocation( uniform );
	if ( loc < 0 )
		return false;
	scene->renderer->fn->glActiveTexture( GL_TEXTURE0 + GLenum( unit ) );

	if ( layer >= 0 ) {
		CardBatch & b = cardBatch();
		if ( b.on ) {
			const auto it = b.layerIds.constFind( &sheet );
			if ( it != b.layerIds.constEnd() ) {
				if ( !*it )
					return false;
				scene->renderer->fn->glBindTexture( GL_TEXTURE_2D, *it );
				scene->renderer->fn->glUniform1i( loc, unit );
				return true;
			}
		}
		const int waits0 = sheetWaits;
		const GLuint id = layerSheetId( scene, sheet, layer );
		if ( b.on && sheetWaits == waits0 )	// R6-5: a layer that waits a paint is asked again next paint
			b.layerIds.insert( &sheet, id );
		if ( !id )
			return false;
		scene->renderer->fn->glBindTexture( GL_TEXTURE_2D, id );
		scene->renderer->fn->glUniform1i( loc, unit );
		return true;
	}

	/* THE TEXTURE CACHE HAS NO ABSOLUTE-PATH ROUTE, so an absolute `resolved`
	 * is not merely second choice -- it CANNOT succeed and is not asked first.
	 * `TexCache::find` hands the name to `GameManager::get_full_path`
	 * (src/gamemanager.cpp:608), which lowercases it, forces a `textures/`
	 * prefix and then asks the resource stack, so `E:\...\x_oct_d.DDS` becomes
	 * `textures/e:/.../x_oct_d.dds`: measured 2026-09-19, four of those in the
	 * warning stream of a run whose sheets all bound. The set's own GAME PATH is
	 * the name the stack can answer once `registerLooseSheets` has put the
	 * bake's tree on the resource list.
	 *
	 * Order, not exclusion: a `resolved` that is RELATIVE is a game-relative
	 * name the stack can answer, and it is still tried first because it is the
	 * more specific of the two. Both are always tried; only the order moves. */
	QStringList order;
	const bool resolvedIsAbsolute = !sheet.resolved.isEmpty()
			&& QFileInfo( sheet.resolved ).isAbsolute();
	if ( !sheet.resolved.isEmpty() && !resolvedIsAbsolute )
		order << sheet.resolved;
	if ( !sheet.gamePath.isEmpty() )
		order << sheet.gamePath;
	if ( !sheet.resolved.isEmpty() && resolvedIsAbsolute )
		order << sheet.resolved;

	int mips = 0;
	for ( const QString & name : order ) {
		if ( mips > 0 )
			break;
		mips = scene->bindTexture( QStringView( name ), true );
	}
	scene->renderer->fn->glUniform1i( loc, unit );
	return mips > 0;
}

/*! WHICH CONVENTION THIS CARD IS READ UNDER, and the only place that decides.
 *
 *  The set's own token decides, because the token is a fact about the bytes on
 *  disk; `opt.convention` only wins when `opt.forceConvention` says so, which
 *  is the gate's red control and a person inspecting a set by hand. A drawer
 *  that took the option unconditionally would draw a repaired set backwards for
 *  anyone who had once set the environment variable. */
ImpostorOct::Convention effectiveConvention( const ImpostorCardSet & set,
												const ImpostorDraw::Options & opt )
{
	if ( opt.forceConvention )
		return opt.convention;
	return set.legacyBake() ? ImpostorOct::Convention::AsBaked
							: ImpostorOct::Convention::SpecLiteral;
}

/*! The card's world centre: the placement plus the set's centre at the placement's scale. ONE function (lane
 *  FARCARDPICK1): the CPU pick and the GPU pick's static buffer take the same float. */
Vector3 cardCentre( const ImpostorCardSet & set, const Vector3 & worldOffset, float sc )
{
	return worldOffset + Vector3( set.center[0], set.center[1], set.center[2] ) * sc;
}

//! `pickFramesForCamera` for the card as this scene currently sees it.
void selectFrames( const Scene * scene, const ImpostorCardSet & set,
					const Vector3 & worldOffset, const ImpostorDraw::Options & opt,
					float camDir[3], int idx[3], float w[3], const Vector3 * eyeIn = nullptr )
{
	const Vector3 centre = cardCentre( set, worldOffset, ( opt.worldScale > 0.0f ) ? opt.worldScale : 1.0f );
	Vector3 d = ( eyeIn ? *eyeIn : cardBatch().prog ? cardBatch().eye : eyeWorld( scene ) ) - centre;
	const float len = d.length();
	if ( len > 1e-6f )
		d = d / len;
	else
		d = Vector3( 0.0f, 0.0f, 1.0f );

	camDir[0] = d[0]; camDir[1] = d[1]; camDir[2] = d[2];

	if ( set.ring() ) {
		/* THE HORIZON RING (lane CARDFIX1 step 5, IMPOSTORRING1). Frame v was
		 * photographed from azimuth 360*v/V at elevation 0, so the two frames that
		 * bracket the camera's azimuth are the neighbours, and each weighs by how
		 * near it is: t = the fraction of a step past the lower one. Elevation
		 * picks nothing -- a ring has no top frames, and a view from above reads
		 * the horizon frames as they are (the error that costs is measured, not
		 * hidden). The stronger frame goes first, which is the one the crisp end
		 * draws alone. Slot 2 repeats it at weight 0: a ring blends TWO.
		 * THE RED CONTROL (opt.shuffleFrames), the ring's form of the grid's quarter
		 * turn: every frame becomes the view from 90 degrees round. The arithmetic
		 * lives in impostorpick.h (lane FARCARDPICK1), shared with the offline unit. */
		ImpostorPick::ringFrames( camDir, set.views, opt.shuffleFrames, idx, w );
		return;
	}

	int gi[3] = { 0, 0, 0 }, gj[3] = { 0, 0, 0 };
	const ImpostorOct::Convention saved = ImpostorOct::g_convention;
	ImpostorOct::g_convention = effectiveConvention( set, opt );
	ImpostorOct::pickFramesForCamera( camDir, set.oct, idx, gi, gj, w );
	ImpostorOct::g_convention = saved;

	if ( opt.shuffleFrames ) {
		/* THE RED CONTROL. Not a random shuffle: a FIXED permutation of the
		 * grid, so a shuffled run is reproducible and two shuffled runs of the
		 * same build give the same number.
		 *
		 * A QUARTER TURN, and the quarter is measured rather than assumed.
		 * `(i,j) -> (j, N-1-i)` sends `u' = v, v' = -u`, so `(x,y) -> (-y,x)`:
		 * every frame becomes the view from 90 degrees round. The mirror this
		 * replaced -- `(N-1-i, N-1-j)`, the view from the OPPOSITE side -- reads
		 * as the larger error and is not: a Commonwealth tree seen from behind
		 * has very nearly the silhouette it has from the front, and on
		 * TreeMapleblasted05 the mirrored control scored 0.1770 against the
		 * honest run's 0.1763 (2026-09-19). A control that cannot lose is not a
		 * control. At 90 degrees the silhouette is a different shape, which is
		 * the largest wrong answer a SILHOUETTE can actually see.
		 *
		 * The 180-degree question is not abandoned, it is asked by the
		 * instrument that can hear the answer: the azimuth row photographs the
		 * card against the mesh from the spec direction AND from the opposite
		 * one, and step 8 runs the old convention on purpose to show that row
		 * failing. */
		ImpostorPick::gridShuffle( set.oct, idx );
	}
}


//! One baked frame of a set: its rect on the sheet, its camera basis, its unscaled quad offset.
struct CardFrame
{
	float rect[4];
	float right[3], up[3], fwd[3];
	float offR = 0.0f, offU = 0.0f;
};

/*! Frame (i, j) of `set`. The rect comes from the ONE function that knows it (`ImpostorOct::frameRect`; row j
 *  runs downward in sheet space, the way the bake writes it). The basis: `frameDir` gives the SPEC direction of
 *  the cell, `frameBasis` the camera the bake actually used for it -- a legacy set still carries the old 180
 *  degrees. A ring's frame v was photographed from azimuth 2 pi v / V at elevation 0 under the spec law
 *  (docs/LODGEN_LODM_FORMAT.md 3a). The offset is the set's own (0, 0 for a set baked before the law). */
void frameData( const ImpostorCardSet & set, const ImpostorDraw::Options & opt, int i, int j, CardFrame & f )
{
	const float du = 1.0f / float( set.cols() );
	float u0 = 0.0f, v0 = 0.0f, dU = du, dV = du;
	if ( set.ring() ) {
		// the ring's one row: frame v at [v/V, (v+1)/V) x [0, 1)
		u0 = float( i ) * du; v0 = 0.0f; dU = du; dV = 1.0f;
	} else {
		ImpostorOct::frameRect( i, j, set.oct, &u0, &v0, &dU, &dV );
	}
	f.rect[0] = u0; f.rect[1] = v0; f.rect[2] = dU; f.rect[3] = dV;

	float dir[3];
	const ImpostorOct::Convention saved = ImpostorOct::g_convention;
	ImpostorOct::g_convention = effectiveConvention( set, opt );
	if ( set.ring() ) {
		const float p = 6.28318530718f * float( i ) / float( set.views );
		dir[0] = std::cos( p ); dir[1] = std::sin( p ); dir[2] = 0.0f;
		ImpostorOct::g_convention = ImpostorOct::Convention::SpecLiteral;
	} else {
		ImpostorOct::frameDir( i, j, set.oct, dir );
	}
	ImpostorOct::frameBasis( dir, f.right, f.up, f.fwd );
	ImpostorOct::g_convention = saved;

	set.frameOffsetOf( i, j, &f.offR, &f.offU );
}

//! What one card draws: its frames and weights, its scale and its billboard.
struct CardPick
{
	int frameCount = 1;
	int idx[3] = { 0, 0, 0 };
	float w[3] = { 0.0f, 0.0f, 0.0f };
	float sc = 1.0f;
	Vector3 centre, rightV, upV, fwdV;
};

/*! The CPU half of one card, shared by the per-card and the instanced pass so both hand the GPU the same floats.
 *  `eye` null = the batch's eye or the scene's (selectFrames). */
void pickCard( const Scene * scene, const ImpostorCardSet & set, const Vector3 & worldOffset,
				const ImpostorDraw::Options & opt, const ImpostorDraw::Resolved & rs, const Vector3 * eye, CardPick & c )
{
	float camDir[3];
	int * idx = c.idx;
	float * w = c.w;
	selectFrames( scene, set, worldOffset, opt, camDir, idx, w, eye );

	/* THE SLIDER (lane IMPOSTORDEPTH2): crisp end = FLAT SNAP, the nearest frame alone; smooth end = three
	 * frames, stipple, search 16; between = three frames with the weights sharpened. A RING set blends its two
	 * neighbouring azimuths, never three (CARDFIX1 step 5). */
	const int frameCount = ImpostorPick::framesDrawn( set.ring(), rs.frameCount );
	ImpostorPick::sharpenWeights( frameCount, rs.sharpen, idx, w );	// frameCount 1: the nearest frame alone, at full weight
	c.frameCount = frameCount;

	// the placement's scale multiplies the centre offset, the quad, the depth span and the frame offsets together
	const float sc = ( opt.worldScale > 0.0f ) ? opt.worldScale : 1.0f;
	c.sc = sc;

	/* The quad faces the camera and stands UP: world +Z projected into the plane perpendicular to the view
	 * direction. A card that rolls with the camera is the classic impostor tell. Looking straight down the pole:
	 * +X, the one the bake's own top frame uses (ImpostorPick::billboard). */
	float right[3], up[3];
	ImpostorPick::billboard( camDir, right, up );
	c.fwdV = Vector3( camDir[0], camDir[1], camDir[2] );
	c.rightV = Vector3( right[0], right[1], right[2] );
	c.upV = Vector3( up[0], up[1], up[2] );
	c.centre = cardCentre( set, worldOffset, sc );
}

/* The cut's coverage (lane IMPOSTORTEAR1): WW_IMPOSTOR_CUT=mean|strong forces rule 1 or 2 for every draw, read
 * by the drawer and not the caller so every path that draws a card has the way back. -1 = not forced. */
int envCutRule()
{
	WW_SWITCH_STATIC( int, v, []() {
		const QString s = wwEnvStr( "WW_IMPOSTOR_CUT" );
		if ( s.compare( QStringLiteral( "mean" ), Qt::CaseInsensitive ) == 0 )
			return 1;
		if ( s.compare( QStringLiteral( "strong" ), Qt::CaseInsensitive ) == 0 )
			return 2;
		return -1;
	}() );
	return v;
}


//! Why a set's cards are refused when its colour (or else its normal) sheet did not bind, by name.
QString sheetRefusal( Scene * scene, const ImpostorCardSet & set, bool haveColour )
{
	if ( !haveColour ) {
		QString arrayWhy;
		if ( set.layer >= 0 )
			arrayLayerTexture( scene, set.colour.localPath.isEmpty() ? set.colour.resolved : set.colour.localPath,
					set.layer, &arrayWhy );
		return set.layer >= 0
				? QStringLiteral( "the colour sheet's array layer %1 did not bind: %2" ).arg( set.layer ).arg( arrayWhy )
				: QStringLiteral( "the colour sheet did not bind: %1"
				"  (a loose set outside a data folder is unreachable by the texture cache --"
				" see ImpostorDraw::registerLooseSheets)" ).arg( set.colour.resolved );
	}
	return QStringLiteral( "the normal sheet did not bind: %1"
			"  (without it there is no height channel, so no depth and no blend)" ).arg( set.normal.resolved );
}

} // namespace

void ImpostorDraw::batchBegin()
{
	CardBatch & b = cardBatch();
	b = CardBatch();
	b.on = !batchRedPerDraw();
}

void ImpostorDraw::batchEnd( Scene * scene )
{
	CardBatch & b = cardBatch();
	const bool bound = b.on && b.prog;
	b = CardBatch();
	if ( bound && scene && scene->renderer ) {
		scene->renderer->stopProgram();
		scene->renderer->fn->glActiveTexture( GL_TEXTURE0 );
	}
}

/* lane EMPTY240 R7-4: build 80's `far cards slow draw: 196.3 ms = ... sheet roots 188.4`. Every card set walked up to 6
 * folders (a directory listing each) from its .lodm to its `textures` root, and the sets share a few folders. A
 * folder's answer (the root, or none) is now kept; the model still gets the root each time (addResourceRoot skips a
 * root it has). Red WW_SHEETROOTS_RED=1: the walk for every set, build 80. Line `far sheet roots:` (impostorchunk). */
static int g_rootSets = 0, g_rootWalks = 0;
static qint64 g_rootWalkNs = 0, g_rootAddNs = 0;

//! R7-4: a far-card draw ends; after 8 that made no layer the held sheet files go
void wwFarSheetsIdle()
{
	if ( ++sheetsIdle < 8 )
		return;
	sheetsIdle = 8;
	for ( SheetHeld & h : sheetHeld )
		if ( !h.tex.empty() )
			h = SheetHeld();
}

void wwFarSheetRootsTake( int & sets, int & walks, double & walkMs, double & addMs )
{
	sets = g_rootSets;
	walks = g_rootWalks;
	walkMs = double( g_rootWalkNs ) * 1e-6;
	addMs = double( g_rootAddNs ) * 1e-6;
	g_rootSets = g_rootWalks = 0;
	g_rootWalkNs = g_rootAddNs = 0;
}

QString ImpostorDraw::registerLooseSheets( Scene * scene, const ImpostorCardSet & set )
{
	if ( !scene || !scene->nifModel || !set.ok )
		return QString();
	static const bool rootsRed = wwEnvInt( "WW_SHEETROOTS_RED" ) == 1;
	static QHash<QString, QString> rootOf;	// R7-4: a .lodm folder -> its textures root ("" = none)
	g_rootSets++;
	QElapsedTimer rootClock;
	rootClock.start();
	const QString from = QFileInfo( set.lodmPath ).absolutePath();
	const auto known = rootsRed ? rootOf.constEnd() : rootOf.constFind( from );
	const bool walk = known == rootOf.constEnd();
	QString root;
	if ( !walk )
		root = *known;
	else
		g_rootWalks++;
	/* Registered whether or not the sheets are beside the `.lodm`. The earlier
	 * `fromLocal` early-out read as "only loose sets need this", but it is the
	 * OTHER case that needs it most: a set baked into a data-shaped tree has
	 * nothing beside its `.lodm` at all, so every sheet is a game path and the
	 * tree holding them is exactly what has to reach the resource list.
	 * Registering a root that is already installed costs a duplicate entry. */
	QDir dir = QFileInfo( set.lodmPath ).absoluteDir();
	for ( int up = 0; up < 6 && walk; up++ ) {
		const QStringList hits = dir.entryList( { QStringLiteral( "textures" ) },
												QDir::Dirs | QDir::NoDotAndDotDot );
		if ( !hits.isEmpty() ) {
			/* THE `textures` FOLDER ITSELF IS THE ROOT, not the tree above it.
			 *
			 * `BA2File` names a loose file by cutting the path at the first
			 * component that is one of ITS OWN data-folder names -- "textures",
			 * "meshes", "materials" and eleven more (`ba2file.cpp:371..422`) --
			 * and when the registered path contains none of them the prefix
			 * length is ZERO and every file is indexed under its whole absolute
			 * path. Registering the parent therefore indexed the sheets as
			 * `e:/.../fixture/textures/data/...dds` while every lookup asks for
			 * `textures/data/...dds`, and nothing was ever found although the
			 * files were plainly there. This is also why `find_paths` registers
			 * the SUBFOLDERS of a data directory and not the directory
			 * (`gamemanager.cpp:808`). The folder's own spelling is taken from
			 * the listing rather than assumed, because the cut is by name. */
			root = QDir::toNativeSeparators( dir.absoluteFilePath( hits.first() ) );
			/* THROUGH THE MODEL, NEVER THROUGH `GameManager` DIRECTLY.
			 * `addNIFResourcePath` replaces the model's GameResources object and
			 * deletes the old one; calling it here and dropping the result left
			 * `NifModel::gameResources` pointing at freed memory, and the next
			 * texture lookup segfaulted inside the paint event.
			 *
			 * The cast is because `Scene` holds the model as `const NifModel *`
			 * for reading; the object behind it is the window's own document and
			 * is not const. Registering a resource root is exactly as const as
			 * `findResourceFile`, which builds the archive index on demand
			 * through the same pointer. */
			break;
		}
		if ( !dir.cdUp() )
			break;
	}
	if ( walk && !rootsRed )
		rootOf.insert( from, root );
	g_rootWalkNs += rootClock.nsecsElapsed();
	if ( root.isEmpty() )
		return QString();
	rootClock.restart();
	const_cast< NifModel * >( scene->nifModel )->addResourceRoot( root );
	g_rootAddNs += rootClock.nsecsElapsed();
	return root;
}

QStringList ImpostorDraw::describeSelection( Scene * scene, const ImpostorCardSet & set,
												const Vector3 & worldOffset, const Options & opt )
{
	QStringList out;
	if ( !scene || !set.ok ) {
		out << QStringLiteral( "selection: no scene or the set was refused" );
		return out;
	}

	float camDir[3], w[3];
	int idx[3];
	selectFrames( scene, set, worldOffset, opt, camDir, idx, w );

	float look[3];
	{
		const ImpostorOct::Convention saved = ImpostorOct::g_convention;
		ImpostorOct::g_convention = effectiveConvention( set, opt );
		ImpostorOct::gridLookupDir( camDir, look );
		ImpostorOct::g_convention = saved;
	}
	float fi = 0.0f, fj = 0.0f;
	if ( !set.ring() )
		ImpostorOct::dirToGrid( look, set.oct, &fi, &fj );

	out << QStringLiteral( "convention %1 (%2, set token \"%3\")" ).arg(
			effectiveConvention( set, opt ) == ImpostorOct::Convention::AsBaked
				? QStringLiteral( "AsBaked" ) : QStringLiteral( "SpecLiteral" ),
			opt.forceConvention ? QStringLiteral( "FORCED by the caller" )
								: QStringLiteral( "from the set" ),
			set.conv.isEmpty() ? QStringLiteral( "none" ) : set.conv );
	out << QStringLiteral( "camdir %1 %2 %3" )
			.arg( double( camDir[0] ) ).arg( double( camDir[1] ) ).arg( double( camDir[2] ) );
	out << QStringLiteral( "lookdir %1 %2 %3" )
			.arg( double( look[0] ) ).arg( double( look[1] ) ).arg( double( look[2] ) );
	if ( set.ring() )
		out << QStringLiteral( "ring of %1 views, camera azimuth %2 deg" ).arg( set.views )
				.arg( double( std::atan2( camDir[1], camDir[0] ) * 57.2957795f ) );
	else
		out << QStringLiteral( "cell %1 %2 of %3" ).arg( double( fi ) ).arg( double( fj ) ).arg( set.oct );
	for ( int k = 0; k < 3; k++ ) {
		out << QStringLiteral( "frame %1 index %2 (i %3 j %4) weight %5" )
				.arg( k ).arg( idx[k] )
				.arg( idx[k] % set.cols() ).arg( idx[k] / set.cols() )
				.arg( double( w[k] ) );
	}
	if ( opt.shuffleFrames )
		out << QStringLiteral( "SHUFFLED: the indices above are the red control's, not the honest ones" );
	return out;
}

ImpostorDraw::Resolved ImpostorDraw::resolve( const Options & opt )
{
	WW_SWITCH_STATIC( float, envSlider, wwEnvIsSet( "WW_IMPOSTOR_SLIDER" )
			? qBound( 0.0f, float( wwEnvStr( "WW_IMPOSTOR_SLIDER" ).toDouble() ), 1.0f ) : -1.0f );
	WW_SWITCH_STATIC( bool, envSnap, wwEnvInt( "WW_IMPOSTOR_SNAP" ) != 0 );
	WW_SWITCH_STATIC( int, envSearch, wwEnvIsSet( "WW_IMPOSTOR_SEARCH" )
			? qBound( 0, wwEnvInt( "WW_IMPOSTOR_SEARCH" ), 64 ) : -1 );
	Resolved r;
	r.sliderForced = envSlider >= 0.0f;
	r.slider = r.sliderForced ? envSlider : qBound( 0.0f, opt.slider, 1.0f );
	r.snapForced = envSnap;
	r.snap = opt.snap || envSnap || r.slider <= 0.0f;
	r.frameCount = ( opt.heightBlend && !r.snap ) ? 3 : 1;
	/* The crisp end is the FLAT snap (bungo, 2026-09-23 13:1x); only the
	 * harness override (WW_IMPOSTOR_SNAP=1 / Options::snap) moves the lone
	 * frame by its depth. */
	r.parallax = opt.heightBlend && ( !r.snap || opt.snap || envSnap );
	r.searchForced = envSearch >= 0;
	r.searchSteps = r.searchForced ? envSearch
			: opt.depthSearchSteps >= 0 ? qBound( 0, opt.depthSearchSteps, 64 )
			: r.snap ? kCrispSearchSteps : kSmoothSearchSteps;
	r.sharpen = ( r.snap || r.slider >= 1.0f ) ? 1.0f : 1.0f / r.slider;
	/* THE CRISP CUT (R5, bungo 2026-09-24 21:1x). One frame at weight 1 under
	 * the stipple rule already cut exactly where that frame's coverage does;
	 * naming rule 2 here makes it so by construction, not by arithmetic. */
	r.cutRule = ( r.frameCount == 1 ) ? 2 : opt.cutRule;
	return r;
}

/* The LOD coloration's card band (lane LODLIVE1): the caller's tint (the flat card blue, a fading card magenta), except
 * an octahedral set at rest, which draws cyan with stripes for its frame size. 0 tint = off, no stripes. */
template <class P> static void cardBandUniforms( P * prog, const ImpostorDraw::Options & opt, const ImpostorCardSet & set )
{
	float t[3] = { opt.lodTint[0], opt.lodTint[1], opt.lodTint[2] };
	float stripe = 0.0f;
	if ( t[0] + t[1] + t[2] > 0.0f && opt.fadeOut <= 0.0f && set.oct > 0 ) {
		LodPreview::tintColour( LodPreview::Oct, t );
		stripe = float( LodPreview::octStripe( set.frameW ) );
	}
	prog->uni3f( "cardLodTint", t[0], t[1], t[2] );
	prog->uni1f( "cardLodStripe", stripe );
}

bool ImpostorDraw::drawCard( Scene * scene, const ImpostorCardSet & set,
								const Vector3 & worldOffset, const Options & opt, QString * why )
{
	auto refuse = [why]( const QString & msg ) -> bool {
		if ( why )
			*why = msg;
		return false;
	};

	if ( !scene || !scene->renderer )
		return refuse( QStringLiteral( "no scene or no renderer" ) );
	if ( !set.ok )
		return refuse( QStringLiteral( "the set was refused at load: %1" ).arg( set.error ) );

	wwImpostorTrace( "A enter" );
	// lane FARLOD1: the cell view's far cards take the cell variant (the cell's lights, fog, imagespace)
	const char * progName = opt.cellLit ? "impostor_cell.prog" : "impostor_oct.prog";
	CardBatch & batch = cardBatch();
	// lane PERF1: in a batch the program, its pass-wide uniforms and the state stay from the card before
	const bool fresh = !batch.on || !batch.prog || batch.progName != progName;
	NifSkopeOpenGLContext::Program * prog = fresh ? scene->renderer->useProgram( progName ) : batch.prog;
	wwImpostorTrace( prog ? "B useProgram ok" : "B useProgram null" );
	if ( !prog )
		return refuse( QStringLiteral( "res/shaders/%1 did not compile or was not found" ).arg( progName ) );
	if ( fresh && opt.cellLit ) {
		// both act on the bound program and do nothing where it lacks their uniforms
		wwLookdevFogUniforms( scene );
		wwCellLightsUniforms( scene );
		prog->uni1b( "cardLightRed", wwCardLightRed() );
		prog->uni1b( "cardSunRed", wwCardSunRed() );	// lane DEBUGVIEW1 item 2
		wwCloudShadowUniforms( scene, prog, false, 0.0f );
	}
	if ( batch.on && fresh ) {
		batch.prog = prog;
		batch.progName = progName;
		batch.set = nullptr;
		batch.eye = eyeWorld( scene );
	}

	// ---- the sheets ------------------------------------------------------
	const bool sameSet = batch.on && !fresh && batch.set == &set;
	bool haveColour = sameSet && batch.haveColour, haveNormal = sameSet && batch.haveNormal;
	if ( !sameSet ) {
		const int waits0 = sheetWaits;
		haveColour = bindSheet( scene, prog, "ColourSheet", set.colour, 0, set.layer );
		wwImpostorTrace( "C colour bound" );
		haveNormal = bindSheet( scene, prog, "NormalSheet", set.normal, 1, set.nLayer() );
		wwImpostorTrace( "D normal bound" );
		const bool haveMask   = bindSheet( scene, prog, "MaskSheet",   set.mask,   2, set.layer );
		const bool haveEmiss  = bindSheet( scene, prog, "EmissiveSheet", set.emissive, 3, set.layer );
		wwImpostorTrace( "E aux bound" );
		if ( sheetWaits != waits0 )
			haveColour = false;	// R6-5: a sheet waits a paint, its set waits with it (no card without its mask)
		if ( haveColour && haveNormal ) {
			prog->uni1b( "hasMaskSheet", haveMask );
			prog->uni1b( "hasEmissiveSheet", haveEmiss );
			prog->uni1b( "familyPbr", set.pbr );
			prog->uni1b( "maskRvaos", set.maskRvaos );
			prog->uni1f( "cardSpecular", set.specular );
			prog->uni1f( "emissiveScale", set.emissiveScale );
		}
		if ( batch.on ) {
			batch.set = &set;
			batch.haveColour = haveColour;
			batch.haveNormal = haveNormal;
		}
	}

	if ( !haveColour || !haveNormal )
		batch.prog = nullptr;	// a refusal unbinds the program: the next card binds it again
	if ( !haveColour || !haveNormal ) {
		scene->renderer->stopProgram();
		return refuse( sheetRefusal( scene, set, haveColour ) );
	}

	// ---- which frames, and the billboard (pickCard: the one function the instanced pass shares) ----
	const ImpostorDraw::Resolved rs = ImpostorDraw::resolve( opt );
	CardPick pick;
	pickCard( scene, set, worldOffset, opt, rs, nullptr, pick );
	wwImpostorTrace( "F frames selected" );
	const int frameCount = pick.frameCount;
	const float sc = pick.sc;

	const GLint locRect   = prog->uniLocation( "frameRect" );
	const GLint locWeight = prog->uniLocation( "frameWeight" );
	const GLint locRight  = prog->uniLocation( "frameRight" );
	const GLint locUp     = prog->uniLocation( "frameUp" );
	const GLint locFwd    = prog->uniLocation( "frameFwd" );
	const GLint locOffset = prog->uniLocation( "frameOffset" );

	for ( int k = 0; k < frameCount; k++ ) {
		const int i = pick.idx[k] % set.cols();
		const int j = pick.idx[k] / set.cols();
		CardFrame f;
		frameData( set, opt, i, j, f );
		if ( locRect >= 0 )
			scene->renderer->fn->glUniform4fv( locRect + k, 1, f.rect );
		if ( locWeight >= 0 )
			scene->renderer->fn->glUniform1f( locWeight + k, pick.w[k] );
		if ( locRight >= 0 )
			scene->renderer->fn->glUniform3fv( locRight + k, 1, f.right );
		if ( locUp >= 0 )
			scene->renderer->fn->glUniform3fv( locUp + k, 1, f.up );
		if ( locFwd >= 0 )
			scene->renderer->fn->glUniform3fv( locFwd + k, 1, f.fwd );
		if ( locOffset >= 0 ) {
			const float off[2] = { f.offR * sc, f.offU * sc };
			scene->renderer->fn->glUniform2fv( locOffset + k, 1, off );
		}
	}
	prog->uni1i( "frameCount", frameCount );
	wwImpostorTrace( "G per-frame uniforms" );

	const Vector3 & fwdV = pick.fwdV, & rightV = pick.rightV, & upV = pick.upV, & centre = pick.centre;
	const Vector3 eye = batch.on ? batch.eye : eyeWorld( scene );

	prog->uni3f( "cardCenter", centre[0], centre[1], centre[2] );
	prog->uni2f( "cardHalf", set.halfW * sc, set.halfH * sc );
	prog->uni3f( "cardRight", rightV[0], rightV[1], rightV[2] );
	prog->uni3f( "cardUp", upV[0], upV[1], upV[2] );
	prog->uni3f( "cardFwd", fwdV[0], fwdV[1], fwdV[2] );
	prog->uni3f( "cardEyeModel", eye[0], eye[1], eye[2] );
	prog->uni1b( "cardOrtho", false );
	prog->uni1f( "cardDepthSpan", set.depthSpan * sc );
	prog->uni1f( "cardMipCap", float( set.mips ) );

	/* THE SET'S OWN COVERAGE CONTRACT, not a constant of this viewer. A set
	 * that declares none sends base 0, which is how the shader's `coverageOf`
	 * is told to treat the alpha as the raw fraction. */
	prog->uni1f( "cardCovFloor", set.covOk() ? float( set.covFloor ) / 255.0f : 0.0f );
	prog->uni1f( "cardCovBase",  set.covOk() ? float( set.covBase )  / 255.0f : 0.0f );

	/* The cut, in the DECODED fraction domain the shader now works in. The
	 * default is VANILLA'S LOD alpha test, 128/255, for every set -- see
	 * `ImpostorDrawOptions::alphaThreshold` (lane IMPOSTORFIN1). The set's
	 * own `floor` is no longer the default; `WW_IMPOSTOR_ALPHA=0.0627` draws
	 * the old picture. */
	const float thr = ( opt.alphaThreshold >= 0.0f ) ? opt.alphaThreshold
			: kImpostorVanillaCut;
	prog->uni1f( "alphaThreshold", thr );
	prog->uni1b( "useHeightBlend", rs.parallax );
	/* The cut's coverage (lane IMPOSTORTEAR1): 0 the stippled cut, 1 the old
	 * 3-frame mean, 2 the strongest frame alone (see ImpostorDrawOptions::cutRule).
	 * WW_IMPOSTOR_CUT=mean|strong is read here and not by the caller so every
	 * path that draws a card has the way back. */
	prog->uni1i( "cutRule", envCutRule() >= 0 ? envCutRule() : rs.cutRule );
	/* The depth search (lane IMPOSTORDEPTH1): the slider's number unless
	 * Options or WW_IMPOSTOR_SEARCH=N force one (clamped to 64 so a typo cannot
	 * hang the GPU). The coverage is always decoded per texel, then filtered:
	 * that is the shader's only path now (lane IMPOSTORDEPTH2). */
	prog->uni1i( "depthSearchSteps", rs.searchSteps );
	prog->uni1b( "useDepthOffset", opt.depthOffset );
	prog->uni1b( "useBakedAo", opt.bakedAo );
	prog->uni1i( "debugChannel", opt.debugChannel );
	prog->uni1f( "swayAmplitude", opt.swayAmplitude );
	prog->uni1f( "swayPhase", opt.swayPhase );
	prog->uni1f( "cardFadeOut", opt.fadeOut );	// lane PERFLOAD1 P7
	prog->uni1f( "cardFadeFrame", opt.fadeFrame );
	cardBandUniforms( prog, opt, set );	// lane PERFLOAD1 P8, LODLIVE1

	wwImpostorTrace( "H card uniforms" );
	if ( fresh ) {
		prog->uni4m( "modelViewMatrix", scene->view.toMatrix4() );
		wwImpostorTrace( "I modelview" );

		// ---- state -------------------------------------------------------
		/* Alpha TEST, not alpha blend: the card's coverage is a cut-out (spec
		 * 311..316) and it writes depth. Blending it would put it in the
		 * transparent pass, where it could not write the depth the pixel offset
		 * exists to write, and two cards would fight over order. */
		glDisable( GL_BLEND );
		glEnable( GL_DEPTH_TEST );
		glDepthFunc( GL_LEQUAL );
		glDepthMask( GL_TRUE );
		glDisable( GL_CULL_FACE );
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		wwImpostorTrace( "J state set" );
	}

	const float * attrs[8] = { kQuadPos, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, kQuadUv };
	scene->renderer->drawShape( 4, kQuadAttrMask, 6, GL_TRIANGLES, GL_UNSIGNED_SHORT, attrs, kQuadIdx );
	PassTime::countDraw( 1 );	// lane FARCARD1: the far cards were missing from the census draws
	wwImpostorTrace( "K drawShape returned" );

	if ( !batch.on ) {
		scene->renderer->stopProgram();
		scene->renderer->fn->glActiveTexture( GL_TEXTURE0 );
	}
	wwImpostorTrace( "L done" );

	if ( why )
		why->clear();
	return true;
}

/* ---- lane FARCARD1: the instanced card pass (impostordraw.h) ----
 * WHOLEFRAME (perfresearch1): the far-cards pass cost 17 ms on Concord, one draw per card with ~30 by-name
 * uniforms and a geometry hash each. Shipped games draw impostors instanced, the per-instance data in a buffer:
 * here one RGBA32F texture buffer of 6 texels a card, a per-set frame table built once per arming, one quad VAO
 * and one glDrawElementsInstanced per set. */
namespace {

struct InstGl
{
	QOpenGLContext * cx = nullptr;
	GLuint vao = 0, vbo = 0, ibo = 0, dataBuf = 0, dataTex = 0, tabBuf = 0, tabTex = 0;
	quint64 tabKey = ~quint64( 0 );
	QHash< const ImpostorCardSet *, int > tabBase;		// a set's first texel in the frame table
	std::vector< float > tab;
	bool tabDirty = false;
	QHash< const ImpostorSheet *, GLuint > layerIds;	// an array-layer sheet's texture, resolved once per arming
	std::vector< float > data;
	/* lane FARCARDPICK1, the GPU pick: the static card buffer. kSlotFloats a placement slot (impostor_inst.vert's
	 * WW_CARD_GPUPICK layout), kept while the armed sets hold (tabKey) and re-sent only where a slot's floats
	 * changed; this pass's visible slots follow it, 4 a texel. */
	GLuint slotBuf = 0;
	std::vector< float > slotData;	// not `slots`: a Qt macro
	std::vector< float > slotList;
	size_t slotCap = 0;		// slotBuf's size in floats
};

constexpr int kSlotFloats = 8;		// impostor_inst.vert's WW_CARD_GPUPICK slot: 2 texels

InstGl & instGl()
{
	static InstGl g;
	return g;
}

constexpr int kInstTexels = 6;		// impostor_inst.vert's cardData layout

//! bindSheet, with an array layer's file resolved once per arming instead of once per pass.
bool bindInstSheet( Scene * scene, NifSkopeOpenGLContext::Program * prog, const char * uniform,
					const ImpostorSheet & sheet, int unit, int layer, InstGl & g )
{
	if ( layer < 0 )
		return bindSheet( scene, prog, uniform, sheet, unit, -1 );
	const GLint loc = prog->uniLocation( uniform );
	if ( loc < 0 )
		return false;
	auto it = g.layerIds.constFind( &sheet );
	if ( it == g.layerIds.constEnd() ) {
		const int waits0 = sheetWaits;
		const GLuint id = layerSheetId( scene, sheet, layer );
		if ( sheetWaits != waits0 )	// R6-5: it waits a paint, asked again next paint
			return false;
		it = g.layerIds.insert( &sheet, id );
	}
	if ( !*it )
		return false;
	auto * fn = scene->renderer->fn;
	fn->glActiveTexture( GL_TEXTURE0 + GLenum( unit ) );
	fn->glBindTexture( GL_TEXTURE_2D, *it );
	fn->glUniform1i( loc, unit );
	return true;
}

//! The set's frame table, appended on its first card: 4 texels a frame, frame index = i + j * cols.
int frameTableBase( const ImpostorCardSet & set, const ImpostorDraw::Options & opt, InstGl & g )
{
	const auto it = g.tabBase.constFind( &set );
	if ( it != g.tabBase.constEnd() )
		return *it;
	const int base = int( g.tab.size() / 4 );
	const int cols = set.cols(), n = cols * set.rows();
	for ( int f = 0; f < n; f++ ) {
		CardFrame fr;
		frameData( set, opt, f % cols, f / cols, fr );
		const float t[16] = { fr.rect[0], fr.rect[1], fr.rect[2], fr.rect[3],
			fr.right[0], fr.right[1], fr.right[2], fr.offR,
			fr.up[0], fr.up[1], fr.up[2], fr.offU,
			fr.fwd[0], fr.fwd[1], fr.fwd[2], 0.0f };
		g.tab.insert( g.tab.end(), t, t + 16 );
	}
	g.tabBase.insert( &set, base );
	g.tabDirty = true;
	return base;
}

/*! lane FARCARDPICK1: WW_FARCARD_PICKDUMP=<file> writes the first pass's cards once, each with the GPU pick's
 *  inputs and the CPU pick's answer (pickCard, whichever pick draws), for the offline unit tests/features/far-lod/farcardpick:
 *  eye.xyz centre.xyz N V ring asBaked shuffle sharpen frameCount | idx0..2 w0..2 right.xyz up.xyz fwd.xyz */
void dumpPicks( const Scene * scene, const QVector< ImpostorDraw::InstCard > & cards, const ImpostorDraw::Options & opt,
				const ImpostorDraw::Resolved & rs, const Vector3 & eye )
{
	static bool done = false;
	if ( done || cards.isEmpty() )
		return;
	const QString path = wwEnvStr( "WW_FARCARD_PICKDUMP" );
	if ( path.isEmpty() )
		return;
	done = true;
	QFile f( path );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) {
		qWarning().noquote() << QStringLiteral( "far cards: pick dump %1 cannot be written" ).arg( path );
		return;
	}
	QByteArray out;
	out += "# far card picks (WW_FARCARD_PICKDUMP): eye.xyz centre.xyz N V ring asBaked shuffle sharpen frameCount"
		   " | idx0..2 w0..2 right.xyz up.xyz fwd.xyz\n";
	char line[640];
	for ( const ImpostorDraw::InstCard & c : cards ) {
		const ImpostorCardSet & set = *c.set;
		ImpostorDraw::Options o = opt;
		o.worldScale = c.scale;
		o.swayPhase = c.swayPhase;
		CardPick pk;
		pickCard( scene, set, Vector3( c.offset[0], c.offset[1], c.offset[2] ), o, rs, &eye, pk );
		const bool asBaked = effectiveConvention( set, opt ) == ImpostorOct::Convention::AsBaked;
		std::snprintf( line, sizeof( line ),
			"%.9g %.9g %.9g %.9g %.9g %.9g %d %d %d %d %d %.9g %d | %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g"
			" %.9g %.9g %.9g\n",
			double( eye[0] ), double( eye[1] ), double( eye[2] ),
			double( pk.centre[0] ), double( pk.centre[1] ), double( pk.centre[2] ),
			set.oct, set.views, set.ring() ? 1 : 0, asBaked ? 1 : 0, opt.shuffleFrames ? 1 : 0, double( rs.sharpen ),
			ImpostorPick::framesDrawn( set.ring(), rs.frameCount ),
			pk.idx[0], pk.idx[1], pk.idx[2], double( pk.w[0] ), double( pk.w[1] ), double( pk.w[2] ),
			double( pk.rightV[0] ), double( pk.rightV[1] ), double( pk.rightV[2] ),
			double( pk.upV[0] ), double( pk.upV[1] ), double( pk.upV[2] ),
			double( pk.fwdV[0] ), double( pk.fwdV[1] ), double( pk.fwdV[2] ) );
		out += line;
	}
	f.write( out );
	qInfo().noquote() << QStringLiteral( "far cards: pick dump, %1 cards to %2" ).arg( cards.size() ).arg( path );
}

void instGlCreate( Scene * scene, InstGl & g )
{
	auto * fn = scene->renderer->fn;
	fn->glGenVertexArrays( 1, &g.vao );
	fn->glBindVertexArray( g.vao );
	fn->glGenBuffers( 1, &g.vbo );
	fn->glBindBuffer( GL_ARRAY_BUFFER, g.vbo );
	fn->glBufferData( GL_ARRAY_BUFFER, GLsizeiptr( sizeof( kQuadPos ) + sizeof( kQuadUv ) ), nullptr, GL_STATIC_DRAW );
	fn->glBufferSubData( GL_ARRAY_BUFFER, 0, GLsizeiptr( sizeof( kQuadPos ) ), kQuadPos );
	fn->glBufferSubData( GL_ARRAY_BUFFER, GLintptr( sizeof( kQuadPos ) ), GLsizeiptr( sizeof( kQuadUv ) ), kQuadUv );
	fn->glEnableVertexAttribArray( 0 );
	fn->glVertexAttribPointer( 0, 3, GL_FLOAT, GL_FALSE, 0, nullptr );
	fn->glEnableVertexAttribArray( 7 );
	fn->glVertexAttribPointer( 7, 2, GL_FLOAT, GL_FALSE, 0, reinterpret_cast< const void * >( sizeof( kQuadPos ) ) );
	fn->glGenBuffers( 1, &g.ibo );
	fn->glBindBuffer( GL_ELEMENT_ARRAY_BUFFER, g.ibo );
	fn->glBufferData( GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr( sizeof( kQuadIdx ) ), kQuadIdx, GL_STATIC_DRAW );
	fn->glBindVertexArray( 0 );
	fn->glBindBuffer( GL_ARRAY_BUFFER, 0 );
	fn->glGenBuffers( 1, &g.dataBuf );
	fn->glGenBuffers( 1, &g.tabBuf );
	fn->glGenBuffers( 1, &g.slotBuf );
	fn->glGenTextures( 1, &g.dataTex );
	fn->glGenTextures( 1, &g.tabTex );
}

} // namespace

bool ImpostorDraw::instancedOn( Scene * scene )
{
	WW_SWITCH_STATIC( bool, off, !wwSwitchEcho( "far cards instanced", !( qgetenv( "WW_FARCARD" ) == "0" || qgetenv( "WW_FARCARD_RED" ) == "percard" ) ) );	// lane LIVESET1: per frame
	if ( off || !scene )
		return false;
	if ( WwVkPresent::viewIsNative() )
		return true;
	if ( !scene->renderer )
		return false;
	static GLint units = -1;
	if ( units < 0 )
		scene->renderer->fn->glGetIntegerv( GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &units );
	return units > WwCellUnit::CardFrames;
}

/* lane VKFAR2 (row G3): the far cards on the present device's tone frame (vkfarcardsdraw.inc). impostor_cellinstez's
 * pass-wide uniforms are set on prog and the card buffers bound; setUp( s ) binds set s's sheets and sets its uniforms as
 * GL's loop does (false: GL skips the set too). true: every set drew there; false: GL's loop draws them (the "vk far:" line). */
/* lane VKFLIGHT17: GL's program key -> the cards' twin: 0 the base (FOGLEAK), 1 the all-on RT key (ReSTIR + RTDDGI + cascades),
 * 2 the DG key (the Ray-traced GI row with no RT preset); -1 any other key (GL draws, the line names it). The loader gives
 * impostor_cellinstez no WW_FRAME_UBO (vkframe_spirv.sh fxkr / fxkd) */
static int farCardsTwinOf( const std::string & d )
{
	if ( d == "WW_CELL_FOGLEAK" )
		return 0;
	if ( d == "WW_CELL_FOGLEAK+WW_CELL_RESTIR+WW_CELL_RTDDGI+WW_CELL_RTDDGI_CASCADES" )
		return 1;
	if ( d == "WW_CELL_FOGLEAK+WW_CELL_RTDDGI+WW_CELL_RTDDGI_CASCADES" )
		return 2;
	return -1;
}

static bool farCardsOnVulkan( Renderer * r, NifSkopeOpenGLContext::Program * prog, int nSets, const std::function< bool( int ) > & setUp,
	const QVector< int > & count, int & draws, int & drawn )
{
	auto * fn = r->fn;
	GLint drawFb = 0;
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFb );
	const GLuint color = wwCellHdrVkToneColor( GLuint( drawFb ) );
	if ( !color )
		return false;	// not the present device's tone frame: GL's, as before
	static QString said;
	static auto at = std::chrono::steady_clock::now();
	auto say = [&]( const QString & line ) {
		if ( line == said )
			return;
		said = line;
		at = std::chrono::steady_clock::now();
		qInfo().noquote() << line;
	};
	if ( !WwVkPresent::shareWanted( "WW_VKVIEW_FARCARD_RED" ) ) {
		say( QStringLiteral( "vk far: cards on GL (red WW_VKVIEW_FARCARD_RED=1 or the view not on Vulkan)" ) );
		return false;
	}
	static WwVkPresent::FarCardsRun t;
	t.sets.clear();
	t.red = 0;
	std::string why;
	bool drew = false;
	int nDraws = 0, nDrawn = 0;
	const void * ubo = wwGlobalUboBytes( r );
	auto onGl = [&]( const std::string & w ) { WwVkPresent::farCardsOnGl( w.c_str() ); };
	// GL state the pipeline does not take from GL: refused rather than drawn otherwise
	GLboolean cm[4] = {};
	fn->glGetBooleanv( GL_COLOR_WRITEMASK, cm );
	GLdouble dr[2] = {};
	fn->glGetDoublev( GL_DEPTH_RANGE, dr );
	const char * stateWhy = fn->glIsEnabled( GL_SCISSOR_TEST ) ? "the scissor test is on"
		: fn->glIsEnabled( GL_POLYGON_OFFSET_FILL ) ? "a polygon offset is on"
		: fn->glIsEnabled( GL_SAMPLE_ALPHA_TO_COVERAGE ) ? "alpha to coverage is on"
		: fn->glIsEnabled( GL_DEPTH_CLAMP ) ? "depth clamp is on"
		: fn->glIsEnabled( GL_SAMPLE_SHADING ) ? "sample shading is on"
		: ( !cm[0] || !cm[1] || !cm[2] || !cm[3] ) ? "a colour channel is masked"
		: ( dr[0] != 0.0 || dr[1] != 1.0 ) ? "the depth range is not 0..1" : nullptr;
	if ( !wwFogLeakShaderDefine() ) {
		onGl( "WW_CELL_FOGLEAK=0: GL's program is not the Vulkan pass's twin" );
	} else if ( wwCellGiVis() == 1 || wwCellPrtOn() || wwDebugViewShaderDefine() ) {
		onGl( "GL's program carries a loader define no Vulkan twin has (GI march, PRT, debug views)" );
	} else if ( prog->wwDefs.find( "RESTIRGI" ) != std::string::npos ) {
		onGl( "ReSTIR GI's key in GL's program (no far-card twin: base, RT, DG only)" );
	} else if ( !ubo ) {
		onGl( "the global uniform buffer's bytes are not known for this context" );
	} else if ( stateWhy ) {
		onGl( stateWhy );
	} else if ( farCardsTwinOf( prog->wwDefs ) < 0 ) {
		onGl( "GL's program key '" + prog->wwDefs + "' has no far-card twin (base, RT, DG only)" );
	} else {
		const int vi = farCardsTwinOf( prog->wwDefs );
		t.v = vi;
		wwCellHdrFrameSize( t.w, t.h );
		GLint vp[4] = {};
		fn->glGetIntegerv( GL_VIEWPORT, vp );
		std::memcpy( t.vp, vp, sizeof( t.vp ) );
		t.color = color;
		std::memcpy( t.global, ubo, sizeof( t.global ) );
		// GL's stencil: the cards leave it as the pass before set it; both faces must agree (one Vulkan state for both)
		WwVkPresent::FarCardsStencil & sc = t.stencil;
		sc = WwVkPresent::FarCardsStencil();
		sc.on = fn->glIsEnabled( GL_STENCIL_TEST );
		static const GLenum kFront[7] = { GL_STENCIL_FUNC, GL_STENCIL_REF, GL_STENCIL_VALUE_MASK, GL_STENCIL_WRITEMASK, GL_STENCIL_FAIL,
			GL_STENCIL_PASS_DEPTH_FAIL, GL_STENCIL_PASS_DEPTH_PASS };
		static const GLenum kBack[7] = { 0x8800, 0x8CA3, 0x8CA4, 0x8CA5, 0x8801, 0x8802, 0x8803 };
		GLint f[7] = {}, b[7] = {};
		for ( int i = 0; i < 7; i++ ) {
			fn->glGetIntegerv( kFront[i], &f[i] );
			fn->glGetIntegerv( kBack[i], &b[i] );
		}
		bool ok = !sc.on || std::equal( f, f + 7, b );
		if ( !ok )
			why = "GL's front and back stencil differ";
		sc.func = f[0];
		sc.ref = f[1];
		sc.mask = f[2] & 0xFF;
		sc.write = f[3] & 0xFF;
		sc.sfail = f[4];
		sc.zfail = f[5];
		sc.zpass = f[6];
		// impostor_cellinstez_ps's t0..t25 (vkframe_spirv.sh, farcards_view_ps); the sheets' four come from each set
		static const char * const kName[26] = { "atApTex", "volAirTerr", "volAirRainMap", "volTex", "volTile", "volAirNoise",
			"cellCluster", "cellIsBloom", "cellIsLut", "cellLights", "cellShadow", "cellCtGbuf", "cellFarSlots", "cellFarRecs",
			"cellFarPlaced", "cellSsgi", nullptr, "ussCloudMap", "cardSceneDepth", nullptr, nullptr, nullptr, "cellGi", "cellGiSlots",
			"cellRooms", "cellAoDecal" };
		static const int kType[26] = { 1, 2, 0, 1, 0, 1, 5, 0, 1, 5, 3, 0, 5, 5, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 0 };
		// lane VKFLIGHT17: the RT / DG twins' t0..t51 (FarLodBindingsVk.hlsli; t47..t50 the sheets, from each set)
		static const char * const kRtName[52] = { "cellLights", "cellGi", "cellGiSlots", "cellRooms", "cellIsLut", "cellIsBloom", "cellShadow",
			"cellRestir", "cellFarSlots", "cellFarRecs", "cellFarPlaced", nullptr, nullptr, "cellCtGbuf", nullptr, "cellAoDecal", "cellSsgi",
			nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, "atApTex", "volTex", "volTile", "volAirTerr", "volAirRainMap",
			"volAirNoise", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, "cellGiHalf", "cellGiHalfKey", nullptr,
			nullptr, "cellDdgiAtlas", "cellCluster", "cardSceneDepth", nullptr, nullptr, nullptr, nullptr, "ussCloudMap" };
		static const int kRtType[52] = { 5, 1, 1, 1, 1, 0, 3, 5, 5, 5, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 2, 0, 1, 0, 0, 0, 0,
			0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 5, 0, 0, 0, 0, 0, 0 };
		const char * const * names = vi ? kRtName : kName;
		const int * types = vi ? kRtType : kType;
		const int nTex = vi ? 52 : 26;
		for ( int k = 0; k < nTex && ok; k++ ) {
			t.tex[k] = WwVkPresent::FarCardTex();
			if ( names[k] )
				ok = WwVkPresent::fcTexOf( fn, prog->id, names[k], types[k], t.tex[k], why );
		}
		if ( ok )
			ok = WwVkPresent::fcTexOf( fn, prog->id, "cardData", 5, t.cardData, why )
				&& WwVkPresent::fcTexOf( fn, prog->id, "cardFrames", 5, t.cardFrames, why );
		if ( ok && nSets > int( t.sets.capacity() ) )
			t.sets.reserve( size_t( nSets ) );
		if ( ok ) {
			// the pass-wide b31 once; per set only the uniforms GL's loop sets per set
			static std::uint8_t base[WwVkPresent::kFcLooseMax];
			std::memset( base, 0, sizeof( base ) );
			const WwVkPresent::FxField * psT = vi == 1 ? WwVkPresent::kT_farcardsRt : vi == 2 ? WwVkPresent::kT_farcardsDg : WwVkPresent::kT_farcards;
			const int psN = vi == 1 ? int( std::size( WwVkPresent::kT_farcardsRt ) ) : vi == 2 ? int( std::size( WwVkPresent::kT_farcardsDg ) )
				: int( std::size( WwVkPresent::kT_farcards ) );
			WwVkPresent::fxPack( fn, prog->id, psT, psN, base );
			auto perOf = []( const WwVkPresent::FxField * tab, int n ) {
				static const char * const kPer[] = { "hasMaskSheet", "hasEmissiveSheet", "familyPbr", "emissiveScale", "cardMipCap",
					"cardCovFloor", "cardCovBase", "cardBase", "frameTableBase", "cardLodTint", "cardLodStripe" };
				std::vector< WwVkPresent::FxField > out;
				for ( int i = 0; i < n; i++ )
					for ( const char * pn : kPer )
						if ( std::strcmp( tab[i].name, pn ) == 0 )
							out.push_back( tab[i] );
				return out;
			};
			static const std::vector< WwVkPresent::FxField > perSets[3] = {
				perOf( WwVkPresent::kT_farcards, int( std::size( WwVkPresent::kT_farcards ) ) ),
				perOf( WwVkPresent::kT_farcardsRt, int( std::size( WwVkPresent::kT_farcardsRt ) ) ),
				perOf( WwVkPresent::kT_farcardsDg, int( std::size( WwVkPresent::kT_farcardsDg ) ) ) };
			const std::vector< WwVkPresent::FxField > & perSet = perSets[vi];
			static const char * const kSheet[4] = { "ColourSheet", "NormalSheet", "MaskSheet", "EmissiveSheet" };
			for ( int s = 0; s < nSets && ok; s++ ) {
				if ( !setUp( s ) )
					continue;
				t.sets.emplace_back();
				WwVkPresent::FarCardsSet & cs = t.sets.back();
				cs.count = count.at( s );
				for ( int j = 0; j < 4 && ok; j++ )
					ok = WwVkPresent::fcTexOf( fn, prog->id, kSheet[j], 0, cs.sheet[j], why );
				std::memcpy( cs.loose, base, sizeof( cs.loose ) );
				WwVkPresent::fxPack( fn, prog->id, perSet.data(), int( perSet.size() ), cs.loose );
				std::memset( cs.vsLoose, 0, sizeof( cs.vsLoose ) );
				WwVkPresent::fxPack( fn, prog->id, WwVkPresent::kT_farcardsVs, int( std::size( WwVkPresent::kT_farcardsVs ) ), cs.vsLoose );
				nDraws++;
				nDrawn += cs.count;
			}
		}
		if ( !ok )
			onGl( why );
		else if ( t.sets.empty() )
			drew = true;	// every set skipped (GL's loop skips them too): nothing to draw on either side
		else
			drew = WwVkPresent::farCardsRun( t, why );
	}
	if ( drew ) {
		draws = nDraws;
		drawn = nDrawn;
	}
	const WwVkPresent::FxStat st = WwVkPresent::takeFarCardsStat();
	static WwVkPresent::FxStat sum;
	static int sumSets = 0, sumCards = 0;
	sum.runs += st.runs;
	sum.gl += st.gl;
	sum.fails += st.fails;
	sum.cpuMs += st.cpuMs;
	sum.maxMs = std::max( sum.maxMs, st.maxMs );
	sum.copies += st.copies;
	sum.pipelines = st.pipelines;
	sum.buildMs = st.buildMs;
	if ( st.runs > 0 ) {
		sumSets = nDraws;
		sumCards = nDrawn;
	}
	if ( !st.glWhy.empty() )
		sum.glWhy = st.glWhy;
	if ( !st.failWhy.empty() )
		sum.failWhy = st.failWhy;
	if ( std::chrono::duration< double >( std::chrono::steady_clock::now() - at ).count() >= 5.0 || !said.startsWith( QStringLiteral( "vk far: cards on V" ) ) ) {
		QString line = sum.runs > 0
			? QStringLiteral( "vk far: cards on Vulkan %1 passes (last %2 sets, %3 cards; impostor_instez + impostor_cellinstez into the tone frame "
				"+ depth + GL's stencil, one crossing; %4 pipelines built in %5 ms; %6 input copies; drawing thread %7 ms, max %8)" )
				.arg( sum.runs ).arg( sumSets ).arg( sumCards ).arg( sum.pipelines ).arg( sum.buildMs, 0, 'f', 1 ).arg( sum.copies )
				.arg( sum.cpuMs / sum.runs, 0, 'f', 3 ).arg( sum.maxMs, 0, 'f', 3 )
			: QStringLiteral( "vk far: cards on Vulkan wanted, 0 passes drawn" );
		if ( sum.gl > 0 )
			line += QStringLiteral( ", on GL %1 passes (last: %2)" ).arg( sum.gl ).arg( QString::fromStdString( sum.glWhy ) );
		if ( sum.fails > 0 )
			line += QStringLiteral( ", refused %1 (last: %2)" ).arg( sum.fails ).arg( QString::fromStdString( sum.failWhy ) );
		said.clear();
		say( line );
		sum = WwVkPresent::FxStat();
	}
	return drew;
}

namespace
{
struct NativeSheetEntry
{
	std::uintptr_t twinKey = 0;
	int w = 0, h = 0, levels = 1;
	unsigned glFmt = 0;
	bool failed = false;
};

static bool nativeSheetTwin( const ImpostorSheet & sheet, int layer, WwVkPresent::FarCardTex & out )
{
	out = WwVkPresent::FarCardTex();
	out.type = 0;
	out.minF = 0x2703;  // GL_LINEAR_MIPMAP_LINEAR
	out.magF = 0x2601;  // GL_LINEAR
	out.wrap[0] = out.wrap[1] = out.wrap[2] = 0x812F;  // GL_CLAMP_TO_EDGE
	const QString & primary = !sheet.localPath.isEmpty() ? sheet.localPath : sheet.resolved;
	if ( primary.isEmpty() )
		return false;
	const int effLayer = std::max( layer, 0 );
	const QString cacheKey = primary + QChar( '#' ) + QString::number( effLayer );
	static QHash<QString, NativeSheetEntry> sCache;
	static std::uint64_t sCacheGen = 0;
	static std::uintptr_t sNextKey = 0xF4C00001u;
	const std::uint64_t gen = WwVkPresent::directCacheGen();
	if ( sCacheGen != gen ) {
		sCache.clear();
		sCacheGen = gen;
	}
	// Wave 151B: check cache BEFORE QFileInfo::exists() to avoid 100+ Win32 stat() syscalls per frame
	auto it = sCache.find( cacheKey );
	if ( it != sCache.end() ) {
		if ( it->failed || !it->twinKey )
			return false;
		if ( WwVkPresent::farTwinIs( it->twinKey, 0 ) ) {
			out.twinKey = it->twinKey;
			out.w = it->w;
			out.h = it->h;
			out.levels = it->levels;
			out.glFmt = it->glFmt;
			out.minF = 0x2703; // GL_LINEAR_MIPMAP_LINEAR
			out.magF = 0x2601; // GL_LINEAR
			out.wrap[0] = out.wrap[1] = out.wrap[2] = 0x812F; // GL_CLAMP_TO_EDGE
			return true;
		}
		sCache.erase( it );
	}
	QString file = sheet.localPath;
	if ( file.isEmpty() || !QFileInfo::exists( file ) )
		file = ( !sheet.resolved.isEmpty() && QFileInfo( sheet.resolved ).isAbsolute() ) ? sheet.resolved : QString();
	if ( file.isEmpty() ) {
		NativeSheetEntry e;
		e.failed = true;
		sCache.insert( cacheKey, e );
		return false;
	}
	NativeSheetEntry e;
	gli::texture t;
	static const int holdN = 4;
	for ( int h = 0; h < holdN; h++ )
		if ( !sheetHeld[h].tex.empty() && sheetHeld[h].file == file )
			t = sheetHeld[h].tex;
	if ( t.empty() ) {
		QFile f( file );
		if ( f.open( QIODevice::ReadOnly ) ) {
			const QByteArray bytes = f.readAll();
			t = gli::load_dds( bytes.constData(), std::size_t( bytes.size() ) );
			if ( !t.empty() ) {
				SheetHeld & h = sheetHeld[sheetHeldNext++ % holdN];
				h.file = file;
				h.tex = t;
			}
		}
	}
	if ( t.empty() || std::size_t( effLayer ) >= t.layers() || t.faces() != 1 ) {
		e.failed = true;
		sCache.insert( cacheKey, e );
		return false;
	}
	gli::gl glp( gli::gl::PROFILE_GL33 );
	const gli::gl::format fmt = glp.translate( t.format(), t.swizzles() );
	const auto ext0 = t.extent( 0 );
	const int levels = int( t.levels() );
	const std::uintptr_t tk = sNextKey++;
	std::string why;
	if ( !WwVkPresent::farTwinNative( tk, 0, int( ext0.x ), int( ext0.y ), 1, unsigned( fmt.Internal ), why, levels ) ) {
		e.failed = true;
		sCache.insert( cacheKey, e );
		return false;
	}
	std::vector<const void *> mipPtrs( std::size_t( levels ), nullptr );
	std::vector<std::size_t> mipSizes( std::size_t( levels ), 0 );
	for ( int lv = 0; lv < levels; lv++ ) {
		mipPtrs[lv] = t.data( std::size_t( effLayer ), 0, std::size_t( lv ) );
		mipSizes[lv] = t.size( std::size_t( lv ) );
	}
	if ( !WwVkPresent::farTwinUploadMipsNative( tk, 0, mipPtrs.data(), mipSizes.data(), levels, why ) ) {
		e.failed = true;
		sCache.insert( cacheKey, e );
		return false;
	}
	e.twinKey = tk;
	e.w = int( ext0.x );
	e.h = int( ext0.y );
	e.levels = levels;
	e.glFmt = unsigned( fmt.Internal );
	sCache.insert( cacheKey, e );
	out.twinKey = e.twinKey;
	out.w = e.w;
	out.h = e.h;
	out.levels = e.levels;
	out.glFmt = e.glFmt;
	out.minF = 0x2703; // GL_LINEAR_MIPMAP_LINEAR
	out.magF = 0x2601; // GL_LINEAR
	out.wrap[0] = out.wrap[1] = out.wrap[2] = 0x812F; // GL_CLAMP_TO_EDGE
	return true;
}

} // namespace

std::uintptr_t ImpostorDraw::nativeAlbedoTwinKey( const ImpostorCardSet & set )
{
	if ( !set.ok )
		return 0;
	WwVkPresent::FarCardTex tex;
	if ( !nativeSheetTwin( set.colour, set.layer, tex ) )
		return 0;
	return tex.twinKey;
}

namespace {

struct FarCardsOff
{
	int vsCardBase = -1, vsFrameTableBase = -1, vsCardOrtho = -1, vsCardEyeModel = -1, vsModelViewMatrix = -1, vsUseDepthOffset = -1;
	int psModelViewMatrix = -1, psUseHeightBlend = -1, psDepthSearchSteps = -1, psAlphaThreshold = -1, psSwayAmplitude = -1;
	int psCutRule = -1, psHasMaskSheet = -1, psHasEmissiveSheet = -1, psUseDepthOffset = -1, psDebugChannel = -1;
	int psEmissiveScale = -1, psCellOn = -1, psCellSunScale = -1, psUseBakedAo = -1, psCellIsOn = -1;
	int psCellIsLinear = -1, psCellIsVanCurve = -1, psCardLodTint = -1, psFamilyPbr = -1, psCardMipCap = -1;
	int psCardCovFloor = -1, psCardCovBase = -1, psCellRow = -1, psFogView = -1, psFogDistScale = -1, psCellHasDir = -1;
	int psCellDirTo = -1, psCellDirColor = -1, psCellHasDalc = -1, psCellExtDalc = -1, psCellDalc = -1;
	int psCellIsExposure = -1, psCellIsE = -1, psCellIsAdapted = -1, psCellIsCine = -1, psCellIsTint = -1;
	int psCellIsWbD = -1, psFogOn = -1, psFogUnit = -1, psFogK = -1, psFogSun = -1, psFogSunColour = -1;
	int psFogNight = -1, psFogNightHue = -1;
	int psUssCloudOn = -1, psUssCloudFromView = -1, psUssCloudFar = -1;
	int psAtAp = -1, psAtApProj = -1, psAtApCamR = -1, psAtApDouble = -1, psAtApSkyRule = -1;
	int psVolOn = -1, psVolFarClamp = -1, psVolSlices = -1, psVolFar = -1, psVolPack = -1, psVolPackDims = -1;
	int psVolRect = -1, psVolAirMed = -1, psVolAirLayer = -1, psVolAirGround = -1;
	int psVolAirTerrU = -1, psVolAirTerrV = -1, psVolAirTerrFU = -1, psVolAirTerrFV = -1;
	int psVolAirTerrRef = -1, psVolAirFlags = -1, psVolFogBlend = -1;
	int psCellLightCount = -1, psCellLightPhys = -1, psCellLightPhysB = -1, psCellRed = -1;

	static int findOff( const WwVkPresent::FxField * tab, int n, const char * name )
	{
		for ( int i = 0; i < n; i++ )
			if ( std::strcmp( tab[i].name, name ) == 0 )
				return tab[i].offset;
		return -1;
	}
	static void putAt( std::uint8_t * dst, int off, const void * src, std::size_t bytes )
	{
		if ( off >= 0 )
			std::memcpy( dst + off, src, bytes );
	}
	static const FarCardsOff & get()
	{
		static const FarCardsOff o = []() {
			FarCardsOff f;
			const int nVs = int( sizeof( WwVkPresent::kT_farcardsVs ) / sizeof( WwVkPresent::kT_farcardsVs[0] ) );
			const int nPs = int( sizeof( WwVkPresent::kT_farcards ) / sizeof( WwVkPresent::kT_farcards[0] ) );
			f.vsCardBase = findOff( WwVkPresent::kT_farcardsVs, nVs, "cardBase" );
			f.vsFrameTableBase = findOff( WwVkPresent::kT_farcardsVs, nVs, "frameTableBase" );
			f.vsCardOrtho = findOff( WwVkPresent::kT_farcardsVs, nVs, "cardOrtho" );
			f.vsCardEyeModel = findOff( WwVkPresent::kT_farcardsVs, nVs, "cardEyeModel" );
			f.vsModelViewMatrix = findOff( WwVkPresent::kT_farcardsVs, nVs, "modelViewMatrix" );
			f.vsUseDepthOffset = findOff( WwVkPresent::kT_farcardsVs, nVs, "useDepthOffset" );
			f.psModelViewMatrix = findOff( WwVkPresent::kT_farcards, nPs, "modelViewMatrix" );
			f.psUseHeightBlend = findOff( WwVkPresent::kT_farcards, nPs, "useHeightBlend" );
			f.psDepthSearchSteps = findOff( WwVkPresent::kT_farcards, nPs, "depthSearchSteps" );
			f.psAlphaThreshold = findOff( WwVkPresent::kT_farcards, nPs, "alphaThreshold" );
			f.psSwayAmplitude = findOff( WwVkPresent::kT_farcards, nPs, "swayAmplitude" );
			f.psCutRule = findOff( WwVkPresent::kT_farcards, nPs, "cutRule" );
			f.psHasMaskSheet = findOff( WwVkPresent::kT_farcards, nPs, "hasMaskSheet" );
			f.psHasEmissiveSheet = findOff( WwVkPresent::kT_farcards, nPs, "hasEmissiveSheet" );
			f.psUseDepthOffset = findOff( WwVkPresent::kT_farcards, nPs, "useDepthOffset" );
			f.psDebugChannel = findOff( WwVkPresent::kT_farcards, nPs, "debugChannel" );
			f.psEmissiveScale = findOff( WwVkPresent::kT_farcards, nPs, "emissiveScale" );
			f.psCellOn = findOff( WwVkPresent::kT_farcards, nPs, "cellOn" );
			f.psCellSunScale = findOff( WwVkPresent::kT_farcards, nPs, "cellSunScale" );
			f.psUseBakedAo = findOff( WwVkPresent::kT_farcards, nPs, "useBakedAo" );
			f.psCellIsOn = findOff( WwVkPresent::kT_farcards, nPs, "cellIsOn" );
			f.psCellIsLinear = findOff( WwVkPresent::kT_farcards, nPs, "cellIsLinear" );
			f.psCellIsVanCurve = findOff( WwVkPresent::kT_farcards, nPs, "cellIsVanCurve" );
			f.psCardLodTint = findOff( WwVkPresent::kT_farcards, nPs, "cardLodTint" );
			f.psFamilyPbr = findOff( WwVkPresent::kT_farcards, nPs, "familyPbr" );
			f.psCardMipCap = findOff( WwVkPresent::kT_farcards, nPs, "cardMipCap" );
			f.psCardCovFloor = findOff( WwVkPresent::kT_farcards, nPs, "cardCovFloor" );
			f.psCardCovBase = findOff( WwVkPresent::kT_farcards, nPs, "cardCovBase" );
			f.psCellRow = findOff( WwVkPresent::kT_farcards, nPs, "cellRow" );
			f.psFogView = findOff( WwVkPresent::kT_farcards, nPs, "fogView" );
			f.psFogDistScale = findOff( WwVkPresent::kT_farcards, nPs, "fogDistScale" );
			f.psCellHasDir = findOff( WwVkPresent::kT_farcards, nPs, "cellHasDir" );
			f.psCellDirTo = findOff( WwVkPresent::kT_farcards, nPs, "cellDirTo" );
			f.psCellDirColor = findOff( WwVkPresent::kT_farcards, nPs, "cellDirColor" );
			f.psCellHasDalc = findOff( WwVkPresent::kT_farcards, nPs, "cellHasDalc" );
			f.psCellExtDalc = findOff( WwVkPresent::kT_farcards, nPs, "cellExtDalc" );
			f.psCellDalc = findOff( WwVkPresent::kT_farcards, nPs, "cellDalc" );
			f.psCellIsExposure = findOff( WwVkPresent::kT_farcards, nPs, "cellIsExposure" );
			f.psCellIsE = findOff( WwVkPresent::kT_farcards, nPs, "cellIsE" );
			f.psCellIsAdapted = findOff( WwVkPresent::kT_farcards, nPs, "cellIsAdapted" );
			f.psCellIsCine = findOff( WwVkPresent::kT_farcards, nPs, "cellIsCine" );
			f.psCellIsTint = findOff( WwVkPresent::kT_farcards, nPs, "cellIsTint" );
			f.psCellIsWbD = findOff( WwVkPresent::kT_farcards, nPs, "cellIsWbD" );
			f.psFogOn = findOff( WwVkPresent::kT_farcards, nPs, "fogOn" );
			f.psFogUnit = findOff( WwVkPresent::kT_farcards, nPs, "fogUnit" );
			f.psFogK = findOff( WwVkPresent::kT_farcards, nPs, "fogK" );
			f.psFogSun = findOff( WwVkPresent::kT_farcards, nPs, "fogSun" );
			f.psFogSunColour = findOff( WwVkPresent::kT_farcards, nPs, "fogSunColour" );
			f.psFogNight = findOff( WwVkPresent::kT_farcards, nPs, "fogNight" );
			f.psFogNightHue = findOff( WwVkPresent::kT_farcards, nPs, "fogNightHue" );
			f.psUssCloudOn = findOff( WwVkPresent::kT_farcards, nPs, "ussCloudOn" );
			f.psUssCloudFromView = findOff( WwVkPresent::kT_farcards, nPs, "ussCloudFromView" );
			f.psUssCloudFar = findOff( WwVkPresent::kT_farcards, nPs, "ussCloudFar" );
			f.psAtAp = findOff( WwVkPresent::kT_farcards, nPs, "atAp" );
			f.psAtApProj = findOff( WwVkPresent::kT_farcards, nPs, "atApProj" );
			f.psAtApCamR = findOff( WwVkPresent::kT_farcards, nPs, "atApCamR" );
			f.psAtApDouble = findOff( WwVkPresent::kT_farcards, nPs, "atApDouble" );
			f.psAtApSkyRule = findOff( WwVkPresent::kT_farcards, nPs, "atApSkyRule" );
			f.psVolOn = findOff( WwVkPresent::kT_farcards, nPs, "volOn" );
			f.psVolFarClamp = findOff( WwVkPresent::kT_farcards, nPs, "volFarClamp" );
			f.psVolSlices = findOff( WwVkPresent::kT_farcards, nPs, "volSlices" );
			f.psVolFar = findOff( WwVkPresent::kT_farcards, nPs, "volFar" );
			f.psVolPack = findOff( WwVkPresent::kT_farcards, nPs, "volPack" );
			f.psVolPackDims = findOff( WwVkPresent::kT_farcards, nPs, "volPackDims" );
			f.psVolRect = findOff( WwVkPresent::kT_farcards, nPs, "volRect" );
			f.psVolAirMed = findOff( WwVkPresent::kT_farcards, nPs, "volAirMed" );
			f.psVolAirLayer = findOff( WwVkPresent::kT_farcards, nPs, "volAirLayer" );
			f.psVolAirGround = findOff( WwVkPresent::kT_farcards, nPs, "volAirGround" );
			f.psVolAirTerrU = findOff( WwVkPresent::kT_farcards, nPs, "volAirTerrU" );
			f.psVolAirTerrV = findOff( WwVkPresent::kT_farcards, nPs, "volAirTerrV" );
			f.psVolAirTerrFU = findOff( WwVkPresent::kT_farcards, nPs, "volAirTerrFU" );
			f.psVolAirTerrFV = findOff( WwVkPresent::kT_farcards, nPs, "volAirTerrFV" );
			f.psVolAirTerrRef = findOff( WwVkPresent::kT_farcards, nPs, "volAirTerrRef" );
			f.psVolAirFlags = findOff( WwVkPresent::kT_farcards, nPs, "volAirFlags" );
			f.psVolFogBlend = findOff( WwVkPresent::kT_farcards, nPs, "volFogBlend" );
			f.psCellLightCount = findOff( WwVkPresent::kT_farcards, nPs, "cellLightCount" );
			f.psCellLightPhys = findOff( WwVkPresent::kT_farcards, nPs, "cellLightPhys" );
			f.psCellLightPhysB = findOff( WwVkPresent::kT_farcards, nPs, "cellLightPhysB" );
			f.psCellRed = findOff( WwVkPresent::kT_farcards, nPs, "cellRed" );
			return f;
		}();
		return o;
	}
};

struct NativeCardScratch
{
	QHash<const ImpostorCardSet *, int> groupOf;
	QVector<const ImpostorCardSet *> sets;
	QVector<int> count, groupOfCard, first, fill, dstSlot;
	std::vector<ImpostorDraw::InstCard> prevCards;
	bool dataValid = false;
	std::uint64_t dataCacheGen = 0;
	quint64 dataTabKey = 0;
	int dataForceConv = -1;
	bool dataDepthOffset = false;
	float dataSlider = -1.0f;
	float dataEye[3] = { 0.0f, 0.0f, 0.0f };
};

static bool drawCardsInstancedNative( Scene * scene, const QVector<ImpostorDraw::InstCard> & cards,
	const ImpostorDraw::Options & opt, quint64 tableKey, ImpostorDraw::InstStats * stats )
{
	ImpostorDraw::InstStats st;
	if ( !scene || cards.isEmpty() ) {
		if ( stats )
			*stats = st;
		return false;
	}
	int vw = 0, vh = 0;
	WwVkPresent::viewSize( vw, vh );
	if ( vw < 1 || vh < 1 ) {
		if ( stats )
			*stats = st;
		return false;
	}
	static InstGl gNat;
	static NativeCardScratch scNat;
	static std::uint64_t sTabCacheGen = 0;
	const std::uint64_t tabGen = WwVkPresent::directCacheGen();
	if ( sTabCacheGen != tabGen ) {
		sTabCacheGen = tabGen;
		gNat.tabDirty = true;
		scNat.dataValid = false;
	}
	const quint64 key = tableKey * 4 + ( opt.forceConvention ? 1 + quint64( opt.convention ) : 0 );
	if ( gNat.tabKey != key ) {
		gNat.tabKey = key;
		gNat.tabBase.clear();
		gNat.tab.clear();
		gNat.tabDirty = true;
		scNat.dataValid = false;
	}
	const ImpostorDraw::Resolved rs = ImpostorDraw::resolve( opt );
	const Vector3 eye = eyeWorld( scene );
	const int forceConv = opt.forceConvention ? int( opt.convention ) : -1;
	bool geomSame = scNat.dataValid && scNat.dataCacheGen == tabGen && scNat.dataTabKey == key
		&& scNat.dataForceConv == forceConv && scNat.dataDepthOffset == opt.depthOffset
		&& scNat.dataSlider == opt.slider
		&& scNat.dataEye[0] == eye[0] && scNat.dataEye[1] == eye[1] && scNat.dataEye[2] == eye[2]
		&& scNat.prevCards.size() == std::size_t( cards.size() );
	bool swaySame = geomSame;
	if ( geomSame ) {
		const ImpostorDraw::InstCard * a = scNat.prevCards.data();
		const ImpostorDraw::InstCard * b = cards.constData();
		const std::size_t n = scNat.prevCards.size();
		for ( std::size_t i = 0; i < n; i++ ) {
			if ( a[i].set != b[i].set || a[i].offset[0] != b[i].offset[0] || a[i].offset[1] != b[i].offset[1]
				|| a[i].offset[2] != b[i].offset[2] || a[i].scale != b[i].scale ) {
				geomSame = false;
				swaySame = false;
				break;
			}
			if ( a[i].swayPhase != b[i].swayPhase )
				swaySame = false;
		}
	}
	static char kDataKeyTag = 0, kTabKeyTag = 0;
	const std::uintptr_t dataKey = reinterpret_cast<std::uintptr_t>( &kDataKeyTag );
	const std::uintptr_t tabKey = reinterpret_cast<std::uintptr_t>( &kTabKeyTag );
	std::string why;
	if ( geomSame && !swaySame && opt.swayAmplitude != 0.0f && scNat.dstSlot.size() == cards.size() ) {
		// Wave 303: Only swayPhase changed — patch slot d[6] in-place without re-running 18k pickCard()s
		const ImpostorDraw::InstCard * b = cards.constData();
		for ( int i = 0; i < cards.size(); i++ ) {
			gNat.data[size_t( scNat.dstSlot[i] ) * kInstTexels * 4 + 6] = b[i].swayPhase;
			scNat.prevCards[size_t( i )].swayPhase = b[i].swayPhase;
		}
		st.bytes = qint64( gNat.data.size() * sizeof( float ) );
		if ( !WwVkPresent::farTexelBufferSetNative( dataKey, gNat.data.data(), size_t( st.bytes ), 0x8814u, why ) )
			return false;
	} else if ( !geomSame ) {
		scNat.groupOf.clear();
		scNat.sets.clear();
		scNat.count.clear();
		scNat.groupOfCard.resize( cards.size() );
		scNat.dstSlot.resize( cards.size() );
		for ( int i = 0; i < cards.size(); i++ ) {
			const ImpostorCardSet * cset = cards.at( i ).set;
			auto it = scNat.groupOf.constFind( cset );
			if ( it == scNat.groupOf.constEnd() ) {
				it = scNat.groupOf.insert( cset, scNat.sets.size() );
				scNat.sets.append( cset );
				scNat.count.append( 0 );
			}
			scNat.count[*it]++;
			scNat.groupOfCard[i] = *it;
		}
		scNat.first.resize( scNat.sets.size() );
		scNat.fill.resize( scNat.sets.size() );
		for ( int s = 0, run = 0; s < scNat.sets.size(); s++ ) {
			scNat.first[s] = scNat.fill[s] = run;
			run += scNat.count.at( s );
			// Wave 151B: hoist frameTableBase outside the 18,614-card inner loop (once per card set!)
			frameTableBase( *scNat.sets.at( s ), opt, gNat );
		}
		gNat.data.resize( size_t( cards.size() ) * kInstTexels * 4 );
		for ( int i = 0; i < cards.size(); i++ ) {
			const ImpostorDraw::InstCard & c = cards.at( i );
			const ImpostorCardSet & set = *c.set;
			ImpostorDraw::Options o = opt;
			o.worldScale = c.scale;
			o.swayPhase = c.swayPhase;
			CardPick pk;
			pickCard( scene, set, Vector3( c.offset[0], c.offset[1], c.offset[2] ), o, rs, &eye, pk );
			const float sc = pk.sc;
			const int slotIdx = scNat.fill[scNat.groupOfCard.at( i )]++;
			scNat.dstSlot[i] = slotIdx;
			float * d = gNat.data.data() + size_t( slotIdx ) * kInstTexels * 4;
			d[0] = pk.centre[0]; d[1] = pk.centre[1]; d[2] = pk.centre[2]; d[3] = set.depthSpan * sc;
			d[4] = set.halfW * sc; d[5] = set.halfH * sc; d[6] = o.swayPhase; d[7] = sc;
			d[8] = pk.rightV[0]; d[9] = pk.rightV[1]; d[10] = pk.rightV[2]; d[11] = float( pk.frameCount );
			d[12] = pk.upV[0]; d[13] = pk.upV[1]; d[14] = pk.upV[2]; d[15] = float( pk.idx[0] );
			d[16] = pk.fwdV[0]; d[17] = pk.fwdV[1]; d[18] = pk.fwdV[2]; d[19] = float( pk.idx[1] );
			d[20] = pk.w[0]; d[21] = pk.w[1]; d[22] = pk.w[2]; d[23] = float( pk.idx[2] );
		}
		st.bytes = qint64( gNat.data.size() * sizeof( float ) );
		if ( !WwVkPresent::farTexelBufferSetNative( dataKey, gNat.data.data(), size_t( st.bytes ), 0x8814u, why ) )
			return false;
		scNat.prevCards.assign( cards.constData(), cards.constData() + cards.size() );
		scNat.dataCacheGen = tabGen;
		scNat.dataTabKey = key;
		scNat.dataForceConv = forceConv;
		scNat.dataDepthOffset = opt.depthOffset;
		scNat.dataSlider = opt.slider;
		scNat.dataEye[0] = eye[0]; scNat.dataEye[1] = eye[1]; scNat.dataEye[2] = eye[2];
		scNat.dataValid = true;
	}
	if ( gNat.tabDirty && !gNat.tab.empty() ) {
		if ( !WwVkPresent::farTexelBufferSetNative( tabKey, gNat.tab.data(), gNat.tab.size() * sizeof( float ), 0x8814u, why ) )
			return false;
		gNat.tabDirty = false;
	}
	const QVector<const ImpostorCardSet *> & sets = scNat.sets;
	const QVector<int> & count = scNat.count;
	const QVector<int> & first = scNat.first;
	static WwVkPresent::FarCardsRun t;
	t = WwVkPresent::FarCardsRun();
	t.w = vw;
	t.h = vh;
	t.vp[0] = 0; t.vp[1] = 0; t.vp[2] = vw; t.vp[3] = vh;
	t.color = 0u;
	t.v = 0;
	t.cardData.bufKey = dataKey;
	t.cardData.type = 5;
	t.cardData.glFmt = 0x8814u;
	t.cardFrames.bufKey = tabKey;
	t.cardFrames.type = 5;
	t.cardFrames.glFmt = 0x8814u;
	if ( wwCellHdrActive() ) {
		t.stencil.on = true;
		t.stencil.func = 0x0207;  // GL_ALWAYS
		t.stencil.ref = 1;
		t.stencil.mask = 0xFF;
		t.stencil.write = 0x03;
		t.stencil.sfail = 0x1E00; // GL_KEEP
		t.stencil.zfail = 0x1E00; // GL_KEEP
		t.stencil.zpass = 0x1E01; // GL_REPLACE
	}
	NifSkopeOpenGLContext::GlobalUniforms gu {};
	const Matrix & vm = scene->view.rotation;
	for ( int c = 0; c < 3; c++ )
		gu.viewMatrix[c] = FloatVector4( vm( 0, c ), vm( 1, c ), vm( 2, c ), 0.0f );
	if ( const FloatVector4 * pm = scene->activeProjection() )
		std::memcpy( &gu.projectionMatrix[0][0], pm, sizeof( FloatVector4 ) * 4 );
	gu.lightSourcePosition[0] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
	gu.lightSourceDiffuse[0] = FloatVector4( 1.0f, 1.0f, 1.0f, 1.0f );
	gu.lightSourceAmbient = FloatVector4( 0.5f, 0.5f, 0.5f, 1.0f );
	gu.toneMapScale = 1.0f;
	gu.brightnessScale = 1.0f;
	gu.glowScale = 1.0f;
	gu.glowScaleSRGB = 1.0f;
	gu.viewportDimensions[2] = vw;
	gu.viewportDimensions[3] = vh;
	std::memcpy( t.global, &gu, std::min<std::size_t>( sizeof( gu ), size_t( WwVkPresent::kFxGlobalBytes ) ) );

	const Matrix4 mvMat = scene->view.toMatrix4();
	const FarCardsOff & off = FarCardsOff::get();
	const std::int32_t iZero = 0, iOne = 1;
	const std::int32_t iUseDepth = opt.depthOffset ? 1 : 0;
	const std::int32_t iHeightBlend = rs.parallax ? 1 : 0;
	const std::int32_t iCut = envCutRule() >= 0 ? envCutRule() : rs.cutRule;
	const std::int32_t iSearch = rs.searchSteps;
	const std::int32_t iBakedAo = opt.bakedAo ? 1 : 0;
	const std::int32_t iDebug = opt.debugChannel;
	const std::int32_t iCellOn = opt.cellLit ? 1 : 0;
	const std::int32_t iIsLinear = wwCellHdrActive() ? 1 : 0;
	const float alphaThr = ( opt.alphaThreshold >= 0.0f ) ? opt.alphaThreshold : kImpostorVanillaCut;
	const float eyeArr[3] = { eye[0], eye[1], eye[2] };

	WwCellLightsNative ln {};
	const bool haveLn = wwCellLightsNativeUpdate( scene, ln );
	const float sunScale = haveLn ? ln.cellSunScale : 1.0f;
	const std::int32_t iHasDir = haveLn ? ( ln.cellHasDir ? 1 : 0 ) : iOne;
	const std::int32_t iHasDalc = ( haveLn && ln.cellHasDalc ) ? 1 : 0;
	const std::int32_t iExtDalc = ( haveLn && ln.cellExtDalc ) ? 1 : 0;
	const std::int32_t iIsOn = ( haveLn && ln.cellIsOn ) ? 1 : 0;
	const std::int32_t iVanCurve = ( haveLn && ln.cellIsVanCurve ) ? 1 : 0;
	const std::int32_t iFogOn = ( haveLn && ln.fogOn ) ? 1 : 0;
	const Transform & vt = scene->view;
	const float sc = vt.scale != 0.0f ? vt.scale : 1.0f;
	float cellRow[12] = {};
	for ( int k = 0; k < 3; k++ ) {
		float w = 0.0f;
		for ( int j = 0; j < 3; j++ )
			w -= vt.rotation( j, k ) * vt.translation[j];
		cellRow[k * 4 + 0] = vt.rotation( 0, k ) / sc;
		cellRow[k * 4 + 1] = vt.rotation( 1, k ) / sc;
		cellRow[k * 4 + 2] = vt.rotation( 2, k ) / sc;
		cellRow[k * 4 + 3] = w / sc;
	}
	float fogView[4] = {};
	for ( int k = 0; k < 3; k++ ) {
		fogView[k] = vt.rotation( k, 2 ) / sc;
		fogView[3] -= vt.rotation( k, 2 ) * vt.translation[k] / sc;
	}
	if ( !( haveLn && ln.cellInterior ) ) {
		float gzFrame = 0.0f, gxyFrame[2] = { 0.0f, 0.0f }, ghFrame = 0.0f;
		wwLookdevGroundFrame( scene, gzFrame, gxyFrame, ghFrame );
		fogView[3] -= gzFrame;
	}
	const float fogDistScale = 1.0f / sc;

	// Wave 151B: stamp frame-constant VS & PS loose uniform templates ONCE per frame using pre-resolved offsets
	std::uint8_t tmplVs[WwVkPresent::kT_farcardsVsBytes] = {};
	FarCardsOff::putAt( tmplVs, off.vsCardOrtho, &iZero, 4 );
	FarCardsOff::putAt( tmplVs, off.vsCardEyeModel, eyeArr, 12 );
	FarCardsOff::putAt( tmplVs, off.vsModelViewMatrix, mvMat.data(), 64 );
	FarCardsOff::putAt( tmplVs, off.vsUseDepthOffset, &iUseDepth, 4 );

	std::uint8_t tmplPs[WwVkPresent::kFcLooseMax] = {};
	FarCardsOff::putAt( tmplPs, off.psModelViewMatrix, mvMat.data(), 64 );
	FarCardsOff::putAt( tmplPs, off.psUseHeightBlend, &iHeightBlend, 4 );
	FarCardsOff::putAt( tmplPs, off.psDepthSearchSteps, &iSearch, 4 );
	FarCardsOff::putAt( tmplPs, off.psAlphaThreshold, &alphaThr, 4 );
	FarCardsOff::putAt( tmplPs, off.psSwayAmplitude, &opt.swayAmplitude, 4 );
	FarCardsOff::putAt( tmplPs, off.psCutRule, &iCut, 4 );
	FarCardsOff::putAt( tmplPs, off.psUseDepthOffset, &iUseDepth, 4 );
	FarCardsOff::putAt( tmplPs, off.psDebugChannel, &iDebug, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellOn, &iCellOn, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellSunScale, &sunScale, 4 );
	FarCardsOff::putAt( tmplPs, off.psUseBakedAo, &iBakedAo, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellIsOn, &iIsOn, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellIsLinear, &iIsLinear, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellIsVanCurve, &iVanCurve, 4 );
	FarCardsOff::putAt( tmplPs, off.psCardLodTint, opt.lodTint, 12 );
	FarCardsOff::putAt( tmplPs, off.psCellRow, cellRow, 48 );
	FarCardsOff::putAt( tmplPs, off.psFogView, fogView, 16 );
	FarCardsOff::putAt( tmplPs, off.psFogDistScale, &fogDistScale, 4 );
	FarCardsOff::putAt( tmplPs, off.psCellHasDir, &iHasDir, 4 );
	if ( haveLn ) {
		FarCardsOff::putAt( tmplPs, off.psCellDirTo, ln.cellDirTo, 12 );
		FarCardsOff::putAt( tmplPs, off.psCellDirColor, ln.cellDirColor, 12 );
		FarCardsOff::putAt( tmplPs, off.psCellHasDalc, &iHasDalc, 4 );
		FarCardsOff::putAt( tmplPs, off.psCellExtDalc, &iExtDalc, 4 );
		FarCardsOff::putAt( tmplPs, off.psCellDalc, ln.cellDalc, 48 );
		FarCardsOff::putAt( tmplPs, off.psCellIsExposure, &ln.cellIsExposure, 4 );
		FarCardsOff::putAt( tmplPs, off.psCellIsE, &ln.cellIsE, 4 );
		FarCardsOff::putAt( tmplPs, off.psCellIsAdapted, &ln.cellIsAdapted, 4 );
		FarCardsOff::putAt( tmplPs, off.psCellIsCine, ln.cellIsCine, 12 );
		FarCardsOff::putAt( tmplPs, off.psCellIsTint, ln.cellIsTint, 16 );
		FarCardsOff::putAt( tmplPs, off.psCellIsWbD, ln.cellIsWbD, 12 );
		FarCardsOff::putAt( tmplPs, off.psFogOn, &iFogOn, 4 );
		FarCardsOff::putAt( tmplPs, off.psFogUnit, &ln.fogUnit, 4 );
		FarCardsOff::putAt( tmplPs, off.psFogK, ln.fogK, 96 );
		FarCardsOff::putAt( tmplPs, off.psFogSun, ln.fogSun, 16 );
		FarCardsOff::putAt( tmplPs, off.psFogSunColour, ln.fogSunColour, 16 );
		FarCardsOff::putAt( tmplPs, off.psFogNight, ln.fogNight, 16 );
		FarCardsOff::putAt( tmplPs, off.psFogNightHue, &ln.fogNightHue, 4 );
		// Wave 268: Wire live local point lights (cellLights t9 + cellLightCount/Phys/Red) into tree impostors
		if ( ln.lightCount > 0 && ln.lightsBufKey != 0 ) {
			const std::int32_t iLC = ln.lightCount;
			const std::int32_t iCR = ln.cellRed;
			FarCardsOff::putAt( tmplPs, off.psCellLightCount, &iLC, 4 );
			FarCardsOff::putAt( tmplPs, off.psCellLightPhys, ln.cellLightPhys, 16 );
			FarCardsOff::putAt( tmplPs, off.psCellLightPhysB, ln.cellLightPhysB, 16 );
			FarCardsOff::putAt( tmplPs, off.psCellRed, &iCR, 4 );
			t.tex[9] = WwVkPresent::FarCardTex();
			t.tex[9].type = 5; // GL_TEXTURE_BUFFER (cellLights)
			t.tex[9].bufKey = ln.lightsBufKey;
			t.tex[9].glFmt = 0x8814u; // GL_RGBA32F
		}
	}
	// Wave 246: Wire cloud shadows into Pure-Vulkan far tree impostors so trees match terrain & buildings
	{
		float cloudFromView[16] = {}, cloudFar[4] = {};
		const std::uintptr_t cloudKey = wwCloudShadowNativeKey();
		const bool cloudOn = ( cloudKey != 0 )
			&& wwCloudShadowNativeParams( scene, cloudFromView, cloudFar, false, 0.0f );
		const std::int32_t iCloudOn = cloudOn ? 1 : 0;
		FarCardsOff::putAt( tmplPs, off.psUssCloudOn, &iCloudOn, 4 );
		if ( cloudOn ) {
			FarCardsOff::putAt( tmplPs, off.psUssCloudFromView, cloudFromView, 64 );
			FarCardsOff::putAt( tmplPs, off.psUssCloudFar, cloudFar, 16 );
			t.tex[17] = WwVkPresent::FarCardTex();
			t.tex[17].type = 0;
			t.tex[17].sharedKey = cloudKey;
			t.tex[17].wrap[0] = t.tex[17].wrap[1] = 0x812F; // GL_CLAMP_TO_EDGE
		}
	}
	// Wave 256: Wire CSM sun shadows (b2 + t29) into Pure-Vulkan impostors so buildings block sun & SSS
	{
		WwSunShadowNative sn {};
		if ( wwSunShadowNativeState( scene, sn ) && sn.csmOn && sn.csmMapKey && sn.shadowFrameUbo && sn.shadowFrameBytes >= sizeof( t.shadow ) ) {
			std::memcpy( t.shadow, sn.shadowFrameUbo, sizeof( t.shadow ) );
			t.hasShadow = true;
			t.tex[29] = WwVkPresent::FarCardTex();
			t.tex[29].type = 2; // Texture2DArray
			t.tex[29].sharedKey = sn.csmMapKey;
			t.tex[29].minF = t.tex[29].magF = 0x2601; // GL_LINEAR
			t.tex[29].wrap[0] = t.tex[29].wrap[1] = 0x812F; // GL_CLAMP_TO_EDGE
			t.tex[29].cmpMode = 0x884E; // GL_COMPARE_REF_TO_TEXTURE
			t.tex[29].cmpFunc = 0x0203; // GL_LEQUAL
		}
	}
	// Wave 251: Wire Aerial Perspective (t0) & Volumetric Air (t1, t3, t4, t5) into Pure-Vulkan impostors
	// so far trees receive the exact same volumetric fog & sky haze as terrain and buildings (never legacy fogK blowout).
	{
		const WwAtmoNativeKeys ak = wwAtmoNativeKeys();
		const bool apOn = ak.valid && ( ak.apKey != 0 ) && wwAtmoApActive();
		const float atAp[4] = { apOn ? 1.0f : 0.0f, ak.apMaxKm, ak.apKmPerView, float( std::max( ak.apN, 1 ) ) };
		FarCardsOff::putAt( tmplPs, off.psAtAp, atAp, 16 );
		FarCardsOff::putAt( tmplPs, off.psAtApProj, ak.apProj, 16 );
		FarCardsOff::putAt( tmplPs, off.psAtApCamR, &ak.apCamR, 4 );
		FarCardsOff::putAt( tmplPs, off.psAtApDouble, &ak.apDouble, 4 );
		FarCardsOff::putAt( tmplPs, off.psAtApSkyRule, &ak.apSkyRule, 4 );
		if ( apOn ) {
			t.tex[0] = WwVkPresent::FarCardTex();
			t.tex[0].type = 1; // Texture3D
			t.tex[0].sharedKey = ak.apKey;
			t.tex[0].wrap[0] = t.tex[0].wrap[1] = t.tex[0].wrap[2] = 0x812F;
		}
	}
	{
		const WwVolAirNativeKeys vk = wwVolAirNativeKeys( scene );
		WwVolAirShare vs {};
		const bool volOn = vk.on && wwVolAirShareOf( scene, vs ) && vs.on;
		const std::int32_t iVolOn = volOn ? 1 : 0;
		FarCardsOff::putAt( tmplPs, off.psVolOn, &iVolOn, 4 );
		if ( volOn ) {
			const std::uintptr_t vTexKey = vk.integKey ? vk.integKey : vs.integKey;
			const std::int32_t iFarClamp = vs.volFarClamp ? 1 : 0;
			const float volRect[4] = { 0.0f, 0.0f, 1.0f / float( std::max( t.w, 1 ) ), 1.0f / float( std::max( t.h, 1 ) ) };
			FarCardsOff::putAt( tmplPs, off.psVolFarClamp, &iFarClamp, 4 );
			FarCardsOff::putAt( tmplPs, off.psVolSlices, vs.volSlices, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolFar, vs.volFar, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolPack, vs.volPack, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolPackDims, vs.volPackDims, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolRect, volRect, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirMed, vs.volAirMed, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirLayer, vs.volAirLayer, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirGround, vs.volAirGround, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirTerrU, vs.volAirTerrU, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirTerrV, vs.volAirTerrV, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirTerrFU, vs.volAirTerrFU, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirTerrFV, vs.volAirTerrFV, 16 );
			FarCardsOff::putAt( tmplPs, off.psVolAirTerrRef, &vs.volAirTerrRef, 4 );
			FarCardsOff::putAt( tmplPs, off.psVolAirFlags, &vs.volAirFlags, 4 );
			FarCardsOff::putAt( tmplPs, off.psVolFogBlend, &vs.volFogBlend, 4 );
			if ( vk.terrKey ) {
				t.tex[1] = WwVkPresent::FarCardTex();
				t.tex[1].type = 0; // Texture2D
				t.tex[1].sharedKey = vk.terrKey;
				t.tex[1].wrap[0] = t.tex[1].wrap[1] = 0x812F;
			}
			if ( vTexKey ) {
				t.tex[3] = WwVkPresent::FarCardTex();
				t.tex[3].type = 1; // Texture3D
				t.tex[3].sharedKey = vTexKey;
				t.tex[3].wrap[0] = t.tex[3].wrap[1] = t.tex[3].wrap[2] = 0x812F;
			}
			if ( vk.tileKey ) {
				t.tex[4] = WwVkPresent::FarCardTex();
				t.tex[4].type = 0; // Texture2D
				t.tex[4].sharedKey = vk.tileKey;
				t.tex[4].minF = t.tex[4].magF = 0x2600; // GL_NEAREST
				t.tex[4].wrap[0] = t.tex[4].wrap[1] = 0x812F;
			}
			if ( vk.noiseKey ) {
				t.tex[5] = WwVkPresent::FarCardTex();
				t.tex[5].type = 1; // Texture3D
				t.tex[5].sharedKey = vk.noiseKey;
				t.tex[5].wrap[0] = t.tex[5].wrap[1] = t.tex[5].wrap[2] = 0x2901; // GL_REPEAT
			}
		}
	}

	t.sets.reserve( std::size_t( sets.size() ) );
	for ( int s = 0; s < sets.size(); s++ ) {
		const ImpostorCardSet & set = *sets.at( s );
		WwVkPresent::FarCardsSet cs;
		if ( !nativeSheetTwin( set.colour, set.layer, cs.sheet[0] )
			|| !nativeSheetTwin( set.normal, set.nLayer(), cs.sheet[1] ) ) {
			st.refused += count.at( s );
			continue;
		}
		const bool haveMask = nativeSheetTwin( set.mask, set.layer, cs.sheet[2] );
		const bool haveEmiss = nativeSheetTwin( set.emissive, set.layer, cs.sheet[3] );
		nativeSheetTwin( set.subsurface, set.nLayer(), cs.sheet[4] );
		cs.count = count.at( s );
		const std::int32_t cardBase = first.at( s );
		const std::int32_t tabBase = gNat.tabBase.value( &set );
		std::memcpy( cs.vsLoose, tmplVs, sizeof( tmplVs ) );
		FarCardsOff::putAt( cs.vsLoose, off.vsCardBase, &cardBase, 4 );
		FarCardsOff::putAt( cs.vsLoose, off.vsFrameTableBase, &tabBase, 4 );

		// familyPbr carries two bits on this route (Wave 316): 1 = pbr family, 2 = the mask is a card _rvaos sheet,
		// so farcards_view_ps reads gloss/specular, roughness/metallic and roughness/sky each from the right channel
		const std::int32_t iMask = haveMask ? 1 : 0, iEmiss = haveEmiss ? 1 : 0,
			iPbr = ( set.pbr ? 1 : 0 ) | ( set.maskRvaos ? 2 : 0 );
		const float mipCap = float( set.mips );
		const float covFloor = set.covOk() ? float( set.covFloor ) / 255.0f : 0.0f;
		const float covBase = set.covOk() ? float( set.covBase ) / 255.0f : 0.0f;
		std::memcpy( cs.loose, tmplPs, sizeof( tmplPs ) );
		FarCardsOff::putAt( cs.loose, off.psHasMaskSheet, &iMask, 4 );
		FarCardsOff::putAt( cs.loose, off.psHasEmissiveSheet, &iEmiss, 4 );
		FarCardsOff::putAt( cs.loose, off.psEmissiveScale, &set.emissiveScale, 4 );
		FarCardsOff::putAt( cs.loose, off.psFamilyPbr, &iPbr, 4 );
		FarCardsOff::putAt( cs.loose, off.psCardMipCap, &mipCap, 4 );
		FarCardsOff::putAt( cs.loose, off.psCardCovFloor, &covFloor, 4 );
		FarCardsOff::putAt( cs.loose, off.psCardCovBase, &covBase, 4 );
		t.sets.push_back( cs );
		st.draws++;
		st.drawn += count.at( s );
	}
	bool drew = false;
	if ( !t.sets.empty() )
		drew = WwVkPresent::farCardsRun( t, why );
	if ( stats )
		*stats = st;
	return drew;
}
} // namespace

bool ImpostorDraw::drawCardsInstanced( Scene * scene, const QVector< InstCard > & cards, const Options & opt,
										quint64 tableKey, InstStats * stats )
{
	if ( WwVkPresent::viewIsNative() )
		return drawCardsInstancedNative( scene, cards, opt, tableKey, stats );
	InstStats st;
	if ( !scene || !scene->renderer )
		return false;
	Renderer * r = scene->renderer;
	auto * fn = r->fn;
	/* lane PERF4: THE DEPTH REJECT. The card writes gl_FragDepth, so the hardware's early depth test is off and every
	 * fragment, hidden or not, marched its sheets. The scene's farthest depth per pixel (taken here, before the first
	 * card) lets impostor_oct.frag stop a fragment whose nearest possible depth is behind it: under GL_LEQUAL every
	 * sample would refuse that fragment anyway (stencil KEEP on a depth fail), so the picture is the same.
	 * WW_FARCARD_ZCULL=0: every fragment marches, as before. WW_FARCARD_ZCULL_RED=1 (gates only): the bound takes the
	 * card's FAR end, so fragments that would pass are thrown away and the picture must change. */
	WW_SWITCH_STATIC( bool, zcullOn, wwEnv( "WW_FARCARD_ZCULL" ) != "0" );
	WW_SWITCH_STATIC( bool, zcullRed, wwEnv( "WW_FARCARD_ZCULL_RED" ) == "1" );
	const unsigned int zTex = zcullOn ? wwCellHdrDepthMax( scene ) : 0u;
	wwCellHdrDepthMaxWrote();	// lane CELLUNI6: the cards write depth below; the readers after them make it again
	{
		static QString said;
		const QString line = !zcullOn ? QStringLiteral( "far cards: depth reject off (WW_FARCARD_ZCULL=0)" )
			: zTex ? QStringLiteral( "far cards: depth reject on (the scene's farthest depth per pixel)%1" )
				.arg( zcullRed ? QStringLiteral( ", RED far end" ) : QString() )
			: QStringLiteral( "far cards: depth reject idle (no linear frame with a depth texture)" );
		if ( line != said ) {
			said = line;
			qInfo().noquote() << line;
		}
	}
	/* lane PERFFIX4: the early-depth twin. impostor_instez.vert pulls each quad in front of every depth its fragments
	 * write and impostor_cellinstez.frag declares gl_FragDepth depth_greater (the driver clamps the written depth to
	 * the quad's, so the layout holds by construction), so the hardware tests depth BEFORE the sheets are marched.
	 * WW_FARCARD_EARLYZ_RED=1: impostor_cellinst.prog again. A twin that does not link falls back to it. */
	WW_SWITCH_STATIC( bool, earlyZRed, wwEnv( "WW_FARCARD_EARLYZ_RED" ) == "1" );
	/* lane FARCARDPICK1: THE GPU PICK. impostor_instgp.vert / impostor_instezgp.vert pick the frames and build the
	 * billboard from the eye and the card's centre (impostor_pick.glsl, the CPU's arithmetic), so the card buffer
	 * holds only what a placement IS (centre, half size, depth span, sway offset, scale) and is re-sent only where it
	 * changed; a pass uploads its visible slots, 4 bytes a card. WW_FARCARD_RED=cpupick: the CPU pick and the 6-texel
	 * fill every pass, as before. A card without a slot, or a gp twin that does not link, takes the CPU pick too.
	 * Opt-in (WW_FARCARD_GPICK=1) until a live pair proves the same picture in less frame time. */
	WW_SWITCH_STATIC( bool, gpuPickOn, wwSwitchEcho( "far cards GPU pick", wwEnv( "WW_FARCARD_GPICK" ) == "1" && wwEnv( "WW_FARCARD_RED" ) != "cpupick" ) );
	bool gpuPick = gpuPickOn;
	for ( int i = 0; i < cards.size() && gpuPick; i++ )
		gpuPick = cards.at( i ).slot >= 0;
	NifSkopeOpenGLContext::Program * prog = nullptr;
	if ( gpuPick ) {
		prog = r->useProgram( earlyZRed ? "impostor_cellinstgp.prog" : "impostor_cellinstezgp.prog" );
		gpuPick = prog != nullptr;
		static int said = -1;
		const int now = gpuPick ? 1 : 0;
		if ( now != said ) {
			said = now;
			qInfo().noquote() << ( gpuPick ? QStringLiteral( "far cards: frame pick on the GPU (%1), static card buffer" )
					.arg( earlyZRed ? QStringLiteral( "impostor_cellinstgp.prog" ) : QStringLiteral( "impostor_cellinstezgp.prog" ) )
				: QStringLiteral( "far cards: GPU-pick twin did not link; frame pick on the CPU" ) );
		}
	} else {
		static int said = -1;
		const int now = gpuPickOn ? 1 : 0;
		if ( now != said ) {
			said = now;
			qInfo().noquote() << ( gpuPickOn ? QStringLiteral( "far cards: frame pick on the CPU (a card without a slot)" )
				: wwEnv( "WW_FARCARD_RED" ) == "cpupick" ? QStringLiteral( "far cards: frame pick on the CPU (RED WW_FARCARD_RED=cpupick)" )
				: QStringLiteral( "far cards: frame pick on the CPU (default; WW_FARCARD_GPICK=1 picks on the GPU)" ) );
		}
	}
	bool ezProg = false;	// lane VKFAR2: impostor_cellinstez.prog, the program the Vulkan twin is built from
	if ( !prog ) {
		prog = earlyZRed ? nullptr : r->useProgram( "impostor_cellinstez.prog" );
		ezProg = prog != nullptr;
	}
	{
		static int said = -1;
		const int now = earlyZRed ? 2 : prog ? 1 : 0;
		if ( now != said ) {
			said = now;
			qInfo().noquote() << ( now == 1 ? QStringLiteral( "far cards: early depth (impostor_cellinstez.prog)" )
				: now == 2 ? QStringLiteral( "far cards: no early depth (RED WW_FARCARD_EARLYZ_RED=1)" )
				: QStringLiteral( "far cards: early-depth twin did not link; impostor_cellinst.prog" ) );
		}
	}
	if ( !prog )
		prog = r->useProgram( "impostor_cellinst.prog" );
	if ( !prog )
		return false;

	InstGl & g = instGl();
	if ( g.cx != QOpenGLContext::currentContext() ) {
		g = InstGl();	// another context: the old names are not ours
		g.cx = QOpenGLContext::currentContext();
	}
	if ( !g.vao )
		instGlCreate( scene, g );
	// a forced convention reads the frames another way: its own tables
	const quint64 key = tableKey * 4 + ( opt.forceConvention ? 1 + quint64( opt.convention ) : 0 );
	if ( g.tabKey != key ) {
		g.tabKey = key;
		g.tabBase.clear();
		g.tab.clear();
		g.layerIds.clear();
		g.tabDirty = true;
		g.slotData.clear();	// lane FARCARDPICK1: another placement list, other slots
	}

	// ---- the sets, in the order their first card comes; a set's cards keep their placement order ----
	QHash< const ImpostorCardSet *, int > groupOf;
	QVector< const ImpostorCardSet * > sets;
	QVector< int > count;
	QVector< int > groupOfCard( cards.size() );
	for ( int i = 0; i < cards.size(); i++ ) {
		auto it = groupOf.constFind( cards.at( i ).set );
		if ( it == groupOf.constEnd() ) {
			it = groupOf.insert( cards.at( i ).set, sets.size() );
			sets << cards.at( i ).set;
			count << 0;
		}
		count[*it]++;
		groupOfCard[i] = *it;
	}
	QVector< int > first( sets.size() ), fill( sets.size() );
	for ( int s = 0, run = 0; s < sets.size(); s++ ) {
		first[s] = fill[s] = run;
		run += count.at( s );
	}

	const ImpostorDraw::Resolved rs = ImpostorDraw::resolve( opt );
	const Vector3 eye = eyeWorld( scene );
	dumpPicks( scene, cards, opt, rs, eye );

	if ( gpuPick ) {
		// ---- the GPU pick: a placement's floats once, re-sent where they changed; the visible slots every pass ----
		int nSlots = int( g.slotData.size() / kSlotFloats );
		for ( int i = 0; i < cards.size(); i++ )
			nSlots = qMax( nSlots, cards.at( i ).slot + 1 );
		g.slotData.resize( size_t( nSlots ) * kSlotFloats, std::numeric_limits< float >::quiet_NaN() );	// NaN: never equal, so sent
		const size_t listFloats = ( size_t( cards.size() ) + 3 ) / 4 * 4;
		g.slotList.assign( listFloats, 0.0f );
		size_t lo = g.slotData.size(), hi = 0;
		for ( int i = 0; i < cards.size(); i++ ) {
			const InstCard & c = cards.at( i );
			const ImpostorCardSet & set = *c.set;
			frameTableBase( set, opt, g );
			const float sc = ( c.scale > 0.0f ) ? c.scale : 1.0f;
			const Vector3 centre = cardCentre( set, Vector3( c.offset[0], c.offset[1], c.offset[2] ), sc );
			const float v[kSlotFloats] = { centre[0], centre[1], centre[2], set.depthSpan * sc,
				set.halfW * sc, set.halfH * sc, c.swayOff, sc };
			float * d = g.slotData.data() + size_t( c.slot ) * kSlotFloats;
			if ( std::memcmp( d, v, sizeof( v ) ) != 0 ) {
				std::memcpy( d, v, sizeof( v ) );
				lo = qMin( lo, size_t( c.slot ) * kSlotFloats );
				hi = qMax( hi, size_t( c.slot + 1 ) * kSlotFloats );
			}
			g.slotList[size_t( fill[groupOfCard.at( i )]++ )] = float( c.slot );
		}
		const size_t need = g.slotData.size() + listFloats;
		fn->glBindBuffer( GL_TEXTURE_BUFFER, g.slotBuf );
		if ( need > g.slotCap ) {	// grow: a new store, every slot sent
			g.slotCap = need + need / 2 + 64;
			fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( g.slotCap * sizeof( float ) ), nullptr, GL_DYNAMIC_DRAW );
			lo = 0;
			hi = g.slotData.size();
		}
		if ( hi > lo ) {
			fn->glBufferSubData( GL_TEXTURE_BUFFER, GLintptr( lo * sizeof( float ) ), GLsizeiptr( ( hi - lo ) * sizeof( float ) ),
				g.slotData.data() + lo );
			st.bytes += qint64( ( hi - lo ) * sizeof( float ) );
		}
		if ( listFloats ) {
			fn->glBufferSubData( GL_TEXTURE_BUFFER, GLintptr( g.slotData.size() * sizeof( float ) ),
				GLsizeiptr( listFloats * sizeof( float ) ), g.slotList.data() );
			st.bytes += qint64( listFloats * sizeof( float ) );
		}
	} else {
	// ---- every card's values: drawCard's own arithmetic (pickCard), into the buffer (parallel across cores!) ----
	// Hoist frameTableBase once per set (not per card) so the worker loop is 100% read-only on `g`.
	for ( int s = 0; s < sets.size(); s++ )
		frameTableBase( *sets.at( s ), opt, g );
	QVector<int> writeSlot( cards.size() );
	for ( int i = 0; i < cards.size(); i++ )
		writeSlot[i] = fill[groupOfCard.at( i )]++;
	g.data.resize( size_t( cards.size() ) * kInstTexels * 4 );
	lodgenParallelFor( cards.size(), [&]( int i ) {
		const InstCard & c = cards.at( i );
		const ImpostorCardSet & set = *c.set;
		Options o = opt;
		o.worldScale = c.scale;
		o.swayPhase = c.swayPhase;
		CardPick pk;
		pickCard( scene, set, Vector3( c.offset[0], c.offset[1], c.offset[2] ), o, rs, &eye, pk );
		const float sc = pk.sc;
		float * d = g.data.data() + size_t( writeSlot.at( i ) ) * kInstTexels * 4;
		d[0] = pk.centre[0]; d[1] = pk.centre[1]; d[2] = pk.centre[2]; d[3] = set.depthSpan * sc;
		d[4] = set.halfW * sc; d[5] = set.halfH * sc; d[6] = o.swayPhase; d[7] = sc;
		d[8] = pk.rightV[0]; d[9] = pk.rightV[1]; d[10] = pk.rightV[2]; d[11] = float( pk.frameCount );
		d[12] = pk.upV[0]; d[13] = pk.upV[1]; d[14] = pk.upV[2]; d[15] = float( pk.idx[0] );
		d[16] = pk.fwdV[0]; d[17] = pk.fwdV[1]; d[18] = pk.fwdV[2]; d[19] = float( pk.idx[1] );
		d[20] = pk.w[0]; d[21] = pk.w[1]; d[22] = pk.w[2]; d[23] = float( pk.idx[2] );
	} );

	// ---- one upload a pass; the frame table only when a set was added ----
	st.bytes = qint64( g.data.size() * sizeof( float ) );
	fn->glBindBuffer( GL_TEXTURE_BUFFER, g.dataBuf );
	fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( st.bytes ), g.data.data(), GL_STREAM_DRAW );
	}
	st.gpuPick = gpuPick;
	if ( g.tabDirty ) {
		fn->glBindBuffer( GL_TEXTURE_BUFFER, g.tabBuf );
		fn->glBufferData( GL_TEXTURE_BUFFER, GLsizeiptr( g.tab.size() * sizeof( float ) ), g.tab.data(), GL_STATIC_DRAW );
		g.tabDirty = false;
	}
	fn->glBindBuffer( GL_TEXTURE_BUFFER, 0 );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CardData ) );
	fn->glBindTexture( GL_TEXTURE_BUFFER, g.dataTex );
	fn->glTexBuffer( GL_TEXTURE_BUFFER, GL_RGBA32F, gpuPick ? g.slotBuf : g.dataBuf );
	fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CardFrames ) );
	fn->glBindTexture( GL_TEXTURE_BUFFER, g.tabTex );
	fn->glTexBuffer( GL_TEXTURE_BUFFER, GL_RGBA32F, g.tabBuf );

	// ---- the pass: drawCard's pass-wide uniforms and state, once ----
	if ( opt.cellLit ) {
		wwLookdevFogUniforms( scene );
		wwCellLightsUniforms( scene );
		prog->uni1b( "cardLightRed", wwCardLightRed() );
		prog->uni1b( "cardSunRed", wwCardSunRed() );	// lane DEBUGVIEW1 item 2
		wwCloudShadowUniforms( scene, prog, false, 0.0f );
	}
	prog->uni1i( "cardData", WwCellUnit::CardData );
	prog->uni1i( "cardFrames", WwCellUnit::CardFrames );
	if ( zTex ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CardDepth ) );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( zTex ) );
	}
	prog->uni1i( "cardSceneDepth", WwCellUnit::CardDepth );
	prog->uni1b( "cardZcull", zTex != 0 );
	prog->uni1b( "cardZcullRed", zcullRed );
	prog->uni4m( "modelViewMatrix", scene->view.toMatrix4() );
	prog->uni3f( "cardEyeModel", eye[0], eye[1], eye[2] );
	prog->uni1b( "cardOrtho", false );
	prog->uni1f( "alphaThreshold", ( opt.alphaThreshold >= 0.0f ) ? opt.alphaThreshold : kImpostorVanillaCut );
	prog->uni1b( "useHeightBlend", rs.parallax );
	prog->uni1i( "cutRule", envCutRule() >= 0 ? envCutRule() : rs.cutRule );
	prog->uni1i( "depthSearchSteps", rs.searchSteps );
	prog->uni1b( "useDepthOffset", opt.depthOffset );
	prog->uni1b( "useBakedAo", opt.bakedAo );
	prog->uni1i( "debugChannel", opt.debugChannel );
	prog->uni1f( "swayAmplitude", opt.swayAmplitude );
	prog->uni3f( "cardLodTint", opt.lodTint[0], opt.lodTint[1], opt.lodTint[2] );	// lane PERFLOAD1 P8
	if ( gpuPick ) {
		prog->uni1i( "cardIndexBase", int( g.slotData.size() / 4 ) );
		prog->uni1f( "cardSwayBase", opt.swayPhase );
		prog->uni1b( "pickShuffle", opt.shuffleFrames );
		prog->uni1f( "pickSharpen", rs.sharpen );
	}
	glDisable( GL_BLEND );
	glEnable( GL_DEPTH_TEST );
	glDepthFunc( GL_LEQUAL );
	glDepthMask( GL_TRUE );
	glDisable( GL_CULL_FACE );
	glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	fn->glBindVertexArray( g.vao );

	// ---- one instanced draw per set ----
	// set s's sheets bound and its uniforms set (false: skipped, counted as refused)
	auto setUp = [&]( int s ) -> bool {
		const ImpostorCardSet & set = *sets.at( s );
		const int waits0 = sheetWaits;
		const bool haveColour = bindInstSheet( scene, prog, "ColourSheet", set.colour, 0, set.layer, g );
		const bool haveNormal = bindInstSheet( scene, prog, "NormalSheet", set.normal, 1, set.nLayer(), g );
		if ( !haveColour || !haveNormal ) {
			if ( !st.refused )
				st.firstWhy = QFileInfo( set.lodmPath ).fileName() + QStringLiteral( ": " ) + sheetRefusal( scene, set, haveColour );
			st.refused += count.at( s );
			return false;
		}
		const bool haveMask = bindInstSheet( scene, prog, "MaskSheet", set.mask, 2, set.layer, g );
		const bool haveEmiss = bindInstSheet( scene, prog, "EmissiveSheet", set.emissive, 3, set.layer, g );
		if ( sheetWaits != waits0 ) {	// R6-5: a sheet waits a paint, its set waits with it (no card without its mask)
			if ( !st.refused )
				st.firstWhy = QFileInfo( set.lodmPath ).fileName() + QStringLiteral( ": a sheet waits a paint (the upload budget)" );
			st.refused += count.at( s );
			return false;
		}
		prog->uni1b( "hasMaskSheet", haveMask );
		prog->uni1b( "hasEmissiveSheet", haveEmiss );
		prog->uni1b( "familyPbr", set.pbr );
		prog->uni1b( "maskRvaos", set.maskRvaos );
		prog->uni1f( "cardSpecular", set.specular );
		prog->uni1f( "emissiveScale", set.emissiveScale );
		prog->uni1f( "cardMipCap", float( set.mips ) );
		prog->uni1f( "cardCovFloor", set.covOk() ? float( set.covFloor ) / 255.0f : 0.0f );
		prog->uni1f( "cardCovBase",  set.covOk() ? float( set.covBase )  / 255.0f : 0.0f );
		prog->uni1i( "cardBase", first.at( s ) );
		prog->uni1i( "frameTableBase", g.tabBase.value( &set ) );
		cardBandUniforms( prog, opt, set );	// lane LODLIVE1: the set's own band (octahedral cyan + stripes)
		if ( gpuPick ) {	// the set's own pick: grid side or ring, its convention, the frames it draws
			prog->uni1i( "pickN", set.oct );
			prog->uni1i( "pickV", set.views );
			prog->uni1b( "pickRing", set.ring() );
			prog->uni1b( "pickAsBaked", effectiveConvention( set, opt ) == ImpostorOct::Convention::AsBaked );
			prog->uni1i( "pickFrameCount", ImpostorPick::framesDrawn( set.ring(), rs.frameCount ) );
		}
		return true;
	};
	// lane VKFAR2 (row G3): impostor_cellinstez on the present device; refused there, GL's loop below draws every set
	bool onVk = false;
	if ( ezProg && !gpuPick ) {
		const int refused0 = st.refused;
		const QString why0 = st.firstWhy;
		onVk = farCardsOnVulkan( r, prog, sets.size(), setUp, count, st.draws, st.drawn );
		if ( onVk ) {
			for ( int s = 0; s < sets.size(); s++ )
				PassTime::countDraw( count.at( s ) );
		} else {
			st.refused = refused0;	// GL's loop below asks every set again
			st.firstWhy = why0;
		}
	}
	for ( int s = 0; s < sets.size() && !onVk; s++ ) {
		if ( !setUp( s ) )
			continue;
		fn->glDrawElementsInstanced( GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, nullptr, GLsizei( count.at( s ) ) );
		PassTime::countDraw( count.at( s ) );
		st.draws++;
		st.drawn += count.at( s );
	}
	st.sets = sets.size();

	fn->glBindVertexArray( 0 );
	r->stopProgram();
	if ( zTex ) {
		fn->glActiveTexture( GLenum( GL_TEXTURE0 + WwCellUnit::CardDepth ) );
		fn->glBindTexture( GL_TEXTURE_2D, 0 );
	}
	fn->glActiveTexture( GL_TEXTURE0 );
	if ( stats )
		*stats = st;
	return true;
}
