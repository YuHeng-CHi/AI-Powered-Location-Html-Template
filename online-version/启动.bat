@echo off
chcp 65001 >nul 2>&1
cd /d "%~dp0"
rem 前台跑完就退出：成功后本窗口立刻关闭（不再停 2 秒）。
rem 失败时保留窗口 + pause，方便把错误看清楚。
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0start.ps1" %*
if errorlevel 1 (
    echo.
    echo 启动失败：把上面的错误发出来，或用 启动-调试.bat 看完整日志。
    pause
)
exit /b 0
