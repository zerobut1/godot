extends SceneTree

const SIZE := Vector2i(162, 101)
const CENTER := Vector2i(81, 50)
var view: SubViewport
var camera: Camera3D
var sky: YutrelEnvironment
var sun: DirectionalLight3D
var failures := 0

var lit_shader: YutrelShader
var mul_shader: YutrelShader
var prepass_only_shader: YutrelShader
var outline_shader: YutrelShader
var depth_aux_shader: YutrelShader
var trans_shader: YutrelShader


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


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b)


func set_sun_dir(L: Vector3) -> void:
	var d := L.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func make_quad(w: float, h: float, pos: Vector3, mat: Material) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	var q := QuadMesh.new()
	q.size = Vector2(w, h)
	mi.mesh = q
	mi.position = pos
	mi.material_override = mat
	view.add_child(mi)
	return mi


func test_opaque_shadows_and_ibl() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.show()
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.707, 0.0, 0.707))

	var floor_mat := YutrelMaterial.new()
	floor_mat.set_shader_parameter("base_color", Color(1.0, 1.0, 1.0))
	floor_mat.set_shader_parameter("roughness", 1.0)
	floor_mat.set_shader_parameter("metallic", 0.0)

	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = lit_shader
	fwd_mat.set_shader_parameter("albedo", Vector3(0.8, 0.2, 0.1))
	fwd_mat.set_shader_parameter("unlit_mode", 0.0)
	fwd_mat.set_shader_parameter("ambient_scale", 0.0)

	var occ_mat := YutrelMaterial.new()
	occ_mat.set_shader_parameter("base_color", Color(0.5, 0.5, 0.5))
	occ_mat.set_shader_parameter("roughness", 1.0)

	var nocast_mat := YutrelMaterial.new()
	nocast_mat.shader = mul_shader
	nocast_mat.set_shader_parameter("tint", Vector3(1.0, 1.0, 1.0))

	var floor_mi := make_quad(2.4, 1.6, Vector3(0.0, 0.0, -0.6), floor_mat)
	var fwd_mi := make_quad(0.4, 0.4, Vector3(0.2, 0.0, 0.0), fwd_mat)
	var occ_mi := make_quad(0.4, 0.4, Vector3(0.7, 0.0, 0.5), occ_mat)

	const PX_FWD := Vector2i(98, 50)
	const PX_FLOOR_SHADOW := Vector2i(47, 50)
	const PX_FLOOR_LIT := Vector2i(81, 13)
	var expected_r := 0.8 * PI * 0.70710678

	for mode in [YutrelEnvironment.SHADOW_MODE_CSM, YutrelEnvironment.SHADOW_MODE_RAY_TRACED]:
		var mode_name := "CSM" if mode == YutrelEnvironment.SHADOW_MODE_CSM else "RT"
		sky.shadow_mode = mode

		# 1. Occluder hidden: fwd lit (no deferred double-lighting), casts shadow on floor.
		occ_mi.hide()
		var img_lit := await snapshot(5)
		var c_fwd := img_lit.get_pixelv(PX_FWD)
		var c_fsh := img_lit.get_pixelv(PX_FLOOR_SHADOW)
		var c_flit := img_lit.get_pixelv(PX_FLOOR_LIT)
		print("CUSTOM_FORWARD shadow_%s lit fwd=%s floor_shadow=%s floor_lit=%s" % [mode_name, c_fwd, c_fsh, c_flit])
		check(absf(c_fwd.r - expected_r) < 0.04 and absf(c_fwd.g - expected_r * 0.25) < 0.03,
				"%s: Custom Forward receives direct lighting without deferred double-lighting" % mode_name)
		check(c_flit.r > 0.15 and c_fsh.r < c_flit.r * 0.25,
				"%s: Custom Forward casts shadow onto deferred floor" % mode_name)

		# 2. Deferred occluder visible: casts shadow onto Custom Forward via main_light_shadow.
		occ_mi.material_override = occ_mat
		occ_mi.show()
		var img_occ := await snapshot(5)
		var c_fwd_occ := img_occ.get_pixelv(PX_FWD)
		print("CUSTOM_FORWARD shadow_%s occluded fwd=%s" % [mode_name, c_fwd_occ])
		check(c_fwd_occ.r < 0.08, "%s: Custom Forward receives shadow via main_light_shadow" % mode_name)

		# 3. cast_shadow=false material does NOT cast shadow in CSM or RT.
		occ_mi.material_override = nocast_mat
		var img_nocast := await snapshot(5)
		var c_fwd_nc := img_nocast.get_pixelv(PX_FWD)
		print("CUSTOM_FORWARD shadow_%s cast_shadow_false fwd=%s" % [mode_name, c_fwd_nc])
		check(absf(c_fwd_nc.r - expected_r) < 0.04, "%s: @cast_shadow(false) casts no shadow" % mode_name)

	# 4. IBL ambient SH helper.
	occ_mi.hide()
	sun.hide()
	sky.sky_color = Color(0.2, 0.5, 1.0)
	sky.sky_intensity = 1.0
	fwd_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	fwd_mat.set_shader_parameter("ambient_scale", 1.0)
	var img_ibl := await snapshot(4)
	var c_ibl := img_ibl.get_pixelv(PX_FWD)
	print("CUSTOM_FORWARD ibl_sh fwd=%s" % [c_ibl])
	check(c_ibl.b > 0.5 and c_ibl.b > c_ibl.r * 2.5, "yutrel_evaluate_ambient_sh samples sky SH")

	floor_mi.queue_free()
	fwd_mi.queue_free()
	occ_mi.queue_free()
	await process_frame


func test_stencil_overrides_and_multiply() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	var face_mat := YutrelMaterial.new()
	face_mat.shader = lit_shader
	face_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	face_mat.set_shader_parameter("unlit_mode", 1.0)

	var eye_mat := YutrelMaterial.new()
	eye_mat.shader = lit_shader
	eye_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	eye_mat.set_shader_parameter("unlit_mode", 1.0)
	eye_mat.stencil_ref_override = 52

	var overlay_mat := YutrelMaterial.new()
	overlay_mat.shader = mul_shader
	overlay_mat.set_shader_parameter("tint", Vector3(0.25, 0.25, 0.25))
	overlay_mat.render_priority = 10

	var face_mi := make_quad(1.2, 0.8, Vector3(0.0, 0.0, 0.0), face_mat)
	var eye_mi := make_quad(0.4, 0.4, Vector3(-0.3, 0.0, 0.05), eye_mat)
	var overlay_mi := make_quad(1.6, 1.0, Vector3(0.0, 0.0, 0.1), overlay_mat)

	const PX_EYE := Vector2i(56, 50)
	const PX_FACE := Vector2i(106, 50)
	const PX_BG := Vector2i(8, 50)

	var img := await snapshot(4)
	var c_eye := img.get_pixelv(PX_EYE)
	var c_face := img.get_pixelv(PX_FACE)
	var c_bg := img.get_pixelv(PX_BG)
	print("CUSTOM_FORWARD stencil face=%s eye=%s bg=%s" % [c_face, c_eye, c_bg])
	check(absf(c_face.r - 0.25) < 0.02, "Stencil=36 passes (ref=4, mask=20) and multiplies to 0.25")
	check(absf(c_eye.r - 1.0) < 0.02, "stencil_ref_override=52 rejects (ref=4, mask=20) and stays 1.0")
	check(c_bg.r < 0.02, "Background stencil=0 rejects multiply overlay")

	# Test prepass-only shader (color_write=false, forward(enabled=false), stencil_ref=64)
	# Placed over right half of Face (priority=5 so it runs after Face prepass): overwrites stencil to 64 -> rejects overlay!
	var pp_mat := YutrelMaterial.new()
	pp_mat.shader = prepass_only_shader
	pp_mat.render_priority = 5
	var pp_mi := make_quad(0.3, 0.3, Vector3(0.3, 0.0, 0.06), pp_mat)
	var img_pp := await snapshot(4)
	var c_face_pp := img_pp.get_pixelv(PX_FACE)
	print("CUSTOM_FORWARD prepass_only_stencil face=%s" % [c_face_pp])
	check(absf(c_face_pp.r - 1.0) < 0.02, "Prepass-only shader writes stencil=64 without modifying color or depth")
	pp_mi.queue_free()

	# Test cull_mode_override on Face quad.
	eye_mi.hide()
	overlay_mi.hide()
	face_mat.cull_mode_override = YutrelMaterial.CULL_OVERRIDE_FRONT
	var c_cull_front := (await snapshot(3)).get_pixelv(CENTER)
	face_mat.cull_mode_override = YutrelMaterial.CULL_OVERRIDE_BACK
	var c_cull_back := (await snapshot(3)).get_pixelv(CENTER)
	face_mi.rotation.y = PI
	var c_rot_back := (await snapshot(3)).get_pixelv(CENTER)
	face_mat.cull_mode_override = YutrelMaterial.CULL_OVERRIDE_DISABLED
	var c_rot_off := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD cull front=%s back=%s rot_back=%s rot_off=%s" % [c_cull_front, c_cull_back, c_rot_back, c_rot_off])
	check(c_cull_front.r < 0.02 and c_cull_back.r > 0.95, "cull_mode_override FRONT culls front face, BACK keeps it")
	check(c_rot_back.r < 0.02 and c_rot_off.r > 0.95, "cull_mode_override DISABLED renders back face")

	face_mi.queue_free()
	eye_mi.queue_free()
	overlay_mi.queue_free()
	await process_frame


func test_vertex_extrusion_and_next_pass() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	var base_mat := YutrelMaterial.new()
	base_mat.shader = lit_shader
	base_mat.set_shader_parameter("albedo", Vector3(0.1, 0.2, 0.9))
	base_mat.set_shader_parameter("unlit_mode", 1.0)

	var outline_mat := YutrelMaterial.new()
	outline_mat.shader = outline_shader
	outline_mat.set_shader_parameter("outline_color", Vector3(0.1, 0.9, 0.2))
	outline_mat.set_shader_parameter("extrude_scale", 1.6)
	outline_mat.set_shader_parameter("z_offset", 0.05)
	base_mat.next_pass = outline_mat

	var mi := make_quad(0.4, 0.4, Vector3(0.0, 0.0, 0.0), base_mat)
	var img := await snapshot(4)
	var c_center := img.get_pixelv(CENTER)
	var c_border := img.get_pixelv(Vector2i(103, 50))
	var c_out := img.get_pixelv(Vector2i(130, 50))
	print("CUSTOM_FORWARD next_pass_vertex center=%s border=%s out=%s" % [c_center, c_border, c_out])
	check(c_center.b > 0.85 and c_center.g < 0.25, "Base pass renders blue inside quad")
	check(c_border.g > 0.85 and c_border.b < 0.25, "next_pass with evaluate_vertex extrudes green border")
	check(c_out.r < 0.02 and c_out.g < 0.02 and c_out.b < 0.02, "Pixels outside extruded quad stay empty")

	mi.queue_free()
	await process_frame


func test_depth_copy_and_prepass_aux() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	var aux_mat := YutrelMaterial.new()
	aux_mat.shader = depth_aux_shader
	aux_mat.set_shader_parameter("aux_values", Vector3(0.333333, 0.666667, 0.25))

	var mi := make_quad(0.5, 0.5, Vector3(0.0, 0.0, 0.0), aux_mat)
	var img := await snapshot(4)
	var c := img.get_pixelv(CENTER)
	print("CUSTOM_FORWARD depth_aux center=%s" % [c])
	check(absf(c.r - 0.333333) < 0.015 and absf(c.g - 0.666667) < 0.015,
			"yutrel_load_prepass_aux preserves linear values on gbuffer_d without sRGB distortion")
	check(c.b > 0.95, "yutrel_load_scene_depth distinguishes foreground mesh depth from background depth")

	mi.queue_free()
	await process_frame


func test_transparent_queue_and_lumen() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.hide()

	var back_mat := YutrelMaterial.new()
	back_mat.shader = lit_shader
	back_mat.set_shader_parameter("albedo", Vector3(1.0, 0.0, 0.0))
	back_mat.set_shader_parameter("unlit_mode", 1.0)

	var front_mat := YutrelMaterial.new()
	front_mat.shader = trans_shader
	front_mat.set_shader_parameter("color", Vector3(0.0, 1.0, 0.0))
	front_mat.set_shader_parameter("alpha", 0.5)

	var back_mi := make_quad(0.6, 0.6, Vector3(0.0, 0.0, 0.0), back_mat)
	var front_mi := make_quad(0.4, 0.4, Vector3(0.0, 0.0, 0.2), front_mat)
	var img := await snapshot(4)
	var c := img.get_pixelv(CENTER)
	print("CUSTOM_FORWARD transparent center=%s" % [c])
	check(absf(c.r - 0.5) < 0.02 and absf(c.g - 0.5) < 0.02 and c.b < 0.02,
			"@queue(transparent) alpha-blends green(0.5) over opaque red to (0.5, 0.5, 0.0)")

	# Coexistence with Lumen GI + FrameHistory capture.
	sky.sky_color = Color(0.2, 0.3, 0.4)
	sky.sky_intensity = 0.5
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var floor_mat := YutrelMaterial.new()
	floor_mat.set_shader_parameter("base_color", Color(0.8, 0.8, 0.8))
	floor_mat.set_shader_parameter("roughness", 0.1)
	floor_mat.set_shader_parameter("metallic", 0.0)
	var floor_mi := make_quad(2.0, 1.4, Vector3(0.0, 0.0, -0.5), floor_mat)
	var img_lumen := await snapshot(8)
	var cl := img_lumen.get_pixelv(CENTER)
	var cf := img_lumen.get_pixelv(Vector2i(15, 50))
	print("CUSTOM_FORWARD lumen center=%s floor=%s" % [cl, cf])
	check(is_finite_color(cl) and is_finite_color(cf), "Custom Forward + Transparent + Lumen GI produces finite colors")

	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	floor_mi.queue_free()
	back_mi.queue_free()
	front_mi.queue_free()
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

	camera = Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 1.2
	camera.near = 0.05
	camera.far = 10.0
	camera.position.z = 2.0
	view.add_child(camera)
	camera.make_current()

	sky = YutrelEnvironment.new()
	sky.tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.debanding_enabled = false
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sky.shadow_resolution = 1024
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	view.add_child(sky)

	sun = DirectionalLight3D.new()
	sun.directional_shadow_mode = DirectionalLight3D.SHADOW_ORTHOGONAL
	sun.directional_shadow_max_distance = 10.0
	sun.directional_shadow_pancake_size = 0.0
	sun.shadow_normal_bias = 0.2
	sun.shadow_blur = 0.0
	view.add_child(sun)

	lit_shader = load("res://fwd_lit.slang")
	mul_shader = load("res://fwd_mul_overlay.slang")
	prepass_only_shader = load("res://fwd_prepass_only.slang")
	outline_shader = load("res://fwd_outline.slang")
	depth_aux_shader = load("res://fwd_depth_aux.slang")
	trans_shader = load("res://fwd_transparent.slang")
	check(lit_shader != null and lit_shader.get_last_error().is_empty(), "Compile fwd_lit.slang")
	check(mul_shader != null and mul_shader.get_last_error().is_empty(), "Compile fwd_mul_overlay.slang")
	check(prepass_only_shader != null and prepass_only_shader.get_last_error().is_empty(), "Compile fwd_prepass_only.slang")
	check(outline_shader != null and outline_shader.get_last_error().is_empty(), "Compile fwd_outline.slang")
	check(depth_aux_shader != null and depth_aux_shader.get_last_error().is_empty(), "Compile fwd_depth_aux.slang")
	check(trans_shader != null and trans_shader.get_last_error().is_empty(), "Compile fwd_transparent.slang")

	await test_opaque_shadows_and_ibl()
	await test_stencil_overrides_and_multiply()
	await test_vertex_extrusion_and_next_pass()
	await test_depth_copy_and_prepass_aux()
	await test_transparent_queue_and_lumen()

	print("CUSTOM_FORWARD RUNTIME PASS" if failures == 0 else "CUSTOM_FORWARD RUNTIME FAIL")
	quit(failures)
