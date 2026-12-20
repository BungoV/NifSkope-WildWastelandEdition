#pragma once

#include "lodofile.h"

#include <QString>
#include <QtGlobal>
#include <vector>

/*! Content-addressed on-disk mesh ladder cache (Wave 288):
 *  Hashes source mesh geometry + ladder build knobs (FNV-1a 64) so incremental
 *  modded `--native-ladder` re-bakes load unchanged vanilla/DLC mesh ladders
 *  directly from disk (CRC32-verified, byte-identical to a cold simplify). */

constexpr quint32 LOD_LADDER_CACHE_MAGIC = 0x43444C4CU; // 'L','L','D','C'
constexpr quint32 LOD_LADDER_CACHE_VERSION = 1;

struct LodLadderCacheEntry {
	quint64 contentHash = 0;
	LodoMesh meshMeta{};
	std::vector<LodoCluster> clusters;
	std::vector<LodoClusterLod> clusterLods;
	std::vector<quint8> localIndices;
	std::vector<LodoVertex> vertices;
	std::vector<quint32> colours;
};

//! Compute deterministic FNV-1a 64 key over source model path + vertex/index bytes + ladder knobs.
quint64 lodLadderCacheComputeKey( const QString & modelPath,
	const void * srcVertBytes, size_t srcVertLen,
	const void * srcIdxBytes, size_t srcIdxLen,
	bool ladderFoliage, float silhouetteMin, quint8 ladderGroup );

//! Save a CRC32-verified ladder cache entry to `<cacheDir>/<16-hex-key>.lldc`.
bool lodLadderCacheSave( const QString & cacheDir, const LodLadderCacheEntry & entry, QString * errorOut = nullptr );

//! Load and CRC32-verify a ladder cache entry from `<cacheDir>/<16-hex-key>.lldc`.
//! Returns false on miss or corruption (never trusts stale/tampered bytes).
bool lodLadderCacheLoad( const QString & cacheDir, quint64 contentHash, LodLadderCacheEntry & entryOut, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodLadderCacheRunSelfTest( QString & logOut );
