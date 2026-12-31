-- лучи солнца, меньшее разрешение: см. R1P_SunShafts.cpp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1p_shafts","r1p_shafts")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_depth0")	:texture(t_base)	: clamp() : f_none ()
end
