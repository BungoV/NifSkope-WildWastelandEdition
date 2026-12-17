/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "lodhnative.h"
#include "lodhfile.h"
#include "lodgenlayout.h"
#include "lodinative.h"
#include "lodtfile.h"

#include "cellmesh.h"
#include "features/far-ground/btdterrain.h"
#include "features/water/cellwater.h"
#include "features/water/cellwaterinfo.h"
#include "features/water/esmwater.h"
#include "gamemanager.h"
#include "gl/fogterrain.h"
#include "model/nifmodel.h"
#include "spells/blocks.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace
{

// Full-precision FO4 BSTriShape descriptor: VF_VERTEX | VF_UV | VF_NORMALS | VF_TANGENTS (+ VF_COLORS set below)
constexpr std::uint64_t kLodhBaseVertexDesc = 0x0041B00000650407ULL;

QString findFo4csDataRoot( const QString & lodhDir )
{
	const QString rootName = lodgenFo4csFolderName();
	QDir d( lodhDir );
	for ( int up = 0; up < 8; up++ ) {
		if ( d.dirName().compare( rootName, Qt::CaseInsensitive ) == 0 ) {
			if ( d.cdUp() )
				return d.absolutePath();
			break;
		}
		if ( !d.cdUp() )
			break;
	}
	return lodhDir;
}

QString resolveLodhAsset( const QString & dataRoot, const QString & lodhDir, const QString & storedPath )
{
	if ( storedPath.isEmpty() )
		return QString();
	QString norm = storedPath;
	norm.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
	// 1. Keep clean game-relative FO4CSLOD\... path when it exists under dataRoot (matches GameManager::get_full_path)
	const QFileInfo underRoot( QDir( dataRoot ).filePath( norm ) );
	if ( underRoot.exists() && underRoot.isFile() )
		return QDir::toNativeSeparators( norm );
	// 2. Sibling file beside the .lodh -> compute relative path from dataRoot so GameManager resolves it
	const QString baseName = QFileInfo( norm ).fileName();
	if ( !baseName.isEmpty() ) {
		const QFileInfo sib( QDir( lodhDir ).filePath( baseName ) );
		if ( sib.exists() && sib.isFile() )
			return QDir::toNativeSeparators( QDir( dataRoot ).relativeFilePath( sib.absoluteFilePath() ) );
	}
	return QDir::toNativeSeparators( storedPath );
}

qint32 createSharedLodhShader( NifModel * nif,
	const QString & pbrmResolved, const QString & diffResolved, const QString & nrmResolved,
	const QString & rmaosResolved, const QString & emisResolved )
{
	const bool hasEmis = !emisResolved.isEmpty();
	QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
	nif->set<quint32>( iShader, "Shader Type", hasEmis ? 2U : 0U );
	nif->set<quint32>( iShader, "Shader Flags 1",
		hasEmis ? 2151677953U : ( 2151677953U & ~0x400000U ) );
	// 0x25 = ZBuffer_Write | ZBuffer_Test | Vertex_Colors (for vertex AO); +0x40 = Glow_Map if emissive
	nif->set<quint32>( iShader, "Shader Flags 2", hasEmis ? ( 0x25U | 0x40U ) : 0x25U );
	if ( !pbrmResolved.isEmpty() )
		nif->set<QString>( iShader, "Name", pbrmResolved );
	if ( hasEmis ) {
		nif->set<Color3>( iShader, "Emissive Color", Color3( 1.0f, 1.0f, 1.0f ) );
		nif->set<float>( iShader, "Emissive Multiple", 1.0f );
	}

	QModelIndex iTexSet = nif->insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
	nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTexSet ) );
	nif->set<uint>( iTexSet, "Num Textures", 10 );
	nif->updateArraySize( iTexSet, "Textures" );
	QModelIndex iArr = nif->getIndex( iTexSet, "Textures" );
	if ( !diffResolved.isEmpty() )
		nif->set<QString>( nif->getIndex( iArr, 0 ), diffResolved );
	if ( !nrmResolved.isEmpty() )
		nif->set<QString>( nif->getIndex( iArr, 1 ), nrmResolved );
	if ( hasEmis )
		nif->set<QString>( nif->getIndex( iArr, 2 ), emisResolved );
	if ( !rmaosResolved.isEmpty() )
		nif->set<QString>( nif->getIndex( iArr, 7 ), rmaosResolved );

	return nif->getBlockNumber( iShader );
}

QString findMatchingBtr( const QString & dataRoot, const QString & lodhDir,
	const QString & wsLabel, int dim, int cx, int cy )
{
	const QString stem = QStringLiteral( "%1.%2.%3.%4" ).arg( wsLabel ).arg( dim ).arg( cx ).arg( cy );
	const QString fileBtr = stem + QStringLiteral( ".BTR" );
	const QString candidates[4] = {
		QDir( dataRoot ).filePath( fileBtr ),
		QDir( dataRoot ).filePath( QStringLiteral( "Meshes/Terrain/%1/%2" ).arg( wsLabel, fileBtr ) ),
		QDir( lodhDir ).filePath( fileBtr ),
		QDir( dataRoot ).filePath( QStringLiteral( "FO4CSLOD/%1/%2" ).arg( wsLabel, fileBtr ) ),
	};
	for ( const QString & cand : candidates ) {
		const QFileInfo cfi( cand );
		if ( cfi.exists() && cfi.isFile() )
			return cfi.absoluteFilePath();
	}
	return QString();
}

Transform btrWorldTransform( const NifModel & src, const QModelIndex & iShape )
{
	Transform t( &src, iShape );
	QModelIndex p = src.getBlockIndex( src.getParent( src.getBlockNumber( iShape ) ) );
	for ( int hop = 0; hop < 64 && p.isValid() && src.blockInherits( p, "NiAVObject" ); hop++ ) {
		t = Transform( &src, p ) * t;
		p = src.getBlockIndex( src.getParent( src.getBlockNumber( p ) ) );
	}
	return t;
}

bool btrShapeIsWater( const NifModel & src, const QModelIndex & iShape )
{
	const qint32 sp = src.getLink( iShape, "Shader Property" );
	const QModelIndex iSh = src.getBlockIndex( sp );
	if ( iSh.isValid() && ( src.isNiBlock( iSh, "BSWaterShaderProperty" ) || src.isNiBlock( iSh, "BSEffectShaderProperty" ) ) )
		return true;
	if ( src.get<QString>( iShape, "Name" ).compare( QLatin1String( "WATER" ), Qt::CaseInsensitive ) == 0 )
		return true;
	QModelIndex p = src.getBlockIndex( src.getParent( src.getBlockNumber( iShape ) ) );
	for ( int hop = 0; hop < 16 && p.isValid() && src.blockInherits( p, "NiAVObject" ); hop++ ) {
		if ( src.get<QString>( p, "Name" ).compare( QLatin1String( "WATER" ), Qt::CaseInsensitive ) == 0 )
			return true;
		p = src.getBlockIndex( src.getParent( src.getBlockNumber( p ) ) );
	}
	return false;
}

void rasterTriToHeightGrid( const Vector3 & p0, const Vector3 & p1, const Vector3 & p2,
	std::vector<float> & gridH, int gridN, double x0, double y0, double cellSize )
{
	const double x10 = double( p1[0] ) - double( p0[0] );
	const double y10 = double( p1[1] ) - double( p0[1] );
	const double x20 = double( p2[0] ) - double( p0[0] );
	const double y20 = double( p2[1] ) - double( p0[1] );
	const double area2 = x10 * y20 - y10 * x20;
	if ( std::fabs( area2 ) < 1e-3 )
		return;	// vertical skirt or degenerate triangle

	const double invArea2 = 1.0 / area2;
	const double minX = std::min( { double( p0[0] ), double( p1[0] ), double( p2[0] ) } );
	const double maxX = std::max( { double( p0[0] ), double( p1[0] ), double( p2[0] ) } );
	const double minY = std::min( { double( p0[1] ), double( p1[1] ), double( p2[1] ) } );
	const double maxY = std::max( { double( p0[1] ), double( p1[1] ), double( p2[1] ) } );

	const int ix0 = std::max( 0, int( std::floor( ( minX - x0 ) / cellSize - 0.5 ) ) );
	const int ix1 = std::min( gridN - 1, int( std::ceil( ( maxX - x0 ) / cellSize - 0.5 ) ) );
	const int iy0 = std::max( 0, int( std::floor( ( minY - y0 ) / cellSize - 0.5 ) ) );
	const int iy1 = std::min( gridN - 1, int( std::ceil( ( maxY - y0 ) / cellSize - 0.5 ) ) );
	if ( ix0 > ix1 || iy0 > iy1 )
		return;

	for ( int j = iy0; j <= iy1; j++ ) {
		const double py = y0 + ( double( j ) + 0.5 ) * cellSize;
		for ( int i = ix0; i <= ix1; i++ ) {
			const double px = x0 + ( double( i ) + 0.5 ) * cellSize;
			const double w1 = ( ( px - double( p0[0] ) ) * y20 - ( py - double( p0[1] ) ) * x20 ) * invArea2;
			if ( w1 < -1e-4 )
				continue;
			const double w2 = ( x10 * ( py - double( p0[1] ) ) - y10 * ( px - double( p0[0] ) ) ) * invArea2;
			if ( w2 < -1e-4 || w1 + w2 > 1.0 + 1e-4 )
				continue;
			const double w0 = 1.0 - w1 - w2;
			const float z = float( w0 * double( p0[2] ) + w1 * double( p1[2] ) + w2 * double( p2[2] ) );
			float & dst = gridH[size_t( j ) * size_t( gridN ) + size_t( i )];
			if ( z > dst )
				dst = z;
		}
	}
}

WwWaterRecord defaultLodhWaterRecord()
{
	WwWaterRecord rec;
	rec.form = 1u;
	rec.editorId = QStringLiteral( "DefaultWaterLOD" );
	rec.opacity = 85;
	rec.depthAmount = 2048.0f;
	rec.shallow[0] = 32; rec.shallow[1] = 74; rec.shallow[2] = 82; rec.shallow[3] = 255;
	rec.deep[0] = 10; rec.deep[1] = 28; rec.deep[2] = 38; rec.deep[3] = 255;
	rec.reflection[0] = 190; rec.reflection[1] = 210; rec.reflection[2] = 225; rec.reflection[3] = 255;
	rec.underwater[0] = 18; rec.underwater[1] = 44; rec.underwater[2] = 52; rec.underwater[3] = 255;
	rec.reflectivity = 0.75f;
	rec.fresnel = 0.04f;
	rec.normalMagnitude = 0.35f;
	rec.sunSpecPower = 80.0f;
	rec.sunSpecMagnitude = 1.0f;
	rec.amplitude[0] = 0.25f; rec.amplitude[1] = 0.15f; rec.amplitude[2] = 0.08f;
	rec.uvScale[0] = 180.0f; rec.uvScale[1] = 90.0f; rec.uvScale[2] = 45.0f;
	rec.windDirection[0] = 35.0f; rec.windDirection[1] = 125.0f; rec.windDirection[2] = 240.0f;
	rec.windSpeed[0] = 0.015f; rec.windSpeed[1] = 0.025f; rec.windSpeed[2] = 0.04f;
	rec.noiseFalloff[0] = 300.0f; rec.noiseFalloff[1] = 300.0f; rec.noiseFalloff[2] = 300.0f;
	rec.noise[0] = QStringLiteral( "Textures\\Water\\DefaultWater.dds" );
	rec.noise[1] = QStringLiteral( "Textures\\Water\\DefaultWater.dds" );
	rec.noise[2] = QStringLiteral( "Textures\\Water\\DefaultWater.dds" );
	rec.ssr = true;
	return rec;
}

QString findMatchingLodl( const QString & dataRoot, const QString & lodhDir, const QString & wsLabel )
{
	if ( wsLabel.isEmpty() )
		return QString();
	const QString fileLodl = wsLabel + QStringLiteral( ".lodl" );
	const QString relUnderFo4cs = QStringLiteral( "FO4CSLOD/%1/%2" ).arg( wsLabel, fileLodl );
	const QString directCandidates[3] = {
		QDir( dataRoot ).filePath( relUnderFo4cs ),
		QDir( lodhDir ).filePath( QStringLiteral( "../%1" ).arg( fileLodl ) ),
		QDir( lodhDir ).filePath( fileLodl ),
	};
	for ( const QString & cand : directCandidates ) {
		const QFileInfo cfi( cand );
		if ( cfi.exists() && cfi.isFile() )
			return cfi.absoluteFilePath();
	}
	const QStringList fo4Folders = Game::GameManager::folders( Game::FALLOUT_4 );
	for ( const QString & folder : fo4Folders ) {
		const QFileInfo cfi( QDir( folder ).filePath( relUnderFo4cs ) );
		if ( cfi.exists() && cfi.isFile() )
			return cfi.absoluteFilePath();
	}
	return QString();
}

struct LodlAttachResult
{
	bool attached = false;
	QString lodlPath;
	QString lodiPath;
	qint64 terrainShapes = 0;
	qint64 terrainVerts = 0;
	int sheetTiles = 0;
	QString sheetFile;
	QString leStatus;
	int waterShapes = 0;
	qint64 waterQuads = 0;
	int waterBodies = 0;
	int fogGridN = 0;
	int fogWetTexels = 0;
	qint64 treePlaced = 0;
	qint64 treeShapes = 0;
};

LodlAttachResult attachMatchingLodlAndFogGrid( NifModel * nif, const QModelIndex & iRoot,
	const LodhChunkData & chunk, const QString & dataRoot, const QString & lodhDir, const QString & wsLabel )
{
	LodlAttachResult res;
	const QString lodlPath = findMatchingLodl( dataRoot, lodhDir, wsLabel );
	if ( lodlPath.isEmpty() )
		return res;

	const float shift[3] = { chunk.chunkOrigin[0], chunk.chunkOrigin[1], chunk.chunkOrigin[2] };
	const int dim = std::max( 1, int( chunk.dim ) );
	const int x0 = int( chunk.cx );
	const int y0 = int( chunk.cy );
	const int x1 = x0 + dim - 1;
	const int y1 = y0 + dim - 1;

	// 1. Append .lodl + .lodt terrain for [cx, cy]..[cx+dim-1, cy+dim-1]
	std::vector<LodlFarRing> rings( 1 );
	LodlFarRing & ring = rings[0];
	ring.x0 = x0;
	ring.y0 = y0;
	ring.x1 = x1;
	ring.y1 = y1;
	ring.cx0 = x0;
	ring.cy0 = y0;
	ring.cx1 = x1;
	ring.cy1 = y1;
	ring.noCut = true;
	ring.exact = true;
	ring.lod = ( dim <= 8 ) ? 1 : ( dim <= 16 ? 2 : 3 );
	ring.sheetDim = dim;
	ring.prefix = QStringLiteral( "TerrainLOD" );

	const int blocksBeforeTerrain = nif->getBlockCount();
	QString terrErr;
	if ( !nifAppendLodlFarRings( nif, iRoot, lodlPath, shift, rings, 0, &terrErr ) || !ring.built )
		return res;

	res.attached = true;
	res.lodlPath = lodlPath;
	res.terrainShapes = ring.shapes;
	res.terrainVerts = ring.verts;
	res.sheetTiles = ring.sheetTiles;
	res.sheetFile = ring.sheetFile;

	// Optional shared 2D terrain lightmap (<wsLabel>.<dim>.<cx>.<cy>_le.dds):
	// Only bind if the appended .lodl terrain tile UVs span [0,1] over the chunk (un-sheeted single tile).
	// When VT .lodt sheets are bound, tile UVs are VT-tile-local and inset by uvBias..uvBias+uvScale.
	const QString leFile = QStringLiteral( "%1.%2.%3.%4_le.dds" )
		.arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );
	const QFileInfo leInfo( QDir( lodhDir ).filePath( leFile ) );
	if ( leInfo.exists() && leInfo.isFile() ) {
		if ( ring.sheetTiles > 0 ) {
			res.leStatus = QStringLiteral( "skipped(vt_uv_inset)" );
		} else if ( ring.shapes == 1 ) {
			const QString leResolved = QDir::toNativeSeparators(
				QDir( dataRoot ).relativeFilePath( leInfo.absoluteFilePath() ) );
			int bound = 0;
			for ( int b = blocksBeforeTerrain; b < nif->getBlockCount(); b++ ) {
				const QModelIndex iS = nif->getBlockIndex( b );
				if ( !nif->blockInherits( iS, "BSTriShape" ) )
					continue;
				const QModelIndex iSh = nif->getBlockIndex( nif->getLink( iS, "Shader Property" ) );
				if ( !iSh.isValid() || !nif->isNiBlock( iSh, "BSLightingShaderProperty" ) )
					continue;
				const QModelIndex iTexSet = nif->getBlockIndex( nif->getLink( iSh, "Texture Set" ) );
				if ( !iTexSet.isValid() )
					continue;
				if ( nif->get<uint>( iTexSet, "Num Textures" ) < 3u ) {
					nif->set<uint>( iTexSet, "Num Textures", 10u );
					nif->updateArraySize( iTexSet, "Textures" );
				}
				const QModelIndex iTexArr = nif->getIndex( iTexSet, "Textures" );
				if ( !iTexArr.isValid() )
					continue;
				if ( nif->get<QString>( nif->getIndex( iTexArr, 2 ) ).isEmpty() ) {
					nif->set<QString>( nif->getIndex( iTexArr, 2 ), leResolved );
					nif->set<quint32>( iSh, "Shader Type", 2U );
					nif->set<quint32>( iSh, "Shader Flags 1", nif->get<quint32>( iSh, "Shader Flags 1" ) | 0x400000U );
					nif->set<quint32>( iSh, "Shader Flags 2", nif->get<quint32>( iSh, "Shader Flags 2" ) | 0x40U );
					nif->set<Color3>( iSh, "Emissive Color", Color3( 1.0f, 1.0f, 1.0f ) );
					nif->set<float>( iSh, "Emissive Multiple", 1.0f );
					bound++;
				}
			}
			res.leStatus = bound > 0 ? QStringLiteral( "bound(%1)" ).arg( bound ) : QStringLiteral( "already_set" );
		} else {
			res.leStatus = QStringLiteral( "skipped(multi_tile_%1)" ).arg( ring.shapes );
		}
	}

	// 2. Append .lodl water and register shapes with FusionSkope's Native Cell Water renderer
	std::vector<LodlFarWater> waterRings( 1 );
	LodlFarWater & wr = waterRings[0];
	wr.x0 = x0;
	wr.y0 = y0;
	wr.x1 = x1;
	wr.y1 = y1;
	wr.noCut = true;
	wr.texels = 4;
	wr.prefix = QStringLiteral( "WaterLOD" );

	// Clear any stale water lookup so farMask=false renders immediately with full waves/reflections/foam
	wwCellWaterInfoSet( nif, QString() );
	QString waterErr;
	if ( nifAppendLodlFarWater( nif, iRoot, lodlPath, shift, waterRings, &waterErr ) ) {
		res.waterShapes = wr.shapes;
		res.waterQuads = wr.quads;
		res.waterBodies = wr.bodies.size();
		const WwWaterRecord baseRec = defaultLodhWaterRecord();
		for ( const auto & [block, form] : wr.blocks ) {
			WwWaterRecord rec = baseRec;
			rec.form = form ? form : 1u;
			wwCellWaterShape( nif, block, rec, /*farMask=*/false );
		}
	}

	// 3. Populate 256x256 WwFogTerrGrid from .lodl terrain + water heights for Volumetric Fog
	LodtFile lodlFile;
	QString openErr;
	if ( lodlFile.open( lodlPath, &openErr ) ) {
		lodlFile.setBlockCacheSize( 256 );
		if ( lodlFile.hasDefaultWater() && lodlFile.defaultWaterType() != 0 )
			wwCellWaterSetDefault( nif, lodlFile.defaultWaterType() );

		constexpr int kGridN = 256;
		constexpr float kNoHeight = -1.0e30f;
		const double span = double( dim ) * 4096.0;
		const double cellSize = span / double( kGridN );
		const double gridX0 = double( x0 ) * 4096.0 - double( shift[0] );
		const double gridY0 = double( y0 ) * 4096.0 - double( shift[1] );
		std::vector<float> terrH( size_t( kGridN ) * size_t( kGridN ), kNoHeight );
		std::vector<float> waterH( size_t( kGridN ) * size_t( kGridN ), kNoHeight );

		const int spc = std::max( 1, lodlFile.samplesPerCell() );
		const int minX = lodlFile.cellMinX();
		const int minY = lodlFile.cellMinY();
		const int maxGx = std::max( 0, lodlFile.cellsX() * spc - 1 );
		const int maxGy = std::max( 0, lodlFile.cellsY() * spc - 1 );
		const int bodyS = lodlFile.bodyIdSamples();
		const bool hasBodies = lodlFile.bodyCount() > 0 && bodyS > 0;
		const int maxBx = hasBodies ? std::max( 0, lodlFile.cellsX() * bodyS - 1 ) : 0;
		const int maxBy = hasBodies ? std::max( 0, lodlFile.cellsY() * bodyS - 1 ) : 0;
		int terrSamples = 0;
		int waterSamples = 0;

		for ( int j = 0; j < kGridN; j++ ) {
			const double wy = double( y0 ) * 4096.0 + ( double( j ) + 0.5 ) * cellSize;
			const double cyF = wy / 4096.0 - double( minY );
			const int gy = std::clamp( int( std::floor( cyF * double( spc ) ) ), 0, maxGy );
			const int by = hasBodies ? std::clamp( int( std::floor( cyF * double( bodyS ) ) ), 0, maxBy ) : 0;
			for ( int i = 0; i < kGridN; i++ ) {
				const double wx = double( x0 ) * 4096.0 + ( double( i ) + 0.5 ) * cellSize;
				const double cxF = wx / 4096.0 - double( minX );
				const int gx = std::clamp( int( std::floor( cxF * double( spc ) ) ), 0, maxGx );
				const size_t idx = size_t( j ) * size_t( kGridN ) + size_t( i );
				terrH[idx] = lodlFile.height( gx, gy ) - shift[2];
				terrSamples++;
				if ( hasBodies ) {
					const int bx = std::clamp( int( std::floor( cxF * double( bodyS ) ) ), 0, maxBx );
					float wz = 0.0f;
					if ( lodlFile.waterSurfaceAt( bx, by, wz ) ) {
						waterH[idx] = wz - shift[2];
						waterSamples++;
					}
				}
			}
		}

		if ( terrSamples > 0 ) {
			const int wet = ( waterSamples > 0 ) ? wwFogTerrainWaterMerge( terrH, waterH, kNoHeight ) : 0;
			WwFogTerrGrid fg;
			const double sigma = std::max( cellSize, kFogTerrSigma );
			wwFogTerrainLowpass( terrH, kGridN, cellSize, gridX0, gridY0, kNoHeight, sigma, fg, cellSize );
			fg.shapes = int( res.terrainShapes );
			fg.water = res.waterShapes;
			fg.wet = wet;
			res.fogGridN = fg.nx;
			res.fogWetTexels = wet;
			wwFogTerrainPublish( std::move( fg ) );
		}
	}

	// 4. Append ONLY trees from <wsLabel>.lodi beside <wsLabel>.lodl (never buildings/rocks)
	const QFileInfo lodiInfo( QDir( QFileInfo( lodlPath ).absolutePath() ).filePath( wsLabel + QStringLiteral( ".lodi" ) ) );
	if ( lodiInfo.exists() && lodiInfo.isFile() ) {
		LodiSceneSpec lodiSpec;
		lodiSpec.x0 = x0;
		lodiSpec.y0 = y0;
		lodiSpec.x1 = x1;
		lodiSpec.y1 = y1;
		lodiSpec.haveRegion = true;
		lodiSpec.level = 0;
		lodiSpec.valid = true;
		lodiSpec.treesOnly = true;
		lodiSpec.sway = true;
		lodiSpec.sideMesh = true;
		lodiSpec.mergeBases = true;
		lodiSpec.instanced = true;
		lodiSpec.namePrefix = QStringLiteral( "TreesLOD " );
		lodiSpec.shift[0] = shift[0];
		lodiSpec.shift[1] = shift[1];
		lodiSpec.shift[2] = shift[2];

		QString lodiErr;
		LodiAppendCounts lodiCounts;
		if ( nifAppendLodiObjects( nif, iRoot, lodiInfo.absoluteFilePath(), lodiSpec, &lodiErr, nullptr, &lodiCounts ) ) {
			res.lodiPath = lodiInfo.absoluteFilePath();
			res.treePlaced = lodiCounts.placed;
			res.treeShapes = lodiCounts.shapes;
		}
	}

	return res;
}

struct BtrAttachResult
{
	bool attached = false;
	qint32 btrRootBlock = -1;
	int terrainShapes = 0;
	int waterShapes = 0;
	int fogGridN = 0;
	int fogWetTexels = 0;
	QString btrPath;
};

BtrAttachResult attachMatchingBtrAndFogGrid( NifModel * nif, const LodhChunkData & chunk,
	const QString & dataRoot, const QString & lodhDir, const QString & wsLabel )
{
	BtrAttachResult res;
	const QString btrPath = findMatchingBtr( dataRoot, lodhDir, wsLabel, chunk.dim, chunk.cx, chunk.cy );
	if ( btrPath.isEmpty() )
		return res;

	QFile btrFile( btrPath );
	if ( !btrFile.open( QIODevice::ReadOnly ) )
		return res;

	NifModel src;
	const bool loaded = src.load( btrFile, btrPath.toLocal8Bit().constData() );
	src.resetState();
	if ( !loaded || src.getBlockCount() <= 0 )
		return res;

	const Vector3 btrOffset(
		float( chunk.cx ) * 4096.0f - chunk.chunkOrigin[0],
		float( chunk.cy ) * 4096.0f - chunk.chunkOrigin[1],
		-chunk.chunkOrigin[2] );

	// Collect all BSTriShape-derived blocks in the .BTR
	QList<int> shapeBlocks;
	std::vector<bool> isWater;
	for ( int b = 0; b < src.getBlockCount(); b++ ) {
		const QModelIndex iBlk = src.getBlockIndex( b );
		if ( src.blockInherits( iBlk, "BSTriShape" ) ) {
			shapeBlocks.append( b );
			isWater.push_back( btrShapeIsWater( src, iBlk ) );
		}
	}
	if ( shapeBlocks.isEmpty() )
		return res;

	// Rasterize terrain + water into a low-pass WwFogTerrGrid in .lodh chunk-local coordinates
	constexpr int kGridN = 256;
	constexpr float kNoHeight = -1.0e30f;
	const double span = double( std::max( 1, int( chunk.dim ) ) ) * 4096.0;
	const double cellSize = span / double( kGridN );
	const double gridX0 = double( btrOffset[0] );
	const double gridY0 = double( btrOffset[1] );
	std::vector<float> terrH( size_t( kGridN ) * size_t( kGridN ), kNoHeight );
	std::vector<float> waterH( size_t( kGridN ) * size_t( kGridN ), kNoHeight );
	int terrCount = 0;
	int waterCount = 0;

	for ( int si = 0; si < shapeBlocks.size(); si++ ) {
		const QModelIndex iS = src.getBlockIndex( shapeBlocks[si] );
		const quint32 nv = src.get<quint32>( iS, "Num Vertices" );
		const QModelIndex iVD = src.getIndex( iS, "Vertex Data" );
		const QModelIndex iTri = src.getIndex( iS, "Triangles" );
		if ( !nv || !iVD.isValid() || !iTri.isValid() )
			continue;
		const QVector<Triangle> tris = src.getArray<Triangle>( iTri );
		if ( tris.isEmpty() )
			continue;
		const Transform xf = btrWorldTransform( src, iS );
		const BSVertexDesc vdesc = src.get<BSVertexDesc>( iS, "Vertex Desc" );
		const quint16 vflags = quint16( ( vdesc.Value() >> 44 ) & 0xFFFF );
		const bool fullPrec = ( vflags & VF_FULLPREC ) != 0;

		std::vector<Vector3> pts( nv );
		for ( quint32 vi = 0; vi < nv; vi++ ) {
			const QModelIndex row = src.index( int( vi ), 0, iVD );
			const Vector3 loc = fullPrec ? src.get<Vector3>( row, "Vertex" ) : Vector3( src.get<HalfVector3>( row, "Vertex" ) );
			pts[vi] = ( xf * loc ) + btrOffset;
		}
		std::vector<float> & dstGrid = isWater[size_t( si )] ? waterH : terrH;
		for ( const Triangle & t : tris ) {
			if ( t.v1() >= nv || t.v2() >= nv || t.v3() >= nv )
				continue;
			rasterTriToHeightGrid( pts[t.v1()], pts[t.v2()], pts[t.v3()], dstGrid, kGridN, gridX0, gridY0, cellSize );
		}
		if ( isWater[size_t( si )] )
			waterCount++;
		else
			terrCount++;
	}

	if ( terrCount > 0 || waterCount > 0 ) {
		const int wet = ( waterCount > 0 ) ? wwFogTerrainWaterMerge( terrH, waterH, kNoHeight ) : 0;
		WwFogTerrGrid fg;
		const double sigma = std::max( cellSize, kFogTerrSigma );
		wwFogTerrainLowpass( terrH, kGridN, cellSize, gridX0, gridY0, kNoHeight, sigma, fg, cellSize );
		fg.shapes = terrCount;
		fg.water = waterCount;
		fg.wet = wet;
		res.fogGridN = fg.nx;
		res.fogWetTexels = wet;
		wwFogTerrainPublish( std::move( fg ) );
	}

	// Wave 235: Look for shared 2D terrain lightmap (<wsLabel>.<dim>.<cx>.<cy>_le.dds) beside the .lodh
	const QString leFile = QStringLiteral( "%1.%2.%3.%4_le.dds" )
		.arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );
	QString leResolved;
	{
		const QFileInfo leInfo( QDir( lodhDir ).filePath( leFile ) );
		if ( leInfo.exists() && leInfo.isFile() )
			leResolved = QDir::toNativeSeparators( QDir( dataRoot ).relativeFilePath( leInfo.absoluteFilePath() ) );
	}

	// Fix up shaders for NifSkope preview (matching cellfarvanilla.cpp):
	// 1. Retype Land Shader Type 18 (LOD landscape) to 0 + Model_Space_Normals (or 2 = ST_GlowShader when _le.dds exists)
	// 2. Replace BSEffectShaderProperty on Water with a clean BSLightingShaderProperty
	for ( int si = 0; si < shapeBlocks.size(); si++ ) {
		const QModelIndex iS = src.getBlockIndex( shapeBlocks[si] );
		const QModelIndex iSh = src.getBlockIndex( src.getLink( iS, "Shader Property" ) );
		if ( !isWater[size_t( si )] ) {
			if ( iSh.isValid() && src.isNiBlock( iSh, "BSLightingShaderProperty" ) ) {
				if ( src.get<quint32>( iSh, "Shader Type" ) == 18u ) {
					src.set<quint32>( iSh, "Shader Type", 0u );
					src.set<quint32>( iSh, "Shader Flags 1", ( src.get<quint32>( iSh, "Shader Flags 1" ) | 0x1000u ) & ~0x1u );
					src.set<quint32>( iSh, "Shader Flags 2", src.get<quint32>( iSh, "Shader Flags 2" ) | 0x2u );
				}
				if ( !leResolved.isEmpty() ) {
					const QModelIndex iTexSet = src.getBlockIndex( src.getLink( iSh, "Texture Set" ) );
					if ( iTexSet.isValid() ) {
						if ( src.get<uint>( iTexSet, "Num Textures" ) < 3u ) {
							src.set<uint>( iTexSet, "Num Textures", 10u );
							src.updateArraySize( iTexSet, "Textures" );
						}
						const QModelIndex iTexArr = src.getIndex( iTexSet, "Textures" );
						if ( iTexArr.isValid() ) {
							src.set<QString>( src.getIndex( iTexArr, 2 ), leResolved );
							src.set<quint32>( iSh, "Shader Type", 2U ); // ST_GlowShader
							src.set<quint32>( iSh, "Shader Flags 1", src.get<quint32>( iSh, "Shader Flags 1" ) | 0x400000U ); // SLSF1_Own_Emit
							src.set<quint32>( iSh, "Shader Flags 2", src.get<quint32>( iSh, "Shader Flags 2" ) | 0x40U ); // SLSF2_Glow_Map
							src.set<Color3>( iSh, "Emissive Color", Color3( 1.0f, 1.0f, 1.0f ) );
							src.set<float>( iSh, "Emissive Multiple", 1.0f );
						}
					}
				}
			}
		} else if ( !iSh.isValid() || src.isNiBlock( iSh, "BSEffectShaderProperty" ) ) {
			const QModelIndex iShader = src.insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
			src.set<quint32>( iShader, "Shader Type", 0u );
			src.set<quint32>( iShader, "Shader Flags 1", 2151677953U );
			src.set<quint32>( iShader, "Shader Flags 2", 0x21U );
			const QModelIndex iTexSet = src.insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
			src.setLink( iShader, "Texture Set", src.getBlockNumber( iTexSet ) );
			src.set<uint>( iTexSet, "Num Textures", 10 );
			src.updateArraySize( iTexSet, "Textures" );
			const QModelIndex iTexArr = src.getIndex( iTexSet, "Textures" );
			src.set<QString>( src.getIndex( iTexArr, 0 ), QStringLiteral( "#FF1B3B48" ) );
			src.set<QString>( src.getIndex( iTexArr, 1 ), QStringLiteral( "#FFFF8080" ) );
			src.setLink( iS, "Shader Property", src.getBlockNumber( iShader ) );
		}
	}

	// Offset BTR root into .lodh chunk-local space before moving blocks
	const QModelIndex iSrcRoot = src.getBlockIndex( 0 );
	if ( iSrcRoot.isValid() && src.blockInherits( iSrcRoot, "NiAVObject" ) ) {
		const Vector3 t0 = src.get<Vector3>( iSrcRoot, "Translation" );
		src.set<Vector3>( iSrcRoot, "Translation", t0 + btrOffset );
	}

	const QMap<qint32, qint32> blockMap = src.moveAllNiBlocks( nif, false );
	const qint32 mappedRoot = blockMap.value( 0, -1 );
	if ( mappedRoot < 0 )
		return res;

	nif->set<QString>( nif->getBlockIndex( mappedRoot ), "Name", QStringLiteral( "TerrainLOD" ) );

	const WwWaterRecord waterRec = defaultLodhWaterRecord();
	int tIdx = 0;
	int wIdx = 0;
	for ( int si = 0; si < shapeBlocks.size(); si++ ) {
		const qint32 mappedShape = blockMap.value( shapeBlocks[si], -1 );
		if ( mappedShape < 0 )
			continue;
		const QModelIndex iMapped = nif->getBlockIndex( mappedShape );
		if ( isWater[size_t( si )] ) {
			const QString wName = ( wIdx == 0 ) ? QStringLiteral( "WaterLOD" ) : QStringLiteral( "WaterLOD_%1" ).arg( wIdx );
			nif->set<QString>( iMapped, "Name", wName );
			wwCellWaterShape( nif, mappedShape, waterRec );
			wIdx++;
		} else {
			const QString tName = ( tIdx == 0 ) ? QStringLiteral( "TerrainLOD" ) : QStringLiteral( "TerrainLOD_%1" ).arg( tIdx );
			nif->set<QString>( iMapped, "Name", tName );
			tIdx++;
		}
	}

	res.attached = true;
	res.btrRootBlock = mappedRoot;
	res.terrainShapes = tIdx;
	res.waterShapes = wIdx;
	res.btrPath = btrPath;
	return res;
}

}  // namespace

bool nifCreateLodhScene( NifModel * nif, const QString & filePath, QString * errorOut, QStringList * notesOut )
{
	auto fail = [errorOut]( const QString & msg ) {
		if ( errorOut )
			*errorOut = msg;
		return false;
	};
	if ( !nif )
		return fail( QStringLiteral( "lodh: null NifModel" ) );

	LodhChunkData chunk;
	if ( !lodhRead( filePath, chunk, errorOut ) )
		return false;

	if ( !nif->createNew( 0x14020007, 12, 130 ) )
		return fail( QStringLiteral( "lodh: could not create Fallout 4 document" ) );

	const QFileInfo fi( filePath );
	const QString lodhDir = fi.absolutePath();
	const QString dataRoot = findFo4csDataRoot( lodhDir );
	nif->addResourceRoot( dataRoot );
	const QString diffResolved = resolveLodhAsset( dataRoot, lodhDir, chunk.diffPath );
	const QString nrmResolved = resolveLodhAsset( dataRoot, lodhDir, chunk.nrmPath );
	const QString rmaosResolved = resolveLodhAsset( dataRoot, lodhDir, chunk.rmaosPath );
	const QString emisResolved = resolveLodhAsset( dataRoot, lodhDir, chunk.emisPath );
	QString pbrmResolved = resolveLodhAsset( dataRoot, lodhDir, chunk.pbrmPath );
	if ( pbrmResolved.isEmpty() ) {
		const QFileInfo sibPbrm( QDir( lodhDir ).filePath( fi.completeBaseName() + QStringLiteral( ".pbrm" ) ) );
		if ( sibPbrm.exists() && sibPbrm.isFile() )
			pbrmResolved = QDir::toNativeSeparators( QDir( dataRoot ).relativeFilePath( sibPbrm.absoluteFilePath() ) );
	}

	BSVertexDesc desc( kLodhBaseVertexDesc );
	desc.SetFlag( VertexFlags::VF_COLORS );
	desc.ResetAttributeOffsets( 130 );
	const std::uint64_t vertexDesc = desc.Value();

	std::vector<LodhGroup> groups = chunk.groups;
	if ( groups.empty() && !chunk.indices.empty() ) {
		LodhGroup g {};
		g.xespKey = 0u;
		g.firstIndex = 0u;
		g.indexCount = std::uint32_t( chunk.indices.size() );
		groups.push_back( g );
	}

	const QString wsLabel = chunk.worldEdid.isEmpty() ? fi.completeBaseName() : chunk.worldEdid;

	cellMeshClear( nif );
	wwCellWaterBegin( nif );
	nif->holdUpdates( true );
	QModelIndex iRoot = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
	nif->set<QString>( iRoot, "Name",
		QStringLiteral( "%1.%2.%3.%4" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy ) );
	nif->set<quint32>( iRoot, "Flags", 14 );
	nif->set<float>( iRoot, "Scale", 1.0f );

	// One shared BSLightingShaderProperty + BSShaderTextureSet reused across all logical LodhGroup BSTriShapes
	const qint32 sharedShaderBlock = createSharedLodhShader(
		nif, pbrmResolved, diffResolved, nrmResolved, rmaosResolved, emisResolved );

	// Reusable O(1) vertex remap table so each logical LodhGroup becomes ONE native 32-bit indexed BSTriShape
	std::vector<std::int32_t> vertRemap( chunk.vertices.size(), -1 );
	std::vector<std::uint32_t> groupVerts;
	QVector<qint32> rootChildren;

	int shapeCount = 0;
	std::size_t totalTris = 0u;
	std::size_t totalVertsOut = 0u;

	for ( std::size_t gi = 0u; gi < groups.size(); gi++ ) {
		const LodhGroup & grp = groups[gi];
		const std::size_t idxBegin = std::min<std::size_t>( grp.firstIndex, chunk.indices.size() );
		const std::size_t idxEnd = std::min<std::size_t>( idxBegin + grp.indexCount, chunk.indices.size() );
		const std::size_t triCount = ( idxEnd - idxBegin ) / 3u;
		if ( triCount == 0u )
			continue;

		groupVerts.clear();
		QVector<quint32> idx32;
		idx32.reserve( int( triCount * 3u ) );

		for ( std::size_t t = 0u; t < triCount; t++ ) {
			const std::size_t base = idxBegin + t * 3u;
			const std::uint32_t s0 = chunk.indices[base + 0u];
			const std::uint32_t s1 = chunk.indices[base + 1u];
			const std::uint32_t s2 = chunk.indices[base + 2u];
			if ( s0 >= chunk.vertices.size() || s1 >= chunk.vertices.size() || s2 >= chunk.vertices.size() )
				continue;
			const std::uint32_t srcIdx[3] = { s0, s1, s2 };
			for ( int k = 0; k < 3; k++ ) {
				const std::uint32_t sv = srcIdx[k];
				std::int32_t mapped = vertRemap[sv];
				if ( mapped < 0 ) {
					mapped = std::int32_t( groupVerts.size() );
					vertRemap[sv] = mapped;
					groupVerts.push_back( sv );
				}
				idx32.append( quint32( mapped ) );
			}
		}

		// Reset only touched remap entries in O(groupVerts.size())
		for ( const std::uint32_t sv : groupVerts )
			vertRemap[sv] = -1;

		if ( groupVerts.empty() || idx32.isEmpty() )
			continue;

		const int nv = int( groupVerts.size() );
		QSharedPointer<CellMesh> cm( new CellMesh );
		cm->withColour = true;
		cm->verts.resize( nv );
		cm->norms.resize( nv );
		cm->tangents.resize( nv );
		cm->bitangents.resize( nv );
		cm->coords.resize( nv );
		cm->colors.resize( nv );
		cm->indices32 = std::move( idx32 );

		Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f );
		Vector3 hi( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( int v = 0; v < nv; v++ ) {
			const LodhVertex & lv = chunk.vertices[groupVerts[std::size_t( v )]];
			const Vector3 pos( lv.pos[0], lv.pos[1], lv.pos[2] );
			for ( int k = 0; k < 3; k++ ) {
				lo[k] = std::min( lo[k], pos[k] );
				hi[k] = std::max( hi[k], pos[k] );
			}
			float nx = 0.0f, ny = 0.0f, nz = 1.0f;
			lodhUnpackNormalOct12( lv.nrm, nx, ny, nz );
			float tx = 0.0f, ty = 1.0f, tz = 0.0f, bx = 1.0f, by = 0.0f, bz = 0.0f;
			lodhUnpackTangentRoll( nx, ny, nz, lv.tang, tx, ty, tz, bx, by, bz );
			const float ao = float( lv.ao ) * ( 1.0f / 255.0f );
			const bool isProto = ( lv.pad[0] & 0x04u ) != 0u;

			cm->verts[v] = pos;
			cm->norms[v] = Vector3( nx, ny, nz );
			cm->tangents[v] = Vector3( tx, ty, tz );
			cm->bitangents[v] = Vector3( bx, by, bz );
			cm->coords[v] = Vector2( float( lv.uv[0] ) * ( 1.0f / 65535.0f ),
				float( lv.uv[1] ) * ( 1.0f / 65535.0f ) );
			// Wave 235: Repeated props unpack full RGB565 baked light color in C.rgb + AO in C.a [0..0.95];
			// unique buildings keep C.a = 1.0 so they use per-pixel _rmaos.b / _v.dds / _e.dds.
			if ( isProto ) {
				const quint16 rgb565 = quint16( lv.pad[1] ) | ( quint16( lv.pad[2] ) << 8 );
				const float emR = float( ( rgb565 >> 11 ) & 31U ) * ( 1.0f / 31.0f );
				const float emG = float( ( rgb565 >> 5 ) & 63U ) * ( 1.0f / 63.0f );
				const float emB = float( rgb565 & 31U ) * ( 1.0f / 31.0f );
				cm->colors[v] = Color4( emR, emG, emB, ao * 0.95f );
			} else {
				cm->colors[v] = Color4( 0.0f, 0.0f, 0.0f, 1.0f );
			}
		}

		const QString shapeName = ( grp.xespKey != 0u )
			? QStringLiteral( "xesp_%1_%2" )
				.arg( quint32( grp.xespKey >> 1 ), 8, 16, QLatin1Char( '0' ) )
				.arg( quint32( grp.xespKey & 1u ) )
			: QStringLiteral( "%1_L%2_%3_%4" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );

		QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
		nif->set<QString>( iShape, "Name", shapeName );
		nif->set<quint32>( iShape, "Flags", 14 );
		nif->set<float>( iShape, "Scale", 1.0f );
		nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
		nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
		nif->set<quint32>( iShape, "Num Vertices", 0u );
		nif->set<quint32>( iShape, "Num Triangles", 0u );
		nif->set<quint32>( iShape, "Data Size", 0u );

		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			const Vector3 center = ( lo + hi ) * 0.5f;
			nif->set<Vector3>( iBound, "Center", center );
			nif->set<float>( iBound, "Radius", ( hi - center ).length() );
		}

		cellMeshPut( nif, iShape, cm );
		nif->setLink( iShape, "Shader Property", sharedShaderBlock );
		rootChildren.append( nif->getBlockNumber( iShape ) );

		shapeCount++;
		totalVertsOut += std::size_t( nv );
		totalTris += std::size_t( cm->indices32.size() / 3 );
	}

	for ( const qint32 childBlock : rootChildren )
		addLink( nif, iRoot, QStringLiteral( "Children" ), childBlock );

	const LodlAttachResult lodlRes = attachMatchingLodlAndFogGrid( nif, iRoot, chunk, dataRoot, lodhDir, wsLabel );
	BtrAttachResult btrRes;
	if ( !lodlRes.attached ) {
		btrRes = attachMatchingBtrAndFogGrid( nif, chunk, dataRoot, lodhDir, wsLabel );
		if ( btrRes.attached && btrRes.btrRootBlock >= 0 )
			addLink( nif, iRoot, QStringLiteral( "Children" ), btrRes.btrRootBlock );
	}

	nif->holdUpdates( false );
	nif->updateModel();

	if ( notesOut ) {
		notesOut->append( QStringLiteral( "lodh: %1 dim=%2 chunk=(%3,%4) verts=%5 tris=%6 groups=%7 shapes=%8 idx32=1 pbrm=%9" )
			.arg( wsLabel )
			.arg( chunk.dim )
			.arg( chunk.cx )
			.arg( chunk.cy )
			.arg( qulonglong( totalVertsOut ) )
			.arg( qulonglong( totalTris ) )
			.arg( qulonglong( groups.size() ) )
			.arg( shapeCount )
			.arg( pbrmResolved.isEmpty() ? QStringLiteral( "none" ) : pbrmResolved ) );
		if ( lodlRes.attached ) {
			notesOut->append( QStringLiteral( "lodh lodl: %1 terrain=%2 verts=%3 sheets=%4(%5) le=%6 water=%7(quads=%8,bodies=%9) fogGrid=%10x%10 wet=%11 trees=%12(shapes=%13)" )
				.arg( lodlRes.lodlPath )
				.arg( lodlRes.terrainShapes )
				.arg( lodlRes.terrainVerts )
				.arg( lodlRes.sheetTiles )
				.arg( lodlRes.sheetFile.isEmpty() ? QStringLiteral( "none" ) : lodlRes.sheetFile )
				.arg( lodlRes.leStatus.isEmpty() ? QStringLiteral( "none" ) : lodlRes.leStatus )
				.arg( lodlRes.waterShapes )
				.arg( lodlRes.waterQuads )
				.arg( lodlRes.waterBodies )
				.arg( lodlRes.fogGridN )
				.arg( lodlRes.fogWetTexels )
				.arg( lodlRes.treePlaced )
				.arg( lodlRes.treeShapes ) );
		} else if ( btrRes.attached ) {
			notesOut->append( QStringLiteral( "lodh btr: %1 terrain=%2 water=%3 fogGrid=%4x%4 wet=%5" )
				.arg( btrRes.btrPath )
				.arg( btrRes.terrainShapes )
				.arg( btrRes.waterShapes )
				.arg( btrRes.fogGridN )
				.arg( btrRes.fogWetTexels ) );
		}
	}
	return true;
}
