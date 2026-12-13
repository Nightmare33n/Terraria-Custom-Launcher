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
        nav.SelectedItem(nav.MenuItems().GetAt(1));
        modpacksPage.importFile(file);
    }

    void create() {
        auto queue = Dispatching::DispatcherQueue::GetForCurrentThread();
        window = Window();
        window.Title(L"Servidor tModLoader");
        window.SystemBackdrop(Media::MicaBackdrop());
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

        serverRoot = serverPage.build(queue);
        modpacksRoot = modpacksPage.build(queue, window);
        modpacksPage.onHost = [this](const Instance& inst) {
            serverPage.selectProfile(inst);
            nav.SelectedItem(nav.MenuItems().GetAt(0));
        };
        modpacksPage.onInstancesChanged = [this] { serverPage.refreshProfiles(); };
        modpacksPage.isHosting = [this](const fs::path& dir) { return serverPage.hosting(dir); };

        nav = NavigationView();
        nav.IsSettingsVisible(false);
        nav.IsBackButtonVisible(NavigationViewBackButtonVisible::Collapsed);
        nav.PaneDisplayMode(NavigationViewPaneDisplayMode::Left);
        nav.OpenPaneLength(200);
        auto item = [](const wchar_t* glyph, const wchar_t* text) {
            NavigationViewItem it;
            FontIcon icon;
            icon.Glyph(glyph);
            it.Icon(icon);
            it.Content(box_value(text));
            return it;
        };
        nav.MenuItems().Append(item(L"", L"Servidor"));
        nav.MenuItems().Append(item(L"", L"Modpacks"));
        nav.SelectionChanged([this](NavigationView const&, NavigationViewSelectionChangedEventArgs const&) {
            bool server = nav.SelectedItem() == nav.MenuItems().GetAt(0);
            if (server) serverPage.refreshProfiles();
            else modpacksPage.refresh();
            nav.Content(server ? UIElement(serverRoot) : modpacksRoot);
        });
        nav.SelectedItem(nav.MenuItems().GetAt(0));

        // Barra de titulo propia sobre el fondo Mica (los botones de ventana los dibuja el sistema).
        Grid titleBar;
        titleBar.Height(48);
        titleBar.Padding(ThicknessHelper::FromLengths(16, 0, 0, 0));
        StackPanel titleContent;
        titleContent.Orientation(Orientation::Horizontal);
        titleContent.Spacing(12);
        titleContent.VerticalAlignment(VerticalAlignment::Center);
        FontIcon titleIcon;
        titleIcon.Glyph(L"");
        titleIcon.FontSize(16);
        TextBlock titleText;
        titleText.Text(L"Servidor tModLoader");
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

        window.ExtendsContentIntoTitleBar(true);
        window.SetTitleBar(titleBar);
        auto atb = window.AppWindow().TitleBar();
        atb.PreferredHeightOption(Windowing::TitleBarHeightOption::Tall);
        atb.ButtonBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());
        atb.ButtonInactiveBackgroundColor(winrt::Microsoft::UI::Colors::Transparent());

        window.Content(outer);

        // Recibir archivos de otra copia antes de mostrarse, para no perder ninguno.
        EnumThreadWindows(GetCurrentThreadId(), findOwnWindow, (LPARAM)&hwnd);
        if (hwnd) SetWindowSubclass(hwnd, subclassProc, 1, (DWORD_PTR)this);
        window.Activate();

        registerTmpackAssociation();
        if (g_pendingFile) openTmpack(*g_pendingFile);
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
