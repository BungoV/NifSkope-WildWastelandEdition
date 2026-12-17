#include "features/far-lod/lodhinspector.h"

#include "features/far-lod/lodhfile.h"
#include "model/nifmodel.h"
#include "wwskin.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cstdint>
#include <cstring>

namespace
{

constexpr int kShapeNameRole = Qt::UserRole + 1;
constexpr int kIsXespRole = Qt::UserRole + 2;

struct DdsHeaderInfo
{
	bool valid = false;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	QString format;
	qint64 fileBytes = 0;
};

QString dxgiFormatName( std::uint32_t fmt )
{
	switch ( fmt ) {
	case 28: return QStringLiteral( "RGBA8" );
	case 29: return QStringLiteral( "RGBA8 sRGB" );
	case 71: return QStringLiteral( "BC1" );
	case 72: return QStringLiteral( "BC1 sRGB" );
	case 74: return QStringLiteral( "BC2" );
	case 77: return QStringLiteral( "BC3" );
	case 78: return QStringLiteral( "BC3 sRGB" );
	case 80: return QStringLiteral( "BC4" );
	case 83: return QStringLiteral( "BC5" );
	case 84: return QStringLiteral( "BC5s" );
	case 95: return QStringLiteral( "BC6H" );
	case 98: return QStringLiteral( "BC7" );
	case 99: return QStringLiteral( "BC7 sRGB" );
	default: return QStringLiteral( "DXGI_%1" ).arg( fmt );
	}
}

DdsHeaderInfo probeDdsHeader( const QString & absPath )
{
	DdsHeaderInfo info;
	const QFileInfo fi( absPath );
	if ( !fi.exists() || !fi.isFile() )
		return info;
	info.fileBytes = fi.size();

	QFile f( absPath );
	if ( !f.open( QIODevice::ReadOnly ) )
		return info;
	const QByteArray hdr = f.read( 148 );
	if ( hdr.size() < 128 )
		return info;

	auto u32 = [&]( int off ) -> std::uint32_t {
		std::uint32_t v = 0;
		std::memcpy( &v, hdr.constData() + off, 4 );
		return v;
	};
	if ( u32( 0 ) != 0x20534444u ) // "DDS "
		return info;

	info.height = u32( 12 );
	info.width = u32( 16 );
	const std::uint32_t pfFlags = u32( 80 );
	const std::uint32_t fourCc = u32( 84 );
	if ( ( pfFlags & 0x4u ) != 0u ) {
		if ( fourCc == 0x30315844u && hdr.size() >= 148 ) { // "DX10"
			info.format = dxgiFormatName( u32( 128 ) );
		} else if ( fourCc == 0x31545844u ) {
			info.format = QStringLiteral( "BC1" );
		} else if ( fourCc == 0x33545844u ) {
			info.format = QStringLiteral( "BC2" );
		} else if ( fourCc == 0x35545844u ) {
			info.format = QStringLiteral( "BC3" );
		} else if ( fourCc == 0x32495441u ) {
			info.format = QStringLiteral( "BC5" );
		} else {
			char cc[5] = {};
			std::memcpy( cc, &fourCc, 4 );
			info.format = QString::fromLatin1( cc );
		}
	} else {
		info.format = QStringLiteral( "RGBA%1" ).arg( u32( 88 ) );
	}
	info.valid = ( info.width > 0 && info.height > 0 );
	return info;
}

QString resolveSiblingAsset( const QString & lodhDir, const QString & storedPath, const QString & fallbackName = QString() )
{
	if ( !storedPath.isEmpty() ) {
		const QString norm = QString( storedPath ).replace( QChar( '\\' ), QChar( '/' ) );
		const QString sib = QDir( lodhDir ).filePath( QFileInfo( norm ).fileName() );
		if ( QFileInfo::exists( sib ) )
			return sib;
		if ( QFileInfo::exists( norm ) )
			return norm;
	}
	if ( !fallbackName.isEmpty() ) {
		const QString sib = QDir( lodhDir ).filePath( fallbackName );
		if ( QFileInfo::exists( sib ) )
			return sib;
	}
	return QString();
}

QString formatMb( qint64 bytes )
{
	if ( bytes >= 1024 * 1024 )
		return QStringLiteral( "%1M" ).arg( double( bytes ) / ( 1024.0 * 1024.0 ), 0, 'f', 1 );
	return QStringLiteral( "%1K" ).arg( qRound64( double( bytes ) / 1024.0 ) );
}

QString formatInt( qulonglong value )
{
	QString s = QString::number( value );
	for ( int i = s.size() - 3; i > 0; i -= 3 )
		s.insert( i, QLatin1Char( ',' ) );
	return s;
}

QString formatRadius( double r )
{
	if ( r >= 1000.0 )
		return QStringLiteral( "%1k" ).arg( r / 1000.0, 0, 'f', 1 );
	return QStringLiteral( "%1" ).arg( r, 0, 'f', 0 );
}

class ElidedLabel final : public QLabel
{
public:
	explicit ElidedLabel( const QString & text, QWidget * parent = nullptr )
		: QLabel( text, parent )
	{
		setMinimumWidth( 0 );
		setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	}

protected:
	void paintEvent( QPaintEvent * ) override
	{
		QPainter p( this );
		const QRect cr = contentsRect();
		const QString elided = fontMetrics().elidedText( text(), Qt::ElideMiddle, cr.width() );
		p.setPen( palette().color( QPalette::WindowText ) );
		p.drawText( cr, Qt::AlignLeft | Qt::AlignVCenter, elided );
	}
};

QFrame * makeCard( const QString & title, QVBoxLayout *& outBody )
{
	auto * card = new QFrame;
	card->setObjectName( QStringLiteral( "Card" ) );
	auto * lay = new QVBoxLayout( card );
	lay->setContentsMargins( 6, 6, 6, 6 );
	lay->setSpacing( 6 );

	auto * hdr = new QLabel( title, card );
	hdr->setObjectName( QStringLiteral( "SectionTitle" ) );
	lay->addWidget( hdr );

	outBody = lay;
	return card;
}

//! `${name}` -> wwSkinColor(name), the same substitution res/style.qss gets.
QString lodhSkinSheet( QString sheet )
{
	static const QRegularExpression var( QStringLiteral( "\\$\\{(\\w+)\\}" ) );
	for ( QRegularExpressionMatch m = var.match( sheet ); m.hasMatch(); m = var.match( sheet ) )
		sheet.replace( m.capturedStart(), m.capturedLength(), wwSkinColor( m.captured( 1 ).toLatin1().constData() ) );
	return sheet;
}

} // namespace

LodhInspectorWidget::LodhInspectorWidget( QWidget * parent )
	: QWidget( parent )
{
	setObjectName( QStringLiteral( "LodhInspector" ) );
	setAttribute( Qt::WA_StyledBackground, true );
	setMinimumWidth( 240 );
	setSizePolicy( QSizePolicy::Preferred, QSizePolicy::Preferred );
	resize( 360, 640 );
	// PBRMaterialEditorQt's design tokens, by their skin names (skinVars in nifskope_ui.cpp),
	// so the inspector follows the Light theme like the main stylesheet
	setStyleSheet( lodhSkinSheet( QStringLiteral(
		"QWidget#LodhInspector { background: ${bgPanel}; border: 1px solid ${borderPanel}; border-radius: 6px; color: ${text}; font-family: \"Segoe UI\"; font-size: 9pt; }"
		"QWidget#LodhInspector:hover { border-color: ${borderHover}; }"
		"QWidget#LodhInspector QScrollArea { border: none; background: transparent; }"
		"QWidget#LodhInspector QWidget#ScrollBody { background: transparent; }"
		"QWidget#LodhInspector QFrame#Card { background: ${bgCard}; border: 1px solid ${borderCard}; border-radius: 3px; }"
		"QWidget#LodhInspector QLabel { background: transparent; color: ${text}; }"
		"QWidget#LodhInspector QLabel#SectionTitle { color: ${accent}; font-weight: 600; padding-bottom: 2px; border-bottom: 1px solid ${borderCard}; }"
		"QWidget#LodhInspector QLabel#Muted { color: ${textMuted}; }"
		"QWidget#LodhInspector QLabel#PathBadge { font-size: 8pt; font-weight: 600; padding: 2px 6px; border-radius: 2px; background: ${badgeOkBg}; color: ${badgeOkText}; }"
		"QWidget#LodhInspector QLabel#PathBadge[badgeKind=\"warn\"] { background: ${badgeWarnBg}; color: ${badgeWarnText}; }"
		"QWidget#LodhInspector QLabel#PathBadge[badgeKind=\"err\"] { background: ${badgeErrBg}; color: ${badgeErrText}; }"
		"QWidget#LodhInspector QLabel#VersionBadge { font-size: 8pt; font-weight: 600; padding: 2px 6px; border-radius: 2px; background: ${bgBtn}; color: ${badgeVersion}; }"
		"QWidget#LodhInspector QPushButton { background: ${bgBtn}; border: 1px solid ${borderBtn}; border-radius: 2px; min-height: 23px; padding: 1px 8px; color: ${text}; }"
		"QWidget#LodhInspector QPushButton:hover { background: ${bgBtnHover}; }"
		"QWidget#LodhInspector QPushButton:pressed { background: ${bgBtnDown}; }"
		"QWidget#LodhInspector QTreeWidget { background: ${bgCombo}; alternate-background-color: ${bgCard}; color: ${text}; border: 1px solid ${borderCard}; border-radius: 2px; outline: none; }"
		"QWidget#LodhInspector QTreeWidget::item { min-height: 22px; }"
		"QWidget#LodhInspector QTreeWidget::item:selected { background: ${bgActive}; color: #ffffff; }"
		"QWidget#LodhInspector QHeaderView::section { background: ${bgHeader}; color: ${textMuted}; border: none; border-right: 1px solid ${borderDim}; border-bottom: 1px solid ${borderDim}; padding: 3px 6px; }"
	) ) );

	auto * outer = new QVBoxLayout( this );
	outer->setContentsMargins( 0, 0, 0, 0 );
	outer->setSpacing( 0 );

	auto * scroll = new QScrollArea( this );
	scroll->setWidgetResizable( true );
	scroll->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	scroll->setFrameShape( QFrame::NoFrame );

	auto * body = new QWidget( scroll );
	body->setObjectName( QStringLiteral( "ScrollBody" ) );
	body->setMinimumWidth( 0 );
	body->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
	auto * root = new QVBoxLayout( body );
	root->setContentsMargins( 6, 6, 6, 6 );
	root->setSpacing( 6 );

	// ---- Card 1: Chunk Summary ----
	QVBoxLayout * sumLay = nullptr;
	QFrame * sumCard = makeCard( QStringLiteral( "HLOD Chunk Summary" ), sumLay );
	auto * badgeRow = new QHBoxLayout;
	badgeRow->setSpacing( 6 );
	m_badgeVer = new QLabel( QStringLiteral( "LODH v1" ), sumCard );
	m_badgeVer->setObjectName( QStringLiteral( "VersionBadge" ) );
	m_badgeCrc = new QLabel( QStringLiteral( "CRC-32 OK" ), sumCard );
	m_badgeCrc->setObjectName( QStringLiteral( "PathBadge" ) );
	badgeRow->addWidget( m_badgeVer );
	badgeRow->addWidget( m_badgeCrc );
	badgeRow->addStretch( 1 );
	sumLay->addLayout( badgeRow );

	auto * grid = new QGridLayout;
	grid->setHorizontalSpacing( 6 );
	grid->setVerticalSpacing( 3 );
	auto addRow = [&]( int r, const QString & key ) -> QLabel * {
		auto * k = new QLabel( key, sumCard );
		k->setObjectName( QStringLiteral( "Muted" ) );
		auto * v = new QLabel( QStringLiteral( "-" ), sumCard );
		v->setTextInteractionFlags( Qt::TextSelectableByMouse );
		v->setWordWrap( true );
		grid->addWidget( k, r, 0, Qt::AlignTop );
		grid->addWidget( v, r, 1, Qt::AlignTop );
		return v;
	};
	m_valWorld = addRow( 0, QStringLiteral( "Worldspace" ) );
	m_valTier = addRow( 1, QStringLiteral( "LOD Tier" ) );
	m_valChunk = addRow( 2, QStringLiteral( "Chunk (cx, cy)" ) );
	m_valSize = addRow( 3, QStringLiteral( "File Size" ) );
	m_valVerts = addRow( 4, QStringLiteral( "Vertices" ) );
	m_valTris = addRow( 5, QStringLiteral( "Triangles" ) );
	m_valGroups = addRow( 6, QStringLiteral( "Logical Groups" ) );
	m_valAabb = addRow( 7, QStringLiteral( "World AABB" ) );
	grid->setColumnStretch( 1, 1 );
	sumLay->addLayout( grid );
	root->addWidget( sumCard );

	// ---- Card 2: Logical Groups (LodhGroup) ----
	QVBoxLayout * grpLay = nullptr;
	QFrame * grpCard = makeCard( QStringLiteral( "Logical Groups (LodhGroup)" ), grpLay );

	auto * btnRow = new QHBoxLayout;
	btnRow->setSpacing( 6 );
	m_btnShowAll = new QPushButton( QStringLiteral( "Show All" ), grpCard );
	m_btnHideXesp = new QPushButton( QStringLiteral( "Hide XESP" ), grpCard );
	btnRow->addWidget( m_btnShowAll );
	btnRow->addWidget( m_btnHideXesp );
	btnRow->addStretch( 1 );
	grpLay->addLayout( btnRow );

	m_groupTree = new QTreeWidget( grpCard );
	m_groupTree->setColumnCount( 3 );
	m_groupTree->setHeaderLabels( { QStringLiteral( "Group" ), QStringLiteral( "Triangles" ), QStringLiteral( "Radius" ) } );
	m_groupTree->setRootIsDecorated( false );
	m_groupTree->setAlternatingRowColors( true );
	m_groupTree->setUniformRowHeights( true );
	m_groupTree->setMinimumHeight( 110 );
	m_groupTree->setMaximumHeight( 220 );
	m_groupTree->setHeaderHidden( false );
	m_groupTree->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	m_groupTree->header()->setMinimumSectionSize( 36 );
	m_groupTree->header()->setStretchLastSection( false );
	m_groupTree->header()->setSectionResizeMode( 0, QHeaderView::Stretch );
	m_groupTree->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents );
	m_groupTree->header()->setSectionResizeMode( 2, QHeaderView::ResizeToContents );
	grpLay->addWidget( m_groupTree );
	root->addWidget( grpCard );

	// ---- Card 3: Material & Baked Atlases ----
	QVBoxLayout * matLay = nullptr;
	QFrame * matCard = makeCard( QStringLiteral( "Material & Baked Atlases" ), matLay );

	auto * pbrmRow = new QHBoxLayout;
	pbrmRow->setSpacing( 6 );
	m_pbrmName = new ElidedLabel( QStringLiteral( "-" ), matCard );
	m_pbrmName->setTextInteractionFlags( Qt::TextSelectableByMouse );
	m_pbrmName->setWordWrap( false );
	m_pbrmBadge = new QLabel( QStringLiteral( "Absent" ), matCard );
	m_pbrmBadge->setObjectName( QStringLiteral( "PathBadge" ) );
	pbrmRow->addWidget( m_pbrmName, 1 );
	pbrmRow->addWidget( m_pbrmBadge );
	matLay->addLayout( pbrmRow );

	m_texTree = new QTreeWidget( matCard );
	m_texTree->setColumnCount( 4 );
	m_texTree->setHeaderLabels( { QStringLiteral( "Map" ), QStringLiteral( "Res" ), QStringLiteral( "Format" ), QStringLiteral( "Size" ) } );
	m_texTree->setRootIsDecorated( false );
	m_texTree->setAlternatingRowColors( true );
	m_texTree->setUniformRowHeights( true );
	m_texTree->setMinimumHeight( 125 );
	m_texTree->setMaximumHeight( 160 );
	m_texTree->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
	m_texTree->header()->setMinimumSectionSize( 32 );
	m_texTree->header()->setStretchLastSection( false );
	m_texTree->header()->setSectionResizeMode( 0, QHeaderView::ResizeToContents );
	m_texTree->header()->setSectionResizeMode( 1, QHeaderView::ResizeToContents );
	m_texTree->header()->setSectionResizeMode( 2, QHeaderView::Stretch );
	m_texTree->header()->setSectionResizeMode( 3, QHeaderView::ResizeToContents );
	matLay->addWidget( m_texTree );
	root->addWidget( matCard );

	root->addStretch( 1 );
	scroll->setWidget( body );
	outer->addWidget( scroll );

	QObject::connect( m_groupTree, &QTreeWidget::itemChanged, this,
		[this]( QTreeWidgetItem * item, int col ) { onGroupItemChanged( item, col ); } );
	QObject::connect( m_btnShowAll, &QPushButton::clicked, this,
		[this]() { setAllGroupsVisible( true, true ); } );
	QObject::connect( m_btnHideXesp, &QPushButton::clicked, this,
		[this]() { setAllGroupsVisible( true, false ); } );
}

void LodhInspectorWidget::setRedrawCallback( std::function<void()> cb )
{
	m_redrawCb = std::move( cb );
}

void LodhInspectorWidget::clear()
{
	m_populating = true;
	m_nif = nullptr;
	m_valWorld->setText( QStringLiteral( "-" ) );
	m_valTier->setText( QStringLiteral( "-" ) );
	m_valChunk->setText( QStringLiteral( "-" ) );
	m_valSize->setText( QStringLiteral( "-" ) );
	m_valVerts->setText( QStringLiteral( "-" ) );
	m_valTris->setText( QStringLiteral( "-" ) );
	m_valGroups->setText( QStringLiteral( "-" ) );
	m_valAabb->setText( QStringLiteral( "-" ) );
	m_groupTree->clear();
	m_texTree->clear();
	m_pbrmName->setText( QStringLiteral( "-" ) );
	m_pbrmBadge->setText( QStringLiteral( "None" ) );
	m_pbrmBadge->setProperty( "badgeKind", QStringLiteral( "warn" ) );
	m_populating = false;
}

bool LodhInspectorWidget::loadLodh( const QString & filePath, NifModel * nif )
{
	clear();
	m_nif = nif;

	LodhChunkData chunk;
	QString err;
	if ( !lodhRead( filePath, chunk, &err ) ) {
		m_badgeCrc->setText( QStringLiteral( "CRC/READ ERR" ) );
		m_badgeCrc->setProperty( "badgeKind", QStringLiteral( "err" ) );
		m_badgeCrc->style()->unpolish( m_badgeCrc );
		m_badgeCrc->style()->polish( m_badgeCrc );
		m_valWorld->setText( err );
		return false;
	}

	const QFileInfo fi( filePath );
	const QString lodhDir = fi.absolutePath();
	const QString wsLabel = chunk.worldEdid.isEmpty() ? fi.completeBaseName() : chunk.worldEdid;

	m_badgeVer->setText( QStringLiteral( "LODH v%1" ).arg( kLodhVersion ) );
	m_badgeCrc->setText( QStringLiteral( "Dual CRC-32 OK" ) );
	m_badgeCrc->setProperty( "badgeKind", QString() );
	m_badgeCrc->style()->unpolish( m_badgeCrc );
	m_badgeCrc->style()->polish( m_badgeCrc );

	m_valWorld->setText( wsLabel );
	m_valTier->setText( QStringLiteral( "LOD%1 (dim %1)" ).arg( chunk.dim ) );
	m_valChunk->setText( QStringLiteral( "(%1, %2)" ).arg( chunk.cx ).arg( chunk.cy ) );
	m_valSize->setText( formatMb( fi.size() ) );
	m_valVerts->setText( formatInt( qulonglong( chunk.vertices.size() ) ) );
	m_valTris->setText( formatInt( qulonglong( chunk.indices.size() / 3u ) ) );
	m_valGroups->setText( formatInt( qulonglong( chunk.groups.size() ) ) );

	const float wMinX = chunk.aabbMin[0] + chunk.chunkOrigin[0];
	const float wMinY = chunk.aabbMin[1] + chunk.chunkOrigin[1];
	const float wMinZ = chunk.aabbMin[2] + chunk.chunkOrigin[2];
	const float wMaxX = chunk.aabbMax[0] + chunk.chunkOrigin[0];
	const float wMaxY = chunk.aabbMax[1] + chunk.chunkOrigin[1];
	const float wMaxZ = chunk.aabbMax[2] + chunk.chunkOrigin[2];
	m_valAabb->setText( QStringLiteral( "(%1, %2, %3) -> (%4, %5, %6)" )
		.arg( wMinX, 0, 'f', 0 ).arg( wMinY, 0, 'f', 0 ).arg( wMinZ, 0, 'f', 0 )
		.arg( wMaxX, 0, 'f', 0 ).arg( wMaxY, 0, 'f', 0 ).arg( wMaxZ, 0, 'f', 0 ) );

	// ---- Populate Logical Groups ----
	m_populating = true;
	for ( const LodhGroup & grp : chunk.groups ) {
		const bool isXesp = ( grp.xespKey != 0u );
		const quint32 formId = quint32( grp.xespKey >> 1 );
		const bool inv = ( grp.xespKey & 1u ) != 0u;
		const QString label = isXesp
			? ( inv
				? QStringLiteral( "XESP %1 [inv]" ).arg( formId, 8, 16, QLatin1Char( '0' ) ).toUpper()
				: QStringLiteral( "XESP %1" ).arg( formId, 8, 16, QLatin1Char( '0' ) ).toUpper() )
			: QStringLiteral( "Static" );
		const QString shapeName = isXesp
			? QStringLiteral( "xesp_%1_%2" ).arg( formId, 8, 16, QLatin1Char( '0' ) ).arg( inv ? 1 : 0 )
			: QStringLiteral( "%1_L%2_%3_%4" ).arg( wsLabel ).arg( chunk.dim ).arg( chunk.cx ).arg( chunk.cy );

		auto * it = new QTreeWidgetItem( m_groupTree );
		it->setText( 0, label );
		it->setText( 1, formatInt( qulonglong( grp.indexCount / 3u ) ) );
		it->setText( 2, formatRadius( double( grp.boundSphere[3] ) ) );
		it->setTextAlignment( 1, Qt::AlignRight | Qt::AlignVCenter );
		it->setTextAlignment( 2, Qt::AlignRight | Qt::AlignVCenter );
		it->setFlags( it->flags() | Qt::ItemIsUserCheckable );
		it->setCheckState( 0, Qt::Checked );
		it->setData( 0, kShapeNameRole, shapeName );
		it->setData( 0, kIsXespRole, isXesp );
	}
	m_populating = false;

	// ---- Populate Material & Baked Atlases ----
	const QString pbrmAbs = resolveSiblingAsset( lodhDir, chunk.pbrmPath,
		fi.completeBaseName() + QStringLiteral( ".pbrm" ) );
	if ( !pbrmAbs.isEmpty() ) {
		const QString pbrmFile = QFileInfo( pbrmAbs ).fileName();
		m_pbrmName->setText( pbrmFile );
		m_pbrmName->setToolTip( pbrmAbs );
		m_pbrmBadge->setText( QStringLiteral( "PBRM v6" ) );
		m_pbrmBadge->setProperty( "badgeKind", QString() );
	} else {
		m_pbrmName->setText( QStringLiteral( "(none)" ) );
		m_pbrmName->setToolTip( QString() );
		m_pbrmBadge->setText( QStringLiteral( "Absent" ) );
		m_pbrmBadge->setProperty( "badgeKind", QStringLiteral( "warn" ) );
	}
	m_pbrmBadge->style()->unpolish( m_pbrmBadge );
	m_pbrmBadge->style()->polish( m_pbrmBadge );

	struct MapEntry { const char * label; const char * fullName; QString path; };
	const MapEntry maps[4] = {
		{ "_d", "BaseColor (_d)", chunk.diffPath },
		{ "_n", "Normal+Bent (_n)", chunk.nrmPath },
		{ "RMAO", "RMAOS (_rmaos)", chunk.rmaosPath },
		{ "_e", "Emissive (_e)", chunk.emisPath },
	};
	for ( const MapEntry & me : maps ) {
		const QString abs = resolveSiblingAsset( lodhDir, me.path );
		const DdsHeaderInfo dds = probeDdsHeader( abs );
		auto * it = new QTreeWidgetItem( m_texTree );
		it->setText( 0, QLatin1String( me.label ) );
		if ( dds.valid ) {
			it->setText( 1, QStringLiteral( "%1\u00D7%2" ).arg( dds.width ).arg( dds.height ) );
			it->setText( 2, dds.format );
			it->setText( 3, formatMb( dds.fileBytes ) );
			it->setToolTip( 0, QStringLiteral( "%1\n%2" ).arg( QLatin1String( me.fullName ), abs ) );
		} else {
			it->setText( 1, QStringLiteral( "-" ) );
			it->setText( 2, me.path.isEmpty() ? QStringLiteral( "Absent" ) : QStringLiteral( "Missing" ) );
			it->setText( 3, QStringLiteral( "-" ) );
			it->setToolTip( 0, QLatin1String( me.fullName ) );
		}
		it->setTextAlignment( 1, Qt::AlignRight | Qt::AlignVCenter );
		it->setTextAlignment( 3, Qt::AlignRight | Qt::AlignVCenter );
	}

	return true;
}

void LodhInspectorWidget::onGroupItemChanged( QTreeWidgetItem * item, int column )
{
	if ( m_populating || !item || column != 0 )
		return;
	const QString shapeName = item->data( 0, kShapeNameRole ).toString();
	const bool visible = ( item->checkState( 0 ) == Qt::Checked );
	setGroupVisibility( shapeName, visible );
}

void LodhInspectorWidget::setGroupVisibility( const QString & shapeName, bool visible )
{
	if ( !m_nif || shapeName.isEmpty() )
		return;
	const int nBlocks = m_nif->getBlockCount();
	bool changed = false;
	for ( int b = 0; b < nBlocks; b++ ) {
		const QModelIndex iBlk = m_nif->getBlockIndex( b );
		if ( !iBlk.isValid() || !m_nif->isNiBlock( iBlk, QStringLiteral( "BSTriShape" ) ) )
			continue;
		if ( m_nif->get<QString>( iBlk, "Name" ) != shapeName )
			continue;
		const quint32 flags = m_nif->get<quint32>( iBlk, "Flags" );
		const quint32 nextFlags = visible ? ( flags & ~1u ) : ( flags | 1u );
		if ( nextFlags != flags ) {
			m_nif->set<quint32>( iBlk, "Flags", nextFlags );
			changed = true;
		}
	}
	if ( changed && m_redrawCb )
		m_redrawCb();
}

void LodhInspectorWidget::setAllGroupsVisible( bool showStatic, bool showXesp )
{
	if ( !m_groupTree )
		return;
	m_populating = true;
	const int cnt = m_groupTree->topLevelItemCount();
	for ( int i = 0; i < cnt; i++ ) {
		QTreeWidgetItem * it = m_groupTree->topLevelItem( i );
		const bool isXesp = it->data( 0, kIsXespRole ).toBool();
		const bool vis = isXesp ? showXesp : showStatic;
		it->setCheckState( 0, vis ? Qt::Checked : Qt::Unchecked );
		setGroupVisibility( it->data( 0, kShapeNameRole ).toString(), vis );
	}
	m_populating = false;
}
