param([int]$TargetPid, [string]$Out = 'tests\tmp\console-probe.txt')
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class ConProbe {
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool FreeConsole();
  [DllImport("kernel32.dll", SetLastError=true)] public static extern bool AttachConsole(uint pid);
  [DllImport("kernel32.dll")] public static extern uint GetConsoleOutputCP();
  [DllImport("kernel32.dll")] public static extern IntPtr GetConsoleWindow();
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
}
'@
[ConProbe]::FreeConsole() | Out-Null
$attached = [ConProbe]::AttachConsole([uint32]$TargetPid)
if (-not $attached) {
    Set-Content -Path $Out -Value 'ATTACH_FAILED' -Encoding UTF8
    exit 1
}
$cp = [ConProbe]::GetConsoleOutputCP()
$h = [ConProbe]::GetConsoleWindow()
$visible = [ConProbe]::IsWindowVisible($h)
# 附上目标控制台后 stdout 会跑到那个窗口里，所以结果写文件
Set-Content -Path $Out -Value ('outputCP=' + $cp + ' consoleVisible=' + $visible) -Encoding UTF8
