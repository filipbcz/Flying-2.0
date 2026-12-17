[CmdletBinding()]
param(
  [string]$UnrealRoot = 'C:\Program Files\Epic Games\UE_5.8',
  [string]$Blender = 'C:\Program Files\Blender Foundation\Blender 5.3\blender.exe',
  [switch]$FetchSources,
  [switch]$Build,
  [switch]$RebakeLandscape,
  [switch]$Check,
  [switch]$MenuCheck,
  [switch]$Direct,
  [switch]$Profile,
  [switch]$SoundCheck,
  [switch]$ColdDark,
  [switch]$Replay,
  [int]$Stick = -1,
  [int]$Pedals = -1,
  [ValidateRange(0,23.9999)][double]$StartHour = 12,
  [ValidateSet(0,1,60,600,3600)][int]$DayRate = 1
)
$ErrorActionPreference = 'Stop'
if ($MenuCheck -and ($Check -or $Direct -or $ColdDark -or $Replay)) { throw 'Run -MenuCheck on its own.' }
if ($SoundCheck -and !$Check) { throw 'Use -SoundCheck together with -Check.' }
if ($Profile -and !$Check) { throw 'Use -Profile together with -Check.' }
if ($Replay -and $Check) { throw 'Choose either replay or check.' }
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
if (!($Direct -or $ColdDark -or $Replay -or $Check -or $MenuCheck -or $Build -or $RebakeLandscape -or $FetchSources)) {
  & "$PSScriptRoot\run_flying.ps1" -UnrealRoot $UnrealRoot -Stick $Stick -Pedals $Pedals -StartHour $StartHour -DayRate $DayRate
  return
}
$project = Join-Path $root 'unreal\Flying.uproject'
$editor = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor.exe'
$python = Join-Path $root '.forgemind-tmp\lkctre-venv\Scripts\python.exe'
if (!(Test-Path $python)) { $python = 'python' }
function Invoke-FlightTool([string]$Tool, [string[]]$Arguments) {
  & $Tool @Arguments
  if ($LASTEXITCODE -ne 0) { throw "$Tool failed ($LASTEXITCODE)" }
}
Push-Location $root
try {
  $jsb = '.forgemind-tmp\jsb'
  $out = Join-Path $root 'unreal\Saved\LKCTREFlight'
  foreach ($asset in 'Regional','RegionalPreview\LKCTRE') {
    if (!(Test-Path "unreal\Content\Flying\$asset\DA_RegionalWorld.uasset")) {
      throw 'Install the private regional world bundle first.'
    }
  }
  $source = Join-Path $root '.forgemind-tmp\airframe\71b2f71ddeec483aaace932fa227d58a.glb'
  if ($FetchSources) {
    Invoke-FlightTool $python @("$PSScriptRoot\fetch_lkctre_region.py")
    if (!(Test-Path $source)) {
      New-Item -ItemType Directory -Force (Split-Path $source) | Out-Null
      Invoke-WebRequest 'https://huggingface.co/datasets/allenai/objaverse/resolve/main/glbs/000-033/71b2f71ddeec483aaace932fa227d58a.glb' -OutFile "$source.part"
      if ((Get-FileHash "$source.part").Hash -ne 'ca9a530d7b38c1ccf8434dacbf7cb952b1fe727beda39fd5eafbe3773acb49e6') {
        throw 'Unexpected Skyhawk source digest'
      }
      Move-Item -LiteralPath "$source.part" -Destination $source
    }
  }
  if ($Build -or $RebakeLandscape) {
    if (!(Test-Path $source)) { throw 'Missing Skyhawk source. See SKYHAWK.md or supply -FetchSources.' }
    $revision = '570e8115a102df8f877b11e0e59b964ea483e3c0'
    $archive = "$jsb\src.zip"
    New-Item -ItemType Directory -Force $jsb | Out-Null
    if (!(Test-Path $archive)) {
      throw "Supply the pinned JSBSim archive at $archive (see README)."
    }
    if ((Get-FileHash $archive).Hash -ne '70E36A61109DB5A6D506C9D7FD0FEAA7623AC1AECF9F222A636DB1F891FA1616') {
      throw 'JSBSim archive checksum mismatch'
    }
    $src = Join-Path $root "$jsb\jsbsim-$revision"
    if (!(Test-Path "$src\CMakeLists.txt")) { Invoke-FlightTool tar.exe @('-xf',$archive,'-C',$jsb) }
    Invoke-FlightTool cmake @('-S',$src,'-B',"$jsb\build",'-DBUILD_PYTHON_MODULE=OFF','-DBUILD_DOCS=OFF',
      '-DBUILD_JULIA_PACKAGE=OFF','-DBUILD_SHARED_LIBS=OFF','-DCMAKE_POLICY_VERSION_MINIMUM=3.5','-DCMAKE_CXX_FLAGS=/MP6 /EHsc')
    Invoke-FlightTool cmake @('--build',"$jsb\build",'--config','Release','--target','libJSBSim','--parallel','4')
    Invoke-FlightTool cmake @('-S','core_sim/regional_flight','-B',"$jsb\flight","-DJSB_SOURCE=$src","-DJSB_BUILD=$root\$jsb\build")
    Invoke-FlightTool cmake @('--build',"$jsb\flight",'--config','Release')
    if (!(Test-Path '.forgemind-tmp\managed\world\sources.json')) {
      Invoke-FlightTool $python @("$PSScriptRoot\prepare_sources.py",'.forgemind-tmp\managed\regional-airport-navigation',
        '.forgemind-tmp\managed\world','--profile',"$PSScriptRoot\profiles\lkctre.json",
        '--detail-inputs','.forgemind-tmp\managed\lkctre-detail-inputs')
    }
    $bake = @("$PSScriptRoot\prepare_lkctre_flight.py")
    if ($RebakeLandscape) { $bake += '--rebake' }
    Invoke-FlightTool $python $bake
    Invoke-FlightTool $python @("$PSScriptRoot\bake_flight_lights.py")
    Invoke-FlightTool $python @("$PSScriptRoot\bake_flight_air.py")
    & "$PSScriptRoot\bake_flight_radio.ps1"
    Invoke-FlightTool $python @("$PSScriptRoot\bake_country.py")
    Invoke-FlightTool $python @("$PSScriptRoot\bake_tree_atlas.py")
    Invoke-FlightTool $Blender @('-b','--factory-startup','--disable-autoexec','--python-exit-code','1','--python',"$PSScriptRoot\build_country.py")
    $cmd = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
    Invoke-FlightTool $cmd @($project,"-ExecutePythonScript=$PSScriptRoot\author_country.py",'-unattended','-nop4','-NoSound','-NoSplash','-NullRHI')
    Invoke-FlightTool $Blender @('-b','--factory-startup','--disable-autoexec','--python-exit-code','1','--python',"$PSScriptRoot\build_trainer.py")
    Invoke-FlightTool "$UnrealRoot\Engine\Build\BatchFiles\Build.bat" @('FlyingEditor','Win64','Development',"-Project=$project",'-WaitMutex','-NoHotReloadFromIDE')
  }
  $terrainMaterial='unreal\Content\Flying\RegionalPreview\LKCTRE\Flight\M_FlightSeasonGround.uasset'
  $stormMaterial=Join-Path (Split-Path $terrainMaterial) 'M_StormBolt.uasset'
  if ((!(Test-Path $terrainMaterial) -or !(Test-Path $stormMaterial)) -and ($Build -or $RebakeLandscape)) {
    $materialScript=Join-Path $PSScriptRoot 'author_flight_landscape.py'
    $cmd = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
    Invoke-FlightTool $cmd @($project,"-ExecutePythonScript=$materialScript",'-unattended','-nop4','-NoSound','-NoSplash','-NullRHI')
  }
  $flightAssets = Split-Path $terrainMaterial
  $aircraftMaterials = @('M_TrainerCockpit','M_FlightRunoff','M_FlightDayPaint','M_PropellerArc','M_FlightDayGlass','M_FlightDayArc','M_FlightSeasonHomes','M_FlightBeacon','M_StreetLamp','M_TrainerLiveDisplays','T_SkyhawkPaint') |
    ForEach-Object { Join-Path $flightAssets "$_.uasset" }
  if (($Build -or $RebakeLandscape) -and ($aircraftMaterials | Where-Object { !(Test-Path $_) })) {
    $cmd = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
    Invoke-FlightTool $cmd @($project,"-ExecutePythonScript=$PSScriptRoot\author_trainer.py",'-unattended','-nop4','-NoSound','-NoSplash','-NullRHI')
  }
  foreach ($material in $aircraftMaterials) {
    if (!(Test-Path $material)) { throw "$material missing. Run with -Build." }
  }
  foreach ($path in $terrainMaterial,$stormMaterial,"$out\landscape.bin","$out\night.bin","$out\airspace.bin","$out\COM\28.wav","$out\country.bin","$flightAssets\Country\SM_WoodSpruce.uasset",$editor,"$jsb\flight\Release\FlyingFlight.dll","$out\surface.bin","$out\trainer.bin","unreal\Binaries\Win64\UnrealEditor-FlyingPresentation.dll") {
    if (!(Test-Path $path)) { throw "$path missing. Run with -Build." }
  }
  if ($Build -or $RebakeLandscape -or !(Test-Path 'unreal\Saved\Flying\Shared\trainer.bin')) {
    $cmd = Join-Path $UnrealRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
    Invoke-FlightTool $cmd @($project,'-run=pythonscript',"-script=$PSScriptRoot\author_flight_library.py",'-unattended','-nop4','-NoSound','-NoSplash','-NullRHI')
  }
  $grid = [System.IO.File]::OpenRead("$out\airspace.bin")
  try {
    $reader = [System.IO.BinaryReader]::new($grid)
    $magic = [Text.Encoding]::ASCII.GetString($reader.ReadBytes(8))
    $identity = [BitConverter]::ToString($reader.ReadBytes(32)).Replace('-','')
    if ($magic -ne 'LKAIR001' -or $grid.Length -ne 5242920 -or $identity -ne (Get-FileHash "$out\surface.bin" -Algorithm SHA256).Hash) {
      throw 'Flight air grid does not match the terrain. Run bake_flight_air.py.'
    }
  } finally { $grid.Dispose() }
  $params = @("""$project""",'/Game/Flying/Maps/FlyingStartup','-game','-DisablePlugins=AndroidFileServer',
    '-NoSaveConfig','-nop4','-NoSplash','-NoEpicPortal','-windowed',"-Stick=$Stick","-Pedals=$Pedals",
    '-ini:EditorSettings:[/Script/UnrealEd.EditorPerformanceSettings]:bThrottleCPUWhenNotForeground=False')
  $catalog = Join-Path $root 'unreal\Config\Locations\catalog.json'
  if (!(Test-Path -LiteralPath $catalog)) { $catalog = Join-Path $root 'unreal\Saved\Flying\Locations\flight.json' }
  if ($MenuCheck) {
    $data = Get-Content -LiteralPath $catalog -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($data.baseUrl -or $data.locations[0].id -ne 'LKCTRE' -or $data.locations[1].id -ne 'LKUO') {
      throw 'MenuCheck requires the offline LKCTRE and LKUO catalog with local objects.'
    }
    $previousRoot = $env:FLYING_DATA_ROOT
    try {
      $env:FLYING_DATA_ROOT = Join-Path $root '.forgemind-tmp\location-check'
      foreach ($phase in 'TestLKUO','TestTrainerMenu') {
        $log = Join-Path $out "$phase.log"
        $testArgs = $params + @('-FlightMenu',"-FlightCatalog=""$catalog""","-$phase",'-LocationCaptures',
          '-NoSound','-RenderOffscreen','-unattended','-ForceRes','-ResX=1440','-ResY=900','-UseFixedTimeStep','-fps=4',
          '-ExecCmds="Automation RunTests Flying.Presentation.Locations."','-TestExit="Automation Test Queue Empty"',"-abslog=""$log""")
        $process = Start-Process $editor -WorkingDirectory (Split-Path $project) -ArgumentList $testArgs -WindowStyle Hidden -PassThru
        if (!$process.WaitForExit(700000)) { throw "Editor still running. See $log" }
        $report = Get-Content -Raw -LiteralPath $log
        if ($process.ExitCode -ne 0 -or $report -notmatch 'Location trainer LKCTRE' -or
            $report -notmatch 'Result=\{Success\} Name=\{OfflineStart\}' -or
            $report -notmatch 'Result=\{Success\} Name=\{Storage\}') { throw "Location check failed. See $log" }
        Write-Output "Passed $phase   $log"
      }
    } finally { $env:FLYING_DATA_ROOT = $previousRoot }
    return
  }
  if ($Check -or $Direct -or $ColdDark -or $Replay) {
    $params += '-LKCTREFlight'
  } else {
    $params += '-FlightMenu'
  }
  if ($Check) {
    Invoke-FlightTool cmake @('--build',"$jsb\flight",'--config','Release','--target','TrainerRig')
    Invoke-FlightTool $python @("$PSScriptRoot\verify_trainer.py")
    Invoke-FlightTool $python @("$PSScriptRoot\record_lkctre_circuit.py")
    if ($SoundCheck) {
      Invoke-FlightTool cmake @('--build',"$jsb\flight",'--config','Release','--target','FlightAudioTest')
      Invoke-FlightTool "$jsb\flight\Release\FlightAudioTest.exe" @($out)
    }
    foreach ($phase in 'input','input-replay') {
      $testArgs = $params + @('-FlightInputCheck','-RenderOffscreen','-unattended','-ForceRes','-ResX=1920','-ResY=1080',"-abslog=""$out\$phase.log""")
      if ($SoundCheck -and $phase -eq 'input') {
        $testArgs += @('-FlightSoundCheck','-AudioMixer','-AllowAudioPlayback')
      } else {
        $testArgs += '-NoSound'
      }
      if ($Profile -and $phase -eq 'input') { $testArgs += @('-NoVSync','-ExecCmds="csvprofile frames=1670"') }
      if ($phase -eq 'input-replay') { $testArgs += '-FlightReplay' }
      $process = Start-Process $editor -WorkingDirectory (Split-Path $project) -ArgumentList $testArgs -WindowStyle Hidden -PassThru
      if (!$process.WaitForExit(600000)) { throw "Editor still running. See $out\$phase.log" }
      if ($process.ExitCode -ne 0) { throw "Input test failed. See $out\$phase.log" }
    }
    if ($Profile) { $params += @('-NoVSync','-ExecCmds="csvprofile frames=520"') }
    if ($SoundCheck) {
      $params += @('-FlightSoundCheck','-AudioMixer','-AllowAudioPlayback')
    } else {
      $params += '-NoSound'
    }
    $params += @('-CircuitCheck','-RenderOffscreen','-unattended','-ResX=1280','-ResY=720',"-abslog=""$out\check.log""")
    $process = Start-Process $editor -WorkingDirectory (Split-Path $project) -ArgumentList $params -WindowStyle Hidden -PassThru
    if (!$process.WaitForExit(600000)) { throw "Editor still running. See $out\check.log" }
    if ($process.ExitCode -ne 0) { throw "Editor failed. See $out\check.log" }
    Invoke-FlightTool $python @("$PSScriptRoot\verify_lkctre_flight.py")
    if ($SoundCheck) { Invoke-FlightTool $python @("$PSScriptRoot\verify_flight_audio.py") }
  } else {
    if ($ColdDark) { $params += '-ColdDark' }
    if ($Replay) {
      if (!(Test-Path "$out\last.bin")) { throw 'No manual flight recorded yet.' }
      $params += '-FlightReplay'
    }
    $params += @("-StartHour=$($StartHour.ToString([Globalization.CultureInfo]::InvariantCulture))", "-DayRate=$DayRate")
    Start-Process $editor -WorkingDirectory (Split-Path $project) -ArgumentList $params
  }
} finally { Pop-Location }
