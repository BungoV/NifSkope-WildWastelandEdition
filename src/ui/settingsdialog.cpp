#include "settingsdialog.h"
#include "ui_settingsdialog.h"

#include "ui/settingspane.h"
#include "ui/scenewindow.h"

#include <QApplication>
#include <QDebug>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QVBoxLayout>


//! @file settingsdialog.cpp SettingsDialog

SettingsDialog::SettingsDialog( QWidget * parent ) :
	QDialog( parent ),
	ui( new Ui::SettingsDialog )
{
	ui->setupUi( this );

	content = ui->content;
	categories = ui->categoryList;

	setWindowTitle( tr( "Settings" ) );
	setWindowFlags( Qt::Tool );
	setWindowModality( Qt::WindowModality::ApplicationModal );
	installEventFilter( this );
	resize( 980, 660 );
	setMinimumSize( 820, 560 );

	// Match PBRMaterialEditorQt::showSettingsDialog() layout and let res/style.qss style all widgets natively.
	if ( ui->verticalLayout ) {
		ui->verticalLayout->setContentsMargins( 9, 9, 9, 9 );
		ui->verticalLayout->setSpacing( 9 );
	}
	if ( ui->horizontalLayout ) {
		ui->horizontalLayout->setContentsMargins( 0, 0, 0, 0 );
		ui->horizontalLayout->setSpacing( 9 );
	}
	if ( ui->categoryFrame ) {
		ui->categoryFrame->setFixedWidth( 185 );
		if ( ui->verticalLayout_3 ) {
			ui->verticalLayout_3->setContentsMargins( 0, 0, 0, 0 );
			ui->verticalLayout_3->setSpacing( 6 );
		}
	}
	if ( ui->contentFrame && ui->verticalLayout_2 ) {
		ui->verticalLayout_2->setContentsMargins( 0, 0, 0, 0 );
		ui->verticalLayout_2->setSpacing( 9 );
	}
	if ( categories ) {
		categories->setFont( QApplication::font() );
		categories->setMaximumWidth( 185 );
		categories->setFrameShape( QFrame::StyledPanel );
		categories->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		categories->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
		categories->setFocusPolicy( Qt::NoFocus );
		categories->setSpacing( 2 );
	}
	if ( ui->restoreAllDefaults ) {
		ui->restoreAllDefaults->setFont( QApplication::font() );
		ui->restoreAllDefaults->setStyleSheet( QString() );
	}

	content->addWidget( new SettingsGeneral( this ) );
	content->addWidget( new SettingsRender( this ) );

	// Wave 277k: Full Scene Graphics settings (migrated from viewport lightbulb popover; lazily instantiated)
	auto * sceneGfxPage = new QWidget( this );
	sceneGfxPage->setObjectName( QStringLiteral( "SettingsSceneGraphicsPage" ) );
	auto * sceneGfxLay = new QVBoxLayout( sceneGfxPage );
	sceneGfxLay->setContentsMargins( 0, 0, 0, 0 );
	sceneGfxLay->setSpacing( 0 );
	content->addWidget( sceneGfxPage );
	registerPage( this, tr( "Scene Graphics" ) );
	connect( content, &QStackedWidget::currentChanged, this, [this, sceneGfxPage, sceneGfxLay]( int ) {
		if ( content->currentWidget() != sceneGfxPage )
			return;
		if ( !sceneGfxPage->findChild<QWidget *>( QStringLiteral( "SceneWindow" ) ) ) {
			auto * sw = new SceneWindow( this, [this]() { emit update3D(); }, nullptr, /*embedded=*/true );
			sceneGfxLay->addWidget( sw );
		}
	} );

	content->addWidget( new SettingsResources( this ) );
	content->addWidget( new SettingsShortcuts( this ) );

	// Wave 214: Preview Environments (HDRI / EXR / Cubemap) list, matching PBRM Editor Settings
	{
		auto * envPage = new QWidget( this );
		envPage->setObjectName( QStringLiteral( "SettingsEnvironmentsPage" ) );
		auto * envLay = new QVBoxLayout( envPage );
		envLay->setContentsMargins( 12, 12, 12, 12 );
		envLay->setSpacing( 6 );
		auto * title = new QLabel( tr( "Preview Environments (HDRI / EXR / Cubemap)" ), envPage );
		QFont tf = title->font();
		tf.setWeight( QFont::DemiBold );
		title->setFont( tf );
		envLay->addWidget( title );
		auto * hint = new QLabel( tr( "Environments listed here appear in the 3D Viewport Shading dropdown." ), envPage );
		hint->setWordWrap( true );
		envLay->addWidget( hint );
		auto * envList = new QListWidget( envPage );
		envList->setObjectName( QStringLiteral( "SettingsEnvironmentsList" ) );
		const QSettings envRead;
		const QStringList saved = envRead.value( QStringLiteral( "GLView/Shading/EnvList" ) ).toStringList();
		const QVariantMap savedNames = envRead.value( QStringLiteral( "GLView/Shading/EnvNames" ) ).toMap();
		for ( const QString & p : saved ) {
			if ( p.trimmed().isEmpty() ) continue;
			const QString friendly = savedNames.value( p ).toString().trimmed();
			auto * it = new QListWidgetItem( friendly.isEmpty() ? QFileInfo( p ).completeBaseName() : friendly, envList );
			it->setData( Qt::UserRole, p );
			it->setToolTip( p );
		}
		envLay->addWidget( envList, 1 );
		auto * btnRow = new QHBoxLayout();
		btnRow->setContentsMargins( 0, 0, 0, 0 );
		btnRow->setSpacing( 6 );
		auto * addBtn = new QPushButton( tr( "Add Environment..." ), envPage );
		auto * renameBtn = new QPushButton( tr( "Rename..." ), envPage );
		auto * remBtn = new QPushButton( tr( "Remove" ), envPage );
		btnRow->addWidget( addBtn );
		btnRow->addWidget( renameBtn );
		btnRow->addWidget( remBtn );
		btnRow->addStretch( 1 );
		envLay->addLayout( btnRow );
		auto persistList = [envList]() {
			QStringList paths;
			QVariantMap names;
			for ( int i = 0; i < envList->count(); ++i ) {
				const QString p = envList->item( i )->data( Qt::UserRole ).toString();
				const QString label = envList->item( i )->text().trimmed();
				paths << p;
				if ( !label.isEmpty() && label != QFileInfo( p ).completeBaseName() )
					names.insert( p, label );
			}
			QSettings s;
			s.setValue( QStringLiteral( "GLView/Shading/EnvList" ), paths );
			s.setValue( QStringLiteral( "GLView/Shading/EnvNames" ), names );
		};
		auto renameItem = [this, envList, persistList]( QListWidgetItem * it ) {
			if ( !it ) return;
			bool ok = false;
			const QString next = QInputDialog::getText(
				this, tr( "Rename Environment" ), tr( "Display name:" ),
				QLineEdit::Normal, it->text(), &ok ).trimmed();
			if ( !ok || next.isEmpty() ) return;
			it->setText( next );
			persistList();
			emit saveSettings();
		};
		connect( renameBtn, &QPushButton::clicked, envPage, [envList, renameItem]() {
			renameItem( envList->currentItem() );
		} );
		connect( envList, &QListWidget::itemDoubleClicked, envPage, [renameItem]( QListWidgetItem * it ) {
			renameItem( it );
		} );
		connect( addBtn, &QPushButton::clicked, envPage, [this, envList, persistList]() {
			const QStringList picked = QFileDialog::getOpenFileNames(
				this, tr( "Add Environment Maps" ), QString(),
				tr( "Environment Maps (*.hdr *.exr *.dds);;All Files (*)" ) );
			if ( picked.isEmpty() ) return;
			for ( const QString & p : picked ) {
				bool dup = false;
				for ( int i = 0; i < envList->count(); ++i )
					if ( envList->item( i )->data( Qt::UserRole ).toString().compare( p, Qt::CaseInsensitive ) == 0 )
						dup = true;
				if ( dup ) continue;
				auto * it = new QListWidgetItem( QFileInfo( p ).completeBaseName(), envList );
				it->setData( Qt::UserRole, p );
				it->setToolTip( p );
			}
			persistList();
			emit saveSettings();
		} );
		connect( remBtn, &QPushButton::clicked, envPage, [this, envList, persistList]() {
			for ( QListWidgetItem * it : envList->selectedItems() )
				delete it;
			persistList();
			emit saveSettings();
		} );
		content->addWidget( envPage );
		registerPage( this, tr( "Preview Environments" ) );
	}

	categories->setCurrentRow( 0 );

	btnSave = ui->submit->button( QDialogButtonBox::Save );
	btnSave->setObjectName( QStringLiteral( "SettingsSaveButton" ) );
	btnSave->setEnabled( false );

	btnApply = ui->submit->button( QDialogButtonBox::Apply );
	btnApply->setEnabled( false );

	btnCancel = ui->submit->button( QDialogButtonBox::Cancel );
	btnCancel->setEnabled( true );
	btnCancel->setText( tr("Close") );

	QSettings settings;

	settingsVersion = settings.value( "Settings/Version" );
	if ( settingsVersion.isNull() ) {
		// First time install, save defaults to registry
		save();
		settings.setValue( "Settings/Version", 1.0 );
	}

	connect( ui->categoryList, &QListWidget::currentItemChanged, this, &SettingsDialog::changePage );
	/* Wave 181: a category chosen through accessibility (a screen reader's or UI Automation's Select) changes
	 * the SELECTION, not the current item, so currentItemChanged never fired and the page stayed where it was
	 * while the list showed another one selected. The selected row drives the page as well. */
	connect( ui->categoryList, &QListWidget::itemSelectionChanged, this, [this]() {
		const auto sel = categories->selectedItems();
		if ( !sel.isEmpty() && categories->row( sel.first() ) != content->currentIndex() )
			content->setCurrentIndex( categories->row( sel.first() ) );
	} );
	connect( ui->submit, &QDialogButtonBox::accepted, this, &SettingsDialog::save );
	connect( ui->submit, &QDialogButtonBox::clicked, [this]( QAbstractButton * btn ) {
		if ( btn == btnApply )
			apply();
	} );
	connect( ui->submit, &QDialogButtonBox::rejected, this, &SettingsDialog::cancel );
	connect( ui->restoreAllDefaults, &QPushButton::clicked, this, &SettingsDialog::restoreDefaults );
}

SettingsDialog::~SettingsDialog()
{
}


void SettingsDialog::registerPage( QWidget * parent, const QString & text )
{
	auto p = qobject_cast<SettingsDialog *>(parent);
	if ( p )
		p->categories->addItem( text );
}

void SettingsDialog::apply()
{
	emit saveSettings();
	emit update3D();

	btnSave->setEnabled( false );
	btnApply->setEnabled( false );
	btnCancel->setText( tr("Close") );
}

void SettingsDialog::save()
{
	apply();
	close();
}

void SettingsDialog::cancel()
{
	emit loadSettings();

	close();

	btnSave->setEnabled( false );
	btnApply->setEnabled( false );
	btnCancel->setText( tr("Close") );
}

void SettingsDialog::restoreDefaults()
{
	auto tmpDlg = std::unique_ptr<SettingsDialog>( new SettingsDialog );
	tmpDlg->save();

	loadSettings();
}

void SettingsDialog::modified()
{
	btnSave->setEnabled( true );
	btnApply->setEnabled( true );
	btnCancel->setText( tr("Cancel") );
}

void SettingsDialog::changePage( QListWidgetItem * current, QListWidgetItem * previous )
{
	if ( !current )
		current = previous;

	content->setCurrentIndex( categories->row( current ) );
}

bool SettingsDialog::eventFilter( QObject * o, QEvent * e )
{
	return QDialog::eventFilter( o, e );
}

void SettingsDialog::showEvent( QShowEvent * e )
{
	emit loadSettings();

	QDialog::showEvent( e );
}
