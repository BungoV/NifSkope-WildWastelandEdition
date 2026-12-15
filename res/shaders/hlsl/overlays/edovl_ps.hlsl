// Wave 150B: Pure-Vulkan 1.2 3D editor overlays pixel shader.
struct PsIn
{
	[[vk::location(0)]] nointerpolation uint rgba : COLOR0;
};

float4 main( PsIn i ) : SV_Target0
{
	return float4(
		float( i.rgba & 0xFFu ),
		float( ( i.rgba >> 8u ) & 0xFFu ),
		float( ( i.rgba >> 16u ) & 0xFFu ),
		float( ( i.rgba >> 24u ) & 0xFFu )
	) * ( 1.0 / 255.0 );
}
