"""Material maps (spec/material-maps.md) through ctypes against the CLI-rendered shared fixture."""
import json
import os
import subprocess
import sys
from pathlib import Path
import unittest

from infinite_props import Program, DeclaredImage, ImageKind, ImageSource

FIXTURES = Path(os.environ["IPROP_FIXTURES"])
# Every image of the shared binding-maps fixture, in kind order: the kind, its
# name (CLI option, JSON and oracle file) and the fixture's output name. A new
# kind is one entry here and one name in ImageKind.
IMAGES = (
    (ImageKind.NORMAL, "normal", "relief"),
    (ImageKind.ROUGHNESS, "roughness", "gloss"),
    (ImageKind.METALLIC, "metallic", "metal"),
    (ImageKind.AO, "ao", "shade"),
    (ImageKind.EMISSION, "emission", "glow"),
    (ImageKind.TRANSMISSION, "transmission", "pane"),
    (ImageKind.SUBSURFACE, "subsurface", "flesh"),
    (ImageKind.THICKNESS, "thickness", "depth"),
    (ImageKind.CLEARCOAT, "clearcoat", "varnish"),
    (ImageKind.CLEARCOAT_ROUGHNESS, "clearcoat_roughness", "sheen"),
    (ImageKind.SPECULAR, "specular", "shine"),
    (ImageKind.ANISOTROPY, "anisotropy", "strands"),
)
MAPS = IMAGES[1:]  # every kind but the normal map


def oracle(name):
    return (FIXTURES / ("binding-maps." + name + ".rgba")).read_bytes()


def saved(prefix, name):
    return FIXTURES / (prefix + "-" + name + ".png")


def flags(prefix, entries):
    """CLI options that save the image of each entry to saved(prefix, name)."""
    return [value for _, name, _ in entries for value in ("--" + name.replace("_", "-") + "-output", saved(prefix, name))]


class MaterialMapTests(unittest.TestCase):
    def test_kinds_are_numbered_in_order_and_named_like_the_cli(self):
        self.assertEqual(list(ImageKind), [kind for kind, _, _ in IMAGES])
        for number, (kind, name, _) in enumerate(IMAGES, 1):
            self.assertEqual((int(kind), kind.name.lower()), (number, name))

    def test_every_image_matches_the_cli_in_kind_order(self):
        tags = [(index, kind, output) for index, (kind, _, output) in enumerate(IMAGES)]
        with Program(FIXTURES / "binding-maps.iprop") as program:
            # Declared out of order in the source; listed by kind.
            self.assertEqual(program.images, tuple(DeclaredImage(*tag) for tag in tags))
            result = program.generate(5)
            self.assertEqual(result.rgba, (FIXTURES / "binding-maps.rgba").read_bytes())
            self.assertEqual([(image.index, image.kind, image.name) for image in result.images], tags)
            for image, (kind, name, _) in zip(result.images, IMAGES):
                with self.subTest(kind=name):
                    self.assertIs(result.image_of(kind), image)
                    self.assertEqual(image.source, ImageSource.AUTHORED)
                    self.assertEqual((image.width, image.height, image.row_stride), (8, 4, 32))
                    self.assertEqual((image.pixel_format, image.alpha_mode, image.storage_origin),
                                     (result.pixel_format, 2, result.storage_origin))
                    self.assertEqual(image.rgba, oracle(name))
                    self.assertEqual(set(image.rgba[3::4]), {255})
            self.assertIs(result.normal, result.images[0])
            # The seed moves one roughness pixel; every other image stays.
            moved = program.generate(6)
            for kind, name, _ in IMAGES:
                with self.subTest(seed=6, kind=name):
                    self.assertEqual(moved.image_of(kind).rgba != result.image_of(kind).rgba, kind == ImageKind.ROUGHNESS)
            # An authored normal map wins over a derive request; the maps stay.
            self.assertEqual(program.generate(5, derive_normal=True).images, result.images)

    def test_a_program_without_maps_publishes_none(self):
        with Program(FIXTURES / "bindings.iprop") as program:
            self.assertEqual(program.images, ())
            self.assertEqual(program.generate(5).images, ())
            # A derived normal map is the only image such a program gets.
            derived = program.generate(5, derive_normal=True)
            self.assertEqual([image.kind for image in derived.images], [ImageKind.NORMAL])
            for kind, _, _ in MAPS:
                self.assertIsNone(derived.image_of(kind))

    def test_cli_writes_every_image(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest("Install the images extra to exercise Pillow and CLI export")
        run = lambda *arguments: subprocess.run([sys.executable, "-m", "infinite_props", *map(str, arguments)],
                                                capture_output=True, text=True)
        written = run(FIXTURES / "binding-maps.iprop", FIXTURES / "python-maps.png", "--seed", "5", *flags("python-maps", IMAGES))
        self.assertEqual(written.returncode, 0, written.stderr)
        self.assertEqual(json.loads(written.stdout)["images"],
                         [{"kind": name, "source": "authored", "name": output} for _, name, output in IMAGES])
        for _, name, _ in IMAGES:
            with self.subTest(kind=name), Image.open(saved("python-maps", name)) as image:
                self.assertEqual(image.tobytes(), oracle(name))
        # A map the program does not publish fails before anything is written.
        paths = [FIXTURES / "python-refused.png"] + [saved("python-refused", name) for _, name, _ in MAPS]
        for path in paths:
            path.unlink(missing_ok=True)
        refused = run(FIXTURES / "bindings.iprop", paths[0], "--seed", "5", *flags("python-refused", MAPS))
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn("publishes no " + MAPS[0][1] + " map", refused.stderr)
        self.assertEqual([path for path in paths if path.exists()], [])


if __name__ == "__main__":
    unittest.main()
