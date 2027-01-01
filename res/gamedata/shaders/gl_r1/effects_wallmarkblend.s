function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("wmark_blend",	"vert")
			: sorting	(2, false)
			: blend		(true,blend.srcalpha,blend.invsrcalpha)
			: aref 		(true,0)
			: zb 		(true,false)
			: fog		(true)
	shader:sampler	("s_base")      :texture	(t_base)
end

-- Свет ламп и фонаря ложится с прозрачностью декали. По умолчанию он прибавляется (one, one) у каждой точки, где альфа
-- больше нуля: серый фон под мягким краем светился глухой каймой вокруг букв и мусора.
function l_spot    (shader, t_base, t_second, t_detail)
	r1_lspot	(shader, t_base, "wmark_spot")
	shader:sorting(2, false)
	shader:blend(true, blend.srcalpha, blend.one)
end

function l_point  (shader, t_base, t_second, t_detail)
	r1_lpoint	(shader, t_base, "wmark_point")
	shader:sorting(2, false)
	shader:blend(true, blend.srcalpha, blend.one)
end
