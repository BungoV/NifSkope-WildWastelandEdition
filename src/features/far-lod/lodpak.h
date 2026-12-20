#pragma once

#include "include/fslod_format.h"

#include <QByteArray>
#include <QString>
#include <QtGlobal>
#include <vector>

/*! Wave 295: Single-File 4096-Aligned LOD Archive (`.lodpak` v1)
 *  - Consolidates loose LOD files into 1 file handle (eliminates MO2 USVFS loose-file overhead)
 *  - Every entry is 4096-byte sector aligned for zero-copy `CreateFileMapping` / DirectStorage
 *  - Supports split Geometry/Sidecars (`Commonwealth.lodpak`) vs Textures (`Commonwealth_Textures.lodpak`)
 *  - Layered resolution priority: `Loose file on disk > Delta overlay .lodpak > Base .lodpak`
 *    so partial/mod rebakes never rewrite untouched base or texture archives. */

enum class LodPakFilter {
	GeometryAndSidecars, //!< .lodl/.lodo/.lodi/.lodml/.lodocc/.lodgeo/.loderr/.lodprb/.lodsdf/.lodem/.loddep/.lodmt/.lodds/.lodm
	TexturesOnly,        //!< .dds sheets (e.g. Commonwealth_Textures.lodpak)
	AllFiles             //!< everything in the worldspace directory (excluding *.lodpak itself)
};

struct LodPakBuildStats {
	quint32 fileCount = 0;
	quint64 rawPayloadBytes = 0;
	quint64 archiveBytes = 0;
};

//! Canonical 64-bit FNV-1a hash of a normalized (lowercased, forward-slash) relative path.
quint64 lodPakHashPath( const QString & relPath );

//! Build a 4096-byte aligned `.lodpak` v1 archive from `sourceDir` using `filter`.
bool lodPakBuildFromDir( const QString & sourceDir, const QString & outPath,
	LodPakFilter filter, bool isDeltaOverlay = false,
	LodPakBuildStats * statsOut = nullptr, QString * errorOut = nullptr );

//! Safely move loose files that are verified present inside `archivePath` into `<sourceDir>/_loose_backup/`
//! (never hard-deletes) so MO2 USVFS sees only the single `.lodpak` archive. Returns count moved, or -1 on error.
int lodPakMovePackedLooseToBackup( const QString & sourceDir, const QString & archivePath,
	QString * errorOut = nullptr );

//! Build a `.lodpak` v1 archive directly from an explicit list of `(relPath, bytes)` pairs.
bool lodPakWriteEntries( const QString & outPath,
	const std::vector<std::pair<QString, QByteArray>> & items,
	quint32 headerFlags, LodPakBuildStats * statsOut = nullptr, QString * errorOut = nullptr );

//! Open & validate one `.lodpak` v1 TOC (fast: reads only header + sorted entry table + names).
struct LodPakArchive {
	QString filePath;
	FsLod::LodPakHeader header{};
	std::vector<FsLod::LodPakEntry> entries;
	QByteArray nameTable;

	bool open( const QString & path, QString * errorOut = nullptr );
	const FsLod::LodPakEntry * find( const QString & relPath ) const;
	bool readEntry( const QString & relPath, QByteArray & outBytes, QString * errorOut = nullptr ) const;
};

//! Layered resolver: `looseDir` (highest priority) -> `deltaPak` -> `basePak` (lowest priority).
class LodPakMount {
public:
	bool mountBase( const QString & basePakPath, QString * errorOut = nullptr );
	bool mountDelta( const QString & deltaPakPath, QString * errorOut = nullptr );
	void setLooseOverrideDir( const QString & dirPath );

	//! Read `relPath` from the highest-priority layer (loose > delta > base).
	//! `sourceLayerOut` (optional) receives `"loose"`, `"delta"`, or `"base"`.
	bool readFile( const QString & relPath, QByteArray & outBytes,
		QString * sourceLayerOut = nullptr, QString * errorOut = nullptr ) const;

private:
	LodPakArchive m_base;
	LodPakArchive m_delta;
	QString m_looseDir;
	bool m_hasBase = false;
	bool m_hasDelta = false;
};

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodPakRunSelfTest( QString & logOut );
