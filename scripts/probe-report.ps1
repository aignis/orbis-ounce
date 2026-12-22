# Convert the hardware probe's probe.txt (sdmc:/probe.txt, copied to the PC) into
# PROBE_SUMMARY.md with a verdict per block.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts/probe-report.ps1 `
#       -Probe D:\probe.txt [-Out PROBE_SUMMARY.md] [-Run N]
#
# probe.txt has one "[run N] ..." header per launch (append mode). By default the LAST run
# is reported; -Run picks another. Blocks are "[name]" + "clave=valor" lines closed by
# "bloque=<name> estado=OK|ERROR|TIMEOUT ...". A block with no closing line means the
# console stopped inside it (the heavy block marks its risky steps first, so a reboot
# is reported as a datum: "JIT no permitido" when it stops at the JIT marker).
#
# Memory/core thresholds (Digital Foundry figures, NOT official; they are reported as a
# hint, never as a hard fact):
#   ~9 GB and 6 cores  -> maximum Switch 2 "application" process
#   ~3-4 GB            -> Switch 1 compatibility process (suspect)
#   ~442-512 MB        -> applet mode (kaiHEN should avoid it)
param(
    [Parameter(Mandatory = $true)][string]$Probe,
    [string]$Out = 'PROBE_SUMMARY.md',
    [int]$Run = 0
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Probe)) { throw "no existe $Probe" }
$lines = [System.IO.File]::ReadAllLines((Resolve-Path $Probe).Path)

$blockNames = 'entorno', 'memoria', 'cpu_hilos', 'vulkan', 'features', 'limites', 'formatos',
              'presentacion', 'hid', 'audio', 'es', 'red', 'tiempo', 'pesado'

# ---- split into runs
$runs = @{}; $cur = 0
foreach ($l in $lines) {
    if ($l -match '^\[run (\d+)\]') { $cur = [int]$Matches[1]; $runs[$cur] = New-Object System.Collections.Generic.List[string] }
    if ($cur -gt 0) { $runs[$cur].Add($l) }
}
if ($runs.Count -eq 0) { throw 'probe.txt no contiene ninguna cabecera [run N]' }
if ($Run -eq 0) { $Run = ($runs.Keys | Measure-Object -Maximum).Maximum }
if (-not $runs.ContainsKey($Run)) { throw "no existe el run $Run (hay: $($runs.Keys -join ', '))" }
$runLines = $runs[$Run]

# ---- parse blocks
$blocks = [ordered]@{}
$curName = $null
foreach ($l in $runLines) {
    if ($l -match '^\[(fin run \d+|run \d+.*)\]') { if ($l -match '^\[fin') { $curName = $null }; continue }
    if ($l -match '^\[([a-z_]+)\]\s*$') {
        $curName = $Matches[1]
        $blocks[$curName] = [pscustomobject]@{ Kv = New-Object System.Collections.Generic.List[object]; Estado = $null; Detalle = ''; Ms = ''; Markers = New-Object System.Collections.Generic.List[string] }
        continue
    }
    if (-not $curName) { continue }
    $b = $blocks[$curName]
    if ($l -match '^bloque=(\S+) estado=(OK|ERROR|TIMEOUT)(?: ms=(\d+))?(?: detalle=(.*))?$' -and $Matches[1] -eq $curName) {
        $b.Estado = $Matches[2]; $b.Ms = $Matches[3]; $b.Detalle = $Matches[4]; continue
    }
    if ($l -match '^bloque=(.+)$') { $b.Markers.Add($Matches[1]); continue }
    if ($l -match '^([A-Za-z0-9_]+)=(.*)$') { $b.Kv.Add([pscustomobject]@{ K = $Matches[1]; V = $Matches[2] }) }
}

function Get-V($block, $key) {
    if (-not $blocks.Contains($block)) { return $null }
    $e = $blocks[$block].Kv | Where-Object { $_.K -eq $key } | Select-Object -First 1
    if ($e) { return $e.V } else { return $null }
}
function Get-All($block, $key) {
    if (-not $blocks.Contains($block)) { return @() }
    return @($blocks[$block].Kv | Where-Object { $_.K -eq $key } | ForEach-Object { $_.V })
}
function Get-Num($block, $key) {
    $v = Get-V $block $key
    if ($v -match '^(\d+)') { return [uint64]$Matches[1] }
    return $null
}

$rows = New-Object System.Collections.Generic.List[object]
function Add-Verdict($block, $item, $verdict, $why) {
    $rows.Add([pscustomobject]@{ Block = $block; Item = $item; Verdict = $verdict; Why = $why })
}

# ---- 1 entorno
$fw = Get-V 'entorno' 'firmware'
if ($fw) { Add-Verdict 'entorno' 'firmware' $(if ($fw -eq '23.0.1') { 'OK' } else { 'AVISO' }) "$fw (kaiHEN solo soporta 23.0.1)" }
else { Add-Verdict 'entorno' 'firmware' 'NO' 'no se pudo leer (setsys)' }
$hs = Get-V 'entorno' 'hen_get_status'
$proto = Get-V 'entorno' 'hen_protocol_version'
Add-Verdict 'entorno' 'kaiHEN' $(if ($hs -match 'ok') { 'SI' } else { 'NO' }) "hen_get_status=$hs protocolo=$proto (cabecera $(Get-V 'entorno' 'hen_header_protocol_version'))"
$at = Get-V 'entorno' 'applet_type'
Add-Verdict 'entorno' 'tipo de proceso' $(if ($at -match '^application') { 'OK' } else { 'MAL' }) "applet_type=$at is_application=$(Get-V 'entorno' 'is_application')"

# ---- 2 memoria + 3 cpu: thresholds
$memTotal = Get-Num 'memoria' 'svc_total_memory'
$memNonSys = Get-Num 'memoria' 'svc_total_non_system_memory'
$loaderHeap = Get-Num 'memoria' 'loader_heap_override_bytes'
$cores = Get-Num 'cpu_hilos' 'svc_core_count'
$gb = if ($memTotal) { [math]::Round($memTotal / 1GB, 2) } else { $null }
$class = 'sin datos'
if ($memTotal) {
    if ($memTotal -ge 8.0GB -and $cores -ge 6) { $class = 'proceso application de Switch 2 (maximo: ~9 GB y 6 nucleos)' }
    elseif ($memTotal -ge 8.0GB) { $class = 'memoria de application Switch 2 pero nucleos < 6' }
    elseif ($memTotal -ge 2.5GB -and $memTotal -le 4.7GB) { $class = 'SOSPECHOSO: proceso de compatibilidad Switch 1 (~3-4 GB)' }
    elseif ($memTotal -ge 400MB -and $memTotal -le 600MB) { $class = 'MAL: modo applet (~442-512 MB); kaiHEN deberia evitarlo' }
    else { $class = 'fuera de los umbrales conocidos' }
}
Add-Verdict 'memoria' 'svcGetInfo TotalMemorySize' $(if ($class -like 'proceso application*') { 'OK' } elseif ($class -like 'MAL*' -or $class -like 'SOSPECHOSO*') { 'MAL' } else { 'AVISO' }) "$gb GB; $class"
Add-Verdict 'memoria' 'loader (heap override)' 'INFO' "loader_heap_override_bytes=$loaderHeap; svcGetInfo no-system=$memNonSys"
Add-Verdict 'cpu_hilos' 'nucleos' $(if ($cores -ge 6) { 'OK' } else { 'AVISO' }) "svcGetInfo CoreMask=$(Get-V 'cpu_hilos' 'svc_core_mask') -> $cores; observados en ejecucion=$(Get-V 'cpu_hilos' 'cores_observed_mask'); el loader no expone nucleos (solo heap)"
$thr = Get-V 'cpu_hilos' 'threads_max_ok_de_8'
Add-Verdict 'cpu_hilos' 'hilos creados de 8' $(if ($thr -eq '8') { 'OK' } else { 'AVISO' }) "max=$thr; mutex/condvar=$(Get-V 'cpu_hilos' 'mutex_condvar'); MHz estimados=$(Get-V 'cpu_hilos' 'cpu_mhz_estimado')"
$big = Get-Num 'pesado' 'malloc_max_individual_mb'
$tot = Get-Num 'pesado' 'malloc_total_en_trozos_64MB_mb'
if ($big -ne $null) { Add-Verdict 'pesado' 'malloc grande' $(if ($big -ge 2048) { 'OK' } else { 'AVISO' }) "max individual=$big MB; total en trozos 64 MB=$tot MB; limite por asignacion=$(Get-V 'pesado' 'limite_por_asignacion') (el juego necesita >= 2,25 GB de direct memory)" }

# ---- 4-7 vulkan
$api = Get-V 'vulkan' 'apiVersion'
Add-Verdict 'vulkan' 'API' $(if ($api -match '^1\.[3-9]') { 'OK' } else { 'AVISO' }) "apiVersion=$api dispositivo=$(Get-V 'vulkan' 'deviceName') driver=$(Get-V 'vulkan' 'driverName')"
foreach ($f in 'dynamicRendering', 'timelineSemaphore', 'descriptorIndexing', 'bufferDeviceAddress', 'synchronization2', 'shaderInt64', 'multiDrawIndirect', 'independentBlend', 'fragmentStoresAndAtomics', 'textureCompressionBC') {
    $v = Get-V 'features' $f
    if ($v) { Add-Verdict 'features' $f $(if ($v -eq 'SI') { 'SI' } else { 'NO' }) '' }
}
$bc = Get-V 'formatos' 'bcn_muestreable'
if ($bc) { Add-Verdict 'formatos' 'BCn muestreable' $(if ($bc -like 'SI*') { 'SI' } else { 'NO' }) $(if ($bc -like 'SI*') { 'no hace falta transcodificar' } else { 'HAY QUE TRANSCODIFICAR BC1-BC7' }) }
foreach ($m in 'msaa_color', 'msaa_depth') { $v = Get-V 'formatos' $m; if ($v) { Add-Verdict 'formatos' $m 'INFO' $v } }

# ---- 8 presentacion
$hz = Get-V 'presentacion' 'flips_medidos'
if ($hz) { Add-Verdict 'presentacion' 'swapchain / refresco' 'INFO' "$hz; resolucion superficie=$(Get-V 'presentacion' 'surface_extent'); vsync=$(Get-V 'presentacion' 'flip_espera_vsync')" }

# ---- 9-13
$pads = Get-V 'hid' 'npads_conectados'
if ($pads -ne $null) { Add-Verdict 'hid' 'mandos' 'INFO' "conectados=$pads rumble=$(Get-V 'hid' 'rumble_init') gyro=$(Get-V 'hid' 'gyro_start')" }
$ao = Get-V 'audio' 'audout_init'
if ($ao) { Add-Verdict 'audio' 'audout' $(if ($ao -match 'ok') { 'SI' } else { 'NO' }) "$(Get-V 'audio' 'audout_sample_rate') Hz, $(Get-V 'audio' 'audout_channels') canales, fmt $(Get-V 'audio' 'audout_pcm_format')" }
$sr = Get-V 'es' 'seq_read'
if ($sr) { Add-Verdict 'es' 'lectura secuencial' 'INFO' "$sr; RefShaderCache 227 MB ~ $(Get-V 'es' 'seq_read_227MB_estimado_s') s; aleatoria: $(Get-V 'es' 'random_read_64k')" }
else { Add-Verdict 'es' 'lectura secuencial' 'AVISO' 'sin lectura del bigfile (ruta en probe.ini)' }
$g4 = Get-V 'es' 'archivo_mayor_4GB'
if ($g4) { Add-Verdict 'es' 'fichero > 4 GB (exFAT)' $(if ($g4 -like 'SI*') { 'SI' } elseif ($g4 -like 'NO_PROBADO*') { 'NO_PROBADO' } else { 'NO' }) $g4 }
$nx = Get-V 'red' 'nxlink_connect'
if ($nx) { Add-Verdict 'red' 'sockets / nxlink' 'INFO' "tcp=$(Get-V 'red' 'tcp_socket') udp=$(Get-V 'red' 'udp_socket'); nxlink: $nx" }
$tr = Get-V 'tiempo' 'tick_resolucion_ns'
if ($tr) { Add-Verdict 'tiempo' 'reloj' 'INFO' "tick $(Get-V 'tiempo' 'tick_freq_hz') Hz, resolucion $tr ns" }

# ---- 14 JIT (and reboot detection)
$jit = Get-V 'pesado' 'jit_ejecucion'
$pes = if ($blocks.Contains('pesado')) { $blocks['pesado'] } else { $null }
if ($jit) { Add-Verdict 'pesado' 'JIT (recompilador GCN)' $(if ($jit -like 'PASS*') { 'SI' } else { 'NO' }) "$jit; jitCreate=$(Get-V 'pesado' 'jit_create'); W^X: $(Get-V 'pesado' 'jit_rw_distinto_de_rx')" }
elseif ($pes -and $pes.Markers.Count -gt 0 -and $pes.Markers[$pes.Markers.Count - 1] -like 'JIT estado=iniciando*') {
    Add-Verdict 'pesado' 'JIT (recompilador GCN)' 'NO' 'la consola dejo de escribir en el marcador del JIT (reinicio o cuelgue): JIT no permitido'
} elseif (-not $pes) { Add-Verdict 'pesado' 'JIT (recompilador GCN)' 'NO_PROBADO' 'el bloque 14 no aparece en el log' }
else { Add-Verdict 'pesado' 'JIT (recompilador GCN)' 'NO_PROBADO' 'sin resultado de JIT' }

# ---- block status table
$statusRows = New-Object System.Collections.Generic.List[string]
$i = 0
foreach ($n in $blockNames) {
    $i++
    if (-not $blocks.Contains($n)) { $statusRows.Add("| $i | $n | NO_EJECUTADO | el log termina antes (reinicio o salida) |"); continue }
    $b = $blocks[$n]
    if ($b.Estado) { $statusRows.Add("| $i | $n | $($b.Estado) | $($b.Detalle) ($($b.Ms) ms) |") }
    else {
        $last = if ($b.Markers.Count) { $b.Markers[$b.Markers.Count - 1] } else { '' }
        $statusRows.Add("| $i | $n | SIN_CIERRE | la consola dejo de escribir en este bloque; ultimo marcador: $last |")
    }
}

$hdr = $runLines | Where-Object { $_ -match '^\[run ' } | Select-Object -First 1
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('# PROBE_SUMMARY')
[void]$sb.AppendLine('')
[void]$sb.AppendLine("Generado por scripts/probe-report.ps1 desde ``$Probe`` (run $Run de $($runs.Count)). Cabecera: ``$hdr``")
[void]$sb.AppendLine('')
[void]$sb.AppendLine("Clase de proceso segun memoria y nucleos: **$class**")
[void]$sb.AppendLine('(umbrales de Digital Foundry, no oficiales: ~9 GB y 6 nucleos = application de Switch 2; ~3-4 GB = compatibilidad Switch 1; ~442-512 MB = applet)')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('## Estado de los 14 bloques')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('| # | bloque | estado | detalle |')
[void]$sb.AppendLine('|---|---|---|---|')
foreach ($r in $statusRows) { [void]$sb.AppendLine($r) }
[void]$sb.AppendLine('')
[void]$sb.AppendLine('## Veredictos')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('| bloque | punto | veredicto | detalle |')
[void]$sb.AppendLine('|---|---|---|---|')
foreach ($r in $rows) { [void]$sb.AppendLine("| $($r.Block) | $($r.Item) | **$($r.Verdict)** | $($r.Why) |") }
[void]$sb.AppendLine('')
$exts = Get-All 'vulkan' 'ext'
if ($exts.Count) {
    [void]$sb.AppendLine('## Extensiones clave de dispositivo')
    [void]$sb.AppendLine('')
    foreach ($e in $exts) { [void]$sb.AppendLine("- $e") }
    [void]$sb.AppendLine('')
}
Set-Content -Path $Out -Value $sb.ToString() -Encoding UTF8
Write-Host "escrito $Out (run $Run): $($rows.Count) veredictos, $($statusRows.Count) bloques"
