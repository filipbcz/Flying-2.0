import sys
import unittest
from pathlib import Path

import numpy as np
import pyproj
from rasterio.transform import Affine, from_bounds

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Tools/WorldIntegration'))
from lkctre_appearance import CROP_CARD_SLOTS, foliage_atlas
from lkctre_crop_meshes import CROP_MODELS
from lkctre_detail import (BOUNDS, DEFAULT_PROFILE, HEIGHT_SIZE, IMAGE_SIZE, crop_plot, crop_stands, grass_mesh, ortho_points,
                           planted_crops, terrain_mesh, tree_mesh)
from lkctre_land_cover import FIELD, MEADOW, PAVED, RUNWAY, VERGE, WATER, canopy_layers, crop_plot_ids
from prepare_sources import imagery_uv


class RegionalVisualDetailTest(unittest.TestCase):
    def test_ortho_geographic_control_points(self):
        xyz = np.array([[16.396, 49.98, 420], [16.546, 49.83, 370], [16.471, 49.905, 398]])
        affine = from_bounds(16.396, 49.83, 16.546, 49.98, 2048, 2048)
        np.testing.assert_allclose(imagery_uv(xyz, 'EPSG:4326', affine, 2048, 2048),
                                   [[0, 1], [1, 0], [.5, .5]], atol=1e-10)
        with self.assertRaisesRegex(ValueError, 'coverage'):
            imagery_uv(np.array([[-600000, -1080000, 420]]), 'EPSG:4326', affine, 2048, 2048)

    def test_projected_and_non_axis_aligned_controls(self):
        affine = Affine(.5, .01, -601026, .02, -.5, -1080072)
        projected = [affine * (x, y) for x, y in [(0, 0), (2048, 2048), (1024, 512)]]
        inverse = pyproj.Transformer.from_crs(5514, 4326, always_xy=True)
        lon, lat = inverse.transform(*np.array(projected).T)
        xyz = np.column_stack((lon, lat, np.full(3, 425)))
        np.testing.assert_allclose(imagery_uv(xyz, 'EPSG:5514', affine, 2048, 2048),
                                   [[0, 1], [1, 0], [.5, .75]], atol=1e-5)

    def test_shared_projected_crs_keeps_original_survey_coordinates(self):
        affine = from_bounds(-601026, -1081096, -600002, -1080072, 2048, 2048)
        projected = np.array([[-601026, -1080072, 400], [-600002, -1081096, 425]])
        geodetic = np.array([[16.4, 49.9, 440], [16.4, 49.9, 440]])
        np.testing.assert_allclose(imagery_uv(geodetic, 'EPSG:5514', affine, 2048, 2048, projected),
                                   [[0, 1], [1, 0]], atol=1e-10)

    def test_terrain_height_spacing_and_topology(self):
        dem = np.array([[400, 405, 410], [401, 405, 409], [402, 405, 408]])
        transform = from_bounds(-7, -9, -1, -3, 3, 3)
        vertices, triangles = terrain_mesh(dict(dem=dem, transform=transform))
        np.testing.assert_equal(vertices[0], [-6, -4, 400])
        np.testing.assert_equal(vertices[-1], [-2, -8, 408])
        self.assertEqual(len(triangles), 8)
        np.testing.assert_equal(triangles[0], [0, 3, 1])
        self.assertTrue(np.all(np.cross(vertices[triangles[:, 1]] - vertices[triangles[:, 0]],
                                        vertices[triangles[:, 2]] - vertices[triangles[:, 0]])[:, 2] > 0))

    def test_tree_and_grass_have_finite_geometry_and_uv(self):
        for build, expected_faces in [(tree_mesh, 700), (grass_mesh, 45)]:
            with self.subTest(mesh=build.__name__):
                positions, uv, faces = map(np.asarray, build())
                self.assertEqual(len(positions), len(uv))
                self.assertTrue(np.isfinite(positions).all())
                self.assertTrue(np.all((uv >= 0) & (uv <= 1)))
                self.assertGreaterEqual(len(faces), expected_faces)
                self.assertTrue(np.all((faces >= 0) & (faces < len(positions))))
                normals = np.cross(positions[faces[:, 1]] - positions[faces[:, 0]],
                                   positions[faces[:, 2]] - positions[faces[:, 0]])
                self.assertTrue(np.all(np.linalg.norm(normals, axis=1) > 0))

    def test_crop_rows_stop_at_road_across_field(self):
        terrain_transform = from_bounds(*BOUNDS, HEIGHT_SIZE, HEIGHT_SIZE)
        grid, _ = terrain_mesh(dict(dem=np.zeros((HEIGHT_SIZE, HEIGHT_SIZE)), transform=terrain_transform))
        grid = grid.reshape(HEIGHT_SIZE, HEIGHT_SIZE, 3)
        land_cover = np.full((IMAGE_SIZE, IMAGE_SIZE), FIELD, dtype='uint8')
        land_cover[543:546, :] = PAVED
        boundary = ortho_points(((502, 500), (608, 500), (608, 601), (502, 601)))
        (vertices, _, faces), rows = crop_plot(boundary, (0, 1), terrain_transform, grid,
                                              detailed=True, varied=True, land_cover=land_cover)
        self.assertGreater(rows, 0)
        to_image = ~from_bounds(*BOUNDS, IMAGE_SIZE, IMAGE_SIZE)
        _, y = to_image * np.asarray(vertices)[:, :2].T
        triangle_y = y[np.asarray(faces)]
        north = np.all(triangle_y < 543, axis=1)
        south = np.all(triangle_y >= 546, axis=1)
        self.assertTrue(north.any() and south.any())
        self.assertTrue(np.all(north | south))

    def test_crop_cards_have_padded_cutouts_and_stay_on_fields(self):
        atlas = foliage_atlas(np.zeros((3, 256, 256), dtype='uint8'), plant_crops=True)
        for species, (left, top) in CROP_CARD_SLOTS.items():
            with self.subTest(species=species):
                alpha = atlas[3, top:top+128, left:left+128]
                self.assertGreater((alpha == 255).sum(), 500)
                self.assertFalse(alpha[[0, -1], :].any() or alpha[:, [0, -1]].any())

        transform = from_bounds(*BOUNDS, HEIGHT_SIZE, HEIGHT_SIZE)
        grid, _ = terrain_mesh(dict(dem=np.zeros((HEIGHT_SIZE, HEIGHT_SIZE)), transform=transform))
        grid = grid.reshape(HEIGHT_SIZE, HEIGHT_SIZE, 3) * 100
        plot_ids = crop_plot_ids(BOUNDS, DEFAULT_PROFILE.image_shape, DEFAULT_PROFILE.crop_parcels)
        land_cover = np.full(plot_ids.shape, PAVED, dtype='uint8')
        for x, y in ((750, 240), (510, 900), (1350, 740), (1680, 1830)):
            land_cover[y-20:y+20, x-20:x+20] = FIELD
            land_cover[y:y+2, x-20:x+20] = PAVED
        (vertices, uv, faces), counts = planted_crops(transform, grid, land_cover, plot_ids)
        self.assertEqual(list(counts), [name for name, _, _, _ in DEFAULT_PROFILE.crop_parcels])
        self.assertTrue(all(count > 0 for count in counts.values()))
        self.assertEqual(len(faces), 4 * sum(counts.values()))
        roots = vertices.reshape(-1, 4, 3)[:, :2, :2].mean(axis=1) / 100
        to_image = ~from_bounds(*BOUNDS, IMAGE_SIZE, IMAGE_SIZE)
        c, r = np.floor(np.column_stack(to_image @ tuple(roots.T))).astype(int).T
        self.assertTrue(np.all(land_cover[r, c] == FIELD))
        self.assertTrue(np.all((uv > 0) & (uv < 1)))

        batches, stand_counts, crop_sites = crop_stands(transform, grid, land_cover, plot_ids)
        self.assertEqual(list(stand_counts), list(counts))
        self.assertGreater(sum(stand_counts.values()), 2 * sum(counts.values()))
        self.assertEqual(crop_sites.sum(), sum(stand_counts.values()))
        for locations in batches.values():
            points = np.asarray(locations)
            self.assertTrue(np.all(np.isfinite(points)))
            self.assertTrue(np.all(points[:, 4:] > 0))
            c, r = np.floor(np.column_stack(to_image @ tuple((points[:, :2]/100).T))).astype(int).T
            self.assertTrue(np.all(land_cover[r, c] == FIELD))

    def test_crop_models_are_volumetric_with_opaque_swatch_uvs(self):
        atlas = foliage_atlas(np.zeros((3, 256, 256), dtype='uint8'), spatial_crops=True)
        for name, generate in CROP_MODELS.items():
            with self.subTest(plant=name):
                points, uv, faces = generate()
                self.assertEqual(np.linalg.matrix_rank(points - points.mean(axis=0)), 3)
                self.assertTrue(np.all(np.ptp(points, axis=0) > [35, 35, 45]))
                normals = np.cross(points[faces[:, 1]] - points[faces[:, 0]], points[faces[:, 2]] - points[faces[:, 0]])
                self.assertTrue(np.all(np.linalg.norm(normals, axis=1) > 0))
                pixel = np.floor(uv * [512, -512] + [0, 512]).astype(int)
                self.assertTrue(np.all(atlas[3, pixel[:, 1], pixel[:, 0]] == 255))

    def test_distant_canopy_preserves_protected_surfaces(self):
        size = 72
        classes = np.full((size, size), MEADOW, dtype='uint8')
        classes[:, 12:16] = PAVED
        classes[48:52, :] = WATER
        classes[:16, 24:34] = RUNWAY
        classes[17:25, 27:34] = VERGE
        classes[27:47, 20:61] = FIELD
        plots = np.zeros_like(classes)
        plots[classes == FIELD] = 3
        base = np.full((3, size, size), 105, dtype='uint8')
        grass_sites = np.ones_like(classes, dtype='float32')
        grass_sites[:5, :5] = 0
        crop_sites = np.ones_like(classes)
        cover, normal, counts = canopy_layers(classes, base, plots, grass_sites, crop_sites)
        protected = np.isin(classes, (PAVED, WATER, RUNWAY))
        self.assertFalse(cover[3, protected].any())
        self.assertFalse(cover[3, :5, :5].any())
        self.assertTrue(np.all(normal[:, protected].T == [128, 128, 255]))
        self.assertTrue(np.all(cover[3, classes == FIELD] > 100))
        self.assertEqual(counts['crop'], np.count_nonzero(classes == FIELD))
        self.assertGreater(np.ptp(normal[0, classes == MEADOW]), 3)


if __name__ == '__main__':
    unittest.main()
