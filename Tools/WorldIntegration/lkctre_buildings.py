"""Generate building geometry and materials from audited Czech sources."""

import hashlib
import json
import shutil
from collections import Counter
from urllib.parse import urlparse
from xml.etree import ElementTree as ET

import numpy as np
import rasterio
from rasterio.features import rasterize
from rasterio.windows import Window, from_bounds
from shapely import constrained_delaunay_triangles, contains_xy, make_valid, union_all
from shapely.geometry import LineString, Point, Polygon, box, shape
from shapely.geometry.polygon import orient
from shapely.ops import split
from shapely.strtree import STRtree
from lkctre_building_appearance import QUAD_UV, SLOTS, atlas_uv, building_style, facade_openings, swatches, write_atlas

GML = '{http://www.opengis.net/gml/3.2}'
WFS = '{http://www.opengis.net/wfs/2.0}'
BU = '{http://inspire.ec.europa.eu/schemas/bu-ext2d/4.0}'
BU_BASE = '{http://inspire.ec.europa.eu/schemas/bu-base/4.0}'
BU_GEOMETRY = '{http://inspire.ec.europa.eu/schemas/bu-core2d/4.0}geometry2D'
XLINK_HREF = '{http://www.w3.org/1999/xlink}href'
SOURCE_HOSTS = {
    'inspire-bu.gml': 'services.cuzk.gov.cz',
    'dmp-ok.tif': 'ags.cuzk.gov.cz',
    'zabaged-buildings.geojson': 'ags.cuzk.gov.cz',
}
BUILDING_MESH = 'SM_LKCTRE_Buildings'
ATLAS_NAME = 'T_LKCTRE_Buildings.png'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def polygons(geometry):
    if geometry.is_empty:
        return []
    if geometry.geom_type == 'Polygon':
        return [orient(geometry, sign=1.)]
    return [p for child in getattr(geometry, 'geoms', ()) for p in polygons(child)]


def coordinates(node):
    values = np.fromstring(node.text, sep=' ')
    dimensions = int(node.get('srsDimension', '2'))
    if dimensions != 2 or values.size % dimensions or not np.isfinite(values).all():
        raise ValueError('Invalid INSPIRE 2D coordinates')
    return values.reshape(-1, dimensions)


def inspire_footprints(path):
    collection = ET.parse(path).getroot()
    members = collection.findall(WFS + 'member')
    if collection.tag != WFS+'FeatureCollection' or len(members) != int(collection.get('numberMatched', '-1')):
        raise ValueError('Incomplete INSPIRE building response')
    outlines, points, attributes = {}, {}, {}
    for member in members:
        building = member.find(BU + 'Building')
        if building is None:
            raise ValueError('INSPIRE building feature is missing')
        identifier = building.get(GML+'id')
        if not identifier or identifier in outlines or identifier in points:
            raise ValueError('Missing or duplicated INSPIRE building ID')
        uses = []
        for use in building.findall(BU_BASE+'currentUse/'+BU_BASE+'CurrentUse/'+BU_BASE+'currentUse'):
            code = use.get(XLINK_HREF, '').split('/')
            if len(code) > 2 and code[-3] == 'CurrentUseValue':
                uses.append(code[-2])
        date = building.findtext(BU_BASE+'dateOfConstruction/'+BU_BASE+'DateOfEvent/'+BU_BASE+'anyPoint', '')
        attributes[identifier] = dict(uses=uses, year=int(date[:4]) if date[:4].isdigit() else None)
        choices = building.findall('.//' + BU_GEOMETRY)
        surface = next((polygon for geom in choices for polygon in geom.iter(GML+'Polygon')), None)
        if surface is not None:
            outer = coordinates(surface.find('.//' + GML+'exterior//' + GML+'posList'))
            holes = [coordinates(inner.find('.//' + GML+'posList')) for inner in surface.findall(GML+'interior')]
            outlines[identifier] = make_valid(Polygon(outer, holes))
        else:
            point = next((pos for geom in choices for pos in geom.iter(GML+'pos')), None)
            if point is None:
                raise ValueError(f'No supported geometry for {identifier}')
            points[identifier] = Point(coordinates(point)[0])
    return outlines, points, attributes


def recover_footprints(zabaged, outlines, points):
    if (zabaged.get('type') != 'FeatureCollection' or zabaged.get('exceededTransferLimit')
            or '5514' not in zabaged.get('crs', {}).get('properties', {}).get('name', '')):
        raise ValueError('Incomplete or unprojected ZABAGED building response')
    candidates = [(str(entry['properties']['fid_zbg']), make_valid(shape(entry['geometry'])))
                  for entry in zabaged['features'] if entry['geometry']]
    known = STRtree(list(outlines.values()))
    observed = list(outlines.values())
    recovered, unresolved = {}, []
    for identifier, point in points.items():
        matches = [(key, poly) for key, poly in candidates if poly.covers(point)]
        if len(matches) == 1:
            key, poly = matches[0]
            point_count = sum(poly.covers(other) for other in points.values())
            overlap = sum(poly.intersection(observed[index]).area for index in known.query(poly))
            if point_count == 1 and poly.area > 0 and overlap <= .12*poly.area:
                recovered[identifier] = (key, poly)
                continue
        unresolved.append(identifier)
    return recovered, unresolved


def load_buildings(inputs, output, profile, terrain_transform, terrain_shape):
    bounds = profile.bounds
    source = inputs / 'buildings'
    if not (source/'buildings.json').is_file():
        return None
    records = json.loads((source/'buildings.json').read_text(encoding='utf-8'))
    if set(records) != set(SOURCE_HOSTS):
        raise ValueError('Incomplete building source records')
    destination = output / 'buildings'
    destination.mkdir(exist_ok=True)
    for name, metadata in records.items():
        uri = urlparse(metadata['url'])
        if (uri.scheme != 'https' or uri.hostname != SOURCE_HOSTS[name] or metadata['license'] != 'CC BY 4.0'
                or metadata['sha256'] != digest(source/name)):
            raise ValueError('Building source provenance mismatch: ' + name)
        shutil.copyfile(source/name, destination/name)
    outlines, points, attributes = inspire_footprints(destination/'inspire-bu.gml')
    recovered, unresolved = recover_footprints(
        json.loads((destination/'zabaged-buildings.geojson').read_text(encoding='utf-8-sig')), outlines, points)
    all_outlines = [(key, 'INSPIRE BU', poly) for key, poly in outlines.items()]
    all_outlines.extend((key, f'ZABAGED:{source_id}', poly) for key, (source_id, poly) in recovered.items())
    # The terrain mesh ends at the grid sample centers.
    half_cell = abs(terrain_transform.a) / 2 + .01
    visible = box(bounds[0]+half_cell, bounds[1]+half_cell, bounds[2]-half_cell, bounds[3]-half_cell)
    clipped = []
    for key, dataset, footprint in all_outlines:
        parts = [polygon for polygon in polygons(footprint.intersection(visible)) if polygon.area >= 1.5]
        if parts:
            clipped.append((key, dataset, parts))
    with rasterio.open(destination/'dmp-ok.tif') as dsm:
        if (dsm.shape != profile.building_shape or dsm.count != 1 or dsm.dtypes[0] != 'float32'
                or not np.allclose(dsm.bounds, bounds, atol=.02, rtol=0)
                or not np.allclose(dsm.res, profile.building_spacing, atol=.001) or '5514' not in dsm.crs.to_wkt()):
            raise ValueError('DMP OK building raster does not match the configured S-JTSK grid')
    footprint_mask = rasterize(
        [part.buffer(.48) for _, _, parts in clipped for part in parts],
        out_shape=terrain_shape, transform=terrain_transform, all_touched=True).astype(bool) if clipped else np.zeros(terrain_shape, dtype=bool)
    return dict(
        outlines=clipped, attributes=attributes, excluded=footprint_mask, dsm=destination/'dmp-ok.tif',
        report=dict(
            bounds5514=list(bounds), heightDatum='Bpv', sourceRasterSpacingM=profile.building_spacing,
            visualReferences=profile.edits.get('buildingReferences', {}),
            inputs={f'buildings/{name}': item for name, item in records.items()},
            sourceCounts=dict(inspireOutlines=len(outlines), pointOnly=len(points),
                              recoveredFromZabaged=len(recovered), unresolvedPointOnly=unresolved),
            outsideVisibleGeometry=sorted((set(outlines) | set(recovered)) - {key for key, _, _ in clipped})
        ))


def roof_samples(dataset, footprint):
    region = footprint.buffer(-.63)
    if region.is_empty or region.area < 2:
        region = footprint.buffer(-.22)
    if region.is_empty:
        return np.empty((0, 2)), np.empty(0)
    window = from_bounds(*region.bounds, transform=dataset.transform)
    left, top = int(np.floor(window.col_off)), int(np.floor(window.row_off))
    right, bottom = int(np.ceil(window.col_off+window.width)), int(np.ceil(window.row_off+window.height))
    window = Window(left, top, right-left, bottom-top)
    z = dataset.read(1, window=window, masked=True).filled(np.nan)
    transform = dataset.window_transform(window)
    rr, cc = np.indices(z.shape)
    east, north = transform @ (cc+.5, rr+.5)
    use = contains_xy(region, east, north) & np.isfinite(z)
    return np.column_stack((east[use], north[use])), z[use].astype('float64')


def robust_plane(design, heights):
    use = np.ones(len(heights), dtype=bool)
    for _ in range(3):
        coefficients, _, _, _ = np.linalg.lstsq(design[use], heights[use], rcond=None)
        errors = np.abs(design @ coefficients - heights)
        use = errors <= max(.22, np.quantile(errors, .73) * 1.5)
    return coefficients, float(np.quantile(errors, .75))


def fit_roof(footprint, xy, heights, ground_heights):
    above_ground = heights - ground_heights
    valid = (above_ground >= 1.55) & (above_ground <= 42.)
    if valid.sum() < 5 or valid.mean() < .43:
        return None
    xy, heights = xy[valid], heights[valid]
    center = np.asarray(list(footprint.centroid.coords)[0])
    local = xy-center
    clip = np.quantile(heights, [.08, .95]) + [-.36, .34]
    base = float(np.median(heights))
    flat_error = np.quantile(np.abs(heights-base), .75)
    design = np.column_stack((np.ones(len(local)), local))
    plane, plane_error = robust_plane(design, heights)
    if np.linalg.norm(plane[1:]) > .64 or plane_error > flat_error*.83:
        plane, plane_error = np.array([base, 0., 0.]), flat_error
    model = 'flat' if np.linalg.norm(plane[1:]) < .02 else 'sloped'
    ridge = None
    limit = min(plane_error, flat_error)
    if len(heights) >= 26 and float(np.ptp(clip)) > .90:
        rectangle = np.asarray(footprint.minimum_rotated_rectangle.exterior.coords)[:4]
        for direction in np.diff(rectangle, axis=0)[:2]:
            axis = direction / np.linalg.norm(direction)
            across = np.array([-axis[1], axis[0]])
            s, t = local @ axis, local @ across
            for offset in np.quantile(t, [.34, .50, .66]):
                fit, error = robust_plane(np.column_stack((np.ones(len(s)), s, np.abs(t-offset))), heights)
                if (-1.6 < fit[2] < -.25 and abs(fit[1]) < .28
                        and np.ptp(t) >= 2.6 and error < limit*.8 and limit-error > .13):
                    ridge, limit = (axis, across, float(offset), fit), error
    if ridge is not None:
        axis, across, offset, fit = ridge
        evaluate = lambda p: np.clip(fit[0] + (p-center) @ axis * fit[1]
                                     + np.abs((p-center) @ across-offset) * fit[2], *clip)
        middle = center + offset*across
        line = LineString((middle-axis*2000, middle+axis*2000))
        sections = polygons(split(footprint, line))
        if len(sections) > 1:
            return evaluate, sections, 'gable', limit, len(heights)
    return lambda p: np.clip(plane[0]+(p-center)@plane[1:], *clip), [footprint], model, plane_error, len(heights)


def facade_edges(footprint, roads):
    borders = [np.asarray(ring.coords) for ring in (footprint.exterior, *footprint.interiors)]
    exterior = list(zip(borders[0][:-1], borders[0][1:]))
    lengths = [np.linalg.norm(b-a) for a, b in exterior]
    candidates = [i for i, size in enumerate(lengths) if size >= max(lengths)*.43]
    if roads is None:
        front = max(candidates, key=lambda i: lengths[i])
    else:
        middles = [Point((exterior[i][0]+exterior[i][1])*.5) for i in candidates]
        front = min(zip(candidates, middles), key=lambda item:
                    item[1].distance(roads.geometries[roads.nearest(item[1])]) / min(lengths[item[0]], 12))[0]
    interior = [(a, b) for border in borders[1:] for a, b in zip(border[:-1], border[1:])]
    return exterior+interior, front


def emit_facade(at, bt, junctions, roof, ground, style, materials, front, rng, quad):
    length = np.linalg.norm(bt-at)
    if length <= .001:
        return Counter()
    along = (bt-at)/length
    outward = np.array([along[1], -along[0]])
    projected = (junctions-at) @ along
    on_edge = (projected > .001) & (projected < length-.001)
    on_edge &= np.abs((junctions-at) @ outward) < .0001
    roof_stops = np.r_[0., np.unique(np.round(projected[on_edge], 7)), length]
    stops = np.unique(np.r_[roof_stops, np.linspace(0, length, max(2, int(np.ceil(length/4.))+1))])
    roof_xy = at+roof_stops[:, None]*along
    roof_heights = np.maximum(roof(roof_xy), ground(roof_xy)+1.2)
    high = np.interp(stops, roof_stops, roof_heights)
    low = ground(at+stops[:, None]*along)-.18
    plinth = .55 if style in ('house', 'civic') else .34

    def patch(x1, x2, lower, upper, depth, slot):
        a = at+along*x1+outward*depth
        b = at+along*x2+outward*depth
        quad([[*a, lower[0]], [*b, lower[1]], [*b, upper[1]], [*a, upper[0]]], slot)

    for i, (x1, x2) in enumerate(zip(stops[:-1], stops[1:])):
        if x2-x1 <= .00001:
            continue
        bottom, top = low[i:i+2], high[i:i+2]
        band = bottom+plinth
        patch(x1, x2, bottom, band, 0, materials['plinth'])
        patch(x1, x2, band, top, 0, materials['wall'])
        a, b = at+along*x1, at+along*x2
        quad([[*a, top[0]], [*b, top[1]], [*(b+.13*outward), top[1]], [*(a+.13*outward), top[0]]],
             materials['trim'], upward=True)
        patch(x1, x2, top-.13, top, .13, materials['trim'])

    counts = Counter()
    eaves = float(np.quantile(high-low, .25))-.18
    datum = float(np.interp(length*.5, stops, low)+.18)
    for kind, center, width, sill, height, panes in facade_openings(style, length, eaves, front, rng):
        left, right = center-width*.5, center+width*.5
        if left <= .15 or right >= length-.15:
            continue
        support = np.r_[left, stops[(stops > left) & (stops < right)], right]
        base = np.interp(support, stops, low)
        cap = np.interp(support, stops, high)
        z = max(datum+sill, base.max()+.13) if kind != 'glass' else datum+sill
        if base.max()+.10 > z or cap.min() < z+height+.14:
            continue
        patch(left-.04, right+.04, [z-.04]*2, [z+height+.04]*2, .025, materials['frame'])
        if kind == 'glass':
            for u, v in zip(np.linspace(left, right, panes+1)[:-1], np.linspace(left, right, panes+1)[1:]):
                patch(u+.022, v-.022, [z+.026]*2, [z+height-.026]*2, .047, materials['glass'])
            a, b = at+along*(left-.09), at+along*(right+.09)
            quad([[*a, z], [*b, z], [*(b+.14*outward), z], [*(a+.14*outward), z]], materials['sill'], upward=True)
            patch(left-.09, right+.09, [z-.07]*2, [z]*2, .14, materials['sill'])
        else:
            patch(left, right, [z]*2, [z+height]*2, .049, materials[kind])
        counts['windows' if kind == 'glass' else 'gates' if kind == 'gate' else 'doors'] += 1
    return counts


def roof_accessory(footprint, reduced_roof, axis, roof, ground, quad, style, rng, materials, form):
    """Keep roof accessories inside the fitted outline and above its sloping face."""
    hall = style == 'hall'
    if not hall and (style != 'house' or form == 'flat' or rng.random() > .78):
        return 0
    normal = np.array([-axis[1], axis[0]])
    center = np.asarray(list(reduced_roof.representative_point().coords)[0])
    box_count = 0
    length, width, height = (1.42, .83, .34) if hall else (.62, .53, .78)
    offsets = [-5., 0., 5.] if hall and footprint.area >= 140 else [0.]
    for offset in offsets:
        middle = center+axis*offset
        horizontal = np.array([middle-.5*length*axis-.5*width*normal, middle+.5*length*axis-.5*width*normal,
                               middle+.5*length*axis+.5*width*normal, middle-.5*length*axis+.5*width*normal])
        if not contains_xy(reduced_roof, horizontal[:, 0], horizontal[:, 1]).all():
            continue
        bottom = np.maximum(roof(horizontal), ground(horizontal)+1.2)-.08
        top = bottom.max()+height
        side = materials['trim'] if hall else SLOTS['brick'][0]
        for i, j in ((0, 1), (1, 2), (2, 3), (3, 0)):
            a, b = horizontal[[i, j]]
            quad([[*a, bottom[i]], [*b, bottom[j]], [*b, top], [*a, top]], side)
        quad(np.column_stack((horizontal, np.full(4, top))), materials['trim'])
        box_count += 1
    return box_count


def author_buildings(buildings, output, entries, ground, project, road_lines=()):
    vertices, uv, faces = [], [], []
    rendered = {}
    skipped = []
    roads = STRtree([LineString(line) for _, _, line in road_lines if len(line) > 1]) if road_lines else None

    def triangle(points, coordinates):
        i = len(vertices)
        vertices.extend(points)
        uv.extend(coordinates)
        faces.append((i, i+1, i+2))

    def quad(points, slot, upward=False):
        points = np.asarray(points)
        coordinates = atlas_uv(slot, QUAD_UV)
        for i, j, k in [(0, 2, 1), (0, 3, 2)] if upward else [(0, 1, 2), (0, 2, 3)]:
            triangle(points[[i, j, k]], coordinates[[i, j, k]])

    with rasterio.open(buildings['dsm']) as dataset:
        for key, source, parts in buildings['outlines']:
            evidence = []
            attributes = buildings['attributes'][key]
            use = next((name for name in attributes['uses'] if name != 'ancillary'),
                       attributes['uses'][0] if attributes['uses'] else None)
            rng = np.random.default_rng(int.from_bytes(hashlib.sha256(key.encode()).digest()[:8], 'big'))
            for footprint in parts:
                xy, heights = roof_samples(dataset, footprint)
                terrain_heights = ground(xy) if len(xy) >= 5 else None
                result = fit_roof(footprint, xy, heights, terrain_heights) if terrain_heights is not None else None
                if result is None:
                    continue
                roof, sections, form, error, samples = result
                rectangle = np.asarray(footprint.minimum_rotated_rectangle.exterior.coords)[:4]
                sides = np.diff(rectangle, axis=0)[:2]
                spans = np.linalg.norm(sides, axis=1)
                axis = sides[np.argmax(spans)]/spans.max()
                roof_axes = np.array([axis, [-axis[1], axis[0]]])
                roof_bounds = rectangle @ roof_axes.T
                roof_min_xy, roof_size = roof_bounds.min(axis=0), np.ptp(roof_bounds, axis=0)
                relief = heights - terrain_heights
                supported = (relief >= 1.55) & (relief <= 42.)
                style, basis = building_style(use, footprint.area, spans.min(), form, np.median(relief[supported]))
                materials = swatches(style, form, attributes['year'], rng)
                junctions = np.concatenate([np.asarray(ring.coords) for section in sections
                                           for ring in (section.exterior, *section.interiors)])
                for section in sections:
                    for face in constrained_delaunay_triangles(section).geoms:
                        coords = np.asarray(orient(face).exterior.coords)[:3]
                        elevations = np.maximum(roof(coords), ground(coords)+1.2)
                        tex = atlas_uv(materials['roof'], (coords @ roof_axes.T-roof_min_xy)/roof_size)
                        triangle(np.column_stack((coords, elevations)), tex)
                reduced = footprint.buffer(-.80)
                details = Counter()
                edges, front = facade_edges(footprint, roads)
                for index, (a, b) in enumerate(edges):
                    details.update(emit_facade(a, b, junctions, roof, ground, style, materials, index == front, rng, quad))
                if not reduced.is_empty:
                    details['roofAccessories'] = roof_accessory(footprint, reduced, axis, roof, ground, quad,
                                                                 style, rng, materials, form)
                roof_min, roof_max = np.round(np.quantile(heights[supported], [.08, .95]), 2)
                evidence.append(dict(roof=form, style=style, styleBasis=basis, details=dict(details),
                                     sourceSamples=samples, residualP75M=round(error, 2),
                                     measuredSurfaceBpv=[roof_min, roof_max]))
            if evidence:
                rendered[key] = dict(footprintSource=source, registeredUse=use, parts=evidence)
            else:
                skipped.append(key)
    atlas = output/'buildings'/ATLAS_NAME
    write_atlas(atlas)
    audit = output/'buildings'/'building-evidence.json'
    audit.write_text(json.dumps(dict(rendered=rendered, insufficientHeight=skipped), indent=2)+'\n', encoding='utf-8')
    report = buildings['report']
    parts = [part for item in rendered.values() for part in item['parts']]
    parts_details = Counter()
    for part in parts:
        parts_details.update(part['details'])
    report.update(appearanceRevision=2,
                  renderedBuildings=len(rendered), insufficientHeight=len(skipped),
                  roofModels=dict(Counter(part['roof'] for part in parts)),
                  styles=dict(Counter(part['style'] for part in parts)), detailCounts=dict(parts_details),
                  artifacts={f'buildings/{path.name}': digest(path) for path in (atlas, audit)})
    if rendered:
        positions = project(np.asarray(vertices)).astype('float32')
        faces = np.asarray(faces, dtype='int32')
        coords = np.asarray(uv, dtype='float32')
        np.savez_compressed(output/(BUILDING_MESH+'.npz'), vertices_cm=positions, triangles=faces, uv=coords)
        entries.append(dict(name=BUILDING_MESH, material='pilot-buildings', source='buildings/inspire-bu.gml',
                            sourceRoot='bundle', sourceSha256=report['inputs']['buildings/inspire-bu.gml']['sha256'],
                            vertices=len(positions), triangles=len(faces), boundsMinCm=positions.min(axis=0).tolist(),
                            boundsMaxCm=positions.max(axis=0).tolist()))
    return report
