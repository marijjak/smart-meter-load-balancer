# Provera curenja memorije (UMDH) i broja handle-ova za LoadBalancer, Worker i User.
#
# Postupak:
#   1. gflags ukljuci pamcenje stekova alokacija (+ust) za sva tri programa
#   2. pokrene LB (N = 10) i 10 Worker-a, pa User-a koji ceka na pauzi (-pauza)
#   3. snimak 1 (posle pokretanja) za LB, Worker 0 i User; broj handle-ova
#   4. krug 1: 4 User-a upisu 10.000 brojila x 5 ocitavanja; User sa pauzom je jedan od njih
#   5. snimak 2 (posle kruga 1), User se gasi
#   6. krug 2: isti upisi jos jednom (ista brojila, pa mapa brojila u LB-u ne raste)
#   7. snimak 3 (posle kruga 2) za LB i Worker 0; broj handle-ova
#   8. uredno gasenje, gflags vrati na staro, UMDH poredi snimke
# Sta se ocekuje:
#   LB   2 -> 3: bez rasta (isti posao drugi put ne sme da ostavi memoriju ni handle-ove)
#   WR   2 -> 3: raste samo za nova ocitavanja (to su podaci, ne curenje)
#   User 1 -> 2: bez rasta posle zavrsenog posla
# Rezultati: rezultati\umdh_*.txt, sazetak u rezultati\umdh_rezultat.txt.
# Mora da radi kao administrator (gflags menja registry).

param([string]$Cfg = "Debug")

$root = $PSScriptRoot
$dir  = Join-Path $root "x64\$Cfg"
$out  = Join-Path $root "rezultati"
# umdh.exe i gflags.exe su deo "Debugging Tools for Windows" (Windows SDK).
$dbgCandidates = @(
    "${env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\x64",
    "$env:ProgramFiles\Windows Kits\10\Debuggers\x64",
    "${env:ProgramFiles(x86)}\Windows Kits\11\Debuggers\x64"
)
$dbg = $dbgCandidates | Where-Object { Test-Path "$_\umdh.exe" } | Select-Object -First 1
$N    = 10
$stop = Join-Path $out "umdh_stop"
$pause = Join-Path $out "umdh_pauza"

if (-not (Test-Path "$dir\LoadBalancer.exe")) { Write-Host "Nema $dir\LoadBalancer.exe - prvo uradi Build (x64, $Cfg)."; exit 1 }
if (-not $dbg) {
    Write-Host "Nisam nasao umdh.exe. Trazio sam u:"
    $dbgCandidates | ForEach-Object { Write-Host "  $_  (postoji folder: $(Test-Path $_))" }
    $found = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits", "$env:ProgramFiles\Windows Kits" -Recurse -Filter umdh.exe -ErrorAction SilentlyContinue | Select-Object -First 3
    if ($found) { Write-Host "Nadjen na drugom mestu:"; $found | ForEach-Object { Write-Host "  $($_.FullName)" } }
    $x = "${env:ProgramFiles(x86)}\Windows Kits\10\Debuggers\x64"
    if (Test-Path $x) { Write-Host "Sadrzaj $x :"; Get-ChildItem $x | Select-Object -First 25 | ForEach-Object { Write-Host "  $($_.Name)" } }
    Write-Host ""
    Write-Host "Instaliraj Debugging Tools for Windows: Windows SDK installer, oznaci samo 'Debugging Tools for Windows'."
    Write-Host ""
    Write-Host "Nastavljam BEZ UMDH snimaka: merim samo broj handle-ova."
}
else { Write-Host "UMDH: $dbg" }
$useUmdh = [bool]$dbg
if (Get-Process LoadBalancer, Worker, User -ErrorAction SilentlyContinue) {
    Write-Host "LoadBalancer, Worker ili User vec rade. Ugasi ih pa pokreni ponovo."; exit 1
}
New-Item -ItemType Directory -Force $out | Out-Null
Remove-Item "$out\umdh_*" -ErrorAction SilentlyContinue
$env:_NT_SYMBOL_PATH = $dir   # .pdb fajlovi su pored .exe

$programs = "LoadBalancer.exe", "Worker.exe", "User.exe"
if ($useUmdh) { foreach ($p in $programs) { & "$dbg\gflags.exe" /i $p +ust | Out-Null } }

function Start-Logged($exe, $argList, $log) {
    Start-Process cmd -ArgumentList "/c `"`"$dir\$exe`" $argList > `"$log`" 2>&1`"" -WindowStyle Minimized
}
# Proces po imenu i kraju komandne linije (npr. Worker sa id 0).
function Find-Pid($name, $tail) {
    (Get-CimInstance Win32_Process -Filter "Name='$name'" |
        Where-Object { $_.CommandLine -match $tail } | Select-Object -First 1).ProcessId
}
function Handles($id) { (Get-Process -Id $id -ErrorAction SilentlyContinue).HandleCount }
function Snap($id, $file) { if ($useUmdh) { & "$dbg\umdh.exe" -p:$id -f:"$out\$file" 2>&1 | Out-Null } }
function Wait-Users { while (Get-Process User -ErrorAction SilentlyContinue | Where-Object { $_.Id -ne $script:urPid }) { Start-Sleep -Milliseconds 200 } }
function Wait-Text($file, $text) {
    for ($k = 0; $k -lt 600; $k++) {
        if (Get-Content $file -ErrorAction SilentlyContinue | Select-String -SimpleMatch $text) { return }
        Start-Sleep -Milliseconds 100
    }
}

Write-Host "Pokrecem LB (N = $N) i $N Worker-a..."
Start-Logged "LoadBalancer.exe" "$N -stop `"$stop`"" "$out\umdh_lb_ispis.txt"
Start-Sleep -Milliseconds 800
for ($i = 0; $i -lt $N; $i++) { Start-Logged "Worker.exe" "$i" "$out\umdh_wr${i}_ispis.txt" }
Start-Sleep -Seconds 2
Start-Logged "User.exe" "stress 0 2500 5 -pauza `"$pause`"" "$out\umdh_ur_ispis.txt"
Wait-Text "$out\umdh_ur_ispis.txt" "${pause}1"

$lbPid = Find-Pid "LoadBalancer.exe" "LoadBalancer"
$wrPid = Find-Pid "Worker.exe" "Worker\.exe`"?\s+0\s*$"
$script:urPid = Find-Pid "User.exe" "pauza"
Write-Host "PID: LB $lbPid, Worker 0 $wrPid, User $urPid"

Write-Host "Snimak 1 (posle pokretanja)..."
$h1 = @{ lb = Handles $lbPid; wr = Handles $wrPid; ur = Handles $urPid }
Snap $lbPid "umdh_lb_1.txt"; Snap $wrPid "umdh_wr_1.txt"; Snap $urPid "umdh_ur_1.txt"

Write-Host "Krug 1: 4 x 2.500 brojila x 5 ocitavanja..."
New-Item -ItemType File "${pause}1" | Out-Null
for ($u = 1; $u -lt 4; $u++) { Start-Logged "User.exe" "stress $($u * 2500) 2500 5" "$out\umdh_ur${u}_k1.txt" }
Wait-Text "$out\umdh_ur_ispis.txt" "${pause}2"
Wait-Users
Start-Sleep -Seconds 1

Write-Host "Snimak 2 (posle kruga 1)..."
$h2 = @{ lb = Handles $lbPid; wr = Handles $wrPid; ur = Handles $urPid }
Snap $lbPid "umdh_lb_2.txt"; Snap $wrPid "umdh_wr_2.txt"; Snap $urPid "umdh_ur_2.txt"
New-Item -ItemType File "${pause}2" | Out-Null
$script:urPid = 0
Start-Sleep -Seconds 1

Write-Host "Krug 2: isti upisi jos jednom..."
for ($u = 0; $u -lt 4; $u++) { Start-Logged "User.exe" "stress $($u * 2500) 2500 5" "$out\umdh_ur${u}_k2.txt" }
Start-Sleep -Seconds 1
Wait-Users
Start-Sleep -Seconds 1

Write-Host "Snimak 3 (posle kruga 2)..."
$h3 = @{ lb = Handles $lbPid; wr = Handles $wrPid }
Snap $lbPid "umdh_lb_3.txt"; Snap $wrPid "umdh_wr_3.txt"

Write-Host "Gasim sistem..."
New-Item -ItemType File $stop | Out-Null
for ($k = 0; $k -lt 150 -and (Get-Process LoadBalancer, Worker -ErrorAction SilentlyContinue); $k++) { Start-Sleep -Milliseconds 100 }
if ($useUmdh) { foreach ($p in $programs) { & "$dbg\gflags.exe" /i $p -ust | Out-Null } }

Write-Host "Poredim snimke..."
function Compare-Snaps($a, $b, $file) {
    if (-not $useUmdh) { return "(UMDH nije instaliran)" }
    & "$dbg\umdh.exe" "$out\$a" "$out\$b" -f:"$out\$file" 2>&1 | Out-Null
    $t = Get-Content "$out\$file" -ErrorAction SilentlyContinue | Select-String "Total (increase|decrease)" | Select-Object -Last 1
    if ($t) { $t.Line.Trim() } else { "(nema razlike u alokacijama)" }
}
$lines = @()
$lines += "UMDH ($Cfg), N = $N" + $(if ($useUmdh) { "" } else { " - UMDH NIJE INSTALIRAN, mereni su samo handle-ovi" })
$lines += ""
$lines += "LoadBalancer  1 -> 2 (prvi krug):  " + (Compare-Snaps "umdh_lb_1.txt" "umdh_lb_2.txt" "umdh_lb_razlika_1_2.txt")
$lines += "LoadBalancer  2 -> 3 (drugi krug): " + (Compare-Snaps "umdh_lb_2.txt" "umdh_lb_3.txt" "umdh_lb_razlika_2_3.txt")
$lines += "Worker 0      1 -> 2 (prvi krug):  " + (Compare-Snaps "umdh_wr_1.txt" "umdh_wr_2.txt" "umdh_wr_razlika_1_2.txt")
$lines += "Worker 0      2 -> 3 (drugi krug): " + (Compare-Snaps "umdh_wr_2.txt" "umdh_wr_3.txt" "umdh_wr_razlika_2_3.txt")
$lines += "User          1 -> 2 (posao):      " + (Compare-Snaps "umdh_ur_1.txt" "umdh_ur_2.txt" "umdh_ur_razlika_1_2.txt")
$lines += ""
$lines += "Handle-ovi       posle pokretanja   posle kruga 1   posle kruga 2"
$lines += "LoadBalancer     {0,-18} {1,-15} {2}" -f $h1.lb, $h2.lb, $h3.lb
$lines += "Worker 0         {0,-18} {1,-15} {2}" -f $h1.wr, $h2.wr, $h3.wr
$lines += "User             {0,-18} {1,-15} -" -f $h1.ur, $h2.ur
$lines += ""
$lines += "Sistem ugasen uredno: " + $(if (Get-Content "$out\umdh_lb_ispis.txt" | Select-String -SimpleMatch "[LB] Ugasen.") { "da" } else { "NE" })

$lines | Set-Content "$out\umdh_rezultat.txt"
$lines | ForEach-Object { Write-Host $_ }
