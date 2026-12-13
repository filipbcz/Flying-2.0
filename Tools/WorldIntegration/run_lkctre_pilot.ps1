[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$InstalledRegion,
  [string]$DetailInputs,
  [string]$UnrealRoot,
  [string]$Blender,
  [switch]$ReusePreparedSources,
  [switch]$OpenPreview,
  [switch]$Benchmark
)

$ErrorActionPreference = 'Stop'
$acquire = -not $DetailInputs -and -not $ReusePreparedSources
& (Join-Path $PSScriptRoot 'run_regional_preview.ps1') @PSBoundParameters -AcquireBaseSources:$acquire
