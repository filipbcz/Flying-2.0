"""Site-specific, versioned inputs to the regional detail generator."""

import json
import math
import re
from pathlib import Path

DEFAULT_PROFILE_PATH = Path(__file__).with_name('profiles') / 'lkctre.json'
SCHEMA = 'flying.regional-preview-profile.v1'
CRS = 'EPSG:5514'
CROP_SPECIES = {'maize', 'rapeseed', 'wheat'}


class RegionProfile:
    def __init__(self, path):
        self.path = Path(path).resolve()
        self.record = json.loads(self.path.read_text(encoding='utf-8-sig'))
        if self.record['schemaVersion'] != SCHEMA:
            raise ValueError(f'Unsupported regional preview profile: {self.path}')
        self.airport_id = self.record['airportId']
        self.runway_id = self.record.get('runwayId')
        if not re.fullmatch(r'[A-Z0-9]{3,16}', self.airport_id):
            raise ValueError('airportId must match the installed airport ID')
        if self.runway_id is not None and not re.fullmatch(r'[0-9A-Z-]{2,16}', self.runway_id):
            raise ValueError('Invalid runwayId')
        self.bounds = tuple(self.record['bounds5514'])
        if len(self.bounds) != 4 or not all(math.isfinite(value) for value in self.bounds):
            raise ValueError('bounds5514 must contain four finite coordinates')
        self.terrain_spacing = self.record.get('terrainSpacingM', 2)
        self.ortho_spacing = self.record.get('orthoSpacingM', .5)
        self.building_spacing = self.record.get('buildingSpacingM', .5)
        self.terrain_shape = self.grid_shape(self.terrain_spacing)
        self.image_shape = self.grid_shape(self.ortho_spacing)
        self.building_shape = self.grid_shape(self.building_spacing)
        self.image_scale = self.image_shape[0] // self.terrain_shape[0]
        if self.image_scale < 1 or tuple(v*self.image_scale for v in self.terrain_shape) != self.image_shape:
            raise ValueError('Terrain cells must contain a whole number of orthophoto pixels per axis')
        self.sources = self.record.get('sources', {})
        self.edits = self.record.get('localEdits', {})
        self.tree_belts = self.read_belts('treeBelts')
        self.legacy_tree_belts = self.read_belts('legacyTreeBelts')
        self.crop_parcels = self.read_parcels('cropParcels', True)
        self.legacy_crop_parcels = self.read_parcels('legacyCropParcels', False)
        self.field_outlines = tuple(self.check_outline(outline, 3) for outline in self.edits.get('fieldOutlines', []))
        self.legacy_field_outlines = tuple(self.check_outline(outline, 3)
                                           for outline in self.edits.get('legacyFieldOutlines', []))

    def grid_shape(self, spacing):
        west, south, east, north = self.bounds
        if not math.isfinite(spacing) or spacing <= 0:
            raise ValueError('Grid spacing must be positive')
        cells = ((north-south)/spacing, (east-west)/spacing)
        shape = tuple(round(axis) for axis in cells)
        if min(shape) < 3 or any(abs(actual-count) > 1e-6 for actual, count in zip(cells, shape)):
            raise ValueError('Bounds must align with all configured grid spacings')
        return shape

    def source_directory(self, override=None):
        if override is not None:
            return Path(override).resolve()
        directory = self.sources.get('directory')
        if not directory:
            raise ValueError('Specify sources.directory in the profile or pass --detail-inputs')
        return (self.path.parent / directory).resolve()

    def check_outline(self, outline, minimum):
        points = tuple(tuple(point) for point in outline)
        west, south, east, north = self.bounds
        if (len(points) < minimum or len(set(points)) < minimum
                or any(not west <= x <= east or not south <= y <= north for x, y in points)
                or any(a == b for a, b in zip(points, points[1:]))):
            raise ValueError('An edited outline has invalid vertices or lies outside bounds5514')
        return points

    def read_belts(self, key):
        return {name: self.check_outline(outline, 2) for name, outline in self.edits.get(key, {}).items()}

    def read_parcels(self, key, planted):
        parcels = []
        seen = set()
        for item in self.edits.get(key, []):
            name, outline = item['id'], self.check_outline(item['outline'], 3)
            dx, dy = item['direction']
            species = item.get('species')
            if (not name or name in seen or not math.isfinite(math.hypot(dx, dy)) or (dx == dy == 0)
                    or (planted and species not in CROP_SPECIES)):
                raise ValueError('A crop parcel has an invalid ID, bearing or species')
            seen.add(name)
            parcels.append((name, (dx, dy), outline, species))
        return tuple(parcels)

    def runway_source(self, manifest):
        prefix = f'surfaces/{self.airport_id}-RWY-'
        candidates = sorted(name for name in manifest['files'] if name.startswith(prefix) and name.endswith('.json'))
        if self.runway_id is not None:
            selected = prefix+self.runway_id+'.json'
            if selected in candidates:
                return selected
            raise ValueError(f'Runway surface missing from the installed manifest: {selected}')
        if len(candidates) != 1:
            raise ValueError(f'Specify runwayId for {self.airport_id}: found {len(candidates)} installed surfaces')
        return candidates[0]
