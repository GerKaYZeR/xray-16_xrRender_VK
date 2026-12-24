#include "common.h"

struct vf
{
	float4	P;	// POSITION
	float4	C;	// COLOR0
};

uniform float4 		tfactor;
vf _main (vf i)
{
	vf 		o;

	o.P 		= mul			(m_WVP, i.P);			// xform, input in world coords
	o.C 		= tfactor*i.C;

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_C;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.P;
	r1_v_COLOR0 = saturate(r1_pad(o.C));
	r1_v_FOG = vec4(1.0);
}
void main()
{
	vf v;
	v.P = float4(r1_in_P);
	v.C = float4(r1_in_C);
	r1_vs_out(_main(v));
}
