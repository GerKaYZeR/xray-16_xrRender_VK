-- лучи солнца поверх мира: см. R1P_SunShafts.cpp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1p_shafts_add","r1p_shafts_add")
			: fog	(false)
			: zb 	(false,false)
			: blend	(true, blend.one, blend.invsrccolor)
	shader:sampler	("s_base0")	:texture(t_base)	: clamp() : f_linear ()
	shader:sampler	("s_depth0")	:texture(t_second)	: clamp() : f_none ()
end
