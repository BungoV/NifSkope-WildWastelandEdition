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

#include "gltools.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store

#include "model/nifmodel.h"
#include "glview.h"
#include "gl/renderer.h"

#include <QCoreApplication>
#include <QFile>
#include <QMap>
#include <QStack>
#include <QTextStream>
#include <QVector>

#include <stack>
#include <map>
#include <algorithm>
#include <functional>

#include "fp32vec4.hpp"
#include "miniball/Seb.h"
#include "features/vkframe/vkedovl.h"	// Wave 150B.2: pure-Vulkan 3D editor overlays

//! \file gltools.cpp GL helper functions

BoneData::BoneData( const NifModel * nif, const QModelIndex & index, int b )
{
	trans  = Transform( nif, index );
	auto sph = BoundSphere( nif, index );
	center = sph.center;
	radius = sph.radius;
	bone = b;
}

void BoneData::setTransform( const NifModel * nif, const QModelIndex & index )
{
	trans = Transform( nif, index );
	auto sph = BoundSphere( nif, index );
	center = sph.center;
	radius = sph.radius;
}


SkinPartition::SkinPartition( const NifModel * nif, const QModelIndex & index )
{
	numWeightsPerVertex = nif->get<int>( index, "Num Weights Per Vertex" );

	vertexMap = nif->getArray<int>( index, "Vertex Map" );

	if ( vertexMap.isEmpty() ) {
		vertexMap.resize( nif->get<int>( index, "Num Vertices" ) );

		for ( int x = 0; x < vertexMap.count(); x++ )
			vertexMap[x] = x;
	}

	boneMap = nif->getArray<int>( index, "Bones" );

	QModelIndex iWeights = nif->getIndex( index, "Vertex Weights" );
	QModelIndex iBoneIndices = nif->getIndex( index, "Bone Indices" );

	weights.resize( vertexMap.count() * numWeightsPerVertex );

	for ( int v = 0; v < vertexMap.count(); v++ ) {
		for ( int w = 0; w < numWeightsPerVertex; w++ ) {
			QModelIndex iw = nif->getIndex( nif->getIndex( iWeights, v ), w );
			QModelIndex ib = nif->getIndex( nif->getIndex( iBoneIndices, v ), w );

			weights[ v * numWeightsPerVertex + w ].first  = ( ib.isValid() ? nif->get<int>( ib ) : 0 );
			weights[ v * numWeightsPerVertex + w ].second = ( iw.isValid() ? nif->get<float>( iw ) : 0 );
		}
	}

	QModelIndex iStrips = nif->getIndex( index, "Strips" );

	for ( int s = 0; s < nif->rowCount( iStrips ); s++ ) {
		tristrips << nif->getArray<quint16>( nif->getIndex( iStrips, s ) );
	}

	triangles = nif->getArray<Triangle>( index, "Triangles" );
}

QVector<Triangle> SkinPartition::getRemappedTriangles() const
{
	QVector<Triangle> tris;

	for ( const auto& t : triangles )
		tris << Triangle( vertexMap[t.v1()], vertexMap[t.v2()], vertexMap[t.v3()] );

	return tris;
}

QVector<QVector<quint16>> SkinPartition::getRemappedTristrips() const
{
	QVector<QVector<quint16>> tris;

	for ( const auto& t : tristrips ) {
		QVector<quint16> points;
		for ( const auto& p : t )
			points << vertexMap[p];
		tris << points;
	}

	return tris;
}

/*
 *  Bound Sphere
 */


BoundSphere::BoundSphere()
{
	radius = -1;
}

BoundSphere::BoundSphere( const Vector3 & c, float r )
{
	center = c;
	radius = r;
}

BoundSphere::BoundSphere( const BoundSphere & other )
{
	operator=( other );
}

BoundSphere::BoundSphere( const NifModel * nif, const QModelIndex & index )
{
	auto idx = index;
	auto sph = nif->getIndex( idx, "Bounding Sphere" );
	if ( sph.isValid() )
		idx = sph;

	center = nif->get<Vector3>( idx, "Center" );
	radius = nif->get<float>( idx, "Radius" );
}

struct BoundSphereVertexData
{
	const Vector3 *	startp;
	const Vector3 *	endp;
	inline BoundSphereVertexData( const Vector3 * verts, qsizetype vertexCnt )
		: startp( verts ), endp( verts + vertexCnt )
	{
	}
	inline size_t size() const
	{
		return size_t( endp - startp );
	}
	inline const Vector3 * data() const
	{
		return startp;
	}
	inline const Vector3 * begin() const
	{
		return startp;
	}
	inline const Vector3 * end() const
	{
		return endp;
	}
	inline const Vector3 & operator[]( size_t i ) const
	{
		return startp[i];
	}
};

BoundSphere::BoundSphere( const Vector3 * vertexData, qsizetype vertexCnt, bool useMiniball )
{
	if ( vertexCnt < 1 ) {
		center = Vector3();
		radius = -1;
		return;
	}
	BoundSphereVertexData	verts( vertexData, vertexCnt );

	// old algorithm: center of bounding sphere = bounds1 = centroid of verts
	FloatVector4	bounds1( 0.0f );
	// p1 and p2 are searched for Ritter's algorithm
	FloatVector4	p0( verts[0] );
	FloatVector4	p1( p0 );
	float	maxDistSqr = 0.0f;
	for ( const auto & v : verts ) {
		FloatVector4	tmp( v );
		bounds1 += tmp;
		float	d = ( tmp - p0 ).dotProduct3( tmp - p0 );
		if ( d > maxDistSqr ) {
			p1 = tmp;
			maxDistSqr = d;
		}
	}
	bounds1 /= float( int(vertexCnt) );

	FloatVector4	bounds2;
	if ( vertexCnt < 3 ) {
		// bounds2 = center of bounding sphere,
		bounds2 = bounds1;
	} else if ( !useMiniball ) {
		// calculated with an improved version of Ritter's algorithm,
		maxDistSqr = 0.0f;
		FloatVector4	p2( p1 );
		for ( const auto & v : verts ) {
			FloatVector4	tmp( v );
			float	d = ( tmp - p1 ).dotProduct3( tmp - p1 );
			if ( d > maxDistSqr ) {
				p2 = tmp;
				maxDistSqr = d;
			}
		}

		bounds2 = ( p1 + p2 ) * 0.5f;
		float	radiusSqr = maxDistSqr * 0.25f;

		if ( radiusSqr > 1.0e-10f ) {
			FloatVector4	p3( p1 );
			maxDistSqr = radiusSqr;
			for ( const auto & v : verts ) {
				// find the point (p3) most distant from (p1 + p2) / 2
				FloatVector4	tmp( v );
				float	d = ( tmp - p1 ).dotProduct3( tmp - p1 );
				if ( d > maxDistSqr ) [[unlikely]] {
					p3 = tmp;
					maxDistSqr = d;
				}
			}
			if ( maxDistSqr > ( radiusSqr * 1.000001f ) ) {
				// calculate the circumsphere of p1, p2 and p3
				FloatVector4	a( p1 - p3 );
				FloatVector4	b( p2 - p3 );
				float	a2 = a.dotProduct3( a );
				float	b2 = b.dotProduct3( b );
				FloatVector4	axb( a.crossProduct3( b ) );
				float	d = axb.dotProduct3( axb );
				if ( d > 0.0f ) {
					FloatVector4	c( ( b * a2 ) - ( a * b2 ) );
					c = c.crossProduct3( axb ) / ( d * 2.0f );
					bounds2 = p3 + c;
					radiusSqr = c.dotProduct3( c );
				}
			}
		}

		for ( const auto & v : verts ) {
			FloatVector4	tmp( v );
			float	d = ( tmp - bounds2 ).dotProduct3( tmp - bounds2 );
			if ( d > radiusSqr ) [[unlikely]] {
				if ( radiusSqr > 0.0f ) {
					float	radius1 = float( std::sqrt( radiusSqr ) );
					float	radius2 = float( std::sqrt( d ) );
					bounds2 += ( tmp - bounds2 ) * ( ( radius2 - radius1 ) * 0.5f / radius2 );
					radiusSqr = ( radiusSqr + d ) * 0.25f + ( radius1 * radius2 * 0.5f );
				} else {
					radiusSqr = d * 0.25f;
					bounds2 = ( bounds2 + tmp ) * 0.5f;
				}
			}
		}
	} else {
		// or Miniball
		SEB_NAMESPACE::Smallest_enclosing_ball<float, Vector3, BoundSphereVertexData>	mb( 3, verts );
		auto	i = mb.center_begin();
		bounds2 = FloatVector4( float(i[0]), float(i[1]), float(i[2]), 0.0f );
	}

	float	rSqr1 = 0.0f;
	float	rSqr2 = 0.0f;
	for ( const auto & v : verts ) {
		FloatVector4	tmp( v );
		rSqr1 = std::max( rSqr1, ( tmp - bounds1 ).dotProduct3( tmp - bounds1 ) );
		rSqr2 = std::max( rSqr2, ( tmp - bounds2 ).dotProduct3( tmp - bounds2 ) );
	}
	bounds1[3] = float( std::sqrt( rSqr1 ) );
	bounds2[3] = float( std::sqrt( rSqr2 ) );

	// use the result of whichever method gives a smaller radius
	if ( bounds2[3] < bounds1[3] ) [[likely]]
		bounds1 = bounds2;
	center = Vector3( bounds1 );
	radius = bounds1[3];
}

void BoundSphere::update( NifModel * nif, const QModelIndex & index )
{
	auto idx = index;
	auto sph = nif->getIndex( idx, "Bounding Sphere" );
	if ( sph.isValid() )
		idx = sph;

	nif->set<Vector3>( idx, "Center", center );
	nif->set<float>( idx, "Radius", radius );
}

void BoundSphere::setBounds( NifModel * nif, const QModelIndex & index, const Vector3 & center, float radius )
{
	BoundSphere( center, radius ).update( nif, index );
}

BoundSphere & BoundSphere::operator=( const BoundSphere & o )
{
	center = o.center;
	radius = o.radius;
	return *this;
}

BoundSphere & BoundSphere::operator|=( const BoundSphere & o )
{
	FloatVector4	bounds1( center[0], center[1], center[2], radius );
	FloatVector4	bounds2( o.center[0], o.center[1], o.center[2], o.radius );
	if ( !( bounds1[3] >= bounds2[3] ) )
		std::swap( bounds1, bounds2 );

	float	r2 = bounds2[3];
	if ( r2 >= 0.0f ) {
		float	r1 = bounds1[3];

		FloatVector4	a( bounds2 - bounds1 );
		float	d = a.dotProduct3( a );

		if ( d > 0.0f ) {
			d = float( std::sqrt( d ) );
			if ( r1 < ( d + r2 ) ) {
				float	newRadius = ( r1 + r2 + d ) * 0.5f;

				bounds1 += a * ( ( newRadius - r1 ) / d );
				bounds1[3] = newRadius;
			}
		}
	}

	center[0] = bounds1[0];
	center[1] = bounds1[1];
	center[2] = bounds1[2];
	radius = bounds1[3];
	return *this;
}

BoundSphere BoundSphere::operator|( const BoundSphere & other )
{
	BoundSphere b( *this );
	b |= other;
	return b;
}

BoundSphere & BoundSphere::apply( const Transform & t )
{
	center  = t * center;
	radius *= fabs( t.scale );
	return *this;
}

BoundSphere & BoundSphere::applyInv( const Transform & t )
{
	center  = t.rotation.inverted() * ( center - t.translation ) / t.scale;
	radius /= fabs( t.scale );
	return *this;
}

BoundSphere operator*( const Transform & t, const BoundSphere & sphere )
{
	BoundSphere bs( sphere );
	return bs.apply( t );
}


/*
 * draw primitives
 */

static const float	defaultAttrData[12] = {
	1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f
};

const float * const	Scene::defaultVertexAttrs[16] = {
	// position, color, normal, tangent
	&( defaultAttrData[4] ), &( defaultAttrData[0] ), &( defaultAttrData[6] ), &( defaultAttrData[9] ),
	// bitangent, weights0, weights1, texcoord0
	&( defaultAttrData[3] ), &( defaultAttrData[4] ), &( defaultAttrData[4] ), &( defaultAttrData[4] ),
	// texcoord1..texcoord8
	&( defaultAttrData[4] ), &( defaultAttrData[4] ), &( defaultAttrData[4] ), &( defaultAttrData[4] ),
	&( defaultAttrData[4] ), &( defaultAttrData[4] ), &( defaultAttrData[4] ), &( defaultAttrData[4] )
};

Vector3 * Scene::allocateVertexAttr( size_t numVerts, FloatVector4 ** colors )
{
	if ( ( numVerts - 1 ) & size_t( -65536 ) ) [[unlikely]] {
		if ( colors )
			*colors = nullptr;
		return nullptr;
	}
	size_t	n = ( numVerts * 3 + 3 ) >> 2;
	size_t	n2 = ( !colors ? n : n + numVerts );
	if ( n2 > vertexAttrBuf.size() )
		vertexAttrBuf.resize( n2 );
	FloatVector4 *	p = vertexAttrBuf.data();
	if ( colors )
		*colors = p + n;
	return reinterpret_cast< Vector3 * >( p );
}

NifSkopeOpenGLContext::Program * Scene::useProgram( std::string_view name )
{
	NifSkopeOpenGLContext *	context = renderer;
	if ( !context ) [[unlikely]]
		return nullptr;
	auto	prog = context->getCurrentProgram();
	if ( prog && prog->name == name )
		return prog;
	return context->useProgram( name );
}

void Scene::setGLColor( const QColor & c )
{
	currentGLColor = FloatVector4( Color4( c ) );
}

namespace
{

inline std::uint32_t packEdOvlRgba( const FloatVector4 & c )
{
	auto toByte = []( float f ) -> std::uint32_t {
		const float clamped = f < 0.0f ? 0.0f : ( f > 1.0f ? 1.0f : f );
		return std::uint32_t( clamped * 255.0f + 0.5f ) & 0xFFu;
	};
	return toByte( c[0] ) | ( toByte( c[1] ) << 8 ) | ( toByte( c[2] ) << 16 ) | ( toByte( c[3] ) << 24 );
}

inline WwVkPresent::EdOvlVert makeEdOvlVert( const Matrix4 & mv, const Vector3 & p, std::uint32_t rgba )
{
	const Vector3 vp = mv * p;
	return WwVkPresent::EdOvlVert{ vp[0], vp[1], vp[2], rgba };
}

inline bool isEdOvlXray( const Scene * sc )
{
	if ( sc->vkEdOvlXray || WwVkPresent::edOvlGetXray() )
		return true;
	if ( sc->vkEdOvlActive || !sc->renderer )
		return false;
	if ( !glIsEnabled( GL_DEPTH_TEST ) )
		return true;
	GLint df = GL_LEQUAL;
	glGetIntegerv( GL_DEPTH_FUNC, &df );
	return df == GL_ALWAYS;
}

}  // namespace

void Scene::drawPoints( const Vector3 * positions, size_t numVerts )
{
	if ( vkEdOvlActive && !selecting && currentModelViewMatrix ) {
		if ( !positions || numVerts < 1 )
			return;
		WwVkPresent::edOvlSetPointSize( currentGLPointSize + 0.5f );
		const std::uint32_t rgba = packEdOvlRgba( currentGLColor );
		const Matrix4 & mv = *currentModelViewMatrix;
		std::vector<WwVkPresent::EdOvlVert> out;
		out.reserve( numVerts );
		for ( size_t i = 0; i < numVerts; i++ )
			out.push_back( makeEdOvlVert( mv, positions[i], rgba ) );
		WwVkPresent::edOvlPush( isEdOvlXray( this ) ? WwVkPresent::EdOvlPointsXray : WwVkPresent::EdOvlPointsDepth,
			out.data(), out.size() );
		return;
	}
	auto	prog = useProgram( "selection.prog" );
	if ( !prog || numVerts < 1 )
		return;
	NifSkopeOpenGLContext *	context = renderer;
	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ).maxValues( currentGLColor ) );
	prog->uni1i( "selectionParam", -1 );

	float	pointSize = currentGLPointSize;
	if ( selecting ) {
		prog->uni1i( "selectionFlags", 0x0003 );
		glDisable( GL_BLEND );
	} else {
		pointSize += 0.5f;
		prog->uni1i( "selectionFlags", ( roundFloat( std::min( pointSize * 8.0f, 255.0f ) ) << 8 ) | 0x0002 );
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}
	glPointSize( pointSize );

	if ( !positions ) {
		prog->uni4m( "modelViewMatrix", *currentModelViewMatrix );
	} else if ( numVerts < 2 ) {
		prog->uni4m( "modelViewMatrix", *currentModelViewMatrix * Transform( *positions, 1.0f ) );
		context->bindShape( 1, 0x03, 0, defaultVertexAttrs, nullptr );
	} else {
		prog->uni4m( "modelViewMatrix", *currentModelViewMatrix );
		const float *	attrData = &( positions[0][0] );
		context->bindShape( (unsigned int) numVerts, 0x03, 0, &attrData, nullptr );
	}
	context->fn->glDrawArrays( GL_POINTS, 0, GLsizei( numVerts ) );
}

void Scene::drawLine( const Vector3 & a, const Vector3 & b )
{
	if ( vkEdOvlActive && !selecting && currentModelViewMatrix ) {
		const std::uint32_t rgba = packEdOvlRgba( currentGLColor );
		const Matrix4 & mv = *currentModelViewMatrix;
		const WwVkPresent::EdOvlVert verts[2] = {
			makeEdOvlVert( mv, a, rgba ),
			makeEdOvlVert( mv, b, rgba )
		};
		WwVkPresent::edOvlPush( isEdOvlXray( this ) ? WwVkPresent::EdOvlLinesXray : WwVkPresent::EdOvlLinesDepth,
			verts, 2 );
		return;
	}
	auto	prog = useProgram( "lines.prog" );
	if ( !prog )
		return;
	NifSkopeOpenGLContext *	context = renderer;
	prog->uni4m( "modelViewMatrix", *currentModelViewMatrix * Transform( a, b - a ) );
	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ).maxValues( currentGLColor ) );
	prog->uni1f( "lineWidth", currentGLLineWidth );

	if ( selecting ) {
		glDisable( GL_BLEND );
	} else {
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}

	static const float	positions[6] = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f };
	const float *	attrData = positions;
	context->bindShape( 2, 0x03, 0, &attrData, nullptr );
	context->fn->glDrawArrays( GL_LINES, 0, 2 );
}

void Scene::drawLines( const Vector3 * positions, size_t numVerts, const FloatVector4 * colors,
						unsigned int elementMode )
{
	if ( vkEdOvlActive && !selecting && currentModelViewMatrix ) {
		if ( !positions || numVerts < 2 )
			return;
		const Matrix4 & mv = *currentModelViewMatrix;
		const std::uint32_t defRgba = packEdOvlRgba( currentGLColor );
		auto colorOf = [&]( size_t i ) -> std::uint32_t {
			return colors ? packEdOvlRgba( colors[i] ) : defRgba;
		};
		std::vector<WwVkPresent::EdOvlVert> out;
		if ( elementMode == GL_LINES ) {
			const size_t n = numVerts & ~size_t( 1 );
			out.reserve( n );
			for ( size_t i = 0; i < n; i++ )
				out.push_back( makeEdOvlVert( mv, positions[i], colorOf( i ) ) );
		} else if ( elementMode == GL_LINE_STRIP || elementMode == GL_LINE_LOOP ) {
			const size_t segs = ( elementMode == GL_LINE_LOOP ) ? numVerts : ( numVerts - 1 );
			out.reserve( segs * 2 );
			for ( size_t i = 0; i + 1 < numVerts; i++ ) {
				out.push_back( makeEdOvlVert( mv, positions[i], colorOf( i ) ) );
				out.push_back( makeEdOvlVert( mv, positions[i + 1], colorOf( i + 1 ) ) );
			}
			if ( elementMode == GL_LINE_LOOP ) {
				out.push_back( makeEdOvlVert( mv, positions[numVerts - 1], colorOf( numVerts - 1 ) ) );
				out.push_back( makeEdOvlVert( mv, positions[0], colorOf( 0 ) ) );
			}
		}
		if ( !out.empty() ) {
			WwVkPresent::edOvlPush( isEdOvlXray( this ) ? WwVkPresent::EdOvlLinesXray : WwVkPresent::EdOvlLinesDepth,
				out.data(), out.size() );
		}
		return;
	}
	auto	prog = useProgram( "lines.prog" );
	if ( !prog )
		return;
	NifSkopeOpenGLContext *	context = renderer;
	prog->uni4m( "modelViewMatrix", *currentModelViewMatrix );
	prog->uni1f( "lineWidth", currentGLLineWidth );

	if ( selecting ) {
		glDisable( GL_BLEND );
	} else {
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}

	FloatVector4	color( currentGLColor );
	const float *	attrData[2];
	attrData[0] = &( positions[0][0] );
	if ( colors ) {
		attrData[1] = &( colors[0][0] );
		context->bindShape( (unsigned int) numVerts, 0x43, 0, attrData, nullptr );
		color = FloatVector4( 0.0f );
	} else {
		context->bindShape( (unsigned int) numVerts, 0x03, 0, attrData, nullptr );
		color.maxValues( FloatVector4( 1.0e-15f ) );
	}
	prog->uni4f( "vertexColorOverride", color );

	// TEMP DIAGNOSTIC (WW_GRID_PROBE): the startup grid/axes defect.
	//
	// This asks the GPU what is bound, not the renderer's cache. The 07-17
	// instrumentation logged `prog=(useProgram("lines.prog") != nullptr)`, which
	// is the CACHE — Scene::useProgram returns the cached pointer without
	// rebinding when getCurrentProgram() already names lines.prog. If that cache
	// is ever stale, every uniform above (modelViewMatrix included) is sent to
	// whichever program is really bound, and the grid draws with a garbage
	// matrix while every logged value looks healthy. That is exactly the blind
	// spot that made printf "exhausted" last time.
	//
	// Deliberately its own env var, NOT WW_PERF_TEST: that probe's
	// update+processEvents round trips make the grid appear, so it cannot
	// observe the broken frame.
	if ( !selecting ) [[unlikely]] {
		WW_SWITCH_STATIC( bool, wwGridProbe, wwEnvIsSet( "WW_GRID_PROBE" ) );
		static int wwGridProbeCount = 0;
		if ( wwGridProbe && wwGridProbeCount < 40 ) {
			wwGridProbeCount++;
			GLint gpuProg = 0, gpuVao = 0;
			glGetIntegerv( GL_CURRENT_PROGRAM, &gpuProg );
			glGetIntegerv( GL_VERTEX_ARRAY_BINDING, &gpuVao );
			const GLint mvLoc = context->fn->glGetUniformLocation( GLuint( gpuProg ), "modelViewMatrix" );
			// Which pipeline stages does this program actually have? A geometry
			// shader that failed to compile would leave lines.vert output
			// unprojected and clip everything away.
			{
				GLint attached = 0;
				context->fn->glGetProgramiv( prog->id, GL_ATTACHED_SHADERS, &attached );
				GLuint shaderIds[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
				GLsizei got = 0;
				context->fn->glGetAttachedShaders( prog->id, 8, &got, shaderIds );
				QString stages;
				for ( GLsizei i = 0; i < got; i++ ) {
					GLint type = 0, compiled = 0;
					context->fn->glGetShaderiv( shaderIds[i], GL_SHADER_TYPE, &type );
					context->fn->glGetShaderiv( shaderIds[i], GL_COMPILE_STATUS, &compiled );
					const char * nm = ( type == GL_VERTEX_SHADER ? "vert"
						: ( type == GL_FRAGMENT_SHADER ? "frag"
						: ( type == GL_GEOMETRY_SHADER ? "GEOM" : "?" ) ) );
					stages += QStringLiteral( "%1(%2) " ).arg( nm ).arg( compiled );
				}
				GLint linked = 0;
				context->fn->glGetProgramiv( prog->id, GL_LINK_STATUS, &linked );
				QFile sf( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
				if ( sf.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &sf ) << "    stages: attached=" << attached
						<< " linked=" << linked << " [" << stages << "]\n";
			}
			GLint drawFbo = 0, readFbo = 0;
			glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo );
			glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &readFbo );
			GLint depthFunc = 0, vp[4] = { 0, 0, 0, 0 };
			GLboolean depthTest = glIsEnabled( GL_DEPTH_TEST ), depthMask = 0;
			glGetIntegerv( GL_DEPTH_FUNC, &depthFunc );
			glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
			glGetIntegerv( GL_VIEWPORT, vp );
			// WW_GRID_NODEPTH: force the line draw through, ignoring depth. If the
			// grid appears with this set, it was being depth-rejected; if it stays
			// invisible, it is never reaching the colour buffer at all. That single
			// bit splits the remaining suspects in half.
			WW_SWITCH_STATIC( bool, wwNoDepth, wwEnvIsSet( "WW_GRID_NODEPTH" ) );
			if ( wwNoDepth )
				glDisable( GL_DEPTH_TEST );
			// WW_GRID_RED: paint the line geometry opaque red and fat. If red does
			// not appear, the draw never rasterizes into the colour buffer and the
			// "invisible grid" is not a subtle blend/contrast problem.
			WW_SWITCH_STATIC( bool, wwRed, wwEnvIsSet( "WW_GRID_RED" ) );
			if ( wwRed ) {
				prog->uni4f( "vertexColorOverride", FloatVector4( 1.0f, 0.0f, 0.0f, 1.0f ) );
				prog->uni1f( "lineWidth", 8.0f );
			}
			QFile f( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
			if ( f.open( QIODevice::Append | QIODevice::Text ) )
				QTextStream( &f ) << "[drawLines #" << wwGridProbeCount
					<< " drawFbo=" << drawFbo << " readFbo=" << readFbo
					<< " verts=" << numVerts
					<< " gpuProg=" << gpuProg << " expected=" << prog->id
					<< ( GLuint( gpuProg ) == prog->id ? " MATCH" : " ***MISMATCH***" )
					<< " vao=" << gpuVao
					<< " mvLocOnBound=" << mvLoc
					<< " mv0=" << ( *currentModelViewMatrix ).data()[0]
					<< " colr=" << color[0]
					<< " depthTest=" << int( depthTest ) << " depthFunc=0x"
					<< QString::number( depthFunc, 16 ) << " depthMask=" << int( depthMask )
					<< " vp=" << vp[2] << "x" << vp[3]
					<< " lineWidth=" << currentGLLineWidth
					// transparent-vs-offscreen: vertex-colour alpha and the raw
					// extent of the first line. A ±1024 grid must cross a view
					// framed on a ~100-unit prop, so an in-range extent with a
					// zero alpha means invisible-not-absent.
					// The uniform BLOCK contents — the blind spot that stalled 07-17.
					// glGetIntegerv(GL_VIEWPORT) is always right; these are what
					// drawline.glsl and lines.geom actually read.
					<< " ubVp=" << context->globalUniforms->viewportDimensions[0]
					<< "," << context->globalUniforms->viewportDimensions[1]
					<< "," << context->globalUniforms->viewportDimensions[2]
					<< "," << context->globalUniforms->viewportDimensions[3]
					<< " ubProj0=" << context->globalUniforms->projectionMatrix[0][0]
					<< " ubProj11=" << context->globalUniforms->projectionMatrix[2][2]
					<< " ubProj32=" << context->globalUniforms->projectionMatrix[3][2]
					<< " vcAlpha=" << ( colors ? colors[0][3] : -1.0f )
					<< " glColAlpha=" << currentGLColor[3]
					<< " p0=(" << positions[0][0] << "," << positions[0][1] << "," << positions[0][2] << ")"
					<< " p1=(" << positions[1][0] << "," << positions[1][1] << "," << positions[1][2] << ")"
					// Reproduce the shader's near-plane test on the CPU. lines.vert
					// does gl_Position = modelViewMatrix * v, then lines.geom does
					// p = projectionMatrix * that, and drawLine() RETURNS EARLY
					// (emitting nothing) when both endpoints have z+w <= 0. If these
					// come out non-positive for every line, the geometry is simply
					// being clipped and nothing about the GL state is at fault.
					<< " mvTrans=(" << ( *currentModelViewMatrix ).data()[12]
					<< "," << ( *currentModelViewMatrix ).data()[13]
					<< "," << ( *currentModelViewMatrix ).data()[14] << ")";
				{
					const float * mv = ( *currentModelViewMatrix ).data();
					const float * pr = &( context->globalUniforms->projectionMatrix[0][0] );
					auto clipZW = [&]( const Vector3 & w ) {
						float v[4];
						for ( int r = 0; r < 4; r++ ) {
							v[r] = mv[r] * w[0] + mv[4 + r] * w[1] + mv[8 + r] * w[2] + mv[12 + r];
						}
						float cz = pr[2] * v[0] + pr[6] * v[1] + pr[10] * v[2] + pr[14] * v[3];
						float cw = pr[3] * v[0] + pr[7] * v[1] + pr[11] * v[2] + pr[15] * v[3];
						return cz + cw;
					};
					QTextStream( &f ) << " zw0=" << clipZW( positions[0] )
						<< " zw1=" << clipZW( positions[1] )
						<< " zwMid=" << clipZW( Vector3( 0.0f, 0.0f, 0.0f ) ) << "]\n";
				}
		}
	}

	context->fn->glDrawArrays( GLenum( elementMode ), 0, GLsizei( numVerts ) );

	// TEMP DIAGNOSTIC (WW_GRID_RED): read the colour buffer straight back and count
	// the forced-red pixels. This is the measurement that separates "the draw never
	// rasterized" (count 0 here) from "something later overwrote it" (count > 0
	// here but 0 at end of frame — see the matching probe in paintGL).
	if ( !selecting ) [[unlikely]] {
		WW_SWITCH_STATIC( bool, wwRedCount, wwEnvIsSet( "WW_GRID_RED" ) );
		static int wwRedCountCalls = 0;
		if ( wwRedCount && wwRedCountCalls < 14 ) {
			wwRedCountCalls++;
			// glGetError right after the draw. Release builds compile out the only
			// glGetError loop in the paint path (glview.cpp guards it with
			// #ifndef QT_NO_DEBUG), so a draw rejected outright by the driver is
			// completely silent here — which is exactly how a draw can look
			// perfectly set up and produce no fragments.
			const GLenum drawErr = glGetError();
			if ( drawErr != GL_NO_ERROR ) {
				QFile ef( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
				if ( ef.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &ef ) << "    *** GL ERROR after draw: 0x"
						<< QString::number( drawErr, 16 ) << " ***\n";
			}
			GLint vp[4] = { 0, 0, 0, 0 };
			glGetIntegerv( GL_VIEWPORT, vp );
			const int w = std::min( vp[2], 2048 ), h = std::min( vp[3], 2048 );
			if ( w > 0 && h > 0 ) {
				std::vector< unsigned char > px( size_t( w ) * size_t( h ) * 4 );
				glReadPixels( vp[0], vp[1], w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data() );
				size_t red = 0;
				for ( size_t i = 0; i + 3 < px.size(); i += 4 ) {
					if ( px[i] > 200 && px[i + 1] < 60 && px[i + 2] < 60 )
						red++;
				}
				QFile f( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
				if ( f.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &f ) << "    afterDraw #" << wwRedCountCalls
						<< " redPx=" << qulonglong( red ) << "\n";
			}
		}
	}
}

void Scene::drawLineStrip( const Vector3 * positions, size_t numVerts, const FloatVector4 * colors )
{
	drawLines( positions, numVerts, colors, GL_LINE_STRIP );
}

void Scene::drawTriangles( const Vector3 * positions, size_t numVerts, const FloatVector4 * colors, bool solid,
							unsigned int elementMode, size_t numElements, unsigned int elementType,
							const void * elementData )
{
	if ( vkEdOvlActive && !selecting && currentModelViewMatrix ) {
		if ( !elementMode || !positions || numVerts < 3 )
			return;
		const size_t count = numElements > 0 ? numElements : numVerts;
		if ( count < 3 )
			return;
		auto idxAt = [&]( size_t k ) -> size_t {
			if ( numElements == 0 || !elementData )
				return k;
			if ( elementType == GL_UNSIGNED_SHORT )
				return size_t( static_cast<const std::uint16_t *>( elementData )[k] );
			if ( elementType == GL_UNSIGNED_INT )
				return size_t( static_cast<const std::uint32_t *>( elementData )[k] );
			return size_t( static_cast<const std::uint8_t *>( elementData )[k] );
		};
		const Matrix4 & mv = *currentModelViewMatrix;
		const std::uint32_t defRgba = packEdOvlRgba( currentGLColor );
		auto emitVert = [&]( size_t vi ) -> WwVkPresent::EdOvlVert {
			const std::uint32_t rgba = colors ? packEdOvlRgba( colors[vi] ) : defRgba;
			return makeEdOvlVert( mv, positions[vi], rgba );
		};
		std::vector<WwVkPresent::EdOvlVert> out;
		auto pushTri = [&]( size_t i0, size_t i1, size_t i2 ) {
			if ( i0 >= numVerts || i1 >= numVerts || i2 >= numVerts )
				return;
			const WwVkPresent::EdOvlVert v0 = emitVert( i0 );
			const WwVkPresent::EdOvlVert v1 = emitVert( i1 );
			const WwVkPresent::EdOvlVert v2 = emitVert( i2 );
			if ( solid ) {
				out.push_back( v0 ); out.push_back( v1 ); out.push_back( v2 );
			} else {
				out.push_back( v0 ); out.push_back( v1 );
				out.push_back( v1 ); out.push_back( v2 );
				out.push_back( v2 ); out.push_back( v0 );
			}
		};
		if ( elementMode == GL_TRIANGLES ) {
			const size_t nTris = count / 3;
			out.reserve( nTris * ( solid ? 3 : 6 ) );
			for ( size_t t = 0; t < nTris; t++ )
				pushTri( idxAt( t * 3 ), idxAt( t * 3 + 1 ), idxAt( t * 3 + 2 ) );
		} else if ( elementMode == GL_TRIANGLE_STRIP ) {
			out.reserve( ( count - 2 ) * ( solid ? 3 : 6 ) );
			for ( size_t k = 0; k + 2 < count; k++ ) {
				const size_t a = idxAt( k ), b = idxAt( k + 1 ), c = idxAt( k + 2 );
				if ( a == b || b == c || a == c )
					continue;
				if ( k & 1 )
					pushTri( a, c, b );
				else
					pushTri( a, b, c );
			}
		} else if ( elementMode == GL_TRIANGLE_FAN ) {
			out.reserve( ( count - 2 ) * ( solid ? 3 : 6 ) );
			const size_t a = idxAt( 0 );
			for ( size_t k = 1; k + 1 < count; k++ )
				pushTri( a, idxAt( k ), idxAt( k + 1 ) );
		}
		if ( !out.empty() ) {
			const WwVkPresent::EdOvlKind kind = solid
				? WwVkPresent::EdOvlTrisAlpha
				: ( isEdOvlXray( this ) ? WwVkPresent::EdOvlLinesXray : WwVkPresent::EdOvlLinesDepth );
			WwVkPresent::edOvlPush( kind, out.data(), out.size() );
		}
		return;
	}
	auto	prog = useProgram( !solid ? "wireframe.prog" : "selection.prog" );
	if ( !prog )
		return;
	NifSkopeOpenGLContext *	context = renderer;
	if ( !solid ) {
		prog->uni3m( "normalMatrix", Matrix() );
		prog->uni1f( "lineWidth", currentGLLineWidth );
	} else {
		prog->uni1i( "selectionFlags", 0 );
	}
	prog->uni4m( "modelViewMatrix", *currentModelViewMatrix );
	prog->uni1i( "selectionParam", -1 );

	if ( selecting ) {
		glDisable( GL_BLEND );
	} else {
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}

	size_t	elementDataSize = 0;
	if ( numElements > 0 ) {
		elementDataSize = ( elementType == GL_UNSIGNED_SHORT ? 2 : ( elementType == GL_UNSIGNED_INT ? 4 : 1 ) );
		elementDataSize = elementDataSize * numElements;
	}

	FloatVector4	color = FloatVector4( 1.0e-15f ).maxValues( currentGLColor );
	const float *	attrData[2];
	attrData[0] = &( positions[0][0] );
	unsigned int	attrMask = 0x03;
	if ( colors ) {
		attrData[1] = &( colors[0][0] );
		attrMask = 0x43;
		color = FloatVector4( 0.0f );
	}
	context->bindShape( (unsigned int) numVerts, attrMask, elementDataSize, attrData, elementData );
	prog->uni4f( "vertexColorOverride", color );
	if ( !elementMode ) [[unlikely]]
		return;
	if ( numElements > 0 )
		context->fn->glDrawElements( GLenum( elementMode ), GLsizei( numElements ), GLenum( elementType ), (void *) 0 );
	else
		context->fn->glDrawArrays( GLenum( elementMode ), 0, GLsizei( numVerts ) );
}

void Scene::drawAxes( const Vector3 & c, float axis, bool color )
{
	pushAndMultModelViewMatrix( Transform( c, axis ) );

	FloatVector4 *	colors = nullptr;
	Vector3 *	positions = allocateVertexAttr( 30, ( color ? &colors : nullptr ) );

	float	arrow = 1.0f / 36.0f;

	positions[0] = Vector3( -1.0f, 0.0f, 0.0f );
	positions[1] = Vector3( +1.0f, 0.0f, 0.0f );
	positions[2] = Vector3( +1.0f, 0.0f, 0.0f );
	positions[3] = Vector3( +1.0f - 3.0f * arrow, +arrow, +arrow );
	positions[4] = Vector3( +1.0f, 0.0f, 0.0f );
	positions[5] = Vector3( +1.0f - 3.0f * arrow, -arrow, +arrow );
	positions[6] = Vector3( +1.0f, 0.0f, 0.0f );
	positions[7] = Vector3( +1.0f - 3.0f * arrow, +arrow, -arrow );
	positions[8] = Vector3( +1.0f, 0.0f, 0.0f );
	positions[9] = Vector3( +1.0f - 3.0f * arrow, -arrow, -arrow );

	positions[10] = Vector3( 0.0f, -1.0f, 0.0f );
	positions[11] = Vector3( 0.0f, +1.0f, 0.0f );
	positions[12] = Vector3( 0.0f, +1.0f, 0.0f );
	positions[13] = Vector3( +arrow, +1.0f - 3.0f * arrow, +arrow );
	positions[14] = Vector3( 0.0f, +1.0f, 0.0f );
	positions[15] = Vector3( -arrow, +1.0f - 3.0f * arrow, +arrow );
	positions[16] = Vector3( 0.0f, +1.0f, 0.0f );
	positions[17] = Vector3( +arrow, +1.0f - 3.0f * arrow, -arrow );
	positions[18] = Vector3( 0.0f, +1.0f, 0.0f );
	positions[19] = Vector3( -arrow, +1.0f - 3.0f * arrow, -arrow );

	positions[20] = Vector3( 0.0f, 0.0f, -1.0f );
	positions[21] = Vector3( 0.0f, 0.0f, +1.0f );
	positions[22] = Vector3( 0.0f, 0.0f, +1.0f );
	positions[23] = Vector3( +arrow, +arrow, +1.0f - 3.0f * arrow );
	positions[24] = Vector3( 0.0f, 0.0f, +1.0f );
	positions[25] = Vector3( -arrow, +arrow, +1.0f - 3.0f * arrow );
	positions[26] = Vector3( 0.0f, 0.0f, +1.0f );
	positions[27] = Vector3( +arrow, -arrow, +1.0f - 3.0f * arrow );
	positions[28] = Vector3( 0.0f, 0.0f, +1.0f );
	positions[29] = Vector3( -arrow, -arrow, +1.0f - 3.0f * arrow );

	if ( color ) {
		for ( size_t i = 0; i < 10; i++ ) {
			colors[i] = FloatVector4( 1.0f, 0.0f, 0.0f, 1.0f );
			colors[i + 10] = FloatVector4( 0.0f, 1.0f, 0.0f, 1.0f );
			colors[i + 20] = FloatVector4( 0.0f, 0.0f, 1.0f, 1.0f );
		}
	}

	drawLines( positions, 30, colors );

	popModelViewMatrix();
}

static const float hkScale660 = 1.0 / 1.42875 * 10.0;
static const float hkScale2010 = 1.0 / 1.42875 * 100.0;

float bhkScale( const NifModel * nif )
{
	return (nif->getBSVersion() < 47) ? hkScale660 : hkScale2010;
}

float bhkInvScale( const NifModel * nif )
{
	return (nif->getBSVersion() < 47) ? 1.0 / hkScale660 : 1.0 / hkScale2010;
}

float bhkScaleMult( const NifModel * nif )
{
	return (nif->getBSVersion() < 47) ? 1.0 : 10.0;
}

Transform bhkBodyTrans( const NifModel * nif, const QModelIndex & index )
{
	Transform t;

	if ( nif->isNiBlock( index, "bhkRigidBodyT" ) ) {
		t.translation = Vector3( nif->get<Vector4>( index, "Translation" ) * bhkScale( nif ) );
		t.rotation.fromQuat( nif->get<Quat>( index, "Rotation" ) );
	}

	t.scale = bhkScale( nif );

	qint32 l = nif->getBlockNumber( index );

	while ( (l = nif->getParent( l )) >= 0 ) {
		QModelIndex iAV = nif->getBlockIndex( l, "NiAVObject" );

		if ( iAV.isValid() )
			t = Transform( nif, iAV ) * t;
	}

	return t;
}

QModelIndex bhkGetEntity( const NifModel * nif, const QModelIndex & index, const QString & name )
{
	auto iEntity = nif->getIndex( index, name );
	if ( !iEntity.isValid() ) {
		iEntity = nif->getIndex( nif->getIndex( index, "Constraint Info" ), name );
		if ( !iEntity.isValid() )
			return {};
	}

	return iEntity;
}

/*! The index whose children are a collision filter's Layer, Flags and Group.
 *
 *  There is usually no row called "Havok Filter" to find. nifxml.cpp lists
 *  HavokFilter as a MIXIN type, so a bare `<field name="Havok Filter"
 *  type="HavokFilter"/>` is flattened and its three rows become direct children
 *  of whatever declared it. The row survives in exactly one place —
 *  bhkRigidBodyCInfo550_660, used by Oblivion and Fallout 3 — because there the
 *  field carries since="10.1.0.0", and a mixin with a version condition is not
 *  flattened.
 *
 *  So `nif->getIndex( info, "Havok Filter" )` returns an INVALID index on every
 *  Skyrim, Fallout 4, Fallout 76 and Starfield file. Invalid parents fail
 *  silently in this model: getItem returns nullptr before any reportError, so
 *  NifItem::get gives back T() and NifItem::set returns false, and nothing
 *  reaches the Messages window. Eleven call sites read a layer of 0 or wrote
 *  nothing at all, in complete silence.
 *
 *  Same shape as bhkGetRBInfo below, which handles the mirror-image problem of a
 *  field that may sit either on the block or inside Rigid Body Info.
 */
QModelIndex bhkGetHavokFilter( const NifModel * nif, const QModelIndex & owner )
{
	if ( !nif || !owner.isValid() )
		return {};
	const QModelIndex nested = nif->getIndex( owner, "Havok Filter" );
	return nested.isValid() ? nested : owner;
}

/*! Write one HavokFilter field on a bhkWorldObject, covering BOTH stored copies.
 *
 *  A bhkRigidBody carries the filter twice: bhkWorldObject's own, flattened onto
 *  the block, and a copy inside Rigid Body Info. Writing only the Rigid Body Info
 *  copy — all bhkGetHavokFilter alone reaches, since the nested "Havok Filter"
 *  row does not exist on FO4 — leaves the two disagreeing, a state no Bethesda
 *  file is in. NifSkope's own collision colouring reads the block-level one
 *  (glnode.cpp), so the viewport keeps showing the OLD layer after such an edit.
 *
 *  Returns how many copies were written, so a caller can tell a no-such-field
 *  miss from a real write.
 */
int bhkSetFilterField( NifModel * nif, const QModelIndex & iBody, const QString & name, quint32 value )
{
	if ( !nif || !iBody.isValid() )
		return 0;
	int written = 0;
	const QModelIndex own = nif->getIndex( bhkGetHavokFilter( nif, iBody ), name );
	if ( own.isValid() && nif->set<quint32>( own, value ) )
		written++;
	const QModelIndex info = nif->getIndex( iBody, "Rigid Body Info" );
	if ( info.isValid() ) {
		const QModelIndex copy = nif->getIndex( bhkGetHavokFilter( nif, info ), name );
		if ( copy.isValid() && copy != own && nif->set<quint32>( copy, value ) )
			written++;
	}
	return written;
}

QModelIndex bhkGetRBInfo( const NifModel * nif, const QModelIndex & index, const QString & name )
{
	auto iInfo = nif->getIndex( index, name );
	if ( !iInfo.isValid() ) {
		iInfo = nif->getIndex( nif->getIndex( index, "Rigid Body Info" ), name );
		if ( !iInfo.isValid() )
			return {};
	}

	return iInfo;
}

static void sortAxes( int * axesOrder, FloatVector4 axesDots )
{
	// Retrieve position of X, Y, Z axes in sorted list
	axesOrder[0] = 0;
	axesOrder[1] = 1;
	axesOrder[2] = 2;
	if ( axesDots[1] > axesDots[2] ) {
		axesDots.shuffleValues( 0xD8 );		// 0, 2, 1, 3
		std::swap( axesOrder[1], axesOrder[2] );
	}
	if ( axesDots[0] > axesDots[1] ) {
		axesDots.shuffleValues( 0xE1 );		// 1, 0, 2, 3
		std::swap( axesOrder[0], axesOrder[1] );
	}
	if ( axesDots[1] > axesDots[2] ) {
		axesDots.shuffleValues( 0xD8 );		// 0, 2, 1, 3
		std::swap( axesOrder[1], axesOrder[2] );
	}
}

void Scene::drawAxesOverlay( const Vector3 & c, float axis, const Vector3 & axesDots )
{
	if ( selecting )
		return;

	int	axesOrder[3];
	sortAxes( axesOrder, FloatVector4( axesDots ) );

	pushAndMultModelViewMatrix( Transform( c, axis ) );

	FloatVector4 *	colors = nullptr;
	Vector3 *	positions = allocateVertexAttr( 30, &colors );

	float	arrow = 1.0f / 36.0f;

	for ( int i = 0; i < 3; i++ ) {
		Vector3 *	v = positions + ( i * 10 );
		FloatVector4	color( 0.0f, 0.0f, 1.0f, 1.0f );
		switch ( axesOrder[i] ) {
		case 0:
			// Render the X axis
			color = FloatVector4( 1.0f, 0.0f, 0.0f, 1.0f );
			v[0] = Vector3( 0.0f, 0.0f, 0.0f );
			v[1] = Vector3( 1.0f, 0.0f, 0.0f );
			v[2] = Vector3( 1.0f, 0.0f, 0.0f );
			v[3] = Vector3( 1.0f - 3.0f * arrow, +arrow, +arrow );
			v[4] = Vector3( 1.0f, 0.0f, 0.0f );
			v[5] = Vector3( 1.0f - 3.0f * arrow, -arrow, +arrow );
			v[6] = Vector3( 1.0f, 0.0f, 0.0f );
			v[7] = Vector3( 1.0f - 3.0f * arrow, +arrow, -arrow );
			v[8] = Vector3( 1.0f, 0.0f, 0.0f );
			v[9] = Vector3( 1.0f - 3.0f * arrow, -arrow, -arrow );
			break;
		case 1:
			// Render the Y axis
			color = FloatVector4( 0.0f, 1.0f, 0.0f, 1.0f );
			v[0] = Vector3( 0.0f, 0.0f, 0.0f );
			v[1] = Vector3( 0.0f, 1.0f, 0.0f );
			v[2] = Vector3( 0.0f, 1.0f, 0.0f );
			v[3] = Vector3( +arrow, 1.0f - 3.0f * arrow, +arrow );
			v[4] = Vector3( 0.0f, 1.0f, 0.0f );
			v[5] = Vector3( -arrow, 1.0f - 3.0f * arrow, +arrow );
			v[6] = Vector3( 0.0f, 1.0f, 0.0f );
			v[7] = Vector3( +arrow, 1.0f - 3.0f * arrow, -arrow );
			v[8] = Vector3( 0.0f, 1.0f, 0.0f );
			v[9] = Vector3( -arrow, 1.0f - 3.0f * arrow, -arrow );
			break;
		default:
			// Render the Z axis
			v[0] = Vector3( 0.0f, 0.0f, 0.0f );
			v[1] = Vector3( 0.0f, 0.0f, 1.0f );
			v[2] = Vector3( 0.0f, 0.0f, 1.0f );
			v[3] = Vector3( +arrow, +arrow, 1.0f - 3.0f * arrow );
			v[4] = Vector3( 0.0f, 0.0f, 1.0f );
			v[5] = Vector3( -arrow, +arrow, 1.0f - 3.0f * arrow );
			v[6] = Vector3( 0.0f, 0.0f, 1.0f );
			v[7] = Vector3( +arrow, -arrow, 1.0f - 3.0f * arrow );
			v[8] = Vector3( 0.0f, 0.0f, 1.0f );
			v[9] = Vector3( -arrow, -arrow, 1.0f - 3.0f * arrow );
			break;
		}
		for ( int j = 0; j < 10; j++ )
			colors[i * 10 + j] = color;
	}

	setGLLineWidth( GLView::Settings::lineWidthAxes );

	const bool prevXray = vkEdOvlXray;
	if ( vkEdOvlActive ) {
		vkEdOvlXray = true;
	} else {
		glDisable( GL_DEPTH_TEST );
	}
	drawLines( positions, 30, colors );
	if ( vkEdOvlActive ) {
		vkEdOvlXray = prevXray;
	} else {
		glDisable( GL_BLEND );
	}

	popModelViewMatrix();
}

void Scene::drawBox( const Vector3 & a, const Vector3 & b )
{
	static const Vector3	positions[16] = {
		// line strip
		Vector3( 0.0f, 0.0f, 0.0f ), Vector3( 1.0f, 0.0f, 0.0f ), Vector3( 1.0f, 1.0f, 0.0f ),
		Vector3( 0.0f, 1.0f, 0.0f ), Vector3( 0.0f, 0.0f, 0.0f ), Vector3( 0.0f, 0.0f, 1.0f ),
		Vector3( 1.0f, 0.0f, 1.0f ), Vector3( 1.0f, 1.0f, 1.0f ), Vector3( 0.0f, 1.0f, 1.0f ),
		Vector3( 0.0f, 0.0f, 1.0f ),
		// lines
		Vector3( 1.0f, 0.0f, 0.0f ), Vector3( 1.0f, 0.0f, 1.0f ),
		Vector3( 1.0f, 1.0f, 0.0f ), Vector3( 1.0f, 1.0f, 1.0f ),
		Vector3( 0.0f, 1.0f, 0.0f ), Vector3( 0.0f, 1.0f, 1.0f )
	};

	pushAndMultModelViewMatrix( Transform( a, b - a ) );
	drawLineStrip( positions, 10 );
	drawLines( &( positions[10] ), 6 );
	popModelViewMatrix();
}

void Scene::drawGrid( float s /* grid size / 2 */, int lines /* number of lines - 1 */, int sub /* # subdivisions */,
						FloatVector4 color, FloatVector4 axis1Color, FloatVector4 axis2Color,
						const Vector3 & center, float minorFade )
{
	if ( selecting )
		return;

	lines = std::max< int >( lines, 2 ) & ~1;
	sub = std::max< int >( sub, 1 );

	size_t	numVerts = ( size_t( lines ) + 1 ) * 4;
	FloatVector4 *	colors = nullptr;
	Vector3 *	positions = allocateVertexAttr( numVerts, &colors );
	// TEMP DIAGNOSTIC (WW_GRID_TRACE): why is the startup grid invisible?
	// Its own variable, like drawGrid's — see the note there.
	if ( wwEnvIsSet( "WW_GRID_TRACE" ) && !vkEdOvlActive && renderer ) {
		QFile f( QCoreApplication::applicationDirPath() + "/ww_perf_test.log" );
		if ( f.open( QIODevice::Append | QIODevice::Text ) ) {
			QTextStream ts( &f );
			GLint depthFunc = 0, drawFbo = 0, stencilTest = 0, scissor = 0;
			GLboolean depthTest = 0, blend = 0, depthMask = 0;
			GLboolean colorMask[4] = { 0, 0, 0, 0 };
			GLint viewportDims[4] = { 0, 0, 0, 0 };
			glGetIntegerv( GL_DEPTH_FUNC, &depthFunc );
			glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo );
			glGetIntegerv( GL_STENCIL_TEST, &stencilTest );
			glGetIntegerv( GL_SCISSOR_TEST, &scissor );
			glGetIntegerv( GL_VIEWPORT, viewportDims );
			depthTest = glIsEnabled( GL_DEPTH_TEST );
			blend = glIsEnabled( GL_BLEND );
			glGetBooleanv( GL_DEPTH_WRITEMASK, &depthMask );
			glGetBooleanv( GL_COLOR_WRITEMASK, colorMask );
			ts << "    [drawGrid helper: pos=" << ( positions != nullptr )
				<< " prog=" << ( useProgram( "lines.prog" ) != nullptr )
				<< " fbo=" << drawFbo
				<< " depthFunc=0x" << QString::number( depthFunc, 16 )
				<< " depthTest=" << int( depthTest ) << " depthMask=" << int( depthMask )
				<< " blend=" << int( blend ) << " stencil=" << stencilTest
				<< " scissor=" << scissor
				<< " colorMask=" << int( colorMask[0] ) << int( colorMask[1] )
					<< int( colorMask[2] ) << int( colorMask[3] )
				<< " vp=" << viewportDims[0] << "," << viewportDims[1] << ","
					<< viewportDims[2] << "," << viewportDims[3]
				<< "]\n";
		}
	}
	if ( !positions )
		return;

	float	scale1 = s * 2.0f / float( lines );
	Vector3 *	p = positions;
	FloatVector4 *	c = colors;
	for ( int i = 0; i <= lines; i++, p = p + 4, c = c + 4 ) {
		const float tx = float( i ) * scale1 - s + center[0];
		const float ty = float( i ) * scale1 - s + center[1];
		p[0] = Vector3( tx, center[1] - s, 0.0f );
		p[1] = Vector3( tx, center[1] + s, 0.0f );
		p[2] = Vector3( center[0] - s, ty, 0.0f );
		p[3] = Vector3( center[0] + s, ty, 0.0f );
		const float eps = scale1 * 0.01f;
		c[0] = c[1] = ( std::fabs( tx ) <= eps ? axis2Color : color );
		c[2] = c[3] = ( std::fabs( ty ) <= eps ? axis1Color : color );
	}
	setGLLineWidth( GLView::Settings::lineWidthGrid );
	drawLines( positions, numVerts, colors );

	minorFade = std::clamp( minorFade, 0.0f, 1.0f );
	numVerts = size_t( lines ) * size_t( sub - 1 ) * 4;
	if ( minorFade > 0.02f && ( positions = allocateVertexAttr( numVerts ) ) != nullptr ) {
		float	scale2 = s * 2.0f / float( lines * sub );
		p = positions;
		for ( int i = 0; i < lines; i++ ) {
			for ( int j = 1; j < sub; j++, p = p + 4 ) {
				const float tx = float( i * sub + j ) * scale2 - s + center[0];
				const float ty = float( i * sub + j ) * scale2 - s + center[1];
				p[0] = Vector3( tx, center[1] - s, 0.0f );
				p[1] = Vector3( tx, center[1] + s, 0.0f );
				p[2] = Vector3( center[0] - s, ty, 0.0f );
				p[3] = Vector3( center[0] + s, ty, 0.0f );
			}
		}
		FloatVector4 minorColor = color * 0.55f;
		minorColor[3] = color[3] * 0.65f * minorFade;
		setGLColor( minorColor );
		setGLLineWidth( GLView::Settings::lineWidthGrid * 0.5f );
		drawLines( positions, numVerts );
	}

	if ( !vkEdOvlActive )
		glDisable( GL_BLEND );
}

void Scene::drawCircle( const Vector3 & c, const Vector3 & n, float r, int sd )
{
	Vector3 x = Vector3::crossproduct( n, Vector3( n[1], n[2], n[0] ) );
	Vector3 y = Vector3::crossproduct( n, x );
	drawArc( c, x * r, y * r, -PI, +PI, sd );
}

void Scene::drawArc( const Vector3 & c, const Vector3 & x, const Vector3 & y, float an, float ax, int sd )
{
	if ( sd < 1 )
		return;
	Vector3 *	positions = allocateVertexAttr( size_t( sd ) + 1 );
	if ( !positions )
		return;

	Transform	t( c, 1.0f );
	float	m[9] = { x[0], y[0], 0.0f, x[1], y[1], 0.0f, x[2], y[2], 0.0f };
	t.rotation = Matrix( m );
	pushAndMultModelViewMatrix( t );

	for ( int j = 0; j <= sd; j++ ) {
		float f = ( ax - an ) * float(j) / float(sd) + an;
		positions[j] = Vector3( std::sin( f ), std::cos( f ), 0.0f );
	}

	drawLineStrip( positions, size_t( sd ) + 1 );
	popModelViewMatrix();
}

Matrix4 Scene::calculateTransform( const Vector3 & c, const Vector3 & n, float xyScale )
{
	FloatVector4	m[4];

	FloatVector4	normal = FloatVector4::convertVector3( &( n[0] ) );
	FloatVector4	n2 = normal * normal;
	float	tmp = ( n2[2] < ( n2[0] + n2[1] ) ? 0.0f : 1.0f );
	m[1] = normal.crossProduct3( FloatVector4( tmp, 0.0f, 1.0f - tmp, 0.0f ) ).normalize();
	m[0] = m[1].crossProduct3( normal ).normalize() * xyScale;
	m[1] *= xyScale;
	m[2] = normal;
	m[3] = FloatVector4::convertVector3( &( c[0] ) );
	m[3][3] = 1.0f;

	return Matrix4( &( m[0][0] ) );
}

void Scene::drawCone( const Vector3 & c, Vector3 n, float a, int sd )
{
	Vector3 *	positions = allocateVertexAttr( size_t( sd ) * 4 );
	if ( !positions )
		return;

	pushAndMultModelViewMatrix( calculateTransform( c, n * std::cos( a ), n.length() * std::sin( a ) ) );

	Vector3	p0( 1.0f, 0.0f, 1.0f );
	for ( int i = 0; i < sd; i++ ) {
		float	f = ( 2.0f * PI * float(i + 1) / float(sd) );
		Vector3	p1( std::cos( f ), std::sin( f ), 1.0f );
		positions[i * 4] = Vector3();
		positions[i * 4 + 1] = p0;
		positions[i * 4 + 2] = p0;
		positions[i * 4 + 3] = p1;
		p0 = p1;
	}

	drawLines( positions, size_t( sd ) * 4 );
	popModelViewMatrix();
}

void Scene::drawRagdollCone( const Vector3 & pivot, const Vector3 & twist, const Vector3 & plane,
								float coneAngle, float minPlaneAngle, float maxPlaneAngle, int sd )
{
	Vector3 *	positions = allocateVertexAttr( size_t( sd ) + 2 );
	if ( !positions )
		return;

	FloatVector4	m[4];
	m[2] = FloatVector4::convertVector3( &( twist[0] ) );	// z
	m[1] = FloatVector4::convertVector3( &( plane[0] ) );	// y
	m[0] = m[2].crossProduct3( m[1] ) * float( std::sin( coneAngle ) );	// x
	m[3] = FloatVector4::convertVector3( &( pivot[0] ) );	// translation
	m[3][3] = 1.0f;
	pushAndMultModelViewMatrix( Matrix4( &( m[0][0] ) ) );

	positions[0] = Vector3();
	for ( int i = 0; i <= sd; i++ ) {
		float	f = ( 2.0f * PI * float(i) / float(sd) );
		float	x = std::sin( f );
		float	y = std::sin( f <= PI / 2 || f >= 3 * PI / 2 ? maxPlaneAngle : -minPlaneAngle ) * std::cos( f );
		positions[i + 1] = Vector3( x, y, 1.0f );
	}

	drawTriangles( positions, size_t( sd ) + 2, nullptr, true, GL_TRIANGLE_FAN );
	popModelViewMatrix();
}

void Scene::drawSpring( const Vector3 & a, const Vector3 & b, float stiffness, int sd, [[maybe_unused]] bool solid )
{
	// draw a spring with stiffness turns (TODO: implement solid mode)
	int	m = int( stiffness * sd );
	if ( sd < 1 || m < 1 )
		return;
	size_t	numVerts = size_t( m ) + 3;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return;

	pushAndMultModelViewMatrix( calculateTransform( a, b - a, ( b - a ).length() / 5.0f ) );

	positions[0] = Vector3();
	for ( int i = 0; i <= m; i++ ) {
		float f = 2.0f * PI * float( i ) / float( sd );
		positions[i + 1] = Vector3( std::cos( f ), std::sin( f ), float( i ) / float( m ) );
	}
	positions[m + 2] = Vector3( 0.0f, 0.0f, 1.0f );

	drawLineStrip( positions, numVerts );
	popModelViewMatrix();
}

void Scene::drawRail( const Vector3 & a, const Vector3 & b )
{
	/* offset between beginning and end points */
	Vector3 off = b - a;

	/* direction vector of "rail track width", in xy-plane */
	Vector3 x = Vector3( -off[1], off[0], 0 );

	if ( x.length() < 0.0001f ) {
		x[0] = 1.0f;
	}

	x.normalize();

	int	len = std::min< int >( std::max< int >( int( off.length() ), 1 ), 32000 );
	size_t	numVerts = size_t( len + 1 ) * 2 + 4;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return;

	Transform	t( a, 1.0f );
	t.rotation( 0, 0 ) = x[0];
	t.rotation( 0, 2 ) = off[0];
	t.rotation( 1, 0 ) = x[1];
	t.rotation( 1, 2 ) = off[1];
	t.rotation( 2, 0 ) = x[2];
	t.rotation( 2, 2 ) = off[2];
	pushAndMultModelViewMatrix( t );

	positions[0] = Vector3( 0.0f, 0.0f, 0.0f );
	positions[1] = Vector3( 0.0f, 0.0f, 1.0f );
	drawPoints( positions, 2 );

	/* draw the rail */
	positions[0] = Vector3( 1.0f, 0.0f, 0.0f );
	positions[1] = Vector3( 1.0f, 0.0f, 1.0f );
	positions[2] = Vector3( -1.0f, 0.0f, 0.0f );
	positions[3] = Vector3( -1.0f, 0.0f, 1.0f );

	/* draw the logs */
	for ( int i = 0; i <= len; i++ ) {
		float rel_off = ( 1.0f * i ) / len;
		positions[i * 2 + 4] = Vector3( 1.3f, 0.0f, rel_off );
		positions[i * 2 + 5] = Vector3( -1.3f, 0.0f, rel_off );
	}

	drawLines( positions, numVerts );
	popModelViewMatrix();
}

void Scene::drawSolidArc( const Vector3 & c, const Vector3 & n, const Vector3 & x, const Vector3 & y,
							float an, float ax, float r, int sd )
{
	if ( sd < 1 )
		return;
	size_t	numVerts = ( size_t( sd ) + 1 ) * 2;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return;

	FloatVector4	m[4];
	m[0] = FloatVector4( x ) * r;
	m[1] = FloatVector4( y ) * r;
	m[2] = FloatVector4( n );
	m[3] = FloatVector4( c ).blendValues( FloatVector4( 1.0f ), 0x08 );
	pushAndMultModelViewMatrix( Matrix4( &(m[0][0]) ) );

	bool cull = false;
	if ( !vkEdOvlActive ) {
		cull = glIsEnabled( GL_CULL_FACE );
		glDisable( GL_CULL_FACE );
	}

	for ( int j = 0; j <= sd; j++ ) {
		float f = ( ax - an ) * float(j) / float(sd) + an;

		positions[j * 2] = Vector3( std::sin( f ), std::cos( f ), 1.0f );
		positions[j * 2 + 1] = Vector3( std::sin( f ), std::cos( f ), -1.0f );
	}

	drawTriangles( positions, numVerts, nullptr, true, GL_TRIANGLE_STRIP );
	popModelViewMatrix();

	if ( !vkEdOvlActive && cull )
		glEnable( GL_CULL_FACE );
}

void Scene::drawSphereSimple( const Vector3 & c, float r, int sd, int s2 )
{
	s2 = std::max< int >( s2, 2 );
	int	n = s2 * 2;
	sd = std::max< int >( sd, n );
	n = ( sd + n - 1 ) / n;
	sd = n * ( s2 * 2 );

	Vector3 *	positions = allocateVertexAttr( size_t(sd) * ( size_t(s2) * 2 - 1 ) + 1 );
	if ( !positions )
		return;

	positions[0] = Vector3( 0.0f, 0.0f, -1.0f );
	Vector3 *	p = positions + 1;
	double	r1 = 2.0 * PI / double( sd );
	double	r2 = PI / double( s2 );
	double	r1x = std::cos( r1 );
	double	r1y = std::sin( r1 );
	double	r2x = std::cos( r2 );
	double	r2y = std::sin( r2 );
	double	a1x = 0.0;
	double	a1z = -1.0;
	double	a2x = 1.0;
	double	a2y = 0.0;
	for ( int i = 0; i < s2; i++ ) {
		for ( int j = 0; j++ < sd; ) {
			double	tmp = a1x * r1x - a1z * r1y;
			a1z = a1x * r1y + a1z * r1x;
			a1x = tmp;
			double	a3x = a1x * a2x;
			double	a3y = a1x * a2y;
			*p = Vector3( float( a3x ), float( a3y ), float( a1z ) );
			p++;

			if ( i == 0 && j < ( sd >> 1 ) && ( j % n ) == 0 ) {
				for ( int l = 0; l < sd; l++ ) {
					tmp = a3x * r1x - a3y * r1y;
					a3y = a3x * r1y + a3y * r1x;
					a3x = tmp;
					*p = Vector3( float( a3x ), float( a3y ), float( a1z ) );
					p++;
				}
			}
		}

		double	tmp = a2x * r2x - a2y * r2y;
		a2y = a2x * r2y + a2y * r2x;
		a2x = tmp;
	}

	pushAndMultModelViewMatrix( Transform( c, r ) );
	drawLineStrip( positions, size_t( p - positions ) );
	popModelViewMatrix();
}

void Scene::drawSphere( const Vector3 & c, float r, int sd )
{
	if ( sd < 1 )
		return;
	size_t	numVerts = size_t( sd ) * ( size_t( sd ) * 2 + 1 ) * 12;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return;

	pushAndMultModelViewMatrix( Transform( c, r ) );

	Vector3 *	p = positions;
	for ( int j = -sd; j <= sd; j++ ) {
		float f = PI * float(j) / float(sd);
		Vector3 cj( 0.0f, 0.0f, std::cos( f ) );
		float rj = std::sin( f );

		Vector3 p0 = Vector3( 0.0f, rj, 0.0f ) + cj;
		for ( int i = 0; i < sd * 2; p = p + 2 ) {
			i++;
			Vector3 p1 = Vector3( std::sin( PI / sd * i ), std::cos( PI / sd * i ), 0.0f ) * rj + cj;
			p[0] = p0;
			p[1] = p1;
			p0 = p1;
		}
	}

	for ( int j = -sd; j <= sd; j++ ) {
		float f = PI * float(j) / float(sd);
		Vector3 cj( 0.0f, std::cos( f ), 0.0f );
		float rj = std::sin( f );

		Vector3 p0 = Vector3( 0.0f, 0.0f, rj ) + cj;
		for ( int i = 0; i < sd * 2; p = p + 2 ) {
			i++;
			Vector3 p1 = Vector3( std::sin( PI / sd * i ), 0.0f, std::cos( PI / sd * i ) ) * rj + cj;
			p[0] = p0;
			p[1] = p1;
			p0 = p1;
		}
	}

	for ( int j = -sd; j <= sd; j++ ) {
		float f = PI * float(j) / float(sd);
		Vector3 cj( std::cos( f ), 0.0f, 0.0f );
		float rj = std::sin( f );

		Vector3 p0 = Vector3( 0.0f, 0.0f, rj ) + cj;
		for ( int i = 0; i < sd * 2; p = p + 2 ) {
			i++;
			Vector3 p1 = Vector3( 0.0f, std::sin( PI / sd * i ), std::cos( PI / sd * i ) ) * rj + cj;
			p[0] = p0;
			p[1] = p1;
			p0 = p1;
		}
	}

	drawLines( positions, numVerts );
	popModelViewMatrix();
}

void Scene::drawCapsule( const Vector3 & a, const Vector3 & b, float r, int sd )
{
	if ( !drawCylinder( a, b, r, sd ) )
		return;

	int	s2 = std::max< int >( ( sd + 1 ) & ~1, 2 );
	sd = std::max< int >( sd * 2, 4 );
	size_t	numVerts = size_t( sd ) * size_t( s2 - 1 ) * 2;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return;

	Vector3 *	p = positions;
	float	prvX = 1.0f;
	float	prvY = 0.0f;
	for ( int i = 0; i < sd; i++ ) {
		float	x = std::cos( PI * 2.0f * ( float( i + 1 ) / float( sd ) ) );
		float	y = std::sin( PI * 2.0f * ( float( i + 1 ) / float( sd ) ) );
		float	prvZ = 1.0f;
		float	prvW = 0.0f;
		for ( int j = 0; true; j++, p = p + 2 ) {
			float	z = std::cos( PI * ( float( j + 1 ) / float( s2 ) ) );
			float	w = std::sqrt( std::max( 1.0f - z * z, 0.0f ) );
			p[0] = Vector3( prvX * prvW, prvY * prvW, prvZ );
			p[1] = Vector3( prvX * w, prvY * w, z );
			p = p + 2;
			if ( ( j + 1 ) >= ( s2 >> 1 ) )
				break;
			p[0] = Vector3( prvX * w, prvY * w, z );
			p[1] = Vector3( x * w, y * w, z );
			prvZ = z;
			prvW = w;
		}
		prvX = x;
		prvY = y;
	}

	Vector3	d = b - a;
	d = ( d / d.length() ) * r;

	pushAndMultModelViewMatrix( calculateTransform( a, d * -1.0f, r ) );
	drawLines( positions, numVerts );
	popModelViewMatrix();

	pushAndMultModelViewMatrix( calculateTransform( b, d, r ) );
	drawLines( positions, numVerts );
	popModelViewMatrix();
}

bool Scene::drawCylinder( const Vector3 & a, const Vector3 & b, float r, int sd )
{
	Vector3	d = b - a;

	float	l = d.length();
	if ( l < 0.001f ) {
		drawSphere( a, r );
		return false;
	}

	sd = std::max< int >( sd * 2, 4 );
	size_t	numVerts = size_t( sd ) * 8;
	Vector3 *	positions = allocateVertexAttr( numVerts );
	if ( !positions )
		return true;

	pushAndMultModelViewMatrix( calculateTransform( a, d, r ) );

	Vector3 *	p = positions;
	float	prvX = 1.0f;
	float	prvY = 0.0f;
	for ( int i = 0; i < sd; i++, p = p + 8 ) {
		float	x = std::cos( PI * 2.0f * ( float( i + 1 ) / float( sd ) ) );
		float	y = std::sin( PI * 2.0f * ( float( i + 1 ) / float( sd ) ) );
		p[0] = Vector3( prvX, prvY, 0.0f );
		p[1] = Vector3( x, y, 0.0f );
		p[2] = Vector3( prvX, prvY, 0.5f );
		p[3] = Vector3( x, y, 0.5f );
		p[4] = Vector3( prvX, prvY, 1.0f );
		p[5] = Vector3( x, y, 1.0f );
		p[6] = Vector3( prvX, prvY, 0.0f );
		p[7] = Vector3( prvX, prvY, 1.0f );
		prvX = x;
		prvY = y;
	}

	drawLines( positions, numVerts );
	popModelViewMatrix();

	return true;
}

void Scene::drawDashLine( const Vector3 & a, const Vector3 & b, int sd )
{
	sd = ( sd + 1 ) & ~1;
	if ( sd < 2 )
		return;
	Vector3 *	positions = allocateVertexAttr( size_t( sd ) );
	if ( !positions )
		return;

	float	d = 1.0f / float( sd - 1 );
	for ( int c = 0; c < sd; c++ )
		positions[c] = Vector3( FloatVector4( d * float( c ) ) );

	pushAndMultModelViewMatrix( Transform( a, b - a ) );
	drawLines( positions, size_t( sd ) );
	popModelViewMatrix();
}

//! Find the dot product of two vectors
static float dotproduct( const Vector3 & v1, const Vector3 & v2 )
{
	return v1[0] * v2[0] + v1[1] * v2[1] + v1[2] * v2[2];
}
//! Find the cross product of two vectors
static Vector3 crossproduct( const Vector3 & a, const Vector3 & b )
{
	return Vector3( a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] );
}

//! Generate triangles for convex hull
static QVector<Vector3> generateTris( const NifModel * nif, const QModelIndex & iShape, float scale )
{
	QVector<Vector4> vertices = nif->getArray<Vector4>( iShape, "Vertices" );
	//QVector<Vector4> normals = nif->getArray<Vector4>( iShape, "Normals" );

	if ( vertices.isEmpty() )
		return QVector<Vector3>();

	Vector3 A, B, C, N, V;
	float D;
	int L, prev, eps;
	bool good;

	L = vertices.count();
	QVector<Vector3> P( L );
	QVector<Vector3> tris;

	// Convert Vector4 to Vector3
	for ( int v = 0; v < L; v++ ) {
		P[v] = Vector3( vertices[v] );
	}

	for ( int i = 0; i < L - 2; i++ ) {
		A = P[i];

		for ( int j = i + 1; j < L - 1; j++ ) {
			B = P[j];

			for ( int k = j + 1; k < L; k++ ) {
				C = P[k];

				prev = 0;
				good = true;

				N = crossproduct( (B - A), (C - A) );

				for ( int p = 0; p < L; p++ ) {
					V = P[p];

					if ( (V == A) || (V == B) || (V == C) ) continue;

					D = dotproduct( (V - A), N );

					if ( D == 0 ) continue;

					eps = (D > 0) ? 1 : -1;

					if ( eps + prev == 0 ) {
						good = false;
						continue;
					}

					prev = eps;
				}

				if ( good ) {
					// Append ABC
					tris << (A*scale) << (B*scale) << (C*scale);
				}
			}
		}
	}

	return tris;
}

void Scene::drawConvexHull( const NifModel * nif, const QModelIndex & iShape, float scale, bool solid )
{
	static QMap<QModelIndex, QVector<Vector3>> shapes;
	QVector<Vector3> shape;

	shape = shapes[iShape];

	if ( shape.empty() ) {
		shape = generateTris( nif, iShape, scale );
		shapes[iShape] = shape;
	}

	if ( !vkEdOvlActive ) {
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		glDisable( GL_CULL_FACE );
	}

	drawTriangles( shape.constData(), size_t( shape.size() ), nullptr, solid );

	if ( !vkEdOvlActive )
		glEnable( GL_CULL_FACE );
}

void Scene::drawNiTSS( const NifModel * nif, const QModelIndex & iShape, bool solid )
{
	if ( !vkEdOvlActive ) {
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		glDisable( GL_CULL_FACE );
		glEnable( GL_PRIMITIVE_RESTART );
		renderer->fn->glPrimitiveRestartIndex( 0xFFFF );
	}

	QModelIndex iStrips = nif->getIndex( iShape, "Strips Data" );
	for ( int r = 0; r < nif->rowCount( iStrips ); r++ ) {
		QModelIndex iStripData = nif->getBlockIndex( nif->getLink( nif->getIndex( iStrips, r ) ), "NiTriStripsData" );
		if ( !iStripData.isValid() )
			continue;
		QModelIndex iPoints = nif->getIndex( iStripData, "Points" );
		int numStrips;
		if ( !iPoints.isValid() || ( numStrips = nif->rowCount( iPoints ) ) < 1 )
			continue;

		QVector<Vector3> verts = nif->getArray<Vector3>( iStripData, "Vertices" );
		qsizetype numVerts = std::min< qsizetype >( verts.size(), 65535 );
		if ( numVerts < 1 )
			continue;

		qsizetype numPoints = 0;
		for ( int s = 0; s < numStrips; s++ ) {
			if ( QModelIndex i = nif->getIndex( iPoints, s ); i.isValid() )
				numPoints += qsizetype( nif->rowCount( i ) ) + 1;
		}
		if ( numPoints < 2 )
			continue;
		numPoints--;

		QVector<quint16> points( numPoints );
		quint16 * p = points.data();
		qsizetype k = 0;
		for ( int s = 0; s < numStrips; s++ ) {
			// draw the strips like they appear in the tescs
			// (use the unstitch strips spell to avoid the spider web effect)
			QModelIndex iStrip = nif->getIndex( iPoints, s );
			const NifItem * i;
			int stripLen;
			if ( !iStrip.isValid() || ( i = nif->getItem( iStrip ) ) == nullptr
				|| ( stripLen = nif->rowCount( iStrip ) ) < 1 ) {
				continue;
			}
			if ( k > 0 ) {
				p[k] = 0xFFFF;
				k++;
			}
			for ( int j = 0; j < stripLen && k < numPoints; j++, k++ ) {
				quint16 v = nif->get<quint16>( i, j );
				if ( qsizetype( v ) >= numVerts )
					v = 0;
				p[k] = v;
			}
		}

		if ( k > 0 ) {
			drawTriangles( verts.constData(), size_t( numVerts ), nullptr, solid,
							GL_TRIANGLE_STRIP, size_t( k ), GL_UNSIGNED_SHORT, p );
		}
	}

	if ( !vkEdOvlActive ) {
		glDisable( GL_PRIMITIVE_RESTART );
		glEnable( GL_CULL_FACE );
	}
}

void Scene::drawCMS( const NifModel * nif, const QModelIndex & iShape, bool solid )
{
	QModelIndex iData = nif->getBlockIndex( nif->getLink( iShape, "Data" ) );
	if ( !iData.isValid() )
		return;

	if ( !vkEdOvlActive ) {
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		glDisable( GL_CULL_FACE );
	}

	QModelIndex iBigVerts = nif->getIndex( iData, "Big Verts" );
	QModelIndex iBigTris = nif->getIndex( iData, "Big Tris" );
	QModelIndex iChunkTrans = nif->getIndex( iData, "Chunk Transforms" );

	qsizetype	numVerts = 0;
	Vector3 *	positions = nullptr;
	if ( nif->rowCount( iBigVerts ) > 0 ) {
		QVector<Vector4> verts = nif->getArray<Vector4>( iBigVerts );
		numVerts = std::min< qsizetype >( verts.size(), 65536 );
		positions = allocateVertexAttr( size_t( numVerts ) );
		if ( positions ) {
			for ( qsizetype i = 0; i < numVerts; i++ )
				FloatVector4( verts.at( i ) ).convertToVector3( &( positions[i][0] ) );
		}
	}
	int numTriangles = nif->rowCount( iBigTris );
	if ( numVerts >= 2 && numTriangles > 0 && positions ) {
		QVector<Triangle> triangles( numTriangles );
		for ( int i = 0; i < numTriangles; i++ ) {
#if 0
			triangles[i] = nif->get<Triangle>( nif->getIndex( iBigTris, i ), "Triangle" );
#else
			// assume that "Triangle" is in the first row of bhkCMSBigTri
			triangles[i] = nif->get<Triangle>( nif->getIndex( nif->getIndex( iBigTris, i ), 0 ) );
#endif
		}

		drawTriangles( positions, size_t( numVerts ), nullptr, solid,
						GL_TRIANGLES, size_t( numTriangles ) * 3, GL_UNSIGNED_SHORT, triangles.constData() );
	}

	QModelIndex iChunkArr = nif->getIndex( iData, "Chunks" );
	for ( int r = 0; r < nif->rowCount( iChunkArr ); r++ ) {
		auto iChunk = nif->index(r, 0, iChunkArr);
		Vector4 chunkOrigin = nif->get<Vector4>( iChunk, "Offset" );

		quint32 transformIndex = nif->get<quint32>( iChunk, "Transform Index" );
		QModelIndex chunkTransform = nif->getIndex( iChunkTrans, transformIndex );
		Vector4 chunkTranslation = nif->get<Vector4>( nif->getIndex( chunkTransform, 0 ) ) + chunkOrigin;
		Quat chunkRotation = nif->get<Quat>( nif->getIndex( chunkTransform, 1 ) );

#if 0
		quint32 numOffsets = nif->get<quint32>( iChunk, "Num Vertices" ) / 3;
		quint32 numIndices = nif->get<quint32>( iChunk, "Num Indices" );
		quint32 numStrips = nif->get<quint32>( iChunk, "Num Strip Lengths" );
#endif
		QVector<Vector3> vertices = nif->getArray<Vector3>( iChunk, "Vertices" );
		QVector<quint16> indices = nif->getArray<quint16>( iChunk, "Indices" );
		QVector<quint16> strips = nif->getArray<quint16>( iChunk, "Strip Lengths" );

		if ( vertices.size() < 2 || indices.size() < 3 )
			continue;

		Transform trans;
		trans.rotation.fromQuat( chunkRotation );

		pushAndMultModelViewMatrix( trans.toMatrix4() * Transform( Vector3( chunkTranslation ), 0.001f ) );
		// load data without rendering the mesh
		if ( !vkEdOvlActive || selecting ) {
			drawTriangles( vertices.constData(), size_t( vertices.size() ), nullptr, solid,
							0, size_t( indices.size() ), GL_UNSIGNED_SHORT, indices.constData() );
		}

		// Stripped tris
		qsizetype	offset = 0;
		for ( qsizetype s = 0; s < strips.size(); s++ ) {

			qsizetype	numIndices = strips[s];
			if ( ( offset + numIndices ) > indices.size() )
				numIndices = indices.size() - offset;
			if ( numIndices < 3 )
				continue;

			if ( vkEdOvlActive && !selecting ) {
				drawTriangles( vertices.constData(), size_t( vertices.size() ), nullptr, solid,
								GL_TRIANGLE_STRIP, size_t( numIndices ), GL_UNSIGNED_SHORT,
								indices.constData() + offset );
			} else {
				renderer->fn->glDrawElements( GL_TRIANGLE_STRIP, GLsizei( numIndices ),
												GL_UNSIGNED_SHORT, (void *) ( offset * 2 ) );
			}

			offset += numIndices;
		}

		// Non-stripped tris
		if ( ( offset + 3 ) <= indices.size() ) {
			qsizetype	numTriangles = ( indices.size() - offset ) / 3;

			if ( vkEdOvlActive && !selecting ) {
				drawTriangles( vertices.constData(), size_t( vertices.size() ), nullptr, solid,
								GL_TRIANGLES, size_t( numTriangles * 3 ), GL_UNSIGNED_SHORT,
								indices.constData() + offset );
			} else {
				renderer->fn->glDrawElements( GL_TRIANGLES, GLsizei( numTriangles * 3 ),
												GL_UNSIGNED_SHORT, (void *) ( offset * 2 ) );
			}
		}

		popModelViewMatrix();
	}

	if ( !vkEdOvlActive )
		glEnable( GL_CULL_FACE );
}

// Renders text using the font initialized in the primary view class
void Scene::renderText( [[maybe_unused]] const Vector3 & c, [[maybe_unused]] const QString & str )
{
	// TODO: implement this function
}

NifSkopeOpenGLContext::Program * Scene::setupProgram( std::string_view name, unsigned int elementMode )
{
	NifSkopeOpenGLContext *	context = renderer;
	if ( !context ) [[unlikely]]
		return nullptr;
	auto	prog = context->getCurrentProgram();
	if ( !( ( prog && prog->name == name ) || ( prog = context->useProgram( name ) ) != nullptr ) )
		return nullptr;

	prog->uni4f( "vertexColorOverride", FloatVector4( 1.0e-15f ).maxValues( currentGLColor ) );
	prog->uni4m( "modelViewMatrix", *currentModelViewMatrix );

	if ( elementMode == GL_LINES || elementMode == GL_LINE_STRIP || elementMode == GL_LINE_LOOP ) {
		prog->uni1f( "lineWidth", currentGLLineWidth );
	} else {
		prog->uni1i( "selectionParam", -1 );
		if ( elementMode == GL_POINTS ) {
			float	pointSize = currentGLPointSize;
			if ( selecting ) {
				prog->uni1i( "selectionFlags", ( isSelModeVertex() ? 0x0003 : 0x0002 ) );
			} else {
				pointSize += 0.5f;
				prog->uni1i( "selectionFlags", ( roundFloat( std::min( pointSize * 8.0f, 255.0f ) ) << 8 ) | 0x0002 );
			}
			glPointSize( pointSize );
		} else if ( name == "wireframe.prog" ) {
			prog->uni3m( "normalMatrix", Matrix() );
			prog->uni1f( "lineWidth", currentGLLineWidth );
		} else {
			prog->uni1i( "selectionFlags", 0 );
		}
	}

	if ( selecting ) {
		glDisable( GL_BLEND );
	} else {
		glEnable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );
	}

	return prog;
}
