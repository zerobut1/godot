extends SceneTree

const SIZE := 64
const ELEMENTS := 1024
const FRAMES := 12

enum Model { STANDARD = 1, SKIN, EYE, HAIR, CLOTH, CLEAR_COAT, FOLIAGE }

var failures := 0
var deep := OS.get_environment("YUTREL_TEST_DEEP") == "1"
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
	# Submit the vertex upload separately so it cannot also submit the
	# inline probe's first-use sky buffer on the same transfer worker.
	if failures == 0:
		_build_scene(rd)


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

	tlas = rd.tlas_create(1, 0)
	if not check(tlas.is_valid(), "TLAS creation failed") or not _build_tlas(rd, 0.0):
		return
	var fmt := RDTextureFormat.new()
	fmt.width = SIZE
	fmt.height = SIZE
	fmt.format = RenderingDevice.DATA_FORMAT_R16G16B16A16_SFLOAT
	fmt.usage_bits = RenderingDevice.TEXTURE_USAGE_STORAGE_BIT | RenderingDevice.TEXTURE_USAGE_CAN_COPY_FROM_BIT | RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT
	texture = rd.texture_create(fmt, RDTextureView.new())
	check(texture.is_valid(), "Storage texture creation failed")


func _build_tlas(rd: RenderingDevice, x: float) -> bool:
	var instance := RDAccelerationStructureInstance.new()
	instance.blas = blas
	instance.transform = Transform3D(Basis.IDENTITY, Vector3(x, 0, 0))
	# Inline queries use no SBT. RD requires a nonempty range with offset zero.
	instance.hit_sbt_range = 1 << 32
	instance.flags = RenderingDevice.ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT
	return check(rd.tlas_build(tlas, [instance]) == OK, "TLAS build failed")


func _dispatch(frame: int) -> void:
	var rd := RenderingServer.get_rendering_device()
	var lc = Engine.get_singleton("LuisaCompute")
	if frame == 1:
		var first := rd.texture_get_data(texture, 0)
		check(first.size() == SIZE * SIZE * 8 and _is_sky(_pixel(first, 2, 2)),
				"First inline read must see the initialized sky buffer")
	if frame >= 2 and frame < FRAMES - 2:
		# Reuse both scratch allocations across in-flight frames. The last
		# transform moves the entire triangle outside the camera frustum.
		if not check(rd.blas_build(blas) == OK, "BLAS rebuild failed"):
			return
		_build_tlas(rd, 4.0 if frame % 2 == 1 else 0.0)
	elif frame == FRAMES - 2:
		var moved := rd.texture_get_data(texture, 0)
		check(moved.size() == SIZE * SIZE * 8 and _is_sky(_pixel(moved, SIZE >> 1, SIZE >> 1)),
				"Inline traversal must see the last rebuilt TLAS")
		_build_tlas(rd, 0.0)
	elif frame == FRAMES - 1:
		# The initial zero upload must precede the callback's writes. A late
		# upload at readback would erase both the center hit and the sky.
		var zeros := PackedByteArray()
		zeros.resize(SIZE * SIZE * 8)
		var fresh := rd.texture_create(rd.texture_get_format(texture), RDTextureView.new(), [zeros])
		if not check(fresh.is_valid(), "Initialized storage texture creation failed"):
			return
		rd.free_rid(texture)
		texture = fresh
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


func _test_first_pt_frame() -> void:
	# Start with just one perspective viewport and an uninitialized Luisa
	# device. On the switch only the GI provider changes.
	var lc = Engine.get_singleton("LuisaCompute")
	var dlss := YutrelEnvironment.is_dlss_available()
	var world := World3D.new()
	var views: Array[SubViewport] = []
	var add_view := func(index: int) -> void:
		var view := SubViewport.new()
		view.world_3d = world
		view.size = Vector2i(257 + 8 * index, 159)
		view.use_hdr_2d = true
		view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
		root.add_child(view)
		RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
		var camera := Camera3D.new()
		camera.cull_mask = ((1 << 20) - 1) | (1 << (20 + index))
		view.add_child(camera)
		views.append(view)

	add_view.call(0)
	var env := YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_LUMEN
	env.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_DLSS if dlss else YutrelEnvironment.UPSCALER_MODE_OFF
	env.upscaler_quality = YutrelEnvironment.UPSCALER_QUALITY_QUALITY
	env.upscaler_dlss_ray_reconstruction = false
	env.pt_accumulate = false
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	views[0].add_child(env)
	var mat := StandardMaterial3D.new()
	mat.emission_enabled = true
	mat.emission = Color(1.0, 0.05, 0.03)
	mat.albedo_color = Color.BLACK
	var quad := MeshInstance3D.new()
	quad.mesh = QuadMesh.new()
	quad.material_override = mat
	quad.position.z = -2.0
	views[0].add_child(quad)
	for i in 2:
		await process_frame
		await RenderingServer.frame_post_draw
	check(not lc.is_initialized(), "Lumen should not initialize Luisa")
	env.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	var first := await _pt_probe(views[0], "First live Lumen to PT frame", 1)
	check(lc.is_initialized() and first.r > 0.05 and first.r > first.g,
			"First PT frame must initialize Luisa and preserve the emissive surface")

	if dlss and deep:
		# Five evaluations in one frame used to age a retired NGX context by
		# four frames before even submitting that frame. Avoid readbacks while
		# resizing all five views, then check each independent output.
		for i in range(1, 5):
			add_view.call(i)
		for step in 3:
			if step > 0:
				for view in views:
					view.size += Vector2i(2, 2)
			await process_frame
			await RenderingServer.frame_post_draw
		# Keep evaluating until the last retired contexts are eligible for
		# reclamation, without an intervening readback or device idle.
		for i in RenderingServer.get_rendering_device().get_frame_delay():
			await process_frame
			await RenderingServer.frame_post_draw
		for view in views:
			var color := await _pt_probe(view, "Concurrent DLSS resize", 0)
			check(color.r > 0.05 and color.r > color.g, "Each resized DLSS view must retain its PT output")
	for view in views:
		view.free()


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
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.exposure_multiplier = 1.0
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

	# Keep the blocker out of the raster pass. Its newly created mipped
	# texture must be ready when the first inline shadow query samples it.
	cutout_mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	cutout_mat.albedo_texture = ImageTexture.create_from_image(img)
	await process_frame
	await RenderingServer.frame_post_draw
	var fresh_img := view.get_texture().get_image()
	if check(fresh_img != null and not fresh_img.is_empty(), "Fresh shadow-only texture readback failed"):
		var open: Color = sample_patch.call(fresh_img, Vector3.ZERO)
		var ring: Color = sample_patch.call(fresh_img, Vector3(0.85, 0.0, 0.0))
		check(open.get_luminance() > ring.get_luminance() + 0.08, "First bindless read must see the cutout")

		# A transparent UINT image is incompatible with the material float
		# sampler. This slot must instead sample opaque white at the same UV.
		var integer_image := Image.create(1, 1, false, Image.FORMAT_RGBA16I)
		integer_image.fill(Color.TRANSPARENT)
		cutout_mat.albedo_texture = ImageTexture.create_from_image(integer_image)
		await process_frame
		await RenderingServer.frame_post_draw
		var fallback_img := view.get_texture().get_image()
		if check(fallback_img != null and not fallback_img.is_empty(), "Integer texture fallback readback failed"):
			var blocked: Color = sample_patch.call(fallback_img, Vector3.ZERO)
			check(blocked.get_luminance() + 0.08 < open.get_luminance(), "Unsupported bindless slot must sample white")
	cutout_mat.albedo_texture = cutout_tex
	cutout_mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON

	if deep:
		await _test_pt_churn(view, env, walls_mi, back_mat, sample_patch)
	view.queue_free()
	await process_frame
	await RenderingServer.frame_post_draw


func _test_pt_churn(view: SubViewport, env: YutrelEnvironment, walls_mi: MeshInstance3D, back_mat: StandardMaterial3D, sample_patch: Callable) -> void:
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
	var st := SurfaceTool.new()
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


func _pt_probe(view: SubViewport, label: String, frames := 3, max_sigma := INF) -> Color:
	for _i in frames:
		await process_frame
		await RenderingServer.frame_post_draw
	var image := view.get_texture().get_image()
	if not check(image != null and image.get_size() == view.size and image.get_format() in [
			Image.FORMAT_RGBH, Image.FORMAT_RGBAH, Image.FORMAT_RGBF, Image.FORMAT_RGBAF],
			"%s requires a linear HDR viewport" % label):
		return Color.BLACK
	# Check the whole frame, including silhouettes. Average a central patch so
	# stochastic paths exercise many independent pixel seeds on a flat surface.
	var patch := Rect2i(view.size / 2 - Vector2i(8, 8), Vector2i(16, 16))
	var total := Color(0, 0, 0, 0)
	var sum_sq := Vector3.ZERO
	for y in image.get_height():
		for x in image.get_width():
			var c := image.get_pixel(x, y)
			if not (is_finite(c.r) and is_finite(c.g) and is_finite(c.b)):
				check(false, "%s produced non-finite RGB at (%d, %d)" % [label, x, y])
				return Color.BLACK
			if patch.has_point(Vector2i(x, y)):
				total += c
				sum_sq += Vector3(c.r * c.r, c.g * c.g, c.b * c.b)
	var mean := total / float(patch.get_area())
	var variance := sum_sq / float(patch.get_area()) - Vector3(mean.r * mean.r, mean.g * mean.g, mean.b * mean.b)
	var sigma := sqrt(maxf(0.0, variance[variance.max_axis_index()]))
	print("PT %s rgb=%s max_sigma=%.5f" % [label, mean, sigma])
	check(sigma < max_sigma, "%s maximum RGB standard deviation %.5f exceeds %.5f" % [label, sigma, max_sigma])
	return mean


func _test_pt_materials() -> void:
	# Use the typed material outputs to exercise the real GBuffer encoders.
	# The model numbers match the Model enum above.
	var shader := YutrelShader.new()
	shader.code = """import yutrel_material;
public struct MaterialParams
{
	public int model = 1;
	public float albedo = 0.55;
	public float specular = 0.5;
	public float weight = 1.0;
	public float opacity = 1.0;
	public float scatter = 0.0;
	public float3 albedo_rgb = float3(1.0, 1.0, 1.0);
};
public SurfaceData evaluate_material(SurfaceInput input, MaterialParams p)
{
	if (p.model == 2)
	{
		SubsurfaceProfileSurface s = default_subsurface_profile(input);
		s.base_color = p.albedo * p.albedo_rgb;
		s.specular = p.specular;
		s.roughness = 0.75;
		s.secondary_roughness = 0.3;
		s.dual_lobe_weight = p.weight;
		s.subsurface_opacity = p.opacity;
		return s.to_surface_data();
	}
	if (p.model == 3)
	{
		EyeSurface s = default_eye(input);
		s.base_color = p.albedo;
		s.roughness = 0.3;
		s.iris_normal_ws = normalize(float3(0.9, 0, 0.45));
		s.iris_mask = p.weight;
		s.iris_distance = 0.3;
		return s.to_surface_data();
	}
	if (p.model == 4)
	{
		HairSurface s = default_hair(input);
		s.tangent_ws = float3(0, 1, 0);
		s.base_color = float3(0.55, 0.23, 0.08);
		s.specular = p.specular;
		s.scatter = p.scatter;
		s.backlit = p.weight;
		return s.to_surface_data();
	}
	if (p.model == 5)
	{
		ClothSurface s = default_cloth(input);
		s.base_color = 0.0;
		s.specular = 0.0;
		s.cloth_weight = p.weight;
		s.fuzz_color = float3(1, 0, 0);
		s.fuzz_roughness = 0.65;
		return s.to_surface_data();
	}
	if (p.model == 6)
	{
		ClearCoatSurface s = default_clear_coat(input);
		s.base_color = p.albedo;
		s.roughness = 0.75;
		s.clear_coat = p.weight;
		s.clear_coat_roughness = 0.3;
		s.clear_coat_normal_ws = input.normal_ws;
		return s.to_surface_data();
	}
	if (p.model == 7)
	{
		TwoSidedFoliageSurface s = default_two_sided_foliage(input);
		s.subsurface_color = float3(0.1, 0.8, 0.1);
		s.subsurface_opacity = p.opacity;
		return s.to_surface_data();
	}
	StandardSurface s = default_standard(input);
	s.base_color = p.albedo;
	s.roughness = 0.75;
	s.specular = p.specular;
	return s.to_surface_data();
}
"""
	if not check(shader.get_last_error().is_empty(), "PT material shader: " + shader.get_last_error()):
		return
	var view := SubViewport.new()
	view.size = Vector2i(SIZE, SIZE)
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)
	var env := YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	env.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env.sky_color = Color.BLACK
	env.sky_intensity = 0.0
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.exposure_multiplier = 1.0
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.output_debanding_enabled = false
	env.rtao_enabled = false
	env.rt_reflection_enabled = false
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	env.pt_max_bounces = 1
	env.pt_samples_per_pixel = 2
	env.pt_accumulate = false
	env.pt_firefly_clamp = 0.0
	view.add_child(env)
	var camera := Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 1.0
	camera.position.z = 3.0
	camera.far = 10.0
	view.add_child(camera)
	camera.make_current()
	var sun := DirectionalLight3D.new()
	sun.shadow_enabled = true
	sun.light_angular_distance = 0.0
	view.add_child(sun)
	var mat := YutrelMaterial.new()
	mat.shader = shader
	var profile := YutrelSubsurfaceProfile.new()
	profile.mean_free_path_color = Color(1.0, 0.2, 0.1)
	profile.mean_free_path_distance = 8.0
	mat.subsurface_profile = profile
	var receiver := MeshInstance3D.new()
	var quad := QuadMesh.new()
	quad.size = Vector2(2, 2)
	receiver.mesh = quad
	receiver.material_override = mat
	view.add_child(receiver)

	var standard := await _pt_probe(view, "Standard", 5)
	check(standard.r > 0.1, "Standard plane receives front lighting")
	mat.set_shader_parameter("model", Model.CLEAR_COAT)
	var coat := await _pt_probe(view, "ClearCoat")
	check(coat.r > standard.r + 0.1, "Smooth coat adds a distinct highlight over the same rough base")
	mat.set_shader_parameter("model", Model.CLOTH)
	receiver.rotation_degrees.y = 70.0
	var sheen := await _pt_probe(view, "Cloth grazing")
	check(sheen.r > 0.01 and maxf(sheen.g, sheen.b) < 0.001, "Only the red grazing sheen lights black cloth")
	receiver.rotation_degrees.y = 0.0

	mat.set_shader_parameter("model", Model.EYE)
	var cornea := await _pt_probe(view, "Eye cornea")
	sun.rotation_degrees.y = 65.0
	var iris := await _pt_probe(view, "Eye iris")
	mat.set_shader_parameter("weight", 0.0)
	var sclera := await _pt_probe(view, "Eye sclera")
	check(cornea.r > iris.r + 0.1 and iris.r > 1.35 * sclera.r and sclera.r > 0.01,
			"Eye has a frontal cornea highlight and a tilted iris brighter than the sclera under side light")

	sun.rotation_degrees.y = 0.0
	mat.set_shader_parameter("model", Model.HAIR)
	mat.set_shader_parameter("weight", 0.0)
	mat.set_shader_parameter("specular", 0.0)
	var trt := await _pt_probe(view, "Hair TRT")
	mat.set_shader_parameter("specular", 0.5)
	var reflected := await _pt_probe(view, "Hair R + TRT")
	mat.set_shader_parameter("scatter", 0.5)
	var scattered := await _pt_probe(view, "Hair multiple scattering")
	check(trt.r > trt.b + 0.005 and reflected.r > trt.r + 0.005 and scattered.r > reflected.r + 0.01,
			"Hair has colored internal reflection, cuticle reflection and multiple scattering")
	sun.rotation_degrees.y = 180.0
	var blocked := await _pt_probe(view, "Hair backlit disabled")
	mat.set_shader_parameter("weight", 1.0)
	var transmitted := await _pt_probe(view, "Hair TT")
	check(transmitted.r > blocked.r + 0.05, "Hair TT responds to backlit weight")
	mat.set_shader_parameter("model", Model.FOLIAGE)
	var leaf := await _pt_probe(view, "Foliage backlit")
	mat.set_shader_parameter("opacity", 0.0)
	var opaque := await _pt_probe(view, "Foliage transmission disabled")
	check(leaf.g > 0.1 and leaf.g > 3.0 * leaf.r and opaque.g < 0.001,
			"Backlit foliage transmits the specified green tint only with nonzero opacity")

	# With no analytical or sky illumination, this emitter can be reached
	# only by sampling a transmitted BSDF direction through the leaf.
	sun.hide()
	var emitter := MeshInstance3D.new()
	emitter.mesh = quad
	emitter.position.z = -0.1
	var glowing := StandardMaterial3D.new()
	glowing.albedo_color = Color.BLACK
	glowing.emission_enabled = true
	glowing.emission = Color.WHITE
	emitter.material_override = glowing
	view.add_child(emitter)
	mat.set_shader_parameter("opacity", 1.0)
	var indirect_leaf := await _pt_probe(view, "Foliage indirect transmission")
	check(indirect_leaf.g > 0.1 and indirect_leaf.g > 3.0 * indirect_leaf.r,
			"Transmitted foliage bounces reach the emissive surface behind the card")
	emitter.free()
	sun.show()
	sun.rotation_degrees.y = 0.0
	mat.set_shader_parameter("model", Model.SKIN)
	mat.set_shader_parameter("opacity", 0.0)
	var zero := await _pt_probe(view, "Skin zero opacity")
	check(absf(zero.r - standard.r) < 0.005, "Zero skin opacity restores the Standard lobe and diffuse response")
	mat.set_shader_parameter("opacity", 1.0)
	var secondary := await _pt_probe(view, "Skin secondary highlight")
	check(secondary.r > standard.r + 0.1, "Skin evaluates the sharp secondary GGX lobe at entry")
	mat.set_shader_parameter("specular", 0.0)
	var fallback := await _pt_probe(view, "Skin open plane")
	check(absf(fallback.r - 0.55) < 0.02, "Open skin with no back wall retains Lambert diffuse")
	# Even a back-facing sheet with the same profile cannot close another
	# instance's volume. The two sheets must not transmit through the gap.
	var unrelated := MeshInstance3D.new()
	unrelated.mesh = quad
	unrelated.material_override = mat
	unrelated.rotation_degrees.y = 180.0
	unrelated.position.z = -0.001
	view.add_child(unrelated)
	sun.rotation_degrees.y = 180.0
	var gap := await _pt_probe(view, "Unrelated back-facing skin")
	check(gap.get_luminance() < 0.001, "An overlapping mesh cannot serve as a skin exit")
	unrelated.free()
	sun.rotation_degrees.y = 0.0
	var slab := BoxMesh.new()
	slab.size = Vector3(2, 2, 0.06)
	receiver.mesh = slab
	env.pt_samples_per_pixel = 8
	env.pt_accumulate = true
	var front := await _pt_probe(view, "Skin closed front", 6)
	check(front.get_luminance() > 0.01, "Front-lit closed skin stays illuminated")
	sun.rotation_degrees.y = 180.0
	var warm := await _pt_probe(view, "Skin closed back", 6)
	check(warm.r > 0.01 and warm.r > 1.5 * maxf(warm.g, warm.b), "Backlit skin transports light through the red MFP")
	profile.mean_free_path_color = Color(0.1, 0.2, 1.0)
	var cool := await _pt_probe(view, "Skin profile revision", 6)
	check(cool.b > 0.01 and cool.b > 1.5 * maxf(cool.r, cool.g), "Live profile revision replaces red transport and history")

	# A nested standard material must not become an exit from the skin.
	sun.rotation_degrees.y = 0.0
	slab.size = Vector3(2, 2, 0.12)
	mat.set_shader_parameter("albedo", 1.0)
	var skin_albedo := Vector3(0.78, 0.56, 0.45)
	mat.set_shader_parameter("albedo_rgb", skin_albedo)
	profile.mean_free_path_color = Color(1.0, 0.57, 0.467)
	profile.mean_free_path_distance = 1.2
	var blocker := MeshInstance3D.new()
	var blocker_mesh := BoxMesh.new()
	blocker_mesh.size = Vector3(1.5, 1.5, 0.04)
	var blocker_mat := StandardMaterial3D.new()
	blocker_mat.albedo_color = Color.BLACK
	blocker.mesh = blocker_mesh
	blocker.material_override = blocker_mat
	blocker.position.z = -0.02
	view.add_child(blocker)
	var skin := await _pt_probe(view, "Skin front with internal blocker", 6)
	check(skin.r > skin.g * 1.15 and skin.g > skin.b * 1.05 and skin.r > 0.15,
			"Front-lit skin with an internal blocker must stay warm: %s" % skin)
	blocker.free()

	# Interactive PT delegates subsurface diffusion and backlit transmission to
	# SubsurfacePass, matching the engine's YutrelSubsurfaceProfile contract.
	env.pt_accumulate = false
	env.pt_samples_per_pixel = 1
	slab.size = Vector3(2, 2, 0.003)
	var previous_mfp_color := profile.mean_free_path_color
	var previous_tx_strength := profile.transmission_strength
	profile.mean_free_path_color = Color(1.0, 0.16, 0.08).linear_to_srgb()
	profile.transmission_strength = 0.0
	var thin_front := await _pt_probe(view, "Skin 3 mm front (1 spp)", 3, 0.035)
	var reflectance := Vector3(thin_front.r, thin_front.g, thin_front.b) / skin_albedo
	check(thin_front.r > 0.5 and reflectance.x > 0.95 * maxf(reflectance.y, reflectance.z) and thin_front.g > thin_front.b,
			"Front-lit thin skin must retain warm diffuse reflection: %s" % thin_front)
	sun.rotation_degrees.y = 180.0
	var thin_back_off := await _pt_probe(view, "Skin 3 mm back disabled (1 spp)", 2, 0.015)
	check(thin_back_off.get_luminance() < 0.001,
			"Interactive thin skin with transmission_strength=0 disables backlit glow: %s" % thin_back_off)
	profile.transmission_strength = 1.0
	var thin_back := await _pt_probe(view, "Skin 3 mm back (1 spp)", 3, 0.015)
	check(thin_back.r > 0.01 and thin_back.r > 1.8 * maxf(thin_back.g, thin_back.b),
			"Backlit thin skin must transmit red-tinted light: %s" % thin_back)
	profile.transmission_strength = previous_tx_strength
	profile.mean_free_path_color = previous_mfp_color
	sun.rotation_degrees.y = 0.0

	receiver.hide()
	await _test_pt_skinned_sss(view, env, camera, sun, mat)
	receiver.show()
	receiver.mesh = quad
	mat.set_shader_parameter("model", Model.STANDARD)
	mat.set_shader_parameter("specular", 0.0)
	if deep:
		await _test_pt_viewports(view, env, camera, sun, receiver)
	await _test_pt_lighting(view, env, sun)

	# Exercise accumulation replacement and viewport teardown under GPU
	# validation. A readback between draws would wait for the in-flight work.
	view.size = Vector2i(256, 192)
	env.pt_accumulate = true
	for _i in 3:
		await process_frame
		await RenderingServer.frame_post_draw
	env.pt_accumulate = false
	await process_frame
	await RenderingServer.frame_post_draw
	env.pt_accumulate = true
	for _i in 2:
		await process_frame
		await RenderingServer.frame_post_draw
	view.queue_free()
	await process_frame
	await RenderingServer.frame_post_draw


func _test_pt_skinned_sss(view: SubViewport, env: YutrelEnvironment, camera: Camera3D, sun: DirectionalLight3D, mat: YutrelMaterial) -> void:
	# A cutout ahead of the slab gives the skin a nonzero geometry index and
	# vertex offset in a mixed opaque/alpha-tested dynamic BLAS.
	var cutout := QuadMesh.new()
	cutout.size = Vector2(0.048, 0.048)
	cutout.center_offset.z = 0.01
	var hidden := YutrelMaterial.new()
	hidden.alpha_mode = YutrelMaterial.ALPHA_MODE_MASK
	hidden.alpha_cutoff = 1.0
	hidden.set_shader_parameter("base_color", Color(0, 0, 0, 0))
	# Each triangle spans 0.75 mm on both axes. Its unnormalized face
	# normal has squared length below 1e-12 even though it is nondegenerate.
	var slab := BoxMesh.new()
	slab.size = Vector3(0.048, 0.048, 0.012)
	slab.subdivide_width = 63
	slab.subdivide_height = 63
	slab.subdivide_depth = 15
	var mesh := ArrayMesh.new()
	mesh.add_blend_shape("size")
	mesh.blend_shape_mode = Mesh.BLEND_SHAPE_MODE_NORMALIZED
	for source: PrimitiveMesh in [cutout, slab]:
		var arrays := source.surface_get_arrays(0)
		var count: int = arrays[Mesh.ARRAY_VERTEX].size()
		var bones := PackedInt32Array()
		var weights := PackedFloat32Array()
		bones.resize(4 * count)
		weights.resize(4 * count)
		for i in count:
			weights[4 * i] = 1.0
		arrays[Mesh.ARRAY_BONES] = bones
		arrays[Mesh.ARRAY_WEIGHTS] = weights
		var shape := []
		shape.resize(Mesh.ARRAY_MAX)
		for channel in [Mesh.ARRAY_VERTEX, Mesh.ARRAY_NORMAL, Mesh.ARRAY_TANGENT]:
			shape[channel] = arrays[channel]
		mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays, [shape])
	var skeleton := Skeleton3D.new()
	skeleton.add_bone("root")
	skeleton.transform = Transform3D(Basis.from_scale(Vector3(-1, 1, 1)), Vector3(0.04, 0, 0.06))
	view.add_child(skeleton)
	var actor := MeshInstance3D.new()
	actor.mesh = mesh
	actor.set_surface_override_material(0, hidden)
	actor.set_surface_override_material(1, mat)
	skeleton.add_child(actor)
	actor.skeleton = actor.get_path_to(skeleton)
	actor.set_blend_shape_value(0, 0.25)

	# The two layer masks have distinct TLASes sharing the same dynamic BLAS.
	var previous_mask := camera.cull_mask
	camera.cull_mask = 1
	camera.size = 0.08
	env.pt_max_bounces = 3
	env.pt_samples_per_pixel = 1
	env.pt_accumulate = false
	mat.subsurface_profile.mean_free_path_distance = 0.12
	var rest := await _pt_probe(view, "Skinned rest pose")
	check(rest.get_luminance() < 0.001, "The rest pose must leave the center uncovered")
	camera.cull_mask = 3
	skeleton.set_bone_pose_position(0, Vector3(0.04, 0, 0))
	var front := await _pt_probe(view, "Skinned slab (1 spp)", 3, 0.25)
	check(front.r > front.g and front.g > front.b and front.r > 0.15,
			"The moved skinned slab receives warm diffuse light through the cutout")

	# A fallback to an open sheet would pass the front-light check but
	# transmit nothing from behind. Make the red mean free path longer
	# than the slab thickness while keeping green and blue much shorter.
	camera.cull_mask = 1
	sun.rotation_degrees.y = 180.0
	mat.subsurface_profile.mean_free_path_color = Color(1.0, 0.2, 0.1)
	mat.subsurface_profile.mean_free_path_distance = 2.4
	var previous_tx_strength := mat.subsurface_profile.transmission_strength
	mat.subsurface_profile.transmission_strength = 1.0
	# Alternate poses without readbacks so successive refits and ray queries
	# can overlap across in-flight frames, then sample the restored pose.
	for i in 6:
		skeleton.set_bone_pose_position(0, Vector3(0.04 if i % 2 == 1 else 0.0, 0, 0))
		await process_frame
		await RenderingServer.frame_post_draw
	var live_back := await _pt_probe(view, "Skinned backlit microtriangles (1 spp)", 0)
	check(live_back.r > 0.01 and live_back.r > 1.5 * maxf(live_back.g, live_back.b),
			"Interactive skin must retain wavelength-dependent transmission after a BLAS refit")
	mat.subsurface_profile.transmission_strength = previous_tx_strength
	env.pt_samples_per_pixel = 8
	env.pt_accumulate = true
	var back := await _pt_probe(view, "Skinned backlit microtriangles", 6)
	check(back.r > 0.01 and back.r > 1.5 * maxf(back.g, back.b),
			"Skinned exit geometry must transmit red light after a BLAS refit")
	# Reinterpreting the same vertex array as deltas enlarges the slab by
	# 25% without changing either the skeleton or the blend weights.
	mesh.blend_shape_mode = Mesh.BLEND_SHAPE_MODE_RELATIVE
	var resized := await _pt_probe(view, "Skinned relative blend shape", 4)
	check(resized.r > 0.01 and resized.r > 1.5 * maxf(resized.g, resized.b),
			"Raster and RT positions must agree after changing only the blend shape mode")
	skeleton.free()
	camera.cull_mask = previous_mask
	camera.size = 1.0
	env.pt_max_bounces = 1
	sun.rotation_degrees.y = 0.0


func _test_pt_viewports(view: SubViewport, env: YutrelEnvironment, camera: Camera3D, sun: DirectionalLight3D, receiver: MeshInstance3D) -> void:
	# Simultaneous views must retain their own targets, TLAS and bindless
	# images until the GPU completes both dispatches.
	var peer := SubViewport.new()
	peer.size = Vector2i(96, 64)
	peer.own_world_3d = true
	peer.use_hdr_2d = true
	peer.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(peer)
	RenderingServer.viewport_set_disable_2d(peer.get_viewport_rid(), true)
	sun.rotation_degrees.y = 45.0
	env.pt_samples_per_pixel = 1
	peer.add_child(env.duplicate())
	peer.add_child(camera.duplicate())
	peer.add_child(sun.duplicate())
	peer.add_child(receiver.duplicate())

	var blockers: Array[MeshInstance3D] = []
	for target: SubViewport in [view, peer]:
		var image := Image.create_empty(16, 16, false, Image.FORMAT_RGBA8)
		image.fill(Color(1, 1, 1, 0 if target == view else 1))
		var mask := StandardMaterial3D.new()
		mask.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA_SCISSOR
		mask.cull_mode = BaseMaterial3D.CULL_DISABLED
		mask.albedo_texture = ImageTexture.create_from_image(image)
		var blocker := MeshInstance3D.new()
		blocker.mesh = QuadMesh.new()
		blocker.material_override = mask
		blocker.position = Vector3(1, 0, 1)
		target.add_child(blocker)
		blockers.append(blocker)

	# Avoid readback between these frames. Replace targets and PT history
	# in one world while the other still dispatches every frame.
	for i in 6:
		view.size = Vector2i(64 + i * 8, 64)
		env.pt_accumulate = i % 2 == 0
		env.gi_mode = YutrelEnvironment.GI_MODE_LUMEN if i == 2 else YutrelEnvironment.GI_MODE_PATH_TRACING
		await process_frame
		await RenderingServer.frame_post_draw
	for i in 2:
		var a := await _pt_probe(view, "PT viewport A", 3)
		var b := await _pt_probe(peer, "PT viewport B", 0)
		var contrast := a.r - b.r if i == 0 else b.r - a.r
		check(contrast > 0.35, "Independent PT cutout shadows must follow their textures: A=%s B=%s" % [a, b])
		if i == 0:
			var temp := blockers[0].material_override
			blockers[0].material_override = blockers[1].material_override
			blockers[1].material_override = temp
	await process_frame
	await RenderingServer.frame_post_draw
	blockers[0].free()
	peer.free()
	view.size = Vector2i(SIZE, SIZE)
	env.pt_samples_per_pixel = 8
	env.pt_accumulate = true
	sun.rotation_degrees.y = 0.0


func _test_pt_lighting(view: SubViewport, env: YutrelEnvironment, sun: DirectionalLight3D) -> void:
	# The receiver is a white Lambertian with zero specular.
	sun.hide()
	var area := AreaLight3D.new()
	area.position.z = 2.0
	area.area_size = Vector2(2, 2)
	area.light_energy = 4.0
	area.area_range = 6.0
	area.area_attenuation = 2.0
	area.area_normalize_energy = true
	var tile := Image.create_empty(32, 32, false, Image.FORMAT_RGBA8)
	tile.fill(Color.GREEN)
	area.area_texture = ImageTexture.create_from_image(tile)
	view.add_child(area)
	var rect := await _pt_probe(view, "Textured AreaLight3D", 6)
	# Radiance is PI * energy / area, cancelling 1/PI for this unit-albedo
	# surface. Integrate the projected solid angle and apply the range cutoff.
	var a := 1.0 / sqrt(5.0)
	var expected := 4.0 * a * atan(a) * pow(1.0 - pow(2.0 / 6.0, 4), 2)
	check(absf(rect.g - expected) < 0.03 and maxf(rect.r, rect.b) < 0.001,
			"Textured area NEE retains the full projected solid angle without MIS attenuation")
	area.free()

	# A narrow +X cap stresses both CDF axes. A -90 degree rotation centers
	# it on the receiver normal. Lambert's integral of 33*cos^64 is 66/66.
	var pano := Image.create_empty(256, 128, false, Image.FORMAT_RGBAH)
	for y in pano.get_height():
		var sin_theta := sin(PI * (y + 0.5) / pano.get_height())
		for x in pano.get_width():
			var longitude := TAU * ((x + 0.5) / pano.get_width() - 0.5)
			var cap := 33.0 * pow(maxf(0.0, sin_theta * sin(longitude)), 64.0)
			pano.set_pixel(x, y, Color(cap, 0.0, 0.0))
	var hdri := ImageTexture.create_from_image(pano)
	env.sky_mode = YutrelEnvironment.SKY_MODE_HDRI
	env.sky_texture = hdri
	env.sky_intensity = 1.0
	env.sky_rotation = -90.0
	var bright := await _pt_probe(view, "Sky cap MIS", 6, 0.18)
	env.sky_rotation = 90.0
	var dark := await _pt_probe(view, "Sky cap rotated away", 6)
	check(absf(bright.r - 1.0) < 0.06 and dark.r < 0.005, "Rotated sky NEE and BSDF misses integrate the HDR cap once")
	pano.fill(Color(0.25, 0.5, 0.75))
	hdri.update(pano)
	var uniform := await _pt_probe(view, "Sky in-place update", 6)
	check(absf(uniform.r - 0.25) < 0.02 and absf(uniform.g - 0.5) < 0.02 and absf(uniform.b - 0.75) < 0.02,
			"Constant sky after an in-place HDRI update conserves diffuse energy")
	pano.fill(Color.BLACK)
	hdri.update(pano)
	check((await _pt_probe(view, "Black sky")).get_luminance() < 0.001, "Black sky has finite zero energy")

	env.sky_mode = YutrelEnvironment.SKY_MODE_ATMOSPHERE
	env.atmosphere_sun_disc_enabled = false
	sun.sky_mode = DirectionalLight3D.SKY_MODE_SKY_ONLY
	sun.rotation_degrees = Vector3(-60.0, 180.0, 0.0)
	sun.show()
	var atmosphere := await _pt_probe(view, "Atmosphere sky MIS", 6)
	check(atmosphere.get_luminance() > 0.001, "Atmospheric sky lights a diffuse receiver without analytical sun NEE")


func _test_pt_migrated_coverage_and_debug_views() -> void:
	var view := SubViewport.new()
	view.size = Vector2i(128, 96)
	view.own_world_3d = true
	view.use_hdr_2d = true
	view.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(view)
	RenderingServer.viewport_set_disable_2d(view.get_viewport_rid(), true)

	var camera := Camera3D.new()
	camera.projection = Camera3D.PROJECTION_ORTHOGONAL
	camera.size = 6.0
	view.add_child(camera)
	camera.make_current()

	var env := YutrelEnvironment.new()
	env.gi_mode = YutrelEnvironment.GI_MODE_PATH_TRACING
	env.sky_mode = YutrelEnvironment.SKY_MODE_CONSTANT_COLOR
	env.sky_intensity = 0.0
	env.grading_tone_mapping = YutrelEnvironment.TONE_MAPPING_NONE
	env.auto_exposure_enabled = false
	env.bloom_enabled = false
	env.output_debanding_enabled = false
	env.upscaler_mode = YutrelEnvironment.UPSCALER_MODE_OFF
	env.pt_max_bounces = 3
	env.pt_samples_per_pixel = 4
	env.pt_accumulate = true
	env.pt_firefly_clamp = 0.0
	view.add_child(env)

	var geometry := Node3D.new()
	view.add_child(geometry)

	var snap := func(frames := 3) -> Image:
		for _i in frames:
			await process_frame
			await RenderingServer.frame_post_draw
		return view.get_texture().get_image()

	var probe_pt := func(image: Image, point: Vector3, radius := 2) -> Color:
		var center := Vector2i(camera.unproject_position(point))
		var value := Color(0, 0, 0, 0)
		for y in range(-radius, radius + 1):
			for x in range(-radius, radius + 1):
				value += image.get_pixelv(center + Vector2i(x, y))
		return value / float((2 * radius + 1) ** 2)

	var add_quad := func(pos: Vector3, sz: Vector2, mat: Material) -> MeshInstance3D:
		var mi := MeshInstance3D.new()
		var q := QuadMesh.new()
		q.size = sz
		mi.mesh = q
		mi.material_override = mat
		mi.position = pos
		geometry.add_child(mi)
		return mi

	var check_rgb := func(actual: Color, expected: Color, msg: String, tol := 0.015) -> void:
		var delta := (Vector3(actual.r, actual.g, actual.b) - Vector3(expected.r, expected.g, expected.b)).abs()
		check(delta[delta.max_axis_index()] <= tol, "%s: got %s, expected %s" % [msg, actual, expected])

	# 1. Index/color/winding edge cases: non-indexed + >16-bit indexed BLAS surfaces, sRGB/linear vertex color, mirrored winding.
	var arr_mesh := ArrayMesh.new()
	var vcol_mat := StandardMaterial3D.new()
	vcol_mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	vcol_mat.vertex_color_use_as_albedo = true
	vcol_mat.vertex_color_is_srgb = true
	for surface in 2:
		var count := 3 if surface == 0 else 65539
		var verts := PackedVector3Array()
		var norms := PackedVector3Array()
		var cols := PackedColorArray()
		verts.resize(count)
		norms.resize(count)
		cols.resize(count)
		norms.fill(Vector3.BACK)
		cols.fill(Color(0.5, 0.25, 0.75))
		var x := -1.5 if surface == 0 else 1.5
		verts[count - 3] = Vector3(x - 1, -1, 0)
		verts[count - 2] = Vector3(x, 1, 0)
		verts[count - 1] = Vector3(x + 1, -1, 0)
		var arrays := []
		arrays.resize(Mesh.ARRAY_MAX)
		arrays[Mesh.ARRAY_VERTEX] = verts
		arrays[Mesh.ARRAY_NORMAL] = norms
		arrays[Mesh.ARRAY_COLOR] = cols
		if surface == 1:
			arrays[Mesh.ARRAY_INDEX] = PackedInt32Array([count - 3, count - 2, count - 1])
		arr_mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
	var tri_item := MeshInstance3D.new()
	tri_item.mesh = arr_mesh
	tri_item.material_override = vcol_mat
	tri_item.position = Vector3(0, 0, -4)
	geometry.add_child(tri_item)
	var srgb_img: Image = await snap.call(3)
	for x in [-1.5, 1.5]:
		var val: Color = probe_pt.call(srgb_img, Vector3(x, 0, -4))
		check(absf(val.r - 0.214) < 0.008 and absf(val.b - 0.523) < 0.01,
				"PT indexed/non-indexed >16-bit BLAS sRGB vertex color at x=%s: %s" % [x, val])
	vcol_mat.vertex_color_is_srgb = false
	check(absf((probe_pt.call(await snap.call(3), Vector3(1.5, 0, -4)) as Color).r - 0.5) < 0.008,
			"PT raw linear vertex colors follow material flag")
	tri_item.scale.x = -1.0
	tri_item.rotation.y = PI # Mirrored back face
	vcol_mat.cull_mode = BaseMaterial3D.CULL_BACK
	check((probe_pt.call(await snap.call(3), Vector3(-1.5, 0, -4)) as Color).r < 0.001,
			"PT mirrored CULL_BACK culls back face")
	vcol_mat.cull_mode = BaseMaterial3D.CULL_FRONT
	check((probe_pt.call(await snap.call(3), Vector3(-1.5, 0, -4)) as Color).r > 0.49,
			"PT mirrored CULL_FRONT exposes back face")
	vcol_mat.cull_mode = BaseMaterial3D.CULL_DISABLED
	check((probe_pt.call(await snap.call(3), Vector3(-1.5, 0, -4)) as Color).r > 0.49,
			"PT mirrored CULL_DISABLED reveals back face")
	tri_item.free()

	# 2. Translucent ray composition: stacked ALPHA_MODE_BLEND + BLEND_MODE_ADD / SUB / MUL.
	var point := Vector3(0, 0, -4)
	var back := YutrelMaterial.new()
	back.set_shader_parameter("shading_model", 1)
	back.set_shader_parameter("base_color", Color.BLUE)
	var back_mi: MeshInstance3D = add_quad.call(point + Vector3.FORWARD, Vector2(3, 3), back)
	var layer := YutrelMaterial.new()
	layer.set_shader_parameter("base_color", Color(0, 0, 0, 0.5))
	layer.set_shader_parameter("emissive_color", Color.GREEN)
	layer.set_shader_parameter("emissive_strength", 0.75)
	layer.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	var pane: MeshInstance3D = add_quad.call(point, Vector2(3, 3), layer)
	check_rgb.call(probe_pt.call(await snap.call(16), point, 4), Color(0, 0.375, 0.5),
			"PT half-alpha green emission over opaque blue", 0.04)
	var front_mat := YutrelMaterial.new()
	front_mat.set_shader_parameter("shading_model", 1)
	front_mat.set_shader_parameter("base_color", Color(1, 0, 0, 0.5))
	front_mat.alpha_mode = YutrelMaterial.ALPHA_MODE_BLEND
	var top_mi: MeshInstance3D = add_quad.call(point + Vector3.BACK, Vector2(3, 3), front_mat)
	check_rgb.call(probe_pt.call(await snap.call(16), point, 4), Color(0.5, 0.1875, 0.25),
			"PT stacked translucent layers", 0.04)
	top_mi.free()

	back.set_shader_parameter("base_color", Color(0.7, 0.7, 0.7))
	var bg := Color(0.7, 0.7, 0.7).srgb_to_linear()
	for mode in [YutrelMaterial.BLEND_MODE_ADD, YutrelMaterial.BLEND_MODE_SUB, YutrelMaterial.BLEND_MODE_MUL]:
		layer.blend_mode = mode
		layer.set_shader_parameter("base_color", Color(0, 1, 0, 0.5) if mode == YutrelMaterial.BLEND_MODE_MUL else Color(0, 0, 0, 0.5))
		var expected := bg
		match mode:
			YutrelMaterial.BLEND_MODE_ADD:
				expected.g += 0.375
			YutrelMaterial.BLEND_MODE_SUB:
				expected.g -= 0.375
			YutrelMaterial.BLEND_MODE_MUL:
				expected *= Color.WHITE.lerp(Color.GREEN, 0.5)
		check_rgb.call(probe_pt.call(await snap.call(8), point, 4), expected,
				"PT translucent blend mode %d" % mode, 0.025)
	pane.free()
	back_mi.free()

	# 3. Off-camera emitter behind camera frustum.
	var white_mat := StandardMaterial3D.new()
	white_mat.albedo_color = Color.WHITE
	white_mat.metallic_specular = 0.0
	var recv_mi: MeshInstance3D = add_quad.call(Vector3(0, 0, -6), Vector2(8, 5), white_mat)
	var emit_mat := StandardMaterial3D.new()
	emit_mat.albedo_color = Color.BLACK
	emit_mat.emission_enabled = true
	emit_mat.emission = Color.BLUE
	var behind_mi: MeshInstance3D = add_quad.call(Vector3(0, 0, 1), Vector2(3, 5), emit_mat)
	behind_mi.rotation.y = PI
	check(camera.is_position_behind(behind_mi.position), "PT emitter is behind the camera")
	var offscreen: Color = probe_pt.call(await snap.call(16), Vector3(0, 0, -6), 3)
	check(offscreen.b > 0.025 and offscreen.r < 0.002,
			"PT off-camera emitter behind camera illuminates receiver: %s" % offscreen)
	recv_mi.free()
	behind_mi.free()

	# 4. White furnace, progressive MSE reduction, and accumulation reset + DebugViewPass under GI_MODE_PATH_TRACING.
	env.sky_color = Color.WHITE
	env.sky_intensity = 1.0
	var empty_px: Color = (await snap.call(2)).get_pixel(64, 48)
	check(absf(empty_px.r - 1.0) < 0.003, "PT empty TLAS returns white sky: %s" % empty_px)
	camera.projection = Camera3D.PROJECTION_PERSPECTIVE
	var sph_mesh := SphereMesh.new()
	sph_mesh.radius = 0.85
	sph_mesh.height = 1.7
	var metal := StandardMaterial3D.new()
	metal.albedo_color = Color.WHITE
	metal.metallic = 1.0
	metal.roughness = 0.08
	var dielectric := StandardMaterial3D.new()
	dielectric.albedo_color = Color.WHITE
	dielectric.metallic_specular = 0.5
	dielectric.roughness = 0.3
	var left_sph := MeshInstance3D.new()
	left_sph.mesh = sph_mesh
	left_sph.material_override = metal
	left_sph.position = Vector3(-1.4, 0, -4)
	geometry.add_child(left_sph)
	var right_sph := MeshInstance3D.new()
	right_sph.mesh = sph_mesh
	right_sph.material_override = dielectric
	right_sph.position = Vector3(1.4, 0, -4)
	geometry.add_child(right_sph)

	env.pt_samples_per_pixel = 1
	var early_img: Image = await snap.call(2)
	var mid_img: Image = await snap.call(12)
	var conv_img: Image = await snap.call(48)
	var early_mse := 0.0
	var mid_mse := 0.0
	for y in view.size.y:
		for x in view.size.x:
			var ref_r := conv_img.get_pixel(x, y).r
			early_mse += (early_img.get_pixel(x, y).r - ref_r) ** 2
			mid_mse += (mid_img.get_pixel(x, y).r - ref_r) ** 2
	check(mid_mse < early_mse * 0.6, "PT progressive accumulation reduces MSE (%.4f -> %.4f)" % [early_mse, mid_mse])
	for sph in [left_sph, right_sph]:
		var fc: Color = probe_pt.call(conv_img, sph.position, 3)
		check(fc.r >= 0.96 and fc.r <= 1.03, "PT white furnace conserves energy at %s: %s" % [sph.position, fc])

	# Accumulation reset on material, camera, and transform edits.
	dielectric.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	dielectric.albedo_color = Color.BLUE
	var mat_edit: Color = probe_pt.call(await snap.call(2), right_sph.position)
	check(mat_edit.b > 0.98 and mat_edit.r < 0.01, "PT material edit immediately discards accumulated samples")
	var prev_px := Vector2i(camera.unproject_position(right_sph.position))
	camera.position.x += 3.5
	check((await snap.call(2)).get_pixelv(prev_px).r > 0.98, "PT camera move immediately resets accumulation")
	right_sph.position.x += 3.5
	var xform_px: Color = (await snap.call(2)).get_pixelv(prev_px)
	check(xform_px.r < 0.01 and xform_px.b > 0.98, "PT instance transform immediately resets accumulation")

	# 5. DebugViewTraits & DebugViewPass null-RID fallbacks under GI_MODE_PATH_TRACING + Viewport.debug_draw bridge.
	var vp_rid := view.get_viewport_rid()
	check(YutrelEnvironment.get_viewport_debug_view(vp_rid) == YutrelEnvironment.DEBUG_VIEW_FINAL,
			"Default viewport debug view is DEBUG_VIEW_FINAL")
	for dv in [
		YutrelEnvironment.DEBUG_VIEW_ALBEDO,
		YutrelEnvironment.DEBUG_VIEW_RTAO,
		YutrelEnvironment.DEBUG_VIEW_RT_REFLECTION,
		YutrelEnvironment.DEBUG_VIEW_RT_HIT_FACE,
		YutrelEnvironment.DEBUG_VIEW_LUMEN_OVERVIEW,
	]:
		YutrelEnvironment.set_viewport_debug_view(vp_rid, dv)
		check(YutrelEnvironment.get_viewport_debug_view(vp_rid) == dv, "Viewport debug view getter round-trips %d" % dv)
		var dv_img: Image = await snap.call(2)
		check(dv_img != null and not dv_img.is_empty(), "DebugView %d renders cleanly under GI_MODE_PATH_TRACING" % dv)
		if dv == YutrelEnvironment.DEBUG_VIEW_ALBEDO:
			var alb_px := dv_img.get_pixelv(prev_px)
			check(alb_px.b > 0.95 and alb_px.r < 0.02, "DEBUG_VIEW_ALBEDO reads GBuffer blue sphere under Luisa PT")
		elif dv == YutrelEnvironment.DEBUG_VIEW_RTAO:
			check(dv_img.get_pixelv(prev_px).r > 0.99, "DEBUG_VIEW_RTAO uses white null-RID fallback under Luisa PT")
		elif dv == YutrelEnvironment.DEBUG_VIEW_RT_REFLECTION:
			check(dv_img.get_pixelv(prev_px).r < 0.001, "DEBUG_VIEW_RT_REFLECTION uses transparent null-RID fallback under Luisa PT")
		elif dv == YutrelEnvironment.DEBUG_VIEW_LUMEN_OVERVIEW:
			check(dv_img.get_pixelv(prev_px).r == 0.0 and dv_img.get_pixelv(prev_px).b == 0.0,
					"Unhandled PROVIDER_VISUALIZE debug view clears black under Luisa PT")
	YutrelEnvironment.set_viewport_debug_view(vp_rid, YutrelEnvironment.DEBUG_VIEW_FINAL)
	view.debug_draw = Viewport.DEBUG_DRAW_UNSHADED
	var unshaded_px: Color = (await snap.call(2)).get_pixelv(prev_px)
	check(unshaded_px.b > 0.95 and unshaded_px.r < 0.02, "Viewport.DEBUG_DRAW_UNSHADED bridges to DEBUG_VIEW_ALBEDO")
	view.debug_draw = Viewport.DEBUG_DRAW_NORMAL_BUFFER
	var normal_px: Color = (await snap.call(2)).get_pixelv(prev_px)
	check(normal_px.b > 0.7, "Viewport.DEBUG_DRAW_NORMAL_BUFFER bridges to DEBUG_VIEW_WORLD_NORMAL")
	view.debug_draw = Viewport.DEBUG_DRAW_DISABLED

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
		await _test_first_pt_frame()
	if failures == 0:
		await _test_path_tracer_scene()
	if failures == 0:
		await _test_pt_materials()
	if failures == 0:
		await _test_pt_migrated_coverage_and_debug_views()

	if failures == 0:
		print("LUISA_COMPUTE PASS")
	else:
		print("LUISA_COMPUTE FAILURES=%d" % failures)
	quit(failures)
