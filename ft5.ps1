# Funkcionalni test 5: gasenje svih procesa usred rada.
#
# Pokrece LB (N = 10), 10 Worker-a i 4 User-a koji salju upise. Posle 3 sekunde,
# dok upisi jos teku, LB dobija zahtev za gasenje (fajl iz -stop, isto kao taster q).
# Test prolazi ako se za najvise 15 s ugase SVI procesi i ako svaki u svom ispisu
# javi da je zavrsio (LB i Worker "Ugasen", User "Kraj") - to znaci da su se sve
# niti same zavrsile, jer proces ispisuje to tek posle cekanja na sve svoje niti.
# Rezultat: rezultati\ft5_rezultat.txt; ispisi procesa: rezultati\ft5_*.txt.

param([string]$Cfg = "Debug")

$root = $PSScriptRoot
$dir  = Join-Path $root "x64\$Cfg"
$out  = Join-Path $root "rezultati"
$N    = 10
$stop = Join-Path $out "ft5_stop"

if (-not (Test-Path "$dir\LoadBalancer.exe")) { Write-Host "Nema $dir\LoadBalancer.exe - prvo uradi Build (x64, $Cfg)."; exit 1 }
if (Get-Process LoadBalancer, Worker, User -ErrorAction SilentlyContinue) {
    Write-Host "LoadBalancer, Worker ili User vec rade. Ugasi ih pa pokreni ponovo."; exit 1
}
New-Item -ItemType Directory -Force $out | Out-Null
Remove-Item "$out\ft5_*" -ErrorAction SilentlyContinue

# Pokrene program u svom (umanjenom) prozoru, sa ispisom u fajl.
function Start-Logged($exe, $argList, $log) {
    Start-Process cmd -ArgumentList "/c `"`"$dir\$exe`" $argList > `"$log`" 2>&1`"" -WindowStyle Minimized
}

Write-Host "Pokrecem LB (N = $N), $N Worker-a i 4 User-a..."
Start-Logged "LoadBalancer.exe" "$N -stop `"$stop`"" "$out\ft5_lb.txt"
Start-Sleep -Milliseconds 800
for ($i = 0; $i -lt $N; $i++) { Start-Logged "Worker.exe" "$i" "$out\ft5_wr$i.txt" }
Start-Sleep -Seconds 2
for ($u = 0; $u -lt 4; $u++) { Start-Logged "User.exe" "stress $($u * 100000) 100000 10" "$out\ft5_ur$u.txt" }

Start-Sleep -Seconds 3
$lbThreads = (Get-Process LoadBalancer -ErrorAction SilentlyContinue).Threads.Count
$running   = @(Get-Process LoadBalancer, Worker, User -ErrorAction SilentlyContinue).Count
Write-Host "Usred rada: $running procesa, LB ima $lbThreads niti. Saljem zahtev za gasenje..."

$sw = [Diagnostics.Stopwatch]::StartNew()
New-Item -ItemType File $stop | Out-Null
while ((Get-Process LoadBalancer, Worker, User -ErrorAction SilentlyContinue) -and $sw.Elapsed.TotalSeconds -lt 15) {
    Start-Sleep -Milliseconds 50
}
$ms = [int]$sw.Elapsed.TotalMilliseconds
$left = @(Get-Process LoadBalancer, Worker, User -ErrorAction SilentlyContinue)
Start-Sleep -Milliseconds 500   # da cmd stigne da upise poslednje redove

# Provera ispisa: svaki proces mora da javi da je zavrsio.
$lines = @()
$ok = $left.Count -eq 0
$lbLog = Get-Content "$out\ft5_lb.txt" -ErrorAction SilentlyContinue
$lbOk = [bool]($lbLog | Select-String -SimpleMatch "[LB] Ugasen.")
$ok = $ok -and $lbOk
$lines += "LoadBalancer: " + $(if ($lbOk) { "ugasen uredno" } else { "NIJE javio da je ugasen" })
$m = $lbLog | Select-String -SimpleMatch -CaseSensitive "Korisnika:" | Select-Object -Last 1
if ($m) { $lines += "LB u trenutku gasenja: " + ($m.Line -replace '^\[LB\] ', '') }
$wrOk = 0
for ($i = 0; $i -lt $N; $i++) {
    if (Get-Content "$out\ft5_wr$i.txt" -ErrorAction SilentlyContinue | Select-String -SimpleMatch "Ugasen") { $wrOk++ }
}
$ok = $ok -and ($wrOk -eq $N)
$lines += "Worker-i ugaseni uredno: $wrOk / $N"
$urOk = 0
for ($u = 0; $u -lt 4; $u++) {
    $log = Get-Content "$out\ft5_ur$u.txt" -ErrorAction SilentlyContinue
    if ($log | Select-String -SimpleMatch "[UR] Kraj.") { $urOk++ }
}
$ok = $ok -and ($urOk -eq 4)
$lines += "User-i zavrsili uredno: $urOk / 4 (prekinuti usred slanja, ostatak zahteva ostaje bez odgovora)"
$lines += "Procesa usred rada: $running; LB niti usred rada: $lbThreads"
$lines += "Vreme od zahteva za gasenje do kraja svih procesa: $ms ms"
$lines += "Procesa ostalo posle 15 s: $($left.Count)"
$lines += ""
$lines += "FUNKCIONALNI TEST 5: " + $(if ($ok) { "PROSAO" } else { "PAO" })

$lines | Set-Content "$out\ft5_rezultat.txt"
$lines | ForEach-Object { Write-Host $_ }
if ($left.Count -gt 0) { $left | Stop-Process -Force }
