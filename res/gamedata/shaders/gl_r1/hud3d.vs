#include "common.h"


struct	ui_vert_in
{
	float4	P;	// POSITION
	float4	color;	// COLOR0
	float2	uv;	// TEXCOORD0
};

struct	ui_vert_out
{
 	half2	tc0;	// TEXCOORD0
	float4	P;	// POSITION
};


ui_vert_out _main (ui_vert_in v)
{
	ui_vert_out	O;

	O.tc0		= v.uv;
	O.P			= v.P;
	O.P.w		= 1.0;
	O.P			= mul( m_WVP, O.P );
	return 		O;
}

// ---- r1: входы и выходы вершинного шейдера (обёртка gl_r1)
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = COLOR0)	in vec4	r1_in_color;
layout(location = TEXCOORD0)	in vec2	r1_in_uv;
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = FOG)	out vec4	r1_v_FOG;
void r1_vs_out(ui_vert_out o)
{
	r1_v_TEXCOORD0 = r1_pad(o.tc0);
	gl_Position = o.P;
	r1_v_FOG = vec4(1.0);
}
void main()
{
	ui_vert_in v;
	v.P = float4(r1_in_P);
	v.color = float4(r1_in_color);
	v.uv = float2(r1_in_uv);
	r1_vs_out(_main(v));
}
