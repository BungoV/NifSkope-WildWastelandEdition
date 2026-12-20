#include "lodpolish.h"
#include "lodofile.h"
#include "lodvfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

inline float smoothstep01( float t )
{
	t = std::clamp( t, 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

inline float sampleTerrainBilinear( const std::vector<float> & heightsNorthUp, int gridW, int gridH,
	float originX, float originY, float spacing, float wx, float wy )
{
	const float gx = std::clamp( ( wx - originX ) / spacing, 0.0f, float( gridW - 1 ) );
	const float gySouth = std::clamp( ( wy - originY ) / spacing, 0.0f, float( gridH - 1 ) );
	const float gy = float( gridH - 1 ) - gySouth;
	const int x0 = std::min( int( std::floor( gx ) ), gridW - 1 );
	const int y0 = std::min( int( std::floor( gy ) ), gridH - 1 );
	const int x1 = std::min( x0 + 1, gridW - 1 );
	const int y1 = std::min( y0 + 1, gridH - 1 );
	const float fx = gx - float( x0 );
	const float fy = gy - float( y0 );

	const float h00 = heightsNorthUp[size_t( y0 ) * size_t( gridW ) + size_t( x0 )];
	const float h10 = heightsNorthUp[size_t( y0 ) * size_t( gridW ) + size_t( x1 )];
	const float h01 = heightsNorthUp[size_t( y1 ) * size_t( gridW ) + size_t( x0 )];
	const float h11 = heightsNorthUp[size_t( y1 ) * size_t( gridW ) + size_t( x1 )];
	const float hx0 = h00 + ( h10 - h00 ) * fx;
	const float hx1 = h01 + ( h11 - h01 ) * fx;
	return hx0 + ( hx1 - hx0 ) * fy;
}

inline float luma709( float r, float g, float b )
{
	return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

} // namespace

LodTerrainConformStats lodComputeTerrainConformDeltas(
	const std::vector<float> & worldPosXyz,
	const std::vector<float> & heightsNorthUp, int gridW, int gridH,
	float originX, float originY, float sampleSpacingFo4,
	float blendHeightFo4, float maxSnapFo4,
	std::vector<float> & outDeltaZ )
{
	LodTerrainConformStats st{};
	const int nVerts = int( worldPosXyz.size() / 3u );
	outDeltaZ.assign( size_t( nVerts ), 0.0f );
	if ( nVerts <= 0 || gridW < 2 || gridH < 2 || int( heightsNorthUp.size() ) < gridW * gridH
		|| sampleSpacingFo4 <= 0.0f || maxSnapFo4 <= 0.0f )
		return st;

	float minZ = std::numeric_limits<float>::max();
	for ( int i = 0; i < nVerts; i++ )
		minZ = std::min( minZ, worldPosXyz[size_t( i ) * 3u + 2u] );

	const float invBlend = ( blendHeightFo4 > 1e-4f ) ? ( 1.0f / blendHeightFo4 ) : 0.0f;
	double sumAbs = 0.0;
	for ( int i = 0; i < nVerts; i++ ) {
		const float wx = worldPosXyz[size_t( i ) * 3u + 0u];
		const float wy = worldPosXyz[size_t( i ) * 3u + 1u];
		const float wz = worldPosXyz[size_t( i ) * 3u + 2u];
		const float hAboveBase = wz - minZ;
		const float weight = ( invBlend > 0.0f ) ? ( 1.0f - smoothstep01( hAboveBase * invBlend ) ) : 1.0f;
		if ( weight <= 1e-5f )
			continue;

		const float tz = sampleTerrainBilinear( heightsNorthUp, gridW, gridH, originX, originY, sampleSpacingFo4, wx, wy );
		const float rawDz = std::clamp( tz - wz, -maxSnapFo4, maxSnapFo4 );
		const float dz = rawDz * weight;
		outDeltaZ[size_t( i )] = dz;
		const float adz = std::fabs( dz );
		if ( adz > 1e-4f )
			st.verticesConformed++;
		st.maxAbsDelta = std::max( st.maxAbsDelta, adz );
		sumAbs += double( adz );
	}
	st.verticesProcessed = nVerts;
	st.meanAbsDelta = ( nVerts > 0 ) ? float( sumAbs / double( nVerts ) ) : 0.0f;
	return st;
}

LodGeomorphStats lodBuildCollapseGeomorph( const LodoLibrary & lib,
	std::vector<LodGeomorphDelta> & outDeltas )
{
	LodGeomorphStats st{};
	const size_t nVerts = lib.vertices.size();
	outDeltas.assign( nVerts, LodGeomorphDelta{} );
	st.totalVertices = quint32( nVerts );
	if ( nVerts == 0 || lib.clusters.empty() || lib.clusterLods.size() != lib.clusters.size() )
		return st;

	// Pre-decode mesh-local positions once for fast nearest-parent lookup
	std::vector<float> posX( nVerts, 0.0f ), posY( nVerts, 0.0f ), posZ( nVerts, 0.0f );
	for ( const LodoCluster & c : lib.clusters ) {
		if ( c.meshId >= lib.meshes.size() )
			continue;
		const LodoMesh & m = lib.meshes[c.meshId];
		const size_t vEnd = std::min( nVerts, size_t( c.vertexBase ) + size_t( c.vertexCount ) );
		for ( size_t vi = c.vertexBase; vi < vEnd; vi++ ) {
			const LodoVertex & lv = lib.vertices[vi];
			posX[vi] = lodoDequantU16( lv.pos[0], m.aabbMin[0], m.aabbExtent[0] );
			posY[vi] = lodoDequantU16( lv.pos[1], m.aabbMin[1], m.aabbExtent[1] );
			posZ[vi] = lodoDequantU16( lv.pos[2], m.aabbMin[2], m.aabbExtent[2] );
		}
	}

	double sumDelta = 0.0;
	for ( size_t ci = 0; ci < lib.clusters.size(); ci++ ) {
		const LodoCluster & c = lib.clusters[ci];
		const LodoClusterLod & cl = lib.clusterLods[ci];
		const size_t vEnd = std::min( nVerts, size_t( c.vertexBase ) + size_t( c.vertexCount ) );
		if ( cl.parentFirst == LODO_NO_PARENT || cl.parentCount == 0 ) {
			st.rootVertices += quint32( vEnd > c.vertexBase ? ( vEnd - c.vertexBase ) : 0 );
			continue;
		}
		const size_t pFirst = cl.parentFirst;
		const size_t pEnd = std::min( lib.clusters.size(), pFirst + size_t( cl.parentCount ) );
		if ( pFirst >= pEnd ) {
			st.rootVertices += quint32( vEnd > c.vertexBase ? ( vEnd - c.vertexBase ) : 0 );
			continue;
		}

		// Gather candidate parent vertices in the consuming parent cluster range
		std::vector<size_t> parentVerts;
		parentVerts.reserve( size_t( cl.parentCount ) * 32u );
		for ( size_t pi = pFirst; pi < pEnd; pi++ ) {
			const LodoCluster & pc = lib.clusters[pi];
			const size_t pvEnd = std::min( nVerts, size_t( pc.vertexBase ) + size_t( pc.vertexCount ) );
			for ( size_t pvi = pc.vertexBase; pvi < pvEnd; pvi++ )
				parentVerts.push_back( pvi );
		}
		if ( parentVerts.empty() ) {
			st.rootVertices += quint32( vEnd > c.vertexBase ? ( vEnd - c.vertexBase ) : 0 );
			continue;
		}

		for ( size_t vi = c.vertexBase; vi < vEnd; vi++ ) {
			const float x = posX[vi], y = posY[vi], z = posZ[vi];
			float bestD2 = std::numeric_limits<float>::max();
			size_t bestP = parentVerts[0];
			for ( size_t pvi : parentVerts ) {
				const float dx = posX[pvi] - x;
				const float dy = posY[pvi] - y;
				const float dz = posZ[pvi] - z;
				const float d2 = dx * dx + dy * dy + dz * dz;
				if ( d2 < bestD2 ) {
					bestD2 = d2;
					bestP = pvi;
				}
			}
			LodGeomorphDelta g{};
			g.dx = posX[bestP] - x;
			g.dy = posY[bestP] - y;
			g.dz = posZ[bestP] - z;
			g.morphWeight = 1.0f;
			outDeltas[vi] = g;
			const float dist = std::sqrt( bestD2 );
			st.maxDelta = std::max( st.maxDelta, dist );
			sumDelta += double( dist );
			st.morphedVertices++;
		}
	}
	st.meanDelta = ( st.morphedVertices > 0 ) ? float( sumDelta / double( st.morphedVertices ) ) : 0.0f;
	return st;
}

bool lodGeomorphWrite( const QString & outPath, const std::vector<LodGeomorphDelta> & deltas, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	constexpr quint32 kMagic = 0x4F45474CU; // 'L','G','E','O'
	constexpr quint32 kVer = 1u;
	struct GeoHdr { quint32 magic, version, count, crc32; };
	const size_t payloadBytes = deltas.size() * sizeof( LodGeomorphDelta );
	QByteArray buf( qsizetype( sizeof( GeoHdr ) + payloadBytes ), Qt::Uninitialized );
	if ( payloadBytes > 0 )
		std::memcpy( buf.data() + sizeof( GeoHdr ), deltas.data(), payloadBytes );
	GeoHdr hdr{ kMagic, kVer, quint32( deltas.size() ),
		lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( GeoHdr ) ), payloadBytes ) };
	std::memcpy( buf.data(), &hdr, sizeof( GeoHdr ) );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodGeomorphRead( const QString & inPath, std::vector<LodGeomorphDelta> & deltasOut, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	struct GeoHdr { quint32 magic, version, count, crc32; };
	if ( size_t( buf.size() ) < sizeof( GeoHdr ) )
		return fail( QStringLiteral( "lodgeo truncated" ) );
	GeoHdr hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( GeoHdr ) );
	if ( hdr.magic != 0x4F45474CU || hdr.version != 1u )
		return fail( QStringLiteral( "lodgeo bad magic or version" ) );
	const size_t want = size_t( hdr.count ) * sizeof( LodGeomorphDelta );
	if ( size_t( buf.size() ) != sizeof( GeoHdr ) + want )
		return fail( QStringLiteral( "lodgeo size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( GeoHdr ) ), want );
	if ( crc != hdr.crc32 )
		return fail( QStringLiteral( "lodgeo CRC32 mismatch" ) );
	deltasOut.resize( hdr.count );
	if ( want > 0 )
		std::memcpy( deltasOut.data(), buf.constData() + sizeof( GeoHdr ), want );
	return true;
}

LodImpostorToneCalib lodCalibrateImpostorTone(
	std::vector<quint8> & rgba8Pixels,
	float targetMeanR, float targetMeanG, float targetMeanB,
	quint8 alphaThreshold )
{
	LodImpostorToneCalib cal{};
	cal.targetMeanLuma = luma709( targetMeanR, targetMeanG, targetMeanB );
	const size_t nPix = rgba8Pixels.size() / 4u;
	if ( nPix == 0 )
		return cal;

	double sumR = 0.0, sumG = 0.0, sumB = 0.0;
	int cov = 0;
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( rgba8Pixels[i * 4u + 3u] < alphaThreshold )
			continue;
		sumR += double( rgba8Pixels[i * 4u + 0u] ) / 255.0;
		sumG += double( rgba8Pixels[i * 4u + 1u] ) / 255.0;
		sumB += double( rgba8Pixels[i * 4u + 2u] ) / 255.0;
		cov++;
	}
	cal.coveredPixels = cov;
	if ( cov == 0 )
		return cal;

	const float meanR = float( sumR / double( cov ) );
	const float meanG = float( sumG / double( cov ) );
	const float meanB = float( sumB / double( cov ) );
	cal.beforeMeanLuma = luma709( meanR, meanG, meanB );

	auto safeGain = []( float target, float cur ) -> float {
		if ( cur < 1e-4f ) return 1.0f;
		return std::clamp( target / cur, 0.5f, 2.0f );
	};
	cal.gainR = safeGain( targetMeanR, meanR );
	cal.gainG = safeGain( targetMeanG, meanG );
	cal.gainB = safeGain( targetMeanB, meanB );

	double afterR = 0.0, afterG = 0.0, afterB = 0.0;
	for ( size_t i = 0; i < nPix; i++ ) {
		const size_t o = i * 4u;
		const float r = std::clamp( ( float( rgba8Pixels[o + 0u] ) / 255.0f ) * cal.gainR, 0.0f, 1.0f );
		const float g = std::clamp( ( float( rgba8Pixels[o + 1u] ) / 255.0f ) * cal.gainG, 0.0f, 1.0f );
		const float b = std::clamp( ( float( rgba8Pixels[o + 2u] ) / 255.0f ) * cal.gainB, 0.0f, 1.0f );
		rgba8Pixels[o + 0u] = quint8( std::lround( r * 255.0f ) );
		rgba8Pixels[o + 1u] = quint8( std::lround( g * 255.0f ) );
		rgba8Pixels[o + 2u] = quint8( std::lround( b * 255.0f ) );
		if ( rgba8Pixels[o + 3u] >= alphaThreshold ) {
			afterR += double( rgba8Pixels[o + 0u] ) / 255.0;
			afterG += double( rgba8Pixels[o + 1u] ) / 255.0;
			afterB += double( rgba8Pixels[o + 2u] ) / 255.0;
		}
	}
	cal.afterMeanLuma = luma709( float( afterR / double( cov ) ), float( afterG / double( cov ) ), float( afterB / double( cov ) ) );
	return cal;
}

LodCanopyThicknessStats lodModulateCanopyThicknessSubsurface(
	std::vector<quint8> & rmaosRgba,
	const std::vector<quint8> & alphaCoverage,
	int width, int height,
	float extinctionK,
	quint8 alphaThreshold,
	const std::vector<float> * optThickness01 )
{
	LodCanopyThicknessStats st{};
	const size_t nPix = size_t( std::max( 0, width ) ) * size_t( std::max( 0, height ) );
	if ( nPix == 0u || rmaosRgba.size() < nPix * 4u || alphaCoverage.size() < nPix )
		return st;

	std::vector<float> thickness( nPix, 0.0f );
	if ( optThickness01 && optThickness01->size() >= nPix ) {
		for ( size_t i = 0; i < nPix; i++ )
			thickness[i] = std::clamp( (*optThickness01)[i], 0.0f, 1.0f );
	} else {
		constexpr float kInf = 1e6f;
		std::vector<float> dist( nPix, kInf );
		for ( int y = 0; y < height; y++ ) {
			for ( int x = 0; x < width; x++ ) {
				const size_t i = size_t( y * width + x );
				if ( alphaCoverage[i] < alphaThreshold ) {
					dist[i] = 0.0f;
					continue;
				}
				float d = ( x == 0 || y == 0 || x == width - 1 || y == height - 1 ) ? 1.0f : kInf;
				if ( x > 0 ) d = std::min( d, dist[i - 1u] + 1.0f );
				if ( y > 0 ) d = std::min( d, dist[i - size_t( width )] + 1.0f );
				if ( x > 0 && y > 0 ) d = std::min( d, dist[i - size_t( width ) - 1u] + 1.414f );
				if ( x + 1 < width && y > 0 ) d = std::min( d, dist[i - size_t( width ) + 1u] + 1.414f );
				dist[i] = d;
			}
		}
		float maxD = 1.0f;
		for ( int y = height - 1; y >= 0; y-- ) {
			for ( int x = width - 1; x >= 0; x-- ) {
				const size_t i = size_t( y * width + x );
				if ( dist[i] == 0.0f ) continue;
				float d = dist[i];
				if ( x + 1 < width ) d = std::min( d, dist[i + 1u] + 1.0f );
				if ( y + 1 < height ) d = std::min( d, dist[i + size_t( width )] + 1.0f );
				if ( x + 1 < width && y + 1 < height ) d = std::min( d, dist[i + size_t( width ) + 1u] + 1.414f );
				if ( x > 0 && y + 1 < height ) d = std::min( d, dist[i + size_t( width ) - 1u] + 1.414f );
				dist[i] = d;
				if ( d < kInf * 0.5f ) maxD = std::max( maxD, d );
			}
		}
		for ( size_t i = 0; i < nPix; i++ )
			thickness[i] = ( dist[i] > 0.0f && dist[i] < kInf * 0.5f )
				? std::clamp( ( dist[i] - 1.0f ) / std::max( 1.0f, maxD - 1.0f ), 0.0f, 1.0f ) : 0.0f;
	}

	double rimSum = 0.0, coreSum = 0.0;
	int rimN = 0, coreN = 0;
	for ( size_t i = 0; i < nPix; i++ ) {
		if ( alphaCoverage[i] < alphaThreshold )
			continue;
		st.coveredPixels++;
		const float t = thickness[i];
		const float trans = std::exp( -std::max( 0.0f, extinctionK ) * t );
		const float origSss = float( rmaosRgba[i * 4u + 3u] ) / 255.0f;
		const float modSss = std::clamp( origSss * trans, 0.0f, 1.0f );
		rmaosRgba[i * 4u + 3u] = quint8( std::lround( modSss * 255.0f ) );
		if ( t <= 0.25f ) { rimSum += modSss; rimN++; }
		else if ( t >= 0.75f ) { coreSum += modSss; coreN++; }
	}
	if ( rimN > 0 ) st.meanRimSubsurface = float( rimSum / double( rimN ) );
	if ( coreN > 0 ) st.meanCoreSubsurface = float( coreSum / double( coreN ) );
	return st;
}

int lodPolishRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// 1. TerrainConform: sloped hillside building (base verts conform to terrain, roof verts stay unmoved)
	{
		const int W = 8, H = 8;
		std::vector<float> grid( size_t( W * H ), 100.0f );
		for ( int y = 0; y < H; y++ )
			for ( int x = 0; x < W; x++ )
				grid[size_t( y * W + x )] = 100.0f + float( x ) * 20.0f; // slope in +X
		// Building: 2 foundation verts at Z=150 (floating above Z=100 and Z=140), 1 roof vert at Z=550
		std::vector<float> verts = {
			0.0f, 0.0f, 150.0f,
			256.0f, 0.0f, 150.0f,
			128.0f, 0.0f, 550.0f
		};
		std::vector<float> dz;
		const LodTerrainConformStats st = lodComputeTerrainConformDeltas(
			verts, grid, W, H, 0.0f, 0.0f, 128.0f, 128.0f, 256.0f, dz );
		check( st.verticesProcessed == 3 && st.verticesConformed == 2, "TerrainConform snaps foundation verts only" );
		check( std::fabs( dz[0] - ( -50.0f ) ) < 0.01f && std::fabs( dz[1] - ( -10.0f ) ) < 0.01f && std::fabs( dz[2] ) < 1e-5f,
			"TerrainConform exact foundation deltas (-50, -10) and untouched roof (0)" );
	}

	// 2. Collapse-map geomorph: L0 -> L1 smooth morph deltas
	{
		LodoLibrary lib;
		LodoMesh mesh{};
		mesh.aabbMin[0] = mesh.aabbMin[1] = mesh.aabbMin[2] = 0.0f;
		mesh.aabbExtent[0] = mesh.aabbExtent[1] = mesh.aabbExtent[2] = 100.0f;
		mesh.clusterFirst = 0;
		mesh.clusterCount = 2;
		mesh.clusterCountL0 = 1;
		mesh.levelCount = 2;
		lib.meshes.push_back( mesh );

		LodoCluster c0{}; c0.vertexBase = 0; c0.vertexCount = 3; c0.triangleCount = 1; c0.meshId = 0;
		LodoCluster c1{}; c1.vertexBase = 3; c1.vertexCount = 3; c1.triangleCount = 1; c1.meshId = 0;
		lib.clusters = { c0, c1 };

		LodoClusterLod l0{}; l0.parentFirst = 1; l0.parentCount = 1; l0.level = 0;
		LodoClusterLod l1{}; l1.parentFirst = LODO_NO_PARENT; l1.parentCount = 0; l1.level = 1;
		lib.clusterLods = { l0, l1 };

		lib.vertices.resize( 6 );
		// Fine L0 vertex 0 at x=10, parent L1 vertex 3 at x=15 -> dx = +5
		lib.vertices[0].pos[0] = lodoQuantU16( 10.0f, 0.0f, 100.0f );
		lib.vertices[1].pos[0] = lodoQuantU16( 50.0f, 0.0f, 100.0f );
		lib.vertices[2].pos[0] = lodoQuantU16( 90.0f, 0.0f, 100.0f );
		lib.vertices[3].pos[0] = lodoQuantU16( 15.0f, 0.0f, 100.0f );
		lib.vertices[4].pos[0] = lodoQuantU16( 50.0f, 0.0f, 100.0f );
		lib.vertices[5].pos[0] = lodoQuantU16( 85.0f, 0.0f, 100.0f );

		std::vector<LodGeomorphDelta> deltas;
		const LodGeomorphStats gst = lodBuildCollapseGeomorph( lib, deltas );
		check( gst.morphedVertices == 3 && gst.rootVertices == 3, "Geomorph partitions fine vs root vertices" );
		check( std::fabs( deltas[0].dx - 5.0f ) < 0.05f && std::fabs( deltas[2].dx - ( -5.0f ) ) < 0.05f && deltas[3].morphWeight == 0.0f,
			"Geomorph L0->L1 deltas (+5, 0, -5) and root weight == 0" );
		const QString geoPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_geotest.lodgeo" );
		std::vector<LodGeomorphDelta> readBack;
		QString gerr;
		check( lodGeomorphWrite( geoPath, deltas, &gerr ) && lodGeomorphRead( geoPath, readBack, &gerr )
			&& readBack.size() == deltas.size() && std::fabs( readBack[0].dx - deltas[0].dx ) < 1e-5f,
			"lodgeo v1 write/read CRC32 round-trip PASS" );
		QFile::remove( geoPath );
	}

	// 3. Automated impostor tone calibration
	{
		std::vector<quint8> img( 16u * 4u, 0 );
		for ( int i = 0; i < 12; i++ ) {
			img[size_t( i ) * 4u + 0u] = 80;  // dark card
			img[size_t( i ) * 4u + 1u] = 100;
			img[size_t( i ) * 4u + 2u] = 60;
			img[size_t( i ) * 4u + 3u] = 220; // inside coverage mask (>= 160)
		}
		// 4 background pixels with alpha=0 (must be ignored by measurement)
		const LodImpostorToneCalib cal = lodCalibrateImpostorTone( img, 0.45f, 0.55f, 0.35f, 160u );
		check( cal.coveredPixels == 12, "Impostor tone calibration ignores uncovered pixels (alpha < 160)" );
		check( std::fabs( cal.afterMeanLuma - cal.targetMeanLuma ) < 0.005f,
			"Impostor tone calibration converges luminance within 0.5%" );
	}

	// 4. Wave 294 (#5): Canopy optical thickness transmittance modulated into existing _rmaos.A (0 extra VRAM)
	{
		const int W = 32, H = 32;
		std::vector<quint8> rmaos( size_t( W * H ) * 4u, 255u );
		std::vector<quint8> alpha( size_t( W * H ), 0u );
		for ( int y = 0; y < H; y++ ) {
			for ( int x = 0; x < W; x++ ) {
				const float dx = float( x ) - 15.5f, dy = float( y ) - 15.5f;
				if ( dx * dx + dy * dy <= 12.0f * 12.0f )
					alpha[size_t( y * W + x )] = 255u;
			}
		}
		const LodCanopyThicknessStats cts = lodModulateCanopyThicknessSubsurface( rmaos, alpha, W, H, 2.4f, 128u );
		check( cts.coveredPixels > 400 && cts.meanRimSubsurface > 0.70f && cts.meanCoreSubsurface < 0.20f,
			"Canopy thickness modulates _rmaos.A (rim SSS > 0.70 backlit glow, dense core < 0.20, 0 extra VRAM)" );
	}

	return fails;
}
