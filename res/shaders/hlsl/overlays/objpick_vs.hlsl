// Wave 150B: Pure-Vulkan 1.2 offscreen R32_UINT object/triangle picking vertex shader.
struct ObjPickPc
{
	float4 mvp0;
	float4 mvp1;
	float4 mvp2;
	float4 mvp3;
	uint baseId;
	uint triMode;
	uint pad0;
	uint pad1;
};
[[vk::push_constant]] ObjPickPc pc;

struct VsIn
{
	[[vk::location(0)]] float3 pos : TEXCOORD0;
};

float4 main( VsIn i ) : SV_Position
{
	float4 clip = pc.mvp0 * i.pos.x + pc.mvp1 * i.pos.y + pc.mvp2 * i.pos.z + pc.mvp3;
	clip.z = ( clip.z + clip.w ) * 0.5;
	return clip;
}
