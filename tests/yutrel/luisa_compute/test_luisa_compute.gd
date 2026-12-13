extends SceneTree

const SIZE := 64
const ELEMENTS := 1024
const FRAMES := 12

var failures := 0
var vertices := RID()
var blas := RID()
var tlas := RID()
var texture := RID()
var dispatched := 0


func _initialize() -> void:
	run_test.call_deferred()


func check(ok: bool, message: String) -> bool:
	if not ok:
		failures += 1
		push_error("LUISA_COMPUTE FAIL: " + message)
	return ok


func _test_buffer() -> void:
	var rd := RenderingServer.get_rendering_device()
	var lc = Engine.get_singleton("LuisaCompute")
	if not check(rd != null and lc != null and lc.ensure_device() and lc.is_initialized(), "Vulkan device import failed"):
		return
	var buffer := rd.storage_buffer_create(ELEMENTS * 4)
	if not check(buffer.is_valid(), "Storage buffer creation failed"):
		return
	if check(lc.run_buffer_self_test(buffer, ELEMENTS), "Luisa-owned or imported buffer probe failed"):
		var data := rd.buffer_get_data(buffer)
		if check(data.size() == ELEMENTS * 4, "Unexpected buffer size"):
			for i in ELEMENTS:
				if not check(data.decode_float(i * 4) == float(i * 2 + 1), "Incorrect float at index %d" % i):
					break
	rd.free_rid(buffer)


func _build_scene(rd: RenderingDevice) -> void:
	var data := PackedFloat32Array([
		-1.5, -1.5, -2.0,
		1.5, -1.5, -2.0,
		0.0, 1.5, -2.0,
	]).to_byte_array()
	var flags := RenderingDevice.BUFFER_CREATION_DEVICE_ADDRESS_BIT | RenderingDevice.BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT
	vertices = rd.vertex_buffer_create(data.size(), data, flags)
	if not check(vertices.is_valid(), "Vertex buffer creation failed"):
		return
	var geometry := RDAccelerationStructureGeometry.new()
	geometry.vertex_buffer = vertices
	geometry.vertex_count = 3
	geometry.vertex_stride = 12
	geometry.vertex_format = RenderingDevice.DATA_FORMAT_R32G32B32_SFLOAT
	geometry.flags = RenderingDevice.ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT
	blas = rd.blas_create([geometry], 0)
	if not check(blas.is_valid() and rd.blas_build(blas) == OK, "BLAS build failed"):
		return

	var instance := RDAccelerationStructureInstance.new()
	instance.blas = blas
	# Inline queries use no SBT. RD requires a nonempty range with offset zero.
	instance.hit_sbt_range = 1 << 32
	instance.flags = RenderingDevice.ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT
	tlas = rd.tlas_create(1, 0)
	if not check(tlas.is_valid() and rd.tlas_build(tlas, [instance]) == OK, "TLAS build failed"):
		return
	var fmt := RDTextureFormat.new()
	fmt.width = SIZE
	fmt.height = SIZE
	fmt.format = RenderingDevice.DATA_FORMAT_R16G16B16A16_SFLOAT
	fmt.usage_bits = RenderingDevice.TEXTURE_USAGE_STORAGE_BIT | RenderingDevice.TEXTURE_USAGE_CAN_COPY_FROM_BIT | RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT
	texture = rd.texture_create(fmt, RDTextureView.new())
	check(texture.is_valid(), "Storage texture creation failed")


func _dispatch(frame: int) -> void:
	var rd := RenderingServer.get_rendering_device()
	var lc = Engine.get_singleton("LuisaCompute")
	if frame == 0:
		_build_scene(rd)
	if failures == 0 and check(lc.dispatch_inline_tlas_test(texture, tlas, SIZE, SIZE), "Dispatch failed at frame %d" % frame):
		dispatched += 1


func _pixel(data: PackedByteArray, x: int, y: int) -> Color:
	var offset := (y * SIZE + x) * 8
	return Color(data.decode_half(offset), data.decode_half(offset + 2), data.decode_half(offset + 4), data.decode_half(offset + 6))


func _is_sky(c: Color) -> bool:
	# Allow only the quantization of each component to binary16.
	return absf(c.r - 0.1) < 0.000062 and absf(c.g - 0.2) < 0.000123 and absf(c.b - 0.8) < 0.000489 and c.a == 1.0


func _readback_and_free() -> void:
	var rd := RenderingServer.get_rendering_device()
	var lc = Engine.get_singleton("LuisaCompute")
	if failures == 0 and check(dispatched == FRAMES, "Expected 12 inline dispatches"):
		var data := rd.texture_get_data(texture, 0)
		if check(data.size() == SIZE * SIZE * 8, "Unexpected RGBA16F readback size"):
			var center := _pixel(data, 32, 32)
			var corner := _pixel(data, 2, 2)
			check(center.r > 0.0 and center.g > 0.0 and center.b > 0.0 and center.a == 1.0 and
					absf(center.r + center.g + center.b - 1.0) < 0.002 and not _is_sky(center),
					"Expected hit barycentrics at center, got %s" % center)
			check(_is_sky(corner), "Expected sky at corner, got %s" % corner)
	if lc != null:
		lc.shutdown()
		check(not lc.is_initialized(), "Shutdown left the device initialized")
	for rid in [texture, tlas, blas, vertices]:
		if rid.is_valid():
			rd.free_rid(rid)


func _test_path_tracer_scene() -> void:
	# End-to-end PT-1 integration test: real-time + accumulated GI_MODE_PATH_TRACING
	# with multi-surface mesh (geometry_index), alpha-scissor cutout shadow (bindless
	# texture), directional + omni light, and indirect bounce.
	var view := SubViewport.new()
	view.size = Vector2i(256, 192)
	view.own_world_3d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	var env := YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	env.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env.sky_color = Color(0.05, 0.08, 0.14)
	env.sky_intensity = 0.5
	env.tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.exposure = 1.0
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	env.pt_max_bounces = 3
	env.pt_samples_per_pixel = 2
	env.pt_accumulate = false
	env.pt_firefly_clamp = 20.0
	view.add_child(env)

	var cam := Camera3D.new()
	cam.position = Vector3(0.0, 2.2, 4.8)
	cam.look_at_from_position(cam.position, Vector3(0.0, 0.8, 0.0), Vector3.UP)
	cam.fov = 50.0
	view.add_child(cam)
	cam.make_current()

	var sun := DirectionalLight3D.new()
	sun.light_energy = 2.0
	sun.shadow_enabled = true
	sun.rotation_degrees = Vector3(-90.0, 0.0, 0.0)
	view.add_child(sun)

	var omni := OmniLight3D.new()
	omni.position = Vector3(0.0, 2.0, 2.2)
	omni.light_color = Color(0.7, 0.85, 1.0)
	omni.light_energy = 0.5
	omni.omni_range = 6.0
	omni.shadow_enabled = true
	view.add_child(omni)

	# White diffuse floor.
	var floor_mi := MeshInstance3D.new()
	var floor_mesh := PlaneMesh.new()
	floor_mesh.size = Vector2(8.0, 8.0)
	var floor_mat := StandardMaterial3D.new()
	floor_mat.albedo_color = Color(0.8, 0.8, 0.8)
	floor_mat.roughness = 0.9
	floor_mi.mesh = floor_mesh
	floor_mi.material_override = floor_mat
	view.add_child(floor_mi)

	# Multi-surface mesh (2 surfaces -> tests geometry_index > 0) for white back wall + red left wall.
	# Godot front faces wind clockwise when viewed from outside.
	var multi_mesh := ArrayMesh.new()
	var st := SurfaceTool.new()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	st.set_normal(Vector3(0, 0, 1))
	st.add_vertex(Vector3(-3.0, 0.0, -2.5))
	st.add_vertex(Vector3(-3.0, 4.0, -2.5))
	st.add_vertex(Vector3(3.0, 4.0, -2.5))
	st.add_vertex(Vector3(-3.0, 0.0, -2.5))
	st.add_vertex(Vector3(3.0, 4.0, -2.5))
	st.add_vertex(Vector3(3.0, 0.0, -2.5))
	st.commit(multi_mesh)
	var back_mat := StandardMaterial3D.new()
	back_mat.albedo_color = Color(0.85, 0.85, 0.85)
	back_mat.roughness = 0.9
	multi_mesh.surface_set_material(0, back_mat)

	st.clear()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	st.set_normal(Vector3(1, 0, 0))
	st.add_vertex(Vector3(-2.0, 0.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, -2.5))
	st.add_vertex(Vector3(-2.0, 0.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, -2.5))
	st.add_vertex(Vector3(-2.0, 0.0, -2.5))
	st.commit(multi_mesh)
	var red_mat := StandardMaterial3D.new()
	red_mat.albedo_color = Color(0.95, 0.08, 0.06)
	red_mat.emission_enabled = true
	red_mat.emission = Color(1.0, 0.05, 0.03)
	red_mat.emission_energy_multiplier = 0.8
	red_mat.roughness = 0.85
	multi_mesh.surface_set_material(1, red_mat)

	var walls_mi := MeshInstance3D.new()
	walls_mi.mesh = multi_mesh
	view.add_child(walls_mi)

	# Alpha-scissor cutout blocker (mipped 32x32 -> 6 mips, opaque ring with transparent hole in the center).
	var img := Image.create(32, 32, false, Image.FORMAT_RGBA8)
	for y in 32:
		for x in 32:
			var dx := (float(x) + 0.5) / 32.0 - 0.5
			var dy := (float(y) + 0.5) / 32.0 - 0.5
			var inside_hole := (dx * dx + dy * dy) < 0.06
			img.set_pixel(x, y, Color(0.2, 0.2, 0.2, 0.0 if inside_hole else 1.0))
	img.generate_mipmaps()
	var cutout_tex := ImageTexture.create_from_image(img)
	var cutout_mat := StandardMaterial3D.new()
	cutout_mat.albedo_texture = cutout_tex
	cutout_mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA_SCISSOR
	cutout_mat.alpha_scissor_threshold = 0.5
	cutout_mat.cull_mode = BaseMaterial3D.CULL_DISABLED
	var cutout_mi := MeshInstance3D.new()
	var cutout_mesh := PlaneMesh.new()
	cutout_mesh.size = Vector2(2.4, 2.4)
	cutout_mi.mesh = cutout_mesh
	cutout_mi.material_override = cutout_mat
	cutout_mi.position = Vector3(0.0, 2.8, 0.0)
	view.add_child(cutout_mi)

	var sample_patch := func(image: Image, world_pt: Vector3) -> Color:
		var c := Vector2i(cam.unproject_position(world_pt))
		var sum := Color(0, 0, 0, 0)
		var n := 0
		for dy in range(-2, 3):
			for dx in range(-2, 3):
				var p := c + Vector2i(dx, dy)
				if p.x >= 0 and p.y >= 0 and p.x < image.get_width() and p.y < image.get_height():
					sum += image.get_pixelv(p)
					n += 1
		return sum / float(max(n, 1))

	# Real-time PT frames.
	for _i in 6:
		await process_frame
		await RenderingServer.frame_post_draw

	var rt_img := view.get_texture().get_image()
	if check(rt_img != null and rt_img.get_width() > 0, "Real-time PT image capture failed"):
		var hole_c: Color = sample_patch.call(rt_img, Vector3(0.0, 0.0, 0.0))
		var ring_c: Color = sample_patch.call(rt_img, Vector3(0.85, 0.0, 0.0))
		print("PT_RT hole=%s ring=%s" % [hole_c, ring_c])
		check(hole_c.r > 0.25 and hole_c.g > 0.25 and hole_c.b > 0.25,
				"Real-time PT cutout hole floor pixel too dark: %s" % hole_c)
		check(hole_c.get_luminance() > ring_c.get_luminance() + 0.08,
				"Real-time PT alpha-scissor shadow contrast missing: hole=%s ring=%s" % [hole_c, ring_c])

	# Progressive accumulation PT frames.
	env.pt_accumulate = true
	for _i in 12:
		await process_frame
		await RenderingServer.frame_post_draw

	var acc_img := view.get_texture().get_image()
	if check(acc_img != null and acc_img.get_width() > 0, "Accumulated PT image capture failed"):
		var hole_c: Color = sample_patch.call(acc_img, Vector3(0.0, 0.0, 0.0))
		var ring_c: Color = sample_patch.call(acc_img, Vector3(0.85, 0.0, 0.0))
		var back_near_red: Color = sample_patch.call(acc_img, Vector3(-1.4, 1.2, -2.5))
		print("PT_ACC hole=%s ring=%s back_near_red=%s" % [hole_c, ring_c, back_near_red])
		check(hole_c.r > 0.25 and hole_c.g > 0.25 and hole_c.b > 0.25,
				"Accumulated PT cutout hole floor pixel too dark: %s" % hole_c)
		check(hole_c.get_luminance() > ring_c.get_luminance() + 0.08,
				"Accumulated PT alpha-scissor shadow contrast missing: hole=%s ring=%s" % [hole_c, ring_c])
		check(back_near_red.r > back_near_red.b + 0.03,
				"Accumulated PT multi-surface indirect red bounce missing: back_near_red=%s" % back_near_red)

	# Same-frame mipped bindless texture upload -> PT sample RAW/layout sync regression test:
	# fill cutout_tex solid opaque (closing the center hole) and verify the floor shadow updates cleanly.
	var solid_img := Image.create(32, 32, false, Image.FORMAT_RGBA8)
	solid_img.fill(Color(0.2, 0.2, 0.2, 1.0))
	solid_img.generate_mipmaps()
	cutout_tex.update(solid_img)
	env.pt_accumulate = false
	for _i in 4:
		await process_frame
		await RenderingServer.frame_post_draw
	var updated_img := view.get_texture().get_image()
	if check(updated_img != null and updated_img.get_width() > 0, "Post-update PT image capture failed"):
		var closed_hole_c: Color = sample_patch.call(updated_img, Vector3(0.0, 0.0, 0.0))
		print("PT_TEX_UPDATE closed_hole=%s" % closed_hole_c)
		check(closed_hole_c.get_luminance() < 0.65,
				"Same-frame mipped bindless texture update did not occlude center hole: %s" % closed_hole_c)

	# Regression test for sparse TLAS instanceCustomIndex (slot_id != InstanceId),
	# recycled VkImage NativeImageState eviction, and BindlessArray churn across
	# GI_MODE_LUMEN <-> GI_MODE_PATH_TRACING transitions + viewport resize.
	env.pt_accumulate = false
	var temp_nodes: Array[Node3D] = []
	var temp_box := BoxMesh.new()
	temp_box.size = Vector3(0.25, 0.25, 0.25)
	for i in 24:
		var t_img := Image.create(16 + (i % 3) * 8, 16, false, Image.FORMAT_RGBA8 if (i % 2 == 0) else Image.FORMAT_RGBAF)
		t_img.fill(Color(float(i % 5) / 5.0, 0.4, 0.7, 1.0))
		var t_mat := StandardMaterial3D.new()
		t_mat.albedo_texture = ImageTexture.create_from_image(t_img)
		var mi := MeshInstance3D.new()
		mi.mesh = temp_box
		mi.material_override = t_mat
		mi.position = Vector3(-3.0 + float(i % 6) * 0.4, 0.2, 3.2 + float(i / 6) * 0.4)
		view.add_child(mi)
		temp_nodes.append(mi)
	for _i in 3:
		await process_frame
		await RenderingServer.frame_post_draw

	# Free temporary meshes & textures, resize viewport, and toggle through Lumen so
	# Godot frees VkImages and RayTracingScene populates free_slots.
	for mi in temp_nodes:
		mi.queue_free()
	temp_nodes.clear()
	walls_mi.queue_free()
	view.size = Vector2i(320, 200)
	env.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	for _i in 5:
		await process_frame
		await RenderingServer.frame_post_draw

	# Recreate walls + differently-sized/formatted textures (triggering recycled VkImages
	# and sparse slot_id != InstanceId) and switch back to GI_MODE_PATH_TRACING.
	var green_walls := MeshInstance3D.new()
	var green_mesh := ArrayMesh.new()
	st.clear()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	st.set_normal(Vector3(0, 0, 1))
	st.add_vertex(Vector3(-3.0, 0.0, -2.5))
	st.add_vertex(Vector3(-3.0, 4.0, -2.5))
	st.add_vertex(Vector3(3.0, 4.0, -2.5))
	st.add_vertex(Vector3(-3.0, 0.0, -2.5))
	st.add_vertex(Vector3(3.0, 4.0, -2.5))
	st.add_vertex(Vector3(3.0, 0.0, -2.5))
	st.commit(green_mesh)
	green_mesh.surface_set_material(0, back_mat)
	st.clear()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)
	st.set_normal(Vector3(1, 0, 0))
	st.add_vertex(Vector3(-2.0, 0.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, -2.5))
	st.add_vertex(Vector3(-2.0, 0.0, 2.0))
	st.add_vertex(Vector3(-2.0, 4.0, -2.5))
	st.add_vertex(Vector3(-2.0, 0.0, -2.5))
	st.commit(green_mesh)
	var green_mat := StandardMaterial3D.new()
	green_mat.albedo_color = Color(0.06, 0.95, 0.08)
	green_mat.emission_enabled = true
	green_mat.emission = Color(0.04, 1.0, 0.06)
	green_mat.emission_energy_multiplier = 1.0
	green_mat.roughness = 0.85
	green_mesh.surface_set_material(1, green_mat)
	green_walls.mesh = green_mesh
	view.add_child(green_walls)

	for i in 8:
		var t_img := Image.create(32, 16 + (i % 2) * 16, false, Image.FORMAT_RGBAF if (i % 2 == 0) else Image.FORMAT_RGBA8)
		t_img.fill(Color(0.2, 0.8, 0.3, 1.0))
		var t_mat := StandardMaterial3D.new()
		t_mat.albedo_texture = ImageTexture.create_from_image(t_img)
		var mi := MeshInstance3D.new()
		mi.mesh = temp_box
		mi.material_override = t_mat
		mi.position = Vector3(2.2 + float(i % 4) * 0.35, 0.2, 3.2 + float(i / 4) * 0.35)
		view.add_child(mi)
		temp_nodes.append(mi)

	env.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	env.pt_accumulate = true
	for _i in 12:
		await process_frame
		await RenderingServer.frame_post_draw

	var churn_img := view.get_texture().get_image()
	if check(churn_img != null and churn_img.get_width() == 320 and churn_img.get_height() == 200, "Post-churn PT image capture failed"):
		var back_near_green: Color = sample_patch.call(churn_img, Vector3(-1.4, 1.2, -2.5))
		print("PT_CHURN back_near_green=%s" % back_near_green)
		check(back_near_green.g > back_near_green.r + 0.03 and back_near_green.g > back_near_green.b + 0.03,
				"Post-churn PT sparse-slot indirect green bounce missing: back_near_green=%s" % back_near_green)

	view.queue_free()
	await process_frame
	await RenderingServer.frame_post_draw


func run_test() -> void:
	root.disable_3d = true
	await process_frame
	RenderingServer.call_on_render_thread(_test_buffer)
	await RenderingServer.frame_post_draw

	for frame in FRAMES:
		if failures != 0:
			break
		await process_frame
		RenderingServer.call_on_render_thread(_dispatch.bind(frame))
		await RenderingServer.frame_post_draw
	await process_frame
	RenderingServer.call_on_render_thread(_readback_and_free)
	await RenderingServer.frame_post_draw

	if failures == 0:
		await _test_path_tracer_scene()

	if failures == 0:
		print("LUISA_COMPUTE PASS")
	else:
		print("LUISA_COMPUTE FAILURES=%d" % failures)
	quit(failures)
