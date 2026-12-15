// Wave 150B.2: Pure-Vulkan 1.2 offscreen R32_UINT point picking vertex shader (vertices / nodes).
struct ObjPickPtPc
{
	float4 mvp0;
	float4 mvp1;
	float4 mvp2;
	float4 mvp3;
	uint baseId;
	uint triMode;
	float pointSize;
	uint pad1;
};
[[vk::push_constant]] ObjPickPtPc pc;

struct VsIn
{
	[[vk::location(0)]] float3 pos : TEXCOORD0;
	uint vid : SV_VertexID;
};

struct VsOut
{
	float4 clip : SV_Position;
	[[vk::location(0)]] nointerpolation uint pickId : COLOR0;
	[[vk::builtin("PointSize")]] float ps : PSIZE;
};

VsOut main( VsIn i )
{
	VsOut o;
	float4 clip = pc.mvp0 * i.pos.x + pc.mvp1 * i.pos.y + pc.mvp2 * i.pos.z + pc.mvp3;
	clip.z = ( clip.z + clip.w ) * 0.5;
	o.clip = clip;
	o.pickId = pc.triMode != 0u ? ( pc.baseId + i.vid ) : pc.baseId;
	o.ps = pc.pointSize;
	return o;
}
