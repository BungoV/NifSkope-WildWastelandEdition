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

#include "spellbook.h"
#include "model/kfmmodel.h"
#include "model/nifmodel.h"
#include "model/nifproxymodel.h"
#include "model/undocommands.h"
#include "ui/widgets/valueedit.h"
#include "ui/widgets/nifcheckboxlist.h"
#include "qt5compat.hpp"
#include "ui/wwglyphs.h"
#include "wwskin.h"

#include <QItemDelegate> // Inherited
#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QGuiApplication>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QListView>
#include <QMessageBox>
#include <QTimer>
#include <QToolTip>


//! @file nifdelegate.cpp NifDelegate

extern void qt_format_text( const QFont & font, const QRectF & _r,
                            int tf, const QString & str, QRectF * brect,
                            int tabstops, int * tabarray, int tabarraylen,
                            QPainter * painter );

class NifDelegate final : public QItemDelegate
{
	SpellBookPtr book;
	//! Reference-column drag state (diff mode). A press arms the drag; only
	//! after the cursor moves past the start-drag distance does it become
	//! one (a plain click just selects the row — it never applies). Item
	//! views don't route mouse-move to editorEvent, so a short timer tracks
	//! the cursor instead (same pattern as the hover-out operator menus).
	QPersistentModelIndex wwRefPress;
	QPoint wwRefPressGlobal;
	bool wwRefDragging = false;
	NifValue wwRefDragValue;
	QString wwRefGhostText;
	QTimer * wwRefGhostTimer = nullptr;
	//! the view the drag started in. The DROP is finished from the tracking
	//! timer, not editorEvent: item views only route a mouse release to the
	//! delegate when it lands on the PRESSED cell, and a drag by definition
	//! releases somewhere else.
	QPointer<QAbstractItemView> wwRefView;
	//! frameless floating label as the drag ghost — a QToolTip re-shows (and
	//! fades) on every reposition, which read as shimmering; this one is
	//! created once and only ever move()d
	QLabel * wwRefGhost = nullptr;

	void armRefDrag( const QString & text )
	{
		wwRefGhostText = text;
		wwRefDragging = false;
		if ( !wwRefGhostTimer ) {
			wwRefGhostTimer = new QTimer( this );
			wwRefGhostTimer->setInterval( 16 );
			connect( wwRefGhostTimer, &QTimer::timeout, this, [this]() {
				// the button is up: finish the drop HERE. The view only routes
				// a release to editorEvent when it lands on the pressed cell,
				// so a real drag (released over a different cell) would never
				// be seen there.
				if ( !( QGuiApplication::mouseButtons() & Qt::LeftButton ) ) {
					if ( wwRefDragging && wwRefView && wwRefPress.isValid() ) {
						const QPoint vp = wwRefView->viewport()->mapFromGlobal( QCursor::pos() );
						if ( wwRefView->viewport()->rect().contains( vp ) ) {
							const QModelIndex di = wwRefView->indexAt( vp );
							if ( di.isValid() && di.column() == NifModel::ValueCol
								&& di.model() && di.model()->inherits( "NifModel" ) ) {
								applyValueToRow(
									static_cast<NifModel *>( const_cast<QAbstractItemModel *>( di.model() ) ),
									di, wwRefDragValue );
							}
						}
					}
					cancelRefDrag();
					return;
				}
				if ( !wwRefDragging
					&& ( QCursor::pos() - wwRefPressGlobal ).manhattanLength()
						> QApplication::startDragDistance() ) {
					wwRefDragging = true;
					if ( !wwRefGhost ) {
						wwRefGhost = new QLabel( nullptr,
							Qt::ToolTip | Qt::FramelessWindowHint );
						wwRefGhost->setAttribute( Qt::WA_TransparentForMouseEvents );
						wwRefGhost->setAttribute( Qt::WA_ShowWithoutActivating );
						wwRefGhost->setStyleSheet( QStringLiteral(
							"QLabel { background: #383838; color: #dddddd;"
							" border: 1px solid #303030; padding: 2px 6px; }" ) );
					}
					wwRefGhost->setText( wwRefGhostText );
					wwRefGhost->adjustSize();
					wwRefGhost->move( QCursor::pos() + QPoint( 18, 14 ) );
					wwRefGhost->show();
				}
				if ( wwRefDragging && wwRefGhost )
					wwRefGhost->move( QCursor::pos() + QPoint( 18, 14 ) );
			} );
		}
		wwRefGhostTimer->start();
	}

	void cancelRefDrag()
	{
		if ( wwRefGhostTimer )
			wwRefGhostTimer->stop();
		wwRefPress = QPersistentModelIndex();
		wwRefDragging = false;
		if ( wwRefGhost )
			wwRefGhost->hide();
	}

public:
	/*! Suppress the instant-spell icon in the Value column (WW).
	 *
	 *  The Block List is a block browser, not a field editor: every row's Value
	 *  cell resolves through buddy() to that block's Name, which in a Bethesda
	 *  file is a tStringIndex — so spEditStringIndex matched every single row and
	 *  drew its txt icon down the whole column, with a click on it opening a
	 *  string-index dialog nobody asked for. Block Details, where the icon marks
	 *  the few fields that have one, keeps it: the two views are handed their own
	 *  delegate instance.
	 */
	bool noInstantIcons = false;

	/*! Show a tStringIndex as the string alone, without the table index (WW).
	 *
	 *  Separate from the icon flag on purpose: they are unrelated concerns that
	 *  happen to share one caller, and keeping them apart is what lets each be
	 *  measured without the other.
	 */
	bool plainStringValues = false;

	/*! Paint column WwVisCol as the eye + see-through toggles (WW).
	 *
	 *  Block List only. The two views get their own delegate instance, and
	 *  Block Details hides that column anyway, so this is off there. */
	bool wwVisibilityColumn = false;

	NifDelegate( QObject * p, SpellBookPtr sb = 0, bool hideInstantIcons = false,
		bool plainStrings = false )
		: QItemDelegate( p ), book( sb ), noInstantIcons( hideInstantIcons ),
		  plainStringValues( plainStrings )
	{
	}

	~NifDelegate() override
	{
		delete wwRefGhost;	// top-level (parentless) ghost window
	}

	// ---- link rows: hover ↗ (jump) / ▾ (pick) glyphs -----------------------

	//! Resolve an index to (NifModel, source index, link value) when it is the
	//! Value cell of a Ref/Ptr row; returns nullptr otherwise.
	static NifModel * linkAt( const QAbstractItemModel * model, const QModelIndex & index,
		QModelIndex & sourceIndex, int & link )
	{
		if ( !index.isValid() || index.column() != NifModel::ValueCol )
			return nullptr;

		NifModel * nif = nullptr;
		sourceIndex = index;
		if ( model->inherits( "NifModel" ) ) {
			nif = static_cast<NifModel *>( const_cast<QAbstractItemModel *>( model ) );
		} else if ( model->inherits( "NifProxyModel" ) ) {
			auto proxy = static_cast<NifProxyModel *>( const_cast<QAbstractItemModel *>( model ) );
			nif = static_cast<NifModel *>( proxy->model() );
			sourceIndex = proxy->mapTo( index );
		}
		if ( !nif || !nif->isLink( sourceIndex ) )
			return nullptr;

		link = nif->getLink( sourceIndex );
		return nif;
	}

	static QRect pickGlyphRect( const QRect & cell )
	{
		return QRect( cell.right() - 17, cell.top(), 17, cell.height() );
	}

	static QRect jumpGlyphRect( const QRect & cell )
	{
		return QRect( cell.right() - 35, cell.top(), 17, cell.height() );
	}

	//! Write a dragged value onto the row under the drop, when the value
	//! types match (one undoable change; silently no-op otherwise).
	void applyValueToRow( NifModel * nif, const QModelIndex & index, const NifValue & v ) const
	{
		const NifItem * item = nif->getItem( index );
		if ( !item || item->valueType() != v.type() || v.type() == NifValue::tNone )
			return;
		QModelIndex vi = nif->itemToIndex( item, NifModel::ValueCol );
		if ( !vi.isValid() )
			return;
		ChangeValueCommand::createTransaction();
		nif->undoStack->push( new ChangeValueCommand( vi, item->value(), v, item->name(), nif ) );
	}

	//! ▾ popup: retarget the link to any type-compatible block (or None),
	//! as one undoable value change.
	void execLinkPickMenu( NifModel * nif, const QModelIndex & sourceIndex,
		QAbstractItemModel * viewModel, const QModelIndex & viewIndex, const QPoint & globalPos ) const
	{
		QVariant v = viewIndex.data( Qt::EditRole );
		if ( !v.canConvert<NifValue>() )
			return;
		NifValue nv = v.value<NifValue>();
		if ( nv.type() != NifValue::tLink && nv.type() != NifValue::tUpLink )
			return;

		const int currentLink = nif->getLink( sourceIndex );
		QString templ = nif->itemTempl( sourceIndex );
		if ( templ.isEmpty() || templ == QLatin1String( "TEMPLATE" ) )
			templ = QStringLiteral( "NiObject" );

		QMenu menu;
		QAction * aNone = menu.addAction( QObject::tr( "None" ) );
		aNone->setData( -1 );
		aNone->setCheckable( true );
		aNone->setChecked( currentLink < 0 );
		menu.addSeparator();

		for ( int b = 0; b < nif->getBlockCount(); b++ ) {
			QModelIndex iBlock = nif->getBlockIndex( b );
			if ( !iBlock.isValid() )
				continue;
			if ( !nif->blockInherits( iBlock, templ ) && nif->itemName( iBlock ) != templ )
				continue;
			QString label = QString::number( b ) + QLatin1String( " — " ) + nif->itemName( iBlock );
			QString bname = nif->get<QString>( iBlock, "Name" );
			if ( !bname.isEmpty() ) {
				if ( bname.size() > 40 )
					bname = bname.left( 37 ) + QLatin1String( "..." );
				label += QLatin1String( " \"" ) + bname + QLatin1Char( '"' );
			}
			QAction * a = menu.addAction( label );
			a->setData( b );
			a->setCheckable( true );
			a->setChecked( b == currentLink );
		}

		QAction * chosen = menu.exec( globalPos );
		if ( !chosen )
			return;
		const int target = chosen->data().toInt();
		if ( target == currentLink )
			return;

		nv.setLink( target, nullptr, nullptr );
		QVariant v2;
		v2.setValue( nv );
		const QString valueType = viewModel->sibling( viewIndex.row(), 0, viewIndex ).data().toString();
		ChangeValueCommand::createTransaction();
		nif->undoStack->push( new ChangeValueCommand( sourceIndex, v2, nv.toString(), valueType, nif ) );
		viewModel->setData( viewIndex, v2, Qt::EditRole );
	}

	virtual bool editorEvent( QEvent * event, QAbstractItemModel * model, const QStyleOptionViewItem & option, const QModelIndex & index ) override final
	{
		Q_ASSERT( event );
		Q_ASSERT( model );

		// Reference column (diff mode): dragging a reference value past the
		// start-drag distance picks it up (ghost follows the cursor); dropping
		// it on a row with a matching value type applies it there. A plain
		// click only selects the row — it never applies. Handled before the
		// editable guard (the column itself is read-only).
		if ( ( event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease )
			&& static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton
			&& model->inherits( "NifModel" ) ) {
			NifModel * nifm = static_cast<NifModel *>( model );
			if ( event->type() == QEvent::MouseButtonPress ) {
				if ( index.column() == NifModel::WwRefCol ) {
					const NifItem * srcItem = nifm->getItem( index );
					const auto it = nifm->diffRefValues.constFind( srcItem );
					if ( srcItem && it != nifm->diffRefValues.constEnd() ) {
						wwRefPress = QPersistentModelIndex( index );
						wwRefPressGlobal = QCursor::pos();
						wwRefDragValue = it.value();
						wwRefView = qobject_cast<QAbstractItemView *>(
							const_cast<QWidget *>( option.widget ) );
						armRefDrag( index.data( Qt::DisplayRole ).toString() );
						return true;	// swallowed; click-select is re-done on release
					}
				}
				cancelRefDrag();
			} else if ( wwRefPress.isValid() ) {
				// this only fires when the release lands back on the pressed
				// Reference cell (view routing); a real drag's drop is handled
				// by the tracking timer above
				const bool wasDrag = wwRefDragging;
				cancelRefDrag();
				if ( !wasDrag ) {
					// plain click: just select the row (the press was swallowed)
					if ( auto view = qobject_cast<QAbstractItemView *>(
							const_cast<QWidget *>( option.widget ) ) )
						view->setCurrentIndex( index.sibling( index.row(), 0 ) );
				}
				return true;
			}
		}

		// Ignore indices which are not editable
		//	since this QItemDelegate bypasses the flags.
		if ( !(model->flags( index ) & Qt::ItemIsEditable) )
			return false;

		switch ( event->type() ) {
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonRelease:

			// link-row hover glyphs: ↗ jumps to the linked block, ▾ opens the
			// retarget picker. Handled on release; the press still selects.
			if ( static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton ) {
				QModelIndex sourceIndex;
				int link = -1;
				NifModel * nif = linkAt( model, index, sourceIndex, link );
				if ( nif ) {
					const QPoint pos = static_cast<QMouseEvent *>(event)->pos();
					const bool onPick = pickGlyphRect( option.rect ).contains( pos );
					const bool onJump = jumpGlyphRect( option.rect ).contains( pos );
					if ( onPick || onJump ) {
						if ( event->type() == QEvent::MouseButtonRelease ) {
							if ( onPick ) {
								execLinkPickMenu( nif, sourceIndex, model, index,
									static_cast<QMouseEvent *>(event)->globalPosition().toPoint() );
							} else if ( link >= 0 && nif->isValidBlockNumber( link ) ) {
								// the delegate's parent is the NifSkope window
								QMetaObject::invokeMethod( parent(), "select",
									Q_ARG( QModelIndex, nif->getBlockIndex( link ) ) );
							}
						}
						return true;
					}
				}
			}

			if ( !noInstantIcons
			     && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton
			     && decoRect( option ).contains( static_cast<QMouseEvent *>(event)->pos() ) )
			{
				// Spell Icons in Value column
				SpellPtr spell = SpellBook::lookup( model->data( index, Qt::UserRole ).toString() );
				if ( spell && !spell->icon().isNull() ) {
					// Spell Icon click
					if ( event->type() == QEvent::MouseButtonRelease ) {
						NifModel * nif = nullptr;
						QModelIndex buddy = index;

						if ( model->inherits( "NifModel" ) ) {
							nif = static_cast<NifModel *>( model );
						} else if ( model->inherits( "NifProxyModel" ) ) {
							NifProxyModel * proxy = static_cast<NifProxyModel *>( model );
							nif = static_cast<NifModel *>( proxy->model() );
							buddy = proxy->mapTo( index );
						}

						// Cast Spell for icon which was clicked
						if ( nif && spell->isApplicable( nif, buddy ) ) {
							if ( book )
								book->cast( nif, buddy, spell );
							else
								spell->cast( nif, buddy );
						}
					}

					return true;
				}
			}

			break;
		case QEvent::MouseButtonDblClick:

			if ( static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton ) {
				if ( model->inherits( "NifModel" ) ) {
					NifModel *	nif = static_cast< NifModel * >( model );
					if ( nif->getBSVersion() >= 130 ) {
						const NifItem *	item = nif->getItem( index );
						for ( const NifItem * i = item; i; i = i->parent() ) {
							if ( i->isAbstract() && i->hasName( "Material" ) ) {
								if ( !nif->blockInherits( i, "BSShaderProperty" ) )
									break;
								const QString &	t = i->strType();
								if ( !( t == "BSLayeredMaterial" || t.startsWith( QLatin1StringView( "BSMaterialData" ) ) ) )
									continue;
								if ( !item->hasName( "Is Modified" ) || !nif->get<bool>( item ) ) {
									if ( !nif->get<bool>( i, "Is Modified" ) ) {
										if ( !item->hasName( "Is Modified" ) )
											nif->set<bool>( i, "Is Modified", true );
										QMessageBox::warning( nullptr, "NifSkope warning", QString( "Changes to material data are not saved automatically, use the spell 'Material/Save Edited Material...'" ) );
									}
									break;
								} else {
									if ( QMessageBox::question( nullptr, "NifSkope warning", QString( "Revert changes to material data?" ) ) == QMessageBox::Yes )
										break;
								}
								return true;
							}
						}
					}
				}

				QVariant v = model->data( index, Qt::EditRole );

				if ( v.canConvert<NifValue>() ) {
					NifValue nv = v.value<NifValue>();

					// Yes/No toggle for bool types
					if ( nv.type() == NifValue::tBool ) {
						int oldv = nv.get<int>( nullptr, nullptr );
						nv.set<int>( oldv ? 0 : 1, nullptr, nullptr );
						model->setData( index, nv.toVariant(), Qt::EditRole );
						return true;
					}
				}
			}

			break;
		default:
			break;
		}

		return false;
	}

	virtual void paint( QPainter * painter, const QStyleOptionViewItem & option, const QModelIndex & index ) const override final
	{
		/* THE BLOCK LIST'S VISIBILITY COLUMN, which replaced Summary.
		 *
		 * The same eye and see-through disc the Loaded-NIFs row strip carries,
		 * from the same drawing (WwGlyphs), over the same scene state — hidden
		 * here is Scene::hiddenNodes, exactly what H writes.
		 *
		 * Rows with nothing to draw get NOTHING: the model answers -1 for a
		 * field row, for the Header/Footer rows, and for any block that is not
		 * an NiAVObject, and a dead glyph is worse than an empty cell.
		 *
		 * Glyphs are right-aligned in the cell rather than left, because the
		 * column is the last section and stretches — left-aligned they would
		 * drift away from the scrollbar as the panel widened, and the strip they
		 * are copied from sits hard against the right edge of its row.
		 */
		if ( wwVisibilityColumn && index.isValid()
			&& index.column() == NifModel::wwVisColumn( index.model() ) ) {
			const int vis = index.data( WwVisFlagsRole ).toInt();
			// the row background still belongs to the row: selection colour,
			// drop target, greyed-out — all served through the model as usual
			QVariant bg = index.data( Qt::BackgroundRole );
			if ( bg.canConvert<QColor>() )
				painter->fillRect( option.rect, bg.value<QColor>() );
			else if ( option.state & QStyle::State_Selected )
				painter->fillRect( option.rect, option.palette.brush(
					( option.state & QStyle::State_Enabled ) ? QPalette::Normal : QPalette::Disabled,
					QPalette::Highlight ) );
			if ( vis < 0 )
				return;
			const bool visible = ( vis & 0x1 );
			const bool ghost = ( vis & 0x2 );
			// Inherited off an ancestor: the glyph reports the state but is
			// drawn muted, because clicking it here cannot change it — the
			// ancestor owns it, the same way Blender's outliner behaves.
			const bool inheritedVis = ( vis & 0x4 );
			const bool inheritedGhost = ( vis & 0x8 );
			const QColor lit( wwSkinColor( "accent" ) );
			const QColor dim( wwSkinColor( "textMuted" ) );
			painter->save();
			painter->setRenderHint( QPainter::Antialiasing, true );
			painter->setOpacity( inheritedVis ? 0.45 : 1.0 );
			WwGlyphs::drawEye( painter,
				QRectF( WwGlyphs::visSlotRect( option.rect, WwGlyphs::SlotVisible ) )
					.adjusted( 2, 2, -2, -2 ), visible, lit, dim );
			painter->setOpacity( inheritedGhost ? 0.45 : 1.0 );
			WwGlyphs::drawSeeThrough( painter,
				QRectF( WwGlyphs::visSlotRect( option.rect, WwGlyphs::SlotGhost ) )
					.adjusted( 3, 3, -3, -3 ), ghost, visible, lit, dim );
			painter->restore();
			return;
		}

		int namerole = (index.isValid() && index.column() == 0) ? Qt::DisplayRole : NifSkopeDisplayRole;

		QString text = index.data( namerole ).toString();

		/* Block List: the Value column IS the block's name, and nothing else.
		 *
		 * The model renders a tStringIndex as "Cube [1]", where the number is the
		 * index into the header's string table — real information in Block
		 * Details, where you are editing that field. In a list of blocks it reads
		 * as an id, and since every mesh called "Cube" shares one string it reads
		 * as an id that is WRONG: four different blocks all showing [1]. Resolved
		 * through the model rather than trimmed off the end, so a node genuinely
		 * named "Bone [1]" keeps its name.
		 */
		if ( plainStringValues && index.isValid() && index.column() != 0 ) {
			const QAbstractItemModel * m = index.model();
			const NifModel * nif = nullptr;
			QModelIndex src = index;
			if ( m && m->inherits( "NifModel" ) ) {
				nif = static_cast<const NifModel *>( m );
			} else if ( m && m->inherits( "NifProxyModel" ) ) {
				const NifProxyModel * p = static_cast<const NifProxyModel *>( m );
				nif = static_cast<const NifModel *>( p->model() );
				src = p->mapTo( index );
			}
			if ( nif && src.isValid() ) {
				if ( const NifItem * it = nif->getItem( nif->buddy( src ) ) )
					if ( it->valueType() == NifValue::tStringIndex )
						text = nif->resolveString( it );
			}
		}
		QVariant decoration = index.data( Qt::DecorationRole );
		QString deco = decoration.toString();
		QString user = noInstantIcons ? QString() : index.data( Qt::UserRole ).toString();
		QIcon icon = decoration.canConvert<QIcon>() ? qvariant_cast<QIcon>( decoration ) : QIcon();

		if ( !user.isEmpty() ) {
			// Find the icon for this Spell if one exists
			SpellPtr spell = SpellBook::lookup( user );
			if ( spell )
				icon = spell->icon();
		}

		QStyleOptionViewItem opt = option;

		QRect tRect = opt.rect;
		QRect dRect;

		if ( !icon.isNull() || !deco.isEmpty() ) {
			dRect = decoRect( opt );
			tRect = textRect( opt );
		}

		opt.state |= QStyle::State_Active;
		QPalette::ColorGroup cg = ( opt.state & QStyle::State_Enabled ) ? QPalette::Normal : QPalette::Disabled;

		// Color the field background if the value type is a color
		//	Otherwise normal behavior
		QVariant color = index.data( Qt::BackgroundRole );
		if ( color.canConvert<QColor>() ) {
			painter->fillRect( option.rect, color.value<QColor>() );
			// We painted our own background; drop the selected state so the base
			// drawDisplay() below doesn't repaint the text rect with the grey
			// highlight brush (which was hiding the multi-selection colour).
			opt.state &= ~QStyle::State_Selected;
		} else if ( option.state & QStyle::State_Selected )
			painter->fillRect( option.rect, option.palette.brush( cg, QPalette::Highlight ) );

		painter->save();
		// Honour a custom text colour (e.g. the object-mode selection highlight).
		// Set it on the palette too, since the base drawDisplay() picks the text
		// colour from opt.palette rather than the painter's pen.
		QVariant fg = index.data( Qt::ForegroundRole );
		if ( fg.canConvert<QColor>() ) {
			QColor fgc = fg.value<QColor>();
			painter->setPen( fgc );
			opt.palette.setColor( QPalette::Text, fgc );
			opt.palette.setColor( QPalette::HighlightedText, fgc );
		} else {
			painter->setPen( opt.palette.color( cg, opt.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text ) );
		}
		painter->setFont( opt.font );

		painter->save();
		painter->setClipRect( opt.rect, Qt::IntersectClip );
		if ( !icon.isNull() )
			icon.paint( painter, dRect );
		else if ( !deco.isEmpty() )
			painter->drawText( dRect, opt.decorationAlignment, deco );

		if ( !text.isEmpty() ) {
			drawDisplay( painter, opt, tRect, text );
			drawFocus( painter, opt, tRect );
		}
		painter->restore();

		// grey decoded suffix for flag fields ("14 — Hidden, Shadow")
		if ( index.column() == NifModel::ValueCol && !text.isEmpty() ) {
			QString summary = index.data( WwFlagSummaryRole ).toString();
			if ( !summary.isEmpty() ) {
				const int mainW = opt.fontMetrics.horizontalAdvance( text ) + 8;
				QRect sRect = tRect.adjusted( mainW, 0, -2, 0 );
				if ( sRect.width() > 24 ) {
					painter->setPen( QColor( 128, 128, 128 ) );
					painter->drawText( sRect, Qt::AlignLeft | Qt::AlignVCenter,
						opt.fontMetrics.elidedText(
							QStringLiteral( "— " ) + summary, Qt::ElideRight, sRect.width() ) );
				}
			}
		}

		// link rows: quiet hover glyphs at the right edge of the Value cell
		// (↗ jump to target, ▾ pick a new target). Invisible at rest.
		if ( opt.state & QStyle::State_MouseOver ) {
			QModelIndex sourceIndex;
			int link = -1;
			if ( linkAt( index.model(), index, sourceIndex, link ) ) {
				const QRect pickR = pickGlyphRect( opt.rect );
				const QRect jumpR = jumpGlyphRect( opt.rect );
				// backfill so the glyphs stay legible over long value text
				QColor bg = ( opt.state & QStyle::State_Selected )
					? opt.palette.color( cg, QPalette::Highlight )
					: opt.palette.color( cg, ( opt.features & QStyleOptionViewItem::Alternate )
						? QPalette::AlternateBase : QPalette::Base );
				painter->fillRect( link >= 0 ? jumpR.united( pickR ) : pickR, bg );
				painter->setPen( QColor( 154, 154, 154 ) );
				if ( link >= 0 )
					painter->drawText( jumpR, Qt::AlignCenter, QStringLiteral( "↗" ) );
				painter->drawText( pickR, Qt::AlignCenter, QStringLiteral( "▾" ) );
			}
		}

		painter->restore();
	}

	QSize sizeHint( const QStyleOptionViewItem & option, const QModelIndex & index ) const override final
	{
		QString text = index.data( NifSkopeDisplayRole ).toString();
		auto height = option.fontMetrics.lineSpacing() * (text.count( QLatin1Char( '\n' ) ) + 1);
		// Increase height by 25%
		height *= 1.25;

		return {option.fontMetrics.horizontalAdvance( text ), int( height )};
	}

	QWidget * createEditor( QWidget * parent, const QStyleOptionViewItem &, const QModelIndex & index ) const override final
	{
		if ( !index.isValid() )
			return nullptr;

		QVariant v  = index.data( Qt::EditRole );
		QWidget * w = 0;

		if ( v.canConvert<NifValue>() ) {
			NifValue nv = v.value<NifValue>();

			if ( nv.isCount() && index.column() == NifModel::ValueCol ) {
				NifValue::EnumType type = NifValue::enumType( index.sibling( index.row(), NifModel::TypeCol ).data( NifSkopeDisplayRole ).toString() );

				if ( type == NifValue::eFlags ) {
					w = new NifCheckBoxList( parent );
				} else if ( type == NifValue::eDefault ) {
					QComboBox * c = new QComboBox( parent );
					w = c;
					c->setEditable( true );
				}
			}

			if ( !w && ValueEdit::canEdit( nv.type() ) )
				w = new ValueEdit( parent );
		} else if ( getQVariantMetaType( v ) == QMetaType::QString ) {
			QLineEdit * le = new QLineEdit( parent );
			le->setFrame( false );
			w = le;
		}

		if ( w )
			w->installEventFilter( const_cast<NifDelegate *>( this ) );

		return w;
	}

	void setEditorData( QWidget * editor, const QModelIndex & index ) const override final
	{
		ValueEdit * vedit = qobject_cast<ValueEdit *>( editor );
		QComboBox * cedit = qobject_cast<QComboBox *>( editor );
		QLineEdit * ledit = qobject_cast<QLineEdit *>( editor );
		QVariant v = index.data( Qt::EditRole );

		if ( vedit && v.canConvert<NifValue>() ) {
			vedit->setValue( v.value<NifValue>() );
		} else if ( cedit && v.canConvert<NifValue>() && v.value<NifValue>().isCount() ) {
			cedit->clear();
			QString t = index.sibling( index.row(), NifModel::TypeCol ).data( NifSkopeDisplayRole ).toString();
			const NifValue::EnumOptions & eo = NifValue::enumOptionData( t );
			quint32 value = v.value<NifValue>().toCount( nullptr, nullptr );
			QMapIterator<quint32, QPair<QString, QString> > it( eo.o );

			if ( eo.t == NifValue::eDefault && t.endsWith( QLatin1StringView("HavokMaterial") ) ) {
				// sort Havok material enumerations alphabetically instead of by CRC32 hash value
				QMap<QString, bool> matNames;
				while ( it.hasNext() ) {
					it.next();
					matNames.insert( it.value().first, ( value == it.key() ) );
				}
				for ( auto i = matNames.cbegin(); i != matNames.cend(); i++ )
					cedit->addItem( i.key(), i.value() );

			} else {
				while ( it.hasNext() ) {
					it.next();
					bool ok = false;

					if ( eo.t == NifValue::eFlags ) {
						cedit->addItem( it.value().first, ok = ( value & ( 1 << it.key() ) ) );
					} else {
						cedit->addItem( it.value().first, ok = ( value == it.key() ) );
					}
				}
			}

			cedit->setEditText( NifValue::enumOptionName( t, value ) );

			if ( eo.t == NifValue::eFlags ) {
				// Using setCurrentIndex on bitflag enums causes the QComboBox
				// to break when only one option is selected. It returns something
				// other than -1 and in doing so checked option's UI is inactive.
				// See: https://github.com/niftools/nifskope/issues/51
				cedit->setCurrentIndex( -1 );
			} else {
				cedit->setCurrentIndex( cedit->findText( NifValue::enumOptionName( t, value ) ) );
			}


		} else if ( ledit ) {
			ledit->setText( v.toString() );
		}
	}

	void setModelData( QWidget * editor, QAbstractItemModel * model, const QModelIndex & index ) const override final
	{
		Q_ASSERT( model );
		ValueEdit * vedit = qobject_cast<ValueEdit *>( editor );
		QComboBox * cedit = qobject_cast<QComboBox *>( editor );
		QLineEdit * ledit = qobject_cast<QLineEdit *>( editor );
		QVariant v;

		if ( vedit ) {
			v.setValue( vedit->getValue() );

			// Value is unchanged, do not push to Undo Stack or call setData()
			if ( v == index.data( Qt::EditRole ) )
				return;

			if ( model->inherits( "NifModel" ) ) {
				auto valueType = model->sibling( index.row(), 0, index ).data().toString();

				ChangeValueCommand::createTransaction();
				auto nif = static_cast<NifModel *>(model);
				nif->undoStack->push( new ChangeValueCommand( index, v, vedit->getValue().toString(), valueType, nif ) );
			}

			model->setData( index, v, Qt::EditRole );
		} else if ( cedit ) {
			QString t  = index.sibling( index.row(), NifModel::TypeCol ).data( NifSkopeDisplayRole ).toString();
			QVariant v = index.data( Qt::EditRole );
			bool ok;
			quint32 x = NifValue::enumOptionValue( t, cedit->currentText(), &ok );

			if ( !ok )
				x = cedit->currentText().toUInt();

			if ( v.canConvert<NifValue>() ) {
				NifValue nv = v.value<NifValue>();
				nv.setCount( x, nullptr, nullptr );
				v.setValue( nv );

				// Value is unchanged, do not push to Undo Stack or call setData()
				if ( v == index.data( Qt::EditRole ) )
					return;

				if ( model->inherits( "NifModel" ) ) {
					auto valueType = model->sibling( index.row(), 0, index ).data().toString();

					auto nif = static_cast<NifModel *>(model);
					nif->undoStack->push( new ToggleCheckBoxListCommand( index, v, valueType, nif ) );
				}

				model->setData( index, v, Qt::EditRole );
			}
		} else if ( ledit ) {
			v.setValue( ledit->text() );
			model->setData( index, v, Qt::EditRole );
		}
	}

	QRect decoRect( const QStyleOptionViewItem & opt ) const
	{
		/* Left edge, but vertically CENTRED in the row.
		 *
		 * This used to anchor at opt.rect.topLeft(), which pins the icon to the top
		 * of the row. Rows are taller than the 16px decoration - 20px in the Block
		 * List - so every icon sat (20-16)/2 = 2px high while the text beside it
		 * centred itself, which is exactly how it looked: consistently a couple of
		 * pixels above where it belonged.
		 *
		 * Centring rather than hardcoding an offset, so it stays right whatever the
		 * row height and decoration size work out to (font size, DPI, style).
		 */
		QRect r( opt.rect.topLeft(), opt.decorationSize );
		r.moveTop( opt.rect.top() + ( opt.rect.height() - r.height() ) / 2 );
		return r;
	}

	QRect textRect( const QStyleOptionViewItem & opt ) const
	{
		return QRect( QPoint( opt.rect.x() + opt.decorationSize.width(), opt.rect.y() ),
		              QSize( opt.rect.width() - opt.decorationSize.width(), opt.rect.height() )
		);
	}
};

QAbstractItemDelegate * NifModel::createDelegate( QObject * parent, SpellBookPtr book,
	bool hideInstantIcons, bool plainStringValues, bool visibilityColumn )
{
	auto * delegate = new NifDelegate( parent, book, hideInstantIcons, plainStringValues );
	delegate->wwVisibilityColumn = visibilityColumn;
	// readable from outside without exporting the class: which view got which
	// behaviour is the whole claim, and a harness can check it
	delegate->setProperty( "wwNoInstantIcons", hideInstantIcons );
	delegate->setProperty( "wwPlainStringValues", plainStringValues );
	delegate->setProperty( "wwVisibilityColumn", visibilityColumn );
	return delegate;
}

QAbstractItemDelegate * KfmModel::createDelegate( QObject * p )
{
	return new NifDelegate( p );
}
