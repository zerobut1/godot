extends SceneTree

const SIZE := Vector2i(256, 160)
const CENTER := Vector2i(128, 80)

var view: SubViewport
var camera: Camera3D
var env_node: YutrelEnvironment
var sun: DirectionalLight3D
var failures := 0


func _initialize() -> void:
	run.call_deferred()


func check(condition: bool, description: String) -> void:
	if not condition:
		failures += 1
		push_error("DECAL CHECK FAILED: " + description)


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and c.r >= 0.0 and c.g >= 0.0 and c.b >= 0.0


func check_image_finite(img: Image, label: String) -> void:
	for y in range(0, img.get_height(), 8):
		for x in range(0, img.get_width(), 8):
			var c := img.get_pixel(x, y)
			if not is_finite_color(c):
				check(false, "%s has non-finite or negative pixel at (%d,%d): %s" % [label, x, y, str(c)])
				return
	check(true, "%s pixels finite" % label)


func snapshot(frames: int = 4) -> Image:
	for _i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func print_image_hash(label: String, image: Image) -> void:
	var h := HashingContext.new()
	h.start(HashingContext.HASH_SHA256)
	h.update(image.get_data())
	print("IMAGE %s %s" % [label, h.finish().hex_encode()])


func make_shader_mat(code: String) -> YutrelMaterial:
	var sh := YutrelShader.new()
	sh.code = code
	check(sh.get_last_error().is_empty(), "Shader compiled cleanly: %s" % sh.get_last_error())
	var mat := YutrelMaterial.new()
	mat.shader = sh
	return mat


func make_std_mat(color: Color, roughness: float = 0.9, metallic: float = 0.0) -> YutrelMaterial:
	var mat := YutrelMaterial.new()
	mat.set_shader_parameter("base_color", color)
	mat.set_shader_parameter("roughness", roughness)
	mat.set_shader_parameter("metallic", metallic)
	return mat


func make_quad(w: float, h: float, pos: Vector3, mat: Material) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	var q := QuadMesh.new()
	q.size = Vector2(w, h)
	mi.mesh = q
	mi.position = pos
	mi.material_override = mat
	view.add_child(mi)
	return mi


func set_sun_dir(to_sun: Vector3) -> void:
	var d := to_sun.normalized()
	var up := Vector3.RIGHT if absf(d.y) > 0.98 else Vector3.UP
	sun.look_at_from_position(d, Vector3.ZERO, up)


func reset_camera(pos: Vector3, target: Vector3) -> void:
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 55.0
	camera.look_at_from_position(pos, target, Vector3.UP)


func test_coplanar_depth_bias_and_depth_write_off() -> void:
	env_node.sky_intensity = 0.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.light_energy = 2.0
	sun.light_color = Color.WHITE
	sun.shadow_enabled = false
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var base_mat := make_std_mat(Color(0.2, 0.2, 0.2), 1.0, 0.0)
	var decal_mat := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=false, write_rma=false, depth_bias=2.0, slope_bias=1.5)
import yutrel_decal;
struct MaterialParams {
	float3 tint = float3(0.9, 0.1, 0.1);
	float opacity = 1.0;
};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = p.tint;
	o.alpha = p.opacity;
	return o;
}
""")
	var occluder_mat := make_std_mat(Color(0.1, 0.8, 0.1), 1.0, 0.0)

	# Exact 0 mm coplanar decal at z = 0.0.
	var base_mi := make_quad(3.0, 3.0, Vector3(0.0, 0.0, 0.0), base_mat)
	var decal_mi := make_quad(1.4, 1.4, Vector3(0.0, 0.0, 0.0), decal_mat)

	# 1. Head-on: uniform red across entire decal (zero Z-fighting).
	reset_camera(Vector3(0.0, 0.0, 2.5), Vector3(0.0, 0.0, 0.0))
	var img_headon := await snapshot(4)
	check_image_finite(img_headon, "coplanar_headon")
	print_image_hash("coplanar_headon", img_headon)
	var bad_px := 0
	for dy in range(-20, 21, 5):
		for dx in range(-20, 21, 5):
			var c := img_headon.get_pixel(CENTER.x + dx, CENTER.y + dy)
			if not (c.r > 1.2 and c.r > c.g * 4.0):
				bad_px += 1
	print("DECAL coplanar headon bad_px=%d center=%s" % [bad_px, str(img_headon.get_pixelv(CENTER))])
	check(bad_px == 0, "0mm exact-coplanar decal has zero Z-fighting head-on")

	# 2. Oblique 50 deg angle: slope depth bias prevents Z-fighting.
	reset_camera(Vector3(2.1, 0.8, 1.75), Vector3(0.0, 0.0, 0.0))
	var img_oblique := await snapshot(4)
	var ob_bad := 0
	for dy in range(-12, 13, 4):
		for dx in range(-12, 13, 4):
			var c := img_oblique.get_pixel(CENTER.x + dx, CENTER.y + dy)
			if not (c.r > 1.0 and c.r > c.g * 3.5):
				ob_bad += 1
	print("DECAL coplanar oblique bad_px=%d center=%s" % [ob_bad, str(img_oblique.get_pixelv(CENTER))])
	check(ob_bad == 0, "0mm exact-coplanar decal has zero Z-fighting at oblique 50 deg angle")

	# 3. Foreground occluder at z = +0.5 cleanly hides the decal (LESS_EQUAL depth test).
	reset_camera(Vector3(0.0, 0.0, 2.5), Vector3(0.0, 0.0, 0.0))
	var occ_mi := make_quad(0.6, 0.6, Vector3(0.0, 0.0, 0.5), occluder_mat)
	var img_occ := await snapshot(4)
	var c_occ := img_occ.get_pixelv(CENTER)
	print("DECAL occluded center=%s" % str(c_occ))
	check(c_occ.g > c_occ.r * 3.5 and c_occ.g > 1.0, "Foreground opaque geometry cleanly occludes decal behind it")
	occ_mi.queue_free()

	# 4. Verify depth_write = false: floating decal at z = +0.4 does NOT block a @domain(forward) quad at z = +0.2.
	decal_mi.position = Vector3(0.0, 0.0, 0.4)
	var fwd_mat := make_shader_mat("""// @domain(forward)
// @queue(opaque)
// @prepass(enabled=false)
// @forward(depth_test=less_equal, depth_write=false, blend=opaque, cull=off)
// @cast_shadow(false)
import yutrel_forward;
struct MaterialParams {};
float4 evaluate_forward(ForwardInput input, MaterialParams p) {
	return float4(0.0, 0.2, 1.5, 1.0);
}
""")
	var fwd_mi := make_quad(0.7, 0.7, Vector3(0.0, 0.0, 0.2), fwd_mat)
	var img_dw := await snapshot(4)
	var c_dw := img_dw.get_pixelv(CENTER)
	print("DECAL depth_write_off check center=%s" % str(c_dw))
	check(c_dw.b > 1.0 and c_dw.b > c_dw.r * 3.0, "Decal depth_write=false does not write to scene_depth")

	base_mi.queue_free()
	decal_mi.queue_free()
	fwd_mi.queue_free()
	await process_frame


func test_channel_masks_shading_model_and_velocity() -> void:
	env_node.sky_intensity = 0.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.light_energy = 1.5
	sun.light_color = Color.WHITE
	sun.shadow_enabled = false
	reset_camera(Vector3(0.0, 0.0, 2.5), Vector3(0.0, 0.0, 0.0))

	# 1. Preserve ShadingModelID (gbuffer_c.a): UnlitSurface under strong sun + Color/Normal/RMA decal stays UNLIT.
	var unlit_base_mat := make_shader_mat("""import yutrel_material;
struct MaterialParams {};
UnlitSurface evaluate_material(SurfaceInput input, MaterialParams p) {
	UnlitSurface s = default_unlit(input);
	s.color = float3(0.15, 0.45, 0.20);
	return s;
}
""")
	var full_decal_mat := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=true, write_rma=true, write_emissive=false)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(0.8, 0.2, 0.2);
	o.normal_ws = float3(0.0, 0.0, 1.0);
	o.roughness = 0.8;
	o.metallic = 0.0;
	o.specular = 0.5;
	o.alpha = 0.5;
	return o;
}
""")
	sun.light_energy = 12.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	var unlit_mi := make_quad(2.4, 2.4, Vector3(0.0, 0.0, 0.0), unlit_base_mat)
	var unlit_decal_mi := make_quad(1.2, 1.2, Vector3(0.0, 0.0, 0.0), full_decal_mat)
	var img_unlit := await snapshot(4)
	var c_unlit := img_unlit.get_pixelv(CENTER)
	print("DECAL preserve_shading_model_unlit center=%s" % str(c_unlit))
	# If gbuffer_c.a (shading_model_id) had been corrupted from SHADING_UNLIT to SHADING_STANDARD,
	# the 12.0 directional sun would blast this pixel above 4.0+. Staying < 1.0 proves gbuffer_c.a is untouched!
	check(c_unlit.r < 1.0 and c_unlit.g < 1.0 and c_unlit.b < 1.0,
			"Decal preserves underlying ShadingModelID (gbuffer_c.a) on UnlitSurface under strong sun")
	unlit_mi.queue_free()
	unlit_decal_mi.queue_free()
	await process_frame

	# 2. Selective write mask: modify Albedo+Roughness ONLY while preserving underlying Metallic=1.0!
	# Pure metal (metallic=1.0) has ZERO diffuse term; if metallic were corrupted to 0.0, direct diffuse light
	# from an off-specular sun (45 deg) would jump from ~0 to > 1.0!
	sun.light_energy = 2.5
	set_sun_dir(Vector3(0.707, 0.0, 0.707))
	var metal_base := make_std_mat(Color(0.95, 0.85, 0.35), 0.15, 1.0)
	var preserve_metal_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=false, write_roughness=true, write_metallic=false, write_specular=false)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(0.9, 0.9, 0.9);
	o.roughness = 0.20;
	o.metallic = 0.0; // MUST be ignored by write_metallic=false!
	o.alpha = 1.0;
	return o;
}
""")
	var overwrite_metal_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=false, write_roughness=true, write_metallic=true, write_specular=true)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(0.9, 0.9, 0.9);
	o.roughness = 0.20;
	o.metallic = 0.0; // Overwrites metallic -> strong diffuse!
	o.alpha = 1.0;
	return o;
}
""")
	var metal_mi := make_quad(3.0, 2.0, Vector3(0.0, 0.0, 0.0), metal_base)
	var pm_decal := make_quad(1.0, 1.0, Vector3(-0.65, 0.0, 0.0), preserve_metal_decal)
	var om_decal := make_quad(1.0, 1.0, Vector3(0.65, 0.0, 0.0), overwrite_metal_decal)
	var img_mask := await snapshot(4)
	var c_preserve := img_mask.get_pixel(CENTER.x - 42, CENTER.y)
	var c_overwrite := img_mask.get_pixel(CENTER.x + 42, CENTER.y)
	print("DECAL metallic_mask preserve=%s overwrite=%s" % [str(c_preserve), str(c_overwrite)])
	# Left stays metallic=1.0 (off-specular low luminance), right becomes dielectric (strong diffuse > 1.2).
	check(c_preserve.r < 0.25 and c_overwrite.r > 1.0 and c_overwrite.r > c_preserve.r * 4.0,
			"write_metallic=false preserves underlying metallic=1.0 while write_metallic=true blends it")
	metal_mi.queue_free()
	pm_decal.queue_free()
	om_decal.queue_free()
	await process_frame

	# 3. Normal-only decal (write_color=false, write_normal=true, write_rma=false).
	sun.light_energy = 2.0
	set_sun_dir(Vector3(0.96, 0.0, 0.28)) # Very grazing from +X so +Z flat quad is dim.
	var gray_base := make_std_mat(Color(0.5, 0.5, 0.5), 1.0, 0.0)
	var normal_only_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=false, write_normal=true, write_rma=false)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(1.0, 0.0, 0.0); // Masked out!
	o.normal_ws = normalize(float3(0.96, 0.0, 0.28)); // Face the grazing sun!
	o.alpha = 1.0;
	return o;
}
""")
	var nb_mi := make_quad(3.0, 2.0, Vector3(0.0, 0.0, 0.0), gray_base)
	var nd_mi := make_quad(0.9, 0.9, Vector3(0.0, 0.0, 0.0), normal_only_decal)
	var img_nrm := await snapshot(4)
	var c_nrm_base := img_nrm.get_pixel(CENTER.x - 80, CENTER.y)
	var c_nrm_decal := img_nrm.get_pixelv(CENTER)
	print("DECAL normal_only base=%s decal=%s" % [str(c_nrm_base), str(c_nrm_decal)])
	check(c_nrm_decal.r > c_nrm_base.r * 2.5, "Normal-only decal tilts world normal toward grazing light")
	check(absf(c_nrm_decal.r - c_nrm_decal.g) < 0.08 and absf(c_nrm_decal.r - c_nrm_decal.b) < 0.08,
			"Normal-only decal preserves neutral gray base color (write_color=false)")
	nb_mi.queue_free()
	nd_mi.queue_free()
	await process_frame

	# 4. Stain (multiply) blend + Emissive-only decal.
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	var white_base := make_std_mat(Color(0.8, 0.8, 0.8), 1.0, 0.0)
	var stain_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=false, write_rma=false, blend=stain)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(0.25, 0.5, 1.0);
	o.alpha = 1.0;
	return o;
}
""")
	var st_base := make_quad(3.0, 2.0, Vector3(0.0, 0.0, 0.0), white_base)
	var st_dec := make_quad(0.9, 0.9, Vector3(0.0, 0.0, 0.0), stain_decal)
	var img_stain := await snapshot(4)
	var c_st_bg := img_stain.get_pixel(CENTER.x - 80, CENTER.y)
	var c_st_fg := img_stain.get_pixelv(CENTER)
	print("DECAL stain bg=%s fg=%s" % [str(c_st_bg), str(c_st_fg)])
	check(absf(c_st_fg.r / maxf(c_st_bg.r, 1e-4) - 0.25) < 0.08 and absf(c_st_fg.b / maxf(c_st_bg.b, 1e-4) - 1.0) < 0.08,
			"Stain decal multiplies underlying base color cleanly")
	st_dec.queue_free()

	# Emissive-only in pitch dark.
	sun.hide()
	var em_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=false, write_normal=false, write_rma=false, write_emissive=true)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.emissive = float3(0.0, 2.0, 4.0);
	o.alpha = 0.5;
	return o;
}
""")
	var em_mi := make_quad(0.9, 0.9, Vector3(0.0, 0.0, 0.0), em_decal)
	var img_em := await snapshot(4)
	var c_em := img_em.get_pixelv(CENTER)
	print("DECAL emissive_only center=%s" % str(c_em))
	check(absf(c_em.g - 1.0) < 0.1 and absf(c_em.b - 2.0) < 0.15 and c_em.r < 0.02,
			"Emissive-only decal adds HDR emissive * alpha into scene_color")

	# 5. Motion vectors (velocity buffer) untouched by decal.
	view.debug_draw = Viewport.DEBUG_DRAW_MOTION_VECTORS
	st_base.position = Vector3(0.0, 0.0, 0.0)
	em_mi.position = Vector3(0.0, 0.0, 0.0)
	await snapshot(2)
	st_base.position = Vector3(0.25, 0.0, 0.0)
	em_mi.position = Vector3(0.25, 0.0, 0.0)
	await process_frame
	await RenderingServer.frame_post_draw
	var img_mv := view.get_texture().get_image()
	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED
	var mv_decal := img_mv.get_pixel(CENTER.x + 12, CENTER.y)
	var mv_base := img_mv.get_pixel(CENTER.x - 50, CENTER.y)
	print("DECAL motion_vectors base=%s decal=%s" % [str(mv_base), str(mv_decal)])
	check(absf(mv_decal.r - mv_base.r) < 0.02 and absf(mv_decal.g - mv_base.g) < 0.02,
			"Decal does not corrupt underlying MotionVector velocity buffer")

	st_base.queue_free()
	em_mi.queue_free()
	await process_frame


func test_rt_csm_and_lumen_exclusion() -> void:
	env_node.sky_intensity = 0.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.show()
	sun.light_energy = 1.5
	sun.light_color = Color.WHITE
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	reset_camera(Vector3(0.0, 0.0, 3.0), Vector3(0.0, 0.0, 0.0))

	var floor_mat := make_std_mat(Color(0.6, 0.6, 0.6), 1.0, 0.0)
	var blocker_decal_mat := make_shader_mat("""// @domain(decal)
// @decal(write_color=true, write_normal=false, write_rma=false)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(0.2, 0.4, 0.9);
	o.alpha = 1.0;
	return o;
}
""")
	var real_occ_mat := make_std_mat(Color(0.2, 0.2, 0.2), 1.0, 0.0)

	# 1. Floating decal directly in sun path casts ZERO shadow in BOTH CSM and RT Shadow modes.
	var floor_mi := make_quad(4.0, 3.0, Vector3(0.0, 0.0, 0.0), floor_mat)
	# Place decal off-camera-center along sun ray (+Z from floor point x=-0.6, y=0) so camera sees floor at x=-0.6, y=0 cleanly
	# with angled sun hitting x=0 from (+1, 0, +1).
	set_sun_dir(Vector3(0.707, 0.0, 0.707))
	var floating_decal := make_quad(0.8, 0.8, Vector3(0.7, 0.0, 0.7), blocker_decal_mat)

	for mode in [YutrelEnvironment.SHADOW_MODE_CSM, YutrelEnvironment.SHADOW_MODE_RAY_TRACED]:
		var mname := "CSM" if mode == YutrelEnvironment.SHADOW_MODE_CSM else "RT"
		env_node.shadow_mode = mode
		var img_ns := await snapshot(5)
		var c_under := img_ns.get_pixelv(CENTER)
		var c_ref := img_ns.get_pixel(CENTER.x - 65, CENTER.y)
		print("DECAL no_shadow_%s under=%s ref=%s" % [mname, str(c_under), str(c_ref)])
		check(c_ref.r > 0.25 and absf(c_under.r - c_ref.r) < 0.05,
				"%s: Decal excluded from shadow casters (casts ZERO shadow)" % mname)

	floating_decal.queue_free()

	# Positive control: an opaque mesh at the exact same position casts a real dark shadow in both CSM and RT modes.
	var ctrl_occ := make_quad(0.8, 0.8, Vector3(0.7, 0.0, 0.7), real_occ_mat)
	for mode in [YutrelEnvironment.SHADOW_MODE_CSM, YutrelEnvironment.SHADOW_MODE_RAY_TRACED]:
		var mname := "CSM" if mode == YutrelEnvironment.SHADOW_MODE_CSM else "RT"
		env_node.shadow_mode = mode
		var img_ctrl := await snapshot(5)
		var c_under := img_ctrl.get_pixelv(CENTER)
		var c_ref := img_ctrl.get_pixel(CENTER.x - 65, CENTER.y)
		print("DECAL ctrl_shadow_%s under=%s ref=%s" % [mname, str(c_under), str(c_ref)])
		check(c_ref.r > 0.25 and c_under.r < c_ref.r * 0.25,
				"%s: Positive control opaque blocker at same position DOES cast shadow" % mname)
	ctrl_occ.queue_free()

	# 2. Exact 0mm coplanar decal under RT Shadows + Lumen GI: ZERO self-shadow acne, AND receives real RT shadow!
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var cop_decal := make_quad(1.2, 1.2, Vector3(0.0, 0.0, 0.0), blocker_decal_mat)
	var img_rt_lit := await snapshot(8)
	check_image_finite(img_rt_lit, "rt_lumen_coplanar_lit")
	print_image_hash("rt_lumen_coplanar_lit", img_rt_lit)
	var c_lit := img_rt_lit.get_pixelv(CENTER)
	print("DECAL rt_lumen_coplanar lit=%s" % str(c_lit))
	check(c_lit.b > 0.75 and c_lit.b > c_lit.r * 3.0, "0mm coplanar decal has ZERO RT self-shadow acne under Lumen + RT Shadows")

	var real_occ := make_quad(0.9, 0.9, Vector3(0.7, 0.0, 0.7), real_occ_mat)
	var img_rt_sh := await snapshot(6)
	var c_sh := img_rt_sh.get_pixelv(CENTER)
	print("DECAL rt_lumen_coplanar shadowed=%s" % str(c_sh))
	check(c_sh.b < c_lit.b * 0.35, "0mm coplanar decal cleanly receives RT shadow from real occluder")
	real_occ.queue_free()
	cop_decal.queue_free()
	floor_mi.queue_free()
	await process_frame

	# 3. The World Cache should exclude the bright green emissive decal facing the right wall.
	sun.hide()
	env_node.sky_intensity = 0.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var wall_mat := make_std_mat(Color(0.8, 0.8, 0.8), 1.0, 0.0)
	var bright_em_decal := make_shader_mat("""// @domain(decal)
// @decal(write_color=false, write_normal=false, write_rma=false, write_emissive=true)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.emissive = float3(0.0, 60.0, 0.0);
	o.alpha = 1.0;
	return o;
}
""")
	# Left wall at x=-1.5 facing +X, Right wall at x=+1.5 facing -X. Camera looks at right wall!
	var left_wall := make_quad(3.0, 3.0, Vector3(-1.5, 0.0, 0.0), wall_mat)
	left_wall.rotation.y = PI * 0.5
	var left_em_decal := make_quad(2.8, 2.8, Vector3(-1.5, 0.0, 0.0), bright_em_decal)
	left_em_decal.rotation.y = PI * 0.5
	var right_wall := make_quad(3.0, 3.0, Vector3(1.5, 0.0, 0.0), wall_mat)
	right_wall.rotation.y = -PI * 0.5
	reset_camera(Vector3(-0.8, 0.0, 0.0), Vector3(1.5, 0.0, 0.0))
	var img_lumen := await snapshot(10)
	var c_rwall := img_lumen.get_pixelv(CENTER)
	print("DECAL lumen_world_cache_excluded right_wall=%s" % str(c_rwall))
	check(c_rwall.g < 0.05, "Emissive decal is excluded from RT BLAS/TLAS and Lumen World Cache (no fake GI bounce)")
	left_wall.queue_free()
	left_em_decal.queue_free()
	right_wall.queue_free()
	await process_frame


func test_priority_and_next_pass() -> void:
	env_node.sky_intensity = 0.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	sun.show()
	sun.light_energy = 1.5
	sun.shadow_enabled = false
	set_sun_dir(Vector3(0.0, 0.0, 1.0))
	reset_camera(Vector3(0.0, 0.0, 2.5), Vector3(0.0, 0.0, 0.0))

	var decal_code := """// @domain(decal)
// @decal(write_color=true, write_normal=false, write_rma=false)
import yutrel_decal;
struct MaterialParams {
	float3 tint = float3(1.0, 0.0, 0.0);
};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = p.tint;
	o.alpha = 1.0;
	return o;
}
"""
	var base_mat := make_std_mat(Color(0.3, 0.3, 0.3), 1.0, 0.0)
	var red_decal := make_shader_mat(decal_code)
	red_decal.set_shader_parameter("tint", Vector3(0.9, 0.1, 0.1))
	red_decal.render_priority = 0

	var blue_decal := make_shader_mat(decal_code)
	blue_decal.set_shader_parameter("tint", Vector3(0.1, 0.2, 0.9))
	blue_decal.render_priority = 1

	var base_mi := make_quad(3.0, 2.0, Vector3(0.0, 0.0, 0.0), base_mat)
	var d_red := make_quad(1.2, 1.2, Vector3(0.0, 0.0, 0.0), red_decal)
	var d_blue := make_quad(1.2, 1.2, Vector3(0.0, 0.0, 0.0), blue_decal)

	var img_p1 := await snapshot(4)
	var c_p1 := img_p1.get_pixelv(CENTER)
	print("DECAL priority blue_over_red=%s" % str(c_p1))
	check(c_p1.b > c_p1.r * 3.0, "Higher render_priority decal renders on top (blue > red)")

	red_decal.render_priority = 2
	var img_p2 := await snapshot(4)
	var c_p2 := img_p2.get_pixelv(CENTER)
	print("DECAL priority red_over_blue=%s" % str(c_p2))
	check(c_p2.r > c_p2.b * 3.0, "Swapped render_priority updates layering order (red > blue)")
	print_image_hash("priority_final", img_p2)

	# Verify next_pass chaining: Deferred base material with @domain(decal) in next_pass.
	d_red.queue_free()
	d_blue.queue_free()
	base_mat.next_pass = blue_decal
	var img_np := await snapshot(4)
	var c_np := img_np.get_pixelv(CENTER)
	print("DECAL next_pass center=%s" % str(c_np))
	check(c_np.b > c_np.r * 3.0, "Deferred base material with @domain(decal) in next_pass renders decal cleanly")

	base_mat.next_pass = null
	base_mi.queue_free()
	await process_frame

	# Verify mixed multi-surface ArrayMesh (Surface 0 opaque + Surface 1 coplanar decal) under RT Shadows + Lumen GI.
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.4, 0.3, 0.866).normalized())
	var mixed_mesh := ArrayMesh.new()
	var s0 := SurfaceTool.new()
	s0.begin(Mesh.PRIMITIVE_TRIANGLES)
	s0.set_normal(Vector3(0.0, 0.0, 1.0))
	s0.set_uv(Vector2(0.0, 1.0)); s0.add_vertex(Vector3(-1.5, -1.0, 0.0))
	s0.set_uv(Vector2(0.0, 0.0)); s0.add_vertex(Vector3(-1.5, 1.0, 0.0))
	s0.set_uv(Vector2(1.0, 0.0)); s0.add_vertex(Vector3(1.5, 1.0, 0.0))
	s0.set_uv(Vector2(0.0, 1.0)); s0.add_vertex(Vector3(-1.5, -1.0, 0.0))
	s0.set_uv(Vector2(1.0, 0.0)); s0.add_vertex(Vector3(1.5, 1.0, 0.0))
	s0.set_uv(Vector2(1.0, 1.0)); s0.add_vertex(Vector3(1.5, -1.0, 0.0))
	s0.commit(mixed_mesh)
	mixed_mesh.surface_set_material(0, base_mat)

	var s1 := SurfaceTool.new()
	s1.begin(Mesh.PRIMITIVE_TRIANGLES)
	s1.set_normal(Vector3(0.0, 0.0, 1.0))
	s1.set_uv(Vector2(0.0, 1.0)); s1.add_vertex(Vector3(-0.6, -0.6, 0.0))
	s1.set_uv(Vector2(0.0, 0.0)); s1.add_vertex(Vector3(-0.6, 0.6, 0.0))
	s1.set_uv(Vector2(1.0, 0.0)); s1.add_vertex(Vector3(0.6, 0.6, 0.0))
	s1.set_uv(Vector2(0.0, 1.0)); s1.add_vertex(Vector3(-0.6, -0.6, 0.0))
	s1.set_uv(Vector2(1.0, 0.0)); s1.add_vertex(Vector3(0.6, 0.6, 0.0))
	s1.set_uv(Vector2(1.0, 1.0)); s1.add_vertex(Vector3(0.6, -0.6, 0.0))
	s1.commit(mixed_mesh)
	mixed_mesh.surface_set_material(1, blue_decal)

	var mixed_mi := MeshInstance3D.new()
	mixed_mi.mesh = mixed_mesh
	view.add_child(mixed_mi)
	var img_mix := await snapshot(6)
	var c_mix_center := img_mix.get_pixelv(CENTER)
	var c_mix_edge := img_mix.get_pixel(CENTER.x - 85, CENTER.y)
	print("DECAL multi_surface center=%s edge=%s" % [str(c_mix_center), str(c_mix_edge)])
	check(c_mix_center.b > 0.7 and c_mix_center.b > c_mix_center.r * 3.0 and absf(c_mix_edge.r - c_mix_edge.b) < 0.05 and c_mix_edge.r > 0.05,
			"Multi-surface mesh renders opaque Surface 0 + coplanar decal Surface 1 cleanly under RT+Lumen")
	mixed_mi.queue_free()
	await process_frame


func test_builtin_decal_preset() -> void:
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	env_node.sky_intensity = 0.0
	camera.position = Vector3(0.0, 0.0, 2.2)
	camera.rotation = Vector3.ZERO
	sun.show()
	sun.shadow_enabled = false
	sun.light_energy = 1.5
	set_sun_dir(Vector3(0.0, 0.0, 1.0))

	var base_mi := make_quad(3.0, 2.0, Vector3.ZERO, make_std_mat(Color(0.85, 0.85, 0.85), 0.9, 0.0))

	# Left: built-in SHADER_DECAL with BLEND_MODE_MIX (Alpha) + emissive.
	var alpha_decal := YutrelMaterial.new()
	alpha_decal.shader_type = YutrelMaterial.SHADER_DECAL
	alpha_decal.blend_mode = YutrelMaterial.BLEND_MODE_MIX
	alpha_decal.set_shader_parameter("base_color", Color(0.95, 0.1, 0.1, 1.0))
	alpha_decal.set_shader_parameter("emissive_color", Color(0.0, 0.4, 0.0))
	alpha_decal.set_shader_parameter("emissive_strength", 0.5)
	var left_mi := make_quad(0.85, 0.85, Vector3(-0.6, 0.0, 0.0), alpha_decal)

	# Right: built-in SHADER_DECAL sharing the same decal.slang SPIR-V with BLEND_MODE_MUL (Stain).
	var stain_decal := YutrelMaterial.new()
	stain_decal.shader_type = YutrelMaterial.SHADER_DECAL
	stain_decal.blend_mode = YutrelMaterial.BLEND_MODE_MUL
	stain_decal.set_shader_parameter("base_color", Color(0.2, 0.5, 1.0, 1.0))
	stain_decal.set_shader_parameter("affect_normal", false)
	stain_decal.set_shader_parameter("affect_surface", false)
	var right_mi := make_quad(0.85, 0.85, Vector3(0.6, 0.0, 0.0), stain_decal)

	var img := await snapshot(4)
	check_image_finite(img, "builtin_decal_preset")
	print_image_hash("builtin_decal_preset", img)
	var c_bg := img.get_pixelv(CENTER)
	var c_left := img.get_pixel(CENTER.x - 38, CENTER.y)
	var c_right := img.get_pixel(CENTER.x + 38, CENTER.y)
	print("DECAL builtin_preset bg=%s alpha=%s stain=%s" % [str(c_bg), str(c_left), str(c_right)])
	check(c_left.r > c_left.b * 4.0 and c_left.g > 0.12, "Built-in SHADER_DECAL Alpha + Emissive renders cleanly")
	check(c_right.b > c_right.r * 3.0 and absf(c_right.b - c_bg.b) < 0.06,
			"Built-in SHADER_DECAL Stain (BLEND_MODE_MUL) multiplies underlying base color on shared SPIR-V")

	base_mi.queue_free()
	left_mi.queue_free()
	right_mi.queue_free()
	await process_frame

	# A Multiply blend_mode kept after switching the Decal preset to a Custom alpha-declared decal shader
	# must stay a coherent stain: decal_pass_source() emits the stain color for blend_mode == MUL, so the
	# pipeline has to multiply too instead of alpha-overwriting the dark base with lerp(1, color, a).
	var dark_mi := make_quad(3.0, 2.0, Vector3.ZERO, make_std_mat(Color(0.2, 0.2, 0.2), 0.9, 0.0))
	var custom_sh := YutrelShader.new()
	custom_sh.code = """// @domain(decal)
// @decal(write_color=true, write_normal=false, write_rma=false)
import yutrel_decal;
struct MaterialParams {};
DecalOutput evaluate_decal(DecalInput input, MaterialParams p) {
	DecalOutput o = default_decal(input);
	o.base_color = float3(1.0, 0.25, 1.0);
	o.alpha = 1.0;
	return o;
}
"""
	check(custom_sh.get_last_error().is_empty(), "Custom alpha decal shader compiled cleanly: %s" % custom_sh.get_last_error())
	var kept_mul := YutrelMaterial.new()
	kept_mul.shader_type = YutrelMaterial.SHADER_DECAL
	kept_mul.blend_mode = YutrelMaterial.BLEND_MODE_MUL
	kept_mul.shader = custom_sh
	check(kept_mul.shader_type == YutrelMaterial.SHADER_CUSTOM and kept_mul.blend_mode == YutrelMaterial.BLEND_MODE_MUL,
			"Custom decal keeps Multiply blend_mode after preset switch")
	var kept_mi := make_quad(0.85, 0.85, Vector3.ZERO, kept_mul)
	var img_kept := await snapshot(4)
	check_image_finite(img_kept, "builtin_decal_kept_mul")
	var c_kept_bg := img_kept.get_pixel(CENTER.x - 80, CENTER.y)
	var c_kept_fg := img_kept.get_pixelv(CENTER)
	print("DECAL kept_mul bg=%s fg=%s" % [str(c_kept_bg), str(c_kept_fg)])
	check(absf(c_kept_fg.r / maxf(c_kept_bg.r, 1e-4) - 1.0) < 0.15 and c_kept_fg.g < c_kept_fg.r * 0.6,
			"Custom alpha decal with kept Multiply blend_mode stains (multiplies) instead of overwriting")
	dark_mi.queue_free()
	kept_mi.queue_free()
	await process_frame


func run() -> void:
	view = SubViewport.new()
	view.size = SIZE
	view.use_hdr_2d = true
	view.own_world_3d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)

	env_node = YutrelEnvironment.new()
	env_node.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_node.exposure_multiplier = 1.0
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	env_node.rtao_enabled = false
	env_node.rt_reflection_enabled = false
	env_node.bloom_enabled = false
	env_node.output_debanding_enabled = false
	env_node.auto_exposure_enabled = false
	view.add_child(env_node)

	sun = DirectionalLight3D.new()
	sun.shadow_enabled = false
	view.add_child(sun)

	camera = Camera3D.new()
	camera.current = true
	camera.near = 0.1
	camera.far = 200.0
	view.add_child(camera)

	await test_coplanar_depth_bias_and_depth_write_off()
	await test_channel_masks_shading_model_and_velocity()
	await test_rt_csm_and_lumen_exclusion()
	await test_priority_and_next_pass()
	await test_builtin_decal_preset()

	if failures == 0:
		print("DECAL PASS")
	else:
		print("DECAL FAIL (%d failures)" % failures)
	quit(0 if failures == 0 else 1)
