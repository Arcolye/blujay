/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/LexicalPath.h>
#include <AK/TemporaryChange.h>
#include <AK/TypeCasts.h>
#include <LibURL/Parser.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/AutocompleteService.h>
#include <LibWebView/URL.h>
#include <LibWebView/Utilities.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace Ladybird {

static constexpr int ROW_KIND_ROLE = Qt::UserRole;
static constexpr int ROW_URL_ROLE = Qt::UserRole + 1;
static constexpr int ROW_TAB_INDEX_ROLE = Qt::UserRole + 2;
static constexpr int ROW_DEPTH_ROLE = Qt::UserRole + 3;
static constexpr int ROW_IS_HEADER_ROLE = Qt::UserRole + 4;
static constexpr int ROW_HEADER_COUNT_ROLE = Qt::UserRole + 5;
static constexpr int ROW_TITLE_ROLE = Qt::UserRole + 6;
static constexpr int ROW_PARENT_PREFIX_ROLE = Qt::UserRole + 7;
static constexpr int ROW_NUMBER_ROLE = Qt::UserRole + 8;
static constexpr int ROW_IS_CURRENT_ROLE = Qt::UserRole + 9;
static constexpr int ROW_IS_PINNED_ROLE = Qt::UserRole + 10;
static constexpr int ROW_AUDIO_ROLE = Qt::UserRole + 11;
static constexpr int ROW_IS_EMPTY_STATE_ROLE = Qt::UserRole + 12;

static constexpr int AUDIO_STATE_NONE = 0;
static constexpr int AUDIO_STATE_PLAYING = 1;
static constexpr int AUDIO_STATE_MUTED = 2;

static constexpr int TREE_INDENT_PX = 22;
static constexpr int MAX_VISUAL_TREE_DEPTH = 4;
static constexpr int LEFT_NUMBER_GUTTER_PX = 34;
static constexpr int OVERLAY_CONTENT_MAX_WIDTH = 1120;
static constexpr size_t MAX_CLOSED_TAB_PARENTS = 32;

#if defined(AK_OS_MACOS)
// Layered over NSVisualEffectView's HUDWindow frosted glass tint (~40-48%) so the blurred page reads clearly through
// Blujay's own theme color with ~81-83% combined tint opacity.
static constexpr qreal MACOS_OVERLAY_TINT_OPACITY = 0.68;
#else
// Cap live backdrop refreshes at 20 Hz while the page animates; static pages do zero refreshes after opening.
static constexpr int BACKDROP_REFRESH_INTERVAL_MS = 50;
static constexpr int BACKDROP_DOWNSCALE_DIVISOR = 4;
static constexpr int BACKDROP_MIN_DIMENSION = 32;
static constexpr int BACKDROP_MAX_DIMENSION = 480;
static constexpr qreal BACKDROP_LOGICAL_BLUR_SIGMA = 10.0;
static constexpr qreal OVERLAY_TINT_OPACITY = 0.9;
#endif

static QColor with_alpha(QColor color, qreal alpha)
{
    color.setAlphaF(alpha);
    return color;
}

struct KeycapHint {
    QString key;
    QString label;
};

// Draws miniature rounded keyboard keycap chips beside short action labels in the overlay footer.
class KeycapHintBar final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;
    explicit KeycapHintBar(QWidget* parent = nullptr)
        : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(26);
    }

    void set_hints(Vector<KeycapHint> hints)
    {
        m_hints = AK::move(hints);
        update();
    }

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
        update();
    }

protected:
    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        QFont key_font = font();
        key_font.setPixelSize(11);
        key_font.setWeight(QFont::DemiBold);
        QFontMetrics key_metrics(key_font);

        QFont label_font = font();
        label_font.setPixelSize(12);
        label_font.setWeight(QFont::Normal);
        QFontMetrics label_metrics(label_font);

        auto key_bg = with_alpha(m_colors.text, m_colors.is_dark ? 0.08 : 0.06);
        auto key_border = with_alpha(m_colors.text, m_colors.is_dark ? 0.18 : 0.16);
        auto key_text = with_alpha(m_colors.text, 0.88);
        auto label_text = m_colors.muted_text;

        int x = 0;
        int const cy = height() / 2;
        constexpr int key_height = 20;

        for (auto const& hint : m_hints) {
            int key_width = max(22, key_metrics.horizontalAdvance(hint.key) + 12);
            int label_width = label_metrics.horizontalAdvance(hint.label);
            int item_width = key_width + 6 + label_width;
            if (x > 0 && x + item_width > width())
                break;

            QRectF cap_rect(x + 0.5, cy - key_height / 2.0 + 0.5, key_width - 1.0, key_height - 1.0);
            painter.setPen(QPen(key_border, 1.0));
            painter.setBrush(key_bg);
            painter.drawRoundedRect(cap_rect, 5.0, 5.0);

            painter.setFont(key_font);
            painter.setPen(key_text);
            painter.drawText(cap_rect, Qt::AlignCenter, hint.key);

            painter.setFont(label_font);
            painter.setPen(label_text);
            painter.drawText(QRect(x + key_width + 6, 0, label_width + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, hint.label);

            x += item_width + 16;
        }
    }

private:
    Vector<KeycapHint> m_hints;
    BlujayOverlayColors m_colors;
};

static void draw_fallback_row_icon(QPainter& painter, QRectF const& icon_rect, int row_kind, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    auto c = icon_rect.center();

    // RowKind values match BlujayOverlay::RowKind (0=Go, 1=OpenTab, 2=Bookmark, 3=History).
    if (row_kind == 0) {
        // Right arrow for "Go to..."
        QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawLine(QPointF(c.x() - 5.0, c.y()), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() - 4.0), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() + 4.0), QPointF(c.x() + 4.5, c.y()));
    } else if (row_kind == 2) {
        // Crisp 5-point star for bookmarks.
        QPainterPath star;
        constexpr double outer_r = 6.2;
        constexpr double inner_r = 2.7;
        for (int i = 0; i < 10; ++i) {
            double angle = -M_PI / 2.0 + i * (M_PI / 5.0);
            double r = (i % 2 == 0) ? outer_r : inner_r;
            QPointF pt(c.x() + std::cos(angle) * r, c.y() + std::sin(angle) * r);
            if (i == 0)
                star.moveTo(pt);
            else
                star.lineTo(pt);
        }
        star.closeSubpath();
        painter.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(with_alpha(color, 0.20));
        painter.drawPath(star);
    } else if (row_kind == 3) {
        // Minimal clock for history items.
        QPen pen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.8, 5.8);
        painter.drawLine(c, QPointF(c.x(), c.y() - 3.3));
        painter.drawLine(c, QPointF(c.x() + 2.6, c.y() + 1.4));
    } else {
        // Minimal globe for tabs without a favicon.
        QPen pen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.8, 5.8);
        painter.drawEllipse(c, 2.7, 5.8);
        painter.drawLine(QPointF(c.x() - 5.5, c.y()), QPointF(c.x() + 5.5, c.y()));
    }

    painter.restore();
}

// Custom-paints section headers, nested tab tree connectors, favicon badges, title + host typography, status pills,
// and right-aligned 1-9 shortcut keycaps.
class OverlayRowDelegate final : public QStyledItemDelegate {
public:
    AK_ALLOC_WITH_KMALLOC;
    using QStyledItemDelegate::QStyledItemDelegate;

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
    }

    virtual QSize sizeHint(QStyleOptionViewItem const&, QModelIndex const& index) const override
    {
        if (index.data(ROW_IS_HEADER_ROLE).toBool())
            return { 0, index.row() == 0 ? 30 : 38 };
        if (index.data(ROW_IS_EMPTY_STATE_ROLE).toBool())
            return { 0, 72 };
        return { 0, 44 };
    }

    virtual void paint(QPainter* painter, QStyleOptionViewItem const& option, QModelIndex const& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);

        if (index.data(ROW_IS_HEADER_ROLE).toBool()) {
            paint_header(*painter, option, index);
            painter->restore();
            return;
        }
        if (index.data(ROW_IS_EMPTY_STATE_ROLE).toBool()) {
            paint_empty_state(*painter, option, index);
            painter->restore();
            return;
        }

        paint_item(*painter, option, index);
        painter->restore();
    }

private:
    void paint_header(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
    {
        auto title = index.data(Qt::DisplayRole).toString().toUpper();
        auto count = index.data(ROW_HEADER_COUNT_ROLE).toInt();

        QFont header_font = option.font;
        header_font.setPixelSize(11);
        header_font.setWeight(QFont::Bold);
        header_font.setLetterSpacing(QFont::AbsoluteSpacing, 1.1);
        QFontMetrics metrics(header_font);

        int top_pad = index.row() == 0 ? 4 : 12;
        QRect band = option.rect.adjusted(LEFT_NUMBER_GUTTER_PX + 6, top_pad, -10, -2);
        int text_w = metrics.horizontalAdvance(title);

        painter.setFont(header_font);
        painter.setPen(m_colors.muted_text);
        painter.drawText(QRect(band.left(), band.top(), text_w + 4, band.height()), Qt::AlignVCenter | Qt::AlignLeft, title);

        int rule_left = band.left() + text_w + 10;
        if (count > 0) {
            auto count_text = QString::number(count);
            QFont count_font = option.font;
            count_font.setPixelSize(10);
            count_font.setWeight(QFont::DemiBold);
            QFontMetrics count_metrics(count_font);
            int pill_w = max(20, count_metrics.horizontalAdvance(count_text) + 10);
            int pill_h = 16;
            QRectF pill_rect(rule_left, band.center().y() - pill_h / 2.0, pill_w, pill_h);

            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(m_colors.text, m_colors.is_dark ? 0.08 : 0.07));
            painter.drawRoundedRect(pill_rect, pill_h / 2.0, pill_h / 2.0);
            painter.setFont(count_font);
            painter.setPen(m_colors.muted_text);
            painter.drawText(pill_rect, Qt::AlignCenter, count_text);
            rule_left = static_cast<int>(pill_rect.right()) + 10;
        }

        if (rule_left < band.right()) {
            painter.setPen(QPen(with_alpha(m_colors.guide, 0.24), 1.0));
            qreal cy = band.center().y() + 0.5;
            painter.drawLine(QPointF(rule_left, cy), QPointF(band.right(), cy));
        }
    }

    void paint_empty_state(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
    {
        QFont font = option.font;
        font.setPixelSize(14);
        painter.setFont(font);
        painter.setPen(m_colors.muted_text);
        painter.drawText(option.rect, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
    }

    void paint_item(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
    {
        auto depth = index.data(ROW_DEPTH_ROLE).toInt();
        auto visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
        auto indent = visual_depth * TREE_INDENT_PX;

        bool const is_selected = (option.state & QStyle::State_Selected) != 0;
        bool const is_hovered = (option.state & QStyle::State_MouseOver) != 0;
        bool const is_current = index.data(ROW_IS_CURRENT_ROLE).toBool();
        bool const is_pinned = index.data(ROW_IS_PINNED_ROLE).toBool();
        int const audio_state = index.data(ROW_AUDIO_ROLE).toInt();
        int const shortcut_number = index.data(ROW_NUMBER_ROLE).toInt();
        int const row_kind = index.data(ROW_KIND_ROLE).toInt();

        int const row_left = option.rect.left() + LEFT_NUMBER_GUTTER_PX;

        // 1-9 shortcut keycap sits in the dedicated left gutter so numbered and unnumbered tabs share one vertical edge.
        if (shortcut_number >= 1 && shortcut_number <= 9) {
            constexpr qreal cap_size = 22.0;
            QRectF cap_rect(option.rect.left() + 4.0, option.rect.center().y() - cap_size / 2.0 + 0.5, cap_size, cap_size);
            auto cap_bg = is_selected
                ? with_alpha(m_colors.accent, 0.22)
                : with_alpha(m_colors.text, m_colors.is_dark ? 0.07 : 0.05);
            auto cap_border = is_selected
                ? with_alpha(m_colors.accent, 0.65)
                : with_alpha(m_colors.text, 0.16);
            auto cap_fg = is_selected ? m_colors.accent : m_colors.muted_text;

            QFont cap_font = option.font;
            cap_font.setPixelSize(11);
            cap_font.setWeight(QFont::DemiBold);
            painter.setPen(QPen(cap_border, 1.0));
            painter.setBrush(cap_bg);
            painter.drawRoundedRect(cap_rect, 6.0, 6.0);
            painter.setFont(cap_font);
            painter.setPen(cap_fg);
            painter.drawText(cap_rect, Qt::AlignCenter, QString::number(shortcut_number));
        }

        // Crisp straight vertical guide lines for nested child tabs (single pass, no overlap).
        if (visual_depth > 0) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.setPen(QPen(with_alpha(m_colors.guide, 0.45), 1));
            for (int level = 1; level <= visual_depth; ++level) {
                int x = row_left + (level - 1) * TREE_INDENT_PX + TREE_INDENT_PX / 2;
                painter.drawLine(x, option.rect.top(), x, option.rect.bottom());
            }
            painter.restore();
        }

        QRectF pill(row_left + indent, option.rect.top() + 2.0, option.rect.right() - (row_left + indent) - 4.0, option.rect.height() - 4.0);
        constexpr qreal pill_radius = 10.0;

        if (is_selected) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_colors.selection);
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        } else if (is_hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(m_colors.hover, m_colors.is_dark ? 0.72 : 0.85));
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        } else if (is_current) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(m_colors.accent, m_colors.is_dark ? 0.11 : 0.09));
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        }

        // Crisp vertical accent bar flush inside the left edge for the currently active page under the overlay.
        if (is_current) {
            QRectF bar(pill.left() + 4.0, pill.center().y() - 9.0, 3.0, 18.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(is_selected ? m_colors.selection_text : m_colors.accent);
            painter.drawRoundedRect(bar, 1.5, 1.5);
        }

        auto primary_color = is_selected ? m_colors.selection_text : m_colors.text;
        auto secondary_color = is_selected ? with_alpha(m_colors.selection_text, 0.74) : m_colors.muted_text;

        // Icon badge container (keeps every row aligned even when bookmarks/tabs have no favicon).
        constexpr qreal badge_size = 26.0;
        QRectF badge_rect(pill.left() + 12.0, pill.center().y() - badge_size / 2.0, badge_size, badge_size);
        auto badge_bg = is_selected
            ? with_alpha(m_colors.selection_text, 0.16)
            : with_alpha(m_colors.text, m_colors.is_dark ? 0.07 : 0.05);
        painter.setPen(Qt::NoPen);
        painter.setBrush(badge_bg);
        painter.drawRoundedRect(badge_rect, 7.0, 7.0);

        auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull()) {
            QRect icon_target(qRound(badge_rect.center().x() - 8), qRound(badge_rect.center().y() - 8), 16, 16);
            icon.paint(&painter, icon_target, Qt::AlignCenter, is_selected ? QIcon::Selected : QIcon::Normal);
        } else {
            auto glyph_color = is_selected ? m_colors.selection_text : (row_kind == 0 ? m_colors.accent : m_colors.muted_text);
            draw_fallback_row_icon(painter, badge_rect, row_kind, glyph_color);
        }

        // Right-aligned accessories (laid out right-to-left so text elides cleanly before touching them).
        qreal right_edge = pill.right() - 10.0;

        auto draw_pill = [&](QString const& text, QColor const& bg, QColor const& fg, QColor const& border = Qt::transparent, qreal min_w = 0.0, qreal radius = 6.0) {
            QFont pill_font = option.font;
            pill_font.setPixelSize(11);
            pill_font.setWeight(QFont::DemiBold);
            QFontMetrics fm(pill_font);
            qreal w = max(min_w, static_cast<qreal>(fm.horizontalAdvance(text) + 14));
            qreal h = 21.0;
            QRectF r(right_edge - w, pill.center().y() - h / 2.0, w, h);

            if (border.alpha() > 0)
                painter.setPen(QPen(border, 1.0));
            else
                painter.setPen(Qt::NoPen);
            painter.setBrush(bg);
            painter.drawRoundedRect(r, radius, radius);

            painter.setFont(pill_font);
            painter.setPen(fg);
            painter.drawText(r, Qt::AlignCenter, text);
            right_edge = r.left() - 6.0;
        };

        // ↵ keycap for the "Go to ..." row.
        if (row_kind == 0) {
            auto cap_bg = is_selected ? with_alpha(m_colors.selection_text, 0.16) : with_alpha(m_colors.accent, 0.14);
            auto cap_border = is_selected ? with_alpha(m_colors.selection_text, 0.34) : with_alpha(m_colors.accent, 0.35);
            draw_pill(QStringLiteral("↵"), cap_bg, is_selected ? m_colors.selection_text : m_colors.accent, cap_border, 24.0, 6.0);
        }

        // Audio status pill.
        if (audio_state == AUDIO_STATE_PLAYING) {
            auto bg = is_selected ? with_alpha(m_colors.selection_text, 0.18) : with_alpha(m_colors.accent, 0.18);
            auto fg = is_selected ? m_colors.selection_text : m_colors.accent;
            draw_pill(QStringLiteral("♪ Playing"), bg, fg, Qt::transparent, 0.0, 10.5);
        } else if (audio_state == AUDIO_STATE_MUTED) {
            auto bg = is_selected ? with_alpha(m_colors.selection_text, 0.14) : with_alpha(m_colors.text, 0.08);
            draw_pill(QStringLiteral("Muted"), bg, secondary_color, Qt::transparent, 0.0, 10.5);
        }

        // Pinned pill.
        if (is_pinned) {
            auto bg = is_selected ? with_alpha(m_colors.selection_text, 0.16) : with_alpha(m_colors.text, 0.08);
            draw_pill(QStringLiteral("★ Pinned"), bg, secondary_color, Qt::transparent, 0.0, 10.5);
        }

        // Deep tree depth badge when nested deeper than MAX_VISUAL_TREE_DEPTH.
        if (depth > MAX_VISUAL_TREE_DEPTH) {
            auto bg = is_selected ? with_alpha(m_colors.selection_text, 0.16) : with_alpha(m_colors.text, 0.08);
            draw_pill(QStringLiteral("↳%1").arg(depth), bg, secondary_color, Qt::transparent, 0.0, 6.0);
        }

        // Title filling the remaining space cleanly.
        qreal text_left = badge_rect.right() + 12.0;
        qreal available_w = right_edge - text_left - 4.0;
        if (available_w <= 12.0)
            return;

        auto parent_prefix = index.data(ROW_PARENT_PREFIX_ROLE).toString();
        auto title = index.data(ROW_TITLE_ROLE).toString();
        if (title.isEmpty())
            title = index.data(Qt::DisplayRole).toString();

        QFont prefix_font = option.font;
        prefix_font.setPixelSize(13);
        prefix_font.setWeight(QFont::Normal);
        QFontMetrics prefix_metrics(prefix_font);

        if (!parent_prefix.isEmpty() && available_w > 120.0) {
            auto elided_prefix = prefix_metrics.elidedText(parent_prefix, Qt::ElideRight, qRound(available_w * 0.30));
            int pw = prefix_metrics.horizontalAdvance(elided_prefix);
            painter.setFont(prefix_font);
            painter.setPen(secondary_color);
            painter.drawText(QRectF(text_left, pill.top(), pw + 2.0, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, elided_prefix);
            text_left += pw;
            available_w -= pw;
        }

        QFont title_font = option.font;
        title_font.setPixelSize(14);
        title_font.setWeight((is_selected || is_current) ? QFont::DemiBold : QFont::Medium);
        QFontMetrics title_metrics(title_font);

        auto elided_title = title_metrics.elidedText(title, Qt::ElideRight, qRound(available_w));
        painter.setFont(title_font);
        painter.setPen(primary_color);
        painter.drawText(QRectF(text_left, pill.top(), available_w, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, elided_title);
    }

    BlujayOverlayColors m_colors;
};

static ByteString tab_tree_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayTabTree.json"sv).string();
}

#if !defined(AK_OS_MACOS)
// xkb names keys by their evdev code plus 8, so KEY_F18 (188) is 196, whatever the layout makes of it.
static constexpr quint32 XKB_KEYCODE_F18 = 196;
// xkb's keysym for left Ctrl, which is also what a key mapped to left Ctrl sends, such as Caps Lock with ctrl:nocaps.
static constexpr quint32 XKB_KEY_CONTROL_L = 0xffe3;
// xkb names keys by their evdev code plus 8, so KEY_LEFTCTRL (29) is 37.
static constexpr quint32 XKB_KEYCODE_LEFT_CONTROL = 37;

static bool is_left_control(QKeyEvent const& event)
{
    if (event.key() != Qt::Key_Control)
        return false;
    if (event.nativeVirtualKey() != 0)
        return event.nativeVirtualKey() == XKB_KEY_CONTROL_L;
    return event.nativeScanCode() == XKB_KEYCODE_LEFT_CONTROL;
}

// Holding Ctrl longer than this and letting go is not a tap, as when you hold it for a chord and change your mind.
static constexpr u64 CTRL_TAP_MAX_HOLD_MS = 300;

// NB: A key remapper sends a real Ctrl press and release before the key it sends for a tap: keyd does for
//     overload(control, f18), and for overload(control, esc) on Caps Lock. Waiting this long for such a key keeps a tap
//     from counting twice, or the overlay from flashing open before an Escape. Remapped keys follow within a
//     millisecond, and a person can't press another key this soon after letting go of Ctrl.
static constexpr int CTRL_TAP_SETTLE_MS = 30;
#endif

bool BlujayOverlay::is_toggle_key(QKeyEvent const& event)
{
#if defined(AK_OS_MACOS)
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9;
#else
    return event.key() == Qt::Key_F18 || event.key() == Qt::Key_Launch9 || event.nativeScanCode() == XKB_KEYCODE_F18;
#endif
}

// A tab showing nothing yet, such as a new one, which the overlay offers to fill.
static bool is_blank(URL::URL const& url)
{
    auto serialized = url.serialize();
    return serialized == "about:blank"sv || serialized == "about:newtab"sv;
}

static QToolButton* make_button(QWidget* parent, QString const& text, QString const& tool_tip)
{
    auto* button = new QToolButton(parent);
    button->setText(text);
    button->setToolTip(tool_tip);
    button->setFocusPolicy(Qt::NoFocus);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

BlujayOverlay::BlujayOverlay(BrowserWindow& window)
    : QWidget(&window)
    , WebView::SettingsObserver(Application::settings())
    , m_window(window)
{
    setObjectName("BlujayOverlay");
    setAttribute(Qt::WA_StyledBackground, false);
#if defined(AK_OS_MACOS)
    // NB: The page view is a native NSView on macOS, so the overlay must also be native to stack above it.
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
#else
    // NB: On Linux the overlay paints the blurred backdrop itself, so Qt can skip repainting the page underneath.
    setAttribute(Qt::WA_OpaquePaintEvent);
#endif
    // NB: The overlay itself has the focus while single keys run commands, so that no key types into the address field.
    //     TabFocus lets it take focus programmatically without clicks on the list or background stealing focus from the
    //     address field while editing.
    setFocusPolicy(Qt::TabFocus);
    hide();

    // Full-bleed header and footer bands snug to the top and bottom edges, with centered content inside each band.
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto make_centered_band = [](QWidget* band, int left_right_margin, int top_margin, int bottom_margin) -> QWidget* {
        auto* band_layout = new QHBoxLayout(band);
        band_layout->setContentsMargins(left_right_margin, top_margin, left_right_margin, bottom_margin);
        band_layout->setSpacing(0);
        auto* inner = new QWidget(band);
        inner->setMaximumWidth(OVERLAY_CONTENT_MAX_WIDTH);
        inner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        band_layout->addStretch(1);
        band_layout->addWidget(inner, 100);
        band_layout->addStretch(1);
        return inner;
    };

    // Top command band: full width, snug to the top of the window.
    m_top_band = new QWidget(this);
    m_top_band->setObjectName("BlujayTopBand");
    m_top_band->setAttribute(Qt::WA_StyledBackground, true);
#if defined(AK_OS_MACOS)
    auto* top_inner = make_centered_band(m_top_band, 28, 38, 14);
#else
    auto* top_inner = make_centered_band(m_top_band, 28, 14, 14);
#endif
    auto* top_row = new QHBoxLayout(top_inner);
    top_row->setContentsMargins(0, 0, 0, 0);
    top_row->setSpacing(8);
#if defined(AK_OS_MACOS)
    m_back_button = make_button(top_inner, QStringLiteral("←"), tr("Back (⌘←)"));
    m_forward_button = make_button(top_inner, QStringLiteral("→"), tr("Forward (⌘→)"));
    m_reload_button = make_button(top_inner, QStringLiteral("↻"), tr("Reload (⌘R)"));
#else
    m_back_button = make_button(top_inner, QStringLiteral("←"), tr("Back (Ctrl+Left)"));
    m_forward_button = make_button(top_inner, QStringLiteral("→"), tr("Forward (Ctrl+Right)"));
    m_reload_button = make_button(top_inner, QStringLiteral("↻"), tr("Reload (F5)"));
#endif
    for (auto* button : { m_back_button, m_forward_button, m_reload_button }) {
        button->setObjectName("BlujayNavButton");
        button->setFixedSize(36, 36);
        top_row->addWidget(button);
    }

    m_location = new NativeTextEditingLineEdit(top_inner);
    m_location->setObjectName("BlujayLocation");
#if defined(AK_OS_MACOS)
    m_location->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
    m_location->setPlaceholderText(tr("Search or enter address"));
    m_location->setClearButtonEnabled(false);
    m_location->installEventFilter(this);
    top_row->addWidget(m_location, 1);

    layout->addWidget(m_top_band);

    m_top_divider = new QWidget(this);
    m_top_divider->setFixedHeight(1);
    layout->addWidget(m_top_divider);

    // Center list band: unframed over the blurred backdrop, aligned to the same centered width.
    auto* list_band = new QWidget(this);
    auto* list_inner = make_centered_band(list_band, 24, 12, 12);
    list_inner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* list_layout = new QVBoxLayout(list_inner);
    list_layout->setContentsMargins(0, 0, 0, 0);
    list_layout->setSpacing(0);

    m_rows = new QListWidget(list_inner);
    m_rows->setObjectName("BlujayRows");
    m_rows->setFocusPolicy(Qt::NoFocus);
    m_rows->setUniformItemSizes(false);
    m_rows->setMouseTracking(true);
    m_rows->viewport()->setAttribute(Qt::WA_Hover, true);
    m_rows->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rows->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_rows->setTextElideMode(Qt::ElideRight);
    m_rows->setIconSize({ 16, 16 });
    m_row_delegate = new OverlayRowDelegate(m_rows);
    m_rows->setItemDelegate(m_row_delegate);
    list_layout->addWidget(m_rows, 1);
    layout->addWidget(list_band, 1);

    m_bottom_divider = new QWidget(this);
    m_bottom_divider->setFixedHeight(1);
    layout->addWidget(m_bottom_divider);

    // Bottom keycap footer band: full width, snug to the bottom of the window.
    m_bottom_band = new QWidget(this);
    m_bottom_band->setObjectName("BlujayBottomBand");
    m_bottom_band->setAttribute(Qt::WA_StyledBackground, true);
    auto* bottom_inner = make_centered_band(m_bottom_band, 28, 10, 10);
    auto* bottom_row = new QHBoxLayout(bottom_inner);
    bottom_row->setContentsMargins(0, 0, 0, 0);
    bottom_row->setSpacing(6);
    m_hint = new KeycapHintBar(bottom_inner);
    bottom_row->addWidget(m_hint, 1);
    auto* history_button = make_button(bottom_inner, tr("History"), tr("about:history"));
    auto* bookmarks_button = make_button(bottom_inner, tr("Bookmarks"), tr("about:bookmarks"));
    auto* settings_button = make_button(bottom_inner, tr("Settings"), tr("about:settings"));
    for (auto* button : { history_button, bookmarks_button, settings_button }) {
        button->setObjectName("BlujayFooterButton");
        bottom_row->addWidget(button);
    }
    layout->addWidget(m_bottom_band);

    connect(m_back_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().traverse_the_history_by_delta(-1);
        close();
    });
    connect(m_forward_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().traverse_the_history_by_delta(1);
        close();
    });
    connect(m_reload_button, &QToolButton::clicked, this, [this] {
        if (auto* tab = m_window.current_tab())
            tab->view().reload();
        close();
    });
    connect(history_button, &QToolButton::clicked, this, [this] { open_page("about:history"sv); });
    connect(bookmarks_button, &QToolButton::clicked, this, [this] { open_page("about:bookmarks"sv); });
    connect(settings_button, &QToolButton::clicked, this, [this] { open_page("about:settings"sv); });

    connect(m_location, &QLineEdit::textEdited, this, [this] {
        rebuild_rows();
        query_history();
    });
    m_history_client_id = Application::the().autocomplete_service().register_client([this](auto query_id, auto suggestions) {
        did_receive_history(query_id, AK::move(suggestions));
    });
    connect(m_rows, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        m_rows->setCurrentItem(item);
        activate_selected_row(QApplication::keyboardModifiers() & Qt::ControlModifier);
    });

    note_tab_activated(m_window.current_tab());
    // NB: This runs after the window's own handler, which gives the page the focus.
    connect(&m_window.tab_widget(), &TabWidget::current_tab_changed, this, [this](int index) {
        note_tab_activated(m_window.tab_at(index));
        refresh_after_tab_change();
    });

    m_toast_label = new QLabel(&m_window);
    m_toast_label->setObjectName("BlujayToast");
    m_toast_label->setAttribute(Qt::WA_TransparentForMouseEvents);
#if defined(AK_OS_MACOS)
    m_toast_label->setAttribute(Qt::WA_DontCreateNativeAncestors);
    m_toast_label->setAttribute(Qt::WA_NativeWindow);
#endif
    m_toast_label->hide();
    m_toast_timer = new QTimer(this);
    m_toast_timer->setSingleShot(true);
    m_toast_timer->setInterval(1500);
    connect(m_toast_timer, &QTimer::timeout, this, [this] { hide_toast(); });

    apply_theme();
#if defined(AK_OS_LINUX)
    connect(&BlujayOmarchyThemeWatcher::the(), &BlujayOmarchyThemeWatcher::changed, this, [this] { apply_theme(); });
#endif

#if !defined(AK_OS_MACOS)
    m_backdrop_refresh_timer = new QTimer(this);
    m_backdrop_refresh_timer->setSingleShot(true);
    connect(m_backdrop_refresh_timer, &QTimer::timeout, this, [this] {
        if (!isVisible() || !m_backdrop_frame_dirty)
            return;
        m_backdrop_frame_dirty = false;
        refresh_blurred_backdrop();
        update();
    });

    m_ctrl_tap_timer = new QTimer(this);
    m_ctrl_tap_timer->setSingleShot(true);
    m_ctrl_tap_timer->setInterval(CTRL_TAP_SETTLE_MS);
    connect(m_ctrl_tap_timer, &QTimer::timeout, this, [this] { toggle(); });
#endif

    // NB: The filter sees every key before the focused widget or a shortcut does, so the page never gets the toggle key.
    qApp->installEventFilter(this);
    m_window.installEventFilter(this);

    // NB: A window that opens on the new tab page gets the overlay, ready for an address, from Ladybird asking to focus
    //     its address bar (see edit_address()). A restored window's first tab is briefly blank too, before its page
    //     loads, so the overlay doesn't guess from that.
}

BlujayOverlay::~BlujayOverlay()
{
    qApp->removeEventFilter(this);
    Application::the().autocomplete_service().unregister_client(m_history_client_id);
}

void BlujayOverlay::query_history()
{
    auto& service = Application::the().autocomplete_service();
    auto text = m_location->text().trimmed();
    if (m_mode == Mode::Switcher || text.isEmpty()) {
        service.cancel(m_history_client_id);
        return;
    }
    m_pending_history_query = text;
    service.query(m_history_client_id, ++m_history_query_id, ak_string_from_qstring(text), WebView::default_autocomplete_suggestion_limit);
}

static QIcon icon_from_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    QPixmap pixmap;
    if (!pixmap.loadFromData(png->data(), png->size(), "PNG"))
        return {};
    return QIcon { pixmap };
}

void BlujayOverlay::did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion> suggestions)
{
    // NB: Matches for typing that has changed since are dropped; the ones for the newest typing are on their way.
    if (query_id != m_history_query_id)
        return;

    m_history.clear();
    for (auto& suggestion : suggestions) {
        Optional<URL::URL> url;
        if (suggestion.source == WebView::AutocompleteSuggestionSource::History)
            url = URL::Parser::basic_parse(suggestion.text);
        // NB: A learned row holds the address as the user typed it, such as "github.com".
        else if (suggestion.source == WebView::AutocompleteSuggestionSource::Adaptive)
            url = WebView::sanitize_url(suggestion.text);
        if (!url.has_value())
            continue;
        auto address = qstring_from_ak_string(url->serialize());
        if (any_of(m_history, [&](auto const& row) { return row.url == address; }))
            continue;
        auto title = suggestion.title.has_value() ? qstring_from_ak_string(*suggestion.title) : QString {};
        m_history.append({ .title = AK::move(title), .url = AK::move(address), .icon = icon_from_png(suggestion.favicon_png) });
    }
    m_history_query = m_pending_history_query;

    if (isVisible())
        rebuild_rows_keeping_current_item();
}

#if defined(AK_OS_MACOS)
// With no title bar on macOS, dragging empty overlay background moves the window.
void BlujayOverlay::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && m_window.start_window_move()) {
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}
#endif

void BlujayOverlay::blur_backdrop_image(QImage& image, int radius)
{
    if (image.isNull() || radius <= 0 || image.width() <= 0 || image.height() <= 0)
        return;

    if (image.format() != QImage::Format_RGB32 && image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_ARGB32_Premultiplied)
        image = image.convertToFormat(QImage::Format_RGB32);

    int const width = image.width();
    int const height = image.height();
    int const diameter = radius * 2 + 1;
    int const half = diameter / 2;

    QImage scratch(width, height, QImage::Format_RGB32);
    Vector<int> column_sum_r;
    Vector<int> column_sum_g;
    Vector<int> column_sum_b;
    column_sum_r.resize(width);
    column_sum_g.resize(width);
    column_sum_b.resize(width);

    auto run_horizontal = [&](QImage const& src, QImage& dst) {
        for (int y = 0; y < height; ++y) {
            auto const* in = reinterpret_cast<QRgb const*>(src.constScanLine(y));
            auto* out = reinterpret_cast<QRgb*>(dst.scanLine(y));
            auto first = in[0];
            int sum_r = qRed(first) * (radius + 1);
            int sum_g = qGreen(first) * (radius + 1);
            int sum_b = qBlue(first) * (radius + 1);
            for (int k = 1; k <= radius; ++k) {
                auto pixel = in[min(k, width - 1)];
                sum_r += qRed(pixel);
                sum_g += qGreen(pixel);
                sum_b += qBlue(pixel);
            }
            for (int x = 0; x < width; ++x) {
                out[x] = qRgb((sum_r + half) / diameter, (sum_g + half) / diameter, (sum_b + half) / diameter);
                auto entering = in[min(x + radius + 1, width - 1)];
                auto leaving = in[max(x - radius, 0)];
                sum_r += qRed(entering) - qRed(leaving);
                sum_g += qGreen(entering) - qGreen(leaving);
                sum_b += qBlue(entering) - qBlue(leaving);
            }
        }
    };

    auto run_vertical = [&](QImage const& src, QImage& dst) {
        auto const* first_row = reinterpret_cast<QRgb const*>(src.constScanLine(0));
        for (int x = 0; x < width; ++x) {
            column_sum_r[x] = qRed(first_row[x]) * (radius + 1);
            column_sum_g[x] = qGreen(first_row[x]) * (radius + 1);
            column_sum_b[x] = qBlue(first_row[x]) * (radius + 1);
        }
        for (int k = 1; k <= radius; ++k) {
            auto const* row = reinterpret_cast<QRgb const*>(src.constScanLine(min(k, height - 1)));
            for (int x = 0; x < width; ++x) {
                column_sum_r[x] += qRed(row[x]);
                column_sum_g[x] += qGreen(row[x]);
                column_sum_b[x] += qBlue(row[x]);
            }
        }
        for (int y = 0; y < height; ++y) {
            auto* out = reinterpret_cast<QRgb*>(dst.scanLine(y));
            auto const* entering_row = reinterpret_cast<QRgb const*>(src.constScanLine(min(y + radius + 1, height - 1)));
            auto const* leaving_row = reinterpret_cast<QRgb const*>(src.constScanLine(max(y - radius, 0)));
            for (int x = 0; x < width; ++x) {
                out[x] = qRgb((column_sum_r[x] + half) / diameter, (column_sum_g[x] + half) / diameter, (column_sum_b[x] + half) / diameter);
                column_sum_r[x] += qRed(entering_row[x]) - qRed(leaving_row[x]);
                column_sum_g[x] += qGreen(entering_row[x]) - qGreen(leaving_row[x]);
                column_sum_b[x] += qBlue(entering_row[x]) - qBlue(leaving_row[x]);
            }
        }
    };

    // Three clamped box passes approximate a smooth Gaussian blur with no edge darkening.
    for (int pass = 0; pass < 3; ++pass) {
        run_horizontal(image, scratch);
        run_vertical(scratch, image);
    }
}

void BlujayOverlay::attach_to_tab_under_overlay(Tab* tab)
{
    m_tab_under_overlay = tab;
    if (!tab) {
#if !defined(AK_OS_MACOS)
        m_blurred_backdrop = {};
#endif
        return;
    }

#if defined(AK_OS_MACOS)
    tab->view().add_floating_surface(*this);
#else
    tab->view().add_floating_surface(*this, WebContentView::FloatingSurfaceCoverage::OpaqueFullView);
    m_backdrop_frame_connection = connect(&tab->view(), &WebContentView::frame_presented, this, [this] {
        schedule_backdrop_refresh();
    });
    m_backdrop_frame_dirty = false;
    m_backdrop_refresh_timer->stop();
    refresh_blurred_backdrop();
#endif
}

void BlujayOverlay::detach_from_tab_under_overlay()
{
#if !defined(AK_OS_MACOS)
    QObject::disconnect(m_backdrop_frame_connection);
    m_backdrop_frame_connection = {};
    m_backdrop_frame_dirty = false;
    if (m_backdrop_refresh_timer)
        m_backdrop_refresh_timer->stop();
    m_blurred_backdrop = {};
#endif
    if (m_tab_under_overlay)
        m_tab_under_overlay->view().remove_floating_surface(*this);
    m_tab_under_overlay = nullptr;
}

#if !defined(AK_OS_MACOS)
void BlujayOverlay::refresh_blurred_backdrop()
{
    m_last_backdrop_refresh.restart();
    if (!m_tab_under_overlay) {
        m_blurred_backdrop = {};
        return;
    }

    auto logical_size = size().isEmpty() ? m_window.size() : size();
    if (logical_size.width() <= 0 || logical_size.height() <= 0) {
        m_blurred_backdrop = {};
        return;
    }

    QSize max_target {
        clamp(logical_size.width() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
        clamp(logical_size.height() / BACKDROP_DOWNSCALE_DIVISOR, BACKDROP_MIN_DIMENSION, BACKDROP_MAX_DIMENSION),
    };
    auto snapshot = m_tab_under_overlay->view().scaled_visible_snapshot(max_target);
    if (snapshot.isNull()) {
        m_blurred_backdrop = {};
        return;
    }

    auto scaled_sigma = BACKDROP_LOGICAL_BLUR_SIGMA * static_cast<qreal>(snapshot.width()) / static_cast<qreal>(logical_size.width());
    int radius = max(1, static_cast<int>(qRound(scaled_sigma - 0.5)));
    blur_backdrop_image(snapshot, radius);
    m_blurred_backdrop = AK::move(snapshot);
}

void BlujayOverlay::schedule_backdrop_refresh()
{
    if (!isVisible())
        return;
    m_backdrop_frame_dirty = true;
    if (m_backdrop_refresh_timer->isActive())
        return;
    auto elapsed = m_last_backdrop_refresh.isValid() ? m_last_backdrop_refresh.elapsed() : BACKDROP_REFRESH_INTERVAL_MS;
    auto delay = elapsed >= BACKDROP_REFRESH_INTERVAL_MS ? 0 : static_cast<int>(BACKDROP_REFRESH_INTERVAL_MS - elapsed);
    m_backdrop_refresh_timer->start(delay);
}
#endif

static QString qss_color(QColor const& color)
{
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

void BlujayOverlay::apply_theme()
{
    if (m_is_applying_theme)
        return;

    Optional<OmarchyThemeColors> omarchy;
#if defined(AK_OS_LINUX)
    omarchy = BlujayOmarchyThemeWatcher::the().colors();
#endif
    auto colors = resolve_blujay_overlay_colors(
        m_window,
        m_window.is_private() == WebView::IsPrivate::Yes,
        Application::settings().appearance(),
        omarchy);
    if (m_has_applied_theme && colors == m_colors)
        return;

    TemporaryChange applying { m_is_applying_theme, true };
    m_colors = colors;
    m_has_applied_theme = true;

    auto overlay_palette = palette();
    overlay_palette.setColor(QPalette::Window, colors.backdrop);
    overlay_palette.setColor(QPalette::WindowText, colors.text);
    overlay_palette.setColor(QPalette::Base, colors.field_background);
    overlay_palette.setColor(QPalette::Text, colors.text);
    overlay_palette.setColor(QPalette::ButtonText, colors.text);
    overlay_palette.setColor(QPalette::Mid, colors.guide);
    overlay_palette.setColor(QPalette::PlaceholderText, colors.muted_text);
    overlay_palette.setColor(QPalette::Highlight, colors.selection);
    overlay_palette.setColor(QPalette::HighlightedText, colors.selection_text);
    setPalette(overlay_palette);
    m_location->setPalette(overlay_palette);
    m_rows->setPalette(overlay_palette);

    m_row_delegate->set_colors(colors);
    m_hint->set_colors(colors);

    auto band_bg = with_alpha(colors.field_background, colors.is_dark ? 0.28 : 0.42);
    auto band_style = QStringLiteral("background: %1;").arg(qss_color(band_bg));
    m_top_band->setStyleSheet(QStringLiteral("#BlujayTopBand { %1 }").arg(band_style));
    m_bottom_band->setStyleSheet(QStringLiteral("#BlujayBottomBand { %1 }").arg(band_style));

    auto divider_style = QStringLiteral("background: %1;").arg(qss_color(with_alpha(colors.guide, 0.30)));
    m_top_divider->setStyleSheet(divider_style);
    m_bottom_divider->setStyleSheet(divider_style);

    auto scrollbar_thumb = with_alpha(colors.muted_text, 0.42);
    auto scrollbar_thumb_hover = with_alpha(colors.muted_text, 0.72);
    auto subtle_border = with_alpha(colors.field_border, 0.65);

    // NB: Fonts are sized for a full-screen window seen from a desk, and colors follow Omarchy or Ladybird Appearance.
    auto overlay_style = QStringLiteral(R"(
        #BlujayLocation { font-size: 19px; padding: 9px 14px; border-radius: 11px;
                          border: 2px solid %1; background: %2; color: %3;
                          selection-background-color: %4; selection-color: %5; }
        #BlujayLocation:focus { border-color: %6; }
        #BlujayRows { font-size: 15px; border: none; background: transparent; outline: none; color: %3; }
        #BlujayNavButton { font-size: 17px; padding: 0; border-radius: 9px; color: %3; background: transparent; border: none; }
        #BlujayNavButton:hover { background: %8; }
        #BlujayNavButton:disabled { color: %7; }
        #BlujayFooterButton { font-size: 12px; font-weight: 600; padding: 5px 10px; border-radius: 7px; color: %7; background: transparent; border: none; }
        #BlujayFooterButton:hover { background: %8; color: %3; }
    )")
                             .arg(qss_color(subtle_border), qss_color(colors.field_background), qss_color(colors.text),
                                 qss_color(colors.selection), qss_color(colors.selection_text), qss_color(colors.accent),
                                 qss_color(colors.muted_text), qss_color(colors.hover));

    auto scrollbar_style = QStringLiteral(R"(
        #BlujayRows QScrollBar:vertical { background: transparent; border: none; width: 12px; margin: 2px 0 2px 6px; }
        #BlujayRows QScrollBar::handle:vertical { background: %1; border-radius: 3px; min-height: 32px; }
        #BlujayRows QScrollBar::handle:vertical:hover { background: %2; }
        #BlujayRows QScrollBar::handle:vertical:pressed { background: %3; }
        #BlujayRows QScrollBar::add-line:vertical,
        #BlujayRows QScrollBar::sub-line:vertical { height: 0; width: 0; background: none; border: none; }
        #BlujayRows QScrollBar::add-page:vertical,
        #BlujayRows QScrollBar::sub-page:vertical { background: transparent; }
    )")
                               .arg(qss_color(scrollbar_thumb), qss_color(scrollbar_thumb_hover), qss_color(colors.accent));

    setStyleSheet(overlay_style + scrollbar_style);

    m_toast_label->setStyleSheet(
        QStringLiteral("#BlujayToast { background: %1; color: %2; border-radius: 16px; padding: 8px 18px; font-size: 13px; font-weight: 600; }")
            .arg(qss_color(colors.selection), qss_color(colors.selection_text)));

    if (isVisible()) {
#if defined(AK_OS_MACOS)
        m_appkit_backdrop_blur.follow(*this, m_colors.is_dark);
#endif
        m_rows->viewport()->update();
        update();
    }
}

void BlujayOverlay::appearance_changed()
{
    apply_theme();
}

void BlujayOverlay::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
        apply_theme();
}

void BlujayOverlay::paintEvent(QPaintEvent* event)
{
    QPainter painter(this);
    auto background = m_colors.backdrop.isValid() ? m_colors.backdrop : palette().color(QPalette::Window);
#if defined(AK_OS_MACOS)
    // NSVisualEffectView below supplies the live GPU blur and base frosted tint; layer Blujay's window tint over it.
    // NB: Qt only auto-clears translucent backing stores for top-level windows, not native child widgets. Painting in
    //     Source mode replaces stale pixels in the dirty rect instead of alpha-blending over them (which otherwise
    //     smears moving selection rows and accumulates the tint to full opacity).
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    background.setAlphaF(MACOS_OVERLAY_TINT_OPACITY);
    painter.fillRect(event->rect(), background);
#else
    (void)event;
    if (!m_blurred_backdrop.isNull()) {
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(rect(), m_blurred_backdrop);
        background.setAlphaF(OVERLAY_TINT_OPACITY);
    } else {
        background.setAlphaF(1.0);
    }
    painter.fillRect(rect(), background);
#endif
}

void BlujayOverlay::open(Mode mode, Focus focus)
{
    m_mode = mode;
    m_edit_target_tab = nullptr;
    // A new tab has nothing to act on but the address to type, and the switcher takes its keys with Ctrl held.
    m_is_editing = mode == Mode::NewTab || mode == Mode::Search || (mode == Mode::CurrentTab && focus == Focus::Address);
    setGeometry(m_window.rect());
    if (!isVisible())
        attach_to_tab_under_overlay(m_window.current_tab());

    m_filled_address = mode == Mode::CurrentTab ? address_of(m_tab_under_overlay) : QString {};
    m_location->setText(m_filled_address);
    m_location->setPlaceholderText(mode == Mode::Search ? tr("Search open tabs, bookmarks and history") : tr("Search or enter address"));
    update_navigation_buttons();
    update_hint();
    rebuild_rows();

    show();
    raise();
#if defined(AK_OS_MACOS)
    m_appkit_backdrop_blur.follow(*this, m_colors.is_dark);
    ensure_appkit_window_is_exposed(*this);
    set_appkit_window_controls_visible(m_window, true);
    make_appkit_window_first_responder(*this);
#endif
    if (m_is_editing) {
        m_location->setFocus(Qt::ShortcutFocusReason);
        m_location->selectAll();
    } else {
        m_location->deselect();
        m_location->setCursorPosition(0);
        setFocus(Qt::ShortcutFocusReason);
    }
}

void BlujayOverlay::start_editing(Mode mode, bool keep_address)
{
    m_mode = mode;
    m_is_editing = true;
    m_edit_target_tab = keep_address ? selected_tab() : nullptr;
    m_filled_address = keep_address ? (m_rows->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay)) : QString {};
    m_location->setText(m_filled_address);
    m_location->setPlaceholderText(mode == Mode::Search ? tr("Search open tabs, bookmarks and history") : tr("Search or enter address"));
    update_navigation_buttons();
    update_hint();
    if (keep_address)
        rebuild_rows_keeping_selection();
    else
        rebuild_rows();
    m_location->setFocus(Qt::ShortcutFocusReason);
    m_location->selectAll();
}

static QString clean_pasted_address(QString text)
{
    text.replace(QStringLiteral("\r\n"), QStringLiteral(" "));
    text.replace('\r', ' ');
    text.replace('\n', ' ');
    return text.trimmed();
}

void BlujayOverlay::paste_into_address()
{
    auto text = clean_pasted_address(QGuiApplication::clipboard()->text());
    if (text.isEmpty())
        return;
    start_editing(Mode::NewTab, false);
    m_location->setText(text);
    rebuild_rows();
    query_history();
}

void BlujayOverlay::did_focus_location()
{
    if (m_is_editing)
        return;
    if (m_mode == Mode::Switcher) {
        m_mode = Mode::CurrentTab;
        update_navigation_buttons();
    }
    m_edit_target_tab = selected_tab();
    m_is_editing = true;
    update_hint();
    rebuild_rows_keeping_selection();
}

// Esc while typing goes back to single keys, rather than all the way back to the page.
void BlujayOverlay::stop_editing()
{
    auto* target_tab = m_edit_target_tab.data();
    m_edit_target_tab = nullptr;
    m_mode = Mode::CurrentTab;
    m_is_editing = false;
    m_filled_address = address_of(target_tab ? target_tab : m_tab_under_overlay.data());
    m_location->setText(m_filled_address);
    m_location->setCursorPosition(0);
    m_location->setPlaceholderText(tr("Search or enter address"));
    m_location->deselect();
    update_navigation_buttons();
    update_hint();
    rebuild_rows();
    if (target_tab) {
        for (int i = 0; i < m_rows->count(); ++i) {
            if (m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).isValid() && m_window.tab_at(m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).toInt()) == target_tab) {
                select_row(i);
                break;
            }
        }
    }
#if defined(AK_OS_MACOS)
    make_appkit_window_first_responder(*this);
#endif
    setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::cycle_recent_tabs(int direction)
{
    if (m_mode == Mode::Switcher && isVisible()) {
        move_selection(direction);
        return;
    }
    open(Mode::Switcher);
    // The tab under the overlay is first, so one step forward is the tab used before it, and one step back the
    // least recently used one.
    move_selection(direction);
}

bool BlujayOverlay::commit_switcher()
{
    if (!isVisible() || m_mode != Mode::Switcher)
        return false;
    activate_selected_row(false);
    return true;
}

void BlujayOverlay::note_tab_activated(Tab* tab)
{
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == tab; });
    if (tab)
        m_recent_tabs.prepend(tab);
}

Vector<Tab*> BlujayOverlay::tabs_by_recency()
{
    Vector<Tab*> tabs;
    for (auto const& recent : m_recent_tabs) {
        if (recent && m_window.tab_index(recent) >= 0)
            tabs.append(recent);
    }
    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i); tab && !tabs.contains_slow(tab))
            tabs.append(tab);
    }
    return tabs;
}

void BlujayOverlay::update_hint()
{
    Vector<KeycapHint> hints;
#if defined(AK_OS_MACOS)
    if (m_mode == Mode::Switcher) {
        hints.append({ tr("Release Ctrl"), tr("Switch") });
        hints.append({ tr("Tab"), tr("Next") });
        hints.append({ tr("⌘W"), tr("Close") });
        hints.append({ tr("Esc"), tr("Cancel") });
    } else if (m_mode == Mode::Search) {
        hints.append({ QStringLiteral("↵"), tr("Open") });
        hints.append({ QStringLiteral("⌘↵"), tr("New tab") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else if (m_is_editing) {
        hints.append({ QStringLiteral("↵"), tr("Go") });
        hints.append({ QStringLiteral("⌘↵"), tr("New tab") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else {
        hints.append({ QStringLiteral("L"), tr("Edit") });
        hints.append({ QStringLiteral("T"), tr("New tab") });
        hints.append({ QStringLiteral("/"), tr("Search") });
        hints.append({ QStringLiteral("W"), tr("Close") });
        hints.append({ QStringLiteral("?"), tr("All keys") });
        hints.append({ tr("Esc"), tr("Back") });
    }
#else
    if (m_mode == Mode::Switcher) {
        hints.append({ tr("Release Ctrl"), tr("Switch") });
        hints.append({ tr("Tab"), tr("Next") });
        hints.append({ tr("Ctrl+W"), tr("Close") });
        hints.append({ tr("Esc"), tr("Cancel") });
    } else if (m_mode == Mode::Search) {
        hints.append({ QStringLiteral("↵"), tr("Open") });
        hints.append({ QStringLiteral("Ctrl+↵"), tr("New tab") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else if (m_is_editing) {
        hints.append({ QStringLiteral("↵"), tr("Go") });
        hints.append({ QStringLiteral("Ctrl+↵"), tr("New tab") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else {
        hints.append({ QStringLiteral("L"), tr("Edit") });
        hints.append({ QStringLiteral("T"), tr("New tab") });
        hints.append({ QStringLiteral("/"), tr("Search") });
        hints.append({ QStringLiteral("W"), tr("Close") });
        hints.append({ QStringLiteral("?"), tr("All keys") });
        hints.append({ tr("Esc"), tr("Back") });
    }
#endif
    m_hint->set_hints(AK::move(hints));
}

void BlujayOverlay::close()
{
    if (!isVisible())
        return;
    m_middle_pressed_row = -1;
    m_edit_target_tab = nullptr;
    hide();
#if defined(AK_OS_MACOS)
    m_appkit_backdrop_blur.hide();
    set_appkit_window_controls_visible(m_window, false);
#endif
    detach_from_tab_under_overlay();

    if (auto* tab = m_window.current_tab()) {
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(tab->view());
#endif
        tab->view().setFocus(Qt::OtherFocusReason);
    }
}

void BlujayOverlay::edit_address()
{
    open(Mode::CurrentTab, Focus::Address);
}

void BlujayOverlay::toggle()
{
    if (is_open())
        close();
    else
        open();
}

void BlujayOverlay::copy_url(QString const& url)
{
    if (url.isEmpty())
        return;
    QGuiApplication::clipboard()->setText(url);
    show_toast(tr("Copied %1").arg(url));
}

void BlujayOverlay::copy_current_url()
{
    copy_url(address_of(m_window.current_tab()));
}

void BlujayOverlay::copy_selected_url()
{
    auto url = selected_row_url();
    if (selected_tab() == m_window.current_tab())
        close();
    copy_url(url);
}

void BlujayOverlay::did_open_background_tab(Tab& tab)
{
    // The tab goes right after the current one in the switcher, so a single Ctrl+Tab gets to it. A later one goes in
    // front of it, as the more recent.
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_recent_tabs.insert(min(static_cast<size_t>(1), m_recent_tabs.size()), QPointer<Tab> { &tab });
    show_toast(tr("Opened ↴"));
}

void BlujayOverlay::did_open_child_tab(Tab& child, Tab& parent)
{
    m_tab_tree.attach_child(&child, &parent, BlujayTabTree::InsertPosition::First);
    schedule_persist_tab_tree();
    if (isVisible())
        schedule_rows_refresh();
}

void BlujayOverlay::did_duplicate_tab(Tab& duplicate, Tab& source)
{
    m_tab_tree.attach_sibling(&duplicate, &source);
    schedule_persist_tab_tree();
    if (isVisible())
        schedule_rows_refresh();
}

void BlujayOverlay::did_reopen_tab(Tab& tab, URL::URL const& url)
{
    for (size_t i = m_closed_tab_parents.size(); i > 0; --i) {
        auto const& entry = m_closed_tab_parents[i - 1];
        if (entry.url != url)
            continue;
        auto parent = entry.parent;
        m_closed_tab_parents.remove(i - 1);
        if (parent && m_window.tab_index(parent) >= 0)
            did_open_child_tab(tab, *parent);
        return;
    }
}

void BlujayOverlay::did_close_tab(Tab& tab)
{
    if (auto* parent = parent_tab_of(&tab); parent && !is_blank(tab.url())) {
        m_closed_tab_parents.append({ .url = tab.url(), .parent = parent });
        if (m_closed_tab_parents.size() > MAX_CLOSED_TAB_PARENTS)
            m_closed_tab_parents.remove(0);
    }

    m_tab_tree.remove(&tab);
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
}

void BlujayOverlay::did_detach_tab(Tab& tab)
{
    m_tab_tree.remove(&tab);
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
}

void BlujayOverlay::did_replace_tab(Tab& old_tab, Tab& new_tab)
{
    m_tab_tree.replace(&old_tab, &new_tab);
    for (auto& recent : m_recent_tabs) {
        if (recent == &old_tab)
            recent = &new_tab;
    }
    if (m_tab_under_overlay == &old_tab) {
        if (isVisible()) {
            detach_from_tab_under_overlay();
            attach_to_tab_under_overlay(&new_tab);
            update();
        } else {
            m_tab_under_overlay = &new_tab;
        }
    }
    if (m_edit_target_tab == &old_tab)
        m_edit_target_tab = &new_tab;
    for (auto& closed : m_closed_tab_parents) {
        if (closed.parent == &old_tab)
            closed.parent = &new_tab;
    }
}

void BlujayOverlay::restore_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    auto json = WebView::read_json_file(path);
    if (json.is_error())
        return;

    auto children_by_parent = BlujayTabTree::deserialize_children_map(json.value());
    if (children_by_parent.is_empty())
        return;

    HashMap<i64, void*> tab_for_session_id;
    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i)) {
            if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
                tab_for_session_id.set(*session_tab_id, tab);
        }
    }
    m_tab_tree.restore_from_session_children(children_by_parent, tab_for_session_id);
}

void BlujayOverlay::schedule_persist_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;
    if (m_tab_tree_persist_is_pending)
        return;
    m_tab_tree_persist_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_tab_tree_persist_is_pending = false;
        persist_tab_tree();
    });
}

void BlujayOverlay::persist_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    HashMap<i64, Vector<i64>> children_by_parent;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window || window->is_private() == WebView::IsPrivate::Yes)
            continue;
        auto* overlay = window->blujay_overlay();
        if (!overlay)
            continue;
        overlay->tab_tree().collect_session_children(
            [](void* raw_tab) -> Optional<i64> {
                auto* tab = static_cast<Tab*>(raw_tab);
                return tab ? tab->session_tab_id() : Optional<i64> {};
            },
            children_by_parent);
    }

    auto json = BlujayTabTree::serialize_children_map(children_by_parent);
    if (auto result = WebView::write_json_file(path, json); result.is_error())
        dbgln("Unable to persist Blujay tab tree: {}", result.error());
}

void BlujayOverlay::schedule_tab_change_refresh()
{
    if (!isVisible() || m_tab_change_refresh_is_pending)
        return;
    m_tab_change_refresh_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_tab_change_refresh_is_pending = false;
        if (isVisible())
            refresh_after_tab_change();
    });
}

bool BlujayOverlay::nested_tabs_enabled() const
{
    return Application::settings().tab_settings().nested_tabs_enabled;
}

void BlujayOverlay::tab_settings_changed()
{
    if (isVisible())
        schedule_rows_refresh();
}

Tab* BlujayOverlay::parent_tab_of(Tab const* tab) const
{
    if (!tab)
        return nullptr;
    auto* parent = static_cast<Tab*>(m_tab_tree.parent_of(const_cast<Tab*>(tab)));
    return (parent && m_window.tab_index(parent) >= 0) ? parent : nullptr;
}

QString BlujayOverlay::parent_prefix_for(Tab const* tab) const
{
    if (!nested_tabs_enabled())
        return {};
    auto* parent = parent_tab_of(tab);
    if (!parent)
        return {};
    auto parent_title = parent->title();
    if (parent_title.isEmpty())
        parent_title = qstring_from_ak_string(parent->url().serialize());
    static constexpr int max_parent_label_chars = 28;
    if (parent_title.length() > max_parent_label_chars)
        parent_title = parent_title.left(max_parent_label_chars - 1) + QChar(0x2026);
    return parent_title + QStringLiteral(" › ");
}

void BlujayOverlay::show_toast(QString const& message)
{
    hide_toast();

    if (isVisible()) {
        auto font = m_toast_label->font();
        QFontMetrics metrics(font);
        auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, m_window.width() / 2));
        m_toast_label->setText(text);
        m_toast_label->adjustSize();
        auto y = qMax(24, m_window.height() - m_toast_label->height() - 72);
        m_toast_label->move({ (m_window.width() - m_toast_label->width()) / 2, y });
        if (m_tab_under_overlay && m_tab_under_overlay->is_loaded()) {
            m_toast_tab = m_tab_under_overlay;
            m_tab_under_overlay->view().add_floating_surface(*m_toast_label);
        }
        m_toast_label->show();
        m_toast_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_toast_label, m_toast_label->height() / 2.0, Qt::transparent);
#endif
        m_toast_timer->start();
        return;
    }

    auto* tab = m_window.current_tab();
    if (!tab || !tab->is_loaded())
        return;
    auto& view = tab->view();
    m_toast_tab = tab;

    auto font = m_toast_label->font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    QFontMetrics metrics(font);
    auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, view.width() / 2));
    static constexpr int horizontal_padding = 18;
    static constexpr int vertical_padding = 8;
    QSize size { metrics.horizontalAdvance(text) + 2 * horizontal_padding, metrics.height() + 2 * vertical_padding };
    QPoint position { (view.width() - size.width()) / 2, 24 };

    auto device_pixel_ratio = view.devicePixelRatioF();
    QImage image(size * device_pixel_ratio, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(device_pixel_ratio);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_colors.selection.isValid() ? m_colors.selection : palette().color(QPalette::Highlight));
        qreal pill_radius = size.height() / 2.0;
        painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }, pill_radius, pill_radius);
        painter.setFont(font);
        painter.setPen(m_colors.selection_text.isValid() ? m_colors.selection_text : palette().color(QPalette::HighlightedText));
        painter.drawText(QRect { QPoint {}, size }, Qt::AlignCenter, text);
    }

    if (view.show_image_over_page(image, position)) {
        m_toast_is_on_page = true;
    } else {
        m_toast_label->setText(text);
        m_toast_label->adjustSize();
        m_toast_label->move(view.mapTo(&m_window, position));
        view.add_floating_surface(*m_toast_label);
        m_toast_label->show();
        m_toast_label->raise();
#if defined(AK_OS_MACOS)
        round_appkit_view_corners(*m_toast_label, m_toast_label->height() / 2.0, Qt::transparent);
#endif
    }
    m_toast_timer->start();
}

void BlujayOverlay::hide_toast()
{
    m_toast_timer->stop();
    // NB: The label goes even when its tab has gone, closed while the toast was up.
    auto label_was_visible = m_toast_label->isVisible();
    m_toast_label->hide();
    if (!m_toast_tab)
        return;
    if (m_toast_is_on_page) {
        m_toast_tab->view().hide_image_over_page();
        // NB: The page's surface has room for one image, which the address of a hovered link shares with the toast.
        m_toast_tab->update_hover_label();
    } else if (label_was_visible) {
        m_toast_tab->view().remove_floating_surface(*m_toast_label);
    }
    m_toast_tab = nullptr;
    m_toast_is_on_page = false;
}

void BlujayOverlay::update_navigation_buttons()
{
    auto* tab = m_tab_under_overlay.data();
    auto has_page = tab && tab->is_loaded() && (m_mode == Mode::CurrentTab || m_mode == Mode::Search);
    m_back_button->setEnabled(has_page && tab->view().can_navigate_back());
    m_forward_button->setEnabled(has_page && tab->view().can_navigate_forward());
    m_reload_button->setEnabled(has_page);
}

static bool matches(QString const& needle, QString const& title, QString const& url)
{
    if (needle.isEmpty())
        return true;
    // Every word has to be found, in the title or the address, in any order.
    for (auto const& word : needle.split(' ', Qt::SkipEmptyParts)) {
        if (!title.contains(word, Qt::CaseInsensitive) && !url.contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

static void collect_bookmarks(Vector<BookmarkItem> const& items, QString const& folder_path, Vector<std::pair<QString, QString>>& out)
{
    for (auto const& item : items) {
        if (item.is_bookmark()) {
            auto const& bookmark = item.bookmark();
            auto url = qstring_from_ak_string(bookmark.url.serialize());
            auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;
            if (!folder_path.isEmpty())
                title = folder_path + QStringLiteral(" / ") + title;
            out.append({ title, url });
        } else {
            auto const& folder = item.folder();
            auto name = folder.title.has_value() ? qstring_from_ak_string(*folder.title) : QStringLiteral("Folder");
            collect_bookmarks(folder.children, folder_path.isEmpty() ? name : folder_path + QStringLiteral(" / ") + name, out);
        }
    }
}

void BlujayOverlay::rebuild_rows()
{
    m_middle_pressed_row = -1;
    m_rows->clear();

    auto is_switcher = m_mode == Mode::Switcher;
    auto is_search = m_mode == Mode::Search;
    auto text = is_switcher ? QString {} : m_location->text().trimmed();
    // The address filled in for the selected row filters nothing until the user edits it. In a search, nothing is
    // filled in, so all of the typing filters.
    auto is_filtering = m_is_editing && !text.isEmpty() && (is_search || text != m_filled_address);
    auto filter = is_filtering ? text : QString {};

    auto add_header = [&](QString const& title) -> QListWidgetItem* {
        auto* item = new QListWidgetItem(title, m_rows);
        item->setFlags(Qt::NoItemFlags);
        item->setData(ROW_IS_HEADER_ROLE, true);
        item->setData(ROW_HEADER_COUNT_ROLE, 0);
        return item;
    };

    if (is_filtering && !is_search) {
        auto label = tr("Go to “%1”").arg(text);
        auto* item = new QListWidgetItem(label, m_rows);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Go));
        item->setData(ROW_URL_ROLE, text);
        item->setData(ROW_TITLE_ROLE, label);
    }

    // History leaves out the pages the list already has as an open tab or a bookmark.
    QSet<QString> listed_urls;

    QListWidgetItem* open_header = nullptr;
    int open_count = 0;
    // Single keys 1 to 9 go to the tabs numbered so, which only makes sense while nothing filters the list.
    auto shows_numbers = !is_filtering && !is_switcher && !m_is_editing;
    auto shows_tree = nested_tabs_enabled() && !is_filtering && !is_switcher;
    int tab_number = 0;

    auto add_open_tab_row = [&](Tab* tab, size_t depth) {
        // A tab that loads while the overlay is up, such as one restored from the last session, gets its title then.
        connect(tab, &Tab::title_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::favicon_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        auto i = m_window.tab_index(tab);
        auto title = tab->title();
        auto url = qstring_from_ak_string(tab->url().serialize());
        listed_urls.insert(url);
        if (!matches(filter, title, url))
            return;
        if (!open_header)
            open_header = add_header(is_switcher ? tr("Recent tabs") : tr("Open"));
        ++open_count;
        open_header->setData(ROW_HEADER_COUNT_ROLE, open_count);

        auto display_title = title.isEmpty() ? url : title;
        int audio_state = AUDIO_STATE_NONE;
        if (tab->is_loaded() && tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
            audio_state = AUDIO_STATE_MUTED;
        else if (tab->is_loaded() && tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
            audio_state = AUDIO_STATE_PLAYING;

        int number = (shows_numbers && ++tab_number <= 9) ? tab_number : 0;

        auto* item = new QListWidgetItem(tab->favicon(), display_title, m_rows);
        item->setToolTip(url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::OpenTab));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TAB_INDEX_ROLE, i);
        item->setData(ROW_DEPTH_ROLE, shows_tree ? static_cast<int>(depth) : 0);
        item->setData(ROW_TITLE_ROLE, display_title);
        if (!shows_tree)
            item->setData(ROW_PARENT_PREFIX_ROLE, parent_prefix_for(tab));
        item->setData(ROW_NUMBER_ROLE, number);
        item->setData(ROW_IS_CURRENT_ROLE, tab == m_tab_under_overlay);
        item->setData(ROW_IS_PINNED_ROLE, tab->is_pinned());
        item->setData(ROW_AUDIO_ROLE, audio_state);
    };

    for (auto const& entry : ordered_open_tab_entries(shows_tree))
        add_open_tab_row(static_cast<Tab*>(entry.tab), entry.depth);

    Vector<std::pair<QString, QString>> bookmarks;
    if (!is_switcher)
        collect_bookmarks(Application::bookmark_store().root_items(), {}, bookmarks);
    QListWidgetItem* bookmarks_header = nullptr;
    int bookmarks_count = 0;
    for (auto const& [title, url] : bookmarks) {
        listed_urls.insert(url);
        if (!matches(filter, title, url))
            continue;
        if (!bookmarks_header)
            bookmarks_header = add_header(tr("Bookmarks"));
        ++bookmarks_count;
        bookmarks_header->setData(ROW_HEADER_COUNT_ROLE, bookmarks_count);

        auto* item = new QListWidgetItem(title, m_rows);
        item->setToolTip(url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TITLE_ROLE, title);
    }

    // History shows only for typing, as Arc's does. Matches for older typing that no longer fit are left out until the
    // matches for the newest typing arrive.
    if (is_filtering && !is_switcher) {
        QListWidgetItem* history_header = nullptr;
        int history_count = 0;
        auto matches_are_current = m_history_query == filter;
        for (auto const& row : m_history) {
            if (listed_urls.contains(row.url))
                continue;
            if (!matches_are_current && !matches(filter, row.title, row.url))
                continue;
            if (!history_header)
                history_header = add_header(tr("History"));
            ++history_count;
            history_header->setData(ROW_HEADER_COUNT_ROLE, history_count);

            auto display_title = row.title.isEmpty() ? row.url : row.title;
            auto* item = new QListWidgetItem(row.icon, display_title, m_rows);
            item->setToolTip(row.url);
            item->setData(ROW_KIND_ROLE, to_underlying(RowKind::History));
            item->setData(ROW_URL_ROLE, row.url);
            item->setData(ROW_TITLE_ROLE, display_title);
        }
    }

    if (m_rows->count() == 0 && is_search && is_filtering) {
        auto* empty = new QListWidgetItem(tr("No matching tabs, bookmarks, or history"), m_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    }

    // With a filter, Enter takes the first row; without one, it stays on the page under the overlay.
    if (is_filtering) {
        // NB: A search has no row for the typing itself, so its first row is the header of the first matches.
        m_rows->setCurrentRow(-1);
        move_selection(1);
    } else {
        m_rows->setCurrentRow(-1);
        for (int i = 0; i < m_rows->count(); ++i) {
            if (m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).isValid() && m_window.tab_at(m_rows->item(i)->data(ROW_TAB_INDEX_ROLE).toInt()) == m_tab_under_overlay) {
                select_row(i);
                break;
            }
        }
    }
}

void BlujayOverlay::select_row(int row)
{
    if (row < 0 || row >= m_rows->count())
        return;
    if (!(m_rows->item(row)->flags() & Qt::ItemIsSelectable))
        return;
    m_rows->setCurrentRow(row);
    m_rows->scrollToItem(m_rows->item(row));
    sync_location_to_selection();
}

void BlujayOverlay::sync_location_to_selection()
{
    if (m_is_editing || m_mode != Mode::CurrentTab)
        return;
    auto preview = m_rows->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay);
    m_filled_address = preview;
    if (m_location->text() != m_filled_address) {
        m_location->setText(m_filled_address);
        m_location->setCursorPosition(0);
    }
}

void BlujayOverlay::move_selection(int delta)
{
    auto count = m_rows->count();
    if (count == 0)
        return;
    auto row = m_rows->currentRow();
    for (int i = 0; i < count; ++i) {
        row = row < 0 ? (delta > 0 ? 0 : count - 1) : (row + delta + count) % count;
        if (m_rows->item(row)->flags() & Qt::ItemIsSelectable) {
            select_row(row);
            return;
        }
    }
}

void BlujayOverlay::activate_selected_row(bool in_new_tab)
{
    auto* item = m_rows->currentItem();
    auto text = m_location->text().trimmed();

    if (!item) {
        // A search that matched nothing goes nowhere; its typing is never an address.
        if (m_mode == Mode::Search)
            return;
        // Nothing picked: Enter on the unchanged address reloads it, as it would in a location bar.
        if (text.isEmpty()) {
            close();
            return;
        }
        if (auto url = WebView::sanitize_url(ak_string_from_qstring(text), Application::settings().search_engine_settings().engine); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    }

    auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
    auto row_url = ak_string_from_qstring(item->data(ROW_URL_ROLE).toString());

    switch (kind) {
    case RowKind::OpenTab:
        if (auto* tab = m_window.tab_at(item->data(ROW_TAB_INDEX_ROLE).toInt()))
            m_window.tab_widget().set_current_tab(tab);
        close();
        return;
    case RowKind::Go:
        if (auto url = WebView::sanitize_url(row_url, Application::settings().search_engine_settings().engine); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    case RowKind::Bookmark:
    case RowKind::History:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value())
            navigate_to(*url, in_new_tab);
        return;
    }
}

void BlujayOverlay::navigate_to(URL::URL const& url, bool in_new_tab)
{
    auto* tab = m_edit_target_tab ? m_edit_target_tab.data() : m_tab_under_overlay.data();
    close();
    if (in_new_tab || m_mode == Mode::NewTab || !tab) {
        m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab());
        return;
    }
    if (tab != m_window.current_tab())
        m_window.tab_widget().set_current_tab(tab);
    tab->navigate(url);
    tab->view().setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::open_page(StringView url)
{
    if (auto parsed = URL::Parser::basic_parse(url); parsed.has_value()) {
        if (m_window.activate_tab_with_url(*parsed, URL::ExcludeFragment::Yes)) {
            close();
            return;
        }
        navigate_to(*parsed, true);
    }
}

Tab* BlujayOverlay::selected_tab() const
{
    auto* item = m_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab)
        return nullptr;
    return m_window.tab_at(item->data(ROW_TAB_INDEX_ROLE).toInt());
}

QString BlujayOverlay::selected_row_url() const
{
    if (auto* tab = selected_tab())
        return address_of(tab);
    if (auto* item = m_rows->currentItem()) {
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::Bookmark || kind == RowKind::History)
            return item->data(ROW_URL_ROLE).toString();
    }
    return {};
}

void BlujayOverlay::handle_middle_click(QListWidgetItem& item)
{
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::OpenTab) {
        close_tab(m_window.tab_at(item.data(ROW_TAB_INDEX_ROLE).toInt()));
        return;
    }
    m_rows->setCurrentItem(&item);
    activate_selected_row(true);
}

void BlujayOverlay::schedule_rows_refresh()
{
    if (!isVisible() || m_rows_refresh_is_pending)
        return;
    m_rows_refresh_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_rows_refresh_is_pending = false;
        if (isVisible())
            rebuild_rows_keeping_selection();
    });
}

void BlujayOverlay::rebuild_rows_keeping_current_item()
{
    auto* item = m_rows->currentItem();
    auto kind = item ? item->data(ROW_KIND_ROLE) : QVariant {};
    auto url = item ? item->data(ROW_URL_ROLE) : QVariant {};
    rebuild_rows();
    if (!kind.isValid())
        return;
    for (int row = 0; row < m_rows->count(); ++row) {
        auto* candidate = m_rows->item(row);
        if (candidate->data(ROW_KIND_ROLE) == kind && candidate->data(ROW_URL_ROLE) == url) {
            select_row(row);
            return;
        }
    }
}

void BlujayOverlay::rebuild_rows_keeping_selection()
{
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(row);
}

Vector<BlujayTabTree::Entry> BlujayOverlay::ordered_open_tab_entries(bool include_tree)
{
    if (include_tree) {
        Vector<void*> all_tabs;
        all_tabs.ensure_capacity(m_window.tab_count());
        for (int i = 0; i < m_window.tab_count(); ++i) {
            if (auto* tab = m_window.tab_at(i))
                all_tabs.append(tab);
        }
        Vector<void*> recent_tabs;
        for (auto* tab : tabs_by_recency())
            recent_tabs.append(tab);
        return m_tab_tree.ordered_entries(all_tabs, recent_tabs);
    }

    Vector<BlujayTabTree::Entry> entries;
    for (auto* tab : tabs_by_recency())
        entries.append({ tab, 0 });
    return entries;
}

void BlujayOverlay::activate_tab_number(int number)
{
    if (number < 1)
        return;
    auto entries = ordered_open_tab_entries(nested_tabs_enabled());
    auto index = static_cast<size_t>(number - 1);
    if (index >= entries.size())
        return;
    if (auto* tab = static_cast<Tab*>(entries[index].tab)) {
        m_window.tab_widget().set_current_tab(tab);
        if (isVisible())
            close();
    }
}

void BlujayOverlay::go_to_tab_number(int number)
{
    int seen = 0;
    for (int row = 0; row < m_rows->count(); ++row) {
        auto* item = m_rows->item(row);
        if (static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab || !item->data(ROW_TAB_INDEX_ROLE).isValid())
            continue;
        if (++seen == number) {
            select_row(row);
            activate_selected_row(false);
            return;
        }
    }
}

void BlujayOverlay::toggle_bookmark()
{
    auto& store = Application::bookmark_store();
    if (auto* tab = selected_tab()) {
        auto is_current_tab = tab == m_window.current_tab();
        if (is_current_tab)
            close();
        if (is_blank(tab->url()))
            return;
        auto url = tab->url();
        if (auto existing = store.find_bookmark_by_url(url); existing.has_value()) {
            auto id = existing->id;
            store.remove_item(id);
            if (!is_current_tab)
                rebuild_rows_keeping_selection();
            show_toast(tr("Bookmark removed"));
            return;
        }
        auto title = tab->title();
        store.add_bookmark(url, title.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title) }, {});
        if (!is_current_tab)
            rebuild_rows_keeping_selection();
        show_toast(tr("Bookmarked ★"));
        return;
    }

    auto* item = m_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::Bookmark)
        return;
    auto url = URL::Parser::basic_parse(ak_string_from_qstring(item->data(ROW_URL_ROLE).toString()));
    if (!url.has_value())
        return;
    auto existing = store.find_bookmark_by_url(*url);
    if (!existing.has_value())
        return;
    auto id = existing->id;
    store.remove_item(id);
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(qMin(row, m_rows->count() - 1));
    if (!m_rows->currentItem())
        move_selection(-1);
    show_toast(tr("Bookmark removed"));
}

void BlujayOverlay::run_command(BlujayBinding const& binding, bool ctrl)
{
    auto* tab = m_window.current_tab();
    auto has_page = tab && tab->is_loaded();

    switch (binding.command) {
    case BlujayCommand::EditAddress:
        start_editing(Mode::CurrentTab, true);
        return;
    case BlujayCommand::NewTabAddress:
        start_editing(Mode::NewTab, false);
        return;
    case BlujayCommand::Search:
        start_editing(Mode::Search, false);
        return;
    case BlujayCommand::CloseTab:
        close_selected_tab();
        return;
    case BlujayCommand::CloseBranch:
        close_selected_branch();
        return;
    case BlujayCommand::ReopenClosedTab:
        close();
        Application::the().reopen_recently_closed_tab(&m_window);
        return;
    case BlujayCommand::Reload:
    case BlujayCommand::HardReload:
        if (auto* target = selected_tab()) {
            auto bypass_cache = binding.command == BlujayCommand::HardReload ? WebView::BypassCache::Yes : WebView::BypassCache::No;
            auto is_current_tab = target == m_window.current_tab();
            if (is_current_tab)
                close();
            if (target->is_loaded()) {
                target->view().reload(bypass_cache);
                if (!is_current_tab)
                    show_toast(tr("Reloading…"));
            }
        }
        return;
    case BlujayCommand::CopyUrl:
        copy_selected_url();
        return;
    case BlujayCommand::PasteAddress:
        paste_into_address();
        return;
    case BlujayCommand::FindInPage:
        close();
        m_window.show_find_in_page();
        return;
    case BlujayCommand::ToggleBookmark:
        toggle_bookmark();
        return;
    case BlujayCommand::History:
        open_page("about:history"sv);
        return;
    case BlujayCommand::Downloads:
        open_page("about:downloads"sv);
        return;
    case BlujayCommand::Settings:
        open_page("about:settings"sv);
        return;
    case BlujayCommand::NewWindow:
    case BlujayCommand::NewPrivateWindow:
        close();
        Application::the().open_new_window(binding.command == BlujayCommand::NewPrivateWindow ? WebView::IsPrivate::Yes : WebView::IsPrivate::No);
        return;
    case BlujayCommand::ZoomIn:
    case BlujayCommand::ZoomOut:
    case BlujayCommand::ResetZoom:
        close();
        if (!has_page)
            return;
        if (binding.command == BlujayCommand::ZoomIn)
            tab->view().zoom_in();
        else if (binding.command == BlujayCommand::ZoomOut)
            tab->view().zoom_out();
        else
            tab->view().reset_zoom();
        return;
    case BlujayCommand::Back:
        if (m_back_button->isEnabled())
            m_back_button->click();
        return;
    case BlujayCommand::Forward:
        if (m_forward_button->isEnabled())
            m_forward_button->click();
        return;
    case BlujayCommand::SelectNext:
        move_selection(1);
        return;
    case BlujayCommand::SelectPrevious:
        move_selection(-1);
        return;
    case BlujayCommand::SelectPageDown:
        move_selection(8);
        return;
    case BlujayCommand::SelectPageUp:
        move_selection(-8);
        return;
    case BlujayCommand::Activate:
        activate_selected_row(ctrl);
        return;
    case BlujayCommand::GoToTab:
        go_to_tab_number(binding.argument);
        return;
    case BlujayCommand::ToggleMute:
        if (auto* selected = selected_tab(); selected && selected->is_loaded()) {
            selected->view().toggle_page_mute_state();
            // NB: The page mutes in another process, and the view hears that it did a moment later.
            QTimer::singleShot(150, this, [this] {
                if (isVisible())
                    rebuild_rows_keeping_selection();
            });
        }
        return;
    case BlujayCommand::TogglePin:
        if (auto* selected = selected_tab()) {
            if (selected->is_pinned())
                m_window.unpin_tab(*selected);
            else
                m_window.pin_tab(*selected);
            rebuild_rows_keeping_selection();
        }
        return;
    case BlujayCommand::ShowShortcuts:
        open_page("about:shortcuts"sv);
        return;
    case BlujayCommand::Close:
        close();
        return;
    }
}

void BlujayOverlay::close_tab(Tab* tab)
{
    if (!tab)
        return;
    tab->request_close();
}

void BlujayOverlay::close_selected_tab()
{
    close_tab(selected_tab());
}

void BlujayOverlay::close_selected_branch()
{
    if (!nested_tabs_enabled()) {
        close_selected_tab();
        return;
    }
    auto* root = selected_tab();
    if (!root)
        return;
    Vector<QPointer<Tab>> targets;
    for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
        targets.append(static_cast<Tab*>(raw_tab));
    for (auto const& target : targets) {
        if (target)
            close_tab(target);
    }
}

QString BlujayOverlay::address_of(Tab const* tab) const
{
    return tab && !is_blank(tab->url()) ? qstring_from_ak_string(tab->url().serialize()) : QString {};
}

void BlujayOverlay::refresh_after_tab_change()
{
    if (!isVisible())
        return;

    auto* current = m_window.current_tab();
    if (current != m_tab_under_overlay) {
        detach_from_tab_under_overlay();
        attach_to_tab_under_overlay(current);
        // NB: The address filled in was the page's, which would filter the list once it is another page's. What the
        //     user typed stays.
        // NB: An empty field the user is about to type a search into stays empty.
        auto is_empty_search = m_is_editing && m_filled_address.isEmpty();
        if (m_mode == Mode::CurrentTab && m_location->text() == m_filled_address && !is_empty_search) {
            m_filled_address = address_of(current);
            m_location->setText(m_filled_address);
            if (m_is_editing)
                m_location->selectAll();
        }
        update_navigation_buttons();
#if defined(AK_OS_MACOS)
        raise();
        m_appkit_backdrop_blur.follow(*this, m_colors.is_dark);
#endif
        update();
    }

    // The selection stays at the same place in the list, so that closing one tab after another goes down the list.
    auto row = m_rows->currentRow();
    rebuild_rows();
    select_row(qMin(row, m_rows->count() - 1));
    if (!m_rows->currentItem())
        move_selection(-1);
    reclaim_focus();
}

void BlujayOverlay::reclaim_focus()
{
    if (m_is_editing) {
        m_location->setFocus(Qt::OtherFocusReason);
    } else {
#if defined(AK_OS_MACOS)
        make_appkit_window_first_responder(*this);
#endif
        setFocus(Qt::OtherFocusReason);
    }
}

// On macOS, physical Ctrl (Qt::MetaModifier) stays held while cycling the switcher, so ⌘W still closes the selected tab.
static bool is_close_tab_modifiers(Qt::KeyboardModifiers modifiers)
{
#if defined(AK_OS_MACOS)
    return (modifiers & ~Qt::MetaModifier) == Qt::ControlModifier;
#else
    return modifiers == Qt::ControlModifier;
#endif
}

// The keys handle_overlay_key() takes, some of which are also bound to menu actions, such as Ctrl+W.
static bool is_overlay_key(QKeyEvent const& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    switch (event.key()) {
    case Qt::Key_Escape:
    case Qt::Key_Down:
    case Qt::Key_Up:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_PageDown:
    case Qt::Key_PageUp:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_F5:
        return true;
    case Qt::Key_W:
        return is_close_tab_modifiers(modifiers);
    case Qt::Key_R:
        return modifiers == Qt::ControlModifier;
#if defined(AK_OS_MACOS)
    case Qt::Key_BracketLeft:
    case Qt::Key_BracketRight:
        return modifiers == Qt::ControlModifier;
#else
    case Qt::Key_Left:
    case Qt::Key_Right:
        return modifiers == Qt::AltModifier;
#endif
    default:
        return false;
    }
}

bool BlujayOverlay::handle_overlay_key(QKeyEvent& event)
{
    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    auto ctrl = modifiers == Qt::ControlModifier;
#if !defined(AK_OS_MACOS)
    auto alt = modifiers == Qt::AltModifier;
#endif

    switch (event.key()) {
    case Qt::Key_Escape:
        if (m_is_editing)
            stop_editing();
        else
            close();
        return true;
    case Qt::Key_Down:
        move_selection(1);
        return true;
    case Qt::Key_Up:
        move_selection(-1);
        return true;
    case Qt::Key_Tab:
        move_selection(modifiers & Qt::ShiftModifier ? -1 : 1);
        return true;
    case Qt::Key_Backtab:
        move_selection(-1);
        return true;
    case Qt::Key_PageDown:
        move_selection(8);
        return true;
    case Qt::Key_PageUp:
        move_selection(-8);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        activate_selected_row(ctrl);
        return true;
    case Qt::Key_W:
        if (is_close_tab_modifiers(modifiers)) {
            close_selected_tab();
            return true;
        }
        break;
#if defined(AK_OS_MACOS)
    case Qt::Key_BracketLeft:
        if (ctrl && m_back_button->isEnabled()) {
            m_back_button->click();
            return true;
        }
        break;
    case Qt::Key_BracketRight:
        if (ctrl && m_forward_button->isEnabled()) {
            m_forward_button->click();
            return true;
        }
        break;
#else
    case Qt::Key_Left:
        if (alt && m_back_button->isEnabled()) {
            m_back_button->click();
            return true;
        }
        break;
    case Qt::Key_Right:
        if (alt && m_forward_button->isEnabled()) {
            m_forward_button->click();
            return true;
        }
        break;
#endif
    case Qt::Key_F5:
        if (m_reload_button->isEnabled())
            m_reload_button->click();
        return true;
    case Qt::Key_R:
        if (ctrl && m_reload_button->isEnabled()) {
            m_reload_button->click();
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

#if !defined(AK_OS_MACOS)
void BlujayOverlay::cancel_ctrl_tap()
{
    m_ctrl_tap_press_time.clear();
    m_ctrl_tap_timer->stop();
}

void BlujayOverlay::track_ctrl_tap(QEvent const& event)
{
    switch (event.type()) {
    // Ctrl with a click opens a link in a new tab, and with the wheel zooms, so neither is a tap.
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
        cancel_ctrl_tap();
        return;
    // NB: A key bound to a shortcut, such as Ctrl+Q, comes only as a shortcut override, never as a key press.
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        auto const& key_event = static_cast<QKeyEvent const&>(event);
        if (!is_left_control(key_event)) {
            cancel_ctrl_tap();
            return;
        }
        // Ctrl pressed while another modifier is held is a chord, as is the Ctrl that keyd presses and lets go of
        // while Alt is held, so that letting go of Alt alone doesn't open a menu.
        auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
        if (modifiers != Qt::ControlModifier) {
            cancel_ctrl_tap();
            return;
        }
        if (!key_event.isAutoRepeat() && !m_ctrl_tap_press_time.has_value()) {
            m_ctrl_tap_timer->stop();
            m_ctrl_tap_press_time = key_event.timestamp();
        }
        return;
    }
    case QEvent::KeyRelease: {
        auto const& key_event = static_cast<QKeyEvent const&>(event);
        if (!is_left_control(key_event) || key_event.isAutoRepeat())
            return;
        auto press_time = m_ctrl_tap_press_time;
        m_ctrl_tap_press_time.clear();
        if (press_time.has_value() && key_event.timestamp() - *press_time <= CTRL_TAP_MAX_HOLD_MS)
            m_ctrl_tap_timer->start();
        return;
    }
    default:
        return;
    }
}
#endif

bool BlujayOverlay::eventFilter(QObject* object, QEvent* event)
{
    if (object == &m_window) {
        if (event->type() == QEvent::Resize && isVisible()) {
            setGeometry(m_window.rect());
#if defined(AK_OS_MACOS)
            m_appkit_backdrop_blur.follow(*this, m_colors.is_dark);
#else
            schedule_backdrop_refresh();
#endif
        }
#if !defined(AK_OS_MACOS)
        // Ctrl goes down in this window and up in another, or the other way around, so neither half is a tap.
        if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::WindowActivate)
            cancel_ctrl_tap();
#endif
        // The release of Ctrl goes to another window now, so the switcher would never hear it.
        if (event->type() == QEvent::WindowDeactivate && isVisible() && m_mode == Mode::Switcher)
            close();
        return false;
    }

    auto type = event->type();

    if (object == m_rows->viewport() && isVisible()) {
        if (type == QEvent::MouseButtonPress) {
            auto const& mouse_event = static_cast<QMouseEvent const&>(*event);
            if (mouse_event.button() == Qt::MiddleButton) {
#if !defined(AK_OS_MACOS)
                cancel_ctrl_tap();
#endif
                auto* item = m_rows->itemAt(mouse_event.position().toPoint());
                m_middle_pressed_row = (item && (item->flags() & Qt::ItemIsSelectable)) ? m_rows->row(item) : -1;
                return true;
            }
        } else if (type == QEvent::MouseButtonRelease) {
            auto const& mouse_event = static_cast<QMouseEvent const&>(*event);
            if (mouse_event.button() == Qt::MiddleButton) {
                auto pressed_row = m_middle_pressed_row;
                m_middle_pressed_row = -1;
                auto* item = m_rows->itemAt(mouse_event.position().toPoint());
                if (item && m_rows->row(item) == pressed_row && (item->flags() & Qt::ItemIsSelectable))
                    handle_middle_click(*item);
                return true;
            }
        }
    }

    // Nothing in the window but the overlay gets the keys while the overlay is up, such as the page that the window
    // gives the focus to when its tabs change.
    if (type == QEvent::FocusIn && isVisible()) {
        if (object == m_location) {
            did_focus_location();
            return false;
        }
        if (auto* widget = as_if<QWidget>(object); widget && widget->window() == &m_window && widget != this && !isAncestorOf(widget)) {
            QTimer::singleShot(0, this, [this] {
                if (isVisible())
                    reclaim_focus();
            });
        }
        return false;
    }

    auto is_key_event = type == QEvent::KeyPress || type == QEvent::KeyRelease || type == QEvent::ShortcutOverride;
#if defined(AK_OS_MACOS)
    if (!is_key_event)
        return false;
#else
    auto is_pointer_event = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick || type == QEvent::Wheel;
    if (!is_key_event && !is_pointer_event)
        return false;
#endif

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != &m_window)
        return false;

#if !defined(AK_OS_MACOS)
    track_ctrl_tap(*event);
    if (!is_key_event)
        return false;
#endif

    auto& key_event = static_cast<QKeyEvent&>(*event);
    auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);

    if (type == QEvent::KeyRelease) {
#if !defined(AK_OS_MACOS)
        // Letting go of Ctrl picks the tab the switcher shows selected, as letting go of Alt does with Alt+Tab.
        // On macOS, AppKit's native event filter handles Ctrl+Tab and Ctrl release directly.
        if (key_event.key() == Qt::Key_Control)
            return commit_switcher();
#endif
        return false;
    }

    // Keys that replace what the hidden toolbar did: the toggle key, Ctrl+L to edit the address, Ctrl+T for a new tab.
    enum class Action : u8 {
        None,
        Toggle,
        OpenCurrent,
        OpenNew,
        OpenSearch,
#if !defined(AK_OS_MACOS)
        RecentForward,
        RecentBack,
#endif
        CopyUrl,
    };
    auto action = Action::None;
    if (is_toggle_key(key_event))
        action = Action::Toggle;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_L)
        action = Action::OpenCurrent;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_T)
        action = Action::OpenNew;
    // NB: / takes Shift on some layouts, such as German, where it is Shift+7.
    else if ((modifiers & ~Qt::ShiftModifier) == Qt::ControlModifier && key_event.key() == Qt::Key_Slash)
        action = Action::OpenSearch;
#if !defined(AK_OS_MACOS)
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_Tab)
        action = Action::RecentForward;
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && (key_event.key() == Qt::Key_Backtab || key_event.key() == Qt::Key_Tab))
        action = Action::RecentBack;
#endif
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && key_event.key() == Qt::Key_C)
        action = Action::CopyUrl;

    // NB: Accepting the shortcut override keeps Qt from running the menu action bound to the same key, so the key
    //     comes back as a key press, which is where it is acted on.
    // While single keys run commands, the overlay answers every key it has a command for, before any menu shortcut.
    auto is_command_key = isVisible() && !m_is_editing && m_mode != Mode::Switcher && (widget == this || isAncestorOf(widget));
    auto command = is_command_key ? blujay_binding_for(key_event) : Optional<BlujayBinding const&> {};

    if (type == QEvent::ShortcutOverride) {
        if (action != Action::None || command.has_value() || (isVisible() && (widget == this || isAncestorOf(widget)) && is_overlay_key(key_event))) {
            event->accept();
            return true;
        }
        return false;
    }

    switch (action) {
    case Action::Toggle:
        if (!key_event.isAutoRepeat())
            toggle();
        return true;
    case Action::OpenCurrent:
        open(Mode::CurrentTab, Focus::Address);
        return true;
    case Action::OpenSearch:
        open(Mode::Search);
        return true;
    case Action::OpenNew:
        open(Mode::NewTab);
        return true;
#if !defined(AK_OS_MACOS)
    case Action::RecentForward:
        cycle_recent_tabs(1);
        return true;
    case Action::RecentBack:
        cycle_recent_tabs(-1);
        return true;
#endif
    case Action::CopyUrl:
        if (!key_event.isAutoRepeat())
            copy_current_url();
        return true;
    case Action::None:
        break;
    }

    if (!isVisible() || !(widget == this || isAncestorOf(widget)))
        return false;

    if (is_command_key) {
        if (command.has_value()) {
            run_command(*command, modifiers & Qt::ControlModifier);
            return true;
        }
        // A key that has no command does nothing, rather than reaching the page or a menu. Chords with Ctrl, such as
        // Ctrl+Q, still do what they always do.
        return !(modifiers & Qt::ControlModifier);
    }
    return handle_overlay_key(key_event);
}

}
