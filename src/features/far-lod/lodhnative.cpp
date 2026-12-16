/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "lodhnative.h"
#include "lodhfile.h"
#include "lodgenlayout.h"

#include "cellmesh.h"
#include "model/nifmodel.h"
#include "spells/blocks.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <cstdint>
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

			cm->verts[v] = pos;
			cm->norms[v] = Vector3( nx, ny, nz );
			cm->tangents[v] = Vector3( tx, ty, tz );
			cm->bitangents[v] = Vector3( bx, by, bz );
			cm->coords[v] = Vector2( float( lv.uv[0] ) * ( 1.0f / 65535.0f ),
				float( lv.uv[1] ) * ( 1.0f / 65535.0f ) );
			cm->colors[v] = Color4( ao, ao, ao, 1.0f );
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
	}
	return true;
}
