#include "common.h"
#include "skin.h"
#ifdef R1_FL
#include "r1_flashlight.h"
#endif

struct 	vf
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0		// base
	float3	tc1;	// TEXCOORD1		// environment
	float3	c0;	// COLOR0		// color
	float	fog;	// FOG
#ifdef R1P
	float4	norm_w;	// TEXCOORD2	// мировая нормаль (xyz, w=0)
	float4	pos_w;	// TEXCOORD3	// мировая позиция (xyz, w=1)
	float4	tan_w;	// TEXCOORD6	// касательная (xyz) + знак TBN (w)
#endif
};

vf 	_main (v_model v)
{
	vf 		o;

	float4 	pos 	= v.pos;
	float3  pos_w 	= mul			(m_W, pos);
	float3 	norm_w 	= normalize 		(mul(m_W,v.norm));

	o.hpos 		= mul			(m_WVP, pos);		// xform, input in world coords
	o.tc0		= v.tc.xy;					// copy tc
	o.tc1		= calc_reflection	(pos_w, norm_w);
	o.c0 		= calc_model_lq_lighting(norm_w);
	o.fog 		= calc_fogging 		(float4(pos_w,1.0));	// fog, input in world coords

#ifdef SKIN_COLOR
	o.c0.rgb	*= v.rgb_tint	;
#endif
#ifdef R1P
	o.norm_w	= float4(norm_w, 0.0);
	o.pos_w		= float4(pos_w, 1.0);
	o.tan_w		= r1p_make_tan(mul(m_W, v.T), mul(m_W, v.B), norm_w);
#endif
#ifdef R1_FL
	r1_fl_out(float4(pos_w,1.0), norm_w);
#endif
	return o;
}

/////////////////////////////////////////////////////////////////////////
#define SKIN_LQ
#define SKIN_VF vf

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
#ifdef R1P
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
layout(location = TEXCOORD6)	out vec4	r1_v_TEXCOORD6;
#endif
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
#ifdef R1P
	r1_v_TEXCOORD2 = r1_pad(o.norm_w);
	r1_v_TEXCOORD3 = r1_pad(o.pos_w);
	r1_v_TEXCOORD6 = r1_pad(o.tan_w);
#endif
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_FOG = r1_pad(o.fog);
}
#include "skin_main.h"