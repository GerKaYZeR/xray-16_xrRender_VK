#include "common.h"

struct vf
{
	float4	hpos;	// POSITION
	float4	c0;	// COLOR0		// c0=all lighting
};

vf _main (v_vert v)
{
	vf 		o;

	float3 	N 	= unpack_normal		(v.N);
	XR_MP float3 	L_rgb 	= v.color.xyz;						// precalculated RGB lighting
	XR_MP float3 	L_hemi 	= v_hemi(N)*v.N.w;					// hemisphere
	XR_MP float 	L_sun 	= v.color.w;						// sun occl only
	XR_MP float3 	L_final	= L_rgb + L_hemi + L_ambient.rgb;

	o.hpos 		= mul			(m_VP, v.P);			// xform, input in world coords
	o.c0 		= float4 		(L_final.x,L_final.y,L_final.z,L_sun);
	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = COLOR0)	in vec4	r1_in_color;
layout(location = TEXCOORD0)	in vec2	r1_in_uv0;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_FOG = vec4(1.0);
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
