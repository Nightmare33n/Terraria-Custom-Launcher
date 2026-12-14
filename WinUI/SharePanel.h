#pragma once
// Tarjeta "Compartir" de la pagina del servidor: IP local, IP publica, DuckDNS, puerto y un
// mensaje listo para pegar, cada uno con su boton Copiar. Incluir despues de pch.h.

#include <winrt/Windows.ApplicationModel.DataTransfer.h>

#include <chrono>
#include <optional>

#include "Core.h"
#include "Ddns.h"
#include "Sharing.h"
#include "Strings.h"
#include "UiHelpers.h"

struct SharePanel {
    Dispatching::DispatcherQueue queue{nullptr};
    bool expanded = false;  // se conserva al reconstruir la pagina (idioma/tema)
    bool loaded = false;    // ya se buscaron las IPs al menos una vez
    bool fetching = false;
    // Valores ya obtenidos (sobreviven a las reconstrucciones de la interfaz).
    std::wstring localIp, publicIp, publicError;

    TextBlock tLocal{nullptr}, tPublic{nullptr}, tDns{nullptr}, tPort{nullptr}, tMessage{nullptr};
    Grid dnsRow{nullptr};

    static void copyText(const std::wstring& text) {
        if (text.empty()) return;
        try {
            winrt::Windows::ApplicationModel::DataTransfer::DataPackage pkg;
            pkg.SetText(text);
            winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(pkg);
            winrt::Windows::ApplicationModel::DataTransfer::Clipboard::Flush();  // sigue ahi aunque se cierre la app
        } catch (...) {
        }
    }

    // Boton Copiar: muestra "Copiado" un momento (uno a la vez).
    Button copied{nullptr};
    Dispatching::DispatcherQueueTimer copiedTimer{nullptr};

    void resetCopied() {
        if (copied) copied.Content(iconText(L"\uE8C8", tr("share.copy")));
        copied = nullptr;
    }

    Button copyButton(std::function<std::wstring()> getText) {
        Button b;
        b.Content(iconText(L"\uE8C8", tr("share.copy")));
        b.Click([this, getText](IInspectable const& sender, RoutedEventArgs const&) {
            copyText(getText());
            resetCopied();
            copied = sender.as<Button>();
            copied.Content(iconText(L"\uE73E", tr("share.copied")));
            if (!copiedTimer) {
                copiedTimer = queue.CreateTimer();
                copiedTimer.Interval(std::chrono::milliseconds(1500));
                copiedTimer.IsRepeating(false);
                copiedTimer.Tick([this](auto&&, auto&&) { resetCopied(); });
            }
            copiedTimer.Stop();
            copiedTimer.Start();
        });
        return b;
    }

    // Fila: etiqueta | valor (seleccionable) | Copiar
    Grid row(const std::wstring& label, TextBlock& value, std::function<std::wstring()> getText) {
        Grid g;
        g.ColumnSpacing(12);
        ColumnDefinition c0;
        c0.Width(GridLengthHelper::FromPixels(150));
        ColumnDefinition c1;
        c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        ColumnDefinition c2;
        c2.Width(GridLengthHelper::Auto());
        g.ColumnDefinitions().Append(c0);
        g.ColumnDefinitions().Append(c1);
        g.ColumnDefinitions().Append(c2);
        TextBlock l;
        l.Text(label);
        l.Opacity(0.75);
        l.TextWrapping(TextWrapping::Wrap);  // etiquetas largas (ingles/japones) no se cortan
        l.VerticalAlignment(VerticalAlignment::Center);
        g.Children().Append(l);
        value = TextBlock();
        value.IsTextSelectionEnabled(true);
        value.TextWrapping(TextWrapping::Wrap);
        value.VerticalAlignment(VerticalAlignment::Center);
        value.FontFamily(Media::FontFamily(L"Cascadia Mono, Consolas, Segoe UI"));
        Grid::SetColumn(value, 1);
        g.Children().Append(value);
        auto b = copyButton(std::move(getText));
        b.VerticalAlignment(VerticalAlignment::Center);
        Grid::SetColumn(b, 2);
        g.Children().Append(b);
        return g;
    }

    // Lo que depende de la configuracion se lee al momento (el DNS se cambia en Ajustes).
    static std::wstring dnsName(const Config& c) {
        auto d = c.ddnsEnabled ? normalizeDuckDomain(c.ddnsDomain) : std::nullopt;
        return d ? *d + L".duckdns.org" : L"";
    }

    std::wstring message() const {
        Config c = loadConfig();
        return buildShareText(dnsName(c), publicIp, c.port, c.connection);
    }

    void render() {
        if (!tLocal) return;
        Config c = loadConfig();
        std::wstring loading = tr("share.loading");
        tLocal.Text(fetching && localIp.empty() ? loading : localIp.empty() ? tr("share.nolocal") : localIp);
        tPublic.Text(fetching && publicIp.empty() ? loading : publicIp.empty() ? publicError : publicIp);
        std::wstring dns = dnsName(c);
        tDns.Text(dns);
        dnsRow.Visibility(dns.empty() ? Visibility::Collapsed : Visibility::Visible);  // solo con DuckDNS activado
        tPort.Text(std::to_wstring(c.port));
        std::wstring msg = message();
        tMessage.Text(msg.empty() ? (fetching ? loading : tr("share.noip")) : msg);
    }

    // IPs en segundo plano: la local con GetAdaptersAddresses, la publica con api.ipify.org.
    void refresh() {
        if (fetching) return;
        fetching = true;
        loaded = true;
        localIp.clear();
        publicIp.clear();
        publicError.clear();
        render();
        auto q = queue;
        runInBackground(
            [this, q] {
                auto local = bestLocalIpv4(listNetAdapters());
                std::wstring err;
                auto pub = fetchPublicIp(&err);
                std::wstring l = local ? *local : L"", p = pub ? *pub : L"";
                q.TryEnqueue([this, l, p, err] {
                    fetching = false;
                    localIp = l;
                    publicIp = p;
                    publicError = p.empty() ? (err.empty() ? tr("share.noip") : err) : L"";
                    render();
                });
            },
            [this, q](const std::wstring& e) {
                q.TryEnqueue([this, e] {
                    fetching = false;
                    publicError = e;
                    render();
                });
            });
    }

    UIElement build(Dispatching::DispatcherQueue const& q) {
        queue = q;
        StackPanel p;
        p.Spacing(8);
        p.Children().Append(row(tr("share.localip"), tLocal, [this] { return localIp; }));
        p.Children().Append(row(tr("share.publicip"), tPublic, [this] { return publicIp; }));
        dnsRow = row(tr("share.dns"), tDns, [] { return dnsName(loadConfig()); });
        p.Children().Append(dnsRow);
        p.Children().Append(row(tr("share.port"), tPort, [] { return std::to_wstring(loadConfig().port); }));
        p.Children().Append(row(tr("share.message"), tMessage, [this] { return message(); }));
        auto bRefresh = makeButton(L"\uE72C", tr("share.refresh"), [this] { refresh(); });
        p.Children().Append(bRefresh);

        Expander ex;
        ex.Header(box_value(tr("share.title")));
        ex.HorizontalAlignment(HorizontalAlignment::Stretch);
        ex.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        ex.Content(p);
        ex.IsExpanded(expanded);
        // Las IPs se buscan al abrir la tarjeta por primera vez (no se consulta nada si no se usa).
        ex.Expanding([this](auto&&, auto&&) {
            expanded = true;
            if (!loaded) refresh();
            else render();
        });
        ex.Collapsed([this](auto&&, auto&&) { expanded = false; });
        render();
        return ex;
    }
};
