#include "common.h"

struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0
	float2	tc1;	// TEXCOORD1
#ifdef T_DETAILS
	float2	tcd;	// TEXCOORD2
	float4	c0;	// COLOR0		// xyz=hemi, w=dt*
	float4	c1;	// COLOR1		// xyz=sun, w=dt+
#else
	float3	c0;	// COLOR0		// hemi
	float3	c1;	// COLOR1		// sun
#endif
	float	fog;	// FOG
};

vf _main (v_lmap v)
{
	vf 		o;

	float3 	N 	= unpack_normal(v.N);
	o.hpos 		= mul(m_VP, v.P);					// xform, input in world coords
	o.tc0		= unpack_tc_base(v.uv0,v.T.w,v.B.w);
	o.tc1		= o.tc0;							// copy tc
#ifdef T_DETAILS
	float2 dt 	= calc_detail(v.P);
	o.tcd		= o.tc0*dt_params.xy;					// dt tc
	o.c0		= float4(v_hemi(N), dt.x);			// xyz=hemi, w=dt*
	o.c1 		= float4(v_sun(N), dt.y);			// xyz=sun, w=dt+
#else
	o.c0		= v_hemi(N);						// hemi
	o.c1 		= v_sun(N);  						// sun
#endif
	o.fog 		= calc_fogging(v.P);				// fog, input in world coords

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
layout(location = TEXCOORD1)	in vec2	r1_in_uv1;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
#ifdef T_DETAILS
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
#else
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
#endif
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
#ifdef T_DETAILS
	r1_v_TEXCOORD2 = r1_pad(o.tcd);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
#else
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
#endif
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	v_lmap v;
	v.P = float4(r1_in_P);
	v.N = float4(r1_in_N);
	v.T = float4(r1_in_T);
	v.B = float4(r1_in_B);
	v.uv0 = float2(r1_in_uv0);
	v.uv1 = float2(r1_in_uv1);
	r1_vs_out(_main(v));
}
