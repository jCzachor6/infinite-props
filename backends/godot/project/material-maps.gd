# Material maps (spec/material-maps.md) through IpropAsset against the
# CLI-rendered shared fixture.
#
# Usage (headless):
#   godot --headless --path . --script res://material-maps.gd -- <binding-fixtures-dir>
extends SceneTree

# The image kinds of the shared fixture in kind order: the IpropAsset
# constant, the kind name (IMAGE_<NAME> and the oracle
# binding-maps.<name>.rgba) and the fixture's output name. A new kind is one
# more entry.
const KINDS := [
	[IpropAsset.IMAGE_NORMAL, "normal", "relief"],
	[IpropAsset.IMAGE_ROUGHNESS, "roughness", "gloss"],
	[IpropAsset.IMAGE_METALLIC, "metallic", "metal"],
	[IpropAsset.IMAGE_AO, "ao", "shade"],
	[IpropAsset.IMAGE_EMISSION, "emission", "glow"],
	[IpropAsset.IMAGE_TRANSMISSION, "transmission", "pane"],
	[IpropAsset.IMAGE_SUBSURFACE, "subsurface", "flesh"],
	[IpropAsset.IMAGE_THICKNESS, "thickness", "depth"],
	[IpropAsset.IMAGE_CLEARCOAT, "clearcoat", "varnish"],
	[IpropAsset.IMAGE_CLEARCOAT_ROUGHNESS, "clearcoat_roughness", "sheen"],
	[IpropAsset.IMAGE_SPECULAR, "specular", "shine"],
	[IpropAsset.IMAGE_ANISOTROPY, "anisotropy", "strands"],
]

var failures := 0

func demand(condition: bool, message: String) -> void:
	if not condition:
		printerr("FAIL ", message)
		failures += 1

func opaque(image: Image) -> bool:
	var data := image.get_data()
	for i in range(3, data.size(), 4):
		if data[i] != 255:
			return false
	return true

func _init() -> void:
	var args := OS.get_cmdline_user_args()
	if args.size() != 1:
		printerr("usage: godot --headless --script material-maps.gd -- <binding-fixtures-dir>")
		quit(2)
		return
	var fixtures: String = args[0]
	var count := KINDS.size()
	# Kinds are numbered from 1 in kind order and bound as IMAGE_<NAME>.
	for i in count:
		demand(KINDS[i][0] == i + 1 and ClassDB.class_get_integer_constant("IpropAsset", "IMAGE_" + KINDS[i][1].to_upper()) == KINDS[i][0], "the constant of the " + KINDS[i][1] + " kind")

	var asset := IpropAsset.new()
	demand(asset.load_file(fixtures.path_join("binding-maps.iprop")) == OK, "load binding-maps")
	# Declared out of order in the source; listed by kind.
	var declared: Array = asset.declared_images
	demand(declared.size() == count, "every kind declared")
	for i in range(min(declared.size(), count)):
		demand(declared[i].index == i and declared[i].kind == KINDS[i][0] and declared[i].name == KINDS[i][2], "declared " + KINDS[i][1] + " image")
	demand(asset.images.is_empty() and asset.get_image(IpropAsset.IMAGE_NORMAL) == null, "no image before a generation")
	var image := asset.generate(5)
	demand(image != null and image.get_data() == FileAccess.get_file_as_bytes(fixtures.path_join("binding-maps.rgba")), "native RGBA oracle")
	var images: Array = asset.images
	demand(images.size() == count, "every kind published")
	var expected := []
	for i in range(min(images.size(), count)):
		var entry: Dictionary = images[i]
		var label: String = "the " + KINDS[i][1] + " image"
		demand(entry.index == i and entry.kind == KINDS[i][0] and entry.source == IpropAsset.SOURCE_AUTHORED and entry.name == KINDS[i][2], "tags of " + label)
		var picture: Image = entry.image
		demand(picture.get_size() == Vector2i(8, 4) and picture.get_format() == Image.FORMAT_RGBA8, "layout of " + label)
		var oracle := FileAccess.get_file_as_bytes(fixtures.path_join("binding-maps." + KINDS[i][1] + ".rgba"))
		demand(picture.get_data() == oracle and opaque(picture), "native oracle of " + label)
		demand(asset.get_image(KINDS[i][0]) == picture, "get_image of " + label)
		expected.append(oracle)
	if failures > 0:
		quit(1)
		return
	demand(asset.normal_image == images[0].image, "the normal map comes first")
	for kind in [0, count + 1, -1]:
		demand(asset.get_image(kind) == null, "no image of kind %d" % kind)

	# The seed moves one roughness pixel and nothing else; returned images keep their bytes.
	demand(asset.generate(6) != null and asset.images.size() == count, "generation at another seed")
	for i in range(min(asset.images.size(), count)):
		var moved: bool = asset.images[i].image.get_data() != expected[i]
		demand(moved == (KINDS[i][0] == IpropAsset.IMAGE_ROUGHNESS), "the seed and the " + KINDS[i][1] + " image")
		demand(images[i].image.get_data() == expected[i], "the earlier " + KINDS[i][1] + " image keeps its bytes")
	# A size override scales every image with the main one.
	demand(asset.generate(5, 16, 8) != null and asset.images.size() == count, "scaled generation")
	for entry in asset.images:
		demand(entry.image.get_size() == Vector2i(16, 8), "scaled image of kind %d" % entry.kind)
	# An authored normal map wins over a derive request; the maps stay.
	asset.derive_normal = true
	demand(asset.generate(5) != null and asset.images.size() == count, "generation with a derive request")
	for i in range(min(asset.images.size(), count)):
		var entry: Dictionary = asset.images[i]
		demand(entry.kind == KINDS[i][0] and entry.source == IpropAsset.SOURCE_AUTHORED and entry.image.get_data() == expected[i], "a derive request keeps the " + KINDS[i][1] + " image")
	# The bytes survive a GPU texture upload unchanged.
	for i in range(min(asset.images.size(), count)):
		var stored := ImageTexture.create_from_image(asset.images[i].image).get_image()
		demand(stored != null and stored.get_data() == expected[i], "GPU texture readback of the " + KINDS[i][1] + " image")

	# A program without maps publishes none; a derived normal map is found by kind too.
	var plain := IpropAsset.new()
	demand(plain.load_file(fixtures.path_join("bindings.iprop")) == OK, "load bindings")
	demand(plain.declared_images.is_empty(), "no declared image")
	demand(plain.generate(5) != null and plain.images.is_empty(), "no published image")
	for entry in KINDS:
		demand(plain.get_image(entry[0]) == null, "no " + entry[1] + " image without maps")
	plain.derive_normal = true
	demand(plain.generate(5) != null and plain.images.size() == 1 and plain.normal_image != null and plain.get_image(IpropAsset.IMAGE_NORMAL) == plain.normal_image, "a derived normal map by kind")
	demand(plain.get_image(IpropAsset.IMAGE_ROUGHNESS) == null, "a derived normal map brings no material map")

	if failures == 0:
		print("Godot material maps: PASS every kind against the CLI in kind order, declarations, lookups and GPU texture readback")
	quit(1 if failures > 0 else 0)
