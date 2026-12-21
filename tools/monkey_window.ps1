# Window chaos for tools/monkey.py --window: resizes, moves, minimises and restores the game's window at random,
# seeded, without ever taking focus (SWP_NOACTIVATE, SW_SHOWMINNOACTIVE, SW_SHOWNOACTIVATE), until the game ends.
# Each action goes to the log with the time, so a run that went wrong can be replayed by hand.
#
#   powershell -File monkey_window.ps1 -Needle RUNDIR -Seed N -Log FILE [-MinWait 1.5] [-MaxWait 6]
#
# The game is found by its command line (it contains the run folder), again before each action, since a level's
# end starts a new process.
param([string]$Needle, [int]$Seed, [string]$Log, [double]$MinWait = 1.5, [double]$MaxWait = 6)

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class MonkeyWin {
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int ht, uint f);
  [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int cmd);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  public static IntPtr Find(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p == pid && IsWindowVisible(h)) {
        var s = new StringBuilder(256); GetClassName(h, s, 256);
        if (s.ToString().StartsWith("SDL")) { found = h; return false; }
      }
      return true;
    }, IntPtr.Zero);
    return found;
  }
}
"@

$rng = New-Object System.Random($Seed)
$start = Get-Date
function Say($text) {
  $t = ((Get-Date) - $start).TotalSeconds
  Add-Content -Path $Log -Value ("{0:F2} {1}" -f $t, $text)
}
$NOSIZE = 0x1; $NOMOVE = 0x2; $NOZORDER = 0x4; $NOACTIVATE = 0x10
$sizes = @(@(640, 360), @(800, 600), @(960, 540), @(1280, 720), @(300, 200), @(1024, 300), @(400, 900), @(160, 120))
$missing = 0
while ($true) {
  Start-Sleep -Milliseconds ([int](1000 * ($MinWait + $rng.NextDouble() * ($MaxWait - $MinWait))))
  $procs = Get-CimInstance Win32_Process -Filter "Name='moh_frontline.exe'" | Where-Object { $_.CommandLine -like "*$Needle*" }
  $h = [IntPtr]::Zero
  foreach ($p in $procs) {
    $h = [MonkeyWin]::Find([uint32]$p.ProcessId)
    if ($h -ne [IntPtr]::Zero) { break }
  }
  if (-not $procs) {
    $missing++
    if ($missing -gt 5) { Say "game gone"; break }
    continue
  }
  $missing = 0
  if ($h -eq [IntPtr]::Zero) { continue }
  $k = $rng.Next(100)
  if ([MonkeyWin]::IsIconic($h)) {
    [void][MonkeyWin]::ShowWindowAsync($h, 4)  # SW_SHOWNOACTIVATE
    Say "restore"
  } elseif ($k -lt 45) {
    $s = $sizes[$rng.Next($sizes.Count)]
    [void][MonkeyWin]::SetWindowPos($h, [IntPtr]::Zero, 0, 0, $s[0], $s[1], $NOMOVE -bor $NOZORDER -bor $NOACTIVATE)
    Say ("resize {0}x{1}" -f $s[0], $s[1])
  } elseif ($k -lt 70) {
    $x = 40 + $rng.Next(600); $y = 40 + $rng.Next(300)
    [void][MonkeyWin]::SetWindowPos($h, [IntPtr]::Zero, $x, $y, 0, 0, $NOSIZE -bor $NOZORDER -bor $NOACTIVATE)
    Say ("move {0},{1}" -f $x, $y)
  } elseif ($k -lt 85) {
    [void][MonkeyWin]::ShowWindowAsync($h, 7)  # SW_SHOWMINNOACTIVE
    Say "minimise"
  } else {
    # Several quick resizes in a row, as dragging the window's corner does.
    for ($i = 0; $i -lt 12; $i++) {
      [void][MonkeyWin]::SetWindowPos($h, [IntPtr]::Zero, 0, 0, 500 + 40 * $i, 300 + 25 * $i, $NOMOVE -bor $NOZORDER -bor $NOACTIVATE)
      Start-Sleep -Milliseconds 16
    }
    Say "drag-resize"
  }
}
