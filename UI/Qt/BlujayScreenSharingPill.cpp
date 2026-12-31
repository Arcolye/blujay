/*
 * Blujay: always-visible floating indicator over the page while any tab shares a screen or window.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StdLibExtras.h>
#include <UI/Qt/BlujayScreenSharingPill.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QFontMetrics>
#include <QMargins>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPushButton>
#include <cmath>

namespace Ladybird {

static constexpr int PILL_HEIGHT_PX = 30;
static constexpr int PILL_TOP_MARGIN_PX = 12;
static constexpr int PILL_LEFT_PADDING_PX = 11;
static constexpr int PILL_RIGHT_PADDING_PX = 4;
static constexpr int DOT_HALO_DIAMETER_PX = 11;
static constexpr int DOT_GAP_PX = 6;
static constexpr int LABEL_STOP_GAP_PX = 10;
static constexpr int STOP_BUTTON_HEIGHT_PX = 22;

static QColor const PILL_SURFACE_COLOR =
#if defined(AK_OS_MACOS)
    QColor(0x28, 0x12, 0x15);
#else
    QColor(0x28, 0x12, 0x15, 240);
#endif
static QColor const PILL_BORDER_COLOR(0xeb, 0x5c, 0x5c, 185);
static QColor const PILL_DOT_COLOR(0xff, 0x4d, 0x4f);
static QColor const PILL_DOT_HALO_COLOR(0xff, 0x4d, 0x4f, 70);
static QColor const PILL_TEXT_COLOR(0xfa, 0xf5, 0xf5);

static QFont pill_label_font(QFont base)
{
    base.setPixelSize(12);
    base.setWeight(QFont::DemiBold);
    return base;
}

BlujayScreenSharingPill::BlujayScreenSharingPill(BrowserWindow& window)
    : QWidget(&window)
    , m_window(window)
{
    setObjectName(QStringLiteral("BlujayScreenSharingPill"));
    setFocusPolicy(Qt::NoFocus);
    setMouseTracking(true);
#if defined(AK_OS_MACOS)
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_OpaquePaintEvent);
#else
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
#endif

    m_stop_button = new QPushButton(tr("Stop"), this);
    m_stop_button->setObjectName(QStringLiteral("BlujaySharingPillStop"));
    m_stop_button->setFocusPolicy(Qt::NoFocus);
    m_stop_button->setCursor(Qt::PointingHandCursor);
    m_stop_button->setFixedHeight(STOP_BUTTON_HEIGHT_PX);
    m_stop_button->setStyleSheet(QStringLiteral(R"(
        #BlujaySharingPillStop {
            background: #d9363e;
            color: #ffffff;
            border: none;
            border-radius: 11px;
            padding: 0 10px;
            font-size: 11px;
            font-weight: 600;
        }
        #BlujaySharingPillStop:hover {
            background: #ef4444;
        }
        #BlujaySharingPillStop:pressed {
            background: #b91c1c;
        }
    )"));
    connect(m_stop_button, &QPushButton::clicked, this, [this] {
        if (on_stop)
            on_stop();
    });

    hide();
}

BlujayScreenSharingPill::~BlujayScreenSharingPill()
{
    if (m_attached_tab && m_attached_tab->is_loaded())
        m_attached_tab->view().remove_floating_surface(*this);
}

void BlujayScreenSharingPill::update_state(QString const& label, QString const& stop_label, bool can_switch_to_tab, QString const& tooltip)
{
    m_label = label;
    m_can_switch_to_tab = can_switch_to_tab;
    if (!m_can_switch_to_tab) {
        m_label_hovered = false;
        m_label_pressed = false;
    }
    setToolTip(tooltip);
    if (m_stop_button->text() != stop_label)
        m_stop_button->setText(stop_label);
    relayout();
    update();
}

void BlujayScreenSharingPill::relayout()
{
    auto font = pill_label_font(this->font());
    QFontMetrics metrics(font);
    int max_label_width = clamp(m_window.width() / 3, 90, 220);
    m_elided_label = metrics.elidedText(m_label, Qt::ElideRight, max_label_width);

    int label_width = metrics.horizontalAdvance(m_elided_label);
    m_stop_button->adjustSize();
    int stop_width = max(44, m_stop_button->sizeHint().width());
    m_stop_button->setFixedWidth(stop_width);

    int total_width = PILL_LEFT_PADDING_PX + DOT_HALO_DIAMETER_PX + DOT_GAP_PX + label_width + LABEL_STOP_GAP_PX + stop_width + PILL_RIGHT_PADDING_PX;
    int max_pill_width = max(120, m_window.width() - 24);
    total_width = min(total_width, max_pill_width);

    resize(total_width, PILL_HEIGHT_PX);
    int stop_x = width() - PILL_RIGHT_PADDING_PX - stop_width;
    int stop_y = (height() - STOP_BUTTON_HEIGHT_PX) / 2;
    m_stop_button->move(stop_x, stop_y);
}

QRect BlujayScreenSharingPill::label_hit_rect() const
{
    int right = m_stop_button ? m_stop_button->x() - 4 : width() - 4;
    return QRect(3, 3, max(0, right - 3), height() - 6);
}

void BlujayScreenSharingPill::reposition()
{
    if (!m_label.isEmpty())
        relayout();
    int x = clamp((m_window.width() - width()) / 2, 12, max(12, m_window.width() - width() - 12));
    int y = min(PILL_TOP_MARGIN_PX, max(0, m_window.height() - height()));
    move(x, y);
}

void BlujayScreenSharingPill::show_over(Tab* current_tab)
{
    if (!current_tab) {
        hide_pill();
        return;
    }

    if (m_attached_tab != current_tab) {
        if (m_attached_tab && m_attached_tab->is_loaded())
            m_attached_tab->view().remove_floating_surface(*this);
        m_attached_tab = current_tab;
        if (m_attached_tab->is_loaded())
            m_attached_tab->view().add_floating_surface(*this, WebContentView::FloatingSurfaceStay::UntilDismissed);
    } else if (m_attached_tab->is_loaded() && !isVisible()) {
        m_attached_tab->view().add_floating_surface(*this, WebContentView::FloatingSurfaceStay::UntilDismissed);
    }

    reposition();
    show();
    raise();
#if defined(AK_OS_MACOS)
    update_appkit_chrome();
#endif
}

void BlujayScreenSharingPill::hide_pill()
{
    m_label_hovered = false;
    m_label_pressed = false;
    if (m_attached_tab && m_attached_tab->is_loaded())
        m_attached_tab->view().remove_floating_surface(*this);
    m_attached_tab = nullptr;
    hide();
#if defined(AK_OS_MACOS)
    m_appkit_shadow.hide();
#endif
}

#if defined(AK_OS_MACOS)
void BlujayScreenSharingPill::update_appkit_chrome()
{
    if (!isVisible()) {
        m_appkit_shadow.hide();
        return;
    }
    qreal radius = height() / 2.0;
    round_appkit_view_corners(*this, radius, PILL_BORDER_COLOR);
    static constexpr QMargins shadow_room { 20, 14, 20, 24 };
    QColor shadow_color(0, 0, 0, 115);
    m_appkit_shadow.follow(*this, shadow_room, radius, 10, 5, shadow_color, PILL_SURFACE_COLOR);
}

void BlujayScreenSharingPill::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    m_appkit_shadow.hide();
}

void BlujayScreenSharingPill::moveEvent(QMoveEvent* event)
{
    QWidget::moveEvent(event);
    if (isVisible())
        update_appkit_chrome();
}

void BlujayScreenSharingPill::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (isVisible())
        update_appkit_chrome();
}
#endif

void BlujayScreenSharingPill::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    qreal radius = height() / 2.0;
    QRectF pill_rect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    painter.setPen(QPen(PILL_BORDER_COLOR, 1.0));
    painter.setBrush(PILL_SURFACE_COLOR);
    painter.drawRoundedRect(pill_rect, radius, radius);

    if (m_can_switch_to_tab && (m_label_hovered || m_label_pressed)) {
        auto hover_rect = QRectF(label_hit_rect());
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, m_label_pressed ? 38 : 22));
        painter.drawRoundedRect(hover_rect, hover_rect.height() / 2.0, hover_rect.height() / 2.0);
    }

    // Live crimson recording/sharing dot with subtle glow halo.
    qreal cy = height() / 2.0;
    qreal dot_cx = PILL_LEFT_PADDING_PX + DOT_HALO_DIAMETER_PX / 2.0;
    painter.setPen(Qt::NoPen);
    painter.setBrush(PILL_DOT_HALO_COLOR);
    painter.drawEllipse(QPointF(dot_cx, cy), DOT_HALO_DIAMETER_PX / 2.0, DOT_HALO_DIAMETER_PX / 2.0);
    painter.setBrush(PILL_DOT_COLOR);
    painter.drawEllipse(QPointF(dot_cx, cy), 3.5, 3.5);

    auto font = pill_label_font(this->font());
    painter.setFont(font);
    painter.setPen(PILL_TEXT_COLOR);
    int text_left = PILL_LEFT_PADDING_PX + DOT_HALO_DIAMETER_PX + DOT_GAP_PX;
    int text_right = m_stop_button ? (m_stop_button->x() - LABEL_STOP_GAP_PX) : (width() - PILL_RIGHT_PADDING_PX);
    QRect text_rect(text_left, 0, max(0, text_right - text_left), height());
    painter.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft, m_elided_label);
}

void BlujayScreenSharingPill::mouseMoveEvent(QMouseEvent* event)
{
    bool over_label = m_can_switch_to_tab && label_hit_rect().contains(event->pos());
    if (over_label != m_label_hovered) {
        m_label_hovered = over_label;
        setCursor(over_label ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void BlujayScreenSharingPill::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_can_switch_to_tab && label_hit_rect().contains(event->pos())) {
        m_label_pressed = true;
        update();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void BlujayScreenSharingPill::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_label_pressed) {
        m_label_pressed = false;
        update();
        if (m_can_switch_to_tab && label_hit_rect().contains(event->pos()) && on_activate)
            on_activate();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void BlujayScreenSharingPill::leaveEvent(QEvent* event)
{
    if (m_label_hovered || m_label_pressed) {
        m_label_hovered = false;
        m_label_pressed = false;
        setCursor(Qt::ArrowCursor);
        update();
    }
    QWidget::leaveEvent(event);
}

}
