#include "lodcdlod.h"

#include <algorithm>
#include <cmath>

std::vector<FsLod::CdlodRingDesc> lodCdlodBuildRings( const LodCdlodConfig & cfg )
{
	std::vector<FsLod::CdlodRingDesc> rings;
	const int n = std::clamp( cfg.ringCount, 1, 12 );
	const int dim = std::max( 5, ( cfg.gridDim % 2 == 0 ) ? ( cfg.gridDim + 1 ) : cfg.gridDim );
	rings.reserve( size_t( n ) );
	for ( int r = 0; r < n; r++ ) {
		FsLod::CdlodRingDesc d{};
		d.ringIndex = quint32( r );
		d.gridDim = quint32( dim );
		d.worldSpacing = cfg.baseSpacingFo4 * float( 1u << r );
		d.halfExtent = 0.5f * float( dim - 1 ) * d.worldSpacing;
		d.morphStart = d.halfExtent * std::clamp( cfg.morphStartRatio, 0.1f, 0.9f );
		d.morphEnd = d.halfExtent * std::clamp( cfg.morphEndRatio, cfg.morphStartRatio + 0.05f, 1.0f );
		d.flags = 0u;
		d.reserved = 0u;
		rings.push_back( d );
	}
	return rings;
}

float lodCdlodMorphFactor( const FsLod::CdlodRingDesc & ring, float dist )
{
	if ( ring.morphEnd <= ring.morphStart )
		return 0.0f;
	return std::clamp( ( dist - ring.morphStart ) / ( ring.morphEnd - ring.morphStart ), 0.0f, 1.0f );
}

void lodCdlodMorphGridVertex( int gx, int gy, float ringOriginX, float ringOriginY,
	float spacing, float morphFactor, float & outX, float & outY )
{
	const float m = std::clamp( morphFactor, 0.0f, 1.0f );
	// Odd grid indices shift by -spacing * m onto their even parent grid line
	// -> at m == 1.0 every odd vertex coincides exactly with the coarser ring's even vertex (0 T-junction cracks!)
	const float fx = float( gx ) - float( gx & 1 ) * m;
	const float fy = float( gy ) - float( gy & 1 ) * m;
	outX = ringOriginX + fx * spacing;
	outY = ringOriginY + fy * spacing;
}

int lodCdlodRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	const auto rings = lodCdlodBuildRings();
	check( rings.size() == 7 && rings[0].worldSpacing == 128.0f && rings[6].halfExtent >= 260000.0f,
		"lodCdlodBuildRings spans 128 u -> >260,000 u horizon in 7 concentric rings" );

	// Verify analytical morph factor monotonicity
	const float m0 = lodCdlodMorphFactor( rings[0], rings[0].morphStart );
	const float mMid = lodCdlodMorphFactor( rings[0], 0.5f * ( rings[0].morphStart + rings[0].morphEnd ) );
	const float m1 = lodCdlodMorphFactor( rings[0], rings[0].morphEnd );
	check( m0 == 0.0f && std::fabs( mMid - 0.5f ) < 1e-5f && m1 == 1.0f,
		"lodCdlodMorphFactor linear [0..1] across [morphStart, morphEnd]" );

	// Verify exact crack-free snap: at morphFactor == 1.0, odd vertex (3, 5) snaps onto exact even vertex (2, 4)
	float ex = 0, ey = 0, ox = 0, oy = 0;
	lodCdlodMorphGridVertex( 2, 4, 0.0f, 0.0f, 128.0f, 1.0f, ex, ey );
	lodCdlodMorphGridVertex( 3, 5, 0.0f, 0.0f, 128.0f, 1.0f, ox, oy );
	check( std::fabs( ox - ex ) < 1e-5f && std::fabs( oy - ey ) < 1e-5f,
		"lodCdlodMorphGridVertex crack-free odd->even snap at morphFactor=1.0" );

	return fails;
}
