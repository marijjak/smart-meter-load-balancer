@echo off
rem Funkcionalni test 5: gasenje svih procesa usred rada (logika je u ft5.ps1).
rem   ft5.bat            x64\Debug
rem   ft5.bat Release    x64\Release
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0ft5.ps1" %*
pause
