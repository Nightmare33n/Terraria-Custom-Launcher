#pragma once
// Pagina "Servidor": perfiles, mundos, control del servidor.

#include <chrono>
#include <deque>
#include <cmath>
#include <optional>

#include <set>
#include <tuple>

#include "ConsoleMirror.h"
#include "GameArt.h"
#include "GameFiles.h"
#include "Strings.h"
#include "Core.h"
#include "Instances.h"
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
    TextBlock playersText{nullptr};
    Dispatching::DispatcherQueueTimer eventTimer{nullptr};

    // Mensajes de la app (gris, con [app]).
    void log(const std::wstring& text) {
        ui([this, text]() { addConsoleLine(L"[app] " + text, LineKind::App); });
    }

    // Lineas reales de la ventana del servidor (llegan desde otro hilo).
    void onServerConsoleLine(const std::wstring& line) {
        ui([this, line]() {
            LineKind kind = classifyLine(line);
            addConsoleLine(line, kind);
            auto who = playerFromLine(line, kind);
            if (kind == LineKind::Join && who) {
                players.insert(*who);
                showEvent(InfoBarSeverity::Success, *who + L" entro al servidor");
            } else if (kind == LineKind::Leave && who) {
                players.erase(*who);
                showEvent(InfoBarSeverity::Warning, *who + L" salio del servidor");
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
        playersText.Text(L"Jugadores: " + std::to_wstring(players.size()) + (names.empty() ? L"" : L"  (" + names + L")"));
    }

    // Trabajo que bloquea (mandar comandos, esperar guardado) va fuera del hilo de la interfaz.
    void background(std::function<void()> fn) {
        runInBackground(std::move(fn), [this](const std::wstring& m) { log(L"Error: " + m); });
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
        if (consoleHistory.empty()) log(L"Listo. Elige un mundo y pulsa Iniciar servidor.");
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
        profileBox.Header(box_value(L"Perfil"));
        profileBox.HorizontalAlignment(HorizontalAlignment::Stretch);
        profileBox.SelectionChanged([this](IInspectable const&, SelectionChangedEventArgs const&) { onProfileChanged(); });
        g.Children().Append(profileBox);
        auto worldsTitle = heading(L"Mundos");
        Grid::SetRow(worldsTitle, 1);
        g.Children().Append(worldsTitle);

        worldList = ListView();
        worldList.SelectionMode(ListViewSelectionMode::Single);
        Grid::SetRow(worldList, 2);
        g.Children().Append(worldList);

        StackPanel buttons;
        buttons.Spacing(8);
        btnStart = makeButton(L"\uE768", L"Iniciar servidor", [this] { startServer(); }, true);
        btnStart.HorizontalAlignment(HorizontalAlignment::Stretch);
        auto btnBackup = makeButton(L"\uE81C", L"Respaldar", [this] { backupSelected(); });
        auto btnOpen = makeButton(L"\uE838", L"Abrir respaldos", [this] { openBackups(); });
        auto btnRefresh = makeButton(L"\uE72C", L"Actualizar", [this] { refreshWorlds(); });
        auto btnConfig = makeButton(L"\uE713", L"Configuracion", [this] { showConfig(); });

        auto btnNew = makeButton(L"\uE710", L"Mundo nuevo", [this] { showNewWorld(); });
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
                         GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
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
        StackPanel bars;
        bars.Spacing(8);
        bars.Children().Append(status);
        bars.Children().Append(eventBar);
        g.Children().Append(bars);

        // Acciones del servidor
        StackPanel actions;
        actions.Spacing(12);
        actions.Children().Append(heading(L"Servidor"));

        VariableSizedWrapGrid quick;
        quick.Orientation(Orientation::Horizontal);
        quick.ItemWidth(132);
        quick.ItemHeight(40);
        auto bSave = makeButton(L"\uE74E", L"Guardar", [this] { sendCommand(L"save", L"Guardando el mundo."); });
        auto bBackup = makeButton(L"\uE81C", L"Respaldo", [this] { backupRunning(); });
        auto bPlayers = makeButton(L"\uE716", L"Jugadores", [this] {
            sendCommand(L"playing", L"Lista de jugadores enviada a la ventana del servidor.");
        });
        auto bDay = makeButton(L"\uE706", L"Dia", [this] { sendCommand(L"dawn", L"Ahora es de dia."); });
        auto bNight = makeButton(L"\uE708", L"Noche", [this] { sendCommand(L"dusk", L"Ahora es de noche."); });
        auto bConsole = makeButton(L"\uE756", L"Ver consola", [this] { showServerConsole(); });
        auto bStop = makeButton(L"\uE71A", L"Parar", [this] { stopServer(); });
        for (auto const& b : {bSave, bBackup, bPlayers, bDay, bNight, bConsole, bStop}) {
            b.HorizontalAlignment(HorizontalAlignment::Stretch);
            b.Margin(ThicknessHelper::FromLengths(0, 0, 8, 8));
            quick.Children().Append(b);
        }
        actions.Children().Append(quick);

        txtSay = TextBox();
        txtSay.PlaceholderText(L"Mensaje para todos los jugadores");
        std::function<void()> say = [this] {
            auto msg = trim(std::wstring(txtSay.Text()));
            if (msg.empty()) return;
            txtSay.Text(L"");
            sendCommand(L"say " + msg, L"Mensaje: " + msg);
        };
        auto bSay = makeButton(L"\uE724", L"Decir", say);
        onEnter(txtSay, say);
        actions.Children().Append(inputRow(txtSay, {bSay}));

        txtPlayer = TextBox();
        txtPlayer.PlaceholderText(L"Nombre del jugador");
        auto bKick = makeButton(L"\uE8F8", L"Expulsar", [this] { playerCommand(L"kick", L"Expulsado: "); });
        auto bBan = makeButton(L"\uE733", L"Banear", [this] { confirmBan(); });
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
        head.Children().Append(heading(L"Consola"));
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
        txtCmd.PlaceholderText(L"Comando del servidor (help, playing, time, motd...)");
        std::function<void()> raw = [this] {
            auto c = trim(std::wstring(txtCmd.Text()));
            if (c.empty()) return;
            txtCmd.Text(L"");
            sendCommand(c, L"");  // la respuesta aparece sola en la consola
        };
        onEnter(txtCmd, raw);
        Grid::SetColumn(txtCmd, 1);
        prompt.Children().Append(txtCmd);
        auto bCmd = makeButton(L"\uE724", L"Enviar", raw);
        Grid::SetColumn(bCmd, 2);
        prompt.Children().Append(bCmd);
        Grid::SetRow(prompt, 2);
        con.Children().Append(prompt);

        auto conCard = card(con);
        Grid::SetRow(conCard, 2);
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
        std::wstring where = L"Puerto " + std::to_wstring(cfg.port);
        switch (s) {
            case State::Stopped:
                status.Severity(InfoBarSeverity::Informational);
                status.Title(L"Detenido");
                status.Message(L"Elige un mundo y pulsa Iniciar servidor.");
                break;
            case State::Loading:
                status.Severity(InfoBarSeverity::Warning);
                status.Title(L"Cargando...");
                status.Message(server.world().stem().wstring() + L"  -  cargando mods y mundo (1-2 min).");
                break;
            case State::Ready: {
                status.Severity(InfoBarSeverity::Success);
                status.Title(L"En linea");
                std::wstring how = cfg.connection == L"steam-friends"  ? L"Amigos: Steam > Unirse a la partida.  "
                                   : cfg.connection == L"steam-private" ? L"Invita a tus amigos desde Steam.  "
                                                                        : L"Amigos: tu IP publica, " + where + L".  ";
                status.Message(server.world().stem().wstring() + L"  -  " + how + L"Tu: IP 127.0.0.1, " + where + L".");
                break;
            }
            case State::Stopping:
                status.Severity(InfoBarSeverity::Warning);
                status.Title(L"Cerrando...");
                status.Message(L"Guardando el mundo y cerrando el servidor.");
                break;
        }
    }

    static std::wstring worldTags(const WorldInfo& w) {
        const char* size = w.width >= 8400 ? "world.size.large" : w.width >= 6400 ? "world.size.medium" : "world.size.small";
        std::wstring t = tr(size) + L" · " + tr(("world.mode." + std::to_string(w.gameMode)).c_str()) + L" · " +
                         tr(w.crimson ? "world.crimson" : "world.corruption");
        if (w.hardMode) t += L" · " + tr("world.hardmode");
        return t;
    }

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
        if (worlds.empty()) log(L"No hay mundos en este perfil. Usa Mundo nuevo para crear uno.");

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
            log(L"Primero elige un mundo de la lista.");
            return;
        }
        cfg.lastWorld = world.stem().wstring();
        saveConfig(cfg);
        // El respaldo de un mundo grande tarda: en segundo plano, y luego se arranca.
        setState(State::Loading);
        status.Title(L"Respaldando...");
        status.Message(L"Copiando " + world.stem().wstring() + L" a Respaldos antes de iniciar.");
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
            opts.saveDir = profile->dir;
            if (profile->incomplete)
                log(L"Ojo: a esta instancia le faltan mods (" + joinNames(profile->missingMods) + L"). Usa Reparar en Modpacks.");
        }
        runningSaveDir = opts.saveDir;

        // Si un mod falla al cargar, tModLoader desactiva mods y reescribe enabled.json,
        // lo que cambiaria tambien los mods de tu juego: se guarda y se repone al terminar.
        enabledBefore = readFile(enabledJsonPath(runningSaveDir));

        server.onLog = nullptr;  // la consola espejo ya muestra todo lo del servidor
        server.onConsoleLine = [this](const std::wstring& l) { onServerConsoleLine(l); };
        players.clear();
        updatePlayers();
        server.onStarted = [this] {
            ui([this] {
                setState(State::Ready);
                log(L"Servidor listo: ya se puede entrar.");
            });
        };
        server.onExited = [this] { ui([this] { serverExited(); }); };

        if (!server.start(cfg, opts)) {
            setState(State::Stopped);
            return;
        }
        setState(State::Loading);
        log(L"Iniciando " + opts.world.stem().wstring() + (profile ? L" (" + profile->name + L")" : std::wstring()) + L". La consola del servidor queda minimizada en la barra de tareas.");

        if (cfg.autosaveMinutes > 0) {
            autosaveTimer = queue.CreateTimer();
            autosaveTimer.Interval(std::chrono::minutes(cfg.autosaveMinutes));
            autosaveTimer.Tick([this](auto&&, auto&&) {
                if (state == State::Ready) sendCommand(L"save", L"Autoguardado.");
            });
            autosaveTimer.Start();
        }
    }

    void serverExited() {
        if (autosaveTimer) autosaveTimer.Stop();
        server.cleanup();
        players.clear();
        updatePlayers();
        if (!enabledBefore.empty() && readFile(enabledJsonPath(runningSaveDir)) != enabledBefore) {
            writeFile(enabledJsonPath(runningSaveDir), enabledBefore);
            log(L"El servidor cambio tu lista de mods activados (algun mod fallo al cargar); la deje como estaba.");
        }
        setState(State::Stopped);
        log(L"El servidor se cerro.");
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
            log(L"Escribe el nombre del jugador.");
            return;
        }
        sendCommand(cmd + L" " + name, note + name);
    }

    fire_and_forget confirmBan() {
        auto name = trim(std::wstring(txtPlayer.Text()));
        if (name.empty()) {
            log(L"Escribe el nombre del jugador.");
            co_return;
        }
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"Banear a " + name));
        d.Content(box_value(L"No podra volver a entrar a este servidor. Para quitar el ban hay que editar banlist.txt en la carpeta de tModLoader."));
        d.PrimaryButtonText(L"Banear");
        d.CloseButtonText(L"Cancelar");
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) == ContentDialogResult::Primary) playerCommand(L"ban", L"Baneado: ");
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
            log(L"Primero elige un mundo de la lista.");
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
        log(L"Guardando y cerrando el servidor...");
        background([this] {
            server.send(L"exit");
            if (!server.waitExit(240000)) ui([this] { askForceKill(); });
        });
    }

    fire_and_forget askForceKill() {
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"El servidor no responde"));
        d.Content(box_value(L"Lleva 4 minutos sin cerrarse. Si lo fuerzas, se pierde lo que no se haya guardado. Revisa la ventana del servidor antes."));
        d.PrimaryButtonText(L"Forzar cierre");
        d.CloseButtonText(L"Seguir esperando");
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
            log(L"No encontre la ventana del servidor; buscala en la barra de tareas.");
        }
    }

    fire_and_forget showConfig() {
        StackPanel p;
        p.Spacing(12);
        p.MinWidth(380);

        auto numberBox = [](const wchar_t* header, int value, int min, int max) {
            NumberBox n;
            n.Header(box_value(header));
            n.Value(value);
            n.Minimum(min);
            n.Maximum(max);
            n.SpinButtonPlacementMode(NumberBoxSpinButtonPlacementMode::Compact);
            return n;
        };
        auto nPort = numberBox(L"Puerto", cfg.port, 1, 65535);
        auto nPlayers = numberBox(L"Maximo de jugadores", cfg.maxPlayers, 1, 255);
        auto nAutosave = numberBox(L"Autoguardado cada (minutos, 0 = apagado)", cfg.autosaveMinutes, 0, 240);
        auto nBackups = numberBox(L"Respaldos a guardar por mundo", cfg.keepBackups, 1, 100);

        TextBox tPass;
        tPass.Header(box_value(L"Contrasena (vacio = sin contrasena)"));
        tPass.Text(cfg.password);

        ComboBox cLobby;
        cLobby.Header(box_value(L"Conexion"));
        cLobby.HorizontalAlignment(HorizontalAlignment::Stretch);
        const wchar_t* lobbies[] = {L"steam-friends", L"steam-private", L"ip"};
        const wchar_t* lobbyNames[] = {L"Steam: tus amigos pueden unirse (sin abrir puertos)",
                                       L"Steam: privado, solo invitados (sin abrir puertos)",
                                       L"IP directa (puede requerir abrir el puerto)"};
        for (int i = 0; i < 3; i++) {
            cLobby.Items().Append(box_value(lobbyNames[i]));
            if (cfg.connection == lobbies[i]) cLobby.SelectedIndex(i);
        }

        TextBox tPath;
        tPath.Header(box_value(L"Carpeta de tModLoader"));
        tPath.Text(cfg.tmlPath);

        ToggleSwitch tPrio;
        tPrio.Header(box_value(L"Prioridad alta para el servidor"));
        tPrio.IsOn(cfg.highPriority);

        for (UIElement e : std::initializer_list<UIElement>{cLobby, nPort, nPlayers, tPass, tPrio, nAutosave, nBackups, tPath})
            p.Children().Append(e);

        ScrollViewer sv;
        sv.Content(p);

        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"Configuracion"));
        d.Content(sv);
        d.PrimaryButtonText(L"Guardar");
        d.CloseButtonText(L"Cancelar");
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
        saveConfig(cfg);
        log(L"Configuracion guardada.");
        setState(state);
    }

    // ------------------------------------------------------------ perfiles

    static std::wstring joinNames(const std::vector<std::wstring>& v) {
        std::wstring out;
        for (auto& x : v) out += (out.empty() ? L"" : L", ") + x;
        return out;
    }

    fs::path profileWorldsDir() const { return profile ? profile->dir / L"Worlds" : worldsDir(); }

    void refreshProfiles() {
        instances = listInstances();
        loadingProfiles = true;
        profileBox.Items().Clear();
        profileBox.Items().Append(box_value(L"Mi tModLoader"));
        int select = 0;
        for (size_t i = 0; i < instances.size(); i++) {
            profileBox.Items().Append(box_value(instances[i].name + (instances[i].incomplete ? L"  (incompleta)" : L"")));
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
            log(L"Para hostear otra instancia primero para el servidor actual.");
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
        tName.Header(box_value(L"Nombre del mundo"));
        ComboBox cSize;
        cSize.Header(box_value(L"Tamano"));
        cSize.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto t : {L"Pequeno", L"Mediano", L"Grande"}) cSize.Items().Append(box_value(t));
        cSize.SelectedIndex(1);
        ComboBox cDiff;
        cDiff.Header(box_value(L"Dificultad"));
        cDiff.HorizontalAlignment(HorizontalAlignment::Stretch);
        for (auto t : {L"Clasico", L"Experto", L"Maestro", L"Viaje"}) cDiff.Items().Append(box_value(t));
        cDiff.SelectedIndex(1);
        TextBlock note;
        note.Text(L"Se crea al iniciar el servidor (con muchos mods puede tardar varios minutos).");
        note.TextWrapping(TextWrapping::Wrap);
        note.Opacity(0.7);
        for (UIElement e : std::initializer_list<UIElement>{tName, cSize, cDiff, note}) p.Children().Append(e);

        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"Mundo nuevo" + (profile ? L" en " + profile->name : std::wstring())));
        d.Content(p);
        d.PrimaryButtonText(L"Crear e iniciar servidor");
        d.CloseButtonText(L"Cancelar");
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;

        std::wstring name = trim(std::wstring(tName.Text()));
        if (name.empty()) {
            log(L"Escribe un nombre para el mundo.");
            co_return;
        }
        fs::path file = profileWorldsDir() / (safeFolderName(name) + L".wld");
        std::error_code ec;
        if (fs::exists(file, ec)) {
            log(L"Ya existe un mundo llamado " + file.stem().wstring() + L".");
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
        saveConfig(cfg);
        startWith(opts);
    }

    bool serverRunning() const { return server.running(); }
    // Encendido o todavia terminando (restaurando enabled.json, etc.).
    bool active() const { return server.running() || state != State::Stopped; }
    bool hosting(const fs::path& saveDir) const { return server.running() && runningSaveDir && *runningSaveDir == saveDir; }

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
