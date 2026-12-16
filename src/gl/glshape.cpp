/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

***** END LICENCE BLOCK *****/

#include "glshape.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "features/near/cellglzone.h"	// lane VKFLIGHT5: the GL draw count of the Vulkan view's guard
#include "cellsplat.h"	// lane TERRBLEND1: wwCellLandIs
#include "features/near/cellbindless.h"	// lane BINDLESS2
#include "gl/wwuploadcap.h"	// lane EMPTY240 R4-1: a mesh left for the next paint

#include "gl/controllers.h"
#include "gl/glscene.h"
#include "model/nifmodel.h"
#include "io/material.h"
#include "gl/renderer.h"
#include "gl/celllights.h"
#include "features/water/cellwater.h"	// lane WATER1
#include "features/lights/cellfxlit.h"	// lane FXRES1: wwCellFxRoomLit
#include "features/air/cellvolair.h"	// lane TREELEAF4: wwVolPartOn
#include "gl/glmesh.h"
#include "gl/gltex.h"	// lane TREELEAF2: TexCache::wwCovArmed
#include "gl/wwleafcov.h"	// lane TREELEAF2
#include "gl/wwfxcov.h"	// lane TREELEAF3
#include "glview.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QSet>

#include <cmath>
#include <cstdio>

Shape::Shape( Scene * s, const QModelIndex & b ) : Node( s, b )
{
	shapeNumber = s->shapes.count();
}

void Shape::clear()
{
	Node::clear();

	clearHash();

	resetSkinning();
	resetVertexData();
	resetSkeletonData();

	bssp = nullptr;
	bslsp = nullptr;
	bsesp = nullptr;
	alphaProperty = nullptr;

	isLOD = false;
	isDoubleSided = false;
}

void Shape::transform()
{
	if ( needUpdateData ) {
		needUpdateData = false;

		auto nif = NifModel::fromValidIndex( iBlock );
		if ( nif ) {
			clearHash();
			needUpdateBounds = true; // Force update bounds
			updateData(nif);
		} else {
			clear();
			return;
		}
	}

	Node::transform();
}

void Shape::updateBoneTransforms()
{
	qsizetype	numBones = boneData.size();
	if ( numBones < 1 ) {
		transformRigid = true;
		return;
	}
	boneTransforms.assign( size_t( numBones ) * 3, FloatVector4( 0.0f ) );
	transformRigid = false;

	Node * root = findParent( skeletonRoot );

	boundSphere = BoundSphere();

	Transform	wtInv = ( !( scene->nifModel && scene->nifModel->getBSVersion() < 100 && partitions.isEmpty() ) ?
							worldTrans().inverted() : Transform( scene->nifModel, iSkinData ) );

	/* A marked workspace skeleton, if there is one.
	 *
	 * Bones are addressed by BLOCK NUMBER in this shape's own file, which is why an
	 * armour piece opened on its own sits at bind pose: its bone links point at its
	 * own flat NiNodes and there is no hierarchy above them to pose. Snapping to
	 * another document's skeleton therefore has to go by NAME, since block numbers
	 * mean nothing across files.
	 *
	 * The whole lookup is skipped when nothing is marked — no name resolution, no
	 * hashing, no behaviour change.
	 */
	const bool snapping = ( scene && !scene->skeletonOverride.isEmpty() && scene->nifModel );

	for ( qsizetype i = 0; i < numBones; i++ ) {
		const BoneData &	bw = boneData.at( i );
		Transform	t = wtInv;
		Node * bone = root ? root->findChild( bw.bone ) : nullptr;
		bool	snapped = false;
		if ( snapping ) {
			const QString	boneName =
				scene->nifModel->get<QString>( scene->nifModel->getBlockIndex( bw.bone ), "Name" );
			if ( !boneName.isEmpty() ) {
				auto it = scene->skeletonOverride.constFind( boneName );
				if ( it != scene->skeletonOverride.constEnd() ) {
					// stands in for bone->localTrans( skeletonRoot ): the marked
					// skeleton's pose for this bone, in its own root's space
					t = t * it.value();
					snapped = true;
				}
			}
		}
		if ( !snapped ) {
			if ( !bone )
				t = t * bw.trans.inverted();
			else
				t = t * bone->localTrans( skeletonRoot );
		}
		boundSphere |= BoundSphere( t * bw.center, t.scale * bw.radius );
		t = t * bw.trans;

		FloatVector4 *	bt = boneTransforms.data() + ( i * 3 );
		bt[0] = FloatVector4::convertVector3( t.rotation.data() ) * t.scale;
		bt[0][3] = t.translation[0];
		bt[1] = FloatVector4::convertVector3( t.rotation.data() + 3 ) * t.scale;
		bt[1][3] = t.translation[1];
		bt[2] = FloatVector4::convertVector3( t.rotation.data() + 6 ) * t.scale;
		bt[2][3] = t.translation[2];
	}

#if 0
	// precise bounding sphere calculation using transformed vertex positions
	QVector< Vector3 >	transVerts = verts;
	Vector3 *	p = transVerts.data();
	qsizetype	numVerts = transVerts.size();
	int	numWeights = ( qsizetype( boneWeights1.size() ) < numVerts ? 4 : 8 );
	for ( qsizetype i = 0; i < numVerts; i++ ) {
		FloatVector4	v = FloatVector4::convertVector3( &( p[i][0] ) );
		v[3] = 1.0f;
		const float *	wp = &( boneWeights0[i][0] );
		FloatVector4	xTmp( 0.0f );
		FloatVector4	yTmp( 0.0f );
		FloatVector4	zTmp( 0.0f );
		float	wSum = 0.0f;
		for ( int j = 0; j < numWeights; j++, wp++ ) {
			if ( j == 4 )
				wp = &( boneWeights1[i][0] );
			float	w = *wp;
			if ( !( w > 0.0f ) )
				break;
			int	b = int( w );
			if ( b < 0 || b >= numBones ) [[unlikely]]
				continue;
			w -= float( b );
			const FloatVector4 *	bt = boneTransforms.data() + ( b * 3 );
			FloatVector4	vTmp = v * w;
			xTmp += vTmp * bt[0];
			yTmp += vTmp * bt[1];
			zTmp += vTmp * bt[2];
			wSum += w;
		}
		if ( wSum > 0.0f ) {
			FloatVector4	wSumInv( 1.0f / wSum );
			p[i][0] = xTmp.dotProduct( wSumInv );
			p[i][1] = yTmp.dotProduct( wSumInv );
			p[i][2] = zTmp.dotProduct( wSumInv );
		}
	}

	boundSphere = BoundSphere( transVerts );
#endif

	needUpdateBounds = false;
}

//! Build the affine matrix produced by bonetransform.glsl for one vertex.
//! Matrix4 is column-major, while boneTransforms stores three row vectors.
static bool vertexSkinMatrix( const std::vector<FloatVector4> & transforms,
	const std::vector<FloatVector4> & weights0, const std::vector<FloatVector4> & weights1,
	int vertexIndex, Matrix4 & out )
{
	if ( vertexIndex < 0 || size_t( vertexIndex ) >= weights0.size() || transforms.empty() )
		return false;

	FloatVector4 rows[3] = { FloatVector4( 0.0f ), FloatVector4( 0.0f ), FloatVector4( 0.0f ) };
	float weightSum = 0.0f;
	for ( int i = 0; i < 8; i++ ) {
		if ( i >= 4 && size_t( vertexIndex ) >= weights1.size() )
			break;
		float packed = ( i < 4 ) ? weights0[size_t( vertexIndex )][i]
			: weights1[size_t( vertexIndex )][i - 4];
		if ( !( packed > 0.0f ) )
			break;
		int bone = int( packed ) & 0xFF;
		float weight = packed - std::floor( packed );
		if ( size_t( bone * 3 + 2 ) >= transforms.size() || !( weight > 0.0f ) )
			continue;
		for ( int r = 0; r < 3; r++ )
			rows[r] += transforms[size_t( bone * 3 + r )] * weight;
		weightSum += weight;
	}
	if ( !( weightSum > 0.0f ) )
		return false;

	float invWeight = 1.0f / weightSum;
	for ( int r = 0; r < 3; r++ )
		for ( int c = 0; c < 4; c++ )
			out( unsigned( c ), unsigned( r ) ) = rows[r][c] * invWeight;
	return true;
}

QString Shape::boneNameAt( int i ) const
{
	if ( i < 0 || i >= boneData.size() || !scene || !scene->nifModel )
		return QString();
	return scene->nifModel->get<QString>(
		scene->nifModel->getBlockIndex( boneData.at( i ).bone ), "Name" );
}

bool Shape::wwAlphaTested() const
{
	return alphaProperty && alphaProperty->hasAlphaTest();
}

float Shape::wwAlphaThreshold() const
{
	return alphaProperty ? float( alphaProperty->alphaThreshold ) : 0.0f;
}

int Shape::wwDrawAlphaGen()
{
	// lane TREELEAF2: WW_TREELEAF_RED moves it too (the side passes' coverage copy and threshold)
	WW_SWITCH_STATIC( QByteArray, v, wwEnv( "WW_ALPHABGSM_RED" ) + QByteArray( "|" ) + wwEnv( "WW_TREELEAF_RED" ) );
	static QByteArray last;
	static int gen = 0;
	if ( v != last ) {
		last = v;
		gen++;
	}
	return gen;
}

Shape::WwDrawAlpha Shape::wwDrawAlpha( const char * pass ) const
{
	/* lane ALPHABGSM1: setupProgramCE1 (renderer.cpp) tests with the material's bAlphaTest and iAlphaTestRef whenever
	 * the shader property names a readable material, whatever the NiAlphaProperty says (the game's ApplyMaterialData
	 * rule, skill fo4-effect-and-material-alpha-parity); a blended ground layer keeps the cell build's property
	 * (ALLON2). The cell build writes a bucket's NiAlphaProperty from the source NIF alone, so a test that only the
	 * BGSM has (the hardware store's GlassWindows01 panes, Bld03CornerBrickACom01Open01.nif: no NiAlphaProperty)
	 * never reached wwAlphaTested(), and the sun cascades, the light cubes, the reflection probes and the TAA
	 * velocity drew such shapes solid. Red WW_ALPHABGSM_RED: nif, or a list of sun,cube,refl,taa. */
	WW_SWITCH_STATIC( QStringList, reds,
		QString::fromLatin1( wwEnv( "WW_ALPHABGSM_RED" ) ).split( QLatin1Char( ',' ), Qt::SkipEmptyParts ) );
	WwDrawAlpha a;
	a.test = wwAlphaTested();
	a.threshold = wwAlphaThreshold();
	bool red = false;
	for ( const QString & r : reds )
		red = red || r.trimmed() == QLatin1String( "nif" ) || r.trimmed() == QLatin1String( pass );
	if ( red || !bssp || bssp->bsVersion >= 170 || ( scene && wwCellLandIs( scene->nifModel, id() ) ) )
		return a;
	const Material * mat = bssp->getMaterial();
	if ( !mat )
		return a;
	a.fromMaterial = true;
	a.test = mat->hasAlphaTest();
	a.threshold = float( mat->alphaTestThreshold() ) / 255.0f;
	return a;
}

int wwLodlTreeDial( const Material * mat )
{
	/* PICTURE-ONLY dial for the tree-card cutoff question (bungo 2026-09-18, "what is going with those trees? They seem
	 * broken"): WW_LODL_TREE_ALPHA=1..255 tests every BGSM whose first texture lives under a trees/ folder at that
	 * threshold instead of the BGSM's own (80/82 on the tree LOD sets). Moved here from renderer.cpp unchanged (TREELEAF2):
	 * the colour pass, its coverage copy and the side passes read it from this one place. */
	WW_SWITCH_STATIC( int, treeDial, wwEnvInt( "WW_LODL_TREE_ALPHA" ) );
	if ( mat && treeDial >= 1 && treeDial <= 255 && !mat->textures().isEmpty()
		&& QString( mat->textures().at( 0 ) ).replace( QChar( '\\' ), QChar( '/' ) )
			.contains( QLatin1String( "/trees/" ), Qt::CaseInsensitive ) )
		return treeDial;
	return 0;
}

// lane TREELEAF2: the shape's alpha test as the colour pass reads it (src/gl/wwleafcov.h In)
static WwLeafCov::In wwLeafIn( const Shape * sh, BSShaderLightingProperty * bssp,const BSLightingShaderProperty * lsp,
	const AlphaProperty * ap, const Scene * scene, bool translucent )
{
	WwLeafCov::In in;
	in.lighting = lsp != nullptr;
	in.blendingOn = scene && scene->hasOption( Scene::DoBlending );
	in.land = scene && wwCellLandIs( scene->nifModel, sh->id() );
	const Material * mat = bssp ? bssp->getMaterial() : nullptr;
	if ( mat ) {
		in.hasMat = true;
		in.matTest = mat->hasAlphaTest();
		in.matBlend = mat->hasAlphaBlend();
		in.matRef = int( mat->alphaTestThreshold() );
		in.treeDial = wwLodlTreeDial( mat );
	}
	in.translucent = translucent;
	// lane FIX1031B: a test multiplied by a vertex / material alpha under 1 binds the plain file (red: modulate)
	WW_SWITCH_STATIC( bool, modRed, WwLeafCov::modulateRed( wwEnv( "WW_TREELEAF_RED" ).trimmed().constData() ) );
	in.modulated = !modRed && in.lighting && sh->wwAlphaModulated();
	if ( ap ) {
		in.nifTest = ap->hasAlphaTest();
		in.nifBlend = ap->hasAlphaBlend();
		in.nifFunc = ap->alphaTestFunc();
		in.nifThreshold = float( ap->alphaThreshold );
	}
	return in;
}

static bool wwLeafPassRed( const char * pass )
{
	WW_SWITCH_STATIC( QByteArray, spec, wwEnv( "WW_TREELEAF_RED" ).trimmed() );
	return WwLeafCov::passRed( spec.constData(), pass );
}

int Shape::wwLeafCovRef( const char * pass ) const
{
	/* lane TREELEAF2 (TREELEAF1's rule, moved here from setupProgramCE1): an alpha-tested, unblended lighting material
	 * binds its base map with coverage-preserving alpha mips at its own threshold; the side passes that alpha-test the
	 * same map (sun cascades, light cubes, TAA inputs, reflection probes) bind the same copy, so a leaf's shadow and
	 * motion mask cut the leaf's own silhouette. WW_TREELEAF_RED=1: the plain file everywhere; =side or sun,cube,taa,refl:
	 * those passes bind the plain file again. */
	if ( wwLeafPassRed( pass ) )
		return 0;
	return WwLeafCov::colourRef( wwLeafIn( this, bssp, bslsp, alphaProperty, scene, translucent ) );
}

bool Shape::wwAlphaModulated() const
{
	/* lane FIX1031B: renderer.cpp setupProgramCE1's vertexColorOverride and alpha uniform, as plain values. The lowest
	 * vertex alpha is taken once per colours array (the shape reassigns it on a data update). */
	if ( colors.constData() != wwVaKey || colors.size() != wwVaCount ) {
		float m = 1.0f;
		for ( const Color4 & c : colors )
			m = std::min( m, c.alpha() );
		wwVaKey = colors.constData();
		wwVaCount = colors.size();
		wwVaMin = m;
	}
	const NifModel * nif = scene ? scene->nifModel : nullptr;
	const bool pre130 = nif && nif->getBSVersion() < 130;
	bool draws = scene && hasVertexColors && !colors.isEmpty() && scene->hasOption( Scene::DoVertexColors );
	if ( pre130 && !( bssp && bssp->hasSF2( ShaderFlags::SLSF2_Vertex_Colors ) ) )
		draws = false;
	const bool noFlag = pre130 && bslsp && !bslsp->hasSF1( ShaderFlags::SLSF1_Vertex_Alpha );
	return WwLeafCov::vertexAlphaModulates( draws, scene && scene->hasOption( Scene::DoVertexAlpha ), isVertexAlphaAnimation,
		noFlag, wwVaMin, bslsp ? bslsp->alpha : 1.0f );
}

void Shape::wwLeafCovArm( const char * pass ) const
{
	if ( scene && scene->textures )
		scene->textures->wwCovArmed = wwLeafCovRef( pass );
}

void Shape::wwLeafCovDisarm() const
{
	if ( scene && scene->textures )
		scene->textures->wwCovArmed = 0;
}

float Shape::wwLeafSideThreshold( const WwDrawAlpha & da, const char * pass ) const
{
	if ( wwLeafPassRed( pass ) || !da.test )
		return da.threshold;
	return WwLeafCov::sideThreshold( wwLeafIn( this, bssp, bslsp, alphaProperty, scene, translucent ), da.fromMaterial,
		da.threshold );
}

Shape::WwFxAlpha Shape::wwFxSideAlpha( const WwDrawAlpha & da, const char * pass ) const
{
	/* lane TREELEAF3 (src/gl/wwfxcov.h): an alpha-tested effect shape's side pass tests the colour pass's composed alpha.
	 * The vertex alpha is read exactly when setupProgramCE1 leaves vertexColorOverride.a at 0 (FO4: colours present and
	 * shown, Vertex Alpha shown, no Tree_Anim; the vertex-colour view reads them always). */
	WwFxCov::In in;
	in.lightingAlpha = bslsp ? bslsp->alpha : 1.0f;
	in.threshold = wwLeafSideThreshold( da, pass );
	// lane TREELEAF4: a blended mover's coverage (taainputs.cpp) reads the same composed alpha
	in.effect = bsesp && bssp && bssp->bsVersion >= 130 && bssp->bsVersion <= 139 && ( da.test || wwBlendedAsDrawn() );
	if ( in.effect ) {
		in.baseColorA = bsesp->getAlpha();
		in.greyscaleAlpha = bsesp->greyscaleAlpha;
		in.strict = da.fromMaterial || ( alphaProperty && alphaProperty->alphaTestFunc() == 4 );
		const bool vcs = hasVertexColors && !colors.isEmpty() && colors.size() >= verts.size();
		if ( scene && scene->hasVisMode( Scene::VisVertexColors ) )
			in.vertexAlpha = vcs;
		else
			in.vertexAlpha = vcs && scene && scene->hasOption( Scene::DoVertexColors )
				&& scene->hasOption( Scene::DoVertexAlpha ) && !isVertexAlphaAnimation;
	}
	const WwFxCov::Side s = WwFxCov::side( in, wwLeafPassRed( "fx" ) );
	WwFxAlpha o;
	o.mode = s.mode;
	o.mult = s.mult;
	o.threshold = s.threshold;
	/* lane TREELEAF4 (FXCOVRESID1): the two factors TREELEAF3 left out, as setupProgramCE1 and fo4_effectshader.frag
	 * apply them: the alpha falloff (useFalloff; falloffParams) wherever the effect draws, and the soft fade
	 * (bsesp->soft with a soft depth) where the draw is cell-lit (fo4_effectcell / fo4_effectdecal: cellOn) and the red
	 * WW_CELL_FX_RED=nosoft is off. A volumetric lit card (VOLPART1: the volumetric-particles row on and a lit effect)
	 * composes a puff instead: flagged, neither factor. Red WW_FXCOVRESID_RED=1: TREELEAF3's rule. */
	WW_SWITCH_STATIC( bool, residRed, [] {
		const QString v = QString::fromLatin1( wwEnv( "WW_FXCOVRESID_RED" ) ).trimmed();
		return !v.isEmpty() && v != QLatin1String( "0" );
	}() );
	if ( ( o.mode & 4 ) && bsesp ) {
		o.volPart = scene && wwVolPartOn() && wwCellFxLitFor( scene->nifModel, id() ) != nullptr;
		if ( !o.volPart && !residRed ) {
			if ( bsesp->useFalloff ) {
				o.mode |= 8;
				o.falloff[0] = bsesp->falloff.startAngle;
				o.falloff[1] = bsesp->falloff.stopAngle;
				o.falloff[2] = bsesp->falloff.startOpacity;
				o.falloff[3] = bsesp->falloff.stopOpacity;
			}
			const bool cellFx = scene && wwCellLightsWanted( scene ) && !( wwCellFxRed() & 1 );
			if ( cellFx && bsesp->soft && bsesp->falloff.softDepth > 0.0f && !( wwCellFxRed() & 2 ) ) {
				o.mode |= 16;
				o.softDepth = std::max( bsesp->falloff.softDepth, 1.0f );
			}
		}
	}
	return o;
}

bool Shape::wwBlendedAsDrawn() const
{
	/* lane TREELEAF4 (TAABLENDMOVER1): setupProgramCE1's blend enable, in its order (renderer.cpp: `if ( mat )`
	 * hasAlphaBlend, else translucent, else AlphaProperty::glProperty's blend bit); the ground's splat pass never moves */
	if ( !scene || !scene->hasOption( Scene::DoBlending ) || !bssp || bssp->bsVersion < 130 || bssp->bsVersion >= 170
		|| wwCellLandIs( scene->nifModel, id() ) )
		return false;
	if ( const Material * mat = bssp->getMaterial() )
		return mat->hasAlphaBlend();
	if ( translucent )
		return true;
	return alphaProperty && alphaProperty->hasAlphaBlend();
}

Vector3 Shape::skinVertex( int vertexIndex, const Vector3 & local ) const
{
	Matrix4 m;
	return vertexSkinMatrix( boneTransforms, boneWeights0, boneWeights1, vertexIndex, m )
		? ( m * local ) : local;
}

bool Shape::unskinVertex( int vertexIndex, const Vector3 & skinnedLocal, Vector3 & local ) const
{
	Matrix4 m;
	if ( !vertexSkinMatrix( boneTransforms, boneWeights0, boneWeights1, vertexIndex, m ) ) {
		local = skinnedLocal;
		return true;
	}
	// Reject a singular weighted 3x3 before asking Matrix4::inverted(). A
	// singular result can occur only with pathological skin transforms, but an
	// edit must never silently turn that into corrupt vertex coordinates.
	const float a00 = m( 0, 0 ), a01 = m( 1, 0 ), a02 = m( 2, 0 );
	const float a10 = m( 0, 1 ), a11 = m( 1, 1 ), a12 = m( 2, 1 );
	const float a20 = m( 0, 2 ), a21 = m( 1, 2 ), a22 = m( 2, 2 );
	const float det = a00 * ( a11 * a22 - a12 * a21 )
		- a01 * ( a10 * a22 - a12 * a20 )
		+ a02 * ( a10 * a21 - a11 * a20 );
	if ( std::fabs( det ) < 1.0e-8f )
		return false;
	local = m.inverted() * skinnedLocal;
	return true;
}

void Shape::convertTriangleStrip( const void * indicesData, size_t numIndices )
{
	qsizetype	numTriangles = 0;
	const quint16 *	indices = nullptr;
	if ( numIndices >= 3 && indicesData ) {
		indices = reinterpret_cast< const quint16 * >( indicesData );
		for ( size_t i = 2; i < numIndices; i++ ) {
			if ( indices[i - 2] != indices[i - 1] && indices[i - 2] != indices[i] && indices[i - 1] != indices[i] )
				numTriangles++;
		}
	}
	qsizetype	j = triangles.size();
	triangles.resize( j + numTriangles );
	tristripOffsets.append( std::pair< qsizetype, qsizetype >( j, numTriangles ) );
	Triangle *	triangleData = triangles.data();
	for ( size_t i = 2; i < numIndices && j < triangles.size(); i++ ) {
		if ( indices[i - 2] != indices[i - 1] && indices[i - 2] != indices[i] && indices[i - 1] != indices[i] ) {
			if ( !( i & 1 ) )
				triangleData[j] = Triangle( indices[i - 2], indices[i - 1], indices[i] );
			else
				triangleData[j] = Triangle( indices[i - 2], indices[i], indices[i - 1] );
			j++;
		}
	}
}

void Shape::removeInvalidIndices()
{
	qsizetype	numVerts = verts.size();
	qsizetype	numTriangles = triangles.size();
	// validate triangles' vertex indices, throw out triangles with the wrong ones
	for ( qsizetype i = 0; i < numTriangles; i++ ) {
		const Triangle &	t = triangles.at( i );
		qsizetype	maxVertex = std::max( t[0], std::max( t[1], t[2] ) );
		if ( maxVertex < numVerts ) [[likely]]
			continue;
		auto	minVertex = std::min( t[0], std::min( t[1], t[2] ) );
		if ( qsizetype( minVertex ) >= numVerts )
			minVertex = 0;
		Triangle &	tmp = triangles[i];
		if ( qsizetype( tmp[0] ) >= numVerts )
			tmp[0] = minVertex;
		if ( qsizetype( tmp[1] ) >= numVerts )
			tmp[1] = minVertex;
		if ( qsizetype( tmp[2] ) >= numVerts )
			tmp[2] = minVertex;
	}
}

void Shape::drawVerts( float pointSize, int vertexSelected ) const
{
	if ( scene->vkEdOvlActive && !scene->selecting ) {
		if ( verts.isEmpty() )
			return;
		scene->loadModelViewMatrix( viewTrans() );
		scene->setGLColor( scene->wireframeColor );
		scene->setGLPointSize( pointSize );
		scene->drawPoints( verts.constData(), size_t( verts.size() ) );
		if ( vertexSelected >= 0 && vertexSelected < verts.size() ) {
			scene->setGLColor( scene->highlightColor );
			scene->setGLPointSize( GLView::Settings::vertexPointSizeSelected );
			scene->drawPoints( verts.constData() + vertexSelected, 1 );
		}
		return;
	}
	auto	prog = scene->useProgram( "selection.prog" );
	if ( !prog )
		return;
	auto	context = scene->renderer;
	setUniforms( prog );

	int	selectionFlags = 0x0002;
	int	selectionParam = vertexSelected;

	glEnable( GL_POLYGON_OFFSET_POINT );
	glPolygonOffset( 0.0f, -100.0f );

	if ( scene->selecting ) {
		selectionFlags = selectionFlags | 0x0001;
		selectionParam = shapeNumber << 16;
		glDisable( GL_BLEND );
	} else {
		pointSize += 0.5f;
		setGLColor( scene->wireframeColor );
		selectionFlags = selectionFlags | ( roundFloat( std::min( std::max( pointSize * 8.0f, 0.0f ), 255.0f ) ) << 8 );
		if ( vertexSelected >= 0 )
			prog->uni4f( "highlightColor", scene->highlightColor );
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}
	glPointSize( pointSize );
	prog->uni1i( "selectionFlags", selectionFlags );
	prog->uni1i( "selectionParam", selectionParam );

	qsizetype	numVerts = verts.size();
	WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, 0, GLsizei( numVerts ) );
	if ( !scene->selecting && vertexSelected >= 0 && vertexSelected < numVerts ) {
		pointSize = GLView::Settings::vertexPointSizeSelected + 0.5f;
		glPointSize( pointSize );
		selectionFlags = ( roundFloat( std::min( std::max( pointSize * 8.0f, 0.0f ), 255.0f ) ) << 8 ) | 0x0002;
		prog->uni1i( "selectionFlags", selectionFlags );
		WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, GLint( vertexSelected ), 1 );
	}

	glDisable( GL_POLYGON_OFFSET_POINT );
	prog->uni1i( "selectionFlags", 0 );
}

void Shape::drawNormals( int btnMask, int vertexSelected, float lineLength ) const
{
	if ( scene->selecting || !( btnMask & 7 ) )
		return;
	auto	prog = scene->useProgram( "normals.prog" );
	if ( !prog )
		return;
	auto	context = scene->renderer;
	setUniforms( prog );

	prog->uni1i( "btnSelection", ( !( btnMask & 4 ) ? ( !( btnMask & 1 ) ? 1 : 0 ) : 2 ) );
	prog->uni1f( "normalLineLength", lineLength );
	prog->uni1f( "lineWidth", GLView::Settings::lineWidthWireframe * 0.78125f );
	setGLColor( scene->wireframeColor );
	if ( vertexSelected >= 0 )
		prog->uni4f( "highlightColor", scene->highlightColor );
	prog->uni1i( "selectionParam", vertexSelected );

	glEnable( GL_BLEND );
	context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );

	qsizetype	numVerts = verts.size();
	WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, 0, GLsizei( numVerts ) );
	if ( vertexSelected >= 0 && vertexSelected < numVerts ) {
		prog->uni1f( "lineWidth", GLView::Settings::lineWidthHighlight * 1.2f );
		glDepthFunc( GL_ALWAYS );
		WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, GLint( vertexSelected ), 1 );
		if ( ( btnMask & 7 ) == 3 ) {
			prog->uni1i( "btnSelection", 1 );
			// yellow -> cyan (2, 1, 0, 3)
			prog->uni4f( "highlightColor", FloatVector4( scene->highlightColor ).shuffleValues( 0xC6 ) );
			WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, GLint( vertexSelected ), 1 );
		}
		glDepthFunc( GL_LEQUAL );
	}
}

void Shape::drawWireframe( FloatVector4 color, float lineWidth ) const
{
	auto	context = scene->renderer;
	qsizetype	n = std::min< qsizetype >( lodTriangleCount, triangles.size() );
	if ( !context || n < 1 )
		return;
	if ( scene->vkEdOvlActive && !scene->selecting ) {
		if ( verts.isEmpty() )
			return;
		scene->loadModelViewMatrix( viewTrans() );
		scene->setGLColor( color );
		scene->drawTriangles( verts.constData(), size_t( verts.size() ), nullptr, false,
			GL_TRIANGLES, size_t( n * 3 ), GL_UNSIGNED_SHORT, triangles.constData() );
		return;
	}
	auto	prog = context->useProgram( "wireframe.prog" );
	if ( !prog )
		return;

	setUniforms( prog );
	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ).maxValues( color ) );
	prog->uni1i( "selectionParam", -1 );
	prog->uni1f( "lineWidth", lineWidth > 0.0f ? lineWidth : GLView::Settings::lineWidthWireframe );

	WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( n * 3 ), GL_UNSIGNED_SHORT, (void *) 0 );
}

void Shape::drawTriangles( qsizetype i, qsizetype n, FloatVector4 color ) const
{
	if ( i < 0 ) {
		n += i;
		i = 0;
	}
	auto	context = scene->renderer;
	if ( !context || n < 1 || i >= triangles.size() )
		return;
	n = std::min< qsizetype >( n, triangles.size() - i );
	if ( scene->vkEdOvlActive && !scene->selecting ) {
		if ( verts.isEmpty() )
			return;
		scene->loadModelViewMatrix( viewTrans() );
		scene->setGLColor( color );
		scene->drawTriangles( verts.constData(), size_t( verts.size() ), nullptr, true,
			GL_TRIANGLES, size_t( n * 3 ), GL_UNSIGNED_SHORT, triangles.constData() + i );
		return;
	}
	auto	prog = context->useProgram( "selection.prog" );
	if ( !prog )
		return;

	setUniforms( prog );
	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ).maxValues( color ) );
	prog->uni1i( "selectionFlags", 0 );
	prog->uni1i( "selectionParam", -1 );

	WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( n * 3 ), GL_UNSIGNED_SHORT, (void *) ( i * 6 ) );
}

void Shape::drawWeights( int vertexSelected ) const
{
	auto	context = scene->renderer;
	if ( !context || scene->selecting )
		return;
	auto	prog = context->useProgram( "selection.prog" );
	if ( !prog )
		return;

	setUniforms( prog );
	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ) );
	prog->uni1i( "selectionFlags", 0x08 );
	prog->uni1i( "selectionParam", -1 );

	WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( triangles.size() * 3 ), GL_UNSIGNED_SHORT, (void *) 0 );

	if ( vertexSelected >= 0 && vertexSelected < verts.size() ) {
		glEnable( GL_POLYGON_OFFSET_POINT );
		glPolygonOffset( 0.0f, -100.0f );

		float	pointSize = GLView::Settings::vertexPointSizeSelected + 0.5f;
		glPointSize( pointSize );
		int	selectionFlags = ( roundFloat( std::min( std::max( pointSize * 8.0f, 0.0f ), 255.0f ) ) << 8 ) | 0x0002;
		prog->uni4f( "highlightColor", scene->highlightColor );
		prog->uni1i( "selectionFlags", selectionFlags );
		prog->uni1i( "selectionParam", vertexSelected );
		WwBl::countGl( 1 ), context->fn->glDrawArrays( GL_POINTS, GLint( vertexSelected ), 1 );

		glDisable( GL_POLYGON_OFFSET_POINT );
	}

	prog->uni1i( "selectionFlags", 0 );
}

void Shape::drawBoundingSphere( const BoundSphere & sph, FloatVector4 color ) const
{
	scene->setGLColor( color );
	scene->setGLLineWidth( GLView::Settings::lineWidthWireframe );
	scene->loadModelViewMatrix( viewTrans() );
	scene->drawSphereSimple( sph.center, sph.radius, int( scene->boundSphereQuality ) * 18, scene->boundSphereQuality );
}

void Shape::drawBoundingBox( const Vector3 & boundsCenter, const Vector3 & boundsDims, FloatVector4 color ) const
{
	scene->setGLColor( color );
	scene->setGLLineWidth( GLView::Settings::lineWidthWireframe );
	scene->loadModelViewMatrix( viewTrans() );
	scene->drawBox( boundsCenter - boundsDims, boundsCenter + boundsDims );
}

void Shape::setController( const NifModel * nif, const QModelIndex & iController )
{
	QString contrName = nif->itemName(iController);
	if ( contrName == "NiGeomMorpherController" ) {
		Controller * ctrl = new MorphController( this, iController );
		registerController(nif, ctrl);
	} else if ( contrName == "NiUVController" ) {
		Controller * ctrl = new UVController( this, iController );
		registerController(nif, ctrl);
	} else {
		Node::setController( nif, iController );
	}
}

void Shape::updateImpl( const NifModel * nif, const QModelIndex & index )
{
	Node::updateImpl( nif, index );

	if ( index == iBlock ) {
		shader = nullptr;	// Reset stored shader so it can reassess conditions

		bslsp = nullptr;
		bsesp = nullptr;
		bssp = properties.get<BSShaderLightingProperty>();
		if ( bssp ) {
			auto shaderType = bssp->typeId();
			if ( shaderType == "BSLightingShaderProperty" )
				bslsp = bssp->cast<BSLightingShaderProperty>();
			else if ( shaderType == "BSEffectShaderProperty" )
				bsesp = bssp->cast<BSEffectShaderProperty>();
		}

		alphaProperty = properties.get<AlphaProperty>();

		needUpdateData = true;
		updateShader();

	} else if ( isSkinned && (index == iSkin || index == iSkinData || index == iSkinPart) ) {
		needUpdateData = true;

	} else if ( (bssp && bssp->isParamBlock(index)) || (alphaProperty && index == alphaProperty->index()) ) {
		updateShader();

	}
}

void Shape::boneSphere( const NifModel * nif, const QModelIndex & index ) const
{
	Node * root = findParent( skeletonRoot );
	Node * bone = root ? root->findChild( bones.value( index.row() ) ) : nullptr;

	auto bSphere = BoundSphere( nif, index );
	if ( bSphere.radius > 0.0 ) {
		scene->setGLColor( 1.0f, 1.0f, 1.0f, 0.33f );
		scene->setGLLineWidth( GLView::Settings::lineWidthWireframe );
		if ( !scene->hasOption( Scene::DoSkinning ) ) {
			scene->loadModelViewMatrix( viewTrans() * Transform( nif, index ).inverted() );
		} else {
			bool	useSkeletonTrans = ( nif->getBSVersion() < 100 && partitions.isEmpty() );
			Matrix4	m = ( !useSkeletonTrans ?
							scene->view.toMatrix4() : viewTrans().toMatrix4() * Transform( nif, iSkinData ) );
			if ( !bone ) {
				m = m * Transform( nif, index ).inverted();
			} else {
				if ( !useSkeletonTrans )
					m = m * localTrans( skeletonRoot );
				m = m * bone->localTrans( skeletonRoot );
			}
			scene->loadModelViewMatrix( m );
		}
		int q = std::max< int >( scene->boundSphereQuality >> 1, 2 );
		scene->drawSphereSimple( bSphere.center, bSphere.radius, q * 18, q );
	}
}

void Shape::resetSkinning()
{
	isSkinned = false;
	iSkin = iSkinData = iSkinPart = QModelIndex();
}

void Shape::resetVertexData()
{
	iData = iTangentData = QModelIndex();

	verts.clear();
	norms.clear();
	colors.clear();
	tangents.clear();
	bitangents.clear();
	coords.clear();
	triangles.clear();
	lodTriangleCount = 0;
	tristripOffsets.clear();
}

void Shape::resetSkeletonData()
{
	skeletonRoot = scene->defaultSkeletonRoot;

	boneTransforms.clear();
	boneWeights0.clear();
	boneWeights1.clear();

	bones.clear();
	boneData.clear();
	partitions.clear();
}

bool Shape::wwDecalDrawsFirst() const
{
	// lane FXD1: the game draws its decals before its sorted blended pass. Red control WW_CELL_FXD_RED=late: never
	WW_SWITCH_STATIC( bool, late, wwEnv( "WW_CELL_FXD_RED" ) == "late" );
	/* AIRPERF1 round 3: the effect shader's decals too (a wall stain model with a .bgem, Decal flag). They stayed in
	 * the blended pass in bucket order, so a stain painted over the mist cards between it and the eye: a dark, clear
	 * panel in the mist. Red WW_CELL_FXDECAL_RED=late: the effect decals stay in the blended pass. */
	WW_SWITCH_STATIC( bool, fxLate, wwEnv( "WW_CELL_FXDECAL_RED" ).trimmed() == "late" );
	if ( !( surfaceDecal || effectDecal ) || !drawInSecondPass || late || !wwCellLightsWanted( scene ) )
		return false;
	if ( effectDecal && !surfaceDecal ) {
		static QSet<QString> told;	// once per material and rule
		const QString key = bsesp->materialFileName() + ( fxLate ? "|late" : "|first" );
		if ( !told.contains( key ) ) {
			told.insert( key );
			fprintf( stderr, "decal order: effect decal %s (shape %d) -> %s (red WW_CELL_FXDECAL_RED=late)\n",
				bsesp->materialFileName().isEmpty() ? "(material in the NIF)" : qPrintable( bsesp->materialFileName() ),
				int( id() ), fxLate ? "in the blended pass, bucket order (red)" : "with the decals, before the water and the blended pass" );
		}
		return !fxLate;
	}
	return true;
}

bool Shape::wwWaterDraws() const
{
	// lane WATER1: a registered water surface, drawn by src/features/water/cellwater.h while the Cell lights row is on
	return wwCellWaterWanted( scene, id() );
}

bool Shape::wwFxSoftCard() const
{
	return bsesp && !bslsp && bsesp->soft && bsesp->falloff.softDepth > 0.0f;
}

bool Shape::wwFxResSoft() const
{
	// lane FXRES1 (src/features/particles/cellfxres.h): the effects the soft fade reads the opaque depth for; the layer keeps no depth
	return bsesp && !bslsp && bsesp->soft && bsesp->falloff.softDepth > 0.0f && drawInSecondPass && !effectDecal
		&& !surfaceDecal && !depthWrite && !wwCellFxRoomLit( scene, id(), true );
}

bool Shape::wwMaterialClearsBlend() const
{
	/* lane EFFECTPARITY1: the game's material apply rewrites a shape's NiAlphaProperty from its
	 * BGSM when the material has alpha blend or alpha test on (blend bit, factors, test bit and
	 * threshold all come from the material). A material that is alpha-tested but not blended
	 * therefore clears the NIF's blend bit: the shape is opaque and draws in the first pass,
	 * before the haze cards. Theater posters (SignsTheater01.BGSM) and the fire barrels
	 * (MetalBarrel01Alpha.BGSM) carry NIF alpha 0x12ED / 0x10ED; in the second pass they painted
	 * over the steam: dark spots with the haze cut out at their outline.
	 * The lighting-shader draw already takes its blend state from the material (renderer.cpp).
	 * Red control WW_MATALPHA_RED=nif: the NIF blend bit wins again. */
	WW_SWITCH_STATIC( bool, red, wwEnv( "WW_MATALPHA_RED" ) == "nif" );
	if ( red || !bslsp || bslsp->bsVersion >= 170 )
		return false;
	Material * mat = bslsp->getMaterial();
	if ( !mat || !mat->hasAlphaTest() || mat->hasAlphaBlend() )
		return false;
	static QSet<QString> told;
	const QString path = bslsp->materialFileName();
	if ( !told.contains( path ) ) {
		told.insert( path );
		fprintf( stderr, "material alpha: %s alpha-tested, not blended (NIF blend bit yields to the material)\n",
			qPrintable( path ) );
	}
	return true;
}

void Shape::updateShader()
{
	if ( bslsp )
		translucent = (bslsp->alpha < 1.0) || bslsp->hasRefraction;
	else if ( bsesp )
		translucent = (bsesp->getAlpha() < 1.0) && !alphaProperty;
	else
		translucent = false;

	drawInSecondPass = false;
	if ( translucent )
		drawInSecondPass = true;
	else if ( alphaProperty && alphaProperty->hasAlphaBlend() && !wwMaterialClearsBlend() )
		drawInSecondPass = true;
	else if ( bssp ) {
		if ( bssp->bsVersion >= 170 ) {
			const CE2Material *	sfMat = nullptr;
			bssp->getSFMaterial( sfMat, scene->nifModel );
			if ( sfMat && ( sfMat->shaderRoute != 0 || (sfMat->flags & CE2Material::Flag_IsDecal) ) )
				drawInSecondPass = true;
		} else {
			Material * mat = bssp->getMaterial();
			if ( !mat ) {
				drawInSecondPass = bssp->hasSF1( ShaderFlags::SF1( ShaderFlags::SLSF1_Decal
																	| ShaderFlags::SLSF1_Dynamic_Decal ) );
			} else {
				drawInSecondPass = ( mat->hasAlphaBlend() || mat->hasDecal() );
			}
		}
	}

	/* lane TERRBLEND1: a blended-ground layer is ADDED onto its own opaque base
	 * (src/cellsplat.h), so it draws in the OPAQUE pass, straight after the bases
	 * in the ground BSOrderedNode's block order. In the transparent pass it was
	 * sorted against the water, and a layer drawn after the water surface added
	 * itself on top of the water: pale blotches along every bank. */
	if ( drawInSecondPass && scene && wwCellLandIs( scene->nifModel, id() ) )
		drawInSecondPass = false;

	// lane FXD1: a decal of the lighting shader, by its flags or by its material file
	surfaceDecal = bslsp && !bslsp->hasRefraction
		&& ( bslsp->hasSF1( ShaderFlags::SF1( ShaderFlags::SLSF1_Decal | ShaderFlags::SLSF1_Dynamic_Decal ) )
			|| ( bslsp->getMaterial() && bslsp->getMaterial()->hasDecal() ) );
	// lane DECALLIT1: an effect shader with the Decal flag, by its flags or by its material file (src/gl/celllights.h)
	effectDecal = bsesp
		&& ( bsesp->hasSF1( ShaderFlags::SF1( ShaderFlags::SLSF1_Decal | ShaderFlags::SLSF1_Dynamic_Decal ) )
			|| ( bsesp->getMaterial() && bsesp->getMaterial()->hasDecal() ) );

	if ( bssp ) {
		depthTest = bssp->depthTest;
		depthWrite = bssp->depthWrite;
		isDoubleSided = bssp->isDoubleSided;
		isVertexAlphaAnimation = bssp->isVertexAlphaAnimation;
		/* lane TREECROWN1: a far-LOD tree bucket (src/features/far-lod/lodinative.cpp, "FarLOD r<i> ...") stores its wind weight
		 * in vertex alpha and says so with the NIF Tree_Anim bit, but its .bgsm (a LOD material, Tree off) won
		 * here, so the weight became OPACITY: ElmYwLOD leaves under weight 90/255 failed the alpha test and the
		 * crown went missing. WW_CELL_FARLOD_RED=bgsmtree is the old path, the red control. */
		static const bool farLodTreeRed = qgetenv( "WW_CELL_FARLOD_RED" ) == "bgsmtree";
		if ( !isVertexAlphaAnimation && !farLodTreeRed && bssp->hasSF2( ShaderFlags::SLSF2_Tree_Anim )
			&& name.startsWith( QLatin1String( "FarLOD " ) ) )
			isVertexAlphaAnimation = true;
	} else {
		depthTest = true;
		depthWrite = true;
		isDoubleSided = false;
		isVertexAlphaAnimation = false;
	}
}

void Shape::setUniforms( NifSkopeOpenGLContext::Program * prog ) const
{
	if ( !prog ) [[unlikely]]
		return;

	if ( !transformRigid && !boneTransforms.empty() )
		scene->renderer->updateBoneTransforms( boneTransforms.data(), boneTransforms.size() / 3 );

	const Transform &	v = viewTrans();
	if ( prog->wwBindless ) {	// lane BINDLESS2: the matrices go to the draw's row (src/features/near/cellbindless.h)
		WwBl::setMatrices( v.rotation.data(), v.toMatrix4().data() );
	} else {
		prog->uni3m( "normalMatrix", v.rotation );
		prog->uni4m( "modelViewMatrix", v.toMatrix4() );
	}
	/* lane FARLOD1: the tree-animation flag the far field's sway reads (fo4_default.vert), for every program
	 * that has it -- the PBR path (pbrm_*) never set it, so its far trees stood still. The legacy path sets
	 * the same value again in its own setup. WW_CELL_FARLOD_RED=pbrnosway is the old path, the red control. */
	WW_SWITCH_STATIC( bool, farlod1PbrNoSway, wwEnv( "WW_CELL_FARLOD_RED" ) == "pbrnosway" );
	if ( const int l = farlod1PbrNoSway ? -1 : prog->uniLocation( "lodTreeAnim" ); l >= 0 )
		prog->uni1i_l( l, isVertexAlphaAnimation ? 1 : 0 );
}

// lane GPUDRIVEN1: the attribute table bindShape uploads (0 = no geometry)
std::uint64_t Shape::wwVertexAttrs( const float ** vertexAttrs ) const
{
	qsizetype	numVerts = verts.size();
	qsizetype	numTriangles = !indices32.isEmpty() ? ( indices32.size() / 3 ) : triangles.size();
	if ( !( numVerts > 0 && numTriangles > 0 ) ) [[unlikely]]
		return 0;

	vertexAttrs[0] = &( verts.constFirst()[0] );
	std::uint64_t	attrModeMask = 3U;

	if ( colors.size() >= numVerts ) {
		vertexAttrs[1] = &( colors.constFirst()[0] );
		attrModeMask |= 0x00000040ULL;
	}

	if ( norms.size() >= numVerts ) [[likely]] {
		vertexAttrs[2] = &( norms.constFirst()[0] );
		attrModeMask |= 0x00000300ULL;
	}
	if ( tangents.size() >= numVerts ) [[likely]] {
		vertexAttrs[3] = &( tangents.constFirst()[0] );
		attrModeMask |= 0x00003000ULL;
	}
	if ( bitangents.size() >= numVerts ) [[likely]] {
		vertexAttrs[4] = &( bitangents.constFirst()[0] );
		attrModeMask |= 0x00030000ULL;
	}

	if ( boneWeights0.size() >= size_t( numVerts ) ) [[unlikely]] {
		vertexAttrs[5] = &( boneWeights0.front()[0] );
		attrModeMask |= 0x00400000ULL;
	}
	if ( boneWeights1.size() >= size_t( numVerts ) ) [[unlikely]] {
		vertexAttrs[6] = &( boneWeights1.front()[0] );
		attrModeMask |= 0x04000000ULL;
	}

	unsigned char	numUVs = (unsigned char) std::min< qsizetype >( std::max< qsizetype >( coords.size(), 0 ), 9 );
	std::uint64_t	tmp = 0;
	for ( unsigned char i = numUVs; i-- > 0; ) {
		tmp = tmp << 4;
		const auto &	c = coords.at( i );
		if ( c.size() >= numVerts ) [[likely]] {
			vertexAttrs[i + 7] = &( c.constFirst()[0] );
			tmp |= 0x20000000ULL;
		}
	}
	attrModeMask |= tmp;
	return attrModeMask;
}

const NifSkopeOpenGLContext::ShapeDataHash * Shape::wwDataHash( const float ** vertexAttrs ) const
{
	const float *	own[16];
	const float **	attrs = vertexAttrs ? vertexAttrs : own;
	const std::uint64_t	attrModeMask = wwVertexAttrs( attrs );
	if ( !attrModeMask ) [[unlikely]]
		return nullptr;
	const qsizetype	numVerts = verts.size();
	if ( triangles.isEmpty() ) [[unlikely]]
		return nullptr;
	size_t	elementDataSize = size_t( triangles.size() ) * sizeof( Triangle );
	if ( !( dataHash.attrMask && numVerts == dataHash.numVerts && elementDataSize == dataHash.elementBytes ) ) {
		dataHash = NifSkopeOpenGLContext::ShapeDataHash( std::uint32_t( numVerts ), attrModeMask, elementDataSize,
															attrs, triangles.constData() );
	}
	return &dataHash;
}

bool Shape::bindShape() const
{
	NifSkopeOpenGLContext *	context = scene->renderer;
	if ( !context ) [[unlikely]]
		return false;

	const float *	vertexAttrs[16];
	const NifSkopeOpenGLContext::ShapeDataHash *	h = wwDataHash( vertexAttrs );
	if ( !h ) [[unlikely]]
		return false;

	WwUp::st().meshDeferredHit = false;
	context->bindShape( *h, vertexAttrs, triangles.constData() );
	if ( WwUp::st().meshDeferredHit ) [[unlikely]] {	// lane EMPTY240 R4-1: over the paint's upload budget
		WwUp::st().meshDeferredHit = false;
		return false;
	}

	return true;
}
