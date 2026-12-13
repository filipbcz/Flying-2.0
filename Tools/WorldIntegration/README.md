# Package-bound regional world checkpoint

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
