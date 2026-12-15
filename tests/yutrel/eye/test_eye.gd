extends SceneTree

# Partial 8x8 tiles exercise classify/dispatch bounds on both axes.
const SIZE := Vector2i(162, 101)
const EDGE := 81
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var plane: MeshInstance3D
var profile_a := YutrelSubsurfaceProfile.new()
var profile_b := YutrelSubsurfaceProfile.new()
var eye_mat := YutrelMaterial.new()
var mix_mat := YutrelMaterial.new()
var std_mat := YutrelMaterial.new()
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


func rgb_error(c: Color) -> float:
	return maxf(absf(c.r), maxf(absf(c.g), absf(c.b)))


func image_error(a: Image, b: Image) -> float:
	var error := 0.0
	for y in SIZE.y:
		for x in SIZE.x:
			error = maxf(error, rgb_error(a.get_pixel(x, y) - b.get_pixel(x, y)))
	return error


func column(image: Image, x: int) -> Color:
	var total := Color(0, 0, 0, 0)
	for y in range(16, SIZE.y - 16):
		total += image.get_pixel(x, y)
	return total / float(SIZE.y - 32)


func reset_eye_params() -> void:
	eye_mat.set_shader_parameter("albedo", Vector3(0.5, 0.4, 0.3))
	eye_mat.set_shader_parameter("roughness", 0.06)
	eye_mat.set_shader_parameter("specular", 0.25860856)
	eye_mat.set_shader_parameter("iris_mask", 0.0)
	eye_mat.set_shader_parameter("iris_distance", 0.0)
	eye_mat.set_shader_parameter("cornea_normal_dir", Vector3(0.0, 0.0, 1.0))
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(0.0, 0.0, 1.0))
	eye_mat.set_shader_parameter("light_step", false)
	eye_mat.set_shader_parameter("limbus_ramp", false)
	eye_mat.set_shader_parameter("split_iris_sclera", false)
	eye_mat.set_shader_parameter("split_profile_test", false)
	eye_mat.set_shader_parameter("alt_profile_id", profile_b.get_profile_id())
	eye_mat.set_shader_parameter("split_iris_normal", false)


func test_standard_reflection() -> void:
	# Verify StandardSurface custom material matches default StandardPBR YutrelMaterial (no SSS overhead).
	var builtin := YutrelMaterial.new()
	builtin.set_shader_parameter("base_color", Color(0.5, 0.4, 0.3).linear_to_srgb())
	builtin.set_shader_parameter("roughness", 0.4)
	builtin.set_shader_parameter("specular", 0.5)
	plane.material_override = builtin
	var ref_img := await snapshot()
	plane.material_override = std_mat
	var custom_img := await snapshot()
	var err := image_error(ref_img, custom_img)
	print("EYE standard_reflection max_rgb_error=%.7f" % err)
	check(err < 0.002, "StandardSurface custom material matches default StandardPBR YutrelMaterial")
	plane.material_override = eye_mat


func test_white_furnace() -> void:
	reset_eye_params()
	sun.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	profile_a.scatter_tint = Color.WHITE
	eye_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	var max_val := 0.0
	var min_val := 10.0
	for cfg in [
		[0.0, 0.0, 0.06, 0.25860856],
		[0.5, 0.5, 0.06, 0.25860856],
		[1.0, 0.85, 0.06, 0.25860856],
		[1.0, 0.85, 0.35, 0.5],
	]:
		eye_mat.set_shader_parameter("iris_mask", cfg[0])
		eye_mat.set_shader_parameter("iris_distance", cfg[1])
		eye_mat.set_shader_parameter("roughness", cfg[2])
		eye_mat.set_shader_parameter("specular", cfg[3])
		var img := await snapshot()
		var c := img.get_pixelv(SIZE / 2)
		check(is_finite(c.r) and is_finite(c.g) and is_finite(c.b), "White furnace output is finite")
		max_val = maxf(max_val, maxf(c.r, maxf(c.g, c.b)))
		min_val = minf(min_val, minf(c.r, minf(c.g, c.b)))
		print("EYE furnace m=%s d=%s r=%s -> %s" % [cfg[0], cfg[1], cfg[2], c])
	check(min_val >= 0.90 and max_val <= 1.01, "White furnace stays energy-conserving (min=%.4f max=%.4f)" % [min_val, max_val])
	sky.sky_intensity = 0.0
	sun.show()


func test_caustic_and_normals() -> void:
	reset_eye_params()
	# 1. Directional light strictly behind cornea Nc (dot(Nc, L) < 0) but facing right iris normal (dot(Ni, L) > 0).
	# DirectionalLight3D shines along -Z in local space; light direction L toward light is +local Z.
	sun.look_at_from_position(Vector3(0.98, 0.0, -0.15), Vector3.ZERO, Vector3.UP)
	eye_mat.set_shader_parameter("iris_mask", 1.0)
	eye_mat.set_shader_parameter("iris_distance", 0.5)
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("split_iris_normal", true)
	var grazing := await snapshot()
	var left_g := column(grazing, EDGE - 20)
	var right_g := column(grazing, EDGE + 20)
	print("EYE behind_cornea left=%s right=%s" % [left_g, right_g])
	check(rgb_error(left_g) < 0.0001 and right_g.r > 0.05,
			"Directional light illuminates iris when Ni.L > 0 even if Nc.L <= 0")

	# The iris sees a direction behind the geometric plane. Keep a real TLAS
	# caster present in both samples so the transparent ray path stays active.
	var blocker := MeshInstance3D.new()
	var box := BoxMesh.new()
	box.size = Vector3(0.1, 1.0, 0.06)
	blocker.mesh = box
	blocker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	view.add_child(blocker)
	sun.shadow_enabled = true
	for transparent in [false, true]:
		eye_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND if transparent else YutrelMaterial.ALPHA_MODE_OPAQUE
		for mode in [YutrelEnvironment.SHADOW_MODE_CSM, YutrelEnvironment.SHADOW_MODE_RAY_TRACED]:
			sky.shadow_mode = mode
			blocker.position = Vector3(-0.2, 0.0, -0.04)
			var open := column(await snapshot(), EDGE + 20)
			check(open.r > 0.9 * right_g.r, "Unblocked iris stays lit with mode=%s transparent=%s" % [mode, transparent])
			if mode == YutrelEnvironment.SHADOW_MODE_RAY_TRACED:
				blocker.position.x = 0.36
				check(column(await snapshot(), EDGE + 20).r < 0.01, "A real blocker shadows the iris with transparent=%s" % transparent)
	blocker.free()
	eye_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE
	sun.shadow_enabled = false
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM

	# 2. Caustic concavity response: convex cornea rim Nc=(+0.45,0,0.893) + flat Ni=(0,0,1)
	# with opposite-side light L=(-0.75,0,0.661) steers Nk toward L for iris_distance > 0.
	eye_mat.set_shader_parameter("split_iris_normal", false)
	eye_mat.set_shader_parameter("cornea_normal_dir", Vector3(0.45, 0.0, 0.893).normalized())
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(0.0, 0.0, 1.0))
	sun.look_at_from_position(Vector3(-0.75, 0.0, 0.6614), Vector3.ZERO, Vector3.UP)
	eye_mat.set_shader_parameter("iris_distance", 0.0)
	var flat_iris := column(await snapshot(), EDGE)
	eye_mat.set_shader_parameter("iris_distance", 0.35)
	var concave_iris := column(await snapshot(), EDGE)
	print("EYE caustic flat=%s concave=%s" % [flat_iris, concave_iris])
	check(concave_iris.r > flat_iris.r * 1.25,
			"Concave caustic normal boosts opposite-side iris illumination")

	# 3. Cornea specular peak depends only on Nc, independent of Ni.
	eye_mat.set_shader_parameter("cornea_normal_dir", Vector3(0.0, 0.0, 1.0))
	sun.transform = Transform3D.IDENTITY
	eye_mat.set_shader_parameter("albedo", Vector3.ZERO)
	eye_mat.set_shader_parameter("specular", 0.5)
	eye_mat.set_shader_parameter("roughness", 0.06)
	eye_mat.set_shader_parameter("iris_distance", 0.35)
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(0.0, 0.0, 1.0))
	var spec_ref := await snapshot()
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(0.7, 0.3, 0.65).normalized())
	var spec_tilted := await snapshot()
	var spec_err := image_error(spec_ref, spec_tilted)
	print("EYE cornea_spec center=%s tilt_err=%.7f" % [spec_ref.get_pixelv(SIZE / 2), spec_err])
	check(spec_ref.get_pixelv(SIZE / 2).r > 1.0 and spec_err < 0.0001,
			"Cornea specular is strong and invariant to iris normal tilt")


func test_sclera_sss_and_isolation() -> void:
	reset_eye_params()
	sun.transform = Transform3D.IDENTITY
	profile_a.mean_free_path_distance = 6.0
	profile_a.scatter_tint = Color.WHITE
	profile_b.mean_free_path_distance = 6.0
	profile_b.scatter_tint = Color.WHITE

	# 1. Pure sclera (m = 0) scatters warm red-dominant light across terminator.
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("iris_mask", 0.0)
	eye_mat.set_shader_parameter("light_step", true)
	var sclera_step := await snapshot()
	var s_bleed := column(sclera_step, EDGE - 3)
	var s_lit := column(sclera_step, EDGE + 3)
	print("EYE sclera_sss bleed=%s lit=%s" % [s_bleed, s_lit])
	check(s_bleed.r > 0.01 and s_bleed.r / s_lit.r > 1.5 * s_bleed.g / s_lit.g,
			"Sclera scatters red-dominant light across the terminator")

	# 2. Pure iris (m = 1) never enters SSSDiffuse and stays razor sharp.
	eye_mat.set_shader_parameter("iris_mask", 1.0)
	var iris_step := await snapshot()
	var i_dark := column(iris_step, EDGE - 1)
	var i_lit := column(iris_step, EDGE + 3)
	print("EYE iris_no_sss dark=%s lit=%s" % [i_dark, i_lit])
	check(rgb_error(i_dark) < 0.0001 and i_lit.r > 0.05,
			"Pure iris stays unblurred with zero SSS bleed")

	# 3. Check every boundary pixel in both directions. The dark half must
	# remain black, and the lit half must not lose energy near the seam.
	eye_mat.set_shader_parameter("split_iris_sclera", true)
	for left_mask: float in [1.0, 0.0]:
		eye_mat.set_shader_parameter("iris_mask", left_mask)
		var bound := await snapshot()
		var lit := column(bound, EDGE + 48)
		var leak := 0.0
		var seam := 0.0
		for y in SIZE.y:
			for x in range(EDGE - 8, EDGE):
				leak = maxf(leak, rgb_error(bound.get_pixel(x, y)))
				seam = maxf(seam, rgb_error(bound.get_pixel(SIZE.x - 1 - x, y) - lit))
		print("EYE iris_sclera_boundary left_mask=%s max_leak=%.7f max_seam=%.7f" % [left_mask, leak, seam])
		check(lit.r > 0.05 and leak < 0.0001 and seam < 0.001, "No iris/sclera leakage or dark fringe")

	# 4. Limbus gradient energy conservation under uniform hemisphere (IBL) lighting.
	reset_eye_params()
	sun.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	var uniform_ref := await snapshot()
	eye_mat.set_shader_parameter("limbus_ramp", true)
	var limbus_img := await snapshot()
	var limbus_err := image_error(uniform_ref, limbus_img)
	print("EYE limbus_conservation max_rgb_error=%.7f" % limbus_err)
	check(limbus_err < 0.002, "Limbus iris_mask ramp preserves uniform radiance without dark or bright seam")
	sky.sky_intensity = 0.0
	sun.show()

	# 5. GBuffer_B.a profile ID round-trip + cross-profile isolation.
	reset_eye_params()
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("light_step", true)
	eye_mat.subsurface_profile = profile_b
	profile_b.scatter_tint = Color(0.5, 1.0, 1.0)
	var tinted := column(await snapshot(), EDGE - 3)
	var expected_r := s_bleed.r * profile_b.scatter_tint.srgb_to_linear().r
	print("EYE profile_id_roundtrip tinted=%s expected_r=%.5f" % [tinted, expected_r])
	check(absf(tinted.r - expected_r) < 0.001 and absf(tinted.g - s_bleed.g) < 0.001,
			"GBuffer_B.a Eye profile ID selects the correct scatter blend")
	profile_b.scatter_tint = Color.WHITE
	eye_mat.subsurface_profile = profile_a
	eye_mat.set_shader_parameter("split_profile_test", true)
	var cross_prof := await snapshot()
	var cross_bleed := column(cross_prof, EDGE - 3)
	print("EYE cross_profile_isolation bleed=%s" % [cross_bleed])
	check(rgb_error(cross_bleed) < 0.0001, "Burley SSS isolates different Eye subsurface profile IDs")

	# 6. Eye <-> Skin Burley isolation in both directions.
	plane.material_override = mix_mat
	for eye_on_left in [true, false]:
		mix_mat.set_shader_parameter("eye_on_left", eye_on_left)
		var mix_img := await snapshot()
		var dark_side := column(mix_img, EDGE - 3)
		print("EYE skin_isolation eye_on_left=%s dark=%s" % [eye_on_left, dark_side])
		check(rgb_error(dark_side) < 0.0001, "Eye and Skin Burley kernels do not bleed across models (eye_on_left=%s)" % eye_on_left)
	plane.material_override = eye_mat


func test_lighting_paths() -> void:
	reset_eye_params()
	sun.hide()
	sky.sky_intensity = 0.0

	# 1. Local light (raster & RT shadowed), including Ni.L > 0 when Nc.L <= 0.
	var local := OmniLight3D.new()
	local.position = Vector3(0.4, 0.0, -0.05)
	local.omni_range = 3.0
	view.add_child(local)
	eye_mat.set_shader_parameter("iris_mask", 1.0)
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("split_iris_normal", true)
	var local_behind := await snapshot()
	check(rgb_error(column(local_behind, EDGE - 20)) < 0.0001 and column(local_behind, EDGE + 20).r > 0.01,
			"Clustered local light illuminates iris when Ni.L > 0 even if Nc.L <= 0")
	local.position = Vector3(0.12, 0.0, 0.3)
	eye_mat.set_shader_parameter("split_iris_normal", false)
	eye_mat.set_shader_parameter("iris_mask", 0.0)
	check(column(await snapshot(), EDGE).b > 0.01, "Local raster light reaches split Eye sclera")
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	local.shadow_enabled = true
	check(column(await snapshot(), EDGE).b > 0.01, "RT-shadowed local light reaches split Eye sclera")
	local.free()

	# 2. Lumen GI + Reflections on both sclera and iris (including directional SPG iris normal, P1 #9).
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	eye_mat.set_shader_parameter("specular", 0.25860856)
	eye_mat.set_shader_parameter("iris_mask", 0.0)
	var lumen_sclera := column(await snapshot(16), EDGE)
	eye_mat.set_shader_parameter("iris_mask", 1.0)
	var lumen_iris := column(await snapshot(8), EDGE)
	print("EYE lumen sclera=%s iris=%s" % [lumen_sclera, lumen_iris])
	check(is_finite(lumen_sclera.r) and lumen_sclera.b > 0.01, "Lumen composite lights split Eye sclera")
	check(is_finite(lumen_iris.r) and lumen_iris.b > 0.01, "Lumen composite lights Eye iris")

	# Directional emissive wall on +X under dark sky: rotating iris_normal_dir toward +X vs -X changes Lumen SPG iris radiance.
	sky.sky_intensity = 0.0
	var emitter := MeshInstance3D.new()
	var em_mesh := BoxMesh.new()
	em_mesh.size = Vector3(0.2, 4.0, 4.0)
	emitter.mesh = em_mesh
	var em_mat := YutrelMaterial.new()
	em_mat.set_shader_parameter("base_color", Color.BLACK)
	em_mat.set_shader_parameter("emissive_color", Color(1.0, 0.2, 0.1))
	em_mat.set_shader_parameter("emissive_strength", 12.0)
	emitter.material_override = em_mat
	emitter.position = Vector3(1.5, 0.0, 1.0)
	view.add_child(emitter)
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("iris_mask", 1.0)
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(0.85, 0.0, 0.52).normalized())
	var iris_toward := column(await snapshot(16), EDGE)
	eye_mat.set_shader_parameter("iris_normal_dir", Vector3(-0.85, 0.0, 0.52).normalized())
	var iris_away := column(await snapshot(16), EDGE)
	print("EYE lumen_spg_iris_normal toward=%s away=%s" % [iris_toward, iris_away])
	check(iris_toward.r > iris_away.r * 1.4 and iris_toward.r > 0.02,
			"Lumen SPG evaluates Eye iris diffuse along iris_normal_ws")
	# Hold the sclera normal fixed and change only the iris normal at the
	# center. At the limbus, half coverage should halve the sharp contrast.
	eye_mat.set_shader_parameter("split_iris_normal", true)
	var pure := await snapshot(32)
	eye_mat.set_shader_parameter("iris_mask", 0.5)
	var mixed := await snapshot(12)
	var iris_delta := column(pure, EDGE).r - column(pure, EDGE - 1).r
	var mixed_delta := column(mixed, EDGE).r - column(mixed, EDGE - 1).r
	print("EYE lumen_limbus iris_delta=%.6f mixed_delta=%.6f" % [iris_delta, mixed_delta])
	check(iris_delta > 0.01 and absf(mixed_delta - 0.5 * iris_delta) < 0.17 * iris_delta,
			"Lumen keeps iris detail out of sclera diffusion at partial coverage")
	emitter.free()

	# 3. Perspective + FSR2 Native AA on scattered sclera.
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.sky_intensity = 0.0
	sun.show()
	sun.transform = Transform3D.IDENTITY
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 27
	reset_eye_params()
	eye_mat.set_shader_parameter("specular", 0.0)
	eye_mat.set_shader_parameter("light_step", true)
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	var temporal := column(await snapshot(12), EDGE - 3)
	print("EYE fsr2 sclera_bleed=%s" % [temporal])
	check(is_finite(temporal.r) and temporal.r > 0.005, "FSR2 Native AA resolves scattered Eye sclera")


func run_test() -> void:
	check(profile_a.get_profile_id() != profile_b.get_profile_id(), "Distinct profile slots allocated")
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
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.add_child(sky)
	sun = DirectionalLight3D.new()
	view.add_child(sun)

	eye_mat.shader = load("res://eye_pure.slang")
	eye_mat.subsurface_profile = profile_a
	mix_mat.shader = load("res://eye_skin_mix.slang")
	mix_mat.subsurface_profile = profile_a
	std_mat.shader = load("res://standard_only.slang")
	check(eye_mat.shader != null and eye_mat.shader.get_last_error().is_empty(), "Compile EyeSurface shader")
	check(mix_mat.shader != null and mix_mat.shader.get_last_error().is_empty(), "Compile Eye/Skin mix shader")
	check(std_mat.shader != null and std_mat.shader.get_last_error().is_empty(), "Compile StandardSurface shader")

	plane = MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(3, 3)
	plane.mesh = quad
	plane.material_override = eye_mat
	view.add_child(plane)

	await test_standard_reflection()
	await test_white_furnace()
	await test_caustic_and_normals()
	await test_sclera_sss_and_isolation()
	await test_lighting_paths()
	print("EYE RUNTIME PASS" if failures == 0 else "EYE RUNTIME FAIL")
	quit(failures)
