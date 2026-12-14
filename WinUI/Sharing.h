#pragma once
// Panel "Compartir": que direccion darle a los amigos (IP local, IP publica, DuckDNS, puerto).

#include <optional>
#include <string>
#include <vector>

#include "Core.h"

// Lo que importa de un adaptador de red para elegir la IP local.
struct NetAdapter {
    std::wstring name;         // nombre o descripcion ("Ethernet", "Hyper-V Virtual Ethernet Adapter"...)
    unsigned long type = 0;    // IfType de Windows (6 Ethernet, 71 Wi-Fi, 24 loopback...)
    bool up = false;
    bool isLoopback = false;
    bool hasGateway = false;   // tiene puerta de enlace IPv4 (sale a la red de verdad)
    std::wstring ipv4;
};

// La IPv4 local mas probable para que te encuentren en tu red: adaptador encendido, no loopback,
// con puerta de enlace; si hay varios, Ethernet/Wi-Fi antes que los virtuales (Hyper-V, VPN, VirtualBox...).
std::optional<std::wstring> bestLocalIpv4(const std::vector<NetAdapter>& adapters);

// Texto listo para pegar: "Unete a mi servidor: host:puerto" (DNS si hay, si no la IP publica)
// y, en los modos de lobby de Steam, una linea de que se puede entrar desde tu perfil de Steam.
std::wstring buildShareText(const std::wstring& dnsName, const std::wstring& publicIp, int port,
                            const std::wstring& connection);

// Sistema: adaptadores reales de esta PC (GetAdaptersAddresses) y la IP publica (api.ipify.org).
std::vector<NetAdapter> listNetAdapters();
std::optional<std::wstring> fetchPublicIp(std::wstring* error = nullptr);

// Reiniciar: las mismas opciones con las que arranco el servidor, sin volver a crear el mundo.
ServerOptions restartOptions(const ServerOptions& running);
