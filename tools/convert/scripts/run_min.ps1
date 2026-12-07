# One scripted wiiboot run with the window kept minimised (for unattended mod checks).
#   pwsh run_min.ps1 -Run <run folder> -Exe <wiiboot.exe> -Symbols <symbols.tsv> -Name NAME -Secs N -Script "T:BUTTONS@X,Y:HOLD;..."
# Sets WIIKIT_DISCLOG=1 and WIIKIT_AUDIODUMP=<run>/cap_NAME.wav; other WIIKIT_* variables
# (e.g. WIIKIT_AXTRACE) pass through from the caller. Kills only the PID it started, on timeout.
# Note: frame dumps of a minimised window are black, and SWBF3_SCRIPT times are wall-clock
# seconds, so on a busy machine start the inputs later (the title may still be loading).
param([string]$Run, [string]$Exe, [string]$Symbols, [string]$Name, [int]$Secs, [string]$Script)
$Repo = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$env:SWBF3_SCRIPT = $Script
$env:WIIKIT_DISCLOG = "1"
$env:WIIKIT_AUDIODUMP = "$Run\cap_$Name.wav"
Set-Location $Run
Remove-Item -Recurse -Force shadercache, shaderlist.txt, "dump_$Name" -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force "dump_$Name" | Out-Null
$wargs = @("extract", "--nand", "nand", "--fonts", "fonts", "--keys", "$Repo\config\keys.txt", "--overrides", "$Repo\config\overrides.txt",
  "--symbols", $Symbols, "--window", "1280x720", "--dump", "dump_$Name", "--dump-every", "600", "--quit-after", "$Secs")
$p = Start-Process -FilePath $Exe -ArgumentList $wargs -WindowStyle Minimized -PassThru `
  -RedirectStandardOutput "$Run\play_$Name.log" -RedirectStandardError "$Run\play_$Name.err"
"PID $($p.Id)"
Add-Type @"
using System; using System.Runtime.InteropServices;
public class MinWin { [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
                      [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h); }
"@
$deadline = (Get-Date).AddSeconds($Secs + 60)
while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
  $p.Refresh()
  $h = $p.MainWindowHandle
  if ($h -ne [IntPtr]::Zero -and -not [MinWin]::IsIconic($h)) { [MinWin]::ShowWindow($h, 7) | Out-Null }  # SW_SHOWMINNOACTIVE
  Start-Sleep -Milliseconds 500
}
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; "killed our PID $($p.Id) after timeout" }
"exit $($p.ExitCode)"
