extends SceneTree

const SIZE := Vector2i(384, 216)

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
		push_error("CUSTOM_SKY CHECK FAILED: " + description)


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


func snapshot(frames: int = 3) -> Image:
	for _i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	return view.get_texture().get_image()


func print_image_hash(label: String, image: Image) -> void:
	var h := HashingContext.new()
	h.start(HashingContext.HASH_SHA256)
	h.update(image.get_data())
	print("IMAGE %s %s" % [label, h.finish().hex_encode()])


func make_sky_material(code: String) -> YutrelMaterial:
	var sh := YutrelShader.new()
	sh.code = code
	check(sh.get_last_error().is_empty(), "Sky shader compiled cleanly: %s" % sh.get_last_error())
	var mat := YutrelMaterial.new()
	mat.shader = sh
	return mat


func make_solid_texture(color: Color) -> ImageTexture:
	var img := Image.create(8, 8, false, Image.FORMAT_RGBA8)
	img.fill(color)
	return ImageTexture.create_from_image(img)


func set_sun_dir(to_sun: Vector3) -> void:
	# DirectionalLight3D emits along -Z; +Z points toward the sun.
	sun.look_at_from_position(Vector3.ZERO, -to_sun.normalized(), Vector3.UP)


func test_empty_params_and_sun_linkage() -> void:
	var code := """// @domain(sky)
import yutrel_sky;

struct MaterialParams
{
};

float3 evaluate_sky(SkyInput input, MaterialParams params)
{
	float up = saturate(input.view_dir.y);
	float3 base = lerp(float3(0.45, 0.35, 0.25), float3(0.10, 0.30, 0.90), up);
	if (input.has_sun)
	{
		float s = dot(input.view_dir, input.sun_dir);
		float glow = pow(saturate(s), 64.0) * 4.0;
		base += input.sun_color * glow;
	}
	return base;
}
"""
	var mat := make_sky_material(code)
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CUSTOM_SHADER
	env_node.sky_material = mat
	env_node.sky_custom_ibl_update = YutrelEnvironment.SKY_CUSTOM_IBL_UPDATE_ON_CHANGE
	env_node.sky_intensity = 1.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF

	sun.sky_mode = DirectionalLight3D.SKY_MODE_LIGHT_AND_SKY
	sun.light_energy = 2.0
	sun.light_color = Color(1.0, 0.9, 0.7)
	set_sun_dir(Vector3(0.0, 0.35, -1.0))

	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.fov = 70.0
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(camera.position + Vector3(0.0, 0.35, -1.0), Vector3.UP)
	var toward_sun := await snapshot()
	check_image_finite(toward_sun, "procedural_toward_sun")
	print_image_hash("procedural", toward_sun)
	var peak := toward_sun.get_pixel(SIZE.x / 2, SIZE.y / 2)

	# Look straight up for zenith blue.
	camera.look_at(camera.position + Vector3(0.0, 10.0, -0.2), Vector3.UP)
	var zenith := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("PROC peak=%s zenith=%s" % [str(peak), str(zenith)])
	check(peak.r > zenith.r * 3.0 and peak.r > 2.0, "Custom sky sun glow tracks DirectionalLight3D")
	check(zenith.b > zenith.r * 2.0, "Custom sky zenith gradient is blue")

	# Verify sky_intensity scales screen output.
	env_node.sky_intensity = 2.0
	var zenith_2x := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	env_node.sky_intensity = 1.0
	check(zenith_2x.b > zenith.b * 1.8 and zenith_2x.b < zenith.b * 2.2, "sky_intensity scales custom sky linearly")

	# Verify orthographic projection stays finite.
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 5.0
	var ortho := await snapshot()
	check_image_finite(ortho, "procedural_ortho")
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE


func test_texture_params_and_ibl_capture() -> void:
	var code := """// @domain(sky)
import yutrel_sky;

struct MaterialParams
{
	Tex2D tint_tex; // @srgb
	float3 tint_color = float3(0.05, 0.10, 1.0); // @color
	float3 ibl_override = float3(0.0, 0.0, 0.0); // @color
	float use_ibl_override = 0.0;
};

float3 evaluate_sky(SkyInput input, MaterialParams params)
{
	if (input.is_ibl_capture && params.use_ibl_override > 0.5)
	{
		return params.ibl_override;
	}
	float3 tex_col = params.tint_tex.is_bound()
		? params.tint_tex.SampleLevel(input.linear_clamp, float2(0.5, 0.5), 0.0).rgb
		: float3(1.0, 1.0, 1.0);
	return tex_col * params.tint_color;
}
"""
	var mat := make_sky_material(code)
	mat.set_shader_parameter("tint_tex", make_solid_texture(Color(1.0, 1.0, 1.0)))
	mat.set_shader_parameter("tint_color", Color(0.05, 0.15, 1.0))

	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CUSTOM_SHADER
	env_node.sky_material = mat
	env_node.sky_intensity = 1.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY

	var sphere := MeshInstance3D.new()
	var sm := SphereMesh.new()
	sm.radius = 1.0
	sm.height = 2.0
	sphere.mesh = sm
	var smat := StandardMaterial3D.new()
	smat.albedo_color = Color.WHITE
	smat.roughness = 0.9
	smat.metallic = 0.0
	sphere.material_override = smat
	sphere.position = Vector3(0.0, 2.0, -3.5)
	view.add_child(sphere)

	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(sphere.position, Vector3.UP)

	var blue_img := await snapshot()
	check_image_finite(blue_img, "textured_blue")
	print_image_hash("textured", blue_img)
	var blue_bg := blue_img.get_pixel(8, 8)
	var blue_sphere := blue_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("TEX_BLUE bg=%s sphere=%s" % [str(blue_bg), str(blue_sphere)])
	check(blue_bg.b > blue_bg.r * 5.0, "Textured sky background is blue")
	check(blue_sphere.b > blue_sphere.r * 2.5 and blue_sphere.b > 0.2, "IBL diffuse sphere receives blue custom sky")

	# Update material parameter & texture -> verify automatic IBL re-bake.
	mat.set_shader_parameter("tint_tex", make_solid_texture(Color(1.0, 0.9, 0.8)))
	mat.set_shader_parameter("tint_color", Color(1.0, 0.1, 0.05))
	var red_img := await snapshot()
	var red_bg := red_img.get_pixel(8, 8)
	var red_sphere := red_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("TEX_RED bg=%s sphere=%s" % [str(red_bg), str(red_sphere)])
	check(red_bg.r > red_bg.b * 5.0, "Updated sky background shifts to red")
	check(red_sphere.r > red_sphere.b * 2.5 and red_sphere.r > 0.2, "Parameter/texture update automatically rebakes IBL")

	# Verify is_ibl_capture separates main screen sky from IBL cubemap capture.
	mat.set_shader_parameter("tint_tex", make_solid_texture(Color(1.0, 1.0, 1.0)))
	mat.set_shader_parameter("tint_color", Color(0.05, 1.0, 0.05)) # green on screen
	mat.set_shader_parameter("ibl_override", Color(0.05, 0.1, 1.5)) # blue in IBL
	mat.set_shader_parameter("use_ibl_override", 1.0)
	var split_img := await snapshot()
	check_image_finite(split_img, "ibl_split")
	print_image_hash("ibl_split", split_img)
	var split_bg := split_img.get_pixel(8, 8)
	var split_sphere := split_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("IBL_SPLIT bg=%s sphere=%s" % [str(split_bg), str(split_sphere)])
	check(split_bg.g > split_bg.b * 5.0, "Screen pass sees is_ibl_capture == false (green)")
	check(split_sphere.b > split_sphere.g * 3.0, "IBL capture pass sees is_ibl_capture == true (blue)")

	# Verify Lumen GI + Reflections couple cleanly to custom sky.
	mat.set_shader_parameter("use_ibl_override", 0.0)
	mat.set_shader_parameter("tint_color", Color(0.2, 0.55, 1.2))
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var lumen_img := await snapshot(6)
	check_image_finite(lumen_img, "lumen_custom_sky")
	var lumen_sphere := lumen_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("LUMEN_SKY sphere=%s" % str(lumen_sphere))
	check(lumen_sphere.b > lumen_sphere.r * 1.5 and lumen_sphere.b > 0.15, "Lumen GI receives custom sky cubemap")

	sphere.free()


func test_every_frame_and_fallbacks() -> void:
	# Dynamic EVERY_FRAME IBL update test driven by frame_index.
	var dyn_code := """// @domain(sky)
import yutrel_sky;

struct MaterialParams
{
};

float3 evaluate_sky(SkyInput input, MaterialParams params)
{
	float phase = frac(float(input.frame_index) * 0.25);
	return phase < 0.5 ? float3(1.2, 0.1, 0.1) : float3(0.1, 0.1, 1.2);
}
"""
	var dyn_mat := make_sky_material(dyn_code)
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CUSTOM_SHADER
	env_node.sky_material = dyn_mat
	env_node.sky_custom_ibl_update = YutrelEnvironment.SKY_CUSTOM_IBL_UPDATE_EVERY_FRAME
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY

	var sphere := MeshInstance3D.new()
	var sm := SphereMesh.new()
	sm.radius = 1.0
	sm.height = 2.0
	sphere.mesh = sm
	var smat := StandardMaterial3D.new()
	smat.albedo_color = Color.WHITE
	smat.roughness = 0.9
	sphere.material_override = smat
	sphere.position = Vector3(0.0, 2.0, -3.5)
	view.add_child(sphere)

	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(sphere.position, Vector3.UP)

	var saw_red := false
	var saw_blue := false
	for _f in 6:
		var img := await snapshot(1)
		var c := img.get_pixel(SIZE.x / 2, SIZE.y / 2)
		if c.r > c.b * 2.0:
			saw_red = true
		if c.b > c.r * 2.0:
			saw_blue = true
	print("EVERY_FRAME saw_red=%s saw_blue=%s" % [str(saw_red), str(saw_blue)])
	check(saw_red and saw_blue, "EVERY_FRAME mode rebakes custom sky IBL across frames")
	sphere.free()

	# Live shader recompile (hot-reload path): mutate shader code and verify screen + IBL update cleanly.
	var reload_sh := YutrelShader.new()
	reload_sh.code = """// @domain(sky)
import yutrel_sky;
struct MaterialParams {};
float3 evaluate_sky(SkyInput input, MaterialParams params) { return float3(0.05, 0.9, 0.1); }
"""
	var reload_mat := YutrelMaterial.new()
	reload_mat.shader = reload_sh
	env_node.sky_material = reload_mat
	var reload_before := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	reload_sh.code = """// @domain(sky)
import yutrel_sky;
struct MaterialParams {};
float3 evaluate_sky(SkyInput input, MaterialParams params) { return float3(0.9, 0.1, 0.8); }
"""
	var reload_after := (await snapshot()).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("RELOAD before=%s after=%s" % [str(reload_before), str(reload_after)])
	check(reload_before.g > reload_before.r * 5.0, "Reload test initial green sky")
	check(reload_after.r > reload_after.g * 5.0 and reload_after.b > reload_after.g * 5.0, "Shader code edit evicts cached pipelines and updates sky + IBL")

	# Fallback 1: null sky_material falls back to sky_color cleanly.
	env_node.sky_custom_ibl_update = YutrelEnvironment.SKY_CUSTOM_IBL_UPDATE_ON_CHANGE
	env_node.sky_color = Color(0.8, 0.2, 0.1)
	env_node.sky_material = null
	var fb_null := await snapshot()
	check_image_finite(fb_null, "fallback_null")
	var fb_px := fb_null.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("FALLBACK_NULL px=%s" % str(fb_px))
	check(fb_px.r > fb_px.b * 3.0 and fb_px.r > 0.4, "Null sky_material falls back to sky_color")

	# Fallback 2: wrong-domain material (@domain(deferred)) falls back to sky_color cleanly.
	var wrong_mat := YutrelMaterial.new() # default StandardPBR (deferred domain)
	env_node.sky_material = wrong_mat
	var fb_wrong := await snapshot()
	check_image_finite(fb_wrong, "fallback_wrong_domain")
	var fb_wrong_px := fb_wrong.get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(fb_wrong_px.r > fb_wrong_px.b * 3.0 and fb_wrong_px.r > 0.4, "Wrong-domain sky_material falls back to sky_color")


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
	camera.far = 1000.0
	view.add_child(camera)

	await test_empty_params_and_sun_linkage()
	await test_texture_params_and_ibl_capture()
	await test_every_frame_and_fallbacks()

	if failures == 0:
		print("CUSTOM_SKY PASS")
	else:
		print("CUSTOM_SKY FAIL (%d failures)" % failures)
	quit(0 if failures == 0 else 1)
