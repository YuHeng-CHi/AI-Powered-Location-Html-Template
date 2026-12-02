# 截取指定进程的主窗口（PrintWindow，可在窗口被遮挡时使用）
param(
    [string]$Exe,
    [string]$ExeArgs = '',
    [string]$Out = 'window.png',
    [int]$WaitMs = 5000,
    [switch]$Maximize
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if (-not ('WinCapture' -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class WinCapture {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr hWnd);
}
"@
}

$proc = Start-Process -FilePath $Exe -ArgumentList $ExeArgs -PassThru
try {
    $deadline = (Get-Date).AddMilliseconds($WaitMs)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 300
        $proc.Refresh()
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) { break }
    }
    if ($proc.MainWindowHandle -eq [IntPtr]::Zero) { throw '未找到主窗口句柄' }

    Start-Sleep -Milliseconds 1800
    if ($Maximize) { [WinCapture]::ShowWindow($proc.MainWindowHandle, 3) | Out-Null }
    else { [WinCapture]::ShowWindow($proc.MainWindowHandle, 5) | Out-Null }
    [WinCapture]::SetForegroundWindow($proc.MainWindowHandle) | Out-Null
    Start-Sleep -Milliseconds 900

    $rect = New-Object WinCapture+RECT
    [WinCapture]::GetWindowRect($proc.MainWindowHandle, [ref]$rect) | Out-Null
    $w = $rect.Right - $rect.Left
    $h = $rect.Bottom - $rect.Top
    if ($w -le 0 -or $h -le 0) { throw ('窗口尺寸异常 ' + $w + 'x' + $h) }

    # PowerShell 进程不是 DPI 感知的，GetWindowRect 返回的是"逻辑像素"，
    # 而窗口真实渲染在物理像素上；按 DPI 缩放比放大画布，否则只能截到左上角一块。
    $dpi = 96
    try { $dpi = [int][WinCapture]::GetDpiForWindow($proc.MainWindowHandle); if ($dpi -le 0) { $dpi = 96 } } catch { $dpi = 96 }
    $scale = $dpi / 96.0
    $pw = [int][Math]::Ceiling($w * $scale)
    $ph = [int][Math]::Ceiling($h * $scale)

    $bmp = New-Object System.Drawing.Bitmap($pw, $ph)
    $gfx = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $gfx.GetHdc()
    $ok = [WinCapture]::PrintWindow($proc.MainWindowHandle, $hdc, 2)
    $gfx.ReleaseHdc($hdc)
    $gfx.Dispose()
    $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    'CAPTURED ' + $Out + ' logical=' + $w + 'x' + $h + ' dpi=' + $dpi + ' pixels=' + $pw + 'x' + $ph + ' printwindow=' + $ok
} finally {
    if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null }
}
