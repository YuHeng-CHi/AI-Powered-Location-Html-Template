@echo off
chcp 65001 >nul 2>&1
cd /d "%~dp0"
echo 调试模式：保留控制台窗口，能直接看到日志和报错。
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0start.ps1" -KeepConsole %*
pause
