#pragma once

#include "include/fslod_format.h"

#include <QByteArray>
#include <QString>
#include <QtGlobal>
#include <vector>

/*! Wave 297: Unified 3-File Tagged-Section Container Architecture (`.fslod` v1)
 *  Consolidates 12+ loose sidecar extensions into 3 logical 4096-aligned worldspace files
 *  with ONE unified section reader for `F4FS.dll` and ZERO duplicate 16-tri vertex storage:
 *    1) `<ws>.world.fslod`  — `LODL` + `LERR` + `LSDF` + `LPRB`
 *    2) `<ws>.geom.fslod`   — `LOMD` (compact materials/bases metadata) + `MSLT` (.lodml v3) + optional `LGEO`
 *    3) `<ws>.place.fslod`  — `LODI` + `LOCC` + `LOEM` + `LDEP` */

class LodTaggedBundle {
public:
	FsLod::TaggedBundleHeader header{};
	std::vector<FsLod::TaggedSectionEntry> sections;
	QString filePath;

	//! Writer helpers
	void clear( quint32 bundleKind );
	void addSection( quint32 tag4cc, const QByteArray & payload, quint32 flags = 0u );
	bool write( const QString & outPath, QString * errorOut = nullptr );

	//! Reader helpers (fast: reads only header + section table)
	bool open( const QString & inPath, QString * errorOut = nullptr );
	const FsLod::TaggedSectionEntry * findSection( quint32 tag4cc ) const;
	bool readSection( quint32 tag4cc, QByteArray & outBytes, QString * errorOut = nullptr ) const;

private:
	struct PendingSection {
		quint32 tag = 0;
		quint32 flags = 0;
		QByteArray bytes;
	};
	std::vector<PendingSection> m_pending;
};

struct LodConsolidateStats {
	quint64 worldFileBytes = 0;
	quint64 geomFileBytes = 0;
	quint64 placeFileBytes = 0;
	quint64 legacyTotalBytes = 0;
	quint32 worldSections = 0;
	quint32 geomSections = 0;
	quint32 placeSections = 0;
};

//! Consolidate a worldspace directory's `.lodl`/`.lodo`/`.lodi` + sidecars (plus optional extra
//! sidecar dir `optSidecarDir`) into the 3 clean `.fslod` files inside `outDir`.
bool lodConsolidateWorldspace( const QString & worldDir, const QString & edid,
	const QString & outDir, const QString & optSidecarDir = QString(),
	LodConsolidateStats * statsOut = nullptr, QString * errorOut = nullptr );

//! Safely move legacy `.lodj` and `.BTO.manifest.txt` chunk scratch files out of `worldDir`
//! into `<worldDir>/_legacy_backup/` to reduce MO2 USVFS file handles (never hard-deletes).
bool lodSweepLegacyScratchToBackup( const QString & worldDir, const QString & edid,
	quint32 * movedCountOut = nullptr, quint64 * movedBytesOut = nullptr, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodBundleRunSelfTest( QString & logOut );
