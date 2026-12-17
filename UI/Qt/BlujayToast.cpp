/*
 * Blujay: floating pill toast notifications rendered over the page or overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Platform.h>
#include <AK/StdLibExtras.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayToast.h>
#include <UI/Qt/BrowserWindow.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QFontMetrics>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QTimer>

namespace Ladybird {

BlujayToast::BlujayToast(BrowserWindow& window, QObject* timer_parent)
    : m_window(window)
{
    m_label = new QLabel(&m_window);
    m_label->setObjectName("BlujayToast");
    m_label->setAttribute(Qt::WA_TransparentForMouseEvents);
#if defined(AK_OS_MACOS)
    m_label->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_label->setAttribute(Qt::WA_NativeWindow);
#endif
    m_label->hide();

    m_timer = new QTimer(timer_parent);
    m_timer->setSingleShot(true);
    m_timer->setInterval(1000);
    QObject::connect(m_timer, &QTimer::timeout, timer_parent, [this] { hide(); });
}

void BlujayToast::apply_theme(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    auto toast_border = colors.selection_border.isValid()
        ? QStringLiteral(" border: 1px solid %1;").arg(blujay_qss_color(colors.selection_border))
        : QString {};
    m_label->setStyleSheet(
        QStringLiteral("#BlujayToast { background: %1; color: %2;%3 border-radius: 16px; padding: 8px 18px; font-size: 13px; font-weight: 600; }")
            .arg(blujay_qss_color(colors.selection), blujay_qss_color(colors.selection_text), toast_border));
}

QPoint BlujayToast::position_for_viewport(QSize const& viewport_size, QSize const& toast_size, Optional<QPoint> anchor)
{
    static constexpr int edge_margin = 12;
    static constexpr int default_top_margin = 24;
    static constexpr int anchor_above_gap = 14;
    static constexpr int anchor_below_gap = 20;

    if (!anchor.has_value()) {
        int x = clamp((viewport_size.width() - toast_size.width()) / 2, 0, max(0, viewport_size.width() - toast_size.width()));
        int y = min(default_top_margin, max(0, viewport_size.height() - toast_size.height()));
        return { x, y };
    }

    int min_x = min(edge_margin, max(0, viewport_size.width() - toast_size.width()));
    int max_x = max(min_x, viewport_size.width() - toast_size.width() - edge_margin);
    int min_y = min(edge_margin, max(0, viewport_size.height() - toast_size.height()));
    int max_y = max(min_y, viewport_size.height() - toast_size.height() - edge_margin);

    int x = clamp(anchor->x() - toast_size.width() / 2, min_x, max_x);
    int y = anchor->y() - toast_size.height() - anchor_above_gap;
    if (y < min_y)
        y = anchor->y() + anchor_below_gap;
    y = clamp(y, min_y, max_y);
    return { x, y };
}

void BlujayToast::show(QString const& message, bool overlay_is_visible, Tab* tab_under_overlay, Optional<QPoint> anchor)
{
    if (auto* trail = m_window.blujay_history_trail())
        trail->hide();
    hide();

    if (overlay_is_visible) {
        auto font = m_label->font();
        QFontMetrics metrics(font);
        auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, m_window.width() / 2));
        m_label->setText(text);
        m_label->adjustSize();
        auto y = qMax(24, m_window.height() - m_label->height() - 72);
        m_label->move({ (m_window.width() - m_label->width()) / 2, y });
        if (tab_under_overlay && tab_under_overlay->is_loaded()) {
            m_tab = tab_under_overlay;
            tab_under_overlay->view().add_floating_surface(*m_label);
        }
        m_label->show();
        m_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_label, m_label->height() / 2.0, Qt::transparent);
#endif
        m_timer->start();
        return;
    }

    auto* tab = m_window.current_tab();
    if (!tab || !tab->is_loaded())
        return;
    auto& view = tab->view();
    m_tab = tab;

    auto view_is_laid_out = view.width() > 100 && view.height() > 100;
    auto viewport_size = view_is_laid_out ? view.size() : m_window.size();

    auto font = m_label->font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    QFontMetrics metrics(font);
    auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, viewport_size.width() / 2));
    static constexpr int horizontal_padding = 18;
    static constexpr int vertical_padding = 8;
    QSize size { metrics.horizontalAdvance(text) + 2 * horizontal_padding, metrics.height() + 2 * vertical_padding };
    auto position = position_for_viewport(viewport_size, size, anchor);

    auto device_pixel_ratio = view.devicePixelRatioF();
    QImage image(size * device_pixel_ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(device_pixel_ratio);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        qreal pill_radius = size.height() / 2.0;
        if (m_colors.selection_border.isValid()) {
            painter.setPen(QPen(m_colors.selection_border, 1.0));
            painter.setBrush(m_colors.selection);
            painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }.adjusted(0.5, 0.5, -0.5, -0.5), pill_radius, pill_radius);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_colors.selection.isValid() ? m_colors.selection : m_window.palette().color(QPalette::Highlight));
            painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }, pill_radius, pill_radius);
        }
        painter.setFont(font);
        painter.setPen(m_colors.selection_text.isValid() ? m_colors.selection_text : m_window.palette().color(QPalette::HighlightedText));
        painter.drawText(QRect { QPoint {}, size }, Qt::AlignCenter, text);
    }

    if (view_is_laid_out && view.show_image_over_page(image, position)) {
        m_is_on_page = true;
    } else {
        m_label->setText(text);
        m_label->adjustSize();
        auto fallback_position = position_for_viewport(viewport_size, m_label->size(), anchor);
        m_label->move(view_is_laid_out ? view.mapTo(&m_window, fallback_position) : fallback_position);
        view.add_floating_surface(*m_label);
        m_label->show();
        m_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_label, m_label->height() / 2.0, Qt::transparent);
#endif
    }
    m_timer->start();
}

void BlujayToast::hide()
{
    m_timer->stop();
    auto label_was_visible = m_label->isVisible();
    m_label->hide();
    if (!m_tab)
        return;
    if (m_is_on_page) {
        if (m_tab->is_loaded()) {
            m_tab->view().hide_image_over_page();
            m_tab->update_hover_label();
        }
    } else if (label_was_visible && m_tab->is_loaded()) {
        m_tab->view().remove_floating_surface(*m_label);
    }
    m_tab = nullptr;
    m_is_on_page = false;
}

}
