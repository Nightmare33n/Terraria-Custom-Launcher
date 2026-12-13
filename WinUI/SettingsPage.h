#pragma once
// Pagina "Ajustes": tema, idioma y actualizaciones.

#include <functional>

#include "Core.h"
#include "Strings.h"
#include "UiHelpers.h"

struct SettingsPage {
    std::function<void()> onAppearanceChanged;  // tema o idioma cambiados: la ventana se reconstruye
    std::function<UIElement()> buildUpdates;    // seccion de actualizaciones (la arma la ventana)
    std::function<UIElement()> buildDdns;       // seccion del DNS dinamico (la arma la ventana)
    Grid root{nullptr};
    bool loading = false;

    UIElement build() {
        Config cfg = loadConfig();
        root = Grid();
        root.Padding(ThicknessHelper::FromLengths(20, 4, 20, 20));
        ScrollViewer sv;
        StackPanel p;
        p.Spacing(16);
        p.MaxWidth(720);
        p.HorizontalAlignment(HorizontalAlignment::Left);
        TextBlock title;
        title.Text(tr("settings.title"));
        if (auto st = resource<Style>(L"TitleTextBlockStyle")) title.Style(st);
        p.Children().Append(title);

        // Apariencia
        StackPanel look;
        look.Spacing(12);
        look.Children().Append(heading(tr("settings.appearance")));
        loading = true;
        ComboBox cTheme;
        cTheme.Header(box_value(tr("settings.theme")));
        cTheme.MinWidth(280);
        const wchar_t* themes[] = {L"system", L"light", L"dark", L"oled"};
        const char* themeKeys[] = {"settings.theme.system", "settings.theme.light", "settings.theme.dark", "settings.theme.oled"};
        for (int i = 0; i < 4; i++) {
            cTheme.Items().Append(box_value(tr(themeKeys[i])));
            if (cfg.theme == themes[i]) cTheme.SelectedIndex(i);
        }
        ComboBox cLang;
        cLang.Header(box_value(tr("settings.language")));
        cLang.MinWidth(280);
        const wchar_t* langs[] = {L"", L"es", L"en", L"ja"};
        cLang.Items().Append(box_value(tr("settings.language.system")));
        cLang.Items().Append(box_value(L"Español"));
        cLang.Items().Append(box_value(L"English"));
        cLang.Items().Append(box_value(L"日本語"));
        for (int i = 0; i < 4; i++)
            if (cfg.language == langs[i]) cLang.SelectedIndex(i);
        loading = false;
        cTheme.SelectionChanged([this, cTheme, themes](IInspectable const&, SelectionChangedEventArgs const&) {
            if (loading || cTheme.SelectedIndex() < 0) return;
            Config c = loadConfig();
            c.theme = themes[cTheme.SelectedIndex()];
            saveConfig(c);
            if (onAppearanceChanged) onAppearanceChanged();
        });
        cLang.SelectionChanged([this, cLang, langs](IInspectable const&, SelectionChangedEventArgs const&) {
            if (loading || cLang.SelectedIndex() < 0) return;
            Config c = loadConfig();
            c.language = langs[cLang.SelectedIndex()];
            saveConfig(c);
            if (onAppearanceChanged) onAppearanceChanged();
        });
        look.Children().Append(cTheme);
        look.Children().Append(cLang);
        p.Children().Append(card(look));

        if (buildDdns) p.Children().Append(buildDdns());
        if (buildUpdates) p.Children().Append(buildUpdates());

        sv.Content(p);
        root.Children().Append(sv);
        return root;
    }
};
