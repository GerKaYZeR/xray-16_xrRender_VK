#ifndef	R1_DYNLIGHT_IO_H
#define	R1_DYNLIGHT_IO_H
// Выходы вершинных шейдеров динамического света r1 (vf_point / vf_spot из
// common.h) -- в межстадийные vec4, как ждут add_point.ps / add_spot.ps.
layout(location = TEXCOORD0)	out vec4	r1_v_TEXCOORD0;
layout(location = TEXCOORD1)	out vec4	r1_v_TEXCOORD1;
layout(location = TEXCOORD2)	out vec4	r1_v_TEXCOORD2;
#ifdef DL_DETAILS
layout(location = TEXCOORD3)	out vec4	r1_v_TEXCOORD3;
#endif
#ifdef R1P
layout(location = TEXCOORD4)	out vec4	r1_v_TEXCOORD4;
layout(location = TEXCOORD5)	out vec4	r1_v_TEXCOORD5;
layout(location = TEXCOORD6)	out vec4	r1_v_TEXCOORD6;
#endif
layout(location = COLOR0)	out vec4	r1_v_COLOR0;
layout(location = FOG)		out vec4	r1_v_FOG;

void r1_vs_out(vf_point o)
{
	gl_Position	= o.hpos;
	r1_v_TEXCOORD0	= r1_pad(o.tc0);
	r1_v_TEXCOORD1	= r1_pad(o.tc1);
	r1_v_TEXCOORD2	= r1_pad(o.tc2);
#ifdef DL_DETAILS
	r1_v_TEXCOORD3	= r1_pad(o.tcd);
#endif
#ifdef R1P
	r1_v_TEXCOORD4	= r1_pad(o.pos_w);
	r1_v_TEXCOORD5	= r1_pad(o.norm_w);
	r1_v_TEXCOORD6	= r1_pad(o.tan_w);
#endif
	r1_v_COLOR0	= saturate(o.color);
	r1_v_FOG	= vec4(1.0);	// туман света уже в o.color (calc_point)
}
void r1_vs_out(vf_spot o)
{
	gl_Position	= o.hpos;
	r1_v_TEXCOORD0	= r1_pad(o.tc0);
	r1_v_TEXCOORD1	= o.tc1;
	r1_v_TEXCOORD2	= r1_pad(o.tc2);
#ifdef DL_DETAILS
	r1_v_TEXCOORD3	= r1_pad(o.tcd);
#endif
#ifdef R1P
	r1_v_TEXCOORD4	= r1_pad(o.pos_w);
	r1_v_TEXCOORD5	= r1_pad(o.norm_w);
	r1_v_TEXCOORD6	= r1_pad(o.tan_w);
#endif
	r1_v_COLOR0	= saturate(o.color);
	r1_v_FOG	= vec4(1.0);	// туман света уже в o.color (calc_spot)
}
#endif
