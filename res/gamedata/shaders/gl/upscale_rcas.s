-- растяжка кадра меньше экрана: см. upscale.h
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("stub_notransform_postpr","upscale_rcas")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base0")	:texture("$user$upscale")	: clamp() : f_linear ()
end
