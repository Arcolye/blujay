/*
 * Blujay: floating pill toast notifications rendered over the page or overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Platform.h>
#include <AK/StdLibExtras.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/BlujayToast.h>
#include <UI/Qt/BrowserWindow.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QFontMetrics>
#include <QImage>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QTimer>
#include <QWidget>
#include <cmath>

namespace Ladybird {

static constexpr int TOAST_HORIZONTAL_PADDING = 18;
static constexpr int TOAST_VERTICAL_PADDING = 8;

static QFont toast_font_for(QFont base)
{
    base.setPixelSize(13);
    base.setWeight(QFont::DemiBold);
    return base;
}

static void paint_toast_pill(QPainter& painter, QSize const& size, QString const& text, QFont const& font, QFontMetrics const& metrics, BlujayOverlayColors const& colors, QPalette const& fallback_palette)
{
    painter.setRenderHint(QPainter::Antialiasing);
    qreal pill_radius = size.height() / 2.0;
    if (colors.selection_border.isValid()) {
        painter.setPen(QPen(colors.selection_border, 1.0));
        painter.setBrush(colors.selection);
        painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }.adjusted(0.5, 0.5, -0.5, -0.5), pill_radius, pill_radius);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(colors.selection.isValid() ? colors.selection : fallback_palette.color(QPalette::Highlight));
        painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }, pill_radius, pill_radius);
    }
    auto text_color = colors.selection_text.isValid() ? colors.selection_text : fallback_palette.color(QPalette::HighlightedText);
    blujay_draw_vector_symbol_text(painter, QRectF { QPointF {}, QSizeF { size } }, Qt::AlignCenter, text, font, metrics, text_color);
}

class BlujayToastPillWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayToastPillWidget(QWidget* parent)
        : QWidget(parent)
    {
        setObjectName("BlujayToast");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_TranslucentBackground);
#if defined(AK_OS_MACOS)
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
#endif
    }

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
        update();
    }

    void set_text(QString text)
    {
        m_text = AK::move(text);
        auto font = toast_font_for(this->font());
        QFontMetrics metrics(font);
        int text_w = static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(m_text, font, metrics)));
        resize(text_w + 2 * TOAST_HORIZONTAL_PADDING, metrics.height() + 2 * TOAST_VERTICAL_PADDING);
        update();
    }

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        auto font = toast_font_for(this->font());
        QFontMetrics metrics(font);
        paint_toast_pill(painter, size(), m_text, font, metrics, m_colors, palette());
    }

private:
    QString m_text;
    BlujayOverlayColors m_colors;
};

BlujayToast::BlujayToast(BrowserWindow& window, QObject* timer_parent)
    : m_window(window)
{
    m_pill = new BlujayToastPillWidget(&m_window);
    m_pill->hide();

    m_timer = new QTimer(timer_parent);
    m_timer->setSingleShot(true);
    m_timer->setInterval(1000);
    QObject::connect(m_timer, &QTimer::timeout, timer_parent, [this] { hide(); });
}

void BlujayToast::apply_theme(BlujayOverlayColors const& colors)
{
    m_colors = colors;
    m_pill->set_colors(colors);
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
        auto font = toast_font_for(m_pill->font());
        QFontMetrics metrics(font);
        auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, m_window.width() / 2));
        m_pill->set_text(text);
        auto y = qMax(24, m_window.height() - m_pill->height() - 72);
        m_pill->move({ (m_window.width() - m_pill->width()) / 2, y });
        if (tab_under_overlay && tab_under_overlay->is_loaded()) {
            m_tab = tab_under_overlay;
            tab_under_overlay->view().add_floating_surface(*m_pill);
        }
        m_pill->show();
        m_pill->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_pill, m_pill->height() / 2.0, Qt::transparent);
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

    auto font = toast_font_for(m_pill->font());
    QFontMetrics metrics(font);
    auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, viewport_size.width() / 2));
    int text_w = static_cast<int>(std::ceil(blujay_measure_vector_symbol_text(text, font, metrics)));
    QSize size { text_w + 2 * TOAST_HORIZONTAL_PADDING, metrics.height() + 2 * TOAST_VERTICAL_PADDING };
    auto position = position_for_viewport(viewport_size, size, anchor);

    auto device_pixel_ratio = view.devicePixelRatioF();
    QImage image(size * device_pixel_ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(device_pixel_ratio);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        paint_toast_pill(painter, size, text, font, metrics, m_colors, m_window.palette());
    }

    if (view_is_laid_out && view.show_image_over_page(image, position)) {
        m_is_on_page = true;
    } else {
        m_pill->set_text(text);
        auto fallback_position = position_for_viewport(viewport_size, m_pill->size(), anchor);
        m_pill->move(view_is_laid_out ? view.mapTo(&m_window, fallback_position) : fallback_position);
        view.add_floating_surface(*m_pill);
        m_pill->show();
        m_pill->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_pill, m_pill->height() / 2.0, Qt::transparent);
#endif
    }
    m_timer->start();
}

void BlujayToast::hide()
{
    m_timer->stop();
    auto pill_was_visible = m_pill->isVisible();
    m_pill->hide();
    if (!m_tab)
        return;
    if (m_is_on_page) {
        if (m_tab->is_loaded()) {
            m_tab->view().hide_image_over_page();
            m_tab->update_hover_label();
        }
    } else if (pill_was_visible && m_tab->is_loaded()) {
        m_tab->view().remove_floating_surface(*m_pill);
    }
    m_tab = nullptr;
    m_is_on_page = false;
}

}
