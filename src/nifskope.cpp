/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

***** END LICENCE BLOCK *****/

#include "nifskope.h"
#include "wwloadwatch.h"	// lane PERFLOAD1: the log drain before a hard exit
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "ui_nifskope.h"

#include "features/gi/bakegeom.h"
#include "cellmesh.h"
#include "cellspeed.h"
#include "features/far-lod/farlightmap.h"	// lane FARLIGHTMAP1
#include "ui/widgets/wwnumberfield.h"
#include "freezeanim.h"
#include "glview.h"
#include "shortcutregistry.h"
#include "loadingscreen.h"
#include "message.h"
#include "nifmerge.h"
#include "nifsnapshot.h"
#include "starterscene.h"
#include "data/niftypes.h"
#include "spellbook.h"
#include "spells/animationsetup.h"
#include "spells/blocks.h"	// setBlockListSelection for Copy Branch multi-select
#include "version.h"
#include "wwlibrary.h"
#include "wwskin.h"
#include "filestab.h"	// lane FILESTAB: the Files tab's extensions and .hkx route
#include "hkxplayback.h"
#include "features/far-lod/impostorchunk.h"	// lane IMPOSTORSHOW: cards a chunk manifest places
#include "features/far-lod/lodinative.h"	// lane NATIVEVIEW1: the .lodi/.lodo built document
#include "features/far-lod/lodhnative.h"	// Wave 152: native Fusion Shaders .lodh HLOD chunk viewer
#include "features/far-lod/lodhinspector.h"	// Wave 160C: native .lodh inspector panel
#include "cellview.h"	// lane CELLVIEW1: a whole exterior cell, built
#include "cellworkspace.h"	// lane CELLWORK1

#include <cstdlib>
#include <cstdio>
#include <QPainterPath>
#include "gl/glscene.h"
#include "model/kfmmodel.h"
#include "hkxmodel.h"	// lane HKXEDIT1
#include "animworkspace.h"	// (lane BUILD11) HKXEDIT2's select() edit calls animws->setCurrentIndex; nifskope.h only forward-declares it
#include "filestab.h"	// lane HKXEDIT1: the clip route beside the block route
#include "model/nifmodel.h"
#include "model/nifproxymodel.h"
#include "model/undocommands.h"
#include "ui/widgets/fileselect.h"
#include "ui/opencellcatalog.h"
#include "ui/widgets/nifview.h"
#include "ui/widgets/refrbrowser.h"
#include "ui/widgets/inspect.h"
#include "ui/widgets/timeline.h"
#include "ui/wwglyphs.h"
#include "ui/about_dialog.h"
#include "ui/settingsdialog.h"
#include "qt5compat.hpp"
#include "features/far-lod/watermarkpanel.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QFileDialog>
#include <QButtonGroup>
#include <QByteArray>
#include <QCloseEvent>
#include <QClipboard>
#include <QDebug>
#include <QDesktopServices>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QSortFilterProxyModel>
#include <QDir>
#include <QDirIterator>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QPointer>
#include <QTemporaryFile>
#include <QDropEvent>
#include <QMimeData>
#include <QToolTip>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFocusEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QPushButton>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QWindow>	// lane FLYFIX1: wwWindowZLine
#include <QTranslator>
#include <QUrl>
#include <QVBoxLayout>
#include <QCryptographicHash>

#include <QListView>
#include <QLineEdit>
#include <QHeaderView>
#include <QScrollBar>
#include <QShortcut>
#include <QTreeView>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionHeader>
#include <QSplitter>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>

#include <functional>
#include <algorithm>
#include <utility>
#include <vector>

#include "ba2file.hpp"
#include "bsamodel.h"

#ifdef WIN32
#  define WINDOWS_LEAN_AND_MEAN
#  include "windows.h"
#endif


//! @file nifskope.cpp The main file for %NifSkope

SettingsDialog * NifSkope::options;

const QList<QPair<QString, QString>> NifSkope::filetypes = {
	// NIF types
	{ "NIF", "nif" }, { "Bethesda Terrain", "btr" }, { "Bethesda Terrain Object", "bto" },
	// not a NIF: the FO76 whole-worldspace terrain database, opened through a
	// region picker and MESHED here (btdterrain.cpp), since it stores heightmaps
	{ "Bethesda Terrain Database", "btd" },
	// nor is our own whole-worldspace landscape file (docs/LODGEN_BTD_FORMAT.md):
	// it stores planes, not meshes, so it opens the same way and MESHES the same way
	{ "Landscape Terrain", "lodl" },
	// nor is the native object LOD: a .lodi is a PLACEMENT table and its
	// geometry is in the .lodo beside it, so it is built here too (lodinative.cpp)
	{ "Native Object LOD", "lodi" },
	// native Fusion Shaders HLOD chunk (.lodh): packed 24B vertices + XESP groups + sibling PBRM atlas
	{ "Native HLOD Chunk", "lodh" },
	// nor is a cell view: a `.wwcell` is a one-line SPEC (plugins, worldspace,
	// cell, block size) and the scene is built out of the plugin and the
	// models it names -- src/cellview.h. Read-only, like every route here.
	{ "Fallout 4 Cell View", "wwcell" },
	// nor is a baked octahedral impostor set: an `<id>_oct.lodm` is a JSON
	// envelope naming four sheets, and opening one shows THE CARD -- see
	// impostorchunk.cpp. A material `.lodm` opened this way says so and refuses.
	{ "Impostor Card Set", "lodm" },
	// KF types
	{ "Keyframe", "kf" }, { "Keyframe Animation", "kfa" }, { "Keyframe Motion", "kfm" },
	// Miscellaneous NIF types
	{ "NIFCache", "nifcache" }, { "TEXCache", "texcache" }, { "PCPatch", "pcpatch" }, { "JMI", "jmi" },
	{ "Divinity 2 Character Template", "cat" }
};

namespace
{

QList<NifSkope *> sessionDocumentWindows;
QList<BackgroundNifDocument *> sessionBackgroundDocuments;

constexpr int NifBrowserSourceRole = Qt::UserRole + 37;
constexpr int NifBrowserLooseFile = 1;
constexpr int NifBrowserDocumentRole = Qt::UserRole + 38;
constexpr int NifBrowserBackgroundDocumentRole = Qt::UserRole + 39;
constexpr int NifBrowserConfiguredResource = 2;
constexpr int NifBrowserGameRole = Qt::UserRole + 40;
constexpr int NifBrowserFolderPathRole = Qt::UserRole + 41;
constexpr int NifBrowserFavouriteRole = Qt::UserRole + 42;
//! lane FILESTAB: a Loaded-files row that is a loaded ANIMATION, by name.
constexpr int NifBrowserClipRole = Qt::UserRole + 43;

/*! Block List-only header labels.
 *
 *  The shared NifModel calls column 0 "Name" and column 1 "Value", which is
 *  correct in Block Details. In the Block List those same cells contain the
 *  block number/type and the block's resolved scene name. Painting the honest
 *  labels here keeps the shared model untouched in both hierarchy and flat mode.
 */
class BlockListHeader final : public QHeaderView
{
public:
	explicit BlockListHeader( QWidget * parent = nullptr )
		: QHeaderView( Qt::Horizontal, parent )
	{
		setObjectName( QStringLiteral( "BlockListHeader" ) );
		setProperty( "wwBlockListLabels",
			QStringList{ tr( "Block" ), tr( "Name" ), tr( "Vis" ) } );
	}

protected:
	void paintSection( QPainter * painter, const QRect & rect, int logicalIndex ) const override
	{
		QStyleOptionHeader option;
		initStyleOptionForIndex( &option, logicalIndex );
		option.rect = rect;
		const bool hierarchy = model() && model()->columnCount() == 3;
		if ( ( hierarchy && logicalIndex == 0 )
			|| ( !hierarchy && logicalIndex == NifModel::NameCol ) )
			option.text = tr( "Block" );
		else if ( ( hierarchy && logicalIndex == 1 )
			|| ( !hierarchy && logicalIndex == NifModel::ValueCol ) )
			option.text = tr( "Name" );
		else if ( ( hierarchy && logicalIndex == 2 )
			|| ( !hierarchy && logicalIndex == NifModel::WwVisCol ) ) {
			// The two visibility toggles. Named short because the column is only
			// as wide as two glyphs; what they do is on the section tooltip.
			option.text = tr( "Vis" );
			option.textAlignment = Qt::AlignRight | Qt::AlignVCenter;
		}
		style()->drawControl( QStyle::CE_Header, &option, painter, this );
	}
};

QString nifBrowserFavoritesPath( bool createFolder = false )
{
	return WwLibrary::featureFile( QStringLiteral( "NIF Browser" ),
		QStringLiteral( "Favorites.json" ), createFolder );
}

QStringList readNifBrowserFavorites( bool * valid = nullptr )
{
	if ( valid ) *valid = true;
	bool jsonValid = false;
	const QJsonDocument json = WwLibrary::readJson( QStringLiteral( "NIF Browser" ),
		QStringLiteral( "Favorites.json" ), &jsonValid );
	if ( !jsonValid || ( !json.isNull() && !json.isArray() ) ) {
		if ( valid ) *valid = false;
		return {};
	}
	QStringList favorites;
	for ( const QJsonValue & value : json.array() )
		if ( value.isString() && !favorites.contains( value.toString() ) )
			favorites.append( value.toString() );
	return favorites;
}

bool writeNifBrowserFavorites( const QStringList & favorites )
{
	QJsonArray values;
	for ( const QString & favorite : favorites ) values.append( favorite );
	return WwLibrary::writeJson( QStringLiteral( "NIF Browser" ),
		QStringLiteral( "Favorites.json" ), QJsonDocument( values ) );
}

class NifBrowserTreeView final : public QTreeView
{
public:
	explicit NifBrowserTreeView( QWidget * parent = nullptr ) : QTreeView( parent ) {}
	QTreeView * loadedView = nullptr;
	QList<QPersistentModelIndex> draggedRows;
	std::function<bool()> saveDraggedLoadedNif;

protected:
	void startDrag( Qt::DropActions supportedActions ) override
	{
		draggedRows.clear();
		if ( selectionModel() ) {
			for ( const QModelIndex & row : selectionModel()->selectedRows( 0 ) ) {
				const QString path = row.sibling( row.row(), 1 ).data( Qt::EditRole ).toString();
				if ( !path.isEmpty() && ( model()->flags( row ) & Qt::ItemIsDragEnabled ) )
					draggedRows.append( QPersistentModelIndex( row ) );
			}
		}
		if ( draggedRows.isEmpty() )
			return;
		QTreeView::startDrag( supportedActions );
		draggedRows.clear();
	}

	void dragEnterEvent( QDragEnterEvent * event ) override
	{
		if ( event->source() == loadedView ) {
			event->setDropAction( Qt::CopyAction );
			event->accept();
		} else event->ignore();
	}

	void dragMoveEvent( QDragMoveEvent * event ) override
	{
		if ( event->source() == loadedView ) {
			event->setDropAction( Qt::CopyAction );
			event->accept();
		} else event->ignore();
	}

	void dropEvent( QDropEvent * event ) override
	{
		if ( event->source() == loadedView && saveDraggedLoadedNif
			&& saveDraggedLoadedNif() ) {
			event->setDropAction( Qt::CopyAction );
			event->accept();
		} else event->ignore();
	}
};

static void paintTreeEmptyMessage( QTreeView * view, const QString & message )
{
	if ( !view || message.isEmpty() ) return;
	QPainter painter( view->viewport() );
	painter.setPen( QColor::fromString( wwSkinColor( "textMuted" ) ) );
	painter.drawText( view->viewport()->rect().adjusted( 24, 24, -24, -24 ),
		Qt::AlignCenter | Qt::TextWordWrap, message );
}

static constexpr int LoadedNifGlyphWidth = 20;
/* Six: the face-donor marker, three ROLE toggles, then the two DISPLAY toggles.
 *
 * The marks used to share one marker slot and be settable only from the row menu,
 * which made the most useful facts about a row the ones you had to right-click to
 * find — while the eye beside them had been one-click since the day it shipped.
 * Skeleton, weapon and pose-follow are toggles now, drawn on every row dimmed or
 * lit, with the menu entries as the alternate path rather than the only one.
 *
 * The face donor keeps the old marker slot: it is not a toggle (the rigging steps
 * set it, and it is one file per workspace), so it is drawn only when it is set.
 */
static constexpr int LoadedNifGlyphCount = 6;
/*! A thin rule between the three ROLE marks and the two DISPLAY toggles.
 *
 *  Six glyphs in a row read as one undifferentiated strip, and the two halves are
 *  different kinds of thing: the left says what the document IS to the workspace,
 *  the right says how it is drawn. The divider is dead to the mouse, like the
 *  marker slot, and everything left of it shifts by its width. */
static constexpr int LoadedNifDividerSlot = 4;			//!< the rule sits before this slot
static constexpr int LoadedNifDividerWidth = 7;

static QRect loadedNifGlyphRect( const QRect & row, int slot )
{
	const int size = std::min( LoadedNifGlyphWidth, row.height() - 2 );
	const int top = row.top() + ( row.height() - size ) / 2;
	const int shift = ( slot < LoadedNifDividerSlot ) ? LoadedNifDividerWidth : 0;
	return QRect( row.right() - ( LoadedNifGlyphCount - slot )
		* ( LoadedNifGlyphWidth + 2 ) - 2 - shift, top, size, size );
}

//! The rule itself: full row height, centred in the gap it opened.
static QRect loadedNifDividerRect( const QRect & row )
{
	const QRect after = loadedNifGlyphRect( row, LoadedNifDividerSlot );
	const int x = after.left() - ( LoadedNifDividerWidth + 1 ) / 2;
	return QRect( x, row.top() + 3, 1, qMax( 4, row.height() - 6 ) );
}

/*! The row arrow — every loaded document has one, in the left gutter.
 *
 *  It used to be QStyle::SP_ArrowRight, set as an icon on the primary row's item
 *  alone: the platform's own black triangle, and the single mark in this panel
 *  that did not come from the skin. It is drawn now, in the accent on the
 *  primary and in the inert grey on every other loaded document, so the arrow
 *  column says which row is being edited rather than which row happens to carry
 *  an icon at all.
 *
 *  It is NOT a branch indicator, and the block list's drawBranches gutter rule
 *  does not apply here: this view sets rootIsDecorated(false) and its model is
 *  flat, so nothing in it expands and drawBranches never draws. The arrow goes
 *  to the style as the item's DECORATION, which is also what keeps every row's
 *  name starting at the same x.
 */
static constexpr int LoadedNifArrowWidth = 16;

class LoadedNifsTreeView final : public QTreeView
{
public:
	explicit LoadedNifsTreeView( QWidget * parent = nullptr ) : QTreeView( parent ) {}
	void setEmptyMessage( const QString & message )
	{
		if ( emptyMessage == message ) return;
		emptyMessage = message;
		setProperty( "wwEmptyMessage", message );
		viewport()->update();
	}
	NifBrowserTreeView * sourceView = nullptr;
	QPersistentModelIndex draggedRow;
	std::function<void( const QList<QPersistentModelIndex> & )> addBrowserRows;
	std::function<bool( const QModelIndex & )> hasToggleButtons;
	std::function<void( const QModelIndex &, int )> toggleButton;
	/*! ...and whether one (row, SLOT) is INERT: drawn, pressed, and then dead.
	 *
	 *  Per SLOT, not per row, because the primary's strip is half live. What the
	 *  document IS to the workspace — the role marks, and the arrow that says it
	 *  is the one being edited — cannot be changed from the row that already is
	 *  it; how it is DRAWN can, so its eye and see-through disc work exactly like
	 *  every other row's. The press is still CLAIMED for the dead ones — a
	 *  disabled control is not a hole through which the row underneath gets
	 *  selected or dragged — and the release simply never fires them. */
	std::function<bool( const QModelIndex &, int slot )> toggleButtonsInert;

	/*! The row ARROW is a control: clicking one makes that document primary.
	 *
	 *  It is not part of the glyph strip — it sits in the row's left gutter and
	 *  the STYLE decides exactly where — so the view asks the delegate for its
	 *  rect instead of computing a seventh box that could disagree. Giving it a
	 *  slot number lets it ride the same press/release machinery as the strip,
	 *  which is how it gets the same contract for nothing: press claims, no
	 *  selection, no drag, slide-off cancels. */
	static constexpr int ArrowSlot = 6;
	std::function<QRect( const QModelIndex & )> arrowRectFor;
	std::function<void( const QModelIndex & )> activateArrow;
	/*! What the glyph under a point says on hover, or empty for "not a glyph".
	 *
	 *  Empty is the half that matters: the row's own tooltip carries the source
	 *  path and the unsaved state, and a glyph sentence that answered anywhere in
	 *  the row would have replaced it. */
	std::function<QString( const QModelIndex &, const QPoint & )> glyphTooltip;
	//! How many glyph tooltips have been shown. The harness reads it to tell
	//! "the hover explained nothing" from "the hover never reached the view".
	int glyphTooltipsShown = 0;

protected:
	//! Where a press target is: the strip's boxes by slot, or the gutter arrow.
	QRect pressRect( const QModelIndex & index, int slot ) const
	{
		if ( slot == ArrowSlot )
			return arrowRectFor ? arrowRectFor( index ) : QRect();
		return loadedNifGlyphRect( visualRect( index ), slot );
	}

	/*! A glyph explains ITSELF; everywhere else the row still explains itself.
	 *
	 *  QAbstractItemView answers a ToolTip event with the item's Qt::ToolTipRole,
	 *  which here is the row's source path and unsaved state. So an empty text
	 *  from the hook means "not over a glyph" and the base class gets the event
	 *  untouched — the glyph tooltips are added to that, never in place of it.
	 *
	 *  Painted glyphs are not widgets, so the "a disabled widget shows no tooltip"
	 *  rule does not reach them: the INERT glyphs get their explanation like the
	 *  rest, which is the case where a reader most needs one. */
	bool viewportEvent( QEvent * event ) override
	{
		if ( event->type() == QEvent::ToolTip && glyphTooltip ) {
			auto * help = static_cast<QHelpEvent *>( event );
			const QModelIndex index = indexAt( help->pos() );
			if ( index.isValid() ) {
				const QString text = glyphTooltip( index, help->pos() );
				if ( !text.isEmpty() ) {
					glyphTooltipsShown++;
					QToolTip::showText( help->globalPos(), text, this );
					return true;
				}
			}
		}
		return QTreeView::viewportEvent( event );
	}

	void paintEvent( QPaintEvent * event ) override
	{
		QTreeView::paintEvent( event );
		paintTreeEmptyMessage( this, emptyMessage );
	}

	void mousePressEvent( QMouseEvent * event ) override
	{
		pressedToggleRow = QPersistentModelIndex();
		pressedToggleSlot = -1;
		if ( event->button() == Qt::LeftButton && hasToggleButtons && toggleButton ) {
			const QModelIndex index = indexAt( event->pos() );
			if ( index.isValid() && hasToggleButtons( index ) ) {
				/* Slot 0 is the face-donor marker and stays dead to the mouse, as
				 * does the rule. 1..5 are the strip's toggles and ArrowSlot is the
				 * gutter arrow; the press is claimed here so a click on any of them
				 * neither selects the row nor starts a drag.
				 *
				 * An INERT target claims the press in exactly the same way and then
				 * does nothing with it, so a dead glyph offers no gesture at all
				 * rather than quietly falling through to select the row under it.
				 */
				for ( int slot : { 1, 2, 3, 4, 5, ArrowSlot } ) {
					if ( !pressRect( index, slot ).contains( event->pos() ) )
						continue;
					pressedToggleRow = QPersistentModelIndex( index );
					pressedToggleSlot = slot;
					event->accept();
					return;
				}
			}
		}
		QTreeView::mousePressEvent( event );
	}

	void mouseMoveEvent( QMouseEvent * event ) override
	{
		/* While a toggle press is in flight the panel owns the WHOLE gesture.
		 *
		 * Claiming the press was not enough, and the four-toggle gesture suite is
		 * what found it: QTreeView selects on the MOVE as well, so pressing a glyph
		 * and sliding off it left the row selected — and, with a longer slide,
		 * started a drag out of the panel. Both from a press the view had already
		 * said it was handling itself. */
		if ( pressedToggleSlot >= 0 ) {
			event->accept();
			return;
		}
		QTreeView::mouseMoveEvent( event );
	}

	void mouseReleaseEvent( QMouseEvent * event ) override
	{
		if ( pressedToggleSlot >= 0 ) {
			const QPersistentModelIndex pressed = pressedToggleRow;
			const int slot = pressedToggleSlot;
			pressedToggleRow = QPersistentModelIndex();
			pressedToggleSlot = -1;
			if ( event->button() == Qt::LeftButton && pressed.isValid()
				&& indexAt( event->pos() ) == pressed
				&& !( toggleButtonsInert && toggleButtonsInert( pressed, slot ) )
				&& pressRect( pressed, slot ).contains( event->pos() ) )
			{
				if ( slot == ArrowSlot ) {
					if ( activateArrow ) activateArrow( pressed );
				} else {
					toggleButton( pressed, slot );
				}
			}
			event->accept();
			return;
		}
		QTreeView::mouseReleaseEvent( event );
	}

	void startDrag( Qt::DropActions supportedActions ) override
	{
		draggedRow = QPersistentModelIndex();
		if ( !selectionModel() ) return;
		const QModelIndexList rows = selectionModel()->selectedRows( 0 );
		if ( rows.size() != 1 ) {
			QToolTip::showText( QCursor::pos(),
				tr( "Drag one loaded file at a time to save it" ), this );
			return;
		}
		draggedRow = QPersistentModelIndex( rows.first() );
		QTreeView::startDrag( supportedActions );
		draggedRow = QPersistentModelIndex();
	}

	void dragEnterEvent( QDragEnterEvent * event ) override
	{
		if ( event->source() == sourceView && !sourceView->draggedRows.isEmpty() ) {
			event->setDropAction( Qt::CopyAction );
			event->accept();
		} else event->ignore();
	}

	void dragMoveEvent( QDragMoveEvent * event ) override
	{
		if ( event->source() == sourceView && !sourceView->draggedRows.isEmpty() ) {
			event->setDropAction( Qt::CopyAction );
			event->accept();
		} else event->ignore();
	}

	void dropEvent( QDropEvent * event ) override
	{
		if ( event->source() == sourceView && addBrowserRows
			&& !sourceView->draggedRows.isEmpty() ) {
			addBrowserRows( sourceView->draggedRows );
			event->setDropAction( Qt::CopyAction );
			event->accept();
			return;
		}
		event->ignore();
	}

private:
	QString emptyMessage;
	QPersistentModelIndex pressedToggleRow;
	int pressedToggleSlot = -1;
};

//! Defined below; the row delegate draws it in the strip.
static QIcon skeletonMarkIcon();
static QIcon faceDonorMarkIcon();
//! Toggle glyphs take their ink, because the row draws them dim as well as lit.
static QPixmap skeletonMarkPixmap( const QColor & ink );
static QPixmap weaponMarkPixmap( const QColor & ink );
static QPixmap poseFollowPixmap( const QColor & ink );
//! The primary/other arrow, likewise, because it is drawn in two inks.
static QPixmap loadedNifArrowPixmap( const QColor & ink );
static QIcon weaponMarkIcon();
static QIcon poseFollowMarkIcon();

static QIcon nifBrowserStarIcon()
{
	QPixmap pm( 64, 64 );
	pm.fill( Qt::transparent );
	QPainter painter( &pm );
	painter.setRenderHint( QPainter::Antialiasing, true );
	painter.setPen( Qt::NoPen );
	painter.setBrush( QColor( wwSkinColor( "accent" ) ) );
	QPolygonF star;
	star << QPointF( 32, 5 ) << QPointF( 39, 24 ) << QPointF( 59, 24 )
		 << QPointF( 43, 36 ) << QPointF( 49, 58 ) << QPointF( 32, 45 )
		 << QPointF( 15, 58 ) << QPointF( 21, 36 ) << QPointF( 5, 24 )
		 << QPointF( 25, 24 );
	painter.drawPolygon( star );
	return QIcon( pm );
}

/*! Loaded NIFs row: the name, plus two display toggles at the right edge.
 *
 * The toggles are INDEPENDENT, and used to be a pair of mutually exclusive mode
 * buttons (solid / ghost, where clicking the lit one meant off). Two problems with
 * that: a mode pair cannot show "hidden" as a state of its own — it shows as
 * neither button lit, which reads as broken — and turning a document off forgot
 * whether it had been ghosted. Visible and ghosted are two separate facts, so
 * they get a toggle each and ghostness survives being hidden.
 *
 * The eye follows Blender's outliner: open means drawn, a closed lid means hidden,
 * and it starts open. The second glyph has no Blender counterpart — Blender's
 * outliner offers selectability and render-disable, neither of which applies to a
 * NIF workspace — so it is a half-filled disc, the conventional opacity glyph, for
 * "draw this one see-through".
 */
class LoadedNifsDelegate final : public QStyledItemDelegate
{
public:
	explicit LoadedNifsDelegate( QObject * parent = nullptr ) : QStyledItemDelegate( parent ) {}

	//! Right-edge strip, left to right.
	/*! The skull is a MARKER, not a toggle — it says which file the others are
	 *  snapping to. Its slot is reserved even when nothing is marked, so the two
	 *  real toggles stay aligned down the list instead of shifting sideways when a
	 *  skeleton is picked. The weapon mark shares that one slot; see paint(). */
	/*! Left to right: the face-donor marker, the three ROLE toggles, the rule,
	 *  then the two DISPLAY toggles. The skull left the marker slot when it became
	 *  a toggle of its own — it is the one mark a row can gain or lose with a
	 *  click, and single-active, so it has to be visible and clickable on every
	 *  row rather than drawn only on the one that already has it. */
	enum Slot { SlotFaceDonor = 0, SlotSkeleton = 1, SlotWeapon = 2, SlotFollow = 3,
	            SlotVisible = 4, SlotGhost = 5 };
	static constexpr int SlotCount = 6;

	//! Bit 0 = visible, bit 1 = ghost, bit 2 = skeleton, bit 4 = face donor,
	//! bit 5 = unsaved, bit 6 = weapon part, bit 7 = pose follower.
	//! -1 = no toggles.
	std::function<int( const QModelIndex & )> displayFlags;
	//! Flip one flag; the caller decides what that means for the document.
	std::function<void( const QModelIndex &, int slot )> toggleFlag;

	static QRect glyphRect( const QRect & row, int slot )
	{
		return loadedNifGlyphRect( row, slot );
	}

	/*! Hand the style the row arrow as this item's decoration.
	 *
	 *  Shared by paint() and arrowRect() so a harness samples the rect the style
	 *  really used, rather than a second guess at where it put it. */
	static void applyArrow( QStyleOptionViewItem * opt, bool primary )
	{
		/* Accent on the primary, the panel's ordinary TEXT colour on the rest.
		 *
		 * Not `textDisabled`: that register is reserved for the role marks, which
		 * on the primary really are inert. Every other row's arrow is a live
		 * control — click it and that document becomes primary — so it is drawn
		 * at the same full strength as the row's own name, and the accent means
		 * "this one is it" rather than "this one is enabled". */
		opt->icon = QIcon( loadedNifArrowPixmap( QColor( wwSkinColor(
			primary ? "accent" : "text" ) ) ) );
		opt->decorationSize = QSize( LoadedNifArrowWidth, LoadedNifArrowWidth );
		opt->decorationAlignment = Qt::AlignLeft | Qt::AlignVCenter;
		opt->features |= QStyleOptionViewItem::HasDecoration;
	}

	//! Where the style put the arrow, in the row's own coordinates.
	QRect arrowRect( const QModelIndex & index, const QRect & row, const QWidget * widget ) const
	{
		const int flags = displayFlags ? displayFlags( index ) : -1;
		if ( flags < 0 || !row.isValid() )
			return QRect();
		QStyleOptionViewItem opt;
		if ( widget )
			opt.initFrom( widget );
		opt.widget = widget;
		initStyleOption( &opt, index );
		applyArrow( &opt, flags & 0x8 );
		opt.rect = row;
		QStyle * style = widget ? widget->style() : QApplication::style();
		return style->subElementRect( QStyle::SE_ItemViewItemDecoration, &opt, widget );
	}

	/*! Never let the arrow or the strip be clipped by a short row. The glyphs
	 *  shrink with the row height by design; the arrow is a fixed decoration, so
	 *  the row has to be tall enough to hold it. */
	QSize sizeHint( const QStyleOptionViewItem & option, const QModelIndex & index ) const override
	{
		QSize hint = QStyledItemDelegate::sizeHint( option, index );
		hint.setHeight( qMax( hint.height(), LoadedNifArrowWidth + 4 ) );
		return hint;
	}

	void paint( QPainter * painter, const QStyleOptionViewItem & option,
		const QModelIndex & index ) const override
	{
		QStyleOptionViewItem opt( option );
		initStyleOption( &opt, index );
		const int flags = displayFlags ? displayFlags( index ) : -1;
		if ( flags >= 0 ) {
			// keep the text clear of the buttons AND the rule
			opt.rect.setRight( opt.rect.right()
				- LoadedNifGlyphCount * ( LoadedNifGlyphWidth + 2 )
				- LoadedNifDividerWidth - 4 );
			// ...and give it the arrow, which every loaded document carries: accent
			// on the primary, inert grey on the rest. Setting it here rather than on
			// the model item is what lets one row's arrow differ from another's
			// without the model knowing which document is primary.
			applyArrow( &opt, flags & 0x8 );
		}

		/* Colour follows SELECTION, exactly as the Block List does.
		 *
		 * These are the Block List's own values — primary #FF9D00 on light blue,
		 * secondary #FF7200 on dark blue — and this list already used them, but keyed
		 * on VISIBILITY. So a visible row looked permanently selected and there was no
		 * way to see what was actually selected. Visibility has its own control now;
		 * it does not get to colour the row.
		 */
		const auto * view = qobject_cast<const QAbstractItemView *>( option.widget );
		const bool selected = ( option.state & QStyle::State_Selected );
		const bool activeMember = selected && view && view->currentIndex().row() == index.row();
		if ( selected ) {
			opt.backgroundBrush = activeMember ? QColor::fromString( wwSkinColor( "selBgActive" ) )
			                                   : QColor::fromString( wwSkinColor( "selBgInactive" ) );
			const QColor text = activeMember ? QColor::fromString( wwSkinColor( "selTextActive" ) )
			                                 : QColor::fromString( wwSkinColor( "selTextInactive" ) );
			opt.palette.setColor( QPalette::Text, text );
			opt.palette.setColor( QPalette::HighlightedText, text );
			// Let the explicit colours win over the platform selection brush, the
			// same way the Block List does.
			opt.state &= ~QStyle::State_Selected;
		}
		/* UNSAVED ROWS ARE RED, and it wins over the selection colours.
		 *
		 * A loaded NIF can now hold work that is nowhere else — one generated into
		 * the list has no file behind it at all — and the only thing distinguishing
		 * it from the read-only copies around it was the answer to a question
		 * nobody asks until the close prompt. `danger` from the skin, not a literal
		 * red, so it follows the palette like everything else.
		 */
		if ( flags >= 0 && ( flags & 0x20 ) ) {
			const QColor unsaved( wwSkinColor( "danger" ) );
			opt.palette.setColor( QPalette::Text, unsaved );
			opt.palette.setColor( QPalette::HighlightedText, unsaved );
		}
		const QWidget * widget = option.widget;
		QStyle * style = widget ? widget->style() : QApplication::style();
		style->drawControl( QStyle::CE_ItemViewItem, &opt, painter, widget );
		if ( flags < 0 )
			return;

		const bool visible = ( flags & 0x1 );
		const bool ghost = ( flags & 0x2 );
		const bool isSkeleton = ( flags & 0x4 );
		const bool inert = ( flags & 0x8 );
		const bool isFaceDonor = ( flags & 0x10 );
		const bool isWeapon = ( flags & 0x40 );
		const bool isFollower = ( flags & 0x80 );
		/* TWO INK REGISTERS, and which half of the strip gets which is the point.
		 *
		 * `accent` over `textMuted` means ON over OFF, and both are controls: the
		 * dim one is inviting a click. The primary's ROLE marks are drawn and
		 * cannot be operated, so reusing "off" for them would say the opposite of
		 * the truth at full strength — they would read as three things waiting to
		 * be switched on. The inert register is dimmer than muted, and its amber
		 * is desaturated to about the same distance from the row, so a mark the
		 * primary DOES carry stays legible without looking live.
		 *
		 * The DISPLAY pair never enters that register, on any row. The primary's
		 * eye and disc hide and ghost the document being edited exactly as every
		 * other row's do, so drawing them faded would be the interface describing
		 * a control it does not have.
		 */
		const QColor roleLit( wwSkinColor( inert ? "accentDisabled" : "accent" ) );
		const QColor roleDim( wwSkinColor( inert ? "textDisabled" : "textMuted" ) );
		const QColor lit( wwSkinColor( "accent" ) );
		const QColor dim( wwSkinColor( "textMuted" ) );

		painter->save();
		painter->setRenderHint( QPainter::Antialiasing, true );

		/* --- the face-donor marker, alone in the slot the skull used to share ---
		 *
		 * Not a toggle: the rigging steps read it, it is one file per workspace,
		 * and nothing about it is worth a control on every row. So it is drawn
		 * when it is set and the slot is simply empty otherwise, which is what it
		 * has always done.
		 */
		if ( isFaceDonor )
			faceDonorMarkIcon().paint( painter,
				glyphRect( option.rect, SlotFaceDonor ).adjusted( 2, 2, -2, -2 ) );

		/* --- the three ROLE toggles ------------------------------------------
		 *
		 * Always drawn, dim for off and accent for on, exactly as the eye is, so
		 * what a document IS to the workspace is something you read down the list
		 * instead of a fact you go looking for in a menu.
		 *
		 * The primary's row draws the SAME six slots. It used to draw the skull
		 * and nothing else, which made it the one row whose strip was a different
		 * shape — the eye and the disc read as lost rather than withheld, and the
		 * marks that were shown sat where a reader had to count to place them.
		 * Withheld is a state; missing is a bug, and it looked like one.
		 *
		 * These three are drawn in the INERT register there, because they say
		 * what the document already is to this workspace and the row that is the
		 * primary cannot change them from itself. The eye and the disc below are
		 * not: they drive the viewport from every row in the list.
		 */
		painter->drawPixmap( glyphRect( option.rect, SlotSkeleton ).adjusted( 2, 2, -2, -2 ),
			skeletonMarkPixmap( isSkeleton ? roleLit : roleDim ) );
		painter->drawPixmap( glyphRect( option.rect, SlotWeapon ).adjusted( 2, 2, -2, -2 ),
			weaponMarkPixmap( isWeapon ? roleLit : roleDim ) );
		painter->drawPixmap( glyphRect( option.rect, SlotFollow ).adjusted( 2, 2, -2, -2 ),
			poseFollowPixmap( isFollower ? roleLit : roleDim ) );

		// The rule between what the document IS and how it is DRAWN. Full
		// strength on every row: on the primary it is the border between the half
		// that is inert and the half that is not, which is the last thing that
		// should be faded.
		painter->setPen( QPen( QColor( wwSkinColor( "border" ) ), 1 ) );
		painter->setBrush( Qt::NoBrush );
		const QRect rule = loadedNifDividerRect( option.rect );
		painter->drawLine( rule.topLeft(), rule.bottomLeft() );

		/* --- the eye, and the see-through disc ------------------------------
		 *
		 * Both are drawn by WwGlyphs (src/ui/wwglyphs.h) now, because the Block
		 * List's visibility column carries the same pair over the same scene
		 * state. One drawing, two surfaces. */
		WwGlyphs::drawEye( painter,
			QRectF( glyphRect( option.rect, SlotVisible ) ).adjusted( 2, 2, -2, -2 ),
			visible, lit, dim );
		WwGlyphs::drawSeeThrough( painter,
			QRectF( glyphRect( option.rect, SlotGhost ) ).adjusted( 3, 3, -3, -3 ),
			ghost, visible, lit, dim );

		painter->restore();
	}

	bool editorEvent( QEvent * event, QAbstractItemModel *, const QStyleOptionViewItem & option,
		const QModelIndex & index ) override
	{
		// 0x8 is an INERT strip. The view claims its presses, so nothing reaches
		// here today — but the delegate has to refuse it on its own, or the next
		// surface that routes a click through the delegate toggles the primary.
		if ( event->type() != QEvent::MouseButtonRelease || !toggleFlag
			|| !displayFlags || displayFlags( index ) < 0
			|| ( displayFlags( index ) & 0x8 ) )
			return false;
		auto * me = static_cast<QMouseEvent *>( event );
		if ( me->button() != Qt::LeftButton )
			return false;
		// Only the two real toggles react; the skull is a marker and its slot is
		// dead to the mouse, so a stray click there cannot silently unmark it.
		for ( int slot = SlotVisible; slot <= SlotGhost; slot++ ) {
			if ( !glyphRect( option.rect, slot ).contains( me->pos() ) )
				continue;
			toggleFlag( index, slot );
			return true;
		}
		return false;
	}
};

/*! A small skull, for the row that has been marked as the workspace skeleton.
 *
 * Drawn rather than shipped as a resource so it follows the skin's accent colour,
 * and because it has to read at 16 px: cranium, two deep sockets, a narrow jaw with
 * a gap in it. Anything more detailed turns to mush at this size.
 */
/*! A small face, for the row marked as the faceBones donor.
 *
 *  Drawn beside the skull and to the same rules — accent colour, legible at 16 px,
 *  punched-out features so it reads on any row background. A full oval head rather
 *  than a cranium-and-jaw, so the two glyphs are not mistaken for each other at a
 *  glance: the skull is where the bones come from, this is where the FACE bones
 *  come from, and they are usually different files.
 */
static QIcon faceDonorMarkIcon()
{
	const int s = 16;
	QPixmap pm( s, s );
	pm.fill( Qt::transparent );
	QPainter p( &pm );
	p.setRenderHint( QPainter::Antialiasing, true );
	const QColor ink( wwSkinColor( "accent" ) );
	p.setPen( Qt::NoPen );
	p.setBrush( ink );

	// a head: taller than wide, which is what separates it from a plain circle
	p.drawEllipse( QRectF( 2.5, 1.0, 11.0, 14.0 ) );

	// eyes and a mouth, punched out
	p.setCompositionMode( QPainter::CompositionMode_Clear );
	p.setBrush( Qt::black );
	p.drawEllipse( QRectF( 5.0, 5.0, 2.2, 2.6 ) );
	p.drawEllipse( QRectF( 8.8, 5.0, 2.2, 2.6 ) );
	p.drawRoundedRect( QRectF( 5.4, 10.2, 5.2, 1.6 ), 0.8, 0.8 );
	p.end();
	return QIcon( pm );
}

/*! ---- What the ROW STRIP's glyphs say on hover ------------------------------
 *
 *  One short sentence per (glyph, state), in the vocabulary of the row menu that
 *  offers the same marks — "Use as Skeleton for Loaded files" and this are two
 *  ways to reach one flag, and a reader should not have to notice they are.
 *
 *  The INERT wordings matter most and are the reason this is state-aware rather
 *  than one string per glyph. A glyph drawn faded and dead to the mouse raises
 *  exactly one question, and the tooltip is the only place that answers it: the
 *  primary already IS what these marks nominate, so there is nothing to set.
 *
 *  The eye and the disc are NOT here. They are shared with the Block List's
 *  visibility column and live in WwGlyphs with their drawings.
 */
static QString loadedNifArrowTip( bool primary )
{
	return primary
		? QObject::tr( "The primary document — the one being edited" )
		: QObject::tr( "Make this the primary document" );
}

static QString loadedNifSkeletonTip( bool marked, bool inert )
{
	if ( inert )
		return marked
			? QObject::tr( "The marked skeleton; unmark it from the row menu" )
			: QObject::tr( "The primary is the skeleton unless another row is marked" );
	return marked
		? QObject::tr( "The skeleton for Loaded files — click to unmark it" )
		: QObject::tr( "Use as the skeleton for Loaded files — only one at a time" );
}

static QString loadedNifWeaponTip( bool marked, bool inert )
{
	if ( inert )
		return QObject::tr( "Weapon parts merge onto a target, so this does not apply here" );
	return marked
		? QObject::tr( "A weapon part — click to unmark it" )
		: QObject::tr( "Use as a weapon part, to merge onto a target's WEAPON bone" );
}

static QString loadedNifFollowTip( bool marked, bool inert )
{
	if ( inert )
		return QObject::tr( "The primary is what the others follow, so this does not apply here" );
	return marked
		? QObject::tr( "Following the skeleton's pose — click to stop" )
		: QObject::tr( "Follow the skeleton's pose" );
}

//! The one slot that is drawn only when it is set, so it only ever says this.
static QString loadedNifFaceDonorTip()
{
	return QObject::tr( "The faceBones donor the rigging steps read" );
}

static QPixmap skeletonMarkPixmap( const QColor & ink )
{
	const int s = 16;
	QPixmap pm( s, s );
	pm.fill( Qt::transparent );
	QPainter p( &pm );
	p.setRenderHint( QPainter::Antialiasing, true );
	p.setPen( Qt::NoPen );
	p.setBrush( ink );

	// cranium
	p.drawEllipse( QRectF( 2.0, 1.5, 12.0, 10.0 ) );
	// jaw, narrower than the cranium so the silhouette reads as a skull
	p.drawRoundedRect( QRectF( 5.0, 9.5, 6.0, 4.5 ), 1.4, 1.4 );

	// sockets and the tooth gap are punched out, so the glyph works on any row
	// background
	p.setCompositionMode( QPainter::CompositionMode_Clear );
	p.setBrush( Qt::black );
	p.drawEllipse( QRectF( 4.0, 4.2, 3.6, 3.8 ) );
	p.drawEllipse( QRectF( 8.4, 4.2, 3.6, 3.8 ) );
	p.drawRect( QRectF( 7.6, 10.8, 0.9, 3.2 ) );
	p.end();
	return pm;
}

static QIcon skeletonMarkIcon()
{
	return QIcon( skeletonMarkPixmap( QColor( wwSkinColor( "accent" ) ) ) );
}

/*! A small handgun, for a row marked as a weapon part.
 *
 *  Third of the row marks and drawn to the same rules as the other two — the
 *  skin's accent colour, no literals, legible at 16 px, features punched out so
 *  it reads on any row background. A raked grip under a flat slide is what makes
 *  a 16 px silhouette read as a gun rather than as a bracket; a skull and a face
 *  are both round, so the straight lines here also keep the three apart at a
 *  glance.
 */
static QPixmap weaponMarkPixmap( const QColor & ink )
{
	/* Hand-drawn by the user (2026-08-11, Downloads/Gun.png, revision 2) and
	 * embedded verbatim as a 16x16 alpha mask: the art is his pixels â
	 * including the antialiased edges â and only the ink is the skin's, so
	 * lit and dim come from one drawing and no redraw reinterprets the shape. */
	static const unsigned char mask[16][16] = {
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
		{   0,   0,  50,  50,  50,  50,  50,  50,  50,  50,  50,  50,  50,  50,  40,  10 },
		{  10,  40, 205, 205, 205, 205, 205, 205, 205, 205, 205, 205, 205, 205, 164,  40 },
		{  40, 164, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 205,  50 },
		{  10,  40, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 205,  50 },
		{   0,   0, 205, 205, 205, 205, 215, 174,  91,  91, 215, 255, 255, 245, 174,  40 },
		{   0,   0,  50,  50,  50,  50,  91, 134,  81,  91, 215, 255, 255, 245,  81,  10 },
		{   0,   0,   0,   0,   0,   0,  10,  61, 134, 164, 205, 245, 255, 245,  81,  10 },
		{   0,   0,   0,   0,   0,   0,   0,  10,  40,  50,  91, 215, 255, 245, 174,  40 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,  50, 205, 255, 255, 205,  50 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,  40, 205, 245, 255, 205,  50 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,  40, 174, 205, 205, 164,  40 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,  10,  40,  50,  50,  40,  10 },
		{   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
	};
	QImage img( 16, 16, QImage::Format_ARGB32 );
	for ( int y = 0; y < 16; y++ )
		for ( int x = 0; x < 16; x++ )
			img.setPixel( x, y, qRgba( ink.red(), ink.green(), ink.blue(), mask[y][x] ) );
	return QPixmap::fromImage( img );
}

/*! A row that FOLLOWS the skeleton's pose: a BONE, paired with the skull two
 *  slots left â that one IS the skeleton, this one follows it.
 *
 *  Symmetric dog-bone: two knobs at EACH end of a waisted shaft. The first
 *  bone put two lobes at one end and one at the other, and the asymmetry read
 *  as anatomy nobody asked for; end-to-end symmetry is the fix, and the waist
 *  staying visibly narrower than the knob pairs is what keeps it a bone
 *  rather than a capsule. */
static QPixmap poseFollowPixmap( const QColor & ink )
{
	const int s = 16;
	QPixmap pm( s, s );
	pm.fill( Qt::transparent );
	QPainter p( &pm );
	p.setRenderHint( QPainter::Antialiasing, true );

	p.setPen( QPen( ink, 2.6, Qt::SolidLine, Qt::RoundCap ) );
	p.drawLine( QPointF( 5.0, 11.0 ), QPointF( 11.0, 5.0 ) );
	p.setPen( Qt::NoPen );
	p.setBrush( ink );
	p.drawEllipse( QPointF( 3.4, 9.6 ), 2.0, 2.0 );
	p.drawEllipse( QPointF( 6.4, 12.6 ), 2.0, 2.0 );
	p.drawEllipse( QPointF( 9.6, 3.4 ), 2.0, 2.0 );
	p.drawEllipse( QPointF( 12.6, 6.4 ), 2.0, 2.0 );
	p.end();
	return pm;
}

/*! The row arrow: a plain right-pointing triangle, drawn rather than taken from
 *  the platform style so it follows the skin like every other glyph in the strip.
 *  Takes its ink because it is painted twice over — accent for the primary,
 *  inert grey for every other loaded document. */
static QPixmap loadedNifArrowPixmap( const QColor & ink )
{
	const int s = LoadedNifArrowWidth;
	QPixmap pm( s, s );
	pm.fill( Qt::transparent );
	QPainter p( &pm );
	p.setRenderHint( QPainter::Antialiasing, true );
	p.setPen( Qt::NoPen );
	p.setBrush( ink );
	QPolygonF tip;
	tip << QPointF( s * 0.32, s * 0.16 ) << QPointF( s * 0.80, s * 0.50 )
	    << QPointF( s * 0.32, s * 0.84 );
	p.drawPolygon( tip );
	p.end();
	return pm;
}

static QIcon weaponMarkIcon()
{
	return QIcon( weaponMarkPixmap( QColor( wwSkinColor( "accent" ) ) ) );
}

static QIcon poseFollowMarkIcon()
{
	return QIcon( poseFollowPixmap( QColor( wwSkinColor( "accent" ) ) ) );
}

//! One wording for the pose-follow mark, shared by both row menus.
static QString poseFollowTip()
{
	return QObject::tr( "Re-anchor this file's skinned geometry to the skeleton's bones by "
		"NAME, live, so it moves when the skeleton is posed. Nothing is merged and nothing is "
		"written into this file; unmark to put it back on its own bones. The skeleton is the "
		"skull-marked file, or the primary when the primary has a bone hierarchy." );
}

//! One wording for the weapon mark, so both row menus say the same thing.
static QString weaponMarkTip()
{
	return QObject::tr( "Merging this file into a document that has a WEAPON bone hangs it off "
		"that bone instead of the root, so it lands in the hand. Mark the base weapon NIF and "
		"every part you want on it — several rows at once — and merge them onto the rig in row "
		"order. Any parts may be combined; the merge reports what it notices and refuses "
		"nothing." );
}

static int sessionSceneParent( const NifModel * nif, int block )
{
	int found = -1;
	for ( int parent = 0; parent < nif->getBlockCount(); parent++ ) {
		QModelIndex iParent = nif->getBlockIndex( parent );
		if ( !nif->blockInherits( iParent, "NiNode" )
			|| !nif->getLinkArray( iParent, "Children" ).contains( block ) )
			continue;
		if ( found >= 0 )
			return -2;
		found = parent;
	}
	return found;
}

static bool sessionAbsoluteWorld( const NifModel * nif, int block, Transform & world )
{
	QVector<int> chain;
	QSet<int> seen;
	for ( int current = block; nif->isValidBlockNumber( current ) && !seen.contains( current ); ) {
		seen << current;
		if ( !nif->blockInherits( nif->getBlockIndex( current ), "NiAVObject" ) )
			return false;
		chain << current;
		int parent = sessionSceneParent( nif, current );
		if ( parent == -2 )
			return false;
		current = parent;
	}
	if ( chain.isEmpty() )
		return false;
	world = Transform();
	for ( int i = chain.size() - 1; i >= 0; i-- )
		world = world * Transform( nif, nif->getBlockIndex( chain.at( i ) ) );
	return true;
}

//! Flatten FO4 BSTriShape geometry from a secondary document into world-space
//! triangles. This is preview-only: materials, picking and NIF ownership remain
//! with the document that owns the model.
static QVector<Vector3> sessionDocumentTriangleSoup( const NifModel * nif )
{
	QVector<Vector3> soup;
	if ( !nif )
		return soup;
	for ( int block = 0; block < nif->getBlockCount(); block++ ) {
		QModelIndex shape = nif->getBlockIndex( block );
		if ( !nif->blockInherits( shape, "BSTriShape" ) )
			continue;
		QModelIndex vertices = nif->getIndex( shape, "Vertex Data" );
		QModelIndex triangles = nif->getIndex( shape, "Triangles" );
		if ( !vertices.isValid() || !triangles.isValid() )
			continue;
		Transform world;
		if ( !sessionAbsoluteWorld( nif, block, world ) )
			world = Transform( nif, shape );
		QVector<Vector3> points;
		points.reserve( nif->rowCount( vertices ) );
		for ( int vertex = 0; vertex < nif->rowCount( vertices ); vertex++ )
			points << ( world * nif->get<Vector3>( nif->getIndex( nif->getIndex( vertices, vertex ), "Vertex" ) ) );
		for ( int triangle = 0; triangle < nif->rowCount( triangles ); triangle++ ) {
			Triangle t = nif->get<Triangle>( nif->getIndex( triangles, triangle ) );
			if ( t.v1() >= points.size() || t.v2() >= points.size() || t.v3() >= points.size() )
				continue;
			soup << points.at( t.v1() ) << points.at( t.v2() ) << points.at( t.v3() );
		}
	}
	return soup;
}

//! A one-cell editor used by the Block List.  Unlike the general value
//! delegate, it lets us validate unique node names and update animation
//! references as one undoable operation before the edit is accepted.
class BlockListRenameEdit final : public QLineEdit
{
public:
	explicit BlockListRenameEdit( QWidget * parent ) : QLineEdit( parent ) {}

	std::function<bool( const QString & )> commitRename;

	void cancel()
	{
		if ( finished ) return;
		finished = true;
		hide();
		deleteLater();
	}

protected:
	void keyPressEvent( QKeyEvent * event ) override
	{
		if ( event->key() == Qt::Key_Escape ) {
			cancel();
			event->accept();
			return;
		}
		if ( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ) {
			acceptRename();
			event->accept();
			return;
		}
		QLineEdit::keyPressEvent( event );
	}

	void focusOutEvent( QFocusEvent * event ) override
	{
		QLineEdit::focusOutEvent( event );
		if ( !finished && !committing ) acceptRename();
	}

private:
	void acceptRename()
	{
		if ( finished || committing ) return;
		committing = true;
		const bool accepted = !commitRename || commitRename( text() );
		committing = false;
		if ( accepted ) {
			finished = true;
			hide();
			deleteLater();
		} else {
			QTimer::singleShot( 0, this, [this]() {
				if ( !finished ) {
					show();
					setFocus( Qt::OtherFocusReason );
					selectAll();
				}
			} );
		}
	}

	bool finished = false;
	bool committing = false;
};

/* propagateSceneObjectName lived here and was identical, line for line, to
 * tlPropagateNodeName in meshtools.cpp. Both are now wwPropagateNodeName,
 * declared in spells/blocks.h — see there for why the palette is matched by
 * link before name.
 */

static bool renameSceneObjectInline( NifModel * nif, const QModelIndex & block,
	const QString & requestedName, QString * error, int * updatedReferences )
{
	if ( error ) error->clear();
	if ( updatedReferences ) *updatedReferences = 0;
	if ( !nif || !block.isValid() || !nif->blockInherits( block, "NiAVObject" ) ) {
		if ( error ) *error = QObject::tr( "This block has no unique scene-object Name to rename." );
		return false;
	}

	const QString newName = requestedName.trimmed();
	const QString oldName = nif->resolveString( block, "Name" );
	if ( newName == oldName ) return true;
	if ( newName.isEmpty() ) {
		if ( error ) *error = QObject::tr( "A scene-object name cannot be empty." );
		return false;
	}

	const int nodeNumber = nif->getBlockNumber( block );
	for ( int b = 0; b < nif->getBlockCount(); b++ ) {
		if ( b == nodeNumber ) continue;
		QModelIndex other = nif->getBlockIndex( b );
		if ( nif->blockInherits( other, "NiAVObject" )
			&& nif->resolveString( other, "Name" ).compare( newName, Qt::CaseInsensitive ) == 0 ) {
			if ( error ) *error = QObject::tr(
				"Another scene object already uses the name '%1'. Choose a unique name." ).arg( newName );
			return false;
		}
	}

	int fixes = 0;
	const bool saved = nifSnapshotOp( nif, QObject::tr( "Rename node to %1" ).arg( newName ), [&]() {
		nif->assignString( block, "Name", newName );
		fixes = wwPropagateNodeName( nif, nodeNumber, oldName, newName );
	} );
	if ( !saved ) {
		if ( error ) *error = QObject::tr( "The rename could not be added to the undo history." );
		return false;
	}
	if ( updatedReferences ) *updatedReferences = fixes;
	return true;
}

} // namespace

/*! A Loaded NIFs workspace member without any window, viewport, or views.
 *
 * Explicitly enrolled donors used to be full hidden NifSkope windows; each one
 * constructed a complete main-window UI and a GL viewport it never showed.
 * This data-only layer keeps just the parsed model plus enough source identity
 * to reload it into a real window if the user promotes it to primary. Because
 * a background document has no editing UI, its model can never become dirty,
 * so promotion may safely re-parse from the original source.
 */
class BackgroundNifDocument
{
public:
	BackgroundNifDocument()
	{
		nif = new NifModel;
		// Batch background parses must never raise modal message boxes.
		nif->setMessageMode( BaseModel::MSG_TEST );
		/* A background document used to be read-only by assumption — no editing
		 * UI, therefore never dirty. The workspace breaks that: posing, syncing
		 * and freezing edit every loaded document, and NifModel::undoStack was
		 * created in exactly one place, NifSkope's constructor, so these had no
		 * undo at all. One each, owned here since this is not a QObject.
		 */
		nif->undoStack = new QUndoStack;
	}

	~BackgroundNifDocument()
	{
		sessionBackgroundDocuments.removeAll( this );
		delete nif->undoStack;
		delete nif;
	}

	//! Remember the bytes as loaded, so there is always a way back that does not
	//! depend on the source still being reachable, or on every edit having had a
	//! command behind it.
	void captureLoadedState()
	{
		pristine.clear();
		QBuffer buf( &pristine );
		if ( buf.open( QIODevice::WriteOnly ) )
			nif->save( buf );
	}

	/*! Put the document back exactly as it was loaded.
	 *
	 * Re-parsing the pristine bytes rather than unwinding the undo stack, because
	 * the two are not equivalent: an edit made without a command has no undo, and
	 * re-entering a value by hand does not restore the file — the header string
	 * table only grows, so a name set and set back leaves an orphan behind and
	 * the bytes differ (measured: 765798 against 765774). Re-parsing cannot have
	 * that problem.
	 */
	bool revertToLoaded()
	{
		if ( pristine.isEmpty() )
			return false;
		QBuffer buf( &pristine );
		if ( !buf.open( QIODevice::ReadOnly ) )
			return false;
		const bool ok = nif->load( buf );
		nif->undoStack->clear();
		return ok;
	}

	/*! This document has never been written anywhere — it was made, not loaded.
	 *
	 *  A generated faceBones NIF exists only here until someone saves it, and
	 *  `isModified` cannot see that: it compares against the bytes loaded from
	 *  disk, and there are none, so it would answer "unmodified" and the close
	 *  path would delete the thing without asking. Set at creation, cleared by
	 *  markSaved().
	 */
	bool unsavedInMemory = false;

	//! Written somewhere: the current bytes become the new "as loaded" state.
	void markSaved()
	{
		captureLoadedState();
		unsavedInMemory = false;
	}

	/*! true when the USER changed something, or there is no file behind it.
	 *
	 *  Bytes alone are not enough, and reading them as "modified" painted every
	 *  freshly opened NIF red: the workspace POSES loaded documents — that is why
	 *  they were given undo stacks in the first place — so the model stops
	 *  matching the file the moment a scene is built, without anybody editing
	 *  anything.
	 *
	 *  So both are required: the undo stack has to be dirty, which is what a user
	 *  action looks like, AND the bytes have to actually differ, which is what
	 *  rules out a command that was pushed and undone again. Posing satisfies
	 *  neither on its own.
	 */
	bool isModified() const
	{
		if ( unsavedInMemory )
			return true;
		if ( !nif || !nif->undoStack || nif->undoStack->isClean() )
			return false;
		if ( pristine.isEmpty() )
			return false;
		QByteArray now;
		QBuffer buf( &now );
		if ( !buf.open( QIODevice::WriteOnly ) || !nif->save( buf ) )
			return false;
		return now != pristine;
	}

	QString displayName() const
	{
		QString name = QFileInfo( currentFile ).fileName();
		return name.isEmpty() ? QObject::tr( "Untitled" ) : name;
	}

	bool selectedInWorkspace() const
	{
		return sessionPreviewVisible && !sessionPreviewUnloaded;
	}

	NifModel * nif = nullptr;
	//! The file exactly as parsed, for revertToLoaded().
	QByteArray pristine;
	//! Display path: an absolute loose-file path or a "[Game]/meshes/..." label.
	QString currentFile;
	int configuredResourceGame = -1;
	QString configuredResourcePath;
	//! The visible window whose workspace this document belongs to.
	NifSkope * workspaceRoot = nullptr;
	bool sessionPreviewVisible = false;
	bool sessionPreviewUnloaded = false;
	//! Draw this one translucent — visible for placing things against, without
	//! competing with whatever is being worked on.
	bool sessionPreviewGhost = false;
};

static const QHash<QString, QString> migrateTo1_2 = {
		{ "Export Settings/export_culling", "Export Settings/Export Culling" },
		{ "auto sanitize", "File/Auto Sanitize" },
		{ "last load", "File/Last Load" }, { "last save", "File/Last Save" },
		{ "fsengine/archives", "FSEngine/Archives" },
		{ "enable animations", "GLView/Enable Animations" }, { "LOD/LOD Level", "GLView/LOD Level" },
		{ "loop animation", "GLView/Loop Animation" }, { "perspective", "GLView/Perspective" },
		{ "play animation", "GLView/Play Animation" }, { "switch animation", "GLView/Switch Animation" },
		{ "view action", "GLView/View Action" },
		{ "JPEG/Quality", "JPEG/Quality" },
		{ "Render Settings/Anti Aliasing", "Render Settings/Anti Aliasing" }, { "Render Settings/Background", "Render Settings/Background" },
		{ "Render Settings/Cull Expression", "Render Settings/Cull Expression" }, { "Render Settings/Cull Nodes By Name", "Render Settings/Cull Nodes By Name" },
		{ "Render Settings/Cull Non Textured", "Render Settings/Cull Non Textured" }, { "Render Settings/Draw Axes", "Render Settings/Draw Axes" },
		{ "Render Settings/Draw Collision Geometry", "Render Settings/Draw Collision Geometry" }, { "Render Settings/Draw Constraints", "Render Settings/Draw Constraints" },
		{ "Render Settings/Draw Furniture Markers", "Render Settings/Draw Furniture Markers" }, { "Render Settings/Draw Nodes", "Render Settings/Draw Nodes" },
		{ "Render Settings/Enable Shaders", "Render Settings/Enable Shaders" }, { "Render Settings/Foreground", "Render Settings/Foreground" },
		{ "Render Settings/Highlight", "Render Settings/Highlight" },
		{ "Render Settings/Show Hidden Objects", "Render Settings/Show Hidden Objects" }, { "Render Settings/Show Stats", "Render Settings/Show Stats" },
		{ "Render Settings/Texture Alternatives", "Render Settings/Texture Alternatives" }, { "Render Settings/Texture Folders", "Render Settings/Texture Folders" },
		{ "Render Settings/Texturing", "Render Settings/Texturing" }, { "Render Settings/Up Axis", "Render Settings/Up Axis" },
		{ "Settings/Language", "Settings/Language" }, { "Settings/Startup Version", "Settings/Startup Version" },
		{ "hide condition zero", "UI/Hide Mismatched Rows" }, { "realtime condition updating", "UI/Realtime Condition Updating" },
		{ "XML Checker/Directory", "XML Checker/Directory" }, { "XML Checker/Recursive", "XML Checker/Recursive" },
		{ "XML Checker/Threads", "XML Checker/Threads" }, { "XML Checker/check kf", "XML Checker/Check KF" },
		{ "XML Checker/check kfm", "XML Checker/Check KFM" }, { "XML Checker/check nif", "XML Checker/Check NIF" },
		{ "XML Checker/report errors only", "XML Checker/Report Errors Only" },
		{ "import-export/3ds/File Name", "Import-Export/3DS/File Name" }, { "import-export/obj/File Name", "Import-Export/OBJ/File Name" },
		{ "spells/Block/Remove By Id/match expression", "Spells/Block/Remove By Id/Match Expression" },
		{ "last texture path", "Spells/Texture/Choose/Last Texture Path" },
		{ "spells/Texture/Export Template/Antialias", "Spells/Texture/Export Template/Antialias" },
		{ "spells/Texture/Export Template/File Name", "Spells/Texture/Export Template/File Name" },
		{ "spells/Texture/Export Template/Image Size", "Spells/Texture/Export Template/Image Size" },
		{ "spells/Texture/Export Template/Wire Color", "Spells/Texture/Export Template/Wire Color" },
		{ "spells/Texture/Export Template/Wrap Mode", "Spells/Texture/Export Template/Wrap Mode" },
		{ "version", "Version" }
};

static const QHash<QString, QString> migrateTo2_0 = {
		{ "Export Settings/Export Culling", "Export Settings/Export Culling" },
		{ "File/Recent File List", "File/Recent File List" },
		{ "File/Auto Sanitize", "File/Auto Sanitize" },
		{ "File/Last Load", "File/Last Load" }, { "File/Last Save", "File/Last Save" },
		{ "FSEngine/Archives", "FSEngine/Archives" },
		{ "Render Settings/Anti Aliasing", "Render Settings/Anti Aliasing" },
		{ "Render Settings/Texturing", "Render Settings/Texturing" },
		{ "Render Settings/Enable Shaders", "Render Settings/Enable Shaders" },
		{ "Render Settings/Background", "Render Settings/Background" },
		{ "Render Settings/Foreground", "Render Settings/Foreground" },
		{ "Render Settings/Highlight", "Render Settings/Highlight" },
		{ "Render Settings/Texture Alternatives", "Render Settings/Texture Alternatives" },
		{ "Render Settings/Texture Folders", "Render Settings/Texture Folders" },
		{ "Render Settings/Up Axis", "Render Settings/Up Axis" },
		{ "Settings/Language", "Settings/Language" }, { "Settings/Startup Version", "Settings/Startup Version" },
};

QStringList NifSkope::fileExtensions()
{
	QStringList fileExts;
	for ( int i = 0; i < filetypes.size(); i++ ) {
		fileExts << filetypes.at( i ).second;
	}

	return fileExts;
}

QString NifSkope::fileFilter( const QString & ext )
{
	QString filter;

	for ( int i = 0; i < filetypes.size(); i++ ) {
		auto& ft = filetypes.at(i);
		if ( ft.second == ext )
			filter = QString( "%1 (*.%2)" ).arg( ft.first ).arg( ft.second );
	}

	return filter;
}

QString NifSkope::fileFilters( bool allFiles )
{
	QStringList filters;

	if ( allFiles ) {
		filters << QString( "All Files (*.%1)" ).arg( fileExtensions().join( " *." ) );
	}

	for ( int i = 0; i < filetypes.size(); i++ ) {
		filters << QString( "%1 (*.%2)" ).arg( filetypes.at( i ).first ).arg( filetypes.at( i ).second );
	}

	return filters.join( ";;" );
}


/*
 * main GUI window
 */

void wwStartupMark( const char * stage );	// main.cpp (lane STARTSPEED1)

NifSkope::NifSkope( bool background )
	: QMainWindow(), ui( new Ui::MainWindow )
{
	backgroundWorkspaceDocument = background;

	/* PLACE A HEADLESS WINDOW BEFORE ANYTHING CAN CREATE A NATIVE ONE
	 * (bungo 2026-09-09: "Agent is launching nifskope on my main monitor,
	 * which is a no no").
	 *
	 * Doing it in createWindow alone was too late, and it was MEASURED too
	 * late: an EnumWindows probe at 25 ms saw a 426x306 OPAQUE window of this
	 * process on the PRIMARY monitor at t=371 ms -- Qt's default geometry,
	 * class Qt6111QWindowIcon, the application title and no filename -- which
	 * was gone by t=1403 ms and replaced by the real window, class
	 * Qt6111QWindowOwnDCIcon, at the asked-for place with layered alpha 0. The
	 * class change is the tell: the Windows plugin picks the window class by
	 * whether the surface needs its own DC, so realising the GL container
	 * (createWindowContainer, below) destroys the first native window and
	 * creates a second. The first one was created and shown while this widget
	 * still had its default geometry, because createWindow does not touch it
	 * until this constructor has returned.
	 *
	 * Setting the geometry and the opacity HERE means whatever native window
	 * is created carries them from birth. createWindow applies them again,
	 * because restoreUi()'s restoreGeometry() overwrites both. */
	if ( !background )
		wwPlaceHeadlessWindow( this );

	// Init UI
	ui->setupUi( this );
	wwStartupMark( "widgets: setupUi" );
	// The native GL container and the specialist tree views accept their own
	// drops, but blank chrome/toolbar areas otherwise have no accepting ancestor.
	// The application event filter resolves an external .nif back to this window.
	setAcceptDrops( true );

	for ( const auto & s : QStyleFactory::keys() ) {
		ui->mTheme->addAction( s )->setCheckable( true );
	}

	if ( !backgroundWorkspaceDocument ) {
		qApp->installEventFilter( this );
		applicationEventFilterInstalled = true;
	}

	// Init Dialogs

	if ( !options )
		options = new SettingsDialog;

	// Migrate settings from older versions of NifSkope
	migrateSettings();

	// Update Settings struct from registry
	updateSettings();

	// Create models
	/* ********************** */

	nif = new NifModel( this );
	proxy = new NifProxyModel( this );
	proxy->setModel( nif );

	nifEmpty = new NifModel( this );
	proxyEmpty = new NifProxyModel( this );

	nif->setMessageMode( BaseModel::MSG_USER );

	// Setup QUndoStack
	nif->undoStack = new QUndoStack( this );

	indexStack = new QUndoStack( this );

	// Setup Window Modified on data change
	connect( nif, &NifModel::dataChanged, [this]( const QModelIndex &, const QModelIndex & ) {
		// Only if UI is enabled (prevents asterisk from flashing during save/load)
		const bool becameDirty = !isWindowModified() && !windowTitle().isEmpty() && isEnabled();
		if ( !windowTitle().isEmpty() && isEnabled() )
			setWindowModified( true );
		// Editing the primary cannot change its secondary preview geometry. Only
		// refresh tab labels here; rebuilding every open mesh per vertex edit
		// would make transforms and paint strokes unnecessarily expensive.
		if ( becameDirty )
			for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
				if ( document && ( !document->backgroundWorkspaceDocument || document->isVisible() ) )
					document->rebuildDocumentTabs();
	} );

	kfm = new KfmModel( this );
	kfmEmpty = new KfmModel( this );
	hkx = new HkxModel( this );	// (lane HKXEDIT1)
	hkxEmpty = new HkxModel( this );

	book = SpellBookPtr( new SpellBook( nif, QModelIndex(), this, SLOT( select( const QModelIndex & ) ) ) );

	// Setup Views
	/* ********************** */

	// Block List
	list = ui->list;
	list->setHeader( new BlockListHeader( list ) );
	list->setModel( proxy );
	list->setSortingEnabled( false );
	/* A block row's Value cell resolves through buddy() to that block's Name, a
	 * tStringIndex in any Bethesda file — so spEditStringIndex matched every row
	 * and drew its txt icon down the whole column, and the model rendered every
	 * one of them as "Cube [1]", where 1 is the header string-table index. Four
	 * different blocks sharing a name therefore all showed [1], which reads as an
	 * id that never updates. Both off here; Block Details keeps both.
	 */
	/* The third argument after those two is the VISIBILITY COLUMN: the Block
	 * List paints WwVisCol as the eye and the see-through disc. Block Details
	 * gets its own delegate instance without it, and hides that column too. */
	list->setItemDelegate( nif->createDelegate( this, book, true, true, true ) );
	/* NO EDIT TRIGGERS. Qt's default DoubleClicked|SelectedClicked opened the
	 * delegate's editor on the same double-click that starts the inline rename —
	 * two editors on one cell, and the delegate's is an integer spin over the raw
	 * string INDEX, which is what "I can only edit the node number" was. Renaming
	 * here goes through renameBlockListIndex, which edits the resolved string and
	 * carries it into palettes and controller sequences.
	 */
	list->setEditTriggers( QAbstractItemView::NoEditTriggers );
	list->installEventFilter( this );
	// 48, not the 44 the field views use: the visibility column is the last
	// section, and both glyphs have to stay whole when the panel is folded
	// right down.
	list->header()->setMinimumSectionSize( WwGlyphs::stripWidth( WwGlyphs::VisSlotCount ) );
	list->header()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
	list->header()->setStretchLastSection( true );
	list->header()->resizeSection( NifModel::NameCol, 140 );
	list->header()->resizeSection( NifModel::ValueCol, 80 );
	list->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	list->setMinimumWidth( 1 );
	// Wave 169: Lock Vis column compact (~stripWidth+6, Fixed), keep Block readable (>=65% below 240px, hide Name below 210px)
	class WwFitListColumnsFilter final : public QObject {
	public:
		QPointer<QTreeView> view;
		QPointer<NifModel> nifModel;
		bool autoHidName = false;
		WwFitListColumnsFilter( QTreeView * v, NifModel * m ) : QObject( v ), view( v ), nifModel( m ) {
			if ( v && v->viewport() ) v->viewport()->installEventFilter( this );
		}
		void fit() {
			if ( !view || !view->viewport() || !view->header() ) return;
			QHeaderView * hdr = view->header();
			const int vw = view->viewport()->width();
			if ( vw <= 80 ) return;
			hdr->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
			const bool isList = ( view->model() == nifModel );
			const int blockCol = isList ? int( NifModel::NameCol ) : 0;
			const int nameCol = isList ? int( NifModel::ValueCol ) : 1;
			const int visCol = isList ? int( NifModel::WwVisCol ) : 2;
			const int visW = WwGlyphs::stripWidth( WwGlyphs::VisSlotCount ) + 6;
			hdr->setMinimumSectionSize( qMin( 36, visW ) );
			if ( visCol < hdr->count() && !hdr->isSectionHidden( visCol ) ) {
				hdr->setSectionResizeMode( visCol, QHeaderView::Fixed );
				hdr->resizeSection( visCol, visW );
				hdr->setStretchLastSection( false );
			}
			const int avail = qMax( 60, vw - ( ( visCol < hdr->count() && !hdr->isSectionHidden( visCol ) ) ? visW : 0 ) );
			if ( nameCol < hdr->count() ) {
				if ( vw < 210 ) {
					if ( !view->isColumnHidden( nameCol ) ) {
						view->setColumnHidden( nameCol, true );
						autoHidName = true;
					}
				} else if ( autoHidName ) {
					view->setColumnHidden( nameCol, false );
					autoHidName = false;
				}
			}
			const bool nameVis = ( nameCol < hdr->count() && !view->isColumnHidden( nameCol ) );
			if ( !nameVis ) {
				hdr->setSectionResizeMode( blockCol, QHeaderView::Stretch );
			} else if ( vw < 240 || hdr->length() > vw ) {
				hdr->setSectionResizeMode( blockCol, QHeaderView::Interactive );
				hdr->setSectionResizeMode( nameCol, QHeaderView::Stretch );
				const int blockW = qMax( 72, ( avail * 65 ) / 100 );
				hdr->resizeSection( blockCol, blockW );
				// Name column uses QHeaderView::Stretch so Block + Name + Vis always fills 100% width
				(void)blockW;
				(void)avail;
			} else {
				// Wave 187: a WIDER panel left the slack empty right of Vis (Fixed, so no stretch last section)
				// while names were cut ("CharacterB...") -- the slack goes to Name, Vis stays at the right edge.
				// Wave 205: Stretch mode on Name keeps Vis pinned to the right edge on both dock resize and column drag
				hdr->setSectionResizeMode( blockCol, QHeaderView::Interactive );
				hdr->setSectionResizeMode( nameCol, QHeaderView::Stretch );
			}
		}
		bool eventFilter( QObject * obj, QEvent * ev ) override {
			if ( view && obj == view->viewport() && ( ev->type() == QEvent::Resize || ev->type() == QEvent::Show ) )
				fit();
			return false;
		}
	};
	new WwFitListColumnsFilter( list, nif );

	// Block-list multi-selection (Blender-style): Shift/Ctrl-click several blocks.
	// Row colours come from NifModel BackgroundRole (active #FFA040 / secondary
	// #FF602A), which the delegate prefers over the selection highlight.
	list->setSelectionMode( QAbstractItemView::ExtendedSelection );
	list->setSelectionBehavior( QAbstractItemView::SelectRows );
	wireBlockListSelection();
	wireBlockListVisibility();

	/* Drag rows onto a NiNode to re-parent (Blender's Outliner). Both halves hang
	 * off NifTreeView hooks, NOT an event filter: a drag event sent to the
	 * viewport reaches no filter at all — not the object's, not the
	 * application's — which cost a build to find out. Qt routes viewport drag
	 * events to the VIEW's handlers, so overriding those is both the path a real
	 * drag takes and the one a synthetic event can reach.
	 *
	 * setDropIndicatorShown(false) because Qt's indicator is drawn by
	 * QAbstractItemView::dragMoveEvent, which we never reach: it asks the model
	 * canDropMimeData() first and NifModel does not implement it. The highlight
	 * is served through the model instead (NifModel::dropTargetBlock), the same
	 * way the multi-selection colours are, so it follows the row through the
	 * proxy and survives a list/hierarchy switch.
	 */
	list->setDragEnabled( true );
	list->setAcceptDrops( true );
	list->setDropIndicatorShown( false );
	list->setDragDropMode( QAbstractItemView::DragDrop );
	list->startBlockDrag = [this]() { return startBlockListDrag(); };
	list->blockDropEvent = [this]( QEvent * e ) { return blockListDragEvent( e ); };
	list->wwBlankClicked = [this]() { wwClearBlockListSelection(); };

	/* Where the pointer is, asked when a spell runs. Paste follows it: over a row
	 * it pastes into that row, over the blank space below the rows it pastes with
	 * no parent at all.
	 *
	 * CAPTURES NOTHING, on purpose. There is one probe slot for the whole
	 * application and every document window used to register its own `this` into
	 * it — so the last window opened owned the slot, its probe declined whenever
	 * it was not the active window, and paste in any OTHER window silently fell
	 * back to selection-based. (It also left a dead `this` in the slot when that
	 * window closed.) A stateless probe asks every open document instead, so
	 * whichever block list is under the pointer answers regardless of the order
	 * the windows were opened in.
	 */
	installBlockListHoverProbe();

	// Compact recursive filter for both hierarchy and flat Block List modes.
	// Parents stay visible when any descendant matches; search is deliberately
	// view-only and never changes the NIF or object selection.
	QWidget * blockNavigation = new QWidget( ui->dockWidgetContents_4 );
	blockNavigation->setObjectName( QStringLiteral( "BlockListToolbar" ) );
	QVBoxLayout * blockNavigationCol = new QVBoxLayout( blockNavigation );
	blockNavigationCol->setContentsMargins( 0, 0, 0, 0 );
	blockNavigationCol->setSpacing( 3 );
	QHBoxLayout * blockSearchRow = new QHBoxLayout();
	blockSearchRow->setContentsMargins( 0, 0, 0, 0 );
	blockSearchRow->setSpacing( 3 );
	QHBoxLayout * blockNavigationLayout = new QHBoxLayout();
	blockNavigationLayout->setContentsMargins( 0, 0, 0, 0 );
	blockNavigationLayout->setSpacing( 3 );
	const QColor navIconColor( 210, 210, 214 );
	blockListBack = new QToolButton( blockNavigation );
	blockListBack->setAutoRaise( true );
	blockListBack->setFixedSize( 22, 22 );
	blockListBack->setIcon( tlMakeIcon( QStringLiteral( "chevron_left" ), navIconColor ) );
	blockListBack->setToolTip( tr( "Previous selected block" ) );
	blockListBack->setAccessibleName( tr( "Previous selected block" ) );
	blockListForward = new QToolButton( blockNavigation );
	blockListForward->setAutoRaise( true );
	blockListForward->setFixedSize( 22, 22 );
	blockListForward->setIcon( tlMakeIcon( QStringLiteral( "chevron_right" ), navIconColor ) );
	blockListForward->setToolTip( tr( "Next selected block" ) );
	blockListForward->setAccessibleName( tr( "Next selected block" ) );
	blockNavigationLayout->addWidget( blockListBack );
	blockNavigationLayout->addWidget( blockListForward );
	blockListSearch = new QLineEdit( blockNavigation );
	blockListSearch->setObjectName( QStringLiteral( "BlockListSearch" ) );
	blockListSearch->setClearButtonEnabled( true );
	blockListSearch->setPlaceholderText( tr( "Search blocks…" ) );
	blockListSearch->setToolTip( tr( "Space-separated terms must all match. Ctrl+F focuses this field; Esc clears it." ) );
	blockListSearch->setMinimumWidth( 100 );
	blockSearchRow->addWidget( blockListSearch, 1 );
	blockListPin = new QToolButton( blockNavigation );
	blockListPin->setObjectName( QStringLiteral( "BlockListPin" ) );
	blockListPin->setAutoRaise( true );
	blockListPin->setFixedHeight( 22 );
	blockListPin->setCheckable( true );
	blockListPin->setText( QString::fromUtf8( "\xE2\x98\x85" ) );
	blockListPin->setToolTip( tr( "Pin this block; use the arrow to revisit pinned blocks" ) );
	blockListPin->setAccessibleName( tr( "Pinned blocks" ) );
	blockListPin->setPopupMode( QToolButton::MenuButtonPopup );
	blockListPin->setMenu( new QMenu( blockListPin ) );
	blockListRelations = new QToolButton( blockNavigation );
	blockListRelations->setObjectName( QStringLiteral( "BlockListRelations" ) );
	blockListRelations->setAutoRaise( true );
	blockListRelations->setFixedHeight( 22 );
	blockListRelations->setText( tr( "0→ 0←" ) );
	blockListRelations->setToolTip( tr( "References for the selected block: 0 outgoing, 0 incoming" ) );
	blockListRelations->setAccessibleName( tr( "Block references" ) );
	blockListRelations->setPopupMode( QToolButton::InstantPopup );
	blockListRelations->setMenu( new QMenu( blockListRelations ) );
	blockNavigationCol->addLayout( blockSearchRow );
	blockNavigationCol->addLayout( blockNavigationLayout );
	ui->verticalLayout_2->removeWidget( ui->listButtonFrame );
	ui->listButtonFrame->hide();
	ui->verticalLayout_2->insertWidget( 0, blockNavigation );

	/* One advanced-search dropdown attached to the search field, not eight chips
	 * and four scope toggles spread across the row.
	 *
	 * Search scope, term matching and the mutually-exclusive block category all
	 * live here. Every item changes the real matcher below; there are no decorative
	 * options that claim precision the filter does not actually have.
	 */
	struct BlockFilterDef { int id; QString name; QString icon; };
	const QList<BlockFilterDef> blockFilterDefs = {
		{ 0, tr( "All blocks" ), QString() },
		{ 1, tr( "Geometry" ), QStringLiteral( ":/btn/blockGeometry" ) },
		// icon supplied below by wwNodeCategoryIcon(), so the chip and the tree
		// row show the same mark for this category
		{ 2, tr( "Scene nodes" ), QString() },
		{ 3, tr( "Skinning and bones" ), QStringLiteral( ":/btn/skinned" ) },
		{ 4, tr( "Materials, shaders, and textures" ), QStringLiteral( ":/btn/blockMaterial" ) },
		{ 5, tr( "Collision" ), QStringLiteral( ":/btn/showCollision" ) },
		{ 6, tr( "Animation and controllers" ), QStringLiteral( ":/btn/blockAnimation" ) },
		{ 7, tr( "Extra data" ), QStringLiteral( ":/btn/blockExtraData" ) }
	};
	blockListFilterButton = new QToolButton( blockNavigation );
	blockListFilterButton->setObjectName( QStringLiteral( "BlockListTypeFilter" ) );
	blockListFilterButton->setPopupMode( QToolButton::InstantPopup );
	blockListFilterButton->setAutoRaise( true );
	blockListFilterButton->setAccessibleName( tr( "Advanced block search filters" ) );
	blockListFilterMenu = new QMenu( blockListFilterButton );
	blockListFilterMenu->setObjectName( QStringLiteral( "BlockListAdvancedSearchMenu" ) );
	blockListFilterButton->setMenu( blockListFilterMenu );
	auto addSearchHeading = [&]( const QString & text ) {
		if ( !blockListFilterMenu->actions().isEmpty() )
			blockListFilterMenu->addSeparator();
		QAction * heading = blockListFilterMenu->addAction( text );
		heading->setEnabled( false );
		QFont font = heading->font();
		font.setBold( true );
		heading->setFont( font );
	};
	addSearchHeading( tr( "Search In" ) );
	QList<QAction *> searchScopeActions;
	auto addSearchScope = [&]( const QString & label, int field ) {
		QAction * a = blockListFilterMenu->addAction( label );
		a->setCheckable( true );
		a->setChecked( true );
		a->setData( field );
		a->setProperty( "blockSearchScope", true );
		searchScopeActions.append( a );
	};
	addSearchScope( tr( "Block number" ), SearchBlockNumber );
	addSearchScope( tr( "Block type" ), SearchBlockType );
	addSearchScope( tr( "Block name" ), SearchBlockName );
	addSearchScope( tr( "Value and summary columns" ), SearchDisplayedValues );
	for ( QAction * scopeAction : std::as_const( searchScopeActions ) ) {
		connect( scopeAction, &QAction::toggled, this,
			[this, scopeAction, searchScopeActions]( bool ) {
				int fields = 0;
				for ( QAction * a : searchScopeActions )
					if ( a->isChecked() ) fields |= a->data().toInt();
				// An empty scope would make every non-empty query match nothing with
				// no visible explanation. Keep the last field instead.
				if ( fields == 0 ) {
					QSignalBlocker blocker( scopeAction );
					scopeAction->setChecked( true );
					fields = scopeAction->data().toInt();
				}
				blockListSearchFields = fields;
				applyBlockListFilter();
			} );
	}
	addSearchHeading( tr( "Terms" ) );
	QActionGroup * termMatchActions = new QActionGroup( blockListFilterMenu );
	termMatchActions->setExclusive( true );
	QAction * matchAllTerms = blockListFilterMenu->addAction( tr( "Match all terms" ) );
	matchAllTerms->setObjectName( QStringLiteral( "BlockListMatchAllTerms" ) );
	matchAllTerms->setCheckable( true );
	matchAllTerms->setChecked( true );
	matchAllTerms->setData( true );
	termMatchActions->addAction( matchAllTerms );
	QAction * matchAnyTerm = blockListFilterMenu->addAction( tr( "Match any term" ) );
	matchAnyTerm->setObjectName( QStringLiteral( "BlockListMatchAnyTerm" ) );
	matchAnyTerm->setCheckable( true );
	matchAnyTerm->setData( false );
	termMatchActions->addAction( matchAnyTerm );
	connect( termMatchActions, &QActionGroup::triggered, this, [this]( QAction * a ) {
		blockListSearchMatchAllTerms = a->data().toBool();
		applyBlockListFilter();
	} );
	addSearchHeading( tr( "Block Category" ) );
	QActionGroup * blockFilterActions = new QActionGroup( blockListFilterMenu );
	blockFilterActions->setExclusive( true );
	for ( const BlockFilterDef & def : blockFilterDefs ) {
		QAction * a = blockListFilterMenu->addAction( def.name );
		a->setCheckable( true );
		a->setChecked( def.id == 0 );
		a->setData( def.id );
		a->setProperty( "blockCategory", true );
		if ( def.id == 2 ) a->setIcon( wwNodeCategoryIcon() );
		else if ( !def.icon.isEmpty() ) a->setIcon( QIcon( def.icon ) );
		blockFilterActions->addAction( a );
	}
	connect( blockFilterActions, &QActionGroup::triggered, this,
		[this]( QAction * a ) { setBlockListQuickFilter( a->data().toInt() ); } );
	blockListFilterMenu->addSeparator();
	QAction * resetSearchFilters = blockListFilterMenu->addAction( tr( "Reset Search and Filters" ) );
	resetSearchFilters->setObjectName( QStringLiteral( "BlockListResetSearchFilters" ) );
	connect( resetSearchFilters, &QAction::triggered, this,
		[this, searchScopeActions, matchAllTerms]() {
			blockListSearchFields = SearchBlockNumber | SearchBlockType
				| SearchBlockName | SearchDisplayedValues;
			for ( QAction * a : searchScopeActions ) {
				QSignalBlocker blocker( a );
				a->setChecked( true );
			}
			blockListSearchMatchAllTerms = true;
			matchAllTerms->setChecked( true );
			blockListSearch->clear();
			setBlockListQuickFilter( 0 );
		} );
	blockListFilterButton->setFixedHeight( 24 );
	blockSearchRow->addWidget( blockListFilterButton, 0 );
	blockNavigationLayout->addWidget( blockListPin );
	blockNavigationLayout->addWidget( blockListRelations );
	blockNavigationLayout->addStretch( 1 );
	QToolButton * blockListOptions = new QToolButton( blockNavigation );
	blockListOptions->setObjectName( QStringLiteral( "BlockListOptions" ) );
	blockListOptions->setAutoRaise( true );
	blockListOptions->setText( QString( QChar( 0x22EF ) ) );
	blockListOptions->setFixedSize( 22, 22 );
	blockListOptions->setToolTip( tr( "More Block List actions" ) );
	blockListOptions->setAccessibleName( tr( "More Block List actions" ) );
	blockListOptions->setPopupMode( QToolButton::InstantPopup );
	QMenu * blockListOptionsMenu = new QMenu( blockListOptions );
	QAction * goToBlockAction = blockListOptionsMenu->addAction( tr( "Go to Block…" ) );
	connect( goToBlockAction, &QAction::triggered, this, &NifSkope::goToBlock );
	blockListOptionsMenu->addSeparator();
	QAction * expandAllAction = blockListOptionsMenu->addAction( tr( "Expand All" ) );
	connect( expandAllAction, &QAction::triggered, ui->bExpandAllList, &QPushButton::click );
	QAction * collapseAllAction = blockListOptionsMenu->addAction( tr( "Collapse All" ) );
	connect( collapseAllAction, &QAction::triggered, ui->bCollapseAllList, &QPushButton::click );
	blockListOptions->setMenu( blockListOptionsMenu );
	blockNavigationLayout->addWidget( blockListOptions );
	setBlockListQuickFilter( 0 );
	// the labels can be arbitrarily long — allow them to clip so the dock folds
	blockListBreadcrumb = new QLabel( ui->dockWidgetContents_4 );
	blockListBreadcrumb->setObjectName( QStringLiteral( "BlockListBreadcrumb" ) );
	blockListBreadcrumb->setTextFormat( Qt::RichText );
	blockListBreadcrumb->setTextInteractionFlags(
		Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse );
	blockListBreadcrumb->setOpenExternalLinks( false );
	blockListBreadcrumb->setToolTip( tr( "Scene-parent path; click an ancestor to select it" ) );
	blockListBreadcrumb->setAccessibleName( tr( "Selected block path" ) );
	blockListBreadcrumb->setMinimumWidth( 1 );
	blockListBreadcrumb->hide();
	ui->verticalLayout_2->insertWidget( 2, blockListBreadcrumb );
	blockListFooter = new QLabel( ui->dockWidgetContents_4 );
	blockListFooter->setObjectName( QStringLiteral( "BlockListFooter" ) );
	blockListFooter->setMinimumWidth( 1 );
	blockListFooter->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
	ui->verticalLayout_2->addWidget( blockListFooter );
	connect( blockListBreadcrumb, &QLabel::linkActivated, this, [this]( const QString & target ) {
		bool ok = false;
		const int block = target.toInt( &ok );
		if ( ok && nif && nif->getBlockIndex( block ).isValid() )
			select( nif->getBlockIndex( block ) );
	} );
	connect( blockListSearch, &QLineEdit::textChanged, this, [this]() { applyBlockListFilter(); } );
	connect( blockListBack, &QToolButton::clicked, this, [this]() { navigateBlockListHistory( -1 ); } );
	connect( blockListForward, &QToolButton::clicked, this, [this]() { navigateBlockListHistory( 1 ); } );
	connect( blockListPin, &QToolButton::clicked, this, [this]( bool checked ) {
		int block = nif ? nif->getBlockNumber( currentNifIndex() ) : -1;
		if ( block < 0 ) return;
		if ( checked ) blockListPins.insert( block );
		else blockListPins.remove( block );
		updateBlockListNavigation( currentNifIndex() );
	} );
	// One deferred filter run per event-loop turn, no matter how many model
	// signals arrive — a block insert/remove burst used to run the whole
	// filter walk once per signal, immediately.
	auto blockFilterPending = std::make_shared<bool>( false );
	auto scheduleBlockFilter = [this, blockFilterPending]() {
		blockListStatsDirty = true;
		if ( *blockFilterPending )
			return;
		*blockFilterPending = true;
		QTimer::singleShot( 0, this, [this, blockFilterPending]() {
			*blockFilterPending = false;
			applyBlockListFilter();
			updateBlockListNavigation( currentNifIndex() );
		} );
	};
	connect( proxy, &QAbstractItemModel::modelReset, this, scheduleBlockFilter );
	connect( proxy, &QAbstractItemModel::layoutChanged, this, scheduleBlockFilter );
	connect( proxy, &QAbstractItemModel::rowsInserted, this,
		[scheduleBlockFilter]( const QModelIndex &, int, int ) { scheduleBlockFilter(); } );
	connect( proxy, &QAbstractItemModel::rowsRemoved, this,
		[scheduleBlockFilter]( const QModelIndex &, int, int ) { scheduleBlockFilter(); } );
	connect( proxy, &QAbstractItemModel::dataChanged, this,
		[scheduleBlockFilter]( const QModelIndex &, const QModelIndex &, const QList<int> & ) {
			scheduleBlockFilter();
		} );
	auto * findBlocks = new QShortcut( QKeySequence::Find, ui->dockWidgetContents_4 );
	findBlocks->setContext( Qt::WidgetWithChildrenShortcut );
	connect( findBlocks, &QShortcut::activated, blockListSearch, [this]() {
		blockListSearch->setFocus( Qt::ShortcutFocusReason );
		blockListSearch->selectAll();
	} );
	auto * clearBlockSearch = new QShortcut( QKeySequence( Qt::Key_Escape ), blockListSearch );
	clearBlockSearch->setContext( Qt::WidgetShortcut );
	connect( clearBlockSearch, &QShortcut::activated, blockListSearch, &QLineEdit::clear );
	auto * goToBlockShortcut = new QShortcut( QKeySequence( QStringLiteral( "Ctrl+G" ) ),
		ui->dockWidgetContents_4 );
	goToBlockShortcut->setContext( Qt::WidgetWithChildrenShortcut );
	connect( goToBlockShortcut, &QShortcut::activated, this, &NifSkope::goToBlock );
	auto * renameBlock = new QShortcut( QKeySequence( Qt::Key_F2 ), list );
	renameBlock->setContext( Qt::WidgetWithChildrenShortcut );
	connect( renameBlock, &QShortcut::activated, this,
		[this]() { renameBlockListIndex( list->currentIndex(), true ); } );
	connect( list, &NifTreeView::doubleClicked, this,
		[this]( const QModelIndex & index ) { renameBlockListIndex( index, false ); } );

	// Block Details
	tree = ui->tree;
	tree->setModel( nif );
	tree->setSortingEnabled( false );
	tree->setItemDelegate( nif->createDelegate( this, book ) );
	tree->installEventFilter( this );
	tree->header()->moveSection( 1, 2 );
	tree->header()->setMinimumSectionSize( 44 );
	tree->header()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
	tree->header()->setStretchLastSection( true );
	tree->header()->resizeSection( NifModel::NameCol, 120 );
	tree->header()->resizeSection( NifModel::ValueCol, 100 );
	tree->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	// Wave 167E: Keep empty Block Details (and narrow docks) fitted to viewport width so horizontal scrollbar never appears when empty
	class WwFitTreeColumnsFilter final : public QObject {
	public:
		QPointer<QTreeView> view;
		bool fittedOnce = false;
		explicit WwFitTreeColumnsFilter( QTreeView * v ) : QObject( v ), view( v ) {
			if ( v && v->viewport() ) v->viewport()->installEventFilter( this );
		}
		void fit() {
			if ( !view || !view->viewport() || !view->header() ) return;
			QHeaderView * hdr = view->header();
			const int vw = view->viewport()->width();
			if ( vw <= 80 ) return;
			const bool isEmpty = !view->model() || view->model()->rowCount( view->rootIndex() ) == 0;
			if ( !isEmpty && fittedOnce && hdr->length() <= vw ) return;
			if ( hdr->length() > vw || isEmpty ) {
				const int nameW = qBound( 64, ( vw * 55 ) / 100, vw - 48 );
				hdr->resizeSection( NifModel::NameCol, nameW );
				if ( !hdr->isSectionHidden( NifModel::ValueCol ) )
					hdr->resizeSection( NifModel::ValueCol, qMax( 44, vw - nameW ) );
				fittedOnce = true;
			}
		}
		bool eventFilter( QObject * obj, QEvent * ev ) override {
			if ( view && obj == view->viewport() && ( ev->type() == QEvent::Resize || ev->type() == QEvent::Show ) )
				fit();
			return false;
		}
	};
	new WwFitTreeColumnsFilter( tree );
	tree->setMinimumWidth( 1 );
	// the Reference column only appears while a diff reference is set
	tree->setColumnHidden( NifModel::WwRefCol, true );
	// The visibility toggles are a Block LIST column; Block Details shows
	// fields, not blocks, and a field has no scene object to hide
	tree->setColumnHidden( NifModel::WwVisCol, true );
	/* Type is off by default, and toggled from the header's context menu.
	 *
	 * It is a permanent ~90px of width showing things like Ref<NiTimeController>,
	 * which matters when you are authoring structure and not when you are editing
	 * values - the common case by a wide margin. Off by default gives Value the
	 * room; the header right-click is where Qt users already look for column
	 * visibility, so it costs no chrome to offer it.
	 */
	QAction * blockDetailsTypeColumn = nullptr;
	{
		QSettings cfg;
		tree->setColumnHidden( NifModel::TypeCol,
			!cfg.value( QStringLiteral( "BlockDetails/Show Type Column" ), false ).toBool() );
		blockDetailsTypeColumn = new QAction( tr( "Type Column" ), tree );
		blockDetailsTypeColumn->setObjectName( QStringLiteral( "BlockDetailsTypeColumn" ) );
		blockDetailsTypeColumn->setCheckable( true );
		blockDetailsTypeColumn->setChecked( !tree->isColumnHidden( NifModel::TypeCol ) );
		connect( blockDetailsTypeColumn, &QAction::toggled, this, [this]( bool show ) {
			tree->setColumnHidden( NifModel::TypeCol, !show );
			QSettings().setValue( QStringLiteral( "BlockDetails/Show Type Column" ), show );
		} );
		tree->header()->setContextMenuPolicy( Qt::CustomContextMenu );
		connect( tree->header(), &QWidget::customContextMenuRequested, this,
			[this, blockDetailsTypeColumn]( const QPoint & pos ) {
				QMenu m( this );
				m.addAction( blockDetailsTypeColumn );
				m.exec( tree->header()->mapToGlobal( pos ) );
			} );
	}
	blockDetailsSearch = new QLineEdit( ui->dockWidgetContents_2 );
	blockDetailsSearch->setObjectName( QStringLiteral( "BlockDetailsSearch" ) );
	blockDetailsSearch->setClearButtonEnabled( true );
	blockDetailsSearch->setPlaceholderText( tr( "Search fields…" ) );
	blockDetailsSearch->setToolTip( tr( "Parents remain visible when a nested field matches. Ctrl+Shift+F focuses this field." ) );
	// filter row: search field + the pinned-only toggle, flat and auto-raise
	// like the Block List header buttons
	{
		auto * filterRow = new QWidget( ui->dockWidgetContents_2 );
		filterRow->setObjectName( QStringLiteral( "BlockDetailsToolbar" ) );
		auto * fl = new QHBoxLayout( filterRow );
		fl->setContentsMargins( 0, 0, 0, 0 );
		fl->setSpacing( 2 );
		// The search takes the slack; the two permanent tools stay compact at the
		// right edge, matching the Block List toolbar above it.
		blockDetailsSearch->setMinimumWidth( 48 );
		fl->addWidget( blockDetailsSearch, 1 );

		wwLoadPinnedFields();
		blockDetailsPinFilter = new QToolButton( filterRow );
		blockDetailsPinFilter->setObjectName( QStringLiteral( "BlockDetailsPinnedOnly" ) );
		blockDetailsPinFilter->setText( QString::fromUtf8( "\xe2\x98\x85" ) );	// ★
		blockDetailsPinFilter->setCheckable( true );
		blockDetailsPinFilter->setAutoRaise( true );
		blockDetailsPinFilter->setToolTip(
			tr( "Show only pinned fields.\nRight-click any field to pin it; pins are remembered per block type." ) );
		blockDetailsPinFilter->setAccessibleName( tr( "Show pinned fields only" ) );
		fl->addWidget( blockDetailsPinFilter, 0 );

		/* Expand, collapse and the optional Type column are useful, but not
		 * selection-state indicators. Keep them in one overflow menu instead of
		 * spending three permanent glyph slots beside a short search field. */
		auto * detailsOptions = new QToolButton( filterRow );
		detailsOptions->setObjectName( QStringLiteral( "BlockDetailsOptions" ) );
		detailsOptions->setText( QString( QChar( 0x22EF ) ) );
		detailsOptions->setFixedWidth( 22 );
		detailsOptions->setAutoRaise( true );
		detailsOptions->setPopupMode( QToolButton::InstantPopup );
		detailsOptions->setToolTip( tr( "More Block Details actions" ) );
		detailsOptions->setAccessibleName( tr( "More Block Details actions" ) );
		auto * detailsOptionsMenu = new QMenu( detailsOptions );
		QAction * expandAllFields = detailsOptionsMenu->addAction( tr( "Expand All" ) );
		connect( expandAllFields, &QAction::triggered, ui->bExpandAllTree, &QPushButton::click );
		QAction * collapseAllFields = detailsOptionsMenu->addAction( tr( "Collapse All" ) );
		connect( collapseAllFields, &QAction::triggered, ui->bCollapseAllTree, &QPushButton::click );
		detailsOptionsMenu->addSeparator();
		detailsOptionsMenu->addAction( blockDetailsTypeColumn );
		detailsOptions->setMenu( detailsOptionsMenu );
		fl->addWidget( detailsOptions, 0 );
		ui->treeButtonFrame->hide();

		ui->verticalLayout->insertWidget( 0, filterRow );
		connect( blockDetailsPinFilter, &QToolButton::toggled, this, [this]( bool on ) {
			wwPinnedOnly = on;
			applyBlockDetailsFilter();
		} );
	}
	connect( blockDetailsSearch, &QLineEdit::textChanged, this, [this]() { applyBlockDetailsFilter(); } );
	// diff-vs-reference banner: one flat grey line above the filter, hidden
	// until a reference block is set (Block List right-click)
	wwDiffBanner = new QWidget( ui->dockWidgetContents_2 );
	{
		auto * bannerLayout = new QHBoxLayout( wwDiffBanner );
		bannerLayout->setContentsMargins( 4, 2, 2, 2 );
		bannerLayout->setSpacing( 4 );
		wwDiffLabel = new QLabel( wwDiffBanner );
		wwDiffLabel->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		bannerLayout->addWidget( wwDiffLabel, 1 );
		auto * clearDiffBtn = new QToolButton( wwDiffBanner );
		clearDiffBtn->setText( QStringLiteral( "✕" ) );
		clearDiffBtn->setAutoRaise( true );
		clearDiffBtn->setToolTip( tr( "Stop diffing against the reference block" ) );
		connect( clearDiffBtn, &QToolButton::clicked, this, [this]() { clearDiffReference(); } );
		bannerLayout->addWidget( clearDiffBtn );
	}
	ui->verticalLayout->insertWidget( 0, wwDiffBanner );
	wwDiffBanner->hide();
	auto * findBlockFields = new QShortcut( QKeySequence( QStringLiteral( "Ctrl+Shift+F" ) ),
		ui->dockWidgetContents_2 );
	findBlockFields->setContext( Qt::WidgetWithChildrenShortcut );
	connect( findBlockFields, &QShortcut::activated, blockDetailsSearch, [this]() {
		blockDetailsSearch->setFocus( Qt::ShortcutFocusReason );
		blockDetailsSearch->selectAll();
	} );
	// Allow multi-row paste
	//	Note: this has some side effects such as vertex selection
	//	in viewport being wrong if you attempt to select many rows.
	tree->setSelectionMode( QAbstractItemView::ExtendedSelection );
	tree->doAutoExpanding = true;

	// Header Details
	header = ui->header;
	header->setModel( nif );
	header->setItemDelegate( nif->createDelegate( this, book ) );
	header->installEventFilter( this );
	header->header()->moveSection( 1, 2 );
	header->header()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
	header->header()->setStretchLastSection( true );
	header->header()->resizeSection( NifModel::NameCol, 120 );
	header->header()->resizeSection( NifModel::ValueCol, 100 );
	header->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	header->setColumnHidden( NifModel::WwRefCol, true );
	header->setColumnHidden( NifModel::WwVisCol, true );
	// Type sat after Value (moveSection above) as the stretched last section,
	// off-screen behind a horizontal scrollbar; Header mode shows Name | Value.
	header->setColumnHidden( NifModel::TypeCol, true );
	header->header()->setMinimumSectionSize( 44 );
	header->setMinimumWidth( 1 );
	class WwFitHeaderColumnsFilter final : public QObject {
	public:
		QPointer<QTreeView> view;
		explicit WwFitHeaderColumnsFilter( QTreeView * v ) : QObject( v ), view( v ) {
			if ( v && v->viewport() ) v->viewport()->installEventFilter( this );
		}
		void fit() {
			if ( !view || !view->viewport() || !view->header() ) return;
			QHeaderView * hdr = view->header();
			const int vw = view->viewport()->width();
			if ( vw <= 80 || hdr->length() <= vw ) return;
			const int nameW = qBound( 64, ( vw * 55 ) / 100, vw - 48 );
			hdr->resizeSection( NifModel::NameCol, nameW );
			if ( !hdr->isSectionHidden( NifModel::ValueCol ) )
				hdr->resizeSection( NifModel::ValueCol, qMax( 44, vw - nameW ) );
		}
		bool eventFilter( QObject * obj, QEvent * ev ) override {
			if ( view && obj == view->viewport() && ( ev->type() == QEvent::Resize || ev->type() == QEvent::Show ) )
				fit();
			return false;
		}
	};
	new WwFitHeaderColumnsFilter( header );

	// Standalone Header mode is a file inspector: identify the document first,
	// then provide one narrow-safe search row before the technical tree.
	auto * headerInspector = new QWidget( ui->dockWidgetContents_5 );
	headerInspector->setObjectName( QStringLiteral( "HeaderIdentityStrip" ) );
	auto * headerInspectorLayout = new QVBoxLayout( headerInspector );
	headerInspectorLayout->setContentsMargins( 6, 3, 6, 3 );
	headerInspectorLayout->setSpacing( 0 );
	headerIdentity = new QLabel( headerInspector );
	headerIdentity->setObjectName( QStringLiteral( "HeaderIdentity" ) );
	headerIdentity->setMinimumWidth( 1 );
	headerIdentity->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	QFont identityFont = headerIdentity->font();
	identityFont.setBold( true );
	headerIdentity->setFont( identityFont );
	headerMeta = new QLabel( headerInspector );
	headerMeta->setObjectName( QStringLiteral( "HeaderMetadata" ) );
	headerMeta->setMinimumWidth( 1 );
	headerMeta->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	headerMeta->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
	headerInspectorLayout->addWidget( headerIdentity );
	headerInspectorLayout->addWidget( headerMeta );
	ui->verticalLayout_3->insertWidget( 0, headerInspector );

	auto * headerToolbar = new QWidget( ui->dockWidgetContents_5 );
	headerToolbar->setObjectName( QStringLiteral( "HeaderToolbar" ) );
	auto * headerToolbarLayout = new QHBoxLayout( headerToolbar );
	headerToolbarLayout->setContentsMargins( 0, 0, 0, 0 );
	headerToolbarLayout->setSpacing( 3 );
	headerSearch = new QLineEdit( headerToolbar );
	headerSearch->setObjectName( QStringLiteral( "HeaderSearch" ) );
	headerSearch->setClearButtonEnabled( true );
	headerSearch->setMinimumWidth( 48 );
	headerSearch->setPlaceholderText( tr( "Search header…" ) );
	headerSearch->setToolTip( tr( "Search header field names, values and types" ) );
	headerToolbarLayout->addWidget( headerSearch, 1 );
	headerOptions = new QToolButton( headerToolbar );
	headerOptions->setObjectName( QStringLiteral( "HeaderOptions" ) );
	headerOptions->setText( QStringLiteral( "⋯" ) );
	headerOptions->setAutoRaise( true );
	headerOptions->setPopupMode( QToolButton::InstantPopup );
	headerOptions->setToolTip( tr( "More Header actions" ) );
	headerOptions->setAccessibleName( tr( "More Header actions" ) );
	headerOptions->setFixedSize( 22, 22 );
	auto * headerMenu = new QMenu( headerOptions );
	QAction * copySummary = headerMenu->addAction( tr( "Copy Header Summary" ) );
	copySummary->setObjectName( QStringLiteral( "HeaderCopySummary" ) );
	headerCopySourcePath = headerMenu->addAction( tr( "Copy Source Path" ) );
	headerCopySourcePath->setObjectName( QStringLiteral( "HeaderCopySourcePath" ) );
	headerOptions->setMenu( headerMenu );
	headerToolbarLayout->addWidget( headerOptions );
	ui->verticalLayout_3->insertWidget( 1, headerToolbar );

	headerSearchDebounce = new QTimer( this );
	headerSearchDebounce->setSingleShot( true );
	headerSearchDebounce->setInterval( 100 );
	connect( headerSearch, &QLineEdit::textChanged, this, [this]() {
		headerSearchDebounce->start();
	} );
	connect( headerSearchDebounce, &QTimer::timeout, this, &NifSkope::applyHeaderFilter );
	connect( copySummary, &QAction::triggered, this, [this]() {
		const QString source = currentFile.isEmpty()
			? tr( "Untitled NIF" ) : QFileInfo( currentFile ).fileName();
		QApplication::clipboard()->setText( tr( "%1\nNIF %2 · User %3 · Bethesda %4" )
			.arg( source, nif->getVersion() )
			.arg( nif->getUserVersion() ).arg( nif->getBSVersion() ) );
	} );
	connect( headerCopySourcePath, &QAction::triggered, this, [this]() {
		if ( QFileInfo( currentFile ).isAbsolute() )
			QApplication::clipboard()->setText( QDir::toNativeSeparators( currentFile ) );
	} );
	updateHeaderPresentation();

	// KFM
	kfmtree = ui->kfmtree;
	kfmtree->setModel( kfm );
	kfmtree->setItemDelegate( kfm->createDelegate( this ) );
	kfmtree->installEventFilter( this );
	kfmtree->setColumnHidden( NifModel::WwRefCol, true );
	kfmtree->setColumnHidden( NifModel::WwVisCol, true );

	// Help Browser
	refrbrwsr = ui->refrBrowser;
	refrbrwsr->setNifModel( nif );

	// NIF Browser
	/* A real subclass in the native drag path, for the same reason the Block List
	 * uses NifTreeView overrides: Qt routes item-view drags through protected view
	 * handlers, not through a useful public signal. Replace Designer's plain view
	 * before anything is connected to it. */
	QTreeView * designerBrowserView = ui->bsaView;
	auto * browserWorkspaceView = new NifBrowserTreeView( designerBrowserView->parentWidget() );
	browserWorkspaceView->setObjectName( designerBrowserView->objectName() );
	browserWorkspaceView->setSizePolicy( designerBrowserView->sizePolicy() );
	browserWorkspaceView->setFrameShape( designerBrowserView->frameShape() );
	browserWorkspaceView->setAlternatingRowColors( designerBrowserView->alternatingRowColors() );
	browserWorkspaceView->setIndentation( designerBrowserView->indentation() );
	browserWorkspaceView->setAnimated( designerBrowserView->isAnimated() );
	browserWorkspaceView->setAllColumnsShowFocus( designerBrowserView->allColumnsShowFocus() );
	ui->verticalLayout_5->replaceWidget( designerBrowserView, browserWorkspaceView );
	ui->bsaView = browserWorkspaceView;
	designerBrowserView->deleteLater();
	bsaView = browserWorkspaceView;
	connect( bsaView, &QTreeView::doubleClicked, this,
		[this]( const QModelIndex & index ) {
			const QString p = index.sibling( index.row(), 1 ).data( Qt::EditRole ).toString();
			if ( p.isEmpty() )
				return;
			const bool emptyCurrent = currentFile.isEmpty() && ( !nif || nif->getBlockCount() == 0 )
				&& workspaceBackgroundDocuments().isEmpty();
			const bool openInNewTab = !emptyCurrent && !wwFilesTabIsAnimation( p );
			const int beforeCnt = sessionDocumentWindows.size();
			const QRect prevGeom = geometry();
			const bool wasMax = isMaximized();
			openArchiveFile( index, openInNewTab );
			if ( openInNewTab && sessionDocumentWindows.size() > beforeCnt ) {
				if ( NifSkope * created = sessionDocumentWindows.last(); created && created != this ) {
					if ( wasMax ) created->showMaximized();
					else created->setGeometry( prevGeom );
					created->show();
					created->raise();
					created->activateWindow();
					this->hide();
					NifSkope::refreshAllDocumentSessions();
				}
			}
		} );
	bsaView->setSelectionMode( QAbstractItemView::ExtendedSelection );
	bsaView->setSelectionBehavior( QAbstractItemView::SelectRows );
	bsaView->setDragEnabled( true );
	bsaView->setAcceptDrops( true );
	bsaView->setDragDropMode( QAbstractItemView::DragDrop );
	bsaView->setDefaultDropAction( Qt::CopyAction );
	bsaView->setContextMenuPolicy( Qt::CustomContextMenu );

	/* ONE COMPACT ROW, matching the Block List above its tree. The old 14px game
	 * label plus five text buttons used two whole rows before the first file; the
	 * dock title already says what this is, and every control has a tooltip. */
	ui->bsaTitleBar->hide();
	ui->horizontalLayout_2->setSpacing( 2 );
	ui->bsaFilter->setClearButtonEnabled( true );
	ui->bsaFilter->setMinimumWidth( 48 );
	ui->bsaFilter->setPlaceholderText( tr( "Search files..." ) );
	ui->bsaFilenameOnly->hide();
	auto compactTool = [this]( const QString & name, const QString & tip ) {
		auto * button = new QToolButton( ui->frame );
		button->setObjectName( name );
		button->setAutoRaise( true );
		button->setToolTip( tip );
		button->setAccessibleName( tip );
		ui->horizontalLayout_2->addWidget( button );
		return button;
	};
	nifBrowserFavouritesOnly = compactTool( QStringLiteral( "NifBrowserFavouritesOnly" ),
		tr( "Show favorite files only" ) );
	nifBrowserFavouritesOnly->setCheckable( true );
	nifBrowserFavouritesOnly->setText( QString::fromUtf8( "\xE2\x98\x85" ) );

	auto * sourcesButton = compactTool( QStringLiteral( "NifBrowserSources" ),
		tr( "Choose which file sources are shown" ) );
	auto makeMonoBrowserIcon = []( auto && drawFn ) {
		QPixmap pm( 28, 28 );
		pm.setDevicePixelRatio( 2.0 );
		pm.fill( Qt::transparent );
		QPainter p( &pm );
		p.setRenderHint( QPainter::Antialiasing, true );
		const QColor fg( 0xc8, 0xcd, 0xd4 );
		QPen pen( fg, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin );
		p.setPen( pen );
		p.setBrush( Qt::NoBrush );
		drawFn( p, fg );
		return QIcon( pm );
	};
	sourcesButton->setIconSize( QSize( 14, 14 ) );
	sourcesButton->setIcon( makeMonoBrowserIcon( []( QPainter & p, const QColor & fg ) {
		p.drawRoundedRect( QRectF( 2.0, 2.5, 10.0, 4.0 ), 1.2, 1.2 );
		p.drawRoundedRect( QRectF( 2.0, 8.0, 10.0, 4.0 ), 1.2, 1.2 );
		p.setPen( Qt::NoPen );
		p.setBrush( fg );
		p.drawEllipse( QPointF( 9.8, 4.5 ), 0.9, 0.9 );
		p.drawEllipse( QPointF( 9.8, 10.0 ), 0.9, 0.9 );
	} ) );
	sourcesButton->setPopupMode( QToolButton::InstantPopup );
	auto * sourcesMenu = new QMenu( sourcesButton );
	nifBrowserArchivesToggle = sourcesMenu->addAction( tr( "Archives" ) );
	nifBrowserArchivesToggle->setCheckable( true );
	nifBrowserArchivesToggle->setChecked( true );
	nifBrowserLooseToggle = sourcesMenu->addAction( tr( "Loose files" ) );
	nifBrowserLooseToggle->setCheckable( true );
	nifBrowserLooseToggle->setChecked( true );
	QAction * filenameOnly = sourcesMenu->addAction( tr( "Search filenames only" ) );
	filenameOnly->setCheckable( true );
	sourcesButton->setMenu( sourcesMenu );

	auto * loadBrowserSelection = compactTool( QStringLiteral( "NifBrowserLoadSelected" ),
		tr( "Load every selected file as a document" ) );
	loadBrowserSelection->setIconSize( QSize( 14, 14 ) );
	loadBrowserSelection->setIcon( makeMonoBrowserIcon( []( QPainter & p, const QColor & ) {
		QPainterPath folder;
		folder.moveTo( 1.8, 4.2 );
		folder.lineTo( 1.8, 11.4 );
		folder.lineTo( 12.2, 11.4 );
		folder.lineTo( 12.2, 5.2 );
		folder.lineTo( 6.6, 5.2 );
		folder.lineTo( 5.4, 3.2 );
		folder.lineTo( 2.6, 3.2 );
		folder.closeSubpath();
		p.drawPath( folder );
	} ) );
	loadBrowserSelection->setToolTip( tr( "Load every selected file as a document" ) );
	connect( loadBrowserSelection, &QToolButton::clicked,
		this, &NifSkope::openNifBrowserSelection );
	auto * refreshBrowser = compactTool( QStringLiteral( "NifBrowserRefresh" ),
		tr( "Reload available files from the resource paths configured in Settings" ) );
	refreshBrowser->setIconSize( QSize( 14, 14 ) );
	refreshBrowser->setIcon( makeMonoBrowserIcon( []( QPainter & p, const QColor & ) {
		p.drawArc( QRectF( 2.5, 2.5, 9.0, 9.0 ), 35 * 16, 290 * 16 );
		p.drawLine( QPointF( 11.4, 2.6 ), QPointF( 11.4, 5.6 ) );
		p.drawLine( QPointF( 11.4, 5.6 ), QPointF( 8.4, 5.6 ) );
	} ) );
	refreshBrowser->setToolTip( tr( "Reload available files from the resource paths configured in Settings" ) );
	connect( refreshBrowser, &QToolButton::clicked, this, [this]() {
		// Refresh means "re-read the disk" — drop the cached signatures so the
		// populate below cannot take the unchanged-resources fast path.
		nifBrowserIndexSignature.clear();
		nifBrowserTreeSignature.clear();
		populateConfiguredNifBrowser();
	} );
	connect( nifBrowserArchivesToggle, &QAction::toggled,
		this, &NifSkope::populateConfiguredNifBrowser );
	connect( nifBrowserLooseToggle, &QAction::toggled,
		this, &NifSkope::populateConfiguredNifBrowser );

	bsaModel = new BSAModel( this );
	bsaProxyModel = new BSAProxyModel( this );
	bsaProxyModel->setFavouriteRole( NifBrowserFavouriteRole );
	connect( filenameOnly, &QAction::toggled,
		bsaProxyModel, &BSAProxyModel::setFilterByNameOnly );
	connect( nifBrowserFavouritesOnly, &QToolButton::toggled,
		bsaProxyModel, &BSAProxyModel::setFavouritesOnly );
	loadedNifsModel = new QStandardItemModel( this );
	loadedNifsModel->setHorizontalHeaderLabels( { tr( "Loaded files · 0" ) } );
	loadedNifsPane = new QWidget( this );
	loadedNifsPane->setObjectName( QStringLiteral( "LoadedNifsPane" ) );
	auto * loadedLayout = new QVBoxLayout( loadedNifsPane );
	loadedLayout->setContentsMargins( 0, 3, 0, 0 );
	loadedLayout->setSpacing( 3 );
	auto * loadedWorkspaceView = new LoadedNifsTreeView( loadedNifsPane );
	loadedNifsView = loadedWorkspaceView;
	loadedNifsView->setObjectName( QStringLiteral( "LoadedNifsView" ) );
	loadedNifsView->setModel( loadedNifsModel );
	auto * loadedDelegate = new LoadedNifsDelegate( loadedNifsView );
	// The two right-edge buttons read and write the same workspace flags the row
	// menu does, so the menu and the buttons can never disagree.
	loadedDelegate->displayFlags = [this]( const QModelIndex & idx ) {
		int flags = 0;
		auto markSkeleton = [this, &flags]( NifModel * nif ) {
			if ( ogl && nif && ogl->workspaceSkeleton() == nif )
				flags |= 0x4;
			// 0x10: the faceBones donor, drawn in the same slot as the skull
			if ( nif && NifSkope::workspaceFaceDonor() == nif )
				flags |= 0x10;
			// 0x40: a weapon part. Held in nifmerge, because the merge is the only
			// thing that acts on it.
			if ( nif && nifIsWeaponMarked( nif ) )
				flags |= 0x40;
			// 0x80: a pose follower. Held in GLView, because the RENDERER is the
			// only thing that acts on it.
			if ( ogl && nif && ogl->isWorkspaceFollower( nif ) )
				flags |= 0x80;
		};
		if ( NifSkope * doc = documentFromBrowserIndex( idx ) ) {
			markSkeleton( doc->nif );
			/* 0x8: the ROLE marks are inert on this row — the left half of the
			 * strip, plus the arrow, drawn in full and not operable, because what
			 * the document already IS cannot be changed from the row that says so.
			 *
			 * The DISPLAY pair is not covered by it. The primary reads its own
			 * sessionPreviewVisible/Ghost like every other document, and driving
			 * them really hides and ghosts it (Scene::hideAll / Scene::ghostAll via
			 * GLView::setPrimaryDisplayMode). An earlier version forced 0x1 on here
			 * and justified it with "the primary can never be hidden"; it can, so
			 * that reasoning and the code it defended are both gone.
			 */
			if ( doc == this ) {
				if ( doc->sessionPreviewVisible && !doc->sessionPreviewUnloaded )
					flags |= 0x1;
				if ( doc->sessionPreviewGhost )
					flags |= 0x2;
				return flags | 0x8;
			}
			if ( doc->sessionPreviewVisible && !doc->sessionPreviewUnloaded )
				flags |= 0x1;
			if ( doc->sessionPreviewGhost )
				flags |= 0x2;
			return flags;
		}
		if ( BackgroundNifDocument * bg = backgroundDocumentFromBrowserIndex( idx ) ) {
			markSkeleton( bg->nif );
			if ( bg->selectedInWorkspace() )
				flags |= 0x1;
			if ( bg->sessionPreviewGhost )
				flags |= 0x2;
			// 0x20: unsaved. isModified() re-serialises the model, so this is not
			// free — but it runs per visible row of a short list, and the
			// alternative is a document you cannot tell holds unsaved work
			if ( bg->isModified() )
				flags |= 0x20;
			return flags;
		}
		return -1;
	};
	loadedDelegate->toggleFlag = [this]( const QModelIndex & idx, int slot ) {
		/* THE PRIMARY'S ROLE MARKS ARE INERT; ITS DISPLAY PAIR IS NOT.
		 *
		 * The view swallows the press for the dead slots before it ever gets
		 * here, and this is the second lock: a control that is only disabled by
		 * coincidence of control flow is a bug waiting for its second author.
		 * Scoped to the slots left of the rule, so the eye and the disc fall
		 * through to the ordinary write path below and drive the viewport. */
		if ( documentFromBrowserIndex( idx ) == this
			&& slot < LoadedNifsDelegate::SlotVisible )
			return;
		bool * visible = nullptr;
		bool * ghost = nullptr;
		bool * unloaded = nullptr;
		NifModel * model = nullptr;
		// The primary is resolved here too now, so its eye and disc write the same
		// three flags every other document's do and refreshSessionPreview turns
		// them into Scene::hideAll / Scene::ghostAll on the way out.
		if ( NifSkope * doc = documentFromBrowserIndex( idx ) ) {
			visible = &doc->sessionPreviewVisible;
			ghost = &doc->sessionPreviewGhost;
			unloaded = &doc->sessionPreviewUnloaded;
			model = doc->nif;
		} else if ( BackgroundNifDocument * bg = backgroundDocumentFromBrowserIndex( idx ) ) {
			visible = &bg->sessionPreviewVisible;
			ghost = &bg->sessionPreviewGhost;
			unloaded = &bg->sessionPreviewUnloaded;
			model = bg->nif;
		} else {
			return;
		}
		/* The two MARKS. They change nothing about how the row draws in the list
		 * and everything about what the row means, so they get the same one-click
		 * gesture the eye has rather than a menu of their own. The row menu still
		 * offers both, reading and writing this same state. */
		/* SINGLE-ACTIVE, and it always was: the skeleton is one raw pointer on
		 * GLView, so writing a new one is what unmarks the old. The toggle drives
		 * that same state — the row menus, the merge's target policy and the
		 * pose-follow resolution all read it, and none of them can disagree with
		 * the strip because there is nothing else to read. */
		if ( slot == LoadedNifsDelegate::SlotSkeleton ) {
			if ( ogl )
				ogl->setWorkspaceSkeleton( ogl->workspaceSkeleton() == model ? nullptr : model );
			refreshAllDocumentSessions();
			return;
		}
		if ( slot == LoadedNifsDelegate::SlotWeapon ) {
			nifSetWeaponMark( model, !nifIsWeaponMarked( model ) );
			refreshAllDocumentSessions();
			return;
		}
		if ( slot == LoadedNifsDelegate::SlotFollow ) {
			if ( ogl )
				ogl->setWorkspaceFollower( model, !ogl->isWorkspaceFollower( model ) );
			refreshAllDocumentSessions();
			return;
		}
		if ( slot == LoadedNifsDelegate::SlotVisible ) {
			*visible = !( *visible && !*unloaded );
			// "Removed from Loaded NIFs" also reads as invisible; clicking the eye
			// is an unambiguous request to draw it, so it clears that too.
			*unloaded = false;
		} else {
			// Deliberately does NOT force the row visible. A see-through setting on
			// a hidden row is a preference that takes effect when it comes back,
			// which is why the glyph draws inert rather than lit while hidden.
			*ghost = !*ghost;
		}
		refreshAllDocumentSessions();
	};
	/* Which rows have a STRIP (so the press is claimed), and which of those are
	 * inert (so the release does nothing). The primary is now both. */
	loadedWorkspaceView->hasToggleButtons = [loadedDelegate]( const QModelIndex & idx ) {
		const int flags = loadedDelegate->displayFlags ? loadedDelegate->displayFlags( idx ) : -1;
		return flags >= 0;
	};
	/* Which (row, slot) pairs are drawn and dead. On the primary that is the
	 * role marks and the arrow — everything except the display pair, which is a
	 * real control on every row in the list. */
	loadedWorkspaceView->toggleButtonsInert =
		[loadedDelegate]( const QModelIndex & idx, int slot ) {
		const int flags = loadedDelegate->displayFlags ? loadedDelegate->displayFlags( idx ) : -1;
		if ( flags < 0 )
			return true;
		if ( !( flags & 0x8 ) )
			return false;			// not the primary: every target is live
		return slot < LoadedNifsDelegate::SlotVisible
			|| slot > LoadedNifsDelegate::SlotGhost;
	};
	loadedWorkspaceView->arrowRectFor = [this]( const QModelIndex & idx ) {
		return loadedNifsArrowRect( idx );
	};
	loadedWorkspaceView->glyphTooltip = [this]( const QModelIndex & idx, const QPoint & pos ) {
		return loadedNifsGlyphTooltip( idx, pos );
	};
	loadedWorkspaceView->activateArrow = [this]( const QModelIndex & idx ) {
		makeLoadedRowPrimary( idx );
	};
	loadedWorkspaceView->toggleButton = loadedDelegate->toggleFlag;
	loadedNifsView->setItemDelegate( loadedDelegate );
	loadedNifsView->setRootIsDecorated( false );
	loadedNifsView->setAlternatingRowColors( false );
	loadedNifsView->setSelectionMode( QAbstractItemView::ExtendedSelection );
	loadedNifsView->setSelectionBehavior( QAbstractItemView::SelectRows );
	loadedNifsView->setDragEnabled( true );
	loadedNifsView->setAcceptDrops( true );
	loadedNifsView->setDragDropMode( QAbstractItemView::DragDrop );
	loadedNifsView->setDefaultDropAction( Qt::CopyAction );
	loadedNifsView->setDropIndicatorShown( true );
	loadedNifsView->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	loadedNifsView->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	loadedNifsView->setContextMenuPolicy( Qt::CustomContextMenu );
	// X / Delete removes the selected documents, handled in eventFilter alongside
	// the Block List's identical shortcut.
	loadedNifsView->installEventFilter( this );
	loadedNifsView->setVerticalScrollMode( QAbstractItemView::ScrollPerPixel );
	loadedNifsView->header()->setStretchLastSection( true );
	loadedNifsView->header()->setToolTip( tr(
		"Row key: arrow = make this document primary, orange on the one that "
		"already is · face = face donor · skull = skeleton (only one at a time) · "
		"pistol = weapon part · bone = follows the skeleton's pose · then the rule, "
		"then eye = visible · half-disc = semi-transparent. A red name is unsaved. "
		"Everything right of the face donor is a one-click toggle. On the primary "
		"row the marks and the arrow are shown faded because they already describe "
		"it; its eye and disc work like every other row's." ) );
	loadedWorkspaceView->sourceView = browserWorkspaceView;
	loadedWorkspaceView->addBrowserRows = [this]( const QList<QPersistentModelIndex> & rows ) {
		addNifBrowserRowsToLoaded( rows );
	};
	browserWorkspaceView->loadedView = loadedWorkspaceView;
	browserWorkspaceView->saveDraggedLoadedNif = [this, loadedWorkspaceView]() {
		return saveDraggedLoadedNifAs( loadedWorkspaceView->draggedRow );
	};
	wireLoadedNifsSelection();

	// This pane is constructed independently of BrowserDock. initDockWidgets()
	// places it in the permanent NIF-workspace splitter before restoreUi(), so a
	// mode switch never reparents the live model/view or risks dropping a row.
	loadedNifsFilter = new QLineEdit( loadedNifsPane );
	loadedNifsFilter->setObjectName( QStringLiteral( "LoadedNifsFilter" ) );
	loadedNifsFilter->setPlaceholderText( tr( "Search loaded files…" ) );
	loadedNifsFilter->setClearButtonEnabled( true );
	loadedNifsFilter->setMinimumWidth( 48 );
	loadedLayout->addWidget( loadedNifsFilter );
	loadedLayout->addWidget( loadedNifsView, 1 );
	connect( loadedNifsFilter, &QLineEdit::textChanged,
		this, &NifSkope::applyLoadedNifsFilter );
	updateLoadedNifsPresentation();
	bsaModel->init();
	bsaProxyModel->setSourceModel( bsaModel );
	bsaView->setModel( bsaProxyModel );
	bsaView->setSortingEnabled( true );
	bsaView->hideColumn( 1 );
	/* File stretches to the pane and Size takes its contents: a fixed 300 px
	 * File column in a ~250 px Inspector put Size off-screen behind a stray
	 * horizontal scrollbar (Wave 170 spot-check). */
	bsaView->header()->setStretchLastSection( false );
	bsaView->header()->setSectionResizeMode( 0, QHeaderView::Stretch );
	bsaView->header()->setSectionResizeMode( 2, QHeaderView::ResizeToContents );
	bsaProxyModel->sort( 0, Qt::AscendingOrder );
	ui->bsaFilter->setEnabled( true );
	ui->bsaFilenameOnly->setEnabled( true );
	auto * browserFilterTimer = new QTimer( this );
	browserFilterTimer->setSingleShot( true );
	connect( ui->bsaFilter, &QLineEdit::textChanged,
		[browserFilterTimer]() { browserFilterTimer->start( 300 ); } );
	connect( browserFilterTimer, &QTimer::timeout, this, [this]() {
		const QString text = ui->bsaFilter->text();
		bsaProxyModel->setFilterRegularExpression(
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
			QRegularExpression( QRegularExpression::wildcardToRegularExpression( text ).chopped( 2 ).mid( 2 ),
				QRegularExpression::CaseInsensitiveOption )
#else
			QRegularExpression::fromWildcard(
				text, Qt::CaseInsensitive, QRegularExpression::UnanchoredWildcardConversion )
#endif
		);
		bsaView->expandAll();
		if ( text.isEmpty() ) {
			bsaView->collapseAll();
			bsaProxyModel->resetFilter();
			rebuildLoadedNifsBrowserGroup();
		}
	} );
	connect( bsaView, &QTreeView::customContextMenuRequested, this,
		[this]( const QPoint & pos ) {
			const QModelIndex index = bsaView->indexAt( pos );
			if ( NifSkope * document = documentFromBrowserIndex( index ) ) {
				showDocumentMenu( document, bsaView->viewport()->mapToGlobal( pos ) );
				return;
			}
			const QString path = index.sibling( index.row(), 1 ).data( Qt::EditRole ).toString();
			if ( path.isEmpty() ) return;
			// Right-clicking inside a multi-selection acts on the whole selection,
			// like the Load Selected button; right-clicking outside it acts on the
			// row under the cursor only.
			QModelIndexList selectedRows;
			if ( bsaView->selectionModel() )
				selectedRows = bsaView->selectionModel()->selectedRows( 0 );
			const bool useSelection = selectedRows.size() > 1
				&& selectedRows.contains( index.sibling( index.row(), 0 ) );
			QMenu menu( this );
			QAction * openTab = menu.addAction( tr( "Open in New Tab" ) );
			QAction * add = menu.addAction( useSelection
				? tr( "Add %1 Selected to Loaded files" ).arg( selectedRows.size() )
				: tr( "Add to Loaded files" ) );
			QAction * replaceCur = menu.addAction( tr( "Replace Current Tab" ) );
			QAction * favourite = nullptr;
			if ( path.endsWith( QStringLiteral( ".nif" ), Qt::CaseInsensitive ) ) {
				const bool starred = isNifBrowserFavourite( index );
				menu.addSeparator();
				favourite = menu.addAction( starred
					? tr( "Remove from Favorites" ) : tr( "Add to Favorites" ) );
				favourite->setIcon( nifBrowserStarIcon() );
			}
			QAction * chosen = menu.exec( bsaView->viewport()->mapToGlobal( pos ) );
			if ( chosen == openTab ) {
				const int beforeCnt = sessionDocumentWindows.size();
				const QRect prevGeom = geometry();
				const bool wasMax = isMaximized();
				openArchiveFile( index, true );
				if ( sessionDocumentWindows.size() > beforeCnt ) {
					if ( NifSkope * created = sessionDocumentWindows.last(); created && created != this ) {
						if ( wasMax ) created->showMaximized();
						else created->setGeometry( prevGeom );
						created->show();
						created->raise();
						created->activateWindow();
						this->hide();
						NifSkope::refreshAllDocumentSessions();
					}
				}
			} else if ( chosen == replaceCur ) {
				openArchiveFile( index, false );
			} else if ( chosen == add ) {
				if ( useSelection ) addNifBrowserSelectionToLoaded();
				else queueNifBrowserIndexToLoaded( index );
			}
			else if ( chosen == favourite ) toggleNifBrowserFavourite( index );
		} );
	/* No doubleClicked handler, on purpose.
	 *
	 * It used to promote the row to primary, which opens that document for editing
	 * and re-homes the workspace around it. That is a large, disruptive action to
	 * hang off a gesture people make by accident while picking rows, and it was
	 * breaking things. "Make Primary / Edit" is the first item in both right-click
	 * menus, where an action that consequential belongs.
	 */
	connect( loadedNifsView, &QTreeView::customContextMenuRequested, this,
		[this]( const QPoint & pos ) {
			const QModelIndex index = loadedNifsView->indexAt( pos );
			// Two or more rows selected is a different question from "what do I
			// want to do with this document" — it is "combine these", so it gets
			// its own menu rather than a merge item buried in the per-row one.
			if ( loadedNifsView->selectionModel()->selectedRows().size() > 1 ) {
				showSelectionMenu( index, loadedNifsView->viewport()->mapToGlobal( pos ) );
				return;
			}
			if ( NifSkope * document = documentFromBrowserIndex( index ) )
				showDocumentMenu( document, loadedNifsView->viewport()->mapToGlobal( pos ) );
			else if ( BackgroundNifDocument * background = backgroundDocumentFromBrowserIndex( index ) )
				showBackgroundDocumentMenu( background, loadedNifsView->viewport()->mapToGlobal( pos ) );
			// lane FILESTAB: a loaded ANIMATION row. Not a document, so neither of
			// the two lookups above finds it, and it gets its own two-item menu.
			else if ( !index.data( NifBrowserClipRole ).toString().isEmpty() )
				showLoadedClipMenu( index.data( NifBrowserClipRole ).toString(),
					loadedNifsView->viewport()->mapToGlobal( pos ) );
			else {
				/* NO EARLY RETURN ON EMPTY SPACE. Adding a file is the first thing
				 * you want from this panel and an empty panel is exactly when there
				 * is no row to right-click, so bailing out when the click missed
				 * made the one entry that matters unreachable in the state that
				 * needs it. Same mistake the Collision Manager's row menu made.
				 */
				QMenu menu( this );
				QAction * add = menu.addAction( tr( "Add file to Loaded files…" ) );
				add->setToolTip( tr( "Load any file from disk as a workspace document" ) );
				menu.setToolTipsVisible( true );
				if ( menu.exec( loadedNifsView->viewport()->mapToGlobal( pos ) ) == add )
					addWorkspaceDocumentsFromDialog();
			}
		} );

	/* DOUBLE-CLICK A ROW TO EDIT IT, which is what double-clicking a list of
	 * documents means everywhere else and is why it kept being tried here.
	 *
	 * "Make Primary / Edit" existed only in the row menu, so the obvious gesture
	 * did nothing at all. This is the SAME two calls the menu makes, resolved the
	 * same way, so the two can never come to mean different things — and it leaves
	 * every other loaded document exactly as it is, saving nothing.
	 */
	connect( loadedNifsView, &QAbstractItemView::doubleClicked, this,
		[this]( const QModelIndex & index ) { makeLoadedRowPrimary( index ); } );

	// Empty Model for swapping out before model fill
	emptyModel = new QStandardItemModel( this );

	// Connect models with views
	/* ********************** */

	connect( list, &NifTreeView::sigCurrentIndexChanged, this, &NifSkope::select );
	connect( this, &NifSkope::currentNifIndexChanged, this,
		[this]( const QModelIndex & index ) {
			// TEMP DIAGNOSTIC (WW_PERF_TEST): the flat list stops somewhere in here
			auto note = []( const char * what ) {
				if ( !wwEnvIsSet( "WW_PERF_TEST" ) )
					return;
				QFile f( QApplication::applicationDirPath() + "/ww_perf_test.log" );
				if ( f.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &f ) << "    [currentNifIndexChanged/" << what << "]\n";
			};
			note( "enter" );
			updateBlockListNavigation( index );
			note( "navigation done" );
			applyBlockDetailsFilter();
			note( "details filter done" );
		} );
	connect( this, &NifSkope::beginLoading, this, [this]() {
		blockListHistory.clear();
		blockListPins.clear();
		blockListHistoryPosition = -1;
		blockListVisibleBlockCount = -1;
		blockListStatsDirty = true;
		navigatingBlockListHistory = false;
		if ( blockListBack ) blockListBack->setEnabled( false );
		if ( blockListForward ) blockListForward->setEnabled( false );
		if ( blockListBreadcrumb ) blockListBreadcrumb->setText( tr( "Loading..." ) );
		if ( blockListFooter ) blockListFooter->clear();
	} );
	connect( list, &NifTreeView::customContextMenuRequested, this, &NifSkope::contextMenu );
	connect( tree, &NifTreeView::sigCurrentIndexChanged, this, &NifSkope::select );
	connect( tree, &NifTreeView::customContextMenuRequested, this, &NifSkope::contextMenu );
	connect( tree, &NifTreeView::sigCurrentIndexChanged, refrbrwsr, &ReferenceBrowser::browse );
	// Block Details: double-clicking a link field's NAME column jumps to the
	// linked block (the Value column keeps its inline editor for retargeting)
	connect( tree, &NifTreeView::doubleClicked, this, [this]( const QModelIndex & idx ) {
		if ( !nif || !idx.isValid() || idx.model() != nif || idx.column() != 0 )
			return;
		if ( !nif->isLink( idx ) )
			return;
		const int link = nif->getLink( idx );
		if ( nif->isValidBlockNumber( link ) )
			select( nif->getBlockIndex( link ) );
	} );
	connect( header, &NifTreeView::customContextMenuRequested, this, &NifSkope::contextMenu );
	// no kfmtree connect: contextMenu returns immediately for any sender that is
	// not tree, list or header, so the wire only ever cost a dispatch

	// diff-vs-reference upkeep: edits re-derive the differing rows once per
	// burst; block insert/remove revalidates the reference; a fresh load
	// drops it entirely
	connect( nif, &NifModel::dataChanged, this, [this]() { queueDiffRecompute(); } );
	connect( nif, &NifModel::rowsInserted, this, [this]() { queueDiffRecompute(); } );
	connect( nif, &NifModel::rowsRemoved, this, [this]() { queueDiffRecompute(); } );
	connect( this, &NifSkope::beginLoading, this, [this]() { clearDiffReference(); } );

	// Create GLView
	/* ********************** */

	wwStartupMark( "widgets: models + block lists" );
	ogl = new GLView( nullptr );
	ogl->setObjectName( "OGL1" );
	ogl->setNif( nif );
	wwStartupMark( "widgets: gl view setNif" );	// the construct's sub-stages are the "gl view:" marks

	// Create InspectView
	/* ********************** */

	inspect = new InspectView;
	inspect->setNifModel( nif );
	inspect->setScene( ogl->getScene() );

	// Create Progress Bar
	/* ********************** */
	progress = new QProgressBar( this );	// re-parented into the viewport message line
	progress->setMaximumSize( 200, 18 );
	progress->setVisible( false );

	// Process progress events
	connect( nif, &NifModel::sigProgress, [this]( int c, int m ) {
		progress->setRange( 0, m );
		progress->setValue( c );
		qApp->processEvents();
	} );

	/*
	 * UI Init
	 * **********************
	 */

	// Init Scene and View
	graphicsView = ogl->createWindowContainer( this );

	/* The central area is the viewport WITH A FOOTER under it.
	 *
	 * Blender's 3D viewport carries its own header of editor-level controls -
	 * mode, the mode's menus, the transform widgets, overlays and shading - kept
	 * apart from the application topbar, and Blender lets that header sit at the
	 * top of the viewport or be flipped to the bottom. This fork had all of it
	 * fused into the window's top row, so a global menu and a transient viewport
	 * tool sat at one visual level competing for the same eye.
	 *
	 * The central widget is a column now: the header row, then the GL surface -
	 * header ABOVE the view, which is where Blender puts it by default. It is
	 * FILLED LATER, in restoreUi, by moving the mode and render toolbars into it,
	 * after QMainWindow::restoreState has had its say, since that replays a saved
	 * layout and would otherwise pull them back into the toolbar area behind us.
	 *
	 * A real QHBoxLayout rather than a run of sibling toolbars in a QMainWindow
	 * row, which is also what finally makes right-alignment possible: an
	 * expanding spacer works in a layout this program owns, and did nothing when
	 * the same controls were spread over five toolbars the main-window layout
	 * sized independently.
	 */
	{
		// Wave 165F: Make 3D Viewport a real draggable QDockWidget (matching PBRM Editor PreviewViewportPanel)
		// with 6px beveled corners, 6px #2d2f33 inner margin, and #444850/#636976 hover outline.
		setDockNestingEnabled( true );
		setCentralWidget( nullptr );
		auto * dViewport = new QDockWidget( tr( "3D Viewport" ), this );
		dViewport->setObjectName( QStringLiteral( "ViewportDock" ) );
		dViewport->setAllowedAreas( Qt::AllDockWidgetAreas );
		dViewport->setFeatures( QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable );

		QFrame * vpHost = new QFrame( dViewport );
		vpHost->setObjectName( QStringLiteral( "PreviewViewportPanel" ) );
		vpHost->setFrameShape( QFrame::NoFrame );
		vpHost->setAttribute( Qt::WA_StyledBackground, true );
		QVBoxLayout * col = new QVBoxLayout( vpHost );
		col->setContentsMargins( 6, 5, 6, 6 );
		col->setSpacing( 0 );

		// ViewportHeaderBar floats directly over the bottom of graphicsView (configured in restoreUi)
		viewportHeader = new QWidget( vpHost );
		viewportHeader->setObjectName( QStringLiteral( "ViewportHeaderBar" ) );
		QHBoxLayout * headerRow = new QHBoxLayout( viewportHeader );
		headerRow->setContentsMargins( 0, 0, 0, 0 );
		headerRow->setSpacing( 0 );

		QFrame * vpCanvasFrame = new QFrame( vpHost );
		vpCanvasFrame->setObjectName( QStringLiteral( "ViewportCanvasFrame" ) );
		vpCanvasFrame->setFrameShape( QFrame::NoFrame );
		vpCanvasFrame->setAttribute( Qt::WA_StyledBackground, true );
		QVBoxLayout * vpFrameLay = new QVBoxLayout( vpCanvasFrame );
		vpFrameLay->setContentsMargins( 1, 1, 1, 1 );
		vpFrameLay->setSpacing( 0 );
		vpFrameLay->addWidget( graphicsView, 1 );
		col->addWidget( vpCanvasFrame, 1 );
		dViewport->setWidget( vpHost );
		addDockWidget( Qt::LeftDockWidgetArea, dViewport );
	}

	setContextMenuPolicy( Qt::NoContextMenu );

	wwStartupMark( "window widgets" );
	// Set Actions
	initActions();
	wwStartupMark( "window actions" );

	// Dock Widgets
	initDockWidgets();
	wwStartupMark( "window docks" );

	// Toolbars
	initToolBars();

	// Menus
	initMenu();

	// Connections (that are required to load after all other inits)
	initConnections();
	wwStartupMark( "window toolbars + menus" );

	/* The Water Marking dock (src/features/far-lod/watermarkpanel.cpp): marking water
	 * direction by hand on a .lodl, which bungo asked for on 2026-09-09.
	 * One call, because the dock, its entry in the Workspaces dropdown, its
	 * canvas and its self-test are all built in that file -- the other
	 * manager docks are created in nifskope_ui.cpp, which another lane held
	 * open when this was written, and this turned out to be the better seam. */
	waterMarkInstall( this );

	connect( options, &SettingsDialog::saveSettings, this, &NifSkope::updateSettings );
	connect( options, &SettingsDialog::saveSettings, this, [this]() {
		// The Library root may have changed. Rebind stars immediately to the
		// Favorites.json belonging to that root, including in explicit browse mode.
		applyNifBrowserFavourites();
		if ( bsaProxyModel ) bsaProxyModel->invalidate();
	} );
	// Rebindable QAction shortcuts: apply stored overrides now that every
	// action exists, and re-apply after each settings save (the Shortcuts
	// pane writes before this connection runs, so the values are current)
	applyShortcutOverrides();
	connect( options, &SettingsDialog::saveSettings, this, &NifSkope::applyShortcutOverrides );
	if ( !backgroundWorkspaceDocument ) {
		connect( options, &SettingsDialog::saveSettings, this,
			[this]() { QTimer::singleShot( 0, this, &NifSkope::populateConfiguredNifBrowser ); } );
		connect( options, &SettingsDialog::localeChanged, this, &NifSkope::sltLocaleChanged );
		connect( this, &NifSkope::completeLoading, this,
			[this]( bool success, const QString & ) {
				if ( !success )
					return;
				/* An explicitly opened archive or game folder is the USER'S tree,
				 * not one we built, and loading a nif out of it must not replace
				 * it with the configured "Available NIFs" tree.
				 *
				 * `configuredIndexLive` in populateConfiguredNifBrowserNow is
				 * `currentArchive && currentArchivePath.isEmpty()`, so browse mode
				 * can never take the cheap path — every load fell through to the
				 * full teardown and rebuilt from the configured resource paths
				 * instead. And the teardown does more than reset the view: it
				 * deletes currentArchive and clears currentArchiveNames, after
				 * which openArchiveFileString returns immediately on its
				 * `currentArchiveNames.empty()` guard. So the first load from a
				 * browsed archive also made every later file in it unopenable.
				 *
				 * Refresh, the source toggles and a settings change still rebuild:
				 * those are deliberate gestures. This suppresses only the
				 * load-triggered one. Guarding inside populateConfiguredNifBrowser
				 * instead would strand nifBrowserPopulatePending, which is cleared
				 * only once the real populate runs.
				 */
				if ( !currentArchivePath.isEmpty() )
					return;
				QTimer::singleShot( 0, this, &NifSkope::populateConfiguredNifBrowser );
			} );
		connect( qApp, &QApplication::lastWindowClosed, this, &NifSkope::exitRequested );
	}

	sessionDocumentWindows.append( this );
	initDocumentSession();
	connect( nif->undoStack, &QUndoStack::cleanChanged, this,
		[this]( bool ) {
			NifSkope::refreshAllDocumentSessions();
			updateHeaderPresentation();
		} );
	refreshAllDocumentSessions();
}

void NifSkope::exitRequested()
{
	if ( applicationEventFilterInstalled ) {
		qApp->removeEventFilter( this );
		applicationEventFilterInstalled = false;
	}
	// Must disconnect from this signal as it's set once for each widget for some reason
	disconnect( qApp, &QApplication::lastWindowClosed, this, &NifSkope::exitRequested );

	if ( options ) {
		delete options;
		options = nullptr;
	}
}

NifSkope::~NifSkope()
{
	// work around crash that would occur if the UV editor is still open and it is the last window
	disconnect( qApp, &QApplication::lastWindowClosed, this, &NifSkope::exitRequested );
	if ( applicationEventFilterInstalled ) {
		qApp->removeEventFilter( this );
		applicationEventFilterInstalled = false;
	}

	sessionDocumentWindows.removeAll( this );
	refreshAllDocumentSessions();
	delete ui;
	if ( currentArchive )
		delete currentArchive;
}

QList<NifSkope *> NifSkope::openDocuments()
{
	QList<NifSkope *> documents;
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document ) documents << document;
	return documents;
}

QList<NifSkope *> NifSkope::selectedWorkspaceDocuments()
{
	QList<NifSkope *> documents;
	NifSkope * context = workspaceForNewDocuments();
	NifSkope * group = context ? context->workspaceGroupRoot() : nullptr;
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document && ( !group || document->workspaceGroupRoot() == group )
			&& document->sessionCollectionMember
			&& document->sessionPreviewVisible && !document->sessionPreviewUnloaded )
			documents << document;
	return documents;
}

/*! The faceBones donor, marked from a Loaded NIFs row and remembered.
 *
 *  A raw pointer with no ownership, exactly like the workspace skeleton: it is
 *  compared against loaded models and cleared when the model it names goes away.
 *  Nothing is held open on its behalf.
 */
/* A QPointer, NOT a scan of the document lists.
 *
 * The mark has to disappear when the file it names does, and the first attempt
 * checked that by looking for the model among the open and selected documents —
 * which quietly threw away any model those lists do not carry, and answered "no
 * donor is marked" the instant one was. NifModel is a QObject, so a QPointer
 * nulls itself on destruction with no assumption about where the model is
 * registered. That is the actual question being asked: is it still alive.
 */
static QPointer<NifModel> wwFaceDonorModel;
static QString wwFaceDonorName;

NifModel * NifSkope::workspaceFaceDonor()
{
	if ( !wwFaceDonorModel )
		wwFaceDonorName.clear();
	return wwFaceDonorModel.data();
}

QString NifSkope::workspaceFaceDonorName()
{
	return workspaceFaceDonor() ? wwFaceDonorName : QString();
}

void NifSkope::setWorkspaceFaceDonor( NifModel * model, const QString & displayName )
{
	wwFaceDonorModel = model;
	wwFaceDonorName = model ? displayName : QString();
}

QList<QPair<NifModel *, QString>> NifSkope::selectedWorkspaceModels()
{
	QList<QPair<NifModel *, QString>> models;
	NifSkope * context = workspaceForNewDocuments();
	NifSkope * group = context ? context->workspaceGroupRoot() : nullptr;
	for ( NifSkope * document : NifSkope::selectedWorkspaceDocuments() )
		models << qMakePair( document->nif, document->currentFile );
	for ( BackgroundNifDocument * document : std::as_const( sessionBackgroundDocuments ) )
		if ( document && ( !group || document->workspaceRoot == group )
			&& document->selectedInWorkspace() )
			models << qMakePair( document->nif, document->currentFile );
	return models;
}

NifSkope * NifSkope::documentForModel( const NifModel * model )
{
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document && document->nif == model )
			return document;
	return nullptr;
}

/*! Which window a newly generated document should appear in.
 *
 *  The window that owns the model it was made from is the honest answer, and it
 *  is the one a spell cast on an open document has. It is NOT always available:
 *  a Loaded NIFs row owns a model and no window at all, and that is exactly the
 *  case that generates one — so fall back to whichever window is active, then to
 *  any window, rather than refusing to place the result.
 */
NifSkope * NifSkope::workspaceForNewDocuments( const NifModel * from )
{
	if ( NifSkope * owner = from ? documentForModel( from ) : nullptr )
		return owner;
	if ( auto * active = qobject_cast<NifSkope *>( qApp->activeWindow() ) )
		return active;
	const QList<NifSkope *> documents = openDocuments();
	return documents.isEmpty() ? nullptr : documents.first();
}

QString NifSkope::documentDisplayName() const
{
	QString name = QFileInfo( currentFile ).fileName();
	if ( name.isEmpty() )
		name = tr( "Untitled" );
	if ( isWindowModified() || ( nif && nif->undoStack && !nif->undoStack->isClean() ) )
		name += QStringLiteral( " *" );
	return name;
}

void NifSkope::initDocumentSession()
{
	// Keep a non-visual tab model for the existing document switching logic;
	// the actual session UI is an expandable Loaded NIFs category in the NIF
	// Browser tree.
	documentTabs = new QTabBar( this );
	documentTabs->setObjectName( QStringLiteral( "OpenNifDocumentTabs" ) );
	documentTabs->hide();
	connect( documentTabs, &QTabBar::currentChanged, this, &NifSkope::activateDocumentTab );
	connect( documentTabs, &QTabBar::tabCloseRequested, this, [this]( int index ) {
		if ( index < 0 || index >= documentTabWindows.size() ) return;
		NifSkope * document = documentTabWindows.at( index );
		if ( !document ) return;
		if ( document != this && ( document->isWindowModified()
			|| !document->nif->undoStack->isClean() ) ) {
			activateDocumentTab( index );
			QTimer::singleShot( 0, document, &QWidget::close );
		} else document->close();
	} );
}

NifSkope * NifSkope::workspaceGroupRoot() const
{
	return workspaceRoot ? workspaceRoot : const_cast<NifSkope *>( this );
}

bool NifSkope::sharesWorkspaceGroup( const NifSkope * document ) const
{
	return document && document->workspaceGroupRoot() == workspaceGroupRoot();
}

QList<BackgroundNifDocument *> NifSkope::workspaceBackgroundDocuments() const
{
	QList<BackgroundNifDocument *> documents;
	NifSkope * group = workspaceGroupRoot();
	for ( BackgroundNifDocument * document : std::as_const( sessionBackgroundDocuments ) )
		if ( document && document->workspaceRoot == group )
			documents.append( document );
	return documents;
}

void NifSkope::rebuildDocumentTabs()
{
	if ( !documentTabs )
		return;
	QSignalBlocker blocker( documentTabs );
	while ( documentTabs->count() > 0 )
		documentTabs->removeTab( documentTabs->count() - 1 );
	documentTabWindows.clear();
	int current = -1;
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
		if ( !sharesWorkspaceGroup( document ) ) continue;
		int tab = documentTabs->addTab( document == this
			? tr( "Primary: %1" ).arg( document->documentDisplayName() )
			: document->documentDisplayName() );
		documentTabWindows << document;
		if ( document == this ) current = tab;
		if ( document != this ) {
			documentTabs->setTabIcon( tab, style()->standardIcon(
				document->sessionPreviewVisible && !document->sessionPreviewUnloaded
					? QStyle::SP_DialogApplyButton : QStyle::SP_DialogCancelButton ) );
			documentTabs->setTabToolTip( tab, document->sessionPreviewVisible
				&& !document->sessionPreviewUnloaded
				? tr( "Secondary document visible in the combined viewport" )
				: tr( "Secondary document excluded from the combined viewport" ) );
		} else {
			documentTabs->setTabToolTip( tab, tr( "Primary editable document" ) );
		}
	}
	if ( current >= 0 ) documentTabs->setCurrentIndex( current );
	documentTabs->hide();
	rebuildLoadedNifsBrowserGroup();
}

void NifSkope::onWwDocumentTabChanged( int idx )
{
	if ( !wwDocTabs || idx < 0 || idx >= wwDocTabs->count() )
		return;
	const QVariantMap data = wwDocTabs->tabData( idx ).toMap();
	const QString kind = data.value( QStringLiteral( "kind" ) ).toString();
	const qulonglong ptrVal = data.value( QStringLiteral( "ptr" ) ).toULongLong();
	if ( kind == QLatin1String( "win" ) && ptrVal ) {
		auto * doc = reinterpret_cast<NifSkope *>( quintptr( ptrVal ) );
		if ( doc && doc != this && sessionDocumentWindows.contains( doc ) ) {
			if ( isMaximized() )
				doc->showMaximized();
			else
				doc->setGeometry( geometry() );
			doc->show();
			doc->raise();
			doc->activateWindow();
			this->hide();
			doc->refreshDocumentTabs();
		}
	}
}

void NifSkope::refreshDocumentTabs()
{
	if ( !wwDocTabs )
		return;
	QSignalBlocker blocker( wwDocTabs );
	while ( wwDocTabs->count() > 0 )
		wwDocTabs->removeTab( wwDocTabs->count() - 1 );

	auto attachCloseBtn = [this]( int tabIdx, const QString & kind, qulonglong ptrVal, bool canClose ) {
		if ( !canClose )
			return;
		auto * holder = new QWidget( wwDocTabs );
		auto * holderLayout = new QHBoxLayout( holder );
		holderLayout->setContentsMargins( 4, 0, 6, 0 );
		holderLayout->setSpacing( 0 );
		auto * closeBtn = new QToolButton( holder );
		closeBtn->setObjectName( QStringLiteral( "TabCloseButton" ) );
		{
			auto makeX = []( const QColor & col ) {
				QPixmap pm( 20, 20 );
				pm.setDevicePixelRatio( 2.0 );
				pm.fill( Qt::transparent );
				QPainter p( &pm );
				p.setRenderHint( QPainter::Antialiasing, true );
				p.setPen( QPen( col, 1.4, Qt::SolidLine, Qt::RoundCap ) );
				p.drawLine( QPointF( 2.2, 2.2 ), QPointF( 7.8, 7.8 ) );
				p.drawLine( QPointF( 7.8, 2.2 ), QPointF( 2.2, 7.8 ) );
				return pm;
			};
			QIcon icon;
			icon.addPixmap( makeX( QColor( 0xa8, 0xae, 0xb8 ) ), QIcon::Normal );
			icon.addPixmap( makeX( QColor( 0xff, 0xff, 0xff ) ), QIcon::Active );
			closeBtn->setIcon( icon );
			closeBtn->setIconSize( QSize( 10, 10 ) );
		}
		closeBtn->setFixedSize( 18, 18 );
		closeBtn->setAutoRaise( true );
		closeBtn->setFocusPolicy( Qt::NoFocus );
		closeBtn->setToolTip( tr( "Close file" ) );
		holderLayout->addWidget( closeBtn, 0, Qt::AlignCenter );
		connect( closeBtn, &QToolButton::clicked, this, [this, kind, ptrVal]() {
			if ( kind == QLatin1String( "win" ) && ptrVal ) {
				auto * doc = reinterpret_cast<NifSkope *>( quintptr( ptrVal ) );
				if ( !doc || !sessionDocumentWindows.contains( doc ) )
					return;
				if ( doc == this ) {
					if ( sessionDocumentWindows.size() > 1 ) {
						const int myPos = sessionDocumentWindows.indexOf( doc );
						NifSkope * nextDoc = ( myPos > 0 ) ? sessionDocumentWindows.at( myPos - 1 ) : sessionDocumentWindows.at( 1 );
						if ( nextDoc && nextDoc != this ) {
							if ( isMaximized() ) nextDoc->showMaximized();
							else nextDoc->setGeometry( geometry() );
							nextDoc->show();
							nextDoc->raise();
							nextDoc->activateWindow();
						}
						doc->close();
					} else if ( nif ) {
						nif->clear();
						currentFile.clear();
						refreshDocumentTabs();
					}
				} else {
					doc->close();
				}
			} else if ( kind == QLatin1String( "bg" ) && ptrVal ) {
				auto * bg = reinterpret_cast<BackgroundNifDocument *>( quintptr( ptrVal ) );
				if ( bg && workspaceBackgroundDocuments().contains( bg ) ) {
					removeBackgroundDocument( bg );
					refreshDocumentTabs();
				}
			}
		} );
		wwDocTabs->setTabButton( tabIdx, QTabBar::RightSide, holder );
	};

	int currentIdx = -1;
	bool sawSelf = false;
	// Wave 207: Top bar lists isolated Scene containers (each NifSkope tab owns its own
	// independent Loaded files list). Extra loaded files stay in Loaded files at the bottom
	// and show as a (+N) count badge on their parent top tab rather than spawning extra tabs.
	for ( NifSkope * doc : std::as_const( sessionDocumentWindows ) ) {
		if ( !doc )
			continue;
		if ( doc == this )
			sawSelf = true;
		const QList<BackgroundNifDocument *> extraLoaded = doc->workspaceBackgroundDocuments();
		QString label = doc->documentDisplayName();
		if ( label.isEmpty() )
			label = tr( "Untitled" );
		if ( !extraLoaded.isEmpty() )
			label += QStringLiteral( " (+%1)" ).arg( extraLoaded.size() );
		bool anyDirty = doc->isWindowModified();
		QStringList tipLines;
		tipLines << ( doc->currentFile.isEmpty() ? doc->documentDisplayName() : QDir::toNativeSeparators( doc->currentFile ) );
		for ( BackgroundNifDocument * bg : extraLoaded ) {
			if ( !bg ) continue;
			if ( bg->isModified() ) anyDirty = true;
			tipLines << QStringLiteral( "  + %1" ).arg( bg->displayName() );
		}
		if ( anyDirty )
			label += QStringLiteral( " *" );
		const int idx = wwDocTabs->addTab( label );
		QVariantMap data;
		data.insert( QStringLiteral( "kind" ), QStringLiteral( "win" ) );
		data.insert( QStringLiteral( "ptr" ), qulonglong( reinterpret_cast<quintptr>( doc ) ) );
		wwDocTabs->setTabData( idx, data );
		wwDocTabs->setTabToolTip( idx, tipLines.join( QLatin1Char( '\n' ) ) );
		const bool canClose = ( sessionDocumentWindows.size() > 1 ) || !doc->currentFile.isEmpty() || ( doc->nif && doc->nif->getBlockCount() > 0 );
		attachCloseBtn( idx, QStringLiteral( "win" ), qulonglong( reinterpret_cast<quintptr>( doc ) ), canClose );
		if ( doc == this )
			currentIdx = idx;
	}
	if ( !sawSelf ) {
		QString label = documentDisplayName();
		if ( label.isEmpty() )
			label = tr( "Untitled" );
		if ( isWindowModified() )
			label += QStringLiteral( " *" );
		const int idx = wwDocTabs->addTab( label );
		QVariantMap data;
		data.insert( QStringLiteral( "kind" ), QStringLiteral( "win" ) );
		data.insert( QStringLiteral( "ptr" ), qulonglong( reinterpret_cast<quintptr>( this ) ) );
		wwDocTabs->setTabData( idx, data );
		wwDocTabs->setTabToolTip( idx, currentFile.isEmpty() ? label : QDir::toNativeSeparators( currentFile ) );
		attachCloseBtn( idx, QStringLiteral( "win" ), qulonglong( reinterpret_cast<quintptr>( this ) ), !currentFile.isEmpty() );
		currentIdx = idx;
	}
	if ( currentIdx >= 0 )
		wwDocTabs->setCurrentIndex( currentIdx );
	wwDocTabs->updateGeometry();
	if ( wwDocTopBar && wwDocTopBar->layout() )
		wwDocTopBar->layout()->activate();
}

/*! The row menu of a loaded ANIMATION in the Loaded-files list.
 *
 *  Lane FILESTAB. Two items and no more: play it, or drop it. Unload is the
 *  only caller of HkxPlayback::unload() in the program -- the restore it does
 *  is byte-exact, and tests/spells/files_tab.sh gate (4) is that claim.
 */
void NifSkope::showLoadedClipMenu( const QString & clipName, const QPoint & globalPos )
{
	if ( !ogl ) return;
	Scene * sc = ogl->getScene();
	if ( !sc || !sc->hkx || !sc->hkx->has( clipName ) ) return;

	QMenu menu( this );
	QAction * play = menu.addAction( tr( "Play This Animation" ) );
	play->setEnabled( sc->hkx->activeName() != clipName );
	play->setToolTip( tr( "Make it the sequence the transport plays" ) );
	menu.addSeparator();
	QAction * drop = menu.addAction( tr( "Unload Animation" ) );
	drop->setToolTip( tr( "Drop this clip and put every bone it posed back "
		"exactly as it was" ) );
	menu.setToolTipsVisible( true );

	QAction * chosen = menu.exec( globalPos );
	if ( chosen == play ) {
		ogl->setSceneSequence( clipName );
		rebuildLoadedNifsBrowserGroup();
	} else if ( chosen == drop ) {
		if ( wwFilesTabUnloadAnimation( ogl, clipName ) )
			rebuildLoadedNifsBrowserGroup();
	}
}

/*! WW_FILESTAB_TEST seam: show the Files page and rebuild its tree NOW.
 *
 *  A harness forces the state it measures. The populate is otherwise deferred
 *  while the left editor is on another page, so a harness that only set the
 *  resource roots would census an empty tree and pass nothing.
 */
void NifSkope::wwFilesTabShowAndRebuild()
{
	setLeftColumnMode( LeftNifs );
	if ( dLeft ) dLeft->show();
	nifBrowserIndexSignature.clear();
	nifBrowserTreeSignature.clear();
	populateConfiguredNifBrowserNow();
}

/*! WW_FILESTAB_TEST seam: put one row in the Files tree and open it exactly
 *  as a double-click on that row does -- a real row with the real role data,
 *  through the view's own doubleClicked signal, so the gate exercises the
 *  route the user takes and not a private back door. */
void NifSkope::wwFilesTabOpenRow( const QString & diskPath )
{
	if ( !bsaModel || !bsaProxyModel || !bsaView ) return;
	auto * name = new QStandardItem( QFileInfo( diskPath ).fileName() );
	name->setData( NifBrowserLooseFile, NifBrowserSourceRole );
	auto * path = new QStandardItem( diskPath );
	path->setData( NifBrowserLooseFile, NifBrowserSourceRole );
	bsaModel->appendRow( { name, path, new QStandardItem() } );
	const QModelIndex proxy = bsaProxyModel->mapFromSource( name->index() );
	if ( proxy.isValid() )
		emit bsaView->doubleClicked( proxy );
}

/*! WW_ARCHLOCK_TEST seam (lane ARCHLOCK1, 2026-09-17): put one CONFIGURED-
 *  RESOURCE row in the Files tree and open it exactly as a double-click on
 *  that row does.
 *
 *  wwFilesTabOpenRow above makes a LOOSE row, and a loose row opens through
 *  openFile(): the document gets a real file name, NifModel::load derives a
 *  data path from it, and its own GameResources::init_archives() builds the
 *  shared index with no lock held. That route never hung, which is why the
 *  first probe of this bug could not reproduce it.
 *
 *  A CONFIGURED row goes to openConfiguredNif() -> loadConfiguredNifIntoDocument(),
 *  which loads the bytes out of the configured archive through a QBuffer. The
 *  model never sees a file name, so its data path is EMPTY, so it never builds
 *  an index of its own and every lookup falls through to the parent -- which is
 *  bungo's route, and the one that deadlocked. */
void NifSkope::wwFilesTabOpenConfiguredRow( int game, const QString & virtualPath )
{
	if ( !bsaModel || !bsaProxyModel || !bsaView ) return;
	auto * name = new QStandardItem( virtualPath.section( QChar( '/' ), -1 ) );
	name->setData( NifBrowserConfiguredResource, NifBrowserSourceRole );
	name->setData( game, NifBrowserGameRole );
	auto * path = new QStandardItem( virtualPath );
	path->setData( NifBrowserConfiguredResource, NifBrowserSourceRole );
	path->setData( game, NifBrowserGameRole );
	bsaModel->appendRow( { name, path, new QStandardItem() } );
	const QModelIndex proxy = bsaProxyModel->mapFromSource( name->index() );
	if ( proxy.isValid() )
		emit bsaView->doubleClicked( proxy );
}

void NifSkope::rebuildLoadedNifsBrowserGroup()
{
	if ( !loadedNifsModel ) return;
	syncingLoadedNifsSelection = true;
	loadedNifsModel->removeRows( 0, loadedNifsModel->rowCount() );
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
		if ( !sharesWorkspaceGroup( document ) ) continue;
		const bool primary = document == this;
		// The primary document always appears in its own Loaded NIFs list, even
		// when it was never explicitly enrolled, so the marked-primary row and
		// the viewport always agree about what is being edited.
		if ( !primary && !document->sessionCollectionMember ) continue;
		/* An empty, unsaved primary is not worth a row.
		 *
		 * The rule above exists so the marked-primary row and the viewport always
		 * agree about what is being edited — but a document with no file and no
		 * blocks is not editing anything, so the row said "Untitled" and could not be
		 * removed, because Remove from Loaded NIFs is disabled for the primary. That
		 * is the state NifSkope starts in, so the list opened with a row nobody
		 * asked for and nothing could get rid of.
		 *
		 * Content brings it back: a scratch document being built up must not vanish
		 * just because it has never been saved.
		 */
		if ( primary && document->currentFile.isEmpty() && !document->isWindowModified()
			&& ( !document->nif || document->nif->undoStack->isClean() ) ) {
			continue;
		}
		const quintptr pointer = reinterpret_cast<quintptr>( document );
		const bool visible = document->sessionPreviewVisible && !document->sessionPreviewUnloaded;
		auto * name = new QStandardItem( document->documentDisplayName() );
		name->setEditable( false );
		name->setDragEnabled( true );
		name->setDropEnabled( false );
		name->setData( qulonglong( pointer ), NifBrowserDocumentRole );
		/* NO ICON ON THE ITEM. The arrow that marks the primary used to be
		 * QStyle::SP_ArrowRight set here, which is the platform's black triangle
		 * and takes no notice of the skin. The delegate draws it for every row
		 * now — accent on the primary, inert grey on the rest — so the model no
		 * longer has to know which document is primary at all.
		 *
		 * Row COLOUR is selection only, as before: a visible row used to be
		 * painted as though it were selected, which left no way to see what
		 * actually was. */
		QStringList tooltip;
		tooltip << ( primary ? tr( "Primary editable document" )
			: ( visible
				? tr( "Visible in the workspace and available to workspace tools" )
				: tr( "Hidden — click the eye to show it" ) ) );
		if ( document->isWindowModified()
			|| ( document->nif && document->nif->undoStack
				&& !document->nif->undoStack->isClean() ) )
			tooltip << tr( "Unsaved changes" );
		if ( !document->currentFile.isEmpty() )
			tooltip << QDir::toNativeSeparators( document->currentFile );
		name->setToolTip( tooltip.join( QLatin1Char( '\n' ) ) );
		loadedNifsModel->appendRow( name );
	}
	// Data-only background documents share the secondary palette; they can never
	// be the primary row because promotion always goes through a real window.
	for ( BackgroundNifDocument * document : workspaceBackgroundDocuments() ) {
		if ( !document ) continue;
		const bool visible = document->selectedInWorkspace();
		auto * name = new QStandardItem( document->displayName() );
		name->setEditable( false );
		name->setDragEnabled( true );
		name->setDropEnabled( false );
		name->setData( qulonglong( reinterpret_cast<quintptr>( document ) ),
			NifBrowserBackgroundDocumentRole );
		QStringList tooltip;
		tooltip << ( visible
			? tr( "Visible in the workspace and available to workspace tools" )
			: tr( "Hidden — click the eye to show it" ) );
		if ( document->isModified() )
			tooltip << tr( "Unsaved changes — use Save As from the row menu" );
		if ( !document->currentFile.isEmpty() )
			tooltip << QDir::toNativeSeparators( document->currentFile );
		name->setToolTip( tooltip.join( QLatin1Char( '\n' ) ) );
		loadedNifsModel->appendRow( name );
	}
	/* LOADED ANIMATIONS SIT BESIDE THE MODELS (lane FILESTAB, bungo 2026-09-10:
	 * "rename Loaded NIFs to Loaded Files").
	 *
	 * A clip is not a document -- it has no NifModel and no window -- so it
	 * carries neither of the document roles and the row delegate finds no marks
	 * to draw on it. What tells it apart at a glance is its own icon, a play
	 * triangle in the skin's toggle colour, and its row menu is the one place
	 * HkxPlayback::unload() is reachable from.
	 */
	if ( ogl ) {
		Scene * clipScene = ogl->getScene();
		if ( clipScene && clipScene->hkx ) {
			const QString playing = clipScene->hkx->activeName();
			const QStringList clipNames = clipScene->hkx->names();
			for ( const QString & clipName : clipNames ) {
				auto * row = new QStandardItem( clipName );
				row->setEditable( false );
				row->setDragEnabled( false );
				row->setDropEnabled( false );
				row->setIcon( wwFilesTabClipIcon() );
				row->setData( clipName, NifBrowserClipRole );
				QStringList clipTip;
				clipTip << ( clipName == playing
					? tr( "Loaded animation \xE2\x80\x94 playing" )
					: tr( "Loaded animation \xE2\x80\x94 right-click to play or unload it" ) );
				if ( const HkxClipEntry * e = clipScene->hkx->find( clipName );
					 e && !e->path.isEmpty() )
					clipTip << QDir::toNativeSeparators( e->path );
				row->setToolTip( clipTip.join( QLatin1Char( '\n' ) ) );
				loadedNifsModel->appendRow( row );
			}
		}
	}
	if ( loadedNifsView ) {
		loadedNifsView->header()->setStretchLastSection( true );
		loadedNifsView->viewport()->update();
	}
	// setRowHidden asks QTreeView for live row geometry. During the initial model
	// rebuild that geometry is still settling, and an empty query has no work to
	// do anyway. A real active query is reapplied after rebuild as intended.
	if ( loadedNifsFilter && !loadedNifsFilter->text().trimmed().isEmpty() )
		applyLoadedNifsFilter();
	else
		updateLoadedNifsPresentation();
	syncingLoadedNifsSelection = false;
	refreshDocumentTabs();
}

void NifSkope::applyLoadedNifsFilter()
{
	if ( !loadedNifsView || !loadedNifsModel )
		return;
	const QString needle = loadedNifsFilter ? loadedNifsFilter->text().trimmed() : QString();
	for ( int row = 0; row < loadedNifsModel->rowCount(); row++ ) {
		const QString name = loadedNifsModel->index( row, 0 ).data( Qt::DisplayRole ).toString();
		loadedNifsView->setRowHidden( row, QModelIndex(),
			!needle.isEmpty() && !name.contains( needle, Qt::CaseInsensitive ) );
	}
	updateLoadedNifsPresentation();
}

void NifSkope::updateLoadedNifsPresentation()
{
	if ( !loadedNifsView || !loadedNifsModel ) return;
	const int total = loadedNifsModel->rowCount();
	int shown = 0;
	for ( int row = 0; row < total; row++ )
		if ( !loadedNifsView->QTreeView::isRowHidden( row, QModelIndex() ) ) shown++;
	const bool filtering = loadedNifsFilter
		&& !loadedNifsFilter->text().trimmed().isEmpty();
	QString title;
	if ( filtering )
		title = tr( "Loaded files · %1 of %2" ).arg( shown ).arg( total );
	else if ( total == 1 )
		title = tr( "Loaded file · 1" );
	else
		title = tr( "Loaded files · %1" ).arg( total );
	loadedNifsModel->setHeaderData( 0, Qt::Horizontal, title, Qt::DisplayRole );

	auto * view = static_cast<LoadedNifsTreeView *>( loadedNifsView );
	if ( total == 0 )
		view->setEmptyMessage( tr( "Drag a file here, or right-click to add files." ) );
	else if ( filtering && shown == 0 )
		view->setEmptyMessage( tr( "No loaded files match “%1”." )
			.arg( loadedNifsFilter->text().trimmed() ) );
	else
		view->setEmptyMessage( QString() );
}

/* Selection and visibility are SEPARATE, and used not to be.
 *
 * Selecting rows used to set sessionPreviewVisible from the selection, and
 * rebuildLoadedNifsBrowserGroup used to select rows back from it. That made the
 * two indistinguishable: clicking a row to aim a menu at it hid everything else,
 * so there was no way to say "operate on this one" without also changing what the
 * viewport was showing.
 *
 * They answer different questions. Selection is "which rows is the next command
 * about" — it is what the multi-row merge menu reads. Visibility is "what is
 * drawn", and it belongs to the row's own eye toggle and nothing else.
 *
 * There is deliberately no handler here now. It is kept as a function because the
 * view is built before its selection model exists, and the call site documents
 * that the absence is a decision rather than an oversight.
 */
void NifSkope::wireLoadedNifsSelection()
{
}

void NifSkope::activateDocumentTab( int index )
{
	if ( index < 0 || index >= documentTabWindows.size() )
		return;
	NifSkope * document = documentTabWindows.at( index );
	if ( !document || document == this )
		return;
	if ( document->sessionCollectionMember ) {
		document->sessionPreviewVisible = true;
		document->sessionPreviewUnloaded = false;
	}
	// The NIF Browser is a session-level workflow even though each document
	// retains its own window/model. Lazily mirror the selected archive/game
	// folder into a document the first time it becomes primary.
	if ( !currentArchivePath.isEmpty() && document->currentArchivePath.isEmpty() )
		document->openArchive( currentArchivePath );
	document->setGeometry( geometry() );
	if ( applicationEventFilterInstalled ) {
		qApp->removeEventFilter( this );
		applicationEventFilterInstalled = false;
	}
	if ( !document->applicationEventFilterInstalled ) {
		qApp->installEventFilter( document );
		document->applicationEventFilterInstalled = true;
	}
	if ( isMaximized() ) document->showMaximized();
	else document->showNormal();
	document->raise();
	document->activateWindow();
	hide();
	if ( !document->configuredNifBrowserPopulated )
		QTimer::singleShot( 0, document, &NifSkope::populateConfiguredNifBrowser );
	document->refreshSessionPreview();
	refreshAllDocumentSessions();
}

void NifSkope::showDocumentTabMenu( const QPoint & pos )
{
	if ( !documentTabs ) return;
	int index = documentTabs->tabAt( pos );
	if ( index < 0 || index >= documentTabWindows.size() ) return;
	NifSkope * document = documentTabWindows.at( index );
	if ( !document ) return;
	showDocumentMenu( document, documentTabs->mapToGlobal( pos ) );
}

NifSkope * NifSkope::documentFromBrowserIndex( const QModelIndex & index ) const
{
	if ( !index.isValid() ) return nullptr;
	QModelIndex name = index.sibling( index.row(), 0 );
	const quintptr pointer = quintptr( name.data( NifBrowserDocumentRole ).toULongLong() );
	if ( !pointer ) return nullptr;
	NifSkope * document = reinterpret_cast<NifSkope *>( pointer );
	return sessionDocumentWindows.contains( document ) ? document : nullptr;
}

BackgroundNifDocument * NifSkope::backgroundDocumentFromBrowserIndex( const QModelIndex & index ) const
{
	if ( !index.isValid() ) return nullptr;
	QModelIndex name = index.sibling( index.row(), 0 );
	const quintptr pointer = quintptr( name.data( NifBrowserBackgroundDocumentRole ).toULongLong() );
	if ( !pointer ) return nullptr;
	BackgroundNifDocument * document = reinterpret_cast<BackgroundNifDocument *>( pointer );
	return sessionBackgroundDocuments.contains( document ) ? document : nullptr;
}

void NifSkope::showDocumentMenu( NifSkope * document, const QPoint & globalPos )
{
	// The primary shows in its own list even without being an enrolled member;
	// its menu still offers the whole-workspace and close actions.
	if ( !document || ( document != this && !document->sessionCollectionMember ) ) return;
	const int index = documentTabWindows.indexOf( document );
	if ( index < 0 ) return;
	QMenu menu( this );
	QAction * makePrimary = menu.addAction( tr( "Make Primary / Edit" ) );
	makePrimary->setEnabled( document != this );
	menu.addSeparator();
	QAction * asSkeleton = menu.addAction( tr( "Use as Skeleton for Loaded files" ) );
	asSkeleton->setIcon( skeletonMarkIcon() );
	asSkeleton->setCheckable( true );
	asSkeleton->setChecked( ogl && document->nif && ogl->workspaceSkeleton() == document->nif );
	asSkeleton->setToolTip( tr( "Every other loaded file evaluates its bones against this file, "
		"by name, so skinned pieces snap onto it instead of sitting at bind pose. Nothing snaps "
		"until a skeleton is marked; unmark to put everything back." ) );
	QAction * asFaceDonor = menu.addAction( tr( "Use as Face Donor for faceBones" ) );
	asFaceDonor->setIcon( faceDonorMarkIcon() );
	asFaceDonor->setCheckable( true );
	asFaceDonor->setChecked( document->nif && NifSkope::workspaceFaceDonor() == document->nif );
	asFaceDonor->setToolTip( tr( "The rigging steps take their sculpt bones from this file "
		"without asking each time. Mark the vanilla head's _faceBones.nif; it is read, never "
		"written to." ) );
	QAction * asWeapon = menu.addAction( tr( "Use as Weapon Part" ) );
	asWeapon->setIcon( weaponMarkIcon() );
	asWeapon->setCheckable( true );
	asWeapon->setChecked( document->nif && nifIsWeaponMarked( document->nif ) );
	asWeapon->setToolTip( weaponMarkTip() );
	QAction * asFollower = menu.addAction( tr( "Follow the Skeleton's Pose" ) );
	asFollower->setIcon( poseFollowMarkIcon() );
	asFollower->setCheckable( true );
	asFollower->setChecked( ogl && document->nif && ogl->isWorkspaceFollower( document->nif ) );
	asFollower->setToolTip( poseFollowTip() );
	menu.addSeparator();
	QAction * visible = menu.addAction( tr( "Visible in Workspace" ) );
	visible->setCheckable( true );
	visible->setChecked( document->sessionPreviewVisible && !document->sessionPreviewUnloaded );
	visible->setEnabled( true );
	QAction * ghost = menu.addAction( tr( "Semi-Transparent in Workspace" ) );
	ghost->setCheckable( true );
	ghost->setChecked( document->sessionPreviewGhost );
	// ...and the primary keeps both, for the same reason its row does: hiding and
	// ghosting the document being edited is a real thing to want and a real thing
	// the viewport now does. The menu and the strip read and write one state, so
	// leaving these disabled would have made the menu contradict the row.
	ghost->setEnabled( true );
	QAction * isolate = menu.addAction( tr( "Isolate with Primary" ) );
	isolate->setEnabled( document != this );
	QAction * showAll = menu.addAction( tr( "Show All Secondary Files" ) );
	QAction * hideAll = menu.addAction( tr( "Hide All Secondary Files" ) );
	menu.addSeparator();
	QAction * freeze = menu.addAction( tr( "Freeze Animation…" ) );
	freeze->setEnabled( document->nif && !AnimSetup::sequenceNames( document->nif ).isEmpty() );
	freeze->setToolTip( tr( "Bake one instant of a sequence into the fields it drives" ) );
	menu.setToolTipsVisible( true );
	menu.addSeparator();
	QAction * unload = menu.addAction( tr( "Remove from Loaded files" ) );
	// The primary's automatic row cannot be removed from its own workspace.
	unload->setEnabled( document != this );
	QAction * close = menu.addAction( tr( "Close Document" ) );
	QAction * chosen = menu.exec( globalPos );
	if ( chosen == makePrimary ) activateDocumentTab( index );
	else if ( chosen == asSkeleton ) {
		if ( ogl )
			ogl->setWorkspaceSkeleton( asSkeleton->isChecked() ? document->nif : nullptr );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asFaceDonor ) {
		NifSkope::setWorkspaceFaceDonor( asFaceDonor->isChecked() ? document->nif : nullptr,
			QFileInfo( document->currentFile ).fileName() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asWeapon ) {
		nifSetWeaponMark( document->nif, asWeapon->isChecked() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asFollower ) {
		if ( ogl )
			ogl->setWorkspaceFollower( document->nif, asFollower->isChecked() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == freeze ) {
		if ( freezeDocumentDialog( document->nif, QFileInfo( document->currentFile ).fileName() ) )
			refreshAllDocumentSessions();
	}
	else if ( chosen == ghost ) {
		document->sessionPreviewGhost = ghost->isChecked();
		refreshAllDocumentSessions();
	} else if ( chosen == visible ) {
		document->sessionPreviewVisible = visible->isChecked();
		document->sessionPreviewUnloaded = false;
		refreshAllDocumentSessions();
	} else if ( chosen == isolate ) {
		for ( NifSkope * other : std::as_const( sessionDocumentWindows ) )
			if ( sharesWorkspaceGroup( other ) && other != this && other->sessionCollectionMember ) {
				other->sessionPreviewVisible = ( other == document );
				if ( other == document ) other->sessionPreviewUnloaded = false;
			}
		for ( BackgroundNifDocument * other : workspaceBackgroundDocuments() )
			if ( other ) other->sessionPreviewVisible = false;
		refreshAllDocumentSessions();
	} else if ( chosen == showAll || chosen == hideAll ) {
		for ( NifSkope * other : std::as_const( sessionDocumentWindows ) )
			if ( sharesWorkspaceGroup( other ) && other != this && other->sessionCollectionMember ) {
				other->sessionPreviewVisible = ( chosen == showAll );
				if ( chosen == showAll ) other->sessionPreviewUnloaded = false;
			}
		for ( BackgroundNifDocument * other : workspaceBackgroundDocuments() )
			if ( other ) {
				other->sessionPreviewVisible = ( chosen == showAll );
				if ( chosen == showAll ) other->sessionPreviewUnloaded = false;
			}
		refreshAllDocumentSessions();
	} else if ( chosen == unload ) {
		document->sessionCollectionMember = false;
		document->sessionPreviewUnloaded = true;
		document->sessionPreviewVisible = false;
		refreshAllDocumentSessions();
	} else if ( chosen == close ) {
		if ( document != this && ( document->isWindowModified()
			|| !document->nif->undoStack->isClean() ) ) {
			activateDocumentTab( index );
			QTimer::singleShot( 0, document, &QWidget::close );
		} else document->close();
	}
}

/*! Does this model contain an actual node hierarchy below its file root?
 *
 * A skinned armour piece can contain dozens of flat NiNodes because its skin
 * lists the bones it references. Those are all direct children of Scene Root;
 * they are not a skeleton and cannot supply parent transforms for posing. A
 * real skeleton has NiNode -> NiNode links below that root.
 *
 * The rule itself now lives in AnimSetup, because the SAM pose import needs the
 * same answer about the bones it is about to write — a flat file crumples under
 * an absolute parent-space pose exactly as it fails as a rig-merge target. One
 * test, two refusals.
 */
static bool hasWorkspaceBoneHierarchy( const NifModel * model )
{
	return AnimSetup::hasBoneHierarchy( model );
}

/*! Apply the optional skull marker to one merge selection.
 *
 * No selected marker means an ordinary clothes/prop merge: the caller's first
 * row remains the target. If the marked model is selected, it is an explicit
 * rig merge and becomes the target regardless of which row opened the menu.
 */
static QString prepareWorkspaceMergeSelection(
	QList<QPair<QString, NifModel *>> & picked, NifModel * markedSkeleton,
	bool * usesMarkedSkeleton = nullptr )
{
	if ( usesMarkedSkeleton )
		*usesMarkedSkeleton = false;
	if ( !markedSkeleton )
		return QString();

	int markedIndex = -1;
	for ( int i = 0; i < picked.size(); i++ )
		if ( picked.at( i ).second == markedSkeleton ) {
			markedIndex = i;
			break;
		}
	// A marker elsewhere in Loaded NIFs must not turn an unrelated clothes merge
	// into a rig merge.
	if ( markedIndex < 0 )
		return QString();
	if ( !hasWorkspaceBoneHierarchy( markedSkeleton ) )
		return QObject::tr(
			"%1 is marked as the skeleton, but it has no bone-to-bone hierarchy. "
			"A frame or clothing NIF only carries flat skin references; marking it "
			"does not turn it into a skeleton.\n\nLoad and mark the game's "
			"CharacterAssets/skeleton.nif, or unmark %1 to make an ordinary merge." )
			.arg( picked.at( markedIndex ).first );

	if ( markedIndex > 0 )
		picked.move( markedIndex, 0 );
	if ( usesMarkedSkeleton )
		*usesMarkedSkeleton = true;
	return QString();
}

/*! Splice the rest of the selection into the first one, in the live model.
 *
 * The difference from "merge into a new NIF" is that this changes a document you
 * have loaded, so it must be reversible and it must carry EVERYTHING — animation
 * controllers, NiControllerSequences, particle systems, the lot. nifMergeData is
 * the same splice both paths use and it wraps each donor in its own
 * nifSnapshotOp, so undo steps back one donor at a time.
 */
void NifSkope::mergeIntoLoadedDocument( const QList<QPair<QString, NifModel *>> & picked )
{
	if ( picked.size() < 2 || !picked.first().second )
		return;
	NifModel * target = picked.first().second;

	auto snapshot = []( const NifModel * src, QByteArray & bytes ) {
		QBuffer buf( &bytes );
		return buf.open( QIODevice::WriteOnly ) && src->save( buf );
	};

	QStringList report, dupes, weaponNotes;
	int shapes = 0, done = 0;
	for ( int i = 1; i < picked.size(); i++ ) {
		if ( !picked.at( i ).second )
			continue;
		QByteArray bytes;
		if ( !snapshot( picked.at( i ).second, bytes ) ) {
			QMessageBox::warning( this, tr( "Merge" ),
				tr( "Could not read %1." ).arg( picked.at( i ).first ) );
			break;
		}
		/* A WEAPON-MARKED DONOR IS ASSEMBLED, NOT MERELY PARENTED.
		 *
		 * Fallout 4 weapon meshes ship the assembly graph: a part names the connect
		 * point it plugs into, and whatever is already in the target says where
		 * that point sits and how it is turned. nifMergeWeaponPart resolves that
		 * against the target AS IT STANDS, so parts land on each other in row order
		 * and a suppressor finds the barrel that arrived before it.
		 *
		 * WHAT THIS CANNOT REACH. Only a donor the user has marked takes this
		 * branch; every other merge — clothing, skeletons, ArtObjects, loading
		 * screens, the CLI's merge verb, the rig merge in the workspace — takes the
		 * byte-identical nifMergeData call below and cannot tell the difference.
		 * The weapon path adds one NiNode to the target and nothing else: no
		 * controller, particle, effect or shader block is created, removed,
		 * renamed or re-linked by it.
		 */
		NifMergeResult r;
		NifWeaponPlacement placement;
		const bool spliced = nifIsWeaponMarked( picked.at( i ).second )
			? nifMergeWeaponPart( target, bytes, picked.at( i ).first, r, placement )
			: nifMergeData( target, bytes, picked.at( i ).first, true, r );
		if ( !spliced ) {
			QMessageBox::warning( this, tr( "Merge" ), r.error );
			break;
		}
		weaponNotes << placement.notes;
		done++;
		shapes += r.shapesAdded;
		dupes << r.duplicateNames;
		QString where;
		// A placed part says which point carried it and which part published that
		// point — the two facts that make a wrong assembly readable.
		if ( placement.placed && placement.chainEnd )
			where = tr( ", placed at the end of the barrel chain on %1 from %2" )
				.arg( placement.point, placement.provider );
		else if ( placement.placed )
			where = tr( ", placed on %1 from %2" ).arg( placement.point, placement.provider );
		else if ( !r.namedAttachments.isEmpty() )
			where = tr( ", branches attached by name to %1" )
				.arg( r.namedAttachments.join( QStringLiteral( ", " ) ) );
		else if ( !r.attachedTo.isEmpty() )
			where = tr( ", attached to %1" ).arg( r.attachedTo );
		else if ( r.isEffect )
			where = tr( ", attached to the ROOT — its AttachT names no node" );
		report << tr( "%1: %2 shape(s), %3 bone(s) shared%4" )
			.arg( picked.at( i ).first ).arg( r.shapesAdded ).arg( r.nodesReused ).arg( where );
	}

	refreshAllDocumentSessions();
	dupes.removeDuplicates();
	QString text = tr( "Merged %1 of %2 document(s) into the loaded %3 — %4 shape(s) added.\n\n%5" )
		.arg( done ).arg( picked.size() - 1 ).arg( picked.first().first ).arg( shapes )
		.arg( report.join( QLatin1Char( '\n' ) ) );
	text += tr( "\n\n%1 is modified but not saved. Undo steps back one donor at a time." )
		.arg( picked.first().first );
	if ( !dupes.isEmpty() )
		text += tr( "\n\nWARNING: %1 bone name(s) now appear on more than one node "
			"(%2). Posing will address only one of each." )
			.arg( dupes.size() ).arg( dupes.mid( 0, 8 ).join( QStringLiteral( ", " ) ) );
	// Everything the weapon marks noticed, verbatim and last: none of it stopped
	// the merge, so it belongs after the result rather than in place of it.
	if ( !weaponNotes.isEmpty() )
		text += tr( "\n\nWEAPON PARTS:\n• %1" )
			.arg( weaponNotes.join( QStringLiteral( "\n• " ) ) );
	// The box is modal, so a script that has to dismiss it cannot read it.
	nifSetLastMergeSummary( text );
	QMessageBox::information( this, tr( "Merge" ), text );
}

/*! The menu for a multi-row selection: bulk display settings, then the merges.
 *
 * Selecting several rows used to offer ONLY the merge items, so there was no way to
 * hide or ghost six limbs at once — you had to do them one at a time through a menu
 * that silently applied to whichever row you happened to click. Every toggle here
 * applies to the whole selection, which is the point of being able to select.
 */
void NifSkope::showSelectionMenu( const QModelIndex & clicked, const QPoint & globalPos )
{
	const QVector<WorkspaceTarget> targets = selectedWorkspaceTargets( clicked );
	if ( targets.isEmpty() ) {
		mergeLoadedDocumentsMenu( globalPos, clicked );
		return;
	}

	int shown = 0, ghosted = 0;
	for ( const WorkspaceTarget & t : targets ) {
		if ( *t.visible && !*t.unloaded ) shown++;
		if ( *t.ghost ) ghosted++;
	}

	QMenu menu( this );
	menu.addSection( tr( "%1 documents selected" ).arg( targets.size() ) );
	QAction * showAll = menu.addAction( tr( "Show All %1" ).arg( targets.size() ) );
	QAction * hideAll = menu.addAction( tr( "Hide All %1" ).arg( targets.size() ) );
	QAction * ghostOn = menu.addAction( tr( "Make All See-Through" ) );
	QAction * ghostOff = menu.addAction( tr( "Make All Solid" ) );
	ghostOn->setEnabled( ghosted < targets.size() );
	ghostOff->setEnabled( ghosted > 0 );
	menu.addSection( tr( "%1 shown, %2 see-through" ).arg( shown ).arg( ghosted ) );
	QAction * doMerge = menu.addAction( tr( "Merge…" ) );
	doMerge->setToolTip( tr( "Splice these together, in place or into a new file" ) );
	menu.setToolTipsVisible( true );
	menu.addSeparator();
	QAction * remove = menu.addAction( tr( "Remove %1 from Loaded files\tX" ).arg( targets.size() ) );

	QAction * chosen = menu.exec( globalPos );
	if ( !chosen )
		return;
	if ( chosen == doMerge ) {
		mergeLoadedDocumentsMenu( globalPos, clicked );
		return;
	}
	if ( chosen == remove ) {
		removeSelectedWorkspaceDocuments( clicked );
		return;
	}
	for ( const WorkspaceTarget & t : targets ) {
		if ( chosen == showAll ) {
			*t.visible = true;
			*t.unloaded = false;
		} else if ( chosen == hideAll ) {
			*t.visible = false;
		} else if ( chosen == ghostOn ) {
			*t.ghost = true;
		} else if ( chosen == ghostOff ) {
			*t.ghost = false;
		}
	}
	refreshAllDocumentSessions();
}

void NifSkope::mergeLoadedDocumentsMenu( const QPoint & globalPos, const QModelIndex & clicked )
{
	// resolve the selection, in the order the list shows it
	QList<QPair<QString, NifModel *>> picked;
	const QModelIndexList rows = loadedNifsView->selectionModel()->selectedRows();
	for ( const QModelIndex & row : rows ) {
		if ( NifSkope * doc = documentFromBrowserIndex( row ) )
			picked.append( { QFileInfo( doc->currentFile ).fileName(), doc->nif } );
		else if ( BackgroundNifDocument * bg = backgroundDocumentFromBrowserIndex( row ) )
			picked.append( { bg->displayName(), bg->nif } );
	}
	if ( picked.size() < 2 )
		return;

	bool usesMarkedSkeleton = false;
	const QString skeletonError = prepareWorkspaceMergeSelection( picked,
		ogl ? ogl->workspaceSkeleton() : nullptr, &usesMarkedSkeleton );
	if ( !skeletonError.isEmpty() ) {
		QMessageBox::warning( this, tr( "Merge Skeleton" ), skeletonError );
		return;
	}

	/* For an ordinary merge, the row you right-clicked is the target.
	 *
	 * It used to be whichever selected row happened to come first, mentioned only
	 * in a tooltip — so which file absorbed the others depended on selection order
	 * you cannot see. Clicking one of several selected rows is an unambiguous way to
	 * say which, so the clicked row is moved to the front. A selected, valid skull
	 * marker is more explicit still and has already been moved to the front above.
	 */
	NifModel * clickedNif = nullptr;
	if ( NifSkope * doc = documentFromBrowserIndex( clicked ) )
		clickedNif = doc->nif;
	else if ( BackgroundNifDocument * bg = backgroundDocumentFromBrowserIndex( clicked ) )
		clickedNif = bg->nif;
	if ( clickedNif && !usesMarkedSkeleton ) {
		for ( int i = 1; i < picked.size(); i++ )
			if ( picked.at( i ).second == clickedNif ) {
				picked.move( i, 0 );
				break;
			}
	}
	const QString targetName = picked.first().first;

	QMenu menu( this );
	if ( usesMarkedSkeleton )
		menu.addSection( skeletonMarkIcon(),
			tr( "%1 selected · Skeleton target: %2" ).arg( picked.size() ).arg( targetName ) );
	else
		menu.addSection( tr( "%1 documents selected · Target: %2" )
			.arg( picked.size() ).arg( targetName ) );
	// In place first: it is the one that needs no save dialog and leaves the result
	// loaded, which is what "combine these" usually means in a workspace.
	QAction * doInPlace = menu.addAction( tr( "Merge %1 Selected Into \"%2\"" )
		.arg( picked.size() - 1 ).arg( targetName ) );
	doInPlace->setToolTip( tr( "Splice the others into the loaded %1 itself. One undo step per "
		"donor; nothing is written to disk until you save it." ).arg( targetName ) );
	QAction * doMerge = menu.addAction( tr( "Merge into a new NIF…" ) );
	doMerge->setToolTip( tr( "%1 is the target; the rest are spliced into a copy of it, "
		"leaving every loaded document untouched" ).arg( targetName ) );
	/* The flatten sits beside the merges because it IS one — the difference is
	 * that it reads the row marks instead of the selection, so it turns what the
	 * viewport is composing into a file rather than turning what you highlighted
	 * into one. The plain merges above are untouched and still the right answer
	 * for anyone not using marks. */
	QAction * doFlatten = menu.addAction( tr( "Flatten Workspace to One NIF…" ) );
	doFlatten->setToolTip( tr( "Every loaded document, by its marks: pose followers merged "
		"onto the skeleton, weapon parts onto their connect points, the rest as an ordinary "
		"merge. Ignores this selection, and asks whether to bake the pose." ) );
	// The last step of the loading-screen pipeline: merge, then bake the result
	// flat. Offered here because it is the same selection and the same target.
	QAction * doScreen = menu.addAction( tr( "Merge and Convert to Loading Screen…" ) );
	doScreen->setToolTip( tr( "Merge, then evaluate the skins away and drop the skeleton, "
		"as the vanilla LoadScreenArt files are built" ) );
	// Same conversion, except the ArtObject branches are left running. Their
	// geometry does not exist in the file — a particle system and a procedural arc
	// are generated at runtime — so flattening them keeps nothing.
	QAction * doLiveScreen = menu.addAction( tr( "Merge and Convert to Loading Screen, Effects Live…" ) );
	doLiveScreen->setToolTip( tr( "As above, but ArtObject branches keep their nodes, particles "
		"and controllers, hung off a stub of the bone they attached to so they stay in place. "
		"No vanilla loading screen carries particles; one carries a controller manager." ) );
	menu.setToolTipsVisible( true );
	QAction * chosen = menu.exec( globalPos );
	if ( chosen == doInPlace ) {
		mergeIntoLoadedDocument( picked );
		return;
	}
	if ( chosen == doFlatten ) {
		flattenWorkspaceDialog();
		return;
	}
	if ( chosen != doMerge && chosen != doScreen && chosen != doLiveScreen )
		return;
	const bool toLoadingScreen = ( chosen == doScreen || chosen == doLiveScreen );
	const bool keepEffectsLive = ( chosen == doLiveScreen );

	QString out = QFileDialog::getSaveFileName( this,
		toLoadingScreen ? tr( "Save loading screen NIF" ) : tr( "Save merged NIF" ),
		QFileInfo( picked.first().second->getFileInfo() ).absolutePath(),
		tr( "NIF files (*.nif)" ) );
	if ( out.isEmpty() )
		return;
	if ( !out.endsWith( QStringLiteral( ".nif" ), Qt::CaseInsensitive ) )
		out += QStringLiteral( ".nif" );

	// a copy of the target, through its own serializer, so the live document is
	// never the thing being edited
	auto snapshot = []( const NifModel * src, QByteArray & bytes ) {
		QBuffer buf( &bytes );
		return buf.open( QIODevice::WriteOnly ) && src->save( buf );
	};
	QByteArray targetBytes;
	NifModel merged;
	merged.setMessageMode( BaseModel::MSG_TEST );
	{
		QBuffer buf( &targetBytes );
		if ( !snapshot( picked.first().second, targetBytes ) || !buf.open( QIODevice::ReadOnly )
			|| !merged.load( buf ) ) {
			QMessageBox::warning( this, tr( "Merge" ),
				tr( "Could not copy %1 to merge into." ).arg( picked.first().first ) );
			return;
		}
	}

	QStringList report, dupes;
	int shapes = 0;
	for ( int i = 1; i < picked.size(); i++ ) {
		QByteArray bytes;
		if ( !snapshot( picked.at( i ).second, bytes ) ) {
			QMessageBox::warning( this, tr( "Merge" ),
				tr( "Could not read %1." ).arg( picked.at( i ).first ) );
			return;
		}
		NifMergeResult r;
		if ( !nifMergeData( &merged, bytes, picked.at( i ).first, true, r ) ) {
			QMessageBox::warning( this, tr( "Merge" ), r.error );
			return;
		}
		shapes += r.shapesAdded;
		dupes << r.duplicateNames;
		QString where;
		if ( !r.namedAttachments.isEmpty() )
			where = tr( ", branches attached by name to %1" )
				.arg( r.namedAttachments.join( QStringLiteral( ", " ) ) );
		else if ( !r.attachedTo.isEmpty() )
			where = tr( ", attached to %1" ).arg( r.attachedTo );
		else if ( r.isEffect )
			where = tr( ", attached to the ROOT — its AttachT names no node" );
		report << tr( "%1: %2 shape(s), %3 bone(s) shared%4" )
			.arg( picked.at( i ).first ).arg( r.shapesAdded ).arg( r.nodesReused ).arg( where );
	}

	LoadingScreen::Result screen;
	if ( toLoadingScreen ) {
		QString error;
		screen = LoadingScreen::convert( &merged, true, false, keepEffectsLive, &error );
		if ( !screen.ok ) {
			QMessageBox::warning( this, tr( "Loading Screen" ), error );
			return;
		}
	}

	if ( !merged.saveToFile( out ) ) {
		QMessageBox::warning( this, tr( "Merge" ), tr( "Could not write %1." ).arg( out ) );
		return;
	}
	dupes.removeDuplicates();
	QString text = tr( "Merged %1 file(s) into %2 — %3 shape(s) added.\n\n%4" )
		.arg( picked.size() - 1 ).arg( QFileInfo( out ).fileName() ).arg( shapes )
		.arg( report.join( QLatin1Char( '\n' ) ) );
	if ( toLoadingScreen ) {
		text += tr( "\n\nBaked to loading-screen art: %1 skinned shape(s) evaluated, "
			"%2 rigid shape(s) folded, %3 node(s) and %4 block(s) removed." )
			.arg( screen.shapesBaked ).arg( screen.shapesFolded )
			.arg( screen.nodesRemoved ).arg( screen.blocksRemoved );
		if ( screen.effectBranches > 0 )
			text += tr( "\n%1 effect branch(es) kept live (%2 blocks), on %3." )
				.arg( screen.effectBranches ).arg( screen.effectBlocks )
				.arg( screen.attachNodes.isEmpty() ? tr( "the root" )
				                                   : screen.attachNodes.join( QStringLiteral( ", " ) ) );
		if ( !screen.notes.isEmpty() )
			text += tr( "\n\n• %1" ).arg( screen.notes.join( QStringLiteral( "\n• " ) ) );
	}
	if ( !dupes.isEmpty() )
		text += tr( "\n\nWARNING: %1 bone name(s) now appear on more than one node "
			"(%2). Posing will address only one of each." )
			.arg( dupes.size() ).arg( dupes.mid( 0, 8 ).join( QStringLiteral( ", " ) ) );
	QMessageBox::information( this, tr( "Merge" ), text );
}

bool NifSkope::freezeDocumentDialog( NifModel * nif, const QString & displayName )
{
	if ( !nif )
		return false;

	const QStringList sequences = AnimSetup::sequenceNames( nif );
	if ( sequences.isEmpty() ) {
		QMessageBox::information( this, tr( "Freeze Animation" ),
			tr( "%1 has no animation sequences to freeze." ).arg( displayName ) );
		return false;
	}

	QDialog dlg( this );
	dlg.setWindowTitle( tr( "Freeze Animation — %1" ).arg( displayName ) );
	auto * form = new QVBoxLayout( &dlg );

	form->addWidget( new QLabel( tr( "Write what this sequence evaluates to at one instant into the "
		"fields it drives, then remove the controllers." ), &dlg ) );

	auto * seqRow = new QHBoxLayout;
	seqRow->addWidget( new QLabel( tr( "Sequence" ), &dlg ) );
	auto * seqBox = new QComboBox( &dlg );
	seqBox->addItems( sequences );
	seqRow->addWidget( seqBox, 1 );
	form->addLayout( seqRow );

	auto * timeRow = new QHBoxLayout;
	timeRow->addWidget( new QLabel( tr( "Time" ), &dlg ) );
	auto * timeBox = new QDoubleSpinBox( &dlg );
	wwMakeScrubField( timeBox );
	timeBox->setDecimals( 3 );
	timeBox->setSingleStep( 0.05 );
	timeBox->setSuffix( tr( " s" ) );
	timeRow->addWidget( timeBox, 1 );
	auto * rangeLabel = new QLabel( &dlg );
	timeRow->addWidget( rangeLabel );
	form->addLayout( timeRow );

	auto * strip = new QCheckBox( tr( "Remove the controller graph" ), &dlg );
	strip->setChecked( true );
	strip->setToolTip( tr( "Unchecked bakes the values but leaves the file animating, so a time "
		"can be tried before committing to it" ) );
	form->addWidget( strip );

	/* Particles and procedural lightning are a separate decision from freezing,
	 * because freezing cannot touch them: their geometry is not in the file at
	 * all. A sprite is one point the GPU expands into a camera-facing quad; a
	 * bolt is invented from the clock. There is nothing to write a value into.
	 *
	 * So the choice is snapshot the look, leave it running, or drop it.
	 */
	bool hasParticles = false, hasLightning = false;
	const bool anyEffects = BakeGeom::hasEffects( nif, &hasParticles, &hasLightning );
	const bool live = ogl && ogl->hasLiveScene( nif );
	QComboBox * fxBox = nullptr;
	QComboBox * faceBox = nullptr;
	if ( anyEffects ) {
		auto * fxRow = new QHBoxLayout;
		fxRow->addWidget( new QLabel( tr( "Effects" ), &dlg ) );
		fxBox = new QComboBox( &dlg );
		fxBox->addItem( tr( "Snapshot as static geometry at this time" ) );
		fxBox->addItem( tr( "Keep the emitters running" ) );
		fxBox->addItem( tr( "Remove them" ) );
		fxBox->setToolTip( tr( "This file has %1 particle system(s) and %2 procedural lightning "
			"controller(s). They generate their geometry every frame, so a still has none of it "
			"unless it is snapshotted — and a snapshot picks ONE camera facing, because a static "
			"billboard cannot turn. The facing used is -Y, the front of the figure." )
			.arg( hasParticles ? 1 : 0 ).arg( hasLightning ? 1 : 0 ) );
		if ( !live ) {
			// A bake reads the live scene, not the file. Without one there is
			// nothing to read, so do not offer it.
			fxBox->setItemData( 0, false, Qt::UserRole - 1 );
			fxBox->setCurrentIndex( 1 );
		}
		fxRow->addWidget( fxBox, 1 );
		form->addLayout( fxRow );

		/* Which way the snapshot faces.
		 *
		 * A sprite quad and a lightning ribbon are billboards: they exist only as a
		 * point or a polyline until the GPU expands them towards the camera. Baking
		 * has to pick one direction and live with it, and the piece will look wrong
		 * from anywhere else. That is the cost of a still, not a defect — but which
		 * direction is the caller's decision, and it used to be hardcoded to -Y.
		 */
		auto * faceRow = new QHBoxLayout;
		faceRow->addWidget( new QLabel( tr( "Facing" ), &dlg ) );
		faceBox = new QComboBox( &dlg );
		faceBox->addItem( tr( "Front of the figure (-Y)" ), QVector3D( 0.0f, -1.0f, 0.0f ) );
		faceBox->addItem( tr( "Behind the figure (+Y)" ), QVector3D( 0.0f, 1.0f, 0.0f ) );
		faceBox->addItem( tr( "Its left (+X)" ), QVector3D( 1.0f, 0.0f, 0.0f ) );
		faceBox->addItem( tr( "Its right (-X)" ), QVector3D( -1.0f, 0.0f, 0.0f ) );
		faceBox->addItem( tr( "Whatever the viewport is showing now" ), QVector3D() );
		faceBox->setToolTip( tr( "A snapshotted billboard cannot turn, so it is only correct "
			"from one direction. -Y suits a loading screen, which looks at the front. The last "
			"option uses the camera as it is aimed right now." ) );
		faceRow->addWidget( faceBox, 1 );
		form->addLayout( faceRow );
		// Only the snapshot arm cares.
		auto syncFacing = [&]() { faceBox->setEnabled( fxBox->currentIndex() == 0 ); };
		syncFacing();
		connect( fxBox, &QComboBox::currentIndexChanged, &dlg, [&]( int ) { syncFacing(); } );
		if ( !live ) {
			auto * why = new QLabel( tr( "Snapshot needs this document drawn in the workspace — "
				"its effects only exist while something is rendering them." ), &dlg );
			why->setWordWrap( true );
			form->addWidget( why );
		}
	}

	// The time box follows the chosen sequence's own range, and starts wherever
	// the timeline is parked — the moment the user just scrubbed to.
	auto syncRange = [&]() {
		float a = 0, b = 0;
		FreezeAnim::sequenceRange( nif, seqBox->currentText(), &a, &b );
		if ( !( b > a ) )
			b = a;
		timeBox->setRange( a, b );
		rangeLabel->setText( tr( "of %1 – %2 s" ).arg( a, 0, 'f', 3 ).arg( b, 0, 'f', 3 ) );
		const float now = ogl ? ogl->sceneTime() : a;
		timeBox->setValue( ( now >= a && now <= b ) ? now : a );
	};
	syncRange();
	connect( seqBox, &QComboBox::currentTextChanged, &dlg, [&]( const QString & ) { syncRange(); } );

	auto * buttons = new QDialogButtonBox( QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg );
	buttons->button( QDialogButtonBox::Ok )->setText( tr( "Freeze" ) );
	connect( buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept );
	connect( buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject );
	form->addWidget( buttons );

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	const int fxMode = fxBox ? fxBox->currentIndex() : 1;
	const float when = float( timeBox->value() );

	/* Capture first, write second, freeze last.
	 *
	 * The capture reads the LIVE scene, so it has to happen before the freeze
	 * strips the controllers that generate it. The write has to happen before the
	 * freeze too, for a duller reason: the captures hold QModelIndexes to the
	 * shader properties they need copied, and removing blocks moves those.
	 */
	QString fxNote;
	if ( fxMode == 0 && ogl ) {
		// Sprite positions integrate frame to frame, so the scene is STEPPED to
		// the chosen instant. Jumping there gives whatever the simulator last
		// happened to hold. Going backwards means restarting from zero.
		float from = ogl->sceneTime();
		if ( from > when )
			from = 0.0f;
		for ( float s = from; s < when; s += 1.0f / 30.0f ) {
			ogl->setSceneTime( std::min( s + 1.0f / 30.0f, when ) );
			QApplication::processEvents();
		}
		ogl->setSceneTime( when );
		QApplication::processEvents();

		// The direction chosen above. A zero vector is the "use the viewport" entry,
		// resolved here rather than in the dialog so it is the camera as it stands at
		// the moment of the bake.
		Vector3 facing( 0.0f, -1.0f, 0.0f );
		QString facingName = tr( "the front of the figure (-Y)" );
		if ( faceBox ) {
			const QVector3D picked = faceBox->currentData().value<QVector3D>();
			if ( picked.isNull() ) {
				facing = ogl->viewForwardAxis();
				facingName = tr( "the current view (%1, %2, %3)" )
					.arg( facing[0], 0, 'f', 2 ).arg( facing[1], 0, 'f', 2 )
					.arg( facing[2], 0, 'f', 2 );
			} else {
				facing = Vector3( picked.x(), picked.y(), picked.z() );
				facingName = faceBox->currentText();
			}
		}
		QVector<BakeGeom::Capture> caps;
		for ( const auto & e : ogl->bakeEffects( nif, facing ) ) {
			BakeGeom::Capture c;
			c.name = e.name;
			c.tris = e.tris;
			c.uvs = e.uvs;
			c.cols = e.cols;
			c.tint = e.tint;
			c.facing = facing;
			c.shaderProperty = e.shaderProperty;
			c.alphaProperty = e.alphaProperty;
			c.fromParticles = e.fromParticles;
			caps.append( c );
		}

		if ( caps.isEmpty() ) {
			fxNote = tr( "Nothing was live to snapshot at %1 s — the emitters were left alone. "
				"Check that animation is enabled and that the effect has started by then." )
				.arg( when, 0, 'f', 3 );
		} else {
			QString err;
			const BakeGeom::Result br = BakeGeom::write( nif, caps, true, &err );
			if ( !br.ok ) {
				fxNote = tr( "Snapshot failed, emitters left alone: %1" ).arg( err );
			} else {
				fxNote = tr( "Snapshotted %1 effect(s) into %2 triangle(s) of static geometry "
					"and removed %3 emitter block(s). The quads face %4; they will look wrong "
					"from any other angle, which is what a still costs." )
					.arg( br.shapes ).arg( br.triangles ).arg( br.emittersRemoved )
					.arg( facingName );
				for ( const QString & n : br.notes )
					fxNote += tr( "\n  %1" ).arg( n );
			}
		}
	} else if ( fxMode == 2 ) {
		const int n = BakeGeom::dropEffects( nif, hasParticles, hasLightning );
		fxNote = tr( "Removed %1 particle and procedural-lightning block(s)." ).arg( n );
	} else if ( anyEffects ) {
		fxNote = tr( "The emitters were left running. 0 of the 173 vanilla loading screens "
			"contain one, so a converted file may show nothing where the effect was." );
	}

	QString error;
	const FreezeAnim::Result r = FreezeAnim::freeze( nif, seqBox->currentText(),
		when, strip->isChecked(), &error );
	if ( !r.ok ) {
		QMessageBox::warning( this, tr( "Freeze Animation" ), error );
		return false;
	}

	QString text = tr( "Froze '%1' at %2 s — %3 value(s) written, %4 left alone, %5 block(s) removed." )
		.arg( seqBox->currentText() ).arg( timeBox->value(), 0, 'f', 3 )
		.arg( r.baked ).arg( r.skipped ).arg( r.blocksRemoved );
	// Everything not baked is spelled out. A freeze that quietly did two thirds
	// of the job would read as a complete one.
	if ( !r.unhandled.isEmpty() )
		text += tr( "\n\nLeft alone:\n• %1" ).arg( r.unhandled.join( QStringLiteral( "\n• " ) ) );
	if ( !r.notes.isEmpty() )
		text += tr( "\n\nNotes:\n• %1" ).arg( r.notes.join( QStringLiteral( "\n• " ) ) );
	if ( !fxNote.isEmpty() )
		text += tr( "\n\nEffects: %1" ).arg( fxNote );
	QMessageBox::information( this, tr( "Freeze Animation" ), text );
	return true;
}

void NifSkope::showBackgroundDocumentMenu( BackgroundNifDocument * document, const QPoint & globalPos )
{
	if ( !document ) return;
	QMenu menu( this );
	QAction * makePrimary = menu.addAction( tr( "Make Primary / Edit" ) );
	QAction * saveAs = menu.addAction( tr( "Save As…" ) );
	saveAs->setToolTip( tr( "Write this loaded file to disk" ) );
	QAction * addFiles = menu.addAction( tr( "Add file to Loaded files…" ) );
	menu.addSeparator();
	QAction * asSkeleton = menu.addAction( tr( "Use as Skeleton for Loaded files" ) );
	asSkeleton->setIcon( skeletonMarkIcon() );
	asSkeleton->setCheckable( true );
	asSkeleton->setChecked( ogl && document->nif && ogl->workspaceSkeleton() == document->nif );
	asSkeleton->setToolTip( tr( "Every other loaded file evaluates its bones against this file, "
		"by name, so skinned pieces snap onto it instead of sitting at bind pose. Nothing snaps "
		"until a skeleton is marked; unmark to put everything back." ) );
	QAction * asFaceDonor = menu.addAction( tr( "Use as Face Donor for faceBones" ) );
	asFaceDonor->setIcon( faceDonorMarkIcon() );
	asFaceDonor->setCheckable( true );
	asFaceDonor->setChecked( document->nif && NifSkope::workspaceFaceDonor() == document->nif );
	asFaceDonor->setToolTip( tr( "The rigging steps take their sculpt bones from this file "
		"without asking each time. Mark the vanilla head's _faceBones.nif; it is read, never "
		"written to." ) );
	QAction * asWeapon = menu.addAction( tr( "Use as Weapon Part" ) );
	asWeapon->setIcon( weaponMarkIcon() );
	asWeapon->setCheckable( true );
	asWeapon->setChecked( document->nif && nifIsWeaponMarked( document->nif ) );
	asWeapon->setToolTip( weaponMarkTip() );
	QAction * asFollower = menu.addAction( tr( "Follow the Skeleton's Pose" ) );
	asFollower->setIcon( poseFollowMarkIcon() );
	asFollower->setCheckable( true );
	asFollower->setChecked( ogl && document->nif && ogl->isWorkspaceFollower( document->nif ) );
	asFollower->setToolTip( poseFollowTip() );
	// mark the donor once, then right-click the head: the whole workflow without
	// opening either of them as a document
	QAction * makeFaceBones = menu.addAction( tr( "Generate faceBones NIF from this" ) );
	makeFaceBones->setEnabled( NifSkope::workspaceFaceDonor()
		&& NifSkope::workspaceFaceDonor() != document->nif );
	makeFaceBones->setToolTip( NifSkope::workspaceFaceDonor()
		? tr( "Build a faceBones NIF from this file using the marked donor. It appears in "
			"Loaded files unsaved, to be saved wherever you want it." )
		: tr( "Mark a file as the face donor first" ) );
	menu.addSeparator();
	QAction * visible = menu.addAction( tr( "Visible in Workspace" ) );
	visible->setCheckable( true );
	visible->setChecked( document->selectedInWorkspace() );
	QAction * ghost = menu.addAction( tr( "Semi-Transparent in Workspace" ) );
	ghost->setCheckable( true );
	ghost->setChecked( document->sessionPreviewGhost );
	QAction * isolate = menu.addAction( tr( "Isolate with Primary" ) );
	QAction * showAll = menu.addAction( tr( "Show All Secondary Files" ) );
	QAction * hideAll = menu.addAction( tr( "Hide All Secondary Files" ) );
	menu.addSeparator();
	// Per file, per limb: this is what makes "freeze each part at its own moment,
	// then merge" a thing you can actually do.
	QAction * freeze = menu.addAction( tr( "Freeze Animation…" ) );
	freeze->setEnabled( !AnimSetup::sequenceNames( document->nif ).isEmpty() );
	freeze->setToolTip( tr( "Bake one instant of a sequence into the fields it drives" ) );
	menu.addSeparator();
	// The workspace edits loaded documents in place — posing, syncing, freezing —
	// so there has to be a way back that is always available and does not depend
	// on every edit having had an undo command behind it.
	const bool modified = document->isModified();
	QAction * revert = menu.addAction( modified
		? tr( "Revert to Loaded State (modified)" ) : tr( "Revert to Loaded State" ) );
	revert->setEnabled( modified );
	revert->setToolTip( tr( "Re-parse the bytes this document was loaded from, discarding every change" ) );
	menu.setToolTipsVisible( true );
	menu.addSeparator();
	// A data-only document exists solely as a workspace member, so "Close" would
	// duplicate this exact operation. Offer the one name that says where it goes.
	QAction * unload = menu.addAction( tr( "Remove from Loaded files" ) );
	QAction * chosen = menu.exec( globalPos );
	if ( chosen == revert ) {
		if ( modified && QMessageBox::warning( this, tr( "Revert Loaded File" ),
			tr( "Reverting %1 discards every unsaved change in that loaded file.\n\n"
				"This cannot be undone. Continue?" ).arg( document->displayName() ),
			QMessageBox::Discard | QMessageBox::Cancel,
			QMessageBox::Cancel ) != QMessageBox::Discard )
			return;
		if ( document->revertToLoaded() )
			refreshAllDocumentSessions();
		else
			QMessageBox::warning( this, tr( "Revert" ),
				tr( "Could not re-parse %1's loaded state." ).arg( document->displayName() ) );
	}
	else if ( chosen == freeze ) {
		if ( freezeDocumentDialog( document->nif, document->displayName() ) )
			refreshAllDocumentSessions();
	}
	else if ( chosen == ghost ) {
		document->sessionPreviewGhost = ghost->isChecked();
		refreshAllDocumentSessions();
	}
	else if ( chosen == asSkeleton ) {
		if ( ogl )
			ogl->setWorkspaceSkeleton( asSkeleton->isChecked() ? document->nif : nullptr );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asFaceDonor ) {
		NifSkope::setWorkspaceFaceDonor( asFaceDonor->isChecked() ? document->nif : nullptr,
			document->displayName() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asWeapon ) {
		nifSetWeaponMark( document->nif, asWeapon->isChecked() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == asFollower ) {
		if ( ogl )
			ogl->setWorkspaceFollower( document->nif, asFollower->isChecked() );
		refreshAllDocumentSessions();
	}
	else if ( chosen == makeFaceBones ) {
		const QString trouble = generateFaceBonesInto( document );
		if ( !trouble.isEmpty() )
			QMessageBox::warning( this, tr( "Generate faceBones NIF" ), trouble );
		else
			showTransientMessage(
				tr( "Generated a faceBones NIF from %1 — unsaved, save it where you want it." )
					.arg( document->displayName() ), 8000 );
	}
	else if ( chosen == saveAs ) saveBackgroundDocumentAs( document );
	else if ( chosen == addFiles ) addWorkspaceDocumentsFromDialog();
	else if ( chosen == makePrimary ) promoteBackgroundDocument( document );
	else if ( chosen == visible ) {
		document->sessionPreviewVisible = visible->isChecked();
		document->sessionPreviewUnloaded = false;
		refreshAllDocumentSessions();
	} else if ( chosen == isolate ) {
		for ( NifSkope * other : std::as_const( sessionDocumentWindows ) )
			if ( sharesWorkspaceGroup( other ) && other != this && other->sessionCollectionMember )
				other->sessionPreviewVisible = false;
		for ( BackgroundNifDocument * other : workspaceBackgroundDocuments() )
			if ( other ) {
				other->sessionPreviewVisible = ( other == document );
				if ( other == document ) other->sessionPreviewUnloaded = false;
			}
		refreshAllDocumentSessions();
	} else if ( chosen == showAll || chosen == hideAll ) {
		for ( NifSkope * other : std::as_const( sessionDocumentWindows ) )
			if ( sharesWorkspaceGroup( other ) && other != this && other->sessionCollectionMember ) {
				other->sessionPreviewVisible = ( chosen == showAll );
				if ( chosen == showAll ) other->sessionPreviewUnloaded = false;
			}
		for ( BackgroundNifDocument * other : workspaceBackgroundDocuments() )
			if ( other ) {
				other->sessionPreviewVisible = ( chosen == showAll );
				if ( chosen == showAll ) other->sessionPreviewUnloaded = false;
			}
		refreshAllDocumentSessions();
	} else if ( chosen == unload ) {
		removeBackgroundDocument( document );
	}
}

/*! Show a loaded NIF in THIS window, rather than opening another one.
 *
 *  Every data-only primary/edit gesture comes through here. The model is
 *  carried into this window in memory, and the row it came from goes, since the
 *  document it named is now the one on screen. Nothing is re-read from disk, so
 *  unsaved work in the row survives the move — including a generated faceBones
 *  NIF that exists nowhere else.
 *
 *  \return false when the user cancelled at the unsaved-changes prompt, or the
 *          model could not be carried over.
 */
bool NifSkope::openBackgroundDocumentHere( BackgroundNifDocument * document )
{
	if ( !document || !document->nif )
		return false;
	NifModel * incomingModel = document->nif;
	const QString incomingName = document->displayName();
	const bool incomingWasSkeleton = ogl && ogl->workspaceSkeleton() == incomingModel;
	const bool outgoingWasSkeleton = ogl && ogl->workspaceSkeleton() == nif;
	const bool incomingWasFaceDonor = NifSkope::workspaceFaceDonor() == incomingModel;
	const bool outgoingWasFaceDonor = NifSkope::workspaceFaceDonor() == nif;
	const QString outgoingName = documentDisplayName();
	// this window may be holding edits of its own; it is about to stop showing
	// them, so the usual question applies before anything moves
	if ( !saveConfirm() )
		return false;

	QByteArray carried;
	{
		QBuffer buf( &carried );
		if ( !buf.open( QIODevice::WriteOnly ) || !document->nif->save( buf ) ) {
			QMessageBox::warning( this, tr( "Open in This Window" ),
				tr( "%1 could not be carried over." ).arg( document->displayName() ) );
			return false;
		}
	}
	QString path = document->currentFile;	// completeLoading takes a QString &
	const bool wasUnsaved = document->unsavedInMemory || document->isModified();

	/* THE DOCUMENT LEAVING THE WINDOW STAYS IN THE LIST.
	 *
	 * This is a swap, not a replacement: the window shows a different file
	 * afterwards, and the one it was showing has to go somewhere. Dropping it
	 * meant double-clicking a row removed a document from the workspace — you
	 * ended up with one fewer than you started with, and if it held unsaved work
	 * that work went with it.
	 *
	 * Captured in memory, so unsaved edits in the outgoing document survive being
	 * set aside, and it keeps its unsaved status so it stays red and still asks on
	 * the way out.
	 */
	/* NOT THE STARTER DOCUMENT. NifSkope opens on an untitled cube, and parking
	 * that into Loaded NIFs the first time you double-click a row puts a file
	 * nobody asked for into the list — and, being unwritten, it would be red and
	 * would ask to be saved on the way out. It has no path because it is not a
	 * file; that is the test.
	 */
	BackgroundNifDocument * parked = nullptr;
	if ( nif && nif->getBlockCount() > 0 && !currentFile.isEmpty() ) {
		QByteArray outgoing;
		QBuffer buf( &outgoing );
		if ( buf.open( QIODevice::WriteOnly ) && nif->save( buf ) ) {
			buf.close();
			parked = new BackgroundNifDocument;
			parked->workspaceRoot = workspaceGroupRoot();
			QBuffer in( &outgoing );
			if ( in.open( QIODevice::ReadOnly ) && parked->nif->load( in ) ) {
				parked->currentFile = currentFile;
				parked->configuredResourceGame = configuredResourceGame;
				parked->configuredResourcePath = configuredResourcePath;
				parked->sessionPreviewVisible = true;
				parked->captureLoadedState();
				// still unwritten if it was unwritten here
				parked->unsavedInMemory = isWindowModified();
				sessionBackgroundDocuments.append( parked );
			} else {
				delete parked;
				parked = nullptr;
			}
		}
	}

	emit beginLoading();
	bool loaded = false;
	{
		QBuffer buf( &carried );
		if ( buf.open( QIODevice::ReadOnly ) )
			loaded = nif->load( buf );
	}
	if ( loaded ) {
		configuredResourceGame = document->configuredResourceGame;
		configuredResourcePath = document->configuredResourcePath;
		setCurrentFile( path );
		/* STILL UNSAVED AFTER THE MOVE. A generated document that had never been
		 * written is just as unwritten in this window, and setCurrentFile makes it
		 * look like a file that exists. Marking the window modified is what keeps
		 * the close prompt honest about it.
		 */
		setWindowModified( wasUnsaved );

		/* ROLE POINTERS FOLLOW THE DOCUMENT, NOT THE STORAGE OBJECT.
		 *
		 * The incoming BackgroundNifDocument is deleted below, while the outgoing
		 * primary keeps living in `parked`. Leaving either pointer untouched made a
		 * marked face donor vanish and could leave the skeleton pointing at the
		 * wrong file after an otherwise successful in-place swap.
		 */
		if ( incomingWasSkeleton && ogl )
			ogl->setWorkspaceSkeleton( nif );
		else if ( outgoingWasSkeleton && ogl )
			ogl->setWorkspaceSkeleton( parked ? parked->nif : nullptr );
		if ( incomingWasFaceDonor )
			NifSkope::setWorkspaceFaceDonor( nif, incomingName );
		else if ( outgoingWasFaceDonor )
			NifSkope::setWorkspaceFaceDonor( parked ? parked->nif : nullptr,
				parked ? outgoingName : QString() );
	}
	emit completeLoading( loaded, path );
	if ( !loaded ) {
		QMessageBox::warning( this, tr( "Open in This Window" ),
			tr( "%1 could not be re-read after being carried over." ).arg( document->displayName() ) );
		return false;
	}

	delete document;			// its content is what this window now shows
	refreshAllDocumentSessions();
	return true;
}

/*! Build a faceBones NIF from a loaded document, using the marked face donor.
 *
 *  The other route needs the base head open as the primary document and walks
 *  through the numbered rigging steps. This one is for the case the workspace is
 *  actually for: several files loaded, one of them marked as the face donor, and
 *  a base head sitting in the list that wants face bones. Mark the donor once,
 *  right-click the head, and the result appears beside them.
 *
 *  It lands UNSAVED, on purpose. Writing it next to the source without being told
 *  to is how you end up with generated files scattered through a mod folder; the
 *  document carries the name it would take and waits to be saved somewhere.
 *
 *  \return the empty string on success, or why not.
 */
QString NifSkope::generateFaceBonesInto( BackgroundNifDocument * source )
{
	if ( !source || !source->nif )
		return tr( "That row has no model." );
	if ( !NifSkope::workspaceFaceDonor() )
		return tr( "No face donor is marked. Right-click the vanilla head's _faceBones.nif "
			"in Loaded NIFs and choose \"Use as Face Donor for faceBones\" first." );
	if ( NifSkope::workspaceFaceDonor() == source->nif )
		return tr( "That row IS the marked face donor. Pick the base head instead." );

	SpellPtr create = SpellBook::lookup( QLatin1String( "Rigging/Create faceBones NIF..." ) );
	if ( !create )
		return tr( "The Create faceBones NIF action is unavailable." );

	// the shape it applies to, found in the row's own model
	QModelIndex shape;
	for ( int b = 0; b < source->nif->getBlockCount() && !shape.isValid(); b++ ) {
		const QModelIndex idx = source->nif->getBlockIndex( b );
		if ( create->isApplicable( source->nif, idx ) )
			shape = idx;
	}
	if ( !shape.isValid() )
		return tr( "%1 has no shape that can be given face bones." ).arg( source->displayName() );

	/* THE SPELL PLACES ITS OWN RESULT NOW.
	 *
	 * This route used to hand it a temporary to build into and load the written
	 * file back, which put a filesystem between a finished mesh and the list it
	 * was going into — and when the temporary could not be written, the whole
	 * thing failed at the last step with the work already done. The spell adds
	 * the row itself, from the bytes it produced; a new row appearing is how
	 * this knows it ran.
	 */
	const qsizetype before = workspaceBackgroundDocuments().size();
	create->cast( source->nif, shape );
	const QList<BackgroundNifDocument *> after = workspaceBackgroundDocuments();
	if ( after.size() <= before )
		return tr( "Nothing was generated — see the message the rigging step gave." );

	/* Named from the ROW, which the spell cannot do: it names the result after
	 * the model it was made from, and a row read out of an archive has no file
	 * path to name it after.
	 */
	if ( BackgroundNifDocument * made = after.last() ) {
		const QFileInfo from( source->currentFile );
		made->currentFile = from.absolutePath().isEmpty()
			? from.completeBaseName() + QStringLiteral( "_faceBones.nif" )
			: from.absolutePath() + QLatin1Char( '/' )
				+ from.completeBaseName() + QStringLiteral( "_faceBones.nif" );
		made->unsavedInMemory = true;
		made->sessionPreviewVisible = true;
		// beside the row it was made from, not wherever the spell found a window
		made->workspaceRoot = workspaceGroupRoot();
	}
	refreshAllDocumentSessions();
	return QString();
}

/*! Load one or more NIFs from anywhere on disk into Loaded NIFs.
 *
 *  The panel could only be filled from the resource browser or by opening a
 *  document window, so a file sitting in a mod folder — the usual case for a
 *  donor — had to be opened as a whole window first. Multi-select, because
 *  gathering a base head and its faceBones counterpart is one trip.
 *
 *  \return how many were added; failures are named rather than counted silently.
 */
int NifSkope::addWorkspaceDocumentsFromDialog()
{
	const QStringList paths = QFileDialog::getOpenFileNames( this,
		tr( "Add files to Loaded files" ), nif ? nif->getFolder() : QString(),
		tr( "NIF files (*.nif);;All files (*)" ) );
	if ( paths.isEmpty() )
		return 0;
	int added = 0;
	QStringList failed;
	for ( const QString & path : paths ) {
		if ( addWorkspaceDocumentFromFile( path ) )
			added++;
		else
			failed << QFileInfo( path ).fileName();
	}
	if ( !failed.isEmpty() )
		QMessageBox::warning( this, tr( "Add files" ),
			tr( "Could not read %1." ).arg( failed.join( QStringLiteral( ", " ) ) ) );
	if ( added )
		showTransientMessage( tr( "Added %1 file(s) to Loaded files" ).arg( added ), 5000 );
	return added;
}

/*! Write a data-only loaded NIF to a file the user picks.
 *
 *  These documents used to be nothing but read-only copies of files already on
 *  disk, so there was nowhere for "save" to belong. Now that one can be generated
 *  into the list — a faceBones NIF built from a donor, existing nowhere else —
 *  there has to be a way to put it somewhere, and a close that asks about it has
 *  to have something to call.
 *
 *  \return false when the user cancelled, or the write failed and was reported.
 *          A false here means "the close should not proceed".
 */
bool NifSkope::saveBackgroundDocumentAs( BackgroundNifDocument * document )
{
	if ( !document || !document->nif )
		return false;
	// its own name if it has one, so a generated _faceBones.nif offers itself
	// under the name it was generated as rather than as "untitled"
	QString suggested = document->currentFile;
	if ( suggested.isEmpty() )
		suggested = QDir( QDir::homePath() ).filePath( document->displayName() );
	const QString path = QFileDialog::getSaveFileName( this, tr( "Save %1" ).arg( document->displayName() ),
		suggested, tr( "NIF files (*.nif)" ) );
	if ( path.isEmpty() )
		return false;
	return saveBackgroundDocumentTo( document, path );
}

/*! The writing half of Save As, with the path already chosen.
 *
 *  Split out because the dialog is the one part of this a harness cannot drive,
 *  and it is the least interesting part: what is worth checking is that the bytes
 *  reach the file, that the row stops being unsaved, and that it now knows where
 *  it lives.
 */
bool NifSkope::saveBackgroundDocumentTo( BackgroundNifDocument * document, const QString & path )
{
	if ( !document || !document->nif || path.isEmpty() )
		return false;
	QFile out( path );
	if ( !out.open( QIODevice::WriteOnly ) || !document->nif->save( out ) ) {
		QMessageBox::warning( this, tr( "Save %1" ).arg( document->displayName() ),
			tr( "Could not write %1." ).arg( path ) );
		return false;
	}
	out.close();
	document->currentFile = path;
	document->markSaved();
	refreshAllDocumentSessions();
	showTransientMessage( tr( "Saved %1" ).arg( path ), 5000 );
	return true;
}

/*! Save As the exact Loaded NIF row captured when its drag started.
 *
 * Dropping on the browser never means "write into that archive/folder" — archive
 * rows are not writable, and the requested contract is to choose a destination.
 * One row only is enforced by LoadedNifsTreeView::startDrag. The row stays in
 * Loaded NIFs; this is copy/save semantics, not a move out of the workspace.
 */
bool NifSkope::saveDraggedLoadedNifAs( const QModelIndex & row,
	const QString & pathForTest )
{
	if ( !row.isValid() || row.model() != loadedNifsModel )
		return false;
	if ( BackgroundNifDocument * background = backgroundDocumentFromBrowserIndex( row ) )
		return pathForTest.isEmpty()
			? saveBackgroundDocumentAs( background )
			: saveBackgroundDocumentTo( background, pathForTest );

	NifSkope * document = documentFromBrowserIndex( row );
	if ( !document || !document->nif )
		return false;
	QString path = pathForTest;
	if ( path.isEmpty() ) {
		QString suggested = document->nif->getFileInfo().absoluteFilePath();
		if ( suggested.isEmpty() )
			suggested = QDir( QDir::homePath() ).filePath( document->documentDisplayName() );
		path = QFileDialog::getSaveFileName( this,
			tr( "Save %1" ).arg( document->documentDisplayName() ), suggested,
			fileFilters( false ) );
	}
	return !path.isEmpty() && document->saveFile( path );
}

bool NifSkope::promoteBackgroundDocument( BackgroundNifDocument * document )
{
	/* Make Primary used to manufacture another complete NifSkope main window,
	 * restore its docks and toolbars, show it, then hide this one. Apart from the
	 * visible "application reload", that replaced every piece of transient UI
	 * state. The already-proven swap path keeps this NifSkope, its views, models,
	 * searches and splitters alive and reloads only the primary model/Scene.
	 */
	return openBackgroundDocumentHere( document );
}

/*! Make one Loaded NIFs row the primary document — the row arrow, the row menu
 *  and a double-click all land here.
 *
 *  A ROW THAT ALREADY HAS A WINDOW IS SWITCHED TO, NEVER RE-OPENED. Only the
 *  data-only rows — the ones loaded into the panel rather than opened as
 *  documents — are swapped into this window; for anything already open this
 *  activates the document that exists, because opening a second window onto the
 *  same file is never what the gesture meant.
 *
 *  It went from being the double-click handler's body to being a function of its
 *  own when the arrow became a control: three gestures resolving the same row
 *  through three copies of this dispatch is three chances for them to come to
 *  mean different things. Promotion's side effects — marks following the
 *  promoted mesh, the skeleton pointer, the followers — all belong to the swap
 *  route underneath, so they come along by construction.
 */
bool NifSkope::makeLoadedRowPrimary( const QModelIndex & row )
{
	if ( !row.isValid() )
		return false;
	if ( NifSkope * document = documentFromBrowserIndex( row ) ) {
		if ( document == this )
			return false;		// already primary: the arrow is the indicator, not a button
		const int tab = documentTabWindows.indexOf( document );
		if ( tab < 0 )
			return false;
		activateDocumentTab( tab );
		return true;
	}
	BackgroundNifDocument * background = backgroundDocumentFromBrowserIndex( row );
	if ( !background )
		return false;
	// the same file may already be open as a window; switch to that rather than
	// opening a second copy of it
	for ( NifSkope * open : std::as_const( documentTabWindows ) ) {
		if ( open && !background->currentFile.isEmpty()
			&& open->currentFile == background->currentFile )
		{
			activateDocumentTab( documentTabWindows.indexOf( open ) );
			return true;
		}
	}
	return promoteBackgroundDocument( background );
}

bool NifSkope::confirmBackgroundDocumentRemoval( BackgroundNifDocument * document )
{
	if ( !document ) return false;
	if ( !document->isModified() ) return true;
	const QMessageBox::StandardButton answer = QMessageBox::warning( this,
		tr( "Unsaved loaded file" ),
		tr( "%1 has unsaved changes. Removing it from Loaded files permanently "
			"discards its in-memory copy.\n\nSave it first?" ).arg( document->displayName() ),
		QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
		QMessageBox::Cancel );
	if ( answer == QMessageBox::Cancel ) return false;
	if ( answer == QMessageBox::Save ) return saveBackgroundDocumentAs( document );
	return true;
}

bool NifSkope::removeBackgroundDocument( BackgroundNifDocument * document )
{
	if ( !confirmBackgroundDocumentRemoval( document ) ) return false;
	// The destructor detaches the document from the session list.
	delete document;
	refreshAllDocumentSessions();
	return true;
}

void NifSkope::refreshSessionPreview()
{
	if ( !ogl ) return;
	/* Two routes, because the two buttons mean different things. A SOLID document
	 * is rendered for real — its own Scene, materials and textures. A GHOSTED one
	 * is a flat translucent soup, which is what "show me roughly where this sits"
	 * wants and which avoids threading a global alpha through every shader.
	 */
	QVector<Vector3> solid, ghost;
	QVector<NifModel *> sceneModels, ghostModels;
	auto addDocument = [&]( NifModel * nif, bool isGhost ) {
		if ( isGhost ) {
			ghost += sessionDocumentTriangleSoup( nif );
			// still loaded, so it still keeps its Scene: a skinned mesh in another
			// document resolves its bones against it, and losing it drops that mesh
			// to bind pose — a display toggle moving geometry somewhere else
			ghostModels.append( nif );
		} else {
			sceneModels.append( nif );
		}
	};

	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
		if ( !sharesWorkspaceGroup( document ) || document == this || !document->sessionCollectionMember
			|| !document->sessionPreviewVisible
			|| document->sessionPreviewUnloaded || document->currentFile.isEmpty() )
			continue;
		addDocument( document->nif, document->sessionPreviewGhost );
	}
	for ( BackgroundNifDocument * document : workspaceBackgroundDocuments() ) {
		if ( !document || !document->selectedInWorkspace() || document->currentFile.isEmpty() )
			continue;
		addDocument( document->nif, document->sessionPreviewGhost );
	}
	ogl->setWorkspaceRenderModels( sceneModels, ghostModels );
	/* THE PRIMARY'S OWN ROW TOGGLES, which the two lists above cannot carry.
	 *
	 * Every document in them is drawn from a Scene of its own or as a soup, so
	 * hiding one means leaving it out and ghosting one means moving it to the
	 * other list. The primary is drawn by the viewport's own Scene from the model
	 * being edited: it cannot be left out without losing the grid, the gizmo and
	 * the selection with it, and it has to stay editable in the Block List while
	 * it is hidden. So its pair goes down as two Scene flags instead — the same
	 * hide and the same X-ray blend the per-block controls use, asked for the
	 * whole scene. */
	ogl->setPrimaryDisplayMode( sessionPreviewVisible && !sessionPreviewUnloaded,
		sessionPreviewGhost );
	if ( solid.isEmpty() && ghost.isEmpty() ) ogl->clearSessionDocumentPreview();
	else ogl->setSessionDocumentPreview( solid, ghost );
}

void NifSkope::refreshAllDocumentSessions()
{
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document && ( !document->backgroundWorkspaceDocument || document->isVisible() ) )
			document->rebuildDocumentTabs();
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document && document->isVisible() ) document->refreshSessionPreview();
}

void NifSkope::wireBlockListSelection()
{
	// Block-list multi-selection (Blender-style): Shift/Ctrl-click several blocks.
	// Row colours come from NifModel BackgroundRole (active #FFA040 / secondary
	// #FF602A). This must be re-run after every list->setModel() because
	// QAbstractItemView creates a fresh QItemSelectionModel on setModel(),
	// which silently drops this connection.
	connect( list->selectionModel(), &QItemSelectionModel::selectionChanged, this,
		[this]( const QItemSelection &, const QItemSelection & ) {
		// Publish the raw multi-selection (block numbers) so the Copy Branch
		// spell can union every selected block's branch. Done before the
		// object-sync guards below so it stays current even while selection
		// is driven programmatically.
		if ( nif ) {
			QList<qint32> selBlocks;
			for ( const QModelIndex & pidx : list->selectionModel()->selectedIndexes() ) {
				if ( pidx.column() != 0 )
					continue;
				QModelIndex src = ( pidx.model() == proxy ) ? proxy->mapTo( pidx ) : pidx;
				int b = nif->getBlockNumber( src );
				if ( b >= 0 && !selBlocks.contains( b ) )
					selBlocks.append( b );
			}
			setBlockListSelection( selBlocks );

			/* THE ROWS THAT LIGHT UP ARE THE ROWS THAT WERE CLICKED.
			 *
			 * The viewport can only draw an NiAVObject, so a click on a property
			 * or a texture set is walked up to the shape that owns it before it
			 * goes to the 3D view — toAV, below. That promotion then came back
			 * round through the object-selection mirror and repainted the LIST
			 * with it, so clicking a BSShaderTextureSet lit its whole shape branch
			 * and made the BSTriShape primary. Selecting a child is not selecting
			 * its parent, and the primary is whatever was clicked.
			 *
			 * The viewport still gets the shape. Only the list's own highlight is
			 * taken from the list, and the mirror leaves it alone while this is
			 * the direction of travel.
			 */
			nif->selHighlight = QSet<int>( selBlocks.begin(), selBlocks.end() );
			const QModelIndex currentRow = list->selectionModel()->currentIndex();
			const QModelIndex currentSrc = ( currentRow.model() == proxy )
				? proxy->mapTo( currentRow ) : currentRow;
			nif->selHighlightActive = nif->getBlockNumber( currentSrc );
			list->viewport()->update();
			if ( tree )
				tree->viewport()->update();
		}
		/* WHICH PLACING OF IT. A block under several parents is in the tree once
		 * per parent, and until now every one of those rows said exactly the same
		 * thing — so after a drag "moved it", which of them moved was a guess. The
		 * current row carries "2 of 3"; nothing else does.
		 */
		if ( proxy && list->model() == proxy )
			proxy->wwSetCurrentRow( list->currentIndex() );
		// 'selecting' is true while NifSkope::select() programmatically drives
		// the list (e.g. after a viewport click); without this guard the
		// resulting single-row ClearAndSelect echoed back into the object
		// selection and collapsed viewport multi-select.
		if ( !nif || !ogl || ogl->editMode || syncingObjToList || selecting )
			return;
		auto toAV = [this]( QModelIndex idx ) {
			if ( idx.model() == proxy )
				idx = proxy->mapTo( idx );
			int b = nif->getBlockNumber( idx );
			while ( b >= 0 && !nif->blockInherits( nif->getBlockIndex( b ), "NiAVObject" ) )
				b = nif->getParent( b );
			return b;
		};
		QSet<int> sel;
		// use selectedIndexes() (column 0) so it works regardless of the view's
		// selection behaviour; selectedRows() can come back empty
		for ( const QModelIndex & pidx : list->selectionModel()->selectedIndexes() ) {
			if ( pidx.column() != 0 )
				continue;
			int b = toAV( pidx );
			if ( b >= 0 )
				sel.insert( b );
		}
		if ( sel.isEmpty() )
			return;	// don't wipe a selection that came from the viewport
		// the list already shows exactly what the user clicked; tell the mirror
		// not to re-drive/re-scroll the list off this change
		updatingObjFromList = true;
		ogl->setObjectSelection( sel, toAV( list->selectionModel()->currentIndex() ) );
		updatingObjFromList = false;
	} );
}

/*! The Block List's visibility column, and its H / Alt+H.
 *
 * ONE piece of state under all of it. The eye writes Scene::hiddenNodes through
 * GLView, which is the set the viewport's H writes, which is the set
 * Node::isHidden() reads — so a block hidden by the key is a block whose eye is
 * shut, in either list mode, without either surface owning a copy. Ditto the
 * disc and Scene::ghostNodes.
 *
 * Neither the key hook nor the click hook lives in the view: the view knows
 * nothing about the proxy, about block numbers, or about the scene. It owns the
 * GESTURE (a press on a glyph must not select or drag the row) and hands the
 * meaning here.
 */
void NifSkope::wireBlockListVisibility()
{
	list->wwKeyHook = [this]( QKeyEvent * e ) -> bool {
		if ( !ogl || !nif )
			return false;
		const auto & keys = ShortcutRegistry::get();
		// Alt+H first: H is a prefix of it and matching order decides which wins
		if ( keys.matches( QStringLiteral( "viewport.unhide_all" ), e->key(), e->modifiers() ) ) {
			ogl->unhideAll();
			return true;
		}
		if ( keys.matches( QStringLiteral( "viewport.hide" ), e->key(), e->modifiers() ) ) {
			ogl->hideSelected();
			return true;
		}
		return false;
	};

	//! Which glyph is under a viewport point, or -1. The delegate paints from
	//! the same rects and the same role, so the drawn and the clickable glyph
	//! cannot end up in different places.
	list->wwVisSlotAt = [this]( const QModelIndex & idx, const QPoint & pos ) -> int {
		const int col = NifModel::wwVisColumn( list->model() );
		if ( col < 0 || !idx.isValid() )
			return -1;
		const QModelIndex cell = idx.sibling( idx.row(), col );
		if ( !cell.isValid() || cell.data( WwVisFlagsRole ).toInt() < 0 )
			return -1;
		const QRect r = list->visualRect( cell );
		for ( int s = 0; s < WwGlyphs::VisSlotCount; s++ )
			if ( WwGlyphs::visSlotRect( r, s ).contains( pos ) )
				return s;
		return -1;
	};

	list->wwVisToggle = [this]( const QModelIndex & idx, int slot ) {
		if ( !ogl || !nif || !idx.isValid() )
			return;
		const QModelIndex src = ( idx.model() == proxy ) ? proxy->mapTo( idx ) : idx;
		const int b = nif->getBlockNumber( src );
		if ( b < 0 )
			return;
		if ( slot == WwGlyphs::SlotVisible )
			ogl->setBlockHidden( b, !ogl->isBlockHidden( b ) );
		else
			ogl->setBlockGhosted( b, !ogl->isBlockGhosted( b ) );
	};

	/* ...and the same two rects explain themselves on hover.
	 *
	 * Resolved from wwVisSlotAt, so a tooltip cannot describe a glyph the click
	 * would miss — that is the whole reason it is not a second rect calculation.
	 * Empty outside the glyphs, because the row tooltip there is the per-type
	 * summary this column REPLACED, and answering over the whole row would have
	 * quietly deleted it.
	 *
	 * The wordings come from WwGlyphs, shared with the Loaded-NIFs strip: two
	 * surfaces over one piece of scene state, one vocabulary.
	 */
	list->wwVisTooltip = [this]( const QModelIndex & idx, const QPoint & pos ) -> QString {
		if ( !list->wwVisSlotAt )
			return QString();
		const int slot = list->wwVisSlotAt( idx, pos );
		if ( slot < 0 )
			return QString();
		const int col = NifModel::wwVisColumn( list->model() );
		const int flags = idx.sibling( idx.row(), col ).data( WwVisFlagsRole ).toInt();
		if ( flags < 0 )
			return QString();
		const bool visible = ( flags & 0x1 );
		const bool ghost = ( flags & 0x2 );
		// 0x4 / 0x8: the state comes from an ANCESTOR, and clicking here cannot
		// change it. The sentence has to send the reader to the parent rather
		// than invite a click that will do nothing.
		if ( slot == WwGlyphs::SlotVisible )
			return WwGlyphs::visibleTip( visible, ( flags & 0x4 ) );
		return WwGlyphs::seeThroughTip( ghost, visible, ( flags & 0x8 ) );
	};
}

void NifSkope::setBlockListQuickFilter( int id )
{
	blockListQuickFilter = id;
	// a type filter means "show me those blocks ONLY". Hierarchy mode can't do
	// that (a tree row can never show without its ancestors), so it temporarily
	// switches the list to the flat list view; All restores the hierarchy if the
	// filter was what left it.
	if ( id != 0 ) {
		if ( list && list->model() == proxy ) {
			blockListFilterRestoreHierarchy = true;
			if ( aList )
				aList->setChecked( true );
			setListMode();
		}
	} else if ( blockListFilterRestoreHierarchy ) {
		blockListFilterRestoreHierarchy = false;
		if ( aHierarchy )
			aHierarchy->setChecked( true );
		setListMode();
	}
	applyBlockListFilter();

	// the button carries which category is active, now that there is no chip row
	if ( !blockListFilterButton || !blockListFilterMenu )
		return;
	for ( QAction * a : blockListFilterMenu->actions() ) {
		if ( !a->property( "blockCategory" ).toBool() || a->data().toInt() != id )
			continue;
		a->setChecked( true );
		const bool isAll = id == 0;
		blockListFilterButton->setIcon( a->icon() );
		blockListFilterButton->setText( tr( "Filters" ) );
		blockListFilterButton->setToolButtonStyle(
			isAll ? Qt::ToolButtonTextOnly : Qt::ToolButtonTextBesideIcon );
		blockListFilterButton->setToolTip( tr( "Advanced search — category: %1" ).arg( a->text() ) );
	}
}

void NifSkope::applyBlockListFilter()
{
	if ( !list || !proxy || !nif || !blockListSearch ) return;
	const QStringList terms = blockListSearch->text().simplified().split(
		QLatin1Char( ' ' ), Qt::SkipEmptyParts );
	// No filter and none to clear: skip. Without this every block-list rows
	// signal walked all blocks and built a formatted searchable string per
	// block (getBlockNumber + itemName + Name lookups + .arg) just to decide
	// "keep everything".
	const bool filterActive = !terms.isEmpty() || blockListQuickFilter != 0;
	if ( !filterActive && !blockListFilterWasActive )
		return;
	blockListFilterWasActive = filterActive;
	QSet<int> visibleBlocks;
	auto directMatch = [this, &terms]( const QModelIndex & viewIndex ) {
		QModelIndex source = ( viewIndex.model() == proxy ? proxy->mapTo( viewIndex ) : viewIndex );
		int block = nif->getBlockNumber( source );
		if ( block < 0 || !blockMatchesQuickFilter( block ) ) return false;
		QModelIndex blockIndex = nif->getBlockIndex( block );
		QStringList searchableFields;
		if ( blockListSearchFields & SearchBlockNumber )
			searchableFields << QStringLiteral( "%1 #%1" ).arg( block );
		if ( blockListSearchFields & SearchBlockType )
			searchableFields << nif->itemName( blockIndex );
		if ( blockListSearchFields & SearchBlockName )
			searchableFields << nif->get<QString>( blockIndex, "Name" );
		if ( ( blockListSearchFields & SearchDisplayedValues ) && viewIndex.isValid() ) {
			for ( int column = 1; column < viewIndex.model()->columnCount( viewIndex.parent() ); column++ ) {
				QModelIndex displayed = viewIndex.sibling( viewIndex.row(), column );
				if ( displayed.isValid() )
					searchableFields << displayed.data( Qt::DisplayRole ).toString();
			}
		}
		const QString searchable = searchableFields.join( QLatin1Char( ' ' ) );
		if ( terms.isEmpty() ) return true;
		if ( blockListSearchMatchAllTerms ) {
			for ( const QString & term : terms )
				if ( !searchable.contains( term, Qt::CaseInsensitive ) ) return false;
			return true;
		}
		for ( const QString & term : terms )
			if ( searchable.contains( term, Qt::CaseInsensitive ) ) return true;
		return false;
	};

	if ( list->model() == nif ) {
		for ( int row = 0; row < nif->rowCount(); row++ ) {
			QModelIndex index = nif->index( row, 0 );
			int block = nif->getBlockNumber( index );
			const bool isBlock = block >= 0;
			const bool keep = !isBlock || directMatch( index );
			list->setRowHidden( row, QModelIndex(), !keep );
			if ( isBlock && keep ) visibleBlocks.insert( block );
		}
		blockListVisibleBlockCount = filterActive ? visibleBlocks.size() : -1;
		updateBlockListFooter();
		return;
	}
	if ( list->model() != proxy ) {
		blockListVisibleBlockCount = -1;
		updateBlockListFooter();
		return;
	}
	auto filterBranch = [&]( auto && self, const QModelIndex & parent ) -> bool {
		bool branchMatches = false;
		for ( int row = 0; row < proxy->rowCount( parent ); row++ ) {
			QModelIndex index = proxy->index( row, 0, parent );
			const bool childMatches = self( self, index );
			const bool rowMatches = directMatch( index );
			const bool keep = rowMatches || childMatches;
			list->setRowHidden( row, parent, !keep );
			if ( keep ) {
				const int visibleBlock = nif->getBlockNumber( proxy->mapTo( index ) );
				if ( visibleBlock >= 0 ) visibleBlocks.insert( visibleBlock );
			}
			if ( !terms.isEmpty() && childMatches ) list->expand( index );
			branchMatches = branchMatches || rowMatches || childMatches;
		}
		return branchMatches;
	};
	filterBranch( filterBranch, QModelIndex() );
	blockListVisibleBlockCount = filterActive ? visibleBlocks.size() : -1;
	updateBlockListFooter();
}

void NifSkope::applyBlockDetailsFilter()
{
	if ( !tree || !nif || !blockDetailsSearch || tree->model() != nif ) return;
	const QStringList terms = blockDetailsSearch->text().simplified().split(
		QLatin1Char( ' ' ), Qt::SkipEmptyParts );
	// No filter and none to clear: skip the walk. It recurses the whole
	// current block and STRINGIFIES every value column - on a 38k-vertex
	// shape that was ~0.5 s per selection change (and it runs twice per
	// viewport click via the list-mirror echo), which made click-selecting
	// high-poly shapes take seconds.
	// The pinned-only toggle is a filter in its own right, so it has to defeat
	// the empty-terms fast path and keep the walk alive while it is on.
	const bool pinnedOn = wwPinnedOnly;
	if ( terms.isEmpty() && !pinnedOn && !blockDetailsFilterWasActive )
		return;
	blockDetailsFilterWasActive = !terms.isEmpty() || pinnedOn;

	if ( terms.isEmpty() && !pinnedOn ) {
		tree->setDetailsFilter( false, {} );
		tree->refreshRowHiding();	// back to pure condition/version hiding
		if ( !wwBlankDetailsFilter ) tree->setEmptyMessage( QString() );
		return;
	}

	// Collect the rows to KEEP: matches (against name, value, AND type),
	// their ancestors (the path to a match stays visible), and matches'
	// whole subtrees (expanding a matching compound must show its members).
	// The keep set is handed to the view and enforced inside isRowHidden(),
	// because the view re-derives row visibility on every relayout — a
	// filter applied as one-shot setRowHidden calls was clobbered by the
	// next derivation pass, which made searching look broken.
	QSet<const void *> keep;
	std::function<void( const NifItem * )> keepSubtree =
		[&]( const NifItem * it ) {
		if ( !it || keep.contains( it ) )
			return;
		keep.insert( it );
		for ( const NifItem * c : it->children() )
			keepSubtree( c );
	};

	// Pinned-only: the keep set is the pinned rows, their subtrees (a pinned
	// compound must be expandable) and their ancestors (the path to a pinned
	// row has to stay visible, same rule the text filter uses). With no text
	// typed this IS the filter; with text, the search narrows within it.
	if ( pinnedOn ) {
		wwUpdatePinnedItems();
		const QModelIndex root = tree->rootIndex();
		for ( const void * p : nif->pinnedItems ) {
			const NifItem * item = static_cast<const NifItem *>( p );
			keepSubtree( item );
			for ( const NifItem * a = item->parent(); a; a = a->parent() ) {
				if ( a == nif->getItem( root ) )
					break;
				keep.insert( a );
			}
		}
		if ( terms.isEmpty() ) {
			const bool noPinnedFields = keep.isEmpty();
			tree->setDetailsFilter( true, std::move( keep ) );
			tree->refreshRowHiding();
			tree->setEmptyMessage( noPinnedFields
				? tr( "No pinned fields for this block type.\nRight-click a field to pin it." )
				: QString() );
			return;
		}
	}
	const QSet<const void *> pinnedKeep = pinnedOn ? keep : QSet<const void *>();
	if ( pinnedOn )
		keep.clear();
	std::function<bool( const QModelIndex & )> walk =
		[&]( const QModelIndex & parent ) -> bool {
		bool branchMatches = false;
		for ( int row = 0; row < nif->rowCount( parent ); row++ ) {
			QModelIndex nameIndex = nif->index( row, NifModel::NameCol, parent );
			const NifItem * item = nif->getItem( nameIndex );
			if ( !item )
				continue;
			QString searchable = nameIndex.data( Qt::DisplayRole ).toString();
			QModelIndex valueIndex = nif->index( row, NifModel::ValueCol, parent );
			if ( valueIndex.isValid() )
				searchable += QLatin1Char( ' ' ) + valueIndex.data( Qt::DisplayRole ).toString();
			QModelIndex typeIndex = nif->index( row, NifModel::TypeCol, parent );
			if ( typeIndex.isValid() )
				searchable += QLatin1Char( ' ' ) + typeIndex.data( Qt::DisplayRole ).toString();
			bool rowMatches = true;
			for ( const QString & term : terms ) {
				if ( !searchable.contains( term, Qt::CaseInsensitive ) ) {
					rowMatches = false;
					break;
				}
			}
			if ( rowMatches ) {
				// a match keeps its whole subtree — and skips the per-member
				// stringify walk (a matched Vertex Data no longer costs a
				// 38k-element text build)
				keepSubtree( item );
				branchMatches = true;
				continue;
			}
			if ( walk( nameIndex ) ) {
				keep.insert( item );
				tree->expand( nameIndex );
				branchMatches = true;
			}
		}
		return branchMatches;
	};
	walk( tree->rootIndex() );
	if ( pinnedOn )
		keep.intersect( pinnedKeep );
	const bool noMatchingFields = keep.isEmpty();
	tree->setDetailsFilter( true, std::move( keep ) );
	tree->refreshRowHiding();
	if ( noMatchingFields ) {
		const QString query = blockDetailsSearch->text().simplified();
		tree->setEmptyMessage( pinnedOn
			? tr( "No pinned fields match “%1”." ).arg( query )
			: tr( "No fields match “%1”." ).arg( query ) );
	} else {
		tree->setEmptyMessage( QString() );
	}
}

void NifSkope::updateHeaderPresentation()
{
	if ( !headerIdentity || !headerMeta || !nif ) return;

	const bool hasSource = !currentFile.isEmpty();
	const QString displayName = hasSource
		? QFileInfo( currentFile ).fileName() : tr( "Untitled NIF" );
	headerIdentity->setText( displayName + ( isWindowModified() ? QStringLiteral( " *" ) : QString() ) );
	headerMeta->setText( tr( "NIF %1 · User %2 · Bethesda %3" )
		.arg( nif->getVersion() ).arg( nif->getUserVersion() ).arg( nif->getBSVersion() ) );
	const QString source = hasSource ? QDir::toNativeSeparators( currentFile ) : tr( "Not saved yet" );
	const QString tip = tr( "%1\nNIF version %2\nUser version %3\nBethesda version %4" )
		.arg( source, nif->getVersion() )
		.arg( nif->getUserVersion() ).arg( nif->getBSVersion() );
	headerIdentity->setToolTip( tip );
	headerMeta->setToolTip( tip );
	if ( headerCopySourcePath ) {
		headerCopySourcePath->setEnabled( QFileInfo( currentFile ).isAbsolute() );
		headerCopySourcePath->setToolTip( headerCopySourcePath->isEnabled()
			? tr( "Copy the full path of this NIF" )
			: tr( "This NIF does not have a disk path" ) );
	}
}

void NifSkope::applyHeaderFilter()
{
	if ( !header || !headerSearch || !nif || header->model() != nif ) return;
	const QModelIndex root = header->rootIndex();
	if ( !root.isValid() ) {
		header->setEmptyMessage( tr( "Open a NIF to inspect its header." ) );
		return;
	}

	const QStringList terms = headerSearch->text().simplified().split(
		QLatin1Char( ' ' ), Qt::SkipEmptyParts );
	if ( terms.isEmpty() ) {
		if ( headerFilterWasActive ) {
			headerFilterWasActive = false;
			header->setDetailsFilter( false, {} );
			header->refreshRowHiding();
		}
		header->setEmptyMessage( QString() );
		return;
	}
	headerFilterWasActive = true;

	QSet<const void *> keep;
	std::function<void( const NifItem * )> keepSubtree = [&]( const NifItem * item ) {
		if ( !item || keep.contains( item ) ) return;
		keep.insert( item );
		for ( const NifItem * child : item->children() ) keepSubtree( child );
	};
	std::function<bool( const QModelIndex & )> walk = [&]( const QModelIndex & parent ) {
		bool branchMatches = false;
		for ( int row = 0; row < nif->rowCount( parent ); row++ ) {
			QModelIndex nameIndex = nif->index( row, NifModel::NameCol, parent );
			const NifItem * item = nif->getItem( nameIndex );
			if ( !item ) continue;
			QString searchable = nameIndex.data( Qt::DisplayRole ).toString();
			for ( int column : { int( NifModel::ValueCol ), int( NifModel::TypeCol ) } ) {
				QModelIndex value = nif->index( row, column, parent );
				if ( value.isValid() ) searchable += QLatin1Char( ' ' )
					+ value.data( Qt::DisplayRole ).toString();
			}
			bool rowMatches = true;
			for ( const QString & term : terms ) {
				if ( !searchable.contains( term, Qt::CaseInsensitive ) ) {
					rowMatches = false;
					break;
				}
			}
			if ( rowMatches ) {
				keepSubtree( item );
				branchMatches = true;
				continue;
			}
			if ( walk( nameIndex ) ) {
				keep.insert( item );
				header->expand( nameIndex );
				branchMatches = true;
			}
		}
		return branchMatches;
	};
	walk( root );
	const bool noMatches = keep.isEmpty();
	header->setDetailsFilter( true, std::move( keep ) );
	header->refreshRowHiding();
	header->setEmptyMessage( noMatches
		? tr( "No header fields match “%1”." ).arg( headerSearch->text().simplified() )
		: QString() );
}

// ---- Block Details sticky view state (WW) ---------------------------------
// Expansion + scroll are remembered per block TYPE, so hopping between five
// BSTriShapes keeps the same rows open instead of resetting every click.

namespace
{
const QChar wwPathSep( '\x1f' );

QString wwDetailsRowKey( const NifModel * nif, const QModelIndex & idx )
{
	// row identity: field name normally, row number inside arrays (array
	// element names are positional pseudonyms)
	QModelIndex parent = idx.parent();
	if ( parent.isValid() && nif->isArray( parent ) )
		return QString::number( idx.row() );
	return nif->itemName( idx );
}
}

// ---- pinned fields (WW) ---------------------------------------------------
// Pinning is remembered per block TYPE as a field PATH, not as an item
// pointer or a row number: the whole point is that starring Glossiness on one
// BSLightingShaderProperty stars it on every one you click afterwards. The
// path convention is shared with the sticky-expansion state above.

QString NifSkope::wwFieldPath( const QModelIndex & index ) const
{
	if ( !nif || !index.isValid() || index.model() != nif )
		return QString();
	const QModelIndex block = nif->getBlockIndex( index );
	if ( !block.isValid() )
		return QString();

	QStringList segs;
	QModelIndex idx = index.sibling( index.row(), 0 );
	while ( idx.isValid() && idx != block ) {
		segs.prepend( wwDetailsRowKey( nif, idx ) );
		idx = idx.parent();
	}
	// index was not under a block (header/footer/the block row itself)
	if ( !idx.isValid() || segs.isEmpty() )
		return QString();
	return segs.join( wwPathSep );
}

QModelIndex NifSkope::wwResolveFieldPath( const QModelIndex & root, const QString & path ) const
{
	if ( !nif || !root.isValid() || path.isEmpty() )
		return QModelIndex();

	QModelIndex idx = root;
	const QStringList segs = path.split( wwPathSep );
	for ( const QString & seg : segs ) {
		QModelIndex next;
		bool numeric = false;
		const int row = seg.toInt( &numeric );
		if ( numeric && nif->isArray( idx ) ) {
			next = nif->index( row, 0, idx );
		} else {
			next = nif->getIndex( idx, seg );
			if ( next.isValid() )
				next = next.sibling( next.row(), 0 );
		}
		idx = next;
		if ( !idx.isValid() )
			return QModelIndex();
	}
	return idx;
}

bool NifSkope::wwIsFieldPinned( const QModelIndex & index ) const
{
	if ( !nif )
		return false;
	const QModelIndex block = nif->getBlockIndex( index );
	const QString path = wwFieldPath( index );
	if ( !block.isValid() || path.isEmpty() )
		return false;
	return wwPinnedFields.value( nif->itemName( block ) ).contains( path );
}

void NifSkope::wwTogglePinField( const QModelIndex & index )
{
	if ( !nif )
		return;
	const QModelIndex block = nif->getBlockIndex( index );
	const QString path = wwFieldPath( index );
	if ( !block.isValid() || path.isEmpty() )
		return;

	const QString type = nif->itemName( block );
	QSet<QString> & set = wwPinnedFields[type];
	if ( set.contains( path ) )
		set.remove( path );
	else
		set.insert( path );
	if ( set.isEmpty() )
		wwPinnedFields.remove( type );

	wwSavePinnedFields();
	wwUpdatePinnedItems();
	// the star lives in the Name column's DisplayRole
	if ( tree )
		tree->viewport()->update();
	// a pin/unpin while the pinned-only filter is up changes what's visible
	if ( wwPinnedOnly )
		applyBlockDetailsFilter();
}

void NifSkope::wwUpdatePinnedItems()
{
	if ( !nif )
		return;
	nif->pinnedItems.clear();
	auto updatePinTip = [this]() {
		if ( !blockDetailsPinFilter || !nif ) return;
		const int count = nif->pinnedItems.size();
		blockDetailsPinFilter->setToolTip( count == 0
			? tr( "No fields are pinned for this block type.\nRight-click any field to pin it." )
			: ( count == 1
				? tr( "Show the 1 pinned field only.\nRight-click any field to change pins." )
				: tr( "Show the %1 pinned fields only.\nRight-click any field to change pins." )
					.arg( count ) ) );
	};
	if ( !tree || tree->model() != nif ) {
		updatePinTip();
		return;
	}
	const QModelIndex root = tree->rootIndex();
	if ( !root.isValid() || !nif->isNiBlock( root ) ) {
		updatePinTip();
		return;
	}

	const auto it = wwPinnedFields.constFind( nif->itemName( root ) );
	if ( it == wwPinnedFields.constEnd() ) {
		updatePinTip();
		return;
	}
	for ( const QString & path : *it ) {
		QModelIndex idx = wwResolveFieldPath( root, path );
		if ( idx.isValid() ) {
			if ( const NifItem * item = nif->getItem( idx ) )
				nif->pinnedItems.insert( item );
		}
	}
	updatePinTip();
}

void NifSkope::wwLoadPinnedFields()
{
	wwPinnedFields.clear();
	QSettings settings;
	settings.beginGroup( QStringLiteral( "BlockDetails/PinnedFields" ) );
	for ( const QString & type : settings.childKeys() ) {
		const QStringList paths = settings.value( type ).toStringList();
		if ( !paths.isEmpty() )
			wwPinnedFields.insert( type, QSet<QString>( paths.constBegin(), paths.constEnd() ) );
	}
	settings.endGroup();
}

void NifSkope::wwSavePinnedFields() const
{
	QSettings settings;
	settings.beginGroup( QStringLiteral( "BlockDetails/PinnedFields" ) );
	settings.remove( QString() );	// drop types that no longer have pins
	for ( auto it = wwPinnedFields.constBegin(); it != wwPinnedFields.constEnd(); ++it ) {
		QStringList paths( it.value().constBegin(), it.value().constEnd() );
		paths.sort();
		settings.setValue( it.key(), paths );
	}
	settings.endGroup();
}

void NifSkope::wwCaptureDetailsState()
{
	if ( !tree || !nif || tree->model() != nif )
		return;
	QModelIndex root = tree->rootIndex();
	if ( !root.isValid() || !nif->isNiBlock( root ) )
		return;

	WwDetailsState state;
	std::function<void( const QModelIndex &, const QString & )> walk =
		[&]( const QModelIndex & parent, const QString & prefix ) {
		const int cnt = nif->rowCount( parent );
		// don't walk giant arrays (their elements aren't worth remembering,
		// and a 38k-row walk per block switch is exactly the kind of cost
		// this dock just got rid of)
		if ( cnt > 2000 )
			return;
		for ( int r = 0; r < cnt; r++ ) {
			QModelIndex c = nif->index( r, 0, parent );
			if ( !c.isValid() || !tree->isExpanded( c ) )
				continue;
			const QString key = prefix.isEmpty()
				? wwDetailsRowKey( nif, c )
				: prefix + wwPathSep + wwDetailsRowKey( nif, c );
			state.expanded << key;
			walk( c, key );
		}
	};
	walk( root, QString() );
	state.scroll = tree->verticalScrollBar() ? tree->verticalScrollBar()->value() : 0;
	wwDetailsState.insert( nif->itemName( root ), state );
}

bool NifSkope::wwHasDetailsState( const QModelIndex & root ) const
{
	return root.isValid() && nif && wwDetailsState.contains( nif->itemName( root ) );
}

void NifSkope::wwRestoreDetailsState( const QModelIndex & root )
{
	if ( !tree || !nif || !root.isValid() )
		return;
	const auto it = wwDetailsState.constFind( nif->itemName( root ) );
	if ( it == wwDetailsState.constEnd() )
		return;

	for ( const QString & path : it->expanded ) {
		QModelIndex idx = root;
		const QStringList segs = path.split( wwPathSep );
		for ( const QString & seg : segs ) {
			QModelIndex next;
			bool numeric = false;
			const int row = seg.toInt( &numeric );
			if ( numeric && nif->isArray( idx ) ) {
				next = nif->index( row, 0, idx );
			} else {
				next = nif->getIndex( idx, seg );
				if ( next.isValid() )
					next = next.sibling( next.row(), 0 );
			}
			idx = next;
			if ( !idx.isValid() )
				break;
		}
		if ( idx.isValid() && idx != root )
			tree->expand( idx );
	}

	// scroll after the expansions have relaid the view
	const int scroll = it->scroll;
	QTimer::singleShot( 0, tree, [this, scroll]() {
		if ( tree && tree->verticalScrollBar() )
			tree->verticalScrollBar()->setValue( scroll );
	} );
}

// ---- field-value clipboard (WW) -------------------------------------------
// Copy any leaf field once, then paste it onto every selected block that has
// the same field (resolved by name path), as a single undo step. Shared
// across windows like the row clipboard.

namespace
{
struct WwFieldClipboard {
	QString fieldName;
	QString displayValue;
	QVector<QPair<QString, int>> path;	// (name, row) segments from block root
	NifValue value;
	bool valid = false;
};
WwFieldClipboard wwFieldClip;
}

void NifSkope::wwCopyFieldValue( const QModelIndex & index )
{
	if ( !nif )
		return;
	const NifItem * item = nif->getItem( index );
	if ( !item || item->valueType() == NifValue::tNone )
		return;

	QVector<QPair<QString, int>> path;
	const NifItem * walk = item;
	while ( walk && !nif->isTopItem( walk ) ) {
		path.prepend( { walk->name(), walk->row() } );
		walk = walk->parent();
	}
	// only block fields multi-paste (header rows have no counterparts)
	if ( !walk || nif->getBlockNumber( walk ) < 0 || path.isEmpty() )
		return;

	wwFieldClip.fieldName = item->name();
	wwFieldClip.displayValue = item->getValueAsString();
	if ( wwFieldClip.displayValue.size() > 24 )
		wwFieldClip.displayValue = wwFieldClip.displayValue.left( 21 ) + QLatin1String( "..." );
	wwFieldClip.path = path;
	wwFieldClip.value = item->value();
	wwFieldClip.valid = true;
}

bool NifSkope::wwFieldClipboardValid() const
{
	return wwFieldClip.valid;
}

QString NifSkope::wwFieldClipboardLabel() const
{
	if ( !wwFieldClip.valid )
		return QString();
	if ( wwFieldClip.displayValue.isEmpty() )
		return QStringLiteral( "\"%1\"" ).arg( wwFieldClip.fieldName );
	return QStringLiteral( "\"%1\" = %2" ).arg( wwFieldClip.fieldName, wwFieldClip.displayValue );
}

void NifSkope::wwPasteFieldToBlocks( const QList<qint32> & blocks )
{
	if ( !nif || !wwFieldClip.valid || blocks.isEmpty() )
		return;

	ChangeValueCommand::createTransaction();
	int applied = 0;
	for ( qint32 b : blocks ) {
		const NifItem * item = nif->getBlockItem( b );
		for ( const auto & seg : std::as_const( wwFieldClip.path ) ) {
			if ( !item )
				break;
			if ( item->isArray() )
				item = item->child( seg.second );
			else
				item = nif->getItem( item, seg.first, false );
		}
		if ( !item || item->valueType() != wwFieldClip.value.type() )
			continue;
		QModelIndex vi = nif->itemToIndex( item, NifModel::ValueCol );
		if ( !vi.isValid() )
			continue;
		// old value is captured before the push; push() itself applies the new
		nif->undoStack->push( new ChangeValueCommand(
			vi, item->value(), wwFieldClip.value, item->name(), nif ) );
		applied++;
	}
	showTransientMessage(
		tr( "Pasted %1 onto %2 of %3 selected blocks" )
			.arg( wwFieldClipboardLabel() ).arg( applied ).arg( blocks.size() ), 4000 );
}

// ---- diff-vs-reference (WW) -----------------------------------------------
// Pin one block as the reference; whatever Block Details then shows gets its
// differing rows accented in the standard orange. The differing-item sets
// live in NifModel (served per-role); the reference values for "Take" live
// here. Recomputed once per block switch / edit burst, never per paint.

void NifSkope::setDiffReference( const QModelIndex & blockIndex )
{
	if ( !nif )
		return;
	QModelIndex block = blockIndex;
	if ( block.isValid() && block.model() == proxy )
		block = proxy->mapTo( block );
	const int bn = nif->getBlockNumber( block );
	if ( bn < 0 )
		return;
	wwDiffRefIndex = QPersistentModelIndex( nif->getBlockIndex( bn ) );
	nif->diffRefBlock = bn;
	updateDiffHighlight();
}

void NifSkope::clearDiffReference()
{
	wwDiffRefIndex = QPersistentModelIndex();
	if ( nif ) {
		nif->diffRefBlock = -1;
		nif->diffItems.clear();
		nif->diffRefText.clear();
		nif->diffRefValues.clear();
	}
	if ( wwDiffBanner )
		wwDiffBanner->hide();
	if ( tree ) {
		tree->setColumnHidden( NifModel::WwRefCol, true );
		tree->viewport()->update();
	}
	if ( list )
		list->viewport()->update();
}

void NifSkope::queueDiffRecompute()
{
	if ( wwDiffRecomputeQueued || !nif || nif->diffRefBlock < 0 )
		return;
	wwDiffRecomputeQueued = true;
	QTimer::singleShot( 0, this, [this]() {
		wwDiffRecomputeQueued = false;
		updateDiffHighlight();
	} );
}

void NifSkope::updateDiffHighlight()
{
	if ( !nif )
		return;
	if ( !wwDiffRefIndex.isValid() ) {
		// reference block got deleted (or the file reloaded)
		if ( nif->diffRefBlock >= 0 )
			clearDiffReference();
		return;
	}
	if ( nif->getState() != BaseModel::Default ) {
		queueDiffRecompute();
		return;
	}

	nif->diffItems.clear();
	nif->diffRefText.clear();
	nif->diffRefValues.clear();
	nif->diffRefBlock = nif->getBlockNumber( QModelIndex( wwDiffRefIndex ) );

	const QModelIndex rootIdx = ( tree && tree->model() == nif ) ? tree->rootIndex() : QModelIndex();
	const NifItem * cur = nif->getItem( rootIdx );
	const NifItem * ref = nif->getItem( QModelIndex( wwDiffRefIndex ) );
	int diffLeaves = 0;

	if ( cur && ref && cur != ref && rootIdx.isValid() && nif->isNiBlock( rootIdx ) ) {
		auto valueDiffers = []( const NifItem * a, const NifItem * b ) {
			if ( a->valueType() != b->valueType() )
				return true;
			if ( a->valueType() == NifValue::tNone )
				return false;
			return a->getValueAsVariant() != b->getValueAsVariant();
		};
		std::function<bool( const NifItem *, const NifItem * )> walk =
			[&]( const NifItem * c, const NifItem * r ) -> bool {
			const int ccnt = c->childCount();
			const int rcnt = r->childCount();
			if ( !ccnt && !rcnt ) {
				if ( !valueDiffers( c, r ) )
					return false;
				diffLeaves++;
				// bound the stored reference data on pathological diffs
				if ( nif->diffRefValues.size() < 4000 ) {
					QString refText = r->getValueAsString();
					if ( refText.size() > 100 )
						refText = refText.left( 97 ) + QLatin1String( "..." );
					nif->diffRefText.insert( c, refText );
					nif->diffRefValues.insert( c, r->value() );
				}
				return true;
			}
			bool differs = false;
			if ( c->isArray() && ccnt != rcnt ) {
				// different lengths: flag the array row, skip element compare
				differs = true;
			} else if ( ccnt > 500 ) {
				// big arrays are compared by length only (perf guardrail);
				// element-level diff of vertex data is the table view's job
			} else {
				for ( int i = 0; i < ccnt; i++ ) {
					const NifItem * cc = c->child( i );
					if ( !cc )
						continue;
					const NifItem * rc = ( i < rcnt ) ? r->child( i ) : nullptr;
					if ( rc && !c->isArray() && rc->name() != cc->name() )
						rc = nullptr;
					if ( !rc && !c->isArray() ) {
						for ( int j = 0; j < rcnt; j++ ) {
							const NifItem * cand = r->child( j );
							if ( cand && cand->name() == cc->name() ) {
								rc = cand;
								break;
							}
						}
					}
					if ( !rc ) {
						// no counterpart on the reference side
						nif->diffItems.insert( cc );
						differs = true;
						continue;
					}
					if ( walk( cc, rc ) ) {
						nif->diffItems.insert( cc );
						differs = true;
					}
				}
			}
			return differs;
		};
		walk( cur, ref );
	}

	// banner: one plain grey line above the filter field
	if ( wwDiffBanner && wwDiffLabel ) {
		const QModelIndex refIdx( wwDiffRefIndex );
		QString text = tr( "Diff vs: %1 %2" )
			.arg( nif->diffRefBlock ).arg( nif->itemName( refIdx ) );
		if ( cur && ref && cur == ref )
			text += tr( " — showing the reference block" );
		else if ( cur && ref && cur->name() != ref->name() )
			text += tr( " — different types, matching fields only" );
		else if ( cur && ref )
			text += tr( " — %1 row(s) differ" ).arg( diffLeaves );
		wwDiffLabel->setText( text );
		wwDiffBanner->show();
	}

	// the Reference column rides the diff state: shown right after Value,
	// hidden again when the reference is cleared
	if ( tree && tree->isColumnHidden( NifModel::WwRefCol ) ) {
		tree->setColumnHidden( NifModel::WwRefCol, false );
		QHeaderView * hh = tree->header();
		const int wantVisual = hh->visualIndex( NifModel::ValueCol ) + 1;
		if ( hh->visualIndex( NifModel::WwRefCol ) != wantVisual )
			hh->moveSection( hh->visualIndex( NifModel::WwRefCol ), wantVisual );
		if ( hh->sectionSize( NifModel::WwRefCol ) < 60 )
			hh->resizeSection( NifModel::WwRefCol, 160 );
	}

	if ( tree )
		tree->viewport()->update();
	if ( list )
		list->viewport()->update();
}

void NifSkope::wwTakeReferenceValue( const QModelIndex & index )
{
	if ( !nif )
		return;
	const NifItem * item = nif->getItem( index );
	const auto it = nif->diffRefValues.constFind( item );
	if ( !item || it == nif->diffRefValues.constEnd() )
		return;
	QModelIndex vi = nif->itemToIndex( item, NifModel::ValueCol );
	if ( !vi.isValid() )
		return;
	ChangeValueCommand::createTransaction();
	nif->undoStack->push( new ChangeValueCommand( vi, item->value(), it.value(), item->name(), nif ) );
}

void NifSkope::wwTakeAllReferenceValues()
{
	if ( !nif || nif->diffRefValues.isEmpty() )
		return;
	ChangeValueCommand::createTransaction();
	// iterate over a copy: the pushes fire dataChanged, which queues (deferred)
	// diff recomputes that will rebuild the model's reference sets afterwards
	const auto refValues = nif->diffRefValues;
	for ( auto it = refValues.constBegin(); it != refValues.constEnd(); ++it ) {
		const NifItem * item = static_cast<const NifItem *>( it.key() );
		QModelIndex vi = nif->itemToIndex( item, NifModel::ValueCol );
		if ( !vi.isValid() )
			continue;
		nif->undoStack->push( new ChangeValueCommand( vi, item->value(), it.value(), item->name(), nif ) );
	}
}

void NifSkope::wwPasteFieldToRow( const QModelIndex & index )
{
	if ( !nif || !wwFieldClip.valid )
		return;
	const NifItem * item = nif->getItem( index );
	if ( !item || item->valueType() != wwFieldClip.value.type() )
		return;
	QModelIndex vi = nif->itemToIndex( item, NifModel::ValueCol );
	if ( !vi.isValid() )
		return;
	ChangeValueCommand::createTransaction();
	nif->undoStack->push( new ChangeValueCommand( vi, item->value(), wwFieldClip.value, item->name(), nif ) );
}

void NifSkope::wwCopyReferenceValue( const QModelIndex & index )
{
	// same clipboard as Copy Field Value, but carrying the REFERENCE block's
	// value for this row — so it can be pasted onto this block, other rows,
	// or the block-list multi-selection
	if ( !nif )
		return;
	const NifItem * item = nif->getItem( index );
	const auto it = nif->diffRefValues.constFind( item );
	if ( !item || it == nif->diffRefValues.constEnd() )
		return;

	QVector<QPair<QString, int>> path;
	const NifItem * walk = item;
	while ( walk && !nif->isTopItem( walk ) ) {
		path.prepend( { walk->name(), walk->row() } );
		walk = walk->parent();
	}
	if ( !walk || nif->getBlockNumber( walk ) < 0 || path.isEmpty() )
		return;

	wwFieldClip.fieldName = item->name();
	wwFieldClip.displayValue = it.value().toString();
	if ( wwFieldClip.displayValue.size() > 24 )
		wwFieldClip.displayValue = wwFieldClip.displayValue.left( 21 ) + QLatin1String( "..." );
	wwFieldClip.path = path;
	wwFieldClip.value = it.value();
	wwFieldClip.valid = true;
}

bool NifSkope::blockMatchesQuickFilter( int block ) const
{
	if ( !nif || block < 0 || blockListQuickFilter == 0 ) return true;
	QModelIndex index = nif->getBlockIndex( block );
	if ( !index.isValid() ) return false;
	const QString type = nif->itemName( index );
	switch ( blockListQuickFilter ) {
	case 1:
		return nif->blockInherits( index, "NiGeometry" )
			|| type.contains( QStringLiteral( "TriShape" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Mesh" ), Qt::CaseInsensitive );
	case 2:
		return nif->blockInherits( index, "NiNode" );
	case 3:
		return type.contains( QStringLiteral( "Skin" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Bone" ), Qt::CaseInsensitive );
	case 4:
		return nif->blockInherits( index, "NiProperty" )
			|| type.contains( QStringLiteral( "Shader" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Material" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Texture" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Image" ), Qt::CaseInsensitive );
	case 5:
		return type.startsWith( QStringLiteral( "bhk" ) )
			|| type.contains( QStringLiteral( "Collision" ), Qt::CaseInsensitive );
	case 6:
		return nif->blockInherits( index, "NiTimeController" )
			|| type.contains( QStringLiteral( "Controller" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Interpolator" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Sequence" ), Qt::CaseInsensitive )
			|| type.contains( QStringLiteral( "Keyframe" ), Qt::CaseInsensitive );
	case 7:
		return nif->blockInherits( index, "NiExtraData" )
			|| type.contains( QStringLiteral( "ExtraData" ), Qt::CaseInsensitive );
	default:
		return true;
	}
}

void NifSkope::navigateBlockListHistory( int delta )
{
	if ( !nif || blockListHistory.isEmpty() ) return;
	int next = blockListHistoryPosition + delta;
	while ( next >= 0 && next < blockListHistory.size() ) {
		int block = blockListHistory.at( next );
		if ( nif->getBlockIndex( block ).isValid() ) {
			blockListHistoryPosition = next;
			navigatingBlockListHistory = true;
			select( nif->getBlockIndex( block ) );
			return;
		}
		next += delta;
	}
}

void NifSkope::goToBlock()
{
	if ( !nif || nif->getBlockCount() <= 0 ) return;
	bool accepted = false;
	QString query = QInputDialog::getText( this, tr( "Go to Block" ),
		tr( "Block number, type, or name:" ), QLineEdit::Normal, QString(), &accepted ).trimmed();
	if ( !accepted || query.isEmpty() ) return;
	QString numberText = query;
	if ( numberText.startsWith( QLatin1Char( '#' ) ) ) numberText.remove( 0, 1 );
	bool numberOK = false;
	int block = numberText.toInt( &numberOK );
	if ( !( numberOK && block >= 0 && block < nif->getBlockCount() ) ) {
		block = -1;
		for ( int candidate = 0; candidate < nif->getBlockCount(); candidate++ ) {
			QModelIndex index = nif->getBlockIndex( candidate );
			QString haystack = nif->itemName( index ) + QLatin1Char( ' ' ) + nif->get<QString>( index, "Name" );
			if ( haystack.contains( query, Qt::CaseInsensitive ) ) {
				block = candidate;
				break;
			}
		}
	}
	if ( block < 0 ) {
		showTransientMessage( tr( "No block matches \"%1\"." ).arg( query ), 3500 );
		return;
	}
	blockListSearch->clear();
	blockListQuickFilter = 0;
	setBlockListQuickFilter( 0 );
	if ( blockListFilterRestoreHierarchy ) {
		blockListFilterRestoreHierarchy = false;
		if ( aHierarchy )
			aHierarchy->setChecked( true );
		setListMode();
	}
	applyBlockListFilter();
	select( nif->getBlockIndex( block ) );
}

void NifSkope::updateBlockListNavigation( const QModelIndex & selection )
{
	if ( !nif ) return;
	QModelIndex index = selection.isValid() ? selection : currentNifIndex();
	int block = nif->getBlockNumber( index );
	if ( block >= 0 ) {
		if ( navigatingBlockListHistory ) {
			navigatingBlockListHistory = false;
		} else if ( blockListHistoryPosition < 0 || blockListHistory.value( blockListHistoryPosition, -1 ) != block ) {
			while ( blockListHistory.size() > blockListHistoryPosition + 1 ) blockListHistory.removeLast();
			blockListHistory.append( block );
			if ( blockListHistory.size() > 64 ) blockListHistory.removeFirst();
			blockListHistoryPosition = blockListHistory.size() - 1;
		}
	}
	if ( blockListBack ) blockListBack->setEnabled( blockListHistoryPosition > 0 );
	if ( blockListForward ) blockListForward->setEnabled(
		blockListHistoryPosition >= 0 && blockListHistoryPosition + 1 < blockListHistory.size() );

	auto blockLabel = [this]( int b ) {
		QModelIndex i = nif->getBlockIndex( b );
		QString name = nif->get<QString>( i, "Name" );
		return name.isEmpty() ? tr( "#%1 %2" ).arg( b ).arg( nif->itemName( i ) )
			: tr( "#%1 %2" ).arg( b ).arg( name );
	};
	if ( blockListBreadcrumb ) {
		QList<int> pathBlocks;
		QSet<int> visited;
		int parent = block;
		while ( parent >= 0 && !visited.contains( parent ) ) {
			visited.insert( parent );
			pathBlocks.prepend( parent );
			parent = nif->getParent( parent );
		}
		QStringList plainPath;
		QStringList richPath;
		for ( int pathBlock : std::as_const( pathBlocks ) ) {
			const QString label = blockLabel( pathBlock );
			plainPath.append( label );
			if ( pathBlock == block ) {
				richPath.append( QStringLiteral( "<span style=\"color:%1;\">%2</span>" )
					.arg( wwSkinColor( "accent" ), label.toHtmlEscaped() ) );
			} else {
				richPath.append( QStringLiteral(
					"<a href=\"%1\" style=\"color:%2;text-decoration:none;\">%3</a>" )
					.arg( pathBlock ).arg( wwSkinColor( "text" ), label.toHtmlEscaped() ) );
			}
		}
		if ( richPath.isEmpty() ) {
			blockListBreadcrumb->clear();
			blockListBreadcrumb->setAccessibleName( tr( "No block selected" ) );
			blockListBreadcrumb->hide();
		} else {
			blockListBreadcrumb->setText( richPath.join( QStringLiteral( "  ›  " ) ) );
			const QString plain = plainPath.join( QStringLiteral( "  ›  " ) );
			blockListBreadcrumb->setToolTip( plain );
			blockListBreadcrumb->setAccessibleName( plain );
			blockListBreadcrumb->show();
		}
	}
	if ( blockListPin ) {
		QSignalBlocker blocker( blockListPin );
		blockListPin->setEnabled( block >= 0 );
		blockListPin->setChecked( blockListPins.contains( block ) );
		QMenu * menu = blockListPin->menu();
		menu->clear();
		QList<int> pins = blockListPins.values();
		std::sort( pins.begin(), pins.end() );
		if ( pins.isEmpty() ) menu->addAction( tr( "No pinned blocks" ) )->setEnabled( false );
		for ( int pinned : pins ) {
			if ( !nif->getBlockIndex( pinned ).isValid() ) continue;
			QAction * action = menu->addAction( blockLabel( pinned ) );
			connect( action, &QAction::triggered, this, [this, pinned]() { select( nif->getBlockIndex( pinned ) ); } );
		}
	}
	if ( blockListRelations ) {
		QMenu * menu = blockListRelations->menu();
		menu->clear();
		QList<int> outgoing = ( block >= 0 ? nif->getChildLinks( block ) : QList<int>() );
		QList<int> incoming = ( block >= 0 ? nif->getParentLinks( block ) : QList<int>() );
		std::sort( outgoing.begin(), outgoing.end() );
		std::sort( incoming.begin(), incoming.end() );
		outgoing.erase( std::unique( outgoing.begin(), outgoing.end() ), outgoing.end() );
		incoming.erase( std::unique( incoming.begin(), incoming.end() ), incoming.end() );
		blockListRelations->setEnabled( block >= 0 && !( outgoing.isEmpty() && incoming.isEmpty() ) );
		// compact "out/in" counts only — the word "Links" cost ~35px of the
		// dock's minimum width (the tooltip carries the meaning)
		blockListRelations->setText( tr( "%1→ %2←" ).arg( outgoing.size() ).arg( incoming.size() ) );
		blockListRelations->setToolTip( tr( "References for the selected block: %1 outgoing, %2 incoming" )
			.arg( outgoing.size() ).arg( incoming.size() ) );
		auto addLinks = [this, menu, &blockLabel]( const QString & title, const QList<int> & links ) {
			menu->addSection( title );
			if ( links.isEmpty() ) menu->addAction( tr( "None" ) )->setEnabled( false );
			for ( int linked : links ) {
				if ( !nif->getBlockIndex( linked ).isValid() ) continue;
				QAction * action = menu->addAction( blockLabel( linked ) );
				connect( action, &QAction::triggered, this, [this, linked]() { select( nif->getBlockIndex( linked ) ); } );
			}
		};
		addLinks( tr( "Links to" ), outgoing );
		addLinks( tr( "Referenced by" ), incoming );
	}
	updateBlockListFooter();
}

void NifSkope::updateBlockListFooter()
{
	if ( !nif || !list ) return;
	if ( blockListStatsDirty ) {
		blockListStatsBlocks = nif->getBlockCount();
		blockListStatsShapes = 0;
		blockListStatsVertices = 0;
		blockListStatsTriangles = 0;
		for ( int b = 0; b < blockListStatsBlocks; b++ ) {
			QModelIndex shape = nif->getBlockIndex( b );
			if ( !( nif->blockInherits( shape, "NiGeometry" )
				|| nif->itemName( shape ).contains(
					QStringLiteral( "TriShape" ), Qt::CaseInsensitive ) ) ) continue;
			blockListStatsShapes++;
			QModelIndex counts = shape;
			if ( !nif->getIndex( counts, "Num Vertices" ).isValid() ) {
				const int data = nif->getLink( shape, "Data" );
				if ( data >= 0 ) counts = nif->getBlockIndex( data );
			}
			if ( nif->getIndex( counts, "Num Vertices" ).isValid() )
				blockListStatsVertices += nif->get<int>( counts, "Num Vertices" );
			if ( nif->getIndex( counts, "Num Triangles" ).isValid() )
				blockListStatsTriangles += nif->get<int>( counts, "Num Triangles" );
		}
		blockListStatsDirty = false;
	}

	auto quantity = [this]( qint64 count, const QString & singular, const QString & plural ) {
		return tr( "%1 %2" ).arg( count ).arg( count == 1 ? singular : plural );
	};
	QString blockText = quantity( blockListStatsBlocks, tr( "block" ), tr( "blocks" ) );
	if ( blockListVisibleBlockCount >= 0 )
		blockText = tr( "%1/%2 %3 shown" ).arg( blockListVisibleBlockCount )
			.arg( blockListStatsBlocks )
			.arg( blockListStatsBlocks == 1 ? tr( "block" ) : tr( "blocks" ) );
	if ( blockListFooter ) {
		const int availW = list && list->viewport() ? list->viewport()->width() : blockListFooter->width();
		const QString summary = ( availW > 0 && availW < 215 )
			? tr( "%1 blk · %2 shp · %3 v · %4 t" )
				.arg( blockListVisibleBlockCount >= 0 ? QStringLiteral( "%1/%2" ).arg( blockListVisibleBlockCount ).arg( blockListStatsBlocks ) : QString::number( blockListStatsBlocks ) )
				.arg( blockListStatsShapes )
				.arg( blockListStatsVertices )
				.arg( blockListStatsTriangles )
			: QStringList{
				blockText,
				quantity( blockListStatsShapes, tr( "shape" ), tr( "shapes" ) ),
				quantity( blockListStatsVertices, tr( "vert" ), tr( "verts" ) ),
				quantity( blockListStatsTriangles, tr( "tri" ), tr( "tris" ) )
			}.join( QStringLiteral( " · " ) );
		blockListFooter->setText( summary );
		blockListFooter->setToolTip( tr( "NIF %1 · Bethesda version %2" )
			.arg( nif->getVersion() ).arg( nif->getBSVersion() ) );
	}

	if ( blockListStatsBlocks == 0 )
		list->setEmptyMessage( tr( "No blocks in this NIF" ) );
	else if ( blockListVisibleBlockCount == 0 )
		list->setEmptyMessage( tr( "No blocks match this search or filter.\nUse Filters → Reset Search and Filters." ) );
	else
		list->setEmptyMessage( QString() );
}

void NifSkope::renameBlockListIndex( const QModelIndex & index, bool notifyIfUnavailable )
{
	/* BOTH LIST MODES. This used to return unless the index came from the proxy,
	 * so in flat list mode F2 and double-click did nothing at all — silently, and
	 * on the mode a type filter switches you into automatically. The name column
	 * is not the same one in the two models either: the proxy has three columns
	 * and puts the name in 1, the flat list is NifModel's own and puts it in
	 * ValueCol.
	 */
	if ( !nif || !proxy || !index.isValid() ) return;
	const bool viaProxy = ( index.model() == proxy );
	if ( !viaProxy && index.model() != nif ) return;
	const int nameColumn = viaProxy ? 1 : NifModel::ValueCol;
	// Mouse activation is intentionally limited to the visible object-name
	// column. F2 passes notifyIfUnavailable=true and remains row-oriented.
	if ( !notifyIfUnavailable && index.column() != nameColumn ) return;
	const QModelIndex row = index.sibling( index.row(), 0 );
	QModelIndex block = nif->getBlockIndex( viaProxy ? proxy->mapTo( row ) : row );
	const bool renameable = block.isValid() && nif->blockInherits( block, "NiAVObject" )
		&& nif->getIndex( block, "Name" ).isValid();
	if ( !renameable ) {
		if ( notifyIfUnavailable )
			showTransientMessage( tr( "This block has no unique scene-object Name to rename." ), 3000 );
		return;
	}

	// Blender-style in-place editing: turn the displayed Value cell into a
	// line edit instead of opening a modal input dialog.
	if ( auto * previous = dynamic_cast<BlockListRenameEdit *>(
		list->viewport()->findChild<QLineEdit *>( QStringLiteral( "BlockListRenameEdit" ) ) ) )
		previous->cancel();

	/* VERTICALLY ONLY. scrollTo() ensures visibility on both axes, and the name
	 * sits in the right-hand column — so starting a rename yanked the whole list
	 * sideways far enough to push the block type off the left edge, which is the
	 * one thing you need to still see while renaming. The row does have to be on
	 * screen; where the list sits horizontally is where the user put it.
	 */
	const QModelIndex valueIndex = index.sibling( index.row(), nameColumn );
	QScrollBar * hbar = list->horizontalScrollBar();
	const int scrollWas = hbar ? hbar->value() : 0;
	list->scrollTo( valueIndex );
	if ( hbar )
		hbar->setValue( scrollWas );

	QRect cell = list->visualRect( valueIndex );
	if ( !cell.isValid() || cell.isEmpty() ) return;

	const int blockNumber = nif->getBlockNumber( block );
	auto * editor = new BlockListRenameEdit( list->viewport() );
	editor->setObjectName( QStringLiteral( "BlockListRenameEdit" ) );
	editor->setGeometry( cell );
	editor->setText( nif->resolveString( block, "Name" ) );
	editor->setToolTip( tr( "Enter accepts; Esc cancels." ) );
	editor->commitRename = [this, blockNumber]( const QString & name ) {
		QModelIndex currentBlock = nif ? nif->getBlockIndex( blockNumber ) : QModelIndex();
		QString error;
		int updatedReferences = 0;
		if ( !renameSceneObjectInline( nif, currentBlock, name, &error, &updatedReferences ) ) {
			QMessageBox::warning( this, tr( "Rename" ), error );
			return false;
		}
		if ( updatedReferences > 0 )
			showTransientMessage(
				tr( "Renamed node and updated %1 palette/sequence reference(s)." )
					.arg( updatedReferences ), 4000 );
		QTimer::singleShot( 0, this, [this]() { applyBlockListFilter(); } );
		return true;
	};
	editor->show();
	editor->setFocus( Qt::MouseFocusReason );
	editor->selectAll();
	// again after show(): giving a child widget focus inside a scroll area is its
	// own reason to scroll, so pinning it once before is not enough
	if ( hbar )
		hbar->setValue( scrollWas );
}

/* BLOCK-LIST DRAG-AND-DROP — Blender's Outliner, re-cast for a NIF.
 *
 * Blender's tooltip is the whole specification: "Move inside collection (Ctrl to
 * link, Shift to parent)". The one place it does not map is that Blender has two
 * separate things — a collection is organisational and never changes an object's
 * world transform, parenting is transform-level — where a NIF has only NiNode
 * children. The two collapse into one operation, so the distinction is re-cast as
 * what happens to the transform: plain drop preserves world position (nothing
 * appears to move, Blender's move-to-collection), Shift keeps the local transform
 * (the block snaps into the new parent's space), Ctrl links without unlinking, so
 * the block has two parents — a real NIF capability and the closest thing here to
 * Blender's link.
 *
 * VIEW LEVEL, NOT MODEL LEVEL. NifModel has no mimeData/dropMimeData and Qt's
 * row-move semantics do not fit blocks-plus-links: a model-level version would
 * try to move rows. The operation and every refusal live in wwReparentBlocks,
 * shared with the Collision Manager's Set Parent rather than reimplemented with a
 * second idea of what is legal.
 */

//! The drag payload's format. Private to the block list, so a block row dropped
//! on the Loaded NIFs dock is not mistaken for a file.
//! Defined in spells/collisiontools.cpp: what a Collision Manager drag carries,
//! and the conversion back to geometry. Declared rather than headered for the
//! same reason tlCommitCollisionPreview is.
extern qint32 wwCollisionShapeInDrag( QMainWindow * mw, const QMimeData * mime );
extern QString wwCollisionShapeToMesh( QMainWindow * mw, qint32 shape, qint32 node );

static const QLatin1String BlockListDragMime( "application/x-nifskope-blocklist" );

//! Last hint shown at the cursor, so a mouse move that changes nothing does not
//! rebuild the card's markup on every pixel.
static QString blockListDropHint;

/*! The card that follows the cursor during a block drag — Blender's, which
 *  carries the modifier hint and the name of what is being moved in one place.
 *
 *  NOT a QToolTip: a tooltip re-shows and fades on every reposition, which reads
 *  as shimmering, and it cannot be styled to the skin. NOT the QDrag pixmap
 *  either — that one is snapshotted at exec() and cannot change, and the hint's
 *  whole point is that it follows Ctrl and Shift while the drag is in the air.
 *  The delegate's reference-drag ghost is the same pattern for the same reason.
 */
static QPointer<QFrame> blockListDragCard;
static QLabel * blockListDragCardHint = nullptr;
static QLabel * blockListDragCardIcon = nullptr;
static QLabel * blockListDragCardName = nullptr;

/*! The card's position is driven by a TIMER, not by DragMove.
 *
 *  It was moved from the drag handler, which means it follows the cursor exactly
 *  as long as drag events keep arriving — and when they stop, for any of the
 *  several reasons a native drag loop stops sending them, the card does not
 *  simply lag: it stops dead somewhere else on screen still asserting a verdict
 *  about a row the cursor left long ago. Reported three times in three different
 *  words. QCursor::pos() is global and always current, so a tick can place it
 *  correctly whatever the event routing is doing.
 *
 *  The delegate's reference-drag ghost tracks the cursor on a timer for the same
 *  class of reason: the events you would rather use do not come.
 */
static QTimer * blockListDragTicker = nullptr;
static QElapsedTimer blockListDragHeard;
//! Where the pointer was when the card last got a verdict. A drag event only
//! arrives when the mouse MOVES, so silence on its own says nothing about
//! whether what the card says is still true — see placeBlockListDragCard.
static QPoint blockListDragCursorAtVerdict;

//! The window whose drag is in flight, and where its pointer was last seen
//! inside the list. The ticker needs both and is not a member of anything.
static QPointer<NifSkope> blockListDragOwner;
static QPoint blockListDragViewportPos;
static bool blockListDragInside = false;
//! Hover tracking for auto-expand: which row, and since when.
static qint32 blockListHoverBlock = -1;
static QElapsedTimer blockListHoverSince;
//! Branches THIS DRAG opened by hovering. A drag that merely passed over a node
//! on its way somewhere else used to leave it unfolded for good.
static QSet<qint32> blockListAutoOpened;
//! What the drag is carrying, so the hover can ask whether a node would even
//! accept it before unfolding to show the inside of somewhere it cannot go.
static QList<qint32> blockListDragBlocks;

//! Defined below, beside the rest of the drop feedback.
static void wwRepaintDragFeedback( NifTreeView * list );
//! Defined below. The ticker is the one part of a drag no harness can drive, so
//! what it decides has to be readable after the fact from a real one.
static void wwDragLog( const QString & line );

static void placeBlockListDragCard()
{
	if ( !blockListDragCard || !blockListDragCard->isVisible() )
		return;

	/* AND A STALE VERDICT IS RETRACTED — stale meaning the pointer has MOVED
	 * away from what the verdict was about, not merely that time has passed.
	 *
	 * A drag event arrives only when the mouse moves. Hold it still over a row
	 * and nothing arrives, which the elapsed time alone reads as "this hint is
	 * about somewhere the cursor has left" — so the card dropped its hint line
	 * after a quarter of a second of aiming, shrank, and got it back the instant
	 * the hand twitched. It changed shape under the pointer while it was being
	 * aimed, which is the one moment it needs to be still.
	 *
	 * A pointer that has not moved is a verdict that is exactly as true as it
	 * was when it was rendered. Both conditions together are what the comment
	 * this replaces was actually reaching for: events have stopped AND the
	 * cursor is somewhere else, which is the case where the drag loop really has
	 * gone quiet on us. What is being dragged is still true either way, so that
	 * line stays regardless.
	 */
	const bool pointerLeftTheVerdict =
		( QCursor::pos() - blockListDragCursorAtVerdict ).manhattanLength() > 2;
	if ( blockListDragCardHint && blockListDragHeard.isValid() && pointerLeftTheVerdict
		&& blockListDragHeard.elapsed() > 250 && blockListDragCardHint->isVisible() ) {
		wwDragLog( QStringLiteral( "hint retracted: %1 ms since the last verdict, "
			"pointer %2 px from where it was given" )
			.arg( blockListDragHeard.elapsed() )
			.arg( ( QCursor::pos() - blockListDragCursorAtVerdict ).manhattanLength() ) );
		blockListDragCardHint->hide();
		blockListDragCard->adjustSize();
	}

	const QSize sz = blockListDragCard->size();
	blockListDragCard->move( QCursor::pos() + QPoint( -sz.width() / 3, -sz.height() - 10 ) );
}

static void showBlockListDragCard( QWidget * owner, const QString & hint, const QIcon & icon,
	const QString & type, const QString & name )
{
	if ( !blockListDragCard ) {
		/* TRANSPARENT FOR INPUT, and that is not decoration.
		 *
		 * The card is a real top-level window travelling with the cursor during a
		 * native drag loop. Left as an ordinary window it takes part in
		 * hit-testing, so the moment it passes under the pointer the list gets a
		 * DragLeave and stops receiving DragMove — at which point the card freezes
		 * with whatever it last said, the insertion line stops updating, and a
		 * stale "Already in that position." sits there while you aim somewhere
		 * perfectly legal. Every one of those was reported separately; they are
		 * one bug.
		 */
		// OWNED by the window, so it dies with it. A window flag still makes it a
		// top-level, so the parent costs nothing and closes the leak.
		auto * card = new QFrame( owner, Qt::ToolTip | Qt::FramelessWindowHint
			| Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus );
		card->setAttribute( Qt::WA_TransparentForMouseEvents );
		card->setAttribute( Qt::WA_ShowWithoutActivating );
		card->setFocusPolicy( Qt::NoFocus );
		card->setObjectName( QStringLiteral( "BlockListDragCard" ) );
		card->setStyleSheet( QStringLiteral(
			"QFrame#BlockListDragCard { background: %1; border: 1px solid %2; border-radius: 3px; }"
			"QLabel { background: transparent; border: none; }" )
			.arg( wwSkinColor( "bgCard" ), wwSkinColor( "border" ) ) );

		auto * rows = new QVBoxLayout( card );
		rows->setContentsMargins( 7, 5, 8, 5 );
		rows->setSpacing( 2 );

		blockListDragCardHint = new QLabel( card );
		blockListDragCardHint->setStyleSheet(
			QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		rows->addWidget( blockListDragCardHint );

		auto * subject = new QHBoxLayout;
		subject->setContentsMargins( 0, 0, 0, 0 );
		subject->setSpacing( 5 );
		blockListDragCardIcon = new QLabel( card );
		blockListDragCardName = new QLabel( card );
		blockListDragCardName->setTextFormat( Qt::RichText );
		subject->addWidget( blockListDragCardIcon );
		subject->addWidget( blockListDragCardName, 1 );
		rows->addLayout( subject );

		blockListDragCard = card;
	}

	blockListDragCardHint->setText( hint );
	// the list's own icon for the block, so the card and the row it came from
	// agree about what is being carried
	const QPixmap pm = icon.isNull() ? QPixmap() : icon.pixmap( 16, 16 );
	blockListDragCardIcon->setPixmap( pm );
	blockListDragCardIcon->setVisible( !pm.isNull() );
	// type muted, name bright: the type is what it IS, the name is which one
	blockListDragCardName->setText( name.isEmpty()
		? QStringLiteral( "<span style='color:%1'><b>%2</b></span>" )
			.arg( wwSkinColor( "text" ), type.toHtmlEscaped() )
		: QStringLiteral( "<span style='color:%1'>%2</span>&nbsp;&nbsp;<span style='color:%3'><b>%4</b></span>" )
			.arg( wwSkinColor( "textMuted" ), type.toHtmlEscaped(),
				wwSkinColor( "text" ), name.toHtmlEscaped() ) );

	blockListDragCardHint->show();
	blockListDragHeard.restart();
	// what this verdict is about: the retraction above compares against it
	blockListDragCursorAtVerdict = QCursor::pos();
	blockListDragCard->adjustSize();
	/* DIRECTLY ABOVE THE POINTER. Below-right put it over the rows underneath the
	 * cursor — which, when the gesture is "aim at the gap between two of them",
	 * covers the thing being aimed at. Above and slightly left of centre keeps
	 * the pointer and the target row clear.
	 */
	blockListDragCard->show();
	blockListDragCard->raise();
	placeBlockListDragCard();
}

static void hideBlockListDragCard()
{
	if ( blockListDragCard )
		blockListDragCard->hide();
}

/*! WW_DRAG_LOG=<file>: append what every drag event resolved to.
 *
 *  Three fixes for "I cannot drop between two rows" have now been made by
 *  reading code, and the report has not moved. Nothing about a native drag can
 *  be reproduced in a harness — no synthetic event reaches the loop — so this is
 *  the same answer WW_CAMERA_LOG was to a bug that reading was not finding: have
 *  the program say what it saw, one line per event.
 */
/*! ON BY DEFAULT, beside the executable.
 *
 *  It was behind WW_DRAG_LOG=<file>, and the one run that mattered was launched
 *  by double-clicking the exe — where no shell variable can reach it — so a drag
 *  was performed and nothing at all was recorded. A diagnostic that needs the
 *  person reporting the bug to launch the program a particular way is a
 *  diagnostic that does not run. WW_DRAG_LOG still overrides the path.
 */
static QString wwDragLogPath()
{
	const QString path = wwEnvStr( "WW_DRAG_LOG" );
	return path.isEmpty()
		? QApplication::applicationDirPath() + QStringLiteral( "/ww_drag.log" ) : path;
}

static QFile * wwDragLogFile = nullptr;
static int wwDragLogLines = 0;

//! Lines one drag may write. A slow drag over a long list is hundreds of moves,
//! and past the first few dozen they all say the same thing.
static const int WwDragLogMax = 400;

static void wwDragLog( const QString & line )
{
	if ( !wwDragLogFile || wwDragLogLines >= WwDragLogMax )
		return;
	QTextStream out( wwDragLogFile );
	out << line << "\n";
	out.flush();
	wwDragLogFile->flush();		// a drag that ends in a crash still leaves its trail
	if ( ++wwDragLogLines == WwDragLogMax ) {
		out << "... truncated at " << WwDragLogMax << " lines\n";
		out.flush();
		wwDragLogFile->flush();
	}
}

/*! Start a fresh log, so the file only ever holds the most recent drag.
 *
 *  REOPENED with Truncate rather than removed. It used to QFile::remove() the
 *  path while this process still held the file open — which on Windows fails
 *  silently — so the log appended for the lifetime of the session and the
 *  comment promising it could not grow was simply false. Two drags in one run
 *  showed two drag-start banners in one file, which was on screen at the time
 *  and went unread.
 */
static void wwDragLogRestart()
{
	// WW_DRAG_LOG=off for anyone who does not want a file appearing beside the
	// executable. It is a few KB holding one drag, and it is the only window
	// there is onto a native drag, so it is on unless refused.
	if ( wwEnvStr( "WW_DRAG_LOG" ).compare( QLatin1String( "off" ),
		Qt::CaseInsensitive ) == 0 ) {
		if ( wwDragLogFile ) {
			delete wwDragLogFile;
			wwDragLogFile = nullptr;
		}
		return;
	}

	if ( wwDragLogFile ) {
		wwDragLogFile->close();
	} else {
		wwDragLogFile = new QFile( wwDragLogPath() );
	}
	wwDragLogLines = 0;
	if ( !wwDragLogFile->open( QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text ) ) {
		delete wwDragLogFile;
		wwDragLogFile = nullptr;
	}
}

//! Which transform rule the held modifiers ask for.
static WwReparentMode blockListDropMode( Qt::KeyboardModifiers mods )
{
	if ( mods & Qt::ControlModifier )
		return WwReparentMode::Link;
	if ( mods & Qt::ShiftModifier )
		return WwReparentMode::KeepLocal;
	return WwReparentMode::PreserveWorld;
}

/*! The drop actions a Block List drag OFFERS, and every target must answer with
 *  one of them.
 *
 *  Qt refuses a drop whose action is not in this mask, before any handler's
 *  verdict counts — so a target answering CopyAction while this said Move|Link
 *  got a no-drop cursor and never received a QDropEvent at all. That is what made
 *  the Collision Manager unreachable by a real mouse drag while its harness,
 *  which builds events by hand and never negotiates with exec(), passed thirty
 *  checks over it.
 *
 *  Named rather than written inline at the exec() call so a harness can assert
 *  that what a target answers is something this actually permits. Any new target
 *  wanting an action outside this mask has to widen it here.
 */
Qt::DropActions wwBlockListDragActions()
{
	return Qt::MoveAction | Qt::LinkAction | Qt::CopyAction;
}

bool NifSkope::startBlockListDrag()
{
	if ( !nif || !list || !list->selectionModel() )
		return false;

	// Column 0 only: selectedIndexes() reports every column of every selected
	// row, and selectedRows() can come back empty depending on selection
	// behaviour — the same reason wireBlockListSelection() filters this way.
	/* THE ROW'S OWN PARENT GOES WITH IT.
	 *
	 * A block that sits under several parents appears in the tree once per
	 * parent, and its block NUMBER cannot say which of those the pointer picked
	 * up — only the row can. Dragging one of them moves that one and leaves the
	 * others where they are, so the parent is read here, off the proxy row, and
	 * carried in the payload.
	 */
	QList<qint32> blocks, fromParents;
	for ( const QModelIndex & pidx : list->selectionModel()->selectedIndexes() ) {
		if ( pidx.column() != 0 )
			continue;
		QModelIndex src = ( pidx.model() == proxy ) ? proxy->mapTo( pidx ) : pidx;
		const int b = nif->getBlockNumber( src );
		if ( b < 0 || blocks.contains( b ) )
			continue;
		blocks.append( b );
		qint32 from = -1;
		if ( pidx.model() == proxy && pidx.parent().isValid() )
			from = nif->getBlockNumber( proxy->mapTo( pidx.parent() ) );
		fromParents.append( from );
	}
	if ( blocks.isEmpty() )
		return false;

	QMimeData * mime = blockListDragMimeData( blocks, fromParents );

	// No drag pixmap: the card carries the name, and a second ghost trailing the
	// cursor alongside it is the same information drawn twice.
	//
	// (the action mask this drag offers lives in wwBlockListDragActions, below)
	auto * drag = new QDrag( list );
	drag->setMimeData( mime );

	wwDragLogRestart();
	wwDragLog( QStringLiteral( "=== drag start: %1 block(s), first %2 ===" )
		.arg( blocks.size() ).arg( blocks.first() ) );
	wwLogBlockListRowGeometry();

	blockListDropHint.clear();
	blockListDragHeard.restart();
	blockListDragOwner = this;
	blockListDragInside = false;
	blockListHoverBlock = -1;
	blockListAutoOpened.clear();
	if ( !blockListDragTicker ) {
		blockListDragTicker = new QTimer( qApp );
		QObject::connect( blockListDragTicker, &QTimer::timeout, qApp, []() {
			placeBlockListDragCard();
			if ( blockListDragOwner )
				blockListDragOwner->wwBlockListDragTick();
		} );
	}
	blockListDragTicker->start( 16 );

	/* COPY IS IN THE MASK, and leaving it out is what made the Collision Manager
	 * unreachable by a real drag.
	 *
	 * Qt will not let a drop happen with an action the drag does not support. The
	 * Collision Manager answers every mesh it would take with CopyAction — the
	 * honest verdict, since a mesh dropped there becomes collision rather than
	 * moving anywhere — and with the mask at Move|Link that verdict was simply not
	 * permitted: no-drop cursor, and NO QDropEvent delivered at all. The panel's
	 * whole handler was unreachable.
	 *
	 * The harness could not see it because it builds its events by hand and never
	 * negotiates with exec(), so thirty checks passed over a path no mouse could
	 * enter. The default action is unchanged, so block-to-block drops behave
	 * exactly as before.
	 */
	drag->exec( wwBlockListDragActions(), Qt::MoveAction );

	blockListDragTicker->stop();
	blockListDragOwner = nullptr;
	blockListDragInside = false;
	blockListDragBlocks.clear();

	/* Fold back whatever the hover opened. A drop of its own re-opens where the
	 * block landed (see the deferred restore), so this only closes branches the
	 * drag passed OVER — which had been staying open for good, turning a drag
	 * across a file into a file that is now entirely unfolded.
	 */
	if ( !blockListAutoOpened.isEmpty() ) {
		wwCollapseBlockListBranches( blockListAutoOpened );
		blockListAutoOpened.clear();
	}

	// exec() blocks until the drop is over; a drag that ended outside the list
	// never reaches DragLeave, so everything the drag put on screen comes down
	// here as well.
	setBlockListDropTarget( -1 );
	list->wwDropLineY = -1;
	list->viewport()->update();
	hideBlockListDragCard();
	blockListDropHint.clear();
	return true;
}

QMimeData * NifSkope::blockListDragMimeData( const QList<qint32> & blocks,
	const QList<qint32> & fromParents ) const
{
	/* The MODEL POINTER travels with the payload. Two document windows are an
	 * ordinary thing here, and block 12 in one file is a different block in the
	 * other — without this, dragging between windows would silently re-parent by
	 * number onto whatever happened to be at that index.
	 *
	 * AND SO DOES THE PARENT THE ROW WAS DRAGGED OUT OF. A block may sit under
	 * several parents at once, so it appears in the tree several times — and the
	 * block NUMBER cannot say which of those the pointer picked up. Only the row
	 * knows, so the row's parent is carried with it: dragging one instance moves
	 * that one and leaves the others where they are.
	 */
	QByteArray payload;
	{
		QDataStream ds( &payload, QIODevice::WriteOnly );
		ds << quint64( quintptr( nif ) ) << blocks << fromParents;
	}
	auto * mime = new QMimeData;
	mime->setData( BlockListDragMime, payload );
	return mime;
}

QList<qint32> NifSkope::blockListDragPayload( const QMimeData * mime,
	QList<qint32> * fromParents ) const
{
	QList<qint32> blocks;
	if ( fromParents )
		fromParents->clear();
	if ( !nif || !mime || !mime->hasFormat( BlockListDragMime ) )
		return blocks;

	QByteArray payload = mime->data( BlockListDragMime );
	QDataStream ds( &payload, QIODevice::ReadOnly );
	quint64 fromModel = 0;
	ds >> fromModel;
	if ( fromModel != quint64( quintptr( nif ) ) )
		return blocks;		// another window's file; the numbers mean nothing here
	ds >> blocks;
	// optional: a payload written before this existed, or one a harness forged
	QList<qint32> parents;
	if ( !ds.atEnd() )
		ds >> parents;
	if ( fromParents )
		*fromParents = parents;
	return blocks;
}

/*! A collision shape dropped on the Block List, which makes it geometry again.
 *
 *  The node under the pointer is where the mesh goes, and it has to be a NiNode
 *  for the same reason re-parenting does: nothing else carries children. Lit
 *  through NifModel::dropTargetBlock, exactly as a block drag lights its target,
 *  so the two gestures look the same while they are happening.
 *
 *  Accepted even when it refuses, with the verdict in the ACTION: ignoring a
 *  drag event ends the drag over the widget and not one further move arrives.
 */
bool NifSkope::blockListCollisionDrop( QDropEvent * e, qint32 shape )
{
	const QPoint at = e->position().toPoint();
	const qint32 over = blockListBlockAt( at );
	const QModelIndex iOver = nif ? nif->getBlockIndex( over ) : QModelIndex();
	const bool legal = iOver.isValid() && nif->blockInherits( iOver, "NiNode" );

	if ( e->type() != QEvent::Drop ) {
		setBlockListDropTarget( legal ? over : -1 );
		if ( legal )
			showTransientMessage( tr( "Drop to make a mesh from this collision, under %1." )
				.arg( nif->itemName( iOver ) ), 2000 );
		e->setDropAction( legal ? Qt::CopyAction : Qt::IgnoreAction );
		e->accept();
		return true;
	}

	setBlockListDropTarget( -1 );
	if ( !legal ) {
		e->setDropAction( Qt::IgnoreAction );
		e->ignore();
		return true;
	}
	const QString trouble = wwCollisionShapeToMesh( this, shape, over );
	e->setDropAction( trouble.isEmpty() ? Qt::CopyAction : Qt::IgnoreAction );
	if ( trouble.isEmpty() )
		e->accept();
	else
		e->ignore();
	showTransientMessage( trouble.isEmpty()
			? tr( "Made a mesh from that collision, under %1." ).arg( nif->itemName( iOver ) )
			: trouble, 5000 );
	return true;
}

qint32 NifSkope::blockListBlockAt( const QPoint & viewportPos ) const
{
	if ( !nif || !list )
		return -1;
	QModelIndex idx = list->indexAt( viewportPos );
	if ( !idx.isValid() )
		return -1;
	// column 0 is the only one the proxy maps back to a block
	idx = idx.sibling( idx.row(), 0 );
	if ( idx.model() == proxy )
		idx = proxy->mapTo( idx );
	return nif->getBlockNumber( idx );
}

bool NifSkope::blockListHoverAt( const QPoint & globalPos, qint32 & block ) const
{
	block = -1;
	if ( !list || !list->viewport()->isVisible() )
		return false;
	const QPoint at = list->viewport()->mapFromGlobal( globalPos );
	if ( !list->viewport()->rect().contains( at ) )
		return false;
	block = blockListBlockAt( at );
	return true;
}

/* THE ACTIVE WINDOW IS ASKED FIRST, and it is only a tie-break.
 *
 * Which block list is under the pointer is a question about geometry, and two
 * windows' block lists are in the same place on screen only when the windows
 * overlap — where the one in front owns the pointer, and the one in front is
 * the active one. Asking the active window first and everyone else after is
 * therefore both the tie-break and the whole of the ordering that matters.
 *
 * Deliberately NOT a gate: gating on isActiveWindow() is what the single-slot
 * version did, and a window that is not active can still legitimately be the
 * one under the pointer — during a drag between two windows, or when a spell
 * runs from a menu that took the activation with it.
 */
// WW_BLOCKDND_TEST's fabricated pointer position. Nothing but that harness sets
// it; the probe reads the real cursor otherwise.
static QPoint wwHoverProbePos;
static bool wwHoverProbePosSet = false;

void NifSkope::wwSetHoverProbePos( const QPoint & globalPos, bool enabled )
{
	wwHoverProbePos = globalPos;
	wwHoverProbePosSet = enabled;
}

void NifSkope::installBlockListHoverProbe()
{
	setBlockListHoverProbe( []( qint32 & block ) {
		return NifSkope::blockListHoverResolve(
			wwHoverProbePosSet ? wwHoverProbePos : QCursor::pos(), block );
	} );
}

bool NifSkope::blockListHoverResolve( const QPoint & globalPos, qint32 & block )
{
	block = -1;
	const QList<NifSkope *> documents = NifSkope::openDocuments();
	NifSkope * active = nullptr;
	for ( NifSkope * document : documents )
		if ( document->isActiveWindow() ) {
			active = document;
			break;
		}
	if ( active && active->blockListHoverAt( globalPos, block ) )
		return true;
	for ( NifSkope * document : documents )
		if ( document != active && document->isVisible()
			&& document->blockListHoverAt( globalPos, block ) )
			return true;
	block = -1;
	return false;
}

qint32 NifSkope::blockListDropSpot( const QPoint & viewportPos, int * position, int * lineY,
	int * lineFrom, bool * unparent ) const
{
	if ( position ) *position = -1;
	if ( lineY ) *lineY = -1;
	if ( lineFrom ) *lineFrom = 0;
	if ( unparent ) *unparent = false;
	if ( !nif || !list )
		return -1;

	QModelIndex idx = list->indexAt( viewportPos );

	/* THE EMPTY SPACE BELOW THE ROWS IS THE END OF THE LIST.
	 *
	 * indexAt() answers nothing there, so a drop aimed under the last row
	 * resolved to no target and was refused — and "under the last row" is where
	 * anyone aims to put something last. It means the end of the root's children.
	 * The last row is found by walking back up from the drop point, which also
	 * gives the insertion line somewhere to sit.
	 */
	/* THE BLANK SPACE MEANS OUT, not "the end of the root's children".
	 *
	 * It used to append to the root, which is still INSIDE it — so there was no
	 * gesture anywhere for lifting a block out of its parent altogether. Outside
	 * every row means outside every parent, which is the same answer paste gives
	 * in that space. The end of a sibling list is still reachable: it is the
	 * bottom half of the last sibling's own row.
	 */
	if ( !idx.isValid() && list->model() == proxy ) {
		QModelIndex lastRow;
		for ( int y = qMin( viewportPos.y(), list->viewport()->height() - 1 ); y >= 0; y -= 2 ) {
			lastRow = list->indexAt( QPoint( viewportPos.x(), y ) );
			if ( lastRow.isValid() )
				break;
		}
		if ( unparent )
			*unparent = true;
		if ( lastRow.isValid() ) {
			const QRect lr = list->visualRect( lastRow );
			if ( lineY )
				*lineY = lr.bottom();
			if ( lineFrom )
				*lineFrom = 0;		// full width: this is not inside anything
		}
		return -1;
	}
	if ( !idx.isValid() )
		return -1;
	idx = idx.sibling( idx.row(), 0 );

	/* HIERARCHY ONLY. The flat list is the file's block order, not anyone's
	 * children, so "between these two rows" names no position in any Children
	 * array — there is nothing there to reorder. Dropping in that mode is always
	 * an onto-the-row re-parent.
	 */
	/* A THIRD of the row, top and bottom, which is Blender's split and is the
	 * difference between a gesture you can aim and one you cannot. The first
	 * version used a quarter capped at 6px — about five pixels on a normal row,
	 * so reordering was there but effectively unreachable.
	 */
	/* A ROW THAT CANNOT TAKE CHILDREN IS ALL GAP.
	 *
	 * There is nothing to drop INTO a BSTriShape, so its middle band had only one
	 * thing to say — "BSTriShape cannot take children" — and a list of meshes
	 * ended up with reorder slots only at its two ends, because every row in
	 * between spent its middle third refusing. Over such a row the whole height
	 * reorders: top half above it, bottom half below it. Only a NiNode keeps the
	 * three-band split, because only a NiNode has an inside to aim at.
	 */
	const QRect r = list->visualRect( idx );
	const qint32 hovered = nif->getBlockNumber(
		list->model() == proxy ? proxy->mapTo( idx ) : idx );
	const QModelIndex iHovered = nif->getBlockIndex( hovered );
	bool canTakeChildren = iHovered.isValid() && nif->blockInherits( iHovered, "NiNode" )
		&& nif->getIndex( iHovered, "Children" ).isValid();

	/* ...OR CAN TAKE WHAT IS BEING CARRIED, through a named field.
	 *
	 * "Can this row take children" is the wrong question while a property or a
	 * texture set is in flight: those do not live in Children, they live in
	 * `Shader Property` and `Texture Set`, and a BSTriShape holds one of each. But
	 * a mesh row answered no, so its whole height was gap, and a shader property
	 * dropped onto its shape resolved to the space BESIDE the mesh before anything
	 * asked what was being dragged. The re-parent itself has understood typed
	 * links since earlier today; it was never reached.
	 *
	 * The first block is enough: a multi-drag of mixed types is not something the
	 * payload can express, and the refusal path names anything the drop then
	 * cannot place.
	 */
	if ( !canTakeChildren && !blockListDragBlocks.isEmpty() )
		canTakeChildren = wwCanTakeTypedChild( nif, hovered, blockListDragBlocks.first() );

	const int edge = canTakeChildren ? qBound( 4, r.height() / 3, 10 ) : ( r.height() + 1 ) / 2;
	const bool above = ( viewportPos.y() - r.top() ) < edge;
	const bool below = !above && ( r.bottom() - viewportPos.y() ) < edge;
	if ( list->model() != proxy || !( above || below ) )
		return blockListBlockAt( viewportPos );

	/* THE GAP BESIDE A TOP-LEVEL ROW MEANS OUT.
	 *
	 * A root row has no parent to be inserted into, so this fell back to
	 * dropping ONTO the row — and a block already inside that root could
	 * therefore never be dragged out of it, nor above it. There is nowhere
	 * higher to go than a root, so the gap beside one means no parent at all:
	 * the block becomes a root of its own. Same answer the blank space gives,
	 * and the same one paste gives there.
	 */
	const QModelIndex parentIdx = idx.parent();
	if ( !parentIdx.isValid() ) {
		if ( unparent )
			*unparent = true;
		if ( lineY )
			*lineY = above ? r.top() : r.bottom();
		if ( lineFrom )
			*lineFrom = r.left();
		return -1;
	}
	const qint32 parentBlock = nif->getBlockNumber( proxy->mapTo( parentIdx ) );
	if ( parentBlock < 0 )
		return blockListBlockAt( viewportPos );

	/* The row's position in its parent's CHILDREN, not its proxy row. The proxy
	 * lists a node's children in link order, so the two agree today — but the
	 * array is what gets written, and reading it directly means a proxy that ever
	 * groups or filters rows cannot silently move the wrong entry.
	 */
	const qint32 rowBlock = nif->getBlockNumber( proxy->mapTo( idx ) );
	const QVector<qint32> kids = nif->getLinkArray( nif->getBlockIndex( parentBlock ), "Children" );
	const int at = int( kids.indexOf( rowBlock ) );
	if ( at < 0 )
		return blockListBlockAt( viewportPos );

	if ( position )
		*position = above ? at : at + 1;
	if ( lineY )
		*lineY = above ? r.top() : r.bottom();
	if ( lineFrom )
		*lineFrom = r.left();
	return parentBlock;
}

void NifSkope::wwBlockListDragTick()
{
	if ( !list || !nif || !blockListDragInside )
		return;

	/* AUTO-SCROLL at the edges. Without it a parent scrolled off the list is
	 * simply unreachable: you abandon the drag, scroll, and start again.
	 */
	const QRect vp = list->viewport()->rect();
	const int margin = 18;
	if ( QScrollBar * vbar = list->verticalScrollBar() ) {
		int step = 0;
		if ( blockListDragViewportPos.y() < vp.top() + margin )
			step = -qMax( 1, vbar->singleStep() );
		else if ( blockListDragViewportPos.y() > vp.bottom() - margin )
			step = qMax( 1, vbar->singleStep() );
		if ( step != 0 ) {
			const int was = vbar->value();
			vbar->setValue( was + step );
			if ( vbar->value() != was ) {
				/* The rows moved under a pointer that did not. Anything already
				 * drawn describes the old layout, so it comes off rather than
				 * pointing confidently at the wrong gap; the next DragMove — one
				 * pixel of hand movement — recomputes it.
				 */
				setBlockListDropTarget( -1 );
				list->wwDropLineY = -1;
				wwRepaintDragFeedback( list );
				blockListHoverBlock = -1;
				return;
			}
		}
	}

	/* AUTO-EXPAND. Rest over a closed branch and it opens, so a drop can reach
	 * inside something that was folded when the drag began — otherwise the only
	 * way in is to abandon the drag and expand it by hand first.
	 */
	const qint32 over = blockListBlockAt( blockListDragViewportPos );
	if ( over != blockListHoverBlock ) {
		blockListHoverBlock = over;
		blockListHoverSince.restart();
		return;
	}
	if ( over < 0 || list->model() != proxy
		|| !blockListHoverSince.isValid() || blockListHoverSince.elapsed() < 650 )
		return;

	/* ONLY WHERE THE BLOCK COULD ACTUALLY GO. Unfolding a node that would refuse
	 * the drop shows you the inside of somewhere you cannot put it — and a mesh
	 * row, which can take no children at all, would open every time the pointer
	 * crossed it. Asked of the same verdict the drop uses, so the two cannot
	 * disagree about what is allowed.
	 */
	bool welcome = false;
	for ( const qint32 carried : blockListDragBlocks ) {
		if ( wwReparentRefusal( nif, carried, over, WwReparentMode::PreserveWorld ).isEmpty() ) {
			welcome = true;
			break;
		}
	}
	if ( !welcome )
		return;

	const QModelIndex row = proxy->mapFromPrimary( nif->getBlockIndex( over ) );
	if ( row.isValid() && proxy->rowCount( row ) > 0 && !list->isExpanded( row ) ) {
		list->expand( row );
		blockListAutoOpened.insert( over );	// folded back when the drag is over
		wwRepaintDragFeedback( list );
	}
	blockListHoverSince.restart();		// one open per rest, not one per tick
}

void NifSkope::wwClearBlockListSelection()
{
	if ( list && list->selectionModel() ) {
		list->selectionModel()->clearSelection();
		list->selectionModel()->clearCurrentIndex();
	}

	// the published list, so a spell cast from a menu does not still see blocks
	setBlockListSelection( QList<qint32>() );

	/* The row COLOUR is NifModel::selHighlight, mirrored from the 3D view's
	 * object selection — not from Qt's selection at all. Clearing only the
	 * tree's left the row exactly as orange as before while the status bar
	 * underneath it read "No block selected".
	 */
	if ( nif ) {
		nif->selHighlight.clear();
		nif->selHighlightActive = -1;
	}
	if ( ogl )
		ogl->setObjectSelection( QSet<int>(), -1 );

	if ( list )
		list->viewport()->update();
	if ( tree )
		tree->viewport()->update();

	// and Block Details has nothing to show
	select( QModelIndex() );
}

QSet<qint32> NifSkope::wwOpenBlockListBranches() const
{
	QSet<qint32> open;
	if ( !nif || !list || list->model() != proxy )
		return open;	// the flat list has nothing to open

	// descends only into branches that are already open, so it costs what is on
	// screen rather than what is in the file
	std::function<void( const QModelIndex & )> walk = [&]( const QModelIndex & parent ) {
		for ( int row = 0; row < proxy->rowCount( parent ); row++ ) {
			const QModelIndex idx = proxy->index( row, 0, parent );
			if ( !list->isExpanded( idx ) )
				continue;
			const qint32 block = nif->getBlockNumber( proxy->mapTo( idx ) );
			if ( block >= 0 )
				open.insert( block );
			walk( idx );
		}
	};
	walk( QModelIndex() );
	return open;
}

void NifSkope::wwRestoreBlockListBranches( const QSet<qint32> & open, qint32 alsoOpen )
{
	if ( !nif || !list || list->model() != proxy )
		return;

	/* THE ANCESTORS OF alsoOpen COUNT AS OPEN.
	 *
	 * The walk descends only into branches it is re-opening, so it could not
	 * REACH a landed node whose ancestors were not themselves in the set — and
	 * after a hover auto-expanded a node, dropped into its child, and the
	 * auto-expand was folded back, that ancestor was exactly not in the set. The
	 * block landed correctly and was invisible, which is the failure this whole
	 * restore exists to prevent.
	 */
	QSet<qint32> reach = open;
	for ( int p = alsoOpen, guard = 256; p >= 0 && guard-- > 0; p = nif->getParent( p ) )
		reach.insert( p );

	std::function<void( const QModelIndex & )> walk = [&]( const QModelIndex & parent ) {
		for ( int row = 0; row < proxy->rowCount( parent ); row++ ) {
			const QModelIndex idx = proxy->index( row, 0, parent );
			const qint32 block = nif->getBlockNumber( proxy->mapTo( idx ) );
			if ( block < 0 || !reach.contains( block ) )
				continue;
			list->expand( idx );
			walk( idx );	// only into what is being re-opened
		}
	};
	walk( QModelIndex() );
}

void NifSkope::wwCollapseBlockListBranches( const QSet<qint32> & opened, qint32 except )
{
	if ( !nif || !list || list->model() != proxy || opened.isEmpty() )
		return;

	std::function<void( const QModelIndex & )> walk = [&]( const QModelIndex & parent ) {
		for ( int row = 0; row < proxy->rowCount( parent ); row++ ) {
			const QModelIndex idx = proxy->index( row, 0, parent );
			if ( !list->isExpanded( idx ) )
				continue;
			walk( idx );	// innermost first, so collapsing a parent cannot hide one
			const qint32 block = nif->getBlockNumber( proxy->mapTo( idx ) );
			if ( block >= 0 && block != except && opened.contains( block ) )
				list->collapse( idx );
		}
	};
	walk( QModelIndex() );
}

void NifSkope::wwLogBlockListRowGeometry( bool expandFirst )
{
	if ( !nif || !list )
		return;

	/* expandFirst is for the LIVE-DRAG SCRIPT ONLY, which needs every row on
	 * screen to aim at and runs against a fixture nobody is looking at. The
	 * drag-start dump must never pass it: expanding the tree the moment a drag
	 * begins unfolded the user's whole file under their hands, which is a logger
	 * changing the thing it is there to measure.
	 */
	if ( expandFirst ) {
		wwDragLogRestart();		// the script's dump opens the log; a drag's appends to it
		list->expandAll();
		QApplication::processEvents();
	}

	// only what is on screen: a big file has thousands of rows and this runs at
	// the start of every drag
	const QRect vp = list->viewport()->rect();
	wwDragLog( QStringLiteral( "--- rows (global screen coordinates) ---" ) );
	std::function<void( const QModelIndex & )> walk = [&]( const QModelIndex & parent ) {
		QAbstractItemModel * m = list->model();
		for ( int row = 0; row < m->rowCount( parent ); row++ ) {
			const QModelIndex idx = m->index( row, 0, parent );
			const QRect r = list->visualRect( idx );
			if ( r.isValid() && !r.isEmpty() && r.intersects( vp ) ) {
				const QPoint tl = list->viewport()->mapToGlobal( r.topLeft() );
				const QModelIndex src = ( m == proxy ) ? proxy->mapTo( idx ) : idx;
				wwDragLog( QStringLiteral( "row block %1 (%2) global %3,%4 %5x%6" )
					.arg( nif->getBlockNumber( src ) ).arg( nif->itemName( src ) )
					.arg( tl.x() ).arg( tl.y() ).arg( r.width() ).arg( r.height() ) );
			}
			// closed branches have nothing on screen to describe
			if ( list->isExpanded( idx ) )
				walk( idx );
		}
	};
	walk( QModelIndex() );

	const QPoint vtl = list->viewport()->mapToGlobal( vp.topLeft() );
	wwDragLog( QStringLiteral( "viewport global %1,%2 %3x%4" )
		.arg( vtl.x() ).arg( vtl.y() ).arg( vp.width() ).arg( vp.height() ) );
	wwDragLog( QStringLiteral( "--- end rows ---" ) );
}

void NifSkope::setBlockListDropTarget( qint32 block )
{
	if ( !nif || nif->dropTargetBlock == block )
		return;
	nif->dropTargetBlock = block;
	if ( list )
		list->viewport()->repaint();	// see wwRepaintDragFeedback
}

/*! REPAINT, not update, for anything a drag draws.
 *
 *  QDrag::exec() runs a native modal loop. A posted update() is coalesced and
 *  can sit in the queue until the drag ends, which is a drop marker that appears
 *  only after you no longer need it — the insertion line looked like it was
 *  never drawn at all. repaint() paints now, and "now" is the whole point of
 *  feedback that is meant to follow the cursor.
 */
static void wwRepaintDragFeedback( NifTreeView * list )
{
	if ( list )
		list->viewport()->repaint();
}

bool NifSkope::blockListDragEvent( QEvent * event )
{
	if ( !nif || !list || !event )
		return false;

	if ( event->type() == QEvent::DragLeave ) {
		setBlockListDropTarget( -1 );
		list->wwDropLineY = -1;
		wwRepaintDragFeedback( list );
		/* The card goes DOWN with the leave. It is only moved by DragMove, so
		 * once the pointer is off the list it would hang wherever it was left —
		 * a caption sitting still in the middle of the screen, describing a
		 * target the cursor is nowhere near. Coming back re-shows it.
		 */
		hideBlockListDragCard();
		blockListDropHint.clear();
		blockListDragInside = false;	// stop auto-scrolling something we have left
		return false;		// let the view do its own leave handling too
	}

	// QDragEnterEvent derives from QDragMoveEvent, and QDropEvent is the base of
	// both, so one cast serves all three.
	auto * e = static_cast<QDropEvent *>( event );

	/* A COLLISION SHAPE COMING THE OTHER WAY.
	 *
	 * A mesh dragged into the Collision Manager becomes collision; the same shape
	 * dragged back here becomes geometry again, under the node it is dropped on.
	 * Neither side knows the other's payload format — each reads it through one
	 * call — so a payload dropped somewhere that does not understand it is still
	 * ignored rather than half-understood.
	 */
	if ( const qint32 shape = wwCollisionShapeInDrag( this, e->mimeData() ); shape >= 0 )
		return blockListCollisionDrop( e, shape );

	QList<qint32> fromParents;
	const QList<qint32> blocks = blockListDragPayload( e->mimeData(), &fromParents );
	if ( blocks.isEmpty() )
		return false;		// not ours — a file drop still reaches the stock path

	int position = -1, lineY = -1, lineFrom = 0;
	bool unparent = false;
	const QPoint at = e->position().toPoint();
	// the ticker works from this: auto-scroll and auto-expand are both about the
	// pointer NOT moving, and a DragMove is exactly what stops arriving then
	blockListDragViewportPos = at;
	blockListDragInside = ( event->type() != QEvent::Drop );
	// from the payload, not from where the drag began, so the hover asks about
	// what is actually being carried
	blockListDragBlocks = blocks;
	const qint32 target = blockListDropSpot( at, &position, &lineY, &lineFrom, &unparent );
	const WwReparentMode mode = blockListDropMode( e->modifiers() );
	// -1 means two different things: nothing to aim at, and deliberately nowhere.
	// Only the second is a drop.
	const bool nowhere = ( target < 0 && !unparent );

	{
		const QModelIndex hit = list->indexAt( at );
		const QRect hr = hit.isValid() ? list->visualRect( hit ) : QRect();
		wwDragLog( QStringLiteral(
			"%1 at %2,%3 | row %4 rect %5..%6 | spot %7 pos %8 | payload %9 | mode %10" )
			.arg( event->type() == QEvent::Drop ? QStringLiteral( "DROP" )
				: event->type() == QEvent::DragEnter ? QStringLiteral( "ENTER" )
				: QStringLiteral( "move" ) )
			.arg( at.x() ).arg( at.y() )
			.arg( hit.isValid() ? QString::number( hit.row() ) : QStringLiteral( "-" ) )
			.arg( hr.top() ).arg( hr.bottom() )
			.arg( target ).arg( position )
			.arg( QStringLiteral( "[%1]" ).arg( blocks.size() ) )
			.arg( int( mode ) ) );
	}

	// Ask about every dragged block, so a mixed selection is described by what it
	// CAN do. The first refusal is what gets shown when none of them can.
	int legal = 0;
	QString refusal;
	for ( const qint32 block : blocks ) {
		// "nowhere to aim at" and "deliberately nowhere" are both target -1; only
		// the second is a destination, and wwReparentRefusal cannot tell them
		// apart because from its side they are the same argument
		const QString why = nowhere
			? tr( "There is nothing here to drop onto." )
			: wwReparentRefusal( nif, block, target, mode, position );
		if ( why.isEmpty() )
			legal++;
		else if ( refusal.isEmpty() )
			refusal = why;
	}

	if ( event->type() != QEvent::Drop ) {
		// a reorder shows the line and NOT the row fill: the parent is not what
		// is being pointed at, the gap is
		// a reorder OR a move-out shows the line and not the row fill: the gap is
		// what is being pointed at, not any row
		const bool reordering = ( legal > 0 && ( position >= 0 || unparent ) );
		list->wwDropLineY = reordering ? lineY : -1;
		list->wwDropLineFrom = lineFrom;
		setBlockListDropTarget( ( legal > 0 && !reordering ) ? target : -1 );
		wwRepaintDragFeedback( list );

		QString hint;
		if ( legal > 0 ) {
			const QString name = nif->resolveString( nif->getBlockIndex( target ), "Name" );
			const QString into = name.isEmpty()
				? tr( "block %1" ).arg( target )
				: QStringLiteral( "%1 [%2]" ).arg( name ).arg( target );
			// Blender's wording, with its two modifiers re-cast for a NIF
			hint = unparent
				? tr( "Move OUT — no parent, a root of its own" )
				: position >= 0
				? tr( "Reorder inside %1, at position %2" ).arg( into ).arg( position + 1 )
				: mode == WwReparentMode::Link
				? tr( "Link into %1 — keeps the old parent too" ).arg( into )
				: mode == WwReparentMode::KeepLocal
				? tr( "Move into %1, keeping the local transform" ).arg( into )
				: tr( "Move into %1 (Ctrl to link, Shift to keep the local transform)" ).arg( into );
			if ( legal < blocks.size() )
				hint += tr( " — %1 of %2" ).arg( legal ).arg( blocks.size() );
		} else {
			hint = refusal;
		}
		/* Blender's second line: the icon, the type and the name of what is being
		 * carried. Derived from the PAYLOAD rather than remembered from where the
		 * drag started, so the card always describes what is actually in flight —
		 * and so the harness, which synthesises a payload, sees the real thing.
		 * The icon is asked of the list's own model, so the card and the row it
		 * came from cannot disagree.
		 */
		const QModelIndex iFirst = nif->getBlockIndex( blocks.first() );
		const QModelIndex rowIdx = proxy->mapFromPrimary( iFirst );
		const QIcon icon = rowIdx.isValid()
			? qvariant_cast<QIcon>( proxy->data( rowIdx, Qt::DecorationRole ) ) : QIcon();
		const QString type = blocks.size() > 1
			? tr( "%1 blocks" ).arg( blocks.size() ) : nif->itemName( iFirst );
		const QString name = blocks.size() > 1
			? QString() : nif->resolveString( iFirst, "Name" );
		blockListDropHint = hint;
		showBlockListDragCard( this, hint, blocks.size() > 1 ? QIcon() : icon, type, name );

		/* ACCEPT OUR OWN PAYLOAD ALWAYS — even where the drop would do nothing.
		 *
		 * Ignoring a DragEnter ENDS THE DRAG over this widget: not one DragMove
		 * follows it. And a drag always begins on the row being dragged, whose
		 * two neighbouring gaps are precisely the positions that refuse as
		 * no-ops — so the first event was a refusal, the refusal killed the
		 * stream, and the gesture was dead before it began. Every "I cannot drop
		 * between two rows" report was this, and it survived four fixes because
		 * no harness can enter a native drag loop to see it.
		 *
		 * The ACTION is what says "not here": IgnoreAction gives the OS
		 * no-drop cursor while the event stays accepted, so moves keep arriving
		 * and the next position gets its own answer. The drop itself is where a
		 * refusal actually refuses.
		 */
		e->setDropAction( legal == 0 ? Qt::IgnoreAction
			: mode == WwReparentMode::Link ? Qt::LinkAction : Qt::MoveAction );
		e->accept();
		return true;
	}

	setBlockListDropTarget( -1 );
	list->wwDropLineY = -1;
	list->viewport()->update();
	hideBlockListDragCard();
	blockListDropHint.clear();

	/* Captured BEFORE the write: the proxy rebuilds on a link change and takes the
	 * whole tree's expansion with it, so a block dropped into a node ended up
	 * behind a branch that shut the moment it landed.
	 *
	 * MINUS what this drag opened by hovering. Those were not open when the drag
	 * began and the user never asked for them; re-opening them would make the
	 * hover-expand permanent by another route.
	 */
	const QSet<qint32> openWas = wwOpenBlockListBranches() - blockListAutoOpened;
	const QSet<qint32> autoOpened = blockListAutoOpened;

	QStringList refusals;
	const int moved = nowhere ? 0
		: wwReparentBlocks( nif, blocks, target, mode, &refusals, position, fromParents );
	wwDragLog( QStringLiteral( "  -> moved %1, refusals: %2" ).arg( moved )
		.arg( refusals.isEmpty() ? QStringLiteral( "none" ) : refusals.join( QStringLiteral( " / " ) ) ) );
	e->setDropAction( moved > 0
		? ( mode == WwReparentMode::Link ? Qt::LinkAction : Qt::MoveAction )
		: Qt::IgnoreAction );
	if ( moved > 0 )
		e->accept();
	else
		e->ignore();

	{
		if ( moved == 0 ) {
			showTransientMessage( refusals.value( 0, tr( "Nothing was moved." ) ), 5000 );
		} else {
			/* The unparent message carries no %1 — there is no block it went into
			 * — so it must not be arg()'d. QString::arg on a string with no
			 * placeholder warns and returns it unchanged, which is a warning per
			 * drop for a message that was already correct.
			 */
			const QString what = unparent
				? tr( "Moved %n block(s) out — no parent now.", nullptr, moved )
				: ( position >= 0
					? tr( "Reordered %n block(s) inside block %1.", nullptr, moved )
					: mode == WwReparentMode::Link
					? tr( "Linked %n block(s) to block %1, keeping the old parent.", nullptr, moved )
					: mode == WwReparentMode::KeepLocal
					? tr( "Moved %n block(s) into block %1, keeping the local transform.", nullptr, moved )
					: tr( "Moved %n block(s) into block %1.", nullptr, moved ) ).arg( target );
			showTransientMessage( what
				+ ( refusals.isEmpty() ? QString() : QStringLiteral( "  " ) + refusals.first() ), 5000 );
		}
	}

	/* Deferred, because the proxy relays itself out after the link change and
	 * anything done to the view before that is thrown away. Re-open what was
	 * open, plus the node just dropped into — landing somewhere you cannot see
	 * is indistinguishable from not landing — then re-apply the search filter,
	 * since the moved rows are at new depths.
	 */
	if ( moved > 0 ) {
		const qint32 landed = target;
		QTimer::singleShot( 0, this, [this, openWas, autoOpened, landed]() {
			// close what the hover opened BEFORE re-opening what the user had
			// open, so a branch the drag merely passed over does not survive it
			wwCollapseBlockListBranches( autoOpened, landed );
			wwRestoreBlockListBranches( openWas, landed );
			applyBlockListFilter();
		} );
	}
	return true;
}

/* lane PERFLOAD1 P4: swapModels was a toggle keyed on the details tree. With no block selected the tree sits on the
 * empty model (the blank-panel rule below), so the toggle read "already parked" at the next load and ATTACHED the block
 * list proxy and the tree to the document being built: every inserted block signalled the views. 11-10 flight: the
 * reopen's weld write took 218 s against 1.2 s at launch (301 s vs 58 s in all). Now loading parks, completing
 * attaches. Red WW_LOAD_PARK_RED=1: the old toggle. */
static bool wwLoadParkRed()
{
	WW_SWITCH_STATIC( bool, red, !wwSwitchEcho( "views parked while a file loads", wwEnv( "WW_LOAD_PARK_RED" ) != "1" ) );
	return red;
}

void NifSkope::swapModels( bool park )
{
	// Swap out the models with empty versions while loading the file
	// This is so that the views do not update while loading the file
	/* LIKE FOR LIKE, and the columns released across it.
	 *
	 * The block list is on the PROXY in hierarchy mode and on the NifModel itself
	 * in list mode — 3 columns against 12. Swapping unconditionally to the proxy
	 * therefore changed the column count under the header on every load in list
	 * mode, and left the list showing the HIERARCHY afterwards until something
	 * happened to call setListMode() again. Both are fixed by swapping to the
	 * empty model of the same shape.
	 *
	 * The release/apply pair around it is the header's running total: see
	 * wwReleaseBlockListColumns. A model change hands hidden sections their
	 * widths back without adding them to `length`, whatever the column count is
	 * doing.
	 */
	const bool listMode = ( list->model() == nif || list->model() == nifEmpty );
	const bool toggle = ( tree->model() == nif );
	if ( park && !toggle ) {
		std::fprintf( stderr, "load: views parked%s (the details panel was on the empty model: the old toggle %s them)\n",
			wwLoadParkRed() ? " NOT" : "", wwLoadParkRed() ? "ATTACHES" : "would have attached" );
		std::fflush( stderr );
	}
	wwReleaseBlockListColumns();
	if ( wwLoadParkRed() ? toggle : park ) {
		list->setModel( listMode ? static_cast<QAbstractItemModel *>( nifEmpty )
			: static_cast<QAbstractItemModel *>( proxyEmpty ) );
		tree->setModel( nifEmpty );
		header->setModel( nifEmpty );
		kfmtree->setModel( kfmEmpty );
	} else {
		list->setModel( listMode ? static_cast<QAbstractItemModel *>( nif )
			: static_cast<QAbstractItemModel *>( proxy ) );
		tree->setModel( nif );
		header->setModel( nif );
		kfmtree->setModel( kfm );
	}
	wwApplyBlockListColumns();
	// setModel() on the block list created a new selection model; re-wire.
	wireBlockListSelection();
	QTimer::singleShot( 0, this, [this]() { applyBlockListFilter(); } );
}

/* lane PERFLOAD1 P6: the live far LOD rebuild (cellview.cpp liveFar) cuts and appends thousands of blocks in the shown
 * document while its views are attached: the 11-10 flight's "far LOD rebuilt in place in 32945 ms". Parked like a
 * load; only views that showed this document are parked, and only those are attached again. Red WW_LOAD_PARK_RED=1. */
bool NifSkope::wwParkViews( bool park )
{
	static QSet<NifSkope *> parked;
	if ( wwLoadParkRed() )
		return false;
	if ( park ) {
		if ( parked.contains( this ) || !( list->model() == nif || list->model() == proxy ) )
			return false;
		parked.insert( this );
		swapModels( true );
		return true;
	}
	if ( !parked.remove( this ) )
		return false;
	swapModels( false );
	return true;
}

static bool wwParkViewsOf( NifModel * m, bool park )
{
	for ( NifSkope * w : NifSkope::openDocuments() )
		if ( w && w->getNifModel() == m )
			return w->wwParkViews( park );
	return false;
}
static const bool wwParkViewsSet = ( wwParkViewsFn = wwParkViewsOf, true );

void NifSkope::updateSettings()
{
	QSettings settings;

	settings.beginGroup( "Settings" );

	cfg.locale = settings.value( "Locale", "en" ).toLocale();
	cfg.suppressSaveConfirm = settings.value( "UI/Suppress Save Confirmation", false ).toBool();

	settings.endGroup();
}

SettingsDialog * NifSkope::getOptions()
{
	return options;
}



/*! True when this process is a WW harness or batch run rather than a person.
 *
 *  ONE predicate for every headless entry, and deliberately the SAME test
 *  saveUi() has made since 2026-07-27: any environment variable whose name
 *  starts with WW_.  Every headless route this application has is selected by
 *  exactly such a variable -- WW_RENDER_SHOT and its WW_RENDER_* switches,
 *  WW_LOD_CHANNEL, WW_IMPOSTOR_BAKE, WW_FIRSTFRAME_TEST and the WW_*_TEST
 *  harnesses -- so a new switch is covered the day it is written and there is
 *  no second list to keep in step.  `-no-gui` is answered too for completeness,
 *  although that path selects a QCoreApplication in main.cpp and never builds a
 *  window at all.
 *
 *  Cached: the environment and the command line do not change under us, and
 *  this is asked on a close path that must not walk the environment per window.
 */
bool NifSkope::wwHeadlessRun()
{
	static const bool headless = []() {
		const QStringList envKeys = QProcessEnvironment::systemEnvironment().keys();
		for ( const QString & key : envKeys ) {
			if ( key.startsWith( QLatin1String( "WW_" ) ) )
				return true;
		}
		return QCoreApplication::arguments().contains( QLatin1String( "-no-gui" ) );
	}();
	return headless;
}

/* lane FLYFIX1 (bungo 10-23): test windows open BEHIND his windows, never activated, so a lane's run never covers
 * or takes the keys from what he is doing; he can still click it on the taskbar. WW_WINDOW_VISIBLE=1 skips this. */
void NifSkope::wwHeadlessWindowBehind( QWidget * w )
{
#ifdef WIN32
	if ( w && w->isWindow() && wwHeadlessRun() && wwEnvInt( "WW_WINDOW_VISIBLE" ) != 1 )
		SetWindowPos( HWND( w->winId() ), HWND_BOTTOM, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER );
#else
	(void) w;
#endif
}

QString NifSkope::wwWindowZLine( const QWindow * w )
{
#ifdef WIN32
	if ( !w || !w->handle() )
		return QStringLiteral( " z=none" );
	const HWND me = HWND( w->winId() );
	RECT mine, r, both;
	GetWindowRect( me, &mine );
	int above = 0, overlap = 0, below = 0;
	for ( HWND h = GetWindow( me, GW_HWNDPREV ); h; h = GetWindow( h, GW_HWNDPREV ) ) {
		if ( !IsWindowVisible( h ) || IsIconic( h ) )
			continue;
		above++;
		if ( GetWindowRect( h, &r ) && IntersectRect( &both, &mine, &r ) )
			overlap++;
	}
	for ( HWND h = GetWindow( me, GW_HWNDNEXT ); h; h = GetWindow( h, GW_HWNDNEXT ) )
		if ( IsWindowVisible( h ) && !IsIconic( h ) )
			below++;
	return QStringLiteral( " zabove=%1 zabove_overlap=%2 zbelow=%3 foreground=%4" ).arg( above ).arg( overlap )
		.arg( below ).arg( GetForegroundWindow() == me ? 1 : 0 );
#else
	(void) w;
	return QString();
#endif
}


void NifSkope::closeEvent( QCloseEvent * e )
{
	if ( closingWorkspaceGroup ) {
		e->accept();
		return;
	}

	/* HEADLESS RUNS DISCARD; THEY NEVER ASK (2026-09-09).
	 *
	 * `qApp->quit()` is not a bare exit(0) any more.  QCoreApplicationPrivate::quit()
	 * is virtual (Qt 6.11 QtCore/private/qcoreapplication_p.h:105) and
	 * QGuiApplicationPrivate overrides it (QtGui/private/qguiapplication_p.h:83) to
	 * CLOSE EVERY TOP-LEVEL WINDOW before the event loop exits.  So every WW_* hook
	 * that ends in qApp->quit() -- the render shot, the impostor card bake, every
	 * WW_*_TEST harness -- arrives HERE, asks saveConfirm(), and raises a modal
	 * question that nobody is there to answer.  The run then hangs until its own
	 * `timeout` kills it, and writes no picture.  Reported by bungo 2026-09-09,
	 * "agents keep always hanging on save confirmation", with the Save Confirmation
	 * box on TreeMapleForest3 -- the bake writes LOD1/LOD2 Size and the `_L*` shape
	 * flags into the loaded model (src/nifskope_ui.cpp, IMPOSTOR CARD BAKER), which
	 * is what made that document modified.
	 *
	 * A headless run has no user whose work could be lost.  Its document is scratch:
	 * the bake writes its own PNGs and .txt, a render writes its own framebuffer,
	 * and neither has anything to do with the file on disk.  So the honest answer to
	 * every one of those questions is No, and it is given here as STATE rather than
	 * as a branch -- one guard, and the whole close path below then takes the
	 * discard answer by itself: this window's saveConfirm(), every group member's,
	 * and the "unsaved and not on disk anywhere" background-document question.
	 * Nothing on the interactive path is touched: with no WW_ variable set this
	 * block does not run, and a real edit still prompts exactly as it did.
	 *
	 * The ~40 harnesses that call undoStack->setClean() by hand to dodge this
	 * dialog, and the two that keep a timer clicking "No" on it, no longer need to;
	 * they are left alone because doing nothing is still correct for them.
	 */
	if ( wwHeadlessRun() ) {
		/* WHAT WAS DISCARDED IS WRITTEN DOWN.
		 *
		 * The dialog this replaces left a trace on the screen; a discard leaves
		 * none, and "the harness did not hang" passes equally well on a run whose
		 * document was never dirty -- so it cannot tell a working guard from a
		 * case that never reached one.  Every document actually decided for is
		 * therefore named in release/ww_headless_close.log, and a run with nothing
		 * to discard writes no file at all.  That pair is what a harness can fail
		 * on in both directions.
		 *
		 * Collected BEFORE anything is cleared, or the answer is always "nothing".
		 */
		QStringList discarded;
		auto dirty = []( const NifModel * model, bool windowFlag ) {
			return windowFlag || ( model && model->undoStack && !model->undoStack->isClean() );
		};
		auto takeWindow = [&discarded, &dirty]( NifSkope * document ) {
			if ( !document )
				return;
			if ( dirty( document->nif, document->isWindowModified() ) )
				discarded << ( document->nif
					? document->nif->getFileInfo().completeBaseName() : QString() );
			document->cfg.suppressSaveConfirm = true;
			if ( document->nif && document->nif->undoStack )
				document->nif->undoStack->setClean();
			document->setWindowModified( false );
		};
		takeWindow( this );
		for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
			takeWindow( document );
		for ( BackgroundNifDocument * document : std::as_const( sessionBackgroundDocuments ) ) {
			if ( !document )
				continue;
			if ( document->isModified() )
				discarded << document->displayName();
			document->unsavedInMemory = false;
			if ( document->nif && document->nif->undoStack )
				document->nif->undoStack->setClean();
		}
		if ( !discarded.isEmpty() ) {
			qInfo().noquote() << "headless close: discarded unsaved changes to"
				<< discarded.join( QStringLiteral( ", " ) );
			/* A FILE, not only qInfo(): NifSkope links as a Windows GUI subsystem
			 * binary, so a harness that pipes it cannot count on the message
			 * arriving.  Same home and same append discipline as WW_GRID_PROBE. */
			QFile probe( QApplication::applicationDirPath()
				+ QStringLiteral( "/ww_headless_close.log" ) );
			if ( probe.open( QIODevice::Append | QIODevice::Text ) ) {
				for ( const QString & name : std::as_const( discarded ) )
					QTextStream( &probe ) << "discarded " << name << "\n";
			}
		}
	}

	// uiRestored, not just visibility: a promoted background window is visible
	// but never ran restoreUi(), so saving here would write its unrestored
	// default layout over the user's.
	if ( uiRestored && ( !backgroundWorkspaceDocument || isVisible() ) ) saveUi();
	if ( !saveConfirm() ) {
		e->ignore();
		return;
	}

	// A visible document is the one user-facing window for its loaded-NIF
	// workspace. Closing it closes every invisible model container in the same
	// group instead of promoting one of those containers into another window.
	if ( isVisible() ) {
		NifSkope * group = workspaceRoot ? workspaceRoot : this;
		QList<NifSkope *> members;
		for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
			if ( !document || document == this ) continue;
			NifSkope * documentGroup = document->workspaceRoot
				? document->workspaceRoot : document;
			if ( documentGroup == group ) members << document;
		}
		// Confirm every potentially edited member before closing any of them, so
		// Cancel leaves the complete workspace intact.
		for ( NifSkope * document : std::as_const( members ) ) {
			if ( !document->saveConfirm() ) {
				e->ignore();
				return;
			}
		}
		/* DATA-ONLY MEMBERS CAN HOLD UNSAVED EDITS NOW, so each one is asked
		 * about before anything is deleted.
		 *
		 * The old comment here said they "can never hold unsaved edits" and
		 * deleted them outright, which was true while they were only ever loaded
		 * copies of files on disk. It stopped being true the moment a document
		 * could be generated into the list — a faceBones NIF made from a donor
		 * exists nowhere else, and closing the workspace threw it away without a
		 * word.
		 *
		 * Asked one at a time, and Cancel on ANY of them abandons the close with
		 * the whole workspace intact — the same rule the window members above
		 * follow.
		 */
		const QList<BackgroundNifDocument *> backgroundMembers = sessionBackgroundDocuments;
		QList<BackgroundNifDocument *> owned;
		for ( BackgroundNifDocument * document : backgroundMembers )
			if ( document && ( !document->workspaceRoot || document->workspaceRoot == group ) )
				owned << document;
		for ( BackgroundNifDocument * document : std::as_const( owned ) ) {
			if ( !document->isModified() )
				continue;
			const QMessageBox::StandardButton answer = QMessageBox::question( this,
				tr( "Unsaved NIF" ),
				tr( "%1 has unsaved changes and is not on disk anywhere.\n\nSave it before closing?" )
					.arg( document->displayName() ),
				QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
				QMessageBox::Save );
			if ( answer == QMessageBox::Cancel ) {
				e->ignore();
				return;
			}
			if ( answer == QMessageBox::Save && !saveBackgroundDocumentAs( document ) ) {
				// a cancelled Save As is a cancelled close, not a silent discard
				e->ignore();
				return;
			}
		}
		// Only after every Save/Discard/Cancel question has succeeded may member
		// closes bypass their own group walk. Setting this earlier poisoned the
		// surviving windows when a later background-row prompt was cancelled.
		for ( NifSkope * document : std::as_const( members ) )
			document->closingWorkspaceGroup = true;
		for ( NifSkope * document : std::as_const( members ) )
			document->close();
		// iterate a copy: each destructor detaches itself from the session list
		for ( BackgroundNifDocument * document : std::as_const( owned ) )
			delete document;
	}
	e->accept();
}


void NifSkope::castSpell( const QString & id, const QModelIndex & index )
{
	if ( book ) {
		SpellPtr spell = SpellBook::lookup( id );
		if ( spell )
			book->cast( nif, index, spell );
	}
}

void NifSkope::select( const QModelIndex & index )
{
	if ( selecting )
		return;

	QModelIndex idx = index;

	if ( idx.model() == proxy )
		idx = proxy->mapTo( index );

	if ( idx.isValid() && idx.model() != nif )
		return;

	QModelIndex prevIdx = currentIdx;
	currentIdx = idx;
	cellMeshMaterialize( nif, idx );	// lane SPEED1: a cell's welded shape gets its rows when it is looked at

	// TEMP DIAGNOSTIC (WW_PERF_TEST): stage timing for the slow click-select
	QElapsedTimer perfT;
	const bool perfOn = wwEnvIsSet( "WW_PERF_TEST" );
	if ( perfOn )
		perfT.start();
	auto perfMark = [&perfT, perfOn]( const char * what ) {
		if ( !perfOn )
			return;
		QFile f( QApplication::applicationDirPath() + "/ww_perf_test.log" );
		if ( f.open( QIODevice::Append | QIODevice::Text ) )
			QTextStream( &f ) << "    [select/" << what << ": " << perfT.restart() << " ms]\n";
	};

	// The persistent menubar SpellBook must follow the same normalized NIF
	// index as the views. Context menus create a fresh SpellBook at the clicked
	// index, but without this update the top Spells menu remains at its initial
	// invalid index and hides selection-specific pages such as Rigging.
	if ( book )
		book->sltIndex( currentIdx );
	perfMark( "book sltIndex" );

	selecting = true;

	// Push to index stack only if there is a sender
	//	Must also come AFTER selecting=true
	//	Both of these things prevent infinite recursion
	if ( sender() && !currentIdx.parent().isValid() ) {
		// Skips index selection in Block Details
		// NOTE: QUndoStack::push() calls the redo() command which calls NifSkope::select()
		//	therefore infinite recursion is possible.
		indexStack->push( new SelectIndexCommand( this, currentIdx, prevIdx ) );
	}

	// TEST: Cast sender to GLView
	//auto s = qobject_cast<GLView *>(sender());
	//if ( s )
	//	qDebug() << sender()->objectName();

	if ( sender() != ogl ) {
		ogl->setCurrentIndex( idx );
	}
	perfMark( "ogl setCurrentIndex" );

	if ( timeline && sender() != timeline )
		timeline->setCurrentIndex( idx );
	if ( animws && sender() != animws )
		animws->setCurrentIndex( idx );	// (lane HKXEDIT2) viewport -> the dope sheet's bone row
	perfMark( "timeline setCurrentIndex" );

	// selecting a block from the tree/list/timeline updates the object-mode
	// selection (outline + block-list highlight); viewport clicks handle this
	// themselves. This is the reliable single-block colouring path (the block
	// list's own handler additionally captures multi-selection). Wrapped in
	// updatingObjFromList so the mirror doesn't re-scroll/jump the list.
	if ( ogl && sender() != ogl && idx.isValid() ) {
		int av = nif->getBlockNumber( idx );
		while ( av >= 0 && !nif->blockInherits( nif->getBlockIndex( av ), "NiAVObject" ) )
			av = nif->getParent( av );
		updatingObjFromList = true;
		ogl->syncObjectSelection( av );
		updatingObjFromList = false;
	}
	perfMark( "syncObjectSelection" );

	// Selecting a key on the timeline unfolds it in Block Details
	if ( sender() == timeline && idx.isValid() && idx.parent().isValid() ) {
		QModelIndex p = idx.parent();
		while ( p.isValid() ) {
			tree->expand( p.sibling( p.row(), 0 ) );
			p = p.parent();
		}
		// Unroll the key itself, and only that one: fold its sibling keys
		QModelIndex keyRow = idx.sibling( idx.row(), 0 );
		QModelIndex iKeys = idx.parent();
		if ( nif->rowCount( keyRow ) > 0 ) {
			for ( int r = 0; r < nif->rowCount( iKeys ); r++ ) {
				QModelIndex sib = nif->getIndex( iKeys, r );
				if ( sib.isValid() && sib.row() != keyRow.row() )
					tree->collapse( sib.sibling( sib.row(), 0 ) );
			}
			tree->expand( keyRow );
		}
		tree->scrollTo( idx );
	}

	// Sequences and object palettes open with their main array unfolded
	if ( idx.isValid() && !idx.parent().isValid() ) {
		const char * arrayName = nullptr;
		if ( nif->blockInherits( idx, "NiControllerSequence" ) )
			arrayName = "Controlled Blocks";
		else if ( nif->blockInherits( idx, "NiDefaultAVObjectPalette" ) )
			arrayName = "Objs";

		if ( arrayName ) {
			QModelIndex iArr = nif->getIndex( idx, arrayName );
			if ( iArr.isValid() ) {
				tree->expand( idx.sibling( idx.row(), 0 ) );
				tree->expand( iArr.sibling( iArr.row(), 0 ) );
				for ( int r = 0; r < nif->rowCount( iArr ); r++ )
					tree->expand( nif->getIndex( iArr, r ) );
			}
		}
	}

	// The left editor mode is a user choice. Selection keeps the hidden pages in
	// sync, but never yanks the user out of NIF Browser or Header mode.

	if ( sender() != list ) {
		if ( list->model() == proxy ) {
			QModelIndex idxProxy = proxy->mapFrom( nif->getBlockIndex( idx ), list->currentIndex() );

			// Fix for NiDefaultAVObjectPalette (et al.) bug
			//	mapFrom() stops at the first result for the given block number,
			//	thus when clicking in the viewport, the actual NiTriShape is not selected
			//	but the reference to it in NiDefaultAVObjectPalette or other non-NiAVObjects.

			// The true parent of the NIF block
			QModelIndex blockParent = nif->index( nif->getParent( idx ) + 1, 0 );
			QModelIndex blockParentProxy = proxy->mapFrom( blockParent, list->currentIndex() );
			QString blockParentString = blockParentProxy.data( Qt::DisplayRole ).toString();

			// The parent string for the proxy result (possibly incorrect)
			QString proxyIdxParentString = idxProxy.parent().data( Qt::DisplayRole ).toString();

			// Determine if proxy result is incorrect
			if ( proxyIdxParentString != blockParentString ) {
				// Find ALL QModelIndex which match the display string
				for ( const QModelIndex & i : list->model()->match( list->model()->index( 0, 0 ), Qt::DisplayRole, idxProxy.data( Qt::DisplayRole ),
					100, Qt::MatchRecursive ) )
				{
					// Skip if child of NiDefaultAVObjectPalette, et al.
					if ( i.parent().data( Qt::DisplayRole ).toString() != blockParentString )
						continue;

					list->setCurrentIndex( i );
				}
			} else {
				// Proxy parent is already an ancestor of NiAVObject
				list->setCurrentIndex( idxProxy );
			}

		} else if ( list->model() == nif ) {
			list->setCurrentIndex( nif->getTopIndex( idx ) );
		}
	}
	perfMark( "list mapping/setCurrentIndex" );

	/* NOTHING SELECTED MEANS NOTHING TO SHOW.
	 *
	 * A QTreeView reads an invalid root index as "show the whole model", so with
	 * no block selected Block Details listed the ENTIRE file — every block at
	 * once, which is exactly what a root index of nothing literally asks for and
	 * nothing like what it means. Swapped to the empty model instead, the same
	 * one swapModels() parks the views on while a file loads; selecting anything
	 * swaps it straight back below.
	 */
	const bool hasDetailsBlock = idx.isValid() && nif->getBlockNumber( idx ) >= 0;
	if ( sender() != tree && !hasDetailsBlock ) {
		if ( tree->model() != nifEmpty ) {
			wwCaptureDetailsState();
			tree->setModel( nifEmpty );
		}
		/* The empty document still carries a header and a footer, so the panel
		 * read as a small file rather than as nothing. Hidden through the DETAILS
		 * FILTER with an empty keep-set, not setRowHidden: every hiding
		 * re-derivation (doItemsLayout, resets, the expansion hook) rewrites row
		 * visibility from isRowHidden(), which un-hid them again on the next
		 * layout — measured, two rows still visible.
		 */
		/* THE EXPLICIT HIDE IS WHAT DOES IT. Measured both ways: with only the
		 * details filter both rows stayed visible, because refreshRowHiding()
		 * returns early on an invalid root index — which is exactly what showing
		 * a whole model means — so nothing ever applied it.
		 *
		 * The filter is set anyway so that any future re-derivation AGREES these
		 * rows are hidden instead of undoing them; on its own it is not what
		 * clears the panel today, and saying otherwise was the first version of
		 * this comment.
		 */
		tree->setDetailsFilter( true, QSet<const void *>() );
		wwBlankDetailsFilter = true;
		for ( int row = 0; row < nifEmpty->rowCount( QModelIndex() ); row++ )
			tree->setRowHidden( row, QModelIndex(), true );
		tree->setEmptyMessage( tr( "Select a block in the Block List to inspect its fields." ) );
		perfMark( "tree cleared" );
	} else if ( sender() != tree ) {
		tree->setEmptyMessage( QString() );
		const bool modelChanged = ( tree->model() != nif );
		if ( modelChanged )
			tree->setModel( nif );
		/* LIFT THE BLANK-PANEL FILTER WHETHER OR NOT THE MODEL CHANGED.
		 *
		 * The empty-selection branch above blanks the panel by handing the view a
		 * filter with an EMPTY keep set, which hides every row there is. Clearing
		 * it only when the model changed assumed the two always move together,
		 * and they do not: swapModels() puts the tree back on `nif` during a load
		 * without knowing a filter was left on it. So an untouched window that
		 * had no selection, then got a document, came up with the filter still
		 * armed — and clicking a block showed its 37 rows with 0 of them visible,
		 * which is a Block Details panel that looks broken rather than empty.
		 *
		 * Tracked by its own flag rather than by clearing unconditionally: the
		 * search box and the pinned-only toggle set the same filter for their own
		 * reasons, and selecting a block must not wipe those.
		 */
		if ( modelChanged || wwBlankDetailsFilter ) {
			wwBlankDetailsFilter = false;
			// lift the blank-panel filter, then let the search box put back
			// whatever it actually asks for
			tree->setDetailsFilter( false, QSet<const void *>() );
			applyBlockDetailsFilter();
		}
		if ( leftColumnIs( LeftBlocks ) ) {
			QModelIndex root = nif->getTopIndex( idx );

			const bool rootChanged = ( tree->rootIndex() != root );
			// sticky per-type view state: remember the block we're leaving,
			// and prefer the remembered layout over the type auto-expand
			const bool hasSticky = rootChanged && wwHasDetailsState( root );
			if ( rootChanged ) {
				wwCaptureDetailsState();
				tree->setRootIndex( root );
			} else
				tree->refreshRowHiding();	// same block: recover a stranded hiding pass

			if ( hasSticky )
				tree->doAutoExpanding = false;
			tree->setCurrentIndex( idx.sibling( idx.row(), 0 ) );
			if ( hasSticky ) {
				tree->doAutoExpanding = true;
				wwRestoreDetailsState( root );
			}

			// diff-vs-reference follows whatever block is shown
			if ( rootChanged && nif->diffRefBlock >= 0 )
				updateDiffHighlight();

			// pinned stars are per block type, so they must be re-resolved
			// against this block's items on every switch
			if ( rootChanged ) {
				wwUpdatePinnedItems();
				if ( wwPinnedOnly )
					applyBlockDetailsFilter();
			}

			// Expand BSShaderTextureSet by default
			//if ( root.child( 1, 0 ).data().toString() == "Textures" )
			//	tree->expandAll();

		} else {
			if ( tree->rootIndex() != QModelIndex() )
				tree->setRootIndex( QModelIndex() );

			tree->setCurrentIndex( idx.sibling( idx.row(), 0 ) );
		}
	}
	perfMark( "tree root/current" );

	selecting = false;
	emit currentNifIndexChanged( currentIdx );
	perfMark( "emit currentNifIndexChanged" );
}

/* THE HEADER'S TOTAL IS A RUNNING SUM, AND A MODEL CHANGE DESYNCS IT.
 *
 * QHeaderView keeps `length` as the total of its sections, maintained by deltas
 * rather than re-derived. Hiding a section subtracts its width and remembers it;
 * changing the model gives every remembered width back — WITHOUT adding it to
 * `length`. Hide those sections again and each width comes off a second time, so
 * `length` ends up smaller than the sections it is supposed to total. With 12
 * columns and 9 of them hidden it went NEGATIVE.
 *
 * `QHeaderView::visualIndexAt` returns -1 for any position past `length`, so
 * every point in the view belonged to no column, `indexAt` answered an invalid
 * index everywhere, and nothing in the flat Block List could be clicked, dropped
 * on or right-clicked. It was filed as "inserted blocks are not addressable"
 * because a new block is the row anyone tests — but no row was addressable,
 * including the ones that had been there since the file opened.
 *
 * So: release the columns before the model changes, apply them after. With
 * nothing hidden at the moment of the change there is nothing to hand back and
 * the total stays honest. The other half of this is in saveUi/restoreUi, where
 * each mode now keeps its own header blob — restoring one saved against 3
 * columns onto a 12-column header desyncs it the same way.
 */
void NifSkope::wwReleaseBlockListColumns()
{
	QHeaderView * head = list->header();
	for ( int c = 0; c < head->count(); c++ )
		head->setSectionHidden( c, false );
}

void NifSkope::wwApplyBlockListColumns()
{
	// The proxy has three columns and shows all of them (nifproxymodel.h).
	if ( list->model() != nif && list->model() != nifEmpty )
		return;
	for ( const int c : { NifModel::TypeCol, NifModel::ArgCol, NifModel::Arr1Col,
		NifModel::Arr2Col, NifModel::CondCol, NifModel::Ver1Col, NifModel::Ver2Col,
		NifModel::VerCondCol, NifModel::WwRefCol } )
		list->setColumnHidden( c, true );
}

void NifSkope::setListMode()
{
	QModelIndex idx = list->currentIndex();
	QAction * a = gListMode->checkedAction();

	if ( !a || a == aList ) {
		if ( list->model() != nif ) {
			// switch to list view
			QHeaderView * head = list->header();
			int s0 = head->sectionSize( head->logicalIndex( 0 ) );
			int s1 = head->sectionSize( head->logicalIndex( 1 ) );
			wwReleaseBlockListColumns();
			list->setModel( nif );
			list->setItemsExpandable( false );
			list->setRootIsDecorated( false );
			list->setCurrentIndex( proxy->mapTo( idx ) );
			wwApplyBlockListColumns();
			head->resizeSection( 0, s0 );
			head->resizeSection( 1, s1 );
		}
	} else {
		if ( list->model() != proxy ) {
			// switch to hierarchy view
			QHeaderView * head = list->header();
			int s0 = head->sectionSize( head->logicalIndex( 0 ) );
			int s1 = head->sectionSize( head->logicalIndex( 1 ) );
			wwReleaseBlockListColumns();
			list->setModel( proxy );
			list->setItemsExpandable( true );
			list->setRootIsDecorated( true );
			QModelIndex pidx = proxy->mapFrom( idx, QModelIndex() );
			list->setCurrentIndex( pidx );
			wwApplyBlockListColumns();
			head->resizeSection( 0, s0 );
			head->resizeSection( 1, s1 );
		}
	}
	if ( QHeaderView * head = list->header() ) {
		head->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
	}
	QTimer::singleShot( 0, list, [this]() {
		if ( !list || !list->viewport() || !list->header() ) return;
		QHeaderView * hdr = list->header();
		const int vw = list->viewport()->width();
		if ( vw <= 80 ) return;
		hdr->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
		const bool isList = ( list->model() == nif );
		const int blockCol = isList ? int( NifModel::NameCol ) : 0;
		const int nameCol = isList ? int( NifModel::ValueCol ) : 1;
		const int visCol = isList ? int( NifModel::WwVisCol ) : 2;
		const int visW = WwGlyphs::stripWidth( WwGlyphs::VisSlotCount ) + 6;
		hdr->setMinimumSectionSize( qMin( 36, visW ) );
		if ( visCol < hdr->count() && !hdr->isSectionHidden( visCol ) ) {
			hdr->setSectionResizeMode( visCol, QHeaderView::Fixed );
			hdr->resizeSection( visCol, visW );
			hdr->setStretchLastSection( false );
		}
		const int avail = qMax( 60, vw - ( ( visCol < hdr->count() && !hdr->isSectionHidden( visCol ) ) ? visW : 0 ) );
		if ( nameCol < hdr->count() && vw < 210 ) {
			list->setColumnHidden( nameCol, true );
		}
		const bool nameVis = ( nameCol < hdr->count() && !list->isColumnHidden( nameCol ) );
		if ( !nameVis ) {
			hdr->resizeSection( blockCol, avail );
		} else if ( vw < 240 || hdr->length() > vw ) {
			const int blockW = qMax( 72, ( avail * 65 ) / 100 );
			const int nameW = qMax( 40, avail - blockW );
			hdr->resizeSection( blockCol, blockW );
			hdr->resizeSection( nameCol, nameW );
		} else if ( hdr->length() < vw ) {
			hdr->resizeSection( nameCol, qMax( 40, avail - hdr->sectionSize( blockCol ) ) );	// Wave 187, as above
		}
	} );
	wireBlockListSelection();
	applyBlockListFilter();
}

// 'Recent Files' Helpers

QString strippedName( const QString & fullFileName )
{
	return QFileInfo( fullFileName ).fileName();
}

int updateRecentActions( QAction * acts[], const QStringList & files )
{
	int numRecentFiles = std::min< qsizetype >( files.size(), NifSkope::NumRecentFiles );

	for ( int i = 0; i < NifSkope::NumRecentFiles; ++i ) {
		QString fileName;
		QString text;
		if ( i >= numRecentFiles ) {
			if ( i > 0 ) {
				acts[i]->setVisible( false );
				continue;
			}
			text = "<None>";
		} else {
			fileName = files[i];
			text = QString( "&%1 %2" ).arg( i + 1 ).arg( strippedName( files[i] ) );
		}
		acts[i]->setText( text );
		acts[i]->setData( fileName );
		acts[i]->setStatusTip( fileName.isEmpty() ? fileName
			: fileName + QObject::tr( "  (right-click: Open in New Window)" ) );
		acts[i]->setVisible( true );
	}
	acts[0]->setEnabled( numRecentFiles > 0 );

	return numRecentFiles;
}

void updateRecentFiles( QStringList & files, const QString & file )
{
	files.removeAll( file );
	files.prepend( file );
	while ( files.size() > NifSkope::NumRecentFiles )
		files.removeLast();
}
// End Helpers


void NifSkope::updateRecentFileActions()
{
	QSettings settings;
	QStringList files = settings.value( "File/Recent File List" ).toStringList();

	::updateRecentActions( recentFileActs, files );
}

void NifSkope::updateAllRecentFileActions()
{
	for ( QWidget * widget : QApplication::topLevelWidgets() ) {
		NifSkope * win = qobject_cast<NifSkope *>(widget);
		if ( win ) {
			win->updateRecentFileActions();
			win->updateRecentArchiveActions();
			win->updateRecentArchiveFileActions();
		}
	}
}

QString NifSkope::getCurrentFile() const
{
	return currentFile;
}

void NifSkope::setCurrentFile( const QString & filename )
{
	currentFile = QDir::fromNativeSeparators( filename );
	if ( QFileInfo( currentFile ).isAbsolute() ) {
		configuredResourceGame = -1;
		configuredResourcePath.clear();
	}

	nif->refreshFileInfo( currentFile );

	setWindowFilePath( currentFile );

	// Avoid adding files opened from BSAs to Recent Files
	QFileInfo file( currentFile );
	if ( !file.exists() && !file.isAbsolute() ) {
		setCurrentArchiveFile( filename );
		return;
	}

	QSettings settings;
	QStringList files = settings.value( "File/Recent File List" ).toStringList();
	::updateRecentFiles( files, currentFile );

	// A HARNESS RUN DOES NOT TOUCH HIS RECENT FILES (lane HARNESSWIN2,
	// 2026-09-19). saveUi() has refused to persist from a WW_* run since
	// 2026-07-27 and restoreUi() was given the same refusal on 2026-09-19,
	// but this writer sits outside both, so every gate that opens a .nif
	// rewrote the user's recent-file list. Found by tests/spells/
	// harness_window.sh row (c), which passed at 14:47 and failed at 14:58
	// on the same two binaries: the exported key only differs when the
	// list ORDER changes, so the damage was real and intermittent at once.
	// The READ above is left alone -- the menu still shows his files.
	if ( !NifSkope::wwHeadlessRun() )
		settings.setValue( "File/Recent File List", files );

	updateAllRecentFileActions();
	refreshAllDocumentSessions();
	refreshDocumentTabs();
	updateHeaderPresentation();
}

void NifSkope::setCurrentArchiveFile( const QString & filepath )
{
	QString bsa = filepath.split( "/" ).first();
	if ( !bsa.endsWith( ".bsa", Qt::CaseInsensitive ) && !bsa.endsWith( ".ba2", Qt::CaseInsensitive ) )
		return;

	// Strip BSA name from beginning of path
	QString path = filepath;
	path.replace( bsa + "/", "" );

	if ( !currentArchiveNames.empty() )
		bsa = currentArchiveNames.back();

	QSettings settings;
	QHash<QString, QVariant> hash = settings.value( "File/Recent Archive Files" ).toHash();

	// Retrieve and update existing Recent Files for BSA
	QStringList filepaths = hash.value( bsa ).toStringList();
	::updateRecentFiles( filepaths, path );

	// Replace BSA's Recent Files
	hash[bsa] = filepaths;

	settings.setValue( "File/Recent Archive Files", hash );

	updateAllRecentFileActions();
}

void NifSkope::clearCurrentFile()
{
	QSettings settings;
	QStringList files = settings.value( "File/Recent File List" ).toStringList();
	files.removeAll( currentFile );
	// The same writer in its other spelling (lane HARNESSWIN2, 2026-09-19):
	// clearCurrentFile() REMOVES an entry, and a harness run that closes a
	// document reaches it. Guarding only setCurrentFile() would have left
	// the list still being edited, in the other direction.
	if ( !NifSkope::wwHeadlessRun() )
		settings.setValue( "File/Recent File List", files );

	updateAllRecentFileActions();
}

void NifSkope::setCurrentArchive( bool isArchiveFolder )
{
	QString	archiveName( currentArchivePath );
	qsizetype	n = -1;
	if ( isArchiveFolder && archiveName.length() > 5 ) {
		if ( archiveName.endsWith( "/Data", Qt::CaseInsensitive ) || archiveName.endsWith( "\\Data", Qt::CaseInsensitive ) )
			n = -6;
	}
	archiveName = archiveName.mid( archiveName.lastIndexOf( QChar('/'), n ) + 1 );
	if ( isArchiveFolder )
		archiveName += "/*.bsa,*.ba2";
	currentArchiveNames += archiveName;

	{
		QSettings settings;
		QStringList files = settings.value( "File/Recent Archive List" ).toStringList();
		::updateRecentFiles( files, currentArchivePath );

		settings.setValue( "File/Recent Archive List", files );
	}
	updateAllRecentFileActions();
}

void NifSkope::clearCurrentArchive()
{
	if ( !currentArchive )
		return;

	QSettings settings;
	QStringList files = settings.value( "File/Recent Archive List" ).toStringList();

	files.removeAll( currentArchivePath );
	settings.setValue( "File/Recent Archive List", files );

	updateAllRecentFileActions();

	currentArchivePath.clear();
	currentArchiveNames.clear();
	delete currentArchive;
	currentArchive = nullptr;
}

void NifSkope::updateRecentArchiveActions()
{
	QSettings settings;
	QStringList files = settings.value( "File/Recent Archive List" ).toStringList();

	::updateRecentActions( recentArchiveActs, files );
}

void NifSkope::updateRecentArchiveFileActions()
{
	QSettings settings;
	QHash<QString, QVariant> hash = settings.value( "File/Recent Archive Files" ).toHash();

	QStringList files;
	if ( currentArchive && !currentArchiveNames.empty() )
		files = hash.value( currentArchiveNames.back() ).toStringList();

	::updateRecentActions( recentArchiveFileActs, files );
}

QModelIndex NifSkope::currentNifIndex() const
{
	QModelIndex index;
	if ( leftColumnIs( LeftBlocks ) ) {
		if ( list->model() == proxy ) {
			index = proxy->mapTo(list->currentIndex());
		} else if ( list->model() == nif ) {
			index = list->currentIndex();
		}
	} else if ( leftColumnIs( LeftHeader ) && header->model() == nif ) {
		index = header->currentIndex();
	}
	return index;
}

QByteArray fileChecksum( const QString &fileName, QCryptographicHash::Algorithm hashAlgorithm )
{
	QFile f( fileName );
	if ( f.open( QFile::ReadOnly ) ) {
		QCryptographicHash hash( hashAlgorithm );
		if ( hash.addData( &f ) ) {
			return hash.result();
		}
	}
	return QByteArray();
}

void NifSkope::checkFile( QFileInfo fInfo, QByteArray hash )
{
	QString fname = fInfo.fileName();
	QString fpath = fInfo.filePath();
	QDir::temp().mkdir( "NifSkope" );
	QString tmpDir = QDir::tempPath() + "/NifSkope";
	QDir tmp( tmpDir );
	QString tmpFile = tmpDir + "/" + fInfo.fileName();

	emit beginSave();
	bool saved = nif->saveToFile( tmpFile );
	if ( saved ) {
		auto filehash2 = fileChecksum( tmpFile, QCryptographicHash::Md5 );

		if ( hash == filehash2 ) {
			tmp.remove( fname );
		} else {
			QString err = "An MD5 hash comparison indicates this file will not be 100% identical upon saving. This could indicate underlying issues with the data in this file.";
			Message::warning( this, err, fpath );
#ifdef QT_NO_DEBUG
			tmp.remove( fname );
#endif
		}
	}
	emit completeSave( saved, fpath );
}

static bool archiveFilterFunction( [[maybe_unused]] void * p, const std::string_view & s )
{
	return wwFilesTabAccepts( s );	// lane FILESTAB: one list, in src/filestab.cpp
}

void NifSkope::populateConfiguredNifBrowser()
{
	if ( !bsaModel || !bsaProxyModel || !bsaView || !nif ) return;

	// Indexing every configured archive and rebuilding the tree is by far the
	// most expensive completeLoading reaction. While the left editor is hidden
	// or showing another mode, defer the rebuild until NIF mode is selected.
	if ( dLeft && ( !dLeft->isVisible() || !leftColumnIs( LeftNifs ) ) ) {
		nifBrowserPopulatePending = true;
		return;
	}
	populateConfiguredNifBrowserNow();
}

void NifSkope::populateConfiguredNifBrowserNow()
{
	if ( !bsaModel || !bsaProxyModel || !bsaView || !nif ) return;
	nifBrowserPopulatePending = false;

	configuredNifBrowserPopulated = true;
	const Game::GameMode game = Game::GameManager::get_game( nif );
	const bool includeArchives = !nifBrowserArchivesToggle || nifBrowserArchivesToggle->isChecked();
	const bool includeLoose = !nifBrowserLooseToggle || nifBrowserLooseToggle->isChecked();

	// Re-scanning the game's archives and rebuilding the item tree only depends
	// on (game, configured resource paths) and the two source toggles. Loading
	// a nif changes neither, so cache both stages behind signatures: an
	// unchanged tree only refreshes the Loaded NIFs group (the one part that
	// does change per load), and an unchanged index skips the archive re-scan
	// even when the tree must re-filter (a toggle flip). The explicit
	// open-archive browser mode sets currentArchivePath and must never be
	// treated as the configured index, and Refresh clears the signatures to
	// force a true re-scan.
	const QStringList resourceFolders = Game::GameManager::folders( game );
	const QString indexSignature = QString::number( int( game ) ) + QLatin1Char( '\n' )
		+ resourceFolders.join( QLatin1Char( '\n' ) );
	const QString treeSignature = indexSignature + QLatin1Char( '\n' )
		+ QLatin1Char( includeArchives ? '1' : '0' ) + QLatin1Char( includeLoose ? '1' : '0' );
	const bool configuredIndexLive = currentArchive && currentArchivePath.isEmpty();
	if ( configuredIndexLive && treeSignature == nifBrowserTreeSignature
		&& bsaView->model() == bsaProxyModel && bsaProxyModel->sourceModel() == bsaModel ) {
		rebuildLoadedNifsBrowserGroup();
		return;
	}

	// Replace only available-source rows. Loaded NIFs are rebuilt below from
	// the live session and therefore remain independent of resource refreshes.

	// Preserve which Available-NIFs folders the user had expanded: the rebuild
	// below replaces every item, which would otherwise snap the tree shut to the
	// root on each refresh / nif load. Folder items are tagged with their
	// accumulated path (NifBrowserFolderPathRole); record the open ones now and
	// re-expand the matching paths once the new tree is in place.
	QSet<QString> expandedFolderPaths;
	if ( bsaView->model() == bsaProxyModel ) {
		std::function<void( QStandardItem * )> collectExpanded = [&]( QStandardItem * item ) {
			for ( int r = 0; r < item->rowCount(); ++r ) {
				QStandardItem * child = item->child( r, 0 );
				if ( !child )
					continue;
				const QVariant folderPath = child->data( NifBrowserFolderPathRole );
				if ( folderPath.isValid() ) {
					const QModelIndex proxyIdx = bsaProxyModel->mapFromSource( child->index() );
					if ( proxyIdx.isValid() && bsaView->isExpanded( proxyIdx ) )
						expandedFolderPaths.insert( folderPath.toString() );
				}
				if ( child->hasChildren() )
					collectExpanded( child );
			}
		};
		collectExpanded( bsaModel->invisibleRootItem() );
	}

	/* Expansion was preserved; where the user was LOOKING was not.
	 *
	 * Re-expanding the folders still leaves the view scrolled to the top with no
	 * current row, so a rebuild that legitimately happens — Refresh, a source
	 * toggle, or switching to a nif from a different game — still throws away
	 * the reader's place in a tree that can be thousands of rows long.
	 */
	const int scrollWas = bsaView->verticalScrollBar() ? bsaView->verticalScrollBar()->value() : 0;
	QString currentFolderWas;
	if ( bsaView->currentIndex().isValid() && bsaView->model() == bsaProxyModel ) {
		const QModelIndex srcCur = bsaProxyModel->mapToSource( bsaView->currentIndex() );
		if ( QStandardItem * curItem = bsaModel->itemFromIndex( srcCur ) )
			currentFolderWas = curItem->data( NifBrowserFolderPathRole ).toString();
	}

	if ( bsaModel->rowCount() > 0 )
		bsaModel->removeRows( 0, bsaModel->rowCount() );
	if ( bsaModel->columnCount() < 3 ) bsaModel->init();

	// Wave 207: Separate top-level folders per Mod (loose folder) and per Archive (.ba2/.bsa),
	// with load-order overwrite rank (1 = winner, 2 = 2nd, ...) shown only when a file has overwrites.
	if ( !( configuredIndexLive && indexSignature == nifBrowserIndexSignature ) ) {
		if ( currentArchive ) delete currentArchive;
		currentArchive = new BA2File();
		currentArchivePath.clear();
		currentArchiveNames.clear();
		nifBrowserSkippedResources = 0;
		for ( const QString & resourcePath : resourceFolders ) {
			if ( resourcePath.isEmpty() ) continue;
			const QFileInfo resourceInfo( resourcePath );
			const QString leafName = resourceInfo.fileName();
			if ( resourceInfo.isDir()
				&& ( leafName.compare( QStringLiteral( "textures" ), Qt::CaseInsensitive ) == 0
					|| leafName.compare( QStringLiteral( "materials" ), Qt::CaseInsensitive ) == 0 ) ) {
				++nifBrowserSkippedResources;
				continue;
			}
			try {
#ifdef Q_OS_WIN32
				currentArchive->loadArchivePath(
					resourcePath.toLocal8Bit().constData(), &archiveFilterFunction );
#else
				currentArchive->loadArchivePath(
					resourcePath.toStdString().c_str(), &archiveFilterFunction );
#endif
			} catch ( const std::exception & ) {
				++nifBrowserSkippedResources;
			}
		}
		nifBrowserIndexSignature = indexSignature;
	}

	struct BrowserSourceEntry {
		QString sourceLabel;
		QString sourceTip;
		QString virtualPath; // meshes/...
		QString diskPath;    // non-empty for loose files
		bool isLoose = false;
	};
	QVector<BrowserSourceEntry> entries;
	QHash<QString, QStringList> providersByVirtual;
	QStringList sourceOrder;
	QHash<QString, QString> sourceTips;

	auto friendlyModLabel = []( const QString & resourcePath ) {
		QString norm = QDir::cleanPath( resourcePath ).replace( '\\', '/' );
		// If it is ".../mods/<ModName>" or ".../mods/<ModName>/Data" or ".../mods/<ModName>/meshes", use <ModName>
		const QStringList parts = norm.split( '/', Qt::SkipEmptyParts );
		for ( int i = parts.size() - 1; i >= 1; --i ) {
			if ( parts.at( i - 1 ).compare( QLatin1String( "mods" ), Qt::CaseInsensitive ) == 0 )
				return parts.at( i );
		}
		QString leaf = parts.isEmpty() ? norm : parts.last();
		if ( ( leaf.compare( QLatin1String( "data" ), Qt::CaseInsensitive ) == 0
			|| leaf.compare( QLatin1String( "meshes" ), Qt::CaseInsensitive ) == 0 ) && parts.size() >= 2 )
			return parts.at( parts.size() - 2 ) + QLatin1Char( '/' ) + leaf;
		return leaf;
	};

	// Scan each configured resourcePath individually in load-order precedence so we preserve
	// every mod/archive copy and compute exact overwrite ranks (1, 2, 3...) across the load order.
	for ( const QString & resourcePath : resourceFolders ) {
		if ( resourcePath.isEmpty() ) continue;
		const QFileInfo resourceInfo( resourcePath );
		const QString leafName = resourceInfo.fileName();
		if ( resourceInfo.isDir()
			&& ( leafName.compare( QStringLiteral( "textures" ), Qt::CaseInsensitive ) == 0
				|| leafName.compare( QStringLiteral( "materials" ), Qt::CaseInsensitive ) == 0 ) )
			continue;
		BA2File probe;
		try {
#ifdef Q_OS_WIN32
			probe.loadArchivePath( resourcePath.toLocal8Bit().constData(), &archiveFilterFunction );
#else
			probe.loadArchivePath( resourcePath.toStdString().c_str(), &archiveFilterFunction );
#endif
		} catch ( const std::exception & ) {
			continue;
		}
		std::vector<std::string_view> subFiles;
		probe.getFileList( subFiles, false, &archiveFilterFunction );
		const QString modLabel = friendlyModLabel( resourcePath );
		for ( const std::string_view & fpView : subFiles ) {
			const BA2File::FileInfo * fi = probe.findFile( fpView );
			const bool isLoose = fi && fi->archiveType < 0;
			if ( ( isLoose && !includeLoose ) || ( !isLoose && !includeArchives ) )
				continue;
			QString fullPath = QString::fromUtf8( fpView.data(), qsizetype( fpView.size() ) ).replace( '\\', '/' );
			if ( !fullPath.startsWith( QStringLiteral( "meshes/" ), Qt::CaseInsensitive ) )
				continue;
			QString srcLabel;
			QString srcTip;
			QString diskPath;
			if ( isLoose ) {
				srcLabel = modLabel;
				srcTip = QDir::toNativeSeparators( resourcePath );
				if ( fi && fi->fileData && fi->packedSize > 0 )
					diskPath = QString::fromLocal8Bit( reinterpret_cast<const char *>( fi->fileData ), int( fi->packedSize ) );
			} else {
				const std::string & archFull = fi ? probe.getArchiveFileName( fi->archiveFile ) : std::string();
				const QString archQ = QString::fromLocal8Bit( archFull.c_str(), int( archFull.size() ) );
				srcLabel = archQ.isEmpty() ? modLabel : QFileInfo( archQ ).fileName();
				srcTip = archQ.isEmpty() ? QDir::toNativeSeparators( resourcePath ) : QDir::toNativeSeparators( archQ );
			}
			if ( !sourceTips.contains( srcLabel ) ) {
				sourceOrder.append( srcLabel );
				sourceTips.insert( srcLabel, srcTip );
			}
			const QString vKey = fullPath.toLower();
			QStringList & provs = providersByVirtual[vKey];
			if ( !provs.contains( srcLabel ) )
				provs.append( srcLabel );
			entries.push_back( { srcLabel, srcTip, fullPath, diskPath, isLoose } );
		}
	}

	bsaModel->setHorizontalHeaderLabels( { tr( "File" ), tr( "Path" ), tr( "#" ) } );
	QHash<QString, QStandardItem *> folders;
	QList<QStandardItem *> rootItems;
	int fileCount = 0;

	for ( const QString & srcLabel : sourceOrder ) {
		auto * root = new QStandardItem( srcLabel );
		root->setData( srcLabel, NifBrowserFolderPathRole );
		root->setToolTip( sourceTips.value( srcLabel ) );
		QFont rf = root->font();
		rf.setWeight( QFont::DemiBold );
		root->setFont( rf );
		folders.insert( srcLabel, root );
		rootItems.append( root );
	}

	for ( const BrowserSourceEntry & e : entries ) {
		QStandardItem * parent = folders.value( e.sourceLabel );
		if ( !parent ) continue;
		QString relativePath = e.virtualPath.mid( 7 );
		QString folderPath = relativePath.section( '/', 0, -2 );
		QString accumulated = e.sourceLabel;
		for ( const QString & part : folderPath.split( '/', Qt::SkipEmptyParts ) ) {
			accumulated += QChar( '/' ) + part;
			if ( !folders.contains( accumulated ) ) {
				auto * folder = new QStandardItem( part );
				folder->setData( accumulated, NifBrowserFolderPathRole );
				parent->appendRow( { folder, new QStandardItem(), new QStandardItem() } );
				folders.insert( accumulated, folder );
			}
			parent = folders.value( accumulated );
		}

		const QString vKey = e.virtualPath.toLower();
		const QStringList & provs = providersByVirtual[vKey];
		const int totalProvs = provs.size();
		const int rank = ( totalProvs > 1 ) ? ( provs.indexOf( e.sourceLabel ) + 1 ) : 0;

		auto * name = new QStandardItem( relativePath.section( '/', -1 ) );
		QString tip = e.isLoose ? tr( "Loose file (%1)" ).arg( e.sourceLabel ) : tr( "Archive (%1)" ).arg( e.sourceLabel );
		if ( rank > 0 )
			tip += tr( "\nOverwrite #%1 of %2: %3" ).arg( rank ).arg( totalProvs ).arg( provs.join( QStringLiteral( " > " ) ) );
		name->setToolTip( tip );
		if ( e.isLoose && !e.diskPath.isEmpty() ) {
			name->setData( NifBrowserLooseFile, NifBrowserSourceRole );
		} else {
			name->setData( NifBrowserConfiguredResource, NifBrowserSourceRole );
		}
		name->setData( int( game ), NifBrowserGameRole );

		auto * pathItem = new QStandardItem( ( e.isLoose && !e.diskPath.isEmpty() ) ? e.diskPath : e.virtualPath );
		pathItem->setData( ( e.isLoose && !e.diskPath.isEmpty() ) ? NifBrowserLooseFile : NifBrowserConfiguredResource, NifBrowserSourceRole );
		pathItem->setData( int( game ), NifBrowserGameRole );

		auto * rankItem = new QStandardItem();
		if ( rank > 0 ) {
			rankItem->setText( QString::number( rank ) );
			rankItem->setTextAlignment( Qt::AlignRight | Qt::AlignVCenter );
			rankItem->setForeground( rank == 1 ? QColor( 0xd4, 0xa2, 0x59 ) : QColor( 0x8e, 0x94, 0xa0 ) );
			rankItem->setToolTip( tip );
		}
		parent->appendRow( { name, pathItem, rankItem } );
		++fileCount;
	}

	if ( fileCount == 0 ) {
		auto * empty = new QStandardItem( tr( "No configured file resources for %1" )
			.arg( Game::StringForMode( game ) ) );
		empty->setEnabled( false );
		bsaModel->appendRow( { empty, new QStandardItem(), new QStandardItem() } );
	} else {
		for ( QStandardItem * root : rootItems )
			bsaModel->appendRow( { root, new QStandardItem(), new QStandardItem() } );
	}
	rebuildLoadedNifsBrowserGroup();
	applyNifBrowserFavourites();

	if ( bsaProxyModel->sourceModel() != bsaModel ) bsaProxyModel->setSourceModel( bsaModel );
	if ( bsaView->model() != bsaProxyModel ) bsaView->setModel( bsaProxyModel );
	bsaView->setSortingEnabled( true );
	bsaView->hideColumn( 1 );
	bsaProxyModel->sort( 0, Qt::AscendingOrder );
	ui->bsaName->setText( tr( "%1 configured resources" ).arg( Game::StringForMode( game ) ) );
	if ( rootItems.size() == 1 ) {
		QModelIndex onlyRoot = bsaProxyModel->mapFromSource( rootItems.first()->index() );
		if ( onlyRoot.isValid() ) bsaView->expand( onlyRoot );
	}

	// Re-open the folders that were expanded before the rebuild, so loading a nif
	// (or hitting Refresh) leaves the tree where the user had it.
	for ( auto it = folders.constBegin(); it != folders.constEnd(); ++it ) {
		if ( it.key().isEmpty() || !expandedFolderPaths.contains( it.key() ) )
			continue;
		const QModelIndex proxyIdx = bsaProxyModel->mapFromSource( it.value()->index() );
		if ( proxyIdx.isValid() )
			bsaView->expand( proxyIdx );
	}

	// ...and put the view back where it was looking. The current row first,
	// because setting it scrolls; the scrollbar afterwards, deferred, because the
	// view lays out its new rows asynchronously and a value set now is discarded.
	if ( !currentFolderWas.isEmpty() ) {
		auto restored = folders.constFind( currentFolderWas );
		if ( restored != folders.constEnd() ) {
			const QModelIndex proxyIdx = bsaProxyModel->mapFromSource( restored.value()->index() );
			if ( proxyIdx.isValid() )
				bsaView->setCurrentIndex( proxyIdx );
		}
	}
	if ( scrollWas > 0 ) {
		QTimer::singleShot( 0, bsaView, [this, scrollWas]() {
			if ( bsaView && bsaView->verticalScrollBar() )
				bsaView->verticalScrollBar()->setValue( scrollWas );
		} );
	}

	nifBrowserTreeSignature = treeSignature;
}

bool NifSkope::extractConfiguredNifBytes( int gameID, const QString & path,
	QByteArray & bytes, QString & displayPath ) const
{
	if ( path.isEmpty() || gameID < int( Game::OTHER )
		|| gameID >= int( Game::NUM_GAMES ) ) return false;
	const Game::GameMode game = Game::GameMode( gameID );
	displayPath = QStringLiteral( "[%1]/%2" )
		.arg( Game::StringForMode( game ), path );
	if ( !currentArchive ) return false;
	const std::string virtualPath = path.toLower().toStdString();
	const BA2File::FileInfo * file = currentArchive->findFile( virtualPath );
	if ( !file ) {
		/* This reader is const; the transient line is window furniture, not
		   document state (the old code reached the status bar through the
		   const statusBar() accessor, which is why it compiled before). */
		const_cast<NifSkope *>( this )->showTransientMessage(
			tr( "Could not load %1 from configured resources." ).arg( path ), 5000 );
		return false;
	}
	BA2File::UCharArray extracted;
	const unsigned char * dataPtr = nullptr;
	const size_t dataSize = currentArchive->extractFile( dataPtr, extracted, virtualPath );
	bytes = QByteArray( reinterpret_cast<const char *>( dataPtr ), qsizetype( dataSize ) );
	return !bytes.isEmpty();
}

bool NifSkope::loadConfiguredNifIntoDocument( NifSkope * target, int gameID, const QString & path )
{
	if ( !target ) return false;
	QByteArray bytes;
	QString displayPath;
	if ( !extractConfiguredNifBytes( gameID, path, bytes, displayPath ) )
		return false;

	QBuffer buffer( &bytes );
	if ( !buffer.open( QIODevice::ReadOnly ) ) return false;
	emit target->beginLoading();
	const bool loaded = target->nif->load( buffer );
	if ( loaded ) {
		target->configuredResourceGame = gameID;
		target->configuredResourcePath = path;
		target->setCurrentFile( displayPath );
	}
	emit target->completeLoading( loaded, displayPath );
	buffer.close();
	refreshAllDocumentSessions();
	return loaded;
}

bool NifSkope::openConfiguredNif( int game, const QString & path, bool newWindow )
{
	// open in place unless a new window was asked for; unsaved changes in
	// the current document prompt Save/Discard/Cancel first
	NifSkope * target = this;
	if ( newWindow )
		target = NifSkope::createWindow();
	else if ( !saveConfirm() )
		return false;
	const bool loaded = loadConfiguredNifIntoDocument( target, game, path );
	if ( !loaded && target != this )
		target->close();
	return loaded;
}

bool NifSkope::loadArchivesFromFolder( QString archive )
{
	if ( !( archive.endsWith( "/Data", Qt::CaseInsensitive ) || archive.endsWith( "\\Data", Qt::CaseInsensitive ) ) ) {
		QString	dataDir( archive + "/Data" );
		if ( QFileInfo( dataDir ).isDir() )
			archive = dataDir;
	}

	QStringList	archiveNames( Game::GameManager::get_archive_list( archive ) );
	if ( archiveNames.isEmpty() ) {
		qCWarning( nsIo ) << "The archive folder could not be opened, or no archives were found.";
		return false;
	}

	for ( qsizetype i = 0; i < archiveNames.size(); i++ ) {
		static const char *	excludeFilters[6] = {
			" - faceanimation", " - sounds", " - terrain", " - textures", " - voices", " - wwisesounds"
		};
		bool	isExcluded = false;
		for ( size_t j = 0; j < 6 && !isExcluded; j++ ) {
			if ( archiveNames[i].contains( excludeFilters[j], Qt::CaseInsensitive ) )
				isExcluded = true;
		}
		if ( isExcluded )
			continue;

		QString	fullPath = archive + QChar('/') + archiveNames[i];
		try {
			size_t	prvCnt = currentArchive->getArchiveFileCnt();
			currentArchive->loadArchivePath( fullPath.toStdString().c_str(), &archiveFilterFunction );
			if ( currentArchive->getArchiveFileCnt() > prvCnt )
				currentArchiveNames += archiveNames[i];
		} catch ( std::exception & ) {
			qCWarning( nsIo ) << QString( "The BSA %1 could not be opened." ).arg( fullPath );
		}
	}
	return true;
}

void NifSkope::openArchive( const QString & archive )
{
	// Clear memory from previously opened archives
	bsaModel->clear();
	bsaProxyModel->invalidate();
	bsaProxyModel->setSourceModel( emptyModel );
	bsaView->setModel( emptyModel );
	bsaView->setSortingEnabled( false );

	if ( currentArchive ) {
		delete currentArchive;
		currentArchive = nullptr;
	}
	currentArchivePath = archive;
	currentArchiveNames.clear();

	currentArchive = new BA2File();
	bool	isArchiveFolder = QFileInfo( archive ).isDir();
	if ( !isArchiveFolder ) {
		// load single archive
		try {
			currentArchive->loadArchivePath( archive.toStdString().c_str(), &archiveFilterFunction );
		} catch ( std::exception & ) {
			qCWarning( nsIo ) << "The BSA could not be opened.";
			clearCurrentArchive();
			return;
		}
	} else {
		// load all mesh archives from a folder
		if ( !loadArchivesFromFolder( archive ) ) {
			// A Data folder containing only loose meshes is still a valid NIF
			// Browser source; appendLooseNifsToBrowser() handles it below.
			qCWarning( nsIo ) << "No mesh archives found; checking loose files.";
		}
	}

	{
		setCurrentArchive( isArchiveFolder );

		// Models
		bsaModel->init();

		// Populate the unified NIF Browser from archives and any loose files in
		// the same Data folder.
		bsaModel->fillModel( currentArchive, "meshes" );
		QString looseRoot = archive;
		if ( isArchiveFolder ) {
			if ( !( looseRoot.endsWith( "/Data", Qt::CaseInsensitive )
				|| looseRoot.endsWith( "\\Data", Qt::CaseInsensitive ) ) ) {
				QString dataFolder = QDir( looseRoot ).filePath( QStringLiteral( "Data" ) );
				if ( QFileInfo( dataFolder ).isDir() ) looseRoot = dataFolder;
			}
		} else {
			looseRoot = QFileInfo( archive ).absolutePath();
		}
		appendLooseNifsToBrowser( looseRoot );

		if ( bsaModel->rowCount() == 0 ) {
			qCWarning( nsIo ) << "No archived or loose NIF meshes were found.";
			clearCurrentArchive();
			return;
		}

		// Set proxy and view only after filling source model
		bsaProxyModel->setSourceModel( bsaModel );
		bsaView->setModel( bsaProxyModel );
		bsaView->setSortingEnabled( true );

		bsaView->hideColumn( 1 );
		bsaView->setColumnWidth( 0, 300 );
		bsaView->setColumnWidth( 2, 50 );
		rebuildLoadedNifsBrowserGroup();
		applyNifBrowserFavourites();

		// Sort proxy after model/view is populated
		bsaProxyModel->sort( 0, Qt::AscendingOrder );
#if 0
		// this is not needed because archives are already filtered on load
		bsaProxyModel->setFiletypes( { ".nif", ".bto", ".btr" } );
#endif
		bsaProxyModel->resetFilter();

		// Set filename label
		ui->bsaName->setText( currentArchiveNames.empty()
			? QFileInfo( archive ).fileName() : currentArchiveNames.back() );

		ui->bsaFilter->setEnabled( true );
		ui->bsaFilenameOnly->setEnabled( true );

		// An explicit browse request is also a request to see the NIF workspace.
		setLeftColumnMode( LeftNifs );

		// Reapply the existing search to the newly populated source.
		ui->bsaFilter->textChanged( ui->bsaFilter->text() );
	}
}

void NifSkope::appendLooseNifsToBrowser( const QString & dataFolder )
{
	if ( !bsaModel || dataFolder.isEmpty() ) return;
	QDir dataDir( dataFolder );
	QString meshesPath = dataDir.filePath( QStringLiteral( "meshes" ) );
	if ( !QFileInfo( meshesPath ).isDir() ) return;

	auto * looseRoot = new QStandardItem( tr( "Loose Files" ) );
	auto * loosePath = new QStandardItem();
	auto * looseSize = new QStandardItem();
	QHash<QString, QStandardItem *> folders;
	folders.insert( QString(), looseRoot );

	QDirIterator it( meshesPath,
		QStringList{ QStringLiteral( "*.nif" ), QStringLiteral( "*.bto" ), QStringLiteral( "*.btr" ) },
		QDir::Files, QDirIterator::Subdirectories );
	int fileCount = 0;
	while ( it.hasNext() ) {
		QString absolutePath = QDir::fromNativeSeparators( it.next() );
		QString relativePath = dataDir.relativeFilePath( absolutePath ).replace( '\\', '/' );
		QString folderPath = relativePath.section( '/', 0, -2 );
		QStandardItem * parent = looseRoot;
		QString accumulated;
		for ( const QString & part : folderPath.split( '/', Qt::SkipEmptyParts ) ) {
			if ( !accumulated.isEmpty() ) accumulated += QChar( '/' );
			accumulated += part;
			if ( !folders.contains( accumulated ) ) {
				auto * folder = new QStandardItem( part );
				parent->appendRow( { folder, new QStandardItem(), new QStandardItem() } );
				folders.insert( accumulated, folder );
			}
			parent = folders.value( accumulated );
		}

		QFileInfo info( absolutePath );
		auto * fileItem = new QStandardItem( info.fileName() );
		fileItem->setData( NifBrowserLooseFile, NifBrowserSourceRole );
		auto * pathItem = new QStandardItem( absolutePath );
		pathItem->setData( NifBrowserLooseFile, NifBrowserSourceRole );
		const qint64 bytes = info.size();
		auto * sizeItem = new QStandardItem( bytes > 1024
			? QString::number( bytes / 1024 ) + QStringLiteral( "KB" )
			: QString::number( bytes ) + QStringLiteral( "B" ) );
		parent->appendRow( { fileItem, pathItem, sizeItem } );
		++fileCount;
	}

	if ( fileCount > 0 )
		bsaModel->appendRow( { looseRoot, loosePath, looseSize } );
	else {
		delete looseRoot;
		delete loosePath;
		delete looseSize;
	}
}

/*! Stable identity for an available NIF.
 *
 * Model indices are rebuilt on Refresh, display names collide, and configured
 * archive/loose resources deliberately share one virtual tree. Favorites are
 * therefore keyed by game + virtual path there, by absolute path for a browsed
 * loose file, and by archive path + member path in explicit archive mode.
 */
QString NifSkope::nifBrowserFavouriteId( const QModelIndex & index ) const
{
	if ( !index.isValid() ) return QString();
	const QModelIndex name = index.sibling( index.row(), 0 );
	QString path = index.sibling( index.row(), 1 ).data( Qt::EditRole ).toString();
	if ( path.isEmpty() || !path.endsWith( QStringLiteral( ".nif" ), Qt::CaseInsensitive ) )
		return QString();
	path = QDir::fromNativeSeparators( path ).toCaseFolded();
	const int source = name.data( NifBrowserSourceRole ).toInt();
	if ( source == NifBrowserConfiguredResource )
		return QStringLiteral( "configured:%1:%2" )
			.arg( name.data( NifBrowserGameRole ).toInt() ).arg( path );
	if ( source == NifBrowserLooseFile )
		return QStringLiteral( "loose:%1" ).arg(
			QDir::fromNativeSeparators( QFileInfo( path ).absoluteFilePath() ).toCaseFolded() );
	if ( !currentArchivePath.isEmpty() )
		return QStringLiteral( "archive:%1:%2" )
			.arg( QDir::fromNativeSeparators( QFileInfo( currentArchivePath ).absoluteFilePath() )
				.toCaseFolded(), path );
	return QString();
}

bool NifSkope::isNifBrowserFavourite( const QModelIndex & index ) const
{
	const QString id = nifBrowserFavouriteId( index );
	return !id.isEmpty() && readNifBrowserFavorites().contains( id );
}

void NifSkope::toggleNifBrowserFavourite( const QModelIndex & index )
{
	const QString id = nifBrowserFavouriteId( index );
	if ( id.isEmpty() ) return;
	bool valid = false;
	QStringList favourites = readNifBrowserFavorites( &valid );
	if ( !valid ) {
		QMessageBox::warning( this, tr( "File Browser Favorites" ),
			tr( "Could not read %1. It was left untouched." )
				.arg( nifBrowserFavoritesPath() ) );
		return;
	}
	if ( favourites.contains( id ) ) favourites.removeAll( id );
	else favourites.append( id );
	if ( !writeNifBrowserFavorites( favourites ) ) {
		QMessageBox::warning( this, tr( "File Browser Favorites" ),
			tr( "Could not write %1." ).arg( nifBrowserFavoritesPath() ) );
		return;
	}
	applyNifBrowserFavourites();
	if ( bsaProxyModel ) bsaProxyModel->invalidate();
}

void NifSkope::applyNifBrowserFavourites()
{
	if ( !bsaModel ) return;
	const QStringList favourites = readNifBrowserFavorites();
	const QIcon star = nifBrowserStarIcon();
	std::function<void( QStandardItem * )> visit = [&]( QStandardItem * parent ) {
		for ( int row = 0; row < parent->rowCount(); row++ ) {
			QStandardItem * name = parent->child( row, 0 );
			if ( !name ) continue;
			const QModelIndex idx = name->index();
			const QString id = nifBrowserFavouriteId( idx );
			const bool favourite = !id.isEmpty() && favourites.contains( id );
			name->setData( favourite, NifBrowserFavouriteRole );
			if ( !id.isEmpty() ) name->setIcon( favourite ? star : QIcon() );
			visit( name );
		}
	};
	visit( bsaModel->invisibleRootItem() );
}

/*! Add a loose NIF to Loaded NIFs by path, without going through the browser
 *  tree. The browser route needs a QModelIndex, which a script or a harness has
 *  no way to produce; this is the same work with the source named directly.
 */
bool NifSkope::addWorkspaceDocumentFromFile( const QString & path )
{
	auto * document = new BackgroundNifDocument;
	document->workspaceRoot = workspaceGroupRoot();
	if ( !document->nif->loadFromFile( path ) ) {
		delete document;
		return false;
	}
	document->currentFile = path;
	document->sessionPreviewVisible = true;
	document->captureLoadedState();
	sessionBackgroundDocuments.append( document );
	refreshAllDocumentSessions();
	return true;
}

/*! Add a NIF that exists only in memory to Loaded NIFs — a generated one.
 *
 *  The bytes are PARSED, not trusted: a generator hands over what it believes it
 *  produced, and a row that cannot be read back is worse than a refusal because
 *  it looks like a result. Loading them here is the same guarantee the temporary
 *  file this replaced was there to give, without a filesystem in the way.
 *
 *  It lands unsaved on purpose. `isModified` compares against the bytes loaded
 *  from disk and there are none, so without this the close path would decide it
 *  was unmodified and drop the only copy without asking.
 */
bool NifSkope::addWorkspaceDocumentFromMemory( const QByteArray & bytes, const QString & displayPath )
{
	auto * document = new BackgroundNifDocument;
	document->workspaceRoot = workspaceGroupRoot();
	QBuffer buffer;
	buffer.setData( bytes );
	if ( !buffer.open( QIODevice::ReadOnly ) || !document->nif->load( buffer ) ) {
		delete document;
		return false;
	}
	document->currentFile = displayPath;
	document->sessionPreviewVisible = true;
	document->captureLoadedState();
	document->unsavedInMemory = true;
	sessionBackgroundDocuments.append( document );
	refreshAllDocumentSessions();
	return true;
}

/* THE LOADED NIFS LIST, ADDRESSED BY POSITION.
 *
 * Same reason setWorkspaceDisplayMode is here: the panel's state lives in a class
 * that has no header, so a script — or a harness — cannot ask it anything
 * directly. These are the questions worth being able to ask about a row.
 */

QString NifSkope::workspaceDocumentName( int backgroundIndex ) const
{
	BackgroundNifDocument * document = workspaceBackgroundDocuments().value( backgroundIndex );
	return document ? document->displayName() : QString();
}

bool NifSkope::workspaceDocumentModified( int backgroundIndex ) const
{
	BackgroundNifDocument * document = workspaceBackgroundDocuments().value( backgroundIndex );
	return document && document->isModified();
}

/*! How many times a Scene has been built for this row.
 *
 *  NOT "does it have one": asking for a Scene BUILDS one when it is missing, so
 *  that question is always answered yes and a check asking it passes over a
 *  destroyed Scene exactly as happily as over a surviving one — measured, with
 *  the broken code, which is how this replaced it. A rebuild is what destruction
 *  looks like from outside, so the count is the honest measurement.
 */
bool NifSkope::saveWorkspaceDocumentTo( int backgroundIndex, const QString & path )
{
	return saveBackgroundDocumentTo( workspaceBackgroundDocuments().value( backgroundIndex ), path );
}

QString NifSkope::generateFaceBonesFromRow( int backgroundIndex )
{
	return generateFaceBonesInto( workspaceBackgroundDocuments().value( backgroundIndex ) );
}

//! Mark a row as holding work that is nowhere else. What a generated document is
//! born as, and what a harness needs so "saving it helped" can mean something.
bool NifSkope::markWorkspaceDocumentUnsaved( int backgroundIndex )
{
	BackgroundNifDocument * document = workspaceBackgroundDocuments().value( backgroundIndex );
	if ( !document )
		return false;
	document->unsavedInMemory = true;
	refreshAllDocumentSessions();
	return true;
}

bool NifSkope::markWorkspaceFaceDonorRow( int backgroundIndex )
{
	BackgroundNifDocument * document = workspaceBackgroundDocuments().value( backgroundIndex );
	if ( !document )
		return false;
	NifSkope::setWorkspaceFaceDonor( document->nif, document->displayName() );
	return true;
}

int NifSkope::workspaceDocumentSceneBuilds( int backgroundIndex )
{
	BackgroundNifDocument * document = workspaceBackgroundDocuments().value( backgroundIndex );
	if ( !document || !ogl )
		return -1;
	ogl->workspaceSceneFor( document->nif );		// build it if it is not there
	return ogl->workspaceSceneBuildCount( document->nif );
}

bool NifSkope::openWorkspaceDocumentHere( int backgroundIndex )
{
	// Exercise the exact Make Primary / Edit route, not a parallel test-only path.
	return promoteBackgroundDocument( workspaceBackgroundDocuments().value( backgroundIndex ) );
}

/*! How a workspace document draws: 0 hidden, 1 solid, 2 semi-transparent. The
 *  same state the row's two buttons and its menu drive, addressed by position so
 *  it can be scripted.
 */
bool NifSkope::setWorkspaceDisplayMode( int backgroundIndex, int mode )
{
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	if ( backgroundIndex < 0 || backgroundIndex >= documents.size() )
		return false;
	BackgroundNifDocument * document = documents.at( backgroundIndex );
	document->sessionPreviewVisible = ( mode != 0 );
	document->sessionPreviewUnloaded = false;
	document->sessionPreviewGhost = ( mode == 2 );
	refreshAllDocumentSessions();
	return true;
}

bool NifSkope::setWorkspaceSkeletonDocument( int backgroundIndex )
{
	if ( !ogl )
		return false;
	// -1 unmarks, which must always be available even with no documents loaded.
	if ( backgroundIndex < 0 ) {
		ogl->setWorkspaceSkeleton( nullptr );
		refreshAllDocumentSessions();
		return true;
	}
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	if ( backgroundIndex >= documents.size() )
		return false;
	BackgroundNifDocument * document = documents.at( backgroundIndex );
	if ( !document || !document->nif )
		return false;
	ogl->setWorkspaceSkeleton( document->nif );
	refreshAllDocumentSessions();
	return true;
}

/*! Every selected row, resolved to the flags a bulk action needs to write.
 *
 * Right-click and the X key both operate on the SELECTION, the way the Block List
 * does, and a selection can mix real document windows with data-only background
 * documents. Handing both kinds back as the same triple of pointers is what lets
 * one loop serve show, hide, see-through and remove without caring which is which.
 *
 * The clicked row is included even when it is not selected — right-clicking a row
 * you have not selected should still act on that row rather than on nothing.
 */
QVector<NifSkope::WorkspaceTarget> NifSkope::selectedWorkspaceTargets( const QModelIndex & clicked )
{
	QVector<WorkspaceTarget> out;
	QSet<const void *> seen;
	if ( !loadedNifsView || !loadedNifsView->selectionModel() )
		return out;

	QModelIndexList rows = loadedNifsView->selectionModel()->selectedRows();
	if ( clicked.isValid() ) {
		bool have = false;
		for ( const QModelIndex & r : rows )
			if ( r.row() == clicked.row() ) { have = true; break; }
		if ( !have )
			rows.prepend( clicked );
	}

	for ( const QModelIndex & row : rows ) {
		if ( NifSkope * doc = documentFromBrowserIndex( row ) ) {
			// The primary has no visibility of its own; it is always drawn.
			if ( doc == this || seen.contains( doc ) )
				continue;
			seen.insert( doc );
			out.append( { &doc->sessionPreviewVisible, &doc->sessionPreviewGhost,
				&doc->sessionPreviewUnloaded, doc->nif,
				QFileInfo( doc->currentFile ).fileName(), doc, nullptr } );
		} else if ( BackgroundNifDocument * bg = backgroundDocumentFromBrowserIndex( row ) ) {
			if ( seen.contains( bg ) )
				continue;
			seen.insert( bg );
			out.append( { &bg->sessionPreviewVisible, &bg->sessionPreviewGhost,
				&bg->sessionPreviewUnloaded, bg->nif, bg->displayName(), nullptr, bg } );
		}
	}
	return out;
}

//! Drop the selected documents out of the workspace (X, or the menu's Remove).
int NifSkope::removeSelectedWorkspaceDocuments( const QModelIndex & clicked )
{
	const QVector<WorkspaceTarget> targets = selectedWorkspaceTargets( clicked );
	// Preflight every destructive row before deleting any. Cancel on the third
	// row leaves the complete selection intact instead of half-removed.
	for ( const WorkspaceTarget & t : targets )
		if ( t.background && !confirmBackgroundDocumentRemoval( t.background ) )
			return 0;
	int removed = 0;
	for ( const WorkspaceTarget & t : targets ) {
		if ( t.window ) {
			t.window->sessionCollectionMember = false;
			*t.unloaded = true;
			*t.visible = false;
			removed++;
		} else if ( t.background ) {
			// A data-only document has no window to keep it alive: it goes for good.
			if ( ogl && ogl->workspaceSkeleton() == t.background->nif )
				ogl->setWorkspaceSkeleton( nullptr );
			sessionBackgroundDocuments.removeOne( t.background );
			delete t.background;
			removed++;
		}
	}
	if ( removed )
		refreshAllDocumentSessions();
	return removed;
}

NifModel * NifSkope::workspaceDocumentModel( int backgroundIndex ) const
{
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	if ( backgroundIndex < 0 || backgroundIndex >= documents.size() )
		return nullptr;
	BackgroundNifDocument * document = documents.at( backgroundIndex );
	return document ? document->nif : nullptr;
}

int NifSkope::workspaceBlockCount( int backgroundIndex ) const
{
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	if ( backgroundIndex < 0 || backgroundIndex >= documents.size() )
		return -1;
	const BackgroundNifDocument * document = documents.at( backgroundIndex );
	return ( document && document->nif ) ? document->nif->getBlockCount() : -1;
}

bool NifSkope::mergeWorkspaceDocumentsInto( int targetIndex, const QList<int> & donorIndices )
{
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	auto at = [&documents]( int i ) -> BackgroundNifDocument * {
		return ( i >= 0 && i < documents.size() ) ? documents.at( i ) : nullptr;
	};
	BackgroundNifDocument * target = at( targetIndex );
	if ( !target || !target->nif )
		return false;

	// Same order the menu builds: target first, donors after.
	QList<QPair<QString, NifModel *>> picked;
	picked.append( { target->displayName(), target->nif } );
	for ( const int i : donorIndices ) {
		BackgroundNifDocument * donor = at( i );
		if ( !donor || !donor->nif || donor == target )
			return false;
		picked.append( { donor->displayName(), donor->nif } );
	}
	if ( picked.size() < 2 )
		return false;
	// Exercise the same target policy as the menu: a selected, valid skull marker
	// wins; no selected marker leaves this as an ordinary target-first merge.
	if ( !prepareWorkspaceMergeSelection( picked,
			ogl ? ogl->workspaceSkeleton() : nullptr ).isEmpty() )
		return false;
	mergeIntoLoadedDocument( picked );
	return true;
}

int NifSkope::workspaceDisplayMode( int backgroundIndex ) const
{
	const QList<BackgroundNifDocument *> documents = workspaceBackgroundDocuments();
	if ( backgroundIndex < 0 || backgroundIndex >= documents.size() )
		return -1;
	const BackgroundNifDocument * document = documents.at( backgroundIndex );
	if ( !document || !document->selectedInWorkspace() )
		return 0;
	return document->sessionPreviewGhost ? 2 : 1;
}

//! Count of data-only workspace members, for scripting and tests.
int NifSkope::workspaceDocumentCount() const
{
	return int( workspaceBackgroundDocuments().size() );
}

/*! Every mark glyph on one page, for approving them.
 *
 *  Icons get judged at the size they are used and fixed at the size they are
 *  drawn, so both are here: 1x as the row shows it, and 8x nearest-neighbour so
 *  the pixels that decide whether a 16 px pistol reads as a pistol are visible.
 *  Lit and dim, because dim is how a toggle spends most of its life, and the two
 *  display toggles for context with the rule that separates them.
 */
bool NifSkope::renderMarkIconSheet( const QString & path ) const
{
	struct Entry { const char * label; QPixmap ( *draw )( const QColor & ); };
	const QVector<Entry> roles = {
		{ "skeleton (skull)", &skeletonMarkPixmap },
		{ "weapon part (pistol)", &weaponMarkPixmap },
		{ "pose follow (bone)", &poseFollowPixmap },
	};

	const QColor lit( wwSkinColor( "accent" ) );
	const QColor dim( wwSkinColor( "textMuted" ) );
	const QColor ink( wwSkinColor( "text" ) );
	const QColor back( wwSkinColor( "bg" ) );
	const int rowH = 156, top = 112, left = 24, cellW = 300;

	QPixmap sheet( left + cellW * 2 + 40, top + rowH * ( roles.size() + 2 ) + 30 );
	sheet.fill( back );
	QPainter p( &sheet );
	p.setRenderHint( QPainter::Antialiasing, true );
	QFont title = p.font();
	title.setBold( true );
	title.setPointSize( title.pointSize() + 3 );
	p.setFont( title );
	p.setPen( ink );
	p.drawText( left, 34, tr( "Loaded files row marks — 1x as drawn, 8x as inspected" ) );
	p.setFont( QFont() );
	p.setPen( dim );
	p.drawText( left, 56, tr( "left column LIT (marked) · right column DIM (not marked)" ) );

	auto cell = [&]( int x, int y, const QPixmap & pm, const QString & caption ) {
		p.setPen( ink );
		p.drawPixmap( x, y, pm );
		// 8x, nearest neighbour: no smoothing, so what is on screen is what is
		// in the pixmap
		p.drawPixmap( QRect( x + 34, y - 24, 128, 128 ),
			pm.scaled( 128, 128, Qt::IgnoreAspectRatio, Qt::FastTransformation ) );
		p.setPen( dim );
		p.drawText( x, y + 40, caption );
	};

	int y = top;
	for ( const Entry & e : roles ) {
		p.setPen( ink );
		p.drawText( left, y - 34, QString::fromLatin1( e.label ) );
		cell( left, y, e.draw( lit ), tr( "1x" ) );
		cell( left + cellW, y, e.draw( dim ), tr( "1x" ) );
		y += rowH;
	}

	/* THE ROW ARROW, which is not a mark but a control: every loaded document
	 * carries one, and clicking a row's arrow makes that document primary. Its
	 * two states are "this is the primary" (accent) and "click me to make it
	 * one" — and the second is drawn in the panel's ordinary text colour, not in
	 * the disabled register, because it is a live control at rest rather than
	 * something switched off. */
	const QColor arrowRest( wwSkinColor( "text" ) );
	p.setPen( ink );
	p.drawText( left, y - 34, tr( "row arrow — the primary (accent) | click to promote (text)" ) );
	cell( left, y, loadedNifArrowPixmap( lit ), tr( "1x" ) );
	cell( left + cellW, y, loadedNifArrowPixmap( arrowRest ), tr( "1x" ) );
	y += rowH;

	/* THE CONTEXT ROW: the two display toggles and the rule between them and the
	 * marks above, drawn through the delegate's own geometry so the sheet cannot
	 * disagree with the strip about where anything sits. */
	p.setPen( ink );
	p.drawText( left, y - 34, tr( "for context — the row strip, marks | display" ) );
	if ( loadedNifsView && loadedNifsModel && loadedNifsModel->rowCount() > 0 ) {
		const QModelIndex row = loadedNifsModel->index( loadedNifsModel->rowCount() - 1, 0 );
		const QRect vr = loadedNifsView->visualRect( row );
		if ( vr.isValid() )
			p.drawPixmap( left, y, loadedNifsView->viewport()->grab( vr ) );
	}
	const QRect strip( left, y + 56, cellW * 2, 26 );
	p.fillRect( strip, back );
	for ( int slot = 0; slot < LoadedNifGlyphCount; slot++ ) {
		const QRect g = loadedNifGlyphRect( strip, slot );
		if ( slot == LoadedNifsDelegate::SlotFaceDonor )
			faceDonorMarkIcon().paint( &p, g.adjusted( 2, 2, -2, -2 ) );
		else if ( slot == LoadedNifsDelegate::SlotSkeleton )
			p.drawPixmap( g.adjusted( 2, 2, -2, -2 ), skeletonMarkPixmap( lit ) );
		else if ( slot == LoadedNifsDelegate::SlotWeapon )
			p.drawPixmap( g.adjusted( 2, 2, -2, -2 ), weaponMarkPixmap( lit ) );
		else if ( slot == LoadedNifsDelegate::SlotFollow )
			p.drawPixmap( g.adjusted( 2, 2, -2, -2 ), poseFollowPixmap( dim ) );
		else if ( slot == LoadedNifsDelegate::SlotVisible ) {
			// The eye and the disc THROUGH THE SAME FUNCTIONS THE ROW USES.
			// This sheet used to redraw them by hand, and had already drifted:
			// a wider almond (0.5/0.32 against the row's 0.46/0.30) and a disc
			// with no half-fill at all. An approval artifact that does not show
			// what ships is worse than none.
			WwGlyphs::drawEye( &p, QRectF( g ).adjusted( 2, 2, -2, -2 ), true, lit, dim );
		} else {
			WwGlyphs::drawSeeThrough( &p, QRectF( g ).adjusted( 3, 3, -3, -3 ),
				true, true, lit, dim );
		}
	}
	p.setPen( QPen( QColor( wwSkinColor( "border" ) ), 1 ) );
	const QRect rule = loadedNifDividerRect( strip );
	p.drawLine( rule.topLeft(), rule.bottomLeft() );
	p.setPen( dim );
	p.drawText( left, y + 104, tr( "face donor · skeleton · weapon · pose follow  |  visible · see-through" ) );
	p.end();
	return sheet.save( path );
}

/*! The viewport rect of one row's glyph.
 *
 *  Exists so a harness can click exactly what the delegate drew. The gesture
 *  checks used to aim at hand-counted pixel offsets from the row's right edge,
 *  which was fine while there were two toggles and quietly aimed at the wrong one
 *  the moment a third was added — the sort of drift that leaves a green suite
 *  testing nothing.
 */
QRect NifSkope::loadedNifsGlyphRect( const QModelIndex & row, int slot ) const
{
	if ( !loadedNifsView || !row.isValid() )
		return QRect();
	return loadedNifGlyphRect( loadedNifsView->visualRect( row ), slot );
}

/*! The viewport rect of one row's ARROW — the decoration, as the style placed it.
 *
 *  Asked of the delegate rather than recomputed, for the reason the glyph rect
 *  exists: a check that samples pixels at a hand-derived offset is a check that
 *  quietly stops looking at the control the day the layout moves.
 */
QRect NifSkope::loadedNifsArrowRect( const QModelIndex & row ) const
{
	if ( !loadedNifsView || !row.isValid() )
		return QRect();
	// static_cast, not qobject_cast: the delegate has no Q_OBJECT (it needs no
	// signals), and this window set it itself a few hundred lines above.
	auto * delegate = static_cast<LoadedNifsDelegate *>( loadedNifsView->itemDelegate() );
	if ( !delegate )
		return QRect();
	return delegate->arrowRect( row, loadedNifsView->visualRect( row ),
		loadedNifsView->viewport() );
}

/*! What the Loaded-NIFs glyph under a point says, or empty for "not a glyph".
 *
 *  The whole tooltip contract, as a function of (row, point), so it can be
 *  asserted without a dialog: what the hover shows IS what this returns, because
 *  the view's ToolTip handler has nothing else to consult.
 *
 *  It reads the same displayFlags the delegate paints from and the same rects the
 *  press claims, which is the point of routing it here rather than letting the
 *  view do its own arithmetic: a tooltip describing a glyph the click would miss
 *  is the exact failure this shape rules out.
 */
QString NifSkope::loadedNifsGlyphTooltip( const QModelIndex & row, const QPoint & pos ) const
{
	if ( !loadedNifsView || !row.isValid() )
		return QString();
	auto * delegate = static_cast<LoadedNifsDelegate *>( loadedNifsView->itemDelegate() );
	if ( !delegate || !delegate->displayFlags )
		return QString();
	const int flags = delegate->displayFlags( row );
	if ( flags < 0 )
		return QString();		// not a document row: the scroll probes, and nothing else
	const bool inert = ( flags & 0x8 );
	if ( loadedNifsArrowRect( row ).contains( pos ) )
		return loadedNifArrowTip( inert );
	const QRect r = loadedNifsView->visualRect( row );
	for ( int slot = 0; slot < LoadedNifsDelegate::SlotCount; slot++ ) {
		if ( !loadedNifGlyphRect( r, slot ).contains( pos ) )
			continue;
		switch ( slot ) {
		case LoadedNifsDelegate::SlotFaceDonor:
			// drawn only when it is set, and an empty slot has nothing to explain
			return ( flags & 0x10 ) ? loadedNifFaceDonorTip() : QString();
		case LoadedNifsDelegate::SlotSkeleton:
			return loadedNifSkeletonTip( flags & 0x4, inert );
		case LoadedNifsDelegate::SlotWeapon:
			return loadedNifWeaponTip( flags & 0x40, inert );
		case LoadedNifsDelegate::SlotFollow:
			return loadedNifFollowTip( flags & 0x80, inert );
		case LoadedNifsDelegate::SlotVisible:
			// shared with the Block List's column, which draws the same eye
			return WwGlyphs::visibleTip( flags & 0x1 );
		case LoadedNifsDelegate::SlotGhost:
			return WwGlyphs::seeThroughTip( flags & 0x2, flags & 0x1 );
		}
	}
	// the rule, the name, the margin: dead zones stay dead, and the row's own
	// tooltip (source, unsaved state, path) answers there instead
	return QString();
}

/*! How many glyph tooltips the strip has actually SHOWN.
 *
 *  The text mapping above is the contract, but a mapping nothing consults is
 *  a mapping that never reaches a user. This counts the times the view's own
 *  ToolTip handler consulted it and showed the result, so a harness can tell
 *  "the hover explained nothing" from "the hover never reached the view". */
int NifSkope::loadedNifsTooltipsShown() const
{
	if ( !loadedNifsView )
		return -1;
	return static_cast<LoadedNifsTreeView *>( loadedNifsView )->glyphTooltipsShown;
}

//! The Block List's half of the same contract, for the same reason.
QString NifSkope::blockListVisTooltip( const QModelIndex & index, const QPoint & pos ) const
{
	return ( list && list->wwVisTooltip ) ? list->wwVisTooltip( index, pos ) : QString();
}

bool NifSkope::grabLoadedNifsView( const QString & path ) const
{
	return loadedNifsView && loadedNifsView->grab().save( path );
}

bool NifSkope::openArchiveFile( const QModelIndex & index, bool newWindow )
{
	if ( NifSkope * document = documentFromBrowserIndex( index ) ) {
		activateDocumentTab( documentTabWindows.indexOf( document ) );
		return true;
	}
	QString filepath = index.sibling( index.row(), 1 ).data( Qt::EditRole ).toString();

	if ( filepath.isEmpty() ) return true;
	QModelIndex nameIndex = index.sibling( index.row(), 0 );
	const int source = nameIndex.data( NifBrowserSourceRole ).toInt();

	/* AN .hkx IS AN ANIMATION, NOT A DOCUMENT (lane FILESTAB, bungo 2026-09-10).
	 *
	 * Opening it the way a .nif is opened would REPLACE the model it is meant
	 * to play on, which is the one thing it must not do. It goes instead to the
	 * same HkxPlayback::load() the render toolbar's "Load Animation (.hkx)..."
	 * button calls, and answers with the same summary sentence.
	 *
	 * A row inside a .ba2 has no disk path, so its bytes are extracted here and
	 * staged to a temporary file; a LOOSE row keeps its real path, which is what
	 * lets the skeleton search look beside the clip and in CharacterAssets above
	 * it. With nothing open to play it on, wwFilesTabOpenAnimation refuses in
	 * words and loads nothing.
	 */
	if ( wwFilesTabIsAnimation( filepath ) ) {
		QString clipDisk;
		QByteArray clipBytes;
		if ( source == NifBrowserLooseFile ) {
			clipDisk = filepath;
		} else if ( currentArchive ) {
			const std::string key( filepath.toLower().toStdString() );
			if ( currentArchive->findFile( key ) ) {
				BA2File::UCharArray store;
				const unsigned char * ptr = nullptr;
				const size_t n = currentArchive->extractFile( ptr, store, key );
				clipBytes = QByteArray( reinterpret_cast<const char *>( ptr ), qsizetype( n ) );
			}
		}
		const WwAnimOpen r = wwFilesTabOpenAnimation( ogl, clipDisk, clipBytes, filepath );
		showTransientMessage( r.sentence, 12000 );
		if ( r.loaded )
			rebuildLoadedNifsBrowserGroup();
		else
			QMessageBox::information( this, tr( "Load Animation" ), r.sentence );
		return r.loaded;
	}
	if ( source == NifBrowserConfiguredResource )
		return openConfiguredNif( nameIndex.data( NifBrowserGameRole ).toInt(), filepath, newWindow );
	if ( source == NifBrowserLooseFile ) {
		if ( newWindow ) {
			NifSkope::createWindow( filepath );
			return true;
		}
		return openFile( filepath );
	}
	return openArchiveFileString( currentArchive, filepath, newWindow );
}

void NifSkope::openNifBrowserSelection()
{
	if ( !bsaView || !bsaView->selectionModel() ) return;
	const QModelIndexList rows = bsaView->selectionModel()->selectedRows( 0 );
	// like a multi-select Open: the first file replaces the current document
	// (unsaved-changes prompt included; a cancel aborts the batch), every
	// additional file gets its own window
	bool first = true;
	for ( const QModelIndex & row : rows ) {
		if ( documentFromBrowserIndex( row )
			|| row.sibling( row.row(), 1 ).data( Qt::EditRole ).toString().isEmpty() )
			continue;
		if ( !openArchiveFile( row, !first ) )
			return;
		first = false;
	}
}

bool NifSkope::pickNifFromBrowser( QWidget * parent, QByteArray & bytesOut, QString & labelOut )
{
	if ( !bsaModel || !bsaProxyModel )
		return false;

	// Build the configured tree now when that is the browser's current mode. An
	// explicitly browsed archive/folder is the user's live tree: rebuilding here
	// used to delete it merely because a rigging picker was opened.
	if ( currentArchivePath.isEmpty() )
		populateConfiguredNifBrowserNow();
	if ( bsaModel->rowCount() == 0 ) {
		QMessageBox::information( parent, tr( "Load skeleton from archive" ),
			tr( "No game archives or loose files are available.\n\n"
			    "Configure a game's data folders in Settings → Resources, then its "
			    "meshes will be listed here." ) );
		return false;
	}

	QDialog dlg( parent );
	dlg.setWindowTitle( tr( "Load skeleton from archive" ) );
	dlg.resize( 560, 640 );
	auto * lay = new QVBoxLayout( &dlg );

	auto * filterEdit = new QLineEdit( &dlg );
	filterEdit->setPlaceholderText( tr( "Filter by name…" ) );
	filterEdit->setClearButtonEnabled( true );
	lay->addWidget( filterEdit );

	// A private filter proxy chained on the shared browser model, so filtering
	// here never disturbs the NIF Browser dock's own view of the same model.
	auto * filterProxy = new QSortFilterProxyModel( &dlg );
	filterProxy->setSourceModel( bsaProxyModel );
	filterProxy->setRecursiveFilteringEnabled( true );
	filterProxy->setFilterCaseSensitivity( Qt::CaseInsensitive );
	filterProxy->setFilterKeyColumn( 0 );

	auto * view = new QTreeView( &dlg );
	view->setModel( filterProxy );
	view->setSelectionMode( QAbstractItemView::SingleSelection );
	view->setSelectionBehavior( QAbstractItemView::SelectRows );
	view->setUniformRowHeights( true );
	if ( filterProxy->columnCount() > 2 )
		view->setColumnHidden( 2, true );   // keep name + path, hide size
	lay->addWidget( view, 1 );

	connect( filterEdit, &QLineEdit::textChanged, filterProxy,
		[filterProxy]( const QString & t ) { filterProxy->setFilterFixedString( t ); } );

	auto * buttons = new QDialogButtonBox( QDialogButtonBox::Open | QDialogButtonBox::Cancel, &dlg );
	if ( auto * ok = buttons->button( QDialogButtonBox::Open ) )
		ok->setText( tr( "Load skeleton" ) );
	lay->addWidget( buttons );
	connect( buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept );
	connect( buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject );
	connect( view, &QTreeView::doubleClicked, &dlg, &QDialog::accept );

	if ( dlg.exec() != QDialog::Accepted )
		return false;

	QModelIndex sel = view->currentIndex();
	if ( !sel.isValid() )
		return false;
	sel = filterProxy->mapToSource( sel );     // back to the browser model
	const QModelIndex nameIndex = sel.sibling( sel.row(), 0 );
	const QString path = sel.sibling( sel.row(), 1 ).data( Qt::EditRole ).toString();
	if ( path.isEmpty() )                       // a folder / archive row, not a file
		return false;
	const int source = nameIndex.data( NifBrowserSourceRole ).toInt();
	const int game = nameIndex.data( NifBrowserGameRole ).toInt();

	if ( source == NifBrowserConfiguredResource ) {
		QString displayPath;
		if ( !extractConfiguredNifBytes( game, path, bytesOut, displayPath ) )
			return false;
		labelOut = QFileInfo( displayPath.isEmpty() ? path : displayPath ).fileName();
	} else if ( source == NifBrowserLooseFile ) {
		QFile f( path );
		if ( !f.open( QIODevice::ReadOnly ) )
			return false;
		bytesOut = f.readAll();
		labelOut = QFileInfo( path ).fileName();
	} else if ( currentArchive && !currentArchivePath.isEmpty() ) {
		// Explicit Browse Archive / Browse Game Folder mode. These older BSAModel
		// rows predate the configured-source role; extract from the archive that
		// owns the still-visible tree instead of replacing that tree first.
		const std::string virtualPath = path.toLower().toStdString();
		if ( !currentArchive->findFile( virtualPath ) )
			return false;
		BA2File::UCharArray extracted;
		const unsigned char * dataPtr = nullptr;
		const size_t dataSize = currentArchive->extractFile(
			dataPtr, extracted, virtualPath );
		bytesOut = QByteArray( reinterpret_cast<const char *>( dataPtr ),
			qsizetype( dataSize ) );
		labelOut = QFileInfo( path ).fileName();
		if ( bytesOut.isEmpty() ) return false;
	} else {
		return false;                           // e.g. a Loaded-NIFs row
	}
	return true;
}

void NifSkope::addNifBrowserIndexToLoaded( const QModelIndex & index )
{
	if ( !index.isValid() ) return;
	const QModelIndex nameIndex = index.sibling( index.row(), 0 );
	const QString path = index.sibling( index.row(), 1 ).data( Qt::EditRole ).toString();
	if ( path.isEmpty() ) return;
	const int source = nameIndex.data( NifBrowserSourceRole ).toInt();
	const int game = nameIndex.data( NifBrowserGameRole ).toInt();

	NifSkope * target = nullptr;
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
		if ( !sharesWorkspaceGroup( document ) ) continue;
		if ( source == NifBrowserConfiguredResource
			&& document->configuredResourceGame == game
			&& document->configuredResourcePath.compare( path, Qt::CaseInsensitive ) == 0 ) {
			target = document;
			break;
		}
		if ( source == NifBrowserLooseFile
			&& QFileInfo( document->currentFile ).absoluteFilePath().compare(
				QFileInfo( path ).absoluteFilePath(), Qt::CaseInsensitive ) == 0 ) {
			target = document;
			break;
		}
	}

	if ( target ) {
		const bool wasMember = target->sessionCollectionMember;
		target->sessionCollectionMember = true;
		target->sessionPreviewUnloaded = false;
		if ( !wasMember ) target->sessionPreviewVisible = ( target == this );
		refreshAllDocumentSessions();
		return;
	}

	// Already enrolled as a data-only document?
	for ( BackgroundNifDocument * document : workspaceBackgroundDocuments() ) {
		if ( !document ) continue;
		const bool matchesConfigured = source == NifBrowserConfiguredResource
			&& document->configuredResourceGame == game
			&& document->configuredResourcePath.compare( path, Qt::CaseInsensitive ) == 0;
		const bool matchesLoose = source == NifBrowserLooseFile
			&& document->configuredResourceGame < 0
			&& QFileInfo( document->currentFile ).absoluteFilePath().compare(
				QFileInfo( path ).absoluteFilePath(), Qt::CaseInsensitive ) == 0;
		if ( matchesConfigured || matchesLoose ) {
			document->sessionPreviewUnloaded = false;
			refreshAllDocumentSessions();
			return;
		}
	}

	// New workspace members are parsed into a data-only background document:
	// just a NifModel plus its source identity, with no hidden window, UI, or
	// GL viewport. A real window is only constructed if the user promotes the
	// document to primary.
	auto * document = new BackgroundNifDocument;
	document->workspaceRoot = workspaceRoot ? workspaceRoot : this;
	bool loaded = false;
	if ( source == NifBrowserConfiguredResource ) {
		QByteArray bytes;
		QString displayPath;
		if ( extractConfiguredNifBytes( game, path, bytes, displayPath ) ) {
			QBuffer buffer( &bytes );
			if ( buffer.open( QIODevice::ReadOnly ) ) {
				loaded = document->nif->load( buffer );
				buffer.close();
			}
		}
		if ( loaded ) {
			document->configuredResourceGame = game;
			document->configuredResourcePath = path;
			document->currentFile = displayPath;
		}
	} else if ( source == NifBrowserLooseFile ) {
		loaded = document->nif->loadFromFile( path );
		if ( loaded )
			document->currentFile = path;
	}
	if ( !loaded ) {
		delete document;
		showTransientMessage(
			tr( "Could not load %1 into the Loaded files workspace." ).arg( path ), 5000 );
		return;
	}
	document->captureLoadedState();
	sessionBackgroundDocuments.append( document );
	refreshAllDocumentSessions();
}

void NifSkope::addNifBrowserSelectionToLoaded()
{
	if ( !bsaView || !bsaView->selectionModel() ) return;
	const QModelIndexList rows = bsaView->selectionModel()->selectedRows( 0 );
	QList<QPersistentModelIndex> exactRows;
	for ( const QModelIndex & row : rows )
		exactRows.append( QPersistentModelIndex( row ) );
	addNifBrowserRowsToLoaded( exactRows );
}

void NifSkope::addNifBrowserRowsToLoaded(
	const QList<QPersistentModelIndex> & rows )
{
	for ( const QPersistentModelIndex & row : rows ) {
		if ( !row.isValid() ) continue;
		const QString path = row.sibling( row.row(), 1 ).data( Qt::EditRole ).toString();
		if ( path.isEmpty() || !( row.flags() & Qt::ItemIsDragEnabled ) ) continue;
		queueNifBrowserIndexToLoaded( row );
	}
}

void NifSkope::queueNifBrowserIndexToLoaded( const QModelIndex & index )
{
	if ( !index.isValid() ) return;
	const QPersistentModelIndex persistentIndex( index );
	if ( !pendingWorkspaceLoads.contains( persistentIndex ) )
		pendingWorkspaceLoads.append( persistentIndex );
	if ( processingWorkspaceLoad ) return;
	processingWorkspaceLoad = true;
	QTimer::singleShot( 0, this, &NifSkope::processNextNifBrowserLoad );
}

void NifSkope::processNextNifBrowserLoad()
{
	if ( pendingWorkspaceLoads.isEmpty() ) {
		processingWorkspaceLoad = false;
		showTransientMessage( tr( "Finished loading background files" ), 3000 );
		return;
	}

	const QPersistentModelIndex index = pendingWorkspaceLoads.takeFirst();
	showTransientMessage( tr( "Loading background files... %1 remaining" )
		.arg( pendingWorkspaceLoads.size() + 1 ) );
	if ( index.isValid() ) addNifBrowserIndexToLoaded( index );

	// NifModel and the renderer are UI-thread objects. Yield between documents
	// instead of moving them unsafely to a worker thread, so input and painting
	// can be processed between individual file parses.
	QTimer::singleShot( 0, this, &NifSkope::processNextNifBrowserLoad );
}

bool NifSkope::openArchiveFileString( const BA2File * bsa, const QString & filepath, bool newWindow,
	bool confirmReplace )
{
	if ( !bsa || currentArchiveNames.empty() )
		return false;
	std::string	filePathStr( filepath.toLower().toStdString() );
	auto	fd = bsa->findFile( filePathStr );
	if ( !fd )
		return false;

	// Read data from BSA
	BA2File::UCharArray	data;
	const unsigned char *	dataPtr;
	size_t	dataSize = bsa->extractFile( dataPtr, data, filePathStr );
	QByteArray bytes( reinterpret_cast< const char * >( dataPtr ), qsizetype( dataSize ) );
	QBuffer	buf( &bytes );

	// Format like "BSANAME.BSA/path/to/file.nif"
	QString path( currentArchiveNames[std::min( size_t(fd->archiveFile), size_t(currentArchiveNames.size() - 1) )] );
	path = path + "/" + filepath;

	bool loaded = false;
	if ( buf.open( QBuffer::ReadOnly ) ) {
		// open in place unless a new window was asked for; unsaved changes
		// in the current document prompt Save/Discard/Cancel first
		NifSkope * target = this;
		if ( newWindow )
			target = NifSkope::createWindow();
		else if ( confirmReplace && !saveConfirm() )
			return false;
		target->configuredResourceGame = -1;
		target->configuredResourcePath.clear();

		emit target->beginLoading();

		loaded = target->nif->load( buf );
		if ( loaded )
			target->setCurrentFile( path );

		emit target->completeLoading( loaded, path );

		//if ( loaded ) {
		//	QCryptographicHash hash( QCryptographicHash::Md5 );
		//	hash.addData( data );
		//	filehash = hash.result();
		//
		//	QFileInfo f( path );
		//
		//	checkFile( f, filehash );
		//}

		buf.close();
		refreshAllDocumentSessions();
		if ( newWindow && !loaded ) target->close();
	}
	return loaded;
}


bool NifSkope::openFile( QString & file )
{
	// Open in place: the new file replaces the current document, prompting
	// Save/Discard/Cancel first when there are unsaved changes. Right-click
	// a recent entry (or use the NIF browser context menu) for a new window.
	if ( !saveConfirm() )
		return false;

	/* A .btd needs a region choice BEFORE the load begins: the picker runs
	 * here, where a cancel simply leaves the current document alone, rather
	 * than inside load(), whose failure path reports a broken file. */
	if ( file.endsWith( QStringLiteral( ".btd" ), Qt::CaseInsensitive ) ) {
		BtdWorldInfo info;
		QString error;
		if ( !btdReadWorldInfo( file, info, &error ) ) {
			Message::warning( this, tr( "Could not read the terrain database." ), error );
			return false;
		}
		BtdRegionSpec spec;
		if ( !btdQueryRegion( this, file, info, spec ) )
			return false;
		btdPendingRegion = spec;
	}

	/* A .lodl is the same species of file and takes the same route: the
	 * picker chooses a cell rectangle, a detail level AND which of the
	 * stored planes paints the surface, all before the load begins. */
	if ( file.endsWith( QStringLiteral( ".lodl" ), Qt::CaseInsensitive ) ) {
		LodtWorldInfo info;
		QString error;
		if ( !lodtReadWorldInfo( file, info, &error ) ) {
			Message::warning( this, tr( "Could not read the landscape file." ), error );
			return false;
		}
		LodtRegionSpec spec = lodtPendingRegion;
		if ( !lodtQueryRegion( this, file, info, spec ) )
			return false;
		lodtPendingRegion = spec;
	}

	loadFile( file );
	return true;
}

void NifSkope::openRecentFile()
{
	QAction * action = qobject_cast<QAction *>(sender());
	if ( action ) {
		QString file = action->data().toString();
		openFile( file );
	}
}

void NifSkope::openRecentArchive()
{
	QAction * action = qobject_cast<QAction *>(sender());
	if ( action )
		openArchive( action->data().toString() );
}

void NifSkope::openRecentArchiveFile()
{
	QAction * action = qobject_cast<QAction *>(sender());
	if ( action )
		openArchiveFileString( currentArchive, action->data().toString() );
}


void NifSkope::openFiles( QStringList & files )
{
	if ( files.isEmpty() )
		return;

	// The first file replaces the current document (with the unsaved-changes
	// prompt); every additional selected file still gets its own window.
	// Cancelling the prompt aborts the whole batch.
	QString first = files.takeFirst();
	if ( !first.isEmpty() && !openFile( first ) )
		return;

	for ( const QString & file : files ) {
		NifSkope::createWindow( file );
	}
}

static QStringList validExternalNifPaths( const QStringList & files )
{
	QStringList valid;
	QSet<QString> seen;
	for ( const QString & path : files ) {
		QFileInfo info( path );
		// The same set as the Open dialog (NifSkope::filetypes), not just
		// .nif: this is the second gate a dropped file passes, and it has
		// to agree with GLView::dragEnterEvent or a file is accepted on
		// hover and then silently discarded on release.
		if ( !info.exists() || !info.isFile()
			|| !NifSkope::fileExtensions().contains( info.suffix(), Qt::CaseInsensitive ) )
			continue;
		const QString absolute = info.absoluteFilePath();
		const QString identity = QDir::cleanPath( absolute ).toLower();
		if ( seen.contains( identity ) )
			continue;
		seen.insert( identity );
		valid.append( absolute );
	}
	return valid;
}

void NifSkope::captureStarterDropBaseline()
{
	starterDropBaseline.clear();
	if ( !nif || !currentFile.isEmpty() )
		return;
	QBuffer buffer( &starterDropBaseline );
	if ( !buffer.open( QIODevice::WriteOnly ) || !nif->save( buffer ) )
		starterDropBaseline.clear();
}

bool NifSkope::canReplaceStarterFromDrop() const
{
	if ( !currentFile.isEmpty() || isWindowModified()
		|| !nif || !nif->undoStack || !nif->undoStack->isClean()
		|| starterDropBaseline.isEmpty()
		|| !workspaceBackgroundDocuments().isEmpty() )
		return false;
	QByteArray liveBytes;
	QBuffer buffer( &liveBytes );
	if ( !buffer.open( QIODevice::WriteOnly ) || !nif->save( buffer )
		|| liveBytes != starterDropBaseline )
		return false;
	// A promoted/parked member can be hidden yet still own the only copy of work.
	// "Only the starter cube" means exactly one model in this workspace group,
	// not merely one visible window.
	for ( NifSkope * document : std::as_const( sessionDocumentWindows ) )
		if ( document && document != this && sharesWorkspaceGroup( document ) )
			return false;
	return true;
}

int NifSkope::performExternalNifDrop( const QStringList & files, int choice )
{
	QStringList valid = validExternalNifPaths( files );
	if ( valid.isEmpty() || choice == ExternalDropCancel )
		return 0;
	if ( choice != ExternalDropAdaptive && choice != ExternalDropNewWindows
		 && choice != ExternalDropOpenHere )
		return 0;

	if ( choice == ExternalDropOpenHere ) {
		/* OPENHERE1 (bungo 2026-09-17: "add a third option, 'open here', it
		 * replaces the already loaded nif / nifs / files in the window"). The
		 * first dropped file becomes THIS document through openFile, the one
		 * normal load path, so its Save/Discard/Cancel prompt guards unsaved
		 * work; every Loaded-files member is then let go exactly the way the
		 * list's Remove does (a window member leaves the group, a data-only
		 * one is deleted); the rest of the drop goes into Loaded files.
		 * Every question is asked BEFORE anything changes: a Cancel on the
		 * third one leaves the window as it was, not half emptied. */
		const QList<BackgroundNifDocument *> dataOnly = workspaceBackgroundDocuments();
		for ( BackgroundNifDocument * document : dataOnly )
			if ( document && !confirmBackgroundDocumentRemoval( document ) )
				return 0;
		QString first = valid.takeFirst();
		if ( !openFile( first ) )
			return 0;
		int handled = 1;
		for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
			if ( !document || document == this || !sharesWorkspaceGroup( document ) )
				continue;
			document->sessionCollectionMember = false;
			document->sessionPreviewUnloaded = true;
			document->sessionPreviewVisible = false;
		}
		for ( BackgroundNifDocument * document : dataOnly ) {
			if ( !document )
				continue;
			if ( ogl && ogl->workspaceSkeleton() == document->nif )
				ogl->setWorkspaceSkeleton( nullptr );
			sessionBackgroundDocuments.removeOne( document );
			delete document;
		}
		for ( const QString & file : std::as_const( valid ) )
			if ( addWorkspaceDocumentFromFile( file ) )
				handled++;
		refreshAllDocumentSessions();
		showTransientMessage( valid.isEmpty()
			? tr( "Opened here; the loaded files were replaced." )
			: tr( "Opened here; %1 more in Loaded files, the previous ones replaced." )
				.arg( valid.size() ), 5000 );
		return handled;
	}

	if ( choice == ExternalDropNewWindows ) {
		for ( const QString & file : std::as_const( valid ) )
			NifSkope::createWindow( file );
		return valid.size();
	}

	int handled = 0;
	if ( canReplaceStarterFromDrop() ) {
		QString first = valid.takeFirst();
		// This is provably the clean disposable starter, so saveConfirm cannot
		// replace unsaved work. Keep openFile as the one normal load path.
		if ( !openFile( first ) )
			return 0;
		handled++;
	}

	auto sameLoosePath = []( const QString & a, const QString & b ) {
		if ( a.isEmpty() || b.isEmpty() ) return false;
		return QFileInfo( a ).absoluteFilePath().compare(
			QFileInfo( b ).absoluteFilePath(), Qt::CaseInsensitive ) == 0;
	};
	for ( const QString & file : std::as_const( valid ) ) {
		bool alreadyPresent = false;
		for ( NifSkope * document : std::as_const( sessionDocumentWindows ) ) {
			if ( !document || !sharesWorkspaceGroup( document )
				|| !sameLoosePath( document->currentFile, file ) )
				continue;
			alreadyPresent = true;
			if ( document != this ) {
				document->sessionCollectionMember = true;
				document->sessionPreviewUnloaded = false;
				document->sessionPreviewVisible = true;
			}
			break;
		}
		if ( !alreadyPresent ) {
			for ( BackgroundNifDocument * document : workspaceBackgroundDocuments() ) {
				if ( !document || !sameLoosePath( document->currentFile, file ) )
					continue;
				document->sessionPreviewUnloaded = false;
				document->sessionPreviewVisible = true;
				alreadyPresent = true;
				break;
			}
		}
		if ( alreadyPresent || addWorkspaceDocumentFromFile( file ) )
			handled++;
	}
	if ( handled ) {
		refreshAllDocumentSessions();
		showTransientMessage(
			tr( "%1 dropped file(s) ready in this workspace." ).arg( handled ), 5000 );
	}
	return handled;
}

void NifSkope::showExternalNifDropMenu( const QStringList & files, const QPoint & globalPos )
{
	const QStringList valid = validExternalNifPaths( files );
	if ( valid.isEmpty() )
		return;

	// A harness enters below Qt's native drag manager. Bypass only the modal
	// choice while retaining this exact method and all of its file policy.
	if ( wwEnvIsSet( "WW_EXTERNAL_DROP_TEST" ) ) {
		bool ok = false;
		const int choice = wwEnvInt( "WW_EXTERNAL_DROP_CHOICE", &ok );
		if ( ok ) {
			performExternalNifDrop( valid, choice );
			return;
		}
	}

	QMenu menu( this );
	const bool replaceStarter = canReplaceStarterFromDrop();
	/* OPENHERE1: "Open Here" is the FIRST option (bungo 2026-09-17) and it is
	 * always offered: it replaces the document and every Loaded file with the
	 * drop. Over the clean starter the adaptive entry used to say "Open Here"
	 * too and do the same thing, so there it is not offered twice. */
	QAction * openHere = menu.addAction( valid.size() == 1
		? tr( "Open Here" ) : tr( "Open Here; Rest to Loaded files" ) );
	openHere->setToolTip( tr( "Replace what this window holds: the first file becomes the "
		"document (you are asked about unsaved changes first), every Loaded file is let go, "
		"and the rest of the drop goes into Loaded files." ) );
	QAction * adaptive = nullptr;
	if ( !replaceStarter ) {
		adaptive = menu.addAction( tr( "Add to Loaded files" ) );
		adaptive->setToolTip( tr( "Keep the current document and all unsaved work; add every "
			"dropped file to this workspace." ) );
	}
	QAction * newWindows = menu.addAction(
		style()->standardIcon( QStyle::SP_TitleBarNormalButton ),
		valid.size() == 1 ? tr( "Open in New Window" ) : tr( "Open Each in a New Window" ) );
	newWindows->setToolTip( tr( "Open independent NifSkope window(s); this workspace is unchanged." ) );
	menu.addSeparator();
	QAction * cancel = menu.addAction( tr( "Cancel" ) );
	menu.setToolTipsVisible( true );

	QAction * chosen = menu.exec( globalPos );
	if ( chosen == openHere )
		performExternalNifDrop( valid, ExternalDropOpenHere );
	else if ( adaptive && chosen == adaptive )
		performExternalNifDrop( valid, ExternalDropAdaptive );
	else if ( chosen == newWindows )
		performExternalNifDrop( valid, ExternalDropNewWindows );
	else if ( chosen == cancel )
		return;
}

bool NifSkope::saveFile( const QString & filename )
{
	if ( filename.isEmpty() ) return false;
	emit beginSave();
	QString fname = QDir::fromNativeSeparators( filename );
	bool saved = false;
	if ( fname.endsWith( ".KFM", Qt::CaseInsensitive ) ) {
		saved = kfm->saveToFile( fname );
	} else if ( fname.endsWith( ".hkx", Qt::CaseInsensitive ) && tree->model() == hkx ) {
		saved = hkx->saveToFile( fname );	// (lane HKXEDIT1) the packfile writer; byte-identical when unedited
	} else {
		if ( aSanitize->isChecked() ) {
			QModelIndex idx = SpellBook::sanitize( nif );
			if ( idx.isValid() ) select( idx );
		}
		saved = nif->saveToFile( fname );
	}
	emit completeSave( saved, fname );
	// Save As is transactional with respect to document identity: a failed write
	// must not rename the row, clear configured-resource metadata, or add a path
	// that was never written to Recent Files.
	if ( saved ) {
		configuredResourceGame = -1;
		configuredResourcePath.clear();
		setCurrentFile( fname );
	}
	return saved;
}

void NifSkope::loadFile( const QString & filename )
{
	QApplication::setOverrideCursor( Qt::WaitCursor );

	configuredResourceGame = -1;
	configuredResourcePath.clear();
	setCurrentFile( filename );
	QTimer::singleShot( 0, this, SLOT( load() ) );
}

void NifSkope::reload()
{
	QTimer::singleShot( 0, this, SLOT( load() ) );
}

void NifSkope::load()
{
	/* LEAVING THE CELL WORKSPACE (lane CELLWORK1). Opening anything that is not
	 * a `.wwcell` puts the window back in the workspace it was in before the
	 * cell -- not in Default, which would silently discard a layout the person
	 * chose. setWorkspace replays the bytes it took on the way in, so the NIF
	 * editor comes back as it was rather than as a re-derived approximation.
	 *
	 * It is done HERE, at the top of the load, and not in the NIF branch below,
	 * because there are many branches down there and only one of them is the
	 * cell. One place to leave from, one place to enter from. */
	if ( wsCellIndex >= 0 && currentWorkspace() == wsCellIndex
		&& QFileInfo( currentFile ).suffix().compare(
			QLatin1String( "wwcell" ), Qt::CaseInsensitive ) != 0 )
	{
		setWorkspace( workspaceBeforeCell );
		cellWorkspaceForget();
	}

	if ( configuredResourceGame >= 0 && !configuredResourcePath.isEmpty() ) {
		loadConfiguredNifIntoDocument(
			this, configuredResourceGame, configuredResourcePath );
		return;
	}
	{
		QString	fname = currentFile.toLower().replace('\\', '/');
		qsizetype	n1 = fname.indexOf(".ba2/");
		qsizetype	n2 = fname.indexOf(".bsa/");
		if ( n1 == qsizetype(-1) )
			n1 = n2;
		if ( n1 != qsizetype(-1) && currentArchive ) {
			fname.remove( 0, n1 + 5 );
			if ( !fname.isEmpty() ) {
				// Reload of an archive-loaded file: re-extract in place with
				// no unsaved-changes prompt (Reload is an explicit discard,
				// like the loose-file reload below)
				openArchiveFileString( currentArchive, fname, false, false );
				return;
			}
		}
	}

	// TEMP DIAGNOSTIC (WW_PERF_TEST): phase timing of the real load path
	QElapsedTimer perfT;
	const bool perfOn = wwEnvIsSet( "WW_PERF_TEST" );
	if ( perfOn )
		perfT.start();
	auto perfMark = [&perfT, perfOn]( const char * what ) {
		if ( !perfOn )
			return;
		QFile f( QApplication::applicationDirPath() + "/ww_perf_test.log" );
		if ( f.open( QIODevice::Append | QIODevice::Text ) )
			QTextStream( &f ) << "[load/" << what << ": " << perfT.restart() << " ms]\n";
	};

	emit beginLoading();
	perfMark( "beginLoading consumers" );

	QFileInfo f( QDir::fromNativeSeparators( currentFile ) );
	f.makeAbsolute();

	QString fname = f.filePath();

	// TODO: This is rather poor in terms of file validation

	if ( f.suffix().compare( "kfm", Qt::CaseInsensitive ) == 0 ) {
		emit completeLoading( kfm->loadFromFile( fname ), fname );

		f.setFile( kfm->getFolder(), kfm->get<QString>( kfm->getKFMroot(), "NIF File Name" ) );

		return;
	}
	/* AN .hkx OPENED AS A DOCUMENT IS A BLOCK TREE (lane HKXEDIT1, bungo
	 * 2026-09-10: "Just make hkx fully editable in our nifskope"). The same
	 * route as a .kfm: the packfile's objects become the Blocks tab, the NIF
	 * already in the viewport stays there, and the clip is ALSO handed to
	 * the Files-tab animation route so it plays on that NIF. A refusal is
	 * the model's own sentence (field and value), never silence. */
	if ( f.suffix().compare( "hkx", Qt::CaseInsensitive ) == 0 ) {
		const bool ok = hkx->loadFromFile( fname );
		if ( ok ) {
			wwReleaseBlockListColumns();
			list->setModel( hkx );
			tree->setModel( hkx );
			wwApplyBlockListColumns();
			wireBlockListSelection();
			if ( ogl )
				wwFilesTabOpenAnimation( ogl, fname, hkx->toBytes(), fname );
		} else {
			showTransientMessage( hkx->loadError(), 12000 );
		}
		emit completeLoading( ok, fname );
		return;
	}
	// a NIF replacing an .hkx document takes the block views back (lane HKXEDIT1)
	if ( tree->model() == hkx ) {
		wwReleaseBlockListColumns();
		list->setModel( proxy );
		tree->setModel( nif );
		wwApplyBlockListColumns();
		wireBlockListSelection();
	}

	/* A load is a new scene, so drop whatever mode the last file was being worked
	 * in and reframe the camera.
	 *
	 * Staying in Edit or Pose or Physics Sim across a load leaves the mode pointed
	 * at blocks that no longer exist, and keeping the old camera frames the new
	 * file from wherever the last one happened to be looked at -- which on a
	 * differently sized model is often nowhere near it.
	 */
	if ( ogl ) {
		ogl->setPhysicsSimMode( false );
		ogl->setRiggingWeightPaintMode( false );
		ogl->setVertexPaintMode( false );
		ogl->setSegmentPaintMode( false );
		ogl->setPoseMode( false );
		ogl->setEditMode( false );
	}

	/* NOTHING ON DISK TO RELOAD: rebuild the starter document.
	 *
	 * An untitled window IS the starter document — that is what NifSkope opens
	 * on — and reloading one went looking for a file whose name is the empty
	 * string. QFileInfo("") makes that the working directory, loadFromFile fails
	 * on it, and you were left with a blank window: Reload was the one command
	 * that could destroy the starter scene without touching a file.
	 *
	 * Reload means "throw away my edits and give me the document again", and for
	 * a document that was never saved, the document again is the Fallout 4 header
	 * and its one empty root NiNode. Same build, same undo-stack reset and same
	 * reframe as startup, so a reloaded starter is indistinguishable from a
	 * freshly opened window — including not asking about unsaved changes on
	 * close.
	 */
	if ( currentFile.isEmpty() ) {
		QString error, noFile;
		bool built = false;
		if ( nif ) {
			nif->clear();
			built = nifCreateStarterScene( nif, &error );
			if ( nif->undoStack ) {
				nif->undoStack->clear();
				nif->undoStack->setClean();
			}
		}
		if ( !error.isEmpty() )
			qWarning() << "starter scene:" << error;
		emit completeLoading( built, noFile );
		if ( built && ogl ) {
			ogl->updateScene();
			ogl->frameAll();
		}
		if ( built )
			captureStarterDropBaseline();
		else
			starterDropBaseline.clear();
		return;
	}

	bool loaded = false;
	if ( f.suffix().compare( QLatin1String( "btd" ), Qt::CaseInsensitive ) == 0 ) {
		/* Terrain database: GENERATE the document instead of parsing one. The
		 * region came from openFile's picker; the no-dialog routes (command
		 * line, harness) take the environment override or the whole-map
		 * default. The chosen region is kept so Reload rebuilds it. */
		BtdWorldInfo binfo;
		QString terr;
		if ( btdReadWorldInfo( fname, binfo, &terr ) ) {
			BtdRegionSpec spec = btdPendingRegion;
			if ( !spec.valid && !btdRegionFromEnv( spec ) )
				spec = btdDefaultRegion( binfo );
			loaded = nifCreateBtdTerrainScene( nif, fname, spec, &terr );
			if ( loaded )
				btdPendingRegion = spec;
		}
		if ( !loaded && !terr.isEmpty() )
			qWarning() << "btd terrain:" << terr;
	} else if ( f.suffix().compare( QLatin1String( "lodl" ), Qt::CaseInsensitive ) == 0 ) {
		/* Landscape file: GENERATED the same way, off the same picker, kept
		 * the same way so Reload rebuilds the same region AND the same plane.
		 * The notes the builder returns are what the plane MEASURED -- range,
		 * how many samples carry anything -- so a picture is never the only
		 * evidence that a plane was read. */
		LodtWorldInfo linfo;
		QString terr, notes;
		if ( lodtReadWorldInfo( fname, linfo, &terr ) ) {
			LodtRegionSpec spec = lodtPendingRegion;
			if ( !spec.valid && !lodtRegionFromEnv( spec ) ) {
				const LodtPlane wanted = spec.plane;   // WW_LODT_PLANE alone
				spec = lodtDefaultRegion( linfo );
				spec.plane = wanted;
			}
			loaded = nifCreateLodtTerrainScene( nif, fname, spec, &terr, &notes );
			if ( loaded )
				lodtPendingRegion = spec;

			/* One document carrying both halves of the native bake: the terrain
			 * from this `.lodl` and the objects from a `.lodi`, which is what a
			 * picture of the region needs. The terrain builder owns createNew(),
			 * so the objects go under the root it has just made. Unset, none of
			 * this runs and the document is exactly the terrain document. */
			const QString lodlObjects = wwEnvStr( "WW_LODL_OBJECTS" );
			if ( loaded && !lodlObjects.isEmpty() ) {
				LodiSceneSpec ospec;
				lodiSpecFromEnv( ospec );
				if ( !ospec.haveRegion ) {
					// the terrain's own region, so the two halves cannot disagree
					ospec.x0 = spec.x0;
					ospec.y0 = spec.y0;
					ospec.x1 = spec.x1;
					ospec.y1 = spec.y1;
					ospec.haveRegion = true;
				}
				QString oerr, onotes;
				nif->holdUpdates( true );
				const bool ook = nifAppendLodiObjects( nif, nif->getBlockIndex( 0 ),
					lodlObjects, ospec, &oerr, &onotes );
				nif->holdUpdates( false );
				nif->updateModel();
				if ( ook && !onotes.isEmpty() )
					qInfo().noquote() << "lodl objects:\n" << onotes;
				if ( !ook )
					qWarning() << "lodl objects:" << oerr;
			}
		}
		if ( loaded && !notes.isEmpty() )
			qInfo().noquote() << "lodt terrain:\n" << notes;
		if ( !loaded && !terr.isEmpty() )
			qWarning() << "lodt terrain:" << terr;
	} else if ( f.suffix().compare( QLatin1String( "lodi" ), Qt::CaseInsensitive ) == 0 ) {
		/* Native object LOD: the placements are in this file, the geometry is
		 * in the `.lodo` beside it, and the scene is BUILT out of the two the
		 * same way the landscape routes above build theirs. The notes say how
		 * many placements were read and how many were drawn, so a picture is
		 * never the only evidence that the file was understood. */
		QString oerr, onotes;
		LodiSceneSpec ospec;
		lodiSpecFromEnv( ospec );
		loaded = nifCreateLodiObjectScene( nif, fname, ospec, &oerr, &onotes );
		if ( loaded && !onotes.isEmpty() )
			qInfo().noquote() << "lodi objects:\n" << onotes;
		if ( !loaded && !oerr.isEmpty() )
			qWarning() << "lodi objects:" << oerr;
	} else if ( f.suffix().compare( QLatin1String( "lodh" ), Qt::CaseInsensitive ) == 0 ) {
		QString herr;
		QStringList hnotes;
		loaded = nifCreateLodhScene( nif, fname, &herr, &hnotes );
		if ( loaded && !hnotes.isEmpty() )
			qInfo().noquote() << hnotes.join( QLatin1Char( '\n' ) );
		if ( !loaded && !herr.isEmpty() )
			qWarning() << "lodh chunk:" << herr;
	} else if ( f.suffix().compare( QLatin1String( "wwcell" ), Qt::CaseInsensitive ) == 0 ) {
		/* A WHOLE EXTERIOR CELL, the way the Creation Kit shows one (bungo,
		 * 2026-09-19). The file is a spec, not geometry; WW_CELL_OPEN overrides
		 * it for the harness and the notes say which of the two was used. */
		QString cverr, cvnotes;
		CellSceneSpec cvspec;
		bool fromEnv = cellSpecFromEnv( cvspec, &cverr );
		/* lane VOLAIR1 10-15: a WW_CELL_OPEN line that does not parse used to be dropped here without a word and the
		 * run went on with the file's spec (for a harness, the empty fixture): sky-only pictures that still looked like
		 * a measurement (the Concord window gate, block size 2). Only a harness sets WW_CELL_OPEN, so a bad line stops
		 * the run: "CELL OPEN REFUSED: <why>" in the notes, exit 88, no picture. */
		if ( !fromEnv && !cverr.isEmpty() && !wwEnv( "WW_CELL_OPEN" ).isEmpty() ) {
			const QByteArray line = ( QStringLiteral( "CELL OPEN REFUSED: " ) + cverr ).toUtf8();
			std::fprintf( stderr, "%s\n", line.constData() );
			std::fflush( stderr );
			( wwStderrPumpDrain(), std::_Exit( 88 ) );
		}
		if ( !fromEnv ) {
			cverr.clear();
			if ( cellSpecFromFile( fname, cvspec, &cverr ) )
				cellApplyEnvModifiers( cvspec );
		}
		/* THE WORKSPACE'S VIEW ROWS, APPLIED ON THE WAY IN (lane CELLWORK1).
		 * Flipping a Show row re-opens this very file, because the overlay
		 * colours are welded into vertex colours when the scene is built -- so
		 * the rows cannot be a repaint and are not pretending to be one. The
		 * override block carries ONLY view state: never the worldspace, the
		 * cell, the plugins or the data root, because those came from the file
		 * and a view row must not be able to change which cell you are in. */
		cellWorkspaceApplyOverrides( cvspec );
		loaded = cvspec.valid && nifCreateCellScene( nif, cvspec, &cverr, &cvnotes );
		if ( loaded && !cvnotes.isEmpty() )
			qInfo().noquote() << "cell view:\n" << cvnotes;
		if ( !loaded && !cverr.isEmpty() )
			qWarning() << "cell view:" << cverr;
		if ( loaded ) {
			cellWorkspaceNoteOpened( fname, cvspec, cvnotes );
			openCellRecentAdd( fname );
			/* lane CELLALL1 (harness only): WW_CELL_ALSO_LOAD=<nif> adds that NIF to Loaded NIFs beside the cell once
			 * the load returns, so a gate can show the cell's passes survive a Loaded NIF (glview.cpp, cellFirst) */
			const QString alsoLoad = wwEnvStr( "WW_CELL_ALSO_LOAD" ).trimmed();
			if ( !alsoLoad.isEmpty() ) {
				QTimer::singleShot( 0, this, [this, alsoLoad]() {
					const bool ok = addWorkspaceDocumentFromFile( alsoLoad );
					fprintf( stderr, "cell view: also loaded %s: %s\n", qPrintable( QFileInfo( alsoLoad ).fileName() ),
						ok ? "ok" : "FAILED" );
				} );
			}
			/* OPENING A CELL OPENS THE CELL WORKSPACE (bungo 2026-09-19 20:40:
			 * "Cell viewing will be a new workspace btw"). Through the one door,
			 * so the docks, the NIF column and the pick master all move together
			 * and the way back is the saved bytes. */
			if ( wsCellIndex >= 0 )
				setWorkspace( wsCellIndex );
		}
	} else if ( f.suffix().compare( QLatin1String( "lodm" ), Qt::CaseInsensitive ) == 0 ) {
		/* A BAKED OCTAHEDRAL IMPOSTOR SET, opened on its own (lane IMPOSTORSHOW
		 * 2026-09-19). The `.lodm` is a JSON envelope naming four sheets, not
		 * geometry, so the document is the empty starter root and the CARD is what
		 * is drawn into it -- the same draw path a chunk uses, armed with one
		 * placement at the origin and NOT behind the chunk master: a person who
		 * opened this file has already made every choice a master is for.
		 *
		 * The extension is also the MATERIAL format. A material `.lodm` opened here
		 * is refused by name rather than opening an empty window. */
		QString cerr;
		loaded = nifCreateStarterScene( nif, &cerr );
		if ( loaded && !ImpostorChunk::armSingle( nif, fname, &cerr ) ) {
			loaded = false;
			cerr = QStringLiteral( "not an impostor card set: %1" ).arg( cerr );
		}
		if ( !loaded && !cerr.isEmpty() )
			qWarning() << "impostor card:" << cerr;
		else if ( loaded )
			qInfo().noquote() << ImpostorChunk::report().join( QLatin1Char( 0x0a ) );
	} else {
		loaded = nif->loadFromFile( fname );
	}

	/* lane IMPOSTORSHOW 2026-09-19: if what was just opened is a native LOD
	 * chunk with a lodgen manifest beside it, read the `C` lines that place
	 * octahedral impostor cards in it. Arming is not drawing -- the master
	 * ships OFF and lives in the LOD menu -- but the manifest is read either
	 * way so the viewer can answer "why do I see no cards" with a number
	 * instead of a shrug. A file with no `<name>.manifest.txt` beside it does
	 * nothing here and says nothing, which is every ordinary NIF. */
	if ( loaded && nif
			&& f.suffix().compare( QLatin1String( "lodm" ), Qt::CaseInsensitive ) != 0 ) {
		ImpostorChunk::arm( nif, fname );
		const QStringList cardNotes = ImpostorChunk::report();
		if ( !cardNotes.isEmpty() )
			qInfo().noquote() << cardNotes.join( QLatin1Char( '\n' ) );
	} else if ( !loaded ) {
		// Only a FAILED open forgets. A `.lodm` took the branch above and is
		// already armed with its one card; forgetting here wiped it, and the
		// window opened empty with no message to say why.
		ImpostorChunk::forget();
	}

	/* A GENERATED DOCUMENT IS NOT A MODIFIED ONE (2026-09-09).
	 *
	 * The .btd and .lodl routes above do not PARSE a document, they BUILD one, and
	 * building it fires NifModel::dataChanged, which is wired to setWindowModified
	 * (this file, the constructor).  So a terrain document was born dirty: closing
	 * it -- or quitting a headless render of it -- asked whether to save changes
	 * that nobody had made, to a file the save path refuses to write anyway
	 * (NifSkope::save() sends .btd and .lodl to Save As so a game file is never
	 * overwritten with foreign bytes).
	 *
	 * As generated IS as loaded here, exactly as it already is for the starter
	 * scene above, so the stack is cleared and marked clean before anyone is told
	 * the document is ready.  A later real edit dirties it again through the same
	 * signal, so the prompt still protects actual work.
	 */
	if ( loaded && nif && nif->undoStack
		&& ( f.suffix().compare( QLatin1String( "btd" ), Qt::CaseInsensitive ) == 0
			|| f.suffix().compare( QLatin1String( "lodl" ), Qt::CaseInsensitive ) == 0
			|| f.suffix().compare( QLatin1String( "lodi" ), Qt::CaseInsensitive ) == 0
			|| f.suffix().compare( QLatin1String( "lodh" ), Qt::CaseInsensitive ) == 0 ) ) {
		nif->undoStack->clear();
		nif->undoStack->setClean();
		setWindowModified( false );
	}
	// Wave 165F: .lodh uses the unified Left Editor node structure (Header | Blocks | Files) directly --
	// no separate HLOD Inspector dock tab.
	if ( dLodh ) {
		dLodh->hide();
		if ( lodhInspector )
			lodhInspector->clear();
	}
	perfMark( "loadFromFile (views detached)" );
	CellSpeed::mark( "back in the loader" );   // lane SPEED1

	emit completeLoading( loaded, fname );
	perfMark( "completeLoading consumers" );
	CellSpeed::mark( "views rebuilt (completeLoading)" );
	// lane FARLIGHTMAP1: a whole-map walk opens its next cell in this window (one launch, many cells)
	if ( const int walk = farLightWalkStep( fname, loaded ); walk != FarLightWalkOff )
		QTimer::singleShot( 0, this, [this, walk, fname]() { if ( walk == FarLightWalkNext ) loadFile( fname ); else qApp->exit( walk ); } );
	if ( const int step = CellSpeed::reopenStep( fname ); step >= 0 )   // lane SPEED1: measurement only
		QTimer::singleShot( 5000, this, [this, step, fname]() { if ( step ) loadFile( fname ); else qApp->quit(); } );
	// reframe on the new contents, after the scene has been rebuilt
	if ( loaded && ogl )
		ogl->setOrientation( ogl->viewState(), true );

	//if ( loaded ) {
	//	filehash = fileChecksum( fname, QCryptographicHash::Md5 );
	//
	//	checkFile( f, filehash );
	//}
}

bool NifSkope::save()
{
	// Assure file path is absolute
	// If not absolute, it is loaded from a BSA
	QFileInfo curFile( currentFile );
	if ( !curFile.isAbsolute() ) {
		return saveAsDlg();
	}

	// A document generated FROM a .btd is a NIF; writing it over the terrain
	// database it came from would destroy a game file with foreign bytes.
	if ( curFile.suffix().compare( QLatin1String( "btd" ), Qt::CaseInsensitive ) == 0
		|| curFile.suffix().compare( QLatin1String( "lodl" ), Qt::CaseInsensitive ) == 0
		|| curFile.suffix().compare( QLatin1String( "lodi" ), Qt::CaseInsensitive ) == 0
		|| curFile.suffix().compare( QLatin1String( "lodh" ), Qt::CaseInsensitive ) == 0 )
		return saveAsDlg();

	return saveFile( currentFile );
}


//! Opens website links using the QAction's tooltip text
void NifSkope::openURL()
{
	// Note: This method may appear unused but this slot is
	//	utilized in the nifskope.ui file.

	if ( !sender() )
		return;

	QAction * aURL = qobject_cast<QAction *>( sender() );
	if ( !aURL )
		return;

	// Sender is an action, grab URL from tooltip
	QUrl URL(aURL->toolTip());
	if ( !URL.isValid() )
		return;

	QDesktopServices::openUrl( URL );
}


/*
 *	SelectIndexCommand
 *		Manages cycling between previously selected indices like a browser Back/Forward button
 */

SelectIndexCommand::SelectIndexCommand( NifSkope * wnd, const QModelIndex & cur, const QModelIndex & prev )
{
	nifskope = wnd;

	curIdx = cur;
	prevIdx = prev;
}

void SelectIndexCommand::redo()
{
	nifskope->select( curIdx );
}

void SelectIndexCommand::undo()
{
	nifskope->select( prevIdx );
}


//! Application-wide debug and warning message handler
void NifSkope::MessageOutput( QtMsgType type, const QMessageLogContext & context, const QString & str )
{
	switch ( type ) {
	case QtDebugMsg:
		fprintf( stderr, "[Debug] %s\n", qPrintable( str ) );
		break;
	case QtWarningMsg:
		fprintf( stderr, "[Warning] %s\n", qPrintable( str ) );
		fflush( stderr );	// lane FLYFIX1: stderr is buffered now; a warning is on disk before anything else happens
		Message::message( qApp->activeWindow(), str, &context, QMessageBox::Warning );
		break;
	case QtCriticalMsg:
		fprintf( stderr, "[Critical] %s\n", qPrintable( str ) );
		fflush( stderr );
		Message::message( qApp->activeWindow(), str, &context, QMessageBox::Critical );
		break;
	case QtFatalMsg:
		fprintf( stderr, "[Fatal] %s\n", qPrintable( str ) ), wwStderrPumpDrain();
		fflush( stderr );
		break;
	case QtInfoMsg:
		fprintf( stderr, "[Info] %s\n", qPrintable( str ) );
		break;
	}
}


static QTranslator * mTranslator = nullptr;

//! Sets application locale and loads translation files
void NifSkope::SetAppLocale( QLocale curLocale )
{
	QDir directory( QApplication::applicationDirPath() );

	if ( !directory.cd( "lang" ) ) {
#ifdef Q_OS_LINUX
	if ( !directory.cd( "/usr/share/nifskope/lang" ) ) {}
#endif
	}

	QString fileName = directory.filePath( "NifSkope_" ) + curLocale.name();

	if ( !QFile::exists( fileName + ".qm" ) )
		fileName = directory.filePath( "NifSkope_" ) + curLocale.name().section( '_', 0, 0 );

	if ( !QFile::exists( fileName + ".qm" ) ) {
		if ( mTranslator ) {
			qApp->removeTranslator( mTranslator );
			delete mTranslator;
			mTranslator = nullptr;
		}
	} else {
		if ( !mTranslator ) {
			mTranslator = new QTranslator();
			qApp->installTranslator( mTranslator );
		}

		(void) mTranslator->load( fileName );
	}

	QLocale::setDefault( QLocale::C );
}

void NifSkope::sltLocaleChanged()
{
	SetAppLocale( cfg.locale );

	QMessageBox mb( QMessageBox::Information, "NifSkope",
	                tr( "NifSkope must be restarted for this setting to take full effect." ),
	                QMessageBox::Ok | QMessageBox::Default, qApp->activeWindow()
	);
	mb.setIconPixmap( QPixmap( ":/res/nifskope.png" ) );
	mb.exec();

	// TODO: Retranslate dynamically
	//ui->retranslateUi( this );
}


void NifSkope::migrateSettings() const
{
	// Load current NifSkope settings
	QSettings settings;
	// Load pre-1.2 NifSkope settings
	QSettings cfg1_1( "NifTools", "NifSkope" );
	// Load NifSkope 1.2 settings
	QSettings cfg1_2( "NifTools", "NifSkope 1.2" );

	// Current version strings
	QString curVer = NIFSKOPE_VERSION;
	QString curQtVer = QT_VERSION_STR;
	QString curDisplayVer = NifSkopeVersion::rawToDisplay( NIFSKOPE_VERSION, true );

	// New Install, no need to migrate anything
	if ( !settings.value( "Version" ).isValid() && !cfg1_1.value( "version" ).isValid() ) {
		// QSettings constructor creates an empty folder, so clear it.
		cfg1_1.clear();

		// Set version values
		settings.setValue( "Version", curVer );
		settings.setValue( "Qt Version", curQtVer );
		settings.setValue( "Display Version", curDisplayVer );

		return;
	}

	QString prevVer = curVer;
	QString prevQtVer = settings.value( "Qt Version" ).toString();
	QString prevDisplayVer = settings.value( "Display Version" ).toString();

	// Set full granularity for version comparisons
	NifSkopeVersion::setNumParts( 7 );

	// Test migration lambda
	//	Note: Sets value of prevVer
	auto testMigration = [&prevVer]( QSettings & migrateFrom, const char * migrateTo ) {
		if ( migrateFrom.value( "version" ).isValid() && !migrateFrom.value( "migrated" ).isValid() ) {
			prevVer = migrateFrom.value( "version" ).toString();

			NifSkopeVersion tmp( prevVer );
			if ( tmp < migrateTo )
				return true;
		}
		return false;
	};

	// Migrate lambda
	//	Using a QHash of registry keys (stored in version.h), migrates from one version to another.
	auto migrate = []( QSettings & migrateFrom, QSettings & migrateTo, const QHash<QString, QString> & migration ) {
		QHash<QString, QString>::const_iterator i;
		for ( i = migration.begin(); i != migration.end(); ++i ) {
			QVariant val = migrateFrom.value( i.key() );

			if ( val.isValid() ) {
				migrateTo.setValue( i.value(), val );
			}
		}

		migrateFrom.setValue( "migrated", true );
	};

	// NOTE: These set `prevVer` and must come before setting `oldVersion`
	bool migrateFrom1_1 = testMigration( cfg1_1, "1.2.0" );
	bool migrateFrom1_2 = testMigration( cfg1_2, "2.0" );

	if ( !migrateFrom1_1 && !migrateFrom1_2 ) {
		prevVer = settings.value( "Version" ).toString();
	}

	NifSkopeVersion oldVersion( prevVer );
	NifSkopeVersion newVersion( curVer );

	// Check NifSkope Version
	//	Assure full granularity here
	NifSkopeVersion::setNumParts( 7 );
	if ( oldVersion != newVersion ) {

		// Migrate from 1.1.x to 1.2
		if ( migrateFrom1_1 ) {
			qDebug() << "Migrating from 1.1 to 1.2";
			migrate( cfg1_1, cfg1_2, migrateTo1_2 );
		}

		// Migrate from 1.2.x to 2.0
		if ( migrateFrom1_2 ) {
			qDebug() << "Migrating from 1.2 to 2.0";
			migrate( cfg1_2, settings, migrateTo2_0 );
		}

		// Set new Version
		settings.setValue( "Version", curVer );

		if ( prevDisplayVer != curDisplayVer )
			settings.setValue( "Display Version", curDisplayVer );

		// Migrate to new Settings
		if ( oldVersion <= NifSkopeVersion( "2.0.dev1" ) ) {
			qDebug() << "Migrating to new Settings";

			// Remove old keys

			settings.remove( "FSEngine" );
			settings.remove( "Render Settings" );
			settings.remove( "Settings/Language" );
			settings.remove( "Settings/Startup Version" );
		}
	}

#ifdef QT_NO_DEBUG
	// Check Qt Version
	if ( curQtVer != prevQtVer ) {
		// Check all keys and delete all QByteArrays
		// to prevent portability problems between Qt versions
		QStringList keys = settings.allKeys();

		for ( const auto& key : keys ) {
			if ( getQVariantMetaType( settings.value( key ) ) == QMetaType::QByteArray ) {
				qDebug() << "Removing Qt version-specific settings" << key
					<< "while migrating settings from previous version";
				settings.remove( key );
			}
		}

		settings.setValue( "Qt Version", curQtVer );
	}
#endif
}

bool NifSkope::batchProcessFiles(
	const QStringList & fileList, bool (*processFunc)( NifModel *, void * ), void * processFuncData )
{
	qsizetype	n = fileList.size();
	if ( n < 1 || !processFunc )
		return true;

	QDialog	dlg;
	QLabel *	lb = new QLabel( &dlg );
	lb->setText( QString( "Processing file %1..." ).arg( fileList.first() ) );
	QProgressBar *	pb = new QProgressBar( &dlg );
	pb->setMinimum( 0 );
	pb->setMaximum( int( n ) );
	QPushButton *	cb = new QPushButton( "Cancel", &dlg );
	QGridLayout *	grid = new QGridLayout;
	dlg.setLayout( grid );
	grid->addWidget( lb, 0, 0, 1, 3 );
	grid->addWidget( pb, 1, 0, 1, 3 );
	grid->addWidget( cb, 2, 1, 1, 1 );
	QObject::connect( cb, &QPushButton::clicked, &dlg, &QDialog::reject );
	dlg.setModal( true );
	dlg.setResult( QDialog::Accepted );
	dlg.show();

	NifModel *	tmpNif = nullptr;
	bool	noErrors = true;
	for ( qsizetype i = 0; i < n; i++ ) {
		const QString &	filePath = fileList[i];
		lb->setText( QString( "Processing file %1..." ).arg( filePath ) );
		try {
			QCoreApplication::processEvents();
			if ( dlg.result() == QDialog::Rejected )
				return false;

			QString	fileName( QDir::fromNativeSeparators( filePath ) );
			tmpNif = new NifModel();
			tmpNif->setBatchProcessingMode( true );
			{
				QFile	f( fileName );
				if ( !f.open( QIODevice::ReadOnly ) )
					throw NifSkopeError( "error opening file" );
				std::string	tmp( fileName.toStdString() );
				tmpNif->load( f, tmp.c_str() );
			}
			if ( !tmpNif->getMessages().isEmpty() )
				throw NifSkopeError( "error parsing NIF data" );

			QCoreApplication::processEvents();
			if ( dlg.result() == QDialog::Rejected )
				return false;

			bool	saveFlag = processFunc( tmpNif, processFuncData );
			tmpNif->setBatchProcessingMode( false );

			QCoreApplication::processEvents();
			if ( dlg.result() == QDialog::Rejected )
				return false;

			if ( saveFlag ) {
				QFile	f( fileName );
				if ( !f.open( QIODevice::WriteOnly ) )
					throw NifSkopeError( "error opening file" );
				tmpNif->save( f );
			}

			delete tmpNif;
			tmpNif = nullptr;
		} catch ( std::exception & e ) {
			if ( tmpNif ) {
				delete tmpNif;
				tmpNif = nullptr;
			}
			if ( QMessageBox::critical( this, "NifSkope error",
										QString( "Error processing '%1': %2. Continue?" ).arg( filePath ).arg( e.what() ),
										QMessageBox::Yes | QMessageBox::No ) != QMessageBox::Yes ) {
				return false;
			}
			noErrors = false;
		}
		pb->setValue( int( i + 1 ) );
	}

	return noErrors;
}

void NifSkope::playAnimationLooped()
{
	for ( QAction * a : { ui->aAnimate, ui->aAnimLoop, ui->aAnimPlay } )
		if ( a && a->isCheckable() && !a->isChecked() )
			a->trigger();
}
