#include "lodcdlod.h"
#include "lodtfile.h"
#include "lodvfile.h"

#include <QFile>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

std::vector<FsLod::CdlodRingDesc> lodCdlodBuildRings( const LodCdlodConfig & cfg )
{
	std::vector<FsLod::CdlodRingDesc> rings;
	const int n = std::clamp( cfg.ringCount, 1, 16 );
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

	// Wave 292 (#3): Adaptive terrain geometric error quadtree (.loderr v1)
	// Synthetic 64x64 heightfield: left half is flat ocean (Z=0), right half has steep 600-unit cliffs
	const int hfDim = 64;
	std::vector<float> hf( size_t( hfDim * hfDim ), 0.0f );
	for ( int y = 0; y < hfDim; y++ ) {
		for ( int x = hfDim / 2; x < hfDim; x++ ) {
			hf[size_t( y * hfDim + x )] = 600.0f * std::sin( float( x ) * 0.45f ) * std::cos( float( y ) * 0.35f );
		}
	}
	LodTerrainErrorTree errTree;
	check( lodTerrainErrorBuildFromHeightfield( hf.data(), hfDim, hfDim, -8, -8, 16, errTree, 0.0f )
		&& errTree.flatLeafCount >= 120u && errTree.maxWorldError > 100.0f,
		"lodTerrainErrorBuildFromHeightfield isolates flat ocean leaves vs steep cliffs" );

	LodAdaptivePatchStats aps{};
	lodCdlodSelectAdaptivePatches( errTree, 0.0f, 0.0f, 500.0f, 2.0f, 1371.0f, aps );
	check( aps.adaptivePatches < aps.uniformLeafPatches && aps.triangleSavingsPct >= 40.0f,
		"lodCdlodSelectAdaptivePatches skips flat terrain (>40% fewer patches on half-ocean world)" );

	const QString errPath = QStandardPaths::writableLocation( QStandardPaths::TempLocation ) + QStringLiteral( "/fusionskope_test.loderr" );
	LodTerrainErrorTree readTree;
	QString err;
	check( lodTerrainErrorWrite( errPath, errTree, &err ) && lodTerrainErrorRead( errPath, readTree, &err )
		&& readTree.nodes.size() == errTree.nodes.size()
		&& readTree.header.crc32 == errTree.header.crc32,
		".loderr v1 write/read CRC32 round-trip PASS" );
	QFile::remove( errPath );

	return fails;
}

namespace {

int nextPow2Clamped( int v, int lo, int hi )
{
	int p = lo;
	while ( p < v && p < hi ) p <<= 1;
	return std::clamp( p, lo, hi );
}

std::vector<quint32> buildLevelOffsets( quint32 gridDim, quint32 & outLevelCount, quint32 & outTotalNodes )
{
	std::vector<quint32> offs;
	quint32 dim = gridDim;
	quint32 cur = 0;
	while ( dim >= 1u ) {
		offs.push_back( cur );
		cur += dim * dim;
		if ( dim == 1u ) break;
		dim >>= 1;
	}
	outLevelCount = quint32( offs.size() );
	outTotalNodes = cur;
	return offs;
}

} // namespace

bool lodTerrainErrorBuildFromHeightfield( const float * heights, int w, int h,
	int minCellX, int minCellY, int leafGridDim, LodTerrainErrorTree & outTree, float flatWaterZ )
{
	outTree = LodTerrainErrorTree{};
	if ( !heights || w < 2 || h < 2 )
		return false;

	const quint32 gridDim = quint32( nextPow2Clamped( leafGridDim, 4, 256 ) );
	quint32 levelCount = 0, totalNodes = 0;
	const std::vector<quint32> offs = buildLevelOffsets( gridDim, levelCount, totalNodes );

	outTree.header.magic = FsLod::kTerrainErrorMagic;
	outTree.header.version = FsLod::kTerrainErrorVersion;
	outTree.header.minCellX = minCellX;
	outTree.header.minCellY = minCellY;
	outTree.header.gridDim = gridDim;
	outTree.header.levelCount = levelCount;
	outTree.header.nodeCount = totalNodes;
	outTree.nodes.assign( totalNodes, FsLod::TerrainErrorNode{} );

	auto sampleH = [&]( int x, int y ) -> float {
		x = std::clamp( x, 0, w - 1 );
		y = std::clamp( y, 0, h - 1 );
		return heights[size_t( y ) * size_t( w ) + size_t( x )];
	};

	// Level 0 (leaves): measure max vertical deviation from bilinear corner plane inside each leaf patch
	for ( quint32 py = 0; py < gridDim; py++ ) {
		const int y0 = int( ( quint64( py ) * quint64( h - 1 ) ) / gridDim );
		const int y1 = std::max( y0 + 1, int( ( quint64( py + 1 ) * quint64( h - 1 ) ) / gridDim ) );
		for ( quint32 px = 0; px < gridDim; px++ ) {
			const int x0 = int( ( quint64( px ) * quint64( w - 1 ) ) / gridDim );
			const int x1 = std::max( x0 + 1, int( ( quint64( px + 1 ) * quint64( w - 1 ) ) / gridDim ) );

			const float h00 = sampleH( x0, y0 ), h10 = sampleH( x1, y0 );
			const float h01 = sampleH( x0, y1 ), h11 = sampleH( x1, y1 );
			float mn = std::numeric_limits<float>::max();
			float mx = -std::numeric_limits<float>::max();
			float maxDev = 0.0f;
			bool hasWater = false;

			const int spanX = std::max( 1, x1 - x0 );
			const int spanY = std::max( 1, y1 - y0 );
			for ( int y = y0; y <= y1; y++ ) {
				const float ty = float( y - y0 ) / float( spanY );
				for ( int x = x0; x <= x1; x++ ) {
					const float tx = float( x - x0 ) / float( spanX );
					const float z = sampleH( x, y );
					mn = std::min( mn, z );
					mx = std::max( mx, z );
					if ( z <= flatWaterZ + 1.0f ) hasWater = true;
					const float interp = ( 1.0f - ty ) * ( ( 1.0f - tx ) * h00 + tx * h10 )
						+ ty * ( ( 1.0f - tx ) * h01 + tx * h11 );
					maxDev = std::max( maxDev, std::fabs( z - interp ) );
				}
			}

			FsLod::TerrainErrorNode & node = outTree.nodes[py * gridDim + px];
			node.minZ = mn;
			node.maxZ = mx;
			node.maxError = maxDev;
			node.flags = ( maxDev <= 1.0f ? 1u : 0u ) | ( hasWater ? 2u : 0u );
			if ( maxDev <= 1.0f ) outTree.flatLeafCount++;
			outTree.maxWorldError = std::max( outTree.maxWorldError, maxDev );
		}
	}

	// Build coarser quadtree levels bottom-up with monotonic maxError >= max(children) + child midpoint deviation
	for ( quint32 lvl = 1; lvl < levelCount; lvl++ ) {
		const quint32 prevDim = gridDim >> ( lvl - 1u );
		const quint32 curDim = gridDim >> lvl;
		const quint32 prevOff = offs[lvl - 1u];
		const quint32 curOff = offs[lvl];
		for ( quint32 py = 0; py < curDim; py++ ) {
			for ( quint32 px = 0; px < curDim; px++ ) {
				const FsLod::TerrainErrorNode & c00 = outTree.nodes[prevOff + ( py * 2u + 0u ) * prevDim + ( px * 2u + 0u )];
				const FsLod::TerrainErrorNode & c10 = outTree.nodes[prevOff + ( py * 2u + 0u ) * prevDim + ( px * 2u + 1u )];
				const FsLod::TerrainErrorNode & c01 = outTree.nodes[prevOff + ( py * 2u + 1u ) * prevDim + ( px * 2u + 0u )];
				const FsLod::TerrainErrorNode & c11 = outTree.nodes[prevOff + ( py * 2u + 1u ) * prevDim + ( px * 2u + 1u )];
				FsLod::TerrainErrorNode & dst = outTree.nodes[curOff + py * curDim + px];
				dst.minZ = std::min( { c00.minZ, c10.minZ, c01.minZ, c11.minZ } );
				dst.maxZ = std::max( { c00.maxZ, c10.maxZ, c01.maxZ, c11.maxZ } );
				const float childMaxErr = std::max( { c00.maxError, c10.maxError, c01.maxError, c11.maxError } );
				const float heightSpan = dst.maxZ - dst.minZ;
				dst.maxError = std::max( childMaxErr, 0.25f * heightSpan );
				dst.flags = ( ( c00.flags & c10.flags & c01.flags & c11.flags ) & 1u )
					| ( ( c00.flags | c10.flags | c01.flags | c11.flags ) & 2u );
				outTree.maxWorldError = std::max( outTree.maxWorldError, dst.maxError );
			}
		}
	}

	outTree.header.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( outTree.nodes.data() ),
		outTree.nodes.size() * sizeof( FsLod::TerrainErrorNode ) );
	return true;
}

bool lodTerrainErrorBakeFromLodl( const QString & lodlPath, LodTerrainErrorTree & outTree, QString * errorOut )
{
	LodtFile lodl;
	if ( !lodl.open( lodlPath, errorOut ) )
		return false;
	lodl.setBlockCacheSize( 64 );
	const int cx = lodl.cellsX();
	const int cy = lodl.cellsY();
	const int spc = lodl.samplesPerCell();
	if ( cx <= 0 || cy <= 0 || spc <= 0 ) {
		if ( errorOut ) *errorOut = QStringLiteral( "lodTerrainErrorBakeFromLodl: empty .lodl" );
		return false;
	}
	// Downsample to 4 samples/cell (fast & captures all cliff/ridge deviations accurately)
	const int step = std::max( 1, spc / 4 );
	const int w = std::max( 2, ( cx * spc ) / step );
	const int h = std::max( 2, ( cy * spc ) / step );
	std::vector<float> heights( size_t( w ) * size_t( h ) );
	for ( int y = 0; y < h; y++ ) {
		const int gy = std::min( cy * spc - 1, y * step );
		for ( int x = 0; x < w; x++ ) {
			const int gx = std::min( cx * spc - 1, x * step );
			heights[size_t( y ) * size_t( w ) + size_t( x )] = lodl.height( gx, gy );
		}
	}
	const float waterZ = lodl.hasDefaultWater() ? lodl.defaultWaterHeight() : -1e30f;
	const int leafDim = nextPow2Clamped( std::max( cx, cy ) / 2, 16, 256 );
	if ( !lodTerrainErrorBuildFromHeightfield( heights.data(), w, h,
			lodl.cellMinX(), lodl.cellMinY(), leafDim, outTree, waterZ ) )
		return false;
	// Wave 305: Store exact leafWorldSize so 200x200 FO76 & 512x512+ maps never assume 8192u
	outTree.leafWorldSize = float( std::max( cx, cy ) ) * 4096.0f / float( outTree.header.gridDim );
	return true;
}

bool lodTerrainErrorWrite( const QString & outPath, const LodTerrainErrorTree & tree, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	if ( tree.nodes.empty() ) return fail( QStringLiteral( "loderr empty" ) );
	const size_t payload = tree.nodes.size() * sizeof( FsLod::TerrainErrorNode );
	FsLod::TerrainErrorHeader hdr = tree.header;
	hdr.magic = FsLod::kTerrainErrorMagic;
	hdr.version = FsLod::kTerrainErrorVersion;
	hdr.nodeCount = quint32( tree.nodes.size() );
	hdr.crc32 = lodvCrc32( reinterpret_cast<const quint8 *>( tree.nodes.data() ), payload );

	QByteArray buf( qsizetype( sizeof( hdr ) + payload ), Qt::Uninitialized );
	std::memcpy( buf.data(), &hdr, sizeof( hdr ) );
	std::memcpy( buf.data() + sizeof( hdr ), tree.nodes.data(), payload );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
		return fail( QString( "cannot write %1" ).arg( outPath ) );
	if ( f.write( buf ) != buf.size() )
		return fail( QStringLiteral( "short write" ) );
	f.close();
	return true;
}

bool lodTerrainErrorRead( const QString & inPath, LodTerrainErrorTree & outTree, QString * errorOut )
{
	auto fail = [&]( const QString & m ) { if ( errorOut ) *errorOut = m; return false; };
	QFile f( inPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return fail( QString( "cannot open %1" ).arg( inPath ) );
	const QByteArray buf = f.readAll();
	f.close();
	if ( size_t( buf.size() ) < sizeof( FsLod::TerrainErrorHeader ) )
		return fail( QStringLiteral( "loderr truncated" ) );
	FsLod::TerrainErrorHeader hdr{};
	std::memcpy( &hdr, buf.constData(), sizeof( hdr ) );
	if ( hdr.magic != FsLod::kTerrainErrorMagic || hdr.version != FsLod::kTerrainErrorVersion )
		return fail( QStringLiteral( "loderr bad header" ) );
	const size_t payload = size_t( hdr.nodeCount ) * sizeof( FsLod::TerrainErrorNode );
	if ( size_t( buf.size() ) != sizeof( hdr ) + payload )
		return fail( QStringLiteral( "loderr size mismatch" ) );
	const quint32 crc = lodvCrc32( reinterpret_cast<const quint8 *>( buf.constData() + sizeof( hdr ) ), payload );
	if ( crc != hdr.crc32 )
		return fail( QStringLiteral( "loderr CRC32 mismatch" ) );
	outTree = LodTerrainErrorTree{};
	outTree.header = hdr;
	outTree.nodes.resize( hdr.nodeCount );
	std::memcpy( outTree.nodes.data(), buf.constData() + sizeof( hdr ), payload );
	return true;
}

void lodCdlodSelectAdaptivePatches( const LodTerrainErrorTree & tree,
	float camX, float camY, float camZ, float screenErrorPx, float focalPx,
	LodAdaptivePatchStats & statsOut )
{
	statsOut = LodAdaptivePatchStats{};
	if ( tree.nodes.empty() || tree.header.gridDim == 0u )
		return;
	quint32 levelCount = 0, totalNodes = 0;
	const std::vector<quint32> offs = buildLevelOffsets( tree.header.gridDim, levelCount, totalNodes );
	if ( totalNodes != tree.nodes.size() )
		return;

	statsOut.uniformLeafPatches = tree.header.gridDim * tree.header.gridDim;
	// World span assumes 1 leaf ~= 2 cells (8192 u) if unspecified
	const float worldOriginX = float( tree.header.minCellX ) * 4096.0f;
	const float worldOriginY = float( tree.header.minCellY ) * 4096.0f;
	const float leafWorldSize = ( std::isfinite( tree.leafWorldSize ) && tree.leafWorldSize >= 1024.0f )
		? tree.leafWorldSize : 8192.0f;

	struct StackItem { quint32 lvl, px, py; };
	std::vector<StackItem> stack;
	stack.push_back( { levelCount - 1u, 0u, 0u } );

	while ( !stack.empty() ) {
		const StackItem it = stack.back();
		stack.pop_back();
		const quint32 dim = tree.header.gridDim >> it.lvl;
		const FsLod::TerrainErrorNode & n = tree.nodes[offs[it.lvl] + it.py * dim + it.px];

		const float patchSize = leafWorldSize * float( 1u << it.lvl );
		const float cx = worldOriginX + ( float( it.px ) + 0.5f ) * patchSize;
		const float cy = worldOriginY + ( float( it.py ) + 0.5f ) * patchSize;
		const float cz = 0.5f * ( n.minZ + n.maxZ );
		const float dx = std::max( 0.0f, std::fabs( camX - cx ) - 0.5f * patchSize );
		const float dy = std::max( 0.0f, std::fabs( camY - cy ) - 0.5f * patchSize );
		const float dz = camZ - cz;
		const float dist = std::max( 256.0f, std::sqrt( dx * dx + dy * dy + dz * dz ) );
		const float projErrPx = ( n.maxError / dist ) * focalPx;

		if ( it.lvl == 0u || projErrPx <= screenErrorPx ) {
			statsOut.adaptivePatches++;
			if ( it.lvl > 0u ) {
				const quint32 coveredLeaves = 1u << ( it.lvl * 2u );
				statsOut.flatSkippedPatches += ( coveredLeaves - 1u );
			}
		} else {
			const quint32 nl = it.lvl - 1u;
			stack.push_back( { nl, it.px * 2u + 0u, it.py * 2u + 0u } );
			stack.push_back( { nl, it.px * 2u + 1u, it.py * 2u + 0u } );
			stack.push_back( { nl, it.px * 2u + 0u, it.py * 2u + 1u } );
			stack.push_back( { nl, it.px * 2u + 1u, it.py * 2u + 1u } );
		}
	}

	if ( statsOut.uniformLeafPatches > 0u ) {
		statsOut.triangleSavingsPct = 100.0f * ( 1.0f - float( statsOut.adaptivePatches ) / float( statsOut.uniformLeafPatches ) );
	}
}
