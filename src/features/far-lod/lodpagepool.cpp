#include "lodpagepool.h"

#include <algorithm>
#include <limits>

LodPagePoolLru::LodPagePoolLru( int capacity )
	: m_slots( size_t( std::max( 1, capacity ) ) )
{
}

LodPageState LodPagePoolLru::stateOf( int pageId ) const
{
	if ( pageId < 0 )
		return LodPageState::Unresident;
	if ( m_pageToSlot.find( pageId ) != m_pageToSlot.end() )
		return LodPageState::Resident;
	if ( m_pendingPages.find( pageId ) != m_pendingPages.end() )
		return LodPageState::Pending;
	return LodPageState::Unresident;
}

bool LodPagePoolLru::tryGetSlot( int pageId, int & slotOut ) const
{
	auto it = m_pageToSlot.find( pageId );
	if ( it == m_pageToSlot.end() )
		return false;
	slotOut = it->second;
	return true;
}

void LodPagePoolLru::touch( int pageId, quint64 frameIndex )
{
	auto it = m_pageToSlot.find( pageId );
	if ( it != m_pageToSlot.end() )
		m_slots[size_t( it->second )].lastUsedFrame = frameIndex;
}

bool LodPagePoolLru::markPending( int pageId )
{
	if ( pageId < 0 || m_pageToSlot.find( pageId ) != m_pageToSlot.end() )
		return false;
	return m_pendingPages.insert( pageId ).second;
}

int LodPagePoolLru::findFreeSlot() const
{
	for ( int i = 0; i < int( m_slots.size() ); i++ ) {
		if ( !m_slots[size_t( i )].occupied )
			return i;
	}
	return -1;
}

int LodPagePoolLru::findLruVictimSlot() const
{
	int best = -1;
	quint64 oldest = std::numeric_limits<quint64>::max();
	for ( int i = 0; i < int( m_slots.size() ); i++ ) {
		const SlotEntry & s = m_slots[size_t( i )];
		if ( !s.occupied || s.pinned )
			continue;
		if ( s.lastUsedFrame < oldest ) {
			oldest = s.lastUsedFrame;
			best = i;
		}
	}
	return best;
}

void LodPagePoolLru::assignSlot( int slot, int pageId, quint64 frameIndex, bool pinned )
{
	m_pendingPages.erase( pageId );
	SlotEntry & s = m_slots[size_t( slot )];
	s.pageId = pageId;
	s.lastUsedFrame = frameIndex;
	s.occupied = true;
	s.pinned = pinned;
	m_pageToSlot[pageId] = slot;
}

bool LodPagePoolLru::tryAcquireSlot( int pageId, quint64 frameIndex, bool pinned, int & slotOut, int & evictedPageOut )
{
	evictedPageOut = -1;
	if ( pageId < 0 ) {
		slotOut = -1;
		return false;
	}
	auto it = m_pageToSlot.find( pageId );
	if ( it != m_pageToSlot.end() ) {
		SlotEntry & s = m_slots[size_t( it->second )];
		s.lastUsedFrame = frameIndex;
		if ( pinned ) s.pinned = true;
		m_pendingPages.erase( pageId );
		slotOut = it->second;
		return true;
	}

	const int freeSlot = findFreeSlot();
	if ( freeSlot >= 0 ) {
		assignSlot( freeSlot, pageId, frameIndex, pinned );
		slotOut = freeSlot;
		return true;
	}

	const int victim = findLruVictimSlot();
	if ( victim < 0 ) {
		slotOut = -1;
		return false;
	}

	evictedPageOut = m_slots[size_t( victim )].pageId;
	m_pageToSlot.erase( evictedPageOut );
	assignSlot( victim, pageId, frameIndex, pinned );
	slotOut = victim;
	return true;
}

bool LodPagePoolLru::evict( int pageId )
{
	m_pendingPages.erase( pageId );
	auto it = m_pageToSlot.find( pageId );
	if ( it == m_pageToSlot.end() )
		return false;
	const int slot = it->second;
	m_pageToSlot.erase( it );
	m_slots[size_t( slot )] = SlotEntry();
	return true;
}

void LodPagePoolLru::copyStateTable( std::vector<quint32> & dst ) const
{
	std::fill( dst.begin(), dst.end(), quint32( LodPageState::Unresident ) );
	for ( int pid : m_pendingPages ) {
		if ( pid >= 0 && size_t( pid ) < dst.size() )
			dst[size_t( pid )] = quint32( LodPageState::Pending );
	}
	for ( const auto & kv : m_pageToSlot ) {
		if ( kv.first >= 0 && size_t( kv.first ) < dst.size() )
			dst[size_t( kv.first )] = quint32( LodPageState::Resident );
	}
}

void LodPagePoolLru::beginFrameUpload( double budgetMs )
{
	m_frameBudgetMs = std::clamp( budgetMs, LodPagePoolConfig::kMinUploadBudgetMs, LodPagePoolConfig::kMaxUploadBudgetMs );
	m_usedUploadMs = 0.0;
}

LodClusterPageAssignment lodAssignClusterPages( const std::vector<LodClusterPageInput> & clusters, int pageSizeBytes )
{
	LodClusterPageAssignment out;
	const size_t n = clusters.size();
	if ( n == 0 )
		return out;
	const quint32 cap = quint32( std::max( 4096, pageSizeBytes ) );
	out.selfPageId.assign( n, 0u );
	out.childPageId.assign( n, 0xFFFFFFFFu );

	quint32 curPage = 0u;
	quint32 curBytes = 0u;
	for ( size_t i = 0; i < n; i++ ) {
		const quint32 sz = std::max<quint32>( 64u, clusters[i].clusterBytes );
		if ( curBytes > 0u && curBytes + sz > cap ) {
			curPage++;
			curBytes = 0u;
		}
		out.selfPageId[i] = curPage;
		curBytes += sz;
	}
	out.pageCount = int( curPage + 1u );

	// Propagate child -> parent page dependency so parent holds cut if child page is Pending/Unresident
	for ( size_t i = 0; i < n; i++ ) {
		const quint32 p = clusters[i].parentCluster;
		if ( p < n && out.selfPageId[p] != out.selfPageId[i] )
			out.childPageId[p] = out.selfPageId[i];
	}
	return out;
}

int lodPagePoolRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	LodPagePoolConfig cfg;
	check( cfg.pageCapacity() == 4096, "default 256 MiB pool holds 4096 x 64 KiB pages" );

	LodPagePoolLru pool( 3 );
	int slot = -1, evicted = -1;
	check( pool.markPending( 10 ), "page 10 marked pending" );
	check( pool.stateOf( 10 ) == LodPageState::Pending, "page 10 state Pending" );
	check( pool.tryAcquireSlot( 0, 1, true, slot, evicted ) && evicted == -1, "pinned root page 0 acquired" );
	check( pool.tryAcquireSlot( 10, 2, false, slot, evicted ) && evicted == -1, "page 10 promoted Pending->Resident" );
	check( pool.stateOf( 10 ) == LodPageState::Resident && pool.pendingCount() == 0, "page 10 Resident, pending cleared" );
	check( pool.tryAcquireSlot( 20, 3, false, slot, evicted ) && evicted == -1, "page 20 acquired" );

	// Touch page 10 at frame 5 so page 20 (frame 3) becomes the oldest unpinned victim
	pool.touch( 10, 5 );
	check( pool.tryAcquireSlot( 30, 6, false, slot, evicted ) && evicted == 20, "LRU evicts oldest unpinned page 20 (not pinned root 0)" );
	check( pool.stateOf( 0 ) == LodPageState::Resident && pool.stateOf( 20 ) == LodPageState::Unresident, "root 0 retained, 20 unresident" );

	pool.markPending( 40 );
	std::vector<quint32> table( 50, 99u );
	pool.copyStateTable( table );
	check( table[0] == 1u && table[10] == 1u && table[30] == 1u && table[40] == 2u && table[20] == 0u,
		"GPU pageStateTable accurately encodes Resident/Pending/Unresident" );

	pool.beginFrameUpload( 2.0 );
	check( pool.canUploadMore(), "upload budget open at 0 ms" );
	pool.recordUploadMs( 2.1 );
	check( !pool.canUploadMore(), "upload budget closes past 2.0 ms" );

	// Phase B 64 KiB cluster-DAG page assignment test
	std::vector<LodClusterPageInput> dag( 5 );
	dag[0] = { 32000u, 0xFFFFFFFFu }; // root on page 0
	dag[1] = { 32000u, 0u };          // fits on page 0 (64000 <= 65536)
	dag[2] = { 32000u, 0u };          // spills to page 1 -> sets dag[0].childPageId = 1
	dag[3] = { 40000u, 2u };          // spills to page 2 -> sets dag[2].childPageId = 2
	dag[4] = { 16000u, 2u };          // fits on page 2
	const LodClusterPageAssignment pa = lodAssignClusterPages( dag );
	check( pa.pageCount == 3 && pa.selfPageId[0] == 0u && pa.selfPageId[2] == 1u && pa.selfPageId[3] == 2u,
		"64 KiB cluster-DAG page packing splits cleanly across 3 pages" );
	check( pa.childPageId[0] == 1u && pa.childPageId[2] == 2u && pa.childPageId[3] == 0xFFFFFFFFu,
		"parent->child page dependency links populated for fallback cut" );

	logOut += ( fails == 0 ) ? QStringLiteral( "PASS lodPagePoolRunSelfTest\n" ) : QStringLiteral( "FAIL lodPagePoolRunSelfTest\n" );
	return fails == 0 ? 0 : 1;
}
