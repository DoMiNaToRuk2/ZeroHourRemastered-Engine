# 0 Hour Remastered: runs the FFmpeg video harness over every .bik below $Root (copies of the game's movies; the
# harness never reads GameData itself), one movie per process at Idle priority. Each result line is appended to
# $OutFile as soon as it exists, so a stopped run still leaves its results. A line with FAIL needs a look.
# $NoDllDir: an empty folder; harness.exe is copied there alone to prove that a missing FFmpeg DLL means "Bink".
param([string]$Root, [string]$Exe, [string]$OutFile, [string]$NoDllDir)
$ErrorActionPreference = 'Stop'
Set-Content -Encoding utf8 -Path $OutFile -Value "# FFmpeg video harness, $(Get-Date -Format s), root $Root"
function Invoke-HarnessLine([string[]]$HarnessArgs, [string]$HarnessExe = $Exe) {
    $out = & $HarnessExe @HarnessArgs 2>&1 | ForEach-Object { "$_" } | Where-Object { $_ -notlike 'failures=*' }
    if ($LASTEXITCODE -ne 0 -and -not ($out -match 'FAIL')) { $out = @($out) + "$($HarnessArgs -join ' '): exit $LASTEXITCODE FAIL" }
    Add-Content -Encoding utf8 -Path $OutFile -Value $out
}
Invoke-HarnessLine @($Root, 'select')
Invoke-HarnessLine @($Root, 'xaudio2')
if ($NoDllDir) {
    New-Item -ItemType Directory -Force $NoDllDir | Out-Null
    Copy-Item -Force $Exe (Join-Path $NoDllDir 'harness.exe')
    Add-Content -Encoding utf8 -Path $OutFile -Value '# no FFmpeg DLLs next to the exe: expect ffmpeg-key=Bink lgpl=0'
    Invoke-HarnessLine @($Root, 'select') (Join-Path $NoDllDir 'harness.exe')
}
$movies = Get-ChildItem -Recurse -Path $Root -Include *.bik | Sort-Object Name -Unique
foreach ($m in $movies) {
    $t = $m.BaseName
    Invoke-HarnessLine @($Root, 'load', $t)
    if ($m.Length -lt 4MB) { Invoke-HarnessLine @($Root, 'loop', $t) }
}
foreach ($t in @('EA_LOGO', 'GC_Background', 'Comp_AirGen_inv_000', 'VS_small', 'MD_China01_0', 'sizzle_review640')) { Invoke-HarnessLine @($Root, 'goto', $t) }
foreach ($t in @('EA_LOGO', 'VS_small', 'MD_China01_0')) { Invoke-HarnessLine @($Root, 'formats', $t) }
# Timing runs at normal priority (a few seconds each): an idle process on a busy PC is starved.
$env:HARNESS_NORMAL_PRIORITY = '1'
foreach ($t in @('EA_LOGO', 'Comp_AirGen_000', 'Comp_AirGen_inv_000', 'VS_small')) { Invoke-HarnessLine @($Root, 'pace', $t) }
Invoke-HarnessLine @($Root, 'stall', 'GC_Background')
Remove-Item Env:HARNESS_NORMAL_PRIORITY
Invoke-HarnessLine @($Root, 'loop', 'MD_GLA04_0')
Invoke-HarnessLine @($Root, 'volume', 'EA_LOGO')
Invoke-HarnessLine @($Root, 'silent', 'EA_LOGO')
$all = Get-Content $OutFile | Where-Object { $_ -notlike '#*' }
"lines $($all.Count), FAIL lines: $(($all | Where-Object { $_ -like '*FAIL*' }).Count)"
