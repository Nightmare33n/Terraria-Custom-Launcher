#pragma once
// Pagina "Modpacks": importar/exportar .tmpack e instancias separadas.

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
    std::function<void(const Instance&)> onHost;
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
        title.Text(L"Modpacks");
        if (auto st = resource<Style>(L"TitleTextBlockStyle")) title.Style(st);
        TextBlock sub;
        sub.Text(tr("mp.subtitle"));
        sub.Opacity(0.7);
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

        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        Instance copy = inst;
        auto bPlay = makeButton(L"", tr("mp.play"), [this, copy] { play(copy); }, true);
        auto bHost = makeButton(L"", tr("mp.host"), [this, copy] {
            if (onHost) onHost(copy);
        });
        auto bExport = makeButton(L"", tr("mp.export"), [this, copy] { exportOne(copy); });
        auto bPlayers = makeButton(L"", tr("mp.players"), [this, copy] { copyPlayers(copy); });
        auto bFolder = makeButton(L"", tr("mp.folder"), [copy] {
            ShellExecuteW(nullptr, L"open", copy.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        auto bDelete = makeButton(L"", tr("mp.delete"), [this, copy] { confirmDelete(copy); });
        for (auto const& b : {bPlay, bHost, bExport, bPlayers, bFolder}) row.Children().Append(b);
        if (inst.incomplete) {
            auto bRepair = makeButton(L"", tr("mp.repair"), [this, copy] { repair(copy); });
            row.Children().Append(bRepair);
            actions.push_back(bRepair);
        }
        row.Children().Append(bDelete);
        for (auto const& b : {bPlay, bHost, bExport, bPlayers, bDelete}) actions.push_back(b);
        p.Children().Append(row);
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

    fire_and_forget copyPlayers(Instance inst) {
        auto players = mainPlayers();
        if (players.empty()) {
            showStatus(InfoBarSeverity::Informational, tr("mp.noplayers"), tr("mp.noplayersmsg"));
            co_return;
        }
        ListView lv;
        lv.SelectionMode(ListViewSelectionMode::Multiple);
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
};
