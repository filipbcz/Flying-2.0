"""One-time editor build of the flight art shared by all downloaded airports."""

import shutil
from pathlib import Path

import unreal as ue

lib = ue.EditorAssetLibrary
old = "/Game/Flying/RegionalPreview/LKCTRE"
new = "/Game/Flying/FlightLibrary"
meshes = {"Tree", "Grass", "Rapeseed", "Wheat", "Maize"}


def common(path):
    name = path.rsplit("/", 1)[1].split(".")[0]
    return (
        path.startswith(old + "/Flight/")
        or name.startswith(("M_LKCTRE_", "T_LKCTRE_"))
        or name in {"SM_LKCTRE_" + kind for kind in meshes}
    )


mapping = {}
for path in lib.list_assets(old):
    if not common(path):
        continue
    dest = path.split(".")[0].replace(old, new, 1)
    original = lib.load_asset(path)
    shared = (
        lib.load_asset(dest)
        if lib.does_asset_exist(dest)
        else lib.duplicate_asset(path, dest)
    )
    if not shared or not original:
        raise RuntimeError(path)
    mapping[original] = shared
ue.FlyingRegionalWorldAssets.remap_flight_art(mapping)
for shared in mapping.values():
    if not lib.save_loaded_asset(shared, only_if_is_dirty=False):
        raise RuntimeError(shared.get_path_name())
saved = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_saved_dir()))
assets = saved / "Flying/Shared"
assets.mkdir(parents=True, exist_ok=True)
shutil.copyfile(saved / "LKCTREFlight/trainer.bin", assets / "trainer.bin")
shutil.copytree(saved / "LKCTREFlight/COM", assets / "COM", dirs_exist_ok=True)
ue.log("Library finished")
