// Wave 150B: Pure-Vulkan 1.2 3D editor overlays vertex shader (lines / points / alpha tris).
struct EdOvlPc
{
	float4 mvp0;
	float4 mvp1;
	float4 mvp2;
	float4 mvp3;
	float pointSize;
	float pad0;
	float pad1;
	float pad2;
};
[[vk::push_constant]] EdOvlPc pc;

struct VsIn
{
	[[vk::location(0)]] float3 pos : POSITION;
	[[vk::location(1)]] uint rgba : COLOR0;
};

struct VsOut
{
	float4 clip : SV_Position;
	[[vk::location(0)]] nointerpolation uint rgba : COLOR0;
	[[vk::builtin("PointSize")]] float ps : PSIZE;
};

VsOut main( VsIn i )
{
	VsOut o;
	float4 clip = pc.mvp0 * i.pos.x + pc.mvp1 * i.pos.y + pc.mvp2 * i.pos.z + pc.mvp3;
	clip.z = ( clip.z + clip.w ) * 0.5;
	o.clip = clip;
	o.rgba = i.rgba;
	o.ps = pc.pointSize;
	return o;
}
