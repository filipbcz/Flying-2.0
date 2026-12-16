"""Cache ČÚZK inputs for the fixed 10 km flight square. Explicit online step."""

import hashlib
import json
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[2] / ".forgemind-tmp/managed"
CACHE = ROOT / "lkctre-10km"
WEST, NORTH, SIZE = -605514, -1075584, 2000


def fetch(job):
    row, col, name, template = job
    x, y = WEST + col * SIZE, NORTH - row * SIZE
    box = "%2C".join(map(str, (x, y - SIZE, x + SIZE, y)))
    url = template.replace("-601026%2C-1081096%2C-600002%2C-1080072", box)
    url = url.replace("size=512%2C512", "size=1000%2C1000").replace(
        "size=2048%2C2048",
        "size=2000%2C2000" if name == "dmp-ok.tif" else "size=4000%2C4000",
    )
    if name == "ortofoto-export.json":
        name = "ortofoto.jpg"
        url = url.replace("f=json", "f=image")
    p = CACHE / f"{row}{col}" / name
    p.parent.mkdir(parents=True, exist_ok=True)
    metadata = p.with_name(name + ".source")
    if metadata.exists() and p.exists():
        info = json.loads(metadata.read_bytes())
        if (
            info["url"] == url
            and info["sha256"] == hashlib.sha256(p.read_bytes()).hexdigest()
        ):
            return True
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=100) as response:
                data = response.read()
            if name.endswith(".geojson"):
                obj = json.loads(data)
                if "features" not in obj or obj.get("exceededTransferLimit"):
                    raise ValueError(str(data[:120]))
            elif name.endswith(".gml"):
                doc = ElementTree.fromstring(data)
                if not doc.tag.endswith("FeatureCollection") or doc.get("next"):
                    raise ValueError(str(data[:150]))
            elif not data.startswith((b"II*", b"MM\x00", b"\xff\xd8")):
                raise ValueError(str(data[:120]))
            p.write_bytes(data)
            metadata.write_text(
                json.dumps({"url": url, "sha256": hashlib.sha256(data).hexdigest()})
            )
            print(p.parent.name, name, len(data))
            return True
        except (OSError, ValueError, ElementTree.ParseError) as exc:
            print(p.parent.name, name, "retry", attempt, exc)
            time.sleep(2**attempt)
    return False


if __name__ == "__main__":
    sources = {}
    for manifest in (
        "detail-inputs.json",
        "network/network.json",
        "buildings/buildings.json",
    ):
        sources.update(
            json.loads((ROOT / "lkctre-detail-inputs" / manifest).read_bytes())
        )
    names = (
        "dmr.tif",
        "ortofoto-export.json",
        "forest.geojson",
        "water.geojson",
        "silnice.geojson",
        "polni-cesty.geojson",
        "ulice.geojson",
        "zabaged-buildings.geojson",
        "dmp-ok.tif",
        "inspire-bu.gml",
        "dmp.tif",
    )
    for layer, name in [
        (138, "fields.geojson"),
        (122, "rail.geojson"),
        (123, "parking.geojson"),
    ]:
        sources[name] = {
            "url": sources["forest.geojson"]["url"]
            .replace("/142/", f"/{layer}/")
            .replace("outFields=&", "outFields=fid_zbg&")
        }
        names += (name,)
    jobs = [
        (r, c, k, sources[k]["url"]) for r in range(5) for c in range(5) for k in names
    ]
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(fetch, jobs))
    print(sum(results), "/", len(jobs))
    raise SystemExit(0 if all(results) else 1)
