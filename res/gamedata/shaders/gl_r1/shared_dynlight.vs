#include "common.h"

#ifdef DL_POINT
	#define _out vf_point
#else
	#define _out vf_spot
#endif

#ifdef DL_LMAP
	#define _in v_lmap
#else
	#define _in v_vert
#endif

_out _main (_in v)
{
	_out		o;

	float3 	N 	= unpack_bx2	(v.N);
#ifndef DL_WMARK
	float4	P	= v.P;
#else
	float4 	P 	= wmark_shift	(v.P,N);
#endif
	o.hpos 		= mul			(m_VP, P);				// xform, input in world coords
	o.tc0		= unpack_tc_base(v.uv0,v.T.w,v.B.w);	// copy tc
#ifdef DL_DETAILS
	float2 dt 	= calc_detail	(v.P);
	o.tcd		= o.tc0*dt_params.xy;
#endif

#ifdef DL_POINT
	o.color		= calc_point(o.tc1,o.tc2,P,N);
#else
	o.color		= calc_spot (o.tc1,o.tc2,P,N);
#endif

#ifdef DL_DETAILS
	o.color 	= o.color * dt.x + dt.y;
#endif

#ifdef R1P
	o.pos_w		= float4(P.xyz, 1.0);	// мировая позиция
#ifndef DL_WMARK
	o.norm_w	= float4(N, 1.0 + v.N.w);	// мировая нормаль; w -- 1 + видимость неба (0 -- не уровень)
#else
	o.norm_w	= float4(N, 0.0);
#endif
#ifndef DL_WMARK
	o.tan_w		= r1p_make_tan(unpack_bx2(v.T.xyz), unpack_bx2(v.B.xyz), N);
#else
	o.tan_w		= float4(0.0);			// карты bump у декали нет, s_bump не привязан
#endif
#endif

	return o;
}
// ---- r1: входы (v_lmap или v_vert) и выходы (обёртка gl_r1)
#include "r1_dynlight_io.h"
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
#ifdef DL_LMAP
layout(location = TEXCOORD1)	in vec2	r1_in_uv1;
#else
layout(location = COLOR0)	in vec4	r1_in_color;
#endif
void main()
{
	_in v;
	v.P	= r1_in_P;
	v.N	= r1_in_N;
	v.T	= r1_in_T;
	v.B	= r1_in_B;
	v.uv0	= r1_in_uv0;
#ifdef DL_LMAP
	v.uv1	= r1_in_uv1;
#else
	v.color	= r1_in_color;
#endif
	r1_vs_out(_main(v));
}
