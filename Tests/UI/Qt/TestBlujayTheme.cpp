/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibTest/TestCase.h>
#include <UI/Qt/BlujayTheme.h>
#include <UI/Qt/Theme.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QWidget>

using namespace Ladybird;

static constexpr auto CATPPUCCIN_TOML = R"(
mode = "dark"

accent = "#89b4fa"
selection = "#45475a"
muted = "#585b70"

background = "#1e1e2e"
dark_background = "#161622"
darker_background = "#101019"
lighter_background = "#313244"

foreground = "#cdd6f4"
dark_foreground = "#6c7086"
light_foreground = "#bac2de"
)";

static constexpr auto LATTE_TOML = R"(
mode = "light"

accent = "#1e66f5"
selection = "#ccd0da"
muted = "#acb0be"

background = "#eff1f5"
dark_background = "#e3e4e8"
darker_background = "#d7d8dc"
lighter_background = "#dce0e8"

foreground = "#4c4f69"
)";

TEST_CASE(parse_omarchy_colors_toml_reads_dark_and_light_themes)
{
    auto dark = parse_omarchy_colors_toml(QString::fromUtf8(CATPPUCCIN_TOML));
    EXPECT(dark.has_value());
    EXPECT(dark->is_dark);
    EXPECT_EQ(dark->background, QColor("#1e1e2e"));
    EXPECT_EQ(dark->lighter_background, QColor("#313244"));
    EXPECT_EQ(dark->foreground, QColor("#cdd6f4"));
    EXPECT_EQ(dark->accent, QColor("#89b4fa"));
    EXPECT_EQ(dark->selection, QColor("#45475a"));

    auto light = parse_omarchy_colors_toml(QString::fromUtf8(LATTE_TOML));
    EXPECT(light.has_value());
    EXPECT(!light->is_dark);
    EXPECT_EQ(light->background, QColor("#eff1f5"));
    EXPECT_EQ(light->accent, QColor("#1e66f5"));
}

TEST_CASE(contrasting_text_color_picks_readable_foreground_for_pastel_and_deep_accents)
{
    // Bright pastel/neon accents need dark text.
    auto on_catppuccin_blue = contrasting_text_color(QColor("#89b4fa"), QColor("#101019"));
    EXPECT(on_catppuccin_blue.lightness() < 40);

    auto on_hackerman_green = contrasting_text_color(QColor("#82fb9c"));
    EXPECT(on_hackerman_green.lightness() < 40);

    // Deep saturated accents need white text.
    auto on_latte_blue = contrasting_text_color(QColor("#1e66f5"));
    EXPECT_EQ(on_latte_blue, QColor(Qt::white));
}

TEST_CASE(blujay_overlay_color_precedence_respects_private_ladybird_theme_and_omarchy)
{
    auto omarchy = parse_omarchy_colors_toml(QString::fromUtf8(CATPPUCCIN_TOML));
    EXPECT(omarchy.has_value());

    QWidget normal_window;
    QWidget private_window;
    Theme::mark_private_window(private_window);

    WebView::Appearance settings;
    settings.interface_theme = WebView::ThemePreference::System;
    settings.color_theme = WebView::ColorTheme::Neutral;
    Theme::set_interface_theme(settings.interface_theme);
    Theme::set_color_theme(settings.color_theme);

    // 1. Neutral + Omarchy uses Omarchy's full palette with bold accent selection.
    auto omarchy_resolved = resolve_blujay_overlay_colors(normal_window, false, settings, omarchy);
    EXPECT_EQ(omarchy_resolved.backdrop, QColor("#1e1e2e"));
    EXPECT_EQ(omarchy_resolved.accent, QColor("#89b4fa"));
    EXPECT_EQ(omarchy_resolved.selection, QColor("#89b4fa"));
    EXPECT(!omarchy_resolved.selection_border.isValid());
    EXPECT(omarchy_resolved.selection_text.lightness() < 40);

    // 2. Explicit Ladybird Accent Color overrides Omarchy with neutral surfaces and a refined accent/selection.
    settings.interface_theme = WebView::ThemePreference::Dark;
    settings.color_theme = WebView::ColorTheme::Moss;
    Theme::set_interface_theme(settings.interface_theme);
    Theme::set_color_theme(settings.color_theme);
    auto moss_resolved = resolve_blujay_overlay_colors(normal_window, false, settings, omarchy);
    EXPECT(moss_resolved.is_dark);
    EXPECT_NE(moss_resolved.backdrop, QColor("#1e1e2e"));
    EXPECT_NE(moss_resolved.backdrop, Theme::panel().surface);
    EXPECT(moss_resolved.selection_border.isValid());
    EXPECT_EQ(moss_resolved.selection_text, moss_resolved.text);
    EXPECT_EQ(moss_resolved.hover.alpha(), 255);

    // 3. Private window and private folder in a normal window both override Ladybird Color Theme and Omarchy.
    auto private_resolved = resolve_blujay_overlay_colors(private_window, true, settings, omarchy);
    EXPECT_EQ(private_resolved.backdrop, Theme::private_chrome().toolbar);
    EXPECT(!private_resolved.selection_border.isValid());
    EXPECT_EQ(private_resolved.hover.alpha(), 255);
    EXPECT(private_resolved.is_dark);

    auto private_folder_in_normal_window = resolve_blujay_overlay_colors(normal_window, true, settings, omarchy);
    EXPECT_EQ(private_folder_in_normal_window, private_resolved);

    // 4. Explicit Light mode in Ladybird with a dark Omarchy theme keeps neutral Light surfaces and Omarchy accent.
    settings.color_theme = WebView::ColorTheme::Neutral;
    settings.interface_theme = WebView::ThemePreference::Light;
    Theme::set_color_theme(settings.color_theme);
    Theme::set_interface_theme(settings.interface_theme);
    auto light_override = resolve_blujay_overlay_colors(normal_window, false, settings, omarchy);
    EXPECT(!light_override.is_dark);
    EXPECT(light_override.backdrop.lightness() > 220);
    EXPECT_EQ(light_override.accent, QColor("#89b4fa"));
    EXPECT_EQ(light_override.selection, QColor("#89b4fa"));
    EXPECT(!light_override.selection_border.isValid());

    // Restore defaults for subsequent tests.
    Theme::set_interface_theme(WebView::ThemePreference::System);
    Theme::set_color_theme(WebView::ColorTheme::Neutral);
}

TEST_CASE(accent_color_does_not_tint_neutral_overlay_surfaces)
{
    QWidget window;
    Optional<OmarchyThemeColors> no_omarchy;

    constexpr WebView::ColorTheme accent_themes[] = {
        WebView::ColorTheme::Harbor,
        WebView::ColorTheme::Glacier,
        WebView::ColorTheme::Lagoon,
        WebView::ColorTheme::Moss,
        WebView::ColorTheme::Saffron,
        WebView::ColorTheme::Copper,
        WebView::ColorTheme::Cherry,
        WebView::ColorTheme::Blossom,
        WebView::ColorTheme::Lavender,
    };

    for (auto preference : { WebView::ThemePreference::Dark, WebView::ThemePreference::Light }) {
        WebView::Appearance neutral_settings;
        neutral_settings.interface_theme = preference;
        neutral_settings.color_theme = WebView::ColorTheme::Neutral;
        Theme::set_interface_theme(preference);
        Theme::set_color_theme(WebView::ColorTheme::Neutral);
        auto baseline = resolve_blujay_overlay_colors(window, false, neutral_settings, no_omarchy);

        for (auto theme : accent_themes) {
            WebView::Appearance settings;
            settings.interface_theme = preference;
            settings.color_theme = theme;
            Theme::set_color_theme(theme);

            auto resolved = resolve_blujay_overlay_colors(window, false, settings, no_omarchy);

            // Surfaces, borders, hover, and text stay completely neutral regardless of accent color.
            EXPECT_EQ(resolved.backdrop, baseline.backdrop);
            EXPECT_EQ(resolved.field_background, baseline.field_background);
            EXPECT_EQ(resolved.field_border, baseline.field_border);
            EXPECT_EQ(resolved.guide, baseline.guide);
            EXPECT_EQ(resolved.hover, baseline.hover);
            EXPECT_EQ(resolved.text, baseline.text);
            EXPECT_EQ(resolved.muted_text, baseline.muted_text);

            // Accent and soft selection stay distinct, valid, and high-contrast.
            EXPECT(resolved.accent.isValid());
            EXPECT(resolved.selection.isValid());
            EXPECT(resolved.selection_border.isValid());
            EXPECT_NE(resolved.selection, resolved.backdrop);
            EXPECT_NE(resolved.selection, resolved.accent);
            EXPECT_EQ(resolved.selection_text, resolved.text);
        }
    }

    Theme::set_interface_theme(WebView::ThemePreference::System);
    Theme::set_color_theme(WebView::ColorTheme::Neutral);
}

TEST_CASE(omarchy_theme_watcher_reloads_on_theme_file_change)
{
    QTemporaryDir temp_dir;
    EXPECT(temp_dir.isValid());

    auto theme_dir = temp_dir.path() + QStringLiteral("/theme");
    EXPECT(QDir().mkpath(theme_dir));

    auto write_colors = [&](char const* content) {
        QFile file(theme_dir + QStringLiteral("/colors.toml"));
        EXPECT(file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
        file.write(content);
    };

    write_colors(CATPPUCCIN_TOML);
    BlujayOmarchyThemeWatcher watcher(temp_dir.path());
    EXPECT(watcher.colors().has_value());
    EXPECT_EQ(watcher.colors()->accent, QColor("#89b4fa"));

    int changes = 0;
    QObject::connect(&watcher, &BlujayOmarchyThemeWatcher::changed, [&] { ++changes; });

    write_colors(LATTE_TOML);
    watcher.reload();
    EXPECT_EQ(changes, 1);
    EXPECT(watcher.colors().has_value());
    EXPECT_EQ(watcher.colors()->accent, QColor("#1e66f5"));
    EXPECT(!watcher.colors()->is_dark);
}

TEST_CASE(session_surface_colors_tint_private_purple_and_isolated_cyan_with_high_contrast)
{
    QWidget window;
    Optional<OmarchyThemeColors> no_omarchy;

    for (auto preference : { WebView::ThemePreference::Dark, WebView::ThemePreference::Light }) {
        WebView::Appearance settings;
        settings.interface_theme = preference;
        settings.color_theme = WebView::ColorTheme::Neutral;
        Theme::set_interface_theme(preference);
        Theme::set_color_theme(WebView::ColorTheme::Neutral);

        auto base = resolve_blujay_overlay_colors(window, false, settings, no_omarchy);
        auto normal = resolve_blujay_session_surface_colors(base, BlujaySessionTone::Normal);
        auto isolated = resolve_blujay_session_surface_colors(base, BlujaySessionTone::Isolated);
        auto priv = resolve_blujay_session_surface_colors(base, BlujaySessionTone::Private);

        EXPECT_EQ(normal.accent, base.accent);
        EXPECT_EQ(normal.field_background, base.field_background);

        // Private uses the violet/purple hue and Isolated uses the teal/cyan badge hue.
        EXPECT_EQ(priv.accent, blujay_session_tone_accent(base, BlujaySessionTone::Private));
        EXPECT_EQ(isolated.accent, blujay_session_tone_accent(base, BlujaySessionTone::Isolated));
        auto normal_folder = blujay_folder_tone_accent(base, BlujaySessionTone::Normal);
        if (base.is_dark)
            EXPECT_EQ(normal_folder, QColor(0xfa, 0xa9, 0x68));
        else
            EXPECT(blujay_contrast_ratio(normal_folder, base.backdrop) >= 4.0);
        EXPECT_NE(normal_folder, priv.accent);
        EXPECT_NE(normal_folder, isolated.accent);
        EXPECT_NE(priv.band_background, normal.band_background);
        EXPECT_NE(isolated.band_background, normal.band_background);
        EXPECT_NE(priv.band_background, isolated.band_background);
        EXPECT_NE(priv.bar_background, normal.bar_background);
        EXPECT_NE(isolated.bar_background, normal.bar_background);
        EXPECT_NE(priv.bar_background, isolated.bar_background);

        // Text on tinted band, field, and checked mode chip must keep strong WCAG readability.
        for (auto const& surface : { isolated, priv }) {
            QColor opaque_band(surface.band_background.red(), surface.band_background.green(), surface.band_background.blue());
            EXPECT(blujay_contrast_ratio(surface.text, opaque_band) >= 7.0);
            EXPECT(blujay_contrast_ratio(surface.text, surface.field_background) >= 7.0);
            EXPECT(blujay_contrast_ratio(surface.chip_text, surface.chip_background) >= 4.5);
        }
    }

    Theme::set_interface_theme(WebView::ThemePreference::System);
    Theme::set_color_theme(WebView::ColorTheme::Neutral);
}
