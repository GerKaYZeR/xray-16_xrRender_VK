-- растяжка кадра меньше экрана: см. upscale.h
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl_2c3uv","upscale_rcas")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")	:texture("$user$upscale")	: clamp() : f_linear ()
end
