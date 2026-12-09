@echo off
setlocal
set "MONITOR_ENV=%~dp0..\firmware\build\monitor-venv"
if not exist "%MONITOR_ENV%\Scripts\python.exe" (
    python -m venv "%MONITOR_ENV%"
    if errorlevel 1 goto failed
)
"%MONITOR_ENV%\Scripts\python.exe" -c "import bleak" >nul 2>&1
if errorlevel 1 (
    "%MONITOR_ENV%\Scripts\python.exe" -m pip install -r "%~dp0monitor_requirements.txt"
    if errorlevel 1 goto failed
)
"%MONITOR_ENV%\Scripts\python.exe" "%~dp0earamp_monitor.py" %*
if errorlevel 1 goto failed
exit /b 0
:failed
pause
exit /b 1
