#pragma once
// Pagina "Instancias" (antes "Modpacks"): el perfil Principal y cada instancia con su lado Cliente
// (jugar, personajes, mundos) y su lado Servidor (mods propios, mundos compartidos); importar/exportar .tmpack.

#include <shobjidl.h>

#include <algorithm>
#include <functional>
#include <thread>
#include <tuple>

#include "Core.h"
#include "Instances.h"
#include "GameArt.h"
#include "GameFiles.h"
#include "Launch.h"
#include "Strings.h"
#include "SteamCmd.h"
#include "UiHelpers.h"

// Dialogo de archivos de Windows (funciona en apps sin paquete).
inline std::optional<fs::path> pickTmpack(HWND owner, bool save, const std::wstring& defaultName = L"") {
    winrt::com_ptr<IFileDialog> dlg;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dlg.put()))))
        return std::nullopt;
    COMDLG_FILTERSPEC types[] = {{tr("mp.filetype").c_str(), L"*.tmpack"}};
    dlg->SetFileTypes(1, types);
    dlg->SetDefaultExtension(L"tmpack");
    if (save && !defaultName.empty()) dlg->SetFileName(defaultName.c_str());
    if (FAILED(dlg->Show(owner))) return std::nullopt;
    winrt::com_ptr<IShellItem> item;
    if (FAILED(dlg->GetResult(item.put()))) return std::nullopt;
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return std::nullopt;
    fs::path p = path;
    CoTaskMemFree(path);
    return p;
}

struct ModpacksPage {
    std::function<void(const std::optional<Instance>&)> onHost;  // nullopt = perfil Principal
    std::function<void()> onInstancesChanged;
    std::function<bool(const fs::path&)> isHosting;  // la pagina Servidor tiene esa instancia en marcha

    Dispatching::DispatcherQueue queue{nullptr};
    Grid root{nullptr};
    StackPanel list{nullptr};
    InfoBar status{nullptr};
    ProgressBar progress{nullptr};
    std::vector<Control> topActions;  // Importar / Crear
    std::vector<Control> actions;     // se desactivan mientras hay un trabajo en curso
    bool busy = false;
    std::vector<fs::path> queuedImports;  // archivos abiertos mientras habia otro trabajo
    Button cancelButton{nullptr};

    void ui(std::function<void()> fn) {
        queue.TryEnqueue([fn]() { fn(); });
    }

    UIElement build(Dispatching::DispatcherQueue const& q, Window const&) {
        queue = q;
        root = Grid();
        root.Padding(ThicknessHelper::FromLengths(20, 4, 20, 20));
        root.RowSpacing(16);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                         GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
            RowDefinition r;
            r.Height(len);
            root.RowDefinitions().Append(r);
        }

        // Encabezado + acciones
        Grid top;
        ColumnDefinition c0;
        c0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        ColumnDefinition c1;
        c1.Width(GridLengthHelper::Auto());
        top.ColumnDefinitions().Append(c0);
        top.ColumnDefinitions().Append(c1);
        StackPanel titles;
        titles.Spacing(4);
        TextBlock title;
        title.Text(tr("inst.title"));
        if (auto st = resource<Style>(L"TitleTextBlockStyle")) title.Style(st);
        TextBlock sub;
        sub.Text(tr("inst.subtitle"));
        sub.Opacity(0.7);
        sub.TextWrapping(TextWrapping::Wrap);
        sub.Margin(ThicknessHelper::FromLengths(0, 0, 12, 0));
        titles.Children().Append(title);
        titles.Children().Append(sub);
        top.Children().Append(titles);
        StackPanel buttons;
        buttons.Orientation(Orientation::Horizontal);
        buttons.Spacing(8);
        buttons.VerticalAlignment(VerticalAlignment::Center);
        auto bImport = makeButton(L"", tr("mp.import"), [this] { importPicked(); }, true);
        auto bCreate = makeButton(L"", tr("mp.create"), [this] { createFromMyMods(); });
        buttons.Children().Append(bImport);
        buttons.Children().Append(bCreate);
        Grid::SetColumn(buttons, 1);
        top.Children().Append(buttons);
        root.Children().Append(top);
        topActions = {bImport, bCreate};
        actions = topActions;

        // Progreso
        StackPanel prog;
        prog.Spacing(6);
        status = InfoBar();
        status.IsClosable(true);
        status.IsOpen(false);
        progress = ProgressBar();
        progress.Minimum(0);
        progress.Maximum(1);
        progress.Visibility(Visibility::Collapsed);
        cancelButton = makeButton(L"\uE711", tr("mp.canceldl"), [this] {
            cancelDownloads();
            status.Message(tr("mp.cancelling"));
        });
        cancelButton.Visibility(Visibility::Collapsed);
        prog.Children().Append(status);
        prog.Children().Append(progress);
        prog.Children().Append(cancelButton);
        Grid::SetRow(prog, 1);
        root.Children().Append(prog);

        // Lista de instancias
        ScrollViewer sv;
        list = StackPanel();
        list.Spacing(12);
        sv.Content(list);
        Grid::SetRow(sv, 2);
        root.Children().Append(sv);

        refresh();
        return root;
    }

    // ------------------------------------------------------------ estado / progreso

    void showStatus(InfoBarSeverity sev, const std::wstring& title, const std::wstring& msg) {
        status.Severity(sev);
        status.Title(title);
        status.Message(msg);
        status.IsOpen(true);
    }

    void setBusy(bool b) {
        busy = b;
        for (auto& c : actions) c.IsEnabled(!b);
        progress.Visibility(b ? Visibility::Visible : Visibility::Collapsed);
        cancelButton.Visibility(b ? Visibility::Visible : Visibility::Collapsed);
        progress.Value(0);
        if (!b) {
            refresh();
            if (!queuedImports.empty()) {
                fs::path next = queuedImports.front();
                queuedImports.erase(queuedImports.begin());
                importFile(next);
            }
        }
    }

    // Error en un trabajo de fondo: terminar el estado "ocupado" y mostrarlo.
    std::function<void(const std::wstring&)> bgError() {
        return [this](const std::wstring& msg) {
            ui([this, msg] {
                setBusy(false);
                showStatus(InfoBarSeverity::Error, tr("mp.failed"), msg);
            });
        };
    }

    Progress progressCallback() {
        return [this](double f, const std::wstring& detail) {
            ui([this, f, detail] {
                progress.Value(f);
                status.Message(detail);
            });
        };
    }

    // ------------------------------------------------------------ lista

    void refresh() {
        if (!list) return;
        list.Children().Clear();
        actions = topActions;
        list.Children().Append(mainCard());
        auto instances = listInstances();
        if (instances.empty()) {
            TextBlock empty;
            empty.Text(tr("mp.empty"));
            empty.Opacity(0.7);
            empty.TextWrapping(TextWrapping::Wrap);
            list.Children().Append(card(empty));
            return;
        }
        for (auto& inst : instances) list.Children().Append(instanceCard(inst));
        for (auto& c : actions) c.IsEnabled(!busy);  // si se rehace la lista durante un trabajo
    }

    UIElement instanceCard(const Instance& inst) {
        StackPanel p;
        p.Spacing(8);
        TextBlock name;
        name.Text(inst.name);
        if (auto st = resource<Style>(L"SubtitleTextBlockStyle")) name.Style(st);
        p.Children().Append(name);

        int embedded = 0;
        for (auto& m : inst.manifest.mods) embedded += m.source == L"embedded";
        TextBlock info;
        info.Text(std::to_wstring(inst.manifest.mods.size()) + tr("mp.mods") + std::to_wstring(embedded) +
                  tr("mp.embedded") + inst.manifest.tmlVersion + tr("mp.created") +
                  inst.manifest.createdAt.substr(0, 10) + L"  -  " + sizeText(inst.sizeBytes));
        info.Opacity(0.7);
        p.Children().Append(info);

        if (inst.incomplete) {
            TextBlock warn;
            std::wstring missing;
            for (auto& m : inst.missingMods) missing += (missing.empty() ? L"" : L", ") + m;
            warn.Text(tr("mp.incomplete") + missing + tr("mp.userepair"));
            warn.Foreground(resource<Media::Brush>(L"SystemFillColorCriticalBrush"));
            warn.TextWrapping(TextWrapping::Wrap);
            p.Children().Append(warn);
        }

        Instance copy = inst;
        // Cliente: el juego de esta instancia (mods, personajes, mundos).
        auto worldsN = listWorldsIn(inst.dir / L"Worlds").size();
        auto playersN = playersIn(inst.dir).size();
        auto bPlay = makeButton(L"\uE768", tr("mp.play"), [this, copy] { play(copy); }, true);
        auto bPlayers = makeButton(L"\uE77B", trf("cli.playersn", {std::to_wstring(playersN)}),
                                   [this, copy] { showPlayers(copy); });
        auto bWorlds = makeButton(L"\uE909", trf("cli.worldsn", {std::to_wstring(worldsN)}),
                                  [this, copy] { showWorlds(copy.name, copy.dir / L"Worlds"); });
        auto bFolder = makeButton(L"\uE838", tr("mp.folder"), [copy] { openFolder(copy.dir); });
        auto bConfigs = makeButton(L"\uE713", tr("cli.modconfigs"), [copy] { openFolder(copy.dir / L"ModConfigs"); });
        p.Children().Append(section(tr("cli.client"),
                                    trf("cli.clientinfo", {std::to_wstring(countModsIn(inst.dir / L"Mods")),
                                                           std::to_wstring(worldsN), std::to_wstring(playersN)}),
                                    {bPlay, bPlayers, bWorlds, bFolder, bConfigs}));
        for (auto const& b : {bPlay, bPlayers}) actions.push_back(b);

        // Servidor: mods propios; los mundos son los del cliente (union Servidor\Worlds).
        auto bHost = makeButton(L"\uE968", tr("mp.host"), [this, copy] {
            if (onHost) onHost(copy);
        });
        if (hasServerSide(inst)) {
            fs::path srv = serverSaveDir(inst);
            auto bSrvMods = makeButton(L"\uE838", tr("inst.srvmods"), [srv] { openFolder(srv / L"Mods"); });
            auto bSrvConfigs = makeButton(L"\uE713", tr("cli.modconfigs"), [srv] { openFolder(srv / L"ModConfigs"); });
            auto bSrvDelete = makeButton(L"\uE74D", tr("inst.srvdelete"), [this, copy] { confirmDeleteServer(copy); });
            p.Children().Append(section(tr("inst.server"),
                                        trf("inst.srvinfo", {std::to_wstring(countModsIn(srv / L"Mods")),
                                                             std::to_wstring(worldsN)}),
                                        {bHost, bSrvMods, bSrvConfigs, bSrvDelete}));
            for (auto const& b : {bHost, bSrvDelete}) actions.push_back(b);
        } else {
            auto bSrvCreate = makeButton(L"\uE710", tr("inst.srvcreate"), [this, copy] { createServer(copy); });
            p.Children().Append(section(tr("inst.server"), tr("inst.nosrv"), {bHost, bSrvCreate}));
            for (auto const& b : {bHost, bSrvCreate}) actions.push_back(b);
        }

        // Modpack
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        auto bExport = makeButton(L"\uEDE1", tr("mp.export"), [this, copy] { exportOne(copy); });
        auto bDelete = makeButton(L"\uE74D", tr("mp.delete"), [this, copy] { confirmDelete(copy); });
        row.Children().Append(bExport);
        if (inst.incomplete) {
            auto bRepair = makeButton(L"\uE90F", tr("mp.repair"), [this, copy] { repair(copy); });
            row.Children().Append(bRepair);
            actions.push_back(bRepair);
        }
        row.Children().Append(bDelete);
        for (auto const& b : {bExport, bDelete}) actions.push_back(b);
        p.Children().Append(row);
        return card(p);
    }

    // Titulo pequeno + linea de detalle + fila de botones (una parte de la tarjeta).
    static UIElement section(const std::wstring& title, const std::wstring& detail, std::vector<Button> const& buttons) {
        StackPanel s;
        s.Spacing(6);
        TextBlock t;
        t.Text(title);
        t.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
        s.Children().Append(t);
        if (!detail.empty()) {
            TextBlock d;
            d.Text(detail);
            d.Opacity(0.7);
            d.TextWrapping(TextWrapping::Wrap);
            s.Children().Append(d);
        }
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        for (auto const& b : buttons) row.Children().Append(b);
        ScrollViewer sv;  // si la ventana es estrecha, los botones se desplazan en vez de cortarse
        sv.HorizontalScrollBarVisibility(ScrollBarVisibility::Auto);
        sv.VerticalScrollBarVisibility(ScrollBarVisibility::Disabled);
        sv.HorizontalScrollMode(ScrollMode::Auto);
        sv.VerticalScrollMode(ScrollMode::Disabled);
        sv.Content(row);
        s.Children().Append(sv);
        return s;
    }

    static void openFolder(const fs::path& dir) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    // Perfil Principal: el tModLoader normal (Steam, Workshop, Documentos\My Games).
    UIElement mainCard() {
        StackPanel p;
        p.Spacing(8);
        TextBlock name;
        name.Text(tr("srv.myprofile"));
        if (auto st = resource<Style>(L"SubtitleTextBlockStyle")) name.Style(st);
        p.Children().Append(name);
        fs::path saveDir = worldsDir().parent_path();
        auto worldsN = listWorlds().size();
        auto playersN = mainPlayers().size();
        auto bPlay = makeButton(L"\uE768", tr("mp.play"), [this] { playMain(); }, true);
        auto bPlayers = makeButton(L"\uE77B", trf("cli.playersn", {std::to_wstring(playersN)}),
                                   [this] { showPlayers(std::nullopt); });
        auto bWorlds = makeButton(L"\uE909", trf("cli.worldsn", {std::to_wstring(worldsN)}),
                                  [this] { showWorlds(tr("srv.myprofile"), worldsDir()); });
        auto bFolder = makeButton(L"\uE838", tr("mp.folder"), [saveDir] { openFolder(saveDir); });
        auto bConfigs = makeButton(L"\uE713", tr("cli.modconfigs"), [saveDir] { openFolder(saveDir / L"ModConfigs"); });
        auto bHost = makeButton(L"\uE968", tr("mp.host"), [this] {
            if (onHost) onHost(std::nullopt);
        });
        p.Children().Append(section(tr("cli.client"),
                                    trf("cli.maininfo", {std::to_wstring(worldsN), std::to_wstring(playersN)}),
                                    {bPlay, bPlayers, bWorlds, bFolder, bConfigs}));
        p.Children().Append(section(tr("inst.server"), tr("inst.mainsrv"), {bHost}));
        return card(p);
    }

    static std::wstring sizeText(uint64_t bytes) {
        wchar_t buf[32];
        if (bytes >= (1ull << 30)) swprintf(buf, 32, L"%.1f GB", bytes / 1073741824.0);
        else if (bytes >= (1ull << 20)) swprintf(buf, 32, L"%.0f MB", bytes / 1048576.0);
        else swprintf(buf, 32, L"%.0f KB", bytes / 1024.0);
        return buf;
    }

    // ------------------------------------------------------------ importar

    void importPicked() {
        if (busy) return;
        if (auto f = pickTmpack(GetActiveWindow(), false)) importFile(*f);
    }

    void importFile(const fs::path& file, std::optional<ExistingAction> action = std::nullopt) {
        if (busy) {
            // Otro trabajo en curso: queda en cola y se importa al terminar.
            queuedImports.push_back(file);
            showStatus(InfoBarSeverity::Informational, tr("mp.queued") + file.filename().wstring(),
                       tr("mp.queuedmsg"));
            return;
        }
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, tr("mp.importing") + file.filename().wstring(), tr("mp.starting"));
        auto cb = progressCallback();
        runInBackground([this, file, action, cb] {
            std::wstring err;
            auto r = importPack(file, action, cb, &err);
            ui([this, file, r, err] { importFinished(file, r, err); });
        }, bgError());
    }

    fire_and_forget importFinished(fs::path file, std::optional<ImportReport> r, std::wstring err) {
        setBusy(false);
        if (!r && err == L"EXISTE") {
            ContentDialog d;
            d.XamlRoot(root.XamlRoot());
            d.Title(box_value(tr("mp.exists.title")));
            d.Content(box_value(tr("mp.exists.msg")));
            d.PrimaryButtonText(tr("common.update"));
            d.SecondaryButtonText(tr("mp.replace"));
            d.CloseButtonText(tr("common.cancel"));
            d.DefaultButton(ContentDialogButton::Primary);
            auto res = co_await showDialog(d);
            if (res == ContentDialogResult::Primary) importFile(file, ExistingAction::Update);
            else if (res == ContentDialogResult::Secondary) importFile(file, ExistingAction::Replace);
            else showStatus(InfoBarSeverity::Informational, tr("mp.importcancel"), tr("mp.nochange"));
            co_return;
        }
        if (!r && err == L"EN_USO") {
            showStatus(InfoBarSeverity::Warning, tr("mp.inuse.title"),
                       tr("mp.inuse.import"));
            co_return;
        }
        if (!r) {
            showStatus(InfoBarSeverity::Error, tr("mp.importfail"), err);
            co_return;
        }
        if (onInstancesChanged) onInstancesChanged();
        std::wstring msg;
        if (!r->incompatible.empty())
            msg += tr("mp.incompat") + joinList(r->incompatible) +
                   tr("mp.updatetml");
        std::vector<std::wstring> notDownloaded;
        for (auto& n : r->instance.missingMods)
            if (std::find(r->incompatible.begin(), r->incompatible.end(), n) == r->incompatible.end()) notDownloaded.push_back(n);
        if (!notDownloaded.empty()) msg += tr("mp.missing") + joinList(notDownloaded) + tr("mp.userepair2");
        if (!r->changedVersions.empty())
            msg += tr("mp.changed") +
                   joinList(r->changedVersions) + L". ";
        if (r->tmlMismatch && !r->instance.manifest.tmlVersion.empty())
            msg += tr("mp.tmlwas") + r->instance.manifest.tmlVersion +
                   tr("mp.tmldiff");
        bool clean = msg.empty();
        showStatus(clean ? InfoBarSeverity::Success : InfoBarSeverity::Warning,
                   tr("mp.installed") + r->instance.name, clean ? tr("mp.readytoplay") : msg);
    }

    static std::wstring joinList(const std::vector<std::wstring>& v) {
        std::wstring out;
        for (auto& x : v) out += (out.empty() ? L"" : L", ") + x;
        return out;
    }

    // ------------------------------------------------------------ crear / exportar

    fire_and_forget createFromMyMods() {
        if (busy) co_return;
        TextBox tName;
        tName.Header(box_value(tr("mp.packname")));
        tName.Text(tr("mp.mymods"));
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("mp.createtitle")));
        d.Content(tName);
        d.PrimaryButtonText(tr("mp.choosewhere"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        std::wstring name = trim(std::wstring(tName.Text()));
        if (name.empty()) name = tr("mp.mymods");
        auto file = pickTmpack(GetActiveWindow(), true, safeFolderName(name) + L".tmpack");
        if (!file) co_return;

        setBusy(true);
        showStatus(InfoBarSeverity::Informational, tr("mp.creating") + file->filename().wstring(), tr("mp.starting"));
        auto cb = progressCallback();
        fs::path out = *file;
        runInBackground([this, name, out, cb] {
            std::wstring err;
            bool ok = exportPack(name, out, cb, &err);
            ui([this, ok, out, err] { exportFinished(ok, out, err); });
        }, bgError());
    }

    void exportOne(const Instance& inst) {
        if (busy) return;
        auto file = pickTmpack(GetActiveWindow(), true, safeFolderName(inst.name) + L".tmpack");
        if (!file) return;
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, tr("mp.exporting") + inst.name, tr("mp.compressing"));
        fs::path out = *file;
        runInBackground([this, inst, out] {
            std::wstring err;
            bool ok = exportInstance(inst, out, &err);
            ui([this, ok, out, err] { exportFinished(ok, out, err); });
        }, bgError());
    }

    void exportFinished(bool ok, const fs::path& out, const std::wstring& err) {
        setBusy(false);
        if (!ok) {
            showStatus(InfoBarSeverity::Error, tr("mp.createfail"), err);
            return;
        }
        std::error_code ec;
        double mb = fs::file_size(out, ec) / 1048576.0;
        wchar_t size[32];
        swprintf(size, 32, L"%.1f MB", mb);
        showStatus(InfoBarSeverity::Success, tr("mp.createdok") + std::wstring(size) + L")",
                   out.wstring() + tr("mp.sendit"));
        std::wstring args = L"/select,\"" + out.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }

    // ------------------------------------------------------------ jugar / reparar / personajes / borrar

    bool inUse(const Instance& inst) {
        if ((isHosting && isHosting(inst.dir)) || instanceInUse(inst)) {
            showStatus(InfoBarSeverity::Warning, inst.name + tr("mp.inuse"),
                       tr("mp.inuse.msg"));
            return true;
        }
        return false;
    }

    void play(const Instance& inst) {
        if (busy) return;
        std::wstring err;
        if (launchClient(loadConfig(), inst, &err))
            showStatus(InfoBarSeverity::Success, tr("mp.opening"), tr("mp.instance") + inst.name + tr("mp.loadingmods"));
        else
            showStatus(InfoBarSeverity::Error, tr("mp.playfail"), err);
    }

    void repair(const Instance& inst) {
        if (busy || inUse(inst)) return;
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, tr("mp.repairing") + inst.name, tr("mp.downloadingmissing"));
        auto cb = progressCallback();
        runInBackground([this, inst, cb] {
            auto r = repairInstance(inst, cb);
            ui([this, r] {
                setBusy(false);
                if (onInstancesChanged) onInstancesChanged();
                if (r.instance.incomplete)
                    showStatus(InfoBarSeverity::Warning, tr("mp.stillmissing"), joinList(r.instance.missingMods));
                else
                    showStatus(InfoBarSeverity::Success, tr("mp.repaired"), r.instance.name + tr("mp.complete"));
            });
        }, bgError());
    }

    // Lista de personajes con retrato (se dibujan en segundo plano).
    ListView playerList(const std::vector<fs::path>& players, bool selectable) {
        ListView lv;
        lv.SelectionMode(selectable ? ListViewSelectionMode::Multiple : ListViewSelectionMode::None);
        lv.MaxHeight(420);
        std::vector<std::tuple<fs::path, Border, TextBlock, TextBlock>> pending;
        for (auto& p : players) {
            Grid item;
            item.ColumnSpacing(12);
            item.Padding(ThicknessHelper::FromLengths(0, 4, 0, 4));
            ColumnDefinition c0;
            c0.Width(GridLengthHelper::FromPixels(60));
            ColumnDefinition c1;
            c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            item.ColumnDefinitions().Append(c0);
            item.ColumnDefinitions().Append(c1);
            Border portrait;  // se llena al cargar
            portrait.Width(60);
            portrait.Height(81);
            item.Children().Append(portrait);
            StackPanel texts;
            texts.VerticalAlignment(VerticalAlignment::Center);
            TextBlock name;
            name.Text(p.stem().wstring());
            name.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
            TextBlock detail;
            detail.FontSize(12);
            detail.Opacity(0.8);
            texts.Children().Append(name);
            texts.Children().Append(detail);
            Grid::SetColumn(texts, 1);
            item.Children().Append(texts);
            lv.Items().Append(item);
            pending.emplace_back(p, portrait, name, detail);
        }
        runInBackground(
            [this, pending] {
                for (auto& [file, portrait, name, detail] : pending) {
                    auto info = readPlayerInfo(file);
                    if (!info) continue;
                    // clave de cache: archivo + fecha (si cambia el personaje, se vuelve a dibujar)
                    std::error_code ec;
                    auto stamp = fs::last_write_time(file, ec).time_since_epoch().count();
                    auto png = cachedPng(L"player-" + file.stem().wstring() + L"-" + std::to_wstring(stamp), renderPlayerPortrait(*info, 2));
                    PlayerInfo pi = *info;
                    ui([portrait, name, detail, pi, png] {
                        name.Text(pi.name);
                        detail.Text(tr(("player.diff." + std::to_string(pi.difficulty)).c_str()) + L" · " +
                                    trf("player.hours", {std::to_wstring(pi.playTimeTicks / 36000000000LL)}));
                        if (png) portrait.Child(pngImage(*png));
                    });
                }
            },
            nullptr);
        return lv;
    }

    fire_and_forget copyPlayers(Instance inst) {
        auto players = mainPlayers();
        if (players.empty()) {
            showStatus(InfoBarSeverity::Informational, tr("mp.noplayers"), tr("mp.noplayersmsg"));
            co_return;
        }
        ListView lv = playerList(players, true);
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("mp.copyto") + inst.name));
        d.Content(lv);
        d.PrimaryButtonText(tr("mp.copy"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        int copied = 0;
        for (auto const& range : lv.SelectedRanges())
            for (int i = range.FirstIndex(); i <= range.LastIndex(); i++)
                if (i >= 0 && i < (int)players.size() && copyPlayerToInstance(players[i], inst)) copied++;
        showStatus(InfoBarSeverity::Success, tr("mp.copied"), std::to_wstring(copied) + tr("mp.copiedn") + inst.name + tr("mp.originalsafe"));
        refresh();
    }

    fire_and_forget confirmDelete(Instance inst) {
        if (busy || inUse(inst)) co_return;
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(tr("mp.deletewho") + inst.name));
        d.Content(box_value(tr("mp.deletemsg")));
        d.PrimaryButtonText(tr("mp.delete"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        if (deleteInstance(inst)) showStatus(InfoBarSeverity::Success, tr("mp.deleted"), inst.name);
        else showStatus(InfoBarSeverity::Error, tr("mp.deletefail"), tr("mp.deletefailmsg"));
        refresh();
        if (onInstancesChanged) onInstancesChanged();
    }

    // ------------------------------------------------------------ cliente: jugar Principal / personajes / mundos

    // Principal: el tModLoader de siempre (Mods + Workshop), abierto directo. Desde el boton de Steam no se
    // puede con el servidor en modo lobby encendido: Steam cree que tModLoader ya esta abierto.
    void playMain() {
        if (busy) return;
        std::wstring err;
        if (launchMainClient(loadConfig(), &err)) showStatus(InfoBarSeverity::Success, tr("mp.opening"), tr("cli.mainopening"));
        else showStatus(InfoBarSeverity::Error, tr("mp.playfail"), err);
    }

    fire_and_forget showPlayers(std::optional<Instance> inst) {
        auto players = inst ? playersIn(inst->dir) : mainPlayers();
        fs::path saveDir = inst ? inst->dir : worldsDir().parent_path();
        UIElement content{nullptr};
        if (players.empty()) {
            TextBlock t;
            t.Text(inst ? tr("cli.noplayers") : tr("mp.noplayersmsg"));
            t.TextWrapping(TextWrapping::Wrap);
            content = t;
        } else {
            content = playerList(players, false);
        }
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(trf("cli.playersof", {inst ? inst->name : tr("srv.myprofile")})));
        d.Content(content);
        if (inst) d.PrimaryButtonText(tr("cli.copyfrommain"));
        d.SecondaryButtonText(tr("mp.folder"));
        d.CloseButtonText(tr("common.close"));
        d.DefaultButton(ContentDialogButton::Close);
        auto res = co_await showDialog(d);
        if (res == ContentDialogResult::Primary && inst) copyPlayers(*inst);
        else if (res == ContentDialogResult::Secondary) openFolder(saveDir / L"Players");
    }

    fire_and_forget showWorlds(std::wstring who, fs::path dir) {
        auto worlds = listWorldsIn(dir);
        StackPanel p;
        p.Spacing(10);
        p.MinWidth(360);
        if (worlds.empty()) {
            TextBlock t;
            t.Text(tr("cli.noworlds"));
            t.Opacity(0.7);
            p.Children().Append(t);
        }
        // Igual que la lista de mundos del servidor: icono del juego, tamaño/dificultad y fecha.
        std::vector<std::tuple<fs::path, Border, TextBlock, TextBlock>> pending;
        for (auto& w : worlds) {
            Grid item;
            item.ColumnSpacing(12);
            ColumnDefinition c0;
            c0.Width(GridLengthHelper::FromPixels(48));
            ColumnDefinition c1;
            c1.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
            item.ColumnDefinitions().Append(c0);
            item.ColumnDefinitions().Append(c1);
            Border icon;  // se llena al cargar
            icon.Width(48);
            icon.Height(48);
            item.Children().Append(icon);
            StackPanel texts;
            texts.VerticalAlignment(VerticalAlignment::Center);
            TextBlock name;
            name.Text(w.stem().wstring());
            name.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
            TextBlock tags;
            tags.FontSize(12);
            tags.Opacity(0.85);
            TextBlock date;
            date.Text(trf("world.modified", {fileDate(w)}));
            date.FontSize(12);
            date.Opacity(0.7);
            texts.Children().Append(name);
            texts.Children().Append(tags);
            texts.Children().Append(date);
            Grid::SetColumn(texts, 1);
            item.Children().Append(texts);
            p.Children().Append(item);
            pending.emplace_back(w, icon, name, tags);
        }
        runInBackground(
            [this, pending] {
                for (auto& [file, icon, name, tags] : pending) {
                    auto info = readWorldInfo(file);
                    if (!info) continue;
                    auto png = cachedPng(L"world-" + worldIconName(*info), renderWorldIcon(*info, 2));
                    WorldInfo wi = *info;
                    ui([icon, name, tags, wi, png] {
                        name.Text(wi.name);
                        tags.Text(worldTagsText(wi));
                        if (png) icon.Child(pngImage(*png, 44));
                    });
                }
            },
            nullptr);
        TextBlock note;
        note.Text(tr("cli.worldsshared"));
        note.Opacity(0.7);
        note.TextWrapping(TextWrapping::Wrap);
        p.Children().Append(note);
        ScrollViewer sv;
        sv.MaxHeight(420);
        sv.Content(p);
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(trf("cli.worldsof", {who})));
        d.Content(sv);
        d.SecondaryButtonText(tr("mp.folder"));
        d.CloseButtonText(tr("common.close"));
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) == ContentDialogResult::Secondary) openFolder(dir);
    }

    // ------------------------------------------------------------ servidor de una instancia

    fire_and_forget createServer(Instance inst) {
        if (busy) co_return;
        StackPanel p;
        p.Spacing(12);
        p.MaxWidth(460);
        TextBlock t;
        t.Text(tr("inst.srvcreate.msg"));
        t.TextWrapping(TextWrapping::Wrap);
        CheckBox copy;
        copy.Content(box_value(tr("inst.srvcreate.copy")));
        copy.IsChecked(true);
        p.Children().Append(t);
        p.Children().Append(copy);
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(trf("inst.srvcreate.title", {inst.name})));
        d.Content(p);
        d.PrimaryButtonText(tr("inst.srvcreate.ok"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        if (busy) co_return;
        auto checked = copy.IsChecked();
        bool copyMods = checked && checked.Value();
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, trf("inst.srvcreating", {inst.name}), tr("inst.srvcopying"));
        runInBackground([this, inst, copyMods] {
            std::wstring err;
            bool ok = createServerSide(inst, copyMods, &err);
            ui([this, inst, ok, err] {
                setBusy(false);
                if (ok) showStatus(InfoBarSeverity::Success, trf("inst.srvcreated", {inst.name}), tr("inst.srvcreatedmsg"));
                else showStatus(InfoBarSeverity::Error, tr("inst.srvcreatefail"), err);
                if (onInstancesChanged) onInstancesChanged();
            });
        }, bgError());
    }

    fire_and_forget confirmDeleteServer(Instance inst) {
        if (busy) co_return;
        if (isHosting && isHosting(inst.dir)) {
            showStatus(InfoBarSeverity::Warning, inst.name + tr("mp.inuse"), tr("inst.srvrunning"));
            co_return;
        }
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(trf("inst.srvdelete.title", {inst.name})));
        TextBlock msg;
        msg.Text(tr("inst.srvdelete.msg"));
        msg.TextWrapping(TextWrapping::Wrap);
        d.Content(msg);
        d.PrimaryButtonText(tr("inst.srvdelete"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        if (isHosting && isHosting(inst.dir)) co_return;  // se encendio mientras tanto
        if (deleteServerSide(inst)) showStatus(InfoBarSeverity::Success, tr("inst.srvdeleted"), inst.name);
        else showStatus(InfoBarSeverity::Error, tr("mp.deletefail"), tr("inst.srvdeletefail"));
        refresh();
        if (onInstancesChanged) onInstancesChanged();
    }
};
