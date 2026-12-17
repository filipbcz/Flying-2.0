[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$jsb = Join-Path $root '.forgemind-tmp\jsb'
$src = Join-Path $jsb 'jsbsim-570e8115a102df8f877b11e0e59b964ea483e3c0'
$archive = Join-Path $jsb 'src.zip'
function Invoke-FlightBuild([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool failed ($LASTEXITCODE)" }
}
if ((Get-FileHash -LiteralPath $archive).Hash -ne '70E36A61109DB5A6D506C9D7FD0FEAA7623AC1AECF9F222A636DB1F891FA1616') {
    throw 'JSBSim archive checksum mismatch'
}
if (!(Test-Path "$src\CMakeLists.txt")) { Invoke-FlightBuild tar.exe @('-xf', $archive, '-C', $jsb) }
Invoke-FlightBuild cmake @('-S', $src, '-B', "$jsb\build", '-DBUILD_PYTHON_MODULE=OFF', '-DBUILD_DOCS=OFF',
    '-DBUILD_JULIA_PACKAGE=OFF', '-DBUILD_SHARED_LIBS=OFF', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5', '-DCMAKE_CXX_FLAGS=/MP6 /EHsc')
Invoke-FlightBuild cmake @('--build', "$jsb\build", '--config', 'Release', '--target', 'libJSBSim', '--parallel', '4')
Invoke-FlightBuild cmake @('-S', "$root\core_sim\regional_flight", '-B', "$jsb\flight", "-DJSB_SOURCE=$src", "-DJSB_BUILD=$jsb\build")
Invoke-FlightBuild cmake @('--build', "$jsb\flight", '--config', 'Release')
