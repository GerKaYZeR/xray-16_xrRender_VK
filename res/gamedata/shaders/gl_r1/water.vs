#include "common.h"
#include "shared\waterconfig.h"
#include "shared\watermove.h"

struct vf
{
	float4	hpos;	// POSITION
	float2	tbase;	// TEXCOORD0
	float3	tenv;	// TEXCOORD1
	float4	c0;	// COLOR0	// c0=all lighting, c0.a = refl amount
	float	fog;	// FOG
#ifdef R1P
	float3	pos_w;	// TEXCOORD2
#endif
};

vf _main (v_vert v)
{
	vf 		o;

	float4 	P 	= v.P;
	float3 	N 	= unpack_normal	(v.N);
		
		P 	= watermove	(P);

	float2 	tc_base	= unpack_tc_base	(v.uv0,v.T.w,v.B.w);		// copy tc

	float 	amount	;
	float3 	tc_refl	= waterrefl 		(amount, P,N);

	o.tbase		= tc_base;
	o.tenv		= tc_refl;
#ifdef R1P
	o.pos_w		= P.xyz;
#endif

	XR_MP float3 	L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	XR_MP float3 	L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	XR_MP float3 	L_sun 	= v_sun(N)*v.color.w;					// sun
	XR_MP float3 	L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	o.hpos 		= mul			(m_VP, P);			// xform, input in world coords
#ifdef R1P
	amount		= v.N.w;	// доля открытого неба: под крышей кругов от дождя нет
#endif
	o.c0		= float4		(L_final,amount);
	o.fog 		= calc_fogging 		(P);				// fog, input in world coords

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = COLOR0)	in vec4	r1_in_color;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
#ifdef R1P
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
#endif
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tbase);
	r1_v_TEXCOORD1 = r1_pad(o.tenv);
#ifdef R1P
	r1_v_TEXCOORD2 = r1_pad(o.pos_w);
#endif
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	v_vert v;
	v.P = float4(r1_in_P);
	v.N = float4(r1_in_N);
	v.T = float4(r1_in_T);
	v.B = float4(r1_in_B);
	v.color = float4(r1_in_color);
	v.uv0 = float2(r1_in_uv0);
	r1_vs_out(_main(v));
}
