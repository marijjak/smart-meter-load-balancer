@echo off
rem Stress test 2: vreme raspodele posle odjave jednog WR-a i vreme povratka, N = 10.
rem
rem   stress2.bat            koristi x64\Release (merenja se rade na Release verziji)
rem   stress2.bat Debug      koristi x64\Debug
rem
rem   1. pokrene LoadBalancer 10 i 10 Worker-a
rem   2. punjenje: 4 User-a upisu 10.000 brojila x 10 ocitavanja (100.000); WR 3 dobija
rem      oko 1.000 brojila i 10.000 ocitavanja
rem   3. otisak brojila 0..9999 pre seobe
rem   4. faza A (bez opterecenja): odjava WR 3 (oko 1.000 brojila, 10.000 ocitavanja),
rem      otisak, povratak WR 3, otisak
rem   5. faza B (uz opterecenje): isto, dok 2 User-a salju upise za druga brojila
rem      (100.000+ i 200.000+); i ta brojila su delom kod WR 3, pa se i ona sele
rem LB meri vreme od LEAVE_BEGIN do LEAVE_OK, vreme povratka i drzanje kriticne sekcije
rem mape u TSEOBA. Svaki otisak mora biti isti kao onaj pre seobe.
rem typeperf svake sekunde belezi CPU, memoriju, niti, handle-ove, context switch-eve i TCP.
rem Rezultati idu u folder rezultati\ (stress2_*.txt, stress2_perf.csv).

setlocal enabledelayedexpansion
set CFG=%1
if "%CFG%"=="" set CFG=Release
set DIR=%~dp0x64\%CFG%
set OUT=%~dp0rezultati
set N=10
set ODJAVA=3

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
del /q "%OUT%\stress2_*" "%OUT%\odjava*" 2>nul
set LOG=%OUT%\stress2_lb.txt
set RES=%OUT%\stress2_rezultat.txt

echo ===== Stress test 2 (N = %N%, %CFG%) =====
start "LB" /min cmd /c ""%DIR%\LoadBalancer.exe" %N% > "%LOG%""
timeout /t 1 /nobreak >nul
set /a LAST=%N%-1
for /L %%i in (0,1,%LAST%) do call :startWorker %%i
timeout /t 2 /nobreak >nul

echo   punjenje: 4 x 2.500 brojila x 10 ocitavanja
for /L %%u in (0,1,3) do (
    set /a FIRST=%%u*2500
    start "UR %%u" /min cmd /c ""%DIR%\User.exe" stress !FIRST! 2500 10 > "%OUT%\stress2_punjenje_ur%%u.txt""
)
call :waitUsers
"%DIR%\User.exe" otisak 0 10000 "%OUT%\stress2_otisak_pre.txt" > "%OUT%\stress2_otisak_pre_ispis.txt"

rem typeperf: brojaci iz perf_brojaci.txt + niti LB-a + procesi Worker-a
set CF=%OUT%\stress2_brojaci.txt
copy /y "%~dp0perf_brojaci.txt" "%CF%" >nul
typeperf -qx Thread | find "\Thread(LoadBalancer/" | find "Context Switches/sec" >> "%CF%"
typeperf -qx Process | find "\Process(Worker" | find "%% Processor Time" >> "%CF%"
start "typeperf" /min typeperf -cf "%CF%" -si 1 -o "%OUT%\stress2_perf.csv" -f CSV -y
timeout /t 2 /nobreak >nul

echo   faza A: odjava WR %ODJAVA% bez opterecenja
echo odjava> "%OUT%\odjava%ODJAVA%"
call :waitLog "Odjava WR %ODJAVA% gotova" 1 120
timeout /t 1 /nobreak >nul
"%DIR%\User.exe" otisak 0 10000 "%OUT%\stress2_otisak_A_odjava.txt" > nul
echo   faza A: povratak WR %ODJAVA% bez opterecenja
call :startWorker %ODJAVA%
call :waitLog "Povratak WR %ODJAVA% gotov" 1 120
"%DIR%\User.exe" otisak 0 10000 "%OUT%\stress2_otisak_A_povratak.txt" > nul

echo   faza B: odjava WR %ODJAVA% uz opterecenje (2 x 100.000 upisa za brojila 100.000+)
call :load 100000 odjava
timeout /t 2 /nobreak >nul
echo odjava> "%OUT%\odjava%ODJAVA%"
call :waitLog "Odjava WR %ODJAVA% gotova" 2 120
call :waitUsers
"%DIR%\User.exe" otisak 0 10000 "%OUT%\stress2_otisak_B_odjava.txt" > nul

echo   faza B: povratak WR %ODJAVA% uz opterecenje (2 x 100.000 upisa za brojila 200.000+)
call :load 200000 povratak
timeout /t 2 /nobreak >nul
call :startWorker %ODJAVA%
call :waitLog "Povratak WR %ODJAVA% gotov" 2 120
call :waitUsers
"%DIR%\User.exe" otisak 0 10000 "%OUT%\stress2_otisak_B_povratak.txt" > nul
timeout /t 2 /nobreak >nul

taskkill /F /IM typeperf.exe >nul 2>&1
taskkill /F /IM LoadBalancer.exe >nul 2>&1
timeout /t 2 /nobreak >nul
taskkill /F /IM Worker.exe >nul 2>&1

rem ---- rezultat
echo Stress test 2 (N = %N%, %CFG%, %NUMBER_OF_PROCESSORS% logickih jezgara)> "%RES%"
echo.>> "%RES%"
echo Redom: faza A (bez opterecenja) odjava i povratak, pa faza B (uz opterecenje) odjava i povratak.>> "%RES%"
findstr /c:"Odjava WR" /c:"Povratak WR" /c:"TSEOBA drzanje" /c:"GRESKA" "%LOG%" >> "%RES%"
echo.>> "%RES%"
set PALO=0
call :compare "%OUT%\stress2_otisak_pre.txt" "%OUT%\stress2_otisak_A_odjava.txt" "faza A, otisak posle odjave"
call :compare "%OUT%\stress2_otisak_pre.txt" "%OUT%\stress2_otisak_A_povratak.txt" "faza A, otisak posle povratka"
call :compare "%OUT%\stress2_otisak_pre.txt" "%OUT%\stress2_otisak_B_odjava.txt" "faza B, otisak posle odjave"
call :compare "%OUT%\stress2_otisak_pre.txt" "%OUT%\stress2_otisak_B_povratak.txt" "faza B, otisak posle povratka"
echo.>> "%RES%"
for %%f in (pre A_odjava A_povratak B_odjava B_povratak) do (
    echo otisak %%f:>> "%RES%"
    findstr /c:"UKUPNO" "%OUT%\stress2_otisak_%%f.txt" >> "%RES%"
)
echo.>> "%RES%"
for %%p in (odjava povratak) do for /L %%u in (0,1,1) do (
    echo opterecenje tokom faze B, %%p, UR %%u:>> "%RES%"
    findstr /c:"Potvrdjeno" /c:"Gresaka" /c:"Upisa u sekundi" /c:"Kasnjenje" "%OUT%\stress2_%%p_ur%%u.txt" >> "%RES%"
)

echo.
type "%RES%"
echo.
echo Rezultati su u %OUT% (stress2_rezultat.txt, stress2_perf.csv, stress2_lb.txt)
pause
exit /b %PALO%

rem ---------------------------------------------------------------------------
rem Pokrene Worker %1 sa fajlom za odjavu.
:startWorker
start "WR %1" /min "%DIR%\Worker.exe" %1 -odjava "%OUT%\odjava%1"
exit /b 0

rem Opterecenje: 2 User-a, svaki 20.000 brojila x 5 upisa, od brojila %1 (ispis u stress2_%2_ur*.txt).
:load
for /L %%u in (0,1,1) do (
    set /a FIRST=%1+%%u*20000
    start "UR %%u" /min cmd /c ""%DIR%\User.exe" stress !FIRST! 20000 5 > "%OUT%\stress2_%2_ur%%u.txt""
)
exit /b 0

rem Ceka dok se svi User.exe procesi ne zavrse.
:waitUsers
timeout /t 1 /nobreak >nul
tasklist /FI "IMAGENAME eq User.exe" 2>nul | find /I "User.exe" >nul && goto waitUsers
exit /b 0

rem Ceka da se u ispisu LB-a tekst %1 pojavi bar %2 puta, najvise %3 sekundi.
:waitLog
set /a TRIES=%3
:waitLogLoop
set CNT=0
for /f %%c in ('findstr /c:%1 "%LOG%" 2^>nul ^| find /c /v ""') do set CNT=%%c
if %CNT% GEQ %2 exit /b 0
set /a TRIES-=1
if %TRIES% LEQ 0 (
    echo   U ispisu LB-a nema: %1
    exit /b 1
)
timeout /t 1 /nobreak >nul
goto waitLogLoop

rem Uporedi dva otiska i upise rezultat (%3 = opis).
:compare
fc /b %1 %2 >nul 2>&1
if errorlevel 1 (
    echo %~3: NE POKLAPA SE>> "%RES%"
    set PALO=1
) else (
    echo %~3: isti kao pre seobe>> "%RES%"
)
exit /b 0
