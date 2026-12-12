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
		print("LUISA_COMPUTE PASS")
	else:
		print("LUISA_COMPUTE FAILURES=%d" % failures)
	quit(failures)
