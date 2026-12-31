#ifndef	R1_FLASHLIGHT_H
#define	R1_FLASHLIGHT_H
// Flashlight inside the world shader. Same maths as shared_dynlight.vs + add_spot.ps drawn on top with ONE, ONE:
// the fogged world colour is clamped to 1 (as the target did), then the light, clamped to 1, is added.
#ifdef R1_FL_VS
layout(location = TEXCOORD5)	out highp vec4	r1_fl_tc;	// xy, w -- projected cone map, z -- distance
layout(location = TEXCOORD6)	out highp vec4	r1_fl_color;
void r1_fl_out(vec4 P, vec3 N)
{
	highp vec4	tc_lmap;
	highp vec2	tc_att;
	highp vec4	c = calc_spot(tc_lmap, tc_att, P, N);
	r1_fl_tc	= vec4(tc_lmap.xy, tc_att.x, tc_lmap.w);
	r1_fl_color	= saturate(c);
}
#else
layout(location = TEXCOORD5)	in highp vec4	r1_fl_tc;
layout(location = TEXCOORD6)	in highp vec4	r1_fl_color;
uniform sampler2D	s_fl_lmap;
uniform sampler2D	s_fl_att;
XR_MP vec4	r1_fl_base;	// s_base of this pixel, set by _main
vec4	r1_fl_add(vec4 c)
{
	c.rgb	= min(c.rgb, vec3(1.0));
	highp vec3	t = r1_fl_tc.xyw;
	// Outside the cone or the range the light is zero: no texture reads there. Both maps have no mips.
	if (max(r1_fl_color.r, max(r1_fl_color.g, r1_fl_color.b)) > 0.0 && r1_fl_tc.z < 1.004 &&
		min(t.x, t.y) > -0.004 && max(t.x, t.y) < t.z + 0.004)
	{
		XR_MP vec3	l = textureLod(s_fl_lmap, t.xy / t.z, 0.0).rgb * textureLod(s_fl_att, r1_fl_tc.zz, 0.0).rgb;
#ifdef R1_SOC
		l	*= (r1_fl_color.rgb * 2.0) * (r1_fl_base.rgb * r1_fl_base.a);
#else
		l	*= r1_fl_base.rgb * r1_fl_color.rgb * 2.0;
#endif
		c.rgb	+= min(l, vec3(1.0));
	}
	return c;
}
#endif
#endif
