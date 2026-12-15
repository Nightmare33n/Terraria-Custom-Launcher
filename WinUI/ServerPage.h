#pragma once
// Pagina "Servidor": perfiles, mundos, control del servidor.

#include <chrono>
#include <deque>
#include <cmath>
#include <optional>

#include <set>
#include <tuple>

#include "ConsoleMirror.h"
#include "Ddns.h"
#include "GameArt.h"
#include "GameFiles.h"
#include "Strings.h"
#include "Memory.h"
#include "Core.h"
#include "Instances.h"
#include "SharePanel.h"
#include "Sharing.h"
#include "UiHelpers.h"

// ---------------------------------------------------------------- ventana principal

enum class State { Stopped, Loading, Ready, Stopping };

struct ServerPage {
    Dispatching::DispatcherQueue queue{nullptr};
    Dispatching::DispatcherQueueTimer autosaveTimer{nullptr};
    Grid root{nullptr};
    ListView worldList{nullptr};
    ListView consoleList{nullptr};
    InfoBar status{nullptr};
    Button btnStart{nullptr};
    std::vector<Control> stoppedOnly;  // activos solo con el servidor apagado
    std::vector<Control> runningOnly;  // activos solo con el servidor encendido
    TextBox txtSay{nullptr}, txtPlayer{nullptr}, txtCmd{nullptr};
    ComboBox profileBox{nullptr};
    std::vector<Instance> instances;
    std::optional<Instance> profile;         // nullopt = Mi tModLoader
    std::optional<fs::path> runningSaveDir;  // perfil del servidor en marcha
    bool loadingProfiles = false;
    std::function<void()> afterStop;         // al cerrarse el servidor (p. ej. salir de la app)
    std::function<void()> onServerStarting;  // p. ej. actualizar el DNS dinamico
    Button btnRestart{nullptr};              // activo solo con el servidor listo
    std::optional<ServerOptions> runningOpts;  // con que se arranco (para Reiniciar)
    std::optional<Instance> runningProfile;
    SharePanel sharePanel;

    std::vector<fs::path> worlds;
    Config cfg;
    Server server;
    std::string enabledBefore;
    State state = State::Stopped;

    void ui(std::function<void()> fn) {
        queue.TryEnqueue([fn]() { fn(); });
    }

    // ------------------------------------------------------------ consola

    struct ConsoleLine {
        std::wstring text;
        LineKind kind;
    };
    std::deque<ConsoleLine> consoleHistory;  // para volver a mostrarla al reconstruir la pagina
    std::set<std::wstring> players;          // conectados segun la consola
    InfoBar eventBar{nullptr};
    InfoBar fwBar{nullptr};  // aviso del firewall (modo IP directa)
    TextBlock playersText{nullptr};
    Dispatching::DispatcherQueueTimer eventTimer{nullptr};
    Dispatching::DispatcherQueueTimer ramTimer{nullptr};
    std::wstring ramText;         // "RAM: 3.2 GB" mientras corre
    bool sawOutOfMemory = false;  // para explicar el cierre

    // Mensajes de la app (gris, con [app]).
    void log(const std::wstring& text) {
        ui([this, text]() { addConsoleLine(L"[app] " + text, LineKind::App); });
    }

    // Lineas reales de la ventana del servidor (llegan desde otro hilo).
    void onServerConsoleLine(const std::wstring& line) {
        ui([this, line]() {
            if (looksLikeOutOfMemory(line)) sawOutOfMemory = true;
            LineKind kind = classifyLine(line);
            addConsoleLine(line, kind);
            auto who = playerFromLine(line, kind);
            if (kind == LineKind::Join && who) {
                players.insert(*who);
                showEvent(InfoBarSeverity::Success, *who + tr("srv.joined"));
            } else if (kind == LineKind::Leave && who) {
                players.erase(*who);
                showEvent(InfoBarSeverity::Warning, *who + tr("srv.left"));
            }
            updatePlayers();
        });
    }

    // Progreso que el servidor reescribe ("Settling liquids 45%"): mismo texto sin numeros.
    static std::wstring progressStem(const std::wstring& line) {
        if (line.find(L'%') == std::wstring::npos) return L"";
        std::wstring stem;
        for (wchar_t c : line)
            if (!iswdigit(c) && c != L'.' && c != L'%') stem.push_back(c);
        return stem;
    }

    void addConsoleLine(const std::wstring& text, LineKind kind) {
        std::wstring stem = progressStem(text);
        if (!stem.empty() && !consoleHistory.empty() && progressStem(consoleHistory.back().text) == stem) {
            consoleHistory.back().text = text;  // como en la ventana real: la misma linea se actualiza
            if (consoleList && consoleList.Items().Size() > 0)
                consoleList.Items().GetAt(consoleList.Items().Size() - 1).as<TextBlock>().Text(text);
            return;
        }
        consoleHistory.push_back({text, kind});
        while (consoleHistory.size() > 3000) consoleHistory.pop_front();
        appendConsoleItem(consoleHistory.back());
    }

    static Media::SolidColorBrush kindBrush(LineKind k) {
        switch (k) {
            case LineKind::Join:
            case LineKind::Started: return solidBrush(0x4E, 0xC9, 0x66);
            case LineKind::Leave: return solidBrush(0xE5, 0xA4, 0x45);
            case LineKind::Chat: return solidBrush(0x5C, 0xC8, 0xF0);
            case LineKind::Error: return solidBrush(0xF2, 0x6B, 0x6B);
            case LineKind::Warning: return solidBrush(0xE8, 0xC1, 0x5A);
            case LineKind::App: return solidBrush(0x8A, 0x8A, 0x8A);
            default: return solidBrush(0xCC, 0xCC, 0xCC);
        }
    }

    void appendConsoleItem(const ConsoleLine& line) {
        if (!consoleList) return;
        TextBlock tb;
        tb.Text(line.text);
        tb.TextWrapping(TextWrapping::Wrap);
        tb.FontFamily(Media::FontFamily(L"Cascadia Mono, Consolas"));
        tb.FontSize(13);
        tb.Foreground(kindBrush(line.kind));
        if (line.kind == LineKind::Join || line.kind == LineKind::Leave || line.kind == LineKind::Started)
            tb.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
        auto items = consoleList.Items();
        items.Append(tb);
        while (items.Size() > 3000) items.RemoveAt(0);
        consoleList.ScrollIntoView(tb);
    }

    void showEvent(InfoBarSeverity sev, const std::wstring& msg) {
        if (!eventBar) return;
        eventBar.Severity(sev);
        eventBar.Title(msg);
        eventBar.IsOpen(true);
        if (!eventTimer) {
            eventTimer = queue.CreateTimer();
            eventTimer.Interval(std::chrono::seconds(8));
            eventTimer.IsRepeating(false);
            eventTimer.Tick([this](auto&&, auto&&) {
                if (eventBar) eventBar.IsOpen(false);
            });
        }
        eventTimer.Stop();
        eventTimer.Start();
    }

    void updatePlayers() {
        if (!playersText) return;
        std::wstring names;
        for (auto& p : players) names += (names.empty() ? L"" : L", ") + p;
        playersText.Text(tr("srv.players") + std::to_wstring(players.size()) + (names.empty() ? L"" : L"  (" + names + L")") +
                         (ramText.empty() ? L"" : L"   \u00b7   " + ramText));
    }

    // Trabajo que bloquea (mandar comandos, esperar guardado) va fuera del hilo de la interfaz.
    void background(std::function<void()> fn) {
        runInBackground(std::move(fn), [this](const std::wstring& m) { log(tr("common.error") + m); });
    }

    Grid build(Dispatching::DispatcherQueue const& q) {
        queue = q;
        cfg = loadConfig();
        setLogger([this](const std::wstring& s) { log(s); });

        root = Grid();
        root.Padding(ThicknessHelper::FromLengths(20, 4, 20, 20));
        root.ColumnSpacing(16);
        ColumnDefinition left;
        left.Width(GridLengthHelper::FromPixels(340));
        ColumnDefinition right;
        right.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        root.ColumnDefinitions().Append(left);
        root.ColumnDefinitions().Append(right);
        auto leftCard = card(buildLeft());
        auto rightPanel = buildRight();
        Grid::SetColumn(rightPanel, 1);
        root.Children().Append(leftCard);
        root.Children().Append(rightPanel);

        refreshProfiles();
        refreshWorlds();
        setState(state);  // al reconstruir (idioma/tema) el servidor puede estar encendido
        for (auto& line : consoleHistory) appendConsoleItem(line);
        updatePlayers();
        if (consoleHistory.empty()) log(tr("srv.ready.hint"));
        return root;
    }

    Grid buildLeft() {
        Grid g;
        g.RowSpacing(12);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                         GridLengthHelper::FromValueAndType(1, GridUnitType::Star), GridLengthHelper::Auto()}) {
            RowDefinition r;
            r.Height(len);
            g.RowDefinitions().Append(r);
        }
        profileBox = ComboBox();
        profileBox.Header(box_value(tr("srv.profile")));
        profileBox.HorizontalAlignment(HorizontalAlignment::Stretch);
        profileBox.SelectionChanged([this](IInspectable const&, SelectionChangedEventArgs const&) { onProfileChanged(); });
        g.Children().Append(profileBox);
        auto worldsTitle = heading(tr("srv.worlds"));
        Grid::SetRow(worldsTitle, 1);
        g.Children().Append(worldsTitle);

        worldList = ListView();
        worldList.SelectionMode(ListViewSelectionMode::Single);
        Grid::SetRow(worldList, 2);
        g.Children().Append(worldList);

        StackPanel buttons;
        buttons.Spacing(8);
        btnStart = makeButton(L"\uE768", tr("srv.start"), [this] { startServer(); }, true);
        btnStart.HorizontalAlignment(HorizontalAlignment::Stretch);
        auto btnBackup = makeButton(L"\uE81C", tr("srv.backupbtn"), [this] { backupSelected(); });
        auto btnOpen = makeButton(L"\uE838", tr("srv.openbackups"), [this] { openBackups(); });
        auto btnRefresh = makeButton(L"\uE72C", tr("srv.refresh"), [this] { refreshWorlds(); });
        auto btnConfig = makeButton(L"\uE713", tr("srv.config"), [this] { showConfig(); });

        auto btnNew = makeButton(L"\uE710", tr("srv.newworld"), [this] { showNewWorld(); });
        btnConfig.HorizontalAlignment(HorizontalAlignment::Stretch);
        buttons.Children().Append(btnStart);
        buttons.Children().Append(columns({btnBackup, btnOpen}));
        buttons.Children().Append(columns({btnNew, btnRefresh}));
        buttons.Children().Append(btnConfig);
        Grid::SetRow(buttons, 3);
        g.Children().Append(buttons);

        stoppedOnly = {btnStart, btnConfig, btnRefresh, worldList, profileBox, btnNew};
        return g;
    }

    Grid buildRight() {
        Grid g;
        g.RowSpacing(16);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                         GridLengthHelper::Auto(), GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
            RowDefinition r;
            r.Height(len);
            g.RowDefinitions().Append(r);
        }

        status = InfoBar();
        status.IsOpen(true);
        status.IsClosable(false);
        eventBar = InfoBar();
        eventBar.IsClosable(true);
        eventBar.IsOpen(false);
        fwBar = InfoBar();
        fwBar.IsClosable(true);
        fwBar.IsOpen(false);
        StackPanel bars;
        bars.Spacing(8);
        bars.Children().Append(status);
        bars.Children().Append(fwBar);
        bars.Children().Append(eventBar);
        g.Children().Append(bars);

        // Acciones del servidor
        StackPanel actions;
        actions.Spacing(12);
        actions.Children().Append(heading(tr("srv.server")));

        VariableSizedWrapGrid quick;
        quick.Orientation(Orientation::Horizontal);
        quick.ItemWidth(132);
        quick.ItemHeight(40);
        auto bSave = makeButton(L"\uE74E", tr("common.save"), [this] { sendCommand(L"save", tr("srv.saving")); });
        auto bBackup = makeButton(L"\uE81C", tr("srv.backup"), [this] { backupRunning(); });
        auto bPlayers = makeButton(L"\uE716", tr("srv.playersbtn"), [this] {
            sendCommand(L"playing", tr("srv.playerssent"));
        });
        auto bDay = makeButton(L"\uE706", tr("srv.day"), [this] { sendCommand(L"dawn", tr("srv.nowday")); });
        auto bNight = makeButton(L"\uE708", tr("srv.night"), [this] { sendCommand(L"dusk", tr("srv.nownight")); });
        auto bConsole = makeButton(L"\uE756", tr("srv.showconsole"), [this] { showServerConsole(); });
        auto bStop = makeButton(L"\uE71A", tr("srv.stop"), [this] { stopServer(); });
        btnRestart = makeButton(L"\uE72C", tr("srv.restart"), [this] { restartServer(); });
        for (auto const& b : {bSave, bBackup, bPlayers, bDay, bNight, bConsole, bStop, btnRestart}) {
            b.HorizontalAlignment(HorizontalAlignment::Stretch);
            b.Margin(ThicknessHelper::FromLengths(0, 0, 8, 8));
            quick.Children().Append(b);
        }
        actions.Children().Append(quick);

        txtSay = TextBox();
        txtSay.PlaceholderText(tr("srv.saymsg"));
        std::function<void()> say = [this] {
            auto msg = trim(std::wstring(txtSay.Text()));
            if (msg.empty()) return;
            txtSay.Text(L"");
            sendCommand(L"say " + msg, tr("srv.said") + msg);
        };
        auto bSay = makeButton(L"\uE724", tr("srv.say"), say);
        onEnter(txtSay, say);
        actions.Children().Append(inputRow(txtSay, {bSay}));

        txtPlayer = TextBox();
        txtPlayer.PlaceholderText(tr("srv.playername"));
        auto bKick = makeButton(L"\uE8F8", tr("srv.kick"), [this] { playerCommand(L"kick", tr("srv.kicked")); });
        auto bBan = makeButton(L"\uE733", tr("srv.ban"), [this] { confirmBan(); });
        actions.Children().Append(inputRow(txtPlayer, {bKick, bBan}));

        auto actionsCard = card(actions);
        Grid::SetRow(actionsCard, 1);
        g.Children().Append(actionsCard);

        // Consola: lo mismo que la ventana del servidor, con colores
        Grid con;
        con.RowSpacing(8);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::FromValueAndType(1, GridUnitType::Star),
                         GridLengthHelper::Auto()}) {
            RowDefinition r;
            r.Height(len);
            con.RowDefinitions().Append(r);
        }
        Grid head;
        ColumnDefinition h0;
        h0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        ColumnDefinition h1;
        h1.Width(GridLengthHelper::Auto());
        head.ColumnDefinitions().Append(h0);
        head.ColumnDefinitions().Append(h1);
        head.Children().Append(heading(tr("srv.console")));
        playersText = TextBlock();
        playersText.VerticalAlignment(VerticalAlignment::Center);
        playersText.Opacity(0.8);
        Grid::SetColumn(playersText, 1);
        head.Children().Append(playersText);
        con.Children().Append(head);

        Border term;
        term.Background(solidBrush(0x0C, 0x0C, 0x0C));
        term.BorderBrush(solidBrush(0x2A, 0x2A, 0x2A));
        term.BorderThickness(ThicknessHelper::FromUniformLength(1));
        term.CornerRadius(CornerRadiusHelper::FromUniformRadius(6));
        term.Padding(ThicknessHelper::FromLengths(4, 4, 4, 4));
        term.RequestedTheme(ElementTheme::Dark);  // la consola siempre oscura, como un terminal
        consoleList = ListView();
        consoleList.SelectionMode(ListViewSelectionMode::None);
        term.Child(consoleList);
        Grid::SetRow(term, 1);
        con.Children().Append(term);

        Grid prompt;
        prompt.ColumnSpacing(8);
        ColumnDefinition p0;
        p0.Width(GridLengthHelper::Auto());
        ColumnDefinition p1;
        p1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        ColumnDefinition p2;
        p2.Width(GridLengthHelper::Auto());
        prompt.ColumnDefinitions().Append(p0);
        prompt.ColumnDefinitions().Append(p1);
        prompt.ColumnDefinitions().Append(p2);
        TextBlock caret;
        caret.Text(L">");
        caret.FontFamily(Media::FontFamily(L"Cascadia Mono, Consolas"));
        caret.VerticalAlignment(VerticalAlignment::Center);
        prompt.Children().Append(caret);
        txtCmd = TextBox();
        txtCmd.FontFamily(Media::FontFamily(L"Cascadia Mono, Consolas"));
        txtCmd.PlaceholderText(tr("srv.cmdhint"));
        std::function<void()> raw = [this] {
            auto c = trim(std::wstring(txtCmd.Text()));
            if (c.empty()) return;
            txtCmd.Text(L"");
            sendCommand(c, L"");  // la respuesta aparece sola en la consola
        };
        onEnter(txtCmd, raw);
        Grid::SetColumn(txtCmd, 1);
        prompt.Children().Append(txtCmd);
        auto bCmd = makeButton(L"\uE724", tr("srv.send"), raw);
        Grid::SetColumn(bCmd, 2);
        prompt.Children().Append(bCmd);
        Grid::SetRow(prompt, 2);
        con.Children().Append(prompt);

        auto share = sharePanel.build(queue);
        Grid::SetRow(share.as<FrameworkElement>(), 2);
        g.Children().Append(share);

        auto conCard = card(con);
        Grid::SetRow(conCard, 3);
        g.Children().Append(conCard);

        runningOnly = {bSave, bBackup, bPlayers, bDay, bNight, bConsole, bStop, txtSay, bSay,
                       txtPlayer, bKick, bBan, txtCmd, bCmd};
        return g;
    }

    // ------------------------------------------------------------ estado

    void setState(State s) {
        state = s;
        bool stopped = s == State::Stopped;
        for (auto& c : stoppedOnly) c.IsEnabled(stopped);
        for (auto& c : runningOnly) c.IsEnabled(s == State::Ready || s == State::Loading);
        if (btnRestart) btnRestart.IsEnabled(s == State::Ready);
        sharePanel.render();  // el puerto o el DNS pueden haber cambiado
        std::wstring where = tr("srv.port") + std::to_wstring(cfg.port);
        switch (s) {
            case State::Stopped:
                status.Severity(InfoBarSeverity::Informational);
                status.Title(tr("srv.stopped"));
                status.Message(tr("srv.pickworld"));
                break;
            case State::Loading:
                status.Severity(InfoBarSeverity::Warning);
                status.Title(tr("srv.loading"));
                status.Message(server.world().stem().wstring() + tr("srv.loadingmsg"));
                break;
            case State::Ready: {
                status.Severity(InfoBarSeverity::Success);
                status.Title(tr("srv.online"));
                Config live = loadConfig();  // el DNS se configura en Ajustes
                auto dns = live.ddnsEnabled ? normalizeDuckDomain(live.ddnsDomain) : std::nullopt;
                std::wstring how = cfg.connection == L"steam-friends"  ? tr("srv.howfriends")
                                   : cfg.connection == L"steam-private" ? tr("srv.howprivate")
                                   : dns ? trf("srv.howdns", {*dns + L".duckdns.org", std::to_wstring(cfg.port)})
                                         : tr("srv.howip") + where + L".  ";
                status.Message(server.world().stem().wstring() + L"  -  " + how + tr("srv.youip") + where + L"." +
                               (cfg.connection != L"ip" ? L"  " + tr("srv.playhint") : L""));
                break;
            }
            case State::Stopping:
                status.Severity(InfoBarSeverity::Warning);
                status.Title(tr("srv.closing"));
                status.Message(tr("srv.closingmsg"));
                break;
        }
    }

    static std::wstring worldTags(const WorldInfo& w) { return worldTagsText(w); }

    void refreshWorlds() {
        worlds = listWorldsIn(profileWorldsDir());
        worldList.Items().Clear();
        int select = worlds.empty() ? -1 : 0;
        std::vector<std::tuple<fs::path, Border, TextBlock, TextBlock>> pending;
        for (size_t i = 0; i < worlds.size(); i++) {
            Grid item;
            item.Padding(ThicknessHelper::FromLengths(0, 6, 0, 6));
            item.ColumnSpacing(12);
            ColumnDefinition c0;
            c0.Width(GridLengthHelper::FromPixels(52));
            ColumnDefinition c1;
            c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            item.ColumnDefinitions().Append(c0);
            item.ColumnDefinitions().Append(c1);
            Border iconHolder;  // el icono se pone cuando termina de cargarse
            iconHolder.Width(52);
            iconHolder.Height(52);
            item.Children().Append(iconHolder);
            StackPanel texts;
            texts.VerticalAlignment(VerticalAlignment::Center);
            TextBlock name;
            name.Text(worlds[i].stem().wstring());
            name.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
            TextBlock tags;
            tags.FontSize(12);
            tags.Opacity(0.85);
            TextBlock date;
            date.Text(trf("world.modified", {fileDate(worlds[i])}));
            date.FontSize(12);
            date.Opacity(0.6);
            texts.Children().Append(name);
            texts.Children().Append(tags);
            texts.Children().Append(date);
            Grid::SetColumn(texts, 1);
            item.Children().Append(texts);
            worldList.Items().Append(item);
            if (worlds[i].stem().wstring() == cfg.lastWorld) select = (int)i;
            pending.emplace_back(worlds[i], iconHolder, name, tags);
        }
        worldList.SelectedIndex(select);
        if (worlds.empty()) log(tr("srv.noworlds"));

        // Datos e iconos en segundo plano (lee la cabecera de cada .wld y las texturas del juego).
        runInBackground(
            [this, pending] {
                for (auto& [file, holder, name, tags] : pending) {
                    auto info = readWorldInfo(file);
                    if (!info) continue;
                    auto png = cachedPng(L"world-" + worldIconName(*info), renderWorldIcon(*info, 2));
                    WorldInfo w = *info;
                    ui([holder, name, tags, w, png] {
                        name.Text(w.name);
                        tags.Text(worldTags(w));
                        if (png) holder.Child(pngImage(*png, 44));
                    });
                }
            },
            nullptr);
    }

    fs::path selectedWorld() {
        int i = worldList.SelectedIndex();
        if (i < 0 || i >= (int)worlds.size()) return {};
        return worlds[i];
    }

    // ------------------------------------------------------------ acciones

    void startServer() {
        fs::path world = selectedWorld();
        if (world.empty()) {
            log(tr("srv.pickfirst"));
            return;
        }
        cfg.lastWorld = world.stem().wstring();
        updateConfig([w = cfg.lastWorld](Config& c) { c.lastWorld = w; });
        // El respaldo de un mundo grande tarda: en segundo plano, y luego se arranca.
        setState(State::Loading);
        status.Title(tr("srv.backingup"));
        status.Message(tr("srv.copying") + world.stem().wstring() + tr("srv.tobackups"));
        background([this, world] {
            backupWorld(world, cfg.keepBackups);
            ui([this, world] {
                ServerOptions opts;
                opts.world = world;
                startWith(opts);
            });
        });
    }

    void startWith(ServerOptions opts) {
        if (profile) {
            // Instancia con servidor propio: Servidor (sus mods + union a los mundos del cliente).
            if (hasServerSide(*profile)) ensureServerWorldsLink(*profile);
            opts.saveDir = hostSaveDir(*profile);
            if (profile->incomplete && !hasServerSide(*profile))
                log(tr("srv.missingmods") + joinNames(profile->missingMods) + tr("srv.userepair"));
        }
        opts.env = memoryEnvVars(loadMemorySettings(opts.saveDir));
        sawOutOfMemory = false;
        ramText.clear();
        runningSaveDir = opts.saveDir;
        runningOpts = opts;
        runningProfile = profile;

        // Si un mod falla al cargar, tModLoader desactiva mods y reescribe enabled.json,
        // lo que cambiaria tambien los mods de tu juego: se guarda y se repone al terminar.
        enabledBefore = readFile(enabledJsonPath(runningSaveDir));

        server.onLog = nullptr;  // la consola espejo ya muestra todo lo del servidor
        server.onConsoleLine = [this](const std::wstring& l) { onServerConsoleLine(l); };
        players.clear();
        updatePlayers();
        server.onStarted = [this] {
            ui([this] {
                // Lo que tModLoader cambio al cargar se repone ya; lo que el usuario cambie
                // despues en su juego (activar/desactivar mods) se respeta al cerrar.
                if (restoreEnabledIfChanged(enabledJsonPath(runningSaveDir), enabledBefore)) log(tr("srv.enabledrestored"));
                setState(State::Ready);
                log(tr("srv.readyjoin"));
            });
        };
        server.onExited = [this] { ui([this] { serverExited(); }); };

        if (cfg.connection == L"ip") checkFirewall();
        if (onServerStarting) onServerStarting();
        if (!server.start(cfg, opts)) {
            setState(State::Stopped);
            return;
        }
        setState(State::Loading);
        startRamTimer();
        log(tr("srv.starting") + opts.world.stem().wstring() + (profile ? L" (" + profile->name + L")" : std::wstring()) + tr("srv.minimized"));

        if (cfg.autosaveMinutes > 0) {
            autosaveTimer = queue.CreateTimer();
            autosaveTimer.Interval(std::chrono::minutes(cfg.autosaveMinutes));
            autosaveTimer.Tick([this](auto&&, auto&&) {
                if (state == State::Ready) sendCommand(L"save", tr("srv.autosave"));
            });
            autosaveTimer.Start();
        }
    }

    // RAM del servidor (y submundos) cada 3 s junto al contador de jugadores.
    void startRamTimer() {
        if (!ramTimer) {
            ramTimer = queue.CreateTimer();
            ramTimer.Interval(std::chrono::seconds(3));
            ramTimer.Tick([this](auto&&, auto&&) {
                uint64_t b = server.memoryBytes();
                ramText = b ? tr("mem.ram") + formatMemory(b) : L"";
                updatePlayers();
            });
        }
        ramTimer.Start();
    }

    void serverExited() {
        if (autosaveTimer) autosaveTimer.Stop();
        if (ramTimer) ramTimer.Stop();
        ramText.clear();
        if (sawOutOfMemory) log(tr("mem.oomhint"));
        server.cleanup();
        players.clear();
        updatePlayers();
        // Solo si el servidor se cerro antes de terminar de cargar (si no, ya se reviso al quedar listo).
        if (restoreEnabledIfChanged(enabledJsonPath(runningSaveDir), enabledBefore)) log(tr("srv.enabledrestored"));
        setState(State::Stopped);
        log(tr("srv.closed"));
        refreshWorlds();
        if (afterStop) {
            auto fn = std::move(afterStop);
            afterStop = nullptr;
            fn();
        }
    }

    void sendCommand(const std::wstring& command, const std::wstring& note) {
        if (!server.running()) return;
        background([this, command, note] {
            if (server.send(command) && !note.empty()) log(note);
        });
    }

    void playerCommand(const std::wstring& cmd, const std::wstring& note) {
        auto name = trim(std::wstring(txtPlayer.Text()));
        if (name.empty()) {
            log(tr("srv.typename"));
            return;
        }
        sendCommand(cmd + L" " + name, note + name);
    }

    fire_and_forget confirmBan() {
        auto name = trim(std::wstring(txtPlayer.Text()));
        if (name.empty()) {
            log(tr("srv.typename"));
            co_return;
        }
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("srv.banwho") + name));
        d.Content(box_value(tr("srv.banmsg")));
        d.PrimaryButtonText(tr("srv.ban"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) == ContentDialogResult::Primary) playerCommand(L"ban", tr("srv.banned"));
    }

    void backupRunning() {
        background([this] {
            saveAndWait(server);
            backupWorld(server.world(), cfg.keepBackups);
        });
    }

    void backupSelected() {
        fs::path world = selectedWorld();
        if (world.empty()) {
            log(tr("srv.pickfirst"));
            return;
        }
        if (server.running() && world == server.world()) {
            backupRunning();
            return;
        }
        backupWorld(world, cfg.keepBackups);
    }

    void stopServer() {
        if (!server.running() || state == State::Stopping) return;
        setState(State::Stopping);
        log(tr("srv.stopping"));
        background([this] {
            server.send(L"exit");
            if (!server.waitExit(240000)) ui([this] { askForceKill(); });
        });
    }

    // Reiniciar: guarda y cierra como "Parar"; al cerrarse, arranca otra vez con el mismo mundo, perfil y opciones.
    void restartServer() {
        if (state != State::Ready || !server.running() || !runningOpts) return;
        ServerOptions opts = restartOptions(*runningOpts);
        auto prof = runningProfile;
        log(tr("srv.restarting"));
        requestStopThen([this, opts, prof] {
            log(tr("srv.restartnow"));
            profile = prof;
            startWith(opts);
        });
    }

    fire_and_forget askForceKill() {
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("srv.noresp")));
        d.Content(box_value(tr("srv.norespmsg")));
        d.PrimaryButtonText(tr("srv.force"));
        d.CloseButtonText(tr("srv.keepwaiting"));
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) == ContentDialogResult::Primary) {
            server.kill();
        } else {
            background([this] {
                if (!server.waitExit(240000)) ui([this] { askForceKill(); });
            });
        }
    }

    void showServerConsole() {
        // Busca la ventana de consola del servidor por su titulo.
        std::wstring title = L"Servidor tModLoader - " + server.world().stem().wstring();
        HWND h = FindWindowW(nullptr, title.c_str());
        if (!h) h = FindWindowW(nullptr, (L"Terraria Server: " + server.world().stem().wstring()).c_str());
        if (h) {
            ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
        } else {
            log(tr("srv.nowindow"));
        }
    }

    fire_and_forget showConfig() {
        StackPanel p;
        p.Spacing(12);
        p.MinWidth(380);
        p.Padding(ThicknessHelper::FromLengths(0, 0, 16, 0));  // que la barra de desplazamiento no tape el texto

        auto numberBox = [](const std::wstring& header, int value, int min, int max) {
            NumberBox n;
            n.Header(box_value(header));
            n.Value(value);
            n.Minimum(min);
            n.Maximum(max);
            n.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Compact);
            return n;
        };
        auto nPort = numberBox(tr("cfg.port"), cfg.port, 1, 65535);
        auto nPlayers = numberBox(tr("cfg.maxplayers"), cfg.maxPlayers, 1, 255);
        auto nAutosave = numberBox(tr("cfg.autosave"), cfg.autosaveMinutes, 0, 240);
        auto nBackups = numberBox(tr("cfg.backups"), cfg.keepBackups, 1, 100);

        TextBox tPass;
        tPass.Header(box_value(tr("cfg.password")));
        tPass.Text(cfg.password);

        ComboBox cLobby;
        cLobby.Header(box_value(tr("cfg.connection")));
        cLobby.HorizontalAlignment(HorizontalAlignment::Stretch);
        const wchar_t* lobbies[] = {L"steam-friends", L"steam-private", L"ip"};
        const wchar_t* lobbyNames[] = {tr("cfg.steamfriends").c_str(),
                                       tr("cfg.steamprivate").c_str(),
                                       tr("cfg.ip").c_str()};
        for (int i = 0; i < 3; i++) {
            cLobby.Items().Append(box_value(lobbyNames[i]));
            if (cfg.connection == lobbies[i]) cLobby.SelectedIndex(i);
        }

        TextBox tPath;
        tPath.Header(box_value(tr("cfg.tmlfolder")));
        tPath.Text(cfg.tmlPath);

        ToggleSwitch tPrio;
        tPrio.Header(box_value(tr("cfg.priority")));
        tPrio.IsOn(cfg.highPriority);

        for (UIElement e : std::initializer_list<UIElement>{cLobby, nPort, nPlayers, tPass, tPrio, nAutosave, nBackups, tPath})
            p.Children().Append(e);

        // Memoria: por perfil (tu tModLoader o cada instancia/servidor de instancia).
        std::optional<fs::path> memDir = profile ? std::optional<fs::path>(hostSaveDir(*profile)) : std::nullopt;
        MemorySettings mem = loadMemorySettings(memDir);
        TextBlock memTitle;
        memTitle.Text(trf("mem.title", {profile ? profile->name : tr("srv.myprofile")}));
        memTitle.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
        memTitle.Margin(ThicknessHelper::FromLengths(0, 8, 0, 0));
        TextBlock memInfo;
        memInfo.Text(tr("mem.info"));
        memInfo.Opacity(0.7);
        memInfo.TextWrapping(TextWrapping::Wrap);
        const int limits[] = {0, 4, 6, 8, 12, 16};
        ComboBox cLimit;
        cLimit.Header(box_value(tr("mem.limit")));
        cLimit.HorizontalAlignment(HorizontalAlignment::Stretch);
        cLimit.SelectedIndex(0);
        for (int i = 0; i < 6; i++) {
            cLimit.Items().Append(box_value(limits[i] ? std::to_wstring(limits[i]) + L" GB" : tr("mem.nolimit")));
            if (mem.limitGB == limits[i]) cLimit.SelectedIndex(i);
        }
        const wchar_t* modes[] = {L"normal", L"performance", L"saving"};
        const char* modeKeys[] = {"mem.mode.normal", "mem.mode.performance", "mem.mode.saving"};
        ComboBox cMode;
        cMode.Header(box_value(tr("mem.mode")));
        cMode.HorizontalAlignment(HorizontalAlignment::Stretch);
        cMode.SelectedIndex(0);
        for (int i = 0; i < 3; i++) {
            cMode.Items().Append(box_value(tr(modeKeys[i])));
            if (mem.mode == modes[i]) cMode.SelectedIndex(i);
        }
        TextBlock memWarn;
        memWarn.Text(tr("mem.lowwarn"));
        memWarn.TextWrapping(TextWrapping::Wrap);
        if (auto br = resource<Media::Brush>(L"SystemFillColorCautionBrush")) memWarn.Foreground(br);
        auto updWarn = [cLimit, memWarn, limits](auto&&...) {
            int i = cLimit.SelectedIndex();
            memWarn.Visibility(i > 0 && limits[i] < 6 ? Visibility::Visible : Visibility::Collapsed);
        };
        updWarn();
        cLimit.SelectionChanged(updWarn);
        for (UIElement e : std::initializer_list<UIElement>{memTitle, memInfo, cLimit, memWarn, cMode})
            p.Children().Append(e);

        ScrollViewer sv;
        sv.Content(p);

        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("srv.config")));
        d.Content(sv);
        d.PrimaryButtonText(tr("common.save"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;

        auto val = [](NumberBox const& n, int def) {
            double v = n.Value();
            return std::isnan(v) ? def : (int)v;
        };
        cfg.port = val(nPort, cfg.port);
        cfg.maxPlayers = val(nPlayers, cfg.maxPlayers);
        cfg.autosaveMinutes = val(nAutosave, cfg.autosaveMinutes);
        cfg.keepBackups = val(nBackups, cfg.keepBackups);
        cfg.password = std::wstring(tPass.Text());
        if (cLobby.SelectedIndex() >= 0) cfg.connection = lobbies[cLobby.SelectedIndex()];
        cfg.highPriority = tPrio.IsOn();
        auto path = trim(std::wstring(tPath.Text()));
        if (!path.empty()) cfg.tmlPath = path;
        Config mine = cfg;  // solo los ajustes del servidor; tema, idioma y actualizaciones quedan como esten
        updateConfig([mine](Config& c) {
            c.port = mine.port;
            c.maxPlayers = mine.maxPlayers;
            c.autosaveMinutes = mine.autosaveMinutes;
            c.keepBackups = mine.keepBackups;
            c.password = mine.password;
            c.connection = mine.connection;
            c.highPriority = mine.highPriority;
            c.tmlPath = mine.tmlPath;
        });
        MemorySettings newMem;
        newMem.limitGB = cLimit.SelectedIndex() >= 0 ? limits[cLimit.SelectedIndex()] : 0;
        newMem.mode = cMode.SelectedIndex() >= 0 ? modes[cMode.SelectedIndex()] : L"normal";
        saveMemorySettings(memDir, newMem);
        log(tr("cfg.saved"));
        if (active()) log(tr("mem.nextstart"));
        setState(state);
    }

    // ------------------------------------------------------------ perfiles

    static std::wstring joinNames(const std::vector<std::wstring>& v) {
        std::wstring out;
        for (auto& x : v) out += (out.empty() ? L"" : L", ") + x;
        return out;
    }

    // Instancia con servidor propio: los mismos mundos que ve Servidor\Worlds (union), por su ruta real.
    fs::path profileWorldsDir() const { return profile ? profile->dir / L"Worlds" : worldsDir(); }

    void refreshProfiles() {
        instances = listInstances();
        loadingProfiles = true;
        profileBox.Items().Clear();
        profileBox.Items().Append(box_value(tr("srv.myprofile")));
        int select = 0;
        for (size_t i = 0; i < instances.size(); i++) {
            bool own = hasServerSide(instances[i]);
            profileBox.Items().Append(box_value(instances[i].name + (own ? tr("inst.srvtag") : L"") +
                                                (instances[i].incomplete && !own ? tr("srv.incomplete") : L"")));
            if (profile && instances[i].dir == profile->dir) {
                select = (int)i + 1;
                profile = instances[i];  // datos al dia (p. ej. tras Reparar o Actualizar)
            }
        }
        if (profile && select == 0) profile.reset();  // la instancia ya no existe
        profileBox.SelectedIndex(select);
        loadingProfiles = false;
    }

    void onProfileChanged() {
        if (loadingProfiles) return;
        int i = profileBox.SelectedIndex();
        if (i <= 0 || i > (int)instances.size()) profile.reset();
        else profile = instances[i - 1];
        refreshWorlds();
    }

    // Desde Modpacks ("Hostear"): cambia al perfil de esa instancia.
    void selectProfile(const std::optional<Instance>& inst) {
        if (server.running()) {
            log(tr("srv.stopbeforehost"));
            return;
        }
        profile = inst;
        refreshProfiles();
        refreshWorlds();
    }

    void openBackups() {
        fs::path dir = profileWorldsDir() / L"Respaldos";
        std::error_code ec;
        fs::create_directories(dir, ec);
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    fire_and_forget showNewWorld() {
        StackPanel p;
        p.Spacing(12);
        p.MinWidth(360);
        TextBox tName;
        tName.Header(box_value(tr("nw.name")));
        ComboBox cSize;
        cSize.Header(box_value(tr("nw.size")));
        cSize.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto t : {tr("world.size.small").c_str(), tr("world.size.medium").c_str(), tr("world.size.large").c_str()}) cSize.Items().Append(box_value(t));
        cSize.SelectedIndex(1);
        ComboBox cDiff;
        cDiff.Header(box_value(tr("nw.difficulty")));
        cDiff.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto t : {tr("world.mode.0").c_str(), tr("world.mode.1").c_str(), tr("world.mode.2").c_str(), tr("world.mode.3").c_str()}) cDiff.Items().Append(box_value(t));
        cDiff.SelectedIndex(1);
        TextBlock note;
        note.Text(tr("nw.note"));
        note.TextWrapping(TextWrapping::Wrap);
        note.Opacity(0.7);
        for (UIElement e : std::initializer_list<UIElement>{tName, cSize, cDiff, note}) p.Children().Append(e);

        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("srv.newworld") + (profile ? tr("nw.in") + profile->name : std::wstring())));
        d.Content(p);
        d.PrimaryButtonText(tr("nw.create"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;

        std::wstring name = trim(std::wstring(tName.Text()));
        if (name.empty()) {
            log(tr("nw.typename"));
            co_return;
        }
        fs::path file = profileWorldsDir() / (safeFolderName(name) + L".wld");
        std::error_code ec;
        if (fs::exists(file, ec)) {
            log(tr("nw.exists") + file.stem().wstring() + L".");
            co_return;
        }
        fs::create_directories(file.parent_path(), ec);
        ServerOptions opts;
        opts.world = file;
        opts.createWorld = true;
        opts.worldName = name;
        opts.worldSize = cSize.SelectedIndex() + 1;
        opts.difficulty = cDiff.SelectedIndex();
        cfg.lastWorld = file.stem().wstring();
        updateConfig([w = cfg.lastWorld](Config& c) { c.lastWorld = w; });
        startWith(opts);
    }

    // Modo IP directa: avisar si el Firewall de Windows no deja entrar al servidor desde fuera.
    void checkFirewall() {
        fs::path dotnet = fs::path(cfg.tmlPath) / L"dotnet" / L"dotnet.exe";
        int port = cfg.port;
        background([this, dotnet, port] {
            if (firewallAllowsInbound(dotnet)) return;
            ui([this, dotnet, port] {
                if (!fwBar) return;
                fwBar.Severity(InfoBarSeverity::Warning);
                fwBar.Title(tr("fw.title"));
                fwBar.Message(tr("fw.msg"));
                Button allow;
                allow.Content(box_value(tr("fw.allow")));
                allow.Click([this, dotnet, port](IInspectable const&, RoutedEventArgs const&) {
                    fwBar.Message(tr("fw.asking"));
                    background([this, dotnet, port] {
                        bool ok = addFirewallRule(dotnet, port);
                        ui([this, ok] {
                            fwBar.ActionButton(nullptr);
                            fwBar.Severity(ok ? InfoBarSeverity::Success : InfoBarSeverity::Error);
                            fwBar.Title(ok ? tr("fw.ok") : tr("fw.fail"));
                            fwBar.Message(ok ? tr("fw.okmsg") : tr("fw.failmsg"));
                        });
                    });
                });
                fwBar.ActionButton(allow);
                fwBar.IsOpen(true);
            });
        });
    }

    bool serverRunning() const { return server.running(); }
    // Encendido o todavia terminando (restaurando enabled.json, etc.).
    bool active() const { return server.running() || state != State::Stopped; }
    // saveDir: carpeta de la instancia (cuenta tambien su lado Servidor).
    bool hosting(const fs::path& saveDir) const {
        return server.running() && runningSaveDir && saveDirBelongsTo(*runningSaveDir, saveDir);
    }

    // Guarda y cierra el servidor; luego ejecuta fn (en el hilo de la interfaz).
    void requestStopThen(std::function<void()> fn) {
        if (!server.running()) {
            fn();
            return;
        }
        afterStop = std::move(fn);
        stopServer();
    }

};
