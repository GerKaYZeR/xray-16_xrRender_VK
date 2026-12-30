function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("wmark",	"wmarkmult")
			: sorting	(2, false)
			: blend		(true,blend.destcolor,blend.srccolor)
			: aref 		(false,0)
			: zb 		(true,false)
			: fog		(true)
			: wmark		(true)
	shader:sampler	("s_base")      :texture	(t_base)
end

-- Проходов света (l_spot, l_point) нет намеренно: декаль умножается на уже освещённую поверхность (sorting 2).
-- Отдельным проходом её нейтральный серый прибавлялся бы к свету -- белое пятно под фонарём и лампой.
