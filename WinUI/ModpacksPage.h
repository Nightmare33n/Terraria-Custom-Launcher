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
    COMDLG_FILTERSPEC types[] = {{L"Modpack de tModLoader (*.tmpack)", L"*.tmpack"}};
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
        sub.Text(L"Cada modpack es una instancia aparte: no toca tus mods, mundos ni personajes normales.");
        sub.Opacity(0.7);
        titles.Children().Append(title);
        titles.Children().Append(sub);
        top.Children().Append(titles);
        StackPanel buttons;
        buttons.Orientation(Orientation::Horizontal);
        buttons.Spacing(8);
        buttons.VerticalAlignment(VerticalAlignment::Center);
        auto bImport = makeButton(L"", L"Importar .tmpack", [this] { importPicked(); }, true);
        auto bCreate = makeButton(L"", L"Crear desde mis mods", [this] { createFromMyMods(); });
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
        cancelButton = makeButton(L"\uE711", L"Cancelar descargas", [this] {
            cancelDownloads();
            status.Message(L"Cancelando...");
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
                showStatus(InfoBarSeverity::Error, L"Algo fallo", msg);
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
            empty.Text(L"Todavia no hay modpacks. Importa un .tmpack o crea uno con tus mods actuales.");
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
        info.Text(std::to_wstring(inst.manifest.mods.size()) + L" mods (" + std::to_wstring(embedded) +
                  L" incluidos)  -  tModLoader " + inst.manifest.tmlVersion + L"  -  creado " +
                  inst.manifest.createdAt.substr(0, 10) + L"  -  " + sizeText(inst.sizeBytes));
        info.Opacity(0.7);
        p.Children().Append(info);

        if (inst.incomplete) {
            TextBlock warn;
            std::wstring missing;
            for (auto& m : inst.missingMods) missing += (missing.empty() ? L"" : L", ") + m;
            warn.Text(L"Incompleta: faltan " + missing + L". Usa Reparar.");
            warn.Foreground(resource<Media::Brush>(L"SystemFillColorCriticalBrush"));
            warn.TextWrapping(TextWrapping::Wrap);
            p.Children().Append(warn);
        }

        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(8);
        Instance copy = inst;
        auto bPlay = makeButton(L"", L"Jugar", [this, copy] { play(copy); }, true);
        auto bHost = makeButton(L"", L"Hostear", [this, copy] {
            if (onHost) onHost(copy);
        });
        auto bExport = makeButton(L"", L"Exportar", [this, copy] { exportOne(copy); });
        auto bPlayers = makeButton(L"", L"Personajes", [this, copy] { copyPlayers(copy); });
        auto bFolder = makeButton(L"", L"Carpeta", [copy] {
            ShellExecuteW(nullptr, L"open", copy.dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        auto bDelete = makeButton(L"", L"Borrar", [this, copy] { confirmDelete(copy); });
        for (auto const& b : {bPlay, bHost, bExport, bPlayers, bFolder}) row.Children().Append(b);
        if (inst.incomplete) {
            auto bRepair = makeButton(L"", L"Reparar", [this, copy] { repair(copy); });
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
            showStatus(InfoBarSeverity::Informational, L"En cola: " + file.filename().wstring(),
                       L"Se importara cuando termine el trabajo actual.");
            return;
        }
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, L"Importando " + file.filename().wstring(), L"Empezando...");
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
            d.Title(box_value(L"Ese modpack ya esta instalado"));
            d.Content(box_value(L"Actualizar cambia los mods y configuraciones pero conserva tus mundos y personajes de esa instancia. Reemplazar borra todo y lo instala de cero."));
            d.PrimaryButtonText(L"Actualizar");
            d.SecondaryButtonText(L"Reemplazar");
            d.CloseButtonText(L"Cancelar");
            d.DefaultButton(ContentDialogButton::Primary);
            auto res = co_await showDialog(d);
            if (res == ContentDialogResult::Primary) importFile(file, ExistingAction::Update);
            else if (res == ContentDialogResult::Secondary) importFile(file, ExistingAction::Replace);
            else showStatus(InfoBarSeverity::Informational, L"Importacion cancelada", L"No se cambio nada.");
            co_return;
        }
        if (!r && err == L"EN_USO") {
            showStatus(InfoBarSeverity::Warning, L"Ese modpack esta en uso",
                       L"Cierra el juego o para el servidor que lo usa y vuelve a importarlo.");
            co_return;
        }
        if (!r) {
            showStatus(InfoBarSeverity::Error, L"No se pudo importar", err);
            co_return;
        }
        if (onInstancesChanged) onInstancesChanged();
        std::wstring msg;
        if (!r->incompatible.empty())
            msg += L"Estos mods no tienen version para tu tModLoader: " + joinList(r->incompatible) +
                   L" (actualiza tModLoader en Steam). ";
        std::vector<std::wstring> notDownloaded;
        for (auto& n : r->instance.missingMods)
            if (std::find(r->incompatible.begin(), r->incompatible.end(), n) == r->incompatible.end()) notDownloaded.push_back(n);
        if (!notDownloaded.empty()) msg += L"Faltan: " + joinList(notDownloaded) + L" (usa Reparar). ";
        if (!r->changedVersions.empty())
            msg += L"Estos mods se actualizaron en el Workshop y no son identicos a los del pack: " +
                   joinList(r->changedVersions) + L". ";
        if (r->tmlMismatch && !r->instance.manifest.tmlVersion.empty())
            msg += L"El pack se hizo con tModLoader " + r->instance.manifest.tmlVersion +
                   L", distinto al tuyo; algun mod podria no cargar. ";
        bool clean = msg.empty();
        showStatus(clean ? InfoBarSeverity::Success : InfoBarSeverity::Warning,
                   L"Instalado: " + r->instance.name, clean ? L"Listo para jugar o hostear." : msg);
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
        tName.Header(box_value(L"Nombre del modpack"));
        tName.Text(L"Mis mods");
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"Crear modpack con tus mods activados"));
        d.Content(tName);
        d.PrimaryButtonText(L"Elegir donde guardar");
        d.CloseButtonText(L"Cancelar");
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        std::wstring name = trim(std::wstring(tName.Text()));
        if (name.empty()) name = L"Mis mods";
        auto file = pickTmpack(GetActiveWindow(), true, safeFolderName(name) + L".tmpack");
        if (!file) co_return;

        setBusy(true);
        showStatus(InfoBarSeverity::Informational, L"Creando " + file->filename().wstring(), L"Empezando...");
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
        showStatus(InfoBarSeverity::Informational, L"Exportando " + inst.name, L"Comprimiendo...");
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
            showStatus(InfoBarSeverity::Error, L"No se pudo crear el modpack", err);
            return;
        }
        std::error_code ec;
        double mb = fs::file_size(out, ec) / 1048576.0;
        wchar_t size[32];
        swprintf(size, 32, L"%.1f MB", mb);
        showStatus(InfoBarSeverity::Success, L"Modpack creado (" + std::wstring(size) + L")",
                   out.wstring() + L"  -  pasale este archivo a tu amigo.");
        std::wstring args = L"/select,\"" + out.wstring() + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }

    // ------------------------------------------------------------ jugar / reparar / personajes / borrar

    bool inUse(const Instance& inst) {
        if ((isHosting && isHosting(inst.dir)) || instanceInUse(inst)) {
            showStatus(InfoBarSeverity::Warning, inst.name + L" esta en uso",
                       L"Cierra el juego o para el servidor que usa esta instancia y vuelve a intentarlo.");
            return true;
        }
        return false;
    }

    void play(const Instance& inst) {
        if (busy) return;
        std::wstring err;
        if (launchClient(loadConfig(), inst, &err))
            showStatus(InfoBarSeverity::Success, L"Abriendo tModLoader", L"Instancia " + inst.name + L". Tarda un poco en cargar los mods.");
        else
            showStatus(InfoBarSeverity::Error, L"No se pudo abrir el juego", err);
    }

    void repair(const Instance& inst) {
        if (busy || inUse(inst)) return;
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, L"Reparando " + inst.name, L"Bajando mods faltantes...");
        auto cb = progressCallback();
        runInBackground([this, inst, cb] {
            auto r = repairInstance(inst, cb);
            ui([this, r] {
                setBusy(false);
                if (onInstancesChanged) onInstancesChanged();
                if (r.instance.incomplete)
                    showStatus(InfoBarSeverity::Warning, L"Siguen faltando mods", joinList(r.instance.missingMods));
                else
                    showStatus(InfoBarSeverity::Success, L"Reparado", r.instance.name + L" esta completo.");
            });
        }, bgError());
    }

    fire_and_forget copyPlayers(Instance inst) {
        auto players = mainPlayers();
        if (players.empty()) {
            showStatus(InfoBarSeverity::Informational, L"Sin personajes", L"No encontre personajes en tu tModLoader normal.");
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
        d.Title(box_value(L"Copiar personajes a " + inst.name));
        d.Content(lv);
        d.PrimaryButtonText(L"Copiar");
        d.CloseButtonText(L"Cancelar");
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        int copied = 0;
        for (auto const& range : lv.SelectedRanges())
            for (int i = range.FirstIndex(); i <= range.LastIndex(); i++)
                if (i >= 0 && i < (int)players.size() && copyPlayerToInstance(players[i], inst)) copied++;
        showStatus(InfoBarSeverity::Success, L"Personajes copiados", std::to_wstring(copied) + L" copiado(s) a " + inst.name + L". El original no se toca.");
    }

    fire_and_forget confirmDelete(Instance inst) {
        if (busy || inUse(inst)) co_return;
        ContentDialog d;
        d.XamlRoot(root.XamlRoot());
        d.Title(box_value(L"Borrar " + inst.name));
        d.Content(box_value(L"Se borra la instancia con sus mods, mundos y personajes de esa instancia. Tu tModLoader normal no se toca."));
        d.PrimaryButtonText(L"Borrar");
        d.CloseButtonText(L"Cancelar");
        d.DefaultButton(ContentDialogButton::Close);
        if (co_await showDialog(d) != ContentDialogResult::Primary) co_return;
        if (deleteInstance(inst)) showStatus(InfoBarSeverity::Success, L"Borrado", inst.name);
        else showStatus(InfoBarSeverity::Error, L"No se pudo borrar", L"Cierra el juego o el servidor si estan usando esa instancia.");
        refresh();
        if (onInstancesChanged) onInstancesChanged();
    }
};
