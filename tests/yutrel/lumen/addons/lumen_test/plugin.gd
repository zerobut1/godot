@tool
extends EditorPlugin

const Samples = preload("res://samples.gd")
const VIEW_NAMES := [
	"Overview", "Surface Cache Albedo", "Surface Cache Normal", "Surface Cache Emissive",
	"Surface Cache Direct", "Surface Cache Indirect", "Surface Cache Final", "Mesh Cards",
	"Screen Probes", "Radiance Cache", "Short Range AO", "Reflections",
]

var view: SubViewport
var camera: Camera3D
var scene: Node3D
var sky: YutrelEnvironment
var popup: PopupMenu
var failures := 0


func _enter_tree() -> void:
	run.call_deferred()


func check(condition: bool, message: String) -> void:
	if not condition:
		failures += 1
		push_error(message)


func find_menu(node: Node) -> MenuButton:
	if node is MenuButton and node.text == "Yutrel":
		return node
	for child in node.get_children(true):
		var menu := find_menu(child)
		if menu:
			return menu
	return null


func snapshot(frames: int) -> Image:
	for i in frames:
		RenderingServer.force_draw()
		await get_tree().process_frame
	return view.get_texture().get_image()


func panel(image: Image, panel_name: String) -> Color:
	var mesh: MeshInstance3D = scene.get_node("Panels/" + panel_name)
	return Samples.probe(image, camera, mesh.global_position)


func debug_views() -> void:
	var overview: Image
	for id in range(23, 35):
		var index := popup.get_item_index(id)
		check(index >= 0, "Missing Lumen debug view %d" % id)
		if index < 0:
			continue
		check(popup.get_item_text(index) == VIEW_NAMES[id - 23] and popup.is_item_radio_checkable(index),
				"Mode %d menu label must be %s" % [id, VIEW_NAMES[id - 23]])
		popup.id_pressed.emit(id)
		var image := await snapshot(3)
		check(popup.is_item_checked(index) and not image.is_empty(), "Viewport readback for Lumen mode %d" % id)
		if image.is_empty():
			continue
		var receiver := Samples.probe(image, camera, Samples.RECEIVER)
		match id:
			23:
				overview = image
			24, 25, 29, 30:
				if id == 24:
					check(minf(receiver.r, minf(receiver.g, receiver.b)) > 0.9, "White receiver has a valid albedo card")
				if id == 29:
					var missing := receiver.r > 0.95 and (receiver.g > 0.95 or receiver.b > 0.95)
					check(Samples.red_bleed(receiver) and not missing, "Receiver has valid surface-cache lighting: %s" % receiver)
				if overview:
					var quadrant: Vector2i = {24: Vector2i.ZERO, 25: Vector2i.RIGHT,
							30: Vector2i.DOWN, 29: Vector2i.ONE}[id]
					var center := Samples.pixel(image, camera, Samples.RECEIVER)
					var half_pixel := (center + quadrant * image.get_size()) / 2
					var miniature := overview.get_pixelv(half_pixel)
					var full := image.get_pixelv(2 * half_pixel + Vector2i.ONE - quadrant * image.get_size())
					# Card allocation can refine the grid between views. Its hue identifies the card.
					if id == 30:
						miniature /= maxf(0.001, maxf(miniature.r, maxf(miniature.g, miniature.b)))
						full /= maxf(0.001, maxf(full.r, maxf(full.g, full.b)))
					check(absf(miniature.r - full.r) < 0.12 and absf(miniature.g - full.g) < 0.12
							and absf(miniature.b - full.b) < 0.12, "Overview quadrant agrees with mode %d" % id)
			33:
				var open := Samples.probe(image, camera, Samples.OPEN_FLOOR).get_luminance()
				var contact := Samples.crevice(image, camera)
				print("LUMEN EDITOR AO open=%.4f contact=%.4f" % [open, contact])
				check(open > 0.90 and contact < 0.85, "Short Range AO separates open floor and box contact")
			34:
				var mirror := panel(image, "Mirror")
				var rough := panel(image, "Rough")
				check(Samples.red_reflection(mirror) and maxf(rough.r, maxf(rough.g, rough.b)) < 0.02,
						"Reflections view shows the red mirror and clears untraced rough pixels: %s, %s" % [mirror, rough])


func disabled_views() -> void:
	sky.lumen_radiance_cache_enabled = false
	sky.lumen_short_range_ao_enabled = false
	sky.lumen_reflections_enabled = false
	for id in [32, 33, 34]:
		popup.id_pressed.emit(id)
		var image := await snapshot(2)
		if id == 33:
			check(Samples.crevice(image, camera) > 0.99, "Disabled AO has unit visibility at contact")
		else:
			var color := panel(image, "Mirror")
			check(color.r == 0 and color.g == 0 and color.b == 0, "Disabled view %d clears the mirror" % id)
	sky.lumen_radiance_cache_enabled = true
	sky.lumen_short_range_ao_enabled = true
	sky.lumen_reflections_enabled = true


func switch_modes() -> void:
	popup.id_pressed.emit(0)
	scene.get_node("Emitter").hide()
	for mode in [YutrelEnvironment.GI_MODE_DDGI, YutrelEnvironment.GI_MODE_OFF, YutrelEnvironment.GI_MODE_LUMEN]:
		sky.gi_mode = mode
		var image := await snapshot(20 if mode == YutrelEnvironment.GI_MODE_LUMEN else 3)
		var receiver := Samples.probe(image, camera, Samples.RECEIVER)
		if mode == YutrelEnvironment.GI_MODE_LUMEN:
			check(Samples.red_bleed(receiver), "Editor Lumen restores diffuse color bleeding")
		else:
			check(receiver.r < 0.03, "Editor clears previous indirect lighting in GI mode %d" % mode)
	scene.get_node("Emitter").show()
	var final := await snapshot(8)
	check(popup.is_item_checked(popup.get_item_index(0)) and Samples.red_reflection(panel(final, "Mirror")),
			"Final view recovers off-screen reflections after switching GI modes")


func run() -> void:
	for i in 35:
		await get_tree().process_frame
	EditorInterface.open_scene_from_path("res://editor_scene.tscn")
	EditorInterface.set_main_screen_editor("3D")
	await get_tree().process_frame
	scene = EditorInterface.get_edited_scene_root() as Node3D
	view = EditorInterface.get_editor_viewport_3d()
	var menu := find_menu(view.get_parent().get_parent())
	if not menu or not scene:
		check(false, "Lumen editor viewport is unavailable")
		print("LUMEN EDITOR FAIL")
		get_tree().quit(failures)
		return
	EditorInterface.get_selection().clear()
	camera = view.get_camera_3d()
	var framing: Camera3D = scene.get_node("Camera")
	camera.global_transform = framing.global_transform
	camera.set_orthogonal(maxf(framing.size, 8.0 / view.get_visible_rect().size.aspect()), framing.near, framing.far)
	camera.cull_mask = (1 << 20) - 1
	view.use_hdr_2d = true
	sky = scene.get_node("Sky")
	popup = menu.get_popup()
	popup.id_pressed.emit(0)
	scene.get_node("Emitter").hide()
	var diffuse := await snapshot(24)
	check(Samples.red_bleed(Samples.probe(diffuse, camera, Samples.RECEIVER)), "Final shows red bounce on the white receiver")
	scene.get_node("Emitter").show()
	var lit := await snapshot(16)
	check(camera.is_position_behind(scene.get_node("Emitter").global_position) and Samples.red_reflection(panel(lit, "Mirror")),
			"Final mirror reflects the emitter behind the editor camera")
	await debug_views()
	await disabled_views()
	await switch_modes()
	print("LUMEN EDITOR PASS" if failures == 0 else "LUMEN EDITOR FAIL")
	get_tree().quit(failures)
