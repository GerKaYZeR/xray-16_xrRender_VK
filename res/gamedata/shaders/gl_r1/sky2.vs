#include "common.h"

struct vi
{
	float4	p;	// POSITION
	float4	c;	// COLOR0
	float3	tc0;	// TEXCOORD0
	float3	tc1;	// TEXCOORD1
};

struct vf
{
	float4	hpos;	// POSITION
	float4	c;	// COLOR0
	float3	tc0;	// TEXCOORD0
	float3	tc1;	// TEXCOORD1
};

vf _main (vi v)
{
	vf 		o;

	float4	tpos	    = mul	(1000.0, v.p);
        o.hpos              = mul       (m_WVP, tpos);						// xform, input in world coords, 1000 - magic number
	o.hpos.z	    = o.hpos.w;
	o.c		= v.c;				// copy color
#ifdef R1P
	o.tc0		= v.p.xyz;			// направление в мире: картину поворачивает и натягивает sky2.ps
	o.tc1		= v.p.xyz;
#else
	o.tc0		= v.tc0;			// copy tc
	o.tc1		= v.tc1;			// copy tc
#endif

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_p;
layout(location = COLOR0)	in vec4	r1_in_c;
layout(location = TEXCOORD0)	in vec3	r1_in_tc0;
layout(location = TEXCOORD1)	in vec3	r1_in_tc1;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_COLOR0 = saturate(r1_pad(o.c));
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_FOG = vec4(1.0);
}
void main()
{
	vi v;
	v.p = float4(r1_in_p);
	v.c = float4(r1_in_c);
	v.tc0 = float3(r1_in_tc0);
	v.tc1 = float3(r1_in_tc1);
	r1_vs_out(_main(v));
}
