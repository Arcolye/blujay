/*
 * Blujay overlay theming: follows Omarchy's live colors.toml on Linux and Ladybird's Appearance settings everywhere.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StdLibExtras.h>
#include <UI/Qt/BlujayTheme.h>
#include <UI/Qt/Theme.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QWidget>
#include <cmath>

namespace Ladybird {

static double relative_luminance(QColor const& color)
{
    auto linearize = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linearize(color.redF()) + 0.7152 * linearize(color.greenF()) + 0.0722 * linearize(color.blueF());
}

double blujay_contrast_ratio(QColor const& a, QColor const& b)
{
    auto la = relative_luminance(a);
    auto lb = relative_luminance(b);
    auto lighter = max(la, lb);
    auto darker = min(la, lb);
    return (lighter + 0.05) / (darker + 0.05);
}

static QColor blend_colors(QColor const& a, QColor const& b, qreal weight_a)
{
    auto weight_b = 1.0 - weight_a;
    return QColor::fromRgbF(
        a.redF() * weight_a + b.redF() * weight_b,
        a.greenF() * weight_a + b.greenF() * weight_b,
        a.blueF() * weight_a + b.blueF() * weight_b);
}

QColor contrasting_text_color(QColor const& background, Optional<QColor> preferred_dark, Optional<QColor> preferred_light)
{
    auto dark = preferred_dark.has_value() && preferred_dark->isValid() && relative_luminance(*preferred_dark) < 0.05
        ? *preferred_dark
        : QColor(0x0b, 0x0b, 0x0d);
    auto light = preferred_light.has_value() && preferred_light->isValid() && relative_luminance(*preferred_light) > 0.85
        ? *preferred_light
        : QColor(Qt::white);

    return blujay_contrast_ratio(background, dark) >= blujay_contrast_ratio(background, light) ? dark : light;
}

Optional<OmarchyThemeColors> parse_omarchy_colors_toml(QString const& content)
{
    OmarchyThemeColors colors;
    bool has_mode = false;

    static QRegularExpression const entry_regex(R"re(^\s*([a-zA-Z0-9_]+)\s*=\s*["']([^"']+)["'])re", QRegularExpression::MultilineOption);
    auto it = entry_regex.globalMatch(content);
    while (it.hasNext()) {
        auto match = it.next();
        auto key = match.captured(1);
        auto value = match.captured(2).trimmed();

        if (key == QStringLiteral("mode")) {
            if (value.compare(QStringLiteral("light"), Qt::CaseInsensitive) == 0) {
                colors.is_dark = false;
                has_mode = true;
            } else if (value.compare(QStringLiteral("dark"), Qt::CaseInsensitive) == 0) {
                colors.is_dark = true;
                has_mode = true;
            }
            continue;
        }

        QColor parsed(value);
        if (!parsed.isValid())
            continue;

        if (key == QStringLiteral("accent"))
            colors.accent = parsed;
        else if (key == QStringLiteral("selection"))
            colors.selection = parsed;
        else if (key == QStringLiteral("muted"))
            colors.muted = parsed;
        else if (key == QStringLiteral("background"))
            colors.background = parsed;
        else if (key == QStringLiteral("dark_background"))
            colors.dark_background = parsed;
        else if (key == QStringLiteral("darker_background"))
            colors.darker_background = parsed;
        else if (key == QStringLiteral("lighter_background"))
            colors.lighter_background = parsed;
        else if (key == QStringLiteral("foreground"))
            colors.foreground = parsed;
        else if (key == QStringLiteral("dark_foreground"))
            colors.dark_foreground = parsed;
        else if (key == QStringLiteral("light_foreground"))
            colors.light_foreground = parsed;
    }

    if (!colors.background.isValid() || !colors.foreground.isValid() || !colors.accent.isValid())
        return {};

    if (!has_mode)
        colors.is_dark = colors.background.lightness() < 128;

    return colors;
}

Optional<OmarchyThemeColors> read_omarchy_colors(QString const& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return parse_omarchy_colors_toml(QString::fromUtf8(file.readAll()));
}

BlujayOverlayColors blujay_colors_from_omarchy(OmarchyThemeColors const& omarchy)
{
    auto distinct_from_background = [&](QColor const& candidate) {
        return candidate.isValid() && candidate != omarchy.background;
    };

    QColor field_background;
    QColor hover;
    if (omarchy.is_dark) {
        if (distinct_from_background(omarchy.lighter_background))
            field_background = omarchy.lighter_background;
        else if (distinct_from_background(omarchy.selection))
            field_background = omarchy.selection;
        else
            field_background = blend_colors(omarchy.foreground, omarchy.background, 0.12);

        hover = field_background;
    } else {
        if (omarchy.background.lightness() > 250 && distinct_from_background(omarchy.dark_background))
            field_background = omarchy.dark_background;
        else
            field_background = QColor(Qt::white);

        if (distinct_from_background(omarchy.dark_background))
            hover = omarchy.dark_background;
        else if (distinct_from_background(omarchy.selection))
            hover = omarchy.selection;
        else
            hover = blend_colors(omarchy.foreground, omarchy.background, 0.08);
    }

    auto field_border = distinct_from_background(omarchy.muted)
        ? omarchy.muted
        : blend_colors(omarchy.foreground, omarchy.background, 0.30);

    // Blend foreground toward background so secondary/hint text stays clearly readable on every light or dark theme.
    auto muted_text = blend_colors(omarchy.foreground, omarchy.background, 0.70);
    auto guide = omarchy.muted.isValid() ? omarchy.muted : muted_text;

    return BlujayOverlayColors {
        .backdrop = omarchy.background,
        .field_background = field_background,
        .field_border = field_border,
        .accent = omarchy.accent,
        .selection = omarchy.accent,
        .selection_border = {},
        .selection_text = contrasting_text_color(omarchy.accent, omarchy.darker_background, QColor(Qt::white)),
        .text = omarchy.foreground,
        .muted_text = muted_text,
        .hover = hover,
        .guide = guide,
        .is_dark = omarchy.is_dark,
    };
}

static QColor accent_with_contrast(QColor color, QColor const& background, double minimum_ratio, bool lighten)
{
    if (!color.isValid())
        return color;

    double const step = lighten ? 0.02 : -0.02;
    auto hue = color.hslHueF();
    auto saturation = color.hslSaturationF();
    auto lightness = color.lightnessF();
    auto safe_hue = hue < 0.0 ? 0.0 : hue;

    while (blujay_contrast_ratio(color, background) < minimum_ratio) {
        lightness += step;
        if (lightness <= 0.0 || lightness >= 1.0)
            break;
        color = QColor::fromHslF(safe_hue, saturation, lightness);
    }
    return color;
}

static BlujayOverlayColors neutral_overlay_surfaces(bool is_dark)
{
    if (is_dark) {
        QColor backdrop(0x0c, 0x0c, 0x0e);
        QColor text(0xf2, 0xf2, 0xf5);
        return BlujayOverlayColors {
            .backdrop = backdrop,
            .field_background = QColor(0x18, 0x18, 0x1c),
            .field_border = QColor(0x36, 0x36, 0x3f),
            .accent = {},
            .selection = {},
            .selection_border = {},
            .selection_text = {},
            .text = text,
            .muted_text = blend_colors(text, backdrop, 0.70),
            .hover = QColor(0x1f, 0x1f, 0x24),
            .guide = QColor(0x42, 0x42, 0x4d),
            .is_dark = true,
        };
    }

    QColor backdrop(0xf2, 0xf2, 0xf5);
    QColor text(0x1d, 0x1d, 0x1f);
    return BlujayOverlayColors {
        .backdrop = backdrop,
        .field_background = QColor(Qt::white),
        .field_border = QColor(0xc8, 0xc8, 0xd0),
        .accent = {},
        .selection = {},
        .selection_border = {},
        .selection_text = {},
        .text = text,
        .muted_text = blend_colors(text, backdrop, 0.70),
        .hover = QColor(0xe4, 0xe4, 0xea),
        .guide = QColor(0xb6, 0xb6, 0xc0),
        .is_dark = false,
    };
}

static BlujayOverlayColors blujay_colors_from_ladybird_appearance()
{
    bool const is_dark = Theme::is_dark();
    auto colors = neutral_overlay_surfaces(is_dark);
    auto accent = accent_with_contrast(Theme::accent(), colors.backdrop, 4.5, is_dark);

    // Keep surfaces neutral so the chosen accent color stays an accent: crisp accent focus/indicators and a
    // softly tinted selection pill framed by an accent hairline, preserving high text and favicon clarity.
    colors.accent = accent;
    colors.selection = is_dark
        ? blend_colors(accent, colors.field_background, 0.24)
        : blend_colors(accent, colors.backdrop, 0.16);
    colors.selection_border = accent;
    colors.selection_border.setAlphaF(is_dark ? 0.55 : 0.48);
    colors.selection_text = colors.text;
    return colors;
}

BlujayOverlayColors resolve_blujay_overlay_colors(QWidget const& window, bool is_private, WebView::Appearance const& appearance, Optional<OmarchyThemeColors> const& omarchy)
{
    if (is_private) {
        (void)window;
        auto const& chrome = Theme::private_chrome();
        auto accent = QColor(0x9b, 0x6b, 0xff);
        auto selection = QColor(0x6d, 0x42, 0xc7);
        return BlujayOverlayColors {
            .backdrop = chrome.toolbar,
            .field_background = chrome.field_focused,
            .field_border = chrome.separator,
            .accent = accent,
            .selection = selection,
            .selection_border = {},
            .selection_text = contrasting_text_color(selection),
            .text = chrome.text,
            .muted_text = chrome.muted,
            .hover = blend_colors(QColor(Qt::white), chrome.toolbar, 0.09),
            .guide = chrome.separator,
            .is_dark = true,
        };
    }

    if (appearance.color_theme != WebView::ColorTheme::Neutral)
        return blujay_colors_from_ladybird_appearance();

    if (omarchy.has_value()) {
        bool matches_interface_theme = appearance.interface_theme == WebView::ThemePreference::System
            || (appearance.interface_theme == WebView::ThemePreference::Dark && omarchy->is_dark)
            || (appearance.interface_theme == WebView::ThemePreference::Light && !omarchy->is_dark);

        if (matches_interface_theme)
            return blujay_colors_from_omarchy(*omarchy);

        // User explicitly forced Light or Dark in Ladybird opposite to Omarchy's mode: keep neutral light/dark
        // surfaces while still honoring Omarchy's accent color.
        auto colors = neutral_overlay_surfaces(Theme::is_dark());
        colors.accent = omarchy->accent;
        colors.selection = omarchy->accent;
        colors.selection_text = contrasting_text_color(omarchy->accent, omarchy->darker_background, QColor(Qt::white));
        return colors;
    }

    return blujay_colors_from_ladybird_appearance();
}

BlujayOmarchyThemeWatcher& BlujayOmarchyThemeWatcher::the()
{
    static auto* watcher = new BlujayOmarchyThemeWatcher;
    return *watcher;
}

BlujayOmarchyThemeWatcher::BlujayOmarchyThemeWatcher(QString directory, QObject* parent)
    : QObject(parent)
    , m_directory(directory.isEmpty() ? QDir::homePath() + QStringLiteral("/.local/state/omarchy/current") : directory)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_debounce.start(); });
    connect(&m_debounce, &QTimer::timeout, this, &BlujayOmarchyThemeWatcher::reload);
    reload();
}

void BlujayOmarchyThemeWatcher::reload()
{
    auto existing_paths = m_watcher.files() + m_watcher.directories();
    if (!existing_paths.isEmpty())
        m_watcher.removePaths(existing_paths);

    // A theme switch replaces symlinks and files, so watch parent directories too and re-arm after every change.
    auto ancestor = m_directory;
    while (!QFileInfo::exists(ancestor) && ancestor != QStringLiteral("/") && !ancestor.isEmpty()) {
        auto parent = QFileInfo(ancestor).absolutePath();
        if (parent == ancestor)
            break;
        ancestor = parent;
    }

    QStringList candidates {
        ancestor,
        QFileInfo(ancestor).absolutePath(),
        m_directory,
        m_directory + QStringLiteral("/theme"),
        m_directory + QStringLiteral("/theme/colors.toml"),
    };
    candidates.removeDuplicates();
    for (auto const& path : candidates) {
        if (!path.isEmpty() && QFileInfo::exists(path))
            m_watcher.addPath(path);
    }

    auto updated = read_omarchy_colors(m_directory + QStringLiteral("/theme/colors.toml"));
    if (updated != m_colors) {
        m_colors = AK::move(updated);
        emit changed();
    }
}

}
