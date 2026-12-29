#include "common.h"
#include "skin.h"

// Карта теней солнца (renderer_vk_r1p): модели со всеми вариантами скиннинга.

struct vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0	// base
};

vf _main (v_model v)
{
	vf 		o;
	o.hpos 		= mul(m_WVP, v.pos);
	o.tc0		= v.tc.xy;
	return o;
}

/////////////////////////////////////////////////////////////////////////
#define SKIN_VF vf

layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
}
#include "skin_main.h"
