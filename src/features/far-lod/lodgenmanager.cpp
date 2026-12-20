/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "lodbfile.h"
#include "wwswitch.h"	// the WW_* switch store
#include "lodgen.h"
#include "lodgenchunkpass.h"
#include "lodgengpu.h"
#include "lodgenparallel.h"
#include "lodgenlayout.h"
#include "lodgenloadorder.h"
#include "nativeemit.h"
#include "features/far-lod/lodmfile.h"
#include "features/far-lod/lodoccluder.h"
#include "features/far-lod/lodmeshlet.h"
#include "features/far-lod/lodcdlod.h"
#include "features/far-lod/lodmiptail.h"
#include "features/far-lod/lodenvprobe.h"
#include "features/far-lod/lodsdf.h"
#include "features/far-lod/lodifile.h"
#include "features/far-lod/lodpak.h"
#include "features/far-lod/loddep.h"
#include "features/far-lod/lodbundle.h"
#include "features/far-lod/lodpolish.h"
#include "gl/glproperty.h"
#include "glview.h"
#include "esmdata.h"
#include "gamemanager.h"
#include "nifskope.h"
#include "model/nifmodel.h"
#include "spellbook.h"
#include "wwskin.h"
#include "ui/widgets/wwnumberfield.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QProgressBar>
#include <QStyle>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStorageInfo>
#include <QTimer>
#include <QVBoxLayout>
#include <QButtonGroup>
#include <QDebug>
#include <QDockWidget>
#include <QHBoxLayout>
#include <QMainWindow>
#include <QMenu>
#include <QFileInfo>
#include <QPainter>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>

#include <QElapsedTimer>

#include <atomic>
#include <functional>
#include <thread>

#include "lodtfile.h"

// The World LOD manager (docs/LODGEN_PLAN.md "Where it lives"): the GUI face over the lodgen generators.

namespace
{

//! An ordered list you drag to reorder - the block list's drag, which is what bungo asked the mod priority to
//! reuse - accepting drops from the file manager of whatever it is a list of.
class OrderedPathList final : public QListWidget
{
public:
	OrderedPathList( QWidget * parent, const QStringList & suffixes, bool acceptFolders )
		: QListWidget( parent ), okSuffixes( suffixes ), folders( acceptFolders )
	{
		setSelectionMode( QAbstractItemView::SingleSelection );
		setDragDropMode( QAbstractItemView::InternalMove );
		setDefaultDropAction( Qt::MoveAction );
		setAcceptDrops( true );
	}

	bool accepts( const QString & f ) const
	{
		if ( folders && QFileInfo( f ).isDir() )
			return true;
		for ( const QString & s : okSuffixes )
			if ( f.endsWith( s, Qt::CaseInsensitive ) )
				return true;
		return false;
	}

protected:
	bool ourUrls( const QMimeData * mime ) const
	{
		if ( !mime->hasUrls() )
			return false;
		for ( const QUrl & u : mime->urls() )
			if ( accepts( u.toLocalFile() ) )
				return true;
		return false;
	}

	void dragEnterEvent( QDragEnterEvent * e ) override
	{
		if ( ourUrls( e->mimeData() ) )
			e->acceptProposedAction();
		else
			QListWidget::dragEnterEvent( e );
	}

	void dragMoveEvent( QDragMoveEvent * e ) override
	{
		if ( ourUrls( e->mimeData() ) )
			e->acceptProposedAction();
		else
			QListWidget::dragMoveEvent( e );
	}

	void dropEvent( QDropEvent * e ) override
	{
		if ( ourUrls( e->mimeData() ) ) {
			for ( const QUrl & u : e->mimeData()->urls() ) {
				const QString f = u.toLocalFile();
				if ( accepts( f ) )
					addItem( f );
			}
			e->acceptProposedAction();
		} else {
			QListWidget::dropEvent( e );
		}
	}

private:
	QStringList okSuffixes;
	bool folders;
};

//! Top-down map of the worldspace, one rectangle per cell, painted by bake state. North is up.
class LodgenProgressMap final : public QWidget
{
public:
	enum State : quint8 { Pending = 0, Scanned, Level3, Level2, Level1, Fine, Chunk, Failed };

	explicit LodgenProgressMap( QWidget * parent ) : QWidget( parent )
	{
		setObjectName( QStringLiteral( "LodgenProgressMap" ) );
		setMinimumSize( 160, 160 );
		setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Expanding );
		setToolTip( tr( "The worldspace from above, north up. Cells fill in as they bake:\n"
			"grey = not yet, blue = scanned, deepening green = each finer LOD level,\n"
			"gold = an object/terrain chunk landed, red = failed." ) );
		repaintTimer.setInterval( 40 );
		repaintTimer.setSingleShot( true );
		connect( &repaintTimer, &QTimer::timeout, this, [this]() { update(); } );
	}

	void setWorld( int minX, int minY, int maxX, int maxY )
	{
		x0 = minX; y0 = minY;
		cw = qMax( 0, maxX - minX + 1 );
		ch = qMax( 0, maxY - minY + 1 );
		state.assign( size_t( cw ) * size_t( ch ), Pending );
		label.clear();
		schedule();
	}
	void clearWorld()
	{
		cw = ch = 0;
		state.clear();
		schedule();
	}
	void setLabel( const QString & s ) { label = s; schedule(); }
	QSize sizeHint() const override { return QSize( 112, 112 ); }

	//! a whole cell row (pass one)
	void markRow( int row, State st )
	{
		if ( row < 0 || row >= ch )
			return;
		for ( int x = 0; x < cw; x++ )
			raise( x, row, st );
		schedule();
	}
	//! a level-L block at (i, j): cells [i<<L, (i+1)<<L) x [j<<L, (j+1)<<L)
	void markLevel( int L, int i, int j, State st )
	{
		const int n = 1 << L;
		for ( int y = j * n; y < ( j + 1 ) * n; y++ )
			for ( int x = i * n; x < ( i + 1 ) * n; x++ )
				raise( x, y, st );
		schedule();
	}
	//! a dim x dim chunk whose south-west cell is (cx, cy) in WORLD cells
	void markChunk( int dim, int cx, int cy, State st )
	{
		for ( int y = cy - y0; y < cy - y0 + dim; y++ )
			for ( int x = cx - x0; x < cx - x0 + dim; x++ )
				raise( x, y, st );
		schedule();
	}
	int cellsDone( State atLeast ) const
	{
		int n = 0;
		for ( quint8 v : state )
			if ( v >= atLeast && v != Failed )
				n++;
		return n;
	}

protected:
	void paintEvent( QPaintEvent * ) override
	{
		QPainter p( this );
		p.setRenderHint( QPainter::Antialiasing, true );
		const QRectF outerRect = QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 );
		p.setPen( Qt::NoPen );
		p.setBrush( QColor( wwSkinColor( "bgTree" ) ) );
		p.drawRoundedRect( outerRect, 3.0, 3.0 );
		if ( cw <= 0 || ch <= 0 ) {
			p.setPen( QColor( wwSkinColor( "textMuted" ) ) );
			p.drawText( rect(), Qt::AlignCenter, tr( "pick a worldspace to see it here" ) );
			p.setPen( QColor( wwSkinColor( "borderCard" ) ) );
			p.setBrush( Qt::NoBrush );
			p.drawRoundedRect( outerRect, 3.0, 3.0 );
			return;
		}
		// fit the cell grid into the widget, keep the aspect, centre it
		const int pad = 4;
		const int labelBand = label.isEmpty() ? 0 : 22;
		const double sx = double( width() - 2 * pad ) / cw;
		const double sy = double( height() - 2 * pad - labelBand ) / ch;
		const double s = qMax( 0.01, qMin( sx, sy ) );
		const double ox = ( width() - s * cw ) * 0.5;
		const double oy = pad + ( height() - 2 * pad - labelBand - s * ch ) * 0.5;
		static const QColor colours[8] = {
			QColor( 62, 62, 66 ),      // Pending
			QColor( 58, 78, 110 ),     // Scanned
			QColor( 46, 96, 78 ),      // Level3
			QColor( 56, 122, 86 ),     // Level2
			QColor( 72, 150, 96 ),     // Level1
			QColor( 96, 184, 110 ),    // Fine
			QColor( 214, 176, 64 ),    // Chunk
			QColor( 190, 60, 50 )      // Failed
		};
		p.setPen( Qt::NoPen );
		for ( int y = 0; y < ch; y++ ) {
			// row 0 is SOUTH; the map is north-up, so it goes at the bottom
			const double top = oy + s * ( ch - 1 - y );
			for ( int x = 0; x < cw; x++ ) {
				p.setBrush( colours[state[size_t( y ) * cw + size_t( x )] & 7] );
				p.drawRect( QRectF( ox + s * x, top, qMax( 1.0, s - ( s > 3 ? 0.5 : 0 ) ),
					qMax( 1.0, s - ( s > 3 ? 0.5 : 0 ) ) ) );
			}
		}
		p.setPen( QColor( wwSkinColor( "borderCard" ) ) );
		p.setBrush( Qt::NoBrush );
		p.drawRect( QRectF( ox, oy, s * cw, s * ch ) );
		p.drawRoundedRect( outerRect, 3.0, 3.0 );
		if ( !label.isEmpty() ) {
			p.setPen( QColor( wwSkinColor( "textMuted" ) ) );
			p.drawText( QRect( 0, height() - 20, width(), 16 ), Qt::AlignCenter, label );
		}
	}

private:
	void raise( int x, int y, State st )
	{
		if ( x < 0 || y < 0 || x >= cw || y >= ch )
			return;
		quint8 & v = state[size_t( y ) * cw + size_t( x )];
		if ( st == Failed || v < quint8( st ) )
			v = quint8( st );
	}
	void schedule()
	{
		if ( !repaintTimer.isActive() )
			repaintTimer.start();
	}
	int x0 = 0, y0 = 0, cw = 0, ch = 0;
	std::vector<quint8> state;
	QString label;
	QTimer repaintTimer;
};

//! A collapsible sub-panel with its check box in the header - Blender's panel with a toggle in its title. The
//! arrow folds the body; the box is the setting.
class LodgenSection final : public QWidget
{
public:
	LodgenSection( QCheckBox * check, const QString & key, bool expandedByDefault, QWidget * parent )
		: QWidget( parent ), settingsKey( QStringLiteral( "LodGeneration/expanded/" ) + key )
	{
		setObjectName( QStringLiteral( "Lodgen" ) + key + QStringLiteral( "Section" ) );
		auto * v = new QVBoxLayout( this );
		v->setContentsMargins( 0, 0, 0, 0 );
		v->setSpacing( 4 );
		auto * header = new QHBoxLayout();
		header->setContentsMargins( 0, 0, 0, 0 );
		header->setSpacing( 2 );
		arrow = new QToolButton( this );
		arrow->setObjectName( QStringLiteral( "Lodgen" ) + key + QStringLiteral( "Expander" ) );
		arrow->setAutoRaise( true );
		arrow->setFixedSize( 16, 16 );
		arrow->setToolTip( tr( "Show or hide this output's settings" ) );
		header->addWidget( arrow, 0 );
		header->addWidget( check, 1 );
		headerRow = header;
		v->addLayout( header );
		bodyWidget = new QWidget( this );
		bodyWidget->setObjectName( QStringLiteral( "Lodgen" ) + key + QStringLiteral( "Body" ) );
		v->addWidget( bodyWidget );
		open = QSettings().value( settingsKey, expandedByDefault ).toBool();
		apply();
		connect( arrow, &QToolButton::clicked, this, [this]() {
			open = !open;
			QSettings().setValue( settingsKey, open );
			apply();
		} );
	}
	QWidget * body() const { return bodyWidget; }
	bool isOpen() const { return open; }

	//! A SECOND check in the header row, of which exactly one is shown at a time.
	void addHeaderCheck( QCheckBox * alt )
	{
		if ( headerRow && alt )
			headerRow->addWidget( alt, 1 );
	}

private:
	void apply()
	{
		bodyWidget->setVisible( open );
		arrow->setArrowType( open ? Qt::DownArrow : Qt::RightArrow );
	}
	QHBoxLayout * headerRow = nullptr;
	QToolButton * arrow = nullptr;
	QWidget * bodyWidget = nullptr;
	QString settingsKey;
	bool open = true;
};

//! The LOD Generation workspace panel:
//! What it replaces: a modal "World LOD Generator" dialog.
class LodgenPanel final : public QWidget
{
public:
	explicit LodgenPanel( NifSkope * win, QWidget * parent = nullptr )
		: QWidget( parent ), skope( win )
	{
		setObjectName( QStringLiteral( "LodgenPanel" ) );
		// The house style, not a form of its own:
		// The first build of this panel had group-box titles for sections, plain Qt spin boxes for every
		// number, selectors in their default chrome, two settings to a row and the explanation of each output
		// after a dash in its label.
		auto * outer = new QVBoxLayout( this );
		outer->setContentsMargins( 0, 0, 0, 0 );
		outer->setSpacing( 0 );
		auto * sidePanel = new QFrame( this );
		sidePanel->setObjectName( QStringLiteral( "LodgenBody" ) );
		sidePanel->setStyleSheet( QStringLiteral(
			"QFrame#LodgenBody { background: transparent; border: none; }" ) );
		auto * sideLay = new QVBoxLayout( sidePanel );
		sideLay->setContentsMargins( 6, 6, 6, 6 );
		sideLay->setSpacing( 0 );
		outer->addWidget( sidePanel, 1 );

		splitter = new QSplitter( Qt::Vertical, sidePanel );
		splitter->setObjectName( QStringLiteral( "LodgenSplitter" ) );
		splitter->setChildrenCollapsible( false );
		splitter->setHandleWidth( 6 );
		splitter->setStyleSheet( QStringLiteral(
			"QSplitter#LodgenSplitter::handle:vertical { background: transparent; height: 6px; }" ) );
		sideLay->addWidget( splitter, 1 );

		scroll = new QScrollArea( splitter );
		scroll->setObjectName( QStringLiteral( "LodgenSettingsScroll" ) );
		scroll->setWidgetResizable( true );
		scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		scroll->setFrameShape( QFrame::NoFrame );
		scroll->setStyleSheet( QStringLiteral( "QScrollArea#LodgenSettingsScroll { background: %1; border: none; }" )
			.arg( wwSkinColor( "bgPanel" ) ) );
		auto * page = new QWidget( scroll );
		page->setObjectName( QStringLiteral( "LodgenSettingsPage" ) );
		page->setMinimumWidth( 0 );
		page->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
		page->setStyleSheet( QStringLiteral( "QWidget#LodgenSettingsPage { background: %1; }" )
			.arg( wwSkinColor( "bgPanel" ) ) );
		auto * layout = new QVBoxLayout( page );
		layout->setContentsMargins( 0, 0, 6, 6 );
		layout->setSpacing( 6 );
		scroll->setWidget( page );
		splitter->addWidget( scroll );
		QSettings settings;

		auto makeCard = [layout, page]( const QString & title, QVBoxLayout *& outLay ) -> QFrame * {
			auto * card = new QFrame( page );
			card->setObjectName( QStringLiteral( "Card" ) );
			card->setMinimumWidth( 0 );
			card->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
			auto * cl = new QVBoxLayout( card );
			cl->setContentsMargins( 6, 6, 6, 6 );
			cl->setSpacing( 6 );
			auto * hdr = new QLabel( title, card );
			hdr->setObjectName( QStringLiteral( "GroupTitle" ) );
			cl->addWidget( hdr );
			layout->addWidget( card );
			outLay = cl;
			return card;
		};

		// THE 2026-09-12 RULINGS REACH A PANEL THAT HAS ALREADY BEEN SAVED.
		if ( !settings.value( QStringLiteral( "LodGeneration/defaults1Applied" ), false ).toBool() ) {
			struct Moved { const char * key; double was, now; };
			static const Moved moved[] = {
				{ "landHex",         0.0, 256.0 },	// bungo's pick, panel (c)
				{ "landWarp",        0.0, 341.0 },
				{ "landMipBias",     0.0,  -0.22 },
				{ "landGuide",       0.0,   5.0 },	// off -> flat warp
				{ "roadGroundPaint", 1.0,   0.0 },	// the verge is not road
			};
			int moveds = 0, kept = 0;
			for ( const Moved & m : moved ) {
				const QString k = QStringLiteral( "LodGeneration/" ) + QLatin1String( m.key );
				if ( !settings.contains( k ) )
					continue;			// absent: the row's own new default is what it reads
				const double v = settings.value( k ).toDouble();
				if ( qAbs( v - m.was ) <= 1.0e-6 ) {
					settings.setValue( k, m.now );
					moveds++;
				} else {
					kept++;			// his own number, untouched
				}
			}
			settings.setValue( QStringLiteral( "LodGeneration/defaults1Applied" ), true );
			if ( moveds || kept )
				qDebug() << "LOD Generation: 2026-09-12 defaults applied to" << moveds
					<< "saved rows," << kept << "left as they were set";
		}
		// The same once-only sweep for the water bodies: they are ON by default now, and a panel saved before
		// holds the old default `false` for the row.
		if ( !settings.value( QStringLiteral( "LodGeneration/water1Applied" ), false ).toBool() ) {
			const QString k = QStringLiteral( "LodGeneration/waterBodies" );
			if ( settings.contains( k ) && !settings.value( k ).toBool() )
				settings.setValue( k, true );
			settings.setValue( QStringLiteral( "LodGeneration/water1Applied" ), true );
		}

		// One label | field grid per section, the field column stretching so every value is the same width;
		// `indent` sets a sub-form under its parent check box.
		struct Form
		{
			QGridLayout * g = nullptr;
			int row = 0;
			QLabel * add( QWidget * parent, const QString & label, QWidget * field, Qt::Alignment align = Qt::Alignment() )
			{
				auto * l = new QLabel( label, parent );
				l->setWordWrap( true );
				if ( field ) {
					field->setMinimumWidth( 0 );
					if ( auto * cb = qobject_cast<QComboBox *>( field ) ) {
						cb->setSizeAdjustPolicy( QComboBox::AdjustToMinimumContentsLengthWithIcon );
						cb->setMinimumContentsLength( 8 );
						cb->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
					} else if ( qobject_cast<QLineEdit *>( field ) ) {
						field->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
					} else if ( auto * lbl = qobject_cast<QLabel *>( field ) ) {
						lbl->setWordWrap( true );
						lbl->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
					} else {
						field->setSizePolicy( QSizePolicy::Ignored, field->sizePolicy().verticalPolicy() );
					}
				}
				QWidget * placed = field;
				if ( auto * sb = qobject_cast<QSpinBox *>( field ) ) {
					sb->setButtonSymbols( QAbstractSpinBox::NoButtons );
					sb->setAlignment( Qt::AlignRight );
					sb->setFixedWidth( 60 );
					auto * host = new QWidget( parent );
					auto * hl = new QHBoxLayout( host );
					hl->setContentsMargins( 0, 0, 0, 0 );
					hl->setSpacing( 6 );
					auto * sl = new QSlider( Qt::Horizontal, host );
					sl->setRange( sb->minimum(), sb->maximum() );
					sl->setSingleStep( qMax( 1, sb->singleStep() ) );
					sl->setValue( sb->value() );
					sl->setToolTip( sb->toolTip() );
					sl->setEnabled( sb->isEnabled() );
					QObject::connect( sl, &QSlider::valueChanged, sb, &QSpinBox::setValue );
					QObject::connect( sb, qOverload<int>( &QSpinBox::valueChanged ), sl, &QSlider::setValue );
					class SyncEnableFilter final : public QObject {
					public:
						QPointer<QWidget> dst;
						SyncEnableFilter( QWidget * src, QWidget * d ) : QObject( src ), dst( d ) {}
						bool eventFilter( QObject * o, QEvent * ev ) override {
							if ( ev->type() == QEvent::EnabledChange && dst && o->isWidgetType() )
								dst->setEnabled( static_cast<QWidget *>( o )->isEnabled() );
							return false;
						}
					};
					sb->installEventFilter( new SyncEnableFilter( sb, sl ) );
					hl->addWidget( sl, 1 );
					hl->addWidget( sb, 0 );
					placed = host;
				} else if ( auto * dsb = qobject_cast<QDoubleSpinBox *>( field ) ) {
					dsb->setButtonSymbols( QAbstractSpinBox::NoButtons );
					dsb->setAlignment( Qt::AlignRight );
					dsb->setFixedWidth( 60 );
					auto * host = new QWidget( parent );
					auto * hl = new QHBoxLayout( host );
					hl->setContentsMargins( 0, 0, 0, 0 );
					hl->setSpacing( 6 );
					auto * sl = new QSlider( Qt::Horizontal, host );
					const double step = dsb->singleStep() > 0.0 ? dsb->singleStep() : 0.01;
					const double span = dsb->maximum() - dsb->minimum();
					const int steps = qBound( 1, int( qRound( span / step ) ), 10000 );
					sl->setRange( 0, steps );
					const auto toSl = [dsb, steps]( double v ) {
						const double s = dsb->maximum() - dsb->minimum();
						return s > 0.0 ? qBound( 0, int( qRound( ( v - dsb->minimum() ) * steps / s ) ), steps ) : 0;
					};
					sl->setValue( toSl( dsb->value() ) );
					sl->setToolTip( dsb->toolTip() );
					sl->setEnabled( dsb->isEnabled() );
					QObject::connect( sl, &QSlider::valueChanged, dsb, [dsb, steps]( int iv ) {
						const double v = dsb->minimum() + ( dsb->maximum() - dsb->minimum() ) * double( iv ) / double( steps );
						if ( qAbs( dsb->value() - v ) > 1e-6 )
							dsb->setValue( v );
					} );
					QObject::connect( dsb, qOverload<double>( &QDoubleSpinBox::valueChanged ), sl, [sl, toSl]( double v ) {
						QSignalBlocker blk( sl );
						sl->setValue( toSl( v ) );
					} );
					class SyncEnableFilterD final : public QObject {
					public:
						QPointer<QWidget> dst;
						SyncEnableFilterD( QWidget * src, QWidget * d ) : QObject( src ), dst( d ) {}
						bool eventFilter( QObject * o, QEvent * ev ) override {
							if ( ev->type() == QEvent::EnabledChange && dst && o->isWidgetType() )
								dst->setEnabled( static_cast<QWidget *>( o )->isEnabled() );
							return false;
						}
					};
					dsb->installEventFilter( new SyncEnableFilterD( dsb, sl ) );
					hl->addWidget( sl, 1 );
					hl->addWidget( dsb, 0 );
					placed = host;
				}
				g->addWidget( l, row, 0, align );
				g->addWidget( placed, row++, 1 );
				return l;
			}
			void span( QWidget * w ) { g->addWidget( w, row++, 0, 1, 2 ); }
		};
		const int labelW = 124;		// compact label column so fields + action buttons never clip
		auto form = [labelW]( int indent ) {
			Form f;
			f.g = new QGridLayout();
			f.g->setContentsMargins( indent, 0, 0, 0 );
			f.g->setHorizontalSpacing( 6 );
			f.g->setVerticalSpacing( 6 );
			f.g->setColumnMinimumWidth( 0, qMax( 60, labelW - indent ) );
			f.g->setColumnStretch( 1, 1 );
			return f;
		};
		// a path field with its browse button, as one value
		auto browseHost = [this, page]( QLineEdit * edit, const QString & title ) {
			auto * host = new QWidget( page );
			host->setMinimumWidth( 0 );
			host->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
			edit->setMinimumWidth( 0 );
			edit->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
			auto * h = new QHBoxLayout( host );
			h->setContentsMargins( 0, 0, 0, 0 );
			h->setSpacing( 3 );
			h->addWidget( edit, 1 );
			h->addWidget( browseDirButton( host, edit, title ), 0 );
			return host;
		};

		// THE EXTRA ROWS' FIVE MAKERS bungo: "They should all be configurable in the gen menu".
		auto xReg = [this]( const QString & key, QWidget * field, const QVariant & dflt, QLabel * label ) {
			extras.insert( key, WwExtraRow{ field, dflt } );
			if ( label )
				extraLabels.insert( key, label );
		};
		// a fractional number: drag to scrub, click to type (wwMakeScrubField
		// also guards the wheel, so a scroll over it does not change it)
		auto xD = [this, page, &settings, &xReg]( Form & f, const char * name, const QString & key,
				const QString & label, double dflt, double lo, double hi, int dec, double step,
				const QString & tip ) {
			auto * w = new QDoubleSpinBox( page );
			w->setObjectName( QLatin1String( name ) );
			w->setRange( lo, hi );
			w->setDecimals( dec );
			w->setSingleStep( step );
			w->setValue( settings.value( QStringLiteral( "LodGeneration/" ) + key, dflt ).toDouble() );
			w->setToolTip( tip );
			wwMakeScrubField( w );
			xReg( key, w, dflt, f.add( page, label, w ) );
		};
		// a whole number
		auto xI = [this, page, &settings, &xReg]( Form & f, const char * name, const QString & key,
				const QString & label, int dflt, int lo, int hi, const QString & tip ) {
			auto * w = new QSpinBox( page );
			w->setObjectName( QLatin1String( name ) );
			w->setRange( lo, hi );
			w->setValue( settings.value( QStringLiteral( "LodGeneration/" ) + key, dflt ).toInt() );
			w->setToolTip( tip );
			wwMakeScrubField( w );
			xReg( key, w, dflt, f.add( page, label, w ) );
		};
		// a one-of-several selector; the item DATA is what the run reads
		auto xC = [this, page, &settings, &xReg]( Form & f, const char * name, const QString & key,
				const QString & label, int dflt, const QList<QPair<QString, int>> & items,
				const QString & tip ) {
			auto * w = new QComboBox( page );
			w->setObjectName( QLatin1String( name ) );
			for ( const QPair<QString, int> & it : items )
				w->addItem( it.first, it.second );
			const int idx = w->findData( settings.value( QStringLiteral( "LodGeneration/" ) + key, dflt ).toInt() );
			w->setCurrentIndex( idx < 0 ? qMax( 0, w->findData( dflt ) ) : idx );
			w->setToolTip( tip );
			wwGuardWheel( w );
			xReg( key, w, dflt, f.add( page, label, w ) );
		};
		// a ticked box, Blender's kind: the whole row is the box and its words
		auto xB = [this, page, &settings, &xReg]( Form & f, const char * name, const QString & key,
				const QString & label, bool dflt, const QString & tip ) {
			auto * w = new QCheckBox( label, page );
			w->setObjectName( QLatin1String( name ) );
			w->setChecked( settings.value( QStringLiteral( "LodGeneration/" ) + key, dflt ).toBool() );
			w->setToolTip( tip );
			xReg( key, w, dflt, nullptr );
			f.span( w );
		};
		// a folder, with the same browse button every other folder row has
		auto xP = [this, page, &settings, &xReg, &browseHost]( Form & f, const char * name, const QString & key,
				const QString & label, const QString & dflt, const QString & tip, bool folder ) {
			auto * w = new QLineEdit( settings.value( QStringLiteral( "LodGeneration/" ) + key, dflt ).toString(), page );
			w->setObjectName( QLatin1String( name ) );
			w->setPlaceholderText( dflt.isEmpty() ? tr( "optional" ) : dflt );
			w->setToolTip( tip );
			xReg( key, w, dflt, f.add( page, label, folder ? browseHost( w, label ) : static_cast<QWidget *>( w ) ) );
		};

		// ---- Source ---------------------------------------------------------
		/* bungo, 2026-09-06: "in nifskope in lod baker, we can toggle either
		 * specified bake, where we select our plugins, archives or loose files
		 * and their order, or we select a MO2 automatic bake, loaded list that
		 * is already configured in MO2 with the order of plugins, files and
		 * what overwrites what on load known." One selector, two shapes of the
		 * same section - the list is yours to order, or it is MO2's and read
		 * only. Both read MOD ORGANIZER'S way: the LAST entry wins. */
		QVBoxLayout * srcLay = nullptr;
		makeCard( tr( "Source" ), srcLay );
		Form src = form( 0 );
		sourceBox = new QComboBox( page );
		sourceBox->setObjectName( QStringLiteral( "LodgenSourceBox" ) );
		sourceBox->addItem( tr( "Specified" ), 0 );
		sourceBox->addItem( tr( "Mod Organizer 2" ), 1 );
		sourceBox->addItem( tr( "Mod Organizer 2 profile" ), 2 );
		{
			const int saved = settings.value( QStringLiteral( "LodGeneration/source" ), 0 ).toInt();
			sourceBox->setCurrentIndex( ( saved == 1 || saved == 2 ) ? saved : 0 );
		}
		sourceBox->setToolTip( tr( "Where the world and its assets come from. Specified is the lists below, in\n"
			"your order. Mod Organizer 2 takes the profile's enabled plugins and their\n"
			"archives from the virtual Data folder NifSkope was launched into - add\n"
			"NifSkope to Mod Organizer's executable list, the way FO4Edit is added.\n"
			"Mod Organizer 2 profile reads a profile's modlist.txt and plugins.txt off\n"
			"disk, with no Mod Organizer running: each plugin from its own mod folder, the\n"
			"enabled mods stacked in its priority order, disabled mods left out." ) );
		wwGuardWheel( sourceBox );
		src.add( page, tr( "Mode" ), sourceBox );

		// THE PROFILE, OFF DISK. The same reader as the command line's --mo2-profile / --mo2-mods
		// (lodgenLoadOrderFromMo2), so the panel and a scripted bake resolve one load order the same way.
		mo2ProfileEdit = new QLineEdit( page );
		mo2ProfileEdit->setObjectName( QStringLiteral( "LodgenMo2ProfileEdit" ) );
		{
			const QString p = settings.value( QStringLiteral( "LodGeneration/mo2Profile" ) ).toString();
			mo2ProfileEdit->setText( p );
		}
		mo2ProfileEdit->setPlaceholderText( tr( "the profile folder that holds modlist.txt" ) );
		mo2ProfileEdit->setToolTip( tr( "A Mod Organizer 2 profile folder (profiles\\<name>). Its modlist.txt orders\n"
			"the mods, the top line winning, and its plugins.txt lists the enabled plugins.\n"
			"Command line: --mo2-profile" ) );
		mo2ProfileHost = browseHost( mo2ProfileEdit, tr( "Mod Organizer 2 profile folder" ) );
		mo2ProfileLabel = src.add( page, tr( "Profile" ), mo2ProfileHost );
		mo2ModsEdit = new QLineEdit( settings.value( QStringLiteral( "LodGeneration/mo2Mods" ) ).toString(), page );
		mo2ModsEdit->setObjectName( QStringLiteral( "LodgenMo2ModsEdit" ) );
		mo2ModsEdit->setPlaceholderText( tr( "the instance's mods folder" ) );
		mo2ModsEdit->setToolTip( tr( "The Mod Organizer 2 instance's mods folder. Empty = the mods folder two\n"
			"levels above the profile, where Mod Organizer keeps it.\n"
			"Command line: --mo2-mods" ) );
		mo2ModsHost = browseHost( mo2ModsEdit, tr( "Mod Organizer 2 mods folder" ) );
		mo2ModsLabel = src.add( page, tr( "Mods folder" ), mo2ModsHost );
		for ( QLineEdit * e : { mo2ProfileEdit, mo2ModsEdit } )
			connect( e, &QLineEdit::textChanged, this, [this]( const QString & ) {
				if ( mo2DiskMode() )
					applySource( false );
			} );

		pluginList = new OrderedPathList( page,
			{ QStringLiteral( ".esm" ), QStringLiteral( ".esp" ), QStringLiteral( ".esl" ) }, false );
		pluginList->setObjectName( QStringLiteral( "LodgenPluginList" ) );
		pluginList->setMinimumWidth( 0 );
		pluginList->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
		pluginList->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		pluginList->setTextElideMode( Qt::ElideMiddle );
		pluginList->setMaximumHeight( 48 );
		{
			const QStringList saved = settings.value( QStringLiteral( "LodGeneration/plugins" ) ).toStringList();
			if ( !saved.isEmpty() ) {
				pluginList->addItems( saved );
			} else {
				// Wave 305: Discover installed game master via GameManager instead of hardcoded developer path
				const QString fo4Data = Game::GameManager::data( Game::FALLOUT_4 );
				const QString fo76Data = Game::GameManager::data( Game::FALLOUT_76 );
				if ( !fo4Data.isEmpty() && QFileInfo::exists( fo4Data + QStringLiteral( "/Fallout4.esm" ) ) )
					pluginList->addItem( QDir::cleanPath( fo4Data + QStringLiteral( "/Fallout4.esm" ) ) );
				else if ( !fo76Data.isEmpty() && QFileInfo::exists( fo76Data + QStringLiteral( "/SeventySix.esm" ) ) )
					pluginList->addItem( QDir::cleanPath( fo76Data + QStringLiteral( "/SeventySix.esm" ) ) );
			}
		}
		pluginList->setToolTip( tr(
			"The .esm / .esp / .esl files that describe the world, in load order -\n"
			"a later file's version of a record wins. Drop files here or use +.\n"
			"A plugin's masters must be listed above it." ) );
		auto * pluginHost = new QWidget( page );
		{
			auto * h = new QHBoxLayout( pluginHost );
			h->setContentsMargins( 0, 0, 0, 0 );
			h->setSpacing( 3 );
			h->addWidget( pluginList, 1 );
			auto * col = new QVBoxLayout();
			col->setSpacing( 3 );
			const QString sqBtnQss = QStringLiteral(
				"QToolButton { background: %1; border: 1px solid %2; border-radius: 3px; color: %3; padding: 0px; }"
				"QToolButton:hover { background: %4; }"
				"QToolButton:pressed { background: %5; }" )
				.arg( wwSkinColor( "bgBtn" ), wwSkinColor( "borderBtn" ), wwSkinColor( "text" ),
					wwSkinColor( "bgBtnHover" ), wwSkinColor( "bgBtnDown" ) );
			auto * addBtn = new QToolButton( pluginHost );
			addBtn->setText( QStringLiteral( "+" ) );
			addBtn->setFixedSize( 24, 24 );
			addBtn->setStyleSheet( sqBtnQss );
			addBtn->setToolTip( tr( "Add plugins" ) );
			auto * delBtn = new QToolButton( pluginHost );
			delBtn->setText( QStringLiteral( "\u2212" ) );
			delBtn->setFixedSize( 24, 24 );
			delBtn->setStyleSheet( sqBtnQss );
			delBtn->setToolTip( tr( "Remove the selected plugin" ) );
			col->addWidget( addBtn );
			col->addWidget( delBtn );
			col->addStretch();
			h->addLayout( col );
			pluginButtons = { addBtn, delBtn };
			connect( addBtn, &QToolButton::clicked, this, [this]() {
				const QStringList files = QFileDialog::getOpenFileNames( this,
					tr( "Add plugins" ), QString(), QStringLiteral( "Plugins (*.esm *.esp *.esl)" ) );
				for ( const QString & f : files )
					pluginList->addItem( f );
			} );
			connect( delBtn, &QToolButton::clicked, this, [this]() { delete pluginList->currentItem(); } );
			for ( auto sig : { &QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved } )
				connect( pluginList->model(), sig, this, [this]() { scheduleWorldspaceRefresh(); } );
			connect( pluginList->model(), &QAbstractItemModel::rowsMoved, this,
				[this]() { scheduleWorldspaceRefresh(); } );
		}
		pluginLabel = src.add( page, tr( "Plugins" ), pluginHost, Qt::AlignTop );

		// The mods themselves: folders and archives, the same drag list, the same rule. bungo: "For a
		// specified bake, we can use the nif block list dragging system for reordering mod priority ...
		resourceList = new OrderedPathList( page,
			{ QStringLiteral( ".ba2" ), QStringLiteral( ".bsa" ) }, true );
		resourceList->setObjectName( QStringLiteral( "LodgenResourceList" ) );
		resourceList->setMinimumWidth( 0 );
		resourceList->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
		resourceList->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		resourceList->setTextElideMode( Qt::ElideMiddle );
		resourceList->setFixedHeight( 78 );
		resourceList->addItems( settings.value( QStringLiteral( "LodGeneration/resources" ) ).toStringList() );
		resourceList->setToolTip( tr(
			"Mod folders and .ba2 / .bsa archives the meshes, textures and materials come\n"
			"from, in Mod Organizer's order: the LAST row overrides the ones above it.\n"
			"A loose file beats an archive wherever the archive sits in the list, as in the\n"
			"game. The game's own Data folder is read underneath them all. Drop folders or\n"
			"archives here, or use the buttons." ) );
		resourceHost = new QWidget( page );
		{
			auto * h = new QHBoxLayout( resourceHost );
			h->setContentsMargins( 0, 0, 0, 0 );
			h->setSpacing( 3 );
			h->addWidget( resourceList, 1 );
			auto * col = new QVBoxLayout();
			col->setSpacing( 3 );
			const QString sqBtnQss = QStringLiteral(
				"QToolButton { background: %1; border: 1px solid %2; border-radius: 3px; color: %3; padding: 0px; }"
				"QToolButton:hover { background: %4; }"
				"QToolButton:pressed { background: %5; }" )
				.arg( wwSkinColor( "bgBtn" ), wwSkinColor( "borderBtn" ), wwSkinColor( "text" ),
					wwSkinColor( "bgBtnHover" ), wwSkinColor( "bgBtnDown" ) );
			auto * addDirBtn = new QToolButton( resourceHost );
			addDirBtn->setObjectName( QStringLiteral( "LodgenResourceAddFolder" ) );
			addDirBtn->setText( QStringLiteral( "+" ) );
			addDirBtn->setFixedSize( 24, 24 );
			addDirBtn->setStyleSheet( sqBtnQss );
			addDirBtn->setToolTip( tr( "Add a mod folder" ) );
			auto * addBa2Btn = new QToolButton( resourceHost );
			addBa2Btn->setObjectName( QStringLiteral( "LodgenResourceAddArchive" ) );
			{
				QPixmap pm( 28, 28 );
				pm.setDevicePixelRatio( 2.0 );
				pm.fill( Qt::transparent );
				QPainter p( &pm );
				p.setRenderHint( QPainter::Antialiasing, true );
				const QColor ink( wwSkinColor( "text" ) );
				p.setPen( QPen( ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ) );
				p.setBrush( Qt::NoBrush );
				// Compact monochrome archive box with lid + handle
				p.drawRoundedRect( QRectF( 2.0, 2.5, 10.0, 2.5 ), 0.8, 0.8 );
				p.drawRoundedRect( QRectF( 2.5, 5.0, 9.0, 6.5 ), 0.8, 0.8 );
				p.drawLine( QPointF( 5.5, 7.8 ), QPointF( 8.5, 7.8 ) );
				p.end();
				addBa2Btn->setIcon( QIcon( pm ) );
			}
			addBa2Btn->setIconSize( QSize( 14, 14 ) );
			addBa2Btn->setFixedSize( 24, 24 );
			addBa2Btn->setStyleSheet( sqBtnQss );
			addBa2Btn->setToolTip( tr( "Add an archive (.ba2 / .bsa)" ) );
			auto * delResBtn = new QToolButton( resourceHost );
			delResBtn->setText( QStringLiteral( "\u2212" ) );
			delResBtn->setFixedSize( 24, 24 );
			delResBtn->setStyleSheet( sqBtnQss );
			delResBtn->setToolTip( tr( "Remove the selected resource" ) );
			col->addWidget( addDirBtn );
			col->addWidget( addBa2Btn );
			col->addWidget( delResBtn );
			col->addStretch();
			h->addLayout( col );
			connect( addDirBtn, &QToolButton::clicked, this, [this]() {
				const QString d = QFileDialog::getExistingDirectory( this, tr( "Add a mod folder" ) );
				if ( !d.isEmpty() )
					resourceList->addItem( d );
			} );
			connect( addBa2Btn, &QToolButton::clicked, this, [this]() {
				const QStringList files = QFileDialog::getOpenFileNames( this,
					tr( "Add archives" ), QString(), QStringLiteral( "Archives (*.ba2 *.bsa)" ) );
				for ( const QString & f : files )
					resourceList->addItem( f );
			} );
			connect( delResBtn, &QToolButton::clicked, this, [this]() { delete resourceList->currentItem(); } );
			for ( auto sig : { &QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved } )
				connect( resourceList->model(), sig, this, [this]() { refreshSummary(); } );
			connect( resourceList->model(), &QAbstractItemModel::rowsMoved, this,
				[this]() { refreshSummary(); } );
		}
		resourceLabel = src.add( page, tr( "Resources" ), resourceHost, Qt::AlignTop );

		//! Mod Organizer 2 profile: the resolved stack, read only, lowest first
		mo2StackList = new QListWidget( page );
		mo2StackList->setObjectName( QStringLiteral( "LodgenMo2StackList" ) );
		mo2StackList->setMinimumWidth( 0 );
		mo2StackList->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
		mo2StackList->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		mo2StackList->setTextElideMode( Qt::ElideMiddle );
		mo2StackList->setMaximumHeight( 48 );
		mo2StackList->setSelectionMode( QAbstractItemView::NoSelection );
		mo2StackList->setToolTip( tr( "Where the meshes, textures and materials come from, resolved from the\n"
			"profile: the game's Data folder first, then each enabled mod from the bottom\n"
			"of the mod list to the top, then overwrite. The LAST row overrides the ones\n"
			"above it and a loose file beats an archive. Disabled mods are not in it." ) );
		mo2StackLabel = src.add( page, tr( "Mod order" ), mo2StackList, Qt::AlignTop );

		//! what MO2 mode found, or why it found nothing
		sourceStatus = new QLabel( page );
		sourceStatus->setObjectName( QStringLiteral( "LodgenSourceStatus" ) );
		sourceStatus->setWordWrap( true );
		sourceStatus->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		src.span( sourceStatus );

		wsBox = new QComboBox( page );
		wsBox->setObjectName( QStringLiteral( "LodgenWorldspaceBox" ) );
		wsBox->setToolTip( tr( "Every worldspace the plugins define. Interiors are not worldspaces." ) );
		wwGuardWheel( wsBox );
		src.add( page, tr( "Worldspace" ), wsBox );
		connect( wsBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
			[this]( int ) { worldChanged(); } );

		/* No assets row. Meshes and textures come from the game's own folders
		 * and archives, as set under Settings > Resources - the same place the
		 * viewer reads them from. The first cut asked for an unpacked Data
		 * folder; bungo: "there's no point in that game data thing". */

		// The output is the MOD FOLDER itself - bungo's ask, made twice: the first cut wanted a Data path, the
		// second split it into a mods root and a name.
		outEdit = new QLineEdit( page );
		outEdit->setObjectName( QStringLiteral( "LodgenOutputEdit" ) );
		{
			QString out = settings.value( QStringLiteral( "LodGeneration/output" ) ).toString();
			if ( out.isEmpty() && QDir( QStringLiteral( "E:/Projects/Fallout 4 Mods/mods" ) ).exists() )
				out = QStringLiteral( "E:/Projects/Fallout 4 Mods/mods/Generated LOD" );
			outEdit->setText( out );
			outEdit->setCursorPosition( 0 );
		}
		outEdit->setPlaceholderText( tr( "the mod folder the files land in" ) );
		outEdit->setToolTip( tr( "A mod folder - in Mod Organizer, a folder under its mods folder; it is a Data\n"
			"folder. Under Fusion Shaders everything lands under one root,\n"
			"%1\\<worldspace>\\, with the shared impostor cards in %1\\Cards\\ and the\n"
			"far shadow heightmap in Textures\\Terrain\\. Under the stock engine chunks go to\n"
			"meshes\\terrain\\ and their sheets to textures\\terrain\\. A folder that does not\n"
			"exist yet is created when you generate; enable it in Mod Organizer afterwards." )
			.arg( lodgenFo4csFolderName() ) );
		src.add( page, tr( "Output mod" ), browseHost( outEdit, tr( "Output mod folder" ) ) );
		// THE ROOT, on the panel.
		outRootLabel = new QLabel( page );
		outRootLabel->setObjectName( QStringLiteral( "LodgenOutputRootLabel" ) );
		outRootLabel->setTextInteractionFlags( Qt::TextSelectableByMouse );
		outRootName = src.add( page, tr( "LOD root" ), outRootLabel );
		srcLay->addLayout( src.g );

		// ---- What to generate -----------------------------------------------
		QVBoxLayout * genLay = nullptr;
		makeCard( tr( "What to generate (Fusion Shaders)" ), genLay );
		{
			Form f = form( 0 );
			// Fusion Shaders ONLY: targetBox stays as a hidden 1-item widget for settings compatibility.
			targetBox = new QComboBox( page );
			targetBox->setObjectName( QStringLiteral( "LodgenTargetBox" ) );
			targetBox->addItem( tr( "Fusion Shaders" ), 0 );
			targetBox->setCurrentIndex( 0 );
			targetBox->setVisible( false );

			presetBox = new QComboBox( page );
			presetBox->setObjectName( QStringLiteral( "LodgenPresetBox" ) );
			presetBox->addItem( tr( "Fusion Shaders — Recommended" ), 0 );
			presetBox->addItem( tr( "Fusion Shaders — Fast Preview" ), 1 );
			presetBox->addItem( tr( "Fusion Shaders — Ultra" ), 2 );
			presetBox->addItem( tr( "Custom" ), 3 );
			presetBox->setToolTip( tr( "One-click Fusion Shaders LOD presets:\n"
				"• Recommended: .lodl + horizon fill, heightmap, .lodo v10 megabuffer, .lodocc occluders, proxy fallback\n"
				"• Fast Preview: lower AO/overview samples, skips occluders & ladder\n"
				"• Ultra: high AO, native cluster ladder, and .lodgeo geomorph sidecar" ) );
			presetBox->setCurrentIndex( settings.value( QStringLiteral( "LodGeneration/preset" ), 0 ).toInt() );
			presetBox->setMinimumHeight( 24 );
			wwGuardWheel( presetBox );
			f.add( page, tr( "Preset" ), presetBox );
			genLay->addLayout( f.g );
		}

		lodtCheck = new QCheckBox( tr( "Landscape file (.lodl)" ), page );
		lodtCheck->setObjectName( QStringLiteral( "LodgenLodtCheck" ) );
		lodtCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/lodt" ), true ).toBool() );
		lodtCheck->setToolTip( tr( "Heights, land textures, water, colour, ground cover and ambient occlusion for\n"
			"the whole worldspace in one file: %1\\<worldspace>\\<worldspace>.lodl." )
			.arg( lodgenFo4csFolderName() ) );
		lodtSection = new LodgenSection( lodtCheck, QStringLiteral( "Lodt" ), true, page );
		genLay->addWidget( lodtSection );
		{
			Form f = form( 24 );
			lodtFullRadio = new QRadioButton( tr( "Generate everything" ), page );
			lodtFullRadio->setObjectName( QStringLiteral( "LodgenLodtFullRadio" ) );
			lodtFullRadio->setChecked( true );
			lodtAoOnlyRadio = new QRadioButton( tr( "Refresh AO plane only" ), page );
			lodtAoOnlyRadio->setObjectName( QStringLiteral( "LodgenLodtAoOnlyRadio" ) );
			lodtAoOnlyRadio->setToolTip( tr( "Recomputes ambient occlusion from the file's own heights and writes it in place.\n"
				"Nothing else in the file changes. Use it after tuning the AO setting." ) );
			auto * grp = new QButtonGroup( page );
			grp->addButton( lodtFullRadio );
			grp->addButton( lodtAoOnlyRadio );
			f.span( lodtFullRadio );
			f.span( lodtAoOnlyRadio );
			aoSpin = new QSpinBox( page );
			aoSpin->setObjectName( QStringLiteral( "LodgenAoSpin" ) );
			aoSpin->setRange( 0, 32 );
			aoSpin->setValue( settings.value( QStringLiteral( "LodGeneration/aoSamples" ), 8 ).toInt() );
			aoSpin->setToolTip( tr( "Resolution of the baked sky-occlusion plane, per cell edge. 8 is 512 units;\n0 leaves it out. Coarse on purpose - AO is smooth." ) );
			QLabel * aoLabel = f.add( page, tr( "AO samples" ), aoSpin );
			ovSpin = new QSpinBox( page );
			ovSpin->setObjectName( QStringLiteral( "LodgenOverviewSpin" ) );
			ovSpin->setRange( 0, 32 );
			ovSpin->setValue( settings.value( QStringLiteral( "LodGeneration/overviewSamples" ), 8 ).toInt() );
			ovSpin->setToolTip( tr( "The always-resident coarse height grid a renderer draws the horizon from." ) );
			QLabel * ovLabel = f.add( page, tr( "Overview samples" ), ovSpin );
			lodtSection->body()->setLayout( f.g );
			auto syncLodt = [this, aoLabel, ovLabel]() {
				const bool on = lodtCheck->isChecked();
				const bool aoOnly = lodtAoOnlyRadio->isChecked();
				lodtFullRadio->setEnabled( on );
				lodtAoOnlyRadio->setEnabled( on );
				for ( QWidget * w : QList<QWidget *>{ aoSpin, ovSpin, aoLabel, ovLabel } )
					w->setEnabled( on && !aoOnly );
			};
			connect( lodtCheck, &QCheckBox::toggled, this, syncLodt );
			connect( lodtAoOnlyRadio, &QRadioButton::toggled, this, syncLodt );
			syncLodt();
		}

		heightmapCheck = new QCheckBox( tr( "Shadow heightmap (.HeightMap.dds)" ), page );
		heightmapCheck->setObjectName( QStringLiteral( "LodgenHeightmapCheck" ) );
		heightmapCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/heightmap" ), true ).toBool() );
		heightmapCheck->setToolTip( tr( "The map Fusion Shaders draws far terrain shadows from, written to\n"
			"Textures\\Terrain\\<worldspace>\\ with the provenance block its loader checks." ) );
		heightmapSection = new LodgenSection( heightmapCheck, QStringLiteral( "Heightmap" ), true, page );
		genLay->addWidget( heightmapSection );
		{
			Form f = form( 24 );
			heightmapSizeBox = new QComboBox( page );
			heightmapSizeBox->setObjectName( QStringLiteral( "LodgenHeightmapSizeBox" ) );
			heightmapSizeBox->addItem( tr( "Native (1 px / sample)" ), 0 );
			heightmapSizeBox->addItem( QStringLiteral( "4096" ), 4096 );
			heightmapSizeBox->addItem( QStringLiteral( "8192" ), 8192 );
			heightmapSizeBox->setToolTip( tr( "Native is 32 texels a cell (6144 for the Commonwealth) and reproduces the\n"
				"reference map byte for byte. A fixed size resamples." ) );
			wwGuardWheel( heightmapSizeBox );
			QLabel * sizeLabel = f.add( page, tr( "Size" ), heightmapSizeBox );
			heightmapSection->body()->setLayout( f.g );
			connect( heightmapCheck, &QCheckBox::toggled, heightmapSizeBox, &QWidget::setEnabled );
			connect( heightmapCheck, &QCheckBox::toggled, sizeLabel, &QWidget::setEnabled );
			heightmapSizeBox->setEnabled( heightmapCheck->isChecked() );
			sizeLabel->setEnabled( heightmapCheck->isChecked() );
		}

		objectsCheck = new QCheckBox( tr( "Object LOD chunks (.bto)" ), page );
		objectsCheck->setObjectName( QStringLiteral( "LodgenObjectsCheck" ) );
		objectsCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/objects" ), false ).toBool() );
		objectsCheck->setToolTip( tr( "Distant buildings, trees and rocks: one mesh per chunk under\n"
			"meshes\\terrain\\<worldspace>\\, for the cells in the chunk range below." ) );
		objectsSection = new LodgenSection( objectsCheck, QStringLiteral( "Objects" ), true, page );
		// THE NATIVE PAIR, the FO4CS face of the same section. The settings below belong to the OBJECT PASS,
		// not to the .bto container, so the section keeps them and only its head changes with the target.
		nativeCheck = new QCheckBox( tr( "Native object files (.lodo/.lodi)" ), page );
		nativeCheck->setObjectName( QStringLiteral( "LodgenNativeCheck" ) );
		nativeCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/native" ), true ).toBool() );
		nativeCheck->setToolTip( tr( "The object library and its instance table for Fusion Shaders, written to\n"
			"%1\\<worldspace>\\<worldspace>.lodo and .lodi: every LOD mesh once, a cluster\n"
			"ladder with screen error, and one 24-byte record per placement." )
			.arg( lodgenFo4csFolderName() ) );
		objectsSection->addHeaderCheck( nativeCheck );
		genLay->addWidget( objectsSection );
		{
			Form f = form( 24 );
			// OFF since 2026-09-12, and the manifest is no longer part of what this row controls: the sidecar
			// is written either way, so the row names only what goes inside the chunk.
			identityCheck = new QCheckBox( tr( "Identity channels" ), page );
			identityCheck->setObjectName( QStringLiteral( "LodgenIdentityCheck" ) );
			identityCheck->setChecked( false );
			identityCheck->setToolTip( tr( "A per-vertex object identity inside the chunk, which Fusion Shaders reads to treat each\n"
				"distant object as itself. Off, the chunk carries vanilla's vertex layout.\n"
				"The manifest beside the chunk is written either way.\nCommand line: --identity" ) );
			aoCheck = new QCheckBox( tr( "Bake vertex AO" ), page );
			aoCheck->setChecked( true );
			atlasCheck = new QCheckBox( tr( "Pack an object texture atlas" ), page );
			atlasCheck->setObjectName( QStringLiteral( "LodgenAtlasCheck" ) );
			atlasCheck->setChecked( false );
			atlasCheck->setToolTip( tr( "Packs the chunks' non-tiling textures onto one sheet. An optimisation only;\nnever reuses vanilla's atlas name." ) );
			f.span( identityCheck );
			// The rest of what a .bto carries, which the first panel never showed - bungo: "where are the
			// toggles for data other than identity and AO?".
			swayCheck = new QCheckBox( tr( "Tree sway weights" ), page );
			swayCheck->setObjectName( QStringLiteral( "LodgenSwayCheck" ) );
			swayCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/treeSway" ), true ).toBool() );
			swayCheck->setToolTip( tr( "A per-vertex sway weight in the vertex alpha: 0 at the trunk base, 1 at the branch\n"
				"tips, for Fusion Shaders to move distant trees. The stock engine never reads it." ) );
			channelsCheck = new QCheckBox( tr( "Sky and ground channels" ), page );
			channelsCheck->setObjectName( QStringLiteral( "LodgenObjectChannelsCheck" ) );
			channelsCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/objectChannels" ), true ).toBool() );
			channelsCheck->setToolTip( tr( "Per-vertex sky visibility and ground-contact blend, baked per placement; no tiling\n"
				"texture can say how open the sky is at one vertex. Widens each vertex from 24 to\n"
				"32 bytes." ) );
			arraysCheck = new QCheckBox( tr( "Texture arrays" ), page );
			arraysCheck->setObjectName( QStringLiteral( "LodgenArraysCheck" ) );
			arraysCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/arrays" ), true ).toBool() );
			arraysCheck->setToolTip( tr( "One texture array per texture size over every texture the chunks use, with\n"
				"real mips and no atlas bleed, the layer in each vertex; Fusion Shaders draws a chunk's\n"
				"objects in one call per array. The stock engine keeps the plain textures." ) );
			f.span( swayCheck );
			f.span( channelsCheck );
			f.span( arraysCheck );
			f.span( aoCheck );
			aoSkirtSpin = new QSpinBox( page );
			aoSkirtSpin->setObjectName( QStringLiteral( "LodgenAoSkirtSpin" ) );
			aoSkirtSpin->setRange( 0, 4 );
			aoSkirtSpin->setValue( settings.value( QStringLiteral( "LodGeneration/aoSkirt" ), 1 ).toInt() );
			aoSkirtSpin->setToolTip( tr( "How many cells of neighbouring terrain and objects the AO bake sees past the\n"
				"chunk's edge. 0 stops at the border, which leaves every edge too bright and reads\n"
				"as a seam (measured 17% at Sanctuary)." ) );
			QLabel * aoSkirtLabel = f.add( page, tr( "AO skirt (cells)" ), aoSkirtSpin );
			cullCheck = new QCheckBox( tr( "Drop geometry buried in the terrain" ), page );
			cullCheck->setObjectName( QStringLiteral( "LodgenCullCheck" ) );
			cullCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/cullBuried" ), false ).toBool() );
			cullCheck->setToolTip( tr( "What vanilla's generator does: a triangle goes only when all three of its vertices\n"
				"sit below the ground by the margin, and a placement never loses its last triangle." ) );
			f.span( cullCheck );
			cullMarginSpin = new QSpinBox( page );
			cullMarginSpin->setObjectName( QStringLiteral( "LodgenCullMarginSpin" ) );
			cullMarginSpin->setRange( 0, 2048 );
			cullMarginSpin->setValue( settings.value( QStringLiteral( "LodGeneration/cullMargin" ), 128 ).toInt() );
			cullMarginSpin->setToolTip( tr( "World units below the surface before a vertex counts as buried." ) );
			QLabel * cullMarginLabel = f.add( page, tr( "Buried margin (units)" ), cullMarginSpin );
			slotFallbackCheck = new QCheckBox( tr( "Use a nearer LOD slot when the ring's is empty" ), page );
			slotFallbackCheck->setObjectName( QStringLiteral( "LodgenSlotFallbackCheck" ) );
			slotFallbackCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/slotFallback" ), false ).toBool() );
			slotFallbackCheck->setToolTip( tr( "Off matches vanilla, where an object with no model for a ring drops out there.\n"
				"On keeps it with a nearer, heavier model: far chunks grow to many times vanilla's\n"
				"size. Impostor cards are the better answer." ) );
			f.span( slotFallbackCheck );
			hlodFromNearCheck = new QCheckBox( tr( "Bake HLOD from near geometry (watertight outer shell + PBR atlas at LOD8+)" ), page );
			hlodFromNearCheck->setObjectName( QStringLiteral( "LodgenHlodFromNearCheck" ) );
			hlodFromNearCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/hlodFromNear" ), false ).toBool() );
			hlodFromNearCheck->setToolTip( tr( "Builds LOD4 from near geometry (with 3D near trees) and remeshes LOD8/16/32\n"
				"into a watertight Hermite-QEF + manifold-QEM outer shell with a baked PBR atlas\n"
				"(equivalent to CLI --hlod-from-near)." ) );
			f.span( hlodFromNearCheck );
			hlodPbrmCheck = new QCheckBox( tr( "Unified .pbrm v6 HLOD atlases (_BC, _N bent normals, _RMAOS, _E)" ), page );
			hlodPbrmCheck->setObjectName( QStringLiteral( "LodgenHlodPbrmCheck" ) );
			hlodPbrmCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/hlodPbrm" ), true ).toBool() );
			hlodPbrmCheck->setToolTip( tr( "Emits unified .pbrm v6 HLOD materials with BC7 _d/_n(Surface+Bent)/_rmaos and\n"
				"optional quarter-res _e glow/lightmap (on by default; uncheck for legacy --no-hlod-pbrm)." ) );
			f.span( hlodPbrmCheck );
			hlodAllQuestCheck = new QCheckBox( tr( "Include post-quest XESP states (Prydwen, CIT crater, rebuilt Castle)" ), page );
			hlodAllQuestCheck->setObjectName( QStringLiteral( "LodgenHlodAllQuestCheck" ) );
			hlodAllQuestCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/hlodAllQuestStates" ), false ).toBool() );
			hlodAllQuestCheck->setToolTip( tr( "Admits initially-disabled XESP quest-controlled landmarks as separate runtime-toggleable\n"
				"HLOD drawables on the shared chunk atlas (equivalent to CLI --hlod-all-quest-states)." ) );
			f.span( hlodAllQuestCheck );
			/* Far-ring proxies. bungo, 2026-09-06: "Proxy meshes for the far
			 * rings. Every engine since 2017 replaces far clusters with one
			 * simplified mesh per cell ... ring 2 and 3 chunks could ship at a
			 * quarter of their triangles with the same textures." It is
			 * geometry, not a channel, so it stays visible under BOTH targets:
			 * the stock engine draws the smaller mesh for the same picture
			 * exactly as FO4CS does. */
			simplifyCheck = new QCheckBox( tr( "Far-ring simplification" ), page );
			simplifyCheck->setObjectName( QStringLiteral( "LodgenSimplifyCheck" ) );
			simplifyCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/simplify" ), true ).toBool() );
			simplifyCheck->setToolTip( tr( "After the shapes merge, each far ring's meshes are decimated to the fraction\n"
				"of their triangles set below. Alpha-tested shapes and impostor cards keep every\n"
				"triangle - a cut-out is a silhouette, not a surface - and ring 0, the one you\n"
				"walk up to, is never touched." ) );
			f.span( simplifyCheck );
			auto ratioField = [this, page, &f, &settings]( QDoubleSpinBox *& field, const char * objName,
				const QString & label, const QString & key, double dflt, const QString & tip ) {
				field = new QDoubleSpinBox( page );
				field->setObjectName( QLatin1String( objName ) );
				field->setRange( 0.05, 1.00 );
				field->setSingleStep( 0.05 );
				field->setDecimals( 2 );
				field->setValue( settings.value( key, dflt ).toDouble() );
				field->setToolTip( tip );
				wwMakeScrubField( field );
				return f.add( page, label, field );
			};
			QLabel * s8Label = ratioField( simplify8Spin, "LodgenSimplify8Spin",
				tr( "Ring 1 triangles kept" ), QStringLiteral( "LodGeneration/simplifyRing8" ), 1.00,
				tr( "The fraction of ring 1 (dim 8) triangles that survive. 1.00 leaves the ring\n"
					"alone, which is the default: ring 1 is still close enough to read as geometry." ) );
			QLabel * s16Label = ratioField( simplify16Spin, "LodgenSimplify16Spin",
				tr( "Ring 2 triangles kept" ), QStringLiteral( "LodGeneration/simplifyRing16" ), 0.35,
				tr( "The fraction of ring 2 (dim 16) triangles that survive." ) );
			QLabel * s32Label = ratioField( simplify32Spin, "LodgenSimplify32Spin",
				tr( "Ring 3 triangles kept" ), QStringLiteral( "LodGeneration/simplifyRing32" ), 0.20,
				tr( "The fraction of ring 3 (dim 32) triangles that survive." ) );
			simplifyErrorSpin = new QDoubleSpinBox( page );
			simplifyErrorSpin->setObjectName( QStringLiteral( "LodgenSimplifyErrorSpin" ) );
			simplifyErrorSpin->setRange( 1.0, 1024.0 );
			simplifyErrorSpin->setSingleStep( 4.0 );
			simplifyErrorSpin->setDecimals( 1 );
			simplifyErrorSpin->setValue( settings.value( QStringLiteral( "LodGeneration/simplifyError" ), 32.0 ).toDouble() );
			simplifyErrorSpin->setToolTip( tr( "How far a simplified surface may move, in world units at ring 0, scaled by\n"
				"each ring's own size. The decimator stops early rather than exceed it, so the\n"
				"fractions above are targets and this is the rail." ) );
			wwMakeScrubField( simplifyErrorSpin );
			QLabel * sErrLabel = f.add( page, tr( "Simplification error" ), simplifyErrorSpin );
			f.span( atlasCheck );
			impostorEdit = new QLineEdit( settings.value( QStringLiteral( "LodGeneration/impostors" ) ).toString(), page );
			impostorEdit->setPlaceholderText( tr( "optional" ) );
			impostorEdit->setToolTip( tr( "A directory of cards from bake_impostor_cards.sh. A card stands in for a model\n"
				"that has no far LOD of its own.\n"
				"Empty under Fusion Shaders means the standard place, %1\\Cards\n"
				"under the output folder, when that folder is there; a folder typed here wins." )
				.arg( lodgenFo4csFolderName() ) );
			QWidget * impostorHost = browseHost( impostorEdit, tr( "Impostor card directory" ) );
			QLabel * impostorLabel = f.add( page, tr( "Impostor cards" ), impostorHost );
			/* TREES ONLY. bungo, 2026-09-11 07:0x: "I've only wanted trees for
			 * the impostors", then 07:1x "Make trees only a toggle" and 07:2x
			 * "let's keep it simple like that for now". ON is the tree set --
			 * TREE records, a model under a trees folder, a model file named
			 * tree... Off is the old rule and nothing else: any base whose ring
			 * slot is empty. A per-object picker is parked on his word. */
			treesOnlyCheck = new QCheckBox( tr( "Trees only" ), page );
			treesOnlyCheck->setObjectName( QStringLiteral( "LodgenTreesOnlyCheck" ) );
			treesOnlyCheck->setChecked(
				settings.value( QStringLiteral( "LodGeneration/treesOnly" ), true ).toBool() );
			treesOnlyCheck->setToolTip( tr( "On, only trees stand on cards; off, any object whose ring has no model of its own does." ) );
			f.span( treesOnlyCheck );
			impostorLevelBox = new QComboBox( page );
			impostorLevelBox->setObjectName( QStringLiteral( "LodgenImpostorLevelBox" ) );
			impostorLevelBox->addItem( tr( "Only where a ring has no model" ), -1 );
			impostorLevelBox->addItem( tr( "Ring 0 (dim 4) and beyond" ), 0 );
			impostorLevelBox->addItem( tr( "Ring 1 (dim 8) and beyond" ), 1 );
			impostorLevelBox->addItem( tr( "Ring 2 (dim 16) and beyond" ), 2 );
			impostorLevelBox->addItem( tr( "Ring 3 (dim 32)" ), 3 );
			impostorLevelBox->setCurrentIndex( qBound( 0,
				settings.value( QStringLiteral( "LodGeneration/impostorFromLevel" ), -1 ).toInt() + 1, 4 ) );
			impostorLevelBox->setToolTip( tr( "From this ring on a tree stands on its card even where the ring has a mesh; no other object is touched." ) );
			wwGuardWheel( impostorLevelBox );
			// trees only in effect since 2026-09-11, and the label says so
			impostorLevelLabel = f.add( page, tr( "Tree cards from ring" ), impostorLevelBox );

			// The octahedral grid, in FRAMES PER SIDE - the bake's own convention (WW_IMPOSTOR_OCT=4 writes a
			// sheet four frames wide, not five).
			cardFramesBox = new QComboBox( page );
			cardFramesBox->setObjectName( QStringLiteral( "LodgenCardFramesBox" ) );
			cardFramesBox->addItem( tr( "4 x 4 (16 views)" ), 4 );
			cardFramesBox->addItem( tr( "6 x 6 (36 views)" ), 6 );
			cardFramesBox->addItem( tr( "8 x 8 (64 views)" ), 8 );
			{
				const int saved = settings.value( QStringLiteral( "LodGeneration/cardFrames" ), 8 ).toInt();
				const int idx = cardFramesBox->findData( saved );
				cardFramesBox->setCurrentIndex( idx >= 0 ? idx : 2 );
			}
			cardFramesBox->setToolTip( tr( "Views around the upper hemisphere on each impostor card, as frames per side.\n"
				"More views means a smaller angular step and a less visible blend as a card turns;\n"
				"fewer means a sharper view for the same bytes. This row and the two below it\n"
				"multiply, so the sheet they produce is spelled out beneath them. A run refuses if\n"
				"the cards in the directory above were baked at a different grid." ) );
			wwGuardWheel( cardFramesBox );
			cardFramesLabel = f.add( page, tr( "Card frames" ), cardFramesBox );

			// THE RESOLUTION IS THE LARGEST BASE'S.
			cardResBox = new QComboBox( page );
			cardResBox->setObjectName( QStringLiteral( "LodgenCardResBox" ) );
			cardResBox->addItem( tr( "64 px" ), 64 );
			cardResBox->addItem( tr( "128 px" ), 128 );
			cardResBox->addItem( tr( "256 px" ), 256 );
			// bungo, 2026-09-11 07:3x, asked for 512: "Add it, why not". The
			// bake hook already clamps to 32..512; only this list stopped at 256.
			cardResBox->addItem( tr( "512 px" ), 512 );
			{
				// 256 px since 2026-09-23
				const int saved = settings.value( QStringLiteral( "LodGeneration/cardRes" ), 256 ).toInt();
				const int idx = cardResBox->findData( saved );
				cardResBox->setCurrentIndex( idx >= 0 ? idx : 2 );
			}
			cardResBox->setToolTip( tr( "The long side of one view, in texels, for the LARGEST base in the run.\n"
				"Every smaller base comes down a halving ladder by its own world size - half the\n"
				"size, half the side, three rungs at most - and a thin tree gets a narrower frame\n"
				"again from its silhouette. Cost grows with the square of this and with the square\n"
				"of the frame count. A run refuses if the cards above were baked at another size." ) );
			wwGuardWheel( cardResBox );
			cardResLabel = f.add( page, tr( "Card resolution" ), cardResBox );

			// The base colour is the one sheet that cannot come down: its ALPHA is the coverage, so it is the
			// silhouette, and a soft silhouette is the single fault an impostor cannot hide.
			cardHalfAuxCheck = new QCheckBox( tr( "Half-resolution normal, mask and emissive sheets" ), page );
			cardHalfAuxCheck->setObjectName( QStringLiteral( "LodgenCardHalfAuxCheck" ) );
			cardHalfAuxCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/cardHalfAux" ), false ).toBool() );
			cardHalfAuxCheck->setToolTip( tr( "Keeps the base colour at full size and halves each side of the other three.\n"
				"A sheet texel costs 3.5 bytes as four full sheets and 1.625 with this on, so it\n"
				"takes 54% off every card. The base colour never divides: its alpha is the coverage,\n"
				"which is the cut-out around every leaf. Not yet looked at in a game." ) );
			f.span( cardHalfAuxCheck );

			// One computed line for all three rows, because they multiply and the arithmetic is not obvious.
			cardCostLabel = new QLabel( page );
			cardCostLabel->setObjectName( QStringLiteral( "LodgenCardCostLabel" ) );
			cardCostLabel->setWordWrap( true );
			auto refreshCardCost = [this]() {
				if ( !cardCostLabel || !cardFramesBox || !cardResBox || !cardHalfAuxCheck )
					return;
				const int n = cardFramesBox->currentData().toInt();
				const int t = cardResBox->currentData().toInt();
				const int div = cardHalfAuxCheck->isChecked() ? 2 : 1;
				const qint64 texels = qint64( n ) * t * qint64( n ) * t;
				/* Three BC3 sheets at a byte a texel and one BC1 at a half;
				 * all but the base colour divide by `div` on each side. The
				 * mip chain runs while a frame still spans eight texels, which
				 * is very nearly the full 4/3. */
				const double bytes = ( double( texels ) * 1.0
					+ double( texels ) / ( div * div ) * 2.0
					+ double( texels ) / ( div * div ) * 0.5 ) * 4.0 / 3.0;
				cardCostLabel->setText( tr( "%1 x %1 sheets at %2 x %2 a frame: %3 MB for the largest base, "
					"and less for every smaller one." )
					.arg( n * t ).arg( t )
					.arg( bytes / ( 1024.0 * 1024.0 ), 0, 'f', 2 ) );
			};
			connect( cardFramesBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), page, refreshCardCost );
			connect( cardResBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), page, refreshCardCost );
			connect( cardHalfAuxCheck, &QCheckBox::toggled, page, refreshCardCost );
			refreshCardCost();
			f.span( cardCostLabel );
			objectsSection->body()->setLayout( f.g );
			objectsSub = { identityCheck, swayCheck, channelsCheck, arraysCheck, aoCheck, aoSkirtSpin, aoSkirtLabel, cullCheck,
				cullMarginSpin, cullMarginLabel, slotFallbackCheck, hlodFromNearCheck, hlodPbrmCheck, hlodAllQuestCheck, atlasCheck, impostorHost, impostorLabel,
				treesOnlyCheck, impostorLevelBox, impostorLevelLabel, cardFramesBox, cardFramesLabel,
				cardResBox, cardResLabel, cardHalfAuxCheck, cardCostLabel,
				simplifyCheck, simplify8Spin, s8Label,
				simplify16Spin, s16Label, simplify32Spin, s32Label, simplifyErrorSpin, sErrLabel };
			auto sync = [this, aoSkirtLabel, cullMarginLabel, s8Label, s16Label, s32Label, sErrLabel]() {
				// EITHER head runs the object pass: .bto under the stock engine,
				// the .lodo/.lodi pair under FO4CS. The rows below are its.
				const bool on = objectPassOn();
				for ( QWidget * w : objectsSub )
					w->setEnabled( on );
				const bool ident = on && identityCheck->isChecked();
				swayCheck->setEnabled( ident );
				channelsCheck->setEnabled( ident );
				arraysCheck->setEnabled( ident );
				aoSkirtSpin->setEnabled( on && aoCheck->isChecked() );
				aoSkirtLabel->setEnabled( on && aoCheck->isChecked() );
				cullMarginSpin->setEnabled( on && cullCheck->isChecked() );
				cullMarginLabel->setEnabled( on && cullCheck->isChecked() );
				const bool hlodNear = on && hlodFromNearCheck->isChecked();
				hlodPbrmCheck->setEnabled( hlodNear );
				hlodAllQuestCheck->setEnabled( hlodNear );
				const bool simp = on && simplifyCheck->isChecked();
				for ( QWidget * w : { (QWidget *) simplify8Spin, (QWidget *) s8Label,
						(QWidget *) simplify16Spin, (QWidget *) s16Label,
						(QWidget *) simplify32Spin, (QWidget *) s32Label,
						(QWidget *) simplifyErrorSpin, (QWidget *) sErrLabel } )
					w->setEnabled( simp );
			};
			connect( objectsCheck, &QCheckBox::toggled, this, sync );
			connect( nativeCheck, &QCheckBox::toggled, this, sync );
			connect( identityCheck, &QCheckBox::toggled, this, sync );
			connect( aoCheck, &QCheckBox::toggled, this, sync );
			connect( cullCheck, &QCheckBox::toggled, this, sync );
			connect( hlodFromNearCheck, &QCheckBox::toggled, this, sync );
			connect( simplifyCheck, &QCheckBox::toggled, this, sync );
			syncObjectRows = sync;		// the target runs it again after it hides a head
			sync();
		}

		btrCheck = new QCheckBox( tr( "Legacy terrain chunks (.btr)" ), page );
		btrCheck->setObjectName( QStringLiteral( "LodgenBtrCheck" ) );
		btrCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/btr" ), false ).toBool() );
		btrCheck->setToolTip( tr( "The per-chunk terrain path the stock engine and older Fusion Shaders builds read.\n"
			"The landscape file replaces it." ) );
		// folded by default: kept for the stock engine, no longer maintained
		btrSection = new LodgenSection( btrCheck, QStringLiteral( "Btr" ), false, page );
		genLay->addWidget( btrSection );
		{
			Form f = form( 24 );
			trisSpin = new QSpinBox( page );
			trisSpin->setRange( 0, 2048 );
			trisSpin->setValue( 130 );
			trisSpin->setToolTip( tr( "The triangle budget of a 4-cell chunk; the wider rings scale from it.\n0 keeps the full grid." ) );
			QLabel * trisLabel = f.add( page, tr( "Triangles per cell at dim 4" ), trisSpin );
			waterCheck = new QCheckBox( tr( "LOD water" ), page );
			waterCheck->setChecked( true );
			texCheck = new QCheckBox( tr( "Bake terrain textures" ), page );
			texCheck->setObjectName( QStringLiteral( "LodgenTexCheck" ) );
			texCheck->setChecked( true );
			terrainIdCheck = new QCheckBox( tr( "Terrain identity channels" ), page );
			terrainIdCheck->setObjectName( QStringLiteral( "LodgenTerrainIdentityCheck" ) );
			// OFF since 2026-09-12
			terrainIdCheck->setChecked( false );
			terrainIdCheck->setToolTip( tr( "Material class and wetness in the chunk's vertex colours, for Fusion Shaders.\n"
				"Off, the .BTR carries vanilla's vertex layout.\nCommand line: --terrain-identity" ) );
			geomorphCheck = new QCheckBox( tr( "Geomorph weights" ), page );
			geomorphCheck->setChecked( false );
			shoreCheck = new QCheckBox( tr( "Denser geometry at shorelines" ), page );
			shoreCheck->setChecked( false );
			shoreCheck->setToolTip( tr( "Measured against the full-resolution source it made fidelity WORSE (p95 error\n30.9 -> 89.5), so it is off. Kept as an experiment." ) );
			f.span( waterCheck );
			f.span( texCheck );
			coverCheck = new QCheckBox( tr( "Ground cover and grass tint" ), page );
			coverCheck->setObjectName( QStringLiteral( "LodgenCoverCheck" ) );
			coverCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/cover" ), false ).toBool() );
			coverCheck->setToolTip( tr( "Reads the landscape textures' grass records. Puts a cover value in the\n"
				"terrain data sheet's alpha and mixes a grass colour into the far albedo." ) );
			f.span( coverCheck );
			tintSpin = new QSpinBox( page );
			tintSpin->setObjectName( QStringLiteral( "LodgenTintSpin" ) );
			tintSpin->setRange( 0, 100 );
			tintSpin->setSuffix( QStringLiteral( " %" ) );
			tintSpin->setValue( settings.value( QStringLiteral( "LodGeneration/grassTint" ), 35 ).toInt() );
			tintSpin->setToolTip( tr( "How far the far albedo moves toward the grass colour where cover is full.\n"
				"0 keeps the albedo exactly as it is and still writes the cover plane." ) );
			tintLabel = f.add( page, tr( "Grass tint strength" ), tintSpin );
			f.span( terrainIdCheck );
			f.span( geomorphCheck );
			f.span( shoreCheck );
			shoreDensitySpin = new QSpinBox( page );
			shoreDensitySpin->setRange( 1, 10 );
			shoreDensitySpin->setValue( 1 );
			shoreDensitySpin->setToolTip( tr( "How many extra subdivisions a shoreline triangle gets." ) );
			QLabel * shoreLabel = f.add( page, tr( "Shoreline density" ), shoreDensitySpin );
			btrSection->body()->setLayout( f.g );
			btrSub = { trisSpin, trisLabel, waterCheck, texCheck, coverCheck, tintSpin, tintLabel,
				terrainIdCheck, geomorphCheck, shoreCheck, shoreDensitySpin, shoreLabel };
			auto sync = [this, shoreLabel]() {
				const bool on = btrCheck->isChecked();
				for ( QWidget * w : btrSub ) w->setEnabled( on );
				shoreDensitySpin->setEnabled( on && shoreCheck->isChecked() );
				shoreLabel->setEnabled( on && shoreCheck->isChecked() );
				// the cover plane lives IN the data sheet, so the tint is only a
				// question once the sheets are being baked and cover is asked for
				coverCheck->setEnabled( on && texCheck->isChecked() );
				const bool tint = on && texCheck->isChecked() && coverCheck->isChecked();
				tintSpin->setEnabled( tint );
				tintLabel->setEnabled( tint );
			};
			connect( btrCheck, &QCheckBox::toggled, this, sync );
			connect( shoreCheck, &QCheckBox::toggled, this, sync );
			connect( texCheck, &QCheckBox::toggled, this, sync );
			connect( coverCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// The terrain virtual texture.
		vtCheck = new QCheckBox( tr( "Terrain virtual texture (.lodt)" ), page );
		vtCheck->setObjectName( QStringLiteral( "LodgenVtCheck" ) );
		vtCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/vt" ), false ).toBool() );
		vtCheck->setToolTip( tr( "A tile pyramid the consumer streams instead of loading whole chunk\n"
			"sheets. 256-texel tiles with an 8-texel border, five levels, colour,\n"
			"normal, data and height." ) );
		vtSection = new LodgenSection( vtCheck, QStringLiteral( "Vt" ), false, page );
		genLay->addWidget( vtSection );
		{
			Form f = form( 24 );
			/* THE TERRAIN OPTION: hybrid (the
			 * default) or dynamic; full was ditched. Label and
			 * control only. */
			terrainBox = new QComboBox( page );
			terrainBox->setObjectName( QStringLiteral( "LodgenTerrainOptionBox" ) );
			terrainBox->addItem( tr( "Hybrid" ), int( LodgenTerrainOption::Hybrid ) );
			terrainBox->addItem( tr( "Dynamic" ), int( LodgenTerrainOption::Dynamic ) );
			{
				LodgenTerrainOption o = LodgenTerrainOption::Hybrid;
				lodgenTerrainOptionParse( settings.value( QStringLiteral( "LodGeneration/terrainOption" ),
					QStringLiteral( "hybrid" ) ).toString(), &o );
				terrainBox->setCurrentIndex( qMax( 0, terrainBox->findData( int( o ) ) ) );
			}
			wwGuardWheel( terrainBox );
			terrainLabel = f.add( page, tr( "Terrain" ), terrainBox );
			// THE RULE PAINT OUTSIDE: Vanilla (the default) or Rule. Label and control only.
			outsideBox = new QComboBox( page );
			outsideBox->setObjectName( QStringLiteral( "LodgenOutsidePaintBox" ) );
			outsideBox->addItem( tr( "Vanilla" ), 0 );
			outsideBox->addItem( tr( "Rule" ), 1 );
			outsideBox->setCurrentIndex( settings.value( QStringLiteral( "LodGeneration/outsidePaint" ),
				QStringLiteral( "vanilla" ) ).toString() == QLatin1String( "rule" ) ? 1 : 0 );
			wwGuardWheel( outsideBox );
			outsideLabel = f.add( page, tr( "Outside paint" ), outsideBox );
			vtFinestBox = new QComboBox( page );
			vtFinestBox->setObjectName( QStringLiteral( "LodgenVtFinestBox" ) );
			// THE FINEST TEXEL DENSITY, ONE ROW. The item data is world units a texel; vtOptions turns it into
			// the finest level and the tile content, the same pairs `--vt-density` names.
			vtFinestBox->addItem( tr( "32 units a texel" ), 32 );
			vtFinestBox->addItem( tr( "16 units a texel" ), 16 );
			vtFinestBox->addItem( tr( "8 units a texel" ), 8 );
			{
				const int d = settings.value( QStringLiteral( "LodGeneration/vtDensity" ), 16 ).toInt();
				vtFinestBox->setCurrentIndex( d == 32 ? 0 : ( d == 8 ? 2 : 1 ) );
			}
			vtFinestBox->setToolTip( tr( "How fine the pyramid's densest level is, in world units a texel.\n"
				"32 is vanilla's finest terrain ring (about 1.7 GB for the Commonwealth),\n"
				"16 is twice that on each side (about 6.4 GB), 8 is the upscaled normal\n"
				"sheets' own density (about 26 GB).\n"
				"Command line: --vt-density" ) );
			wwGuardWheel( vtFinestBox );
			vtFinestLabel = f.add( page, tr( "Finest texel size" ), vtFinestBox );
			// The rest of the pyramid's own numbers: they were command-line switches with no row, and they
			// live here rather than in a section of their own because they only mean anything while the
			// pyramid is being written.
			xI( f, "LodgenVtBorderSpin", QStringLiteral( "vtBorder" ),
				tr( "Tile border" ), 8, 0, 64,
				tr( "How many texels of the neighbouring tile are copied around each tile so a\n"
					"filtered read never crosses the seam.\nCommand line: --vt-border" ) );
			xI( f, "LodgenVtMipsSpin", QStringLiteral( "vtMips" ),
				tr( "Tile mips" ), 2, 1, 8,
				tr( "How many mips each tile carries.\nCommand line: --vt-mips" ) );
			xC( f, "LodgenVtCompressBox", QStringLiteral( "vtCompress" ),
				tr( "Tile compression" ), 0,
				{ { tr( "None" ), 0 }, { tr( "Zlib" ), 1 } },
				tr( "How the tile payload is stored in the pyramid file.\n"
					"Command line: --vt-compress" ) );
			xB( f, "LodgenVtHeightCheck", QStringLiteral( "vtHeight" ),
				tr( "Carry a height layer" ), false,
				tr( "Each tile also carries the ground height, so a consumer can displace the\n"
					"far terrain from the pyramid instead of from a mesh.\n"
					"Command line: --vt-height" ) );
			xB( f, "LodgenVtFillVanillaCheck", QStringLiteral( "vtFillVanilla" ),
				tr( "Fill unpainted ground with vanilla's colour" ), false,
				tr( "Ground no landscape record paints is blended toward the game's own\n"
					"terrain LOD colour, matched in tone where painted ground meets it.\n"
					"Command line: --vt-fill-vanilla" ) );
			// ground cover under the FO4CS target. The stock row lives in the hidden .btr section and needs
			// the stock sheets ticked, so this target could not ask for it.
			xB( f, "LodgenVtCoverCheck", QStringLiteral( "vtCover" ),
				tr( "Ground cover" ), false, tr( "Command line: --cover" ) );
			if ( auto * c = qobject_cast<QCheckBox *>( extras.value( QStringLiteral( "vtCover" ) ).field ) )
				connect( c, &QCheckBox::toggled, this, [this]( bool ) { refreshSummary(); } );
			xB( f, "LodgenVtCoverInColorCheck", QStringLiteral( "vtCoverInColor" ),
				tr( "Ground cover in the colour layer" ), false,
				tr( "The ground cover is tinted into the colour tiles instead of being left in\n"
					"the mask layer for the consumer to apply.\n"
					"Command line: --vt-cover-in-color / --vt-cover-in-mask" ) );
			xB( f, "LodgenVtHalfAuxCheck", QStringLiteral( "vtHalfAux" ),
				tr( "Half-resolution normal, mask, height and emissive tiles" ), false,
				tr( "Keeps the colour at the finest texel size and halves each side of the\n"
					"other layers, which is most of the pyramid's size.\n"
					"Command line: --vt-half-aux" ) );
			vtBtrCheck = new QCheckBox( tr( "Chunk textures from the pyramid" ), page );
			vtBtrCheck->setObjectName( QStringLiteral( "LodgenVtBtrCheck" ) );
			vtBtrCheck->setChecked(
				settings.value( QStringLiteral( "LodGeneration/vtBtr" ), true ).toBool() );
			vtBtrCheck->setToolTip( tr( "Assemble each legacy chunk sheet from the four pyramid tiles that\n"
				"cover it instead of baking the same ground twice. The chunk files are\n"
				"unchanged; only where they came from is." ) );
			f.span( vtBtrCheck );
			vtSummary = new QLabel( page );
			vtSummary->setObjectName( QStringLiteral( "LodgenVtSummary" ) );
			vtSummary->setWordWrap( true );
			vtSummary->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
			f.span( vtSummary );
			vtSection->body()->setLayout( f.g );
			vtSub = { terrainBox, terrainLabel, outsideBox, outsideLabel, vtFinestBox, vtFinestLabel, vtBtrCheck, vtSummary };
			// the pyramid's own numbers grey with it too
			for ( const char * k : { "vtBorder", "vtMips", "vtCompress",
					"vtHeight", "vtFillVanilla", "vtCover", "vtCoverInColor", "vtHalfAux" } ) {
				if ( QWidget * w = extras.value( QLatin1String( k ) ).field )
					vtSub << w;
				if ( QLabel * l = extraLabels.value( QLatin1String( k ) ) )
					vtSub << l;
			}
			// the half-resolution row moves the pyramid's size, so its summary
			if ( auto * ha = qobject_cast<QCheckBox *>( extras.value( QStringLiteral( "vtHalfAux" ) ).field ) )
				connect( ha, &QCheckBox::toggled, this, [this]( bool ) { refreshSummary(); } );
			auto sync = [this]() {
				const bool on = vtCheck->isChecked();
				for ( QWidget * w : vtSub )
					w->setEnabled( on );
				// there are no chunk sheets to take from the pyramid unless the
				// legacy chunks and their textures are both being written
				vtBtrCheck->setEnabled( on && btrCheck->isChecked() && texCheck->isChecked() );
			};
			connect( vtCheck, &QCheckBox::toggled, this, sync );
			connect( btrCheck, &QCheckBox::toggled, this, sync );
			connect( texCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// EVERY OTHER BAKE SETTING THE COMMAND LINE HAS bungo, 2026-09-12 15:4x: "Erosion is a knob in the
		// menu, corret?" it was not -- then "They should all be configurable in the gen menu, anything else
		// we're missing in that menu?".

		// ---- Terrain --------------------------------------------------------
		QVBoxLayout * terrainLay = nullptr;
		makeCard( tr( "Terrain" ), terrainLay );
		{
			Form f = form( 0 );
			xI( f, "LodgenWaterSubdivSpin", QStringLiteral( "waterSubdiv" ),
				tr( "Water subdivision" ), 3, 0, 8,
				tr( "How many times a water cell's quad is split before it is written, so a\n"
					"shoreline can follow the land instead of cutting across it.\n"
					"Command line: --water-subdiv" ) );
			terrainLay->addLayout( f.g );
		}

		// Land detail How the landscape TEXTURE is read into the far sheets: the repeat, the sample rule, the
		// geometry that breaks the repeat, the guide that steers it, where the fine detail comes from, and the
		// two colour terms.
		QVBoxLayout * landLay = nullptr;
		makeCard( tr( "Land detail" ), landLay );
		{
			Form f = form( 0 );
			xD( f, "LodgenLandTilingSpin", QStringLiteral( "landTiling" ),
				tr( "Texture repeat" ), 341.3333, 16.0, 8192.0, 4, 16.0,
				tr( "How many world units one repeat of a landscape texture covers. 341.3333 is\n"
					"the engine's own number out of Fallout4.exe 1.10.155; 2048 is the way back\n"
					"to the bake before 2026-09-11.\nCommand line: --land-tiling" ) );
			xC( f, "LodgenLandSampleBox", QStringLiteral( "landSample" ),
				tr( "Sample rule" ), 0,
				{ { tr( "Footprint (one texel of the matching mip)" ), 0 },
				  { tr( "Average (the texture's mean, no repeat)" ), 1 },
				  { tr( "Stochastic (hex tiling)" ), 2 },
				  { tr( "Stochastic (warp)" ), 3 } },
				tr( "How a bake texel reads the landscape texture. Footprint is the plain\n"
					"sample and the default. Average reads the texture's 1x1 mip, so no\n"
					"periodic pattern can reach the sheet. The two stochastic modes each set\n"
					"the numbers below for you and hide them.\nCommand line: --land-sample" ) );
			xD( f, "LodgenLandDetailSpin", QStringLiteral( "landDetail" ),
				tr( "Detail over the average" ), 0.0, 0.0, 1.0, 2, 0.05,
				tr( "With the average rule, how much of the footprint sample's departure from\n"
					"that average is added back. 1 is the footprint bake exactly.\n"
					"Command line: --land-detail" ) );
			xD( f, "LodgenLandHexSpin", QStringLiteral( "landHex" ),
				tr( "Hex tile size" ), 256.0, 0.0, 4096.0, 1, 16.0,
				tr( "The size of one hexagonal tile of the stochastic tiling, in world units.\n"
					"0 turns it off; 256 is the default (bungo 2026-09-12). One repeat is\n"
					"341.3333.\nCommand line: --land-hex" ) );
			xD( f, "LodgenLandWarpSpin", QStringLiteral( "landWarp" ),
				tr( "Warp amplitude" ), 341.0, 0.0, 4096.0, 1, 16.0,
				tr( "How far the sample point is pushed around before it reads the texture, in\n"
					"world units. 0 turns it off; 341 is the default (bungo 2026-09-12).\n"
					"Command line: --land-warp" ) );
			xD( f, "LodgenLandWarpLatticeSpin", QStringLiteral( "landWarpLattice" ),
				tr( "Warp lattice" ), 1024.0, 16.0, 8192.0, 1, 64.0,
				tr( "The world size of one cell of the noise that does the pushing.\n"
					"Command line: --land-warp-lattice" ) );
			xI( f, "LodgenLandWarpOctavesSpin", QStringLiteral( "landWarpOctaves" ),
				tr( "Warp octaves" ), 1, 1, 8,
				tr( "How many halvings of that noise are summed.\n"
					"Command line: --land-warp-octaves" ) );
			xD( f, "LodgenLandMipBiasSpin", QStringLiteral( "landMipBias" ),
				tr( "Mip bias" ), -0.22, -4.0, 4.0, 2, 0.10,
				tr( "Shifts which mip of the landscape texture the sample comes from; negative\n"
					"is sharper. 0 turns it off; -0.22 is the default (bungo 2026-09-12).\n"
					"Command line: --land-mip-bias" ) );
			xC( f, "LodgenLandGuideBox", QStringLiteral( "landGuide" ),
				tr( "Guide rule" ), 5,
				{ { tr( "Off" ), 0 },
				  { tr( "Drag" ), 1 },
				  { tr( "Aspect" ), 2 },
				  { tr( "Aspect, hex" ), 3 },
				  { tr( "Slope warp" ), 4 },
				  { tr( "Flat warp" ), 5 } },
				tr( "Steers the land sample by the ground's own shape instead of by the grid:\n"
					"drag follows the downhill direction, aspect follows which way the slope\n"
					"faces, the two warps push the sample along it. Flat warp at strength 1 is\n"
					"the default (bungo 2026-09-12); Off turns it off.\nCommand line: --land-guide" ) );
			xD( f, "LodgenLandGuideStrengthSpin", QStringLiteral( "landGuideStrength" ),
				tr( "Guide strength" ), 1.0, 0.0, 4.0, 2, 0.05,
				tr( "How hard the guide rule pulls. 1 is the rule as written.\n"
					"Command line: --land-guide <rule>:<strength>" ) );
			xD( f, "LodgenLandGuideScaleSpin", QStringLiteral( "landGuideScale" ),
				tr( "Guide scale" ), 1024.0, 128.0, 2048.0, 1, 64.0,
				tr( "Over how many world units the guide reads the ground's shape.\n"
					"Command line: --land-guide-scale" ) );
			xD( f, "LodgenLandGuideSlopeSpin", QStringLiteral( "landGuideSlope" ),
				tr( "Guide slope reference" ), 0.5, 0.01, 4.0, 3, 0.05,
				tr( "The slope, as a tangent, the guide calls a full slope; gentler ground is\n"
					"steered proportionally less.\nCommand line: --land-guide-slope" ) );
			xC( f, "LodgenLandDetailSourceBox", QStringLiteral( "landDetailSource" ),
				tr( "Fine detail from" ), 1,
				{ { tr( "Nothing (our own normals only)" ), 0 },
				  { tr( "Vanilla's far terrain normals" ), 1 },
				  { tr( "Vanilla's normals, blended" ), 2 },
				  { tr( "Erosion (the grown pass)" ), 3 } },
				tr( "Where the fine relief in the far terrain's normal map comes from.\n"
					"Command line: --land-detail-source" ) );
			xP( f, "LodgenVanillaLodRootEdit", QStringLiteral( "vanillaLodRoot" ),
				tr( "Vanilla LOD root" ), QStringLiteral( "E:/Tools/Fallout 4/DataUnpacked/Data" ),
				tr( "The unpacked Data folder the vanilla far-terrain normals are read from.\n"
					"Command line: --vanilla-lod-root" ), true );
			xD( f, "LodgenLandShadeSpin", QStringLiteral( "landShade" ),
				tr( "Crevice shading" ), -3.242, -16.0, 16.0, 3, 0.1,
				tr( "How much the creases in the land darken the baked colour. 0 turns the\n"
					"crevice term off.\nCommand line: --land-shade" ) );
			xD( f, "LodgenLandGradeSpin", QStringLiteral( "landGrade" ),
				tr( "Colour grade" ), 1.0, 0.1, 4.0, 3, 0.01,
				tr( "Every baked colour texel is multiplied by this before it is written.\n"
					"1 is off and skips the branch, so the bake is unchanged.\n"
					"Command line: --grade" ) );
			xC( f, "LodgenBlendEdgesBox", QStringLiteral( "blendEdges" ),
				tr( "Quadrant edges" ), 1,
				{ { tr( "Hard" ), 0 }, { tr( "Cross-faded" ), 1 } },
				tr( "Cross-fades the neighbouring quadrant's composite over the margin below,\n"
					"either side of every 2,048-unit quadrant line. Cross-faded is the default;\n"
					"Hard is the bake without it.\nCommand line: --blend-edges" ) );
			xD( f, "LodgenBlendMarginSpin", QStringLiteral( "blendMargin" ),
				tr( "Quadrant margin" ), 128.0, 0.0, 1024.0, 1, 16.0,
				tr( "How wide that cross-fade is, in world units.\n"
					"Command line: --blend-margin" ) );
			landLay->addLayout( f.g );
		}

		// Erosion bungo asked for this one by name. Strength 0 is off and is the bake without it, byte for
		// byte, so the section can sit at its defaults without moving anything.
		QVBoxLayout * erosionLay = nullptr;
		makeCard( tr( "Erosion" ), erosionLay );
		{
			Form f = form( 0 );
			xD( f, "LodgenErosionSpin", QStringLiteral( "erosion" ),
				tr( "Strength" ), 0.0, 0.0, 4.0, 3, 0.05,
				tr( "How far the grown erosion pass moves the far terrain's relief. 0 is off and\n"
					"is the bake without it, byte for byte.\nCommand line: --erosion" ) );
			xI( f, "LodgenErosionIterationsSpin", QStringLiteral( "erosionIterations" ),
				tr( "Rounds" ), 1, 1, 8,
				tr( "How many feedback rounds the pass runs.\n"
					"Command line: --erosion-iterations" ) );
			xI( f, "LodgenErosionSeedSpin", QStringLiteral( "erosionSeed" ),
				tr( "Seed" ), 1, 0, 2000000000,
				tr( "The number the pass's randomness starts from; the same seed gives the same\n"
					"erosion every time.\nCommand line: --erosion-seed" ) );
			erosionLay->addLayout( f.g );
		}

		// ---- Sheets and cache -----------------------------------------------
		QVBoxLayout * sheetsLay = nullptr;
		makeCard( tr( "Sheets and cache" ), sheetsLay );
		{
			Form f = form( 0 );
			xC( f, "LodgenSheetFormatBox", QStringLiteral( "sheetFormat" ),
				tr( "Sheet format" ), 0,
				{ { tr( "Legacy (BC1, eight mips)" ), 0 },
				  { tr( "Vanilla (BC3, mips to 1x1)" ), 1 } },
				tr( "How a chunk's texture sheets are compressed and how far their mip chain\n"
					"goes. Legacy is what this fork has always written.\n"
					"Command line: --sheet-format" ) );
			// The tooltip described a decode cache this folder never was: it names the cleaned or upscaled
			// normal sheets, and since 2026-09-23 they are the pyramid's normal as well as the chunk sheets'.
			xP( f, "LodgenMsnCacheEdit", QStringLiteral( "msnCache" ),
				tr( "Normal sheets folder" ), QString(),
				tr( "A folder of cleaned or upscaled terrain normal sheets, one\n"
					"<world>.4.<x>.<y>_msn.DDS per chunk: the sheets' own folder, or the\n"
					"mod folder that holds them under Textures\\Terrain\\<world>. They are\n"
					"the chunk sheets' normal and the terrain pyramid's, reduced to its\n"
					"texel size; a chunk with no sheet keeps the normal from the heights.\n"
					"Empty: the last resource folder holding an upscaled set is used, if\n"
					"any. none: never.\n"
					"Command line: --msn-cache DIR|auto" ), true );
			sheetsLay->addLayout( f.g );
		}

		// ---- Ground cover ---------------------------------------------------
		QVBoxLayout * coverLay = nullptr;
		makeCard( tr( "Ground cover" ), coverLay );
		{
			Form f = form( 0 );
			xD( f, "LodgenCoverFullSpin", QStringLiteral( "coverFull" ),
				tr( "Full cover at" ), 96.0, 0.0, 255.0, 1, 4.0,
				tr( "The ground-cover density, on the record's own 0..255 scale, that counts as\n"
					"fully covered; anything denser paints the same.\n"
					"Command line: --cover-full" ) );
			coverLay->addLayout( f.g );
		}

		// Roads A folding section whose header check IS `--roads`: roads on is the default, and the rows under
		// it only mean anything while it is on.
		roadsCheck = new QCheckBox( tr( "Roads painted into the far terrain" ), page );
		roadsCheck->setObjectName( QStringLiteral( "LodgenRoadsCheck" ) );
		roadsCheck->setChecked( settings.value( QStringLiteral( "LodGeneration/roads" ), true ).toBool() );
		roadsCheck->setToolTip( tr( "Paints the road models' own diffuse into the far terrain sheets.\n"
			"Command line: --roads / --no-roads" ) );
		extras.insert( QStringLiteral( "roads" ), WwExtraRow{ roadsCheck, true } );
		roadsSection = new LodgenSection( roadsCheck, QStringLiteral( "Roads" ), false, page );
		coverLay->addWidget( roadsSection );
		{
			Form f = form( 24 );
			xD( f, "LodgenRoadDetailSpin", QStringLiteral( "roadDetail" ),
				tr( "Diffuse detail kept" ), 1.0, 0.0, 1.0, 2, 0.05,
				tr( "How much of the road texture's own pattern is printed into the sheet;\n"
					"0 paints its average colour instead.\nCommand line: --road-detail" ) );
			xD( f, "LodgenRoadGroundPaintSpin", QStringLiteral( "roadGroundPaint" ),
				tr( "Verge painted as road" ), 0.0, 0.0, 1.0, 2, 0.05,
				tr( "How strongly the ground-material shapes inside a road model are painted as\n"
					"road; 0 -- the default since 2026-09-12 -- leaves the landscape's own\n"
					"colour on the verge.\n"
					"Command line: --road-ground-paint" ) );
			xD( f, "LodgenRoadCoverSuppressSpin", QStringLiteral( "roadCoverSuppress" ),
				tr( "Cover suppressed under" ), 1.0, 0.0, 4.0, 2, 0.05,
				tr( "How much of the ground cover the road geometry removes from under itself.\n"
					"Command line: --road-cover-suppress" ) );
			xC( f, "LodgenRoadCompositeBox", QStringLiteral( "roadComposite" ),
				tr( "Pieces combine by" ), 0,
				{ { tr( "Highest piece wins" ), 0 }, { tr( "Blended together" ), 1 } },
				tr( "Where two road pieces overlap, whether the higher one overwrites the other\n"
					"or the two are blended.\nCommand line: --road-composite" ) );
			xB( f, "LodgenRoadRaisedCheck", QStringLiteral( "roadRaised" ),
				tr( "Paint raised road families" ), false,
				tr( "Bridges, overpasses and the other raised families are painted onto the\n"
					"ground they pass over as well.\n"
					"Command line: --road-raised / --no-road-raised" ) );
			xB( f, "LodgenRoadSidewalksCheck", QStringLiteral( "roadSidewalks" ),
				tr( "Paint sidewalks" ), true,
				tr( "Sidewalk models are painted like roads, with the texture they wear in game.\n"
					"Command line: --no-road-sidewalks turns them off" ) );
			xB( f, "LodgenFlatObjectsCheck", QStringLiteral( "flatObjects" ),
				tr( "Paint flat ground objects" ), true,
				tr( "Low objects lying on the ground (pads, tracks, paths, decals, flat debris)\n"
					"are painted with the texture they wear in game. Standing things stay out.\n"
					"The file lodgen_flat_objects.txt beside NifSkope overrides the rule per model\n"
					"or folder (bake / nobake lines); each bake writes a report beside its output.\n"
					"Command line: --no-flat-objects turns them off" ) );
			roadsSection->body()->setLayout( f.g );
			auto sync = [this]() {
				const bool on = roadsCheck->isChecked();
				for ( const char * k : { "roadDetail", "roadGroundPaint", "roadCoverSuppress",
						"roadComposite", "roadRaised", "roadSidewalks", "flatObjects" } )
					enableExtra( k, on );
			};
			connect( roadsCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// Object occlusion on the terrain OFF is the default and off is the rung's BYTES: the object term is
		// its own horizon march and returns exactly 1 where nothing occludes, so the multiply cannot move a
		// byte while the box is clear.
		terrainObjAoCheck = new QCheckBox( tr( "Far terrain shaded by the objects on it" ), page );
		terrainObjAoCheck->setObjectName( QStringLiteral( "LodgenTerrainObjectAoCheck" ) );
		terrainObjAoCheck->setChecked(
			settings.value( QStringLiteral( "LodGeneration/terrainObjectAo" ), false ).toBool() );
		terrainObjAoCheck->setToolTip( tr( "The placed objects cast their ambient occlusion onto the far terrain\n"
			"under them.\nCommand line: --terrain-object-ao / --no-terrain-object-ao" ) );
		extras.insert( QStringLiteral( "terrainObjectAo" ), WwExtraRow{ terrainObjAoCheck, false } );
		terrainObjAoSection = new LodgenSection( terrainObjAoCheck, QStringLiteral( "TerrainObjectAo" ), false, page );
		coverLay->addWidget( terrainObjAoSection );
		{
			Form f = form( 24 );
			xD( f, "LodgenTerrainObjectAoStrengthSpin", QStringLiteral( "terrainObjectAoStrength" ),
				tr( "Strength" ), 0.5, 0.0, 4.0, 2, 0.05,
				tr( "How dark that shading goes.\n"
					"Command line: --terrain-object-ao-strength" ) );
			terrainObjAoSection->body()->setLayout( f.g );
			auto sync = [this]() { enableExtra( "terrainObjectAoStrength", terrainObjAoCheck->isChecked() ); };
			connect( terrainObjAoCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// Water bodies in the landscape file A module of the `.lodl` writer, ON by default:
		// the file says where water is, body by body.
		waterBodiesCheck = new QCheckBox( tr( "Water bodies in the landscape file" ), page );
		waterBodiesCheck->setObjectName( QStringLiteral( "LodgenWaterBodiesCheck" ) );
		waterBodiesCheck->setChecked(
			settings.value( QStringLiteral( "LodGeneration/waterBodies" ), true ).toBool() );
		waterBodiesCheck->setToolTip( tr( "Writes each connected body of water, its shore and its flow into the\n"
			".lodl beside the landscape.\nCommand line: on by default; --no-water-bodies turns it off" ) );
		extras.insert( QStringLiteral( "waterBodies" ), WwExtraRow{ waterBodiesCheck, true } );
		waterBodiesSection = new LodgenSection( waterBodiesCheck, QStringLiteral( "WaterBodies" ), false, page );
		coverLay->addWidget( waterBodiesSection );
		{
			Form f = form( 24 );
			xI( f, "LodgenWaterBridgeSpin", QStringLiteral( "waterBridge" ),
				tr( "Bridge gap" ), 2, 0, 16,
				tr( "How many empty cells two patches of water may be apart and still count as\n"
					"one body.\nCommand line: --water-bridge" ) );
			xI( f, "LodgenWaterNearSpin", QStringLiteral( "waterNear" ),
				tr( "Near texels" ), 64, 0, 512,
				tr( "The texel width of the near band a body carries for the shore.\n"
					"Command line: --water-near" ) );
			xI( f, "LodgenWaterBodySamplesSpin", QStringLiteral( "waterBodySamples" ),
				tr( "Body samples" ), 0, 0, 4096,
				tr( "How many points inside each body are sampled; 0 lets the writer choose.\n"
					"Command line: --water-body-samples" ) );
			xI( f, "LodgenWaterFlowSamplesSpin", QStringLiteral( "waterFlowSamples" ),
				tr( "Flow samples" ), 0, 0, 4096,
				tr( "How many points the flow direction is measured at; 0 lets the writer\n"
					"choose.\nCommand line: --water-flow-samples" ) );
			xB( f, "LodgenWaterShoreCheck", QStringLiteral( "waterShore" ),
				tr( "Write the shore line" ), true,
				tr( "The outline where each body meets the land.\n"
					"Command line: --water-no-shore" ) );
			xB( f, "LodgenWaterFlowFieldCheck", QStringLiteral( "waterFlowField" ),
				tr( "Solve river flow" ), true,
				tr( "Each river gets its own flow direction and speed per texel, following\n"
					"its bends. Off writes one direction for the whole river.\n"
					"Command line: --water-flow-constant" ) );
			xP( f, "LodgenWaterVelocitiesEdit", QStringLiteral( "waterVelocities" ),
				tr( "Velocity plugin" ), QString(),
				tr( "A plugin that supplies measured water velocities instead of the writer's\n"
					"own estimate.\nCommand line: --water-velocities" ), false );
			waterBodiesSection->body()->setLayout( f.g );
			auto sync = [this]() {
				const bool on = waterBodiesCheck->isChecked();
				for ( const char * k : { "waterBridge", "waterNear", "waterBodySamples",
						"waterFlowSamples", "waterShore", "waterFlowField", "waterVelocities" } )
					enableExtra( k, on );
			};
			connect( waterBodiesCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// Aggregate impostors Ring 3's forested cells stand on one composited sheet instead of one card each.
		// Off by default, and it REFUSES IN WORDS without a card directory rather than writing an empty table.
		aggregateCheck = new QCheckBox( tr( "Aggregate impostors for forested cells" ), page );
		aggregateCheck->setObjectName( QStringLiteral( "LodgenAggregateCheck" ) );
		aggregateCheck->setChecked(
			settings.value( QStringLiteral( "LodGeneration/aggregate" ), false ).toBool() );
		aggregateCheck->setToolTip( tr( "In ring 3, a forested cell's trees are photographed together onto one\n"
			"sheet, composited from their own cards. Needs the impostor card folder.\n"
			"Command line: --aggregate / --no-aggregate" ) );
		extras.insert( QStringLiteral( "aggregate" ), WwExtraRow{ aggregateCheck, false } );
		aggregateSection = new LodgenSection( aggregateCheck, QStringLiteral( "Aggregate" ), false, page );
		coverLay->addWidget( aggregateSection );
		{
			Form f = form( 24 );
			xI( f, "LodgenAggregateMinSpin", QStringLiteral( "aggregateMin" ),
				tr( "Forested at" ), 8, 1, 256,
				tr( "How many tree placements make a cell forested enough to aggregate.\n"
					"Command line: --aggregate-min" ) );
			xI( f, "LodgenAggregateTileSpin", QStringLiteral( "aggregateTile" ),
				tr( "Frame size" ), 64, 8, 512,
				tr( "The long side of one aggregate frame, in texels.\n"
					"Command line: --aggregate-tile" ) );
			xI( f, "LodgenAggregateViewsSpin", QStringLiteral( "aggregateViews" ),
				tr( "Views" ), 8, 1, 32,
				tr( "How many directions around the cell are photographed.\n"
					"Command line: --aggregate-views" ) );
			aggregateSection->body()->setLayout( f.g );
			auto sync = [this]() {
				const bool on = aggregateCheck->isChecked();
				for ( const char * k : { "aggregateMin", "aggregateTile", "aggregateViews" } )
					enableExtra( k, on );
			};
			connect( aggregateCheck, &QCheckBox::toggled, this, sync );
			sync();
		}

		// ---- Objects --------------------------------------------------------
		/* The two native-pair modules and the two legacy chunk steps. Which
		 * pair is shown follows the target, in applyTarget below. */
		QVBoxLayout * objModLay = nullptr;
		makeCard( tr( "Object modules" ), objModLay );
		{
			Form f = form( 0 );
			xB( f, "LodgenNativeLadderCheck", QStringLiteral( "nativeLadder" ),
				tr( "Build the distance ladder" ), false,
				tr( "The object library carries several levels per mesh with a measured error\n"
					"for each, so the runtime can pick one by distance. Off, it is one level\n"
					"per mesh, the authored LOD model as is (the default).\n"
					"Command line: --native-ladder / --native-no-ladder" ) );
			xB( f, "LodgenNativeOccludersCheck", QStringLiteral( "nativeOccluders" ),
				tr( "Build the occluder boxes" ), true,
				tr( "The .lodi carries a box per large object so the runtime can skip what is\n"
					"behind it. Off, the box table is empty.\n"
					"Command line: --native-no-occluders" ) );
			xC( f, "LodgenNativeModeBox", QStringLiteral( "nativeMode" ),
				tr( "LOD mode" ), 1,
				{ { tr( "Cell-based" ), 0 }, { tr( "Object-based" ), 1 } },
				tr( "Object-based (default): connected building clusters with shared cluster bounds\n"
					"and exact XCRI PreCombined -> .lodi instance lookup (.lodi v14).\n"
					"Cell-based: legacy chunk/cell-oriented native bake (.lodi v13).\n"
					"Command line: --lod-mode object | cell" ) );
			xB( f, "LodgenMergeCheck", QStringLiteral( "merge" ),
				tr( "Merge the chunk shapes" ), true,
				tr( "After the chunks are written, the shapes in each are merged down to one per\n"
					"material the engine can tell apart.\n"
					"Command line: --merge / --no-merge" ) );
			xB( f, "LodgenKeepBtoCheck", QStringLiteral( "keepBto" ),
				tr( "Keep legacy .BTO chunks" ), false,
				tr( "The Fusion Shaders target builds the .BTO chunk files in a scratch folder and\n"
					"removes them once the texture arrays, the card arrays, the shape merge\n"
					"and the far-ring cut have read them: nothing after the bake reads them.\n"
					"On, they are left in the mod folder as bakes before 2026-09-16 left\n"
					"them, byte for byte. The manifest sidecar is kept either way, and the\n"
					"stock engine target is not affected.\nCommand line: --keep-bto" ) );
			xB( f, "LodgenHorizonFillCheck", QStringLiteral( "horizonFill" ),
				tr( "Fill W/N/S false-sea horizon rim" ), false,
				tr( "Lifts the authored -352 u flat seabed rim along the west, north and south\n"
					"edges of the .lodl into smooth rolling hills while keeping the real east\n"
					"coast untouched.\nCommand line: --horizon-fill" ) );
			xB( f, "LodgenExteriorOccludersCheck", QStringLiteral( "exteriorOccluders" ),
				tr( "Bake exterior occluders (.lodocc)" ), false,
				tr( "Emits conservative per-cell opaque building occluder meshes (.lodocc v1)\n"
					"beside .lodo/.lodi for frame-0 Reverse-Z Hi-Z pre-seeding.\n"
					"Command line: --exterior-occluders" ) );
			xB( f, "LodgenProxyFallbackCheck", QStringLiteral( "proxyFallback" ),
				tr( "Proxy fallback for modded statics" ), false,
				tr( "For modded statics that ship without authored _LOD.nif meshes, falls back\n"
					"to their near MODL simplified through the seam-preserving ladder.\n"
					"Command line: --proxy-fallback" ) );
			xB( f, "LodgenMegabufferCheck", QStringLiteral( "megabuffer" ),
				tr( "Quantized 36B megabuffer (.lodo v10)" ), false,
				tr( "Phase B: packs 36-byte quantized vertices with 6-byte axis-angle TBN and\n"
					"64 KiB streaming page tables into .lodo v10 for GPU-driven culling.\n"
					"Command line: --megabuffer" ) );
			xB( f, "LodgenGeomorphCheck", QStringLiteral( "geomorph" ),
				tr( "Emit geomorph sidecar (.lodgeo)" ), false,
				tr( "Computes per-vertex collapse-map geomorph deltas across .lodo ladder\n"
					"levels and writes a CRC32-verified .lodgeo sidecar beside .lodo." ) );
			xB( f, "LodgenMeshletsCheck", QStringLiteral( "meshlets" ),
				tr( "Hardware 64-tri meshlets + DAG + BVH8 + emitters (.lodml/.lodem)" ), false,
				tr( "Repacks .lodo clusters into 64-tri/64-vert VisBuffer meshlets with\n"
					"self-contained 8B attributes, re-partitioned DAG + BVH8 (.lodml v3), and\n"
					"distant night skyline far-emitter proxies (.lodem v1)." ) );
			xB( f, "LodgenTerrainErrorCheck", QStringLiteral( "terrainError" ),
				tr( "Adaptive CDLOD terrain error quadtree (.loderr)" ), false,
				tr( "Bakes a per-patch geometric error quadtree (.loderr v1) from .lodl\n"
					"so flat plains & ocean skip subdivision (-50% terrain triangles)." ) );
			xB( f, "LodgenEnvProbesCheck", QStringLiteral( "envProbes" ),
				tr( "Distant 32x32 octahedral reflection probes (.lodprb v2)" ), false,
				tr( "Bakes a coarse 6-mip RGBA8_UNORM octahedral probe grid (.lodprb v2) for\n"
					"far water/puddles, SSR/DXR miss fallback, rough specular IBL, and\n"
					"regional bounce GI (alpha = sky hit mask for live weather)." ) );
			xB( f, "LodgenClipmapSdfCheck", QStringLiteral( "clipmapSdf" ),
				tr( "Global 3-clipmap distance field (.lodsdf)" ), false,
				tr( "Bakes a 3-clipmap 64x64x32 SNORM8 1-Lipschitz terrain + building SDF\n"
					"(.lodsdf v1) for long-range ambient occlusion and distant shadows." ) );
			xB( f, "LodgenMipTailCheck", QStringLiteral( "mipTail" ),
				tr( "Resident <=64x64 texture mip-tail pack (.lodmt)" ), false,
				tr( "Packs all <=64x64 mips from every LOD DDS/Texture2DArray into one\n"
					"always-resident .lodmt v1 file for zero-pop-in fast travel." ) );
			xB( f, "LodgenPakCheck", QStringLiteral( "lodPak" ),
				tr( "Pack geometry & sidecars into single archive (.lodpak)" ), false,
				tr( "Consolidates .lodl/.lodo/.lodi/.lodml/.lodocc/.loderr/.lodprb/.lodsdf\n"
					"into one 4096-aligned .lodpak v1 file (faster MO2 USVFS; loose files & delta\n"
					"overlays still override cleanly)." ) );
			xB( f, "LodgenPakCleanLooseCheck", QStringLiteral( "lodPakArchiveOnly" ),
				tr( "Archive-only mode (move packed loose files to _loose_backup/)" ), false,
				tr( "After verifying .lodpak TOC CRC32, moves the packed loose files into\n"
					"_loose_backup/ so MO2 USVFS only mounts 1 archive file handle." ) );
			xB( f, "LodgenIncrementalDeltaCheck", QStringLiteral( "incrementalDelta" ),
				tr( "Incremental dirty-cell delta (.loddep -> _Delta.lodpak)" ), false,
				tr( "Tracks per-cell dependency hashes in .loddep; when a mod edits a few\n"
					"cells, emits a lightweight _Delta.lodpak overlay without touching the base archive." ) );
			xB( f, "LodgenConsolidateCheck", QStringLiteral( "consolidateFslod" ),
				tr( "Emit unified 3-file .fslod bundles (Zstd compressed)" ), false,
				tr( "Consolidates all sidecars into 3 Zstd-compressed, 4096-aligned .fslod\n"
					"files (.world.fslod, .geom.fslod, .place.fslod) with 0 duplicate 16-tri verts." ) );
			xC( f, "LodgenAtlasFormatBox", QStringLiteral( "atlasFormat" ),
				tr( "Atlas format" ), -1,
				{ { tr( "Match the target" ), -1 },
				  { tr( "BC1 (one-bit alpha)" ), 1 },
				  { tr( "BC3 (eight-bit alpha)" ), 0 } },
				tr( "How the packed object atlas is compressed. Matching the target is what the\n"
					"panel has always done: BC1 for the stock engine, which is what vanilla\n"
					"ships, BC3 for Fusion Shaders.\nCommand line: --atlas-bc1" ) );
			objModLay->addLayout( f.g );
		}

		// ---- Run ------------------------------------------------------------
		QVBoxLayout * runLay = nullptr;
		makeCard( tr( "Run" ), runLay );
		{
			Form f = form( 0 );
			xI( f, "LodgenThreadsSpin", QStringLiteral( "threads" ),
				tr( "Model threads" ), 0, 0, 64,
				tr( "How many threads read and build models. 0 is one per core; 1 is the exact\n"
					"way back to a serial run.\nCommand line: --threads" ) );
			xI( f, "LodgenChunkThreadsSpin", QStringLiteral( "chunkThreads" ),
				tr( "Chunk threads" ), 0, 0, 64,
				tr( "How many chunks are baked at once. 0 = auto (balanced for cores/RAM);\n"
					"1 = serial chunk execution.\nCommand line: --chunk-threads" ) );
			// REBAKE ONLY WHAT CHANGED: INCR1's `--incremental` as a standing row, OFF by default -- with it
			// off the bake is byte for byte what it was.
			xB( f, "LodgenIncrementalCheck", QStringLiteral( "incremental" ),
				tr( "Rebake only what changed" ), false,
				tr( "Keep a bake record in the output folder and, on the next run, rebuild only\n"
					"the chunks whose plugins, models or textures changed. The first run bakes\n"
					"everything and writes the record. Another range or chunk size, a changed\n"
					"setting, or texture arrays, the object atlas or card arrays ticked: the\n"
					"run bakes everything again and says why. One chunk size at a time. A model\n"
					"or texture edited while FusionSkope stays open is seen after a restart.\n"
					"Command line: --incremental" ) );
			if ( wwEnvIsSet( "WW_LODGEN_INCREMENTAL" ) )
				if ( auto * c = qobject_cast<QCheckBox *>( extras.value( QStringLiteral( "incremental" ) ).field ) )
					c->setChecked( wwEnvInt( "WW_LODGEN_INCREMENTAL" ) != 0 );
			runLay->addLayout( f.g );
		}

		// The stochastic sample's own numbers belong to the SELECTOR when a stochastic mode is chosen: those
		// rows go away rather than sit there disagreeing with the mode above them.
		{
			auto sync = [this]() {
				const int mode = xi( "landSample" );
				const bool own = mode < 2;
				for ( const char * k : { "landHex", "landWarp", "landMipBias" } )
					showExtra( k, own );
				enableExtra( "landDetail", mode == 1 );
			};
			connect( qobject_cast<QComboBox *>( extras.value( QStringLiteral( "landSample" ) ).field ),
				&QComboBox::currentIndexChanged, this, [sync]( int ) { sync(); } );
			sync();
		}
		// the guide's three numbers mean nothing while the rule is off
		{
			auto sync = [this]() {
				const bool on = xi( "landGuide" ) != 0;
				for ( const char * k : { "landGuideStrength", "landGuideScale", "landGuideSlope" } )
					enableExtra( k, on );
			};
			connect( qobject_cast<QComboBox *>( extras.value( QStringLiteral( "landGuide" ) ).field ),
				&QComboBox::currentIndexChanged, this, [sync]( int ) { sync(); } );
			sync();
		}
		// erosion's rounds and seed mean nothing at strength 0
		{
			auto sync = [this]() {
				const bool on = xf( "erosion" ) > 0.0f;
				enableExtra( "erosionIterations", on );
				enableExtra( "erosionSeed", on );
			};
			connect( qobject_cast<QDoubleSpinBox *>( extras.value( QStringLiteral( "erosion" ) ).field ),
				&QDoubleSpinBox::valueChanged, this, [sync]( double ) { sync(); } );
			sync();
		}

		// ---- Chunk range ----------------------------------------------------
		/* One widget, so the whole section greys together while no chunk
		 * output is ticked: the range means nothing to a whole-worldspace file. */
		auto * rangeCard = new QFrame( page );
		rangeCard->setObjectName( QStringLiteral( "Card" ) );
		rangeCard->setMinimumWidth( 0 );
		rangeCard->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
		rangeBox = rangeCard;
		{
			auto * v = new QVBoxLayout( rangeBox );
			v->setContentsMargins( 6, 6, 6, 6 );
			v->setSpacing( 6 );
			auto * hdr = new QLabel( tr( "Chunk range" ), rangeBox );
			hdr->setObjectName( QStringLiteral( "GroupTitle" ) );
			v->addWidget( hdr );
			auto * hint = new QLabel( tr( "Object and legacy terrain chunks only. The landscape file and the "
				"heightmap always cover the whole worldspace." ), rangeBox );
			hint->setWordWrap( true );
			hint->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
			v->addWidget( hint );
			Form f = form( 0 );
			auto makeSpin = [this, &settings]( const QString & key, int value ) {
				auto * spin = new QSpinBox( rangeBox );
				spin->setRange( -512, 511 );
				spin->setValue( settings.value( QStringLiteral( "LodGeneration/" ) + key, value ).toInt() );
				spin->setObjectName( QStringLiteral( "Lodgen" ) + key + QStringLiteral( "Spin" ) );
				return spin;
			};
			x0Spin = makeSpin( QStringLiteral( "West" ), -24 );
			f.add( rangeBox, tr( "West cell" ), x0Spin );
			x1Spin = makeSpin( QStringLiteral( "East" ), -13 );
			f.add( rangeBox, tr( "East cell" ), x1Spin );
			y0Spin = makeSpin( QStringLiteral( "South" ), 20 );
			f.add( rangeBox, tr( "South cell" ), y0Spin );
			y1Spin = makeSpin( QStringLiteral( "North" ), 31 );
			f.add( rangeBox, tr( "North cell" ), y1Spin );
			dimBox = new QComboBox( rangeBox );
			dimBox->addItem( tr( "all rings (4+8+16+32)" ) );
			for ( int d : { 4, 8, 16, 32 } )
				dimBox->addItem( QString::number( d ) );
			dimBox->setToolTip( tr( "Which LOD ring to write. A ring is the chunk size in cells; the engine\nshows the wider rings further away." ) );
			wwGuardWheel( dimBox );
			f.add( rangeBox, tr( "Chunk size" ), dimBox );
			wholeButton = new QPushButton( tr( "Whole worldspace" ), rangeBox );
			wholeButton->setObjectName( QStringLiteral( "LodgenWholeWorldButton" ) );
			wholeButton->setToolTip( tr( "Set the range to every cell the worldspace has." ) );
			f.g->addWidget( wholeButton, f.row++, 1, Qt::AlignLeft );
			connect( wholeButton, &QPushButton::clicked, this, [this]() { fillWholeWorld(); } );
			v->addLayout( f.g );
		}
		layout->addWidget( rangeBox );
		layout->addStretch( 1 );
		auto syncRange = [this]() { rangeBox->setEnabled( objectPassOn() || btrCheck->isChecked() ); };
		connect( objectsCheck, &QCheckBox::toggled, this, syncRange );
		connect( nativeCheck, &QCheckBox::toggled, this, syncRange );
		connect( btrCheck, &QCheckBox::toggled, this, syncRange );
		syncRangeRows = syncRange;
		syncRange();

		// ---- Progress: the map and the bar, on the splitter's lower pane ----
		auto * progressPage = new QWidget( splitter );
		progressPage->setObjectName( QStringLiteral( "LodgenProgressPage" ) );
		progressPage->setStyleSheet( QStringLiteral(
			"QWidget#LodgenProgressPage { background: %1; border-top: 1px solid %2; }" )
			.arg( wwSkinColor( "bgPanel" ), wwSkinColor( "borderPanel" ) ) );
		auto * pOuter = new QVBoxLayout( progressPage );
		pOuter->setContentsMargins( 0, 9, 0, 0 );
		pOuter->setSpacing( 6 );
		auto * progressCard = new QFrame( progressPage );
		progressCard->setObjectName( QStringLiteral( "Card" ) );
		pOuter->addWidget( progressCard, 1 );
		auto * pl = new QVBoxLayout( progressCard );
		pl->setContentsMargins( 6, 6, 6, 6 );
		pl->setSpacing( 6 );
		auto * progHdr = new QLabel( tr( "Progress" ), progressCard );
		progHdr->setObjectName( QStringLiteral( "GroupTitle" ) );
		pl->addWidget( progHdr );
		map = new LodgenProgressMap( progressCard );
		map->setMinimumSize( 96, 96 );
		map->setMaximumHeight( 112 );
		pl->addWidget( map, 1 );
		progress = new QProgressBar( progressCard );
		progress->setObjectName( QStringLiteral( "LodgenProgressBar" ) );
		progress->setRange( 0, 100 );
		progress->setValue( 0 );
		progress->setTextVisible( true );
		progress->setFormat( tr( "Idle" ) );
		progress->setStyleSheet( QStringLiteral( "QProgressBar { color: %1; }" )
			.arg( wwSkinColor( "textMuted" ) ) );
		pl->addWidget( progress );
		previewCheck = new QCheckBox( tr( "Show chunks in the viewport as they finish" ), progressCard );
		previewCheck->setChecked( true );
		previewCheck->setToolTip( tr( "Each finished .bto/.btr chunk is added to the workspace at its world position,\nwith the viewport set to an orthographic top view. The .lodl is not a mesh; it\npaints the map above instead." ) );
		pl->addWidget( previewCheck );
		{
			Form f = form( 0 );
			previewLabel = new QLabel( tr( "Preview channel" ), progressCard );
			previewBox = new QComboBox( progressCard );
			previewBox->setMinimumWidth( 0 );
			previewBox->setSizeAdjustPolicy( QComboBox::AdjustToMinimumContentsLengthWithIcon );
			previewBox->setMinimumContentsLength( 6 );
			previewBox->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
			previewBox->addItem( tr( "Off (normal shading)" ), 0 );
			previewBox->addItem( tr( "Identity - hashed colour per object" ), 1 );
			previewBox->addItem( tr( "Identity - raw R+G bytes" ), 2 );
			previewBox->addItem( tr( "Ambient occlusion (B)" ), 3 );
			previewBox->addItem( tr( "Tree sway / shore proximity (A)" ), 4 );
			previewBox->addItem( tr( "Terrain material class (R, hashed)" ), 5 );
			previewBox->addItem( tr( "Terrain wetness (G)" ), 6 );
			previewBox->setToolTip( tr( "Draw one generated vertex channel flat, with no textures or lighting.\nOnly for an open .bto or .btr - on any other mesh these channels mean\nsomething else." ) );
			wwGuardWheel( previewBox );
			f.g->addWidget( previewLabel, f.row, 0 );
			f.g->addWidget( previewBox, f.row++, 1 );
			pl->addLayout( f.g );
			connect( previewBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), this, [this]( int i ) {
				wwLodChannelView = previewBox->itemData( i ).toInt();
				if ( skope && skope->getGLView() )
					skope->getGLView()->update();
			} );
		}
		splitter->addWidget( progressPage );
		splitter->setStretchFactor( 0, 5 );
		splitter->setStretchFactor( 1, 1 );
		{
			QList<int> sizes;
			for ( const QVariant & v : settings.value( QStringLiteral( "LodGeneration/split" ) ).toList() )
				sizes << v.toInt();
			if ( sizes.size() == 2 && sizes[0] > 0 && sizes[1] > 0 )
				splitter->setSizes( sizes );
			else
				splitter->setSizes( { 780, 180 } );
			connect( splitter, &QSplitter::splitterMoved, this, [this]( int, int ) {
				QVariantList out;
				for ( int s : splitter->sizes() )
					out << s;
				QSettings().setValue( QStringLiteral( "LodGeneration/split" ), out );
			} );
		}

		// ---- The action bar: summary text above a dedicated footer button row --
		auto * actionBar = new QWidget( sidePanel );
		actionBar->setObjectName( QStringLiteral( "LodgenActionBar" ) );
		actionBar->setAttribute( Qt::WA_StyledBackground, true );
		actionBar->setStyleSheet( QStringLiteral( "#LodgenActionBar { background: %1; border-top: 1px solid %2; }" )
			.arg( wwSkinColor( "bgPanel" ), wwSkinColor( "borderDim" ) ) );
		auto * ab = new QVBoxLayout( actionBar );
		ab->setContentsMargins( 0, 6, 0, 0 );
		ab->setSpacing( 6 );
		summary = new QLabel( actionBar );
		summary->setObjectName( QStringLiteral( "LodgenSummaryLabel" ) );
		summary->setWordWrap( true );
		summary->setTextInteractionFlags( Qt::TextSelectableByMouse );
		// THE RESULT LINE, under the summary in the pinned bar: what the last run cost, by stage.
		resultLabel = new QLabel( actionBar );
		resultLabel->setObjectName( QStringLiteral( "LodgenResultLabel" ) );
		resultLabel->setWordWrap( true );
		resultLabel->setTextInteractionFlags( Qt::TextSelectableByMouse );
		resultLabel->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		resultLabel->setVisible( false );
		ab->addWidget( summary );
		ab->addWidget( resultLabel );
		{
			auto * btnRow = new QHBoxLayout();
			btnRow->setContentsMargins( 0, 0, 0, 0 );
			btnRow->setSpacing( 6 );
			preflightButton = new QPushButton( tr( "Pre-Flight Check" ), actionBar );
			preflightButton->setObjectName( QStringLiteral( "LodgenPreflightButton" ) );
			preflightButton->setToolTip( tr( "Validates plugins, worldspace, output folder, free disk space, and active Fusion Shaders LOD outputs." ) );
			preflightButton->setMinimumHeight( 24 );
			preflightButton->setMaximumHeight( 24 );
			btnRow->addWidget( preflightButton, 0 );
			btnRow->addStretch( 1 );
			startButton = new QPushButton( tr( "Generate" ), actionBar );
			startButton->setObjectName( QStringLiteral( "LodgenGenerateButton" ) );
			startButton->setDefault( true );
			startButton->setMinimumHeight( 24 );
			startButton->setMaximumHeight( 24 );
			// its primary look is res/style.qss's QPushButton#LodgenGenerateButton (skin names primary*)
			cancelButton = new QPushButton( tr( "Cancel" ), actionBar );
			cancelButton->setObjectName( QStringLiteral( "LodgenCancelButton" ) );
			cancelButton->setEnabled( false );
			cancelButton->setMinimumHeight( 24 );
			cancelButton->setMaximumHeight( 24 );
			btnRow->addWidget( startButton, 0 );
			btnRow->addWidget( cancelButton, 0 );
			ab->addLayout( btnRow );
		}
		sideLay->addWidget( actionBar, 0 );

		// every number is the fork's one number field: drag to scrub, click to type
		for ( QSpinBox * s : { aoSpin, ovSpin, trisSpin, shoreDensitySpin, x0Spin, x1Spin, y0Spin, y1Spin,
				aoSkirtSpin, cullMarginSpin, tintSpin } )
			wwMakeScrubField( s );

		// The target hides what its reader cannot use and, when CHOSEN, ticks what it needs. Restoring a saved
		// target only hides; the ticks come back from their own settings.
		auto applyTarget = [this]( bool chosen ) {
			const bool cs = fo4cs();
			lodtSection->setVisible( cs );
			heightmapSection->setVisible( cs );
			// Fusion Shaders ONLY: hide legacy .bto/.btr controls from clutter
			identityCheck->setVisible( false );
			identityCheck->setChecked( false );
			swayCheck->setVisible( cs );
			channelsCheck->setVisible( cs );
			arraysCheck->setVisible( cs );
			impostorLevelBox->setVisible( cs );
			impostorLevelLabel->setVisible( cs );
			terrainIdCheck->setVisible( false );
			terrainIdCheck->setChecked( false );
			objectsCheck->setVisible( false );
			nativeCheck->setVisible( true );
			btrSection->setVisible( false );
			atlasCheck->setVisible( false );
			vtBtrCheck->setVisible( false );
			vtSection->setVisible( cs );
			if ( outRootLabel ) outRootLabel->setVisible( cs );
			if ( outRootName ) outRootName->setVisible( cs );
			showExtra( "keepBto", false );
			showExtra( "horizonFill", cs );
			showExtra( "exteriorOccluders", cs );
			showExtra( "proxyFallback", cs );
			showExtra( "megabuffer", cs );
			showExtra( "geomorph", cs );
			showExtra( "nativeLadder", cs );
			showExtra( "nativeOccluders", cs );
			showExtra( "nativeMode", cs );
			showExtra( "merge", false );
			showExtra( "atlasFormat", false );
			if ( chosen ) {
				lodtCheck->setChecked( cs );
				heightmapCheck->setChecked( cs );
				// NOT ticked by the FO4CS target any more: bungo's 15:56 ruling is that the LEGACY files carry
				// no FO4CS data even under that target -- the .lod* files above are where it lives.
				identityCheck->setChecked( false );
				terrainIdCheck->setChecked( false );
				objectsCheck->setChecked( true );
				nativeCheck->setChecked( cs );
				btrCheck->setChecked( !cs );
			}
			/* The rows below the head grey against whichever head is OFFERED,
			 * so hiding one has to re-run them; and the chunk range follows the
			 * same answer. */
			if ( syncObjectRows )
				syncObjectRows();
			if ( syncRangeRows )
				syncRangeRows();
			refreshSummary();
		};
		connect( targetBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
			[applyTarget]( int ) { applyTarget( true ); } );
		applyTarget( false );

		auto setObjCheck = [this]( const char * objName, bool v ) {
			if ( auto * cb = findChild<QCheckBox *>( QString::fromLatin1( objName ) ) )
				cb->setChecked( v );
		};
		auto applyPreset = [this, setObjCheck]( int idx ) {
			if ( idx == 3 ) return; // Custom
			lodtCheck->setChecked( true );
			heightmapCheck->setChecked( true );
			nativeCheck->setChecked( true );
			swayCheck->setChecked( true );
			arraysCheck->setChecked( true );
			setObjCheck( "LodgenHorizonFillCheck", true );
			setObjCheck( "LodgenMegabufferCheck", true );
			if ( idx == 0 ) { // Recommended
				aoSpin->setValue( 8 );
				ovSpin->setValue( 8 );
				setObjCheck( "LodgenExteriorOccludersCheck", true );
				setObjCheck( "LodgenProxyFallbackCheck", true );
				setObjCheck( "LodgenNativeLadderCheck", false );
				setObjCheck( "LodgenGeomorphCheck", false );
				setObjCheck( "LodgenMeshletsCheck", true );
				setObjCheck( "LodgenTerrainErrorCheck", true );
				setObjCheck( "LodgenEnvProbesCheck", true );
				setObjCheck( "LodgenMipTailCheck", false );
			} else if ( idx == 1 ) { // Fast Preview
				aoSpin->setValue( 4 );
				ovSpin->setValue( 4 );
				setObjCheck( "LodgenExteriorOccludersCheck", false );
				setObjCheck( "LodgenProxyFallbackCheck", false );
				setObjCheck( "LodgenNativeLadderCheck", false );
				setObjCheck( "LodgenGeomorphCheck", false );
				setObjCheck( "LodgenMeshletsCheck", false );
				setObjCheck( "LodgenTerrainErrorCheck", false );
				setObjCheck( "LodgenEnvProbesCheck", false );
				setObjCheck( "LodgenMipTailCheck", false );
			} else if ( idx == 2 ) { // Ultra
				aoSpin->setValue( 16 );
				ovSpin->setValue( 16 );
				setObjCheck( "LodgenExteriorOccludersCheck", true );
				setObjCheck( "LodgenProxyFallbackCheck", true );
				setObjCheck( "LodgenNativeLadderCheck", true );
				setObjCheck( "LodgenGeomorphCheck", true );
				setObjCheck( "LodgenMeshletsCheck", true );
				setObjCheck( "LodgenTerrainErrorCheck", true );
				setObjCheck( "LodgenEnvProbesCheck", true );
				setObjCheck( "LodgenMipTailCheck", true );
			}
			refreshSummary();
		};
		connect( presetBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
			[this, applyPreset]( int i ) {
				QSettings().setValue( QStringLiteral( "LodGeneration/preset" ), i );
				applyPreset( i );
			} );
		connect( preflightButton, &QPushButton::clicked, this, [this]() {
			QStringList issues, okItems;
			const int plugCount = pluginList ? pluginList->count() : 0;
			if ( plugCount <= 0 )
				issues << tr( "No plugins selected" );
			else
				okItems << tr( "%1 plugin(s)" ).arg( plugCount );
			const QString ws = wsBox->currentText().trimmed();
			if ( ws.isEmpty() )
				issues << tr( "No worldspace selected" );
			else
				okItems << ws;
			const QString out = outputDir();
			if ( out.isEmpty() ) {
				issues << tr( "Output mod folder is empty" );
			} else {
				QStorageInfo si( QFileInfo( out ).exists() ? out : QFileInfo( out ).absolutePath() );
				if ( si.isValid() && si.isReady() ) {
					const double freeGb = double( si.bytesAvailable() ) / ( 1024.0 * 1024.0 * 1024.0 );
					okItems << tr( "%1 GB free" ).arg( freeGb, 0, 'f', 1 );
					if ( freeGb < 2.0 )
						issues << tr( "Low disk space (< 2 GB)" );
				}
			}
			QStringList outs;
			if ( lodtCheck->isChecked() ) outs << ( xb( "horizonFill" ) ? QStringLiteral( ".lodl+horizon" ) : QStringLiteral( ".lodl" ) );
			if ( heightmapCheck->isChecked() ) outs << QStringLiteral( ".HeightMap.dds" );
			if ( nativeCheck->isChecked() ) outs << ( xb( "megabuffer" ) ? QStringLiteral( ".lodo v10 (36B+Zstd)" ) : QStringLiteral( ".lodo/.lodi" ) );
			if ( xb( "exteriorOccluders" ) ) outs << QStringLiteral( ".lodocc" );
			if ( xb( "geomorph" ) ) outs << QStringLiteral( ".lodgeo" );
			if ( xb( "meshlets" ) ) outs << QStringLiteral( ".lodml/.lodem" );
			if ( xb( "terrainError" ) ) outs << QStringLiteral( ".loderr" );
			if ( xb( "envProbes" ) ) outs << QStringLiteral( ".lodprb" );
			if ( xb( "mipTail" ) ) outs << QStringLiteral( ".lodmt" );
			if ( xb( "lodPak" ) ) outs << ( xb( "lodPakArchiveOnly" ) ? QStringLiteral( ".lodpak (archive-only)" ) : QStringLiteral( ".lodpak" ) );
			if ( xb( "incrementalDelta" ) ) outs << QStringLiteral( ".loddep/_Delta.lodpak" );
			if ( xb( "consolidateFslod" ) ) outs << QStringLiteral( "3x .fslod (Zstd)" );
			resultLabel->setVisible( true );
			if ( issues.isEmpty() ) {
				resultLabel->setStyleSheet( QStringLiteral( "color: #4ade80;" ) );
				resultLabel->setText( tr( "Pre-flight READY: %1 | Outputs: %2" ).arg( okItems.join( QStringLiteral( ", " ) ), outs.join( QStringLiteral( ", " ) ) ) );
			} else {
				resultLabel->setStyleSheet( QStringLiteral( "color: #fbbf24;" ) );
				resultLabel->setText( tr( "Pre-flight WARN: %1" ).arg( issues.join( QStringLiteral( "; " ) ) ) );
			}
		} );

		connect( sourceBox, QOverload<int>::of( &QComboBox::currentIndexChanged ), this,
			[this]( int ) { applySource( true ); } );
		applySource( false );

		// the summary follows every setting it reads
		for ( QCheckBox * c : { lodtCheck, heightmapCheck, objectsCheck, nativeCheck, btrCheck, texCheck,
				coverCheck, vtCheck, vtBtrCheck, arraysCheck, identityCheck } )
			connect( c, &QCheckBox::toggled, this, [this]( bool ) { refreshSummary(); } );
		connect( lodtAoOnlyRadio, &QRadioButton::toggled, this, [this]( bool ) { refreshSummary(); } );
		for ( QSpinBox * s : { x0Spin, x1Spin, y0Spin, y1Spin } )
			connect( s, QOverload<int>::of( &QSpinBox::valueChanged ), this, [this]( int ) { refreshSummary(); } );
		for ( QComboBox * c : { dimBox, heightmapSizeBox, vtFinestBox, terrainBox, outsideBox } )
			connect( c, QOverload<int>::of( &QComboBox::currentIndexChanged ), this, [this]( int ) { refreshSummary(); } );
		connect( outEdit, &QLineEdit::textChanged, this, [this]( const QString & ) { refreshSummary(); } );

		connect( startButton, &QPushButton::clicked, this, [this]() { start(); } );
		connect( cancelButton, &QPushButton::clicked, this, [this]() {
			cancelFlag = true;
			progress->setFormat( tr( "cancelling\u2026" ) );
		} );
		if ( skope )
			connect( skope, &NifSkope::completeLoading, this,
				[this]( bool, QString & ) { refreshPreviewAvailability(); } );
		refreshPreviewAvailability();
		refreshWorldspaces();
	}

	~LodgenPanel() override
	{
		cancelFlag = true;
		if ( worker.joinable() )
			worker.join();
		// the emitter is process-wide: a panel that goes away mid-run must not
		// leave it armed for whatever arms it next
		if ( lodgenNativeActive() )
			lodgenNativeEnd();
		restoreManagerFolders();
	}

	/*! The preview only means anything on generated LOD, so it is only offered
	 *  there. Switching to another file turns it off rather than leaving a
	 *  stale mode painting an unrelated mesh's vertex colours. */
	void refreshPreviewAvailability()
	{
		bool isLod = false;
		if ( skope ) {
			const QString name = skope->getNifModel()
				? skope->getNifModel()->getFileInfo().fileName().toLower() : QString();
			isLod = name.endsWith( QLatin1String( ".bto" ) ) || name.endsWith( QLatin1String( ".btr" ) );
		}
		previewBox->setEnabled( isLod );
		previewLabel->setEnabled( isLod );
		if ( !isLod && wwLodChannelView != 0 ) {
			previewBox->setCurrentIndex( 0 );
			wwLodChannelView = 0;
			if ( skope && skope->getGLView() )
				skope->getGLView()->update();
		}
	}

protected:
	/*! The dock is built and hidden at startup; the first time it is actually
	 *  opened, MO2 mode re-reads the profile (it may have changed since) and
	 *  pays for the file count it skipped while nobody could see it. */
	void showEvent( QShowEvent * e ) override
	{
		QWidget::showEvent( e );
		if ( !shownOnce ) {
			shownOnce = true;
			if ( mo2Mode() || mo2DiskMode() )
				applySource( false );
		}
	}

private:
	QToolButton * browseDirButton( QWidget * parent, QLineEdit * edit, const QString & title )
	{
		auto * b = new QToolButton( parent );
		b->setText( QStringLiteral( "\u2026" ) );
		b->setFixedSize( 24, 24 );
		b->setStyleSheet( QStringLiteral(
			"QToolButton { background: %1; border: 1px solid %2; border-radius: 3px; color: %3; padding: 0px; }"
			"QToolButton:hover { background: %4; }"
			"QToolButton:pressed { background: %5; }" )
			.arg( wwSkinColor( "bgBtn" ), wwSkinColor( "borderBtn" ), wwSkinColor( "text" ),
				wwSkinColor( "bgBtnHover" ), wwSkinColor( "bgBtnDown" ) ) );
		connect( b, &QToolButton::clicked, this, [this, edit, title]() {
			const QString d = QFileDialog::getExistingDirectory( this, title, edit->text() );
			if ( !d.isEmpty() ) {
				edit->setText( d );
				edit->setCursorPosition( 0 );
			}
		} );
		return b;
	}

	QString pluginString() const
	{
		QStringList files;
		for ( int i = 0; i < pluginList->count(); i++ )
			files.append( pluginList->item( i )->text() );
		return files.join( QChar( ',' ) );
	}

	// ---- the source: Specified, or Mod Organizer 2 -------------------------

	bool mo2Mode() const { return sourceBox->currentData().toInt() == 1; }
	//! Mod Organizer 2 profile: the profile read off disk
	bool mo2DiskMode() const { return sourceBox->currentData().toInt() == 2; }

	//! The game's own Data folder - under MO2 this is the VIRTUAL one.
	static QString gameDataDir()
	{
		const QString p = Game::GameManager::path( Game::FALLOUT_4 );
		return p.isEmpty() ? QString() : QDir::cleanPath( p + QStringLiteral( "/Data" ) );
	}

	QStringList resourceRows() const
	{
		QStringList rows;
		for ( int i = 0; i < resourceList->count(); i++ )
			rows.append( resourceList->item( i )->text() );
		return rows;
	}

	//! The stack the run reads, LAST WINS. Specified: the game's Data underneath, then the rows in order.
	QStringList resourceStack() const
	{
		if ( mo2DiskMode() )
			return mo2DiskStack;
		if ( mo2Mode() )
			return lodgenMo2Stack( gameDataDir(), mo2Plugins );
		const QStringList rows = resourceRows();
		if ( rows.isEmpty() )
			return QStringList();
		QStringList stack;
		if ( !gameDataDir().isEmpty() )
			stack << gameDataDir();
		return stack + rows;
	}

	//! Hand the stack to the generator AND to the renderer, so a mod's trees photograph with their own textures
	//! and the viewport shows what the bake will see.
	void installResources()
	{
		const QStringList stack = resourceStack();
		lodgenSetResources( stack );
		if ( stack.isEmpty() ) {
			restoreManagerFolders();
			return;
		}
		if ( !managerFoldersPushed ) {
			savedManagerFolders = Game::GameManager::folders( Game::FALLOUT_4 );
			managerFoldersPushed = true;
		}
		QStringList view = lodgenResourceSearchPaths();
		for ( const QString & f : savedManagerFolders )
			if ( !view.contains( f, Qt::CaseInsensitive ) )
				view.append( f );
		Game::GameManager::update_folders( Game::FALLOUT_4, view );
		Game::GameManager::close_resources();
	}

	void restoreManagerFolders()
	{
		if ( !managerFoldersPushed )
			return;
		managerFoldersPushed = false;
		Game::GameManager::update_folders( Game::FALLOUT_4, savedManagerFolders );
		Game::GameManager::close_resources();
	}

	//! Switching the source reshapes the section: Specified shows the Resources list and lets you order the
	//! plugins; Mod Organizer 2 fills the plugin list from the profile's own plugins.txt and makes it read
	//! only, because the order is MO2's.
	void applySource( bool userChose )
	{
		const bool disk = mo2DiskMode();
		const bool mo2 = mo2Mode() || disk;
		resourceHost->setVisible( !mo2 );
		resourceLabel->setVisible( !mo2 );
		for ( QWidget * w : { static_cast<QWidget *>( mo2ProfileHost ), static_cast<QWidget *>( mo2ProfileLabel ),
				static_cast<QWidget *>( mo2ModsHost ), static_cast<QWidget *>( mo2ModsLabel ),
				static_cast<QWidget *>( mo2StackList ), static_cast<QWidget *>( mo2StackLabel ) } )
			w->setVisible( disk );
		if ( !disk ) {
			mo2DiskStack.clear();
			mo2DiskError.clear();
			mo2StackList->clear();
		}
		pluginList->setDragDropMode( mo2 ? QAbstractItemView::NoDragDrop : QAbstractItemView::InternalMove );
		for ( QWidget * b : pluginButtons )
			b->setEnabled( !mo2 );
		if ( !mo2 ) {
			mo2Plugins.clear();
			sourceStatus->setText( QString() );
			sourceStatus->setVisible( false );
			if ( userChose && !specifiedPlugins.isEmpty() ) {
				// your own list, exactly as it was when MO2 took the list over
				pluginList->clear();
				pluginList->addItems( specifiedPlugins );
				specifiedPlugins.clear();
				scheduleWorldspaceRefresh();
			}
			refreshSummary();
			return;
		}
		if ( specifiedPlugins.isEmpty() ) {
			for ( int i = 0; i < pluginList->count(); i++ )
				specifiedPlugins << pluginList->item( i )->text();
		}
		sourceStatus->setVisible( true );
		if ( disk ) {
			applyMo2Disk();
			return;
		}
		if ( !lodgenUnderMo2() ) {
			mo2Plugins.clear();
			sourceStatus->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "danger" ) ) );
			sourceStatus->setText( mo2Refusal() );
			refreshSummary();
			return;
		}
		QString perr;
		mo2Plugins = lodgenReadPluginsTxt( lodgenPluginsTxtPath(), &perr );
		const QString data = gameDataDir();
		const QStringList stack = lodgenMo2Stack( data, mo2Plugins );
		int archives = 0;
		for ( const QString & e : stack )
			if ( !QFileInfo( e ).isDir() )
				archives++;
		pluginList->clear();
		for ( const QString & p : mo2Plugins ) {
			const QString full = QDir( data ).filePath( p );
			pluginList->addItem( QFileInfo( full ).isFile() ? QDir::cleanPath( full ) : p );
		}
		sourceStatus->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		QString line = tr( "Mod Organizer 2: %1 plugins, %2 archives, files from %3" )
			.arg( mo2Plugins.size() ).arg( archives ).arg( data );
		// The file count walks the virtual Data folder, so it is only paid for once the dock is on screen -
		// this panel is built (and hidden) at startup, and a walk of every enabled mod's meshes there would be
		// a delay at every launch for no one's benefit.
		if ( isVisible() )
			line += tr( " (%1 files)" ).arg( countDataFiles( data ) );
		sourceStatus->setText( line );
		scheduleWorldspaceRefresh();
		refreshSummary();
	}

	//! Mod Organizer 2 profile: read the profile off disk and show what it resolved -- every plugin as a full
	//! path in load order, the mod order as the stack, and one line saying what was read.
	void applyMo2Disk()
	{
		mo2Plugins.clear();
		mo2DiskStack.clear();
		mo2DiskError.clear();
		mo2StackList->clear();
		const QString profile = mo2ProfileEdit->text().trimmed();
		const QString mods = mo2ModsEdit->text().trimmed();
		LodgenLoadOrder lo;
		QString err;
		bool ok = false;
		if ( profile.isEmpty() ) {
			err = tr( "choose a profile folder" );
		} else {
			/* The game's Data folder: the one Mod Organizer's own ini names for
			 * this instance, else the game folder Settings > Resources knows. */
			const QString instance = mods.isEmpty()
				? QDir::cleanPath( profile + QStringLiteral( "/../.." ) )
				: QDir::cleanPath( mods + QStringLiteral( "/.." ) );
			QString from;
			QString data = lodgenMo2GameData( instance, &from );
			if ( data.isEmpty() )
				data = gameDataDir();
			ok = lodgenLoadOrderFromMo2( profile, mods, data, &lo, &err );
		}
		pluginList->clear();
		if ( !ok ) {
			mo2DiskError = tr( "Mod Organizer 2 profile: %1" ).arg( err );
			sourceStatus->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "danger" ) ) );
			sourceStatus->setText( mo2DiskError );
			scheduleWorldspaceRefresh();
			refreshSummary();
			return;
		}
		mo2DiskStack = lo.stack;
		int fromMods = 0;
		for ( int i = 0; i < lo.plugins.size(); i++ ) {
			pluginList->addItem( lo.plugins.at( i ) );
			pluginList->item( i )->setToolTip( lo.pluginFrom.value( i ) );
			if ( i >= lo.masters && lo.pluginFrom.value( i ) != QLatin1String( "data" ) )
				fromMods++;
		}
		for ( int i = 0; i < lo.stack.size(); i++ ) {
			const QString from = lo.stackFrom.value( i );
			QString text = from;
			if ( from == QLatin1String( "data" ) )
				text = tr( "game Data" );
			else if ( from.startsWith( QLatin1String( "mod " ) ) )
				text = from.mid( 4 );
			auto * it = new QListWidgetItem( text, mo2StackList );
			it->setToolTip( lo.stack.at( i ) );
		}
		sourceStatus->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		QString line = tr( "Mod Organizer 2 profile: %1 plugins (%2 from mod folders), %3 mods enabled, "
			"%4 disabled, files from %5" )
			.arg( lo.plugins.size() ).arg( fromMods ).arg( lo.modsEnabled ).arg( lo.modsDisabled ).arg( lo.dataDir );
		if ( !lo.modsMissing.isEmpty() )
			line += tr( "; %1 enabled mod folder(s) missing" ).arg( lo.modsMissing.size() );
		sourceStatus->setText( line );
		scheduleWorldspaceRefresh();
		refreshSummary();
	}

	//! the one sentence the status line and the refusal both say
	static QString mo2Refusal()
	{
		return tr( "not launched from Mod Organizer 2: add NifSkope to its executable list "
			"(like FO4Edit), or use Specified" );
	}

	//! How many loose files the (virtual) Data folder shows.
	static QString countDataFiles( const QString & data )
	{
		const int cap = 20000;
		int n = 0;
		for ( const char * sub : { "meshes", "textures", "materials" } ) {
			QDirIterator it( data + QChar( '/' ) + QLatin1String( sub ),
				QDir::Files, QDirIterator::Subdirectories );
			while ( it.hasNext() && n < cap ) {
				it.next();
				n++;
			}
			if ( n >= cap )
				break;
		}
		return n >= cap ? QStringLiteral( "%1+" ).arg( cap ) : QString::number( n );
	}

	void scheduleWorldspaceRefresh()
	{
		if ( wsRefreshPending )
			return;
		wsRefreshPending = true;
		QTimer::singleShot( 0, this, [this]() {
			wsRefreshPending = false;
			refreshWorldspaces();
		} );
	}

	void refreshWorldspaces()
	{
		wsBox->clear();
		QString error;
		const auto worlds = EsmWorld::listWorldspaces( pluginString(), &error );
		for ( const auto & w : worlds ) {
			wsBox->addItem( QStringLiteral( "%1 (%2)" ).arg( w.second )
				.arg( QString::number( w.first, 16 ).toUpper() ), w.first );
			wsBox->setItemData( wsBox->count() - 1, w.second, Qt::UserRole + 1 );
		}
		if ( wsBox->count() == 0 )
			wsBox->addItem( tr( "no worldspaces found" ), 0U );
		worldChanged();
	}

	//! the map shows the chosen worldspace's cell bounds before anything runs
	void worldChanged()
	{
		if ( running )
			return;
		int minX, minY, maxX, maxY;
		haveBounds = worldBounds( minX, minY, maxX, maxY );
		if ( haveBounds ) {
			bMinX = minX; bMinY = minY; bMaxX = maxX; bMaxY = maxY;
			map->setWorld( minX, minY, maxX, maxY );
			map->setLabel( tr( "%1 x %2 cells" ).arg( maxX - minX + 1 ).arg( maxY - minY + 1 ) );
		} else {
			map->clearWorld();
		}
		refreshSummary();
	}

	bool worldBounds( int & minX, int & minY, int & maxX, int & maxY )
	{
		const quint32 form = wsBox->currentData().toUInt();
		if ( !form )
			return false;
		QString error;
		EsmWorld w;
		if ( !w.load( pluginString(), form, &error ) )
			return false;
		w.cellBounds( minX, minY, maxX, maxY );
		return minX <= maxX && minY <= maxY;
	}

	void fillWholeWorld()
	{
		int minX, minY, maxX, maxY;
		if ( !worldBounds( minX, minY, maxX, maxY ) ) {
			progress->setFormat( tr( "no worldspace to take the range from" ) );
			return;
		}
		x0Spin->setValue( minX );
		x1Spin->setValue( maxX );
		y0Spin->setValue( minY );
		y1Spin->setValue( maxY );
	}

	//! the mod folder the run writes into - it IS the Data folder
	QString outputDir() const
	{
		const QString out = outEdit->text().trimmed();
		return out.isEmpty() ? QString() : QDir::cleanPath( out );
	}

	bool fo4cs() const { return true; }
	/* An output counts only when its reader can use it: a tick under a hidden
	 * section is a setting saved under the other target, not a request. */
	bool wantLodt() const { return lodtCheck->isChecked() && !lodtSection->isHidden(); }
	bool wantHeightmap() const { return heightmapCheck->isChecked() && !heightmapSection->isHidden(); }
	bool wantIdentity() const { return identityCheck->isChecked() && !identityCheck->isHidden(); }
	//! the `.bto` chunk files, offered under the stock engine only
	bool wantObjects() const { return objectsCheck->isChecked() && !objectsCheck->isHidden(); }
	//! the `.lodo`/`.lodi` pair, offered under FO4 Community Shaders only
	bool wantNative() const { return nativeCheck && nativeCheck->isChecked() && !nativeCheck->isHidden(); }
	/*! Whether the OBJECT PASS runs at all. Both heads drive the same walk of
	 *  the placements; they differ only in what is written at the end of it. */
	bool objectPassOn() const { return wantObjects() || wantNative(); }
	//! WHERE THE OBJECT TEXTURE SETS GO:
	//! The mesh arrays, the object atlas and the card arrays are the one group the ruling table does not name,
	//! because they are written by the object pass rather than by a terrain writer.
	QString objectsDir() const
	{
		return wantNative()
			? lodgenFo4csWorldDir( outputDir(), world->worldspaceEdid() ) + QStringLiteral( "/Objects" )
			: texDir + QStringLiteral( "/Objects" );
	}
	//! THE IMPOSTOR CARD FOLDER, and its default:
	//! Cards are per TREE, not per worldspace, so bungo's one root gives them one home: `<out>/FO4CSLOD/Cards`.
	QString cardSourceDir() const
	{
		const QString typed = impostorEdit ? impostorEdit->text().trimmed() : QString();
		if ( !typed.isEmpty() || !fo4cs() || !outEdit )
			return typed;
		const QString dflt = lodgenFo4csCardDir( outputDir() );
		return ( !outputDir().isEmpty() && QDir( dflt ).exists() ) ? dflt : QString();
	}
	//! the game-relative string a consumer opens that set by
	QString objectsGame( const QString & stem ) const
	{
		const QString ws = world->worldspaceEdid();
		return wantNative()
			? QStringLiteral( "data\\" ) + lodgenFo4csGameWorldPath( ws )
				+ QChar( 92 ) + QStringLiteral( "Objects" ) + QChar( 92 ) + ws + QChar( '.' ) + stem
			: QString( "data\\Textures\\Terrain\\%1\\Objects\\%1.%2" ).arg( ws ).arg( stem );
	}
	bool wantTerrainId() const { return terrainIdCheck->isChecked() && !terrainIdCheck->isHidden(); }
	//! Ground cover is available on BOTH targets - the tint is FOR the stock engine, which reads no data sheet
	//! at all, and the alpha plane costs a stock user nothing on a chunk with no grass.
	bool wantVt() const { return vtCheck->isChecked() && !vtSection->isHidden(); }
	//! The estimate for the settings as they stand.
	LodgenTerrainOption terrainOption() const
	{
		return LodgenTerrainOption( terrainBox ? terrainBox->currentData().toInt()
			: int( LodgenTerrainOption::Hybrid ) );
	}
	bool vtEstimateNow( LodgenVtEstimateOut * e, bool * fromRange = nullptr ) const
	{
		LodgenVtOptions vo = vtOptions();
		const bool alsoBtr = btrCheck->isChecked() && texCheck->isChecked();
		if ( !( alsoBtr && vtBtrCheck->isChecked() ) )
			lodgenTerrainOptionApply( terrainOption(), vo );
		if ( fromRange )
			*fromRange = !haveBounds;
		if ( haveBounds )
			return lodgenVtEstimateBounds( bMinX, bMinY, bMaxX, bMaxY, vo, alsoBtr, e );
		return lodgenVtEstimateBounds( qMin( x0Spin->value(), x1Spin->value() ),
			qMin( y0Spin->value(), y1Spin->value() ),
			qMax( x0Spin->value(), x1Spin->value() ),
			qMax( y0Spin->value(), y1Spin->value() ), vo, alsoBtr, e );
	}
	void refreshVtSummary()
	{
		if ( !vtSummary )
			return;
		LodgenVtEstimateOut e;
		bool fromRange = false;
		if ( !vtEstimateNow( &e, &fromRange ) ) {
			vtSummary->setText( tr( "Choose a worldspace to size the pyramid." ) );
			return;
		}
		vtSummary->setText( tr( "%1 levels, %2 tiles%3. Pyramid about %4 GB, chunk sheets "
			"about %5 GB, about %6 GB on disk. Bake time is unmeasured." )
			.arg( e.levels ).arg( e.tiles )
			.arg( fromRange ? tr( " over the chunk range" ) : QString() )
			.arg( double( e.pyramidBytes ) / 1073741824.0, 0, 'f', 2 )
			.arg( double( e.btrBytes ) / 1073741824.0, 0, 'f', 2 )
			.arg( double( e.deliveredBytes ) / 1073741824.0, 0, 'f', 2 ) );
	}
	// THE EXTRA ROWS: read, show, enable:
	// `xraw` is what the widget says.
	QVariant xraw( const QString & key ) const
	{
		const WwExtraRow r = extras.value( key );
		if ( !r.field )
			return r.dflt;
		if ( auto * d = qobject_cast<QDoubleSpinBox *>( r.field ) )
			return d->value();
		if ( auto * s = qobject_cast<QSpinBox *>( r.field ) )
			return s->value();
		if ( auto * c = qobject_cast<QCheckBox *>( r.field ) )
			return c->isChecked();
		if ( auto * b = qobject_cast<QComboBox *>( r.field ) )
			return b->currentData();
		if ( auto * e = qobject_cast<QLineEdit *>( r.field ) )
			return e->text();
		return r.dflt;
	}
	QVariant xvar( const QString & key ) const
	{
		const WwExtraRow r = extras.value( key );
		if ( !r.field || r.field->isHidden() )
			return r.dflt;
		return xraw( key );
	}
	float xf( const char * k ) const { return float( xvar( QLatin1String( k ) ).toDouble() ); }
	int xi( const char * k ) const { return xvar( QLatin1String( k ) ).toInt(); }
	bool xb( const char * k ) const { return xvar( QLatin1String( k ) ).toBool(); }
	QString xs( const char * k ) const { return xvar( QLatin1String( k ) ).toString(); }
	//! hide a row AND its label: hidden means the run reads the default
	void showExtra( const char * key, bool on )
	{
		const QString k = QLatin1String( key );
		if ( QWidget * w = extras.value( k ).field )
			w->setVisible( on );
		if ( QLabel * l = extraLabels.value( k ) )
			l->setVisible( on );
	}
	//! grey a row and its label: it still reads, it just cannot be typed into
	void enableExtra( const char * key, bool on )
	{
		const QString k = QLatin1String( key );
		if ( QWidget * w = extras.value( k ).field )
			w->setEnabled( on );
		if ( QLabel * l = extraLabels.value( k ) )
			l->setEnabled( on );
	}

	//! THE PROCESS-WIDE GENERATOR SETTINGS, written from the rows at the top of every run.
	void applyGeneratorSettings()
	{
		lodgenSetThreadCount( xi( "threads" ) );
		lodgenSetChunkThreadCount( xi( "chunkThreads" ) );
		lodgenSetLandTiling( xf( "landTiling" ) );
		const int sample = xi( "landSample" );
		lodgenSetLandSampleAverage( sample == 1 );
		if ( sample == 2 ) {
			// `--land-sample stochastic`: the hex tiling, the four numbers it sets
			lodgenSetLandHexSize( 256.0f );
			lodgenSetLandWarpAmp( 0.0f );
			lodgenSetLandMipBias( -0.22f );
			lodgenSetLandWarpLattice( xf( "landWarpLattice" ) );
			lodgenSetLandWarpOctaves( xi( "landWarpOctaves" ) );
		} else if ( sample == 3 ) {
			// `--land-sample warp`: the older four, kept so the measurement can be repeated
			lodgenSetLandHexSize( 0.0f );
			lodgenSetLandWarpAmp( 683.0f );
			lodgenSetLandWarpLattice( 1024.0f );
			lodgenSetLandWarpOctaves( 1 );
			lodgenSetLandMipBias( -1.0f );
		} else {
			lodgenSetLandHexSize( xf( "landHex" ) );
			lodgenSetLandWarpAmp( xf( "landWarp" ) );
			lodgenSetLandWarpLattice( xf( "landWarpLattice" ) );
			lodgenSetLandWarpOctaves( xi( "landWarpOctaves" ) );
			lodgenSetLandMipBias( xf( "landMipBias" ) );
		}
		lodgenSetLandDetail( xf( "landDetail" ) );
		lodgenSetLandGuideRule( xi( "landGuide" ) );
		lodgenSetLandGuideStrength( xf( "landGuideStrength" ) );
		lodgenSetLandGuideScale( xf( "landGuideScale" ) );
		lodgenSetLandGuideSlopeRef( xf( "landGuideSlope" ) );
		lodgenSetLandDetailSource( xi( "landDetailSource" ) );
		lodgenSetVanillaLodRoot( xs( "vanillaLodRoot" ) );
		// the vanilla fill's shape half (landless cells take vanilla's terrain LOD heights)
		lodgenSetLandFillVanilla( xb( "vtFillVanilla" ) );
		lodgenSetLandShade( xf( "landShade" ) );
		lodgenSetLandGrade( xf( "landGrade" ) );
		lodgenSetBlendEdges( xi( "blendEdges" ) );
		lodgenSetBlendMargin( xf( "blendMargin" ) );
		lodgenSetErosion( xf( "erosion" ) );
		lodgenSetErosionIterations( xi( "erosionIterations" ) );
		lodgenSetErosionSeed( quint32( xvar( QStringLiteral( "erosionSeed" ) ).toUInt() ) );
		lodgenSetSheetFormat( xi( "sheetFormat" ) );
		{
			// bungo 2026-09-24: an empty row means FIND his upscaled set in the
			// resources (the generator's "auto"); "none" turns the sheets off
			const QString mc = xs( "msnCache" ).trimmed();
			lodgenSetMsnCacheDir( mc.isEmpty() ? QStringLiteral( "auto" )
				: mc.compare( QStringLiteral( "none" ), Qt::CaseInsensitive ) == 0 ? QString() : mc );
		}
	}

	LodgenVtOptions vtOptions() const
	{
		LodgenVtOptions o;
		// the density row names a finest-level / content pair (--vt-density)
		const int density = vtFinestBox->currentData().toInt();
		o.finestDim = density == 8 ? 1 : 2;
		o.content = density == 32 ? 256 : 512;
		o.halfAux = xb( "vtHalfAux" );
		o.border = xi( "vtBorder" );
		o.mips = xi( "vtMips" );
		o.compression = xi( "vtCompress" );
		o.height = xb( "vtHeight" );
		o.vanillaFill = xb( "vtFillVanilla" );
		o.outsideRule = outsideBox && outsideBox->currentData().toInt() == 1;
		if ( o.outsideRule )
			o.vanillaFill = true;       // the rule matches vanilla's colour, so it needs the fill
		o.coverInColor = xb( "vtCoverInColor" );
		o.cover = coverOptions();
		return o;
	}
	LodgenCoverOptions coverOptions() const
	{
		LodgenCoverOptions o;
		const bool stockCover = coverCheck->isChecked() && !coverCheck->isHidden()
			&& texCheck->isChecked() && btrCheck->isChecked();
		// the FO4CS row: the cover plane in the pyramid's mask
		// tiles; the hidden tint row reads as the command line's default
		const bool vtCover = fo4cs() && wantVt() && xb( "vtCover" );
		o.cover = stockCover || vtCover;
		o.tintStrength = ( vtCover && !stockCover ) ? LodgenCoverOptions().tintStrength
			: float( tintSpin->value() ) / 100.0f;
		o.coverFull = xf( "coverFull" );
		o.roads = xb( "roads" );
		o.roadCoverSuppress = xf( "roadCoverSuppress" );
		o.roadComposite = xi( "roadComposite" ) == 1
			? LodgenCoverOptions::RoadBlend : LodgenCoverOptions::RoadMaxZ;
		o.roadDetail = xf( "roadDetail" );
		o.roadGroundPaint = xf( "roadGroundPaint" );
		o.roadRaised = xb( "roadRaised" );
		o.roadSidewalks = xb( "roadSidewalks" );
		o.flatObjects = xb( "flatObjects" );
		o.terrainObjectAo = xb( "terrainObjectAo" );
		o.terrainObjectAoStrength = xf( "terrainObjectAoStrength" );
		// roadOpacity is left at its own default: bungo, 2026-09-12 16:0x,
		// "we don't use that opacity at all, we render roads at their full
		// diffuse", so there is no row for it and the panel never moves it.
		return o;
	}

	//! The line beside the buttons: what Generate will write, with sizes from what was measured (a .lodl is
	//! about 1 KB a cell; a native heightmap is 32 texels a cell at 2 bytes each), or the one reason it cannot
	//! run.
	void refreshSummary()
	{
		if ( !summary || running )
			return;
		QString ws = wsBox->currentData( Qt::UserRole + 1 ).toString();
		if ( ws.isEmpty() && wsBox->currentData().toUInt() != 0u )
			ws = wsBox->currentText().section( QLatin1String( " (" ), 0, 0 );
		/* The root line, kept current with the worldspace box and set BEFORE
		 * the refusal chain can return: it is a fact about the layout, not
		 * about whether this run can start. */
		if ( outRootLabel )
			outRootLabel->setText( ws.isEmpty()
				? lodgenFo4csFolderName() + QChar( 92 ) + tr( "<worldspace>" ) + QChar( 92 )
				: lodgenFo4csGameWorldPath( ws ) + QChar( 92 ) );
		// The pyramid's line is computed BEFORE the refusal chain can return.
		refreshVtSummary();
		/* The cover request as the run will read it, set before the
		 * refusal chain like the pyramid's line: WW_LODGEN_TEST reads it to prove
		 * the FO4CS row reaches coverOptions, which no bake-free gate sees. */
		summary->setProperty( "wwCoverRequested", coverOptions().cover );
		const bool chunks = objectPassOn() || btrCheck->isChecked();
		QString why;
		/* The source comes first: with MO2 chosen and no MO2 around it, every
		 * other reason is beside the point - nothing would be read. */
		if ( mo2Mode() && !lodgenUnderMo2() )
			why = mo2Refusal();
		else if ( mo2DiskMode() && !mo2DiskError.isEmpty() )
			why = mo2DiskError;
		else if ( !wsBox->currentData().toUInt() )
			why = tr( "Choose a worldspace." );
		else if ( outputDir().isEmpty() )
			why = tr( "Choose an output mod folder." );
		else if ( !wantLodt() && !wantHeightmap() && !wantVt() && !chunks )
			why = tr( "Tick something to generate." );
		else if ( chunks && ( x0Spin->value() > x1Spin->value() || y0Spin->value() > y1Spin->value() ) )
			why = tr( "The chunk range is empty: west must not pass east, nor south pass north." );
		else if ( btrCheck->isChecked() && coverCheck->isChecked() && !texCheck->isChecked() )
			why = tr( "Ground cover needs the terrain textures ticked." );
		else if ( ( objectPassOn() || ( btrCheck->isChecked() && texCheck->isChecked() ) )
			&& !Game::GameManager::status( Game::FALLOUT_4 ) )
			why = tr( "Fallout 4 is not enabled under Settings > Resources; meshes and textures are read from its archives." );
		else if ( objectPassOn() ) {
			// the cards on disk against the two rows: a mismatch is otherwise silent
			const QPair<int, int> have = cardsOnDisk();
			const int wantN = cardFramesBox->currentData().toInt();
			const int wantT = cardResBox->currentData().toInt();
			if ( have.first && have.first != wantN )
				why = tr( "Those cards were baked at %1 x %1 frames, not %2 x %2. Re-bake them or change Card frames." )
					.arg( have.first ).arg( wantN );
			else if ( have.second && have.second != wantT )
				why = tr( "Those cards were baked at %1 px, not %2. Re-bake them or change Card resolution." )
					.arg( have.second ).arg( wantT );
		}
		startButton->setEnabled( why.isEmpty() );
		if ( !why.isEmpty() ) {
			summary->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "danger" ) ) );
			summary->setText( why );
			return;
		}
		QStringList parts;
		const int cellsX = haveBounds ? bMaxX - bMinX + 1 : 0;
		const int cellsY = haveBounds ? bMaxY - bMinY + 1 : 0;
		if ( wantLodt() ) {
			if ( lodtAoOnlyRadio->isChecked() )
				parts << tr( "refresh the AO plane of %1\\%2.lodl" )
					.arg( lodgenFo4csGameWorldPath( ws ) ).arg( ws );
			else
				parts << tr( "%1\\%2.lodl (about %3 MB)" )
					.arg( lodgenFo4csGameWorldPath( ws ) ).arg( ws )
					.arg( qMax( qint64( 1 ), ( qint64( cellsX ) * cellsY ) / 1024 ) );
		}
		if ( wantHeightmap() ) {
			const int fixed = heightmapSizeBox->currentData().toInt();
			const int w = fixed ? fixed : qMin( 8192, cellsX * 32 );
			const int h = fixed ? fixed : qMin( 8192, cellsY * 32 );
			parts << tr( "Textures\\Terrain\\%1\\%1.HeightMap.dds (%2 x %3, %4 MB)" ).arg( ws ).arg( w ).arg( h )
				.arg( ( qint64( w ) * h * 2 ) >> 20 );
		}
		if ( wantVt() ) {
			LodgenVtEstimateOut e;
			if ( vtEstimateNow( &e ) )
				parts << tr( "%1\\%2.VT.*.lodt (%3 levels, %4 tiles, about %5 GB)" )
					.arg( lodgenFo4csGameWorldPath( ws ) ).arg( ws )
					.arg( e.levels ).arg( e.tiles )
					.arg( double( e.pyramidBytes ) / 1073741824.0, 0, 'f', 2 );
		}
		/* THE NATIVE PAIR, named by extension like everything else. It is the
		 * FO4CS object output and it sits beside the landscape file. */
		if ( wantNative() )
			parts << tr( "%1\\%2.lodo and %1\\%2.lodi" )
				.arg( lodgenFo4csGameWorldPath( ws ) ).arg( ws );
		if ( chunks ) {
			QStringList kinds;
			if ( wantObjects() )
				kinds << tr( "object .bto" );
			if ( btrCheck->isChecked() && !btrSection->isHidden() )
				kinds << tr( "terrain .btr" );
			if ( !kinds.isEmpty() ) {
				parts << tr( "%1 chunks (%2) under meshes\\terrain\\%3" ).arg( buildQueue().size() )
					.arg( kinds.join( tr( " and " ) ) ).arg( ws );
			} else if ( xb( "keepBto" ) ) {
				/* The way back, ticked. The chunks land in the mod folder as
				 * every bake before 2026-09-16 left them. */
				parts << tr( "%1 object chunks under meshes\\terrain\\%2, kept because "
					"\"Keep legacy .BTO chunks\" is on" )
					.arg( buildQueue().size() ).arg( ws );
			} else {
				/* RULED 2026-09-16 (bungo, 2026-09-12 18:3x: "essentially, no
				 * legacy vanilla file types are now used by us or baked in the
				 * FO4CS lod bake"). The object pass still walks the chunk queue
				 * and still builds a `.bto` per chunk, because five passes read
				 * them back -- but it builds them in a scratch folder and drops
				 * them, so the mod folder gets our types and nothing else. The
				 * manifest sidecar stays. Said out loud, because a folder that
				 * loses files at the end of a run should not be a surprise. */
				/* WHERE THE SIDECAR LANDS: under the
				 * one root with the files it describes, so the sentence asks
				 * the composer rather than naming the folder it used to be
				 * in.  A summary that names a path nothing writes is the
				 * census rule broken in the one place bungo reads. */
				parts << tr( "%1 object chunks, built in a scratch folder and dropped "
					"(the manifest sidecars stay under %2)" )
					.arg( buildQueue().size() ).arg( lodgenFo4csGameWorldPath( ws ) );
			}
		}
		/* NOT on wantIdentity since 2026-09-12: the arrays
		 * are their own module and the identity flag is not their master
		 * switch -- gating them on it emptied the far rings. */
		if ( objectPassOn() && arraysCheck->isChecked() )
			parts << tr( "the object texture arrays and their .lodm" );
		summary->setStyleSheet( QStringLiteral( "color: %1;" ).arg( wwSkinColor( "textMuted" ) ) );
		// the folder's own name stands for the mod; the whole path is the tooltip
		const QString mod = QFileInfo( outputDir() ).fileName();
		const QString fullLine = tr( "Will write to %1%2: " ).arg( mod.isEmpty() ? outputDir() : mod )
			.arg( QDir( outputDir() ).exists() ? QString() : tr( " (new)" ) )
			+ parts.join( QLatin1String( "; " ) ) + QChar( '.' );
		summary->setToolTip( outputDir() + QLatin1Char( '\n' ) + fullLine );
		QString concise = fullLine;
		if ( concise.size() > 140 )
			concise = concise.left( 137 ).trimmed() + QStringLiteral( "\u2026" );
		summary->setText( concise );
	}


	//! A SETTINGS SAVE THE SELF-TEST CAN ASK FOR:
	//! WW_LODGEN_TEST checks that every row round-trips through its own QSettings key, which means it has to
	//! make the panel save between moving a row and reading the key.
	bool event( QEvent * e ) override
	{
		if ( e->type() == QEvent::DynamicPropertyChange
			&& static_cast<QDynamicPropertyChangeEvent *>( e )->propertyName() == "wwSaveSettings" )
			saveSettings();
		return QWidget::event( e );
	}
	void saveSettings()
	{
		QSettings s;
		// in MO2 mode the plugin list is MO2's, not yours: it is not saved over
		// the list you typed, so switching back brings yours home
		if ( sourceBox->currentData().toInt() == 0 ) {
			QStringList plugins;
			for ( int i = 0; i < pluginList->count(); i++ )
				plugins << pluginList->item( i )->text();
			s.setValue( QStringLiteral( "LodGeneration/plugins" ), plugins );
		}
		s.setValue( QStringLiteral( "LodGeneration/source" ), sourceBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/mo2Profile" ), mo2ProfileEdit->text().trimmed() );
		s.setValue( QStringLiteral( "LodGeneration/mo2Mods" ), mo2ModsEdit->text().trimmed() );
		s.setValue( QStringLiteral( "LodGeneration/resources" ), resourceRows() );
		s.setValue( QStringLiteral( "LodGeneration/output" ), outputDir() );
		s.setValue( QStringLiteral( "LodGeneration/aoSamples" ), aoSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/overviewSamples" ), ovSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/objects" ), objectsCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/native" ), nativeCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/treesOnly" ), treesOnlyCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/btr" ), btrCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/cover" ), coverCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/grassTint" ), tintSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/vt" ), vtCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/vtDensity" ), vtFinestBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/terrainOption" ), lodgenTerrainOptionName( terrainOption() ) );
		s.setValue( QStringLiteral( "LodGeneration/outsidePaint" ),
			outsideBox && outsideBox->currentData().toInt() == 1 ? QStringLiteral( "rule" ) : QStringLiteral( "vanilla" ) );
		s.setValue( QStringLiteral( "LodGeneration/vtBtr" ), vtBtrCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/impostors" ), impostorEdit->text() );
		s.setValue( QStringLiteral( "LodGeneration/impostorFromLevel" ), impostorLevelBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/cardFrames" ), cardFramesBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/cardRes" ), cardResBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/cardHalfAux" ), cardHalfAuxCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/treeSway" ), swayCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/arrays" ), arraysCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/objectChannels" ), channelsCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/aoSkirt" ), aoSkirtSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/cullBuried" ), cullCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/cullMargin" ), cullMarginSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/slotFallback" ), slotFallbackCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/hlodFromNear" ), hlodFromNearCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/hlodPbrm" ), hlodPbrmCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/hlodAllQuestStates" ), hlodAllQuestCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/simplify" ), simplifyCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/simplifyRing8" ), simplify8Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/simplifyRing16" ), simplify16Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/simplifyRing32" ), simplify32Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/simplifyError" ), simplifyErrorSpin->value() );
		s.setValue( QStringLiteral( "LodGeneration/target" ), targetBox->currentData().toInt() );
		s.setValue( QStringLiteral( "LodGeneration/lodt" ), lodtCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/heightmap" ), heightmapCheck->isChecked() );
		s.setValue( QStringLiteral( "LodGeneration/West" ), x0Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/East" ), x1Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/South" ), y0Spin->value() );
		s.setValue( QStringLiteral( "LodGeneration/North" ), y1Spin->value() );
		/* Every panel row, from the one registry they were built
		 * from -- xraw, not xvar, so a row the target has hidden keeps what is
		 * in it instead of being written back as the default. */
		for ( auto it = extras.constBegin(); it != extras.constEnd(); ++it )
			s.setValue( QStringLiteral( "LodGeneration/" ) + it.key(), xraw( it.key() ) );
	}

	//! everything the worker needs, copied out of the widgets on the GUI thread
	struct WorldJob
	{
		QString plugins, outDir;
		quint32 form = 0;
		bool lodt = false, aoOnly = false, heightmap = false;
		int aoSamples = 8, overviewSamples = 8, heightmapSize = 0;
	};

	void start()
	{
		if ( running )
			return;
		if ( outputDir().isEmpty() ) {
			progress->setFormat( tr( "choose an output mod folder first" ) );
			return;
		}
		if ( !wsBox->currentData().toUInt() ) {
			progress->setFormat( tr( "choose a worldspace first" ) );
			return;
		}
		if ( mo2Mode() && !lodgenUnderMo2() ) {
			progress->setFormat( mo2Refusal() );
			return;
		}
		if ( mo2DiskMode() && !mo2DiskError.isEmpty() ) {
			progress->setFormat( mo2DiskError );
			return;
		}
		saveSettings();
		// the process-wide generator settings, from their rows, before any
		// stage reads one of them
		applyGeneratorSettings();
		// GPU or CPU for this run, from Settings > NIF > LOD bake > Use GPU (src/features/far-lod/lodgengpu.h)
		lodgenGpuConfigure( false );
		qInfo().noquote() << lodgenGpuReport();
		// the four stage times start at zero for every run, so a stage that
		// does not run this time reads 0 and not the last run's number
		msLandscape = msMeshes = msTextures = msImpostors = 0;
		msLandscapeWorker.store( 0 );
		// The layout clause starts blank for every run and is filled by the writers themselves.
		lodgenClearLayoutCensus();
		/* The stack goes in before anything reads an asset, and stays for the
		 * session so the viewport shows the same worldspace the bake sees. */
		installResources();
		QDir().mkpath( outputDir() );		// a new mod is a folder; Mod Organizer lists it on refresh
		cancelFlag = false;
		running = true;
		startButton->setEnabled( false );
		cancelButton->setEnabled( true );
		worldChanged();

		if ( previewCheck->isChecked() && skope && skope->getGLView() ) {
			// the whole landscape from above, as the request put it
			skope->getGLView()->setOrientation( GLView::ViewTop, true );
			skope->getGLView()->setProjection( false );
			framePending = true;
		}

		WorldJob job;
		job.plugins = pluginString();
		job.outDir = outputDir();
		job.form = wsBox->currentData().toUInt();
		job.lodt = wantLodt();
		job.aoOnly = lodtAoOnlyRadio->isChecked();
		job.heightmap = wantHeightmap();
		job.aoSamples = aoSpin->value();
		job.overviewSamples = ovSpin->value();
		job.heightmapSize = heightmapSizeBox->currentData().toInt();
		if ( job.lodt || job.heightmap ) {
			progress->setRange( 0, 1000 );
			progress->setValue( 0 );
			progress->setStyleSheet( QStringLiteral( "QProgressBar { color: %1; }" )
			.arg( wwSkinColor( "textBright" ) ) );
		progress->setFormat( tr( "loading the worldspace\u2026" ) );
			if ( worker.joinable() )
				worker.join();
			worker = std::thread( [this, job]() { runWorldJob( job ); } );
		} else {
			startChunks();
		}
	}

	//! ON THE WORKER THREAD. Talks to the GUI only through post().
	void runWorldJob( const WorldJob & job )
	{
		auto post = [this]( std::function<void()> fn ) {
			QMetaObject::invokeMethod( this, std::move( fn ), Qt::QueuedConnection );
		};
		QString err;
		EsmWorld w;
		if ( !w.load( job.plugins, job.form, &err ) ) {
			post( [this, err]() { finishWorld( false, tr( "plugins: %1" ).arg( err ) ); } );
			return;
		}
		/* THE LANDSCAPE STAGE, timed on this thread and handed over as an
		 * atomic: the plugin load belongs to it too, because a .lodl run pays
		 * for it and a chunk-only run does not. */
		QElapsedTimer landscapeTimer;
		landscapeTimer.start();
		QString report;
		if ( job.lodt ) {
			if ( job.aoOnly ) {
				// the landscape file lives in FO4CSLOD\<ws>\ (one root)
				const QString path = lodgenFo4csWorldDir( job.outDir, w.worldspaceEdid() )
					+ QChar( '/' ) + w.worldspaceEdid() + QStringLiteral( ".lodl" );
				post( [this]() { progress->setFormat( tr( "refreshing the AO plane\u2026 %p%" ) ); } );
				if ( !lodtRefreshAo( path, &err, [this, post]( int done, int total ) {
						post( [this, done, total]() { progress->setValue( total ? done * 1000 / total : 0 ); } );
						return !cancelFlag.load();
					} ) ) {
					post( [this, err]() { finishWorld( false, err ); } );
					return;
				}
				report += err + QChar( '\n' );
			} else {
				LodtOptions o;
				o.aoSamples = job.aoSamples;
				o.overviewSamples = job.overviewSamples;
				// The water-body module of the .lodl writer, ON by default; unticked, the
				// file is the version-2 one this bake wrote before.
				o.water.enabled = xb( "waterBodies" );
				o.water.fallbackV2 = true;
				o.horizonFill = xb( "horizonFill" );
				o.water.bridgeGap = xi( "waterBridge" );
				o.water.nearTexels = xi( "waterNear" );
				o.water.bodySamples = xi( "waterBodySamples" );
				o.water.flowSamples = xi( "waterFlowSamples" );
				o.water.shore = xb( "waterShore" );
				o.water.flowField = xb( "waterFlowField" );
				o.water.velocityPlugin = xs( "waterVelocities" );
				/* The WATR NAM0 fallback floor, from the plugins this bake
				 * loads -- what the command line has always done, so the panel
				 * and the command line write the same flow. */
				if ( o.water.enabled && o.water.velocityPlugin.isEmpty() )
					o.water.velocityPlugin = job.plugins;
				o.progress = [this, post]( int phase, int done, int total, int level, int i, int j ) {
					post( [this, phase, done, total, level, i, j]() {
						if ( phase == 0 ) {
							map->markRow( done, LodgenProgressMap::Scanned );
							progress->setFormat( tr( "reading cells\u2026 %p%" ) );
							progress->setValue( total ? done * 200 / total : 0 );
						} else {
							map->markLevel( level, i, j, LodgenProgressMap::State( qBound( 2, 5 - level, 5 ) ) );
							progress->setFormat( tr( "landscape level %1 \u2014 %p%" ).arg( level ) );
							progress->setValue( 200 + ( total ? done * 800 / total : 0 ) );
						}
					} );
					return !cancelFlag.load();
				};
				/* with the vanilla fill on, a landless cell takes the
				 * game's own terrain LOD heights too (lodgen.h), as on the CLI. */
				lodgenSetLandFillVanilla( xb( "vtFillVanilla" ) );
				if ( lodgenLandFillVanilla() ) {
					const QString fillWs = w.worldspaceEdid();
					o.landFill = [fillWs]( int cx, int cy, float * h ) {
						return lodgenVanillaCellHeights( fillWs, cx, cy, h );
					};
				}
				// the placed water meshes' triangles, model space, 9 floats a triangle, through the object
				// bake's own NIF reader.
				if ( o.water.enabled ) {
					lodgenWarmSharedIndices();
					o.placedWaterModel = []( const QString & model, std::vector<float> & tris ) {
						std::vector<NativeSrcShape> shapes;
						QString root;
						if ( !lodgenNativeLoadModelOnce( &root, model, nullptr, &shapes ) )
							return false;
						tris.clear();
						for ( const NativeSrcShape & s : shapes ) {
							const std::vector<float> & p = s.geom.pos;
							const size_t nv = p.size() / 3;
							for ( size_t t = 0; t + 2 < s.geom.tris.size(); t += 3 ) {
								const quint32 a = s.geom.tris[t], b = s.geom.tris[t + 1], c = s.geom.tris[t + 2];
								if ( a >= nv || b >= nv || c >= nv )
									continue;
								for ( quint32 v : { a, b, c } ) {
									tris.push_back( p[v * 3] );
									tris.push_back( p[v * 3 + 1] );
									tris.push_back( p[v * 3 + 2] );
								}
							}
						}
						return true;
					};
					// the placed statics' far-LOD tops, walls in the water sky plane
					o.staticTops = [&w]( int cx0, int cy0, int cx1, int cy1,
						const std::function<bool( int, int )> & want, LodtStaticTops & st ) {
						return lodgenStaticTops( w, QString(), cx0, cy0, cx1, cy1, want, st );
					};
				}
				// Overlap read-only shadow heightmap bake concurrently with .lodl generation!
				bool hmConcurrentOk = true;
				QString hmWritten, hmErr;
				std::thread hmThread;
				const bool overlapHm = job.heightmap && !cancelFlag;
				if ( overlapHm ) {
					hmThread = std::thread( [&]() {
						hmConcurrentOk = lodgenBakeHeightmap( w, job.outDir, job.heightmapSize, &hmWritten, &hmErr );
					} );
				}
				QString written;
				const bool lodlOk = lodtWrite( w, job.outDir, o, &written, &err );
				if ( hmThread.joinable() )
					hmThread.join();
				if ( !lodlOk ) {
					post( [this, err]() { finishWorld( false, err ); } );
					return;
				}
				report += QStringLiteral( ".lodl: " ) + err.section( QChar( '\n' ), 0, 0 ) + QChar( '\n' );
				if ( overlapHm ) {
					if ( !hmConcurrentOk ) {
						post( [this, hmErr]() { finishWorld( false, hmErr ); } );
						return;
					}
					report += QStringLiteral( "heightmap (overlapped): " ) + QFileInfo( hmWritten ).fileName() + QChar( '\n' );
				}
			}
		}
		if ( job.heightmap && ( !job.lodt || job.aoOnly ) && !cancelFlag ) {
			post( [this]() { progress->setFormat( tr( "baking the shadow heightmap\u2026" ) ); } );
			QString written;
			if ( !lodgenBakeHeightmap( w, job.outDir, job.heightmapSize, &written, &err ) ) {
				post( [this, err]() { finishWorld( false, err ); } );
				return;
			}
			report += QStringLiteral( "heightmap: " ) + QFileInfo( written ).fileName() + QChar( '\n' );
		}
		msLandscapeWorker.store( landscapeTimer.elapsed() );
		post( [this, report]() { finishWorld( true, report ); } );
	}

	//! GUI thread: the world job ended; hand over to the chunk loop or stop
	void finishWorld( bool ok, const QString & report )
	{
		if ( worker.joinable() )
			worker.join();
		msLandscape = msLandscapeWorker.load();		// joined: the worker is done writing it
		lastReport = report;
		if ( !ok || cancelFlag ) {
			finishAll( ok ? tr( "cancelled" ) : report );
			return;
		}
		startChunks();
	}

	struct ChunkJob { int dim, cx, cy; };

	//! every chunk the range and ring selection ask for; the summary counts it, the run walks it
	QVector<ChunkJob> buildQueue() const
	{
		QVector<int> dims;
		if ( dimBox->currentIndex() == 0 )
			dims = { 4, 8, 16, 32 };
		else
			dims = { dimBox->currentText().toInt() };
		auto floorTo = []( int v, int m ) { return v >= 0 ? v - v % m : -( ( -v + m - 1 ) / m ) * m; };
		QVector<ChunkJob> q;
		for ( int d : dims )
			for ( int cy = floorTo( y0Spin->value(), d ); cy <= y1Spin->value(); cy += d )
				for ( int cx = floorTo( x0Spin->value(), d ); cx <= x1Spin->value(); cx += d )
					q.append( ChunkJob{ d, cx, cy } );
		return q;
	}

	void startChunks()
	{
		if ( !( objectPassOn() || btrCheck->isChecked() || wantVt() ) ) {
			finishAll( tr( "done" ) );
			return;
		}
		QString error;
		world = std::make_unique<EsmWorld>();
		if ( !world->load( pluginString(), wsBox->currentData().toUInt(), &error ) ) {
			world.reset();
			finishAll( tr( "plugins: %1" ).arg( error ) );
			return;
		}
		queue = buildQueue();
		done = 0;
		writtenBto.clear();
		progress->setRange( 0, qMax( 1, queue.size() ) );
		progress->setValue( 0 );
		meshDir = outputDir() + QStringLiteral( "/meshes/terrain/" ) + world->worldspaceEdid();
		texDir = outputDir() + QStringLiteral( "/textures/terrain/" ) + world->worldspaceEdid();
		/* EMPTY-FOLDER HYGIENE: the legacy chunk
		 * folder is created only when a legacy chunk is going to be written
		 * into it. Under the FO4CS target nothing does. */
		if ( wantObjects() || ( btrCheck->isChecked() && !btrSection->isHidden() ) || xb( "keepBto" ) )
			QDir().mkpath( meshDir );
		if ( texCheck->isChecked() && btrCheck->isChecked() )
			QDir().mkpath( texDir );
		// REBAKE ONLY WHAT CHANGED:
		// The command line's ledger, verbatim: lodgenIncrementalBegin() in src/features/far-lod/lodgenchunkpass.cpp diffs this
		// run against the record and filters the job list, and the queue below is rebuilt from what it kept,
		// in job order.
		incOn = false;
		incCensus.clear();
		incNotes.clear();
		incRun = LodgenIncrementalRun();
		if ( xb( "incremental" ) && !queue.isEmpty() ) {
			bool oneDim = true;
			for ( const ChunkJob & j : queue )
				oneDim = oneDim && j.dim == queue.first().dim;
			if ( !oneDim ) {
				incCensus = tr( "rebake only what changed: off for this run, it works on one chunk size" );
			} else {
				incOn = true;
				lodbClearCensus();
				LodgenChunkPassOptions idPass = chunkPassOptions();
				const bool vtTex = wantVt() && vtBtrCheck->isChecked() && !vtBtrCheck->isHidden()
					&& btrCheck->isChecked() && texCheck->isChecked();
				LodgenIdentityExtras idx;
				idx.atlas = atlasCheck->isChecked() && !atlasCheck->isHidden();
				idx.arrays = arraysCheck->isChecked();
				idx.merge = xb( "merge" );
				const int atlasFmt = xi( "atlasFormat" );
				idx.atlasBc1 = atlasFmt < 0 ? !fo4cs() : ( atlasFmt == 1 );
				idx.keepBto = xb( "keepBto" );
				idx.texFromVt = vtTex;
				idx.simplify.enabled = simplifyCheck->isChecked();
				idx.simplify.ratio8 = float( simplify8Spin->value() );
				idx.simplify.ratio16 = float( simplify16Spin->value() );
				idx.simplify.ratio32 = float( simplify32Spin->value() );
				idx.simplify.errorWorld = float( simplifyErrorSpin->value() );
				if ( wantVt() )
					idx.vt = vtOptions();
				idx.vtBtr = vtTex ? 1 : 0;
				idx.nativeLadder = xb( "nativeLadder" );
				idx.nativeOccluders = xb( "nativeOccluders" );
				idx.objectBased = ( xi( "nativeMode" ) == 1 );
				for ( auto it = extras.constBegin(); it != extras.constEnd(); ++it ) {
					const QString & k = it.key();
					if ( k == QLatin1String( "threads" ) || k == QLatin1String( "chunkThreads" )
						|| k == QLatin1String( "incremental" )
						|| ( k == QLatin1String( "nativeMode" ) && xvar( k ).toInt() == 0 )
						|| qobject_cast<QLineEdit *>( it.value().field ) )
						continue;
					idx.more << QStringLiteral( "panel." ) + k + QChar( '=' ) + xvar( k ).toString();
				}
				auto yn = []( bool v ) { return v ? QStringLiteral( "1" ) : QStringLiteral( "0" ); };
				idx.more << QStringLiteral( "panel.target=" ) + yn( fo4cs() )
					<< QStringLiteral( "panel.objects=" ) + yn( wantObjects() )
					<< QStringLiteral( "panel.native=" ) + yn( wantNative() )
					<< QStringLiteral( "panel.btr=" ) + yn( btrCheck->isChecked() )
					<< QStringLiteral( "panel.tex=" ) + yn( btrCheck->isChecked() && texCheck->isChecked() && !vtTex )
					<< QStringLiteral( "panel.cards=" ) + yn( !cardSourceDir().isEmpty() );
				const QString word = lodgenIdentityWord( lodgenIdentityDump( idPass, idx ) );

				incRun.fromDir = outputDir();
				incRun.requireRecord = false;
				incRun.outDir = outputDir();
				incRun.nativeDir = wantNative() ? outputDir() : QString();
				incRun.digestRoot.clear();		// the game's own folders and archives, as the pass reads
				incRun.worldspace = wsBox->currentData().toUInt();
				incRun.dim = queue.first().dim;
				incRun.region[0] = x0Spin->value();
				incRun.region[1] = y0Spin->value();
				incRun.region[2] = x1Spin->value();
				incRun.region[3] = y1Spin->value();
				incRun.switches = lodgenSwitchesWithIdentity(
					lodgenSwitchDigestOf( { QStringLiteral( "--panel" ) } ), word + lodgenGpuDigestWord() );
				incRun.regionProducts = objectPassOn()
					&& ( arraysCheck->isChecked() || idx.atlas || !cardSourceDir().isEmpty() );
				incRun.nativeCache = true;
				incRun.warn = [this]( const QString & w ) { incNotes << w; };
				QVector<LodgenChunkJob> jobs;
				for ( const ChunkJob & j : queue )
					jobs.append( LodgenChunkJob{ j.dim, j.cx, j.cy } );
				QStringList reasons;
				QString detail;
				const LodgenIncrementalVerdict v =
					lodgenIncrementalBegin( incRun, *world, jobs, &incCensus, &reasons, &detail );
				if ( v != LodgenIncrementalVerdict::Go ) {
					QString why;
					switch ( v ) {
					case LodgenIncrementalVerdict::Shape:
						why = QStringLiteral( "the record covers another worldspace, chunk size or range" );
						break;
					case LodgenIncrementalVerdict::Switches:
						why = QStringLiteral( "a setting moved since the record (or a default of the exe did)" );
						break;
					case LodgenIncrementalVerdict::RegionProducts:
						why = QStringLiteral( "texture arrays, the object atlas and card arrays are built "
							"from the whole range" );
						break;
					default:
						why = QStringLiteral( "the record cannot vouch for this run" );
						break;
					}
					incNotes += lodgenIncrementalRefusal( v, incRun, detail );
					incRun.fromDir.clear();
					lodgenIncrementalBegin( incRun, *world, jobs, nullptr, nullptr, nullptr );
					incCensus = QString( "incremental: every chunk baked because %1; all %2 chunk(s) "
						"baked and the record rewritten" ).arg( why ).arg( jobs.size() );
				}
				incNotes += reasons;
				lodbNoteCensus( incCensus );
				QVector<ChunkJob> kept;
				for ( const LodgenChunkJob & j : jobs )
					kept.append( ChunkJob{ j.dim, j.cx, j.cy } );
				queue = kept;
				progress->setRange( 0, qMax( 1, queue.size() ) );
			}
		}
		// THE .BTO SCRATCH FOLDER:
		// bungo, 2026-09-12 18:3x: "essentially, no legacy vanilla file types are now used by us or baked in
		// the FO4CS lod bake".
		btoScratch.clear();
		lodgenClearBtoDisposition();
		if ( wantNative() && objectPassOn() && !xb( "keepBto" ) ) {
			btoScratch = outputDir() + QStringLiteral( "/lodgen_bto_scratch" );
			QDir( btoScratch ).removeRecursively();
			if ( !QDir().mkpath( btoScratch ) ) {
				finishAll( tr( "cannot create the .BTO scratch folder %1 \u2014 tick "
					"\"Keep legacy .BTO chunks\" to write the chunks into the mod "
					"folder instead" ).arg( btoScratch ) );
				return;
			}
		}
		/* THE NATIVE PAIR. Armed here and disarmed in step()'s tail, around the
		 * same chunk loop the CLI's region driver wraps (nifcli.cpp) -- the
		 * emitter is a process-wide accumulator, so the hook inside the chunk
		 * builder is a no-op until this call and the stock path is untouched
		 * when the row is off. The files land in FO4CSLOD\<ws>\ beside the
		 * .lodl (2026-09-16: one root for every FO4CS-target
		 * output), because the output mod folder IS a Data folder. One
		 * function composes that root -- lodgenFo4csWorldDir() in
		 * src/features/far-lod/lodgenlayout.cpp -- and every writer here calls it. The loader takes an
		 * EMPTY data root, which means the session's own resource stack -- the
		 * same assets the chunk pass and the viewport read. */
		nativeDataRoot.clear();
		if ( wantNative() ) {
			const QString nativeDir = lodgenFo4csWorldDir( outputDir(), world->worldspaceEdid() );
			QDir().mkpath( nativeDir );
			// The two modules of the pair, from their rows: the ladder is the several-levels-per-mesh library
			// and the occluders are the .lodi's box table. The ladder defaults OFF, the occluders ON.
			lodgenNativeObjectBasedOption( xi( "nativeMode" ) == 1 );
			lodgenNativeProxyFallback( xb( "proxyFallback" ) );
	lodgenNativeMegabuffer( xb( "megabuffer" ) );
			lodgenNativeBegin( world.get(), nativeDir, lodgenNativeLoadModel, &nativeDataRoot,
				QString(), xb( "nativeLadder" ), xb( "nativeOccluders" ) );
			// AGGREGATE RING-3 IMPOSTORS, armed the same way the command line arms them and refusing in the
			// same words: a set is composited from the cell's own trees' card sheets, so there is nothing to
			// photograph without a card tree.
			aggRefusal.clear();
			if ( xb( "aggregate" ) ) {
				const QString cardDir = cardSourceDir();
				if ( cardDir.isEmpty() ) {
					aggRefusal = tr( "aggregate impostors need the impostor card folder: a set is "
						"composited from the cell's own trees' cards" );
				} else {
					const int region[4] = { qMin( x0Spin->value(), x1Spin->value() ),
						qMin( y0Spin->value(), y1Spin->value() ),
						qMax( x0Spin->value(), x1Spin->value() ),
						qMax( y0Spin->value(), y1Spin->value() ) };
					QStringList notes;
					const QHash<quint32, LodgenAggCard> cards = lodgenAggregateCards( *world, region,
						cardDir, cardHalfAuxCheck->isChecked() ? 2 : 1, &notes );
					if ( cards.isEmpty() ) {
						aggRefusal = tr( "aggregate impostors found no usable card set in %1" ).arg( cardDir );
					} else {
						LodgenAggOptions ao;
						ao.minTrees = xi( "aggregateMin" );
						ao.tile = xi( "aggregateTile" );
						ao.views = xi( "aggregateViews" );
						ao.auxDiv = cardHalfAuxCheck->isChecked() ? 2 : 1;
						lodgenNativeSetAggregate( ao, cards );
					}
				}
			}
		}
		/* ONE texture/LTEX/GRAS cache for the whole queue. Per chunk it would
		 * decode every landscape diffuse again, and the grass tint would reread
		 * seventy meshes for every chunk in the range. */
		lodgenDestroyBakeCaches( bakeCaches );
		bakeCaches = lodgenCreateBakeCaches();
		// The pyramid runs ONCE and FIRST.
		vtSuppliesTex = false;
		if ( wantVt() ) {
			progress->setFormat( tr( "the terrain virtual texture\u2026" ) );
			QCoreApplication::processEvents();
			QElapsedTimer vtTimer;
			vtTimer.start();
			LodgenVtOptions vo = vtOptions();
			if ( vtBtrCheck->isChecked() && !vtBtrCheck->isHidden()
				&& btrCheck->isChecked() && texCheck->isChecked() ) {
				vo.btrTexDir = texDir;
				vo.btrDims = QVector<int>{ 4, 8, 16, 32 };
				vtSuppliesTex = true;
			}
			vo.progress = &LodgenPanel::vtProgressThunk;
			vo.progressUser = this;
			QString rep, verr;
			/* THE TERRAIN OPTION: the decals for every option,
			 * the pyramid for full and hybrid. */
			const LodgenTerrainOption to = terrainOption();
			lodbSetTerrainOption( lodgenTerrainOptionName( to ) );
			lodbSetOutsideRule( vo.outsideRule );
			const QString note = lodgenTerrainOptionApply( to, vo );
			if ( !note.isEmpty() )
				lodbNoteCensus( note );
			QString drep;
			if ( lodgenBakeDecals( *world, QString(), outputDir(), vo, bakeCaches, &drep, &verr ) ) {
				lodbNoteCensus( drep );
				lastReport = drep;
			} else
				lastReport = tr( "ground decals: %1" ).arg( verr );
			if ( to == LodgenTerrainOption::Dynamic ) {
				vtSuppliesTex = false;		// no pyramid, so no chunk sheets from it
				if ( vo.outsideRule ) {     // DYNAMIC's half of the rule paint: the map alone
					QStringList rlog;
					if ( lodgenBakeOutsideRule( *world, QString(), outputDir(), vo, &rlog, &verr ) )
						for ( const QString & l : rlog )
							lodbNoteCensus( l );
					else
						lastReport = tr( "outside paint: %1" ).arg( verr );
				}
			}
			else if ( lodgenBakeTerrainVt( *world, QString(), outputDir(), vo, bakeCaches, &rep, &verr ) )
				lastReport = rep;
			else
				lastReport = tr( "terrain virtual texture: %1" ).arg( verr );
			msTextures += vtTimer.elapsed();		// the pyramid is a TEXTURE stage
		}
		runChunkQueue();
		QTimer::singleShot( 0, this, [this]() { step(); } );
	}

	//! The pyramid's per-row callback: repaint, and honour Cancel.
	static bool vtProgressThunk( void * user, int rowsDone, int rowsTotal )
	{
		LodgenPanel * self = static_cast<LodgenPanel *>( user );
		if ( !self )
			return true;
		self->progress->setFormat( tr( "terrain virtual texture \u2014 tile row %1 of %2" )
			.arg( rowsDone ).arg( rowsTotal ) );
		QCoreApplication::processEvents();
		return !self->cancelFlag;
	}

	/*! The chunk pass's options, from the rows. One function, because the
	 *  identity word of "Rebake only what changed" is read off the same
	 *  options the pass bakes with. */
	LodgenChunkPassOptions chunkPassOptions()
	{
		LodgenChunkPassOptions pass;
		pass.plugins = pluginString();
		pass.worldspace = wsBox->currentData().toUInt();
		pass.worldEdid = world->worldspaceEdid();
		pass.wantBtr = btrCheck->isChecked();
		pass.wantBto = objectPassOn();
		pass.wantTex = btrCheck->isChecked() && texCheck->isChecked() && !vtSuppliesTex;
		pass.meshDir = meshDir;
		pass.btoScratchDir = btoScratch;
		pass.texDir = texDir;
		pass.texDataRoot.clear();          // the game's own folders and archives
		pass.cover = coverOptions();
		if ( previewCheck->isChecked() && skope )
			pass.previewDir = QDir::tempPath();

		LodgenTerrainOptions topts;
		topts.water = waterCheck->isChecked();
		topts.targetTrisPerCell = trisSpin->value();
		topts.terrainIdentity = wantTerrainId();
		topts.geomorph = geomorphCheck->isChecked();
		topts.shoreDenser = shoreCheck->isChecked();
		topts.shoreDensity = shoreDensitySpin->value();
		topts.waterSubdiv = xi( "waterSubdiv" );
		pass.terrain = topts;

		LodgenObjectOptions oopts;
		oopts.identity = wantIdentity();
		oopts.treeSway = oopts.identity && swayCheck->isChecked();
		oopts.objectChannels = oopts.identity && channelsCheck->isChecked();
		oopts.aoSkirtCells = aoSkirtSpin->value();
		oopts.cullBuried = cullCheck->isChecked();
		oopts.cullMargin = float( cullMarginSpin->value() );
		oopts.slotFallback = slotFallbackCheck->isChecked();
		oopts.hlodFromNear = hlodFromNearCheck->isChecked();
		oopts.hlodPbrm = hlodFromNearCheck->isChecked() && hlodPbrmCheck->isChecked();
		oopts.hlodAllQuestStates = hlodFromNearCheck->isChecked() && hlodAllQuestCheck->isChecked();
		oopts.bakeAO = aoCheck->isChecked();
		oopts.dataRoot.clear();            // the game's own folders and archives
		oopts.impostorDir = cardSourceDir();
		oopts.impostorFromLevel = impostorLevelBox->currentData().toInt();
		oopts.cardAuxDiv = cardHalfAuxCheck->isChecked() ? 2 : 1;
		oopts.treesOnly = treesOnlyCheck->isChecked();
		pass.object = oopts;
		return pass;
	}

	//! THE CHUNK QUEUE, over the machine:
	//! The panel used to build ONE chunk per event-loop tick, so a 3,060-chunk Commonwealth ran on one core
	//! with fifteen idle.
	void runChunkQueue()
	{
		// an incremental run with nothing dirty still runs: every chunk replays its cache
		if ( queue.isEmpty() && !( incOn && incRun.incremental ) )
			return;
		QVector<LodgenChunkJob> jobs;
		jobs.reserve( queue.size() );
		for ( const ChunkJob & j : queue )
			jobs.append( LodgenChunkJob{ j.dim, j.cx, j.cy } );

		LodgenChunkPassOptions pass = chunkPassOptions();
		if ( incOn )
			lodgenIncrementalArmCache( incRun, world->worldspaceEdid(), pass );

		QString perr;
		lodgenRunChunkPass( jobs, pass,
			[this, &pass]( const LodgenChunkOutcome & r ) {
				if ( incOn )
					lodgenIncrementalNoteRetired( incRun, pass, r );
				progress->setFormat( tr( "chunk %1 at (%2,%3) — %v of %m" )
					.arg( r.dim ).arg( r.cx ).arg( r.cy ) );
				const bool okChunk = ( !btrCheck->isChecked() || r.btrBuilt )
					&& ( !objectPassOn() || r.btoBuilt );
				if ( r.btoSaved )
					writtenBto.append( r.btoPath );
				bool added = false;
				if ( skope && previewCheck->isChecked() ) {
					if ( !r.btrPreviewPath.isEmpty() )
						added = skope->addWorkspaceDocumentFromFile( r.btrPreviewPath ) || added;
					if ( !r.btoPreviewPath.isEmpty() )
						added = skope->addWorkspaceDocumentFromFile( r.btoPreviewPath ) || added;
					if ( added && skope->getGLView() && framePending )
						skope->getGLView()->frameAll();
				}
				map->markChunk( r.dim, r.cx, r.cy,
					okChunk ? LodgenProgressMap::Chunk : LodgenProgressMap::Failed );
				done++;
				progress->setValue( done );
				// the window must stay live: this is the only place that pumps
				QCoreApplication::processEvents();
			},
			[this]() { return cancelFlag.load(); },
			&msMeshes, &msTextures, &perr );
		if ( !perr.isEmpty() )
			lastReport = perr;
	}


	void step()
	{
		if ( cancelFlag || done >= queue.size() ) {
			QString tail;
			// not on wantIdentity since 2026-09-12
			if ( !cancelFlag && !writtenBto.isEmpty() && objectPassOn()
				&& arraysCheck->isChecked() ) {
				// before the atlas: the arrays key on the shapes' own diffuse paths
				const QString ws = world->worldspaceEdid();
				const QString arrDir = objectsDir();
				QDir().mkpath( arrDir );
				progress->setFormat( tr( "writing the texture arrays\u2026" ) );
				QCoreApplication::processEvents();
				QElapsedTimer t;
				t.start();
				QString rep, aerr;
				if ( lodgenBuildTextureArrays( writtenBto, QString(),
					arrDir + "/" + ws + QStringLiteral( ".LodgenArrays" ),
					objectsGame( QStringLiteral( "LodgenArrays" ) ), &rep, &aerr ) ) {
					tail += tr( ", arrays: %1" ).arg( rep );
					if ( wantNative() )
						lodgenNoteLayoutDir( arrDir );
				} else
					tail += tr( ", arrays: %1" ).arg( aerr );
				msTextures += t.elapsed();
			}
			if ( !cancelFlag && !writtenBto.isEmpty() && atlasCheck->isChecked()
				&& !atlasCheck->isHidden() && objectPassOn() ) {
				const QString ws = world->worldspaceEdid();
				const QString atlasDir = objectsDir();
				QDir().mkpath( atlasDir );
				progress->setFormat( tr( "packing the object atlas\u2026" ) );
				QCoreApplication::processEvents();
				QElapsedTimer t;
				t.start();
				QString aerr;
				// Vanilla's own sheet is DXT1 (measured), so the stock target gets BC1 with one-bit alpha for
				// the cut-outs - parity and half the memory - and FO4CS keeps BC3's eight-bit alpha, which
				// only a consumer that soft-blends card edges can spend.
				const int atlasFmt = xi( "atlasFormat" );
				const bool atlasBc1 = atlasFmt < 0 ? !fo4cs() : ( atlasFmt == 1 );
				if ( lodgenBuildAtlas( writtenBto, QString(),
					atlasDir + "/" + ws + QStringLiteral( ".LodgenObjects" ),
					objectsGame( QStringLiteral( "LodgenObjects" ) ),
					outputDir(), atlasBc1, &aerr ) ) {
					tail = tr( ", atlas %1" ).arg( atlasBc1 ? tr( "written (BC1)" ) : tr( "written (BC3)" ) );
					if ( wantNative() )
						lodgenNoteLayoutDir( atlasDir );
				} else
					tail = tr( ", atlas: %1" ).arg( aerr );
				msTextures += t.elapsed();
			}
			if ( !cancelFlag && !writtenBto.isEmpty() && objectPassOn() && xb( "merge" ) ) {
				// last: one shape per material the engine can tell apart
				progress->setFormat( tr( "merging the chunk shapes\u2026" ) );
				QCoreApplication::processEvents();
				QElapsedTimer t;
				t.start();
				QString rep, merr;
				if ( lodgenMergeChunkShapes( writtenBto, &rep, &merr ) )
					tail += tr( ", merged %1" ).arg( rep );
				else
					tail += tr( ", merge: %1" ).arg( merr );
				msMeshes += t.elapsed();
			}
			if ( !cancelFlag && !writtenBto.isEmpty() && objectPassOn()
				&& simplifyCheck->isChecked() && !hlodFromNearCheck->isChecked() ) {
				// the far rings, on the MERGED shapes: one proxy per cluster
				progress->setFormat( tr( "simplifying the far rings\u2026" ) );
				QCoreApplication::processEvents();
				QElapsedTimer t;
				t.start();
				LodgenSimplifyOptions sopts;
				sopts.ratio8 = float( simplify8Spin->value() );
				sopts.ratio16 = float( simplify16Spin->value() );
				sopts.ratio32 = float( simplify32Spin->value() );
				sopts.errorWorld = float( simplifyErrorSpin->value() );
				QString rep2, serr;
				if ( lodgenSimplifyFarRings( writtenBto, sopts, &rep2, &serr ) )
					tail += tr( ", far rings: %1" ).arg( rep2 );
				else
					tail += tr( ", far rings: %1" ).arg( serr );
				msMeshes += t.elapsed();
			}
			// not on wantIdentity since 2026-09-12
			if ( !cancelFlag && !writtenBto.isEmpty() && objectPassOn()
				&& arraysCheck->isChecked() && !cardSourceDir().isEmpty() ) {
				// the card sets the chunks stand on, as arrays beside the mesh arrays
				const QString ws = world->worldspaceEdid();
				const QString arrDir = objectsDir();
				QDir().mkpath( arrDir );
				progress->setFormat( tr( "writing the card arrays\u2026" ) );
				QCoreApplication::processEvents();
				QElapsedTimer t;
				t.start();
				QString rep, cerr2;
				if ( lodgenBuildCardArrays( writtenBto, cardSourceDir(),
					arrDir + "/" + ws + QStringLiteral( ".LodgenCards" ),
					objectsGame( QStringLiteral( "LodgenCards" ) ),
					cardHalfAuxCheck->isChecked() ? 2 : 1, &rep, &cerr2 ) ) {
					tail += tr( ", card arrays: %1" ).arg( rep );
					if ( wantNative() )
						lodgenNoteLayoutDir( arrDir );
					/* the emitter links the arrays just written, while the
					 * manifests still sit beside the chunks (the teardown below
					 * removes them before the pair is written). */
					if ( lodgenNativeActive() ) {
						QString lerr;
						if ( !lodgenNativeLinkCards( writtenBto,
							arrDir + "/" + ws + QStringLiteral( ".LodgenCards" ), &lerr ) ) {
							tail += tr( ", native: not written, %1" ).arg( lerr );
							lodgenNativeEnd();
						}
					}
				} else
					tail += tr( ", card arrays: %1" ).arg( cerr2 );
				msImpostors += t.elapsed();		// the IMPOSTOR stage
			}
			// THE SCRATCH TEARDOWN:
			// LAST of the object passes: the texture arrays, the atlas, the shape merge, the far-ring cut and
			// the card arrays above have all had the chunks and their manifests side by side, exactly as they
			// did when the chunks lived in the mod folder.
			if ( !btoScratch.isEmpty() ) {
				// The sidecars BTOFREE1 keeps land beside the files they describe, which
				// means FO4CSLOD\<ws>\ and no longer meshes\terrain\<ws>\.
				const QString manifestDir = lodgenFo4csWorldDir( outputDir(), world->worldspaceEdid() );
				QDir().mkpath( manifestDir );
				const LodgenBtoScratchResult r =
					lodgenDropBtoScratch( writtenBto, btoScratch, manifestDir );
				tail += tr( ", %1 .bto chunk(s) dropped from the mod folder (%2 bytes)" )
					.arg( r.dropped ).arg( r.freed );
				for ( const QString & w : r.warnings )
					tail += tr( ", %1" ).arg( w );
				writtenBto.clear();
				btoScratch.clear();
			}
			// The native pair, written once the chunk queue has handed the emitter every placement -- the same
			// order the CLI's region driver uses.
			bool incPairRefused = false;
			if ( incOn && !cancelFlag && lodgenNativeActive() ) {
				const QString cc = lodgenIncrementalCacheCensus( incRun );
				if ( !cc.isEmpty() )
					lodbNoteCensus( cc );
				const QStringList refused = lodgenIncrementalCacheRefusal( incRun );
				if ( !refused.isEmpty() ) {
					incPairRefused = true;
					incNotes += refused;
					tail += tr( ", the native pair was NOT rewritten — untick \"Rebake only what "
						"changed\" for one whole bake" );
				} else {
					lodgenIncrementalOfferReuse( incRun );
				}
			}
			if ( lodgenNativeActive() ) {
				if ( !cancelFlag && !incPairRefused ) {
					progress->setFormat( tr( "writing the native object files…" ) );
					QCoreApplication::processEvents();
					QElapsedTimer t;
					t.start();
					QString nrep, nerr;
					if ( lodgenNativeWrite( &nrep, &nerr ) ) {
						tail += tr( ", %1" ).arg( nrep.section( QChar( '\n' ), 0, 0 ) );
						// Wave 309: Single-load .lodo/.lodi + parallel independent post-bake passes + .lodsdf wiring
						const bool wantOcc = xb( "exteriorOccluders" );
						const bool wantGeo = xb( "geomorph" );
						const bool wantMlt = xb( "meshlets" );
						const bool wantErr = xb( "terrainError" );
						const bool wantPrb = xb( "envProbes" );
						const bool wantSdf = xb( "clipmapSdf" );
						const bool wantMt  = xb( "mipTail" );
						const bool wantDep = xb( "incrementalDelta" );
						const bool wantPak = xb( "lodPak" );
						const bool wantFsl = xb( "consolidateFslod" );
						if ( wantOcc || wantGeo || wantMlt || wantErr || wantPrb || wantSdf || wantMt || wantDep || wantPak || wantFsl ) {
							const QString edid = world->worldspaceEdid();
							const QString wsDir = lodgenFo4csWorldDir( outputDir(), edid );
							const QString lodoP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodo" );
							const QString lodiP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodi" );
							const QString lodlP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodl" );
							const bool hasLodl = QFileInfo::exists( lodlP );

							LodoHeader mh{}; LodoLibrary mlib;
							LodiHeader ih{}; LodiTable mlodi;
							QString readErr;
							const bool needLodo = wantGeo || wantMlt || wantPrb || wantSdf || wantDep;
							const bool needLodi = wantMlt || wantPrb || wantSdf || wantDep;
							const bool haveLodo = needLodo && QFileInfo::exists( lodoP ) && lodoRead( lodoP, &mh, &mlib, true, &readErr );
							const bool haveLodi = needLodi && QFileInfo::exists( lodiP ) && lodiRead( lodiP, &ih, &mlodi, false, &readErr );

							// Phase 1: Run all independent sidecar bakers in parallel (read-only shared mlib/mlodi)
							QString sOcc, sGeo, sMlt, sErr, sPrb, sSdf, sMt;
							std::vector<std::thread> postThreads;
							if ( wantOcc ) {
								postThreads.emplace_back( [&]() {
									const QString occP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodocc" );
									QString occSummary, occErr;
									if ( lodOccluderBakeFromFiles( lodoP, lodiP, occP, LodOccluderConfig(), &occSummary, &occErr ) )
										sOcc = QStringLiteral( ", %1" ).arg( occSummary );
									else
										sOcc = QStringLiteral( ", lodocc: %1" ).arg( occErr );
								} );
							}
							if ( wantGeo && haveLodo ) {
								postThreads.emplace_back( [&]() {
									const QString geoP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodgeo" );
									QString gerr;
									std::vector<LodGeomorphDelta> deltas;
									const LodGeomorphStats gst = lodBuildCollapseGeomorph( mlib, deltas );
									if ( lodGeomorphWrite( geoP, deltas, &gerr ) )
										sGeo = QStringLiteral( ", lodgeo: %1 morphed/%2 verts" ).arg( gst.morphedVertices ).arg( gst.totalVertices );
									else
										sGeo = QStringLiteral( ", lodgeo: %1" ).arg( gerr );
								} );
							}
							if ( wantMlt && haveLodo ) {
								postThreads.emplace_back( [&]() {
									QString merr;
									LodMeshletPack mpack;
									if ( lodBuildMeshlets64( mlib, mpack, 0.5f, &merr )
										&& lodBuildMeshletDag( mpack, 4, &merr )
										&& lodBuildMeshletBvh8( mpack, &merr )
										&& lodMeshletsWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodml" ), mpack, &merr ) ) {
										sMlt = QStringLiteral( ", lodml: %1 meshlets/%2 DAG" ).arg( mpack.meshlets.size() ).arg( mpack.dagGroups.size() );
									} else {
										sMlt = QStringLiteral( ", lodml: %1" ).arg( merr );
									}
									if ( haveLodi ) {
										std::vector<FsLod::FarEmitterProxy> ems;
										lodBuildFarEmitters( mlib, mlodi, ems, 512.0f, &ih );
										if ( lodFarEmittersWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodem" ), ems, &merr ) )
											sMlt += QStringLiteral( ", lodem: %1" ).arg( ems.size() );
									}
								} );
							}
							if ( wantErr && hasLodl ) {
								postThreads.emplace_back( [&]() {
									QString eerr;
									LodTerrainErrorTree errTree;
									if ( lodTerrainErrorBakeFromLodl( lodlP, errTree, &eerr )
										&& lodTerrainErrorWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".loderr" ), errTree, &eerr ) ) {
										sErr = QStringLiteral( ", loderr: %1x%1" ).arg( errTree.header.gridDim );
									} else {
										sErr = QStringLiteral( ", loderr: %1" ).arg( eerr );
									}
								} );
							}
							if ( wantPrb && hasLodl ) {
								postThreads.emplace_back( [&]() {
									QString perr;
									LodEnvProbeGrid pgrid;
									if ( lodEnvProbeBake( lodlP, haveLodo ? &mlib : nullptr, haveLodi ? &mlodi : nullptr, LodEnvProbeConfig(), pgrid, &perr, haveLodi ? &ih : nullptr )
										&& lodEnvProbeWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodprb" ), pgrid, &perr ) ) {
										sPrb = QStringLiteral( ", lodprb: %1x%2" ).arg( pgrid.header.gridW ).arg( pgrid.header.gridH );
									} else {
										sPrb = QStringLiteral( ", lodprb: %1" ).arg( perr );
									}
								} );
							}
							if ( wantSdf && hasLodl ) {
								postThreads.emplace_back( [&]() {
									QString ferr;
									LodClipmapSdf sdf;
									if ( lodSdfBake( lodlP, haveLodo ? &mlib : nullptr, haveLodi ? &mlodi : nullptr, LodSdfConfig(), sdf, &ferr, haveLodi ? &ih : nullptr )
										&& lodSdfWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodsdf" ), sdf, &ferr ) ) {
										sSdf = QStringLiteral( ", lodsdf: %1 clips" ).arg( sdf.header.clipCount );
									} else {
										sSdf = QStringLiteral( ", lodsdf: %1" ).arg( ferr );
									}
								} );
							}
							if ( wantMt ) {
								postThreads.emplace_back( [&]() {
									QString terr;
									LodMipTailPack mtpack;
									if ( lodMipTailBuildFromDir( wsDir, mtpack, 64u, &terr )
										&& lodMipTailWrite( wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodmt" ), mtpack, &terr ) ) {
										sMt = QStringLiteral( ", lodmt: %1 DDS" ).arg( mtpack.entries.size() );
									} else {
										sMt = QStringLiteral( ", lodmt: %1" ).arg( terr );
									}
								} );
							}
							for ( auto & th : postThreads ) th.join();
							tail += sOcc + sGeo + sMlt + sErr + sPrb + sSdf + sMt;

							// Phase 2: Packaging passes (depend on all Phase 1 sidecars above)
							QString serr;
							if ( wantDep ) {
								const QString depP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".loddep" );
								LodCellDepManifest oldMan, newMan;
								const bool hadOld = QFileInfo::exists( depP ) && lodDepRead( depP, oldMan, &serr );
								if ( lodDepBuildManifest( hasLodl ? lodlP : QString(),
										haveLodo ? &mlib : nullptr, haveLodi ? &mlodi : nullptr, newMan, &serr, haveLodi ? &ih : nullptr )
									&& lodDepWrite( depP, newMan, &serr ) ) {
									if ( hadOld ) {
										const LodDirtyCellDiff diff = lodDepDiffCells( oldMan, newMan );
										if ( diff.totalDirty() == 0u ) {
											tail += tr( ", loddep: 0 dirty cells (unchanged)" );
										} else {
											const QString deltaP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( "_Delta.lodpak" );
											LodPakBuildStats dst{};
											if ( lodPakBuildFromDir( wsDir, deltaP, LodPakFilter::GeometryAndSidecars, true, &dst, &serr ) )
												tail += tr( ", delta: %1 dirty cells -> _Delta.lodpak (%2 files)" ).arg( diff.totalDirty() ).arg( dst.fileCount );
										}
									} else {
										tail += tr( ", loddep: baseline %1 cells" ).arg( newMan.cells.size() );
									}
								}
							}
							if ( wantPak ) {
								const QString pakP = wsDir + QStringLiteral( "/" ) + edid + QStringLiteral( ".lodpak" );
								LodPakBuildStats pst{};
								if ( lodPakBuildFromDir( wsDir, pakP, LodPakFilter::GeometryAndSidecars, false, &pst, &serr ) ) {
									tail += tr( ", lodpak: %1 files (%2 MB)" ).arg( pst.fileCount )
										.arg( double( pst.archiveBytes ) / ( 1024.0 * 1024.0 ), 0, 'f', 1 );
									if ( xb( "lodPakArchiveOnly" ) ) {
										const int mv = lodPakMovePackedLooseToBackup( wsDir, pakP, &serr );
										if ( mv >= 0 ) tail += tr( " (archived %1 loose -> _loose_backup/)" ).arg( mv );
									}
								} else {
									tail += tr( ", lodpak: %1" ).arg( serr );
								}
							}
							if ( wantFsl ) {
								LodConsolidateStats cst{};
								if ( lodConsolidateWorldspace( wsDir, edid, wsDir, QString(), &cst, &serr ) ) {
									const double mb = double( cst.worldFileBytes + cst.geomFileBytes + cst.placeFileBytes ) / ( 1024.0 * 1024.0 );
									tail += tr( ", 3x .fslod: %1 MB (Zstd)" ).arg( mb, 0, 'f', 1 );
								} else {
									tail += tr( ", fslod: %1" ).arg( serr );
								}
							}
						}
					} else
						tail += tr( ", native: %1" ).arg( nerr );
					msMeshes += t.elapsed();
					// The aggregate SHEETS, written after the pair because the compositor runs inside the
					// .lodi write.
					if ( !lodgenNativeAggregateSets().isEmpty() ) {
						QStringList aggWritten;
						QString aggErr;
						bool aggOk = true;
						for ( const LodgenAggSet & a : lodgenNativeAggregateSets() )
							if ( !lodgenAggregateWrite( outputDir(), world->worldspaceEdid(),
									a, &aggWritten, &aggErr ) ) {
								aggOk = false;
								break;
							}
						tail += aggOk
							? tr( ", %1 aggregate set(s), %2 file(s)" )
								.arg( lodgenNativeAggregateSets().size() ).arg( aggWritten.size() )
							: tr( ", aggregate: %1" ).arg( aggErr );
					}
					if ( !aggRefusal.isEmpty() )
						tail += tr( ", aggregate: %1" ).arg( aggRefusal );
				}
				lodgenNativeEnd();
			}
			// REBAKE ONLY WHAT CHANGED: the record, LAST, after every file it lists is on disk -- the command
			// line's order.
			if ( incOn ) {
				if ( !cancelFlag && !incPairRefused ) {
					lodbNoteCensus( stageTimeLine() );
					lodbNoteCensus( lodgenBakeCensusLine() );
					QStringList recWarn;
					QString recLine;
					const bool recOk = lodgenIncrementalWriteRecord( incRun, *world,
						{ QStringLiteral( "--panel" ) }, QStringList(), &recWarn, &recLine );
					incNotes += recWarn;
					if ( !recLine.isEmpty() )
						incNotes << recLine;
					tail += recOk ? QStringLiteral( ", " ) + incCensus + tr( ", bake record written" )
						: QStringLiteral( ", " ) + incCensus + tr( ", the bake record was NOT written" );
				}
				incOn = false;
			} else if ( !incCensus.isEmpty() ) {
				tail += QStringLiteral( ", " ) + incCensus;
			}
			incCensus.clear();
			world.reset();
			lodgenDestroyBakeCaches( bakeCaches );
			bakeCaches = nullptr;
			writtenBto.clear();
			/* the notes (refusals, warnings, the record's read-back) go under the
			 * first line, so they reach the result's tooltip and not the bar */
			const QString incTail = incNotes.isEmpty() ? QString()
				: QStringLiteral( "\n" ) + incNotes.join( QChar( '\n' ) );
			incNotes.clear();
			finishAll( ( cancelFlag ? tr( "cancelled after %1 chunk(s)" ).arg( done )
				: tr( "done \u2014 %1 chunk(s)%2" ).arg( done ).arg( tail ) ) + incTail );
			return;
		}
	}

	//! The four stage times, in one line, in the order the work happens.
	QString stageTimeLine() const
	{
		// the words live in lodgen.cpp, so the panel and the command line
		// cannot drift apart on them
		return lodgenStageTimeLine( msLandscape, msMeshes, msTextures, msImpostors,
			lodgenNativeLibrarySplit() );
	}

	void finishAll( const QString & message )
	{
		running = false;
		cancelButton->setEnabled( false );
		refreshSummary();		// Generate comes back only if the panel can still run
		progress->setStyleSheet( QStringLiteral( "QProgressBar { color: %1; }" )
			.arg( wwSkinColor( "textMuted" ) ) );
		progress->setFormat( message.isEmpty() ? tr( "done" ) : message.section( QChar( '\n' ), 0, 0 ) );
		if ( progress->maximum() > 0 && !cancelFlag )
			progress->setValue( progress->maximum() );
		map->setLabel( message.section( QChar( '\n' ), 0, 0 ) );
		if ( resultLabel ) {
			// The four stage times, then the bake census -- how many threads the run was allowed, how many
			// chunk jobs it had, how many workers the queue could actually use, and what it cost the machine.
			resultLabel->setText( stageTimeLine() + QStringLiteral( "\n" ) + lodgenBakeCensusLine() );
			resultLabel->setToolTip( message );
			resultLabel->setVisible( true );
		}
		cancelFlag = false;
	}

	//! Splice a finished chunk into the workspace at its WORLD position (the
	//! shipped file stays at the origin - the engine places it by filename).
	void preview( NifModel & nif, int cx, int cy, const QString & tag )
	{
		if ( !previewCheck->isChecked() || !skope )
			return;
		const QString previewPath = QDir::tempPath() + QStringLiteral( "/lodgen_preview_" ) + tag + QStringLiteral( ".nif" );
		bool added = false;
		if ( tag.endsWith( QStringLiteral( "_bto" ) ) ) {
			// BTO shapes self-place (world translation baked, per vanilla)
			added = nif.saveToFile( previewPath ) && skope->addWorkspaceDocumentFromFile( previewPath );
		} else {
			QModelIndex root = nif.getBlockIndex( 0 );
			nif.set<Vector3>( root, "Translation", Vector3( float( cx ) * 4096.0f, float( cy ) * 4096.0f, 0.0f ) );
			added = nif.saveToFile( previewPath ) && skope->addWorkspaceDocumentFromFile( previewPath );
			nif.set<Vector3>( root, "Translation", Vector3() );
		}
		/* Frame what has landed so far. As chunks accumulate the frame grows
		 * with them, which is the "whole landscape filling in" the request
		 * describes; the user can zoom once the run is over. */
		if ( added && skope->getGLView() && framePending )
			skope->getGLView()->frameAll();
	}

	NifSkope * skope;
	OrderedPathList * pluginList;
	OrderedPathList * resourceList = nullptr;
	QWidget * resourceHost = nullptr;
	QLabel * pluginLabel = nullptr, * resourceLabel = nullptr, * sourceStatus = nullptr;
	QComboBox * sourceBox = nullptr;
	QList<QWidget *> pluginButtons;
	QStringList mo2Plugins;
	//! Mod Organizer 2 profile (off disk): its rows, its resolved stack, its refusal
	QLineEdit * mo2ProfileEdit = nullptr, * mo2ModsEdit = nullptr;
	QWidget * mo2ProfileHost = nullptr, * mo2ModsHost = nullptr;
	QLabel * mo2ProfileLabel = nullptr, * mo2ModsLabel = nullptr, * mo2StackLabel = nullptr;
	QListWidget * mo2StackList = nullptr;
	QStringList mo2DiskStack;
	QString mo2DiskError;
	//! the plugin list you typed, held while MO2 mode owns the list widget
	QStringList specifiedPlugins;
	QStringList savedManagerFolders;
	bool managerFoldersPushed = false;
	bool shownOnce = false;
	bool wsRefreshPending = false;
	QLineEdit * outEdit, * impostorEdit;
	QComboBox * impostorLevelBox = nullptr;
	QComboBox * cardFramesBox = nullptr;
	QLabel * cardFramesLabel = nullptr;
	QComboBox * cardResBox = nullptr;
	QLabel * cardResLabel = nullptr;
	QCheckBox * cardHalfAuxCheck = nullptr;
	QLabel * cardCostLabel = nullptr;

	//! The grid and the RUN's resolution of the card sets already in `impostorEdit`'s directory, read from the
	//! first `<id>_oct.lodm` there, or zeroes when it holds none.
	QPair<int, int> cardsOnDisk() const
	{
		const QString dir = cardSourceDir();
		if ( dir.isEmpty() )
			return { 0, 0 };
		QDir d( dir );
		const QStringList sets = d.entryList( { QStringLiteral( "*_oct.lodm" ) }, QDir::Files, QDir::Name );
		if ( sets.isEmpty() )
			return { 0, 0 };
		QFile f( d.filePath( sets.first() ) );
		if ( !f.open( QIODevice::ReadOnly ) )
			return { 0, 0 };
		const LodmMaterial lm = lodmParse( f.readAll() );
		if ( !lm.ok )
			return { 0, 0 };
		const QJsonObject card = lm.root.value( QStringLiteral( "card" ) ).toObject();
		return { card.value( QStringLiteral( "oct" ) ).toInt(),
			card.value( QStringLiteral( "base" ) ).toInt() };
	}
	QLabel * impostorLevelLabel = nullptr;
	QComboBox * wsBox, * dimBox, * heightmapSizeBox;
	QComboBox * presetBox = nullptr;
	QPushButton * preflightButton = nullptr;
	QComboBox * previewBox = nullptr;
	QLabel * previewLabel = nullptr;
	QSpinBox * x0Spin, * y0Spin, * x1Spin, * y1Spin, * trisSpin, * aoSpin, * ovSpin, * shoreDensitySpin;
	QSpinBox * aoSkirtSpin = nullptr, * cullMarginSpin = nullptr;
	QCheckBox * swayCheck = nullptr, * channelsCheck = nullptr, * cullCheck = nullptr, * slotFallbackCheck = nullptr;
	QCheckBox * hlodFromNearCheck = nullptr;
	QCheckBox * hlodPbrmCheck = nullptr;
	QCheckBox * hlodAllQuestCheck = nullptr;
	QCheckBox * simplifyCheck = nullptr;
	QDoubleSpinBox * simplify8Spin = nullptr, * simplify16Spin = nullptr,
		* simplify32Spin = nullptr, * simplifyErrorSpin = nullptr;
	QCheckBox * arraysCheck = nullptr;
	QCheckBox * lodtCheck, * heightmapCheck, * objectsCheck, * btrCheck;
	QCheckBox * nativeCheck = nullptr;			//!< the FO4CS head of the object section
	QCheckBox * treesOnlyCheck = nullptr;		//!< impostor cards are trees only
	std::function<void()> syncObjectRows, syncRangeRows;
	//! The four stage times of the last run, in milliseconds, in the order the result line prints them.
	qint64 msLandscape = 0, msMeshes = 0, msTextures = 0, msImpostors = 0;
	//! atomics: the landscape stage is accumulated on the worker thread
	std::atomic<qint64> msLandscapeWorker { 0 };
	QRadioButton * lodtFullRadio, * lodtAoOnlyRadio;
	QCheckBox * texCheck, * identityCheck, * terrainIdCheck, * aoCheck, * waterCheck,
		* geomorphCheck, * atlasCheck, * shoreCheck, * previewCheck;
	QCheckBox * coverCheck = nullptr;
	QSpinBox * tintSpin = nullptr;
	QLabel * tintLabel = nullptr;
	QCheckBox * vtCheck = nullptr, * vtBtrCheck = nullptr;
	QComboBox * vtFinestBox = nullptr;
	QLabel * vtSummary = nullptr, * vtFinestLabel = nullptr;
	QComboBox * terrainBox = nullptr;
	QLabel * terrainLabel = nullptr;
	QComboBox * outsideBox = nullptr;       //!< the rule paint outside
	QLabel * outsideLabel = nullptr;
	QList<QWidget *> vtSub;
	//! ONE REGISTRY FOR THE ROWS LANE PANEL1 ADDED:
	//! Key = the `LodGeneration/` settings key without its group.
	struct WwExtraRow
	{
		QWidget * field = nullptr;
		QVariant dflt;
	};
	QHash<QString, WwExtraRow> extras;
	QHash<QString, QLabel *> extraLabels;
	QCheckBox * roadsCheck = nullptr, * terrainObjAoCheck = nullptr,
		* waterBodiesCheck = nullptr, * aggregateCheck = nullptr;
	LodgenSection * roadsSection = nullptr, * terrainObjAoSection = nullptr,
		* waterBodiesSection = nullptr, * aggregateSection = nullptr;
	QString aggRefusal;			//!< why the aggregate module did not arm, in words
	bool vtSuppliesTex = false;
	QList<QWidget *> objectsSub, btrSub;
	QWidget * rangeBox;
	QSplitter * splitter = nullptr;
	QScrollArea * scroll = nullptr;
	QComboBox * targetBox = nullptr;
	LodgenSection * lodtSection = nullptr, * heightmapSection = nullptr, * objectsSection = nullptr, * btrSection = nullptr;
	LodgenSection * vtSection = nullptr;
	QLabel * summary = nullptr;
	//! the FO4CS root line under the output field, and its name cell
	QLabel * outRootLabel = nullptr, * outRootName = nullptr;
	QLabel * resultLabel = nullptr;		//!< the four stage times of the last run
	QString nativeDataRoot;				//!< empty = the session's own resource stack
	bool haveBounds = false;
	int bMinX = 0, bMinY = 0, bMaxX = -1, bMaxY = -1;
	QPushButton * wholeButton, * startButton, * cancelButton;
	QProgressBar * progress;
	LodgenProgressMap * map;
	std::unique_ptr<EsmWorld> world;
	LodgenBakeCaches * bakeCaches = nullptr;
	QVector<ChunkJob> queue;
	QStringList writtenBto;
	QString meshDir, texDir, btoScratch, lastReport;
	//! "Rebake only what changed": the ledger run the command line's `--incremental` uses, armed once per bake
	//! in startChunks and closed in step.
	LodgenIncrementalRun incRun;
	bool incOn = false;
	QString incCensus;			//!< the one census line: what was dirty, or why all of it was
	QStringList incNotes;		//!< refusal words, warnings, the record's read-back: the tooltip
	int done = 0;
	bool running = false;
	bool framePending = false;
	std::atomic<bool> cancelFlag { false };
	std::thread worker;
};

//! Batch > LOD Generation: opens the workspace of the same name.
class spWorldLodGenerator final : public Spell
{
public:
	QString name() const override final { return Spell::tr( "LOD Generation workspace" ); }
	QString page() const override final { return Spell::tr( "Batch" ); }
	bool instant() const override final { return false; }
	bool constant() const override final { return true; }
	bool isApplicable( const NifModel *, const QModelIndex & ) override final { return true; }

	QModelIndex cast( NifModel *, const QModelIndex & index ) override final
	{
		NifSkope * win = qobject_cast<NifSkope *>( QApplication::activeWindow() );
		if ( !win ) {
			for ( QWidget * w : QApplication::topLevelWidgets() )
				if ( ( win = qobject_cast<NifSkope *>( w ) ) )
					break;
		}
		if ( win ) {
			if ( auto * wsBtn = win->findChild<QToolButton *>( QStringLiteral( "ViewWorkspacesButton" ) ) ) {
				if ( QMenu * m = wsBtn->menu() )
					for ( QAction * a : m->actions() )
						if ( a->text().remove( QLatin1Char( '&' ) ) == QLatin1String( "LOD Generation" ) ) {
							a->trigger();
							break;
						}
			}
		}
		return index;
	}
};

REGISTER_SPELL( spWorldLodGenerator )

} // namespace

//! The LOD Generation workspace dock. Same shape as the other manager docks.
QDockWidget * tlCreateLodGenerationDock( NifModel *, QMainWindow * mw, GLView * )
{
	auto * dock = new QDockWidget( QObject::tr( "LOD Generation" ), mw );
	dock->setObjectName( QStringLiteral( "LodGenerationDock" ) );
	// the panel scrolls its own settings and pins its action bar: no wrapper
	auto * panel = new LodgenPanel( qobject_cast<NifSkope *>( mw ) );

	// THE PANEL'S OWN SEGMENTED STRIP: LOD | Water:
	// bungo, on seeing the Water tab in the LEFT strip: *"What? I wanted it in that right
	// panel though"*.
	auto * host = new QWidget( dock );
	host->setObjectName( QStringLiteral( "LodPanelHost" ) );
	auto * hostLayout = new QVBoxLayout( host );
	hostLayout->setContentsMargins( 6, 4, 6, 6 );
	hostLayout->setSpacing( 0 );

	auto * tabs = new QTabBar( host );
	tabs->setObjectName( QStringLiteral( "LodPanelModeSelector" ) );
	tabs->setDocumentMode( true );
	tabs->setDrawBase( false );
	tabs->setExpanding( false );
	tabs->setUsesScrollButtons( false );
	tabs->setSizePolicy( QSizePolicy::Maximum, QSizePolicy::Fixed );
	tabs->setAccessibleName( QObject::tr( "LOD Generation panel mode" ) );

	auto * stack = new QStackedWidget( host );
	stack->setObjectName( QStringLiteral( "LodPanelStack" ) );
	const int lodPage = stack->addWidget( panel );
	const int lodTab = tabs->addTab( QObject::tr( "LOD" ) );
	tabs->setTabData( lodTab, lodPage );
	tabs->setTabToolTip( lodTab, QObject::tr( "Generate terrain, object and impostor LOD" ) );

	QObject::connect( tabs, &QTabBar::currentChanged, stack, [tabs, stack]( int index ) {
		if ( index < 0 )
			return;
		const int page = tabs->tabData( index ).toInt();
		if ( page >= 0 && page < stack->count() )
			stack->setCurrentIndex( page );
	} );

	hostLayout->setSpacing( -1 );
	hostLayout->addWidget( tabs, 0 );
	hostLayout->addWidget( stack, 1 );
	tabs->raise();
	dock->setWidget( host );
	dock->setAllowedAreas( Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea );
	mw->addDockWidget( Qt::RightDockWidgetArea, dock );
	dock->hide();
	return dock;
}
