"""hpl_formats: mesh payload, TGA, .mat files of both engine families."""
import os
import tempfile
import unittest
import xml.etree.ElementTree as ET

import numpy as np

from helpers import addon_module

hf = addon_module("hpl_formats")


class MeshTest(unittest.TestCase):
    def test_roundtrip(self):
        pos = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], np.float32)
        nrm = np.array([[0, 0, 1]] * 3, np.float32)
        uv = np.array([[0, 1], [1, 1], [0, 0]], np.float32)
        idx = np.array([0, 2, 1], np.uint32)
        data = hf.mesh_payload([("hpb_m_x.mat", 1, pos, nrm, uv, idx), ("wood.mat", 0, pos, nrm, uv, idx)])
        subs = hf.read_mesh_payload(data)
        self.assertEqual([s[0] for s in subs], ["hpb_m_x.mat", "wood.mat"])
        self.assertEqual(subs[0][1], 1)
        np.testing.assert_array_equal(subs[0][2], pos)
        np.testing.assert_array_equal(subs[1][4], uv)
        np.testing.assert_array_equal(subs[1][5], idx)
        self.assertEqual(len(data), 12 + 2 * (8 + 8 + 3 * 32 + 3 * 4) + len("hpb_m_x.mat") + len("wood.mat"))

    def test_fake_host_reader_agrees(self):
        import sys
        from helpers import TOOLS
        sys.path.insert(0, TOOLS)
        import fake_host
        pos = np.zeros((4, 3), np.float32)
        data = hf.mesh_payload([("a.mat", 0, pos, pos, np.zeros((4, 2), np.float32), np.array([0, 1, 2, 2, 3, 0], np.uint32))])
        subs = fake_host.read_mesh_payload(data)
        self.assertEqual((subs[0][0], len(subs[0][2]) // 3, len(subs[0][5])), ("a.mat", 4, 6))
        bad = hf.mesh_payload([("a.mat", 0, pos, pos, np.zeros((4, 2), np.float32), np.array([0, 1, 9], np.uint32))])
        with self.assertRaises(ValueError):
            fake_host.read_mesh_payload(bad)


class TgaTest(unittest.TestCase):
    def test_roundtrip_bottom_up(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "sub", "t.tga")
            rgba = bytes([255, 0, 0, 255, 0, 255, 0, 128])          # 2x1: red, half-transparent green
            hf.write_tga(p, 2, 1, rgba)
            data = open(p, "rb").read()
            self.assertEqual(data[2], 2)                             # uncompressed true colour
            self.assertEqual(data[16], 32)
            self.assertEqual(data[17] & 0x20, 0)                     # origin bottom-left, as Blender's pixels
            self.assertEqual(data[18:22], bytes([0, 0, 255, 255]))   # BGRA
            self.assertEqual(hf.read_tga(p), (2, 1, rgba))


class MaterialTest(unittest.TestCase):
    def test_hpl2_solid(self):
        x = ET.fromstring(hf.material_xml("hpl2", "d.tga", nmap="n.png"))
        self.assertEqual(x.find("Main").get("Type"), "SolidDiffuse")
        self.assertEqual(x.find("TextureUnits/Diffuse").get("File"), "d.tga")
        self.assertEqual(x.find("TextureUnits/NMap").get("File"), "n.png")
        names = [v.get("Name") for v in x.findall("SpecificVariables/Variable")]
        self.assertIn("HeightMapScale", names)

    def test_hpl2_translucent_and_alpha(self):
        x = ET.fromstring(hf.material_xml("hpl2", "d.tga", translucent=True))
        self.assertEqual((x.find("Main").get("Type"), x.find("Main").get("BlendMode")), ("Translucent", "Alpha"))
        x = ET.fromstring(hf.material_xml("hpl2", "d.tga", alpha_test=True))
        self.assertEqual(x.find("TextureUnits/Alpha").get("File"), "d.tga")

    def test_hpl1_types(self):
        t = lambda **kw: ET.fromstring(hf.material_xml("hpl1", "d.jpg", **kw)).find("Main").get("Type")
        self.assertEqual(t(), "Diffuse")
        self.assertEqual(t(nmap="n.tga"), "Bump")
        self.assertEqual(t(nmap="n.tga", specular="s.tga"), "BumpSpecular")
        self.assertEqual(t(translucent=True), "Alpha")

    def test_write_is_content_addressed(self):
        with tempfile.TemporaryDirectory() as d:
            xml = hf.material_xml("hpl2", "d.tga")
            a, new_a = hf.write_material(d, xml)
            b, new_b = hf.write_material(d, xml)
            self.assertEqual(a, b)
            self.assertTrue(new_a)
            self.assertFalse(new_b)
            self.assertTrue(a.startswith("hpb_m_") and a.endswith(".mat"))
            c, _ = hf.write_material(d, hf.material_xml("hpl2", "e.tga"))
            self.assertNotEqual(a, c)


if __name__ == "__main__":
    unittest.main()
