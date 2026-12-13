# DNS dinámico (DuckDNS) — Diseño y plan corto

## Intención
Que los amigos se conecten a un nombre fijo (`<sub>.duckdns.org`) en vez de a la IP pública, que puede cambiar. La app mantiene el nombre apuntando a la IP actual.

## Decisiones
- Proveedor: DuckDNS (elegido por el usuario: gratis, sin caducidad). El usuario crea la cuenta y obtiene el token.
- Actualización: `GET https://www.duckdns.org/update?domains=<sub>&token=<token>&verbose=true` (sin `ip`: DuckDNS usa la IP de origen). Respuesta `OK\n<ip>\n\n<UPDATED|NOCHANGE>` o `KO`.
- Cuándo: al abrir la app, al iniciar el servidor y cada 5 minutos mientras la app está abierta (si está activado).
- Token: cifrado con DPAPI (CryptProtectData, usuario actual) y guardado en `servidor.ini` como base64 (`ddns_token=`). Nunca en texto plano ni en logs.
- Ajustes: sección "Nombre fijo (DNS dinámico)": interruptor, subdominio, token (PasswordBox), "Guardar y probar", estado.
- Página Servidor (modo IP directa): el aviso "En línea" muestra `<sub>.duckdns.org` en lugar de "tu IP pública".
- Textos en es/en/ja.

## Anti-metas
- Mandar el token a cualquier sitio que no sea duckdns.org por HTTPS, o escribirlo en logs/consola.
- Bloquear la interfaz (todo en segundo plano, WinHTTP con tiempos límite).

## Pruebas (--selftest)
- `ddns_secret_roundtrip`: cifrar/descifrar; el texto cifrado no contiene el token.
- `ddns_parse`: `OK…UPDATED`, `OK…NOCHANGE`, `KO`, basura.
- `ddns_domain`: normaliza `Nightmare.duckdns.org` → `nightmare`; rechaza caracteres inválidos.
- `ddns_config_roundtrip`: claves nuevas en `servidor.ini`.
- `ddns_live_bad_token`: con un token falso DuckDNS responde `KO` (sin datos del usuario).
