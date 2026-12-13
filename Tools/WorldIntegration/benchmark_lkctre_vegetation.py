"""Measure the authored LKCTRE trial in the real player viewport, with two repeatable views."""
import csv
import gzip
import io
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import time
import uuid
import zipfile

import unreal as ue

ue.EditorPythonScripting.set_keep_python_script_alive(True)
project = Path(ue.Paths.convert_relative_path_to_full(ue.Paths.project_dir())).resolve()
saved = project / "Saved"
reports = project.parent / ".forgemind-tmp" / "world-integration"
authored = json.loads((reports / "authoring.json").read_text(encoding="utf-8-sig"))
trial = authored["detail"]["vegetationTrial"]
profile_dir = saved / "Profiling" / "CSV"
token = uuid.uuid4().hex[:8]
output = saved / "LKCTREPreview" / f"vegetation-{token}"
output.mkdir(parents=True)
levels = ue.get_editor_subsystem(ue.LevelEditorSubsystem)
editor = ue.get_editor_subsystem(ue.UnrealEditorSubsystem)
view_names = ("ground", "flyover")
report = {"engine": authored["engine"], "manifestSha256": authored["manifestSha256"],
          "vegetationTrial": trial, "framesRequestedPerView": 180, "views": {}}
state = {"phase": "play", "view": 0, "started": time.monotonic()}
report["editorBackgroundThrottleOverride"] = (
    "bThrottleCPUWhenNotForeground=False" in ue.SystemLibrary.get_command_line()
)


def profiles():
    return set(profile_dir.glob("*.csv")) | set(profile_dir.glob("*.csv.gz"))


def summarize_profile(profile):
    try:
        data = profile.read_bytes()
    except PermissionError:
        return None
    if profile.suffix == ".gz":
        try:
            data = gzip.decompress(data)
        except (gzip.BadGzipFile, EOFError):
            return None
    records = list(csv.DictReader(io.StringIO(data.decode("utf-8-sig"))))
    summary = {}
    for name in ("FrameTime", "GameThreadTime", "RenderThreadTime", "GPUTime"):
        values = []
        for record in records:
            try:
                value = float(record.get(name) or 0)
            except ValueError:
                continue
            if math.isfinite(value) and value > 0:
                values.append(value)
        if values:
            values.sort()
            summary[name] = dict(samples=len(values), meanMs=statistics.mean(values),
                                 medianMs=statistics.median(values), p95Ms=values[math.ceil(.95 * len(values)) - 1])
    frame = summary.get("FrameTime")
    if frame is None or frame["samples"] < 180:
        return None
    return dict(counters=summary, averageFps=1000 / frame["meanMs"], medianFrameFps=1000 / frame["medianMs"])


def finish():
    ue.unregister_slate_post_tick_callback(state["handle"])
    (output / "vegetation-benchmark.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    bundle = output / f"Flying-LKCTRE-vegetation-{token}.zip"
    with zipfile.ZipFile(bundle, "w", zipfile.ZIP_DEFLATED) as z:
        for path in output.iterdir():
            if path.suffix in {".json", ".png"}:
                z.write(path, path.name)
    ue.log(f"LKCTRE_VEGETATION_BENCHMARK {bundle}")
    tailscale = shutil.which("tailscale") or str(Path(os.environ["ProgramFiles"]) / "Tailscale" / "tailscale.exe")
    if Path(tailscale).is_file():
        with (output / "transfer.log").open("w") as log:
            subprocess.Popen([tailscale, "file", "cp", str(bundle), "forgemind:"],
                             stdout=log, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW)


def desired_pose(name, region, fraction=0):
    view = trial["views"][name]
    location = ue.Vector(*view["startCm"])
    if name == "flyover":
        location += (ue.Vector(*view["endCm"]) - location) * fraction
    transform = region.get_actor_transform()
    position = ue.MathLibrary.transform_location(transform, location)
    aim = ue.MathLibrary.transform_location(transform, ue.Vector(*view["targetCm"]))
    return position, ue.MathLibrary.find_look_at_rotation(position, aim)


def vector_values(value):
    return [getattr(value, axis) for axis in ("x", "y", "z")]


def camera_evidence(camera, expected):
    position, rotation = expected
    actual = camera.get_camera_location()
    actual_rotation = camera.get_camera_rotation()
    error_cm = math.dist(vector_values(position), vector_values(actual))
    error_deg = max(abs((getattr(rotation, axis) - getattr(actual_rotation, axis) + 180) % 360 - 180)
                    for axis in ("pitch", "yaw"))
    return dict(expectedLocationCm=vector_values(position), actualLocationCm=vector_values(actual),
                positionErrorCm=error_cm, angleErrorDegrees=error_deg,
                valid=error_cm < 30 and error_deg < 2)


def tick(_delta):
    now = time.monotonic()
    elapsed = now - state["started"]
    try:
        world = editor.get_game_world() if levels.is_in_play_in_editor() else None
        controller = ue.GameplayStatics.get_player_controller(world, 0) if world else None
        pawn = controller.get_controlled_pawn() if controller else None
        if not pawn:
            if state["phase"] != "play" or elapsed > 40:
                raise RuntimeError("The LKCTRE player did not start or Play ended during the benchmark.")
            return
        if not isinstance(pawn, ue.DefaultPawn):
            raise RuntimeError("Expected the LKCTRE preview pawn.")
        if state["phase"] == "play":
            actors = ue.GameplayStatics.get_all_actors_of_class(world, ue.FlyingRegionalWorld)
            regions = [a for a in actors if a.get_loaded_mesh_count() == authored["loadedMeshCount"]]
            if len(regions) != 1:
                if elapsed > 40:
                    raise RuntimeError("The vegetation trial meshes did not load.")
                return
            region = regions[0]
            if region.get_vegetation_instance_count() != authored["vegetationInstanceCount"] or (
                    region.get_grass_instance_count() != authored["grassInstanceCount"]):
                raise RuntimeError("The active vegetation counts differ from the authored trial.")
            report["runtime"] = dict(loadedMeshes=region.get_loaded_mesh_count(),
                                     trees=region.get_vegetation_instance_count(), grass=region.get_grass_instance_count())
            if authored.get("cropInstanceCount"):
                crops = {name: region.get_crop_instance_count(ue.Name(name)) for name in authored["cropInstanceCount"]}
                if crops != authored["cropInstanceCount"]:
                    raise RuntimeError("The live crops differ from the authored instance counts.")
                report["runtime"]["crops"] = crops
            manager = ue.GameplayStatics.get_player_camera_manager(world, 0)
            if not manager:
                return
            state.update(phase="settle", started=now, region=region, camera=manager,
                         fraction=0, clearSince=None, captureTick=0)
            for command in ("t.MaxFPS 0", "t.IdleWhenNotForeground 0", "r.VSync 0"):
                ue.SystemLibrary.execute_console_command(world, command, controller)
            elapsed = 0

        name = view_names[state["view"]]
        phase = state["phase"]
        # The player camera cache updates a frame later. Validate the previously issued pose.
        pose = desired_pose(name, state["region"], state["fraction"])
        observed = camera_evidence(state["camera"], pose)
        if phase != "screenshot" and (not observed["valid"] or name == "flyover"):
            position, rotation = pose
            pawn.set_actor_location_and_rotation(position, rotation, False, True)
            controller.set_control_rotation(rotation)
            if not observed["valid"]:
                controller.set_view_target_with_blend(pawn, 0)
        if phase == "settle":
            if observed["valid"]:
                if state["clearSince"] is None:
                    state["clearSince"] = now
            else:
                state["clearSince"] = None
            if elapsed > 25:
                raise RuntimeError(f"The player camera could not hold the {name} view: {observed}")
            if state["clearSince"] is not None and now - state["clearSince"] >= 4:
                report["views"][name] = dict(startCamera=observed)
                state.update(phase="profile", started=now, existingProfiles=profiles(), captureTick=0)
                ue.SystemLibrary.execute_console_command(world, "CSVProfile Frames=180", controller)
        elif phase == "profile":
            if not observed["valid"] and name == "ground":
                raise RuntimeError(f"The ground camera changed during FPS capture: {observed}")
            if name == "flyover":
                state["captureTick"] += 1
                # Spread the same flight path over the requested frame sample on different GPUs.
                fraction = min(.98, .98*state["captureTick"]/176)
                position, rotation = desired_pose(name, state["region"], fraction)
                pawn.set_actor_location_and_rotation(position, rotation, False, True)
                controller.set_control_rotation(rotation)
                state["fraction"] = fraction
            complete = None
            for candidate in sorted(profiles() - state["existingProfiles"]):
                if candidate.exists() and time.time() - candidate.stat().st_mtime >= 1:
                    complete = summarize_profile(candidate)
                    if complete:
                        break
            if complete or elapsed > 95:
                result = report["views"][name]
                result.update(complete or {"error": "No complete Unreal CSV capture"})
                if complete and 330 <= complete["counters"]["FrameTime"]["medianMs"] <= 336:
                    result["measurementIssue"] = "Editor cadence pinned near 333 ms"
                state.update(phase="frame", started=now)
        elif phase == "frame":
            if elapsed > 15:
                raise RuntimeError(f"The camera did not settle on the {name} screenshot: {observed}")
            if observed["valid"] and elapsed >= .7:
                report["views"][name]["screenshotCamera"] = observed
                screenshot = output / f"{name}.png"
                state.update(phase="screenshot", started=now, screenshot=screenshot,
                             shotRequested=time.time(), shotFallback=False)
                ue.SystemLibrary.execute_console_command(
                    world, f'HighResShot 1 filename="{screenshot.as_posix()}"', controller)
        elif phase == "screenshot":
            screenshot = state["screenshot"]
            if not observed["valid"]:
                raise RuntimeError(f"The player camera changed during {name} screenshot: {observed}")
            if not screenshot.is_file() and elapsed > 5 and not state["shotFallback"]:
                ue.SystemLibrary.execute_console_command(world, "Shot", controller)
                state["shotFallback"] = True
            if not screenshot.is_file() and state["shotFallback"]:
                shot = next((p for p in (saved / "Screenshots").glob("*/*.png")
                             if p.stat().st_mtime >= state["shotRequested"]
                             and time.time() - p.stat().st_mtime >= 1), None)
                if shot:
                    shutil.copyfile(shot, screenshot)
            if elapsed <= 16 and (not screenshot.is_file() or time.time() - screenshot.stat().st_mtime < 1):
                return
            if not screenshot.is_file():
                report["views"][name]["screenshotError"] = "The player viewport did not write the screenshot"
            if state["view"] + 1 == len(view_names):
                finish()
            else:
                state.update(phase="settle", view=state["view"] + 1, started=now, fraction=0, clearSince=None)
    except Exception as error:
        report["error"] = str(error)
        finish()


if not levels.is_in_play_in_editor():
    levels.editor_request_begin_play()
state["handle"] = ue.register_slate_post_tick_callback(tick)
