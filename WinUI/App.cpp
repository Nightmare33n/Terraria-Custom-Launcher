// Gestor de servidor tModLoader - interfaz WinUI 3 (C++/WinRT, sin XAML)
#include "pch.h"

#include <commctrl.h>

#include <memory>
#include <winrt/Windows.Graphics.h>

#include "Core.h"
#include "FileAssoc.h"
#include "ModpacksPage.h"
#include "ModsPage.h"
#include "SelfTest.h"
#include "ServerPage.h"
#include "SettingsPage.h"
#include "Strings.h"
#include "Updater.h"
#include "Ddns.h"
#include "UiHelpers.h"

// ---------------------------------------------------------------- ventana principal

static std::optional<fs::path> g_pendingFile;  // .tmpack recibido al abrir la app

static BOOL CALLBACK findOwnWindow(HWND h, LPARAM out) {
    wchar_t cls[64];
    GetClassNameW(h, cls, 64);
    if (std::wstring(cls) == L"WinUIDesktopWin32WindowClass") {
        *(HWND*)out = h;
        return FALSE;
    }
    return TRUE;
}

struct MainWindow {
    Window window{nullptr};
    NavigationView nav{nullptr};
    ServerPage serverPage;
    ModpacksPage modpacksPage;
    Grid serverRoot{nullptr};
    UIElement modpacksRoot{nullptr};
    ModsPage modsPage;
    UIElement modsRoot{nullptr};
    bool allowClose = false;
    HWND hwnd = nullptr;

    // Otra copia de la app (doble clic en un .tmpack) nos pasa la ruta con WM_COPYDATA.
    static LRESULT CALLBACK subclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR self) {
        if (msg == WM_COPYDATA) {
            auto* cds = (COPYDATASTRUCT*)lp;
            if (cds && cds->dwData == kCopyDataTmpack && cds->lpData && cds->cbData >= sizeof(wchar_t) &&
                cds->cbData <= 32768 * sizeof(wchar_t)) {
                // Leer solo cbData bytes (no confiar en que venga terminado en NUL).
                std::wstring path((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
                while (!path.empty() && path.back() == L'\0') path.pop_back();
                fs::path file = path;
                auto* mw = (MainWindow*)self;
                Dispatching::DispatcherQueue::GetForCurrentThread().TryEnqueue([mw, file] { mw->openTmpack(file); });
                return TRUE;
            }
        }
        return DefSubclassProc(h, msg, wp, lp);
    }

    void openTmpack(const fs::path& file) {
        nav.SelectedItem(nav.MenuItems().GetAt(1));  // Modpacks
        modpacksPage.importFile(file);
    }

    SettingsPage settingsPage;
    UIElement settingsRoot{nullptr};
    InfoBar updateBar{nullptr};              // aviso de version nueva (arriba de todo)
    std::optional<ReleaseInfo> pendingRelease;
    bool updating = false;
    TextBlock updateStatus{nullptr};         // texto en Ajustes

    void ui(std::function<void()> fn) {
        Dispatching::DispatcherQueue::GetForCurrentThread().TryEnqueue([fn] { fn(); });
    }

    // Consulta GitHub en segundo plano. manual: desde el boton de Ajustes (avisa tambien si no hay nada).
    void checkForUpdates(bool manual) {
        auto q = Dispatching::DispatcherQueue::GetForCurrentThread();
        if (manual && updateStatus) updateStatus.Text(tr("upd.searching"));
        runInBackground(
            [this, manual, q] {
                std::wstring err;
                auto rel = fetchLatestRelease(&err);
                q.TryEnqueue([this, manual, rel, err] {
                    if (rel && isNewer(rel->version, kAppVersion)) {
                        pendingRelease = rel;
                        showUpdateBar();
                        if (updateStatus) updateStatus.Text(tr("upd.newversion") + rel->version);
                    } else if (manual && updateStatus) {
                        updateStatus.Text(rel ? tr("upd.uptodate") + std::wstring(kAppVersion) + L")." : err);
                    }
                });
            },
            nullptr);
    }

    void showUpdateBar() {
        if (!updateBar || !pendingRelease) return;
        updateBar.Severity(InfoBarSeverity::Informational);
        updateBar.Title(tr("upd.version") + pendingRelease->version + tr("upd.available"));
        std::wstring notes = pendingRelease->notes;
        if (notes.size() > 300) notes = notes.substr(0, 300) + L"...";
        updateBar.Message(notes);
        Button go;
        go.Content(box_value(tr("common.update")));
        go.Click([this](IInspectable const&, RoutedEventArgs const&) { startUpdate(); });
        updateBar.ActionButton(go);
        updateBar.IsOpen(true);
    }

    void startUpdate() {
        if (!pendingRelease || updating) return;
        if (serverPage.active() || modpacksPage.busy || modsPage.busy) {
            updateBar.Severity(InfoBarSeverity::Warning);
            updateBar.Message(tr("upd.stopfirst"));
            return;
        }
        updating = true;
        updateBar.ActionButton(nullptr);
        updateBar.Message(tr("upd.downloading"));
        ReleaseInfo rel = *pendingRelease;
        auto q = Dispatching::DispatcherQueue::GetForCurrentThread();
        runInBackground(
            [this, rel, q] {
                fs::path staging;
                std::wstring err;
                bool ok = downloadAndStage(rel, staging, [this, q](double, const std::wstring& d) {
                    q.TryEnqueue([this, d] { updateBar.Message(d); });
                }, &err);
                q.TryEnqueue([this, ok, staging, err] { finishUpdate(ok, staging, err); });
            },
            [this, q](const std::wstring& e) {
                q.TryEnqueue([this, e] {
                    updating = false;
                    updateBar.Severity(InfoBarSeverity::Error);
                    updateBar.Message(e);
                });
            });
    }

    fs::path stagedUpdate;  // descargada y verificada, esperando a que se pueda instalar

    void finishUpdate(bool ok, const fs::path& staging, const std::wstring& err) {
        if (!ok) {
            updating = false;
            updateBar.Severity(InfoBarSeverity::Error);
            updateBar.Message(err);
            return;
        }
        stagedUpdate = staging;
        installStaged();
    }

    // Instala la version descargada solo si no hay servidor ni trabajos de Modpacks
    // (pueden haber empezado mientras se descargaba).
    void installStaged() {
        if (stagedUpdate.empty()) return;
        if (serverPage.active() || modpacksPage.busy || modsPage.busy) {
            updating = false;
            updateBar.Severity(InfoBarSeverity::Warning);
            updateBar.Message(tr("upd.stopfirst"));
            Button now;
            now.Content(box_value(tr("upd.installnow")));
            now.Click([this](IInspectable const&, RoutedEventArgs const&) { installStaged(); });
            updateBar.ActionButton(now);
            updateBar.IsOpen(true);
            return;
        }
        fs::path staging = stagedUpdate;
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        fs::path appDir = fs::path(exe).parent_path();
        if (!looksLikeAppDir(appDir)) {
            updating = false;
            updateBar.Severity(InfoBarSeverity::Error);
            updateBar.Message(tr("upd.noappdir"));
            return;
        }
        // El exe nuevo se llama TerrariaCustomLauncher.exe; se abre ese al terminar.
        fs::path relaunch = appDir / L"TerrariaCustomLauncher.exe";
        auto script = writeApplyScript(staging, appDir, GetCurrentProcessId(), relaunch);
        if (!launchApplyScript(script)) {
            updating = false;
            updateBar.Severity(InfoBarSeverity::Error);
            updateBar.Message(tr("upd.applierfail"));
            return;
        }
        allowClose = true;
        window.Close();  // el actualizador espera a que la app se cierre, copia y la vuelve a abrir
    }

    // ------------------------------------------------------------ DNS dinamico (DuckDNS)

    Dispatching::DispatcherQueueTimer ddnsTimer{nullptr};
    TextBlock ddnsStatus{nullptr};
    std::wstring ddnsLastText;

    void setDdnsStatus(const std::wstring& t) {
        ddnsLastText = t;
        if (ddnsStatus) ddnsStatus.Text(t);
    }

    // Avisa a DuckDNS (en segundo plano). Sin "ip": DuckDNS usa la IP publica actual.
    void runDdnsUpdate() {
        Config c = loadConfig();
        if (!c.ddnsEnabled) return;
        std::wstring domain = c.ddnsDomain, token = unprotectSecret(c.ddnsTokenStored);
        auto q = Dispatching::DispatcherQueue::GetForCurrentThread();
        runInBackground(
            [this, domain, token, q] {
                auto r = updateDuckDns(domain, token);
                auto d = normalizeDuckDomain(domain);
                std::wstring text = r.ok ? trf("ddns.ok", {(d ? *d : domain) + L".duckdns.org", r.ip}) : r.error;
                q.TryEnqueue([this, text] { setDdnsStatus(text); });
            },
            nullptr);
    }

    void startDdnsTimer() {
        if (!ddnsTimer) {
            ddnsTimer = Dispatching::DispatcherQueue::GetForCurrentThread().CreateTimer();
            ddnsTimer.Interval(std::chrono::minutes(5));
            ddnsTimer.Tick([this](auto&&, auto&&) { runDdnsUpdate(); });
        }
        ddnsTimer.Start();
        runDdnsUpdate();
    }

    UIElement buildDdnsSection() {
        Config c = loadConfig();
        StackPanel p;
        p.Spacing(12);
        p.Children().Append(heading(tr("ddns.title")));
        TextBlock desc;
        desc.Text(tr("ddns.desc"));
        desc.TextWrapping(TextWrapping::Wrap);
        desc.Opacity(0.8);
        p.Children().Append(desc);
        ToggleSwitch on;
        on.Header(box_value(tr("ddns.enable")));
        on.IsOn(c.ddnsEnabled);
        TextBox domain;
        domain.Header(box_value(tr("ddns.domain")));
        domain.PlaceholderText(L"nightmare");
        domain.Text(c.ddnsDomain);
        domain.MaxWidth(360);
        domain.HorizontalAlignment(HorizontalAlignment::Left);
        PasswordBox token;
        token.Header(box_value(tr("ddns.token")));
        token.PlaceholderText(c.ddnsTokenStored.empty() ? L"xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx" : tr("ddns.tokensaved"));
        token.MaxWidth(360);
        token.HorizontalAlignment(HorizontalAlignment::Left);
        ddnsStatus = TextBlock();
        ddnsStatus.TextWrapping(TextWrapping::Wrap);
        ddnsStatus.Opacity(0.85);
        ddnsStatus.Text(ddnsLastText);
        auto save = makeButton(L"\uE74E", tr("ddns.savetest"), [this, on, domain, token] {
            auto d = normalizeDuckDomain(std::wstring(domain.Text()));
            if (on.IsOn() && !d) {
                setDdnsStatus(tr("ddns.err.config"));
                return;
            }
            std::wstring newToken(token.Password());
            updateConfig([&](Config& x) {
                x.ddnsEnabled = on.IsOn();
                x.ddnsDomain = d ? *d : std::wstring(domain.Text());
                if (!newToken.empty()) x.ddnsTokenStored = protectSecret(newToken);  // vacio = se conserva el guardado
            });
            token.Password(L"");
            if (on.IsOn()) {
                setDdnsStatus(tr("ddns.checking"));
                startDdnsTimer();
            } else {
                if (ddnsTimer) ddnsTimer.Stop();
                setDdnsStatus(L"");
            }
        });
        for (UIElement e : std::initializer_list<UIElement>{on, domain, token, save, ddnsStatus}) p.Children().Append(e);
        return card(p);
    }

    UIElement buildUpdatesSection() {
        StackPanel p;
        p.Spacing(12);
        p.Children().Append(heading(tr("upd.title")));
        TextBlock ver;
        ver.Text(tr("upd.installed") + std::wstring(kAppVersion));
        p.Children().Append(ver);
        updateStatus = TextBlock();
        updateStatus.Opacity(0.8);
        updateStatus.TextWrapping(TextWrapping::Wrap);
        if (pendingRelease) updateStatus.Text(tr("upd.newversion") + pendingRelease->version);
        p.Children().Append(updateStatus);
        auto check = makeButton(L"\uE895", tr("upd.check"), [this] { checkForUpdates(true); });
        p.Children().Append(check);
        ToggleSwitch auto_;
        auto_.Header(box_value(tr("upd.checkonstart")));
        auto_.IsOn(loadConfig().checkUpdates);
        auto_.Toggled([auto_](IInspectable const&, RoutedEventArgs const&) {
            Config c = loadConfig();
            c.checkUpdates = auto_.IsOn();
            saveConfig(c);
        });
        p.Children().Append(auto_);
        return card(p);
    }

    void create() {
        window = Window();
        window.Title(tr("app.title"));
        window.AppWindow().Resize(winrt::Windows::Graphics::SizeInt32{1200, 780});
        window.AppWindow().Closing([this](Windowing::AppWindow const&, Windowing::AppWindowClosingEventArgs const& a) {
            if (allowClose) return;
            if (modpacksPage.busy || modsPage.busy) {
                a.Cancel(true);
                busyOnClose();
                return;
            }
            // Tambien en el instante entre que el servidor se cierra y la app termina de restaurar enabled.json.
            if (!serverPage.active()) return;
            a.Cancel(true);
            confirmExit();
        });
        // La ventana se cerro de verdad: si algo deja el proceso colgado, termina solo en 5 s
        // (una copia sin ventana bloquearia sus archivos y las actualizaciones).
        window.Closed([](auto&&, auto&&) { startExitWatchdog(5000); });
        window.ExtendsContentIntoTitleBar(true);
        auto atb = window.AppWindow().TitleBar();
        atb.PreferredHeightOption(Windowing::TitleBarHeightOption::Tall);
        atb.ButtonBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());
        atb.ButtonInactiveBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());

        modpacksPage.onHost = [this](const std::optional<Instance>& inst) {
            serverPage.selectProfile(inst);
            nav.SelectedItem(nav.MenuItems().GetAt(0));
        };
        modpacksPage.onInstancesChanged = [this] { serverPage.refreshProfiles(); };
        modpacksPage.isHosting = [this](const fs::path& dir) { return serverPage.hosting(dir); };
        // Los servidores propios de las instancias tambien tienen sus mods (carpeta Servidor\Mods).
        modsPage.extraProfiles = [] {
            std::vector<ModProfile> extra;
            for (auto& inst : listInstances())
                if (hasServerSide(inst)) {
                    fs::path dir = serverSaveDir(inst);
                    extra.push_back({inst.name + tr("inst.srvtag"), dir / L"Mods", std::nullopt, dir});
                }
            return extra;
        };
        modsPage.isHosting = [this](const std::optional<fs::path>& saveDir) {
            return serverPage.active() && serverPage.runningSaveDir == saveDir;
        };
        settingsPage.buildUpdates = [this] { return buildUpdatesSection(); };
        settingsPage.buildDdns = [this] { return buildDdnsSection(); };
        serverPage.onServerStarting = [this] { runDdnsUpdate(); };
        settingsPage.onAppearanceChanged = [this] {
            // Reconstruir con el idioma/tema nuevo, quedandose en Ajustes; el servidor sigue igual.
            auto q = Dispatching::DispatcherQueue::GetForCurrentThread();
            q.TryEnqueue([this] { buildContent(kSettingsPage); });
        };

        buildContent(0);

        // Recibir archivos de otra copia antes de mostrarse, para no perder ninguno.
        EnumThreadWindows(GetCurrentThreadId(), findOwnWindow, (LPARAM)&hwnd);
        if (hwnd) SetWindowSubclass(hwnd, subclassProc, 1, (DWORD_PTR)this);
        // Icono de la ventana (barra de tareas, Alt+Tab): el del .exe, en sus tamanos.
        if (hwnd) {
            HINSTANCE mod = GetModuleHandleW(nullptr);
            auto bigIcon = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                         GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
            auto smallIcon = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                           GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
            if (bigIcon) SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)bigIcon);
            if (smallIcon) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);
        }
        window.Activate();

        registerTmpackAssociation();
        if (g_pendingFile) openTmpack(*g_pendingFile);
        if (loadConfig().checkUpdates) checkForUpdates(false);
        if (loadConfig().ddnsEnabled) startDdnsTimer();
    }

    // Arma toda la interfaz con el idioma y el tema de la configuracion. selected: 0 servidor, 1 modpacks, 2 ajustes.
    // Indice de pagina para buildContent: 0 Servidor, 1 Instancias, 2 Mods; Ajustes va en el pie.
    static constexpr int kSettingsPage = -1;

    void buildContent(int selected) {
        auto queue = Dispatching::DispatcherQueue::GetForCurrentThread();
        Config cfg = loadConfig();
        setLanguage(languageFromCode(cfg.language));
        oledMode() = cfg.theme == L"oled";

        serverRoot = serverPage.build(queue);
        modpacksRoot = modpacksPage.build(queue, window);
        modsRoot = modsPage.build(queue);
        settingsRoot = settingsPage.build();

        nav = NavigationView();
        nav.IsSettingsVisible(false);
        nav.IsBackButtonVisible(NavigationViewBackButtonVisible::Collapsed);
        nav.PaneDisplayMode(NavigationViewPaneDisplayMode::Left);
        nav.OpenPaneLength(200);
        auto item = [](const wchar_t* glyph, const std::wstring& text) {
            NavigationViewItem it;
            FontIcon icon;
            icon.Glyph(glyph);
            it.Icon(icon);
            it.Content(box_value(text));
            return it;
        };
        nav.MenuItems().Append(item(L"\uE968", tr("nav.server")));
        nav.MenuItems().Append(item(L"\uE7B8", tr("inst.nav")));
        nav.MenuItems().Append(item(L"\uEA86", tr("mods.nav")));
        nav.FooterMenuItems().Append(item(L"\uE713", tr("nav.settings")));
        nav.SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const&) {
            auto sel = nav.SelectedItem();
            if (sel == nav.MenuItems().GetAt(0)) {
                serverPage.refreshProfiles();
                nav.Content(serverRoot);
            } else if (sel == nav.MenuItems().GetAt(1)) {
                modpacksPage.refresh();
                nav.Content(modpacksRoot);
            } else if (sel == nav.MenuItems().GetAt(2)) {
                modsPage.refresh();
                nav.Content(modsRoot);
            } else {
                nav.Content(settingsRoot);
            }
        });
        nav.SelectedItem(selected == kSettingsPage ? nav.FooterMenuItems().GetAt(0) : nav.MenuItems().GetAt(selected));

        // Barra de titulo propia (los botones de ventana los dibuja el sistema).
        Grid titleBar;
        titleBar.Height(48);
        titleBar.Padding(ThicknessHelper::FromLengths(16, 0, 0, 0));
        StackPanel titleContent;
        titleContent.Orientation(Orientation::Horizontal);
        titleContent.Spacing(12);
        titleContent.VerticalAlignment(VerticalAlignment::Center);
        // Logo junto al titulo (icon-32.png va junto al .exe); si no esta, el control de juego.
        UIElement titleIcon{nullptr};
        {
            wchar_t exePath[MAX_PATH];
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            fs::path logo = fs::path(exePath).parent_path() / L"icon-32.png";
            std::error_code lec;
            if (fs::exists(logo, lec)) {
                titleIcon = pngImage(logo, 20);
            } else {
                FontIcon fi;
                fi.Glyph(L"\uE7FC");
                fi.FontSize(16);
                titleIcon = fi;
            }
        }
        TextBlock titleText;
        titleText.Text(tr("app.title"));
        if (auto st = resource<Style>(L"CaptionTextBlockStyle")) titleText.Style(st);
        titleContent.Children().Append(titleIcon);
        titleContent.Children().Append(titleText);
        titleBar.Children().Append(titleContent);

        Grid outer;
        RowDefinition tRow;
        tRow.Height(GridLengthHelper::Auto());
        RowDefinition uRow;
        uRow.Height(GridLengthHelper::Auto());
        RowDefinition cRow;
        cRow.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        outer.RowDefinitions().Append(tRow);
        outer.RowDefinitions().Append(uRow);
        outer.RowDefinitions().Append(cRow);
        outer.Children().Append(titleBar);
        updateBar = InfoBar();
        updateBar.IsClosable(true);
        updateBar.IsOpen(false);
        updateBar.Margin(ThicknessHelper::FromLengths(16, 0, 16, 8));
        Grid::SetRow(updateBar, 1);
        outer.Children().Append(updateBar);
        if (pendingRelease && !updating) showUpdateBar();
        Grid::SetRow(nav, 2);
        outer.Children().Append(nav);

        // Ctrl+, abre Ajustes desde cualquier pagina (en la raiz: se vuelve a poner en cada reconstruccion).
        Input::KeyboardAccelerator toSettings;
        toSettings.Key((winrt::Windows::System::VirtualKey)188);  // VK_OEM_COMMA
        toSettings.Modifiers(winrt::Windows::System::VirtualKeyModifiers::Control);
        toSettings.Invoked([this](Input::KeyboardAccelerator const&, Input::KeyboardAcceleratorInvokedEventArgs const& a) {
            a.Handled(true);
            if (nav) nav.SelectedItem(nav.FooterMenuItems().GetAt(0));
        });
        outer.KeyboardAccelerators().Append(toSettings);
        outer.KeyboardAcceleratorPlacementMode(Input::KeyboardAcceleratorPlacementMode::Hidden);

        applyTheme(cfg.theme, outer);
        window.Content(outer);
        window.SetTitleBar(titleBar);
    }

    void applyTheme(const std::wstring& theme, Grid const& outer) {
        ElementTheme et = theme == L"light" ? ElementTheme::Light
                          : (theme == L"dark" || theme == L"oled") ? ElementTheme::Dark
                                                                   : ElementTheme::Default;
        outer.RequestedTheme(et);
        if (theme == L"oled") {
            // Negro puro: sin Mica y con los fondos del menu en negro.
            window.SystemBackdrop(nullptr);
            auto black = solidBrush(0, 0, 0);
            outer.Background(black);
            for (auto key : {L"NavigationViewContentBackground", L"NavigationViewDefaultPaneBackground",
                             L"NavigationViewExpandedPaneBackground", L"NavigationViewTopPaneBackground"})
                nav.Resources().Insert(box_value(key), black);
            nav.Background(black);
        } else {
            window.SystemBackdrop(Media::MicaBackdrop());
        }
        // Color de los botones de la ventana segun el tema efectivo.
        bool dark = et == ElementTheme::Dark ||
                    (et == ElementTheme::Default && Application::Current().RequestedTheme() == ApplicationTheme::Dark);
        auto atb = window.AppWindow().TitleBar();
        auto fg = dark ? winrt::Microsoft::UI::Colors::White() : winrt::Microsoft::UI::Colors::Black();
        atb.ButtonForegroundColor(fg);
        atb.ButtonHoverForegroundColor(fg);
        atb.ButtonHoverBackgroundColor(dark ? winrt::Windows::UI::Color{40, 255, 255, 255} : winrt::Windows::UI::Color{30, 0, 0, 0});
        atb.ButtonInactiveForegroundColor(dark ? winrt::Windows::UI::Color{255, 140, 140, 140} : winrt::Windows::UI::Color{255, 120, 120, 120});
    }

    fire_and_forget busyOnClose() {
        ContentDialog d;
        d.XamlRoot(window.Content().XamlRoot());
        d.Title(box_value(tr("app.busy.title")));
        d.Content(box_value(tr("app.busy.msg")));
        d.CloseButtonText(tr("common.ok"));
        co_await showDialog(d);
    }

    fire_and_forget confirmExit() {
        ContentDialog d;
        d.XamlRoot(window.Content().XamlRoot());
        d.Title(box_value(tr("app.exit.title")));
        d.Content(box_value(tr("app.exit.msg")));
        d.PrimaryButtonText(tr("app.exit.confirm"));
        d.CloseButtonText(tr("common.cancel"));
        d.DefaultButton(ContentDialogButton::Primary);
        if (co_await showDialog(d) == ContentDialogResult::Primary) {
            serverPage.requestStopThen([this] {
                allowClose = true;
                window.Close();
            });
        }
    }
};

// ---------------------------------------------------------------- aplicacion

struct App : ApplicationT<App, Markup::IXamlMetadataProvider> {
    void OnLaunched(LaunchActivatedEventArgs const&) {
        Resources().MergedDictionaries().Append(XamlControlsResources());
        m_main = std::make_unique<MainWindow>();
        m_main->create();
    }

    Markup::IXamlType GetXamlType(winrt::Windows::UI::Xaml::Interop::TypeName const& type) {
        return m_provider.GetXamlType(type);
    }
    Markup::IXamlType GetXamlType(hstring const& fullName) { return m_provider.GetXamlType(fullName); }
    com_array<Markup::XmlnsDefinition> GetXmlnsDefinitions() { return m_provider.GetXmlnsDefinitions(); }

private:
    winrt::Microsoft::UI::Xaml::XamlTypeInfo::XamlControlsXamlMetaDataProvider m_provider;
    std::unique_ptr<MainWindow> m_main;
};

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && isHelperInvocation(argc, argv)) return helperMain(argc, argv);
    if (argv && argc >= 4 && std::wstring(argv[1]) == L"--selftest") return runSelfTests(argv[2], argv[3]);
    g_pendingFile = argv ? tmpackFromArgs(argc, argv) : std::nullopt;
    // --sin-instancia-unica: para pruebas, abre otra copia aunque la app ya este abierta.
    bool separate = false;
    for (int i = 1; argv && i < argc; i++) separate |= std::wstring(argv[i]) == L"--sin-instancia-unica";
    if (!separate && forwardToRunningInstance(g_pendingFile)) return 0;

    init_apartment(apartment_type::single_threaded);
    Application::Start([](auto&&) { make<App>(); });
    return 0;
}
