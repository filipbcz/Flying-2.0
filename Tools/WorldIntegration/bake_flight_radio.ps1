# Local 22.05 kHz mono vocabulary for the two simulated COM services.
$ErrorActionPreference = 'Stop'
$folder = Join-Path $PSScriptRoot '..\..\unreal\Saved\LKCTREFlight\COM'
New-Item -ItemType Directory -Force $folder | Out-Null
$voice = New-Object -ComObject SAPI.SpVoice
$english = $voice.GetVoices("Language=409")
if ($english.Count -gt 0) { $voice.Voice = $english.Item(0) }
$voice.Rate = 2
$words = @('zero','one','two','three','four','five','six','seven','eight','nine',
  'Trainer one. Radio check.','Trainer one, reading you five by five.',
  'Local automatic weather.','Wind','degrees','knots','wind calm','Visibility','kilometres',
  'Rain','snow','No precipitation','End of information.', 'Trainer one, request airfield information.',
  'Runway one five','Runway three three','Grass strip.','Low visibility.','point')
for ($i = 0; $i -lt $words.Count; $i++) {
  $file = New-Object -ComObject SAPI.SpFileStream
  $file.Format.Type = 22
  $file.Open((Join-Path $folder "$i.wav"), 3, $false)
  try {
    $voice.AudioOutputStream = $file
    [void]$voice.Speak($words[$i], 0)
  } finally { $file.Close() }
}
Write-Output "Generated $($words.Count) radio fragments."
