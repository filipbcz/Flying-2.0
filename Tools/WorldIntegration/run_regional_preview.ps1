[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$InstalledRegion,
  [string]$Profile = (Join-Path $PSScriptRoot 'profiles\lkctre.json'),
  [string]$DetailInputs,
  [switch]$PrepareOnly,
  [switch]$AcquireBaseSources,
  [string]$UnrealRoot = 'C:\Program Files\Epic Games\UE_5.8',
  [string]$Blender = 'C:\Program Files\Blender Foundation\Blender 5.3\blender.exe',
  [switch]$ReusePreparedSources,
  [switch]$OpenPreview,
  [switch]$Benchmark
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$installed = (Resolve-Path -LiteralPath $InstalledRegion).Path
if (-not (Test-Path -LiteralPath (Join-Path $installed 'install-manifest.json') -PathType Leaf)) {
  throw 'InstalledRegion must point to an existing regional package directory.'
}
$profileFile = (Resolve-Path -LiteralPath $Profile).Path
$referenceProfile = $profileFile -ieq (Join-Path $PSScriptRoot 'profiles\lkctre.json')
$config = Get-Content -Raw -LiteralPath $profileFile | ConvertFrom-Json
if ($config.schemaVersion -ne 'flying.regional-preview-profile.v1' -or $config.airportId -cnotmatch '^[A-Z0-9]{3,16}$') {
  throw 'Invalid regional preview profile schema or airportId.'
}
if ($DetailInputs) {
  $DetailInputs = (Resolve-Path -LiteralPath $DetailInputs).Path
} elseif ($config.sources.directory) {
  $DetailInputs = [IO.Path]::GetFullPath([IO.Path]::Combine((Split-Path -Parent $profileFile), $config.sources.directory))
}
if (-not $ReusePreparedSources -and -not $DetailInputs) { throw 'Set sources.directory or pass -DetailInputs.' }
if ($Benchmark -and (-not $referenceProfile -or $PrepareOnly)) { throw 'Benchmark requires LKCTRE and Unreal authoring.' }
if ($PrepareOnly -and $OpenPreview) { throw 'OpenPreview requires Unreal authoring.' }
$profileHash = (Get-FileHash -LiteralPath $profileFile).Hash.ToLowerInvariant()
$manifestHash = (Get-FileHash -LiteralPath (Join-Path $installed 'install-manifest.json')).Hash.ToLowerInvariant()
$key = $config.airportId + '-' + $profileHash.Substring(0, 12) + '-' + $manifestHash.Substring(0, 12)
$project = Join-Path $root 'unreal\Flying.uproject'
$unrealCmd = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$build = Join-Path $UnrealRoot 'Engine\Build\BatchFiles\Build.bat'
$editor = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor.exe'
$required = @()
if (-not $PrepareOnly) { $required += @($unrealCmd, $build, $project) }
if (-not $ReusePreparedSources) { $required += $Blender }
if ($OpenPreview -or $Benchmark) { $required += $editor }
foreach ($path in $required) {
  if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Not found: $path" }
}
function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
  & $Exe @Arguments
  if ($LASTEXITCODE -ne 0) { throw "$Exe failed with exit code $LASTEXITCODE" }
}

Push-Location -LiteralPath $root
try {
  $managed = Join-Path $root '.forgemind-tmp\managed'
  $state = Join-Path $root '.forgemind-tmp\world-integration'
  $world = if ($referenceProfile) { Join-Path $managed 'world' } else { Join-Path $managed ('world-' + $key) }
  $package = if ($referenceProfile) { Join-Path $managed 'regional-airport-navigation' }
    else { Join-Path $managed ('package-' + $config.airportId + '-' + $manifestHash.Substring(0, 12)) }
  $reports = if ($referenceProfile) { $state } else { Join-Path $state $key }
  New-Item -ItemType Directory -Force -Path $world, $package, $reports | Out-Null
  $prepared = Join-Path $world 'sources.json'
  if ($ReusePreparedSources) {
    if (-not (Test-Path -LiteralPath $prepared -PathType Leaf)) {
      throw 'Prepared sources are missing. Run without -ReusePreparedSources.'
    }
    $sources = Get-Content -LiteralPath $prepared -Raw | ConvertFrom-Json
    if ($sources.manifestSha256 -ne $manifestHash -or $sources.location.profileSha256 -ne $profileHash) {
      throw 'Prepared sources belong to a different profile or package. Regenerate without -ReusePreparedSources.'
    }
  } else {
    # Copy into this test checkout. Avoid linking the runtime data root outside the test checkout.
    if ($installed -ine $package) {
      & robocopy $installed $package /E /R:1 /W:1 /NFL /NDL /NJH /NJS /NP
      if ($LASTEXITCODE -ge 8) { throw "Could not copy the existing regional package: $LASTEXITCODE" }
    }
    $worldPackage = Join-Path $world 'installed-package'
    if (-not (Test-Path -LiteralPath $worldPackage)) {
      New-Item -ItemType Junction -Path $worldPackage -Target $package | Out-Null
    }
    $python = Join-Path $root '.forgemind-tmp\lkctre-venv\Scripts\python.exe'
    if (-not (Test-Path -LiteralPath $python)) {
      Invoke-Checked py @('-3', '-m', 'venv', (Join-Path $root '.forgemind-tmp\lkctre-venv'))
      Invoke-Checked $python @('-m', 'pip', 'install', 'numpy', 'pyproj', 'rasterio')
    }
    if ($AcquireBaseSources -and -not (Test-Path -LiteralPath (Join-Path $DetailInputs 'detail-inputs.json'))) {
      Invoke-Checked $python @((Join-Path $PSScriptRoot 'lkctre_detail.py'), $DetailInputs, '--profile', $profileFile)
    }
    $DetailInputs = (Resolve-Path -LiteralPath $DetailInputs).Path
    if (Test-Path -LiteralPath (Join-Path $DetailInputs 'buildings\buildings.json') -PathType Leaf) {
      $hasShapely = & $python -c 'import importlib.util; print(importlib.util.find_spec("shapely") is not None)'
      if ($hasShapely -ne 'True') {
        Invoke-Checked $python @('-m', 'pip', 'install', '--only-binary=:all:', 'shapely==2.1.2')
      }
    }
    Invoke-Checked $python @((Join-Path $PSScriptRoot 'prepare_sources.py'), $worldPackage, $world, '--profile', $profileFile,
      '--detail-inputs', $DetailInputs)
    Invoke-Checked $python @((Join-Path $PSScriptRoot 'prepare_layers.py'), $world)
    Invoke-Checked $Blender @('--background', '--python-exit-code', '1', '--python',
      (Join-Path $PSScriptRoot 'export_blender.py'), '--', $world)
  }
  if ($PrepareOnly) {
    Write-Output $world
    return
  }
  $marketplace = Join-Path $UnrealRoot 'Engine\Plugins\Marketplace'
  $cesium = Get-ChildItem -LiteralPath $marketplace -Filter CesiumForUnreal.uplugin -Recurse |
    Where-Object { (Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json).VersionName -eq '2.29.1' } |
    Select-Object -First 1
  if (-not $cesium) { throw 'Cesium for Unreal 2.29.1 was not found in this Unreal installation.' }
  Invoke-Checked $build @('FlyingEditor', 'Win64', 'Development', "-Project=$project", '-WaitMutex', '-NoHotReloadFromIDE')
  Invoke-Checked node @('Tools/ScenarioPackageIntegration/preflight.mjs', $reports, $UnrealRoot, $cesium.FullName, $package)
  ${env:UE-LocalDataCachePath} = Join-Path $root '.ddc'
  $author = Join-Path $PSScriptRoot 'author_world.py'
  $log = Join-Path $reports ('unreal-regional-preview-' + (Get-Date -Format 'yyyyMMdd-HHmmssfff') + '.log')
  $editorArgs = @($project, "-ExecutePythonScript=$author", '-DisablePlugins=AndroidFileServer',
    '-unattended', '-RUNNINGUNATTENDEDSCRIPT', '-nop4', '-nosplash', '-NoSound', '-NoSaveConfig',
    '-NoEpicPortal', '-DDC-ForceMemoryCache', '-stdout', '-FullStdOutLogOutput', '-NullRHI', "-abslog=$log")
  $priorSources = $env:FLYING_WORLD_SOURCE_BUNDLE
  $priorReports = $env:FLYING_WORLD_REPORT_DIR
  $env:FLYING_WORLD_SOURCE_BUNDLE = $world
  $env:FLYING_WORLD_REPORT_DIR = $reports
  try {
    Invoke-Checked $unrealCmd $editorArgs
  } finally {
    $env:FLYING_WORLD_SOURCE_BUNDLE = $priorSources
    $env:FLYING_WORLD_REPORT_DIR = $priorReports
  }
  if (-not (Select-String -Quiet -LiteralPath $log -SimpleMatch 'WORLD_AUTHORING_CHECKPOINT_SAVED')) {
    throw "Unreal did not confirm the saved pilot. See $log"
  }
  Invoke-Checked node @('Tools/WorldIntegration/validate_checkpoint.mjs', '--regional', $reports, $world)
  if ($referenceProfile -and (Get-Content -Raw -LiteralPath $prepared | ConvertFrom-Json).detail.vegetationTrial.appearanceRevision -eq 9) {
    Invoke-Checked node @('Tools/WorldIntegration/validate_checkpoint.mjs', '--lkctre-pilot')
  }
  $env:FORGEMIND_FLYING_PREVIEW_REGION = $package
  (Split-Path -Leaf $package) | Set-Content -LiteralPath (Join-Path $state 'player-preview.package') -Encoding Ascii
  "/Game/Flying/RegionalPreview/$($config.airportId)/DA_RegionalWorld.DA_RegionalWorld" |
    Set-Content -LiteralPath (Join-Path $state 'player-preview.asset') -Encoding Ascii
  'Verified regional preview' | Set-Content -LiteralPath (Join-Path $state 'player-preview.enabled') -Encoding Ascii
  Write-Host "$($config.airportId) assets verified. Open $project and click Play."
  if ($OpenPreview -or $Benchmark) {
    $previewArgs = @(('"' + $project + '"'), '/Game/Flying/Maps/FlyingStartup')
    if ($Benchmark) {
      $benchmarkScript = Join-Path $PSScriptRoot 'benchmark_lkctre_vegetation.py'
      $previewArgs += '-ini:EditorSettings:[/Script/UnrealEd.EditorPerformanceSettings]:bThrottleCPUWhenNotForeground=False'
      $previewArgs += '-ExecutePythonScript="' + $benchmarkScript + '"'
      Write-Host 'The editor will start Play and measure the ground view and low flyover automatically.'
    }
    Start-Process -FilePath $editor -WorkingDirectory (Split-Path -Parent $project) -ArgumentList $previewArgs
  }
} finally {
  Pop-Location
}
