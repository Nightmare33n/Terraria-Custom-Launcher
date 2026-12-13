# Compila con prioridad baja para no molestar a otros programas (juegos).
$msbuild = 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe'
$p = Start-Process -FilePath $msbuild -ArgumentList 'TerrariaServerManagerUI.vcxproj','-p:Configuration=Release','-p:Platform=x64','-nologo','-v:minimal' -NoNewWindow -PassThru -RedirectStandardOutput 'build.log' -WorkingDirectory $PSScriptRoot
$null = $p.Handle  # sin esto ExitCode queda vacio
try { $p.PriorityClass = 'BelowNormal' } catch {}
$p.WaitForExit()
exit $p.ExitCode
