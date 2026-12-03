' ============================================================
' launch.vbs  (double-click: start the console with NO console window at all)
'   .bat always flashes a command window for a moment; wscript never does.
'   Same effect as 启动.bat: runs start.ps1 hidden, then exits.
' ============================================================
Dim sh, fso, here, cmd
Set sh = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")
here = fso.GetParentFolderName(WScript.ScriptFullName)
sh.CurrentDirectory = here
cmd = "powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File """ & here & "\start.ps1"""
sh.Run cmd, 0, False
