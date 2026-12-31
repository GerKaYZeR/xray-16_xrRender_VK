function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("particle",	"particle_bake_a")
			: blend		(true,blend.one,blend.invsrcalpha)
			: aref 		(false,0)
			: zb 		(false,false)
			: fog		(false)
	shader:sampler	("s_base")      :texture	(t_base) : clamp ()
end
