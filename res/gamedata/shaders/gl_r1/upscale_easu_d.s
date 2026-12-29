-- растяжка кадра меньше экрана: см. upscale.h
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl_2c3uv","upscale_easu_d")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_distort")  	:texture(t_distort)	: clamp() : f_linear ()
	shader:sampler	("s_base0")	:texture(t_rt)	: clamp() : f_linear ()
end
