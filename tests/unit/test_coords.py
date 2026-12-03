"""coords: Blender (Z up) -> HPL (Y up), both right-handed: a rotation, no mirroring."""
import math
import unittest

from helpers import addon_module

coords = addon_module("coords")


class M:
    """A tiny stand-in for mathutils.Matrix rows (m[i] -> row i)."""

    def __init__(self, rows):
        self.rows = rows

    def __getitem__(self, i):
        return self.rows[i]


def mul(m16, v):
    x, y, z = v
    return [m16[r * 4] * x + m16[r * 4 + 1] * y + m16[r * 4 + 2] * z + m16[r * 4 + 3] for r in range(3)]


class CoordsTest(unittest.TestCase):
    def test_vec(self):
        self.assertEqual(coords.vec((1, 2, 3)), [1.0, 3.0, -2.0])

    def test_matrix_maps_points_like_vec(self):
        # Blender world: rotate 90° about Z, then move by (1, 2, 3)
        c, s = 0.0, 1.0
        m = M([[c, -s, 0, 1], [s, c, 0, 2], [0, 0, 1, 3], [0, 0, 0, 1]])
        m16 = coords.matrix(m)
        local = (0.5, -0.25, 2.0)
        world_bl = [m[r][0] * local[0] + m[r][1] * local[1] + m[r][2] * local[2] + m[r][3] for r in range(3)]
        for a, b in zip(mul(m16, local), coords.vec(world_bl)):
            self.assertAlmostEqual(a, b, places=6)
        self.assertEqual(m16[12:], [0.0, 0.0, 0.0, 1.0])

    def test_rotation_is_proper(self):
        m16 = coords.matrix(M([[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]))
        r = [[m16[i * 4 + j] for j in range(3)] for i in range(3)]
        det = (r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0])
               + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]))
        self.assertAlmostEqual(det, 1.0)            # no mirroring: the triangle winding only follows glFrontFace

    def test_blender_up_is_hpl_up(self):
        self.assertEqual(coords.vec((0, 0, 1)), [0.0, 1.0, -0.0])
        self.assertEqual(coords.vec((0, 1, 0)), [0.0, 0.0, -1.0])   # Blender forward (+Y) -> HPL -Z


if __name__ == "__main__":
    unittest.main()
