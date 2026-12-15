extends SceneTree

const SIZE := Vector2i(257, 159)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var wpo_shader: YutrelShader
var failures := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error("DEFERRED_WPO FAIL: " + message)


func snapshot(frames := 3) -> Image:
	for _i in frames:
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and is_finite(c.a)


func check_all_finite(img: Image, label: String) -> void:
	for y in range(0, img.get_height(), 4):
		for x in range(0, img.get_width(), 4):
			if not is_finite_color(img.get_pixel(x, y)):
				check(false, "%s: non-finite pixel at (%d, %d)" % [label, x, y])
				return


func sample_world(img: Image, world_pos: Vector3) -> Color:
	var px := Vector2i(camera.unproject_position(world_pos))
	px.x = clampi(px.x, 0, img.get_width() - 1)
	px.y = clampi(px.y, 0, img.get_height() - 1)
	return img.get_pixelv(px)


func measure_motion(img: Image, pixel: Vector2i) -> Vector2:
	var c := img.get_pixelv(pixel).linear_to_srgb()
	return Vector2.from_angle(c.h * TAU) * c.v * 16.0


func set_sun_dir(dir_to_sun: Vector3) -> void:
	var d := dir_to_sun.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func make_quad_mesh(half_w: float, half_h: float) -> ArrayMesh:
	var arr := []
	arr.resize(Mesh.ARRAY_MAX)
	arr[Mesh.ARRAY_VERTEX] = PackedVector3Array([
		Vector3(-half_w, -half_h, 0.0),
		Vector3(half_w, -half_h, 0.0),
		Vector3(half_w, half_h, 0.0),
		Vector3(-half_w, half_h, 0.0),
	])
	arr[Mesh.ARRAY_NORMAL] = PackedVector3Array([
		Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1),
	])
	arr[Mesh.ARRAY_TANGENT] = PackedFloat32Array([
		1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1,
	])
	arr[Mesh.ARRAY_TEX_UV] = PackedVector2Array([
		Vector2(0, 1), Vector2(1, 1), Vector2(1, 0), Vector2(0, 0),
	])
	arr[Mesh.ARRAY_INDEX] = PackedInt32Array([0, 2, 1, 0, 3, 2])
	var mesh := ArrayMesh.new()
	mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr)
	return mesh


func make_solid_texture(val: float) -> ImageTexture:
	var img := Image.create(4, 4, false, Image.FORMAT_RGBA8)
	img.fill(Color(val, val, val, 1.0))
	return ImageTexture.create_from_image(img)


func make_split_alpha_texture() -> ImageTexture:
	# Left half (u < 0.5) opaque = 1.0, right half (u >= 0.5) discarded = 0.0.
	var img := Image.create(8, 8, false, Image.FORMAT_RGBA8)
	for y in 8:
		for x in 8:
			var v := 1.0 if x < 4 else 0.0
			img.set_pixel(x, y, Color(v, v, v, 1.0))
	return ImageTexture.create_from_image(img)


func make_wpo_mat(col: Color, offset_curr: Vector3, offset_prev: Vector3, scissor: bool = false, alpha_tex: Texture2D = null, disp_tex: Texture2D = null, tex_disp_scale: float = 0.0, time_amp: float = 0.0) -> YutrelMaterial:
	var m := YutrelMaterial.new()
	m.shader = wpo_shader
	m.set_shader_parameter("base_color", col)
	m.set_shader_parameter("offset_curr", Vector4(offset_curr.x, offset_curr.y, offset_curr.z, 0.0))
	m.set_shader_parameter("offset_prev", Vector4(offset_prev.x, offset_prev.y, offset_prev.z, 0.0))
	m.set_shader_parameter("time_amp", time_amp)
	m.set_shader_parameter("tex_disp_scale", tex_disp_scale)
	m.set_shader_parameter("use_alpha_mask", 1.0 if scissor and alpha_tex != null else 0.0)
	m.set_shader_parameter("alpha_val", 1.0)
	if disp_tex != null:
		m.set_shader_parameter("disp_tex", disp_tex)
	if alpha_tex != null:
		m.set_shader_parameter("alpha_tex", alpha_tex)
	if scissor:
		m.alpha_mode = YutrelMaterial.ALPHA_MODE_MASK
		m.alpha_cutoff = 0.5
	return m


func test_opaque_and_masked_depth_base_match_and_tex_sample() -> void:
	# Same deferred @vertex shader used simultaneously by opaque (scissor=false) and masked (scissor=true)
	# materials, plus vertex-stage Bindless Tex2D::SampleLevel displacement.
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var disp_tex := make_solid_texture(0.5)
	var mask_tex := make_split_alpha_texture()

	# Opaque WPO quad: rest at (-1.0, 0, 0), displaced +0.5 via offset_curr + 0.25 via disp_tex = (-0.25, 0, 0).
	var mi_opaque := MeshInstance3D.new()
	mi_opaque.mesh = make_quad_mesh(0.28, 0.28)
	mi_opaque.position = Vector3(-1.0, 0.0, 0.0)
	mi_opaque.material_override = make_wpo_mat(Color(0.9, 0.2, 0.15), Vector3(0.5, 0.0, 0.0), Vector3(0.5, 0.0, 0.0), false, null, disp_tex, 0.5)
	view.add_child(mi_opaque)

	# Alpha-scissor WPO quad sharing the SAME shader: rest at (+0.1, 0, 0), displaced +0.6 = (+0.7, 0, 0).
	# Left half opaque (x ~ 0.55), right half cut out (x ~ 0.85).
	var mi_masked := MeshInstance3D.new()
	mi_masked.mesh = make_quad_mesh(0.32, 0.32)
	mi_masked.position = Vector3(0.1, 0.0, 0.0)
	mi_masked.material_override = make_wpo_mat(Color(0.15, 0.85, 0.25), Vector3(0.6, 0.0, 0.0), Vector3(0.6, 0.0, 0.0), true, mask_tex)
	view.add_child(mi_masked)

	var img := await snapshot(4)
	check_all_finite(img, "opaque+masked WPO")

	var c_op_rest := sample_world(img, Vector3(-1.0, 0.0, 0.0))
	var c_op_disp := sample_world(img, Vector3(-0.25, 0.0, 0.0))
	var c_mk_rest := sample_world(img, Vector3(0.1, 0.0, 0.0))
	var c_mk_keep := sample_world(img, Vector3(0.54, 0.0, 0.0))
	var c_mk_cut := sample_world(img, Vector3(0.86, 0.0, 0.0))
	print("DEFERRED_WPO depth_base op_rest=%s op_disp=%s mk_rest=%s mk_keep=%s mk_cut=%s" % [c_op_rest, c_op_disp, c_mk_rest, c_mk_keep, c_mk_cut])

	check(c_op_rest.r < 0.05, "Opaque WPO: undisplaced rest position is empty")
	check(c_op_disp.r > 0.35 and c_op_disp.r > c_op_disp.g * 2.5, "Opaque WPO: DepthPrepass+BasePass match at offset+tex displaced position")
	check(c_mk_rest.g < 0.05, "Masked WPO: undisplaced rest position is empty")
	check(c_mk_keep.g > 0.35 and c_mk_keep.g > c_mk_keep.r * 2.5, "Masked WPO: opaque half renders cleanly with DepthPrepass+BasePass match")
	check(c_mk_cut.g < 0.05, "Masked WPO: alpha-scissored half discarded in DepthPrepass and BasePass")

	mi_opaque.queue_free()
	mi_masked.queue_free()
	await process_frame


func test_static_mesh_and_multimesh_motion_vectors() -> void:
	# Verifies INSTANCE_STATIC_TRANSFORM zero-MV skip is bypassed for Deferred @vertex WPO on BOTH
	# static MeshInstance3D and Same-Mesh MultiMeshInstance3D (GPU instancing), plus FrameData.prev_time!
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	# 1) Stationary MeshInstance3D with explicit prev vs curr WPO offset.
	var mi := MeshInstance3D.new()
	mi.mesh = make_quad_mesh(0.28, 0.28)
	mi.position = Vector3(-0.7, 0.0, 0.0)
	var mat_mi := make_wpo_mat(Color(0.8, 0.3, 0.3), Vector3(0.08, 0.04, 0.0), Vector3(-0.04, 0.0, 0.0))
	mi.material_override = mat_mi
	view.add_child(mi)

	# 2) Stationary MultiMeshInstance3D (6 instances -> Same-Mesh GPU Instancing batching in gpu_cull.slang).
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.mesh = make_quad_mesh(0.22, 0.22)
	mm.instance_count = 6
	var mm_centers: Array[Vector3] = [
		Vector3(0.15, 0.35, 0.0),
		Vector3(0.75, 0.35, 0.0),
		Vector3(0.15, -0.35, 0.0),
		Vector3(0.75, -0.35, 0.0),
		Vector3(-0.7, 0.65, 0.0),
		Vector3(-0.7, -0.65, 0.0),
	]
	for i in 6:
		mm.set_instance_transform(i, Transform3D(Basis.IDENTITY, mm_centers[i]))
	var mmi := MultiMeshInstance3D.new()
	mmi.multimesh = mm
	var mat_mm := make_wpo_mat(Color(0.25, 0.8, 0.35), Vector3(-0.06, 0.05, 0.0), Vector3(0.04, -0.02, 0.0))
	mmi.material_override = mat_mm
	view.add_child(mmi)

	view.debug_draw = Viewport.DEBUG_DRAW_MOTION_VECTORS
	var img_mv := await snapshot(4)

	var p_mi_curr := camera.unproject_position(Vector3(-0.7, 0.0, 0.0) + Vector3(0.08, 0.04, 0.0))
	var p_mi_prev := camera.unproject_position(Vector3(-0.7, 0.0, 0.0) + Vector3(-0.04, 0.0, 0.0))
	var exp_mi := p_mi_prev - p_mi_curr
	var mv_mi := measure_motion(img_mv, Vector2i(p_mi_curr))

	var p_mm_curr := camera.unproject_position(mm_centers[0] + Vector3(-0.06, 0.05, 0.0))
	var p_mm_prev := camera.unproject_position(mm_centers[0] + Vector3(0.04, -0.02, 0.0))
	var exp_mm := p_mm_prev - p_mm_curr
	var mv_mm := measure_motion(img_mv, Vector2i(p_mm_curr))

	print("DEFERRED_WPO mv_static_mesh=%s exp=%s | mv_static_multimesh=%s exp=%s" % [mv_mi, exp_mi, mv_mm, exp_mm])
	check(mv_mi.length() > 2.0 and mv_mi.distance_to(exp_mi) < 0.25, "Static MeshInstance3D WPO bypasses INSTANCE_STATIC_TRANSFORM and writes exact MV")
	check(mv_mm.length() > 2.0 and mv_mm.distance_to(exp_mm) < 0.25, "Static MultiMeshInstance3D WPO (GPU instanced) writes exact per-vertex MV")

	# 3) Static WPO with equal curr==prev must produce exact 0.0 MV.
	mat_mi.set_shader_parameter("offset_prev", Vector4(0.08, 0.04, 0.0, 0.0))
	var img_zero := await snapshot(3)
	var mv_zero := measure_motion(img_zero, Vector2i(p_mi_curr))
	print("DEFERRED_WPO mv_zero=%s" % [mv_zero])
	check(mv_zero.length() < 0.05, "Static WPO with equal curr and prev offset writes zero MV")

	# 4) FrameData.time vs FrameData.prev_time circular motion produces non-zero MV automatically.
	mat_mi.set_shader_parameter("offset_curr", Vector4.ZERO)
	mat_mi.set_shader_parameter("offset_prev", Vector4.ZERO)
	mat_mi.set_shader_parameter("time_amp", 0.14)
	# Wait >1 frame so prev_time != time and history_valid == 1.
	await snapshot(2)
	await create_timer(0.05).timeout
	var img_time := await snapshot(1)
	# Sample a small grid around mi center (-0.7, 0, 0) since the quad orbits by radius 0.14.
	var max_time_mv := 0.0
	for dy in [-10, 0, 10]:
		for dx in [-10, 0, 10]:
			var px := Vector2i(camera.unproject_position(Vector3(-0.7, 0.0, 0.0))) + Vector2i(dx, dy)
			px.x = clampi(px.x, 0, img_time.get_width() - 1)
			px.y = clampi(px.y, 0, img_time.get_height() - 1)
			max_time_mv = maxf(max_time_mv, measure_motion(img_time, px).length())
	print("DEFERRED_WPO mv_frame_time_max=%.4f" % max_time_mv)
	check(max_time_mv > 0.25, "FrameData.time / FrameData.prev_time WPO drives non-zero per-vertex MV")

	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED
	mi.queue_free()
	mmi.queue_free()
	await process_frame


func test_csm_shadow_displaced_opaque_and_masked() -> void:
	# Verifies CSMShadowPass evaluates @vertex WPO for both opaque (scissor=false) and masked (scissor=true).
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.shadow_resolution = 1024
	sun.show()
	sun.shadow_enabled = true
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	set_sun_dir(Vector3(0.0, 0.6, 0.8))

	# White receiver backdrop at z = -0.8.
	var backdrop := MeshInstance3D.new()
	backdrop.mesh = make_quad_mesh(2.5, 1.5)
	backdrop.position = Vector3(0.0, 0.0, -0.8)
	var bg_mat := YutrelMaterial.new()
	bg_mat.set_shader_parameter("base_color", Color(0.9, 0.9, 0.9))
	bg_mat.set_shader_parameter("roughness", 0.95)
	backdrop.material_override = bg_mat
	view.add_child(backdrop)

	# Place casters at y = +0.6, z = 0.0 (inside view frustum); angled sun (0, 0.6, 0.8) projects
	# their shadows onto backdrop at y = 0.0, z = -0.8 with unobstructed camera line-of-sight!
	var caster_op := MeshInstance3D.new()
	caster_op.mesh = make_quad_mesh(0.28, 0.28)
	caster_op.position = Vector3(-1.1, 0.6, 0.0)
	caster_op.material_override = make_wpo_mat(Color(0.5, 0.5, 0.5), Vector3(0.6, 0.0, 0.0), Vector3(0.6, 0.0, 0.0), false)
	view.add_child(caster_op)

	var mask_tex := make_split_alpha_texture()
	var caster_mk := MeshInstance3D.new()
	caster_mk.mesh = make_quad_mesh(0.35, 0.35)
	caster_mk.position = Vector3(0.0, 0.6, 0.0)
	caster_mk.material_override = make_wpo_mat(Color(0.5, 0.5, 0.5), Vector3(0.65, 0.0, 0.0), Vector3(0.65, 0.0, 0.0), true, mask_tex)
	view.add_child(caster_mk)

	var img := await snapshot(4)
	check_all_finite(img, "CSM WPO")

	# Opaque caster moved from x=-1.1 to x=-0.5: rest (-1.1) must be lit, displaced (-0.5) must be shadowed!
	var c_op_rest := sample_world(img, Vector3(-1.1, 0.0, -0.8))
	var c_op_shad := sample_world(img, Vector3(-0.5, 0.0, -0.8))
	# Masked caster moved from x=0.0 to x=+0.65: left half (x=+0.48) shadowed, right cut-out half (x=+0.82) lit!
	var c_mk_rest := sample_world(img, Vector3(0.0, 0.0, -0.8))
	var c_mk_shad := sample_world(img, Vector3(0.48, 0.0, -0.8))
	var c_mk_hole := sample_world(img, Vector3(0.82, 0.0, -0.8))

	print("DEFERRED_WPO csm op_rest=%.3f op_shad=%.3f | mk_rest=%.3f mk_shad=%.3f mk_hole=%.3f" % [
		c_op_rest.r, c_op_shad.r, c_mk_rest.r, c_mk_shad.r, c_mk_hole.r
	])
	check(c_op_rest.r > 0.20, "CSM Opaque WPO: undisplaced rest shadow area stays lit")
	check(c_op_shad.r < 0.05, "CSM Opaque WPO: shadow cast at displaced world position")
	check(c_mk_rest.r > 0.20, "CSM Masked WPO: undisplaced rest shadow area stays lit")
	check(c_mk_shad.r < 0.05, "CSM Masked WPO: opaque half casts displaced shadow")
	check(c_mk_hole.r > 0.20, "CSM Masked WPO: alpha-scissored half lets sunlight pass through")

	backdrop.queue_free()
	caster_op.queue_free()
	caster_mk.queue_free()
	await process_frame


func test_lumen_rt_transparent_and_fsr2_stability() -> void:
	# Exercises Lumen GI + RT Shadows (static RT BLAS/TLAS sharing preserved) +
	# Deferred Transparent WPO + FSR2 temporal upscaler under full Vulkan validation.
	sky.sky_intensity = 0.2
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_QUALITY
	sun.show()
	sun.shadow_enabled = true
	sun.light_energy = 1.5
	set_sun_dir(Vector3(0.3, 0.5, 0.8))

	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.mesh = make_quad_mesh(0.25, 0.25)
	mm.instance_count = 4
	for i in 4:
		mm.set_instance_transform(i, Transform3D(Basis.IDENTITY, Vector3(-0.9 + 0.6 * i, 0.0, 0.0)))
	var mmi := MultiMeshInstance3D.new()
	mmi.multimesh = mm
	mmi.material_override = make_wpo_mat(Color(0.25, 0.75, 0.35), Vector3.ZERO, Vector3.ZERO, false, null, null, 0.0, 0.08)
	view.add_child(mmi)

	# Deferred transparent WPO quad in front.
	var trans := MeshInstance3D.new()
	trans.mesh = make_quad_mesh(0.3, 0.3)
	trans.position = Vector3(0.0, 0.0, 0.5)
	var t_mat := make_wpo_mat(Color(0.2, 0.4, 0.9), Vector3(0.1, 0.0, 0.0), Vector3(0.1, 0.0, 0.0))
	t_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	t_mat.set_shader_parameter("alpha_val", 0.5)
	trans.material_override = t_mat
	view.add_child(trans)

	for step in 6:
		var img := await snapshot(1)
		check_all_finite(img, "Lumen+RT+Transparent+FSR2 WPO step %d" % step)

	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	mmi.queue_free()
	trans.queue_free()
	await process_frame


func emit_deterministic_image_hash() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var mi := MeshInstance3D.new()
	mi.mesh = make_quad_mesh(0.4, 0.4)
	mi.material_override = make_wpo_mat(Color(0.3, 0.75, 0.5), Vector3(0.25, -0.1, 0.0), Vector3(0.25, -0.1, 0.0))
	view.add_child(mi)

	var img := await snapshot(4)
	check_all_finite(img, "Deterministic hash image")
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update(img.get_data())
	print("DEFERRED_WPO IMAGE ", ctx.finish().hex_encode())
	mi.queue_free()
	await process_frame


func run_test() -> void:
	root.disable_3d = true
	view = SubViewport.new()
	view.size = SIZE
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	sky = YutrelEnvironment.new()
	sky.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	sky.sky_color = Color(0.0, 0.0, 0.0)
	sky.sky_intensity = 0.0
	sky.auto_exposure_enabled = false
	sky.bloom_enabled = false
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	view.add_child(sky)

	camera = Camera3D.new()
	camera.position = Vector3(0.0, 0.0, 2.2)
	camera.fov = 60.0
	camera.current = true
	view.add_child(camera)

	sun = DirectionalLight3D.new()
	view.add_child(sun)

	wpo_shader = load("res://wpo_deferred.slang")
	check(wpo_shader != null and wpo_shader.get_last_error().is_empty(), "wpo_deferred.slang compiled cleanly: %s" % [wpo_shader.get_last_error() if wpo_shader != null else "null"])

	await test_opaque_and_masked_depth_base_match_and_tex_sample()
	await test_static_mesh_and_multimesh_motion_vectors()
	await test_csm_shadow_displaced_opaque_and_masked()
	await test_lumen_rt_transparent_and_fsr2_stability()
	await emit_deterministic_image_hash()

	if failures == 0:
		print("DEFERRED_WPO PASS")
	else:
		print("DEFERRED_WPO FAILURES=%d" % failures)
	quit(failures)
