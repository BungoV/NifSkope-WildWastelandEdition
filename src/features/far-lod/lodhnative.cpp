/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "lodhnative.h"
#include "lodhfile.h"
#include "lodgenlayout.h"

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

constexpr std::size_t kMaxBatchVerts = 60000u;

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
	const int stride = int( desc.GetVertexSize() );

	std::vector<LodhGroup> groups = chunk.groups;
	if ( groups.empty() && !chunk.indices.empty() ) {
		LodhGroup g {};
		g.xespKey = 0u;
		g.firstIndex = 0u;
		g.indexCount = std::uint32_t( chunk.indices.size() );
		groups.push_back( g );
	}

	const QString wsLabel = chunk.worldEdid.isEmpty() ? fi.completeBaseName() : chunk.worldEdid;

	nif->holdUpdates( true );
	QModelIndex iRoot = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
	nif->set<QString>( iRoot, "Name",
		QStringLiteral( "%1.%2.%3.%4" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy ) );
	nif->set<quint32>( iRoot, "Flags", 14 );
	nif->set<float>( iRoot, "Scale", 1.0f );

	// Reusable O(1) vertex remap table + batch scratch buffers (0 QHash allocs / 0 per-batch reallocation churn)
	std::vector<std::int32_t> vertRemap( chunk.vertices.size(), -1 );
	std::vector<std::uint32_t> batchVerts;
	batchVerts.reserve( std::min<std::size_t>( chunk.vertices.size(), kMaxBatchVerts ) );
	QVector<Triangle> batchTris;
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

		const QString baseName = ( grp.xespKey != 0u )
			? QStringLiteral( "xesp_%1_%2" )
				.arg( quint32( grp.xespKey >> 1 ), 8, 16, QLatin1Char( '0' ) )
				.arg( quint32( grp.xespKey & 1u ) )
			: QStringLiteral( "%1_L%2_%3_%4" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );

		std::size_t tCursor = 0u;
		int part = 0;
		while ( tCursor < triCount ) {
			batchVerts.clear();
			batchTris.clear();
			batchTris.reserve( int( std::min<std::size_t>( triCount - tCursor, kMaxBatchVerts * 2u ) ) );

			for ( ; tCursor < triCount; tCursor++ ) {
				if ( batchVerts.size() + 3u > kMaxBatchVerts )
					break;
				const std::size_t base = idxBegin + tCursor * 3u;
				const std::uint32_t srcIdx[3] = {
					chunk.indices[base + 0u],
					chunk.indices[base + 1u],
					chunk.indices[base + 2u]
				};
				if ( srcIdx[0] >= chunk.vertices.size()
					|| srcIdx[1] >= chunk.vertices.size()
					|| srcIdx[2] >= chunk.vertices.size() )
				{
					continue;
				}
				quint16 dstIdx[3];
				for ( int k = 0; k < 3; k++ ) {
					const std::uint32_t sv = srcIdx[k];
					std::int32_t mapped = vertRemap[sv];
					if ( mapped < 0 ) {
						mapped = std::int32_t( batchVerts.size() );
						vertRemap[sv] = mapped;
						batchVerts.push_back( sv );
					}
					dstIdx[k] = quint16( mapped );
				}
				batchTris.append( Triangle( dstIdx[0], dstIdx[1], dstIdx[2] ) );
			}

			// Reset only touched remap entries in O(batchVerts.size())
			for ( const std::uint32_t sv : batchVerts )
				vertRemap[sv] = -1;

			if ( batchVerts.empty() || batchTris.isEmpty() )
				continue;

			part++;
			shapeCount++;
			totalVertsOut += batchVerts.size();
			totalTris += std::size_t( batchTris.size() );

			QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
			nif->set<QString>( iShape, "Name",
				part > 1 ? QStringLiteral( "%1_%2" ).arg( baseName ).arg( part ) : baseName );
			nif->set<quint32>( iShape, "Flags", 14 );
			nif->set<float>( iShape, "Scale", 1.0f );
			nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
			nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
			nif->set<quint32>( iShape, "Num Vertices", quint32( batchVerts.size() ) );
			nif->set<quint32>( iShape, "Num Triangles", quint32( batchTris.size() ) );
			nif->set<quint32>( iShape, "Data Size",
				quint32( qint64( batchVerts.size() ) * stride + qint64( batchTris.size() ) * 6 ) );

			nif->setState( BaseModel::Processing );
			QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
			nif->updateArraySize( iVertexData );
			NifItem * vDataItem = nif->getItem( iVertexData );

			// Cache child field row indices ONCE per batch (eliminates 8 string-name lookups per vertex)
			int idxVertex = -1, idxUv = -1, idxNormal = -1, idxTangent = -1;
			int idxBitX = -1, idxBitY = -1, idxBitZ = -1, idxColors = -1;
			if ( vDataItem && vDataItem->childCount() > 0 ) {
				const NifItem * row0 = vDataItem->child( 0 );
				idxVertex = nif->getIndex( row0, "Vertex" ).row();
				idxUv = nif->getIndex( row0, "UV" ).row();
				idxNormal = nif->getIndex( row0, "Normal" ).row();
				idxTangent = nif->getIndex( row0, "Tangent" ).row();
				idxBitX = nif->getIndex( row0, "Bitangent X" ).row();
				idxBitY = nif->getIndex( row0, "Bitangent Y" ).row();
				idxBitZ = nif->getIndex( row0, "Bitangent Z" ).row();
				idxColors = nif->getIndex( row0, "Vertex Colors" ).row();
			}

			Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f );
			Vector3 hi( -3.4e38f, -3.4e38f, -3.4e38f );
			for ( std::size_t v = 0u; v < batchVerts.size(); v++ ) {
				const LodhVertex & lv = chunk.vertices[batchVerts[v]];
				const Vector3 pos( lv.pos[0], lv.pos[1], lv.pos[2] );
				for ( int k = 0; k < 3; k++ ) {
					lo[k] = std::min( lo[k], pos[k] );
					hi[k] = std::max( hi[k], pos[k] );
				}
				const Vector2 uv( float( lv.uv[0] ) * ( 1.0f / 65535.0f ),
					float( lv.uv[1] ) * ( 1.0f / 65535.0f ) );
				float nx = 0.0f, ny = 0.0f, nz = 1.0f;
				lodhUnpackNormalOct12( lv.nrm, nx, ny, nz );
				float tx = 0.0f, ty = 1.0f, tz = 0.0f, bx = 1.0f, by = 0.0f, bz = 0.0f;
				lodhUnpackTangentRoll( nx, ny, nz, lv.tang, tx, ty, tz, bx, by, bz );
				const float ao = float( lv.ao ) * ( 1.0f / 255.0f );

				if ( vDataItem ) {
					const NifItem * rowItem = vDataItem->child( int( v ) );
					if ( idxVertex >= 0 ) nif->set<Vector3>( rowItem, idxVertex, pos );
					if ( idxUv >= 0 ) nif->set<HalfVector2>( rowItem, idxUv, HalfVector2( uv ) );
					if ( idxNormal >= 0 ) nif->set<ByteVector3>( rowItem, idxNormal, ByteVector3( Vector3( nx, ny, nz ) ) );
					if ( idxTangent >= 0 ) nif->set<ByteVector3>( rowItem, idxTangent, ByteVector3( Vector3( tx, ty, tz ) ) );
					if ( idxBitX >= 0 ) nif->set<float>( rowItem, idxBitX, bx );
					if ( idxBitY >= 0 ) nif->set<float>( rowItem, idxBitY, by );
					if ( idxBitZ >= 0 ) nif->set<float>( rowItem, idxBitZ, bz );
					if ( idxColors >= 0 ) nif->set<ByteColor4>( rowItem, idxColors, ByteColor4( FloatVector4( ao, ao, ao, 1.0f ) ) );
				}
			}

			QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
			nif->updateArraySize( iTris );
			nif->setArray<Triangle>( iTris, batchTris );

			QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
			if ( iBound.isValid() ) {
				const Vector3 center = ( lo + hi ) * 0.5f;
				nif->set<Vector3>( iBound, "Center", center );
				nif->set<float>( iBound, "Radius", ( hi - center ).length() );
			}
			nif->restoreState();

			const qint32 shaderBlock = createSharedLodhShader(
				nif, pbrmResolved, diffResolved, nrmResolved, rmaosResolved, emisResolved );
			nif->setLink( iShape, "Shader Property", shaderBlock );
			rootChildren.append( nif->getBlockNumber( iShape ) );
		}
	}

	for ( const qint32 childBlock : rootChildren )
		addLink( nif, iRoot, QStringLiteral( "Children" ), childBlock );

	nif->holdUpdates( false );
	nif->updateModel();

	if ( notesOut ) {
		notesOut->append( QStringLiteral( "lodh: %1 dim=%2 chunk=(%3,%4) verts=%5 tris=%6 groups=%7 shapes=%8 pbrm=%9" )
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
