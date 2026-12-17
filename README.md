# Flying 2.0

Windows flight simulator with a Czech airport browser, local 10 × 10 km scenery
and an experimental JSBSim trainer. Development happens on `main`. Open
[`unreal/Flying.uproject`](unreal/Flying.uproject) with UE 5.8. The historical
root-level project descriptor belongs to the earlier simulator shell.

## Set up a checkout

Install Unreal Engine 5.8 with Cesium for Unreal, Visual Studio 2022 with C++
and a Windows SDK, CMake, Python 3.13 and PowerShell 7. Use the private simulator
kit for the aircraft and common art. Keep this data directory outside the clone.

| Path under the data directory | Contents |
| --- | --- |
| `Assets/FlightLibrary` | Common Unreal assets for deployment into the project |
| `Shared` | `trainer.bin` and the `COM` speech library |
| `Aircraft/jsbsim-src.zip` | Pinned JSBSim source, verified by the build script |
| `Locations` | Generated index, downloads, installations and temporary preparation files |
| `Saves` | Archived user recordings and telemetry |

From the repository root in PowerShell, run

```powershell
.\Tools\WorldIntegration\setup_flying.ps1 -DataRoot C:\FlyingData
.\Tools\WorldIntegration\run_flying.ps1 -CheckOnly
.\Tools\WorldIntegration\run_flying.ps1
```

Setup creates the local `Flying - Lokality.lnk` shortcut, installs the shared art, creates the local scenery environment, compiles
the flight DLL and editor modules, and records the absolute data directory in
`.forgemind-tmp/flight-data-root.txt`. A conflicting private asset stops setup
and preserves the local file. Existing installations without this setting
continue to use `unreal/Saved/Flying`. Set `FLYING_DATA_ROOT` to isolate the
catalog, installed packages and flight telemetry during tests. The shared
aircraft kit stays in the configured directory.

In **Lokality**, select an airport and **Stáhnout a připravit**. Choose
**Vybrat start** to fly. Press **M** to return. The first preparation needs
network access and at least 10 GB of free space. Installed locations support
offline starts. Keep both the local object repository and installed packages.
The common art and aircraft kit are provisioned separately from Git.

## Development

- [Location preparation and offline flight](docs/scenario-installed-packages.md)
- [Aircraft controls](Tools/WorldIntegration/TRAINER.md)
- [Native modules and validation](docs/build-skeleton.md)
- [Original LKCTRE regression fixtures](Tools/WorldIntegration/README.md)

`core_sim` implements simulation and aircraft systems. `geo_terrain` supplies
geodesy and terrain contracts. `Tools/WorldIntegration` contains the scenery
worker, providers, setup and launch scripts. `Tools/data_pipeline` builds
georeferenced data packages. `unreal/Source` contains the editor game and
presentation. Keep airport-specific data in provider configuration.

```powershell
cmake --preset test
cmake --build --preset smoke
ctest --preset smoke --output-on-failure
.\.forgemind-tmp\scenery-venv\Scripts\python.exe Tools\WorldIntegration\test_location_generation.py
```

The editor workflow is for simulation development. Derived runways and the
trainer remain experimental. Shipping, clean-machine acceptance and independent
validation of aircraft dynamics are separate release requirements.
