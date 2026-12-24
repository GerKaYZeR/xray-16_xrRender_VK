function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("stub_notransform_t_menu","distort")
			: fog	(false)
			: zb 	(false,false)
	shader:sampler	("s_base")	:texture("$user$menu_full0")	: clamp() : f_linear ()
	shader:sampler	("s_distort")  	:texture("$user$menu_full1")	: clamp() : f_linear ()
end
