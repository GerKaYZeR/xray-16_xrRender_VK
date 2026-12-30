#ifndef UPSCALE_H
#define UPSCALE_H

// Растяжка кадра, нарисованного мельче экрана («Разрешение рендеринга» меньше 100 %), с сохранением чёткости:
//   ups_sgsr -- Snapdragon Game Super Resolution 1 (Qualcomm), один проход;
//   ups_easu + ups_rcas -- FidelityFX Super Resolution 1 (AMD), растяжка и резкость, два прохода.
// Работают по одному готовому кадру: векторы движения и прошлые кадры не нужны.
//
// ---- FidelityFX Super Resolution 1.0 (ups_easu, ups_rcas)
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
//
// ---- Snapdragon Game Super Resolution 1 (ups_sgsr)
// Copyright (c) 2023, Qualcomm Innovation Center, Inc. All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice,
//    this list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its contributors
//    may be used to endorse or promote products derived from this software
//    without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
// SPDX-License-Identifier: BSD-3-Clause

uniform sampler2D 	s_base0;
uniform highp vec4 	upscale_src;	// xy -- размер текселя источника, zw -- правый верхний край занятой кадром части
uniform float 		upscale_sharp;	// резкость (r__upscale_sharp): у RCAS множитель 0-1, у SGSR 1 сила края от 1

// Соседи -- только из занятой части цели: за ней лежит старое содержимое.
highp vec2 ups_clamp(highp vec2 uv)
{
	return clamp(uv, upscale_src.xy, upscale_src.zw - upscale_src.xy);
}

// ---------------------------------------------------------------- SGSR 1
float ups_lanczos2(float x)
{
	float wA = x - 4.0;
	float wB = x * wA - wA;
	wA *= wA;
	return wB * wA;
}

vec2 ups_weight(float dx, float dy, float c, float k)
{
	float w = ups_lanczos2((dx * dx + dy * dy) * 0.55 + clamp(abs(c) * k, 0.0, 1.0));
	return vec2(w, w * c);
}

vec3 ups_sgsr(highp vec2 uv)
{
	vec3 color = textureLod(s_base0, uv, 0.0).rgb;

	highp vec2 pos = uv / upscale_src.xy + vec2(-0.5, 0.5);
	highp vec2 cell = floor(pos);
	highp vec2 coord = cell * upscale_src.xy;
	vec2 pl = vec2(pos - cell);
	vec4 left = textureGather(s_base0, ups_clamp(coord), 1);

	// Ровное место -- обычной выборки достаточно.
	float edge = abs(left.z - left.y) + abs(color.g - left.y) + abs(color.g - left.z);
	if (edge <= 8.0 / 255.0)
		return color;

	coord.x += upscale_src.x;
	vec4 right = textureGather(s_base0, ups_clamp(coord + vec2(upscale_src.x, 0.0)), 1);
	vec4 updn;
	updn.xy = textureGather(s_base0, ups_clamp(coord + vec2(0.0, -upscale_src.y)), 1).wz;
	updn.zw = textureGather(s_base0, ups_clamp(coord + vec2(0.0, upscale_src.y)), 1).yx;

	float mean = (left.y + left.z + right.x + right.w) * 0.25;
	left -= mean;
	right -= mean;
	updn -= mean;
	float center = color.g - mean;

	float sum = dot(abs(left), vec4(1.0)) + dot(abs(right), vec4(1.0)) + dot(abs(updn), vec4(1.0));
	float k = 2.181818 / max(sum, 1e-4);

	vec2 a = ups_weight(pl.x, pl.y + 1.0, updn.x, k);
	a += ups_weight(pl.x - 1.0, pl.y + 1.0, updn.y, k);
	a += ups_weight(pl.x - 1.0, pl.y - 2.0, updn.z, k);
	a += ups_weight(pl.x, pl.y - 2.0, updn.w, k);
	a += ups_weight(pl.x + 1.0, pl.y - 1.0, left.x, k);
	a += ups_weight(pl.x, pl.y - 1.0, left.y, k);
	a += ups_weight(pl.x, pl.y, left.z, k);
	a += ups_weight(pl.x + 1.0, pl.y, left.w, k);
	a += ups_weight(pl.x - 1.0, pl.y - 1.0, right.x, k);
	a += ups_weight(pl.x - 2.0, pl.y - 1.0, right.y, k);
	a += ups_weight(pl.x - 2.0, pl.y, right.z, k);
	a += ups_weight(pl.x - 1.0, pl.y, right.w, k);

	float hi = max(max(left.y, left.z), max(right.x, right.w));
	float lo = min(min(left.y, left.z), min(right.x, right.w));
	float y = clamp(upscale_sharp * a.y / a.x, lo, hi);
	float delta = clamp(y - center, -23.0 / 255.0, 23.0 / 255.0);
	return clamp(color + vec3(delta), 0.0, 1.0);
}

// ---------------------------------------------------------------- FSR 1: EASU
void ups_easu_dir(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE)
{
	float dirX = lD - lB;
	float lenX = clamp(abs(dirX) / max(max(abs(lD - lC), abs(lC - lB)), 1e-4), 0.0, 1.0);
	float dirY = lE - lA;
	float lenY = clamp(abs(dirY) / max(max(abs(lE - lC), abs(lC - lA)), 1e-4), 0.0, 1.0);
	dir += vec2(dirX, dirY) * w;
	len += (lenX * lenX + lenY * lenY) * w;
}

void ups_easu_tap(inout vec4 acc, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c)
{
	vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len;
	float d2 = min(dot(v, v), clp);
	float wB = 0.4 * d2 - 1.0;
	float wA = lob * d2 - 1.0;
	wB *= wB;
	wA *= wA;
	float w = (1.5625 * wB - 0.5625) * wA;
	acc += vec4(c * w, w);
}

vec3 ups_easu(highp vec2 uv)
{
	highp vec2 pos = uv / upscale_src.xy - 0.5;
	highp vec2 cell = floor(pos);
	vec2 pp = vec2(pos - cell);

	//    b c
	//  e f g h
	//  i j k l
	//    n o
	highp vec2 p0 = (cell + vec2(1.0, -1.0)) * upscale_src.xy;
	highp vec2 p1 = ups_clamp((cell + vec2(0.0, 1.0)) * upscale_src.xy);
	highp vec2 p2 = ups_clamp((cell + vec2(2.0, 1.0)) * upscale_src.xy);
	highp vec2 p3 = ups_clamp((cell + vec2(1.0, 3.0)) * upscale_src.xy);
	p0 = ups_clamp(p0);
	vec4 bcR = textureGather(s_base0, p0, 0), bcG = textureGather(s_base0, p0, 1), bcB = textureGather(s_base0, p0, 2);
	vec4 ijR = textureGather(s_base0, p1, 0), ijG = textureGather(s_base0, p1, 1), ijB = textureGather(s_base0, p1, 2);
	vec4 klR = textureGather(s_base0, p2, 0), klG = textureGather(s_base0, p2, 1), klB = textureGather(s_base0, p2, 2);
	vec4 noR = textureGather(s_base0, p3, 0), noG = textureGather(s_base0, p3, 1), noB = textureGather(s_base0, p3, 2);
	vec4 bcL = 0.5 * (bcR + bcB) + bcG;	// b c - -
	vec4 ijL = 0.5 * (ijR + ijB) + ijG;	// i j f e
	vec4 klL = 0.5 * (klR + klB) + klG;	// k l h g
	vec4 noL = 0.5 * (noR + noB) + noG;	// - - o n

	vec2 dir = vec2(0.0);
	float len = 0.0;
	ups_easu_dir(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bcL.x, ijL.w, ijL.z, klL.w, ijL.y);
	ups_easu_dir(dir, len, pp.x * (1.0 - pp.y), bcL.y, ijL.z, klL.w, klL.z, klL.x);
	ups_easu_dir(dir, len, (1.0 - pp.x) * pp.y, ijL.z, ijL.x, ijL.y, klL.x, noL.w);
	ups_easu_dir(dir, len, pp.x * pp.y, klL.w, ijL.y, klL.x, klL.y, noL.z);

	float d = dot(dir, dir);
	dir = d < 1.0 / 32768.0 ? vec2(1.0, 0.0) : dir * inversesqrt(d);
	len *= 0.5;
	len *= len;
	float stretch = 1.0 / max(abs(dir.x), abs(dir.y));
	vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
	float lob = 0.5 - 0.29 * len;
	float clp = 1.0 / lob;

	vec3 b = vec3(bcR.x, bcG.x, bcB.x), c = vec3(bcR.y, bcG.y, bcB.y);
	vec3 i = vec3(ijR.x, ijG.x, ijB.x), j = vec3(ijR.y, ijG.y, ijB.y);
	vec3 f = vec3(ijR.z, ijG.z, ijB.z), e = vec3(ijR.w, ijG.w, ijB.w);
	vec3 k = vec3(klR.x, klG.x, klB.x), l = vec3(klR.y, klG.y, klB.y);
	vec3 h = vec3(klR.z, klG.z, klB.z), g = vec3(klR.w, klG.w, klB.w);
	vec3 o = vec3(noR.z, noG.z, noB.z), n = vec3(noR.w, noG.w, noB.w);

	vec4 acc = vec4(0.0);
	ups_easu_tap(acc, vec2( 0.0, -1.0) - pp, dir, len2, lob, clp, b);
	ups_easu_tap(acc, vec2( 1.0, -1.0) - pp, dir, len2, lob, clp, c);
	ups_easu_tap(acc, vec2(-1.0,  1.0) - pp, dir, len2, lob, clp, i);
	ups_easu_tap(acc, vec2( 0.0,  1.0) - pp, dir, len2, lob, clp, j);
	ups_easu_tap(acc, vec2( 0.0,  0.0) - pp, dir, len2, lob, clp, f);
	ups_easu_tap(acc, vec2(-1.0,  0.0) - pp, dir, len2, lob, clp, e);
	ups_easu_tap(acc, vec2( 1.0,  1.0) - pp, dir, len2, lob, clp, k);
	ups_easu_tap(acc, vec2( 2.0,  1.0) - pp, dir, len2, lob, clp, l);
	ups_easu_tap(acc, vec2( 2.0,  0.0) - pp, dir, len2, lob, clp, h);
	ups_easu_tap(acc, vec2( 1.0,  0.0) - pp, dir, len2, lob, clp, g);
	ups_easu_tap(acc, vec2( 1.0,  2.0) - pp, dir, len2, lob, clp, o);
	ups_easu_tap(acc, vec2( 0.0,  2.0) - pp, dir, len2, lob, clp, n);

	vec3 lo = min(min(f, g), min(j, k));
	vec3 hi = max(max(f, g), max(j, k));
	return clamp(acc.rgb / acc.w, lo, hi);
}

// ---------------------------------------------------------------- FSR 1: RCAS (источник -- уже в размер экрана)
#define UPS_RCAS_LIMIT	0.1875

vec3 ups_rcas(highp vec2 uv)
{
	highp ivec2 p = ivec2(uv / upscale_src.xy);
	highp ivec2 last = textureSize(s_base0, 0) - 1;
	vec3 e = texelFetch(s_base0, p, 0).rgb;
	vec3 b = texelFetch(s_base0, clamp(p + ivec2( 0, -1), ivec2(0), last), 0).rgb;
	vec3 d = texelFetch(s_base0, clamp(p + ivec2(-1,  0), ivec2(0), last), 0).rgb;
	vec3 f = texelFetch(s_base0, clamp(p + ivec2( 1,  0), ivec2(0), last), 0).rgb;
	vec3 h = texelFetch(s_base0, clamp(p + ivec2( 0,  1), ivec2(0), last), 0).rgb;

	vec3 lo = min(min(b, d), min(f, h));
	vec3 hi = max(max(b, d), max(f, h));
	vec3 hitMin = min(lo, e) / max(4.0 * hi, vec3(1e-4));
	vec3 hitMax = (1.0 - max(hi, e)) / min(4.0 * lo - 4.0, vec3(-1e-4));
	vec3 lobes = max(-hitMin, hitMax);
	float lobe = max(-UPS_RCAS_LIMIT, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * upscale_sharp;
	return clamp((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 0.0, 1.0);
}

#endif
