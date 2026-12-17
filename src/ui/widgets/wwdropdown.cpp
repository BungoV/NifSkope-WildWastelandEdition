/***** BEGIN LICENSE BLOCK *****

BSD License - see nifskope.h

***** END LICENCE BLOCK *****/

#include "wwdropdown.h"
#include "wwswitch.h"
#include "wwredtwin.h"
#include "wwskin.h"

#include <QAction>
#include <QActionGroup>
#include <QFontMetrics>
#include <QMenu>
#include <QStyleOptionToolButton>
#include <QStylePainter>

#include <algorithm>

QString wwBoxedButtonQss( const QString & padding );	// src/nifskope_ui.cpp (declared in wwskin.h)

namespace {
const char * const kPadding = "3px 6px";	// the Object Mode selector's
const char * const kInlinePadding = "0px 6px";	// on a tick row: the row's height decides
const int kChrome = 24;	// the sheet's padding, the border and the menu arrow around the text (refit)
}

WwDropdown::WwDropdown( QWidget * parent ) : QToolButton( parent )
{
	if ( wwEnvStr( "WW_DROPDOWN_RED" ) != QLatin1String( "1" ) )	// red: a plain tool button (the unit tests')
		applyStyle( this );
	setToolButtonStyle( Qt::ToolButtonTextOnly );	// bungo: no icons, just text
	setSizePolicy( QSizePolicy::Preferred, QSizePolicy::Fixed );
	popup = new QMenu( this );
	group = new QActionGroup( popup );
	group->setExclusive( true );
	setMenu( popup );
	connect( group, &QActionGroup::triggered, this, [this]( QAction * a ) {
		const int i = int( acts.indexOf( a ) );
		if ( i < 0 )
			return;
		setCurrentIndex( i );
		emit activated( i );
	} );
}

void WwDropdown::applyStyle( QToolButton * button )
{
	if ( !button )
		return;
	button->setPopupMode( QToolButton::InstantPopup );
	button->setAutoRaise( false );
	button->setStyleSheet( wwBoxedButtonQss( QLatin1String( kPadding ) ) );
	button->setProperty( "wwDropdown", true );
}

bool WwDropdown::hasStyle( const QWidget * w )
{
	auto * b = qobject_cast<const QToolButton *>( w );
	return b && b->property( "wwDropdown" ).toBool() && b->popupMode() == QToolButton::InstantPopup && !b->autoRaise()
		&& ( b->styleSheet() == wwBoxedButtonQss( QLatin1String( kPadding ) )
			|| b->styleSheet() == wwBoxedButtonQss( QLatin1String( kInlinePadding ) ) );
}

void WwDropdown::setRowBuddy( QWidget * tick )
{
	buddy = tick;
	if ( hasStyle( this ) )
		setStyleSheet( wwBoxedButtonQss( QLatin1String( kInlinePadding ) ) );
	updateGeometry();
}

int WwDropdown::addItem( const QString & text, const QVariant & data )
{
	QAction * a = popup->addAction( text );
	a->setCheckable( true );
	group->addAction( a );
	acts.append( a );
	QHash<int, QVariant> h;
	if ( data.isValid() )
		h.insert( Qt::UserRole, data );
	roles.append( h );
	refit();
	if ( cur < 0 )
		setCurrentIndex( 0 );	// as a QComboBox: the first item becomes current
	return int( acts.size() ) - 1;
}

void WwDropdown::addItems( const QStringList & texts )
{
	for ( const QString & t : texts )
		addItem( t );
}

void WwDropdown::clear()
{
	for ( QAction * a : acts ) {
		group->removeAction( a );
		popup->removeAction( a );
		delete a;
	}
	acts.clear();
	roles.clear();
	refit();
	setCurrentIndex( -1 );
}

void WwDropdown::setCurrentIndex( int i )
{
	if ( i < -1 || i >= int( acts.size() ) )
		i = -1;
	if ( i >= 0 && !acts.at( i )->isChecked() )
		acts.at( i )->setChecked( true );
	else if ( i < 0 && group->checkedAction() )
		group->checkedAction()->setChecked( false );
	setText( i >= 0 ? acts.at( i )->text() : QString() );
	if ( i == cur )
		return;
	cur = i;
	emit currentIndexChanged( i );
}

void WwDropdown::pick( int i )
{
	if ( i >= 0 && i < int( acts.size() ) && acts.at( i )->isEnabled() )
		acts.at( i )->trigger();
}

QString WwDropdown::itemText( int i ) const
{
	return i >= 0 && i < int( acts.size() ) ? acts.at( i )->text() : QString();
}

QVariant WwDropdown::itemData( int i, int role ) const
{
	if ( i < 0 || i >= int( roles.size() ) )
		return QVariant();
	if ( role == Qt::DisplayRole )
		return acts.at( i )->text();
	return roles.at( i ).value( role );
}

void WwDropdown::setItemData( int i, const QVariant & value, int role )
{
	if ( i < 0 || i >= int( roles.size() ) )
		return;
	roles[i].insert( role, value );
}

void WwDropdown::setItemEnabled( int i, bool on )
{
	if ( i >= 0 && i < int( acts.size() ) )
		acts.at( i )->setEnabled( on );
}

int WwDropdown::findData( const QVariant & value, int role ) const
{
	for ( int i = 0; i < int( roles.size() ); i++ )
		if ( itemData( i, role ) == value )
			return i;
	return -1;
}

int WwDropdown::findText( const QString & text ) const
{
	for ( int i = 0; i < int( acts.size() ); i++ )
		if ( acts.at( i )->text() == text )
			return i;
	return -1;
}

void WwDropdown::refit()
{
	/* As the mode selector: wide enough for the longest label, so the row does not shift when the pick changes.
	 * The text width plus 24 covers the sheet's padding, the border and the menu arrow (no icon here). */
	ensurePolished();
	const QFontMetrics fm( font() );
	int w = 0;
	for ( QAction * a : acts )
		w = std::max( w, fm.horizontalAdvance( a->text() ) );
	fitWidth = w + kChrome;
	updateGeometry();
}

QSize WwDropdown::sizeHint() const
{
	QSize s = QToolButton::sizeHint();
	s.setWidth( std::max( s.width(), fitWidth ) );
	if ( buddy )
		s.setHeight( buddy->sizeHint().height() );
	return s;
}

QSize WwDropdown::minimumSizeHint() const
{
	QSize s = sizeHint();
	if ( elide )	// room for a letter and the ellipsis
		s.setWidth( std::min( s.width(), kChrome + QFontMetrics( font() ).horizontalAdvance( ( QStringLiteral( "M" ) + QChar( 0x2026 ) ) ) ) );
	return s;
}

void WwDropdown::setElide( bool on )
{
	// lane REDRETIRE1: OPENCELLFIX2's red "fit" (the box keeps its longest item's width) is a twin of tests/cellshow's
	// red build only (src/wwredtwin.h, REDTWIN=DROPDOWN=fit); WW_DROPDOWN_RED=1 stays (the in-app gate names it).
	elide = on && !wwRedTwin( "DROPDOWN", "fit" );
	updateGeometry();
	update();
}

QString WwDropdown::shownText() const
{
	if ( !elide )
		return text();
	return QFontMetrics( font() ).elidedText( text(), Qt::ElideRight, std::max( 0, width() - kChrome ) );
}

void WwDropdown::paintEvent( QPaintEvent * e )
{
	Q_UNUSED( e );
	/* Wave 193: TEXT LEFT, AS A COMBO. A tool button centres its label, which
	 * is right for a box sized to its longest item but not for one a layout
	 * stretches: the Cell workspace's Worldspace and Display Preset boxes span
	 * the dock, and their value sat ~600px from the label it answers. The box,
	 * border and menu arrow are still the style's; only the text is placed
	 * here, at the sheet's left padding (border 1 + padding 6). */
	QStylePainter p( this );
	QStyleOptionToolButton opt;
	initStyleOption( &opt );
	const QString shown = shownText();
	opt.text.clear();
	p.drawComplexControl( QStyle::CC_ToolButton, opt );
	const int left = 7;
	const QRect tr = rect().adjusted( left, 0, -( kChrome - left ), 0 );
	// the boxed sheet's colours (wwBoxedButtonQss), which palette() does not carry
	const char * key = !isEnabled() ? "textDisabled"
		: ( underMouse() || isDown() || isChecked() ) ? "textBright" : "text";
	p.setPen( hasStyle( this ) ? QColor( wwSkinColor( key ) ) : palette().color( QPalette::ButtonText ) );
	p.drawText( tr, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown );
}
