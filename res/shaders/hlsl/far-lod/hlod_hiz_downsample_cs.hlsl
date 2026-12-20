// Reverse-Z Hi-Z depth pyramid downsample compute shader (FO4CS LOD Plan §10.2 #1).
// Generates conservative farthest-depth (min in Reverse-Z) mip levels from either
// frame-0 `.lodocc` exterior occluder depth or previous-frame scene depth.

struct HiZPush {
	uint dstW;
	uint dstH;
	uint srcW;
	uint srcH;
};

[[vk::push_constant]] ConstantBuffer<HiZPush> pc;
[[vk::binding(0, 0)]] Texture2D<float> srcDepth;
[[vk::binding(1, 0)]] RWTexture2D<float> dstMip;

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID)
{
	uint2 p = dtid.xy;
	if (p.x >= pc.dstW || p.y >= pc.dstH)
		return;

	float2 scale = float2(pc.srcW, pc.srcH) / float2(pc.dstW, pc.dstH);
	int2 srcMax = int2(int(pc.srcW), int(pc.srcH));
	int2 s0 = clamp(int2(floor(float2(p) * scale)), int2(0, 0), srcMax - int2(1, 1));
	int2 s1 = clamp(int2(ceil(float2(p + uint2(1u, 1u)) * scale)), s0 + int2(1, 1), srcMax);

	float farthest = 1.0f;
	for (int y = s0.y; y < s1.y; y++) {
		for (int x = s0.x; x < s1.x; x++) {
			float d = srcDepth.Load(int3(x, y, 0));
			farthest = min(farthest, d);
		}
	}
	dstMip[p] = farthest;
}
