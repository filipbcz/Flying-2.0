# Installed regional scenario packages

The sole selection authority is CoreSim's
`SelectedPackageRuntime` in `core_sim/include/flying/core_sim/selected_package.hpp`.
Select a configured data root, relative installed-package directory and installer-trusted
SHA-256 of `install-manifest.json`. No package is selected by default. Do not derive
the trusted hash from a potentially modified installed manifest in production; the
integration harness computes it only for its runner-managed input.

`current()` publishes validated package identity/version/hash, canonical data root and
package location, geographic CRS/bounds, metadata-derived origin, generated safe-start
records and a generation token. The airport metadata reference point defines the package
origin; local runway meshes can retain their own per-airport origins. Consumers must
retain the generation and invalidate cached state when it changes. Successful and failed
selection attempts, and clear, invalidate prior selections. Selection and starts validate
all manifest members; paths resolving outside the root/package are rejected.

Unreal callers use `UFlyingInstalledPackageLibrary::SelectInstalledPackage` once and
both widgets enumerate `GetPackageLocations`. This is a bridge to the same CoreSim
instance, not a second selection service. Saved scenarios record the package manifest
hash; loading requires the same validated package and explicitly rebinds the generation.
Old fixture-only scenario saves must be rebound to installed package identities.

Ground starts require generated eligibility, active/verified airport metadata,
production-validated and manually verified runway metadata, checksum-bound provenance
and an installed matching contact surface. Unverified fields remain visible with reasons;
they are not silently promoted to eligible starts. Airborne catalog starts retain the
generated start altitude (safe-start elevation plus 450 m), not ground operational approval.
Both catalog and arbitrary geographic airborne starts must be inside bounds, above a
successful terrain sample by more than 1.5 m and use an available aircraft. The actual
sample supplies the simulator terrain elevation; safe-start metadata is not a terrain
coverage fallback. A terrain consumer registers
`set_terrain_elevation_provider`; it receives the complete selected configuration on
each query and must return no value for uncovered terrain. Missing providers/data fail
closed. This step does not implement the dependent world renderer.

Fixed pilot origin and Saved/Flying/PilotRegion path defaults are removed. Deprecated
presentation settings remain empty/zero for serialized asset compatibility; world
consumers must migrate to the shared selected configuration, not establish selection.

## Flight menu

Start the local UE 5.8 game with `Tools\WorldIntegration\run_flying.ps1`. Select an
airport under **Lokality**, choose **Stáhnout a připravit**, then **Vybrat start**.
Press **M** to return. The first preparation needs network access and can take tens
of minutes. Reserve at least 10 GB of free space before starting. The local object
repository and installed copy together used about 4.5–5 GB per test location.
The worker removes its temporary scene after success. A retry reuses downloaded
inputs whose URLs and SHA-256 digests still match. An interrupted bake restarts
the compilation phase.

### Preparing a Czech airport

The editor seeds `Locations/flight.json` in the active data directory from
`Tools/WorldIntegration/location_catalog.json`. A package-free entry in
`flying.locations.v2` represents an available airport. Pressing the download button
runs `prepare_location.py` in a background process. The airport code is a lookup
key. Service URLs and the executable come from local code and configuration.
The worker keeps progress and diagnostics next to the index in `.progress`
and `.log` files. The menu installs the resulting package, verifies SHA-256,
and only then enables flight. Existing installations work offline.

* `cz_sources.py` selects takeoff and landing axes from [ČÚZK ZABAGED layer 85](https://ags.cuzk.gov.cz/arcgis/rest/services/ZABAGED_POLOHOPIS/MapServer/85).
  The initial list includes 93 airports in that layer and one local field.
  Add a missing field or replace a local record in `cz_airfields.json` and
  run `run_flying.ps1 -RefreshCatalog -CheckOnly`. Each strip needs its two
  endpoints in EPSG 5514, width in metres, surface flag, designators in axis order,
  number of sampled stations and provenance. Refresh retains published packages.
  Only sites with usable geometry qualify for this workflow.
* Each 10 km square comprises 25 tiles. Each tile uses DMR 5G, two DMP
  rasters, orthophoto, INSPIRE buildings, ZABAGED building footprints, roads,
  vegetation, agricultural parcels, water, rail, parking and power infrastructure.
  The orthophoto informs classification and map imagery. The 3D terrain uses
  generated seasonal materials. Source credits and digests travel with the scene.
  Missing coverage, including near a national border, can block preparation.
* The same runway axes drive ground markings, vegetation clearance and JSBSim
  contacts. The primary strip in the source record supplies the training start
  and simulated edge lights. Mapped strips are unverified. Simulated markings,
  traffic, crops and lighting are illustrative. No operational or navigation
  approval is implied.
* The selected package supplies the origin, contact surface, 3D landscape,
  local weather grid, map, road lights and country objects. A local flight starts
  on the primary strip or 450 m above the field. The simulator uses detailed
  scenery for the departure area. Beyond it, connected installed elevation
  and imagery cells supply the route terrain. Select the destination as departure
  to load its detailed landscape. Full-detail scene switching in flight remains open.
* Additional countries need a registered provider in `prepare_location.py`,
  a verified datum transformation and normalized source layers. The current
  implementation uses Czech geodata and S-JTSK throughout the tile compiler.

### Shared local prerequisites

The menu worker uses Python 3.13 with
`Tools/WorldIntegration/requirements-scenery.txt`. Set `FLYING_SCENERY_PYTHON`
to a Python executable or install the environment under
`.forgemind-tmp/scenery-venv`. The checkout setup script installs this environment. Run `run_flying.ps1 -CheckOnly` to check the local installation.

The game also requires the editor modules, JSBSim DLL, common aircraft,
materials, models and radio sounds. These private assets are provisioned once.
The existing development build extracts common art from its original authoring
bundle using `author_flight_library.py`. The runtime loads the shared library
from `/Game/Flying/FlightLibrary` and `Shared` in the configured data directory. Each generated
scene has its own files. The worker needs neither a per-airport Unreal asset
nor a separate Blender or editor process. The on-demand worker runs in the
Windows editor game build. Shipping distribution remains outside these tests.

### Verification

Run `python Tools/WorldIntegration/test_location_generation.py` with the scenery
environment for offline source, pagination, archive, runway and progress tests.
For an isolated Unreal test, set `FLYING_DATA_ROOT` to a test directory, use
`-game -FlightMenu -FlightCatalog=<absolute index path>` and run the
`Flying.Presentation.Locations.` automations. Use a disposable local index
with the desired airport first and `-TestPrepareScene` to exercise preparation,
installation and a manual ground start. This test downloads data if needed.
Repeat with the installed data for an offline start. Storage tests corrupt
temporary copies of a terrain cell and the lighting layer to check repair.

For the local LKCTRE and LKUO regression fixture use
`run_lkctre_flight.ps1 -MenuCheck`. This checks route coverage, the flight
between the airports, trainer controls and repeated menu returns.
See the [trainer controls](../Tools/WorldIntegration/TRAINER.md).

### Existing offline repositories

The v1 catalog remains readable for previously prepared CoreSim terrain
packages. The following publication workflow applies to those repositories.

Generate the repository on a data preparation machine with the regional pipeline
dependencies and existing installed regions. Use a fresh output directory for
a new publication. Each input must have a checked installation manifest, official
transformation grids, LOD 0 height grids, georeferenced orthophoto and airport data.

```powershell
python Tools/data_pipeline/build_location_catalog.py unreal/Saved/Flying/Locations C:\Data\RegionA C:\Data\RegionB
```

Use `--terrain-only <region>` for extra coverage between airports. With
`--base-url https://<host>/<objects-directory>`, place the hash-named files from
`objects/` in that HTTPS directory. Stage only `catalog.json` and `previews/` in
`unreal/Config/Locations` before building. For local media keep `objects/` alongside
the index and omit the URL. The menu fetches missing data only on explicit request.
The catalog and preview images are generated data outside source control.

The menu determines route coverage on a common geographic grid. Shared vertices
use the first supplied region's samples. The runtime verifies SHA-256 on install
and when loading cells. It uses the departure package for CoreSim start eligibility
and streams the surrounding elevation and imagery from installed cells, including
those supplied by other regions. An airborne departure with a destination starts
on the initial bearing to that airport. Airport ground eligibility still requires
the verified contact surface.

## Focused verification

Run `cmake -P Tools/ScenarioPackageIntegration/validate_native.cmake` for the
focused configure/build/test gate. On Windows it initializes the installed x64
MSVC environment and uses NMake rather than relying on the caller's PATH or
MSBuild FileTracker. It uses a separate build cache so a failed Visual Studio
configuration cannot poison retries. On other hosts it uses Unix Makefiles.
This contract-only gate disables JSBSim; it is not physics or Shipping acceptance.

Build `flying_core_sim_scenario_start_tests` with CMake and run
`ctest --test-dir <build> -C Debug -R ^flying.core_sim.scenario_start$ --output-on-failure`.
Its default mode creates temporary contract-only packages, never runtime fallback data.
Its `--production <data-root> <relative-package> <trusted-manifest-sha256>` mode
checks the actual installed package without altering operational verification status,
including rejection of catalog airborne starts when no terrain provider is registered.

Run `Tools/ScenarioPackageIntegration/preflight.mjs` with the evidence directory,
runner-probed engine root and Cesium manifest path before Editor integration. It verifies
the satisfied canonical startup assets without recreating or changing that baseline.
Run `verify_widgets.py` through the structured Unreal Python authoring adapter after
compiling the Editor target. Evidence is written under
`.forgemind-tmp/scenario-package-integration` and published to project data at
`artifacts/scenario-package-integration`. This is not final release acceptance.
