import sys
import unittest
from pathlib import Path

import numpy as np
from shapely import union_all
from shapely.geometry import Point, Polygon, box, mapping

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Tools/WorldIntegration'))
from lkctre_building_appearance import SLOTS, building_style, facade_openings, swatches
from lkctre_buildings import fit_roof, recover_footprints


class LkctreBuildingTest(unittest.TestCase):
    def test_registered_use_takes_priority_over_facade_size(self):
        self.assertEqual(building_style('individualResidence', 500, 14, 'flat', 6),
                         ('house', 'registered-use'))
        self.assertEqual(building_style('industrial', 220, 8, 'flat', 4),
                         ('hall', 'registered-use'))
        self.assertEqual(building_style('agriculture', 110, 7, 'gable', 5)[0], 'barn')
        self.assertEqual(building_style('ancillary', 73, 7, 'gable', 5),
                         ('barn', 'footprint-and-height'))
        self.assertEqual(building_style('ancillary', 28, 4, 'sloped', 3)[0], 'outbuilding')

    def test_frontage_uses_class_specific_openings_and_materials(self):
        house = facade_openings('house', 12, 6, True, np.random.default_rng(42))
        barn = facade_openings('barn', 12, 6, True, np.random.default_rng(42))
        hall = facade_openings('hall', 34, 7, True, np.random.default_rng(42))
        self.assertTrue({'door', 'glass'}.issubset({opening[0] for opening in house}))
        self.assertEqual([opening[0] for opening in barn], ['gate'])
        self.assertEqual(sum(opening[0] == 'gate' for opening in hall), 2)
        self.assertIn(swatches('hall', 'flat', None, np.random.default_rng(18))['roof'], SLOTS['metal_roof'])

    def test_gable_fits_surface_and_preserves_courtyard(self):
        footprint = Polygon([(0, 0), (12, 0), (12, 8), (0, 8)],
                            holes=[[(2, 1), (4, 1), (4, 3), (2, 3)]])
        x, y = np.meshgrid(np.arange(.25, 12, .5), np.arange(.25, 8, .5))
        use = ~((x > 2) & (x < 4) & (y > 1) & (y < 3))
        points = np.column_stack((x[use], y[use]))
        ground = np.full(len(points), 400.)
        heights = 407. - .67 * abs(points[:, 1] - 4)
        fitted, sections, model, _, _ = fit_roof(footprint, points, heights, ground)
        self.assertEqual(model, 'gable')
        self.assertTrue(union_all(sections).equals(footprint))
        self.assertGreater(fitted(np.array([[6, 4]]))[0], fitted(np.array([[6, .5]]))[0] + 1.8)
        self.assertIsNone(fit_roof(footprint, points, ground+.7, ground))

    def test_recovers_only_a_unique_non_overlapping_point(self):
        shapes = [box(0, 0, 4, 4), box(6, 0, 11, 5), box(12, 0, 16, 5)]
        dataset = dict(type='FeatureCollection', crs={'properties': {'name': 'EPSG:5514'}},
                       features=[dict(properties={'fid_zbg': i}, geometry=mapping(shape))
                                 for i, shape in enumerate(shapes)])
        points = dict(unique=Point(2, 2), one=Point(7, 2), two=Point(10, 4), known=Point(14, 3))
        recovered, unresolved = recover_footprints(dataset, {'existing': shapes[2]}, points)
        self.assertEqual(set(recovered), {'unique'})
        self.assertEqual(set(unresolved), {'one', 'two', 'known'})


if __name__ == '__main__':
    unittest.main()
