# Flying world integration

For ordinary flights, use `run_flying.ps1`. See the [flight menu and local scenery worker](../../docs/scenario-installed-packages.md#flight-menu) for setup, source coverage, airport selection and offline operation.

## Original regional world checkpoint

The canonical startup map, Blueprint and baseline material are preserved. This correction extends the saved terrain checkpoint with installed road/water surfaces, 6,941 forest instances, a three-LOD canopy mesh, wind audio, weather visibility fog and day/dusk lighting. It is not complete regional-world or Shipping acceptance.

## Runtime contract

`AFlyingRegionalWorld` consumes the existing selected-package runtime and generation. It revalidates installed members and binds only an exact package ID, manifest SHA-256 and georeferenced origin. It discovers audited `UFlyingRegionalWorldAssets` bundles in the cooked `/Game/Flying/Regional` directory through searchable identity tags. The constructor's existing asset is a load optimization; it does not select a region. A different installed package needs its own audited saved bundle; unsupported identities clear rendering. Relocated data roots resolve through the same shared selection interface.

Terrain, runway, road and water meshes stay at full resolution. Road and water classification masks are draped on the exact converted terrain vertices, retaining the source triangle diagonal and adding respectively 0.02 m and 0.03 m. These are presentation offsets, not physics providers. CoreSim retains contact authority. Vegetation uses a HISM component, deterministic forest-mask thinning and installed DMP-minus-DMR canopy heights, with three authored distance LODs. It has no contact collision and no distance culling that could hide critical obstacles.

Regional wind volume and pitch follow the current CoreSim wind snapshot; visibility drives fog. `SetDusk` exposes deterministic day/dusk light states. The wind waveform is periodic seeded filtered noise generated offline and saved as a looping sound asset. This is basic atmosphere presentation; precipitation particles and final visual quality remain open.

## Offline reproduction

1. Materialize project data `data/asset-sources/world` under `.forgemind-tmp/managed/world`. It includes the installed input, official grids, arrays, FBX exports, instance transforms, waveform and recipes. Private source lineage does not establish redistribution permission.
2. To regenerate terrain, use `prepare_sources.py <installed-package> <sources>` with installed NumPy, rasterio and pyproj. It verifies all installed hashes and reuses the official regional transform with network disabled.
3. Run `prepare_layers.py <sources>`, then the probed Blender with `--background --python-exit-code 1 --python Tools/WorldIntegration/export_blender.py -- <sources>`. Use `--thematic` to export only new thematic meshes. FBX units/handedness are compensated explicitly and imported bounds are checked within 0.01 m.
4. Record current-session native preflight outside the canonical baseline. Materialize or link the same installed fixture at `.forgemind-tmp/managed/regional-airport-navigation` for `Tools/ScenarioPackageIntegration/preflight.mjs`; this harness path is never a runtime default.
5. Compile only through the structured Unreal build tool. Invoke `author_world.py` through the structured Unreal Python author tool, with the baseline's short checkout `/.ddc` LocalDataCachePath and AndroidFileServer disabled. Existing materials are reused to avoid the reproduced rooted-material assertion.
6. Require the current `authoring.json` and `WORLD_AUTHORING_CHECKPOINT_SAVED` marker. The script saves/loads packages, checks import bounds/LOD, rejects unselected startup, verifies shared selection, forces registry resolution, checks instance counts and relocates the data root.
7. Publish the entire sources directory and authoring outputs at the mandated project-data destinations. Copy current reports into `docs/validation/world-integration`. Validate with `node Tests/world_integration_checkpoint_test.mjs` and `python Tests/world_source_audit_test.py`.

All manifest members, original imagery, imports, instance payloads, audio and recipe identities are audited before saving. Meshes and bundle carry source/manifest/import/recipe metadata.

## Remaining acceptance

See `docs/validation/world-integration/defects.json`. The installed input lacks building footprints and landmark models; 603 of 612 mast records have no height; the remaining nine are not yet authored. Do not invent these objects or promote this private pilot package to production coverage. Trace-based terrain/wheel contact comparisons, origin-shift continuity, runtime captures, frame-time observations and final Shipping visual inspection remain required. Vertex quantization, import bounds and Editor package binding do not prove these criteria.

The current local stable-diffusion.cpp/model probe succeeds without network access. Its 128x128 two-step output is only a capability probe, not a production texture. Backend, model hash, prompt, parameters and output hash are recorded in `local-image-probe.json`.

## Experimental LKCTRE flight in UE 5.8

Use the integrated Flying 2.0 checkout with the private world bundle installed.
The flight switch selects LKCTRE explicitly. The existing editor preview, selected-package
eligibility rules and normal startup remain separate. This local test uses an unvalidated
grass strip and Flying Trainer One with a [licensed Skyhawk visual](SKYHAWK.md).
It grants no real-world or release approval.

The 10 km square uses 25 source tiles centred on the original LKCTRE detail.
The first build needs the original private detail manifests plus Blender 5.3,
SciPy, Pillow 13 and pydelatin 0.4.0 in the regional Python environment.
Use `-FetchSources -RebakeLandscape -Check` once for explicit network acquisition
and a full bake. Use `-RebakeLandscape` after modifying source data or landscape
recipes. Subsequent `-Build` runs reuse the local tile cache. Flight is offline.

ČÚZK provides DMR 5G and DMP 1G sampled at 2 m, DMP OK sampled at 1 m
for outer roofs, orthophoto sampled at 0.5 m for vegetation classification,
INSPIRE BU and ZABAGED features for buildings, land cover and transport.
The central airport retains its existing measurements and hand edits.
The generator assigns plausible crop species to mapped arable land and
continues the airfield parcels. These choices do not report actual crop use.
See `unreal/Saved/LKCTREFlight/landscape.json` for hashes and counts.
Source URLs and digests are cached in `.forgemind-tmp/managed/lkctre-10km`.

```powershell
# Rebuild from source and run all three graphical tests
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -Build -Check
# Open the locations menu
.\Tools\WorldIntegration\run_flying.ps1
# Verify both menu flights and the terrain crossing using an isolated installation
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -MenuCheck
# Direct training flight on runway 15
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -Direct
# Replay the last direct flight
.\Tools\WorldIntegration\run_lkctre_flight.ps1 -Replay
```

The Win64 build needs VS 2022 C++, CMake, UE 5.8 with Cesium, the regional pipeline Python
environment (NumPy, pyproj, rasterio, shapely), and the [pinned JSBSim 1.2.3 archive](https://codeload.github.com/JSBSim-Team/jsbsim/zip/570e8115a102df8f877b11e0e59b964ea483e3c0)
at `.forgemind-tmp/jsb/src.zip`. The build verifies the archive digest before extraction.
Keep the source archive, private survey data, generated files and DLL local. Rebuild after
changing the aircraft, C++ code or regional data. The launcher uses UnrealEditor.exe
in game mode. The menu uses the [local catalog and terrain store](../../docs/scenario-installed-packages.md#flight-menu).
The first menu launch seeds the airport list. A direct flight
starts with the engine off, brakes set and 40% flaps.
Use `-ColdDark` for the manual start. The [LKCTRE trainer guide](TRAINER.md)
covers the four F7 pages, control sequence, reference conditions and checks.

| Input | Simulation control |
|---|---|
| I / J | Toggle ignition with assisted start by default / hold the manual starter |
| F7, 1–4 | Engine and power, navigation and radio, load and fuel, failures |
| G / Z | Toggle the moving map / engage heading and altitude hold or disengage autopilot |
| X / K | Swap COM frequencies / call the active simulated channel |
| B / Space | Toggle parking brake / hold wheel brakes |
| W / S | Increase / decrease throttle |
| Down / Up | Pull / push elevator |
| Left / Right | Roll |
| A / D | Rudder and nosewheel |
| F | Cycle flap settings |
| Page Up / Page Down | Trim |
| C | Switch between the cockpit and chase camera |
| Mouse | Look around the cockpit or orbit in chase view |
| Right click in cockpit | Toggle the instrument view and restore the previous pilot look |
| Left click in instrument view | Press a button, toggle a switch, pull or reset a breaker |
| Left drag up/right or down/left, mouse wheel | Increase or decrease the highlighted dial or lever |
| Middle mouse button | Return to the forward pilot view |
| P | Cycle clear, scattered clouds, rain, fog, then clear again |
| F6 | Open or close weather settings during a manual flight |
| Up / Down in weather settings | Select a row |
| Left / Right or mouse wheel in weather settings | Change the selected value |
| Enter in weather settings | Return to flying with the selected settings |
| N | Jump to midnight during the day (06–18) or noon at night |
| T / Shift+T | Move local time one hour forward / backward |
| V or Y | Cycle clock speed through 1x, 60x, 600x, 3600x and HOLD |
| H | Toggle flight data |
| R | Restart after the end of a flight |
| Alt+F4 | Close game window |

Gamepad support covers left-stick pitch and roll, right-stick yaw and left-trigger braking.
Use `-Stick 0` for the first WinMM device with X/Y, reversed Z throttle and R twist.
Optional `-Pedals 1` uses that device's Z rudder and X/Y toe brakes. Device IDs,
calibration and axis directions depend on hardware. Check them before using full power.

In chase view, the heading scale follows true heading even while orbiting.
The left tape shows indicated airspeed (IAS) and ground speed (GS) in knots.
The right tape shows height above terrain (AGL) and altitude above mean sea
level (MSL) in metres. AGL uses the aircraft reference point, so it remains
above zero with the wheels on the ground. The bottom instruments show RPM,
throttle, mixture, aircraft attitude, flaps, trim and vertical speed in m/s.
The wind readout uses the direction the wind comes from in true degrees and
speed in knots. H hides or restores the overlay in either flight view.

The cockpit view turns independently of flight controls. The left display combines
attitude with heading, airspeed and height above ground. The right display shows
engine data, wind from true north in degrees with speed in knots, and visibility.
Right click in the live cockpit to focus on the panel. This view hides the yokes
and keeps flying. The pointer highlights the selected control and the bottom strip
shows its value. Right click again to return to the pilot view. C exits to chase view.

* THR, MIX and TRIM are throttle, fuel mixture and elevator trim. Drag or use
  the wheel. The blue control operates trim on this fixed-pitch trainer. Click
  TRIM to centre it. Moving a connected throttle lever takes control back.
* BAT supplies the starter, flap switches, lights and displays. IGN uses the
  same ignition and starter mode as I. FUEL closes or opens the supply.
  Cutting mixture or fuel stops combustion. Battery power alone cannot stop
  a running magneto ignition engine. BRK toggles parking brake like B. UP and
  DN step through the 0%, 40% and 100% flap settings.
* NAV and LDG sit just to the right of the blue trim control. Left click NAV
  for the red left, green right and white tail position lights. LDG operates the
  forward beam in the left wing. Both switches start off. They keep their selected
  positions when BAT cuts power. The engine can be stopped.
* DIM, CAB, PFD, MFD, MAP and FLD select panel lighting, cabin lighting, the
  two displays, map lighting and flood lighting. Each circuit has a dimmer on
  the left, a rocker switch below and a push/pull breaker on the right. Amber
  indicates a selected circuit without power. This is a simplified electrical model.
* Both displays offer flight, engine, controls, weather, local position and
  reference pages via PFD / ENG / CTL / WX / POS / REF. The left keys select
  speed and height sources and units. HDG, SPD and ALT knobs adjust shared
  reference markers. Click a knob or its right-side key to sync to the measured
  value. BUG toggles the markers, RST resets units and references. These
  markers do not engage an autopilot. BRT changes brightness on that display.

The local clock starts at noon at 1x. To start at 19:30 and run a full day
in 144 seconds, use `run_lkctre_flight.ps1 -StartHour 19.5 -DayRate 600`.
The other supported rates are 0 (hold), 1, 60 and 3600. The HUD shows local
time and clock speed in both views. The clock wraps at midnight. Changing
its speed leaves flight physics, weather transitions and rain at normal speed.

The sky repeats a representative day at the package origin. Spring, summer,
autumn and winter use solar declinations of 10, 20, -7 and -20 degrees.
The local offset is UTC+2 except in winter (UTC+1). The opposite moon, star field
and which modelled windows are lit are visual approximations. The simulation
does not track a real calendar, lunar phases or astronomical star positions.

At dusk the simulation lights up selected windows, roads near groups of
buildings and the strip. Each window has its own stable threshold. Most
lights go out between 21:00 and 00:45. A small fraction stays on overnight
and early risers appear before dawn. Street and runway lights remain on
until dawn. The runway shows white edges, a green threshold on approach
and a red far end. These are simulated installations. During `-Build`,
`bake_flight_lights.py` derives `night.bin` from local roads, buildings,
terrain heights and the same strip mesh used by the flight model.
The LKNIGHT4 file adds paved road segments for tyre sounds. The bake keeps
all main-road lights and removes a quarter of the surviving local street
lights, preferring crowded positions and spacing the omissions apart.
`streetlights.json` records the counts and file hash. Street lamps use their
own additive material, a softer ground mask and the existing 32 nearby
spotlights. The aircraft and strip continue to use `M_FlightBeacon`.

The regional flight uses a stereo procedural synthesizer on Unreal's audio
render thread. JSBSim supplies RPM, shaft horsepower, engine state and ground
contact. The two-blade propeller and four-stroke exhaust follow crank speed.
C crossfades between filtered cockpit reflections and the exterior sound.
Ground speed, paved road proximity, braking and strut movement control the
tyres and suspension. LKCTRE's strip is grass. The road index only affects
sound. Airspeed, turbulence, rain, snow, daylight, cockpit switches and flaps
drive additional layers. No aircraft sample library is required.

New `LKFLT003` files record flight controls, weather preset, cockpit state,
trainer commands, the ten climate settings, local time and clock speed at
each 240 Hz step. The reader defaults missing trainer commands for `LKSKY002`
files and also supports `LKDAY001` files with the original weather presets. CSV adds `localSeconds` since midnight
and `dayRate`, plus `navLight` and `landingLight` for powered lights. Replay restores these values regardless of camera position.
Older `LKPANEL1` and `LKWEATH1` files use the launcher clock. Recordings without panel data default
to full mixture, starter power and the original two instrument pages.

The flight DLL runs JSBSim at 240 Hz and starts in calm air. P selects local
CoreSim presets with a 2.5 second transition. Wind including gusts and turbulence
is applied to JSBSim, and wetness scales wheel friction. The same weather sample
drives the HUD, cloud layer, daylight, fog, rain and window droplets. The HUD
shows the selected target and the current wind speed and visibility. Visibility
and wetness are approximations. The presets require no online weather service.
Replay follows recorded weather, with free camera control. Legacy recordings
without weather data play in calm air.

F6 adds storm, showers and snow to the four quick presets. The panel shows
rounded targets. Edit wind speed (m/s), direction from true north, cloud
cover, base above sea level, precipitation, visibility, season and quality
during flight. Arrow keys operate the menu while it is open. The aircraft
keeps flying and joystick inputs remain active. Snow selects winter.
AUTO advances a local weather sequence every 90 simulation seconds and blends
each new target over 35 seconds. Editing a weather value returns to manual.
ECO is the default. HIGH increases cloud and shadow sampling, precipitation
particles, chimney smoke and the distance and update rate of traffic.
Weather is simulated locally. Sun glare, a rainbow opposite the sun in
showers, lightning, distance-delayed thunder, valley fog, windshield runoff,
wet roofs and puddles are visual or audio effects. Water ripples and roadside
ditches are shaded on the surface. Winter suppresses grass and crop meshes
and changes the ground, roofs and some tree colours. There is no snow depth
or ice accumulation model.

`bake_country.py` combines the local terrain, roads, building footprints,
land use and electricity network into `country.bin`. It reads power lines
and poles from the installed navigation directory. Church and chapel sites
come from local building records. Individual species, added poles, heights,
the lookout site, parked cars, gardens and animal positions are procedural.
Vehicles, farm equipment and birds follow local paths with no traffic or
collision simulation. `country.json` reports static counts by mesh and
moving counts separately. `bake_tree_atlas.py`, `build_country.py` and
`author_country.py` create reusable assets including spruce, pine and birch
with three levels of detail. They reuse the existing tree locations.
The original editor preview assets remain unchanged. After upgrading,
run `-Build` so the road and lamp atlas, materials and flight DLL match.

The ground callback transforms ECEF
wheel queries into the same local east/south/up triangle coordinates used by the renderer.
The runway takes priority. The flight terrain uses adaptive triangulation of the new
DMR tiles with shared 2 m edges and the exact airfield rim. All plant positions
are resident. Only nearby 3D grass and crop instances are drawn over the
distance-dependent canopy material. Rolling and braking factors distinguish the
strip from rough ground. No obstacle collisions or streaming are implemented. Leaving
the finite terrain ends the session. Aerodynamic coefficients, high-angle lift falloff,
surface factors, actuator travel and the cockpit are approximations.

`-Check` generates a closed-loop circuit using only control inputs. Unreal re-simulates
these commands, checks the actor transform against regional coordinates, and writes
eighteen flight screenshots and five additional region views. The circuit
runs the clock at 600x from 60 s to 204 s and verifies the midnight wrap.
The check compares sky colours at noon, sunset, midnight, dawn and noon again.
It also tests hour stepping, night in rainy weather (`clock-rain-night.png`),
all five clock settings, and clock replay. Two additional game runs
exercise keyboard and mouse events and replay recorded controls including weather.
The check tests for bright digits against dark instrument backgrounds in the
exterior speed, height and heading windows, including takeoff and landing.
It also presses C and H in rain and checks the overlay in `exterior-rain.png`,
`exterior-hidden.png` and `exterior-restored.png`.
The check saves five cockpit views as `wx-*.png`, checks camera angles, wind,
visibility, precipitation and friction, and compares replay telemetry byte for byte.
It then exercises all 69 panel targets, including wheel and drag input, checks
the engine, switches, breakers and display pages and saves `panel-controls.png`,
`panel-power.png` and `panel-reference.png`. The same check operates NAV, LDG
and BAT with the mouse, compares `lights-on.png` with `lights-off.png` and
records the pilot and switch views. After landing, `village-evening.png`,
`village-late.png` and `village-night.png` show the same street at 21:30,
23:00 and 02:00. `strip-approach.png` shows both runway ends. The
`village-overflight.png` view looks across the runway at 02:05 from 335 m
above the local origin. Seasonal comparisons use the same camera at noon.
The circuit must end on the
runway with engine off. See `unreal/Saved/LKCTREFlight/verified.json`, `check.csv`,
`input.csv`, `input-replay.csv` and `check.log`. Time values are simulation seconds.
Positions in the event arrays are along and across the runway in metres from its centre.
The check also exercises F6, a storm, snow, seasons, custom wind and an
automatic transition. The `climate-*.png` and `country-*.png` views show
the settings, runway and seasonal landscape. The default checks log thunder
with audio disabled. Run `run_lkctre_flight.ps1 -Check -SoundCheck` to enable
the audio mixer during the control and circuit tests. In
`unreal/Saved/LKCTREFlight`, `flight-sound-unreal.wav` contains the first
45 seconds at 48 kHz of the control test synth output, before device gain
and mixing with thunder. The capture buffer holds 2,160,000 stereo frames.
`flight-sound-preview.wav` demonstrates the same synth with a scripted
24-second sequence. `audio-verification.json` includes the live callback
checks and isolated 44.1/48 kHz renders. Use `-Check -Profile` for two additional
CSV profiles (1080p input sequence and 720p circuit) in
`unreal/Saved/Profiling/CSV`. The rapid clock and camera jumps, accelerated
physics and captures affect frame times.

The interactive session writes `last.bin` and `last.csv` and replaces these on the
next manual launch. Replay assumes the same model, DLL, terrain and package revision.

## Configured regional preview

Use the common runner with a versioned JSON profile and an installed regional
package. For a second airport, copy the shape of the profile below and enter
that airport's ID and source bounds. No Python or Unreal changes are needed.

~~~powershell
& .\Tools\WorldIntegration\run_regional_preview.ps1 -Profile C:\Data\my-airport.json -InstalledRegion C:\Data\installed-region
# Reference profile and checkout-local sources
& .\Tools\WorldIntegration\run_regional_preview.ps1 -InstalledRegion .forgemind-tmp\managed\regional-airport-navigation
~~~

~~~json
{
  "schemaVersion": "flying.regional-preview-profile.v1",
  "airportId": "LKCTRE",
  "runwayId": "15-33",
  "bounds5514": [-601026, -1081096, -600002, -1080072],
  "terrainSpacingM": 2,
  "orthoSpacingM": 0.5,
  "buildingSpacingM": 0.5,
  "sources": { "directory": "./source-exports" },
  "localEdits": {}
}
~~~

- `airportId` selects an entry in the installed airport database. Set `runwayId`
  when the airport has multiple audited runway surface files. The bounds must
  contain the airport reference and selected runway.
- Bounds and edit vertices are in S-JTSK / Krovak East North (EPSG:5514) in
  meters. Bounds may be rectangular. Both dimensions must align with the
  configured grids. The elevation grids use Bpv.
- `sources.directory` is relative to the profile file and can be overridden
  with `-DetailInputs`. The base folder uses the existing checked
  `detail-inputs.json` format with DMR and DMP GeoTIFFs, the orthophoto JPEG and
  its extent metadata, and the forest, road and water GeoJSON masks.
  `-AcquireBaseSources` can populate these base files from ČÚZK for the configured
  bounds. The build reuses local files once prepared.
- Optional `network/`, `appearance/` and `buildings/` folders carry their
  own manifests. Use the network exports for classified asphalt, gravel and
  dirt roads, the appearance inputs for procedural ground and 3D crops, and the
  buildings folder for audited footprints and roof heights.
- `localEdits.treeBelts` maps names to line coordinates.
  `localEdits.fieldOutlines` lists polygons for fields without assigned crops.
  Each `localEdits.cropParcels` entry has an `id`, a projected `outline`, an
  east/north row `direction` and a `species` of `maize`, `rapeseed` or `wheat`.
  The checked-in [LKCTRE profile](profiles/lkctre.json) is a complete example.
  Its legacy edits reproduce the earlier base-source-only setup.
- `-PrepareOnly` creates the source bundle and Blender exports without
  starting Unreal. `-ReusePreparedSources` requires matching profile and package
  hashes. The editor uses one active preview bundle in this checkout. Prepared
  source bundles and reports for other profiles are kept in separate folders.

## LKCTRE visual pilot

Run this in a separate checkout with Windows, UE 5.8.x (5.8.2 or newer), Cesium 2.29.1, Blender, Python and Node. Close that checkout's Unreal Editor before building. Keep the existing installed regional package as the input.

```powershell
& .\Tools\WorldIntegration\run_lkctre_pilot.ps1 -InstalledRegion $env:FORGEMIND_FLYING_PREVIEW_REGION
```

`-DetailInputs` accepts a folder produced by `lkctre_detail.py`. With no folder supplied, the script acquires the bounded ČÚZK inputs once and retains them under `.forgemind-tmp`. The build and Unreal import use local inputs. The 1,024 m square uses a 2 m DMR/DMP grid, 0.5 m/px orthophoto and projected ZABAGED features for vegetation exclusions. This profile authorizes rendering only the pilot square and the installed runway. It is intended for visual checks around LKCTRE in the test checkout.

The save gate checks actual imported UV0 coverage, current source and FBX hashes, three tree LODs, package binding and live tree and grass instance counts. After it passes, select the copied installed package in `FlyingStartup`, switch off fog if visibility prevents inspection and check the runway and nearby features against the orthophoto. Inspect trees and individual grass blades from the ground, then check canopy appearance and grass culling from a low pass. Compare the view to the previous regional checkpoint before choosing a larger area. Ground-start eligibility and flight physics continue to use the installed package.

After validation, the runner enables the player preview in this checkout. Open
`FlyingStartup` and click **Play**. The editor preview validates the installed
package against the saved regional bundle, starts the player above the patch,
and aims the camera at the terrain. The `LKCTRE preview ready` log entry records
the bound meshes and vegetation. This is a terrain inspection mode. The normal
flight scenario continues to require a valid start bound to its selected package.

The detail terrain retains the source mesh at LOD 0 and generates distant LODs
with triangle targets of 25% and 6.25%. The save check verifies the actual
triangle counts. Grass stays near the camera and does not cast separate shadows.
Use `stat unit` with the same view and render settings before comparing frame times.

Add `-OpenPreview` to open the editor after validation. On an existing LKCTRE
checkout, run with `-ReusePreparedSources` and the already installed package
path to reuse the generated GIS and Blender inputs.

### LKCTRE buildings

The local building layer uses ČÚZK INSPIRE BU footprints, ZABAGED footprints matched
to unambiguous point-only records, 0.5 m DMP OK surface elevations and DMR 5G
terrain elevations. Use the same S-JTSK extent and Bpv height datum for all
height processing. Place the three bounded building exports and their
URL/license/SHA-256 records (`buildings.json`) under `<DetailInputs>/buildings`.
The runner uses these files to recreate the assets offline after its Python
dependencies are available. The building data is credited to ČÚZK under CC BY 4.0.
The source bundle records the heights and type selection per feature, along
with unresolved records. It uses INSPIRE `currentUse` where available and
footprint and roof dimensions to distinguish barns from smaller outbuildings.
Roof forms are inferred from the surface elevations. Local architectural
references inform the procedural windows, doors, masonry and cladding, and
roof details. The mesh is visual-only.

The tools share the offline conversion, Blender export and Unreal import
workflow. `lkctre_detail.py` and `lkctre_land_cover.py` supply the pilot bounds,
runway exclusions, digitized tree belts, field boundaries and crop choices.
`lkctre_roads.py` makes surface masks from ZABAGED line classes and assigned
widths. `lkctre_buildings.py` fits roofs to each footprint on the measured
terrain. `lkctre_building_appearance.py` applies the procedural styles. Another
area needs its own validated sources and geographic settings before these
detail layers can be generated.

### Vegetation trial

The trial adds low grass outside the edges of the installed runway mesh,
fills the western tree row digitized from the orthophoto, and draws
relief rows inside one cropped field. Heights for the new trees are illustrative. The new crop mesh is visual-only. The pilot
manifest reports the added trees, shoulder clumps and crop rows and records the
two test views in local coordinates.

Run the pilot with `-Benchmark` to open the editor, start Play and capture 180
frames from each view. The first is a stationary player view 1.7 m above the
shoulder; the second moves at 28 m/s from a nominal height of 46 m. Leave the
viewport visible and the mouse still. The frame profiles and player screenshots
are captured separately. The report and screenshots are bundled under
`unreal/Saved/LKCTREPreview` and sent back to ForgeMind when Taildrop is available.

### Install the integrated ForgeMind scene data

The repository carries the generator, profiles and package binding. The two
authored scenes and their source data are distributed together through private
project data. Keep the data outside Git. Close the editor, extract the private
bundle, and run from the project checkout.

~~~powershell
& .\Tools\WorldIntegration\install_regional_world.ps1 -Bundle C:\Data\Flying-2.0-world
~~~

The installer verifies the publication manifest and file hashes before copying.
The existing 10 km base scene is installed under `/Game/Flying/Regional`.
The LKCTRE detail scene lives under `/Game/Flying/RegionalPreview/LKCTRE`.
The simulator resolves the base scene from the selected installed package.
Use `-Preview` with the installer to select the detail scene for Play in Editor.
The regional authoring runner also selects it after a validated build.
To return to normal editor startup, remove the local
`.forgemind-tmp/world-integration/player-preview.enabled` marker.
The two scenes use the same audited installed package and coordinate origin.
