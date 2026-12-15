extends SceneTree

const SIZE := Vector2i(162, 101)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var plane: MeshInstance3D
var blocker: MeshInstance3D
var hair_mat := YutrelMaterial.new()
var failures := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error(message)


func snapshot(frames := 3) -> Image:
	for i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func rgb_max(c: Color) -> float:
	return maxf(absf(c.r), maxf(absf(c.g), absf(c.b)))


func center_pixel(img: Image) -> Color:
	return img.get_pixelv(SIZE / 2)


func set_sun_dir(L: Vector3) -> void:
	# DirectionalLight3D local +Z points toward the light source L.
	var d := L.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func reset_hair() -> void:
	hair_mat.set_shader_parameter("albedo", Vector3(0.6, 0.35, 0.2))
	hair_mat.set_shader_parameter("roughness", 0.30)
	hair_mat.set_shader_parameter("specular", 0.5)
	hair_mat.set_shader_parameter("scatter", 0.5)
	hair_mat.set_shader_parameter("backlit", 0.5)
	hair_mat.set_shader_parameter("tangent_dir", Vector3(0.0, 1.0, 0.0))
	hair_mat.set_shader_parameter("alpha_value", 1.0)
	hair_mat.set_shader_parameter("dither_strength", 0.0)


func test_marschner_lobes() -> void:
	reset_hair()
	sun.shadow_enabled = false
	sun.show()
	sky.sky_intensity = 0.0

	# 1. Isolate R lobe (albedo=0, scatter=0, backlit=0, specular=0.5):
	# At T=(0,1,0), V=(0,0,1), cos_phi=+1, R peaks near sin(theta_L) ~ -0.14 (toward tip).
	hair_mat.set_shader_parameter("albedo", Vector3.ZERO)
	hair_mat.set_shader_parameter("roughness", 0.25)
	hair_mat.set_shader_parameter("specular", 0.5)
	hair_mat.set_shader_parameter("scatter", 0.0)
	hair_mat.set_shader_parameter("backlit", 0.0)
	set_sun_dir(Vector3(0.0, -0.14, sqrt(1.0 - 0.14 * 0.14)))
	var r_peak := center_pixel(await snapshot())
	set_sun_dir(Vector3(0.0, 0.14, sqrt(1.0 - 0.14 * 0.14)))
	var r_opp := center_pixel(await snapshot())
	print("HAIR R_lobe peak(-0.14)=%s opp(+0.14)=%s" % [r_peak, r_opp])
	check(r_peak.r > 0.05 and absf(r_peak.r - r_peak.b) < 0.001 and r_peak.r > r_opp.r * 2.0,
			"R lobe is achromatic and longitudinally shifted toward -0.14")

	# 2. Isolate TRT lobe (albedo colored, specular=0, scatter=0, backlit=0):
	# Peaks near sin(theta_L) ~ +0.14 at cos_phi = +1 and drops sharply at cos_phi = -1.
	hair_mat.set_shader_parameter("albedo", Vector3(0.8, 0.5, 0.25))
	hair_mat.set_shader_parameter("specular", 0.0)
	set_sun_dir(Vector3(0.0, 0.14, sqrt(1.0 - 0.14 * 0.14)))
	var trt_peak := center_pixel(await snapshot())
	set_sun_dir(Vector3(0.0, -0.14, sqrt(1.0 - 0.14 * 0.14)))
	var trt_opp := center_pixel(await snapshot())
	set_sun_dir(Vector3(0.0, 0.14, -sqrt(1.0 - 0.14 * 0.14)))
	var trt_back := center_pixel(await snapshot())
	print("HAIR TRT_lobe peak(+0.14)=%s opp(-0.14)=%s back=%s" % [trt_peak, trt_opp, trt_back])
	check(trt_peak.r > 0.02 and trt_peak.r > trt_peak.b * 1.8 and trt_peak.r > trt_opp.r * 1.5 and trt_back.r < 0.0005,
			"TRT lobe is colored, shifted toward +0.14, and concentrated at cos_phi=+1")

	# 3. Isolate TT lobe (backlit=1, specular=0, scatter=0) at cos_phi=-1 (Nc.L < 0!):
	# Peaks near sin(theta_L) ~ +0.035; vanishes when backlit = 0.
	hair_mat.set_shader_parameter("backlit", 1.0)
	set_sun_dir(Vector3(0.0, 0.035, -sqrt(1.0 - 0.035 * 0.035)))
	var tt_back := center_pixel(await snapshot())
	set_sun_dir(Vector3(0.0, 0.035, sqrt(1.0 - 0.035 * 0.035)))
	var tt_front := center_pixel(await snapshot())
	hair_mat.set_shader_parameter("backlit", 0.0)
	set_sun_dir(Vector3(0.0, 0.035, -sqrt(1.0 - 0.035 * 0.035)))
	var tt_zero := center_pixel(await snapshot())
	print("HAIR TT_lobe back=%s front=%s backlit0=%s" % [tt_back, tt_front, tt_zero])
	check(tt_back.r > 0.05 and tt_back.r > tt_back.b * 1.4 and tt_back.r > tt_front.r * 3.0 and rgb_max(tt_zero) < 0.0005,
			"TT lobe transmits colored light through backfacing hair and vanishes at backlit=0")

	# 4. Anisotropic tangent rotation: rotating T by 90 deg rotates the R highlight band.
	hair_mat.set_shader_parameter("albedo", Vector3.ZERO)
	hair_mat.set_shader_parameter("roughness", 0.20)
	hair_mat.set_shader_parameter("specular", 0.5)
	hair_mat.set_shader_parameter("backlit", 0.0)
	set_sun_dir(Vector3(0.0, 0.55, 0.835))
	hair_mat.set_shader_parameter("tangent_dir", Vector3(0.0, 1.0, 0.0))
	var rot_vert := center_pixel(await snapshot())
	hair_mat.set_shader_parameter("tangent_dir", Vector3(1.0, 0.0, 0.0))
	var rot_horiz := center_pixel(await snapshot())
	print("HAIR tangent_rotation vert=%s horiz=%s" % [rot_vert, rot_horiz])
	check(rot_horiz.r > rot_vert.r * 3.0, "Rotating hair tangent 90 degrees rotates anisotropic highlight")


func test_edge_cases() -> void:
	reset_hair()
	sun.shadow_enabled = false
	sun.show()
	sky.sky_intensity = 0.0
	for cfg in [
		[Vector3.ZERO, 0.01, Vector3(0, 0, 1), Vector3(0, 0, 1)],
		[Vector3.ZERO, 1.0, Vector3(0, 0, 1), Vector3(0, 0, -1)],
		[Vector3(1, 1, 1), 0.01, Vector3(0, 1, 0), Vector3(0, 1, 0)],
		[Vector3(0.5, 0.3, 0.2), 0.3, Vector3(0, 1, 0), Vector3(0, 0, -1)],
	]:
		hair_mat.set_shader_parameter("albedo", cfg[0])
		hair_mat.set_shader_parameter("roughness", cfg[1])
		hair_mat.set_shader_parameter("tangent_dir", cfg[2])
		set_sun_dir(cfg[3])
		var c := center_pixel(await snapshot(2))
		check(is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and c.r >= 0.0 and c.g >= 0.0 and c.b >= 0.0,
				"Hair BSDF stays finite and non-negative for edge case %s" % [cfg])


func test_transparent_hair_precision() -> void:
	# Forward blending preserves the exact transverse tangent and sub-UNORM albedo.
	# With V = +Z the backlit TT peak is at sin(theta_L) = 0.035.
	reset_hair()
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	hair_mat.set_shader_parameter("albedo", Vector3(1.0, 6.25e-8, 0.0))
	hair_mat.set_shader_parameter("roughness", 0.008)
	hair_mat.set_shader_parameter("specular", 0.0)
	hair_mat.set_shader_parameter("scatter", 0.0)
	hair_mat.set_shader_parameter("backlit", 1.0)
	sky.sky_intensity = 0.0
	sun.shadow_enabled = false
	sun.light_energy = 0.01
	sun.show()
	set_sun_dir(Vector3(0.0, 0.035, -sqrt(1.0 - 0.035 * 0.035)))
	var peak := center_pixel(await snapshot())
	set_sun_dir(Vector3(0.0, 0.0351, -sqrt(1.0 - 0.0351 * 0.0351)))
	var wing := center_pixel(await snapshot())
	# B = 0.5 * 0.008^2. The 0.01 normalization clamp cancels in this ratio.
	var expected := exp(-0.5 * pow(0.0001 / (0.5 * 0.008 * 0.008), 2.0))
	check(peak.r > 0.1 and absf(wing.r / peak.r - expected) < 0.003,
			"Transparent TT preserves sub-0.0001 longitudinal widths")
	check(peak.r > 0.1 and absf(peak.g / peak.r - 0.00025) < 0.00004 and peak.b == 0.0,
			"Backlit TT preserves near-black absorption and exact zero")
	sun.light_energy = 1.0
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE


func test_two_sided_shadows_and_blocker() -> void:
	reset_hair()
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 30.0
	camera.far = 50.0
	hair_mat.set_shader_parameter("albedo", Vector3(0.8, 0.5, 0.3))
	hair_mat.set_shader_parameter("roughness", 0.25)
	hair_mat.set_shader_parameter("specular", 0.0)
	hair_mat.set_shader_parameter("scatter", 0.4)
	hair_mat.set_shader_parameter("backlit", 1.0)
	sky.sky_intensity = 0.0

	# Backlit directional light (Nc.L < 0).
	set_sun_dir(Vector3(0.0, 0.035, -0.9994))
	sun.shadow_enabled = true
	sun.show()

	# 1. CSM two-sided receive + solid blocker zero-leak.
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	blocker.hide()
	var csm_open := center_pixel(await snapshot())
	blocker.show()
	var csm_blocked := center_pixel(await snapshot())
	print("HAIR csm_backlit open=%s blocked=%s" % [csm_open, csm_blocked])
	check(csm_open.r > 0.05 and rgb_max(csm_blocked) < 0.001,
			"CSM delivers backlit hair transmittance and solid blocker stops light leak")

	# A half-opaque shadow makes sqrt(C) * pow(C / luma, 1 - visibility)
	# proportional to C. Use forward blending to preserve the small green channel.
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	hair_mat.set_shader_parameter("albedo", Vector3(1.0, 5e-6, 0.0))
	hair_mat.set_shader_parameter("backlit", 0.0)
	sun.shadow_opacity = 0.5
	sun.light_energy = 128.0
	var tinted := center_pixel(await snapshot())
	check(tinted.r > 1.0 and absf(tinted.g / tinted.r - 5e-6) < 1e-6,
			"Half-shadowed Kajiya-Kay preserves the albedo channel ratio")
	sun.shadow_opacity = 1.0
	sun.light_energy = 1.0
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE
	hair_mat.set_shader_parameter("albedo", Vector3(0.8, 0.5, 0.3))
	hair_mat.set_shader_parameter("backlit", 1.0)

	# 2. RT directional shadow two-sided receive + solid blocker zero-leak.
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	blocker.hide()
	var rt_open := center_pixel(await snapshot(6))
	blocker.show()
	var rt_blocked := center_pixel(await snapshot(6))
	print("HAIR rt_sun_backlit open=%s blocked=%s" % [rt_open, rt_blocked])
	check(rt_open.r > 0.05 and rgb_max(rt_blocked) < 0.001,
			"RT directional shadow traces two-sided hair without back-face auto-occlusion or wall leak")

	# 3. RT local light two-sided receive + solid blocker zero-leak.
	sun.hide()
	var local := OmniLight3D.new()
	local.position = Vector3(0.0, 0.02, -0.6)
	local.omni_range = 3.0
	local.light_energy = 2.0
	local.shadow_enabled = true
	view.add_child(local)
	blocker.hide()
	var loc_open := center_pixel(await snapshot())
	blocker.show()
	var loc_blocked := center_pixel(await snapshot())
	print("HAIR rt_local_backlit open=%s blocked=%s" % [loc_open, loc_blocked])
	check(loc_open.r > 0.02 and rgb_max(loc_blocked) < 0.001,
			"RT local shadow traces two-sided hair transmittance and respects opaque blocker")
	local.free()
	blocker.hide()

	# 4. Local light distance attenuation must NOT shift Kajiya-Kay shadow saturation color (P0 #1).
	hair_mat.set_shader_parameter("albedo", Vector3(0.8, 0.35, 0.12))
	hair_mat.set_shader_parameter("roughness", 0.35)
	hair_mat.set_shader_parameter("specular", 0.0)
	hair_mat.set_shader_parameter("scatter", 0.85)
	hair_mat.set_shader_parameter("backlit", 0.0)
	var dist_light := OmniLight3D.new()
	dist_light.omni_range = 20.0
	dist_light.omni_attenuation = 2.0
	dist_light.shadow_enabled = false
	view.add_child(dist_light)
	var d_near := 0.5
	var d_far := 2.0
	var att_near := pow(1.0 - pow(d_near / 20.0, 4.0), 2.0) / (d_near * d_near)
	var att_far := pow(1.0 - pow(d_far / 20.0, 4.0), 2.0) / (d_far * d_far)
	dist_light.position = Vector3(0.0, 0.0, d_near)
	dist_light.light_energy = 1.0 / att_near
	var near_col := center_pixel(await snapshot())
	dist_light.position = Vector3(0.0, 0.0, d_far)
	dist_light.light_energy = 1.0 / att_far
	var far_col := center_pixel(await snapshot())
	print("HAIR local_dist_invariance near=%s far=%s" % [near_col, far_col])
	check(near_col.r > 0.05 and rgb_max(near_col - far_col) < 0.005,
			"Matched-irradiance local lights at different distances produce identical hair scattering color")
	dist_light.free()


func test_indirect_and_lumen() -> void:
	reset_hair()
	sun.hide()
	blocker.hide()

	# Zero incident light -> exact zero output.
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	var dark := center_pixel(await snapshot())
	check(rgb_max(dark) < 0.0001, "Zero incident light produces zero hair output")

	# White IBL sky stays energy-bounded <= 1.01.
	hair_mat.set_shader_parameter("albedo", Vector3.ONE)
	hair_mat.set_shader_parameter("scatter", 1.0)
	hair_mat.set_shader_parameter("specular", 0.5)
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	var ibl_white := center_pixel(await snapshot())
	print("HAIR ibl_white=%s" % [ibl_white])
	check(ibl_white.r > 0.1 and rgb_max(ibl_white) <= 1.01, "Hair IBL white furnace stays bounded <= 1.01")

	# Lumen GI spherical integration lights hair cleanly with zero validation errors.
	hair_mat.set_shader_parameter("albedo", Vector3(0.5, 0.35, 0.2))
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var lumen_c := center_pixel(await snapshot(16))
	print("HAIR lumen=%s" % [lumen_c])
	check(is_finite(lumen_c.r) and lumen_c.r > 0.05 and rgb_max(lumen_c) <= 1.01,
			"Lumen GI integrates and composites Hair cleanly")


func test_temporal_dither() -> void:
	reset_hair()
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sun.shadow_enabled = false
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	sun.show()
	blocker.show() # Dark backdrop behind masked hair quad.
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_MASK
	hair_mat.alpha_cutoff = 0.35
	hair_mat.set_shader_parameter("albedo", Vector3(0.9, 0.9, 0.9))
	hair_mat.set_shader_parameter("scatter", 1.0)
	hair_mat.set_shader_parameter("dither_strength", 1.0)

	# 1. With FSR2 OFF (has_temporal_aa == false), alpha=0.25 < 0.35 is fully discarded (sees dark wall).
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 30.0
	hair_mat.set_shader_parameter("alpha_value", 0.25)
	var no_taa := center_pixel(await snapshot(3))

	# 2. With FSR2 Native AA ON (has_temporal_aa == true), alpha=0.25 dithers and blends smoothly over wall.
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	var with_taa := center_pixel(await snapshot(16))
	print("HAIR dither no_taa=%s with_taa=%s" % [no_taa, with_taa])
	check(is_finite(with_taa.r) and with_taa.r > no_taa.r + 0.01,
			"dither_alpha_mask stays hard-cutoff without TAA and resolves partial coverage under FSR2")
	hair_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	blocker.hide()


func run_test() -> void:
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 0.5
	camera.position.z = 1.0
	view.add_child(camera)
	camera.make_current()

	sky = YutrelEnvironment.new()
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.output_debanding_enabled = false
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.shadow_rt_half_resolution = false
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.add_child(sky)

	sun = DirectionalLight3D.new()
	sun.directional_shadow_max_distance = 10.0
	view.add_child(sun)

	hair_mat.shader = load("res://hair_test.slang")
	hair_mat.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	check(hair_mat.shader != null and hair_mat.shader.get_last_error().is_empty(), "Compile HairSurface shader")

	plane = MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(2.0, 2.0)
	plane.mesh = quad
	plane.material_override = hair_mat
	view.add_child(plane)

	# Opaque wall behind hair card at z = -0.3 to verify solid occlusion.
	blocker = MeshInstance3D.new()
	var wall := BoxMesh.new()
	wall.size = Vector3(4.0, 4.0, 0.1)
	blocker.mesh = wall
	var wall_mat := YutrelMaterial.new()
	wall_mat.set_shader_parameter("base_color", Color(0.2, 0.2, 0.2, 1.0))
	blocker.material_override = wall_mat
	blocker.position = Vector3(0.0, 0.0, -0.3)
	blocker.hide()
	view.add_child(blocker)

	await test_marschner_lobes()
	await test_edge_cases()
	await test_transparent_hair_precision()
	await test_two_sided_shadows_and_blocker()
	await test_indirect_and_lumen()
	await test_temporal_dither()
	print("HAIR RUNTIME PASS" if failures == 0 else "HAIR RUNTIME FAIL")
	quit(failures)
