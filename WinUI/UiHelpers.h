#pragma once
// Ayudas para construir la interfaz WinUI desde codigo (incluir despues de pch.h).

#include <filesystem>
#include <functional>
#include <thread>
#include <string>
#include <vector>

#include "Strings.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
namespace Media = winrt::Microsoft::UI::Xaml::Media;
namespace Windowing = winrt::Microsoft::UI::Windowing;
namespace Dispatching = winrt::Microsoft::UI::Dispatching;
using winrt::Windows::Foundation::IInspectable;
namespace fs = std::filesystem;

// ---------------------------------------------------------------- ayudas de interfaz

template <typename T>
inline T resource(const wchar_t* key) {
    auto res = Application::Current().Resources();
    auto k = box_value(key);
    if (res.HasKey(k)) return res.Lookup(k).as<T>();
    for (auto const& d : res.MergedDictionaries())
        if (d.HasKey(k)) return d.Lookup(k).as<T>();
    return nullptr;
}

inline UIElement iconText(const wchar_t* glyph, const std::wstring& text) {
    StackPanel p;
    p.Orientation(Orientation::Horizontal);
    p.Spacing(8);
    FontIcon icon;
    icon.Glyph(glyph);
    icon.FontSize(14);
    TextBlock t;
    t.Text(text);
    p.Children().Append(icon);
    p.Children().Append(t);
    return p;
}

inline Button makeButton(const wchar_t* glyph, const std::wstring& text, std::function<void()> onClick,
                         bool accent = false) {
    Button b;
    b.Content(iconText(glyph, text));
    if (accent)
        if (auto s = resource<Style>(L"AccentButtonStyle")) b.Style(s);
    b.Click([onClick](IInspectable const&, RoutedEventArgs const&) { onClick(); });
    return b;
}

// Tema OLED: fondos negro puro (lo pone la ventana principal antes de construir las paginas).
inline bool& oledMode() {
    static bool oled = false;
    return oled;
}

inline Media::SolidColorBrush solidBrush(uint8_t r, uint8_t g, uint8_t b) {
    return Media::SolidColorBrush(winrt::Windows::UI::Color{255, r, g, b});
}

inline Border card(UIElement const& child) {
    Border b;
    if (oledMode()) {
        b.Background(solidBrush(0x08, 0x08, 0x08));
        b.BorderBrush(solidBrush(0x22, 0x22, 0x22));
    } else {
        b.Background(resource<Media::Brush>(L"CardBackgroundFillColorDefaultBrush"));
        b.BorderBrush(resource<Media::Brush>(L"CardStrokeColorDefaultBrush"));
    }
    b.BorderThickness(ThicknessHelper::FromUniformLength(1));
    b.CornerRadius(CornerRadiusHelper::FromUniformRadius(8));
    b.Padding(ThicknessHelper::FromUniformLength(16));
    b.Child(child);
    return b;
}

inline TextBlock heading(const std::wstring& text) {
    TextBlock t;
    t.Text(text);
    if (auto s = resource<Style>(L"SubtitleTextBlockStyle")) t.Style(s);
    return t;
}

// TextBox + boton en una fila; Enter en la caja = clic.
inline Grid inputRow(TextBox const& box, std::vector<Button> const& buttons) {
    Grid g;
    g.ColumnSpacing(8);
    ColumnDefinition c0;
    c0.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
    g.ColumnDefinitions().Append(c0);
    g.Children().Append(box);
    int col = 1;
    for (auto const& b : buttons) {
        ColumnDefinition c;
        c.Width(GridLengthHelper::Auto());
        g.ColumnDefinitions().Append(c);
        Grid::SetColumn(b, col++);
        g.Children().Append(b);
    }
    return g;
}

// WinUI no permite dos ContentDialog abiertos a la vez (lanza y cerraria la app).
// Si ya hay uno, este no se muestra y devuelve None (como Cancelar).
inline bool& dialogOpenFlag() {
    static bool open = false;
    return open;
}

inline winrt::Windows::Foundation::IAsyncOperation<ContentDialogResult> showDialog(ContentDialog d) {
    if (dialogOpenFlag()) co_return ContentDialogResult::None;
    dialogOpenFlag() = true;
    ContentDialogResult r = ContentDialogResult::None;
    try {
        r = co_await d.ShowAsync();
    } catch (...) {
    }
    dialogOpenFlag() = false;
    co_return r;
}

// Hilo de fondo: un error no debe cerrar la app; se reporta con onError (desde ese hilo).
inline void runInBackground(std::function<void()> fn, std::function<void(const std::wstring&)> onError) {
    std::thread([fn, onError] {
        try {
            fn();
        } catch (const winrt::hresult_error& e) {
            if (onError) onError(std::wstring(e.message()));
        } catch (const std::exception& e) {
            std::string m = e.what();
            if (onError) onError(std::wstring(m.begin(), m.end()));
        } catch (...) {
            if (onError) onError(tr("common.unexpected"));
        }
    }).detach();
}

// Imagen desde un PNG del disco, sin suavizar (pixel art ya escalado).
inline Image pngImage(const fs::path& file, double size = 0) {
    Image img;
    img.Stretch(Media::Stretch::Uniform);
    if (size > 0) {
        img.Width(size);
        img.Height(size);
    }
    Media::Imaging::BitmapImage bmp;
    bmp.UriSource(winrt::Windows::Foundation::Uri(L"file:///" + file.generic_wstring()));
    img.Source(bmp);
    return img;
}

// Enter en la caja = accion.
inline void onEnter(TextBox const& box, std::function<void()> action) {
    box.KeyDown([action](IInspectable const&, Input::KeyRoutedEventArgs const& e) {
        if (e.Key() != winrt::Windows::System::VirtualKey::Enter) return;
        e.Handled(true);
        action();
    });
}

inline Grid columns(std::vector<FrameworkElement> const& items, double spacing = 8) {
    Grid g;
    g.ColumnSpacing(spacing);
    int col = 0;
    for (auto const& it : items) {
        ColumnDefinition c;
        c.Width(GridLengthHelper::FromValueAndType(1, GridUnitType::Star));
        g.ColumnDefinitions().Append(c);
        it.HorizontalAlignment(HorizontalAlignment::Stretch);
        Grid::SetColumn(it, col++);
        g.Children().Append(it);
    }
    return g;
}
