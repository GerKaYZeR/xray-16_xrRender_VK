#include "common.h"
#include "shared\wmark.h"

//	for multiplicative decal

//	For alpha-blend decal
struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0
	float4	c0;	// COLOR0		// c0=all lighting
	float	fog;	// FOG
};

vf _main (v_vert v)
{
	vf 		o;

	float3 	N 	= 	unpack_normal	(v.N);
	float4 	P 	= 	wmark_shift		(v.P,N);
	o.hpos 		= 	mul				(m_VP, P);				// xform, input in world coords
	o.tc0		= 	unpack_tc_base	(v.uv0,v.T.w,v.B.w);		// copy tc

	float3 		L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	float3 		L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	float3 		L_sun 	= v_sun(N)*v.color.w;				// sun
	float3 		L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	o.c0.rgb		= 	L_final;
	o.c0.a 		= 	calc_fogging 		(P);				// fog, input in world coords
	o.fog 		= 	1.0;				// fog, input in world coords

	return o;
}

/*
//	For alpha-blend decal
struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0
	float3	c0;	// COLOR0		// c0=all lighting
	float	fog;	// FOG
};

vf main (v_vert v)
{
	vf 		o;

	float3 	N 	= 	unpack_normal	(v.N);
	float4 	P 	= 	wmark_shift		(v.P,N);
	o.hpos 		= 	mul				(m_VP, P);				// xform, input in world coords
	o.tc0		= 	unpack_tc_base	(v.uv,v.T.w,v.B.w);		// copy tc

	float3 		L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	float3 		L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	float3 		L_sun 	= v_sun(N)*v.color.w;				// sun
	float3 		L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	o.c0		= 	L_final;
	o.fog 		= 	calc_fogging 		(P);				// fog, input in world coords

	return o;
}
*/
// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = COLOR0)	in vec4	r1_in_color;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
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
