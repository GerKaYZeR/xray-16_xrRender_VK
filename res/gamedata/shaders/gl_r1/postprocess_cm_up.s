-- postprocess_cm.s, но источник -- уже растянутый на экран кадр (upscale.h)
-- normal color mapped pp (перенос r1/postprocess_cm.s; вершинная программа -- как у postprocess.s)
function normal        (shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl_2c3uv","postprocess")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")		:texture("$user$rendertarget_color_map")		: clamp() : f_linear ()
	shader:sampler	("s_base1")    	:texture("$user$rendertarget_color_map")		: clamp() : f_linear ()
	shader:sampler	("s_noise")		:texture(t_noise)	: f_linear ()
end

function l_special        (shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl_2c3uv","postprocess_cm_pre")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")		:texture("$user$upscale")		: clamp() : f_linear ()
	shader:sampler	("s_grad0")    	:texture("$user$cmap0")	: clamp() : f_linear ()
	shader:sampler	("s_grad1")    	:texture("$user$cmap1")	: clamp() : f_linear ()
end
