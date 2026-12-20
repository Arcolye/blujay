/*
 * Blujay: floating history trail HUD shown while holding the navigation modifier after stepping back or forward.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Platform.h>
#include <AK/StdLibExtras.h>
#include <LibURL/URL.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Icon.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/Menu.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QMargins>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRect>
#include <QStyle>
#include <QToolButton>
#include <QUrl>
#include <QWidget>
#include <cmath>

namespace Ladybird {

namespace {

constexpr int SHADOW_MARGIN = 14;
constexpr int CARD_CORNER_RADIUS = 18;
constexpr int CARD_HORIZONTAL_PADDING = 22;
constexpr int CARD_TOP_PADDING = 14;
constexpr int CARD_BOTTOM_PADDING = 12;
constexpr int CARD_BOTTOM_OFFSET = 36;
constexpr int MIN_CARD_WIDTH = 300;
constexpr int MAX_CARD_WIDTH = 620;

constexpr int TRAIL_ROW_HEIGHT = 44;
constexpr int ACTIVE_NODE_RADIUS = 19;
constexpr int INACTIVE_NODE_RADIUS = 14;
constexpr int ACTIVE_ICON_SIZE = 20;
constexpr int INACTIVE_ICON_SIZE = 16;
constexpr int NODE_CONNECTOR_GAP = 16;
constexpr int END_CAP_WIDTH = 3;
constexpr int END_CAP_HEIGHT = 12;
constexpr int END_CAP_RAIL_LENGTH = 10;
constexpr int OVERFLOW_PILL_HEIGHT = 22;
constexpr int OVERFLOW_PILL_RAIL_LENGTH = 10;

constexpr int TITLE_TOP_GAP = 8;
constexpr int SUBTITLE_TOP_GAP = 3;

constexpr int MAX_CACHED_ENTRIES_PER_TAB = 128;
constexpr int TRANSIENT_HIDE_TIMEOUT_MS = 950;
constexpr int CLOSE_GATE_TRANSIENT_TIMEOUT_MS = 1600;

constexpr int PILL_SHADOW_MARGIN = 10;
constexpr int PILL_CORNER_RADIUS = 13;
constexpr int PILL_HORIZONTAL_PADDING = 6;
constexpr int PILL_VERTICAL_PADDING = 5;
constexpr int NAV_PILL_LEAVE_TIMEOUT_MS = 550;

QColor with_alpha(QColor color, int alpha)
{
    color.setAlpha(clamp(alpha, 0, 255));
    return color;
}

QColor blend(QColor const& a, QColor const& b, qreal weight_a)
{
    auto weight_b = 1.0 - weight_a;
    return QColor::fromRgbF(
        a.redF() * weight_a + b.redF() * weight_b,
        a.greenF() * weight_a + b.greenF() * weight_b,
        a.blueF() * weight_a + b.blueF() * weight_b);
}

QColor resolved_card_surface_color(BlujayOverlayColors const& colors, bool include_shadow_margin)
{
    auto base = colors.backdrop.isValid() ? colors.backdrop : QColor(0x1c, 0x1e, 0x24);
    return with_alpha(base, include_shadow_margin ? (colors.is_dark ? 242 : 246) : 255);
}

QColor resolved_card_border_color(BlujayOverlayColors const& colors)
{
    return with_alpha(colors.field_border.isValid() ? colors.field_border : QColor(0x55, 0x58, 0x64), colors.is_dark ? 150 : 120);
}

QColor resolved_close_gate_color(BlujayOverlayColors const& colors)
{
    return colors.is_dark ? QColor(0xf7, 0x76, 0x8e) : QColor(0xd9, 0x38, 0x4a);
}

QString host_label_for_url(QString const& url_string)
{
    QUrl parsed(url_string);
    if (!parsed.isValid())
        return {};

    auto scheme = parsed.scheme().toLower();
    if (scheme == QStringLiteral("about")) {
        auto path = parsed.path();
        if (path == QStringLiteral("newtab") || path == QStringLiteral("blank"))
            return QStringLiteral("New Tab");
        return url_string;
    }

    if (scheme == QStringLiteral("file")) {
        auto name = parsed.fileName();
        return name.isEmpty() ? QStringLiteral("Local file") : name;
    }

    auto host = parsed.host();
    if (host.startsWith(QStringLiteral("www."), Qt::CaseInsensitive))
        host = host.mid(4);
    if (!host.isEmpty())
        return host;

    return {};
}

QString fallback_title_for_url(QString const& url_string, QString const& host)
{
    QUrl parsed(url_string);
    if (parsed.isValid()) {
        auto scheme = parsed.scheme().toLower();
        if (scheme == QStringLiteral("about")) {
            auto path = parsed.path();
            if (path == QStringLiteral("newtab") || path == QStringLiteral("blank"))
                return QStringLiteral("New Tab");
            return url_string;
        }
        if (scheme == QStringLiteral("file")) {
            auto name = parsed.fileName();
            if (!name.isEmpty())
                return name;
        }
    }

    if (!host.isEmpty())
        return host;

    auto cleaned = url_string;
    if (cleaned.startsWith(QStringLiteral("https://")))
        cleaned = cleaned.mid(8);
    else if (cleaned.startsWith(QStringLiteral("http://")))
        cleaned = cleaned.mid(7);
    while (cleaned.endsWith(QLatin1Char('/')) && cleaned.size() > 1)
        cleaned.chop(1);
    return cleaned.isEmpty() ? QStringLiteral("Untitled") : cleaned;
}

Qt::KeyboardModifier modifier_for_web_event(Web::UIEvents::KeyModifier modifiers)
{
#if defined(AK_OS_MACOS)
    (void)modifiers;
    return Qt::ControlModifier;
#else
    if (modifiers & Web::UIEvents::KeyModifier::Mod_Ctrl)
        return Qt::ControlModifier;
    if (modifiers & Web::UIEvents::KeyModifier::Mod_Alt)
        return Qt::AltModifier;
    return Qt::ControlModifier;
#endif
}

QString subtitle_for_state(BlujayHistoryTrailState const& state, QString const& displayed_title)
{
    if (state.nodes.is_empty())
        return {};

    auto index = min(state.current_index, state.nodes.size() - 1);
    auto const& current = state.nodes[index];
    if (current.kind == BlujayHistoryTrailNodeKind::CloseTabGate) {
        if (!current.host.isEmpty())
            return QStringLiteral("Back again for %1").arg(current.host);
        return QStringLiteral("Back again to close tab");
    }
    if (current.kind == BlujayHistoryTrailNodeKind::SourceTab) {
        if (!current.host.isEmpty() && current.host.compare(displayed_title, Qt::CaseInsensitive) != 0)
            return QStringLiteral("Closes this tab · %1").arg(current.host);
        return QStringLiteral("Closes this tab");
    }
    if (!current.host.isEmpty() && current.host.compare(displayed_title, Qt::CaseInsensitive) != 0)
        return current.host;
    return {};
}

}

class BlujayHistoryTrail::SurfaceWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SurfaceWidget(QWidget* parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
#if defined(AK_OS_MACOS)
        // NB: The page view is a native NSView on macOS, so this overlay must also be native to stack above it.
        //     A native child cannot show the page through transparent corners, so the view itself is sized to the
        //     card, rounded with Core Animation, and backed by an AppKitViewShadow.
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_OpaquePaintEvent);
#else
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
#endif
        hide();
    }

    void set_presentation(QImage image, QRect geometry, [[maybe_unused]] QColor surface_color, [[maybe_unused]] QColor border_color, [[maybe_unused]] bool is_dark)
    {
        m_image = AK::move(image);
#if defined(AK_OS_MACOS)
        m_surface_color = AK::move(surface_color);
        m_border_color = AK::move(border_color);
        m_is_dark = is_dark;
#endif
        setGeometry(geometry);
        update();
    }

#if defined(AK_OS_MACOS)
    void update_appkit_chrome()
    {
        if (!isVisible()) {
            m_appkit_shadow.hide();
            return;
        }
        round_appkit_view_corners(*this, CARD_CORNER_RADIUS, m_border_color);
        static constexpr QMargins shadow_room { 32, 24, 32, 36 };
        QColor shadow_color(0, 0, 0, m_is_dark ? 125 : 48);
        m_appkit_shadow.follow(*this, shadow_room, CARD_CORNER_RADIUS, 10, 5, shadow_color, m_surface_color);
    }
#endif

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        if (m_image.isNull())
            return;
        QPainter painter(this);
#if defined(AK_OS_MACOS)
        // NB: Qt only auto-clears backing stores for top-level windows, not native child widgets. Replace every pixel
        //     in Source mode so previous wider trail cards cannot bleed through after resizing or repainting.
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), m_surface_color);
#endif
        painter.drawImage(0, 0, m_image);
    }

#if defined(AK_OS_MACOS)
    virtual void hideEvent(QHideEvent* event) override
    {
        QWidget::hideEvent(event);
        m_appkit_shadow.hide();
    }

    virtual void moveEvent(QMoveEvent* event) override
    {
        QWidget::moveEvent(event);
        if (isVisible())
            update_appkit_chrome();
    }

    virtual void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (isVisible())
            update_appkit_chrome();
    }
#endif

private:
    QImage m_image;
#if defined(AK_OS_MACOS)
    QColor m_surface_color;
    QColor m_border_color;
    bool m_is_dark { true };
    AppKitViewShadow m_appkit_shadow;
#endif
};

class BlujayHistoryTrail::NavPillWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit NavPillWidget(QWidget* parent)
        : QWidget(parent)
    {
        setObjectName("BlujayNavPill");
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

        auto make_nav_button = [&](QString const& label, QString const& tooltip) -> QToolButton* {
            auto* button = new QToolButton(this);
            button->setObjectName("BlujayNavPillButton");
            button->setText(label);
            button->setToolTip(tooltip);
            button->setAutoRaise(true);
            button->setFocusPolicy(Qt::NoFocus);
            button->setCursor(Qt::PointingHandCursor);
            button->setContextMenuPolicy(Qt::CustomContextMenu);
            return button;
        };

#if defined(AK_OS_MACOS)
        m_back_button = make_nav_button(QStringLiteral("←"), tr("Back (⌘←)"));
        m_forward_button = make_nav_button(QStringLiteral("→"), tr("Forward (⌘→)"));
#else
        m_back_button = make_nav_button(QStringLiteral("←"), tr("Back (Ctrl+Left)"));
        m_forward_button = make_nav_button(QStringLiteral("→"), tr("Forward (Ctrl+Right)"));
#endif

        connect(m_back_button, &QToolButton::clicked, this, [this] {
            if (on_step)
                on_step(-1);
        });
        connect(m_forward_button, &QToolButton::clicked, this, [this] {
            if (on_step)
                on_step(1);
        });
        connect(m_back_button, &QWidget::customContextMenuRequested, this, [this](QPoint const&) {
            if (on_history_menu)
                on_history_menu(-1, *m_back_button);
        });
        connect(m_forward_button, &QWidget::customContextMenuRequested, this, [this](QPoint const&) {
            if (on_history_menu)
                on_history_menu(1, *m_forward_button);
        });

        hide();
    }

    Function<void(int)> on_step;
    Function<void(int, QWidget&)> on_history_menu;
    Function<void(bool)> on_hover_changed;

    void set_layout_geometry(BlujayNavPillGeometry const& geometry)
    {
        m_card_rect = geometry.card_rect;
        setGeometry(geometry.widget_rect);
        m_back_button->setGeometry(geometry.back_button_rect);
        m_forward_button->setGeometry(geometry.forward_button_rect);
        update();
    }

    void set_button_state(BlujayNavPillButtonState const& state)
    {
        m_back_button->setEnabled(state.can_go_back);
        m_forward_button->setEnabled(state.can_go_forward);

        if (m_back_is_close_gate != state.back_is_close_gate) {
            m_back_is_close_gate = state.back_is_close_gate;
            m_back_button->setProperty("closeGate", m_back_is_close_gate);
            m_back_button->style()->unpolish(m_back_button);
            m_back_button->style()->polish(m_back_button);
            m_back_button->update();
        }

        if (state.back_is_close_gate) {
            if (!state.close_gate_target.isEmpty())
                m_back_button->setToolTip(tr("Click again to close tab & return to %1").arg(state.close_gate_target));
            else
                m_back_button->setToolTip(tr("Click again to close tab"));
        } else {
#if defined(AK_OS_MACOS)
            m_back_button->setToolTip(tr("Back (⌘←)"));
#else
            m_back_button->setToolTip(tr("Back (Ctrl+Left)"));
#endif
        }
    }

    void apply_theme(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
#if defined(AK_OS_MACOS)
        constexpr bool include_shadow_margin = false;
#else
        constexpr bool include_shadow_margin = true;
#endif
        m_surface_color = resolved_card_surface_color(colors, include_shadow_margin);
        m_border_color = resolved_card_border_color(colors);

        auto text_color = colors.text.isValid() ? colors.text : QColor(Qt::white);
        auto muted_color = with_alpha(colors.muted_text.isValid() ? colors.muted_text : text_color, 130);
        auto hover_color = colors.hover.isValid() ? colors.hover : with_alpha(text_color, 26);
        auto pressed_color = with_alpha(colors.accent.isValid() ? colors.accent : text_color, colors.is_dark ? 55 : 40);
        auto close_gate = resolved_close_gate_color(colors);
        auto close_gate_bg = with_alpha(close_gate, colors.is_dark ? 42 : 30);
        auto close_gate_hover = with_alpha(close_gate, colors.is_dark ? 72 : 52);

        setStyleSheet(QStringLiteral(R"(
            #BlujayNavPillButton {
                font-size: 17px;
                padding: 0;
                border-radius: 9px;
                color: %1;
                background: transparent;
                border: none;
            }
            #BlujayNavPillButton:hover {
                background: %2;
            }
            #BlujayNavPillButton:pressed {
                background: %3;
            }
            #BlujayNavPillButton:disabled {
                color: %4;
            }
            #BlujayNavPillButton[closeGate="true"] {
                color: %5;
                background: %6;
            }
            #BlujayNavPillButton[closeGate="true"]:hover {
                background: %7;
            }
        )")
                .arg(blujay_qss_color(text_color), blujay_qss_color(hover_color), blujay_qss_color(pressed_color),
                    blujay_qss_color(muted_color), blujay_qss_color(close_gate), blujay_qss_color(close_gate_bg),
                    blujay_qss_color(close_gate_hover)));

        update();
#if defined(AK_OS_MACOS)
        if (isVisible())
            update_appkit_chrome();
#endif
    }

    bool is_point_inside_card(QPoint const& local_pos) const
    {
        return m_card_rect.contains(local_pos);
    }

    void sync_initial_hover()
    {
        m_hovered = isVisible() && (underMouse() || rect().contains(mapFromGlobal(QCursor::pos())));
    }

    bool is_hovered() const
    {
        return isVisible() && m_hovered;
    }

#if defined(AK_OS_MACOS)
    void update_appkit_chrome()
    {
        if (!isVisible()) {
            m_appkit_shadow.hide();
            return;
        }
        round_appkit_view_corners(*this, PILL_CORNER_RADIUS, m_border_color);
        static constexpr QMargins shadow_room { 24, 18, 24, 28 };
        QColor shadow_color(0, 0, 0, m_colors.is_dark ? 125 : 48);
        m_appkit_shadow.follow(*this, shadow_room, PILL_CORNER_RADIUS, 10, 5, shadow_color, m_surface_color);
    }
#endif

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

#if defined(AK_OS_MACOS)
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), m_surface_color);
#else
        QRectF card_rect(m_card_rect);
        struct ShadowLayer {
            qreal spread;
            qreal y_offset;
            int alpha;
        };
        static constexpr ShadowLayer shadow_layers[] = {
            { 8.0, 4.0, 14 },
            { 5.0, 2.5, 22 },
            { 2.5, 1.5, 28 },
            { 1.0, 0.5, 34 },
        };
        painter.setPen(Qt::NoPen);
        for (auto const& layer : shadow_layers) {
            int alpha = m_colors.is_dark ? layer.alpha + 14 : layer.alpha;
            painter.setBrush(QColor(0, 0, 0, alpha));
            painter.drawRoundedRect(
                card_rect.adjusted(-layer.spread, -layer.spread + layer.y_offset, layer.spread, layer.spread + layer.y_offset),
                PILL_CORNER_RADIUS + layer.spread * 0.5,
                PILL_CORNER_RADIUS + layer.spread * 0.5);
        }

        painter.setBrush(m_surface_color);
        painter.setPen(QPen(m_border_color, 1.0));
        painter.drawRoundedRect(card_rect.adjusted(0.5, 0.5, -0.5, -0.5), PILL_CORNER_RADIUS, PILL_CORNER_RADIUS);

        if (m_colors.is_dark) {
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(card_rect.adjusted(1.5, 1.5, -1.5, -1.5), PILL_CORNER_RADIUS - 1.0, PILL_CORNER_RADIUS - 1.0);
        }
#endif
    }

    virtual void enterEvent(QEnterEvent* event) override
    {
        QWidget::enterEvent(event);
        m_hovered = true;
        if (on_hover_changed)
            on_hover_changed(true);
    }

    virtual void leaveEvent(QEvent* event) override
    {
        QWidget::leaveEvent(event);
        m_hovered = false;
        if (on_hover_changed)
            on_hover_changed(false);
    }

    virtual void hideEvent(QHideEvent* event) override
    {
        QWidget::hideEvent(event);
        m_hovered = false;
#if defined(AK_OS_MACOS)
        m_appkit_shadow.hide();
#endif
    }

#if defined(AK_OS_MACOS)
    virtual void moveEvent(QMoveEvent* event) override
    {
        QWidget::moveEvent(event);
        if (isVisible())
            update_appkit_chrome();
    }

    virtual void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (isVisible())
            update_appkit_chrome();
    }
#endif

private:
    QToolButton* m_back_button { nullptr };
    QToolButton* m_forward_button { nullptr };
    QRect m_card_rect;
    BlujayOverlayColors m_colors;
    QColor m_surface_color;
    QColor m_border_color;
    bool m_back_is_close_gate { false };
    bool m_hovered { false };
#if defined(AK_OS_MACOS)
    AppKitViewShadow m_appkit_shadow;
#endif
};

BlujayHistoryTrail::BlujayHistoryTrail(BrowserWindow& window)
    : QObject(&window)
    , WebView::SettingsObserver(Application::settings())
    , m_window(window)
{
    m_surface = new SurfaceWidget(&m_window);
    m_nav_pill = new NavPillWidget(&m_window);
    m_nav_pill->on_step = [this](int delta) {
        trigger_nav_pill_step(delta);
    };
    m_nav_pill->on_history_menu = [this](int direction, QWidget& anchor_button) {
        show_nav_pill_history_menu(direction, anchor_button);
    };
    m_nav_pill->on_hover_changed = [this](bool hovered) {
        if (!m_nav_pill_active || m_active_modifier != Qt::NoModifier)
            return;
        if (m_nav_pill_menu && m_nav_pill_menu->isVisible())
            return;
        if (hovered)
            m_transient_hide_timer.stop();
        else
            start_transient_hide_timer();
    };

    m_transient_hide_timer.setSingleShot(true);
    connect(&m_transient_hide_timer, &QTimer::timeout, this, [this] {
        if ((m_visible || m_nav_pill_active)
            && m_active_modifier == Qt::NoModifier
            && !(m_nav_pill_menu && m_nav_pill_menu->isVisible())
            && !(m_nav_pill_active && m_nav_pill && m_nav_pill->is_hovered())) {
            hide();
        }
    });
    apply_theme();

    connect(&BlujayOmarchyThemeWatcher::the(), &BlujayOmarchyThemeWatcher::changed, this, [this] {
        apply_theme();
    });

    qApp->installEventFilter(this);
    m_window.installEventFilter(this);
}

BlujayHistoryTrail::~BlujayHistoryTrail()
{
    hide();
}

size_t BlujayHistoryTrail::max_visible_nodes_for_width(int available_width)
{
    constexpr int reserved_for_chrome_and_overflow = 2 * CARD_HORIZONTAL_PADDING + 2 * 56;
    constexpr int approx_slot_width = 2 * INACTIVE_NODE_RADIUS + NODE_CONNECTOR_GAP;
    int usable = max(0, available_width - reserved_for_chrome_and_overflow);
    int fit = usable / approx_slot_width;
    return static_cast<size_t>(clamp(fit, 3, 11));
}

BlujayHistoryTrailWindow BlujayHistoryTrail::compute_trail_window(size_t total_nodes, size_t current_index, size_t max_visible_nodes)
{
    if (total_nodes == 0 || max_visible_nodes == 0)
        return {};

    auto clamped_current = min(current_index, total_nodes - 1);
    if (total_nodes <= max_visible_nodes) {
        return {
            .start_index = 0,
            .end_index = total_nodes,
            .hidden_left = 0,
            .hidden_right = 0,
        };
    }

    auto half = max_visible_nodes / 2;
    size_t start_index = 0;
    if (clamped_current <= half)
        start_index = 0;
    else if (clamped_current + (max_visible_nodes - half) >= total_nodes)
        start_index = total_nodes - max_visible_nodes;
    else
        start_index = clamped_current - half;

    auto end_index = start_index + max_visible_nodes;
    return {
        .start_index = start_index,
        .end_index = end_index,
        .hidden_left = start_index,
        .hidden_right = total_nodes - end_index,
    };
}

BlujayNavPillGeometry BlujayHistoryTrail::compute_nav_pill_geometry(QRect const& back_button_rect, QRect const& forward_button_rect, QSize const& window_size, bool include_shadow_margin)
{
    auto buttons_rect = back_button_rect.united(forward_button_rect);
    if (!buttons_rect.isValid())
        return {};

    auto desired_card = buttons_rect.adjusted(-PILL_HORIZONTAL_PADDING, -PILL_VERTICAL_PADDING, PILL_HORIZONTAL_PADDING, PILL_VERTICAL_PADDING);
    QPoint shift { 0, 0 };
    if (window_size.width() > 0 && window_size.height() > 0) {
        int clamped_x = clamp(desired_card.x(), 0, max(0, window_size.width() - desired_card.width()));
        int clamped_y = clamp(desired_card.y(), 0, max(0, window_size.height() - desired_card.height()));
        shift = QPoint { clamped_x - desired_card.x(), clamped_y - desired_card.y() };
    }

    auto window_card_rect = desired_card.translated(shift);
    auto window_back_rect = back_button_rect.translated(shift);
    auto window_forward_rect = forward_button_rect.translated(shift);

    int shadow_margin = include_shadow_margin ? PILL_SHADOW_MARGIN : 0;
    auto widget_rect = window_card_rect.adjusted(-shadow_margin, -shadow_margin, shadow_margin, shadow_margin);
    auto origin = widget_rect.topLeft();

    return {
        .widget_rect = widget_rect,
        .card_rect = window_card_rect.translated(-origin),
        .back_button_rect = window_back_rect.translated(-origin),
        .forward_button_rect = window_forward_rect.translated(-origin),
    };
}

BlujayNavPillButtonState BlujayHistoryTrail::nav_pill_button_state(BlujayHistoryTrailState const& state)
{
    if (state.nodes.is_empty())
        return {};

    auto current_index = min(state.current_index, state.nodes.size() - 1);
    auto const& current_node = state.nodes[current_index];
    bool back_is_close_gate = current_node.kind == BlujayHistoryTrailNodeKind::CloseTabGate;

    return {
        .can_go_back = current_index > 0,
        .can_go_forward = current_index + 1 < state.nodes.size(),
        .back_is_close_gate = back_is_close_gate,
        .close_gate_target = back_is_close_gate ? current_node.host : QString {},
    };
}

Optional<int> BlujayHistoryTrail::transient_hide_timeout_ms(bool nav_pill_active, bool nav_pill_hovered, bool is_close_gate)
{
    if (nav_pill_active) {
        if (nav_pill_hovered)
            return {};
        return is_close_gate ? CLOSE_GATE_TRANSIENT_TIMEOUT_MS : NAV_PILL_LEAVE_TIMEOUT_MS;
    }
    return is_close_gate ? CLOSE_GATE_TRANSIENT_TIMEOUT_MS : TRANSIENT_HIDE_TIMEOUT_MS;
}

QString BlujayHistoryTrail::monogram_for_node(BlujayHistoryTrailNode const& node)
{
    auto pick_first_alnum = [](QString const& source) -> QString {
        for (auto ch : source) {
            if (ch.isLetterOrNumber())
                return QString(ch.toUpper());
        }
        return {};
    };

    if (!node.host.isEmpty()) {
        if (auto letter = pick_first_alnum(node.host); !letter.isEmpty())
            return letter;
    }
    if (!node.title.isEmpty()) {
        if (auto letter = pick_first_alnum(node.title); !letter.isEmpty())
            return letter;
    }
    return QStringLiteral("•");
}

QImage BlujayHistoryTrail::render_trail_image(BlujayHistoryTrailState const& state, BlujayOverlayColors const& colors, int max_width, qreal device_pixel_ratio, bool include_shadow_margin)
{
    if (state.nodes.is_empty())
        return {};

    auto dpr = max(1.0, device_pixel_ratio);
    int shadow_margin = include_shadow_margin ? SHADOW_MARGIN : 0;
    auto clamped_max_card_width = clamp(max_width - 2 * shadow_margin, MIN_CARD_WIDTH, MAX_CARD_WIDTH);
    auto current_index = min(state.current_index, state.nodes.size() - 1);
    auto const& current_node = state.nodes[current_index];

    auto max_visible = max_visible_nodes_for_width(clamped_max_card_width);
    auto window = compute_trail_window(state.nodes.size(), current_index, max_visible);
    auto visible_count = window.end_index - window.start_index;

    QFont overflow_font = QApplication::font();
    overflow_font.setPixelSize(11);
    overflow_font.setWeight(QFont::DemiBold);
    QFontMetrics overflow_metrics(overflow_font);

    QString left_overflow_text = window.hidden_left > 0 ? QStringLiteral("« %1").arg(window.hidden_left) : QString {};
    QString right_overflow_text = window.hidden_right > 0 ? QStringLiteral("%1 »").arg(window.hidden_right) : QString {};

    int left_end_width = window.hidden_left > 0
        ? max(32, overflow_metrics.horizontalAdvance(left_overflow_text) + 14) + OVERFLOW_PILL_RAIL_LENGTH
        : END_CAP_WIDTH + END_CAP_RAIL_LENGTH;
    int right_end_width = window.hidden_right > 0
        ? max(32, overflow_metrics.horizontalAdvance(right_overflow_text) + 14) + OVERFLOW_PILL_RAIL_LENGTH
        : END_CAP_WIDTH + END_CAP_RAIL_LENGTH;

    int nodes_width = 0;
    for (size_t i = window.start_index; i < window.end_index; ++i) {
        int diameter = (i == current_index ? ACTIVE_NODE_RADIUS : INACTIVE_NODE_RADIUS) * 2;
        nodes_width += diameter;
        if (i + 1 < window.end_index)
            nodes_width += NODE_CONNECTOR_GAP;
    }

    int trail_total_width = left_end_width + nodes_width + right_end_width;

    QFont title_font = QApplication::font();
    title_font.setPixelSize(13);
    title_font.setWeight(QFont::DemiBold);
    QFontMetrics title_metrics(title_font);

    QFont subtitle_font = QApplication::font();
    subtitle_font.setPixelSize(11);
    subtitle_font.setWeight(QFont::Medium);
    QFontMetrics subtitle_metrics(subtitle_font);

    QString raw_title = current_node.title.isEmpty() ? fallback_title_for_url(current_node.url, current_node.host) : current_node.title;
    QString subtitle = subtitle_for_state(state, raw_title);
    bool has_subtitle = !subtitle.isEmpty();

    int desired_text_width = max(title_metrics.horizontalAdvance(raw_title), has_subtitle ? subtitle_metrics.horizontalAdvance(subtitle) : 0);
    int desired_inner_width = max(trail_total_width, min(desired_text_width, clamped_max_card_width - 2 * CARD_HORIZONTAL_PADDING));
    int card_width = clamp(desired_inner_width + 2 * CARD_HORIZONTAL_PADDING, MIN_CARD_WIDTH, clamped_max_card_width);
    int subtitle_block_height = has_subtitle ? (SUBTITLE_TOP_GAP + subtitle_metrics.height()) : 0;
    int card_height = CARD_TOP_PADDING + TRAIL_ROW_HEIGHT + TITLE_TOP_GAP + title_metrics.height() + subtitle_block_height + CARD_BOTTOM_PADDING;

    QSize logical_size { card_width + 2 * shadow_margin, card_height + 2 * shadow_margin };
    QImage image(QSize(static_cast<int>(std::ceil(logical_size.width() * dpr)), static_cast<int>(std::ceil(logical_size.height() * dpr))), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);

    auto surface_color = resolved_card_surface_color(colors, include_shadow_margin);
    auto border_color = resolved_card_border_color(colors);
    auto accent_color = colors.accent.isValid() ? colors.accent : QColor(0x4c, 0x8d, 0xff);
    auto close_gate_color = resolved_close_gate_color(colors);
    auto text_color = colors.text.isValid() ? colors.text : QColor(Qt::white);
    auto muted_color = colors.muted_text.isValid() ? colors.muted_text : with_alpha(text_color, 170);
    auto node_surface = colors.field_background.isValid() ? colors.field_background : blend(text_color, surface_color, 0.08);
    bool in_source_section = current_index < state.current_tab_start_index;

    image.fill(include_shadow_margin ? Qt::transparent : surface_color);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    QRectF card_rect(shadow_margin, shadow_margin, card_width, card_height);

    if (include_shadow_margin) {
        // Soft elevated shadow painted directly into the image margin so it composites identically on Wayland and Qt widgets.
        struct ShadowLayer {
            qreal spread;
            qreal y_offset;
            int alpha;
        };
        static constexpr ShadowLayer shadow_layers[] = {
            { 10.0, 5.0, 14 },
            { 6.0, 3.5, 22 },
            { 3.0, 2.0, 28 },
            { 1.0, 1.0, 34 },
        };
        painter.setPen(Qt::NoPen);
        for (auto const& layer : shadow_layers) {
            int alpha = colors.is_dark ? layer.alpha + 14 : layer.alpha;
            painter.setBrush(QColor(0, 0, 0, alpha));
            painter.drawRoundedRect(
                card_rect.adjusted(-layer.spread, -layer.spread + layer.y_offset, layer.spread, layer.spread + layer.y_offset),
                CARD_CORNER_RADIUS + layer.spread * 0.5,
                CARD_CORNER_RADIUS + layer.spread * 0.5);
        }

        // Card surface and crisp border.
        painter.setBrush(surface_color);
        painter.setPen(QPen(border_color, 1.0));
        painter.drawRoundedRect(card_rect.adjusted(0.5, 0.5, -0.5, -0.5), CARD_CORNER_RADIUS, CARD_CORNER_RADIUS);

        // Subtle inner highlight along top edge in dark mode for crisp glass depth.
        if (colors.is_dark) {
            painter.setPen(QPen(QColor(255, 255, 255, 18), 1.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(card_rect.adjusted(1.5, 1.5, -1.5, -1.5), CARD_CORNER_RADIUS - 1.0, CARD_CORNER_RADIUS - 1.0);
        }
    }

    // Compute horizontal center of each visible node.
    qreal trail_y = card_rect.top() + CARD_TOP_PADDING + TRAIL_ROW_HEIGHT / 2.0;
    qreal trail_left = card_rect.center().x() - trail_total_width / 2.0;

    Vector<qreal> node_centers_x;
    Vector<qreal> node_radii;
    node_centers_x.ensure_capacity(visible_count);
    node_radii.ensure_capacity(visible_count);

    qreal cursor_x = trail_left + left_end_width;
    for (size_t i = window.start_index; i < window.end_index; ++i) {
        qreal radius = (i == current_index) ? ACTIVE_NODE_RADIUS : INACTIVE_NODE_RADIUS;
        node_centers_x.append(cursor_x + radius);
        node_radii.append(radius);
        cursor_x += 2.0 * radius + NODE_CONNECTOR_GAP;
    }

    auto draw_rail = [&](qreal x1, qreal x2, bool is_visited) {
        if (x2 <= x1 + 1.0)
            return;
        if (is_visited) {
            QPen pen(with_alpha(accent_color, 155), 2.0, Qt::SolidLine, Qt::RoundCap);
            painter.setPen(pen);
        } else {
            QPen pen(with_alpha(muted_color, 125), 1.6, Qt::DashLine, Qt::RoundCap);
            pen.setDashPattern({ 2.5, 3.0 });
            painter.setPen(pen);
        }
        painter.drawLine(QPointF(x1, trail_y), QPointF(x2, trail_y));
    };

    // Draw connecting rail segments between visible nodes.
    for (size_t local = 0; local + 1 < visible_count; ++local) {
        size_t global_index = window.start_index + local;
        qreal x1 = node_centers_x[local] + node_radii[local] + 2.0;
        qreal x2 = node_centers_x[local + 1] - node_radii[local + 1] - 2.0;
        bool is_visited = global_index < current_index
            && (in_source_section || global_index >= state.current_tab_start_index);
        draw_rail(x1, x2, is_visited);
    }

    // Left end indicator: overflow pill or start dead-end cap.
    qreal first_node_left = node_centers_x.first() - node_radii.first();
    if (window.hidden_left > 0) {
        int pill_w = left_end_width - OVERFLOW_PILL_RAIL_LENGTH;
        QRectF pill_rect(trail_left, trail_y - OVERFLOW_PILL_HEIGHT / 2.0, pill_w, OVERFLOW_PILL_HEIGHT);
        bool left_rail_visited = in_source_section || window.start_index >= state.current_tab_start_index;
        draw_rail(pill_rect.right() + 2.0, first_node_left - 2.0, left_rail_visited);

        painter.setBrush(with_alpha(node_surface, 230));
        painter.setPen(QPen(with_alpha(border_color, 150), 1.0));
        painter.drawRoundedRect(pill_rect, OVERFLOW_PILL_HEIGHT / 2.0, OVERFLOW_PILL_HEIGHT / 2.0);
        painter.setFont(overflow_font);
        painter.setPen(muted_color);
        painter.drawText(pill_rect, Qt::AlignCenter, left_overflow_text);
    } else {
        bool left_bumped = state.hit_boundary && state.last_direction < 0;
        QRectF cap_rect(trail_left, trail_y - END_CAP_HEIGHT / 2.0, END_CAP_WIDTH, END_CAP_HEIGHT);
        bool left_rail_visited = (in_source_section || state.current_tab_start_index == 0) && (current_index > 0 || left_bumped);
        draw_rail(cap_rect.right() + 2.0, first_node_left - 2.0, left_rail_visited);

        if (left_bumped) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(accent_color, 70));
            painter.drawRoundedRect(cap_rect.adjusted(-3.0, -3.0, 3.0, 3.0), 4.5, 4.5);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(left_bumped ? accent_color : with_alpha(muted_color, current_index == 0 ? 180 : 105));
        painter.drawRoundedRect(cap_rect, END_CAP_WIDTH / 2.0, END_CAP_WIDTH / 2.0);
    }

    // Right end indicator: overflow pill or latest-page dead-end cap.
    qreal last_node_right = node_centers_x.last() + node_radii.last();
    qreal trail_right = trail_left + trail_total_width;
    if (window.hidden_right > 0) {
        int pill_w = right_end_width - OVERFLOW_PILL_RAIL_LENGTH;
        QRectF pill_rect(trail_right - pill_w, trail_y - OVERFLOW_PILL_HEIGHT / 2.0, pill_w, OVERFLOW_PILL_HEIGHT);
        draw_rail(last_node_right + 2.0, pill_rect.left() - 2.0, false);

        painter.setBrush(with_alpha(node_surface, 200));
        painter.setPen(QPen(with_alpha(border_color, 120), 1.0));
        painter.drawRoundedRect(pill_rect, OVERFLOW_PILL_HEIGHT / 2.0, OVERFLOW_PILL_HEIGHT / 2.0);
        painter.setFont(overflow_font);
        painter.setPen(muted_color);
        painter.drawText(pill_rect, Qt::AlignCenter, right_overflow_text);
    } else {
        bool right_bumped = state.hit_boundary && state.last_direction > 0;
        QRectF cap_rect(trail_right - END_CAP_WIDTH, trail_y - END_CAP_HEIGHT / 2.0, END_CAP_WIDTH, END_CAP_HEIGHT);
        draw_rail(last_node_right + 2.0, cap_rect.left() - 2.0, right_bumped);

        if (right_bumped) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(accent_color, 70));
            painter.drawRoundedRect(cap_rect.adjusted(-3.0, -3.0, 3.0, 3.0), 4.5, 4.5);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(right_bumped ? accent_color : with_alpha(muted_color, current_index + 1 == state.nodes.size() ? 180 : 105));
        painter.drawRoundedRect(cap_rect, END_CAP_WIDTH / 2.0, END_CAP_WIDTH / 2.0);
    }

    // Draw each visible node (favicon inside circular badge, or monogram fallback).
    QFont active_monogram_font = QApplication::font();
    active_monogram_font.setPixelSize(13);
    active_monogram_font.setWeight(QFont::Bold);

    QFont inactive_monogram_font = QApplication::font();
    inactive_monogram_font.setPixelSize(11);
    inactive_monogram_font.setWeight(QFont::DemiBold);

    for (size_t local = 0; local < visible_count; ++local) {
        size_t global_index = window.start_index + local;
        auto const& node = state.nodes[global_index];
        bool is_current = global_index == current_index;
        bool is_forward = global_index > current_index;
        bool is_close_gate = node.kind == BlujayHistoryTrailNodeKind::CloseTabGate;
        bool is_dimmed_source = node.kind == BlujayHistoryTrailNodeKind::SourceTab && !in_source_section;
        qreal cx = node_centers_x[local];
        qreal radius = node_radii[local];
        QRectF circle_rect(cx - radius, trail_y - radius, 2.0 * radius, 2.0 * radius);

        if (is_current) {
            auto active_ring_color = is_close_gate ? close_gate_color : accent_color;
            // Soft outer halo ring around the current node.
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(active_ring_color, colors.is_dark ? 52 : 40));
            painter.drawEllipse(circle_rect.adjusted(-3.5, -3.5, 3.5, 3.5));

            auto active_fill = blend(active_ring_color, node_surface, is_close_gate ? 0.18 : 0.14);
            painter.setBrush(active_fill);
            painter.setPen(QPen(active_ring_color, 2.0));
            painter.drawEllipse(circle_rect);
        } else {
            auto fill = with_alpha(node_surface, (is_forward || is_dimmed_source) ? 180 : 230);
            auto stroke = with_alpha(border_color, (is_forward || is_dimmed_source) ? 95 : 155);
            painter.setBrush(fill);
            painter.setPen(QPen(stroke, 1.0));
            painter.drawEllipse(circle_rect);
        }

        if (is_close_gate) {
            qreal cross_half = is_current ? 5.5 : 4.2;
            auto cross_color = is_current ? close_gate_color : with_alpha(muted_color, in_source_section ? 210 : 165);
            QPen cross_pen(cross_color, is_current ? 2.2 : 1.6, Qt::SolidLine, Qt::RoundCap);
            painter.setPen(cross_pen);
            painter.drawLine(QPointF(cx - cross_half, trail_y - cross_half), QPointF(cx + cross_half, trail_y + cross_half));
            painter.drawLine(QPointF(cx + cross_half, trail_y - cross_half), QPointF(cx - cross_half, trail_y + cross_half));
            continue;
        }

        int icon_size = is_current ? ACTIVE_ICON_SIZE : INACTIVE_ICON_SIZE;
        QPixmap pixmap;
        if (!node.favicon.isNull())
            pixmap = node.favicon.pixmap(QSize(icon_size, icon_size), dpr);

        if (!pixmap.isNull()) {
            painter.save();
            if (is_dimmed_source)
                painter.setOpacity(0.58);
            else if (is_forward)
                painter.setOpacity(0.65);
            else if (!is_current)
                painter.setOpacity(0.88);

            QRectF icon_rect(cx - icon_size / 2.0, trail_y - icon_size / 2.0, icon_size, icon_size);
            QPainterPath clip_path;
            clip_path.addRoundedRect(icon_rect, 4.0, 4.0);
            painter.setClipPath(clip_path);
            painter.drawPixmap(icon_rect.toRect(), pixmap);
            painter.restore();
        } else {
            painter.setFont(is_current ? active_monogram_font : inactive_monogram_font);
            painter.setPen(is_current ? accent_color : with_alpha(muted_color, (is_forward || is_dimmed_source) ? 155 : 225));
            painter.drawText(circle_rect, Qt::AlignCenter, monogram_for_node(node));
        }
    }

    // Draw current page title centered below the trail.
    int text_available_width = card_width - 2 * CARD_HORIZONTAL_PADDING;
    QString elided_title = title_metrics.elidedText(raw_title, Qt::ElideRight, text_available_width);
    qreal title_top = card_rect.top() + CARD_TOP_PADDING + TRAIL_ROW_HEIGHT + TITLE_TOP_GAP;
    QRectF title_rect(card_rect.left() + CARD_HORIZONTAL_PADDING, title_top, text_available_width, title_metrics.height());
    painter.setFont(title_font);
    painter.setPen(text_color);
    painter.drawText(title_rect, Qt::AlignHCenter | Qt::AlignVCenter, elided_title);

    // Draw domain subtitle centered below the title when available.
    if (has_subtitle) {
        qreal subtitle_top = title_rect.bottom() + SUBTITLE_TOP_GAP;
        QString elided_subtitle = subtitle_metrics.elidedText(subtitle, Qt::ElideMiddle, text_available_width);
        QRectF subtitle_rect(card_rect.left() + CARD_HORIZONTAL_PADDING, subtitle_top, text_available_width, subtitle_metrics.height());
        painter.setFont(subtitle_font);
        painter.setPen(muted_color);
        painter.drawText(subtitle_rect, Qt::AlignHCenter | Qt::AlignVCenter, elided_subtitle);
    }

    return image;
}

void BlujayHistoryTrail::appearance_changed()
{
    apply_theme();
}

void BlujayHistoryTrail::apply_theme()
{
    bool is_private = m_window.is_private() == WebView::IsPrivate::Yes
        || (m_window.current_tab() && m_window.current_tab()->is_private() == WebView::IsPrivate::Yes);
    auto updated = resolve_blujay_overlay_colors(
        m_window,
        is_private,
        Application::settings().appearance(),
        BlujayOmarchyThemeWatcher::the().colors());
    if (updated == m_colors)
        return;
    m_colors = AK::move(updated);
    if (m_nav_pill)
        m_nav_pill->apply_theme(m_colors);
    if (m_visible)
        present_current_state();
}

bool BlujayHistoryTrail::apply_metadata_update_to_state(BlujayHistoryTrailState& state, QString const& url, Optional<QString> const& title, Optional<QIcon> const& favicon)
{
    if (url.isEmpty())
        return false;

    bool changed = false;
    for (auto& node : state.nodes) {
        if (node.kind == BlujayHistoryTrailNodeKind::CloseTabGate || node.url != url)
            continue;
        if (title.has_value() && !title->isEmpty() && *title != url && node.title != *title) {
            node.title = *title;
            changed = true;
        }
        if (favicon.has_value() && !favicon->isNull()) {
            node.favicon = *favicon;
            changed = true;
        }
    }
    return changed;
}

void BlujayHistoryTrail::apply_initial_position_for_traversal(BlujayHistoryTrailState& state, size_t target_index, int direction, bool hit_boundary)
{
    state.last_direction = direction;
    if (state.nodes.is_empty()) {
        state.current_index = 0;
        state.hit_boundary = hit_boundary;
        return;
    }

    if (direction < 0 && hit_boundary && state.current_tab_start_index > 0) {
        state.current_index = state.current_tab_start_index - 1;
        state.hit_boundary = false;
        return;
    }

    state.current_index = min(state.current_tab_start_index + target_index, state.nodes.size() - 1);
    state.hit_boundary = hit_boundary;
}

BlujayHistoryTrailTraversalOutcome BlujayHistoryTrail::apply_traversal_while_visible(BlujayHistoryTrailState& state, int direction, size_t target_index, bool hit_boundary, bool modifier_still_held)
{
    if (state.nodes.is_empty())
        return {};

    auto clamped_current = min(state.current_index, state.nodes.size() - 1);
    auto const& current_node = state.nodes[clamped_current];

    if (current_node.kind == BlujayHistoryTrailNodeKind::CloseTabGate) {
        if (direction < 0 && clamped_current > 0) {
            state.current_index = clamped_current - 1;
            state.last_direction = -1;
            state.hit_boundary = false;
            if (!modifier_still_held) {
                return {
                    .action = BlujayHistoryTrailTraversalAction::CloseToSource,
                    .source_step = state.nodes[state.current_index].step,
                };
            }
            return {};
        }
        if (direction > 0) {
            state.last_direction = 1;
            state.current_index = min(state.current_tab_start_index + target_index, state.nodes.size() - 1);
            state.hit_boundary = false;
            return {};
        }
    }

    apply_initial_position_for_traversal(state, target_index, direction, hit_boundary);
    return {};
}

bool BlujayHistoryTrail::step_state_by_delta(BlujayHistoryTrailState& state, int delta)
{
    if (state.nodes.is_empty())
        return false;

    auto desired = static_cast<i64>(state.current_index) + delta;
    bool hit_boundary = desired < 0 || static_cast<u64>(desired) >= state.nodes.size();
    if (!hit_boundary)
        state.current_index = static_cast<size_t>(desired);
    state.last_direction = delta < 0 ? -1 : 1;
    state.hit_boundary = hit_boundary;
    return !hit_boundary;
}

void BlujayHistoryTrail::note_tab_url(Tab const& tab, URL::URL const& url)
{
    auto url_string = qstring_from_ak_string(url.serialize());
    if (url_string.isEmpty())
        return;

    // A URL change arrives before the new document reports its own title and favicon; keep any previously
    // recorded live_title_url / live_favicon_url as-is so stale title/icon from the prior page cannot be
    // attributed to this URL.
    auto it = m_tab_metadata_cache.find(&tab);
    if (it == m_tab_metadata_cache.end())
        return;
    if (it->live_title_url != url_string)
        it->live_title_url.clear();
    if (it->live_favicon_url != url_string)
        it->live_favicon_url.clear();
}

void BlujayHistoryTrail::note_tab_title(Tab const& tab, QString const& title)
{
    if (!tab.is_loaded())
        return;

    auto url_string = qstring_from_ak_string(tab.view().url().serialize());
    if (url_string.isEmpty())
        return;

    auto& tab_cache = m_tab_metadata_cache[&tab];
    tab_cache.live_title_url = url_string;

    if (!title.isEmpty() && title != url_string) {
        if (tab_cache.pages.size() >= MAX_CACHED_ENTRIES_PER_TAB && !tab_cache.pages.contains(url_string))
            tab_cache.pages.clear();
        tab_cache.pages[url_string].title = title;

        if (m_visible && m_active_tab == &tab && apply_metadata_update_to_state(m_state, url_string, title, {}))
            present_current_state();
    }
}

void BlujayHistoryTrail::note_tab_favicon(Tab const& tab, QIcon const& favicon)
{
    if (!tab.is_loaded() || favicon.isNull())
        return;

    auto url_string = qstring_from_ak_string(tab.view().url().serialize());
    if (url_string.isEmpty())
        return;

    auto& tab_cache = m_tab_metadata_cache[&tab];
    tab_cache.live_favicon_url = url_string;

    if (tab_cache.pages.size() >= MAX_CACHED_ENTRIES_PER_TAB && !tab_cache.pages.contains(url_string))
        tab_cache.pages.clear();
    tab_cache.pages[url_string].favicon = favicon;

    if (m_visible && m_active_tab == &tab && apply_metadata_update_to_state(m_state, url_string, {}, favicon))
        present_current_state();
}

void BlujayHistoryTrail::note_tab_load_finished(Tab const& tab)
{
    if (!tab.is_loaded())
        return;

    auto url_string = qstring_from_ak_string(tab.view().url().serialize());
    if (url_string.isEmpty())
        return;

    auto& tab_cache = m_tab_metadata_cache[&tab];
    if (tab_cache.pages.size() >= MAX_CACHED_ENTRIES_PER_TAB && !tab_cache.pages.contains(url_string))
        tab_cache.pages.clear();

    auto& entry = tab_cache.pages[url_string];
    Optional<QString> updated_title;
    Optional<QIcon> updated_favicon;

    auto title = tab.title();
    if (!title.isEmpty() && title != url_string) {
        entry.title = title;
        tab_cache.live_title_url = url_string;
        updated_title = AK::move(title);
    }
    if (!tab.favicon().isNull()) {
        entry.favicon = tab.favicon();
        tab_cache.live_favicon_url = url_string;
        updated_favicon = tab.favicon();
    }

    if (m_visible && m_active_tab == &tab && apply_metadata_update_to_state(m_state, url_string, updated_title, updated_favicon))
        present_current_state();
}

void BlujayHistoryTrail::did_open_child_tab(Tab& child, Tab& source)
{
    if (&child == &source)
        return;
    m_fork_source_tabs.insert(&child, QPointer<Tab>(&source));
}

void BlujayHistoryTrail::did_switch_tab(Tab* tab)
{
    if ((m_visible || m_nav_pill_active) && m_active_tab != tab)
        hide();
    apply_theme();
    if (tab && tab->is_loaded() && !tab->is_loading())
        note_tab_load_finished(*tab);
}

void BlujayHistoryTrail::did_close_tab(Tab const& tab)
{
    m_tab_metadata_cache.remove(&tab);
    m_fork_source_tabs.remove(&tab);
    for (auto it = m_fork_source_tabs.begin(); it != m_fork_source_tabs.end();) {
        if (!it.value() || it.value() == &tab)
            it = m_fork_source_tabs.erase(it);
        else
            ++it;
    }
    if (m_active_tab == &tab)
        hide();
}

void BlujayHistoryTrail::did_replace_tab(Tab const& old_tab, Tab& new_tab)
{
    if (auto it = m_tab_metadata_cache.find(&old_tab); it != m_tab_metadata_cache.end()) {
        auto cached = AK::move(it.value());
        m_tab_metadata_cache.erase(it);
        m_tab_metadata_cache.insert(&new_tab, AK::move(cached));
    }
    if (auto it = m_fork_source_tabs.find(&old_tab); it != m_fork_source_tabs.end()) {
        auto source = it.value();
        m_fork_source_tabs.erase(it);
        if (source && source != &new_tab)
            m_fork_source_tabs.insert(&new_tab, source);
    }
    for (auto it = m_fork_source_tabs.begin(); it != m_fork_source_tabs.end(); ++it) {
        if (it.value() == &old_tab)
            it.value() = &new_tab;
    }
    if (m_active_tab == &old_tab)
        hide();
}

bool BlujayHistoryTrail::is_nav_pill_visible() const
{
    return m_nav_pill_active && m_nav_pill && m_nav_pill->isVisible();
}

bool BlujayHistoryTrail::has_fork_source(Tab const& tab) const
{
    return live_source_tab_for(tab) != nullptr;
}

Tab* BlujayHistoryTrail::live_source_tab_for(Tab const& tab) const
{
    auto it = m_fork_source_tabs.constFind(&tab);
    if (it == m_fork_source_tabs.constEnd())
        return nullptr;
    auto* source = it.value().data();
    if (!source || source == &tab || m_window.tab_index(source) < 0)
        return nullptr;
    return source;
}

void BlujayHistoryTrail::append_tab_history_nodes(BlujayHistoryTrailState& state, Tab const& tab, BlujayHistoryTrailNodeKind kind, bool include_forward, Optional<i32> current_step) const
{
    auto cache_it = m_tab_metadata_cache.constFind(&tab);
    auto const* tab_cache = cache_it != m_tab_metadata_cache.constEnd() ? &cache_it.value() : nullptr;

    if (!tab.is_loaded()) {
        auto current_raw_url = tab.url();
        auto current_url = qstring_from_ak_string(current_raw_url.serialize());
        auto current_host = host_label_for_url(current_url);
        QString current_title = tab.title();
        QIcon current_favicon = tab.favicon();

        if (tab_cache) {
            if (auto cached = tab_cache->pages.constFind(current_url); cached != tab_cache->pages.constEnd()) {
                if (current_title.isEmpty() || current_title == current_url)
                    current_title = cached->title;
                if (current_favicon.isNull())
                    current_favicon = cached->favicon;
            }
        }
        if (current_title.isEmpty() || current_title == current_url)
            current_title = fallback_title_for_url(current_url, current_host);

        state.nodes.append({
            .kind = kind,
            .step = current_step,
            .title = AK::move(current_title),
            .url = AK::move(current_url),
            .host = AK::move(current_host),
            .favicon = AK::move(current_favicon),
        });
        return;
    }

    auto const& view = tab.view();
    auto back_items = view.session_history_traversal_menu_items(-1);
    Vector<RemoteView::SessionHistoryTraversalMenuItem> forward_items;
    if (include_forward)
        forward_items = view.session_history_traversal_menu_items(1);

    auto make_node_from_menu_item = [&](RemoteView::SessionHistoryTraversalMenuItem const& item) -> BlujayHistoryTrailNode {
        auto url = qstring_from_ak_string(item.url);
        auto host = host_label_for_url(url);
        QString title;
        QIcon favicon;

        if (tab_cache) {
            if (auto cached = tab_cache->pages.constFind(url); cached != tab_cache->pages.constEnd()) {
                title = cached->title;
                favicon = cached->favicon;
            }
        }

        if (title.isEmpty()) {
            auto menu_title = qstring_from_ak_string(item.title);
            if (!menu_title.isEmpty() && menu_title != url)
                title = AK::move(menu_title);
        }
        if (title.isEmpty())
            title = fallback_title_for_url(url, host);

        if (favicon.isNull() && item.favicon_png.has_value())
            favicon = favicon_from_png(item.favicon_png->bytes(), ACTIVE_ICON_SIZE);

        return {
            .kind = kind,
            .step = item.step,
            .title = AK::move(title),
            .url = AK::move(url),
            .host = AK::move(host),
            .favicon = AK::move(favicon),
        };
    };

    state.nodes.ensure_capacity(state.nodes.size() + back_items.size() + 1 + forward_items.size());

    // Back items are returned nearest-first, so reverse them for oldest -> newest trail order.
    for (size_t i = back_items.size(); i > 0; --i)
        state.nodes.append(make_node_from_menu_item(back_items[i - 1]));

    // Committed current page node: only trust live tab.title()/tab.favicon() when they belong to current_url,
    // otherwise fall back to our cache and the history store so an in-flight navigation never stamps the old
    // page's title or favicon onto the new URL.
    auto current_raw_url = view.url();
    auto current_url = qstring_from_ak_string(current_raw_url.serialize());
    auto current_host = host_label_for_url(current_url);
    QString current_title;
    QIcon current_favicon;

    bool live_title_is_fresh = (tab_cache && tab_cache->live_title_url == current_url) || !tab.is_loading();
    bool live_favicon_is_fresh = (tab_cache && tab_cache->live_favicon_url == current_url) || !tab.is_loading();

    if (live_title_is_fresh) {
        auto live_title = tab.title();
        if (!live_title.isEmpty() && live_title != current_url)
            current_title = AK::move(live_title);
    }
    if (live_favicon_is_fresh && !tab.favicon().isNull())
        current_favicon = tab.favicon();

    if (tab_cache) {
        if (auto cached = tab_cache->pages.constFind(current_url); cached != tab_cache->pages.constEnd()) {
            if (current_title.isEmpty())
                current_title = cached->title;
            if (current_favicon.isNull())
                current_favicon = cached->favicon;
        }
    }

    if ((current_title.isEmpty() || current_favicon.isNull()) && view.is_private() == WebView::IsPrivate::No) {
        if (auto history_entry = m_window.history_entry_for_url(current_raw_url); history_entry.has_value()) {
            if (current_title.isEmpty() && history_entry->title.has_value() && !history_entry->title->is_empty())
                current_title = qstring_from_ak_string(*history_entry->title);
            if (current_favicon.isNull() && history_entry->favicon_png.has_value())
                current_favicon = favicon_from_png(history_entry->favicon_png->bytes(), ACTIVE_ICON_SIZE);
        }
    }

    if (current_title.isEmpty() || current_title == current_url)
        current_title = fallback_title_for_url(current_url, current_host);

    state.nodes.append({
        .kind = kind,
        .step = current_step,
        .title = AK::move(current_title),
        .url = AK::move(current_url),
        .host = AK::move(current_host),
        .favicon = AK::move(current_favicon),
    });

    for (auto const& item : forward_items)
        state.nodes.append(make_node_from_menu_item(item));
}

BlujayHistoryTrailState BlujayHistoryTrail::build_trail_state(Tab const& tab, size_t target_index, i32 committed_step, int direction, bool hit_boundary) const
{
    BlujayHistoryTrailState state;

    if (auto* source_tab = live_source_tab_for(tab)) {
        append_tab_history_nodes(state, *source_tab, BlujayHistoryTrailNodeKind::SourceTab, false, {});
        if (!state.nodes.is_empty()) {
            auto const& source_current = state.nodes.last();
            state.nodes.append({
                .kind = BlujayHistoryTrailNodeKind::CloseTabGate,
                .step = {},
                .title = QStringLiteral("Close tab?"),
                .url = {},
                .host = source_current.title,
                .favicon = {},
            });
            state.current_tab_start_index = state.nodes.size();
        }
    }

    append_tab_history_nodes(state, tab, BlujayHistoryTrailNodeKind::CurrentTab, true, committed_step);
    apply_initial_position_for_traversal(state, target_index, direction, hit_boundary);
    return state;
}

void BlujayHistoryTrail::start_transient_hide_timer()
{
    bool is_close_gate = false;
    if (!m_state.nodes.is_empty()) {
        auto current_index = min(m_state.current_index, m_state.nodes.size() - 1);
        is_close_gate = m_state.nodes[current_index].kind == BlujayHistoryTrailNodeKind::CloseTabGate;
    }

    bool nav_pill_hovered = m_nav_pill_active && m_nav_pill && m_nav_pill->is_hovered();
    if (auto timeout_ms = transient_hide_timeout_ms(m_nav_pill_active, nav_pill_hovered, is_close_gate); timeout_ms.has_value())
        m_transient_hide_timer.start(*timeout_ms);
    else
        m_transient_hide_timer.stop();
}

void BlujayHistoryTrail::begin_button_traversal(Tab& tab, i32 delta, QRect const& back_button_rect, QRect const& forward_button_rect)
{
    if (m_window.current_tab() != &tab || !tab.is_loaded())
        return;

    if (m_active_tab && m_active_tab != &tab)
        hide();

    apply_theme();
    m_active_tab = &tab;
    m_active_modifier = Qt::NoModifier;
    m_pending_step.clear();
    m_nav_pill_active = back_button_rect.isValid() && forward_button_rect.isValid();
    m_nav_pill_back_rect = back_button_rect;
    m_nav_pill_forward_rect = forward_button_rect;

    if (m_nav_pill_active) {
        show_nav_pill();
        m_nav_pill->set_button_state({
            .can_go_back = tab.view().can_navigate_back() || has_fork_source(tab),
            .can_go_forward = tab.view().can_navigate_forward(),
            .back_is_close_gate = false,
            .close_gate_target = {},
        });
        start_transient_hide_timer();
    }

    tab.view().traverse_the_history_by_delta(delta);
}

void BlujayHistoryTrail::on_keyboard_history_traversal(Tab& tab, i32 delta, Web::UIEvents::KeyModifier modifiers, size_t target_index, i32 committed_step, bool hit_boundary)
{
    if (m_window.blujay_overlay() && m_window.blujay_overlay()->is_open()) {
        hide();
        return;
    }

    if (m_window.current_tab() != &tab || !tab.is_loaded())
        return;

    apply_theme();

    bool has_keyboard_modifier = modifiers != Web::UIEvents::KeyModifier::Mod_None;
    auto required_modifier = has_keyboard_modifier ? modifier_for_web_event(modifiers) : Qt::NoModifier;
    bool modifier_still_held = has_keyboard_modifier
        && ((m_held_modifiers & required_modifier) != 0
            || (QApplication::keyboardModifiers() & required_modifier) != 0);

    int direction = delta < 0 ? -1 : 1;

    // Keyboard navigation is deferred until the modifier key is released; if the user already released it
    // before the IPC returned (a quick tap), execute the single step immediately with no HUD or timer.
    if (has_keyboard_modifier && !modifier_still_held) {
        if (m_visible && m_active_tab == &tab && !m_state.nodes.is_empty()) {
            auto outcome = apply_traversal_while_visible(m_state, direction, target_index, hit_boundary, false);
            if (outcome.action == BlujayHistoryTrailTraversalAction::CloseToSource) {
                close_active_tab_to_source(outcome.source_step);
                return;
            }
        }
        hide();
        if (!hit_boundary) {
            auto items = tab.view().session_history_traversal_menu_items(direction);
            if (!items.is_empty())
                tab.view().traverse_the_history_to_step(items.first().step);
        }
        return;
    }

    if (has_keyboard_modifier && m_nav_pill_active)
        clear_nav_pill();

    // If the trail HUD is already visible for this tab, pure back/forward stepping only moves the active
    // position along the existing trail. Re-querying back/forward items while Hub is mid-commit can briefly
    // disagree with RemoteView's cached URL, so reuse the already-built node list in place.
    if (m_visible && m_active_tab == &tab && !m_state.nodes.is_empty()) {
        if (has_keyboard_modifier) {
            // Modifier-held keyboard traversal does not navigate until release, so step relative to the
            // current HUD selection rather than resetting to Hub's un-moved index.
            m_active_modifier = required_modifier;
            m_transient_hide_timer.stop();
            step_while_visible(direction);
            return;
        }

        auto outcome = apply_traversal_while_visible(m_state, direction, target_index, hit_boundary, false);
        if (outcome.action == BlujayHistoryTrailTraversalAction::CloseToSource) {
            close_active_tab_to_source(outcome.source_step);
            return;
        }
        auto child_index = min(m_state.current_tab_start_index + target_index, m_state.nodes.size() - 1);
        if (m_state.nodes[child_index].kind == BlujayHistoryTrailNodeKind::CurrentTab)
            m_last_dispatched_step = m_state.nodes[child_index].step;
        m_pending_step.clear();
        m_active_modifier = Qt::NoModifier;
        sync_nav_pill_state();
        start_transient_hide_timer();
        present_current_state();
        return;
    }

    if (!tab.is_loading())
        note_tab_load_finished(tab);

    m_active_tab = &tab;
    m_state = build_trail_state(tab, target_index, committed_step, direction, hit_boundary);
    if (m_state.nodes.is_empty()) {
        hide();
        return;
    }

    m_visible = true;
    if (has_keyboard_modifier) {
        // Defer actual navigation until the modifier key is released.
        m_last_dispatched_step = committed_step;
        auto const& selected_node = m_state.nodes[m_state.current_index];
        m_pending_step = selected_node.kind == BlujayHistoryTrailNodeKind::CurrentTab ? selected_node.step : OptionalNone {};
        m_active_modifier = required_modifier;
        m_transient_hide_timer.stop();
    } else {
        auto child_index = min(m_state.current_tab_start_index + target_index, m_state.nodes.size() - 1);
        m_last_dispatched_step = m_state.nodes[child_index].step;
        m_pending_step.clear();
        m_active_modifier = Qt::NoModifier;
        sync_nav_pill_state();
        start_transient_hide_timer();
    }
    present_current_state();
}

void BlujayHistoryTrail::step_while_visible(int delta)
{
    if (!m_visible || !m_active_tab || !m_active_tab->is_loaded() || m_state.nodes.is_empty())
        return;

    step_state_by_delta(m_state, delta);
    auto const& node = m_state.nodes[m_state.current_index];
    if (node.kind == BlujayHistoryTrailNodeKind::CurrentTab)
        m_pending_step = node.step;
    else
        m_pending_step.clear();
    present_current_state();
}

void BlujayHistoryTrail::commit_pending_navigation()
{
    if (!m_pending_step.has_value() || !m_active_tab || !m_active_tab->is_loaded()) {
        m_pending_step.clear();
        return;
    }

    auto target_step = *m_pending_step;
    m_pending_step.clear();
    if (m_last_dispatched_step.has_value() && *m_last_dispatched_step == target_step)
        return;

    m_last_dispatched_step = target_step;
    m_active_tab->view().traverse_the_history_to_step(target_step);
}

void BlujayHistoryTrail::close_active_tab_to_source(Optional<i32> source_step)
{
    QPointer<Tab> child_tab = m_active_tab;
    QPointer<Tab> source_tab = child_tab ? live_source_tab_for(*child_tab) : nullptr;
    hide();

    if (!child_tab || !source_tab || child_tab == source_tab)
        return;

    int child_index = m_window.tab_index(child_tab);
    int source_index = m_window.tab_index(source_tab);
    if (child_index < 0 || source_index < 0)
        return;

    bool needs_beforeunload = child_tab->is_loaded() && child_tab->view().needs_beforeunload_check();
    if (!needs_beforeunload) {
        m_window.activate_tab(source_index);
        if (source_step.has_value() && source_tab && source_tab->is_loaded())
            source_tab->view().traverse_the_history_to_step(*source_step);
        if (child_tab) {
            if (int updated_child_index = m_window.tab_index(child_tab); updated_child_index >= 0)
                m_window.request_to_close_tab(updated_child_index);
        }
        return;
    }

    m_window.request_to_close_tab(child_index);
}

void BlujayHistoryTrail::present_current_state()
{
    if (!m_visible || !m_active_tab || !m_active_tab->is_loaded())
        return;

    auto& view = m_active_tab->view();
    if (view.width() <= 0 || view.height() <= 0)
        return;

#if defined(AK_OS_MACOS)
    constexpr bool include_shadow_margin = false;
#else
    constexpr bool include_shadow_margin = true;
#endif
    int shadow_margin = include_shadow_margin ? SHADOW_MARGIN : 0;
    int max_width = max(MIN_CARD_WIDTH + 2 * shadow_margin, view.width() - 32);
    auto image = render_trail_image(m_state, m_colors, max_width, view.devicePixelRatioF(), include_shadow_margin);
    if (image.isNull())
        return;

    auto logical_size = image.deviceIndependentSize().toSize();
    int x = (view.width() - logical_size.width()) / 2;
    int y = max(12, view.height() - logical_size.height() - CARD_BOTTOM_OFFSET + shadow_margin);
    QPoint position { x, y };

    // On Wayland, registering a floating QWidget (the nav pill) switches page presentation from the Wayland
    // subsurface to Qt painting, so the trail card must also render via its Qt SurfaceWidget while the pill is open.
    bool can_use_page_overlay = !is_nav_pill_visible();
    if (can_use_page_overlay && view.show_image_over_page(image, position)) {
        if (!m_presented_on_page && m_surface->isVisible()) {
            m_surface->hide();
            view.remove_floating_surface(*m_surface);
        }
        m_presented_on_page = true;
    } else {
        if (m_presented_on_page) {
            view.hide_image_over_page();
            m_presented_on_page = false;
        }
        auto surface_color = resolved_card_surface_color(m_colors, include_shadow_margin);
        auto border_color = resolved_card_border_color(m_colors);
        m_surface->set_presentation(AK::move(image), QRect(view.mapTo(&m_window, position), logical_size), surface_color, border_color, m_colors.is_dark);
        view.add_floating_surface(*m_surface);
        m_surface->show();
        m_surface->raise();
#if defined(AK_OS_MACOS)
        m_surface->update_appkit_chrome();
#endif
    }
}

void BlujayHistoryTrail::clear_surface()
{
    auto surface_was_visible = m_surface && m_surface->isVisible();
    if (m_surface)
        m_surface->hide();

    if (m_active_tab && m_active_tab->is_loaded()) {
        if (m_presented_on_page) {
            m_active_tab->view().hide_image_over_page();
        } else if (surface_was_visible && m_surface) {
            m_active_tab->view().remove_floating_surface(*m_surface);
        }
    }
    m_presented_on_page = false;
}

void BlujayHistoryTrail::show_nav_pill()
{
    if (!m_nav_pill || !m_nav_pill_active || !m_active_tab || !m_active_tab->is_loaded())
        return;

    auto& view = m_active_tab->view();
    if (m_presented_on_page) {
        view.hide_image_over_page();
        m_presented_on_page = false;
    }

    m_nav_pill->apply_theme(m_colors);
    update_nav_pill_geometry();
    view.add_floating_surface(*m_nav_pill);
    m_nav_pill->show();
    m_nav_pill->raise();
    m_nav_pill->sync_initial_hover();
#if defined(AK_OS_MACOS)
    m_nav_pill->update_appkit_chrome();
#endif
}

void BlujayHistoryTrail::update_nav_pill_geometry()
{
    if (!m_nav_pill || !m_nav_pill_active)
        return;
#if defined(AK_OS_MACOS)
    constexpr bool include_shadow_margin = false;
#else
    constexpr bool include_shadow_margin = true;
#endif
    auto geometry = compute_nav_pill_geometry(m_nav_pill_back_rect, m_nav_pill_forward_rect, m_window.size(), include_shadow_margin);
    if (!geometry.widget_rect.isValid())
        return;
    m_nav_pill->set_layout_geometry(geometry);
#if defined(AK_OS_MACOS)
    if (m_nav_pill->isVisible())
        m_nav_pill->update_appkit_chrome();
#endif
}

void BlujayHistoryTrail::sync_nav_pill_state()
{
    if (!m_nav_pill || !m_nav_pill_active)
        return;
    m_nav_pill->set_button_state(nav_pill_button_state(m_state));
    if (m_nav_pill->isVisible())
        m_nav_pill->raise();
}

void BlujayHistoryTrail::trigger_nav_pill_step(int delta)
{
    if (!m_active_tab || !m_active_tab->is_loaded()) {
        hide();
        return;
    }

    if (m_visible && !m_state.nodes.is_empty()) {
        auto current_index = min(m_state.current_index, m_state.nodes.size() - 1);
        if (m_state.nodes[current_index].kind == BlujayHistoryTrailNodeKind::CloseTabGate) {
            if (delta < 0 && current_index > 0) {
                close_active_tab_to_source(m_state.nodes[current_index - 1].step);
                return;
            }
            if (delta > 0) {
                // Stepping right off the CloseTabGate simply returns to the first page of this forked tab without
                // advancing forward into any later history entry.
                m_state.current_index = min(m_state.current_tab_start_index, m_state.nodes.size() - 1);
                m_state.last_direction = 1;
                m_state.hit_boundary = false;
                sync_nav_pill_state();
                start_transient_hide_timer();
                present_current_state();
                return;
            }
        }
    }

    start_transient_hide_timer();
    m_active_tab->view().traverse_the_history_by_delta(delta);
}

void BlujayHistoryTrail::show_nav_pill_history_menu(int direction, QWidget& anchor_button)
{
    if (!m_active_tab || !m_active_tab->is_loaded())
        return;

    if (m_nav_pill_menu)
        m_nav_pill_menu->close();

    auto* menu = new QMenu(&m_window);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto menu_bg = m_colors.field_background.isValid() ? m_colors.field_background : m_window.palette().color(QPalette::Base);
    menu_bg.setAlpha(248);
    auto menu_border = with_alpha(m_colors.field_border.isValid() ? m_colors.field_border : m_window.palette().color(QPalette::Mid), 217);
    auto item_hover = m_colors.selection.isValid() ? m_colors.selection : m_window.palette().color(QPalette::Highlight);
    auto item_hover_text = m_colors.selection_text.isValid() ? m_colors.selection_text : m_window.palette().color(QPalette::HighlightedText);
    auto text_color = m_colors.text.isValid() ? m_colors.text : m_window.palette().color(QPalette::Text);
    auto muted_color = m_colors.muted_text.isValid() ? m_colors.muted_text : with_alpha(text_color, 160);

    menu->setStyleSheet(QStringLiteral(R"(
        QMenu {
            background: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 10px;
            padding: 5px;
            font-size: 13px;
        }
        QMenu::item {
            padding: 6px 14px;
            border-radius: 6px;
        }
        QMenu::item:selected {
            background: %4;
            color: %5;
        }
        QMenu::item:disabled {
            color: %6;
        }
    )")
            .arg(blujay_qss_color(menu_bg), blujay_qss_color(text_color), blujay_qss_color(menu_border),
                blujay_qss_color(item_hover), blujay_qss_color(item_hover_text), blujay_qss_color(muted_color)));

    populate_session_history_traversal_menu(*menu, m_active_tab->view(), direction);
    if (menu->actions().isEmpty()) {
        delete menu;
        return;
    }

    m_nav_pill_menu = menu;
    m_transient_hide_timer.stop();

    connect(menu, &QMenu::triggered, this, [this](QAction* action) {
        if (!action || !m_active_tab || !m_active_tab->is_loaded())
            return;
        bool ok = false;
        int step = action->data().toInt(&ok);
        if (!ok)
            return;
        auto tab = m_active_tab;
        hide();
        tab->view().traverse_the_history_to_step(step);
    });
    connect(menu, &QMenu::aboutToHide, this, [this] {
        if (!m_nav_pill_active || m_active_modifier != Qt::NoModifier)
            return;
        if (m_nav_pill)
            m_nav_pill->sync_initial_hover();
        start_transient_hide_timer();
    });

    menu->popup(anchor_button.mapToGlobal(QPoint(0, anchor_button.height() + 4)));
}

void BlujayHistoryTrail::clear_nav_pill()
{
    if (m_nav_pill_menu)
        m_nav_pill_menu->close();
    m_nav_pill_menu = nullptr;

    auto pill_was_visible = m_nav_pill && m_nav_pill->isVisible();
    if (m_nav_pill)
        m_nav_pill->hide();

    if (pill_was_visible && m_active_tab && m_active_tab->is_loaded() && m_nav_pill)
        m_active_tab->view().remove_floating_surface(*m_nav_pill);

    m_nav_pill_active = false;
    m_nav_pill_back_rect = {};
    m_nav_pill_forward_rect = {};
}

bool BlujayHistoryTrail::is_nav_pill_widget(QWidget const* widget) const
{
    return widget && m_nav_pill && (widget == m_nav_pill || m_nav_pill->isAncestorOf(widget));
}

void BlujayHistoryTrail::hide()
{
    m_transient_hide_timer.stop();
    m_pending_step.clear();
    m_last_dispatched_step.clear();
    auto tab_to_restore = m_active_tab;
    auto was_visible = m_visible || m_nav_pill_active;
    m_visible = false;
    m_active_modifier = Qt::NoModifier;
    clear_nav_pill();
    clear_surface();
    m_active_tab = nullptr;
    m_state = {};

    if (was_visible && tab_to_restore && tab_to_restore->is_loaded())
        tab_to_restore->update_hover_label();
}

bool BlujayHistoryTrail::eventFilter(QObject* object, QEvent* event)
{
    if (object == &m_window) {
        if (event->type() == QEvent::Resize) {
            if (m_nav_pill_active)
                update_nav_pill_geometry();
            if (m_visible)
                present_current_state();
        }
        if (event->type() == QEvent::WindowDeactivate) {
            m_held_modifiers = Qt::NoModifier;
            if (is_visible() && !(m_nav_pill_menu && m_nav_pill_menu->isVisible()))
                hide();
        }
        return false;
    }

    auto type = event->type();
    if (type != QEvent::KeyPress && type != QEvent::KeyRelease && type != QEvent::ShortcutOverride
        && type != QEvent::MouseButtonPress && type != QEvent::Wheel)
        return false;

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != &m_window)
        return false;

    if (type == QEvent::Wheel) {
        if (is_nav_pill_visible() && !is_nav_pill_widget(widget) && !(m_nav_pill_menu && m_nav_pill_menu->isVisible()))
            hide();
        return false;
    }

    if (type == QEvent::MouseButtonPress) {
        auto const& mouse_event = static_cast<QMouseEvent const&>(*event);
        if (mouse_event.button() == Qt::BackButton || mouse_event.button() == Qt::ForwardButton)
            return false;
        if (is_nav_pill_widget(widget)) {
            if (widget != m_nav_pill || m_nav_pill->is_point_inside_card(mouse_event.position().toPoint()))
                return false;
        }
        if (is_visible())
            hide();
        return false;
    }

    auto const& key_event = static_cast<QKeyEvent const&>(*event);
    if (type == QEvent::KeyPress || type == QEvent::ShortcutOverride) {
        if (key_event.key() == Qt::Key_Control)
            m_held_modifiers |= Qt::ControlModifier;
        else if (key_event.key() == Qt::Key_Alt)
            m_held_modifiers |= Qt::AltModifier;

        m_held_modifiers |= key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier);

        if (m_visible && m_active_modifier != Qt::NoModifier && (key_event.key() == Qt::Key_Left || key_event.key() == Qt::Key_Right)) {
            auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
            if (modifiers == m_active_modifier) {
                if (type == QEvent::KeyPress)
                    step_while_visible(key_event.key() == Qt::Key_Left ? -1 : 1);
                event->accept();
                return true;
            }
        }

        if (type == QEvent::KeyPress && is_visible() && !(m_nav_pill_menu && m_nav_pill_menu->isVisible()) && key_event.key() == Qt::Key_Escape) {
            hide();
            return true;
        }

        if (type == QEvent::KeyPress && is_visible() && m_active_modifier == Qt::NoModifier && !(m_nav_pill_menu && m_nav_pill_menu->isVisible())) {
            bool is_modifier_key = key_event.key() == Qt::Key_Control
                || key_event.key() == Qt::Key_Alt
                || key_event.key() == Qt::Key_Shift
                || key_event.key() == Qt::Key_Meta;
            bool is_history_key_combo = (key_event.key() == Qt::Key_Left || key_event.key() == Qt::Key_Right)
                && (key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != 0;
            if (!is_modifier_key && !is_history_key_combo)
                hide();
        }
        return false;
    }

    if (type == QEvent::KeyRelease) {
        auto finish_modifier_session = [&] {
            if (m_state.nodes.is_empty()) {
                commit_pending_navigation();
                hide();
                return;
            }
            auto current_index = min(m_state.current_index, m_state.nodes.size() - 1);
            auto const& current_node = m_state.nodes[current_index];
            if (current_node.kind == BlujayHistoryTrailNodeKind::SourceTab) {
                close_active_tab_to_source(current_node.step);
                return;
            }
            if (current_node.kind == BlujayHistoryTrailNodeKind::CloseTabGate) {
                hide();
                return;
            }
            commit_pending_navigation();
            hide();
        };

        if (key_event.key() == Qt::Key_Control) {
            m_held_modifiers &= ~Qt::ControlModifier;
            if (m_visible && m_active_modifier == Qt::ControlModifier)
                finish_modifier_session();
        } else if (key_event.key() == Qt::Key_Alt) {
            m_held_modifiers &= ~Qt::AltModifier;
            if (m_visible && m_active_modifier == Qt::AltModifier)
                finish_modifier_session();
        }
        return false;
    }

    return false;
}

}
