// Native Vulkan 4-Stage GPU Cluster Culling + In-Compute Index Compaction (FO4CS LOD Plan §10.2 #1 & #3).
// Stage 0: 64 KiB page-pool residency check (holds coarser parent cut if child page is Pending/Unresident)
// Stage 1: Continuous DAG screen-space error cut (self_px <= threshold_px && parent_px > threshold_px)
// Stage 2: 6-plane frustum sphere cull
// Stage 3: Normal-cone backface cluster cull
// Stage 4: Reverse-Z 4-tap Hi-Z mip occlusion cull
// Stage 5: Atomic index compaction (16-bit index pairs as 32-bit words) into a single VkDrawIndexedIndirectCommand.

struct ClusterNode {
	float4 sphere;          // xyz = local center, w = radius
	float4 parentSphere;    // xyz = parent local center, w = parent radius
	float4 cone;            // xyz = normal cone axis, w = sin(cutoff) (>= 1.0 disables backface cull)
	float4 errorAndDraw;    // x = selfErr, y = parentErr, z = asfloat(firstIndex), w = asfloat(indexCount)
	uint4  pageAndFlags;    // x = selfPageId, y = childPageId (0xFFFFFFFF = leaf), z = flags, w = reserved
};

struct TilePush {
	float4 tileOriginAndCount; // xyz = world tile origin, w = asfloat(clusterCount)
	uint4  surfaceInfo;        // x = cmdBaseWord, y = isIndex16 (1=u16, 0=u32), z = usePagePool, w = passMode (0=single, 1=pass1+record, 2=pass2 disocc)
};

struct FrameCullParams {
	float4   camPosAndProj;     // xyz = camera world pos, w = projectionScale (focalPx)
	float4   thresholdAndFlags; // x = thresholdPx, y = reserved, z = backfaceCull (>0.5), w = frustumCull (>0.5)
	float4   planes[6];         // frustum planes (xyz = inward normal, w = d)
	float4x4 prevViewProj;      // previous-frame view-projection (or frame-0 occluder view-proj)
	float4   hizParams;         // xy = hiz base resolution, z = maxMip, w = enabled (>0.5)
};

[[vk::push_constant]] ConstantBuffer<TilePush> pc;
[[vk::binding(0, 0)]] ConstantBuffer<FrameCullParams> frame;
[[vk::binding(1, 0)]] StructuredBuffer<ClusterNode> clusters;
[[vk::binding(2, 0)]] StructuredBuffer<uint> srcIdx;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> dstIdx;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> cmdBuf;
[[vk::binding(5, 0)]] Texture2D<float> hizPyramid;
[[vk::binding(6, 0)]] SamplerState hizSampler;
[[vk::binding(7, 0)]] StructuredBuffer<uint> pageStateTable;
[[vk::binding(8, 0)]] RWStructuredBuffer<uint> disoccQueue; // [0] = count of Hi-Z-culled clusters from Pass 1, [1..] = cluster indices

float projectedErrorPx(float worldErr, float4 sphere, float3 cam, float projScale)
{
	if (worldErr <= 0.0f || projScale <= 0.0f) return 0.0f;
	if (worldErr >= 3.0e38f) return 3.4e38f;
	float d = max(length(sphere.xyz - cam) - max(sphere.w, 0.0f), 1e-4f);
	return worldErr * projScale / d;
}

bool frustumVisible(float4 sphere)
{
	[unroll]
	for (int i = 0; i < 6; i++) {
		if (dot(frame.planes[i].xyz, sphere.xyz) + frame.planes[i].w < -sphere.w)
			return false;
	}
	return true;
}

bool hizOccluded(float4 sphere, float3 cam)
{
	if (frame.hizParams.w < 0.5f) return false;
	float dist = length(sphere.xyz - cam);
	if (dist <= sphere.w + 2.0f) return false;

	float3 bmin = sphere.xyz - sphere.w;
	float3 bmax = sphere.xyz + sphere.w;
	float2 uvMin = float2(1e30f, 1e30f);
	float2 uvMax = float2(-1e30f, -1e30f);
	float sphereNearZ = 0.0f;

	[unroll]
	for (int i = 0; i < 8; i++) {
		float3 c = float3(
			(i & 1) != 0 ? bmax.x : bmin.x,
			(i & 2) != 0 ? bmax.y : bmin.y,
			(i & 4) != 0 ? bmax.z : bmin.z);
		float4 clip = mul(frame.prevViewProj, float4(c, 1.0f));
		if (clip.w <= 1e-4f) return false;
		float ndcZ = clip.z / clip.w;
		if (ndcZ >= 1.0f) return false; // intersects or crosses Reverse-Z near plane
		// Vulkan Hi-Z image is top-to-bottom (row 0 = top, NDC +Y -> uv.y = 0)
		float2 uv = float2((clip.x / clip.w) * 0.5f + 0.5f, 0.5f - (clip.y / clip.w) * 0.5f);
		uvMin = min(uvMin, uv);
		uvMax = max(uvMax, uv);
		sphereNearZ = max(sphereNearZ, ndcZ);
	}

	if (uvMax.x < 0.0f || uvMin.x > 1.0f || uvMax.y < 0.0f || uvMin.y > 1.0f) return false;
	uvMin = saturate(uvMin);
	uvMax = saturate(uvMax);

	float2 spanPx = (uvMax - uvMin) * frame.hizParams.xy;
	float maxSpan = max(spanPx.x, spanPx.y);
	float mip = clamp(ceil(log2(max(maxSpan, 1.0f))), 0.0f, frame.hizParams.z);

	float d0 = hizPyramid.SampleLevel(hizSampler, float2(uvMin.x, uvMin.y), mip);
	float d1 = hizPyramid.SampleLevel(hizSampler, float2(uvMax.x, uvMin.y), mip);
	float d2 = hizPyramid.SampleLevel(hizSampler, float2(uvMin.x, uvMax.y), mip);
	float d3 = hizPyramid.SampleLevel(hizSampler, float2(uvMax.x, uvMax.y), mip);
	float occluderFarthest = min(min(d0, d1), min(d2, d3));
	return sphereNearZ < occluderFarthest;
}

uint readU16(uint idx16)
{
	uint w = srcIdx[idx16 >> 1u];
	return ((idx16 & 1u) != 0u) ? (w >> 16u) : (w & 0xFFFFu);
}

void writeU16Atomic(uint idx16, uint val16)
{
	uint wIdx = idx16 >> 1u;
	uint shift = (idx16 & 1u) * 16u;
	uint mask = ~(0xFFFFu << shift);
	uint v = (val16 & 0xFFFFu) << shift;
	uint orig = dstIdx[wIdx];
	for (;;) {
		uint desired = (orig & mask) | v;
		uint prev = 0u;
		InterlockedCompareExchange(dstIdx[wIdx], orig, desired, prev);
		if (prev == orig) break;
		orig = prev;
	}
}

[numthreads(64, 1, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
	uint passMode = pc.surfaceInfo.w; // 0 = single-pass, 1 = pass1 prev-HiZ + record culled, 2 = pass2 curr-HiZ disocclusion retry
	uint clusterCount = asuint(pc.tileOriginAndCount.w);
	uint idx = dtid.x;
	bool alive = false;
	uint firstIndex = 0u;
	uint indexCount = 0u;

	if (passMode == 2u) {
		// Pass 2: re-test ONLY clusters recorded as Hi-Z-occluded in Pass 1 against current-frame Hi-Z
		uint disoccCount = disoccQueue[0];
		if (dtid.x < disoccCount) {
			idx = disoccQueue[1u + dtid.x];
			if (idx < clusterCount) {
				ClusterNode n = clusters[idx];
				float3 origin = pc.tileOriginAndCount.xyz;
				float4 worldSphere = float4(n.sphere.xyz + origin, n.sphere.w);
				float3 cam = frame.camPosAndProj.xyz;
				if (!hizOccluded(worldSphere, cam)) {
					alive = true;
					firstIndex = asuint(n.errorAndDraw.z);
					indexCount = asuint(n.errorAndDraw.w);
				}
			}
		}
	} else {
		alive = (idx < clusterCount);
		if (alive) {
			ClusterNode n = clusters[idx];

			// Stage 0: 64 KiB page-pool residency check + graceful parent-cut fallback
			bool holdAsFallback = false;
			if (pc.surfaceInfo.z != 0u) {
				uint selfState = pageStateTable[n.pageAndFlags.x];
				if (selfState != 1u) alive = false;
				else if (n.pageAndFlags.y != 0xFFFFFFFFu) {
					uint childState = pageStateTable[n.pageAndFlags.y];
					if (childState != 1u) holdAsFallback = true;
				}
			}

			if (alive) {
				float3 origin = pc.tileOriginAndCount.xyz;
				float4 worldSphere = float4(n.sphere.xyz + origin, n.sphere.w);
				float4 worldParent = float4(n.parentSphere.xyz + origin, n.parentSphere.w);

				float3 cam = frame.camPosAndProj.xyz;
				float projScale = frame.camPosAndProj.w;
				float thresholdPx = frame.thresholdAndFlags.x;
				bool backfaceCull = frame.thresholdAndFlags.z > 0.5f;
				bool frustumCull = frame.thresholdAndFlags.w > 0.5f;

				// Stage 1: Continuous DAG error cut
				float selfPx = projectedErrorPx(n.errorAndDraw.x, worldSphere, cam, projScale);
				float parentPx = projectedErrorPx(n.errorAndDraw.y, worldParent, cam, projScale);
				bool passesCut = (selfPx <= thresholdPx && parentPx > thresholdPx) || (holdAsFallback && parentPx > thresholdPx);
				if (!passesCut) alive = false;

				// Stage 2: 6-plane frustum sphere cull
				if (alive && frustumCull && !frustumVisible(worldSphere)) alive = false;

				// Stage 3: Normal-cone backface cluster cull
				if (alive && backfaceCull && n.cone.w < 1.0f) {
					float3 toCluster = worldSphere.xyz - cam;
					float len = length(toCluster);
					if (len > 1e-4f && dot(toCluster, n.cone.xyz) >= n.cone.w * len + max(worldSphere.w, 0.0f))
						alive = false;
				}

				// Stage 4: Reverse-Z 4-tap Hi-Z occlusion cull (record into disoccQueue in Pass 1)
				if (alive && hizOccluded(worldSphere, cam)) {
					if (passMode == 1u) {
						uint slot = 0u;
						InterlockedAdd(disoccQueue[0], 1u, slot);
						if (slot < clusterCount)
							disoccQueue[1u + slot] = idx;
					}
					alive = false;
				}

				if (alive) {
					firstIndex = asuint(n.errorAndDraw.z);
					indexCount = asuint(n.errorAndDraw.w);
				}
			}
		}
	}

	// Stage 5: Wave-aggregated atomic index compaction (1 atomic per wave instead of 64)
	uint cmdBase = pc.surfaceInfo.x;
	uint myCount = alive ? indexCount : 0u;
	uint waveTotal = WaveActiveSum(myCount);
	uint waveOffset = WavePrefixSum(myCount);
	uint waveBase = 0u;
	if (WaveIsFirstLane() && waveTotal > 0u) {
		InterlockedAdd(cmdBuf[cmdBase], waveTotal, waveBase);
	}
	uint dstFirst = WaveReadLaneFirst(waveBase) + waveOffset;

	if (!alive || indexCount == 0u) return;

	if (pc.surfaceInfo.y != 0u) {
		// 16-bit index compaction: safe for arbitrary odd firstIndex / odd indexCount
		uint copied = 0u;
		if ((dstFirst & 1u) != 0u) {
			writeU16Atomic(dstFirst, readU16(firstIndex));
			copied = 1u;
		}
		uint rem = indexCount - copied;
		uint pairs = rem >> 1u;
		uint dWord = (dstFirst + copied) >> 1u;
		uint sBase = firstIndex + copied;
		if ((sBase & 1u) == 0u) {
			uint sWord = sBase >> 1u;
			for (uint i = 0u; i < pairs; i++)
				dstIdx[dWord + i] = srcIdx[sWord + i];
		} else {
			for (uint i = 0u; i < pairs; i++) {
				uint lo = readU16(sBase + i * 2u);
				uint hi = readU16(sBase + i * 2u + 1u);
				dstIdx[dWord + i] = lo | (hi << 16u);
			}
		}
		if ((rem & 1u) != 0u) {
			uint last = copied + pairs * 2u;
			writeU16Atomic(dstFirst + last, readU16(firstIndex + last));
		}
	} else {
		for (uint i = 0u; i < indexCount; i++)
			dstIdx[dstFirst + i] = srcIdx[firstIndex + i];
	}
}
