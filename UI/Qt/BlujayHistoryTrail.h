/*
 * Blujay: floating history trail HUD shown while holding the navigation modifier after stepping back or forward.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibWebCommon/UIEvents/KeyCode.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BlujayTheme.h>

#include <QHash>
#include <QIcon>
#include <QImage>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTimer>
#include <Qt>

class QMenu;
class QWidget;

namespace URL {
class URL;
}

namespace Ladybird {

class BrowserWindow;
class Tab;

enum class BlujayHistoryTrailNodeKind : u8 {
    CurrentTab,
    CloseTabGate,
    SourceTab,
};

struct BlujayHistoryTrailNode {
    BlujayHistoryTrailNodeKind kind { BlujayHistoryTrailNodeKind::CurrentTab };
    Optional<i32> step;
    QString title;
    QString url;
    QString host;
    QIcon favicon;
};

struct BlujayHistoryTrailState {
    Vector<BlujayHistoryTrailNode> nodes;
    size_t current_index { 0 };
    size_t current_tab_start_index { 0 };
    int last_direction { 0 };
    bool hit_boundary { false };
};

enum class BlujayHistoryTrailTraversalAction : u8 {
    UpdateTrail,
    CloseToSource,
};

struct BlujayHistoryTrailTraversalOutcome {
    BlujayHistoryTrailTraversalAction action { BlujayHistoryTrailTraversalAction::UpdateTrail };
    Optional<i32> source_step;
};

struct BlujayHistoryTrailWindow {
    size_t start_index { 0 };
    size_t end_index { 0 };
    size_t hidden_left { 0 };
    size_t hidden_right { 0 };
};

struct BlujayNavPillGeometry {
    QRect widget_rect;
    QRect card_rect;
    QRect back_button_rect;
    QRect forward_button_rect;
};

struct BlujayNavPillButtonState {
    bool can_go_back { false };
    bool can_go_forward { false };
    bool back_is_close_gate { false };
    QString close_gate_target;
};

// Shows a transient visual map of the current tab's back/forward trail while the user holds Ctrl (or Alt / Cmd)
// after stepping through history with the keyboard, and optionally keeps a compact floating Back/Forward pill
// anchored over the overlay's button coordinates during mouse-initiated navigation.
class BlujayHistoryTrail final
    : public QObject
    , private WebView::SettingsObserver {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayHistoryTrail(BrowserWindow&);
    virtual ~BlujayHistoryTrail() override;

    bool is_visible() const { return m_visible || is_nav_pill_visible(); }
    bool is_nav_pill_visible() const;
    bool is_preview_visible() const;
    bool has_fork_source(Tab const&) const;
    QImage cached_snapshot_for_tab(Tab const&) const;
    void hide();

    void begin_button_traversal(Tab&, i32 delta, QRect const& back_button_rect, QRect const& forward_button_rect);
    void on_keyboard_history_traversal(Tab&, i32 delta, Web::UIEvents::KeyModifier modifiers, size_t target_index, URL::URL const& target_url, i32 committed_step, bool hit_boundary);
    void note_tab_load_started(Tab&);
    void note_tab_navigation_committed(Tab&);
    void note_tab_first_content_shown(Tab&);
    void note_tab_url(Tab&, URL::URL const&);
    void note_tab_title(Tab const&, QString const& title);
    void note_tab_favicon(Tab const&, QIcon const& favicon);
    void note_tab_load_finished(Tab&);
    void did_open_child_tab(Tab& child, Tab& source);
    void did_switch_tab(Tab*);
    void did_close_tab(Tab const&);
    void did_replace_tab(Tab const& old_tab, Tab& new_tab);

    // Pure layout, state-machine & rendering helpers (also covered by unit tests).
    static size_t max_visible_nodes_for_width(int available_width);
    static BlujayHistoryTrailWindow compute_trail_window(size_t total_nodes, size_t current_index, size_t max_visible_nodes);
    static BlujayNavPillGeometry compute_nav_pill_geometry(QRect const& back_button_rect, QRect const& forward_button_rect, QSize const& window_size, bool include_shadow_margin = true);
    static BlujayNavPillButtonState nav_pill_button_state(BlujayHistoryTrailState const&);
    static Optional<int> transient_hide_timeout_ms(bool nav_pill_active, bool nav_pill_hovered, bool is_close_gate);
    static QRect compute_preview_source_rect(QSize const& image_size, QSize const& target_size);
    static bool preview_matches_url(QString const& actual_url, QString const& target_url);
    static bool should_clear_awaiting_preview_on_frame(bool navigation_committed, bool load_finished, bool is_backup_frame, Optional<u64> origin_page_id, u64 presented_page_id);
    static int nav_pill_commit_delay_ms(BlujayHistoryTrailState const&, bool nav_pill_hovered);
    static QString monogram_for_node(BlujayHistoryTrailNode const&);
    static bool apply_metadata_update_to_state(BlujayHistoryTrailState&, QString const& url, Optional<QString> const& title, Optional<QIcon> const& favicon);
    static void apply_initial_position_for_traversal(BlujayHistoryTrailState&, size_t target_index, int direction, bool hit_boundary);
    static BlujayHistoryTrailTraversalOutcome apply_traversal_while_visible(BlujayHistoryTrailState&, int direction, size_t target_index, bool hit_boundary, bool modifier_still_held);
    static bool step_state_by_delta(BlujayHistoryTrailState&, int delta);
    static QImage render_trail_image(BlujayHistoryTrailState const&, BlujayOverlayColors const&, int max_width, qreal device_pixel_ratio, bool include_shadow_margin = true);

protected:
    virtual bool eventFilter(QObject*, QEvent*) override;

private:
    class SurfaceWidget;
    class NavPillWidget;
    class PreviewWidget;

    enum class PreviewPhase : u8 {
        Hidden,
        Scrubbing,
        AwaitingPaint,
    };

    struct CachedPageMetadata {
        QString title;
        QIcon favicon;
    };

    struct CachedPageSnapshot {
        QImage blurred_image;
        u64 access_order { 0 };
        size_t bytes { 0 };
    };

    struct TabCache {
        QHash<QString, CachedPageMetadata> pages;
        QHash<QString, CachedPageSnapshot> snapshots;
        QString live_title_url;
        QString live_favicon_url;
        QString last_settled_url;
        bool awaiting_load_commit { false };
        // Counts the pages that the tab went to, so that a snapshot that arrives late is not taken for another page.
        u64 page_generation { 0 };
    };

    // The entry of a tab's own history that a traversal leads to.
    struct TraversalTarget {
        size_t index { 0 };
        Optional<URL::URL> url;
    };

    virtual void appearance_changed() override;

    void apply_theme();
    Tab* live_source_tab_for(Tab const&) const;
    void append_tab_history_nodes(BlujayHistoryTrailState&, Tab const&, BlujayHistoryTrailNodeKind, bool include_forward, Optional<i32> current_step, Optional<TraversalTarget const&> = {}) const;
    BlujayHistoryTrailState build_trail_state(Tab const&, TraversalTarget const&, Optional<i32> committed_step, int direction, bool hit_boundary) const;
    void step_while_visible(int delta);
    void commit_pending_navigation();
    void close_active_tab_to_source(Optional<i32> source_step);
    void start_transient_hide_timer();
    void present_current_state();
    void clear_surface();
    void show_nav_pill();
    void update_nav_pill_geometry();
    void sync_nav_pill_state();
    void trigger_nav_pill_step(int delta);
    void schedule_nav_pill_commit();
    void commit_nav_pill_pending_navigation();
    void show_nav_pill_history_menu(int direction, QWidget& anchor_button);
    void clear_nav_pill();
    bool is_nav_pill_widget(QWidget const*) const;
    void hide_trail_ui_only();

    enum class SnapshotCapturePolicy : u8 {
        Always,
        OnlyIfMissing,
    };

    void capture_snapshot_for_tab(Tab&, QString const& url_override = {}, SnapshotCapturePolicy = SnapshotCapturePolicy::Always);
    bool has_snapshot(Tab const&, QString const& url) const;
    void schedule_settle_snapshot(Tab&, QString const& expected_url, int delay_ms);
    void store_snapshot(Tab const&, QString const& url, QImage blurred_image);
    void evict_snapshots_if_needed();
    QImage lookup_snapshot(Tab const&, QString const& url) const;
    QImage preview_image_for_current_node() const;
    void show_preview_image(Tab&, QImage const&, PreviewPhase, QString const& target_url = {});
    void update_scrubbing_preview();
    void update_preview_geometry();
    void begin_awaiting_paint_preview(Tab&, QString const& target_url);
    void clear_preview();
    void raise_chrome_above_preview();

    BrowserWindow& m_window;
    BlujayOverlayColors m_colors;
    SurfaceWidget* m_surface { nullptr };
    NavPillWidget* m_nav_pill { nullptr };
    PreviewWidget* m_preview { nullptr };
    QPointer<QMenu> m_nav_pill_menu;
    QTimer m_transient_hide_timer;
    QTimer m_nav_pill_commit_timer;
    QTimer m_preview_timeout_timer;
    QTimer m_preview_same_doc_timer;
    QTimer m_preview_post_load_timer;
    QTimer m_settle_snapshot_timer;

    QPointer<Tab> m_active_tab;
    QPointer<Tab> m_current_window_tab;
    QPointer<Tab> m_settle_snapshot_tab;
    QString m_settle_snapshot_url;
    QPointer<Tab> m_preview_tab;
    QMetaObject::Connection m_preview_frame_connection;
    PreviewPhase m_preview_phase { PreviewPhase::Hidden };
    QString m_preview_target_url;
    Optional<u64> m_preview_origin_page_id;
    bool m_preview_navigation_committed { false };
    bool m_preview_load_finished { false };
    bool m_preview_saw_load_start { false };

    BlujayHistoryTrailState m_state;
    Optional<i32> m_last_dispatched_step;
    Optional<i32> m_pending_step;
    Optional<size_t> m_committed_node_index;
    Optional<size_t> m_nav_pill_pending_node_index;
    bool m_visible { false };
    bool m_presented_on_page { false };
    bool m_nav_pill_active { false };
    QRect m_nav_pill_back_rect;
    QRect m_nav_pill_forward_rect;

    Qt::KeyboardModifiers m_held_modifiers { Qt::NoModifier };
    Qt::KeyboardModifier m_active_modifier { Qt::NoModifier };

    u64 m_next_snapshot_access_order { 1 };
    size_t m_total_snapshot_bytes { 0 };
    QHash<Tab const*, TabCache> m_tab_metadata_cache;
    QHash<Tab const*, QPointer<Tab>> m_fork_source_tabs;
};

}
