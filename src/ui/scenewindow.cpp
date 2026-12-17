/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "scenewindow.h"

#include "gl/glproperty.h"
#include "gl/scenelighting.h"
#include "gl/lookdevstage.h"
#include "cellworldanim.h"	// MODULES1: the cell world clock (nothing acts paused; red WW_CELL_CLOCK_RED=harness)
#include "features/air/cellvolair.h"	// lane VOLAIR1
#include "features/shared/cellpasstime.h"	// lane PERF1
#include "features/post/gametaa.h"
#include "features/shadows/shadowset.h"	// lane TERRSHADOW1
#include "features/sky/atmosphere.h"	// lane ATMO1
#include "features/clouds/cloudmap.h"	// lane CLOUD1
#include "features/clouds/cloudvol.h"	// lane CLOUD2
#include "features/clouds/cloudshadow.h"	// lane CLOUD3
#include "features/clouds/cloudfly.h"	// lane CLOUD4
#include "features/gi/cellssgi.h"	// lane SSGI1
#include "gl/celllights.h"	// lane GAPTOOL1: the SSAO row
#include "features/post/cellbloom.h"	// lane GAPTOOL1: the Bloom row
#include "features/particles/fxparity.h"	// lane FXPARITY1
#include "ui/cellshowpanel.h"	// lane OPENCELLFIX2: the Display tab's fog and shadow rows share these settings
#include "features/weather/esmweather.h"
#include "features/exposure/physunits.h"	// lane PHYSUNITS1: Game Light Brightness
#include "ui/scenewxrows.h"	// lane MODULES1 items 4 + 12: weather overrides, row layout
#include "harnesswindow.h"
#include "ui/widgets/wwnumberfield.h"
#include "wwskin.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariant>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>

namespace {

constexpr int kCardLabelColWidth = 152;

//! Font-independent HiDPI disclosure triangle matching PBRMaterialEditorQt's DisclosureButton.
QIcon wwSceneDisclosureIcon( bool expanded, int size, const QColor & color )
{
	const QPolygonF down{ { 0.18, 0.32 }, { 0.82, 0.32 }, { 0.50, 0.74 } };
	const QPolygonF right{ { 0.32, 0.18 }, { 0.32, 0.82 }, { 0.74, 0.50 } };
	const QPolygonF & unitShape = expanded ? down : right;
	QIcon icon;
	for ( int scale : { 1, 2 } ) {
		QPixmap pm( size * scale, size * scale );
		pm.setDevicePixelRatio( scale );
		pm.fill( Qt::transparent );
		QPainter p( &pm );
		p.setRenderHint( QPainter::Antialiasing, true );
		p.setPen( Qt::NoPen );
		p.setBrush( color );
		QPolygonF scaled;
		for ( const QPointF & pt : unitShape )
			scaled << pt * size;
		p.drawPolygon( scaled );
		p.end();
		icon.addPixmap( pm );
	}
	return icon;
}

//! Prevents closed QComboBoxes from stealing wheel scroll even after they have focus.
struct SceneClosedComboWheelGuard : QObject
{
	explicit SceneClosedComboWheelGuard( QObject * parent ) : QObject( parent ) {}
	bool eventFilter( QObject * obj, QEvent * ev ) override
	{
		if ( ev->type() == QEvent::Wheel ) {
			if ( auto * cb = qobject_cast<QComboBox *>( obj ) ) {
				if ( !cb->view() || !cb->view()->isVisible() ) {
					ev->ignore();
					return true;
				}
			}
		}
		return false;
	}
};

//! Keeps a row label's enabled state synced with its buddy widget.
struct SceneRowEnabledWatch : QObject
{
	QLabel * label = nullptr;
	explicit SceneRowEnabledWatch( QObject * parent, QLabel * lbl )
		: QObject( parent ), label( lbl )
	{}
	bool eventFilter( QObject * obj, QEvent * ev ) override
	{
		if ( label && ev->type() == QEvent::EnabledChange )
			label->setEnabled( static_cast<QWidget *>( obj )->isEnabled() );
		return false;
	}
};

//! Updates a Reset button whenever its spinbox enabled state changes.
struct SceneResetEnabledWatch : QObject
{
	std::function<void()> fn;
	explicit SceneResetEnabledWatch( QObject * parent, std::function<void()> callback )
		: QObject( parent ), fn( std::move( callback ) )
	{}
	bool eventFilter( QObject *, QEvent * ev ) override
	{
		if ( ev->type() == QEvent::EnabledChange && fn )
			fn();
		return false;
	}
};

//! Makes clicking the card title/subtitle area toggle the card open/closed.
struct SceneHeaderClickWatch : QObject
{
	std::function<void()> onClick;
	explicit SceneHeaderClickWatch( QObject * parent, std::function<void()> cb )
		: QObject( parent ), onClick( std::move( cb ) )
	{}
	bool eventFilter( QObject *, QEvent * ev ) override
	{
		if ( ev->type() == QEvent::MouseButtonRelease && onClick ) {
			onClick();
			return true;
		}
		return false;
	}
};

struct SceneRowEntry
{
	QLabel * label = nullptr;
	QWidget * field = nullptr;
	QToolButton * resetBtn = nullptr;
	QString labelText;
	int subHeadingIdx = -1;
	bool inAdvanced = false;
	int gridRow = -1;
};

struct SceneCard
{
	QString title;
	QString subtitle;
	QFrame * frame = nullptr;
	QCheckBox * masterBox = nullptr;
	QToolButton * chevronBtn = nullptr;
	QWidget * bodyWidget = nullptr;
	QGridLayout * primaryGrid = nullptr;
	QToolButton * advToggleBtn = nullptr;
	QWidget * advWidget = nullptr;
	QGridLayout * advGrid = nullptr;
	QVector<SceneRowEntry> rows;
	QVector<QLabel *> subHeadings;
	int primaryRowCount = 0;
	int advRowCount = 0;
	bool expanded = true;
	bool savedExpanded = true;
	bool advExpanded = false;
	bool savedAdvExpanded = false;
	bool hasAdvanced = false;

	void setExpanded( bool on )
	{
		expanded = on;
		if ( bodyWidget )
			bodyWidget->setVisible( on );
		if ( chevronBtn )
			chevronBtn->setIcon( wwSceneDisclosureIcon( on, 12, QColor( 223, 226, 230 ) ) );
	}

	void setAdvExpanded( bool on )
	{
		advExpanded = on;
		if ( advWidget )
			advWidget->setVisible( on );
		if ( advToggleBtn ) {
			advToggleBtn->setText( QObject::tr( "Advanced" ) );
			advToggleBtn->setIcon( wwSceneDisclosureIcon( on, 10, QColor( 184, 190, 200 ) ) );
		}
	}

	int addSubHeading( const QString & text )
	{
		auto * lbl = new QLabel( text, bodyWidget );
		lbl->setObjectName( QStringLiteral( "sceneSubHeading" ) );
		const int r = primaryRowCount++;
		primaryGrid->addWidget( lbl, r, 0, 1, 3 );
		const int idx = subHeadings.size();
		subHeadings.append( lbl );
		return idx;
	}

	QLabel * addRow( const QString & name, QWidget * field, bool inAdvanced, int subHeadingIdx = -1 )
	{
		if ( !field )
			return nullptr;
		QWidget * host = inAdvanced ? advWidget : bodyWidget;
		QGridLayout * grid = inAdvanced ? advGrid : primaryGrid;
		if ( auto * cb = qobject_cast<QComboBox *>( field ) ) {
			cb->setSizeAdjustPolicy( QComboBox::AdjustToContents );
			cb->installEventFilter( new SceneClosedComboWheelGuard( cb ) );
		}

		auto * lbl = new QLabel( name, host );
		lbl->setObjectName( QStringLiteral( "sceneRowName" ) );
		lbl->setBuddy( field );
		lbl->setEnabled( field->isEnabled() );
		if ( !field->toolTip().isEmpty() )
			lbl->setToolTip( field->toolTip() );
		field->installEventFilter( new SceneRowEnabledWatch( field, lbl ) );

		const int r = inAdvanced ? advRowCount++ : primaryRowCount++;
		grid->addWidget( lbl, r, 0 );
		grid->addWidget( field, r, 1 );

		if ( inAdvanced && !hasAdvanced ) {
			hasAdvanced = true;
			advToggleBtn->setVisible( true );
		}

		SceneRowEntry entry;
		entry.label = lbl;
		entry.field = field;
		entry.labelText = name;
		entry.subHeadingIdx = subHeadingIdx;
		entry.inAdvanced = inAdvanced;
		entry.gridRow = r;
		rows.append( entry );
		return lbl;
	}

	void addReset( QDoubleSpinBox * field, double def )
	{
		if ( !field )
			return;
		for ( SceneRowEntry & entry : rows ) {
			if ( entry.field != field )
				continue;
			QWidget * host = entry.inAdvanced ? advWidget : bodyWidget;
			QGridLayout * grid = entry.inAdvanced ? advGrid : primaryGrid;
			auto * btn = new QToolButton( host );
			btn->setObjectName( QStringLiteral( "sceneRowReset" ) );
			btn->setText( QObject::tr( "Reset" ) );
			btn->setToolTip( QObject::tr( "Back to the default (%1)" ).arg( field->textFromValue( def ) + field->suffix() ) );
			grid->addWidget( btn, entry.gridRow, 2 );
			auto follow = [btn, field, def]() {
				btn->setEnabled( field->isEnabled()
					&& std::fabs( field->value() - def ) > 0.5 * std::pow( 10.0, -field->decimals() ) );
			};
			QObject::connect( field, qOverload<double>( &QDoubleSpinBox::valueChanged ), btn,
				[follow]( double ) { follow(); } );
			QObject::connect( btn, &QToolButton::clicked, field, [field, def]() {
				std::fprintf( stderr, "scene window: reset '%s': %s -> its default %s\n", qPrintable( field->objectName() ),
					qPrintable( field->text() ), qPrintable( field->textFromValue( def ) + field->suffix() ) );
				field->setValue( def );
			} );
			field->installEventFilter( new SceneResetEnabledWatch( btn, follow ) );
			follow();
			entry.resetBtn = btn;
			break;
		}
	}
};

std::shared_ptr<SceneCard> makeSceneCard( QWidget * parentBody, QVBoxLayout * bodyLayout,
	const QString & title, const QString & subtitle, QCheckBox * masterCheck, bool startExpanded )
{
	auto card = std::make_shared<SceneCard>();
	card->title = title;
	card->subtitle = subtitle;
	card->masterBox = masterCheck;

	card->frame = new QFrame( parentBody );
	card->frame->setObjectName( QStringLiteral( "sceneCard" ) );
	card->frame->setFrameShape( QFrame::NoFrame );

	auto * outer = new QVBoxLayout( card->frame );
	outer->setContentsMargins( 0, 0, 0, 0 );
	outer->setSpacing( 0 );

	// Header bar
	auto * hdr = new QWidget( card->frame );
	auto * hdrLay = new QHBoxLayout( hdr );
	hdrLay->setContentsMargins( 8, 6, 8, 6 );
	hdrLay->setSpacing( 6 );

	if ( masterCheck ) {
		masterCheck->setParent( hdr );
		masterCheck->setText( QString() );
		hdrLay->addWidget( masterCheck, 0, Qt::AlignVCenter );
	}

	card->chevronBtn = new QToolButton( hdr );
	card->chevronBtn->setObjectName( QStringLiteral( "sceneCardChevron" ) );
	card->chevronBtn->setAutoRaise( false );
	card->chevronBtn->setFixedSize( 22, 22 );
	card->chevronBtn->setIconSize( QSize( 12, 12 ) );
	card->chevronBtn->setCursor( Qt::PointingHandCursor );
	card->chevronBtn->setToolTip( QObject::tr( "Expand or collapse %1" ).arg( title ) );
	hdrLay->addWidget( card->chevronBtn, 0, Qt::AlignVCenter );

	auto * titleBox = new QWidget( hdr );
	titleBox->setCursor( Qt::PointingHandCursor );
	auto * titleLay = new QVBoxLayout( titleBox );
	titleLay->setContentsMargins( 0, 0, 0, 0 );
	titleLay->setSpacing( 1 );

	auto * lblTitle = new QLabel( title, titleBox );
	lblTitle->setObjectName( QStringLiteral( "sceneCardTitle" ) );
	titleLay->addWidget( lblTitle );

	if ( !subtitle.isEmpty() ) {
		auto * lblSub = new QLabel( subtitle, titleBox );
		lblSub->setObjectName( QStringLiteral( "sceneCardSub" ) );
		lblSub->setWordWrap( true );
		titleLay->addWidget( lblSub );
	}
	hdrLay->addWidget( titleBox, 1 );
	outer->addWidget( hdr );

	// Collapsible body
	card->bodyWidget = new QWidget( card->frame );
	auto * bodyLay = new QVBoxLayout( card->bodyWidget );
	bodyLay->setContentsMargins( 8, 0, 8, 8 );
	bodyLay->setSpacing( 6 );

	auto * sep = new QFrame( card->bodyWidget );
	sep->setObjectName( QStringLiteral( "sceneCardSep" ) );
	sep->setFrameShape( QFrame::HLine );
	bodyLay->addWidget( sep );

	card->primaryGrid = new QGridLayout();
	card->primaryGrid->setContentsMargins( 0, 2, 0, 0 );
	card->primaryGrid->setHorizontalSpacing( 8 );
	card->primaryGrid->setVerticalSpacing( 5 );
	card->primaryGrid->setColumnMinimumWidth( 0, kCardLabelColWidth );
	card->primaryGrid->setColumnStretch( 1, 1 );
	bodyLay->addLayout( card->primaryGrid );

	card->advToggleBtn = new QToolButton( card->bodyWidget );
	card->advToggleBtn->setObjectName( QStringLiteral( "sceneAdvToggle" ) );
	card->advToggleBtn->setAutoRaise( false );
	card->advToggleBtn->setToolButtonStyle( Qt::ToolButtonTextBesideIcon );
	card->advToggleBtn->setIconSize( QSize( 10, 10 ) );
	card->advToggleBtn->setCursor( Qt::PointingHandCursor );
	card->advToggleBtn->setVisible( false );
	bodyLay->addWidget( card->advToggleBtn, 0, Qt::AlignLeft );

	card->advWidget = new QWidget( card->bodyWidget );
	card->advGrid = new QGridLayout( card->advWidget );
	card->advGrid->setContentsMargins( 0, 0, 0, 0 );
	card->advGrid->setHorizontalSpacing( 8 );
	card->advGrid->setVerticalSpacing( 5 );
	card->advGrid->setColumnMinimumWidth( 0, kCardLabelColWidth );
	card->advGrid->setColumnStretch( 1, 1 );
	bodyLay->addWidget( card->advWidget );

	outer->addWidget( card->bodyWidget );
	bodyLayout->addWidget( card->frame );

	card->setExpanded( startExpanded );
	card->savedExpanded = startExpanded;
	card->setAdvExpanded( false );
	card->savedAdvExpanded = false;

	auto toggleCard = [card]() {
		card->setExpanded( !card->expanded );
	};
	QObject::connect( card->chevronBtn, &QToolButton::clicked, card->frame, toggleCard );
	titleBox->installEventFilter( new SceneHeaderClickWatch( titleBox, toggleCard ) );

	QObject::connect( card->advToggleBtn, &QToolButton::clicked, card->frame, [card]() {
		card->setAdvExpanded( !card->advExpanded );
	} );

	return card;
}

}	// namespace

const char * SceneWindow::geometryKey()
{
	return "Settings/Scene Window/Geometry";
}

SceneWindow::SceneWindow( QWidget * mainWindow, std::function<void()> repaint, std::function<void( bool )> visibility, bool embedded )
	: QWidget( mainWindow, embedded ? Qt::WindowFlags{} : Qt::Tool ), m_repaint( std::move( repaint ) ), m_visibility( std::move( visibility ) ), m_embedded( embedded )
{
	setObjectName( QStringLiteral( "SceneWindow" ) );
	setWindowTitle( tr( "Scene" ) );
	setAttribute( Qt::WA_DeleteOnClose, false );
	if ( !m_embedded ) {
		// the headless backstop keeps a remembered geometry off the primary screen
		// (NifSkope::wwPlaceHeadlessWindow)
		setProperty( "wwOwnGeometry", true );
	} else {
		setFixedSize( 430, 600 );
	}

	setStyleSheet( QStringLiteral(
		"QFrame#sceneCard { background-color: #25272b; border: 1px solid #3a3d45; border-radius: 5px; }"
		"QFrame#sceneCardSep { background-color: #33363e; border: none; max-height: 1px; min-height: 1px; }"
		"QLabel#sceneCardTitle { font-weight: 600; color: #e6e8ec; background: transparent; border: none; }"
		"QLabel#sceneCardSub { font-size: 11px; color: #9aa0aa; background: transparent; border: none; }"
		"QLabel#sceneSubHeading { font-weight: 600; font-size: 11px; color: #9aa0aa; padding-top: 6px; background: transparent; }"
		"QToolButton#sceneCardChevron { background-color: #2d3036; border: 1px solid #454a52; border-radius: 4px; padding: 0px; min-width: 20px; max-width: 20px; min-height: 20px; max-height: 20px; }"
		"QToolButton#sceneCardChevron:hover { background-color: #3d424b; border-color: #6b7280; }"
		"QToolButton#sceneCardChevron:pressed { background-color: #4772b3; border-color: #5a8bc0; }"
		"QToolButton#sceneAdvToggle { background-color: #2d3036; border: 1px solid #454a52; border-radius: 4px; color: #c4cad4; font-size: 11px; font-weight: 600; padding: 2px 8px 2px 6px; }"
		"QToolButton#sceneAdvToggle:hover { background-color: #3d424b; border-color: #6b7280; color: #f0f2f5; }"
		"QToolButton#sceneAdvToggle:pressed { background-color: #4772b3; border-color: #5a8bc0; color: #ffffff; }"
		"QLineEdit#sceneSearch { background-color: #1e2024; border: 1px solid #3a3d45; border-radius: 4px; padding: 4px 8px; color: #e6e8ec; }"
		"QLineEdit#sceneSearch:focus { border-color: #5b8def; }"
	) );

	auto * page = new QVBoxLayout( this );
	page->setContentsMargins( 6, 6, 6, 6 );
	page->setSpacing( 6 );

	// Top Search Bar pinned above the scroll area
	searchBox = new QLineEdit( this );
	searchBox->setObjectName( QStringLiteral( "sceneSearch" ) );
	searchBox->setPlaceholderText( tr( "Search scene settings..." ) );
	searchBox->setClearButtonEnabled( true );
	page->addWidget( searchBox, 0 );

	// Scroll area ("SceneRows") holding tree ("SceneRowsBody") with PBRM-Editor-style feature cards
	auto * area = new QScrollArea( this );
	area->setObjectName( QStringLiteral( "SceneRows" ) );
	area->setWidgetResizable( true );
	area->setHorizontalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	area->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
	area->setFrameShape( QFrame::NoFrame );
	tree = new QWidget( area );
	tree->setObjectName( QStringLiteral( "SceneRowsBody" ) );
	auto * cardsLay = new QVBoxLayout( tree );
	cardsLay->setContentsMargins( 0, 0, 6, 4 );
	cardsLay->setSpacing( 6 );
	area->setWidget( tree );
	page->addWidget( area, 1 );

	auto cards = std::make_shared<QVector<std::shared_ptr<SceneCard>>>();
	auto addCard = [&]( const QString & title, const QString & subtitle, QCheckBox * master, bool startExpanded ) {
		auto c = makeSceneCard( tree, cardsLay, title, subtitle, master, startExpanded );
		cards->append( c );
		return c;
	};

	auto pushGlProp = [mainWindow]( const char * prop, const QVariant & val, const QString & settingsKey = QString() ) {
		if ( !settingsKey.isEmpty() )
			QSettings().setValue( settingsKey, val );
		QObject * glObj = nullptr;
		if ( mainWindow ) {
			glObj = mainWindow->property( "wwGlViewObj" ).value<QObject *>();
			if ( !glObj )
				glObj = mainWindow->findChild<QObject *>( QStringLiteral( "OGL1" ) );
		}
		if ( glObj )
			glObj->setProperty( prop, val );
	};

	auto makeCheck = [&]( QCheckBox *& box, const char * name, bool checked ) {
		box = new QCheckBox( tree );
		box->setObjectName( QLatin1StringView( name ) );
		box->setChecked( checked );
	};

	auto makeTierCombo = [&]( QComboBox *& box, const char * name, int tier ) {
		box = new QComboBox( tree );
		box->setObjectName( QLatin1StringView( name ) );
		box->addItems( { tr( "Off" ), tr( "Low" ), tr( "Medium" ), tr( "High" ), tr( "Ultra" ) } );
		box->setCurrentIndex( std::clamp( tier, 0, 4 ) );
		wwMatchFieldStyle( box );
	};

	const QSettings settings;

	/* ---- 1. Scene (expanded; Exposure & Tonemapper live in the Shading popover) ---- */
	auto cardScene = addCard( tr( "Scene" ),
		tr( "Lighting mode, physical units, and diagnostics" ), nullptr, true );

	modeBox = new QComboBox( tree );
	modeBox->setObjectName( QStringLiteral( "sceneMode" ) );
	modeBox->addItems( { tr( "Legacy" ), tr( "Studio" ), tr( "Lookdev" ) } );
	modeBox->setCurrentIndex( std::clamp( wwSceneMode(), 0, 2 ) );
	wwMatchFieldStyle( modeBox );
	cardScene->addRow( tr( "Lighting" ), modeBox, false );

	physUnitsBox = new QComboBox( tree );
	physUnitsBox->setObjectName( QStringLiteral( "physicalLightUnits" ) );
	physUnitsBox->addItems( { tr( "Off" ), tr( "On" ) } );
	physUnitsBox->setCurrentIndex( std::clamp( wwPhysMaster(), 0, 1 ) );
	physUnitsBox->setToolTip( tr( "Off is the game's own lighting. On lights the scene in real units: lamps, sun, sky, glowing surfaces and the camera's exposure." ) );
	wwMatchFieldStyle( physUnitsBox );
	cardScene->addRow( tr( "Physical Light Units" ), physUnitsBox, true );

	gameLightsBox = new QDoubleSpinBox( tree );
	gameLightsBox->setObjectName( QStringLiteral( "gameLightBrightness" ) );
	gameLightsBox->setRange( 0.25, 4.0 );
	gameLightsBox->setSingleStep( 0.05 );
	gameLightsBox->setDecimals( 2 );
	gameLightsBox->setSuffix( QStringLiteral( " x" ) );
	gameLightsBox->setValue( double( wwPhysGameLights() ) );
	wwMakeScrubField( gameLightsBox );
	cardScene->addRow( tr( "Game Light Brightness" ), gameLightsBox, true );
	cardScene->addReset( gameLightsBox, 1.0 );

	makeCheck( groundBox, "lookdevGround", wwLookdevGround() );
	cardScene->addRow( tr( "Ground Plane" ), groundBox, true );

	makeCheck( routeViewBox, "sceneRouteView", pbrmRouteView() );
	cardScene->addRow( tr( "PBR Route View" ), routeViewBox, true );

	makeCheck( frameTimersBox, "frameTimers", PassTime::on() );
	cardScene->addRow( tr( "Frame Timers" ), frameTimersBox, true );

	/* ---- 2. Weather & Time (expanded) ---- */
	auto cardWeather = addCard( tr( "Weather & Time" ),
		tr( "Active weather record, time of day, and plugin source" ), nullptr, true );

	weatherBox = new QComboBox( tree );
	weatherBox->setObjectName( QStringLiteral( "lookdevWeather" ) );
	wwMatchFieldStyle( weatherBox );
	cardWeather->addRow( tr( "Weather" ), weatherBox, false );

	hourBox = new QDoubleSpinBox( tree );
	hourBox->setObjectName( QStringLiteral( "lookdevHour" ) );
	hourBox->setRange( 0.0, 23.99 );
	hourBox->setSingleStep( 0.25 );
	hourBox->setDecimals( 2 );
	hourBox->setValue( wwLookdevHour() );
	wwMakeScrubField( hourBox );
	cardWeather->addRow( tr( "Hour" ), hourBox, false );

	pluginBox = new QComboBox( tree );
	pluginBox->setObjectName( QStringLiteral( "lookdevPlugin" ) );
	wwMatchFieldStyle( pluginBox );
	cardWeather->addRow( tr( "Plugin" ), pluginBox, true );

	gameDayBox = new QDoubleSpinBox( tree );
	gameDayBox->setObjectName( QStringLiteral( "lookdevGameDay" ) );
	gameDayBox->setRange( 0.0, 100000.0 );
	gameDayBox->setSingleStep( 1.0 );
	gameDayBox->setDecimals( 0 );
	gameDayBox->setValue( wwLookdevGameDay() );
	wwMakeScrubField( gameDayBox );
	cardWeather->addRow( tr( "Game Day" ), gameDayBox, true );
	cardWeather->addReset( gameDayBox, 0.0 );

	statusLabel = wwSceneElideLabel( tree );
	statusLabel->setObjectName( QStringLiteral( "lookdevStatus" ) );
	cardWeather->addRow( tr( "Status" ), statusLabel, true );

	/* ---- 3. Physical Sky (Sun & Moon) (master = skyBox, expanded) ---- */
	const bool initPhysSky = wwLookdevSky() || settings.value( QStringLiteral( "GLView/Shading/PhysicalSky" ), false ).toBool();
	makeCheck( skyBox, "lookdevSky", initPhysSky );
	auto cardSky = addCard( tr( "Physical Sky (Sun & Moon)" ),
		tr( "Physically based atmosphere, sun, moon, and stars" ), skyBox, true );

	makeTierCombo( physicalSkyBox, "physicalSky", wwAtmoTier() );
	cardSky->addRow( tr( "Quality" ), physicalSkyBox, false );

	aerialPerspectiveBox = new QComboBox( tree );
	aerialPerspectiveBox->setObjectName( QStringLiteral( "aerialPerspective" ) );
	aerialPerspectiveBox->addItems( { tr( "Off" ), tr( "On" ) } );
	aerialPerspectiveBox->setCurrentIndex( std::clamp( wwAtmoAp(), 0, 1 ) );
	wwMatchFieldStyle( aerialPerspectiveBox );
	cardSky->addRow( tr( "Aerial Perspective" ), aerialPerspectiveBox, true );

	sunlightFromSkyBox = new QComboBox( tree );
	sunlightFromSkyBox->setObjectName( QStringLiteral( "sunlightFromSky" ) );
	sunlightFromSkyBox->addItems( { tr( "Off" ), tr( "Tint" ), tr( "Full" ) } );
	sunlightFromSkyBox->setCurrentIndex( std::clamp( wwAtmoSun(), 0, 2 ) );
	wwMatchFieldStyle( sunlightFromSkyBox );
	cardSky->addRow( tr( "Sunlight From Sky" ), sunlightFromSkyBox, true );

	skyColorBox = new QComboBox( tree );
	skyColorBox->setObjectName( QStringLiteral( "skyColor" ) );
	skyColorBox->addItems( { tr( "Physical" ), tr( "Weather Tint" ) } );
	skyColorBox->setCurrentIndex( std::clamp( wwAtmoTint(), 0, 1 ) );
	wwMatchFieldStyle( skyColorBox );
	cardSky->addRow( tr( "Sky Color" ), skyColorBox, true );

	giSkyFromPhysicalBox = new QComboBox( tree );
	giSkyFromPhysicalBox->setObjectName( QStringLiteral( "giSkyFromPhysicalSky" ) );
	giSkyFromPhysicalBox->addItems( { tr( "Off" ), tr( "On" ) } );
	giSkyFromPhysicalBox->setCurrentIndex( std::clamp( wwAtmoGi(), 0, 1 ) );
	wwMatchFieldStyle( giSkyFromPhysicalBox );
	cardSky->addRow( tr( "GI Sky From Physical Sky" ), giSkyFromPhysicalBox, true );

	makeCheck( sunBox, "lookdevSun", wwLookdevSun() );
	cardSky->addRow( tr( "Sun" ), sunBox, true );

	sunPathBox = new QComboBox( tree );
	sunPathBox->setObjectName( QStringLiteral( "sunPath" ) );
	sunPathBox->addItems( { tr( "Engine" ), tr( "Real" ) } );
	sunPathBox->setCurrentIndex( std::clamp( wwSunPathMode(), 0, 1 ) );
	wwMatchFieldStyle( sunPathBox );
	cardSky->addRow( tr( "Sun Path" ), sunPathBox, true );

	makeCheck( moonBox, "lookdevMoon", wwLookdevMoon() );
	cardSky->addRow( tr( "Moon" ), moonBox, true );

	moonPhaseStarsBox = new QComboBox( tree );
	moonPhaseStarsBox->setObjectName( QStringLiteral( "moonPhaseStars" ) );
	moonPhaseStarsBox->addItems( { tr( "Off" ), tr( "On" ) } );
	moonPhaseStarsBox->setCurrentIndex( std::clamp( wwAtmoNight(), 0, 1 ) );
	wwMatchFieldStyle( moonPhaseStarsBox );
	cardSky->addRow( tr( "Moon Phase and Stars" ), moonPhaseStarsBox, true );

	bodySizeBox = new QComboBox( tree );
	bodySizeBox->setObjectName( QStringLiteral( "sunMoonSize" ) );
	bodySizeBox->addItems( { tr( "Physical" ), tr( "Medium" ), tr( "Game" ), tr( "Large" ) } );
	bodySizeBox->setCurrentIndex( std::clamp( wwAtmoBodySize(), 0, 3 ) );
	bodySizeBox->setToolTip( tr( "The drawn size of the sun and the moon. Physical is the real size in the sky, Medium draws the moon 4 degrees across, Game is the game's own, Large is half again bigger. The light does not change." ) );
	wwMatchFieldStyle( bodySizeBox );
	cardSky->addRow( tr( "Sun and Moon Size" ), bodySizeBox, true );

	exposureFromSkyBox = new QComboBox( tree );
	exposureFromSkyBox->setObjectName( QStringLiteral( "exposureFromSky" ) );
	exposureFromSkyBox->addItems( { tr( "Off" ), tr( "On" ) } );
	exposureFromSkyBox->setCurrentIndex( std::clamp( wwAtmoExpo(), 0, 1 ) );
	wwMatchFieldStyle( exposureFromSkyBox );
	cardSky->addRow( tr( "Exposure From Sky" ), exposureFromSkyBox, true );

	/* ---- 4. Volumetric Clouds (master = cloudsBox, collapsed) ---- */
	const bool initClouds = wwLookdevClouds() || settings.value( QStringLiteral( "GLView/Shading/VolClouds" ), false ).toBool();
	makeCheck( cloudsBox, "lookdevClouds", initClouds );
	auto cardClouds = addCard( tr( "Volumetric Clouds" ),
		tr( "Raymarched volumetric cloud layers and cloud shadows" ), cloudsBox, false );

	makeTierCombo( volumeCloudsBox, "volumeClouds", wwCloudVolTier() );
	cardClouds->addRow( tr( "Quality" ), volumeCloudsBox, false );

	makeTierCombo( cloudMapBox, "cloudMap", wwCloudMapTier() );
	cardClouds->addRow( tr( "Cloud Map" ), cloudMapBox, true );

	cloudVarietyBox = new QComboBox( tree );
	cloudVarietyBox->setObjectName( QStringLiteral( "cloudVariety" ) );
	cloudVarietyBox->addItems( { tr( "Off" ), tr( "On" ) } );
	cloudVarietyBox->setCurrentIndex( std::clamp( wwCloudVolVariety(), 0, 1 ) );
	wwMatchFieldStyle( cloudVarietyBox );
	cardClouds->addRow( tr( "Cloud Variety" ), cloudVarietyBox, true );

	cloudShadowsBox = new QComboBox( tree );
	cloudShadowsBox->setObjectName( QStringLiteral( "cloudShadows" ) );
	cloudShadowsBox->addItems( { tr( "Follows Clouds" ), tr( "Low" ), tr( "Medium" ), tr( "High" ), tr( "Ultra" ) } );
	cloudShadowsBox->setCurrentIndex( std::clamp( wwCloudShadowChoice(), 0, 4 ) );
	wwMatchFieldStyle( cloudShadowsBox );
	cardClouds->addRow( tr( "Cloud Shadows" ), cloudShadowsBox, true );

	makeTierCombo( flyThroughCloudsBox, "flyThroughClouds", wwCloudFlyTier() );
	cardClouds->addRow( tr( "Fly-through Clouds" ), flyThroughCloudsBox, true );

	/* ---- 5. Shadows (master = shadowsBox, collapsed) ---- */
	const bool initShadows = wwLookdevShadows() || settings.value( QStringLiteral( "GLView/Shading/CascadedShadows" ), true ).toBool();
	makeCheck( shadowsBox, "lookdevShadows", initShadows );
	auto cardShadows = addCard( tr( "Shadows" ),
		tr( "Cascaded sun shadows, screen-space contact, and terrain" ), shadowsBox, false );

	makeTierCombo( cascadeQualityBox, "cascadeQuality", wwShadowCascadeTier() );
	cardShadows->addRow( tr( "Cascade Quality" ), cascadeQualityBox, false );

	makeTierCombo( contactShadowsBox, "contactShadows", wwShadowContactTier() );
	cardShadows->addRow( tr( "Screen-Space Shadows" ), contactShadowsBox, false );

	makeTierCombo( terrainShadowsBox, "terrainShadows", wwShadowTerrainTier() );
	cardShadows->addRow( tr( "Terrain Shadows" ), terrainShadowsBox, true );

	shadowDistanceBox = new QDoubleSpinBox( tree );
	shadowDistanceBox->setObjectName( QStringLiteral( "shadowDistance" ) );
	shadowDistanceBox->setRange( 2000.0, 24000.0 );
	shadowDistanceBox->setSingleStep( 500.0 );
	shadowDistanceBox->setDecimals( 0 );
	shadowDistanceBox->setValue( wwShadowDistance() );
	wwMakeScrubField( shadowDistanceBox );
	cardShadows->addRow( tr( "Shadow Distance" ), shadowDistanceBox, true );
	cardShadows->addReset( shadowDistanceBox, 14000.0 );

	makeCheck( shadowParBox, "shadowPar", wwShadowParMask() != 0 );
	cardShadows->addRow( tr( "Fusion Shaders Shadow Rules" ), shadowParBox, true );

	/* ---- 6. Ambient Occlusion (master = aoBox, collapsed) ---- */
	const int initAoMethod = std::clamp( settings.value( QStringLiteral( "GLView/Shading/AoMethod" ), 0 ).toInt(), 0, 5 );
	makeCheck( aoBox, "cellAo", wwCellAoOn() || initAoMethod > 0 );
	aoBox->setEnabled( !wwCellAoPinned() );
	auto cardAo = addCard( tr( "Ambient Occlusion" ),
		tr( "Screen-space contact darkening and crevice occlusion" ), aoBox, false );

	aoMethodBox = new QComboBox( tree );
	aoMethodBox->setObjectName( QStringLiteral( "aoMethod" ) );
	aoMethodBox->addItems( { tr( "Off" ), tr( "GTAO" ), tr( "GTAO-VB" ), tr( "XeGTAO" ), tr( "XeGTAO-VB" ), tr( "HBAO+" ) } );
	aoMethodBox->setCurrentIndex( initAoMethod );
	wwMatchFieldStyle( aoMethodBox );
	cardAo->addRow( tr( "AO Method" ), aoMethodBox, false );

	/* ---- 7. Global Illumination (master = giMasterBox, collapsed) ---- */
	const bool initSsgi = wwCellSsgiOn() || settings.value( QStringLiteral( "GLView/Shading/Ssgi" ), false ).toBool();
	const bool initRtxgi = settings.value( QStringLiteral( "GLView/Shading/Rtxgi" ), false ).toBool();
	auto * giMasterBox = new QCheckBox( tree );
	giMasterBox->setObjectName( QStringLiteral( "giMaster" ) );
	giMasterBox->setChecked( initSsgi || initRtxgi );
	auto cardGi = addCard( tr( "Global Illumination" ),
		tr( "Indirect bounce lighting via SSGI and ray-traced RTXGI" ), giMasterBox, false );

	makeCheck( ssgiBox, "cellSsgi", initSsgi );
	cardGi->addRow( tr( "SSGI" ), ssgiBox, false );

	makeCheck( rtxgiBox, "cellRtxgi", initRtxgi );
	cardGi->addRow( tr( "RTXGI" ), rtxgiBox, false );

	/* ---- 8. Volumetric Fog & Air (master = volAirBox, collapsed) ---- */
	const bool initVolFog = wwVolAirOn() || settings.value( QStringLiteral( "GLView/Shading/VolFog" ), false ).toBool();
	makeCheck( volAirBox, "volAir", initVolFog );
	auto cardFog = addCard( tr( "Volumetric Fog & Air" ),
		tr( "Froxel volumetric fog, far air, and lit particles" ), volAirBox, false );

	makeTierCombo( farAirBox, "farAir", wwVolAirFarTier() );
	cardFog->addRow( tr( "Far Air Quality" ), farAirBox, false );

	makeCheck( fogBox, "lookdevFog", wwLookdevFog() );
	cardFog->addRow( tr( "Vanilla Weather Fog" ), fogBox, true );

	makeCheck( volPartBox, "volPart", wwVolPartOn() );
	cardFog->addRow( tr( "Volumetric Particles" ), volPartBox, true );

	makeCheck( fogDriftBox, "fogDrift", wwVolAirDriftOn() );
	cardFog->addRow( tr( "Fog Drift" ), fogDriftBox, true );

	makeCheck( fxParityBox, "fxParity", wwFxParityOn() );
	cardFog->addRow( tr( "Particle Game Rules" ), fxParityBox, true );

	/* ---- 9. Bloom & Glare (master = bloomEnableBox, collapsed) ---- */
	const bool initBloomGlare = settings.value( QStringLiteral( "GLView/Shading/BloomGlare" ), false ).toBool();
	makeCheck( bloomEnableBox, "bloomGlare", initBloomGlare );
	auto cardBloom = addCard( tr( "Bloom & Glare" ),
		tr( "Physical glare bloom and post-process glow" ), bloomEnableBox, false );

	bloomBox = new QComboBox( tree );
	bloomBox->setObjectName( QStringLiteral( "cellBloom" ) );
	bloomBox->addItems( { tr( "Vanilla" ), tr( "Fusion Shaders" ) } );
	bloomBox->setCurrentIndex( wwCellBloomSettings().fo4cs ? 1 : 0 );
	wwMatchFieldStyle( bloomBox );
	cardBloom->addRow( tr( "Bloom Mode" ), bloomBox, false );
	bloomBox->setEnabled( !wwCellBloomPinned( "mode" ) );

	/* ---- 10. Temporal Anti-Aliasing (TAA) (master = taaBox, collapsed) ---- */
	const bool initTaa = wwGameTaaRowOn() || settings.value( QStringLiteral( "GLView/Shading/Taa" ), false ).toBool();
	makeCheck( taaBox, "gameTaa", initTaa );
	auto cardTaa = addCard( tr( "Temporal Anti-Aliasing (TAA)" ),
		tr( "Temporal edge smoothing and jitter stabilization" ), taaBox, false );

	makeTierCombo( modernTaaBox, "modernTaa", wwTaa2Tier() );
	cardTaa->addRow( tr( "Improved TAA Quality" ), modernTaaBox, false );

	/* ---- 11. Weather Overrides (collapsed) ---- */
	auto cardWx = addCard( tr( "Weather Overrides" ),
		tr( "Live per-parameter weather and fog overrides (WW_WX_*)" ), nullptr, false );
	int curWxSubHeading = -1;
	wwSceneAddWeatherOverrides(
		[&]( const QString & headingText ) {
			curWxSubHeading = cardWx->addSubHeading( headingText );
		},
		[&]( const QString & rowName, QWidget * field ) {
			cardWx->addRow( rowName, field, false, curWxSubHeading );
		},
		tree );

	cardsLay->addStretch( 1 );

	/* ---- Live search filter ---- */
	auto searchActive = std::make_shared<bool>( false );
	connect( searchBox, &QLineEdit::textChanged, this, [cards, searchActive]( const QString & raw ) {
		const QString q = raw.trimmed();
		if ( q.isEmpty() ) {
			if ( *searchActive ) {
				for ( const auto & card : *cards ) {
					card->frame->setVisible( true );
					for ( QLabel * sh : card->subHeadings )
						sh->setVisible( true );
					for ( const SceneRowEntry & row : card->rows ) {
						if ( row.label ) row.label->setVisible( true );
						if ( row.field ) row.field->setVisible( true );
						if ( row.resetBtn ) row.resetBtn->setVisible( true );
					}
					card->setExpanded( card->savedExpanded );
					if ( card->hasAdvanced )
						card->setAdvExpanded( card->savedAdvExpanded );
				}
				*searchActive = false;
			}
			return;
		}

		if ( !*searchActive ) {
			for ( const auto & card : *cards ) {
				card->savedExpanded = card->expanded;
				card->savedAdvExpanded = card->advExpanded;
			}
			*searchActive = true;
		}

		for ( const auto & card : *cards ) {
			const bool cardMatches = card->title.contains( q, Qt::CaseInsensitive )
				|| card->subtitle.contains( q, Qt::CaseInsensitive );

			if ( cardMatches ) {
				card->frame->setVisible( true );
				card->setExpanded( true );
				bool anyAdvRowHit = false;
				for ( QLabel * sh : card->subHeadings )
					sh->setVisible( true );
				for ( const SceneRowEntry & row : card->rows ) {
					if ( row.label ) row.label->setVisible( true );
					if ( row.field ) row.field->setVisible( true );
					if ( row.resetBtn ) row.resetBtn->setVisible( true );
					if ( row.inAdvanced && ( row.labelText.contains( q, Qt::CaseInsensitive )
						|| ( row.field && row.field->toolTip().contains( q, Qt::CaseInsensitive ) ) ) )
						anyAdvRowHit = true;
				}
				if ( card->hasAdvanced )
					card->setAdvExpanded( anyAdvRowHit || card->savedAdvExpanded );
				continue;
			}

			QVector<bool> subHit( card->subHeadings.size(), false );
			QVector<bool> subTextMatch( card->subHeadings.size(), false );
			for ( int s = 0; s < card->subHeadings.size(); ++s ) {
				if ( card->subHeadings[s]->text().contains( q, Qt::CaseInsensitive ) ) {
					subTextMatch[s] = true;
					subHit[s] = true;
				}
			}

			bool anyPrimaryHit = false;
			bool anyAdvHit = false;
			for ( const SceneRowEntry & row : card->rows ) {
				const bool subMatched = row.subHeadingIdx >= 0 && row.subHeadingIdx < subTextMatch.size()
					&& subTextMatch[row.subHeadingIdx];
				const bool hit = subMatched
					|| row.labelText.contains( q, Qt::CaseInsensitive )
					|| ( row.field && row.field->toolTip().contains( q, Qt::CaseInsensitive ) )
					|| ( row.label && row.label->toolTip().contains( q, Qt::CaseInsensitive ) );
				if ( row.label ) row.label->setVisible( hit );
				if ( row.field ) row.field->setVisible( hit );
				if ( row.resetBtn ) row.resetBtn->setVisible( hit );
				if ( hit ) {
					if ( row.inAdvanced )
						anyAdvHit = true;
					else
						anyPrimaryHit = true;
					if ( row.subHeadingIdx >= 0 && row.subHeadingIdx < subHit.size() )
						subHit[row.subHeadingIdx] = true;
				}
			}
			for ( int s = 0; s < card->subHeadings.size(); ++s )
				card->subHeadings[s]->setVisible( subHit[s] );

			const bool showCard = anyPrimaryHit || anyAdvHit;
			card->frame->setVisible( showCard );
			if ( showCard ) {
				card->setExpanded( true );
				if ( card->hasAdvanced )
					card->setAdvExpanded( anyAdvHit );
			}
		}
	} );

	/* ---- live: every enabled row applies on change ----
	 * red "nolive": the rows change but never reach the state, which the
	 * harness's live-effect check must refuse. */
	const bool live = !wwR2aRed( "nolive" );
	connect( modeBox, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live]( int i ) {
		if ( live )
			wwSetSceneMode( i == 2 ? WwSceneLookdev : i == 1 ? WwSceneStudio : WwSceneLegacy );
		syncEnabled();
		if ( i == 2 )
			refreshLookdev();
		if ( m_repaint )
			m_repaint();
	} );
	connect( physUnitsBox, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live]( int i ) {
		if ( live )
			wwPhysSetMaster( i );
		syncEnabled();
		if ( m_repaint )
			m_repaint();
	} );
	connect( gameLightsBox, qOverload<double>( &QDoubleSpinBox::valueChanged ), this, [this, live]( double v ) {
		if ( live )
			wwPhysSetGameLights( v );
		if ( m_repaint )
			m_repaint();
	} );
	connect( routeViewBox, &QCheckBox::toggled, this, [this, live]( bool on ) {
		if ( live )
			setPbrmRouteView( on );
		if ( m_repaint )
			m_repaint();
	} );
	connect( pluginBox, qOverload<int>( &QComboBox::activated ), this, [this, live]( int i ) {
		QString path = pluginBox->itemData( i ).toString();
		const bool order = path == QLatin1StringView( "<load order>" );
		if ( order )
			path.clear();
		else if ( path.isEmpty() ) {
			path = QFileDialog::getOpenFileName( this, tr( "Plugin" ), EsmWeather::gameDataDir(),
				QStringLiteral( "Plugins (*.esm *.esp *.esl)" ) );
			if ( path.isEmpty() ) {
				refreshPlugins();
				return;
			}
		}
		if ( live )
			wwLookdevSetPlugin( path );
		refreshPlugins();
		refreshLookdev();
		if ( m_repaint )
			m_repaint();
	} );
	connect( weatherBox, qOverload<int>( &QComboBox::activated ), this, [this, live]( int i ) {
		if ( live )
			wwLookdevSetWeather( weatherBox->itemData( i ).toString() );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( hourBox, qOverload<double>( &QDoubleSpinBox::valueChanged ), this, [this, live]( double h ) {
		if ( live )
			wwLookdevSetHour( h );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( groundBox, &QCheckBox::toggled, this, [this, live]( bool on ) {
		if ( live )
			wwLookdevSetGround( on );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	auto liveToggle = [this, live]( QCheckBox * box, void ( *set )( bool ) ) {
		connect( box, &QCheckBox::toggled, this, [this, live, set]( bool on ) {
			if ( live )
				set( on );
			syncCloudTimer();
			refreshStatus();
			if ( m_repaint )
				m_repaint();
		} );
	};

	// Physical Sky master checkbox
	connect( skyBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live ) {
			wwLookdevSetSky( on );
			pushGlProp( "wwPhysicalSky", on, QStringLiteral( "GLView/Shading/PhysicalSky" ) );
			if ( on && physicalSkyBox && physicalSkyBox->currentIndex() == 0 )
				physicalSkyBox->setCurrentIndex( 3 );
		}
		syncCloudTimer();
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	// Volumetric Clouds master checkbox
	connect( cloudsBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live ) {
			wwLookdevSetClouds( on );
			pushGlProp( "wwVolClouds", on, QStringLiteral( "GLView/Shading/VolClouds" ) );
		}
		syncCloudTimer();
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	liveToggle( sunBox, &wwLookdevSetSun );
	liveToggle( moonBox, &wwLookdevSetMoon );
	liveToggle( fogBox, &wwLookdevSetFog );

	// Volumetric Fog & Air master checkbox
	connect( volAirBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live ) {
			wwVolAirSetOn( on );
			pushGlProp( "wwVolFog", on, QStringLiteral( "GLView/Shading/VolFog" ) );
		}
		syncCloudTimer();
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	liveToggle( volPartBox, &wwVolPartSetOn );
	liveToggle( fxParityBox, &wwFxParitySetOn );
	liveToggle( fogDriftBox, &wwVolAirSetDriftOn );

	// Shadows master checkbox
	connect( shadowsBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live ) {
			wwLookdevSetShadows( on );
			pushGlProp( "wwCascadedShadows", on, QStringLiteral( "GLView/Shading/CascadedShadows" ) );
		}
		syncCloudTimer();
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	// TAA master checkbox
	connect( taaBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live ) {
			wwGameTaaSetOn( on );
			pushGlProp( "wwTaa", on, QStringLiteral( "GLView/Shading/Taa" ) );
		}
		syncCloudTimer();
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	// Global Illumination (SSGI + RTXGI + master)
	connect( ssgiBox, &QCheckBox::toggled, this, [this, live, pushGlProp, giMasterBox]( bool on ) {
		if ( live ) {
			wwCellSsgiSetOn( on );
			pushGlProp( "wwSsgi", on, QStringLiteral( "GLView/Shading/Ssgi" ) );
		}
		{
			const QSignalBlocker b( giMasterBox );
			giMasterBox->setChecked( on || ( rtxgiBox && rtxgiBox->isChecked() ) );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( rtxgiBox, &QCheckBox::toggled, this, [this, live, pushGlProp, giMasterBox]( bool on ) {
		if ( live )
			pushGlProp( "wwRtxgi", on, QStringLiteral( "GLView/Shading/Rtxgi" ) );
		{
			const QSignalBlocker b( giMasterBox );
			giMasterBox->setChecked( on || ( ssgiBox && ssgiBox->isChecked() ) );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( giMasterBox, &QCheckBox::toggled, this, [this]( bool on ) {
		if ( !on ) {
			if ( ssgiBox && ssgiBox->isChecked() )
				ssgiBox->setChecked( false );
			if ( rtxgiBox && rtxgiBox->isChecked() )
				rtxgiBox->setChecked( false );
		} else if ( ssgiBox && rtxgiBox && !ssgiBox->isChecked() && !rtxgiBox->isChecked() ) {
			ssgiBox->setChecked( true );
		}
	} );

	// Ambient Occlusion (master + method combo)
	auto lastAoMethod = std::make_shared<int>( initAoMethod > 0 ? initAoMethod : 1 );
	connect( aoBox, &QCheckBox::toggled, this, [this, live, pushGlProp, lastAoMethod]( bool on ) {
		const int idx = on ? ( aoMethodBox && aoMethodBox->currentIndex() > 0 ? aoMethodBox->currentIndex() : *lastAoMethod ) : 0;
		if ( aoMethodBox ) {
			const QSignalBlocker b( aoMethodBox );
			aoMethodBox->setCurrentIndex( idx );
		}
		if ( live ) {
			wwCellAoSetOn( on );
			pushGlProp( "wwAoMethod", idx, QStringLiteral( "GLView/Shading/AoMethod" ) );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( aoMethodBox, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live, pushGlProp, lastAoMethod]( int idx ) {
		if ( idx > 0 )
			*lastAoMethod = idx;
		if ( aoBox ) {
			const QSignalBlocker b( aoBox );
			aoBox->setChecked( idx > 0 );
		}
		if ( live ) {
			wwCellAoSetOn( idx > 0 );
			pushGlProp( "wwAoMethod", idx, QStringLiteral( "GLView/Shading/AoMethod" ) );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	// Bloom & Glare (master + mode combo)
	connect( bloomEnableBox, &QCheckBox::toggled, this, [this, live, pushGlProp]( bool on ) {
		if ( live )
			pushGlProp( "wwBloomGlare", on, QStringLiteral( "GLView/Shading/BloomGlare" ) );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( bloomBox, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live]( int i ) {
		if ( live ) {
			WwCellBloomSettings s = wwCellBloomSettings();
			s.fo4cs = i == 1;
			wwCellBloomSet( s );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );

	liveToggle( frameTimersBox, &PassTime::setOn );
	auto liveTier = [this, live]( QComboBox * box, void ( *set )( int ) ) {
		connect( box, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live, set]( int i ) {
			if ( live )
				set( i );
			refreshStatus();
			if ( m_repaint )
				m_repaint();
		} );
	};
	liveTier( sunPathBox, &wwSunPathSetMode );
	liveTier( physicalSkyBox, &wwAtmoSetTier );
	liveTier( aerialPerspectiveBox, &wwAtmoSetAp );
	liveTier( sunlightFromSkyBox, &wwAtmoSetSun );
	liveTier( moonPhaseStarsBox, &wwAtmoSetNight );
	liveTier( exposureFromSkyBox, &wwAtmoSetExpo );
	liveTier( skyColorBox, &wwAtmoSetTint );
	liveTier( giSkyFromPhysicalBox, &wwAtmoSetGi );
	liveTier( bodySizeBox, &wwAtmoSetBodySize );
	liveTier( cloudMapBox, &wwCloudMapSetTier );
	liveTier( volumeCloudsBox, &wwCloudVolSetTier );
	liveTier( cloudVarietyBox, &wwCloudVolSetVariety );
	liveTier( cloudShadowsBox, &wwCloudShadowSetTier );
	liveTier( flyThroughCloudsBox, &wwCloudFlySetTier );
	liveTier( modernTaaBox, &wwTaa2SetTier );
	liveTier( cascadeQualityBox, &wwShadowSetCascadeTier );
	connect( contactShadowsBox, qOverload<int>( &QComboBox::currentIndexChanged ), this, [this, live, pushGlProp]( int i ) {
		if ( live ) {
			wwShadowSetContactTier( i );
			pushGlProp( "wwScreenSpaceShadows", i > 0, QStringLiteral( "GLView/Shading/ScreenSpaceShadows" ) );
		}
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	liveTier( terrainShadowsBox, &wwShadowSetTerrainTier );
	liveTier( farAirBox, &wwVolAirSetFarTier );
	connect( shadowParBox, &QCheckBox::toggled, this, [this, live]( bool on ) {
		if ( live )
			wwShadowSetParMask( on ? WwParAll : 0 );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	connect( shadowDistanceBox, qOverload<double>( &QDoubleSpinBox::valueChanged ), this, [this, live]( double d ) {
		if ( live )
			wwShadowSetDistance( d );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	if ( live ) {	// lane OPENCELLFIX2 (notes 22, 26)
		auto shareTick = [this]( QCheckBox * box, const char * topic, bool ( *get )() ) {
			const QString t = QLatin1String( topic );
			connect( box, &QCheckBox::toggled, this, [t]() { wwLiveChanged( t ); } );
			wwLiveWatch( box, t, [box, get]() {
				const QSignalBlocker b( box );
				box->setChecked( get() );
			} );
		};
		auto shareTier = [this]( QComboBox * box, const char * topic, int ( *get )() ) {
			const QString t = QLatin1String( topic );
			connect( box, qOverload<int>( &QComboBox::currentIndexChanged ), this, [t]() { wwLiveChanged( t ); } );
			wwLiveWatch( box, t, [box, get]() {
				const QSignalBlocker b( box );
				box->setCurrentIndex( std::clamp( get(), 0, 4 ) );
			} );
		};
		shareTick( volAirBox, "volAir", &wwVolAirOn );
		shareTier( farAirBox, "farAir", &wwVolAirFarTier );
		shareTick( volPartBox, "volPart", &wwVolPartOn );
		shareTick( fogDriftBox, "fogDrift", &wwVolAirDriftOn );
		shareTick( shadowsBox, "lookdevShadows", &wwLookdevShadows );
		shareTier( cascadeQualityBox, "cascadeQuality", &wwShadowCascadeTier );
		shareTier( contactShadowsBox, "contactShadows", &wwShadowContactTier );
		shareTier( terrainShadowsBox, "terrainShadows", &wwShadowTerrainTier );
		shareTick( shadowParBox, "shadowPar", []() { return wwShadowParMask() != 0; } );
		connect( shadowDistanceBox, qOverload<double>( &QDoubleSpinBox::valueChanged ), this,
			[]() { wwLiveChanged( QStringLiteral( "shadowDistance" ) ); } );
		wwLiveWatch( shadowDistanceBox, QStringLiteral( "shadowDistance" ), [box = shadowDistanceBox]() {
			const QSignalBlocker b( box );
			box->setValue( wwShadowDistance() );
		} );
	}
	connect( gameDayBox, qOverload<double>( &QDoubleSpinBox::valueChanged ), this, [this, live]( double d ) {
		if ( live )
			wwLookdevSetGameDay( d );
		refreshStatus();
		if ( m_repaint )
			m_repaint();
	} );
	m_cloudTimer = new QTimer( this );
	m_cloudTimer->setInterval( 100 );
	connect( m_cloudTimer, &QTimer::timeout, this, [this]() {
		if ( m_repaint )
			m_repaint();
	} );
	// lane WEATHERBLEND5: the Weather box follows a pick it did not make (a teleport's region weather)
	// lane WEATHERBLEND6: and a border the streamed camera crossed; its tooltip names the current region
	QTimer * weatherSync = new QTimer( this );
	weatherSync->setInterval( 250 );
	connect( weatherSync, &QTimer::timeout, this, [this]() {
		if ( !weatherBox || !isVisible() || !wwLookdevActive() || weatherBox->count() == 0 )
			return;
		const QString region = wwLookdevRegion();
		const QString tip = region.isEmpty() ? QString() : tr( "Region: %1" ).arg( region );
		if ( weatherBox->toolTip() != tip )
			weatherBox->setToolTip( tip );
		const QString key = wwLookdevWeatherKey();
		if ( weatherBox->currentData().toString().compare( key, Qt::CaseInsensitive ) == 0 )
			return;
		const int i = weatherBox->findData( key, Qt::UserRole, Qt::MatchFixedString );
		if ( i < 0 || i == weatherBox->currentIndex() )
			return;
		QSignalBlocker b( weatherBox );
		weatherBox->setCurrentIndex( i );
		refreshStatus();
	} );
	weatherSync->start();
	refreshPlugins();
	syncEnabled();
	if ( wwLookdevActive() )
		refreshLookdev();
	else
		refreshStatus();

	m_saveTimer = new QTimer( this );
	m_saveTimer->setSingleShot( true );
	m_saveTimer->setInterval( 300 );
	connect( m_saveTimer, &QTimer::timeout, this, [this]() {
		if ( isVisible() )
			saveGeometryNow();
	} );

	// the stored geometry, before the first show (so it never flashes elsewhere)
	if ( !m_embedded ) {
		const QByteArray g = QSettings().value( QLatin1StringView( geometryKey() ) ).toByteArray();
		if ( !g.isEmpty() && restoreGeometry( g ) )
			m_placed = true;
		else
			resize( 440, 680 );
	}
}

void SceneWindow::syncEnabled()
{
	// Exposure and View Transform act in Studio and Lookdev; greyed only in Legacy.
	// Feature cards remain interactive in Studio and Lookdev so standalone Real-Time
	// graphics (Physical Sky, Clouds, Shadows, AO, GI, Fog, Bloom, TAA) can be toggled freely.
	const int m = modeBox ? modeBox->currentIndex() : 0;
	if ( exposureBox )
		exposureBox->setEnabled( m >= 1 );
	if ( gameLightsBox )
		gameLightsBox->setEnabled( wwPhysOn() && !wwPhysGameLightsPinned() );	// lane PHYSUNITS1: greyed on the red or a pin
	if ( physUnitsBox )	// MODULES1 R6-13: greyed while WW_PHYSUNITS_RED pins it
		physUnitsBox->setEnabled( !wwPhysMasterPinned() );
	if ( viewBox )
		viewBox->setEnabled( m >= 1 );
	syncCloudTimer();
	refreshStatus();
}

void SceneWindow::syncCloudTimer()
{
	if ( !m_cloudTimer )
		return;
	// red WW_CELL_CLOCK_RED=harness: a harness pins the cloud clock (WW_LOOKDEV_CLOUDTIME, else 0 s), nothing animates
	const bool run = modeBox && modeBox->currentIndex() == 2 && wwLookdevClouds() && wwCellClockLive();
	if ( run && !m_cloudTimer->isActive() )
		m_cloudTimer->start();
	else if ( !run && m_cloudTimer->isActive() )
		m_cloudTimer->stop();
}

void SceneWindow::refreshPlugins()
{
	if ( !pluginBox )
		return;
	QSignalBlocker b( pluginBox );
	pluginBox->clear();
	const QString cur = wwLookdevPlugin();
	QStringList all = wwLookdevAvailablePlugins();
	if ( !cur.isEmpty() && !all.contains( cur, Qt::CaseInsensitive ) )
		all.prepend( cur );
	// lane SKYTOP1: the first row reads the weather from the whole load order (the default); a plugin row overrides it
	pluginBox->addItem( tr( "Load order" ), QStringLiteral( "<load order>" ) );
	int at = cur.isEmpty() ? 0 : -1;
	for ( const QString & p : all ) {
		if ( !cur.isEmpty()
			&& QFileInfo( p ).absoluteFilePath().compare( QFileInfo( cur ).absoluteFilePath(), Qt::CaseInsensitive ) == 0 )
			at = pluginBox->count();
		pluginBox->addItem( QFileInfo( p ).fileName(), p );
	}
	pluginBox->addItem( tr( "Browse..." ), QString() );
	pluginBox->setCurrentIndex( std::max( at, 0 ) );
}

void SceneWindow::refreshLookdev()
{
	if ( !weatherBox )
		return;
	QSignalBlocker b( weatherBox );
	weatherBox->clear();
	const QVector<WwWeatherEntry> list = wwLookdevWeathers();
	const QString key = wwLookdevWeatherKey();
	int at = -1;
	for ( const WwWeatherEntry & e : list ) {
		const QString id = QString( "%1" ).arg( e.formID, 8, 16, QChar( '0' ) ).toUpper();
		if ( e.edid.compare( key, Qt::CaseInsensitive ) == 0 || id.compare( key, Qt::CaseInsensitive ) == 0
			|| key.endsWith( QStringLiteral( "[" ) + id + QStringLiteral( "]" ), Qt::CaseInsensitive ) )
			at = weatherBox->count();
		weatherBox->addItem( QStringLiteral( "%1 [%2]" ).arg( e.edid, id ), e.edid.isEmpty() ? id : e.edid );
	}
	if ( at >= 0 )
		weatherBox->setCurrentIndex( at );
	refreshStatus();
}

void SceneWindow::refreshStatus()
{
	if ( !statusLabel )
		return;
	wwSceneElideSet( statusLabel, wwLookdevActive() ? wwLookdevSummary() : tr( "Lookdev off" ) );
}

void SceneWindow::saveGeometryNow()
{
	if ( m_embedded || wwR2aRed( "nosave" ) )
		return;
	QSettings().setValue( QLatin1StringView( geometryKey() ), saveGeometry() );
}

void SceneWindow::showEvent( QShowEvent * e )
{
	if ( !m_embedded ) {
		const QSize want = wwSceneWantedSize( tree, this );	// lane MODULES1 item 4: never too small for its rows
		if ( want.isValid() && ( width() < want.width() || height() < want.height() ) )
			resize( std::max( width(), want.width() ), std::max( height(), want.height() ) );
		if ( !m_placed ) {
			m_placed = true;
			// first ever open: beside the main window's right edge, on its screen
			if ( QWidget * mw = parentWidget() ) {
				const QRect r = mw->frameGeometry();
				move( r.right() - width() - 40, r.top() + 80 );
			}
		}
	}
	QWidget::showEvent( e );
	if ( m_visibility )
		m_visibility( true );
}

void SceneWindow::hideEvent( QHideEvent * e )
{
	if ( !m_embedded )
		saveGeometryNow();
	QWidget::hideEvent( e );
	if ( m_visibility )
		m_visibility( false );
}

void SceneWindow::moveEvent( QMoveEvent * e )
{
	QWidget::moveEvent( e );
	if ( !m_embedded && isVisible() && m_saveTimer )
		m_saveTimer->start();
}

void SceneWindow::resizeEvent( QResizeEvent * e )
{
	QWidget::resizeEvent( e );
	if ( !m_embedded && isVisible() && m_saveTimer )
		m_saveTimer->start();
}

static QHash< QObject *, std::function<QWidget *()> > & wwSceneMakers()
{
	static QHash< QObject *, std::function<QWidget *()> > m;
	return m;
}

void wwSceneWindowSetMaker( QObject * owner, std::function<QWidget *()> make )
{
	if ( !owner )
		return;
	const bool fresh = !wwSceneMakers().contains( owner );
	wwSceneMakers().insert( owner, std::move( make ) );
	if ( fresh )
		QObject::connect( owner, &QObject::destroyed, [owner]() { wwSceneMakers().remove( owner ); } );
}

QWidget * wwSceneWindowEnsure( QObject * owner )
{
	const auto it = wwSceneMakers().constFind( owner );
	return it != wwSceneMakers().constEnd() && *it ? ( *it )() : nullptr;
}

bool wwSceneCloudsAnimate()
{
	return wwSceneMode() == WwSceneLookdev && wwLookdevClouds() && wwCellClockLive();
}
