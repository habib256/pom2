# The real POM2.exe, started the way Explorer starts it, with an empty profile.
#
# Until 2026-12-18 no CI job had ever opened POM2's window on Windows: the jobs
# ran `--help` and the headless tool. The first try found a console window in
# front of the emulator, a default window wider than a small laptop, and a
# silent exit on a PC without OpenGL. This pins the three:
#   1. without a usable OpenGL, POM2 says so in a dialog (or opens, where the
#      host has a driver); it never goes away without a word. Where it says so,
#      the same start with stderr a pipe and no console to share (an unattended
#      start) shows NO dialog: the message reaches the pipe and POM2 exits;
#   2. with one (-MesaDir: Mesa's software renderer, copied beside the exe),
#      four launches in a row open a window titled "POM2 v…", inside the work
#      area of a 1366x768 screen, title bar included, with no console window,
#      and closing it ends the process with status 0. The third reopens a
#      geometry saved on a bigger screen, the fourth one saved on a monitor
#      that is gone (WindowFit.h).
#   3. at the end of a Windows session, what a quit saves is on disk when
#      WM_ENDSESSION returns: the process may be killed right after
#      (SessionEndHost.h). A refused end (wParam 0) changes nothing;
#   4. the same for the disks: a 6502 program writes to a hard disk and to a
#      floppy, and before the autosave (1 s) has run the session ends. Both
#      files carry the writes when the message returns; with both files held
#      by another program, a rescue copy of each does (MediaRescue.h);
#   5. the same with Windows itself ending the program, through the Restart
#      Manager. Signing the runner out would end the job with it: that is the
#      one step not made here.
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
public class Rm {   // Restart Manager: what an installer uses to close a program
  [StructLayout(LayoutKind.Sequential)] public struct Proc { public int Pid; public System.Runtime.InteropServices.ComTypes.FILETIME Start; }
  [DllImport("rstrtmgr.dll", CharSet=CharSet.Unicode)] static extern int RmStartSession(out uint s, int flags, StringBuilder key);
  [DllImport("rstrtmgr.dll", CharSet=CharSet.Unicode)] static extern int RmRegisterResources(uint s, uint nf, string[] f, uint np, Proc[] p, uint ns, string[] sv);
  [DllImport("rstrtmgr.dll")] static extern int RmShutdown(uint s, uint flags, IntPtr cb);
  [DllImport("rstrtmgr.dll")] static extern int RmEndSession(uint s);
  public static int Count(byte[] b, byte v) { int n = 0; foreach (var x in b) if (x == v) n++; return n; }
  // 0, or the Windows error. Never forced: flags 0 only asks.
  public static int Close(System.Diagnostics.Process p) {
    long t = p.StartTime.ToFileTimeUtc(); uint s; var one = new Proc { Pid = p.Id };
    one.Start.dwLowDateTime = (int)(t & 0xFFFFFFFF); one.Start.dwHighDateTime = (int)(t >> 32);
    int e = RmStartSession(out s, 0, new StringBuilder(64));
    if (e != 0) return e;
    try {
      e = RmRegisterResources(s, 0, null, 1, new[] { one }, 0, null);
      return e != 0 ? e : RmShutdown(s, 0, IntPtr.Zero);
    } finally { RmEndSession(s); }
  }
}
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
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
  public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint flags, uint ms, out IntPtr res);
  // DWMWA_EXTENDED_FRAME_BOUNDS = 9: the frame as drawn, title bar included,
  // without the invisible resize borders GetWindowRect counts.
  [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out Rect r, int size);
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
function Start-Pom2([string] $dir, [string[]] $cli = @(), [string] $log = '') {
    $more = @{}
    if ($log) { $more.RedirectStandardError = $log; $more.RedirectStandardOutput = "$log.out" }
    if ($cli) { $more.ArgumentList = $cli }
    $p = Start-Process -FilePath (Join-Path $dir 'POM2.exe') -WorkingDirectory $dir -PassThru @more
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

# 1b. The same failure, unattended: stderr a pipe the parent reads, and a
# console of POM2's own with no window (CreateNoWindow), so no shell shares it.
# A modal dialog there blocks the start forever (HostConsole.cpp); the message
# must reach the pipe instead, and POM2 must exit with a failure status.
if ($w.Class -eq '#32770') {
    $si = New-Object System.Diagnostics.ProcessStartInfo
    $si.FileName = Join-Path $bare 'POM2.exe'
    $si.WorkingDirectory = $bare
    $si.UseShellExecute = $false
    $si.CreateNoWindow = $true
    $si.RedirectStandardError = $true
    $q = [System.Diagnostics.Process]::Start($si)
    $errText = $q.StandardError.ReadToEndAsync()   # read while it runs: a full pipe blocks the child
    if (-not $q.WaitForExit(30000)) {
        Shot '1b-stuck'; $q.Kill()
        throw "stderr redirected: POM2 did not exit (a dialog nobody can see?)"
    }
    $q.WaitForExit()                                # flushes the async reader
    $err = $errText.Result
    Write-Host "stderr redirected: exit $($q.ExitCode); stderr: $($err.Trim())"
    if ($q.ExitCode -eq 0) { throw "stderr redirected: a failed start exited with status 0" }
    if ($err -notmatch 'POM2: .*(OpenGL|display could not be opened)') {
        throw "stderr redirected: the reason did not reach stderr"
    }
    Remove-Item -Recurse -Force (Join-Path $env:APPDATA 'POM2'), (Join-Path $env:LOCALAPPDATA 'POM2') -ErrorAction SilentlyContinue
} else {
    Write-Host 'host OpenGL works: the unattended failure (1b) is not exercised on this host'
}

# 2. Mesa.
# The CPU renderer by name: left to choose, Mesa takes its Direct3D 12 driver.
$env:GALLIUM_DRIVER = 'llvmpipe'
# Saved geometries to reopen: x, y, w, h. Launch 3: 1568x850 at (100,100),
# saved on a 1920x1080 screen. Launch 4: a window on a second monitor, at
# x=2560, that is no longer plugged. Appended to state.cfg after the previous
# launch saved its own: the last line of a key wins there.
$cfg = Join-Path $env:APPDATA 'POM2\state.cfg'
$seeds = @{ 3 = @(100, 100, 1568, 850); 4 = @(2560, 120, 1400, 800) }
foreach ($n in 1..4) {
    if ($seeds.ContainsKey($n)) {
        $g = $seeds[$n]
        New-Item -ItemType Directory -Force -Path (Split-Path $cfg) | Out-Null
        Add-Content -Path $cfg -Value @('', "window_x=$($g[0])", "window_y=$($g[1])",
            "window_w=$($g[2])", "window_h=$($g[3])", 'window_maximized=false')
        Write-Host "launch $($n): saved geometry $($g[2])x$($g[3]) at $($g[0]),$($g[1])"
    }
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
    # The title bar too: a client area inside the work area says nothing about
    # the frame above it, and a title bar above the screen cannot be dragged.
    $f = New-Object Win+Rect
    if ([Win]::DwmGetWindowAttribute($w.H, 9, [ref] $f, 16) -eq 0) {
        Write-Host "launch $($n): frame $($f.L),$($f.T) - $($f.R),$($f.B)"
        if ($f.L -lt $a.Left -or $f.T -lt $a.Top -or $f.R -gt $a.Right -or $f.B -gt $a.Bottom) {
            throw "launch $($n): the title bar or frame is off the screen"
        }
    }

    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(20000)) { Shot "2-stuck-$n"; $p.Kill(); throw "launch $($n): POM2 did not close" }
    if ($p.ExitCode -ne 0) { throw "launch $($n): exit status $($p.ExitCode)" }
}

# 3. The end of the session: WM_QUERYENDSESSION (0x11), WM_ENDSESSION (0x16).
# The window is moved first, so that state.cfg must change; it is read back as
# soon as the message returns, and the process is then killed, as Windows may.
$p = Start-Pom2 $mesa
$w = Wait-Window $p 60 { $_.Title -like 'POM2 v*' }
if (-not $w) { throw 'session end: no POM2 window' }
Start-Sleep 8
function Send-Pom2([uint32] $msg, [int] $wp) {
    $res = [IntPtr]::Zero
    $ok = [Win]::SendMessageTimeout($w.H, $msg, [IntPtr] $wp, [IntPtr]::Zero, 0, 20000, [ref] $res)
    if ($ok -eq [IntPtr]::Zero) { Shot '3-no-answer'; throw "session end: no answer to message $msg" }
    $res.ToInt64()
}
function Saved-X { $l = @(Get-Content $cfg | Where-Object { $_ -match '^window_x=' }); if ($l) { $l[-1] } }
# SWP_NOZORDER | SWP_NOACTIVATE
[void][Win]::SetWindowPos($w.H, [IntPtr]::Zero, 137, 60, 900, 600, 0x14)
Start-Sleep 2
$old = Saved-X
if ((Send-Pom2 0x11 0) -ne 1) { throw 'session end: POM2 refused WM_QUERYENDSESSION' }
[void](Send-Pom2 0x16 0)
Start-Sleep 3
if ($p.HasExited -or (Saved-X) -ne $old) { throw 'session end: a refused end was taken for a real one' }
$clock = [System.Diagnostics.Stopwatch]::StartNew()
[void](Send-Pom2 0x16 1)
$new = Saved-X; $ms = $clock.ElapsedMilliseconds
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
Write-Host "session end: '$old' -> '$new', answered in $ms ms"
if ($new -eq $old) { throw 'session end: the settings were not saved when WM_ENDSESSION returned' }
if ($ms -gt 5000) { throw "session end: $ms ms, over Windows' 5 s" }

# Left alive (Restart Manager), POM2 closes by itself, with status 0.
$p.WaitForExit()
$p = Start-Pom2 $mesa
$w = Wait-Window $p 60 { $_.Title -like 'POM2 v*' }
if (-not $w) { throw 'session end: no POM2 window (second start)' }
Start-Sleep 8
[void](Send-Pom2 0x16 1)
if (-not $p.WaitForExit(20000)) { Shot '3-stuck'; $p.Kill(); throw 'session end: POM2 did not close' }
if ($p.ExitCode -ne 0) { throw "session end: exit status $($p.ExitCode)" }

# 4. The disks. Hard disk: block 3 filled with $4C. Floppy (.nib, all $AA):
# 256 bytes $FF written on the track under the head, 32 cycles each. The block
# goes last: its autosave may come sooner than the floppy's. No ROM is
# needed: the program goes in at $0300 through --ai-control and ends on a JMP
# to itself, $0200 set to 1.
$media = Join-Path $root 'media'
$hdv = Join-Path $media 'data.hdv'; $nib = Join-Path $media 'floppy.nib'
$api = 'http://127.0.0.1:6599'
$pomLog = Join-Path $root 'pom2.log'
$program = '78ADEAC0ADE9C0A000A200CAD0FD88D0FA' +                       # SEI; drive 1, motor on, wait
    'ADEDC0ADEEC0A9FFA0008DEFC0CDECC0' + '4868EAEAEAEAEAEA8DEDC0CDECC088D0EF' + # write mode, 256 bytes
    'ADEEC0ADECC0ADE8C0' +                                                # read mode, motor off
    'A9038DF0C0A9008DF1C0A202A000A94C8DF2C0C8D0FACAD0F7' +                # the block, last
    'A9018D00024C5903'                                                    # done
function Post-Pom2([string] $path, $body) {
    Invoke-RestMethod -Method Post -Uri "$api$path" -ContentType 'application/json' -Body ($body | ConvertTo-Json) -TimeoutSec 10
}
function Hdv-Written([string] $f) { $b = [IO.File]::ReadAllBytes($f); $b.Length -eq 1048576 -and $b[1536] -eq 0x4C -and $b[2047] -eq 0x4C }
function Nib-Written([string] $f) { [Rm]::Count([IO.File]::ReadAllBytes($f), 0xFF) -ge 200 }
# A running POM2 whose two disks hold writes their files do not have yet.
# The autosave can win on a slow host: then again, from the start.
function Start-WithUnsavedDisks {
    foreach ($try in 1..4) {
        Remove-Item -Recurse -Force $media -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force -Path $media | Out-Null
        [IO.File]::WriteAllBytes($hdv, (New-Object byte[] 1048576))
        [IO.File]::WriteAllBytes($nib, [byte[]] (, 0xAA * 232960))
        $script:p = Start-Pom2 $mesa @('--ai-control=6599', '--slot', '7=hdv',
            '--mount', "`"s7d1:$hdv`"", '--mount', "`"s6d1:$nib`"") $pomLog
        $script:w = Wait-Window $script:p 60 { $_.Title -like 'POM2 v*' }
        if (-not $script:w) { throw 'disks: no POM2 window' }
        $ready = $false
        foreach ($i in 1..60) {
            try {
                $st = Invoke-RestMethod "$api/status" -TimeoutSec 5
                if (@($st.block_storage | Where-Object { $_.slot -eq 7 -and $_.path }).Count -and
                    @($st.disks | Where-Object { $_.slot -eq 6 -and $_.loaded }).Count) { $ready = $true; break }
            } catch { }
            Start-Sleep -Milliseconds 500
        }
        if (-not $ready) { Shot '4-not-mounted'; throw "disks: not mounted: $($st | ConvertTo-Json -Depth 5 -Compress)" }
        Start-Sleep 2
        [void](Post-Pom2 '/mem?addr=512&bank=main' @{ data = '00' })
        [void](Post-Pom2 '/mem?addr=768&bank=main' @{ data = $program })
        [void](Post-Pom2 '/cpu' @{ pc = 768 })
        $done = $false
        foreach ($i in 1..500) {
            if ((Invoke-RestMethod "$api/mem?addr=512&len=1" -TimeoutSec 5).data -eq '01') { $done = $true; break }
            Start-Sleep -Milliseconds 10
        }
        if (-not $done) { Shot '4-program'; throw 'disks: the 6502 program did not finish' }
        $early = (Hdv-Written $hdv) -or (Nib-Written $nib)
        if (-not $early) {
            $st = Invoke-RestMethod "$api/status" -TimeoutSec 5
            Write-Host "disks before the end: $($st.block_storage | ConvertTo-Json -Compress) $($st.floppy_storage | ConvertTo-Json -Compress)"
            return
        }
        Write-Host "disks: attempt $($try): the autosave came first"
        Stop-Process -Id $script:p.Id -Force; $script:p.WaitForExit()
    }
    throw 'disks: the autosave came first four times'
}
# What POM2 said and what lies in the folder: the reason of a failure below.
function Fail-Disks([string] $why) {
    Get-ChildItem $media | ForEach-Object { Write-Host "  $($_.Name) $($_.Length) bytes, $($_.LastWriteTime.ToString('HH:mm:ss.fff'))" }
    foreach ($l in $pomLog, "$pomLog.out") { if (Test-Path $l) { Get-Content $l | ForEach-Object { Write-Host "  POM2: $_" } } }
    throw $why
}
function Copies([string] $stem) { @(Get-ChildItem $media -Filter "$stem.guest-*" -ErrorAction SilentlyContinue) }

Start-WithUnsavedDisks
$clock = [System.Diagnostics.Stopwatch]::StartNew()
[void](Send-Pom2 0x16 1)
$ms = $clock.ElapsedMilliseconds
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
$p.WaitForExit()
$h = Hdv-Written $hdv; $f = Nib-Written $nib
Write-Host "disks: hard disk saved: $h, floppy saved: $f, answered in $ms ms"
if (-not $h -or -not $f) { Fail-Disks 'disks: the guest writes were not in the files when WM_ENDSESSION returned' }
if (@(Copies 'data').Count -or @(Copies 'floppy').Count) { Fail-Disks 'disks: a rescue copy was made of a disk that was saved' }

# 4b. Both files held open by another program (no delete sharing): neither can
# be replaced. The files stay as they were, a copy of each holds the writes.
Start-WithUnsavedDisks
$held = @($hdv, $nib) | ForEach-Object { [IO.File]::Open($_, 'Open', 'Read', 'Read') }
try {
    $clock.Restart()
    [void](Send-Pom2 0x16 1)
    $ms = $clock.ElapsedMilliseconds
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    $p.WaitForExit()
} finally { $held | ForEach-Object { $_.Dispose() } }
$ch = @(Copies 'data'); $cf = @(Copies 'floppy')   # a function's array of one comes back bare
Write-Host "disks held: copies $(($ch + $cf | ForEach-Object Name) -join ', '), answered in $ms ms"
if ((Hdv-Written $hdv) -or (Nib-Written $nib)) { Fail-Disks 'disks held: the files were written: the case tests nothing' }
if ($ch.Count -ne 1 -or $cf.Count -ne 1) { Fail-Disks 'disks held: not one rescue copy of each disk' }
if (-not (Hdv-Written $ch[0].FullName) -or -not (Nib-Written $cf[0].FullName)) { Fail-Disks 'disks held: a copy lacks the guest writes' }
if ($ms -gt 5000) { throw "disks held: $ms ms, over Windows' 5 s" }

# 5. Windows closes the program itself: the real messages, in their order.
Start-WithUnsavedDisks
$e = [Rm]::Close($p)
if ($e -ne 0) { Shot '5-restart-manager'; throw "Restart Manager: error $e" }
if (-not $p.WaitForExit(20000)) { Shot '5-stuck'; $p.Kill(); throw 'Restart Manager: POM2 did not close' }
$h = Hdv-Written $hdv; $f = Nib-Written $nib
Write-Host "closed by Windows: hard disk saved: $h, floppy saved: $f, exit status $($p.ExitCode)"
if (-not $h -or -not $f) { Fail-Disks 'Restart Manager: the guest writes were lost' }
if ($p.ExitCode -ne 0) { throw "Restart Manager: exit status $($p.ExitCode)" }
Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
Write-Host 'OK: POM2 opens, alone and whole, on a 1366x768 screen, saved geometries included; the end of a session saves'
