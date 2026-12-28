/*
 * Blujay: custom widgets, row delegate, and drag-and-drop list for the overlay.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/String.h>
#include <AK/Types.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/BlujayTabTree.h>
#include <UI/Qt/BlujayTheme.h>
#include <UI/Qt/NativeTextEditingLineEdit.h>

#include <QColor>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QListWidget>
#include <QPainterPath>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStyledItemDelegate>
#include <QWidget>

class QContextMenuEvent;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QFont;
class QKeyEvent;
class QListWidgetItem;
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QResizeEvent;
class QVariantAnimation;
class QWheelEvent;

namespace Ladybird {

enum class BlujayOverlayPane : u8 {
    Desk,
    Shelf,
};

enum class BlujayOverlayRowKind : u8 {
    Go = 0,
    OpenTab = 1,
    Bookmark = 2,
    History = 3,
    ShelfFolder = 4,
    DeskFolder = 5,
    SearchSuggestion = 6,
};

enum class BlujayOverlayDropPlacement : u8 {
    Above,
    Onto,
    Below,
};

inline constexpr int ROW_KIND_ROLE = Qt::UserRole;
inline constexpr int ROW_URL_ROLE = Qt::UserRole + 1;
inline constexpr int ROW_TAB_PTR_ROLE = Qt::UserRole + 2;
inline constexpr int ROW_DEPTH_ROLE = Qt::UserRole + 3;
inline constexpr int ROW_IS_HEADER_ROLE = Qt::UserRole + 4;
inline constexpr int ROW_HEADER_COUNT_ROLE = Qt::UserRole + 5;
inline constexpr int ROW_TITLE_ROLE = Qt::UserRole + 6;
inline constexpr int ROW_PARENT_PREFIX_ROLE = Qt::UserRole + 7;
inline constexpr int ROW_NUMBER_ROLE = Qt::UserRole + 8;
inline constexpr int ROW_IS_CURRENT_ROLE = Qt::UserRole + 9;
inline constexpr int ROW_AUDIO_ROLE = Qt::UserRole + 10;
inline constexpr int ROW_IS_EMPTY_STATE_ROLE = Qt::UserRole + 11;
inline constexpr int ROW_MIC_ACTIVE_ROLE = Qt::UserRole + 14;
inline constexpr int ROW_SHARING_DISPLAY_ROLE = Qt::UserRole + 28;
inline constexpr int ROW_DESCENDANT_COUNT_ROLE = Qt::UserRole + 15;
inline constexpr int ROW_IS_COLLAPSED_ROLE = Qt::UserRole + 16;
inline constexpr int ROW_SHELF_ID_ROLE = Qt::UserRole + 17;
inline constexpr int ROW_SHELF_PARENT_ID_ROLE = Qt::UserRole + 18;
inline constexpr int ROW_SHELF_SIBLING_INDEX_ROLE = Qt::UserRole + 19;
inline constexpr int ROW_IS_LIVE_ON_DESK_ROLE = Qt::UserRole + 20;
inline constexpr int ROW_DESK_FOLDER_ID_ROLE = Qt::UserRole + 21;
inline constexpr int ROW_IS_VERBATIM_SEARCH_ROLE = Qt::UserRole + 22;
inline constexpr int ROW_SESSION_MODE_ROLE = Qt::UserRole + 23;
inline constexpr int ROW_IN_OTHER_WINDOW_ROLE = Qt::UserRole + 24;
inline constexpr int ROW_IS_ACTIVE_NUMBER_FOLDER_ROLE = Qt::UserRole + 25;
inline constexpr int ROW_NUMBER_IS_SCOPED_ROLE = Qt::UserRole + 26;
// The favicons (QList<QIcon>) of what a collapsed folder or parent tab holds. A null icon stands for a page without one.
inline constexpr int ROW_CONTENT_ICONS_ROLE = Qt::UserRole + 27;

inline constexpr int AUDIO_STATE_NONE = 0;
inline constexpr int AUDIO_STATE_PLAYING = 1;
inline constexpr int AUDIO_STATE_MUTED = 2;

inline constexpr int TREE_INDENT_PX = 40;
inline constexpr int MAX_VISUAL_TREE_DEPTH = 4;
inline constexpr int LEFT_NUMBER_GUTTER_PX = 32;
inline constexpr int DESK_LEFT_GUTTER_PX = 4;
inline constexpr int CHEVRON_HIT_WIDTH_PX = 22;
inline constexpr int MAX_CONTENT_ICONS = 5;

inline QColor blujay_with_alpha(QColor color, qreal alpha)
{
    color.setAlphaF(alpha);
    return color;
}

// Whether a favicon would all but vanish against the background, such as a black logo on a dark theme.
bool blujay_icon_needs_contrast(QImage const& icon, QColor const& background);

// Measures and draws short UI labels/keycaps while replacing Unicode arrows and icon glyphs with crisp vector paths.
qreal blujay_measure_vector_symbol_text(QString const& text, QFont const& font, QFontMetrics const& metrics);
void blujay_draw_vector_symbol_text(QPainter& painter, QRectF const& rect, Qt::Alignment alignment, QString const& text, QFont const& font, QFontMetrics const& metrics, QColor const& color);

struct KeycapHint {
    QString key;
    QString label;
};

// URL bar line edit that lets Blujay intercept pasted Markdown or multi-URL text to import tabs onto the Desk.
class BlujayLocationEdit final : public NativeTextEditingLineEdit {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayLocationEdit(QWidget* parent = nullptr);

    Function<bool(QString const&)> on_paste;
    Function<bool(int)> on_move_selection;

    virtual void apply_text_editing_command(Web::TextEditingCommand const&) override;

protected:
    virtual void keyPressEvent(QKeyEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
};

// Draws miniature rounded keyboard keycap chips beside short action labels in the overlay footer.
class KeycapHintBar final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit KeycapHintBar(QWidget* parent = nullptr);

    void set_hints(Vector<KeycapHint>);
    void set_colors(BlujayOverlayColors const&);

protected:
    virtual void paintEvent(QPaintEvent*) override;

private:
    Vector<KeycapHint> m_hints;
    BlujayOverlayColors m_colors;
};

// First-run callout card near the upper-center of the overlay with a large, curved hand-drawn arrow pointing to the
// address bar: "[T] for new tab (or click here)".
class BlujayNewTabTip final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    struct Placement {
        QRect widget_rect;
        QRect card_rect;    // In widget-local coordinates.
        QPointF arrow_tip;  // In widget-local coordinates, just below the new tab button.
        QPainterPath arrow; // The inked outline of the arrow, in widget-local coordinates.
    };

    explicit BlujayNewTabTip(QWidget* parent = nullptr);

    Function<void()> on_clicked;

    void set_colors(BlujayOverlayColors const&);
    void set_key(QString);
    void position_below(QRect const& anchor_rect, QSize const& container_size);

    static Placement compute_placement(QRect const& anchor_rect, QSize const& container_size, QSize const& card_size);
    QSize card_size_hint() const;

    virtual QSize sizeHint() const override;

protected:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;

private:
    static constexpr int CORNER_RADIUS = 12;
    static constexpr int CARD_HEIGHT = 44;
    static constexpr int HORIZONTAL_PADDING = 16;
    static constexpr int KEYCAP_HEIGHT = 24;
    static constexpr int KEYCAP_GAP = 9;
    static constexpr int PAINT_MARGIN = 26;

    QString m_key { QStringLiteral("T") };
    QString m_text;
    QRect m_card_rect;
    QPainterPath m_arrow;
    BlujayOverlayColors m_colors;
};

// Column header for Desk and Shelf panes: tracked title (or interactive Desk folder breadcrumb),
// right-aligned ghost action (+ Folder), and a unified full-width baseline with an active accent bar.
class PaneHeaderWidget final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit PaneHeaderWidget(QString title, int left_inset, QWidget* parent = nullptr);

    struct ScopeCrumb {
        BlujayTabTree::DeskFolderId folder_id { 0 };
        QString title;
    };

    Function<void()> on_clicked;
    Function<void()> on_back_clicked;
    Function<void(BlujayTabTree::DeskFolderId)> on_ancestor_clicked;
    Function<void()> on_scope_clicked;
    Function<void()> on_action_clicked;
    Function<void()> on_collapse_clicked;
    Function<void(QPoint)> on_context_menu;

    void set_active(bool active);
    void set_scope_path(Vector<ScopeCrumb> path);
    void set_scope_mode(BlujayTabTree::FolderMode mode);
    void set_editing_scope(bool editing);
    void set_action(QString const& label, QString const& tooltip);
    void set_collapse_toggle(bool enabled, bool is_collapsed);
    void set_compact_progress(qreal progress);
    void set_colors(BlujayOverlayColors const&);
    QRect scope_edit_rect() const;

    QPixmap capture_title_snapshot() const;
    void animate_title_transition(int direction, QPixmap outgoing);
    void stop_animations();

protected:
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void leaveEvent(QEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual void paintEvent(QPaintEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;

private:
    enum class HitRegion : u8 {
        None,
        Header,
        Back,
        Ancestor,
        Scope,
        Action,
        Collapse,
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
        QRect collapse_rect;
    };

    QFont make_title_font() const;
    QFont make_ancestor_font() const;
    QFont make_scope_font() const;
    QFont make_action_font() const;
    QFont make_pill_font() const;
    Layout compute_layout() const;
    void paint_title_and_crumbs(QPainter&, Layout const&, qreal& out_accent_left, qreal& out_accent_right) const;
    HitRegion hit_test(QPoint const& pos, int& out_ancestor_index) const;
    void update_tooltip_for(HitRegion, int ancestor_index);

    QString m_title;
    Vector<ScopeCrumb> m_scope_path;
    QString m_action_label;
    QString m_action_tooltip;
    int m_left_inset { 0 };
    bool m_active { false };
    bool m_editing_scope { false };
    bool m_has_collapse_toggle { false };
    bool m_is_collapsed { false };
    qreal m_compact_progress { 0.0 };
    BlujayTabTree::FolderMode m_scope_mode { BlujayTabTree::FolderMode::Default };
    HitRegion m_hovered_region { HitRegion::None };
    int m_hovered_ancestor_index { -1 };
    BlujayOverlayColors m_colors;

    QVariantAnimation* m_title_animation { nullptr };
    QPixmap m_outgoing_title;
    int m_title_anim_direction { 0 };
    qreal m_title_anim_progress { 1.0 };
};

// Custom-paints section headers, nested tree connectors, collapsible chevrons, live badges,
// favicon badges, title typography, and Shelf 1-9 shortcut keycaps.
class OverlayRowDelegate final : public QStyledItemDelegate {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit OverlayRowDelegate(int left_gutter, QObject* parent = nullptr);

    enum class EditingMode : u8 {
        None,
        Rename,
        Address,
    };

    void set_colors(BlujayOverlayColors const& colors)
    {
        m_colors = colors;
        m_icon_contrast_cache.clear();
    }
    void set_active_pane(bool active) { m_is_active_pane = active; }
    void set_filtering(bool filtering) { m_is_filtering = filtering; }
    void set_editing_row(int row, EditingMode mode = EditingMode::Rename)
    {
        m_editing_row = row;
        m_editing_mode = row >= 0 ? mode : EditingMode::None;
    }
    EditingMode editing_mode() const { return m_editing_mode; }
    void set_show_hover_close(bool show) { m_show_hover_close = show; }
    void set_compact_mode(bool compact) { m_is_compact = compact; }
    bool is_compact_mode() const { return m_is_compact; }
    void set_compact_progress(qreal progress) { m_compact_progress = clamp(progress, 0.0, 1.0); }
    qreal compact_progress() const { return m_compact_progress; }
    void set_animated_chevron(int row, qreal openness)
    {
        m_animated_chevron_row = row;
        m_animated_chevron_openness = clamp(openness, 0.0, 1.0);
    }
    void clear_animated_chevron() { m_animated_chevron_row = -1; }
    void set_hovered_pos(QPoint pos) { m_hovered_pos = pos; }
    int left_gutter() const { return m_left_gutter; }

    static int compact_shelf_width_for_depth(int max_depth);

    bool row_has_hover_close(QModelIndex const& index) const;
    QRect close_button_rect_for(QRect const& item_rect) const;
    bool row_has_stop_sharing(QModelIndex const& index) const;
    QRect stop_sharing_button_rect_for(QRect const& item_rect, QModelIndex const& index) const;
    static bool row_has_chevron(QModelIndex const& index);
    QRect chevron_rect_for(QRect const& item_rect, int depth) const;
    QRect title_rect_for(QRect const& item_rect, QModelIndex const& index) const;
    QRect address_edit_rect_for(QRect const& item_rect, QModelIndex const& index) const;

    virtual QSize sizeHint(QStyleOptionViewItem const&, QModelIndex const& index) const override;
    virtual void paint(QPainter*, QStyleOptionViewItem const&, QModelIndex const&) const override;

private:
    void paint_header(QPainter&, QStyleOptionViewItem const&, QModelIndex const&) const;
    void paint_empty_state(QPainter&, QStyleOptionViewItem const&, QModelIndex const&) const;
    void paint_item(QPainter&, QStyleOptionViewItem const&, QModelIndex const&) const;
    // Draws a favicon on its rounded badge, which turns light (or dark, on a light theme) under one that needs contrast.
    void draw_favicon_badge(QPainter&, QRectF const& badge_rect, qreal radius, QIcon const&, QColor badge_color, bool on_selection) const;
    bool icon_needs_contrast(QIcon const&) const;

    int m_left_gutter { 0 };
    int m_editing_row { -1 };
    EditingMode m_editing_mode { EditingMode::None };
    bool m_is_active_pane { true };
    bool m_is_filtering { false };
    bool m_is_compact { false };
    qreal m_compact_progress { 0.0 };
    int m_animated_chevron_row { -1 };
    qreal m_animated_chevron_openness { 0.0 };
    bool m_show_hover_close { false };
    QPoint m_hovered_pos { -1, -1 };
    BlujayOverlayColors m_colors;
    mutable QHash<qint64, bool> m_icon_contrast_cache;
};

// Custom QListWidget supporting crisp drag-and-drop across Desk & Shelf with themed insertion lines and folder drop rings.
class BlujayOverlayList final : public QListWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    using DropZone = BlujayOverlayDropPlacement;

    struct SubtreeCollapseSnapshot {
        QPixmap children_pixmap;
        int span { 0 };
        bool valid { false };
    };

    struct RowRemovalSnapshot {
        QPixmap rows_pixmap;
        int first_row { -1 };
        int anchor_y { 0 };
        int span { 0 };
        bool valid { false };
    };

    explicit BlujayOverlayList(BlujayOverlayPane pane, QWidget* parent = nullptr);

    void set_colors(BlujayOverlayColors const&);
    void set_drag_drop_enabled(bool enabled);
    void clear_middle_press();

    int last_descendant_row(int parent_row) const;
    SubtreeCollapseSnapshot capture_subtree_for_collapse(int parent_row) const;
    RowRemovalSnapshot capture_rows_for_removal(int first_row, int last_row) const;
    QPixmap capture_viewport_snapshot() const;
    void animate_expand(int parent_row);
    void animate_collapse(int parent_row, SubtreeCollapseSnapshot);
    void animate_rows_removed(RowRemovalSnapshot);
    void animate_rows_inserted(int first_row, int last_row, bool with_highlight_pulse = false);
    void animate_horizontal_transition(int direction, QPixmap outgoing);
    void stop_animations();
    bool is_animating() const;
    bool is_pulsing() const;

    Function<void(QListWidgetItem&, QPoint)> on_item_clicked;
    Function<void(QListWidgetItem&)> on_item_middle_clicked;
    Function<void(QListWidgetItem&, QPoint)> on_item_context_menu;
    Function<void(QPoint)> on_hover_moved;
    Function<void()> on_empty_clicked;
    Function<void(quintptr dragged_tab_ptr, QListWidgetItem* target, DropZone)> on_desk_drop;
    Function<void(BlujayTabTree::DeskFolderId dragged_folder_id, QListWidgetItem* target, DropZone)> on_desk_folder_drop;
    Function<void(String const& dragged_shelf_id, QListWidgetItem* target, DropZone)> on_shelf_drop;

protected:
    virtual void mousePressEvent(QMouseEvent*) override;
    virtual void mouseReleaseEvent(QMouseEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void leaveEvent(QEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual void startDrag(Qt::DropActions) override;
    virtual void dragEnterEvent(QDragEnterEvent*) override;
    virtual void dragMoveEvent(QDragMoveEvent*) override;
    virtual void dragLeaveEvent(QDragLeaveEvent*) override;
    virtual void dropEvent(QDropEvent*) override;
    virtual void paintEvent(QPaintEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
    virtual void wheelEvent(QWheelEvent*) override;

private:
    enum class AnimationKind : u8 {
        None,
        Expand,
        Collapse,
        RemoveRows,
        InsertRows,
        HorizontalSlide,
    };

    void paint_item_row(QPainter&, int row, QPoint offset = {}, bool allow_hover = false) const;
    void paint_highlight_pulse(QPainter&, QRect const& clip_rect, QPoint offset = {}) const;
    void start_list_animation(AnimationKind, int duration_ms);
    void start_highlight_pulse(int first_row, int last_row);
    void stop_highlight_pulse();
    void update_delegate_chevron_for_animation();
    bool can_accept_mime(QMimeData const*) const;
    void update_drop_target(QPoint pos, QMimeData const*);
    void clear_drop_indicator();

    BlujayOverlayPane m_pane;
    BlujayOverlayColors m_colors;
    bool m_drag_drop_enabled { true };
    bool m_did_drag { false };
    QPoint m_left_press_pos;
    int m_middle_pressed_row { -1 };
    bool m_has_drop_target { false };
    int m_drop_row { -1 };
    DropZone m_drop_zone { DropZone::Below };

    QVariantAnimation* m_animation { nullptr };
    AnimationKind m_animation_kind { AnimationKind::None };
    qreal m_animation_progress { 1.0 };
    int m_anim_parent_row { -1 };
    int m_anim_last_child_row { -1 };
    int m_anim_anchor_y { 0 };
    int m_anim_span { 0 };
    int m_anim_full_span { 0 };
    int m_anim_direction { 0 };
    QPixmap m_anim_pixmap;

    QVariantAnimation* m_pulse_animation { nullptr };
    int m_pulse_first_row { -1 };
    int m_pulse_last_row { -1 };
    qreal m_pulse_progress { 1.0 };
};

}
