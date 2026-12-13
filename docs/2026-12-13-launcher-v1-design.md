# Terraria Custom Launcher v1 — Diseño

## Intención
Convertir el gestor en "Terraria Custom Launcher": consola del servidor fiel y legible dentro de la app, temas (claro/oscuro/OLED), idiomas (es/en/ja), actualizaciones automáticas desde GitHub, e imágenes reales de mundos y personajes. El repo `Nightmare33n/Terraria-Custom-Launcher` guarda código y releases.

## Lo que pidió el usuario (palabras suyas, resumidas)
- Consola: "que muestre exactamente lo que la real del cmd pero más completa, que resalte cuando alguien entre, que se vea más como consola sin afectar al diseño Win".
- "Lo de siempre": temas light/dark/OLED, idiomas en/es/jp.
- Sistema de actualizaciones con releases en el mismo repo.
- Imágenes icónicas de personajes y mundos (opción 1: gráficos reales de su instalación de Terraria).

## Consola espejo
- La ventana real del servidor sigue existiendo (tML solo acepta comandos por su consola). Un proceso ayudante (`--espejo <pid>`) se engancha a esa consola (AttachConsole), agranda su búfer y lee el texto con `ReadConsoleOutputCharacterW`; manda las líneas nuevas a la app por tubería. Lo que se ve en la app es exactamente lo que muestra la ventana real, incluidas respuestas a comandos (`playing`, `help`...).
- Panel "Consola": fondo negro, Cascadia Mono, línea de comando abajo con prompt `>`. Colores: entra (verde + aviso "X entró"), sale (ámbar), chat (cian), errores/advertencias (rojo/amarillo), "Server started" (verde). Mensajes de la app en gris con `[app]`.
- Contador "Jugadores conectados" a partir de entradas/salidas.
- Sin costo apreciable: lee solo líneas nuevas cada 300 ms; la app no toca el tráfico del juego.

## Ajustes
Página "Ajustes" (engranaje del NavigationView):
- Tema: Sistema / Claro / Oscuro / OLED (OLED = oscuro con negro puro, sin Mica).
- Idioma: Español / English / 日本語; cambio inmediato. Por defecto, el idioma de Windows si es uno de esos, si no inglés.
- Actualizaciones: versión actual, "Buscar actualizaciones", "Buscar al abrir" (activado).
- Se guardan en `servidor.ini` (`tema=`, `idioma=`, `buscar_actualizaciones=`).

## Actualizaciones
- Versión en el código (`kAppVersion`, semver) y en el recurso de versión del exe.
- Al abrir (si está activado) consulta `https://api.github.com/repos/Nightmare33n/Terraria-Custom-Launcher/releases/latest` en segundo plano.
- Release: tag `vX.Y.Z`, asset `TerrariaCustomLauncher-vX.Y.Z-win-x64.zip` + `TerrariaCustomLauncher-vX.Y.Z-win-x64.zip.sha256`.
- Si hay versión mayor: aviso con notas y botón Actualizar → descarga, verifica SHA-256, descomprime en carpeta temporal, lanza el actualizador (`--aplicar-actualizacion <staging> <appdir> <pid>`, copia del exe en %TEMP%) que espera a que la app cierre, reemplaza archivos y la reabre. No se actualiza con el servidor encendido.
- Datos del usuario (servidor.ini, Instancias, steamcmd, respaldos) viven fuera de `App\` y no se tocan.

## Imágenes de mundos y personajes
- Lector XNB con descompresión LZX (formato XNA) para texturas de `Terraria\Content\Images` del usuario. Nada se distribuye.
- Mundo: se lee la cabecera del `.wld` (tamaño, dificultad, Corrupción/Carmesí, Hardmode, semillas especiales) y se elige el ícono como el juego (`Icon[Hallow][Corruption|Crimson|Everything][semilla]`).
- Personaje: se descifra el `.plr` (clave fija del juego), se leen pelo, colores y variante de piel y se compone el sprite de frente tiñendo las capas como el juego.
- Caché PNG en `%LOCALAPPDATA%\TerrariaCustomLauncher\cache`. Si algo falla, insignia simple con los datos reales.
- Dónde: lista de mundos (Servidor), diálogo de Personajes (Modpacks).

## Nombre y repo
- Nombre visible y exe: "Terraria Custom Launcher" / `TerrariaCustomLauncher.exe`. Los datos siguen en `Documents\TerrariaServerManager` (compatibilidad).
- Git en `Documents\TerrariaServerManager`: se sube código (`WinUI/`, versión de consola), `docs/`, scripts, README. Fuera (`.gitignore`): `App/`, `Instancias/`, `steamcmd/`, `servidor.ini`, `WinUI/bin`, `WinUI/obj`, `Generated Files`, logs y salidas de pruebas, `.superpowers/`.
- `release.ps1`: compila, empaqueta, calcula SHA-256 y publica con GitHub CLI (`gh`); requiere `gh auth login` una vez.
- Ramas: `main` con la base actual; trabajo en `dev`; al terminar, `main` avanza y se publica `v1.0.0`.

## Anti-metas
- Que la consola espejo o el chequeo de actualizaciones afecten el rendimiento del juego o del servidor.
- Que una actualización borre o pise datos del usuario.
- Tests que ejecuten operaciones destructivas fuera de carpetas temporales (ver incidente del 2026-12-13).
- Subir al repo datos personales (servidor.ini, mundos, personajes) o binarios de Terraria.

## Pruebas
- `--selftest`: tabla de idiomas completa, comparación de versiones, lectura del JSON de releases, aplicar actualización en carpetas temporales, clasificador de líneas de consola, decodificador XNB (dimensiones de texturas reales), lectores de `.wld`/`.plr` sobre archivos reales en solo lectura.
- Integración: servidor de prueba → la consola espejo recibe "Server started" y la respuesta de `help`.
- Visual con PrintWindow (sin robar el foco).
