-- postprocess.s, но источник -- уже растянутый на экран кадр (upscale.h)
-- normal pp
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl_2c3uv","postprocess")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")	:texture("$user$upscale")		: clamp() : f_linear ()
	shader:sampler	("s_base1")    	:texture("$user$upscale")		: clamp() : f_linear ()
	shader:sampler	("s_noise")    	:texture(t_noise)	: f_linear ()
end
