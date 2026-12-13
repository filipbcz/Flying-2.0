[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$Bundle,
  [switch]$Preview
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$bundleRoot = (Resolve-Path -LiteralPath $Bundle).Path
$manifest = Get-Content -Raw -LiteralPath (Join-Path $bundleRoot 'bundle-manifest.json') | ConvertFrom-Json
if ($manifest.schemaVersion -ne 'flying.integrated-world-data.v1' -or
    $manifest.previewAirport -cnotmatch '^[A-Z0-9]{3,16}$' -or
    $manifest.installedManifestSha256 -notmatch '^[a-f0-9]{64}$') {
  throw 'Invalid regional world bundle manifest.'
}
$prefixes = @(
  'unreal/Content/Flying/Regional/',
  ('unreal/Content/Flying/RegionalPreview/' + $manifest.previewAirport + '/'),
  '.forgemind-tmp/managed/regional-airport-navigation/',
  '.forgemind-tmp/managed/lkctre-detail-inputs/'
)
$seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($entry in $manifest.files) {
  $relative = [string]$entry.path
  if ($relative -notmatch '^[A-Za-z0-9_./-]+$' -or $relative -match '(^|/)\.\.?(/|$)|//' -or -not $seen.Add($relative) -or
      -not @($prefixes | Where-Object { $relative.StartsWith($_, [StringComparison]::Ordinal) }).Count) {
    throw "Invalid or duplicate bundle path: $relative"
  }
  $source = Join-Path $bundleRoot $relative
  $item = Get-Item -LiteralPath $source
  if ($item.PSIsContainer -or $item.Length -ne $entry.sizeBytes -or
      (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash -ine $entry.sha256) {
    throw "Bundle checksum or size mismatch: $relative"
  }
}
$installManifest = '.forgemind-tmp/managed/regional-airport-navigation/install-manifest.json'
$regionalAsset = 'unreal/Content/Flying/Regional/DA_RegionalWorld.uasset'
$previewAsset = "unreal/Content/Flying/RegionalPreview/$($manifest.previewAirport)/DA_RegionalWorld.uasset"
foreach ($path in @($installManifest, $regionalAsset, $previewAsset)) {
  if (-not $seen.Contains($path)) { throw "Required bundle file is missing: $path" }
}
if ((Get-FileHash -LiteralPath (Join-Path $bundleRoot $installManifest) -Algorithm SHA256).Hash -ine $manifest.installedManifestSha256) {
  throw 'Bundle contains a different installed region.'
}
foreach ($entry in $manifest.files) {
  $target = Join-Path $root $entry.path
  $parent = Split-Path -Parent $target
  New-Item -ItemType Directory -Force -Path $parent | Out-Null
  if (-not (Test-Path -LiteralPath $target -PathType Leaf) -or
      (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash -ine $entry.sha256) {
    Copy-Item -LiteralPath (Join-Path $bundleRoot $entry.path) -Destination $target -Force
  }
}
if ($Preview) {
  $previewState = Join-Path $root '.forgemind-tmp/world-integration'
  New-Item -ItemType Directory -Force -Path $previewState | Out-Null
  'regional-airport-navigation' | Set-Content -Encoding Ascii -LiteralPath (Join-Path $previewState 'player-preview.package')
  "/Game/Flying/RegionalPreview/$($manifest.previewAirport)/DA_RegionalWorld.DA_RegionalWorld" |
    Set-Content -Encoding Ascii -LiteralPath (Join-Path $previewState 'player-preview.asset')
  'Verified regional preview' | Set-Content -Encoding Ascii -LiteralPath (Join-Path $previewState 'player-preview.enabled')
}
Write-Output "Verified and installed $($manifest.files.Count) private regional world files."
