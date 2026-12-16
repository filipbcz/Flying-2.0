"""Bake the common flight surface and the static 10 km scenery from local sources."""

import json

import numpy as np
from lkctre_region import DATA, WORK, WORLD, assemble, prepare_tiles
from prepare_sources import ROOT, digest

package = DATA / "regional-airport-navigation"
out = ROOT / "unreal/Saved/LKCTREFlight"
out.mkdir(parents=True, exist_ok=True)
meta = json.loads((WORLD / "sources.json").read_text())
sha = digest(package / "install-manifest.json")
if meta["manifestSha256"] != sha or meta["packageId"] != "ceska-trebova-pilot-10km":
    raise ValueError("Different installed region or revision")
if meta["location"]["profileSha256"] != digest(
    ROOT / "Tools/WorldIntegration/profiles/lkctre.json"
):
    raise ValueError("Flight geometry does not match the LKCTRE profile")
manifest = json.loads((package / "install-manifest.json").read_text())
for relative, expected in manifest["files"].items():
    member = (package / relative).resolve()
    if not member.is_relative_to(package.resolve()) or digest(member) != expected:
        raise ValueError(f"Invalid regional source {relative}")

if __name__ == "__main__":
    import sys

    if "--rebake" in sys.argv or not (WORK / "hashes.json").exists():
        prepare_tiles()
    assemble(
        out,
        sha,
        np.load(WORLD / "SM_Terrain_LKCTRE_Detail.npz"),
        np.load(WORLD / "SM_Runway_LKCTRE.npz"),
    )
