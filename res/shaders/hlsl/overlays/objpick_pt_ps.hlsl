// Wave 150B.2: Pure-Vulkan 1.2 offscreen R32_UINT point picking pixel shader.
struct PsIn
{
	[[vk::location(0)]] nointerpolation uint pickId : COLOR0;
};

uint main( PsIn i ) : SV_Target0
{
	return i.pickId;
}
