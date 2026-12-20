/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "btdterrain.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "ui/widgets/wwnumberfield.h"	// Wave 179: the cell-range dialogs' scrub fields

#include "model/nifmodel.h"
#include "spells/blocks.h"

#include "btdfile.hpp"
#include "features/far-lod/lodvfile.h"
#include "features/far-lod/lodinative.h"
#include "features/far-lod/lodtfile.h"
#include "features/far-lod/lodtsheets.h"
#include "features/far-lod/lodhorizon.h"
#include "features/far-lod/lodoccluder.h"
#include "features/far-lod/lodfarsweep.h"
#include "features/far-lod/lodcdlod.h"
#include "features/far-lod/lodsdf.h"
#include "features/far-lod/lodenvprobe.h"

#include <QCoreApplication>
#include <QDebug>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGridLayout>
#include <QHash>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

/* Two whole-worldspace landscape databases open through this file, and neither
 * stores a triangle.
 *
 *  - a Fallout 76 `.btd` is the game's own terrain database: per-cell
 *    heightmaps at five detail levels, land-texture blend layers, ground cover
 *    and terrain colour, which the FO76 engine meshes at runtime the way FO4
 *    shipped pre-baked `.btr` meshes. The parser is fo76utils' own BTDFile
 *    (lib/libfo76utils/src/btdfile.cpp), vendored verbatim from the author
 *    whose library this codebase already carries; the format spec is the
 *    comment block at the top of that file.
 *
 *  - a `.lodl` is OUR equivalent, written by the LOD generator and specified in
 *    docs/LODGEN_BTD_FORMAT.md. It takes FO76's idea and not its layout, and it
 *    carries planes a `.btd` has no room for: baked ambient occlusion, water
 *    height and type, per-cell height ranges. Its reader is src/features/far-lod/lodtfile.cpp
 *    and this file does not contain a second one.
 *
 * So "opening" either means choosing a region and a detail level and BUILDING
 * the mesh here. The tile mesher below is ONE piece of code serving both: the
 * rules it encodes -- the 254-vertex tile side that keeps a BSTriShape's u16
 * vertex count legal, the +1 rim row that closes the seam between tiles, the
 * non-zero bitangent that stops the shader basis going NaN -- are properties of
 * the OUTPUT format, not of either input.
 *
 * The one thing a `.lodl` has that a `.btd` does not is PLANES. Heights are the
 * geometry either way; a `.lodl` view can paint the same surface with any one
 * of its other stored planes as vertex colours, which is how each is made
 * viewable on its own.
 */

namespace
{

//! The format's own ceiling: BSTriShape counts vertices in a u16.
constexpr int MAX_TILE_VERTS_PER_SIDE = 254;
//! Guard rails for one document, not the format's.
constexpr qint64 MAX_TOTAL_VERTS = 9500000;
constexpr qint64 MAX_SHAPES = 4096;

int samplesPerCell( int lod )
{
	return 128 >> lod;
}

//! Cells per BSTriShape side: as many as keep (n*k + 1) under 255 vertices.
int cellsPerTileForRate( int n )
{
	return qMax( 1, MAX_TILE_VERTS_PER_SIDE / qMax( 1, n ) );
}

/* `cellsPerTile( lod )` was the terrain horizon channel's only caller and went
 * with it (lane HORIZONOUT, 2026-09-19); `cellsPerTileForRate` above is the one
 * every other caller uses, with the sample rate it already has in hand. */

//! Shapes and vertices a cellsX x cellsY region meshes to at n samples a cell.
//! Shared by both formats' estimators so a dialog and its build cannot disagree.
void tileCounts( int cellsX, int cellsY, int n, qint64 & shapeCount, qint64 & vertCount,
	int kOverride = 0 )
{
	const int k = kOverride > 0 ? kOverride : cellsPerTileForRate( n );
	const int tilesX = ( cellsX + k - 1 ) / k;
	const int tilesY = ( cellsY + k - 1 ) / k;
	vertCount = 0;
	for ( int ty = 0; ty < tilesY; ty++ ) {
		const qint64 hCells = qMin( k, cellsY - ty * k );
		for ( int tx = 0; tx < tilesX; tx++ ) {
			const qint64 wCells = qMin( k, cellsX - tx * k );
			vertCount += ( wCells * n + 1 ) * ( hCells * n + 1 );
		}
	}
	shapeCount = qint64( tilesX ) * tilesY;
}

struct TerrainVert
{
	Vector3 pos, nrm;
	Vector2 uv;
};

/*! Everything the tile mesher needs, and nothing about where it came from.
 *
 *  `z` is a region-local grid of (cellsX*n + 1) by (cellsY*n + 1) world-unit
 *  heights -- the +1 is the rim that closes the seam between tiles, and both
 *  callers fill it from the NEIGHBOURING cell rather than duplicating an edge,
 *  except where the region reaches the worldspace's own rim and there is no
 *  neighbour to read.
 *
 *  `rgba` is either empty (no vertex colours at all, and the descriptor then
 *  has no colour channel) or the same grid packed R | G<<8 | B<<16 | A<<24.
 */
struct TerrainSurface
{
	QString rootName;
	QString shapePrefix = QStringLiteral( "Terrain" );
	int cellX0 = 0, cellY0 = 0;
	int cellsX = 1, cellsY = 1;
	int n = 8;
	float spacing = 512.0f;
	std::vector<float> z;
	std::vector<quint32> rgba;
	//! Slot 0 of the texture set, in the renderer's inline-colour syntax.
	QString diffuse = QStringLiteral( "#FF808080" );

	/* ---- the `.lodt` sheets, when a pyramid was found (NATIVEVIEW1) ----
	 *
	 *  All of this is inert at its defaults, and a surface built without
	 *  sheets goes through exactly the arithmetic it always did: `uvBias +
	 *  u * uvScale` with bias 0 and scale 1 returns u's own bits, and an empty
	 *  `tileDiffuse` leaves the inline-colour slots alone. That is what makes
	 *  the data view byte-identical before and after this round.
	 *
	 *  `sheetDim` is how many CELLS one sheet tile covers. A mesh tile covers
	 *  `k` cells with `k` a divisor of `sheetDim`, so every mesh tile lies
	 *  inside exactly one sheet tile and takes a sub-rectangle of its UV. The
	 *  sheet tile grid is NORTH-UP (row 0 is the north row) while cells count
	 *  northward, which is why the row index is flipped where it is read.
	 */
	int sheetDim = 0;
	int sheetTilesX = 0, sheetTilesY = 0;
	float uvBias = 0.0f;
	float uvScale = 1.0f;
	//! Indexed `sty * sheetTilesX + stx`, `sty` = 0 the NORTH row. Empty = no sheets.
	std::vector<QString> tileDiffuse;
	std::vector<QString> tileNormal;

	/* ---- lane FARLOD1, all inert at their defaults ----
	 *  `appendRoot` valid: no createNew, no root of its own, no hold/updateModel
	 *  (the caller's document). `shift` is subtracted from every Translation.
	 *  A cell inside the cut rectangle draws no triangles; a tile wholly inside
	 *  it is not written at all. `cutTris` / `shapesOut` / `vertsOut` / `trisOut`
	 *  count what happened. */
	QModelIndex appendRoot;
	Vector3 shift = Vector3( 0.0f, 0.0f, 0.0f );
	bool haveCut = false;
	int cutX0 = 0, cutY0 = 0, cutX1 = -1, cutY1 = -1;
	/* FINALFIX: only the cells inside `keep` are written (a mesh tile is clipped to it, its UV still the
	 * sheet tile's own); the grid and the sheets stay on whole sheet tiles. None when keepX1 < keepX0. */
	int keepX0 = 0, keepY0 = 0, keepX1 = -1, keepY1 = -1;
	qint64 cutTris = 0, shapesOut = 0, vertsOut = 0, trisOut = 0;
	/* lane PERFLOAD1 P9: > 0 hangs a two-sided wall this deep under every drawn edge that borders a cut cell or leaves
	 * the written rectangle (the ring seams: the next ring or the LAND bends between our samples) */
	float skirtDepth = 0.0f;
	qint64 skirtTris = 0, skirtCapped = 0;
	// lane CELLSTREAM1: mesh tiles of at most this many cells a side (0 = the rate's cap); each written tile's
	// block and south-west cell, so a streamed cell hides the far tile under it
	int maxK = 0;
	std::vector<std::array<int, 3>> tileBlocks;
	/* lane SEAMCLOUD1: walls on the cell lines inside the grid. Per grid vertex the foot height of the segment north
	 * of it (V, on lines i % n == 0) or east of it (H, j % n == 0); 3.4e38 = no wall. Empty = none. */
	std::vector<float> seamFootV, seamFootH;
	qint64 seamSegs = 0, seamTris = 0, seamCapped = 0;
};

bool buildTerrainSurface( NifModel * nif, TerrainSurface & s, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( !nif )
		return fail( QStringLiteral( "no model" ) );

	const int n = s.n;
	/* With sheets the mesh tile has to nest inside a sheet tile, so `k` drops
	 * to the largest DIVISOR of `sheetDim` that still fits under 255 vertices
	 * a side. At LOD2 (32 samples a cell) the cap is 7 cells and `sheetDim` is
	 * 4, so k = 4 and one mesh tile is one sheet tile; at LOD0 (128 a cell)
	 * the cap is 1 and k = 1, so four mesh tiles share a sheet tile and each
	 * takes a quarter of its UV. */
	int k = cellsPerTileForRate( n );
	if ( s.sheetDim > 0 ) {
		int best = 1;
		for ( int d = 1; d <= s.sheetDim; d++ )
			if ( s.sheetDim % d == 0 && d <= k )
				best = d;
		k = best;
	}
	if ( s.maxK > 0 && k > s.maxK ) {	// lane CELLSTREAM1: the largest divisor of k under the cap
		int best = 1;
		for ( int d = 1; d <= s.maxK; d++ )
			if ( k % d == 0 )
				best = d;
		k = best;
	}
	const int gridW = s.cellsX * n + 1;
	const int gridH = s.cellsY * n + 1;
	if ( s.z.size() != size_t( gridW ) * size_t( gridH ) )
		return fail( QStringLiteral( "height grid is %1 samples, expected %2" )
			.arg( qulonglong( s.z.size() ) ).arg( qulonglong( size_t( gridW ) * gridH ) ) );
	const bool haveColour = !s.rgba.empty();
	if ( haveColour && s.rgba.size() != s.z.size() )
		return fail( QStringLiteral( "colour grid does not match the height grid" ) );

	const float spacing = s.spacing;
	auto height = [&]( int gx, int gy ) -> float {
		return s.z[size_t( gy ) * gridW + gx];
	};
	auto normalAt = [&]( int gx, int gy ) -> Vector3 {
		const int xm = qMax( 0, gx - 1 ), xp = qMin( gridW - 1, gx + 1 );
		const int ym = qMax( 0, gy - 1 ), yp = qMin( gridH - 1, gy + 1 );
		const float dzdx = ( height( xp, gy ) - height( xm, gy ) ) / ( float( xp - xm ) * spacing );
		const float dzdy = ( height( gx, yp ) - height( gx, ym ) ) / ( float( yp - ym ) * spacing );
		Vector3 nrm( -dzdx, -dzdy, 1.0f );
		nrm.normalize();
		return nrm;
	};

	/* Fallout 4 document, the same header the starter scene and every other
	 * generated document here uses; BS version 130 conditions the BSTriShape
	 * vertex layout below. lane FARLOD1: an append goes under the caller's node. */
	const bool appending = s.appendRoot.isValid();
	QModelIndex iRoot = s.appendRoot;
	if ( !appending ) {
		if ( !nif->createNew( 0x14020007, 12, 130 ) )
			return fail( QStringLiteral( "could not create a Fallout 4 document" ) );

		nif->holdUpdates( true );
		iRoot = nif->insertNiBlock( QStringLiteral( "NiNode" ) );
		nif->set<QString>( iRoot, "Name", s.rootName );
		nif->set<quint32>( iRoot, "Flags", 14 );
		nif->set<float>( iRoot, "Scale", 1.0f );
	}
	auto inCut = [&s]( int cellX, int cellY ) {
		return s.haveCut && cellX >= s.cutX0 && cellX <= s.cutX1 && cellY >= s.cutY0 && cellY <= s.cutY1;
	};

	/* Full-precision layout, 28 bytes a vertex -- the same descriptor the
	 * starter cube and the collision proxy use, known to load and render. A
	 * plane view adds the colour channel, which ResetAttributeOffsets puts at
	 * offset 28 and takes the vertex to 32 bytes; without it the value is
	 * exactly the 0x0041B00000650407 this route has always written, which is
	 * why a Height view is the same bytes a .btd builds. */
	BSVertexDesc desc( 0x0041B00000650407ULL );
	if ( haveColour ) {
		desc.SetFlag( VertexFlags::VF_COLORS );
		desc.ResetAttributeOffsets( 130 );
	}
	const std::uint64_t vertexDesc = desc.Value();
	const int stride = int( desc.GetVertexSize() );

	const int tilesX = ( s.cellsX + k - 1 ) / k;
	const int tilesY = ( s.cellsY + k - 1 ) / k;
	QVector<TerrainVert> verts;
	QVector<Triangle> tris;
	std::vector<int> footSrc;   // lane PERFLOAD1 P9: the grid vertex each skirt foot hangs under

	const bool haveKeep = s.keepX1 >= s.keepX0 && s.keepY1 >= s.keepY0;
	for ( int ty = 0; ty < tilesY; ty++ ) {
		const int hCellsTile = qMin( k, s.cellsY - ty * k );
		for ( int tx = 0; tx < tilesX; tx++ ) {
			const int wCellsTile = qMin( k, s.cellsX - tx * k );
			// FINALFIX: the tile clipped to `keep`; ox / oy = the cells dropped at its west / south edge
			int ox = 0, oy = 0, wCells = wCellsTile, hCells = hCellsTile;
			if ( haveKeep ) {
				const int a0 = s.cellX0 + tx * k, b0 = s.cellY0 + ty * k;
				const int kx0 = qMax( a0, s.keepX0 ), kx1 = qMin( a0 + wCellsTile - 1, s.keepX1 );
				const int ky0 = qMax( b0, s.keepY0 ), ky1 = qMin( b0 + hCellsTile - 1, s.keepY1 );
				if ( kx1 < kx0 || ky1 < ky0 )
					continue;
				ox = kx0 - a0;
				oy = ky0 - b0;
				wCells = kx1 - kx0 + 1;
				hCells = ky1 - ky0 + 1;
			}
			const int hV = hCells * n + 1;
			const int wV = wCells * n + 1;
			const int gx0 = ( tx * k + ox ) * n;
			const int gy0 = ( ty * k + oy ) * n;
			const int tileX = tx * k + ox, tileY = ty * k + oy;   // cells from the grid's south-west

			// lane FARLOD1: a tile wholly inside the cut is not written
			if ( s.haveCut ) {
				const int tcx0 = s.cellX0 + tileX, tcy0 = s.cellY0 + tileY;
				if ( inCut( tcx0, tcy0 ) && inCut( tcx0 + wCells - 1, tcy0 + hCells - 1 ) ) {
					s.cutTris += qint64( wCells ) * hCells * n * n * 2;
					continue;
				}
			}

			/* Which sheet tile this mesh tile sits in, and where inside it.
			 * `sty` is flipped because the sheet grid's row 0 is the NORTH
			 * row while cells count northward. sheetIndex < 0 means no sheets,
			 * and then every line below takes the path it always took. */
			int sheetIndex = -1;
			int sxCells = 0, syCellsFromSouth = 0;
			if ( s.sheetDim > 0 && !s.tileDiffuse.empty() ) {
				const int stx = tileX / s.sheetDim;
				const int styFromSouth = tileY / s.sheetDim;
				const int sty = s.sheetTilesY - 1 - styFromSouth;
				if ( stx >= 0 && stx < s.sheetTilesX && sty >= 0 && sty < s.sheetTilesY ) {
					sheetIndex = sty * s.sheetTilesX + stx;
					sxCells = tileX % s.sheetDim;
					syCellsFromSouth = tileY % s.sheetDim;
				}
			}

			verts.clear();
			verts.reserve( wV * hV );
			float zMin = 3.4e38f, zMax = -3.4e38f;
			for ( int j = 0; j < hV; j++ ) {
				for ( int i = 0; i < wV; i++ ) {
					TerrainVert v;
					const float z = height( gx0 + i, gy0 + j );
					v.pos = Vector3( float( i ) * spacing, float( j ) * spacing, z );
					v.nrm = normalAt( gx0 + i, gy0 + j );
					if ( sheetIndex >= 0 ) {
						/* Into the sheet tile's CONTENT square, then inset past
						 * the border: a stored sheet is content + 2*border
						 * texels wide, so 0..1 over the content is
						 * uvBias..uvBias+uvScale over the stored image. */
						const float fu = ( float( sxCells )
							+ float( wCells ) * ( float( i ) / float( wV - 1 ) ) )
							/ float( s.sheetDim );
						const float fv = ( float( s.sheetDim - syCellsFromSouth )
							- float( hCells ) * ( float( j ) / float( hV - 1 ) ) )
							/ float( s.sheetDim );
						v.uv = Vector2( s.uvBias + fu * s.uvScale, s.uvBias + fv * s.uvScale );
					} else {
						v.uv = Vector2( float( i ) / float( wV - 1 ), 1.0f - float( j ) / float( hV - 1 ) );
					}
					verts.append( v );
					zMin = qMin( zMin, z );
					zMax = qMax( zMax, z );
				}
			}

			tris.clear();
			tris.reserve( ( wV - 1 ) * ( hV - 1 ) * 2 );
			for ( int j = 0; j < hV - 1; j++ ) {
				for ( int i = 0; i < wV - 1; i++ ) {
					const int a = j * wV + i;
					// lane FARLOD1: a quad of a cut cell is the loaded block's ground, not ours
					if ( s.haveCut && inCut( s.cellX0 + tileX + i / n, s.cellY0 + tileY + j / n ) ) {
						s.cutTris += 2;
						continue;
					}
					// CCW seen from above, the outward (+Z) winding
					tris.append( Triangle( quint16( a ), quint16( a + 1 ), quint16( a + wV + 1 ) ) );
					tris.append( Triangle( quint16( a ), quint16( a + wV + 1 ), quint16( a + wV ) ) );
				}
			}

			/* lane PERFLOAD1 P9: the skirt. The wall's top is the surface's own edge vertex, one foot vertex per
			 * lattice point under it, so the seam row is the same line; a foot past the 16-bit cap leaves that edge
			 * open and counts it */
			footSrc.clear();
			if ( s.skirtDepth > 0.0f && !tris.isEmpty() ) {
				const int wx0 = haveKeep ? s.keepX0 : s.cellX0, wx1 = haveKeep ? s.keepX1 : s.cellX0 + s.cellsX - 1;
				const int wy0 = haveKeep ? s.keepY0 : s.cellY0, wy1 = haveKeep ? s.keepY1 : s.cellY0 + s.cellsY - 1;
				auto open = [&]( int cx, int cy ) {
					return cx < wx0 || cx > wx1 || cy < wy0 || cy > wy1 || inCut( cx, cy );
				};
				const int grid = wV * hV;
				QHash<int, int> foot;
				auto footOf = [&]( int a ) -> int {
					const auto hit = foot.constFind( a );
					if ( hit != foot.constEnd() )
						return hit.value();
					if ( verts.size() >= 65535 )
						return -1;
					TerrainVert v = verts.at( a );
					v.pos[2] -= s.skirtDepth;
					verts.append( v );
					footSrc.push_back( a );
					foot.insert( a, int( verts.size() - 1 ) );
					return int( verts.size() - 1 );
				};
				auto wall = [&]( int a, int b ) {
					const int fa = footOf( a ), fb = footOf( b );
					if ( fa < 0 || fb < 0 ) {
						s.skirtCapped++;
						return;
					}
					tris.append( Triangle( quint16( a ), quint16( b ), quint16( fb ) ) );
					tris.append( Triangle( quint16( a ), quint16( fb ), quint16( fa ) ) );
					tris.append( Triangle( quint16( a ), quint16( fb ), quint16( b ) ) );
					tris.append( Triangle( quint16( a ), quint16( fa ), quint16( fb ) ) );
					s.skirtTris += 4;
				};
				const int baseCx = s.cellX0 + tileX, baseCy = s.cellY0 + tileY;
				for ( int j = 0; j < hV - 1; j++ ) {
					for ( int i = 0; i < wV - 1; i++ ) {
						const int cx = baseCx + i / n, cy = baseCy + j / n;
						if ( inCut( cx, cy ) )
							continue;
						const int a = j * wV + i;
						if ( i % n == 0 && open( cx - 1, cy ) )
							wall( a, a + wV );
						if ( ( i + 1 ) % n == 0 && open( cx + 1, cy ) )
							wall( a + 1, a + wV + 1 );
						if ( j % n == 0 && open( cx, cy - 1 ) )
							wall( a, a + 1 );
						if ( ( j + 1 ) % n == 0 && open( cx, cy + 1 ) )
							wall( a + wV, a + wV + 1 );
					}
				}
				if ( verts.size() > grid )
					zMin -= s.skirtDepth;
			}

			/* lane SEAMCLOUD1: the cell-line walls (heights from the ring builder). Two feet a segment, 3 units into
			 * the quad's own cell, so the far mask's centroid test hides the wall with that cell and keeps it while
			 * only the neighbour is loaded; one winding, facing the neighbour (where the eye stands). A line the P9
			 * skirt already walls is skipped. */
			if ( !s.seamFootV.empty() && !tris.isEmpty() ) {
				const int gW = s.cellsX * n + 1;
				const float none = 3.4e38f, lean = 3.0f;
				const int wx0 = haveKeep ? s.keepX0 : s.cellX0, wx1 = haveKeep ? s.keepX1 : s.cellX0 + s.cellsX - 1;
				const int wy0 = haveKeep ? s.keepY0 : s.cellY0, wy1 = haveKeep ? s.keepY1 : s.cellY0 + s.cellsY - 1;
				auto walled = [&]( int cx, int cy ) {
					return s.skirtDepth > 0.0f && ( cx < wx0 || cx > wx1 || cy < wy0 || cy > wy1 || inCut( cx, cy ) );
				};
				// a, b: the segment's top vertices with the neighbour on the RIGHT of a -> b seen from above
				auto seam = [&]( int a, int b, float zf, float dx, float dy ) {
					if ( !( zf < none ) )
						return;
					if ( verts.size() + 2 > 65535 ) {
						s.seamCapped++;
						return;
					}
					TerrainVert va = verts.at( a ), vb = verts.at( b );
					va.pos = Vector3( va.pos[0] + dx, va.pos[1] + dy, zf );
					vb.pos = Vector3( vb.pos[0] + dx, vb.pos[1] + dy, zf );
					verts.append( va );
					footSrc.push_back( a );
					verts.append( vb );
					footSrc.push_back( b );
					const int fa = int( verts.size() - 2 ), fb = int( verts.size() - 1 );
					tris.append( Triangle( quint16( a ), quint16( b ), quint16( fb ) ) );
					tris.append( Triangle( quint16( a ), quint16( fb ), quint16( fa ) ) );
					s.seamTris += 2;
					s.seamSegs++;
					zMin = qMin( zMin, zf );
				};
				const int baseCx = s.cellX0 + tileX, baseCy = s.cellY0 + tileY;
				for ( int j = 0; j < hV - 1; j++ ) {
					for ( int i = 0; i < wV - 1; i++ ) {
						const int cx = baseCx + i / n, cy = baseCy + j / n;
						if ( inCut( cx, cy ) )
							continue;
						const int a = j * wV + i;
						const size_t g = size_t( gy0 + j ) * size_t( gW ) + size_t( gx0 + i );
						if ( i % n == 0 && !walled( cx - 1, cy ) )	// west line, neighbour at -x
							seam( a, a + wV, s.seamFootV[g], lean, 0.0f );
						if ( ( i + 1 ) % n == 0 && !walled( cx + 1, cy ) )	// east line, neighbour at +x
							seam( a + wV + 1, a + 1, s.seamFootV[g + 1], -lean, 0.0f );
						if ( j % n == 0 && !walled( cx, cy - 1 ) )	// south line, neighbour at -y
							seam( a + 1, a, s.seamFootH[g], 0.0f, lean );
						if ( ( j + 1 ) % n == 0 && !walled( cx, cy + 1 ) )	// north line, neighbour at +y
							seam( a + wV, a + wV + 1, s.seamFootH[g + size_t( gW )], 0.0f, -lean );
					}
				}
			}

			if ( tris.isEmpty() )
				continue;   // lane FARLOD1: every quad was cut (never true without a cut)
			s.shapesOut++;
			s.vertsOut += verts.size();
			s.trisOut += tris.size();

			QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
			nif->set<QString>( iShape, "Name",
				QString( "%1 %2,%3" ).arg( s.shapePrefix )
					.arg( s.cellX0 + tileX ).arg( s.cellY0 + tileY ) );
			s.tileBlocks.push_back( { nif->getBlockNumber( iShape ), s.cellX0 + tileX, s.cellY0 + tileY } );
			nif->set<quint32>( iShape, "Flags", 14 );
			nif->set<float>( iShape, "Scale", 1.0f );
			nif->set<Vector3>( iShape, "Translation",
				Vector3( float( s.cellX0 + tileX ) * 4096.0f,
					float( s.cellY0 + tileY ) * 4096.0f, 0.0f ) - s.shift );

			nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
			nif->set<quint32>( iShape, "Num Vertices", quint32( verts.size() ) );
			nif->set<quint32>( iShape, "Num Triangles", quint32( tris.size() ) );
			nif->set<quint32>( iShape, "Data Size",
				quint32( verts.size() * stride + tris.size() * 6 ) );

			nif->setState( BaseModel::Processing );
			QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
			nif->updateArraySize( iVertexData );
			for ( int i = 0; i < verts.size(); i++ ) {
				QModelIndex row = nif->index( i, 0, iVertexData );
				const TerrainVert & v = verts.at( i );
				nif->set<Vector3>( row, "Vertex", v.pos );
				nif->set<HalfVector2>( row, "UV", HalfVector2( v.uv ) );
				nif->set<ByteVector3>( row, "Normal", ByteVector3( v.nrm ) );
				Vector3 t = Vector3::crossproduct( v.nrm, Vector3( 0, 0, 1 ) );
				if ( t.squaredLength() < 1.0e-6f )
					t = Vector3( 1, 0, 0 );
				t.normalize();
				nif->set<ByteVector3>( row, "Tangent", t );
				// the zero bitangent is a NaN in the shader's basis and renders
				// BLACK — the starter cube's own documented landmine
				const Vector3 b = Vector3::crossproduct( v.nrm, t );
				nif->set<float>( row, "Bitangent X", b[0] );
				nif->set<float>( row, "Bitangent Y", b[1] );
				nif->set<float>( row, "Bitangent Z", b[2] );
				if ( haveColour ) {
					const int gv = i < wV * hV ? i : footSrc[size_t( i - wV * hV )];   // lane PERFLOAD1 P9: a foot takes its top's
					const int gi = ( gy0 + gv / wV ) * gridW + ( gx0 + gv % wV );
					const quint32 c = s.rgba[size_t( gi )];
					nif->set<ByteColor4>( row, "Vertex Colors", ByteColor4( FloatVector4(
						float( c & 0xFF ) / 255.0f, float( ( c >> 8 ) & 0xFF ) / 255.0f,
						float( ( c >> 16 ) & 0xFF ) / 255.0f,
						float( ( c >> 24 ) & 0xFF ) / 255.0f ) ) );
				}
			}
			QModelIndex iTriangles = nif->getIndex( iShape, "Triangles" );
			nif->updateArraySize( iTriangles );
			nif->setArray<Triangle>( iTriangles, tris );

			QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
			if ( iBound.isValid() ) {
				const float wSpan = float( wV - 1 ) * spacing;
				const float hSpan = float( hV - 1 ) * spacing;
				const Vector3 center( wSpan * 0.5f, hSpan * 0.5f, ( zMin + zMax ) * 0.5f );
				const Vector3 halfDiag( wSpan * 0.5f, hSpan * 0.5f, ( zMax - zMin ) * 0.5f );
				nif->set<Vector3>( iBound, "Center", center );
				nif->set<float>( iBound, "Radius", halfDiag.length() );
			}
			nif->restoreState();

			// the renderer's inline-colour texture syntax, as the starter scene
			// does; land-texture blending from real sheets is a later round
			QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
			QModelIndex iTextures = nif->insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
			nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTextures ) );
			nif->set<uint>( iTextures, "Num Textures", 10 );
			nif->updateArraySize( iTextures, "Textures" );
			QModelIndex iTexArray = nif->getIndex( iTextures, "Textures" );
			QString diffuse = s.diffuse;
			QString normal = QStringLiteral( "#FFFF8080" );
			bool sheetNormal = false;
			if ( sheetIndex >= 0 && sheetIndex < int( s.tileDiffuse.size() )
				&& !s.tileDiffuse[size_t( sheetIndex )].isEmpty() ) {
				// the bake's own colour sheet and its _msn, by name, through
				// the resource stack -- not a second copy of the colours
				diffuse = s.tileDiffuse[size_t( sheetIndex )];
				if ( sheetIndex < int( s.tileNormal.size() )
					&& !s.tileNormal[size_t( sheetIndex )].isEmpty() ) {
					normal = s.tileNormal[size_t( sheetIndex )];
					sheetNormal = true;
				}
			}
			nif->set<QString>( nif->getIndex( iTexArray, 0 ), diffuse );
			nif->set<QString>( nif->getIndex( iTexArray, 1 ), normal );
			if ( sheetNormal ) {
				/* The sheet's normal map is an `_msn`, a MODEL-SPACE map. Read
				 * as a tangent-space one it lights the land far too dark (mean
				 * luma 70.6 against the .BTR's 121.1). The .BTR of the same
				 * bake says so with bit 12 of Shader Flags 1, with the specular
				 * bit clear (the two are documented as incompatible), and marks
				 * itself LOD landscape in Shader Flags 2. A sheet-lit tile
				 * takes those three bits and leaves the rest alone. */
				quint32 sf1 = nif->get<quint32>( iShader, "Shader Flags 1" );
				sf1 = ( sf1 | 0x1000u ) & ~0x1u;
				nif->set<quint32>( iShader, "Shader Flags 1", sf1 );
				const quint32 sf2 = nif->get<quint32>( iShader, "Shader Flags 2" );
				nif->set<quint32>( iShader, "Shader Flags 2", sf2 | 0x2u );
			}
			if ( haveColour ) {
				/* FO4's own path always applies vertex colours when the vertex
				 * has them, but the legacy program path still reads the flag,
				 * so set it rather than leave the picture depending on which
				 * program the scene picked. */
				const quint32 sf2 = nif->get<quint32>( iShader, "Shader Flags 2" );
				nif->set<quint32>( iShader, "Shader Flags 2", sf2 | 0x20u );
			}
			nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );

			addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
		}
	}

	if ( !appending ) {
		nif->holdUpdates( false );
		nif->updateModel();
	}

	if ( error )
		error->clear();
	return true;
}

//! A stable, well-separated colour for an arbitrary id (a form ID, a bit mask).
//! Deterministic so the same texture is the same colour in every picture.
void hashColour( quint32 id, float & r, float & g, float & b )
{
	quint32 h = id * 2654435761u;
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	const float hue = float( h & 0xFFFFFFu ) / float( 0x1000000u ) * 6.0f;
	const float sat = 0.55f + float( ( h >> 24 ) & 0x3F ) / 255.0f;   // 0.55..0.80
	const int sector = int( hue ) % 6;
	const float frac = hue - std::floor( hue );
	const float p = 1.0f - sat, q = 1.0f - sat * frac, t = 1.0f - sat * ( 1.0f - frac );
	switch ( sector ) {
	case 0: r = 1.0f; g = t; b = p; break;
	case 1: r = q; g = 1.0f; b = p; break;
	case 2: r = p; g = 1.0f; b = t; break;
	case 3: r = p; g = q; b = 1.0f; break;
	case 4: r = t; g = p; b = 1.0f; break;
	default: r = 1.0f; g = p; b = q; break;
	}
}

quint32 packRgba( float r, float g, float b, float a = 1.0f )
{
	auto q = []( float v ) -> quint32 {
		return quint32( qBound( 0, int( v * 255.0f + 0.5f ), 255 ) );
	};
	return q( r ) | ( q( g ) << 8 ) | ( q( b ) << 16 ) | ( q( a ) << 24 );
}

/* ---- the water colours, ONE function each (lane WATER1) ------------------
 *
 * The ground-painted plane views, the water surfaces and the legend lines all
 * call these, so a legend cannot print a colour the picture does not draw
 * (skill ww-legend-matches-picture). The arithmetic is the plane views' own,
 * moved here unchanged, so a run with the water off is byte-identical. */

//! The default view's water: one plain colour, semi-transparent.
constexpr float WATER_PLAIN_R = 0.16f, WATER_PLAIN_G = 0.36f, WATER_PLAIN_B = 0.50f;
constexpr float WATER_PLAIN_A = 0.60f;
/* The shore fade (bungo 2026-09-28, option 2 of "make the shore smooth"): water
 * goes clear as its depth over the file's full-rate ground falls to 0, over this
 * many units, so the coarse terrain mesh's cut through the sheet is not a hard line. */
constexpr float WATER_SHORE_FADE = 64.0f;
//! A shore texel's quads a side: 4 = one vertex every 32 units at the full body rate.
constexpr int SHORE_SUB = 4;
quint32 waterPlainRgba() { return packRgba( WATER_PLAIN_R, WATER_PLAIN_G, WATER_PLAIN_B, WATER_PLAIN_A ); }

//! Water height, `t` = 0 the lowest water of the region, 1 the highest.
quint32 waterHeightRgba( float t )
{
	return packRgba( 0.10f + 0.25f * t, 0.30f + 0.45f * t, 0.60f + 0.40f * t );
}

//! Water type: cyan = the worldspace's own default water, else a hue per WATR form.
quint32 waterTypeRgba( bool worldDefault, quint32 form )
{
	if ( worldDefault )
		return packRgba( 0.20f, 0.85f, 0.95f );
	float r, g, b;
	hashColour( form, r, g, b );
	return packRgba( r, g, b );
}

//! Body id: a categorical hue per id.
quint32 waterBodyRgba( quint16 id )
{
	float r, g, b;
	hashColour( quint32( id ) * 2654435761u, r, g, b );
	return packRgba( r, g, b );
}

//! Still water inside a body (flow word 0).
quint32 waterStillRgba() { return packRgba( 0.12f, 0.16f, 0.22f ); }

/*! A flow word (dir8 | speed4 << 8): direction as a hue round the wheel -- byte 0
 *  = east, 64 = north, 128 = west, 192 = south, counter-clockwise as the writer's
 *  atan2 -- and speed as brightness. Word 0 is still water. */
quint32 waterFlowRgba( quint16 w )
{
	if ( !w )
		return waterStillRgba();
	const float ang = float( w & 0xFF ) / 256.0f;
	const float spd = float( ( w >> 8 ) & 0xF ) / 15.0f;
	const float h6 = ang * 6.0f;
	const int sector = int( h6 ) % 6;
	const float frac = h6 - float( int( h6 ) );
	float rr = 0, gg = 0, bb = 0;
	switch ( sector ) {
	case 0: rr = 1; gg = frac; break;
	case 1: rr = 1 - frac; gg = 1; break;
	case 2: gg = 1; bb = frac; break;
	case 3: gg = 1 - frac; bb = 1; break;
	case 4: rr = frac; bb = 1; break;
	default: rr = 1; bb = 1 - frac; break;
	}
	const float k = 0.35f + 0.65f * spd;
	return packRgba( rr * k, gg * k, bb * k );
}

//! Shore distance in stored steps, 0 = at the shore, 255 = far.
quint32 waterShoreRgba( int sv )
{
	const float t = float( sv ) / 255.0f;
	return packRgba( 0.05f + 0.20f * t, 0.25f + 0.55f * t, 0.45f + 0.50f * t );
}

/*! Water depth in game units, in bands: orange where the ground is at or above
 *  the water, then pale to dark blue at 0 / 128 / 512 / 1024 / 2048. Bands, not
 *  a ramp, so every drawn pixel is one legend swatch and reads as a number. */
const float WATER_DEPTH_STOPS[5] = { 0.0f, 128.0f, 512.0f, 1024.0f, 2048.0f };

int waterDepthBand( float depth )
{
	if ( !( depth > 0.0f ) )
		return 0;
	int b = 1;
	while ( b < 5 && depth >= WATER_DEPTH_STOPS[b] )
		b++;
	return b;   // 1..5
}

quint32 waterDepthBandRgba( int band )
{
	switch ( band ) {
	case 0:  return packRgba( 0.90f, 0.55f, 0.15f );   // ground at or above the water
	case 1:  return packRgba( 0.72f, 0.95f, 0.93f );   // 0 - 128
	case 2:  return packRgba( 0.35f, 0.78f, 0.90f );   // 128 - 512
	case 3:  return packRgba( 0.15f, 0.52f, 0.85f );   // 512 - 1024
	case 4:  return packRgba( 0.10f, 0.28f, 0.66f );   // 1024 - 2048
	default: return packRgba( 0.05f, 0.08f, 0.35f );   // 2048 and deeper
	}
}

/*! The depth view's picture colour: the band swatches pinned AT the stops
 *  (0 / 128 / 512 / 1024 / 2048 units) and blended linearly between them, so a
 *  texel exactly at a stop wears that stop's legend swatch and the texture's
 *  own filtering draws a smooth gradient instead of stair-stepped band edges
 *  (bungo 2026-09-28: "needs some interpolation"). Counts and probes still
 *  name bands through waterDepthBand(); only the painted colour blends. */
quint32 waterDepthRgba( float depth )
{
	if ( !( depth > 0.0f ) )
		return waterDepthBandRgba( 0 );
	static const float SW[5][3] = {
		{ 0.72f, 0.95f, 0.93f }, { 0.35f, 0.78f, 0.90f }, { 0.15f, 0.52f, 0.85f },
		{ 0.10f, 0.28f, 0.66f }, { 0.05f, 0.08f, 0.35f } };
	if ( depth >= WATER_DEPTH_STOPS[4] )
		return packRgba( SW[4][0], SW[4][1], SW[4][2] );
	int k = 0;
	while ( k < 3 && depth >= WATER_DEPTH_STOPS[k + 1] )
		k++;
	const float t = ( depth - WATER_DEPTH_STOPS[k] ) / ( WATER_DEPTH_STOPS[k + 1] - WATER_DEPTH_STOPS[k] );
	return packRgba( SW[k][0] + ( SW[k + 1][0] - SW[k][0] ) * t, SW[k][1] + ( SW[k + 1][1] - SW[k][1] ) * t,
		SW[k][2] + ( SW[k + 1][2] - SW[k][2] ) * t );
}

//! Cell flags: red = bit 0 (water), green = bit 1 (land), both = yellow.
quint32 cellFlagsRgba( quint16 fl )
{
	return packRgba( ( fl & 1u ) ? 0.90f : 0.10f, ( fl & 2u ) ? 0.90f : 0.10f, 0.15f );
}

//! "r,g,b" of a packed colour, in bytes: what the legend prints.
QString rgbText( quint32 c )
{
	return QString( "%1,%2,%3" ).arg( c & 0xFF ).arg( ( c >> 8 ) & 0xFF ).arg( ( c >> 16 ) & 0xFF );
}

} // namespace

bool btdReadWorldInfo( const QString & path, BtdWorldInfo & info, QString * error )
{
	try {
		BTDFile btd( QFile::encodeName( path ).constData() );
		info.cellMinX = btd.getCellMinX();
		info.cellMinY = btd.getCellMinY();
		info.cellMaxX = btd.getCellMaxX();
		info.cellMaxY = btd.getCellMaxY();
		info.heightMin = btd.getMinHeight();
		info.heightMax = btd.getMaxHeight();
		info.landTextureCount = int( btd.getLandTextureCount() );
		info.groundCoverCount = int( btd.getGroundCoverCount() );
		if ( error )
			error->clear();
		return true;
	} catch ( std::exception & e ) {
		if ( error )
			*error = QString::fromLatin1( e.what() );
		return false;
	}
}

bool btdEstimateRegion( const BtdWorldInfo & info, const BtdRegionSpec & spec,
	qint64 * shapes, qint64 * verts, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( spec.lod < 0 || spec.lod > 4 )
		return fail( QStringLiteral( "detail level must be 0 (finest) to 4 (coarsest)" ) );
	if ( spec.x0 > spec.x1 || spec.y0 > spec.y1 )
		return fail( QStringLiteral( "the region rectangle is empty" ) );
	if ( spec.x0 < info.cellMinX || spec.x1 > info.cellMaxX
		|| spec.y0 < info.cellMinY || spec.y1 > info.cellMaxY )
		return fail( QString( "the region leaves the worldspace (cells %1..%2 x %3..%4)" )
			.arg( info.cellMinX ).arg( info.cellMaxX )
			.arg( info.cellMinY ).arg( info.cellMaxY ) );

	qint64 shapeCount = 0, vertCount = 0;
	tileCounts( spec.x1 - spec.x0 + 1, spec.y1 - spec.y0 + 1,
		samplesPerCell( spec.lod ), shapeCount, vertCount );
	if ( shapes )
		*shapes = shapeCount;
	if ( verts )
		*verts = vertCount;

	if ( shapeCount > MAX_SHAPES )
		return fail( QString( "%1 shapes is over the %2 limit — shrink the region or raise the detail level number" )
			.arg( shapeCount ).arg( MAX_SHAPES ) );
	if ( vertCount > MAX_TOTAL_VERTS )
		return fail( QString( "%L1 vertices is over the %L2 limit — shrink the region or raise the detail level number" )
			.arg( vertCount ).arg( MAX_TOTAL_VERTS ) );
	if ( error )
		error->clear();
	return true;
}

BtdRegionSpec btdDefaultRegion( const BtdWorldInfo & info )
{
	BtdRegionSpec spec;
	spec.x0 = info.cellMinX;
	spec.y0 = info.cellMinY;
	spec.x1 = info.cellMaxX;
	spec.y1 = info.cellMaxY;
	spec.lod = 4;
	spec.valid = btdEstimateRegion( info, spec, nullptr, nullptr, nullptr );
	if ( !spec.valid ) {
		// A worldspace so large even LOD4 overflows the budget: take a centred
		// window instead of refusing to open at all.
		const int cx = ( info.cellMinX + info.cellMaxX ) / 2;
		const int cy = ( info.cellMinY + info.cellMaxY ) / 2;
		spec.x0 = qMax( info.cellMinX, cx - 50 );
		spec.x1 = qMin( info.cellMaxX, cx + 49 );
		spec.y0 = qMax( info.cellMinY, cy - 50 );
		spec.y1 = qMin( info.cellMaxY, cy + 49 );
		spec.valid = btdEstimateRegion( info, spec, nullptr, nullptr, nullptr );
	}
	return spec;
}

bool nifCreateBtdTerrainScene( NifModel * nif, const QString & btdPath,
	const BtdRegionSpec & spec, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( !nif )
		return fail( QStringLiteral( "no model" ) );

	BtdWorldInfo info;
	if ( !btdReadWorldInfo( btdPath, info, error ) )
		return false;
	if ( !btdEstimateRegion( info, spec, nullptr, nullptr, error ) )
		return false;

	const int lod = spec.lod;
	const int n = samplesPerCell( lod );
	const int cellsX = spec.x1 - spec.x0 + 1;
	const int cellsY = spec.y1 - spec.y0 + 1;
	const int gridW = cellsX * n + 1;
	const int gridH = cellsY * n + 1;

	/* One height grid for the whole region, in the file's raw u16 scale. The
	 * +1 row and column come from the neighbouring cells' first samples, which
	 * is what closes the seam between cells — and between the tiles built from
	 * this grid, which share their edge samples through it. */
	std::vector<std::uint16_t> grid( size_t( gridW ) * size_t( gridH ), 0 );

	try {
		BTDFile btd( QFile::encodeName( btdPath ).constData() );
		// row-major cell visits re-enter each 8x8-cell tile once per cell row,
		// so the cache has to hold a full row of tiles to decompress each once
		btd.setTileCacheSize( size_t( qMin( 64, ( cellsX + 1 ) / 8 + 3 ) ) );
		std::vector<std::uint16_t> cellBuf( size_t( n ) * size_t( n ) );
		for ( int cy = spec.y0; cy <= spec.y1 + 1; cy++ ) {
			if ( cy > info.cellMaxY )
				continue;
			for ( int cx = spec.x0; cx <= spec.x1 + 1; cx++ ) {
				if ( cx > info.cellMaxX )
					continue;
				btd.getCellHeightMap( cellBuf.data(), cx, cy, (unsigned char) lod );
				const int baseX = ( cx - spec.x0 ) * n;
				const int baseY = ( cy - spec.y0 ) * n;
				const int maxI = qMin( n, gridW - baseX );
				const int maxJ = qMin( n, gridH - baseY );
				for ( int j = 0; j < maxJ; j++ ) {
					std::memcpy( grid.data() + size_t( baseY + j ) * gridW + baseX,
						cellBuf.data() + size_t( j ) * n,
						size_t( maxI ) * sizeof( std::uint16_t ) );
				}
			}
		}
	} catch ( std::exception & e ) {
		return fail( QString::fromLatin1( e.what() ) );
	}

	// no neighbour beyond the worldspace edge: extend the last real samples
	if ( spec.x1 + 1 > info.cellMaxX ) {
		for ( int gy = 0; gy < gridH; gy++ )
			grid[size_t( gy ) * gridW + gridW - 1] = grid[size_t( gy ) * gridW + gridW - 2];
	}
	if ( spec.y1 + 1 > info.cellMaxY ) {
		std::memcpy( grid.data() + size_t( gridH - 1 ) * gridW,
			grid.data() + size_t( gridH - 2 ) * gridW,
			size_t( gridW ) * sizeof( std::uint16_t ) );
	}

	TerrainSurface s;
	s.rootName = QString( "%1 [%2,%3]..[%4,%5] LOD%6" )
		.arg( QFileInfo( btdPath ).completeBaseName() )
		.arg( spec.x0 ).arg( spec.y0 ).arg( spec.x1 ).arg( spec.y1 ).arg( lod );
	s.cellX0 = spec.x0;
	s.cellY0 = spec.y0;
	s.cellsX = cellsX;
	s.cellsY = cellsY;
	s.n = n;
	s.spacing = 4096.0f / float( n );

	const float zScale = ( info.heightMax - info.heightMin ) / 65535.0f;
	s.z.resize( grid.size() );
	for ( size_t i = 0; i < grid.size(); i++ )
		s.z[i] = info.heightMin + float( grid[i] ) * zScale;
	std::vector<std::uint16_t>().swap( grid );

	return buildTerrainSurface( nif, s, error );
}

bool btdRegionFromEnv( BtdRegionSpec & spec )
{
	const QByteArray env = wwEnv( "WW_BTD_REGION" );
	if ( env.isEmpty() )
		return false;
	const QStringList parts = QString::fromLatin1( env ).split( QLatin1Char( ',' ) );
	if ( parts.size() != 5 )
		return false;
	spec.x0 = parts[0].toInt();
	spec.y0 = parts[1].toInt();
	spec.x1 = parts[2].toInt();
	spec.y1 = parts[3].toInt();
	spec.lod = parts[4].toInt();
	spec.valid = true;
	return true;
}

bool btdQueryRegion( QWidget * parent, const QString & path,
	const BtdWorldInfo & info, BtdRegionSpec & spec )
{
	// the harness route: no dialog, the region comes from the environment
	if ( btdRegionFromEnv( spec ) )
		return true;

	QDialog dlg( parent );
	dlg.setWindowTitle( QCoreApplication::translate( "btdterrain", "Open Terrain — %1" )
		.arg( QFileInfo( path ).fileName() ) );

	auto layout = new QVBoxLayout( &dlg );
	auto infoLabel = new QLabel(
		QCoreApplication::translate( "btdterrain",
			"Worldspace cells [%1,%2]..[%3,%4], heights %5 to %6.\n"
			"This file stores heightmaps, not meshes; choose how much to build." )
			.arg( info.cellMinX ).arg( info.cellMinY )
			.arg( info.cellMaxX ).arg( info.cellMaxY )
			.arg( double( info.heightMin ), 0, 'f', 0 )
			.arg( double( info.heightMax ), 0, 'f', 0 ), &dlg );
	layout->addWidget( infoLabel );

	auto grid = new QGridLayout();
	layout->addLayout( grid );
	auto makeSpin = [&]( int row, int col, const QString & label, int value ) {
		grid->addWidget( new QLabel( label, &dlg ), row, col );
		auto spin = new QSpinBox( &dlg );
		spin->setRange( qMin( info.cellMinX, info.cellMinY ), qMax( info.cellMaxX, info.cellMaxY ) );
		spin->setValue( value );
		// Wave 179: the house scrub field (gutters need 64 px), not native arrows
		spin->setMinimumWidth( 80 );
		spin->resize( 80, spin->height() );
		wwMakeScrubField( spin );
		grid->addWidget( spin, row, col + 1 );
		return spin;
	};
	auto spinX0 = makeSpin( 0, 0, QStringLiteral( "West cell X" ), info.cellMinX );
	auto spinX1 = makeSpin( 0, 2, QStringLiteral( "East cell X" ), info.cellMaxX );
	auto spinY0 = makeSpin( 1, 0, QStringLiteral( "South cell Y" ), info.cellMinY );
	auto spinY1 = makeSpin( 1, 2, QStringLiteral( "North cell Y" ), info.cellMaxY );

	grid->addWidget( new QLabel( QStringLiteral( "Detail" ), &dlg ), 2, 0 );
	auto lodBox = new QComboBox( &dlg );
	for ( int l = 0; l <= 4; l++ )
		lodBox->addItem( QCoreApplication::translate( "btdterrain", "LOD %1 — one sample every %2 units" )
			.arg( l ).arg( 32 << l ) );
	lodBox->setCurrentIndex( 4 );
	grid->addWidget( lodBox, 2, 1, 1, 3 );

	auto estimate = new QLabel( &dlg );
	layout->addWidget( estimate );

	auto buttons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg );
	layout->addWidget( buttons );
	QObject::connect( buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept );
	QObject::connect( buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject );

	auto refresh = [&]() {
		BtdRegionSpec s;
		s.x0 = spinX0->value();
		s.x1 = spinX1->value();
		s.y0 = spinY0->value();
		s.y1 = spinY1->value();
		s.lod = lodBox->currentIndex();
		qint64 shapes = 0, vertCount = 0;
		QString why;
		const bool ok = btdEstimateRegion( info, s, &shapes, &vertCount, &why );
		estimate->setText( ok
			? QCoreApplication::translate( "btdterrain", "%L1 terrain shapes, %L2 vertices." )
				.arg( shapes ).arg( vertCount )
			: why );
		buttons->button( QDialogButtonBox::Ok )->setEnabled( ok );
	};
	for ( auto spin : { spinX0, spinX1, spinY0, spinY1 } )
		QObject::connect( spin, qOverload<int>( &QSpinBox::valueChanged ), &dlg, refresh );
	QObject::connect( lodBox, qOverload<int>( &QComboBox::currentIndexChanged ), &dlg, refresh );
	refresh();

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	spec.x0 = spinX0->value();
	spec.x1 = spinX1->value();
	spec.y0 = spinY0->value();
	spec.y1 = spinY1->value();
	spec.lod = lodBox->currentIndex();
	spec.valid = true;
	return true;
}


/* =========================================================================
 * .lodl  (written and opened as .lodt until bungo's 2026-09-09 ruling; the
 *         C++ names here are internal and did not move with the extension)
 * ========================================================================= */

const char * lodtPlaneKey( LodtPlane plane )
{
	switch ( plane ) {
	case LodtPlane::Height:            return "height";
	case LodtPlane::AmbientOcclusion:  return "ao";
	case LodtPlane::LandTextureBlend:  return "blend";
	case LodtPlane::TerrainColour:     return "colour";
	case LodtPlane::GroundCover:       return "groundcover";
	case LodtPlane::WaterHeight:       return "waterheight";
	case LodtPlane::WaterType:         return "watertype";
	case LodtPlane::CellFlags:         return "cellflags";
	case LodtPlane::CellHeightRange:   return "cellrange";
	case LodtPlane::CoarseOverview:    return "overview";
	case LodtPlane::WaterBodyId:       return "bodyid";
	case LodtPlane::WaterFlow:         return "flow";
	case LodtPlane::WaterShore:        return "shore";
	case LodtPlane::WaterDepth:        return "depth";
	default:                           return "height";
	}
}

QString lodtPlaneLabel( LodtPlane plane )
{
	switch ( plane ) {
	case LodtPlane::Height:            return QStringLiteral( "Heights — the geometry itself" );
	case LodtPlane::AmbientOcclusion:  return QStringLiteral( "Ambient occlusion — baked sky visibility" );
	case LodtPlane::LandTextureBlend:  return QStringLiteral( "Land texture blend — five layers over a base" );
	// a TINT the ground textures are multiplied by, near white almost everywhere; the
	// ground's colour is the VT colour sheet (lane TIDY1, audit view 37)
	case LodtPlane::TerrainColour:     return QStringLiteral( "Terrain vertex tint — multiplies the ground textures, not the ground colour" );
	// Fallout4.esm carries no GCVR records: on FO4 the cover is the VT mask sheet's A
	case LodtPlane::GroundCover:       return QStringLiteral( "Ground cover (Fallout 76 files only) — on Fallout 4 see mask A" );
	case LodtPlane::WaterHeight:       return QStringLiteral( "Water height — the per-cell water plane" );
	case LodtPlane::WaterType:         return QStringLiteral( "Water type — which WATR record a cell uses" );
	case LodtPlane::CellFlags:         return QStringLiteral( "Cell flags — has land, has water" );
	case LodtPlane::CellHeightRange:   return QStringLiteral( "Cell height range — per-cell min/max height (culling table, one value per 4096-unit cell)" );
	case LodtPlane::CoarseOverview:    return QStringLiteral( "Coarse overview — the always-resident grid" );
	case LodtPlane::WaterBodyId:       return QStringLiteral( "Water body — which sheet of water a texel belongs to" );
	case LodtPlane::WaterFlow:         return QStringLiteral( "Water flow — direction, speed and confidence" );
	case LodtPlane::WaterShore:        return QStringLiteral( "Shore distance — how far a texel is from dry land" );
	case LodtPlane::WaterDepth:        return QStringLiteral( "Water depth — the water surface minus the ground under it" );
	default:                           return QStringLiteral( "Heights" );
	}
}

bool lodtPlaneFromKey( const QString & key, LodtPlane & plane )
{
	const QString k = key.trimmed().toLower();
	for ( int i = 0; i < int( LodtPlane::Count ); i++ ) {
		if ( k == QLatin1String( lodtPlaneKey( LodtPlane( i ) ) ) ) {
			plane = LodtPlane( i );
			return true;
		}
	}
	return false;
}

//! The header a caller wants, out of a reader that is ALREADY open -- so a
//! scene build reads the file's prefix once rather than opening it twice (that
//! prefix is 2.5 MB on the Commonwealth and ~20 MB on Appalachia).
static void lodtInfoFrom( const LodtFile & f, LodtWorldInfo & info )
{
	info.cellMinX = f.cellMinX();
	info.cellMinY = f.cellMinY();
	info.cellMaxX = f.cellMaxX();
	info.cellMaxY = f.cellMaxY();
	info.heightMin = f.minHeight();
	info.heightMax = f.maxHeight();
	info.heightQuantum = f.heightQuantum();
	info.samplesPerCell = f.samplesPerCell();
	info.blockEdge = f.blockEdge();
	info.levelCount = f.levelCount();
	info.aoSamples = f.aoSamples();
	info.overviewSamples = f.overviewSamples();
	info.ltexCount = f.ltexCount();
	info.watrCount = f.watrCount();
	info.gcvrCount = f.gcvrCount();
	info.blockCount = f.blockCount();
	info.sectionFlags = f.sectionFlags();
	info.headerVersion = f.headerVersion();
	info.bodyCount = f.bodyCount();
	info.bodySamples = f.bodyIdSamples();
	info.flowSamples = f.flowPlaneSamples();
	info.shoreSamples = f.shorePlaneSamples();
}

bool lodtReadWorldInfo( const QString & path, LodtWorldInfo & info, QString * error )
{
	LodtFile f;
	if ( !f.open( path, error ) )
		return false;
	lodtInfoFrom( f, info );
	if ( error )
		error->clear();
	return true;
}

QList<LodtPlane> lodtAvailablePlanes( const LodtWorldInfo & info )
{
	QList<LodtPlane> out;
	out << LodtPlane::Height;
	if ( ( info.sectionFlags & 4u ) && info.aoSamples > 0 )
		out << LodtPlane::AmbientOcclusion;
	if ( info.ltexCount > 0 )
		out << LodtPlane::LandTextureBlend;
	if ( info.sectionFlags & 1u )
		out << LodtPlane::TerrainColour;
	if ( info.sectionFlags & 2u )
		out << LodtPlane::GroundCover;
	if ( info.sectionFlags & 8u ) {
		out << LodtPlane::WaterHeight;
		out << LodtPlane::WaterType;
	}
	// the per-cell table is never optional
	out << LodtPlane::CellFlags;
	out << LodtPlane::CellHeightRange;
	if ( info.overviewSamples > 0 )
		out << LodtPlane::CoarseOverview;
	/* The BIT, then the rate: a section bit set over a zero rate is a refusal
	 * in the reader, so by the time a plane is offered here both agree. */
	const bool bodies = ( info.sectionFlags & LODL_SECT_BODIES ) && info.bodySamples > 0 && info.bodyCount > 0;
	if ( bodies )
		out << LodtPlane::WaterBodyId;
	if ( ( info.sectionFlags & LODL_SECT_FLOW ) && info.flowSamples > 0 )
		out << LodtPlane::WaterFlow;
	if ( ( info.sectionFlags & LODL_SECT_SHORE ) && info.shoreSamples > 0 )
		out << LodtPlane::WaterShore;
	// depth needs only the body plane and the ground every file carries
	if ( bodies )
		out << LodtPlane::WaterDepth;
	return out;
}

int lodtMaxLod( const LodtWorldInfo & info )
{
	int lod = 0;
	while ( ( info.samplesPerCell >> ( lod + 1 ) ) >= 1 && lod < 8 )
		lod++;
	return lod;
}

//! Samples a cell at this detail level; never zero.
static int lodtRate( const LodtWorldInfo & info, int lod )
{
	return qMax( 1, info.samplesPerCell >> qMax( 0, lod ) );
}

bool lodtEstimateRegion( const LodtWorldInfo & info, const LodtRegionSpec & spec,
	qint64 * shapes, qint64 * verts, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( spec.lod < 0 || spec.lod > lodtMaxLod( info ) )
		return fail( QString( "detail level must be 0 (the file's own %1 samples a cell) to %2 (one a cell)" )
			.arg( info.samplesPerCell ).arg( lodtMaxLod( info ) ) );
	if ( spec.x0 > spec.x1 || spec.y0 > spec.y1 )
		return fail( QStringLiteral( "the region rectangle is empty" ) );
	if ( spec.x0 < info.cellMinX || spec.x1 > info.cellMaxX
		|| spec.y0 < info.cellMinY || spec.y1 > info.cellMaxY )
		return fail( QString( "the region leaves the worldspace (cells %1..%2 x %3..%4)" )
			.arg( info.cellMinX ).arg( info.cellMaxX )
			.arg( info.cellMinY ).arg( info.cellMaxY ) );
	/* A missing section REFUSES IN WORDS rather than drawing a black world:
	 * an all-zero plane and an absent one look the same in a picture. */
	if ( !lodtAvailablePlanes( info ).contains( spec.plane ) )
		return fail( QString( "this file carries no \"%1\" plane "
				"(section flags 0x%2, AO %3 a cell, %4 LTEX, %5 WATR, %6 GCVR, "
				"overview %7 a cell)" )
			.arg( QLatin1String( lodtPlaneKey( spec.plane ) ) )
			.arg( info.sectionFlags, 0, 16 )
			.arg( info.aoSamples ).arg( info.ltexCount ).arg( info.watrCount )
			.arg( info.gcvrCount ).arg( info.overviewSamples ) );

	qint64 shapeCount = 0, vertCount = 0;
	tileCounts( spec.x1 - spec.x0 + 1, spec.y1 - spec.y0 + 1,
		lodtRate( info, spec.lod ), shapeCount, vertCount );
	if ( shapes )
		*shapes = shapeCount;
	if ( verts )
		*verts = vertCount;

	if ( shapeCount > MAX_SHAPES )
		return fail( QString( "%1 shapes is over the %2 limit — shrink the region or raise the detail level number" )
			.arg( shapeCount ).arg( MAX_SHAPES ) );
	if ( vertCount > MAX_TOTAL_VERTS )
		return fail( QString( "%L1 vertices is over the %L2 limit — shrink the region or raise the detail level number" )
			.arg( vertCount ).arg( MAX_TOTAL_VERTS ) );
	if ( error )
		error->clear();
	return true;
}

LodtRegionSpec lodtDefaultRegion( const LodtWorldInfo & info )
{
	LodtRegionSpec spec;
	spec.x0 = info.cellMinX;
	spec.y0 = info.cellMinY;
	spec.x1 = info.cellMaxX;
	spec.y1 = info.cellMaxY;
	spec.plane = LodtPlane::Height;
	/* Start at 8 samples a cell -- the density the .btd route's own default
	 * lands on -- and coarsen until the whole worldspace fits the budget. */
	const int maxLod = lodtMaxLod( info );
	int lod = 0;
	while ( lod < maxLod && lodtRate( info, lod ) > 8 )
		lod++;
	for ( ; lod <= maxLod; lod++ ) {
		spec.lod = lod;
		if ( lodtEstimateRegion( info, spec, nullptr, nullptr, nullptr ) ) {
			spec.valid = true;
			return spec;
		}
	}
	// too large even at one sample a cell: a centred window, as the .btd does
	spec.lod = maxLod;
	const int cx = ( info.cellMinX + info.cellMaxX ) / 2;
	const int cy = ( info.cellMinY + info.cellMaxY ) / 2;
	spec.x0 = qMax( info.cellMinX, cx - 50 );
	spec.x1 = qMin( info.cellMaxX, cx + 49 );
	spec.y0 = qMax( info.cellMinY, cy - 50 );
	spec.y1 = qMin( info.cellMaxY, cy + 49 );
	spec.valid = lodtEstimateRegion( info, spec, nullptr, nullptr, nullptr );
	return spec;
}

bool lodtRegionFromEnv( LodtRegionSpec & spec )
{
	/* The retired spellings are named, not ignored: a harness or a render
	 * still setting WW_LODT_* was written for the format this extension used
	 * to mean, and honouring it silently is exactly what the rename was meant
	 * to stop. Refusing here would leave the caller with no region at all, so
	 * this SAYS SO and then reads nothing from them. */
	for ( const char * old : { "WW_LODT_REGION", "WW_LODT_PLANE" } ) {
		if ( !wwEnv( old ).isEmpty() )
			qCritical().noquote() << QString( "REFUSED: %1 is retired -- the landscape "
				"file is .lodl now (.lodt names the terrain texture sheets). Set %2 "
				"instead; this run is ignoring it." )
				.arg( QLatin1String( old ) )
				.arg( QLatin1String( old ) == QLatin1String( "WW_LODT_REGION" )
					? "WW_LODL_REGION" : "WW_LODL_PLANE" );
	}
	const QByteArray env = wwEnv( "WW_LODL_REGION" );
	bool got = false;
	if ( !env.isEmpty() ) {
		const QStringList parts = QString::fromLatin1( env ).split( QLatin1Char( ',' ) );
		if ( parts.size() == 5 || parts.size() == 6 ) {
			spec.x0 = parts[0].toInt();
			spec.y0 = parts[1].toInt();
			spec.x1 = parts[2].toInt();
			spec.y1 = parts[3].toInt();
			spec.lod = parts[4].toInt();
			spec.valid = true;
			got = true;
			if ( parts.size() == 6 )
				lodtPlaneFromKey( parts[5], spec.plane );
		}
	}
	// the plane on its own, so one region can be photographed plane by plane
	const QByteArray planeEnv = wwEnv( "WW_LODL_PLANE" );
	if ( !planeEnv.isEmpty() && lodtPlaneFromKey( QString::fromLatin1( planeEnv ), spec.plane ) )
		got = got || spec.valid;
	return got;
}

namespace {

//! One flat water rectangle, world units, at one height and one colour.
struct WaterQuad
{
	float x0 = 0, y0 = 0, x1 = 0, y1 = 0, z = 0;
	/*! Corner offsets from `z` (SW, SE, NE, NW): 0 on flat water, the .lodl's
	 *  surface plane averaged round each corner on a sloped body (lane WATER1). */
	float dz[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	quint32 rgba = 0;
	/*! Per-corner colours (SW, SE, NE, NW) when `cornerColour`: the depth view
	 *  blends across every quad instead of painting it one flat colour. */
	quint32 rgbaC[4] = { 0, 0, 0, 0 };
	bool cornerColour = false;
	/*! Per-corner alpha factors (SW, SE, NE, NW): below 1 only near a shore,
	 *  where the water fades out by its depth over the ground. */
	float fade[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	quint16 body = 0;   //!< 0 on a version-2 per-cell sheet
};

/*! The quads as BSTriShapes under the document's root, at most 16,000 quads
 *  (64,000 vertices) a shape. `readZ` gets every vertex's z READ BACK from the
 *  document after it was written, four a quad, in quad order -- what the
 *  flatness number is taken from.
 *  Lane FARLOD1: `parent` appends under that node instead of the root, inside the
 *  caller's own held updates (no hold, no updateModel here); `name` prefixes the
 *  shapes ("Water" = as before); `blocks` gets each shape's block number. */
int addWaterShapes( NifModel * nif, const std::vector<WaterQuad> & quads, bool blend,
	std::vector<float> & readZ, const QModelIndex * parent = nullptr, const QString & name = QStringLiteral( "Water" ),
	std::vector<int> * blocks = nullptr )
{
	readZ.assign( quads.size() * 4, 0.0f );
	if ( quads.empty() )
		return 0;
	const QModelIndex iRoot = parent ? *parent : nif->getBlockIndex( 0 );
	if ( !iRoot.isValid() )
		return 0;
	BSVertexDesc desc( 0x0041B00000650407ULL );
	desc.SetFlag( VertexFlags::VF_COLORS );
	desc.ResetAttributeOffsets( 130 );
	const std::uint64_t vertexDesc = desc.Value();
	const int stride = int( desc.GetVertexSize() );
	const size_t perShape = 16000;
	int shapes = 0;
	if ( !parent )
		nif->holdUpdates( true );
	for ( size_t q0 = 0; q0 < quads.size(); q0 += perShape ) {
		const size_t q1 = qMin( quads.size(), q0 + perShape );
		const int nq = int( q1 - q0 );
		QVector<Triangle> tris;
		tris.reserve( nq * 2 );
		Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f ), hi( -3.4e38f, -3.4e38f, -3.4e38f );
		for ( int k = 0; k < nq; k++ ) {
			const quint16 a = quint16( k * 4 );
			// CCW seen from above: SW, SE, NE, NW
			tris.append( Triangle( a, quint16( a + 1 ), quint16( a + 2 ) ) );
			tris.append( Triangle( a, quint16( a + 2 ), quint16( a + 3 ) ) );
			const WaterQuad & w = quads[q0 + size_t( k )];
			float zLo = w.z + w.dz[0], zHi = zLo;
			for ( int c = 1; c < 4; c++ ) {
				zLo = qMin( zLo, w.z + w.dz[c] );
				zHi = qMax( zHi, w.z + w.dz[c] );
			}
			lo = Vector3( qMin( lo[0], w.x0 ), qMin( lo[1], w.y0 ), qMin( lo[2], zLo ) );
			hi = Vector3( qMax( hi[0], w.x1 ), qMax( hi[1], w.y1 ), qMax( hi[2], zHi ) );
		}
		QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
		nif->set<QString>( iShape, "Name", QString( "%1 %2" ).arg( name ).arg( shapes ) );
		if ( blocks )
			blocks->push_back( nif->getBlockNumber( iShape ) );
		nif->set<quint32>( iShape, "Flags", 14 );
		nif->set<float>( iShape, "Scale", 1.0f );
		nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
		nif->set<BSVertexDesc>( iShape, "Vertex Desc", vertexDesc );
		nif->set<quint32>( iShape, "Num Vertices", quint32( nq * 4 ) );
		nif->set<quint32>( iShape, "Num Triangles", quint32( tris.size() ) );
		nif->set<quint32>( iShape, "Data Size", quint32( nq * 4 * stride + tris.size() * 6 ) );
		nif->setState( BaseModel::Processing );
		QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
		nif->updateArraySize( iVertexData );
		const Vector3 nrm( 0.0f, 0.0f, 1.0f ), tan( 1.0f, 0.0f, 0.0f );
		const Vector3 bit = Vector3::crossproduct( nrm, tan );
		for ( int k = 0; k < nq; k++ ) {
			const WaterQuad & w = quads[q0 + size_t( k )];
			const Vector3 p[4] = { Vector3( w.x0, w.y0, w.z + w.dz[0] ), Vector3( w.x1, w.y0, w.z + w.dz[1] ),
				Vector3( w.x1, w.y1, w.z + w.dz[2] ), Vector3( w.x0, w.y1, w.z + w.dz[3] ) };
			const Vector2 uv[4] = { Vector2( 0, 1 ), Vector2( 1, 1 ), Vector2( 1, 0 ), Vector2( 0, 0 ) };
			auto colOf = [&]( int v ) {
				const quint32 c = w.cornerColour ? w.rgbaC[v] : w.rgba;
				return ByteColor4( FloatVector4( float( c & 0xFF ) / 255.0f,
					float( ( c >> 8 ) & 0xFF ) / 255.0f, float( ( c >> 16 ) & 0xFF ) / 255.0f,
					float( ( c >> 24 ) & 0xFF ) / 255.0f * w.fade[v] ) );
			};
			for ( int v = 0; v < 4; v++ ) {
				const ByteColor4 col = colOf( v );
				QModelIndex row = nif->index( k * 4 + v, 0, iVertexData );
				nif->set<Vector3>( row, "Vertex", p[v] );
				nif->set<HalfVector2>( row, "UV", HalfVector2( uv[v] ) );
				nif->set<ByteVector3>( row, "Normal", ByteVector3( nrm ) );
				nif->set<ByteVector3>( row, "Tangent", tan );
				nif->set<float>( row, "Bitangent X", bit[0] );
				nif->set<float>( row, "Bitangent Y", bit[1] );
				nif->set<float>( row, "Bitangent Z", bit[2] );
				nif->set<ByteColor4>( row, "Vertex Colors", col );
				readZ[( q0 + size_t( k ) ) * 4 + size_t( v )] = nif->get<Vector3>( row, "Vertex" )[2];
			}
		}
		QModelIndex iTriangles = nif->getIndex( iShape, "Triangles" );
		nif->updateArraySize( iTriangles );
		nif->setArray<Triangle>( iTriangles, tris );
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			nif->set<Vector3>( iBound, "Center", ( lo + hi ) / 2.0f );
			nif->set<float>( iBound, "Radius", ( ( hi - lo ) / 2.0f ).length() );
		}
		nif->restoreState();

		QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
		QModelIndex iTextures = nif->insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
		nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTextures ) );
		nif->set<uint>( iTextures, "Num Textures", 10 );
		nif->updateArraySize( iTextures, "Textures" );
		QModelIndex iTexArray = nif->getIndex( iTextures, "Textures" );
		// one-texel white: the picture is the vertex colour (see cellview.cpp)
		nif->set<QString>( nif->getIndex( iTexArray, 0 ), QStringLiteral( "#FFFFFFFF" ) );
		nif->set<QString>( nif->getIndex( iTexArray, 1 ), QStringLiteral( "#FFFF8080" ) );
		const quint32 sf2 = nif->get<quint32>( iShader, "Shader Flags 2" );
		nif->set<quint32>( iShader, "Shader Flags 2", sf2 | 0x20u );
		nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
		if ( blend ) {
			// SRC_ALPHA / ONE_MINUS_SRC_ALPHA, as the cell view's splat layers
			QModelIndex iAlpha = nif->insertNiBlock( QStringLiteral( "NiAlphaProperty" ) );
			nif->set<int>( iAlpha, "Flags", 4333 );
			nif->set<int>( iAlpha, "Threshold", 0 );
			nif->setLink( iShape, "Alpha Property", nif->getBlockNumber( iAlpha ) );
		}
		addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
		shapes++;
	}
	if ( !parent ) {
		nif->holdUpdates( false );
		nif->updateModel();
	}
	return shapes;
}

const char * waterClassName( int cls )
{
	return cls == 0 ? "sea" : cls == 1 ? "river" : cls == 2 ? "lake" : "unknown class";
}

/*! Lane WATER1: every water body of the region as a flat sheet at its body's
 *  height, clipped to the body-id plane, coloured by `plane` (Height = plain
 *  water). A file without bodies gets one sheet per cell where the cell's water
 *  is above its lowest ground, and says so. Every number printed is read from
 *  what was built. */
void addLodlWater( NifModel * nif, const LodtFile & f, const LodtRegionSpec & spec,
	const TerrainSurface & s, LodtPlane plane, QStringList & note )
{
	const QString view = ( plane == LodtPlane::Height ) ? QStringLiteral( "default" )
		: QString::fromLatin1( lodtPlaneKey( plane ) );
	const int minX = f.cellMinX(), minY = f.cellMinY();
	const int spc = f.samplesPerCell();
	const int cellsXr = spec.x1 - spec.x0 + 1, cellsYr = spec.y1 - spec.y0 + 1;
	const float rx0 = float( spec.x0 ) * 4096.0f, ry0 = float( spec.y0 ) * 4096.0f;
	const float rx1 = float( spec.x1 + 1 ) * 4096.0f, ry1 = float( spec.y1 + 1 ) * 4096.0f;
	const bool blend = ( plane == LodtPlane::Height );
	std::vector<WaterQuad> quads;
	QStringList legend;

	// the height the TERRAIN MESH draws at a world point: the builder's own two triangles
	const int gW = s.cellsX * s.n + 1, gH = s.cellsY * s.n + 1;
	auto meshHeight = [&]( float wx, float wy ) -> float {
		const float u = ( wx - rx0 ) / s.spacing, v = ( wy - ry0 ) / s.spacing;
		const int i = qBound( 0, int( std::floor( u ) ), gW - 2 );
		const int j = qBound( 0, int( std::floor( v ) ), gH - 2 );
		const float fx = qBound( 0.0f, u - float( i ), 1.0f ), fy = qBound( 0.0f, v - float( j ), 1.0f );
		auto Z = [&]( int a, int b ) { return s.z[size_t( b ) * size_t( gW ) + size_t( a )]; };
		const float z00 = Z( i, j ), z10 = Z( i + 1, j ), z01 = Z( i, j + 1 ), z11 = Z( i + 1, j + 1 );
		if ( fx >= fy )   // SW, SE, NE
			return z00 + fx * ( z10 - z00 ) + fy * ( z11 - z10 );
		return z00 + fy * ( z01 - z00 ) + fx * ( z11 - z01 );   // SW, NE, NW
	};

	if ( f.bodyCount() > 0 && f.bodyIdSamples() > 0 ) {
		const int bodyS = f.bodyIdSamples();
		/* The body plane at its own rate, halved until the region holds at most
		 * 4 M texels: a Boston view keeps every texel, the whole Commonwealth
		 * draws every second. */
		int r = bodyS;
		while ( r > 1 && qint64( cellsXr ) * cellsYr * r * r > ( qint64( 1 ) << 22 ) )
			r /= 2;
		const int stepT = qMax( 1, bodyS / r );
		const float texel = 4096.0f * float( stepT ) / float( bodyS );
		const int W = cellsXr * r, H = cellsYr * r;
		const int bx0 = ( spec.x0 - minX ) * bodyS, by0 = ( spec.y0 - minY ) * bodyS;
		std::vector<quint16> ids( size_t( W ) * size_t( H ), 0 );
		/* The SURFACE plane (lane WATER1): each texel's water surface minus its
		 * body's height. All 0 on flat water and when the file has no plane, and
		 * then every number and quad below is what the flat-only build made. */
		std::vector<float> dls( size_t( W ) * size_t( H ), 0.0f );
		QSet<quint16> sloped;   // bodies with any texel off their height in this region
		qint64 slopedTexels = 0;
		float dlLo = 0.0f, dlHi = 0.0f;
		QHash<quint16, qint64> count;
		QHash<quint16, LodtWaterBody> table;
		qint64 aboveFull = 0, aboveMesh = 0, wet = 0;
		qint64 depthBands[6] = { 0, 0, 0, 0, 0, 0 };
		float depthMax = 0.0f;
		float hLo = 3.4e38f, hHi = -3.4e38f;   // the surface's range over the region's texels
		const int fullStep = qMax( 1, spc / bodyS );
		for ( int v = 0; v < H; v++ ) {
			const int by = by0 + v * stepT;
			for ( int u = 0; u < W; u++ ) {
				const int bx = bx0 + u * stepT;
				const quint16 id = f.bodyIdAt( bx, by );
				if ( !id )
					continue;
				if ( !table.contains( id ) ) {
					LodtWaterBody B;
					if ( !f.waterBody( id, B ) )
						continue;
					table.insert( id, B );
				}
				ids[size_t( v ) * size_t( W ) + size_t( u )] = id;
				count[id]++;
				wet++;
				const float dl = f.surfaceDeltaAt( bx, by );
				dls[size_t( v ) * size_t( W ) + size_t( u )] = dl;
				if ( dl != 0.0f ) {
					sloped.insert( id );
					slopedTexels++;
					dlLo = qMin( dlLo, dl );
					dlHi = qMax( dlHi, dl );
				}
				const float wh = table.value( id ).waterHeight + dl;
				hLo = qMin( hLo, wh );
				hHi = qMax( hHi, wh );
				const float ground = f.height( bx * fullStep, by * fullStep );
				if ( ground >= wh )
					aboveFull++;
				depthBands[waterDepthBand( wh - ground )]++;
				depthMax = qMax( depthMax, wh - ground );
				const float wx = float( minX ) * 4096.0f + float( bx ) * 4096.0f / float( bodyS );
				const float wy = float( minY ) * 4096.0f + float( by ) * 4096.0f / float( bodyS );
				if ( meshHeight( wx, wy ) > wh )
					aboveMesh++;
			}
		}
		/* The SHORE RING (bungo 2026-09-28: "why is the shore so pixelated"): a
		 * texel is wet or dry at its centre, so the sheet alone ends in texel-sized
		 * steps. The game draws water as a plane and lets the ground cut it; do
		 * the same. Each body grows, texel by texel and up to one terrain-mesh step,
		 * onto dry texels where the drawn mesh dips below that body's surface, and
		 * the depth test draws the shoreline where mesh and water meet. Ring texels
		 * are drawn only: no count or band above includes them. */
		std::vector<quint8> ring( ids.size(), 0 );
		std::vector<int> ringSrc( ids.size(), -1 );
		qint64 ringTexels = 0;
		const int ringReach = qMax( 1, int( std::ceil( s.spacing / texel ) ) );
		{
			std::vector<int> front, next;
			for ( int i = 0; i < W * H; i++ )
				if ( ids[size_t( i )] ) {
					ringSrc[size_t( i )] = i;
					front.push_back( i );
				}
			static const int N4[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			for ( int step = 0; step < ringReach && !front.empty(); step++ ) {
				next.clear();
				for ( int i : front ) {
					const int src = ringSrc[size_t( i )];
					const quint16 id = ids[size_t( src )];
					const float surf = table[id].waterHeight + dls[size_t( src )];
					for ( const auto & d : N4 ) {
						const int uu = i % W + d[0], vv = i / W + d[1];
						if ( uu < 0 || vv < 0 || uu >= W || vv >= H )
							continue;
						const int j = vv * W + uu;
						if ( ringSrc[size_t( j )] >= 0 )
							continue;
						// only where the drawn mesh is below the water somewhere on this texel
						const float cx = float( minX ) * 4096.0f + float( bx0 + uu * stepT ) * 4096.0f / float( bodyS );
						const float cy = float( minY ) * 4096.0f + float( by0 + vv * stepT ) * 4096.0f / float( bodyS );
						const float h = texel * 0.5f;
						const bool below = meshHeight( cx, cy ) < surf
							|| meshHeight( cx - h, cy - h ) < surf || meshHeight( cx + h, cy - h ) < surf
							|| meshHeight( cx + h, cy + h ) < surf || meshHeight( cx - h, cy + h ) < surf;
						if ( !below )
							continue;
						ringSrc[size_t( j )] = src;
						ids[size_t( j )] = id;
						dls[size_t( j )] = dls[size_t( src )];
						ring[size_t( j )] = 1;
						ringTexels++;
						next.push_back( j );
					}
				}
				front.swap( next );
			}
		}
		if ( hLo > hHi )
			hLo = hHi = 0.0f;
		/* WW_LODL_HEIGHT_RANGE="lo,hi": pin the water-height ramp to fixed units instead of
		 * stretching it over this region's own heights, so a before/after pair of pictures
		 * paints the same height the same colour (a new body can no longer recolour the sea).
		 * Heights outside the pinned range clamp to its ends; the legend says so. */
		bool hPinned = false;
		float hSeenLo = hLo, hSeenHi = hHi;
		{
			const QList<QByteArray> r = wwEnv( "WW_LODL_HEIGHT_RANGE" ).split( ',' );
			bool okLo = false, okHi = false;
			const float pLo = r.size() == 2 ? r[0].trimmed().toFloat( &okLo ) : 0.0f;
			const float pHi = r.size() == 2 ? r[1].trimmed().toFloat( &okHi ) : 0.0f;
			if ( okLo && okHi && pHi > pLo ) {
				hLo = pLo;
				hHi = pHi;
				hPinned = true;
			}
		}
		const int flowS = f.flowPlaneSamples(), shoreS = f.shorePlaneSamples();
		const bool worldDef = f.hasDefaultWater();
		QHash<quint16, int> speedsSeen;
		auto colourOf = [&]( int u, int v, quint16 id ) -> quint32 {
			const LodtWaterBody & B = table[id];
			const int bx = bx0 + u * stepT, by = by0 + v * stepT;
			const float surf = B.waterHeight + dls[size_t( v ) * size_t( W ) + size_t( u )];
			switch ( plane ) {
			case LodtPlane::WaterHeight:
				return waterHeightRgba( ( hHi > hLo )
					? qBound( 0.0f, ( surf - hLo ) / ( hHi - hLo ), 1.0f ) : 0.5f );
			case LodtPlane::WaterType:
				return waterTypeRgba( worldDef && B.watrForm == f.defaultWaterType(), B.watrForm );
			case LodtPlane::WaterBodyId:
				return waterBodyRgba( id );
			case LodtPlane::WaterFlow: {
				if ( flowS <= 0 )
					return waterPlainRgba();
				const quint16 w = f.flowWordAt( int( qint64( bx ) * flowS / bodyS ),
					int( qint64( by ) * flowS / bodyS ) );
				speedsSeen[quint16( ( w >> 8 ) & 0xF )]++;
				return waterFlowRgba( w );
			}
			case LodtPlane::WaterShore:
				if ( shoreS <= 0 )
					return waterPlainRgba();
				return waterShoreRgba( f.shoreAt( int( qint64( bx ) * shoreS / bodyS ),
					int( qint64( by ) * shoreS / bodyS ) ) );
			case LodtPlane::WaterDepth:
				// the same ground sample the "ground above water" count reads
				return waterDepthRgba( surf - f.height( bx * fullStep, by * fullStep ) );
			case LodtPlane::CellFlags: {
				float lo, hi, wh;
				quint16 wt, fl = 0;
				f.cell( minX + bx / bodyS, minY + by / bodyS, lo, hi, wh, wt, fl );
				return cellFlagsRgba( fl );
			}
			default:
				return waterPlainRgba();
			}
		};
		// runs along each row, one quad per run of equal body and colour
		/* The shore fade: each texel's depth over the full-rate ground (a ring
		 * texel's never below 0), and which texels lie within a texel of a dry one
		 * or of water shallower than WATER_SHORE_FADE -- those are drawn a texel a
		 * quad with per-corner alpha, the rest merge into runs as before. */
		std::vector<float> dep( ids.size(), 0.0f );
		std::vector<quint8> nearShore( ids.size(), 0 );
		for ( int v = 0; v < H; v++ )
			for ( int u = 0; u < W; u++ ) {
				const size_t i = size_t( v ) * size_t( W ) + size_t( u );
				if ( !ids[i] )
					continue;
				const float d = table[ids[i]].waterHeight + dls[i]
					- f.height( ( bx0 + u * stepT ) * fullStep, ( by0 + v * stepT ) * fullStep );
				dep[i] = ring[i] ? qMax( d, 0.0f ) : d;
			}
		for ( int v = 0; v < H; v++ )
			for ( int u = 0; u < W; u++ ) {
				const size_t i = size_t( v ) * size_t( W ) + size_t( u );
				if ( !ids[i] )
					continue;
				for ( int dv = -1; dv <= 1 && !nearShore[i]; dv++ )
					for ( int du = -1; du <= 1; du++ ) {
						const int uu = u + du, vv = v + dv;
						if ( uu < 0 || vv < 0 || uu >= W || vv >= H )
							continue;   // the region's edge is not a shore
						const size_t j = size_t( vv ) * size_t( W ) + size_t( uu );
						if ( !ids[j] || dep[j] < WATER_SHORE_FADE ) {
							nearShore[i] = 1;
							break;
						}
					}
			}
		qint64 fadedQuads = 0;
		// the full-rate ground at a world point, Catmull-Rom through the 4x4 samples round it
		const int gMaxX = ( f.cellMaxX() - minX + 1 ) * spc - 1, gMaxY = ( f.cellMaxY() - minY + 1 ) * spc - 1;
		auto groundAt = [&]( float wx, float wy ) -> float {
			const float gx = ( wx - float( minX ) * 4096.0f ) * float( spc ) / 4096.0f;
			const float gy = ( wy - float( minY ) * 4096.0f ) * float( spc ) / 4096.0f;
			const int ix = int( std::floor( gx ) ), iy = int( std::floor( gy ) );
			auto cr = []( float t, float * o ) {
				const float t2 = t * t, t3 = t2 * t;
				o[0] = 0.5f * ( -t3 + 2.0f * t2 - t );
				o[1] = 0.5f * ( 3.0f * t3 - 5.0f * t2 + 2.0f );
				o[2] = 0.5f * ( -3.0f * t3 + 4.0f * t2 + t );
				o[3] = 0.5f * ( t3 - t2 );
			};
			float wu[4], wv[4];
			cr( gx - float( ix ), wu );
			cr( gy - float( iy ), wv );
			float h = 0.0f;
			for ( int b = 0; b < 4; b++ )
				for ( int a = 0; a < 4; a++ )
					h += wu[a] * wv[b] * f.height( qBound( 0, ix - 1 + a, gMaxX ), qBound( 0, iy - 1 + b, gMaxY ) );
			return h;
		};
		std::vector<float> surfAtQuad;   // a sloped quad's texel surface from the file; NaN on flat runs
		for ( int v = 0; v < H; v++ ) {
			const float cy = float( minY ) * 4096.0f + float( by0 + v * stepT ) * 4096.0f / float( bodyS );
			const float y0 = qMax( ry0, cy - texel * 0.5f ), y1 = qMin( ry1, cy + texel * 0.5f );
			int u = 0;
			while ( u < W ) {
				const quint16 id = ids[size_t( v ) * size_t( W ) + size_t( u )];
				if ( !id ) {
					u++;
					continue;
				}
				const size_t at = size_t( v ) * size_t( W ) + size_t( u );
				const bool isRing = ring[at] != 0;
				// a ring texel wears the colour of the wet texel it grew from
				const quint32 c = isRing ? colourOf( ringSrc[at] % W, ringSrc[at] / W, id ) : colourOf( u, v, id );
				// a sloped body is drawn a texel a quad, each corner on the surface
				const bool depthView = plane == LodtPlane::WaterDepth;
				// the depth view and the shore ring are one texel a quad too
				const bool flat = !sloped.contains( id ) && !depthView && !isRing && !nearShore[at];
				int e = u + 1;
				while ( flat && e < W && ids[size_t( v ) * size_t( W ) + size_t( e )] == id
					&& !ring[size_t( v ) * size_t( W ) + size_t( e )]
					&& !nearShore[size_t( v ) * size_t( W ) + size_t( e )]
					&& colourOf( e, v, id ) == c )
					e++;
				const float cx0 = float( minX ) * 4096.0f + float( bx0 + u * stepT ) * 4096.0f / float( bodyS );
				const float cx1 = float( minX ) * 4096.0f + float( bx0 + ( e - 1 ) * stepT ) * 4096.0f / float( bodyS );
				WaterQuad q;
				q.x0 = qMax( rx0, cx0 - texel * 0.5f );
				q.x1 = qMin( rx1, cx1 + texel * 0.5f );
				q.y0 = y0;
				q.y1 = y1;
				q.z = table[id].waterHeight;
				if ( !flat ) {
					/* each corner = the mean surface of the up-to-four texels of
					 * this body that share it: the texel centres carry the plane's
					 * samples, so a corner half a texel off lies between them */
					static const int CORNER[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
					for ( int k = 0; k < 4; k++ ) {
						float sum = 0.0f;
						int n = 0;
						for ( int dv = 0; dv < 2; dv++ )
							for ( int du = 0; du < 2; du++ ) {
								const int uu = u + CORNER[k][0] + du, vv = v + CORNER[k][1] + dv;
								if ( uu < 0 || vv < 0 || uu >= W || vv >= H
									|| ids[size_t( vv ) * size_t( W ) + size_t( uu )] != id )
									continue;
								sum += dls[size_t( vv ) * size_t( W ) + size_t( uu )];
								n++;
							}
						q.dz[k] = n ? sum / float( n ) : dls[size_t( v ) * size_t( W ) + size_t( u )];
					}
				}
				q.rgba = c;
				if ( depthView ) {
					/* each corner = the mean depth of the up-to-four texels of this
					 * body that share it (as the surface corners above), so the
					 * colour blends across quads (bungo 2026-09-28: "needs some
					 * interpolation") */
					auto depthAt = [&]( int uu, int vv ) {
						const size_t i = size_t( vv ) * size_t( W ) + size_t( uu );
						const float d = table[id].waterHeight + dls[i]
							- f.height( ( bx0 + uu * stepT ) * fullStep, ( by0 + vv * stepT ) * fullStep );
						// a ring texel is dry at its centre: the shallowest colour, never "ground above"
						return ring[i] ? qMax( d, 0.001f ) : d;
					};
					static const int CORNER_D[4][2] = { { -1, -1 }, { 0, -1 }, { 0, 0 }, { -1, 0 } };
					for ( int k = 0; k < 4; k++ ) {
						float sum = 0.0f;
						int n = 0;
						for ( int dv = 0; dv < 2; dv++ )
							for ( int du = 0; du < 2; du++ ) {
								const int uu = u + CORNER_D[k][0] + du, vv = v + CORNER_D[k][1] + dv;
								if ( uu < 0 || vv < 0 || uu >= W || vv >= H
									|| ids[size_t( vv ) * size_t( W ) + size_t( uu )] != id )
									continue;
								sum += depthAt( uu, vv );
								n++;
							}
						q.rgbaC[k] = waterDepthRgba( n ? sum / float( n ) : depthAt( u, v ) );
					}
					q.cornerColour = true;
				}
				q.body = id;
				if ( nearShore[at] && q.x1 > q.x0 && q.y1 > q.y0 ) {
					/* A shore texel is cut into SHORE_SUB x SHORE_SUB quads. Each
					 * vertex takes its surface and colour bilinearly from the texel
					 * quad's corners, and its alpha from its OWN depth: the surface
					 * minus the full-rate ground through a Catmull-Rom patch, so the
					 * fade's edge is a smooth curve through the game's heights, not
					 * the texel mask (bungo 2026-09-28: "looks kind of low quality") */
					const int S = SHORE_SUB;
					auto lerpC = [&]( float a, float b, float c, float d, float s0, float t0 ) {
						return ( a * ( 1 - s0 ) + b * s0 ) * ( 1 - t0 ) + ( d * ( 1 - s0 ) + c * s0 ) * t0;
					};
					auto chan = [&]( int k, int sh ) { return float( ( q.rgbaC[k] >> sh ) & 0xFF ) / 255.0f; };
					for ( int j = 0; j < S; j++ )
						for ( int i = 0; i < S; i++ ) {
							WaterQuad sq = q;
							sq.x0 = q.x0 + ( q.x1 - q.x0 ) * float( i ) / float( S );
							sq.x1 = q.x0 + ( q.x1 - q.x0 ) * float( i + 1 ) / float( S );
							sq.y0 = q.y0 + ( q.y1 - q.y0 ) * float( j ) / float( S );
							sq.y1 = q.y0 + ( q.y1 - q.y0 ) * float( j + 1 ) / float( S );
							static const int SC[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
							for ( int k = 0; k < 4; k++ ) {
								const float s0 = float( i + SC[k][0] ) / float( S ), t0 = float( j + SC[k][1] ) / float( S );
								sq.dz[k] = lerpC( q.dz[0], q.dz[1], q.dz[2], q.dz[3], s0, t0 );
								if ( q.cornerColour ) {
									float rgb[3];
									for ( int ch = 0; ch < 3; ch++ )
										rgb[ch] = lerpC( chan( 0, ch * 8 ), chan( 1, ch * 8 ), chan( 2, ch * 8 ), chan( 3, ch * 8 ), s0, t0 );
									sq.rgbaC[k] = packRgba( rgb[0], rgb[1], rgb[2],
										lerpC( chan( 0, 24 ), chan( 1, 24 ), chan( 2, 24 ), chan( 3, 24 ), s0, t0 ) );
								}
								const float wx = q.x0 + ( q.x1 - q.x0 ) * s0, wy = q.y0 + ( q.y1 - q.y0 ) * t0;
								const float t = qBound( 0.0f, ( q.z + sq.dz[k] - groundAt( wx, wy ) ) / WATER_SHORE_FADE, 1.0f );
								sq.fade[k] = t * t * ( 3.0f - 2.0f * t );
							}
							quads.push_back( sq );
							surfAtQuad.push_back( std::nanf( "" ) );
						}
					fadedQuads++;
				} else if ( q.x1 > q.x0 && q.y1 > q.y0 ) {
					quads.push_back( q );
					surfAtQuad.push_back( ( flat || isRing ) ? std::nanf( "" )
						: q.z + dls[size_t( v ) * size_t( W ) + size_t( u )] );
				}
				u = e;
			}
		}
		std::vector<float> readZ;
		const int shapes = addWaterShapes( nif, quads, blend || fadedQuads > 0, readZ );
		// flatness, from the read-back vertices: one height per body
		QHash<quint16, QPair<float, float>> span;
		for ( size_t k = 0; k < quads.size(); k++ )
			for ( int c = 0; c < 4; c++ ) {
				const float z = readZ[k * 4 + size_t( c )];
				auto it = span.find( quads[k].body );
				if ( it == span.end() )
					span.insert( quads[k].body, qMakePair( z, z ) );
				else
					it.value() = qMakePair( qMin( it.value().first, z ), qMax( it.value().second, z ) );
			}
		double spread = 0.0, offTable = 0.0;
		for ( auto it = span.constBegin(); it != span.constEnd(); ++it ) {
			spread = qMax( spread, double( it.value().second - it.value().first ) );
			offTable = qMax( offTable, double( qAbs( it.value().first - table[it.key()].waterHeight ) ) );
		}
		QList<quint16> order = count.keys();
		std::sort( order.begin(), order.end(), [&]( quint16 a, quint16 b ) {
			return count[a] != count[b] ? count[a] > count[b] : a < b;
		} );
		QStringList biggest;
		for ( int i = 0; i < order.size() && i < 6; i++ ) {
			const LodtWaterBody & B = table[order[i]];
			biggest << QString( "body %1 %2 at %3 units, %L4 texels" ).arg( order[i] )
				.arg( QLatin1String( waterClassName( B.cls ) ) )
				.arg( double( B.waterHeight ), 0, 'f', 2 ).arg( count[order[i]] );
		}
		note << QString( "water (%1 view): %2 bodies of %3 in this region, %L4 wet texels at %5 a cell "
				"(the body plane is %6), drawn as %L7 flat quads in %8 shapes, %9" )
			.arg( view ).arg( table.size() ).arg( f.bodyCount() ).arg( wet ).arg( r ).arg( bodyS )
			.arg( qint64( quads.size() ) ).arg( shapes )
			.arg( blend ? QString( "semi-transparent (alpha %1)" ).arg( double( WATER_PLAIN_A ), 0, 'f', 2 )
				: QStringLiteral( "opaque so the colours read true" ) );
		note << QString( "shore fade: %L1 texels near a shore, each cut into %3x%3 quads, fade to clear as the water's depth over "
				"the full-rate ground falls from %2 units to 0" )
			.arg( fadedQuads ).arg( double( WATER_SHORE_FADE ), 0, 'f', 0 ).arg( SHORE_SUB );
		note << QString( "water bodies drawn, biggest first: %1" ).arg( biggest.join( QStringLiteral( "; " ) ) );
		note << QString( "water flatness: largest height spread inside one body %1 units over %2 bodies, "
				"largest distance from the body table's height %3 (read back from the built vertices)" )
			.arg( spread, 0, 'f', 4 ).arg( span.size() ).arg( offTable, 0, 'f', 4 );
		{
			/* The surface plane, and whether the drawn sheet follows it: the mean
			 * of a sloped quad's four READ-BACK corners against the file's surface
			 * at that texel (equal on a plane-shaped slope; a body's edge, where a
			 * corner has fewer neighbours, is where they part). */
			double offSurf = 0.0;
			qint64 checked = 0;
			for ( size_t k = 0; k < quads.size(); k++ ) {
				if ( std::isnan( surfAtQuad[k] ) )
					continue;
				const double mean = ( double( readZ[k * 4] ) + readZ[k * 4 + 1] + readZ[k * 4 + 2] + readZ[k * 4 + 3] ) / 4.0;
				offSurf = qMax( offSurf, qAbs( mean - double( surfAtQuad[k] ) ) );
				checked++;
			}
			if ( f.surfacePlaneSamples() <= 0 )
				note << QStringLiteral( "water surface: this file has no surface plane; every body drawn flat at its height" );
			else
				note << QString( "water surface: plane at %1 a cell; %L2 of %L3 wet texels off their body's height "
						"(%4..%5 units) in %6 sloped bodies, drawn as %L7 one-texel quads whose read-back "
						"corner mean is at most %8 units from the file's surface" )
					.arg( f.surfacePlaneSamples() ).arg( slopedTexels ).arg( wet )
					.arg( double( dlLo ), 0, 'f', 2 ).arg( double( dlHi ), 0, 'f', 2 ).arg( sloped.size() )
					.arg( checked ).arg( offSurf, 0, 'f', 3 );
		}
		note << QString( "ground above water: %L1 of %L2 wet texels have the file's own full-rate ground "
				"at or above their body's water; %L3 have the view's terrain mesh (%4 a cell) above it "
				"at the texel centre, where the coarser mesh is drawn over the water" )
			.arg( aboveFull ).arg( wet ).arg( aboveMesh ).arg( s.n );
		note << QString( "shore ring: %L1 dry texels past the bodies' edges (reach %2 texels) drawn where "
				"the view's terrain mesh dips below the water, so the ground cuts the shoreline" )
			.arg( ringTexels ).arg( ringReach );

		switch ( plane ) {
		case LodtPlane::WaterHeight:
			if ( hPinned )
				note << QString( "water height: ramp PINNED to %1..%2 units (WW_LODL_HEIGHT_RANGE), heights "
						"outside it clamp to its ends; this region's water spans %3..%4 units" )
					.arg( double( hLo ), 0, 'f', 1 ).arg( double( hHi ), 0, 'f', 1 )
					.arg( double( hSeenLo ), 0, 'f', 1 ).arg( double( hSeenHi ), 0, 'f', 1 );
			for ( int k = 0; k <= 4; k++ ) {
				const float t = float( k ) / 4.0f;
				legend << QString( "%1 units = %2" ).arg( double( hLo + ( hHi - hLo ) * t ), 0, 'f', 1 )
					.arg( rgbText( waterHeightRgba( t ) ) );
			}
			break;
		case LodtPlane::WaterType: {
			QMap<quint32, bool> forms;
			for ( auto it = table.constBegin(); it != table.constEnd(); ++it )
				forms.insert( it.value().watrForm, worldDef && it.value().watrForm == f.defaultWaterType() );
			for ( auto it = forms.constBegin(); it != forms.constEnd(); ++it )
				legend << QString( "WATR %1%2 = %3" ).arg( it.key(), 8, 16, QLatin1Char( '0' ) )
					.arg( it.value() ? QStringLiteral( " (worldspace default)" ) : QString() )
					.arg( rgbText( waterTypeRgba( it.value(), it.key() ) ) );
			break;
		}
		case LodtPlane::WaterBodyId:
			for ( int i = 0; i < order.size() && i < 12; i++ )
				legend << QString( "body %1 %2 = %3" ).arg( order[i] )
					.arg( QLatin1String( waterClassName( table[order[i]].cls ) ) )
					.arg( rgbText( waterBodyRgba( order[i] ) ) );
			break;
		case LodtPlane::WaterFlow: {
			if ( flowS <= 0 ) {
				note << QStringLiteral( "water flow: ABSENT -- this file has no flow plane; plain water drawn" );
				break;
			}
			static const char * const DIRS[8] = { "east", "north-east", "north", "north-west",
				"west", "south-west", "south", "south-east" };
			QList<quint16> speeds = speedsSeen.keys();
			std::sort( speeds.begin(), speeds.end() );
			for ( quint16 sp : speeds ) {
				if ( sp == 0 )
					continue;
				for ( int d = 0; d < 8; d++ )
					legend << QString( "flowing %1 (speed %2) = %3" ).arg( QLatin1String( DIRS[d] ) ).arg( sp )
						.arg( rgbText( waterFlowRgba( quint16( ( d * 32 ) | ( sp << 8 ) ) ) ) );
			}
			legend << QString( "still = %1" ).arg( rgbText( waterStillRgba() ) );
			break;
		}
		case LodtPlane::WaterShore:
			if ( shoreS <= 0 ) {
				note << QStringLiteral( "shore distance: ABSENT -- this file has no shore plane; plain water drawn" );
				break;
			}
			for ( int sv : { 0, 16, 64, 128, 255 } )
				legend << QString( "%1%2 units from shore = %3" ).arg( sv == 255 ? QStringLiteral( "at least " ) : QString() )
					.arg( double( float( sv ) * f.shoreQuantum() ), 0, 'f', 0 )
					.arg( rgbText( waterShoreRgba( sv ) ) );
			break;
		case LodtPlane::CellFlags:
			legend << QString( "water and land = %1" ).arg( rgbText( cellFlagsRgba( 3 ) ) )
				<< QString( "water only = %1" ).arg( rgbText( cellFlagsRgba( 1 ) ) )
				<< QString( "land only = %1" ).arg( rgbText( cellFlagsRgba( 2 ) ) )
				<< QString( "neither = %1" ).arg( rgbText( cellFlagsRgba( 0 ) ) );
			break;
		case LodtPlane::WaterDepth: {
			static const char * const BANDS[6] = { "ground at or above the water", "0 to 128 units",
				"128 to 512 units", "512 to 1024 units", "1024 to 2048 units", "2048 units and deeper" };
			/* the picture blends between the stops (waterDepthRgba), so each
			 * swatch names the depth it is pinned AT, not a range */
			static const char * const STOPS[6] = { "ground at or above the water", "0 units",
				"128 units", "512 units", "1024 units", "2048 units and deeper" };
			QStringList counts;
			for ( int b = 0; b < 6; b++ ) {
				legend << QString( "%1 = %2" ).arg( QLatin1String( STOPS[b] ) ).arg( rgbText( waterDepthBandRgba( b ) ) );
				counts << QString( "%1 %L2" ).arg( QLatin1String( BANDS[b] ) ).arg( depthBands[b] );
			}
			note << QString( "water depth: the water surface (body height plus the surface plane) minus the "
					"file's full-rate ground under each texel; deepest %1 units; texels per band: %2" )
				.arg( double( depthMax ), 0, 'f', 1 ).arg( counts.join( QStringLiteral( "; " ) ) );
			/* WW_LODL_DEPTH_PROBE="x,y;x,y": world points to report, so a gate can
			 * quote numbers at named places and check them against the file. */
			const QList<QByteArray> pts = wwEnv( "WW_LODL_DEPTH_PROBE" ).split( ';' );
			for ( const QByteArray & p : pts ) {
				const QList<QByteArray> xy = p.split( ',' );
				if ( xy.size() != 2 )
					continue;
				const float wx = xy[0].trimmed().toFloat(), wy = xy[1].trimmed().toFloat();
				const int bx = int( std::floor( ( wx - float( minX ) * 4096.0f ) * float( bodyS ) / 4096.0f ) );
				const int by = int( std::floor( ( wy - float( minY ) * 4096.0f ) * float( bodyS ) / 4096.0f ) );
				const quint16 id = ( bx >= 0 && by >= 0 ) ? f.bodyIdAt( bx, by ) : quint16( 0 );
				LodtWaterBody B;
				if ( !id || !f.waterBody( id, B ) ) {
					note << QString( "water depth probe %1,%2: no water body there" ).arg( double( wx ) ).arg( double( wy ) );
					continue;
				}
				const float ground = f.height( bx * fullStep, by * fullStep );
				const float surf = B.waterHeight + f.surfaceDeltaAt( bx, by );   // the per-point surface
				note << QString( "water depth probe %1,%2: body %3 water %4, ground %5 at full-rate sample %6,%7, "
						"depth %8 units, band \"%9\"" )
					.arg( double( wx ) ).arg( double( wy ) ).arg( id ).arg( double( surf ), 0, 'f', 2 )
					.arg( double( ground ), 0, 'f', 2 ).arg( bx * fullStep ).arg( by * fullStep )
					.arg( double( surf - ground ), 0, 'f', 1 )
					.arg( QLatin1String( BANDS[waterDepthBand( surf - ground )] ) );
			}
			break;
		}
		default:
			legend << QString( "water = %1" ).arg( rgbText( waterPlainRgba() ) );
			break;
		}
	} else {
		/* Version 2 (or a version 3 written without bodies): no body plane, so one
		 * sheet per cell, and only where the cell's water is above its lowest
		 * ground -- a cell whose ground is all above its water has nothing to show. */
		float wLo = 3.4e38f, wHi = -3.4e38f;
		struct CellW { int cx, cy; float wh; quint16 wt, fl; };
		std::vector<CellW> cells;
		qint64 flagged = 0, dry = 0;
		for ( int cy = spec.y0; cy <= spec.y1; cy++ )
			for ( int cx = spec.x0; cx <= spec.x1; cx++ ) {
				float lo, hi, wh;
				quint16 wt, fl;
				if ( !f.cell( cx, cy, lo, hi, wh, wt, fl ) || !( fl & 1u ) )
					continue;
				flagged++;
				if ( !( wh > lo ) ) {
					dry++;
					continue;
				}
				cells.push_back( { cx, cy, wh, wt, fl } );
				wLo = qMin( wLo, wh );
				wHi = qMax( wHi, wh );
			}
		const bool bodyPlane = plane == LodtPlane::WaterBodyId || plane == LodtPlane::WaterFlow
			|| plane == LodtPlane::WaterShore || plane == LodtPlane::WaterDepth;
		for ( const CellW & c : cells ) {
			WaterQuad q;
			q.x0 = float( c.cx ) * 4096.0f;
			q.y0 = float( c.cy ) * 4096.0f;
			q.x1 = q.x0 + 4096.0f;
			q.y1 = q.y0 + 4096.0f;
			q.z = c.wh;
			switch ( plane ) {
			case LodtPlane::WaterHeight:
				q.rgba = waterHeightRgba( ( wHi > wLo ) ? ( c.wh - wLo ) / ( wHi - wLo ) : 0.5f );
				break;
			case LodtPlane::WaterType:
				q.rgba = waterTypeRgba( c.wt == 0xFFFFU, c.wt < quint16( f.watrCount() )
					? f.watrForm( c.wt ) : quint32( c.wt ) );
				break;
			case LodtPlane::CellFlags:
				q.rgba = cellFlagsRgba( c.fl );
				break;
			default:
				q.rgba = waterPlainRgba();
				break;
			}
			quads.push_back( q );
		}
		std::vector<float> readZ;
		const int shapes = addWaterShapes( nif, quads, blend || bodyPlane, readZ );
		note << QString( "water (%1 view): this file has no water bodies (version %2), so the water is "
				"one flat sheet per cell: %3 cells drawn, %4 cells flagged with water but dry "
				"(their water height is at or below their lowest ground) left out; %5 shapes" )
			.arg( view ).arg( f.headerVersion() ).arg( qint64( cells.size() ) ).arg( dry ).arg( shapes );
		Q_UNUSED( flagged );
		if ( bodyPlane )
			note << QString( "%1: ABSENT -- this file has no water bodies, so there is no %1 to "
					"paint; plain water drawn" ).arg( view );
		else if ( plane == LodtPlane::WaterHeight && !cells.empty() )
			for ( int k = 0; k <= 4; k++ ) {
				const float t = float( k ) / 4.0f;
				legend << QString( "%1 units = %2" ).arg( double( wLo + ( wHi - wLo ) * t ), 0, 'f', 1 )
					.arg( rgbText( waterHeightRgba( t ) ) );
			}
		else if ( plane == LodtPlane::CellFlags )
			legend << QString( "water and land = %1" ).arg( rgbText( cellFlagsRgba( 3 ) ) )
				<< QString( "water only = %1" ).arg( rgbText( cellFlagsRgba( 1 ) ) );
		else if ( plane == LodtPlane::WaterType ) {
			QMap<quint16, bool> types;
			for ( const CellW & c : cells )
				types.insert( c.wt, true );
			for ( auto it = types.constBegin(); it != types.constEnd(); ++it ) {
				const quint16 wt = it.key();
				const quint32 form = wt < quint16( f.watrCount() ) ? f.watrForm( wt ) : quint32( wt );
				legend << ( wt == 0xFFFFU ? QStringLiteral( "worldspace default" )
						: QString( "WATR %1" ).arg( form, 8, 16, QLatin1Char( '0' ) ) )
					+ QStringLiteral( " = " ) + rgbText( waterTypeRgba( wt == 0xFFFFU, form ) );
			}
		} else if ( plane == LodtPlane::Height || bodyPlane )
			legend << QString( "water = %1" ).arg( rgbText( waterPlainRgba() ) );
	}
	if ( !legend.isEmpty() )
		note << QString( "water legend (%1): %2" ).arg( view ).arg( legend.join( QStringLiteral( "; " ) ) );
}

} // namespace

bool nifCreateLodtTerrainScene( NifModel * nif, const QString & lodtPath,
	const LodtRegionSpec & specIn, QString * error, QString * notes )
{
	/* The region can widen here, and only here: a lit view snaps outward to
	 * whole sheet tiles so that no mesh tile straddles two sheets. Every other
	 * route sees the caller's own rectangle. */
	LodtRegionSpec spec = specIn;
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( !nif )
		return fail( QStringLiteral( "no model" ) );

	QElapsedTimer timer;
	timer.start();

	LodtFile f;
	if ( !f.open( lodtPath, error ) )
		return false;

	LodtWorldInfo info;
	lodtInfoFrom( f, info );

	/* ---- the `.lodt` sheet pyramid, when one is beside the file ----------
	 *
	 *  A HEIGHT view of a worldspace whose sheets were baked is drawn LIT:
	 *  the bake's own colour sheet in slot 0 and its `_msn` in slot 1, per
	 *  sheet tile. Any other plane, or no pyramid, and this whole block does
	 *  nothing and the inline-colour data view is exactly what it was.
	 */
	LodtSheets sheets;
	QStringList sheetNote;
	/* WW_LODL_CHANNEL=<name>, the terrain half (lane CHANVIEW1). Read once, here,
	 * so the tile binding below and the vertex-colour block further down cannot
	 * disagree about which channel this run is. */
	QString sheetChanGiven;
	int sheetChanBin = 0;
	const LodlChannel sheetChan = lodlChannelFromEnv( &sheetChanGiven, &sheetChanBin );
	/* THE WATER, DRAWN AS WATER (lane WATER1, bungo 2026-09-27: "the water should
	 * be flat, you're not actually showing me the water with baked data").
	 *
	 * The default view draws every water body as a flat, semi-transparent sheet
	 * at its body's height over the ground. A WATER plane view (water height,
	 * water type, body id, flow, shore, cell flags) paints its numbers on that
	 * sheet instead of on the ground, and the ground under it goes back to its
	 * normal view -- which is why the plane is swapped to Height here, before
	 * the sheet pyramid is looked for. Channel views (WW_LODL_CHANNEL, WW_LODL_AO)
	 * and the other ground planes are about the ground and get no water.
	 *
	 * WW_LODL_WATER=0 puts everything back exactly as it was: no water shapes,
	 * and the water planes painted on the ground. It exists for the identity
	 * gate, not as a feature switch. */
	const LodtPlane askedPlane = spec.plane;
	const bool waterForcedOff = wwEnv( "WW_LODL_WATER" ) == "0";
	LodtPlane waterPlane = LodtPlane::Height;   // Height = the plain water colour
	bool drawWater = false;
	if ( !waterForcedOff ) {
		switch ( spec.plane ) {
		case LodtPlane::WaterHeight:
		case LodtPlane::WaterType:
		case LodtPlane::WaterBodyId:
		case LodtPlane::WaterFlow:
		case LodtPlane::WaterShore:
		case LodtPlane::WaterDepth:
		case LodtPlane::CellFlags:
			waterPlane = spec.plane;
			spec.plane = LodtPlane::Height;
			drawWater = true;
			break;
		case LodtPlane::Height:
			drawWater = sheetChanGiven.isEmpty()
				&& wwEnvInt( "WW_LODL_AO" ) == 0;
			break;
		default:
			break;
		}
	}
	bool haveSheets = false;
	int sheetTilesX = 0, sheetTilesY = 0, sheetDim = 0, sheetTilesFound = 0;
	if ( spec.plane == LodtPlane::Height ) {
		QString why;
		if ( sheets.open( lodtPath, &why ) ) {
			sheetDim = qMax( 1, sheets.levelDim() );
			auto floorDiv = []( int a, int b ) {
				return ( a >= 0 ) ? a / b : -( ( -a + b - 1 ) / b );
			};
			const int w = sheets.west(), sth = sheets.south();
			const int sx0 = w + floorDiv( spec.x0 - w, sheetDim ) * sheetDim;
			const int sx1 = w + ( floorDiv( spec.x1 - w, sheetDim ) + 1 ) * sheetDim - 1;
			const int sy0 = sth + floorDiv( spec.y0 - sth, sheetDim ) * sheetDim;
			const int sy1 = sth + ( floorDiv( spec.y1 - sth, sheetDim ) + 1 ) * sheetDim - 1;
			// never past what the sheets hold, nor past what the .lodl holds
			if ( sx0 >= sheets.west() && sx1 <= sheets.east()
				&& sy0 >= sheets.south() && sy1 <= sheets.north()
				&& sx0 >= info.cellMinX && sx1 <= info.cellMaxX
				&& sy0 >= info.cellMinY && sy1 <= info.cellMaxY ) {
				if ( sx0 != spec.x0 || sy0 != spec.y0 || sx1 != spec.x1 || sy1 != spec.y1 )
					sheetNote << QString( "region widened from [%1,%2]..[%3,%4] to whole "
							"sheet tiles of %5 cells" )
						.arg( spec.x0 ).arg( spec.y0 ).arg( spec.x1 ).arg( spec.y1 )
						.arg( sheetDim );
				spec.x0 = sx0;
				spec.y0 = sy0;
				spec.x1 = sx1;
				spec.y1 = sy1;
				sheetTilesX = ( sx1 - sx0 + 1 ) / sheetDim;
				sheetTilesY = ( sy1 - sy0 + 1 ) / sheetDim;
				haveSheets = true;
			} else {
				sheetNote << QString( "sheets cover cells [%1,%2]..[%3,%4] and this region "
						"snaps outside that, so the data view is drawn instead" )
					.arg( sheets.west() ).arg( sheets.south() )
					.arg( sheets.east() ).arg( sheets.north() );
			}
		} else {
			sheetNote << QString( "no .lodt sheets (%1); drawing the inline-colour data view" )
				.arg( why );
		}
	}

	if ( !lodtEstimateRegion( info, spec, nullptr, nullptr, error ) )
		return false;

	const int spc = info.samplesPerCell;
	const int n = lodtRate( info, spec.lod );
	const int step = qMax( 1, spc / n );
	const int cellsXr = spec.x1 - spec.x0 + 1;
	const int cellsYr = spec.y1 - spec.y0 + 1;
	const int gridW = cellsXr * n + 1;
	const int gridH = cellsYr * n + 1;
	const int lastX = ( ( f.cellsX() * spc - 1 ) / step ) * step;
	const int lastY = ( ( f.cellsY() * spc - 1 ) / step ) * step;
	const int baseX = ( spec.x0 - info.cellMinX ) * spc;
	const int baseY = ( spec.y0 - info.cellMinY ) * spc;

	/* The pyramid is PROGRESSIVE, so a subsampled walk alternates between the
	 * level that stores every step-th sample and the one that stores every
	 * 2*step-th; a one-block cache then misses on every single sample. Hold a
	 * couple of full block rows at both levels instead. Commonwealth at 8 a
	 * cell: 48 + 24 blocks a row, ~6 KB each. */
	f.setBlockCacheSize( 256 );

	auto gxOf = [&]( int i ) { return qMin( baseX + i * step, lastX ); };
	auto gyOf = [&]( int j ) { return qMin( baseY + j * step, lastY ); };

	std::vector<float> z( size_t( gridW ) * size_t( gridH ), 0.0f );
	for ( int j = 0; j < gridH; j++ ) {
		const int gy = gyOf( j );
		for ( int i = 0; i < gridW; i++ )
			z[size_t( j ) * gridW + i] = f.height( gxOf( i ), gy );
	}
	const qint64 msHeights = timer.elapsed();

	QStringList note;
	note << QString( "lodl %1: cells [%2,%3]..[%4,%5], %6 samples a cell "
			"(file %7), spacing %8 units, grid %9x%10" )
		.arg( QFileInfo( lodtPath ).fileName() )
		.arg( spec.x0 ).arg( spec.y0 ).arg( spec.x1 ).arg( spec.y1 )
		.arg( n ).arg( spc ).arg( double( 4096.0f / float( n ) ), 0, 'f', 1 )
		.arg( gridW ).arg( gridH );
	note << QString( "heights read in %1 ms" ).arg( msHeights );

	TerrainSurface s;
	s.rootName = QString( "%1 [%2,%3]..[%4,%5] LOD%6 %7" )
		.arg( QFileInfo( lodtPath ).completeBaseName() )
		.arg( spec.x0 ).arg( spec.y0 ).arg( spec.x1 ).arg( spec.y1 )
		.arg( spec.lod ).arg( QLatin1String( lodtPlaneKey( askedPlane ) ) );
	s.cellX0 = spec.x0;
	s.cellY0 = spec.y0;
	s.cellsX = cellsXr;
	s.cellsY = cellsYr;
	s.n = n;
	s.spacing = 4096.0f / float( n );
	s.z.swap( z );

	if ( haveSheets ) {
		s.sheetDim = sheetDim;
		s.sheetTilesX = sheetTilesX;
		s.sheetTilesY = sheetTilesY;
		s.uvBias = sheets.uvBias();
		s.uvScale = sheets.uvScale();
		s.tileDiffuse.assign( size_t( sheetTilesX ) * size_t( sheetTilesY ), QString() );
		s.tileNormal.assign( s.tileDiffuse.size(), QString() );
		QStringList missing;
		for ( int sty = 0; sty < sheetTilesY; sty++ ) {
			// sty 0 is the NORTH row of the region, the sheets' own order
			const int cellY = spec.y1 - sty * sheetDim;
			for ( int stx = 0; stx < sheetTilesX; stx++ ) {
				const int cellX = spec.x0 + stx * sheetDim;
				int gx = 0, gy = 0;
				if ( !sheets.tileOfCell( cellX, cellY, &gx, &gy ) )
					continue;
				LodtSheetTile t;
				QString why;
				if ( !sheets.tile( gx, gy, t, &why ) ) {
					if ( missing.size() < 4 )
						missing << QString( "(%1,%2) %3" ).arg( gx ).arg( gy ).arg( why );
					continue;
				}
				const size_t at = size_t( sty ) * size_t( sheetTilesX ) + size_t( stx );
				/* WW_LODL_CHANNEL=normal / =emissive: the sheet BEING ASKED ABOUT is
				 * bound where the colour sheet goes, so what is photographed is that
				 * sheet's own texels and not a re-encoding of them. Unlit is the
				 * caller's WW_LOD_CHANNEL=12 (raw base colour), the same way the
				 * stock `.bto` channel views do it. */
				s.tileDiffuse[at] = ( sheetChan == LodlChannel::Normal && !t.msn.isEmpty() )
					? t.msn
					: ( sheetChan == LodlChannel::Emissive && !t.emissive.isEmpty() )
						? t.emissive : t.colour;
				s.tileNormal[at] = t.msn;
				sheetTilesFound++;
			}
		}
		if ( sheetTilesFound == 0 ) {
			// nothing to draw with: fall all the way back rather than render black
			s.sheetDim = 0;
			s.tileDiffuse.clear();
			s.tileNormal.clear();
			s.uvBias = 0.0f;
			s.uvScale = 1.0f;
			haveSheets = false;
			sheetNote << QStringLiteral( "no sheet tile of this region unpacked; "
				"drawing the inline-colour data view" );
		}
		if ( !missing.isEmpty() )
			sheetNote << QString( "%1 sheet tiles could not be unpacked: %2" )
				.arg( missing.size() ).arg( missing.join( QStringLiteral( "; " ) ) );
		if ( haveSheets ) {
			sheetNote << QString( "lit from %1: level dim %2, %3x%4 tiles over this region, "
					"%5 unpacked; UV inset %6 + t x %7 (border %8 of %9 texels)" )
				.arg( QFileInfo( sheets.containerPath() ).fileName() )
				.arg( sheetDim ).arg( sheetTilesX ).arg( sheetTilesY ).arg( sheetTilesFound )
				.arg( double( s.uvBias ), 0, 'f', 5 ).arg( double( s.uvScale ), 0, 'f', 5 )
				.arg( sheets.borderTexels() ).arg( sheets.storedTexels() );
			sheetNote << sheets.notes();
		}
	}
	note << sheetNote;

	if ( spec.plane != LodtPlane::Height ) {
		/* Every plane view forces the diffuse WHITE, so the picture is the
		 * plane and not the plane times the Height view's grey. */
		s.diffuse = QStringLiteral( "#FFFFFFFF" );
		s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );

		const int cellsXall = f.cellsX();
		auto cellOf = [&]( int gx, int gy, int & cx, int & cy ) {
			cx = qBound( info.cellMinX, info.cellMinX + gx / spc, info.cellMaxX );
			cy = qBound( info.cellMinY, info.cellMinY + gy / spc, info.cellMaxY );
		};

		switch ( spec.plane ) {

		case LodtPlane::AmbientOcclusion: {
			const int aoS = f.aoSamples();
			int lo = 255, hi = 0;
			double sum = 0.0;
			for ( int j = 0; j < gridH; j++ ) {
				const int ay = gyOf( j ) * aoS / spc;
				for ( int i = 0; i < gridW; i++ ) {
					const int v = f.aoSample( gxOf( i ) * aoS / spc, ay );
					lo = qMin( lo, v );
					hi = qMax( hi, v );
					sum += v;
					const float g = float( v ) / 255.0f;
					s.rgba[size_t( j ) * gridW + i] = packRgba( g, g, g );
				}
			}
			note << QString( "AO plane %1x%2 texels at %3 a cell; values %4..%5, mean %6 "
					"(255 = open sky)" )
				.arg( cellsXall * aoS ).arg( f.cellsY() * aoS ).arg( aoS )
				.arg( lo ).arg( hi )
				.arg( sum / double( gridW ) / double( gridH ), 0, 'f', 1 );
			break;
		}

		case LodtPlane::LandTextureBlend: {
			qint64 painted = 0;
			int layersSeen = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const int gx = gxOf( i );
					int cx = 0, cy = 0;
					cellOf( gx, gy, cx, cy );
					const int quad = ( ( ( gy % spc ) >= spc / 2 ) ? 2 : 0 )
						| ( ( ( gx % spc ) >= spc / 2 ) ? 1 : 0 );
					quint16 qslots[6];
					f.quadrantSlots( cx, cy, quad, qslots );
					float r = 0.28f, g = 0.26f, b = 0.24f;
					if ( qslots[5] != 0xFFFFU && qslots[5] < quint16( f.ltexCount() ) )
						hashColour( f.ltexForm( qslots[5] ), r, g, b );
					const quint16 w = f.alphaWord( gx, gy );
					bool any = false;
					// slot 0 is the TOP layer, drawn last, so composite upward
					for ( int layer = 4; layer >= 0; layer-- ) {
						const int a = ( w >> ( 3 * layer ) ) & 7;
						if ( !a || qslots[layer] == 0xFFFFU
							|| qslots[layer] >= quint16( f.ltexCount() ) )
							continue;
						any = true;
						layersSeen = qMax( layersSeen, layer + 1 );
						float lr, lg, lb;
						hashColour( f.ltexForm( qslots[layer] ), lr, lg, lb );
						const float t = float( a ) / 7.0f;
						r += ( lr - r ) * t;
						g += ( lg - g ) * t;
						b += ( lb - b ) * t;
					}
					if ( any )
						painted++;
					s.rgba[size_t( j ) * gridW + i] = packRgba( r, g, b );
				}
			}
			note << QString( "land texture blend: %1 LTEX records; %2 of %3 samples "
					"(%4%) carry a layer over their quadrant's base, deepest stack %5" )
				.arg( f.ltexCount() ).arg( painted )
				.arg( qint64( gridW ) * gridH )
				.arg( 100.0 * double( painted ) / double( qint64( gridW ) * gridH ), 0, 'f', 1 )
				.arg( layersSeen );
			break;
		}

		case LodtPlane::TerrainColour: {
			/* TWO different questions, and counting the first as the second is
			 * how this note lied once (2026-09-09): a sample can CARRY a
			 * colour record and still be white. The writer packs
			 * R<<11 | G<<6 | B and never touches bit 5, so pure white is
			 * 0xFFDF while 0xFFFF is the no-record word -- `w != 0xFFFF`
			 * therefore counts RECORDS, not tints. A picture shows the TINT,
			 * so that is what the headline number has to be. */
			qint64 tinted = 0, recorded = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const quint16 w = f.colourWord( gxOf( i ), gy );
					// R at bits 11-15, G at 6-10, B at 0-4; bit 5 unused
					const int cr = ( w >> 11 ) & 31, cg = ( w >> 6 ) & 31, cb = w & 31;
					if ( w != 0xFFFFU )
						recorded++;
					if ( cr != 31 || cg != 31 || cb != 31 )
						tinted++;
					s.rgba[size_t( j ) * gridW + i] = packRgba(
						float( cr ) / 31.0f, float( cg ) / 31.0f, float( cb ) / 31.0f );
				}
			}
			note << QString( "terrain vertex tint (multiplies the ground textures; the ground's "
					"colour is the VT colour sheet): %1 of %2 samples (%3%) carry a tint, "
					"%4 carry a colour record. A region with no tint paints white -- "
					"the file's own answer, not a plane that went unread" )
				.arg( tinted ).arg( qint64( gridW ) * gridH )
				.arg( 100.0 * double( tinted ) / double( qint64( gridW ) * gridH ), 0, 'f', 1 )
				.arg( recorded );
			break;
		}

		case LodtPlane::GroundCover: {
			qint64 covered = 0;
			quint16 seen = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const quint16 m = f.groundCover( gxOf( i ), gy );
					seen |= m;
					if ( !m ) {
						s.rgba[size_t( j ) * gridW + i] = packRgba( 0.10f, 0.10f, 0.12f );
						continue;
					}
					covered++;
					int lowest = 0;
					while ( lowest < 15 && !( m & ( 1u << lowest ) ) )
						lowest++;
					int bits = 0;
					for ( int b = 0; b < 16; b++ )
						if ( m & ( 1u << b ) )
							bits++;
					float r, g, b2;
					hashColour( f.gcvrCount() > lowest ? f.gcvrForm( lowest ) : quint32( lowest ),
						r, g, b2 );
					const float k = 0.45f + 0.55f * float( bits ) / 8.0f;
					s.rgba[size_t( j ) * gridW + i] = packRgba( r * k, g * k, b2 * k );
				}
			}
			note << QString( "ground cover: %1 GCVR records, mask bits used 0x%2, "
					"%3 of %4 samples carry a cover" )
				.arg( f.gcvrCount() ).arg( seen, 0, 16 ).arg( covered )
				.arg( qint64( gridW ) * gridH );
			// GCVR is a Fallout 76 terrain record; Fallout4.esm has none (LODGEN_BTD_FORMAT
			// invariant 12), so an FO4 file never sets this section
			if ( f.gcvrCount() == 0 )
				note << QStringLiteral( "ground cover: this file has no GCVR records (a Fallout 4 "
					"plugin never has any), so the plane is empty by construction -- the Fallout 4 "
					"ground cover is the VT mask sheet's A channel (WW_LODL_CHANNEL=mask-a)" );
			break;
		}

		case LodtPlane::WaterHeight:
		case LodtPlane::WaterType:
		case LodtPlane::CellFlags:
		case LodtPlane::CellHeightRange: {
			/* Per-cell planes. One pass over the region's cells for the range,
			 * then paint; a sample takes its own cell's value, so the picture
			 * is honestly cell-shaped rather than interpolated. */
			float wLo = 3.4e38f, wHi = -3.4e38f, reliefMax = 0.0f;
			qint64 water = 0, land = 0;
			for ( int cy = spec.y0; cy <= spec.y1; cy++ ) {
				for ( int cx = spec.x0; cx <= spec.x1; cx++ ) {
					float lo, hi, wh;
					quint16 wt, fl;
					if ( !f.cell( cx, cy, lo, hi, wh, wt, fl ) )
						continue;
					if ( fl & 1u ) {
						water++;
						wLo = qMin( wLo, wh );
						wHi = qMax( wHi, wh );
					}
					if ( fl & 2u ) {
						land++;
						reliefMax = qMax( reliefMax, hi - lo );
					}
				}
			}
			if ( wLo > wHi ) {
				wLo = 0.0f;
				wHi = 0.0f;
			}
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					int cx = 0, cy = 0;
					cellOf( gxOf( i ), gy, cx, cy );
					float lo = 0, hi = 0, wh = 0;
					quint16 wt = 0xFFFFU, fl = 0;
					f.cell( cx, cy, lo, hi, wh, wt, fl );
					quint32 c = packRgba( 0.08f, 0.08f, 0.10f );
					if ( spec.plane == LodtPlane::WaterHeight ) {
						if ( fl & 1u ) {
							const float t = ( wHi > wLo ) ? ( wh - wLo ) / ( wHi - wLo ) : 0.5f;
							c = waterHeightRgba( t );
						}
					} else if ( spec.plane == LodtPlane::WaterType ) {
						if ( fl & 1u )
							c = waterTypeRgba( wt == 0xFFFFU, wt < quint16( f.watrCount() )
								? f.watrForm( wt ) : quint32( wt ) );
					} else if ( spec.plane == LodtPlane::CellFlags ) {
						c = cellFlagsRgba( fl );
					} else {
						const float t = ( reliefMax > 0.0f )
							? qBound( 0.0f, ( hi - lo ) / reliefMax, 1.0f ) : 0.0f;
						c = ( fl & 2u ) ? packRgba( t, t * 0.92f, t * 0.80f )
							: packRgba( 0.05f, 0.05f, 0.08f );
					}
					s.rgba[size_t( j ) * gridW + i] = c;
				}
			}
			const qint64 cellsInRegion = qint64( cellsXr ) * cellsYr;
			if ( spec.plane == LodtPlane::WaterHeight )
				note << QString( "water height: %1 of %2 cells have water, plane %3..%4 units" )
					.arg( water ).arg( cellsInRegion )
					.arg( double( wLo ), 0, 'f', 1 ).arg( double( wHi ), 0, 'f', 1 );
			else if ( spec.plane == LodtPlane::WaterType )
				note << QString( "water type: %1 WATR records; %2 of %3 cells have water "
						"(cyan = the worldspace default, 0xFFFF)" )
					.arg( f.watrCount() ).arg( water ).arg( cellsInRegion );
			else if ( spec.plane == LodtPlane::CellFlags )
				note << QString( "cell flags: %1 of %3 cells have land (green), "
						"%2 have water (red); both = yellow" )
					.arg( land ).arg( water ).arg( cellsInRegion );
			else
				note << QString( "cell height range (per-cell min/max height: the culling table, "
						"one value per 4096-unit cell; brightness = max - min): %1 land cells, "
						"deepest relief %2 units" )
					.arg( land ).arg( double( reliefMax ), 0, 'f', 1 );
			break;
		}

		case LodtPlane::WaterBodyId:
		case LodtPlane::WaterFlow:
		case LodtPlane::WaterShore:
		case LodtPlane::WaterDepth: {
			/* The three version-3 water planes (and depth, worked out from the
			 * body plane and this sample's own ground). Each has its OWN sample rate in
			 * the header, which need not be the file's, so the grid position is
			 * mapped into the plane's grid rather than assumed equal to it.
			 *
			 * Body ID is drawn as a categorical hue -- the picture that answers
			 * "or at least an ID for them" on sight -- and NEAREST, never
			 * blended: an id is a name, not a quantity, and an average of two
			 * names is a third body that does not exist. */
			const int rate = qMax( 1, spec.plane == LodtPlane::WaterFlow
				? info.flowSamples
				: ( spec.plane == LodtPlane::WaterShore ? info.shoreSamples : info.bodySamples ) );
			const int idRate = qMax( 1, info.bodySamples );
			qint64 wetSamples = 0, flowing = 0;
			quint16 maxId = 0;
			QSet<quint16> distinct;
			int shoreMin = 255, shoreMax = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const int gx = gxOf( i );
					const int px = int( qint64( gx ) * rate / spc );
					const int py = int( qint64( gy ) * rate / spc );
					const quint16 id = f.bodyIdAt( int( qint64( gx ) * idRate / spc ),
						int( qint64( gy ) * idRate / spc ) );
					quint32 c = packRgba( 0.06f, 0.06f, 0.09f );
					if ( id ) {
						wetSamples++;
						maxId = qMax( maxId, id );
						if ( distinct.size() < 4096 )
							distinct.insert( id );
					}
					if ( spec.plane == LodtPlane::WaterBodyId ) {
						if ( id )
							c = waterBodyRgba( id );
					} else if ( spec.plane == LodtPlane::WaterDepth ) {
						LodtWaterBody B;
						if ( id && f.waterBody( id, B ) )
							c = waterDepthRgba( B.waterHeight
								+ f.surfaceDeltaAt( int( qint64( gx ) * idRate / spc ), int( qint64( gy ) * idRate / spc ) )
								- f.height( gx, gy ) );
					} else if ( spec.plane == LodtPlane::WaterFlow ) {
						/* direction as a hue round the wheel, speed as its
						 * brightness -- so still water inside a body reads
						 * as dark and a fast reach as bright. */
						const quint16 w = f.flowWordAt( px, py );
						if ( w ) {
							flowing++;
							c = waterFlowRgba( w );
						} else if ( id ) {
							c = waterStillRgba();   // in a body, still
						}
					} else {
						const quint8 sv = f.shoreAt( px, py );
						if ( id ) {
							shoreMin = qMin( shoreMin, int( sv ) );
							shoreMax = qMax( shoreMax, int( sv ) );
							c = waterShoreRgba( sv );
						}
					}
					s.rgba[size_t( j ) * gridW + i] = c;
				}
			}
			const qint64 total = qint64( gridW ) * gridH;
			if ( spec.plane == LodtPlane::WaterBodyId )
				note << QString( "water bodies: %1 in the table, %2 of %3 samples name one, "
						"%4 distinct here, highest id %5 (nearest sampling: an id is a name, "
						"never an average)" )
					.arg( info.bodyCount ).arg( wetSamples ).arg( total )
					.arg( distinct.size() ).arg( maxId );
			else if ( spec.plane == LodtPlane::WaterFlow )
				note << QString( "water flow: %1 of %2 wet samples carry a direction "
						"(%3 of the region); the rest are still water, which is the same "
						"word as dry on purpose" )
					.arg( flowing ).arg( wetSamples ).arg( total );
			else if ( spec.plane == LodtPlane::WaterDepth )
				note << QString( "water depth: %1 wet samples, painted on the ground (no water drawn)" )
					.arg( wetSamples );
			else
				note << QString( "shore distance: %1 wet samples, stored steps %2..%3 "
						"(x %4 world units, 255 saturates)" )
					.arg( wetSamples ).arg( wetSamples ? shoreMin : 0 ).arg( shoreMax )
					.arg( double( f.shoreQuantum() ), 0, 'f', 0 );
			break;
		}

		case LodtPlane::CoarseOverview: {
			const int ovS = f.overviewSamples();
			float lo = 3.4e38f, hi = -3.4e38f, maxDelta = 0.0f;
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const float h = f.overviewHeight( gxOf( i ) * ovS / spc, gy * ovS / spc );
					lo = qMin( lo, h );
					hi = qMax( hi, h );
				}
			}
			/* The overview is a SUBSAMPLE of the same terrain, so on the exact
			 * overview lattice it must equal the block height; anything else
			 * means the two sections disagree about the world. */
			for ( int cy = spec.y0; cy <= spec.y1; cy++ ) {
				for ( int cx = spec.x0; cx <= spec.x1; cx++ ) {
					for ( int q = 0; q < ovS; q++ ) {
						const int ox = ( cx - info.cellMinX ) * ovS + q;
						const int oy = ( cy - info.cellMinY ) * ovS + q;
						const float a = f.overviewHeight( ox, oy );
						const float b = f.height( ox * ( spc / ovS ), oy * ( spc / ovS ) );
						maxDelta = qMax( maxDelta, std::fabs( a - b ) );
					}
				}
			}
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				for ( int i = 0; i < gridW; i++ ) {
					const float h = f.overviewHeight( gxOf( i ) * ovS / spc, gy * ovS / spc );
					const float t = ( hi > lo ) ? ( h - lo ) / ( hi - lo ) : 0.5f;
					s.rgba[size_t( j ) * gridW + i] = packRgba( t, t, t * 0.9f + 0.1f );
				}
			}
			note << QString( "coarse overview: %1x%2 at %3 a cell, heights %4..%5; "
					"greatest disagreement with the block pyramid on the overview "
					"lattice %6 units (quantum %7)" )
				.arg( cellsXall * ovS ).arg( f.cellsY() * ovS ).arg( ovS )
				.arg( double( lo ), 0, 'f', 1 ).arg( double( hi ), 0, 'f', 1 )
				.arg( double( maxDelta ), 0, 'f', 3 )
				.arg( double( info.heightQuantum ), 0, 'f', 2 );
			break;
		}

		default:
			break;
		}
	}

	/* WW_LODL_AO=1: the LIT view with the file's AO plane multiplied in as a
	 * per-vertex grey (bungo 2026-09-18, "show me the same area on the map,
	 * with AO overlaid on the terrain and objects / trees"). The lit view has
	 * never shown the plane -- the sheets carry colour and normal, the AO
	 * rides in the mask sheet's B the viewer does not bind -- so a picture
	 * of "the bake" was a picture without its occlusion. The same sampling
	 * as the AmbientOcclusion plane view, into the same vertex colour the
	 * plane views use; the object half does its own in src/lodinative.cpp.
	 * Unset, not a byte of the document changes. */
	/* WW_LODL_CHANNEL widens exactly this block (lane CHANVIEW1): `ao` IS
	 * WW_LODL_AO, `mask-b` is the same texel read under its own name, and
	 * `mask-r` / `mask-g` / `mask-a` are the other three channels of the SAME
	 * sampler -- one decoder, `LodtSheets::sheetChannel`. `ground` draws the
	 * terrain at the ramp's value AT THE SURFACE so the placements' per-placement
	 * blend can be read against the thing they blend into. */
	if ( !sheetChanGiven.isEmpty() && sheetChan == LodlChannel::None )
		note << QString( "WW_LODL_CHANNEL: REFUSED \"%1\" -- no such channel; the terrain is "
				"the default one. Known names: %2" )
			.arg( sheetChanGiven ).arg( lodlChannelNames() );
	/* `normal` and `emissive` are PICTURES OF A SHEET, bound above in place of
	 * the colour sheet. Their note line still has to carry numbers, and they come
	 * out of the SAME sampler the mask channels use -- the same container bytes
	 * the bound DDS was unpacked from, decoded once here for the census. */
	if ( sheetChan == LodlChannel::Normal || sheetChan == LodlChannel::Emissive ) {
		const int role = ( sheetChan == LodlChannel::Normal )
			? LODV_ROLE_MSN : LODV_ROLE_EMISSIVE;
		if ( !sheets.isOpen() ) {
			note << QString( "WW_LODL_CHANNEL=%1: no sheet container is open for this .lodl; "
					"nothing drawn differently" ).arg( lodlChannelName( sheetChan ) );
		} else if ( !sheets.hasRole( role ) ) {
			note << QString( "WW_LODL_CHANNEL=%1: %2 sheet ABSENT -- %3 carries no sheet with "
					"role %4; nothing drawn differently" )
				.arg( lodlChannelName( sheetChan ) )
				.arg( lodlChannelName( sheetChan ) )
				.arg( QFileInfo( sheets.containerPath() ).fileName() ).arg( role );
		} else {
			static const char * const CH = "RGB";
			QStringList per;
			qint64 texels = 0;
			int tiles = 0;
			for ( int ch = 0; ch < 3; ch++ ) {
				int lo = 255, hi = 0;
				double sum = 0.0;
				qint64 n = 0;
				int seen = 0;
				for ( int sty = 0; sty < sheetTilesY; sty++ ) {
					const int cellY = spec.y1 - sty * sheetDim;
					for ( int stx = 0; stx < sheetTilesX; stx++ ) {
						const int cellX = spec.x0 + stx * sheetDim;
						int gx = 0, gy = 0;
						if ( !sheets.tileOfCell( cellX, cellY, &gx, &gy ) )
							continue;
						std::vector<quint8> bytes;
						QString why;
						if ( !sheets.sheetChannel( role, gx, gy, ch, bytes, &why ) )
							continue;
						seen++;
						const int dim = sheets.storedTexels(), b = sheets.borderTexels();
						for ( int y = b; y < dim - b; y++ )
							for ( int x = b; x < dim - b; x++ ) {
								const int v = bytes[size_t( y ) * size_t( dim ) + size_t( x )];
								lo = qMin( lo, v );
								hi = qMax( hi, v );
								sum += v;
								n++;
							}
					}
				}
				tiles = qMax( tiles, seen );
				texels = qMax( texels, n );
				per << ( n == 0 ? QString( "%1 none" ).arg( QChar( QLatin1Char( CH[ch] ) ) )
					: lo == hi ? QString( "%1 constant %2" ).arg( QChar( QLatin1Char( CH[ch] ) ) ).arg( lo )
					: QString( "%1 %2..%3 mean %4" ).arg( QChar( QLatin1Char( CH[ch] ) ) )
						.arg( lo ).arg( hi ).arg( sum / double( n ), 0, 'f', 3 ) );
			}
			note << QString( "WW_LODL_CHANNEL=%1: the role-%2 sheet of %3 bound as the terrain's "
					"base colour, %4 tiles, %L5 content texels a channel; %6" )
				.arg( lodlChannelName( sheetChan ) ).arg( role )
				.arg( QFileInfo( sheets.containerPath() ).fileName() )
				.arg( tiles ).arg( texels ).arg( per.join( QStringLiteral( ", " ) ) );
		}
	}
	// lane FIX1101A lodch: on by default (the row "Far LOD baked AO"); a channel view keeps the rule it had
	const bool wantAoT = ( sheetChan == LodlChannel::None ? lodlAoOn() : wwEnvInt( "WW_LODL_AO" ) != 0 )
		|| sheetChan == LodlChannel::Ao;
	int maskCh = -1;
	switch ( sheetChan ) {
	case LodlChannel::MaskR: maskCh = 0; break;
	case LodlChannel::MaskG: maskCh = 1; break;
	case LodlChannel::MaskB: maskCh = 2; break;
	case LodlChannel::MaskA: maskCh = 3; break;
	default: break;
	}
	const bool maskNamed = maskCh >= 0;
	if ( !maskNamed && wantAoT )
		maskCh = 2;                          // the AO read: the mask sheet's B
	const QString chanLabel = maskNamed
		? QString( "WW_LODL_CHANNEL=%1" ).arg( lodlChannelName( sheetChan ) )
		: QStringLiteral( "WW_LODL_AO" );
	if ( spec.plane == LodtPlane::Height && s.rgba.empty()
		&& sheetChan == LodlChannel::Ground ) {
		/* The ramp is 1 at or below the surface falling to 0 over 256 world units
		 * above it (src/features/far-lod/lodgen.cpp ~4008), so the surface's own value is 255. The
		 * terrain is drawn at that value -- the top of the same grey ramp the
		 * placements are drawn in -- and a placement reads as its distance off
		 * the ground against a white floor. */
		s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
		note << QString( "WW_LODL_CHANNEL=ground: the terrain drawn at the contact ramp's value "
				"AT THE SURFACE (constant 255) in the same grey ramp as the placements, "
				"%L1 vertices; the per-placement bytes are in the objects' note line" )
			.arg( qint64( s.z.size() ) );
	}
	if ( spec.plane == LodtPlane::Height && s.rgba.empty()
		&& ( wantAoT || maskNamed ) ) {
		const int aoS = f.aoSamples();
		/* The TEXTURE is the terrain's AO: the mask sheet's B, per texel, with
		 * the placed objects' occlusion folded in by the bake. The 8-a-cell
		 * .lodl plane below is the coarse ring-0 source and read as vertex
		 * colour it lands as 512-unit squares (bungo 2026-09-18, "why is the
		 * terrain AO so low res? You can see the pixels there"). With sheets
		 * open, every terrain vertex samples the mask B bilinearly instead;
		 * the plane is the fallback when there are no sheets or no mask. */
		bool fromMask = false;
		if ( sheets.isOpen() && sheetDim > 0 ) {
			QHash<int, std::vector<quint8>> maskTiles;
			const int dim = sheets.storedTexels();
			const float bias = sheets.uvBias() * float( dim ), scale = sheets.uvScale() * float( dim );
			int lo = 255, hi = 0, missing = 0;
			QString maskWhy;
			double sum = 0.0;
			std::vector<quint32> rgba( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
			for ( int j = 0; j < gridH; j++ ) {
				const int gy = gyOf( j );
				const int cellY = info.cellMinY + gy / spc;
				const float fy = float( gy % spc ) / float( spc );
				for ( int i = 0; i < gridW; i++ ) {
					const int gx = gxOf( i );
					const int cellX = info.cellMinX + gx / spc;
					const float fx = float( gx % spc ) / float( spc );
					int tx, ty;
					if ( !sheets.tileOfCell( cellX, cellY, &tx, &ty ) ) {
						missing++;
						continue;
					}
					const int key = ty * 65536 + tx;
					auto it = maskTiles.find( key );
					if ( it == maskTiles.end() ) {
						std::vector<quint8> bytes;
						QString why;
						if ( !sheets.sheetChannel( LODV_ROLE_MASK, tx, ty, maskCh, bytes, &why )
							&& maskWhy.isEmpty() )
							maskWhy = why;
						it = maskTiles.insert( key, bytes );
					}
					if ( it.value().empty() ) {
						missing++;
						continue;
					}
					// the same content-square mapping the mesh builder gives the colour sheet
					const int westCell = sheets.west() + tx * sheetDim;
					const int southCell = sheets.north() - ( ty + 1 ) * sheetDim + 1;
					const float u = ( float( cellX - westCell ) + fx ) / float( sheetDim );
					const float v = ( float( sheetDim ) - float( cellY - southCell ) - fy ) / float( sheetDim );
					const float px = bias + u * scale - 0.5f, py = bias + v * scale - 0.5f;
					const int x0 = qBound( 0, int( std::floor( px ) ), dim - 1 ), y0 = qBound( 0, int( std::floor( py ) ), dim - 1 );
					const int x1 = qMin( x0 + 1, dim - 1 ), y1 = qMin( y0 + 1, dim - 1 );
					const float ax = qBound( 0.0f, px - float( x0 ), 1.0f ), ay = qBound( 0.0f, py - float( y0 ), 1.0f );
					const std::vector<quint8> & m = it.value();
					const float top = float( m[size_t( y0 ) * dim + x0] ) * ( 1.0f - ax ) + float( m[size_t( y0 ) * dim + x1] ) * ax;
					const float bot = float( m[size_t( y1 ) * dim + x0] ) * ( 1.0f - ax ) + float( m[size_t( y1 ) * dim + x1] ) * ax;
					const float val = top * ( 1.0f - ay ) + bot * ay;
					const int vi = int( val + 0.5f );
					lo = qMin( lo, vi );
					hi = qMax( hi, vi );
					sum += val;
					const float g = val / 255.0f;
					rgba[size_t( j ) * gridW + i] = packRgba( g, g, g );
				}
			}
			if ( !maskTiles.isEmpty() && missing < int( s.z.size() ) ) {
				s.rgba.swap( rgba );
				fromMask = true;
				static const char * const CH = "RGBA";
				const qint64 got = qint64( s.z.size() ) - missing;
				note << QString( "%1: terrain %2 from the MASK SHEET'S %3 (the texture, %4), %5 texels a cell, "
						"bilinear a vertex; %6 tiles read, %7 vertices without a tile (drawn open); values %8..%9, mean %10" )
					.arg( chanLabel )
					.arg( maskNamed ? lodlChannelName( sheetChan ) : QStringLiteral( "AO" ) )
					.arg( QChar( QLatin1Char( CH[maskCh] ) ) )
					.arg( QFileInfo( sheets.containerPath() ).fileName() )
					.arg( sheets.contentTexels() / qMax( 1, sheetDim ) ).arg( maskTiles.size() ).arg( missing )
					.arg( lo ).arg( hi ).arg( sum / double( qMax( qint64( 1 ), got ) ), 0, 'f', 1 );
				if ( lo == hi )
					note << QString( "%1: constant %2 over this chunk" ).arg( chanLabel ).arg( lo );
				/* The second number: the same decoded tiles censused over their
				 * CONTENT texels (borders out), which is what an independent
				 * reader of the container counts. The line above is the vertex
				 * resample and is deliberately not the same number -- 129x129
				 * grid vertices are not 4,194,304 texels -- and printing both is
				 * what lets the two decoders be compared instead of argued about. */
				const int sdim = sheets.storedTexels(), sb = sheets.borderTexels();
				int tlo = 255, thi = 0;
				double tsum = 0.0;
				qint64 tn = 0;
				for ( auto tit = maskTiles.constBegin(); tit != maskTiles.constEnd(); ++tit ) {
					if ( int( tit.value().size() ) < sdim * sdim )
						continue;
					for ( int y = sb; y < sdim - sb; y++ )
						for ( int x = sb; x < sdim - sb; x++ ) {
							const int v = tit.value()[size_t( y ) * size_t( sdim ) + size_t( x )];
							tlo = qMin( tlo, v );
							thi = qMax( thi, v );
							tsum += v;
							tn++;
						}
				}
				if ( tn )
					note << QString( "%1: over the sheet's own CONTENT texels, %L2 texels of %3 tiles, "
							"values %4..%5, mean %6" )
						.arg( chanLabel ).arg( tn ).arg( maskTiles.size() )
						.arg( tlo ).arg( thi ).arg( tsum / double( tn ), 0, 'f', 3 );
			} else if ( maskNamed ) {
				note << QString( "%1: ABSENT on this bake -- %2; the lit view is unchanged" )
					.arg( chanLabel )
					.arg( maskWhy.isEmpty() ? QStringLiteral( "no tile of this region could be read" )
						: maskWhy );
			}
		}
		if ( fromMask || maskNamed ) {
			/* A NAMED mask channel never falls back to the 8-a-cell `.lodl` AO
			 * plane: that plane is the AO and nothing else, and drawing it under
			 * the name `mask-r` would be a proxy shown as the channel
			 * (root MISTAKES 05:0x). Absent is said in words instead. */
		} else if ( aoS > 0 ) {
			s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
			int lo = 255, hi = 0;
			double sum = 0.0;
			for ( int j = 0; j < gridH; j++ ) {
				const int ay = gyOf( j ) * aoS / spc;
				for ( int i = 0; i < gridW; i++ ) {
					const int v = f.aoSample( gxOf( i ) * aoS / spc, ay );
					lo = qMin( lo, v );
					hi = qMax( hi, v );
					sum += v;
					const float g = float( v ) / 255.0f;
					s.rgba[size_t( j ) * gridW + i] = packRgba( g, g, g );
				}
			}
			note << QString( "WW_LODL_AO: terrain AO plane multiplied into the lit view "
					"as vertex colour, %1 a cell, values %2..%3, mean %4" )
				.arg( aoS ).arg( lo ).arg( hi )
				.arg( sum / double( qint64( gridW ) * gridH ), 0, 'f', 1 );
		} else {
			note << QStringLiteral( "WW_LODL_AO: this file carries no AO plane; lit view unchanged" );
		}
	}

	if ( wwEnvInt( "WW_LODL_FARSHADOW_SWEEP" ) != 0 && gridW >= 4 && gridH >= 4 ) {
		QElapsedTimer swt;
		swt.start();
		double tanE = 0.25;
		if ( wwEnvIsSet( "WW_LODL_FARSHADOW_TAN" ) ) {
			bool ok = false;
			const double v = wwEnvStr( "WW_LODL_FARSHADOW_TAN" ).toDouble( &ok );
			if ( ok && v > 0.0 )
				tanE = v;
		}
		if ( s.rgba.size() != s.z.size() )
			s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
		const size_t gwU = size_t( gridW );
		std::vector<LodFarSweepSample> rowS( gwU );
		std::vector<LodFarSweepQuery> rowQ( gwU );
		qint64 occCount = 0;
		for ( int j = 0; j < gridH; j++ ) {
			const size_t rowOff = size_t( j ) * size_t( gridW );
			for ( int i = 0; i < gridW; i++ ) {
				const double w = double( i ) * double( s.spacing );
				const double z = double( s.z[rowOff + size_t( i )] );
				rowS[size_t( i )] = { w, z, 0.0, 0.0, true, false, false };
				rowQ[size_t( i )] = { i + 1, w, z };
			}
			const auto res = lodFarSweepSolveRow( rowS, rowQ, tanE, true, 8 );
			for ( int i = 0; i < gridW; i++ ) {
				if ( !res[size_t( i )].solidOccluded )
					continue;
				occCount++;
				const quint32 c = s.rgba[rowOff + size_t( i )];
				const float r = float( c & 0xFFu ) / 255.0f * 0.36f;
				const float g = float( ( c >> 8 ) & 0xFFu ) / 255.0f * 0.38f;
				const float b = float( ( c >> 16 ) & 0xFFu ) / 255.0f * 0.44f;
				s.rgba[rowOff + size_t( i )] = packRgba( r, g, b );
			}
		}
		note << QString( "WW_LODL_FARSHADOW_SWEEP: O(N) curved-Earth sweep (tanE=%1) shadowed %2/%3 verts in %4 ms" )
			.arg( tanE, 0, 'f', 3 ).arg( occCount ).arg( qint64( gridW ) * gridH ).arg( swt.elapsed() );
	}

	// Wave 296: Live Vulkan viewport debug overlays for .loderr (adaptive CDLOD heatmap),
	// .lodsdf (3D clipmap SDF soft overhang shadows), and .lodprb (regional colored bounce GI)
	if ( wwEnvInt( "WW_LODL_ERR_HEATMAP" ) != 0 && gridW >= 4 && gridH >= 4 ) {
		QString errPath = wwEnvStr( "WW_LODL_ERR_PATH" );
		if ( errPath.isEmpty() ) {
			const QFileInfo lfi( lodtPath );
			errPath = lfi.absolutePath() + QChar( '/' ) + lfi.completeBaseName() + QStringLiteral( ".loderr" );
		}
		LodTerrainErrorTree errTree; QString e;
		if ( QFileInfo::exists( errPath ) && lodTerrainErrorRead( errPath, errTree, &e ) && errTree.header.gridDim > 0u ) {
			if ( s.rgba.size() != s.z.size() )
				s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
			const quint32 gd = errTree.header.gridDim;
			qint64 flatVerts = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const quint32 py = std::min<quint32>( gd - 1u, quint32( ( quint64( j ) * gd ) / quint64( gridH ) ) );
				for ( int i = 0; i < gridW; i++ ) {
					const quint32 px = std::min<quint32>( gd - 1u, quint32( ( quint64( i ) * gd ) / quint64( gridW ) ) );
					const FsLod::TerrainErrorNode & nd = errTree.nodes[py * gd + px];
					const float t = std::clamp( nd.maxError / 400.0f, 0.0f, 1.0f );
					if ( nd.maxError <= 1.0f ) flatVerts++;
					// Blue (flat/skipped) -> Emerald -> Amber -> Red (steep cliff)
					const float r = std::clamp( t * 1.8f - 0.3f, 0.12f, 1.0f );
					const float g = std::clamp( 1.0f - std::fabs( t - 0.5f ) * 1.8f, 0.22f, 0.92f );
					const float b = std::clamp( 1.0f - t * 1.7f, 0.12f, 0.95f );
					s.rgba[size_t( j ) * size_t( gridW ) + size_t( i )] = packRgba( r, g, b );
				}
			}
			note << QString( "WW_LODL_ERR_HEATMAP: applied %1x%1 .loderr heatmap (%2/%3 flat verts)" )
				.arg( gd ).arg( flatVerts ).arg( qint64( gridW ) * gridH );
		}
	}
	if ( wwEnvInt( "WW_LODL_SDF_SHADOWS" ) != 0 && gridW >= 4 && gridH >= 4 ) {
		QString sdfPath = wwEnvStr( "WW_LODL_SDF_PATH" );
		if ( sdfPath.isEmpty() ) {
			const QFileInfo lfi( lodtPath );
			sdfPath = lfi.absolutePath() + QChar( '/' ) + lfi.completeBaseName() + QStringLiteral( ".lodsdf" );
		}
		LodClipmapSdf sdf; QString e;
		if ( QFileInfo::exists( sdfPath ) && lodSdfRead( sdfPath, sdf, &e ) ) {
			if ( s.rgba.size() != s.z.size() )
				s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
			const float ox = float( s.cellX0 ) * 4096.0f;
			const float oy = float( s.cellY0 ) * 4096.0f;
			qint64 shVerts = 0;
			for ( int j = 0; j < gridH; j++ ) {
				const float wy = oy + float( j ) * s.spacing;
				for ( int i = 0; i < gridW; i++ ) {
					const float wx = ox + float( i ) * s.spacing;
					const size_t idx = size_t( j ) * size_t( gridW ) + size_t( i );
					const float sh = lodSdfTraceSoftShadow( sdf, wx, wy, s.z[idx] + 32.0f, 0.85f, 0.25f, 0.35f, 8192.0f, 8.0f );
					if ( sh < 0.95f ) {
						shVerts++;
						const float m = 0.35f + 0.65f * sh;
						const quint32 c = s.rgba[idx];
						s.rgba[idx] = packRgba( float( c & 0xFFu ) / 255.0f * m,
							float( ( c >> 8 ) & 0xFFu ) / 255.0f * m,
							float( ( c >> 16 ) & 0xFFu ) / 255.0f * m );
					}
				}
			}
			note << QString( "WW_LODL_SDF_SHADOWS: applied 3D clipmap SDF soft overhang shadows (%1/%2 verts shadowed)" )
				.arg( shVerts ).arg( qint64( gridW ) * gridH );
		}
	}
	if ( wwEnvInt( "WW_LODL_PROBE_TINT" ) != 0 && gridW >= 4 && gridH >= 4 ) {
		QString prbPath = wwEnvStr( "WW_LODL_PROBE_PATH" );
		if ( prbPath.isEmpty() ) {
			const QFileInfo lfi( lodtPath );
			prbPath = lfi.absolutePath() + QChar( '/' ) + lfi.completeBaseName() + QStringLiteral( ".lodprb" );
		}
		LodEnvProbeGrid pgrid; QString e;
		if ( QFileInfo::exists( prbPath ) && lodEnvProbeRead( prbPath, pgrid, &e ) ) {
			if ( s.rgba.size() != s.z.size() )
				s.rgba.assign( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
			const float ox = float( s.cellX0 ) * 4096.0f;
			const float oy = float( s.cellY0 ) * 4096.0f;
			for ( int j = 0; j < gridH; j++ ) {
				const float wy = oy + float( j ) * s.spacing;
				for ( int i = 0; i < gridW; i++ ) {
					const float wx = ox + float( i ) * s.spacing;
					float rgba[4];
					lodEnvProbeSample( pgrid, wx, wy, 0.0f, 0.0f, 1.0f, 1.0f, rgba );
					const size_t idx = size_t( j ) * size_t( gridW ) + size_t( i );
					const quint32 c = s.rgba[idx];
					const float r = std::clamp( float( c & 0xFFu ) / 255.0f * ( 0.65f + rgba[0] * 1.4f ), 0.0f, 1.0f );
					const float g = std::clamp( float( ( c >> 8 ) & 0xFFu ) / 255.0f * ( 0.65f + rgba[1] * 1.4f ), 0.0f, 1.0f );
					const float b = std::clamp( float( ( c >> 16 ) & 0xFFu ) / 255.0f * ( 0.65f + rgba[2] * 1.4f ), 0.0f, 1.0f );
					s.rgba[idx] = packRgba( r, g, b );
				}
			}
			note << QString( "WW_LODL_PROBE_TINT: applied %1x%2 .lodprb regional bounce GI tint" )
				.arg( pgrid.header.gridW ).arg( pgrid.header.gridH );
		}
	}

	const qint64 msPlane = timer.elapsed();
	qint64 shapeCount = 0, vertCount = 0;
	/* With sheets the mesh tile shrinks to a divisor of the sheet tile, so the
	 * counts have to be taken at the size the mesher will actually use -- a
	 * reported number that does not match what was built is worse than none. */
	int kBuilt = 0;
	if ( haveSheets ) {
		const int cap = cellsPerTileForRate( n );
		for ( int d = 1; d <= sheetDim; d++ )
			if ( sheetDim % d == 0 && d <= cap )
				kBuilt = d;
	}
	tileCounts( cellsXr, cellsYr, n, shapeCount, vertCount, kBuilt );
	if ( kBuilt > 0 )
		note << QString( "mesh tile forced to %1 cells (the sheet tile is %2, the rate's own "
				"cap is %3)" ).arg( kBuilt ).arg( sheetDim ).arg( cellsPerTileForRate( n ) );
	const qint64 gridBytes = qint64( gridW ) * gridH
		* ( spec.plane == LodtPlane::Height ? 4 : 8 );
	note << QString( "%1 shapes, %L2 vertices; sample grids %L3 bytes; "
			"plane read at %4 ms" )
		.arg( shapeCount ).arg( vertCount ).arg( gridBytes ).arg( msPlane );

	if ( !buildTerrainSurface( nif, s, error ) )
		return false;

	if ( drawWater )
		addLodlWater( nif, f, spec, s, waterPlane, note );

	// §10.1 #8: live outer horizon ring skirt mesh stitched to the .lodl perimeter (WW_LODL_HORIZON_SKIRT=1)
	if ( wwEnvInt( "WW_LODL_HORIZON_SKIRT" ) != 0 && gridW >= 8 && gridH >= 8 ) {
		std::vector<float> hNorthUp( size_t( gridW ) * size_t( gridH ) );
		for ( int j = 0; j < gridH; j++ ) {
			const int ny = gridH - 1 - j;
			std::copy( s.z.begin() + ptrdiff_t( j ) * gridW, s.z.begin() + ptrdiff_t( j + 1 ) * gridW,
				hNorthUp.begin() + ptrdiff_t( ny ) * gridW );
		}
		const float ox = float( s.cellX0 ) * 4096.0f;
		const float oy = float( s.cellY0 ) * 4096.0f;
		const int stride = qMax( 1, gridW / 128 );
		const LodHorizonSkirtMesh sk = lodHorizonBuildSkirt( hNorthUp, gridW, gridH, ox, oy, s.spacing,
			262144.0f, 0.0f, 4, stride );
		if ( sk.vertexCount() > 0 && sk.triangleCount() > 0 && sk.vertexCount() <= 65535 ) {
			QModelIndex iRoot = nif->getBlockIndex( 0 );
			if ( iRoot.isValid() ) {
				BSVertexDesc vd( 0x0041B00000650407ULL );
				vd.SetFlag( VertexFlags::VF_COLORS );
				vd.ResetAttributeOffsets( 130 );
				const quint32 vstride = vd.GetVertexSize();
				QVector<Triangle> tris;
				tris.reserve( sk.triangleCount() );
				for ( int ti = 0; ti < sk.triangleCount(); ti++ )
					tris.append( Triangle( quint16( sk.indices[size_t( ti ) * 3] ),
						quint16( sk.indices[size_t( ti ) * 3 + 1] ),
						quint16( sk.indices[size_t( ti ) * 3 + 2] ) ) );

				nif->holdUpdates( true );
				QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
				nif->set<QString>( iShape, "Name", QStringLiteral( "HorizonRingSkirt" ) );
				nif->set<quint32>( iShape, "Flags", 14 );
				nif->set<float>( iShape, "Scale", 1.0f );
				nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
				nif->set<BSVertexDesc>( iShape, "Vertex Desc", vd );
				nif->set<quint32>( iShape, "Num Vertices", quint32( sk.vertexCount() ) );
				nif->set<quint32>( iShape, "Num Triangles", quint32( tris.size() ) );
				nif->set<quint32>( iShape, "Data Size", quint32( sk.vertexCount() * int( vstride ) + tris.size() * 6 ) );
				nif->setState( BaseModel::Processing );
				QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
				nif->updateArraySize( iVertexData );
				const Vector3 nrm( 0.0f, 0.0f, 1.0f ), tan( 1.0f, 0.0f, 0.0f ), bit( 0.0f, 1.0f, 0.0f );
				Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f ), hi( -3.4e38f, -3.4e38f, -3.4e38f );
				for ( int vi = 0; vi < sk.vertexCount(); vi++ ) {
					const Vector3 p( sk.vertices[size_t( vi ) * 3], sk.vertices[size_t( vi ) * 3 + 1], sk.vertices[size_t( vi ) * 3 + 2] );
					lo = Vector3( qMin( lo[0], p[0] ), qMin( lo[1], p[1] ), qMin( lo[2], p[2] ) );
					hi = Vector3( qMax( hi[0], p[0] ), qMax( hi[1], p[1] ), qMax( hi[2], p[2] ) );
					QModelIndex row = nif->index( vi, 0, iVertexData );
					nif->set<Vector3>( row, "Vertex", p );
					nif->set<HalfVector2>( row, "UV", HalfVector2( Vector2( 0.5f, 0.5f ) ) );
					nif->set<ByteVector3>( row, "Normal", ByteVector3( nrm ) );
					nif->set<ByteVector3>( row, "Tangent", tan );
					nif->set<float>( row, "Bitangent X", bit[0] );
					nif->set<float>( row, "Bitangent Y", bit[1] );
					nif->set<float>( row, "Bitangent Z", bit[2] );
					nif->set<ByteColor4>( row, "Vertex Colors", ByteColor4( FloatVector4( 0.42f, 0.46f, 0.43f, 1.0f ) ) );
				}
				QModelIndex iTriangles = nif->getIndex( iShape, "Triangles" );
				nif->updateArraySize( iTriangles );
				nif->setArray<Triangle>( iTriangles, tris );
				QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
				if ( iBound.isValid() ) {
					nif->set<Vector3>( iBound, "Center", ( lo + hi ) / 2.0f );
					nif->set<float>( iBound, "Radius", ( ( hi - lo ) / 2.0f ).length() );
				}
				nif->restoreState();
				QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
				QModelIndex iTextures = nif->insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
				nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTextures ) );
				nif->set<uint>( iTextures, "Num Textures", 10 );
				nif->updateArraySize( iTextures, "Textures" );
				QModelIndex iTexArray = nif->getIndex( iTextures, "Textures" );
				nif->set<QString>( nif->getIndex( iTexArray, 0 ), QStringLiteral( "#FFFFFFFF" ) );
				nif->set<QString>( nif->getIndex( iTexArray, 1 ), QStringLiteral( "#FFFF8080" ) );
				const quint32 sf2 = nif->get<quint32>( iShader, "Shader Flags 2" );
				nif->set<quint32>( iShader, "Shader Flags 2", sf2 | 0x20u );
				nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
				addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
				nif->holdUpdates( false );
				nif->updateModel();
				note << QString( "WW_LODL_HORIZON_SKIRT: stitched %1 verts, %2 tris (+262,144 u outer ring)" )
					.arg( sk.vertexCount() ).arg( tris.size() );
			}
		}
	}

	// Combined Worldspace QA Preview: optional `.lodocc` exterior occluder overlay on live `.lodl` scene
	if ( wwEnvInt( "WW_LODL_OCCLUDER_OVERLAY" ) != 0 ) {
		QString occPath = wwEnvStr( "WW_LODL_OCCLUDER_PATH" );
		if ( occPath.isEmpty() ) {
			const QFileInfo lfi( lodtPath );
			occPath = lfi.absolutePath() + QChar( '/' ) + lfi.completeBaseName() + QStringLiteral( ".lodocc" );
		}
		std::vector<LodOccluderCellEntry> occCells;
		QString occErr;
		if ( QFileInfo::exists( occPath ) && lodOccluderRead( occPath, occCells, &occErr ) && !occCells.empty() ) {
			QModelIndex iRoot = nif->getBlockIndex( 0 );
			if ( iRoot.isValid() ) {
				// Batch up to 60,000 verts into one amber-tinted overlay BSTriShape for instant visual QA
				std::vector<Vector3> verts;
				QVector<Triangle> tris;
				for ( const LodOccluderCellEntry & ce : occCells ) {
					const int nv = ce.mesh.vertexCount();
					const int nt = ce.mesh.triangleCount();
					if ( nv <= 0 || nt <= 0 ) continue;
					if ( int( verts.size() ) + nv > 60000 ) break;
					const quint16 vbase = quint16( verts.size() );
					for ( int vi = 0; vi < nv; vi++ )
						verts.emplace_back( ce.mesh.vertices[size_t( vi ) * 3],
							ce.mesh.vertices[size_t( vi ) * 3 + 1],
							ce.mesh.vertices[size_t( vi ) * 3 + 2] + 32.0f );
					for ( int ti = 0; ti < nt; ti++ )
						tris.append( Triangle(
							quint16( vbase + ce.mesh.indices[size_t( ti ) * 3] ),
							quint16( vbase + ce.mesh.indices[size_t( ti ) * 3 + 1] ),
							quint16( vbase + ce.mesh.indices[size_t( ti ) * 3 + 2] ) ) );
				}
				if ( !verts.empty() && !tris.isEmpty() ) {
					BSVertexDesc vd( 0x0041B00000650407ULL );
					vd.SetFlag( VertexFlags::VF_COLORS );
					vd.ResetAttributeOffsets( 130 );
					const quint32 vstride = vd.GetVertexSize();
					nif->holdUpdates( true );
					QModelIndex iShape = nif->insertNiBlock( QStringLiteral( "BSTriShape" ) );
					nif->set<QString>( iShape, "Name", QStringLiteral( "ExteriorOccludersOverlay" ) );
					nif->set<quint32>( iShape, "Flags", 14 );
					nif->set<float>( iShape, "Scale", 1.0f );
					nif->set<Vector3>( iShape, "Translation", Vector3( 0.0f, 0.0f, 0.0f ) );
					nif->set<BSVertexDesc>( iShape, "Vertex Desc", vd );
					nif->set<quint32>( iShape, "Num Vertices", quint32( verts.size() ) );
					nif->set<quint32>( iShape, "Num Triangles", quint32( tris.size() ) );
					nif->set<quint32>( iShape, "Data Size", quint32( verts.size() * vstride + size_t( tris.size() ) * 6u ) );
					nif->setState( BaseModel::Processing );
					QModelIndex iVertexData = nif->getIndex( iShape, "Vertex Data" );
					nif->updateArraySize( iVertexData );
					const Vector3 nrm( 0.0f, 0.0f, 1.0f ), tan( 1.0f, 0.0f, 0.0f ), bit( 0.0f, 1.0f, 0.0f );
					Vector3 lo( 3.4e38f, 3.4e38f, 3.4e38f ), hi( -3.4e38f, -3.4e38f, -3.4e38f );
					for ( size_t vi = 0; vi < verts.size(); vi++ ) {
						const Vector3 & p = verts[vi];
						lo = Vector3( qMin( lo[0], p[0] ), qMin( lo[1], p[1] ), qMin( lo[2], p[2] ) );
						hi = Vector3( qMax( hi[0], p[0] ), qMax( hi[1], p[1] ), qMax( hi[2], p[2] ) );
						QModelIndex row = nif->index( int( vi ), 0, iVertexData );
						nif->set<Vector3>( row, "Vertex", p );
						nif->set<HalfVector2>( row, "UV", HalfVector2( Vector2( 0.5f, 0.5f ) ) );
						nif->set<ByteVector3>( row, "Normal", ByteVector3( nrm ) );
						nif->set<ByteVector3>( row, "Tangent", tan );
						nif->set<float>( row, "Bitangent X", bit[0] );
						nif->set<float>( row, "Bitangent Y", bit[1] );
						nif->set<float>( row, "Bitangent Z", bit[2] );
						nif->set<ByteColor4>( row, "Vertex Colors", ByteColor4( FloatVector4( 0.96f, 0.62f, 0.14f, 1.0f ) ) );
					}
					QModelIndex iTriangles = nif->getIndex( iShape, "Triangles" );
					nif->updateArraySize( iTriangles );
					nif->setArray<Triangle>( iTriangles, tris );
					QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
					if ( iBound.isValid() ) {
						nif->set<Vector3>( iBound, "Center", ( lo + hi ) / 2.0f );
						nif->set<float>( iBound, "Radius", ( ( hi - lo ) / 2.0f ).length() );
					}
					nif->restoreState();
					QModelIndex iShader = nif->insertNiBlock( QStringLiteral( "BSLightingShaderProperty" ) );
					QModelIndex iTextures = nif->insertNiBlock( QStringLiteral( "BSShaderTextureSet" ) );
					nif->setLink( iShader, "Texture Set", nif->getBlockNumber( iTextures ) );
					nif->set<uint>( iTextures, "Num Textures", 10 );
					nif->updateArraySize( iTextures, "Textures" );
					QModelIndex iTexArray = nif->getIndex( iTextures, "Textures" );
					nif->set<QString>( nif->getIndex( iTexArray, 0 ), QStringLiteral( "#FFFFFFFF" ) );
					nif->set<QString>( nif->getIndex( iTexArray, 1 ), QStringLiteral( "#FFFF8080" ) );
					const quint32 sf2 = nif->get<quint32>( iShader, "Shader Flags 2" );
					nif->set<quint32>( iShader, "Shader Flags 2", sf2 | 0x20u );
					nif->setLink( iShape, "Shader Property", nif->getBlockNumber( iShader ) );
					addLink( nif, iRoot, QStringLiteral( "Children" ), nif->getBlockNumber( iShape ) );
					nif->holdUpdates( false );
					nif->updateModel();
					note << QString( "WW_LODL_OCCLUDER_OVERLAY: loaded %1 verts, %2 tris from %3 (%4 cells)" )
						.arg( verts.size() ).arg( tris.size() ).arg( QFileInfo( occPath ).fileName() ).arg( occCells.size() );
				}
			}
		}
	}

	note << QString( "meshed and built at %1 ms" ).arg( timer.elapsed() );
	if ( notes )
		*notes = note.join( QStringLiteral( "\n" ) );
	if ( error )
		error->clear();
	return true;
}

bool lodtQueryRegion( QWidget * parent, const QString & path,
	const LodtWorldInfo & info, LodtRegionSpec & spec )
{
	// the harness route: no dialog, the view comes from the environment
	if ( lodtRegionFromEnv( spec ) )
		return true;

	const LodtRegionSpec fallback = lodtDefaultRegion( info );
	const QList<LodtPlane> planes = lodtAvailablePlanes( info );

	QDialog dlg( parent );
	dlg.setWindowTitle( QCoreApplication::translate( "btdterrain", "Open Terrain — %1" )
		.arg( QFileInfo( path ).fileName() ) );

	auto layout = new QVBoxLayout( &dlg );
	auto infoLabel = new QLabel(
		QCoreApplication::translate( "btdterrain",
			"Worldspace cells [%1,%2]..[%3,%4], heights %5 to %6 at a quantum of %7.\n"
			"%8 samples a cell, %9 LOD levels, %10 land textures, %11 water types.\n"
			"This file stores planes, not meshes; choose how much to build and which "
			"plane to see." )
			.arg( info.cellMinX ).arg( info.cellMinY )
			.arg( info.cellMaxX ).arg( info.cellMaxY )
			.arg( double( info.heightMin ), 0, 'f', 0 )
			.arg( double( info.heightMax ), 0, 'f', 0 )
			.arg( double( info.heightQuantum ), 0, 'f', 2 )
			.arg( info.samplesPerCell ).arg( info.levelCount )
			.arg( info.ltexCount ).arg( info.watrCount ), &dlg );
	layout->addWidget( infoLabel );

	auto grid = new QGridLayout();
	layout->addLayout( grid );
	auto makeSpin = [&]( int row, int col, const QString & label, int value ) {
		grid->addWidget( new QLabel( label, &dlg ), row, col );
		auto spin = new QSpinBox( &dlg );
		spin->setRange( qMin( info.cellMinX, info.cellMinY ), qMax( info.cellMaxX, info.cellMaxY ) );
		spin->setValue( value );
		// Wave 179: the house scrub field (gutters need 64 px), not native arrows
		spin->setMinimumWidth( 80 );
		spin->resize( 80, spin->height() );
		wwMakeScrubField( spin );
		grid->addWidget( spin, row, col + 1 );
		return spin;
	};
	auto spinX0 = makeSpin( 0, 0, QStringLiteral( "West cell X" ), fallback.x0 );
	auto spinX1 = makeSpin( 0, 2, QStringLiteral( "East cell X" ), fallback.x1 );
	auto spinY0 = makeSpin( 1, 0, QStringLiteral( "South cell Y" ), fallback.y0 );
	auto spinY1 = makeSpin( 1, 2, QStringLiteral( "North cell Y" ), fallback.y1 );

	grid->addWidget( new QLabel( QStringLiteral( "Detail" ), &dlg ), 2, 0 );
	auto lodBox = new QComboBox( &dlg );
	const int maxLod = lodtMaxLod( info );
	for ( int l = 0; l <= maxLod; l++ )
		lodBox->addItem( QCoreApplication::translate( "btdterrain",
			"LOD %1 — %2 samples a cell, one every %3 units" )
			.arg( l ).arg( lodtRate( info, l ) )
			.arg( 4096 / lodtRate( info, l ) ) );
	lodBox->setCurrentIndex( qBound( 0, fallback.lod, maxLod ) );
	grid->addWidget( lodBox, 2, 1, 1, 3 );

	grid->addWidget( new QLabel( QStringLiteral( "Plane" ), &dlg ), 3, 0 );
	auto planeBox = new QComboBox( &dlg );
	for ( LodtPlane p : planes )
		planeBox->addItem( lodtPlaneLabel( p ), int( p ) );
	planeBox->setCurrentIndex( qMax( 0, int( planes.indexOf( spec.plane ) ) ) );
	grid->addWidget( planeBox, 3, 1, 1, 3 );

	auto estimate = new QLabel( &dlg );
	layout->addWidget( estimate );

	auto buttons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg );
	layout->addWidget( buttons );
	QObject::connect( buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept );
	QObject::connect( buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject );

	auto currentSpec = [&]() {
		LodtRegionSpec s;
		s.x0 = spinX0->value();
		s.x1 = spinX1->value();
		s.y0 = spinY0->value();
		s.y1 = spinY1->value();
		s.lod = lodBox->currentIndex();
		s.plane = LodtPlane( planeBox->currentData().toInt() );
		return s;
	};
	auto refresh = [&]() {
		qint64 shapes = 0, vertCount = 0;
		QString why;
		const bool ok = lodtEstimateRegion( info, currentSpec(), &shapes, &vertCount, &why );
		estimate->setText( ok
			? QCoreApplication::translate( "btdterrain", "%L1 terrain shapes, %L2 vertices." )
				.arg( shapes ).arg( vertCount )
			: why );
		buttons->button( QDialogButtonBox::Ok )->setEnabled( ok );
	};
	for ( auto spin : { spinX0, spinX1, spinY0, spinY1 } )
		QObject::connect( spin, qOverload<int>( &QSpinBox::valueChanged ), &dlg, refresh );
	QObject::connect( lodBox, qOverload<int>( &QComboBox::currentIndexChanged ), &dlg, refresh );
	QObject::connect( planeBox, qOverload<int>( &QComboBox::currentIndexChanged ), &dlg, refresh );
	refresh();

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	spec = currentSpec();
	spec.valid = true;
	return true;
}


/* ---- lane FARLOD1: the cell view's far terrain rings (see btdterrain.h) ---- */
bool nifAppendLodlFarRings( NifModel * nif, const QModelIndex & parent, const QString & lodlPath,
	const float shift[3], std::vector<LodlFarRing> & rings, qint64 maxVerts, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( !nif || !parent.isValid() )
		return fail( QStringLiteral( "no document to append the far rings to" ) );

	LodtFile f;
	if ( !f.open( lodlPath, error ) )
		return false;
	LodtWorldInfo info;
	lodtInfoFrom( f, info );
	// the same progressive-walk cache the .lodl view takes (nifCreateLodtTerrainScene)
	f.setBlockCacheSize( 256 );

	const int spc = info.samplesPerCell;
	auto floorDiv = []( int a, int b ) {
		return ( a >= 0 ) ? a / b : -( ( -a + b - 1 ) / b );
	};
	const Vector3 shiftV( shift[0], shift[1], shift[2] );

	qint64 runningVerts = 0;
	bool havePrev = false;
	int px0 = 0, py0 = 0, px1 = -1, py1 = -1;
	const bool aoT = lodlAoOn();	// lane FIX1101A lodch: the mask sheet's B (terrain + object AO, sky AO) into the lit ground
	/* lane FIX1101A lodch (LATE ITEM 22 (4)): the WW_LODL_CHANNEL mask views reach the far ground too (debug parity with
	 * the .lodl view): mask-r / -g / -b / -a draw that channel of the same sheet, `ao` the B; any other channel name
	 * (an object view) leaves the ground lit without the AO, as that view draws the objects alone */
	const LodlChannel ringChan = lodlChannelFromEnv();
	const int ringMaskCh = ringChan == LodlChannel::MaskR ? 0 : ringChan == LodlChannel::MaskG ? 1
		: ringChan == LodlChannel::MaskA ? 3 : ( ringChan == LodlChannel::MaskB || ringChan == LodlChannel::Ao ) ? 2
		: ( ringChan == LodlChannel::None && aoT ) ? 2 : -1;
	for ( size_t ri = 0; ri < rings.size(); ri++ ) {
		LodlFarRing & r = rings[ri];
		r.built = false;
		// the cut: the loaded block for ring 0, the ring inside it as BUILT for every other
		const bool chain = havePrev && !r.cutGiven;
		const int cx0 = chain ? px0 : r.cx0;
		const int cy0 = chain ? py0 : r.cy0;
		const int cx1 = chain ? px1 : r.cx1;
		const int cy1 = chain ? py1 : r.cy1;
		// the outer rectangle never ends inside the cut
		int x0 = qMin( r.x0, cx0 ), y0 = qMin( r.y0, cy0 );
		int x1 = qMax( r.x1, cx1 ), y1 = qMax( r.y1, cy1 );

		/* The ring's own sheet level (coarser farther out), the finest on disk
		 * when that level is not there; a fresh reader for the fallback so a
		 * failed open leaves nothing half-read behind. */
		std::unique_ptr<LodtSheets> sheets( new LodtSheets );
		QString why;
		bool haveSheets = r.sheetDim > 0 && sheets->openDim( lodlPath, r.sheetDim, &why );
		if ( !haveSheets ) {
			if ( r.sheetDim > 0 )
				r.notes << QString( "sheet level %1 refused (%2); the finest level instead" )
					.arg( r.sheetDim ).arg( why );
			sheets.reset( new LodtSheets );
			haveSheets = sheets->open( lodlPath, &why );
			if ( !haveSheets )
				r.notes << QString( "no sheets (%1): grey ground" ).arg( why );
		}
		int dim = 0;
		if ( haveSheets ) {
			dim = qMax( 1, sheets->levelDim() );
			const int w = sheets->west(), sth = sheets->south();
			int sx0 = w + floorDiv( x0 - w, dim ) * dim;
			int sx1 = w + ( floorDiv( x1 - w, dim ) + 1 ) * dim - 1;
			int sy0 = sth + floorDiv( y0 - sth, dim ) * dim;
			int sy1 = sth + ( floorDiv( y1 - sth, dim ) + 1 ) * dim - 1;
			// clipped to the sheets and to the file, staying on whole tiles
			sx0 = qMax( sx0, w );
			sy0 = qMax( sy0, sth );
			sx1 = qMin( sx1, sheets->east() );
			sy1 = qMin( sy1, sheets->north() );
			if ( sx0 < info.cellMinX )
				sx0 = w + ( ( info.cellMinX - w + dim - 1 ) / dim ) * dim;
			if ( sy0 < info.cellMinY )
				sy0 = sth + ( ( info.cellMinY - sth + dim - 1 ) / dim ) * dim;
			if ( sx1 > info.cellMaxX )
				sx1 = w + floorDiv( info.cellMaxX - w + 1, dim ) * dim - 1;
			if ( sy1 > info.cellMaxY )
				sy1 = sth + floorDiv( info.cellMaxY - sth + 1, dim ) * dim - 1;
			if ( sx1 < sx0 || sy1 < sy0 ) {
				r.notes << QStringLiteral( "the sheets do not reach this ring: grey ground" );
				haveSheets = false;
			} else {
				x0 = sx0;
				y0 = sy0;
				x1 = sx1;
				y1 = sy1;
			}
		}
		if ( !haveSheets ) {
			x0 = qMax( x0, info.cellMinX );
			y0 = qMax( y0, info.cellMinY );
			x1 = qMin( x1, info.cellMaxX );
			y1 = qMin( y1, info.cellMaxY );
		}
		// lane FARLOD1: our coverage limit (a mixed run), on whole sheet tiles
		if ( r.lx1 >= r.lx0 && r.ly1 >= r.ly0 ) {
			if ( haveSheets ) {
				const int w = sheets->west(), sth = sheets->south();
				x0 = qMax( x0, w - floorDiv( w - r.lx0, dim ) * dim );
				y0 = qMax( y0, sth - floorDiv( sth - r.ly0, dim ) * dim );
				x1 = qMin( x1, w + floorDiv( r.lx1 - w + 1, dim ) * dim - 1 );
				y1 = qMin( y1, sth + floorDiv( r.ly1 - sth + 1, dim ) * dim - 1 );
			} else {
				x0 = qMax( x0, r.lx0 );
				y0 = qMax( y0, r.ly0 );
				x1 = qMin( x1, r.lx1 );
				y1 = qMin( y1, r.ly1 );
			}
		}
		if ( x1 < x0 || y1 < y0 ) {
			r.notes << QStringLiteral( "empty after clipping to the file" );
			continue;
		}
		/* FINALFIX: an exact ring writes only what it was asked (the cut and its reach), not the whole sheet
		 * tiles around it -- ring 0 at the LAND's rate on whole 8-cell tiles was 16x16 cells, 266k vertices,
		 * and left the objects no budget. The grid and the sheets stay on whole tiles; the mesh is clipped. */
		int kx0 = x0, ky0 = y0, kx1 = x1, ky1 = y1;
		if ( r.exact ) {
			kx0 = qMax( x0, qMin( r.x0, cx0 ) );
			ky0 = qMax( y0, qMin( r.y0, cy0 ) );
			kx1 = qMin( x1, qMax( r.x1, cx1 ) );
			ky1 = qMin( y1, qMax( r.y1, cy1 ) );
			if ( kx1 < kx0 || ky1 < ky0 ) {
				r.notes << QStringLiteral( "empty after clipping to the asked rectangle" );
				continue;
			}
		}

		const int n = lodtRate( info, r.lod );
		const int step = qMax( 1, spc / n );
		const int cellsXr = x1 - x0 + 1;
		const int cellsYr = y1 - y0 + 1;
		const int gridW = cellsXr * n + 1;
		const int gridH = cellsYr * n + 1;
		const int ovW = qMax( 0, qMin( kx1, cx1 ) - qMax( kx0, cx0 ) + 1 );
		const int ovH = qMax( 0, qMin( ky1, cy1 ) - qMax( ky0, cy0 ) + 1 );
		r.n = n;
		r.ox0 = kx0;
		r.oy0 = ky0;
		r.ox1 = kx1;
		r.oy1 = ky1;
		r.estVerts = qint64( ( kx1 - kx0 + 1 ) * n + 1 ) * ( ( ky1 - ky0 + 1 ) * n + 1 )
			- ( r.noCut ? 0 : qint64( ovW ) * ovH * n * n );
		if ( maxVerts > 0 && runningVerts + r.estVerts > maxVerts ) {
			r.notes << QString( "NOT BUILT: %L1 vertices would take the far field past its budget "
					"of %L2" ).arg( r.estVerts ).arg( maxVerts );
			continue;
		}

		const int lastX = ( ( f.cellsX() * spc - 1 ) / step ) * step;
		const int lastY = ( ( f.cellsY() * spc - 1 ) / step ) * step;
		const int baseX = ( x0 - info.cellMinX ) * spc;
		const int baseY = ( y0 - info.cellMinY ) * spc;
		std::vector<float> z( size_t( gridW ) * size_t( gridH ), 0.0f );
		for ( int j = 0; j < gridH; j++ ) {
			const int gy = qMin( baseY + j * step, lastY );
			for ( int i = 0; i < gridW; i++ )
				z[size_t( j ) * gridW + i] = f.height( qMin( baseX + i * step, lastX ), gy );
		}
		auto zAt = [&z, gridW]( int i, int j ) -> float & {
			return z[size_t( j ) * size_t( gridW ) + size_t( i )];
		};
		const float sp = 4096.0f / float( n );

		/* THE RING SEAM: this ring's outer edge meets the next ring's inner edge,
		 * whose vertices sit on a coarser lattice. Every off-lattice height on the
		 * edge is the lerp of its two lattice neighbours, so the two edges are the
		 * same line and no crack opens between rings. */
		const int nextLod = ri + 1 < rings.size() ? rings[ri + 1].lod : r.nextLod;
		if ( nextLod > 0 ) {
			const int nNext = lodtRate( info, nextLod );
			if ( nNext > 0 && n != nNext && ( n < nNext || n % nNext != 0 ) )	// lane PERFLOAD1 P9: only the skirt closes it
				r.notes << QStringLiteral( "ring seam not lerped (%1 a cell against the next ring's %2)" ).arg( n ).arg( nNext );
			if ( nNext > 0 && n > nNext && n % nNext == 0 ) {
				const int rr = n / nNext;
				// the WRITTEN rectangle's edges (the keep rectangle of an exact ring), whole cells from x0, y0
				const int ei0 = ( kx0 - x0 ) * n, ei1 = ( kx1 + 1 - x0 ) * n;
				const int ej0 = ( ky0 - y0 ) * n, ej1 = ( ky1 + 1 - y0 ) * n;
				for ( int e = 0; e < 2; e++ ) {
					const int i = e ? ei1 : ei0;
					for ( int j = ej0; j <= ej1; j++ ) {
						if ( j % rr == 0 )
							continue;
						const int j0 = j - j % rr, j1 = qMin( j0 + rr, gridH - 1 );
						const float t = float( j - j0 ) / float( rr );
						zAt( i, j ) = zAt( i, j0 ) * ( 1.0f - t ) + zAt( i, j1 ) * t;
					}
					const int jj = e ? ej1 : ej0;
					for ( int i2 = ei0; i2 <= ei1; i2++ ) {
						if ( i2 % rr == 0 )
							continue;
						const int i0 = i2 - i2 % rr, i1 = qMin( i0 + rr, gridW - 1 );
						const float t = float( i2 - i0 ) / float( rr );
						zAt( i2, jj ) = zAt( i0, jj ) * ( 1.0f - t ) + zAt( i1, jj ) * t;
					}
				}
			}
		}

		/* THE BLOCK SEAM (ring 0): the four edges of the loaded block, walked at the
		 * LAND's own 128-unit spacing. Measured on the raw heights, then the edge
		 * vertices take the LAND's height where they stand, then measured again --
		 * between two edge vertices the LAND has vertices of its own the ring does not,
		 * so "after" is honest and not zero by construction. */
		if ( !havePrev && r.innerZ && !r.noCut ) {
			const int ix0 = ( cx0 - x0 ) * n, ix1 = ( cx1 + 1 - x0 ) * n;
			const int iy0 = ( cy0 - y0 ) * n, iy1 = ( cy1 + 1 - y0 ) * n;
			if ( ix0 >= 0 && iy0 >= 0 && ix1 < gridW && iy1 < gridH ) {
				struct Edge { int i, j, di, dj, len; };
				const Edge edges[4] = {
					{ ix0, iy0, 0, 1, iy1 - iy0 }, { ix1, iy0, 0, 1, iy1 - iy0 },
					{ ix0, iy0, 1, 0, ix1 - ix0 }, { ix0, iy1, 1, 0, ix1 - ix0 } };
				const int q = qMax( 1, 32 / n );
				auto measure = [&]( double & mx, double & mean, qint64 & cnt ) {
					mx = 0.0;
					double sum = 0.0;
					cnt = 0;
					for ( const Edge & e : edges ) {
						for ( int v = 0; v < e.len; v++ ) {
							const int ia = e.i + e.di * v, ja = e.j + e.dj * v;
							for ( int s = 0; s < q; s++ ) {
								const float t = float( s ) / float( q );
								const float zb = zAt( ia, ja ) * ( 1.0f - t ) + zAt( ia + e.di, ja + e.dj ) * t;
								const float wx = float( x0 ) * 4096.0f + ( float( ia ) + float( e.di ) * t ) * sp;
								const float wy = float( y0 ) * 4096.0f + ( float( ja ) + float( e.dj ) * t ) * sp;
								float zl = 0.0f;
								if ( !r.innerZ( wx, wy, &zl ) )
									continue;
								const double d = std::fabs( double( zb ) - double( zl ) );
								mx = qMax( mx, d );
								sum += d;
								cnt++;
							}
						}
					}
					mean = cnt ? sum / double( cnt ) : 0.0;
				};
				measure( r.seamBeforeMax, r.seamBeforeMean, r.seamSamples );
				if ( r.snapInner ) {
					for ( const Edge & e : edges ) {
						for ( int v = 0; v <= e.len; v++ ) {
							const int ia = e.i + e.di * v, ja = e.j + e.dj * v;
							float zl = 0.0f;
							if ( r.innerZ( float( x0 ) * 4096.0f + float( ia ) * sp,
									float( y0 ) * 4096.0f + float( ja ) * sp, &zl ) )
								zAt( ia, ja ) = zl;
						}
					}
				}
				qint64 after = 0;
				measure( r.seamAfterMax, r.seamAfterMean, after );
			}
		}

		/* lane CELLSTREAM1: a streaming open's ring 0 stands on the LAND's own heights at every vertex inside its
		 * written rectangle (the same 128-unit lattice), so a far cell meets a loaded cell edge for edge; the
		 * outer edge keeps the next ring's seam. */
		if ( !havePrev && r.innerZ && r.snapAll ) {
			const int ei0 = ( kx0 - x0 ) * n, ei1 = ( kx1 + 1 - x0 ) * n;
			const int ej0 = ( ky0 - y0 ) * n, ej1 = ( ky1 + 1 - y0 ) * n;
			for ( int j = ej0 + 1; j < ej1 && j < gridH; j++ )
				for ( int i = ei0 + 1; i < ei1 && i < gridW; i++ ) {
					float zl = 0.0f;
					if ( r.innerZ( float( x0 ) * 4096.0f + float( i ) * sp, float( y0 ) * 4096.0f + float( j ) * sp, &zl ) ) {
						zAt( i, j ) = zl;
						r.snappedAll++;
					}
				}
		}

		/* lane SEAMCLOUD1: the cell-line walls. A streamed cell loaded over this ring meets its edge on a cell line;
		 * between two ring vertices that edge is straight while the LAND bends every 128 units, so where it stands
		 * above the LAND a slit opens onto the far water and sky. Every segment gets a wall to kSeamFoot (1 m) under
		 * its lowest fine sample: the lerp equals the fine height at both ends, so a "stands above" test passes every
		 * segment anyway (seam_twin.py). A ring on the fine lattice (step 1) needs none. Red WW_CELL_FARLOD_RED=noseam. */
		std::vector<float> seamV, seamH;
		if ( r.seamSkirt && step > 1 ) {
			constexpr float kSeamFoot = 70.0f, none = 3.4e38f;
			seamV.assign( size_t( gridW ) * size_t( gridH ), none );
			seamH.assign( size_t( gridW ) * size_t( gridH ), none );
			const int lastFX = f.cellsX() * spc - 1, lastFY = f.cellsY() * spc - 1;
			auto footOf = [&]( int i, int j, int di, int dj ) -> float {
				float lo = qMin( zAt( i, j ), zAt( i + di, j + dj ) );
				for ( int q = 0; q <= step; q++ )
					lo = qMin( lo, f.height( qMin( baseX + i * step + di * q, lastFX ), qMin( baseY + j * step + dj * q, lastFY ) ) );
				return lo - kSeamFoot;
			};
			for ( int j = 0; j < gridH; j++ )
				for ( int i = 0; i < gridW; i++ ) {
					if ( i % n == 0 && j + 1 < gridH )
						seamV[size_t( j ) * size_t( gridW ) + size_t( i )] = footOf( i, j, 0, 1 );
					if ( j % n == 0 && i + 1 < gridW )
						seamH[size_t( j ) * size_t( gridW ) + size_t( i )] = footOf( i, j, 1, 0 );
				}
		}

		TerrainSurface s;
		s.seamFootV.swap( seamV );
		s.seamFootH.swap( seamH );
		s.rootName = r.prefix;
		s.shapePrefix = r.prefix;
		s.maxK = r.perCell ? 1 : 0;
		s.cellX0 = x0;
		s.cellY0 = y0;
		s.cellsX = cellsXr;
		s.cellsY = cellsYr;
		s.n = n;
		s.spacing = sp;
		s.z.swap( z );
		s.appendRoot = parent;
		s.shift = shiftV;
		s.haveCut = !r.noCut;
		// lane PERFLOAD1 P9: the ring's skirt, as deep as the game rings' (512 + 128 a level); red: none, the old rule
		s.skirtDepth = wwEnvInt( "WW_CELL_FARLOD_SKIRT_RED" ) == 1 ? 0.0f : 512.0f + 128.0f * float( qMax( 1, r.lod ) );
		s.cutX0 = cx0;
		s.cutY0 = cy0;
		s.cutX1 = cx1;
		s.cutY1 = cy1;
		if ( r.exact ) {
			s.keepX0 = kx0;
			s.keepY0 = ky0;
			s.keepX1 = kx1;
			s.keepY1 = ky1;
		}
		if ( haveSheets ) {
			const int tilesX = cellsXr / dim, tilesY = cellsYr / dim;
			s.sheetDim = dim;
			s.sheetTilesX = tilesX;
			s.sheetTilesY = tilesY;
			s.uvBias = sheets->uvBias();
			s.uvScale = sheets->uvScale();
			s.tileDiffuse.assign( size_t( tilesX ) * size_t( tilesY ), QString() );
			s.tileNormal.assign( s.tileDiffuse.size(), QString() );
			for ( int sty = 0; sty < tilesY; sty++ ) {
				const int cellY = y1 - sty * dim;   // sty 0 = the NORTH row, the sheets' order
				for ( int stx = 0; stx < tilesX; stx++ ) {
					const int cellX = x0 + stx * dim;
					// a tile wholly inside the cut is never drawn: do not unpack it
					if ( !r.noCut && cellX >= cx0 && cellX + dim - 1 <= cx1
						&& cellY - dim + 1 >= cy0 && cellY <= cy1 )
						continue;
					// nor one wholly outside the written rectangle
					if ( cellX > kx1 || cellX + dim - 1 < kx0 || cellY < ky0 || cellY - dim + 1 > ky1 )
						continue;
					int gx = 0, gy = 0;
					if ( !sheets->tileOfCell( cellX, cellY, &gx, &gy ) )
						continue;
					LodtSheetTile t;
					QString tw;
					if ( !sheets->tile( gx, gy, t, &tw ) )
						continue;
					const size_t at = size_t( sty ) * size_t( tilesX ) + size_t( stx );
					s.tileDiffuse[at] = t.colour;
					s.tileNormal[at] = t.msn;
					r.sheetTiles++;
					if ( !t.colour.isEmpty() && !r.sheetNames.contains( t.colour ) )
						r.sheetNames << t.colour;
				}
			}
			r.sheetFile = QFileInfo( sheets->containerPath() ).fileName();
			/* lane FIX1101A lodch (LATE ITEM 20 (2)): the VT mask sheet's B -- the bake's terrain + placed-object AO and
			 * sky AO -- into the far ground's lit view as a per-vertex grey, sampled bilinearly as the .lodl view's
			 * WW_LODL_AO does (nifCreateLodtTerrainScene). Before, the far rings never bound it. Red WW_LODL_AO_RED=off */
			if ( ringMaskCh >= 0 && s.rgba.empty() ) {
				QHash<int, std::vector<quint8>> maskTiles;
				const int tdim = sheets->storedTexels();
				const float bias = sheets->uvBias() * float( tdim ), scale = sheets->uvScale() * float( tdim );
				std::vector<quint32> rgba( s.z.size(), packRgba( 1.0f, 1.0f, 1.0f ) );
				qint64 got = 0, missing = 0;
				double sum = 0.0;
				for ( int j = 0; j < gridH; j++ ) {
					const int cellY = qMin( y0 + j / n, y1 );
					const float fy = ( y0 + j / n > y1 ) ? 1.0f : float( j % n ) / float( n );
					for ( int i = 0; i < gridW; i++ ) {
						const int cellX = qMin( x0 + i / n, x1 );
						const float fx = ( x0 + i / n > x1 ) ? 1.0f : float( i % n ) / float( n );
						int tx = 0, ty = 0;
						if ( !sheets->tileOfCell( cellX, cellY, &tx, &ty ) ) {
							missing++;
							continue;
						}
						const int key = ty * 65536 + tx;
						auto it = maskTiles.find( key );
						if ( it == maskTiles.end() ) {
							std::vector<quint8> bytes;
							QString mwhy;
							sheets->sheetChannel( LODV_ROLE_MASK, tx, ty, ringMaskCh, bytes, &mwhy );
							it = maskTiles.insert( key, bytes );
						}
						const std::vector<quint8> & m = it.value();
						if ( m.size() < size_t( tdim ) * size_t( tdim ) ) {
							missing++;
							continue;
						}
						// the same content-square mapping the mesh builder gives the colour sheet
						const int westCell = sheets->west() + tx * dim;
						const int southCell = sheets->north() - ( ty + 1 ) * dim + 1;
						const float u = ( float( cellX - westCell ) + fx ) / float( dim );
						const float v = ( float( dim ) - float( cellY - southCell ) - fy ) / float( dim );
						const float px = bias + u * scale - 0.5f, py = bias + v * scale - 0.5f;
						const int ix0 = qBound( 0, int( std::floor( px ) ), tdim - 1 ), iy0 = qBound( 0, int( std::floor( py ) ), tdim - 1 );
						const int ix1 = qMin( ix0 + 1, tdim - 1 ), iy1 = qMin( iy0 + 1, tdim - 1 );
						const float ax = qBound( 0.0f, px - float( ix0 ), 1.0f ), ay = qBound( 0.0f, py - float( iy0 ), 1.0f );
						const float top = float( m[size_t( iy0 ) * tdim + ix0] ) * ( 1.0f - ax ) + float( m[size_t( iy0 ) * tdim + ix1] ) * ax;
						const float bot = float( m[size_t( iy1 ) * tdim + ix0] ) * ( 1.0f - ax ) + float( m[size_t( iy1 ) * tdim + ix1] ) * ax;
						const float val = top * ( 1.0f - ay ) + bot * ay;
						const float g = val / 255.0f;
						rgba[size_t( j ) * gridW + i] = packRgba( g, g, g );
						sum += val;
						got++;
					}
				}
				if ( got > 0 ) {
					s.rgba.swap( rgba );
					r.aoVerts = got;
					r.aoMean = sum / double( got );
				}
				r.notes << QString( "terrain %1 (the mask sheet's %2) on %L3 vertices, mean %4, %L5 without a tile (drawn open)" )
					.arg( ringChan == LodlChannel::None ? QStringLiteral( "AO" )
						: QStringLiteral( "WW_LODL_CHANNEL=%1" ).arg( lodlChannelName( ringChan ) ) )
					.arg( QChar( QLatin1Char( "RGBA"[ringMaskCh] ) ) )
					.arg( got ).arg( got ? sum / double( got ) : 255.0, 0, 'f', 1 ).arg( missing );
			}
		}
		QString berr;
		if ( !buildTerrainSurface( nif, s, &berr ) )
			return fail( QString( "far ring %1: %2" ).arg( int( ri ) ).arg( berr ) );
		r.built = true;
		r.shapes = s.shapesOut;
		r.verts = s.vertsOut;
		r.tris = s.trisOut;
		r.cutTris = s.cutTris;
		r.skirtTris = s.skirtTris;
		r.skirtCapped = s.skirtCapped;
		r.seamSegs = s.seamSegs;
		r.seamTris = s.seamTris;
		r.seamCapped = s.seamCapped;
		if ( r.seamSkirt )	// lane SEAMCLOUD1
			r.notes << ( step > 1
				? QStringLiteral( "far seam: %L1 cell-line segments walled, %L2 tris, foot 70 units (1 m) under the lowest fine sample, "
					"%3 over the 16-bit cap, mask by attach state, morph none (CDLOD not built) [WW_CELL_FARLOD_RED=noseam]" )
					.arg( s.seamSegs ).arg( s.seamTris ).arg( s.seamCapped )
				: QStringLiteral( "far seam: none needed (on the fine lattice)" ) );
		r.cellBlocks = std::move( s.tileBlocks );
		runningVerts += s.vertsOut;
		havePrev = true;
		px0 = kx0;
		py0 = ky0;
		px1 = kx1;
		py1 = ky1;
	}
	if ( error )
		error->clear();
	return true;
}

namespace {
//! Lane SHORE1: a coast texel written per body sample (row-major stepT x stepT; id 0 = dry)
struct FarShoreSplit
{
	int u = 0, v = 0;
	std::vector<quint16> id;
	std::vector<float> z;
};

/* Lane SHORE1: the far water as the sheet the terrain cuts. A texel's owner is its dominant body (most samples,
 * the lower id on a tie) at that body's highest surface; a texel with no wet sample takes the highest owned
 * 8-neighbour. A wet sample keeps its own body; a dry one is covered by the owner only where its ground stands at
 * or above the surface (the terrain hides it and draws the shore; a valley below a dam stays dry). Texels whose
 * samples all agree stay one entry of ids/surf; the rest go to `splits`. */
template<class BodyOf>
void farShoreLaw( const LodtFile & f, LodlFarWater & r, int W, int H, int stepT, int bx0, int by0,
	const std::vector<quint8> & cut, std::vector<quint16> & ids, std::vector<float> & surf,
	std::vector<FarShoreSplit> & splits, BodyOf bodyOf )
{
	struct Count { quint16 id; int n; float z; };
	const int fullStep = std::max( 1, f.samplesPerCell() / std::max( 1, f.bodyIdSamples() ) );
	const size_t nT = ids.size(), nS = size_t( stepT ) * size_t( stepT );
	std::vector<quint16> ownId( nT, 0 );
	std::vector<float> ownZ( nT, 0.0f );
	std::vector<quint8> coast( nT, 0 );   // 1 = mixed, 2 = grown: resolved per sample
	std::vector<std::vector<Count>> bodiesAt( nT );
	r.wetTexels = r.grownTexels = r.splitTexels = 0;
	r.bodies.clear();
	std::vector<quint16> idB( nS );
	std::vector<float> dB( nS );
	// a cell's ground all above (1) or all below (-1) a surface, 0 = read the samples
	auto groundSide = [&f]( int sx, int sy, float z ) {
		float lo = 0, hi = 0, wh = 0;
		quint16 wt = 0, fl = 0;
		const int cx = f.cellMinX() + sx / std::max( 1, f.bodyIdSamples() ), cy = f.cellMinY() + sy / std::max( 1, f.bodyIdSamples() );
		if ( !f.cell( cx, cy, lo, hi, wh, wt, fl ) )
			return 0;
		const float q = 2.0f * f.heightQuantum();
		return lo - q >= z ? 1 : hi + q < z ? -1 : 0;
	};
	for ( int v = 0; v < H; v++ )
		for ( int u = 0; u < W; u++ ) {
			const size_t i = size_t( v ) * size_t( W ) + size_t( u );
			if ( cut[i] )
				continue;
			const int sx = bx0 + u * stepT, sy = by0 + v * stepT;
			quint16 tid = 0;
			LodtWaterBody B;
			if ( f.bodyTileUniform( sx, sy, tid ) ) {
				if ( !tid || !bodyOf( tid, B ) )
					continue;
				float d = 0.0f;
				float z = B.waterHeight;
				if ( f.surfaceTileUniform( sx, sy, d ) ) {
					z += d;
				} else {
					f.surfaceDeltaBlock( sx, sy, stepT, dB.data() );
					z = B.waterHeight + dB[0];
					for ( float e : dB )
						z = std::max( z, B.waterHeight + e );
				}
				ownId[i] = tid;
				ownZ[i] = z;
				continue;
			}
			std::vector<Count> & c = bodiesAt[i];
			f.bodyIdBlock( sx, sy, stepT, idB.data() );
			f.surfaceDeltaBlock( sx, sy, stepT, dB.data() );
			for ( size_t k = 0; k < nS; k++ ) {
				const quint16 id = idB[k];
				if ( !id || !bodyOf( id, B ) )
					continue;
				const float z = B.waterHeight + dB[k];
				auto it = std::find_if( c.begin(), c.end(), [id]( const Count & e ) { return e.id == id; } );
				if ( it == c.end() )
					c.push_back( { id, 1, z } );
				else {
					it->n++;
					it->z = std::max( it->z, z );
				}
			}
			if ( c.empty() )
				continue;
			const Count * best = &c[0];
			for ( const Count & k : c )
				if ( k.n > best->n || ( k.n == best->n && k.id < best->id ) )
					best = &k;
			ownId[i] = best->id;
			ownZ[i] = best->z;
			coast[i] = size_t( best->n ) == nS ? 0 : 1;
		}
	// growth: a texel with no wet sample next to an owned one takes the highest owner round it
	std::vector<quint16> gId( ownId );
	std::vector<float> gZ( ownZ );
	for ( int v = 0; v < H; v++ )
		for ( int u = 0; u < W; u++ ) {
			const size_t i = size_t( v ) * size_t( W ) + size_t( u );
			if ( ownId[i] || cut[i] )
				continue;
			int bestJ = -1;
			for ( int du = -1; du <= 1; du++ )
				for ( int dv = -1; dv <= 1; dv++ ) {
					const int uu = u + du, vv = v + dv;
					if ( ( !du && !dv ) || uu < 0 || vv < 0 || uu >= W || vv >= H )
						continue;
					const int j = vv * W + uu;
					if ( ownId[j] && ( bestJ < 0 || ownZ[j] > ownZ[bestJ] ) )
						bestJ = j;
				}
			if ( bestJ >= 0 ) {
				gId[i] = ownId[bestJ];
				gZ[i] = ownZ[bestJ];
				coast[i] = 2;
				r.grownTexels++;
			}
		}
	std::fill( ids.begin(), ids.end(), quint16( 0 ) );
	std::fill( surf.begin(), surf.end(), 0.0f );
	for ( int v = 0; v < H; v++ )
		for ( int u = 0; u < W; u++ ) {
			const size_t i = size_t( v ) * size_t( W ) + size_t( u );
			if ( !gId[i] )
				continue;
			if ( coast[i] != 2 )
				r.wetTexels++;
			if ( !coast[i] ) {
				ids[i] = gId[i];
				surf[i] = gZ[i];
				r.bodies.insert( gId[i] );
				continue;
			}
			const int sx = bx0 + u * stepT, sy = by0 + v * stepT;
			FarShoreSplit s;
			s.u = u;
			s.v = v;
			s.id.assign( nS, 0 );
			s.z.assign( nS, 0.0f );
			bool uniform = true;
			if ( coast[i] == 1 )
				f.bodyIdBlock( sx, sy, stepT, idB.data() );
			const int side = groundSide( sx, sy, gZ[i] );
			for ( int b = 0; b < stepT; b++ )
				for ( int a = 0; a < stepT; a++ ) {
					const size_t k = size_t( b ) * size_t( stepT ) + size_t( a );
					const quint16 id = coast[i] == 1 ? idB[k] : quint16( 0 );
					auto it = std::find_if( bodiesAt[i].begin(), bodiesAt[i].end(), [id]( const Count & c ) { return c.id == id; } );
					if ( id && it != bodiesAt[i].end() ) {
						s.id[k] = id;
						s.z[k] = it->z;
					} else if ( side > 0 || ( side == 0 && f.height( ( sx + a ) * fullStep, ( sy + b ) * fullStep ) >= gZ[i] ) ) {
						s.id[k] = gId[i];
						s.z[k] = gZ[i];
					}
					if ( s.id[k] != gId[i] || s.z[k] != gZ[i] )
						uniform = false;
				}
			if ( uniform ) {
				ids[i] = gId[i];
				surf[i] = gZ[i];
				r.bodies.insert( gId[i] );
				continue;
			}
			for ( quint16 id : s.id )
				if ( id )
					r.bodies.insert( id );
			r.splitTexels++;
			splits.push_back( std::move( s ) );
		}
}
}

bool lodlFarWaterGridEnv()
{
	return wwEnv( "WW_CELL_FARLOD_RED" ) == "watergrid"
		|| ( wwEnvIsSet( "WW_CELL_FARLOD_SHORE" ) && wwEnvInt( "WW_CELL_FARLOD_SHORE" ) == 0 );
}

int farWaterCensusCli( const QStringList & args, QTextStream & out )
{
	QString lodl, outPath;
	int g[5] = { 0, 0, -1, -1, 8 };
	int c[4] = { 0, 0, -1, -1 };
	bool grid = lodlFarWaterGridEnv(), perCell = false, cut = false;	// lane SHORE2: the cell view's env reds too
	for ( int i = 0; i < args.size(); i++ ) {
		if ( args[i] == QLatin1String( "--grid" ) ) {
			grid = true;
		} else if ( args[i] == QLatin1String( "--cut" ) && i + 1 < args.size() ) {
			const QStringList p = args[++i].split( QLatin1Char( ',' ) );
			if ( p.size() != 4 ) {
				out << "farwatercensus: --cut wants cx0,cy0,cx1,cy1\n";
				return 2;
			}
			for ( int k = 0; k < 4; k++ )
				c[k] = p[k].toInt();
			cut = true;
		} else if ( args[i] == QLatin1String( "--percell" ) ) {
			perCell = true;
		} else if ( args[i] == QLatin1String( "--out" ) && i + 1 < args.size() ) {
			outPath = args[++i];
		} else if ( args[i] == QLatin1String( "--ring" ) && i + 1 < args.size() ) {
			const QStringList p = args[++i].split( QLatin1Char( ',' ) );
			if ( p.size() != 5 ) {
				out << "farwatercensus: --ring wants x0,y0,x1,y1,texels\n";
				return 2;
			}
			for ( int k = 0; k < 5; k++ )
				g[k] = p[k].toInt();
		} else if ( lodl.isEmpty() ) {
			lodl = args[i];
		}
	}
	if ( lodl.isEmpty() || outPath.isEmpty() || g[2] < g[0] ) {
		out << "usage: farwatercensus <ws.lodl> --ring x0,y0,x1,y1,texels [--cut cx0,cy0,cx1,cy1] [--grid] [--percell] --out <quads.txt>\n";
		return 2;
	}
	NifModel nif;
	if ( !nif.createNew( 0x14020007, 12, 130 ) ) {
		out << "farwatercensus: could not create a Fallout 4 document\n";
		return 1;
	}
	nif.holdUpdates( true );
	const QModelIndex iRoot = nif.insertNiBlock( QStringLiteral( "NiNode" ) );
	std::vector<std::array<float, 6>> quads;
	std::vector<LodlFarWater> rings( 1 );
	LodlFarWater & w = rings[0];
	w.x0 = g[0];
	w.y0 = g[1];
	w.x1 = g[2];
	w.y1 = g[3];
	w.texels = g[4];
	w.noCut = !cut;
	if ( cut ) {
		w.cx0 = c[0];
		w.cy0 = c[1];
		w.cx1 = c[2];
		w.cy1 = c[3];
	}
	w.perCell = perCell;
	w.gridLaw = grid;
	w.dump = &quads;
	const float shift[3] = { 0.0f, 0.0f, 0.0f };
	QString e;
	QElapsedTimer t;
	t.start();
	if ( !nifAppendLodlFarWater( &nif, iRoot, lodl, shift, rings, &e ) ) {
		out << "farwatercensus: " << e << "\n";
		return 1;
	}
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text ) ) {
		out << "farwatercensus: cannot write " << outPath << "\n";
		return 1;
	}
	QTextStream s( &f );
	for ( const auto & q : quads )
		s << q[0] << ' ' << q[1] << ' ' << q[2] << ' ' << q[3] << ' ' << q[4] << ' ' << int( q[5] ) << '\n';
	out << QStringLiteral( "farwatercensus cells %1,%2..%3,%4 at %5 a cell (%6): %7 quads, %8 shapes, %9" )
		.arg( g[0] ).arg( g[1] ).arg( g[2] ).arg( g[3] ).arg( w.rate ).arg( grid ? "texel grid" : "shore law" )
		.arg( w.quads ).arg( w.shapes )
		.arg( QStringLiteral( "%1 wet texels, %2 grown, %3 per sample, %4 ms" ).arg( w.wetTexels ).arg( w.grownTexels )
			.arg( w.splitTexels ).arg( t.elapsed() ) )
		<< ( cut ? QStringLiteral( ", %1 bodies, cut %2,%3..%4,%5" ).arg( w.bodies.size() )
			.arg( w.cx0 ).arg( w.cy0 ).arg( w.cx1 ).arg( w.cy1 ) : QString() ) << "\n";
	return 0;
}

/* Lane FARLOD1: the far field's water (btdterrain.h, LodlFarWater). One texel grid a ring over the ring's
 * rectangle at its rate; a texel is wet where the body plane names a body (sampled at the texel's first body
 * sample), dry inside the cut; then one growth step onto dry ground below a wet neighbour's surface; then each
 * texel row's runs of one body at one surface become one quad. */
bool nifAppendLodlFarWater( NifModel * nif, const QModelIndex & parent, const QString & lodlPath,
	const float shift[3], std::vector<LodlFarWater> & rings, QString * error )
{
	auto fail = [error]( const QString & message ) {
		if ( error )
			*error = message;
		return false;
	};
	if ( !nif || !parent.isValid() )
		return fail( QStringLiteral( "no document to append the far water to" ) );
	LodtFile f;
	if ( !f.open( lodlPath, error ) )
		return false;
	if ( f.bodyCount() <= 0 || f.bodyIdSamples() <= 0 )
		return fail( QStringLiteral( "the .lodl has no water bodies (no body plane): no far water" ) );
	f.setBlockCacheSize( 256 );

	const int bodyS = f.bodyIdSamples();
	const int spc = f.samplesPerCell();
	const int minX = f.cellMinX(), minY = f.cellMinY(), maxX = f.cellMaxX(), maxY = f.cellMaxY();
	QHash<quint16, LodtWaterBody> table;
	auto bodyOf = [&]( quint16 id, LodtWaterBody & B ) -> bool {
		auto it = table.constFind( id );
		if ( it != table.constEnd() ) {
			B = *it;
			return true;
		}
		if ( !f.waterBody( id, B ) )
			return false;
		table.insert( id, B );
		return true;
	};

	for ( size_t ri = 0; ri < rings.size(); ri++ ) {
		LodlFarWater & r = rings[ri];
		r.quads = r.wetTexels = r.grownTexels = 0;
		r.shapes = 0;
		r.bodies.clear();
		r.blocks.clear();
		// the rate: a power-of-two divisor of the file's, at most the wanted
		int rate = bodyS;
		while ( rate > 1 && rate > r.texels )
			rate /= 2;
		r.rate = rate;
		const int stepT = std::max( 1, bodyS / rate );
		const int x0 = std::max( r.x0, minX ), y0 = std::max( r.y0, minY );
		const int x1 = std::min( r.x1, maxX ), y1 = std::min( r.y1, maxY );
		if ( x1 < x0 || y1 < y0 )
			continue;
		const int W = ( x1 - x0 + 1 ) * rate, H = ( y1 - y0 + 1 ) * rate;
		std::vector<quint16> ids( size_t( W ) * size_t( H ), 0 );
		std::vector<float> surf( ids.size(), 0.0f );
		std::vector<quint8> cut( ids.size(), 0 );
		auto texelBody = [&]( int u, int v, int & bx, int & by ) {
			bx = ( x0 - minX ) * bodyS + u * stepT;
			by = ( y0 - minY ) * bodyS + v * stepT;
		};
		for ( int v = 0; v < H; v++ ) {
			const int cy = y0 + v / rate;
			for ( int u = 0; u < W; u++ ) {
				const int cx = x0 + u / rate;
				const size_t i = size_t( v ) * size_t( W ) + size_t( u );
				if ( !r.noCut && r.cx1 >= r.cx0 && cx >= r.cx0 && cx <= r.cx1 && cy >= r.cy0 && cy <= r.cy1 ) {
					cut[i] = 1;
					continue;
				}
				int bx = 0, by = 0;
				texelBody( u, v, bx, by );
				const quint16 id = f.bodyIdAt( bx, by );
				LodtWaterBody B;
				if ( !id || !bodyOf( id, B ) )
					continue;
				ids[i] = id;
				surf[i] = B.waterHeight + f.surfaceDeltaAt( bx, by );
				r.wetTexels++;
				r.bodies.insert( id );
			}
		}
		std::vector<FarShoreSplit> splits;
		if ( !r.gridLaw )
			farShoreLaw( f, r, W, H, stepT, ( x0 - minX ) * bodyS, ( y0 - minY ) * bodyS, cut, ids, surf, splits, bodyOf );
		// one growth step onto dry ground below a wet neighbour's surface (the shore the depth test draws)
		if ( r.gridLaw ) {
			std::vector<quint16> gid( ids );
			std::vector<float> gs( surf );
			static const int N4[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
			const int fullStep = std::max( 1, spc / bodyS );
			for ( int v = 0; v < H; v++ )
				for ( int u = 0; u < W; u++ ) {
					const size_t i = size_t( v ) * size_t( W ) + size_t( u );
					if ( ids[i] || cut[i] )
						continue;
					int bx = 0, by = 0;
					texelBody( u, v, bx, by );
					const float ground = f.height( bx * fullStep, by * fullStep );
					for ( const auto & d : N4 ) {
						const int uu = u + d[0], vv = v + d[1];
						if ( uu < 0 || vv < 0 || uu >= W || vv >= H )
							continue;
						const size_t j = size_t( vv ) * size_t( W ) + size_t( uu );
						if ( ids[j] && ground < surf[j] ) {
							gid[i] = ids[j];
							gs[i] = surf[j];
							r.grownTexels++;
							break;
						}
					}
				}
			ids.swap( gid );
			surf.swap( gs );
		}
		// the quads, by WATR form: each row's runs of one body at one surface
		const float texel = 4096.0f / float( rate );
		std::map<quint32, std::vector<WaterQuad>> byForm;
		std::map<std::array<qint64, 3>, std::vector<WaterQuad>> byCell;	// lane CELLSTREAM1 (perCell): form, cell x, y
		for ( int v = 0; v < H; v++ ) {
			int u = 0;
			while ( u < W ) {
				const size_t i = size_t( v ) * size_t( W ) + size_t( u );
				const quint16 id = ids[i];
				if ( !id ) {
					u++;
					continue;
				}
				int e = u + 1;
				while ( e < W && ids[size_t( v ) * size_t( W ) + size_t( e )] == id
					&& surf[size_t( v ) * size_t( W ) + size_t( e )] == surf[i] && !( r.perCell && e % rate == 0 ) )
					e++;
				WaterQuad q;
				q.x0 = float( x0 ) * 4096.0f + float( u ) * texel - shift[0];
				q.x1 = float( x0 ) * 4096.0f + float( e ) * texel - shift[0];
				q.y0 = float( y0 ) * 4096.0f + float( v ) * texel - shift[1];
				q.y1 = q.y0 + texel;
				q.z = surf[i] - shift[2];
				q.rgba = 0xFF6B522Eu;   // the cell view's water colour (0.18, 0.32, 0.42), opaque
				q.body = id;
				LodtWaterBody B;
				bodyOf( id, B );
				if ( r.perCell )
					byCell[{ qint64( B.watrForm ), qint64( x0 + u / rate ), qint64( y0 + v / rate ) }].push_back( q );
				else
					byForm[B.watrForm].push_back( q );
				r.quads++;
				u = e;
			}
		}
		// lane SHORE1: the coast texels' per-sample runs, never crossing their texel
		const float sample = texel / float( stepT );
		for ( const FarShoreSplit & s : splits ) {
			for ( int b = 0; b < stepT; b++ ) {
				int a = 0;
				while ( a < stepT ) {
					const size_t k = size_t( b ) * size_t( stepT ) + size_t( a );
					const quint16 id = s.id[k];
					if ( !id ) {
						a++;
						continue;
					}
					int e = a + 1;
					while ( e < stepT && s.id[k + size_t( e - a )] == id && s.z[k + size_t( e - a )] == s.z[k] )
						e++;
					WaterQuad q;
					q.x0 = float( x0 ) * 4096.0f + float( s.u ) * texel + float( a ) * sample - shift[0];
					q.x1 = float( x0 ) * 4096.0f + float( s.u ) * texel + float( e ) * sample - shift[0];
					q.y0 = float( y0 ) * 4096.0f + float( s.v ) * texel + float( b ) * sample - shift[1];
					q.y1 = q.y0 + sample;
					q.z = s.z[k] - shift[2];
					q.rgba = 0xFF6B522Eu;
					q.body = id;
					LodtWaterBody B;
					bodyOf( id, B );
					if ( r.perCell )
						byCell[{ qint64( B.watrForm ), qint64( x0 + s.u / rate ), qint64( y0 + s.v / rate ) }].push_back( q );
					else
						byForm[B.watrForm].push_back( q );
					r.quads++;
					a = e;
				}
			}
		}
		if ( r.dump ) {
			for ( const auto & [form, quads] : byForm )
				for ( const WaterQuad & q : quads )
					r.dump->push_back( { q.x0, q.y0, q.x1, q.y1, q.z, float( q.body ) } );
			for ( const auto & [key, quads] : byCell )
				for ( const WaterQuad & q : quads )
					r.dump->push_back( { q.x0, q.y0, q.x1, q.y1, q.z, float( q.body ) } );
		}
		for ( const auto & [form, quads] : byForm ) {
			std::vector<float> readZ;
			std::vector<int> blocks;
			const QString name = QStringLiteral( "%1 r%2 %3" ).arg( r.prefix ).arg( int( ri ) )
				.arg( QString::number( form, 16 ).toUpper().rightJustified( 8, QLatin1Char( '0' ) ) );
			r.shapes += addWaterShapes( nif, quads, false, readZ, &parent, name, &blocks );
			for ( int b : blocks )
				r.blocks.emplace_back( b, form );
		}
		for ( const auto & [key, quads] : byCell ) {
			std::vector<float> readZ;
			std::vector<int> blocks;
			const quint32 form = quint32( key[0] );
			const QString name = QStringLiteral( "%1 r%2 %3 %4,%5" ).arg( r.prefix ).arg( int( ri ) )
				.arg( QString::number( form, 16 ).toUpper().rightJustified( 8, QLatin1Char( '0' ) ) ).arg( key[1] ).arg( key[2] );
			r.shapes += addWaterShapes( nif, quads, false, readZ, &parent, name, &blocks );
			for ( int b : blocks ) {
				r.blocks.emplace_back( b, form );
				r.cellBlocks.push_back( { b, int( key[1] ), int( key[2] ) } );
			}
		}
	}
	if ( error )
		error->clear();
	return true;
}
