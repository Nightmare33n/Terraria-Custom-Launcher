#pragma once
// Pagina "Mods": mods instalados de cada perfil (icono, version, activar) y explorar/instalar desde el Workshop.

#include <atomic>
#include <map>
#include <set>

#include "Core.h"
#include "ModLibrary.h"
#include "SteamCmd.h"
#include "Strings.h"
#include "Tmod.h"
#include "TmodArchive.h"
#include "UiHelpers.h"
#include "Workshop.h"

struct ModsPage {
    // La pagina Servidor tiene encendido ese perfil (saveDir: nullopt = juego normal).
    std::function<bool(const std::optional<fs::path>&)> isHosting;
    // Perfiles extra que agregan otras partes de la app (p. ej. carpetas de servidor).
    std::function<std::vector<ModProfile>()> extraProfiles;

    Dispatching::DispatcherQueue queue{nullptr};
    Grid root{nullptr};
    ComboBox profileBox{nullptr};
    InfoBar status{nullptr};
    ProgressBar progress{nullptr};
    Button cancelButton{nullptr};
    UIElement installedView{nullptr};
    UIElement exploreView{nullptr};
    ListView installedList{nullptr};
    TextBlock installedSummary{nullptr};
    TextBox filterBox{nullptr};
    TextBox searchBox{nullptr};
    GridView results{nullptr};
    TextBlock exploreInfo{nullptr};
    ProgressRing searchRing{nullptr};
    // Filtros de Explorar.
    ComboBox sortBox{nullptr}, daysBox{nullptr}, categoryBox{nullptr}, sideBox{nullptr};
    CheckBox compatBox{nullptr};
    Button moreButton{nullptr};
    StackPanel daysPanel{nullptr};
    WorkshopQuery lastQuery;
    bool filtersReady = false;

    std::vector<ModProfile> profiles;
    fs::path selectedModsDir;  // para conservar la seleccion al recargar
    bool loadingProfiles = false;
    bool suppressToggle = false;
    bool busy = false;
    // Se desactivan mientras se instala: fijas, de cada fila y de cada resultado.
    std::vector<Control> baseActions, rowActions, cardActions;
    std::atomic<uint64_t> listGeneration{0};  // resultados de hilos viejos se descartan
    uint64_t searchGeneration = 0;
    TextBlock targetText{nullptr};
    std::vector<InstalledMod> mods;
    std::set<std::wstring> installedNames;
    WorkshopCache knownIds;  // id del Workshop -> nombre interno
    std::vector<WorkshopItem> lastResults;
    std::wstring tml;
    fs::path refWorkshop;
    bool exploreLoaded = false;
    double restoreOffset = -1;

    void ui(std::function<void()> fn) {
        queue.TryEnqueue([fn]() { fn(); });
    }

    // ------------------------------------------------------------ armado

    UIElement build(Dispatching::DispatcherQueue const& q) {
        queue = q;
        listGeneration++;
        searchGeneration++;
        exploreLoaded = false;
        root = Grid();
        root.Padding(ThicknessHelper::FromLengths(20, 4, 20, 20));
        root.RowSpacing(12);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                         GridLengthHelper::Auto(), GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
            RowDefinition r;
            r.Height(len);
            root.RowDefinitions().Append(r);
        }

        // Titulo
        StackPanel titles;
        titles.Spacing(4);
        TextBlock title;
        title.Text(tr("mods.title"));
        if (auto st = resource<Style>(L"TitleTextBlockStyle")) title.Style(st);
        TextBlock sub;
        sub.Text(tr("mods.subtitle"));
        sub.Opacity(0.7);
        sub.TextWrapping(TextWrapping::Wrap);
        titles.Children().Append(title);
        titles.Children().Append(sub);
        root.Children().Append(titles);

        // Perfil + carpeta + recargar
        profileBox = ComboBox();
        profileBox.Header(box_value(tr("mods.profile")));
        profileBox.MinWidth(280);
        profileBox.SelectionChanged([this](IInspectable const&, SelectionChangedEventArgs const&) {
            if (loadingProfiles) return;
            int i = profileBox.SelectedIndex();
            if (i >= 0 && i < (int)profiles.size()) selectedModsDir = profiles[i].modsDir;
            reloadInstalled();
            refreshResultCards();
        });
        auto bFolder = makeButton(L"", tr("mods.openfolder"), [this] { openFolder(); });
        auto bReload = makeButton(L"", tr("mods.reload"), [this] { refresh(); });
        StackPanel top;
        top.Orientation(Orientation::Horizontal);
        top.Spacing(8);
        top.Children().Append(profileBox);
        bFolder.VerticalAlignment(VerticalAlignment::Bottom);
        bReload.VerticalAlignment(VerticalAlignment::Bottom);
        top.Children().Append(bFolder);
        top.Children().Append(bReload);
        Grid::SetRow(top, 1);
        root.Children().Append(top);
        baseActions = {profileBox, bReload};

        // Estado / progreso
        StackPanel prog;
        prog.Spacing(6);
        status = InfoBar();
        status.IsClosable(true);
        status.IsOpen(false);
        progress = ProgressBar();
        progress.Minimum(0);
        progress.Maximum(1);
        progress.Visibility(Visibility::Collapsed);
        cancelButton = makeButton(L"", tr("mp.canceldl"), [this] {
            cancelDownloads();
            status.Message(tr("mp.cancelling"));
        });
        cancelButton.Visibility(Visibility::Collapsed);
        prog.Children().Append(status);
        prog.Children().Append(progress);
        prog.Children().Append(cancelButton);
        Grid::SetRow(prog, 2);
        root.Children().Append(prog);

        // Pestanas
        SelectorBar tabs;
        SelectorBarItem tInstalled;
        tInstalled.Text(tr("mods.tab.installed"));
        FontIcon i1;
        i1.Glyph(L"");
        tInstalled.Icon(i1);
        SelectorBarItem tExplore;
        tExplore.Text(tr("mods.tab.explore"));
        FontIcon i2;
        i2.Glyph(L"");
        tExplore.Icon(i2);
        tabs.Items().Append(tInstalled);
        tabs.Items().Append(tExplore);
        Grid::SetRow(tabs, 3);
        root.Children().Append(tabs);

        installedView = buildInstalledView();
        exploreView = buildExploreView();
        exploreView.Visibility(Visibility::Collapsed);
        Grid::SetRow(installedView.as<FrameworkElement>(), 4);
        Grid::SetRow(exploreView.as<FrameworkElement>(), 4);
        root.Children().Append(installedView);
        root.Children().Append(exploreView);
        tabs.SelectionChanged([this, tExplore](SelectorBar const& bar, SelectorBarSelectionChangedEventArgs const&) {
            bool explore = bar.SelectedItem() == tExplore;
            installedView.Visibility(explore ? Visibility::Collapsed : Visibility::Visible);
            exploreView.Visibility(explore ? Visibility::Visible : Visibility::Collapsed);
            if (explore && !exploreLoaded) {
                exploreLoaded = true;
                search(L"");
            }
        });
        tabs.SelectedItem(tInstalled);

        refresh();
        return root;
    }

    UIElement buildInstalledView() {
        Grid g;
        g.RowSpacing(8);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
            RowDefinition r;
            r.Height(len);
            g.RowDefinitions().Append(r);
        }
        Grid head;
        head.ColumnSpacing(12);
        ColumnDefinition c0;
        c0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        ColumnDefinition c1;
        c1.Width(GridLengthHelper::Auto());
        ColumnDefinition c2;
        c2.Width(GridLengthHelper::Auto());
        head.ColumnDefinitions().Append(c0);
        head.ColumnDefinitions().Append(c1);
        head.ColumnDefinitions().Append(c2);
        installedSummary = TextBlock();
        installedSummary.Opacity(0.8);
        installedSummary.VerticalAlignment(VerticalAlignment::Center);
        installedSummary.TextWrapping(TextWrapping::Wrap);
        head.Children().Append(installedSummary);
        filterBox = TextBox();
        filterBox.PlaceholderText(tr("mods.filter"));
        filterBox.Width(240);
        filterBox.TextChanged([this](IInspectable const&, TextChangedEventArgs const&) { showInstalled(); });
        Grid::SetColumn(filterBox, 2);
        head.Children().Append(filterBox);
        auto bUpdateAll = makeButton(L"\uE895", tr("mods.updateall"), [this] { updateAll(); });
        baseActions.push_back(bUpdateAll);
        Grid::SetColumn(bUpdateAll, 1);
        head.Children().Append(bUpdateAll);
        g.Children().Append(head);

        installedList = ListView();
        installedList.SelectionMode(ListViewSelectionMode::None);
        Grid::SetRow(installedList, 1);
        g.Children().Append(installedList);
        return g;
    }

    UIElement buildExploreView() {
        Grid g;
        g.RowSpacing(8);
        for (auto len : {GridLengthHelper::Auto(), GridLengthHelper::Auto(),
                         GridLengthHelper::FromValueAndType(1, GridUnitType::Star)}) {
            RowDefinition r;
            r.Height(len);
            g.RowDefinitions().Append(r);
        }
        searchBox = TextBox();
        searchBox.PlaceholderText(tr("mods.search.placeholder"));
        auto bSearch = makeButton(L"", tr("mods.search"), [this] { search(std::wstring(searchBox.Text())); }, true);
        auto bPopular = makeButton(L"", tr("mods.popular"), [this] {
            filtersReady = false;
            searchBox.Text(L"");
            sortBox.SelectedIndex(1);  // populares
            filtersReady = true;
            search(L"");
        });
        onEnter(searchBox, [this] { search(std::wstring(searchBox.Text())); });
        StackPanel top;
        top.Spacing(8);
        top.Children().Append(inputRow(searchBox, {bSearch, bPopular}));
        top.Children().Append(buildFilters());
        g.Children().Append(top);

        StackPanel info;
        info.Orientation(Orientation::Horizontal);
        info.Spacing(8);
        searchRing = ProgressRing();
        searchRing.Width(16);
        searchRing.Height(16);
        searchRing.IsActive(false);
        exploreInfo = TextBlock();
        exploreInfo.Opacity(0.8);
        exploreInfo.TextWrapping(TextWrapping::Wrap);
        targetText = TextBlock();
        targetText.Opacity(0.6);
        info.Children().Append(searchRing);
        info.Children().Append(exploreInfo);
        info.Children().Append(targetText);
        Grid::SetRow(info, 1);
        g.Children().Append(info);

        results = GridView();
        results.SelectionMode(ListViewSelectionMode::None);
        moreButton = makeButton(L"\uE74B", tr("mods.more"), [this] { loadMore(); });
        moreButton.HorizontalAlignment(HorizontalAlignment::Center);
        moreButton.Margin(ThicknessHelper::FromLengths(0, 8, 0, 8));
        moreButton.Visibility(Visibility::Collapsed);
        results.Footer(moreButton);
        Grid::SetRow(results, 2);
        g.Children().Append(results);
        return g;
    }

    // Opciones de los filtros: valor para el Workshop + clave de texto.
    struct Opt {
        std::wstring value;
        const char* key;
    };
    static const std::vector<Opt>& sortOpts() {
        static const std::vector<Opt> v = {{L"relevance", "mods.sort.relevance"}, {L"trend", "mods.sort.trend"},
                                           {L"totaluniquesubscribers", "mods.sort.subs"},
                                           {L"mostrecent", "mods.sort.recent"}, {L"lastupdated", "mods.sort.updated"}};
        return v;
    }
    static const std::vector<Opt>& daysOpts() {
        static const std::vector<Opt> v = {{L"1", "mods.days.1"},   {L"7", "mods.days.7"},     {L"30", "mods.days.30"},
                                           {L"90", "mods.days.90"}, {L"365", "mods.days.365"}, {L"-1", "mods.days.all"}};
        return v;
    }
    static const std::vector<Opt>& categoryOpts() {
        static const std::vector<Opt> v = {{L"", "mods.cat.all"},
                                           {L"new content", "mods.cat.content"},
                                           {L"quality of life", "mods.cat.qol"},
                                           {L"Gameplay Tweaks", "mods.cat.gameplay"},
                                           {L"Visual Tweaks", "mods.cat.visual"},
                                           {L"Audio Tweaks", "mods.cat.audio"},
                                           {L"Utilities", "mods.cat.utilities"},
                                           {L"Library", "mods.cat.library"},
                                           {L"Custom World Gen", "mods.cat.worldgen"},
                                           {L"Translation", "mods.cat.translation"}};
        return v;
    }
    static const std::vector<Opt>& sideOpts() {
        static const std::vector<Opt> v = {{L"", "mods.side.all"},
                                           {L"Both", "mods.side.both"},
                                           {L"Client", "mods.side.client"},
                                           {L"Server", "mods.side.server"},
                                           {L"NoSync", "mods.side.nosync"}};
        return v;
    }

    static ComboBox optionBox(const std::vector<Opt>& opts, int selected) {
        ComboBox c;
        for (auto& o : opts) c.Items().Append(box_value(tr(o.key)));
        c.SelectedIndex(selected);
        c.MinWidth(150);
        return c;
    }

    static StackPanel labeled(const std::wstring& label, UIElement const& control) {
        StackPanel p;
        p.Spacing(2);
        TextBlock t;
        t.Text(label);
        t.FontSize(12);
        t.Opacity(0.7);
        p.Children().Append(t);
        p.Children().Append(control);
        return p;
    }

    UIElement buildFilters() {
        sortBox = optionBox(sortOpts(), 0);
        daysBox = optionBox(daysOpts(), 1);
        categoryBox = optionBox(categoryOpts(), 0);
        sideBox = optionBox(sideOpts(), 0);
        compatBox = CheckBox();
        compatBox.Content(box_value(tr("mods.only144")));
        compatBox.IsChecked(true);
        compatBox.VerticalAlignment(VerticalAlignment::Bottom);
        auto changed = [this](auto&&...) {
            updateDaysVisibility();
            if (filtersReady) search(std::wstring(searchBox.Text()));
        };
        sortBox.SelectionChanged(changed);
        daysBox.SelectionChanged(changed);
        categoryBox.SelectionChanged(changed);
        sideBox.SelectionChanged(changed);
        compatBox.Checked(changed);
        compatBox.Unchecked(changed);
        searchBox.TextChanged([this](auto&&...) { updateDaysVisibility(); });

        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(12);
        row.Children().Append(labeled(tr("mods.f.sort"), sortBox));
        daysPanel = labeled(tr("mods.f.days"), daysBox);
        row.Children().Append(daysPanel);
        row.Children().Append(labeled(tr("mods.f.category"), categoryBox));
        row.Children().Append(labeled(tr("mods.f.side"), sideBox));
        row.Children().Append(compatBox);
        ScrollViewer sv;
        sv.HorizontalScrollBarVisibility(ScrollBarVisibility::Auto);
        sv.VerticalScrollBarVisibility(ScrollBarVisibility::Disabled);
        sv.HorizontalScrollMode(ScrollMode::Auto);
        sv.Content(row);
        filtersReady = true;
        updateDaysVisibility();
        return sv;
    }

    static std::wstring optValue(const std::vector<Opt>& opts, ComboBox const& box) {
        int i = box ? box.SelectedIndex() : -1;
        return i >= 0 && i < (int)opts.size() ? opts[i].value : opts[0].value;
    }

    // El periodo solo aplica a "populares" (o relevancia sin texto, que el Workshop trata igual).
    void updateDaysVisibility() {
        if (!daysPanel || !sortBox) return;
        auto sort = optValue(sortOpts(), sortBox);
        bool trend = sort == L"trend" || (sort == L"relevance" && trim(std::wstring(searchBox.Text())).empty());
        daysPanel.Visibility(trend ? Visibility::Visible : Visibility::Collapsed);
    }

    WorkshopQuery queryFromFilters(const std::wstring& text) {
        WorkshopQuery q;
        q.text = text;
        q.sort = optValue(sortOpts(), sortBox);
        try {
            q.days = std::stoi(optValue(daysOpts(), daysBox));
        } catch (...) {
            q.days = 7;
        }
        q.category = optValue(categoryOpts(), categoryBox);
        q.side = optValue(sideOpts(), sideBox);
        q.only144 = compatBox ? compatBox.IsChecked().Value() : true;
        return q;
    }

    // ------------------------------------------------------------ estado

    void showStatus(InfoBarSeverity sev, const std::wstring& title, const std::wstring& msg) {
        status.Severity(sev);
        status.Title(title);
        status.Message(msg);
        status.IsOpen(true);
    }

    void setBusy(bool b, bool download = false) {
        busy = b;
        for (auto* list : {&baseActions, &rowActions, &cardActions})
            for (auto& c : *list) c.IsEnabled(!b);
        progress.Visibility(b ? Visibility::Visible : Visibility::Collapsed);
        cancelButton.Visibility(b && download ? Visibility::Visible : Visibility::Collapsed);
        progress.Value(0);
    }

    Progress progressCallback() {
        return [this](double f, const std::wstring& detail) {
            ui([this, f, detail] {
                progress.Value(f);
                status.Message(detail);
            });
        };
    }

    std::function<void(const std::wstring&)> bgError() {
        return [this](const std::wstring& msg) {
            ui([this, msg] {
                setBusy(false);
                showStatus(InfoBarSeverity::Error, tr("mods.failed"), msg);
            });
        };
    }

    std::optional<ModProfile> current() const {
        int i = profileBox ? profileBox.SelectedIndex() : -1;
        if (i < 0 || i >= (int)profiles.size()) return std::nullopt;
        return profiles[i];
    }

    // Motivo por el que no se puede tocar el perfil ahora (vacio = se puede).
    std::wstring blockedReason(const ModProfile& p) {
        if (busy) return tr("mods.busy");
        if (isHosting && isHosting(p.saveDir)) return tr("mods.err.hosting");
        if (profileInUse(p)) return tr("mods.err.inuse");
        return L"";
    }

    // ------------------------------------------------------------ perfiles / lista

    void refresh() {
        if (!profileBox) return;
        Config cfg = loadConfig();
        refWorkshop = steamWorkshopDir(cfg);
        profiles = defaultModProfiles(cfg);
        if (extraProfiles)
            for (auto& p : extraProfiles()) profiles.push_back(p);
        loadingProfiles = true;
        profileBox.Items().Clear();
        int select = 0;
        for (size_t i = 0; i < profiles.size(); i++) {
            profileBox.Items().Append(box_value(profiles[i].name));
            if (profiles[i].modsDir == selectedModsDir) select = (int)i;
        }
        profileBox.SelectedIndex(profiles.empty() ? -1 : select);
        if (!profiles.empty()) selectedModsDir = profiles[select].modsDir;
        loadingProfiles = false;
        reloadInstalled();
    }

    // La ListView tiene su ScrollViewer dentro de la plantilla.
    static ScrollViewer findScrollViewer(DependencyObject const& root) {
        if (!root) return nullptr;
        if (auto sv = root.try_as<ScrollViewer>()) return sv;
        int n = Media::VisualTreeHelper::GetChildrenCount(root);
        for (int i = 0; i < n; i++)
            if (auto sv = findScrollViewer(Media::VisualTreeHelper::GetChild(root, i))) return sv;
        return nullptr;
    }

    // keepScroll: despues de instalar/actualizar se vuelve a la misma altura de la lista.
    void reloadInstalled(bool keepScroll = false) {
        auto p = current();
        if (!p) return;
        restoreOffset = -1;
        if (keepScroll)
            if (auto sv = findScrollViewer(installedList)) restoreOffset = sv.VerticalOffset();
        uint64_t gen = ++listGeneration;
        installedList.Items().Clear();
        installedSummary.Text(tr("mods.loading"));
        fs::path ref = refWorkshop;
        std::wstring tmlPath = loadConfig().tmlPath;
        ModProfile prof = *p;
        runInBackground(
            [this, gen, prof, ref, tmlPath] {
                std::wstring v = installedTmlVersion(tmlPath);
                auto list = listInstalledMods(prof, v, ref);
                ui([this, gen, list, v] {
                    if (gen != listGeneration) return;
                    tml = v;
                    mods = list;
                    installedNames.clear();
                    for (auto& m : mods) {
                        installedNames.insert(m.name);
                        if (!m.workshopId.empty()) knownIds[m.workshopId] = {m.name, m.version};
                    }
                    showInstalled();
                    refreshResultCards();
                    restoreScroll();
                });
            },
            [this, gen](const std::wstring& e) {
                ui([this, gen, e] {
                    if (gen != listGeneration) return;
                    installedSummary.Text(e);
                });
            });
    }

    void updateSummary() {
        auto p = current();
        size_t on = 0;
        for (auto& m : mods) on += m.enabled;
        installedSummary.Text(trf("mods.summary", {std::to_wstring(mods.size()), std::to_wstring(on)}) +
                              (p ? L"  -  " + p->modsDir.wstring() : L""));
    }

    void restoreScroll() {
        double off = restoreOffset;
        restoreOffset = -1;
        if (off <= 0) return;
        // Despues de que la lista se acomode (si no, no hay altura a la que volver).
        queue.TryEnqueue(Dispatching::DispatcherQueuePriority::Low, [this, off] {
            installedList.UpdateLayout();
            if (auto sv = findScrollViewer(installedList)) sv.ChangeView(nullptr, off, nullptr, true);
        });
    }

    void showInstalled() {
        installedList.Items().Clear();
        rowActions.clear();
        updateSummary();
        if (mods.empty()) {
            TextBlock empty;
            empty.Text(tr("mods.empty"));
            empty.Opacity(0.7);
            empty.TextWrapping(TextWrapping::Wrap);
            installedList.Items().Append(empty);
            return;
        }
        std::wstring filter = lower(trim(std::wstring(filterBox.Text())));
        std::vector<std::pair<fs::path, Border>> icons;
        for (size_t i = 0; i < mods.size(); i++) {
            auto& m = mods[i];
            if (!filter.empty() && lower(m.displayName).find(filter) == std::wstring::npos &&
                lower(m.name).find(filter) == std::wstring::npos)
                continue;
            Border icon;
            installedList.Items().Append(modRow(m, icon));
            icons.emplace_back(m.file, icon);
        }
        loadIcons(icons, listGeneration);
    }

    static Border badge(const std::wstring& text, const wchar_t* bgKey, const wchar_t* fgKey = nullptr) {
        Border b;
        b.CornerRadius(CornerRadiusHelper::FromUniformRadius(4));
        b.Padding(ThicknessHelper::FromLengths(6, 1, 6, 2));
        if (auto br = resource<Media::Brush>(bgKey)) b.Background(br);
        TextBlock t;
        t.Text(text);
        t.FontSize(11);
        if (fgKey)
            if (auto br = resource<Media::Brush>(fgKey)) t.Foreground(br);
        b.Child(t);
        return b;
    }

    ListViewItem modRow(const InstalledMod& m, Border& icon) {
        Grid row;
        row.ColumnSpacing(12);
        row.Padding(ThicknessHelper::FromLengths(0, 6, 20, 6));  // 20: que la barra de desplazamiento no tape el interruptor
        for (auto w : {GridLengthHelper::FromPixels(48), GridLengthHelper::FromValueAndType(1, GridUnitType::Star),
                       GridLengthHelper::Auto()}) {
            ColumnDefinition c;
            c.Width(w);
            row.ColumnDefinitions().Append(c);
        }
        icon.Width(48);
        icon.Height(48);
        icon.CornerRadius(CornerRadiusHelper::FromUniformRadius(6));
        icon.VerticalAlignment(VerticalAlignment::Center);
        if (auto br = resource<Media::Brush>(L"ControlFillColorSecondaryBrush")) icon.Background(br);
        FontIcon placeholder;
        placeholder.Glyph(L"");
        placeholder.Opacity(0.5);
        icon.Child(placeholder);
        row.Children().Append(icon);

        StackPanel texts;
        texts.Spacing(2);
        texts.VerticalAlignment(VerticalAlignment::Center);
        TextBlock name;
        name.Text(m.displayName);
        name.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
        name.TextTrimming(TextTrimming::CharacterEllipsis);
        TextBlock detail;
        detail.Text(m.name + L"  ·  v" + m.version);
        detail.FontSize(12);
        detail.Opacity(0.75);
        detail.TextTrimming(TextTrimming::CharacterEllipsis);
        StackPanel badges;
        badges.Orientation(Orientation::Horizontal);
        badges.Spacing(6);
        badges.Children().Append(m.source == ModSource::Workshop
                                     ? badge(tr("mods.src.workshop"), L"AccentFillColorDefaultBrush",
                                             L"TextOnAccentFillColorPrimaryBrush")
                                     : badge(tr("mods.src.local"), L"ControlFillColorSecondaryBrush"));
        if (!m.compatible)
            badges.Children().Append(badge(tr("mods.incompatible"), L"SystemFillColorCriticalBackgroundBrush"));
        if (!m.newerVersion.empty())
            badges.Children().Append(badge(trf("mods.outdated", {m.localVersion, m.newerVersion}),
                                           L"SystemFillColorCautionBackgroundBrush"));
        texts.Children().Append(name);
        texts.Children().Append(detail);
        texts.Children().Append(badges);
        Grid::SetColumn(texts, 1);
        row.Children().Append(texts);

        StackPanel right;
        right.Orientation(Orientation::Horizontal);
        right.Spacing(8);
        right.VerticalAlignment(VerticalAlignment::Center);
        if (!m.newerFile.empty()) {
            InstalledMod copy = m;
            auto bUpdate = makeButton(L"", tr("mods.update"), [this, copy] { updateLocal(copy); });
            rowActions.push_back(bUpdate);
            bUpdate.IsEnabled(!busy);
            right.Children().Append(bUpdate);
        }
        ToggleSwitch ts;
        ts.OnContent(box_value(tr("mods.on")));
        ts.OffContent(box_value(tr("mods.off")));
        ts.IsOn(m.enabled);
        ts.MinWidth(0);
        std::wstring modName = m.name;
        ts.Toggled([this, ts, modName](IInspectable const&, RoutedEventArgs const&) { onToggle(ts, modName); });
        right.Children().Append(ts);
        Grid::SetColumn(right, 2);
        row.Children().Append(right);

        ListViewItem item;
        item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        item.Content(row);
        return item;
    }

    // Iconos en segundo plano (se copian una vez a la cache y despues se leen de ahi).
    void loadIcons(const std::vector<std::pair<fs::path, Border>>& icons, uint64_t gen) {
        runInBackground(
            [this, icons, gen] {
                fs::path dir = modIconCacheDir();
                for (auto& [file, border] : icons) {
                    if (gen != listGeneration) return;
                    auto info = readTmodHeader(file);
                    std::error_code ec;
                    auto size = fs::file_size(file, ec);
                    std::wstring key = (info ? info->name + L"-" + info->version : file.stem().wstring()) + L"-" +
                                       std::to_wstring(size);
                    auto png = cachedModIcon(file, key, dir);
                    if (!png) continue;
                    fs::path p = *png;
                    Border b = border;
                    ui([b, p] { b.Child(pngImage(p, 48)); });
                }
            },
            nullptr);
    }

    void onToggle(ToggleSwitch ts, const std::wstring& name) {
        if (suppressToggle) return;
        auto p = current();
        if (!p) return;
        bool want = ts.IsOn();
        auto revert = [this, ts, want] {
            suppressToggle = true;
            ts.IsOn(!want);
            suppressToggle = false;
        };
        std::wstring why = blockedReason(*p);
        if (!why.empty()) {
            revert();
            showStatus(InfoBarSeverity::Warning, tr("mods.cantchange"), why);
            return;
        }
        if (!setModEnabled(p->modsDir / L"enabled.json", name, want)) {
            revert();
            showStatus(InfoBarSeverity::Error, tr("mods.cantchange"), tr("mods.err.write"));
            return;
        }
        for (auto& m : mods)
            if (m.name == name) m.enabled = want;
        updateSummary();
    }

    void openFolder() {
        auto p = current();
        if (!p) return;
        std::error_code ec;
        fs::create_directories(p->modsDir, ec);
        ShellExecuteW(nullptr, L"open", p->modsDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    // ------------------------------------------------------------ instalar / actualizar

    void finishInstall(const std::optional<ModInstallResult>& r, const std::wstring& err, const std::wstring& id,
                       const std::wstring& profileName) {
        setBusy(false);
        if (!r) {
            showStatus(InfoBarSeverity::Error, tr("mods.failed"), err);
            return;
        }
        if (!id.empty()) knownIds[id] = {r->name, r->version};
        std::wstring msg = r->alreadyInstalled ? trf("mods.already", {r->name})
                                               : trf("mods.installedok", {r->name, r->version, profileName});
        if (!r->backupDir.empty()) msg += trf("mods.backupnote", {r->backupDir.wstring()});
        showStatus(InfoBarSeverity::Success, tr("mods.installed"), msg);
        reloadInstalled(true);
    }

    void installItem(const WorkshopItem& it) {
        auto p = current();
        if (!p || busy) return;
        std::wstring why = blockedReason(*p);
        if (!why.empty()) {
            showStatus(InfoBarSeverity::Warning, tr("mods.cantchange"), why);
            return;
        }
        setBusy(true, true);
        showStatus(InfoBarSeverity::Informational, trf("mods.installingname", {it.title, p->name}), tr("mp.starting"));
        auto cb = progressCallback();
        ModProfile prof = *p;
        std::wstring id = it.id, v = tml;
        runInBackground(
            [this, prof, id, v, cb] {
                std::wstring err;
                auto r = installWorkshopItem(id, prof, v, workshopCachePath(), cb, &err);
                ui([this, r, err, id, prof] { finishInstall(r, err, id, prof.name); });
            },
            bgError());
    }

    // Copia suelta vieja: se reemplaza por la version mas nueva de la carpeta del Workshop.
    void updateLocal(const InstalledMod& m) {
        auto p = current();
        if (!p || busy) return;
        std::wstring why = blockedReason(*p);
        if (!why.empty()) {
            showStatus(InfoBarSeverity::Warning, tr("mods.cantchange"), why);
            return;
        }
        setBusy(true);
        showStatus(InfoBarSeverity::Informational, trf("mods.updating", {m.displayName}), tr("mods.installing"));
        ModProfile prof = *p;
        fs::path file = m.newerFile;
        std::wstring id = m.workshopId;
        bool wasEnabled = m.enabled;
        std::wstring name = m.name;
        runInBackground(
            [this, prof, file, id, wasEnabled, name] {
                std::wstring err;
                auto r = installTmodIntoProfile(file, prof, &err);
                // Instalar lo activa: si estaba desactivado, se deja como estaba.
                if (r && !wasEnabled) setModEnabled(prof.modsDir / L"enabled.json", name, false);
                ui([this, r, err, id, prof] { finishInstall(r, err, id, prof.name); });
            },
            bgError());
    }

    // Todas las copias sueltas del perfil con id del Workshop: se bajan juntas y se instala lo mas nuevo.
    void updateAll() {
        auto p = current();
        if (!p || busy) return;
        std::wstring why = blockedReason(*p);
        if (!why.empty()) {
            showStatus(InfoBarSeverity::Warning, tr("mods.cantchange"), why);
            return;
        }
        std::map<std::wstring, std::wstring> nameToId;
        for (auto& [id, e] : knownIds) nameToId.emplace(e.name, id);
        ModProfile prof = *p;
        std::vector<InstalledMod> list = mods;
        std::wstring v = tml;
        setBusy(true, true);
        showStatus(InfoBarSeverity::Informational, trf("mods.updatingall", {prof.name}), tr("mp.starting"));
        auto cb = progressCallback();
        runInBackground(
            [this, prof, list, v, cb, nameToId]() mutable {
                // Ids de lo que ya bajo SteamCMD (packs importados) y del cache.
                for (auto& [id, e] : workshopCacheFromFolder(steamCmdDir() / L"steamapps" / L"workshop" / L"content" / L"1281930", v))
                    nameToId.emplace(e.name, id);
                for (auto& [id, e] : loadWorkshopCache(workshopCachePath())) nameToId.emplace(e.name, id);
                // Sueltos sin id conocido: se buscan por nombre en el Workshop. Si el titulo no se parece, se
                // dejan; y antes de instalar se compara el nombre interno del archivo bajado.
                int looked = 0;
                for (auto& m : list) {
                    if (m.source != ModSource::Local || !m.workshopId.empty() || nameToId.count(m.name) || looked >= 40) continue;
                    looked++;
                    WorkshopQuery q;
                    q.text = m.displayName.empty() || m.displayName == m.name ? splitCamelCase(m.name) : m.displayName;
                    q.sort = L"relevance";
                    std::wstring err;
                    if (auto found = fetchWorkshopSearch(q, &err))
                        if (auto id = pickWorkshopMatch(*found, m.displayName, m.name)) nameToId.emplace(m.name, *id);
                }
                auto plan = planProfileUpdate(list, nameToId);
                if (plan.empty()) {
                    ui([this] {
                        setBusy(false);
                        showStatus(InfoBarSeverity::Informational, tr("mods.updateall"), tr("mods.nothingtoupdate"));
                    });
                    return;
                }
                auto r = updateProfileFromWorkshop(prof, plan, v, cb);
                // Recordar los ids confirmados para la proxima vez.
                if (!r.confirmed.empty()) {
                    auto cache = loadWorkshopCache(workshopCachePath());
                    for (auto& [id, e] : r.confirmed) cache[id] = e;
                    saveWorkshopCache(workshopCachePath(), cache);
                }
                ui([this, r] {
                    for (auto& [id, e] : r.confirmed) knownIds[id] = e;
                    setBusy(false);
                    std::wstring msg = trf("mods.updateallresult", {std::to_wstring(r.updated.size()),
                                                                    std::to_wstring(r.upToDate.size()),
                                                                    std::to_wstring(r.failed.size())});
                    if (!r.updated.empty()) msg += L"\n" + joinNames(r.updated);
                    if (!r.failed.empty()) msg += L"\n" + tr("mods.updatefailedlist") + joinNames(r.failed);
                    showStatus(r.failed.empty() ? InfoBarSeverity::Success : InfoBarSeverity::Warning, tr("mods.updateall"), msg);
                    reloadInstalled(true);
                });
            },
            bgError());
    }

    static std::wstring joinNames(const std::vector<std::wstring>& v) {
        std::wstring s;
        for (size_t i = 0; i < v.size(); i++) s += (i ? L", " : L"") + v[i];
        return s;
    }

    // ------------------------------------------------------------ explorar

    void search(const std::wstring& query) { runSearch(queryFromFilters(query), false); }

    void loadMore() {
        WorkshopQuery q = lastQuery;
        q.page += 1;
        runSearch(q, true);
    }

    void runSearch(const WorkshopQuery& wq, bool append) {
        uint64_t gen = ++searchGeneration;
        lastQuery = wq;
        std::wstring query = wq.text;
        searchRing.IsActive(true);
        if (moreButton) moreButton.IsEnabled(false);
        exploreInfo.Text(tr("mods.searching"));
        bool needIds = knownIds.empty();
        fs::path ref = refWorkshop;
        std::wstring v = tml;
        runInBackground(
            [this, gen, query, wq, append, needIds, ref, v] {
                WorkshopCache ids;
                if (needIds) {
                    ids = workshopCacheFromFolder(ref, v);
                    for (auto& kv : loadWorkshopCache(workshopCachePath())) ids[kv.first] = kv.second;
                }
                std::wstring err;
                auto items = fetchWorkshopSearch(wq, &err);
                ui([this, gen, query, append, items, err, ids] {
                    if (gen != searchGeneration) return;
                    for (auto& kv : ids) knownIds.emplace(kv.first, kv.second);
                    searchRing.IsActive(false);
                    if (moreButton) moreButton.IsEnabled(true);
                    if (!items) {
                        exploreInfo.Text(tr("mods.searchfail") + L": " + err);
                        return;
                    }
                    if (!append) lastResults.clear();
                    std::set<std::wstring> seen;
                    for (auto& r : lastResults) seen.insert(r.id);
                    for (auto& r : *items)
                        if (seen.insert(r.id).second) lastResults.push_back(r);
                    // El Workshop da 30 por pagina: si llego una pagina llena, puede haber mas.
                    if (moreButton) moreButton.Visibility(items->size() >= 30 ? Visibility::Visible : Visibility::Collapsed);
                    std::wstring q = trim(query);
                    if (lastResults.empty()) exploreInfo.Text(tr("mods.noresults"));
                    else if (q.empty()) exploreInfo.Text(trf("mods.showing", {std::to_wstring(lastResults.size())}));
                    else exploreInfo.Text(trf("mods.results", {std::to_wstring(lastResults.size()), q}));
                    refreshResultCards();
                });
            },
            [this, gen](const std::wstring& e) {
                ui([this, gen, e] {
                    if (gen != searchGeneration) return;
                    searchRing.IsActive(false);
                    if (moreButton) moreButton.IsEnabled(true);
                    exploreInfo.Text(tr("mods.searchfail") + L": " + e);
                });
            });
    }

    bool isInstalled(const WorkshopItem& it) const {
        auto k = knownIds.find(it.id);
        return k != knownIds.end() && installedNames.count(k->second.name);
    }

    static std::wstring compactCount(int64_t n) {
        wchar_t buf[32];
        if (n >= 1000000) swprintf(buf, 32, L"%.1fM", n / 1000000.0);
        else if (n >= 1000) swprintf(buf, 32, L"%.1fK", n / 1000.0);
        else swprintf(buf, 32, L"%lld", (long long)n);
        return buf;
    }

    void refreshResultCards() {
        if (!results) return;
        results.Items().Clear();
        cardActions.clear();
        auto p = current();
        targetText.Text(p ? trf("mods.target", {p->name}) : L"");
        for (auto& it : lastResults) results.Items().Append(resultCard(it));
    }

    UIElement resultCard(const WorkshopItem& it) {
        StackPanel p;
        p.Width(200);
        p.Spacing(6);
        Border pic;
        pic.Width(200);
        pic.Height(200);  // las miniaturas del Workshop son cuadradas: sin recorte
        pic.CornerRadius(CornerRadiusHelper::FromUniformRadius(6));
        if (auto br = resource<Media::Brush>(L"ControlFillColorSecondaryBrush")) pic.Background(br);
        if (!it.previewUrl.empty()) {
            try {
                Image img;
                img.Stretch(Media::Stretch::Uniform);
                img.HorizontalAlignment(HorizontalAlignment::Center);
                img.VerticalAlignment(VerticalAlignment::Center);
                Media::Imaging::BitmapImage bmp;
                bmp.DecodePixelWidth(400);
                bmp.UriSource(winrt::Windows::Foundation::Uri(it.previewUrl));
                img.Source(bmp);
                pic.Child(img);
            } catch (...) {
            }
        }
        p.Children().Append(pic);
        TextBlock title;
        title.Text(it.title);
        title.FontWeight(winrt::Microsoft::UI::Text::FontWeights::SemiBold());
        title.TextTrimming(TextTrimming::CharacterEllipsis);
        p.Children().Append(title);
        TextBlock desc;
        desc.Text(it.description);
        desc.FontSize(12);
        desc.Opacity(0.75);
        desc.TextWrapping(TextWrapping::Wrap);
        desc.MaxLines(3);
        desc.TextTrimming(TextTrimming::CharacterEllipsis);
        desc.Height(48);
        p.Children().Append(desc);
        if (it.subscriptions >= 0) {
            TextBlock subs;
            subs.Text(trf("mods.subs", {compactCount(it.subscriptions)}));
            subs.FontSize(12);
            subs.Opacity(0.7);
            p.Children().Append(subs);
        }
        StackPanel row;
        row.Orientation(Orientation::Horizontal);
        row.Spacing(4);
        if (isInstalled(it)) {
            Button done;
            done.Content(iconText(L"", tr("mods.isinstalled")));
            done.IsEnabled(false);
            row.Children().Append(done);
        } else {
            WorkshopItem copy = it;
            auto install = makeButton(L"", tr("mods.install"), [this, copy] { installItem(copy); }, true);
            install.IsEnabled(!busy);
            cardActions.push_back(install);
            row.Children().Append(install);
        }
        HyperlinkButton link;
        link.Content(box_value(tr("mods.viewsteam")));
        try {
            link.NavigateUri(winrt::Windows::Foundation::Uri(L"https://steamcommunity.com/sharedfiles/filedetails/?id=" + it.id));
        } catch (...) {
        }
        row.Children().Append(link);
        p.Children().Append(row);
        Border b = card(p);
        b.Padding(ThicknessHelper::FromUniformLength(10));
        b.Margin(ThicknessHelper::FromUniformLength(4));
        return b;
    }
};
