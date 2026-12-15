// Wave 150C.2: Direct Single-NIF particle quad vertex shader (twin 18, paired with particles_ps.hlsl without WW_CELLLIGHTS).
// Takes pre-expanded camera-facing quad vertices in DirectVert layout (loc 0 pos, loc 1 color, loc 2 normal, loc 7 uv0).
// profile: vs_6_0
#include "ParticlesBindingsVk.hlsli"

cbuffer globalUniforms : register(b0, space0)
{
	row_major float3x3	viewMatrix : packoffset(c0);
	row_major float3x3	envMapRotation : packoffset(c3);
	row_major float4x4	projectionMatrix : packoffset(c6);
	float4	lightSourcePosition[3] : packoffset(c10);
	float4	lightSourceDiffuse[3] : packoffset(c13);
	float4	lightSourceAmbient : packoffset(c16);
	float	toneMapScale : packoffset(c17);
	float	brightnessScale : packoffset(c17.y);
	float	glowScale : packoffset(c17.z);
	float	glowScaleSRGB : packoffset(c17.w);
	int4	viewportDimensions : packoffset(c18);
	uint	doSkinning : packoffset(c19);
	int	sceneOptions : packoffset(c19.y);
	int	cubeBgndMipLevel : packoffset(c19.z);
	int	sfParallaxMaxSteps : packoffset(c19.w);
	float	sfParallaxScale : packoffset(c20);
	float	sfParallaxOffset : packoffset(c20.y);
	float	unusedUniform1 : packoffset(c20.z);
	float	unusedUniform2 : packoffset(c20.w);
};

cbuffer LooseUniforms : register(b31, space0)
{
	row_major float4x4	modelViewMatrix;
	float4	vertexColorOverride;
};

struct SPIRV_Cross_Input
{
	WW_LOC(0) float3 vertexPosition : TEXCOORD0;
	WW_LOC(1) float4 vertexColor : TEXCOORD1;
	WW_LOC(2) float3 normalVector : TEXCOORD2;
	WW_LOC(7) float2 multiTexCoord0 : TEXCOORD7;
};

struct SPIRV_Cross_Output
{
	WW_LOC(0) nointerpolation float4 A : TEXCOORD0;
	WW_LOC(1) float4 C : TEXCOORD1;
	WW_LOC(2) nointerpolation float4 D : TEXCOORD2;
	WW_LOC(3) float3 LightDir : TEXCOORD3;
	WW_LOC(4) float3 ViewDir : TEXCOORD4;
	WW_LOC(5) float3 N : TEXCOORD5;
	WW_LOC(6) float2 texCoords[9] : TEXCOORD6;
	float4 gl_Position : SV_Position;
};

SPIRV_Cross_Output main(SPIRV_Cross_Input stage_input)
{
	SPIRV_Cross_Output o;
	float4 v = mul(float4(stage_input.vertexPosition, 1.0), modelViewMatrix);
	o.gl_Position = mul(v, projectionMatrix);
	o.LightDir = lightSourcePosition[0].xyz;
	o.ViewDir = (projectionMatrix[3][3] == 1.0) ? float3(0.0, 0.0, 1.0) : -v.xyz;
	o.A = lightSourceAmbient;
	o.D = lightSourceDiffuse[0];
	o.C = select((vertexColorOverride > (float4)(0.0)), vertexColorOverride, stage_input.vertexColor);
	o.N = stage_input.normalVector;
	[unroll]
	for (int i = 0; i < 9; i++)
		o.texCoords[i] = stage_input.multiTexCoord0;
	return o;
}
