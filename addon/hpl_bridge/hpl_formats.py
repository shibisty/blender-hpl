"""Files and payloads for the HPL hosts: meshes (HPBM, from memory), HPL materials (.mat), TGA textures.

Without bpy: checked outside Blender (tests/unit/test_formats.py).
"""
import hashlib
import os
import struct

import numpy as np

MESH_MAGIC = 0x4D425048       # 'HPBM'
MESH_VERSION = 1

# material types: HPL1 (Penumbra) and HPL2 (Amnesia) name them differently
FAMILY = {"hpl1": "hpl1", "hpl2-tdd": "hpl2", "hpl2-amfp": "hpl2"}


def mesh_payload(subs):
    """subs: [(material file name, flags, pos float32[n,3], nrm float32[n,3], uv float32[n,2], idx uint32[m])].

    Layout (doc/protocol.md): u32 magic, version, submesh count; per submesh: u32 flags, u32 name length,
    name (utf-8), u32 vertex count, u32 index count, pos[3n], nrm[3n], uv[2n] float32, idx[m] uint32.
    Coordinates are the object's own (Blender local axes); the host applies the matrix of object.put."""
    out = [struct.pack("<3I", MESH_MAGIC, MESH_VERSION, len(subs))]
    for mat, flags, pos, nrm, uv, idx in subs:
        name = mat.encode("utf-8")
        n, m = len(pos), len(idx)
        out.append(struct.pack("<2I", int(flags), len(name)))
        out.append(name)
        out.append(struct.pack("<2I", n, m))
        out.append(np.ascontiguousarray(pos, np.float32).tobytes())
        out.append(np.ascontiguousarray(nrm, np.float32).tobytes())
        out.append(np.ascontiguousarray(uv, np.float32).tobytes())
        out.append(np.ascontiguousarray(idx, np.uint32).tobytes())
    return b"".join(out)


def read_mesh_payload(data):
    """Inverse of mesh_payload (tests, fake host)."""
    magic, ver, nsub = struct.unpack_from("<3I", data, 0)
    if magic != MESH_MAGIC or ver != MESH_VERSION:
        raise ValueError("bad mesh payload")
    off, subs = 12, []
    for _ in range(nsub):
        flags, ln = struct.unpack_from("<2I", data, off)
        off += 8
        name = data[off:off + ln].decode("utf-8")
        off += ln
        n, m = struct.unpack_from("<2I", data, off)
        off += 8
        pos = np.frombuffer(data, np.float32, n * 3, off).reshape(n, 3)
        off += n * 12
        nrm = np.frombuffer(data, np.float32, n * 3, off).reshape(n, 3)
        off += n * 12
        uv = np.frombuffer(data, np.float32, n * 2, off).reshape(n, 2)
        off += n * 8
        idx = np.frombuffer(data, np.uint32, m, off)
        off += m * 4
        subs.append((name, flags, pos, nrm, uv, idx))
    return subs


def write_tga(path, w, h, rgba):
    """Uncompressed 32-bit TGA, origin bottom-left: rows bottom-up, exactly Blender's pixel order.
    rgba: bytes w*h*4 (R, G, B, A)."""
    px = np.frombuffer(rgba, np.uint8).reshape(-1, 4)[:, [2, 1, 0, 3]]        # TGA stores BGRA
    hdr = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 8)    # 8 alpha bits, bottom-left
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(hdr)
        f.write(px.tobytes())
    os.replace(tmp, path)


def read_tga(path):
    """(w, h, rgba bytes bottom-up) of a file written by write_tga (tests)."""
    with open(path, "rb") as f:
        data = f.read()
    w, h = struct.unpack_from("<HH", data, 12)
    px = np.frombuffer(data, np.uint8, w * h * 4, 18).reshape(-1, 4)[:, [2, 1, 0, 3]]
    return w, h, px.tobytes()


def material_xml(family, diffuse, nmap=None, specular=None, translucent=False, alpha_test=False,
                 double_sided=False, height=None, height_scale=0.05):
    """HPL material file. family: "hpl1" (Penumbra types) or "hpl2" (Amnesia types)."""
    units = []

    def unit(kind, name):
        if name:
            units.append('    <%s File="%s" Mipmaps="true" Type="2D" Wrap="Repeat" Compress="false" '
                         'AnimMode="None" AnimFrameTime="1" />' % (kind, name))
    unit("Diffuse", diffuse)
    unit("NMap", nmap)
    unit("Specular", specular)
    if family == "hpl2":
        unit("Height", height)
        if alpha_test and not translucent:
            unit("Alpha", diffuse)              # alpha test of SolidDiffuse: the alpha of the diffuse image
        if translucent:
            main = '<Main Type="Translucent" PhysicsMaterial="Default" DepthTest="true" BlendMode="Alpha" />'
            variables = ['    <Variable Name="Refraction" Value="false" />']
        else:
            main = '<Main Type="SolidDiffuse" PhysicsMaterial="Default" DepthTest="true" />'
            variables = ['    <Variable Name="AlphaDissolveFilter" Value="false" />',
                         '    <Variable Name="HeightMapScale" Value="%g" />' % height_scale]
        body = ["<Material>", "  " + main, "  <TextureUnits>"] + units + ["  </TextureUnits>",
                "  <SpecificVariables>"] + variables + ["  </SpecificVariables>", "</Material>", ""]
    else:
        if translucent:
            kind = "Alpha"
        elif nmap and specular:
            kind = "BumpSpecular"
        elif nmap:
            kind = "Bump"
        elif specular:
            kind = "DiffuseSpecular"
        else:
            kind = "Diffuse"
        main = '<Main Type="%s" PhysicsMaterial="Default" UseAlpha="%s" DepthTest="True" />' % (
            kind, "True" if (alpha_test or translucent) else "False")
        body = ["<Material>", "  " + main, "  <TextureUnits>"] + units + ["  </TextureUnits>", "</Material>", ""]
    return "\n".join(body)


def write_material(folder, xml):
    """Content-addressed .mat in the scene folder; returns its file name (the host finds it by name)."""
    name = "hpb_m_" + hashlib.sha1(xml.encode("utf-8")).hexdigest()[:16] + ".mat"
    path = os.path.join(folder, name)
    new = not os.path.isfile(path)
    if new:
        os.makedirs(folder, exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(xml)
    return name, new


def solid_rgba(rgb_srgb8, size=4):
    r, g, b = rgb_srgb8
    return bytes([r, g, b, 255]) * (size * size)
