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
var gbuffer_tex3d_shader: YutrelShader
var def_tex3d_shader: YutrelShader
var local_rt_shader: YutrelShader
var indirect_gbuffer_shader: YutrelShader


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

	# Test unified Option B cull_mode (Auto / Front / Back / Disabled) + raster/shadow parity.
	eye_mi.hide()
	overlay_mi.hide()
	check(face_mat.cull_mode == YutrelMaterial.CULL_MODE_AUTO, "Default cull_mode is CULL_MODE_AUTO")
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_FRONT
	var c_cull_front := (await snapshot(3)).get_pixelv(CENTER)
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_BACK
	var c_cull_back := (await snapshot(3)).get_pixelv(CENTER)
	face_mi.rotation.y = PI
	var c_rot_back := (await snapshot(3)).get_pixelv(CENTER)
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	var c_rot_off := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD cull front=%s back=%s rot_back=%s rot_off=%s" % [c_cull_front, c_cull_back, c_rot_back, c_rot_off])
	check(c_cull_front.r < 0.02 and c_cull_back.r > 0.95, "cull_mode FRONT culls front face, BACK keeps it")
	check(c_rot_back.r < 0.02 and c_rot_off.r > 0.95, "cull_mode DISABLED renders back face")

	# Verify raster + CSM & HWRT shadow parity when rotated PI (back-facing toward sun & camera).
	var recv_mat := YutrelMaterial.new()
	recv_mat.set_shader_parameter("base_color", Color.WHITE)
	recv_mat.set_shader_parameter("roughness", 1.0)
	var recv_mi := make_quad(2.4, 1.6, Vector3(0.0, 0.0, -0.6), recv_mat)
	var caster_mi := make_quad(0.4, 0.4, Vector3(0.2, 0.0, 0.0), face_mat)
	caster_mi.rotation.y = PI
	face_mi.hide()
	sun.show()
	sun.light_energy = 1.0
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.707, 0.0, 0.707))
	var shadow_px := Vector2i(47, 50)

	# 1. CSM shadow parity: back-facing caster culled under CULL_MODE_BACK, casts shadow under CULL_MODE_DISABLED.
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_BACK
	var csm_lit_px := (await snapshot(4)).get_pixelv(shadow_px)
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	var csm_occ_px := (await snapshot(4)).get_pixelv(shadow_px)
	print("CUSTOM_FORWARD csm_shadow_cull_parity back=%s disabled=%s" % [csm_lit_px, csm_occ_px])
	check(csm_lit_px.r > 0.15 and csm_occ_px.r < 0.03, "cull_mode syncs forward CSM shadow flags")

	# 2. HWRT shadow parity: outgoing ray (+L) hits caster's -Z front face -> culled under CULL_MODE_FRONT, casts shadow under CULL_MODE_DISABLED.
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_FRONT
	var rt_lit_px := (await snapshot(4)).get_pixelv(shadow_px)
	face_mat.cull_mode = YutrelMaterial.CULL_MODE_DISABLED
	var rt_occ_px := (await snapshot(4)).get_pixelv(shadow_px)
	print("CUSTOM_FORWARD rt_shadow_cull_parity front=%s disabled=%s" % [rt_lit_px, rt_occ_px])
	check(rt_lit_px.r > 0.15 and rt_occ_px.r < 0.03, "cull_mode syncs forward HWRT shadow flags")

	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.hide()
	caster_mi.queue_free()
	recv_mi.queue_free()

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


func make_test_volume_3d() -> ImageTexture3D:
	var colors := [
		Color(1.0, 0.0, 0.0, 1.0),
		Color(0.0, 1.0, 0.0, 1.0),
		Color(0.0, 0.0, 1.0, 1.0),
		Color(1.0, 1.0, 0.0, 1.0),
	]
	var slices: Array[Image] = []
	for col in colors:
		var img := Image.create(4, 4, false, Image.FORMAT_RGBA8)
		img.fill(col)
		slices.append(img)
	var tex := ImageTexture3D.new()
	var err := tex.create(Image.FORMAT_RGBA8, 4, 4, 4, false, slices)
	check(err == OK, "Create 4x4x4 ImageTexture3D")
	return tex


func test_gbuffer_read_and_tex3d() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.show()
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	sun.shadow_enabled = true
	sky.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	# Opaque deferred background quad with known linear albedo, normal (+Z), roughness, metallic, specular.
	var bg_mat := YutrelMaterial.new()
	bg_mat.set_shader_parameter("base_color", Color(0.25, 0.5, 0.75).linear_to_srgb())
	bg_mat.set_shader_parameter("roughness", 0.35)
	bg_mat.set_shader_parameter("metallic", 0.65)
	bg_mat.set_shader_parameter("specular", 0.8)
	var bg_mi := make_quad(1.0, 1.0, Vector3(0.0, 0.0, -0.5), bg_mat)

	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = gbuffer_tex3d_shader
	fwd_mat.set_shader_parameter("mode", 0)
	var fwd_mi := make_quad(0.6, 0.6, Vector3(0.0, 0.0, 0.0), fwd_mat)

	# 1. Read gbuffer_a (base_color) from @queue(pre_transparent).
	var c_albedo := (await snapshot(4)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD gbuffer_albedo=%s" % [c_albedo])
	check(absf(c_albedo.r - 0.25) < 0.02 and absf(c_albedo.g - 0.5) < 0.02 and absf(c_albedo.b - 0.75) < 0.02,
			"Forward pass reads opaque gbuffer_a linear base_color accurately")

	# 2. Read gbuffer_b (normal_ws = +Z -> encoded (0.5, 0.5, 1.0)).
	fwd_mat.set_shader_parameter("mode", 1)
	var c_norm := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD gbuffer_normal=%s" % [c_norm])
	check(absf(c_norm.r - 0.5) < 0.02 and absf(c_norm.g - 0.5) < 0.02 and c_norm.b > 0.98,
			"Forward pass reads opaque gbuffer_b world normal accurately")

	# 3. Read gbuffer_c (roughness, metallic, specular).
	fwd_mat.set_shader_parameter("mode", 2)
	var c_pbr := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD gbuffer_pbr=%s" % [c_pbr])
	check(absf(c_pbr.r - 0.35) < 0.02 and absf(c_pbr.g - 0.65) < 0.02 and absf(c_pbr.b - 0.8) < 0.02,
			"Forward pass reads opaque gbuffer_c roughness/metallic/specular accurately")

	# 4. Read shadow mask behind forward surface (lit vs shadowed).
	fwd_mat.set_shader_parameter("mode", 3)
	var c_sh_lit := (await snapshot(3)).get_pixelv(CENTER)
	var occ_mat := YutrelMaterial.new()
	occ_mat.set_shader_parameter("base_color", Color(0.5, 0.5, 0.5))
	var occ_mi := make_quad(0.4, 0.4, Vector3(0.0, 0.0, 0.5), occ_mat)
	# Move camera-side occluder above light path? Wait: sun is at +Z, occ at z=0.5 blocks bg at z=-0.5.
	# Place fwd at z=0.8 so fwd is in front of occ? Better: move occ off-axis with angled sun so occ does NOT cover CENTER!
	occ_mi.position = Vector3(0.5, 0.0, 0.0)
	set_sun_dir(Vector3(0.707, 0.0, 0.707))
	var c_sh_occ := (await snapshot(4)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD gbuffer_shadow lit=%s occ=%s" % [c_sh_lit, c_sh_occ])
	check(c_sh_lit.r > 0.95 and c_sh_occ.r < 0.1, "Forward pass reads opaque primary_shadow_mask accurately")
	occ_mi.queue_free()

	# 5. Bindless Tex3D in Forward pass: unbound fallback -> white; bound ImageTexture3D -> distinct slices + GetDimensions.
	sun.hide()
	fwd_mat.set_shader_parameter("mode", 4)
	var c_unbound := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD tex3d_unbound=%s" % [c_unbound])
	check(c_unbound.r > 0.98 and c_unbound.g > 0.98 and c_unbound.b > 0.98,
			"Unbound Tex3D falls back to white 1x1x1 3D texture")

	var vol_tex := make_test_volume_3d()
	fwd_mat.set_shader_parameter("volume_tex", vol_tex)
	fwd_mat.set_shader_parameter("slice_z", 0.125) # slice 0 = red
	var c_s0 := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("slice_z", 0.375) # slice 1 = green
	var c_s1 := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("slice_z", 0.625) # slice 2 = blue
	var c_s2 := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 5) # is_bound, depth/16, slice 3 red (1.0)
	fwd_mat.set_shader_parameter("slice_z", 0.875) # slice 3 = yellow (r=1, g=1, b=0)
	var c_meta := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD tex3d_fwd s0=%s s1=%s s2=%s meta=%s" % [c_s0, c_s1, c_s2, c_meta])
	check(c_s0.r > 0.95 and c_s0.g < 0.05 and c_s0.b < 0.05, "Forward Tex3D slice 0 samples red")
	check(c_s1.g > 0.95 and c_s1.r < 0.05 and c_s1.b < 0.05, "Forward Tex3D slice 1 samples green")
	check(c_s2.b > 0.95 and c_s2.r < 0.05 and c_s2.g < 0.05, "Forward Tex3D slice 2 samples blue")
	check(c_meta.r > 0.95 and absf(c_meta.g - 0.25) < 0.02 and c_meta.b > 0.95,
			"Forward Tex3D reports is_bound=true and GetDimensions depth=4")

	# 6. Bindless Tex3D in Deferred custom shader (YutrelGpuScene + BasePass).
	fwd_mi.hide()
	var def_mat := YutrelMaterial.new()
	def_mat.shader = def_tex3d_shader
	def_mat.set_shader_parameter("volume_tex", vol_tex)
	def_mat.set_shader_parameter("slice_z", 0.875) # slice 3 = yellow (1, 1, 0)
	bg_mi.material_override = def_mat
	var c_def := (await snapshot(4)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD tex3d_deferred s3=%s" % [c_def])
	check(c_def.r > 0.95 and c_def.g > 0.95 and c_def.b < 0.05,
			"Deferred custom shader samples bindless Tex3D slice 3 accurately")

	fwd_mi.queue_free()
	bg_mi.queue_free()
	await process_frame


func test_clustered_local_lights() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sun.hide()

	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = local_rt_shader
	fwd_mat.set_shader_parameter("albedo", Vector3(1.0, 1.0, 1.0))
	fwd_mat.set_shader_parameter("mode", 0)
	var fwd_mi := make_quad(0.8, 0.8, Vector3(0.0, 0.0, 0.0), fwd_mat)

	# 1. Zero local lights: cluster_list returns empty cleanly (no garbage or Vulkan error).
	var c_zero := (await snapshot(4)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD local_zero=%s" % [c_zero])
	check(c_zero.r < 0.01 and c_zero.g < 0.01 and c_zero.b < 0.01, "Forward clustered local lights produce black when 0 lights exist")

	# 2. OmniLight3D illuminates forward opaque quad (no deferred double-lighting).
	var omni := OmniLight3D.new()
	omni.position = Vector3(0.0, 0.0, 0.5)
	omni.light_color = Color(1.0, 0.25, 0.1)
	omni.light_energy = 2.0
	omni.omni_range = 3.0
	omni.omni_attenuation = 1.0
	omni.shadow_enabled = true
	view.add_child(omni)

	var c_omni := (await snapshot(5)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 1)
	var c_meta := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 0)
	print("CUSTOM_FORWARD local_omni=%s meta=%s" % [c_omni, c_meta])
	check(c_omni.r > 0.5 and c_omni.r > c_omni.g * 3.0, "Forward quad receives OmniLight3D via clustered local lights")
	check(absf(c_meta.r - 0.125) < 0.02 and absf(c_meta.g - 0.125) < 0.02 and c_meta.b > 0.9,
			"Forward local light range reports count=1 and has_shadowed=true")

	# 3. Deferred occluder between omni and forward quad blocks light via yutrel_rt_trace_shadow.
	var occ_mat := YutrelMaterial.new()
	occ_mat.set_shader_parameter("base_color", Color(0.5, 0.5, 0.5))
	var occ_mi := make_quad(0.25, 0.25, Vector3(0.25, 0.0, 0.25), occ_mat)
	# Move omni off-axis so the ray from CENTER(0,0,0) to omni(0.5,0,0.5) hits occ_mi dead center at (0.25,0,0.25) without occ covering CENTER.
	omni.position = Vector3(0.5, 0.0, 0.5)
	var c_shadowed := (await snapshot(5)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD local_omni_shadowed=%s" % [c_shadowed])
	check(c_shadowed.r < 0.05, "Forward local light RT shadow blocks occluded OmniLight3D")

	# 3b. Verify Forward RT reflection & shadow subgroup rates (FULL / HALF / QUARTER) produce matching lit & reflected radiance.
	var refl_mat := YutrelMaterial.new()
	refl_mat.set_shader_parameter("base_color", Color(0.0, 0.0, 0.0))
	refl_mat.set_shader_parameter("emissive_color", Color(0.1, 2.0, 0.1))
	refl_mat.set_shader_parameter("emissive_strength", 2.0)
	var refl_mi := make_quad(6.0, 6.0, Vector3(0.0, 0.0, 3.0), refl_mat)
	refl_mi.rotation.y = PI # Face -Z toward fwd_mi (+Z ray hits front face behind camera)
	fwd_mat.set_shader_parameter("mode", 2)
	for rate in [
		YutrelEnvironment.FORWARD_RT_REFLECTION_RATE_FULL,
		YutrelEnvironment.FORWARD_RT_REFLECTION_RATE_HALF,
		YutrelEnvironment.FORWARD_RT_REFLECTION_RATE_QUARTER,
	]:
		sky.forward_rt_reflection_rate = rate
		var c_refl := (await snapshot(3)).get_pixelv(CENTER)
		print("CUSTOM_FORWARD rt_refl rate=%d color=%s" % [rate, c_refl])
		check(is_finite_color(c_refl) and c_refl.g > 0.5 and c_refl.g > c_refl.r * 2.0,
				"Forward RT reflection rate=%d reflects emissive quad cleanly" % rate)
	# The reflected quad is behind the camera. Its hit lighting must work without a screen sample.
	refl_mat.set_shader_parameter("emissive_strength", 0.0)
	refl_mat.set_shader_parameter("base_color", Color.WHITE)
	omni.hide()
	sky.sky_color = Color.WHITE
	sky.sky_intensity = 1.0
	var furnace := (await snapshot(5)).get_pixelv(CENTER)
	check(absf(furnace.r - 1.0) < 0.02, "Forward RT off-screen white furnace preserves energy: %s" % furnace)
	sky.sky_intensity = 0.0
	omni.position = Vector3(0.0, 0.0, 1.5)
	omni.show()
	var local_hit := (await snapshot(5)).get_pixelv(CENTER)
	check(local_hit.r > 0.05 and local_hit.r > 3.0 * local_hit.g, "Forward RT off-screen hit receives the red omni: %s" % local_hit)
	omni.position = Vector3(0.5, 0.0, 0.5)
	sky.forward_rt_reflection_rate = YutrelEnvironment.FORWARD_RT_REFLECTION_RATE_QUARTER
	fwd_mat.set_shader_parameter("mode", 0)
	var c_shadowed_q := (await snapshot(3)).get_pixelv(CENTER)
	check(c_shadowed_q.r < 0.05, "Forward local light RT shadow at QUARTER rate blocks occluded OmniLight3D")
	sky.forward_rt_reflection_rate = YutrelEnvironment.FORWARD_RT_REFLECTION_RATE_AUTO
	refl_mi.queue_free()
	occ_mi.queue_free()

	# 4. SpotLight3D cone inside vs outside.
	omni.hide()
	var spot := SpotLight3D.new()
	spot.position = Vector3(0.0, 0.0, 0.6)
	spot.light_color = Color(0.1, 0.4, 1.0)
	spot.light_energy = 3.0
	spot.spot_range = 3.0
	spot.spot_angle = 20.0
	spot.spot_attenuation = 1.0
	spot.shadow_enabled = false
	view.add_child(spot)
	spot.look_at_from_position(Vector3(0.0, 0.0, 0.6), Vector3(0.0, 0.0, 0.0), Vector3.UP)
	var c_spot_in := (await snapshot(4)).get_pixelv(CENTER)
	spot.look_at_from_position(Vector3(0.0, 0.0, 0.6), Vector3(1.5, 0.0, 0.0), Vector3.UP)
	var c_spot_out := (await snapshot(4)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD local_spot in=%s out=%s" % [c_spot_in, c_spot_out])
	check(c_spot_in.b > 0.5 and c_spot_in.b > c_spot_in.r * 5.0, "Forward quad receives SpotLight3D inside cone")
	check(c_spot_out.b < 0.02, "Forward quad receives zero radiance outside SpotLight3D cone")

	spot.queue_free()
	omni.queue_free()
	fwd_mi.queue_free()
	await process_frame


func test_prepass_gbuffer_and_indirect() -> void:
	sky.sky_intensity = 0.0
	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sun.hide()

	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = indirect_gbuffer_shader
	fwd_mat.set_shader_parameter("prepass_base_color", Vector3(0.25, 0.5, 0.75))
	fwd_mat.set_shader_parameter("prepass_roughness", 0.15)
	fwd_mat.set_shader_parameter("prepass_metallic", 0.65)
	fwd_mat.set_shader_parameter("prepass_specular", 0.8)
	fwd_mat.set_shader_parameter("prepass_ao", 0.7)
	fwd_mat.set_shader_parameter("receive_indirect", 1.0)
	fwd_mat.set_shader_parameter("sample_roughness", 0.05)
	fwd_mat.set_shader_parameter("mode", 4)
	var fwd_mi := make_quad(0.8, 0.8, Vector3(0.0, 0.0, 0.0), fwd_mat)

	# 1. Verify extended ForwardPrepassOutput writes base_color, roughness, metallic, specular, material_ao, SHADING_FORWARD_LIT=8.
	var c_self := (await snapshot(4)).get_pixelv(CENTER)
	var overlay_mat := YutrelMaterial.new()
	overlay_mat.shader = gbuffer_tex3d_shader
	overlay_mat.set_shader_parameter("mode", 0)
	var overlay_mi := make_quad(0.6, 0.6, Vector3(0.0, 0.0, 0.1), overlay_mat)
	var c_gb_albedo := (await snapshot(3)).get_pixelv(CENTER)
	overlay_mat.set_shader_parameter("mode", 2)
	var c_gb_pbr := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD prepass_gbuffer self=%s albedo=%s pbr=%s" % [c_self, c_gb_albedo, c_gb_pbr])
	check(absf(c_self.r - 0.7) < 0.02 and absf(c_self.g - 0.5) < 0.02 and absf(c_self.b - 0.15) < 0.02,
			"ForwardPrepassOutput writes material_ao=0.7, SHADING_FORWARD_LIT=8, roughness=0.15")
	check(absf(c_gb_albedo.r - 0.25) < 0.02 and absf(c_gb_albedo.g - 0.5) < 0.02 and absf(c_gb_albedo.b - 0.75) < 0.02,
			"ForwardPrepassOutput encodes base_color into gbuffer_a")
	check(absf(c_gb_pbr.r - 0.15) < 0.02 and absf(c_gb_pbr.g - 0.65) < 0.02 and absf(c_gb_pbr.b - 0.8) < 0.02,
			"ForwardPrepassOutput encodes roughness/metallic/specular into gbuffer_c")

	# Verify receive_indirect=false writes SHADING_UNLIT=0.
	overlay_mi.hide()
	fwd_mat.set_shader_parameter("receive_indirect", 0.0)
	var c_unlit_sm := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD prepass_unlit_sm=%s" % [c_unlit_sm])
	check(c_unlit_sm.g < 0.01, "ForwardPrepassOutput receive_indirect=false writes SHADING_UNLIT=0")
	fwd_mat.set_shader_parameter("receive_indirect", 1.0)
	overlay_mi.queue_free()

	# 2. Sparse descriptor set check (Set 0 + Set 1 + Set 3 without Set 2) & Sky SH fallback when GI_MODE_OFF.
	sky.sky_color = Color(0.15, 0.35, 0.9)
	sky.sky_intensity = 1.0
	fwd_mat.set_shader_parameter("mode", 3)
	var c_flags_off := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 0)
	var c_diff_sh := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 1)
	var c_spec_sky := (await snapshot(3)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 2)
	var c_ao_off := (await snapshot(3)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD indirect_off flags=%s diff=%s spec=%s ao=%s" % [c_flags_off, c_diff_sh, c_spec_sky, c_ao_off])
	check(c_flags_off.r < 0.1 and c_flags_off.g < 0.1, "GI_MODE_OFF reports no screen-space Lumen/RT indirect")
	check(c_diff_sh.b > 0.5 and c_diff_sh.b > c_diff_sh.r * 3.0, "yutrel_sample_indirect_diffuse falls back to Sky SH")
	check(c_spec_sky.b > 0.5 and c_spec_sky.b > c_spec_sky.r * 3.0, "yutrel_sample_indirect_specular falls back to Sky prefilter")
	check(absf(c_ao_off.r - 1.0) < 0.02 and c_ao_off.g < 0.1, "yutrel_load_ambient_occlusion returns 1.0 when AO disabled")

	# 3. Standard RTAO + RT Reflection on Forward opaque quad (with reflective roughness=0.05).
	sky.sky_color = Color(0.05, 0.05, 0.1)
	sky.sky_intensity = 1.0
	sky.rtao_enabled = true
	sky.rtao_radius = 1.5
	sky.rtao_intensity = 1.0
	sky.rt_reflection_enabled = true
	sky.rt_reflection_max_roughness = 0.5
	# Bright green emissive mirror target in front of forward quad (+Z, off camera? Place at +Z=0.8 behind camera? No, camera is at z=2, facing -Z!
	# Quad at z=0 faces +Z, so a wall at z=0.6 would block camera; instead tilt camera or place an occluder/emissive box at z=0.8 outside ortho view?
	# Ortho camera width is ~1.92, height 1.2! At z=0.4 we can place a large bright emissive panel behind the camera at z=3.0 (facing -Z toward the quad!)
	var refl_mat := YutrelMaterial.new()
	refl_mat.set_shader_parameter("base_color", Color(0.0, 0.0, 0.0))
	refl_mat.set_shader_parameter("emissive_color", Color(0.1, 2.0, 0.1))
	refl_mat.set_shader_parameter("emissive_strength", 2.0)
	var refl_mi := make_quad(6.0, 6.0, Vector3(0.0, 0.0, 3.0), refl_mat)
	refl_mi.rotation.y = PI # face -Z towards the forward quad at z=0
	# Add two raised screen-space occluders just above and below CENTER (z=0.25 in front of fwd_mi at z=0)
	# so both 3D RTAO and screen-space horizon-searched Lumen Short-Range AO see strong occlusion at CENTER.
	var wall_mat := YutrelMaterial.new()
	wall_mat.set_shader_parameter("base_color", Color(0.5, 0.5, 0.5))
	var wall_top := make_quad(0.8, 0.24, Vector3(0.0, 0.16, 0.25), wall_mat)
	var wall_bot := make_quad(0.8, 0.24, Vector3(0.0, -0.16, 0.25), wall_mat)

	fwd_mat.set_shader_parameter("prepass_roughness", 0.05)
	fwd_mat.set_shader_parameter("prepass_ao", 1.0)
	fwd_mat.set_shader_parameter("mode", 1)
	var c_rt_spec := (await snapshot(10)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 2)
	var c_rtao := (await snapshot(6)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD standard_rt spec=%s rtao=%s" % [c_rt_spec, c_rtao])
	check(c_rt_spec.g > 0.5 and c_rt_spec.g > c_rt_spec.b * 3.0, "Forward opaque receives Standard RT Reflection of green emissive wall")
	check(c_rtao.g > 0.9 and c_rtao.r < 0.85, "Forward opaque receives Standard RTAO occlusion between close walls")

	# 4. Lumen GI + Lumen Reflections + Lumen Short-Range AO on Forward opaque quad.
	sky.rtao_enabled = false
	sky.rt_reflection_enabled = false
	sky.sky_color = Color(0.02, 0.02, 0.02)
	sky.sky_intensity = 0.2
	sky.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sky.lumen_reflection_enabled = true
	sky.lumen_reflection_max_roughness = 0.5
	sky.lumen_short_range_ao_enabled = true
	# Make emissive wall bright warm red-orange so Lumen bounce diffuse & reflection are unmistakable.
	refl_mat.set_shader_parameter("emissive_color", Color(2.5, 0.3, 0.05))
	refl_mat.set_shader_parameter("emissive_strength", 2.0)

	fwd_mat.set_shader_parameter("mode", 3)
	var c_lumen_flags := (await snapshot(14)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 0)
	var c_lumen_diff := (await snapshot(6)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 1)
	var c_lumen_spec := (await snapshot(6)).get_pixelv(CENTER)
	fwd_mat.set_shader_parameter("mode", 2)
	var c_lumen_srao := (await snapshot(6)).get_pixelv(CENTER)
	print("CUSTOM_FORWARD lumen_fwd flags=%s diff=%s spec=%s srao=%s" % [c_lumen_flags, c_lumen_diff, c_lumen_spec, c_lumen_srao])
	check(c_lumen_flags.r > 0.9 and c_lumen_flags.g > 0.9, "Lumen GI reports indirect diffuse & specular available to Forward")
	check(is_finite_color(c_lumen_diff) and c_lumen_diff.r > 0.15 and c_lumen_diff.r > c_lumen_diff.b * 3.0,
			"Forward opaque receives colored Lumen SPG diffuse bounce GI")
	check(is_finite_color(c_lumen_spec) and c_lumen_spec.r > 0.4 and c_lumen_spec.r > c_lumen_spec.b * 3.0,
			"Forward opaque receives Lumen Reflections specular radiance")
	check(c_lumen_srao.g > 0.9 and c_lumen_srao.r < 0.95 and c_lumen_srao.b > 0.2,
			"Forward opaque receives Lumen Short-Range AO and valid bent normal")

	sky.gi_mode = YutrelEnvironment.GI_MODE_OFF
	wall_top.queue_free()
	wall_bot.queue_free()
	refl_mi.queue_free()
	fwd_mi.queue_free()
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
	sky.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	sky.output_debanding_enabled = false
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
	gbuffer_tex3d_shader = load("res://fwd_gbuffer_tex3d.slang")
	def_tex3d_shader = load("res://def_tex3d.slang")
	local_rt_shader = load("res://fwd_local_rt.slang")
	indirect_gbuffer_shader = load("res://fwd_indirect_gbuffer.slang")
	check(lit_shader != null and lit_shader.get_last_error().is_empty(), "Compile fwd_lit.slang")
	check(mul_shader != null and mul_shader.get_last_error().is_empty(), "Compile fwd_mul_overlay.slang")
	check(prepass_only_shader != null and prepass_only_shader.get_last_error().is_empty(), "Compile fwd_prepass_only.slang")
	check(outline_shader != null and outline_shader.get_last_error().is_empty(), "Compile fwd_outline.slang")
	check(depth_aux_shader != null and depth_aux_shader.get_last_error().is_empty(), "Compile fwd_depth_aux.slang")
	check(trans_shader != null and trans_shader.get_last_error().is_empty(), "Compile fwd_transparent.slang")
	check(gbuffer_tex3d_shader != null and gbuffer_tex3d_shader.get_last_error().is_empty(), "Compile fwd_gbuffer_tex3d.slang")
	check(def_tex3d_shader != null and def_tex3d_shader.get_last_error().is_empty(), "Compile def_tex3d.slang")
	check(local_rt_shader != null and local_rt_shader.get_last_error().is_empty(), "Compile fwd_local_rt.slang")
	check(indirect_gbuffer_shader != null and indirect_gbuffer_shader.get_last_error().is_empty(), "Compile fwd_indirect_gbuffer.slang")

	await test_opaque_shadows_and_ibl()
	await test_stencil_overrides_and_multiply()
	await test_vertex_extrusion_and_next_pass()
	await test_depth_copy_and_prepass_aux()
	await test_transparent_queue_and_lumen()
	await test_gbuffer_read_and_tex3d()
	await test_clustered_local_lights()
	await test_prepass_gbuffer_and_indirect()

	print("CUSTOM_FORWARD RUNTIME PASS" if failures == 0 else "CUSTOM_FORWARD RUNTIME FAIL")
	quit(failures)
