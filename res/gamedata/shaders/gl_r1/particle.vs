#include "common.h"

struct vv
{
	float4	P;	// POSITION
	float2	tc;	// TEXCOORD0
	float4	c;	// COLOR0
};
struct vf
{
	float4	hpos;	// POSITION
	float2	tc;	// TEXCOORD0
	float4	c;	// COLOR0
	float	fog;	// FOG
};

vf _main (vv v)
{
	vf 		o;

	o.hpos 		= mul	(m_WVP, v.P);		// xform, input in world coords
	o.tc		= v.tc;				// copy tc
	o.c		= v.c;				// copy color
	o.fog 		= calc_fogging (v.P);		// fog, input in world coords

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = TEXCOORD0)	in vec2	r1_in_tc;
layout(location = COLOR0)	in vec4	r1_in_c;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc);
	r1_v_COLOR0 = saturate(r1_pad(o.c));
	r1_v_FOG = r1_pad(o.fog);
}
void main()
{
	vv v;
	v.P = float4(r1_in_P);
	v.tc = float2(r1_in_tc);
	v.c = float4(r1_in_c);
	r1_vs_out(_main(v));
}
