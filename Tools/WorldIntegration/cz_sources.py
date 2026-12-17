"""Czech source adapter. Fetch the complete, georeferenced layers for a flight square."""

import hashlib
import json
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import urlencode
from urllib.request import urlopen
from xml.etree import ElementTree

AGS = "https://ags.cuzk.gov.cz/"
LAYERS = {
    "fields": (138, "fid_zbg"),
    "forest": (142, ""),
    "parking": (123, "fid_zbg"),
    "polni-cesty": (83, "fid_zbg,typcesty_k,povrch_k,povrch_p"),
    "rail": (122, "fid_zbg"),
    "silnice": (79, "fid_zbg,silnice,typsil_k"),
    "ulice": (84, "fid_zbg,typulice_k,typulice_p"),
    "water": (132, ""),
    "zabaged-buildings": (99, "*"),
    "power-lines": (88, "*"),
    "power-masts": (87, "*"),
}


def vector(layer, fields, box):
    return (
        AGS
        + f"arcgis/rest/services/ZABAGED_POLOHOPIS/MapServer/{layer}/query?"
        + urlencode(
            {
                "where": "1=1",
                "geometry": box,
                "geometryType": "esriGeometryEnvelope",
                "inSR": 5514,
                "outSR": 5514,
                "returnGeometry": "true",
                "outFields": fields,
                "f": "geojson",
            }
        )
    )


def jobs(cache, west, north):
    for r in range(5):
        for c in range(5):
            x, y = west + 2000 * c, north - 2000 * r
            box = f"{x},{y - 2000},{x + 2000},{y}"
            tile = cache / f"{r}{c}"
            params = {"bbox": box, "bboxSR": 5514, "imageSR": 5514}
            for name, service, size in [
                ("dmr", "dmr5g", 1000),
                ("dmp", "dmp1g", 1000),
                ("dmp-ok", "dmp", 2000),
            ]:
                yield (
                    tile / (name + ".tif"),
                    AGS
                    + f"arcgis2/rest/services/{service}/ImageServer/exportImage?"
                    + urlencode(
                        dict(
                            params,
                            size=f"{size},{size}",
                            format="tiff",
                            pixelType="F32",
                            renderingRule='{"rasterFunction":"None"}',
                            noData=-9999,
                            f="image",
                        )
                    ),
                )
            yield (
                tile / "ortofoto.jpg",
                AGS
                + "arcgis1/rest/services/ORTOFOTO/MapServer/export?"
                + urlencode(dict(params, size="4000,4000", format="jpg", f="image")),
            )
            crs = "urn:ogc:def:crs:EPSG::5514"
            yield (
                tile / "inspire-bu.gml",
                "https://services.cuzk.gov.cz/wfs/inspire-BU-wfs.asp?"
                + urlencode(
                    {
                        "service": "WFS",
                        "version": "2.0.0",
                        "request": "GetFeature",
                        "typeNames": "bu:Building",
                        "bbox": box + "," + crs,
                        "srsName": crs,
                    }
                ),
            )
            for name, (layer, fields) in LAYERS.items():
                yield tile / (name + ".geojson"), vector(layer, fields, box)


def read_page(url):
    with urlopen(url, timeout=100) as response:
        return response.read()


def vector_pages(url, data):
    """ArcGIS caps features per response. Keep only a complete, stable ID sequence."""
    obj = json.loads(data)
    if obj.get("type") != "FeatureCollection" or "features" not in obj:
        raise ValueError(f"Bad vector layer: {data[:140]}")
    if not obj.get("exceededTransferLimit"):
        return data
    features = []
    seen = set()
    for _ in range(100):
        page = json.loads(
            read_page(
                f"{url}&orderByFields=OBJECTID&resultOffset={len(features)}&resultRecordCount=1000"
            )
        )
        if "features" not in page:
            raise ValueError("Invalid ArcGIS page")
        for feature in page["features"]:
            if feature.get("id") is None or feature["id"] in seen:
                raise ValueError("Ambiguous ArcGIS page boundary")
            seen.add(feature["id"])
            features.append(feature)
        if not page.get("exceededTransferLimit"):
            obj.update(features=features, exceededTransferLimit=False)
            return json.dumps(obj).encode()
        if not page["features"]:
            break
    raise ValueError("Incomplete ArcGIS layer")


def building_pages(url, data):
    """Do not follow remote links. Request subsequent WFS pages at the original service."""
    doc = ElementTree.fromstring(data)
    wfs = "{http://www.opengis.net/wfs/2.0}"
    if doc.tag != wfs + "FeatureCollection":
        raise ValueError(f"Invalid building response: {data[:140]}")
    count = int(doc.get("numberMatched", "-1"))
    size = len(doc.findall(wfs + "member"))
    if size == count:
        return data
    if not 0 < size < count <= 100000:
        raise ValueError("Missing building count")
    for _ in range(100):
        page = ElementTree.fromstring(read_page(f"{url}&startIndex={size}&count=1000"))
        batch = page.findall(wfs + "member")
        if not batch or int(page.get("numberMatched", "-1")) != count:
            raise ValueError("Building layer changed while downloading")
        doc.extend(batch)
        size += len(batch)
        if size == count:
            doc.set("numberReturned", str(count))
            doc.attrib.pop("next", None)
            return ElementTree.tostring(doc, encoding="utf-8")
    raise ValueError("Incomplete building layer")


def fetch(job, refresh=False):
    path, url = job
    path.parent.mkdir(parents=True, exist_ok=True)
    metadata = path.with_name(path.name + ".source")
    if not refresh and metadata.exists() and path.exists():
        try:
            info = json.loads(metadata.read_bytes())
        except ValueError:
            info = {}
        if info.get("url") == url and hashlib.sha256(
            path.read_bytes()
        ).hexdigest() == info.get("sha256"):
            return path
    for attempt in range(4):
        try:
            data = read_page(url)
            if path.suffix == ".geojson":
                data = vector_pages(url, data)
            elif path.suffix == ".gml":
                data = building_pages(url, data)
            elif not data.startswith((b"II*", b"MM\x00", b"\xff\xd8")):
                raise ValueError(f"Bad raster {path}: {data[:140]}")
            tmp = path.with_suffix(".part")
            tmp.write_bytes(data)
            tmp.replace(path)
            tmp.write_text(
                json.dumps({"url": url, "sha256": hashlib.sha256(data).hexdigest()})
            )
            tmp.replace(metadata)
            return path
        except (OSError, ValueError, ElementTree.ParseError) as exc:
            print(path.name, "retry", attempt, exc, flush=True)
            if attempt == 3:
                raise
            time.sleep(2**attempt)


def acquire(cache: Path, west: int, north: int):
    tasks = list(jobs(cache, west, north))
    with ThreadPoolExecutor(4) as pool:
        for i, _ in enumerate(pool.map(fetch, tasks), 1):
            if i % 16 == 0:
                from prepare_location import notify

                notify(f"Stahuji ČÚZK · {i} / {len(tasks)} souborů")


GRIDS = {
    "cz_cuzk_CR-2005.tif": "2fba4e5bcd3e48f737b3655d5a7c196de1c56e199967f7e12311710646d4f0a1",
    "cz_cuzk_table_-y-x_3_v1710.tif": "9f7b519e8928ec9663b916c07708d956821d09a0e25b61c742e31995d183148c",
}


def grids(cache):
    for name, digest in GRIDS.items():
        p = fetch((cache / "grids" / name, "https://cdn.proj.org/" + name))
        if hashlib.sha256(p.read_bytes()).hexdigest() != digest:
            raise ValueError(f"Unexpected transformation grid {name}")
    return cache / "grids"


def airports(cache, refresh=False):
    import re

    import numpy as np
    import pyproj
    from shapely.geometry import shape

    source = fetch(
        (cache / "axes.geojson", vector(85, "*", "-950000,-1250000,-400000,-900000")),
        refresh=refresh,
    )
    project = pyproj.Transformer.from_crs(5514, 4326, always_xy=True)
    records = {}
    for feature in json.loads(source.read_bytes())["features"]:
        p = feature["properties"]
        if p["typdrahy_k"] != "PV":
            continue
        code = p["kod_icao"]
        if not re.fullmatch("LK[A-Z0-9]{2,6}", code or ""):
            continue
        line = shape(feature["geometry"])
        if line.geom_type != "LineString":
            raise ValueError("Invalid runway " + code)
        axis = np.array([line.coords[0][:2], line.coords[-1][:2]])
        length = np.linalg.norm(axis[1] - axis[0])
        if not 80 < length < 5000 or not 4 <= p["sirka"] <= 500:
            print("No usable dimensions", code, length, p["sirka"])
            continue
        direction = np.degrees(np.arctan2(*(axis[1] - axis[0]))) % 360
        designator = p["oznacdrahy"].replace(" ", "")
        match = re.search("[0-9]+", designator)
        if match and np.cos(np.radians(direction - int(match[0]) * 10)) < 0:
            axis = axis[::-1]
        entry = records.setdefault(
            code, {"id": code, "name": p["nazev"] or code, "strips": []}
        )
        entry["strips"].append(
            {
                "axis": axis.tolist(),
                "width": p["sirka"],
                "paved": p["povrch_k"] == "Z",
                "designator": designator,
                "stations": int(np.ceil(length / 4)) + 1,
                "source": feature,
            }
        )
    for item in records.values():
        item["strips"].sort(key=lambda s: (-s["stations"], s["designator"]))
        xy = np.mean(item["strips"][0]["axis"], axis=0)
        item["lon"], item["lat"] = project.transform(*xy)
    records.update(
        json.loads(Path(__file__).with_name("cz_airfields.json").read_bytes())
    )
    for code, record in records.items():
        if (
            not re.fullmatch("LK[A-Z0-9]{2,6}", code)
            or record["id"] != code
            or not record["strips"]
        ):
            raise ValueError("Invalid aerodrome record")
        for strip in record["strips"]:
            a, b = np.asarray(strip["axis"], dtype=float)
            length = np.linalg.norm(b - a)
            if not (
                80 < length < 5000
                and 4 <= strip["width"] <= 500
                and 2 <= strip["stations"] <= 1000
                and "/" in strip["designator"]
                and strip["source"]
            ):
                raise ValueError(f"Invalid runway geometry for {code}")
    return records


def prepare(cache, record):
    import numpy as np
    import rasterio
    from prepare_sources import official_transform

    root = cache / record["id"]
    x, y = np.mean(record["strips"][0]["axis"], axis=0)
    west, north = round(x) - 5000, round(y) + 5000
    existing = root / "tiles/00/dmr.tif.source"
    if existing.exists():
        from urllib.parse import parse_qs, urlsplit

        old = parse_qs(urlsplit(json.loads(existing.read_bytes())["url"]).query)[
            "bbox"
        ][0].split(",")
        if abs(int(old[0]) - west) < 50 and abs(int(old[3]) - north) < 50:
            west, north = int(old[0]), int(old[3])
    grid = grids(cache)
    acquire(root / "tiles", west, north)
    with rasterio.open(root / "tiles/22/dmr.tif") as dem:
        z = float(next(dem.sample([(x, y)]))[0])
    origin = official_transform(grid).transform(x, y, z, errcheck=True)
    job = root / "scene.json"
    from location_repository import save

    save(
        job,
        dict(**record, west=west, north=north, originLongitudeLatitudeHeight=origin),
    )
    return job
