/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#ifndef LODINATIVE_H
#define LODINATIVE_H

#include <QHash>
#include <QModelIndex>
#include <QSet>
#include <QVector>
#include <QString>
#include <QStringList>

class QTextStream;

class NifModel;

/* -------------------------------------------------------------------------
 * `.lodi` + `.lodo` — the FO4CS-native object LOD, opened as a built document.
 *
 * A `.lodi` stores no triangles either: it is a worldspace's PLACEMENT table,
 * and the geometry those placements point at lives in the `.lodo` LIBRARY
 * beside it (docs/LODGEN_NATIVE_LODO_LODI.md). So "opening" one means the same
 * thing it means for a `.btd` or a `.lodl` — choose a region, choose a detail
 * level and BUILD the scene here, out of the two files and nothing else.
 *
 * The readers are `src/features/far-lod/lodifile.h` and `src/features/far-lod/lodofile.h` and this file does not
 * contain a second one. Nothing here writes a `.lodi`, a `.lodo` or any other
 * bake output.
 *
 * The shape of the built scene is the `.BTO`'s, on purpose: one NiNode root,
 * then one BSTriShape per (base, material) bucket carrying every placement of
 * that base welded into it in WORLD space, with the same BSLightingShaderProperty
 * plumbing the chunk builder writes (src/features/far-lod/lodgen.cpp ~4189). A per-placement node
 * tree would be 3,526 nodes on one region and would not answer any question a
 * bucket does not.
 *
 * WHERE THE INSTANCE CENSUS COMES FROM. A gate cannot count placements by
 * looking at merged geometry, and a screen coordinate is not carried between
 * builds (`nifskope-ww-render-shot`, the SKEL2 corollary). So the builder that
 * places them WRITES DOWN where it put them: `WW_LODI_DUMP=<file>` gets one row
 * per placed instance, and that file is what the harness compares against the
 * `.lodi` reader and the chunk manifest.
 * ------------------------------------------------------------------------- */

//! lane PERFLOAD1 P1: one far tree handed to the impostors instead of its mesh (world position, scale, base, REFR)
struct LodiTreeCard
{
	float xyz[3];
	float scale;
	quint32 form, ref;
	//! lane PERFLOAD1 P7, the tree ladder: the base's bound radius, and the ring step its mesh row still draws
	//! (1 + MNAM slot; -1 = no mesh row kept: the impostor always, P1's cut)
	float radius = 0.0f;
	int meshStep = -1;
	//! round 2: every ring step the tree has a mesh row for (bit 1 + MNAM slot); 0 = none
	quint8 stepMask = 0;
};

//! One `.lodi` view: an inclusive cell rectangle, a cluster-ladder level and
//! whether the occluder boxes are drawn.
struct LodiSceneSpec
{
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	//! false = the file's whole extent, filled in by the builder.
	bool haveRegion = false;
	/*! The cluster-ladder level to draw, 0 = full detail (`LodoClusterLod::level`).
	 *  A mesh with fewer levels than this draws its own coarsest. */
	int level = 0;
	//! Occluder boxes are drawn ONLY when this is set, and then as wire boxes.
	bool boxes = false;
	bool valid = false;

	/* ---- lane FARLOD1: the cell view's far rings. Every field is inert at its
	 *  default, so the `.lodi` views and the BAKEBLOCK soup build what they built. */
	//! placements whose cell is inside this inclusive rectangle are skipped (the loaded block / inner ring)
	bool haveHole = false;
	int hx0 = 0, hy0 = 0, hx1 = -1, hy1 = -1;
	//! 0..3 = draw only this AUTHORED slot (wins over WW_LODI_SLOT); -1 = as before
	int slot = -1;
	//! put in front of every bucket's shape name
	QString namePrefix;
	//! subtracted from every shape's Translation: the cell scene's own origin (it is origin-relative)
	float shift[3] = { 0.0f, 0.0f, 0.0f };
	//! > 0: a placement whose materials are all TREE materials is dropped past this many units
	//! from (dropX, dropY) -- the game's fTreeLoadDistance
	float dropTreesBeyond = 0.0f;
	float dropX = 0.0f, dropY = 0.0f;
	//! TREE materials carry the `.lodo` sway weight as vertex alpha and SLSF2 Tree_Anim
	bool sway = false;
	//! REFR form ids drawn by somebody else (the impostor cards); skipped here
	const QSet<quint32> * skipRefs = nullptr;
	/*! lane PERFLOAD1 P1: a TREE placement (every part a tree material) whose base form has an octahedral impostor in
	 *  the bake's card arrays (form -> its layer there, checked against the .lodo base's cardLayer) goes to
	 *  treeCardsOut instead of being drawn as its mesh. Null = every tree draws its mesh (red WW_CELL_FARLOD_RED=treemesh). */
	const QHash<quint32, int> * treeCardLayer = nullptr;
	QVector<LodiTreeCard> * treeCardsOut = nullptr;
	//! tree placements still drawn as mesh, per base form (what the next card bake must photograph)
	QHash<quint32, qint64> * treeMeshForms = nullptr;
	/*! lane PERFLOAD1 P7: a handed tree with a REFR keeps its mesh row too, and the ladder (treeladder.h) picks mesh
	 *  or impostor per frame by its size on screen. False = P1's cut (red WW_CELL_FARLOD_RED=edgecut). */
	bool treeLadder = false;
	/*! lane PERFLOAD1 P8: the LOD preview forced `slot` (lodpreview.h): a base with that slot empty draws its nearest
	 *  authored slot (the finer on a tie) instead of nothing, counted in slotNearest */
	bool slotNearest = false;
	/*! Wave 316: 0..3 = when `slot` is empty on a base, draw this ONE other authored slot instead (counted in
	 *  slotNearest); -1 = nothing. The far field's last ring asks slot 3 (LOD32), which 26 of 5165 Commonwealth
	 *  bases author, so without it every placement past the third ring vanished; its fallback is slot 2 (LOD16),
	 *  the coarse model the base authors for distance -- never the heavy slot 0/1 meshes. */
	int slotFallback = -1;
	//! > 0: when the placements come to more triangles than this, nothing is written to the document
	//! (LodiAppendCounts::overBudget; tris = what it would have been) -- the far field's memory budget
	qint64 maxTris = 0;
	/*! lane FARLOD2: the shapes keep their vertex and triangle arrays BESIDE the document (src/cellmesh.h)
	 *  instead of as rows -- the far rings' representation. Ignored under WW_CELL_SPEED_RED=slow. */
	bool sideMesh = false;
	/*! lane FAR3 (FARGAP1): one bucket per MATERIAL instead of per (base, material). Each shape costs ~43 KB of
	 *  document blocks, most of a far ring's memory; the far rings set it (red WW_CELL_FARLOD_RED=perbase). */
	bool mergeBases = false;
	/*! lane FARDRAW1: with sideMesh + mergeBases, each base mesh is held once and every placement is a row of an
	 *  instance table (CellMeshInst), drawn instanced; no maxTris drop. Views that store a value per vertex per
	 *  placement (vertex AO stream, sky/ground streams) stay flat. Red WW_CELL_FARLOD_RED=flat. */
	bool instanced = false;
	//! Wave 236A: draw ONLY tree placements (every part carries LODO_MAT_TREE), skipping buildings/rocks
	bool treesOnly = false;
};

//! lane FARLOD1: what one append put in, counted at the push.
struct LodiAppendCounts
{
	qint64 placed = 0, holeSkipped = 0, treesDropped = 0, refsSkipped = 0;
	qint64 tris = 0, swayVerts = 0;
	bool overBudget = false;   //!< spec.maxTris refused the write
	//! lane FAR3: what the ring keeps after the build (the far-field budget charges these, not a guess a triangle)
	qint64 shapes = 0, verts = 0, keptBytes = 0;
	//! lane FARDRAW1: instanced rings -- placements drawn, the unique mesh copy, and the bytes of each half
	bool instanced = false;
	qint64 instancesDrawn = 0, uniqueVerts = 0, uniqueTris = 0, geoBytes = 0, instBytes = 0;
	//! lane SHADOWSHIMMER3 (FARSWAYCOST): the tree (sway) buckets -- shapes and triangles drawn; the sun casters draw
	//! these every pass as dynamic (gl/sunshadow.cpp c.sway), not from the shadow cache
	qint64 swayShapes = 0, swayTris = 0;
	/*! lane FIX1101A lodch: the bake's channels the build USED (the census line "far lod: objects ring N channels"):
	 *  placements whose AO came from the per-vertex stream / from self x placement AO, the AO bytes written and their
	 *  sum; placements given a per-vertex sky factor, the sky factors written, their sum and the raw bytes' sum;
	 *  stream = the instanced rows' per-vertex RG8 texels (0 when no channel is on or the ring is flat) */
	qint64 aoStreamPlacements = 0, aoFallbackPlacements = 0, aoBytes = 0;
	double aoSum = 0.0;
	qint64 skyPlacements = 0, skyBytes = 0;
	double skySum = 0.0, skyRawSum = 0.0;
	qint64 streamTexels = 0;
	//! lane FIX1101A lodch r2 (LATE ITEM 25): placements whose AO took the v12 ground-contact ramp, vertices darkened
	//! through it on the instanced stream (src/features/far-lod/lodchsky.h contactAo; no extra byte)
	qint64 groundPlacements = 0, groundBytes = 0;
	//! lane PERFLOAD1 P1: trees handed to the impostors, trees drawn as mesh, impostor layers that disagreed with the .lodo
	qint64 treeCards = 0, treeMesh = 0, treeLayerMismatch = 0;
	//! lane PERFLOAD1 P7: handed trees that kept their mesh row for the ladder; round 2: the rows added for their
	//! other MNAM slots (one a distinct mesh)
	qint64 treeLadder = 0, treeLadderRows = 0;
	//! lane PERFLOAD1 P8: placements drawn per MNAM slot, and those drawn at their nearest slot (slotNearest)
	qint64 slotRows[4] = { 0, 0, 0, 0 };
	qint64 slotNearest = 0;
	//! Wave 316: placements in the region and out of the hole whose base has no mesh at the asked slot (not drawn)
	qint64 noMesh = 0;
};

/*! lane FIX1101A lodch (LATE ITEMs 11 + 16 + 20, "LOD channels on by default"): the far LOD draws the bake's AO
 *  (objects: the .lodi per-vertex scene AO, else self x placement AO; terrain: the VT mask sheet's B) by default.
 *  The row "Far LOD baked AO" (pin WW_LODL_AO). Red WW_LODL_AO_RED=off: the old rule, only with WW_LODL_AO=1. */
bool lodlAoOn();
/*! The far objects' ambient takes the bake's per-vertex sky visibility through src/lodchsky.h. The row "Far LOD
 *  baked sky light" (pin WW_LODL_SKY). 0 off, 1 the law, 2 the raw byte. Red WW_LODL_SKY_RED=off (today: no sky
 *  term), =raw (the byte as the factor, the twin's second red). */
int lodlSkyMode();
/*! lane FIX1101A lodch r2 (LATE ITEM 25): the far AO takes the .lodi v12 ground-contact ramp, min(AO, 1 - 0.35 ramp)
 *  (src/features/far-lod/lodchsky.h contactAo), on whenever the AO is. Red WW_LODL_AO_RED=noground. */
bool lodlGroundOn();

/*! lane FAR3: `NifSkope -no-gui farobjcensus <ws.lodi> --ring x0,y0,x1,y1,hx0,hy0,hx1,hy1,slot ...` builds the far
 *  object rings into one headless document, the cell view's way, and prints per ring what it kept and what the
 *  process paid (private bytes, peak). The offline proof of the far field's memory a triangle. */
int lodiFarObjCensusCli( const QStringList & args, QTextStream & out );

//! `WW_LODI_REGION="x0,y0,x1,y1"` (cells), `WW_LODI_LEVEL=n`, `WW_LODI_BOXES=1`.
//! False when none of them is set; each is read on its own.
bool lodiSpecFromEnv( LodiSceneSpec & spec );

/* -------------------------------------------------------------------------
 * WW_LODL_CHANNEL=<name> -- ONE baked channel drawn on its own.
 *
 * `WW_LODL_AO=1` showed one of the bake's channels (the AO) by writing it into
 * the vertex colour at the point the scene is built. Every other baked channel
 * is just as invisible in a normal capture, and bungo asked for them by name
 * (2026-09-18: "Beyond the AO, you will also now show me on the same chunk:
 * Leaf sway bake, identity bake, sky visibility bake" and, the same round,
 * "show me also ground contact blend, ground cover, and roughness / metallic").
 * This switch is that seam widened: the SAME point in the SAME builders, one
 * name at a time, and every name writes a note line carrying what was actually
 * put in the buffer.
 *
 * `ao` IS `WW_LODL_AO=1` -- the same code, the same bytes -- so the way back is
 * a name and not a second path. An unknown name refuses BY NAME and draws the
 * default scene.
 *
 * Objects (src/features/far-lod/lodinative.cpp) carry `identity`..`ao` as vertex colour;
 * `mask-*`, `emissive` and `normal` are the terrain's sheets
 * (src/features/far-ground/btdterrain.cpp, through the LodtSheets sampler and no second decoder);
 * `ground` colours both, so the placements' blend can be read against the
 * surface they blend into.
 * ------------------------------------------------------------------------- */
enum class LodlChannel
{
	None = 0,       //!< unset, or a name that is not known
	/*! v7: the GROUP, hashed (bungo 2026-09-18: "The houses should be one
	 *  object each though, for identity"). On a version-6 file there is no
	 *  group table and this falls back to the placement identity, which the
	 *  note line SAYS by name rather than drawing it silently. */
	Identity,
	Placement,      //!< the unique per-placement identity, hashed -- what `identity` drew before v7
	IdentityRaw,    //!< `placement-lowbyte`: the placed piece's id, low byte as grey (was `identityraw`)
	Sky,            //!< `.lodi` sky visibility, per placement
	Ground,         //!< `.lodi` ground-contact blend, per placement (+ the terrain)
	Seed,           //!< `.lodi` tree seed, hashed; 0 (not a tree) is black
	Sway,           //!< `.lodo` per-vertex wind-sway weight
	SelfAo,         //!< `.lodo` per-vertex self-AO, alone
	Ao,             //!< exactly WW_LODL_AO=1
	MaskR,          //!< mask sheet R: roughness
	MaskG,          //!< mask sheet G: metallic
	MaskB,          //!< mask sheet B: sky AO (what WW_LODL_AO reads on the terrain)
	MaskA,          //!< mask sheet A: ground cover (BC3 cover tiles only)
	Emissive,       //!< the emissive sheet (role 6), when the container has one
	Normal,         //!< the model-space normal sheet as RGB, unlit
	/*! v9: the WORKSHOP-SCRAPPABLE bit (`.lodi` 0x14 bit 6), per placement.
	 *  Magenta = the player can scrap it and it will not be there; grey = it
	 *  stays. The picture is the refuter for the rule in `EsmScrapIndex`: a
	 *  settlement whose whole street comes back magenta means the build-area
	 *  box test is wrong, and no census number says that as fast as one shot
	 *  does. On a file below version 9 nothing is magenta and the note line
	 *  SAYS the version rather than drawing an all-grey picture in silence. */
	Scrappable
};

/* THE SUN (`WW_SUN`) AND THE HORIZON CHANNELS WERE REMOVED 2026-09-19 by lane
 * HORIZONOUT. They existed to draw the baked far shadow the `.lodi` v8 stream
 * carried, and that route was dropped on bungo's word the same day: the far
 * shadow map keys on the `.lodi` GROUP id now, which is what the `identity`
 * channel draws. `release/NifSkope.before_horizonout.exe` still has both
 * channels and still bakes the stream they read. The two numbers that ended
 * the route are in docs/LODGEN_NATIVE_LODO_LODI.md's history paragraph. */

//! The channel `WW_LODL_CHANNEL` names. `None` when unset or unknown; `*given`
//! receives the raw string, so an unknown name can be refused BY NAME.
LodlChannel lodlChannelFromEnv( QString * given = nullptr, int * bin = nullptr );

//! The canonical name of a channel ("ao", "mask-r", ...); empty for `None`.
QString lodlChannelName( LodlChannel c );

//! Every name this switch accepts, in the order the docs list them.
QString lodlChannelNames();

/*! Build a Fallout 4 document whose geometry is the region's object LOD.
 *
 *  `notes`, when given, receives what the scene MEASURED — placements read,
 *  placements drawn, bases and materials used, the cluster level each mesh
 *  actually had — so a picture is never the only evidence.
 */
bool nifCreateLodiObjectScene( NifModel * nif, const QString & lodiPath,
	const LodiSceneSpec & spec, QString * error, QString * notes = nullptr );

/*! The same objects APPENDED to a document somebody else created, under
 *  `iRoot`. This is how one picture can carry the terrain from a `.lodl` and
 *  the objects from a `.lodi` at once; the caller owns `createNew` and
 *  `updateModel`, and must hold updates around the call as the terrain builder
 *  already does. */
bool nifAppendLodiObjects( NifModel * nif, const QModelIndex & iRoot,
	const QString & lodiPath, const LodiSceneSpec & spec,
	QString * error, QString * notes = nullptr, LodiAppendCounts * counts = nullptr );

#endif // LODINATIVE_H
