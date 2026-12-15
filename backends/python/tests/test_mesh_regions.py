"""HostMesh regions (spec format §37) through ctypes on the shared binding-mesh fixture."""
import os
from pathlib import Path
import unittest

from infinite_props import (Program, ImageKind, IpropError, HostMesh, HostMeshRegion, MeshContract, MeshRegionInfo,
                            MeshDraw)

FIXTURES = Path(os.environ["IPROP_FIXTURES"])
CANVAS = (0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1)


def quad(x0, x1):
    """Global UVs of two triangles over u in [x0, x1]."""
    return [x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1]


def host_mesh(regions=("left", "right"), right=(0.5, 1)):
    return HostMesh(list(range(12)), quad(0, 0.5) + quad(*right),
                [HostMeshRegion(name, (2 * i, 2 * i + 1), CANVAS) for i, name in enumerate(("left", "right")) if name in regions])


class MeshRegionTests(unittest.TestCase):
    def test_the_contract_lists_regions_and_draws_in_source_order(self):
        with Program(FIXTURES / "binding-mesh.iprop") as program:
            self.assertEqual(program.mesh, MeshContract(
                (MeshRegionInfo("left", False), MeshRegionInfo("right", True)),
                (MeshDraw(0, 0, 0), MeshDraw(1, 2, 2))))
        with Program(FIXTURES / "bindings.iprop") as program:
            self.assertIsNone(program.mesh)

    def test_each_region_paints_its_half_of_the_image_and_the_map(self):
        with Program(FIXTURES / "binding-mesh.iprop") as program:
            result = program.generate(3, mesh=host_mesh())
            rough = result.image_of(ImageKind.ROUGHNESS)
            self.assertEqual((result.width, result.height), (8, 4))
            for y in range(4):
                for x in range(8):
                    at = (y * 8 + x) * 4
                    self.assertEqual(result.rgba[at:at + 4], bytes((255, 0, 0, 255) if x < 4 else (0, 255, 0, 255)))
                    self.assertEqual(rough.rgba[at:at + 4], bytes((0x40,) * 3 + (255,) if x < 4 else (255,) * 4))
            half = program.generate(mesh=host_mesh(regions=("left",)), derive_normal=True)
            self.assertEqual((half.rgba[3], half.rgba[(8 + 6) * 4 + 3]), (255, 0))
            self.assertIsNotNone(half.normal)

    def test_mesh_errors_are_argument_errors(self):
        with Program(FIXTURES / "binding-mesh.iprop") as program:
            for mesh, message in ((None, "mesh region 'left' is required but was not supplied"),
                                  (host_mesh(right=(0, 0.5)), "cover the same atlas texel")):
                with self.subTest(message=message), self.assertRaises(IpropError) as caught:
                    program.generate(mesh=mesh)
                self.assertIn(message, str(caught.exception))
                self.assertEqual((caught.exception.reason, caught.exception.stage), (4000, 3))
            with self.assertRaises(ValueError):
                program.generate(mesh=HostMesh([0, 1, 2], [0, 0]))
            with self.assertRaises(TypeError):
                program.generate(mesh=[0, 1, 2])
        with Program(FIXTURES / "bindings.iprop") as program, self.assertRaises(IpropError) as caught:
            program.generate(mesh=host_mesh())
        self.assertIn("does not enable mesh_regions", str(caught.exception))


if __name__ == "__main__":
    unittest.main()
