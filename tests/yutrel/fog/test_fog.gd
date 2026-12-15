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
		push_error("FOG CHECK FAILED: " + description)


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


func make_solid_texture(color: Color) -> ImageTexture:
	var img := Image.create(8, 8, false, Image.FORMAT_RGBA8)
	img.fill(color)
	return ImageTexture.create_from_image(img)


func make_box(pos: Vector3, sz: Vector3, color: Color, unlit: bool = false, alpha: float = 1.0, add_blend: bool = false) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	var bm := BoxMesh.new()
	bm.size = sz
	mi.mesh = bm
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color(color.r, color.g, color.b, alpha)
	mat.roughness = 0.9
	mat.metallic = 0.0
	if unlit:
		mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	if alpha < 1.0 or add_blend:
		mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	if add_blend:
		mat.blend_mode = BaseMaterial3D.BLEND_MODE_ADD
	mi.material_override = mat
	mi.position = pos
	view.add_child(mi)
	return mi


func set_sun_dir(to_sun: Vector3) -> void:
	sun.look_at_from_position(Vector3.ZERO, -to_sun.normalized(), Vector3.UP)


func reset_env_defaults() -> void:
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env_node.sky_color = Color(0.05, 0.05, 0.08)
	env_node.sky_intensity = 1.0
	env_node.sky_material = null
	env_node.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env_node.fog_enabled = false
	env_node.fog_density = 0.02
	env_node.fog_height_falloff = 0.2
	env_node.fog_height_offset = 0.0
	env_node.fog_secondary_density = 0.0
	env_node.fog_secondary_height_falloff = 0.2
	env_node.fog_secondary_height_offset = 0.0
	env_node.fog_inscattering_color = Color(0.4, 0.65, 1.0)
	env_node.fog_directional_inscattering_color = Color(0.0, 0.0, 0.0)
	env_node.fog_directional_inscattering_exponent = 4.0
	env_node.fog_directional_inscattering_start_distance = 0.0
	env_node.fog_start_distance = 0.0
	env_node.fog_max_opacity = 1.0
	env_node.fog_cutoff_distance = 0.0
	env_node.fog_affects_sky = true
	env_node.fog_volumetric_enabled = false
	env_node.fog_volumetric_colored_transmittance = false
	env_node.fog_volumetric_grid_pixel_size = 8
	env_node.fog_volumetric_depth_slices = 64
	env_node.fog_volumetric_view_distance = 80.0
	env_node.fog_volumetric_depth_distribution_scale = 32.0
	env_node.fog_volumetric_temporal_reprojection = false
	env_node.fog_volumetric_temporal_history_weight = 0.9
	env_node.fog_volumetric_albedo = Color(1.0, 1.0, 1.0)
	env_node.fog_volumetric_absorption_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_extinction_scale = 1.0
	env_node.fog_volumetric_emissive = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_scattering_distribution = 0.2
	env_node.fog_volumetric_directional_intensity = 1.0
	env_node.fog_volumetric_local_light_intensity = 1.0
	env_node.fog_volumetric_indirect_intensity = 1.0
	env_node.fog_volumetric_noise_intensity = 0.0
	env_node.fog_volumetric_heightmap = null
	env_node.fog_volumetric_material = null
	sun.light_energy = 1.0
	sun.light_color = Color.WHITE
	sun.shadow_enabled = true
	sun.set_meta("yutrel_light_function", null)
	if sun.has_method("set_light_function_material"):
		sun.call("set_light_function_material", null)


func test_dual_layer_height_fog() -> void:
	reset_env_defaults()
	sun.light_energy = 0.0
	env_node.sky_color = Color(0.02, 0.02, 0.04)

	var far_wall := make_box(Vector3(0.0, 2.0, -40.0), Vector3(60.0, 12.0, 1.0), Color(0.01, 0.01, 0.01), true)

	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -40.0), Vector3.UP)

	var off_img := await snapshot(3)
	check_image_finite(off_img, "height_fog_off")
	var off_px := off_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var off_sky := off_img.get_pixel(SIZE.x / 2, 12)

	# Enable primary blue height fog.
	env_node.fog_enabled = true
	env_node.fog_density = 0.06
	env_node.fog_height_falloff = 0.25
	env_node.fog_height_offset = 2.0
	env_node.fog_inscattering_color = Color(0.2, 0.4, 1.0)
	env_node.fog_affects_sky = false
	var primary_img := await snapshot(3)
	check_image_finite(primary_img, "height_fog_primary")
	print_image_hash("height_fog", primary_img)
	var primary_px := primary_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var sky_no_fog := primary_img.get_pixel(SIZE.x / 2, 12)
	print("HEIGHT_FOG off=%s primary=%s sky_no_fog=%s" % [str(off_px), str(primary_px), str(sky_no_fog)])
	check(primary_px.b > off_px.b + 0.4 and primary_px.b > primary_px.r * 3.0, "Primary height fog tints distant geometry blue")
	check(abs(sky_no_fog.b - off_sky.b) < 0.01, "fog_affects_sky=false keeps sky pixels untouched")

	# fog_affects_sky=true applies fog to horizon/sky.
	env_node.fog_affects_sky = true
	var sky_fog_img := await snapshot(3)
	var sky_with_fog := sky_fog_img.get_pixel(SIZE.x / 2, 12)
	check(sky_with_fog.b > sky_no_fog.b + 0.05, "fog_affects_sky=true fogs sky pixels")

	# Secondary layer adds fog at elevated altitude.
	var high_wall := make_box(Vector3(0.0, 24.0, -40.0), Vector3(60.0, 12.0, 1.0), Color(0.01, 0.01, 0.01), true)
	camera.position = Vector3(0.0, 24.0, 0.0)
	camera.look_at(Vector3(0.0, 24.0, -40.0), Vector3.UP)
	var high_primary := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	env_node.fog_secondary_density = 0.08
	env_node.fog_secondary_height_falloff = 0.1
	env_node.fog_secondary_height_offset = 24.0
	var high_secondary := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("SECONDARY_LAYER primary=%s secondary=%s" % [str(high_primary), str(high_secondary)])
	check(high_secondary.b > high_primary.b + 0.35, "Secondary height fog layer adds fog at secondary_height_offset")

	# Back to low view for start_distance, max_opacity, cutoff_distance, directional inscattering.
	env_node.fog_secondary_density = 0.0
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -40.0), Vector3.UP)

	env_node.fog_start_distance = 50.0
	var start_px := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(start_px.b < off_px.b + 0.02, "fog_start_distance excludes fog before start distance")
	env_node.fog_start_distance = 0.0

	env_node.fog_cutoff_distance = 30.0
	var cutoff_px := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(cutoff_px.b < off_px.b + 0.02, "fog_cutoff_distance disables fog beyond cutoff distance")
	env_node.fog_cutoff_distance = 0.0

	env_node.fog_max_opacity = 0.35
	var max_op_px := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(max_op_px.b < primary_px.b * 0.65, "fog_max_opacity caps maximum fog opacity")
	env_node.fog_max_opacity = 1.0

	# Directional inscattering lobe toward sun.
	sun.light_energy = 1.0
	set_sun_dir(Vector3(0.0, 0.05, -1.0))
	env_node.fog_inscattering_color = Color(0.05, 0.05, 0.08)
	env_node.fog_directional_inscattering_color = Color(1.0, 0.6, 0.15)
	env_node.fog_directional_inscattering_exponent = 8.0
	env_node.fog_directional_inscattering_start_distance = 0.0
	var toward_sun := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	set_sun_dir(Vector3(1.0, 0.05, 0.0))
	var away_sun := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("DIR_INSCATTER toward=%s away=%s" % [str(toward_sun), str(away_sun)])
	check(toward_sun.r > away_sun.r + 0.3, "Directional inscattering peaks looking toward sun")

	far_wall.free()
	high_wall.free()


func test_volumetric_fog_shadows_and_lights() -> void:
	reset_env_defaults()
	env_node.sky_color = Color(0.01, 0.01, 0.01)
	env_node.fog_enabled = true
	env_node.fog_density = 0.04
	env_node.fog_height_falloff = 0.01
	env_node.fog_height_offset = 0.0
	env_node.fog_inscattering_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_enabled = true
	env_node.fog_volumetric_view_distance = 60.0
	env_node.fog_volumetric_scattering_distribution = 0.3
	env_node.fog_volumetric_directional_intensity = 2.0
	env_node.fog_volumetric_indirect_intensity = 0.0

	# Dark backdrop wall inside volumetric range.
	var backdrop := make_box(Vector3(0.0, 2.0, -25.0), Vector3(80.0, 40.0, 1.0), Color(0.0, 0.0, 0.0), true)
	# Overhead occluder blocking sun on the LEFT side (x < 0) of the view.
	var occluder := make_box(Vector3(-8.0, 9.0, -12.0), Vector3(16.0, 1.0, 24.0), Color(0.2, 0.2, 0.2), false)

	sun.light_energy = 5.0
	sun.light_color = Color(1.0, 0.95, 0.85)
	sun.shadow_enabled = true
	set_sun_dir(Vector3(0.0, 1.0, 0.05))

	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -20.0), Vector3.UP)

	# 1. HWRT volumetric shadows.
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	var rt_img := await snapshot(4)
	check_image_finite(rt_img, "volfog_rt_shadows")
	print_image_hash("volumetric_fog", rt_img)
	var rt_shadowed := rt_img.get_pixel(SIZE.x / 4, SIZE.y / 2)
	var rt_lit := rt_img.get_pixel(SIZE.x * 3 / 4, SIZE.y / 2)
	print("VOLFOG_RT shadowed=%s lit=%s" % [str(rt_shadowed), str(rt_lit)])
	check(rt_lit.r > rt_shadowed.r * 1.5 and rt_lit.r > 0.05, "Volumetric fog casts HWRT directional god-ray shadows")

	# 2. CSM fallback shadows.
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	var csm_img := await snapshot(4)
	check_image_finite(csm_img, "volfog_csm_shadows")
	var csm_shadowed := csm_img.get_pixel(SIZE.x / 4, SIZE.y / 2)
	var csm_lit := csm_img.get_pixel(SIZE.x * 3 / 4, SIZE.y / 2)
	print("VOLFOG_CSM shadowed=%s lit=%s" % [str(csm_shadowed), str(csm_lit)])
	check(csm_lit.r > csm_shadowed.r * 1.4 and csm_lit.r > 0.05, "Volumetric fog supports CSM shadow fallback")
	env_node.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED

	# 3. YutrelLightFunction volumetric god-rays (remove geometric occluder, mask x < 0 via LightFunction).
	occluder.visible = false
	var lf_sh := YutrelShader.new()
	lf_sh.code = """// @domain(light_function)
import yutrel_light_function;
struct MaterialParams {};
float evaluate_light_function(LightFunctionInput input, MaterialParams params)
{
	return input.world_pos.x > 0.0 ? 1.0 : 0.0;
}
"""
	check(lf_sh.get_last_error().is_empty(), "Volumetric LightFunction shader compiled: %s" % lf_sh.get_last_error())
	var lf_mat := YutrelMaterial.new()
	lf_mat.shader = lf_sh
	var lf_node := YutrelLightFunction.new()
	lf_node.material = lf_mat
	sun.add_child(lf_node)
	var lf_img := await snapshot(4)
	check_image_finite(lf_img, "volfog_light_function")
	var lf_dark := lf_img.get_pixel(SIZE.x / 4, SIZE.y / 2)
	var lf_bright := lf_img.get_pixel(SIZE.x * 3 / 4, SIZE.y / 2)
	print("VOLFOG_LF dark=%s bright=%s" % [str(lf_dark), str(lf_bright)])
	check(lf_bright.r > lf_dark.r * 3.0 and lf_bright.r > 0.05, "YutrelLightFunction modulates volumetric fog sunlight")
	lf_node.free()

	# 4. Clustered local SpotLight3D volumetric cone.
	sun.light_energy = 0.0
	var spot := SpotLight3D.new()
	spot.light_color = Color(0.2, 1.0, 0.3)
	spot.light_energy = 40.0
	spot.spot_range = 22.0
	spot.spot_angle = 22.0
	spot.shadow_enabled = true
	view.add_child(spot)
	spot.look_at_from_position(Vector3(0.0, 8.0, -10.0), Vector3(0.0, 0.0, -10.0), Vector3.FORWARD)
	var spot_img := await snapshot(4)
	check_image_finite(spot_img, "volfog_spotlight")
	var spot_center := spot_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var spot_edge := spot_img.get_pixel(16, SIZE.y / 2)
	print("VOLFOG_SPOT center=%s edge=%s" % [str(spot_center), str(spot_edge)])
	check(spot_center.g > spot_edge.g * 4.0 and spot_center.g > 0.05, "Clustered local spotlight produces volumetric cone")
	spot.free()

	# 5. Lumen indirect GI into volumetric fog + orthographic projection sanity.
	env_node.sky_color = Color(0.2, 0.5, 1.0)
	env_node.fog_volumetric_indirect_intensity = 2.0
	env_node.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	var lumen_img := await snapshot(5)
	check_image_finite(lumen_img, "volfog_lumen_indirect")
	var lumen_px := lumen_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("VOLFOG_LUMEN px=%s" % str(lumen_px))
	check(lumen_px.b > 0.05, "Lumen indirect GI illuminates volumetric fog")

	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 10.0
	var ortho_img := await snapshot(3)
	check_image_finite(ortho_img, "volfog_ortho")
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE

	occluder.free()
	backdrop.free()


func test_fog_volumes_and_anti_ghosting() -> void:
	reset_env_defaults()
	env_node.sky_color = Color(0.01, 0.01, 0.01)
	sun.light_energy = 0.0
	env_node.fog_enabled = true
	env_node.fog_density = 0.0
	env_node.fog_inscattering_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_enabled = true
	env_node.fog_volumetric_view_distance = 60.0
	env_node.fog_volumetric_indirect_intensity = 0.0

	var backdrop := make_box(Vector3(0.0, 2.0, -25.0), Vector3(80.0, 40.0, 1.0), Color(0.0, 0.0, 0.0), true)
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -20.0), Vector3.UP)

	# 1. Additive local sphere volume with glowing emission.
	var vol := YutrelFogVolume.new()
	vol.shape = YutrelFogVolume.SHAPE_SPHERE
	vol.blend_mode = YutrelFogVolume.BLEND_ADD
	vol.size = Vector3(6.0, 6.0, 6.0)
	vol.edge_fade = 0.2
	vol.density = 0.15
	vol.emissive = Color(1.0, 0.4, 0.05)
	vol.position = Vector3(0.0, 2.0, -10.0)
	view.add_child(vol)

	var sphere_img := await snapshot(4)
	check_image_finite(sphere_img, "fog_volume_sphere")
	var v_center := sphere_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	var v_corner := sphere_img.get_pixel(12, 12)
	print("FOG_VOL_SPHERE center=%s corner=%s" % [str(v_center), str(v_corner)])
	check(v_center.r > 0.3 and v_corner.r < 0.05, "YutrelFogVolume SHAPE_SPHERE BLEND_ADD illuminates interior only")

	vol.shape = YutrelFogVolume.SHAPE_BOX
	check_image_finite(await snapshot(2), "fog_volume_box")
	vol.shape = YutrelFogVolume.SHAPE_CYLINDER
	check_image_finite(await snapshot(2), "fog_volume_cylinder")

	# 2. BLEND_MULTIPLY repeller + density-change rejection anti-ghosting with temporal reprojection ON.
	env_node.fog_density = 0.12
	env_node.fog_height_falloff = 0.005
	env_node.fog_volumetric_emissive = Color(0.0, 0.4, 0.8)
	env_node.fog_volumetric_temporal_reprojection = true
	env_node.fog_volumetric_temporal_history_weight = 0.92

	vol.shape = YutrelFogVolume.SHAPE_SPHERE
	vol.blend_mode = YutrelFogVolume.BLEND_MULTIPLY
	vol.size = Vector3(20.0, 20.0, 32.0)
	vol.edge_fade = 0.05
	vol.density = 0.0 # Clear all fog inside sphere!
	vol.emissive = Color(0.0, 0.0, 0.0)
	vol.position = Vector3(0.0, 2.0, -13.0)

	var cleared_img := await snapshot(6)
	check_image_finite(cleared_img, "fog_volume_repeller_cleared")
	var cleared_px := cleared_img.get_pixel(SIZE.x / 2, SIZE.y / 2)

	# Move repeller completely out of frustum; verify rapid recovery (anti-ghosting) within 2 frames.
	vol.position = Vector3(200.0, 2.0, -13.0)
	var recovered_img := await snapshot(2)
	check_image_finite(recovered_img, "fog_volume_repeller_moved")
	var recovered_px := recovered_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("REPELLER cleared=%s recovered_2f=%s" % [str(cleared_px), str(recovered_px)])
	check(cleared_px.b < 0.25 and recovered_px.b > cleared_px.b * 4.0 and recovered_px.b > 2.0, "BLEND_MULTIPLY repeller clears fog and recovers without ghosting")

	# 3. Heightmap + 3D noise modulation sanity.
	var hm := Image.create(16, 16, false, Image.FORMAT_RF)
	hm.fill(Color(0.5, 0.0, 0.0, 1.0))
	env_node.fog_volumetric_heightmap = ImageTexture.create_from_image(hm)
	env_node.fog_volumetric_heightmap_scale = 10.0
	env_node.fog_volumetric_noise_intensity = 0.6
	check_image_finite(await snapshot(3), "volfog_heightmap_noise")

	vol.free()
	backdrop.free()


func test_custom_volumetric_fog_shader() -> void:
	reset_env_defaults()
	env_node.sky_color = Color(0.01, 0.01, 0.01)
	sun.light_energy = 0.0
	env_node.fog_enabled = true
	env_node.fog_density = 0.0
	env_node.fog_inscattering_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_enabled = true
	env_node.fog_volumetric_view_distance = 50.0
	env_node.fog_volumetric_indirect_intensity = 0.0

	var backdrop := make_box(Vector3(0.0, 2.0, -25.0), Vector3(80.0, 40.0, 1.0), Color(0.0, 0.0, 0.0), true)
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -20.0), Vector3.UP)

	var sh := YutrelShader.new()
	sh.code = """// @domain(volumetric_fog)
import yutrel_volumetric_fog;

struct MaterialParams
{
	Tex2D tint_tex; // @srgb
	float3 glow_color = float3(0.0, 0.25, 0.0); // @color
};

VolumetricFogSample evaluate_volumetric_fog(VolumetricFogInput input, MaterialParams params)
{
	VolumetricFogSample s = input.base_sample;
	float3 tex = params.tint_tex.is_bound()
		? params.tint_tex.SampleLevel(input.linear_clamp, float2(0.5, 0.5), 0.0).rgb
		: float3(1.0, 1.0, 1.0);
	s.emissive += params.glow_color * tex * 0.1;
	return s;
}
"""
	check(sh.get_last_error().is_empty(), "@domain(volumetric_fog) shader compiled: %s" % sh.get_last_error())
	var mat := YutrelMaterial.new()
	mat.shader = sh
	mat.set_shader_parameter("tint_tex", make_solid_texture(Color(1.0, 1.0, 1.0)))
	mat.set_shader_parameter("glow_color", Color(0.05, 0.9, 0.05))
	env_node.fog_volumetric_material = mat

	var green_img := await snapshot(4)
	check_image_finite(green_img, "custom_volfog_green")
	var g_px := green_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("CUSTOM_VOLFOG green=%s" % str(g_px))
	check(g_px.g > g_px.r * 3.0 and g_px.g > 0.2, "@domain(volumetric_fog) custom shader + Tex2D renders green fog")

	# Live shader code recompile (hot-reload path).
	sh.code = """// @domain(volumetric_fog)
import yutrel_volumetric_fog;
struct MaterialParams {};
VolumetricFogSample evaluate_volumetric_fog(VolumetricFogInput input, MaterialParams params)
{
	VolumetricFogSample s = input.base_sample;
	s.emissive += float3(0.12, 0.0, 0.12);
	return s;
}
"""
	var mag_img := await snapshot(4)
	check_image_finite(mag_img, "custom_volfog_reloaded")
	var m_px := mag_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("CUSTOM_VOLFOG reloaded=%s" % str(m_px))
	check(m_px.r > 0.2 and m_px.b > 0.2 and m_px.g < 0.05, "@domain(volumetric_fog) shader recompile evicts pipeline and updates fog")

	# A depth-independent forward draw can see well behind the opaque HZB. Change
	# the medium while occluded so a stale integrated slice cannot pass this check.
	var wall := make_box(Vector3(0.0, 2.0, -3.0), Vector3(20.0, 20.0, 0.5), Color.BLACK, true)
	var near_px := (await snapshot(2)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(near_px.r < m_px.r * 0.25, "Near opaque wall shortens the integrated fog path")

	# Leave just the last column open to the sky. A reciprocal rounded below
	# the integer viewport width must not drop this column from the HZB footprint.
	backdrop.visible = false
	view.size = Vector2i(241, 137)
	wall.position.x = camera.project_position(Vector2(240.0, 68.0), 2.75).x - 10.0
	var edge_img := await snapshot(3)
	check(edge_img.get_pixel(239, 68).r < 1.0 and edge_img.get_pixel(240, 68).r > 4.0, "One-pixel sky edge retains the full fog column")
	wall.position.x = 0.0
	view.size = SIZE
	backdrop.visible = true

	var overlay_shader := YutrelShader.new()
	overlay_shader.code = """// @domain(forward)
// @queue(transparent)
// @forward(depth_test=always, depth_write=false, blend=alpha)
import yutrel_forward;
struct MaterialParams {};
float4 evaluate_forward(ForwardInput input, MaterialParams params)
{
	return float4(yutrel_apply_fog(float3(0.0), input.world_pos, input.frag_coord.xy), 1.0);
}
"""
	var overlay_mat := YutrelMaterial.new()
	overlay_mat.shader = overlay_shader
	var overlay := make_box(Vector3(0.0, 2.0, -20.0), Vector3(8.0, 8.0, 0.5), Color.BLACK)
	overlay.material_override = overlay_mat
	sh.code = """// @domain(volumetric_fog)
import yutrel_volumetric_fog;
struct MaterialParams {};
VolumetricFogSample evaluate_volumetric_fog(VolumetricFogInput input, MaterialParams params)
{
	VolumetricFogSample s = input.base_sample;
	s.emissive = float3(0.0, 0.1, 0.0);
	return s;
}
"""
	var overlay_px := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(overlay_px.g > 1.5 and overlay_px.r < 0.05, "Depth-independent transparency samples current fog behind opaque geometry")
	overlay.free()
	wall.free()

	# T below 1e-4 can still transmit bright HDR emission behind an absorbing layer.
	sh.code = """// @domain(volumetric_fog)
import yutrel_volumetric_fog;
struct MaterialParams {};
VolumetricFogSample evaluate_volumetric_fog(VolumetricFogInput input, MaterialParams params)
{
	VolumetricFogSample s = input.base_sample;
	s.absorption = float3(input.linear_depth < 10.0 ? 1.05 : 0.0);
	s.emissive = float3(input.linear_depth > 15.0 ? 4096.0 : 0.0);
	return s;
}
"""
	var hdr_px := (await snapshot(3)).get_pixel(SIZE.x / 2, SIZE.y / 2)
	check(hdr_px.r > 0.1, "Dense fog preserves transmitted HDR emission")

	# Wrong-domain material fallback sanity.
	env_node.fog_volumetric_material = YutrelMaterial.new()
	check_image_finite(await snapshot(3), "custom_volfog_wrong_domain_fallback")

	backdrop.free()


func test_colored_transmittance_and_coexistence() -> void:
	reset_env_defaults()
	sun.light_energy = 0.0
	env_node.sky_color = Color(0.0, 0.0, 0.0)
	env_node.fog_enabled = true
	env_node.fog_density = 0.06
	env_node.fog_height_falloff = 0.001
	env_node.fog_inscattering_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_enabled = true
	env_node.fog_volumetric_view_distance = 50.0
	env_node.fog_volumetric_albedo = Color(0.0, 0.0, 0.0)
	# Strong Red-only absorption -> white background transmits as Cyan when colored_transmittance=true!
	env_node.fog_volumetric_absorption_color = Color(1.0, 0.0, 0.0)
	env_node.fog_volumetric_extinction_scale = 1.0
	env_node.fog_volumetric_indirect_intensity = 0.0

	# Pure white unlit wall at z = -20.
	var white_wall := make_box(Vector3(0.0, 2.0, -20.0), Vector3(60.0, 40.0, 1.0), Color(1.0, 1.0, 1.0), true)
	camera.position = Vector3(0.0, 2.0, 0.0)
	camera.look_at(Vector3(0.0, 2.0, -20.0), Vector3.UP)

	# 1. RGB spectral transmittance (dualSrcBlend) ON.
	env_node.fog_volumetric_colored_transmittance = true
	var rgb_img := await snapshot(4)
	check_image_finite(rgb_img, "volfog_colored_transmittance")
	print_image_hash("colored_transmittance", rgb_img)
	var rgb_px := rgb_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("COLORED_T rgb=%s" % str(rgb_px))
	check(rgb_px.g > rgb_px.r * 3.0 and rgb_px.b > rgb_px.r * 3.0 and rgb_px.g > 0.05,
		"volumetric_colored_transmittance=true applies per-channel RGB dualSrcBlend transmittance")

	# 2. Switch back to scalar transmittance (colored=false) -> neutral gray attenuation.
	env_node.fog_volumetric_colored_transmittance = false
	var scalar_img := await snapshot(4)
	check_image_finite(scalar_img, "volfog_scalar_transmittance")
	var sc_px := scalar_img.get_pixel(SIZE.x / 2, SIZE.y / 2)
	print("SCALAR_T rgb=%s" % str(sc_px))
	check(abs(sc_px.r - sc_px.b) < 0.02 and sc_px.r > 0.01 and sc_px.r < 0.9,
		"volumetric_colored_transmittance=false uses scalar transmittance")

	# 3. Coexistence: SkyAtmosphere + Fog + TransparentPass (MIX + ADD) + @domain(forward) transparent.
	env_node.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	sun.light_energy = 2.0
	set_sun_dir(Vector3(0.2, 0.4, -1.0))
	env_node.fog_density = 0.03
	env_node.fog_inscattering_color = Color(0.5, 0.7, 1.0)
	env_node.fog_volumetric_albedo = Color(1.0, 1.0, 1.0)
	env_node.fog_volumetric_absorption_color = Color(0.0, 0.0, 0.0)
	env_node.fog_volumetric_indirect_intensity = 1.0

	var glass := make_box(Vector3(-2.5, 2.0, -10.0), Vector3(3.0, 3.0, 0.5), Color(0.9, 0.2, 0.2), false, 0.5, false)
	var additive := make_box(Vector3(2.5, 2.0, -10.0), Vector3(3.0, 3.0, 0.5), Color(0.2, 0.8, 0.2), true, 0.5, true)

	var fwd_sh := YutrelShader.new()
	fwd_sh.code = """// @domain(forward)
// @queue(transparent)
// @blend(alpha)
// @depth_write(false)
import yutrel_forward;
struct MaterialParams {};
float4 evaluate_forward(ForwardInput input, MaterialParams params)
{
	float3 lit = float3(0.8, 0.5, 0.2);
	float3 fogged = yutrel_apply_fog(lit, input.world_pos, input.frag_coord.xy);
	return float4(fogged, 0.6);
}
"""
	check(fwd_sh.get_last_error().is_empty(), "@domain(forward) fog helper shader compiled: %s" % fwd_sh.get_last_error())
	var fwd_mat := YutrelMaterial.new()
	fwd_mat.shader = fwd_sh
	var fwd_box := MeshInstance3D.new()
	var fbm := BoxMesh.new()
	fbm.size = Vector3(2.0, 2.0, 0.5)
	fwd_box.mesh = fbm
	fwd_box.material_override = fwd_mat
	fwd_box.position = Vector3(0.0, 2.0, -8.0)
	view.add_child(fwd_box)

	check_image_finite(await snapshot(4), "coexistence_atmosphere_transparent_forward")

	# 4. Odd-resolution viewport resize + toggle off/on leak/sync check.
	view.size = Vector2i(191, 113)
	check_image_finite(await snapshot(3), "resize_odd")
	env_node.fog_volumetric_enabled = false
	check_image_finite(await snapshot(2), "toggle_volumetric_off")
	env_node.fog_enabled = false
	check_image_finite(await snapshot(2), "toggle_fog_off")
	view.size = SIZE
	env_node.fog_enabled = true
	env_node.fog_volumetric_enabled = true
	check_image_finite(await snapshot(3), "toggle_fog_back_on")

	fwd_box.free()
	glass.free()
	additive.free()
	white_wall.free()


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
	env_node.rtao_enabled = false
	env_node.rt_reflection_enabled = false
	env_node.bloom_enabled = false
	env_node.output_debanding_enabled = false
	env_node.auto_exposure_enabled = false
	view.add_child(env_node)

	sun = DirectionalLight3D.new()
	sun.shadow_enabled = true
	view.add_child(sun)

	camera = Camera3D.new()
	camera.current = true
	camera.near = 0.1
	camera.far = 1000.0
	view.add_child(camera)

	await test_dual_layer_height_fog()
	await test_volumetric_fog_shadows_and_lights()
	await test_fog_volumes_and_anti_ghosting()
	await test_custom_volumetric_fog_shader()
	await test_colored_transmittance_and_coexistence()

	if failures == 0:
		print("FOG PASS")
	else:
		print("FOG FAIL (%d failures)" % failures)
	quit(0 if failures == 0 else 1)
