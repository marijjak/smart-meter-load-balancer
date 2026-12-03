@echo off
rem UMDH provera curenja memorije i broja handle-ova (logika je u umdh.ps1).
rem Mora kao administrator (gflags); ako nije, trazi dozvolu i pokrece se ponovo.
rem   umdh.bat            x64\Debug
rem   umdh.bat Release    x64\Release
net session >nul 2>&1
if errorlevel 1 (
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -ArgumentList '%*' -Verb RunAs"
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0umdh.ps1" %*
pause
