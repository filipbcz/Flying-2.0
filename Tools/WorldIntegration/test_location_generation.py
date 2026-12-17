"""Offline tests for the flight location worker. Never contact an external service."""

import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
from xml.etree import ElementTree

import cz_sources as cz
import numpy as np
from location_repository import SEED, read, save
from prepare_location import notify
from runway_scene import mesh


class LocationTests(unittest.TestCase):
    def test_scene_job_uses_its_own_geometry_and_cache(self):
        with tempfile.TemporaryDirectory() as tmp:
            job = Path(tmp) / "scene.json"
            save(job, {"west": -510000, "north": -1100000,
                       "strips": [{"axis": [[-505000, -1105000], [-505500, -1105000]], "width": 20}]})
            check = """
import flight_region as region
import sys
assert 'fetch_lkctre_region' not in sys.modules
assert region.tile_origin('44') == (-502000, -1108000)
assert region.WORK == region.JOB.parent / 'work'
assert region.CACHE == region.JOB.parent / 'tiles'
assert region.AIRFIELD.bounds == (-505514, -1105014, -504986, -1104986)
"""
            subprocess.run([sys.executable, "-c", check], check=True,
                           cwd=Path(__file__).parent, env=dict(os.environ, FLYING_SCENE_JOB=str(job)))

    def test_seed(self):
        index = read(SEED)
        codes = [p["id"] for p in index["locations"]]
        self.assertEqual(len(set(codes)), len(codes))
        self.assertTrue({"LKCTRE", "LKMK", "LKUO", "LKPR"} <= set(codes))
        self.assertFalse(any(x["package"] for x in index["locations"]))
        self.assertFalse(index["packages"])
        self.assertFalse(index["tiles"])

    def test_atomic_index(self):
        with tempfile.TemporaryDirectory() as tmp:
            index = Path(tmp) / "flight.json"
            save(index, {"name": "Čáslav"})
            self.assertIn("Čáslav", index.read_text(encoding="utf-8"))
            with self.assertRaises(ValueError):
                save(index, {"height": float("nan")})
            self.assertEqual(read(index), {"name": "Čáslav"})

    def test_full_source_set(self):
        tasks = list(cz.jobs(Path("flight"), -601000, -1100000))
        self.assertEqual(400, len({path for path, _ in tasks}))
        self.assertTrue(all(url.startswith("https://") for _, url in tasks))
        self.assertTrue(
            all(
                "-601000%2C-1102000%2C-599000%2C-1100000" in url
                for path, url in tasks
                if path.parent.name == "00"
            )
        )

    def test_source_cache(self):
        with tempfile.TemporaryDirectory() as tmp:
            dst = Path(tmp) / "ortofoto.jpg"
            payload = b"\xff\xd8image"
            with patch.object(cz, "read_page", return_value=payload) as reader:
                for _ in range(2):
                    cz.fetch((dst, "https://example.invalid"))
                self.assertEqual(reader.call_count, 1)
                dst.write_bytes(b"corrupt")
                cz.fetch((dst, "https://example.invalid"))
                self.assertEqual(reader.call_count, 2)
                self.assertEqual(
                    read(dst.with_name(dst.name + ".source"))["sha256"],
                    hashlib.sha256(payload).hexdigest(),
                )

    def test_vector_paging(self):
        def page(i, more):
            return json.dumps(
                {
                    "type": "FeatureCollection",
                    "features": [{"id": i}],
                    "exceededTransferLimit": more,
                }
            ).encode()

        with patch.object(cz, "read_page", side_effect=[page(1, True), page(2, False)]):
            obj = json.loads(cz.vector_pages("url", page(1, True)))
            self.assertEqual([x["id"] for x in obj["features"]], [1, 2])
        with (
            patch.object(cz, "read_page", side_effect=[page(1, True), page(1, False)]),
            self.assertRaises(ValueError),
        ):
            cz.vector_pages("url", page(1, True))

    def test_building_paging(self):
        data = b'<FeatureCollection xmlns="http://www.opengis.net/wfs/2.0" numberMatched="2" numberReturned="1" next="untrusted"><member/></FeatureCollection>'
        with patch.object(cz, "read_page", return_value=data) as reader:
            root = ElementTree.fromstring(cz.building_pages("service", data))
            self.assertEqual(len(root), 2)
            self.assertNotIn("next", root.attrib)
            self.assertTrue(reader.call_args.args[0].startswith("service&startIndex=1"))

    def test_runways_and_spawn(self):
        strips = [
            {"axis": [[20, 120], [180, 120]], "stations": 41, "width": 20},
            {"axis": [[180, 80], [20, 80]], "stations": 41, "width": 25},
        ]
        scene = {"north": 200, "west": 0, "strips": strips}
        strip = mesh(scene, np.full((100, 100), 350.0), lambda pts: pts * [1, -1, 1])
        np.testing.assert_allclose(strip["spawn"], [34, -120, 90])
        self.assertEqual(strip["vertices_cm"].shape, (246, 3))
        self.assertEqual(strip["triangles"].shape, (320, 3))
        self.assertTrue((strip["triangles"][:160] < 123).all())
        self.assertTrue((strip["triangles"][160:] >= 123).all())

    def test_mixed_scene(self):
        from location_repository import validate_layers

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "scene.json").write_bytes(b"{}")
            data = hashlib.sha256(b"{}").hexdigest().encode() + b"surface"
            (root / "surface.bin").write_bytes(data)
            sha = hashlib.sha256(data).digest()
            for name, header in [
                ("landscape", b"FLYLAND2"),
                ("night", b"LKNIGHT4"),
                ("country", b"LKFIELD2"),
                ("airspace", b"LKAIR001"),
            ]:
                (root / (name + ".bin")).write_bytes(
                    header
                    + (sha if name == "airspace" else hashlib.sha1(data).digest())
                )
            validate_layers(root, sha.hex())
            for name in ("landscape", "night", "country", "airspace"):
                file = root / (name + ".bin")
                original = file.read_bytes()
                file.write_bytes(original[:8] + bytes(32))
                with self.assertRaisesRegex(ValueError, name):
                    validate_layers(root, sha.hex())
                file.write_bytes(original)

    def test_locked_status_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "status"
            with (
                patch.dict(os.environ, FLYING_PROGRESS=str(path)),
                patch.object(Path, "replace", side_effect=PermissionError),
                patch("time.sleep"),
            ):
                notify("busy")
            self.assertFalse(path.exists())


if __name__ == "__main__":
    unittest.main()
