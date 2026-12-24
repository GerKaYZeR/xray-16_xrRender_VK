-- Call of Pripyat draws its fonts with this script (Clear Sky took "hud\font"
-- from shaders.xr, so gl_r1 never had it). Screen-space vertices go through
-- r1_tl, like hud_font2.
function normal		(shader, t_base, t_second, t_detail)
	shader:begin	("r1_tl","hud_font")
			: fog		(false)
			: zb 		(false,false)
			: blend		(true,blend.srcalpha,blend.invsrcalpha)
 	shader:sampler	("s_base")       :texture  (t_base)
end
