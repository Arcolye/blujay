/*
 * Blujay: frosted backdrop blur behind the overlay (native NSVisualEffectView on macOS,
 * downscaled readback + box blur with Auto/Live/Still power awareness on other platforms).
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Noncopyable.h>
#include <AK/Optional.h>
#include <AK/Platform.h>
#include <AK/Span.h>
#include <AK/String.h>
#include <AK/kmalloc.h>
#include <LibWebView/Settings.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#else
#    include <QElapsedTimer>
#    include <QMetaObject>
#endif

#include <QColor>
#include <QHash>
#include <QImage>
#include <QPointer>
#include <QRect>

class QPainter;
class QTimer;
class QWidget;

namespace Ladybird {

class Tab;

struct PowerSupplyReading {
    String type;
    String scope;
    String status;
    Optional<bool> online;
};

// Manages the blurred backdrop behind a full-window overlay widget.
class BlujayBackdrop final {
    AK_MAKE_NONCOPYABLE(BlujayBackdrop);
    AK_MAKE_NONMOVABLE(BlujayBackdrop);

public:
    AK_ALLOC_WITH_KMALLOC;

    BlujayBackdrop(QWidget& overlay, QWidget& window);
    ~BlujayBackdrop();

    // Attaches to (or detaches from, when nullptr) the tab displayed underneath the overlay.
    void attach(Tab*);
    void detach();
    void hide();
    void set_preview_tab(Tab*, bool is_dark);
    void forget_tab(Tab const*);
    void sync_theme(bool is_dark);
    void on_appearance_changed(bool is_dark);
    void on_resize(bool is_dark);
    void paint(QPainter&, QRect const& overlay_rect, QRect const& dirty_rect, QColor background) const;

    // Applies a clamped 3-pass separable box blur in place to an RGB32 backdrop image.
    static void blur_image(QImage&, int radius);
    // Classifies whether the system is running on battery from sysfs-style power supply readings.
    static bool is_on_battery_power(ReadonlySpan<PowerSupplyReading>);
    // Resolves whether the overlay backdrop should continuously refresh for the given setting and power state.
    static bool should_use_live_backdrop(WebView::OverlayBlurMode, bool on_battery);

private:
    QImage capture_blurred_snapshot(Tab&) const;
#if !defined(AK_OS_MACOS)
    void refresh();
    void update_live_tracking();
    void schedule_refresh(Optional<int> delay_override_ms = {});
#endif

    QWidget& m_overlay;
    QWidget& m_window;
    QPointer<Tab> m_tab;
    QPointer<Tab> m_preview_tab;
    QImage m_preview_image;
    QHash<Tab const*, QImage> m_preview_cache;
#if defined(AK_OS_MACOS)
    AppKitViewBackdropBlur m_appkit_blur;
#else
    QImage m_blurred_image;
    QTimer* m_refresh_timer { nullptr };
    QElapsedTimer m_last_refresh;
    bool m_frame_dirty { false };
    bool m_live_enabled { true };
    QMetaObject::Connection m_frame_connection;
#endif
};

}
