#include "common.h"
#include "skin.h"

struct vf
{
	float4	hpos;	// POSITION
	float4	c0;	// COLOR0		// color
};

vf 	_main 	(v_model v)
{
	vf 		o;

	o.hpos 		= mul	(m_WVP, v.pos);	// xform, input in world coords
	o.c0 		= float4(0.0);
	return o;
}

/////////////////////////////////////////////////////////////////////////
#define SKIN_LQ
#define SKIN_VF vf

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_FOG = vec4(1.0);
}
#include "skin_main.h"