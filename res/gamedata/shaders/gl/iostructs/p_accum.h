
#ifndef MSAA_OPTIMIZATION
#define LAMP_DUST
#endif
#include "lamp_frame.h"
#ifdef GBUFFER_OPTIMIZATION
#ifndef XR_GLSL_ES  // gl_FragCoord is a reserved built-in in GLSL ES
in vec4 gl_FragCoord;
#endif
#endif
#ifdef MSAA_OPTIMIZATION
#endif

layout(location = TEXCOORD0)	in float4 	p_accum_omni_tc		; // TEXCOORD0;

#ifdef MSAA_OPTIMIZATION
#ifdef GBUFFER_OPTIMIZATION
float4 _main ( float4 tc, float4 pos2d, uint iSample );
#else
float4 _main ( float4 tc, uint iSample );
#endif
#else
#ifdef GBUFFER_OPTIMIZATION
float4 _main ( float4 tc, float4 pos2d );
#else
float4 _main ( float4 tc );
#endif
#endif

void main()
{
#ifdef MSAA_OPTIMIZATION
#ifdef GBUFFER_OPTIMIZATION
	SV_Target = _main ( p_accum_omni_tc, gl_FragCoord, uint(gl_SampleID) );
#else
	SV_Target = _main ( p_accum_omni_tc, uint(gl_SampleID) );
#endif
#else
#ifdef GBUFFER_OPTIMIZATION
#ifndef LAMP_FRAME_OFF
	lamp_out( _main( p_accum_omni_tc, gl_FragCoord ), p_accum_omni_tc.xy / p_accum_omni_tc.w );
#else
	SV_Target = _main ( p_accum_omni_tc, gl_FragCoord );
#endif
#else
	SV_Target = _main ( p_accum_omni_tc );
#endif
#endif
}
