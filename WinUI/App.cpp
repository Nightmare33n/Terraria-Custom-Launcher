// Gestor de servidor tModLoader - interfaz WinUI 3 (C++/WinRT, sin XAML)
#include "pch.h"

#include <commctrl.h>

#include <memory>
#include <winrt/Windows.Graphics.h>

#include "Core.h"
#include "FileAssoc.h"
#include "ModpacksPage.h"
#include "SelfTest.h"
#include "ServerPage.h"
#include "SettingsPage.h"
#include "Strings.h"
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

    void create() {
        window = Window();
        window.Title(tr("app.title"));
        window.AppWindow().Resize(winrt::Windows::Graphics::SizeInt32{1200, 780});
        window.AppWindow().Closing([this](Windowing::AppWindow const&, Windowing::AppWindowClosingEventArgs const& a) {
            if (allowClose) return;
            if (modpacksPage.busy) {
                a.Cancel(true);
                busyOnClose();
                return;
            }
            // Tambien en el instante entre que el servidor se cierra y la app termina de restaurar enabled.json.
            if (!serverPage.active()) return;
            a.Cancel(true);
            confirmExit();
        });
        window.ExtendsContentIntoTitleBar(true);
        auto atb = window.AppWindow().TitleBar();
        atb.PreferredHeightOption(Windowing::TitleBarHeightOption::Tall);
        atb.ButtonBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());
        atb.ButtonInactiveBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());

        modpacksPage.onHost = [this](const Instance& inst) {
            serverPage.selectProfile(inst);
            nav.SelectedItem(nav.MenuItems().GetAt(0));
        };
        modpacksPage.onInstancesChanged = [this] { serverPage.refreshProfiles(); };
        modpacksPage.isHosting = [this](const fs::path& dir) { return serverPage.hosting(dir); };
        settingsPage.onAppearanceChanged = [this] {
            // Reconstruir con el idioma/tema nuevo, quedandose en Ajustes; el servidor sigue igual.
            auto q = Dispatching::DispatcherQueue::GetForCurrentThread();
            q.TryEnqueue([this] { buildContent(2); });
        };

        buildContent(0);

        // Recibir archivos de otra copia antes de mostrarse, para no perder ninguno.
        EnumThreadWindows(GetCurrentThreadId(), findOwnWindow, (LPARAM)&hwnd);
        if (hwnd) SetWindowSubclass(hwnd, subclassProc, 1, (DWORD_PTR)this);
        window.Activate();

        registerTmpackAssociation();
        if (g_pendingFile) openTmpack(*g_pendingFile);
    }

    // Arma toda la interfaz con el idioma y el tema de la configuracion. selected: 0 servidor, 1 modpacks, 2 ajustes.
    void buildContent(int selected) {
        auto queue = Dispatching::DispatcherQueue::GetForCurrentThread();
        Config cfg = loadConfig();
        setLanguage(languageFromCode(cfg.language));
        oledMode() = cfg.theme == L"oled";

        serverRoot = serverPage.build(queue);
        modpacksRoot = modpacksPage.build(queue, window);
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
        nav.MenuItems().Append(item(L"\uE7B8", tr("nav.modpacks")));
        nav.FooterMenuItems().Append(item(L"\uE713", tr("nav.settings")));
        nav.SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const&) {
            auto sel = nav.SelectedItem();
            if (sel == nav.MenuItems().GetAt(0)) {
                serverPage.refreshProfiles();
                nav.Content(serverRoot);
            } else if (sel == nav.MenuItems().GetAt(1)) {
                modpacksPage.refresh();
                nav.Content(modpacksRoot);
            } else {
                nav.Content(settingsRoot);
            }
        });
        nav.SelectedItem(selected == 2 ? nav.FooterMenuItems().GetAt(0) : nav.MenuItems().GetAt(selected));

        // Barra de titulo propia (los botones de ventana los dibuja el sistema).
        Grid titleBar;
        titleBar.Height(48);
        titleBar.Padding(ThicknessHelper::FromLengths(16, 0, 0, 0));
        StackPanel titleContent;
        titleContent.Orientation(Orientation::Horizontal);
        titleContent.Spacing(12);
        titleContent.VerticalAlignment(VerticalAlignment::Center);
        FontIcon titleIcon;
        titleIcon.Glyph(L"\uE7FC");
        titleIcon.FontSize(16);
        TextBlock titleText;
        titleText.Text(tr("app.title"));
        if (auto st = resource<Style>(L"CaptionTextBlockStyle")) titleText.Style(st);
        titleContent.Children().Append(titleIcon);
        titleContent.Children().Append(titleText);
        titleBar.Children().Append(titleContent);

        Grid outer;
        RowDefinition tRow;
        tRow.Height(GridLengthHelper::Auto());
        RowDefinition cRow;
        cRow.Height(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        outer.RowDefinitions().Append(tRow);
        outer.RowDefinitions().Append(cRow);
        outer.Children().Append(titleBar);
        Grid::SetRow(nav, 1);
        outer.Children().Append(nav);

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
        d.Title(box_value(L"Hay un trabajo en curso"));
        d.Content(box_value(L"Espera a que termine de importar, exportar o reparar el modpack antes de cerrar."));
        d.CloseButtonText(L"Entendido");
        co_await showDialog(d);
    }

    fire_and_forget confirmExit() {
        ContentDialog d;
        d.XamlRoot(window.Content().XamlRoot());
        d.Title(box_value(L"El servidor sigue encendido"));
        d.Content(box_value(L"Para salir hay que guardar y cerrar el servidor. ¿Lo hago ahora?"));
        d.PrimaryButtonText(L"Guardar, cerrar y salir");
        d.CloseButtonText(L"Cancelar");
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
    if (forwardToRunningInstance(g_pendingFile)) return 0;

    init_apartment(apartment_type::single_threaded);
    Application::Start([](auto&&) { make<App>(); });
    return 0;
}
