"""Blender (Z up, right-handed) -> HPL (Y up, right-handed, OpenGL): (x, y, z) -> (x, z, -y).

Both systems are right-handed, so the change is a rotation (-90° about X): no mirroring. Matrices keep the
object's own axes: world_hpl = P @ world_blender, so vertices go to the host in Blender's local coordinates and
a light's local -Z (where Blender and HPL spot lights both shine) stays its direction.
Matrices travel as 16 numbers, the rows of hpl::cMatrixf (column-vector convention, translation in the last column).
"""
import math


def vec(v):
    return [float(v[0]), float(v[2]), -float(v[1])]


def matrix(m):
    """mathutils.Matrix 4x4 (Blender world) -> 16 numbers, rows of P @ m (HPL world)."""
    r0, r1, r2, r3 = m[0], m[1], m[2], m[3]
    rows = (r0, r2, [-x for x in r1], r3)            # P: x' = x, y' = z, z' = -y
    return [float(x) for row in rows for x in row]


def camera_from_view(view_matrix, window_matrix, near, far):
    """HPL camera from Blender view and projection matrices (viewport or scene camera)."""
    inv = view_matrix.inverted()
    pos = inv.col[3].xyz
    fwd = -inv.col[2].xyz          # the Blender camera looks along -Z
    up = inv.col[1].xyz
    p11 = window_matrix[1][1]
    if window_matrix[3][3] != 0.0 or p11 == 0.0:
        return None                # orthographic view: HPL renders perspective only
    fov_y = math.degrees(2.0 * math.atan(1.0 / p11))
    return {"pos": vec(pos), "dir": vec(fwd.normalized()), "up": vec(up.normalized()),
            "fov": fov_y, "near": float(near), "far": float(far)}
