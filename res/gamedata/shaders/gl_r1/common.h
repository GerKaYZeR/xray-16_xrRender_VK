#ifndef	COMMON_H
#define COMMON_H

// common.h r1, перенесённый на GLSL ES для мобильного «Статического освещения».
// HLSL прощал неявное усечение векторов и расширение скаляров -- здесь всё
// явно (.xyz, vec2(x)), в остальном формулы те же.

#include "shared\common.h"

// ---- из shared/common.h r1 (в общем shared/common.h их нет: у GL-шейдеров свои)
	uniform highp float3 	L_sun_dir_e;
	uniform highp float3 	eye_direction;
	uniform highp float3 	eye_normal;

half3 	unpack_normal	(half3 v)	{ return 2.0*v-1.0;			}
half3 	unpack_bx2	(half3 v)	{ return 2.0*v-1.0; 		}
half3 	unpack_bx4	(half3 v)	{ return 4.0*v-2.0; 		}

float2 	unpack_tc_base	(float2 tc, float du, float dv)		{
		return (tc.xy + float2	(du,dv))*(32.0/32768.0);
}

float2 	unpack_tc_lmap	(float2 tc)	{ return tc*(1.0/32768.0);	} // [-1  .. +1 ]


uniform highp half4		L_dynamic_props;	// per object, xyz=sun,w=hemi
uniform highp half4		L_dynamic_color;	// dynamic light color (rgb1)	- spot/point
uniform highp half4		L_dynamic_pos;		// dynamic light pos+1/range(w) - spot/point
uniform highp float4x4 	L_dynamic_xform;

uniform highp float4x4	m_plmap_xform;
uniform highp float4 	m_plmap_clamp	[2];	// 0.w = factor

// Альфа-тест и туман фиксированного конвейера DX9 (Blender_Recorder_R2.cpp):
// x -- порог альфы (отрицательный -- без теста), y -- туман включён.
uniform highp float4	r1_ffp;

half  	calc_fogging 	(half4 w_pos)	{ return dot(w_pos,fog_plane); 	}
half2 	calc_detail 	(half3 w_pos)	{
	float  	dtl	= distance(w_pos,eye_position)*dt_params.w;
		dtl	= min(dtl*dtl, 1.0);
	half  	dt_mul	= 1.0 - dtl;	// dt*  [1 ..  0 ]
	half  	dt_add	= 0.5 * dtl;	// dt+	[0 .. 0.5]
	return	half2	(dt_mul,dt_add);
}
half2 	calc_detail 	(half4 w_pos)	{ return calc_detail(w_pos.xyz); }
float3 	calc_reflection	(float3 pos_w, float3 norm_w)
{
    return reflect(normalize(pos_w-eye_position), norm_w);
}
float4	calc_spot 	(out float4 tc_lmap, out float2 tc_att, float4 w_pos, float3 w_norm)	{
	float4 	s_pos	= mul	(L_dynamic_xform, w_pos);
	tc_lmap		= s_pos.xyww;			// projected in ps/ttf
	tc_att 		= float2(s_pos.z);		// z=distance * (1/range)
	float3 	L_dir_n = normalize	(w_pos.xyz - L_dynamic_pos.xyz);
	float 	L_scale	= dot(w_norm,-L_dir_n);
	return 	L_dynamic_color*L_scale*saturate(calc_fogging(w_pos));
}
float4	calc_point 	(out float2 tc_att0, out float2 tc_att1, float4 w_pos, float3 w_norm)	{
	float3 	L_dir_n = normalize	(w_pos.xyz - L_dynamic_pos.xyz);
	float 	L_scale	= dot		(w_norm,-L_dir_n);
	float3	L_tc 	= (w_pos.xyz - L_dynamic_pos.xyz) * L_dynamic_pos.w + 0.5;	// tc coords
	tc_att0		= L_tc.xz;
	tc_att1		= L_tc.xy;
	return 	L_dynamic_color*L_scale*saturate(calc_fogging(w_pos));
}
float3	calc_sun		(float3 norm_w)	{ return L_sun_color*max(dot((norm_w),-L_sun_dir_w),0.0); 		}
float3 	calc_model_hemi 	(float3 norm_w)	{ return (norm_w.y*0.5+0.5)*L_dynamic_props.w*L_hemi_color.rgb; }
float3	calc_model_lq_lighting	(float3 norm_w) { return calc_model_hemi(norm_w) + L_ambient.rgb + L_dynamic_props.xyz*calc_sun(norm_w); 	}
float3 	_calc_model_hemi 	(float3 norm_w)	{ return max(0.0,norm_w.y)*0.2*L_hemi_color.rgb; 				}
float3	_calc_model_lq_lighting	(float3 norm_w) { return calc_model_hemi(norm_w) + L_ambient.rgb + 0.5*calc_sun(norm_w); 	}
float4 	calc_model_lmap 	(float3 pos_w)	{
	float3  pos_wc	= clamp		(pos_w,m_plmap_clamp[0].xyz,m_plmap_clamp[1].xyz);	// clamp to BBox
	float4 	pos_w4c	= float4	(pos_wc,1.0);
	float4 	plmap 	= mul		(m_plmap_xform,pos_w4c);				// calc plmap tc
	return  plmap.xyww;
}

struct 	v_lmap
{
	float4	P;	// POSITION			// (float,float,float,1)
	float4	N;	// NORMAL			// (nx,ny,nz,hemi occlusion)
	float4	T;	// TANGENT
	float4	B;	// BINORMAL
	float2	uv0;	// TEXCOORD0		// (base)
	float2	uv1;	// TEXCOORD1		// (lmap/compressed)
};
struct	v_vert
{
	float4	P;	// POSITION		// (float,float,float,1)
	float4	N;	// NORMAL		// (nx,ny,nz,hemi occlusion)
	float4	T;	// TANGENT
	float4	B;	// BINORMAL
	float4	color;	// COLOR0		// (r,g,b,dir-occlusion)
	float2	uv0;	// TEXCOORD0	// (u0,v0)
};
struct 	v_model
{
	float4	pos;	// POSITION	// (float,float,float,1)
	float3	norm;	// NORMAL	// (nx,ny,nz)
	float3	T;	// TANGENT	// (nx,ny,nz)
	float3	B;	// BINORMAL	// (nx,ny,nz)
	float2	tc;	// TEXCOORD0	// (u,v)
#ifdef SKIN_COLOR
	float3 	rgb_tint;
#endif
};
struct	v_detail
{
	float4	pos;	// POSITION	// (float,float,float,1)
	float4	misc;	// TEXCOORD0	// (u(Q),v(Q),frac,matrix-id)
};
struct 	vf_spot
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0	// base
	float4	tc1;	// TEXCOORD1	// lmap, projected
	float2	tc2;	// TEXCOORD2	// att + clipper
#ifdef DL_DETAILS
	float2	tcd;	// TEXCOORD3	// details
#endif
	float4	color;	// COLOR0
};
struct 	vf_point
{
	float4	hpos;	// POSITION
	float2	tc0;	// TEXCOORD0	// base
	float2	tc1;	// TEXCOORD1	// att1 + clipper
	float2	tc2;	// TEXCOORD2	// att2 + clipper
#ifdef DL_DETAILS
	float2	tcd;	// TEXCOORD3	// details
#endif
	float4	color;	// COLOR0
};
//////////////////////////////////////////////////////////////////////////////////////////
uniform sampler2D 	s_base;
uniform samplerCube 	s_env;
uniform sampler2D 	s_lmap;
uniform sampler2D 	s_hemi;
uniform sampler2D 	s_att;
uniform sampler2D 	s_detail;

#define def_distort	half(0.05)	// we get -0.5 .. 0.5 range, this is -512 .. 512 for 1024, so scale it

float3	v_hemi 		(float3 n)		{	return L_hemi_color.rgb/* *(.5f + .5f*n.y) */; 		}
float3	v_hemi_wrap	(float3 n, float w)	{	return L_hemi_color.rgb/* *(w + (1-w)*n.y) */; 		}
float3 	v_sun 		(float3 n)		{	return L_sun_color*max(0.0,dot(n,-L_sun_dir_w));		}
float3 	v_sun_wrap	(float3 n, float w)	{	return L_sun_color*(w+(1.0-w)*dot(n,-L_sun_dir_w));	}
half3	p_hemi		(float2 tc) 	{
	half4	t_lmh 	= tex2D		(s_hemi, tc);
#ifdef R1_SOC
	// Тень Чернобыля: в картах освещения её уровней свет неба записан в цвет (альфа пустая) --
	// иначе стены, куда не светит солнце, выходили чёрными (сверка с ПК-оригиналом 15.10).
	return  half3(dot(t_lmh.rgb, half3(1.0/3.0)));
#else
	return  half3(t_lmh.a);
#endif
}

// HLSL сам отбрасывал w у нормали из float4 (D3DCOLOR); здесь -- перегрузки.
half3 	unpack_normal	(half4 v)	{ return unpack_normal(v.xyz); }
half3 	unpack_bx2	(half4 v)	{ return unpack_bx2(v.xyz); }
half3 	unpack_bx4	(half4 v)	{ return unpack_bx4(v.xyz); }

// ps_1_1: выборка по float4 шла с проективным делением (D3DTTFF_PROJECTED,
// b_ps1x_ProjectiveDivide у сэмплера) -- r1 так читает проективную карту света.
#undef tex2D
vec4	tex2D	(sampler2D s, vec2 tc)	{ return texture(s, tc); }
vec4	tex2D	(sampler2D s, vec4 tc)	{ return textureProj(s, tc); }

// ---- обёртки gl_r1: межстадийные переменные -- всегда vec4 (сочетания
// вершинного и пиксельного шейдеров в r1 не всегда совпадают по размеру полей).
vec4	r1_pad	(float v)	{ return vec4(v, 0.0, 0.0, 0.0); }
vec4	r1_pad	(vec2 v)	{ return vec4(v, 0.0, 0.0); }
vec4	r1_pad	(vec3 v)	{ return vec4(v, 0.0); }
vec4	r1_pad	(vec4 v)	{ return v; }

// Конец пиксельного шейдера: туман и альфа-тест, которые в DX9 делал
// фиксированный конвейер. fog -- множитель из вершинного шейдера (1 -- без
// тумана), как oFog; тест пропускает альфу строго больше порога (D3DCMP_GREATER).
#ifdef R1_PS
vec4	r1_ps_final	(vec4 c, float fog)
{
	if (r1_ffp.y > 0.5)
		c.rgb	= mix(fog_color.rgb, c.rgb, saturate(fog));
	if (c.a <= r1_ffp.x)
		discard;
	return c;
}
#endif // R1_PS

#endif // COMMON_H
