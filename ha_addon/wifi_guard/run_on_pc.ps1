# Runs the Wi-Fi Guard receiver on this PC instead of as a Home Assistant add-on (the board stays plugged into the PC).
# Settings and the database live in %USERPROFILE%\wifi_guard\ (outside the repository: the options file holds the MQTT password).
# Output is appended to %USERPROFILE%\wifi_guard\receiver.log (started fresh when it passes 5 MB).
#   .\run_on_pc.ps1                       # start, and start again 15 s after it exits (Ctrl+C to stop; -Once = run one time)
#   .\run_on_pc.ps1 -Python C:\path\python.exe
# First time: pip install -r requirements.txt, copy options.example.json to %USERPROFILE%\wifi_guard\options.json and edit it.
# To start it automatically at every login: .\install_pc_task.ps1
param([string]$Python = "python", [switch]$Once)
$dir = Join-Path $env:USERPROFILE "wifi_guard"
New-Item -ItemType Directory -Force $dir | Out-Null
$opts = Join-Path $dir "options.json"
$log = Join-Path $dir "receiver.log"
if (-not (Test-Path $opts)) { Write-Error "Missing $opts (copy options.example.json there and fill it in)"; exit 1 }
if ((Test-Path $log) -and ((Get-Item $log).Length -gt 5MB)) { Move-Item $log "$log.old" -Force }
$env:WG_OPTIONS_PATH = $opts
$env:WG_DB_PATH = Join-Path $dir "wifi_guard.sqlite3"
$script = Join-Path $PSScriptRoot "receiver.py"
# cmd does the redirection so the receiver's log lines (written to stderr) land in the file without PowerShell error wrapping
# restart it ourselves if it ever exits (Task Scheduler only restarts a task that reports a failure); -Once runs it a single time
do {
    cmd /c "`"$Python`" -u `"$script`" >> `"$log`" 2>&1"
    if ($Once) { break }
    Add-Content $log ("{0} WARNING [run_on_pc] receiver exited with code {1}; starting it again in 15 s" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"), $LASTEXITCODE)
    Start-Sleep 15
} while ($true)