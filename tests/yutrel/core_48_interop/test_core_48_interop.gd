extends SceneTree

var failures := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> void:
	if not ok:
		failures += 1
		push_error("CORE_48_INTEROP FAIL: " + message)


func is_finite_color(c: Color) -> bool:
	return is_finite(c.r) and is_finite(c.g) and is_finite(c.b) and is_finite(c.a)


func check_all_finite(img: Image, label: String) -> void:
	for y in range(0, img.get_height(), 4):
		for x in range(0, img.get_width(), 4):
			if not is_finite_color(img.get_pixel(x, y)):
				check(false, "%s: non-finite pixel at (%d, %d)" % [label, x, y])
				return


func make_solid_image(size: int, color: Color) -> Image:
	var img := Image.create_empty(size, size, false, Image.FORMAT_RGBA8)
	img.fill(color)
	img.generate_mipmaps()
	return img


func make_solid_volume_slices(size: int, color: Color) -> Array[Image]:
	var slices: Array[Image] = []
	for _z in size:
		var img := Image.create_empty(size, size, false, Image.FORMAT_RGBA8)
		img.fill(color)
		slices.append(img)
	return slices


# --- Part 1: Task 1 — Vulkan DRIVER_RESOURCE_BUFFER & DRIVER_RESOURCE_UNIFORM_SET ---
func _probe_driver_resources(out: Dictionary) -> void:
	var rd := RenderingServer.get_rendering_device()
	if rd == null:
		out["error"] = "RenderingDevice unavailable"
		return

	var buf_bytes := PackedByteArray()
	buf_bytes.resize(256)
	for i in 256:
		buf_bytes[i] = i & 0xFF

	var idx_bytes := PackedByteArray()
	idx_bytes.resize(16)

	var storage_buf := rd.storage_buffer_create(buf_bytes.size(), buf_bytes)
	var uniform_buf := rd.uniform_buffer_create(buf_bytes.size(), buf_bytes)
	var vertex_buf := rd.vertex_buffer_create(buf_bytes.size(), buf_bytes)
	var index_buf := rd.index_buffer_create(4, RenderingDevice.INDEX_BUFFER_FORMAT_UINT32, idx_bytes)

	var samp_state := RDSamplerState.new()
	var sampler_rid := rd.sampler_create(samp_state)

	var tex_fmt := RDTextureFormat.new()
	tex_fmt.format = RenderingDevice.DATA_FORMAT_R8G8B8A8_UNORM
	tex_fmt.width = 4
	tex_fmt.height = 4
	tex_fmt.usage_bits = RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT | RenderingDevice.TEXTURE_USAGE_CAN_UPDATE_BIT
	var tex_rid := rd.texture_create(tex_fmt, RDTextureView.new())

	var src := RDShaderSource.new()
	src.source_compute = """
#version 450
layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;
layout(set = 0, binding = 0, std430) readonly buffer Buf {
	uint data[];
} buf;
void main() {
}
"""
	var spirv := rd.shader_compile_spirv_from_source(src)
	var shader_rid := rd.shader_create_from_spirv(spirv)
	var u := RDUniform.new()
	u.uniform_type = RenderingDevice.UNIFORM_TYPE_STORAGE_BUFFER
	u.binding = 0
	u.add_id(storage_buf)
	var us_rid := rd.uniform_set_create([u], shader_rid, 0)

	# In dev builds, DRIVER_RESOURCE_BUFFER also calls vkGetBufferMemoryRequirements()
	# under VK_LAYER_KHRONOS_validation to prove the returned handle is a real VkBuffer.
	out["storage"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_BUFFER, storage_buf, 0)
	out["uniform"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_BUFFER, uniform_buf, 0)
	out["vertex"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_BUFFER, vertex_buf, 0)
	out["index"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_BUFFER, index_buf, 0)
	out["uniform_set"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_UNIFORM_SET, us_rid, 0)
	out["sampler"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_SAMPLER, sampler_rid, 0)
	out["texture"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_TEXTURE, tex_rid, 0)
	out["texture_view"] = rd.get_driver_resource(RenderingDevice.DRIVER_RESOURCE_TEXTURE_VIEW, tex_rid, 0)

	rd.free_rid(us_rid)
	rd.free_rid(shader_rid)
	rd.free_rid(tex_rid)
	rd.free_rid(sampler_rid)
	rd.free_rid(index_buf)
	rd.free_rid(vertex_buf)
	rd.free_rid(uniform_buf)
	rd.free_rid(storage_buf)
	out["done"] = true


func test_driver_resource_handles() -> void:
	var result := {}
	RenderingServer.call_on_render_thread(_probe_driver_resources.bind(result))
	await process_frame
	await RenderingServer.frame_post_draw
	check(result.get("done", false), "Driver resource probe completed: %s" % result.get("error", ""))
	if not result.get("done", false):
		return

	var s_h: int = result["storage"]
	var u_h: int = result["uniform"]
	var v_h: int = result["vertex"]
	var i_h: int = result["index"]
	var us_h: int = result["uniform_set"]
	var samp_h: int = result["sampler"]
	var tex_h: int = result["texture"]
	var view_h: int = result["texture_view"]

	check(s_h != 0, "DRIVER_RESOURCE_BUFFER (storage) returns non-zero VkBuffer")
	check(u_h != 0, "DRIVER_RESOURCE_BUFFER (uniform) returns non-zero VkBuffer")
	check(v_h != 0, "DRIVER_RESOURCE_BUFFER (vertex) returns non-zero VkBuffer")
	check(i_h != 0, "DRIVER_RESOURCE_BUFFER (index) returns non-zero VkBuffer")
	var unique_bufs := { s_h: true, u_h: true, v_h: true, i_h: true }
	check(unique_bufs.size() == 4, "All 4 buffers returned distinct VkBuffer handles")
	check(us_h != 0, "DRIVER_RESOURCE_UNIFORM_SET returns non-zero VkDescriptorSet")
	check(samp_h != 0, "DRIVER_RESOURCE_SAMPLER returns non-zero VkSampler")
	check(tex_h != 0 and view_h != 0 and tex_h != view_h, "DRIVER_RESOURCE_TEXTURE and TEXTURE_VIEW return distinct non-zero handles")
	print("DRIVER_RESOURCE OK buffers=4 uniform_set=1")


# --- Part 2: Task 2 — Persistent-Map MultiUmaBuffer Multi-SubViewport Isolation ---
func _make_viewport(vp_size: Vector2i) -> SubViewport:
	var vp := SubViewport.new()
	vp.size = vp_size
	vp.own_world_3d = true
	vp.use_hdr_2d = true
	vp.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(vp)
	RenderingServer.viewport_set_disable_2d(vp.get_viewport_rid(), true)
	return vp


func _add_quad(vp: SubViewport, pos: Vector3, extent: Vector2, mat: Material) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	var mesh := QuadMesh.new()
	mesh.size = extent
	mi.mesh = mesh
	mi.material_override = mat
	mi.position = pos
	vp.add_child(mi)
	return mi


func test_multi_subviewport_persistent_ubos() -> void:
	# Three simultaneous SubViewports rendering in the SAME frame (frames_drawn),
	# exercising ShadowMaskPass (multi-light CSM), SkyAtmospherePass, OutputPass
	# (different exposures), RTGeometryPass, RTReflectionPass, and all 5 Lumen UBOs.
	var vp_a := _make_viewport(Vector2i(256, 160))
	var vp_b := _make_viewport(Vector2i(256, 160))
	var vp_c := _make_viewport(Vector2i(224, 144))

	# Viewport A: CSM (2 shadowed lights) + SkyAtmosphere + Lumen (GI/Refl/SRAO/TV) + RED receiver
	var cam_a := Camera3D.new()
	cam_a.position = Vector3(0, 0, 2.5)
	cam_a.current = true
	vp_a.add_child(cam_a)
	var env_a := YutrelEnvironment.new()
	env_a.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	env_a.shadow_resolution = 1024
	env_a.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env_a.sky_intensity = 0.05
	env_a.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	env_a.lumen_reflection_enabled = true
	env_a.lumen_short_range_ao_enabled = true
	env_a.lumen_translucency_volume_enabled = true
	env_a.auto_exposure_enabled = false
	env_a.bloom_enabled = false
	env_a.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_a.exposure_multiplier = 1.0
	vp_a.add_child(env_a)
	var sun_a1 := DirectionalLight3D.new()
	sun_a1.light_color = Color(1.0, 0.05, 0.05)
	sun_a1.light_energy = 2.5
	sun_a1.shadow_enabled = true
	sun_a1.directional_shadow_mode = DirectionalLight3D.SHADOW_PARALLEL_2_SPLITS
	vp_a.add_child(sun_a1)
	sun_a1.look_at(Vector3(0.2, -0.3, -1.0), Vector3.UP)
	var sun_a2 := DirectionalLight3D.new()
	sun_a2.light_color = Color(0.6, 0.0, 0.0)
	sun_a2.light_energy = 1.0
	sun_a2.shadow_enabled = true
	sun_a2.directional_shadow_mode = DirectionalLight3D.SHADOW_ORTHOGONAL
	vp_a.add_child(sun_a2)
	sun_a2.look_at(Vector3(-0.3, -0.2, -1.0), Vector3.UP)
	var mat_a := StandardMaterial3D.new()
	mat_a.albedo_color = Color(0.95, 0.1, 0.1)
	mat_a.roughness = 0.9
	_add_quad(vp_a, Vector3(0, 0, -1.0), Vector2(8.0, 6.0), mat_a)

	# Viewport B: RT Shadow (half-res -> RTGeometryPass) + RT Reflection + SkyAtmosphere + BLUE receiver + exposure=2.0
	var cam_b := Camera3D.new()
	cam_b.position = Vector3(0, 0, 2.5)
	cam_b.current = true
	vp_b.add_child(cam_b)
	var env_b := YutrelEnvironment.new()
	env_b.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env_b.shadow_rt_half_resolution = true
	env_b.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env_b.sky_intensity = 0.05
	env_b.gi_mode = YutrelEnvironment.GI_MODE_OFF
	env_b.rt_reflection_enabled = true
	env_b.rt_reflection_half_resolution = true
	env_b.auto_exposure_enabled = false
	env_b.bloom_enabled = false
	env_b.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_b.exposure_multiplier = 2.0
	vp_b.add_child(env_b)
	var sun_b := DirectionalLight3D.new()
	sun_b.light_color = Color(0.05, 0.1, 1.0)
	sun_b.light_energy = 2.0
	sun_b.shadow_enabled = true
	vp_b.add_child(sun_b)
	sun_b.look_at(Vector3(-0.2, -0.4, -1.0), Vector3.UP)
	var mat_b := StandardMaterial3D.new()
	mat_b.albedo_color = Color(0.1, 0.15, 0.95)
	mat_b.roughness = 0.25
	_add_quad(vp_b, Vector3(0, 0, -1.0), Vector2(8.0, 6.0), mat_b)

	# Viewport C: CSM + Lumen (second simultaneous Lumen viewport!) + GREEN receiver + exposure=0.6
	var cam_c := Camera3D.new()
	cam_c.position = Vector3(0, 0, 2.5)
	cam_c.current = true
	vp_c.add_child(cam_c)
	var env_c := YutrelEnvironment.new()
	env_c.shadow_mode = YutrelEnvironment.SHADOW_MODE_CSM
	env_c.shadow_resolution = 1024
	env_c.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env_c.sky_color = Color.BLACK
	env_c.sky_intensity = 0.0
	env_c.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	env_c.lumen_reflection_enabled = true
	env_c.lumen_short_range_ao_enabled = true
	env_c.auto_exposure_enabled = false
	env_c.bloom_enabled = false
	env_c.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env_c.exposure_multiplier = 0.6
	vp_c.add_child(env_c)
	var sun_c := DirectionalLight3D.new()
	sun_c.light_color = Color(0.05, 1.0, 0.05)
	sun_c.light_energy = 2.5
	sun_c.shadow_enabled = true
	sun_c.directional_shadow_mode = DirectionalLight3D.SHADOW_ORTHOGONAL
	vp_c.add_child(sun_c)
	sun_c.look_at(Vector3(0.0, -0.2, -1.0), Vector3.UP)
	var mat_c := StandardMaterial3D.new()
	mat_c.albedo_color = Color(0.1, 0.95, 0.1)
	mat_c.roughness = 0.85
	_add_quad(vp_c, Vector3(0, 0, -1.0), Vector2(8.0, 6.0), mat_c)

	# Render across 6 frames to wrap ring buffers and verify temporal history.
	for _i in 6:
		await process_frame
		await RenderingServer.frame_post_draw

	var img_a := vp_a.get_texture().get_image()
	var img_b := vp_b.get_texture().get_image()
	var img_c := vp_c.get_texture().get_image()
	check_all_finite(img_a, "MultiVP A")
	check_all_finite(img_b, "MultiVP B")
	check_all_finite(img_c, "MultiVP C")

	var px_a := img_a.get_pixel(img_a.get_width() / 2, img_a.get_height() / 2)
	var px_b := img_b.get_pixel(img_b.get_width() / 2, img_b.get_height() / 2)
	var px_c := img_c.get_pixel(img_c.get_width() / 2, img_c.get_height() / 2)
	print("MULTI_VP samples A=%s B=%s C=%s" % [px_a, px_b, px_c])

	check(px_a.r > 0.25 and px_a.r > px_a.g * 2.5 and px_a.r > px_a.b * 2.5, "Viewport A stays RED (no cross-VP UBO overwrite): %s" % px_a)
	check(px_b.b > 0.25 and px_b.b > px_b.r * 2.5 and px_b.b > px_b.g * 2.0, "Viewport B stays BLUE (no cross-VP UBO overwrite): %s" % px_b)
	check(px_c.g > 0.15 and px_c.g > px_c.r * 2.5 and px_c.g > px_c.b * 2.5, "Viewport C stays GREEN (no cross-VP UBO overwrite): %s" % px_c)

	vp_a.queue_free()
	vp_b.queue_free()
	vp_c.queue_free()
	for _i in 3:
		await process_frame
		await RenderingServer.frame_post_draw


# --- Part 3: Task 3 — texture_replace_compatible Bindless + RT Safety ---
func test_texture_replace_compatible() -> void:
	var vp := _make_viewport(Vector2i(320, 180))
	var cam := Camera3D.new()
	cam.position = Vector3(0.0, 0.0, 3.0)
	cam.fov = 60.0
	cam.current = true
	vp.add_child(cam)

	var env := YutrelEnvironment.new()
	env.shadow_mode = YutrelEnvironment.SHADOW_MODE_RAY_TRACED
	env.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	env.lumen_reflection_enabled = true
	env.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env.sky_color = Color.BLACK
	env.sky_intensity = 0.0
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.exposure_multiplier = 1.0
	vp.add_child(env)

	var sun := DirectionalLight3D.new()
	sun.light_color = Color.WHITE
	sun.light_energy = 2.0
	sun.shadow_enabled = true
	vp.add_child(sun)
	sun.look_at(Vector3(0.0, 0.0, -1.0), Vector3.UP)

	var shader: YutrelShader = load("res://custom_tex_replace.slang")
	check(shader != null and shader.get_last_error().is_empty(), "Compile custom_tex_replace.slang")

	var tex_2d := ImageTexture.create_from_image(make_solid_image(16, Color(0.95, 0.05, 0.05, 1.0)))
	var tex_3d := ImageTexture3D.new()
	tex_3d.create(Image.FORMAT_RGBA8, 4, 4, 4, false, make_solid_volume_slices(4, Color(0.95, 0.05, 0.05, 1.0)))

	# Left quad: StandardMaterial3D (tests sRGB Bindless 2D + RT Scene textures + Lumen World Cache)
	var std_mat := StandardMaterial3D.new()
	std_mat.albedo_color = Color.WHITE
	std_mat.albedo_texture = tex_2d
	std_mat.roughness = 0.9
	_add_quad(vp, Vector3(-1.5, 0.0, 0.0), Vector2(1.2, 1.8), std_mat)

	# Center quad: Custom YutrelMaterial with Tex2D (tests Bindless 2D + YutrelCustomProgram)
	var custom_2d_mat := YutrelMaterial.new()
	custom_2d_mat.shader = shader
	custom_2d_mat.set_shader_parameter("albedo_tex", tex_2d)
	custom_2d_mat.set_shader_parameter("volume_tex", tex_3d)
	custom_2d_mat.set_shader_parameter("use_volume", 0.0)
	_add_quad(vp, Vector3(0.0, 0.0, 0.0), Vector2(1.2, 1.8), custom_2d_mat)

	# Right quad: Custom YutrelMaterial with Tex3D (tests Bindless 3D table)
	var custom_3d_mat := YutrelMaterial.new()
	custom_3d_mat.shader = shader
	custom_3d_mat.set_shader_parameter("albedo_tex", tex_2d)
	custom_3d_mat.set_shader_parameter("volume_tex", tex_3d)
	custom_3d_mat.set_shader_parameter("use_volume", 1.0)
	_add_quad(vp, Vector3(1.5, 0.0, 0.0), Vector2(1.2, 1.8), custom_3d_mat)

	var sample_at := func(img: Image, world_pos: Vector3) -> Color:
		var px := Vector2i(cam.unproject_position(world_pos))
		px.x = clampi(px.x, 0, img.get_width() - 1)
		px.y = clampi(px.y, 0, img.get_height() - 1)
		return img.get_pixelv(px)

	# Initial RED baseline
	for _i in 3:
		await process_frame
		await RenderingServer.frame_post_draw
	var img0 := vp.get_texture().get_image()
	check_all_finite(img0, "TexReplace initial")
	var l0: Color = sample_at.call(img0, Vector3(-1.5, 0.0, 0.0))
	var c0: Color = sample_at.call(img0, Vector3(0.0, 0.0, 0.0))
	var r0: Color = sample_at.call(img0, Vector3(1.5, 0.0, 0.0))
	check(l0.r > 0.25 and l0.r > l0.g * 3.0 and l0.r > l0.b * 3.0, "Initial StandardMaterial3D RED: %s" % l0)
	check(c0.r > 0.50 and c0.r > c0.g * 3.0 and c0.r > c0.b * 3.0, "Initial Custom Tex2D RED: %s" % c0)
	check(r0.r > 0.50 and r0.r > r0.g * 3.0 and r0.r > r0.b * 3.0, "Initial Custom Tex3D RED: %s" % r0)

	# Repeated texture_replace_compatible with varying mip/resolution sizes:
	# RED -> GREEN (32x32) -> BLUE (64x64) -> YELLOW (32x32)
	var stages := [
		{ "name": "GREEN", "size2d": 32, "size3d": 8, "color": Color(0.05, 0.95, 0.05, 1.0) },
		{ "name": "BLUE", "size2d": 64, "size3d": 4, "color": Color(0.05, 0.05, 0.95, 1.0) },
		{ "name": "YELLOW", "size2d": 32, "size3d": 8, "color": Color(0.95, 0.95, 0.05, 1.0) },
	]
	for st in stages:
		var col: Color = st["color"]
		var by_2d := RenderingServer.texture_2d_create(make_solid_image(st["size2d"], col))
		RenderingServer.texture_replace_compatible(tex_2d.get_rid(), by_2d)

		var by_3d := RenderingServer.texture_3d_create(Image.FORMAT_RGBA8, st["size3d"], st["size3d"], st["size3d"], false, make_solid_volume_slices(st["size3d"], col))
		RenderingServer.texture_replace_compatible(tex_3d.get_rid(), by_3d)

		# Verify immediate update on the very next rendered frame (wait 2 frames for display/flush).
		for _f in 2:
			await process_frame
			await RenderingServer.frame_post_draw
		var img := vp.get_texture().get_image()
		check_all_finite(img, "TexReplace " + st["name"])
		var sl: Color = sample_at.call(img, Vector3(-1.5, 0.0, 0.0))
		var sc: Color = sample_at.call(img, Vector3(0.0, 0.0, 0.0))
		var sr: Color = sample_at.call(img, Vector3(1.5, 0.0, 0.0))
		print("TEX_REPLACE %s std=%s custom2d=%s custom3d=%s" % [st["name"], sl, sc, sr])
		if st["name"] == "GREEN":
			check(sl.g > 0.25 and sl.g > sl.r * 3.0 and sl.g > sl.b * 3.0, "Replaced StandardMaterial3D GREEN: %s" % sl)
			check(sc.g > 0.50 and sc.g > sc.r * 3.0 and sc.g > sc.b * 3.0, "Replaced Custom Tex2D GREEN: %s" % sc)
			check(sr.g > 0.50 and sr.g > sr.r * 3.0 and sr.g > sr.b * 3.0, "Replaced Custom Tex3D GREEN: %s" % sr)
		elif st["name"] == "BLUE":
			check(sl.b > 0.25 and sl.b > sl.r * 3.0 and sl.b > sl.g * 3.0, "Replaced StandardMaterial3D BLUE: %s" % sl)
			check(sc.b > 0.50 and sc.b > sc.r * 3.0 and sc.b > sc.g * 3.0, "Replaced Custom Tex2D BLUE: %s" % sc)
			check(sr.b > 0.50 and sr.b > sr.r * 3.0 and sr.b > sr.g * 3.0, "Replaced Custom Tex3D BLUE: %s" % sr)
		elif st["name"] == "YELLOW":
			check(sl.r > 0.25 and sl.g > 0.25 and sl.b < sl.r * 0.35, "Replaced StandardMaterial3D YELLOW: %s" % sl)
			check(sc.r > 0.50 and sc.g > 0.50 and sc.b < sc.r * 0.25, "Replaced Custom Tex2D YELLOW: %s" % sc)
			check(sr.r > 0.50 and sr.g > 0.50 and sr.b < sr.r * 0.25, "Replaced Custom Tex3D YELLOW: %s" % sr)

	# Rapid burst of consecutive per-frame replacements to stress deferred VkImageView / VkDescriptorSet disposal.
	for step in 5:
		var c := Color(0.9, 0.1, 0.9, 1.0) if (step % 2 == 0) else Color(0.1, 0.9, 0.9, 1.0)
		var by_2d := RenderingServer.texture_2d_create(make_solid_image(16 if (step % 2 == 0) else 32, c))
		RenderingServer.texture_replace_compatible(tex_2d.get_rid(), by_2d)
		await process_frame
		await RenderingServer.frame_post_draw

	# Flush several frames so deferred old VkImageViews / VkDescriptorSets are disposed cleanly under validation.
	for _i in 4:
		await process_frame
		await RenderingServer.frame_post_draw

	vp.queue_free()
	for _i in 3:
		await process_frame
		await RenderingServer.frame_post_draw


# --- Part 4: glTF 2.0 KHR_materials_clearcoat / KHR_materials_sheen + YutrelMaterial Inspector ---
func _prop_usage(mat: YutrelMaterial, prop_name: String) -> int:
	for p in mat.get_property_list():
		if p["name"] == prop_name:
			return int(p["usage"])
	return -1


# Mirrors EditorInspector::update_tree(): '/' in a group name nests sections, and a visible property that
# does not match the active group/subgroup prefix leaves it.
# "script" is skipped: Object appends it last and EditorInspector gives it its own section.
func _inspector_group_issues(target: Object) -> PackedStringArray:
	var issues := PackedStringArray()
	var category := ""
	var group := ""
	var group_base := ""
	var subgroup := ""
	var subgroup_base := ""
	for info: Dictionary in target.get_property_list():
		var usage := int(info["usage"])
		var pname := String(info["name"])
		var own := category == target.get_class()
		if usage & PROPERTY_USAGE_CATEGORY:
			category = pname
			group = ""
			group_base = ""
			subgroup = ""
			subgroup_base = ""
		elif usage & PROPERTY_USAGE_SUBGROUP:
			subgroup = pname
			subgroup_base = String(info["hint_string"]).get_slice(",", 0)
			if own and pname.contains("/"):
				issues.append("subgroup '%s' contains '/'" % pname)
		elif usage & PROPERTY_USAGE_GROUP:
			group = pname
			group_base = String(info["hint_string"]).get_slice(",", 0)
			subgroup = ""
			subgroup_base = ""
			if own and pname.contains("/"):
				issues.append("group '%s' contains '/'" % pname)
		elif usage & PROPERTY_USAGE_EDITOR and pname != "script":
			if not subgroup.is_empty() and not subgroup_base.is_empty() and not pname.begins_with(subgroup_base) and not subgroup_base.begins_with(pname):
				if own:
					issues.append("'%s' falls out of subgroup '%s/%s'" % [pname, group, subgroup])
				subgroup = ""
			if not group.is_empty() and not group_base.is_empty() and subgroup.is_empty() and not pname.begins_with(group_base) and not group_base.begins_with(pname):
				if own:
					issues.append("'%s' falls out of group '%s'" % [pname, group])
				group = ""
	return issues


func test_gltf_clearcoat_sheen_and_material_inspector() -> void:
	var png_b64 := Marshalls.raw_to_base64(make_solid_image(4, Color(0.8, 0.6, 0.4, 0.9)).save_png_to_buffer())
	var gltf_dict := {
		"asset": { "version": "2.0" },
		"extensionsUsed": ["KHR_materials_clearcoat", "KHR_materials_sheen", "KHR_materials_unlit"],
		"extensionsRequired": ["KHR_materials_clearcoat", "KHR_materials_sheen"],
		"images": [{ "uri": "data:image/png;base64," + png_b64 }],
		"textures": [{ "source": 0 }],
		"materials": [
			{
				"name": "ClearCoatPaint",
				"pbrMetallicRoughness": { "baseColorFactor": [0.1, 0.2, 0.8, 1.0], "roughnessFactor": 0.6 },
				"extensions": {
					"KHR_materials_clearcoat": {
						"clearcoatFactor": 0.85,
						"clearcoatTexture": { "index": 0 },
						"clearcoatRoughnessFactor": 0.12,
						"clearcoatRoughnessTexture": { "index": 0 },
						"clearcoatNormalTexture": { "index": 0, "scale": 0.75 },
					}
				}
			},
			{
				"name": "VelvetSheen",
				"doubleSided": true,
				"pbrMetallicRoughness": { "baseColorFactor": [0.05, 0.05, 0.08, 1.0], "roughnessFactor": 0.7 },
				"extensions": {
					"KHR_materials_sheen": {
						"sheenColorFactor": [0.214041, 0.5, 0.8],
						"sheenColorTexture": { "index": 0 },
						"sheenRoughnessFactor": 0.35,
						"sheenRoughnessTexture": { "index": 0 },
					}
				}
			},
			{
				"name": "UnlitPrecedence",
				"extensions": {
					"KHR_materials_unlit": {},
					"KHR_materials_clearcoat": { "clearcoatFactor": 1.0 },
				}
			},
			{
				"name": "StandardDefault",
				"pbrMetallicRoughness": { "roughnessFactor": 0.5 },
			}
		]
	}

	var doc := GLTFDocument.new()
	var state := GLTFState.new()
	var err := doc.append_from_buffer(JSON.stringify(gltf_dict).to_utf8_buffer(), "", state)
	check(err == OK, "GLTFDocument imports extensionsRequired clearcoat+sheen without ERR_UNAVAILABLE (err=%d)" % err)
	if err == OK:
		var mats := state.get_materials()
		check(mats.size() == 4, "Imported 4 glTF YutrelMaterials (got %d)" % mats.size())
		if mats.size() == 4:
			var m_cc := mats[0] as YutrelMaterial
			check(m_cc != null and m_cc.shader_type == YutrelMaterial.SHADER_CLEAR_COAT, "KHR_materials_clearcoat maps to SHADER_CLEAR_COAT")
			check(absf(float(m_cc.get_shader_parameter("clear_coat")) - 0.85) < 1e-4, "clearcoatFactor mapped")
			check(absf(float(m_cc.get_shader_parameter("clear_coat_roughness")) - 0.12) < 1e-4, "clearcoatRoughnessFactor mapped")
			check(absf(float(m_cc.get_shader_parameter("clear_coat_normal_scale")) - 0.75) < 1e-4, "clearcoatNormalTexture.scale mapped")
			check(m_cc.get_shader_parameter("clear_coat_texture") != null and m_cc.get_shader_parameter("clear_coat_normal_texture") != null,
					"clearcoat textures bound")

			var m_sh := mats[1] as YutrelMaterial
			check(m_sh != null and m_sh.shader_type == YutrelMaterial.SHADER_CLOTH, "KHR_materials_sheen maps to SHADER_CLOTH")
			var expected_srgb := Color(0.214041, 0.5, 0.8).linear_to_srgb()
			var got_fuzz: Color = m_sh.get_shader_parameter("fuzz_color")
			check(absf(got_fuzz.r - expected_srgb.r) < 1e-4 and absf(got_fuzz.g - expected_srgb.g) < 1e-4 and absf(got_fuzz.b - expected_srgb.b) < 1e-4,
					"Linear sheenColorFactor converted to sRGB @color parameter: got=%s expected=%s" % [got_fuzz, expected_srgb])
			check(absf(float(m_sh.get_shader_parameter("fuzz_roughness")) - 0.35) < 1e-4, "sheenRoughnessFactor mapped")
			check(int(m_sh.get_shader_parameter("fuzz_roughness_channel")) == 3, "sheenRoughnessTexture reads Alpha channel (3)")
			check(m_sh.cull_mode == YutrelMaterial.CULL_MODE_DISABLED, "doubleSided=true maps to CULL_MODE_DISABLED")

			var m_unlit := mats[2] as YutrelMaterial
			check(m_unlit != null and m_unlit.shader_type == YutrelMaterial.SHADER_STANDARD_PBR and int(m_unlit.get_shader_parameter("shading_model")) == 1,
					"KHR_materials_unlit retains highest precedence over clearcoat")

			var m_std := mats[3] as YutrelMaterial
			check(m_std != null and m_std.shader_type == YutrelMaterial.SHADER_STANDARD_PBR and m_std.cull_mode == YutrelMaterial.CULL_MODE_AUTO,
					"Default single-sided glTF material keeps CULL_MODE_AUTO")

	# Inspector _validate_property hygiene checks across all 8 ShaderTypes & domains.
	var mat := YutrelMaterial.new()
	check(_prop_usage(mat, "cull_mode_override") == -1, "cull_mode_override is completely removed (Option B)")
	for st in [
		YutrelMaterial.SHADER_STANDARD_PBR,
		YutrelMaterial.SHADER_FOLIAGE,
		YutrelMaterial.SHADER_SUBSURFACE,
		YutrelMaterial.SHADER_CLEAR_COAT,
		YutrelMaterial.SHADER_CLOTH,
		YutrelMaterial.SHADER_DECAL,
		YutrelMaterial.SHADER_PARTICLE,
	]:
		mat.shader_type = st
		check((_prop_usage(mat, "shader") & PROPERTY_USAGE_EDITOR) == 0, "shader hidden on preset %d" % st)
		check((_prop_usage(mat, "rt_base_color") & PROPERTY_USAGE_EDITOR) == 0, "rt_base_color hidden on preset %d" % st)
		var sss_vis := (_prop_usage(mat, "subsurface_profile") & PROPERTY_USAGE_EDITOR) != 0
		check(sss_vis == (st == YutrelMaterial.SHADER_SUBSURFACE), "subsurface_profile visibility exact on preset %d" % st)
		var group_issues := _inspector_group_issues(mat)
		check(group_issues.is_empty(), "Inspector groups well-formed on preset %d: %s" % [st, group_issues])

	mat.shader_type = YutrelMaterial.SHADER_STANDARD_PBR
	mat.alpha_mode = YutrelMaterial.ALPHA_MODE_OPAQUE
	check((_prop_usage(mat, "alpha_cutoff") & PROPERTY_USAGE_EDITOR) == 0 and (_prop_usage(mat, "blend_mode") & PROPERTY_USAGE_EDITOR) == 0,
			"alpha_cutoff & blend_mode hidden on OPAQUE surface")
	mat.alpha_mode = YutrelMaterial.ALPHA_MODE_MASK
	check((_prop_usage(mat, "alpha_cutoff") & PROPERTY_USAGE_EDITOR) != 0 and (_prop_usage(mat, "blend_mode") & PROPERTY_USAGE_EDITOR) == 0,
			"alpha_cutoff shown & blend_mode hidden on MASK surface")
	mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	check((_prop_usage(mat, "alpha_cutoff") & PROPERTY_USAGE_EDITOR) == 0 and (_prop_usage(mat, "blend_mode") & PROPERTY_USAGE_EDITOR) != 0,
			"blend_mode shown & alpha_cutoff hidden on BLEND surface")

	mat.shader_type = YutrelMaterial.SHADER_DECAL
	check((_prop_usage(mat, "alpha_mode") & PROPERTY_USAGE_EDITOR) == 0 and (_prop_usage(mat, "blend_mode") & PROPERTY_USAGE_EDITOR) != 0,
			"SHADER_DECAL hides alpha_mode and exposes blend_mode")
	mat.shader_type = YutrelMaterial.SHADER_PARTICLE
	check((_prop_usage(mat, "alpha_mode") & PROPERTY_USAGE_EDITOR) == 0 and (_prop_usage(mat, "blend_mode") & PROPERTY_USAGE_EDITOR) != 0,
			"SHADER_PARTICLE hides alpha_mode and exposes blend_mode")

	var sky_sh := YutrelShader.new()
	sky_sh.code = """// @domain(sky)
import yutrel_sky;
struct MaterialParams {};
float3 evaluate_sky(SkyInput input, MaterialParams p) { return float3(0.0); }
"""
	mat.shader = sky_sh
	check(mat.shader_type == YutrelMaterial.SHADER_CUSTOM, "Assigning YutrelShader switches to SHADER_CUSTOM (7)")
	check((_prop_usage(mat, "cull_mode") & PROPERTY_USAGE_EDITOR) == 0 and (_prop_usage(mat, "next_pass") & PROPERTY_USAGE_EDITOR) == 0,
			"@domain(sky) hides cull_mode and next_pass in editor")


func run_test() -> void:
	root.disable_3d = true
	await test_driver_resource_handles()
	await test_multi_subviewport_persistent_ubos()
	await test_texture_replace_compatible()
	test_gltf_clearcoat_sheen_and_material_inspector()

	if failures == 0:
		print("CORE_48_INTEROP PASS")
	else:
		print("CORE_48_INTEROP FAILURES=%d" % failures)
	quit(failures)
