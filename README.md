<p align="center"><img src="assets/icon-256.png" width="128" alt="Terraria Custom Launcher"></p>

# Terraria Custom Launcher

Launcher y gestor de servidores para **tModLoader** (Windows, WinUI 3, C++/WinRT).

- Servidor dedicado con un clic: lobby de Steam (sin abrir puertos) o IP directa, respaldos automáticos, autoguardado, comandos (guardar, jugadores, decir, expulsar, banear, día/noche).
- **Modpacks `.tmpack`** al estilo Modrinth: exporta tus mods activados (los del Workshop van como referencia, el resto incluido), importa con doble clic en una **instancia separada** que no toca tus mods ni mundos normales, y hostéala o juégala.
- Descarga de mods del Workshop con SteamCMD (inicio de sesión anónimo).

## Compilar
Requisitos: Visual Studio 18 (o 2022 + carga "Windows Store") con C++, Windows SDK 10.0.26100, paquetes NuGet de Windows App SDK 1.8 en la caché global.

```bash
cd WinUI
./build.sh            # compila (prioridad baja)
./build.sh all        # compila y corre las pruebas integradas (--selftest)
```

## Estructura
- `WinUI/` — la app (lógica en `Core`, `Pack`, `Instances`, `SteamCmd`…; interfaz en `ServerPage.h`, `ModpacksPage.h`, `App.cpp`).
- `TerrariaServerManager.cpp` — versión de consola original.
- `docs/` — diseños y planes.

Terraria y tModLoader son de sus respectivos autores; este proyecto no incluye ni distribuye sus archivos.
