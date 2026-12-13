# Modpacks con instancias + servidores fáciles — Diseño

## Intención
Compartir un set exacto de mods de tModLoader como en Modrinth (`.mrpack`): un archivo pequeño que el amigo abre y la app arma todo. Cada modpack vive en una **instancia separada** (no toca los mods, mundos ni personajes normales). Desde la misma app se puede **hostear** esa instancia para jugar con amigos **sin abrir puertos**, y la app nunca debe ser el cuello de botella: el rendimiento lo ponen el PC y el internet.

## Metas
- Exportar los mods activados actuales a un `.tmpack` (pocos MB + mods que no están en el Workshop).
- Importar un `.tmpack` (botón o doble clic) → instancia lista para jugar.
- Por instancia: Jugar, Hostear (mundo existente o nuevo), Exportar, Abrir carpeta, Copiar personaje desde el juego normal.
- Hostear por lobby de Steam por defecto (sin puertos); IP directa con UPnP como opción.
- Mantener todo lo que ya hace la página Servidor (perfil "Mi tModLoader").

## No-metas
- Fijar versiones exactas de mods del Workshop (Steam solo sirve la última; se detecta y avisa).
- Repositorio público de packs, actualización automática de packs por URL.
- Jugadores sin Steam en modo Steam.

## Anti-metas (sería un fracaso aunque "funcione")
- Que el tráfico del juego pase por la app.
- Que usar una instancia cambie `Mods/`, `Worlds/`, `Players/` o `enabled.json` del tModLoader normal.
- Meter dentro del pack mods que se pueden bajar del Workshop.
- Que la interfaz se congele durante descargas, hashes o arranque del servidor.

## Restricciones y hechos verificados
- tModLoader 2026.10.3.1, Steam app 1281930. App WinUI 3 C++/WinRT existente (`WinUI/`), compilada con MSBuild de VS 18 (v145), Windows App SDK 1.8 autocontenido.
- Descarga sin Steam: `steamcmd +login anonymous +workshop_download_item 1281930 <id>` (usado por el script oficial `DedicatedServerUtils/manage-tModLoaderServer.sh`).
- Modpack nativo de tML: `Mods/enabled.json`, `Mods/install.txt` (IDs Workshop), `Mods/tmlversion.txt`, `ModConfigs/`.
- Argumentos tML: `-tmlsavedirectory <dir>` (instancia), `-steamworkshopfolder <dir|none>`, `-steam -lobby friends|private`, `-nosteam`, `-world`, `-autocreate 1|2|3`, `-worldname`, `-difficulty`, `-port`, `-players`, `-pass`.
- El servidor tML en Windows no lee comandos por tubería: se teclean en su consola (ya resuelto en `Core.cpp`).
- Si un mod falla al cargar, tML reescribe `enabled.json` (ya protegido; aplicar también por instancia).
- **Por verificar en pruebas:** que `-steamworkshopfolder none` haga ignorar las suscripciones; dónde escribe logs con `-tmlsavedirectory`; que el cliente arranque con `dotnet tModLoader.dll` (sin pasar por Steam) estando Steam abierto.

## Enfoques considerados
**Destino de la instalación:** (a) instancia separada con `-tmlsavedirectory` — *elegido por el usuario*: aislado, como Modrinth; personajes/mundos aparte. (b) instalar en el tModLoader normal: más simple pero pisa la configuración actual.
**Conexión sin puertos:** (a) lobby de Steam (NAT traversal + relay de Valve) — *elegido, por defecto*. (b) IP directa con UPnP — *opción secundaria*. (c) Tailscale/ZeroTier/playit — descartado: software y cuentas extra.
**Obtener mods:** (a) referencias al Workshop + SteamCMD, incrustar solo los que no están en el Workshop — *elegido*. (b) incrustar todo (~1 GB, como el zip anterior). (c) API de Steamworks para suscribir — descartado: frágil y depende del cliente.

## Formato `.tmpack` (zip)
```
pack.json
Mods/enabled.json        (nativo tML)
Mods/install.txt         (IDs del Workshop, nativo tML)
Mods/tmlversion.txt      (nativo tML)
Mods/<Nombre>.tmod       (solo mods incrustados)
ModConfigs/...           (configs)
```
`pack.json`:
```json
{
  "format": 1,
  "name": "Calamity con amigos",
  "version": "1",
  "tmlVersion": "2026.10.3.1",
  "createdAt": "2026-12-13T02:10:00",
  "mods": [
    {"name": "CalamityMod", "version": "2.2.4", "source": "workshop", "workshopId": "2824688072", "sha256": "…", "size": 120300000},
    {"name": "SkippysWaves", "version": "1.0.5", "source": "embedded", "sha256": "…", "size": 98900000}
  ]
}
```
Al estar en formato de modpack de tML, también sirve copiado a mano en `Mods/ModPacks/`.

## Comportamiento
**Exportar:** lee `enabled.json`; para cada mod elige el archivo que tML cargaría (local `Mods/*.tmod` y carpetas del Workshop; en el Workshop la subcarpeta de versión de tML más alta ≤ la instalada; entre candidatos, la versión de mod más alta), leyendo nombre/versión de la cabecera `.tmod`. Origen Workshop → referencia; local → incrustado. Calcula SHA-256. Pide nombre del pack y dónde guardar.
**Importar:** valida `pack.json`; crea `Instancias/<nombre>/` con `Mods/ ModConfigs/ Players/ Worlds/`; baja SteamCMD si falta (`Documents\TerrariaServerManager\steamcmd`); descarga los IDs en lotes, reintenta fallidos hasta 3 veces; copia el `.tmod` adecuado a `Mods/` de la instancia; compara hash y lista los que cambiaron de versión; copia incrustados, `enabled.json` y `ModConfigs`. Si la versión de tML del pack difiere de la instalada, avisa. Si ya existe una instancia con ese nombre, pregunta reemplazar/actualizar.
**Jugar:** cliente tML con `-tmlsavedirectory <instancia> -steamworkshopfolder none`.
**Hostear:** servidor con lo mismo + mundo de la instancia o nuevo (`-autocreate`, nombre, tamaño, dificultad), modo de conexión de la configuración, prioridad del proceso configurable (Normal / Por encima de lo normal, por defecto la segunda). Protección de `enabled.json` de la instancia.
**Copiar personaje:** lista `Players/*.plr` del juego normal y copia `.plr` + `.tplr` a la instancia.
**Doble clic:** registro de `.tmpack` en `HKCU\Software\Classes` al abrir la app; si la app ya está abierta, el archivo se pasa a esa ventana (mutex con nombre + `WM_COPYDATA`).

## Interfaz
`NavigationView` con dos páginas:
- **Servidor** (la actual) + selector de perfil: "Mi tModLoader" o una instancia.
- **Modpacks**: tarjetas de instancias (nombre, nº de mods, versión de tML, tamaño) con botones Jugar / Hostear / Exportar / Copiar personaje / Carpeta / Borrar (con confirmación); arriba "Importar .tmpack" y "Crear desde mis mods". Progreso en `InfoBar` + `ProgressBar` con detalle por mod.

## Rendimiento
Tráfico directo jugador↔servidor (o por Steam); la app no hace de intermediario. Descargas, hashes, zip y espera de procesos en hilos de fondo. Vigilancia del log del servidor: lectura incremental 1/s (solo bytes nuevos).

## Decididas por el implementador (revisar)
- Zip con `tar.exe` de Windows (bsdtar, `-a` para zip) en vez de agregar una librería.
- JSON con `Windows.Data.Json`; SHA-256 con BCrypt; descargas con `URLDownloadToFileW`.
- Instancias en `Documents\TerrariaServerManager\Instancias\`.
- Mods "solo cliente" (Lights, LootBeams) se incluyen en el pack igual; el servidor los ignora solo.
- Al crear una instancia se copian `config.json` e `input profiles.json` del juego normal, para que tenga tu resolución, idioma y controles.
- Si un mod no se puede bajar tras 3 intentos, la instancia queda marcada "incompleta" con botón **Reparar** (reintenta solo lo que falta).

## Pruebas
Nunca con mundos/personajes reales: instancias y mundos de prueba con nombre propio, elegidos por nombre. Avisar antes de abrir ventanas (el usuario juega en pantalla completa). Verificar: export→import ida y vuelta con hashes iguales, descarga SteamCMD real de 1–2 mods, arranque de servidor de instancia con `-steamworkshopfolder none` cargando solo los mods del pack, y que `enabled.json`/`Mods` normales no cambian.
