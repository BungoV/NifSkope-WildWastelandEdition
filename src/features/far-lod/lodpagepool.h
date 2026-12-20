#pragma once

#include <QString>
#include <QtGlobal>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/*! Bounded 64 KiB VRAM page-pool LRU manager (FO4CS LOD Plan §10.2 #3).
 *  Mirrors Garden-Engine's MeshletPageLru contract for FusionSkope's native Vulkan
 *  viewport: fixed 65,536 B pages, configurable 16..2047 MiB pool (default 256 MiB),
 *  per-frame upload time budget (default 2.0 ms), pinned coarsest root pages, and a
 *  GPU-readable pageStateTable (Unresident / Resident / Pending) so the cluster cull
 *  compute shader holds coarser parent cuts while fine pages stream in. */

enum class LodPageState : quint32 {
	Unresident = 0u,
	Resident = 1u,
	Pending = 2u
};

struct LodPagePoolConfig {
	static constexpr int kPageSizeBytes = 65536;
	static constexpr int kDefaultPoolMb = 256;
	static constexpr int kMinPoolMb = 16;
	static constexpr int kMaxPoolMb = 2047;
	static constexpr double kDefaultUploadBudgetMs = 2.0;
	static constexpr double kMinUploadBudgetMs = 0.1;
	static constexpr double kMaxUploadBudgetMs = 16.0;

	int poolMb = kDefaultPoolMb;
	double uploadBudgetMs = kDefaultUploadBudgetMs;

	int pageCapacity() const
	{
		const int mb = ( poolMb < kMinPoolMb ) ? kMinPoolMb : ( poolMb > kMaxPoolMb ? kMaxPoolMb : poolMb );
		return ( mb * 1024 ) / ( kPageSizeBytes / 1024 );
	}
};

class LodPagePoolLru {
public:
	explicit LodPagePoolLru( int capacity );

	int capacity() const { return int( m_slots.size() ); }
	int residentCount() const { return int( m_pageToSlot.size() ); }
	int pendingCount() const { return int( m_pendingPages.size() ); }

	LodPageState stateOf( int pageId ) const;
	bool tryGetSlot( int pageId, int & slotOut ) const;
	void touch( int pageId, quint64 frameIndex );
	bool markPending( int pageId );

	//! Acquire a slot for `pageId` (reusing existing, taking a free slot, or evicting oldest unpinned LRU victim).
	bool tryAcquireSlot( int pageId, quint64 frameIndex, bool pinned, int & slotOut, int & evictedPageOut );
	bool evict( int pageId );

	//! Populate GPU-readable pageStateTable (1 uint32 per pageId: Unresident=0, Resident=1, Pending=2).
	void copyStateTable( std::vector<quint32> & dst ) const;

	//! Frame upload budget helpers (default 2.0 ms/frame).
	void beginFrameUpload( double budgetMs = LodPagePoolConfig::kDefaultUploadBudgetMs );
	bool canUploadMore() const { return m_usedUploadMs < m_frameBudgetMs; }
	void recordUploadMs( double elapsedMs ) { m_usedUploadMs += elapsedMs; }
	double usedUploadMs() const { return m_usedUploadMs; }

private:
	struct SlotEntry {
		int pageId = -1;
		quint64 lastUsedFrame = 0;
		bool occupied = false;
		bool pinned = false;
	};

	int findFreeSlot() const;
	int findLruVictimSlot() const;
	void assignSlot( int slot, int pageId, quint64 frameIndex, bool pinned );

	std::vector<SlotEntry> m_slots;
	std::unordered_map<int, int> m_pageToSlot;
	std::unordered_set<int> m_pendingPages;
	double m_frameBudgetMs = LodPagePoolConfig::kDefaultUploadBudgetMs;
	double m_usedUploadMs = 0.0;
};

//! Phase B (§10.2 #1/#3): deterministic 64 KiB page assignment for `.lodo` Cluster DAG nodes.
struct LodClusterPageInput {
	quint32 clusterBytes = 0;       //!< quantized vertex + index byte size of this cluster
	quint32 parentCluster = 0xFFFFFFFFu; //!< parent cluster index (0xFFFFFFFF = root)
};

struct LodClusterPageAssignment {
	std::vector<quint32> selfPageId;  //!< 64 KiB page index owning each cluster
	std::vector<quint32> childPageId; //!< finest child page index (0xFFFFFFFF = leaf / same page)
	int pageCount = 0;
};

LodClusterPageAssignment lodAssignClusterPages( const std::vector<LodClusterPageInput> & clusters,
	int pageSizeBytes = LodPagePoolConfig::kPageSizeBytes );

//! Self-test gate (invoked via pagepool-selftest). Returns 0 on PASS, 1 on FAIL.
int lodPagePoolRunSelfTest( QString & logOut );
