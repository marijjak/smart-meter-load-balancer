@echo off
rem Funkcionalni testovi 2, 3 i 4 (seoba brojila), N = 10.
rem
rem   funkcionalni.bat            koristi x64\Debug
rem   funkcionalni.bat Release    koristi x64\Release
rem
rem   FT2: test1 upise brojila 3, 13 i 27, pa se WR 3 odjavi. Otisak brojila 0..29
rem        posle odjave mora biti isti kao pre nje (brojilo 13 je bilo kod WR 3).
rem   FT3: upis za brojilo 13 dok je WR 3 odsutan, pa povratak WR 3. Otisak posle
rem        povratka mora biti isti kao pre njega (staro + novo ocitavanje).
rem   FT4: odjave se svi WR-ovi osim WR 0, pa i WR 0 pokusa. LB ga odbija (poslednji),
rem        WR 0 radi dalje i otisak je isti.
rem
rem Odjava se pokrece fajlom (Worker.exe <id> -odjava <fajl>), isto kao taster q.
rem Ispis LB-a, otisci i rezultat idu u folder rezultati\ (ft_*.txt).

setlocal enabledelayedexpansion
set CFG=%1
if "%CFG%"=="" set CFG=Debug
set DIR=%~dp0x64\%CFG%
set OUT=%~dp0rezultati
set N=10
set PROSLO=0
set PALO=0

if not exist "%DIR%\LoadBalancer.exe" (
    echo Nema %DIR%\LoadBalancer.exe - prvo uradi Build ^(x64, %CFG%^).
    pause
    exit /b 1
)
tasklist /FI "IMAGENAME eq LoadBalancer.exe" 2>nul | find /I "LoadBalancer.exe" >nul && (
    echo LoadBalancer vec radi. Ugasi ga ^(q u njegovom prozoru^) pa pokreni ponovo.
    pause
    exit /b 1
)
if not exist "%OUT%" mkdir "%OUT%"
del /q "%OUT%\ft_*.txt" "%OUT%\odjava*" 2>nul
set LOG=%OUT%\ft_lb.txt
set RES=%OUT%\ft_rezultat.txt

echo Pokrecem LB (N = %N%) i %N% Worker-a...
start "LB" /min cmd /c ""%DIR%\LoadBalancer.exe" %N% > "%LOG%""
timeout /t 1 /nobreak >nul
set /a LAST=%N%-1
for /L %%i in (0,1,%LAST%) do call :startWorker %%i
call :waitWorkers %N% 10
if errorlevel 1 (
    echo Nisu se prijavila sva %N% Worker-a.
    goto finish
)

rem ---------------------------------------------------------------------------
echo.
echo ===== Funkcionalni test 2: upit posle odjave WR 3 =====
"%DIR%\User.exe" test1 > "%OUT%\ft_test1.txt"
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft2_pre.txt" >nul
echo odjava> "%OUT%\odjava3"
call :waitLog "Odjava WR 3 gotova" 30
call :waitWorkers 9 10
set OK=%errorlevel%
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft2_posle.txt" >nul
echo   brojilo 13 pre odjave:   & findstr /b /c:"13 " "%OUT%\ft2_pre.txt"
echo   brojilo 13 posle odjave: & findstr /b /c:"13 " "%OUT%\ft2_posle.txt"
call :same "%OUT%\ft2_pre.txt" "%OUT%\ft2_posle.txt" || set OK=1
call :report "FT2 upit posle odjave WR 3" %OK%

rem ---------------------------------------------------------------------------
echo.
echo ===== Funkcionalni test 3: upis dok je WR 3 odsutan, pa povratak =====
"%DIR%\User.exe" stress 13 1 1 > "%OUT%\ft3_upis.txt"
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft3_pre.txt" >nul
set OK=0
call :same "%OUT%\ft2_posle.txt" "%OUT%\ft3_pre.txt" && set OK=1
echo   brojilo 13 dok je WR 3 odsutan: & findstr /b /c:"13 " "%OUT%\ft3_pre.txt"
call :startWorker 3
call :waitLog "Povratak WR 3 gotov" 30 || set OK=1
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft3_posle.txt" >nul
echo   brojilo 13 posle povratka:      & findstr /b /c:"13 " "%OUT%\ft3_posle.txt"
call :same "%OUT%\ft3_pre.txt" "%OUT%\ft3_posle.txt" || set OK=1
call :report "FT3 upis dok je WR 3 odsutan, pa povratak" %OK%

rem ---------------------------------------------------------------------------
echo.
echo ===== Funkcionalni test 4: odjava poslednjeg WR-a =====
for /L %%i in (1,1,%LAST%) do echo odjava> "%OUT%\odjava%%i"
call :waitWorkers 1 60
set OK=%errorlevel%
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft4_pre.txt" >nul
echo odjava> "%OUT%\odjava0"
call :waitLog "Odjava WR 0 odbijena" 15 || set OK=1
timeout /t 2 /nobreak >nul
call :waitWorkers 1 1 || set OK=1
"%DIR%\User.exe" otisak 0 30 "%OUT%\ft4_posle.txt" >nul
call :same "%OUT%\ft3_posle.txt" "%OUT%\ft4_pre.txt" || set OK=1
call :same "%OUT%\ft4_pre.txt" "%OUT%\ft4_posle.txt" || set OK=1
call :report "FT4 odjava poslednjeg WR-a je odbijena, podaci ostaju" %OK%

:finish
taskkill /F /IM LoadBalancer.exe >nul 2>&1
timeout /t 2 /nobreak >nul
taskkill /F /IM Worker.exe >nul 2>&1
echo.
echo Proslo: %PROSLO%, palo: %PALO%. Detalji: %RES%, ispis LB-a: %LOG%
>> "%RES%" echo Proslo: %PROSLO%, palo: %PALO%
pause
exit /b %PALO%

rem ---------------------------------------------------------------------------
rem Pokrene Worker %1 sa fajlom za odjavu.
:startWorker
start "WR %1" /min "%DIR%\Worker.exe" %1 -odjava "%OUT%\odjava%1"
exit /b 0

rem Ceka dok ne radi tacno %1 Worker procesa, najvise %2 sekundi. errorlevel 1 ako ne doceka.
:waitWorkers
set /a TRIES=%2
:waitWorkersLoop
set CNT=0
for /f %%c in ('tasklist /FI "IMAGENAME eq Worker.exe" /NH 2^>nul ^| find /c /i "Worker.exe"') do set CNT=%%c
if "%CNT%"=="%1" exit /b 0
set /a TRIES-=1
if %TRIES% LEQ 0 (
    echo   Ocekivano %1 Worker-a, radi ih %CNT%.
    exit /b 1
)
timeout /t 1 /nobreak >nul
goto waitWorkersLoop

rem Ceka da se u ispisu LB-a pojavi tekst %1, najvise %2 sekundi. errorlevel 1 ako ne doceka.
:waitLog
set /a TRIES=%2
:waitLogLoop
findstr /c:%1 "%LOG%" >nul 2>&1 && (
    findstr /c:%1 "%LOG%"
    exit /b 0
)
set /a TRIES-=1
if %TRIES% LEQ 0 (
    echo   U ispisu LB-a nema: %1
    exit /b 1
)
timeout /t 1 /nobreak >nul
goto waitLogLoop

rem Da li su dva otiska ista. errorlevel 1 ako nisu.
:same
fc /b %1 %2 >nul 2>&1
exit /b %errorlevel%

rem Ispise i upise rezultat testa %1 (%2 = 0 znaci prosao).
:report
if "%~2"=="0" (
    echo %~1: PROSAO
    echo %~1: PROSAO>> "%RES%"
    set /a PROSLO+=1
) else (
    echo %~1: PAO
    echo %~1: PAO>> "%RES%"
    set /a PALO+=1
)
exit /b 0
