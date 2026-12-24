#include "common.h"
#include "skin.h"

struct vf
{
  float4	hpos;	// POSITION
  float2	tc0;	// TEXCOORD0    // base
  float2	tc1;	// TEXCOORD1    // another
  float4	c0;	// COLOR0    // color
};

vf   _main (v_model v)
{
  vf     o;

  o.hpos     = mul      (m_WVP, v.pos);    // xform, input in world coords
  o.tc0    = v.tc.xy;          // copy tc

  // calculate fade
  float3  dir_v   = normalize    (mul(m_WV,v.pos));
  float3   norm_v   = normalize     (mul(m_WV,v.norm));
  float   fade   = abs      (dot(dir_v,norm_v));
  o.c0    = float4(fade);
  o.tc1   = float2(fade);

  return o;
}

/////////////////////////////////////////////////////////////////////////
#define SKIN_VF vf

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_COLOR0 = saturate(r1_pad(o.c0));
	r1_v_FOG = vec4(1.0);
}
#include "skin_main.h"