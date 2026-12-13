param([string]$Filter, [string]$Out)
$exe = Join-Path $PSScriptRoot 'bin\GestorServidorTerraria.exe'
$p = Start-Process -FilePath $exe -ArgumentList '--selftest', $Filter, "`"$Out`"" -NoNewWindow -PassThru
$null = $p.Handle  # sin esto ExitCode queda vacio
try { $p.PriorityClass = 'BelowNormal' } catch {}
$p.WaitForExit()
exit $p.ExitCode
