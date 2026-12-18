#include "settingsdialog.h"
#include "ui_settingsdialog.h"

#include "ui/settingspane.h"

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
	resize( 980, 680 );
	setMinimumSize( 820, 560 );

	// Wave 277: Redesign Settings dialog to match FusionSkope / PBRM Editor interface
	if ( ui->verticalLayout ) {
		ui->verticalLayout->setContentsMargins( 0, 0, 0, 0 );
		ui->verticalLayout->setSpacing( 0 );
	}
	if ( ui->horizontalLayout ) {
		ui->horizontalLayout->setContentsMargins( 0, 0, 0, 0 );
		ui->horizontalLayout->setSpacing( 0 );
	}
	if ( ui->categoryFrame ) {
		ui->categoryFrame->setFixedWidth( 216 );
		if ( ui->verticalLayout_3 ) {
			ui->verticalLayout_3->setContentsMargins( 10, 14, 10, 12 );
			ui->verticalLayout_3->setSpacing( 8 );
			auto * railHeader = new QLabel( tr( "SETTINGS" ), ui->categoryFrame );
			railHeader->setObjectName( QStringLiteral( "SettingsRailHeader" ) );
			ui->verticalLayout_3->insertWidget( 0, railHeader );
		}
	}
	if ( ui->contentFrame && ui->verticalLayout_2 ) {
		ui->verticalLayout_2->setContentsMargins( 18, 16, 18, 12 );
		ui->verticalLayout_2->setSpacing( 12 );
	}
	if ( categories ) {
		QFont navFont( QStringLiteral( "Segoe UI" ), 10 );
		categories->setFont( navFont );
		categories->setMaximumWidth( 16777215 );
		categories->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
		categories->setVerticalScrollBarPolicy( Qt::ScrollBarAsNeeded );
		categories->setFocusPolicy( Qt::NoFocus );
		categories->setSpacing( 2 );
	}
	if ( ui->restoreAllDefaults ) {
		QFont btnFont( QStringLiteral( "Segoe UI" ), 9 );
		ui->restoreAllDefaults->setFont( btnFont );
		ui->restoreAllDefaults->setStyleSheet( QString() );
		ui->restoreAllDefaults->setCursor( Qt::PointingHandCursor );
	}

	// Let standard widgets (tabs, combos, spinboxes, checkboxes, lists, buttons, scrollbars)
	// inherit the app's PBRM Editor theme from res/style.qss; style only Settings-specific chrome.
	setStyleSheet( QStringLiteral( R"QSS(
		QDialog#SettingsDialog {
			background-color: #1c1e22;
		}
		QFrame#categoryFrame {
			background-color: #181a1d;
			border: none;
			border-right: 1px solid #2e3137;
		}
		QLabel#SettingsRailHeader {
			color: #8b8f98;
			font-size: 8pt;
			font-weight: 600;
			letter-spacing: 1px;
			padding: 0px 8px 4px 8px;
			background: transparent;
		}
		QListWidget#categoryList {
			background-color: transparent;
			border: none;
			outline: none;
			padding: 2px 0px;
		}
		QListWidget#categoryList::item {
			color: #b5b9c1;
			padding: 7px 10px;
			border-radius: 3px;
			border-left: 2px solid transparent;
		}
		QListWidget#categoryList::item:hover {
			background-color: #26282d;
			color: #e6e8ec;
		}
		QListWidget#categoryList::item:selected {
			background-color: #2d3036;
			color: #ffffff;
			font-weight: 600;
			border-left: 2px solid #c99848;
		}
		QPushButton#restoreAllDefaults {
			background-color: #232529;
			color: #9ea3ad;
			border: 1px solid #35383f;
			border-radius: 3px;
			padding: 5px 10px;
		}
		QPushButton#restoreAllDefaults:hover {
			background-color: #2c2f35;
			color: #e6e8ec;
			border-color: #484c55;
		}
		QFrame#contentFrame {
			background-color: #222428;
			border: none;
		}
		QGroupBox {
			background-color: #282a2e;
			border: 1px solid #35383f;
			border-radius: 3px;
			margin-top: 14px;
			padding: 10px 10px 8px 10px;
		}
		QGroupBox::title {
			subcontrol-origin: margin;
			subcontrol-position: top left;
			left: 8px;
			top: 2px;
			padding: 0 5px;
			color: #c99848;
			font-weight: 600;
			background-color: #222428;
		}
		QPushButton#SettingsSaveButton {
			background-color: #3b78e7;
			color: #ffffff;
			border: 1px solid #4d88f2;
			font-weight: 600;
		}
		QPushButton#SettingsSaveButton:hover {
			background-color: #4a88f7;
		}
		QPushButton#SettingsSaveButton:disabled {
			background-color: #282b31;
			color: #6b707a;
			border-color: #35383f;
		}
	)QSS" ) );

	content->addWidget( new SettingsGeneral( this ) );
	content->addWidget( new SettingsRender( this ) );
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
