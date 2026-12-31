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
#ifdef R1P
	// всё, что читает vert.ps
	float4	norm_w;	// TEXCOORD1	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD2	// мировая позиция (xyz, w=1)
	float3	sun;	// TEXCOORD5	// солнечная часть c0
	float4	tan_w;	// TEXCOORD6	// w=0 -- карты bump у декали нет
#endif
};

vf _main (v_vert v)
{
	vf 		o;

	float3 	N 	= 	unpack_normal	(v.N);
	float4 	P 	= 	wmark_shift		(v.P,N);
	o.hpos 		= 	mul				(m_VP, P);				// xform, input in world coords
	o.tc0		= 	unpack_tc_base	(v.uv0,v.T.w,v.B.w);		// copy tc

	XR_MP float3 		L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	XR_MP float3 		L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	XR_MP float3 		L_sun 	= v_sun(N)*v.color.w;				// sun
	XR_MP float3 		L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

	o.c0.rgb		= 	L_final;
	o.c0.a 		= 	calc_fogging 		(P);				// fog, input in world coords
	o.fog 		= 	1.0;				// fog, input in world coords

#ifdef R1P
	o.sun		= saturate(L_final) - saturate(L_final - L_sun);
	o.norm_w	= float4(normalize(N), 0.0);
	o.pos_w		= float4(v.P.xyz, 1.0);
	o.tan_w		= float4(0.0);
#endif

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

	XR_MP float3 		L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	XR_MP float3 		L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	XR_MP float3 		L_sun 	= v_sun(N)*v.color.w;				// sun
	XR_MP float3 		L_final	= L_rgb + L_hemi + L_sun + L_ambient.rgb;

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
#ifdef R1P
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = TEXCOORD5)	out vec4	r1_v_TEXCOORD5;
layout(location = TEXCOORD6)	out vec4	r1_v_TEXCOORD6;
#endif
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
#ifdef R1P
	r1_v_TEXCOORD1 = r1_pad(o.norm_w);
	r1_v_TEXCOORD2 = r1_pad(o.pos_w);
	r1_v_TEXCOORD5 = r1_pad(o.sun);
	r1_v_TEXCOORD6 = r1_pad(o.tan_w);
#endif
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
