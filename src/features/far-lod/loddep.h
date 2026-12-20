#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <utility>
#include <vector>

struct LodoLibrary;
struct LodiHeader;
struct LodiTable;

/*! Wave 294 (#3): Incremental Mod-Aware Dirty-Cell Dependency Manifest (`.loddep` v1)
 *  UE5 DDC / Frostbite style:
 *   - Records per-cell `(landHash, refrHash, meshHash)` across the worldspace
 *   - Diffing an old vs new manifest identifies the exact 2-4 dirty cells touched by a
 *     settlement or building mod edit for seconds-long delta patching instead of full rebakes. */

struct LodCellDepManifest {
	FsLod::CellDepHeader header{};
	std::vector<FsLod::CellDepRecord> cells; //!< sorted by (cellY, cellX)
};

struct LodDirtyCellDiff {
	std::vector<std::pair<qint16, qint16>> addedCells;
	std::vector<std::pair<qint16, qint16>> removedCells;
	std::vector<std::pair<qint16, qint16>> modifiedCells;
	quint32 unchangedCells = 0;

	size_t totalDirty() const { return addedCells.size() + removedCells.size() + modifiedCells.size(); }
};

//! Build a `.loddep` v1 per-cell dependency manifest from `.lodl` + `.lodo` + `.lodi`.
bool lodDepBuildManifest( const QString & lodlPath, const LodoLibrary * optLodo, const LodiTable * optLodi,
	LodCellDepManifest & outManifest, QString * errorOut = nullptr, const LodiHeader * optLodiHdr = nullptr );

//! Diff two manifests to identify the exact dirty cells needing incremental delta rebake.
LodDirtyCellDiff lodDepDiffCells( const LodCellDepManifest & oldMan, const LodCellDepManifest & newMan );

//! Serialize / validate `.loddep` v1 manifest.
bool lodDepWrite( const QString & outPath, const LodCellDepManifest & man, QString * errorOut = nullptr );
bool lodDepRead( const QString & inPath, LodCellDepManifest & outMan, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodDepRunSelfTest( QString & logOut );
