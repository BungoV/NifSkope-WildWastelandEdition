#ifndef LODHINSPECTOR_H
#define LODHINSPECTOR_H

#include <QString>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;
class NifModel;

/*! Wave 160C: Native `.lodh` Inspector panel styled with PBRM Editor design tokens.
 *  Displays chunk metadata, interactive per-LodhGroup visibility toggles, and
 *  sibling `.pbrm` / DDS atlas format & resolution details when a `.lodh` is open. */
class LodhInspectorWidget final : public QWidget
{
public:
	explicit LodhInspectorWidget( QWidget * parent = nullptr );

	void setRedrawCallback( std::function<void()> cb );
	bool loadLodh( const QString & filePath, NifModel * nif );
	void clear();

private:
	void onGroupItemChanged( QTreeWidgetItem * item, int column );
	void setGroupVisibility( const QString & shapeName, bool visible );
	void setAllGroupsVisible( bool showStatic, bool showXesp );

	NifModel * m_nif = nullptr;
	std::function<void()> m_redrawCb;
	bool m_populating = false;

	// Card 1: Chunk summary
	QLabel * m_badgeVer = nullptr;
	QLabel * m_badgeCrc = nullptr;
	QLabel * m_valWorld = nullptr;
	QLabel * m_valTier = nullptr;
	QLabel * m_valChunk = nullptr;
	QLabel * m_valSize = nullptr;
	QLabel * m_valVerts = nullptr;
	QLabel * m_valTris = nullptr;
	QLabel * m_valGroups = nullptr;
	QLabel * m_valAabb = nullptr;

	// Card 2: Logical groups
	QTreeWidget * m_groupTree = nullptr;
	QPushButton * m_btnShowAll = nullptr;
	QPushButton * m_btnHideXesp = nullptr;

	// Card 3: Material & baked atlases
	QLabel * m_pbrmName = nullptr;
	QLabel * m_pbrmBadge = nullptr;
	QTreeWidget * m_texTree = nullptr;
};

#endif // LODHINSPECTOR_H
