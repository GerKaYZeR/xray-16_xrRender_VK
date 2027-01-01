-- затенение углов и стыков, черновой проход: см. copy_r1p_ssr в R1P_Reflection.cpp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1p_ao","r1p_ao")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_depth0")	:texture(t_base)	: clamp() : f_none ()
end
