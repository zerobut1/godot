@tool
extends RefCounted

const RECEIVER := Vector3(2.65, -0.1, -1.8)
const OPEN_FLOOR := Vector3(2.7, -1.1, 2.1)
# Floor point on the front edge of the contact box.
const BOX_FOOT := Vector3(-1.55, -1.1, 2.1)


static func pixel(image: Image, camera: Camera3D, point: Vector3) -> Vector2i:
	var uv := camera.unproject_position(point) / camera.get_viewport().get_visible_rect().size
	return Vector2i(uv * Vector2(image.get_size()))


static func mean(image: Image, center: Vector2i, radius := Vector2i(2, 2)) -> Color:
	var region := Rect2i(center - radius, 2 * radius + Vector2i.ONE)
	if not Rect2i(Vector2i.ZERO, image.get_size()).encloses(region):
		push_error("Lumen sample %s is outside the %s readback" % [region, image.get_size()])
		return Color(NAN, NAN, NAN)
	var total := Color(0, 0, 0, 0)
	for y in range(region.position.y, region.end.y):
		for x in range(region.position.x, region.end.x):
			total += image.get_pixel(x, y)
	return total / float(region.get_area())


static func probe(image: Image, camera: Camera3D, point: Vector3) -> Color:
	return mean(image, pixel(image, camera, point))


static func crevice(image: Image, camera: Camera3D) -> float:
	# Only the two floor rows just below the silhouette, at either viewport resolution.
	var center := pixel(image, camera, BOX_FOOT)
	var top := mean(image, center + Vector2i.DOWN, Vector2i(4, 0))
	var bottom := mean(image, center + 2 * Vector2i.DOWN, Vector2i(4, 0))
	return (top.get_luminance() + bottom.get_luminance()) * 0.5


static func red_bleed(color: Color) -> bool:
	return color.r > 0.03 and color.r > 1.8 * maxf(color.g, color.b)


static func red_reflection(color: Color) -> bool:
	return color.r > 0.3 and color.r > maxf(color.g, color.b) + 0.15
