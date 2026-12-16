// Wave 157: Vulkan 1.2 + VK_KHR_ray_query batch primary-surface closest-hit ray tracer for HLOD baker.
// Reuses the existing HlodVkScene BLAS+TLAS (zero extra AS build) and returns (triIdx, u, v, t) per ray.

struct PushConsts {
	uint first;
	uint count;
	uint pad0;
	uint pad1;
};

[[vk::push_constant]] PushConsts pc;

struct PrimaryRay {
	float4 orig_tMin; // .xyz = origin, .w = tMin
	float4 dir_tMax;  // .xyz = direction, .w = tMax
};

struct PrimaryHit {
	int   triIdx; // -1 on miss, else 0-based primitive index
	float u;
	float v;
	float t;
};

[[vk::binding(0, 0)]] RaytracingAccelerationStructure gTlas;
[[vk::binding(1, 0)]] StructuredBuffer<PrimaryRay>    gRays;
[[vk::binding(2, 0)]] RWStructuredBuffer<PrimaryHit>  gHits;

[numthreads(64, 1, 1)]
void main( uint3 dtid : SV_DispatchThreadID )
{
	const uint lid = dtid.x;
	if ( lid >= pc.count )
		return;
	const uint idx = pc.first + lid;

	const PrimaryRay r = gRays[idx];
	RayDesc ray;
	ray.Origin    = r.orig_tMin.xyz;
	ray.TMin      = r.orig_tMin.w;
	ray.Direction = r.dir_tMax.xyz;
	ray.TMax      = r.dir_tMax.w;

	RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
	q.TraceRayInline( gTlas, 0, 0xFF, ray );
	while ( q.Proceed() ) {}

	PrimaryHit h;
	if ( q.CommittedStatus() == COMMITTED_TRIANGLE_HIT ) {
		const float2 bary = q.CommittedTriangleBarycentrics();
		h.triIdx = int( q.CommittedPrimitiveIndex() );
		h.u      = bary.x;
		h.v      = bary.y;
		h.t      = q.CommittedRayT();
	} else {
		h.triIdx = -1;
		h.u      = 0.0;
		h.v      = 0.0;
		h.t      = ray.TMax;
	}
	gHits[idx] = h;
}
