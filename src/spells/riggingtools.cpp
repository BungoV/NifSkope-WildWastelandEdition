#include "spellbook.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "wwskin.h"
#include "blocks.h"
#include "sanitize.h"
#include "mesh.h"
#include "nifsnapshot.h"
#include "nifskope.h"
#include "glview.h"
#include "ui/widgets/colorwheel.h"
#include "ui/widgets/wwnumberfield.h"	// lane MORPHCYC1: wwMatchFieldStyle
#include "hkxanimui.h"				// lane MORPHCYC1: WwHkxAnimHub::addGenerated
#include "morphcycle.h"				// lane MORPHCYC1: the chargen preview clips

#include "model/nifmodel.h"
#include "libfo76utils/src/common.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>

#include <QApplication>
#include <QBuffer>
#include <QCoreApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFile>
#include <QComboBox>
#include <QDockWidget>
#include <QDropEvent>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFloat16>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QProgressDialog>
#include <QSet>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QScrollArea>
#include <QShortcut>
#include <QSlider>
#include <QStyledItemDelegate>
#include <QStringList>
#include <QTimer>
#include <QTemporaryFile>
#include <QTreeWidget>
#include <QUndoStack>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <memory>

class RiggingBoneSelectionDelegate final : public QStyledItemDelegate
{
public:
	explicit RiggingBoneSelectionDelegate( QTreeWidget * view )
		: QStyledItemDelegate( view ), tree( view ) {}
	void paint( QPainter * painter, const QStyleOptionViewItem & option,
		const QModelIndex & index ) const override
	{
		QStyleOptionViewItem styled( option );
		const bool selected = bool( styled.state & QStyle::State_Selected );
		QModelIndex current = tree ? tree->currentIndex() : QModelIndex();
		const bool primary = selected && current.isValid()
			&& current.row() == index.row() && current.parent() == index.parent();
		styled.state &= ~QStyle::State_HasFocus;
		if ( selected ) {
			// "primary" is the active member of a multi-selection, so these read
			// the skin variables directly -- see the note in wwskin.h
			styled.palette.setColor( QPalette::Highlight, QColor::fromString(
				wwSkinColor( primary ? "selBgActive" : "selBgInactive" ) ) );
			styled.palette.setColor( QPalette::HighlightedText, QColor::fromString(
				wwSkinColor( primary ? "selTextActive" : "selTextInactive" ) ) );
		}
		QStyledItemDelegate::paint( painter, styled, index );
	}
private:
	QTreeWidget * tree = nullptr;
};

class RiggingBoneDropTree final : public QTreeWidget
{
public:
	using QTreeWidget::QTreeWidget;
	std::function<void( QTreeWidget * )> donorDrop;
protected:
	void dragEnterEvent( QDragEnterEvent * event ) override
	{
		if ( event->source() && event->source() != this ) event->acceptProposedAction();
		else QTreeWidget::dragEnterEvent( event );
	}
	void dragMoveEvent( QDragMoveEvent * event ) override
	{
		if ( event->source() && event->source() != this ) event->acceptProposedAction();
		else QTreeWidget::dragMoveEvent( event );
	}
	void dropEvent( QDropEvent * event ) override
	{
		if ( auto * source = qobject_cast<QTreeWidget *>( event->source() );
			source && source != this && donorDrop ) {
			donorDrop( source );
			event->acceptProposedAction();
			return;
		}
		QTreeWidget::dropEvent( event );
	}
};

// Rigging — bone & weight transfer feature.
// Design + validated algorithms: BONE_WEIGHT_TRANSFER_PLAN.md and
// tools/rigging_prototype/. This file is the NifSkope-side home for the
// "Rigging" spell page and (later) the Rigging workspace manager dock.
//
// Implemented so far (read-only, no model mutation):
//   * List Skin Bones          — bones a shape is bound to.
//   * Compare Bones with Donor  — cross-file bone-set diff (shared / donor-only
//                                 / target-only), the pre-transfer preview.

// ---------------------------------------------------------------------------
// Shared helpers (work on any NifModel — target OR a loaded donor, per the
// cross-file architectural rule: never assume "the active document").
// ---------------------------------------------------------------------------

//! Skin instance behind a shape: "Skin" (FO4 BSSkin::Instance) or
//! "Skin Instance" (classic NiSkinInstance).
static QModelIndex riggingSkinInstance( const NifModel * nif, const QModelIndex & shape )
{
	int link = nif->getLink( shape, "Skin" );
	if ( link < 0 )
		link = nif->getLink( shape, "Skin Instance" );
	return nif->getBlockIndex( link );
}

//! Bone node names a shape is skinned to, in bone-index order.
static QStringList riggingBoneNames( const NifModel * nif, const QModelIndex & shape )
{
	QStringList names;
	QModelIndex iSkin = riggingSkinInstance( nif, shape );
	if ( !iSkin.isValid() )
		return names;

	// Both BSSkin::Instance and NiSkinInstance store Bones directly. Array
	// elements repeat the field name, so probing for a nested "Bones" would
	// accidentally select element zero and make the list appear empty.
	QModelIndex iBones = nif->getIndex( iSkin, "Bones" );
	if ( !iBones.isValid() )
		return names;

	for ( int n = 0; n < nif->rowCount( iBones ); n++ ) {
		QModelIndex iNode = nif->getBlockIndex( nif->getLink( nif->getIndex( iBones, n ) ) );
		names << ( iNode.isValid() ? nif->get<QString>( iNode, "Name" ) : QString() );
	}
	return names;
}

static bool riggingIsTriShape( const NifModel * nif, const QModelIndex & index )
{
	return nif && index.isValid()
		&& ( nif->blockInherits( index, "NiTriBasedGeom" ) || nif->blockInherits( index, "BSTriShape" ) );
}

static bool riggingIsSkinnedShape( const NifModel * nif, const QModelIndex & index )
{
	return riggingIsTriShape( nif, index ) && riggingSkinInstance( nif, index ).isValid();
}

static float riggingTransformDelta( const Transform & a, const Transform & b );
static bool riggingNodeWorld( const NifModel * nif, int node, int root, Transform & world );

//! All skinned shapes in a model, with display labels.
static QList<int> riggingSkinnedShapes( const NifModel * nif, QStringList & labels )
{
	QList<int> shapes;
	for ( int b = 0; b < nif->getBlockCount(); b++ ) {
		QModelIndex idx = nif->getBlockIndex( b );
		if ( !riggingIsSkinnedShape( nif, idx ) )
			continue;
		QString nm = nif->get<QString>( idx, "Name" );
		labels << QString( "%1 [%2]" ).arg( nm.isEmpty() ? Spell::tr( "<shape>" ) : nm ).arg( b );
		shapes << b;
	}
	return shapes;
}

// The combined workflow reuses the individually-tested spells while supplying
// one donor choice, suppressing their intermediate confirmations, and tracking
// whether each step reached its success path. NifSkope runs spells on the UI
// thread, so a small scoped state is sufficient here.
struct RiggingWorkflowState
{
	bool active = false;
	bool stepSucceeded = false;
	QString donorFile;
	int donorShape = -1;
	QVector<QVector<QPair<QString, float>>> preparedWeights;
};

static RiggingWorkflowState riggingWorkflow;

static std::unique_ptr<QTemporaryFile> riggingSessionDonorFile;
static QString riggingSessionDonorLabel;

/*! Node names the user has agreed to anchor to despite a rest-pose difference.
 *
 *  SHARED ACROSS THE STEPS, because the pipeline asks the same question twice
 *  from two spells — Import Donor Bone Nodes walks the bone paths, Bind Donor
 *  Bones checks the nodes it is about to bind — and being asked again about
 *  'Chest' immediately after saying yes reads as the first answer having been
 *  ignored. Measured on a hat and a head whose roots sit 91 units apart: the
 *  import went through on the answer and the bind then rolled the whole transfer
 *  back on its own copy of the same check.
 *
 *  By NAME, so it also covers the 59 face bones that share four ancestors.
 */
static QSet<QString> riggingAnchorAnyway;

//! Ask about a node whose rest pose differs, once per name. True to carry on.
static bool riggingAnchorDespitePose( const QString & nodeName, float delta )
{
	if ( riggingAnchorAnyway.contains( nodeName ) )
		return true;
	const QMessageBox::StandardButton answer = QMessageBox::question( nullptr,
		QObject::tr( "Rest pose differs" ),
		QObject::tr( "'%1' exists in both files but sits %2 apart, measured from the skeleton "
			"root.\n\nAnchor to this file's '%1' and carry on? The imported bones will follow "
			"this file's skeleton rather than the donor's, which is normally what you want when "
			"putting face bones on your own mesh." )
			.arg( nodeName ).arg( QString::number( double( delta ), 'f', 4 ) ),
		QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes );
	if ( answer != QMessageBox::Yes )
		return false;
	riggingAnchorAnyway << nodeName;
	return true;
}

static QString riggingDonorDisplayName( const QString & fileName )
{
	if ( riggingSessionDonorFile && fileName == riggingSessionDonorFile->fileName()
		&& !riggingSessionDonorLabel.isEmpty() )
		return riggingSessionDonorLabel;
	return QFileInfo( fileName ).fileName();
}

static QString riggingChooseDonorFile( const NifModel * nif )
{
	if ( riggingWorkflow.active )
		return riggingWorkflow.donorFile;
	// TEMP TEST SEAM (WW_CREATESKIN_TEST harness): the native file dialog
	// cannot be auto-driven, so an env var supplies the donor path directly.
	const QByteArray envDonor = wwEnv( "WW_TEST_DONOR" );
	if ( !envDonor.isEmpty() )
		return QString::fromLocal8Bit( envDonor );
	riggingSessionDonorFile.reset();
	riggingSessionDonorLabel.clear();
	NifSkope * receiver = NifSkope::documentForModel( nif );

	/* A MARKED FACE DONOR ANSWERS THIS WITHOUT ASKING.
	 *
	 * Marked once from a Loaded NIFs row — "Use as Face Donor for faceBones" —
	 * and then used by every step that needs sculpt bones, the same way the
	 * workspace skeleton is marked once and simply applies from then on. The
	 * picker below still handles everything unmarked.
	 *
	 * Captured to a temporary file like the open-document path, because the donor
	 * is read as a FILE and the marked document may have unsaved edits — which
	 * are the ones you want.
	 */
	if ( NifModel * marked = NifSkope::workspaceFaceDonor();
		marked && marked != nif && marked->getBlockCount() > 0 )
	{
		riggingSessionDonorFile = std::make_unique<QTemporaryFile>(
			QDir::tempPath() + QStringLiteral( "/nifskope-face-donor-XXXXXX.nif" ) );
		riggingSessionDonorFile->setAutoRemove( true );
		if ( riggingSessionDonorFile->open() && marked->save( *riggingSessionDonorFile ) ) {
			riggingSessionDonorFile->flush();
			riggingSessionDonorLabel = NifSkope::workspaceFaceDonorName();
			return riggingSessionDonorFile->fileName();
		}
		// falling through to the picker beats failing: the mark is a convenience,
		// not the only way in
		riggingSessionDonorFile.reset();
	}

	// Selected workspace members supply donor geometry whether they are real
	// windows or data-only background documents; both carry a NifModel and a
	// display path.
	QList<QPair<NifModel *, QString>> openDonors;
	QStringList choices;
	for ( const auto & entry : NifSkope::selectedWorkspaceModels() ) {
		if ( !entry.first || entry.first == nif
			|| entry.second.isEmpty() || entry.first->getBlockCount() <= 0 )
			continue;
		openDonors << entry;
		choices << Spell::tr( "Open document — %1" )
			.arg( QFileInfo( entry.second ).fileName() );
	}
	if ( !openDonors.isEmpty() ) {
		choices << Spell::tr( "Browse for another NIF..." );
		bool ok = false;
		QString selected = QInputDialog::getItem( receiver, Spell::tr( "Choose Donor NIF" ),
			Spell::tr( "Donor source:" ), choices, 0, false, &ok );
		if ( !ok ) return QString();
		int openIndex = choices.indexOf( selected );
		if ( openIndex >= 0 && openIndex < openDonors.size() ) {
			const QPair<NifModel *, QString> donorEntry = openDonors.at( openIndex );
			riggingSessionDonorFile = std::make_unique<QTemporaryFile>(
				QDir::tempPath() + QStringLiteral( "/nifskope-open-donor-XXXXXX.nif" ) );
			riggingSessionDonorFile->setAutoRemove( true );
			if ( !riggingSessionDonorFile->open()
				|| !donorEntry.first->save( *riggingSessionDonorFile ) ) {
				QMessageBox::warning( receiver, Spell::tr( "Choose Donor NIF" ), Spell::tr(
					"The open donor document could not be captured. Its file was not changed." ) );
				riggingSessionDonorFile.reset();
				return QString();
			}
			riggingSessionDonorFile->flush();
			riggingSessionDonorLabel = QFileInfo( donorEntry.second ).fileName();
			return riggingSessionDonorFile->fileName();
		}
	}
	return QFileDialog::getOpenFileName( nullptr, Spell::tr( "Choose Donor NIF" ),
		nif->getFolder(), Spell::tr( "NIF files (*.nif)" ) );
}

static QString riggingChooseReferenceSkeletonFile( const NifModel * nif )
{
	return QFileDialog::getOpenFileName( nullptr, Spell::tr( "Choose Game Reference Skeleton NIF" ),
		nif->getFolder(), Spell::tr( "NIF files (*.nif)" ) );
}

static int riggingChooseDonorShape( const QList<int> & shapes, const QStringList & labels,
	const QString & title )
{
	if ( shapes.isEmpty() )
		return -1;
	if ( riggingWorkflow.active )
		return shapes.contains( riggingWorkflow.donorShape ) ? riggingWorkflow.donorShape : -1;
	if ( shapes.size() == 1 )
		return shapes.first();

	bool ok = false;
	QString chosen = QInputDialog::getItem( nullptr, title, Spell::tr( "Donor shape:" ), labels, 0, false, &ok );
	return ok ? shapes.at( qMax( 0, labels.indexOf( chosen ) ) ) : -1;
}

static void riggingWorkflowStepSucceeded()
{
	if ( riggingWorkflow.active )
		riggingWorkflow.stepSucceeded = true;
}

// ---------------------------------------------------------------------------
// Geometry + transfer core. Ported from tools/rigging_prototype/ (validated in
// Python AND C++: self-transfer exact, inverse-bind ~1e-5, C++ reproduces Python
// exactly). FO4 BSTriShape (BSVertexData) only for now — classic NiSkinData TBD.
// ---------------------------------------------------------------------------

struct RigShape
{
	QVector<Vector3> pos;                              // per-vertex position (shape space)
	QVector<Triangle> tris;
	QVector<QVector<QPair<QString, float>>> skin;      // per-vertex (boneName, weight)
	QStringList bones;
	bool valid = false;
};

enum RiggingReceiverRowType
{
	RiggingReceiverBoneRow = 0,
	RiggingReceiverSegmentRow,
	RiggingReceiverSubsegmentRow
};

static constexpr int RiggingReceiverRowTypeRole = Qt::UserRole + 10;
static constexpr int RiggingReceiverSegmentRole = Qt::UserRole + 11;
static constexpr int RiggingReceiverSubsegmentRole = Qt::UserRole + 12;

static bool riggingIsReceiverBoneRow( const QTreeWidgetItem * item )
{
	return item && item->data( 0, RiggingReceiverRowTypeRole ).toInt() == RiggingReceiverBoneRow;
}

struct RigSegmentRange
{
	int segment = -1;
	int subsegment = -1;
	int startTriangle = 0;
	int triangleCount = 0;
	quint32 parentArrayIndex = std::numeric_limits<quint32>::max();
	quint32 userIndex = std::numeric_limits<quint32>::max();
	quint32 boneId = std::numeric_limits<quint32>::max();
	bool hasSharedData = false;
};

struct RigSegmentSharedEntry
{
	quint32 userIndex = std::numeric_limits<quint32>::max();
	quint32 boneId = std::numeric_limits<quint32>::max();
	QVector<float> cutOffsets;
};

struct RigSegmentDefinition
{
	RigSegmentSharedEntry parent;
	QVector<RigSegmentSharedEntry> children;
};

/*! Flat Per-Segment-Data row of each segment's OWN shared entry.
 *
 *  This is Segment Starts, and it is the only sound way to reach a shared entry
 *  because it is what the ENGINE uses: when it applies segment flags it
 *  (checked in Todd's treat) resolves a segment id as
 *  `SegmentStarts[segment] + 1 + subsegmentOrdinal`.
 *
 *  "Parent Array Index" is NOT that row and must not be used for it. In every
 *  vanilla file it is the PARENT's row -- 0xFFFFFFFF on a top-level segment, and
 *  SegmentStarts[parent] on each of its subsegments (checked on MaleBody,
 *  OutfitM and Deathclaw). This fork used to write, and read, each entry's own
 *  row instead, which round-tripped its own output and read every vanilla
 *  subsegment's Bone ID, User Index and Cut Offsets off the parent segment.
 */
static QVector<int> riggingSegmentStarts( const NifModel * nif, const QModelIndex & shape )
{
	QVector<int> starts;
	QModelIndex shared = nif->getIndex( shape, "Segment Data" );
	QModelIndex index = nif->getIndex( shared, "Segment Starts" );
	if ( !index.isValid() || !nif->isArray( index ) )
		return starts;
	for ( int i = 0; i < nif->rowCount( index ); i++ )
		starts << int( nif->get<quint32>( nif->getIndex( index, i ) ) );
	return starts;
}

//! Read FO4 BSSubIndexTriShape segment ranges. Start Index is an index-buffer
//! offset, hence the division by three used by NifSkope's existing renderer.
static QVector<RigSegmentRange> riggingReadSegmentRanges( const NifModel * nif,
	const QModelIndex & shape )
{
	QVector<RigSegmentRange> result;
	QModelIndex segments = nif->getIndex( shape, "Segment" );
	if ( !segments.isValid() || !nif->isArray( segments ) )
		return result;

	QModelIndex shared = nif->getIndex( shape, "Segment Data" );
	QModelIndex perSegment = nif->getIndex( shared, "Per Segment Data" );
	const QVector<int> starts = riggingSegmentStarts( nif, shape );
	auto addSharedData = [&]( RigSegmentRange & range, int row ) {
		if ( !perSegment.isValid() || !nif->isArray( perSegment )
			|| row < 0 || row >= nif->rowCount( perSegment ) ) return;
		QModelIndex data = nif->getIndex( perSegment, row );
		range.userIndex = nif->get<quint32>( data, "User Index" );
		range.boneId = nif->get<quint32>( data, "Bone ID" );
		range.hasSharedData = true;
	};

	for ( int segmentIndex = 0; segmentIndex < nif->rowCount( segments ); segmentIndex++ ) {
		QModelIndex segment = nif->getIndex( segments, segmentIndex );
		RigSegmentRange parent;
		parent.segment = segmentIndex;
		parent.startTriangle = int( nif->get<quint32>( segment, "Start Index" ) / 3U );
		parent.triangleCount = int( nif->get<quint32>( segment, "Num Primitives" ) );
		parent.parentArrayIndex = nif->get<quint32>( segment, "Parent Array Index" );
		const int base = segmentIndex < starts.size() ? starts.at( segmentIndex ) : -1;
		addSharedData( parent, base );
		result.append( parent );

		QModelIndex subsegments = nif->getIndex( segment, "Sub Segment" );
		if ( !subsegments.isValid() || !nif->isArray( subsegments ) ) continue;
		for ( int subIndex = 0; subIndex < nif->rowCount( subsegments ); subIndex++ ) {
			QModelIndex subsegment = nif->getIndex( subsegments, subIndex );
			RigSegmentRange child;
			child.segment = segmentIndex;
			child.subsegment = subIndex;
			child.startTriangle = int( nif->get<quint32>( subsegment, "Start Index" ) / 3U );
			child.triangleCount = int( nif->get<quint32>( subsegment, "Num Primitives" ) );
			child.parentArrayIndex = nif->get<quint32>( subsegment, "Parent Array Index" );
			addSharedData( child, base < 0 ? -1 : base + 1 + subIndex );
			result.append( child );
		}
	}
	return result;
}

static QVector<RigSegmentDefinition> riggingReadSegmentDefinitions( const NifModel * nif,
	const QModelIndex & shape )
{
	QVector<RigSegmentDefinition> definitions;
	const int count = int( nif->get<quint32>( shape, "Num Segments" ) );
	definitions.resize( qMax( count, 0 ) );
	QModelIndex shared = nif->getIndex( shape, "Segment Data" );
	QModelIndex perData = nif->getIndex( shared, "Per Segment Data" );
	const QVector<int> starts = riggingSegmentStarts( nif, shape );
	auto readEntry = [&]( int row ) {
		RigSegmentSharedEntry entry;
		if ( !perData.isValid() || row < 0 || row >= nif->rowCount( perData ) ) return entry;
		QModelIndex data = nif->getIndex( perData, row );
		entry.userIndex = nif->get<quint32>( data, "User Index" );
		entry.boneId = nif->get<quint32>( data, "Bone ID" );
		QModelIndex cuts = nif->getIndex( data, "Cut Offsets" );
		if ( cuts.isValid() )
			for ( int i = 0; i < nif->rowCount( cuts ); i++ )
				entry.cutOffsets.append( nif->get<float>( nif->getIndex( cuts, i ) ) );
		return entry;
	};
	QModelIndex segments = nif->getIndex( shape, "Segment" );
	for ( int segment = 0; segment < definitions.size() && segment < nif->rowCount( segments ); segment++ ) {
		QModelIndex row = nif->getIndex( segments, segment );
		const int base = segment < starts.size() ? starts.at( segment ) : -1;
		definitions[segment].parent = readEntry( base );
		QModelIndex children = nif->getIndex( row, "Sub Segment" );
		for ( int child = 0; child < nif->rowCount( children ); child++ )
			definitions[segment].children.append(
				readEntry( base < 0 ? -1 : base + 1 + child ) );
	}
	return definitions;
}

static void riggingReadTriangleMembership( const NifModel * nif, const QModelIndex & shape,
	QVector<int> & segmentOf, QVector<int> & subsegmentOf )
{
	const int triangles = nif->rowCount( nif->getIndex( shape, "Triangles" ) );
	segmentOf.fill( 0, triangles );
	subsegmentOf.fill( -1, triangles );
	for ( const RigSegmentRange & range : riggingReadSegmentRanges( nif, shape ) ) {
		const int first = qBound( 0, range.startTriangle, triangles );
		const int last = qBound( first, first + range.triangleCount, triangles );
		for ( int triangle = first; triangle < last; triangle++ ) {
			segmentOf[triangle] = range.segment;
			if ( range.subsegment >= 0 ) subsegmentOf[triangle] = range.subsegment;
		}
	}
}

//! Reorder triangles into contiguous segment/subsegment ranges and rebuild every
//! dependent FO4 range/shared-data array. Each triangle has one exclusive owner.
static bool riggingWriteSegmentLayout( NifModel * nif, const QModelIndex & shape,
	const QVector<RigSegmentDefinition> & definitions, const QVector<int> & segmentOf,
	const QVector<int> & subsegmentOf, QString & error )
{
	if ( !nif->blockInherits( shape, "BSSubIndexTriShape" ) || definitions.isEmpty() ) {
		error = Spell::tr( "Segment editing requires a BSSubIndexTriShape with Segment 0." );
		return false;
	}
	QModelIndex trianglesIndex = nif->getIndex( shape, "Triangles" );
	QVector<Triangle> original;
	for ( int i = 0; i < nif->rowCount( trianglesIndex ); i++ )
		original.append( nif->get<Triangle>( nif->getIndex( trianglesIndex, i ) ) );
	if ( segmentOf.size() != original.size() || subsegmentOf.size() != original.size() ) {
		error = Spell::tr( "Triangle membership no longer matches the shape topology." );
		return false;
	}
	QVector<QVector<QVector<int>>> groups( definitions.size() );
	for ( int segment = 0; segment < definitions.size(); segment++ )
		groups[segment].resize( definitions.at( segment ).children.size() + 1 ); // 0 = parent-only
	for ( int triangle = 0; triangle < original.size(); triangle++ ) {
		int segment = qBound( 0, segmentOf.at( triangle ), definitions.size() - 1 );
		int child = subsegmentOf.at( triangle );
		if ( child < 0 || child >= definitions.at( segment ).children.size() ) child = -1;
		groups[segment][child + 1].append( triangle );
	}
	QVector<Triangle> ordered;
	ordered.reserve( original.size() );
	struct Range { int start = 0; int count = 0; QVector<QPair<int,int>> children; };
	QVector<Range> ranges( definitions.size() );
	for ( int segment = 0; segment < definitions.size(); segment++ ) {
		ranges[segment].start = ordered.size();
		for ( int childGroup = 0; childGroup < groups[segment].size(); childGroup++ ) {
			const int start = ordered.size();
			for ( int oldTriangle : groups[segment][childGroup] ) ordered.append( original.at( oldTriangle ) );
			if ( childGroup > 0 ) ranges[segment].children.append(
				qMakePair( start, ordered.size() - start ) );
		}
		ranges[segment].count = ordered.size() - ranges[segment].start;
	}
	const int total = std::accumulate( definitions.cbegin(), definitions.cend(),
		definitions.size(), []( int sum, const RigSegmentDefinition & d ) { return sum + d.children.size(); } );
	nif->set<quint32>( shape, "Num Segments", quint32( definitions.size() ) );
	nif->set<quint32>( shape, "Total Segments", quint32( total ) );
	nif->set<quint32>( shape, "Num Primitives", quint32( ordered.size() ) );
	nif->updateArraySize( shape, "Segment" );
	QModelIndex segments = nif->getIndex( shape, "Segment" );
	/* Parent Array Index is the PARENT's shared row, which is what every vanilla
	 * file carries: 0xFFFFFFFF on a top-level segment because it has no parent,
	 * and the segment's own row on each of its subsegments. This used to be the
	 * entry's OWN row on both, self-consistent with a reader that has since been
	 * moved onto Segment Starts.
	 */
	quint32 sharedIndex = 0;
	for ( int segment = 0; segment < definitions.size(); segment++ ) {
		QModelIndex row = nif->getIndex( segments, segment );
		const quint32 segmentRow = sharedIndex++;
		nif->set<quint32>( row, "Start Index", quint32( ranges.at( segment ).start * 3 ) );
		nif->set<quint32>( row, "Num Primitives", quint32( ranges.at( segment ).count ) );
		nif->set<quint32>( row, "Parent Array Index", std::numeric_limits<quint32>::max() );
		nif->set<quint32>( row, "Num Sub Segments", quint32( definitions.at( segment ).children.size() ) );
		nif->updateArraySize( row, "Sub Segment" );
		QModelIndex children = nif->getIndex( row, "Sub Segment" );
		for ( int child = 0; child < definitions.at( segment ).children.size(); child++ ) {
			QModelIndex sub = nif->getIndex( children, child );
			nif->set<quint32>( sub, "Start Index", quint32( ranges.at( segment ).children.at( child ).first * 3 ) );
			nif->set<quint32>( sub, "Num Primitives", quint32( ranges.at( segment ).children.at( child ).second ) );
			nif->set<quint32>( sub, "Parent Array Index", segmentRow );
			sharedIndex++;
		}
	}
	nif->setArray<Triangle>( shape, "Triangles", ordered );
	if ( total > definitions.size() ) {
		QModelIndex shared = nif->getIndex( shape, "Segment Data" );
		if ( !shared.isValid() ) {
			error = Spell::tr( "NifModel did not expose Segment Data after enabling subsegments." );
			return false;
		}
		nif->set<quint32>( shared, "Num Segments", quint32( definitions.size() ) );
		nif->set<quint32>( shared, "Total Segments", quint32( total ) );
		nif->updateArraySize( shared, "Segment Starts" );
		nif->updateArraySize( shared, "Per Segment Data" );
		QModelIndex starts = nif->getIndex( shared, "Segment Starts" );
		QModelIndex data = nif->getIndex( shared, "Per Segment Data" );
		int out = 0;
		auto writeEntry = [&]( const RigSegmentSharedEntry & entry ) {
			QModelIndex row = nif->getIndex( data, out++ );
			nif->set<quint32>( row, "User Index", entry.userIndex );
			nif->set<quint32>( row, "Bone ID", entry.boneId );
			nif->set<quint32>( row, "Num Cut Offsets", quint32( qMin( entry.cutOffsets.size(), 8 ) ) );
			nif->updateArraySize( row, "Cut Offsets" );
			for ( int i = 0; i < qMin( entry.cutOffsets.size(), 8 ); i++ )
				nif->set<float>( nif->getIndex( nif->getIndex( row, "Cut Offsets" ), i ), entry.cutOffsets.at( i ) );
		};
		for ( int segment = 0; segment < definitions.size(); segment++ ) {
			nif->set<quint32>( nif->getIndex( starts, segment ), quint32( out ) );
			RigSegmentSharedEntry parent = definitions.at( segment ).parent;
			// The leading shared entry is the top-level segment marker. With no
			// bone hash its User Index must track the current Segment array index,
			// including after a segment before it was deleted.
			if ( parent.boneId == std::numeric_limits<quint32>::max() )
				parent.userIndex = quint32( segment );
			writeEntry( parent );
			for ( const RigSegmentSharedEntry & child : definitions.at( segment ).children ) writeEntry( child );
		}
	}
	return true;
}

//! Read an FO4 BSTriShape's geometry + skin via NifModel (handles half-float packing).
static RigShape riggingReadShape( const NifModel * nif, const QModelIndex & shape )
{
	RigShape s;
	s.bones = riggingBoneNames( nif, shape );

	QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
	if ( !iVD.isValid() || !nif->isArray( iVD ) )
		return s;                                      // not an FO4 BSTriShape layout

	int nv = nif->rowCount( iVD );
	s.pos.reserve( nv );
	s.skin.reserve( nv );
	for ( int i = 0; i < nv; i++ ) {
		QModelIndex iVertex = nif->getIndex( iVD, i );
		Vector3 position = nif->get<Vector3>( iVertex, "Vertex" );
		for ( int axis = 0; axis < 3; axis++ )
			if ( !std::isfinite( position[axis] ) )
				return s;
		s.pos << position;

		QVector<QPair<QString, float>> infl;
		QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
		QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
		if ( iW.isValid() && iI.isValid() ) {
			int nw = qMin( nif->rowCount( iW ), nif->rowCount( iI ) );
			for ( int j = 0; j < nw; j++ ) {
				float w = nif->get<float>( nif->getIndex( iW, j ) );
				int bi = nif->get<quint8>( nif->getIndex( iI, j ) );
				if ( w > 0.0001f && bi >= 0 && bi < s.bones.size() )
					infl << qMakePair( s.bones.at( bi ), w );
			}
		}
		s.skin << infl;
	}

	QModelIndex iT = nif->getIndex( shape, "Triangles" );
	if ( iT.isValid() )
		for ( int t = 0; t < nif->rowCount( iT ); t++ ) {
			Triangle triangle = nif->get<Triangle>( nif->getIndex( iT, t ) );
			if ( triangle.v1() >= nv || triangle.v2() >= nv || triangle.v3() >= nv )
				return s;
			s.tris << triangle;
		}

	s.valid = ( nv > 0 && !s.tris.isEmpty() );
	return s;
}

//! Closest point on triangle abc to p, with barycentric coords (Ericson).
static Vector3 riggingClosestOnTri( const Vector3 & p, const Vector3 & a, const Vector3 & b, const Vector3 & c, float bary[3] )
{
	Vector3 ab = b - a, ac = c - a, ap = p - a;
	if ( Vector3::crossproduct( ab, ac ).squaredLength() <= 1.0e-20f ) {
		float da = ( p - a ).squaredLength(), db = ( p - b ).squaredLength();
		float dc = ( p - c ).squaredLength();
		if ( da <= db && da <= dc ) { bary[0] = 1; bary[1] = 0; bary[2] = 0; return a; }
		if ( db <= dc ) { bary[0] = 0; bary[1] = 1; bary[2] = 0; return b; }
		bary[0] = 0; bary[1] = 0; bary[2] = 1; return c;
	}
	float d1 = Vector3::dotproduct( ab, ap ), d2 = Vector3::dotproduct( ac, ap );
	if ( d1 <= 0 && d2 <= 0 ) { bary[0] = 1; bary[1] = 0; bary[2] = 0; return a; }
	Vector3 bp = p - b; float d3 = Vector3::dotproduct( ab, bp ), d4 = Vector3::dotproduct( ac, bp );
	if ( d3 >= 0 && d4 <= d3 ) { bary[0] = 0; bary[1] = 1; bary[2] = 0; return b; }
	float vc = d1 * d4 - d3 * d2;
	if ( vc <= 0 && d1 >= 0 && d3 <= 0 ) { float v = d1 / ( d1 - d3 ); bary[0] = 1 - v; bary[1] = v; bary[2] = 0; return a + ab * v; }
	Vector3 cp = p - c; float d5 = Vector3::dotproduct( ab, cp ), d6 = Vector3::dotproduct( ac, cp );
	if ( d6 >= 0 && d5 <= d6 ) { bary[0] = 0; bary[1] = 0; bary[2] = 1; return c; }
	float vb = d5 * d2 - d1 * d6;
	if ( vb <= 0 && d2 >= 0 && d6 <= 0 ) { float w = d2 / ( d2 - d6 ); bary[0] = 1 - w; bary[1] = 0; bary[2] = w; return a + ac * w; }
	float va = d3 * d6 - d5 * d4;
	if ( va <= 0 && ( d4 - d3 ) >= 0 && ( d5 - d6 ) >= 0 ) { float w = ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) ); bary[0] = 0; bary[1] = 1 - w; bary[2] = w; return b + ( c - b ) * w; }
	float den = 1.0f / ( va + vb + vc ), v = vb * den, w = vc * den;
	bary[0] = 1 - v - w; bary[1] = v; bary[2] = w; return a + ab * v + ac * w;
}

//! Transfer donor skin onto target positions: per target vertex, closest point on the
//! nearest donor triangle, barycentric-blend the 3 donor verts' weights, top-N + normalize.
//! Mapping mode and max influences come from the persisted Rigging settings
//! (the workspace panel exposes them): mode 0 = closest face (barycentric),
//! mode 1 = nearest vertex (verbatim weights — for identical topology).
static QVector<QVector<QPair<QString, float>>> riggingTransfer( const RigShape & donor,
	const QVector<Vector3> & targetPos, QVector<float> * outSnap = nullptr,
	const std::function<bool( int, int )> & progress = {}, bool * outCancelled = nullptr )
{
	QSettings transferSettings;
	const int mappingMode = transferSettings.value( "Rigging/MappingMode", 0 ).toInt();
	const int maxInfluences = std::clamp(
		transferSettings.value( "Rigging/MaxInfluences", 4 ).toInt(), 1, 4 );
	if ( outCancelled )
		*outCancelled = false;
	QVector<QVector<int>> incident( donor.pos.size() );
	for ( int t = 0; t < donor.tris.size(); t++ ) {
		const Triangle & tr = donor.tris[t];
		incident[tr.v1()] << t; incident[tr.v2()] << t; incident[tr.v3()] << t;
	}

	QVector<QVector<QPair<QString, float>>> out;
	out.reserve( targetPos.size() );
	for ( int targetVertex = 0; targetVertex < targetPos.size(); targetVertex++ ) {
		if ( progress && ( targetVertex % 16 ) == 0
			&& !progress( targetVertex, targetPos.size() ) ) {
			if ( outCancelled )
				*outCancelled = true;
			return {};
		}
		const Vector3 & p = targetPos.at( targetVertex );
		int nv = 0; float best = 1e30f;
		for ( int i = 0; i < donor.pos.size(); i++ ) {
			float d = ( donor.pos[i] - p ).squaredLength();
			if ( d < best ) { best = d; nv = i; }
		}

		float bb = 1e30f, bbary[3] = { 1, 0, 0 };
		// nearest-vertex mode skips the face refinement and lands in the
		// verbatim nearest-vertex branch below
		int bt = ( mappingMode == 0 && !incident[nv].isEmpty() ) ? incident[nv].first() : -1;
		if ( mappingMode == 0 ) {
			for ( int t : incident[nv] ) {
				const Triangle & tr = donor.tris[t];
				float bary[3];
				Vector3 cpt = riggingClosestOnTri( p, donor.pos[tr.v1()], donor.pos[tr.v2()], donor.pos[tr.v3()], bary );
				float d = ( cpt - p ).squaredLength();
				if ( d < bb ) { bb = d; bt = t; bbary[0] = bary[0]; bbary[1] = bary[1]; bbary[2] = bary[2]; }
			}
		}

		std::map<QString, float> acc;
		if ( bt >= 0 ) {
			const Triangle & tr = donor.tris[bt];
			quint16 tv[3] = { tr.v1(), tr.v2(), tr.v3() };
			for ( int s = 0; s < 3; s++ )
				for ( const auto & pr : donor.skin[tv[s]] )
					acc[pr.first] += bbary[s] * pr.second;
		} else {
			// A valid but isolated donor vertex has no incident face. Preserve a
			// normalized result by falling back to that nearest vertex's skin.
			bb = best;
			for ( const auto & pr : donor.skin[nv] )
				acc[pr.first] += pr.second;
		}

		QVector<QPair<QString, float>> v;
		for ( const auto & kv : acc ) v << qMakePair( kv.first, kv.second );
		std::sort( v.begin(), v.end(), []( const QPair<QString, float> & a, const QPair<QString, float> & b ) { return a.second > b.second; } );
		if ( v.size() > maxInfluences ) v.resize( maxInfluences );
		float sum = 0; for ( const auto & pr : v ) sum += pr.second;
		if ( sum > 0 ) for ( auto & pr : v ) pr.second /= sum;
		out << v;
		if ( outSnap ) *outSnap << std::sqrt( bb );
	}
	if ( progress )
		progress( targetPos.size(), targetPos.size() );
	return out;
}

//! Run the expensive surface mapping with responsive application-modal progress.
//! Progress is immediate so cancellation remains available even for medium meshes;
//! the dialog closes automatically when the callback reaches the final vertex.
static QVector<QVector<QPair<QString, float>>> riggingTransferWithProgress( const RigShape & donor,
	const QVector<Vector3> & targetPos, const QString & title, QVector<float> * outSnap,
	bool * cancelled )
{
	QProgressDialog dialog( Spell::tr( "Mapping target vertices to the donor surface..." ),
		Spell::tr( "Cancel" ), 0, targetPos.size() );
	dialog.setWindowTitle( title );
	dialog.setWindowModality( Qt::ApplicationModal );
	dialog.setMinimumDuration( 0 );
	dialog.setAutoClose( true );
	dialog.setAutoReset( false );

	auto update = [&]( int vertex, int total ) {
		dialog.setLabelText( Spell::tr( "Mapping target vertex %1 of %2..." ).arg( vertex ).arg( total ) );
		dialog.setValue( vertex );
		QCoreApplication::processEvents( QEventLoop::AllEvents, 20 );
		return !dialog.wasCanceled();
	};
	return riggingTransfer( donor, targetPos, outSnap, update, cancelled );
}

struct RiggingSnapStats
{
	float median = 0.0f;
	float percentile95 = 0.0f;
	float maximum = 0.0f;
	float donorSpan = 0.0f;
};

//! Summarize closest-surface distances relative to the donor's bounding-box diagonal.
//! The relative measure remains meaningful across NIFs authored at different scales.
static RiggingSnapStats riggingSnapStats( const RigShape & donor, const QVector<float> & distances )
{
	RiggingSnapStats stats;
	if ( donor.pos.isEmpty() || distances.isEmpty() )
		return stats;

	Vector3 low = donor.pos.first(), high = donor.pos.first();
	for ( const Vector3 & position : donor.pos ) {
		for ( int axis = 0; axis < 3; axis++ ) {
			low[axis] = qMin( low[axis], position[axis] );
			high[axis] = qMax( high[axis], position[axis] );
		}
	}
	stats.donorSpan = ( high - low ).length();

	QVector<float> sorted = distances;
	std::sort( sorted.begin(), sorted.end() );
	stats.median = sorted.at( sorted.size() / 2 );
	stats.percentile95 = sorted.at( qBound( 0,
		int( std::ceil( 0.95 * double( sorted.size() - 1 ) ) ), sorted.size() - 1 ) );
	stats.maximum = sorted.last();
	return stats;
}

//! 0 = close, 1 = caution, 2 = poor. Thresholds are intentionally relative:
//! a few isolated vertices may be farther away without condemning an otherwise close mesh.
static int riggingSnapQuality( const RiggingSnapStats & stats )
{
	if ( stats.donorSpan <= std::numeric_limits<float>::epsilon() )
		return 2;
	float p95 = stats.percentile95 / stats.donorSpan;
	float maximum = stats.maximum / stats.donorSpan;
	if ( p95 <= 0.01f && maximum <= 0.05f )
		return 0;
	if ( p95 <= 0.03f && maximum <= 0.15f )
		return 1;
	return 2;
}

static QString riggingSnapSummary( const RiggingSnapStats & stats )
{
	float scale = stats.donorSpan > std::numeric_limits<float>::epsilon()
		? 100.0f / stats.donorSpan : 0.0f;
	QString quality = riggingSnapQuality( stats ) == 0 ? Spell::tr( "Close" )
		: ( riggingSnapQuality( stats ) == 1 ? Spell::tr( "Caution" ) : Spell::tr( "Poor" ) );
	return Spell::tr( "Surface snap: median %1 (%2%), 95th %3 (%4%), max %5 (%6%) of donor span\n"
		"Geometry match: %7" )
		.arg( stats.median, 0, 'g', 4 ).arg( stats.median * scale, 0, 'g', 3 )
		.arg( stats.percentile95, 0, 'g', 4 ).arg( stats.percentile95 * scale, 0, 'g', 3 )
		.arg( stats.maximum, 0, 'g', 4 ).arg( stats.maximum * scale, 0, 'g', 3 )
		.arg( quality );
}

// ---------------------------------------------------------------------------

//! List the bones a skinned shape is bound to.
class spRiggingListBones final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "List Skin Bones" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool constant() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return riggingIsTriShape( nif, index );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QStringList bones = riggingBoneNames( nif, index );
		if ( bones.isEmpty() ) {
			QMessageBox::information( nullptr, Spell::tr( "Skin Bones" ),
				Spell::tr( "This shape has no skin bones (no NiSkinInstance / BSSkin::Instance)." ) );
		} else {
			QStringList lines;
			for ( int i = 0; i < bones.size(); i++ )
				lines << QString( "%1: %2" ).arg( i ).arg( bones.at( i ).isEmpty() ? Spell::tr( "<unnamed>" ) : bones.at( i ) );
			QMessageBox::information( nullptr, Spell::tr( "Skin Bones" ),
				Spell::tr( "%1 skin bones:\n\n" ).arg( bones.size() ) + lines.join( QStringLiteral( "\n" ) ) );
		}
		return index;
	}
};

REGISTER_SPELL( spRiggingListBones )

//! Compare this shape's bones against a donor shape in another NIF.
//! The pre-transfer preview: what would be added / already matches / is unused.
class spRiggingCompareBones final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Compare Bones with Donor..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool constant() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return riggingIsTriShape( nif, index );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		const QStringList targetList = riggingBoneNames( nif, index );

		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;

		NifModel donor;
		if ( !donor.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}

		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donor, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}

		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;

		const QStringList donorList = riggingBoneNames( &donor, donor.getBlockIndex( donorShape ) );

		QSet<QString> target( targetList.begin(), targetList.end() );
		QSet<QString> src( donorList.begin(), donorList.end() );
		target.remove( QString() );
		src.remove( QString() );

		QStringList shared, donorOnly, targetOnly;
		for ( const QString & b : src ) ( target.contains( b ) ? shared : donorOnly ) << b;
		for ( const QString & b : target ) if ( !src.contains( b ) ) targetOnly << b;
		shared.sort(); donorOnly.sort(); targetOnly.sort();

		auto section = [](const QString & head, const QStringList & l) {
			return QString( "%1 (%2):\n%3\n" ).arg( head ).arg( l.size() )
				.arg( l.isEmpty() ? QStringLiteral( "  —" ) : QStringLiteral( "  " ) + l.join( QStringLiteral( "\n  " ) ) );
		};

		QString msg = section( Spell::tr( "Shared" ), shared )
			+ QStringLiteral( "\n" ) + section( Spell::tr( "Donor only (would be added on transfer)" ), donorOnly )
			+ QStringLiteral( "\n" ) + section( Spell::tr( "Target only (unused by donor)" ), targetOnly );

		QMessageBox box( QMessageBox::Information, name(),
			Spell::tr( "Target %1 bones vs donor %2 bones." ).arg( target.size() ).arg( src.size() ) );
		box.setDetailedText( msg );
		box.exec();
		return index;
	}
};

REGISTER_SPELL( spRiggingCompareBones )

//! Compute (but do NOT write) a bone-weight transfer from a donor shape and report
//! statistics. Read-only dry run of the transfer core before the write path lands.
class spRiggingPreviewTransfer final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Preview Transfer from Donor..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool constant() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsTriShape( nif, index ) && nif->getIndex( index, "Vertex Data" ).isValid();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		RigShape target = riggingReadShape( nif, index );
		if ( target.pos.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Target is not a readable FO4 BSTriShape." ) );
			return index;
		}

		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;

		NifModel donorNif;
		if ( !donorNif.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		if ( donorNif.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor and target use different BS versions." ) );
			return index;
		}

		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donorNif, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}
		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;

		RigShape donor = riggingReadShape( &donorNif, donorNif.getBlockIndex( donorShape ) );
		if ( !donor.valid ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor shape is not a readable FO4 BSTriShape." ) );
			return index;
		}
		Transform targetSpace, donorSpace;
		int targetRoot = nif->getLink( riggingSkinInstance( nif, index ), "Skeleton Root" );
		int donorRoot = donorNif.getLink( riggingSkinInstance( &donorNif, donorNif.getBlockIndex( donorShape ) ), "Skeleton Root" );
		if ( !riggingNodeWorld( nif, nif->getBlockNumber( index ), targetRoot, targetSpace )
			|| !riggingNodeWorld( &donorNif, donorShape, donorRoot, donorSpace )
			|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Donor and target shapes are not in the same skeleton-root-relative space. "
					"Transfer was not run." ) );
			return index;
		}

		QVector<float> snap;
		bool cancelled = false;
		auto result = riggingTransferWithProgress( donor, target.pos, name(), &snap, &cancelled );
		if ( cancelled ) {
			QMessageBox::information( nullptr, name(),
				Spell::tr( "Transfer preview cancelled. Nothing was changed." ) );
			return index;
		}

		// stats
		QSet<QString> usedBones;
		int histo[5] = { 0, 0, 0, 0, 0 };
		for ( const auto & v : result ) {
			histo[qMin( v.size(), 4 )]++;
			for ( const auto & pr : v ) usedBones << pr.first;
		}
		RiggingSnapStats snapStats = riggingSnapStats( donor, snap );

		QString msg = Spell::tr( "Target vertices: %1\nDonor: %2 verts, %3 tris, %4 bones\n\n"
			"Bones used by transfer: %5\nInfluences/vertex: 1→%6  2→%7  3→%8  4→%9\n"
			"%10\n\n(Preview only — nothing written.)" )
			.arg( target.pos.size() ).arg( donor.pos.size() ).arg( donor.tris.size() ).arg( donor.bones.size() )
			.arg( usedBones.size() )
			.arg( histo[1] ).arg( histo[2] ).arg( histo[3] ).arg( histo[4] )
			.arg( riggingSnapSummary( snapStats ) );
		QMessageBox::information( nullptr, name(), msg );
		return index;
	}
};

REGISTER_SPELL( spRiggingPreviewTransfer )

//! Transfer weights from a donor onto the target, writing into the target's EXISTING
//! bone slots. Influences to bones the target lacks are dropped + renormalized (run
//! "Compare Bones with Donor" first). No structural change — only per-vertex Bone
//! Weights/Indices are rewritten, so it's undoable and safe. Full bone-adding transfer
//! (new bone nodes + BSSkin::BoneData) is a separate, later action.
class spRiggingTransferWeights final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Transfer Weights (existing bones)..." ); }
	/* Step 4 of the Rigging Manager's numbered workflow. The dock is still
	 * the guided path, but hiding these from the menu went too far: the
	 * concern was only that a flat list makes the ORDER invisible, and
	 * label() fixes exactly that while name() stays the id, so castSpell
	 * and any script keep working.
	 */
	QString label() const override { return Spell::tr( "4. Transfer Weights (existing bones)..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index ) && nif->getIndex( index, "Vertex Data" ).isValid();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		RigShape target = riggingReadShape( nif, index );
		if ( target.pos.isEmpty() || target.bones.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Target is not a readable skinned FO4 BSTriShape." ) );
			return index;
		}
		QMap<QString, int> boneIndex;
		for ( int i = 0; i < target.bones.size(); i++ ) {
			if ( !target.bones.at( i ).isEmpty() ) {
				if ( boneIndex.contains( target.bones.at( i ) ) ) {
					QMessageBox::warning( nullptr, name(),
						Spell::tr( "Target has duplicate skin-bone name '%1'." ).arg( target.bones.at( i ) ) );
					return index;
				}
				boneIndex.insert( target.bones.at( i ), i );
			}
		}
		if ( target.bones.size() > 256 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Target exceeds the uint8 limit of 256 skin bones." ) );
			return index;
		}

		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;
		NifModel donorNif;
		if ( !donorNif.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		if ( donorNif.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor and target use different BS versions." ) );
			return index;
		}
		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donorNif, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}
		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;
		RigShape donor = riggingReadShape( &donorNif, donorNif.getBlockIndex( donorShape ) );
		if ( !donor.valid ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor shape is not a readable FO4 BSTriShape." ) );
			return index;
		}
		Transform targetSpace, donorSpace;
		int targetRoot = nif->getLink( riggingSkinInstance( nif, index ), "Skeleton Root" );
		int donorRoot = donorNif.getLink( riggingSkinInstance( &donorNif, donorNif.getBlockIndex( donorShape ) ), "Skeleton Root" );
		if ( !riggingNodeWorld( nif, nif->getBlockNumber( index ), targetRoot, targetSpace )
			|| !riggingNodeWorld( &donorNif, donorShape, donorRoot, donorSpace )
			|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Donor and target shapes are not in the same skeleton-root-relative space. "
					"Weights were not changed." ) );
			return index;
		}

		QVector<QVector<QPair<QString, float>>> result;
		if ( riggingWorkflow.active
			&& riggingWorkflow.preparedWeights.size() == target.pos.size() ) {
			result = riggingWorkflow.preparedWeights;
		} else {
			bool cancelled = false;
			result = riggingTransferWithProgress( donor, target.pos, name(), nullptr, &cancelled );
			if ( cancelled ) {
				if ( !riggingWorkflow.active )
					QMessageBox::information( nullptr, name(),
						Spell::tr( "Weight transfer cancelled. Nothing was changed." ) );
				return index;
			}
		}

		QModelIndex iVD = nif->getIndex( index, "Vertex Data" );
		int nv = qMin<int>( nif->rowCount( iVD ), result.size() );
		for ( int i = 0; i < nv; i++ ) {
			QModelIndex iVertex = nif->getIndex( iVD, i );
			QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
			QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
			if ( !iW.isValid() || !iI.isValid()
				|| nif->rowCount( iW ) != 4 || nif->rowCount( iI ) != 4 ) {
				QMessageBox::warning( nullptr, name(),
					Spell::tr( "Target vertex %1 does not have exactly four skin slots." ).arg( i ) );
				return index;
			}
		}
		int droppedVerts = 0;
		bool boundsUpdated = false;
		bool changed = nifSnapshotOp( nif, Spell::tr( "Transfer weights onto %1 vertices" ).arg( nv ), [&]() {
			bool previousHold = nif->holdUpdates( true );
			for ( int i = 0; i < nv; i++ ) {
				QModelIndex iVertex = nif->getIndex( iVD, i );
				QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
				QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );

				QVector<QPair<int, float>> keep;
				for ( const auto & pr : result.at( i ) ) {
					auto it = boneIndex.constFind( pr.first );
					if ( it != boneIndex.constEnd() )
						keep << qMakePair( it.value(), pr.second );
				}
				float sum = 0; for ( const auto & pr : keep ) sum += pr.second;
				if ( sum <= 0 ) { droppedVerts++; continue; }
				for ( auto & pr : keep ) pr.second /= sum;

				for ( int j = 0; j < 4; j++ ) {
					float w = ( j < keep.size() ) ? keep.at( j ).second : 0.0f;
					int bi = ( j < keep.size() ) ? keep.at( j ).first : 0;
					nif->set<float>( nif->getIndex( iW, j ), w );
					nif->set<quint8>( nif->getIndex( iI, j ), quint8( bi ) );
				}
			}
			boundsUpdated = spUpdateBounds::calculateBoneBounds( nif, QPersistentModelIndex( index ) );
			nif->holdUpdates( previousHold );
		} );
		if ( !changed ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not create an undo snapshot for weight transfer." ) );
			return index;
		}

		QString warn;
		if ( droppedVerts )
			warn = Spell::tr( "\n\n%1 vertices had no matching target bone and were left unchanged "
				"(donor uses bones the target lacks — see \"Compare Bones with Donor\")." ).arg( droppedVerts );
		if ( !boundsUpdated )
			warn += Spell::tr( "\n\nBone bounds could not be recalculated; run Mesh > Update Bounds manually." );
		riggingWorkflowStepSucceeded();
		if ( !riggingWorkflow.active )
			QMessageBox::information( nullptr, name(),
				Spell::tr( "Transferred weights onto %1 vertices from donor \"%2\"." )
					.arg( nv ).arg( riggingDonorDisplayName( fileName ) ) + warn );
		return index;
	}
};

REGISTER_SPELL( spRiggingTransferWeights )

//! Largest component-wise difference between two skin-to-bone transforms.
static float riggingTransformDelta( const Transform & a, const Transform & b )
{
	if ( !std::isfinite( a.scale ) || !std::isfinite( b.scale ) )
		return std::numeric_limits<float>::infinity();
	float d = std::fabs( a.scale - b.scale );
	for ( int i = 0; i < 3; i++ ) {
		if ( !std::isfinite( a.translation[i] ) || !std::isfinite( b.translation[i] ) )
			return std::numeric_limits<float>::infinity();
		d = qMax( d, std::fabs( a.translation[i] - b.translation[i] ) );
		for ( int j = 0; j < 3; j++ ) {
			if ( !std::isfinite( a.rotation( i, j ) ) || !std::isfinite( b.rotation( i, j ) ) )
				return std::numeric_limits<float>::infinity();
			d = qMax( d, std::fabs( a.rotation( i, j ) - b.rotation( i, j ) ) );
		}
	}
	return d;
}

//! Scene-graph parent through a NiNode Children array (not merely any Ref).
static int riggingSceneParent( const NifModel * nif, int block )
{
	int found = -1;
	for ( int parent = 0; parent < nif->getBlockCount(); parent++ ) {
		QModelIndex iParent = nif->getBlockIndex( parent );
		if ( !nif->blockInherits( iParent, "NiNode" )
			|| !nif->getLinkArray( iParent, "Children" ).contains( block ) )
			continue;
		if ( found >= 0 )
			return -2; // multiple scene parents are ambiguous
		found = parent;
	}
	return found;
}

//! Collect only NiNode descendants reached through scene Children links.
static void riggingCollectNodeTree( const NifModel * nif, int block, QSet<int> & out )
{
	if ( !nif->isValidBlockNumber( block ) || out.contains( block ) )
		return;
	QModelIndex iNode = nif->getBlockIndex( block );
	if ( !nif->blockInherits( iNode, "NiNode" ) )
		return;
	out << block;
	for ( int child : nif->getLinkArray( iNode, "Children" ) )
		riggingCollectNodeTree( nif, child, out );
}

//! Node transform accumulated from a declared skeleton root to a descendant.
static bool riggingNodeWorld( const NifModel * nif, int node, int root, Transform & world )
{
	QVector<int> chain;
	QSet<int> seen;
	int current = node;
	while ( nif->isValidBlockNumber( current ) && !seen.contains( current ) ) {
		seen << current;
		if ( !nif->blockInherits( nif->getBlockIndex( current ), "NiAVObject" ) )
			return false;
		chain << current;
		if ( current == root )
			break;
		current = riggingSceneParent( nif, current );
	}
	if ( chain.isEmpty() || chain.last() != root )
		return false;

	world = Transform();
	// Exclude the root's own local transform: compare skeleton-root-relative poses.
	for ( int i = chain.size() - 2; i >= 0; i-- )
		world = world * Transform( nif, nif->getBlockIndex( chain[i] ) );
	return true;
}

//! Full authored transform from model space to a scene node. Unlike
//! riggingNodeWorld(), this includes the top-level node and is used only to
//! place copied donor preview geometry over the rendered target shape.
static bool riggingNodeAbsoluteWorld( const NifModel * nif, int node, Transform & world )
{
	QVector<int> chain;
	QSet<int> seen;
	int current = node;
	while ( nif->isValidBlockNumber( current ) && !seen.contains( current ) ) {
		seen << current;
		if ( !nif->blockInherits( nif->getBlockIndex( current ), "NiAVObject" ) )
			return false;
		chain << current;
		int parent = riggingSceneParent( nif, current );
		if ( parent == -2 )
			return false;
		current = parent;
	}
	if ( chain.isEmpty() )
		return false;
	world = Transform();
	for ( int i = chain.size() - 1; i >= 0; i-- )
		world = world * Transform( nif, nif->getBlockIndex( chain[i] ) );
	return true;
}

//! Import only the donor NiNodes needed by its nonzero skin weights. This is a
//! deliberately minimal scene-graph merge: no branch serialization, controllers,
//! collision, extra data, sibling geometry, or unrelated descendants.
class spRiggingImportBoneNodes final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Import Donor Bone Nodes..." ); }
	/* Step 2 of the Rigging Manager's numbered workflow. The dock is still
	 * the guided path, but hiding these from the menu went too far: the
	 * concern was only that a flat list makes the ORDER invisible, and
	 * label() fixes exactly that while name() stays the id, so castSpell
	 * and any script keep working.
	 */
	QString label() const override { return Spell::tr( "2. Import Donor Bone Nodes..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index )
			&& nif->isNiBlock( riggingSkinInstance( nif, index ), "BSSkin::Instance" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;

		NifModel donor;
		if ( !donor.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		if ( donor.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor and target use different BS versions." ) );
			return index;
		}

		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donor, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}
		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;

		QModelIndex iDonorShape = donor.getBlockIndex( donorShape );
		QModelIndex iDonorSkin = riggingSkinInstance( &donor, iDonorShape );
		QModelIndex iDonorBones = donor.getIndex( iDonorSkin, "Bones" );
		QModelIndex iTargetSkin = riggingSkinInstance( nif, index );
		int donorRoot = donor.getLink( iDonorSkin, "Skeleton Root" );
		int targetRoot = nif->getLink( iTargetSkin, "Skeleton Root" );
		QSet<int> donorTree, targetTree;
		riggingCollectNodeTree( &donor, donorRoot, donorTree );
		riggingCollectNodeTree( nif, targetRoot, targetTree );
		if ( donorTree.isEmpty() || targetTree.isEmpty()
			|| !donor.blockInherits( donor.getBlockIndex( donorRoot ), "NiNode" )
			|| !nif->blockInherits( nif->getBlockIndex( targetRoot ), "NiNode" )
			|| !iDonorBones.isValid() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor or target has no readable NiNode skeleton root/tree." ) );
			return index;
		}

		int donorBoneRows = donor.rowCount( iDonorBones );
		if ( donor.get<quint32>( iDonorSkin, "Num Bones" ) != quint32( donorBoneRows )
			|| donorBoneRows > 256 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor Num Bones is inconsistent or exceeds 256." ) );
			return index;
		}

		// Preserve slot identity: duplicate names must not collapse before they are
		// diagnosed, and only slots with a positive representable weight are needed.
		QSet<int> usedSlots;
		QModelIndex iVD = donor.getIndex( iDonorShape, "Vertex Data" );
		for ( int v = 0; v < donor.rowCount( iVD ); v++ ) {
			QModelIndex iVertex = donor.getIndex( iVD, v );
			QModelIndex iW = donor.getIndex( iVertex, "Bone Weights" );
			QModelIndex iI = donor.getIndex( iVertex, "Bone Indices" );
			if ( !iW.isValid() || !iI.isValid() || donor.rowCount( iW ) != donor.rowCount( iI ) )
				continue;
			for ( int s = 0; s < donor.rowCount( iW ); s++ ) {
				float w = donor.get<float>( donor.getIndex( iW, s ) );
				int slot = donor.get<quint8>( donor.getIndex( iI, s ) );
				if ( std::isfinite( w ) && w > 0.0f && slot >= 0 && slot < donorBoneRows )
					usedSlots << slot;
			}
		}
		if ( usedSlots.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor shape has no positive skin weights." ) );
			return index;
		}

		QMap<QString, QVector<int>> targetByName;
		QMap<QString, QSet<QString>> targetByFoldedName;
		for ( int node : targetTree ) {
			QString nodeName = nif->get<QString>( nif->getBlockIndex( node ), "Name" );
			if ( nodeName.isEmpty() )
				continue;
			targetByName[nodeName] << node;
			targetByFoldedName[nodeName.toCaseFolded()] << nodeName;
		}

		QMap<int, int> sourceToTarget;
		sourceToTarget.insert( donorRoot, targetRoot ); // roots map by role, not name
		QSet<int> plannedSet;
		QVector<int> plan; // parent-before-child donor block numbers
		QMap<QString, int> requiredNames;
		QMap<QString, QString> requiredFoldedNames;
		QSet<QString> usedBoneNames;
		QSet<QString> targetBoundNames;
		for ( const QString & targetBone : riggingBoneNames( nif, index ) )
			if ( !targetBone.isEmpty() ) targetBoundNames << targetBone;
		int missingBindings = 0;
		QString preflightError;
		// see riggingAnchorAnyway: names the user has agreed to anchor to despite
		// a rest-pose difference, remembered across the steps of one pipeline

		QList<int> orderedSlots( usedSlots.begin(), usedSlots.end() );
		std::sort( orderedSlots.begin(), orderedSlots.end() );
		for ( int slot : orderedSlots ) {
			int sourceBone = donor.getLink( donor.getIndex( iDonorBones, slot ) );
			QModelIndex iSourceBone = donor.getBlockIndex( sourceBone );
			QString boneName = donor.get<QString>( iSourceBone, "Name" );
			if ( !donorTree.contains( sourceBone ) || !donor.blockInherits( iSourceBone, "NiNode" )
				|| boneName.isEmpty() ) {
				preflightError = Spell::tr( "Used donor bone slot %1 is invalid, unnamed, or outside Skeleton Root." ).arg( slot );
				break;
			}
			if ( usedBoneNames.contains( boneName ) ) {
				preflightError = Spell::tr( "Used donor bones contain duplicate name '%1'." ).arg( boneName );
				break;
			}
			usedBoneNames << boneName;
			QString foldedBoneName = boneName.toCaseFolded();
			if ( requiredFoldedNames.contains( foldedBoneName )
				&& requiredFoldedNames.value( foldedBoneName ) != boneName ) {
				preflightError = Spell::tr( "Used donor bones contain case-colliding names '%1' and '%2'." )
					.arg( requiredFoldedNames.value( foldedBoneName ), boneName );
				break;
			}
			requiredNames.insert( boneName, sourceBone );
			requiredFoldedNames.insert( foldedBoneName, boneName );
			if ( !targetBoundNames.contains( boneName ) )
				missingBindings++;

			QVector<int> upward;
			QSet<int> seen;
			int current = sourceBone;
			while ( !sourceToTarget.contains( current ) ) {
				if ( seen.contains( current ) ) {
					preflightError = Spell::tr( "Cycle detected in donor bone hierarchy at '%1'." ).arg( boneName );
					break;
				}
				seen << current;
				QModelIndex iSource = donor.getBlockIndex( current );
				if ( !donorTree.contains( current ) || donor.itemName( iSource ) != QStringLiteral( "NiNode" ) ) {
					preflightError = Spell::tr( "Bone path for '%1' contains an unsupported node subtype or leaves Skeleton Root." ).arg( boneName );
					break;
				}
				QString sourceName = donor.get<QString>( iSource, "Name" );
				if ( sourceName.isEmpty() ) {
					preflightError = Spell::tr( "Bone path for '%1' contains an unnamed node." ).arg( boneName );
					break;
				}

				const QVector<int> matches = targetByName.value( sourceName );
				if ( matches.size() > 1 ) {
					preflightError = Spell::tr( "Target skeleton contains multiple nodes named '%1'." ).arg( sourceName );
					break;
				}
				if ( matches.size() == 1 ) {
					Transform donorPose, targetPose;
					const bool posesRead = riggingNodeWorld( &donor, current, donorRoot, donorPose )
						&& riggingNodeWorld( nif, matches.first(), targetRoot, targetPose );
					if ( !posesRead ) {
						preflightError = Spell::tr( "Rest pose of '%1' could not be read on both sides." )
							.arg( sourceName );
						break;
					}
					/* A REST POSE THAT DIFFERS IS A QUESTION, NOT A DEAD END.
					 *
					 * Anchoring to an existing target node is already what happens
					 * when the poses agree — the walk stops there and the donor's
					 * bones hang off the node the target already has. When they
					 * disagree this refused the entire import, which is right as a
					 * default (the imported bones will follow the TARGET's pose, not
					 * the donor's, and on a shared ancestor like Chest that is a real
					 * difference) and useless as the only option: a headgear mesh
					 * whose Chest sits a millimetre from the head's could not be
					 * given face bones at all.
					 *
					 * So it says how far apart they are and lets the user decide.
					 * Anchoring to their own skeleton is usually exactly what they
					 * mean by "put the face bones on THIS mesh".
					 */
					const float delta = riggingTransformDelta( donorPose, targetPose );
					if ( delta > 0.001f && !riggingAnchorDespitePose( sourceName, delta ) ) {
						preflightError = Spell::tr( "Existing target node '%1' has an incompatible "
							"root-relative rest pose, %2 apart." )
							.arg( sourceName ).arg( QString::number( double( delta ), 'f', 4 ) );
						break;
					}
					sourceToTarget.insert( current, matches.first() );
					break;
				}
				QSet<QString> foldedMatches = targetByFoldedName.value( sourceName.toCaseFolded() );
				if ( !foldedMatches.isEmpty() ) {
					preflightError = Spell::tr( "Target contains a case-only name collision for '%1'." ).arg( sourceName );
					break;
				}

				Transform local( &donor, iSource );
				if ( !std::isfinite( local.scale ) || std::fabs( local.scale ) <= 1.0e-8f
					|| !std::isfinite( riggingTransformDelta( local, Transform() ) ) ) {
					preflightError = Spell::tr( "Donor node '%1' has an invalid transform." ).arg( sourceName );
					break;
				}
				upward << current;
				int parent = riggingSceneParent( &donor, current );
				if ( parent == -2 ) {
					preflightError = Spell::tr( "Donor node '%1' has multiple scene parents." ).arg( sourceName );
					break;
				}
				if ( parent < 0 ) {
					preflightError = Spell::tr( "Donor bone path for '%1' is detached from Skeleton Root." ).arg( boneName );
					break;
				}
				current = parent;
			}
			if ( !preflightError.isEmpty() )
				break;

			for ( int i = upward.size() - 1; i >= 0; i-- ) {
				int source = upward[i];
				if ( plannedSet.contains( source ) )
					continue;
				QString sourceName = donor.get<QString>( donor.getBlockIndex( source ), "Name" );
				if ( requiredNames.contains( sourceName ) && requiredNames.value( sourceName ) != source ) {
					preflightError = Spell::tr( "Planned donor hierarchy contains duplicate name '%1'." ).arg( sourceName );
					break;
				}
				QString foldedSourceName = sourceName.toCaseFolded();
				if ( requiredFoldedNames.contains( foldedSourceName )
					&& requiredFoldedNames.value( foldedSourceName ) != sourceName ) {
					preflightError = Spell::tr( "Planned donor hierarchy contains case-colliding names '%1' and '%2'." )
						.arg( requiredFoldedNames.value( foldedSourceName ), sourceName );
					break;
				}
				requiredNames.insert( sourceName, source );
				requiredFoldedNames.insert( foldedSourceName, sourceName );
				plannedSet << source;
				plan << source;
			}
			if ( !preflightError.isEmpty() )
				break;
		}

		if ( !preflightError.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), preflightError + Spell::tr( "\n\nNo nodes were imported." ) );
			return index;
		}
		int targetBoundCount = riggingBoneNames( nif, index ).size();
		if ( targetBoundCount + missingBindings > 256 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Import would prepare %1 new bindings, exceeding the 256-bone limit (%2 existing)." )
					.arg( missingBindings ).arg( targetBoundCount ) );
			return index;
		}
		if ( plan.isEmpty() ) {
			riggingWorkflowStepSucceeded();
			if ( !riggingWorkflow.active )
				QMessageBox::information( nullptr, name(),
					Spell::tr( "Every donor bone node used by this shape already exists compatibly under the target Skeleton Root." ) );
			return index;
		}

		QStringList planNames;
		for ( int source : plan )
			planNames << donor.get<QString>( donor.getBlockIndex( source ), "Name" );
		if ( !riggingWorkflow.active && QMessageBox::question( nullptr, name(),
			Spell::tr( "Import %1 minimal NiNode(s)?\n\n%2\n\n"
				"Only Name, Flags, and Transform are copied." )
				.arg( plan.size() ).arg( planNames.join( QStringLiteral( "\n" ) ) ) ) != QMessageBox::Yes )
			return index;

		bool imported = true;
		bool snapshot = nifSnapshotOp( nif, Spell::tr( "Import %1 donor bone node(s)" ).arg( plan.size() ), [&]() {
			bool previousHold = nif->holdUpdates( true );
			for ( int source : plan ) {
				int sourceParent = riggingSceneParent( &donor, source );
				if ( !sourceToTarget.contains( sourceParent ) ) {
					imported = false;
					break;
				}
				QModelIndex iSource = donor.getBlockIndex( source );
				QModelIndex iNew = nif->insertNiBlock( "NiNode", -1 );
				if ( !iNew.isValid() ) {
					imported = false;
					break;
				}
				nif->assignString( iNew, "Name", donor.get<QString>( iSource, "Name" ), false );
				nif->set<quint32>( iNew, "Flags", donor.get<quint32>( iSource, "Flags" ) );
				Transform( &donor, iSource ).writeBack( nif, iNew );
				int newBlock = nif->getBlockNumber( iNew );
				if ( !addLink( nif, nif->getBlockIndex( sourceToTarget.value( sourceParent ) ),
					"Children", newBlock ) ) {
					imported = false;
					break;
				}
				sourceToTarget.insert( source, newBlock );
			}
			nif->holdUpdates( previousHold );
		} );
		if ( !snapshot || !imported ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Node import could not be completed. Use Undo if any nodes were created." ) );
			return index;
		}

		riggingWorkflowStepSucceeded();
		if ( !riggingWorkflow.active )
			QMessageBox::information( nullptr, name(),
				Spell::tr( "Imported %1 minimal donor bone node(s). Next run Bind Donor Bones (existing nodes)." )
					.arg( plan.size() ) );
		return index;
	}
};

REGISTER_SPELL( spRiggingImportBoneNodes )

//! Extend a target BSSkin binding with donor bones whose NiNodes already exist in
//! the target file. BoneData is copied only when shared bones prove that donor and
//! target use the same bind space. Run Import Donor Bone Nodes first when needed.
class spRiggingBindExistingNodes final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Bind Donor Bones (existing nodes)..." ); }
	/* Step 3 of the Rigging Manager's numbered workflow. The dock is still
	 * the guided path, but hiding these from the menu went too far: the
	 * concern was only that a flat list makes the ORDER invisible, and
	 * label() fixes exactly that while name() stays the id, so castSpell
	 * and any script keep working.
	 */
	QString label() const override { return Spell::tr( "3. Bind Donor Bones (existing nodes)..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index )
			&& nif->isNiBlock( riggingSkinInstance( nif, index ), "BSSkin::Instance" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;

		NifModel donor;
		if ( !donor.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		if ( donor.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor and target use different BS versions." ) );
			return index;
		}

		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donor, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::information( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}
		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;

		QModelIndex iDonorShape = donor.getBlockIndex( donorShape );
		RigShape donorShapeData = riggingReadShape( &donor, iDonorShape );
		QSet<QString> usedDonorBones;
		for ( const auto & skin : donorShapeData.skin )
			for ( const auto & influence : skin )
				usedDonorBones << influence.first;

		QModelIndex iTargetSkin = riggingSkinInstance( nif, index );
		QModelIndex iDonorSkin = riggingSkinInstance( &donor, iDonorShape );
		QModelIndex iTargetBones = nif->getIndex( iTargetSkin, "Bones" );
		QModelIndex iDonorBones = donor.getIndex( iDonorSkin, "Bones" );
		QModelIndex iTargetData = nif->getBlockIndex( nif->getLink( iTargetSkin, "Data" ) );
		QModelIndex iDonorData = donor.getBlockIndex( donor.getLink( iDonorSkin, "Data" ) );
		QModelIndex iTargetList = nif->getIndex( iTargetData, "Bone List" );
		QModelIndex iDonorList = donor.getIndex( iDonorData, "Bone List" );
		if ( !nif->isNiBlock( iTargetData, "BSSkin::BoneData" )
			|| !donor.isNiBlock( iDonorData, "BSSkin::BoneData" )
			|| !iTargetBones.isValid() || !iDonorBones.isValid()
			|| !iTargetList.isValid() || !iDonorList.isValid() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor or target has incomplete BSSkin data." ) );
			return index;
		}
		int targetBoneRows = nif->rowCount( iTargetBones );
		int donorBoneRows = donor.rowCount( iDonorBones );
		int targetDataRows = nif->rowCount( iTargetList );
		int donorDataRows = donor.rowCount( iDonorList );
		if ( nif->get<quint32>( iTargetSkin, "Num Bones" ) != quint32( targetBoneRows )
			|| nif->get<quint32>( iTargetData, "Num Bones" ) != quint32( targetDataRows )
			|| targetBoneRows != targetDataRows
			|| donor.get<quint32>( iDonorSkin, "Num Bones" ) != quint32( donorBoneRows )
			|| donor.get<quint32>( iDonorData, "Num Bones" ) != quint32( donorDataRows )
			|| donorBoneRows != donorDataRows ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Donor or target bone counts do not match their arrays/BoneData. "
					"Run Validate FO4 Skin and repair the file first." ) );
			return index;
		}
		if ( targetBoneRows > 256 || donorBoneRows > 256
			|| nif->get<quint32>( iTargetSkin, "Num Scales" ) != 0
			|| donor.get<quint32>( iDonorSkin, "Num Scales" ) != 0 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The donor or target exceeds 256 bones or uses unsupported BSSkin Scales." ) );
			return index;
		}
		for ( int i = 0; i < targetBoneRows; i++ ) {
			if ( !nif->blockInherits( nif->getBlockIndex( nif->getLink( nif->getIndex( iTargetBones, i ) ) ), "NiNode" ) ) {
				QMessageBox::warning( nullptr, name(), Spell::tr( "Target contains an invalid/non-NiNode bone link." ) );
				return index;
			}
		}
		for ( int i = 0; i < donorBoneRows; i++ ) {
			if ( !donor.blockInherits( donor.getBlockIndex( donor.getLink( donor.getIndex( iDonorBones, i ) ) ), "NiNode" ) ) {
				QMessageBox::warning( nullptr, name(), Spell::tr( "Donor contains an invalid/non-NiNode bone link." ) );
				return index;
			}
		}
		int targetSkinOwners = 0, targetDataOwners = 0;
		int targetSkinBlock = nif->getBlockNumber( iTargetSkin );
		int targetDataBlock = nif->getBlockNumber( iTargetData );
		for ( int b = 0; b < nif->getBlockCount(); b++ ) {
			QModelIndex iBlock = nif->getBlockIndex( b );
			if ( riggingIsTriShape( nif, iBlock ) && nif->getLink( iBlock, "Skin" ) == targetSkinBlock )
				targetSkinOwners++;
			if ( nif->isNiBlock( iBlock, "BSSkin::Instance" ) && nif->getLink( iBlock, "Data" ) == targetDataBlock )
				targetDataOwners++;
		}
		if ( targetSkinOwners != 1 || targetDataOwners != 1 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Target Skin or BoneData is shared; binding would also alter another shape." ) );
			return index;
		}

		QStringList targetNames = riggingBoneNames( nif, index );
		QStringList donorNames = riggingBoneNames( &donor, iDonorShape );
		QMap<QString, int> targetSlot, donorSlot;
		QStringList duplicateSkinNames;
		for ( int i = 0; i < targetNames.size(); i++ ) {
			if ( targetNames[i].isEmpty() )
				continue;
			if ( targetSlot.contains( targetNames[i] ) ) duplicateSkinNames << targetNames[i];
			else targetSlot.insert( targetNames[i], i );
		}
		for ( int i = 0; i < donorNames.size(); i++ ) {
			if ( donorNames[i].isEmpty() )
				continue;
			if ( donorSlot.contains( donorNames[i] ) ) duplicateSkinNames << donorNames[i];
			else donorSlot.insert( donorNames[i], i );
		}
		if ( !duplicateSkinNames.isEmpty() ) {
			duplicateSkinNames.removeDuplicates();
			duplicateSkinNames.sort();
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Duplicate names make bone matching ambiguous:\n%1" )
					.arg( duplicateSkinNames.join( QStringLiteral( "\n" ) ) ) );
			return index;
		}

		// Shared BoneData must agree. If it does, donor records are valid in the
		// target bind space too; shared node poses must agree as well.
		int targetRoot = nif->getLink( iTargetSkin, "Skeleton Root" );
		int donorRoot = donor.getLink( iDonorSkin, "Skeleton Root" );
		int compared = 0;
		float maxDelta = 0.0f, maxPoseDelta = 0.0f;
		for ( auto it = donorSlot.constBegin(); it != donorSlot.constEnd(); ++it ) {
			auto targetIt = targetSlot.constFind( it.key() );
			if ( targetIt == targetSlot.constEnd()
				|| it.value() >= donor.rowCount( iDonorList )
				|| targetIt.value() >= nif->rowCount( iTargetList ) )
				continue;
			Transform a( &donor, donor.getIndex( iDonorList, it.value() ) );
			Transform b( nif, nif->getIndex( iTargetList, targetIt.value() ) );
			maxDelta = qMax( maxDelta, riggingTransformDelta( a, b ) );
			int donorNode = donor.getLink( donor.getIndex( iDonorBones, it.value() ) );
			int targetNode = nif->getLink( nif->getIndex( iTargetBones, targetIt.value() ) );
			Transform donorPose, targetPose;
			if ( !riggingNodeWorld( &donor, donorNode, donorRoot, donorPose )
				|| !riggingNodeWorld( nif, targetNode, targetRoot, targetPose ) )
				maxPoseDelta = std::numeric_limits<float>::infinity();
			else
				maxPoseDelta = qMax( maxPoseDelta, riggingTransformDelta( donorPose, targetPose ) );
			compared++;
		}
		if ( compared == 0 ) {
			// No bone in common (e.g. a skin freshly made by Create Skin,
			// bound to a single scene node). Entry-by-entry verification is
			// impossible, so verify the same guarantee directly: if both
			// shapes occupy the same skeleton-root-relative space, the
			// donor's BoneData records are valid in the target bind space
			// too. Per-node rest poses of every bone actually bound are
			// still verified individually below.
			Transform targetSpace, donorSpace;
			if ( !riggingNodeWorld( nif, nif->getBlockNumber( index ), targetRoot, targetSpace )
				|| !riggingNodeWorld( &donor, donor.getBlockNumber( iDonorShape ), donorRoot, donorSpace )
				|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f ) {
				QMessageBox::warning( nullptr, name(), Spell::tr(
					"No shared BoneData entry exists to verify a compatible bind space, "
					"and the shapes are not in the same skeleton-root-relative space. "
					"Binding records were not copied." ) );
				return index;
			}
		} else if ( maxDelta > 0.001f || maxPoseDelta > 0.001f ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Donor and target shared bindings differ (BoneData delta %1, pose delta %2). "
					"Binding records were not copied." )
					.arg( maxDelta, 0, 'g', 4 ).arg( maxPoseDelta, 0, 'g', 4 ) );
			return index;
		}

		QSet<int> targetTree, donorTree;
		riggingCollectNodeTree( nif, targetRoot, targetTree );
		riggingCollectNodeTree( &donor, donorRoot, donorTree );
		if ( targetTree.isEmpty() || donorTree.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor or target has no readable skeleton-root node tree." ) );
			return index;
		}

		// Target NiNodes by name, constrained to this skin's Skeleton Root tree.
		// Duplicate names are deliberately ineligible for automatic binding.
		QMap<QString, int> targetNodes;
		QSet<QString> ambiguousNodes;
		for ( int b : targetTree ) {
			QModelIndex iNode = nif->getBlockIndex( b );
			QString nodeName = nif->get<QString>( iNode, "Name" );
			if ( nodeName.isEmpty() )
				continue;
			if ( targetNodes.contains( nodeName ) )
				ambiguousNodes << nodeName;
			else
				targetNodes.insert( nodeName, b );
		}

		QStringList addNames, unavailable, incompatiblePose;
		for ( const QString & bone : usedDonorBones ) {
			if ( targetSlot.contains( bone ) )
				continue;
			if ( !donorSlot.contains( bone ) || !targetNodes.contains( bone ) || ambiguousNodes.contains( bone ) )
				unavailable << bone;
			else {
				int donorIndex = donorSlot.value( bone );
				int donorNode = donor.getLink( donor.getIndex( iDonorBones, donorIndex ) );
				Transform donorWorld, targetWorld;
				const bool posesRead = donorTree.contains( donorNode )
					&& riggingNodeWorld( &donor, donorNode, donorRoot, donorWorld )
					&& riggingNodeWorld( nif, targetNodes.value( bone ), targetRoot, targetWorld );
				/* THE SAME QUESTION THE IMPORT STEP ASKS, and the same answer.
				 *
				 * This had its own copy of the rest-pose check, so a pipeline that
				 * had just been told to anchor to 'Chest' anyway hit an identical
				 * refusal here and rolled the whole transfer back — which reads as
				 * the answer having been ignored, because it was. Measured on a hat
				 * and a head whose skeleton roots sit 91 units apart.
				 */
				const float delta = posesRead
					? riggingTransformDelta( donorWorld, targetWorld ) : 0.0f;
				if ( !posesRead )
					incompatiblePose << bone;
				else if ( delta > 0.001f && !riggingAnchorDespitePose( bone, delta ) )
					incompatiblePose << bone;
				else
					addNames << bone;
			}
		}
		addNames.sort();
		unavailable.sort();
		incompatiblePose.sort();
		if ( !incompatiblePose.isEmpty() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Matching target nodes have a different skeleton-root-relative rest pose:\n%1\n\n"
					"No bindings were changed." ).arg( incompatiblePose.join( QStringLiteral( "\n" ) ) ) );
			return index;
		}
		if ( riggingWorkflow.active && !unavailable.isEmpty() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The combined transfer requires an unambiguous target NiNode for every used donor bone.\n\n"
					"Missing nodes:\n%1" ).arg( unavailable.join( QStringLiteral( "\n" ) ) ) );
			return index;
		}
		if ( addNames.isEmpty() ) {
			if ( unavailable.isEmpty() )
				riggingWorkflowStepSucceeded();
			if ( !riggingWorkflow.active || !unavailable.isEmpty() )
				QMessageBox::information( nullptr, name(), unavailable.isEmpty()
					? Spell::tr( "All donor bones used by the mesh are already bound to the target." )
					: Spell::tr( "No missing donor bone has an unambiguous matching NiNode in the target.\n\nMissing nodes:\n%1" )
						.arg( unavailable.join( QStringLiteral( "\n" ) ) ) );
			return index;
		}
		int oldCount = nif->rowCount( iTargetBones );
		if ( oldCount + addNames.size() > 256 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Binding these bones would exceed the uint8 limit of 256 bones." ) );
			return index;
		}

		QString confirm = Spell::tr( "Bind %1 donor bone(s) whose NiNodes already exist in the target?\n\n%2" )
			.arg( addNames.size() ).arg( addNames.join( QStringLiteral( "\n" ) ) );
		if ( !unavailable.isEmpty() )
			confirm += Spell::tr( "\n\n%1 additional donor bone(s) have no unique target NiNode and will remain unbound." )
				.arg( unavailable.size() );
		if ( !riggingWorkflow.active && QMessageBox::question( nullptr, name(), confirm ) != QMessageBox::Yes )
			return index;

		int newCount = oldCount + addNames.size();
		bool changed = nifSnapshotOp( nif, Spell::tr( "Bind %1 donor bone(s)" ).arg( addNames.size() ), [&]() {
			QPersistentModelIndex pSkin = iTargetSkin;
			QPersistentModelIndex pData = iTargetData;
			bool previousHold = nif->holdUpdates( true );
			nif->set<quint32>( pSkin, "Num Bones", quint32( newCount ) );
			iTargetBones = nif->getIndex( pSkin, "Bones" );
			nif->updateArraySize( iTargetBones );
			nif->set<quint32>( pData, "Num Bones", quint32( newCount ) );
			iTargetList = nif->getIndex( pData, "Bone List" );
			nif->updateArraySize( iTargetList );

			for ( int n = 0; n < addNames.size(); n++ ) {
				const QString & bone = addNames[n];
				int targetIndex = oldCount + n;
				int sourceIndex = donorSlot.value( bone );
				nif->setLink( nif->getIndex( iTargetBones, targetIndex ), targetNodes.value( bone ) );

				QModelIndex sourceEntry = donor.getIndex( iDonorList, sourceIndex );
				QModelIndex targetEntry = nif->getIndex( iTargetList, targetIndex );
				QModelIndex sourceSphere = donor.getIndex( sourceEntry, "Bounding Sphere" );
				QModelIndex targetSphere = nif->getIndex( targetEntry, "Bounding Sphere" );
				nif->set<Vector3>( targetSphere, "Center", donor.get<Vector3>( sourceSphere, "Center" ) );
				nif->set<float>( targetSphere, "Radius", donor.get<float>( sourceSphere, "Radius" ) );
				Transform sourceTransform( &donor, sourceEntry );
				sourceTransform.writeBack( nif, targetEntry );
			}
			nif->holdUpdates( previousHold );
		} );
		if ( !changed ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not create an undo snapshot for the binding change." ) );
			return index;
		}

		riggingWorkflowStepSucceeded();
		if ( !riggingWorkflow.active )
			QMessageBox::information( nullptr, name(),
				Spell::tr( "Bound %1 donor bone(s). Run Validate FO4 Skin, then Transfer Weights (existing bones)." )
					.arg( addNames.size() ) );
		return index;
	}
};

REGISTER_SPELL( spRiggingBindExistingNodes )

// ---------------------------------------------------------------------------
// Phase 3B: create a complete FO4 skin on an entirely UNSKINNED BSTriShape.
// A BSSkin::Instance / BSSkin::BoneData pair is created bound to one chosen
// node with weight 1.0 everywhere, and the skin-to-bone transform is chosen
// so the mesh does not move: inv(boneWorld) * shapeWorld. From there the
// existing donor pipeline (Import Donor Bone Nodes -> Bind Donor Bones ->
// Transfer Weights) takes over exactly as on any skinned target.
//
// The vertex-layout change is done at the BYTE level on a serialized copy of
// the model, which is then reloaded. The model's own BSVertexData row
// machinery cannot be trusted through a Vertex Desc change: updateArraySize
// early-returns when the vertex count is unchanged, row-children condition
// checks pass for BOTH precision variants of a field (so lookups by name are
// ambiguous), the per-row weight arrays are not instantiated until a deferred
// update cascade runs, and the save path then writes a record layout that
// contradicts the descriptor (see WW_CHANGES 2026-07-18b for the full
// diagnosis). The loader is the one code path proven to build skinned rows
// correctly, so the spell routes the layout change through it. Every byte
// walk below self-validates and the spell aborts without changes on any
// mismatch.

struct RiggingShapeBytes
{
	qsizetype descOff = 0;      // Vertex Desc (uint64)
	qsizetype dataSizeOff = 0;  // Data Size (uint32)
	qsizetype vertsOff = 0;     // first vertex record
	quint64 desc = 0;
	quint32 numTri = 0;
	quint32 numVert = 0;
	quint32 dataSize = 0;
};

static bool riggingLocateShapeBytes( const QByteArray & bytes, qsizetype blockStart,
	qsizetype blockSize, RiggingShapeBytes & out )
{
	const qsizetype end = blockStart + blockSize;
	if ( end > bytes.size() )
		return false;
	auto u32 = [&]( qsizetype at ) -> quint32 {
		quint32 v; memcpy( &v, bytes.constData() + at, 4 ); return v;
	};
	qsizetype o = blockStart;
	if ( o + 8 > end )
		return false;
	o += 4;                                  // Name
	o += 4 + 4 * qsizetype( u32( o ) );      // Extra Data List
	o += 8;                                  // Controller, Flags
	o += 12 + 36 + 4;                        // Translation, Rotation, Scale
	o += 4;                                  // Collision Object
	o += 16;                                 // Bounding Sphere
	o += 12;                                 // Skin, Shader Property, Alpha Property
	if ( o + 8 + 4 + 2 + 4 > end )
		return false;
	out.descOff = o;
	memcpy( &out.desc, bytes.constData() + o, 8 ); o += 8;
	out.numTri = u32( o ); o += 4;
	quint16 nv16; memcpy( &nv16, bytes.constData() + o, 2 ); o += 2;
	out.numVert = nv16;
	out.dataSizeOff = o;
	out.dataSize = u32( o ); o += 4;
	out.vertsOff = o;
	// self-validation: this walk only holds for layouts where Vertex Data
	// directly follows Data Size and fills it exactly
	const quint32 stride = quint32( out.desc & 0xF ) * 4;
	if ( out.numVert == 0 || stride == 0 )
		return false;
	if ( out.dataSize != stride * out.numVert + 6 * out.numTri )
		return false;
	if ( out.vertsOff + qsizetype( out.dataSize ) > end )
		return false;
	return true;
}

//! Block starts/sizes and the offset of the header's block-size table.
static bool riggingLocateBlocks( const QByteArray & bytes, QVector<qsizetype> & starts,
	QVector<quint32> & sizes, qsizetype & sizeTableOff )
{
	const qsizetype n = bytes.size();
	const uchar * d = reinterpret_cast<const uchar *>( bytes.constData() );
	auto u32 = [&]( qsizetype at ) -> quint32 {
		quint32 v; memcpy( &v, d + at, 4 ); return v;
	};
	qsizetype nl = bytes.indexOf( '\n' );
	if ( nl < 0 )
		return false;
	qsizetype o = nl + 1;
	if ( o + 17 > n )
		return false;
	o += 4 + 1 + 4;                          // version, endianness, user version
	const quint32 numBlocks = u32( o ); o += 4;
	const quint32 bsVersion = u32( o ); o += 4;
	const int nShortStrings = ( bsVersion >= 130 ) ? 4 : 3;	// author/process/export[/max path]
	for ( int i = 0; i < nShortStrings; i++ ) {
		if ( o >= n ) return false;
		o += 1 + d[o];
	}
	if ( o + 2 > n )
		return false;
	quint16 numTypes; memcpy( &numTypes, d + o, 2 ); o += 2;
	for ( int i = 0; i < numTypes; i++ ) {
		if ( o + 4 > n ) return false;
		o += 4 + u32( o );
	}
	o += 2 * numBlocks;                      // block type indices
	sizeTableOff = o;
	if ( o + 4 * qsizetype( numBlocks ) > n )
		return false;
	sizes.resize( numBlocks );
	for ( quint32 i = 0; i < numBlocks; i++ )
		sizes[i] = u32( sizeTableOff + 4 * i );
	o += 4 * numBlocks;
	if ( o + 8 > n )
		return false;
	const quint32 numStrings = u32( o ); o += 4;
	o += 4;                                  // max string length
	for ( quint32 i = 0; i < numStrings; i++ ) {
		if ( o + 4 > n ) return false;
		o += 4 + u32( o );
	}
	if ( o + 4 > n )
		return false;
	const quint32 numGroups = u32( o ); o += 4;
	o += 4 * numGroups;
	starts.resize( numBlocks );
	for ( quint32 i = 0; i < numBlocks; i++ ) {
		starts[i] = o;
		o += sizes[i];
	}
	return o <= n;
}

class spRiggingCreateSkin final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Create Skin (bind to node)..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() >= 130 && nif->blockInherits( index, "BSTriShape" )
			&& nif->getIndex( index, "Vertex Data" ).isValid()
			&& nif->getLink( index, "Skin" ) < 0;
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		const int shapeBlock = nif->getBlockNumber( index );
		const int nv = nif->get<int>( index, "Num Vertices" );
		const int nt = nif->get<int>( index, "Num Triangles" );
		if ( nv <= 0 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "The shape has no vertices." ) );
			return index;
		}

		// bind-node choice: every NiNode, defaulting to the shape's parent
		QStringList labels;
		QVector<int> nodes;
		int defaultRow = 0;
		const int parentNode = riggingSceneParent( nif, shapeBlock );
		for ( int b = 0; b < nif->getBlockCount(); b++ ) {
			QModelIndex nb = nif->getBlockIndex( b );
			if ( !nif->blockInherits( nb, "NiNode" ) )
				continue;
			QString nm = nif->get<QString>( nb, "Name" );
			if ( b == parentNode )
				defaultRow = labels.size();
			labels << QString( "%1 [%2]" ).arg( nm.isEmpty() ? Spell::tr( "<node>" ) : nm ).arg( b );
			nodes << b;
		}
		if ( nodes.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "The file has no NiNode to bind to." ) );
			return index;
		}
		bool ok = false;
		const QString chosen = QInputDialog::getItem( nullptr, name(),
			Spell::tr( "Bind every vertex (weight 1.0) to this node.\nThe donor pipeline can then replace the weights:" ),
			labels, defaultRow, false, &ok );
		if ( !ok )
			return index;
		const int bindNode = nodes.at( labels.indexOf( chosen ) );

		// the mesh must not move: skin-to-bone = inv(boneWorld) * shapeWorld
		Transform boneWorld, shapeWorld;
		if ( !riggingNodeAbsoluteWorld( nif, bindNode, boneWorld )
			|| !riggingNodeAbsoluteWorld( nif, shapeBlock, shapeWorld ) ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Could not resolve the node transforms (broken parent chain)." ) );
			return index;
		}
		const Transform skinToBone = boneWorld.inverted() * shapeWorld;

		// the new vertex layout: the same attributes plus skinning
		const BSVertexDesc oldDesc = nif->get<BSVertexDesc>( index, "Vertex Desc" );
		if ( !oldDesc.HasFlag( VertexAttribute::VA_POSITION ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"The shape stores no positions in its Vertex Data (dynamic shape?) — not supported." ) );
			return index;
		}
		BSVertexDesc newDesc = oldDesc;
		newDesc.SetFlag( VertexAttribute( 6 ) );	// VA_SKINNING
		newDesc.ResetAttributeOffsets( nif->getBSVersion() );
		const quint32 oldStride = oldDesc.GetVertexSize();
		const quint32 newStride = newDesc.GetVertexSize();
		const quint32 skinOff = newDesc.GetAttributeOffset( VertexAttribute::VA_SKINNING );
		if ( newStride != oldStride + 12 || skinOff > oldStride ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"Unexpected vertex layout (stride %1 -> %2); no changes were made." )
				.arg( oldStride ).arg( newStride ) );
			return index;
		}
		const bool fullPrecPos = oldDesc.HasFlag( VertexFlags::VF_FULLPREC )
			|| nif->getBSVersion() == 100;

		bool opOk = false;
		QString opError;
		nifSnapshotOp( nif, Spell::tr( "Create skin" ), [&]() {
			// insurance: any failure past block insertion restores this state
			QByteArray pristine;
			{
				QBuffer buf( &pristine );
				if ( !buf.open( QIODevice::WriteOnly ) || !nif->save( buf ) ) {
					opError = Spell::tr( "Could not serialize the model." );
					return;
				}
			}
			auto restorePristine = [&]() {
				QBuffer buf( &pristine );
				if ( buf.open( QIODevice::ReadOnly ) )
					nif->load( buf );
			};

			// 1. skin blocks against the still-unchanged vertex layout
			QModelIndex iShape = nif->getBlockIndex( shapeBlock );
			QModelIndex iData = nif->insertNiBlock( "BSSkin::BoneData" );
			const int boneDataBlock = nif->getBlockNumber( iData );
			nif->set<uint>( iData, "Num Bones", 1 );
			QModelIndex iList = nif->getIndex( iData, "Bone List" );
			nif->updateArraySize( iList );
			QModelIndex iEntry = nif->getIndex( iList, 0 );
			if ( iEntry.isValid() )
				skinToBone.writeBack( nif, iEntry );

			// 2. BSSkin::Instance wired to the shape
			QModelIndex iInst = nif->insertNiBlock( "BSSkin::Instance" );
			nif->setLink( nif->getIndex( iInst, "Data" ), boneDataBlock );
			// vanilla convention: the skeleton root link points at block 0
			if ( nif->blockInherits( nif->getBlockIndex( 0 ), "NiNode" ) )
				nif->setLink( nif->getIndex( iInst, "Skeleton Root" ), 0 );
			nif->set<uint>( iInst, "Num Bones", 1 );
			QModelIndex iBones = nif->getIndex( iInst, "Bones" );
			nif->updateArraySize( iBones );
			nif->setLink( nif->getIndex( iBones, 0 ), bindNode );
			nif->setLink( nif->getIndex( iShape, "Skin" ), nif->getBlockNumber( iInst ) );

			// 3. serialize; the vertex records still use the OLD layout here,
			// the one state the save path reproduces faithfully
			QByteArray bytes;
			{
				QBuffer buf( &bytes );
				if ( !buf.open( QIODevice::WriteOnly ) || !nif->save( buf ) ) {
					opError = Spell::tr( "Could not serialize the model." );
					restorePristine();
					return;
				}
			}

			// 4. locate the shape block in the bytes and cross-check
			QVector<qsizetype> starts;
			QVector<quint32> sizes;
			qsizetype sizeTableOff = 0;
			RiggingShapeBytes sh;
			if ( !riggingLocateBlocks( bytes, starts, sizes, sizeTableOff )
				|| shapeBlock >= starts.size()
				|| !riggingLocateShapeBytes( bytes, starts[shapeBlock], sizes[shapeBlock], sh )
				|| sh.desc != oldDesc.Value()
				|| int( sh.numVert ) != nv || int( sh.numTri ) != nt ) {
				opError = Spell::tr( "The serialized shape block did not match the expected layout; no changes were made." );
				restorePristine();
				return;
			}

			// 5. rebuild the file: each record gains 12 skin bytes at the
			// skinning offset — weight 1.0/0/0/0 as float16, indices 0/0/0/0
			const char skinBytes[12] = { 0, 0x3C, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
			const qsizetype vertsEnd = sh.vertsOff + qsizetype( nv ) * oldStride;
			QByteArray out;
			out.reserve( bytes.size() + qsizetype( nv ) * 12 );
			out.append( bytes.constData(), sh.vertsOff );
			QVector<Vector3> positions( nv );
			for ( int v = 0; v < nv; v++ ) {
				const char * rec = bytes.constData() + sh.vertsOff + qsizetype( v ) * oldStride;
				out.append( rec, skinOff );
				out.append( skinBytes, 12 );
				out.append( rec + skinOff, oldStride - skinOff );
				if ( fullPrecPos ) {
					float p[3];
					memcpy( p, rec, 12 );
					positions[v] = Vector3( p[0], p[1], p[2] );
				} else {
					quint16 h[3];
					memcpy( h, rec, 6 );
					positions[v] = Vector3( float( std::bit_cast<qfloat16>( h[0] ) ),
						float( std::bit_cast<qfloat16>( h[1] ) ),
						float( std::bit_cast<qfloat16>( h[2] ) ) );
				}
			}
			out.append( bytes.constData() + vertsEnd, bytes.size() - vertsEnd );

			// patch desc, Data Size, and the header's block-size entry in place
			const quint64 newDescVal = newDesc.Value();
			memcpy( out.data() + sh.descOff, &newDescVal, 8 );
			const quint32 newDataSize = newStride * quint32( nv ) + 6u * quint32( nt );
			memcpy( out.data() + sh.dataSizeOff, &newDataSize, 4 );
			const quint32 newBlockSize = sizes[shapeBlock] + quint32( nv ) * 12u;
			memcpy( out.data() + sizeTableOff + 4 * qsizetype( shapeBlock ), &newBlockSize, 4 );

			// 6. reload through the loader — the model now holds the same
			// state it would after opening a natively skinned file
			{
				QBuffer buf( &out );
				if ( !buf.open( QIODevice::ReadOnly ) || !nif->load( buf ) ) {
					opError = Spell::tr( "Could not reload the patched model." );
					restorePristine();
					return;
				}
			}

			// 7. bounding sphere in bind-bone space (plain value writes on the
			// reloaded model)
			for ( int v = 0; v < nv; v++ )
				positions[v] = skinToBone * positions[v];
			const BoundSphere localBound( positions, true );
			QModelIndex iData2 = nif->getBlockIndex( boneDataBlock );
			QModelIndex iEntry2 = nif->getIndex( nif->getIndex( iData2, "Bone List" ), 0 );
			if ( iEntry2.isValid() ) {
				QModelIndex iSphere = nif->getIndex( iEntry2, "Bounding Sphere" );
				if ( iSphere.isValid() ) {
					nif->set<Vector3>( iSphere, "Center", localBound.center );
					nif->set<float>( iSphere, "Radius", localBound.radius );
				}
			}
			opOk = true;
		} );

		if ( !opOk ) {
			QMessageBox::warning( nullptr, name(), opError.isEmpty()
				? Spell::tr( "Create Skin failed; the model was restored." ) : opError );
			return nif->getBlockIndex( shapeBlock );
		}

		QMessageBox::information( nullptr, name(), Spell::tr(
			"Skin created: every vertex bound to \"%1\" with weight 1.0 (the mesh must not have moved — verify).\n\n"
			"Next: Import Donor Bone Nodes / Bind Donor Bones / Transfer Weights work on this shape now.\n"
			"Check the material's skinned shader flag manually — this spell does not edit shader properties." )
			.arg( chosen ) );
		// the reload invalidated the original index; block numbering is unchanged
		return nif->getBlockIndex( shapeBlock );
	}
};

REGISTER_SPELL( spRiggingCreateSkin )

// ---------------------------------------------------------------------------
// FO4 CustomizationRemapData. Each vertex contributes the exact packed skin
// record used by the game: four float16 weights followed by four uint8 bone
// indices. This snapshots the shape's current standard-skeleton binding.
// ---------------------------------------------------------------------------

static QByteArray riggingCustomizationRemapBlob( const NifModel * nif,
	const QModelIndex & shape, QString * error )
{
	QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
	if ( !iVD.isValid() || !nif->isArray( iVD ) ) {
		if ( error ) *error = Spell::tr( "The shape has no readable FO4 vertex data." );
		return {};
	}

	QByteArray blob;
	blob.reserve( nif->rowCount( iVD ) * 12 );
	for ( int i = 0; i < nif->rowCount( iVD ); i++ ) {
		QModelIndex iVertex = nif->getIndex( iVD, i );
		QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
		QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
		if ( !iW.isValid() || !iI.isValid()
			|| nif->rowCount( iW ) != 4 || nif->rowCount( iI ) != 4 ) {
			if ( error )
				*error = Spell::tr( "Vertex %1 does not have exactly four skin slots." ).arg( i );
			return {};
		}

		char record[12] = {};
		for ( int slot = 0; slot < 4; slot++ ) {
			float weight = nif->get<float>( nif->getIndex( iW, slot ) );
			quint16 half = std::bit_cast<quint16>( qfloat16( weight ) );
			record[slot * 2] = char( half & 0xff );
			record[slot * 2 + 1] = char( half >> 8 );
			record[8 + slot] = char( half != 0
				? nif->get<quint8>( nif->getIndex( iI, slot ) ) : 0 );
		}
		blob.append( record, sizeof( record ) );
	}
	return blob;
}

//! Read-only integrity check for the FO4 skin structures touched by transfer.
class spRiggingValidateFO4Skin final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Validate FO4 Skin" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool constant() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index )
			&& nif->getIndex( index, "Vertex Data" ).isValid();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QStringList problems;
		QModelIndex iSkin = riggingSkinInstance( nif, index );
		QModelIndex iBones = nif->getIndex( iSkin, "Bones" );
		int boneRows = iBones.isValid() ? nif->rowCount( iBones ) : 0;
		quint32 declaredBones = nif->get<quint32>( iSkin, "Num Bones" );
		if ( !nif->isNiBlock( iSkin, "BSSkin::Instance" ) )
			problems << Spell::tr( "Skin block is not BSSkin::Instance." );
		if ( !iBones.isValid() )
			problems << Spell::tr( "BSSkin::Instance has no Bones array." );
		if ( declaredBones != quint32( boneRows ) )
			problems << Spell::tr( "Skin Num Bones is %1, but the Bones array has %2 rows." )
				.arg( declaredBones ).arg( boneRows );
		if ( boneRows > 256 )
			problems << Spell::tr( "The skin has %1 bones; vertex indices can address at most 256." ).arg( boneRows );

		int skinBlock = nif->getBlockNumber( iSkin );
		int skinOwners = 0;
		for ( int parent = 0; parent < nif->getBlockCount(); parent++ ) {
			QModelIndex iOwner = nif->getBlockIndex( parent );
			if ( riggingIsTriShape( nif, iOwner )
				&& ( nif->getLink( iOwner, "Skin" ) == skinBlock
					|| nif->getLink( iOwner, "Skin Instance" ) == skinBlock ) )
				skinOwners++;
		}
		if ( skinOwners != 1 )
			problems << Spell::tr( "BSSkin::Instance is referenced by %1 shapes; expected exactly one." ).arg( skinOwners );

		int skeletonRoot = nif->getLink( iSkin, "Skeleton Root" );
		QModelIndex iRoot = nif->getBlockIndex( skeletonRoot );
		QSet<int> skeletonTree;
		riggingCollectNodeTree( nif, skeletonRoot, skeletonTree );
		if ( !nif->blockInherits( iRoot, "NiAVObject" ) || skeletonTree.isEmpty() )
			problems << Spell::tr( "Skeleton Root is not a readable scene node." );

		QModelIndex iScales = nif->getIndex( iSkin, "Scales" );
		quint32 declaredScales = nif->get<quint32>( iSkin, "Num Scales" );
		int scaleRows = iScales.isValid() ? nif->rowCount( iScales ) : 0;
		if ( declaredScales != quint32( scaleRows ) )
			problems << Spell::tr( "Num Scales is %1, but Scales has %2 rows." )
				.arg( declaredScales ).arg( scaleRows );
		if ( declaredScales != 0 )
			problems << Spell::tr( "Nonempty BSSkin Scales is unsupported by the rigging write path." );

		int invalidBoneLinks = 0, wrongBoneTypes = 0, unreachableBones = 0, unnamedBones = 0;
		QSet<int> boneLinks;
		QSet<QString> boneNames, duplicateBoneNames;
		for ( int i = 0; i < boneRows; i++ ) {
			int link = nif->getLink( nif->getIndex( iBones, i ) );
			QModelIndex iBone = nif->getBlockIndex( link );
			if ( !iBone.isValid() ) {
				invalidBoneLinks++;
				continue;
			}
			if ( !nif->blockInherits( iBone, "NiNode" ) )
				wrongBoneTypes++;
			if ( !skeletonTree.contains( link ) )
				unreachableBones++;
			boneLinks << link;
			QString boneName = nif->get<QString>( iBone, "Name" );
			if ( boneName.isEmpty() )
				unnamedBones++;
			else if ( boneNames.contains( boneName ) )
				duplicateBoneNames << boneName;
			else
				boneNames << boneName;
		}
		if ( invalidBoneLinks )
			problems << Spell::tr( "%1 bone links are invalid." ).arg( invalidBoneLinks );
		if ( wrongBoneTypes )
			problems << Spell::tr( "%1 bone links do not reference NiNode blocks." ).arg( wrongBoneTypes );
		if ( unreachableBones )
			problems << Spell::tr( "%1 bones are not reachable below Skeleton Root." ).arg( unreachableBones );
		if ( boneLinks.size() + invalidBoneLinks != boneRows )
			problems << Spell::tr( "The skin contains duplicate bone links." );
		if ( unnamedBones )
			problems << Spell::tr( "%1 linked bones have no name." ).arg( unnamedBones );
		if ( !duplicateBoneNames.isEmpty() ) {
			QStringList names( duplicateBoneNames.begin(), duplicateBoneNames.end() );
			names.sort();
			problems << Spell::tr( "Duplicate skin-bone names: %1." ).arg( names.join( QStringLiteral( ", " ) ) );
		}
		bool hasSculptBones = false;
		for ( const QString & boneName : boneNames )
			hasSculptBones = hasSculptBones || boneName.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive );

		QModelIndex iBoneData = nif->getBlockIndex( nif->getLink( iSkin, "Data" ) );
		QModelIndex iBoneList = nif->getIndex( iBoneData, "Bone List" );
		int dataRows = iBoneList.isValid() ? nif->rowCount( iBoneList ) : 0;
		quint32 declaredDataBones = iBoneData.isValid()
			? nif->get<quint32>( iBoneData, "Num Bones" ) : 0;
		if ( !nif->isNiBlock( iBoneData, "BSSkin::BoneData" ) )
			problems << Spell::tr( "Skin Data does not link to BSSkin::BoneData." );
		if ( declaredDataBones != quint32( dataRows ) )
			problems << Spell::tr( "BoneData Num Bones is %1, but Bone List has %2 rows." )
				.arg( declaredDataBones ).arg( dataRows );
		if ( dataRows != boneRows )
			problems << Spell::tr( "Skin Bones has %1 rows, but BoneData has %2." )
				.arg( boneRows ).arg( dataRows );
		int boneDataOwners = 0;
		int boneDataBlock = nif->getBlockNumber( iBoneData );
		for ( int parent = 0; parent < nif->getBlockCount(); parent++ ) {
			QModelIndex iOwner = nif->getBlockIndex( parent );
			if ( nif->isNiBlock( iOwner, "BSSkin::Instance" )
				&& nif->getLink( iOwner, "Data" ) == boneDataBlock )
				boneDataOwners++;
		}
		if ( boneDataOwners != 1 )
			problems << Spell::tr( "BSSkin::BoneData is referenced by %1 skin instances; expected exactly one." )
				.arg( boneDataOwners );

		int invalidBoneData = 0;
		for ( int i = 0; i < dataRows; i++ ) {
			QModelIndex iEntry = nif->getIndex( iBoneList, i );
			Transform t( nif, iEntry );
			bool valid = std::isfinite( t.scale ) && std::fabs( t.scale ) > 1.0e-8f;
			for ( int r = 0; r < 3; r++ ) {
				valid = valid && std::isfinite( t.translation[r] );
				for ( int c = 0; c < 3; c++ )
					valid = valid && std::isfinite( t.rotation( r, c ) );
			}
			QModelIndex iSphere = nif->getIndex( iEntry, "Bounding Sphere" );
			Vector3 center = nif->get<Vector3>( iSphere, "Center" );
			float radius = nif->get<float>( iSphere, "Radius" );
			valid = valid && std::isfinite( radius ) && radius >= 0.0f;
			for ( int c = 0; c < 3; c++ )
				valid = valid && std::isfinite( center[c] );
			if ( !valid ) invalidBoneData++;
		}
		if ( invalidBoneData )
			problems << Spell::tr( "%1 BoneData entries contain non-finite/invalid transforms or bounds." )
				.arg( invalidBoneData );

		QModelIndex iVD = nif->getIndex( index, "Vertex Data" );
		int vertices = nif->rowCount( iVD );
		int badSlots = 0, badIndices = 0, badSums = 0, unweighted = 0, duplicateIndices = 0;
		for ( int i = 0; i < vertices; i++ ) {
			QModelIndex iVertex = nif->getIndex( iVD, i );
			QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
			QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
			if ( !iW.isValid() || !iI.isValid()
				|| nif->rowCount( iW ) != 4 || nif->rowCount( iI ) != 4 ) {
				badSlots++;
				continue;
			}
			float sum = 0.0f;
			bool invalidWeights = false;
			bool duplicateActiveIndex = false;
			QSet<int> activeIndices;
			for ( int slot = 0; slot < 4; slot++ ) {
				float w = nif->get<float>( nif->getIndex( iW, slot ) );
				int bi = nif->get<quint8>( nif->getIndex( iI, slot ) );
				if ( !std::isfinite( w ) || w < 0.0f ) {
					invalidWeights = true;
					w = 0.0f;
				}
				if ( w > 0.0f ) {
					if ( bi >= boneRows )
						badIndices++;
					if ( activeIndices.contains( bi ) )
						duplicateActiveIndex = true;
					activeIndices << bi;
				}
				sum += w;
			}
			if ( duplicateActiveIndex )
				duplicateIndices++;
			if ( sum <= 0.0001f )
				unweighted++;
			else if ( invalidWeights || std::fabs( sum - 1.0f ) > 0.01f )
				badSums++;
		}
		if ( badSlots )
			problems << Spell::tr( "%1 vertices do not have four weight/index slots." ).arg( badSlots );
		if ( badIndices )
			problems << Spell::tr( "%1 nonzero influences use an out-of-range bone index." ).arg( badIndices );
		if ( badSums )
			problems << Spell::tr( "%1 vertices contain invalid weights or do not sum to 1." ).arg( badSums );
		if ( unweighted )
			problems << Spell::tr( "%1 vertices have no nonzero weight." ).arg( unweighted );
		if ( duplicateIndices )
			problems << Spell::tr( "%1 vertices repeat a nonzero bone index across slots." ).arg( duplicateIndices );

		int remapBytes = -1, remapCount = 0;
		QByteArray remapData;
		for ( int link : nif->getChildLinks( nif->getBlockNumber( index ) ) ) {
			QModelIndex iExtra = nif->getBlockIndex( link, "NiBinaryExtraData" );
			if ( iExtra.isValid()
				&& nif->get<QString>( iExtra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
				remapCount++;
				if ( remapCount == 1 ) {
					remapData = nif->get<QByteArray>( iExtra, "Binary Data" );
					remapBytes = remapData.size();
				}
			}
		}
		if ( remapCount > 1 )
			problems << Spell::tr( "%1 CustomizationRemapData blocks are attached; expected at most one." )
				.arg( remapCount );
		if ( remapBytes >= 0 && remapBytes != vertices * 12 )
			problems << Spell::tr( "CustomizationRemapData has %1 bytes; expected %2." )
				.arg( remapBytes ).arg( vertices * 12 );
		// On a standard-skeleton mesh the blob is a direct snapshot and can be
		// compared byte-for-byte. On a faceBones mesh it intentionally describes
		// the *other* (standard) binding, so equality to current sculpt weights is
		// neither expected nor required.
		if ( remapCount == 1 && remapBytes == vertices * 12 && !hasSculptBones ) {
			QString encodeError;
			QByteArray expected = riggingCustomizationRemapBlob( nif, index, &encodeError );
			if ( expected.isEmpty() )
				problems << Spell::tr( "Could not regenerate RemapData for comparison: %1" ).arg( encodeError );
			else if ( remapData != expected )
				problems << Spell::tr( "CustomizationRemapData is stale: its bytes do not match current vertex skinning." );
		}

		QString summary = Spell::tr( "%1 vertices, %2 skin bones, %3 BoneData entries." )
			.arg( vertices ).arg( boneRows ).arg( dataRows );
		if ( remapBytes >= 0 )
			summary += Spell::tr( "\nCustomizationRemapData: %1 bytes." ).arg( remapBytes );
		else
			summary += Spell::tr( "\nCustomizationRemapData: not attached." );

		QMessageBox box( problems.isEmpty() ? QMessageBox::Information : QMessageBox::Warning,
			name(), summary + ( problems.isEmpty()
				? Spell::tr( "\n\nNo structural skin problems found." )
				: Spell::tr( "\n\nFound %1 problem(s)." ).arg( problems.size() ) ) );
		if ( !problems.isEmpty() )
			box.setDetailedText( problems.join( QStringLiteral( "\n" ) ) );
		box.exec();
		return index;
	}
};

REGISTER_SPELL( spRiggingValidateFO4Skin )

// ---------------------------------------------------------------------------
// Face rig check: does each sculpt bone move a COMPACT patch of the mesh?
//
// Validate FO4 Skin already catches the arithmetic faults — weights that do not
// sum to 1, a vertex with no influence, a bone index repeated across slots. All
// of those are properties of a single vertex's record, and a weight transfer
// that lands the WRONG BONE on a vertex breaks none of them: the record stays
// perfectly well formed, it just names a bone on the other side of the face.
//
// What that corruption does break is geometry. A face bone drives a small patch
// of skin — an eyelid, a nostril, one mouth corner. So a vertex that has picked
// up the wrong index shows up as an outlier in SPACE: it sits far from the
// cluster the rest of that bone's vertices form, and when the bone moves it
// tears across the face.
//
// Everything here is scale-free, compared against the mesh's own distribution
// rather than absolute units, because a head, a beard and a creature face have
// nothing in common numerically and a hardcoded threshold would be tuned to
// whichever one happened to be open when it was written.
// ---------------------------------------------------------------------------

struct RigFaceBoneStat
{
	QString bone;
	int verts = 0;
	float mass = 0.0f;		// summed weight
	float median = 0.0f;	// median distance from the influence centroid
	float max = 0.0f;
	int strays = 0;
	QVector<float> dists;	// sorted, so a donor's max can be applied as a threshold
};

//! Per-sculpt-bone influence geometry. `floorDist` keeps a tight, legitimate
//! cluster from reporting strays purely through floating-point noise.
static QVector<RigFaceBoneStat> riggingFaceRigStats( const RigShape & shape, float * meshRadius )
{
	QVector<RigFaceBoneStat> out;
	if ( shape.pos.isEmpty() )
		return out;

	Vector3 meshCentre;
	for ( const Vector3 & p : shape.pos )
		meshCentre += p;
	meshCentre /= float( shape.pos.size() );
	float radius = 0.0f;
	for ( const Vector3 & p : shape.pos )
		radius = qMax( radius, ( p - meshCentre ).length() );
	if ( meshRadius )
		*meshRadius = radius;
	// 2% of the mesh radius: below this a cluster is a point and spread is noise
	const float floorDist = radius * 0.02f;

	for ( const QString & bone : shape.bones ) {
		if ( !bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) )
			continue;
		RigFaceBoneStat stat;
		stat.bone = bone;

		QVector<int> verts;
		QVector<float> weights;
		for ( int v = 0; v < shape.skin.size(); v++ ) {
			for ( const auto & influence : shape.skin.at( v ) ) {
				if ( influence.first == bone && influence.second > 0.005f ) {
					verts << v;
					weights << influence.second;
					stat.mass += influence.second;
					break;
				}
			}
		}
		stat.verts = verts.size();
		if ( verts.isEmpty() ) {
			out << stat;
			continue;
		}

		// weight the centroid: a vertex barely touched by this bone should not
		// drag the centre of what the bone actually drives
		Vector3 centre;
		float total = 0.0f;
		for ( int i = 0; i < verts.size(); i++ ) {
			centre += shape.pos.at( verts.at( i ) ) * weights.at( i );
			total += weights.at( i );
		}
		if ( total > 0.0f )
			centre /= total;

		QVector<float> dists;
		dists.reserve( verts.size() );
		for ( int v : verts )
			dists << ( shape.pos.at( v ) - centre ).length();
		std::sort( dists.begin(), dists.end() );
		stat.dists = dists;
		stat.median = dists.at( dists.size() / 2 );
		stat.max = dists.last();

		const float limit = qMax( stat.median * 4.0f, floorDist );
		for ( float d : dists )
			if ( d > limit )
				stat.strays++;
		out << stat;
	}
	return out;
}

//! Read-only geometric check on a face-sculpt rig.
class spRiggingCheckFaceRig final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Check Face Rig" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool constant() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !nif || nif->getBSVersion() != 130
			|| !riggingIsSkinnedShape( nif, index )
			|| !nif->getIndex( index, "Vertex Data" ).isValid() )
			return false;
		// Only a face-sculpt rig has anything here to check.
		for ( const QString & bone : riggingBoneNames( nif, index ) )
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) )
				return true;
		return false;
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		RigShape shape = riggingReadShape( nif, index );
		if ( !shape.valid ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The shape is not a readable FO4 BSTriShape." ) );
			return index;
		}
		float radius = 0.0f;
		const QVector<RigFaceBoneStat> stats = riggingFaceRigStats( shape, &radius );
		if ( stats.isEmpty() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "No skin_bone_* face-sculpt bones are bound to this shape." ) );
			return index;
		}

		/* Absolute scatter is NOT a verdict, and was measured not to be one.
		 * Over 19 vanilla faceBones meshes the "4x the bone's own median" rule
		 * flagged SIX as having strays — Hair17 alone had 16 — while missing
		 * 1 and 3 deliberately mis-indexed vertices entirely. Hair and hat
		 * rigs legitimately drive scattered vertices, so any fixed multiple is
		 * tuned to whichever mesh was open when it was picked.
		 *
		 * The reliable comparison is against the DONOR, because the same bone
		 * on two heads should govern roughly the same patch of face, and a
		 * naturally sprawling hairline bone sprawls in both. That turns an
		 * arbitrary threshold into a difference, which is what makes it
		 * trustworthy enough to act on.
		 */
		QString donorFile = riggingChooseDonorFile( nif );
		QVector<RigFaceBoneStat> donorStats;
		QString donorLabel;
		if ( !donorFile.isEmpty() ) {
			NifModel donor;
			if ( donor.loadFromFile( donorFile ) ) {
				QStringList labels;
				QList<int> shapes = riggingSkinnedShapes( &donor, labels );
				int pick = riggingChooseDonorShape( shapes, labels, name() );
				if ( pick >= 0 ) {
					RigShape ds = riggingReadShape( &donor, donor.getBlockIndex( pick ) );
					if ( ds.valid ) {
						float dr = 0.0f;
						donorStats = riggingFaceRigStats( ds, &dr );
						donorLabel = riggingDonorDisplayName( donorFile );
					}
				}
			}
		}

		int unused = 0, absStrays = 0;
		QStringList unusedNames, rows, worse;
		QMap<QString, RigFaceBoneStat> donorByName;
		for ( const RigFaceBoneStat & d : donorStats )
			donorByName.insert( d.bone, d );

		for ( const RigFaceBoneStat & s : stats ) {
			if ( s.verts == 0 ) {
				unused++;
				unusedNames << s.bone;
				continue;
			}
			absStrays += s.strays;
			if ( donorByName.contains( s.bone ) ) {
				const RigFaceBoneStat & d = donorByName.value( s.bone );
				/* Count vertices reaching further from the bone than ANY of the
				 * donor's do, +25% for honest proportion differences between two
				 * faces.
				 *
				 * Deliberately not a median comparison. Measured: a 3x median
				 * rule detected 0 of 100 deliberately mis-indexed vertices,
				 * because the median is robust and a handful of strays is
				 * precisely what is being looked for. This counts them
				 * individually — 3 corrupted vertices gave 1, 10 gave 8, 30 gave
				 * 27, 100 gave 78, against 0 on the untouched mesh.
				 */
				if ( d.max > 0.0f ) {
					const float limit = d.max * 1.25f;
					int beyond = 0;
					for ( float dist : s.dists )
						if ( dist > limit )
							beyond++;
					if ( beyond > 0 )
						worse << Spell::tr( "%1 — %2 vertex(es) reach past %3, the donor's furthest" )
							.arg( s.bone ).arg( beyond ).arg( d.max, 0, 'f', 3 );
				}
			}
			rows << Spell::tr( "%1 — %2 vertices, mass %3, median %4, furthest %5%6" )
				.arg( s.bone ).arg( s.verts ).arg( s.mass, 0, 'f', 2 )
				.arg( s.median, 0, 'f', 3 ).arg( s.max, 0, 'f', 3 )
				.arg( s.strays ? Spell::tr( "  [%1 scattered]" ).arg( s.strays ) : QString() );
		}
		std::sort( worse.begin(), worse.end() );

		QString headline;
		bool warn = false;
		if ( donorStats.isEmpty() ) {
			headline = Spell::tr(
				"No donor was compared, so this is a profile, not a verdict. The scattered counts "
				"below flag bones whose influence is wide relative to their own median — on vanilla "
				"meshes that fires on roughly a third of healthy files, so treat it as somewhere to "
				"look rather than as a fault. Re-run and choose the donor for a real comparison." );
		} else if ( worse.isEmpty() ) {
			headline = Spell::tr( "No vertex reaches further from its sculpt bone than the donor's do." );
		} else {
			warn = true;
			headline = Spell::tr(
				"%1 bone(s) have vertices reaching further than any of the donor's. That is the "
				"signature of a vertex holding the wrong bone index: the weight record stays well "
				"formed, so the arithmetic checks pass, but the vertex tears across the face when "
				"that bone moves.\n\n"
				"A handful is not proof — two different faces have honestly different proportions, "
				"and a healthy male head measured against the female donor produces about seven. "
				"Read the count, not the fact that it is nonzero." ).arg( worse.size() );
		}

		QString summary = Spell::tr(
			"%1\n\n"
			"Sculpt bones: %2\nBound but driving nothing: %3\n"
			"Vertices: %4\nMesh radius: %5\nCompared against: %6" )
			.arg( headline ).arg( stats.size() ).arg( unused )
			.arg( shape.pos.size() ).arg( radius, 0, 'f', 2 )
			.arg( donorLabel.isEmpty() ? Spell::tr( "nothing" ) : donorLabel );

		QStringList details;
		if ( !worse.isEmpty() )
			details << Spell::tr( "Wider than the donor's same bone:" ) << worse << QString();
		if ( !unusedNames.isEmpty() ) {
			unusedNames.sort( Qt::CaseInsensitive );
			details << Spell::tr( "Bound but driving no vertex:" ) << unusedNames << QString();
		}
		details << Spell::tr( "Per-bone influence:" ) << rows;

		QMessageBox box( warn ? QMessageBox::Warning : QMessageBox::Information,
			name(), summary, QMessageBox::Ok );
		box.setDetailedText( details.join( QStringLiteral( "\n" ) ) );
		box.exec();
		return index;
	}
};

REGISTER_SPELL( spRiggingCheckFaceRig )

//! Rebuild BSSkin bind transforms against an explicit game/reference skeleton.
//! This is deliberately opt-in and preserves the authored raw vertices: in the
//! chosen skeleton's reference pose every bone skin matrix becomes identity.
class spRiggingRebindReferenceSkeleton final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Rebind to Reference Skeleton..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130 && riggingIsSkinnedShape( nif, index )
			&& nif->isNiBlock( riggingSkinInstance( nif, index ), "BSSkin::Instance" );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		QString fileName = riggingChooseReferenceSkeletonFile( nif );
		if ( fileName.isEmpty() )
			return index;

		NifModel reference;
		if ( !reference.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the reference skeleton NIF." ) );
			return index;
		}
		if ( reference.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"The mesh and reference skeleton use different Bethesda stream versions." ) );
			return index;
		}

		QModelIndex iSkin = riggingSkinInstance( nif, index );
		QModelIndex iBones = nif->getIndex( iSkin, "Bones" );
		QModelIndex iData = nif->getBlockIndex( nif->getLink( iSkin, "Data" ) );
		QModelIndex iBoneList = nif->getIndex( iData, "Bone List" );
		const int boneCount = iBones.isValid() ? nif->rowCount( iBones ) : 0;
		if ( !nif->isNiBlock( iData, "BSSkin::BoneData" ) || !iBoneList.isValid()
			|| nif->rowCount( iBoneList ) != boneCount || boneCount <= 0 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"The receiver skin and BoneData arrays are incomplete or have different lengths. Run Validate FO4 Skin first." ) );
			return index;
		}
		if ( nif->get<quint32>( iSkin, "Num Scales" ) != 0 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"Rebinding skins with BSSkin Scales is not supported." ) );
			return index;
		}

		// Shared BoneData must be duplicated before it can be changed safely. Do
		// not silently alter other shapes that the user did not select.
		const int dataBlock = nif->getBlockNumber( iData );
		int dataOwners = 0;
		for ( int b = 0; b < nif->getBlockCount(); b++ ) {
			QModelIndex block = nif->getBlockIndex( b );
			if ( nif->isNiBlock( block, "BSSkin::Instance" )
				&& nif->getLink( block, "Data" ) == dataBlock )
				dataOwners++;
		}
		if ( dataOwners != 1 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"This BoneData block is shared by %1 skin instances. Rebinding was stopped so other meshes are not changed." )
				.arg( dataOwners ) );
			return index;
		}

		const int targetRoot = nif->getLink( iSkin, "Skeleton Root" );
		QModelIndex iTargetRoot = nif->getBlockIndex( targetRoot );
		const QString rootName = nif->get<QString>( iTargetRoot, "Name" );
		if ( !iTargetRoot.isValid() || rootName.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"The receiver Skeleton Root is invalid or unnamed." ) );
			return index;
		}

		QVector<int> referenceRoots;
		for ( int b = 0; b < reference.getBlockCount(); b++ ) {
			QModelIndex block = reference.getBlockIndex( b );
			if ( reference.blockInherits( block, "NiNode" )
				&& reference.get<QString>( block, "Name" ) == rootName )
				referenceRoots.append( b );
		}
		if ( referenceRoots.size() != 1 ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"Expected one reference NiNode named '%1', but found %2. Choose the skeleton used by this mesh/game profile." )
				.arg( rootName ).arg( referenceRoots.size() ) );
			return index;
		}
		const int referenceRoot = referenceRoots.first();
		QSet<int> referenceTree;
		riggingCollectNodeTree( &reference, referenceRoot, referenceTree );

		QHash<QString, int> referenceByName;
		QSet<QString> duplicateReferenceNames;
		for ( int b : referenceTree ) {
			QModelIndex block = reference.getBlockIndex( b );
			QString boneName = reference.get<QString>( block, "Name" );
			if ( boneName.isEmpty() )
				continue;
			if ( referenceByName.contains( boneName ) )
				duplicateReferenceNames.insert( boneName );
			else
				referenceByName.insert( boneName, b );
		}

		Transform shapePose;
		const int shapeBlock = nif->getBlockNumber( index );
		if ( !riggingNodeWorld( nif, shapeBlock, targetRoot, shapePose ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"The receiver shape is not reachable below its declared Skeleton Root." ) );
			return index;
		}

		QVector<Transform> expected;
		expected.reserve( boneCount );
		QHash<QString, Transform> currentReferenceSkin;
		QStringList missing, ambiguous;
		int changed = 0;
		float maximumDelta = 0.0f;
		for ( int slot = 0; slot < boneCount; slot++ ) {
			QModelIndex bone = nif->getBlockIndex( nif->getLink( nif->getIndex( iBones, slot ) ) );
			QString boneName = nif->get<QString>( bone, "Name" );
			if ( boneName.isEmpty() || !referenceByName.contains( boneName ) ) {
				missing << ( boneName.isEmpty() ? Spell::tr( "<unnamed slot %1>" ).arg( slot ) : boneName );
				expected.append( Transform() );
				continue;
			}
			if ( duplicateReferenceNames.contains( boneName ) ) {
				ambiguous << boneName;
				expected.append( Transform() );
				continue;
			}
			Transform referencePose;
			if ( !riggingNodeWorld( &reference, referenceByName.value( boneName ), referenceRoot, referencePose ) ) {
				missing << boneName;
				expected.append( Transform() );
				continue;
			}
			Transform bind = referencePose.inverted() * shapePose;
			expected.append( bind );
			Transform currentBind( nif, nif->getIndex( iBoneList, slot ) );
			currentReferenceSkin.insert( boneName, shapePose.inverted() * referencePose * currentBind );
			float delta = riggingTransformDelta( currentBind, bind );
			maximumDelta = qMax( maximumDelta, delta );
			if ( delta > 0.0001f )
				changed++;
		}

		missing.removeDuplicates();
		ambiguous.removeDuplicates();
		if ( !missing.isEmpty() || !ambiguous.isEmpty() ) {
			QString details;
			if ( !missing.isEmpty() )
				details += Spell::tr( "Missing reference bones:\n%1" ).arg( missing.join( QStringLiteral( "\n" ) ) );
			if ( !ambiguous.isEmpty() )
				details += ( details.isEmpty() ? QString() : QStringLiteral( "\n\n" ) )
					+ Spell::tr( "Duplicate reference bone names:\n%1" ).arg( ambiguous.join( QStringLiteral( "\n" ) ) );
			QMessageBox box( QMessageBox::Warning, name(), Spell::tr(
				"The reference skeleton cannot unambiguously bind all %1 receiver bones." ).arg( boneCount ) );
			box.setDetailedText( details );
			box.exec();
			return index;
		}

		if ( changed == 0 ) {
			QMessageBox::information( nullptr, name(), Spell::tr(
				"All %1 bind transforms already match '%2' within tolerance. No NIF data was changed." )
				.arg( boneCount ).arg( QFileInfo( fileName ).fileName() ) );
			return index;
		}

		// Report the consequence in the units artists actually care about: how
		// far the chosen game skeleton would move the currently-authored vertices.
		RigShape geometry = riggingReadShape( nif, index );
		float maximumVertexMove = 0.0f;
		double totalVertexMove = 0.0;
		int measuredVertices = 0;
		if ( geometry.valid && geometry.skin.size() == geometry.pos.size() ) {
			for ( int vertex = 0; vertex < geometry.pos.size(); vertex++ ) {
				Vector3 evaluated;
				float sum = 0.0f;
				for ( const auto & influence : geometry.skin.at( vertex ) ) {
					if ( !( influence.second > 0.0f ) || !currentReferenceSkin.contains( influence.first ) )
						continue;
					evaluated += ( currentReferenceSkin.value( influence.first ) * geometry.pos.at( vertex ) )
						* influence.second;
					sum += influence.second;
				}
				if ( !( sum > 0.0f ) )
					continue;
				evaluated /= sum;
				float distance = ( evaluated - geometry.pos.at( vertex ) ).length();
				maximumVertexMove = qMax( maximumVertexMove, distance );
				totalVertexMove += distance;
				measuredVertices++;
			}
		}
		const double averageVertexMove = measuredVertices > 0
			? totalVertexMove / double( measuredVertices ) : 0.0;

		QString prompt = Spell::tr(
			"Reference: %1\nSkeleton Root: %2\nMatched bones: %3\nTransforms to replace: %4\nMaximum component difference: %5\n\n"
			"Current reference-pose vertex movement: maximum %6, average %7 (%8 measured vertices)\n\n"
			"Rebind while preserving the raw mesh geometry? In the selected reference pose, skinning will leave those raw vertices in place. This is one Undo step." )
			.arg( QFileInfo( fileName ).fileName() ).arg( rootName ).arg( boneCount ).arg( changed )
			.arg( maximumDelta, 0, 'g', 6 ).arg( maximumVertexMove, 0, 'g', 6 )
			.arg( averageVertexMove, 0, 'g', 6 ).arg( measuredVertices );
		if ( QMessageBox::question( nullptr, name(), prompt, QMessageBox::Yes | QMessageBox::Cancel,
			QMessageBox::Cancel ) != QMessageBox::Yes )
			return index;

		bool boundsUpdated = false;
		bool snapshot = nifSnapshotOp( nif, Spell::tr( "Rebind skin to %1" ).arg( rootName ), [&]() {
			for ( int slot = 0; slot < expected.size(); slot++ )
				expected.at( slot ).writeBack( nif, nif->getIndex( iBoneList, slot ) );
			boundsUpdated = spUpdateBounds::calculateBoneBounds( nif, QPersistentModelIndex( index ) );
		} );
		if ( !snapshot ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "The rebind could not be stored as an Undo step." ) );
			return index;
		}
		QMessageBox::information( nullptr, name(), boundsUpdated
			? Spell::tr( "Rebound %1 bones and recalculated bone bounds." ).arg( boneCount )
			: Spell::tr( "Rebound %1 bones. Bone bounds could not be recalculated; run Update Bounds before export." ).arg( boneCount ) );
		return index;
	}
};

REGISTER_SPELL( spRiggingRebindReferenceSkeleton )

//! Generate/update the FO4 CustomizationRemapData skin snapshot on a shape.
/*! The shape in \a donor that carries \a shape's STANDARD-skeleton skinning.
 *
 *  For regenerating CustomizationRemapData on a sculpt-bound mesh: the weights
 *  have to come from the base head, and this is what decides whether a given
 *  donor really is that head.
 *
 *  MATCHED ON VERTEX COUNT, then narrowed by name. The blob is one record per
 *  vertex in order, so equal counts is not a nicety — a donor with a different
 *  count would write one mesh's weights onto another mesh's vertices and produce
 *  a file that loads, passes every structural check, and deforms wrongly in game.
 *  The name is used only to choose between several equal-count candidates, since
 *  a head and its faceBones counterpart normally share it.
 *
 *  \return an invalid index and a reason in \a why when there is no honest match.
 */
static QModelIndex riggingStandardSkinnedCounterpart( const NifModel * donor, const NifModel * nif,
	const QModelIndex & shape, QString * why )
{
	auto fail = [why]( const QString & reason ) {
		if ( why )
			*why = reason;
		return QModelIndex();
	};
	if ( !donor || !nif || donor == nif )
		return fail( QObject::tr( "The face donor must be a different file from this one." ) );

	const QString wantName = nif->get<QString>( shape, "Name" );
	const int wantVerts = nif->get<int>( shape, "Num Vertices" );
	if ( wantVerts <= 0 )
		return fail( QObject::tr( "This shape has no vertices to map." ) );

	QModelIndex byName, byCount;
	int candidates = 0, sculptRejected = 0;
	for ( int b = 0; b < donor->getBlockCount(); b++ ) {
		const QModelIndex idx = donor->getBlockIndex( b );
		if ( !riggingIsSkinnedShape( donor, idx )
			|| donor->get<int>( idx, "Num Vertices" ) != wantVerts )
			continue;
		// the donor's own skinning must be the STANDARD one, or it is another
		// sculpt-rigged file and has nothing this needs
		bool donorSculpt = false;
		for ( const QString & bone : riggingBoneNames( donor, idx ) ) {
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) ) {
				donorSculpt = true;
				break;
			}
		}
		if ( donorSculpt ) {
			sculptRejected++;
			continue;
		}
		candidates++;
		byCount = idx;
		if ( donor->get<QString>( idx, "Name" ) == wantName )
			byName = idx;
	}

	if ( byName.isValid() )
		return byName;
	if ( candidates == 1 )
		return byCount;
	if ( candidates > 1 )
		return fail( QObject::tr( "The face donor has %1 shapes with %2 vertices and none named "
			"\"%3\", so which one carries this shape's skinning is ambiguous." )
			.arg( candidates ).arg( wantVerts ).arg( wantName ) );
	if ( sculptRejected > 0 )
		return fail( QObject::tr( "The marked face donor is itself bound to face-sculpt bones, so "
			"it has no standard-skeleton skinning to read. Mark the BASE head instead — the file "
			"without _faceBones in its name." ) );
	return fail( QObject::tr( "The face donor has no skinned shape with %1 vertices, so it is not "
		"this mesh's base head. The blob is one record per vertex, in order, and a mismatched "
		"donor would write the wrong weights onto every vertex." ).arg( wantVerts ) );
}

class spRiggingGenerateCustomizationRemapData final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Generate CustomizationRemapData" ); }
	/* Step 1 of the Rigging Manager's numbered workflow. The dock is still
	 * the guided path, but hiding these from the menu went too far: the
	 * concern was only that a flat list makes the ORDER invisible, and
	 * label() fixes exactly that while name() stays the id, so castSpell
	 * and any script keep working.
	 */
	QString label() const override { return Spell::tr( "1. Generate CustomizationRemapData" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index )
			&& nif->getIndex( index, "Vertex Data" ).isValid();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		/* REGENERATION, when the standard skinning is no longer in this file.
		 *
		 * CustomizationRemapData is a stored copy of the shape's STANDARD-skeleton
		 * weights, which is why it cannot be made out of a sculpt-bound mesh: those
		 * weights are gone from it. That used to be the end of the matter, and it
		 * left no way to refresh the blob on a _faceBones.nif whose rigging had
		 * been edited.
		 *
		 * It can be made out of the file that still HAS the standard weights — the
		 * base head — so a marked Face Donor is read for them. What is checked is
		 * what the donor actually contains, not the role it was marked for: it must
		 * hold a matching shape that is NOT itself sculpt-bound, with the same
		 * vertex count, because the blob is per-vertex and a mismatch would write
		 * one mesh's weights onto another's vertices.
		 */
		bool sculptBound = false;
		for ( const QString & bone : riggingBoneNames( nif, index ) ) {
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) ) {
				sculptBound = true;
				break;
			}
		}

		QString error;
		QByteArray blob;
		if ( !sculptBound ) {
			blob = riggingCustomizationRemapBlob( nif, index, &error );
		} else {
			NifModel * donor = NifSkope::workspaceFaceDonor();
			if ( !donor ) {
				QMessageBox::warning( nullptr, name(),
					Spell::tr( "This shape is bound to face-sculpt bones, so its standard-skeleton "
						"skinning — which is what CustomizationRemapData is — is no longer in this "
						"file.\n\nTo regenerate it, load the matching base head, right-click it in "
						"Loaded NIFs and choose \"Use as Face Donor for faceBones\". Its standard "
						"weights will be read from there." ) );
				return index;
			}
			QString why;
			const QModelIndex donorShape = riggingStandardSkinnedCounterpart( donor, nif, index, &why );
			if ( !donorShape.isValid() ) {
				QMessageBox::warning( nullptr, name(), Spell::tr( "%1\n\nMarked face donor: %2" )
					.arg( why, NifSkope::workspaceFaceDonorName() ) );
				return index;
			}
			blob = riggingCustomizationRemapBlob( donor, donorShape, &error );
		}
		if ( blob.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), error.isEmpty()
				? Spell::tr( "Could not encode the shape's skin data." ) : error );
			return index;
		}

		QModelIndex iRemap;
		for ( int link : nif->getChildLinks( nif->getBlockNumber( index ) ) ) {
			QModelIndex iExtra = nif->getBlockIndex( link, "NiBinaryExtraData" );
			if ( iExtra.isValid()
				&& nif->get<QString>( iExtra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
				iRemap = iExtra;
				break;
			}
		}

		bool created = !iRemap.isValid();
		if ( !created && nif->get<QByteArray>( iRemap, "Binary Data" ) == blob ) {
			riggingWorkflowStepSucceeded();
			if ( !riggingWorkflow.active )
				QMessageBox::information( nullptr, name(),
					Spell::tr( "CustomizationRemapData is already current: %1 vertices, %2 bytes." )
						.arg( blob.size() / 12 ).arg( blob.size() ) );
			return iRemap;
		}
		if ( created && !nif->getIndex( index, "Extra Data List" ).isValid() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The target shape has no attachable Extra Data List." ) );
			return index;
		}

		QPersistentModelIndex pShape = index;
		QPersistentModelIndex pRemap = iRemap;
		bool applied = true;
		bool changed = nifSnapshotOp( nif, created
			? Spell::tr( "Create CustomizationRemapData" )
			: Spell::tr( "Update CustomizationRemapData" ), [&]() {
			if ( !pRemap.isValid() ) {
				QModelIndex added = nif->insertNiBlock( "NiBinaryExtraData",
					nif->getBlockNumber( pShape ) + 1 );
				if ( !added.isValid() ) {
					applied = false;
					return;
				}
				pRemap = added;
				if ( !addLink( nif, pShape, "Extra Data List", nif->getBlockNumber( pRemap ) )
					|| !nif->set<QString>( pRemap, "Name", QStringLiteral( "CustomizationRemapData" ) ) ) {
					applied = false;
					return;
				}
			}
			applied = nif->set<QByteArray>( pRemap, "Binary Data", blob );
		} );
		if ( !changed || !applied ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Could not create an undoable CustomizationRemapData change. "
					"Use Undo if a partial block was created." ) );
			return index;
		}
		iRemap = pRemap;
		riggingWorkflowStepSucceeded();
		if ( !riggingWorkflow.active )
			QMessageBox::information( nullptr, name(),
				Spell::tr( "%1 CustomizationRemapData: %2 vertices, %3 bytes." )
					.arg( created ? Spell::tr( "Created" ) : Spell::tr( "Updated" ) )
					.arg( blob.size() / 12 ).arg( blob.size() ) );
		return iRemap;
	}
};

REGISTER_SPELL( spRiggingGenerateCustomizationRemapData )

// ---------------------------------------------------------------------------
// CustomizationRemapNewBonesData.
//
// Vanilla faceBones assets carry a SECOND binary block beside the remap blob.
// It exists because Bethesda's faceBones bone list REPLACES the standard bones
// with sculpt bones, while the remap blob still names standard ones — on
// BaseFemaleHead the list holds 0..67 and the blob references 68, which is
// `Neck`. NewBonesData supplies those dropped bones and their transforms.
//
// Measured across the vanilla corpus (399 faceBones files):
//   * record size is exactly 208 bytes
//   * record count == (highest index the blob uses) - (bones in the list) + 1
//   * the block is present iff that count >= 1 — exactly 173 of 395 files,
//     sizes 137x208, 18x416, 5x624, 2x832, 11x1872 (= 208 x 9)
//
// Record layout, measured:
//   0x00  NUL-terminated bone name   (NOT always "Neck" — BigBeard01 says HEAD)
//   0x18..0x7f  leaked memory, not data. Only 65 of 208 bytes are constant
//         across 295 records; the rest holds values like 0x77851a05 and
//         0x000f3748 (Windows DLL and heap addresses), and files exported in
//         one batch share identical garbage — both base heads carry
//         `48 37 0f 00`, every BigBeard `30 03 27 00`.
//   0x80  bounding sphere, 4x float32
//   0x90  4x4 row-major affine; verified orthonormal, determinant 1.0000
//
// Because the middle is uninitialised memory rather than data, a record cannot
// be synthesised honestly — but it can be COPIED from a donor and still be
// exactly as meaningful as the original. That is what this does.
//
// NOTE the asymmetry with our own pipeline: Create faceBones NIF appends sculpt
// bones and never drops one, so every index its blob writes stays inside the
// final list and no NewBonesData is required. Proving that is as useful as
// writing a block, so this reports it rather than attaching something unneeded.
// ---------------------------------------------------------------------------

static constexpr int kRemapNewBoneRecord = 208;

//! Highest bone index referenced by a nonzero-weight slot; -1 if the blob is empty.
static int riggingRemapMaxBoneIndex( const QByteArray & blob )
{
	int highest = -1;
	for ( int off = 0; off + 12 <= blob.size(); off += 12 ) {
		for ( int slot = 0; slot < 4; slot++ ) {
			const quint16 weight = quint16( quint8( blob.at( off + slot * 2 ) ) )
				| ( quint16( quint8( blob.at( off + slot * 2 + 1 ) ) ) << 8 );
			if ( weight )
				highest = qMax( highest, int( quint8( blob.at( off + 8 + slot ) ) ) );
		}
	}
	return highest;
}

//! The named binary extra-data payload attached to a shape, or a null array.
static QByteArray riggingShapeBinaryExtra( const NifModel * nif, const QModelIndex & shape,
	const QString & name, QModelIndex * found = nullptr )
{
	for ( int link : nif->getChildLinks( nif->getBlockNumber( shape ) ) ) {
		QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
		if ( extra.isValid() && nif->get<QString>( extra, "Name" ) == name ) {
			if ( found )
				*found = extra;
			return nif->get<QByteArray>( extra, "Binary Data" );
		}
	}
	return QByteArray();
}

//! Bone names carried by a NewBonesData payload, one per 208-byte record.
static QStringList riggingRemapNewBoneNames( const QByteArray & blob )
{
	QStringList names;
	for ( int off = 0; off + kRemapNewBoneRecord <= blob.size(); off += kRemapNewBoneRecord ) {
		int end = off;
		while ( end < off + kRemapNewBoneRecord && blob.at( end ) != '\0' )
			end++;
		names << QString::fromLatin1( blob.mid( off, end - off ) );
	}
	return names;
}

//! Attach, refresh or report CustomizationRemapNewBonesData on a faceBones shape.
class spRiggingSyncRemapNewBones final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Sync Remap New Bones" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130
			&& riggingIsSkinnedShape( nif, index )
			&& !riggingShapeBinaryExtra( nif, index,
				QStringLiteral( "CustomizationRemapData" ) ).isNull();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		const QByteArray remap = riggingShapeBinaryExtra( nif, index,
			QStringLiteral( "CustomizationRemapData" ) );
		QModelIndex iNew;
		const QByteArray existing = riggingShapeBinaryExtra( nif, index,
			QStringLiteral( "CustomizationRemapNewBonesData" ), &iNew );

		const int bones = riggingBoneNames( nif, index ).size();
		const int highest = riggingRemapMaxBoneIndex( remap );
		const int required = ( highest >= bones ) ? ( highest - bones + 1 ) : 0;
		const int present = existing.isNull() ? -1
			: ( existing.size() / kRemapNewBoneRecord );

		const QString evidence = Spell::tr(
			"Highest bone index used by the remap blob: %1\nBones in the skin list: %2\n" )
			.arg( highest ).arg( bones );

		// --- nothing needed ------------------------------------------------
		if ( required == 0 ) {
			if ( existing.isNull() ) {
				QMessageBox::information( nullptr, name(), evidence + Spell::tr(
					"\nEvery index the remap blob uses resolves inside the bone list, so this mesh "
					"needs no NewBonesData block and none is attached.\n\n"
					"Vanilla faceBones meshes need one because their bone list replaces the standard "
					"bones with sculpt bones, leaving the blob pointing past the end. A mesh built by "
					"Create faceBones NIF appends instead, so it never drops a bone." ) );
				return index;
			}
			if ( QMessageBox::question( nullptr, name(), evidence + Spell::tr(
					"\nA NewBonesData block with %1 record(s) is attached, but every index already "
					"resolves inside the bone list, so nothing reads it.\n\nRemove it?" )
					.arg( present ) ) != QMessageBox::Yes )
				return index;
			QPersistentModelIndex pShape = index, pNew = iNew;
			bool applied = false;
			nifSnapshotOp( nif, Spell::tr( "Remove CustomizationRemapNewBonesData" ), [&]() {
				applied = nif->set<QByteArray>( pNew, "Binary Data", QByteArray() );
			} );
			QMessageBox::information( nullptr, name(), applied
				? Spell::tr( "Cleared the unused NewBonesData payload. Remove the empty "
					"NiBinaryExtraData block itself with Block ▸ Remove Branch if you want it gone." )
				: Spell::tr( "Could not clear the payload." ) );
			return index;
		}

		// --- already correct -----------------------------------------------
		if ( present == required ) {
			QMessageBox::information( nullptr, name(), evidence + Spell::tr(
				"\n%1 index(es) fall past the bone list, and %1 record(s) are attached "
				"(%2 bytes). This is consistent.\n\nBones described: %3" )
				.arg( required ).arg( existing.size() )
				.arg( riggingRemapNewBoneNames( existing ).join( QStringLiteral( ", " ) ) ) );
			return index;
		}

		// --- needs building, from a donor ----------------------------------
		/* No synthesis. Roughly half of each record is uninitialised memory from
		 * Bethesda's exporter, so a fabricated one would be a guess dressed as
		 * data. A donor's record is at least genuinely what the game shipped.
		 */
		QMessageBox ask( QMessageBox::Question, name(), evidence + Spell::tr(
			"\n%1 index(es) fall past the end of the bone list, so this mesh needs %1 "
			"NewBonesData record(s); it currently has %2.\n\n"
			"About half of each 208-byte record is uninitialised memory from Bethesda's "
			"exporter, so records are copied from a donor rather than synthesised. "
			"Choose a vanilla faceBones NIF to copy from?" )
			.arg( required ).arg( present < 0 ? 0 : present ),
			QMessageBox::Yes | QMessageBox::Cancel );
		ask.setDefaultButton( QMessageBox::Cancel );
		if ( ask.exec() != QMessageBox::Yes )
			return index;

		const QString donorFile = riggingChooseDonorFile( nif );
		if ( donorFile.isEmpty() )
			return index;
		NifModel donor;
		if ( !donor.loadFromFile( donorFile ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		QByteArray donorBlob;
		for ( int b = 0; b < donor.getBlockCount() && donorBlob.isNull(); b++ ) {
			QModelIndex iB = donor.getBlockIndex( b );
			if ( donor.blockInherits( iB, "BSTriShape" ) )
				donorBlob = riggingShapeBinaryExtra( &donor, iB,
					QStringLiteral( "CustomizationRemapNewBonesData" ) );
		}
		if ( donorBlob.isNull() || donorBlob.size() < required * kRemapNewBoneRecord ) {
			QMessageBox::warning( nullptr, name(), Spell::tr(
				"That donor carries %1 NewBonesData record(s); %2 are needed.\n\n"
				"Only 173 of 395 vanilla faceBones meshes have this block at all — pick one whose "
				"remap blob also overruns its bone list, such as BaseMaleHead_faceBones.nif." )
				.arg( donorBlob.isNull() ? 0 : donorBlob.size() / kRemapNewBoneRecord )
				.arg( required ) );
			return index;
		}
		const QByteArray blob = donorBlob.left( required * kRemapNewBoneRecord );

		QPersistentModelIndex pShape = index, pNew = iNew;
		bool applied = true;
		const bool created = !iNew.isValid();
		if ( created && !nif->getIndex( index, "Extra Data List" ).isValid() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The shape has no attachable Extra Data List." ) );
			return index;
		}
		const bool changed = nifSnapshotOp( nif, created
			? Spell::tr( "Create CustomizationRemapNewBonesData" )
			: Spell::tr( "Update CustomizationRemapNewBonesData" ), [&]() {
			if ( !pNew.isValid() ) {
				QModelIndex added = nif->insertNiBlock( "NiBinaryExtraData",
					nif->getBlockNumber( pShape ) + 1 );
				if ( !added.isValid() ) {
					applied = false;
					return;
				}
				pNew = added;
				if ( !addLink( nif, pShape, "Extra Data List", nif->getBlockNumber( pNew ) )
					|| !nif->set<QString>( pNew, "Name",
						QStringLiteral( "CustomizationRemapNewBonesData" ) ) ) {
					applied = false;
					return;
				}
			}
			applied = nif->set<QByteArray>( pNew, "Binary Data", blob );
		} );
		if ( !changed || !applied ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Could not write the block. Use Undo if a partial one was created." ) );
			return index;
		}
		QMessageBox::information( nullptr, name(), Spell::tr(
			"%1 CustomizationRemapNewBonesData: %2 record(s), %3 bytes, copied from %4.\n\n"
			"Bones described: %5\n\n"
			"The transforms are the donor's. If your bone sits somewhere else, the chargen system "
			"will place it where the donor's was." )
			.arg( created ? Spell::tr( "Created" ) : Spell::tr( "Updated" ) )
			.arg( required ).arg( blob.size() ).arg( riggingDonorDisplayName( donorFile ) )
			.arg( riggingRemapNewBoneNames( blob ).join( QStringLiteral( ", " ) ) ) );
		return pNew;
	}
};

REGISTER_SPELL( spRiggingSyncRemapNewBones )

//! Complete standard-skeleton to face-bone transfer. The existing step spells
//! remain independently useful, but this is the normal user path (and the
//! command the Rigging workspace invokes): choose the donor once, capture the
//! remap, import nodes, bind bones, and transfer weights as one undo snapshot.
class spRiggingTransferBonesAndWeights final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Transfer Bones and Weights..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	bool undoable() const override final { return true; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !nif || !nif->undoStack || nif->getBSVersion() != 130
			|| !riggingIsSkinnedShape( nif, index )
			|| !nif->isNiBlock( riggingSkinInstance( nif, index ), "BSSkin::Instance" )
			|| !nif->getIndex( index, "Vertex Data" ).isValid() )
			return false;
		for ( const QString & bone : riggingBoneNames( nif, index ) )
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) )
				return false;
		return true;
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		if ( riggingWorkflow.active )
			return index;

		QString fileName = riggingChooseDonorFile( nif );
		if ( fileName.isEmpty() )
			return index;
		NifModel donor;
		if ( !donor.loadFromFile( fileName ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not load the donor NIF." ) );
			return index;
		}
		if ( donor.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor and target use different BS versions." ) );
			return index;
		}

		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donor, labels );
		if ( shapes.isEmpty() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "The donor NIF has no skinned shapes." ) );
			return index;
		}
		int donorShape = riggingChooseDonorShape( shapes, labels, name() );
		if ( donorShape < 0 )
			return index;
		RigShape donorShapeData = riggingReadShape( &donor, donor.getBlockIndex( donorShape ) );
		if ( !donorShapeData.valid ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Donor shape is not a readable FO4 BSTriShape." ) );
			return index;
		}

		RigShape targetShapeData = riggingReadShape( nif, index );
		if ( !targetShapeData.valid ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Target shape is not a readable FO4 BSTriShape." ) );
			return index;
		}
		Transform targetSpace, donorSpace;
		int targetRoot = nif->getLink( riggingSkinInstance( nif, index ), "Skeleton Root" );
		int donorRoot = donor.getLink( riggingSkinInstance( &donor, donor.getBlockIndex( donorShape ) ), "Skeleton Root" );
		if ( !riggingNodeWorld( nif, nif->getBlockNumber( index ), targetRoot, targetSpace )
			|| !riggingNodeWorld( &donor, donorShape, donorRoot, donorSpace )
			|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Donor and target shapes are not in the same skeleton-root-relative space. "
					"No changes were made." ) );
			return index;
		}

		QVector<float> snapDistances;
		bool mappingCancelled = false;
		auto preparedWeights = riggingTransferWithProgress( donorShapeData, targetShapeData.pos,
			name(), &snapDistances, &mappingCancelled );
		if ( mappingCancelled ) {
			QMessageBox::information( nullptr, name(),
				Spell::tr( "Transfer cancelled during geometry analysis. Nothing was changed." ) );
			return index;
		}
		if ( preparedWeights.size() != targetShapeData.pos.size() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "Could not prepare weights for every target vertex. No changes were made." ) );
			return index;
		}
		RiggingSnapStats snapStats = riggingSnapStats( donorShapeData, snapDistances );
		QString snapSummary = riggingSnapSummary( snapStats );

		QSet<QString> targetBones;
		for ( const QString & bone : targetShapeData.bones )
			if ( !bone.isEmpty() ) targetBones << bone;
		QSet<QString> donorUsedBones;
		for ( const auto & vertex : donorShapeData.skin )
			for ( const auto & influence : vertex )
				if ( !influence.first.isEmpty() && influence.second > 0.0f ) donorUsedBones << influence.first;
		bool donorHasSculptBones = false;
		for ( const QString & bone : donorUsedBones )
			donorHasSculptBones = donorHasSculptBones
				|| bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive );
		QSet<QString> sharedBones = donorUsedBones;
		sharedBones.intersect( targetBones );
		QSet<QString> newBindings = donorUsedBones;
		newBindings.subtract( targetBones );
		QSet<QString> targetOnlyBones = targetBones;
		targetOnlyBones.subtract( donorUsedBones );
		if ( targetShapeData.bones.size() + newBindings.size() > 256 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The transfer would require %1 skin-bone slots, exceeding the uint8 limit of 256." )
					.arg( targetShapeData.bones.size() + newBindings.size() ) );
			return index;
		}

		QSet<int> targetTree;
		riggingCollectNodeTree( nif, targetRoot, targetTree );
		QSet<QString> targetNodeNames;
		for ( int node : targetTree ) {
			QString nodeName = nif->get<QString>( nif->getBlockIndex( node ), "Name" );
			if ( !nodeName.isEmpty() ) targetNodeNames << nodeName;
		}
		QSet<QString> missingUsedNodes = donorUsedBones;
		missingUsedNodes.subtract( targetNodeNames );

		bool hasRemap = false;
		for ( int link : nif->getChildLinks( nif->getBlockNumber( index ) ) ) {
			QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
			if ( extra.isValid()
				&& nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
				hasRemap = true;
				break;
			}
		}
		auto sortedNames = []( const QSet<QString> & names ) {
			QStringList result;
			for ( const QString & value : names ) result << value;
			result.sort( Qt::CaseInsensitive );
			return result;
		};
		auto detailSection = [&]( const QString & heading, const QSet<QString> & names ) {
			QStringList values = sortedNames( names );
			return heading + QStringLiteral( "\n" )
				+ ( values.isEmpty() ? Spell::tr( "<none>" ) : values.join( QStringLiteral( "\n" ) ) );
		};

		QString donorLabel = labels.value( shapes.indexOf( donorShape ), riggingDonorDisplayName( fileName ) );
		QString targetLabel = nif->get<QString>( index, "Name" );
		if ( targetLabel.isEmpty() ) targetLabel = Spell::tr( "<unnamed target>" );
		int expectedRemapBytes = targetShapeData.pos.size() * 12;
		QString summary = Spell::tr(
			"Target: %1\nDonor: %2\n\n"
			"Target geometry: %3 vertices, %4 triangles\n"
			"Donor geometry: %5 vertices, %6 triangles\n"
			"Donor skin: %7 used bones (%8 total)\n"
			"Shared used bindings: %9\n"
			"New bone bindings: %10\n"
			"Used donor bone nodes absent from target: %11\n"
			"CustomizationRemapData: %12 (%13 bytes)\n"
			"%14\n\n"
			"Transfer weights onto %3 target vertices as one Undo step?" )
			.arg( targetLabel, donorLabel )
			.arg( targetShapeData.pos.size() ).arg( targetShapeData.tris.size() )
			.arg( donorShapeData.pos.size() ).arg( donorShapeData.tris.size() )
			.arg( donorUsedBones.size() ).arg( donorShapeData.bones.size() )
			.arg( sharedBones.size() ).arg( newBindings.size() ).arg( missingUsedNodes.size() )
			.arg( hasRemap ? Spell::tr( "update" ) : Spell::tr( "create" ) ).arg( expectedRemapBytes )
			.arg( snapSummary );
		QString details = detailSection( Spell::tr( "New bindings:" ), newBindings )
			+ QStringLiteral( "\n\n" ) + detailSection( Spell::tr( "Shared used bindings:" ), sharedBones )
			+ QStringLiteral( "\n\n" ) + detailSection( Spell::tr( "Target-only bindings:" ), targetOnlyBones )
			+ QStringLiteral( "\n\n" ) + detailSection( Spell::tr( "Used donor bone nodes absent from target:" ), missingUsedNodes )
			+ Spell::tr( "\n\nGeometry guidance:\n"
				"Close: 95th percentile <= 1% and maximum <= 5% of donor span.\n"
				"Caution: 95th percentile <= 3% and maximum <= 15%.\n"
				"Poor: exceeds those limits; distant vertices may map to unrelated surfaces." );
		QMessageBox confirmation( QMessageBox::Question, name(), summary,
			QMessageBox::Yes | QMessageBox::Cancel );
		confirmation.setInformativeText( riggingSnapQuality( snapStats ) == 0
			? Spell::tr( "Geometry was analyzed before mutation. Missing hierarchy nodes are imported only as required." )
			: Spell::tr( "Caution: distant target vertices can copy weights from unrelated donor areas. "
				"Review the snap statistics and use Preview Transfer before continuing if the meshes are not intentional variants." ) );
		confirmation.setDetailedText( details );
		confirmation.setDefaultButton( QMessageBox::Cancel );
		if ( confirmation.exec() != QMessageBox::Yes )
			return index;

		auto serialize = [nif]( QByteArray & data ) {
			data.clear();
			QBuffer buffer( &data );
			return buffer.open( QIODevice::WriteOnly ) && nif->save( buffer );
		};
		auto restore = [nif]( const QByteArray & data ) {
			QBuffer buffer;
			buffer.setData( data );
			return buffer.open( QIODevice::ReadOnly ) && nif->load( buffer );
		};
		auto nodeCount = []( const NifModel * model ) {
			int count = 0;
			for ( int b = 0; b < model->getBlockCount(); b++ )
				if ( model->blockInherits( model->getBlockIndex( b ), "NiNode" ) ) count++;
			return count;
		};

		QByteArray before;
		if ( !serialize( before ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not capture the target before transfer." ) );
			return index;
		}
		int targetBlock = nif->getBlockNumber( index );
		int oldNodes = nodeCount( nif );
		int oldBones = riggingBoneNames( nif, index ).size();
		QUndoStack * undo = nif->undoStack;
		nif->undoStack = nullptr; // inner steps serialize, but only the outer command enters history
		QPersistentModelIndex target = index;

		riggingWorkflow.active = true;
		riggingWorkflow.donorFile = fileName;
		riggingWorkflow.donorShape = donorShape;
		riggingWorkflow.preparedWeights = preparedWeights;
		QString failedStep;
		auto runStep = [&]( Spell & step ) {
			riggingWorkflow.stepSucceeded = false;
			step.cast( nif, target );
			if ( !riggingWorkflow.stepSucceeded )
				failedStep = step.name();
			return riggingWorkflow.stepSucceeded;
		};

		spRiggingGenerateCustomizationRemapData generate;
		spRiggingImportBoneNodes importNodes;
		spRiggingBindExistingNodes bindBones;
		spRiggingTransferWeights transferWeights;
		// Face-sculpt transfer needs the original standard-skeleton snapshot, so
		// generate RemapData before replacing the weights. A standard-only donor
		// has no alternate sculpt binding; generate after the write so the blob
		// reflects the exact float16 values NifModel packed into Vertex Data.
		bool completed = donorHasSculptBones
			? ( runStep( generate )
				&& runStep( importNodes )
				&& runStep( bindBones )
				&& runStep( transferWeights ) )
			: ( runStep( importNodes )
				&& runStep( bindBones )
				&& runStep( transferWeights )
				&& runStep( generate ) );

		riggingWorkflow = RiggingWorkflowState();
		if ( !completed ) {
			bool restored = restore( before );
			nif->undoStack = undo;
			QMessageBox::warning( nullptr, name(), restored
				? Spell::tr( "The \"%1\" step did not complete. The target was restored to its pre-transfer state." )
					.arg( failedStep )
				: Spell::tr( "The \"%1\" step failed and the target could not be restored automatically. "
					"Close this file without saving and reopen the original target." ).arg( failedStep ) );
			return nif->getBlockIndex( targetBlock );
		}

		QByteArray after;
		if ( !serialize( after ) ) {
			bool restored = restore( before );
			nif->undoStack = undo;
			QMessageBox::warning( nullptr, name(), restored
				? Spell::tr( "Could not capture the completed transfer. The target was restored." )
				: Spell::tr( "Could not capture the completed transfer or restore the target automatically. "
					"Close this file without saving and reopen the original target." ) );
			return nif->getBlockIndex( targetBlock );
		}
		nif->undoStack = undo;
		undo->push( new NifSnapshotCommand( nif, before, after,
			Spell::tr( "Transfer bones and weights from %1" ).arg( riggingDonorDisplayName( fileName ) ) ) );

		QModelIndex result = target;
		int remapBytes = 0;
		for ( int link : nif->getChildLinks( nif->getBlockNumber( result ) ) ) {
			QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
			if ( extra.isValid()
				&& nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
				remapBytes = nif->get<QByteArray>( extra, "Binary Data" ).size();
				break;
			}
		}
		int vertices = nif->rowCount( nif->getIndex( result, "Vertex Data" ) );
		QMessageBox::information( nullptr, name(),
			Spell::tr( "Completed the transfer from \"%1\" as one Undo step.\n\n"
				"Imported nodes: %2\nBound bones: %3\nTransferred vertices: %4\n"
				"CustomizationRemapData: %5 bytes" )
				.arg( riggingDonorDisplayName( fileName ) )
				.arg( qMax( 0, nodeCount( nif ) - oldNodes ) )
				.arg( qMax( 0, riggingBoneNames( nif, result ).size() - oldBones ) )
				.arg( vertices ).arg( remapBytes ) );
		return result;
	}
};

REGISTER_SPELL( spRiggingTransferBonesAndWeights )

// ---------------------------------------------------------------------------
// Build a _faceBones sibling from a standard-rigged mesh.
//
// The transformation itself is Transfer Bones and Weights with a faceBones
// donor - that spell already generates the RemapData snapshot FIRST when the
// donor carries sculpt bones, imports and binds the skin_bone_* nodes, and
// rolls back as a unit on failure. What it does not do is produce a separate
// file: it edits in place, so making a faceBones variant meant transferring,
// Save As, then undoing to recover the original.
//
// This runs the same transfer against a serialized COPY and writes the result
// out. The open document is never mutated, which is what makes a wrong donor
// free - the transfer can be run, judged and thrown away without an Undo or a
// reload.
// ---------------------------------------------------------------------------

//! Create a _faceBones.nif from a shape rigged to the standard skeleton.
class spRiggingCreateFaceBonesNif final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Create faceBones NIF..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	//! Produces a new document; the open one is not touched, so there is
	//! nothing to undo.
	bool undoable() const override final { return false; }

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !nif || nif->getBSVersion() != 130
			|| !riggingIsSkinnedShape( nif, index )
			|| !nif->isNiBlock( riggingSkinInstance( nif, index ), "BSSkin::Instance" )
			|| !nif->getIndex( index, "Vertex Data" ).isValid() )
			return false;
		// Already sculpt-bound: this mesh IS a faceBones mesh, and its
		// standard-skeleton binding is gone. Offering to build another from it
		// would snapshot sculpt weights as though they were the animation
		// skeleton's, which is the one thing RemapData must never contain.
		for ( const QString & bone : riggingBoneNames( nif, index ) )
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) )
				return false;
		return true;
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		if ( riggingWorkflow.active )
			return index;

		/* THE NAME IT WOULD TAKE, not a place to put it.
		 *
		 * Nothing is written here: the result goes into Loaded NIFs unsaved, so
		 * this is only what the row is called until someone saves it. Default to
		 * the sibling name Bethesda's own assets use —
		 * BaseFemaleHead.nif -> BaseFemaleHead_faceBones.nif — so Save As opens
		 * on the right folder with the right name already filled in.
		 */
		const QString sourcePath = nif->getFileInfo().absoluteFilePath();
		QString suggested = QStringLiteral( "Untitled_faceBones.nif" );
		if ( !sourcePath.isEmpty() ) {
			const QFileInfo info( sourcePath );
			suggested = info.absolutePath() + QLatin1Char( '/' )
				+ info.completeBaseName() + QStringLiteral( "_faceBones.nif" );
		}

		QByteArray original;
		{
			QBuffer buffer( &original );
			if ( !buffer.open( QIODevice::WriteOnly ) || !nif->save( buffer ) ) {
				QMessageBox::warning( nullptr, name(), Spell::tr( "Could not copy the current file." ) );
				return index;
			}
		}
		NifModel work;
		{
			QBuffer buffer;
			buffer.setData( original );
			if ( !buffer.open( QIODevice::ReadOnly ) || !work.load( buffer ) ) {
				QMessageBox::warning( nullptr, name(), Spell::tr( "Could not reopen the copied file." ) );
				return index;
			}
		}

		const int targetBlock = nif->getBlockNumber( index );
		QModelIndex workTarget = work.getBlockIndex( targetBlock );
		if ( !workTarget.isValid() ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The selected shape could not be located in the copy." ) );
			return index;
		}
		const int bonesBefore = riggingBoneNames( &work, workTarget ).size();

		// Re-serialize the COPY rather than reusing `original` as the baseline:
		// a load/save round trip may reorder the string table, so comparing
		// against the source bytes could report a change that never happened.
		QByteArray before;
		auto capture = [&work]( QByteArray & out ) {
			out.clear();
			QBuffer buffer( &out );
			return buffer.open( QIODevice::WriteOnly ) && work.save( buffer );
		};
		if ( !capture( before ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not read back the copy." ) );
			return index;
		}

		/* The transfer spell pushes exactly one Undo command, so the copy needs
		 * a stack to push onto - it asserts nothing about whose stack it is.
		 * Discarded with the model.
		 */
		QUndoStack workStack;
		work.undoStack = &workStack;
		// Donor choice, space validation, the snap-quality report, the ordered
		// four steps and rollback-on-failure all live in there already.
		spRiggingTransferBonesAndWeights transfer;
		transfer.cast( &work, workTarget );
		work.undoStack = nullptr;

		QByteArray after;
		if ( !capture( after ) ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "Could not read back the transferred copy." ) );
			return index;
		}
		// Cancelling the donor chooser, the shape chooser or the confirmation
		// all land here having changed nothing. That is not an error and does
		// not deserve a second dialog on the way out.
		if ( after == before )
			return index;

		workTarget = work.getBlockIndex( targetBlock );
		if ( !workTarget.isValid() ) {
			QMessageBox::warning( nullptr, name(), Spell::tr( "The shape was lost during the transfer." ) );
			return index;
		}

		/* Judge the RESULT, not the stated intent. A donor rigged to the
		 * ordinary skeleton produces a perfectly good transfer that simply is
		 * not a faceBones mesh, and handing that over under a _faceBones name
		 * would be a lie the game finds later. Costs nothing to refuse: the
		 * result is still only bytes and the document was never touched.
		 */
		int sculptBones = 0;
		for ( const QString & bone : riggingBoneNames( &work, workTarget ) )
			if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) )
				sculptBones++;
		if ( sculptBones == 0 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "That donor contributed no skin_bone_* face-sculpt bones, so the result is not "
					"a faceBones mesh. Nothing was written and the open file is unchanged.\n\n"
					"Pick a donor that already has them - BaseFemaleHead_faceBones.nif or "
					"BaseMaleHead_faceBones.nif for human heads, or the matching _faceBones asset "
					"for a creature." ) );
			return index;
		}

		const QByteArray outRemap = riggingShapeBinaryExtra( &work, workTarget,
			QStringLiteral( "CustomizationRemapData" ) );
		const int remapBytes = outRemap.size();
		const int vertices = work.rowCount( work.getIndex( workTarget, "Vertex Data" ) );
		if ( remapBytes != vertices * 12 ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The result carries %1 bytes of CustomizationRemapData; %2 vertices need %3. "
					"Without a complete snapshot the mesh cannot map back to the animation skeleton, "
					"so it was thrown away." )
					.arg( remapBytes ).arg( vertices ).arg( vertices * 12 ) );
			return index;
		}

		/* INTO LOADED NIFS, NOT ONTO THE DISK.
		 *
		 * This used to ask for a path and write there, and the Loaded NIFs route
		 * had to hand it a temporary to build into and read the result back —
		 * which is what failed the moment that temporary could not be written,
		 * with a finished mesh in hand and nowhere to put it.
		 *
		 * A generated file has no natural home anyway: the mesh is what was asked
		 * for, and where it belongs is a decision for whoever saves it. So it
		 * arrives as a row that can be looked at, rendered, edited and then saved
		 * wherever it is wanted. `after` is the post-transfer serialization
		 * already captured above, so there is nothing to write and nothing to
		 * re-read.
		 */
		NifSkope * into = NifSkope::workspaceForNewDocuments( nif );
		if ( !into || !into->addWorkspaceDocumentFromMemory( after, suggested ) ) {
			QMessageBox::warning( nullptr, name(),
				Spell::tr( "The result could not be handed to Loaded NIFs, so it is gone. "
					"The open file is unchanged." ) );
			return index;
		}

		/* Report the NewBonesData situation from the result rather than warning
		 * generically. The block is needed only when the remap blob names a bone
		 * index past the end of the bone list, which this append-only pipeline
		 * never produces — but say so with the numbers instead of asserting it.
		 */
		const int outBones = riggingBoneNames( &work, workTarget ).size();
		const int highestIdx = riggingRemapMaxBoneIndex( outRemap );
		const QString newBonesNote = ( highestIdx < outBones )
			? Spell::tr( "No CustomizationRemapNewBonesData is needed: the highest bone index the "
				"remap blob uses is %1 and the bone list holds %2, so every index resolves. "
				"Vanilla meshes need that block because their bone list replaces the standard bones; "
				"this one appends, so nothing was dropped." ).arg( highestIdx ).arg( outBones )
			: Spell::tr( "This mesh DOES need CustomizationRemapNewBonesData — index %1 falls past "
				"the %2-bone list. Run Rigging ▸ Sync Remap New Bones on the new row." )
				.arg( highestIdx ).arg( outBones );

		QMessageBox done( QMessageBox::Information, name(),
			Spell::tr( "%1 is now in Loaded NIFs, unsaved. Right-click it there and choose "
				"Save As… to put it wherever you want it.\n\n"
				"Face-sculpt bones: %2\nSkin bones: %3 before, %4 after\n"
				"CustomizationRemapData: %5 bytes over %6 vertices\n\n"
				"The open file was not modified, and nothing was written to disk." )
				.arg( QFileInfo( suggested ).fileName() )
				.arg( sculptBones ).arg( bonesBefore ).arg( outBones )
				.arg( remapBytes ).arg( vertices ) );
		done.setInformativeText( newBonesNote
			+ Spell::tr( "\n\nValidate in game before shipping." ) );
		done.exec();
		return index;
	}
};

REGISTER_SPELL( spRiggingCreateFaceBonesNif )

// ---------------------------------------------------------------------------
// Manual FO4 weight painting. Brush sampling lives in GLView; these helpers
// produce deterministic, normalized four-slot records and apply one snapshot
// per completed mouse stroke.
// ---------------------------------------------------------------------------

struct RigPaintVertex
{
	int vertex = -1;
	std::array<float, 4> weights = {};
	std::array<quint8, 4> bones = {};
};

static FloatVector4 riggingWeightHeatColor( float weight )
{
	float w = qBound( 0.0f, weight, 1.0f );
	float r = 0.0f, g = 0.0f, b = 0.0f;
	if ( w < 0.25f ) {
		float t = w * 4.0f;
		g = t; b = 1.0f;
	} else if ( w < 0.5f ) {
		float t = ( w - 0.25f ) * 4.0f;
		g = 1.0f; b = 1.0f - t;
	} else if ( w < 0.75f ) {
		float t = ( w - 0.5f ) * 4.0f;
		r = t; g = 1.0f;
	} else {
		float t = ( w - 0.75f ) * 4.0f;
		r = 1.0f; g = 1.0f - t;
	}
	return FloatVector4( r, g, b, 0.82f );
}

static float riggingPaintStrokeAlpha( float brushAmount, float strength, int mode, bool accumulate )
{
	brushAmount = qMax( 0.0f, brushAmount );
	strength = qBound( 0.0f, strength, 1.0f );
	if ( !accumulate )
		return strength * qMin( brushAmount, 1.0f );
	if ( mode <= 1 )
		return strength * brushAmount; // Add/Subtract are deliberately allowed to build to the clamp.
	// Repeated Replace/Smooth dabs compound toward their target instead of
	// overshooting it. Fractional falloff acts as a fractional dab.
	return 1.0f - float( std::pow( qMax( 0.0f, 1.0f - strength ), brushAmount ) );
}

static bool riggingBuildPaintStroke( const NifModel * nif, const QModelIndex & shape,
	int selectedBone, const QMap<int, float> & brush, int mode, float paintWeight,
	float strength, bool accumulate, QVector<RigPaintVertex> & result, QString & error )
{
	result.clear();
	QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
	QStringList boneNames = riggingBoneNames( nif, shape );
	int nv = nif->rowCount( iVD );
	if ( !iVD.isValid() || nv <= 0 || selectedBone < 0 || selectedBone >= boneNames.size()
		|| selectedBone > 255 ) {
		error = Spell::tr( "The selected FO4 skin bone cannot be painted." );
		return false;
	}

	QVector<QMap<int, float>> source( nv );
	QVector<std::array<float, 4>> oldWeights( nv );
	QVector<std::array<quint8, 4>> oldBones( nv );
	for ( int vertex = 0; vertex < nv; vertex++ ) {
		QModelIndex iVertex = nif->getIndex( iVD, vertex );
		QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
		QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
		if ( !iW.isValid() || !iI.isValid()
			|| nif->rowCount( iW ) != 4 || nif->rowCount( iI ) != 4 ) {
			error = Spell::tr( "Vertex %1 does not have exactly four skin slots." ).arg( vertex );
			return false;
		}
		for ( int slot = 0; slot < 4; slot++ ) {
			float weight = qBound( 0.0f, nif->get<float>( nif->getIndex( iW, slot ) ), 1.0f );
			int bone = nif->get<quint8>( nif->getIndex( iI, slot ) );
			oldWeights[vertex][slot] = weight;
			oldBones[vertex][slot] = quint8( bone );
			if ( weight > 0.0f && bone >= 0 && bone < boneNames.size() )
				source[vertex][bone] += weight;
		}
	}

	QVector<QSet<int>> neighbours;
	if ( mode == 3 ) {
		neighbours.resize( nv );
		RigShape geometry = riggingReadShape( nif, shape );
		if ( !geometry.valid ) {
			error = Spell::tr( "The target topology could not be read for smoothing." );
			return false;
		}
		for ( const Triangle & triangle : geometry.tris ) {
			int v[3] = { triangle.v1(), triangle.v2(), triangle.v3() };
			for ( int edge = 0; edge < 3; edge++ ) {
				neighbours[v[edge]].insert( v[( edge + 1 ) % 3] );
				neighbours[v[( edge + 1 ) % 3]].insert( v[edge] );
			}
		}
	}

	paintWeight = qBound( 0.0f, paintWeight, 1.0f );
	strength = qBound( 0.0f, strength, 1.0f );
	for ( auto brushIt = brush.constBegin(); brushIt != brush.constEnd(); ++brushIt ) {
		int vertex = brushIt.key();
		if ( vertex < 0 || vertex >= nv )
			continue;
		float alpha = riggingPaintStrokeAlpha( brushIt.value(), strength, mode, accumulate );
		if ( alpha <= 0.0f )
			continue;

		QMap<int, float> weights = source.at( vertex );
		float current = weights.value( selectedBone, 0.0f );
		float target = current;
		if ( mode == 0 )
			target = qMin( 1.0f, current + paintWeight * alpha );
		else if ( mode == 1 )
			target = qMax( 0.0f, current - paintWeight * alpha );
		else if ( mode == 2 )
			target = current + ( paintWeight - current ) * alpha;
		else {
			float average = current;
			if ( !neighbours.at( vertex ).isEmpty() ) {
				average = 0.0f;
				for ( int neighbour : neighbours.at( vertex ) )
					average += source.at( neighbour ).value( selectedBone, 0.0f );
				average /= float( neighbours.at( vertex ).size() );
			}
			target = current + ( average - current ) * alpha;
		}
		target = qBound( 0.0f, target, 1.0f );

		float otherSum = 0.0f;
		for ( auto it = weights.constBegin(); it != weights.constEnd(); ++it )
			if ( it.key() != selectedBone ) otherSum += it.value();
		if ( otherSum <= 1.0e-8f ) {
			// A vertex must remain normalized. A sole influence cannot be reduced
			// until another bone is added to it.
			weights.clear();
			weights[selectedBone] = 1.0f;
		} else {
			float otherScale = ( 1.0f - target ) / otherSum;
			for ( auto it = weights.begin(); it != weights.end(); ++it )
				if ( it.key() != selectedBone ) it.value() *= otherScale;
			if ( target > 1.0e-8f ) weights[selectedBone] = target;
			else weights.remove( selectedBone );
		}

		QVector<QPair<int, float>> ordered;
		for ( auto it = weights.constBegin(); it != weights.constEnd(); ++it )
			if ( it.value() > 1.0e-8f ) ordered.append( qMakePair( it.key(), it.value() ) );
		std::sort( ordered.begin(), ordered.end(), []( const auto & a, const auto & b ) {
			return a.second != b.second ? a.second > b.second : a.first < b.first;
		} );
		if ( ordered.size() > 4 ) ordered.resize( 4 );
		float sum = 0.0f;
		for ( const auto & influence : ordered ) sum += influence.second;
		if ( sum <= 1.0e-8f )
			continue;

		RigPaintVertex painted;
		painted.vertex = vertex;
		for ( int slot = 0; slot < ordered.size(); slot++ ) {
			painted.weights[slot] = ordered.at( slot ).second / sum;
			painted.bones[slot] = quint8( ordered.at( slot ).first );
		}
		bool changed = false;
		for ( int slot = 0; slot < 4; slot++ )
			changed = changed || painted.bones[slot] != oldBones.at( vertex )[slot]
				|| std::fabs( painted.weights[slot] - oldWeights.at( vertex )[slot] ) > 1.0e-7f;
		if ( changed ) result.append( painted );
	}
	return true;
}

//! The L/R counterpart of a bone name for mirrored painting (Blender's
//! vertex-group flipping): swaps Left/Right words, FO4-style L/R prefixes
//! (LArm_/RArm_, LLeg_/RLeg_) and _L/_R side suffixes. Returns the input
//! unchanged when no side marker is recognized.
static QString riggingFlipBoneName( const QString & name )
{
	auto swapWord = []( QString s, const QString & a, const QString & b ) {
		const int ia = s.indexOf( a ), ib = s.indexOf( b );
		if ( ia >= 0 && ( ib < 0 || ia < ib ) )
			s.replace( ia, a.size(), b );
		else if ( ib >= 0 )
			s.replace( ib, b.size(), a );
		return s;
	};
	if ( name.contains( QLatin1String( "Left" ) ) || name.contains( QLatin1String( "Right" ) ) )
		return swapWord( name, QStringLiteral( "Left" ), QStringLiteral( "Right" ) );
	// FO4 facial/segment style: an "_L_" / "_R_" infix segment
	// (skin_bone_L_Cheek <-> skin_bone_R_Cheek)
	if ( name.contains( QLatin1String( "_L_" ) ) || name.contains( QLatin1String( "_R_" ) ) )
		return swapWord( name, QStringLiteral( "_L_" ), QStringLiteral( "_R_" ) );
	if ( name.contains( QLatin1String( "left" ) ) || name.contains( QLatin1String( "right" ) ) )
		return swapWord( name, QStringLiteral( "left" ), QStringLiteral( "right" ) );
	// FO4 skeleton style: leading L/R followed by an uppercase letter
	// (LArm_ForeArm1, RLeg_Calf) — "Lung"/"Leg" style names don't match
	if ( name.size() >= 2 && name.at( 1 ).isUpper() ) {
		if ( name.startsWith( QLatin1Char( 'L' ) ) )
			return QStringLiteral( "R" ) + name.mid( 1 );
		if ( name.startsWith( QLatin1Char( 'R' ) ) )
			return QStringLiteral( "L" ) + name.mid( 1 );
	}
	// side suffixes / segments: "_L", "_R", ".L", ".R", " L", " R"
	for ( const char sep : { '_', '.', ' ' } ) {
		const QString sl = QString( sep ) + QLatin1String( "L" );
		const QString sr = QString( sep ) + QLatin1String( "R" );
		if ( name.endsWith( sl ) )
			return name.left( name.size() - 1 ) + QLatin1String( "R" );
		if ( name.endsWith( sr ) )
			return name.left( name.size() - 1 ) + QLatin1String( "L" );
	}
	return name;
}

//! Exported wrapper so the Pose Manager's X-mirror can reuse the L/R name flip.
QString wwFlipBoneName( const QString & name )
{
	return riggingFlipBoneName( name );
}

static int riggingApplyPaintStroke( NifModel * nif, const QModelIndex & shape,
	int selectedBone, const QMap<int, float> & brush, int mode, float paintWeight,
	float strength, bool accumulate, bool & boundsUpdated, QString & error )
{
	QVector<RigPaintVertex> changes;
	if ( !riggingBuildPaintStroke( nif, shape, selectedBone, brush, mode,
		paintWeight, strength, accumulate, changes, error ) )
		return -1;
	if ( changes.isEmpty() )
		return 0;

	QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
	QModelIndex remap;
	for ( int link : nif->getChildLinks( nif->getBlockNumber( shape ) ) ) {
		QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
		if ( extra.isValid()
			&& nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
			remap = extra;
			break;
		}
	}
	bool sculptSkin = false;
	for ( const QString & bone : riggingBoneNames( nif, shape ) )
		if ( bone.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) ) sculptSkin = true;

	bool writesOk = true;
	boundsUpdated = false;
	QStringList modeNames = { Spell::tr( "Add" ), Spell::tr( "Subtract" ),
		Spell::tr( "Replace" ), Spell::tr( "Smooth" ) };
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "%1 weights on %2 vertices" )
		.arg( modeNames.value( mode, Spell::tr( "Paint" ) ) ).arg( changes.size() ), [&]() {
		bool previousHold = nif->holdUpdates( true );
		for ( const RigPaintVertex & painted : changes ) {
			QModelIndex iVertex = nif->getIndex( iVD, painted.vertex );
			QModelIndex iW = nif->getIndex( iVertex, "Bone Weights" );
			QModelIndex iI = nif->getIndex( iVertex, "Bone Indices" );
			for ( int slot = 0; slot < 4; slot++ ) {
				writesOk = nif->set<float>( nif->getIndex( iW, slot ), painted.weights[slot] ) && writesOk;
				writesOk = nif->set<quint8>( nif->getIndex( iI, slot ), painted.bones[slot] ) && writesOk;
			}
		}
		boundsUpdated = spUpdateBounds::calculateBoneBounds( nif, QPersistentModelIndex( shape ) );
		// For standard-only skins the blob mirrors the live weights. Face-sculpt
		// skins intentionally retain the pre-transfer standard-skeleton snapshot.
		if ( remap.isValid() && !sculptSkin ) {
			QString remapError;
			QByteArray blob = riggingCustomizationRemapBlob( nif, shape, &remapError );
			writesOk = !blob.isEmpty() && nif->set<QByteArray>( remap, "Binary Data", blob ) && writesOk;
			if ( blob.isEmpty() && error.isEmpty() ) error = remapError;
		}
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk ) {
		if ( error.isEmpty() ) error = Spell::tr( "The weight stroke could not be stored as an Undo snapshot." );
		return -1;
	}
	return changes.size();
}

static bool riggingReadVertexColors( NifModel * nif, const QModelIndex & shape,
	QVector<Color4> & colors, QString & error )
{
	colors.clear();
	error.clear();
	if ( !nif || !nif->blockInherits( shape, "BSTriShape" ) ) {
		error = Spell::tr( "Vertex Paint currently requires a BSTriShape." );
		return false;
	}
	QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
	BSVertexDesc desc = nif->get<BSVertexDesc>( shape, "Vertex Desc" );
	if ( !iVD.isValid() || !desc.HasFlag( VertexAttribute::VA_COLOR ) ) {
		error = Spell::tr( "This mesh does not have an initialized Vertex Colors channel." );
		return false;
	}
	const int count = nif->rowCount( iVD );
	colors.reserve( count );
	for ( int vertex = 0; vertex < count; vertex++ ) {
		QModelIndex color = nif->getIndex( nif->getIndex( iVD, vertex ), "Vertex Colors" );
		if ( !color.isValid() ) {
			error = Spell::tr( "Vertex %1 has no readable Vertex Colors field." ).arg( vertex );
			colors.clear();
			return false;
		}
		colors.append( Color4( nif->get<ByteColor4>( color ) ) );
	}
	return true;
}

//! Row of `fieldName` inside a Vertex Data element, resolved once per loop —
//! rows are structurally identical (the model's shared-condition-cache
//! invariant) and getIndex(name) is a linear name scan per call, so the
//! per-vertex loops were paying two scans per vertex.
static int riggingVertexFieldRow( NifModel * nif, const QModelIndex & iVD, const char * fieldName )
{
	if ( !iVD.isValid() || nif->rowCount( iVD ) < 1 )
		return -1;
	QModelIndex f = nif->getIndex( nif->getIndex( iVD, 0 ), fieldName );
	return f.isValid() ? f.row() : -1;
}

//! Add the packed RGBA field to FO4 vertex records when necessary. Opaque white
//! is neutral for existing materials and gives both RGB and Alpha paint a safe
//! starting value. The descriptor resize and initialization are one Undo step.
static bool riggingEnsureVertexColors( NifModel * nif, const QModelIndex & shape, QString & error )
{
	error.clear();
	if ( !nif || !nif->blockInherits( shape, "BSTriShape" ) ) {
		error = Spell::tr( "Vertex Paint currently requires a BSTriShape." );
		return false;
	}
	BSVertexDesc desc = nif->get<BSVertexDesc>( shape, "Vertex Desc" );
	if ( desc.HasFlag( VertexAttribute::VA_COLOR ) )
		return true;

	bool writesOk = true;
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "Initialize vertex colors" ), [&]() {
		bool previousHold = nif->holdUpdates( true );
		desc.SetFlag( VertexAttribute::VA_COLOR );
		desc.ResetAttributeOffsets( nif->getBSVersion() );
		if ( nif->blockInherits( shape, "BSDynamicTriShape" ) )
			desc.MakeDynamic();
		writesOk = nif->set<BSVertexDesc>( shape, "Vertex Desc", desc ) && writesOk;
		const quint32 numVerts = nif->get<quint32>( shape, "Num Vertices" );
		const quint32 numTris = nif->get<quint32>( shape, "Num Triangles" );
		QModelIndex dataSize = nif->getIndex( shape, "Data Size" );
		if ( dataSize.isValid() )
			writesOk = nif->set<quint32>( dataSize, desc.GetVertexSize() * numVerts + 6U * numTris ) && writesOk;
		QModelIndex iVD = nif->getIndex( shape, "Vertex Data" );
		if ( iVD.isValid() )
			nif->updateArraySize( iVD );
		// holdUpdates defers header/link refresh but does NOT suppress the
		// per-leaf dataChanged (only the model state does): without Processing
		// this loop emitted one signal + dependent-condition sibling scan per
		// vertex — a 38k-signal storm. The desc/DataSize writes above stay
		// outside so their dependent-condition invalidation still runs.
		const int colorFieldRow = riggingVertexFieldRow( nif, iVD, "Vertex Colors" );
		nif->setState( BaseModel::Processing );
		for ( int vertex = 0; vertex < nif->rowCount( iVD ); vertex++ ) {
			QModelIndex color = ( colorFieldRow >= 0 )
				? nif->index( colorFieldRow, 0, nif->getIndex( iVD, vertex ) ) : QModelIndex();
			writesOk = color.isValid()
				&& nif->set<ByteColor4>( color, ByteColor4( FloatVector4( 1.0f ) ) ) && writesOk;
		}
		nif->restoreState();
		nif->dataChanged( shape, shape );
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk ) {
		error = Spell::tr( "The Vertex Colors channel could not be initialized as one Undo step." );
		return false;
	}
	return true;
}

static int riggingCommitVertexColors( NifModel * nif, const QModelIndex & shape,
	const QVector<Color4> & colors, const QSet<int> & changed, QString & error )
{
	error.clear();
	QModelIndex iVD = nif ? nif->getIndex( shape, "Vertex Data" ) : QModelIndex();
	if ( !iVD.isValid() || colors.size() != nif->rowCount( iVD ) ) {
		error = Spell::tr( "The vertex-color stroke no longer matches the target mesh." );
		return -1;
	}
	QVector<int> ordered = changed.values();
	std::sort( ordered.begin(), ordered.end() );
	bool writesOk = true;
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "Paint vertex colors on %1 vertices" ).arg( ordered.size() ), [&]() {
		bool previousHold = nif->holdUpdates( true );
		// per-leaf signals off for the stroke (holdUpdates does not suppress
		// them — only the model state does); one span emit at the end, same
		// as riggingEnsureVertexColors
		const int colorFieldRow = riggingVertexFieldRow( nif, iVD, "Vertex Colors" );
		nif->setState( BaseModel::Processing );
		for ( int vertex : ordered ) {
			if ( vertex < 0 || vertex >= colors.size() ) continue;
			QModelIndex color = ( colorFieldRow >= 0 )
				? nif->index( colorFieldRow, 0, nif->getIndex( iVD, vertex ) ) : QModelIndex();
			writesOk = color.isValid()
				&& nif->set<ByteColor4>( color, ByteColor4( FloatVector4( colors.at( vertex ) ) ) ) && writesOk;
		}
		nif->restoreState();
		nif->dataChanged( shape, shape );
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk ) {
		error = Spell::tr( "The vertex-color stroke could not be stored as one Undo step." );
		return -1;
	}
	return ordered.size();
}

struct RiggingContextBoneRef
{
	int donorBlock = -1;
	int donorSlot = -1;
};

struct RiggingContextSegmentRef
{
	int donorBlock = -1;
	int segment = -1;
	int subsegment = -1;
};

//! Transfer one binary segment channel from one or more selected secondary
//! meshes. Each receiver face is compared with the complete donor surfaces;
//! membership is copied from the nearest donor face. Faces removed from the
//! active receiver channel safely fall back to Segment 0.
static int riggingTransferContextSegments( NifModel * nif, int targetBlock,
	int targetSegment, int targetSubsegment, const QVector<RiggingContextSegmentRef> & requested,
	QString & error )
{
	error.clear();
	QModelIndex targetIndex = nif->getBlockIndex( targetBlock );
	if ( !nif->blockInherits( targetIndex, "BSSubIndexTriShape" ) ) {
		error = Spell::tr( "The receiver is not a BSSubIndexTriShape." );
		return -1;
	}
	QVector<RigSegmentDefinition> definitions = riggingReadSegmentDefinitions( nif, targetIndex );
	if ( targetSegment < 0 || targetSegment >= definitions.size()
		|| ( targetSubsegment >= 0 && targetSubsegment >= definitions.at( targetSegment ).children.size() ) ) {
		error = Spell::tr( "The active receiver segment no longer exists." );
		return -1;
	}
	RigShape target = riggingReadShape( nif, targetIndex );
	Transform targetWorld;
	if ( !target.valid || !riggingNodeAbsoluteWorld( nif, targetBlock, targetWorld ) ) {
		error = Spell::tr( "The receiver geometry or transform could not be read." );
		return -1;
	}

	QMap<int, QVector<RiggingContextSegmentRef>> byDonor;
	for ( const RiggingContextSegmentRef & ref : requested )
		if ( ref.donorBlock >= 0 && ref.donorBlock != targetBlock && ref.segment >= 0 )
			byDonor[ref.donorBlock].append( ref );
	if ( byDonor.isEmpty() ) return 0;

	struct DonorFace { Vector3 a, b, c; bool member = false; };
	QVector<DonorFace> donorFaces;
	for ( auto donorIt = byDonor.constBegin(); donorIt != byDonor.constEnd(); ++donorIt ) {
		QModelIndex donorIndex = nif->getBlockIndex( donorIt.key() );
		if ( !nif->blockInherits( donorIndex, "BSSubIndexTriShape" ) ) {
			error = Spell::tr( "Secondary block %1 is not a BSSubIndexTriShape." ).arg( donorIt.key() );
			return -1;
		}
		RigShape donor = riggingReadShape( nif, donorIndex );
		Transform donorWorld;
		if ( !donor.valid || !riggingNodeAbsoluteWorld( nif, donorIt.key(), donorWorld ) ) {
			error = Spell::tr( "Secondary block %1 has unreadable geometry or transforms." ).arg( donorIt.key() );
			return -1;
		}
		QVector<int> segmentOf, subsegmentOf;
		riggingReadTriangleMembership( nif, donorIndex, segmentOf, subsegmentOf );
		for ( int triangle = 0; triangle < donor.tris.size(); triangle++ ) {
			const Triangle & tri = donor.tris.at( triangle );
			bool member = false;
			for ( const RiggingContextSegmentRef & ref : donorIt.value() ) {
				if ( segmentOf.value( triangle ) == ref.segment
					&& ( ref.subsegment < 0 || subsegmentOf.value( triangle ) == ref.subsegment ) ) {
					member = true;
					break;
				}
			}
			donorFaces.append( { donorWorld * donor.pos.at( tri.v1() ),
				donorWorld * donor.pos.at( tri.v2() ), donorWorld * donor.pos.at( tri.v3() ), member } );
		}
	}
	if ( donorFaces.isEmpty() ) {
		error = Spell::tr( "The selected donors contain no readable triangles." );
		return -1;
	}

	QVector<int> segmentOf, subsegmentOf;
	riggingReadTriangleMembership( nif, targetIndex, segmentOf, subsegmentOf );
	int changed = 0;
	for ( int triangle = 0; triangle < target.tris.size(); triangle++ ) {
		const Triangle & tri = target.tris.at( triangle );
		Vector3 center = targetWorld * ( ( target.pos.at( tri.v1() )
			+ target.pos.at( tri.v2() ) + target.pos.at( tri.v3() ) ) * ( 1.0f / 3.0f ) );
		float bestDistance = std::numeric_limits<float>::max();
		bool nearestMember = false;
		for ( const DonorFace & face : donorFaces ) {
			float bary[3];
			Vector3 closest = riggingClosestOnTri( center, face.a, face.b, face.c, bary );
			float distance = ( center - closest ).squaredLength();
			if ( distance < bestDistance ) {
				bestDistance = distance;
				nearestMember = face.member;
			}
		}
		const bool currentMember = segmentOf.value( triangle ) == targetSegment
			&& ( targetSubsegment < 0 || subsegmentOf.value( triangle ) == targetSubsegment );
		if ( nearestMember ) {
			if ( segmentOf[triangle] != targetSegment || subsegmentOf[triangle] != targetSubsegment ) changed++;
			segmentOf[triangle] = targetSegment;
			subsegmentOf[triangle] = targetSubsegment;
		} else if ( currentMember && ( segmentOf[triangle] != 0 || subsegmentOf[triangle] != -1 ) ) {
			segmentOf[triangle] = 0;
			subsegmentOf[triangle] = -1;
			changed++;
		}
	}
	if ( changed == 0 ) return 0;
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "Transfer binary segment membership on %1 face(s)" ).arg( changed ), [&]() {
		return riggingWriteSegmentLayout( nif, targetIndex, definitions, segmentOf, subsegmentOf, error );
	} );
	if ( !snapshot ) {
		if ( error.isEmpty() ) error = Spell::tr( "Segment membership could not be stored as one Undo step." );
		return -1;
	}
	return changed;
}

struct RiggingContextBoneCopy
{
	QString name;
	int node = -1;
	Vector3 sphereCenter;
	float sphereRadius = 0.0f;
	Transform transform;
};

//! Append selected bindings from secondary meshes in the current NIF to the
//! primary mesh. Donors are never modified. Requiring one shared skeleton root
//! makes the operation an exact binding copy rather than a scene-graph import.
static int riggingBindContextBones( NifModel * nif, int targetBlock,
	const QVector<RiggingContextBoneRef> & requested, QString & error )
{
	error.clear();
	QModelIndex iTargetShape = nif->getBlockIndex( targetBlock );
	QModelIndex iTargetSkin = riggingSkinInstance( nif, iTargetShape );
	QModelIndex iTargetBones = nif->getIndex( iTargetSkin, "Bones" );
	QModelIndex iTargetData = nif->getBlockIndex( nif->getLink( iTargetSkin, "Data" ) );
	QModelIndex iTargetList = nif->getIndex( iTargetData, "Bone List" );
	if ( nif->getBSVersion() != 130 || !riggingIsSkinnedShape( nif, iTargetShape )
		|| !nif->isNiBlock( iTargetSkin, "BSSkin::Instance" )
		|| !nif->isNiBlock( iTargetData, "BSSkin::BoneData" )
		|| !iTargetBones.isValid() || !iTargetList.isValid() ) {
		error = Spell::tr( "The primary receiver does not have complete FO4 BSSkin data." );
		return -1;
	}

	int targetCount = nif->rowCount( iTargetBones );
	if ( targetCount != nif->rowCount( iTargetList )
		|| nif->get<quint32>( iTargetSkin, "Num Bones" ) != quint32( targetCount )
		|| nif->get<quint32>( iTargetData, "Num Bones" ) != quint32( targetCount )
		|| targetCount > 256 || nif->get<quint32>( iTargetSkin, "Num Scales" ) != 0 ) {
		error = Spell::tr( "The receiver bone counts are inconsistent, exceed 256, or use unsupported BSSkin Scales." );
		return -1;
	}

	int targetSkinBlock = nif->getBlockNumber( iTargetSkin );
	int targetDataBlock = nif->getBlockNumber( iTargetData );
	int targetSkinOwners = 0, targetDataOwners = 0;
	for ( int b = 0; b < nif->getBlockCount(); b++ ) {
		QModelIndex iBlock = nif->getBlockIndex( b );
		if ( riggingIsTriShape( nif, iBlock ) && nif->getLink( iBlock, "Skin" ) == targetSkinBlock )
			targetSkinOwners++;
		if ( nif->isNiBlock( iBlock, "BSSkin::Instance" ) && nif->getLink( iBlock, "Data" ) == targetDataBlock )
			targetDataOwners++;
	}
	if ( targetSkinOwners != 1 || targetDataOwners != 1 ) {
		error = Spell::tr( "The receiver Skin or BoneData is shared; adding a binding would also alter another mesh." );
		return -1;
	}

	int targetRoot = nif->getLink( iTargetSkin, "Skeleton Root" );
	QSet<int> targetTree;
	riggingCollectNodeTree( nif, targetRoot, targetTree );
	if ( targetTree.isEmpty() ) {
		error = Spell::tr( "The receiver has no readable NiNode skeleton-root tree." );
		return -1;
	}

	QStringList targetNames = riggingBoneNames( nif, iTargetShape );
	QMap<QString, int> targetSlots;
	for ( int slot = 0; slot < targetNames.size(); slot++ ) {
		const QString & name = targetNames.at( slot );
		if ( name.isEmpty() ) {
			error = Spell::tr( "Receiver bone slot %1 is unnamed." ).arg( slot );
			return -1;
		}
		if ( targetSlots.contains( name ) ) {
			error = Spell::tr( "Receiver contains duplicate bone name '%1'." ).arg( name );
			return -1;
		}
		int node = nif->getLink( nif->getIndex( iTargetBones, slot ) );
		if ( !targetTree.contains( node ) || !nif->blockInherits( nif->getBlockIndex( node ), "NiNode" ) ) {
			error = Spell::tr( "Receiver bone '%1' is invalid or outside Skeleton Root." ).arg( name );
			return -1;
		}
		targetSlots.insert( name, slot );
	}

	QMap<int, QVector<int>> slotsByDonor;
	for ( const RiggingContextBoneRef & ref : requested )
		if ( ref.donorBlock >= 0 && ref.donorSlot >= 0 )
			slotsByDonor[ref.donorBlock].append( ref.donorSlot );
	if ( slotsByDonor.isEmpty() )
		return 0;

	QMap<QString, RiggingContextBoneCopy> additions;
	for ( auto donorIt = slotsByDonor.constBegin(); donorIt != slotsByDonor.constEnd(); ++donorIt ) {
		int donorBlock = donorIt.key();
		if ( donorBlock == targetBlock )
			continue;
		QModelIndex iDonorShape = nif->getBlockIndex( donorBlock );
		QModelIndex iDonorSkin = riggingSkinInstance( nif, iDonorShape );
		QModelIndex iDonorBones = nif->getIndex( iDonorSkin, "Bones" );
		QModelIndex iDonorData = nif->getBlockIndex( nif->getLink( iDonorSkin, "Data" ) );
		QModelIndex iDonorList = nif->getIndex( iDonorData, "Bone List" );
		if ( !riggingIsSkinnedShape( nif, iDonorShape )
			|| !nif->isNiBlock( iDonorSkin, "BSSkin::Instance" )
			|| !nif->isNiBlock( iDonorData, "BSSkin::BoneData" )
			|| !iDonorBones.isValid() || !iDonorList.isValid() ) {
			error = Spell::tr( "Secondary mesh at block %1 has incomplete FO4 BSSkin data." ).arg( donorBlock );
			return -1;
		}
		int donorCount = nif->rowCount( iDonorBones );
		if ( donorCount != nif->rowCount( iDonorList )
			|| nif->get<quint32>( iDonorSkin, "Num Bones" ) != quint32( donorCount )
			|| nif->get<quint32>( iDonorData, "Num Bones" ) != quint32( donorCount )
			|| donorCount > 256 || nif->get<quint32>( iDonorSkin, "Num Scales" ) != 0 ) {
			error = Spell::tr( "Secondary mesh at block %1 has inconsistent bone counts or unsupported scales." ).arg( donorBlock );
			return -1;
		}
		if ( nif->getLink( iDonorSkin, "Skeleton Root" ) != targetRoot ) {
			error = Spell::tr( "Secondary mesh at block %1 does not share the receiver's Skeleton Root." ).arg( donorBlock );
			return -1;
		}

		QStringList donorNames = riggingBoneNames( nif, iDonorShape );
		QMap<QString, int> donorSlots;
		for ( int slot = 0; slot < donorNames.size(); slot++ ) {
			const QString & name = donorNames.at( slot );
			if ( name.isEmpty() || donorSlots.contains( name ) ) {
				error = name.isEmpty()
					? Spell::tr( "Secondary block %1 has an unnamed bone at slot %2." ).arg( donorBlock ).arg( slot )
					: Spell::tr( "Secondary block %1 contains duplicate bone name '%2'." ).arg( donorBlock ).arg( name );
				return -1;
			}
			donorSlots.insert( name, slot );
		}

		int compared = 0;
		float maxDelta = 0.0f;
		for ( auto nameIt = donorSlots.constBegin(); nameIt != donorSlots.constEnd(); ++nameIt ) {
			auto targetIt = targetSlots.constFind( nameIt.key() );
			if ( targetIt == targetSlots.constEnd() )
				continue;
			int donorNode = nif->getLink( nif->getIndex( iDonorBones, nameIt.value() ) );
			int targetNode = nif->getLink( nif->getIndex( iTargetBones, targetIt.value() ) );
			if ( donorNode != targetNode ) {
				error = Spell::tr( "Shared bone '%1' resolves to different NiNodes." ).arg( nameIt.key() );
				return -1;
			}
			Transform donorTransform( nif, nif->getIndex( iDonorList, nameIt.value() ) );
			Transform targetTransform( nif, nif->getIndex( iTargetList, targetIt.value() ) );
			maxDelta = qMax( maxDelta, riggingTransformDelta( donorTransform, targetTransform ) );
			compared++;
		}
		if ( compared == 0 || maxDelta > 0.001f ) {
			error = compared == 0
				? Spell::tr( "Secondary block %1 has no shared bone for bind-space validation." ).arg( donorBlock )
				: Spell::tr( "Secondary block %1 has incompatible shared BoneData (delta %2)." )
					.arg( donorBlock ).arg( maxDelta, 0, 'g', 4 );
			return -1;
		}

		QSet<int> uniqueSlots;
		for ( int slot : donorIt.value() )
			uniqueSlots << slot;
		for ( int slot : uniqueSlots ) {
			if ( slot < 0 || slot >= donorCount ) {
				error = Spell::tr( "Secondary block %1 no longer has bone slot %2." ).arg( donorBlock ).arg( slot );
				return -1;
			}
			const QString & name = donorNames.at( slot );
			if ( targetSlots.contains( name ) )
				continue;
			int node = nif->getLink( nif->getIndex( iDonorBones, slot ) );
			if ( !targetTree.contains( node ) || !nif->blockInherits( nif->getBlockIndex( node ), "NiNode" ) ) {
				error = Spell::tr( "Donor bone '%1' is invalid or outside the shared Skeleton Root." ).arg( name );
				return -1;
			}
			QModelIndex sourceEntry = nif->getIndex( iDonorList, slot );
			QModelIndex sourceSphere = nif->getIndex( sourceEntry, "Bounding Sphere" );
			if ( !sourceEntry.isValid() || !sourceSphere.isValid() || !Transform::canConstruct( nif, sourceEntry ) ) {
				error = Spell::tr( "Donor BoneData for '%1' is incomplete." ).arg( name );
				return -1;
			}
			RiggingContextBoneCopy copy;
			copy.name = name;
			copy.node = node;
			copy.sphereCenter = nif->get<Vector3>( sourceSphere, "Center" );
			copy.sphereRadius = nif->get<float>( sourceSphere, "Radius" );
			copy.transform = Transform( nif, sourceEntry );
			if ( !std::isfinite( copy.sphereCenter.squaredLength() )
				|| !std::isfinite( copy.sphereRadius ) || copy.sphereRadius < 0.0f
				|| !std::isfinite( riggingTransformDelta( copy.transform, Transform() ) ) ) {
				error = Spell::tr( "Donor BoneData for '%1' contains non-finite values." ).arg( name );
				return -1;
			}
			if ( additions.contains( name ) ) {
				const RiggingContextBoneCopy & prior = additions.value( name );
				Vector3 centerDelta = prior.sphereCenter - copy.sphereCenter;
				if ( prior.node != copy.node || riggingTransformDelta( prior.transform, copy.transform ) > 0.001f
					|| centerDelta.squaredLength() > 1.0e-6f
					|| std::fabs( prior.sphereRadius - copy.sphereRadius ) > 0.001f ) {
					error = Spell::tr( "Selected donors disagree about binding data for bone '%1'." ).arg( name );
					return -1;
				}
			} else {
				additions.insert( name, copy );
			}
		}
	}

	if ( additions.isEmpty() )
		return 0;
	if ( targetCount + additions.size() > 256 ) {
		error = Spell::tr( "Adding %1 bones to the receiver's %2 would exceed the 256-bone limit." )
			.arg( additions.size() ).arg( targetCount );
		return -1;
	}

	const int newCount = targetCount + additions.size();
	bool changed = nifSnapshotOp( nif,
		Spell::tr( "Add %1 selected bone binding(s)" ).arg( additions.size() ), [&]() {
			QPersistentModelIndex pSkin = iTargetSkin;
			QPersistentModelIndex pData = iTargetData;
			bool previousHold = nif->holdUpdates( true );
			nif->set<quint32>( pSkin, "Num Bones", quint32( newCount ) );
			iTargetBones = nif->getIndex( pSkin, "Bones" );
			nif->updateArraySize( iTargetBones );
			nif->set<quint32>( pData, "Num Bones", quint32( newCount ) );
			iTargetList = nif->getIndex( pData, "Bone List" );
			nif->updateArraySize( iTargetList );

			int offset = 0;
			for ( auto it = additions.constBegin(); it != additions.constEnd(); ++it, ++offset ) {
				const RiggingContextBoneCopy & copy = it.value();
				int targetSlot = targetCount + offset;
				nif->setLink( nif->getIndex( iTargetBones, targetSlot ), copy.node );
				QModelIndex targetEntry = nif->getIndex( iTargetList, targetSlot );
				QModelIndex targetSphere = nif->getIndex( targetEntry, "Bounding Sphere" );
				nif->set<Vector3>( targetSphere, "Center", copy.sphereCenter );
				nif->set<float>( targetSphere, "Radius", copy.sphereRadius );
				copy.transform.writeBack( nif, targetEntry );
			}
			nif->holdUpdates( previousHold );
		} );
	if ( !changed ) {
		error = Spell::tr( "Could not create an Undo snapshot for the binding change." );
		return -1;
	}
	return additions.size();
}

//! Author a brand-new NiNode beside the active/template bone and append a new
//! zero-influence receiver binding. Name, node, and BSSkin structure are stored
//! together in one snapshot; no donor node is reused.
static int riggingAddNewReceiverBone( NifModel * nif, int targetBlock,
	int templateSlot, const QString & requestedName, QString & error )
{
	error.clear();
	const QString newName = requestedName.trimmed();
	QModelIndex shape = nif->getBlockIndex( targetBlock );
	QModelIndex skin = riggingSkinInstance( nif, shape );
	QModelIndex bones = nif->getIndex( skin, "Bones" );
	QModelIndex data = nif->getBlockIndex( nif->getLink( skin, "Data" ) );
	QModelIndex boneList = nif->getIndex( data, "Bone List" );
	if ( newName.isEmpty() || !nif->isNiBlock( skin, "BSSkin::Instance" )
		|| !nif->isNiBlock( data, "BSSkin::BoneData" )
		|| !bones.isValid() || !boneList.isValid() ) {
		error = Spell::tr( "A non-empty name and complete receiver BSSkin data are required." );
		return -1;
	}
	QStringList names = riggingBoneNames( nif, shape );
	for ( const QString & name : names )
		if ( name.compare( newName, Qt::CaseInsensitive ) == 0 ) {
			error = Spell::tr( "The receiver already contains a bone named '%1'." ).arg( newName );
			return -1;
		}
	const int count = nif->rowCount( bones );
	if ( count != nif->rowCount( boneList ) || count >= 256
		|| nif->get<quint32>( skin, "Num Bones" ) != quint32( count )
		|| nif->get<quint32>( data, "Num Bones" ) != quint32( count )
		|| templateSlot < 0 || templateSlot >= count ) {
		error = Spell::tr( "The receiver bone arrays are inconsistent, full, or have no valid template bone." );
		return -1;
	}
	int skinOwners = 0, dataOwners = 0;
	const int skinBlock = nif->getBlockNumber( skin );
	const int dataBlock = nif->getBlockNumber( data );
	for ( int block = 0; block < nif->getBlockCount(); block++ ) {
		QModelIndex candidate = nif->getBlockIndex( block );
		if ( riggingIsTriShape( nif, candidate ) && nif->getLink( candidate, "Skin" ) == skinBlock ) skinOwners++;
		if ( nif->isNiBlock( candidate, "BSSkin::Instance" )
			&& nif->getLink( candidate, "Data" ) == dataBlock ) dataOwners++;
	}
	if ( skinOwners != 1 || dataOwners != 1 ) {
		error = Spell::tr( "The receiver Skin or BoneData is shared; adding a binding would restructure another mesh." );
		return -1;
	}
	const int templateNode = nif->getLink( nif->getIndex( bones, templateSlot ) );
	QModelIndex sourceNode = nif->getBlockIndex( templateNode );
	QModelIndex sourceEntry = nif->getIndex( boneList, templateSlot );
	if ( !nif->blockInherits( sourceNode, "NiNode" ) || !Transform::canConstruct( nif, sourceNode )
		|| !Transform::canConstruct( nif, sourceEntry ) ) {
		error = Spell::tr( "The active receiver bone cannot be used as a transform template." );
		return -1;
	}
	const int parent = riggingSceneParent( nif, templateNode );
	if ( parent < 0 ) {
		error = Spell::tr( "The active bone must have exactly one NiNode parent before a sibling bone can be created." );
		return -1;
	}
	Transform nodeTransform( nif, sourceNode );
	Transform skinTransform( nif, sourceEntry );
	const quint32 flags = nif->get<quint32>( sourceNode, "Flags" );
	bool writesOk = true;
	int newNode = -1;
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "Add new receiver bone '%1'" ).arg( newName ), [&]() {
		QPersistentModelIndex pSkin = skin, pData = data;
		bool previousHold = nif->holdUpdates( true );
		QModelIndex created = nif->insertNiBlock( "NiNode", -1 );
		writesOk = created.isValid() && writesOk;
		if ( created.isValid() ) {
			nif->assignString( created, "Name", newName, false );
			writesOk = nif->set<quint32>( created, "Flags", flags ) && writesOk;
			nodeTransform.writeBack( nif, created );
			newNode = nif->getBlockNumber( created );
			writesOk = addLink( nif, nif->getBlockIndex( parent ), "Children", newNode ) && writesOk;
		}
		writesOk = nif->set<quint32>( pSkin, "Num Bones", quint32( count + 1 ) ) && writesOk;
		bones = nif->getIndex( pSkin, "Bones" );
		nif->updateArraySize( bones );
		writesOk = nif->set<quint32>( pData, "Num Bones", quint32( count + 1 ) ) && writesOk;
		boneList = nif->getIndex( pData, "Bone List" );
		nif->updateArraySize( boneList );
		if ( newNode >= 0 ) {
			writesOk = nif->setLink( nif->getIndex( bones, count ), newNode ) && writesOk;
			QModelIndex entry = nif->getIndex( boneList, count );
			QModelIndex sphere = nif->getIndex( entry, "Bounding Sphere" );
			writesOk = nif->set<Vector3>( sphere, "Center", Vector3() ) && writesOk;
			writesOk = nif->set<float>( sphere, "Radius", 0.0f ) && writesOk;
			skinTransform.writeBack( nif, entry );
		}
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk || newNode < 0 ) {
		error = Spell::tr( "The new NiNode and receiver binding could not be created as one Undo step." );
		return -1;
	}
	return count;
}

//! Remove selected receiver bindings and their vertex influences. Skeleton
//! NiNodes are intentionally retained because other shapes can share them.
//! The operation refuses to orphan a vertex with no remaining influence.
static int riggingRemoveContextBones( NifModel * nif, int targetBlock,
	const QSet<int> & requestedSlots, bool & boundsUpdated, QString & error )
{
	error.clear();
	boundsUpdated = false;
	QModelIndex shape = nif->getBlockIndex( targetBlock );
	QModelIndex skin = riggingSkinInstance( nif, shape );
	QModelIndex bones = nif->getIndex( skin, "Bones" );
	QModelIndex data = nif->getBlockIndex( nif->getLink( skin, "Data" ) );
	QModelIndex boneList = nif->getIndex( data, "Bone List" );
	QModelIndex vertexData = nif->getIndex( shape, "Vertex Data" );
	if ( nif->getBSVersion() != 130 || !riggingIsSkinnedShape( nif, shape )
		|| !nif->isNiBlock( skin, "BSSkin::Instance" )
		|| !nif->isNiBlock( data, "BSSkin::BoneData" )
		|| !bones.isValid() || !boneList.isValid() || !vertexData.isValid() ) {
		error = Spell::tr( "The receiver does not have complete FO4 BSSkin data." );
		return -1;
	}
	const int oldCount = nif->rowCount( bones );
	if ( oldCount != nif->rowCount( boneList )
		|| nif->get<quint32>( skin, "Num Bones" ) != quint32( oldCount )
		|| nif->get<quint32>( data, "Num Bones" ) != quint32( oldCount ) ) {
		error = Spell::tr( "The receiver bone counts are inconsistent." );
		return -1;
	}
	int skinOwners = 0, dataOwners = 0;
	const int skinBlock = nif->getBlockNumber( skin );
	const int dataBlock = nif->getBlockNumber( data );
	for ( int block = 0; block < nif->getBlockCount(); block++ ) {
		QModelIndex candidate = nif->getBlockIndex( block );
		if ( riggingIsTriShape( nif, candidate ) && nif->getLink( candidate, "Skin" ) == skinBlock )
			skinOwners++;
		if ( nif->isNiBlock( candidate, "BSSkin::Instance" )
			&& nif->getLink( candidate, "Data" ) == dataBlock ) dataOwners++;
	}
	if ( skinOwners != 1 || dataOwners != 1 ) {
		error = Spell::tr( "The receiver Skin or BoneData is shared; removing a binding would also restructure another mesh." );
		return -1;
	}
	QSet<int> remove;
	for ( int slot : requestedSlots )
		if ( slot >= 0 && slot < oldCount ) remove.insert( slot );
	if ( remove.isEmpty() )
		return 0;
	if ( remove.size() >= oldCount ) {
		error = Spell::tr( "A skinned receiver must retain at least one bone binding." );
		return -1;
	}
	QSet<int> removedNodeSet;
	for ( int slot : remove )
		removedNodeSet.insert( nif->getLink( nif->getIndex( bones, slot ) ) );
	QVector<int> removedNodes( removedNodeSet.begin(), removedNodeSet.end() );

	QVector<int> oldToNew( oldCount, -1 );
	QVector<RiggingContextBoneCopy> remaining;
	remaining.reserve( oldCount - remove.size() );
	QStringList names = riggingBoneNames( nif, shape );
	for ( int oldSlot = 0; oldSlot < oldCount; oldSlot++ ) {
		if ( remove.contains( oldSlot ) )
			continue;
		QModelIndex entry = nif->getIndex( boneList, oldSlot );
		QModelIndex sphere = nif->getIndex( entry, "Bounding Sphere" );
		if ( !entry.isValid() || !sphere.isValid() || !Transform::canConstruct( nif, entry ) ) {
			error = Spell::tr( "Receiver BoneData slot %1 is incomplete." ).arg( oldSlot );
			return -1;
		}
		oldToNew[oldSlot] = remaining.size();
		RiggingContextBoneCopy copy;
		copy.name = names.value( oldSlot );
		copy.node = nif->getLink( nif->getIndex( bones, oldSlot ) );
		copy.sphereCenter = nif->get<Vector3>( sphere, "Center" );
		copy.sphereRadius = nif->get<float>( sphere, "Radius" );
		copy.transform = Transform( nif, entry );
		remaining.append( copy );
	}

	QVector<RigPaintVertex> rewritten;
	rewritten.reserve( nif->rowCount( vertexData ) );
	for ( int vertex = 0; vertex < nif->rowCount( vertexData ); vertex++ ) {
		QModelIndex row = nif->getIndex( vertexData, vertex );
		QModelIndex weights = nif->getIndex( row, "Bone Weights" );
		QModelIndex indices = nif->getIndex( row, "Bone Indices" );
		if ( !weights.isValid() || !indices.isValid()
			|| nif->rowCount( weights ) != 4 || nif->rowCount( indices ) != 4 ) {
			error = Spell::tr( "Receiver vertex %1 does not have four skin slots." ).arg( vertex );
			return -1;
		}
		QMap<int, float> keep;
		for ( int influence = 0; influence < 4; influence++ ) {
			float weight = qBound( 0.0f, nif->get<float>( nif->getIndex( weights, influence ) ), 1.0f );
			int oldBone = nif->get<quint8>( nif->getIndex( indices, influence ) );
			if ( weight <= 1.0e-8f )
				continue;
			if ( oldBone < 0 || oldBone >= oldCount ) {
				error = Spell::tr( "Receiver vertex %1 references invalid bone slot %2." ).arg( vertex ).arg( oldBone );
				return -1;
			}
			if ( oldToNew.at( oldBone ) >= 0 )
				keep[oldToNew.at( oldBone )] += weight;
		}
		if ( keep.isEmpty() ) {
			error = Spell::tr( "Removing these bindings would leave vertex %1 with no bone influence. Transfer or reassign that weight first." ).arg( vertex );
			return -1;
		}
		QVector<QPair<int, float>> ordered;
		for ( auto it = keep.constBegin(); it != keep.constEnd(); ++it )
			ordered.append( qMakePair( it.key(), it.value() ) );
		std::sort( ordered.begin(), ordered.end(), []( const auto & a, const auto & b ) {
			return a.second != b.second ? a.second > b.second : a.first < b.first;
		} );
		if ( ordered.size() > 4 ) ordered.resize( 4 );
		float sum = 0.0f;
		for ( const auto & influence : ordered ) sum += influence.second;
		RigPaintVertex out;
		out.vertex = vertex;
		for ( int influence = 0; influence < ordered.size(); influence++ ) {
			out.bones[influence] = quint8( ordered.at( influence ).first );
			out.weights[influence] = ordered.at( influence ).second / sum;
		}
		rewritten.append( out );
	}

	QModelIndex remap;
	for ( int link : nif->getChildLinks( targetBlock ) ) {
		QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
		if ( extra.isValid() && nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
			remap = extra;
			break;
		}
	}
	bool sculptSkin = false;
	for ( const QString & name : names )
		if ( name.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) ) sculptSkin = true;
	QPersistentModelIndex persistentRemap = remap;
	bool writesOk = true;
	const int newCount = remaining.size();
	bool snapshot = nifSnapshotOp( nif, Spell::tr( "Remove %1 receiver bone binding(s)" ).arg( remove.size() ), [&]() {
		QPersistentModelIndex pSkin = skin, pData = data, pShape = shape;
		bool previousHold = nif->holdUpdates( true );
		writesOk = nif->set<quint32>( pSkin, "Num Bones", quint32( newCount ) ) && writesOk;
		bones = nif->getIndex( pSkin, "Bones" );
		nif->updateArraySize( bones );
		writesOk = nif->set<quint32>( pData, "Num Bones", quint32( newCount ) ) && writesOk;
		boneList = nif->getIndex( pData, "Bone List" );
		nif->updateArraySize( boneList );
		for ( int slot = 0; slot < remaining.size(); slot++ ) {
			const RiggingContextBoneCopy & copy = remaining.at( slot );
			writesOk = nif->setLink( nif->getIndex( bones, slot ), copy.node ) && writesOk;
			QModelIndex entry = nif->getIndex( boneList, slot );
			QModelIndex sphere = nif->getIndex( entry, "Bounding Sphere" );
			writesOk = nif->set<Vector3>( sphere, "Center", copy.sphereCenter ) && writesOk;
			writesOk = nif->set<float>( sphere, "Radius", copy.sphereRadius ) && writesOk;
			copy.transform.writeBack( nif, entry );
		}
		vertexData = nif->getIndex( pShape, "Vertex Data" );
		for ( const RigPaintVertex & out : rewritten ) {
			QModelIndex row = nif->getIndex( vertexData, out.vertex );
			QModelIndex weights = nif->getIndex( row, "Bone Weights" );
			QModelIndex indices = nif->getIndex( row, "Bone Indices" );
			for ( int influence = 0; influence < 4; influence++ ) {
				writesOk = nif->set<float>( nif->getIndex( weights, influence ), out.weights[influence] ) && writesOk;
				writesOk = nif->set<quint8>( nif->getIndex( indices, influence ), out.bones[influence] ) && writesOk;
			}
		}
		// A receiver-local leaf bone can be removed completely. Shared donor
		// nodes, parents with children, controller targets, etc. retain additional
		// parent links and are deliberately kept.
		std::sort( removedNodes.begin(), removedNodes.end(), std::greater<int>() );
		for ( int removedNode : removedNodes ) {
			if ( removedNode < 0 || removedNode >= nif->getBlockCount() ) continue;
			int sceneParent = riggingSceneParent( nif, removedNode );
			QList<int> parents = nif->getParentLinks( removedNode );
			if ( sceneParent >= 0 && parents.size() == 1 && parents.contains( sceneParent )
				&& nif->getLinkArray( nif->getBlockIndex( removedNode ), "Children" ).isEmpty() ) {
				delLink( nif, nif->getBlockIndex( sceneParent ), QStringLiteral( "Children" ), removedNode );
				nif->removeNiBlock( removedNode );
			}
		}
		boundsUpdated = spUpdateBounds::calculateBoneBounds( nif, QPersistentModelIndex( pShape ) );
		if ( persistentRemap.isValid() && !sculptSkin ) {
			QString remapError;
			QByteArray blob = riggingCustomizationRemapBlob( nif, pShape, &remapError );
			writesOk = !blob.isEmpty() && nif->set<QByteArray>( persistentRemap, "Binary Data", blob ) && writesOk;
			if ( blob.isEmpty() && error.isEmpty() ) error = remapError;
		}
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk ) {
		if ( error.isEmpty() ) error = Spell::tr( "The selected bindings could not be removed as an Undo step." );
		return -1;
	}
	return remove.size();
}

//! Project only the selected donor bone channels onto the receiver. When the
//! same bone is selected on several donor meshes, the closest donor surface is
//! chosen independently for each receiver vertex. Unselected receiver channels
//! are preserved, then the four strongest influences are normalized.
static int riggingTransferContextWeights( NifModel * nif, int targetBlock,
	const QVector<RiggingContextBoneRef> & requested, bool & boundsUpdated, QString & error )
{
	error.clear();
	boundsUpdated = false;
	QModelIndex targetIndex = nif->getBlockIndex( targetBlock );
	RigShape target = riggingReadShape( nif, targetIndex );
	if ( !target.valid || target.pos.isEmpty() || target.bones.isEmpty() ) {
		error = Spell::tr( "The primary receiver is not a readable skinned FO4 shape." );
		return -1;
	}
	QMap<QString, int> targetSlots;
	for ( int slot = 0; slot < target.bones.size(); slot++ ) {
		const QString & name = target.bones.at( slot );
		if ( name.isEmpty() || targetSlots.contains( name ) ) {
			error = name.isEmpty() ? Spell::tr( "Receiver bone slot %1 is unnamed." ).arg( slot )
				: Spell::tr( "Receiver contains duplicate bone name '%1'." ).arg( name );
			return -1;
		}
		targetSlots.insert( name, slot );
	}

	QMap<int, QSet<int>> slotsByDonor;
	for ( const RiggingContextBoneRef & ref : requested )
		if ( ref.donorBlock >= 0 && ref.donorBlock != targetBlock && ref.donorSlot >= 0 )
			slotsByDonor[ref.donorBlock].insert( ref.donorSlot );
	if ( slotsByDonor.isEmpty() )
		return 0;

	const int vertices = target.pos.size();
	QVector<QMap<QString, float>> replacement( vertices );
	QVector<QMap<QString, float>> bestDistance( vertices );
	QSet<QString> selectedNames;
	QModelIndex targetSkin = riggingSkinInstance( nif, targetIndex );
	int targetRoot = nif->getLink( targetSkin, "Skeleton Root" );
	for ( auto donorIt = slotsByDonor.constBegin(); donorIt != slotsByDonor.constEnd(); ++donorIt ) {
		QModelIndex donorIndex = nif->getBlockIndex( donorIt.key() );
		RigShape donor = riggingReadShape( nif, donorIndex );
		if ( !donor.valid ) {
			error = Spell::tr( "Secondary mesh at block %1 is not a readable skinned FO4 shape." ).arg( donorIt.key() );
			return -1;
		}
		QModelIndex donorSkin = riggingSkinInstance( nif, donorIndex );
		Transform targetSpace, donorSpace;
		int donorRoot = nif->getLink( donorSkin, "Skeleton Root" );
		if ( donorRoot != targetRoot
			|| !riggingNodeWorld( nif, targetBlock, targetRoot, targetSpace )
			|| !riggingNodeWorld( nif, donorIt.key(), donorRoot, donorSpace )
			|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f ) {
			error = Spell::tr( "Secondary mesh at block %1 is not in the receiver's skeleton-root-relative space." ).arg( donorIt.key() );
			return -1;
		}
		QSet<QString> donorNames;
		for ( int slot : donorIt.value() ) {
			if ( slot < 0 || slot >= donor.bones.size() || donor.bones.at( slot ).isEmpty() ) {
				error = Spell::tr( "Secondary block %1 no longer has the selected bone slot %2." ).arg( donorIt.key() ).arg( slot );
				return -1;
			}
			const QString & name = donor.bones.at( slot );
			if ( !targetSlots.contains( name ) ) {
				error = Spell::tr( "Receiver is not bound to '%1'. Add the selected binding before transferring its weights." ).arg( name );
				return -1;
			}
			donorNames.insert( name );
			selectedNames.insert( name );
		}

		QVector<float> snap;
		bool cancelled = false;
		auto mapped = riggingTransferWithProgress( donor, target.pos,
			Spell::tr( "Transfer Selected Weights - block %1" ).arg( donorIt.key() ), &snap, &cancelled );
		if ( cancelled ) {
			error = Spell::tr( "Selected-bone weight transfer was cancelled. Nothing was changed." );
			return -1;
		}
		if ( mapped.size() != vertices || snap.size() != vertices ) {
			error = Spell::tr( "The selected donor surface could not be mapped completely." );
			return -1;
		}
		for ( int vertex = 0; vertex < vertices; vertex++ ) {
			QMap<QString, float> mappedWeights;
			for ( const auto & influence : mapped.at( vertex ) )
				mappedWeights[influence.first] += influence.second;
			for ( const QString & name : donorNames ) {
				auto prior = bestDistance[vertex].constFind( name );
				if ( prior == bestDistance[vertex].constEnd() || snap.at( vertex ) < prior.value() ) {
					bestDistance[vertex][name] = snap.at( vertex );
					replacement[vertex][name] = mappedWeights.value( name, 0.0f );
				}
			}
		}
	}
	if ( selectedNames.isEmpty() )
		return 0;

	QModelIndex vertexData = nif->getIndex( targetIndex, "Vertex Data" );
	QVector<RigPaintVertex> changes;
	for ( int vertex = 0; vertex < nif->rowCount( vertexData ); vertex++ ) {
		QModelIndex row = nif->getIndex( vertexData, vertex );
		QModelIndex iWeights = nif->getIndex( row, "Bone Weights" );
		QModelIndex iIndices = nif->getIndex( row, "Bone Indices" );
		if ( !iWeights.isValid() || !iIndices.isValid()
			|| nif->rowCount( iWeights ) != 4 || nif->rowCount( iIndices ) != 4 ) {
			error = Spell::tr( "Receiver vertex %1 does not have four skin slots." ).arg( vertex );
			return -1;
		}
		QMap<int, float> weights;
		std::array<float, 4> oldWeights = {};
		std::array<quint8, 4> oldBones = {};
		for ( int influence = 0; influence < 4; influence++ ) {
			float weight = qBound( 0.0f, nif->get<float>( nif->getIndex( iWeights, influence ) ), 1.0f );
			int bone = nif->get<quint8>( nif->getIndex( iIndices, influence ) );
			oldWeights[influence] = weight;
			oldBones[influence] = quint8( bone );
			if ( weight > 1.0e-8f && bone >= 0 && bone < target.bones.size() )
				weights[bone] += weight;
		}
		for ( const QString & name : selectedNames ) {
			int slot = targetSlots.value( name, -1 );
			float value = replacement.value( vertex ).value( name, 0.0f );
			if ( value > 1.0e-8f ) weights[slot] = value;
			else weights.remove( slot );
		}
		QVector<QPair<int, float>> ordered;
		for ( auto it = weights.constBegin(); it != weights.constEnd(); ++it )
			if ( it.value() > 1.0e-8f ) ordered.append( qMakePair( it.key(), it.value() ) );
		std::sort( ordered.begin(), ordered.end(), []( const auto & a, const auto & b ) {
			return a.second != b.second ? a.second > b.second : a.first < b.first;
		} );
		if ( ordered.size() > 4 ) ordered.resize( 4 );
		float sum = 0.0f;
		for ( const auto & influence : ordered ) sum += influence.second;
		if ( sum <= 1.0e-8f ) {
			error = Spell::tr( "The selected transfer would leave receiver vertex %1 without an influence." ).arg( vertex );
			return -1;
		}
		RigPaintVertex out;
		out.vertex = vertex;
		for ( int influence = 0; influence < ordered.size(); influence++ ) {
			out.bones[influence] = quint8( ordered.at( influence ).first );
			out.weights[influence] = ordered.at( influence ).second / sum;
		}
		bool changed = false;
		for ( int influence = 0; influence < 4; influence++ )
			changed = changed || out.bones[influence] != oldBones[influence]
				|| std::fabs( out.weights[influence] - oldWeights[influence] ) > 1.0e-7f;
		if ( changed ) changes.append( out );
	}
	if ( changes.isEmpty() )
		return 0;

	QModelIndex remap;
	for ( int link : nif->getChildLinks( targetBlock ) ) {
		QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
		if ( extra.isValid() && nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
			remap = extra;
			break;
		}
	}
	bool sculptSkin = false;
	for ( const QString & name : target.bones )
		if ( name.startsWith( QStringLiteral( "skin_bone_" ), Qt::CaseInsensitive ) ) sculptSkin = true;
	bool writesOk = true;
	bool snapshot = nifSnapshotOp( nif,
		Spell::tr( "Transfer %1 selected bone channel(s) onto %2 vertices" )
			.arg( selectedNames.size() ).arg( changes.size() ), [&]() {
		bool previousHold = nif->holdUpdates( true );
		for ( const RigPaintVertex & out : changes ) {
			QModelIndex row = nif->getIndex( vertexData, out.vertex );
			QModelIndex iWeights = nif->getIndex( row, "Bone Weights" );
			QModelIndex iIndices = nif->getIndex( row, "Bone Indices" );
			for ( int influence = 0; influence < 4; influence++ ) {
				writesOk = nif->set<float>( nif->getIndex( iWeights, influence ), out.weights[influence] ) && writesOk;
				writesOk = nif->set<quint8>( nif->getIndex( iIndices, influence ), out.bones[influence] ) && writesOk;
			}
		}
		boundsUpdated = spUpdateBounds::calculateBoneBounds( nif, QPersistentModelIndex( targetIndex ) );
		if ( remap.isValid() && !sculptSkin ) {
			QString remapError;
			QByteArray blob = riggingCustomizationRemapBlob( nif, targetIndex, &remapError );
			writesOk = !blob.isEmpty() && nif->set<QByteArray>( remap, "Binary Data", blob ) && writesOk;
			if ( blob.isEmpty() && error.isEmpty() ) error = remapError;
		}
		nif->holdUpdates( previousHold );
	} );
	if ( !snapshot || !writesOk ) {
		if ( error.isEmpty() ) error = Spell::tr( "The selected donor weights could not be stored as an Undo step." );
		return -1;
	}
	return changes.size();
}

//! Build the Rigging workspace manager. It deliberately invokes registered
//! spells through NifSkope::castSpell so the menu, context menu, and workspace
//! share one implementation and one undo/selection path.
QDockWidget * tlCreateRiggingManagerDock( NifModel * nif, QMainWindow * mw, GLView * ogl )
{
	auto * dock = new QDockWidget( QObject::tr( "Rigging Manager" ), mw );
	dock->setObjectName( QStringLiteral( "RiggingManagerDock" ) );
	dock->setAllowedAreas( Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea );

	auto * panel = new QWidget( dock );
	auto * layout = new QVBoxLayout( panel );
	layout->setContentsMargins( 6, 6, 6, 6 );
	layout->setSpacing( 5 );

	auto * targetHeading = wwHeading( QObject::tr( "Primary receiver mesh" ), panel );

	layout->addWidget( targetHeading );
	auto * targetStatus = new QLabel( QObject::tr( "Select a skinned FO4 BSTriShape." ), panel );
	targetStatus->setWordWrap( true );
	layout->addWidget( targetStatus );

	auto * contextGroup = new QGroupBox( QObject::tr( "Selected-mesh bone transfer" ), panel );
	contextGroup->setObjectName( QStringLiteral( "RiggingContextBoneTransferGroup" ) );
	contextGroup->setSizePolicy( QSizePolicy::Preferred, QSizePolicy::Maximum );
	auto * contextLayout = new QVBoxLayout( contextGroup );
	contextLayout->setContentsMargins( 6, 8, 6, 6 );
	contextLayout->setSpacing( 5 );
	auto * boneFilterRow = new QHBoxLayout;
	boneFilterRow->setSpacing( 5 );
	auto * boneSearch = new QLineEdit( contextGroup );
	boneSearch->setObjectName( QStringLiteral( "RiggingBoneSearch" ) );
	boneSearch->setClearButtonEnabled( true );
	boneSearch->setPlaceholderText( QObject::tr( "Search receiver and donor bones..." ) );
	boneSearch->setToolTip( QObject::tr( "Filter both bone lists by bone or donor mesh name" ) );
	boneFilterRow->addWidget( boneSearch, 1 );
	auto * boneKindFilter = new QComboBox( contextGroup );
	boneKindFilter->setObjectName( QStringLiteral( "RiggingBoneKindFilter" ) );
	boneKindFilter->addItems( { QObject::tr( "All" ), QObject::tr( "Bones" ), QObject::tr( "Segments" ) } );
	boneKindFilter->setToolTip( QObject::tr( "Show all rows, only skin bones, or only segments and subsegments" ) );
	boneKindFilter->setSizeAdjustPolicy( QComboBox::AdjustToContents );
	boneFilterRow->addWidget( boneKindFilter );
	contextLayout->addLayout( boneFilterRow );

	auto * contextTrees = new QHBoxLayout;
	contextTrees->setSpacing( 5 );
	auto * donorTree = new QTreeWidget( contextGroup );
	donorTree->setObjectName( QStringLiteral( "RiggingContextDonorBoneTree" ) );
	donorTree->setHeaderLabels( { QObject::tr( "Donor bones & segments" ), QObject::tr( "State" ) } );
	donorTree->setRootIsDecorated( true );
	donorTree->setUniformRowHeights( true );
	donorTree->setAlternatingRowColors( true );
	donorTree->setSelectionMode( QAbstractItemView::ExtendedSelection );
	donorTree->setSelectionBehavior( QAbstractItemView::SelectRows );
	donorTree->setContextMenuPolicy( Qt::CustomContextMenu );
	donorTree->setDragEnabled( true );
	donorTree->setDragDropMode( QAbstractItemView::DragOnly );
	donorTree->setDefaultDropAction( Qt::CopyAction );
	donorTree->header()->setSectionResizeMode( 0, QHeaderView::Stretch );
	donorTree->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents );
	donorTree->setMinimumHeight( 135 );
	donorTree->setMaximumHeight( 185 );
	donorTree->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	contextTrees->addWidget( donorTree, 1 );

	auto * contextBindButton = new QPushButton( QObject::tr( "Add selected  →" ), contextGroup );
	contextBindButton->setObjectName( QStringLiteral( "RiggingContextBindBonesButton" ) );
	contextBindButton->setEnabled( false );
	contextBindButton->setToolTip( QObject::tr(
		"Add the selected donor bindings to the receiver as one Undo step; donors are not changed" ) );
	auto * boneTree = new RiggingBoneDropTree( contextGroup );
	boneTree->setObjectName( QStringLiteral( "RiggingBoneTree" ) );
	boneTree->setHeaderLabels( { QObject::tr( "# / ID" ), QObject::tr( "Receiver bones & segments" ) } );
	boneTree->setRootIsDecorated( true );
	boneTree->setUniformRowHeights( true );
	boneTree->setAlternatingRowColors( true );
	boneTree->setSelectionMode( QAbstractItemView::ExtendedSelection );
	boneTree->setSelectionBehavior( QAbstractItemView::SelectRows );
	boneTree->setEditTriggers( QAbstractItemView::NoEditTriggers );
	boneTree->setContextMenuPolicy( Qt::CustomContextMenu );
	boneTree->setAcceptDrops( true );
	boneTree->setDragDropMode( QAbstractItemView::DropOnly );
	boneTree->header()->setSectionResizeMode( 0, QHeaderView::ResizeToContents );
	boneTree->header()->setSectionResizeMode( 1, QHeaderView::Stretch );
	boneTree->setMinimumHeight( 135 );
	boneTree->setMaximumHeight( 185 );
	boneTree->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	contextTrees->addWidget( boneTree, 1 );
	donorTree->setItemDelegate( new RiggingBoneSelectionDelegate( donorTree ) );
	boneTree->setItemDelegate( new RiggingBoneSelectionDelegate( boneTree ) );
	contextLayout->addLayout( contextTrees );
	auto * contextBoneStatus = new QLabel( QObject::tr(
		"Select a primary mesh and one or more secondary donor meshes in the viewport." ), contextGroup );
	contextBoneStatus->setObjectName( QStringLiteral( "RiggingContextBoneStatus" ) );
	contextBoneStatus->setWordWrap( true );
	contextBoneStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	auto * contextActionRow = new QHBoxLayout;
	contextActionRow->addWidget( contextBoneStatus, 1 );
	contextActionRow->addWidget( contextBindButton );
	contextLayout->addLayout( contextActionRow );
	layout->addWidget( contextGroup );
	auto * weightMap = new QCheckBox( QObject::tr( "Show selected weights / segment faces" ), panel );
	weightMap->setObjectName( QStringLiteral( "RiggingWeightHeatmapToggle" ) );
	weightMap->setToolTip( QObject::tr(
		"Bones use a blue-to-red weight heatmap. Segments and subsegments use a binary grey/orange face overlay." ) );
	layout->addWidget( weightMap );
	auto * weightMapStatus = new QLabel( QObject::tr( "Select a skin bone or segment to inspect it." ), panel );
	weightMapStatus->setObjectName( QStringLiteral( "RiggingWeightHeatmapStatus" ) );
	weightMapStatus->setWordWrap( true );
	weightMapStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	layout->addWidget( weightMapStatus );

	auto * paintGroup = new QGroupBox( QObject::tr( "Manual weight painting" ), panel );
	paintGroup->setObjectName( QStringLiteral( "RiggingWeightPaintGroup" ) );
	auto * paintLayout = new QVBoxLayout( paintGroup );
	paintLayout->setContentsMargins( 6, 8, 6, 6 );
	paintLayout->setSpacing( 4 );
	auto * paintModeRow = new QHBoxLayout;
	paintModeRow->addWidget( new QLabel( QObject::tr( "Brush" ), paintGroup ) );
	auto * paintMode = new QComboBox( paintGroup );
	paintMode->setObjectName( QStringLiteral( "RiggingWeightPaintMode" ) );
	paintMode->addItems( { QObject::tr( "Add" ), QObject::tr( "Subtract" ),
		QObject::tr( "Replace" ), QObject::tr( "Smooth" ) } );
	paintModeRow->addWidget( paintMode, 1 );
	auto * paintButton = new QPushButton( QObject::tr( "Start Painting" ), paintGroup );
	paintButton->setObjectName( QStringLiteral( "RiggingWeightPaintButton" ) );
	paintButton->setCheckable( true );
	paintButton->setEnabled( false );
	paintModeRow->addWidget( paintButton );
	paintLayout->addLayout( paintModeRow );
	auto addPaintSlider = [=]( const QString & objectName, const QString & caption,
		int minimum, int maximum, int value, QSlider *& slider, QLabel *& valueLabel ) {
		auto * row = new QHBoxLayout;
		row->addWidget( new QLabel( caption, paintGroup ) );
		slider = new QSlider( Qt::Horizontal, paintGroup );
		slider->setObjectName( objectName );
		slider->setRange( minimum, maximum );
		slider->setValue( value );
		valueLabel = new QLabel( QString::number( value ), paintGroup );
		valueLabel->setMinimumWidth( 30 );
		valueLabel->setAlignment( Qt::AlignRight | Qt::AlignVCenter );
		row->addWidget( slider, 1 );
		row->addWidget( valueLabel );
		paintLayout->addLayout( row );
	};
	QSlider * paintWeight = nullptr, * paintStrength = nullptr, * paintRadius = nullptr;
	QLabel * paintWeightValue = nullptr, * paintStrengthValue = nullptr, * paintRadiusValue = nullptr;
	addPaintSlider( QStringLiteral( "RiggingWeightPaintWeight" ), QObject::tr( "Weight" ),
		0, 100, 100, paintWeight, paintWeightValue );
	addPaintSlider( QStringLiteral( "RiggingWeightPaintStrength" ), QObject::tr( "Strength" ),
		1, 100, 25, paintStrength, paintStrengthValue );
	addPaintSlider( QStringLiteral( "RiggingWeightPaintRadius" ), QObject::tr( "Radius" ),
		4, 200, 32, paintRadius, paintRadiusValue );
	auto * paintAccumulate = new QCheckBox( QObject::tr( "Accumulate" ), paintGroup );
	paintAccumulate->setObjectName( QStringLiteral( "RiggingWeightPaintAccumulate" ) );
	paintAccumulate->setToolTip( QObject::tr(
		"Build weight repeatedly while a stroke passes over the same vertex. When off, each vertex is capped to one brush application per LMB drag." ) );
	paintLayout->addWidget( paintAccumulate );
	auto * paintMirror = new QCheckBox( QObject::tr( "Mirror (X)" ), paintGroup );
	paintMirror->setObjectName( QStringLiteral( "RiggingWeightPaintMirror" ) );
	paintMirror->setToolTip( QObject::tr(
		"Also paint the position-mirrored vertices across local X. The mirrored half commits onto the L/R counterpart bone when one exists (LArm_/RArm_, Left/Right, _L/_R), otherwise onto the same bone." ) );
	paintLayout->addWidget( paintMirror );
	auto * paintStatus = new QLabel( QObject::tr( "Select a skin bone, then start painting in the viewport." ), paintGroup );
	paintStatus->setObjectName( QStringLiteral( "RiggingWeightPaintStatus" ) );
	paintStatus->setWordWrap( true );
	paintStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	paintLayout->addWidget( paintStatus );
	layout->addWidget( paintGroup );

	auto * segmentPaintGroup = new QGroupBox( QObject::tr( "Segment painting" ), panel );
	segmentPaintGroup->setObjectName( QStringLiteral( "RiggingSegmentPaintGroup" ) );
	auto * segmentPaintLayout = new QVBoxLayout( segmentPaintGroup );
	segmentPaintLayout->setContentsMargins( 6, 8, 6, 6 );
	segmentPaintLayout->setSpacing( 4 );
	auto * segmentPaintRow = new QHBoxLayout;
	segmentPaintRow->addWidget( new QLabel( QObject::tr( "Brush" ), segmentPaintGroup ) );
	auto * segmentPaintOperation = new QComboBox( segmentPaintGroup );
	segmentPaintOperation->setObjectName( QStringLiteral( "RiggingSegmentPaintOperation" ) );
	segmentPaintOperation->addItems( { QObject::tr( "Assign" ), QObject::tr( "Remove to Segment 0" ) } );
	segmentPaintRow->addWidget( segmentPaintOperation, 1 );
	auto * segmentPaintButton = new QPushButton( QObject::tr( "Start Painting" ), segmentPaintGroup );
	segmentPaintButton->setObjectName( QStringLiteral( "RiggingSegmentPaintButton" ) );
	segmentPaintButton->setCheckable( true );
	segmentPaintButton->setEnabled( false );
	segmentPaintRow->addWidget( segmentPaintButton );
	segmentPaintLayout->addLayout( segmentPaintRow );
	auto * segmentRadiusRow = new QHBoxLayout;
	segmentRadiusRow->addWidget( new QLabel( QObject::tr( "Radius" ), segmentPaintGroup ) );
	auto * segmentPaintRadius = new QSlider( Qt::Horizontal, segmentPaintGroup );
	segmentPaintRadius->setObjectName( QStringLiteral( "RiggingSegmentPaintRadius" ) );
	segmentPaintRadius->setRange( 4, 200 );
	segmentPaintRadius->setValue( 32 );
	auto * segmentPaintRadiusValue = new QLabel( QStringLiteral( "32 px" ), segmentPaintGroup );
	segmentRadiusRow->addWidget( segmentPaintRadius, 1 );
	segmentRadiusRow->addWidget( segmentPaintRadiusValue );
	segmentPaintLayout->addLayout( segmentRadiusRow );
	auto * segmentPaintStatus = new QLabel( QObject::tr(
		"Select a receiver segment or subsegment, then paint its binary face membership." ), segmentPaintGroup );
	segmentPaintStatus->setObjectName( QStringLiteral( "RiggingSegmentPaintStatus" ) );
	segmentPaintStatus->setWordWrap( true );
	segmentPaintStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	segmentPaintLayout->addWidget( segmentPaintStatus );
	layout->addWidget( segmentPaintGroup );

	auto * overlayGroup = new QGroupBox( QObject::tr( "Donor geometry overlay" ), panel );
	auto * overlayLayout = new QVBoxLayout( overlayGroup );
	overlayLayout->setContentsMargins( 6, 8, 6, 6 );
	overlayLayout->setSpacing( 4 );
	auto * overlayStatus = new QLabel( QObject::tr( "No donor geometry loaded." ), overlayGroup );
	overlayStatus->setObjectName( QStringLiteral( "RiggingDonorOverlayStatus" ) );
	overlayStatus->setWordWrap( true );
	overlayLayout->addWidget( overlayStatus );
	auto * overlayButtons = new QHBoxLayout;
	auto * loadOverlay = new QPushButton( QObject::tr( "Load Donor..." ), overlayGroup );
	loadOverlay->setObjectName( QStringLiteral( "RiggingLoadDonorOverlayButton" ) );
	auto * clearOverlayButton = new QPushButton( QObject::tr( "Clear" ), overlayGroup );
	clearOverlayButton->setObjectName( QStringLiteral( "RiggingClearDonorOverlayButton" ) );
	clearOverlayButton->setEnabled( false );
	overlayButtons->addWidget( loadOverlay );
	overlayButtons->addWidget( clearOverlayButton );
	overlayButtons->addStretch();
	overlayLayout->addLayout( overlayButtons );
	auto * overlayStyle = new QHBoxLayout;
	auto * overlayFilled = new QCheckBox( QObject::tr( "Filled" ), overlayGroup );
	overlayFilled->setObjectName( QStringLiteral( "RiggingDonorOverlayFilled" ) );
	overlayFilled->setChecked( true );
	auto * overlayWire = new QCheckBox( QObject::tr( "Wireframe" ), overlayGroup );
	overlayWire->setObjectName( QStringLiteral( "RiggingDonorOverlayWireframe" ) );
	overlayWire->setChecked( true );
	auto * opacityLabel = new QLabel( QObject::tr( "Opacity 24%" ), overlayGroup );
	auto * overlayOpacity = new QSlider( Qt::Horizontal, overlayGroup );
	overlayOpacity->setObjectName( QStringLiteral( "RiggingDonorOverlayOpacity" ) );
	overlayOpacity->setRange( 5, 80 );
	overlayOpacity->setValue( 24 );
	overlayOpacity->setToolTip( QObject::tr( "Transparency of the cyan donor surface" ) );
	overlayStyle->addWidget( overlayFilled );
	overlayStyle->addWidget( overlayWire );
	overlayStyle->addWidget( opacityLabel );
	overlayStyle->addWidget( overlayOpacity, 1 );
	overlayLayout->addLayout( overlayStyle );
	layout->addWidget( overlayGroup );

	auto * transferHeading = wwHeading( QObject::tr( "Donor transfer" ), panel );

	layout->addWidget( transferHeading );
	auto * primary = new QPushButton( QObject::tr( "Transfer Bones and Weights..." ), panel );
	primary->setObjectName( QStringLiteral( "RiggingTransferButton" ) );
	primary->setToolTip( QObject::tr( "Choose one donor and run remap generation, node import, binding, and weight transfer as one Undo step" ) );
	auto * primaryRow = new QHBoxLayout;
	primaryRow->addWidget( primary );
	primaryRow->addStretch();
	layout->addLayout( primaryRow );

	auto * quickRow = new QHBoxLayout;
	auto * compare = new QPushButton( QObject::tr( "Compare Bones..." ), panel );
	auto * preview = new QPushButton( QObject::tr( "Preview Transfer..." ), panel );
	auto * validate = new QPushButton( QObject::tr( "Validate FO4 Skin" ), panel );
	quickRow->addWidget( compare );
	quickRow->addWidget( preview );
	quickRow->addWidget( validate );
	quickRow->addStretch();
	layout->addLayout( quickRow );

	auto * advanced = new QGroupBox( QObject::tr( "Advanced steps" ), panel );
	advanced->setCheckable( true );
	advanced->setChecked( false );
	auto * advancedLayout = new QVBoxLayout( advanced );
	advancedLayout->setContentsMargins( 6, 8, 6, 6 );
	advancedLayout->setSpacing( 4 );
	auto * createSkin = new QPushButton( QObject::tr( "0. Create Skin (bind to node)..." ), advanced );
	createSkin->setToolTip( QObject::tr(
		"Phase 3B: give an entirely unskinned BSTriShape a complete FO4 skin (weight 1.0 to one node), so the donor pipeline below can run on it" ) );
	auto * rebind = new QPushButton( QObject::tr( "Rebind to Reference Skeleton..." ), advanced );
	rebind->setToolTip( QObject::tr(
		"Compare this skin with an explicit game skeleton, then optionally rebuild BoneData while preserving raw geometry" ) );
	auto * generate = new QPushButton( QObject::tr( "1. Generate CustomizationRemapData" ), advanced );
	auto * importNodes = new QPushButton( QObject::tr( "2. Import Donor Bone Nodes..." ), advanced );
	auto * bindBones = new QPushButton( QObject::tr( "3. Bind Donor Bones..." ), advanced );
	auto * transferWeights = new QPushButton( QObject::tr( "4. Transfer Weights (existing bones)..." ), advanced );
	// transfer options: persisted, read by riggingTransfer for EVERY entry
	// path (atomic flow and direct spells alike)
	/* A layout cannot be hidden, only a widget can — which is why the Mapping
	 * and Max Bones row stayed visible inside the collapsed Advanced box. It
	 * gets a host widget so it can go with the rest.
	 */
	auto * mappingHost = new QWidget( advanced );
	auto * mappingRow = new QHBoxLayout( mappingHost );
	mappingRow->setContentsMargins( 0, 0, 0, 0 );
	mappingRow->addWidget( new QLabel( QObject::tr( "Mapping" ), advanced ) );
	auto * mappingMode = new QComboBox( advanced );
	mappingMode->setObjectName( QStringLiteral( "RiggingMappingMode" ) );
	mappingMode->addItems( { QObject::tr( "Closest Face" ), QObject::tr( "Nearest Vertex" ) } );
	mappingMode->setToolTip( QObject::tr(
		"Closest Face blends the nearest donor triangle barycentrically (default). Nearest Vertex copies the nearest donor vertex's weights verbatim — best for identical or near-identical topology." ) );
	mappingRow->addWidget( mappingMode, 1 );
	mappingRow->addWidget( new QLabel( QObject::tr( "Max Bones" ), advanced ) );
	auto * maxInfluences = new QSpinBox( advanced );
	maxInfluences->setObjectName( QStringLiteral( "RiggingMaxInfluences" ) );
	maxInfluences->setRange( 1, 4 );
	maxInfluences->setToolTip( QObject::tr(
		"Cap the influences per vertex (FO4 stores up to 4). Lower caps re-normalize the strongest bones." ) );
	// Wave 179: the house scrub field like every other count in the panel, not native arrows
	maxInfluences->setMinimumWidth( 80 );
	maxInfluences->resize( 80, maxInfluences->height() );
	wwMakeScrubField( maxInfluences );
	mappingRow->addWidget( maxInfluences );
	{
		QSettings transferSettings;
		mappingMode->setCurrentIndex(
			std::clamp( transferSettings.value( "Rigging/MappingMode", 0 ).toInt(), 0, 1 ) );
		maxInfluences->setValue(
			std::clamp( transferSettings.value( "Rigging/MaxInfluences", 4 ).toInt(), 1, 4 ) );
	}
	QObject::connect( mappingMode, QOverload<int>::of( &QComboBox::currentIndexChanged ),
		panel, []( int idx ) { QSettings().setValue( "Rigging/MappingMode", idx ); } );
	QObject::connect( maxInfluences, QOverload<int>::of( &QSpinBox::valueChanged ),
		panel, []( int v ) { QSettings().setValue( "Rigging/MaxInfluences", v ); } );
	auto * hint = new QLabel( QObject::tr(
		"For inspection, repair, and partial files." ), advanced );
	hint->setWordWrap( true );
	hint->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	advancedLayout->addWidget( hint );
	advancedLayout->addWidget( createSkin );
	advancedLayout->addWidget( rebind );
	advancedLayout->addWidget( generate );
	advancedLayout->addWidget( importNodes );
	advancedLayout->addWidget( bindBones );
	advancedLayout->addWidget( transferWeights );
	advancedLayout->addWidget( mappingHost );
	/* Every child of the box, or the collapsed state is a lie.
	 *
	 * createSkin and the Mapping/Max Bones row were missing from this list, and
	 * the group defaults unchecked — so a fresh install showed a COLLAPSED
	 * "Advanced steps" box with "0. Create Skin (bind to node)…" and a pair of
	 * combo boxes still sitting inside it.
	 */
	const QList<QWidget *> advancedWidgets = { hint, createSkin, rebind, generate,
		importNodes, bindBones, transferWeights, mappingHost };
	for ( QWidget * widget : advancedWidgets )
		widget->setVisible( false );
	QObject::connect( advanced, &QGroupBox::toggled, panel, [=]( bool expanded ) {
		for ( QWidget * widget : advancedWidgets )
			widget->setVisible( expanded );
	} );
	layout->addWidget( advanced );

	/* ---- lane MORPHCYC1: the chargen preview clips (src/morphcycle.h).
	 * bungo, 2026-09-29: "add a button in the rigging manager to load these
	 * animations and preview them, for both males and females, the animations
	 * get loaded as the loaded ones" -- so each button ends in
	 * WwHkxAnimHub::addGenerated, the same list and transport as a loaded .hkx.
	 * Neither clip is a game .hkx (skeleton.hkx has no _skin / skin_bone_*
	 * bones); every export path refuses them. */
	layout->addWidget( wwHeading( QObject::tr( "Chargen preview" ), panel ) );
	auto * morphHost = new QWidget( panel );
	morphHost->setObjectName( QStringLiteral( "RiggingMorphCycleHost" ) );
	auto * morphGrid = new QGridLayout( morphHost );
	morphGrid->setContentsMargins( 0, 0, 0, 0 );
	morphGrid->setColumnStretch( 1, 1 );
	morphGrid->addWidget( new QLabel( QObject::tr( "Gender" ), morphHost ), 0, 0 );
	auto * morphGender = new QComboBox( morphHost );
	morphGender->setObjectName( QStringLiteral( "RiggingMorphCycleGender" ) );
	morphGender->addItem( QObject::tr( "Male" ), 0 );
	morphGender->addItem( QObject::tr( "Female" ), 1 );
	morphGender->setToolTip( QObject::tr( "Which HumanRace tables the clips are built from" ) );
	wwMatchFieldStyle( morphGender );
	morphGrid->addWidget( morphGender, 0, 1 );
	layout->addWidget( morphHost );
	auto * morphRow = new QHBoxLayout;
	auto * morphBody = new QPushButton( QObject::tr( "Body Shape Cycle" ), panel );
	morphBody->setObjectName( QStringLiteral( "RiggingMorphCycleBodyButton" ) );
	morphBody->setToolTip( QObject::tr( "Thin, muscular, fat, thin on the *_skin bones; 6 s. A preview in the "
										"animations list, never a game .hkx" ) );
	auto * morphFace = new QPushButton( QObject::tr( "Facebones Cycle" ), panel );
	morphFace->setObjectName( QStringLiteral( "RiggingMorphCycleFaceButton" ) );
	morphFace->setToolTip( QObject::tr( "Every face region channel 0, max, min, 0 on the skin_bone_* bones. "
										"A preview in the animations list, never a game .hkx" ) );
	morphRow->addWidget( morphBody );
	morphRow->addWidget( morphFace );
	morphRow->addStretch();
	layout->addLayout( morphRow );
	auto * morphStatus = new QLabel( panel );
	morphStatus->setObjectName( QStringLiteral( "RiggingMorphCycleStatus" ) );
	morphStatus->setWordWrap( true );
	morphStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	morphStatus->setVisible( false );
	layout->addWidget( morphStatus );
	auto runMorphCycle = [=]( bool face ) {
		const int gender = morphGender->currentData().toInt();
		HkxClipEntry e;
		QString made;
		const bool built = face ? morphCycleFaceBones( gender, e, made )
								: morphCycleBodyShape( gender, e, made );
		bool bad = !built;
		QString text = made, tip = made;
		if ( built ) {
			if ( !ogl ) {
				bad = true;
				text = QObject::tr( "There is no 3D view to play %1 in." ).arg( e.name );
			} else {
				const QString said = WwHkxAnimHub::instance()->addGenerated( ogl, e, &bad );
				text = bad ? said : WwHkxAnimHub::instance()->sentenceShort();
				tip = made + QStringLiteral( "\n\n" ) + said;
			}
		}
		morphStatus->setText( text );
		morphStatus->setToolTip( tip );
		morphStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" )
			.arg( wwSkinColor( bad ? "danger" : "textMuted" ) ) );
		morphStatus->setVisible( true );
	};
	QObject::connect( morphBody, &QPushButton::clicked, panel, [=]() { runMorphCycle( false ); } );
	QObject::connect( morphFace, &QPushButton::clicked, panel, [=]() { runMorphCycle( true ); } );

	NifSkope * skope = qobject_cast<NifSkope *>( mw );
	auto targetBlock = std::make_shared<int>( -1 );
	auto overlayTargetBlock = std::make_shared<int>( -1 );
	auto heatmapTargetBlock = std::make_shared<int>( -1 );
	auto overlaySoup = std::make_shared<QVector<Vector3>>();
	auto heatmapSoup = std::make_shared<QVector<Vector3>>();
	auto heatmapColors = std::make_shared<QVector<FloatVector4>>();
	auto heatmapWeights = std::make_shared<QVector<float>>();
	auto heatmapCorners = std::make_shared<QVector<QVector<int>>>();
	auto heatmapNeighbours = std::make_shared<QVector<QSet<int>>>();
	auto paintStroke = std::make_shared<QMap<int, float>>();
	auto paintPreviewBase = std::make_shared<QVector<float>>();
	auto paintPreviewWeights = std::make_shared<QVector<float>>();
	auto paintStrokeTarget = std::make_shared<int>( -1 );
	auto paintStrokeBone = std::make_shared<int>( -1 );
	auto paintStrokeMode = std::make_shared<int>( 0 );
	auto paintStrokeWeight = std::make_shared<float>( 1.0f );
	auto paintStrokeStrength = std::make_shared<float>( 0.25f );
	auto paintStrokeAccumulate = std::make_shared<bool>( false );
	auto paintStrokeMirror = std::make_shared<QMap<int, float>>();
	auto paintCommitting = std::make_shared<bool>( false );
	auto segmentStrokeFaces = std::make_shared<QSet<int>>();
	auto segmentBaseMembership = std::make_shared<QVector<int>>();
	auto segmentBaseSubmembership = std::make_shared<QVector<int>>();
	auto segmentStrokeTarget = std::make_shared<int>( -1 );
	auto segmentStrokeSegment = std::make_shared<int>( -1 );
	auto segmentStrokeSubsegment = std::make_shared<int>( -1 );
	auto segmentCommitting = std::make_shared<bool>( false );
	auto refreshAfterSegmentEdit = std::make_shared<std::function<void()>>();
	auto applyOverlay = [=]() {
		if ( !ogl )
			return;
		ogl->setRiggingDonorPreviewStyle( overlayFilled->isChecked(), overlayWire->isChecked(),
			float( overlayOpacity->value() ) / 100.0f );
		if ( dock->isVisible() && !overlaySoup->isEmpty() )
			ogl->setRiggingDonorPreview( *overlaySoup );
		else
			ogl->clearRiggingDonorPreview();
	};
	auto resetOverlay = [=]() {
		overlaySoup->clear();
		*overlayTargetBlock = -1;
		overlayStatus->setText( QObject::tr( "No donor geometry loaded." ) );
		clearOverlayButton->setEnabled( false );
		if ( ogl )
			ogl->clearRiggingDonorPreview();
	};
	auto applyHeatmap = [=]() {
		if ( !ogl )
			return;
		if ( dock->isVisible() && weightMap->isChecked() && !heatmapSoup->isEmpty() )
			ogl->setRiggingWeightPreview( *heatmapSoup, *heatmapColors );
		else
			ogl->clearRiggingWeightPreview();
	};
	auto resetHeatmap = [=]() {
		heatmapSoup->clear();
		heatmapColors->clear();
		heatmapWeights->clear();
		heatmapCorners->clear();
		heatmapNeighbours->clear();
		*heatmapTargetBlock = -1;
		weightMap->setChecked( false );
		weightMapStatus->setText( QObject::tr( "Select a skin bone or segment to inspect it." ) );
		if ( ogl )
			ogl->clearRiggingWeightPreview();
	};
	auto stopPainting = [=]() {
		paintStroke->clear();
		*paintStrokeTarget = *paintStrokeBone = -1;
		if ( paintButton->isChecked() ) {
			QSignalBlocker blocker( paintButton );
			paintButton->setChecked( false );
		}
		paintButton->setText( QObject::tr( "Start Painting" ) );
		if ( ogl && ogl->riggingWeightPaintModeActive() )
			ogl->setRiggingWeightPaintMode( false );
	};
	auto stopSegmentPainting = [=]() {
		segmentStrokeFaces->clear();
		*segmentStrokeTarget = *segmentStrokeSegment = *segmentStrokeSubsegment = -1;
		if ( segmentPaintButton->isChecked() ) {
			QSignalBlocker blocker( segmentPaintButton );
			segmentPaintButton->setChecked( false );
		}
		segmentPaintButton->setText( QObject::tr( "Start Painting" ) );
		if ( ogl && ogl->segmentPaintModeActive() ) ogl->setSegmentPaintMode( false );
	};
	std::function<void()> rebuildHeatmap = [=]() {
		heatmapSoup->clear();
		heatmapColors->clear();
		heatmapWeights->clear();
		heatmapCorners->clear();
		heatmapNeighbours->clear();
		QTreeWidgetItem * item = boneTree->currentItem();
		QModelIndex targetShape = nif->getBlockIndex( *targetBlock );
		if ( !weightMap->isChecked() || !item || !riggingIsSkinnedShape( nif, targetShape ) ) {
			applyHeatmap();
			return;
		}
		const int rowType = item->data( 0, RiggingReceiverRowTypeRole ).toInt();
		RigShape targetShapeData = riggingReadShape( nif, targetShape );
		Transform targetWorld;
		if ( !targetShapeData.valid || !riggingNodeAbsoluteWorld( nif, *targetBlock, targetWorld ) ) {
			weightMapStatus->setText( QObject::tr( "The selected target skin could not be visualized." ) );
			applyHeatmap();
			return;
		}
		auto targetVertexWorld = [&]( int vertex ) {
			Vector3 world;
			if ( ogl && ogl->evaluatedVertexWorld( *targetBlock, vertex, world ) )
				return world;
			return targetWorld * targetShapeData.pos.at( vertex );
		};

		if ( rowType == RiggingReceiverSegmentRow || rowType == RiggingReceiverSubsegmentRow ) {
			const int selectedSegment = item->data( 0, RiggingReceiverSegmentRole ).toInt();
			const int selectedSubsegment = item->data( 0, RiggingReceiverSubsegmentRole ).toInt();
			QVector<bool> selectedTriangles( targetShapeData.tris.size(), false );
			QVector<RigSegmentRange> ranges = riggingReadSegmentRanges( nif, targetShape );
			bool parentHasChildren = false;
			for ( const RigSegmentRange & range : ranges )
				if ( range.segment == selectedSegment && range.subsegment >= 0 ) parentHasChildren = true;
			for ( const RigSegmentRange & range : ranges ) {
				if ( range.segment != selectedSegment ) continue;
				bool include = rowType == RiggingReceiverSubsegmentRow
					? range.subsegment == selectedSubsegment
					: parentHasChildren ? range.subsegment >= 0 : range.subsegment < 0;
				if ( !include ) continue;
				int first = qBound( 0, range.startTriangle, targetShapeData.tris.size() );
				int last = qBound( first, first + qMax( 0, range.triangleCount ), targetShapeData.tris.size() );
				for ( int triangle = first; triangle < last; triangle++ ) selectedTriangles[triangle] = true;
			}

			int selectedCount = 0;
			heatmapSoup->reserve( targetShapeData.tris.size() * 3 );
			heatmapColors->reserve( targetShapeData.tris.size() * 3 );
			for ( int triangleIndex = 0; triangleIndex < targetShapeData.tris.size(); triangleIndex++ ) {
				const Triangle & triangle = targetShapeData.tris.at( triangleIndex );
				quint16 corners[3] = { triangle.v1(), triangle.v2(), triangle.v3() };
				const bool member = selectedTriangles.at( triangleIndex );
				if ( member ) selectedCount++;
				const FloatVector4 colour = member
					? FloatVector4( 1.0f, 0.32f, 0.0f, 0.90f )
					: FloatVector4( 0.22f, 0.22f, 0.22f, 0.30f );
				for ( quint16 vertex : corners ) {
					heatmapSoup->append( targetVertexWorld( vertex ) );
					heatmapColors->append( colour );
				}
			}
			weightMapStatus->setText( rowType == RiggingReceiverSubsegmentRow
				? QObject::tr( "Subsegment %1.%2 · %3 member faces · binary membership\nOrange = member   Grey = not a member" )
					.arg( selectedSegment ).arg( selectedSubsegment ).arg( selectedCount )
				: QObject::tr( "Segment %1 · %2 member faces including its subsegments · binary membership\nOrange = member   Grey = not a member" )
					.arg( selectedSegment ).arg( selectedCount ) );
			*heatmapTargetBlock = *targetBlock;
			applyHeatmap();
			return;
		}

		bool indexOk = false;
		int selectedBone = item->data( 0, Qt::UserRole + 1 ).toInt( &indexOk );
		if ( rowType != RiggingReceiverBoneRow || !indexOk || selectedBone < 0
			|| selectedBone >= targetShapeData.bones.size() ) {
			weightMapStatus->setText( QObject::tr( "The selected target item could not be visualized." ) );
			applyHeatmap();
			return;
		}
		QString bone = targetShapeData.bones.at( selectedBone );
		QVector<float> weights( targetShapeData.pos.size(), 0.0f );
		int weightedVertices = 0;
		float maximum = 0.0f;
		for ( int vertex = 0; vertex < targetShapeData.skin.size(); vertex++ ) {
			for ( const auto & influence : targetShapeData.skin.at( vertex ) )
				if ( influence.first == bone ) weights[vertex] += influence.second;
			weights[vertex] = qBound( 0.0f, weights.at( vertex ), 1.0f );
			if ( weights.at( vertex ) > 0.0f ) weightedVertices++;
			maximum = qMax( maximum, weights.at( vertex ) );
		}
		*heatmapWeights = weights;
		heatmapCorners->resize( weights.size() );
		heatmapNeighbours->resize( weights.size() );
		heatmapSoup->reserve( targetShapeData.tris.size() * 3 );
		heatmapColors->reserve( targetShapeData.tris.size() * 3 );
		for ( const Triangle & triangle : targetShapeData.tris ) {
			quint16 corners[3] = { triangle.v1(), triangle.v2(), triangle.v3() };
			for ( int edge = 0; edge < 3; edge++ ) {
				quint16 vertex = corners[edge];
				quint16 next = corners[( edge + 1 ) % 3];
				( *heatmapNeighbours )[vertex].insert( next );
				( *heatmapNeighbours )[next].insert( vertex );
				heatmapSoup->append( targetVertexWorld( vertex ) );
				( *heatmapCorners )[vertex].append( heatmapColors->size() );
				heatmapColors->append( riggingWeightHeatColor( weights.at( vertex ) ) );
			}
		}
		weightMapStatus->setText( QObject::tr( "%1 · %2 weighted vertices · maximum %3\n"
			"Blue 0   Cyan 0.25   Yellow 0.75   Red 1" )
			.arg( bone.isEmpty() ? QObject::tr( "<unnamed bone>" ) : bone )
			.arg( weightedVertices ).arg( maximum, 0, 'g', 4 ) );
		*heatmapTargetBlock = *targetBlock;
		applyHeatmap();
	};
	QObject::connect( weightMap, &QCheckBox::toggled, panel, [=]( bool enabled ) {
		if ( enabled )
			rebuildHeatmap();
		else if ( ogl )
			ogl->clearRiggingWeightPreview();
	} );
	QObject::connect( boneTree, &QTreeWidget::currentItemChanged, panel,
		[=]() {
			const bool boneSelected = riggingIsReceiverBoneRow( boneTree->currentItem() );
			const int rowType = boneTree->currentItem()
				? boneTree->currentItem()->data( 0, RiggingReceiverRowTypeRole ).toInt() : -1;
			const bool segmentSelected = rowType == RiggingReceiverSegmentRow
				|| rowType == RiggingReceiverSubsegmentRow;
			if ( !boneSelected && paintButton->isChecked() ) stopPainting();
			if ( !segmentSelected && segmentPaintButton->isChecked() ) stopSegmentPainting();
			paintButton->setEnabled( *targetBlock >= 0 && boneSelected && ogl );
			segmentPaintButton->setEnabled( *targetBlock >= 0 && segmentSelected && ogl );
			if ( weightMap->isChecked() ) rebuildHeatmap();
			if ( paintButton->isChecked() && boneSelected )
				ogl->setRiggingWeightPaintMode( true, *targetBlock, paintMode->currentIndex(),
					float( paintRadius->value() ), float( paintWeight->value() ) / 100.0f,
					float( paintStrength->value() ) / 100.0f );
			if ( segmentPaintButton->isChecked() && segmentSelected )
				ogl->setSegmentPaintMode( true, *targetBlock, float( segmentPaintRadius->value() ) );
		} );
	auto syncingBonePrimary = std::make_shared<bool>( false );
	QObject::connect( boneTree, &QTreeWidget::itemSelectionChanged, panel, [=]() {
		if ( *syncingBonePrimary ) return;
		*syncingBonePrimary = true;
		QList<QTreeWidgetItem *> selected = boneTree->selectedItems();
		QTreeWidgetItem * current = boneTree->currentItem();
		if ( !current || !current->isSelected() )
			boneTree->setCurrentItem( selected.isEmpty() ? nullptr : selected.last() );
		boneTree->viewport()->update();
		*syncingBonePrimary = false;
	} );
	auto refreshPaintControls = [=]() {
		paintWeightValue->setText( QString::number( paintWeight->value() ) + QStringLiteral( "%" ) );
		paintStrengthValue->setText( QString::number( paintStrength->value() ) + QStringLiteral( "%" ) );
		paintRadiusValue->setText( QString::number( paintRadius->value() ) + QStringLiteral( " px" ) );
		if ( paintButton->isChecked() && ogl )
			ogl->setRiggingWeightPaintMode( true, *targetBlock, paintMode->currentIndex(),
				float( paintRadius->value() ), float( paintWeight->value() ) / 100.0f,
				float( paintStrength->value() ) / 100.0f );
	};
	QObject::connect( paintMode, &QComboBox::currentIndexChanged, panel, [=]() { refreshPaintControls(); } );
	QObject::connect( paintWeight, &QSlider::valueChanged, panel, [=]() { refreshPaintControls(); } );
	QObject::connect( paintStrength, &QSlider::valueChanged, panel, [=]() { refreshPaintControls(); } );
	QObject::connect( paintRadius, &QSlider::valueChanged, panel, [=]() { refreshPaintControls(); } );
	refreshPaintControls();
	QObject::connect( paintButton, &QPushButton::toggled, panel, [=]( bool enabled ) {
		QTreeWidgetItem * item = boneTree->currentItem();
		QModelIndex shape = nif->getBlockIndex( *targetBlock );
		if ( enabled && ( !ogl || !riggingIsReceiverBoneRow( item ) || !riggingIsSkinnedShape( nif, shape ) ) ) {
			stopPainting();
			paintStatus->setText( QObject::tr( "Select a valid target mesh and skin bone first." ) );
			return;
		}
		paintButton->setText( enabled ? QObject::tr( "Stop Painting" ) : QObject::tr( "Start Painting" ) );
		if ( enabled ) {
			weightMap->setChecked( true );
			paintStatus->setText( QObject::tr( "Brush: LMB paints one undoable stroke; wheel zooms. A geometry selection masks painting; an empty selection paints everywhere. Tab returns to Object Mode." ) );
			ogl->setRiggingWeightPaintMode( true, *targetBlock, paintMode->currentIndex(),
				float( paintRadius->value() ), float( paintWeight->value() ) / 100.0f,
				float( paintStrength->value() ) / 100.0f );
		} else if ( ogl ) {
			ogl->setRiggingWeightPaintMode( false );
		}
	} );
	if ( ogl ) {
		QObject::connect( ogl, &GLView::riggingWeightPaintModeChanged, panel, [=]( bool enabled ) {
			if ( !enabled && paintButton->isChecked() ) {
				QSignalBlocker blocker( paintButton );
				paintButton->setChecked( false );
				paintButton->setText( QObject::tr( "Start Painting" ) );
			}
		} );
		QObject::connect( ogl, &GLView::riggingWeightPaintBrushChanged, panel, [=]( bool brushEnabled ) {
			if ( !ogl->riggingWeightPaintModeActive() )
				return;
			paintStatus->setText( brushEnabled
				? QObject::tr( "Brush: LMB paints; wheel zooms. Selected geometry masks painting; an empty selection paints everywhere. Tab returns to Object Mode." )
				: QObject::tr( "Selection: 1/2/3 chooses vertices, edges, or faces. A/B/C, Ctrl+I, linked, grow/shrink, and hide work; Ctrl+X fills. Use the Brush toolbar toggle to paint." ) );
		} );
		QObject::connect( ogl, &GLView::riggingWeightStrokeBegan, panel, [=]() {
			paintStroke->clear();
			*paintStrokeTarget = *targetBlock;
			QTreeWidgetItem * item = boneTree->currentItem();
			*paintStrokeBone = riggingIsReceiverBoneRow( item )
				? item->data( 0, Qt::UserRole + 1 ).toInt() : -1;
			*paintStrokeAccumulate = paintAccumulate->isChecked();
			*paintPreviewBase = *heatmapWeights;
			*paintPreviewWeights = *heatmapWeights;
		} );
		QObject::connect( ogl, &GLView::riggingWeightBrushSample, panel,
			[=]( int target, const QVector<int> & vertices, const QVector<float> & falloff,
				int mode, float weight, float strength ) {
				if ( target != *paintStrokeTarget || vertices.size() != falloff.size() )
					return;
				*paintStrokeMode = mode;
				*paintStrokeWeight = weight;
				*paintStrokeStrength = strength;
				for ( int i = 0; i < vertices.size(); i++ ) {
					float & amount = ( *paintStroke )[vertices.at( i )];
					amount = *paintStrokeAccumulate
						? qMin( 1024.0f, amount + qMax( 0.0f, falloff.at( i ) ) )
						: qMax( amount, falloff.at( i ) );
				}

				// The NIF remains untouched until release, but update the selected-bone
				// heatmap immediately from the accumulated stroke. This gives Blender-like
				// live feedback while retaining one atomic Undo snapshot per drag.
				if ( paintPreviewBase->size() == heatmapCorners->size()
					&& paintPreviewWeights->size() == paintPreviewBase->size()
					&& heatmapColors->size() == heatmapSoup->size() ) {
					for ( int vertex : vertices ) {
						if ( vertex < 0 || vertex >= paintPreviewBase->size() )
							continue;
						float current = paintPreviewBase->at( vertex );
						float alpha = riggingPaintStrokeAlpha( paintStroke->value( vertex ),
							strength, mode, *paintStrokeAccumulate );
						float targetWeight = current;
						if ( mode == 0 )
							targetWeight = qMin( 1.0f, current + weight * alpha );
						else if ( mode == 1 )
							targetWeight = qMax( 0.0f, current - weight * alpha );
						else if ( mode == 2 )
							targetWeight = current + ( weight - current ) * alpha;
						else if ( vertex < heatmapNeighbours->size() ) {
							const QSet<int> & neighbours = heatmapNeighbours->at( vertex );
							float average = current;
							if ( !neighbours.isEmpty() ) {
								average = 0.0f;
								for ( int neighbour : neighbours )
									average += paintPreviewBase->value( neighbour );
								average /= float( neighbours.size() );
							}
							targetWeight = current + ( average - current ) * alpha;
						}
						// A sole normalized influence cannot be reduced until another bone
						// exists; mirror the write path so preview and release agree here.
						if ( current >= 1.0f - 1.0e-6f && targetWeight < current )
							targetWeight = 1.0f;
						targetWeight = qBound( 0.0f, targetWeight, 1.0f );
						( *paintPreviewWeights )[vertex] = targetWeight;
						FloatVector4 color = riggingWeightHeatColor( targetWeight );
						for ( int corner : heatmapCorners->at( vertex ) )
							if ( corner >= 0 && corner < heatmapColors->size() )
								( *heatmapColors )[corner] = color;
					}
					ogl->setRiggingWeightPreviewColors( *heatmapColors );
				}
			} );
		// mirrored half of the stroke: accumulated separately, committed onto
		// the L/R counterpart bone (no live heatmap — that shows the selected
		// bone, not the counterpart)
		QObject::connect( ogl, &GLView::riggingWeightBrushSampleMirrored, panel,
			[=]( int target, const QVector<int> & vertices, const QVector<float> & falloff,
				int, float, float ) {
				if ( target != *paintStrokeTarget || vertices.size() != falloff.size() )
					return;
				for ( int i = 0; i < vertices.size(); i++ ) {
					float & amount = ( *paintStrokeMirror )[vertices.at( i )];
					amount = *paintStrokeAccumulate
						? qMin( 1024.0f, amount + qMax( 0.0f, falloff.at( i ) ) )
						: qMax( amount, falloff.at( i ) );
				}
			} );
		QObject::connect( paintMirror, &QCheckBox::toggled, panel, [=]( bool on ) {
			ogl->riggingPaintMirrorX = on;
		} );
		paintMirror->setChecked( ogl->riggingPaintMirrorX );
		QObject::connect( ogl, &GLView::riggingWeightStrokeEnded, panel, [=]( bool commit ) {
			if ( !commit || paintStroke->isEmpty() || *paintStrokeTarget != *targetBlock ) {
				paintStroke->clear();
				paintStrokeMirror->clear();
				rebuildHeatmap();
				return;
			}
			QString error;
			bool boundsUpdated = false;
			*paintCommitting = true;
			// mirrored stroke + main stroke = one undo step together
			const bool mirrored = !paintStrokeMirror->isEmpty();
			if ( mirrored && nif->undoStack )
				nif->undoStack->beginMacro( QObject::tr( "Paint stroke (mirrored)" ) );
			int changed = riggingApplyPaintStroke( nif, nif->getBlockIndex( *targetBlock ),
				*paintStrokeBone, *paintStroke, *paintStrokeMode, *paintStrokeWeight,
				*paintStrokeStrength, *paintStrokeAccumulate, boundsUpdated, error );
			int mirroredChanged = 0;
			if ( mirrored && changed >= 0 ) {
				// resolve the counterpart bone by name; same bone when the
				// name has no side marker (spine, head, ...)
				int mirrorBone = *paintStrokeBone;
				const QStringList names = riggingBoneNames( nif, nif->getBlockIndex( *targetBlock ) );
				if ( mirrorBone >= 0 && mirrorBone < names.size() ) {
					const int fi = names.indexOf( riggingFlipBoneName( names.at( mirrorBone ) ) );
					if ( fi >= 0 )
						mirrorBone = fi;
				}
				QString mError;
				bool mBounds = false;
				mirroredChanged = riggingApplyPaintStroke( nif, nif->getBlockIndex( *targetBlock ),
					mirrorBone, *paintStrokeMirror, *paintStrokeMode, *paintStrokeWeight,
					*paintStrokeStrength, *paintStrokeAccumulate, mBounds, mError );
				if ( mirroredChanged < 0 )
					mirroredChanged = 0;	// the main half still applied; report it
			}
			if ( mirrored && nif->undoStack )
				nif->undoStack->endMacro();
			*paintCommitting = false;
			paintStroke->clear();
			paintStrokeMirror->clear();
			if ( changed < 0 ) {
				paintStatus->setText( error );
				QMessageBox::warning( mw, QObject::tr( "Manual Weight Painting" ), error );
			} else if ( changed + mirroredChanged == 0 ) {
				paintStatus->setText( QObject::tr( "Stroke made no weight changes." ) );
			} else {
				QString text = boundsUpdated
					? QObject::tr( "Painted %1 vertices as one Undo step." ).arg( changed )
					: QObject::tr( "Painted %1 vertices. Bone bounds could not be recalculated." ).arg( changed );
				if ( mirroredChanged > 0 )
					text += QObject::tr( " Mirrored onto %1 vertices." ).arg( mirroredChanged );
				paintStatus->setText( text );
			}
			rebuildHeatmap();
		} );
	}
	QObject::connect( segmentPaintRadius, &QSlider::valueChanged, panel, [=]( int value ) {
		segmentPaintRadiusValue->setText( QObject::tr( "%1 px" ).arg( value ) );
		if ( segmentPaintButton->isChecked() && ogl )
			ogl->setSegmentPaintMode( true, *targetBlock, float( value ) );
	} );
	QObject::connect( segmentPaintButton, &QPushButton::toggled, panel, [=]( bool enabled ) {
		QTreeWidgetItem * item = boneTree->currentItem();
		const int rowType = item ? item->data( 0, RiggingReceiverRowTypeRole ).toInt() : -1;
		QModelIndex shape = nif->getBlockIndex( *targetBlock );
		const bool segmentRow = rowType == RiggingReceiverSegmentRow
			|| rowType == RiggingReceiverSubsegmentRow;
		if ( enabled && ( !ogl || !segmentRow || !nif->blockInherits( shape, "BSSubIndexTriShape" ) ) ) {
			stopSegmentPainting();
			segmentPaintStatus->setText( QObject::tr( "Select a segment or subsegment on a BSSubIndexTriShape first." ) );
			return;
		}
		segmentPaintButton->setText( enabled ? QObject::tr( "Stop Painting" ) : QObject::tr( "Start Painting" ) );
		if ( enabled ) {
			stopPainting();
			weightMap->setChecked( true );
		segmentPaintStatus->setText( QObject::tr(
			"LMB paints continuously. Selected geometry masks painting; an empty selection paints everywhere. Disable Brush for selection; Ctrl+X fills selected faces." ) );
			ogl->setSegmentPaintMode( true, *targetBlock, float( segmentPaintRadius->value() ) );
		} else if ( ogl ) {
			ogl->setSegmentPaintMode( false );
		}
	} );
	if ( ogl ) {
		QObject::connect( ogl, &GLView::segmentPaintModeChanged, panel, [=]( bool enabled ) {
			if ( !enabled && segmentPaintButton->isChecked() ) {
				QSignalBlocker blocker( segmentPaintButton );
				segmentPaintButton->setChecked( false );
				segmentPaintButton->setText( QObject::tr( "Start Painting" ) );
			}
		} );
		QObject::connect( ogl, &GLView::segmentPaintBrushChanged, panel, [=]( bool enabled ) {
			if ( !ogl->segmentPaintModeActive() ) return;
			segmentPaintStatus->setText( enabled
				? QObject::tr( "Brush: LMB paints binary membership; wheel zooms. Selection masks painting." )
				: QObject::tr( "Selection: use face/edge/vertex selection, linked, grow/shrink, invert, and hide; enable Brush to paint." ) );
		} );
		QObject::connect( ogl, &GLView::segmentPaintStrokeBegan, panel, [=]() {
			segmentStrokeFaces->clear();
			*segmentStrokeTarget = *targetBlock;
			QTreeWidgetItem * item = boneTree->currentItem();
			*segmentStrokeSegment = item ? item->data( 0, RiggingReceiverSegmentRole ).toInt() : -1;
			*segmentStrokeSubsegment = item ? item->data( 0, RiggingReceiverSubsegmentRole ).toInt() : -1;
			riggingReadTriangleMembership( nif, nif->getBlockIndex( *targetBlock ),
				*segmentBaseMembership, *segmentBaseSubmembership );
		} );
		QObject::connect( ogl, &GLView::segmentPaintBrushSample, panel,
			[=]( int target, const QVector<int> & triangles ) {
				if ( target != *segmentStrokeTarget ) return;
				for ( int triangle : triangles )
					if ( triangle >= 0 && triangle < segmentBaseMembership->size() )
						segmentStrokeFaces->insert( triangle );
				if ( heatmapColors->size() == segmentBaseMembership->size() * 3 ) {
					for ( int triangle : triangles ) {
						if ( triangle < 0 || triangle >= segmentBaseMembership->size() ) continue;
						bool member = segmentPaintOperation->currentIndex() == 0;
						FloatVector4 colour = member
							? FloatVector4( 1.0f, 0.32f, 0.0f, 0.90f )
							: FloatVector4( 0.22f, 0.22f, 0.22f, 0.30f );
						for ( int corner = 0; corner < 3; corner++ )
							( *heatmapColors )[triangle * 3 + corner] = colour;
					}
					ogl->setRiggingWeightPreviewColors( *heatmapColors );
				}
			} );
		QObject::connect( ogl, &GLView::segmentPaintStrokeEnded, panel, [=]( bool commit ) {
			if ( !commit || segmentStrokeFaces->isEmpty() || *segmentStrokeTarget != *targetBlock ) {
				segmentStrokeFaces->clear();
				rebuildHeatmap();
				return;
			}
			QVector<int> segments = *segmentBaseMembership;
			QVector<int> subsegments = *segmentBaseSubmembership;
			int changed = 0;
			for ( int triangle : *segmentStrokeFaces ) {
				if ( triangle < 0 || triangle >= segments.size() ) continue;
				if ( segmentPaintOperation->currentIndex() == 0 ) {
					if ( segments[triangle] != *segmentStrokeSegment
						|| subsegments[triangle] != *segmentStrokeSubsegment ) changed++;
					segments[triangle] = *segmentStrokeSegment;
					subsegments[triangle] = *segmentStrokeSubsegment;
				} else {
					const bool belongs = segments[triangle] == *segmentStrokeSegment
						&& ( *segmentStrokeSubsegment < 0 || subsegments[triangle] == *segmentStrokeSubsegment );
					if ( belongs && ( segments[triangle] != 0 || subsegments[triangle] != -1 ) ) {
						segments[triangle] = 0;
						subsegments[triangle] = -1;
						changed++;
					}
				}
			}
			QString error;
			if ( changed > 0 ) {
				QVector<RigSegmentDefinition> definitions = riggingReadSegmentDefinitions( nif,
					nif->getBlockIndex( *targetBlock ) );
				*segmentCommitting = true;
				bool ok = nifSnapshotOp( nif, QObject::tr( "Paint %1 segment face(s)" ).arg( changed ), [&]() {
					return riggingWriteSegmentLayout( nif, nif->getBlockIndex( *targetBlock ),
						definitions, segments, subsegments, error );
				} );
				*segmentCommitting = false;
				if ( !ok ) {
					segmentPaintStatus->setText( error );
					QMessageBox::warning( mw, QObject::tr( "Segment Painting" ), error );
				} else {
					segmentPaintStatus->setText( QObject::tr( "Changed %1 faces as one Undo step." ).arg( changed ) );
				}
			} else {
				segmentPaintStatus->setText( QObject::tr( "Stroke made no membership changes." ) );
			}
			segmentStrokeFaces->clear();
			QTimer::singleShot( 0, panel, [=]() {
				if ( *refreshAfterSegmentEdit ) ( *refreshAfterSegmentEdit )();
			} );
		} );
	}
	QObject::connect( overlayFilled, &QCheckBox::toggled, panel, [=]() { applyOverlay(); } );
	QObject::connect( overlayWire, &QCheckBox::toggled, panel, [=]() { applyOverlay(); } );
	QObject::connect( overlayOpacity, &QSlider::valueChanged, panel, [=]( int value ) {
		opacityLabel->setText( QObject::tr( "Opacity %1%" ).arg( value ) );
		applyOverlay();
	} );
	QObject::connect( clearOverlayButton, &QPushButton::clicked, panel, [=]() { resetOverlay(); } );
	QObject::connect( loadOverlay, &QPushButton::clicked, panel, [=]() {
		QModelIndex targetShape = nif->getBlockIndex( *targetBlock );
		if ( !riggingIsSkinnedShape( nif, targetShape ) )
			return;
		QString fileName = QFileDialog::getOpenFileName( mw, QObject::tr( "Choose Donor NIF for Overlay" ),
			nif->getFolder(), QObject::tr( "NIF files (*.nif)" ) );
		if ( fileName.isEmpty() )
			return;
		NifModel donor;
		if ( !donor.loadFromFile( fileName ) || donor.getBSVersion() != nif->getBSVersion() ) {
			QMessageBox::warning( mw, QObject::tr( "Donor Geometry Overlay" ),
				QObject::tr( "The donor could not be loaded or uses a different BS version." ) );
			return;
		}
		QStringList labels;
		QList<int> shapes = riggingSkinnedShapes( &donor, labels );
		int donorBlock = riggingChooseDonorShape( shapes, labels, QObject::tr( "Donor Geometry Overlay" ) );
		if ( donorBlock < 0 )
			return;
		RigShape donorShape = riggingReadShape( &donor, donor.getBlockIndex( donorBlock ) );
		if ( !donorShape.valid ) {
			QMessageBox::warning( mw, QObject::tr( "Donor Geometry Overlay" ),
				QObject::tr( "The selected donor shape has no readable FO4 geometry." ) );
			return;
		}
		Transform targetSpace, donorSpace, targetWorld;
		int targetRoot = nif->getLink( riggingSkinInstance( nif, targetShape ), "Skeleton Root" );
		int donorRoot = donor.getLink( riggingSkinInstance( &donor, donor.getBlockIndex( donorBlock ) ), "Skeleton Root" );
		if ( !riggingNodeWorld( nif, *targetBlock, targetRoot, targetSpace )
			|| !riggingNodeWorld( &donor, donorBlock, donorRoot, donorSpace )
			|| riggingTransformDelta( targetSpace, donorSpace ) > 0.001f
			|| !riggingNodeAbsoluteWorld( nif, *targetBlock, targetWorld ) ) {
			QMessageBox::warning( mw, QObject::tr( "Donor Geometry Overlay" ), QObject::tr(
				"Donor and target shapes are not in the same skeleton-root-relative space. "
				"The overlay was not changed." ) );
			return;
		}

		QVector<Vector3> soup;
		soup.reserve( donorShape.tris.size() * 3 );
		for ( const Triangle & triangle : donorShape.tris )
			soup << targetWorld * donorShape.pos.at( triangle.v1() )
				<< targetWorld * donorShape.pos.at( triangle.v2() )
				<< targetWorld * donorShape.pos.at( triangle.v3() );
		*overlaySoup = soup;
		*overlayTargetBlock = *targetBlock;
		QString donorName = donor.get<QString>( donor.getBlockIndex( donorBlock ), "Name" );
		overlayStatus->setText( QObject::tr( "%1\n%2 vertices · %3 triangles · cyan preview only" )
			.arg( donorName.isEmpty() ? QFileInfo( fileName ).fileName() : donorName )
			.arg( donorShape.pos.size() ).arg( donorShape.tris.size() ) );
		clearOverlayButton->setEnabled( true );
		applyOverlay();
	} );
	const QString riggingPage = Spell::tr( "Rigging" ) + QStringLiteral( "/" );
	const QList<QPair<QPushButton *, QString>> actions = {
		{ primary, riggingPage + Spell::tr( "Transfer Bones and Weights..." ) },
		{ compare, riggingPage + Spell::tr( "Compare Bones with Donor..." ) },
		{ preview, riggingPage + Spell::tr( "Preview Transfer from Donor..." ) },
		{ validate, riggingPage + Spell::tr( "Validate FO4 Skin" ) },
		{ rebind, riggingPage + Spell::tr( "Rebind to Reference Skeleton..." ) },
		{ generate, riggingPage + Spell::tr( "Generate CustomizationRemapData" ) },
		{ importNodes, riggingPage + Spell::tr( "Import Donor Bone Nodes..." ) },
		{ bindBones, riggingPage + Spell::tr( "Bind Donor Bones (existing nodes)..." ) },
		{ transferWeights, riggingPage + Spell::tr( "Transfer Weights (existing bones)..." ) },
		{ createSkin, riggingPage + Spell::tr( "Create Skin (bind to node)..." ) }
	};
	auto updateContextButton = [=]() {
		bool hasTransferableSelection = false;
		for ( QTreeWidgetItem * item : donorTree->selectedItems() ) {
			QVariant donorData = item->data( 0, Qt::UserRole );
			QVariant slotData = item->data( 0, Qt::UserRole + 1 );
			if ( donorData.isValid() && slotData.isValid()
				&& donorData.toInt() >= 0 && slotData.toInt() >= 0
				&& !item->data( 0, Qt::UserRole + 3 ).toBool()
				&& ( item->flags() & Qt::ItemIsEnabled ) ) {
				hasTransferableSelection = true;
				break;
			}
		}
		contextBindButton->setEnabled( hasTransferableSelection && *targetBlock >= 0 );
	};
	QObject::connect( donorTree, &QTreeWidget::itemSelectionChanged, panel, updateContextButton );
	auto applyBoneFilter = [=]() {
		const QString needle = boneSearch->text().trimmed();
		const int kind = boneKindFilter->currentIndex(); // 0 all, 1 bones, 2 segments
		for ( int row = 0; row < boneTree->topLevelItemCount(); row++ ) {
			QTreeWidgetItem * item = boneTree->topLevelItem( row );
			const int rowType = item->data( 0, RiggingReceiverRowTypeRole ).toInt();
			const bool typeMatch = kind == 0
				|| ( kind == 1 && rowType == RiggingReceiverBoneRow )
				|| ( kind == 2 && rowType != RiggingReceiverBoneRow );
			bool parentMatch = needle.isEmpty() || item->text( 0 ).contains( needle, Qt::CaseInsensitive )
				|| item->text( 1 ).contains( needle, Qt::CaseInsensitive );
			bool childMatch = false;
			for ( int child = 0; child < item->childCount(); child++ ) {
				QTreeWidgetItem * subitem = item->child( child );
				bool match = typeMatch && ( parentMatch
					|| subitem->text( 0 ).contains( needle, Qt::CaseInsensitive )
					|| subitem->text( 1 ).contains( needle, Qt::CaseInsensitive ) );
				subitem->setHidden( !match );
				childMatch = childMatch || match;
			}
			item->setHidden( !typeMatch || ( !parentMatch && !childMatch ) );
			if ( !needle.isEmpty() && childMatch ) item->setExpanded( true );
		}
		std::function<bool( QTreeWidgetItem *, bool )> filterDonorItem =
			[&]( QTreeWidgetItem * item, bool ancestorMatch ) {
				QVariant typeData = item->data( 0, RiggingReceiverRowTypeRole );
				const bool container = !typeData.isValid();
				const int rowType = typeData.toInt();
				const bool typeMatch = container || kind == 0
					|| ( kind == 1 && rowType == RiggingReceiverBoneRow )
					|| ( kind == 2 && rowType != RiggingReceiverBoneRow );
				bool ownMatch = typeMatch && ( ancestorMatch || needle.isEmpty()
					|| item->text( 0 ).contains( needle, Qt::CaseInsensitive )
					|| item->text( 1 ).contains( needle, Qt::CaseInsensitive ) );
				bool childMatch = false;
				for ( int child = 0; child < item->childCount(); child++ )
					childMatch = filterDonorItem( item->child( child ), ownMatch ) || childMatch;
				const bool anyMatch = container ? childMatch : ( ownMatch || childMatch );
				item->setHidden( !anyMatch );
				if ( !needle.isEmpty() && anyMatch && item->childCount() > 0 ) item->setExpanded( true );
				return anyMatch;
			};
		for ( int row = 0; row < donorTree->topLevelItemCount(); row++ )
			filterDonorItem( donorTree->topLevelItem( row ), false );
	};
	QObject::connect( boneSearch, &QLineEdit::textChanged, panel, [=]() { applyBoneFilter(); } );
	QObject::connect( boneKindFilter, &QComboBox::currentIndexChanged, panel, [=]() { applyBoneFilter(); } );
	auto refreshingBoneTrees = std::make_shared<bool>( false );
	auto riggingRefreshPending = std::make_shared<bool>( false );

	auto refresh = [=]( const QModelIndex & current ) {
		// This fires on every selection change and rebuilds both bone trees.
		// While the Rigging Manager dock is hidden that work is invisible (and
		// painting is already force-stopped by the dock's hide hook) — remember
		// that a refresh is owed and let the show hook replay it.
		if ( !panel->isVisible() ) {
			*riggingRefreshPending = true;
			return;
		}
		*riggingRefreshPending = false;
		*refreshingBoneTrees = true;
		int selectedBlock = nif->getBlockNumber( current );
		if ( ogl ) {
			int activeBlock = ogl->activeObjectBlock();
			if ( ogl->selectedObjectBlocks().contains( activeBlock )
				&& riggingIsSkinnedShape( nif, nif->getBlockIndex( activeBlock ) ) )
				selectedBlock = activeBlock;
		}
		QModelIndex selected = nif->getBlockIndex( selectedBlock );
		if ( riggingIsSkinnedShape( nif, selected ) ) {
			if ( *targetBlock >= 0 && *targetBlock != selectedBlock ) {
				stopPainting();
				stopSegmentPainting();
			}
			if ( *overlayTargetBlock >= 0 && *overlayTargetBlock != selectedBlock )
				resetOverlay();
			if ( *heatmapTargetBlock >= 0 && *heatmapTargetBlock != selectedBlock )
				resetHeatmap();
			*targetBlock = selectedBlock;
		}

		QModelIndex shape = nif->getBlockIndex( *targetBlock );
		bool valid = riggingIsSkinnedShape( nif, shape );
		// Keep the block number through the transient empty phase of a whole-model
		// snapshot restore. The same shape can then be reacquired after Undo/Redo;
		// completeLoading explicitly clears it for a genuinely new document.
		boneTree->clear();
		donorTree->clear();
		if ( valid ) {
			QString shapeName = nif->get<QString>( shape, "Name" );
			QStringList bones = riggingBoneNames( nif, shape );
			QVector<RigSegmentRange> segmentRanges = riggingReadSegmentRanges( nif, shape );
			int segmentCount = 0, subsegmentCount = 0;
			for ( const RigSegmentRange & range : segmentRanges ) {
				if ( range.subsegment < 0 ) segmentCount++;
				else subsegmentCount++;
			}
			int vertices = nif->rowCount( nif->getIndex( shape, "Vertex Data" ) );
			int remapBytes = -1;
			for ( int link : nif->getChildLinks( *targetBlock ) ) {
				QModelIndex extra = nif->getBlockIndex( link, "NiBinaryExtraData" );
				if ( extra.isValid()
					&& nif->get<QString>( extra, "Name" ) == QStringLiteral( "CustomizationRemapData" ) ) {
					remapBytes = nif->get<QByteArray>( extra, "Binary Data" ).size();
					break;
				}
			}
			targetStatus->setText( QObject::tr( "%1  [block %2]\n%3 vertices · %4 bones · %5 segments / %6 subsegments · RemapData: %7" )
				.arg( shapeName.isEmpty() ? QObject::tr( "<unnamed shape>" ) : shapeName )
				.arg( *targetBlock ).arg( vertices ).arg( bones.size() ).arg( segmentCount ).arg( subsegmentCount )
				.arg( remapBytes < 0 ? QObject::tr( "not attached" )
					: QObject::tr( "%1 bytes" ).arg( remapBytes ) ) );
			for ( int i = 0; i < bones.size(); i++ ) {
				auto * item = new QTreeWidgetItem( boneTree );
				item->setText( 0, QString::number( i ) );
				item->setText( 1, bones.at( i ).isEmpty() ? QObject::tr( "<unnamed>" ) : bones.at( i ) );
				item->setData( 0, Qt::UserRole, *targetBlock );
				item->setData( 0, Qt::UserRole + 1, i );
				item->setData( 0, Qt::UserRole + 2, bones.at( i ) );
				QModelIndex skin = riggingSkinInstance( nif, shape );
				QModelIndex bindings = nif->getIndex( skin, "Bones" );
				item->setData( 0, Qt::UserRole + 3,
					nif->getLink( nif->getIndex( bindings, i ) ) );
				item->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverBoneRow );
				item->setFlags( item->flags() | Qt::ItemIsEditable );
			}

			const QColor segmentColour( 92, 190, 200 );
			for ( const RigSegmentRange & parentRange : segmentRanges ) {
				if ( parentRange.subsegment >= 0 ) continue;
				const int displayedFaces = parentRange.triangleCount;
				auto * segmentItem = new QTreeWidgetItem( boneTree );
				segmentItem->setText( 0, QObject::tr( "SEG %1" ).arg( parentRange.segment ) );
				segmentItem->setText( 1, QObject::tr( "Segment %1 · %2 faces" )
					.arg( parentRange.segment ).arg( displayedFaces ) );
				segmentItem->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverSegmentRow );
				segmentItem->setData( 0, RiggingReceiverSegmentRole, parentRange.segment );
				segmentItem->setData( 0, RiggingReceiverSubsegmentRole, -1 );
				if ( parentRange.hasSharedData )
					segmentItem->setText( 1, segmentItem->text( 1 )
						+ QObject::tr( " / user %1" ).arg( parentRange.userIndex ) );
				segmentItem->setForeground( 0, segmentColour );
				segmentItem->setForeground( 1, segmentColour );
				QFont segmentFont = segmentItem->font( 1 );
				segmentFont.setBold( true );
				segmentItem->setFont( 1, segmentFont );

				for ( const RigSegmentRange & childRange : segmentRanges ) {
					if ( childRange.segment != parentRange.segment || childRange.subsegment < 0 ) continue;
					auto * subitem = new QTreeWidgetItem( segmentItem );
					subitem->setText( 0, QObject::tr( "SUB %1.%2" )
						.arg( childRange.segment ).arg( childRange.subsegment ) );
					QString details = QObject::tr( "Subsegment %1.%2 · %3 faces" )
						.arg( childRange.segment ).arg( childRange.subsegment ).arg( childRange.triangleCount );
					if ( childRange.hasSharedData ) {
						details += QObject::tr( " · user %1" ).arg( childRange.userIndex );
						if ( childRange.boneId != std::numeric_limits<quint32>::max() )
							details += QObject::tr( " · bone 0x%1" )
								.arg( childRange.boneId, 8, 16, QLatin1Char( '0' ) ).toUpper();
					}
					subitem->setText( 1, details );
					subitem->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverSubsegmentRow );
					subitem->setData( 0, RiggingReceiverSegmentRole, childRange.segment );
					subitem->setData( 0, RiggingReceiverSubsegmentRole, childRange.subsegment );
					subitem->setForeground( 0, segmentColour );
					subitem->setForeground( 1, segmentColour );
				}
				segmentItem->setExpanded( true );
			}
		} else {
			targetStatus->setText( QObject::tr( "Select a skinned FO4 BSTriShape in the block list or viewport." ) );
		}

		int secondaryCount = 0, missingCount = 0, incompatibleCount = 0;
		if ( valid && ogl ) {
			QList<int> secondaryBlocks = ogl->selectedObjectBlocks().values();
			std::sort( secondaryBlocks.begin(), secondaryBlocks.end() );
			QSet<QString> receiverBones;
			for ( const QString & name : riggingBoneNames( nif, shape ) )
				if ( !name.isEmpty() ) receiverBones << name;
			QModelIndex iReceiverSkin = riggingSkinInstance( nif, shape );
			int receiverRoot = nif->getLink( iReceiverSkin, "Skeleton Root" );

			for ( int donorBlock : secondaryBlocks ) {
				if ( donorBlock == *targetBlock )
					continue;
				QModelIndex donorShape = nif->getBlockIndex( donorBlock );
				if ( !riggingIsSkinnedShape( nif, donorShape ) )
					continue;
				secondaryCount++;
				QString donorName = nif->get<QString>( donorShape, "Name" );
				auto * donorItem = new QTreeWidgetItem( donorTree );
				donorItem->setText( 0, QStringLiteral( "%1  [block %2]" )
					.arg( donorName.isEmpty() ? QObject::tr( "<unnamed mesh>" ) : donorName ).arg( donorBlock ) );
				donorItem->setFlags( donorItem->flags() & ~Qt::ItemIsSelectable );

				QModelIndex iDonorSkin = riggingSkinInstance( nif, donorShape );
				QModelIndex iDonorData = nif->getBlockIndex( nif->getLink( iDonorSkin, "Data" ) );
				QModelIndex iDonorBones = nif->getIndex( iDonorSkin, "Bones" );
				QModelIndex iDonorList = nif->getIndex( iDonorData, "Bone List" );
				bool compatible = nif->isNiBlock( iReceiverSkin, "BSSkin::Instance" )
					&& nif->isNiBlock( iDonorSkin, "BSSkin::Instance" )
					&& nif->isNiBlock( iDonorData, "BSSkin::BoneData" )
					&& iDonorBones.isValid() && iDonorList.isValid()
					&& nif->getLink( iDonorSkin, "Skeleton Root" ) == receiverRoot
					&& nif->rowCount( iDonorBones ) == nif->rowCount( iDonorList )
					&& nif->get<quint32>( iDonorSkin, "Num Bones" ) == quint32( nif->rowCount( iDonorBones ) )
					&& nif->get<quint32>( iDonorData, "Num Bones" ) == quint32( nif->rowCount( iDonorList ) )
					&& nif->get<quint32>( iDonorSkin, "Num Scales" ) == 0;
				if ( !compatible ) {
					donorItem->setText( 1, QObject::tr( "Incompatible" ) );
					incompatibleCount++;
				} else {
					donorItem->setText( 1, QObject::tr( "Donor" ) );
				}

				QStringList donorBones = riggingBoneNames( nif, donorShape );
				for ( int slot = 0; slot < donorBones.size(); slot++ ) {
					const QString & boneName = donorBones.at( slot );
					auto * boneItem = new QTreeWidgetItem( donorItem );
					boneItem->setText( 0, QStringLiteral( "%1  %2" ).arg( slot )
						.arg( boneName.isEmpty() ? QObject::tr( "<unnamed>" ) : boneName ) );
					bool alreadyBound = !boneName.isEmpty() && receiverBones.contains( boneName );
					boneItem->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverBoneRow );
					boneItem->setText( 1, alreadyBound ? QObject::tr( "Bound" )
						: compatible ? QObject::tr( "Missing" ) : QObject::tr( "Unavailable" ) );
					if ( compatible && !boneName.isEmpty() ) {
						boneItem->setData( 0, Qt::UserRole, donorBlock );
						boneItem->setData( 0, Qt::UserRole + 1, slot );
						boneItem->setData( 0, Qt::UserRole + 2, boneName );
						boneItem->setData( 0, Qt::UserRole + 3, alreadyBound );
						if ( !alreadyBound ) missingCount++;
					} else {
						boneItem->setFlags( boneItem->flags() & ~Qt::ItemIsSelectable & ~Qt::ItemIsEnabled );
					}
				}
				const QColor donorSegmentColour( 92, 190, 200 );
				QVector<RigSegmentRange> donorSegments = riggingReadSegmentRanges( nif, donorShape );
				for ( const RigSegmentRange & parentRange : donorSegments ) {
					if ( parentRange.subsegment >= 0 ) continue;
					auto * segmentItem = new QTreeWidgetItem( donorItem );
					segmentItem->setText( 0, QObject::tr( "SEG %1  Segment %1" ).arg( parentRange.segment ) );
					segmentItem->setText( 1, QObject::tr( "Binary faces" ) );
					segmentItem->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverSegmentRow );
					segmentItem->setData( 0, RiggingReceiverSegmentRole, parentRange.segment );
					segmentItem->setData( 0, RiggingReceiverSubsegmentRole, -1 );
					segmentItem->setData( 0, Qt::UserRole, donorBlock );
					segmentItem->setForeground( 0, donorSegmentColour );
					segmentItem->setForeground( 1, donorSegmentColour );
					QFont segmentFont = segmentItem->font( 0 );
					segmentFont.setBold( true );
					segmentItem->setFont( 0, segmentFont );
					for ( const RigSegmentRange & childRange : donorSegments ) {
						if ( childRange.segment != parentRange.segment || childRange.subsegment < 0 ) continue;
						auto * subitem = new QTreeWidgetItem( segmentItem );
						subitem->setText( 0, QObject::tr( "SUB %1.%2  Subsegment %1.%2" )
							.arg( childRange.segment ).arg( childRange.subsegment ) );
						subitem->setText( 1, QObject::tr( "%1 faces" ).arg( childRange.triangleCount ) );
						subitem->setData( 0, RiggingReceiverRowTypeRole, RiggingReceiverSubsegmentRow );
						subitem->setData( 0, RiggingReceiverSegmentRole, childRange.segment );
						subitem->setData( 0, RiggingReceiverSubsegmentRole, childRange.subsegment );
						subitem->setData( 0, Qt::UserRole, donorBlock );
						subitem->setForeground( 0, donorSegmentColour );
						subitem->setForeground( 1, donorSegmentColour );
					}
					segmentItem->setExpanded( true );
				}
				donorItem->setExpanded( true );
			}
		}
		if ( !valid ) {
			contextBoneStatus->setText( QObject::tr( "Select a valid primary receiver mesh." ) );
		} else if ( !ogl || secondaryCount == 0 ) {
			contextBoneStatus->setText( QObject::tr(
				"Shift-select one or more secondary skinned meshes in the viewport; the active mesh remains the receiver." ) );
		} else if ( missingCount == 0 ) {
			contextBoneStatus->setText( incompatibleCount > 0
				? QObject::tr( "No transferable bones. Secondary meshes must share the receiver's in-file Skeleton Root and FO4 BSSkin layout." )
				: QObject::tr( "All bones from the selected secondary meshes are already bound to the receiver." ) );
		} else {
			contextBoneStatus->setText( QObject::tr(
				"%1 secondary mesh(es) · %2 missing binding(s). Select donor bones, then add them to the receiver." )
				.arg( secondaryCount ).arg( missingCount ) );
		}
		updateContextButton();
		const bool showDonors = secondaryCount > 0;
		donorTree->setVisible( showDonors );
		contextBindButton->setVisible( showDonors );
		contextBoneStatus->setVisible( showDonors );
		contextGroup->setTitle( showDonors
			? QObject::tr( "Selected-mesh bone && segment transfer" )	// && : a group box title is a mnemonic
			: QObject::tr( "Receiver bones && segments" ) );
		boneSearch->setPlaceholderText( showDonors
			? QObject::tr( "Search receiver and donor bones..." )
			: QObject::tr( "Search receiver bones and segments..." ) );
		applyBoneFilter();
		loadOverlay->setEnabled( valid );
		paintButton->setEnabled( valid && riggingIsReceiverBoneRow( boneTree->currentItem() ) && ogl );
		const int currentType = boneTree->currentItem()
			? boneTree->currentItem()->data( 0, RiggingReceiverRowTypeRole ).toInt() : -1;
		segmentPaintButton->setEnabled( valid && ogl && ( currentType == RiggingReceiverSegmentRow
			|| currentType == RiggingReceiverSubsegmentRow ) );

		for ( const auto & action : actions ) {
			SpellPtr spell = SpellBook::lookup( action.second );
			action.first->setEnabled( valid && spell && spell->isApplicable( nif, shape ) );
		}
		*refreshingBoneTrees = false;
	};
	*refreshAfterSegmentEdit = [=]() { refresh( nif->getBlockIndex( *targetBlock ) ); };

	auto applySegmentMutation = [=]( const QString & label,
		const std::function<bool( QVector<RigSegmentDefinition> &, QVector<int> &, QVector<int> &, QString & )> & mutate,
		bool notify = true ) {
		QModelIndex shape = nif->getBlockIndex( *targetBlock );
		if ( !nif->blockInherits( shape, "BSSubIndexTriShape" ) ) return false;
		QVector<RigSegmentDefinition> definitions = riggingReadSegmentDefinitions( nif, shape );
		QVector<int> segments, subsegments;
		riggingReadTriangleMembership( nif, shape, segments, subsegments );
		QString error;
		if ( !mutate( definitions, segments, subsegments, error ) || definitions.isEmpty() ) {
			if ( notify && !error.isEmpty() ) QMessageBox::warning( mw, QObject::tr( "Edit Segments" ), error );
			return false;
		}
		stopSegmentPainting();
		resetHeatmap();
		*segmentCommitting = true;
		bool ok = nifSnapshotOp( nif, label, [&]() {
			return riggingWriteSegmentLayout( nif, shape, definitions, segments, subsegments, error );
		} );
		*segmentCommitting = false;
		refresh( nif->getBlockIndex( *targetBlock ) );
		if ( !ok && notify ) QMessageBox::warning( mw, QObject::tr( "Edit Segments" ),
			error.isEmpty() ? QObject::tr( "The segment edit could not be stored as one Undo step." ) : error );
		return ok;
	};

	auto nextSegmentUserIndex = []( const QVector<RigSegmentDefinition> & definitions ) {
		quint32 next = 0;
		auto include = [&]( const RigSegmentSharedEntry & entry ) {
			if ( entry.userIndex != std::numeric_limits<quint32>::max() )
				next = qMax( next, entry.userIndex + 1U );
		};
		for ( const RigSegmentDefinition & definition : definitions ) {
			include( definition.parent );
			for ( const RigSegmentSharedEntry & child : definition.children ) include( child );
		}
		return next;
	};

	std::function<void( QTreeWidgetItem * )> editSegmentIds;
	editSegmentIds = [=]( QTreeWidgetItem * item ) {
		if ( !item ) return;
		const int type = item->data( 0, RiggingReceiverRowTypeRole ).toInt();
		if ( type != RiggingReceiverSegmentRow && type != RiggingReceiverSubsegmentRow ) return;
		const int segment = item->data( 0, RiggingReceiverSegmentRole ).toInt();
		const int subsegment = item->data( 0, RiggingReceiverSubsegmentRole ).toInt();
		if ( subsegment < 0 ) {
			QMessageBox::information( mw, QObject::tr( "Segment Identity" ), QObject::tr(
				"Top-level segments have no stored name. Their identity is their fixed array index (SEG %1). "
				"Subsegments expose editable User Index and Bone ID fields." ).arg( segment ) );
			return;
		}
		QVector<RigSegmentDefinition> current = riggingReadSegmentDefinitions( nif,
			nif->getBlockIndex( *targetBlock ) );
		if ( segment < 0 || segment >= current.size()
			|| ( subsegment >= 0 && subsegment >= current.at( segment ).children.size() ) ) return;
		const RigSegmentSharedEntry entry = subsegment >= 0
			? current.at( segment ).children.at( subsegment ) : current.at( segment ).parent;
		bool accepted = false;
		int oldUser = entry.userIndex == std::numeric_limits<quint32>::max() ? segment : int( qMin<quint32>( entry.userIndex, INT_MAX ) );
		int userIndex = QInputDialog::getInt( mw, QObject::tr( "Edit Segment ID" ),
			QObject::tr( "User Index (the numeric segment identifier stored in the NIF):" ),
			oldUser, 0, INT_MAX, 1, &accepted );
		if ( !accepted ) return;
		QString boneText;
		if ( subsegment >= 0 ) {
			boneText = entry.boneId == std::numeric_limits<quint32>::max()
				? QStringLiteral( "FFFFFFFF" ) : QString::number( entry.boneId, 16 ).toUpper();
			boneText = QInputDialog::getText( mw, QObject::tr( "Edit Subsegment Bone ID" ),
				QObject::tr( "Bone ID (8 hexadecimal digits; FFFFFFFF means none):" ),
				QLineEdit::Normal, boneText, &accepted ).trimmed();
			if ( !accepted ) return;
			bool boneOk = false;
			quint32 parsed = boneText.toUInt( &boneOk, 16 );
			if ( !boneOk ) {
				QMessageBox::warning( mw, QObject::tr( "Edit Segment ID" ),
					QObject::tr( "Bone ID must be an unsigned hexadecimal value." ) );
				return;
			}
			applySegmentMutation( QObject::tr( "Edit subsegment %1.%2 IDs" ).arg( segment ).arg( subsegment ),
				[=]( auto & definitions, auto &, auto &, QString & ) {
					definitions[segment].children[subsegment].userIndex = quint32( userIndex );
					definitions[segment].children[subsegment].boneId = parsed;
					return true;
				} );
		}
	};

	for ( const auto & action : actions ) {
		QObject::connect( action.first, &QPushButton::clicked, panel, [=]() {
			QModelIndex shape = nif->getBlockIndex( *targetBlock );
			if ( skope && riggingIsSkinnedShape( nif, shape ) )
				skope->castSpell( action.second, shape );
			refresh( nif->getBlockIndex( *targetBlock ) );
		} );
	}
	auto selectedDonorRefs = [=]() {
		QVector<RiggingContextBoneRef> requested;
		for ( QTreeWidgetItem * item : donorTree->selectedItems() ) {
			QVariant donorData = item->data( 0, Qt::UserRole );
			QVariant slotData = item->data( 0, Qt::UserRole + 1 );
			if ( !donorData.isValid() || !slotData.isValid() )
				continue;
			int donorBlock = donorData.toInt();
			int donorSlot = slotData.toInt();
			if ( donorBlock >= 0 && donorSlot >= 0 )
				requested.append( { donorBlock, donorSlot } );
		}
		return requested;
	};
	auto selectedDonorSegmentRefs = [=]() {
		QVector<RiggingContextSegmentRef> requested;
		for ( QTreeWidgetItem * item : donorTree->selectedItems() ) {
			const int type = item->data( 0, RiggingReceiverRowTypeRole ).toInt();
			if ( type != RiggingReceiverSegmentRow && type != RiggingReceiverSubsegmentRow ) continue;
			bool blockOk = false, segmentOk = false;
			int donorBlock = item->data( 0, Qt::UserRole ).toInt( &blockOk );
			int segment = item->data( 0, RiggingReceiverSegmentRole ).toInt( &segmentOk );
			int subsegment = item->data( 0, RiggingReceiverSubsegmentRole ).toInt();
			if ( blockOk && segmentOk ) requested.append( { donorBlock, segment, subsegment } );
		}
		return requested;
	};
	auto performContextAdd = [=]( const QVector<RiggingContextBoneRef> & requested, bool notify ) {
		if ( requested.isEmpty() ) return 0;
		stopPainting();
		resetHeatmap();
		QString error;
		int added = riggingBindContextBones( nif, *targetBlock, requested, error );
		refresh( nif->getBlockIndex( *targetBlock ) );
		if ( added < 0 ) {
			contextBoneStatus->setText( error );
			if ( notify ) QMessageBox::warning( mw, QObject::tr( "Selected-mesh Bone Transfer" ), error );
		} else if ( added == 0 ) {
			contextBoneStatus->setText( QObject::tr( "No new receiver bindings were needed." ) );
		} else {
			contextBoneStatus->setText( QObject::tr(
				"Added %1 bone binding(s) to the primary receiver as one Undo step. Donor meshes were unchanged." ).arg( added ) );
		}
		return added;
	};
	auto performContextTransfer = [=]( const QVector<RiggingContextBoneRef> & requested, bool notify ) {
		if ( requested.isEmpty() ) return 0;
		stopPainting();
		resetHeatmap();
		QString error;
		bool boundsUpdated = false;
		int changed = riggingTransferContextWeights( nif, *targetBlock, requested, boundsUpdated, error );
		refresh( nif->getBlockIndex( *targetBlock ) );
		if ( changed < 0 ) {
			contextBoneStatus->setText( error );
			if ( notify ) QMessageBox::warning( mw, QObject::tr( "Selected Bone Weight Transfer" ), error );
		} else if ( changed == 0 ) {
			contextBoneStatus->setText( QObject::tr( "The selected donor channels already match the receiver." ) );
		} else {
			contextBoneStatus->setText( boundsUpdated
				? QObject::tr( "Transferred selected bone channels onto %1 receiver vertices as one Undo step." ).arg( changed )
				: QObject::tr( "Transferred selected bone channels onto %1 vertices; bone bounds could not be recalculated." ).arg( changed ) );
		}
		return changed;
	};
	auto performContextSegmentTransfer = [=]( const QVector<RiggingContextSegmentRef> & requested,
		QTreeWidgetItem * receiver, bool notify ) {
		if ( requested.isEmpty() || !receiver ) return 0;
		const int type = receiver->data( 0, RiggingReceiverRowTypeRole ).toInt();
		if ( type != RiggingReceiverSegmentRow && type != RiggingReceiverSubsegmentRow ) return 0;
		const int segment = receiver->data( 0, RiggingReceiverSegmentRole ).toInt();
		const int subsegment = receiver->data( 0, RiggingReceiverSubsegmentRole ).toInt();
		stopSegmentPainting();
		resetHeatmap();
		QString error;
		*segmentCommitting = true;
		int changed = riggingTransferContextSegments( nif, *targetBlock, segment, subsegment, requested, error );
		*segmentCommitting = false;
		refresh( nif->getBlockIndex( *targetBlock ) );
		if ( changed < 0 ) {
			if ( notify ) QMessageBox::warning( mw, QObject::tr( "Segment Face Transfer" ), error );
		} else if ( changed == 0 ) {
			contextBoneStatus->setText( QObject::tr( "The selected donor binary membership already matches this receiver channel." ) );
		} else {
			contextBoneStatus->setText( QObject::tr(
				"Transferred nearest-surface binary membership onto %1 receiver faces as one Undo step." ).arg( changed ) );
		}
		return changed;
	};
	boneTree->donorDrop = [=]( QTreeWidget * source ) {
		if ( source != donorTree ) return;
		QVector<RiggingContextBoneRef> requested = selectedDonorRefs();
		QVector<RiggingContextSegmentRef> requestedSegments = selectedDonorSegmentRefs();
		if ( !requestedSegments.isEmpty() ) {
			performContextSegmentTransfer( requestedSegments, boneTree->currentItem(), true );
			return;
		}
		int added = performContextAdd( requested, true );
		if ( added == 0 && !requested.isEmpty() )
			contextBoneStatus->setText( QObject::tr(
				"Those donor bones are already bound. Use right-click Transfer Selected Weights to copy their channels." ) );
	};
	QObject::connect( contextBindButton, &QPushButton::clicked, panel, [=]() {
		performContextAdd( selectedDonorRefs(), true );
	} );

	QObject::connect( boneTree, &QTreeWidget::itemDoubleClicked, panel,
		[=]( QTreeWidgetItem * item, int column ) {
			if ( column == 1 && riggingIsReceiverBoneRow( item ) )
				boneTree->editItem( item, 1 );
			else if ( column == 1 )
				editSegmentIds( item );
		} );
	auto * renameShortcut = new QShortcut( QKeySequence( Qt::Key_F2 ), boneTree );
	renameShortcut->setContext( Qt::WidgetWithChildrenShortcut );
	QObject::connect( renameShortcut, &QShortcut::activated, panel, [=]() {
		if ( riggingIsReceiverBoneRow( boneTree->currentItem() ) )
			boneTree->editItem( boneTree->currentItem(), 1 );
		else
			editSegmentIds( boneTree->currentItem() );
	} );
	QObject::connect( boneTree, &QTreeWidget::itemChanged, panel,
		[=]( QTreeWidgetItem * item, int column ) {
			if ( *refreshingBoneTrees || !item || column != 1 )
				return;
			bool slotOk = false;
			int slot = item->data( 0, Qt::UserRole + 1 ).toInt( &slotOk );
			int node = item->data( 0, Qt::UserRole + 3 ).toInt();
			QString oldName = item->data( 0, Qt::UserRole + 2 ).toString();
			QString newName = item->text( 1 ).trimmed();
			auto restoreName = [=]() {
				QSignalBlocker blocker( boneTree );
				item->setText( 1, oldName.isEmpty() ? QObject::tr( "<unnamed>" ) : oldName );
			};
			if ( !slotOk || slot < 0 || node < 0 || newName == oldName ) {
				restoreName();
				return;
			}
			if ( newName.isEmpty() || newName == QObject::tr( "<unnamed>" ) ) {
				restoreName();
				QMessageBox::warning( mw, QObject::tr( "Rename Skin Bone" ),
					QObject::tr( "A skin-bone name cannot be empty." ) );
				return;
			}
			QStringList names = riggingBoneNames( nif, nif->getBlockIndex( *targetBlock ) );
			for ( int i = 0; i < names.size(); i++ ) {
				if ( i != slot && names.at( i ).compare( newName, Qt::CaseInsensitive ) == 0 ) {
					restoreName();
					QMessageBox::warning( mw, QObject::tr( "Rename Skin Bone" ),
						QObject::tr( "The receiver already contains a bone named '%1'." ).arg( newName ) );
					return;
				}
			}
			bool sharedOutsideReceiver = false;
			for ( int block = 0; block < nif->getBlockCount(); block++ ) {
				QModelIndex candidate = nif->getBlockIndex( block );
				if ( block == *targetBlock || !riggingIsSkinnedShape( nif, candidate ) ) continue;
				QModelIndex candidateBones = nif->getIndex( riggingSkinInstance( nif, candidate ), "Bones" );
				for ( int i = 0; i < nif->rowCount( candidateBones ); i++ ) {
					if ( nif->getLink( nif->getIndex( candidateBones, i ) ) == node ) {
						sharedOutsideReceiver = true;
						break;
					}
				}
				if ( sharedOutsideReceiver ) break;
			}
			QModelIndex sourceNode = nif->getBlockIndex( node );
			int parent = sharedOutsideReceiver ? riggingSceneParent( nif, node ) : -1;
			if ( sharedOutsideReceiver ) {
				QModelIndex receiverSkin = riggingSkinInstance( nif, nif->getBlockIndex( *targetBlock ) );
				int receiverSkinBlock = nif->getBlockNumber( receiverSkin );
				int receiverSkinOwners = 0;
				for ( int block = 0; block < nif->getBlockCount(); block++ )
					if ( riggingIsTriShape( nif, nif->getBlockIndex( block ) )
						&& nif->getLink( nif->getBlockIndex( block ), "Skin" ) == receiverSkinBlock ) receiverSkinOwners++;
				if ( receiverSkinOwners != 1 ) {
					restoreName();
					QMessageBox::warning( mw, QObject::tr( "Rename Skin Bone" ), QObject::tr(
						"The receiver's BSSkin::Instance is shared by another shape, so its binding cannot be redirected independently." ) );
					return;
				}
			}
			if ( sharedOutsideReceiver && ( parent < 0 || !Transform::canConstruct( nif, sourceNode ) ) ) {
				restoreName();
				QMessageBox::warning( mw, QObject::tr( "Rename Skin Bone" ), QObject::tr(
					"This bone is shared, but its single parent/transform cannot be read. A receiver-local clone was not created." ) );
				return;
			}
			Transform sourceTransform;
			quint32 sourceFlags = 0;
			if ( sharedOutsideReceiver ) {
				sourceTransform = Transform( nif, sourceNode );
				sourceFlags = nif->get<quint32>( sourceNode, "Flags" );
			}
			stopPainting();
			resetHeatmap();
			bool wrote = false;
			bool snapshot = nifSnapshotOp( nif,
				QObject::tr( "Rename skin bone '%1' to '%2'" ).arg( oldName, newName ), [&]() {
					if ( !sharedOutsideReceiver ) {
						wrote = nif->set<QString>( nif->getBlockIndex( node ), "Name", newName );
						return;
					}
					QPersistentModelIndex receiverSkin = riggingSkinInstance( nif, nif->getBlockIndex( *targetBlock ) );
					QModelIndex created = nif->insertNiBlock( "NiNode", -1 );
					if ( !created.isValid() ) return;
					nif->assignString( created, "Name", newName, false );
					wrote = nif->set<quint32>( created, "Flags", sourceFlags );
					sourceTransform.writeBack( nif, created );
					int clone = nif->getBlockNumber( created );
					wrote = addLink( nif, nif->getBlockIndex( parent ), "Children", clone ) && wrote;
					QModelIndex receiverBones = nif->getIndex( receiverSkin, "Bones" );
					wrote = nif->setLink( nif->getIndex( receiverBones, slot ), clone ) && wrote;
				} );
			if ( !snapshot || !wrote ) {
				restoreName();
				QMessageBox::warning( mw, QObject::tr( "Rename Skin Bone" ),
					QObject::tr( "The skeleton node could not be renamed as an Undo step." ) );
				return;
			}
			refresh( nif->getBlockIndex( *targetBlock ) );
			contextBoneStatus->setText( sharedOutsideReceiver
				? QObject::tr( "Created and rebound a receiver-local NiNode named '%1' at the original bone position. Donors keep '%2'." )
					.arg( newName, oldName )
				: QObject::tr( "Renamed receiver bone '%1' to '%2'." ).arg( oldName, newName ) );
		} );

	QObject::connect( donorTree, &QTreeWidget::customContextMenuRequested, panel,
		[=]( const QPoint & pos ) {
			QTreeWidgetItem * clicked = donorTree->itemAt( pos );
			if ( clicked && ( clicked->flags() & Qt::ItemIsSelectable ) && !clicked->isSelected() ) {
				donorTree->clearSelection();
				clicked->setSelected( true );
				donorTree->setCurrentItem( clicked );
			}
			QVector<RiggingContextBoneRef> requested = selectedDonorRefs();
			QVector<RiggingContextSegmentRef> requestedSegments = selectedDonorSegmentRefs();
			bool anyMissing = false, allBound = !requested.isEmpty();
			for ( QTreeWidgetItem * item : donorTree->selectedItems() ) {
				if ( item->data( 0, RiggingReceiverRowTypeRole ).toInt() != RiggingReceiverBoneRow
					|| !item->data( 0, Qt::UserRole ).isValid() ) continue;
				bool bound = item->data( 0, Qt::UserRole + 3 ).toBool();
				anyMissing = anyMissing || !bound;
				allBound = allBound && bound;
			}
			QMenu menu( donorTree );
			QAction * add = menu.addAction( QObject::tr( "Add Selected Bindings to Receiver" ) );
			add->setEnabled( anyMissing );
			QAction * transfer = menu.addAction( QObject::tr( "Transfer Selected Weights to Receiver" ) );
			transfer->setEnabled( allBound );
			QAction * addTransfer = menu.addAction( QObject::tr( "Add Bindings, then Transfer Selected Weights" ) );
			addTransfer->setEnabled( !requested.isEmpty() && anyMissing );
			QAction * transferSegments = menu.addAction( QObject::tr( "Transfer Selected Binary Faces to Active Receiver Segment" ) );
			const int receiverType = boneTree->currentItem()
				? boneTree->currentItem()->data( 0, RiggingReceiverRowTypeRole ).toInt() : -1;
			transferSegments->setEnabled( !requestedSegments.isEmpty()
				&& ( receiverType == RiggingReceiverSegmentRow || receiverType == RiggingReceiverSubsegmentRow ) );
			menu.addSeparator();
			QAction * selectVisible = menu.addAction( QObject::tr( "Select All Visible Donor Bones" ) );
			QAction * selectVisibleSegments = menu.addAction( QObject::tr( "Select All Visible Donor Segments" ) );
			QAction * chosen = menu.exec( donorTree->viewport()->mapToGlobal( pos ) );
			if ( chosen == add ) {
				performContextAdd( requested, true );
			} else if ( chosen == transfer ) {
				performContextTransfer( requested, true );
			} else if ( chosen == addTransfer ) {
				int added = performContextAdd( requested, true );
				if ( added >= 0 ) performContextTransfer( requested, true );
			} else if ( chosen == transferSegments ) {
				performContextSegmentTransfer( requestedSegments, boneTree->currentItem(), true );
			} else if ( chosen == selectVisible ) {
				donorTree->clearSelection();
				for ( int row = 0; row < donorTree->topLevelItemCount(); row++ ) {
					QTreeWidgetItem * donor = donorTree->topLevelItem( row );
					for ( int child = 0; child < donor->childCount(); child++ ) {
						QTreeWidgetItem * bone = donor->child( child );
						if ( !donor->isHidden() && !bone->isHidden()
							&& bone->data( 0, Qt::UserRole ).isValid()
							&& bone->data( 0, Qt::UserRole + 1 ).isValid()
							&& ( bone->flags() & Qt::ItemIsSelectable ) ) bone->setSelected( true );
					}
				}
			} else if ( chosen == selectVisibleSegments ) {
				donorTree->clearSelection();
				std::function<void( QTreeWidgetItem * )> selectSegments = [&]( QTreeWidgetItem * item ) {
					if ( !item || item->isHidden() ) return;
					const int type = item->data( 0, RiggingReceiverRowTypeRole ).toInt();
					if ( ( type == RiggingReceiverSegmentRow || type == RiggingReceiverSubsegmentRow )
						&& ( item->flags() & Qt::ItemIsSelectable ) ) item->setSelected( true );
					for ( int child = 0; child < item->childCount(); child++ ) selectSegments( item->child( child ) );
				};
				for ( int row = 0; row < donorTree->topLevelItemCount(); row++ )
					selectSegments( donorTree->topLevelItem( row ) );
			}
		} );

	QObject::connect( boneTree, &QTreeWidget::customContextMenuRequested, panel,
		[=]( const QPoint & pos ) {
			QTreeWidgetItem * clicked = boneTree->itemAt( pos );
			if ( clicked && !clicked->isSelected() ) {
				boneTree->clearSelection();
				clicked->setSelected( true );
				boneTree->setCurrentItem( clicked );
			}
			QSet<int> receiverSlots;
			QSet<QString> receiverNames;
			for ( QTreeWidgetItem * item : boneTree->selectedItems() ) {
				if ( !riggingIsReceiverBoneRow( item ) ) continue;
				bool ok = false;
				int slot = item->data( 0, Qt::UserRole + 1 ).toInt( &ok );
				if ( ok ) receiverSlots.insert( slot );
				receiverNames.insert( item->data( 0, Qt::UserRole + 2 ).toString() );
			}
			QVector<RiggingContextBoneRef> donorRefs = selectedDonorRefs();
			QVector<RiggingContextSegmentRef> donorSegmentRefs = selectedDonorSegmentRefs();
			QTreeWidgetItem * activeItem = boneTree->currentItem();
			const int activeType = activeItem
				? activeItem->data( 0, RiggingReceiverRowTypeRole ).toInt() : -1;
			const bool activeSegment = activeType == RiggingReceiverSegmentRow
				|| activeType == RiggingReceiverSubsegmentRow;
			const int activeSegmentIndex = activeSegment
				? activeItem->data( 0, RiggingReceiverSegmentRole ).toInt() : -1;
			const int activeSubsegmentIndex = activeSegment
				? activeItem->data( 0, RiggingReceiverSubsegmentRole ).toInt() : -1;
			bool donorAllBound = !donorRefs.isEmpty();
			for ( QTreeWidgetItem * item : donorTree->selectedItems() )
				if ( item->data( 0, Qt::UserRole ).isValid() )
					donorAllBound = donorAllBound && item->data( 0, Qt::UserRole + 3 ).toBool();
			QMenu menu( boneTree );
			QAction * addNew = menu.addAction( QObject::tr( "Add Brand-New Bone..." ) );
			addNew->setEnabled( riggingIsReceiverBoneRow( boneTree->currentItem() ) );
			QAction * rename = menu.addAction( QObject::tr( "Rename Active Bone (F2)" ) );
			rename->setEnabled( riggingIsReceiverBoneRow( boneTree->currentItem() ) );
			QAction * selectDonors = menu.addAction( QObject::tr( "Select Matching Donor Bones" ) );
			selectDonors->setEnabled( !receiverNames.isEmpty() );
			QAction * transfer = menu.addAction( QObject::tr( "Transfer Weights from Selected Donor Bones" ) );
			transfer->setEnabled( donorAllBound );
			menu.addSeparator();
			QAction * remove = menu.addAction( QObject::tr( "Delete Selected Bone(s) from Receiver..." ) );
			remove->setEnabled( !receiverSlots.isEmpty() );
			menu.addSeparator();
			QAction * addSegment = menu.addAction( QObject::tr( "Add New Segment" ) );
			addSegment->setEnabled( nif->blockInherits( nif->getBlockIndex( *targetBlock ), "BSSubIndexTriShape" ) );
			QAction * addSubsegment = menu.addAction( QObject::tr( "Add New Subsegment" ) );
			addSubsegment->setEnabled( activeSegment );
			QAction * editSegment = menu.addAction( activeSubsegmentIndex >= 0
				? QObject::tr( "Edit Active Subsegment IDs (F2)..." )
				: QObject::tr( "Explain Active Segment Identity (F2)..." ) );
			editSegment->setEnabled( activeSegment );
			QAction * transferSegment = menu.addAction( QObject::tr( "Transfer Selected Donor Binary Faces Here" ) );
			transferSegment->setEnabled( activeSegment && !donorSegmentRefs.isEmpty() );
			QAction * deleteSegment = menu.addAction( activeSubsegmentIndex >= 0
				? QObject::tr( "Delete Active Subsegment (Faces to Segment 0)..." )
				: QObject::tr( "Delete Active Segment (Faces to Segment 0)..." ) );
			deleteSegment->setEnabled( activeSegment && ( activeSubsegmentIndex >= 0 || activeSegmentIndex > 0 ) );
			QAction * chosen = menu.exec( boneTree->viewport()->mapToGlobal( pos ) );
			if ( chosen == addSegment ) {
				applySegmentMutation( QObject::tr( "Add segment" ),
					[=]( auto & definitions, auto &, auto &, QString & ) {
						RigSegmentDefinition added;
						added.parent.userIndex = quint32( definitions.size() );
						definitions.append( added );
						return true;
					} );
			} else if ( chosen == addSubsegment && activeSegment ) {
				applySegmentMutation( QObject::tr( "Add subsegment to segment %1" ).arg( activeSegmentIndex ),
					[=]( auto & definitions, auto &, auto &, QString & error ) {
						if ( activeSegmentIndex < 0 || activeSegmentIndex >= definitions.size() ) {
							error = QObject::tr( "The active segment no longer exists." );
							return false;
						}
						RigSegmentSharedEntry added;
						added.userIndex = nextSegmentUserIndex( definitions );
						definitions[activeSegmentIndex].children.append( added );
						return true;
					} );
			} else if ( chosen == editSegment ) {
				editSegmentIds( activeItem );
			} else if ( chosen == transferSegment ) {
				performContextSegmentTransfer( donorSegmentRefs, activeItem, true );
			} else if ( chosen == deleteSegment && activeSegment ) {
				const QString kind = activeSubsegmentIndex >= 0 ? QObject::tr( "subsegment" ) : QObject::tr( "segment" );
				if ( QMessageBox::question( mw, QObject::tr( "Delete Segment" ), QObject::tr(
					"Delete this %1? Every face assigned to it will be reassigned to Segment 0. This is one Undo step." ).arg( kind ) )
					!= QMessageBox::Yes ) return;
				applySegmentMutation( QObject::tr( "Delete %1" ).arg( kind ),
					[=]( auto & definitions, auto & segments, auto & subsegments, QString & error ) {
						if ( activeSegmentIndex < 0 || activeSegmentIndex >= definitions.size() ) {
							error = QObject::tr( "The active segment no longer exists." );
							return false;
						}
						if ( activeSubsegmentIndex >= 0 ) {
							if ( activeSubsegmentIndex >= definitions.at( activeSegmentIndex ).children.size() ) return false;
							for ( int face = 0; face < segments.size(); face++ ) {
								if ( segments[face] != activeSegmentIndex ) continue;
								if ( subsegments[face] == activeSubsegmentIndex ) {
									segments[face] = 0;
									subsegments[face] = -1;
								} else if ( subsegments[face] > activeSubsegmentIndex ) {
									subsegments[face]--;
								}
							}
							definitions[activeSegmentIndex].children.removeAt( activeSubsegmentIndex );
						} else {
							if ( activeSegmentIndex == 0 ) {
								error = QObject::tr( "Segment 0 is the required fallback and cannot be deleted." );
								return false;
							}
							for ( int face = 0; face < segments.size(); face++ ) {
								if ( segments[face] == activeSegmentIndex ) {
									segments[face] = 0;
									subsegments[face] = -1;
								} else if ( segments[face] > activeSegmentIndex ) {
									segments[face]--;
								}
							}
							definitions.removeAt( activeSegmentIndex );
						}
						return true;
					} );
			} else if ( chosen == addNew && riggingIsReceiverBoneRow( boneTree->currentItem() ) ) {
				bool slotOk = false;
				int templateSlot = boneTree->currentItem()->data( 0, Qt::UserRole + 1 ).toInt( &slotOk );
				QStringList existing = riggingBoneNames( nif, nif->getBlockIndex( *targetBlock ) );
				QString suggestion = QStringLiteral( "NewBone" );
				int suffix = 1;
				auto containsName = [&]( const QString & candidate ) {
					for ( const QString & name : existing )
						if ( name.compare( candidate, Qt::CaseInsensitive ) == 0 ) return true;
					return false;
				};
				while ( containsName( suggestion ) ) suggestion = QStringLiteral( "NewBone_%1" ).arg( suffix++ );
				bool accepted = false;
				QString name = QInputDialog::getText( mw, QObject::tr( "Add Brand-New Receiver Bone" ),
					QObject::tr( "Bone name:" ), QLineEdit::Normal, suggestion, &accepted ).trimmed();
				if ( !accepted || !slotOk ) return;
				stopPainting();
				resetHeatmap();
				QString error;
				int newSlot = riggingAddNewReceiverBone( nif, *targetBlock, templateSlot, name, error );
				refresh( nif->getBlockIndex( *targetBlock ) );
				if ( newSlot < 0 ) {
					contextBoneStatus->setText( error );
					QMessageBox::warning( mw, QObject::tr( "Add Brand-New Receiver Bone" ), error );
				} else {
					QTreeWidgetItem * created = boneTree->topLevelItem( newSlot );
					if ( created ) {
						created->setSelected( true );
						boneTree->setCurrentItem( created );
					}
					contextBoneStatus->setText( QObject::tr(
						"Created a brand-new NiNode '%1' beside the active bone and appended a zero-influence receiver binding." ).arg( name ) );
				}
			} else if ( chosen == rename && riggingIsReceiverBoneRow( boneTree->currentItem() ) ) {
				boneTree->editItem( boneTree->currentItem(), 1 );
			} else if ( chosen == selectDonors ) {
				donorTree->clearSelection();
				for ( int row = 0; row < donorTree->topLevelItemCount(); row++ ) {
					QTreeWidgetItem * donor = donorTree->topLevelItem( row );
					for ( int child = 0; child < donor->childCount(); child++ ) {
						QTreeWidgetItem * bone = donor->child( child );
						if ( receiverNames.contains( bone->data( 0, Qt::UserRole + 2 ).toString() )
							&& ( bone->flags() & Qt::ItemIsSelectable ) ) {
							bone->setSelected( true );
							donor->setExpanded( true );
						}
					}
				}
			} else if ( chosen == transfer ) {
				performContextTransfer( donorRefs, true );
			} else if ( chosen == remove ) {
				QStringList labels;
				for ( QTreeWidgetItem * item : boneTree->selectedItems() )
					if ( riggingIsReceiverBoneRow( item ) ) labels << item->text( 1 );
				if ( QMessageBox::question( mw, QObject::tr( "Delete Receiver Bones" ),
					QObject::tr( "Delete %1 selected receiver bone binding(s) and their vertex influences?\n\n%2\n\n"
						"Exclusive unused leaf NiNodes are deleted; shared donor/skeleton nodes are kept. This is one Undo step." )
						.arg( receiverSlots.size() ).arg( labels.join( QStringLiteral( "\n" ) ) ) ) != QMessageBox::Yes )
					return;
				stopPainting();
				resetHeatmap();
				QString error;
				bool boundsUpdated = false;
				int removed = riggingRemoveContextBones( nif, *targetBlock, receiverSlots, boundsUpdated, error );
				refresh( nif->getBlockIndex( *targetBlock ) );
				if ( removed < 0 ) {
					contextBoneStatus->setText( error );
					QMessageBox::warning( mw, QObject::tr( "Delete Receiver Bones" ), error );
				} else {
					contextBoneStatus->setText( boundsUpdated
						? QObject::tr( "Removed %1 receiver binding(s) and remapped their weights as one Undo step." ).arg( removed )
						: QObject::tr( "Removed %1 receiver binding(s); bone bounds could not be recalculated." ).arg( removed ) );
				}
			}
	} );
	if ( ogl )
		QObject::connect( ogl, &GLView::objectSelectionChanged, panel, [=]() {
			QElapsedTimer perfT;	// TEMP DIAGNOSTIC (WW_PERF_TEST)
			perfT.start();
			refresh( skope ? skope->currentNifIndex() : QModelIndex() );
			if ( wwEnvIsSet( "WW_PERF_TEST" ) ) {
				QFile f( QApplication::applicationDirPath() + "/ww_perf_test.log" );
				if ( f.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &f ) << "    [rigging refresh: " << perfT.elapsed()
						<< " ms, visible=" << panel->isVisible() << "]\n";
			}
		} );
	if ( skope ) {
		QObject::connect( skope, &NifSkope::currentNifIndexChanged, panel, refresh );
		QObject::connect( skope, &NifSkope::completeLoading, panel,
			[=]( bool, QString & ) {
				stopPainting();
				stopSegmentPainting();
				resetOverlay();
				resetHeatmap();
				*targetBlock = -1;
				QTimer::singleShot( 0, panel, [=]() { refresh( skope->currentNifIndex() ); } );
			} );
	}
	QObject::connect( nif, &QAbstractItemModel::modelReset, panel,
		[=]() {
			stopPainting();
			stopSegmentPainting();
			resetOverlay();
			resetHeatmap();
			QTimer::singleShot( 0, panel, [=]() { refresh( QModelIndex() ); } );
		} );
	QObject::connect( nif, &QAbstractItemModel::rowsInserted, panel,
		[=]() {
			if ( !overlaySoup->isEmpty() ) resetOverlay();
			if ( !heatmapSoup->isEmpty() ) resetHeatmap();
		} );
	QObject::connect( nif, &QAbstractItemModel::rowsRemoved, panel,
		[=]() {
			if ( !overlaySoup->isEmpty() ) resetOverlay();
			if ( !heatmapSoup->isEmpty() ) resetHeatmap();
		} );
	if ( nif->undoStack )
		QObject::connect( nif->undoStack, &QUndoStack::indexChanged, panel,
			[=]() {
				if ( *paintCommitting || *segmentCommitting )
					return;
				stopPainting();
				stopSegmentPainting();
				if ( !overlaySoup->isEmpty() ) resetOverlay();
				if ( !heatmapSoup->isEmpty() ) resetHeatmap();
			} );
	QObject::connect( dock, &QDockWidget::visibilityChanged, panel, [=]( bool visible ) {
		// Repay a tree refresh skipped while hidden before re-applying overlays,
		// so the trees reflect the selection the overlays are computed from.
		if ( visible && *riggingRefreshPending )
			refresh( skope ? skope->currentNifIndex() : QModelIndex() );
		if ( !ogl )
			return;
		if ( visible )
			applyOverlay();
		else
			ogl->clearRiggingDonorPreview();
		if ( visible )
			applyHeatmap();
		else {
			stopPainting();
			stopSegmentPainting();
			ogl->clearRiggingWeightPreview();
		}
	} );
	if ( ogl )
		QObject::connect( panel, &QObject::destroyed, ogl, [=]() {
			ogl->setRiggingWeightPaintMode( false );
			ogl->setSegmentPaintMode( false );
			ogl->clearRiggingDonorPreview();
			ogl->clearRiggingWeightPreview();
		} );

	layout->addStretch( 1 );
	auto * scroll = new QScrollArea( dock );
	scroll->setObjectName( QStringLiteral( "RiggingToolsScrollArea" ) );
	scroll->setWidgetResizable( true );
	scroll->setFrameShape( QFrame::NoFrame );
	scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	scroll->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	scroll->setWidget( panel );
	dock->setWidget( scroll );
	mw->addDockWidget( Qt::RightDockWidgetArea, dock );
	dock->hide();
	QTimer::singleShot( 0, panel,
		[=]() { refresh( skope ? skope->currentNifIndex() : QModelIndex() ); } );
	return dock;
}

QDockWidget * tlCreateVertexPaintManagerDock( NifModel * nif, QMainWindow * mw, GLView * ogl )
{
	auto * dock = new QDockWidget( QObject::tr( "Vertex Paint Manager" ), mw );
	dock->setObjectName( QStringLiteral( "VertexPaintManagerDock" ) );
	dock->setAllowedAreas( Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea );
	auto * panel = new QWidget( dock );
	auto * layout = new QVBoxLayout( panel );
	layout->setContentsMargins( 6, 6, 6, 6 );
	layout->setSpacing( 5 );

	auto * targetHeading = wwHeading( QObject::tr( "Active paint mesh" ), panel );

	layout->addWidget( targetHeading );
	auto * targetStatus = new QLabel( QObject::tr( "Select a BSTriShape." ), panel );
	targetStatus->setObjectName( QStringLiteral( "VertexPaintTargetStatus" ) );
	targetStatus->setWordWrap( true );
	layout->addWidget( targetStatus );

	auto * paintGroup = new QGroupBox( QObject::tr( "Vertex painting" ), panel );
	paintGroup->setObjectName( QStringLiteral( "VertexPaintControls" ) );
	auto * paintLayout = new QVBoxLayout( paintGroup );
	paintLayout->setContentsMargins( 6, 8, 6, 6 );
	paintLayout->setSpacing( 4 );
	auto * topRow = new QHBoxLayout;
	topRow->addWidget( new QLabel( QObject::tr( "Channel" ), paintGroup ) );
	auto * channel = new QComboBox( paintGroup );
	channel->setObjectName( QStringLiteral( "VertexPaintChannel" ) );
	channel->addItems( { QObject::tr( "Color (RGB)" ), QObject::tr( "Alpha" ) } );
	channel->setToolTip( QObject::tr(
		"RGB painting preserves vertex alpha. Alpha painting preserves the vertex RGB colour." ) );
	topRow->addWidget( channel, 1 );
	auto * paintButton = new QPushButton( QObject::tr( "Start Painting" ), paintGroup );
	paintButton->setObjectName( QStringLiteral( "VertexPaintButton" ) );
	paintButton->setCheckable( true );
	paintButton->setEnabled( false );
	topRow->addWidget( paintButton );
	paintLayout->addLayout( topRow );

	auto makeSlider = [=]( const QString & name, const QString & caption, int minimum,
		int maximum, int value, QSlider *& slider, QLabel *& valueLabel ) {
		auto * row = new QHBoxLayout;
		row->addWidget( new QLabel( caption, paintGroup ) );
		slider = new QSlider( Qt::Horizontal, paintGroup );
		slider->setObjectName( name );
		slider->setRange( minimum, maximum );
		slider->setValue( value );
		valueLabel = new QLabel( paintGroup );
		valueLabel->setMinimumWidth( 34 );
		valueLabel->setAlignment( Qt::AlignRight | Qt::AlignVCenter );
		row->addWidget( slider, 1 );
		row->addWidget( valueLabel );
		paintLayout->addLayout( row );
	};
	QSlider * alpha = nullptr, * strength = nullptr, * radius = nullptr;
	QLabel * alphaValue = nullptr, * strengthValue = nullptr, * radiusValue = nullptr;
	makeSlider( QStringLiteral( "VertexPaintAlpha" ), QObject::tr( "Alpha" ),
		0, 100, 100, alpha, alphaValue );
	makeSlider( QStringLiteral( "VertexPaintStrength" ), QObject::tr( "Strength" ),
		1, 100, 25, strength, strengthValue );
	makeSlider( QStringLiteral( "VertexPaintRadius" ), QObject::tr( "Radius" ),
		4, 200, 32, radius, radiusValue );
	auto * paintStatus = new QLabel( QObject::tr(
		"LMB paints. Disable the Brush toolbar toggle to select vertices, edges, or faces." ), paintGroup );
	paintStatus->setObjectName( QStringLiteral( "VertexPaintStatus" ) );
	paintStatus->setWordWrap( true );
	paintStatus->setStyleSheet( QStringLiteral( "QLabel { color: %1; }" ).arg( wwSkinColor( "textMuted" ) ) );
	paintLayout->addWidget( paintStatus );
	layout->addWidget( paintGroup );

	// This is the complete NifSkope color chooser, docked in live-edit mode.
	auto * colorPicker = new ColorPickerPanel( QColor( 255, 255, 255 ), false, panel );
	colorPicker->setObjectName( QStringLiteral( "VertexPaintColorPicker" ) );
	layout->addWidget( colorPicker );
	layout->addStretch( 1 );

	NifSkope * skope = qobject_cast<NifSkope *>( mw );
	auto targetBlock = std::make_shared<int>( -1 );
	auto brushColor = std::make_shared<QColor>( QColor( 255, 255, 255 ) );
	auto stroke = std::make_shared<QMap<int, float>>();
	auto base = std::make_shared<QVector<Color4>>();
	auto preview = std::make_shared<QVector<Color4>>();
	auto changed = std::make_shared<QSet<int>>();
	auto strokeTarget = std::make_shared<int>( -1 );
	auto committing = std::make_shared<bool>( false );

	auto stopPainting = [=]() {
		stroke->clear();
		changed->clear();
		*strokeTarget = -1;
		if ( paintButton->isChecked() ) {
			QSignalBlocker blocker( paintButton );
			paintButton->setChecked( false );
		}
		paintButton->setText( QObject::tr( "Start Painting" ) );
		if ( ogl && ogl->vertexPaintModeActive() )
			ogl->setVertexPaintMode( false );
	};

	std::function<void( const QModelIndex & )> refreshTarget = [=]( const QModelIndex & current ) {
		int selectedBlock = nif->getBlockNumber( current );
		if ( ogl ) {
			const int activeBlock = ogl->activeObjectBlock();
			if ( ogl->selectedObjectBlocks().contains( activeBlock )
				&& nif->blockInherits( nif->getBlockIndex( activeBlock ), "BSTriShape" ) )
				selectedBlock = activeBlock;
		}
		QModelIndex selected = nif->getBlockIndex( selectedBlock );
		const bool valid = nif->blockInherits( selected, "BSTriShape" );
		if ( valid ) {
			if ( *targetBlock >= 0 && *targetBlock != selectedBlock && !*committing )
				stopPainting();
			*targetBlock = selectedBlock;
			const QString name = nif->get<QString>( selected, "Name" );
			const int vertices = nif->rowCount( nif->getIndex( selected, "Vertex Data" ) );
			const bool hasColors = nif->get<BSVertexDesc>( selected, "Vertex Desc" )
				.HasFlag( VertexAttribute::VA_COLOR );
			targetStatus->setText( QObject::tr( "%1  [block %2]\n%3 vertices · RGBA channel: %4" )
				.arg( name.isEmpty() ? QObject::tr( "<unnamed shape>" ) : name )
				.arg( selectedBlock ).arg( vertices )
				.arg( hasColors ? QObject::tr( "ready" ) : QObject::tr( "will initialize to opaque white" ) ) );
		} else if ( !ogl || !ogl->vertexPaintModeActive() ) {
			*targetBlock = -1;
			targetStatus->setText( QObject::tr( "Select a BSTriShape in the block list or viewport." ) );
		}
		paintButton->setEnabled( *targetBlock >= 0 && ogl );
	};

	colorPicker->setColorChangedCallback( [=]( const QColor & selected ) {
		if ( !selected.isValid() ) return;
		*brushColor = selected;
		brushColor->setAlpha( 255 );
	} );
	auto refreshControls = [=]() {
		alphaValue->setText( QString::number( alpha->value() ) + QStringLiteral( "%" ) );
		strengthValue->setText( QString::number( strength->value() ) + QStringLiteral( "%" ) );
		radiusValue->setText( QString::number( radius->value() ) + QStringLiteral( " px" ) );
		const bool rgb = channel->currentIndex() == 0;
		colorPicker->setEnabled( rgb );
		alpha->setEnabled( !rgb );
		if ( paintButton->isChecked() && ogl )
			ogl->setVertexPaintMode( true, *targetBlock, float( radius->value() ) );
	};
	QObject::connect( channel, &QComboBox::currentIndexChanged, panel, [=]() { refreshControls(); } );
	QObject::connect( alpha, &QSlider::valueChanged, panel, [=]() { refreshControls(); } );
	QObject::connect( strength, &QSlider::valueChanged, panel, [=]() { refreshControls(); } );
	QObject::connect( radius, &QSlider::valueChanged, panel, [=]() { refreshControls(); } );
	refreshControls();

	QObject::connect( paintButton, &QPushButton::toggled, panel, [=]( bool enabled ) {
		QModelIndex shape = nif->getBlockIndex( *targetBlock );
		if ( enabled && ( !ogl || !nif->blockInherits( shape, "BSTriShape" ) ) ) {
			stopPainting();
			paintStatus->setText( QObject::tr( "Select a valid BSTriShape first." ) );
			return;
		}
		paintButton->setText( enabled ? QObject::tr( "Stop Painting" ) : QObject::tr( "Start Painting" ) );
		if ( enabled ) {
			QString error;
			*committing = true;
			const bool ready = riggingEnsureVertexColors( nif, shape, error );
			*committing = false;
			if ( !ready || !riggingReadVertexColors( nif, shape, *base, error ) ) {
				stopPainting();
				paintStatus->setText( error );
				QMessageBox::warning( mw, QObject::tr( "Vertex Paint" ), error );
				return;
			}
			*preview = *base;
			paintStatus->setText( QObject::tr(
				"LMB paints continuously; wheel zooms. Selected geometry masks painting; an empty selection paints everywhere. Tab returns to Object Mode." ) );
			ogl->setVertexPaintMode( true, *targetBlock, float( radius->value() ) );
			refreshTarget( shape );
		} else if ( ogl ) {
			ogl->setVertexPaintMode( false );
		}
	} );

	if ( ogl ) {
		QObject::connect( ogl, &GLView::vertexPaintModeChanged, panel, [=]( bool enabled ) {
			if ( !enabled && paintButton->isChecked() ) {
				QSignalBlocker blocker( paintButton );
				paintButton->setChecked( false );
				paintButton->setText( QObject::tr( "Start Painting" ) );
			}
		} );
		QObject::connect( ogl, &GLView::vertexPaintBrushChanged, panel, [=]( bool brushEnabled ) {
			if ( !ogl->vertexPaintModeActive() ) return;
			paintStatus->setText( brushEnabled
				? QObject::tr( "Brush: LMB paints; wheel zooms. Selected geometry masks painting; an empty selection paints everywhere." )
				: QObject::tr( "Selection: 1/2/3 chooses vertices, edges, or faces. Selection, invert, linked, grow/shrink, and hide remain available." ) );
		} );
		QObject::connect( ogl, &GLView::vertexPaintStrokeBegan, panel, [=]() {
			stroke->clear();
			changed->clear();
			*strokeTarget = *targetBlock;
			QString error;
			if ( !riggingReadVertexColors( nif, nif->getBlockIndex( *targetBlock ), *base, error ) ) {
				paintStatus->setText( error );
				return;
			}
			*preview = *base;
		} );
		QObject::connect( ogl, &GLView::vertexPaintBrushSample, panel,
			[=]( int target, const QVector<int> & vertices, const QVector<float> & falloff ) {
				if ( target != *strokeTarget || vertices.size() != falloff.size()
					|| base->size() != preview->size() ) return;
				const float brushStrength = float( strength->value() ) / 100.0f;
				const bool rgb = channel->currentIndex() == 0;
				const FloatVector4 brush( float( brushColor->redF() ), float( brushColor->greenF() ),
					float( brushColor->blueF() ), float( alpha->value() ) / 100.0f );
				for ( int i = 0; i < vertices.size(); i++ ) {
					const int vertex = vertices.at( i );
					if ( vertex < 0 || vertex >= base->size() ) continue;
					float & amount = ( *stroke )[vertex];
					amount = qMin( 1024.0f, amount + qMax( 0.0f, falloff.at( i ) ) );
					const float blend = 1.0f - std::pow(
						qBound( 0.0f, 1.0f - brushStrength, 1.0f ), amount );
					Color4 result = base->at( vertex );
					if ( rgb ) {
						for ( int component = 0; component < 3; component++ )
							result[component] += ( brush[component] - result[component] ) * blend;
					} else {
						result[3] += ( brush[3] - result[3] ) * blend;
					}
					( *preview )[vertex] = result;
					changed->insert( vertex );
				}
				ogl->setVertexPaintPreviewColors( target, *preview );
			} );
		QObject::connect( ogl, &GLView::vertexPaintStrokeEnded, panel, [=]( bool commit ) {
			if ( !commit || changed->isEmpty() || *strokeTarget != *targetBlock ) {
				if ( *strokeTarget >= 0 && !base->isEmpty() )
					ogl->setVertexPaintPreviewColors( *strokeTarget, *base );
				stroke->clear();
				changed->clear();
				return;
			}
			QString error;
			*committing = true;
			const int count = riggingCommitVertexColors( nif, nif->getBlockIndex( *targetBlock ),
				*preview, *changed, error );
			*committing = false;
			stroke->clear();
			changed->clear();
			if ( count < 0 ) {
				paintStatus->setText( error );
				QMessageBox::warning( mw, QObject::tr( "Vertex Paint" ), error );
				ogl->setVertexPaintPreviewColors( *targetBlock, *base );
			} else {
				paintStatus->setText( QObject::tr( "Painted %1 vertices as one Undo step." ).arg( count ) );
				*base = *preview;
				ogl->setVertexPaintPreviewColors( *targetBlock, *preview );
			}
		} );
		QObject::connect( ogl, &GLView::objectSelectionChanged, panel, [=]() {
			QElapsedTimer perfT;	// TEMP DIAGNOSTIC (WW_PERF_TEST)
			perfT.start();
			refreshTarget( skope ? skope->currentNifIndex() : QModelIndex() );
			if ( wwEnvIsSet( "WW_PERF_TEST" ) ) {
				QFile f( QApplication::applicationDirPath() + "/ww_perf_test.log" );
				if ( f.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &f ) << "    [vertex-paint refreshTarget: " << perfT.elapsed()
						<< " ms, visible=" << panel->isVisible() << "]\n";
			}
		} );
	}
	if ( skope ) {
		QObject::connect( skope, &NifSkope::currentNifIndexChanged, panel, refreshTarget );
		QObject::connect( skope, &NifSkope::completeLoading, panel, [=]( bool, QString & ) {
			stopPainting();
			*targetBlock = -1;
			QTimer::singleShot( 0, panel, [=]() { refreshTarget( skope->currentNifIndex() ); } );
		} );
	}
	QObject::connect( nif, &QAbstractItemModel::modelReset, panel, [=]() {
		stopPainting();
		*targetBlock = -1;
		QTimer::singleShot( 0, panel, [=]() {
			refreshTarget( skope ? skope->currentNifIndex() : QModelIndex() );
		} );
	} );
	if ( nif->undoStack )
		QObject::connect( nif->undoStack, &QUndoStack::indexChanged, panel, [=]() {
			if ( *committing ) return;
			stopPainting();
			QTimer::singleShot( 0, panel, [=]() {
				refreshTarget( skope ? skope->currentNifIndex() : QModelIndex() );
			} );
		} );
	QObject::connect( dock, &QDockWidget::visibilityChanged, panel, [=]( bool visible ) {
		if ( !visible ) stopPainting();
	} );
	if ( ogl )
		QObject::connect( panel, &QObject::destroyed, ogl, [=]() {
			ogl->setVertexPaintMode( false );
		} );

	auto * scroll = new QScrollArea( dock );
	scroll->setObjectName( QStringLiteral( "VertexPaintScrollArea" ) );
	scroll->setWidgetResizable( true );
	scroll->setFrameShape( QFrame::NoFrame );
	scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	scroll->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	scroll->setWidget( panel );
	dock->setWidget( scroll );
	mw->addDockWidget( Qt::RightDockWidgetArea, dock );
	dock->hide();
	QTimer::singleShot( 0, panel, [=]() {
		refreshTarget( skope ? skope->currentNifIndex() : QModelIndex() );
	} );
	return dock;
}

/* ===========================================================================
 * FO4 OUTFIT SIDECARS — .ssf (segment ownership) and .sclp (bone scales)
 *
 * Two JSON files the engine loads from beside the .nif. Neither can be built
 * from anything this fork had, and neither is derivable from the other: the
 * .ssf says which triangles belong to which bone, the .sclp says how thick the
 * wearer's body becomes. Both readers were checked in Todd's treat (1.10.155)
 * rather than guessed at.
 *
 * .ssf — the engine's .ssf loader opens the path in
 *   the shape's "Segment Data / SSF File" field, looks the SHAPE UP BY NAME
 *   among the top-level keys, and hands that object to
 *   its JSON reader. What it builds is a
 *   map from a segment ADDRESS to a BONE NAME, and the name doubles as the
 *   visibility flag: a segment is enabled exactly when its bone name is not
 *   "DISABLED", and disabling a segment sets its bone name to
 *   "DISABLED".
 *
 *   The address is computed in six
 *   instructions: `((segment << 8) | subsegment) << 8`. Its consumer, the
 *   engine's segment-flag apply step, resolves it as
 *   `SegmentStarts[segment] + 1 + subsegment` — so the second byte is the
 *   subsegment's ORDINAL WITHIN ITS SEGMENT, not its User Index, and 0xFF in
 *   that byte addresses the segment itself. Ordinal and User Index agree on
 *   OutfitM's right arm and disagree on its left (User Indices 1, 2, 3, 160,
 *   60), which is what makes the two readings distinguishable at all; every id
 *   in MaleBody, OutfitM and F_Arm_R lands on a subsegment whose Bone ID hashes
 *   to the name their .ssf gives it.
 *
 *   BaseBoneName covers ids that are not listed, and it does NOT hide plain
 *   segments: vanilla MaleBody.ssf has base "DISABLED" while its segment 3 —
 *   1045 triangles of torso — appears in no delta and is visible in game. This
 *   writer therefore lists every subsegment explicitly and leaves the base to
 *   vanilla's two attested forms: "DISABLED" where there is dismemberment data
 *   (634 of the 693 shapes in the shipped corpus) and "Generic" where there is
 *   none — the name headgear1.ssf's `bAllSegmentsAreEnabled: true` resolves to
 *   through the JSON reader's legacy branch.
 *
 * .sclp — the armor addon's bone-scale import swaps the model
 *   path's extension for .sclp, reads the JSON, and fills a
 *   bone name -> scale map that reaches the skeleton through
 *   the NPC's bone-scale map and the skeleton's per-bone scale. It is the
 *   body shape an outfit imposes on whoever wears it. All 54 shipped files
 *   carry the same 48 *_skin tri-scale bones, and 2551 of their 2592 entries
 *   leave x at exactly 1 — these bones thicken a limb, they do not lengthen it.
 * ========================================================================= */

//! The engine's bone-name hash, and the .nif's: raw CRC-32 (EDB88320 table,
//! seed 0, no final XOR) over the LOWERCASED name. Recovers all ten Bone IDs
//! in MaleBody.nif's segment data from the node names in the same file.
static quint32 riggingBoneNameHash( const QString & name )
{
	quint32 hash = 0;
	for ( QChar c : name )
		hashFunctionCRC32( hash, static_cast<unsigned char>( c.toLower().unicode() ) );
	return hash;
}

/*! Bone names a segment can name, for turning a stored hash back into a string.
 *
 *  A HASH IS ALL THE MESH KEEPS, and the names are mostly not in it: MaleBody is
 *  skinned to the tri-scale `*_skin` bones, so eight of the ten bones its own
 *  segments name -- RArm_UpperArm and the rest -- appear nowhere in the file.
 *  Resolving from the open document alone found two of ten.
 *
 *  So this is the union of two closed sets: every node in the shipped human
 *  skeleton.nif (129) and every BoneName the 497 shipped .ssf files use (123,
 *  which is where the creature bones come from). Together they resolve every
 *  Bone ID in the vanilla corpus. It is a lookup, not an authority -- names
 *  found in the open file win, so a custom skeleton still works, and a hash that
 *  matches nothing is reported rather than guessed at.
 */
static const char * const riggingSkeletonBoneNames[] = {
	"AnimObjectA", "AnimObjectB", "AnimObjectL1", "AnimObjectL2", "AnimObjectL3", "AnimObjectR1",
	"AnimObjectR2", "AnimObjectR3", "Belly_skin", "COM", "CamTarget", "CamTargetParent", "Camera",
	"Camera Control", "CharacterBumper", "Chest", "Chest_Rear_Skin", "Chest_Upper_skin",
	"Chest_skin", "Face_skin", "HEAD", "Head_skin", "LArm_Collarbone", "LArm_Collarbone_skin",
	"LArm_Finger11", "LArm_Finger12", "LArm_Finger13", "LArm_Finger21", "LArm_Finger22",
	"LArm_Finger23", "LArm_Finger31", "LArm_Finger32", "LArm_Finger33", "LArm_Finger41",
	"LArm_Finger42", "LArm_Finger43", "LArm_Finger51", "LArm_Finger52", "LArm_Finger53",
	"LArm_ForeArm1", "LArm_ForeArm1_skin", "LArm_ForeArm2", "LArm_ForeArm2_skin", "LArm_ForeArm3",
	"LArm_ForeArm3_skin", "LArm_Hand", "LArm_ShoulderFat_skin", "LArm_UpperArm",
	"LArm_UpperArm_skin", "LArm_UpperFat_skin", "LArm_UpperTwist1", "LArm_UpperTwist1_skin",
	"LArm_UpperTwist2", "LArm_UpperTwist2_skin", "LBreast_skin", "LButtFat_skin", "LLeg_Calf",
	"LLeg_Calf_Low_skin", "LLeg_Calf_skin", "LLeg_Foot", "LLeg_Thigh", "LLeg_Thigh_Fat_skin",
	"LLeg_Thigh_Low_skin", "LLeg_Thigh_skin", "LLeg_Toe1", "L_RibHelper", "Neck", "Neck1_skin",
	"Neck_Low_skin", "Neck_skin", "Pelvis", "Pelvis_Rear_skin", "Pelvis_skin", "PipboyBone",
	"RArm_Collarbone", "RArm_Collarbone_skin", "RArm_Finger11", "RArm_Finger12", "RArm_Finger13",
	"RArm_Finger21", "RArm_Finger22", "RArm_Finger23", "RArm_Finger31", "RArm_Finger32",
	"RArm_Finger33", "RArm_Finger41", "RArm_Finger42", "RArm_Finger43", "RArm_Finger51",
	"RArm_Finger52", "RArm_Finger53", "RArm_ForeArm1", "RArm_ForeArm1_skin", "RArm_ForeArm2",
	"RArm_ForeArm2_skin", "RArm_ForeArm3", "RArm_ForeArm3_skin", "RArm_Hand",
	"RArm_ShoulderFat_skin", "RArm_UpperArm", "RArm_UpperArm_skin", "RArm_UpperFat_skin",
	"RArm_UpperTwist1", "RArm_UpperTwist1_skin", "RArm_UpperTwist2", "RArm_UpperTwist2_skin",
	"RBreast_skin", "RButtFat_skin", "RLeg_Calf", "RLeg_Calf_Low_skin", "RLeg_Calf_skin",
	"RLeg_Foot", "RLeg_Thigh", "RLeg_Thigh_Fat_skin", "RLeg_Thigh_Low_skin", "RLeg_Thigh_skin",
	"RLeg_Toe1", "R_RibHelper", "Root", "SPINE1", "SPINE2", "Spine1_Rear_skin", "Spine1_skin",
	"Spine2_Rear_skin", "Spine2_skin", "UpperBelly_skin", "WEAPON", "WeaponLeft", "skeleton.nif"
};

//! The spellings the shipped .ssf files themselves use, which win over the
//! skeleton's when both name the same hash -- vanilla writes "Head" where the
//! feral ghoul skeleton's node is "HEAD", and the point is to match vanilla.
static const char * const riggingAuthoredBoneNames[] = {
	"Back_LLeg2", "Back_RLeg2", "Dogmeat_Front_LLeg1", "Dogmeat_Front_LLeg2",
	"Dogmeat_Front_LLegAnkle", "Dogmeat_Front_RLeg2", "Dogmeat_Front_RLegAnkle", "Dogmeat_Head",
	"Dogmeat_Rear_LLeg2", "Dogmeat_Rear_LLegAnkle", "Dogmeat_Rear_RLeg2",
	"Dogmeat_Rear_RLegAnkle", "Front_LLeg2", "Front_RLeg2", "Head", "LArm1", "LArm2", "LArm3",
	"LArmForeArm", "LArmPalm", "LArmUpper", "LArmUpperArm", "LArm_Claw", "LArm_Elbow",
	"LArm_ForeArm1", "LArm_Shoulder", "LArm_UpperArm", "LBackLegCalf", "LBackLegThigh",
	"LBackLegfoot", "LCALF", "LForeArm1", "LFrontLegCalf", "LFrontLegFoot", "LFrontLegThigh",
	"LLeg12", "LLeg13", "LLeg14", "LLeg2", "LLeg22", "LLeg23", "LLeg24", "LLeg3", "LLeg32",
	"LLeg33", "LLeg34", "LLeg42", "LLeg43", "LLeg44", "LLeg_Calf", "LLeg_FM_Knee",
	"LLeg_FM_Thigh", "LLeg_FR_Knee", "LLeg_FR_Thigh", "LLeg_F_Knee", "LLeg_F_Thigh",
	"LLeg_Front_Ankle", "LLeg_Front_Knee", "LLeg_Knee", "LLeg_R_Knee", "LLeg_R_Thigh",
	"LLeg_Rear_Ankle", "LLeg_Rear_Knee", "LLeg_Thigh", "LTHIGH", "LUPPERARM", "RArm1", "RArm2",
	"RArm3", "RArmForeArm", "RArmPalm", "RArmUpper", "RArmUpperArm", "RArm_Claw", "RArm_Elbow",
	"RArm_ForeArm1", "RArm_Shoulder", "RArm_UpperArm", "RBackLegCalf", "RBackLegFoot",
	"RBackLegThigh", "RCALF", "RForeArm1", "RFrontLegCalf", "RFrontLegFoot", "RFrontLegThigh",
	"RLeg12", "RLeg13", "RLeg14", "RLeg2", "RLeg22", "RLeg23", "RLeg24", "RLeg3", "RLeg32",
	"RLeg33", "RLeg34", "RLeg42", "RLeg43", "RLeg44", "RLeg_Calf", "RLeg_FM_Knee",
	"RLeg_FM_Thigh", "RLeg_FR_Knee", "RLeg_FR_Thigh", "RLeg_F_Knee", "RLeg_F_Thigh",
	"RLeg_Front_Ankle", "RLeg_Front_Knee", "RLeg_Knee", "RLeg_R_Knee", "RLeg_R_Thigh",
	"RLeg_Rear_Ankle", "RLeg_Rear_Knee", "RLeg_Rear_Thigh", "RLeg_Thigh", "RTHIGH", "RUPPERARM",
	"Tail2", "Tail3", "Tail4", "Tail5", "TailStinger"
};

//! Bone names indexed by hash: the known set first, then every named block in
//! the open file, which therefore overrides it.
static QHash<quint32, QString> riggingBoneNamesByHash( const NifModel * nif )
{
	QHash<quint32, QString> table;
	// Weakest source first: each pass overrides the one before it.
	for ( const char * known : riggingSkeletonBoneNames ) {
		const QString name = QLatin1String( known );
		table.insert( riggingBoneNameHash( name ), name );
	}
	for ( const char * known : riggingAuthoredBoneNames ) {
		const QString name = QLatin1String( known );
		table.insert( riggingBoneNameHash( name ), name );
	}
	for ( qint32 block = 0; block < nif->getBlockCount(); block++ ) {
		const QString name = nif->get<QString>( nif->getBlockIndex( block ), "Name" );
		if ( !name.isEmpty() )
			table.insert( riggingBoneNameHash( name ), name );
	}
	return table;
}

/*! One shape's segment table with its shared data resolved, as text.
 *
 *  This is the CLI's `segments` probe, and it exists because it is the only
 *  external view of riggingReadSegmentRanges there is: everything else that
 *  reads segments lives in the Rigging Manager dock, which a headless run
 *  cannot drive, so a reader defect there is invisible to every harness. The
 *  one that prompted it read each vanilla subsegment's Bone ID off its parent.
 */
QString tlRiggingSegmentReport( const NifModel * nif, const QModelIndex & shape )
{
	const QHash<quint32, QString> boneNames = riggingBoneNamesByHash( nif );
	const QVector<RigSegmentRange> ranges = riggingReadSegmentRanges( nif, shape );
	QString text;
	for ( const RigSegmentRange & range : ranges ) {
		QString owner = QStringLiteral( "-" );
		if ( range.hasSharedData && range.boneId != std::numeric_limits<quint32>::max() ) {
			owner = boneNames.value( range.boneId,
				QStringLiteral( "#%1" ).arg( range.boneId, 8, 16, QLatin1Char( '0' ) ) );
		} else if ( range.hasSharedData ) {
			owner = QStringLiteral( "none" );
		}
		if ( range.subsegment < 0 ) {
			text += QStringLiteral( "  segment %1  tris %2..%3  UI %4  bone %5\n" )
				.arg( range.segment ).arg( range.startTriangle )
				.arg( range.startTriangle + range.triangleCount - 1 )
				.arg( range.hasSharedData ? QString::number( range.userIndex ) : QStringLiteral( "-" ) )
				.arg( owner );
		} else {
			// The address the .ssf would use for this subsegment.
			const quint32 id = ( quint32( range.segment ) << 16 )
				| ( quint32( range.subsegment ) << 8 );
			text += QStringLiteral( "      sub %1  tris %2..%3  UI %4  bone %5  id 0x%6\n" )
				.arg( range.subsegment ).arg( range.startTriangle )
				.arg( range.startTriangle + range.triangleCount - 1 )
				.arg( range.hasSharedData ? QString::number( range.userIndex ) : QStringLiteral( "-" ) )
				.arg( owner ).arg( id, 6, 16, QLatin1Char( '0' ) );
		}
	}
	return text;
}

/*! The Data-relative form of an absolute path, or empty when there is nothing
 *  to anchor to.
 *
 *  Same anchor rule as spMakePathsRelative in sanitize.cpp — components matched
 *  EXACTLY (so "tex" never matches "textures") and the LAST match wins — kept
 *  here rather than shared because that spell's copy is the documented one and
 *  a header for two dozen lines would be the bigger change.
 */
static QString riggingDataRelativePath( const QString & path )
{
	QString p = path;
	p.replace( QLatin1Char( '/' ), QLatin1Char( '\\' ) );
	static const char * const dataDirs[] = {
		"geometries", "icons", "interface", "materials", "meshes", "particles",
		"planetdata", "scripts", "shadersfx", "sound", "strings", "terrain",
		"textures", "vis"
	};
	const QStringList parts = p.split( QLatin1Char( '\\' ), Qt::SkipEmptyParts );
	int anchor = -1;
	for ( int i = 0; i < parts.size() - 1; i++ )	// never the file name itself
		for ( const char * d : dataDirs )
			if ( parts.at( i ).compare( QLatin1String( d ), Qt::CaseInsensitive ) == 0 )
				anchor = i;
	if ( anchor < 0 )
		return QString();
	return QStringList( parts.mid( anchor ) ).join( QLatin1Char( '\\' ) );
}

//! Report to whichever caller there is. A -no-gui build is a QCoreApplication,
//! where constructing a QMessageBox aborts the process, so the harnesses read
//! stdout instead.
static void riggingSidecarReport( const QString & title, const QString & text, bool warning = false )
{
	if ( qobject_cast<QApplication *>( QCoreApplication::instance() ) ) {
		if ( warning )
			QMessageBox::warning( nullptr, title, text );
		else
			QMessageBox::information( nullptr, title, text );
		return;
	}
	QByteArray line = text.toLocal8Bit();
	fprintf( stdout, "%s\n", line.constData() );
	fflush( stdout );
}

//! What one shape contributes to an .ssf.
struct RigSsfShape
{
	QString name;
	QString baseBone;
	QMap<QString, QVector<quint32>> deltas;	// bone name -> segment ids, both sorted
	int subsegments = 0;
	int preserved = 0;						// authored assignments carried forward
	int dropped = 0;						// authored assignments whose subsegment is gone
	QVector<quint32> unresolved;			// bone hashes no block in the file names
};

/*! Assignments in an existing .ssf that the mesh cannot regenerate, by shape.
 *
 *  A subsegment hidden with "DISABLED" is a DECISION, not a fact about the
 *  mesh: vanilla uses it for an arm plate's inner shell and for the Courser
 *  gloves, and the NIF's own Bone IDs still name a real bone underneath. So
 *  regenerating from the mesh alone would silently throw that authoring away,
 *  which is the one thing a generator must not do to a file someone edited.
 *  These are read back and reapplied. "Generic" comes with it, being the other
 *  name that says something about intent rather than about geometry.
 *
 *  Keys are lowercased: LoadSSF matches shapes by BSFixedString identity, and
 *  that pool is case-insensitive, which is why vanilla's fatiguesm.ssf keys
 *  "BaseMaleBody_fitted:0" against a shape the NIF calls "BaseMaleBody_Fitted:0".
 */
static QHash<QString, QHash<quint32, QString>> riggingReadAuthoredSsf( const QString & path )
{
	QHash<QString, QHash<quint32, QString>> authored;
	QFile file( path );
	if ( !file.open( QIODevice::ReadOnly ) )
		return authored;
	QJsonParseError error;
	const QJsonDocument doc = QJsonDocument::fromJson( file.readAll(), &error );
	file.close();
	if ( error.error != QJsonParseError::NoError || !doc.isObject() )
		return authored;					// unreadable, or the null files vanilla ships
	const QJsonObject root = doc.object();
	for ( auto shape = root.constBegin(); shape != root.constEnd(); ++shape ) {
		if ( !shape.value().isObject() )
			continue;
		QHash<quint32, QString> ids;
		for ( const QJsonValue & entry : shape.value().toObject().value(
				QStringLiteral( "DeltaBones" ) ).toArray() ) {
			const QJsonObject delta = entry.toObject();
			const QString bone = delta.value( QStringLiteral( "BoneName" ) ).toString();
			if ( bone.compare( QLatin1String( "DISABLED" ), Qt::CaseInsensitive ) != 0
				&& bone.compare( QLatin1String( "Generic" ), Qt::CaseInsensitive ) != 0 )
				continue;
			for ( const QJsonValue & id : delta.value(
					QStringLiteral( "BoneDeltaList" ) ).toArray() )
				ids.insert( quint32( id.toDouble() ), bone );
		}
		if ( !ids.isEmpty() )
			authored.insert( shape.key().toLower(), ids );
	}
	return authored;
}

/*! Read one shape's segment ownership into the .ssf's own terms.
 *
 *  Every subsegment gets an explicit entry. Vanilla is often more economical
 *  than that — F_Arm_R.ssf makes RArm_UpperArm the base and lists only the two
 *  ids that differ — but the economical form needs a judgement about which bone
 *  deserves to be the default, and an explicit list is the same map with no
 *  judgement in it.
 */
static RigSsfShape riggingReadSsfShape( const NifModel * nif, const QModelIndex & shape,
	const QHash<quint32, QString> & boneNames,
	const QHash<QString, QHash<quint32, QString>> & authored )
{
	RigSsfShape out;
	out.name = nif->get<QString>( shape, "Name" );
	const QHash<quint32, QString> kept = authored.value( out.name.toLower() );

	/* Resolved through SEGMENT STARTS, which is the engine's own rule
	 * (`SegmentStarts[segment] + 1 + ordinal`), and deliberately not through
	 * riggingReadSegmentDefinitions. "Parent Array Index" cannot be trusted for
	 * this: vanilla writes 0xFFFFFFFF on a segment and the PARENT's flat row on
	 * a subsegment, while this fork's own riggingWriteSegmentLayout writes each
	 * entry's OWN flat row. A reader built on that field agrees with whichever
	 * tool wrote the file and reads the other one's Bone IDs off by a row --
	 * which is how every subsegment in vanilla MaleBody.nif came back unowned.
	 */
	QModelIndex shared = nif->getIndex( shape, "Segment Data" );
	QModelIndex starts = nif->getIndex( shared, "Segment Starts" );
	QModelIndex perSegment = nif->getIndex( shared, "Per Segment Data" );
	QModelIndex segments = nif->getIndex( shape, "Segment" );
	if ( !starts.isValid() || !perSegment.isValid() || !segments.isValid() )
		return out;
	const int segmentCount = qMin( nif->rowCount( starts ), nif->rowCount( segments ) );
	for ( int segment = 0; segment < segmentCount; segment++ ) {
		const int base = int( nif->get<quint32>( nif->getIndex( starts, segment ) ) );
		QModelIndex children = nif->getIndex( nif->getIndex( segments, segment ), "Sub Segment" );
		const int childCount = children.isValid() ? nif->rowCount( children ) : 0;
		for ( int sub = 0; sub < childCount; sub++ ) {
			out.subsegments++;
			const int row = base + 1 + sub;
			if ( row < 0 || row >= nif->rowCount( perSegment ) )
				continue;
			const quint32 id = ( quint32( segment ) << 16 ) | ( quint32( sub ) << 8 );

			// An authored decision outranks the mesh, because the mesh cannot
			// hold it. It applies only to ids this mesh still HAS, so a
			// subsegment that has since been deleted takes its override with it.
			auto override_ = kept.constFind( id );
			if ( override_ != kept.constEnd() ) {
				out.deltas[*override_] << id;
				out.preserved++;
				continue;
			}

			const quint32 boneId = nif->get<quint32>( nif->getIndex( perSegment, row ), "Bone ID" );
			if ( boneId == std::numeric_limits<quint32>::max() )
				continue;					// no owner: the base already says DISABLED
			auto named = boneNames.constFind( boneId );
			if ( named == boneNames.constEnd() ) {
				out.unresolved << boneId;
				continue;
			}
			out.deltas[*named] << id;
		}
	}

	/* An authored id the mesh no longer has is unreachable anyway -- the
	 * engine's own lambda bails when the segment holds fewer subsegments than
	 * the id names -- but it is still someone's decision going missing, so it
	 * is counted and reported rather than dropped in silence.
	 */
	out.dropped = kept.size() - out.preserved;

	// "DISABLED" is what the 634 vanilla shapes with dismemberment data use, and
	// it is inert for anything this writer did not list. A shape with no
	// subsegments has nothing to own, so it takes the enabled name instead.
	out.baseBone = out.deltas.isEmpty() && out.subsegments == 0
		? QStringLiteral( "Generic" ) : QStringLiteral( "DISABLED" );
	return out;
}

//! jsoncpp's StyledWriter, which is what wrote the shipped files: three-space
//! indent, " : " between key and value, scalar arrays inline.
static QByteArray riggingWriteSsfJson( const QVector<RigSsfShape> & shapes )
{
	QStringList keys;
	QHash<QString, const RigSsfShape *> byName;
	for ( const RigSsfShape & s : shapes ) {
		keys << s.name;
		byName.insert( s.name, &s );
	}
	keys.sort();								// jsoncpp holds members in a std::map

	QString text = QStringLiteral( "{\n" );
	for ( int k = 0; k < keys.size(); k++ ) {
		const RigSsfShape & s = *byName.value( keys.at( k ) );
		text += QStringLiteral( "   \"%1\" : {\n" ).arg( s.name );
		text += QStringLiteral( "      \"BaseBoneName\" : \"%1\"" ).arg( s.baseBone );
		if ( !s.deltas.isEmpty() ) {
			text += QStringLiteral( ",\n      \"DeltaBones\" : [\n" );
			int written = 0;
			for ( auto it = s.deltas.constBegin(); it != s.deltas.constEnd(); ++it, ++written ) {
				QStringList ids;
				for ( quint32 id : it.value() )
					ids << QString::number( id );
				text += QStringLiteral( "         {\n" );
				text += QStringLiteral( "            \"BoneDeltaList\" : [ %1 ],\n" ).arg( ids.join( QStringLiteral( ", " ) ) );
				text += QStringLiteral( "            \"BoneName\" : \"%1\"\n" ).arg( it.key() );
				text += QStringLiteral( "         }%1\n" ).arg( written + 1 < s.deltas.size() ? QStringLiteral( "," ) : QString() );
			}
			text += QStringLiteral( "      ],\n" );
			text += QStringLiteral( "      \"uiNumDeltas\" : %1\n" ).arg( s.deltas.size() );
		} else {
			text += QStringLiteral( "\n" );
		}
		text += QStringLiteral( "   }%1\n" ).arg( k + 1 < keys.size() ? QStringLiteral( "," ) : QString() );
	}
	text += QStringLiteral( "}\n" );
	// All 497 shipped .ssf files are CRLF, end in a newline, and carry no BOM.
	return text.replace( QLatin1Char( '\n' ), QLatin1String( "\r\n" ) ).toUtf8();
}

class spRiggingGenerateSSF final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Generate Segment File (.ssf)" ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	QString hint() const override final
	{
		return Spell::tr( "Writes the dismemberment ownership file the engine loads beside this "
			"mesh, from the Bone IDs the shape's own subsegments already carry." );
	}
	bool undoable() const override final { return true; }

	//! Public because the sidecar checker asks the same question.
	static bool hasSegmentedShape( const NifModel * nif )
	{
		for ( qint32 block = 0; block < nif->getBlockCount(); block++ ) {
			QModelIndex shape = nif->getBlockIndex( block );
			if ( nif->isNiBlock( shape, "BSSubIndexTriShape" )
				&& nif->getIndex( shape, "Segment Data" ).isValid() )
				return true;
		}
		return false;
	}

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		// One file per NIF holding an entry per shape, so this belongs to the
		// file rather than to any one shape.
		return nif && !index.isValid() && nif->getBSVersion() == 130 && hasSegmentedShape( nif );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		const QFileInfo nifInfo = nif->getFileInfo();
		if ( nifInfo.fileName().isEmpty() ) {
			riggingSidecarReport( name(), Spell::tr( "Save the NIF first — the .ssf is found by "
				"the mesh's own name and path, so an unsaved document has nothing to name it "
				"after." ), true );
			return index;
		}

		const QString ssfPath = QDir( nifInfo.absolutePath() )
			.filePath( nifInfo.completeBaseName() + QStringLiteral( ".ssf" ) );
		const QHash<QString, QHash<quint32, QString>> authored = riggingReadAuthoredSsf( ssfPath );
		const QHash<quint32, QString> boneNames = riggingBoneNamesByHash( nif );
		QVector<RigSsfShape> shapes;
		QVector<quint32> unresolved;
		for ( qint32 block = 0; block < nif->getBlockCount(); block++ ) {
			QModelIndex shape = nif->getBlockIndex( block );
			if ( !nif->isNiBlock( shape, "BSSubIndexTriShape" )
				|| !nif->getIndex( shape, "Segment Data" ).isValid() )
				continue;
			RigSsfShape entry = riggingReadSsfShape( nif, shape, boneNames, authored );
			if ( entry.name.isEmpty() ) {
				riggingSidecarReport( name(), Spell::tr( "Block %1 has no name. LoadSSF matches "
					"shapes to the file's keys BY NAME, so an unnamed shape can never be found." )
					.arg( block ), true );
				return index;
			}
			unresolved += entry.unresolved;
			shapes << entry;
		}
		if ( shapes.isEmpty() )
			return index;

		QFile file( ssfPath );
		if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) {
			riggingSidecarReport( name(), Spell::tr( "Could not write '%1'." ).arg( ssfPath ), true );
			return index;
		}
		const QByteArray json = riggingWriteSsfJson( shapes );
		file.write( json );
		file.close();

		/* Point every shape at it. The field is a Data-relative path with
		 * backslashes; vanilla points both of OutfitM.nif's shapes at the one
		 * file, because the file holds an entry for each.
		 *
		 * When the mesh is not under a Data folder there is nothing to anchor
		 * to, and the field cannot be written from scratch -- but leaving it
		 * ALONE is worse than useless if it already names another mesh's file,
		 * which is exactly what a copied outfit carries. So the fallback keeps
		 * whatever directory the field already has and corrects only the file
		 * name, which fixes the copy without inventing a path.
		 */
		const QString relative = riggingDataRelativePath( ssfPath );
		const QString wanted = nifInfo.completeBaseName() + QStringLiteral( ".ssf" );
		int repointed = 0, renamed = 0;
		for ( qint32 block = 0; block < nif->getBlockCount(); block++ ) {
			QModelIndex shared = nif->getIndex( nif->getBlockIndex( block ), "Segment Data" );
			QModelIndex field = nif->getIndex( shared, "SSF File" );
			if ( !field.isValid() )
				continue;
			if ( !relative.isEmpty() ) {
				nif->set<QString>( field, relative );
				repointed++;
				continue;
			}
			const QString had = nif->get<QString>( field );
			if ( had.isEmpty() )
				continue;
			const int cut = qMax( had.lastIndexOf( QLatin1Char( '\\' ) ),
								  had.lastIndexOf( QLatin1Char( '/' ) ) );
			const QString rebuilt = had.left( cut + 1 ) + wanted;
			if ( rebuilt != had ) {
				nif->set<QString>( field, rebuilt );
				renamed++;
			}
		}

		QStringList report;
		int deltas = 0, subsegments = 0, preserved = 0, dropped = 0;
		for ( const RigSsfShape & s : shapes ) {
			deltas += s.deltas.size();
			subsegments += s.subsegments;
			preserved += s.preserved;
			dropped += s.dropped;
			report << Spell::tr( "  %1 — %2 subsegments, %3 bones" )
				.arg( s.name ).arg( s.subsegments ).arg( s.deltas.size() );
		}
		QString summary = Spell::tr( "Wrote %1 (%2 bytes): %3 shapes, %4 subsegments, %5 bone groups.\n%6" )
			.arg( QDir::toNativeSeparators( ssfPath ) ).arg( json.size() )
			.arg( shapes.size() ).arg( subsegments ).arg( deltas ).arg( report.join( QStringLiteral( "\n" ) ) );
		if ( preserved )
			summary += Spell::tr( "\n\nCarried forward %1 authored assignment(s) from the .ssf "
				"that was already there \u2014 a subsegment hidden with DISABLED is a decision the "
				"mesh does not carry, so regenerating does not throw it away." ).arg( preserved );
		if ( dropped )
			summary += Spell::tr( "\n\n%1 authored assignment(s) named a subsegment this mesh no "
				"longer has and were dropped. They addressed nothing the engine could reach "
				"either, but if that is a surprise, the segmentation changed under the old file." )
				.arg( dropped );
		if ( !relative.isEmpty() ) {
			summary += Spell::tr( "\n\nSSF File = %1 on %2 shape(s)." ).arg( relative ).arg( repointed );
		} else if ( renamed ) {
			summary += Spell::tr( "\n\nThe NIF is not under a Data folder, so 'SSF File' keeps the "
				"folder it already had; the file name was corrected to %1 on %2 shape(s). Move the "
				"mesh under Meshes\\ and run this again for a properly anchored path." )
				.arg( wanted ).arg( renamed );
		} else {
			summary += Spell::tr( "\n\nThe NIF is not under a Data folder and 'SSF File' is empty, so "
				"it was left that way: the engine needs a Data-relative path and there is nothing "
				"here to anchor one to." );
		}
		if ( !unresolved.isEmpty() ) {
			QStringList hashes;
			for ( quint32 h : unresolved )
				hashes << QStringLiteral( "0x%1" ).arg( h, 8, 16, QLatin1Char( '0' ) );
			summary += Spell::tr( "\n\n%1 subsegment(s) name a bone no block in this file carries, "
				"so they were left to the base: %2. Import those bone nodes and run this again." )
				.arg( unresolved.size() ).arg( hashes.join( QStringLiteral( ", " ) ) );
		}
		riggingSidecarReport( name(), summary );
		return index;
	}
};

REGISTER_SPELL( spRiggingGenerateSSF )

//! The 48 tri-scale bones, in the order 52 of the 54 shipped .sclp files use.
static const char * const riggingSclpBones[] = {
	"Spine1_Rear_skin", "Belly_skin", "Spine1_skin", "Spine2_Rear_skin",
	"UpperBelly_skin", "Spine2_skin", "Neck_Low_skin", "Chest_Upper_skin",
	"Chest_Rear_Skin", "RBreast_skin", "LBreast_skin", "Chest_skin",
	"RArm_ShoulderFat_skin", "RArm_Collarbone_skin", "RArm_UpperArm_skin",
	"RArm_UpperTwist1_skin", "RArm_UpperFat_skin", "RArm_UpperTwist2_skin",
	"RArm_ForeArm1_skin", "RArm_ForeArm2_skin", "RArm_ForeArm3_skin",
	"Neck1_skin", "Neck_skin", "Face_skin", "Head_skin",
	"LArm_ShoulderFat_skin", "LArm_Collarbone_skin", "LArm_UpperArm_skin",
	"LArm_UpperTwist1_skin", "LArm_UpperFat_skin", "LArm_UpperTwist2_skin",
	"LArm_ForeArm1_skin", "LArm_ForeArm2_skin", "LArm_ForeArm3_skin",
	"Pelvis_Rear_skin", "LButtFat_skin", "RButtFat_skin", "Pelvis_skin",
	"RLeg_Thigh_Fat_skin", "RLeg_Thigh_Low_skin", "RLeg_Thigh_skin",
	"RLeg_Calf_Low_skin", "RLeg_Calf_skin",
	"LLeg_Thigh_Fat_skin", "LLeg_Thigh_Low_skin", "LLeg_Thigh_skin",
	"LLeg_Calf_Low_skin", "LLeg_Calf_skin"
};

/*! World-to-bone frames, by bone name, taken from the BONE NODES.
 *
 *  Not from BSSkin::BoneData, which was the first thing tried. What the engine
 *  scales is the skeleton bone -- the skeleton's per-bone scale, reached
 *  from the ARMA's map -- so the frame that gives x, y and z their meaning is
 *  the bone's own node frame, and the file's job is to describe a scale in it.
 *  BSSkinBoneTrans is a different transform: for RArm_UpperFat_skin in vanilla
 *  MaleBody.nif it is neither the node's world transform nor its inverse (its
 *  translation is 24.7 units where the inverse bind's is 103.2), and vertices
 *  carried through it do not land inside the bounding sphere stored beside it.
 *  Whatever it is for, it is not this.
 */
static QHash<QString, Transform> riggingSkinBoneFrames( const NifModel * nif, const QModelIndex & shape )
{
	QHash<QString, Transform> frames;
	QModelIndex skin = riggingSkinInstance( nif, shape );
	QModelIndex bones = nif->getIndex( skin, "Bones" );
	if ( !bones.isValid() )
		return frames;
	for ( int i = 0; i < nif->rowCount( bones ); i++ ) {
		const int block = nif->getLink( nif->getIndex( bones, i ) );
		QModelIndex node = nif->getBlockIndex( block );
		if ( !node.isValid() )
			continue;
		const QString name = nif->get<QString>( node, "Name" );
		Transform world;
		if ( name.isEmpty() || !riggingNodeAbsoluteWorld( nif, block, world ) )
			continue;
		frames.insert( name, world.inverted() );
	}
	return frames;
}

/*! Per-axis scale that carries the reference body onto the target one, bone by
 *  bone, in each bone's own frame.
 *
 *  A weighted least squares fit of `target = scale * reference` on each axis
 *  separately, which is exactly the model SetBoneScale applies: the bone scales
 *  its own axes about its own origin. Weighting by the skin weight is what
 *  keeps a vertex that a bone barely touches from voting like one it owns.
 *
 *  Correspondence is by vertex INDEX, so the two shapes have to be the same
 *  mesh — a morphed body, not a different one. The caller checks that.
 */
static QVector<Vector3> riggingSclpScales( const RigShape & reference, const RigShape & target,
	const QHash<QString, Transform> & frames, int & bonesFitted )
{
	QVector<Vector3> scales;
	bonesFitted = 0;
	for ( const char * boneName : riggingSclpBones ) {
		const QString bone = QLatin1String( boneName );
		Vector3 scale( 1.0f, 1.0f, 1.0f );
		auto frame = frames.constFind( bone );
		if ( frame == frames.constEnd() ) {
			scales << scale;
			continue;					// the body is not weighted to this bone
		}
		double num[3] = { 0.0, 0.0, 0.0 };
		double den[3] = { 0.0, 0.0, 0.0 };
		for ( int v = 0; v < reference.pos.size() && v < target.pos.size(); v++ ) {
			float weight = 0.0f;
			for ( const auto & influence : reference.skin.at( v ) )
				if ( influence.first == bone )
					weight = influence.second;
			if ( weight <= 0.0f )
				continue;
			const Vector3 r = *frame * reference.pos.at( v );
			const Vector3 t = *frame * target.pos.at( v );
			for ( int axis = 0; axis < 3; axis++ ) {
				num[axis] += double( weight ) * double( r[axis] ) * double( t[axis] );
				den[axis] += double( weight ) * double( r[axis] ) * double( r[axis] );
			}
		}
		bool fitted = false;
		for ( int axis = 0; axis < 3; axis++ ) {
			// A bone whose vertices all sit on one of its own planes says nothing
			// about that axis, and dividing by that is how a NaN reaches a file.
			if ( den[axis] > 1.0e-6 ) {
				scale[axis] = float( num[axis] / den[axis] );
				fitted = true;
			}
		}
		if ( fitted )
			bonesFitted++;
		scales << scale;
	}
	return scales;
}

//! The shipped .sclp punctuation: two-space indent, "key": value, and a decimal
//! point on every number — the writer that made them was not jsoncpp's.
static QByteArray riggingWriteSclpJson( const QVector<Vector3> & scales )
{
	/* Seventeen significant digits, plus a decimal point when that leaves none.
	 *
	 * MEASURED against the 7776 numbers in the 54 shipped files, because the
	 * obvious alternative looked better and is worse: %.17g reproduces 7695 of
	 * them and is the exact rule for 20 whole files, while shortest-round-trip --
	 * which is what vanilla's 0.94000643491745 looks like next to %.17g's
	 * 0.94000643491744995 -- reproduces only 6705 and explains no file at all.
	 * Neither rule explains the other 34, so those were written by something else
	 * again; it is a cosmetic difference either way, since every one of these
	 * strings parses back to the same double.
	 */
	auto number = []( float value ) {
		QString s = QString::number( double( value ), 'g', 17 );
		if ( !s.contains( QLatin1Char( '.' ) ) && !s.contains( QLatin1Char( 'e' ) ) )
			s += QStringLiteral( ".0" );
		return s;
	};
	QString text = QStringLiteral( "[\n" );
	const int count = int( sizeof( riggingSclpBones ) / sizeof( riggingSclpBones[0] ) );
	for ( int i = 0; i < count; i++ ) {
		const Vector3 s = i < scales.size() ? scales.at( i ) : Vector3( 1.0f, 1.0f, 1.0f );
		text += QStringLiteral( "  {\n" );
		text += QStringLiteral( "    \"Name\": \"%1\",\n" ).arg( QLatin1String( riggingSclpBones[i] ) );
		text += QStringLiteral( "    \"Scale\": {\n" );
		text += QStringLiteral( "      \"x\": %1,\n" ).arg( number( s[0] ) );
		text += QStringLiteral( "      \"y\": %1,\n" ).arg( number( s[1] ) );
		text += QStringLiteral( "      \"z\": %1\n" ).arg( number( s[2] ) );
		text += QStringLiteral( "    }\n" );
		text += QStringLiteral( "  }%1\n" ).arg( i + 1 < count ? QStringLiteral( "," ) : QString() );
	}
	// CRLF, and no trailing newline: 54 of 54 shipped files end at the bracket.
	text += QStringLiteral( "]" );
	return text.replace( QLatin1Char( '\n' ), QLatin1String( "\r\n" ) ).toUtf8();
}

class spRiggingGenerateSCLP final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "Generate Bone Scale File (.sclp)..." ); }
	QString group() const override { return Spell::tr( "Skinning" ); }
	QString page() const override final { return Spell::tr( "Rigging" ); }
	QString hint() const override final
	{
		return Spell::tr( "Writes the body shape this outfit imposes on its wearer, measured "
			"against an unmodified body of the same mesh." );
	}

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		return nif && nif->getBSVersion() == 130 && riggingIsSkinnedShape( nif, index )
			&& nif->getIndex( index, "Vertex Data" ).isValid();
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & index ) override final
	{
		const QFileInfo nifInfo = nif->getFileInfo();
		if ( nifInfo.fileName().isEmpty() ) {
			riggingSidecarReport( name(), Spell::tr( "Save the NIF first — the .sclp is found by "
				"the mesh's own name and path." ), true );
			return index;
		}

		/* The reference is the SAME body, unmodified. WW_SCLP_REFERENCE is the
		 * harness door, and an empty value there asks for the identity table
		 * deliberately rather than by accident.
		 */
		bool identityOnly = false;
		QString referencePath = wwEnvStr( "WW_SCLP_REFERENCE" );
		if ( !wwEnvIsSet( "WW_SCLP_REFERENCE" ) ) {
			if ( !qobject_cast<QApplication *>( QCoreApplication::instance() ) )
				return index;						// headless with nothing to ask
			QMessageBox ask( QMessageBox::Question, name(),
				Spell::tr( "Measure the shape against an unmodified body of the same mesh, or "
					"write the 48 bones at 1.0 for hand editing?" ) );
			QPushButton * measure = ask.addButton( Spell::tr( "Choose Reference Body..." ), QMessageBox::AcceptRole );
			ask.addButton( Spell::tr( "Identity Table" ), QMessageBox::AcceptRole );
			ask.addButton( QMessageBox::Cancel );
			ask.exec();
			if ( ask.clickedButton() == ask.button( QMessageBox::Cancel ) )
				return index;
			if ( ask.clickedButton() == measure ) {
				referencePath = QFileDialog::getOpenFileName( qApp->activeWindow(),
					Spell::tr( "Choose Reference Body NIF" ), nif->getFolder(),
					Spell::tr( "NIF files (*.nif)" ) );
				if ( referencePath.isEmpty() )
					return index;
			} else {
				identityOnly = true;
			}
		} else if ( referencePath.isEmpty() ) {
			identityOnly = true;
		}

		QVector<Vector3> scales;
		int bonesFitted = 0;
		QString provenance;
		if ( identityOnly ) {
			for ( int i = 0; i < int( sizeof( riggingSclpBones ) / sizeof( riggingSclpBones[0] ) ); i++ )
				scales << Vector3( 1.0f, 1.0f, 1.0f );
			provenance = Spell::tr( "identity table, nothing measured" );
		} else {
			NifModel reference;
			if ( !reference.loadFromFile( referencePath ) ) {
				riggingSidecarReport( name(), Spell::tr( "Could not read '%1'." ).arg( referencePath ), true );
				return index;
			}
			QStringList labels;
			QList<int> candidates = riggingSkinnedShapes( &reference, labels );
			if ( candidates.isEmpty() ) {
				riggingSidecarReport( name(), Spell::tr( "The reference NIF has no skinned shapes." ), true );
				return index;
			}

			const RigShape targetShape = riggingReadShape( nif, index );
			/* Vertex INDEX is the correspondence, so the reference has to be the
			 * same mesh. Picking the shape by vertex count rather than by order
			 * is what lets a reference body NIF hold more than one shape.
			 */
			QModelIndex iReference;
			for ( int block : candidates ) {
				QModelIndex candidate = reference.getBlockIndex( block );
				if ( int( reference.get<quint16>( candidate, "Num Vertices" ) ) == targetShape.pos.size() ) {
					iReference = candidate;
					break;
				}
			}
			if ( !iReference.isValid() ) {
				riggingSidecarReport( name(), Spell::tr( "No shape in the reference has this shape's "
					"%1 vertices. The scales are measured per vertex, so the reference must be the "
					"SAME body mesh — an unmodified copy of the one that was morphed, not a "
					"different body." ).arg( targetShape.pos.size() ), true );
				return index;
			}

			const RigShape referenceShape = riggingReadShape( &reference, iReference );
			if ( !referenceShape.valid || !targetShape.valid
				|| referenceShape.pos.size() != targetShape.pos.size() ) {
				riggingSidecarReport( name(), Spell::tr( "Could not read both shapes' vertex data." ), true );
				return index;
			}
			QHash<QString, Transform> frames = riggingSkinBoneFrames( &reference, iReference );
			if ( frames.isEmpty() ) {
				riggingSidecarReport( name(), Spell::tr( "The reference shape has no BSSkin::BoneData, "
					"so there are no bone frames to measure in." ), true );
				return index;
			}
			scales = riggingSclpScales( referenceShape, targetShape, frames, bonesFitted );
			provenance = Spell::tr( "%1 of 48 bones measured against %2" )
				.arg( bonesFitted ).arg( QFileInfo( referencePath ).fileName() );
		}

		const QString sclpPath = QDir( nifInfo.absolutePath() )
			.filePath( nifInfo.completeBaseName() + QStringLiteral( ".sclp" ) );
		QFile file( sclpPath );
		if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) ) {
			riggingSidecarReport( name(), Spell::tr( "Could not write '%1'." ).arg( sclpPath ), true );
			return index;
		}
		const QByteArray json = riggingWriteSclpJson( scales );
		file.write( json );
		file.close();

		int moved = 0;
		float widest = 1.0f;
		QString widestBone;
		for ( int i = 0; i < scales.size(); i++ ) {
			const Vector3 & s = scales.at( i );
			if ( qAbs( s[0] - 1.0f ) > 1.0e-4f || qAbs( s[1] - 1.0f ) > 1.0e-4f
				|| qAbs( s[2] - 1.0f ) > 1.0e-4f )
				moved++;
			for ( int axis = 0; axis < 3; axis++ )
				if ( s[axis] > widest ) {
					widest = s[axis];
					widestBone = QLatin1String( riggingSclpBones[i] );
				}
		}
		QString summary = Spell::tr( "Wrote %1 (%2 bytes): 48 bones, %3 away from 1.0 — %4." )
			.arg( QDir::toNativeSeparators( sclpPath ) ).arg( json.size() ).arg( moved ).arg( provenance );
		if ( !widestBone.isEmpty() )
			summary += Spell::tr( "\nWidest: %1 at %2." ).arg( widestBone ).arg( double( widest ), 0, 'f', 3 );
		summary += Spell::tr( "\n\nThe engine finds this by the ARMOR ADDON's model path, not by the "
			"NIF's — an ARMA pointing at a different mesh will not load it." );
		riggingSidecarReport( name(), summary );
		return index;
	}
};

REGISTER_SPELL( spRiggingGenerateSCLP )

/*! Sidecar faults, for the Issue Manager.
 *
 *  Every one of these is silent in the game. A mesh with subsegments and no
 *  .ssf still loads, still renders, and simply never loses a limb; a shape
 *  renamed out from under its .ssf does the same, which is a bug Bethesda
 *  shipped in mcoatpostwar.ssf. Nothing in the file is malformed, so nothing
 *  else here would report it.
 *
 *  What is NOT reported: a mesh with no .sclp. Most outfits have none and want
 *  none, so that would be noise rather than a finding.
 */
class spCheckOutfitSidecars final : public spChecker
{
public:
	QString name() const override final { return Spell::tr( "Outfit Sidecars" ); }
	QString page() const override final { return Spell::tr( "Error Checking" ); }
	QString hint() const override final
	{
		return Spell::tr( "Reports meshes whose .ssf dismemberment file is missing, misnamed, "
			"or does not mention their shapes, and .sclp bone-scale files the engine cannot use." );
	}

	bool isApplicable( const NifModel * nif, const QModelIndex & index ) override final
	{
		if ( !nif || index.isValid() || nif->getBSVersion() != 130 )
			return false;
		if ( nif->getFileInfo().fileName().isEmpty() )
			return false;					// unsaved: there is no "beside the mesh" yet
		return spRiggingGenerateSSF::hasSegmentedShape( nif );
	}

	QModelIndex cast( NifModel * nif, const QModelIndex & ) override final
	{
		const QFileInfo nifInfo = nif->getFileInfo();
		const QDir folder( nifInfo.absolutePath() );
		const QString expected = nifInfo.completeBaseName() + QStringLiteral( ".ssf" );

		// Read whatever .ssf is actually there ONCE, by the name the engine
		// would look under: beside the mesh, named after the mesh.
		const QString ssfPath = folder.filePath( expected );
		QSet<QString> shapesInFile;
		bool ssfPresent = QFileInfo::exists( ssfPath );
		if ( ssfPresent ) {
			QFile file( ssfPath );
			if ( file.open( QIODevice::ReadOnly ) ) {
				QJsonParseError error;
				const QJsonDocument doc = QJsonDocument::fromJson( file.readAll(), &error );
				file.close();
				if ( error.error != QJsonParseError::NoError ) {
					nif->logMessage( name(), tr( "%1 is not valid JSON (%2), so no segment data loads." )
						.arg( expected ).arg( error.errorString() ), QMessageBox::Critical );
					ssfPresent = false;
				} else if ( doc.isObject() ) {
					for ( const QString & key : doc.object().keys() )
						shapesInFile.insert( key.toLower() );
				}
			}
		}

		for ( qint32 block = 0; block < nif->getBlockCount(); block++ ) {
			QModelIndex shape = nif->getBlockIndex( block );
			if ( !nif->isNiBlock( shape, "BSSubIndexTriShape" ) )
				continue;
			QModelIndex shared = nif->getIndex( shape, "Segment Data" );
			if ( !shared.isValid() )
				continue;

			int subsegments = 0;
			QModelIndex segments = nif->getIndex( shape, "Segment" );
			for ( int s = 0; s < nif->rowCount( segments ); s++ ) {
				QModelIndex children = nif->getIndex( nif->getIndex( segments, s ), "Sub Segment" );
				if ( children.isValid() )
					subsegments += nif->rowCount( children );
			}
			if ( !subsegments )
				continue;					// nothing to own, so nothing to report

			const QString shapeName = nif->get<QString>( shape, "Name" );
			const QString field = nif->get<QString>( nif->getIndex( shared, "SSF File" ) );

			if ( field.isEmpty() ) {
				nif->logMessage( name(), tr( "[%1] '%2' has %3 subsegments but no SSF File, "
					"so nothing hides when a limb comes off." )
					.arg( block ).arg( shapeName ).arg( subsegments ), QMessageBox::Warning );
				continue;
			}

			const QString named = QFileInfo( QString( field )
				.replace( QLatin1Char( '\\' ), QLatin1Char( '/' ) ) ).fileName();
			if ( named.compare( expected, Qt::CaseInsensitive ) != 0 ) {
				nif->logMessage( name(), tr( "[%1] SSF File names '%2', but this mesh is '%3' \u2014 "
					"a copy still pointing at its donor." )
					.arg( block ).arg( named ).arg( nifInfo.fileName() ), QMessageBox::Warning );
				continue;
			}
			if ( !ssfPresent ) {
				nif->logMessage( name(), tr( "[%1] SSF File names '%2', which is not beside this mesh." )
					.arg( block ).arg( named ), QMessageBox::Warning );
				continue;
			}
			if ( !shapeName.isEmpty() && !shapesInFile.contains( shapeName.toLower() ) ) {
				nif->logMessage( name(), tr( "[%1] '%2' is not a key in %3, so the engine finds no "
					"segment data for it." ).arg( block ).arg( shapeName ).arg( named ),
					QMessageBox::Warning );
			}
		}

		// .sclp: only faults, never absence.
		const QString sclpName = nifInfo.completeBaseName() + QStringLiteral( ".sclp" );
		const QString sclpPath = folder.filePath( sclpName );
		if ( QFileInfo::exists( sclpPath ) ) {
			QFile file( sclpPath );
			if ( file.open( QIODevice::ReadOnly ) ) {
				QJsonParseError error;
				const QJsonDocument doc = QJsonDocument::fromJson( file.readAll(), &error );
				file.close();
				if ( error.error != QJsonParseError::NoError ) {
					nif->logMessage( name(), tr( "%1 is not valid JSON (%2), so no bone scales load." )
						.arg( sclpName ).arg( error.errorString() ), QMessageBox::Critical );
				} else {
					QSet<QString> known;
					for ( const char * bone : riggingSclpBones )
						known.insert( QString::fromLatin1( bone ).toLower() );
					for ( const QJsonValue & entry : doc.array() ) {
						const QString bone = entry.toObject().value(
							QStringLiteral( "Name" ) ).toString();
						if ( !bone.isEmpty() && !known.contains( bone.toLower() ) )
							nif->logMessage( name(), tr( "%1 names '%2', which is not one of the 48 "
								"tri-scale bones, so that entry is ignored." )
								.arg( sclpName ).arg( bone ), QMessageBox::Warning );
					}
				}
			}
		}
		return QModelIndex();
	}
};

REGISTER_SPELL( spCheckOutfitSidecars )
