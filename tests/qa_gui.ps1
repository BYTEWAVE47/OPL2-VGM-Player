param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$TrackA = "",
    [string]$TrackB = ""
)
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class QaNative {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT rect);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
  [DllImport("user32.dll", SetLastError=true)] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool WriteProcessMemory(IntPtr process, IntPtr address, byte[] buffer, IntPtr size, out IntPtr written);
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool CloseHandle(IntPtr handle);
}
"@ -ErrorAction SilentlyContinue

$script:failures = @()

function Capture-Client([IntPtr]$hwnd, [string]$path) {
    for ($attempt = 0; $attempt -lt 10; $attempt++) {
        $r = New-Object QaNative+RECT
        [QaNative]::GetClientRect($hwnd, [ref]$r) | Out-Null
        $w = $r.Right - $r.Left
        $h = $r.Bottom - $r.Top
        if ($w -le 0 -or $h -le 0) {
            Start-Sleep -Milliseconds 100
            continue
        }
        $bmp = New-Object System.Drawing.Bitmap($w, $h)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $hdc = $g.GetHdc()
        $ok = [QaNative]::PrintWindow($hwnd, $hdc, 1)
        $g.ReleaseHdc($hdc)
        $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose()
        $bmp.Dispose()
        Write-Output ("captured {0} ({1}x{2}, print={3})" -f $path, $w, $h, $ok)
        return
    }
    Write-Output "capture failed (window gone): $path"
    $script:failures += $path
}

function Key([IntPtr]$hwnd, [int]$vk) {
    [QaNative]::PostMessage($hwnd, 0x100, [IntPtr]$vk, [IntPtr]0) | Out-Null
    [QaNative]::PostMessage($hwnd, 0x101, [IntPtr]$vk, [IntPtr]0) | Out-Null
}

function Click([IntPtr]$hwnd, [int]$x, [int]$y) {
    $lp = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
    [QaNative]::PostMessage($hwnd, 0x201, [IntPtr]1, $lp) | Out-Null
    [QaNative]::PostMessage($hwnd, 0x202, [IntPtr]0, $lp) | Out-Null
}

# Windows rejects synthetic WM_DROPFILES messages: PostMessage validates the
# wParam as an HGLOBAL owned by the target process and returns
# ERROR_INVALID_HANDLE for anything else.  A real shell drag is the only way to
# exercise this path, so the scripted QA logs it as skipped.
function Skip-Drop {
    Write-Output "skip drag-and-drop: synthetic WM_DROPFILES is rejected by Windows"
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Get-ChildItem -Path $OutDir -Filter "qa_*.png" -ErrorAction SilentlyContinue | Remove-Item -Force

$startArgs = @{ FilePath = $Exe; PassThru = $true }
$argsList = @()
if ($TrackA -ne "") { $argsList += ('"' + $TrackA + '"') }
if ($TrackB -ne "") { $argsList += ('"' + $TrackB + '"') }
if ($argsList.Count -gt 0) { $startArgs.ArgumentList = ($argsList -join ' ') }
$p = Start-Process @startArgs

$hwnd = [IntPtr]::Zero
for ($i = 0; $i -lt 250; $i++) {
    Start-Sleep -Milliseconds 20
    $p.Refresh()
    if ($p.HasExited) { throw "process exited during startup" }
    if ($p.MainWindowHandle -ne 0) {
        $hwnd = $p.MainWindowHandle
        [QaNative]::SetWindowPos($hwnd, [IntPtr]::Zero, -2600, 80, 1120, 760, 0x0014) | Out-Null
        break
    }
}
if ($hwnd -eq [IntPtr]::Zero) { throw "no window" }
Start-Sleep -Seconds 3

function Step([string]$name) {
    $p.Refresh()
    if ($p.HasExited) {
        Write-Output "PROCESS EXITED before $name (code $($p.ExitCode))"
        $script:failures += $name
        return $false
    }
    Capture-Client $hwnd (Join-Path $OutDir ("qa_{0}.png" -f $name))
    return $true
}

if (-not (Step "01_playing")) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; exit 1 }
Key $hwnd 0x20
Start-Sleep -Milliseconds 350
Step "02_paused" | Out-Null
Start-Sleep -Seconds 2
Step "03_paused_hold" | Out-Null
Key $hwnd 0x27
Key $hwnd 0x27
Start-Sleep -Milliseconds 600
Step "04_seek_plus10" | Out-Null
Key $hwnd 0x20
Start-Sleep -Seconds 2
Step "05_resumed" | Out-Null
Key $hwnd 0x4C
Start-Sleep -Milliseconds 500
Step "06_loop_on" | Out-Null
Key $hwnd 0x26
Key $hwnd 0x26
Key $hwnd 0x26
Start-Sleep -Milliseconds 400
Step "07_volume_down" | Out-Null
Click $hwnd 170 214
Start-Sleep -Seconds 2
Step "08_second_track" | Out-Null
Key $hwnd 0x2E
Start-Sleep -Seconds 1
Step "09_after_remove" | Out-Null
Skip-Drop
Key $hwnd 0x20
Start-Sleep -Seconds 2
Step "10_restarted" | Out-Null
Start-Sleep -Seconds 1
Step "11_playing" | Out-Null

$p.Refresh()
if ($p.HasExited) {
    Write-Output "PROCESS EXITED at end (code $($p.ExitCode))"
} else {
    Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
}
if ($script:failures.Count -gt 0) {
    Write-Output ("FAILURES: " + ($script:failures -join ", "))
    exit 1
}
Write-Output "qa done"
