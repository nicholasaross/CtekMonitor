# Copies the CYD charger display to a connected CYD over mpremote.
#
#   pwsh cyd-display/deploy.ps1 -Port COM4              # copy everything; RailInfo stays main.py
#   pwsh cyd-display/deploy.ps1 -Port COM4 -Autostart   # also install as main.py and reset
#
# -Port is required: CYDs enumerate on whatever COM port is free, so check which board is
# plugged in first (its MAC; see README "The CYD display").
#
# Needs mpremote (uv tool install mpremote) and ctek_config.py (copy ctek_config.py.example).
# The pictures (ctek_art.py, ctek/) are in git; tools/make_art.py rebuilds them.
#
# boards.py and lib/ are RailInfo's CYD files, unchanged, so they can share the board with
# RailInfo's client. mpremote skips files that are already identical ("Up to date").
# To go back to RailInfo:  mpremote connect COM4 cp :railinfo_client.py :main.py + reset

param(
    [Parameter(Mandatory)][string]$Port,
    [switch]$Autostart
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not (Test-Path (Join-Path $here "ctek_config.py"))) {
    throw "ctek_config.py not found: copy ctek_config.py.example to ctek_config.py and fill it in."
}
foreach ($f in "ctek_art.py", "ctek\base_zoom.rgb", "ctek\leds_zoom.bin", "ctek\base_whole.rgb", "ctek\leds_whole.bin") {
    if (-not (Test-Path (Join-Path $here $f))) { throw "$f not found: run tools/make_art.py." }
}

Write-Output "Making folders ..."
# While the client runs, the board often resets as mpremote first connects, and mpremote gives
# up ("could not enter raw repl"). The next try finds it at the prompt.
for ($try = 1; $try -le 3; $try++) {
    mpremote connect $Port exec "import os`nfor d in ('lib', 'ctek'):`n    try: os.mkdir(d)`n    except OSError: pass" 2>$null
    if (-not $LASTEXITCODE) { break }
    if ($try -eq 3) { throw "mpremote failed on $Port" }
    Write-Output "  (the board was busy; trying again)"
}

Write-Output "Copying lib (RailInfo's) ..."
mpremote connect $Port cp "$here\lib\ili9341.py" "$here\lib\writer.py" "$here\lib\dotmatrix19.py" :lib/
if ($LASTEXITCODE) { throw "copying lib failed" }

Write-Output "Copying the pictures ..."
mpremote connect $Port cp "$here\ctek\base_zoom.rgb" "$here\ctek\leds_zoom.bin" `
    "$here\ctek\base_whole.rgb" "$here\ctek\leds_whole.bin" :ctek/
if ($LASTEXITCODE) { throw "copying the pictures failed" }

Write-Output "Copying the client and its settings ..."
mpremote connect $Port cp "$here\boards.py" "$here\ctek_config.py" "$here\ctek_art.py" `
    "$here\ctek_stages.py" "$here\ctek_board.py" "$here\ctek_client.py" :
if ($LASTEXITCODE) { throw "copying the client failed" }

if ($Autostart) {
    Write-Output "Installing as main.py and resetting ..."
    mpremote connect $Port cp "$here\ctek_client.py" :main.py
    if ($LASTEXITCODE) { throw "installing main.py failed" }
    mpremote connect $Port reset
} else {
    Write-Output "Done. Try it with:  mpremote connect $Port run `"$here\ctek_client.py`""
}
