import json
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Tools/WorldIntegration'))
from lkctre_detail import runway_basis
from lkctre_land_cover import FIELD, canopy_layers, coverage, crop_plot_ids
from lkctre_roads import road_masks
from region_profile import SCHEMA, RegionProfile


class RegionalPreviewProfileTest(unittest.TestCase):
    def setUp(self):
        area = tempfile.TemporaryDirectory()
        self.addCleanup(area.cleanup)
        self.path = Path(area.name) / 'region.json'
        self.record = {
            'schemaVersion': SCHEMA, 'airportId': 'LKTEST',
            'bounds5514': [0, 0, 120, 80], 'sources': {'directory': 'assets'},
        }

    def profile(self):
        self.path.write_text(json.dumps(self.record), encoding='utf-8')
        return RegionProfile(self.path)

    def test_selects_configured_airport_surface_and_rectangular_grids(self):
        profile = self.profile()
        self.assertEqual(profile.terrain_shape, (40, 60))
        self.assertEqual(profile.image_shape, (160, 240))
        self.assertEqual(profile.source_directory(), (self.path.parent / 'assets').resolve())
        manifest = {'files': {'surfaces/LKOTHER-RWY-15-33.json': '', 'surfaces/LKTEST-RWY-06-24.json': ''}}
        self.assertEqual(profile.runway_source(manifest), 'surfaces/LKTEST-RWY-06-24.json')
        manifest['files']['surfaces/LKTEST-RWY-13-31.json'] = ''
        with self.assertRaisesRegex(ValueError, 'Specify runwayId'):
            profile.runway_source(manifest)
        self.record['runwayId'] = '13-31'
        self.assertEqual(self.profile().runway_source(manifest), 'surfaces/LKTEST-RWY-13-31.json')

    def test_applies_optional_edits_to_their_projected_coordinates(self):
        self.record['localEdits'] = {'cropParcels': [
            {'id': 'wheat-test', 'species': 'wheat', 'direction': [1, 0],
             'outline': [[5, 65], [14, 65], [14, 73], [5, 73]]},
        ]}
        profile = self.profile()
        plots = crop_plot_ids(profile.bounds, profile.image_shape, profile.crop_parcels)
        roads = road_masks([('asphalt', 4., np.array([[30., 0.], [30., 80.]]))], profile.bounds, profile.image_shape)
        masks = {name: np.zeros(profile.terrain_shape, dtype=bool) for name in ('forest', 'water', 'roads')}
        runway = np.array([[57, 34, 0], [57, 39, 0], [109, 34, 0], [109, 39, 0]])
        classes = coverage(masks, profile.bounds, runway, runway_basis, profile.image_shape,
                           [profile.crop_parcels[0][2]], roads)
        self.assertEqual(plots.shape, (160, 240))
        self.assertEqual(int(plots.sum()), 288)
        self.assertTrue(np.all(classes[plots == 1] == FIELD))
        self.assertTrue(roads['asphalt'][:, 59].all())
        samples = np.zeros_like(plots)
        base = np.zeros((3, *plots.shape), dtype='uint8')
        cover, normal, counts = canopy_layers(classes, base, plots, samples, samples, profile.crop_parcels)
        self.assertEqual(cover.shape, (4, *plots.shape))
        self.assertEqual(normal.shape, (3, *plots.shape))
        self.assertEqual(counts, {'grass': 0, 'crop': 288})

    def test_rejects_misaligned_bounds(self):
        self.record['bounds5514'][2] = 119
        with self.assertRaisesRegex(ValueError, 'grid spacings'):
            self.profile()


if __name__ == '__main__':
    unittest.main()
