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

#ifdef R1_LIGHT_CULL
// Треугольник целиком за одной из граней объёма света (затухание там 0) или целиком отвёрнут от лампы (цвет всех
// вершин 0) прибавил бы к кадру ровно ноль -- чип отбрасывает его до закраски. Форму оставшихся это не меняет:
// глубина совпадает с основным проходом. L_dynamic_color.w: 1 -- отсев включён, больше -- выключен (r1_light_cull 0).
// В GLSL ES такого выхода нет: место 31 слой Vulkan переименовывает в CullDistance (vkShaders.cpp, spirv_cull_distance).
layout(location = 31) out highp float	r1_cull_dist[7];
void r1_cull(highp vec3 lo, highp vec3 hi, highp vec3 color)
{
	highp float	m = L_dynamic_color.w - 1.0;
	r1_cull_dist[0] = lo.x + m;
	r1_cull_dist[1] = lo.y + m;
	r1_cull_dist[2] = lo.z + m;
	r1_cull_dist[3] = hi.x + m;
	r1_cull_dist[4] = hi.y + m;
	r1_cull_dist[5] = hi.z + m;
	r1_cull_dist[6] = max(color.r, max(color.g, color.b)) + m;
}
#endif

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
#ifdef R1_LIGHT_CULL
	highp vec3 c	= vec3(o.tc1.x, o.tc2.y, o.tc1.y);
	r1_cull(c + 0.004, 1.004 - c, o.color.rgb);
#endif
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
#ifdef R1_LIGHT_CULL
	highp vec3 c	= vec3(o.tc1.xy, o.tc2.x);
	r1_cull(c + 0.004, vec3(o.tc1.ww, 1.0) + 0.004 - c, o.color.rgb);
#endif
}
#endif
