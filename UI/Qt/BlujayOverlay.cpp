/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Hex.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/LexicalPath.h>
#include <AK/QuickSort.h>
#include <AK/Random.h>
#include <AK/TemporaryChange.h>
#include <AK/TypeCasts.h>
#include <LibURL/Parser.h>
#include <LibWebView/Autocomplete.h>
#include <LibWebView/AutocompleteService.h>
#include <LibWebView/ContextMenuRequest.h>
#include <LibWebView/HistoryStore.h>
#include <LibWebView/URL.h>
#include <LibWebView/Utilities.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayAutocomplete.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayMarkdown.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/HubConnection.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QScrollBar>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace Ladybird {

static constexpr int ROW_KIND_ROLE = Qt::UserRole;
static constexpr int ROW_URL_ROLE = Qt::UserRole + 1;
static constexpr int ROW_TAB_PTR_ROLE = Qt::UserRole + 2;
static constexpr int ROW_DEPTH_ROLE = Qt::UserRole + 3;
static constexpr int ROW_IS_HEADER_ROLE = Qt::UserRole + 4;
static constexpr int ROW_HEADER_COUNT_ROLE = Qt::UserRole + 5;
static constexpr int ROW_TITLE_ROLE = Qt::UserRole + 6;
static constexpr int ROW_PARENT_PREFIX_ROLE = Qt::UserRole + 7;
static constexpr int ROW_NUMBER_ROLE = Qt::UserRole + 8;
static constexpr int ROW_IS_CURRENT_ROLE = Qt::UserRole + 9;
static constexpr int ROW_AUDIO_ROLE = Qt::UserRole + 10;
static constexpr int ROW_IS_EMPTY_STATE_ROLE = Qt::UserRole + 11;
static constexpr int ROW_IS_FADED_ROLE = Qt::UserRole + 12;
static constexpr int ROW_MIC_ACTIVE_ROLE = Qt::UserRole + 14;
static constexpr int ROW_DESCENDANT_COUNT_ROLE = Qt::UserRole + 15;
static constexpr int ROW_IS_COLLAPSED_ROLE = Qt::UserRole + 16;
static constexpr int ROW_SHELF_ID_ROLE = Qt::UserRole + 17;
static constexpr int ROW_SHELF_PARENT_ID_ROLE = Qt::UserRole + 18;
static constexpr int ROW_SHELF_SIBLING_INDEX_ROLE = Qt::UserRole + 19;
static constexpr int ROW_IS_LIVE_ON_DESK_ROLE = Qt::UserRole + 20;
static constexpr int ROW_DESK_FOLDER_ID_ROLE = Qt::UserRole + 21;
static constexpr int ROW_IS_VERBATIM_SEARCH_ROLE = Qt::UserRole + 22;
static constexpr int ROW_SESSION_MODE_ROLE = Qt::UserRole + 23;
static constexpr int ROW_IN_OTHER_WINDOW_ROLE = Qt::UserRole + 24;

static constexpr int AUDIO_STATE_NONE = 0;
static constexpr int AUDIO_STATE_PLAYING = 1;
static constexpr int AUDIO_STATE_MUTED = 2;

static constexpr int TREE_INDENT_PX = 20;
static constexpr int MAX_VISUAL_TREE_DEPTH = 4;
static constexpr int LEFT_NUMBER_GUTTER_PX = 32;
static constexpr int DESK_LEFT_GUTTER_PX = 4;
static constexpr int CHEVRON_HIT_WIDTH_PX = 22;
static constexpr int OVERLAY_CONTENT_MAX_WIDTH = 1320;
static constexpr size_t MAX_CLOSED_TAB_PARENTS = 32;
static constexpr int MAX_OVERLAY_SEARCH_SUGGESTIONS = 3;

static auto const MIME_DESK_TAB = QStringLiteral("application/x-blujay-desk-tab");
static auto const MIME_DESK_FOLDER = QStringLiteral("application/x-blujay-desk-folder");
static auto const MIME_SHELF_ITEM = QStringLiteral("application/x-blujay-shelf-item");

static QColor with_alpha(QColor color, qreal alpha)
{
    color.setAlphaF(alpha);
    return color;
}

struct KeycapHint {
    QString key;
    QString label;
};

// URL bar line edit that lets Blujay intercept pasted Markdown or multi-URL text to import tabs onto the Desk.
class BlujayLocationEdit final : public NativeTextEditingLineEdit {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayLocationEdit(QWidget* parent = nullptr)
        : NativeTextEditingLineEdit(parent)
    {
    }

    Function<bool(QString const&)> on_paste;

protected:
    virtual void keyPressEvent(QKeyEvent* event) override
    {
        if (event->matches(QKeySequence::Paste) && on_paste) {
            if (auto text = QGuiApplication::clipboard()->text(); !text.isEmpty() && on_paste(text)) {
                event->accept();
                return;
            }
        }
        NativeTextEditingLineEdit::keyPressEvent(event);
    }

    virtual void contextMenuEvent(QContextMenuEvent* event) override
    {
        auto* menu = createStandardContextMenu();
        if (auto* paste_action = menu->findChild<QAction*>(QStringLiteral("edit-paste"), Qt::FindDirectChildrenOnly)) {
            QObject::disconnect(paste_action, &QAction::triggered, this, nullptr);
            connect(paste_action, &QAction::triggered, this, [this] {
                if (on_paste) {
                    if (auto text = QGuiApplication::clipboard()->text(); !text.isEmpty() && on_paste(text))
                        return;
                }
                paste();
            });
        }
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(event->globalPos());
    }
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

// Column header for Desk and Shelf panes: tracked title (or interactive Desk folder breadcrumb),
// right-aligned ghost action (+ Folder), and a unified full-width baseline with an active accent bar.
class PaneHeaderWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;
    explicit PaneHeaderWidget(QString title, int left_inset, QWidget* parent = nullptr)
        : QWidget(parent)
        , m_title(title)
        , m_left_inset(left_inset)
    {
        setFixedHeight(36);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }

    struct ScopeCrumb {
        BlujayTabTree::DeskFolderId folder_id { 0 };
        QString title;
    };

    Function<void()> on_clicked;
    Function<void()> on_back_clicked;
    Function<void(BlujayTabTree::DeskFolderId)> on_ancestor_clicked;
    Function<void()> on_scope_clicked;
    Function<void()> on_action_clicked;
    Function<void(QPoint)> on_context_menu;

    void set_active(bool active)
    {
        if (m_active == active)
            return;
        m_active = active;
        update();
    }

    void set_scope_path(Vector<ScopeCrumb> path)
    {
        bool same = path.size() == m_scope_path.size();
        if (same) {
            for (size_t i = 0; i < path.size(); ++i) {
                if (path[i].folder_id != m_scope_path[i].folder_id || path[i].title != m_scope_path[i].title) {
                    same = false;
                    break;
                }
            }
        }
        if (same)
            return;
        m_scope_path = AK::move(path);
        m_hovered_ancestor_index = -1;
        update();
    }

    void set_scope_mode(BlujayTabTree::FolderMode mode)
    {
        if (m_scope_mode == mode)
            return;
        m_scope_mode = mode;
        update();
    }

    void set_editing_scope(bool editing)
    {
        if (m_editing_scope == editing)
            return;
        m_editing_scope = editing;
        update();
    }

    void set_action(QString const& label, QString const& tooltip)
    {
        if (m_action_label == label && m_action_tooltip == tooltip)
            return;
        m_action_label = label;
        m_action_tooltip = tooltip;
        if (m_action_label.isEmpty() && m_hovered_region == HitRegion::Action) {
            m_hovered_region = HitRegion::None;
            setToolTip({});
        }
        update();
    }

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
        update();
    }

    QRect scope_edit_rect() const
    {
        auto layout = compute_layout();
        if (!layout.scope_rect.isValid())
            return {};
        int left = layout.scope_text_left - 4;
        int right = layout.action_rect.isValid() ? layout.action_rect.left() - 10 : width() - 6;
        int w = max(160, right - left);
        return QRect(left, 4, w, height() - 10);
    }

protected:
    virtual void mouseMoveEvent(QMouseEvent* event) override
    {
        int ancestor_index = -1;
        auto region = hit_test(event->pos(), ancestor_index);
        if (region != m_hovered_region || ancestor_index != m_hovered_ancestor_index) {
            m_hovered_region = region;
            m_hovered_ancestor_index = ancestor_index;
            update_tooltip_for(region, ancestor_index);
            update();
        }
        QWidget::mouseMoveEvent(event);
    }

    virtual void leaveEvent(QEvent* event) override
    {
        if (m_hovered_region != HitRegion::None || m_hovered_ancestor_index >= 0) {
            m_hovered_region = HitRegion::None;
            m_hovered_ancestor_index = -1;
            setToolTip({});
            update();
        }
        QWidget::leaveEvent(event);
    }

    virtual void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            int ancestor_index = -1;
            switch (hit_test(event->pos(), ancestor_index)) {
            case HitRegion::Action:
                if (on_action_clicked) {
                    on_action_clicked();
                    event->accept();
                    return;
                }
                break;
            case HitRegion::Back:
                if (on_back_clicked) {
                    on_back_clicked();
                    event->accept();
                    return;
                }
                break;
            case HitRegion::Ancestor: {
                auto layout = compute_layout();
                if (ancestor_index >= 0 && static_cast<size_t>(ancestor_index) < layout.ancestors.size() && on_ancestor_clicked) {
                    on_ancestor_clicked(layout.ancestors[ancestor_index].folder_id);
                    event->accept();
                    return;
                }
                break;
            }
            case HitRegion::Scope:
                if (on_scope_clicked) {
                    on_scope_clicked();
                    event->accept();
                    return;
                }
                break;
            case HitRegion::Header:
            case HitRegion::None:
                if (on_clicked) {
                    on_clicked();
                    event->accept();
                    return;
                }
                break;
            }
        }
        QWidget::mousePressEvent(event);
    }

    virtual void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (on_context_menu) {
            on_context_menu(event->globalPos());
            event->accept();
            return;
        }
        QWidget::contextMenuEvent(event);
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        auto layout = compute_layout();
        auto hover_fill = m_colors.hover;
        hover_fill.setAlphaF(hover_fill.alphaF() * (m_colors.is_dark ? 0.78 : 0.88));

        auto title_font = make_title_font();
        auto upper = m_title.toUpper();

        qreal accent_bar_left = m_left_inset;
        qreal accent_bar_right = m_left_inset;

        auto draw_separator = [&](int sep_x) {
            QPointF sep(sep_x, layout.band.center().y() + 0.5);
            painter.setPen(QPen(with_alpha(m_colors.guide, 0.72), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawLine(QPointF(sep.x() - 1.8, sep.y() - 3.2), QPointF(sep.x() + 1.8, sep.y()));
            painter.drawLine(QPointF(sep.x() + 1.8, sep.y()), QPointF(sep.x() - 1.8, sep.y() + 3.2));
        };

        if (m_scope_path.is_empty()) {
            auto title_color = m_active
                ? m_colors.accent
                : (m_hovered_region == HitRegion::Header ? with_alpha(m_colors.text, 0.86) : m_colors.muted_text);
            painter.setFont(title_font);
            painter.setPen(title_color);
            painter.drawText(layout.title_rect, Qt::AlignVCenter | Qt::AlignLeft, upper);
            accent_bar_left = layout.title_rect.left();
            accent_bar_right = layout.title_rect.right();
        } else {
            // Back breadcrumb: ‹ DESK
            bool back_hovered = m_hovered_region == HitRegion::Back;
            if (back_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover_fill);
                painter.drawRoundedRect(layout.back_rect, 6.0, 6.0);
            }
            auto back_color = back_hovered ? m_colors.text : m_colors.muted_text;
            QPointF back_chev(layout.back_rect.left() + 8.0, layout.back_rect.center().y() + 0.5);
            painter.setPen(QPen(back_color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawLine(QPointF(back_chev.x() + 2.2, back_chev.y() - 3.6), QPointF(back_chev.x() - 1.8, back_chev.y()));
            painter.drawLine(QPointF(back_chev.x() - 1.8, back_chev.y()), QPointF(back_chev.x() + 2.2, back_chev.y() + 3.6));

            painter.setFont(title_font);
            painter.setPen(back_color);
            painter.drawText(layout.back_rect.adjusted(15, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, upper);

            for (int sep_x : layout.separator_xs)
                draw_separator(sep_x);

            // Ancestor folder crumbs (for nested Desk folders).
            auto ancestor_font = make_ancestor_font();
            QFontMetrics am(ancestor_font);
            for (size_t i = 0; i < layout.ancestors.size(); ++i) {
                auto const& crumb = layout.ancestors[i];
                bool crumb_hovered = m_hovered_region == HitRegion::Ancestor && m_hovered_ancestor_index == static_cast<int>(i);
                if (crumb_hovered) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(hover_fill);
                    painter.drawRoundedRect(crumb.rect, 6.0, 6.0);
                }
                painter.setFont(ancestor_font);
                painter.setPen(crumb_hovered ? m_colors.text : m_colors.muted_text);
                auto text_rect = crumb.rect.adjusted(6, 0, -6, 0);
                auto elided = am.elidedText(crumb.label, Qt::ElideRight, max(0, text_rect.width()));
                painter.drawText(text_rect, Qt::AlignVCenter | Qt::AlignLeft, elided);
            }

            // Scoped folder pill (click to rename in place).
            if (layout.scope_rect.isValid()) {
                bool scope_hovered = m_hovered_region == HitRegion::Scope && !m_editing_scope;
                if (scope_hovered) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(hover_fill);
                    painter.drawRoundedRect(layout.scope_rect, 6.0, 6.0);
                }

                // Crisp mini vector folder glyph.
                auto folder_color = m_active ? m_colors.accent : m_colors.muted_text;
                qreal fx = layout.scope_rect.left() + 6.0;
                qreal fy = layout.scope_rect.center().y();
                QPainterPath folder;
                folder.moveTo(fx, fy - 3.2);
                folder.quadTo(fx, fy - 4.4, fx + 1.2, fy - 4.4);
                folder.lineTo(fx + 4.4, fy - 4.4);
                folder.lineTo(fx + 5.7, fy - 2.8);
                folder.lineTo(fx + 10.8, fy - 2.8);
                folder.quadTo(fx + 12.0, fy - 2.8, fx + 12.0, fy - 1.6);
                folder.lineTo(fx + 12.0, fy + 3.4);
                folder.quadTo(fx + 12.0, fy + 4.6, fx + 10.8, fy + 4.6);
                folder.lineTo(fx + 1.2, fy + 4.6);
                folder.quadTo(fx, fy + 4.6, fx, fy + 3.4);
                folder.closeSubpath();
                painter.setPen(QPen(folder_color, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter.setBrush(with_alpha(folder_color, 0.16));
                painter.drawPath(folder);

                if (!m_editing_scope) {
                    auto scope_font = make_scope_font();
                    QFontMetrics sm(scope_font);
                    int text_right = layout.scope_rect.right() - (scope_hovered ? 20 : 6);
                    auto elided = sm.elidedText(m_scope_path.last().title, Qt::ElideRight, max(0, text_right - layout.scope_text_left));
                    painter.setFont(scope_font);
                    painter.setPen(m_active ? m_colors.text : m_colors.muted_text);
                    painter.drawText(QRect(layout.scope_text_left, layout.scope_rect.top(), max(0, text_right - layout.scope_text_left), layout.scope_rect.height()), Qt::AlignVCenter | Qt::AlignLeft, elided);

                    if (scope_hovered) {
                        // Subtle vector edit pencil revealed on hover.
                        qreal px = layout.scope_rect.right() - 12.5;
                        qreal py = layout.scope_rect.center().y() + 0.5;
                        painter.setPen(QPen(m_colors.muted_text, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                        painter.drawLine(QPointF(px - 3.0, py + 3.0), QPointF(px + 2.8, py - 2.8));
                        painter.drawLine(QPointF(px - 3.2, py + 3.2), QPointF(px - 1.2, py + 2.6));
                    }
                }

                accent_bar_left = layout.scope_rect.left() + 4.0;
                accent_bar_right = layout.scope_rect.right() - 4.0;
            }

            if (m_scope_mode != BlujayTabTree::FolderMode::Default && !m_editing_scope && layout.mode_pill_rect.isValid()) {
                auto pill_font = make_pill_font();
                QRectF pill_rect(layout.mode_pill_rect);
                bool is_private = m_scope_mode == BlujayTabTree::FolderMode::Private;
                QColor pill_accent = is_private
                    ? m_colors.accent
                    : (m_colors.is_dark ? QColor(0x4f, 0xd1, 0xc5) : QColor(0x0d, 0x7a, 0x72));
                painter.setPen(QPen(with_alpha(pill_accent, 0.50), 1.0));
                painter.setBrush(with_alpha(pill_accent, m_colors.is_dark ? 0.22 : 0.14));
                painter.drawRoundedRect(pill_rect, 9.5, 9.5);
                painter.setFont(pill_font);
                painter.setPen(is_private ? m_colors.text : pill_accent);
                painter.drawText(pill_rect, Qt::AlignCenter, is_private ? tr("Private") : tr("Isolated"));
            }
        }

        // Right-aligned quiet ghost action (+ Folder) integrated above the full-width baseline.
        if (layout.action_rect.isValid()) {
            bool action_hovered = m_hovered_region == HitRegion::Action;
            if (action_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover_fill);
                painter.drawRoundedRect(layout.action_rect, 6.5, 6.5);
            }

            auto plus_color = action_hovered
                ? m_colors.accent
                : (m_active ? with_alpha(m_colors.accent, 0.82) : with_alpha(m_colors.muted_text, 0.72));
            QPointF plus_center(layout.action_rect.left() + 11.5, layout.action_rect.center().y() + 0.5);
            painter.setPen(QPen(plus_color, 1.45, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(plus_center.x() - 3.5, plus_center.y()), QPointF(plus_center.x() + 3.5, plus_center.y()));
            painter.drawLine(QPointF(plus_center.x(), plus_center.y() - 3.5), QPointF(plus_center.x(), plus_center.y() + 3.5));

            auto action_font = make_action_font();
            painter.setFont(action_font);
            painter.setPen(action_hovered ? m_colors.text : with_alpha(m_colors.muted_text, m_active ? 0.90 : 0.75));
            painter.drawText(layout.action_rect.adjusted(20, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, m_action_label);
        }

        // Unified full-width baseline hairline spanning the exact column pill width.
        qreal line_y = height() - 1.5;
        qreal line_right = width() - 4.0;
        qreal hairline_alpha = (!m_active && m_hovered_region == HitRegion::Header) ? 0.42 : 0.24;
        painter.setPen(QPen(with_alpha(m_colors.guide, hairline_alpha), 1.0));
        painter.drawLine(QPointF(m_left_inset, line_y), QPointF(line_right, line_y));

        // Crisp 2px rounded accent indicator bar anchored cleanly beneath the active pane's title or scoped folder.
        if (m_active && accent_bar_right > accent_bar_left) {
            painter.setPen(QPen(m_colors.accent, 2.0, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(accent_bar_left, line_y), QPointF(min(line_right, accent_bar_right), line_y));
        }
    }

private:
    enum class HitRegion : u8 {
        None,
        Header,
        Back,
        Ancestor,
        Scope,
        Action,
    };

    struct AncestorLayout {
        BlujayTabTree::DeskFolderId folder_id { 0 };
        QString label;
        QString tooltip;
        QRect rect;
    };

    struct Layout {
        QRect band;
        QRect title_rect;
        QRect back_rect;
        Vector<int> separator_xs;
        Vector<AncestorLayout> ancestors;
        QRect scope_rect;
        int scope_text_left { 0 };
        QRect mode_pill_rect;
        QRect action_rect;
    };

    QFont make_title_font() const
    {
        QFont f = font();
        f.setPixelSize(11);
        f.setWeight(QFont::Bold);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 1.35);
        return f;
    }

    QFont make_ancestor_font() const
    {
        QFont f = font();
        f.setPixelSize(11);
        f.setWeight(QFont::Medium);
        return f;
    }

    QFont make_scope_font() const
    {
        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(QFont::DemiBold);
        return f;
    }

    QFont make_action_font() const
    {
        QFont f = font();
        f.setPixelSize(11);
        f.setWeight(QFont::DemiBold);
        return f;
    }

    QFont make_pill_font() const
    {
        QFont f = font();
        f.setPixelSize(10);
        f.setWeight(QFont::DemiBold);
        return f;
    }

    Layout compute_layout() const
    {
        Layout l;
        l.band = rect().adjusted(m_left_inset, 2, -4, -4);
        int cy = l.band.center().y();

        int right_limit = l.band.right();
        if (!m_action_label.isEmpty()) {
            QFontMetrics am(make_action_font());
            int action_w = 20 + am.horizontalAdvance(m_action_label) + 9;
            int action_h = 24;
            l.action_rect = QRect(l.band.right() - action_w, cy - action_h / 2, action_w, action_h);
            right_limit = l.action_rect.left() - 8;
        }

        QFontMetrics tm(make_title_font());
        int title_w = tm.horizontalAdvance(m_title.toUpper());

        if (m_scope_path.is_empty()) {
            l.title_rect = QRect(l.band.left(), l.band.top(), min(title_w + 2, max(0, right_limit - l.band.left())), l.band.height());
        } else {
            int back_h = 24;
            int back_w = 15 + title_w + 7;
            l.back_rect = QRect(l.band.left() - 4, cy - back_h / 2, back_w, back_h);

            int pill_w = 0;
            int pill_gap = 0;
            if (m_scope_mode != BlujayTabTree::FolderMode::Default && !m_editing_scope) {
                QFontMetrics pm(make_pill_font());
                auto label = m_scope_mode == BlujayTabTree::FolderMode::Private ? tr("Private") : tr("Isolated");
                pill_w = pm.horizontalAdvance(label) + 14;
                pill_gap = 6;
            }

            int cursor_x = l.back_rect.right();
            constexpr int sep_span = 14;
            constexpr int min_leaf_w = 96;
            constexpr int max_ancestor_w = 108;

            size_t ancestor_count = m_scope_path.size() > 1 ? m_scope_path.size() - 1 : 0;
            if (ancestor_count > 0) {
                QFontMetrics anc_m(make_ancestor_font());
                int budget_for_ancestors = (right_limit - pill_w - pill_gap - min_leaf_w) - (cursor_x + sep_span);

                // Try fitting all ancestors; if too tight, collapse earlier ancestors into a clickable "…" + immediate parent.
                Vector<AncestorLayout> candidates;
                int total_w = 0;
                for (size_t i = 0; i < ancestor_count; ++i) {
                    int w = min(max_ancestor_w, anc_m.horizontalAdvance(m_scope_path[i].title) + 12);
                    candidates.append({
                        .folder_id = m_scope_path[i].folder_id,
                        .label = m_scope_path[i].title,
                        .tooltip = tr("Step out to “%1”").arg(m_scope_path[i].title),
                        .rect = QRect(0, 0, w, back_h),
                    });
                    total_w += w + sep_span;
                }

                if (total_w > budget_for_ancestors && ancestor_count > 1) {
                    candidates.clear();
                    int ellipsis_w = anc_m.horizontalAdvance(QStringLiteral("…")) + 12;
                    auto const& immediate_parent = m_scope_path[ancestor_count - 1];
                    auto const& earlier_ancestor = m_scope_path[ancestor_count - 2];
                    int parent_w = min(max_ancestor_w, anc_m.horizontalAdvance(immediate_parent.title) + 12);
                    if (ellipsis_w + sep_span + parent_w + sep_span <= budget_for_ancestors) {
                        candidates.append({
                            .folder_id = earlier_ancestor.folder_id,
                            .label = QStringLiteral("…"),
                            .tooltip = tr("Step out to “%1”").arg(earlier_ancestor.title),
                            .rect = QRect(0, 0, ellipsis_w, back_h),
                        });
                        candidates.append({
                            .folder_id = immediate_parent.folder_id,
                            .label = immediate_parent.title,
                            .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                            .rect = QRect(0, 0, parent_w, back_h),
                        });
                    } else if (parent_w + sep_span <= budget_for_ancestors) {
                        candidates.append({
                            .folder_id = immediate_parent.folder_id,
                            .label = immediate_parent.title,
                            .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                            .rect = QRect(0, 0, parent_w, back_h),
                        });
                    } else if (budget_for_ancestors > ellipsis_w + sep_span) {
                        candidates.append({
                            .folder_id = immediate_parent.folder_id,
                            .label = QStringLiteral("…"),
                            .tooltip = tr("Step out to “%1”").arg(immediate_parent.title),
                            .rect = QRect(0, 0, ellipsis_w, back_h),
                        });
                    }
                } else if (total_w > budget_for_ancestors && ancestor_count == 1) {
                    int avail = budget_for_ancestors - sep_span;
                    if (avail >= 36)
                        candidates[0].rect.setWidth(min(candidates[0].rect.width(), avail));
                    else
                        candidates.clear();
                }

                for (auto& crumb : candidates) {
                    l.separator_xs.append(cursor_x + sep_span / 2);
                    cursor_x += sep_span;
                    crumb.rect = QRect(cursor_x, cy - back_h / 2, crumb.rect.width(), back_h);
                    cursor_x = crumb.rect.right();
                    l.ancestors.append(AK::move(crumb));
                }
            }

            l.separator_xs.append(cursor_x + sep_span / 2);
            int scope_left = cursor_x + sep_span;

            int max_scope_w = right_limit - scope_left - pill_w - pill_gap;
            if (max_scope_w > 32) {
                QFontMetrics sm(make_scope_font());
                int natural_w = 23 + sm.horizontalAdvance(m_scope_path.last().title) + 22;
                int scope_w = min(natural_w, max_scope_w);
                l.scope_rect = QRect(scope_left, cy - back_h / 2, scope_w, back_h);
                l.scope_text_left = scope_left + 23;
                if (pill_w > 0) {
                    int pill_h = 19;
                    l.mode_pill_rect = QRect(l.scope_rect.right() + pill_gap, cy - pill_h / 2, pill_w, pill_h);
                }
            }
        }
        return l;
    }

    HitRegion hit_test(QPoint const& pos, int& out_ancestor_index) const
    {
        out_ancestor_index = -1;
        auto layout = compute_layout();
        if (layout.action_rect.isValid() && layout.action_rect.contains(pos))
            return HitRegion::Action;
        if (!m_scope_path.is_empty()) {
            if (layout.back_rect.isValid() && layout.back_rect.contains(pos))
                return HitRegion::Back;
            for (size_t i = 0; i < layout.ancestors.size(); ++i) {
                if (layout.ancestors[i].rect.contains(pos)) {
                    out_ancestor_index = static_cast<int>(i);
                    return HitRegion::Ancestor;
                }
            }
            if (layout.scope_rect.isValid() && layout.scope_rect.contains(pos))
                return HitRegion::Scope;
        }
        if (rect().contains(pos))
            return HitRegion::Header;
        return HitRegion::None;
    }

    void update_tooltip_for(HitRegion region, int ancestor_index)
    {
        switch (region) {
        case HitRegion::Action:
            setToolTip(m_action_tooltip);
            break;
        case HitRegion::Back:
            setToolTip(m_scope_path.size() > 1 ? tr("Back to all Desk tabs") : tr("Back to all Desk tabs (← or Backspace)"));
            break;
        case HitRegion::Ancestor: {
            auto layout = compute_layout();
            if (ancestor_index >= 0 && static_cast<size_t>(ancestor_index) < layout.ancestors.size())
                setToolTip(layout.ancestors[ancestor_index].tooltip);
            break;
        }
        case HitRegion::Scope:
            setToolTip(tr("Click to rename this Desk folder"));
            break;
        case HitRegion::Header:
            setToolTip(m_active ? QString {} : tr("Switch to %1 (Tab)").arg(m_title));
            break;
        case HitRegion::None:
            setToolTip({});
            break;
        }
    }

    QString m_title;
    Vector<ScopeCrumb> m_scope_path;
    QString m_action_label;
    QString m_action_tooltip;
    int m_left_inset { 0 };
    bool m_active { false };
    bool m_editing_scope { false };
    BlujayTabTree::FolderMode m_scope_mode { BlujayTabTree::FolderMode::Default };
    HitRegion m_hovered_region { HitRegion::None };
    int m_hovered_ancestor_index { -1 };
    BlujayOverlayColors m_colors;
};

static void draw_fallback_row_icon(QPainter& painter, QRectF const& icon_rect, int row_kind, bool is_collapsed, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    auto c = icon_rect.center();

    // RowKind: 0=Go, 1=OpenTab, 2=Bookmark, 3=History, 4=ShelfFolder, 5=DeskFolder, 6=SearchSuggestion.
    if (row_kind == 0) {
        // Right arrow for "Go to..."
        QPen pen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawLine(QPointF(c.x() - 5.0, c.y()), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() - 4.0), QPointF(c.x() + 4.5, c.y()));
        painter.drawLine(QPointF(c.x() + 0.5, c.y() + 4.0), QPointF(c.x() + 4.5, c.y()));
    } else if (row_kind == 4 || row_kind == 5) {
        // Crisp vector folder icon (closed vs open).
        QPainterPath folder;
        qreal l = c.x() - 6.8;
        qreal r = c.x() + 6.8;
        qreal t = c.y() - 5.2;
        qreal b = c.y() + 5.4;
        folder.moveTo(l, t + 1.5);
        folder.quadTo(l, t, l + 1.5, t);
        folder.lineTo(l + 5.2, t);
        folder.lineTo(l + 6.8, t + 2.0);
        folder.lineTo(r - 1.5, t + 2.0);
        folder.quadTo(r, t + 2.0, r, t + 3.5);
        folder.lineTo(r, b - 1.5);
        folder.quadTo(r, b, r - 1.5, b);
        folder.lineTo(l + 1.5, b);
        folder.quadTo(l, b, l, b - 1.5);
        folder.closeSubpath();

        painter.setPen(QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(with_alpha(color, is_collapsed ? 0.24 : 0.12));
        painter.drawPath(folder);
        if (!is_collapsed) {
            // Subtle open-flap line inside the folder when expanded.
            painter.drawLine(QPointF(l + 1.2, t + 4.4), QPointF(r - 1.2, t + 4.4));
        }
    } else if (row_kind == 2) {
        // Crisp 5-point star for saved Shelf favorites without a cached favicon.
        QPainterPath star;
        constexpr double outer_r = 6.0;
        constexpr double inner_r = 2.6;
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
        painter.setBrush(with_alpha(color, 0.18));
        painter.drawPath(star);
    } else if (row_kind == 3) {
        // Minimal clock for history items.
        QPen pen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.6, 5.6);
        painter.drawLine(c, QPointF(c.x(), c.y() - 3.2));
        painter.drawLine(c, QPointF(c.x() + 2.5, c.y() + 1.3));
    } else if (row_kind == 6) {
        // Minimal magnifying glass for search suggestions.
        QPen pen(color, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(c.x() - 1.2, c.y() - 1.2), 4.4, 4.4);
        painter.drawLine(QPointF(c.x() + 2.0, c.y() + 2.0), QPointF(c.x() + 5.4, c.y() + 5.4));
    } else {
        // Minimal globe for tabs without a favicon.
        QPen pen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 5.6, 5.6);
        painter.drawEllipse(c, 2.6, 5.6);
        painter.drawLine(QPointF(c.x() - 5.3, c.y()), QPointF(c.x() + 5.3, c.y()));
    }

    painter.restore();
}

static void draw_chevron(QPainter& painter, QPointF center, bool collapsed, QColor const& color)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    if (collapsed) {
        // Right-pointing chevron ▸
        painter.drawLine(QPointF(center.x() - 2.0, center.y() - 3.6), QPointF(center.x() + 2.2, center.y()));
        painter.drawLine(QPointF(center.x() + 2.2, center.y()), QPointF(center.x() - 2.0, center.y() + 3.6));
    } else {
        // Down-pointing chevron ▾
        painter.drawLine(QPointF(center.x() - 3.6, center.y() - 1.8), QPointF(center.x(), center.y() + 2.2));
        painter.drawLine(QPointF(center.x(), center.y() + 2.2), QPointF(center.x() + 3.6, center.y() - 1.8));
    }
    painter.restore();
}

// Custom-paints section headers, nested tree connectors, collapsible chevrons, faded states, live badges,
// favicon badges, title typography, and Shelf 1-9 shortcut keycaps.
class OverlayRowDelegate final : public QStyledItemDelegate {
public:
    AK_ALLOC_WITH_KMALLOC;
    explicit OverlayRowDelegate(int left_gutter, QObject* parent = nullptr)
        : QStyledItemDelegate(parent)
        , m_left_gutter(left_gutter)
    {
    }

    void set_colors(BlujayOverlayColors const& colors) { m_colors = colors; }
    void set_active_pane(bool active) { m_is_active_pane = active; }
    void set_filtering(bool filtering) { m_is_filtering = filtering; }
    void set_editing_row(int row) { m_editing_row = row; }
    void set_show_hover_close(bool show) { m_show_hover_close = show; }
    void set_hovered_pos(QPoint pos) { m_hovered_pos = pos; }
    int left_gutter() const { return m_left_gutter; }

    bool row_has_hover_close(QModelIndex const& index) const
    {
        return m_show_hover_close && index.data(ROW_KIND_ROLE).toInt() == 1 && index.row() != m_editing_row;
    }

    QRect close_button_rect_for(QRect const& item_rect) const
    {
        int pill_right = item_rect.right() - 4;
        constexpr int button_size = 22;
        int x = pill_right - 8 - button_size;
        int y = item_rect.top() + (item_rect.height() - button_size) / 2;
        return QRect(x, y, button_size, button_size);
    }

    static bool row_has_chevron(QModelIndex const& index)
    {
        int row_kind = index.data(ROW_KIND_ROLE).toInt();
        if (row_kind == 4 || row_kind == 5) // ShelfFolder or DeskFolder
            return true;
        if (row_kind == 1 && index.data(ROW_DESCENDANT_COUNT_ROLE).toInt() > 0)
            return true;
        return false;
    }

    QRect chevron_rect_for(QRect const& item_rect, int depth) const
    {
        int visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
        int indent = visual_depth * TREE_INDENT_PX;
        int pill_left = item_rect.left() + m_left_gutter + indent;
        return QRect(pill_left + 4, item_rect.top(), CHEVRON_HIT_WIDTH_PX, item_rect.height());
    }

    // Exact title area inside a row pill (in viewport coordinates) for seamless in-place renaming.
    QRect title_rect_for(QRect const& item_rect, QModelIndex const& index) const
    {
        int visual_depth = qMin(index.data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
        int indent = visual_depth * TREE_INDENT_PX;
        int pill_left = item_rect.left() + m_left_gutter + indent;
        int pill_right = item_rect.right() - 4;
        int text_left = pill_left + 10 + (row_has_chevron(index) ? 16 : 0) + 24 + 6;
        int top = item_rect.top() + 5;
        int height = max(24, item_rect.height() - 10);
        int width = max(80, pill_right - text_left - 6);
        return QRect(text_left, top, width, height);
    }

    virtual QSize sizeHint(QStyleOptionViewItem const&, QModelIndex const& index) const override
    {
        if (index.data(ROW_IS_HEADER_ROLE).toBool())
            return { 0, index.row() == 0 ? 28 : 34 };
        if (index.data(ROW_IS_EMPTY_STATE_ROLE).toBool())
            return { 0, 84 };
        return { 0, 42 };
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
        header_font.setPixelSize(10);
        header_font.setWeight(QFont::Bold);
        header_font.setLetterSpacing(QFont::AbsoluteSpacing, 1.1);
        QFontMetrics metrics(header_font);

        int top_pad = index.row() == 0 ? 4 : 10;
        QRect band = option.rect.adjusted(m_left_gutter + 4, top_pad, -8, -2);
        int text_w = metrics.horizontalAdvance(title);

        painter.setFont(header_font);
        painter.setPen(m_colors.muted_text);
        painter.drawText(QRect(band.left(), band.top(), text_w + 4, band.height()), Qt::AlignVCenter | Qt::AlignLeft, title);

        int rule_left = band.left() + text_w + 8;
        if (count > 0) {
            auto count_text = QString::number(count);
            QFont count_font = option.font;
            count_font.setPixelSize(10);
            count_font.setWeight(QFont::DemiBold);
            QFontMetrics count_metrics(count_font);
            int pill_w = max(18, count_metrics.horizontalAdvance(count_text) + 8);
            int pill_h = 15;
            QRectF pill_rect(rule_left, band.center().y() - pill_h / 2.0, pill_w, pill_h);

            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(m_colors.text, m_colors.is_dark ? 0.08 : 0.07));
            painter.drawRoundedRect(pill_rect, pill_h / 2.0, pill_h / 2.0);
            painter.setFont(count_font);
            painter.setPen(m_colors.muted_text);
            painter.drawText(pill_rect, Qt::AlignCenter, count_text);
            rule_left = static_cast<int>(pill_rect.right()) + 8;
        }

        if (rule_left < band.right()) {
            painter.setPen(QPen(with_alpha(m_colors.guide, 0.22), 1.0));
            qreal cy = band.center().y() + 0.5;
            painter.drawLine(QPointF(rule_left, cy), QPointF(band.right(), cy));
        }
    }

    void paint_empty_state(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
    {
        QFont font = option.font;
        font.setPixelSize(13);
        painter.setFont(font);
        painter.setPen(with_alpha(m_colors.muted_text, 0.85));
        painter.drawText(option.rect.adjusted(16, 0, -16, 0), Qt::AlignCenter | Qt::TextWordWrap, index.data(Qt::DisplayRole).toString());
    }

    void paint_item(QPainter& painter, QStyleOptionViewItem const& option, QModelIndex const& index) const
    {
        auto depth = index.data(ROW_DEPTH_ROLE).toInt();
        auto visual_depth = qMin(depth, MAX_VISUAL_TREE_DEPTH);
        auto indent = visual_depth * TREE_INDENT_PX;

        bool const raw_selected = (option.state & QStyle::State_Selected) != 0;
        bool const is_selected = raw_selected && m_is_active_pane;
        bool const is_hovered = (option.state & QStyle::State_MouseOver) != 0;
        bool const is_current = index.data(ROW_IS_CURRENT_ROLE).toBool();
        bool const is_faded = index.data(ROW_IS_FADED_ROLE).toBool();
        bool const mic_active = index.data(ROW_MIC_ACTIVE_ROLE).toBool();
        bool const is_collapsed = index.data(ROW_IS_COLLAPSED_ROLE).toBool();
        bool const is_live_on_desk = index.data(ROW_IS_LIVE_ON_DESK_ROLE).toBool();
        bool const is_in_other_window = index.data(ROW_IN_OTHER_WINDOW_ROLE).toBool();
        auto const session_mode = static_cast<BlujayTabTree::FolderMode>(index.data(ROW_SESSION_MODE_ROLE).toInt());
        int const descendant_count = index.data(ROW_DESCENDANT_COUNT_ROLE).toInt();
        int const audio_state = index.data(ROW_AUDIO_ROLE).toInt();
        int const shortcut_number = index.data(ROW_NUMBER_ROLE).toInt();
        int const row_kind = index.data(ROW_KIND_ROLE).toInt();
        bool const has_chevron = row_has_chevron(index);

        int const row_left = option.rect.left() + m_left_gutter;

        // 1-9 shortcut keycap sits in the dedicated left gutter on the Shelf.
        if (m_left_gutter >= LEFT_NUMBER_GUTTER_PX && shortcut_number >= 1 && shortcut_number <= 9) {
            constexpr qreal cap_size = 21.0;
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

        // Crisp straight vertical guide lines for nested child tabs and Shelf folder contents.
        if (visual_depth > 0) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.setPen(QPen(with_alpha(m_colors.guide, 0.42), 1));
            for (int level = 1; level <= visual_depth; ++level) {
                int x = row_left + (level - 1) * TREE_INDENT_PX + TREE_INDENT_PX / 2;
                painter.drawLine(x, option.rect.top(), x, option.rect.bottom());
            }
            painter.restore();
        }

        QRectF pill(row_left + indent, option.rect.top() + 2.0, option.rect.right() - (row_left + indent) - 4.0, option.rect.height() - 4.0);
        constexpr qreal pill_radius = 9.0;

        bool const has_solid_selection = is_selected && !m_colors.selection_border.isValid();

        if (is_selected) {
            if (m_colors.selection_border.isValid()) {
                painter.setPen(QPen(m_colors.selection_border, 1.0));
                painter.setBrush(m_colors.selection);
                painter.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), pill_radius, pill_radius);
            } else {
                painter.setPen(Qt::NoPen);
                painter.setBrush(m_colors.selection);
                painter.drawRoundedRect(pill, pill_radius, pill_radius);
            }
        } else if (is_hovered) {
            painter.setPen(Qt::NoPen);
            auto hover_fill = m_colors.hover;
            hover_fill.setAlphaF(hover_fill.alphaF() * (m_colors.is_dark ? 0.72 : 0.85));
            painter.setBrush(hover_fill);
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        } else if (is_current) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(with_alpha(m_colors.accent, m_colors.is_dark ? 0.11 : 0.09));
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        } else if ((row_kind == 1 && is_collapsed && descendant_count > 0) || row_kind == 5) {
            // Subtle folder card tint for Desk folders and collapsed task clusters.
            painter.setPen(QPen(with_alpha(m_colors.guide, row_kind == 5 ? 0.28 : 0.22), 1.0));
            painter.setBrush(with_alpha(m_colors.text, m_colors.is_dark ? 0.04 : 0.032));
            painter.drawRoundedRect(pill, pill_radius, pill_radius);
        }

        // Crisp vertical accent bar flush inside the left edge for displayed pages:
        // solid for the page active in this window, dotted for a page displayed in another window.
        if (is_current) {
            QRectF bar(pill.left() + 4.0, pill.center().y() - 8.5, 3.0, 17.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(has_solid_selection ? m_colors.selection_text : m_colors.accent);
            painter.drawRoundedRect(bar, 1.5, 1.5);
        } else if (is_in_other_window) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(has_solid_selection ? with_alpha(m_colors.selection_text, 0.85) : with_alpha(m_colors.accent, 0.85));
            qreal const cx = pill.left() + 5.5;
            qreal const cy = pill.center().y();
            constexpr qreal r = 1.5;
            painter.drawEllipse(QPointF(cx, cy - 6.5), r, r);
            painter.drawEllipse(QPointF(cx, cy), r, r);
            painter.drawEllipse(QPointF(cx, cy + 6.5), r, r);
        }

        qreal const content_opacity = (is_faded && !is_selected) ? 0.54 : 1.0;

        auto primary_color = is_selected ? m_colors.selection_text : with_alpha(m_colors.text, content_opacity);
        auto secondary_color = is_selected ? with_alpha(m_colors.selection_text, 0.74) : with_alpha(m_colors.muted_text, is_faded ? 0.65 : 1.0);

        qreal cursor_x = pill.left() + 10.0;

        // Optional chevron for Shelf folders and Desk parent tabs with nested children.
        if (has_chevron) {
            QPointF chevron_center(cursor_x + 5.0, pill.center().y());
            auto chevron_color = has_solid_selection ? m_colors.selection_text : (is_selected ? secondary_color : m_colors.muted_text);
            draw_chevron(painter, chevron_center, is_collapsed, chevron_color);
            cursor_x += 16.0;
        }

        // Icon badge container.
        constexpr qreal badge_size = 24.0;
        constexpr qreal badge_radius = 6.5;
        QRectF badge_rect(cursor_x, pill.center().y() - badge_size / 2.0, badge_size, badge_size);
        bool is_folder_row = row_kind == 4 || row_kind == 5;
        auto badge_bg = has_solid_selection
            ? with_alpha(m_colors.selection_text, 0.16)
            : (is_folder_row
                    ? with_alpha(m_colors.accent, m_colors.is_dark ? (is_selected ? 0.22 : 0.14) : (is_selected ? 0.16 : 0.11))
                    : with_alpha(m_colors.text, m_colors.is_dark ? (is_selected ? 0.10 : 0.07) : (is_selected ? 0.06 : 0.05)));
        painter.setPen(Qt::NoPen);
        painter.setBrush(badge_bg);
        painter.drawRoundedRect(badge_rect, badge_radius, badge_radius);

        painter.save();
        if (is_faded && !is_selected)
            painter.setOpacity(0.54);
        auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull() && !is_folder_row) {
            QPainterPath badge_clip;
            badge_clip.addRoundedRect(badge_rect, badge_radius, badge_radius);
            painter.setClipPath(badge_clip);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            auto dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
            auto pixmap = icon.pixmap(QSize(qRound(badge_size), qRound(badge_size)), dpr, QIcon::Normal);
            if (!pixmap.isNull()) {
                auto target = badge_rect;
                auto pw = static_cast<qreal>(pixmap.width());
                auto ph = static_cast<qreal>(pixmap.height());
                if (pw > 0.0 && ph > 0.0 && std::abs(pw - ph) > 0.5) {
                    auto scale = min(badge_rect.width() / pw, badge_rect.height() / ph);
                    QSizeF fitted(pw * scale, ph * scale);
                    target = QRectF(
                        badge_rect.center().x() - fitted.width() / 2.0,
                        badge_rect.center().y() - fitted.height() / 2.0,
                        fitted.width(),
                        fitted.height());
                }
                painter.drawPixmap(target, pixmap, QRectF(pixmap.rect()));
            }
        } else {
            bool is_verbatim_search = index.data(ROW_IS_VERBATIM_SEARCH_ROLE).toBool();
            QColor private_accent = m_colors.is_dark ? QColor(0xb2, 0x8a, 0xff) : QColor(0x6d, 0x42, 0xc7);
            QColor isolated_accent = m_colors.is_dark ? QColor(0x4f, 0xd1, 0xc5) : QColor(0x0d, 0x7a, 0x72);
            auto glyph_color = has_solid_selection
                ? m_colors.selection_text
                : ((is_folder_row && session_mode == BlujayTabTree::FolderMode::Private) ? private_accent
                      : ((is_folder_row && session_mode == BlujayTabTree::FolderMode::Isolated) ? isolated_accent
                            : ((row_kind == 0 || is_verbatim_search || is_folder_row) ? m_colors.accent : (is_selected ? secondary_color : m_colors.muted_text))));
            draw_fallback_row_icon(painter, badge_rect, row_kind, is_collapsed, glyph_color);
        }
        painter.restore();

        // While this row is being renamed in place, let the floating QLineEdit own the label area cleanly.
        if (index.row() == m_editing_row)
            return;

        // Right-aligned accessories (laid out right-to-left so text elides cleanly before touching them).
        qreal right_edge = pill.right() - 10.0;

        // Subtle close (×) button revealed on hover for Desk tab rows.
        if (is_hovered && row_has_hover_close(index)) {
            auto close_rect = QRectF(close_button_rect_for(option.rect));
            bool close_hovered = m_hovered_pos.x() >= 0 && close_rect.contains(m_hovered_pos);
            if (close_hovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(has_solid_selection
                        ? with_alpha(m_colors.selection_text, 0.24)
                        : with_alpha(m_colors.text, m_colors.is_dark ? 0.16 : 0.12));
                painter.drawRoundedRect(close_rect, 6.0, 6.0);
            }
            auto x_color = has_solid_selection
                ? (close_hovered ? m_colors.selection_text : with_alpha(m_colors.selection_text, 0.78))
                : (close_hovered ? m_colors.text : secondary_color);
            auto c = close_rect.center();
            painter.setPen(QPen(x_color, 1.45, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(c.x() - 3.5, c.y() - 3.5), QPointF(c.x() + 3.5, c.y() + 3.5));
            painter.drawLine(QPointF(c.x() + 3.5, c.y() - 3.5), QPointF(c.x() - 3.5, c.y() + 3.5));
            right_edge = close_rect.left() - 6.0;
        }

        auto draw_pill = [&](QString const& text, QColor const& bg, QColor const& fg, QColor const& border = Qt::transparent, qreal min_w = 0.0, qreal radius = 6.0) {
            QFont pill_font = option.font;
            pill_font.setPixelSize(10);
            pill_font.setWeight(QFont::DemiBold);
            QFontMetrics fm(pill_font);
            qreal w = max(min_w, static_cast<qreal>(fm.horizontalAdvance(text) + 12));
            qreal h = 19.0;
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

        // ↵ keycap on the selected row while filtering so the active Enter target is unmistakable across both panes.
        if (is_selected && (m_is_filtering || row_kind == 0)) {
            auto cap_bg = has_solid_selection ? with_alpha(m_colors.selection_text, 0.16) : with_alpha(m_colors.accent, 0.14);
            auto cap_border = has_solid_selection ? with_alpha(m_colors.selection_text, 0.34) : with_alpha(m_colors.accent, 0.35);
            draw_pill(QStringLiteral("↵"), cap_bg, has_solid_selection ? m_colors.selection_text : m_colors.accent, cap_border, 22.0, 6.0);
        }

        auto draw_session_mode_pill = [&]() {
            if (session_mode == BlujayTabTree::FolderMode::Default)
                return;
            bool is_private = session_mode == BlujayTabTree::FolderMode::Private;
            QColor mode_accent = is_private
                ? (m_colors.is_dark ? QColor(0xb2, 0x8a, 0xff) : QColor(0x6d, 0x42, 0xc7))
                : (m_colors.is_dark ? QColor(0x4f, 0xd1, 0xc5) : QColor(0x0d, 0x7a, 0x72));
            auto pill_bg = has_solid_selection
                ? with_alpha(m_colors.selection_text, 0.20)
                : with_alpha(mode_accent, m_colors.is_dark ? 0.22 : 0.13);
            auto pill_fg = has_solid_selection ? m_colors.selection_text : mode_accent;
            auto pill_border = has_solid_selection
                ? with_alpha(m_colors.selection_text, 0.34)
                : with_alpha(mode_accent, 0.42);
            draw_pill(is_private ? QStringLiteral("Private") : QStringLiteral("Isolated"), pill_bg, pill_fg, pill_border, 0.0, 9.5);
        };

        // Shelf / Desk folder count pill (and Private / Isolated mode indicator pill).
        if (row_kind == 4 || row_kind == 5) {
            auto bg = has_solid_selection
                ? with_alpha(m_colors.selection_text, 0.18)
                : (row_kind == 5 && is_collapsed ? with_alpha(m_colors.accent, 0.15) : with_alpha(m_colors.text, is_selected ? 0.10 : 0.07));
            auto fg = has_solid_selection ? m_colors.selection_text : (row_kind == 5 && is_collapsed ? m_colors.accent : secondary_color);
            draw_pill(QString::number(descendant_count), bg, fg, Qt::transparent, 20.0, 9.5);
            draw_session_mode_pill();
        }

        // Standalone Private / Isolated Desk tab or Shelf bookmark pill.
        if ((row_kind == 1 || row_kind == 2) && session_mode != BlujayTabTree::FolderMode::Default)
            draw_session_mode_pill();

        // Subtle live accent dot on Shelf favorites that are already active on the Desk.
        if (row_kind == 2 && is_live_on_desk) {
            qreal dot_r = 3.2;
            QPointF dot_center(right_edge - dot_r, pill.center().y());
            painter.setPen(Qt::NoPen);
            painter.setBrush(has_solid_selection ? m_colors.selection_text : m_colors.accent);
            painter.drawEllipse(dot_center, dot_r, dot_r);
            right_edge -= dot_r * 2.0 + 8.0;
        }

        // Desk ephemeral-folder / task count pill when a parent tab has forked children.
        if (row_kind == 1 && descendant_count > 0) {
            auto label = is_collapsed ? QStringLiteral("+%1").arg(descendant_count) : QString::number(descendant_count);
            auto bg = has_solid_selection
                ? with_alpha(m_colors.selection_text, 0.18)
                : (is_collapsed ? with_alpha(m_colors.accent, 0.16) : with_alpha(m_colors.text, is_selected ? 0.10 : 0.07));
            auto fg = has_solid_selection ? m_colors.selection_text : (is_collapsed ? m_colors.accent : secondary_color);
            draw_pill(label, bg, fg, Qt::transparent, 20.0, 9.5);
        }

        // Audio / Mic live badges on the Desk.
        if (audio_state == AUDIO_STATE_PLAYING) {
            auto bg = has_solid_selection ? with_alpha(m_colors.selection_text, 0.18) : with_alpha(m_colors.accent, 0.18);
            auto fg = has_solid_selection ? m_colors.selection_text : m_colors.accent;
            draw_pill(QStringLiteral("♪ Playing"), bg, fg, Qt::transparent, 0.0, 9.5);
        } else if (audio_state == AUDIO_STATE_MUTED) {
            auto bg = has_solid_selection ? with_alpha(m_colors.selection_text, 0.14) : with_alpha(m_colors.text, is_selected ? 0.10 : 0.08);
            draw_pill(QStringLiteral("Muted"), bg, secondary_color, Qt::transparent, 0.0, 9.5);
        }

        if (mic_active) {
            QColor mic_color(235, 92, 92);
            auto bg = has_solid_selection ? with_alpha(m_colors.selection_text, 0.18) : with_alpha(mic_color, 0.18);
            auto fg = has_solid_selection ? m_colors.selection_text : mic_color;
            draw_pill(QStringLiteral("● Mic"), bg, fg, Qt::transparent, 0.0, 9.5);
        }

        if (depth > MAX_VISUAL_TREE_DEPTH) {
            auto bg = has_solid_selection ? with_alpha(m_colors.selection_text, 0.16) : with_alpha(m_colors.text, is_selected ? 0.10 : 0.08);
            draw_pill(QStringLiteral("↳%1").arg(depth), bg, secondary_color, Qt::transparent, 0.0, 6.0);
        }

        // Title filling remaining horizontal space cleanly.
        qreal text_left = badge_rect.right() + 10.0;
        qreal available_w = right_edge - text_left - 4.0;
        if (available_w <= 12.0)
            return;

        auto parent_prefix = index.data(ROW_PARENT_PREFIX_ROLE).toString();
        auto title = index.data(ROW_TITLE_ROLE).toString();
        if (title.isEmpty())
            title = index.data(Qt::DisplayRole).toString();

        QFont prefix_font = option.font;
        prefix_font.setPixelSize(12);
        prefix_font.setWeight(QFont::Normal);
        QFontMetrics prefix_metrics(prefix_font);

        if (!parent_prefix.isEmpty() && available_w > 110.0) {
            auto elided_prefix = prefix_metrics.elidedText(parent_prefix, Qt::ElideRight, qRound(available_w * 0.34));
            int pw = prefix_metrics.horizontalAdvance(elided_prefix);
            painter.setFont(prefix_font);
            painter.setPen(secondary_color);
            painter.drawText(QRectF(text_left, pill.top(), pw + 2.0, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, elided_prefix);
            text_left += pw;
            available_w -= pw;
        }

        QFont title_font = option.font;
        title_font.setPixelSize(13);
        bool emphasize = is_selected || is_current || row_kind == 4 || row_kind == 5;
        title_font.setWeight(emphasize ? QFont::DemiBold : QFont::Medium);
        QFontMetrics title_metrics(title_font);

        auto elided_title = title_metrics.elidedText(title, Qt::ElideRight, qRound(available_w));
        painter.setFont(title_font);
        painter.setPen(primary_color);
        painter.drawText(QRectF(text_left, pill.top(), available_w, pill.height()), Qt::AlignVCenter | Qt::AlignLeft, elided_title);
    }

    int m_left_gutter { 0 };
    int m_editing_row { -1 };
    bool m_is_active_pane { true };
    bool m_is_filtering { false };
    bool m_show_hover_close { false };
    QPoint m_hovered_pos { -1, -1 };
    BlujayOverlayColors m_colors;
};

// Custom QListWidget supporting crisp drag-and-drop across Desk & Shelf with themed insertion lines and folder drop rings.
class BlujayOverlayList final : public QListWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    enum class DropZone : u8 {
        Above,
        Onto,
        Below,
    };

    explicit BlujayOverlayList(BlujayOverlay::Pane pane, QWidget* parent = nullptr)
        : QListWidget(parent)
        , m_pane(pane)
    {
        setFocusPolicy(Qt::NoFocus);
        setUniformItemSizes(false);
        setMouseTracking(true);
        viewport()->setAttribute(Qt::WA_Hover, true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setTextElideMode(Qt::ElideRight);
        setIconSize({ 24, 24 });
        setDragEnabled(true);
        setAcceptDrops(true);
        setDropIndicatorShown(false);
        setDragDropMode(QAbstractItemView::DragDrop);
        setDefaultDropAction(Qt::MoveAction);
        setSelectionMode(QAbstractItemView::SingleSelection);
    }

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
        viewport()->update();
    }

    void set_drag_drop_enabled(bool enabled)
    {
        m_drag_drop_enabled = enabled;
        setDragEnabled(enabled);
        setAcceptDrops(enabled);
        clear_drop_indicator();
    }

    void clear_middle_press()
    {
        m_middle_pressed_row = -1;
    }

    Function<void(QListWidgetItem&, QPoint)> on_item_clicked;
    Function<void(QListWidgetItem&)> on_item_double_clicked;
    Function<void(QListWidgetItem&)> on_item_middle_clicked;
    Function<void(QListWidgetItem&, QPoint)> on_item_context_menu;
    Function<void(QPoint)> on_hover_moved;
    Function<void()> on_empty_clicked;
    Function<void(quintptr dragged_tab_ptr, QListWidgetItem* target, DropZone)> on_desk_drop;
    Function<void(BlujayTabTree::DeskFolderId dragged_folder_id, QListWidgetItem* target, DropZone)> on_desk_folder_drop;
    Function<void(String const& dragged_shelf_id, QListWidgetItem* target, DropZone)> on_shelf_drop;

protected:
    virtual void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            m_left_press_pos = event->position().toPoint();
            m_did_drag = false;
            if (!itemAt(m_left_press_pos) && on_empty_clicked)
                on_empty_clicked();
        } else if (event->button() == Qt::MiddleButton) {
            auto* item = itemAt(event->position().toPoint());
            m_middle_pressed_row = (item && (item->flags() & Qt::ItemIsSelectable)) ? row(item) : -1;
            event->accept();
            return;
        }
        QListWidget::mousePressEvent(event);
    }

    virtual void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::MiddleButton) {
            auto pressed_row = m_middle_pressed_row;
            m_middle_pressed_row = -1;
            auto* item = itemAt(event->position().toPoint());
            if (item && row(item) == pressed_row && (item->flags() & Qt::ItemIsSelectable) && on_item_middle_clicked)
                on_item_middle_clicked(*item);
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && !m_did_drag) {
            auto pos = event->position().toPoint();
            if (auto* item = itemAt(pos); item && (item->flags() & Qt::ItemIsSelectable) && on_item_clicked) {
                QListWidget::mouseReleaseEvent(event);
                on_item_clicked(*item, pos);
                return;
            }
        }
        QListWidget::mouseReleaseEvent(event);
    }

    virtual void mouseMoveEvent(QMouseEvent* event) override
    {
        if (on_hover_moved)
            on_hover_moved(event->position().toPoint());
        QListWidget::mouseMoveEvent(event);
    }

    virtual void leaveEvent(QEvent* event) override
    {
        if (on_hover_moved)
            on_hover_moved({ -1, -1 });
        QListWidget::leaveEvent(event);
    }

    virtual void contextMenuEvent(QContextMenuEvent* event) override
    {
        auto* item = itemAt(event->pos());
        if (item && (item->flags() & Qt::ItemIsSelectable) && on_item_context_menu) {
            on_item_context_menu(*item, event->globalPos());
            event->accept();
            return;
        }
        QListWidget::contextMenuEvent(event);
    }

    virtual void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            auto* item = itemAt(event->position().toPoint());
            if (item && (item->flags() & Qt::ItemIsSelectable) && on_item_double_clicked) {
                on_item_double_clicked(*item);
                event->accept();
                return;
            }
        }
        QListWidget::mouseDoubleClickEvent(event);
    }

    virtual void startDrag(Qt::DropActions) override
    {
        if (!m_drag_drop_enabled)
            return;
        auto* item = currentItem();
        if (!item || !(item->flags() & Qt::ItemIsSelectable))
            return;

        int kind = item->data(ROW_KIND_ROLE).toInt();
        auto* mime = new QMimeData;
        if (m_pane == BlujayOverlay::Pane::Desk && kind == 1 && item->data(ROW_TAB_PTR_ROLE).isValid()) {
            mime->setData(MIME_DESK_TAB, QByteArray::number(item->data(ROW_TAB_PTR_ROLE).toULongLong()));
        } else if (m_pane == BlujayOverlay::Pane::Desk && kind == 5 && item->data(ROW_DESK_FOLDER_ID_ROLE).isValid()) {
            mime->setData(MIME_DESK_FOLDER, QByteArray::number(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()));
        } else if (m_pane == BlujayOverlay::Pane::Shelf && (kind == 2 || kind == 4)) {
            auto shelf_id = item->data(ROW_SHELF_ID_ROLE).toString();
            if (shelf_id.isEmpty()) {
                delete mime;
                return;
            }
            mime->setData(MIME_SHELF_ITEM, shelf_id.toUtf8());
        } else {
            delete mime;
            return;
        }

        m_did_drag = true;

        // Render a clean translucent floating pill preview for the dragged row.
        auto label = item->data(ROW_TITLE_ROLE).toString();
        if (label.isEmpty())
            label = item->text();
        QFont drag_font = font();
        drag_font.setPixelSize(13);
        drag_font.setWeight(QFont::DemiBold);
        QFontMetrics fm(drag_font);
        auto elided = fm.elidedText(label, Qt::ElideRight, 240);
        QSize pill_size(fm.horizontalAdvance(elided) + 28, 32);
        QPixmap preview(pill_size * devicePixelRatioF());
        preview.setDevicePixelRatio(devicePixelRatioF());
        preview.fill(Qt::transparent);
        {
            QPainter p(&preview);
            p.setRenderHint(QPainter::Antialiasing);
            auto bg = m_colors.selection.isValid() ? with_alpha(m_colors.selection, 0.92) : QColor(60, 120, 220, 230);
            auto fg = m_colors.selection_text.isValid() ? m_colors.selection_text : QColor(Qt::white);
            if (m_colors.selection_border.isValid()) {
                p.setPen(QPen(m_colors.selection_border, 1.0));
                p.setBrush(bg);
                p.drawRoundedRect(QRectF(0.5, 0.5, pill_size.width() - 1.0, pill_size.height() - 1.0), 9.0, 9.0);
            } else {
                p.setPen(Qt::NoPen);
                p.setBrush(bg);
                p.drawRoundedRect(QRectF(0, 0, pill_size.width(), pill_size.height()), 9.0, 9.0);
            }
            p.setFont(drag_font);
            p.setPen(fg);
            p.drawText(QRect(14, 0, pill_size.width() - 28, pill_size.height()), Qt::AlignVCenter | Qt::AlignLeft, elided);
        }

        auto* drag = new QDrag(this);
        drag->setMimeData(mime);
        drag->setPixmap(preview);
        drag->setHotSpot(QPoint(16, pill_size.height() / 2));
        drag->exec(Qt::MoveAction | Qt::CopyAction, Qt::MoveAction);
    }

    virtual void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (can_accept_mime(event->mimeData())) {
            update_drop_target(event->position().toPoint(), event->mimeData());
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    virtual void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (can_accept_mime(event->mimeData())) {
            update_drop_target(event->position().toPoint(), event->mimeData());
            event->acceptProposedAction();
            return;
        }
        clear_drop_indicator();
        event->ignore();
    }

    virtual void dragLeaveEvent(QDragLeaveEvent* event) override
    {
        clear_drop_indicator();
        QListWidget::dragLeaveEvent(event);
    }

    virtual void dropEvent(QDropEvent* event) override
    {
        if (!can_accept_mime(event->mimeData())) {
            clear_drop_indicator();
            event->ignore();
            return;
        }

        update_drop_target(event->position().toPoint(), event->mimeData());
        auto* target = (m_drop_row >= 0 && m_drop_row < count()) ? item(m_drop_row) : nullptr;
        auto zone = m_drop_zone;
        clear_drop_indicator();

        auto const* mime = event->mimeData();
        if (mime->hasFormat(MIME_DESK_TAB)) {
            bool ok = false;
            auto tab_ptr = static_cast<quintptr>(mime->data(MIME_DESK_TAB).toULongLong(&ok));
            if (ok && tab_ptr != 0 && on_desk_drop)
                on_desk_drop(tab_ptr, target, zone);
            event->acceptProposedAction();
            return;
        }
        if (mime->hasFormat(MIME_DESK_FOLDER)) {
            bool ok = false;
            auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(mime->data(MIME_DESK_FOLDER).toULongLong(&ok));
            if (ok && folder_id != 0 && on_desk_folder_drop)
                on_desk_folder_drop(folder_id, target, zone);
            event->acceptProposedAction();
            return;
        }
        if (mime->hasFormat(MIME_SHELF_ITEM)) {
            auto shelf_id = ak_string_from_qstring(QString::fromUtf8(mime->data(MIME_SHELF_ITEM)));
            if (!shelf_id.is_empty() && on_shelf_drop)
                on_shelf_drop(shelf_id, target, zone);
            event->acceptProposedAction();
            return;
        }
        event->ignore();
    }

    virtual void paintEvent(QPaintEvent* event) override
    {
        QListWidget::paintEvent(event);
        if (!m_has_drop_target)
            return;

        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        auto accent = m_colors.accent.isValid() ? m_colors.accent : palette().color(QPalette::Highlight);

        int gutter = m_pane == BlujayOverlay::Pane::Shelf ? LEFT_NUMBER_GUTTER_PX : DESK_LEFT_GUTTER_PX;

        if (m_drop_row >= 0 && m_drop_row < count()) {
            auto* target = item(m_drop_row);
            auto rect = visualItemRect(target);
            int depth = qMin(target->data(ROW_DEPTH_ROLE).toInt(), MAX_VISUAL_TREE_DEPTH);
            int left = rect.left() + gutter + depth * TREE_INDENT_PX;
            int right = rect.right() - 6;

            if (m_drop_zone == DropZone::Onto) {
                QRectF ring(left + 1.0, rect.top() + 2.5, max(16, right - left), rect.height() - 5.0);
                painter.setPen(QPen(accent, 2.0));
                painter.setBrush(with_alpha(accent, 0.14));
                painter.drawRoundedRect(ring, 9.0, 9.0);
            } else {
                qreal y = (m_drop_zone == DropZone::Above) ? (rect.top() + 1.0) : (rect.bottom() - 1.0);
                painter.setPen(QPen(accent, 2.0));
                painter.drawLine(QPointF(left + 6.0, y), QPointF(right, y));
                painter.setPen(Qt::NoPen);
                painter.setBrush(accent);
                painter.drawEllipse(QPointF(left + 3.0, y), 3.5, 3.5);
            }
        } else {
            // Dropping in empty space below the last item: draw indicator under the last item (or near top if empty).
            qreal y = 10.0;
            for (int i = count() - 1; i >= 0; --i) {
                auto* candidate = item(i);
                if (candidate->flags() & Qt::ItemIsSelectable) {
                    y = visualItemRect(candidate).bottom() + 2.0;
                    break;
                }
            }
            int left = gutter + 4;
            int right = viewport()->width() - 10;
            painter.setPen(QPen(accent, 2.0));
            painter.drawLine(QPointF(left + 6.0, y), QPointF(right, y));
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawEllipse(QPointF(left + 3.0, y), 3.5, 3.5);
        }
    }

private:
    bool can_accept_mime(QMimeData const* mime) const
    {
        if (!m_drag_drop_enabled || !mime)
            return false;
        if (m_pane == BlujayOverlay::Pane::Shelf)
            return mime->hasFormat(MIME_SHELF_ITEM) || mime->hasFormat(MIME_DESK_TAB) || mime->hasFormat(MIME_DESK_FOLDER);
        return mime->hasFormat(MIME_DESK_TAB) || mime->hasFormat(MIME_DESK_FOLDER);
    }

    void update_drop_target(QPoint pos, QMimeData const*)
    {
        m_has_drop_target = true;
        auto* target = itemAt(pos);
        if (!target || !(target->flags() & Qt::ItemIsSelectable)) {
            m_drop_row = -1;
            m_drop_zone = DropZone::Below;
            viewport()->update();
            return;
        }

        m_drop_row = row(target);
        auto rect = visualItemRect(target);
        qreal rel_y = rect.height() > 0 ? static_cast<qreal>(pos.y() - rect.top()) / rect.height() : 0.5;
        int target_kind = target->data(ROW_KIND_ROLE).toInt();

        // Shelf folders, Desk folders, and Desk tabs accept "Onto" drops in the middle 50%.
        bool allows_onto = (m_pane == BlujayOverlay::Pane::Shelf && target_kind == 4)
            || (m_pane == BlujayOverlay::Pane::Desk && (target_kind == 1 || target_kind == 5));
        if (allows_onto) {
            if (rel_y < 0.25)
                m_drop_zone = DropZone::Above;
            else if (rel_y > 0.75)
                m_drop_zone = DropZone::Below;
            else
                m_drop_zone = DropZone::Onto;
        } else {
            m_drop_zone = rel_y < 0.5 ? DropZone::Above : DropZone::Below;
        }
        viewport()->update();
    }

    void clear_drop_indicator()
    {
        if (!m_has_drop_target)
            return;
        m_has_drop_target = false;
        m_drop_row = -1;
        viewport()->update();
    }

    BlujayOverlay::Pane m_pane;
    BlujayOverlayColors m_colors;
    bool m_drag_drop_enabled { true };
    bool m_did_drag { false };
    QPoint m_left_press_pos;
    int m_middle_pressed_row { -1 };
    bool m_has_drop_target { false };
    int m_drop_row { -1 };
    DropZone m_drop_zone { DropZone::Below };
};

static ByteString tab_tree_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayTabTree.json"sv).string();
}

static ByteString shelf_state_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayShelfState.json"sv).string();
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

bool BlujayOverlay::should_open_for_context_menu(WebView::ContextMenuRequest const& request, Qt::CursorShape cursor_shape)
{
    if (cursor_shape != Qt::ArrowCursor)
        return false;
    if (request.kind != WebView::ContextMenuKind::Page || request.link_navigation.has_value())
        return false;
    if (request.is_editable || request.is_interactive || request.selected_text.has_value())
        return false;
    return true;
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

static QIcon icon_from_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    QPixmap pixmap;
    if (!pixmap.loadFromData(png->data(), png->size(), "PNG"))
        return {};
    return QIcon { pixmap };
}

BlujayOverlay::SharedState& BlujayOverlay::shared_desk_state()
{
    static SharedState* state = new SharedState();
    return *state;
}

BlujayOverlay::BlujayOverlay(BrowserWindow& window)
    : QWidget(&window)
    , WebView::SettingsObserver(Application::settings())
    , BookmarkStoreObserver(Application::bookmark_store())
    , m_window(window)
    , m_owned_shared_state((window.is_private() == WebView::IsPrivate::No && window.is_popup_window() == BrowserWindow::IsPopupWindow::No) ? OwnPtr<SharedState> {} : make<SharedState>())
    , m_shared(m_owned_shared_state ? *m_owned_shared_state : shared_desk_state())
    , m_tab_tree_persist_is_pending(m_shared.tab_tree_persist_is_pending)
    , m_recent_tabs(m_shared.recent_tabs)
    , m_activation_history(m_shared.activation_history)
    , m_tab_tree(m_shared.tab_tree)
    , m_closed_tab_parents(m_shared.closed_tab_parents)
    , m_undo_stack(m_shared.undo_stack)
    , m_suppress_single_tab_undo_capture(m_shared.suppress_single_tab_undo_capture)
    , m_is_restoring_undo(m_shared.is_restoring_undo)
    , m_collapsed_shelf_folders(m_shared.collapsed_shelf_folders)
    , m_shelf_folder_sessions(m_shared.shelf_folder_sessions)
    , m_next_private_session_counter(m_shared.next_private_session_counter)
    , m_backdrop(*this, m_window)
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
    setFocusPolicy(Qt::StrongFocus);
    hide();

    if (!m_shared.shelf_state_loaded) {
        m_shared.shelf_state_loaded = true;
        load_shelf_state();
    }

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

    auto* location_edit = new BlujayLocationEdit(top_inner);
    location_edit->on_paste = [this](QString const& text) {
        return try_import_pasted_markdown(text, false);
    };
    m_location = location_edit;
    m_location->setObjectName("BlujayLocation");
#if defined(AK_OS_MACOS)
    m_location->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
    m_location->setPlaceholderText(tr("Search Desk & Shelf, or enter address"));
    m_location->setClearButtonEnabled(false);
    m_location->installEventFilter(this);
    top_row->addWidget(m_location, 1);

    m_new_tab_button = make_button(top_inner, QStringLiteral("+"), tr("New tab (T)"));
    m_new_tab_button->setObjectName("BlujayNavButton");
    m_new_tab_button->setFixedSize(36, 36);
    m_new_tab_button->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_new_tab_button, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
        if (m_mode == Mode::Switcher)
            return;
        auto* menu = create_overlay_menu();
        connect(menu->addAction(tr("New Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false);
        });
        connect(menu->addAction(tr("New Isolated Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Isolated);
        });
        connect(menu->addAction(tr("New Private Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Private);
        });
        menu->popup(m_new_tab_button->mapToGlobal(pos));
    });
    top_row->addWidget(m_new_tab_button);

    layout->addWidget(m_top_band);

    m_top_divider = new QWidget(this);
    m_top_divider->setFixedHeight(1);
    layout->addWidget(m_top_divider);

    // Center split canvas: optional New Folder bar on top, then Desk (left) | Shelf (right), aligned to centered max width.
    auto* center_band = new QWidget(this);
    auto* center_inner = make_centered_band(center_band, 24, 10, 10);
    center_inner->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* center_vbox = new QVBoxLayout(center_inner);
    center_vbox->setContentsMargins(0, 0, 0, 0);
    center_vbox->setSpacing(10);

    // Inline editor bar for creating Desk or Shelf folders with an integrated Normal / Isolated / Private selector.
    m_inline_edit_bar = new QWidget(center_inner);
    m_inline_edit_bar->setObjectName("BlujayInlineEditBar");
    auto* inline_layout = new QHBoxLayout(m_inline_edit_bar);
    inline_layout->setContentsMargins(10, 6, 10, 6);
    inline_layout->setSpacing(8);
    m_inline_edit_label = new QLabel(m_inline_edit_bar);
    m_inline_edit_label->setObjectName("BlujayInlineEditLabel");
    m_inline_edit = new QLineEdit(m_inline_edit_bar);
    m_inline_edit->setObjectName("BlujayInlineEdit");
    m_inline_edit->installEventFilter(this);
    inline_layout->addWidget(m_inline_edit_label);
    inline_layout->addWidget(m_inline_edit, 1);

    auto make_mode_button = [&](QString const& label, BlujayTabTree::FolderMode mode) -> QToolButton* {
        auto* button = new QToolButton(m_inline_edit_bar);
        button->setObjectName("BlujayModeChip");
        button->setText(label);
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        connect(button, &QToolButton::clicked, this, [this, mode] {
            set_inline_edit_mode(mode);
            m_inline_edit->setFocus(Qt::OtherFocusReason);
        });
        inline_layout->addWidget(button);
        return button;
    };
    m_inline_mode_normal = make_mode_button(tr("Normal"), BlujayTabTree::FolderMode::Default);
    m_inline_mode_isolated = make_mode_button(tr("Isolated"), BlujayTabTree::FolderMode::Isolated);
    m_inline_mode_private = make_mode_button(tr("Private"), BlujayTabTree::FolderMode::Private);
    m_inline_edit_bar->hide();
    center_vbox->addWidget(m_inline_edit_bar);

    auto* split_layout = new QHBoxLayout();
    split_layout->setContentsMargins(0, 0, 0, 0);
    split_layout->setSpacing(18);
    center_vbox->addLayout(split_layout, 1);

    // Left column: DESK
    m_desk_column = new QWidget(center_inner);
    m_desk_column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* desk_layout = new QVBoxLayout(m_desk_column);
    desk_layout->setContentsMargins(0, 0, 0, 0);
    desk_layout->setSpacing(6);

    m_desk_header = new PaneHeaderWidget(tr("Desk"), DESK_LEFT_GUTTER_PX, m_desk_column);
    m_desk_header->on_clicked = [this] { set_active_pane(Pane::Desk); };
    m_desk_header->on_back_clicked = [this] { step_out_to_folder({}); };
    m_desk_header->on_ancestor_clicked = [this](BlujayTabTree::DeskFolderId ancestor_id) { step_out_to_folder(ancestor_id); };
    m_desk_header->on_scope_clicked = [this] {
        if (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id))
            return;
        auto rect_in_header = m_desk_header->scope_edit_rect();
        if (!rect_in_header.isValid())
            return;
        m_inline_edit_desk_folder_id = *m_task_scope_folder_id;
        QRect target_rect(m_desk_header->mapTo(this, rect_in_header.topLeft()), rect_in_header.size());
        m_desk_header->set_editing_scope(true);
        start_in_place_edit(InlineEditKind::RenameDeskFolder, target_rect, display_title_for_desk_folder(*m_task_scope_folder_id));
    };
    m_desk_header->on_action_clicked = [this] {
        start_new_folder_edit(Pane::Desk);
    };
    m_desk_header->on_context_menu = [this](QPoint global_pos) { show_header_context_menu(Pane::Desk, global_pos); };
    desk_layout->addWidget(m_desk_header);

    m_desk_rows = new BlujayOverlayList(Pane::Desk, m_desk_column);
    m_desk_rows->setObjectName("BlujayRows");
    m_desk_delegate = new OverlayRowDelegate(DESK_LEFT_GUTTER_PX, m_desk_rows);
    m_desk_delegate->set_show_hover_close(true);
    m_desk_rows->setItemDelegate(m_desk_delegate);
    desk_layout->addWidget(m_desk_rows, 1);

    split_layout->addWidget(m_desk_column, 11);

    // Center hairline divider between Desk and Shelf.
    m_center_divider = new QWidget(center_inner);
    m_center_divider->setFixedWidth(1);
    split_layout->addWidget(m_center_divider);

    // Right column: SHELF
    m_shelf_column = new QWidget(center_inner);
    m_shelf_column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* shelf_layout = new QVBoxLayout(m_shelf_column);
    shelf_layout->setContentsMargins(0, 0, 0, 0);
    shelf_layout->setSpacing(6);

    m_shelf_header = new PaneHeaderWidget(tr("Shelf"), LEFT_NUMBER_GUTTER_PX, m_shelf_column);
    m_shelf_header->on_clicked = [this] { set_active_pane(Pane::Shelf); };
    m_shelf_header->on_action_clicked = [this] {
        start_new_folder_edit(Pane::Shelf);
    };
    m_shelf_header->on_context_menu = [this](QPoint global_pos) { show_header_context_menu(Pane::Shelf, global_pos); };
    shelf_layout->addWidget(m_shelf_header);

    m_shelf_rows = new BlujayOverlayList(Pane::Shelf, m_shelf_column);
    m_shelf_rows->setObjectName("BlujayRows");
    m_shelf_delegate = new OverlayRowDelegate(LEFT_NUMBER_GUTTER_PX, m_shelf_rows);
    m_shelf_rows->setItemDelegate(m_shelf_delegate);
    shelf_layout->addWidget(m_shelf_rows, 1);

    split_layout->addWidget(m_shelf_column, 9);

    layout->addWidget(center_band, 1);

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
    auto* history_button = make_button(bottom_inner, tr("History"), tr("about:history (H)"));
    auto* downloads_button = make_button(bottom_inner, tr("Downloads"), tr("about:downloads (J)"));
    auto* bookmarks_button = make_button(bottom_inner, tr("Library"), tr("about:bookmarks"));
    auto* settings_button = make_button(bottom_inner, tr("Settings"), tr("about:settings (,)"));
    for (auto* button : { history_button, downloads_button, bookmarks_button, settings_button }) {
        button->setObjectName("BlujayFooterButton");
        bottom_row->addWidget(button);
    }
    layout->addWidget(m_bottom_band);

    // Floating in-place rename editor positioned directly over the renamed Desk/Shelf row or task title.
    m_in_place_edit = new QLineEdit(this);
    m_in_place_edit->setObjectName("BlujayInPlaceEdit");
#if defined(AK_OS_MACOS)
    m_in_place_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
    m_in_place_edit->installEventFilter(this);
    m_in_place_edit->hide();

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
    connect(m_new_tab_button, &QToolButton::clicked, this, [this] {
        set_active_pane(Pane::Desk, false);
        start_editing(Mode::NewTab, false);
    });
    connect(history_button, &QToolButton::clicked, this, [this] { open_page("about:history"sv); });
    connect(downloads_button, &QToolButton::clicked, this, [this] { open_page("about:downloads"sv); });
    connect(bookmarks_button, &QToolButton::clicked, this, [this] { open_page("about:bookmarks"sv); });
    connect(settings_button, &QToolButton::clicked, this, [this] { open_page("about:settings"sv); });

    connect(m_location, &QLineEdit::textEdited, this, [this] {
        if (m_pending_pasted_url.has_value() && m_location->text().trimmed() != qstring_from_ak_string(m_pending_pasted_url->serialize()))
            clear_pending_pasted_link();
        rebuild_rows();
        query_history();
    });
    m_autocomplete = make<WebView::Autocomplete>(Application::the(), m_window.is_private());
    m_autocomplete->on_autocomplete_query_complete = [this](auto query_id, auto suggestions, auto) {
        did_receive_history(query_id, AK::move(suggestions), true);
    };
    m_private_autocomplete = make<WebView::Autocomplete>(Application::the(), WebView::IsPrivate::Yes);
    m_private_autocomplete->on_autocomplete_query_complete = [this](auto query_id, auto suggestions, auto) {
        did_receive_history(query_id, AK::move(suggestions), true);
    };

    // Wire Desk list callbacks.
    m_desk_rows->on_empty_clicked = [this] {
        if (m_inline_edit_kind != InlineEditKind::None)
            commit_inline_edit();
        set_active_pane(Pane::Desk, false);
    };
    m_desk_rows->on_item_clicked = [this](QListWidgetItem& item, QPoint pos) { handle_item_clicked(Pane::Desk, item, pos); };
    m_desk_rows->on_item_double_clicked = [this](QListWidgetItem& item) { handle_item_double_clicked(Pane::Desk, item); };
    m_desk_rows->on_item_middle_clicked = [this](QListWidgetItem& item) { handle_middle_click(Pane::Desk, item); };
    m_desk_rows->on_item_context_menu = [this](QListWidgetItem& item, QPoint global_pos) { show_row_context_menu(Pane::Desk, item, global_pos); };
    m_desk_rows->on_hover_moved = [this](QPoint pos) {
        m_desk_delegate->set_hovered_pos(pos);
        m_desk_rows->viewport()->update();
    };
    m_desk_rows->on_desk_drop = [this](quintptr tab_ptr, QListWidgetItem* target, BlujayOverlayList::DropZone zone) {
        handle_desk_drop_on_desk(tab_ptr, target, static_cast<DropPlacement>(zone));
    };
    m_desk_rows->on_desk_folder_drop = [this](BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target, BlujayOverlayList::DropZone zone) {
        handle_desk_folder_drop_on_desk(folder_id, target, static_cast<DropPlacement>(zone));
    };

    // Wire Shelf list callbacks.
    m_shelf_rows->on_empty_clicked = [this] {
        if (m_inline_edit_kind != InlineEditKind::None)
            commit_inline_edit();
        set_active_pane(Pane::Shelf, false);
    };
    m_shelf_rows->on_item_clicked = [this](QListWidgetItem& item, QPoint pos) { handle_item_clicked(Pane::Shelf, item, pos); };
    m_shelf_rows->on_item_double_clicked = [this](QListWidgetItem& item) { handle_item_double_clicked(Pane::Shelf, item); };
    m_shelf_rows->on_item_middle_clicked = [this](QListWidgetItem& item) { handle_middle_click(Pane::Shelf, item); };
    m_shelf_rows->on_item_context_menu = [this](QListWidgetItem& item, QPoint global_pos) { show_row_context_menu(Pane::Shelf, item, global_pos); };
    m_shelf_rows->on_desk_drop = [this](quintptr tab_ptr, QListWidgetItem* target, BlujayOverlayList::DropZone zone) {
        handle_desk_drop_on_shelf(tab_ptr, target, static_cast<DropPlacement>(zone));
    };
    m_shelf_rows->on_desk_folder_drop = [this](BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target, BlujayOverlayList::DropZone zone) {
        handle_desk_folder_drop_on_shelf(folder_id, target, static_cast<DropPlacement>(zone));
    };
    m_shelf_rows->on_shelf_drop = [this](String const& dragged_id, QListWidgetItem* target, BlujayOverlayList::DropZone zone) {
        handle_shelf_drop_on_shelf(dragged_id, target, static_cast<DropPlacement>(zone));
    };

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
    m_toast_timer->setInterval(1000);
    connect(m_toast_timer, &QTimer::timeout, this, [this] { hide_toast(); });

    apply_theme();
#if defined(AK_OS_LINUX)
    connect(&BlujayOmarchyThemeWatcher::the(), &BlujayOmarchyThemeWatcher::changed, this, [this] { apply_theme(); });
#endif

#if !defined(AK_OS_MACOS)
    m_ctrl_tap_timer = new QTimer(this);
    m_ctrl_tap_timer->setSingleShot(true);
    m_ctrl_tap_timer->setInterval(CTRL_TAP_SETTLE_MS);
    connect(m_ctrl_tap_timer, &QTimer::timeout, this, [this] { toggle(); });
#endif

    // NB: The filter sees every key before the focused widget or a shortcut does, so the page never gets the toggle key.
    qApp->installEventFilter(this);
}

BlujayOverlay::~BlujayOverlay()
{
    qApp->removeEventFilter(this);
}

BlujayOverlayList* BlujayOverlay::active_list() const
{
    return list_for_pane(m_active_pane);
}

BlujayOverlayList* BlujayOverlay::list_for_pane(Pane pane) const
{
    return pane == Pane::Desk ? m_desk_rows : m_shelf_rows;
}

void BlujayOverlay::set_active_pane(Pane pane, bool ensure_selection)
{
    if (m_mode == Mode::Switcher)
        pane = Pane::Desk;
    m_active_pane = pane;
    m_desk_delegate->set_active_pane(m_active_pane == Pane::Desk);
    m_shelf_delegate->set_active_pane(m_active_pane == Pane::Shelf);
    update_pane_headers();

    if (ensure_selection) {
        auto* list = active_list();
        if (!list->currentItem() || !(list->currentItem()->flags() & Qt::ItemIsSelectable)) {
            list->setCurrentRow(-1);
            move_selection(1);
        } else {
            sync_location_to_selection();
        }
    }

    m_desk_rows->viewport()->update();
    m_shelf_rows->viewport()->update();
    update_hint();
}

void BlujayOverlay::switch_pane()
{
    if (m_mode == Mode::Switcher)
        return;
    set_active_pane(m_active_pane == Pane::Desk ? Pane::Shelf : Pane::Desk, true);
}

BlujayTabTree::FolderMode BlujayOverlay::mode_of_tab(Tab const* tab)
{
    if (!tab)
        return BlujayTabTree::FolderMode::Default;
    if (tab->is_private() == WebView::IsPrivate::Yes)
        return BlujayTabTree::FolderMode::Private;
    if (tab->session_key().has_value() && !tab->session_key()->is_empty())
        return BlujayTabTree::FolderMode::Isolated;
    return BlujayTabTree::FolderMode::Default;
}

bool BlujayOverlay::is_in_private_scope() const
{
    return scoped_folder_mode() == BlujayTabTree::FolderMode::Private;
}

bool BlujayOverlay::is_in_isolated_scope() const
{
    return scoped_folder_mode() == BlujayTabTree::FolderMode::Isolated;
}

BlujayTabTree::FolderMode BlujayOverlay::scoped_folder_mode() const
{
    if (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id))
        return BlujayTabTree::FolderMode::Default;
    return m_tab_tree.folder_mode(*m_task_scope_folder_id);
}

bool BlujayOverlay::is_private_context() const
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || is_in_private_scope())
        return true;
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private)
        return true;
    if ((m_inline_edit_kind == InlineEditKind::NewDeskFolder || m_inline_edit_kind == InlineEditKind::NewShelfFolder)
        && m_inline_edit_mode == BlujayTabTree::FolderMode::Private) {
        return true;
    }
    if (m_inline_edit_kind == InlineEditKind::NewDeskFolder
        && m_inline_edit_desk_parent_folder_id.has_value()
        && m_tab_tree.is_folder_private(*m_inline_edit_desk_parent_folder_id)) {
        return true;
    }
    if (m_edit_target_tab && m_edit_target_tab->is_private() == WebView::IsPrivate::Yes)
        return true;
    if (m_mode == Mode::CurrentTab && m_tab_under_overlay && m_tab_under_overlay->is_private() == WebView::IsPrivate::Yes)
        return true;
    return false;
}

Optional<String> BlujayOverlay::scoped_folder_session_key() const
{
    if (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id))
        return {};
    return m_tab_tree.folder_session_key(*m_task_scope_folder_id);
}

String BlujayOverlay::next_private_session_key()
{
    return MUST(String::formatted("blujay-private-{}-{}", reinterpret_cast<uintptr_t>(this), ++m_next_private_session_counter));
}

String BlujayOverlay::next_isolated_container_id()
{
    u8 bytes[12];
    fill_with_random(bytes);
    return MUST(String::formatted("isolated-{}", encode_hex(bytes)));
}

void BlujayOverlay::set_task_scope_folder(Optional<BlujayTabTree::DeskFolderId> folder_id)
{
    if (folder_id.has_value() && !m_tab_tree.has_folder(*folder_id))
        folder_id.clear();
    m_task_scope_folder_id = folder_id;
    apply_theme();
    if (m_desk_header)
        m_desk_header->set_scope_mode(scoped_folder_mode());
}

BlujayOverlay::ShelfFolderSession BlujayOverlay::shelf_folder_session(String const& folder_id) const
{
    return shelf_item_session(folder_id);
}

BlujayOverlay::ShelfFolderSession BlujayOverlay::shelf_item_session(String const& item_id) const
{
    if (item_id.is_empty() || m_shelf_folder_sessions.is_empty())
        return {};
    if (auto direct = m_shelf_folder_sessions.get(item_id); direct.has_value() && direct->mode != BlujayTabTree::FolderMode::Default)
        return *direct;

    auto walk = [&](auto& self, Vector<BookmarkItem> const& items, ShelfFolderSession inherited) -> Optional<ShelfFolderSession> {
        for (auto const& entry : items) {
            auto current = inherited;
            if (entry.is_folder()) {
                if (auto own = m_shelf_folder_sessions.get(entry.id); own.has_value() && own->mode != BlujayTabTree::FolderMode::Default)
                    current = *own;
            }
            if (entry.id == item_id)
                return current;
            if (entry.is_folder()) {
                if (auto found = self(self, entry.folder().children, current); found.has_value())
                    return found;
            }
        }
        return {};
    };
    return walk(walk, Application::bookmark_store().root_items(), {}).value_or(ShelfFolderSession {});
}

void BlujayOverlay::set_shelf_item_mode(String const& item_id, BlujayTabTree::FolderMode mode, bool is_folder)
{
    if (item_id.is_empty())
        return;
    if (mode == BlujayTabTree::FolderMode::Default) {
        m_shelf_folder_sessions.remove(item_id);
    } else if (mode == BlujayTabTree::FolderMode::Private) {
        m_shelf_folder_sessions.set(item_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
    } else {
        auto existing = m_shelf_folder_sessions.get(item_id);
        auto container_id = (existing.has_value() && existing->container_id.has_value() && !existing->container_id->is_empty())
            ? *existing->container_id
            : next_isolated_container_id();
        m_shelf_folder_sessions.set(item_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
    }
    persist_shelf_state();
    rebuild_rows_keeping_current_item();
    if (mode == BlujayTabTree::FolderMode::Private)
        show_toast(is_folder ? tr("Shelf folder set to Private") : tr("Shelf item set to Private"));
    else if (mode == BlujayTabTree::FolderMode::Isolated)
        show_toast(is_folder ? tr("Shelf folder set to Isolated") : tr("Shelf item set to Isolated"));
    else
        show_toast(is_folder ? tr("Shelf folder set to Normal") : tr("Shelf item set to Normal"));
}

WebView::Autocomplete& BlujayOverlay::active_autocomplete()
{
    return is_private_context() ? *m_private_autocomplete : *m_autocomplete;
}

bool BlujayOverlay::shares_desk() const
{
    return !m_owned_shared_state;
}

Vector<BrowserWindow*> BlujayOverlay::desk_windows() const
{
    Vector<BrowserWindow*> windows;
    if (!m_window.is_closing())
        windows.append(&m_window);
    if (!shares_desk())
        return windows;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* window = as_if<BrowserWindow>(widget);
        if (!window || window == &m_window || window->is_closing())
            continue;
        if (window->is_private() == WebView::IsPrivate::Yes || window->is_popup_window() == BrowserWindow::IsPopupWindow::Yes)
            continue;
        windows.append(window);
    }
    return windows;
}

bool BlujayOverlay::is_live_desk_tab(Tab const* tab) const
{
    if (!tab)
        return false;
    auto* owner = tab->browser_window();
    if (!owner || owner->is_closing())
        return false;
    if (!shares_desk() && owner != &m_window)
        return false;
    if (shares_desk() && (owner->is_private() == WebView::IsPrivate::Yes || owner->is_popup_window() == BrowserWindow::IsPopupWindow::Yes))
        return false;
    return owner->tab_index(const_cast<Tab*>(tab)) >= 0;
}

bool BlujayOverlay::is_tab_visible_in_other_window(Tab const* tab) const
{
    if (!tab || !shares_desk())
        return false;
    auto* owner = tab->browser_window();
    return owner && owner != &m_window && !owner->is_closing() && owner->current_tab() == tab;
}

Tab* BlujayOverlay::tab_from_pointer_value(quintptr ptr_value) const
{
    if (ptr_value == 0)
        return nullptr;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i); tab && reinterpret_cast<quintptr>(tab) == ptr_value)
                return tab;
        }
    }
    return nullptr;
}

Tab* BlujayOverlay::tab_from_item(QListWidgetItem const* item) const
{
    if (!item || !item->data(ROW_TAB_PTR_ROLE).isValid())
        return nullptr;
    return tab_from_pointer_value(static_cast<quintptr>(item->data(ROW_TAB_PTR_ROLE).toULongLong()));
}

bool BlujayOverlay::is_untouched_blank_tab(Tab const* tab) const
{
    if (!tab)
        return false;
    if (tab->is_private() == WebView::IsPrivate::Yes || (tab->session_key().has_value() && !tab->session_key()->is_empty()))
        return false;
    if (!is_blank(tab->url()))
        return false;
    if (tab->is_loaded() && (tab->view().can_navigate_back() || tab->view().can_navigate_forward()))
        return false;
    auto* mutable_tab = const_cast<Tab*>(tab);
    if (m_tab_tree.has_children(mutable_tab) || m_tab_tree.parent_of(mutable_tab) || m_tab_tree.folder_of(mutable_tab).has_value())
        return false;
    if (m_tab_tree.custom_title(mutable_tab).has_value())
        return false;
    return true;
}

void BlujayOverlay::cleanup_untouched_blank_placeholder(Tab* placeholder)
{
    if (!placeholder || placeholder->browser_window() != &m_window)
        return;
    if (m_window.tab_count() <= 1 || !is_untouched_blank_tab(placeholder))
        return;
    auto idx = m_window.tab_index(placeholder);
    if (idx < 0)
        return;
    TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
    m_window.close_tab_without_keeping_it(idx);
}

void BlujayOverlay::activate_desk_tab(Tab* tab)
{
    if (!is_live_desk_tab(tab))
        return;

    auto* source_window = tab->browser_window();
    if (!source_window)
        return;

    if (source_window == &m_window) {
        m_window.tab_widget().set_current_tab(tab);
        notify_desk_changed();
        return;
    }

    QPointer<Tab> previous_tab = m_window.current_tab();
    bool const had_single_blank_placeholder = (m_window.tab_count() == 1 && previous_tab && previous_tab != tab && is_untouched_blank_tab(previous_tab));
    bool const was_visible_in_source = (source_window->current_tab() == tab);

    if (was_visible_in_source && (source_window->tab_count() == 1 || (!had_single_blank_placeholder && previous_tab && previous_tab != tab && previous_tab->browser_window() == &m_window))) {
        source_window->transfer_tab_to_viewport(*tab, m_window, Web::HTML::ActivateTab::Yes);
        if (previous_tab && previous_tab != tab && previous_tab->browser_window() == &m_window)
            m_window.transfer_tab_to_viewport(*previous_tab, *source_window, Web::HTML::ActivateTab::Yes);
    } else {
        source_window->transfer_tab_to_viewport(*tab, m_window, Web::HTML::ActivateTab::Yes);
        if (had_single_blank_placeholder && previous_tab)
            cleanup_untouched_blank_placeholder(previous_tab);
    }
    notify_desk_changed();
}

Tab* BlujayOverlay::find_hidden_desk_tab_for_viewport() const
{
    auto is_hidden_in_other_window = [&](Tab const* candidate) {
        if (!is_live_desk_tab(candidate))
            return false;
        auto* owner = candidate->browser_window();
        return owner && owner != &m_window && owner->current_tab() != candidate;
    };

    for (auto const& candidate : m_activation_history) {
        if (is_hidden_in_other_window(candidate))
            return candidate;
    }
    for (auto const& candidate : m_recent_tabs) {
        if (is_hidden_in_other_window(candidate))
            return candidate;
    }
    for (auto* window : desk_windows()) {
        if (window == &m_window)
            continue;
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* candidate = window->tab_at(i); is_hidden_in_other_window(candidate))
                return candidate;
        }
    }
    return nullptr;
}

void BlujayOverlay::notify_desk_changed()
{
    for (auto* window : desk_windows()) {
        auto* overlay = window->blujay_overlay();
        if (!overlay)
            continue;
        if (overlay->m_task_scope_folder_id.has_value() && !m_tab_tree.has_folder(*overlay->m_task_scope_folder_id))
            overlay->set_task_scope_folder({});
        if (overlay->isVisible())
            overlay->schedule_rows_refresh();
    }
}

Tab* BlujayOverlay::find_open_tab_with_url(URL::URL const& url, WebView::IsPrivate want_private, Optional<String> const& want_session_key, Optional<BlujayTabTree::DeskFolderId> scope_folder_id) const
{
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab || !tab->url().equals(url, URL::ExcludeFragment::Yes))
                continue;
            if (tab->is_private() != want_private)
                continue;
            if (tab->session_key() != want_session_key)
                continue;
            if (scope_folder_id.has_value() && !m_tab_tree.is_tab_in_folder(tab, *scope_folder_id))
                continue;
            return tab;
        }
    }
    return nullptr;
}

void BlujayOverlay::update_pane_headers()
{
    bool is_switcher = m_mode == Mode::Switcher;
    m_desk_delegate->set_show_hover_close(!is_switcher);
    m_desk_header->setVisible(!is_switcher);
    m_shelf_column->setVisible(!is_switcher);
    m_center_divider->setVisible(!is_switcher);

    m_desk_header->set_active(m_active_pane == Pane::Desk);
    m_shelf_header->set_active(m_active_pane == Pane::Shelf);

    if (m_task_scope_folder_id.has_value() && !m_tab_tree.has_folder(*m_task_scope_folder_id))
        set_task_scope_folder({});

    if (!is_switcher && m_task_scope_folder_id.has_value()) {
        auto chain = m_tab_tree.folder_ancestors_and_self(*m_task_scope_folder_id);
        Vector<PaneHeaderWidget::ScopeCrumb> crumbs;
        crumbs.ensure_capacity(chain.size());
        for (auto id : chain)
            crumbs.append({ .folder_id = id, .title = display_title_for_desk_folder(id) });
        auto folder_title = display_title_for_desk_folder(*m_task_scope_folder_id);
        auto mode = scoped_folder_mode();
        m_desk_header->set_scope_path(AK::move(crumbs));
        m_desk_header->set_scope_mode(mode);
        m_desk_header->set_action(tr("Folder"), tr("Create a new subfolder in “%1” (G)").arg(folder_title));
        if (m_new_tab_button) {
            m_new_tab_button->setToolTip(mode == BlujayTabTree::FolderMode::Private
                    ? tr("Open a new private tab in “%1” (T)").arg(folder_title)
                    : (mode == BlujayTabTree::FolderMode::Isolated
                              ? tr("Open a new isolated tab in “%1” (T)").arg(folder_title)
                              : tr("Open a new tab in “%1” (T)").arg(folder_title)));
        }
    } else {
        m_desk_header->set_scope_path({});
        m_desk_header->set_scope_mode(BlujayTabTree::FolderMode::Default);
        m_desk_header->set_action(tr("Folder"), tr("Create a new folder on the Desk (G)"));
        if (m_new_tab_button)
            m_new_tab_button->setToolTip(tr("New tab (T)"));
    }
    m_shelf_header->set_action(tr("Folder"), tr("Create a new folder on the Shelf (G)"));
}

void BlujayOverlay::query_history()
{
    auto text = m_location->text().trimmed();
    if (m_mode == Mode::Switcher || text.isEmpty()) {
        m_autocomplete->cancel_pending_query();
        m_private_autocomplete->cancel_pending_query();
        m_history.clear();
        m_search_suggestions.clear();
        m_history_query.clear();
        m_pending_history_query.clear();
        return;
    }
    m_autocomplete->cancel_pending_query();
    m_private_autocomplete->cancel_pending_query();
    m_pending_history_query = text;
    active_autocomplete().query_autocomplete_engine(++m_history_query_id, ak_string_from_qstring(text), WebView::default_autocomplete_suggestion_limit);
}

void BlujayOverlay::did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion> suggestions, bool include_search_suggestions)
{
    // NB: Matches for typing that has changed since are dropped; the ones for the newest typing are on their way.
    if (query_id != m_history_query_id)
        return;

    auto partition = partition_blujay_autocomplete_suggestions(
        ak_string_from_qstring(m_pending_history_query),
        suggestions.span(),
        include_search_suggestions);

    m_history.clear();
    m_history.ensure_capacity(partition.history.size());
    for (auto& match : partition.history) {
        m_history.append({
            .title = qstring_from_ak_string(match.title),
            .url = qstring_from_ak_string(match.url),
            .icon = icon_from_png(match.favicon_png),
        });
    }

    m_search_suggestions.clear();
    m_search_suggestions.ensure_capacity(partition.search_suggestions.size());
    for (auto const& suggestion : partition.search_suggestions)
        m_search_suggestions.append(qstring_from_ak_string(suggestion.query));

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

void BlujayOverlay::attach_to_tab_under_overlay(Tab* tab)
{
    m_tab_under_overlay = tab;
    m_backdrop.attach(tab);
}

void BlujayOverlay::detach_from_tab_under_overlay()
{
    m_backdrop.detach();
    m_tab_under_overlay = nullptr;
}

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
    bool use_private_theme = m_window.is_private() == WebView::IsPrivate::Yes
        || is_in_private_scope()
        || m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private
        || ((m_inline_edit_kind == InlineEditKind::NewDeskFolder || m_inline_edit_kind == InlineEditKind::NewShelfFolder)
            && m_inline_edit_mode == BlujayTabTree::FolderMode::Private);
    auto colors = resolve_blujay_overlay_colors(
        m_window,
        use_private_theme,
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
    m_inline_edit->setPalette(overlay_palette);
    m_in_place_edit->setPalette(overlay_palette);
    m_desk_rows->setPalette(overlay_palette);
    m_shelf_rows->setPalette(overlay_palette);

    m_desk_delegate->set_colors(colors);
    m_shelf_delegate->set_colors(colors);
    m_desk_rows->set_colors(colors);
    m_shelf_rows->set_colors(colors);
    m_desk_header->set_colors(colors);
    m_shelf_header->set_colors(colors);
    m_hint->set_colors(colors);

    auto band_bg = with_alpha(colors.field_background, colors.is_dark ? 0.28 : 0.42);
    auto band_style = QStringLiteral("background: %1;").arg(qss_color(band_bg));
    m_top_band->setStyleSheet(QStringLiteral("#BlujayTopBand { %1 }").arg(band_style));
    m_bottom_band->setStyleSheet(QStringLiteral("#BlujayBottomBand { %1 }").arg(band_style));

    auto divider_style = QStringLiteral("background: %1;").arg(qss_color(with_alpha(colors.guide, 0.28)));
    m_top_divider->setStyleSheet(divider_style);
    m_bottom_divider->setStyleSheet(divider_style);
    m_center_divider->setStyleSheet(QStringLiteral("background: %1;").arg(qss_color(with_alpha(colors.guide, 0.22))));

    auto scrollbar_thumb = with_alpha(colors.muted_text, 0.42);
    auto scrollbar_thumb_hover = with_alpha(colors.muted_text, 0.72);
    auto subtle_border = with_alpha(colors.field_border, 0.65);

    auto overlay_style = QStringLiteral(R"(
        #BlujayLocation { font-size: 19px; padding: 9px 14px; border-radius: 11px;
                          border: 2px solid %1; background: %2; color: %3;
                          selection-background-color: %4; selection-color: %5; }
        #BlujayLocation:focus { border-color: %6; }
        #BlujayRows { font-size: 14px; border: none; background: transparent; outline: none; color: %3; }
        #BlujayNavButton { font-size: 17px; padding: 0; border-radius: 9px; color: %3; background: transparent; border: none; }
        #BlujayNavButton:hover { background: %8; }
        #BlujayNavButton:disabled { color: %7; }
        #BlujayFooterButton { font-size: 12px; font-weight: 600; padding: 5px 10px; border-radius: 7px; color: %7; background: transparent; border: none; }
        #BlujayFooterButton:hover { background: %8; color: %3; }
        #BlujayInlineEditBar { background: %9; border: 1px solid %10; border-radius: 9px; }
        #BlujayInlineEditLabel { font-size: 12px; font-weight: 600; color: %7; }
        #BlujayInlineEdit { font-size: 13px; padding: 4px 8px; border-radius: 6px;
                            border: 1px solid %6; background: %2; color: %3;
                            selection-background-color: %4; selection-color: %5; }
        #BlujayModeChip { font-size: 11px; font-weight: 600; padding: 4px 10px; border-radius: 9px;
                          border: 1px solid %10; background: transparent; color: %7; }
        #BlujayModeChip:hover { background: %8; color: %3; }
        #BlujayModeChip:checked { background: %4; color: %5; border-color: %6; }
        #BlujayInPlaceEdit { font-size: 13.5px; font-weight: 600; padding: 0 8px; border-radius: 6px;
                             border: 1.5px solid %6; background: %2; color: %3;
                             selection-background-color: %4; selection-color: %5; }
    )")
                             .arg(qss_color(subtle_border), qss_color(colors.field_background), qss_color(colors.text),
                                 qss_color(colors.selection), qss_color(colors.selection_text), qss_color(colors.accent),
                                 qss_color(colors.muted_text), qss_color(colors.hover),
                                 qss_color(with_alpha(colors.text, colors.is_dark ? 0.06 : 0.05)),
                                 qss_color(with_alpha(colors.guide, 0.25)));

    auto scrollbar_style = QStringLiteral(R"(
        #BlujayRows QScrollBar:vertical { background: transparent; border: none; width: 10px; margin: 2px 0 2px 4px; }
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

    auto toast_border = colors.selection_border.isValid()
        ? QStringLiteral(" border: 1px solid %1;").arg(qss_color(colors.selection_border))
        : QString {};
    m_toast_label->setStyleSheet(
        QStringLiteral("#BlujayToast { background: %1; color: %2;%3 border-radius: 16px; padding: 8px 18px; font-size: 13px; font-weight: 600; }")
            .arg(qss_color(colors.selection), qss_color(colors.selection_text), toast_border));

    if (isVisible()) {
        m_backdrop.sync_theme(m_colors.is_dark);
        m_desk_rows->viewport()->update();
        m_shelf_rows->viewport()->update();
        update();
    }
}

void BlujayOverlay::appearance_changed()
{
    apply_theme();
    m_backdrop.on_appearance_changed(m_colors.is_dark);
}

void BlujayOverlay::search_engine_settings_changed()
{
    m_search_suggestions.clear();
    if (isVisible())
        schedule_rows_refresh();
}

void BlujayOverlay::bookmarks_changed()
{
    if (isVisible())
        schedule_rows_refresh();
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
    m_backdrop.paint(painter, rect(), event->rect(), background);
}

void BlujayOverlay::open(Mode mode, Focus focus)
{
    if (!Application::settings().first_run_complete())
        (void)Application::settings().complete_first_run();
    if (auto* trail = m_window.blujay_history_trail())
        trail->hide();
    cancel_inline_edit();
    clear_pending_pasted_link();
    m_mode = mode;
    m_pending_new_tab_mode = BlujayTabTree::FolderMode::Default;
    m_active_pane = Pane::Desk;
    m_edit_target_tab = nullptr;
    m_is_editing = mode == Mode::NewTab || (mode == Mode::CurrentTab && focus == Focus::Address);
    setGeometry(m_window.rect());
    if (!isVisible())
        attach_to_tab_under_overlay(m_window.current_tab());

    if (m_task_scope_folder_id.has_value() && !m_tab_tree.has_folder(*m_task_scope_folder_id))
        m_task_scope_folder_id.clear();
    apply_theme();

    m_filled_address = mode == Mode::CurrentTab ? address_of(m_tab_under_overlay) : QString {};
    m_location->setText(m_filled_address);
    if (is_in_private_scope())
        m_location->setPlaceholderText(tr("Private folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    else if (is_in_isolated_scope())
        m_location->setPlaceholderText(tr("Isolated folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    else if (mode == Mode::NewTab && m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id))
        m_location->setPlaceholderText(tr("New tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    else
        m_location->setPlaceholderText(tr("Search Desk & Shelf, or enter address"));
    m_desk_delegate->set_active_pane(true);
    m_shelf_delegate->set_active_pane(false);
    update_navigation_buttons();
    update_hint();
    rebuild_rows();

    show();
    raise();
    m_backdrop.sync_theme(m_colors.is_dark);
#if defined(AK_OS_MACOS)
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

void BlujayOverlay::start_editing(Mode mode, bool keep_address, BlujayTabTree::FolderMode new_tab_mode)
{
    if (mode == Mode::NewTab && new_tab_mode == BlujayTabTree::FolderMode::Isolated && is_in_private_scope()) {
        show_toast(tr("Private folders only hold private tabs"));
        return;
    }
    cancel_inline_edit();
    clear_pending_pasted_link();
    m_mode = mode;
    m_pending_new_tab_mode = (mode == Mode::NewTab) ? new_tab_mode : BlujayTabTree::FolderMode::Default;
    m_is_editing = true;
    m_edit_target_tab = keep_address ? selected_tab() : nullptr;
    m_filled_address = keep_address ? (active_list()->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay)) : QString {};
    apply_theme();
    m_location->setText(m_filled_address);
    bool has_scope = m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id);
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private) {
        m_location->setPlaceholderText(has_scope
                ? tr("New private tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id))
                : tr("New private tab — enter address or search"));
    } else if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Isolated) {
        m_location->setPlaceholderText(has_scope
                ? tr("New isolated tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id))
                : tr("New isolated tab — enter address or search"));
    } else if (is_in_private_scope()) {
        m_location->setPlaceholderText(tr("Private folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    } else if (is_in_isolated_scope()) {
        m_location->setPlaceholderText(tr("Isolated folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    } else if (mode == Mode::NewTab && has_scope) {
        m_location->setPlaceholderText(tr("New tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_task_scope_folder_id)));
    } else {
        m_location->setPlaceholderText(tr("Search Desk & Shelf, or enter address"));
    }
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

void BlujayOverlay::clear_pending_pasted_link()
{
    m_pending_pasted_url.clear();
    m_pending_pasted_title.clear();
}

void BlujayOverlay::paste_into_address()
{
    auto raw_text = QGuiApplication::clipboard()->text();
    if (try_import_pasted_markdown(raw_text, true))
        return;
    auto text = clean_pasted_address(raw_text);
    if (text.isEmpty())
        return;
    start_editing(Mode::NewTab, false);
    m_location->setText(text);
    rebuild_rows();
    query_history();
}

bool BlujayOverlay::try_import_pasted_markdown(QString const& raw_text, bool from_command_mode)
{
    if (raw_text.trimmed().isEmpty())
        return false;

    auto parsed = parse_blujay_markdown_import(ak_string_from_qstring(raw_text));
    if (parsed.paste_action == BlujayMarkdownPasteAction::None || parsed.items.is_empty())
        return false;

    if (parsed.paste_action == BlujayMarkdownPasteAction::FillSingleUrl) {
        auto const& node = parsed.items[0];
        if (!node.url.has_value())
            return false;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            return false;

        auto url_text = qstring_from_ak_string(parsed_url->serialize());
        auto has_custom_title = !node.title.is_empty() && node.title != *node.url;

        if (from_command_mode) {
            start_editing(Mode::NewTab, false);
            m_location->setText(url_text);
            if (has_custom_title) {
                m_pending_pasted_url = *parsed_url;
                m_pending_pasted_title = node.title;
            }
        } else {
            auto replaces_whole_bar = m_location->text().isEmpty() || m_location->selectedText() == m_location->text();
            if (replaces_whole_bar) {
                m_location->setText(url_text);
                if (has_custom_title) {
                    m_pending_pasted_url = *parsed_url;
                    m_pending_pasted_title = node.title;
                } else {
                    clear_pending_pasted_link();
                }
            } else {
                clear_pending_pasted_link();
                m_location->insert(url_text);
            }
        }
        rebuild_rows();
        query_history();
        return true;
    }

    auto active_scope = (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id))
        ? m_task_scope_folder_id
        : Optional<BlujayTabTree::DeskFolderId> {};
    Optional<WebView::IsPrivate> import_private;
    Optional<String> import_session_key;
    if (active_scope.has_value()) {
        if (m_tab_tree.is_folder_private(*active_scope)) {
            import_private = WebView::IsPrivate::Yes;
            import_session_key = m_tab_tree.folder_session_key(*active_scope);
        } else if (m_tab_tree.is_folder_isolated(*active_scope)) {
            import_private = WebView::IsPrivate::No;
            import_session_key = m_tab_tree.folder_session_key(*active_scope);
        }
    }

    size_t imported_tab_count = 0;
    size_t imported_folder_count = 0;
    Optional<BlujayTabTree::DeskFolderId> first_created_folder;
    QString first_folder_title;
    QPointer<Tab> first_imported_tab;

    auto add_deferred_subtree = [&](auto& self, BlujayMarkdownNode const& node, Tab* parent_tab) -> Tab* {
        if (!node.url.has_value())
            return nullptr;
        auto parsed_url = URL::Parser::basic_parse(*node.url);
        if (!parsed_url.has_value())
            return nullptr;

        Optional<String> custom_title;
        if (!node.title.is_empty() && node.title != *node.url)
            custom_title = node.title;

        auto& tab = m_window.new_deferred_tab_from_url(*parsed_url, custom_title, BrowserWindow::TabLocation::after_current_tab(), import_private, import_session_key);
        if (!first_imported_tab)
            first_imported_tab = &tab;
        ++imported_tab_count;

        if (custom_title.has_value())
            m_tab_tree.set_custom_title(&tab, *custom_title);
        if (parent_tab)
            m_tab_tree.attach_child(&tab, parent_tab, BlujayTabTree::InsertPosition::Last);

        auto attach_children = [&](auto& recurse, Vector<BlujayMarkdownNode> const& children) -> void {
            for (auto const& child : children) {
                if (child.is_folder())
                    recurse(recurse, child.children);
                else
                    self(self, child, &tab);
            }
        };
        attach_children(attach_children, node.children);
        return &tab;
    };

    auto import_node_into = [&](auto& self, BlujayMarkdownNode const& node, Optional<BlujayTabTree::DeskFolderId> target_folder) -> void {
        if (node.is_folder()) {
            auto title = node.title.is_empty() ? MUST(String::from_utf8("Imported"sv)) : node.title;
            auto folder_id = m_tab_tree.create_empty_folder(title, BlujayTabTree::FolderMode::Default, {}, target_folder);
            for (auto const& child : node.children)
                self(self, child, folder_id);
            m_tab_tree.prune_folder_if_empty(folder_id);
            if (m_tab_tree.has_folder(folder_id)) {
                ++imported_folder_count;
                if (!first_created_folder.has_value()) {
                    first_created_folder = folder_id;
                    first_folder_title = qstring_from_ak_string(title);
                }
            }
            return;
        }
        if (auto* root_tab = add_deferred_subtree(add_deferred_subtree, node, nullptr)) {
            if (target_folder.has_value())
                m_tab_tree.add_to_folder(root_tab, *target_folder, BlujayTabTree::InsertPosition::Last);
        }
    };

    for (auto const& item : parsed.items)
        import_node_into(import_node_into, item, active_scope);

    if (imported_tab_count == 0)
        return false;

    clear_pending_pasted_link();
    schedule_persist_tab_tree();

    // Keep the overlay open and show the newly added tabs/folders right on the Desk.
    if (m_is_editing)
        stop_editing();
    else
        rebuild_rows();

    set_active_pane(Pane::Desk, false);
    bool selected_imported = false;
    if (first_created_folder.has_value()) {
        for (int row = 0; row < m_desk_rows->count(); ++row) {
            auto* candidate = m_desk_rows->item(row);
            if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *first_created_folder) {
                select_row(m_desk_rows, row);
                selected_imported = true;
                break;
            }
        }
    }
    if (!selected_imported && first_imported_tab) {
        for (int row = 0; row < m_desk_rows->count(); ++row) {
            auto* candidate = m_desk_rows->item(row);
            if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::OpenTab
                && tab_from_item(candidate) == first_imported_tab) {
                select_row(m_desk_rows, row);
                break;
            }
        }
    }

    if (active_scope.has_value()) {
        auto scope_title = display_title_for_desk_folder(*active_scope);
        show_toast(imported_tab_count == 1
                ? tr("Added 1 tab to “%1”").arg(scope_title)
                : tr("Added %1 tabs to “%2”").arg(imported_tab_count).arg(scope_title));
    } else if (imported_folder_count == 1 && !first_folder_title.isEmpty()) {
        show_toast(imported_tab_count == 1
                ? tr("Added 1 tab in “%1”").arg(first_folder_title)
                : tr("Added %1 tabs in “%2”").arg(imported_tab_count).arg(first_folder_title));
    } else if (imported_folder_count > 1) {
        show_toast(tr("Added %1 tabs in %2 folders").arg(imported_tab_count).arg(imported_folder_count));
    } else {
        show_toast(imported_tab_count == 1 ? tr("Added 1 tab to Desk") : tr("Added %1 tabs to Desk").arg(imported_tab_count));
    }
    return true;
}

void BlujayOverlay::did_focus_location()
{
    if (m_is_editing)
        return;
    cancel_inline_edit();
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
    clear_pending_pasted_link();
    auto* target_tab = m_edit_target_tab.data();
    m_edit_target_tab = nullptr;
    m_mode = Mode::CurrentTab;
    m_pending_new_tab_mode = BlujayTabTree::FolderMode::Default;
    m_is_editing = false;
    apply_theme();
    m_filled_address = address_of(target_tab ? target_tab : m_tab_under_overlay.data());
    m_location->setText(m_filled_address);
    m_location->setCursorPosition(0);
    m_location->setPlaceholderText(tr("Search Desk & Shelf, or enter address"));
    m_location->deselect();
    update_navigation_buttons();
    update_hint();
    rebuild_rows();
    if (target_tab) {
        set_active_pane(Pane::Desk, false);
        for (int i = 0; i < m_desk_rows->count(); ++i) {
            if (tab_from_item(m_desk_rows->item(i)) == target_tab) {
                select_row(m_desk_rows, i);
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
    m_activation_history.remove_all_matching([&](auto const& recent) { return !recent || recent == tab; });
    if (tab) {
        m_recent_tabs.prepend(tab);
        m_activation_history.prepend(tab);
    }
}

Tab* BlujayOverlay::preferred_tab_after_closing(Tab const& closing_tab) const
{
    auto is_available_for_this_window = [&](Tab const* candidate) {
        if (!candidate || candidate == &closing_tab || !is_live_desk_tab(candidate))
            return false;
        auto* owner = candidate->browser_window();
        // Prefer tabs already in this window or hidden in another window (never steal a tab visible in another window).
        return owner == &m_window || (owner && owner->current_tab() != candidate);
    };
    for (auto const& candidate : m_activation_history) {
        if (is_available_for_this_window(candidate))
            return candidate;
    }
    if (auto* parent = parent_tab_of(&closing_tab); is_available_for_this_window(parent))
        return parent;
    for (auto const& candidate : m_recent_tabs) {
        if (is_available_for_this_window(candidate))
            return candidate;
    }
    return nullptr;
}

Vector<Tab*> BlujayOverlay::tabs_by_recency()
{
    Vector<Tab*> tabs;
    for (auto const& recent : m_recent_tabs) {
        if (recent && is_live_desk_tab(recent))
            tabs.append(recent);
    }
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i); tab && !tabs.contains_slow(tab))
                tabs.append(tab);
        }
    }
    return tabs;
}

void BlujayOverlay::update_hint()
{
    Vector<KeycapHint> hints;
    if (m_inline_edit_kind != InlineEditKind::None) {
        bool is_new_folder = m_inline_edit_kind == InlineEditKind::NewDeskFolder || m_inline_edit_kind == InlineEditKind::NewShelfFolder;
        hints.append({ QStringLiteral("↵"), is_new_folder ? tr("Create") : tr("Save") });
        if (is_new_folder)
            hints.append({ tr("Tab"), tr("Mode") });
        hints.append({ tr("Esc"), tr("Cancel") });
        m_hint->set_hints(AK::move(hints));
        return;
    }

#if defined(AK_OS_MACOS)
    auto mod_enter = QStringLiteral("⌘↵");
    auto mod_close = tr("⌘W");
#else
    auto mod_enter = QStringLiteral("Ctrl+↵");
    auto mod_close = tr("Ctrl+W");
#endif

    if (m_mode == Mode::Switcher) {
        hints.append({ tr("Release Ctrl"), tr("Switch") });
        hints.append({ tr("Tab"), tr("Next") });
        hints.append({ mod_close, tr("Dismiss") });
        hints.append({ tr("Esc"), tr("Cancel") });
    } else if (m_is_editing) {
        hints.append({ QStringLiteral("↵"), tr("Go") });
        hints.append({ mod_enter, tr("New tab") });
        hints.append({ tr("Tab"), tr("Desk ⇄ Shelf") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else if (m_active_pane == Pane::Shelf) {
        hints.append({ tr("Tab"), tr("Desk") });
        hints.append({ QStringLiteral("↵"), tr("Open") });
        hints.append({ QStringLiteral("←→"), tr("Fold / Expand") });
        hints.append({ QStringLiteral("G"), tr("New folder") });
        hints.append({ QStringLiteral("E"), tr("Rename") });
        hints.append({ QStringLiteral("W"), tr("Remove") });
        if (!m_undo_stack.is_empty())
            hints.append({ QStringLiteral("U"), tr("Undo") });
        hints.append({ QStringLiteral("/"), tr("Search") });
        hints.append({ QStringLiteral("?"), tr("Keys") });
    } else {
        hints.append({ tr("Tab"), tr("Shelf") });
        if (m_task_scope_folder_id.has_value()) {
            auto has_parent = m_tab_tree.parent_folder_of(*m_task_scope_folder_id).has_value();
            hints.append({ QStringLiteral("←"), has_parent ? tr("Up") : tr("All tabs") });
        }
        hints.append({ QStringLiteral("→"), tr("Step in") });
        hints.append({ QStringLiteral("S"), tr("Save to Shelf") });
        hints.append({ QStringLiteral("W"), tr("Dismiss") });
        if (!m_undo_stack.is_empty())
            hints.append({ QStringLiteral("U"), tr("Undo") });
        hints.append({ QStringLiteral("/"), tr("Search") });
        hints.append({ QStringLiteral("?"), tr("Keys") });
    }
    m_hint->set_hints(AK::move(hints));
}

void BlujayOverlay::close()
{
    if (!isVisible())
        return;
    if (m_context_menu)
        m_context_menu->close();
    cancel_inline_edit();
    clear_pending_pasted_link();
    m_pending_new_tab_mode = BlujayTabTree::FolderMode::Default;
    m_autocomplete->cancel_pending_query();
    m_private_autocomplete->cancel_pending_query();
    m_desk_rows->clear_middle_press();
    m_shelf_rows->clear_middle_press();
    m_edit_target_tab = nullptr;
    hide();
    m_backdrop.hide();
#if defined(AK_OS_MACOS)
    set_appkit_window_controls_visible(m_window, false);
#endif
    detach_from_tab_under_overlay();

    if (auto* tab = m_window.current_tab(); tab && tab->is_loaded()) {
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
    if (m_active_pane == Pane::Desk && selected_tab() == m_window.current_tab())
        close();
    copy_url(url);
}

static void append_markdown_node_at_depth(Vector<BlujayMarkdownNode>& roots, Vector<size_t>& path, size_t depth, BlujayMarkdownNode node)
{
    while (path.size() > depth)
        path.take_last();
    Vector<BlujayMarkdownNode>* target = &roots;
    for (auto index : path)
        target = &(*target)[index].children;
    target->append(AK::move(node));
    path.append(target->size() - 1);
}

static BlujayMarkdownNode shelf_item_to_markdown_node(BookmarkItem const& item)
{
    if (item.is_bookmark()) {
        auto const& bookmark = item.bookmark();
        return {
            .title = bookmark.title.value_or(String {}),
            .url = bookmark.url.serialize(),
            .children = {},
        };
    }

    auto const& folder = item.folder();
    BlujayMarkdownNode node;
    node.title = folder.title.value_or(MUST(String::from_utf8("Untitled folder"sv)));
    node.children.ensure_capacity(folder.children.size());
    for (auto const& child : folder.children)
        node.children.append(shelf_item_to_markdown_node(child));
    return node;
}

Vector<BlujayMarkdownNode> BlujayOverlay::collect_desk_markdown_nodes(Optional<BlujayTabTree::DeskFolderId> scope_folder_id)
{
    auto live_tabs = all_window_tabs();
    auto recent = tabs_by_recency();
    Vector<void*> recent_raw;
    recent_raw.ensure_capacity(recent.size());
    for (auto* tab : recent)
        recent_raw.append(tab);

    auto entries = m_tab_tree.ordered_desk_entries(live_tabs, recent_raw, {
        .scope_folder_id = scope_folder_id,
        .respect_collapsed = false,
    });

    Vector<BlujayMarkdownNode> roots;
    Vector<size_t> path;
    for (auto const& entry : entries) {
        if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder) {
            append_markdown_node_at_depth(roots, path, entry.depth, {
                .title = ak_string_from_qstring(display_title_for_desk_folder(entry.folder_id)),
                .url = {},
                .children = {},
            });
            continue;
        }
        auto* tab = static_cast<Tab*>(entry.tab);
        if (!tab)
            continue;
        append_markdown_node_at_depth(roots, path, entry.depth, {
            .title = ak_string_from_qstring(display_title_for_tab(tab)),
            .url = tab->url().serialize(),
            .children = {},
        });
    }
    return roots;
}

Vector<BlujayMarkdownSection> BlujayOverlay::build_markdown_export_sections()
{
    Vector<BlujayMarkdownSection> sections;
    if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        sections.append({
            .heading = ak_string_from_qstring(display_title_for_desk_folder(*m_task_scope_folder_id)),
            .items = collect_desk_markdown_nodes(m_task_scope_folder_id),
        });
        return sections;
    }

    sections.append({
        .heading = MUST(String::from_utf8("Desk"sv)),
        .items = collect_desk_markdown_nodes(),
    });

    Vector<BlujayMarkdownNode> shelf_nodes;
    auto const& root_items = Application::bookmark_store().root_items();
    shelf_nodes.ensure_capacity(root_items.size());
    for (auto const& item : root_items)
        shelf_nodes.append(shelf_item_to_markdown_node(item));
    sections.append({
        .heading = MUST(String::from_utf8("Shelf"sv)),
        .items = AK::move(shelf_nodes),
    });
    return sections;
}

void BlujayOverlay::copy_selected_as_markdown()
{
    Vector<BlujayMarkdownNode> nodes;
    String heading;

    if (m_active_pane == Pane::Shelf) {
        auto shelf_id = selected_shelf_id();
        if (shelf_id.isEmpty())
            return;
        auto item = Application::bookmark_store().find_item_by_id(ak_string_from_qstring(shelf_id));
        if (!item.has_value())
            return;
        nodes.append(shelf_item_to_markdown_node(*item));
    } else if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        heading = ak_string_from_qstring(display_title_for_desk_folder(*folder_id));
        nodes = collect_desk_markdown_nodes(folder_id);
    } else if (auto* tab = selected_tab()) {
        auto live_tabs = all_window_tabs();
        auto recent = tabs_by_recency();
        Vector<void*> recent_raw;
        recent_raw.ensure_capacity(recent.size());
        for (auto* t : recent)
            recent_raw.append(t);

        auto entries = m_tab_tree.ordered_entries(live_tabs, recent_raw, {
            .scope_root = tab,
            .respect_collapsed = false,
        });
        Vector<size_t> path;
        for (auto const& entry : entries) {
            auto* entry_tab = static_cast<Tab*>(entry.tab);
            if (!entry_tab)
                continue;
            append_markdown_node_at_depth(nodes, path, entry.depth, {
                .title = ak_string_from_qstring(display_title_for_tab(entry_tab)),
                .url = entry_tab->url().serialize(),
                .children = {},
            });
        }
    } else if (auto* item = active_list()->currentItem()) {
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::History) {
            nodes.append({
                .title = ak_string_from_qstring(item->data(ROW_TITLE_ROLE).toString()),
                .url = ak_string_from_qstring(item->data(ROW_URL_ROLE).toString()),
                .children = {},
            });
        }
    }

    auto markdown = export_blujay_markdown_nodes(nodes, heading);
    auto count = count_blujay_markdown_links(nodes);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    QGuiApplication::clipboard()->setText(qstring_from_ak_string(markdown));
    show_toast(count == 1 ? tr("Copied as Markdown") : tr("Copied %1 tabs as Markdown").arg(count));
}

void BlujayOverlay::export_markdown_to_clipboard()
{
    auto sections = build_markdown_export_sections();
    auto markdown = export_blujay_markdown(sections);
    auto count = count_blujay_markdown_links(sections);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    QGuiApplication::clipboard()->setText(qstring_from_ak_string(markdown));
    show_toast(count == 1 ? tr("Exported 1 tab as Markdown") : tr("Exported %1 tabs as Markdown").arg(count));
}

void BlujayOverlay::save_markdown_to_file()
{
    auto sections = build_markdown_export_sections();
    auto markdown = export_blujay_markdown(sections);
    auto count = count_blujay_markdown_links(sections);
    if (markdown.is_empty() || count == 0) {
        show_toast(tr("Nothing to export"));
        return;
    }

    auto default_name = QStringLiteral("blujay-tabs.md");
    if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        auto slug = display_title_for_desk_folder(*m_task_scope_folder_id).trimmed();
        slug.replace('/', '-');
        slug.replace('\\', '-');
        if (!slug.isEmpty())
            default_name = slug + QStringLiteral(".md");
    }

    close();
    auto file_path = QFileDialog::getSaveFileName(&m_window, tr("Export Tabs as Markdown"), default_name, tr("Markdown files (*.md);;All files (*)"));
    if (file_path.isEmpty())
        return;

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    auto utf8 = qstring_from_ak_string(markdown).toUtf8();
    if (file.write(utf8) != utf8.size()) {
        show_toast(tr("Could not save Markdown file"));
        return;
    }
    file.close();
    show_toast(count == 1 ? tr("Saved 1 tab to Markdown") : tr("Saved %1 tabs to Markdown").arg(count));
}

void BlujayOverlay::did_create_tab(Tab& tab)
{
    if (m_is_restoring_undo)
        return;
    if (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id))
        return;
    // Never attach a non-private tab inside a Private folder (Private monotonicity).
    if (m_tab_tree.is_folder_private(*m_task_scope_folder_id) && tab.is_private() != WebView::IsPrivate::Yes)
        return;
    if (!m_tab_tree.parent_of(&tab) && !m_tab_tree.folder_of(&tab).has_value()) {
        m_tab_tree.add_to_folder(&tab, *m_task_scope_folder_id, BlujayTabTree::InsertPosition::First);
        schedule_persist_tab_tree();
    }
    notify_desk_changed();
}

void BlujayOverlay::did_open_background_tab(Tab& tab, Tab* source_tab)
{
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_recent_tabs.insert(min(static_cast<size_t>(1), m_recent_tabs.size()), QPointer<Tab> { &tab });
    Optional<QPoint> anchor;
    if (source_tab && source_tab == m_window.current_tab() && source_tab->is_loaded())
        anchor = source_tab->view().recent_click_position();
    show_toast(tr("Forked ↴"), anchor);
}

void BlujayOverlay::did_open_foreground_child_tab(Tab&, Tab& parent)
{
    Optional<QPoint> anchor;
    if (parent.is_loaded())
        anchor = parent.view().recent_click_position();
    show_toast(tr("New tab ↗"), anchor);
}

void BlujayOverlay::did_open_child_tab(Tab& child, Tab& parent)
{
    m_tab_tree.attach_child(&child, &parent, BlujayTabTree::InsertPosition::First);
    if (auto* trail = m_window.blujay_history_trail())
        trail->did_open_child_tab(child, parent);
    schedule_persist_tab_tree();
    notify_desk_changed();
}

void BlujayOverlay::did_duplicate_tab(Tab& duplicate, Tab& source)
{
    m_tab_tree.attach_sibling(&duplicate, &source);
    schedule_persist_tab_tree();
    notify_desk_changed();
}

void BlujayOverlay::did_reopen_tab(Tab& tab, URL::URL const& url)
{
    for (size_t i = m_undo_stack.size(); i > 0; --i) {
        auto* closed = m_undo_stack[i - 1].get_pointer<UndoClosedTabs>();
        if (!closed || closed->tabs.size() != 1 || closed->tabs[0].url != url)
            continue;
        auto entry = AK::move(*closed);
        m_undo_stack.remove(i - 1);
        auto const& snapshot = entry.tabs[0];
        if (entry.external_parent_tab && is_live_desk_tab(entry.external_parent_tab)) {
            did_open_child_tab(tab, *entry.external_parent_tab);
        } else if (entry.existing_folder_id.has_value() && m_tab_tree.has_folder(*entry.existing_folder_id)) {
            m_tab_tree.add_to_folder(&tab, *entry.existing_folder_id, BlujayTabTree::InsertPosition::First);
        } else if (entry.folder_title.has_value()) {
            void* root_ptr = &tab;
            auto new_folder_id = m_tab_tree.create_folder(*entry.folder_title, { &root_ptr, 1 }, entry.folder_collapsed);
            if (entry.was_scoped)
                set_task_scope_folder(new_folder_id);
        }
        for (auto const& child : entry.adopted_children) {
            if (child && child != &tab && is_live_desk_tab(child))
                m_tab_tree.attach_child(child, &tab, BlujayTabTree::InsertPosition::Last);
        }
        if (snapshot.custom_title.has_value())
            m_tab_tree.set_custom_title(&tab, snapshot.custom_title);
        if (snapshot.is_collapsed)
            m_tab_tree.set_collapsed(&tab, true);
        schedule_persist_tab_tree();
        notify_desk_changed();
        for (size_t j = m_closed_tab_parents.size(); j > 0; --j) {
            if (m_closed_tab_parents[j - 1].url == url) {
                m_closed_tab_parents.remove(j - 1);
                break;
            }
        }
        return;
    }

    for (size_t i = m_closed_tab_parents.size(); i > 0; --i) {
        auto const& entry = m_closed_tab_parents[i - 1];
        if (entry.url != url)
            continue;
        auto parent = entry.parent;
        m_closed_tab_parents.remove(i - 1);
        if (parent && is_live_desk_tab(parent))
            did_open_child_tab(tab, *parent);
        return;
    }
}

void BlujayOverlay::did_close_tab(Tab& tab)
{
    bool const is_private_tab = tab.is_private() == WebView::IsPrivate::Yes;
    if (!is_private_tab) {
        if (auto* parent = parent_tab_of(&tab); parent && !is_blank(tab.url())) {
            m_closed_tab_parents.append({ .url = tab.url(), .parent = parent });
            if (m_closed_tab_parents.size() > MAX_CLOSED_TAB_PARENTS)
                m_closed_tab_parents.remove(0);
        }
    }

    if (!m_suppress_single_tab_undo_capture && is_private_tab) {
        if (isVisible())
            show_toast(tr("Closed private tab"));
    }

    if (!m_suppress_single_tab_undo_capture && !is_private_tab) {
        auto existing_folder = m_tab_tree.folder_of(&tab);
        auto direct_children = m_tab_tree.direct_children(&tab);
        auto custom_title = m_tab_tree.custom_title(&tab);
        if (!is_blank(tab.url()) || existing_folder.has_value() || !direct_children.is_empty() || custom_title.has_value()) {
            UndoClosedTabs undo_entry;
            undo_entry.external_parent_tab = parent_tab_of(&tab);
            for (auto* child : direct_children) {
                if (child)
                    undo_entry.adopted_children.append(static_cast<Tab*>(child));
            }
            undo_entry.existing_folder_id = existing_folder;
            undo_entry.session_key = tab.session_key();
            if (existing_folder.has_value()) {
                // NB: BrowserWindow::close_tab already removed `tab` from the tab strip before calling did_close_tab,
                // so walk up from existing_folder to record any ancestor folders that will dissolve with this last tab.
                auto live = all_window_tabs();
                Vector<BlujayTabTree::DeskFolderId> dissolving;
                Optional<BlujayTabTree::DeskFolderId> cursor = *existing_folder;
                while (cursor.has_value() && m_tab_tree.has_folder(*cursor)) {
                    if (!m_tab_tree.folder_tabs_preorder(*cursor, live).is_empty())
                        break;
                    dissolving.append(*cursor);
                    cursor = m_tab_tree.parent_folder_of(*cursor);
                }
                if (!dissolving.is_empty()) {
                    dissolving.reverse();
                    undo_entry.external_parent_folder_id = cursor;
                    undo_entry.original_folder_id = existing_folder;
                    undo_entry.folder_title = m_tab_tree.folder_title(*existing_folder);
                    undo_entry.folder_mode = m_tab_tree.own_folder_mode(*existing_folder);
                    undo_entry.folder_collapsed = m_tab_tree.is_folder_collapsed(*existing_folder);
                    undo_entry.was_scoped = (m_task_scope_folder_id == existing_folder);
                    for (size_t i = 0; i < dissolving.size(); ++i) {
                        auto id = dissolving[i];
                        undo_entry.folders.append({
                            .original_id = id,
                            .parent_folder_snapshot_index = i > 0 ? Optional<size_t> { i - 1 } : Optional<size_t> {},
                            .title = m_tab_tree.folder_title(id).value_or(String {}),
                            .is_collapsed = m_tab_tree.is_folder_collapsed(id),
                            .own_mode = m_tab_tree.own_folder_mode(id),
                            .own_session_key = m_tab_tree.own_folder_session_key(id),
                        });
                    }
                }
            }

            Optional<WebView::SessionHistorySnapshot> history;
            if (tab.is_loaded())
                history = tab.view().session_history_snapshot();
            else if (auto session_tab_id = tab.session_tab_id(); session_tab_id.has_value())
                history = m_window.session().load_tab_history(*session_tab_id);

            bool was_active = (m_tab_under_overlay == &tab)
                || (m_window.current_tab() == &tab)
                || (m_activation_history.size() >= 2 && m_activation_history[1] == &tab && m_activation_history[0] == m_window.current_tab());

            if (was_active) {
                undo_entry.recency_index = 0;
            } else {
                size_t rank = 0;
                bool found = false;
                for (auto const& recent : m_recent_tabs) {
                    if (!recent)
                        continue;
                    if (recent == &tab) {
                        undo_entry.recency_index = rank;
                        found = true;
                        break;
                    }
                    if (is_live_desk_tab(recent))
                        ++rank;
                }
                if (!found)
                    undo_entry.recency_index = rank;
            }

            undo_entry.tabs.append({
                .url = tab.url(),
                .history = AK::move(history),
                .custom_title = AK::move(custom_title),
                .is_collapsed = m_tab_tree.is_collapsed(&tab),
                .was_active = was_active,
                .parent_snapshot_index = {},
                .folder_snapshot_index = undo_entry.folders.is_empty() ? Optional<size_t> {} : Optional<size_t> { undo_entry.folders.size() - 1 },
                .session_key = tab.session_key(),
            });
            push_undo_entry(AK::move(undo_entry));
            if (isVisible())
                show_toast(tr("Closed tab — press U to undo"));
        }
    }

    auto scope_ancestors = m_task_scope_folder_id.has_value()
        ? m_tab_tree.folder_ancestors_and_self(*m_task_scope_folder_id)
        : Vector<BlujayTabTree::DeskFolderId> {};

    m_tab_tree.remove(&tab);
    if (m_task_scope_folder_id.has_value() && !m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        Optional<BlujayTabTree::DeskFolderId> surviving;
        for (size_t i = scope_ancestors.size(); i > 0; --i) {
            if (m_tab_tree.has_folder(scope_ancestors[i - 1])) {
                surviving = scope_ancestors[i - 1];
                break;
            }
        }
        set_task_scope_folder(surviving);
    }
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_activation_history.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    if (m_inline_edit_tab == &tab)
        cancel_inline_edit();
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
    notify_desk_changed();
}

void BlujayOverlay::did_detach_tab(Tab& tab)
{
    auto scope_ancestors = m_task_scope_folder_id.has_value()
        ? m_tab_tree.folder_ancestors_and_self(*m_task_scope_folder_id)
        : Vector<BlujayTabTree::DeskFolderId> {};

    m_tab_tree.remove(&tab);
    if (m_task_scope_folder_id.has_value() && !m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        Optional<BlujayTabTree::DeskFolderId> surviving;
        for (size_t i = scope_ancestors.size(); i > 0; --i) {
            if (m_tab_tree.has_folder(scope_ancestors[i - 1])) {
                surviving = scope_ancestors[i - 1];
                break;
            }
        }
        set_task_scope_folder(surviving);
    }
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_activation_history.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    if (m_edit_target_tab == &tab)
        m_edit_target_tab = nullptr;
    schedule_persist_tab_tree();
    schedule_tab_change_refresh();
    notify_desk_changed();
}

void BlujayOverlay::did_replace_tab(Tab& old_tab, Tab& new_tab)
{
    m_tab_tree.replace(&old_tab, &new_tab);
    for (auto& recent : m_recent_tabs) {
        if (recent == &old_tab)
            recent = &new_tab;
    }
    for (auto& recent : m_activation_history) {
        if (recent == &old_tab)
            recent = &new_tab;
    }
    if (m_inline_edit_tab == &old_tab)
        m_inline_edit_tab = &new_tab;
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
    for (auto& entry : m_undo_stack) {
        entry.visit(
            [&](UndoClosedTabs& closed) {
                if (closed.external_parent_tab == &old_tab)
                    closed.external_parent_tab = &new_tab;
                for (auto& child : closed.adopted_children) {
                    if (child == &old_tab)
                        child = &new_tab;
                }
            },
            [&](UndoRenamedDeskTab& renamed) {
                if (renamed.tab == &old_tab)
                    renamed.tab = &new_tab;
            },
            [](auto&) {});
    }
    if (isVisible())
        schedule_rows_refresh();
    notify_desk_changed();
}

void BlujayOverlay::restore_tab_tree()
{
    // Release any legacy pinned ("Held") tabs restored from older sessions so they behave like normal Desk tabs.
    Vector<Tab*> legacy_pinned_tabs;
    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i); tab && tab->is_pinned())
            legacy_pinned_tabs.append(tab);
    }
    for (auto* tab : legacy_pinned_tabs)
        m_window.unpin_tab(*tab);

    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    auto json = WebView::read_json_file(path);
    if (json.is_error())
        return;

    auto state = BlujayTabTree::deserialize_session_state(json.value());
    HashMap<i64, void*> tab_for_session_id;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i)) {
                if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
                    tab_for_session_id.set(*session_tab_id, tab);
            }
        }
    }
    m_tab_tree.clear();
    m_tab_tree.restore_from_session_state(state, tab_for_session_id);
    for (auto* window : desk_windows()) {
        if (auto* trail = window->blujay_history_trail()) {
            for (int i = 0; i < window->tab_count(); ++i) {
                auto* tab = window->tab_at(i);
                if (auto* parent = parent_tab_of(tab); tab && parent && parent->browser_window() == window)
                    trail->did_open_child_tab(*tab, *parent);
            }
        }
    }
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

Optional<String> BlujayOverlay::saved_session_key_for_tab(i64 session_tab_id)
{
    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return {};
    auto json = WebView::read_json_file(path);
    if (json.is_error())
        return {};
    auto state = BlujayTabTree::deserialize_session_state(json.value());
    return state.isolated_session_keys.get(session_tab_id).copy();
}

void BlujayOverlay::persist_tab_tree()
{
    if (m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;

    auto path = tab_tree_persistence_path();
    if (path.is_empty())
        return;

    BlujayTabTree::SessionState state;
    m_tab_tree.collect_session_state(
        [](void* raw_tab) -> Optional<i64> {
            auto* tab = static_cast<Tab*>(raw_tab);
            return tab ? tab->session_tab_id() : Optional<i64> {};
        },
        state);
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab || tab->is_private() == WebView::IsPrivate::Yes)
                continue;
            auto session_tab_id = tab->session_tab_id();
            auto const& key = tab->session_key();
            if (session_tab_id.has_value() && key.has_value() && !key->is_empty())
                state.isolated_session_keys.set(*session_tab_id, *key);
        }
    }

    auto json = BlujayTabTree::serialize_session_state(state);
    if (auto result = WebView::write_json_file(path, json); result.is_error())
        dbgln("Unable to persist Blujay tab tree: {}", result.error());
}

void BlujayOverlay::load_shelf_state()
{
    auto path = shelf_state_persistence_path();
    if (path.is_empty())
        return;
    auto json = WebView::read_json_file(path);
    if (json.is_error())
        return;
    if (json.value().get_integer<i64>("version"sv) != 1)
        return;
    if (auto collapsed = json.value().get_array("collapsed_folders"sv); collapsed.has_value()) {
        collapsed->for_each([&](JsonValue const& value) {
            if (value.is_string())
                m_collapsed_shelf_folders.set(value.as_string());
        });
    }
    if (auto private_folders = json.value().get_array("private_folders"sv); private_folders.has_value()) {
        private_folders->for_each([&](JsonValue const& value) {
            if (value.is_string())
                m_shelf_folder_sessions.set(value.as_string(), { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
        });
    }
    if (auto folder_modes = json.value().get_object("folder_modes"sv); folder_modes.has_value()) {
        folder_modes->for_each_member([&](String const& folder_id, JsonValue const& value) {
            if (!value.is_object())
                return;
            auto const& obj = value.as_object();
            auto mode_str = obj.get_string("mode"sv);
            if (!mode_str.has_value())
                return;
            if (*mode_str == "private"sv) {
                m_shelf_folder_sessions.set(folder_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
            } else if (*mode_str == "isolated"sv) {
                Optional<String> container_id;
                if (auto saved_id = obj.get_string("container_id"sv); saved_id.has_value() && !saved_id->is_empty())
                    container_id = *saved_id;
                else
                    container_id = next_isolated_container_id();
                m_shelf_folder_sessions.set(folder_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
            }
        });
    }
}

void BlujayOverlay::persist_shelf_state()
{
    auto path = shelf_state_persistence_path();
    if (path.is_empty())
        return;
    JsonArray collapsed;
    for (auto const& id : m_collapsed_shelf_folders)
        collapsed.must_append(id);
    JsonObject folder_modes;
    for (auto const& [id, session] : m_shelf_folder_sessions) {
        if (session.mode == BlujayTabTree::FolderMode::Default)
            continue;
        JsonObject entry;
        if (session.mode == BlujayTabTree::FolderMode::Private) {
            entry.set("mode"sv, MUST(String::from_utf8("private"sv)));
        } else if (session.mode == BlujayTabTree::FolderMode::Isolated) {
            entry.set("mode"sv, MUST(String::from_utf8("isolated"sv)));
            if (session.container_id.has_value() && !session.container_id->is_empty())
                entry.set("container_id"sv, *session.container_id);
        }
        folder_modes.set(id, AK::move(entry));
    }
    JsonObject root;
    root.set("version"sv, 1);
    root.set("collapsed_folders"sv, AK::move(collapsed));
    if (!folder_modes.is_empty())
        root.set("folder_modes"sv, AK::move(folder_modes));
    if (auto result = WebView::write_json_file(path, root); result.is_error())
        dbgln("Unable to persist Blujay shelf state: {}", result.error());
    notify_desk_changed();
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
    return (parent && is_live_desk_tab(parent)) ? parent : nullptr;
}

QString BlujayOverlay::display_title_for_tab(Tab const* tab) const
{
    if (!tab)
        return {};
    if (auto custom = m_tab_tree.custom_title(const_cast<Tab*>(tab)); custom.has_value() && !custom->is_empty())
        return qstring_from_ak_string(*custom);
    auto title = tab->title();
    return title.isEmpty() ? qstring_from_ak_string(tab->url().serialize()) : title;
}

QString BlujayOverlay::display_title_for_desk_folder(BlujayTabTree::DeskFolderId folder_id) const
{
    if (auto title = m_tab_tree.folder_title(folder_id); title.has_value() && !title->is_empty())
        return qstring_from_ak_string(*title);
    return tr("Untitled task");
}

QString BlujayOverlay::desk_folder_path_prefix(BlujayTabTree::DeskFolderId folder_id, bool include_self) const
{
    auto chain = m_tab_tree.folder_ancestors_and_self(folder_id);
    if (!include_self && !chain.is_empty())
        chain.take_last();
    if (chain.is_empty())
        return {};
    QStringList parts;
    for (auto id : chain) {
        auto label = display_title_for_desk_folder(id);
        static constexpr int max_segment_chars = 20;
        if (label.length() > max_segment_chars)
            label = label.left(max_segment_chars - 1) + QChar(0x2026);
        parts.append(label);
    }
    return parts.join(QStringLiteral(" › ")) + QStringLiteral(" › ");
}

QString BlujayOverlay::parent_prefix_for(Tab const* tab) const
{
    if (!nested_tabs_enabled())
        return {};
    if (auto* parent = parent_tab_of(tab)) {
        auto prefix = display_title_for_tab(parent);
        static constexpr int max_parent_label_chars = 24;
        if (prefix.length() > max_parent_label_chars)
            prefix = prefix.left(max_parent_label_chars - 1) + QChar(0x2026);
        return prefix + QStringLiteral(" › ");
    }
    if (auto folder_id = m_tab_tree.folder_of(const_cast<Tab*>(tab)); folder_id.has_value())
        return desk_folder_path_prefix(*folder_id, true);
    return {};
}

QPoint BlujayOverlay::toast_position_for_viewport(QSize const& viewport_size, QSize const& toast_size, Optional<QPoint> anchor)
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

void BlujayOverlay::show_toast(QString const& message, Optional<QPoint> anchor)
{
    if (auto* trail = m_window.blujay_history_trail())
        trail->hide();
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

    auto view_is_laid_out = view.width() > 100 && view.height() > 100;
    auto viewport_size = view_is_laid_out ? view.size() : m_window.size();

    auto font = m_toast_label->font();
    font.setPixelSize(13);
    font.setWeight(QFont::DemiBold);
    QFontMetrics metrics(font);
    auto text = metrics.elidedText(message, Qt::ElideMiddle, qMax(100, viewport_size.width() / 2));
    static constexpr int horizontal_padding = 18;
    static constexpr int vertical_padding = 8;
    QSize size { metrics.horizontalAdvance(text) + 2 * horizontal_padding, metrics.height() + 2 * vertical_padding };
    auto position = toast_position_for_viewport(viewport_size, size, anchor);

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
            painter.setBrush(m_colors.selection.isValid() ? m_colors.selection : palette().color(QPalette::Highlight));
            painter.drawRoundedRect(QRectF { QPointF {}, QSizeF { size } }, pill_radius, pill_radius);
        }
        painter.setFont(font);
        painter.setPen(m_colors.selection_text.isValid() ? m_colors.selection_text : palette().color(QPalette::HighlightedText));
        painter.drawText(QRect { QPoint {}, size }, Qt::AlignCenter, text);
    }

    if (view_is_laid_out && view.show_image_over_page(image, position)) {
        m_toast_is_on_page = true;
    } else {
        m_toast_label->setText(text);
        m_toast_label->adjustSize();
        auto fallback_position = toast_position_for_viewport(viewport_size, m_toast_label->size(), anchor);
        m_toast_label->move(view_is_laid_out ? view.mapTo(&m_window, fallback_position) : fallback_position);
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
    auto label_was_visible = m_toast_label->isVisible();
    m_toast_label->hide();
    if (!m_toast_tab)
        return;
    if (m_toast_is_on_page) {
        if (m_toast_tab->is_loaded()) {
            m_toast_tab->view().hide_image_over_page();
            m_toast_tab->update_hover_label();
        }
    } else if (label_was_visible && m_toast_tab->is_loaded()) {
        m_toast_tab->view().remove_floating_surface(*m_toast_label);
    }
    m_toast_tab = nullptr;
    m_toast_is_on_page = false;
}

void BlujayOverlay::update_navigation_buttons()
{
    auto* tab = m_tab_under_overlay.data();
    auto has_page = tab && tab->is_loaded() && m_mode == Mode::CurrentTab;
    m_back_button->setEnabled(has_page && tab->view().can_navigate_back());
    m_forward_button->setEnabled(has_page && tab->view().can_navigate_forward());
    m_reload_button->setEnabled(has_page);
    if (m_new_tab_button)
        m_new_tab_button->setVisible(m_mode != Mode::Switcher);
}

static bool matches(QString const& needle, QString const& title, QString const& url)
{
    if (needle.isEmpty())
        return true;
    for (auto const& word : needle.split(' ', Qt::SkipEmptyParts)) {
        if (!title.contains(word, Qt::CaseInsensitive) && !url.contains(word, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

static int count_shelf_items(Vector<BookmarkItem> const& items)
{
    int count = 0;
    for (auto const& item : items) {
        if (item.is_bookmark())
            ++count;
        else
            count += count_shelf_items(item.folder().children);
    }
    return count;
}

static int first_selectable_row(QListWidget const* list)
{
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->flags() & Qt::ItemIsSelectable)
            return i;
    }
    return -1;
}

BlujayOverlay::DeskRebuildResult BlujayOverlay::rebuild_desk_rows(bool is_switcher, bool is_filtering, bool looks_like_url, bool allow_folder_first, QString const& text, QString const& filter, QSet<QString>& listed_urls)
{
    DeskRebuildResult result;
    m_desk_rows->clear();
    m_desk_rows->set_drag_drop_enabled(!is_filtering && !is_switcher);

    auto add_header = [&](QString const& title) -> QListWidgetItem* {
        auto* item = new QListWidgetItem(title, m_desk_rows);
        item->setFlags(Qt::NoItemFlags);
        item->setData(ROW_IS_HEADER_ROLE, true);
        item->setData(ROW_HEADER_COUNT_ROLE, 0);
        return item;
    };

    if (is_filtering && looks_like_url) {
        auto display_target = text;
        if (m_pending_pasted_title.has_value() && !m_pending_pasted_title->is_empty()
            && m_pending_pasted_url.has_value()
            && text == qstring_from_ak_string(m_pending_pasted_url->serialize())) {
            display_target = qstring_from_ak_string(*m_pending_pasted_title);
        }
        auto label = tr("Go to “%1”").arg(display_target);
        auto* item = new QListWidgetItem(label, m_desk_rows);
        item->setToolTip(text);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Go));
        item->setData(ROW_URL_ROLE, text);
        item->setData(ROW_TITLE_ROLE, label);
        result.verbatim_row = m_desk_rows->count() - 1;
    }

    QListWidgetItem* tabs_header = nullptr;
    int tabs_count = 0;

    auto shows_tree = nested_tabs_enabled() && !is_filtering && !is_switcher;
    auto live_tabs = all_window_tabs();

    auto ensure_section_header = [&]() {
        if (is_switcher) {
            if (!tabs_header)
                tabs_header = add_header(tr("Recent tabs"));
            ++tabs_count;
            tabs_header->setData(ROW_HEADER_COUNT_ROLE, tabs_count);
        } else if (is_filtering) {
            if (!tabs_header)
                tabs_header = add_header(tr("On your Desk"));
            ++tabs_count;
            tabs_header->setData(ROW_HEADER_COUNT_ROLE, tabs_count);
        }
    };

    auto add_desk_folder_row = [&](BlujayTabTree::DeskFolderId folder_id, int depth, bool is_collapsed, bool show_effective_mode) -> int {
        auto folder_tabs = m_tab_tree.folder_tabs_preorder(folder_id, live_tabs);
        if (folder_tabs.is_empty())
            return -1;

        auto title = display_title_for_desk_folder(folder_id);

        bool any_loaded = false;
        bool contains_current = false;
        bool contains_other_window_current = false;
        int audio_state = AUDIO_STATE_NONE;
        bool mic_active = false;

        for (auto* raw_tab : folder_tabs) {
            auto* tab = static_cast<Tab*>(raw_tab);
            if (!tab)
                continue;
            connect(tab, &Tab::title_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
            connect(tab, &Tab::favicon_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
            connect(tab, &Tab::audio_state_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
            connect(tab, &Tab::capture_in_use_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
            connect(tab, &Tab::loaded, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);

            if (tab == m_tab_under_overlay)
                contains_current = true;
            else if (is_tab_visible_in_other_window(tab))
                contains_other_window_current = true;
            if (tab->is_loaded()) {
                any_loaded = true;
                if (tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
                    audio_state = AUDIO_STATE_PLAYING;
                else if (audio_state == AUDIO_STATE_NONE && tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
                    audio_state = AUDIO_STATE_MUTED;
                if (tab->view().tab_indicator_visible(WebView::TabIndicator::UsingMicrophone))
                    mic_active = true;
            }
        }

        ensure_section_header();

        auto* item = new QListWidgetItem(title, m_desk_rows);
        item->setToolTip(folder_tabs.size() == 1 ? tr("%1 (1 tab)").arg(title) : tr("%1 (%2 tabs)").arg(title).arg(folder_tabs.size()));
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::DeskFolder));
        item->setData(ROW_DESK_FOLDER_ID_ROLE, static_cast<qulonglong>(folder_id));
        item->setData(ROW_DEPTH_ROLE, depth);
        item->setData(ROW_TITLE_ROLE, title);
        if (show_effective_mode)
            item->setData(ROW_PARENT_PREFIX_ROLE, desk_folder_path_prefix(folder_id, false));
        item->setData(ROW_DESCENDANT_COUNT_ROLE, static_cast<int>(folder_tabs.size()));
        item->setData(ROW_IS_COLLAPSED_ROLE, is_collapsed);
        item->setData(ROW_IS_CURRENT_ROLE, is_collapsed && contains_current);
        item->setData(ROW_IN_OTHER_WINDOW_ROLE, is_collapsed && !contains_current && contains_other_window_current);
        item->setData(ROW_IS_FADED_ROLE, !any_loaded);
        item->setData(ROW_AUDIO_ROLE, is_collapsed ? audio_state : AUDIO_STATE_NONE);
        item->setData(ROW_MIC_ACTIVE_ROLE, is_collapsed && mic_active);
        auto display_mode = show_effective_mode ? m_tab_tree.folder_mode(folder_id) : m_tab_tree.own_folder_mode(folder_id);
        item->setData(ROW_SESSION_MODE_ROLE, to_underlying(display_mode));
        return m_desk_rows->count() - 1;
    };

    auto add_tab_row = [&](BlujayTabTree::DeskEntry const& entry) -> int {
        auto* tab = static_cast<Tab*>(entry.tab);
        connect(tab, &Tab::title_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::favicon_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::audio_state_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::capture_in_use_changed, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);
        connect(tab, &Tab::loaded, this, &BlujayOverlay::schedule_rows_refresh, Qt::UniqueConnection);

        auto display_title = display_title_for_tab(tab);
        auto url = qstring_from_ak_string(tab->url().serialize());
        listed_urls.insert(url);

        ensure_section_header();

        int audio_state = AUDIO_STATE_NONE;
        bool mic_active = false;
        if (tab->is_loaded()) {
            if (tab->view().page_mute_state() == Web::HTML::MuteState::Muted)
                audio_state = AUDIO_STATE_MUTED;
            else if (tab->view().tab_indicator_visible(WebView::TabIndicator::PlayingAudio))
                audio_state = AUDIO_STATE_PLAYING;
            mic_active = tab->view().tab_indicator_visible(WebView::TabIndicator::UsingMicrophone);
        }

        bool in_other_window = is_tab_visible_in_other_window(tab);

        auto* item = new QListWidgetItem(tab->favicon(), display_title, m_desk_rows);
        item->setToolTip(in_other_window ? tr("%1 (open in another window)").arg(url) : url);
        item->setData(ROW_KIND_ROLE, to_underlying(RowKind::OpenTab));
        item->setData(ROW_URL_ROLE, url);
        item->setData(ROW_TAB_PTR_ROLE, static_cast<qulonglong>(reinterpret_cast<quintptr>(tab)));
        item->setData(ROW_DEPTH_ROLE, shows_tree ? static_cast<int>(entry.depth) : 0);
        item->setData(ROW_TITLE_ROLE, display_title);
        if (!shows_tree)
            item->setData(ROW_PARENT_PREFIX_ROLE, parent_prefix_for(tab));
        item->setData(ROW_IS_CURRENT_ROLE, tab == m_tab_under_overlay);
        item->setData(ROW_IN_OTHER_WINDOW_ROLE, in_other_window);
        item->setData(ROW_IS_FADED_ROLE, !tab->is_loaded());
        item->setData(ROW_AUDIO_ROLE, audio_state);
        item->setData(ROW_MIC_ACTIVE_ROLE, mic_active);
        item->setData(ROW_DESCENDANT_COUNT_ROLE, shows_tree ? static_cast<int>(entry.descendant_count) : 0);
        item->setData(ROW_IS_COLLAPSED_ROLE, shows_tree && entry.is_collapsed);
        auto tab_mode = mode_of_tab(tab);
        bool show_tab_mode_pill = false;
        if (tab_mode != BlujayTabTree::FolderMode::Default) {
            if (!shows_tree) {
                show_tab_mode_pill = true;
            } else if (auto* parent = parent_tab_of(tab)) {
                show_tab_mode_pill = mode_of_tab(parent) != tab_mode || parent->session_key() != tab->session_key();
            } else if (auto folder_id = m_tab_tree.folder_of(tab); folder_id.has_value()) {
                show_tab_mode_pill = m_tab_tree.folder_mode(*folder_id) != tab_mode || m_tab_tree.folder_session_key(*folder_id) != tab->session_key();
            } else {
                show_tab_mode_pill = true;
            }
        }
        item->setData(ROW_SESSION_MODE_ROLE, show_tab_mode_pill ? to_underlying(tab_mode) : to_underlying(BlujayTabTree::FolderMode::Default));
        return m_desk_rows->count() - 1;
    };

    if (is_filtering && !is_switcher) {
        struct FilteredDeskItem {
            bool is_folder { false };
            BlujayTabTree::DeskFolderId folder_id { 0 };
            BlujayTabTree::DeskEntry entry {};
            i32 score { 0 };
            size_t original_order { 0 };
        };

        auto filter_ak = ak_string_from_qstring(filter);
        Vector<FilteredDeskItem> matched_desk_items;
        size_t next_order = 0;

        for (auto const& entry : ordered_desk_entries(false, false)) {
            if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder)
                continue;
            auto* tab = static_cast<Tab*>(entry.tab);
            auto url = qstring_from_ak_string(tab->url().serialize());
            listed_urls.insert(url);
            auto title_ak = ak_string_from_qstring(display_title_for_tab(tab));
            auto url_ak = ak_string_from_qstring(url);
            auto score = score_blujay_filter_match(filter_ak, {
                .kind = BlujayMatchKind::DeskTab,
                .title = title_ak,
                .url = url_ak,
            });
            if (score.has_value()) {
                matched_desk_items.append({
                    .is_folder = false,
                    .entry = entry,
                    .score = *score,
                    .original_order = next_order++,
                });
            }
        }

        for (auto folder_id : m_tab_tree.all_folder_ids()) {
            if (m_tab_tree.folder_tabs_preorder(folder_id, live_tabs).is_empty())
                continue;
            auto title_ak = ak_string_from_qstring(display_title_for_desk_folder(folder_id));
            auto score = score_blujay_filter_match(filter_ak, {
                .kind = BlujayMatchKind::DeskFolder,
                .title = title_ak,
            });
            if (score.has_value()) {
                matched_desk_items.append({
                    .is_folder = true,
                    .folder_id = folder_id,
                    .score = *score,
                    .original_order = next_order++,
                });
            }
        }

        quick_sort(matched_desk_items, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.original_order < b.original_order;
        });

        for (auto const& matched : matched_desk_items) {
            int row = matched.is_folder
                ? add_desk_folder_row(matched.folder_id, 0, true, true)
                : add_tab_row(matched.entry);
            if (row >= 0 && result.best_match.row < 0 && (allow_folder_first || !matched.is_folder)) {
                result.best_match = { .row = row, .score = matched.score };
            }
        }
    } else {
        for (auto const& entry : ordered_desk_entries(shows_tree, shows_tree)) {
            if (entry.kind == BlujayTabTree::DeskEntry::Kind::Folder)
                add_desk_folder_row(entry.folder_id, shows_tree ? static_cast<int>(entry.depth) : 0, entry.is_collapsed, false);
            else
                add_tab_row(entry);
        }
    }

    if (is_filtering && !is_switcher) {
        auto matches_are_current = m_history_query == filter;
        auto const& search_settings = Application::settings().search_engine_settings();
        auto filter_ak = ak_string_from_qstring(filter);

        auto add_history_section = [&]() {
            QListWidgetItem* history_header = nullptr;
            int history_count = 0;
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
                auto* item = new QListWidgetItem(row.icon, display_title, m_desk_rows);
                item->setToolTip(row.url);
                item->setData(ROW_KIND_ROLE, to_underlying(RowKind::History));
                item->setData(ROW_URL_ROLE, row.url);
                item->setData(ROW_TITLE_ROLE, display_title);
            }
        };

        auto add_verbatim_search_row = [&](QString const& engine_name) {
            auto label = tr("Search %1 for “%2”").arg(engine_name, text);
            auto* item = new QListWidgetItem(label, m_desk_rows);
            item->setToolTip(label);
            item->setData(ROW_KIND_ROLE, to_underlying(RowKind::SearchSuggestion));
            item->setData(ROW_URL_ROLE, text);
            item->setData(ROW_TITLE_ROLE, label);
            item->setData(ROW_IS_VERBATIM_SEARCH_ROLE, true);
            result.verbatim_row = m_desk_rows->count() - 1;
        };

        auto add_search_section = [&](bool include_verbatim_search, QString const& header_title) {
            if (!search_settings.engine.has_value())
                return;
            auto engine_name = qstring_from_ak_string(search_settings.engine->name);
            QListWidgetItem* suggestions_header = nullptr;
            int suggestions_count = 0;

            auto ensure_search_header = [&]() {
                if (!suggestions_header)
                    suggestions_header = add_header(header_title);
                ++suggestions_count;
                suggestions_header->setData(ROW_HEADER_COUNT_ROLE, suggestions_count);
            };

            if (include_verbatim_search) {
                ensure_search_header();
                add_verbatim_search_row(engine_name);
            }

            if (search_settings.suggestions) {
                int remote_count = 0;
                for (auto const& query : m_search_suggestions) {
                    if (remote_count >= MAX_OVERLAY_SEARCH_SUGGESTIONS)
                        break;
                    auto query_ak = ak_string_from_qstring(query);
                    if (query_ak.bytes_as_string_view().equals_ignoring_ascii_case(filter_ak))
                        continue;
                    if (!matches_are_current && !WebView::remote_autocomplete_suggestion_matches_input(query_ak, filter_ak))
                        continue;
                    ensure_search_header();
                    auto* item = new QListWidgetItem(query, m_desk_rows);
                    item->setToolTip(tr("Search %1 for “%2”").arg(engine_name, query));
                    item->setData(ROW_KIND_ROLE, to_underlying(RowKind::SearchSuggestion));
                    item->setData(ROW_URL_ROLE, query);
                    item->setData(ROW_TITLE_ROLE, query);
                    ++remote_count;
                }
            }
        };

        auto engine_name = search_settings.engine.has_value()
            ? qstring_from_ak_string(search_settings.engine->name)
            : QString {};

        if (looks_like_url) {
            add_history_section();
            add_search_section(false, tr("Search suggestions"));
        } else if (tabs_count == 0) {
            // With no Desk matches, keep only the single verbatim search action at the top so History sits right underneath.
            if (search_settings.engine.has_value())
                add_verbatim_search_row(engine_name);
            add_history_section();
            add_search_section(false, tr("Search suggestions"));
        } else {
            // History always takes precedence over external search suggestions.
            add_history_section();
            add_search_section(true, tr("Search with %1").arg(engine_name));
        }
    }

    if (m_desk_rows->count() == 0 && is_filtering) {
        auto* empty = new QListWidgetItem(tr("No matching Desk tabs or history"), m_desk_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    } else if (m_desk_rows->count() == 0 && !is_switcher && m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
        auto* empty = new QListWidgetItem(tr("Type a URL or search above to open the first tab in this folder"), m_desk_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    }

    return result;
}

BlujayOverlay::BestFilterMatch BlujayOverlay::rebuild_shelf_rows(bool is_switcher, bool is_filtering, bool allow_folder_first, QString const& filter, QSet<QString> const& open_urls, QSet<QString>& listed_urls)
{
    BestFilterMatch best_match;
    m_shelf_rows->clear();
    m_shelf_rows->set_drag_drop_enabled(!is_filtering && !is_switcher);
    if (is_switcher)
        return best_match;

    auto& store = Application::bookmark_store();
    auto const& root_items = store.root_items();

    auto favicon_for_bookmark = [&](BookmarkItem::Bookmark const& bookmark) -> QIcon {
        if (bookmark.favicon_hash.has_value())
            return icon_from_png(store.favicon_png(*bookmark.favicon_hash));
        return {};
    };

    auto is_bookmark_live_on_desk = [&](BookmarkItem::Bookmark const& bookmark, ShelfFolderSession const& session, QString const& serialized_url) -> bool {
        if (session.mode == BlujayTabTree::FolderMode::Private)
            return false;
        if (session.mode == BlujayTabTree::FolderMode::Isolated) {
            if (!session.container_id.has_value() || session.container_id->is_empty())
                return false;
            return find_open_tab_with_url(bookmark.url, WebView::IsPrivate::No, session.container_id) != nullptr;
        }
        if (!open_urls.contains(serialized_url))
            return false;
        return find_open_tab_with_url(bookmark.url, WebView::IsPrivate::No, Optional<String> {}) != nullptr;
    };

    if (is_filtering) {
        struct FilteredShelfItem {
            bool is_folder { false };
            QString title {};
            QString url {};
            QString parent_prefix {};
            QString shelf_id {};
            QString parent_id {};
            int sibling_index { 0 };
            int descendant_count { 0 };
            bool is_collapsed { false };
            bool is_live_on_desk { false };
            BlujayTabTree::FolderMode session_mode { BlujayTabTree::FolderMode::Default };
            QIcon icon {};
            i32 score { 0 };
            size_t original_order { 0 };
        };

        auto filter_ak = ak_string_from_qstring(filter);
        Vector<FilteredShelfItem> matched_items;
        size_t next_order = 0;

        auto walk_filter = [&](auto& self, Vector<BookmarkItem> const& items, QString const& folder_path, QString const& parent_id) -> void {
            for (size_t i = 0; i < items.size(); ++i) {
                auto const& entry = items[i];
                if (entry.is_folder()) {
                    auto const& folder = entry.folder();
                    auto name = folder.title.has_value() && !folder.title->is_empty() ? qstring_from_ak_string(*folder.title) : tr("Untitled folder");
                    auto next_path = folder_path.isEmpty() ? name : folder_path + QStringLiteral(" › ") + name;
                    auto name_ak = ak_string_from_qstring(name);
                    auto folder_path_ak = ak_string_from_qstring(folder_path);
                    auto score = score_blujay_filter_match(filter_ak, {
                        .kind = BlujayMatchKind::ShelfFolder,
                        .title = name_ak,
                        .folder_path = folder_path_ak,
                    });
                    if (score.has_value()) {
                        matched_items.append({
                            .is_folder = true,
                            .title = name,
                            .parent_prefix = folder_path.isEmpty() ? QString {} : folder_path + QStringLiteral(" › "),
                            .shelf_id = qstring_from_ak_string(entry.id),
                            .parent_id = parent_id,
                            .sibling_index = static_cast<int>(i),
                            .descendant_count = count_shelf_items(folder.children),
                            .is_collapsed = m_collapsed_shelf_folders.contains(entry.id),
                            .session_mode = shelf_folder_session(entry.id).mode,
                            .score = *score,
                            .original_order = next_order++,
                        });
                    }
                    self(self, folder.children, next_path, qstring_from_ak_string(entry.id));
                } else {
                    auto const& bookmark = entry.bookmark();
                    auto url = qstring_from_ak_string(bookmark.url.serialize());
                    listed_urls.insert(url);
                    auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;
                    auto title_ak = ak_string_from_qstring(title);
                    auto url_ak = ak_string_from_qstring(url);
                    auto folder_path_ak = ak_string_from_qstring(folder_path);
                    auto score = score_blujay_filter_match(filter_ak, {
                        .kind = BlujayMatchKind::ShelfBookmark,
                        .title = title_ak,
                        .url = url_ak,
                        .folder_path = folder_path_ak,
                    });
                    if (!score.has_value())
                        continue;
                    auto effective_session = shelf_item_session(entry.id);
                    matched_items.append({
                        .is_folder = false,
                        .title = title,
                        .url = url,
                        .parent_prefix = folder_path.isEmpty() ? QString {} : folder_path + QStringLiteral(" › "),
                        .shelf_id = qstring_from_ak_string(entry.id),
                        .parent_id = parent_id,
                        .sibling_index = static_cast<int>(i),
                        .is_live_on_desk = is_bookmark_live_on_desk(bookmark, effective_session, url),
                        .session_mode = effective_session.mode,
                        .icon = favicon_for_bookmark(bookmark),
                        .score = *score,
                        .original_order = next_order++,
                    });
                }
            }
        };
        walk_filter(walk_filter, root_items, {}, {});

        quick_sort(matched_items, [](auto const& a, auto const& b) {
            if (a.score != b.score)
                return a.score > b.score;
            return a.original_order < b.original_order;
        });

        for (auto const& matched : matched_items) {
            QListWidgetItem* row_item = nullptr;
            if (matched.is_folder) {
                row_item = new QListWidgetItem(matched.title, m_shelf_rows);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::ShelfFolder));
                row_item->setData(ROW_TITLE_ROLE, matched.title);
                row_item->setData(ROW_PARENT_PREFIX_ROLE, matched.parent_prefix);
                row_item->setData(ROW_SHELF_ID_ROLE, matched.shelf_id);
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, matched.parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, matched.sibling_index);
                row_item->setData(ROW_DESCENDANT_COUNT_ROLE, matched.descendant_count);
                row_item->setData(ROW_IS_COLLAPSED_ROLE, matched.is_collapsed);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(matched.session_mode));
            } else {
                row_item = new QListWidgetItem(matched.icon, matched.title, m_shelf_rows);
                row_item->setToolTip(matched.url);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
                row_item->setData(ROW_URL_ROLE, matched.url);
                row_item->setData(ROW_TITLE_ROLE, matched.title);
                row_item->setData(ROW_PARENT_PREFIX_ROLE, matched.parent_prefix);
                row_item->setData(ROW_SHELF_ID_ROLE, matched.shelf_id);
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, matched.parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, matched.sibling_index);
                row_item->setData(ROW_IS_LIVE_ON_DESK_ROLE, matched.is_live_on_desk);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(matched.session_mode));
            }
            int row = m_shelf_rows->count() - 1;
            if (best_match.row < 0 && (allow_folder_first || !matched.is_folder))
                best_match = { .row = row, .score = matched.score };
        }

        if (matched_items.is_empty()) {
            auto* empty = new QListWidgetItem(tr("No matching Shelf items"), m_shelf_rows);
            empty->setFlags(Qt::NoItemFlags);
            empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
        }
        return best_match;
    }

    auto shows_numbers = !is_filtering && !is_switcher && !m_is_editing;
    int shelf_number = 0;

    auto walk_tree = [&](auto& self, Vector<BookmarkItem> const& items, int depth, QString const& parent_id) -> void {
        for (size_t i = 0; i < items.size(); ++i) {
            auto const& entry = items[i];
            if (entry.is_folder()) {
                auto const& folder = entry.folder();
                auto name = folder.title.has_value() && !folder.title->is_empty() ? qstring_from_ak_string(*folder.title) : tr("Untitled folder");
                bool collapsed = m_collapsed_shelf_folders.contains(entry.id);

                auto* row_item = new QListWidgetItem(name, m_shelf_rows);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::ShelfFolder));
                row_item->setData(ROW_TITLE_ROLE, name);
                row_item->setData(ROW_DEPTH_ROLE, depth);
                row_item->setData(ROW_SHELF_ID_ROLE, qstring_from_ak_string(entry.id));
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, static_cast<int>(i));
                row_item->setData(ROW_DESCENDANT_COUNT_ROLE, static_cast<int>(folder.children.size()));
                row_item->setData(ROW_IS_COLLAPSED_ROLE, collapsed);
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(shelf_folder_session(entry.id).mode));

                if (!collapsed)
                    self(self, folder.children, depth + 1, qstring_from_ak_string(entry.id));
            } else {
                auto const& bookmark = entry.bookmark();
                auto url = qstring_from_ak_string(bookmark.url.serialize());
                listed_urls.insert(url);
                auto title = bookmark.title.has_value() && !bookmark.title->is_empty() ? qstring_from_ak_string(*bookmark.title) : url;
                int number = (shows_numbers && ++shelf_number <= 9) ? shelf_number : 0;

                auto direct_session = m_shelf_folder_sessions.get(entry.id).value_or(ShelfFolderSession {});
                auto effective_session = shelf_item_session(entry.id);
                auto* row_item = new QListWidgetItem(favicon_for_bookmark(bookmark), title, m_shelf_rows);
                row_item->setToolTip(url);
                row_item->setData(ROW_KIND_ROLE, to_underlying(RowKind::Bookmark));
                row_item->setData(ROW_URL_ROLE, url);
                row_item->setData(ROW_TITLE_ROLE, title);
                row_item->setData(ROW_DEPTH_ROLE, depth);
                row_item->setData(ROW_NUMBER_ROLE, number);
                row_item->setData(ROW_SHELF_ID_ROLE, qstring_from_ak_string(entry.id));
                row_item->setData(ROW_SHELF_PARENT_ID_ROLE, parent_id);
                row_item->setData(ROW_SHELF_SIBLING_INDEX_ROLE, static_cast<int>(i));
                row_item->setData(ROW_IS_LIVE_ON_DESK_ROLE, is_bookmark_live_on_desk(bookmark, effective_session, url));
                row_item->setData(ROW_SESSION_MODE_ROLE, to_underlying(direct_session.mode));
            }
        }
    };
    walk_tree(walk_tree, root_items, 0, {});

    if (m_shelf_rows->count() == 0) {
        auto* empty = new QListWidgetItem(tr("Your Shelf is empty.\nDrag a tab here, press S to save, or G for a folder."), m_shelf_rows);
        empty->setFlags(Qt::NoItemFlags);
        empty->setData(ROW_IS_EMPTY_STATE_ROLE, true);
    }
    return best_match;
}

void BlujayOverlay::rebuild_rows()
{
    m_desk_rows->clear_middle_press();
    m_shelf_rows->clear_middle_press();

    auto is_switcher = m_mode == Mode::Switcher;
    auto text = is_switcher ? QString {} : m_location->text().trimmed();
    auto is_filtering = m_is_editing && !text.isEmpty() && text != m_filled_address;
    auto filter = is_filtering ? text : QString {};
    auto has_pending_pasted_url = m_pending_pasted_url.has_value()
        && text == qstring_from_ak_string(m_pending_pasted_url->serialize());
    auto looks_like_url = is_filtering
        && (has_pending_pasted_url || should_prioritize_blujay_literal_url(ak_string_from_qstring(text)));
    auto allow_folder_first = m_mode == Mode::NewTab;

    m_desk_delegate->set_filtering(is_filtering);
    m_shelf_delegate->set_filtering(is_filtering);

    // Collect currently open URLs so Shelf favorites can display a subtle live dot.
    // Keep private tabs out of normal live-dot indicators unless stepped into that private folder.
    QSet<QString> open_urls;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i)) {
                if (tab->is_private() == WebView::IsPrivate::Yes
                    && (!is_in_private_scope() || m_tab_tree.folder_of(tab) != m_task_scope_folder_id)) {
                    continue;
                }
                open_urls.insert(qstring_from_ak_string(tab->url().serialize()));
            }
        }
    }

    // Build Shelf first so listed_urls includes Shelf URLs when deduplicating deeper History on the Desk.
    QSet<QString> listed_urls;
    auto shelf_best = rebuild_shelf_rows(is_switcher, is_filtering, allow_folder_first, filter, open_urls, listed_urls);
    auto desk_result = rebuild_desk_rows(is_switcher, is_filtering, looks_like_url, allow_folder_first, text, filter, listed_urls);

    update_pane_headers();

    if (is_filtering) {
        int desk_first = first_selectable_row(m_desk_rows);
        int shelf_first = first_selectable_row(m_shelf_rows);
        int desk_target = desk_first;
        int shelf_target = shelf_first;

        if (looks_like_url && desk_result.verbatim_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.verbatim_row;
        } else if (desk_result.best_match.row >= 0 || shelf_best.row >= 0) {
            bool shelf_wins = shelf_best.row >= 0
                && (desk_result.best_match.row < 0 || shelf_best.score > desk_result.best_match.score);
            if (shelf_wins) {
                m_active_pane = Pane::Shelf;
                shelf_target = shelf_best.row;
            } else {
                m_active_pane = Pane::Desk;
                desk_target = desk_result.best_match.row;
            }
        } else if (desk_result.verbatim_row >= 0) {
            m_active_pane = Pane::Desk;
            desk_target = desk_result.verbatim_row;
        } else {
            if (m_active_pane == Pane::Desk && desk_first < 0 && shelf_first >= 0)
                m_active_pane = Pane::Shelf;
            else if (m_active_pane == Pane::Shelf && shelf_first < 0 && desk_first >= 0)
                m_active_pane = Pane::Desk;
        }

        m_desk_delegate->set_active_pane(m_active_pane == Pane::Desk);
        m_shelf_delegate->set_active_pane(m_active_pane == Pane::Shelf);
        update_pane_headers();

        if (desk_target >= 0)
            m_desk_rows->setCurrentRow(desk_target);
        if (shelf_target >= 0)
            m_shelf_rows->setCurrentRow(shelf_target);
        sync_location_to_selection();
    } else {
        m_desk_rows->setCurrentRow(-1);
        for (int i = 0; i < m_desk_rows->count(); ++i) {
            if (tab_from_item(m_desk_rows->item(i)) == m_tab_under_overlay) {
                select_row(m_desk_rows, i);
                break;
            }
        }
        // If the active page sits inside a collapsed Desk folder, highlight that Desk folder row.
        if (!m_desk_rows->currentItem() && m_tab_under_overlay) {
            if (auto folder_id = m_tab_tree.folder_of(m_tab_under_overlay.data()); folder_id.has_value()) {
                for (int i = 0; i < m_desk_rows->count(); ++i) {
                    auto* candidate = m_desk_rows->item(i);
                    if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                        && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *folder_id) {
                        select_row(m_desk_rows, i);
                        break;
                    }
                }
            }
        }
        if (!m_desk_rows->currentItem()) {
            if (int first = first_selectable_row(m_desk_rows); first >= 0)
                m_desk_rows->setCurrentRow(first);
        }
        if (int first = first_selectable_row(m_shelf_rows); first >= 0)
            m_shelf_rows->setCurrentRow(first);
        sync_location_to_selection();
    }
}

void BlujayOverlay::select_row(BlujayOverlayList* list, int row)
{
    if (!list || row < 0 || row >= list->count())
        return;
    if (!(list->item(row)->flags() & Qt::ItemIsSelectable))
        return;
    list->setCurrentRow(row);
    list->scrollToItem(list->item(row));
    if (list == active_list())
        sync_location_to_selection();
}

void BlujayOverlay::select_row(int row)
{
    select_row(active_list(), row);
}

void BlujayOverlay::sync_location_to_selection()
{
    if (m_is_editing || m_mode != Mode::CurrentTab)
        return;
    auto preview = active_list()->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay);
    if (preview.isEmpty() && m_active_pane == Pane::Desk)
        preview = address_of(m_tab_under_overlay);
    m_filled_address = preview;
    if (m_location->text() != m_filled_address) {
        m_location->setText(m_filled_address);
        m_location->setCursorPosition(0);
    }
}

void BlujayOverlay::move_selection(int delta)
{
    auto* list = active_list();
    auto count = list->count();
    if (count == 0)
        return;
    auto row = list->currentRow();
    for (int i = 0; i < count; ++i) {
        row = row < 0 ? (delta > 0 ? 0 : count - 1) : (row + delta + count) % count;
        if (list->item(row)->flags() & Qt::ItemIsSelectable) {
            select_row(list, row);
            return;
        }
    }
}

void BlujayOverlay::record_overlay_engagement(QString const& typed_input, u8 pick_kind, StringView destination)
{
    if (!m_is_editing || m_mode == Mode::Switcher || is_private_context())
        return;
    auto trimmed = typed_input.trimmed();
    if (trimmed.isEmpty() || trimmed == m_filled_address)
        return;
    if (auto engagement = make_blujay_overlay_engagement(ak_string_from_qstring(trimmed), static_cast<BlujayPickKind>(pick_kind), destination); engagement.has_value())
        m_autocomplete->record_engagement(engagement.release_value());
}

void BlujayOverlay::activate_selected_row(bool in_new_tab)
{
    auto* list = active_list();
    auto* item = list->currentItem();
    auto text = m_location->text().trimmed();

    if (!item) {
        if (text.isEmpty()) {
            close();
            return;
        }
        auto text_ak = ak_string_from_qstring(text);
        if (auto url = WebView::sanitize_url(text_ak, Application::settings().search_engine_settings().engine); url.has_value()) {
            record_overlay_engagement(text, to_underlying(BlujayPickKind::Go), text_ak);
            navigate_to(*url, in_new_tab);
        }
        return;
    }

    auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
    auto row_url = ak_string_from_qstring(item->data(ROW_URL_ROLE).toString());

    switch (kind) {
    case RowKind::OpenTab:
        if (auto* tab = tab_from_item(item)) {
            if (m_task_scope_folder_id.has_value() && !m_tab_tree.is_tab_in_folder(tab, *m_task_scope_folder_id))
                set_task_scope_folder({});
            record_overlay_engagement(text, to_underlying(BlujayPickKind::OpenTab), tab->url().serialize());
            activate_desk_tab(tab);
        }
        close();
        return;
    case RowKind::DeskFolder: {
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
        if (m_tab_tree.has_folder(folder_id)) {
            if (m_is_editing)
                stop_editing();
            set_task_scope_folder(folder_id);
            m_tab_tree.set_folder_collapsed(folder_id, false);
            schedule_persist_tab_tree();
            rebuild_rows();
            update_hint();
        }
        return;
    }
    case RowKind::Go:
        if (auto url = WebView::sanitize_url(row_url, Application::settings().search_engine_settings().engine); url.has_value()) {
            record_overlay_engagement(text, to_underlying(BlujayPickKind::Go), row_url);
            navigate_to(*url, in_new_tab);
        }
        return;
    case RowKind::ShelfFolder: {
        auto folder_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
        auto is_filtering = m_is_editing && !text.isEmpty() && text != m_filled_address;
        if (in_new_tab) {
            open_shelf_folder_all(folder_id);
        } else if (is_filtering) {
            // When picked from a filtered list, exit filtering and reveal the expanded folder on the Shelf.
            auto folder_id_qstr = qstring_from_ak_string(folder_id);
            m_collapsed_shelf_folders.remove(folder_id);
            persist_shelf_state();
            stop_editing();
            set_active_pane(Pane::Shelf, false);
            for (int row = 0; row < m_shelf_rows->count(); ++row) {
                auto* candidate = m_shelf_rows->item(row);
                if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::ShelfFolder
                    && candidate->data(ROW_SHELF_ID_ROLE).toString() == folder_id_qstr) {
                    select_row(m_shelf_rows, row);
                    break;
                }
            }
        } else {
            if (m_collapsed_shelf_folders.remove(folder_id)) {
                // expanded
            } else {
                m_collapsed_shelf_folders.set(folder_id);
            }
            persist_shelf_state();
            rebuild_rows_keeping_current_item();
        }
        return;
    }
    case RowKind::Bookmark:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value()) {
            auto shelf_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
            auto item_session = shelf_item_session(shelf_id);
            bool item_has_special_mode = item_session.mode != BlujayTabTree::FolderMode::Default;
            if (item_session.mode != BlujayTabTree::FolderMode::Private)
                record_overlay_engagement(text, to_underlying(BlujayPickKind::Bookmark), url->serialize());
            if (!item_has_special_mode && m_pending_new_tab_mode == BlujayTabTree::FolderMode::Default && m_mode == Mode::CurrentTab && m_is_editing && !in_new_tab)
                navigate_to(*url, false);
            else
                open_shelf_url(*url, in_new_tab, item_session);
        }
        return;
    case RowKind::History:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value()) {
            record_overlay_engagement(text, to_underlying(BlujayPickKind::History), url->serialize());
            bool open_fresh = in_new_tab || m_mode == Mode::NewTab;
            if (open_fresh)
                open_shelf_url(*url, in_new_tab);
            else
                navigate_to(*url, false);
        }
        return;
    case RowKind::SearchSuggestion:
        if (auto url = url_for_blujay_search_suggestion(row_url, Application::settings().search_engine_settings().engine); url.has_value()) {
            auto pick_kind = item->data(ROW_IS_VERBATIM_SEARCH_ROLE).toBool() ? BlujayPickKind::Go : BlujayPickKind::SearchSuggestion;
            record_overlay_engagement(text, to_underlying(pick_kind), row_url);
            navigate_to(*url, in_new_tab);
        }
        return;
    }
}

void BlujayOverlay::handle_item_clicked(Pane pane, QListWidgetItem& item, QPoint click_pos)
{
    if (m_inline_edit_kind != InlineEditKind::None) {
        commit_inline_edit();
        return;
    }

    auto* list = list_for_pane(pane);
    auto index = list->indexFromItem(&item);
    if (pane == Pane::Desk && m_desk_delegate->row_has_hover_close(index)) {
        auto close_rect = m_desk_delegate->close_button_rect_for(list->visualItemRect(&item));
        if (close_rect.contains(click_pos)) {
            close_tab(tab_from_item(&item));
            return;
        }
    }

    set_active_pane(pane, false);
    list->setCurrentItem(&item);
    sync_location_to_selection();

    auto* delegate = pane == Pane::Desk ? m_desk_delegate : m_shelf_delegate;
    if (OverlayRowDelegate::row_has_chevron(index)) {
        auto chevron_rect = delegate->chevron_rect_for(list->visualItemRect(&item), item.data(ROW_DEPTH_ROLE).toInt());
        if (chevron_rect.contains(click_pos)) {
            toggle_collapse_selected();
            return;
        }
    }

    activate_selected_row(QApplication::keyboardModifiers() & Qt::ControlModifier);
}

void BlujayOverlay::handle_item_double_clicked(Pane pane, QListWidgetItem& item)
{
    set_active_pane(pane, false);
    list_for_pane(pane)->setCurrentItem(&item);
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    if (pane == Pane::Desk && (kind == RowKind::DeskFolder || item.data(ROW_DESCENDANT_COUNT_ROLE).toInt() > 0)) {
        step_into_selected_task();
        return;
    }
    activate_selected_row(false);
}

void BlujayOverlay::handle_middle_click(Pane pane, QListWidgetItem& item)
{
    set_active_pane(pane, false);
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::OpenTab) {
        close_tab(tab_from_item(&item));
        return;
    }
    list_for_pane(pane)->setCurrentItem(&item);
    activate_selected_row(true);
}

QMenu* BlujayOverlay::create_overlay_menu()
{
    if (m_context_menu)
        m_context_menu->close();

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto menu_bg = m_colors.field_background.isValid() ? m_colors.field_background : palette().color(QPalette::Base);
    menu_bg.setAlpha(248);
    auto menu_border = with_alpha(m_colors.field_border.isValid() ? m_colors.field_border : palette().color(QPalette::Mid), 0.85);
    auto item_hover = m_colors.selection.isValid() ? m_colors.selection : palette().color(QPalette::Highlight);
    auto item_hover_text = m_colors.selection_text.isValid() ? m_colors.selection_text : palette().color(QPalette::HighlightedText);
    auto separator_color = with_alpha(m_colors.guide.isValid() ? m_colors.guide : palette().color(QPalette::Mid), 0.30);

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
        QMenu::separator {
            height: 1px;
            background: %7;
            margin: 5px 8px;
        }
    )")
                            .arg(qss_color(menu_bg), qss_color(m_colors.text), qss_color(menu_border),
                                qss_color(item_hover), qss_color(item_hover_text), qss_color(m_colors.muted_text),
                                qss_color(separator_color)));

    connect(menu, &QMenu::aboutToHide, this, [this] {
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && m_inline_edit_kind == InlineEditKind::None)
                reclaim_focus();
        });
    });

    m_context_menu = menu;
    return menu;
}

void BlujayOverlay::show_row_context_menu(Pane pane, QListWidgetItem& item, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;
    if (m_inline_edit_kind != InlineEditKind::None)
        commit_inline_edit();

    set_active_pane(pane, false);
    auto* list = list_for_pane(pane);
    list->setCurrentItem(&item);
    sync_location_to_selection();

    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    auto* menu = create_overlay_menu();

    switch (kind) {
    case RowKind::OpenTab: {
        auto* tab = tab_from_item(&item);
        if (!tab) {
            menu->deleteLater();
            return;
        }
        bool has_children = nested_tabs_enabled() && m_tab_tree.has_children(tab);
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();

        if (tab->is_loaded()) {
            connect(menu->addAction(tr("Reload")), &QAction::triggered, this, [this] { reload_selected_tab(false); });
            connect(menu->addAction(tr("Hard Reload")), &QAction::triggered, this, [this] { reload_selected_tab(true); });
        }
        connect(menu->addAction(tr("Edit Address")), &QAction::triggered, this, [this] { start_editing(Mode::CurrentTab, true); });
        connect(menu->addAction(tr("Rename Tab…")), &QAction::triggered, this, [this] { rename_selected_item(); });

        if (!m_task_scope_folder_id.has_value()) {
            connect(menu->addAction(has_children ? tr("Step Into Branch") : tr("Move Into Desk Folder")), &QAction::triggered, this, [this] {
                step_into_selected_task();
            });
        }
        if (has_children) {
            connect(menu->addAction(is_collapsed ? tr("Expand Children") : tr("Collapse Children")), &QAction::triggered, this, [this] {
                toggle_collapse_selected();
            });
        }

        auto tab_mode = mode_of_tab(tab);
        if (tab_mode == BlujayTabTree::FolderMode::Default && !is_blank(tab->url())) {
            auto tab_url = tab->url();
            connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, tab_url] {
                open_url_in_private_tab(tab_url);
            });
            connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, tab_url] {
                open_url_in_isolated_tab(tab_url);
            });
        }
        if (tab_mode != BlujayTabTree::FolderMode::Default && tab->session_key().has_value() && !tab->session_key()->is_empty()) {
            auto key = *tab->session_key();
            auto priv = tab->is_private();
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, priv, key] {
                clear_session_site_data(priv, key, tr("Cleared cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Save to Shelf")), &QAction::triggered, this, [this] { save_selected_to_shelf(false); });
        if (has_children)
            connect(menu->addAction(tr("Save Branch as Shelf Folder")), &QAction::triggered, this, [this] { save_selected_to_shelf(true); });
        if (tab->is_loaded()) {
            bool is_muted = tab->view().page_mute_state() == Web::HTML::MuteState::Muted;
            connect(menu->addAction(is_muted ? tr("Unmute Tab") : tr("Mute Tab")), &QAction::triggered, this, [this] {
                toggle_mute_selected_tab();
            });
        }
        connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });

        menu->addSeparator();
        connect(menu->addAction(tr("Close Tab")), &QAction::triggered, this, [this] { close_selected_tab(); });
        if (tab_mode == BlujayTabTree::FolderMode::Default && !is_blank(tab->url())) {
            QPointer<Tab> tab_ptr = tab;
            connect(menu->addAction(tr("Close & Erase History")), &QAction::triggered, this, [this, tab_ptr] {
                if (tab_ptr)
                    close_tab_and_erase_history(tab_ptr);
            });
        }
        if (has_children)
            connect(menu->addAction(tr("Close Tab & Children")), &QAction::triggered, this, [this] { close_selected_branch(); });
        break;
    }
    case RowKind::DeskFolder: {
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(item.data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
        auto own_mode = m_tab_tree.own_folder_mode(folder_id);
        auto effective_mode = m_tab_tree.folder_mode(folder_id);
        auto parent_folder_id = m_tab_tree.parent_folder_of(folder_id);
        auto parent_effective_mode = parent_folder_id.has_value() ? m_tab_tree.folder_mode(*parent_folder_id) : BlujayTabTree::FolderMode::Default;
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
        connect(menu->addAction(tr("Step Into Folder")), &QAction::triggered, this, [this] { step_into_selected_task(); });
        connect(menu->addAction(is_collapsed ? tr("Expand Folder") : tr("Collapse Folder")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            start_new_folder_edit(Pane::Desk, folder_id);
        });
        connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(own_mode == target_mode);
            connect(action, &QAction::triggered, this, [this, folder_id, target_mode] {
                set_desk_folder_mode(folder_id, target_mode);
            });
        };
        if (parent_effective_mode == BlujayTabTree::FolderMode::Private) {
            add_mode_choice(tr("Inherit (Private)"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Private (Separate Session)"), BlujayTabTree::FolderMode::Private);
        } else if (parent_effective_mode == BlujayTabTree::FolderMode::Isolated) {
            add_mode_choice(tr("Inherit (Isolated)"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Isolated (Separate Cookies)"), BlujayTabTree::FolderMode::Isolated);
            add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        } else {
            add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
            add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
            add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        }
        if (effective_mode != BlujayTabTree::FolderMode::Default) {
            if (auto key = m_tab_tree.folder_session_key(folder_id); key.has_value() && !key->is_empty()) {
                auto priv = effective_mode == BlujayTabTree::FolderMode::Private ? WebView::IsPrivate::Yes : WebView::IsPrivate::No;
                connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, priv, key = *key] {
                    clear_session_site_data(priv, key, tr("Cleared folder cookies & site data"));
                });
            }
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Save Folder to Shelf")), &QAction::triggered, this, [this] { save_selected_to_shelf(false); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Close Folder")), &QAction::triggered, this, [this] { close_selected_tab(); });
        if (effective_mode == BlujayTabTree::FolderMode::Default) {
            connect(menu->addAction(tr("Close & Erase History")), &QAction::triggered, this, [this, folder_id] {
                close_desk_folder_and_erase_history(folder_id);
            });
        }
        break;
    }
    case RowKind::Bookmark: {
        auto bookmark_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto direct_session = m_shelf_folder_sessions.get(bookmark_id).value_or(ShelfFolderSession {});
        auto bookmark_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString()));
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (bookmark_url.has_value()) {
            connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, url = *bookmark_url] {
                open_url_in_private_tab(url);
            });
            connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, url = *bookmark_url] {
                open_url_in_isolated_tab(url);
            });
        }
        connect(menu->addAction(tr("Rename…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(direct_session.mode == target_mode);
            connect(action, &QAction::triggered, this, [this, bookmark_id, target_mode] {
                set_shelf_item_mode(bookmark_id, target_mode, false);
            });
        };
        add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
        add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
        add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        if (direct_session.mode == BlujayTabTree::FolderMode::Isolated && direct_session.container_id.has_value() && !direct_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *direct_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared container cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove from Shelf")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::ShelfFolder: {
        auto folder_id = ak_string_from_qstring(item.data(ROW_SHELF_ID_ROLE).toString());
        auto direct_session = m_shelf_folder_sessions.get(folder_id).value_or(ShelfFolderSession {});
        bool is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
        connect(menu->addAction(tr("Open All Tabs")), &QAction::triggered, this, [this, folder_id] {
            open_shelf_folder_all(folder_id);
        });
        connect(menu->addAction(is_collapsed ? tr("Expand Folder") : tr("Collapse Folder")), &QAction::triggered, this, [this] {
            toggle_collapse_selected();
        });
        connect(menu->addAction(tr("New Subfolder…")), &QAction::triggered, this, [this, folder_id] {
            m_inline_edit_desk_parent_folder_id.clear();
            m_inline_edit_parent_folder_id = folder_id;
            set_inline_edit_mode(BlujayTabTree::FolderMode::Default);
            m_inline_edit->setPlaceholderText(tr("Folder name (Tab to switch mode)"));
            start_inline_edit(InlineEditKind::NewShelfFolder, tr("New Shelf subfolder:"), {});
        });
        connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] { rename_selected_item(); });
        menu->addSeparator();
        auto* mode_menu = menu->addMenu(tr("Mode"));
        auto add_mode_choice = [&](QString const& label, BlujayTabTree::FolderMode target_mode) {
            auto* action = mode_menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(direct_session.mode == target_mode);
            connect(action, &QAction::triggered, this, [this, folder_id, target_mode] {
                set_shelf_item_mode(folder_id, target_mode, true);
            });
        };
        add_mode_choice(tr("Normal"), BlujayTabTree::FolderMode::Default);
        add_mode_choice(tr("Isolated (Own Cookies)"), BlujayTabTree::FolderMode::Isolated);
        add_mode_choice(tr("Private (No History)"), BlujayTabTree::FolderMode::Private);
        if (direct_session.mode == BlujayTabTree::FolderMode::Isolated && direct_session.container_id.has_value() && !direct_session.container_id->is_empty()) {
            connect(menu->addAction(tr("Clear Cookies & Site Data")), &QAction::triggered, this, [this, key = *direct_session.container_id] {
                clear_session_site_data(WebView::IsPrivate::No, key, tr("Cleared container cookies & site data"));
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Copy as Markdown")), &QAction::triggered, this, [this] { copy_selected_as_markdown(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Remove Folder")), &QAction::triggered, this, [this] { close_selected_tab(); });
        break;
    }
    case RowKind::History:
    case RowKind::SearchSuggestion:
    case RowKind::Go: {
        connect(menu->addAction(tr("Open")), &QAction::triggered, this, [this] { activate_selected_row(false); });
        connect(menu->addAction(tr("Open in New Tab")), &QAction::triggered, this, [this] { activate_selected_row(true); });
        if (kind == RowKind::History) {
            if (auto history_url = URL::Parser::basic_parse(ak_string_from_qstring(item.data(ROW_URL_ROLE).toString())); history_url.has_value()) {
                connect(menu->addAction(tr("Open in Private Tab")), &QAction::triggered, this, [this, url = *history_url] {
                    open_url_in_private_tab(url);
                });
                connect(menu->addAction(tr("Open in Isolated Tab")), &QAction::triggered, this, [this, url = *history_url] {
                    open_url_in_isolated_tab(url);
                });
            }
            menu->addSeparator();
            connect(menu->addAction(tr("Copy URL")), &QAction::triggered, this, [this] { copy_selected_url(); });
        }
        break;
    }
    }

    if (menu->isEmpty()) {
        menu->deleteLater();
        return;
    }
    menu->popup(global_pos);
}

void BlujayOverlay::show_header_context_menu(Pane pane, QPoint global_pos)
{
    if (m_mode == Mode::Switcher)
        return;
    if (m_inline_edit_kind != InlineEditKind::None)
        commit_inline_edit();

    set_active_pane(pane, false);
    auto* menu = create_overlay_menu();

    if (pane == Pane::Desk) {
        connect(menu->addAction(tr("New Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false);
        });
        connect(menu->addAction(tr("New Private Tab")), &QAction::triggered, this, [this] {
            set_active_pane(Pane::Desk, false);
            start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Private);
        });
        if (!is_in_private_scope()) {
            connect(menu->addAction(tr("New Isolated Tab")), &QAction::triggered, this, [this] {
                set_active_pane(Pane::Desk, false);
                start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Isolated);
            });
        }
        connect(menu->addAction(m_task_scope_folder_id.has_value() ? tr("New Subfolder…") : tr("New Folder…")), &QAction::triggered, this, [this] {
            start_new_folder_edit(Pane::Desk);
        });
        connect(menu->addAction(tr("New Private Folder")), &QAction::triggered, this, [this] {
            create_new_private_folder();
        });
        menu->addSeparator();
        auto* undo_action = menu->addAction(tr("Undo"));
        undo_action->setEnabled(!m_undo_stack.is_empty() || m_window.session().has_closed_units());
        connect(undo_action, &QAction::triggered, this, [this] { undo(); });
        auto* reopen_action = menu->addAction(tr("Reopen Closed Tab"));
        reopen_action->setEnabled(m_window.session().has_closed_units());
        connect(reopen_action, &QAction::triggered, this, [this] {
            close();
            Application::the().reopen_recently_closed_tab(&m_window);
        });
        connect(menu->addAction(tr("Paste URL / Import Markdown")), &QAction::triggered, this, [this] {
            paste_into_address();
        });
        if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
            menu->addSeparator();
            connect(menu->addAction(tr("Step Out to Desk")), &QAction::triggered, this, [this] { step_out_of_task(); });
            connect(menu->addAction(tr("Rename Folder…")), &QAction::triggered, this, [this] {
                if (m_desk_header && m_desk_header->on_scope_clicked)
                    m_desk_header->on_scope_clicked();
            });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("Export All as Markdown")), &QAction::triggered, this, [this] { export_markdown_to_clipboard(); });
        connect(menu->addAction(tr("Save Markdown to File…")), &QAction::triggered, this, [this] { save_markdown_to_file(); });
        menu->addSeparator();
        connect(menu->addAction(tr("New Window")), &QAction::triggered, this, [this] {
            close();
            Application::the().open_new_window(WebView::IsPrivate::No);
        });
    } else {
        connect(menu->addAction(tr("New Folder…")), &QAction::triggered, this, [this] {
            start_new_folder_edit(Pane::Shelf);
        });
        menu->addSeparator();
        connect(menu->addAction(tr("Export All as Markdown")), &QAction::triggered, this, [this] { export_markdown_to_clipboard(); });
        connect(menu->addAction(tr("Save Markdown to File…")), &QAction::triggered, this, [this] { save_markdown_to_file(); });
        menu->addSeparator();
        connect(menu->addAction(tr("Open Bookmarks Library")), &QAction::triggered, this, [this] { open_page("about:bookmarks"sv); });
    }

    menu->popup(global_pos);
}

void BlujayOverlay::rename_selected_item()
{
    if (m_active_pane == Pane::Shelf) {
        if (auto* item = m_shelf_rows->currentItem(); item && (item->flags() & Qt::ItemIsSelectable)) {
            auto id = item->data(ROW_SHELF_ID_ROLE).toString();
            if (!id.isEmpty()) {
                m_inline_edit_shelf_id = id;
                start_in_place_rename_for_current_row(InlineEditKind::RenameShelfItem, item->data(ROW_TITLE_ROLE).toString());
            }
        }
    } else if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        m_inline_edit_desk_folder_id = *folder_id;
        start_in_place_rename_for_current_row(InlineEditKind::RenameDeskFolder, display_title_for_desk_folder(*folder_id));
    } else if (auto* target = selected_tab()) {
        m_inline_edit_tab = target;
        start_in_place_rename_for_current_row(InlineEditKind::RenameDeskTask, display_title_for_tab(target));
    }
}

void BlujayOverlay::reload_selected_tab(bool bypass_cache)
{
    if (auto* target = selected_tab()) {
        auto is_current_tab = target == m_window.current_tab();
        if (is_current_tab)
            close();
        if (target->is_loaded()) {
            target->view().reload(bypass_cache ? WebView::BypassCache::Yes : WebView::BypassCache::No);
            if (!is_current_tab)
                show_toast(tr("Reloading…"));
        }
    }
}

void BlujayOverlay::toggle_mute_selected_tab()
{
    if (auto* selected = selected_tab(); selected && selected->is_loaded()) {
        selected->view().toggle_page_mute_state();
        QTimer::singleShot(150, this, [this] {
            if (isVisible())
                rebuild_rows_keeping_selection();
        });
    }
}

void BlujayOverlay::open_url_in_private_tab(URL::URL const& url)
{
    auto session_key = next_private_session_key();
    QPointer<Tab> placeholder = (m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
    if (isVisible())
        close();
    (void)m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), WebView::IsPrivate::Yes, AK::move(session_key));
    cleanup_untouched_blank_placeholder(placeholder);
    show_toast(tr("Opened in Private tab"));
}

void BlujayOverlay::open_url_in_isolated_tab(URL::URL const& url)
{
    auto container_id = next_isolated_container_id();
    QPointer<Tab> placeholder = (m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
    if (isVisible())
        close();
    if (is_in_private_scope())
        set_task_scope_folder({});
    (void)m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), WebView::IsPrivate::No, AK::move(container_id));
    cleanup_untouched_blank_placeholder(placeholder);
    schedule_persist_tab_tree();
    show_toast(tr("Opened in Isolated tab"));
}

void BlujayOverlay::clear_session_site_data(WebView::IsPrivate is_private, String const& session_key, QString const& toast_message)
{
    if (session_key.is_empty())
        return;
    HubConnection::the().async_clear_session_site_data(is_private, session_key);
    show_toast(toast_message);
}

void BlujayOverlay::close_tab_and_erase_history(Tab* tab)
{
    if (!tab)
        return;
    auto url = tab->url();
    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        close_tab(tab);
    }
    if (!is_blank(url)) {
        Application::history_store().remove_entry_for_url(url, WebView::RemoveHistoryEntryEngagements::Yes);
        Array<URL::URL, 1> urls { url };
        consume_session_closed_tabs(urls);
    }
    show_toast(tr("Closed tab & erased history"));
}

void BlujayOverlay::close_desk_folder_and_erase_history(BlujayTabTree::DeskFolderId folder_id)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;
    auto all_tabs = all_window_tabs();
    auto ordered = m_tab_tree.folder_tabs_preorder(folder_id, all_tabs);
    Vector<URL::URL> urls;
    for (auto* raw : ordered) {
        if (auto* tab = static_cast<Tab*>(raw); tab && !is_blank(tab->url()))
            urls.append(tab->url());
    }
    Vector<QPointer<Tab>> leaves_first;
    for (auto* raw : m_tab_tree.folder_tabs_leaves_first(folder_id))
        leaves_first.append(static_cast<Tab*>(raw));
    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        for (auto const& target : leaves_first) {
            if (target)
                close_tab(target);
        }
    }
    for (auto const& url : urls)
        Application::history_store().remove_entry_for_url(url, WebView::RemoveHistoryEntryEngagements::Yes);
    consume_session_closed_tabs(urls);
    show_toast(tr("Closed folder & erased history"));
}

Tab* BlujayOverlay::reopen_tab_in_session(Tab& source_tab, WebView::IsPrivate is_private, Optional<String> session_key, bool erase_history)
{
    auto url = source_tab.url();
    auto custom_title = m_tab_tree.custom_title(&source_tab);
    auto& owner_window = source_tab.browser_window() ? *source_tab.browser_window() : m_window;
    bool was_active = (&source_tab == owner_window.current_tab());

    Tab* replacement = nullptr;
    {
        TemporaryChange restoring(m_is_restoring_undo, true);
        auto& created = owner_window.new_tab_from_url(url, was_active ? Web::HTML::ActivateTab::Yes : Web::HTML::ActivateTab::No, BrowserWindow::TabLocation::after_tab(source_tab), is_private, AK::move(session_key));
        replacement = &created;
    }
    if (custom_title.has_value())
        m_tab_tree.set_custom_title(replacement, custom_title);

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        close_tab(&source_tab);
    }
    if (erase_history && !is_blank(url)) {
        Application::history_store().remove_entry_for_url(url, WebView::RemoveHistoryEntryEngagements::Yes);
        Array<URL::URL, 1> urls { url };
        consume_session_closed_tabs(urls);
    }
    return replacement;
}

void BlujayOverlay::reopen_inheriting_folder_tabs(BlujayTabTree::DeskFolderId folder_id, BlujayTabTree::FolderMode old_effective_mode, Optional<String> const& old_effective_key, BlujayTabTree::FolderMode new_mode, Optional<String> const& new_session_key, bool tighten_isolated_to_private)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto target_private = new_mode == BlujayTabTree::FolderMode::Private ? WebView::IsPrivate::Yes : WebView::IsPrivate::No;
    auto all_tabs = all_window_tabs();

    // Collect every tab in folder_id and in descendant subfolders that inherits folder_id's old session
    // (plus non-Private tabs/subfolders when tightening to Private so nothing persistent survives under a Private folder).
    Vector<Tab*> affected_tabs;
    Vector<BlujayTabTree::DeskFolderId> folders_to_inherit;

    auto collect = [&](auto& self, BlujayTabTree::DeskFolderId current_id, bool is_root) -> void {
        if (!is_root) {
            auto own = m_tab_tree.own_folder_mode(current_id);
            if (own == BlujayTabTree::FolderMode::Private)
                return;
            if (own == BlujayTabTree::FolderMode::Isolated) {
                if (!tighten_isolated_to_private)
                    return;
                folders_to_inherit.append(current_id);
            }
        }
        for (auto* root_tab : m_tab_tree.direct_folder_root_tabs(current_id)) {
            for (auto* raw : m_tab_tree.subtree_preorder(root_tab, all_tabs)) {
                auto* tab = static_cast<Tab*>(raw);
                if (!tab || !is_live_desk_tab(tab))
                    continue;
                auto tab_mode = mode_of_tab(tab);
                bool inherits_old_session = (tab_mode == old_effective_mode)
                    && (old_effective_mode == BlujayTabTree::FolderMode::Default || tab->session_key() == old_effective_key);
                if (inherits_old_session || (tighten_isolated_to_private && tab_mode != BlujayTabTree::FolderMode::Private))
                    affected_tabs.append(tab);
            }
        }
        for (auto child_id : m_tab_tree.direct_child_folders(current_id))
            self(self, child_id, false);
    };
    collect(collect, folder_id, true);

    for (auto child_id : folders_to_inherit)
        m_tab_tree.set_folder_mode(child_id, BlujayTabTree::FolderMode::Default, {});

    for (auto* old_tab : affected_tabs) {
        if (!old_tab || !is_live_desk_tab(old_tab))
            continue;
        auto url = old_tab->url();
        auto& owner_window = old_tab->browser_window() ? *old_tab->browser_window() : m_window;
        bool was_active = (old_tab == owner_window.current_tab());
        bool erase_history = (new_mode == BlujayTabTree::FolderMode::Private && old_tab->is_private() == WebView::IsPrivate::No);

        Tab* replacement = nullptr;
        {
            TemporaryChange restoring(m_is_restoring_undo, true);
            auto& created = owner_window.new_tab_from_url(url, was_active ? Web::HTML::ActivateTab::Yes : Web::HTML::ActivateTab::No, BrowserWindow::TabLocation::after_tab(*old_tab), target_private, new_session_key);
            replacement = &created;
        }
        // Swap replacement directly into old_tab's exact slot in BlujayTabTree before closing old_tab so
        // nested folder hierarchy, folder IDs, and parent/child tab links remain completely intact!
        m_tab_tree.replace(old_tab, replacement);
        {
            TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
            close_tab(old_tab);
        }
        if (erase_history && !is_blank(url)) {
            Application::history_store().remove_entry_for_url(url, WebView::RemoveHistoryEntryEngagements::Yes);
            Array<URL::URL, 1> urls { url };
            consume_session_closed_tabs(urls);
        }
    }
}

void BlujayOverlay::set_desk_folder_mode(BlujayTabTree::DeskFolderId folder_id, BlujayTabTree::FolderMode target_mode)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;
    auto parent_id = m_tab_tree.parent_folder_of(folder_id);
    auto parent_effective_mode = parent_id.has_value() ? m_tab_tree.folder_mode(*parent_id) : BlujayTabTree::FolderMode::Default;
    auto parent_effective_key = parent_id.has_value() ? m_tab_tree.folder_session_key(*parent_id) : Optional<String> {};

    // Never allow downgrading a subfolder inside a Private folder to persistent Isolated mode.
    if (parent_effective_mode == BlujayTabTree::FolderMode::Private && target_mode == BlujayTabTree::FolderMode::Isolated)
        return;

    auto current_own_mode = m_tab_tree.own_folder_mode(folder_id);
    if (current_own_mode == target_mode)
        return;

    auto old_effective_mode = m_tab_tree.folder_mode(folder_id);
    auto old_effective_key = m_tab_tree.folder_session_key(folder_id);

    Optional<String> own_key;
    BlujayTabTree::FolderMode effective_mode = target_mode;
    Optional<String> effective_key;

    if (target_mode == BlujayTabTree::FolderMode::Private) {
        own_key = next_private_session_key();
        effective_key = own_key;
    } else if (target_mode == BlujayTabTree::FolderMode::Isolated) {
        own_key = next_isolated_container_id();
        effective_key = own_key;
    } else {
        effective_mode = parent_effective_mode;
        effective_key = parent_effective_key;
    }

    m_tab_tree.set_folder_mode(folder_id, target_mode, own_key);
    reopen_inheriting_folder_tabs(folder_id, old_effective_mode, old_effective_key, effective_mode, effective_key, effective_mode == BlujayTabTree::FolderMode::Private);

    if (m_task_scope_folder_id.has_value() && (*m_task_scope_folder_id == folder_id || m_tab_tree.is_folder_ancestor(folder_id, *m_task_scope_folder_id)))
        set_task_scope_folder(*m_task_scope_folder_id);

    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
    update_pane_headers();
    notify_desk_changed();
    if (target_mode == BlujayTabTree::FolderMode::Private)
        show_toast(tr("Folder set to Private (erased from history)"));
    else if (target_mode == BlujayTabTree::FolderMode::Isolated)
        show_toast(tr("Folder set to Isolated"));
    else if (parent_effective_mode == BlujayTabTree::FolderMode::Isolated)
        show_toast(tr("Folder now inherits parent Isolated session"));
    else if (parent_effective_mode == BlujayTabTree::FolderMode::Private)
        show_toast(tr("Folder now inherits parent Private session"));
    else
        show_toast(tr("Folder set to Normal"));
}

void BlujayOverlay::create_new_private_folder(Optional<URL::URL> initial_url, Optional<String> title)
{
    auto session_key = next_private_session_key();
    auto folder_title = title.value_or(MUST(String::from_utf8("Private"sv)));

    // Clear any prior scope before creating the tab so did_create_tab does not attach it elsewhere.
    m_task_scope_folder_id.clear();
    if (initial_url.has_value()) {
        if (isVisible())
            close();
        auto& tab = m_window.new_tab_from_url(*initial_url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::end(), WebView::IsPrivate::Yes, session_key);
        void* tab_ptr = &tab;
        auto folder_id = m_tab_tree.create_folder(folder_title, { &tab_ptr, 1 }, false, BlujayTabTree::FolderMode::Private, session_key);
        set_task_scope_folder(folder_id != 0 ? Optional<BlujayTabTree::DeskFolderId> { folder_id } : Optional<BlujayTabTree::DeskFolderId> {});
        show_toast(tr("Opened in Private folder"));
        return;
    }

    auto folder_id = m_tab_tree.create_empty_folder(folder_title, BlujayTabTree::FolderMode::Private, session_key);
    set_task_scope_folder(folder_id != 0 ? Optional<BlujayTabTree::DeskFolderId> { folder_id } : Optional<BlujayTabTree::DeskFolderId> {});
    open(Mode::NewTab, Focus::Address);
}

void BlujayOverlay::open_shelf_url(URL::URL const& url, bool force_new_tab, ShelfFolderSession const& item_session)
{
    if (item_session.mode == BlujayTabTree::FolderMode::Private) {
        if (!is_in_private_scope()) {
            open_url_in_private_tab(url);
            return;
        }
    } else if (item_session.mode == BlujayTabTree::FolderMode::Isolated && item_session.container_id.has_value()) {
        if (!force_new_tab) {
            if (auto* existing = find_open_tab_with_url(url, WebView::IsPrivate::No, item_session.container_id)) {
                activate_desk_tab(existing);
                close();
                return;
            }
        }
        QPointer<Tab> placeholder = (m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
        close();
        (void)m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), WebView::IsPrivate::No, item_session.container_id);
        cleanup_untouched_blank_placeholder(placeholder);
        schedule_persist_tab_tree();
        return;
    }

    auto const scope_mode = scoped_folder_mode();
    auto const want_private = (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private || scope_mode == BlujayTabTree::FolderMode::Private)
        ? WebView::IsPrivate::Yes
        : WebView::IsPrivate::No;
    auto const want_session_key = (m_pending_new_tab_mode != BlujayTabTree::FolderMode::Default)
        ? Optional<String> {}
        : scoped_folder_session_key();

    // If this Shelf favorite is already open on the Desk in the matching session, jump straight to it unless Ctrl+Enter forced a new tab.
    if (!force_new_tab && m_pending_new_tab_mode == BlujayTabTree::FolderMode::Default) {
        if (auto* existing = find_open_tab_with_url(url, want_private, want_session_key, m_task_scope_folder_id)) {
            activate_desk_tab(existing);
            close();
            return;
        }
    }

    // Reuse a blank page if the user is sitting on one in the matching session; otherwise open a new tab so the previous page stays warm on the Desk.
    auto* current = m_tab_under_overlay ? m_tab_under_overlay.data() : m_window.current_tab();
    bool current_matches_session = current
        && m_pending_new_tab_mode == BlujayTabTree::FolderMode::Default
        && current->is_private() == want_private
        && current->session_key() == want_session_key
        && (!m_task_scope_folder_id.has_value() || m_tab_tree.folder_of(current) == m_task_scope_folder_id);
    bool reuse_blank = !force_new_tab && current_matches_session && is_blank(current->url());
    navigate_to(url, !reuse_blank);
}

void BlujayOverlay::open_shelf_folder_all(String const& folder_id)
{
    auto item = Application::bookmark_store().find_item_by_id(folder_id);
    if (!item.has_value() || !item->is_folder())
        return;

    size_t total_bookmarks = 0;
    auto count_bookmarks = [&](auto& self, Vector<BookmarkItem> const& children) -> void {
        for (auto const& child : children) {
            if (child.is_bookmark())
                ++total_bookmarks;
            else
                self(self, child.folder().children);
        }
    };
    count_bookmarks(count_bookmarks, item->folder().children);
    if (total_bookmarks == 0) {
        show_toast(tr("Folder is empty"));
        return;
    }

    auto folder_title = item->folder().title.value_or(MUST(String::from_utf8("Saved folder"sv)));
    auto root_shelf_session = shelf_folder_session(folder_id);

    // Clear any prior task scope first so new_tab_from_url doesn't attach these pages into an unrelated folder.
    QPointer<Tab> placeholder = (m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
    m_task_scope_folder_id.clear();
    close();

    bool activated_first = false;
    auto open_folder_recursive = [&](auto& self, BookmarkItem const& folder_item, Optional<BlujayTabTree::DeskFolderId> parent_desk_folder, bool is_root) -> Optional<BlujayTabTree::DeskFolderId> {
        auto title = folder_item.folder().title.value_or(MUST(String::from_utf8("Saved folder"sv)));
        auto direct_session = m_shelf_folder_sessions.get(folder_item.id).value_or(ShelfFolderSession {});
        auto effective_session = is_root ? root_shelf_session : direct_session;

        BlujayTabTree::FolderMode own_mode = BlujayTabTree::FolderMode::Default;
        Optional<String> own_key;
        if (effective_session.mode == BlujayTabTree::FolderMode::Private) {
            own_mode = BlujayTabTree::FolderMode::Private;
            own_key = next_private_session_key();
        } else if (effective_session.mode == BlujayTabTree::FolderMode::Isolated) {
            own_mode = BlujayTabTree::FolderMode::Isolated;
            own_key = (effective_session.container_id.has_value() && !effective_session.container_id->is_empty())
                ? effective_session.container_id
                : Optional<String> { next_isolated_container_id() };
        }

        auto desk_folder_id = m_tab_tree.create_empty_folder(title, own_mode, own_key, parent_desk_folder);
        auto eff_mode = m_tab_tree.folder_mode(desk_folder_id);
        auto eff_key = m_tab_tree.folder_session_key(desk_folder_id);

        for (auto const& child : folder_item.folder().children) {
            if (child.is_folder()) {
                (void)self(self, child, desk_folder_id, false);
                continue;
            }
            auto child_override = m_shelf_folder_sessions.get(child.id).value_or(ShelfFolderSession {});
            Optional<WebView::IsPrivate> tab_private;
            Optional<String> tab_key;
            if (child_override.mode == BlujayTabTree::FolderMode::Private) {
                tab_private = WebView::IsPrivate::Yes;
                tab_key = next_private_session_key();
            } else if (child_override.mode == BlujayTabTree::FolderMode::Isolated && child_override.container_id.has_value() && !child_override.container_id->is_empty()) {
                tab_private = WebView::IsPrivate::No;
                tab_key = child_override.container_id;
            } else if (eff_mode == BlujayTabTree::FolderMode::Private) {
                tab_private = WebView::IsPrivate::Yes;
                tab_key = eff_key;
            } else if (eff_mode == BlujayTabTree::FolderMode::Isolated) {
                tab_private = WebView::IsPrivate::No;
                tab_key = eff_key;
            }

            auto activate = activated_first ? Web::HTML::ActivateTab::No : Web::HTML::ActivateTab::Yes;
            activated_first = true;
            auto& tab = m_window.new_tab_from_url(child.bookmark().url, activate, BrowserWindow::TabLocation::after_current_tab(), tab_private, tab_key);
            m_tab_tree.add_to_folder(&tab, desk_folder_id, BlujayTabTree::InsertPosition::Last);
        }

        m_tab_tree.prune_folder_if_empty(desk_folder_id);
        if (!m_tab_tree.has_folder(desk_folder_id))
            return {};
        return desk_folder_id;
    };

    auto desk_folder_id = open_folder_recursive(open_folder_recursive, *item, {}, true);
    cleanup_untouched_blank_placeholder(placeholder);
    set_task_scope_folder(desk_folder_id);
    schedule_persist_tab_tree();
    notify_desk_changed();
    auto folder_mode = root_shelf_session.mode;
    if (folder_mode == BlujayTabTree::FolderMode::Private) {
        show_toast(total_bookmarks == 1
                ? tr("Opened Private folder (1 tab)")
                : tr("Opened Private folder (%1 tabs)").arg(total_bookmarks));
    } else if (folder_mode == BlujayTabTree::FolderMode::Isolated) {
        show_toast(total_bookmarks == 1
                ? tr("Opened Isolated folder (1 tab)")
                : tr("Opened Isolated folder (%1 tabs)").arg(total_bookmarks));
    } else {
        show_toast(total_bookmarks == 1
                ? tr("Opened “%1” (1 tab)").arg(qstring_from_ak_string(folder_title))
                : tr("Opened “%1” (%2 tabs)").arg(qstring_from_ak_string(folder_title)).arg(total_bookmarks));
    }
}

void BlujayOverlay::navigate_to(URL::URL const& url, bool in_new_tab)
{
    auto* tab = m_edit_target_tab ? m_edit_target_tab.data() : (m_tab_under_overlay ? m_tab_under_overlay.data() : m_window.current_tab());
    Optional<String> pending_title;
    if (m_pending_pasted_url.has_value() && *m_pending_pasted_url == url
        && m_pending_pasted_title.has_value() && !m_pending_pasted_title->is_empty()) {
        pending_title = *m_pending_pasted_title;
    }
    clear_pending_pasted_link();
    auto const pending_mode = m_pending_new_tab_mode;
    QPointer<Tab> blank_placeholder = (!in_new_tab && m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
    bool const reuse_blank_placeholder = blank_placeholder
        && pending_mode == BlujayTabTree::FolderMode::Default
        && !is_in_private_scope()
        && !is_in_isolated_scope()
        && (!m_edit_target_tab || m_edit_target_tab == blank_placeholder);
    bool const open_in_new_tab = !reuse_blank_placeholder && (in_new_tab || (isVisible() && m_mode == Mode::NewTab) || pending_mode != BlujayTabTree::FolderMode::Default || !tab);
    Optional<WebView::IsPrivate> new_tab_private;
    Optional<String> new_tab_session_key;
    if (open_in_new_tab) {
        if (pending_mode == BlujayTabTree::FolderMode::Private) {
            new_tab_private = WebView::IsPrivate::Yes;
            new_tab_session_key = next_private_session_key();
        } else if (pending_mode == BlujayTabTree::FolderMode::Isolated && !is_in_private_scope()) {
            new_tab_private = WebView::IsPrivate::No;
            new_tab_session_key = next_isolated_container_id();
        } else if (is_in_private_scope()) {
            new_tab_private = WebView::IsPrivate::Yes;
            new_tab_session_key = scoped_folder_session_key();
        } else if (is_in_isolated_scope()) {
            new_tab_private = WebView::IsPrivate::No;
            new_tab_session_key = scoped_folder_session_key();
        }
    }
    close();
    if (open_in_new_tab) {
        auto& new_tab = m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), new_tab_private, AK::move(new_tab_session_key));
        if (pending_title.has_value()) {
            m_tab_tree.set_custom_title(&new_tab, *pending_title);
        }
        cleanup_untouched_blank_placeholder(blank_placeholder);
        schedule_persist_tab_tree();
        return;
    }
    if (reuse_blank_placeholder)
        tab = blank_placeholder.data();
    if (tab != m_window.current_tab())
        activate_desk_tab(tab);
    if (pending_title.has_value()) {
        m_tab_tree.set_custom_title(tab, *pending_title);
        schedule_persist_tab_tree();
    }
    tab->navigate(url);
    if (tab->is_loaded())
        tab->view().setFocus(Qt::OtherFocusReason);
}

void BlujayOverlay::open_page(StringView url)
{
    if (auto parsed = URL::Parser::basic_parse(url); parsed.has_value()) {
        auto const want_private = is_in_private_scope() ? WebView::IsPrivate::Yes : WebView::IsPrivate::No;
        auto const want_session_key = scoped_folder_session_key();
        if (auto* existing = find_open_tab_with_url(*parsed, want_private, want_session_key, m_task_scope_folder_id)) {
            activate_desk_tab(existing);
            close();
            return;
        }
        navigate_to(*parsed, true);
    }
}

Tab* BlujayOverlay::selected_tab() const
{
    auto* item = m_desk_rows->currentItem();
    if (m_active_pane != Pane::Desk || !item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::OpenTab)
        return nullptr;
    return tab_from_item(item);
}

Optional<BlujayTabTree::DeskFolderId> BlujayOverlay::selected_desk_folder_id() const
{
    if (m_active_pane != Pane::Desk)
        return {};
    auto* item = m_desk_rows->currentItem();
    if (!item || static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::DeskFolder)
        return {};
    auto id = static_cast<BlujayTabTree::DeskFolderId>(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
    return id != 0 ? Optional<BlujayTabTree::DeskFolderId> { id } : Optional<BlujayTabTree::DeskFolderId> {};
}

QString BlujayOverlay::selected_shelf_id() const
{
    if (m_active_pane != Pane::Shelf)
        return {};
    auto* item = m_shelf_rows->currentItem();
    if (!item)
        return {};
    auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
    if (kind != RowKind::Bookmark && kind != RowKind::ShelfFolder)
        return {};
    return item->data(ROW_SHELF_ID_ROLE).toString();
}

QString BlujayOverlay::selected_row_url() const
{
    if (auto* tab = selected_tab())
        return address_of(tab);
    if (auto* item = active_list()->currentItem()) {
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::Bookmark || kind == RowKind::History)
            return item->data(ROW_URL_ROLE).toString();
        if (kind == RowKind::SearchSuggestion) {
            if (auto url = url_for_blujay_search_suggestion(ak_string_from_qstring(item->data(ROW_URL_ROLE).toString()), Application::settings().search_engine_settings().engine); url.has_value())
                return qstring_from_ak_string(url->serialize());
        }
    }
    return {};
}

Optional<String> BlujayOverlay::current_shelf_target_folder_id() const
{
    auto* item = m_shelf_rows->currentItem();
    if (!item)
        return {};
    auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::ShelfFolder) {
        auto id = item->data(ROW_SHELF_ID_ROLE).toString();
        if (!id.isEmpty())
            return ak_string_from_qstring(id);
    } else if (kind == RowKind::Bookmark) {
        auto parent_id = item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
        if (!parent_id.isEmpty())
            return ak_string_from_qstring(parent_id);
    }
    return {};
}

void BlujayOverlay::toggle_collapse_selected()
{
    if (m_active_pane == Pane::Shelf) {
        auto* item = m_shelf_rows->currentItem();
        if (!item)
            return;
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        String folder_id;
        if (kind == RowKind::ShelfFolder)
            folder_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
        else if (kind == RowKind::Bookmark && !item->data(ROW_SHELF_PARENT_ID_ROLE).toString().isEmpty())
            folder_id = ak_string_from_qstring(item->data(ROW_SHELF_PARENT_ID_ROLE).toString());
        else
            return;

        if (m_collapsed_shelf_folders.remove(folder_id)) {
            // expanded
        } else {
            m_collapsed_shelf_folders.set(folder_id);
        }
        persist_shelf_state();
        rebuild_rows_keeping_current_item();
        return;
    }

    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        m_tab_tree.toggle_folder_collapsed(*folder_id);
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        return;
    }

    auto* tab = selected_tab();
    if (!tab)
        return;
    Tab* target = tab;
    if (!m_tab_tree.has_children(target)) {
        if (auto* parent = parent_tab_of(target))
            target = parent;
        else
            return;
    }
    m_tab_tree.toggle_collapsed(target);
    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
}

void BlujayOverlay::navigate_in()
{
    if (m_active_pane == Pane::Shelf) {
        auto* item = m_shelf_rows->currentItem();
        if (!item)
            return;
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind != RowKind::ShelfFolder)
            return;
        auto folder_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
        if (m_collapsed_shelf_folders.remove(folder_id)) {
            persist_shelf_state();
            rebuild_rows_keeping_current_item();
            return;
        }
        // Already expanded: step down into its first child row if present.
        int next_row = m_shelf_rows->currentRow() + 1;
        if (next_row < m_shelf_rows->count()) {
            auto* next = m_shelf_rows->item(next_row);
            if (next && next->data(ROW_SHELF_PARENT_ID_ROLE).toString() == item->data(ROW_SHELF_ID_ROLE).toString())
                select_row(m_shelf_rows, next_row);
        }
        return;
    }

    // Desk pane: step into the selected Desk folder (at any level), or graduate the selected tab into a folder/subfolder and step in.
    step_into_selected_task();
}

void BlujayOverlay::navigate_out()
{
    if (m_active_pane == Pane::Shelf) {
        auto* item = m_shelf_rows->currentItem();
        if (!item)
            return;
        auto kind = static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::ShelfFolder) {
            auto folder_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
            if (!m_collapsed_shelf_folders.contains(folder_id)) {
                m_collapsed_shelf_folders.set(folder_id);
                persist_shelf_state();
                rebuild_rows_keeping_current_item();
                return;
            }
        }
        auto parent_id = item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
        if (!parent_id.isEmpty()) {
            for (int i = 0; i < m_shelf_rows->count(); ++i) {
                auto* candidate = m_shelf_rows->item(i);
                if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::ShelfFolder
                    && candidate->data(ROW_SHELF_ID_ROLE).toString() == parent_id) {
                    select_row(m_shelf_rows, i);
                    return;
                }
            }
        }
        return;
    }

    // Desk pane: when stepped into a Desk folder, step up one level (to parent folder, or Desk root).
    if (m_task_scope_folder_id.has_value()) {
        step_out_of_task();
        return;
    }

    // Main Desk: collapse an expanded Desk folder or parent tab, or jump up to the enclosing parent tab/folder.
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        if (!m_tab_tree.is_folder_collapsed(*folder_id)) {
            m_tab_tree.set_folder_collapsed(*folder_id, true);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
            return;
        }
        if (auto parent_folder = m_tab_tree.parent_folder_of(*folder_id); parent_folder.has_value()) {
            for (int i = 0; i < m_desk_rows->count(); ++i) {
                auto* candidate = m_desk_rows->item(i);
                if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                    && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *parent_folder) {
                    select_row(m_desk_rows, i);
                    return;
                }
            }
        }
        return;
    }

    auto* tab = selected_tab();
    if (!tab)
        return;

    if (m_tab_tree.has_children(tab) && !m_tab_tree.is_collapsed(tab)) {
        m_tab_tree.set_collapsed(tab, true);
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        return;
    }

    if (auto* parent = parent_tab_of(tab)) {
        for (int i = 0; i < m_desk_rows->count(); ++i) {
            auto* candidate = m_desk_rows->item(i);
            if (tab_from_item(candidate) == parent) {
                select_row(m_desk_rows, i);
                return;
            }
        }
    }

    if (auto folder_id = m_tab_tree.folder_of(tab); folder_id.has_value()) {
        for (int i = 0; i < m_desk_rows->count(); ++i) {
            auto* candidate = m_desk_rows->item(i);
            if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *folder_id) {
                select_row(m_desk_rows, i);
                return;
            }
        }
    }
}

void BlujayOverlay::step_into_selected_task()
{
    if (m_active_pane != Pane::Desk)
        return;

    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value() && m_tab_tree.has_folder(*folder_id)) {
        set_task_scope_folder(*folder_id);
        m_tab_tree.set_folder_collapsed(*folder_id, false);
        schedule_persist_tab_tree();
        rebuild_rows();
        update_hint();
        return;
    }

    auto* tab = selected_tab();
    if (!tab)
        return;

    // If this tab is inside an expanded folder that we haven't stepped into yet, step into that enclosing folder first.
    if (auto existing_folder = m_tab_tree.folder_of(tab); existing_folder.has_value() && m_task_scope_folder_id != existing_folder) {
        set_task_scope_folder(*existing_folder);
        m_tab_tree.set_folder_collapsed(*existing_folder, false);
        schedule_persist_tab_tree();
        rebuild_rows();
        update_hint();
        return;
    }

    // Graduate this tab (and any direct children, flattened 1 level) into a Desk folder (or subfolder when already inside one) and step into it.
    Tab* root = m_tab_tree.has_children(tab) ? tab : static_cast<Tab*>(m_tab_tree.root_of(tab));
    if (!root)
        root = tab;
    auto folder_title = ak_string_from_qstring(display_title_for_tab(root));
    auto enclosing_folder = m_tab_tree.folder_of(root);
    auto tab_mode = mode_of_tab(root);
    bool inherits_enclosing = enclosing_folder.has_value()
        && tab_mode == m_tab_tree.folder_mode(*enclosing_folder)
        && (tab_mode == BlujayTabTree::FolderMode::Default || root->session_key() == m_tab_tree.folder_session_key(*enclosing_folder));
    auto root_mode = inherits_enclosing ? BlujayTabTree::FolderMode::Default : tab_mode;
    auto root_session_key = inherits_enclosing ? Optional<String> {} : root->session_key();
    auto folder_id = m_tab_tree.convert_to_folder(root, AK::move(folder_title), root_mode, AK::move(root_session_key));
    if (folder_id == 0)
        return;

    set_task_scope_folder(folder_id);
    schedule_persist_tab_tree();
    rebuild_rows();
    update_hint();
    show_toast(enclosing_folder.has_value()
            ? tr("Created subfolder “%1”").arg(display_title_for_desk_folder(folder_id))
            : tr("Created Desk folder “%1”").arg(display_title_for_desk_folder(folder_id)));
}

void BlujayOverlay::step_out_of_task()
{
    if (!m_task_scope_folder_id.has_value())
        return;
    auto parent_scope = m_tab_tree.parent_folder_of(*m_task_scope_folder_id);
    step_out_to_folder(parent_scope);
}

void BlujayOverlay::step_out_to_folder(Optional<BlujayTabTree::DeskFolderId> target_scope)
{
    if (!m_task_scope_folder_id.has_value())
        return;
    if (target_scope.has_value() && (!m_tab_tree.has_folder(*target_scope) || *target_scope == *m_task_scope_folder_id))
        return;

    // Walk up from current scope to target_scope, pruning empty folders along the exited suffix
    // and remembering the direct child of target_scope so we can fold and highlight it.
    auto current = m_task_scope_folder_id;
    Optional<BlujayTabTree::DeskFolderId> exited_child;
    while (current.has_value() && current != target_scope) {
        auto next_parent = m_tab_tree.parent_folder_of(*current);
        exited_child = *current;
        m_tab_tree.prune_folder_if_empty(*current);
        current = next_parent;
    }

    set_task_scope_folder(target_scope);
    if (exited_child.has_value() && m_tab_tree.has_folder(*exited_child)) {
        m_tab_tree.set_folder_collapsed(*exited_child, true);
        schedule_persist_tab_tree();
    }
    rebuild_rows();
    if (exited_child.has_value()) {
        for (int i = 0; i < m_desk_rows->count(); ++i) {
            auto* candidate = m_desk_rows->item(i);
            if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *exited_child) {
                select_row(m_desk_rows, i);
                break;
            }
        }
    }
    update_hint();
}

void BlujayOverlay::save_tab_to_shelf(Tab* tab, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    if (!tab || is_blank(tab->url()))
        return;
    auto& store = Application::bookmark_store();
    auto url = tab->url();
    auto title_qstr = display_title_for_tab(tab);
    Optional<String> title = title_qstr.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title_qstr) };
    Optional<String> favicon_hash = tab->is_loaded() ? tab->view().favicon_hash() : Optional<String> {};

    Optional<String const&> folder_ref;
    if (target_folder_id.has_value())
        folder_ref = *target_folder_id;

    store.add_bookmark(url, AK::move(title), AK::move(favicon_hash), folder_ref);

    Optional<String> new_id;
    if (target_folder_id.has_value()) {
        if (auto parent = store.find_item_by_id(*target_folder_id); parent.has_value() && parent->is_folder() && !parent->folder().children.is_empty())
            new_id = parent->folder().children.last().id;
    } else if (!store.root_items().is_empty()) {
        new_id = store.root_items().last().id;
    }

    if (new_id.has_value() && insert_index.has_value())
        store.move_item(*new_id, folder_ref, *insert_index);

    if (new_id.has_value()) {
        auto tab_mode = mode_of_tab(tab);
        auto inherited = target_folder_id.has_value() ? shelf_item_session(*target_folder_id) : ShelfFolderSession {};
        if (tab_mode == BlujayTabTree::FolderMode::Private && inherited.mode != BlujayTabTree::FolderMode::Private) {
            m_shelf_folder_sessions.set(*new_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
            persist_shelf_state();
        } else if (tab_mode == BlujayTabTree::FolderMode::Isolated) {
            auto container_id = (tab->session_key().has_value() && !tab->session_key()->is_empty())
                ? *tab->session_key()
                : next_isolated_container_id();
            if (inherited.mode != BlujayTabTree::FolderMode::Isolated || inherited.container_id != container_id) {
                m_shelf_folder_sessions.set(*new_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
                persist_shelf_state();
            }
        }
    }
    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);
    show_toast(tr("Saved to Shelf ★"));
}

void BlujayOverlay::save_branch_to_shelf(Tab* root, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    if (!root)
        return;

    auto all_tabs = all_window_tabs();
    auto branch = m_tab_tree.subtree_preorder(root, all_tabs);
    Vector<Tab*> savable;
    for (auto* raw : branch) {
        if (auto* t = static_cast<Tab*>(raw); t && !is_blank(t->url()))
            savable.append(t);
    }
    if (savable.is_empty())
        return;
    if (savable.size() == 1) {
        save_tab_to_shelf(savable[0], target_folder_id, insert_index);
        return;
    }

    auto& store = Application::bookmark_store();
    Optional<String const&> parent_ref;
    if (target_folder_id.has_value())
        parent_ref = *target_folder_id;

    auto folder_name = ak_string_from_qstring(display_title_for_tab(root));
    auto new_folder_id = store.add_folder(folder_name, parent_ref);
    if (insert_index.has_value())
        store.move_item(new_folder_id, parent_ref, *insert_index);

    Optional<String const&> new_folder_ref = new_folder_id;
    for (auto* t : savable) {
        auto title_qstr = display_title_for_tab(t);
        Optional<String> title = title_qstr.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title_qstr) };
        Optional<String> favicon_hash = t->is_loaded() ? t->view().favicon_hash() : Optional<String> {};
        store.add_bookmark(t->url(), AK::move(title), AK::move(favicon_hash), new_folder_ref);
    }
    auto root_mode = mode_of_tab(root);
    if (root_mode == BlujayTabTree::FolderMode::Private) {
        m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
        persist_shelf_state();
    } else if (root_mode == BlujayTabTree::FolderMode::Isolated) {
        auto container_id = (root->session_key().has_value() && !root->session_key()->is_empty())
            ? *root->session_key()
            : next_isolated_container_id();
        m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
        persist_shelf_state();
    }
    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);
    show_toast(tr("Saved %1 tabs to Shelf folder").arg(savable.size()));
}

void BlujayOverlay::save_desk_folder_to_shelf(BlujayTabTree::DeskFolderId folder_id, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto live_tabs = all_window_tabs();
    auto has_any_savable_tab = [&](BlujayTabTree::DeskFolderId candidate_id) {
        for (auto* raw : m_tab_tree.folder_tabs_preorder(candidate_id, live_tabs)) {
            if (auto* t = static_cast<Tab*>(raw); t && !is_blank(t->url()))
                return true;
        }
        return false;
    };
    if (!has_any_savable_tab(folder_id))
        return;

    auto& store = Application::bookmark_store();
    bool shelf_state_dirty = false;

    auto save_recursive = [&](auto& self, BlujayTabTree::DeskFolderId current_id, Optional<String> const& parent_shelf_id, Optional<size_t> index, bool is_root) -> void {
        if (!has_any_savable_tab(current_id))
            return;

        Optional<String const&> parent_ref;
        if (parent_shelf_id.has_value())
            parent_ref = *parent_shelf_id;

        auto folder_name = ak_string_from_qstring(display_title_for_desk_folder(current_id));
        auto new_folder_id = store.add_folder(folder_name, parent_ref);
        if (index.has_value())
            store.move_item(new_folder_id, parent_ref, *index);

        auto mode = is_root ? m_tab_tree.folder_mode(current_id) : m_tab_tree.own_folder_mode(current_id);
        auto key = is_root ? m_tab_tree.folder_session_key(current_id) : m_tab_tree.own_folder_session_key(current_id);
        if (mode == BlujayTabTree::FolderMode::Private) {
            m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
            shelf_state_dirty = true;
        } else if (mode == BlujayTabTree::FolderMode::Isolated) {
            auto container_id = (key.has_value() && !key->is_empty()) ? *key : next_isolated_container_id();
            m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
            shelf_state_dirty = true;
        }

        auto effective_folder_mode = m_tab_tree.folder_mode(current_id);
        auto effective_folder_key = m_tab_tree.folder_session_key(current_id);
        Optional<String const&> new_folder_ref = new_folder_id;
        for (auto* root_tab : m_tab_tree.direct_folder_root_tabs(current_id)) {
            for (auto* raw : m_tab_tree.subtree_preorder(root_tab, live_tabs)) {
                auto* t = static_cast<Tab*>(raw);
                if (!t || is_blank(t->url()))
                    continue;
                auto title_qstr = display_title_for_tab(t);
                Optional<String> title = title_qstr.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title_qstr) };
                Optional<String> favicon_hash = t->is_loaded() ? t->view().favicon_hash() : Optional<String> {};
                store.add_bookmark(t->url(), AK::move(title), AK::move(favicon_hash), new_folder_ref);
                auto tab_mode = mode_of_tab(t);
                if (tab_mode != BlujayTabTree::FolderMode::Default
                    && (tab_mode != effective_folder_mode || t->session_key() != effective_folder_key)) {
                    if (auto parent_item = store.find_item_by_id(new_folder_id); parent_item.has_value() && parent_item->is_folder() && !parent_item->folder().children.is_empty()) {
                        auto const& bookmark_id = parent_item->folder().children.last().id;
                        if (tab_mode == BlujayTabTree::FolderMode::Private) {
                            m_shelf_folder_sessions.set(bookmark_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
                            shelf_state_dirty = true;
                        } else if (tab_mode == BlujayTabTree::FolderMode::Isolated) {
                            auto container_id = (t->session_key().has_value() && !t->session_key()->is_empty()) ? *t->session_key() : next_isolated_container_id();
                            m_shelf_folder_sessions.set(bookmark_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
                            shelf_state_dirty = true;
                        }
                    }
                }
            }
        }
        for (auto child_id : m_tab_tree.direct_child_folders(current_id))
            self(self, child_id, new_folder_id, {}, false);
    };

    save_recursive(save_recursive, folder_id, target_folder_id, insert_index, true);
    if (shelf_state_dirty)
        persist_shelf_state();
    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);
    show_toast(tr("Saved folder “%1” to Shelf").arg(display_title_for_desk_folder(folder_id)));
}

void BlujayOverlay::save_selected_to_shelf(bool whole_branch)
{
    auto target_folder = current_shelf_target_folder_id();
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        save_desk_folder_to_shelf(*folder_id, target_folder);
        return;
    }
    auto* tab = selected_tab();
    if (!tab)
        return;
    if (whole_branch || (m_tab_tree.is_collapsed(tab) && m_tab_tree.has_children(tab)))
        save_branch_to_shelf(tab, target_folder);
    else
        save_tab_to_shelf(tab, target_folder);
}

void BlujayOverlay::start_new_folder_edit(Pane pane, Optional<BlujayTabTree::DeskFolderId> desk_parent_folder_id)
{
    set_active_pane(pane, false);
    set_inline_edit_mode(BlujayTabTree::FolderMode::Default);
    if (pane == Pane::Desk) {
        m_inline_edit_parent_folder_id.clear();
        auto target_parent = desk_parent_folder_id.has_value() ? desk_parent_folder_id : m_task_scope_folder_id;
        if (target_parent.has_value() && !m_tab_tree.has_folder(*target_parent))
            target_parent.clear();
        m_inline_edit_desk_parent_folder_id = target_parent;
        m_inline_edit->setPlaceholderText(tr("Folder name (Tab to switch mode)"));
        auto prompt = target_parent.has_value()
            ? tr("New subfolder in “%1”:").arg(display_title_for_desk_folder(*target_parent))
            : tr("New Desk folder:");
        start_inline_edit(InlineEditKind::NewDeskFolder, prompt, {});
    } else {
        m_inline_edit_desk_parent_folder_id.clear();
        m_inline_edit_parent_folder_id = current_shelf_target_folder_id();
        m_inline_edit->setPlaceholderText(tr("Folder name (Tab to switch mode)"));
        start_inline_edit(InlineEditKind::NewShelfFolder, tr("New Shelf folder:"), {});
    }
}

void BlujayOverlay::update_inline_mode_chips()
{
    bool show_mode_chips = (m_inline_edit_kind == InlineEditKind::NewDeskFolder || m_inline_edit_kind == InlineEditKind::NewShelfFolder);
    if (!show_mode_chips) {
        m_inline_mode_normal->setVisible(false);
        m_inline_mode_isolated->setVisible(false);
        m_inline_mode_private->setVisible(false);
        return;
    }

    auto parent_mode = BlujayTabTree::FolderMode::Default;
    if (m_inline_edit_kind == InlineEditKind::NewDeskFolder && m_inline_edit_desk_parent_folder_id.has_value() && m_tab_tree.has_folder(*m_inline_edit_desk_parent_folder_id)) {
        parent_mode = m_tab_tree.folder_mode(*m_inline_edit_desk_parent_folder_id);
    } else if (m_inline_edit_kind == InlineEditKind::NewShelfFolder && m_inline_edit_parent_folder_id.has_value()) {
        parent_mode = shelf_folder_session(*m_inline_edit_parent_folder_id).mode;
    }

    if (parent_mode == BlujayTabTree::FolderMode::Private) {
        m_inline_mode_normal->setText(tr("Inherit"));
        m_inline_mode_private->setText(tr("New Private"));
        m_inline_mode_normal->setVisible(true);
        m_inline_mode_isolated->setVisible(false);
        m_inline_mode_private->setVisible(true);
        if (m_inline_edit_mode == BlujayTabTree::FolderMode::Isolated)
            set_inline_edit_mode(BlujayTabTree::FolderMode::Default);
    } else if (parent_mode == BlujayTabTree::FolderMode::Isolated) {
        m_inline_mode_normal->setText(tr("Inherit"));
        m_inline_mode_isolated->setText(tr("New Isolated"));
        m_inline_mode_private->setText(tr("Private"));
        m_inline_mode_normal->setVisible(true);
        m_inline_mode_isolated->setVisible(true);
        m_inline_mode_private->setVisible(true);
    } else {
        m_inline_mode_normal->setText(tr("Normal"));
        m_inline_mode_isolated->setText(tr("Isolated"));
        m_inline_mode_private->setText(tr("Private"));
        m_inline_mode_normal->setVisible(true);
        m_inline_mode_isolated->setVisible(true);
        m_inline_mode_private->setVisible(true);
    }
}

void BlujayOverlay::set_inline_edit_mode(BlujayTabTree::FolderMode mode)
{
    m_inline_edit_mode = mode;
    if (m_inline_mode_normal)
        m_inline_mode_normal->setChecked(mode == BlujayTabTree::FolderMode::Default);
    if (m_inline_mode_isolated)
        m_inline_mode_isolated->setChecked(mode == BlujayTabTree::FolderMode::Isolated);
    if (m_inline_mode_private)
        m_inline_mode_private->setChecked(mode == BlujayTabTree::FolderMode::Private);
    apply_theme();
}

void BlujayOverlay::cycle_inline_edit_mode(int delta)
{
    Vector<BlujayTabTree::FolderMode> available;
    if (m_inline_mode_normal && m_inline_mode_normal->isVisible())
        available.append(BlujayTabTree::FolderMode::Default);
    if (m_inline_mode_isolated && m_inline_mode_isolated->isVisible())
        available.append(BlujayTabTree::FolderMode::Isolated);
    if (m_inline_mode_private && m_inline_mode_private->isVisible())
        available.append(BlujayTabTree::FolderMode::Private);
    if (available.is_empty())
        return;

    int idx = 0;
    for (size_t i = 0; i < available.size(); ++i) {
        if (available[i] == m_inline_edit_mode) {
            idx = static_cast<int>(i);
            break;
        }
    }
    int count = static_cast<int>(available.size());
    idx = (idx + delta % count + count) % count;
    set_inline_edit_mode(available[idx]);
}

void BlujayOverlay::start_inline_edit(InlineEditKind kind, QString const& prompt, QString const& initial_text)
{
    m_inline_edit_kind = kind;
    m_inline_edit_is_in_place = false;
    update_inline_mode_chips();
    m_inline_edit_label->setText(prompt);
    m_inline_edit->setText(initial_text);
    m_inline_edit_bar->show();
    m_inline_edit->setFocus(Qt::ShortcutFocusReason);
    m_inline_edit->selectAll();
    apply_theme();
    update_hint();
}

void BlujayOverlay::start_in_place_edit(InlineEditKind kind, QRect const& target_rect, QString const& initial_text, BlujayOverlayList* list, int row)
{
    m_inline_edit_kind = kind;
    m_inline_edit_is_in_place = true;
    m_desk_delegate->set_editing_row(list == m_desk_rows ? row : -1);
    m_shelf_delegate->set_editing_row(list == m_shelf_rows ? row : -1);
    if (list)
        list->viewport()->update();

    m_in_place_edit->setGeometry(target_rect);
    m_in_place_edit->setText(initial_text);
    m_in_place_edit->show();
    m_in_place_edit->raise();
    m_in_place_edit->setFocus(Qt::ShortcutFocusReason);
    m_in_place_edit->selectAll();
    update_hint();
}

void BlujayOverlay::start_in_place_rename_for_current_row(InlineEditKind kind, QString const& initial_text)
{
    auto* list = active_list();
    auto* item = list->currentItem();
    if (!item || !(item->flags() & Qt::ItemIsSelectable))
        return;

    list->scrollToItem(item);
    auto* delegate = list == m_desk_rows ? m_desk_delegate : m_shelf_delegate;
    auto index = list->indexFromItem(item);
    auto item_rect = list->visualItemRect(item);
    auto title_rect = delegate->title_rect_for(item_rect, index);
    auto top_left = list->viewport()->mapTo(this, title_rect.topLeft());
    start_in_place_edit(kind, QRect(top_left, title_rect.size()), initial_text, list, list->row(item));
}

void BlujayOverlay::commit_inline_edit()
{
    auto kind = m_inline_edit_kind;
    auto mode = m_inline_edit_mode;
    auto text = (m_inline_edit_is_in_place ? m_in_place_edit->text() : m_inline_edit->text()).trimmed();
    auto shelf_id = m_inline_edit_shelf_id;
    auto parent_folder_id = m_inline_edit_parent_folder_id;
    auto desk_parent_folder_id = m_inline_edit_desk_parent_folder_id;
    auto desk_folder_id = m_inline_edit_desk_folder_id;
    auto target_tab = m_inline_edit_tab;
    cancel_inline_edit();

    if (kind == InlineEditKind::NewDeskFolder) {
        if (desk_parent_folder_id.has_value() && !m_tab_tree.has_folder(*desk_parent_folder_id))
            desk_parent_folder_id.clear();
        auto parent_effective_mode = desk_parent_folder_id.has_value()
            ? m_tab_tree.folder_mode(*desk_parent_folder_id)
            : BlujayTabTree::FolderMode::Default;
        if (parent_effective_mode == BlujayTabTree::FolderMode::Private && mode == BlujayTabTree::FolderMode::Isolated)
            mode = BlujayTabTree::FolderMode::Default;

        String folder_title;
        if (!text.isEmpty()) {
            folder_title = ak_string_from_qstring(text);
        } else if (mode == BlujayTabTree::FolderMode::Private) {
            folder_title = MUST(String::from_utf8("Private"sv));
        } else if (mode == BlujayTabTree::FolderMode::Isolated) {
            folder_title = MUST(String::from_utf8("Isolated"sv));
        } else {
            folder_title = MUST(String::from_utf8("Untitled"sv));
        }
        Optional<String> session_key;
        if (mode == BlujayTabTree::FolderMode::Private)
            session_key = next_private_session_key();
        else if (mode == BlujayTabTree::FolderMode::Isolated)
            session_key = next_isolated_container_id();

        if (m_task_scope_folder_id.has_value() && m_task_scope_folder_id != desk_parent_folder_id)
            m_tab_tree.prune_folder_if_empty(*m_task_scope_folder_id);
        auto folder_id = m_tab_tree.create_empty_folder(folder_title, mode, AK::move(session_key), desk_parent_folder_id);
        set_task_scope_folder(folder_id);
        set_active_pane(Pane::Desk, false);
        start_editing(Mode::NewTab, false);
        return;
    }
    if (kind == InlineEditKind::NewShelfFolder) {
        if (text.isEmpty())
            return;
        Optional<String const&> parent_ref;
        if (parent_folder_id.has_value())
            parent_ref = *parent_folder_id;
        auto new_folder_id = Application::bookmark_store().add_folder(ak_string_from_qstring(text), parent_ref);
        if (mode == BlujayTabTree::FolderMode::Private) {
            m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
            persist_shelf_state();
        } else if (mode == BlujayTabTree::FolderMode::Isolated) {
            m_shelf_folder_sessions.set(new_folder_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = next_isolated_container_id() });
            persist_shelf_state();
        }
        if (parent_folder_id.has_value())
            m_collapsed_shelf_folders.remove(*parent_folder_id);
        set_active_pane(Pane::Shelf, false);
        rebuild_rows();
        show_toast(tr("Created folder “%1”").arg(text));
    } else if (kind == InlineEditKind::RenameShelfItem) {
        if (text.isEmpty() || shelf_id.isEmpty())
            return;
        auto& store = Application::bookmark_store();
        auto id = ak_string_from_qstring(shelf_id);
        auto item = store.find_item_by_id(id);
        if (!item.has_value())
            return;
        auto new_title = ak_string_from_qstring(text);
        if (item->is_folder()) {
            if (item->folder().title != new_title) {
                push_undo_entry(UndoRenamedShelfItem {
                    .id = id,
                    .is_folder = true,
                    .url = {},
                    .previous_title = item->folder().title,
                });
                store.edit_folder(id, new_title);
            }
        } else {
            if (item->bookmark().title != new_title) {
                push_undo_entry(UndoRenamedShelfItem {
                    .id = id,
                    .is_folder = false,
                    .url = item->bookmark().url,
                    .previous_title = item->bookmark().title,
                });
                store.edit_bookmark(id, item->bookmark().url, new_title);
            }
        }
        show_toast(tr("Renamed to “%1”").arg(text));
    } else if (kind == InlineEditKind::RenameDeskTask) {
        if (!target_tab)
            return;
        auto previous_title = m_tab_tree.custom_title(target_tab);
        Optional<String> next_title = text.isEmpty() ? OptionalNone {} : Optional<String>(ak_string_from_qstring(text));
        if (previous_title != next_title) {
            if (target_tab->is_private() == WebView::IsPrivate::No) {
                push_undo_entry(UndoRenamedDeskTab {
                    .tab = target_tab,
                    .previous_title = AK::move(previous_title),
                });
            }
            m_tab_tree.set_custom_title(target_tab, AK::move(next_title));
        }
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        show_toast(text.isEmpty() ? tr("Reset tab name") : tr("Named “%1”").arg(text));
    } else if (kind == InlineEditKind::RenameDeskFolder) {
        if (!desk_folder_id.has_value() || !m_tab_tree.has_folder(*desk_folder_id) || text.isEmpty())
            return;
        auto previous_title = m_tab_tree.folder_title(*desk_folder_id);
        auto next_title = ak_string_from_qstring(text);
        if (previous_title.has_value() && *previous_title != next_title) {
            if (!m_tab_tree.is_folder_private(*desk_folder_id)) {
                push_undo_entry(UndoRenamedDeskFolder {
                    .folder_id = *desk_folder_id,
                    .previous_title = AK::move(*previous_title),
                });
            }
            m_tab_tree.rename_folder(*desk_folder_id, AK::move(next_title));
        }
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        update_pane_headers();
        show_toast(tr("Renamed folder to “%1”").arg(text));
    }
}

void BlujayOverlay::cancel_inline_edit()
{
    if (m_inline_edit_kind == InlineEditKind::None)
        return;
    m_inline_edit_kind = InlineEditKind::None;
    m_inline_edit_mode = BlujayTabTree::FolderMode::Default;
    m_inline_edit_is_in_place = false;
    m_inline_edit_shelf_id.clear();
    m_inline_edit_parent_folder_id.clear();
    m_inline_edit_desk_parent_folder_id.clear();
    m_inline_edit_desk_folder_id.clear();
    m_inline_edit_tab = nullptr;
    m_inline_edit_bar->hide();
    m_in_place_edit->hide();
    m_desk_delegate->set_editing_row(-1);
    m_shelf_delegate->set_editing_row(-1);
    m_desk_header->set_editing_scope(false);
    m_desk_rows->viewport()->update();
    m_shelf_rows->viewport()->update();
    apply_theme();
    update_hint();
    if (isVisible())
        reclaim_focus();
}

void BlujayOverlay::handle_desk_drop_on_desk(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement placement)
{
    auto* dragged = tab_from_pointer_value(dragged_tab_ptr);
    if (!dragged)
        return;

    auto const dragged_mode = mode_of_tab(dragged);

    auto place_into_folder = [&](BlujayTabTree::DeskFolderId folder_id, bool announce_move) {
        auto dest_mode = m_tab_tree.folder_mode(folder_id);
        auto dest_key = m_tab_tree.folder_session_key(folder_id);
        if (dest_mode == BlujayTabTree::FolderMode::Private && dragged_mode != BlujayTabTree::FolderMode::Private) {
            if (auto* reopened = reopen_tab_in_session(*dragged, WebView::IsPrivate::Yes, dest_key, true)) {
                m_tab_tree.add_to_folder(reopened, folder_id, BlujayTabTree::InsertPosition::Last);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                show_toast(tr("Moved to Private folder (erased from history)"));
            }
            return;
        }
        if (dragged_mode == BlujayTabTree::FolderMode::Default && dest_mode == BlujayTabTree::FolderMode::Isolated) {
            if (auto* reopened = reopen_tab_in_session(*dragged, WebView::IsPrivate::No, dest_key, false)) {
                m_tab_tree.add_to_folder(reopened, folder_id, BlujayTabTree::InsertPosition::Last);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                show_toast(tr("Moved to Isolated folder"));
            }
            return;
        }
        m_tab_tree.add_to_folder(dragged, folder_id, BlujayTabTree::InsertPosition::Last);
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        if (announce_move)
            show_toast(tr("Moved into “%1”").arg(display_title_for_desk_folder(folder_id)));
    };

    if (!target_item) {
        // Dropped in empty space: pull out to a loose top-level tab (or peer inside current scoped folder).
        if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id)) {
            place_into_folder(*m_task_scope_folder_id, false);
        } else {
            m_tab_tree.make_top_level(dragged);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
        }
        return;
    }

    auto target_kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
    if (target_kind == RowKind::DeskFolder) {
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(target_item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
        if (placement == DropPlacement::Onto && m_tab_tree.has_folder(folder_id)) {
            place_into_folder(folder_id, true);
            return;
        }
        auto dest_parent = m_tab_tree.parent_folder_of(folder_id);
        if (dest_parent.has_value() && m_tab_tree.has_folder(*dest_parent)) {
            place_into_folder(*dest_parent, false);
        } else {
            m_tab_tree.make_top_level(dragged);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
        }
        return;
    }

    if (target_kind != RowKind::OpenTab)
        return;

    auto* target = tab_from_item(target_item);
    if (!target || target == dragged)
        return;

    auto const target_mode = mode_of_tab(target);
    auto const target_session = target->session_key();
    auto const target_folder = m_tab_tree.folder_of(target);
    bool const target_folder_is_private = target_folder.has_value() && m_tab_tree.is_folder_private(*target_folder);

    if ((target_mode == BlujayTabTree::FolderMode::Private || target_folder_is_private) && dragged_mode != BlujayTabTree::FolderMode::Private) {
        auto priv_key = target_mode == BlujayTabTree::FolderMode::Private ? target_session : m_tab_tree.folder_session_key(*target_folder);
        if (auto* reopened = reopen_tab_in_session(*dragged, WebView::IsPrivate::Yes, priv_key, true)) {
            if (placement == DropPlacement::Onto) {
                m_tab_tree.attach_child(reopened, target, BlujayTabTree::InsertPosition::Last);
                m_tab_tree.set_collapsed(target, false);
            } else {
                m_tab_tree.attach_sibling(reopened, target);
            }
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
            show_toast(tr("Moved to Private session (erased from history)"));
        }
        return;
    }
    if (dragged_mode == BlujayTabTree::FolderMode::Default && target_mode == BlujayTabTree::FolderMode::Isolated) {
        if (auto* reopened = reopen_tab_in_session(*dragged, WebView::IsPrivate::No, target_session, false)) {
            if (placement == DropPlacement::Onto) {
                m_tab_tree.attach_child(reopened, target, BlujayTabTree::InsertPosition::Last);
                m_tab_tree.set_collapsed(target, false);
            } else {
                m_tab_tree.attach_sibling(reopened, target);
            }
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
            show_toast(tr("Moved to Isolated session"));
        }
        return;
    }

    if (placement == DropPlacement::Onto) {
        m_tab_tree.attach_child(dragged, target, BlujayTabTree::InsertPosition::Last);
        m_tab_tree.set_collapsed(target, false);
        show_toast(tr("Nested tab"));
    } else if (parent_tab_of(target) || target_folder.has_value()) {
        m_tab_tree.attach_sibling(dragged, target);
    } else {
        m_tab_tree.make_top_level(dragged);
    }

    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
}

void BlujayOverlay::handle_desk_folder_drop_on_desk(BlujayTabTree::DeskFolderId dragged_folder_id, QListWidgetItem* target_item, DropPlacement placement)
{
    if (!m_tab_tree.has_folder(dragged_folder_id))
        return;

    Optional<BlujayTabTree::DeskFolderId> dest_parent;
    if (!target_item) {
        if (m_task_scope_folder_id.has_value() && m_tab_tree.has_folder(*m_task_scope_folder_id))
            dest_parent = *m_task_scope_folder_id;
    } else {
        auto target_kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
        if (target_kind == RowKind::DeskFolder) {
            auto target_folder_id = static_cast<BlujayTabTree::DeskFolderId>(target_item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
            if (!m_tab_tree.has_folder(target_folder_id))
                return;
            if (placement == DropPlacement::Onto)
                dest_parent = target_folder_id;
            else
                dest_parent = m_tab_tree.parent_folder_of(target_folder_id);
        } else if (target_kind == RowKind::OpenTab) {
            if (auto* target_tab = tab_from_item(target_item))
                dest_parent = m_tab_tree.folder_of(target_tab);
        } else {
            return;
        }
    }

    if (dest_parent.has_value()) {
        if (*dest_parent == dragged_folder_id || m_tab_tree.is_folder_ancestor(dragged_folder_id, *dest_parent))
            return;
    }
    if (m_tab_tree.parent_folder_of(dragged_folder_id) == dest_parent)
        return;

    auto own_mode = m_tab_tree.own_folder_mode(dragged_folder_id);
    auto old_effective_mode = m_tab_tree.folder_mode(dragged_folder_id);
    auto old_effective_key = m_tab_tree.folder_session_key(dragged_folder_id);
    auto dest_effective_mode = dest_parent.has_value() ? m_tab_tree.folder_mode(*dest_parent) : BlujayTabTree::FolderMode::Default;
    auto dest_effective_key = dest_parent.has_value() ? m_tab_tree.folder_session_key(*dest_parent) : Optional<String> {};

    QString toast_message;
    if (dest_effective_mode == BlujayTabTree::FolderMode::Private && old_effective_mode != BlujayTabTree::FolderMode::Private) {
        // Moving a non-Private folder into a Private folder tightens its tabs into that Private session and erases history.
        m_tab_tree.set_folder_mode(dragged_folder_id, BlujayTabTree::FolderMode::Default, {});
        m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
        reopen_inheriting_folder_tabs(dragged_folder_id, old_effective_mode, old_effective_key, BlujayTabTree::FolderMode::Private, dest_effective_key, true);
        toast_message = tr("Moved into Private folder (erased from history)");
    } else if (own_mode == BlujayTabTree::FolderMode::Default) {
        if (old_effective_mode == dest_effective_mode && old_effective_key == dest_effective_key) {
            m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
        } else if (old_effective_mode == BlujayTabTree::FolderMode::Default && dest_effective_mode != BlujayTabTree::FolderMode::Default) {
            m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
            reopen_inheriting_folder_tabs(dragged_folder_id, old_effective_mode, old_effective_key, dest_effective_mode, dest_effective_key, dest_effective_mode == BlujayTabTree::FolderMode::Private);
            toast_message = dest_effective_mode == BlujayTabTree::FolderMode::Private
                ? tr("Moved into Private folder (erased from history)")
                : tr("Moved into Isolated folder");
        } else {
            // Pulling an inheriting subfolder out of an Isolated/Private parent: promote its own mode so open tabs keep their live session.
            m_tab_tree.set_folder_mode(dragged_folder_id, old_effective_mode, old_effective_key);
            m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
        }
    } else {
        m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
    }

    if (dest_parent.has_value() && m_tab_tree.has_folder(*dest_parent))
        m_tab_tree.set_folder_collapsed(*dest_parent, false);

    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
    update_pane_headers();
    notify_desk_changed();
    if (!toast_message.isEmpty())
        show_toast(toast_message);
    else if (dest_parent.has_value())
        show_toast(tr("Moved into “%1”").arg(display_title_for_desk_folder(*dest_parent)));
    else
        show_toast(tr("Moved folder to Desk"));
}

void BlujayOverlay::handle_desk_drop_on_shelf(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement placement)
{
    auto* dragged = tab_from_pointer_value(dragged_tab_ptr);
    if (!dragged)
        return;

    Optional<String> target_folder_id;
    Optional<size_t> insert_index;

    if (target_item) {
        auto kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::ShelfFolder && placement == DropPlacement::Onto) {
            target_folder_id = ak_string_from_qstring(target_item->data(ROW_SHELF_ID_ROLE).toString());
        } else if (kind == RowKind::ShelfFolder || kind == RowKind::Bookmark) {
            auto parent_qstr = target_item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
            if (!parent_qstr.isEmpty())
                target_folder_id = ak_string_from_qstring(parent_qstr);
            int idx = target_item->data(ROW_SHELF_SIBLING_INDEX_ROLE).toInt();
            insert_index = static_cast<size_t>(placement == DropPlacement::Below ? idx + 1 : idx);
        }
    }

    // Dragging a collapsed parent tab saves the whole branch as a Shelf folder.
    if (m_tab_tree.is_collapsed(dragged) && m_tab_tree.has_children(dragged))
        save_branch_to_shelf(dragged, target_folder_id, insert_index);
    else
        save_tab_to_shelf(dragged, target_folder_id, insert_index);
}

void BlujayOverlay::handle_desk_folder_drop_on_shelf(BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target_item, DropPlacement placement)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    Optional<String> target_folder_id;
    Optional<size_t> insert_index;

    if (target_item) {
        auto kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
        if (kind == RowKind::ShelfFolder && placement == DropPlacement::Onto) {
            target_folder_id = ak_string_from_qstring(target_item->data(ROW_SHELF_ID_ROLE).toString());
        } else if (kind == RowKind::ShelfFolder || kind == RowKind::Bookmark) {
            auto parent_qstr = target_item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
            if (!parent_qstr.isEmpty())
                target_folder_id = ak_string_from_qstring(parent_qstr);
            int idx = target_item->data(ROW_SHELF_SIBLING_INDEX_ROLE).toInt();
            insert_index = static_cast<size_t>(placement == DropPlacement::Below ? idx + 1 : idx);
        }
    }

    save_desk_folder_to_shelf(folder_id, target_folder_id, insert_index);
}

void BlujayOverlay::handle_shelf_drop_on_shelf(String const& dragged_id, QListWidgetItem* target_item, DropPlacement placement)
{
    auto& store = Application::bookmark_store();
    Optional<String> target_folder_id;
    size_t target_index = store.root_items().size();

    if (target_item) {
        auto kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
        auto target_id = ak_string_from_qstring(target_item->data(ROW_SHELF_ID_ROLE).toString());
        if (target_id == dragged_id)
            return;

        if (kind == RowKind::ShelfFolder && placement == DropPlacement::Onto) {
            target_folder_id = target_id;
            if (auto folder = store.find_item_by_id(target_id); folder.has_value() && folder->is_folder())
                target_index = folder->folder().children.size();
            m_collapsed_shelf_folders.remove(target_id);
        } else if (kind == RowKind::ShelfFolder || kind == RowKind::Bookmark) {
            auto parent_qstr = target_item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
            if (!parent_qstr.isEmpty())
                target_folder_id = ak_string_from_qstring(parent_qstr);
            int idx = target_item->data(ROW_SHELF_SIBLING_INDEX_ROLE).toInt();
            target_index = static_cast<size_t>(placement == DropPlacement::Below ? idx + 1 : idx);
        }
    }

    Optional<String const&> folder_ref;
    if (target_folder_id.has_value())
        folder_ref = *target_folder_id;

    store.move_item(dragged_id, folder_ref, target_index);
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
    auto saved_pane = m_active_pane;
    auto* list = list_for_pane(saved_pane);
    auto* item = list->currentItem();
    auto kind = item ? item->data(ROW_KIND_ROLE) : QVariant {};
    auto url = item ? item->data(ROW_URL_ROLE) : QVariant {};
    auto shelf_id = item ? item->data(ROW_SHELF_ID_ROLE) : QVariant {};
    auto desk_folder_id = item ? item->data(ROW_DESK_FOLDER_ID_ROLE) : QVariant {};
    auto tab_ptr = item ? item->data(ROW_TAB_PTR_ROLE) : QVariant {};
    auto is_verbatim_search = item ? item->data(ROW_IS_VERBATIM_SEARCH_ROLE) : QVariant {};
    rebuild_rows();
    if (!kind.isValid())
        return;

    list = list_for_pane(saved_pane);
    auto restore = [&](int row) {
        set_active_pane(saved_pane, false);
        select_row(list, row);
    };
    for (int row = 0; row < list->count(); ++row) {
        auto* candidate = list->item(row);
        if (candidate->data(ROW_KIND_ROLE) != kind)
            continue;
        if (is_verbatim_search.toBool() && candidate->data(ROW_IS_VERBATIM_SEARCH_ROLE).toBool()) {
            restore(row);
            return;
        }
        if (desk_folder_id.isValid() && desk_folder_id.toULongLong() != 0 && candidate->data(ROW_DESK_FOLDER_ID_ROLE) == desk_folder_id) {
            restore(row);
            return;
        }
        if (shelf_id.isValid() && !shelf_id.toString().isEmpty() && candidate->data(ROW_SHELF_ID_ROLE) == shelf_id) {
            restore(row);
            return;
        }
        if (tab_ptr.isValid() && candidate->data(ROW_TAB_PTR_ROLE) == tab_ptr) {
            restore(row);
            return;
        }
        if (url.isValid() && !url.toString().isEmpty() && candidate->data(ROW_URL_ROLE) == url) {
            restore(row);
            return;
        }
    }
}

void BlujayOverlay::rebuild_rows_keeping_selection()
{
    auto desk_row = m_desk_rows->currentRow();
    auto shelf_row = m_shelf_rows->currentRow();
    rebuild_rows();
    if (desk_row >= 0)
        select_row(m_desk_rows, qMin(desk_row, m_desk_rows->count() - 1));
    if (shelf_row >= 0)
        select_row(m_shelf_rows, qMin(shelf_row, m_shelf_rows->count() - 1));
}

Vector<void*> BlujayOverlay::all_window_tabs() const
{
    Vector<void*> all_tabs;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i))
                all_tabs.append(tab);
        }
    }
    return all_tabs;
}

Vector<BlujayTabTree::DeskEntry> BlujayOverlay::ordered_desk_entries(bool include_tree, bool respect_collapsed)
{
    if (include_tree) {
        auto all_tabs = all_window_tabs();
        Vector<void*> recent_tabs;
        for (auto* tab : tabs_by_recency())
            recent_tabs.append(tab);

        BlujayTabTree::DeskOrderOptions options;
        options.scope_folder_id = m_task_scope_folder_id;
        options.respect_collapsed = respect_collapsed;
        return m_tab_tree.ordered_desk_entries(all_tabs, recent_tabs, options);
    }

    Vector<BlujayTabTree::DeskEntry> entries;
    for (auto* tab : tabs_by_recency()) {
        entries.append({
            .kind = BlujayTabTree::DeskEntry::Kind::Tab,
            .tab = tab,
        });
    }
    return entries;
}

BookmarkItem const* BlujayOverlay::find_numbered_shelf_bookmark(Vector<BookmarkItem> const& items, HashTable<String> const& collapsed_folders, int number)
{
    if (number < 1 || number > 9)
        return nullptr;

    int seen = 0;
    BookmarkItem const* target = nullptr;
    auto walk = [&](auto& self, Vector<BookmarkItem> const& nodes) -> void {
        for (auto const& entry : nodes) {
            if (target)
                return;
            if (entry.is_folder()) {
                if (!collapsed_folders.contains(entry.id))
                    self(self, entry.folder().children);
                continue;
            }
            if (++seen == number) {
                target = &entry;
                return;
            }
        }
    };
    walk(walk, items);
    return target;
}

void BlujayOverlay::activate_shelf_number(int number)
{
    auto const* target = find_numbered_shelf_bookmark(Application::bookmark_store().root_items(), m_collapsed_shelf_folders, number);
    if (!target)
        return;

    auto item_session = shelf_item_session(target->id);
    m_pending_new_tab_mode = BlujayTabTree::FolderMode::Default;
    m_mode = Mode::CurrentTab;
    open_shelf_url(target->bookmark().url, false, item_session);
}

void BlujayOverlay::go_to_shelf_number(int number)
{
    if (number < 1 || number > 9)
        return;
    for (int row = 0; row < m_shelf_rows->count(); ++row) {
        auto* item = m_shelf_rows->item(row);
        if (item->data(ROW_NUMBER_ROLE).toInt() != number)
            continue;
        set_active_pane(Pane::Shelf, false);
        select_row(m_shelf_rows, row);
        activate_selected_row(false);
        return;
    }
}

void BlujayOverlay::toggle_bookmark()
{
    auto& store = Application::bookmark_store();
    if (m_active_pane == Pane::Desk) {
        if (auto* tab = selected_tab()) {
            if (is_blank(tab->url()))
                return;
            auto url = tab->url();
            if (auto existing = store.find_bookmark_by_url(url); existing.has_value()) {
                auto id = existing->id;
                store.remove_item(id);
                show_toast(tr("Removed from Shelf"));
                return;
            }
            save_tab_to_shelf(tab, current_shelf_target_folder_id());
            return;
        }
    }

    if (auto shelf_id = selected_shelf_id(); !shelf_id.isEmpty()) {
        store.remove_item(ak_string_from_qstring(shelf_id));
        show_toast(tr("Removed from Shelf"));
    }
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
    case BlujayCommand::Search:
        start_editing(Mode::NewTab, false);
        return;
    case BlujayCommand::NewPrivateTab:
        start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Private);
        return;
    case BlujayCommand::NewIsolatedTab:
        start_editing(Mode::NewTab, false, BlujayTabTree::FolderMode::Isolated);
        return;
    case BlujayCommand::SwitchPane:
        switch_pane();
        return;
    case BlujayCommand::ToggleCollapse:
        toggle_collapse_selected();
        return;
    case BlujayCommand::NavigateIn:
        navigate_in();
        return;
    case BlujayCommand::NavigateOut:
        navigate_out();
        return;
    case BlujayCommand::SaveToShelf:
        save_selected_to_shelf(false);
        return;
    case BlujayCommand::SaveBranchToShelf:
        save_selected_to_shelf(true);
        return;
    case BlujayCommand::NewFolder:
        start_new_folder_edit(m_active_pane);
        return;
    case BlujayCommand::RenameItem:
        rename_selected_item();
        return;
    case BlujayCommand::CloseTab:
        close_selected_tab();
        return;
    case BlujayCommand::CloseBranch:
        close_selected_branch();
        return;
    case BlujayCommand::Undo:
        undo();
        return;
    case BlujayCommand::ReopenClosedTab:
        close();
        Application::the().reopen_recently_closed_tab(&m_window);
        return;
    case BlujayCommand::Reload:
    case BlujayCommand::HardReload:
        reload_selected_tab(binding.command == BlujayCommand::HardReload);
        return;
    case BlujayCommand::CopyUrl:
        copy_selected_url();
        return;
    case BlujayCommand::CopyMarkdown:
        copy_selected_as_markdown();
        return;
    case BlujayCommand::ExportMarkdown:
        export_markdown_to_clipboard();
        return;
    case BlujayCommand::SaveMarkdownFile:
        save_markdown_to_file();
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
        close();
        Application::the().open_new_window(WebView::IsPrivate::No);
        return;
    case BlujayCommand::NewPrivateFolder:
        create_new_private_folder();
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
    case BlujayCommand::GoToShelfItem:
        go_to_shelf_number(binding.argument);
        return;
    case BlujayCommand::ToggleMute:
        toggle_mute_selected_tab();
        return;
    case BlujayCommand::ShowShortcuts:
        open_page("about:shortcuts"sv);
        return;
    case BlujayCommand::Close:
        close();
        return;
    }
}

namespace {

constexpr size_t MAX_UNDO_STACK_SIZE = 32;

struct FoundShelfItemLocation {
    BookmarkItem item;
    Optional<String> parent_folder_id;
    size_t index { 0 };
};

Optional<FoundShelfItemLocation> find_shelf_item_location(Vector<BookmarkItem> const& items, StringView target_id, Optional<String> const& parent_folder_id = {})
{
    for (size_t i = 0; i < items.size(); ++i) {
        auto const& item = items[i];
        if (item.id == target_id)
            return FoundShelfItemLocation { item, parent_folder_id, i };
        if (item.is_folder()) {
            if (auto found = find_shelf_item_location(item.folder().children, target_id, item.id); found.has_value())
                return found;
        }
    }
    return {};
}

String restore_shelf_item_recursive(BookmarkStore& store, BookmarkItem const& item, Optional<String> const& parent_folder_id, Optional<size_t> target_index = {})
{
    Optional<String const&> parent_ref;
    if (parent_folder_id.has_value())
        parent_ref = *parent_folder_id;

    auto current_list_size = [&]() -> size_t {
        if (parent_folder_id.has_value()) {
            if (auto parent = store.find_item_by_id(*parent_folder_id); parent.has_value() && parent->is_folder())
                return parent->folder().children.size();
        }
        return store.root_items().size();
    };

    if (item.is_folder()) {
        auto const& folder = item.folder();
        auto new_folder_id = store.add_folder(folder.title, parent_ref);
        if (target_index.has_value()) {
            auto count = current_list_size();
            if (count > 0 && *target_index < count - 1)
                store.move_item(new_folder_id, parent_ref, *target_index);
        }
        for (auto const& child : folder.children)
            restore_shelf_item_recursive(store, child, new_folder_id);
        return new_folder_id;
    }

    auto const& bookmark = item.bookmark();
    store.add_bookmark(bookmark.url, bookmark.title, bookmark.favicon_hash, parent_ref);
    String new_id;
    if (parent_folder_id.has_value()) {
        if (auto parent = store.find_item_by_id(*parent_folder_id); parent.has_value() && parent->is_folder() && !parent->folder().children.is_empty())
            new_id = parent->folder().children.last().id;
    } else if (!store.root_items().is_empty()) {
        new_id = store.root_items().last().id;
    }
    if (!new_id.is_empty() && target_index.has_value()) {
        auto count = current_list_size();
        if (count > 0 && *target_index < count - 1)
            store.move_item(new_id, parent_ref, *target_index);
    }
    return new_id;
}

}

void BlujayOverlay::push_undo_entry(UndoEntry entry)
{
    m_undo_stack.append(AK::move(entry));
    if (m_undo_stack.size() > MAX_UNDO_STACK_SIZE)
        m_undo_stack.remove(0);
    if (isVisible())
        update_hint();
}

void BlujayOverlay::consume_session_closed_tabs(ReadonlySpan<URL::URL> restored_urls)
{
    if (restored_urls.is_empty())
        return;

    auto& session = m_window.session();
    auto recent_units = session.recently_closed_units(max(restored_urls.size() * 2, static_cast<size_t>(16)));
    HashTable<SessionWindowId> consumed_ids;
    bool consumed_any = false;
    for (auto const& url : restored_urls) {
        for (auto const& unit : recent_units) {
            if (unit.was_window || unit.tab_count != 1 || consumed_ids.contains(unit.id))
                continue;
            if (unit.active_url != url)
                continue;
            consumed_ids.set(unit.id);
            (void)session.take_closed_unit(unit.id);
            consumed_any = true;
            break;
        }
    }
    if (consumed_any)
        Application::the().update_reopen_recently_closed_actions();
}

void BlujayOverlay::close_tab(Tab* tab)
{
    if (!tab)
        return;
    tab->request_close();
}

void BlujayOverlay::close_desk_folder(BlujayTabTree::DeskFolderId folder_id)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto all_tabs = all_window_tabs();
    auto ordered_all = m_tab_tree.folder_tabs_preorder(folder_id, all_tabs);
    if (ordered_all.is_empty())
        return;

    auto parent_folder = m_tab_tree.parent_folder_of(folder_id);
    bool was_scoped_in_subtree = m_task_scope_folder_id.has_value()
        && (*m_task_scope_folder_id == folder_id || m_tab_tree.is_folder_ancestor(folder_id, *m_task_scope_folder_id));

    bool const is_private_folder = m_tab_tree.is_folder_private(folder_id);
    if (is_private_folder) {
        Vector<QPointer<Tab>> leaves_first;
        for (auto* raw_tab : m_tab_tree.folder_tabs_leaves_first(folder_id))
            leaves_first.append(static_cast<Tab*>(raw_tab));
        {
            TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
            for (auto const& target : leaves_first) {
                if (target)
                    close_tab(target);
            }
        }
        if (was_scoped_in_subtree && (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id)))
            set_task_scope_folder(parent_folder.has_value() && m_tab_tree.has_folder(*parent_folder) ? parent_folder : Optional<BlujayTabTree::DeskFolderId> {});
        show_toast(tr("Closed private folder"));
        return;
    }

    auto folder_title = m_tab_tree.folder_title(folder_id).value_or(String {});

    UndoClosedTabs undo_entry;
    undo_entry.original_folder_id = folder_id;
    undo_entry.folder_title = folder_title;
    undo_entry.folder_mode = m_tab_tree.own_folder_mode(folder_id);
    undo_entry.session_key = m_tab_tree.folder_session_key(folder_id);
    undo_entry.folder_collapsed = m_tab_tree.is_folder_collapsed(folder_id);
    undo_entry.was_scoped = was_scoped_in_subtree;
    undo_entry.closed_whole_folder = true;

    // Record any enclosing ancestors that will also dissolve because folder_id contains all of their live tabs.
    Vector<BlujayTabTree::DeskFolderId> dissolving_ancestors;
    Optional<BlujayTabTree::DeskFolderId> surviving_parent = parent_folder;
    while (surviving_parent.has_value() && m_tab_tree.has_folder(*surviving_parent)) {
        if (m_tab_tree.folder_tabs_preorder(*surviving_parent, all_tabs).size() > ordered_all.size())
            break;
        dissolving_ancestors.append(*surviving_parent);
        surviving_parent = m_tab_tree.parent_folder_of(*surviving_parent);
    }
    dissolving_ancestors.reverse();
    undo_entry.external_parent_folder_id = surviving_parent;

    Optional<size_t> parent_snap_idx;
    for (auto anc_id : dissolving_ancestors) {
        size_t idx = undo_entry.folders.size();
        undo_entry.folders.append({
            .original_id = anc_id,
            .parent_folder_snapshot_index = parent_snap_idx,
            .title = m_tab_tree.folder_title(anc_id).value_or(String {}),
            .is_collapsed = m_tab_tree.is_folder_collapsed(anc_id),
            .own_mode = m_tab_tree.own_folder_mode(anc_id),
            .own_session_key = m_tab_tree.own_folder_session_key(anc_id),
        });
        parent_snap_idx = idx;
    }

    // Walk folder_id and its non-private descendant folders top-down, capturing folder snapshots and tab entries.
    struct PendingTab {
        void* raw_tab { nullptr };
        Optional<size_t> folder_snap_idx;
    };
    Vector<PendingTab> ordered_non_private;

    auto collect_subtree = [&](auto& self, BlujayTabTree::DeskFolderId current_id, Optional<size_t> parent_idx) -> void {
        if (m_tab_tree.is_folder_private(current_id))
            return;
        size_t my_idx = undo_entry.folders.size();
        undo_entry.folders.append({
            .original_id = current_id,
            .parent_folder_snapshot_index = parent_idx,
            .title = m_tab_tree.folder_title(current_id).value_or(String {}),
            .is_collapsed = m_tab_tree.is_folder_collapsed(current_id),
            .own_mode = m_tab_tree.own_folder_mode(current_id),
            .own_session_key = m_tab_tree.own_folder_session_key(current_id),
        });
        for (auto* root_tab : m_tab_tree.direct_folder_root_tabs(current_id)) {
            auto branch = m_tab_tree.subtree_preorder(root_tab, all_tabs);
            for (size_t i = 0; i < branch.size(); ++i) {
                auto* tab = static_cast<Tab*>(branch[i]);
                if (!tab || tab->is_private() == WebView::IsPrivate::Yes)
                    continue;
                ordered_non_private.append({
                    .raw_tab = branch[i],
                    .folder_snap_idx = (i == 0) ? Optional<size_t> { my_idx } : Optional<size_t> {},
                });
            }
        }
        for (auto child_id : m_tab_tree.direct_child_folders(current_id))
            self(self, child_id, my_idx);
    };
    collect_subtree(collect_subtree, folder_id, parent_snap_idx);

    HashMap<void*, size_t> index_of_tab;
    for (size_t i = 0; i < ordered_non_private.size(); ++i)
        index_of_tab.set(ordered_non_private[i].raw_tab, i);

    auto recency = tabs_by_recency();
    for (size_t i = 0; i < recency.size(); ++i) {
        if (index_of_tab.contains(recency[i])) {
            undo_entry.recency_index = i;
            break;
        }
    }

    Vector<QPointer<Tab>> ordered_pointers;
    ordered_pointers.ensure_capacity(ordered_non_private.size());
    for (auto const& entry : ordered_non_private) {
        auto* tab = static_cast<Tab*>(entry.raw_tab);
        ordered_pointers.append(tab);
        Optional<WebView::SessionHistorySnapshot> history;
        if (tab->is_loaded())
            history = tab->view().session_history_snapshot();
        else if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
            history = m_window.session().load_tab_history(*session_tab_id);

        Optional<size_t> parent_snapshot_index;
        if (auto* parent = m_tab_tree.parent_of(entry.raw_tab))
            parent_snapshot_index = index_of_tab.get(parent).copy();

        undo_entry.tabs.append({
            .url = tab->url(),
            .history = AK::move(history),
            .custom_title = m_tab_tree.custom_title(entry.raw_tab),
            .is_collapsed = m_tab_tree.is_collapsed(entry.raw_tab),
            .was_active = (tab == m_window.current_tab()),
            .parent_snapshot_index = parent_snapshot_index,
            .folder_snapshot_index = entry.folder_snap_idx,
            .session_key = tab->session_key(),
        });
    }

    Vector<QPointer<Tab>> leaves_first;
    for (auto* raw_tab : m_tab_tree.folder_tabs_leaves_first(folder_id))
        leaves_first.append(static_cast<Tab*>(raw_tab));

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        for (auto const& target : leaves_first) {
            if (target)
                close_tab(target);
        }
    }

    if (was_scoped_in_subtree && (!m_task_scope_folder_id.has_value() || !m_tab_tree.has_folder(*m_task_scope_folder_id)))
        set_task_scope_folder(surviving_parent.has_value() && m_tab_tree.has_folder(*surviving_parent) ? surviving_parent : Optional<BlujayTabTree::DeskFolderId> {});

    if (ordered_pointers.is_empty()) {
        show_toast(tr("Closed folder"));
        return;
    }

    // If any tab stayed open (e.g. a beforeunload confirmation), keep only the tabs that actually closed.
    bool closed_any = false;
    bool all_closed = true;
    for (auto const& ptr : ordered_pointers) {
        if (ptr && is_live_desk_tab(ptr))
            all_closed = false;
        else
            closed_any = true;
    }
    if (!closed_any)
        return;

    if (!all_closed) {
        UndoClosedTabs filtered;
        filtered.existing_folder_id = folder_id;
        filtered.closed_whole_folder = false;
        HashMap<size_t, size_t> remapped_indices;
        for (size_t i = 0; i < ordered_pointers.size(); ++i) {
            if (ordered_pointers[i] && is_live_desk_tab(ordered_pointers[i]))
                continue;
            auto snapshot = AK::move(undo_entry.tabs[i]);
            snapshot.folder_snapshot_index.clear();
            if (snapshot.parent_snapshot_index.has_value()) {
                if (auto remapped = remapped_indices.get(*snapshot.parent_snapshot_index); remapped.has_value())
                    snapshot.parent_snapshot_index = *remapped;
                else
                    snapshot.parent_snapshot_index.clear();
            }
            remapped_indices.set(i, filtered.tabs.size());
            filtered.tabs.append(AK::move(snapshot));
        }
        if (!filtered.tabs.is_empty())
            push_undo_entry(AK::move(filtered));
        return;
    }

    push_undo_entry(AK::move(undo_entry));
    show_toast(tr("Closed folder — press U to undo"));
}

void BlujayOverlay::close_selected_tab()
{
    if (m_active_pane == Pane::Shelf) {
        if (auto shelf_id = selected_shelf_id(); !shelf_id.isEmpty()) {
            auto row = m_shelf_rows->currentRow();
            auto id = ak_string_from_qstring(shelf_id);
            auto& store = Application::bookmark_store();
            if (auto located = find_shelf_item_location(store.root_items(), id); located.has_value()) {
                auto session = m_shelf_folder_sessions.get(id).value_or(ShelfFolderSession {});
                push_undo_entry(UndoRemovedShelfItem {
                    .item = AK::move(located->item),
                    .parent_folder_id = AK::move(located->parent_folder_id),
                    .index = located->index,
                    .session = AK::move(session),
                });
            }
            if (m_shelf_folder_sessions.remove(id))
                persist_shelf_state();
            store.remove_item(id);
            rebuild_rows();
            select_row(m_shelf_rows, qMin(row, m_shelf_rows->count() - 1));
            if (!m_shelf_rows->currentItem())
                move_selection(-1);
            show_toast(tr("Removed from Shelf — press U to undo"));
        }
        return;
    }
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        close_desk_folder(*folder_id);
        return;
    }
    close_tab(selected_tab());
}

void BlujayOverlay::close_selected_branch()
{
    if (m_active_pane != Pane::Desk) {
        close_selected_tab();
        return;
    }
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        close_desk_folder(*folder_id);
        return;
    }
    if (!nested_tabs_enabled()) {
        close_selected_tab();
        return;
    }
    auto* root = selected_tab();
    if (!root)
        return;
    if (!m_tab_tree.has_children(root)) {
        close_tab(root);
        return;
    }

    auto all_tabs = all_window_tabs();
    auto ordered = m_tab_tree.subtree_preorder(root, all_tabs);
    if (ordered.is_empty())
        return;

    if (root->is_private() == WebView::IsPrivate::Yes) {
        Vector<QPointer<Tab>> targets;
        for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
            targets.append(static_cast<Tab*>(raw_tab));
        {
            TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
            for (auto const& target : targets) {
                if (target)
                    close_tab(target);
            }
        }
        show_toast(tr("Closed private tabs"));
        return;
    }

    UndoClosedTabs undo_entry;
    undo_entry.external_parent_tab = parent_tab_of(root);
    undo_entry.existing_folder_id = m_tab_tree.folder_of(root);
    undo_entry.session_key = root->session_key();
    if (undo_entry.existing_folder_id.has_value()) {
        Vector<BlujayTabTree::DeskFolderId> dissolving;
        Optional<BlujayTabTree::DeskFolderId> cursor = *undo_entry.existing_folder_id;
        while (cursor.has_value() && m_tab_tree.has_folder(*cursor)) {
            if (m_tab_tree.folder_tabs_preorder(*cursor, all_tabs).size() != ordered.size())
                break;
            dissolving.append(*cursor);
            cursor = m_tab_tree.parent_folder_of(*cursor);
        }
        if (!dissolving.is_empty()) {
            dissolving.reverse();
            undo_entry.external_parent_folder_id = cursor;
            undo_entry.original_folder_id = undo_entry.existing_folder_id;
            undo_entry.folder_title = m_tab_tree.folder_title(*undo_entry.existing_folder_id);
            undo_entry.folder_mode = m_tab_tree.own_folder_mode(*undo_entry.existing_folder_id);
            undo_entry.folder_collapsed = m_tab_tree.is_folder_collapsed(*undo_entry.existing_folder_id);
            undo_entry.was_scoped = (m_task_scope_folder_id == undo_entry.existing_folder_id);
            for (size_t i = 0; i < dissolving.size(); ++i) {
                auto id = dissolving[i];
                undo_entry.folders.append({
                    .original_id = id,
                    .parent_folder_snapshot_index = i > 0 ? Optional<size_t> { i - 1 } : Optional<size_t> {},
                    .title = m_tab_tree.folder_title(id).value_or(String {}),
                    .is_collapsed = m_tab_tree.is_folder_collapsed(id),
                    .own_mode = m_tab_tree.own_folder_mode(id),
                    .own_session_key = m_tab_tree.own_folder_session_key(id),
                });
            }
        }
    }

    HashMap<void*, size_t> index_of_tab;
    for (size_t i = 0; i < ordered.size(); ++i)
        index_of_tab.set(ordered[i], i);

    auto recency = tabs_by_recency();
    for (size_t i = 0; i < recency.size(); ++i) {
        if (index_of_tab.contains(recency[i])) {
            undo_entry.recency_index = i;
            break;
        }
    }

    Vector<QPointer<Tab>> ordered_pointers;
    ordered_pointers.ensure_capacity(ordered.size());
    for (auto* raw_tab : ordered) {
        auto* tab = static_cast<Tab*>(raw_tab);
        ordered_pointers.append(tab);
        Optional<WebView::SessionHistorySnapshot> history;
        if (tab->is_loaded())
            history = tab->view().session_history_snapshot();
        else if (auto session_tab_id = tab->session_tab_id(); session_tab_id.has_value())
            history = m_window.session().load_tab_history(*session_tab_id);

        Optional<size_t> parent_snapshot_index;
        if (auto* parent = m_tab_tree.parent_of(raw_tab))
            parent_snapshot_index = index_of_tab.get(parent).copy();

        undo_entry.tabs.append({
            .url = tab->url(),
            .history = AK::move(history),
            .custom_title = m_tab_tree.custom_title(raw_tab),
            .is_collapsed = m_tab_tree.is_collapsed(raw_tab),
            .was_active = (tab == m_window.current_tab()),
            .parent_snapshot_index = parent_snapshot_index,
            .folder_snapshot_index = (!parent_snapshot_index.has_value() && !undo_entry.folders.is_empty())
                ? Optional<size_t> { undo_entry.folders.size() - 1 }
                : Optional<size_t> {},
            .session_key = tab->session_key(),
        });
    }

    Vector<QPointer<Tab>> targets;
    for (auto* raw_tab : m_tab_tree.subtree_leaves_first(root))
        targets.append(static_cast<Tab*>(raw_tab));

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        for (auto const& target : targets) {
            if (target)
                close_tab(target);
        }
    }

    size_t closed_count = 0;
    for (auto const& ptr : ordered_pointers) {
        if (!ptr || !is_live_desk_tab(ptr))
            ++closed_count;
    }
    if (closed_count == 0)
        return;

    if (closed_count == ordered_pointers.size()) {
        push_undo_entry(AK::move(undo_entry));
        show_toast(tr("Closed %1 tabs — press U to undo").arg(static_cast<int>(closed_count)));
    }
}

void BlujayOverlay::undo()
{
    while (!m_undo_stack.is_empty()) {
        auto entry = m_undo_stack.take_last();
        bool handled = entry.visit(
            [&](UndoClosedTabs& closed) -> bool {
                if (closed.tabs.is_empty())
                    return false;

                TemporaryChange restoring(m_is_restoring_undo, true);
                Vector<Tab*> restored_tabs;
                Vector<URL::URL> restored_urls;
                restored_tabs.ensure_capacity(closed.tabs.size());
                restored_urls.ensure_capacity(closed.tabs.size());
                Tab* tab_to_activate = nullptr;

                for (auto& snapshot : closed.tabs) {
                    auto const& tab_session_key = snapshot.session_key.has_value() ? snapshot.session_key : closed.session_key;
                    auto& tab = m_window.create_new_tab(Web::HTML::ActivateTab::No, BrowserWindow::TabLocation::end(), {}, WebView::IsPrivate::No, tab_session_key);
                    if (!snapshot.history.has_value() || tab.view().restore_session_history_from_snapshot(snapshot.history.release_value()).is_error())
                        tab.navigate(snapshot.url);
                    restored_tabs.append(&tab);
                    restored_urls.append(snapshot.url);
                    if (snapshot.was_active && !tab_to_activate)
                        tab_to_activate = &tab;
                }

                consume_session_closed_tabs(restored_urls.span());

                Vector<void*> folder_roots;
                for (size_t i = 0; i < restored_tabs.size(); ++i) {
                    auto* tab = restored_tabs[i];
                    auto const& snapshot = closed.tabs[i];
                    if (snapshot.parent_snapshot_index.has_value() && *snapshot.parent_snapshot_index < restored_tabs.size()) {
                        auto* parent = restored_tabs[*snapshot.parent_snapshot_index];
                        m_tab_tree.attach_child(tab, parent, BlujayTabTree::InsertPosition::Last);
                        if (auto* trail = m_window.blujay_history_trail())
                            trail->did_open_child_tab(*tab, *parent);
                    } else {
                        folder_roots.append(tab);
                    }
                    if (snapshot.custom_title.has_value())
                        m_tab_tree.set_custom_title(tab, snapshot.custom_title);
                    if (snapshot.is_collapsed)
                        m_tab_tree.set_collapsed(tab, true);
                }

                Optional<BlujayTabTree::DeskFolderId> restored_folder_id;
                HashMap<BlujayTabTree::DeskFolderId, BlujayTabTree::DeskFolderId> remapped_folder_ids;

                auto restore_folder_hierarchy = [&]() {
                    Vector<BlujayTabTree::DeskFolderId> created_ids;
                    created_ids.ensure_capacity(closed.folders.size());
                    Optional<BlujayTabTree::DeskFolderId> external_parent;
                    if (closed.external_parent_folder_id.has_value() && m_tab_tree.has_folder(*closed.external_parent_folder_id))
                        external_parent = *closed.external_parent_folder_id;

                    for (size_t i = 0; i < closed.folders.size(); ++i) {
                        auto const& f = closed.folders[i];
                        Optional<BlujayTabTree::DeskFolderId> parent_id = external_parent;
                        if (f.parent_folder_snapshot_index.has_value() && *f.parent_folder_snapshot_index < created_ids.size())
                            parent_id = created_ids[*f.parent_folder_snapshot_index];
                        auto new_id = m_tab_tree.create_empty_folder(f.title, f.own_mode, f.own_session_key, parent_id);
                        m_tab_tree.set_folder_collapsed(new_id, f.is_collapsed);
                        created_ids.append(new_id);
                        if (f.original_id != 0)
                            remapped_folder_ids.set(f.original_id, new_id);
                        if (closed.original_folder_id.has_value() && f.original_id == *closed.original_folder_id)
                            restored_folder_id = new_id;
                    }
                    for (size_t i = 0; i < restored_tabs.size(); ++i) {
                        auto const& snapshot = closed.tabs[i];
                        if (!snapshot.parent_snapshot_index.has_value() && snapshot.folder_snapshot_index.has_value() && *snapshot.folder_snapshot_index < created_ids.size())
                            m_tab_tree.add_to_folder(restored_tabs[i], created_ids[*snapshot.folder_snapshot_index], BlujayTabTree::InsertPosition::Last);
                    }
                    // Prune any empty folders bottom-up (e.g., a subfolder that only held Private tabs).
                    for (size_t i = created_ids.size(); i > 0; --i)
                        m_tab_tree.prune_folder_if_empty(created_ids[i - 1]);
                    if (restored_folder_id.has_value() && !m_tab_tree.has_folder(*restored_folder_id))
                        restored_folder_id.clear();
                    if (!restored_folder_id.has_value() && !created_ids.is_empty() && m_tab_tree.has_folder(created_ids.last()))
                        restored_folder_id = created_ids.last();
                };

                if (closed.closed_whole_folder && !closed.folders.is_empty()) {
                    restore_folder_hierarchy();
                } else if (closed.closed_whole_folder && closed.folder_title.has_value()) {
                    restored_folder_id = m_tab_tree.create_folder(*closed.folder_title, folder_roots.span(), closed.folder_collapsed, closed.folder_mode, closed.session_key);
                } else if (!restored_tabs.is_empty()) {
                    auto* root_tab = restored_tabs[0];
                    if (closed.external_parent_tab && is_live_desk_tab(closed.external_parent_tab)) {
                        m_tab_tree.attach_child(root_tab, closed.external_parent_tab, BlujayTabTree::InsertPosition::First);
                        if (auto* trail = m_window.blujay_history_trail(); trail && closed.external_parent_tab->browser_window() == &m_window)
                            trail->did_open_child_tab(*root_tab, *closed.external_parent_tab);
                    } else if (closed.existing_folder_id.has_value() && m_tab_tree.has_folder(*closed.existing_folder_id)) {
                        m_tab_tree.add_to_folder(root_tab, *closed.existing_folder_id, BlujayTabTree::InsertPosition::First);
                    } else if (!closed.folders.is_empty()) {
                        restore_folder_hierarchy();
                    } else if (closed.folder_title.has_value()) {
                        restored_folder_id = m_tab_tree.create_folder(*closed.folder_title, folder_roots.span(), closed.folder_collapsed, closed.folder_mode, closed.session_key);
                    }
                    for (auto const& child : closed.adopted_children) {
                        if (child && child != root_tab && is_live_desk_tab(child))
                            m_tab_tree.attach_child(child, root_tab, BlujayTabTree::InsertPosition::Last);
                    }
                }

                if (restored_folder_id.has_value()) {
                    if (closed.was_scoped)
                        set_task_scope_folder(*restored_folder_id);
                    if (closed.original_folder_id.has_value() && !remapped_folder_ids.contains(*closed.original_folder_id))
                        remapped_folder_ids.set(*closed.original_folder_id, *restored_folder_id);
                    if (!remapped_folder_ids.is_empty()) {
                        for (auto& older : m_undo_stack) {
                            older.visit(
                                [&](UndoClosedTabs& older_closed) {
                                    if (older_closed.existing_folder_id.has_value()) {
                                        if (auto mapped = remapped_folder_ids.get(*older_closed.existing_folder_id); mapped.has_value())
                                            older_closed.existing_folder_id = *mapped;
                                    }
                                    if (older_closed.external_parent_folder_id.has_value()) {
                                        if (auto mapped = remapped_folder_ids.get(*older_closed.external_parent_folder_id); mapped.has_value())
                                            older_closed.external_parent_folder_id = *mapped;
                                    }
                                },
                                [&](UndoRenamedDeskFolder& older_rename) {
                                    if (auto mapped = remapped_folder_ids.get(older_rename.folder_id); mapped.has_value())
                                        older_rename.folder_id = *mapped;
                                },
                                [](auto&) {});
                        }
                    }
                }

                if (tab_to_activate) {
                    if (int index = m_window.tab_index(tab_to_activate); index >= 0)
                        m_window.activate_tab(index);
                }

                // Restore the tabs/folder to their prior recency position on the Desk rather than dropping them at the bottom.
                {
                    HashTable<Tab*> restored_set;
                    for (auto* tab : restored_tabs)
                        restored_set.set(tab);

                    Vector<QPointer<Tab>> synced_recency;
                    for (auto* existing : tabs_by_recency()) {
                        if (existing && !restored_set.contains(existing))
                            synced_recency.append(existing);
                    }
                    size_t insert_at = closed.recency_index.has_value()
                        ? min(*closed.recency_index, synced_recency.size())
                        : 0;
                    for (size_t i = 0; i < restored_tabs.size(); ++i)
                        synced_recency.insert(insert_at + i, QPointer<Tab> { restored_tabs[i] });
                    m_recent_tabs = AK::move(synced_recency);
                }

                schedule_persist_tab_tree();
                set_active_pane(Pane::Desk, false);
                rebuild_rows();
                update_pane_headers();

                if (restored_folder_id.has_value() && (!m_task_scope_folder_id.has_value() || m_tab_tree.parent_folder_of(*restored_folder_id) == m_task_scope_folder_id)) {
                    for (int i = 0; i < m_desk_rows->count(); ++i) {
                        auto* candidate = m_desk_rows->item(i);
                        if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
                            && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == *restored_folder_id) {
                            select_row(m_desk_rows, i);
                            break;
                        }
                    }
                } else if (!restored_tabs.is_empty()) {
                    for (int i = 0; i < m_desk_rows->count(); ++i) {
                        auto* candidate = m_desk_rows->item(i);
                        if (tab_from_item(candidate) == restored_tabs[0]) {
                            select_row(m_desk_rows, i);
                            break;
                        }
                    }
                }
                notify_desk_changed();

                if (closed.closed_whole_folder && closed.folder_title.has_value()) {
                    auto title = qstring_from_ak_string(*closed.folder_title);
                    show_toast(tr("Restored folder “%1”").arg(title.isEmpty() ? tr("Untitled folder") : title));
                } else if (restored_tabs.size() > 1) {
                    show_toast(tr("Restored %1 tabs").arg(static_cast<int>(restored_tabs.size())));
                } else {
                    show_toast(tr("Restored tab"));
                }
                return true;
            },
            [&](UndoRemovedShelfItem& removed) -> bool {
                auto& store = Application::bookmark_store();
                Optional<String> parent_id;
                if (removed.parent_folder_id.has_value()) {
                    if (auto parent = store.find_item_by_id(*removed.parent_folder_id); parent.has_value() && parent->is_folder())
                        parent_id = *removed.parent_folder_id;
                }
                auto restored_id = restore_shelf_item_recursive(store, removed.item, parent_id, removed.index);
                if (removed.session.mode != BlujayTabTree::FolderMode::Default && !restored_id.is_empty()) {
                    m_shelf_folder_sessions.set(restored_id, removed.session);
                    persist_shelf_state();
                }
                if (parent_id.has_value())
                    m_collapsed_shelf_folders.remove(*parent_id);
                set_active_pane(Pane::Shelf, false);
                rebuild_rows();
                if (!restored_id.is_empty()) {
                    auto id_qstr = qstring_from_ak_string(restored_id);
                    for (int i = 0; i < m_shelf_rows->count(); ++i) {
                        if (m_shelf_rows->item(i)->data(ROW_SHELF_ID_ROLE).toString() == id_qstr) {
                            select_row(m_shelf_rows, i);
                            break;
                        }
                    }
                }
                QString label;
                if (removed.item.is_folder())
                    label = removed.item.folder().title.has_value() ? qstring_from_ak_string(*removed.item.folder().title) : tr("Folder");
                else
                    label = removed.item.bookmark().title.has_value() ? qstring_from_ak_string(*removed.item.bookmark().title) : qstring_from_ak_string(removed.item.bookmark().url.serialize());
                show_toast(tr("Restored “%1” to Shelf").arg(label));
                return true;
            },
            [&](UndoRenamedDeskTab& renamed) -> bool {
                if (!renamed.tab || !is_live_desk_tab(renamed.tab))
                    return false;
                m_tab_tree.set_custom_title(renamed.tab, renamed.previous_title);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                notify_desk_changed();
                show_toast(tr("Undid tab rename"));
                return true;
            },
            [&](UndoRenamedDeskFolder& renamed) -> bool {
                if (!m_tab_tree.has_folder(renamed.folder_id))
                    return false;
                m_tab_tree.rename_folder(renamed.folder_id, renamed.previous_title);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
                update_pane_headers();
                show_toast(tr("Undid folder rename"));
                return true;
            },
            [&](UndoRenamedShelfItem& renamed) -> bool {
                auto& store = Application::bookmark_store();
                auto item = store.find_item_by_id(renamed.id);
                if (!item.has_value())
                    return false;
                if (renamed.is_folder && item->is_folder())
                    store.edit_folder(renamed.id, renamed.previous_title);
                else if (!renamed.is_folder && item->is_bookmark())
                    store.edit_bookmark(renamed.id, renamed.url, renamed.previous_title);
                else
                    return false;
                rebuild_rows_keeping_current_item();
                show_toast(tr("Undid Shelf rename"));
                return true;
            });

        if (handled) {
            update_hint();
            return;
        }
    }

    if (m_window.session().has_closed_units()) {
        Application::the().reopen_recently_closed_tab(&m_window);
        rebuild_rows();
        update_hint();
        show_toast(tr("Reopened closed tab"));
        return;
    }

    update_hint();
    show_toast(tr("Nothing to undo"));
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
        m_backdrop.sync_theme(m_colors.is_dark);
#endif
        update();
    }

    auto desk_row = m_desk_rows->currentRow();
    auto shelf_row = m_shelf_rows->currentRow();
    rebuild_rows();
    select_row(m_desk_rows, qMin(desk_row, m_desk_rows->count() - 1));
    if (!m_desk_rows->currentItem() && m_active_pane == Pane::Desk)
        move_selection(-1);
    select_row(m_shelf_rows, qMin(shelf_row, m_shelf_rows->count() - 1));
    reclaim_focus();
}

void BlujayOverlay::reclaim_focus()
{
    if (m_inline_edit_kind != InlineEditKind::None) {
        (m_inline_edit_is_in_place ? m_in_place_edit : m_inline_edit)->setFocus(Qt::OtherFocusReason);
    } else if (m_is_editing) {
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
        if (m_inline_edit_kind != InlineEditKind::None)
            cancel_inline_edit();
        else if (m_is_editing)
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
    case Qt::Key_Backtab:
        if (m_mode == Mode::Switcher) {
            bool backward = event.key() == Qt::Key_Backtab || (modifiers & Qt::ShiftModifier);
            move_selection(backward ? -1 : 1);
        } else {
            switch_pane();
        }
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
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
        cancel_ctrl_tap();
        return;
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        auto const& key_event = static_cast<QKeyEvent const&>(event);
        if (!is_left_control(key_event)) {
            cancel_ctrl_tap();
            return;
        }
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

bool BlujayOverlay::is_dead_space_for_right_click(QPoint const& overlay_pos) const
{
    // Resolve the actual deepest child under the pointer rather than trusting the event receiver, because
    // controls like QLineEdit and QToolButton ignore right-click MouseButtonPress and let Qt propagate it to
    // their background container before delivering ContextMenu to the original control.
    QWidget const* target = childAt(overlay_pos);
    if (!target)
        target = this;

    for (QWidget const* current = target; current && current != this; current = current->parentWidget()) {
        if (qobject_cast<QLineEdit const*>(current)
            || qobject_cast<QAbstractButton const*>(current)
            || qobject_cast<QScrollBar const*>(current)
            || current == m_desk_header
            || current == m_shelf_header) {
            return false;
        }
        if (current == m_desk_rows || current == m_shelf_rows) {
            auto const* list = static_cast<BlujayOverlayList const*>(current);
            auto viewport_pos = list->viewport()->mapFrom(this, overlay_pos);
            auto* item = list->itemAt(viewport_pos);
            return !item || !(item->flags() & Qt::ItemIsSelectable);
        }
    }
    return true;
}

bool BlujayOverlay::eventFilter(QObject* object, QEvent* event)
{
    auto type = event->type();

    if (object == &m_window) {
        if (type == QEvent::Resize) {
            if (isVisible()) {
                if (m_inline_edit_is_in_place)
                    cancel_inline_edit();
                setGeometry(m_window.rect());
                m_backdrop.on_resize(m_colors.is_dark);
            }
            return false;
        }
        if (type == QEvent::WindowActivate) {
#if !defined(AK_OS_MACOS)
            cancel_ctrl_tap();
#endif
            if (isVisible()) {
                reclaim_focus();
                QTimer::singleShot(0, this, [this] {
                    if (isVisible() && m_window.isActiveWindow())
                        reclaim_focus();
                });
            }
            return false;
        }
        if (type == QEvent::WindowDeactivate) {
#if !defined(AK_OS_MACOS)
            cancel_ctrl_tap();
#endif
            if (isVisible() && m_mode == Mode::Switcher)
                close();
            return false;
        }
        // Let key, pointer, and focus events on m_window fall through so the overlay still intercepts them
        // even if Qt/Wayland leaves focus on the top-level window after switching back to Blujay.
    }

    // Handle Enter/Escape/FocusOut inside the inline folder bar or in-place rename editor cleanly.
    if ((object == m_inline_edit || object == m_in_place_edit) && isVisible() && m_inline_edit_kind != InlineEditKind::None) {
        if (type == QEvent::KeyPress || type == QEvent::ShortcutOverride) {
            auto const& key_event = static_cast<QKeyEvent const&>(*event);
            if (key_event.key() == Qt::Key_Return || key_event.key() == Qt::Key_Enter) {
                if (type == QEvent::KeyPress)
                    commit_inline_edit();
                event->accept();
                return true;
            }
            if (key_event.key() == Qt::Key_Escape) {
                if (type == QEvent::KeyPress)
                    cancel_inline_edit();
                event->accept();
                return true;
            }
            if (object == m_inline_edit
                && (m_inline_edit_kind == InlineEditKind::NewDeskFolder || m_inline_edit_kind == InlineEditKind::NewShelfFolder)
                && (key_event.key() == Qt::Key_Tab || key_event.key() == Qt::Key_Backtab)) {
                if (type == QEvent::KeyPress) {
                    bool backward = key_event.key() == Qt::Key_Backtab || (key_event.modifiers() & Qt::ShiftModifier);
                    cycle_inline_edit_mode(backward ? -1 : 1);
                }
                event->accept();
                return true;
            }
            return false;
        }
        if (type == QEvent::FocusOut && object == m_in_place_edit) {
            QTimer::singleShot(0, this, [this] {
                if (m_inline_edit_kind != InlineEditKind::None && m_inline_edit_is_in_place && !m_in_place_edit->hasFocus())
                    commit_inline_edit();
            });
            return false;
        }
    }

    if (type == QEvent::FocusIn && isVisible()) {
        if (object == m_location) {
            did_focus_location();
            return false;
        }
        if (object == m_inline_edit || object == m_in_place_edit)
            return false;
        if (auto* widget = as_if<QWidget>(object); widget && widget->window() == &m_window && widget != this && !isAncestorOf(widget)) {
            QTimer::singleShot(0, this, [this] {
                if (isVisible())
                    reclaim_focus();
            });
        }
        return false;
    }

    auto is_key_event = type == QEvent::KeyPress || type == QEvent::KeyRelease || type == QEvent::ShortcutOverride;
    auto is_mouse_press = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick;
#if defined(AK_OS_MACOS)
    if (!is_key_event && !is_mouse_press)
        return false;
#else
    auto is_pointer_event = is_mouse_press || type == QEvent::Wheel;
    if (!is_key_event && !is_pointer_event)
        return false;
#endif

    auto* widget = as_if<QWidget>(object);
    if (!widget || widget->window() != &m_window)
        return false;

#if !defined(AK_OS_MACOS)
    track_ctrl_tap(*event);
#endif
    if (is_mouse_press && isVisible() && (widget == this || isAncestorOf(widget))) {
        auto& mouse_event = static_cast<QMouseEvent&>(*event);
        auto overlay_pos = widget->mapTo(this, mouse_event.position().toPoint());
        if (mouse_event.button() == Qt::RightButton && is_dead_space_for_right_click(overlay_pos)) {
            close();
            event->accept();
            return true;
        }
    }
    if (!is_key_event)
        return false;

    auto& key_event = static_cast<QKeyEvent&>(*event);
    auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);

    if (type == QEvent::KeyRelease) {
#if !defined(AK_OS_MACOS)
        if (key_event.key() == Qt::Key_Control)
            return commit_switcher();
#endif
        return false;
    }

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
        NewPrivateFolder,
    };
    auto action = Action::None;
    if (is_toggle_key(key_event))
        action = Action::Toggle;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_L)
        action = Action::OpenCurrent;
    else if (modifiers == Qt::ControlModifier && key_event.key() == Qt::Key_T)
        action = Action::OpenNew;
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
    else if (modifiers == (Qt::ControlModifier | Qt::ShiftModifier) && key_event.key() == Qt::Key_N)
        action = Action::NewPrivateFolder;

    auto is_inline_editing = m_inline_edit_kind != InlineEditKind::None;
    auto is_overlay_target = widget == this || isAncestorOf(widget);
    auto is_command_key = isVisible() && !m_is_editing && !is_inline_editing && m_mode != Mode::Switcher;
    auto command = is_command_key ? blujay_binding_for(key_event) : Optional<BlujayBinding const&> {};

    if (type == QEvent::ShortcutOverride) {
        if (action != Action::None || command.has_value() || (isVisible() && !is_inline_editing && is_overlay_key(key_event))) {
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
    case Action::NewPrivateFolder:
        if (!key_event.isAutoRepeat())
            create_new_private_folder();
        return true;
    case Action::None:
        break;
    }

    if (!isVisible())
        return false;

    if (!is_overlay_target) {
        // An unaccepted key event from a focused overlay child (e.g. a bare Shift press in a QLineEdit) bubbles up
        // to m_window. Do not reclaim focus or re-send it back into the overlay, or it will recurse infinitely.
        auto* focused = QApplication::focusWidget();
        auto focus_in_overlay = focused && (focused == this || isAncestorOf(focused));
        if (m_forwarding_key_event || focus_in_overlay)
            return false;
        reclaim_focus();
    }

    if (is_inline_editing) {
        if (!is_overlay_target) {
            auto* editor = m_inline_edit_is_in_place ? m_in_place_edit : m_inline_edit;
            if (editor && editor->hasFocus()) {
                TemporaryChange forwarding { m_forwarding_key_event, true };
                QApplication::sendEvent(editor, &key_event);
            }
            return true;
        }
        return false;
    }

    if (is_command_key) {
        if (command.has_value()) {
            run_command(*command, modifiers & Qt::ControlModifier);
            return true;
        }
        return !(modifiers & Qt::ControlModifier);
    }
    if (handle_overlay_key(key_event))
        return true;
    // While editing the address bar, if focus had slipped outside the overlay on window re-activation,
    // forward printable typing into m_location after reclaiming focus so the first key isn't lost.
    if (!is_overlay_target && m_is_editing && m_location->hasFocus()) {
        TemporaryChange forwarding { m_forwarding_key_event, true };
        QApplication::sendEvent(m_location, &key_event);
        return true;
    }
    return !is_overlay_target;
}

}
