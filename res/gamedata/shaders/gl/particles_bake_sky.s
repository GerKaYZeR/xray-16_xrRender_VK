function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("particle",	"particle_bake_sky")
			: blend		(true,blend.one,blend.invsrcalpha)
			: aref 		(false,0)
			: zb 		(true,false)
			: fog		(false)
	shader:sampler	("s_base")      :texture	(t_base) : clamp () : f_linear ()
end
