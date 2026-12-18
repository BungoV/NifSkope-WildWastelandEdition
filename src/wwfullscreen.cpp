#include "wwfullscreen.h"

#include <QDockWidget>
#include <QLayout>
#include <QMainWindow>
#include <QStatusBar>
#include <QToolBar>

void WwFullScreen::enter()
{
	if ( on || !win )
		return;
	before = win->windowState();
	geometry = win->saveGeometry();
	keptDock = nullptr;
	savedDockTitleBar = nullptr;
	QList<QWidget *> chrome = extra;
	if ( auto * mw = qobject_cast<QMainWindow *>( win ) ) {
		dockState = mw->saveState();
		chrome << mw->menuWidget();
		// statusBar() would create one; take only an existing bar
		chrome << mw->findChild<QStatusBar *>( QString(), Qt::FindDirectChildrenOnly );
		for ( auto * d : mw->findChildren<QDockWidget *>( QString(), Qt::FindDirectChildrenOnly ) ) {
			if ( keep && ( d == keep || d->isAncestorOf( keep ) ) ) {
				keptDock = d;
				continue;
			}
			chrome << d;
		}
		for ( auto * t : mw->findChildren<QToolBar *>( QString(), Qt::FindDirectChildrenOnly ) )
			if ( mw->toolBarArea( t ) != Qt::NoToolBarArea )
				chrome << t;
	}
	hidden.clear();
	for ( QWidget * w : chrome ) {
		if ( w && !w->isHidden() ) {
			hidden << w;
			w->hide();
		}
	}
	if ( auto * d = qobject_cast<QDockWidget *>( keptDock.data() ) ) {
		savedDockTitleBar = d->titleBarWidget();
		if ( !emptyDockTitleBar ) {
			emptyDockTitleBar = new QWidget( d );
			emptyDockTitleBar->setFixedHeight( 0 );
		}
		d->setTitleBarWidget( emptyDockTitleBar );
		hasSavedDockMargins = false;
		if ( QWidget * inner = d->widget() ) {
			if ( QLayout * lay = inner->layout() ) {
				savedDockMargins = lay->contentsMargins();
				hasSavedDockMargins = true;
				lay->setContentsMargins( 0, 0, 0, 0 );
			}
		}
	}
	on = true;
	win->showFullScreen();
}

void WwFullScreen::leave()
{
	if ( !on || !win )
		return;
	on = false;
	if ( auto * d = qobject_cast<QDockWidget *>( keptDock.data() ) ) {
		d->setTitleBarWidget( savedDockTitleBar );
		if ( hasSavedDockMargins ) {
			if ( QWidget * inner = d->widget() ) {
				if ( QLayout * lay = inner->layout() )
					lay->setContentsMargins( savedDockMargins );
			}
		}
	}
	hasSavedDockMargins = false;
	keptDock = nullptr;
	savedDockTitleBar = nullptr;
	for ( const QPointer<QWidget> & w : std::as_const( hidden ) )
		if ( w )
			w->show();
	hidden.clear();
	if ( before & Qt::WindowMaximized ) {
		win->showMaximized();
	} else {
		win->showNormal();
		if ( !geometry.isEmpty() )
			win->restoreGeometry( geometry );
	}
	// the docks' sizes, tabs and floating places, exactly as they were
	if ( auto * mw = qobject_cast<QMainWindow *>( win ) ) {
		if ( !dockState.isEmpty() )
			mw->restoreState( dockState );
		if ( QWidget * mwMenu = mw->menuWidget() ) {
			mwMenu->show();
			mwMenu->updateGeometry();
		}
		mw->update();
	}
}
