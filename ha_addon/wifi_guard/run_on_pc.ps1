# Runs the Wi-Fi Guard receiver on this PC instead of as a Home Assistant add-on (the board stays plugged into the PC).
# Settings and the database live in %USERPROFILE%\wifi_guard\ (outside the repository: the options file holds the MQTT password).
#   .\run_on_pc.ps1            # start (Ctrl+C to stop)
# First time: pip install -r requirements.txt, then copy options.example.json to %USERPROFILE%\wifi_guard\options.json and edit it.
$dir = Join-Path $env:USERPROFILE "wifi_guard"
New-Item -ItemType Directory -Force $dir | Out-Null
$opts = Join-Path $dir "options.json"
if (-not (Test-Path $opts)) { Write-Error "Missing $opts (copy options.example.json there and fill it in)"; exit 1 }
$env:WG_OPTIONS_PATH = $opts
$env:WG_DB_PATH = Join-Path $dir "wifi_guard.sqlite3"
python -u (Join-Path $PSScriptRoot "receiver.py")