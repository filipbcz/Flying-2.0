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

Open `unreal/Flying.uproject` and play FlyingStartup. In a checkout configured for
regional preview use `-FlightMenu` to open the menu instead. The editor accepts
`-FlightCatalog=<absolute path to catalog.json>` or a local repository at
`unreal/Saved/Flying/Locations`. The Shipping build reads the trusted catalog
from `Config/Locations` next to the game. Terrain and airport installations live
under `FLYING_DATA_ROOT/Locations/installed`, with `Saved/Flying` as the default
data root. Press M to return from a flight.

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

With the local LKCTRE training assets and DLL present, the editor uses the same
Flying Trainer One for LKCTRE and LKUO. Catalog selection and route coverage
are checked first. The training surface has its own managed manifest and is
validated independently against the detailed scene. The two optional LKCTRE
strip starts explicitly select the experimental simulator surface. They do
not change the catalog's ground eligibility. LKUO remains airborne only.

Within the detailed mesh the resident contact triangles take precedence.
Outside it the trainer queries the same verified elevation triangles used by
the streamed imagery. A terrain gap ends a flight. GPS overlays the local chart
on the installed catalog previews. M reloads the level to release aircraft,
weather, audio and streamed terrain. Other regions retain the normal CoreSim
catalog path. See the [trainer controls](../Tools/WorldIntegration/TRAINER.md).

Run `Tools\WorldIntegration\run_lkctre_flight.ps1 -MenuCheck` with the private
two-location offline catalog to test the crossing and repeated M returns.
This uses a separate store in `.forgemind-tmp/location-check`. Both this store
and the actual installed data stay outside Git.

For an isolated test run, point `FLYING_DATA_ROOT` at a new temporary directory,
start UnrealEditor with `-game -FlightCatalog=<path> -ExecCmds="Automation RunTests Flying.Presentation.Locations." -TestExit="Automation Test Queue Empty"`.
The storage test checks interruption, repair and coverage gaps. For the private
two-airport catalog with LKCTRE first, add `-TestLKUO` to fly through to LKUO.
Use `-LocationCaptures` for screenshots.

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
