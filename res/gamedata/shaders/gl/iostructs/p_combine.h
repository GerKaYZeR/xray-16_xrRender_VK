
// GLSL ES требует location у каждого выхода, если их несколько: ANGLE
// иначе не собирает шейдер (драйвер Adreno это прощал).
#ifdef XR_GLSL_ES
layout(location = 0) out vec4 SV_Target0;
#else
out vec4 SV_Target0;
#endif
#ifdef XR_GLSL_ES
layout(location = 1) out vec4 SV_Target1;
#else
out vec4 SV_Target1;
#endif
#ifndef XR_GLSL_ES  // gl_FragCoord is a reserved built-in in GLSL ES
in vec4 gl_FragCoord;
#endif

#ifdef MSAA_OPTIMIZATION
#endif

struct	_input
{
#ifdef USE_VTF
	float4	tc0	; // TEXCOORD0;	// tc.xy, tc.w = tonemap scale
#else // USE_VTF
	float2	tc0	; // TEXCOORD0;	// tc.xy
#endif // USE_VTF
	float2	tcJ	; // TEXCOORD1;	// jitter coords
	float4	pos2d	; // SV_Position;
};

struct	_out
{
	float4	low	; // SV_Target0;
	float4	high	; // SV_Target1;
};

#ifdef USE_VTF
layout(location = TEXCOORD0)	in float4	p_combine_tc0	; // TEXCOORD0;	// tc.xy, tc.w = tonemap scale
#else // USE_VTF
layout(location = TEXCOORD0)	in float2	p_combine_tc0	; // TEXCOORD0;	// tc.xy
#endif // USE_VTF
layout(location = TEXCOORD1)	in float2	p_combine_tcJ	; // TEXCOORD1;	// jitter coords

#ifndef MSAA_OPTIMIZATION
_out _main ( _input I );
#else
_out _main ( _input I, uint iSample );
#endif

void main()
{
	_input		I;
	I.tc0 		= p_combine_tc0;
	I.tcJ 		= p_combine_tcJ;
	I.pos2d		= gl_FragCoord;

#ifndef MSAA_OPTIMIZATION
	_out O		= _main ( I );
#else
	_out O		= _main ( I, uint(gl_SampleID) );
#endif

	SV_Target0	= O.low;
	SV_Target1	= O.high;
}
