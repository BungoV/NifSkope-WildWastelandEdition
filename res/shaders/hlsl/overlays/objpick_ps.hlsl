// Wave 150B: Pure-Vulkan 1.2 offscreen R32_UINT object/triangle picking pixel shader.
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

uint main( uint primId : SV_PrimitiveID ) : SV_Target0
{
	return pc.triMode != 0u ? ( ( pc.baseId & 0x7FFFu ) | ( primId << 15u ) ) : pc.baseId;
}
