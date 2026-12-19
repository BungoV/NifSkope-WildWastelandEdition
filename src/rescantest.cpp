/* WW_RESCAN_TEST: a loose texture created while the window is open is found by File > Reload.

   bungo 2026-12-19: "Newly created loose `.dds` files aren't picked up on NIF reload (solid white fallback until
   restart)" -- a new shieldtesla_lightning_wake.dds in the X01Tesla mod folder, referenced from an edited NIF, bound
   white after Reload and loaded fine after a restart.

   CAUSE: GameResources builds its BA2File index (archives AND loose folders) once, in init_archives(), and keeps it.
   The compile after a reload flushes the texture caches, but the lookup goes back to the same stale index, so the new
   file stays a miss. Fix: on_aReload_triggered / on_aUpdateView_triggered call GameManager::close_resources() first.

   THE LEGS, one process (tests/spells/rescan_reload.sh drives it):
     (floor) the NIF given on argv sits in <root>/meshes, and its document's data paths read back <root>
     (floor) the probe texture does not exist on disk, and the lookup misses
     (b)     the probe is WRITTEN to <root>/textures/..., and the lookup STILL misses (the index is stale: this is
             the defect, measured, not assumed)
     (d)     the internal reload() -- the document again, no rescan, which is what File > Reload did before the
             fix -- STILL misses (the old behaviour, in the same run)
     (c)     File > Reload (the QAction aReload, as a click triggers it) FINDS it
   Each probe name carries the run's clock, so no file of an earlier run can answer, and nothing is deleted.

   ENVIRONMENT
     WW_RESCAN_TEST=1        arm it; the NIF on argv must sit in <data root>/meshes/
   Log: release/ww_rescan_test.log */

#include "nifskope.h"
#include "wwswitch.h"
#include "gamemanager.h"
#include "model/nifmodel.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <QTimer>
#include <QUndoStack>

namespace
{

struct WwRsState
{
	int checks = 0, fails = 0, loads = 0;
	QString logPath, root, probe;
	bool done = false;
};

void wwSay( WwRsState & st, const QString & line )
{
	QFile f( st.logPath );
	if ( f.open( QIODevice::Append | QIODevice::Text ) ) {
		QTextStream out( &f );
		out << line << "\n";
		out.flush();
	}
}

void wwCheck( WwRsState & st, const QString & what, bool pass )
{
	st.checks++;
	if ( !pass )
		st.fails++;
	wwSay( st, ( pass ? QStringLiteral( "  ok   " ) : QStringLiteral( "  FAIL " ) ) + what );
}

void wwFinish( NifSkope * skope, WwRsState * st )
{
	if ( st->done )
		return;
	st->done = true;
	wwSay( *st, QStringLiteral( "%1 checks, %2 failures" ).arg( st->checks ).arg( st->fails ) );
	wwSay( *st, st->fails == 0 ? QStringLiteral( "PASS" ) : QStringLiteral( "FAIL" ) );
	wwSay( *st, QStringLiteral( "done" ) );
	if ( NifModel * n = skope->getNifModel(); n && n->undoStack )
		n->undoStack->setClean();
	skope->setWindowModified( false );
	// archlocktest.cpp's exit: close this window, then end the loop 200 ms later (quit() alone can leave it running)
	QTimer::singleShot( 0, qApp, [skope]() {
		skope->close();
		QTimer::singleShot( 200, qApp, []() { QCoreApplication::exit( 0 ); } );
	} );
}

QString wwLookup( NifSkope * skope, const WwRsState & st )
{
	NifModel * doc = skope->getNifModel();
	return doc ? doc->findResourceFile( st.probe, "textures", ".dds" ) : QStringLiteral( "<no document>" );
}

// after each completeLoading: 0 = the argv open, 1 = the internal reload(), 2 = File > Reload
void wwStep( NifSkope * skope, WwRsState * st )
{
	if ( st->done )
		return;
	const int step = st->loads++;
	if ( step == 0 ) {
		wwSay( *st, QStringLiteral( "--- WW_RESCAN_TEST: a loose texture written while the window is open ---" ) );
		NifModel * doc = skope->getNifModel();
		if ( !doc ) {
			wwCheck( *st, QStringLiteral( "(setup) a document is open" ), false );
			return wwFinish( skope, st );
		}
		/* The document's OWN root is the NIF's folder (getNIFDataPath), and BA2File names loose files from the nearest
		 * data-folder name in it (findPrefixLen), so that index holds only meshes/...: textures resolve through the GAME
		 * folders, which is where bungo's mod folder is. So the root under test is a game folder, FORCED in memory
		 * (update_folders, nothing saved), and it is the folder that holds the NIF's meshes/. */
		const QStringList paths = doc->getGameResources().dataPaths;
		wwSay( *st, QStringLiteral( "  the document's own data paths: [%1]" ).arg( paths.join( QStringLiteral( ", " ) ) ) );
		const Game::GameMode game = Game::GameManager::get_game( doc );
		wwCheck( *st, QStringLiteral( "(floor) the fixture is a Fallout 4 NIF" ), game == Game::FALLOUT_4 );
		QString meshes = paths.isEmpty() ? QString() : paths.first();
		while ( !meshes.isEmpty() && QFileInfo( meshes ).fileName().compare( QStringLiteral( "meshes" ), Qt::CaseInsensitive ) )
			meshes = QFileInfo( meshes ).absolutePath() == meshes ? QString() : QFileInfo( meshes ).absolutePath();
		st->root = meshes.isEmpty() ? QString() : QFileInfo( meshes ).absolutePath();
		wwCheck( *st, QStringLiteral( "(floor) the NIF sits under <data root>/meshes" ), !st->root.isEmpty() );
		if ( st->root.isEmpty() || game != Game::FALLOUT_4 )
			return wwFinish( skope, st );
		Game::GameManager::update_other_games_fallback( false );
		Game::GameManager::update_folders( Game::FALLOUT_4, QStringList{ st->root } );
		Game::GameManager::update_status( Game::FALLOUT_4, true );
		wwSay( *st, QStringLiteral( "  the forced Fallout 4 resource root: %1" ).arg( st->root ) );
		/* insert_folders only swaps the list: the shared index built at launch (from the user's folders) stays. Drop
		 * it, so the next lookup indexes the forced root -- otherwise (b) and (d) would miss because the root was
		 * never indexed, not because the index is stale. */
		Game::GameManager::getGameResources( Game::FALLOUT_4 ).close_archives();
		const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
		auto writeDds = []( const QString & path ) {
			QDir().mkpath( QFileInfo( path ).absolutePath() );
			QFile f( path );
			QByteArray dds( 128, '\0' );
			dds.replace( 0, 4, "DDS " );
			return f.open( QIODevice::WriteOnly ) && f.write( dds ) == dds.size();
		};
		// the CONTROL: on disk BEFORE the index is built, so the index must hold it
		st->probe = QStringLiteral( "wwrescan/control_%1.dds" ).arg( stamp );
		const bool ctlWrote = writeDds( QDir( st->root ).filePath( QStringLiteral( "textures/" ) + st->probe ) );
		const QString ctl = ctlWrote ? wwLookup( skope, *st ) : QString();
		wwSay( *st, QStringLiteral( "  control written before the index: find( %1 ) -> \"%2\"" ).arg( st->probe, ctl ) );
		wwCheck( *st, QStringLiteral( "(floor) the rebuilt index covers the forced root (the control is found)" ),
				 !ctl.isEmpty() );

		st->probe = QStringLiteral( "wwrescan/probe_%1.dds" ).arg( stamp );
		const QString disk = QDir( st->root ).filePath( QStringLiteral( "textures/" ) + st->probe );
		wwCheck( *st, QStringLiteral( "(floor) the probe is not on disk yet" ), !QFileInfo::exists( disk ) );
		QString got = wwLookup( skope, *st );
		wwSay( *st, QStringLiteral( "  before the write: find( %1 ) -> \"%2\"" ).arg( st->probe, got ) );
		wwCheck( *st, QStringLiteral( "(floor) the lookup misses while the file does not exist" ), got.isEmpty() );

		const bool wrote = writeDds( disk );
		wwCheck( *st, QStringLiteral( "(setup) the probe was written to the data root" ), wrote && QFileInfo::exists( disk ) );
		got = wwLookup( skope, *st );
		wwSay( *st, QStringLiteral( "  after the write: find -> \"%1\"" ).arg( got ) );
		wwCheck( *st, QStringLiteral( "(b) with no reload the index is stale: the new file is still a miss" ), got.isEmpty() );

		skope->setWindowModified( false );
		QMetaObject::invokeMethod( skope, "reload", Qt::QueuedConnection );
		return;
	}
	if ( step == 1 ) {
		const QString got = wwLookup( skope, *st );
		wwSay( *st, QStringLiteral( "  after the internal reload() (no rescan): find -> \"%1\"" ).arg( got ) );
		wwCheck( *st, QStringLiteral( "(d) reloading the document alone does not see the new file (the old Reload)" ),
				 got.isEmpty() );
		QAction * a = skope->findChild<QAction *>( QStringLiteral( "aReload" ) );
		wwCheck( *st, QStringLiteral( "(setup) File > Reload exists and is enabled" ), a && a->isEnabled() );
		if ( !a || !a->isEnabled() )
			return wwFinish( skope, st );
		skope->setWindowModified( false );
		if ( NifModel * n = skope->getNifModel(); n && n->undoStack )
			n->undoStack->setClean();
		a->trigger();
		return;
	}
	const QString got = wwLookup( skope, *st );
	wwSay( *st, QStringLiteral( "  after File > Reload: find -> \"%1\"" ).arg( got ) );
	wwCheck( *st, QStringLiteral( "(c) File > Reload finds the texture written while the window was open" ),
			 !got.isEmpty() );
	wwFinish( skope, st );
}

} // namespace

void wwRescanHarness( NifSkope * skope )
{
	if ( !skope || !wwEnvIsSet( "WW_RESCAN_TEST" ) )
		return;
	auto * st = new WwRsState;
	st->logPath = QApplication::applicationDirPath() + QStringLiteral( "/ww_rescan_test.log" );
	QFile::remove( st->logPath );
	QObject::connect( skope, &NifSkope::completeLoading, skope, [skope, st]( bool, QString & ) {
		// the scene is built on the signal, its first paint is not (ww-test-harness-add section 1)
		QTimer::singleShot( 1500, skope, [skope, st]() { wwStep( skope, st ); } );
	} );
	// a watchdog: a reload that never completes still ends the run with a verdict
	QTimer::singleShot( 90000, skope, [skope, st]() {
		if ( !st->done ) {
			wwCheck( *st, QStringLiteral( "(watchdog) the run reached its last leg within 90 s" ), false );
			wwFinish( skope, st );
		}
	} );
}
