# pack.ps1
# Impacchetta obs-http-control in uno zip pronto da scompattare in
#   C:\ProgramData\obs-studio\plugins\
#
# Uso (dalla root del repo, dopo cmake --build):
#   powershell -ExecutionPolicy Bypass -File .\pack.ps1
#
# Risultato: dist\obs-http-control.zip
#   -> sullo streamer: scompatta dentro C:\ProgramData\obs-studio\plugins\
#      (la cartella "obs-http-control" e' gia' la radice dello zip)

$ErrorActionPreference = "Stop"

# ---------------------- Percorsi (modifica se serve) ----------------------
$PluginName    = "obs-web-remote"
$DllPath       = "build_x64\RelWithDebInfo\$PluginName.dll"
$LocalePath    = "data\locale\en-US.ini"
$DashboardPath = "data\dashboard.html"
$HelpPath      = "data\help.html"
$DistDir       = "dist"
# --------------------------------------------------------------------------

# Se la cartella di output esiste gia', cancellala e ricreala da zero
if (Test-Path $DistDir) { Remove-Item $DistDir -Recurse -Force }
New-Item -ItemType Directory -Force $DistDir | Out-Null

$Stage = Join-Path $DistDir $PluginName

# Verifica che i file sorgente esistano (meglio fallire qui che spedire uno zip monco)
if (-not (Test-Path $DllPath)) {
    throw "DLL non trovata: $DllPath  -- hai lanciato 'cmake --build' in RelWithDebInfo?"
}
if (-not (Test-Path $LocalePath)) {
    throw "Locale non trovato: $LocalePath"
}
if (-not (Test-Path $DashboardPath)) {
    throw "Dashboard non trovata: $DashboardPath"
}
if (-not (Test-Path $HelpPath)) {
    throw "Help non trovata: $HelpPath"
}

# Ricostruisci la struttura attesa da OBS
$BinDir    = Join-Path $Stage "bin\64bit"
$DataDir   = Join-Path $Stage "data\locale"
New-Item -ItemType Directory -Force $BinDir, $DataDir | Out-Null

Copy-Item $DllPath       (Join-Path $BinDir  "$PluginName.dll")
Copy-Item $LocalePath    (Join-Path $DataDir "en-US.ini")
# le pagine HTML vanno nella radice di data\ (le legge obs_module_file)
Copy-Item $DashboardPath (Join-Path $Stage   "data\dashboard.html")
Copy-Item $HelpPath      (Join-Path $Stage   "data\help.html")

# (Opzionale) includi i simboli di debug se presenti, utili per leggere i crash
$Pdb = "build_x64\RelWithDebInfo\$PluginName.pdb"
if (Test-Path $Pdb) { Copy-Item $Pdb (Join-Path $BinDir "$PluginName.pdb") }

# Crea lo zip con la cartella del plugin come RADICE
$ZipPath = Join-Path $DistDir "$PluginName.zip"
if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
Compress-Archive -Path $Stage -DestinationPath $ZipPath

Write-Host ""
Write-Host "Pacchetto pronto: $ZipPath" -ForegroundColor Green
Write-Host "Contenuto:"
Write-Host "  $PluginName\bin\64bit\$PluginName.dll"
Write-Host "  $PluginName\data\locale\en-US.ini"
Write-Host "  $PluginName\data\dashboard.html"
Write-Host "  $PluginName\data\help.html"
Write-Host ""
Write-Host "Sullo streamer: scompatta lo zip dentro" -ForegroundColor Cyan
Write-Host "  C:\ProgramData\obs-studio\plugins\" -ForegroundColor Cyan
Write-Host "poi riavvia OBS."
