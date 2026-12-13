extends SceneTree

const SIZE := Vector2i(257, 159)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var fwd_soft_shader: YutrelShader
var fwd_opaque_shader: YutrelShader
var failures := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error("GPU_PARTICLES FAIL: " + message)


func snapshot(frames := 4) -> Image:
	for _i in frames:
		await process_frame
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


func make_quad_mesh(half_w: float, half_h: float, offset: Vector3 = Vector3.ZERO) -> ArrayMesh:
	var arr := []
	arr.resize(Mesh.ARRAY_MAX)
	arr[Mesh.ARRAY_VERTEX] = PackedVector3Array([
		Vector3(-half_w, -half_h, 0.0) + offset,
		Vector3(half_w, -half_h, 0.0) + offset,
		Vector3(half_w, half_h, 0.0) + offset,
		Vector3(-half_w, half_h, 0.0) + offset,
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


func make_unlit_mat(col: Color, use_vertex_color: bool = false, alpha_mode: int = YutrelMaterial.ALPHA_MODE_OPAQUE) -> YutrelMaterial:
	var m := YutrelMaterial.new()
	m.set_shader_parameter("shading_model", 1)
	m.set_shader_parameter("base_color", col)
	m.set_shader_parameter("vertex_color_use_as_albedo", use_vertex_color)
	m.alpha_mode = alpha_mode
	m.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	return m


func make_lit_mat(col: Color) -> YutrelMaterial:
	var m := YutrelMaterial.new()
	m.set_shader_parameter("base_color", col)
	m.set_shader_parameter("roughness", 1.0)
	m.set_shader_parameter("metallic", 0.0)
	m.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	return m


func make_static_process_mat(col: Color = Color.WHITE) -> ParticleProcessMaterial:
	var pm := ParticleProcessMaterial.new()
	pm.gravity = Vector3.ZERO
	pm.initial_velocity_min = 0.0
	pm.initial_velocity_max = 0.0
	pm.spread = 0.0
	pm.color = col
	return pm


func make_shader_process_mat(code: String) -> ShaderMaterial:
	var sh := Shader.new()
	sh.code = code
	var sm := ShaderMaterial.new()
	sm.shader = sh
	return sm


func configure_deterministic_emitter(p: GPUParticles3D, amount: int, local_coords: bool) -> void:
	p.amount = amount
	p.lifetime = 10.0
	p.explosiveness = 1.0
	p.randomness = 0.0
	p.fixed_fps = 60
	p.preprocess = 0.25
	p.local_coords = local_coords
	p.use_fixed_seed = true
	p.seed = 42
	p.visibility_aabb = AABB(Vector3(-4, -4, -4), Vector3(8, 8, 8))
	p.emitting = true


func test_deferred_opaque_local_global_and_multipass() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.hide()

	# Emitter A: world-space (local_coords = false), 2 draw passes on the same GPUParticles3D,
	# verifying multi-draw-pass expansion + per-particle instance_color modulation.
	var p_world := GPUParticles3D.new()
	configure_deterministic_emitter(p_world, 2, false)
	p_world.position = Vector3(-0.55, 0.0, 0.0)
	p_world.process_material = make_static_process_mat(Color(1.0, 1.0, 1.0, 1.0))

	var m_pass1 := make_quad_mesh(0.16, 0.16, Vector3(-0.22, 0.0, 0.0))
	m_pass1.surface_set_material(0, make_unlit_mat(Color(0.9, 0.1, 0.1), true))
	var m_pass2 := make_quad_mesh(0.16, 0.16, Vector3(0.22, 0.0, 0.0))
	m_pass2.surface_set_material(0, make_unlit_mat(Color(0.1, 0.85, 0.15), true))
	p_world.draw_passes = 2
	p_world.draw_pass_1 = m_pass1
	p_world.draw_pass_2 = m_pass2
	view.add_child(p_world)

	# Emitter B: local-space (local_coords = true) with ParticleProcessMaterial.color = cyan.
	var p_local := GPUParticles3D.new()
	configure_deterministic_emitter(p_local, 2, true)
	p_local.position = Vector3(0.45, 0.0, 0.0)
	p_local.process_material = make_static_process_mat(Color(0.0, 0.8, 0.9, 1.0))
	var m_local := make_quad_mesh(0.18, 0.18)
	m_local.surface_set_material(0, make_unlit_mat(Color(1.0, 1.0, 1.0), true))
	p_local.draw_pass_1 = m_local
	view.add_child(p_local)

	var img0 := await snapshot(5)
	check_all_finite(img0, "Deferred opaque particles initial")

	var c_p1 := sample_world(img0, Vector3(-0.77, 0.0, 0.0))
	var c_p2 := sample_world(img0, Vector3(-0.33, 0.0, 0.0))
	var c_loc := sample_world(img0, Vector3(0.45, 0.0, 0.0))
	var c_bg := sample_world(img0, Vector3(0.0, 0.7, 0.0))
	print("GPU_PARTICLES deferred_opaque p1=%s p2=%s loc=%s bg=%s" % [c_p1, c_p2, c_loc, c_bg])
	var exp_p1 := Color(0.9, 0.1, 0.1).srgb_to_linear()
	var exp_p2 := Color(0.1, 0.85, 0.15).srgb_to_linear()
	var exp_loc := Color(0.0, 0.8, 0.9).srgb_to_linear()
	check(absf(c_p1.r - exp_p1.r) < 0.05 and c_p1.g < 0.05 and c_p1.b < 0.05, "Deferred draw_pass_1 renders red at world pos")
	check(absf(c_p2.g - exp_p2.g) < 0.05 and c_p2.r < 0.05 and c_p2.b < 0.05, "Deferred draw_pass_2 renders green at world pos")
	check(absf(c_loc.g - exp_loc.g) < 0.05 and absf(c_loc.b - exp_loc.b) < 0.05 and c_loc.r < 0.05, "Deferred local_coords particle modulates by instance_color")
	check(c_bg.r < 0.02 and c_bg.g < 0.02 and c_bg.b < 0.02, "Background remains dark")

	# Move local_coords emitter -> rendered particles must follow emitter transform.
	p_local.position = Vector3(0.75, 0.35, 0.0)
	var img1 := await snapshot(5)
	check_all_finite(img1, "Deferred opaque local_coords moved")
	var c_old := sample_world(img1, Vector3(0.45, 0.0, 0.0))
	var c_new := sample_world(img1, Vector3(0.75, 0.35, 0.0))
	print("GPU_PARTICLES local_moved old=%s new=%s" % [c_old, c_new])
	check(c_old.g < 0.05 and c_old.b < 0.05, "Moved local_coords emitter clears old position")
	check(absf(c_new.g - exp_loc.g) < 0.05 and absf(c_new.b - exp_loc.b) < 0.05, "Moved local_coords emitter renders at new position")

	p_world.queue_free()
	p_local.queue_free()
	await process_frame


func test_csm_shadow_casting() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	sun.shadow_enabled = true
	var sun_dir := Vector3(0.45, 0.0, 0.893).normalized()
	set_sun_dir(sun_dir)

	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(1.8, 1.2)
	wall.position = Vector3(0.0, 0.0, -0.7)
	wall.material_override = make_lit_mat(Color(1.0, 1.0, 1.0))
	view.add_child(wall)

	var caster := GPUParticles3D.new()
	configure_deterministic_emitter(caster, 2, true)
	caster.position = Vector3(0.25, 0.0, 0.0)
	caster.process_material = make_static_process_mat(Color.WHITE)
	var cm := make_quad_mesh(0.22, 0.22)
	cm.surface_set_material(0, make_lit_mat(Color(0.2, 0.2, 0.2)))
	caster.draw_pass_1 = cm
	caster.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	view.add_child(caster)

	var shadow_x := 0.25 - 0.7 * (sun_dir.x / sun_dir.z)
	var shadow_pt := Vector3(shadow_x, 0.0, -0.7)
	var lit_pt := Vector3(shadow_x, 0.55, -0.7)

	var img_sh := await snapshot(5)
	check_all_finite(img_sh, "CSM particle shadow")
	var c_sh := sample_world(img_sh, shadow_pt)
	var c_lit := sample_world(img_sh, lit_pt)
	print("GPU_PARTICLES csm_shadow shadowed=%s lit=%s" % [c_sh, c_lit])
	check(c_lit.r > 0.35, "Wall is brightly lit outside particle shadow")
	check(c_sh.r < c_lit.r * 0.25, "Opaque GPUParticles3D casts CSM shadow onto deferred receiver")

	caster.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	var img_nosh := await snapshot(5)
	var c_nosh := sample_world(img_nosh, shadow_pt)
	print("GPU_PARTICLES csm_shadow_off sample=%s" % [c_nosh])
	check(c_nosh.r > c_lit.r * 0.8, "SHADOW_CASTING_SETTING_OFF disables particle CSM shadow")

	wall.queue_free()
	caster.queue_free()
	sun.hide()
	await process_frame


func test_standard_transparent_and_view_depth_order() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	# Particle 0 is placed IN FRONT (z=+0.35, red alpha=0.5), particle 1 IN BACK (z=-0.35, blue alpha=0.9).
	# With DRAW_ORDER_VIEW_DEPTH, back (blue) must draw BEFORE front (red), yielding ~(0.5, 0, 0.45).
	# If sorting were lost (draw index 0 then 1), blue would overwrite red -> ~(0.05, 0, 0.9).
	var p := GPUParticles3D.new()
	configure_deterministic_emitter(p, 2, true)
	p.draw_order = GPUParticles3D.DRAW_ORDER_VIEW_DEPTH
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	if (INDEX == 0u) {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(0.0, 0.0, 0.35);
		COLOR = vec4(1.0, 0.0, 0.0, 0.5);
	} else {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(0.0, 0.0, -0.35);
		COLOR = vec4(0.0, 0.0, 1.0, 0.9);
	}
}
void process() {
}
""")
	var m := make_quad_mesh(0.4, 0.4)
	m.surface_set_material(0, make_unlit_mat(Color(1.0, 1.0, 1.0, 1.0), true, YutrelMaterial.ALPHA_MODE_BLEND))
	p.draw_pass_1 = m
	view.add_child(p)

	var img := await snapshot(5)
	check_all_finite(img, "Transparent VIEW_DEPTH particles")
	var c := sample_world(img, Vector3(0.0, 0.0, 0.0))
	print("GPU_PARTICLES transparent_view_depth center=%s" % [c])
	check(c.r > 0.40 and c.r < 0.62, "Transparent VIEW_DEPTH preserves front red over back blue (R=%.3f)" % c.r)
	check(c.b > 0.35 and c.b < 0.58, "Transparent VIEW_DEPTH preserves back blue attenuated by front alpha (B=%.3f)" % c.b)
	check(c.g < 0.05, "Transparent VIEW_DEPTH green remains near zero")

	p.queue_free()
	await process_frame


func test_custom_forward_particles_soft_depth_and_opaque_compacted() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	# 1. Opaque @domain(forward) particles (exercises JOB_COMPACT_INDIRECT + FORWARD_PREPASS + SV_VulkanInstanceID):
	# 6 total slots, only indices 0 & 1 are positioned on-screen while 2..5 stay dead (zero scale) -> atomic compaction!
	var p_fwd_op := GPUParticles3D.new()
	configure_deterministic_emitter(p_fwd_op, 6, true)
	p_fwd_op.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	if (INDEX == 0u) {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(-0.7, 0.45, 0.0);
		COLOR = vec4(0.95, 0.2, 0.1, 1.0);
	} else if (INDEX == 1u) {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(-0.25, 0.45, 0.0);
		COLOR = vec4(0.15, 0.9, 0.3, 1.0);
	} else {
		ACTIVE = false;
	}
}
void process() {
}
""")
	var fwd_op_mat := YutrelMaterial.new()
	fwd_op_mat.shader = fwd_opaque_shader
	fwd_op_mat.set_shader_parameter("tint", Vector3(1.0, 1.0, 1.0))
	var m_op := make_quad_mesh(0.15, 0.15)
	m_op.surface_set_material(0, fwd_op_mat)
	p_fwd_op.draw_pass_1 = m_op
	view.add_child(p_fwd_op)

	# 2. Transparent @domain(forward) soft-particle reading scene_depth_copy + instance_color + instance_custom:
	# Place a dark opaque wall behind the right half (x in [0.15, 0.85]) at z = 0.0,
	# while the particle spans x in [-0.45, 0.65] at z = 0.03 (depth delta = 0.03 vs soft_fade_distance = 0.5).
	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(0.35, 0.35)
	wall.position = Vector3(0.5, -0.35, 0.0)
	wall.material_override = make_unlit_mat(Color(0.05, 0.05, 0.05))
	view.add_child(wall)

	var p_fwd_soft := GPUParticles3D.new()
	configure_deterministic_emitter(p_fwd_soft, 2, true)
	p_fwd_soft.draw_order = GPUParticles3D.DRAW_ORDER_VIEW_DEPTH
	p_fwd_soft.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	if (INDEX == 0u) {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(0.1, -0.35, 0.03);
		COLOR = vec4(0.0, 0.85, 1.0, 1.0);
		CUSTOM = vec4(0.95, 0.6, 0.1, 1.0);
	} else {
		TRANSFORM = mat4(1.0);
		TRANSFORM[3].xyz = vec3(0.5, 0.45, 0.0);
		COLOR = vec4(0.2, 0.2, 0.9, 1.0);
		CUSTOM = vec4(0.85, 0.15, 0.85, 1.0);
	}
}
void process() {
}
""")
	var fwd_soft_mat := YutrelMaterial.new()
	fwd_soft_mat.shader = fwd_soft_shader
	fwd_soft_mat.set_shader_parameter("soft_fade_distance", 0.5)
	fwd_soft_mat.set_shader_parameter("use_custom_channel", 0.0)
	fwd_soft_mat.set_shader_parameter("alpha_scale", 1.0)
	var m_soft := make_quad_mesh(0.55, 0.2)
	m_soft.surface_set_material(0, fwd_soft_mat)
	p_fwd_soft.draw_pass_1 = m_soft
	view.add_child(p_fwd_soft)

	var img := await snapshot(5)
	check_all_finite(img, "Custom forward particles (opaque compacted + soft transparent)")

	var c_op0 := sample_world(img, Vector3(-0.7, 0.45, 0.0))
	var c_op1 := sample_world(img, Vector3(-0.25, 0.45, 0.0))
	var c_soft_far := sample_world(img, Vector3(-0.25, -0.35, 0.03))
	var c_soft_near_wall := sample_world(img, Vector3(0.45, -0.35, 0.03))
	print("GPU_PARTICLES custom_forward op0=%s op1=%s soft_far=%s soft_near_wall=%s" % [c_op0, c_op1, c_soft_far, c_soft_near_wall])

	check(c_op0.r > 0.8 and c_op0.g < 0.3, "Forward opaque particle 0 reads instance_color via SV_VulkanInstanceID")
	check(c_op1.g > 0.75 and c_op1.r < 0.3, "Forward opaque particle 1 reads distinct instance_color via SV_VulkanInstanceID")
	check(c_soft_far.b > 0.85 and c_soft_far.g > 0.7, "Forward transparent soft particle is bright against far background")
	check(c_soft_near_wall.b < 0.25 and c_soft_far.b > c_soft_near_wall.b * 3.0,
			"Forward soft particle fades smoothly near opaque wall via scene_depth_copy")

	# Verify instance_custom plumbing in custom forward shader.
	fwd_soft_mat.set_shader_parameter("use_custom_channel", 1.0)
	var img_custom := await snapshot(4)
	var c_cust := sample_world(img_custom, Vector3(0.5, 0.45, 0.0))
	print("GPU_PARTICLES custom_forward instance_custom=%s" % [c_cust])
	check(c_cust.r > 0.7 and c_cust.b > 0.7 and c_cust.g < 0.25, "Forward particle reads per-particle instance_custom")

	p_fwd_op.queue_free()
	p_fwd_soft.queue_free()
	wall.queue_free()
	await process_frame


func test_motion_vectors() -> void:
	# Exercises double-buffered particle motion vectors (DRAW_ORDER_INDEX + FSR2/TAA history active)
	# and local_coords emitter translation motion vectors.
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_FSR2
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	sun.hide()

	var p_mv := GPUParticles3D.new()
	configure_deterministic_emitter(p_mv, 4, true)
	p_mv.draw_order = GPUParticles3D.DRAW_ORDER_INDEX
	p_mv.position = Vector3(-0.3, 0.0, 0.0)
	p_mv.process_material = make_static_process_mat(Color(0.8, 0.8, 0.2, 1.0))
	var m_mv := make_quad_mesh(0.28, 0.28)
	m_mv.surface_set_material(0, make_unlit_mat(Color.WHITE, true))
	p_mv.draw_pass_1 = m_mv
	view.add_child(p_mv)

	# Warm up frames with FSR2 active, then translate emitter and verify exact motion vector direction/magnitude.
	await snapshot(3)
	view.debug_draw = Viewport.DEBUG_DRAW_MOTION_VECTORS
	p_mv.position = Vector3(-0.05, 0.0, 0.0)
	var img_mv := await snapshot(1)
	check_all_finite(img_mv, "Particle motion vectors under FSR2")
	var p_curr := camera.unproject_position(Vector3(-0.05, 0.0, 0.0))
	var p_prev := camera.unproject_position(Vector3(-0.3, 0.0, 0.0))
	var exp_mv := p_prev - p_curr
	var mv := measure_motion(img_mv, Vector2i(p_curr))
	print("GPU_PARTICLES motion_vector measured=%s exp=%s" % [mv, exp_mv])
	check(mv.length() > 2.0 and mv.distance_to(exp_mv) < 1.5,
			"Moving local_coords particle writes accurate motion vector (got %s vs exp %s)" % [mv, exp_mv])

	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	p_mv.queue_free()
	await process_frame


func test_billboard_collider_lumen_and_lifecycle_churn() -> void:
	sky.sky_intensity = 0.15
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	sun.show()
	sun.shadow_enabled = true
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.3, 0.6, 0.75))

	# 1. Z-Billboard alignment: rotate emitter 90 deg around Y (quad would be edge-on without billboard).
	var p_bb := GPUParticles3D.new()
	configure_deterministic_emitter(p_bb, 4, false)
	p_bb.position = Vector3(-0.4, 0.0, 0.0)
	p_bb.rotation_degrees = Vector3(0.0, 90.0, 0.0)
	p_bb.transform_align = GPUParticles3D.TRANSFORM_ALIGN_Z_BILLBOARD
	p_bb.process_material = make_static_process_mat(Color(1.0, 0.85, 0.1, 1.0))
	var m_bb := make_quad_mesh(0.22, 0.22)
	m_bb.surface_set_material(0, make_unlit_mat(Color(1.0, 1.0, 1.0), true))
	p_bb.draw_pass_1 = m_bb
	view.add_child(p_bb)

	# 2. Collision box + falling particles under Lumen + RT shadows.
	var col := GPUParticlesCollisionBox3D.new()
	col.size = Vector3(2.0, 0.2, 2.0)
	col.position = Vector3(0.4, -0.4, 0.0)
	view.add_child(col)

	var p_sim := GPUParticles3D.new()
	p_sim.amount = 16
	p_sim.lifetime = 1.5
	p_sim.local_coords = false
	p_sim.position = Vector3(0.4, 0.3, 0.0)
	p_sim.visibility_aabb = AABB(Vector3(-3, -3, -3), Vector3(6, 6, 6))
	var sim_pm := ParticleProcessMaterial.new()
	sim_pm.gravity = Vector3(0.0, -4.0, 0.0)
	sim_pm.collision_mode = ParticleProcessMaterial.COLLISION_RIGID
	sim_pm.color = Color(0.2, 0.7, 1.0, 1.0)
	p_sim.process_material = sim_pm
	var m_sim := make_quad_mesh(0.08, 0.08)
	m_sim.surface_set_material(0, make_unlit_mat(Color(1.0, 1.0, 1.0), true))
	p_sim.draw_pass_1 = m_sim
	p_sim.emitting = true
	view.add_child(p_sim)

	var img_bb := await snapshot(5)
	check_all_finite(img_bb, "Billboard + Collider + Lumen + RT")
	var c_bb := sample_world(img_bb, Vector3(-0.4, 0.0, 0.0))
	print("GPU_PARTICLES billboard sample=%s" % [c_bb])
	check(c_bb.r > 0.75 and c_bb.g > 0.65, "TRANSFORM_ALIGN_Z_BILLBOARD faces camera despite 90-deg emitter rotation")

	# 3. Dynamic lifecycle churn: resize amount, toggle emitting, swap material across pipelines.
	p_sim.amount = 64
	await snapshot(2)
	p_sim.emitting = false
	await snapshot(2)
	p_sim.amount = 8
	p_sim.emitting = true
	m_sim.surface_set_material(0, make_unlit_mat(Color(1.0, 0.5, 0.2, 0.6), true, YutrelMaterial.ALPHA_MODE_BLEND))
	await snapshot(2)
	var fwd_m := YutrelMaterial.new()
	fwd_m.shader = fwd_soft_shader
	m_sim.surface_set_material(0, fwd_m)
	var img_churn := await snapshot(3)
	check_all_finite(img_churn, "Lifecycle churn after amount resize and material swap")

	p_bb.queue_free()
	p_sim.queue_free()
	col.queue_free()
	sun.hide()
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.sky_intensity = 0.0
	await process_frame


func emit_deterministic_image_hash() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.hide()

	var p_def := GPUParticles3D.new()
	configure_deterministic_emitter(p_def, 2, true)
	p_def.position = Vector3(-0.45, 0.0, 0.0)
	p_def.process_material = make_static_process_mat(Color(0.85, 0.35, 0.2, 1.0))
	var m_def := make_quad_mesh(0.25, 0.25)
	m_def.surface_set_material(0, make_unlit_mat(Color.WHITE, true))
	p_def.draw_pass_1 = m_def
	view.add_child(p_def)

	var p_fwd := GPUParticles3D.new()
	configure_deterministic_emitter(p_fwd, 2, true)
	p_fwd.position = Vector3(0.45, 0.0, 0.0)
	p_fwd.process_material = make_static_process_mat(Color(0.2, 0.75, 0.9, 0.75))
	var fm := YutrelMaterial.new()
	fm.shader = fwd_soft_shader
	fm.set_shader_parameter("soft_fade_distance", 0.0)
	var m_fwd := make_quad_mesh(0.25, 0.25)
	m_fwd.surface_set_material(0, fm)
	p_fwd.draw_pass_1 = m_fwd
	view.add_child(p_fwd)

	var img := await snapshot(5)
	check_all_finite(img, "Deterministic hash image")
	var ctx := HashingContext.new()
	ctx.start(HashingContext.HASH_SHA256)
	ctx.update(img.get_data())
	print("GPU_PARTICLES IMAGE ", ctx.finish().hex_encode())

	if OS.has_environment("YUTREL_GPU_PARTICLES_RELOAD_MARKER"):
		print("GPU_PARTICLES READY FOR RELOAD")
		var marker := OS.get_environment("YUTREL_GPU_PARTICLES_RELOAD_MARKER")
		while not FileAccess.file_exists(marker):
			await create_timer(0.1).timeout
		check((await snapshot(4)).get_data() == img.get_data(), "Hot reload of particle_expand.slang preserves identical render")

	p_def.queue_free()
	p_fwd.queue_free()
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
	sky.tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	view.add_child(sky)

	camera = Camera3D.new()
	camera.position = Vector3(0.0, 0.0, 2.2)
	camera.fov = 60.0
	camera.current = true
	view.add_child(camera)

	sun = DirectionalLight3D.new()
	view.add_child(sun)

	fwd_soft_shader = load("res://particle_forward.slang")
	check(fwd_soft_shader != null and fwd_soft_shader.get_last_error().is_empty(),
			"particle_forward.slang compiled cleanly: %s" % [fwd_soft_shader.get_last_error() if fwd_soft_shader != null else "null"])
	fwd_opaque_shader = load("res://particle_forward_opaque.slang")
	check(fwd_opaque_shader != null and fwd_opaque_shader.get_last_error().is_empty(),
			"particle_forward_opaque.slang compiled cleanly: %s" % [fwd_opaque_shader.get_last_error() if fwd_opaque_shader != null else "null"])

	await test_deferred_opaque_local_global_and_multipass()
	await test_csm_shadow_casting()
	await test_standard_transparent_and_view_depth_order()
	await test_custom_forward_particles_soft_depth_and_opaque_compacted()
	await test_motion_vectors()
	await test_billboard_collider_lumen_and_lifecycle_churn()
	await emit_deterministic_image_hash()

	if failures == 0:
		print("GPU_PARTICLES PASS")
	else:
		print("GPU_PARTICLES FAILURES=%d" % failures)
	quit(failures)
