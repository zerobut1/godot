extends SceneTree

const SIZE := Vector2i(162, 101)
const CENTER := Vector2i(81, 50)
const RIM_RIGHT := Vector2i(116, 50)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var sphere: MeshInstance3D
var cloth_mat := YutrelMaterial.new()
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


func rgb_diff(a: Color, b: Color) -> float:
	return maxf(absf(a.r - b.r), maxf(absf(a.g - b.g), absf(a.b - b.b)))


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b)


func set_sun_dir(L: Vector3) -> void:
	var d := L.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func reset_cloth() -> void:
	cloth_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE
	cloth_mat.set_shader_parameter("albedo", Vector3(0.02, 0.02, 0.04))
	cloth_mat.set_shader_parameter("roughness", 0.55)
	cloth_mat.set_shader_parameter("metallic", 0.0)
	cloth_mat.set_shader_parameter("specular", 0.5)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(0.9, 0.25, 0.15))
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	cloth_mat.set_shader_parameter("fuzz_roughness", -1.0)
	cloth_mat.set_shader_parameter("alpha_value", 1.0)


func test_zero_weight_matches_standard() -> void:
	sun.shadow_enabled = false
	sun.show()
	set_sun_dir(Vector3(0.45, 0.35, 0.82))
	sky.sky_intensity = 0.5
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF

	for metallic in [0.0, 0.85]:
		cloth_mat.set_shader_parameter("albedo", Vector3(0.65, 0.42, 0.28))
		cloth_mat.set_shader_parameter("roughness", 0.42)
		cloth_mat.set_shader_parameter("metallic", metallic)
		cloth_mat.set_shader_parameter("specular", 0.5)
		cloth_mat.set_shader_parameter("fuzz_color", Vector3(0.9, 0.1, 0.8))
		cloth_mat.set_shader_parameter("cloth_weight", 0.0)
		cloth_mat.set_shader_parameter("fuzz_roughness", 0.3)

		std_mat.set_shader_parameter("albedo", Vector3(0.65, 0.42, 0.28))
		std_mat.set_shader_parameter("roughness", 0.42)
		std_mat.set_shader_parameter("metallic", metallic)
		std_mat.set_shader_parameter("specular", 0.5)

		sphere.material_override = cloth_mat
		var img_cloth := await snapshot()
		sphere.material_override = std_mat
		var img_std := await snapshot()

		var dc := rgb_diff(img_cloth.get_pixelv(CENTER), img_std.get_pixelv(CENTER))
		var dr := rgb_diff(img_cloth.get_pixelv(RIM_RIGHT), img_std.get_pixelv(RIM_RIGHT))
		print("CLOTH zero_weight(m=%.2f) diff_center=%.6f diff_rim=%.6f" % [metallic, dc, dr])
		check(dc < 1e-4 and dr < 1e-4, "cloth_weight=0 matches StandardSurface (metallic=%.2f)" % metallic)

	sphere.material_override = cloth_mat


func test_direct_sheen_and_fuzz_roughness() -> void:
	reset_cloth()
	sun.shadow_enabled = false
	sun.show()
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	set_sun_dir(Vector3(0.45, 0.0, 0.89))

	# 1. Velvet grazing sheen vs center and vs cloth_weight=0.
	cloth_mat.set_shader_parameter("albedo", Vector3(0.02, 0.02, 0.04))
	cloth_mat.set_shader_parameter("roughness", 0.70)
	cloth_mat.set_shader_parameter("specular", 0.25)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(0.9, 0.25, 0.15))
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.35)
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	var img_velvet := await snapshot()
	var c_velvet := img_velvet.get_pixelv(CENTER)
	var r_velvet := img_velvet.get_pixelv(RIM_RIGHT)

	cloth_mat.set_shader_parameter("cloth_weight", 0.0)
	var img_nocloth := await snapshot()
	var r_nocloth := img_nocloth.get_pixelv(RIM_RIGHT)

	print("CLOTH direct velvet center=%s rim=%s no_cloth_rim=%s" % [c_velvet, r_velvet, r_nocloth])
	check(is_finite_color(c_velvet) and is_finite_color(r_velvet), "Direct cloth colors are finite")
	check(r_velvet.r > c_velvet.r * 2.5 and r_velvet.r > r_nocloth.r * 3.0 and r_velvet.r > r_velvet.b * 2.5,
			"Direct SheenLTC produces strong colored grazing velvet rim")

	# 2. Independent fuzz_roughness via GBuffer_B.a (fixed base roughness = 0.85).
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	cloth_mat.set_shader_parameter("albedo", Vector3.ZERO)
	cloth_mat.set_shader_parameter("specular", 0.0)
	cloth_mat.set_shader_parameter("roughness", 0.85)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(1.0, 1.0, 1.0))
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.20)
	var c_tight := (await snapshot()).get_pixelv(CENTER)
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.90)
	var c_broad := (await snapshot()).get_pixelv(CENTER)
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.0)
	var c_zero := (await snapshot()).get_pixelv(CENTER)
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.08)
	var c_min := (await snapshot()).get_pixelv(CENTER)
	print("CLOTH fuzz_roughness center(0.20)=%s center(0.90)=%s center(0.0)=%s center(0.08)=%s" % [c_tight, c_broad, c_zero, c_min])
	check(c_broad.r > c_tight.r * 2.5 and c_tight.r >= 0.0 and is_finite(c_broad.r),
			"Independent fuzz_roughness controls sheen lobe width at center")
	check(rgb_diff(c_zero, c_min) < 0.0005 and c_zero.r < c_broad.r * 0.25,
			"Explicit fuzz_roughness=0 clamps to minimum sheen roughness instead of inheriting base roughness")


func test_ibl_furnace_and_lumen() -> void:
	reset_cloth()
	sun.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF

	# 0. Black conductor (F0 = 0) under white sky produces exact zero IBL specular (unified F90).
	cloth_mat.set_shader_parameter("albedo", Vector3.ZERO)
	cloth_mat.set_shader_parameter("metallic", 1.0)
	cloth_mat.set_shader_parameter("roughness", 0.35)
	cloth_mat.set_shader_parameter("cloth_weight", 0.0)
	var img_black_metal := await snapshot()
	var bm_c := img_black_metal.get_pixelv(CENTER)
	var bm_r := img_black_metal.get_pixelv(RIM_RIGHT)
	print("CLOTH black_metal_f90 center=%s rim=%s" % [bm_c, bm_r])
	check(rgb_diff(bm_c, Color.BLACK) < 0.0005 and rgb_diff(bm_r, Color.BLACK) < 0.0005,
			"Zero-F0 conductor produces zero grazing IBL reflection under unified F90")
	cloth_mat.set_shader_parameter("metallic", 0.0)

	# 1. White furnace energy conservation (base=1, specular=0, fuzz=1, cloth=1).
	cloth_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	cloth_mat.set_shader_parameter("roughness", 0.65)
	cloth_mat.set_shader_parameter("specular", 0.0)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(1.0, 1.0, 1.0))
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.50)
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	var img_furnace := await snapshot()
	var fc := img_furnace.get_pixelv(CENTER)
	var fr := img_furnace.get_pixelv(RIM_RIGHT)
	print("CLOTH ibl_furnace center=%s rim=%s" % [fc, fr])
	check(absf(fc.r - 1.0) < 0.03 and absf(fr.r - 1.0) < 0.03,
			"IBL white furnace is energy-conserving at both center and grazing rim")

	# With nonzero GGX energy, the underlying diffuse and specular must
	# share the same fuzz transmission. White fuzz returns the lost energy.
	cloth_mat.set_shader_parameter("specular", 1.0)
	cloth_mat.set_shader_parameter("cloth_weight", 0.5)
	var half_white := await snapshot()
	cloth_mat.set_shader_parameter("fuzz_color", Vector3.ZERO)
	var half_black := await snapshot()
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	var full_black := await snapshot()
	for pixel in [CENTER, RIM_RIGHT]:
		var white := half_white.get_pixelv(pixel).r
		var partial := half_black.get_pixelv(pixel).r
		var full := full_black.get_pixelv(pixel).r
		check(absf(white - 1.0) < 0.03 and partial < white and full < partial
				and absf(partial - 0.5 * (white + full)) < 0.01,
				"Partial cloth coverage attenuates the complete GGX and diffuse base at %s" % pixel)

	# 2. Dark velvet directional-albedo IBL rim (not flat Legacy ambient lift).
	cloth_mat.set_shader_parameter("albedo", Vector3(0.01, 0.01, 0.01))
	cloth_mat.set_shader_parameter("specular", 0.0)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(0.85, 0.35, 0.15))
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.35)
	var img_ibl := await snapshot()
	var ic := img_ibl.get_pixelv(CENTER)
	var ir := img_ibl.get_pixelv(RIM_RIGHT)
	print("CLOTH ibl_velvet center=%s rim=%s" % [ic, ir])
	check(ir.r > ic.r * 2.5 and ir.r > ir.b * 2.5,
			"IBL dark velvet has directional grazing rim sheen rather than flat center lift")

	# 3. Lumen GI composite path.
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var img_lumen := await snapshot(8)
	var lc := img_lumen.get_pixelv(CENTER)
	var lr := img_lumen.get_pixelv(RIM_RIGHT)
	print("CLOTH lumen_velvet center=%s rim=%s" % [lc, lr])
	check(is_finite_color(lc) and is_finite_color(lr) and lr.r > lc.r * 2.0 and lr.r > lr.b * 2.0,
			"Lumen GI composite preserves dark velvet grazing sheen")
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF


func test_local_and_transparent_cloth() -> void:
	reset_cloth()
	sun.hide()
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF

	var spot := SpotLight3D.new()
	spot.light_energy = 10.0
	spot.spot_range = 8.0
	spot.spot_angle = 60.0
	spot.shadow_enabled = false
	view.add_child(spot)
	spot.look_at_from_position(Vector3(0.9, 0.0, 1.8), Vector3.ZERO, Vector3.UP)

	# 1. Local light on opaque cloth.
	cloth_mat.set_shader_parameter("albedo", Vector3(0.02, 0.02, 0.04))
	cloth_mat.set_shader_parameter("roughness", 0.70)
	cloth_mat.set_shader_parameter("specular", 0.25)
	cloth_mat.set_shader_parameter("fuzz_color", Vector3(0.9, 0.25, 0.15))
	cloth_mat.set_shader_parameter("fuzz_roughness", 0.35)
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	var local_cloth := (await snapshot()).get_pixelv(RIM_RIGHT)
	cloth_mat.set_shader_parameter("cloth_weight", 0.0)
	var local_base := (await snapshot()).get_pixelv(RIM_RIGHT)
	print("CLOTH local_light rim_cloth=%s rim_base=%s" % [local_cloth, local_base])
	check(local_cloth.r > local_base.r * 3.0 and local_cloth.r > local_cloth.b * 2.5,
			"Local light evaluates Cloth SheenLTC grazing sheen")

	# 2. Transparent forward cloth (alpha_mode = BLEND) under direct + Lumen TV.
	cloth_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	cloth_mat.set_shader_parameter("alpha_value", 0.75)
	cloth_mat.set_shader_parameter("cloth_weight", 1.0)
	var trans_cloth := (await snapshot()).get_pixelv(RIM_RIGHT)
	cloth_mat.set_shader_parameter("cloth_weight", 0.0)
	var trans_base := (await snapshot()).get_pixelv(RIM_RIGHT)
	print("CLOTH transparent rim_cloth=%s rim_base=%s" % [trans_cloth, trans_base])
	check(is_finite_color(trans_cloth) and trans_cloth.r > trans_base.r * 2.5 and trans_cloth.r > trans_cloth.b * 2.0,
			"Transparent forward path evaluates Cloth SheenLTC grazing sheen")

	spot.queue_free()


func test_builtin_presets_cloth_clearcoat_foliage() -> void:
	sun.shadow_enabled = false
	sun.show()
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	set_sun_dir(Vector3(0.45, 0.0, 0.89))

	# 1. Built-in SHADER_CLOTH preset + auto-HWRT MaterialData packing.
	var preset_cloth := YutrelMaterial.new()
	preset_cloth.shader_type = YutrelMaterial.SHADER_CLOTH
	preset_cloth.set_shader_parameter("base_color", Color(0.15, 0.15, 0.25, 1.0))
	preset_cloth.set_shader_parameter("roughness", 0.70)
	preset_cloth.set_shader_parameter("specular", 0.25)
	preset_cloth.set_shader_parameter("fuzz_color", Color(0.95, 0.35, 0.20))
	preset_cloth.set_shader_parameter("fuzz_roughness", 0.35)
	preset_cloth.set_shader_parameter("cloth_weight", 1.0)
	sphere.material_override = preset_cloth
	var img_pc := await snapshot()
	var pc_c := img_pc.get_pixelv(CENTER)
	var pc_r := img_pc.get_pixelv(RIM_RIGHT)
	check(pc_r.r > pc_c.r * 2.5 and pc_r.r > pc_r.b * 2.0, "Built-in SHADER_CLOTH preset produces velvet grazing sheen")

	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_RT_ROUGHNESS)
	var rt_rough_px := (await snapshot(3)).get_pixelv(CENTER).linear_to_srgb()
	YutrelEnvironment.set_viewport_debug_view(view.get_viewport_rid(), YutrelEnvironment.DEBUG_VIEW_FINAL)
	check(absf(rt_rough_px.r - 0.70) < 0.03, "Built-in SHADER_CLOTH auto-packs roughness into HWRT MaterialData: %.3f" % rt_rough_px.r)

	# 2. Built-in SHADER_CLEAR_COAT preset.
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	var preset_cc := YutrelMaterial.new()
	preset_cc.shader_type = YutrelMaterial.SHADER_CLEAR_COAT
	preset_cc.set_shader_parameter("base_color", Color(0.08, 0.12, 0.35, 1.0))
	preset_cc.set_shader_parameter("roughness", 0.85)
	preset_cc.set_shader_parameter("specular", 0.2)
	preset_cc.set_shader_parameter("clear_coat", 1.0)
	preset_cc.set_shader_parameter("clear_coat_roughness", 0.06)
	sphere.material_override = preset_cc
	var cc_on := (await snapshot()).get_pixelv(CENTER)
	preset_cc.set_shader_parameter("clear_coat", 0.0)
	var cc_off := (await snapshot()).get_pixelv(CENTER)
	check(cc_on.r > cc_off.r * 3.0, "Built-in SHADER_CLEAR_COAT adds crisp specular coat highlight over rough base")

	# 3. Built-in SHADER_FOLIAGE preset (CULL_MODE_AUTO resolves to two-sided Disabled + backlit transmission).
	sphere.hide()
	var leaf := MeshInstance3D.new()
	var leaf_quad := QuadMesh.new()
	leaf_quad.size = Vector2(0.9, 0.9)
	leaf.mesh = leaf_quad
	leaf.rotation.y = PI # Back-facing toward camera!
	var preset_foliage := YutrelMaterial.new()
	preset_foliage.shader_type = YutrelMaterial.SHADER_FOLIAGE
	preset_foliage.set_shader_parameter("base_color", Color(0.2, 0.5, 0.15, 1.0))
	preset_foliage.set_shader_parameter("subsurface_color", Color(0.45, 0.85, 0.20))
	preset_foliage.set_shader_parameter("subsurface_opacity", 0.9)
	leaf.material_override = preset_foliage
	view.add_child(leaf)
	set_sun_dir(Vector3(0.0, 0.0, -1.0)) # Sun behind leaf!
	var fol_on := (await snapshot()).get_pixelv(CENTER)
	preset_foliage.set_shader_parameter("subsurface_opacity", 0.0)
	var fol_off := (await snapshot()).get_pixelv(CENTER)
	check(fol_on.g > 0.05 and fol_on.g > fol_off.g + 0.05 and fol_on.g > fol_on.b * 2.5,
			"Built-in SHADER_FOLIAGE renders two-sided under CULL_MODE_AUTO and transmits backlit green")
	leaf.queue_free()
	sphere.show()
	sphere.material_override = cloth_mat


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
	camera.size = 1.2
	camera.position.z = 2.0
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
	sun.directional_shadow_max_distance = 10.0
	view.add_child(sun)

	cloth_mat.shader = load("res://cloth_test.slang")
	std_mat.shader = load("res://standard_ref.slang")
	check(cloth_mat.shader != null and cloth_mat.shader.get_last_error().is_empty(), "Compile ClothSurface shader")
	check(std_mat.shader != null and std_mat.shader.get_last_error().is_empty(), "Compile StandardSurface ref shader")

	sphere = MeshInstance3D.new()
	var mesh := SphereMesh.new()
	mesh.radius = 0.45
	mesh.height = 0.90
	mesh.radial_segments = 64
	mesh.rings = 32
	sphere.mesh = mesh
	sphere.material_override = cloth_mat
	view.add_child(sphere)

	await test_zero_weight_matches_standard()
	await test_direct_sheen_and_fuzz_roughness()
	await test_ibl_furnace_and_lumen()
	await test_local_and_transparent_cloth()
	await test_builtin_presets_cloth_clearcoat_foliage()
	print("CLOTH RUNTIME PASS" if failures == 0 else "CLOTH RUNTIME FAIL")
	quit(failures)
