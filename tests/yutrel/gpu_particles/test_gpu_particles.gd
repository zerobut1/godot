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


# Eight joints at 64 Hz over half a second sample history every four ticks.
# At t = 0.5 the head is at y = 0.5 and the tail at y = -0.375. The
# undeformed ribbon is deliberately much shorter than the expected trail.
func make_ribbon(shape: RibbonTrailMesh.Shape = RibbonTrailMesh.SHAPE_FLAT) -> RibbonTrailMesh:
	var mesh := RibbonTrailMesh.new()
	mesh.shape = shape
	mesh.sections = 7
	mesh.section_segments = 2
	mesh.section_length = 0.04
	mesh.size = 0.28
	mesh.material = make_unlit_mat(Color.WHITE, true)
	return mesh


func make_trail(mesh: Mesh, amount := 1, local := true) -> GPUParticles3D:
	var p := GPUParticles3D.new()
	configure_deterministic_emitter(p, amount, local)
	p.trail_enabled = true
	p.trail_lifetime = 0.5
	p.fixed_fps = 64
	p.fract_delta = false
	p.interpolate = false
	p.speed_scale = 0.0
	p.preprocess = 0.5
	p.draw_pass_1 = mesh
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = EMISSION_TRANSFORM;
	TRANSFORM[3].y -= 0.5;
	CUSTOM = vec4(0.0, 1.0, 0.0, 0.0);
}
void process() {
	CUSTOM.w += DELTA;
	TRANSFORM[3].y += 2.0 * DELTA;
	float t = clamp(2.0 * CUSTOM.w, 0.0, 1.0);
	COLOR = vec4(t, 0.0, 1.0 - t, 1.0);
}
""")
	return p


func make_particle_material(code: String) -> YutrelMaterial:
	var shader := YutrelShader.new()
	shader.code = code
	check(shader.get_last_error().is_empty(), "Particle material compile: " + shader.get_last_error())
	var mat := YutrelMaterial.new()
	mat.shader = shader
	mat.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	return mat


func check_trail_gradient(img: Image, x: float, label: String) -> void:
	var head := sample_world(img, Vector3(x, 0.35, 0))
	var tail := sample_world(img, Vector3(x, -0.25, 0))
	check(head.r > 0.7 and head.b < 0.3 and tail.b > 0.6 and tail.r < 0.4,
			"%s skinned head/tail colors: %s, %s" % [label, head, tail])


func test_trail_meshes_and_shared_world() -> void:
	# A stale rest-mesh AABB for a global trail is well outside both frusta.
	var origin := Vector3(128, 0, 0)
	camera.position += origin
	var flat := make_trail(make_ribbon(), 1, false)
	flat.position = origin
	flat.transform_align = GPUParticles3D.TRANSFORM_ALIGN_Z_BILLBOARD
	view.add_child(flat)
	var crossed := make_trail(make_ribbon(RibbonTrailMesh.SHAPE_CROSS))
	crossed.position = origin + Vector3(-0.8, 0, 0)
	crossed.scale = Vector3(-1.2, 1, 0.7)
	view.add_child(crossed)
	var tube_mesh := TubeTrailMesh.new()
	tube_mesh.sections = 7
	tube_mesh.section_length = 0.04
	tube_mesh.radius = 0.12
	tube_mesh.material = make_unlit_mat(Color.WHITE, true)
	var tube := make_trail(tube_mesh)
	tube.position = origin + Vector3(0.8, 0, 0)
	view.add_child(tube)

	var other := SubViewport.new()
	other.size = SIZE
	other.world_3d = view.find_world_3d()
	other.use_hdr_2d = true
	other.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(other)
	RenderingServer.viewport_set_disable_2d(other.get_viewport_rid(), true)
	var side := Camera3D.new()
	side.fov = camera.fov
	other.add_child(side)
	side.look_at_from_position(origin + Vector3(2.2, 0, 0), origin)
	side.make_current()
	# Only the flat ribbon should be visible from the side.
	crossed.layers = 2
	tube.layers = 2
	side.cull_mask = 1
	var img := await snapshot(5)
	check_all_finite(img, "Far, mirrored and billboard trails")
	check_trail_gradient(img, flat.position.x, "Flat billboard")
	check_trail_gradient(img, crossed.position.x, "Mirrored cross")
	check_trail_gradient(img, tube.position.x, "Tube")
	var side_img := other.get_texture().get_image()
	for dx: int in [-5, 5]:
		var px := Vector2i(side.unproject_position(origin + Vector3(0, 0.35, 0))) + Vector2i(dx, 0)
		check(side_img.get_pixelv(px).r > 0.65, "Shared World3D billboard faces the side camera at x offset %d" % dx)
	flat.position.y = 1.2
	await snapshot(2)
	flat.restart()
	img = await snapshot(4)
	check(sample_world(img, origin + Vector3(0, 0.95, 0)).b > 0.6, "A visible tail survives culling when the head is above the frustum")
	other.queue_free()
	flat.queue_free()
	crossed.queue_free()
	tube.queue_free()
	camera.position -= origin
	await process_frame


func test_custom_trail_skin() -> void:
	var skin := Skin.new()
	var reflected := Basis(Vector3(-1, 0, 0.5), Vector3.UP, Vector3.BACK)
	for x: float in [0.0, 0.2, 0.4, 0.8, -2.0]:
		skin.add_bind(skin.get_bind_count(), Transform3D(reflected, Vector3(x, 0, 0)))
	var frame_probe := make_particle_material("""// @domain(forward)
// @queue(opaque)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=true, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;
public struct MaterialParams {};
public float4 evaluate_forward(ForwardInput input, MaterialParams p) {
	return float4(dot(input.normal_ws, normalize(float3(-0.5, 0, -1))),
			dot(input.tangent_ws, normalize(float3(-1, 0, 0.5))), input.binormal_ws.y, 1.0);
}
""")
	for eight: bool in [false, true]:
		var arr := make_quad_mesh(0.1, 0.2).surface_get_arrays(0)
		var ids := PackedInt32Array()
		var weights := PackedFloat32Array()
		var colors := PackedColorArray()
		for _i in 4:
			colors.append(Color(0.5, 1, 0))
			for k in 4:
				ids.append(k)
				weights.append(0.125 if eight else 0.25)
			if eight:
				# The trail contract renormalizes just the first four influences.
				ids.append_array(PackedInt32Array([4, 0, 0, 0]))
				weights.append_array(PackedFloat32Array([0.5, 0, 0, 0]))
		arr[Mesh.ARRAY_COLOR] = colors
		arr[Mesh.ARRAY_BONES] = ids
		arr[Mesh.ARRAY_WEIGHTS] = weights
		var mesh := ArrayMesh.new()
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr, [], {}, Mesh.ARRAY_FLAG_USE_8_BONE_WEIGHTS if eight else 0)
		mesh.surface_set_material(0, make_unlit_mat(Color.WHITE, true))
		var p := make_trail(mesh)
		p.draw_skin = skin
		p.process_material = make_shader_process_mat("""
shader_type particles;
void start() { TRANSFORM = mat4(1.0); COLOR = vec4(0.5, 0.5, 1.0, 1.0); }
void process() {}
""")
		view.add_child(p)
		var img := await snapshot()
		var c := sample_world(img, Vector3(0.35, 0, 0))
		check(absf(c.r - 0.25) < 0.04 and absf(c.g - 0.5) < 0.04 and c.b < 0.04,
				"draw_skin bind poses, normalized weights and rest color (8 weights=%s): %s" % [eight, c])
		check(sample_world(img, Vector3.ZERO).v < 0.03, "draw_skin leaves rest location empty")
		p.material_override = frame_probe
		c = sample_world(await snapshot(3), Vector3(0.35, 0, 0))
		check(c.r > 0.98 and c.g > 0.98 and c.b > 0.98, "Reflected cofactor normal, tangent and handedness: %s" % c)
		p.queue_free()
		await process_frame


func test_trail_birth_partial_joints_and_expiration() -> void:
	var p := make_trail(make_ribbon())
	p.preprocess = 0.0
	p.one_shot = true
	p.lifetime = 0.75
	p.position.x = 0.9
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() { CUSTOM = vec4(0.0); }
void process() {
	CUSTOM.w += DELTA;
	TRANSFORM = mat4(1.0);
	TRANSFORM[3].y = 2.0 * CUSTOM.w - 0.5;
	if (CUSTOM.w >= 0.4375) {
		TRANSFORM = mat4(0.0);
		TRANSFORM[3] = vec4(-0.9, 0.0, 0.0, 1.0);
	}
	if (CUSTOM.w >= LIFETIME) { ACTIVE = false; }
}
""")
	view.add_child(p)
	p.request_particles_process(0.125)
	var birth := await snapshot()
	check(sample_world(birth, Vector3(0.9, -0.35, 0)).r > 0.8, "Zero-preprocess trail starts at emission")
	check(sample_world(birth, Vector3(0.9, 0.1, 0)).r < 0.02, "New trail has not reached its full length")
	p.request_particles_process(0.375)
	var grown := await snapshot(2)
	check_all_finite(grown, "Zero-scale head with live tail")
	check(sample_world(grown, Vector3(0.9, 0.1, 0)).r > 0.8, "Trail grows and remains live with a collapsed head")
	for y in range(-4, 20):
		check(sample_world(grown, Vector3(0.45, float(y) / 64.0, 0)).r < 0.02, "Invalid joints never stretch to world origin")
	p.request_particles_process(0.0, 0.375)
	var dead := await snapshot(2)
	check_all_finite(dead, "Expired trail")
	check(sample_world(dead, Vector3(0.9, 0.1, 0)).r < 0.02, "Expired trail removes all segments")
	p.restart()
	p.request_particles_process(0.25)
	check(sample_world(await snapshot(2), Vector3(0.9, -0.2, 0)).r > 0.8, "Restart revives a one-shot trail")
	p.queue_free()
	await process_frame


func test_trail_draw_order_and_forward_soft_depth() -> void:
	var ribbon := make_ribbon()
	ribbon.material = make_unlit_mat(Color.WHITE, true, YutrelMaterial.ALPHA_MODE_BLEND)
	var p := make_trail(ribbon, 2)
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = mat4(1.0);
	TRANSFORM[3].y = -0.5;
	COLOR = INDEX == 0u ? vec4(1.0, 0.0, 0.0, 0.5) : vec4(0.0, 0.0, 1.0, 0.5);
}
void process() { TRANSFORM[3].y += 2.0 * DELTA; }
""")
	view.add_child(p)
	var forward := make_particle_material("""// @domain(forward)
// @queue(transparent)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=alpha, cull=off)
// @cast_shadow(false)
import yutrel_forward;
public struct MaterialParams {};
public float4 evaluate_forward(ForwardInput input, MaterialParams p) { return input.vertex_color; }
""")
	# At phase 0.05 the lifetime split for two particles is 1.
	for use_forward: bool in [false, true]:
		p.material_override = forward if use_forward else null
		for order: GPUParticles3D.DrawOrder in [GPUParticles3D.DRAW_ORDER_INDEX, GPUParticles3D.DRAW_ORDER_LIFETIME, GPUParticles3D.DRAW_ORDER_REVERSE_LIFETIME]:
			p.draw_order = order
			var c := sample_world(await snapshot(3), Vector3(0, -0.2, 0))
			var red_last := order == GPUParticles3D.DRAW_ORDER_LIFETIME
			check(absf(c.r - (0.5 if red_last else 0.25)) < 0.06 and absf(c.b - (0.25 if red_last else 0.5)) < 0.06,
					"Transparent trail order %d forward=%s preserves both layers: %s" % [order, use_forward, c])
	p.queue_free()
	await process_frame

	var soft := YutrelMaterial.new()
	soft.shader = fwd_soft_shader
	soft.set_shader_parameter("use_custom_channel", 1.0)
	soft.set_shader_parameter("soft_fade_distance", 0.5)
	var soft_trail := make_trail(make_ribbon())
	soft_trail.draw_order = GPUParticles3D.DRAW_ORDER_VIEW_DEPTH
	soft_trail.material_override = soft
	soft_trail.position.z = 0.03
	view.add_child(soft_trail)
	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(0.3, 0.2)
	wall.material_override = make_unlit_mat(Color.BLACK)
	wall.position.y = -0.25
	view.add_child(wall)
	var img := await snapshot()
	var far_col := sample_world(img, Vector3(0, 0.25, 0.03))
	var near_col := sample_world(img, Vector3(0, -0.25, 0.03))
	check(far_col.g > 0.9 and far_col.r < 0.05 and near_col.g < 0.15 and near_col.g > 0.01,
			"Forward VIEW_DEPTH soft trail uses head custom data and fades into wall: %s, %s" % [far_col, near_col])
	soft_trail.queue_free()
	wall.queue_free()
	await process_frame


func test_trail_material_chains() -> void:
	var p := make_trail(make_ribbon())
	var red := make_unlit_mat(Color.RED)
	p.material_override = red
	var overlay := make_particle_material("""// @domain(forward)
// @queue(pre_transparent)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;
public struct MaterialParams {};
public VertexTransformOutput evaluate_vertex(VertexTransformInput input, MaterialParams p) {
	VertexTransformOutput o = default_vertex_transform(input);
	o.world_pos.x += 0.6;
	o.prev_world_pos.x += 0.6;
	return o;
}
public float4 evaluate_forward(ForwardInput input, MaterialParams p) {
	float3 n = input.normal_ws;
	float3 t = input.tangent_ws;
	float frame_ok = abs(dot(cross(n, t), input.binormal_ws));
	return float4(input.vertex_color.r, input.instance.instance_custom.w * frame_ok, input.vertex_color.b, 1.0);
}
""")
	p.material_overlay = overlay
	view.add_child(p)
	var img := await snapshot()
	check_trail_gradient(img, 0.6, "Pre-transparent forward overlay with vertex offset")
	var shifted := sample_world(img, Vector3(0.6, -0.25, 0))
	check(absf(shifted.g - 0.5) < 0.04, "Trail tail has head CUSTOM.w and orthonormal TBN: %s" % shifted)
	var center := sample_world(img, Vector3.ZERO)
	check(center.r > 0.9 and center.b < 0.03, "Material override replaces the surface color")
	# Mutate next_pass without changing the emitter, mesh, or first material RID.
	red.next_pass = make_unlit_mat(Color(0, 0, 1, 0.5), false, YutrelMaterial.ALPHA_MODE_BLEND)
	center = sample_world(await snapshot(3), Vector3.ZERO)
	check(absf(center.r - 0.5) < 0.06 and absf(center.b - 0.5) < 0.06, "Live transparent next_pass over override: %s" % center)
	red.next_pass = null
	p.material_overlay = null
	img = await snapshot(3)
	check(sample_world(img, Vector3(0.6, 0, 0)).v < 0.03 and sample_world(img, Vector3.ZERO).b < 0.03,
			"Removed overlay and next_pass leave no stale draw")
	red.next_pass = overlay
	check_trail_gradient(await snapshot(3), 0.6, "Forward next_pass after deferred override")
	p.queue_free()
	await process_frame


func test_trail_shadow_and_alpha_scissor() -> void:
	sun.show()
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.6, 0, 0.8))
	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(1.8, 1.2)
	wall.position.z = -0.7
	wall.material_override = make_lit_mat(Color.WHITE)
	view.add_child(wall)
	var p := make_trail(make_ribbon())
	var mask := make_unlit_mat(Color.BLACK, true, YutrelMaterial.ALPHA_MODE_MASK)
	mask.alpha_cutoff = 0.5
	var alpha := Image.create_empty(8, 8, false, Image.FORMAT_RGBA8)
	alpha.fill(Color.WHITE)
	alpha.fill_rect(Rect2i(0, 0, 8, 4), Color.TRANSPARENT)
	mask.set_shader_parameter("base_color_texture", ImageTexture.create_from_image(alpha))
	p.material_override = mask
	view.add_child(p)
	var shadow := Vector3(-0.525, -0.2, -0.7)
	var hole := Vector3(-0.525, 0.3, -0.7)
	var img := await snapshot(5)
	var lit := sample_world(img, hole).r
	check(lit > 0.3 and sample_world(img, shadow).r < lit * 0.35, "CSM follows the skinned alpha mask")
	check(sample_world(img, Vector3(0, -0.2, 0)).r < 0.03 and sample_world(img, Vector3(0, 0.3, 0)).r > 0.3,
			"Deferred alpha scissor clips the head and keeps the tail")
	p.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	check(sample_world(await snapshot(3), shadow).r > lit * 0.75, "Disabling trail shadows removes the masked shadow")
	p.material_override = make_particle_material("""// @domain(forward)
// @queue(opaque)
// @prepass(depth_test=less_equal, depth_write=true)
// @forward(depth_test=equal, depth_write=false, blend=opaque, cull=off)
// @cast_shadow(true)
import yutrel_forward;
public struct MaterialParams {};
public VertexTransformOutput evaluate_vertex(VertexTransformInput input, MaterialParams p) {
	VertexTransformOutput o = default_vertex_transform(input);
	o.world_pos.x += 0.35;
	o.prev_world_pos.x += 0.35;
	return o;
}
public float4 evaluate_forward(ForwardInput input, MaterialParams p) { return input.vertex_color; }
""")
	p.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	img = await snapshot(5)
	check_trail_gradient(img, 0.35, "Forward opaque")
	var shifted_shadow := hole + Vector3(0.35, 0, 0)
	check(sample_world(img, shifted_shadow).r < lit * 0.35, "Forward CSM follows trail vertex offset")
	var caster := (p.material_override as YutrelMaterial).shader
	caster.code = caster.code.replace("@cast_shadow(true)", "@cast_shadow(false)")
	img = await snapshot(4)
	check_trail_gradient(img, 0.35, "Changing cast_shadow preserves visible trails")
	check(sample_world(img, shifted_shadow).r > lit * 0.75, "Changing cast_shadow in place retires the forward shadow draw")
	wall.queue_free()
	p.queue_free()
	sun.hide()
	await process_frame


func test_trail_motion_vectors() -> void:
	var modes := [YutrelEnvironment.UPSCALER_MODE_FSR2]
	if YutrelEnvironment.is_dlss_available():
		modes.append(YutrelEnvironment.UPSCALER_MODE_DLSS)
	sky.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_NATIVE_AA
	var p := make_trail(make_ribbon(), 2)
	p.draw_order = GPUParticles3D.DRAW_ORDER_INDEX
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() { CUSTOM = vec4(0.0); TRANSFORM = mat4(1.0); }
void process() {
	CUSTOM.w += DELTA;
	float t = CUSTOM.w;
	TRANSFORM[3].xy = vec2(2.0 * t * t - 0.9 + float(INDEX) * 1.25, 1.5 * t - 0.5);
}
""")
	view.add_child(p)
	for mode: YutrelEnvironment.UpscalerMode in modes:
		sky.upscaler_mode = mode
		for forward: bool in [false, true]:
			p.material_override = null
			if forward:
				var mat := YutrelMaterial.new()
				mat.shader = fwd_opaque_shader
				p.material_override = mat
			p.position.x = 0.0
			# Exercise the active temporal upscaler first. Debug view bypasses
			# upscaling and enables native particle double buffering on its own.
			view.debug_draw = Viewport.DEBUG_DRAW_DISABLED
			p.restart()
			await snapshot(4)
			p.request_particles_process(0.0625)
			check_all_finite(await snapshot(2), "Temporal upscale with deformed trails")
			view.debug_draw = Viewport.DEBUG_DRAW_MOTION_VECTORS
			p.restart()
			await snapshot(4)
			# Distinct x velocities along one trail rule out head-only motion.
			const STEP := 0.0625
			p.request_particles_process(STEP)
			var moving := await snapshot(1)
			check_all_finite(moving, "Moving trail vertices")
			for age: float in [0.25, 0.5]:
				var now := Vector3(2.0 * age * age + 0.35, 1.5 * age - 0.5, 0.0)
				var prev := Vector3(2.0 * (age - STEP) * (age - STEP) + 0.35, 1.5 * (age - STEP) - 0.5, 0.0)
				var pixel := camera.unproject_position(now)
				var expected := camera.unproject_position(prev) - pixel
				var actual := measure_motion(moving, Vector2i(pixel))
				check(actual.distance_to(expected) < 1.5, "Trail vertex MV mode=%s forward=%s age=%s measured=%s expected=%s" % [mode, forward, age, actual, expected])
			p.position.x = 0.125
			var translated := await snapshot(1)
			var before := Vector3(-0.4, 0.25, 0)
			var current := camera.unproject_position(before + p.position)
			var mv := measure_motion(translated, Vector2i(current))
			check(mv.distance_to(camera.unproject_position(before) - current) < 1.5,
					"Frozen trail on moving emitter mode=%s forward=%s measured=%s" % [mode, forward, mv])
	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	p.queue_free()
	await process_frame


func heightfield_mesh(parent: Node, mesh: Mesh, x: float, y: float, mat: Material) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	mi.mesh = mesh
	mi.position = Vector3(x, y, 0.25)
	mi.material_override = mat
	mi.layers = 2
	mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	parent.add_child(mi)
	return mi


func check_heightfield(probes: GPUParticles3D, hit_rows: Array, label: String) -> void:
	# Let the collider capture the edit before advancing the frozen simulation.
	await snapshot(3)
	probes.request_particles_process(0.125)
	var img := await snapshot(3)
	check_all_finite(img, label)
	for col in 8:
		for row in 4:
			var pos := Vector3(-1.4 + 0.4 * col, -0.3 + 0.2 * row, 0.25)
			var c := sample_world(img, pos)
			var hit: bool = row < hit_rows[col]
			check((c.g > 0.9 and c.r < 0.05) if hit else (c.r > 0.9 and c.g < 0.05),
					"%s: collision at %s expected=%s measured=%s" % [label, pos, hit, c])


func test_collision_heightfield() -> void:
	# Layer 1 is the visible collision readout. Layer 2 contains only geometry
	# captured by the heightfield, all of it with shadow casting disabled.
	var old_mask := camera.cull_mask
	camera.cull_mask = 1
	var scene := Node3D.new()
	view.add_child(scene)
	var field := GPUParticlesCollisionHeightField3D.new()
	field.size = Vector3(3.6, 2.0, 1.5)
	field.heightfield_mask = 2
	field.resolution = GPUParticlesCollisionHeightField3D.RESOLUTION_256
	field.update_mode = GPUParticlesCollisionHeightField3D.UPDATE_MODE_ALWAYS
	scene.add_child(field)
	var probes := GPUParticles3D.new()
	configure_deterministic_emitter(probes, 32, false)
	probes.speed_scale = 0.0
	probes.preprocess = 0.0
	probes.fixed_fps = 32
	probes.collision_base_size = 0.01
	probes.draw_pass_1 = make_quad_mesh(0.055, 0.055)
	probes.material_override = make_unlit_mat(Color.WHITE, true)
	probes.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = mat4(1.0);
	TRANSFORM[3].xyz = vec3(-1.4 + 0.4 * float(INDEX % 8u), -0.3 + 0.2 * float(INDEX / 8u), 0.25);
}
void process() { COLOR = COLLIDED ? vec4(0.0, 1.0, 0.0, 1.0) : vec4(1.0, 0.0, 0.0, 1.0); }
""")
	scene.add_child(probes)

	var plane := PlaneMesh.new()
	plane.size = Vector2(0.34, 0.3)
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.mesh = plane
	mm.instance_count = 2
	mm.set_instance_transform(0, Transform3D(Basis.IDENTITY, Vector3(-1.4, -0.2, 0.25)))
	mm.set_instance_transform(1, Transform3D(Basis.IDENTITY, Vector3(-1.0, 0.2, 0.25)))
	var multi := MultiMeshInstance3D.new()
	multi.multimesh = mm
	multi.layers = 2
	multi.material_override = make_unlit_mat(Color.WHITE)
	multi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	scene.add_child(multi)

	var wide := PlaneMesh.new()
	wide.size = Vector2(0.72, 0.3)
	var mask := make_unlit_mat(Color.WHITE, false, YutrelMaterial.ALPHA_MODE_MASK)
	mask.alpha_cutoff = 0.5
	var alpha := Image.create_empty(8, 8, false, Image.FORMAT_RGBA8)
	alpha.fill(Color.WHITE)
	alpha.fill_rect(Rect2i(4, 0, 4, 8), Color.TRANSPARENT)
	mask.set_shader_parameter("base_color_texture", ImageTexture.create_from_image(alpha))
	var textured := heightfield_mesh(scene, wide, -0.4, 0.4, mask)

	var colored := ArrayMesh.new()
	var arr := wide.get_mesh_arrays()
	var colors := PackedColorArray()
	for v: Vector3 in arr[Mesh.ARRAY_VERTEX]:
		colors.append(Color.WHITE if v.x > 0 else Color.TRANSPARENT)
	arr[Mesh.ARRAY_COLOR] = colors
	colored.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr)
	var vmask := make_unlit_mat(Color.WHITE, true, YutrelMaterial.ALPHA_MODE_MASK)
	vmask.alpha_cutoff = 0.5
	var painted := heightfield_mesh(scene, colored, 0.4, 0.2, vmask)

	var skeleton := Skeleton3D.new()
	skeleton.add_bone("lift")
	skeleton.set_bone_rest(0, Transform3D.IDENTITY)
	scene.add_child(skeleton)
	var skinned := ArrayMesh.new()
	arr = plane.get_mesh_arrays()
	var bones := PackedInt32Array()
	var weights := PackedFloat32Array()
	for _i in 4:
		bones.append_array(PackedInt32Array([0, 0, 0, 0]))
		weights.append_array(PackedFloat32Array([1, 0, 0, 0]))
	arr[Mesh.ARRAY_BONES] = bones
	arr[Mesh.ARRAY_WEIGHTS] = weights
	skinned.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arr)
	var puppet := heightfield_mesh(skeleton, skinned, 1.0, 0.0, make_unlit_mat(Color.WHITE))
	puppet.skeleton = puppet.get_path_to(skeleton)
	skeleton.set_bone_pose_position(0, Vector3(0, 0.2, 0))

	var wpo := make_particle_material("""// @domain(deferred)
import yutrel_material;
public struct MaterialParams { public float lift = 0.4; };
public MaterialVertexOutput evaluate_vertex(MaterialVertexInput input, MaterialParams p) {
	MaterialVertexOutput o = default_material_vertex(input);
	o.world_pos.y += p.lift;
	o.prev_world_pos.y += p.lift;
	return o;
}
public StandardSurface evaluate_material(SurfaceInput input, MaterialParams p) { return default_standard(input); }
""")
	var lifted := heightfield_mesh(scene, plane, 1.4, 0, wpo)
	await check_heightfield(probes, [1, 3, 4, 0, 0, 3, 3, 4], "Reverse-Z MultiMesh, texture/vertex cutout, skin and WPO")
	multi.layers = 4
	textured.hide()
	painted.material_override = make_unlit_mat(Color.WHITE, false, YutrelMaterial.ALPHA_MODE_BLEND)
	skeleton.set_bone_pose_position(0, Vector3(0, -0.2, 0))
	wpo.set_shader_parameter("lift", 1.25)
	await check_heightfield(probes, [0, 0, 0, 0, 0, 0, 1, 0], "Layer, hidden, transparent, moving skin and above-top clipping")
	painted.material_override = make_particle_material("""// @domain(decal)
import yutrel_decal;
public struct MaterialParams {};
public DecalOutput evaluate_decal(DecalInput input, MaterialParams p) { return default_decal(input); }
""")
	puppet.hide()
	var forward := make_particle_material("""// @domain(forward)
// @queue(opaque)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=true, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;
public struct MaterialParams { public float lift = -0.2; };
public VertexTransformOutput evaluate_vertex(VertexTransformInput input, MaterialParams p) {
	VertexTransformOutput o = default_vertex_transform(input);
	o.world_pos.y += p.lift;
	o.prev_world_pos.y += p.lift;
	return o;
}
public float4 evaluate_forward(ForwardInput input, MaterialParams p) { return float4(1.0); }
""")
	lifted.material_override = forward
	await check_heightfield(probes, [0, 0, 0, 0, 0, 0, 0, 1], "Decal exclusion and forward WPO without shadows")
	forward.set_shader_parameter("lift", 1.25)
	await check_heightfield(probes, [0, 0, 0, 0, 0, 0, 0, 0], "Forward WPO beyond near plane is clipped")
	field.heightfield_mask = 4
	await check_heightfield(probes, [1, 3, 0, 0, 0, 0, 0, 0], "Changing heightfield_mask")
	field.heightfield_mask = 8
	await check_heightfield(probes, [0, 0, 0, 0, 0, 0, 0, 0], "Empty capture clears the previous heightfield")
	scene.queue_free()
	camera.cull_mask = old_mask
	await process_frame


func test_trail_simulation_and_churn() -> void:
	var scene := Node3D.new()
	view.add_child(scene)
	var slice := Image.create_empty(4, 4, false, Image.FORMAT_RGBA8)
	slice.fill(Color(1, 0.5, 0.5))
	var volume := ImageTexture3D.new()
	var slices: Array[Image] = [slice, slice, slice, slice]
	check(volume.create(Image.FORMAT_RGBA8, 4, 4, 4, false, slices) == OK, "Create particle field volume")
	var field := GPUParticlesAttractorVectorField3D.new()
	field.texture = volume
	var sdf := GPUParticlesCollisionSDF3D.new()
	sdf.texture = volume
	for item: Node3D in [field, sdf, GPUParticlesAttractorBox3D.new(), GPUParticlesAttractorSphere3D.new(),
			GPUParticlesCollisionBox3D.new(), GPUParticlesCollisionSphere3D.new()]:
		item.position = Vector3(0.2, 0, 0.1)
		scene.add_child(item)

	var child := GPUParticles3D.new()
	configure_deterministic_emitter(child, 4, false)
	child.emitting = false
	child.fixed_fps = 0
	child.preprocess = 0.0
	child.draw_pass_1 = make_quad_mesh(0.1, 0.1)
	child.material_override = make_unlit_mat(Color.WHITE, true)
	child.process_material = make_shader_process_mat("""
shader_type particles;
void start() {}
void process() {}
""")
	scene.add_child(child)
	var mesh := make_ribbon()
	var p := make_trail(mesh, 4)
	p.amount_ratio = 0.5
	p.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = mat4(1.0);
	TRANSFORM[3].xyz = vec3(float(INDEX) * 0.4 - 0.6, -0.5, 0.0);
	ACTIVE = float(INDEX) < AMOUNT_RATIO * 4.0;
}
void process() {
	TRANSFORM[3].y += 2.0 * DELTA;
	COLOR = vec4(COLLIDED ? 1.0 : 0.0, length(ATTRACTOR_FORCE) > 0.001 ? 1.0 : 0.0, 0.0, 1.0);
	if (INDEX == 0u) {
		mat4 spawn = mat4(1.0);
		spawn[3].x = 1.25;
		emit_subparticle(spawn, vec3(0.0), vec4(0.0, 0.0, 1.0, 1.0), vec4(0.0), FLAG_EMIT_POSITION | FLAG_EMIT_COLOR);
	}
}
""")
	scene.add_child(p)
	p.sub_emitter = p.get_path_to(child)
	await snapshot()
	p.restart()
	var img := await snapshot(5)
	var live := sample_world(img, Vector3(-0.2, 0, 0))
	check(live.r > 0.85 and live.g > 0.85, "Trails receive native collisions and attractor forces: %s" % live)
	check(sample_world(img, Vector3(0.2, 0, 0)).v < 0.03, "amount_ratio leaves inactive trail slots invisible")
	check(sample_world(img, Vector3(1.25, 0, 0)).b > 0.85, "Native sub-emitter receives particle position and color")
	p.sub_emitter = NodePath()
	p.amount_ratio = 1.0
	p.amount = 32
	mesh.sections = 15
	p.draw_pass_1 = mesh
	p.restart()
	view.size = SIZE + Vector2i(8, 4)
	img = await snapshot(4)
	check(sample_world(img, Vector3(0.2, 0, 0)).r > 0.85, "Changed sections, amount and viewport size rebuild trail draws")
	check_all_finite(img, "Reallocated trail slots")
	p.trail_enabled = false
	p.draw_pass_1 = make_quad_mesh(0.1, 0.1)
	p.material_override = make_unlit_mat(Color.WHITE)
	p.amount = 1
	p.restart()
	view.size = SIZE
	img = await snapshot(4)
	check(sample_world(img, Vector3(-0.6, 0.5, 0)).r > 0.85 and sample_world(img, Vector3(-0.6, 0, 0)).v < 0.03,
			"Disabling trails restores a single rigid head without stale geometry")
	p.trail_enabled = true
	p.draw_pass_1 = make_ribbon()
	p.restart()
	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(1.8, 1.2)
	wall.material_override = make_lit_mat(Color.WHITE)
	wall.position.z = -1.0
	scene.add_child(wall)
	sun.show()
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	for mode: YutrelEnvironment.GIMode in [YutrelEnvironment.GI_MODE_LUMEN, YutrelEnvironment.GI_MODE_DDGI, YutrelEnvironment.GI_MODE_PATH_TRACING, YutrelEnvironment.GI_MODE_OFF]:
		sky.gi_mode = mode
		check_all_finite(await snapshot(3), "Trail under GI mode %s and RT shadows" % mode)
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.hide()
	check(sample_world(await snapshot(4), Vector3(-0.6, 0, 0)).r > 0.85, "Restored trail after path tracer switch")
	scene.queue_free()
	await process_frame


func test_builtin_particle_preset() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.hide()

	# 1. Soft particle fade against opaque background wall.
	var wall := MeshInstance3D.new()
	wall.mesh = make_quad_mesh(1.5, 1.0)
	wall.material_override = make_unlit_mat(Color(0.0, 0.0, 0.0))
	wall.position.z = 0.0
	view.add_child(wall)

	var p_soft := GPUParticles3D.new()
	configure_deterministic_emitter(p_soft, 1, true)
	p_soft.position = Vector3(0.0, 0.0, 0.08) # 0.08m in front of wall
	p_soft.process_material = make_static_process_mat(Color(1.0, 0.5, 0.25, 1.0))
	var pmat := YutrelMaterial.new()
	pmat.shader_type = YutrelMaterial.SHADER_PARTICLE
	pmat.blend_mode = YutrelMaterial.BLEND_MODE_MIX
	pmat.set_shader_parameter("soft_fade_distance", 0.0)
	var pmesh := make_quad_mesh(0.35, 0.35)
	pmesh.surface_set_material(0, pmat)
	p_soft.draw_pass_1 = pmesh
	view.add_child(p_soft)

	var px_hard := sample_world(await snapshot(4), Vector3(0.0, 0.0, 0.08))
	pmat.set_shader_parameter("soft_fade_distance", 0.40) # 0.08 / 0.40 = 0.20 fade!
	var px_soft := sample_world(await snapshot(4), Vector3(0.0, 0.0, 0.08))
	check(px_hard.r > 0.85 and px_soft.r > 0.10 and px_soft.r < px_hard.r * 0.35,
			"Built-in SHADER_PARTICLE soft_fade_distance attenuates near wall (hard=%.3f soft=%.3f)" % [px_hard.r, px_soft.r])

	# 2. 2x1 Flipbook atlas via CUSTOM.z + BLEND_MODE_ADD / BLEND_MODE_PREMUL.
	wall.material_override = make_unlit_mat(Color(0.2, 0.2, 0.2))
	var atlas := Image.create_empty(8, 4, false, Image.FORMAT_RGBA8)
	for y in 4:
		for x in 8:
			atlas.set_pixel(x, y, Color(1, 0, 0, 1) if x < 4 else Color(0, 1, 0, 1))
	atlas.generate_mipmaps()
	var atlas_tex := ImageTexture.create_from_image(atlas)

	pmat.set_shader_parameter("soft_fade_distance", 0.0)
	pmat.set_shader_parameter("albedo_texture", atlas_tex)
	pmat.set_shader_parameter("flipbook_h_frames", 2)
	pmat.set_shader_parameter("flipbook_v_frames", 1)
	pmat.blend_mode = YutrelMaterial.BLEND_MODE_ADD

	p_soft.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = mat4(1.0);
	COLOR = vec4(1.0);
	CUSTOM = vec4(0.0, 0.0, 0.1, 0.0);
}
void process() {
	CUSTOM.z = 0.1;
}
""")
	p_soft.restart()
	var px_frame0 := sample_world(await snapshot(4), Vector3(0.0, 0.0, 0.08))

	p_soft.process_material = make_shader_process_mat("""
shader_type particles;
void start() {
	TRANSFORM = mat4(1.0);
	COLOR = vec4(1.0);
	CUSTOM = vec4(0.0, 0.0, 0.75, 0.0);
}
void process() {
	CUSTOM.z = 0.75;
}
""")
	p_soft.restart()
	var px_frame1 := sample_world(await snapshot(4), Vector3(0.0, 0.0, 0.08))
	check(px_frame0.r > 0.95 and px_frame0.g < 0.10 and px_frame1.g > 0.95 and px_frame1.r < 0.10,
			"Built-in SHADER_PARTICLE flipbook selects frame 0 (R) vs frame 1 (G) + BLEND_MODE_ADD: f0=%s f1=%s" % [px_frame0, px_frame1])

	pmat.blend_mode = YutrelMaterial.BLEND_MODE_PREMUL
	check_all_finite(await snapshot(3), "Built-in SHADER_PARTICLE BLEND_MODE_PREMUL")

	p_soft.queue_free()
	wall.queue_free()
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

	var p_preset := GPUParticles3D.new()
	configure_deterministic_emitter(p_preset, 2, true)
	p_preset.position = Vector3(0.0, 0.35, 0.0)
	p_preset.process_material = make_static_process_mat(Color(0.3, 0.95, 0.4, 0.8))
	var pm := YutrelMaterial.new()
	pm.shader_type = YutrelMaterial.SHADER_PARTICLE
	pm.blend_mode = YutrelMaterial.BLEND_MODE_ADD
	pm.set_shader_parameter("soft_fade_distance", 0.0)
	var m_preset := make_quad_mesh(0.22, 0.22)
	m_preset.surface_set_material(0, pm)
	p_preset.draw_pass_1 = m_preset
	view.add_child(p_preset)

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
	p_preset.queue_free()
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
	await test_trail_meshes_and_shared_world()
	await test_custom_trail_skin()
	await test_trail_birth_partial_joints_and_expiration()
	await test_trail_draw_order_and_forward_soft_depth()
	await test_trail_material_chains()
	await test_trail_shadow_and_alpha_scissor()
	await test_trail_motion_vectors()
	await test_collision_heightfield()
	await test_trail_simulation_and_churn()
	await test_builtin_particle_preset()
	await emit_deterministic_image_hash()

	if failures == 0:
		print("GPU_PARTICLES PASS")
	else:
		print("GPU_PARTICLES FAILURES=%d" % failures)
	quit(failures)
