"""Menu worker. Obtain, compile and publish one complete airport, without an editor or AI."""

import argparse
import contextlib
import json
import os
import shutil
import sys
import traceback
from pathlib import Path

os.environ["OPENBLAS_NUM_THREADS"] = "1"
os.environ["OMP_NUM_THREADS"] = "1"


# Providers return a normalized runway inventory and a projected 10 km data job.
# A country with a different CRS must also supply its own transform and source normalizer.
def provider(country):
    if country == "CZ":
        import cz_sources

        return cz_sources
    raise ValueError(f"No data provider for {country}")


def notify(text):
    path = Path(os.environ["FLYING_PROGRESS"])
    tmp = path.with_suffix(".status.tmp")
    # The editor may briefly hold the progress file open without delete sharing.
    # Losing a UI update must never invalidate a completed tile.
    import time

    for attempt in range(6):
        try:
            tmp.write_text(text, encoding="utf-8-sig")
            tmp.replace(path)
            break
        except PermissionError:
            time.sleep(0.04 * (attempt + 1))
    print(text, flush=True)


def bake(job):
    os.environ["FLYING_SCENE_JOB"] = str(job.resolve())
    import numpy as np
    from flight_region import SCENE, WORK, assemble, prepare_tiles, project_esu
    from prepare_sources import digest
    from runway_scene import mesh

    out = job.parent / "flight"
    out.mkdir(exist_ok=True)
    notify("Vytvářím terén, dráhy a budovy…")
    prepare_tiles()
    notify("Sestavuji povrch pro letovou fyziku…")
    strip = mesh(SCENE, np.load(WORK / "dem.npy"), project_esu()[0])
    assemble(out, digest(job), None, strip)
    import bake_country
    import bake_flight_air
    import bake_flight_lights

    for module, step in [
        (bake_country, "dopravu a okolí obcí"),
        (bake_flight_lights, "osvětlení"),
        (bake_flight_air, "mapu a proudění vzduchu"),
    ]:
        notify("Připravuji " + step + "…")
        module.OUT = out
        module.bake()


def run(args):
    import msvcrt

    from location_repository import publish_scene, save, seed

    index = args.index.resolve()
    directory = index.parent
    source = provider(args.country)
    cache = directory / "preparation" / args.country
    cache.mkdir(parents=True, exist_ok=True)
    with (directory / "preparation/build.lock").open("a+b") as lock:
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        notify("Načítám osy a rozměry drah…")
        records = source.airports(cache, refresh=args.refresh)
        if args.refresh:
            stock = seed(records)
            if index.exists():
                old = json.loads(index.read_bytes())
                if old["schema"] != stock["schema"] or old["baseUrl"]:
                    raise ValueError("Expected local detailed catalog")
                installed = {r["id"]: r for r in old["locations"] if r["package"]}
                stock["locations"] = list(installed.values()) + [
                    r for r in stock["locations"] if r["id"] not in installed
                ]
                stock.update(tiles=old["tiles"], packages=old["packages"])
            save(index, stock)
            return
        if args.code not in records:
            raise ValueError("Chybí podklady dráhy pro " + str(args.code))
        if shutil.disk_usage(directory).free < 10_000_000_000:
            raise ValueError("Je potřeba alespoň 10 GB volného místa.")
        notify("Stahuji podklady ČÚZK…")
        job = source.prepare(cache, records[args.code])
        bake(job)
        notify("Ověřuji a ukládám kompletní balíček…")
        publish_scene(job, index)
        notify("Instaluji a ověřuji soubory pro let offline…")
        # Only the worker's own generated cache is disposable. The content-addressed
        # repository and the previous installed version are outside this directory.
        if (
            job.parent.resolve() == (cache / args.code).resolve()
            and job.parent.resolve().parent == cache.resolve()
        ):
            shutil.rmtree(job.parent, ignore_errors=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("code", nargs="?", type=str.upper)
    parser.add_argument("--country", default="CZ")
    parser.add_argument("--index", required=True, type=Path)
    parser.add_argument("--refresh", action="store_true")
    args = parser.parse_args()
    if not args.code and not args.refresh:
        parser.error("Provide an airport code")
    args.index.parent.mkdir(parents=True, exist_ok=True)
    os.environ["FLYING_PROGRESS"] = str(args.index.resolve()) + ".progress"
    with (
        Path(str(args.index) + ".log").open("w", encoding="utf-8", buffering=1) as log,
        contextlib.redirect_stdout(log),
        contextlib.redirect_stderr(log),
    ):
        try:
            run(args)
        except Exception as exc:  # noqa: BLE001 - report the child process diagnostic to the menu
            traceback.print_exc()
            notify("Příprava se nezdařila. " + str(exc)[:180])
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
