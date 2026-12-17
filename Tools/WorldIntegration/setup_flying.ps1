[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$DataRoot,
    [string]$UnrealRoot = 'C:\Program Files\Epic Games\UE_5.8'
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$DataRoot = (Resolve-Path -LiteralPath $DataRoot).ProviderPath
$tools = Join-Path $root '.forgemind-tmp'
$python = Join-Path $tools 'scenery-venv\Scripts\python.exe'
$library = Join-Path $DataRoot 'Assets\FlightLibrary'
$project = Join-Path $root 'unreal\Flying.uproject'
$archive = Join-Path $DataRoot 'Aircraft\jsbsim-src.zip'
foreach ($file in "$library\Flight\M_FlightSeasonGround.uasset", "$library\Flight\Country\SM_WoodSpruce.uasset",
    "$DataRoot\Shared\trainer.bin", "$DataRoot\Shared\COM\28.wav", $archive, "$UnrealRoot\Engine\Build\BatchFiles\Build.bat") {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Required local file missing: $file" }
}

# A developer may already have edited private content. Never replace such work.
function Install-FlightFile([string]$Source, [string]$Destination) {
    $expected = (Get-FileHash -LiteralPath $Source).Hash
    if (!(Test-Path -LiteralPath $Destination)) {
        [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($Destination)) | Out-Null
        [IO.File]::Copy($Source, $Destination, $false)
    }
    if ((Get-FileHash -LiteralPath $Destination).Hash -ne $expected) {
        throw "Different local file preserved. Reconcile manually: $Destination"
    }
}
Install-FlightFile $archive "$tools\jsb\src.zip"
foreach ($file in (Get-ChildItem -LiteralPath $library -File -Recurse)) {
    $relative = $file.FullName.Substring($library.Length + 1)
    Install-FlightFile $file.FullName "$root\unreal\Content\Flying\FlightLibrary\$relative"
}
if (!(Test-Path -LiteralPath $python)) {
    python -m venv "$tools\scenery-venv"
    if ($LASTEXITCODE) { throw 'Cannot create the Python 3.13 environment.' }
}
& $python -m pip install -r "$PSScriptRoot\requirements-scenery.txt"
if ($LASTEXITCODE) { throw 'Scenery library installation failed.' }
& "$PSScriptRoot\build_flight_dynamics.ps1"
& "$UnrealRoot\Engine\Build\BatchFiles\Build.bat" FlyingEditor Win64 Development "-Project=$project" -WaitMutex -NoHotReloadFromIDE
if ($LASTEXITCODE) { throw 'Editor build failed.' }
[IO.File]::WriteAllText("$tools\flight-data-root.txt", $DataRoot, [Text.UTF8Encoding]::new($false))
& "$PSScriptRoot\run_flying.ps1" -UnrealRoot $UnrealRoot -CheckOnly

$shortcutPath = Join-Path $root 'Flying - Lokality.lnk'
if (!(Test-Path -LiteralPath $shortcutPath)) {
    $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcutPath)
    $shortcut.TargetPath = "$UnrealRoot\Engine\Binaries\Win64\UnrealEditor.exe"
    $shortcut.WorkingDirectory = Split-Path $project
    $shortcut.Arguments = """$project"" /Game/Flying/Maps/FlyingStartup -game -FlightMenu -windowed -ResX=1440 -ResY=900 -NoEpicPortal -DisablePlugins=AndroidFileServer -NoSaveConfig -nop4 -NoSplash -ini:EditorSettings:[/Script/UnrealEd.EditorPerformanceSettings]:bThrottleCPUWhenNotForeground=False"
    $shortcut.Save()
}
