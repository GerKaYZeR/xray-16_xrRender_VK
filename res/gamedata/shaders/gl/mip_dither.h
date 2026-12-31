#ifndef MIP_DITHER_H
#define MIP_DITHER_H
// One mip level per pixel instead of two. The sampler takes the nearest level, neighbouring pixels of a 2x2 block shift
// it by -0.19 ... 0.19, so the border between levels dissolves (android/tools/shadercmp/check_mip_dither.py).
// Constant 205 is set by the engine together with that sampler; 0 -- plain read.
#ifdef VULKAN
layout(constant_id = 205) const uint xr_mip_one = 0u;
highp float xr_mip_shift()
{
	return dot( fract( gl_FragCoord.xy * 0.5 ), vec2( 0.5, 0.25 ) ) - 0.375;
}
#define tex2Dm(s, tc)	( xr_mip_one != 0u ? texture( s, tc, xr_mip_shift() ) : texture( s, tc ) )
#else
#define tex2Dm(s, tc)	texture( s, tc )
#endif
#endif
