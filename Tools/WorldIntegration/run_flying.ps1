[CmdletBinding()]
param(
    [string]$UnrealRoot = 'C:\Program Files\Epic Games\UE_5.8',
    [int]$Stick = -1,
    [int]$Pedals = -1,
    [ValidateRange(0,23.9999)][double]$StartHour = 12,
    [ValidateSet(0,1,60,600,3600)][int]$DayRate = 1,
    [switch]$RefreshCatalog,
    [switch]$CheckOnly
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$project = Join-Path $root 'unreal\Flying.uproject'
$editor = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor.exe'
$catalog = Join-Path $root 'unreal\Saved\Flying\Locations\flight.json'
$python = $env:FLYING_SCENERY_PYTHON
if (!$python) {
    $python = Join-Path $root '.forgemind-tmp\scenery-venv\Scripts\python.exe'
    if (!(Test-Path -LiteralPath $python)) {
        $python = Join-Path $root '.forgemind-tmp\lkctre-venv\Scripts\python.exe'
    }
}
foreach ($file in $project, $editor, "$root\unreal\Binaries\Win64\UnrealEditor-FlyingPresentation.dll",
    "$root\.forgemind-tmp\jsb\flight\Release\FlyingFlight.dll",
    "$root\unreal\Content\Flying\FlightLibrary\Flight\M_FlightSeasonGround.uasset",
    "$root\unreal\Content\Flying\FlightLibrary\Flight\Country\SM_WoodSpruce.uasset",
    "$root\unreal\Saved\Flying\Shared\trainer.bin", "$root\unreal\Saved\Flying\Shared\COM\28.wav") {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing shared game asset or executable: $file" }
}
if ($RefreshCatalog -or $CheckOnly) {
    & $python -c 'import numpy, rasterio, scipy, shapely, pyproj, pydelatin, PIL'
    if ($LASTEXITCODE) { throw 'Install requirements-scenery.txt into FLYING_SCENERY_PYTHON.' }
}
if ($RefreshCatalog) {
    & $python "$PSScriptRoot\prepare_location.py" --refresh --index $catalog
    if ($LASTEXITCODE) { throw "Catalog update failed. See $catalog.log" }
}
if ($CheckOnly) { Write-Output 'Shared game assets and scenery tools ready.'; return }
$params = @("""$project""", '/Game/Flying/Maps/FlyingStartup', '-game', '-FlightMenu', '-NoEpicPortal',
    '-DisablePlugins=AndroidFileServer','-NoSaveConfig','-nop4','-NoSplash','-windowed',
    "-Stick=$Stick","-Pedals=$Pedals","-StartHour=$($StartHour.ToString([Globalization.CultureInfo]::InvariantCulture))",
    "-DayRate=$DayRate",'-ini:EditorSettings:[/Script/UnrealEd.EditorPerformanceSettings]:bThrottleCPUWhenNotForeground=False')
# Interactive game requested by the caller.
Start-Process -FilePath $editor -WorkingDirectory (Split-Path $project) -ArgumentList $params
