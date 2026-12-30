-- цвет цели с расстоянием в альфе: см. R1P_Reflection.cpp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1p_copy","r1p_copy")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")	:texture(t_base)	: clamp() : f_linear ()
	shader:sampler	("s_depth0")	:texture(t_second)	: clamp() : f_none ()
end
