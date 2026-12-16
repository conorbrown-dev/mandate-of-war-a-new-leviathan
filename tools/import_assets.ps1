# Runs Godot's asset import when it is needed: on a fresh checkout, and after an
# update changes how an asset is imported (the game cannot load it until then).
# Used by play_vs_ai.ps1 and run_game.ps1.
param(
    [Parameter(Mandatory)][string]$Godot,
    [Parameter(Mandatory)][string]$Project
)
$cache = Join-Path $Project ".godot\imported"
$stamp = Join-Path $Project ".godot\mow_imported.stamp"
if ((Test-Path $cache) -and (Test-Path $stamp)) {
    $since = (Get-Item $stamp).LastWriteTimeUtc
    $changed = Get-ChildItem (Join-Path $Project "assets") -Recurse -Filter *.import |
        Where-Object { $_.LastWriteTimeUtc -gt $since } | Select-Object -First 1
    if (-not $changed) { return }
}
Write-Host "Importing assets (a few minutes the first time)..." -ForegroundColor Cyan
$console = $Godot -replace '\.exe$', '_console.exe'
$importer = if (Test-Path $console) { $console } else { $Godot }
& $importer --headless --path $Project --import | Out-Null
if ($LASTEXITCODE -eq 0 -and (Test-Path $cache)) {
    Set-Content -Path $stamp -Value "" -Encoding ascii
}
