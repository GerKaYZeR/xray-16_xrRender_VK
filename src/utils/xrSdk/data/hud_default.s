-- Интерфейс: картинка с прозрачностью. В играх серии его описывает shaders.xr, своей игре хватает скрипта.
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl","stub_default")
			: fog		(false)
			: zb 		(false,false)
			: blend		(true,blend.srcalpha,blend.invsrcalpha)
	shader:sampler	("s_base")       :texture  (t_base)
end
