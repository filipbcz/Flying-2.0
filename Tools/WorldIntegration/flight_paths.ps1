function Get-FlightLibraryRoot([string]$Checkout) {
    $config = Join-Path $Checkout '.forgemind-tmp\flight-data-root.txt'
    if (Test-Path -LiteralPath $config -PathType Leaf) {
        $path = [IO.File]::ReadAllText($config).Trim()
        if (![IO.Path]::IsPathRooted($path)) { throw "Expected an absolute data directory in $config" }
        return $path
    }
    return Join-Path $Checkout 'unreal\Saved\Flying'
}
function Get-FlightUserRoot([string]$Checkout) {
    if ($env:FLYING_DATA_ROOT) { return $env:FLYING_DATA_ROOT }
    return Get-FlightLibraryRoot $Checkout
}
