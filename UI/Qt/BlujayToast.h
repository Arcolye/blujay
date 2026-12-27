/*
 * Blujay: floating pill toast notifications rendered over the page or overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/kmalloc.h>
#include <UI/Qt/BlujayTheme.h>

#include <QPoint>
#include <QPointer>
#include <QSize>
#include <QString>

class QObject;
class QTimer;

namespace Ladybird {

class BlujayToastPillWidget;
class BrowserWindow;
class Tab;

// Shows a brief pill notification as an image on the page surface where possible (costing the page nothing),
// falling back to a custom-painted floating pill widget over the window or overlay.
class BlujayToast {
public:
    AK_ALLOC_WITH_KMALLOC;

    BlujayToast(BrowserWindow&, QObject* timer_parent);

    void apply_theme(BlujayOverlayColors const&);
    void show(QString const& message, bool overlay_is_visible, Tab* tab_under_overlay, Optional<QPoint> anchor = {});
    void hide();

    static QPoint position_for_viewport(QSize const& viewport_size, QSize const& toast_size, Optional<QPoint> anchor = {});

private:
    BrowserWindow& m_window;
    BlujayOverlayColors m_colors;
    QPointer<Tab> m_tab;
    bool m_is_on_page { false };
    BlujayToastPillWidget* m_pill { nullptr };
    QTimer* m_timer { nullptr };
};

}
