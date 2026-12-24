#ifndef	SKIN_MAIN_INCLUDED
#define	SKIN_MAIN_INCLUDED

// Точка входа моделей r1 (GLSL): входные атрибуты по варианту скиннинга,
// затем _main шейдера и запись выходов (r1_vs_out из обёртки шейдера).

#ifdef	SKIN_LQ
#define SKIN2	skinning_2lq
#define SKIN3	skinning_3lq
#define SKIN4	skinning_4lq
#else
#define SKIN2	skinning_2
#define SKIN3	skinning_3
#define SKIN4	skinning_4
#endif

#ifdef	SKIN_NONE
layout(location = POSITION)	in vec4	r1_in_pos;
layout(location = NORMAL)	in vec3	r1_in_norm;
layout(location = TANGENT)	in vec3	r1_in_T;
layout(location = BINORMAL)	in vec3	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_tc;
void main()
{
	v_model v;
	v.pos = r1_in_pos;
	v.norm = r1_in_norm;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
#ifdef SKIN_COLOR
	v.rgb_tint = float3(1.0);
#endif
	r1_vs_out(_main(v));
}
#endif

#ifdef	SKIN_0
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec3	r1_in_N;
layout(location = TANGENT)	in vec3	r1_in_T;
layout(location = BINORMAL)	in vec3	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_tc;
void main()
{
	v_model_skinned_0 v;
	v.P = r1_in_P;
	v.N = r1_in_N;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
	r1_vs_out(_main(skinning_0(v)));
}
#endif

#ifdef	SKIN_1
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec3	r1_in_T;
layout(location = BINORMAL)	in vec3	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_tc;
void main()
{
	v_model_skinned_1 v;
	v.P = r1_in_P;
	v.N = r1_in_N;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
	r1_vs_out(_main(skinning_1(v)));
}
#endif

#ifdef	SKIN_2
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec3	r1_in_T;
layout(location = BINORMAL)	in vec3	r1_in_B;
layout(location = TEXCOORD0)	in vec4	r1_in_tc;
void main()
{
	v_model_skinned_2 v;
	v.P = r1_in_P;
	v.N = r1_in_N;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
	r1_vs_out(_main(SKIN2(v)));
}
#endif

#ifdef	SKIN_3
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = TEXCOORD0)	in vec4	r1_in_tc;
void main()
{
	v_model_skinned_3 v;
	v.P = r1_in_P;
	v.N = r1_in_N;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
	r1_vs_out(_main(SKIN3(v)));
}
#endif

#ifdef	SKIN_4
layout(location = POSITION)	in vec4	r1_in_P;
layout(location = NORMAL)	in vec4	r1_in_N;
layout(location = TANGENT)	in vec4	r1_in_T;
layout(location = BINORMAL)	in vec4	r1_in_B;
layout(location = TEXCOORD0)	in vec2	r1_in_tc;
layout(location = TEXCOORD1)	in vec4	r1_in_ind;
void main()
{
	v_model_skinned_4 v;
	v.P = r1_in_P;
	v.N = r1_in_N;
	v.T = r1_in_T;
	v.B = r1_in_B;
	v.tc = r1_in_tc;
	v.ind = r1_in_ind;
	r1_vs_out(_main(SKIN4(v)));
}
#endif

#endif	//	SKIN_MAIN_INCLUDED
