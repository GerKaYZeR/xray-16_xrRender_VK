#include "common.h"

struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0
	float2	tc1;	// TEXCOORD1
	float2	tch;	// TEXCOORD2
#ifdef T_DETAILS
	float2	tcd;	// TEXCOORD3
	float4	c0;	// COLOR0		// xyz=hemi+v-lights, w=dt*
	float4	c1;	// COLOR1		// xyz=sun, w=dt+
#else
	float3	c0;	// COLOR0		// c0=hemi+v-lights
	float3	c1;	// COLOR1		// c1=sun
#endif
	float	fog;	// FOG
#ifdef R1P
#ifndef T_DETAILS
	float4	norm_w;	// TEXCOORD3	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD4	// мировая позиция (xyz, w=1)
#else
	float4	norm_w;	// TEXCOORD4	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD5	// мировая позиция (xyz, w=1)
#endif
	float4	tan_w;	// TEXCOORD6	// касательная (xyz) + знак TBN (w)
#endif
};

vf _main (v_lmap v)
{
	vf 		o;

	float3 N 	= unpack_normal(v.N);

	o.hpos 		= mul(m_VP, v.P);					// xform, input in world coords
	o.tc0		= unpack_tc_base(v.uv0,v.T.w,v.B.w);
	o.tc1		= unpack_tc_lmap(v.uv1);
	o.tch 		= o.tc1;
#ifdef T_DETAILS
	float2 dt 	= calc_detail(v.P);
	o.tcd		= o.tc0*dt_params.xy;					// dt tc
	o.c0		= float4(v_hemi(N),dt.x);			// xyz=hemi+v-lights, w=dt*
	o.c1 		= float4(v_sun(N),dt.y);			// xyz=sun, w=dt+
#else
	o.c0		= v_hemi(N);						// hemi+v-lights
	o.c1 		= v_sun(N);							// sun
#endif
	o.fog 		= calc_fogging(v.P);				// fog, input in world coords

#ifdef R1P
	o.norm_w	= float4(normalize(N), 0.0);		// мировая нормаль
	o.pos_w		= float4(v.P.xyz, 1.0);			// мировая позиция (v.P уже в мире)
	o.tan_w		= r1p_make_tan(unpack_bx2(v.T.xyz), unpack_bx2(v.B.xyz), N);
#endif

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
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
#ifdef T_DETAILS
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
#ifdef R1P
layout(location = TEXCOORD4)	out vec4	r1_v_TEXCOORD4;
layout(location = TEXCOORD5)	out vec4	r1_v_TEXCOORD5;
#endif
#else
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = COLOR1)	out vec4	r1_v_COLOR1;
#ifdef R1P
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
layout(location = TEXCOORD4)	out vec4	r1_v_TEXCOORD4;
#endif
#endif
#ifdef R1P
layout(location = TEXCOORD6)	out vec4	r1_v_TEXCOORD6;
#endif
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_TEXCOORD2 = r1_pad(o.tch);
#ifdef T_DETAILS
	r1_v_TEXCOORD3 = r1_pad(o.tcd);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
#ifdef R1P
	r1_v_TEXCOORD4 = r1_pad(o.norm_w);
	r1_v_TEXCOORD5 = r1_pad(o.pos_w);
#endif
#else
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_COLOR1 = saturate(r1_pad(o.c1));
#ifdef R1P
	r1_v_TEXCOORD3 = r1_pad(o.norm_w);
	r1_v_TEXCOORD4 = r1_pad(o.pos_w);
#endif
#endif
#ifdef R1P
	r1_v_TEXCOORD6 = r1_pad(o.tan_w);
#endif
	r1_v_FOG = r1_pad(o.fog);
}
#ifdef R1_FL
#include "r1_flashlight.h"
#endif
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
#ifdef R1_FL
	r1_fl_out(v.P, unpack_bx2(v.N));
#endif
}
