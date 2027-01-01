-- затенение углов и стыков, сглаживание: см. copy_r1p_ssr в R1P_Reflection.cpp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1p_ao_blur","r1p_ao_blur")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")	:texture(t_base)	: clamp() : f_none ()
end
