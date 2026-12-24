#include "common.h"
#include "shared\cloudconfig.h"

struct vi
{
	float4	p;	// POSITION
	float4	dir;	// COLOR0	// dir0,dir1(w<->z)
	float4	color;	// COLOR1	// rgb. intensity
};

struct 	vf
{
	float4	hpos;	// POSITION
	float4	color;	// COLOR0	// rgb. intensity
  	float2	tc0;	// TEXCOORD0
  	float2	tc1;	// TEXCOORD1
};

vf _main (vi v)
{
	vf 		o;

	o.hpos 		= mul		(m_WVP, v.p);	// xform, input in world coords
	o.color		= v.color;			// copy color
	
	o.color.w	*= pow		(v.p.y,25.0);
	
	//if (length(float3(v.p.x,0,v.p.z))>CLOUD_FADE)	o.color.w = 0	;

	// generate tcs
	float2 d0	= v.dir.xy*2.0-1.0;
	float2 d1	= v.dir.wz*2.0-1.0;
	o.tc0		= v.p.xz * CLOUD_TILE0 + d0*timers.z*CLOUD_SPEED0;
	o.tc1		= v.p.xz * CLOUD_TILE1 + d1*timers.z*CLOUD_SPEED1;

	return o;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_p;
layout(location = COLOR0)	in vec4	r1_in_dir;
layout(location = COLOR1)	in vec4	r1_in_color;
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(vf o)
{
	gl_Position = o.hpos;
	r1_v_COLOR0 = saturate(r1_pad(o.color));
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	r1_v_TEXCOORD1 = r1_pad(o.tc1);
	r1_v_FOG = vec4(1.0);
}
void main()
{
	vi v;
	v.p = float4(r1_in_p);
	v.dir = float4(r1_in_dir);
	v.color = float4(r1_in_color);
	r1_vs_out(_main(v));
}
