# Registers a Windows scheduled task that starts the receiver at every login of this user and restarts it if it stops.
# Runs without administrator rights (current user, limited). Remove it with: .\install_pc_task.ps1 -Remove
param([switch]$Remove, [string]$Python = "")
$name = "WiFiGuardReceiver"
if ($Remove) { Unregister-ScheduledTask -TaskName $name -Confirm:$false; "removed $name"; return }
if (-not $Python) { $Python = (Get-Command python -ErrorAction Stop).Source }
& $Python -c "import serial, paho.mqtt.client" 2>$null
if ($LASTEXITCODE -ne 0) { Write-Error "$Python lacks pyserial/paho-mqtt: pip install -r requirements.txt"; exit 1 }
$script = Join-Path $PSScriptRoot "run_on_pc.ps1"
$action = New-ScheduledTaskAction -Execute "powershell.exe" `
  -Argument "-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$script`" -Python `"$Python`""
$trigger = New-ScheduledTaskTrigger -AtLogOn -User "$env:USERDOMAIN\$env:USERNAME"
$principal = New-ScheduledTaskPrincipal -UserId "$env:USERDOMAIN\$env:USERNAME" -LogonType Interactive -RunLevel Limited
$settings = New-ScheduledTaskSettingsSet -StartWhenAvailable -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
  -ExecutionTimeLimit (New-TimeSpan -Seconds 0) -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) `
  -MultipleInstances IgnoreNew
Register-ScheduledTask -TaskName $name -Action $action -Trigger $trigger -Principal $principal -Settings $settings `
  -Description "Wi-Fi Guard receiver: reads the ESP32-C5 over USB and publishes to MQTT" -Force | Out-Null
"registered $name (python: $Python)"
"start now: Start-ScheduledTask -TaskName $name"