"""Small generated DDS fixtures for the optional MapNG material path."""
import json
import struct
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "loader"))
from compile_assembly import material_bank, to_dds
from kanto_materials import BC1, BC3, KANTO, ROAD, KantoMaterials


class KantoMaterialsTest(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "maps.zip"
        opaque = dict(alpha="opaque", wrap="repeat", doubleSided=False, texture="base.dds",
                      normal="normal.dds", nightEmissive="night.dds")
        cutout = dict(alpha="test", alphaRef=107, wrap="repeat", doubleSided=True, texture="leaf.dds")
        self.rows = [dict(opaque, material="lane"), dict(cutout, material="leaf_a")]
        self.registered = {}

    def catalog(self, truncate=False):
        with ZipFile(self.path, "w") as z:
            z.writestr("project/data/materials.json", json.dumps(self.rows))
            for name, fmt in (("base", BC1), ("normal", BC3), ("night", BC1), ("leaf", BC3)):
                pixels = bytes(range(24 if fmt == BC1 else 48))
                dds = to_dds(struct.pack("<5I", 4, 4, fmt, 0, 3) + pixels)[0]
                z.writestr("project/" + name + ".dds", dds[:-1] if truncate else dds)
        return KantoMaterials(self.path)

    def register(self, identity, raw, *, flags, tile):
        key = 0x80000001 + len(self.registered)
        dds, state = to_dds(raw)
        self.assertEqual(dds[128:], raw[20:])
        self.registered[key] = (dds, (*state[:2], flags, tile))
        return key

    def test_links_mips_cutouts_and_unrelated_rows(self):
        km = self.catalog()
        self.assertTrue(km.has("lane"))
        self.assertFalse(km.has("absent"))
        lane = km.register("lane", self.register)
        self.assertEqual(km.register("lane", self.register), lane)
        leaf = km.register("leaf_a", self.register)
        self.assertEqual(len(self.registered), 4)
        self.assertEqual(self.registered[lane][1], (0, 0, KANTO | ROAD | 1, 3))
        self.assertEqual(self.registered[leaf][1], (1, 0, KANTO | 3, 3))
        self.registered[1] = (b"", (0, 0, 3, 3))
        original = material_bank(self.registered, animations=[(3, [1, leaf])])
        result = km.apply(original)
        self.assertEqual(original[:216], result[:216])
        self.assertEqual(original[304:], result[304:])
        self.assertEqual(struct.unpack_from("<II", result, 216 + 20), (0, lane + 1))
        self.assertEqual(struct.unpack_from("<I", result, 216 + 52)[0], lane + 2)
        self.assertEqual(struct.unpack_from("<f", result, 216 + 68)[0], 1)
        self.assertEqual(km.report()["unused"], [])

    def test_missing_normal_and_truncated_mip_are_rejected(self):
        km = self.catalog()
        lane = km.register("lane", self.register)
        del self.registered[lane + 1]
        with self.assertRaises(ValueError):
            km.apply(material_bank(self.registered))
        with self.assertRaises(ValueError):
            self.catalog(truncate=True).raw("lane")

    def test_legacy_bank_is_byte_identical(self):
        bank = material_bank({1: (b"", (1, 0, 3, 3))})
        self.assertEqual(self.catalog().apply(bank), bank)


if __name__ == "__main__":
    unittest.main()
