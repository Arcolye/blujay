/*
 * Blujay overlay theming: follows Omarchy's live colors.toml on Linux and Ladybird's Appearance settings everywhere.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/kmalloc.h>
#include <LibWebView/Settings.h>

#include <QColor>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

class QWidget;

namespace Ladybird {

struct BlujayOverlayColors {
    QColor backdrop;
    QColor field_background;
    QColor field_border;
    QColor accent;
    QColor selection;
    QColor selection_border {};
    QColor selection_text;
    QColor text;
    QColor muted_text;
    QColor hover;
    QColor guide;
    bool is_dark { false };

    bool operator==(BlujayOverlayColors const&) const = default;
};

enum class BlujaySessionTone {
    Normal,
    Isolated,
    Private,
};

struct BlujaySessionSurfaceColors {
    QColor band_background;
    QColor bar_background;
    QColor border;
    QColor divider;
    QColor field_background;
    QColor field_border;
    QColor accent;
    QColor chip_background;
    QColor chip_text;
    QColor text;
    QColor muted_text;
    QColor hover;
    QColor selection;
    QColor selection_text;

    bool operator==(BlujaySessionSurfaceColors const&) const = default;
};

QColor blujay_session_tone_accent(BlujayOverlayColors const& base, BlujaySessionTone);
QColor blujay_folder_tone_accent(BlujayOverlayColors const& base, BlujaySessionTone);
BlujaySessionSurfaceColors resolve_blujay_session_surface_colors(BlujayOverlayColors const& base, BlujaySessionTone);

inline QString blujay_qss_color(QColor const& color)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

struct OmarchyThemeColors {
    bool is_dark { true };
    QColor accent;
    QColor selection;
    QColor muted;
    QColor background;
    QColor dark_background;
    QColor darker_background;
    QColor lighter_background;
    QColor foreground;
    QColor dark_foreground;
    QColor light_foreground;

    bool operator==(OmarchyThemeColors const&) const = default;
};

// Parses the key = "#rrggbb" / mode = "dark"|"light" entries from an Omarchy colors.toml file.
Optional<OmarchyThemeColors> parse_omarchy_colors_toml(QString const& content);
Optional<OmarchyThemeColors> read_omarchy_colors(QString const& path);

// Picks a readable foreground color on background using WCAG relative luminance.
QColor contrasting_text_color(QColor const& background, Optional<QColor> preferred_dark = {}, Optional<QColor> preferred_light = {});

// WCAG contrast ratio, from 1 (same luminance) to 21 (black on white).
double blujay_contrast_ratio(QColor const&, QColor const&);

// Builds the overlay palette from a parsed Omarchy theme.
BlujayOverlayColors blujay_colors_from_omarchy(OmarchyThemeColors const&);

// Resolves overlay colors with precedence:
//   1. Private window (Ladybird's private dark-violet chrome)
//   2. Explicit Ladybird Accent Color (neutral Light/Dark surfaces + refined accent & softly tinted selection)
//   3. Omarchy colors.toml (on Neutral when available; honors explicit Light/Dark override)
//   4. Neutral Light/Dark surfaces + system accent (when Omarchy is not active)
BlujayOverlayColors resolve_blujay_overlay_colors(QWidget const& window, bool is_private, WebView::Appearance const&, Optional<OmarchyThemeColors> const& omarchy);

// Watches ~/.local/state/omarchy/current/theme/colors.toml (re-arming across symlink swaps) and emits changed() live.
class BlujayOmarchyThemeWatcher final : public QObject {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    static BlujayOmarchyThemeWatcher& the();

    explicit BlujayOmarchyThemeWatcher(QString directory = {}, QObject* parent = nullptr);

    Optional<OmarchyThemeColors> const& colors() const { return m_colors; }
    void reload();

signals:
    void changed();

private:
    QString m_directory;
    Optional<OmarchyThemeColors> m_colors;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};

}
