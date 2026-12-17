# Flying

Offline-first Win64 flight simulator for the Czech Republic.

Use [the location menu](docs/scenario-installed-packages.md#flight-menu) to prepare a Czech airport and its 10 × 10 km scenery in the local Windows editor game. Run `Tools\WorldIntegration\run_flying.ps1` on a configured checkout.

CoreSim handles flight dynamics and scenario selection. The data pipeline prepares georeferenced terrain, runway surfaces and imagery. Unreal renders the terrain, aircraft, cockpit, weather and world objects. The training aircraft and derived runway starts are experimental. Shipping and flight validation remain separate release requirements.

See `docs/build-skeleton.md` for the current layout and validation entry point.
