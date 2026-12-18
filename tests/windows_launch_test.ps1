# The real POM2.exe, started the way Explorer starts it, with an empty profile.
#
# Until 2026-12-18 no CI job had ever opened POM2's window on Windows: the jobs
# ran `--help` and the headless tool. The first try found a console window in
# front of the emulator, a default window wider than a small laptop, and a
# silent exit on a PC without OpenGL. This pins the three:
#   1. without a usable OpenGL, POM2 says so in a dialog (or opens, where the
#      host has a driver); it never goes away without a word;
#   2. with one (-MesaDir: Mesa's software renderer, copied beside the exe),
#      three launches in a row open a window titled "POM2 v…", inside the work
#      area of a 1366x768 screen, with no console window, and closing it ends
#      the process with status 0.
# It says nothing about a vendor's graphics driver, nor about sound.
#
#   pwsh tests/windows_launch_test.ps1 -PackageDir dist\POM2-Windows -MesaDir mesa\x64 -ShotDir shots
param(
    [Parameter(Mandatory)] [string] $PackageDir,
    [Parameter(Mandatory)] [string] $MesaDir,
    [string] $ShotDir = 'windows-launch-shots'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public class Win {
  public delegate bool Cb(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct Rect { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct Pt { public int X, Y; }
  [DllImport("user32.dll")] static extern bool EnumWindows(Cb cb, IntPtr l);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out Rect r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref Pt p);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public class W { public IntPtr H; public uint Pid; public string Title, Class; }
  public static List<W> Visible() {
    var all = new List<W>();
    EnumWindows((h, l) => {
      if (!IsWindowVisible(h)) return true;
      var t = new StringBuilder(512); var c = new StringBuilder(256); uint pid;
      GetWindowText(h, t, 512); GetClassName(h, c, 256); GetWindowThreadProcessId(h, out pid);
      all.Add(new W { H = h, Pid = pid, Title = t.ToString(), Class = c.ToString() });
      return true; }, IntPtr.Zero);
    return all;
  }
}
'@
[void][Win]::SetProcessDPIAware()
New-Item -ItemType Directory -Force -Path $ShotDir | Out-Null
$ShotDir = (Resolve-Path $ShotDir).Path

function Shot([string] $name) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $i = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($i)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $i.Save((Join-Path $ShotDir "$name.png")); $g.Dispose(); $i.Dispose()
}
# No redirection: it is what a double-click does, and a redirected stream
# would hide a console POM2 failed to let go of.
function Start-Pom2([string] $dir) {
    $p = Start-Process -FilePath (Join-Path $dir 'POM2.exe') -WorkingDirectory $dir -PassThru
    $null = $p.Handle      # keeps ExitCode readable after the exit
    $p
}
function Wait-Window($p, [int] $seconds, [scriptblock] $match) {
    for ($i = 0; $i -lt $seconds * 2; $i++) {
        $w = [Win]::Visible() | Where-Object { $_.Pid -eq $p.Id } | Where-Object $match | Select-Object -First 1
        if ($w) { return $w }
        if ($p.HasExited) { return $null }
        Start-Sleep -Milliseconds 500
    }
    $null
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) "pom2-launch-$PID"
$bare = Join-Path $root 'bare'; $mesa = Join-Path $root 'mesa'
Copy-Item -Recurse $PackageDir $bare
Copy-Item -Recurse $PackageDir $mesa
Copy-Item (Join-Path $MesaDir 'opengl32.dll'), (Join-Path $MesaDir 'libgallium_wgl.dll') $mesa
$env:APPDATA = Join-Path $root 'Roaming'; $env:LOCALAPPDATA = Join-Path $root 'Local'
New-Item -ItemType Directory -Force -Path $env:APPDATA, $env:LOCALAPPDATA | Out-Null
Set-DisplayResolution -Width 1366 -Height 768 -Force
Start-Sleep 2

# 1. Whatever OpenGL the host has.
$p = Start-Pom2 $bare
$w = Wait-Window $p 30 { $_.Title -like 'POM2 *' }
Start-Sleep 1; Shot '1-host-opengl'
if (-not $w) { throw "no usable OpenGL: POM2 went away without a word (exited: $($p.HasExited))" }
Write-Host "host OpenGL: '$($w.Title)' [$($w.Class)]"
if ($w.Class -eq '#32770' -and $w.Title -ne 'POM2 cannot start') { throw "unexpected dialog '$($w.Title)'" }
Stop-Process -Id $p.Id -Force; Start-Sleep 1
Remove-Item -Recurse -Force (Join-Path $env:APPDATA 'POM2'), (Join-Path $env:LOCALAPPDATA 'POM2') -ErrorAction SilentlyContinue

# 2. Mesa.
# The CPU renderer by name: left to choose, Mesa takes its Direct3D 12 driver.
$env:GALLIUM_DRIVER = 'llvmpipe'
foreach ($n in 1..3) {
    $before = [Win]::Visible() | ForEach-Object { $_.H }
    $p = Start-Pom2 $mesa
    $w = Wait-Window $p 60 { $_.Title -like 'POM2 v*' }
    Start-Sleep 8          # a console window comes up late
    Shot "2-launch-$n"
    if (-not $w -or $p.HasExited) { throw "launch $($n): no POM2 window (exited: $($p.HasExited))" }

    $console = [Win]::Visible() | Where-Object { $before -notcontains $_.H } |
        Where-Object { $_.Class -in 'CASCADIA_HOSTING_WINDOW_CLASS', 'ConsoleWindowClass' }
    if ($console) { throw "launch $($n): a console window is open beside POM2: '$($console[0].Title)'" }

    $r = New-Object Win+Rect; $o = New-Object Win+Pt
    [void][Win]::GetClientRect($w.H, [ref] $r); [void][Win]::ClientToScreen($w.H, [ref] $o)
    $a = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    Write-Host "launch $($n): '$($w.Title)' $($r.R)x$($r.B) at $($o.X),$($o.Y); work area $($a.Width)x$($a.Height)"
    if ($o.X -lt $a.Left -or $o.Y -lt $a.Top -or $o.X + $r.R -gt $a.Right -or $o.Y + $r.B -gt $a.Bottom) {
        throw "launch $($n): the window is partly off the screen"
    }

    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(20000)) { Shot "2-stuck-$n"; $p.Kill(); throw "launch $($n): POM2 did not close" }
    if ($p.ExitCode -ne 0) { throw "launch $($n): exit status $($p.ExitCode)" }
}
Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
Write-Host 'OK: POM2 opens, alone and whole, on a 1366x768 screen'
