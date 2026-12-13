# Modpacks con instancias + servidores fáciles — Implementation Plan

> Reconstruido el 2026-12-13 tras un borrado accidental de la carpeta del proyecto (ver ledger). Contenido igual al plan original.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Exportar/importar modpacks `.tmpack` a instancias aisladas de tModLoader, jugarlas y hostearlas sin abrir puertos, desde la app WinUI existente.

**Architecture:** Lógica nueva en módulos C++ sin interfaz (`Tmod`, `ModResolver`, `Pack`, `Zip`, `SteamCmd`, `Instances`) probados con un modo `--selftest` del mismo exe. `Core` (servidor) gana opciones de instancia. La interfaz pasa a `NavigationView` con páginas Servidor y Modpacks.

**Tech Stack:** C++20, C++/WinRT, WinUI 3 (Windows App SDK 1.8 autocontenido), MSBuild VS 18 toolset v145, `Windows.Data.Json`, BCrypt, `tar.exe` de Windows, SteamCMD.

**Spec:** `docs/2026-12-13-modpacks-instancias-design.md`

## Global Constraints
- Raíz del proyecto: `%USERPROFILE%\Documents\TerrariaServerManager\`; código en `WinUI\`; app desplegada en `App\`.
- Compilar: `WinUI\build.sh [filtro]` (MSBuild VS 18, prioridad baja) → `WinUI\bin\GestorServidorTerraria.exe`.
- Pruebas: `WinUI\bin\GestorServidorTerraria.exe --selftest <filtro|-excluir> <salida.txt>`; código de salida 0 = todo pasa; cada fallo escribe una línea `FAIL <test>: <detalle>`.
- tML: `C:\Program Files (x86)\Steam\steamapps\common\tModLoader`, versión 2026.10.3.1, app 1281930. Workshop: `C:\Program Files (x86)\Steam\steamapps\workshop\content\1281930`.
- Instancias: `Documents\TerrariaServerManager\Instancias\<nombre>\` con `Mods\ ModConfigs\ Players\ Worlds\`. SteamCMD: `Documents\TerrariaServerManager\steamcmd\`.
- Nunca escribir en `Documents\My Games\Terraria\tModLoader\{Mods,Worlds,Players,ModConfigs}` salvo lo que ya hace la página Servidor con el perfil "Mi tModLoader".
- Pruebas solo con instancias/mundos de prueba de nombre `ZZPrueba*`; avisar al usuario antes de abrir ventanas visibles.
- **Ningún test puede ejecutar una operación destructiva (borrar, reemplazar) sobre una ruta que no sea temporal o de prueba, aunque espere que la protección la rechace.** Las protecciones se prueban con funciones de comprobación puras (p. ej. `isInstanceFolder`).
- Sin git en este proyecto: no hay pasos de commit; cada tarea termina con compilación + `--selftest` verde.
- Textos de interfaz en español.

## Review Focus
1. Nombre de pack con espacios, tildes o `\/:*?"<>|` → carpeta de instancia válida y nombre mostrado intacto (test en Task 5).
2. Importar un pack cuya instancia ya existe → preguntar; "Actualizar" reemplaza Mods/ModConfigs pero conserva Players/Worlds (test en Task 5).
3. Sin internet / SteamCMD falla / un ID no existe → instancia marcada incompleta, botón Reparar, interfaz sin congelarse (test en Task 4 y Task 5).
4. Pack con `tmlVersion` distinta a la instalada → aviso, la importación sigue (test en Task 5).
5. Importar, jugar u hostear una instancia no cambia `Mods\enabled.json` ni `Mods\` del juego normal (test en Task 5 y verificación en Task 6).

---

### Task 1: Modo `--selftest`, lector de cabecera `.tmod` y SHA-256
- Files: `Tmod.h/.cpp`, `SelfTest.h/.cpp`; `App.cpp` (`--selftest`).
- Produces: `TmodInfo {name, version, tmlVersion}`, `readTmodHeader(path)`, `sha256File(path)`, `runSelfTests(filter, out)`, macros `TEST`/`CHECK`.
- Tests: `tmod_header_workshop` (CalamityMod 2.2.4, carpeta 2026.6), `tmod_header_local` (SkippysWaves 1.0.5), `tmod_header_invalid`, `sha256_known` (`abc`).

### Task 2: Resolver qué archivo carga tML por cada mod activado
- Files: `ModResolver.h/.cpp`.
- Produces: `ModSource`, `ResolvedMod`, `resolveMods(...)`, `readEnabledJson`, `installedTmlVersion`, `compareVersions`, `pickWorkshopFile(itemDir, tmlVersion)`.
- Tests (oráculo: líneas `Selected` del client.log): `resolve_count` (39), `resolve_workshop` (CalamityMod 2824688072), `resolve_local_wins` (ParticleLibrary local, WombatQOL Workshop, InfernumModeMusic 2.0.1.8), `resolve_split` (30/9), `resolve_missing`.

### Task 3: Zip y formato `.tmpack`
- Files: `Zip.h/.cpp`, `Pack.h/.cpp`.
- Produces: `zipDirectory`, `unzipTo` (tar.exe), `PackMod`, `PackManifest`, `manifestToJson`, `manifestFromJson`, `Progress`, `exportPack`, `readPack`.
- Tests: `pack_zip_roundtrip`, `pack_json_roundtrip`, `pack_json_invalid`, `pack_export_real` (39 mods, 9 incrustados, install.txt 30 líneas, enabled.json normal sin cambios).

### Task 4: SteamCMD
- Files: `SteamCmd.h/.cpp`.
- Produces: `managerRoot`, `steamCmdDir`, `ensureSteamCmd`, `DownloadResult`, `downloadWorkshopItems`.
- Tests: `steamcmd_download_small` (3312585151 MultiplayerCursors), `steamcmd_bad_id` (id 1 falla en < 3 min).

### Task 5: Instancias
- Files: `Instances.h/.cpp`.
- Produces: `instancesDir`, `safeFolderName`, `Instance`, `listInstances`, `ExistingAction`, `ImportReport`, `importPack` (error `EXISTE`), `repairInstance`, `mainPlayers`, `copyPlayerToInstance`, `deleteInstance`.
- Tests: `import_basic`, `import_exists`, `import_tml_mismatch`, `import_failed_mod`, `import_players`, `import_main_untouched`.

### Task 6: Servidor e instancias en `Core` + cliente
- Files: `Core.h/.cpp`, `Launch.h/.cpp`.
- Produces: `ServerOptions {world, saveDir, createWorld, worldName, worldSize, difficulty}`, `Server::start(cfg, opts)`, `Config::connection` (`steam-friends|steam-private|ip`, migra `lobby_steam`), `Config::highPriority`, `enabledJsonPath(saveDir)`, `clientCommandLine`, `launchClient`.
- Verificación: servidor de instancia con mundo nuevo carga solo los mods de la instancia; perfil normal sigue cargando el Workshop; cliente en instancia (con permiso del usuario).

### Task 7: Interfaz — `NavigationView` y página Servidor con perfiles
- Files: `UiHelpers.h`, `ServerPage.h`, `App.cpp`.
- Selector de perfil, "Mundo nuevo", configuración con Conexión y Prioridad alta.

### Task 8: Interfaz — página Modpacks
- Files: `ModpacksPage.h`.
- Importar/Crear, tarjetas con Jugar/Hostear/Exportar/Personajes/Carpeta/Reparar/Borrar, progreso, diálogos EXISTE y resumen.

### Task 9: Doble clic en `.tmpack` y una sola ventana
- Files: `FileAssoc.h/.cpp`, `App.cpp`.
- Tests: `assoc_registry`, `assoc_args`.

### Task 10: Cierre — verificación completa y despliegue
- Suite completa, limpieza de pruebas, hash de `enabled.json` normal igual al inicial, despliegue a `App\`, informe de lo probado y no probado.
