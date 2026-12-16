#ifndef CELLMESH_H
#define CELLMESH_H

/* The cell view's welded geometry, kept beside the document: a welded shape's vertex and triangle rows stay
 * unwritten (writing them costs ~1.7 kB a vertex) and BSShape takes these arrays directly. The rows are written
 * when something asks for the document itself (cellMeshMaterialize, cellMeshRowsAsked). WW_CELL_SPEED_RED=slow: write all rows at once. */

#include "data/niftypes.h"

#include <QModelIndex>
#include <QSharedPointer>
#include <QVector>

#include <atomic>

class NifItem;
class NifModel;

/* lane FARDRAW1: an instanced far ring shape (gl/cellfarinst.h). Each base mesh is held ONCE in mesh-local space and
 * every placement is a 64-byte row, so memory grows with the unique meshes, not with the placements. */
struct CellMeshInst
{
	struct Cmd { quint32 count = 0, instanceCount = 0, firstIndex = 0; qint32 baseVertex = 0; quint32 baseInstance = 0; };
	struct Tile { Vector3 centre; float radius = 0.0f; int firstCmd = 0, cmdCount = 0; };
	QByteArray vbo;          //!< 36 B a vertex: pos 3f, colour RGBA8, normal/tangent/bitangent 2_10_10_10, uv 2f
	QVector<quint16> ebo;    //!< mesh-local indices; each sub-mesh adds its base vertex in its command
	QVector<float> inst;     //!< 16 floats a placement: rows 0-2 of (scale*R | t), then (uMid, r, g, b + 2 if mirrored)
	/*! lane FIX1101A lodch: the placements' per-vertex bake channels, one RG8 texel a (placement, vertex): R the AO, G
	 *  the ambient's sky factor. Empty = none; else every row's (uMid, r, g, b) is (uMid, int bits of its first texel
	 *  minus its sub's base vertex, 1, 1 + 2 if mirrored) and fo4_default.vert reads farStream at that + gl_VertexID */
	QByteArray vstream;
	QVector<Cmd> cmds;       //!< by tile, then sub-mesh; baseInstance points into `inst`
	QVector<Tile> tiles;     //!< N x N-cell groups (gl/fartile.h, default 2), culled as a whole
	quint64 id = 0;          //!< the GPU copy's key (unique per build)
	qint64 instances = 0, uniqueVerts = 0, uniqueTris = 0, drawnTris = 0;
	bool alphaTested = false;
	// lane FARHOLE2 (cellfarhide.h): per row, the cell it stands in and its REFR (0 = none), so a streamed near cell
	// can leave its own objects out; the document that holds the bucket; the rows drawn now, cached per change
	QVector<qint64> rowCell;
	QVector<quint32> rowRef;
	//! lane PERFLOAD1 P7 round 2: per row its tree-ladder steps (bit 1 + MNAM slot; 0x80 = the ring's own row, the one
	//! drawn before the ladder runs); empty = no ladder row in this bucket
	QVector<quint8> rowStep;
	//! lane PERFLOAD1 P8: per row the LOD level its mesh is (TreeLadder step + 1: rep0 = 2 .. rep3 = 5), for the preview's tint
	QVector<quint8> rowLevel;
	const void * doc = nullptr;
	mutable quint64 visFor = ~quint64( 0 ), visKey = 0;
	mutable qint64 visHidden = 0;
	mutable QVector<Cmd> visCmds;
	mutable QVector<Tile> visTiles;
	// the shadow casters' rows (the ladder's target step: CellFarHide::view( d, true ))
	mutable quint64 castFor = ~quint64( 0 ), castKey = 0;
	mutable qint64 castHidden = 0;
	mutable QVector<Cmd> castCmds;
	mutable QVector<Tile> castTiles;
};

struct CellMesh
{
	QVector<Vector3> verts, norms, tangents, bitangents;
	QVector<Color4> colors;        //!< always one per vertex; (0,0,0,1) when the shape has no color stream
	QVector<Vector2> coords;
	QVector<Triangle> triangles;
	//! Native 32-bit index buffer (used by .lodh chunks > 65535 verts so 1 BSTriShape = 1 logical group)
	QVector<quint32> indices32;
	//! the far objects' UV 2 (0, layer); empty = the shape has no UV 2 stream
	QVector<float> uv2y;
	bool withColour = false;       //!< the shape's vertex format carries the color stream
	QSharedPointer<CellMeshInst> inst;   //!< lane FARDRAW1: set = no arrays above; never written as rows
};

//! False under WW_CELL_SPEED_RED=slow: the caller writes every row into the document, as before.
bool cellMeshOn();
//! Forget every shape of this document (a new cell is about to be built in it).
void cellMeshClear( const NifModel * nif );
void cellMeshPut( NifModel * nif, const QModelIndex & iShape, const QSharedPointer<CellMesh> & mesh );
//! lane CELLSTREAM1: forget one shape (a streamed cell let go of it); its block is about to be reused
void cellMeshDrop( const NifModel * nif, int block );
//! The arrays of a welded shape whose rows are not in the document; null for every other block.
QSharedPointer<CellMesh> cellMeshFor( const NifModel * nif, const QModelIndex & iShape );
//! Write the rows of the welded shape holding `index` (any index inside its block). False = nothing to do.
bool cellMeshMaterialize( NifModel * nif, const QModelIndex & index );
//! Write the rows of every welded shape of this document; the count written.
int cellMeshMaterializeAll( NifModel * nif );
//! Shapes of this document still waiting here.
int cellMeshCount( const NifModel * nif );
//! lane FAR3: the heap bytes this shape's arrays hold (the far field's budget charges it)
qint64 cellMeshBytes( const CellMesh & m );
//! The file bytes of a waiting shape's unwritten rows (its "Data Size"); -1 for every other block.
//! NifModel::updateHeader asks, so that it leaves those row arrays alone and still states the block's size.
int cellMeshWaitingBytes( const NifModel * nif, const NifItem * block );

/* The net under every other reader: the model's by-name lookup (BaseModel::getItemInternal) asks here before
 * handing out an EMPTY array while shapes wait, and the rows are written before the caller sees it. */
extern std::atomic<int> cellMeshWaiting;   //!< shapes waiting, all documents; 0 = the lookup pays one load
class BaseModel;
//! `array` (empty, a child of `block`) is being looked up by name: write the block's rows if they wait here.
void cellMeshRowsAsked( const BaseModel * model, const NifItem * block, const NifItem * array );
//! While one lives, lookups do not write rows (the scene taking the arrays, the builder still filling the shape).
struct CellMeshQuiet
{
	CellMeshQuiet();
	~CellMeshQuiet();
	Q_DISABLE_COPY( CellMeshQuiet )
};

//! WW_CELL_SPEED_SAVE=<file>: the cell's document, saved as File > Save would.
void cellMeshSaveIfAsked( NifModel * nif );

#endif
