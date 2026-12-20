#include "lodfarsweep.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// Upper convex hull of points (x, y) pushed with strictly decreasing x (right-to-left sweep).
// Maintains points in descending-x order so edge slopes (y[i+1]-y[i])/(x[i+1]-x[i]) are monotonic.
class UpperHull {
public:
	struct Pt {
		double x;
		double y;
		double aux; // bandBottom for band hull
	};

	void clear() { m_pts.clear(); }
	bool empty() const { return m_pts.empty(); }

	// Push a point with x <= back().x (right-to-left scan)
	void pushLeft( double x, double y, double aux = -1e30 )
	{
		if ( !m_pts.empty() && x == m_pts.back().x ) {
			if ( y <= m_pts.back().y )
				return;
			m_pts.pop_back();
		}
		// Maintain upper convex hull: while last 3 points (a, b, c) with a.x > b.x > c.x
		// have b below or on the segment a->c, pop b.
		while ( m_pts.size() >= 2 ) {
			const Pt & a = m_pts[m_pts.size() - 2];
			const Pt & b = m_pts[m_pts.size() - 1];
			// cross((b - a), (c - a)) <= 0 for descending x means b is below/collinear with a..c
			const double abx = b.x - a.x, aby = b.y - a.y;
			const double acx = x - a.x, acy = y - a.y;
			if ( abx * acy - aby * acx <= 0.0 )
				m_pts.pop_back();
			else
				break;
		}
		m_pts.push_back( { x, y, aux } );
	}

	// Maximize f(p) = p.y + slope * p.x over the upper hull in O(log H).
	// Since x is strictly descending in m_pts, f(p[i]) is unimodal (concave) in i.
	double maxLinear( double slope, double * outX = nullptr, double * outAux = nullptr ) const
	{
		if ( m_pts.empty() )
			return -1e30;
		size_t lo = 0, hi = m_pts.size() - 1;
		while ( lo < hi ) {
			const size_t mid = lo + ( ( hi - lo ) >> 1 );
			const double vMid = m_pts[mid].y + slope * m_pts[mid].x;
			const double vNext = m_pts[mid + 1].y + slope * m_pts[mid + 1].x;
			if ( vNext > vMid )
				lo = mid + 1;
			else
				hi = mid;
		}
		const Pt & best = m_pts[lo];
		if ( outX ) *outX = best.x;
		if ( outAux ) *outAux = best.aux;
		return best.y + slope * best.x;
	}

private:
	std::vector<Pt> m_pts;
};

int findSegment( const std::vector<int> & segEnd, int index )
{
	int lo = 0, hi = int( segEnd.size() ) - 1;
	while ( lo < hi ) {
		const int mid = lo + ( ( hi - lo ) >> 1 );
		if ( index < segEnd[size_t( mid )] )
			hi = mid;
		else
			lo = mid + 1;
	}
	return lo;
}

} // namespace

std::vector<LodFarSweepResult> lodFarSweepSolveRow(
	const std::vector<LodFarSweepSample> & samples,
	const std::vector<LodFarSweepQuery> & queries,
	double tanSunElevation,
	bool useEarthCurvature,
	int segments )
{
	const int n = int( samples.size() );
	std::vector<LodFarSweepResult> results( queries.size() );
	if ( n <= 0 || queries.empty() )
		return results;

	const int k = std::clamp( segments, 1, std::max( 1, n ) );
	const double c = useEarthCurvature ? LodFarSweepConstants::kCurvatureFo4 : 0.0;

	const size_t ku = size_t( k );
	std::vector<int> segStart( ku ), segEnd( ku );
	for ( int s = 0; s < k; s++ ) {
		segStart[size_t( s )] = int( ( qint64( s ) * n ) / k );
		segEnd[size_t( s )] = int( ( qint64( s + 1 ) * n ) / k );
	}

	std::vector<UpperHull> solidHulls( ku );
	std::vector<UpperHull> bandHulls( ku );
	for ( int s = 0; s < k; s++ ) {
		for ( int i = segEnd[size_t( s )] - 1; i >= segStart[size_t( s )]; i-- ) {
			const LodFarSweepSample & pt = samples[size_t( i )];
			if ( pt.masked )
				continue;
			const double cw2 = c * pt.w * pt.w;
			if ( pt.hasSolid )
				solidHulls[size_t( s )].pushLeft( pt.w, pt.solidHeight - cw2 );
			if ( pt.hasBand )
				bandHulls[size_t( s )].pushLeft( pt.w, pt.bandTop - cw2, pt.bandBottom );
		}
	}

	struct SegQuery {
		int qIdx;
		int first;
	};
	std::vector<std::vector<SegQuery>> bySeg( ku );
	for ( int qi = 0; qi < int( queries.size() ); qi++ ) {
		const int first = queries[size_t( qi )].firstSampleIndex;
		if ( first >= n )
			continue;
		const int clamped = std::max( 0, first );
		const int s = findSegment( segEnd, clamped );
		bySeg[size_t( s )].push_back( { qi, clamped } );
	}

	UpperHull partialSolid, partialBand;
	for ( int s = 0; s < k; s++ ) {
		auto & sq = bySeg[size_t( s )];
		if ( sq.empty() )
			continue;
		std::sort( sq.begin(), sq.end(), []( const SegQuery & a, const SegQuery & b ) {
			return a.first > b.first;
		} );

		partialSolid.clear();
		partialBand.clear();
		int cursor = segEnd[size_t( s )];

		for ( const SegQuery & item : sq ) {
			while ( cursor > item.first ) {
				cursor--;
				const LodFarSweepSample & pt = samples[size_t( cursor )];
				if ( pt.masked )
					continue;
				const double cw2 = c * pt.w * pt.w;
				if ( pt.hasSolid )
					partialSolid.pushLeft( pt.w, pt.solidHeight - cw2 );
				if ( pt.hasBand )
					partialBand.pushLeft( pt.w, pt.bandTop - cw2, pt.bandBottom );
			}

			const LodFarSweepQuery & q = queries[size_t( item.qIdx )];
			// Shadow height at receiver wq from caster (w, h):
			//   h - c*(w - wq)^2 - tanE*(w - wq)
			// = (h - c*w^2) + (2*c*wq - tanE)*w + (tanE*wq - c*wq^2)
			const double slope = 2.0 * c * q.w - tanSunElevation;
			const double offset = tanSunElevation * q.w - c * q.w * q.w;

			double bestSolid = -1e30;
			if ( !partialSolid.empty() )
				bestSolid = std::max( bestSolid, partialSolid.maxLinear( slope ) + offset );
			for ( int s2 = s + 1; s2 < k; s2++ ) {
				if ( !solidHulls[size_t( s2 )].empty() )
					bestSolid = std::max( bestSolid, solidHulls[size_t( s2 )].maxLinear( slope ) + offset );
			}

			double bestBand = -1e30;
			double bestBandBot = -1e30;
			auto evalBand = [&]( const UpperHull & h ) {
				if ( h.empty() )
					return;
				double bx = 0.0, bot = -1e30;
				const double v = h.maxLinear( slope, &bx, &bot ) + offset;
				if ( v > bestBand ) {
					bestBand = v;
					const double dw = bx - q.w;
					bestBandBot = bot - c * dw * dw - tanSunElevation * dw;
				}
			};
			evalBand( partialBand );
			for ( int s2 = s + 1; s2 < k; s2++ )
				evalBand( bandHulls[size_t( s2 )] );

			LodFarSweepResult & r = results[size_t( item.qIdx )];
			r.solidShadowZ = bestSolid;
			r.solidOccluded = bestSolid > q.receiverZ;
			r.bandShadowZ = bestBand;
			r.bandOccluded = ( bestBand > q.receiverZ ) && ( q.receiverZ >= bestBandBot );
		}
	}

	return results;
}

int lodFarSweepRunSelfTest( QString & logOut )
{
	int fails = 0;
	auto check = [&]( bool cond, const char * name ) {
		logOut += QStringLiteral( "%1: %2\n" ).arg( cond ? QLatin1String( "OK" ) : QLatin1String( "FAIL" ), QLatin1String( name ) );
		if ( !cond ) fails++;
	};

	// 1. Flat plane z = 0, sun at 45 deg (tanE = 1.0): zero occlusion everywhere
	std::vector<LodFarSweepSample> flat( 100 );
	std::vector<LodFarSweepQuery> qs( 100 );
	for ( int i = 0; i < 100; i++ ) {
		flat[size_t( i )].w = double( i ) * 100.0;
		flat[size_t( i )].solidHeight = 0.0;
		qs[size_t( i )] = { i + 1, double( i ) * 100.0, 0.0 };
	}
	auto rFlat = lodFarSweepSolveRow( flat, qs, 1.0, false );
	bool anyFlatOcc = false;
	for ( const auto & r : rFlat )
		if ( r.solidOccluded ) anyFlatOcc = true;
	check( !anyFlatOcc, "flat plane has zero false shadows" );

	// 2. Wall of height 500 u at index 50 (w = 5000), sun at 45 deg (tanE = 1.0):
	//    casts exact 500 u shadow to w in [4500..4900] (indices 46..49), lit at index 44 (w = 4400)
	auto wall = flat;
	wall[50].solidHeight = 500.0;
	auto rWall = lodFarSweepSolveRow( wall, qs, 1.0, false );
	check( rWall[46].solidOccluded && rWall[49].solidOccluded, "wall shadows points within height/tanE" );
	check( !rWall[44].solidOccluded, "point past wall shadow length is lit" );
	check( std::fabs( rWall[48].solidShadowZ - 300.0 ) < 1e-6, "exact analytic shadow height at 200u from 500u wall" );

	// 3. Earth curvature check: 500 u wall at 300,000 u (~4.3 km) drops by ~100.9 u under curvature
	std::vector<LodFarSweepSample> curvS( 2 );
	curvS[0] = { 0.0, 0.0, 0.0, 0.0, true, false, false };
	curvS[1] = { 300000.0, 500.0, 0.0, 0.0, true, false, false };
	std::vector<LodFarSweepQuery> curvQ = { { 1, 0.0, 0.0 } };
	auto rNoCurv = lodFarSweepSolveRow( curvS, curvQ, 0.0, false );
	auto rCurv = lodFarSweepSolveRow( curvS, curvQ, 0.0, true );
	const double expectedDrop = LodFarSweepConstants::kCurvatureFo4 * 300000.0 * 300000.0;
	check( std::fabs( ( rNoCurv[0].solidShadowZ - rCurv[0].solidShadowZ ) - expectedDrop ) < 1e-4,
		"Earth curvature drop matches w^2/(2*R_earth)" );

	// 4. Band hull (elevated bridge/overpass at w = 5000, bottom = 300, top = 400, tanE = 1.0):
	//    receiver at w = 4650, z = 0 sees bandTop -> 50 u (> 0) and bandBot -> -50 u (<= 0) => bandOccluded!
	//    receiver at w = 4900, z = 0 sees bandBot -> 200 u (> 0, ray passes UNDER bridge) => NOT occluded!
	auto bridge = flat;
	bridge[50].hasBand = true;
	bridge[50].bandTop = 400.0;
	bridge[50].bandBottom = 300.0;
	std::vector<LodFarSweepQuery> bq = {
		{ 50, 4650.0, 0.0 },
		{ 50, 4900.0, 0.0 }
	};
	auto rBridge = lodFarSweepSolveRow( bridge, bq, 1.0, false );
	check( rBridge[0].bandOccluded && !rBridge[1].bandOccluded, "band hull shadows ground under overpass and lets light pass underneath" );

	logOut += ( fails == 0 ) ? QStringLiteral( "PASS lodFarSweepRunSelfTest\n" ) : QStringLiteral( "FAIL lodFarSweepRunSelfTest\n" );
	return fails == 0 ? 0 : 1;
}
