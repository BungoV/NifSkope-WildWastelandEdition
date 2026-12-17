/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "lodhnative.h"
#include "impostorchunk.h"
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
#include "gl/celllights.h"
#include "gl/fogterrain.h"
#include "io/pbrmfile.h"
#include "model/nifmodel.h"
#include "spells/blocks.h"
#include "wwswitch.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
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

	auto tryFile = []( const QString & path ) -> QString {
		if ( path.isEmpty() )
			return QString();
		const QFileInfo cfi( path );
		if ( cfi.exists() && cfi.isFile() )
			return cfi.absoluteFilePath();
		return QString();
	};
	auto tryRoot = [&]( const QString & root ) -> QString {
		if ( root.isEmpty() )
			return QString();
		return tryFile( QDir( root ).filePath( relUnderFo4cs ) );
	};

	// (a) dataRoot/FO4CSLOD/<wsLabel>/<wsLabel>.lodl
	// (b) <lodhDir>/../<wsLabel>.lodl and <lodhDir>/<wsLabel>.lodl
	const QString directCandidates[3] = {
		QDir( dataRoot ).filePath( relUnderFo4cs ),
		QDir( lodhDir ).filePath( QStringLiteral( "../%1" ).arg( fileLodl ) ),
		QDir( lodhDir ).filePath( fileLodl ),
	};
	for ( const QString & cand : directCandidates ) {
		if ( const QString hit = tryFile( cand ); !hit.isEmpty() )
			return hit;
	}

	// (c) Every folder in Game::GameManager::folders(Game::FALLOUT_4)
	const QStringList fo4Folders = Game::GameManager::folders( Game::FALLOUT_4 );
	for ( const QString & folder : fo4Folders ) {
		if ( const QString hit = tryRoot( folder ); !hit.isEmpty() )
			return hit;
	}

	QSet<QString> scannedModsRoots;
	auto scanModsDir = [&]( const QString & modsDirPath ) -> QString {
		if ( modsDirPath.isEmpty() )
			return QString();
		const QDir modsDir( modsDirPath );
		if ( !modsDir.exists() )
			return QString();
		const QString key = QDir::cleanPath( modsDir.absolutePath() ).toLower();
		if ( scannedModsRoots.contains( key ) )
			return QString();
		scannedModsRoots.insert( key );

		// Prioritize Fo4CS_Bakes first before scanning remaining MO2 mods
		if ( const QString hit = tryRoot( modsDir.filePath( QStringLiteral( "Fo4CS_Bakes" ) ) ); !hit.isEmpty() )
			return hit;
		const QStringList subDirs = modsDir.entryList( QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name );
		for ( const QString & sub : subDirs ) {
			if ( sub.compare( QLatin1String( "Fo4CS_Bakes" ), Qt::CaseInsensitive ) == 0 )
				continue;
			if ( const QString hit = tryRoot( modsDir.filePath( sub ) ); !hit.isEmpty() )
				return hit;
		}
		return QString();
	};

	// (d) QSettings keys for LODGen output / MO2 mods
	const QSettings settings;
	const QString lodgenOut = settings.value( QStringLiteral( "LodGeneration/output" ) ).toString().trimmed();
	if ( !lodgenOut.isEmpty() ) {
		if ( const QString hit = tryRoot( lodgenOut ); !hit.isEmpty() )
			return hit;
		if ( const QString hit = tryFile( QDir( lodgenOut ).filePath( QStringLiteral( "%1/%2" ).arg( wsLabel, fileLodl ) ) ); !hit.isEmpty() )
			return hit;
	}
	const QString mo2Mods = settings.value( QStringLiteral( "LodGeneration/mo2Mods" ) ).toString().trimmed();
	if ( const QString hit = scanModsDir( mo2Mods ); !hit.isEmpty() )
		return hit;

	// (e) Sibling mod folders of any configured Fallout 4 folder inside an MO2 mods/ root
	for ( const QString & folder : fo4Folders ) {
		QDir parentDir( folder );
		if ( parentDir.cdUp() && parentDir.dirName().compare( QLatin1String( "mods" ), Qt::CaseInsensitive ) == 0 ) {
			if ( const QString hit = scanModsDir( parentDir.absolutePath() ); !hit.isEmpty() )
				return hit;
		}
	}

	// (f) Well-known MO2 mods root fallback (prioritizes Fo4CS_Bakes)
	if ( const QString hit = scanModsDir( QStringLiteral( "E:/Projects/Fallout 4 Mods/mods" ) ); !hit.isEmpty() )
		return hit;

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
	int treeCards = 0;
	int terrainPbrmCount = 0;
};

// Wave 239: Write a lightweight session .pbrm v6 sidecar for a .lodl/.lodt terrain tile so terrain
// renders through the exact same OpenPBR shader (pbrm_default_ps.hlsl + hasModelSpaceNormals) as .lodh buildings.
bool writeLodlTerrainPbrmV6( const QString & outPath, const QString & texBc, const QString & texN,
	const QString & texRmaos, bool hasRmaos, const QString & texLe, bool hasLe )
{
	auto makeSlot = []( bool enabled, const QString & path, const QJsonObject & vals ) {
		QJsonObject o;
		o.insert( QStringLiteral( "enabled" ), enabled );
		o.insert( QStringLiteral( "path" ), path );
		o.insert( QStringLiteral( "values" ), vals );
		return o;
	};
	QJsonObject vBase;
	vBase.insert( QStringLiteral( "base_color_override" ), false );
	vBase.insert( QStringLiteral( "geometry_opacity_override" ), true );
	vBase.insert( QStringLiteral( "geometry_opacity" ), 1.0 );

	QJsonObject vNorm;
	vNorm.insert( QStringLiteral( "geometry_normal_override" ), false );
	vNorm.insert( QStringLiteral( "geometry_normal_strength" ), 1.0 );

	// v2 .lodt ROLE_MASK (_rmaos) has R=roughness, G=metallic, B=skyAO, A=groundCover (NOT specular weight),
	// so override specular_weight = 0.5 to prevent groundCover from zeroing out terrain specular!
	QJsonObject vRmaos;
	vRmaos.insert( QStringLiteral( "specular_roughness_override" ), !hasRmaos );
	vRmaos.insert( QStringLiteral( "specular_roughness" ), 0.78 );
	vRmaos.insert( QStringLiteral( "base_metalness_override" ), !hasRmaos );
	vRmaos.insert( QStringLiteral( "base_metalness" ), 0.0 );
	vRmaos.insert( QStringLiteral( "ambient_occlusion_override" ), !hasRmaos );
	vRmaos.insert( QStringLiteral( "ambient_occlusion" ), 1.0 );
	vRmaos.insert( QStringLiteral( "rmaos_alpha_carries" ), QStringLiteral( "Specular Weight" ) );
	vRmaos.insert( QStringLiteral( "specular_weight_override" ), true );
	vRmaos.insert( QStringLiteral( "specular_weight" ), 0.5 );

	QJsonObject vEmis;
	vEmis.insert( QStringLiteral( "emission_color_override" ), !hasLe );
	vEmis.insert( QStringLiteral( "emission_luminance" ), hasLe ? 100.0 : 0.0 );
	vEmis.insert( QStringLiteral( "emission_mask_override" ), true );
	vEmis.insert( QStringLiteral( "emission_mask" ), 1.0 );

	QJsonObject uv;
	uv.insert( QStringLiteral( "primaryBaseColor" ), makeSlot( true, texBc, vBase ) );
	uv.insert( QStringLiteral( "primaryNormal" ), makeSlot( !texN.isEmpty(), texN, vNorm ) );
	uv.insert( QStringLiteral( "primaryRmaos" ), makeSlot( hasRmaos, hasRmaos ? texRmaos : QString(), vRmaos ) );
	uv.insert( QStringLiteral( "primaryEmissive" ), makeSlot( hasLe, hasLe ? texLe : QString(), vEmis ) );

	QJsonObject root;
	root.insert( QStringLiteral( "schema" ), QStringLiteral( "FO4.PBRM.Material" ) );
	root.insert( QStringLiteral( "schemaVersion" ), 6 );
	root.insert( QStringLiteral( "shader" ), QStringLiteral( "Standard" ) );
	root.insert( QStringLiteral( "primaryUv" ), uv );

	const QByteArray json = QJsonDocument( root ).toJson( QJsonDocument::Compact );
	QByteArray bytes;
	bytes.reserve( 12 + json.size() );
	bytes.append( "PBRM", 4 );
	const quint32 ver = 6U;
	const quint32 len = quint32( json.size() );
	char hdr[8];
	hdr[0] = char( ver & 0xFF ); hdr[1] = char( ( ver >> 8 ) & 0xFF );
	hdr[2] = char( ( ver >> 16 ) & 0xFF ); hdr[3] = char( ( ver >> 24 ) & 0xFF );
	hdr[4] = char( len & 0xFF ); hdr[5] = char( ( len >> 8 ) & 0xFF );
	hdr[6] = char( ( len >> 16 ) & 0xFF ); hdr[7] = char( ( len >> 24 ) & 0xFF );
	bytes.append( hdr, 8 );
	bytes.append( json );

	const PbrmMaterial check = pbrmParse( bytes );
	if ( !check.ok || check.unsupported )
		return false;

	const QFileInfo fi( outPath );
	QDir().mkpath( fi.absolutePath() );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly ) )
		return false;
	return f.write( bytes ) == bytes.size();
}

LodlAttachResult attachMatchingLodlAndFogGrid( NifModel * nif, const QModelIndex & iRoot,
	const LodhChunkData & chunk, const QString & dataRoot, const QString & lodhDir, const QString & wsLabel )
{
	LodlAttachResult res;
	const QString lodlPath = findMatchingLodl( dataRoot, lodhDir, wsLabel );
	if ( lodlPath.isEmpty() )
		return res;

	// Session-only resource root prepend for the mod folder owning <wsLabel>.lodl (e.g. Fo4CS_Bakes),
	// matching lodtsheets.cpp (NEVER call GameManager::save()), so .lodi tree textures and .lodt sheets resolve cleanly.
	const QString lodlModRoot = findFo4csDataRoot( QFileInfo( lodlPath ).absolutePath() );
	if ( !lodlModRoot.isEmpty() ) {
		nif->addResourceRoot( lodlModRoot );
		QStringList view = Game::GameManager::folders( Game::FALLOUT_4 );
		if ( !view.contains( lodlModRoot, Qt::CaseInsensitive ) ) {
			view.prepend( lodlModRoot );
			Game::GameManager::update_folders( Game::FALLOUT_4, view );
			Game::GameManager::close_resources();
		}
	}

	const float shift[3] = { chunk.chunkOrigin[0], chunk.chunkOrigin[1], chunk.chunkOrigin[2] };
	const int dim = std::max( 1, int( chunk.dim ) );
	const int x0 = int( chunk.cx );
	const int y0 = int( chunk.cy );
	const int x1 = x0 + dim - 1;
	const int y1 = y0 + dim - 1;
	const bool hasMergedTerrain = ( chunk.flags & ( 1u << 4 ) ) != 0u;

	if ( hasMergedTerrain ) {
		// Wave 242A: LOD32 merges terrain directly into the .lodh mesh + sheet (1 draw call);
		// skip nifAppendLodlFarRings while still attaching .lodl water, fog heightfield, and .lodi trees.
		res.attached = true;
		res.lodlPath = lodlPath;
	} else {
	// 1. Append .lodl + .lodt terrain for [cx, cy]..[cx+dim-1, cy+dim-1]
	std::vector<LodlFarRing> rings( 1 );
	LodlFarRing & ring = rings[0];
	ring.x0 = x0;
	ring.y0 = y0;
	ring.x1 = x1;
	ring.y1 = y1;
	// Keep cx0..cx1 equal to [x0..x1] because nifAppendLodlFarRings takes qMin(r.x0, cx0)/qMax(r.x1, cx1);
	// noCut = true disables the inner cut everywhere in btdterrain.cpp.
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
	if ( !nifAppendLodlFarRings( nif, iRoot, lodlPath, shift, rings, 0, &terrErr ) || !ring.built ) {
		std::fprintf( stderr, "lodh: nifAppendLodlFarRings failed for %s: %s\n",
			lodlPath.toUtf8().constData(), terrErr.toUtf8().constData() );
		return res;
	}

	res.attached = true;
	res.lodlPath = lodlPath;
	res.terrainShapes = ring.shapes;
	res.terrainVerts = ring.verts;
	res.sheetTiles = ring.sheetTiles;
	res.sheetFile = ring.sheetFile;

	// Optional shared 2D terrain lightmap (<wsLabel>.<dim>.<cx>.<cy>_le.dds):
	const QString leFile = QStringLiteral( "%1.%2.%3.%4_le.dds" )
		.arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );
	const QFileInfo leInfo( QDir( lodhDir ).filePath( leFile ) );
	const bool hasLe = leInfo.exists() && leInfo.isFile();
	const QString leResolved = hasLe
		? QDir::toNativeSeparators( QDir( dataRoot ).relativeFilePath( leInfo.absoluteFilePath() ) )
		: QString();

	// Wave 239: Bind a lightweight session .pbrm v6 sidecar on each .lodl terrain shape so terrain
	// renders through OpenPBR (pbrm_default_ps.hlsl + hasModelSpaceNormals) with 100% lighting parity
	// alongside .lodh buildings, sampling per-pixel _bc, _n (MSN), _rmaos (R=rough, G=metal, B=skyAO),
	// and baked streetlamp/spotlight pools (_le.dds) with day/night switching.
	QString sheetCache = wwEnvStr( "WW_LODL_SHEET_CACHE" );
	if ( sheetCache.isEmpty() )
		sheetCache = QDir( QStandardPaths::writableLocation( QStandardPaths::TempLocation ) )
			.absoluteFilePath( QStringLiteral( "nifskope_ww_lodl_sheets" ) );
	if ( !sheetCache.isEmpty() ) {
		nif->addResourceRoot( sheetCache );
		QStringList view = Game::GameManager::folders( Game::FALLOUT_4 );
		if ( !view.contains( sheetCache, Qt::CaseInsensitive ) ) {
			view.prepend( sheetCache );
			Game::GameManager::update_folders( Game::FALLOUT_4, view );
			Game::GameManager::close_resources();
		}
	}

	const int blocksAfterTerrain = nif->getBlockCount();
	int terrainPbrmBound = 0;
	int terrainLeBound = 0;
	for ( int b = blocksBeforeTerrain; b < blocksAfterTerrain; b++ ) {
		const QModelIndex iS = nif->getBlockIndex( b );
		if ( !nif->blockInherits( iS, "BSTriShape" ) )
			continue;
		const QModelIndex iSh = nif->getBlockIndex( nif->getLink( iS, "Shader Property" ) );
		if ( !iSh.isValid() || !nif->isNiBlock( iSh, "BSLightingShaderProperty" ) )
			continue;
		quint32 sf1 = nif->get<quint32>( iSh, "Shader Flags 1" );
		quint32 sf2 = nif->get<quint32>( iSh, "Shader Flags 2" );
		// Keep SLSF1_Model_Space_Normals (0x1000) & ZBuffer_Test (0x80000000); enable SLSF1_Specular (0x1)
		sf1 |= 0x80000001U;
		if ( ring.sheetTiles > 0 )
			sf1 |= 0x1000U;
		sf2 |= 0x3U; // ZBuffer_Write | LOD_Landscape (preserves SLSF2_Vertex_Colors 0x20 if set)
		nif->set<quint32>( iSh, "Shader Flags 1", sf1 );
		nif->set<quint32>( iSh, "Shader Flags 2", sf2 );
		nif->set<Color3>( iSh, "Specular Color", Color3( 1.0f, 1.0f, 1.0f ) );
		nif->set<float>( iSh, "Specular Strength", 0.25f );
		if ( nif->getIndex( iSh, "Smoothness" ).isValid() )
			nif->set<float>( iSh, "Smoothness", 0.22f );
		if ( nif->getIndex( iSh, "Glossiness" ).isValid() )
			nif->set<float>( iSh, "Glossiness", 0.22f );
		if ( nif->getIndex( iSh, "Fresnel Power" ).isValid() )
			nif->set<float>( iSh, "Fresnel Power", 5.0f );

		const QModelIndex iTexSet = nif->getBlockIndex( nif->getLink( iSh, "Texture Set" ) );
		if ( !iTexSet.isValid() )
			continue;
		const QModelIndex iTexArr = nif->getIndex( iTexSet, "Textures" );
		if ( !iTexArr.isValid() )
			continue;
		const QString texBc = nif->get<QString>( nif->getIndex( iTexArr, 0 ) ).trimmed();
		const QString texN = nif->get<QString>( nif->getIndex( iTexArr, 1 ) ).trimmed();
		if ( texBc.isEmpty() || sheetCache.isEmpty() )
			continue;

		QString texRmaos;
		bool hasRmaos = false;
		const int bcPos = texBc.lastIndexOf( QLatin1String( "_bc.dds" ), -1, Qt::CaseInsensitive );
		if ( bcPos >= 0 ) {
			texRmaos = texBc.left( bcPos ) + QStringLiteral( "_rmaos.DDS" );
			const QString diskRmaos = sheetCache + QStringLiteral( "/Textures/" )
				+ QString( texRmaos ).replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) );
			hasRmaos = QFileInfo::exists( diskRmaos );
		}

		// Derive a deterministic tile stem from texBc (e.g. "Commonwealth.VT.8.4.5")
		QString tileStem = QFileInfo( QString( texBc ).replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) ) ).fileName();
		if ( tileStem.endsWith( QLatin1String( "._bc.dds" ), Qt::CaseInsensitive ) )
			tileStem.chop( 8 );
		else if ( tileStem.endsWith( QLatin1String( "_bc.dds" ), Qt::CaseInsensitive ) )
			tileStem.chop( 7 );
		else if ( tileStem.endsWith( QLatin1String( ".dds" ), Qt::CaseInsensitive ) )
			tileStem.chop( 4 );
		if ( tileStem.isEmpty() )
			tileStem = QStringLiteral( "%1_%2_%3_%4_%5" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy ).arg( b );
		if ( hasLe )
			tileStem += QStringLiteral( "_le_%1_%2_%3" ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );

		const QString pbrmRel = QStringLiteral( "Materials\\LODLSheets\\%1.pbrm" ).arg( tileStem );
		const QString pbrmDisk = sheetCache + QStringLiteral( "/Materials/LODLSheets/%1.pbrm" ).arg( tileStem );
		if ( writeLodlTerrainPbrmV6( pbrmDisk, texBc, texN, texRmaos, hasRmaos, leResolved, hasLe ) ) {
			nif->set<QString>( iSh, "Name", pbrmRel );
			terrainPbrmBound++;
			if ( hasLe ) {
				if ( nif->get<uint>( iTexSet, "Num Textures" ) < 3u ) {
					nif->set<uint>( iTexSet, "Num Textures", 10u );
					nif->updateArraySize( iTexSet, "Textures" );
				}
				const QModelIndex iArr2 = nif->getIndex( iTexSet, "Textures" );
				if ( iArr2.isValid() && nif->get<QString>( nif->getIndex( iArr2, 2 ) ).isEmpty() )
					nif->set<QString>( nif->getIndex( iArr2, 2 ), leResolved );
				terrainLeBound++;
			}
		}
	}
	res.terrainPbrmCount = terrainPbrmBound;
	if ( hasLe )
		res.leStatus = terrainLeBound > 0
			? QStringLiteral( "pbrm(%1)" ).arg( terrainLeBound )
			: QStringLiteral( "unbound" );
	}

	// 2. Append .lodl water and register shapes with FusionSkope's Native Cell Water renderer
	std::vector<LodlFarWater> waterRings( 1 );
	LodlFarWater & wr = waterRings[0];
	wr.x0 = x0;
	wr.y0 = y0;
	wr.x1 = x1;
	wr.y1 = y1;
	wr.cx0 = 0;
	wr.cy0 = 0;
	wr.cx1 = -1;
	wr.cy1 = -1;
	wr.noCut = true;
	wr.texels = 4;
	wr.prefix = QStringLiteral( "WaterLOD" );

	// Wave 241: Wire .lodl baked water tables (bed depth, shore distance, flow, body class, sky vis)
	// shifted by chunk.chunkOrigin so chunk-local [0..32768] coordinates sample the exact .lodl world cells.
	wwCellWaterInfoSet( nif, lodlPath );
	wwCellWaterInfoSetOrigin( nif, shift[0], shift[1] );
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

	// 4. Append ONLY trees from <wsLabel>.lodi beside <wsLabel>.lodl (never buildings/rocks).
	// Wave 239: Arm ImpostorChunk octahedral tree impostor cards (Objects/<ws>.LodgenCards.*.lodm)
	// and set instanced = false so fallback tree meshes render as normal BSTriShapes (not unrendered CellMeshInst).
	const QFileInfo lodiInfo( QDir( QFileInfo( lodlPath ).absolutePath() ).filePath( wsLabel + QStringLiteral( ".lodi" ) ) );
	if ( lodiInfo.exists() && lodiInfo.isFile() ) {
		ImpostorChunk::armCellFar( nif, QStringList(), shift, 0.0f, 0.0f, 0.0f, 0, 0, -1, -1, nullptr, nullptr );
		QHash<quint32, int> treeLayer;
		QVector<LodiTreeCard> treeCardsOut;
		const QString objectsDir = QDir( QFileInfo( lodlPath ).absolutePath() ).filePath( QStringLiteral( "Objects" ) );
		ImpostorChunk::cellFarTreeForms( objectsDir, wsLabel, &treeLayer, nullptr );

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
		lodiSpec.instanced = false;
		if ( !treeLayer.isEmpty() ) {
			lodiSpec.treeCardLayer = &treeLayer;
			lodiSpec.treeCardsOut = &treeCardsOut;
		}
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
			if ( !treeCardsOut.isEmpty() )
				res.treeCards = ImpostorChunk::addCellFarTrees( treeCardsOut );
		} else if ( !lodiErr.isEmpty() ) {
			std::fprintf( stderr, "lodh: nifAppendLodiObjects failed for %s: %s\n",
				lodiInfo.absoluteFilePath().toUtf8().constData(), lodiErr.toUtf8().constData() );
		}
	}

	std::fprintf( stderr, "lodh: attached lodl=%s merged_terrain=%d terrain_shapes=%d terrain_pbrm=%d le=%s water_shapes=%d tree_placed=%lld tree_shapes=%lld tree_cards=%d\n",
		res.lodlPath.toUtf8().constData(), hasMergedTerrain ? 1 : 0, int( res.terrainShapes ), res.terrainPbrmCount,
		res.leStatus.toUtf8().constData(), res.waterShapes,
		static_cast<long long>( res.treePlaced ), static_cast<long long>( res.treeShapes ), res.treeCards );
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
	wwCellFarDotsClearLodh( nif );
	ImpostorChunk::forgetCellFar();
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

	// Wave 242A: LOD16/LOD32 chunks drop _rmaos.dds and _v.dds into per-vertex AO (lv.ao) and SkyVis (lv.pad[0]>>3).
	const bool lodVtxAoSkyMode = chunk.rmaosPath.isEmpty() && chunk.skyVisPath.isEmpty();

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
			// Wave 242A: LOD16/LOD32 chunks without _rmaos/_v pack 5-bit SkyVis (pad[0] bits 3..7) in C.r,
			// sentinel (1.0, 1.0) in C.gb, and 8-bit AO (lv.ao) in C.a.
			if ( isProto ) {
				const quint16 rgb565 = quint16( lv.pad[1] ) | ( quint16( lv.pad[2] ) << 8 );
				const float emR = float( ( rgb565 >> 11 ) & 31U ) * ( 1.0f / 31.0f );
				const float emG = float( ( rgb565 >> 5 ) & 63U ) * ( 1.0f / 63.0f );
				const float emB = float( rgb565 & 31U ) * ( 1.0f / 31.0f );
				cm->colors[v] = Color4( emR, emG, emB, ao * 0.95f );
			} else if ( lodVtxAoSkyMode ) {
				const float sv = float( ( lv.pad[0] >> 3 ) & 31u ) * ( 1.0f / 31.0f );
				cm->colors[v] = Color4( sv, 1.0f, 1.0f, ao );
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
	if ( !lodlRes.attached ) {
		std::fprintf( stderr, "lodh: no %s.lodl found; refusing .BTR fallback\n", wsLabel.toUtf8().constData() );
	}

	// Wave 237: Attach batched camera-facing glow sprites for LodhLightDot entries
	const int lightDotSprites = lodhAttachLightDotSprites( nif, iRoot, chunk );
	if ( lightDotSprites > 0 ) {
		std::fprintf( stderr, "lodh: attached %d LodhLightDot glow sprites\n", lightDotSprites );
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
			notesOut->append( QStringLiteral( "lodh lodl: %1 terrain=%2 verts=%3 pbrm=%4 sheets=%5(%6) le=%7 water=%8(quads=%9,bodies=%10) fogGrid=%11x%11 wet=%12 trees=%13(shapes=%14,cards=%15)" )
				.arg( lodlRes.lodlPath )
				.arg( lodlRes.terrainShapes )
				.arg( lodlRes.terrainVerts )
				.arg( lodlRes.terrainPbrmCount )
				.arg( lodlRes.sheetTiles )
				.arg( lodlRes.sheetFile.isEmpty() ? QStringLiteral( "none" ) : lodlRes.sheetFile )
				.arg( lodlRes.leStatus.isEmpty() ? QStringLiteral( "none" ) : lodlRes.leStatus )
				.arg( lodlRes.waterShapes )
				.arg( lodlRes.waterQuads )
				.arg( lodlRes.waterBodies )
				.arg( lodlRes.fogGridN )
				.arg( lodlRes.fogWetTexels )
				.arg( lodlRes.treePlaced )
				.arg( lodlRes.treeShapes )
				.arg( lodlRes.treeCards ) );
		} else {
			notesOut->append( QStringLiteral( "lodh: no %1.lodl found; refusing .BTR fallback" ).arg( wsLabel ) );
		}
	}
	return true;
}
