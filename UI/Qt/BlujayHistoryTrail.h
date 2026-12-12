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
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <Qt>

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

// Shows a transient visual map of the current tab's back/forward trail while the user holds Ctrl (or Alt / Cmd)
// after stepping through history with the keyboard.
class BlujayHistoryTrail final
    : public QObject
    , private WebView::SettingsObserver {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayHistoryTrail(BrowserWindow&);
    virtual ~BlujayHistoryTrail() override;

    bool is_visible() const { return m_visible; }
    void hide();

    void on_keyboard_history_traversal(Tab&, i32 delta, Web::UIEvents::KeyModifier modifiers, size_t target_index, i32 committed_step, bool hit_boundary);
    void note_tab_url(Tab const&, URL::URL const&);
    void note_tab_title(Tab const&, QString const& title);
    void note_tab_favicon(Tab const&, QIcon const& favicon);
    void note_tab_load_finished(Tab const&);
    void did_open_child_tab(Tab& child, Tab& source);
    void did_switch_tab(Tab*);
    void did_close_tab(Tab const&);
    void did_replace_tab(Tab const& old_tab, Tab& new_tab);

    // Pure layout, state-machine & rendering helpers (also covered by unit tests).
    static size_t max_visible_nodes_for_width(int available_width);
    static BlujayHistoryTrailWindow compute_trail_window(size_t total_nodes, size_t current_index, size_t max_visible_nodes);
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

    struct CachedPageMetadata {
        QString title;
        QIcon favicon;
    };

    struct TabCache {
        QHash<QString, CachedPageMetadata> pages;
        QString live_title_url;
        QString live_favicon_url;
    };

    virtual void appearance_changed() override;

    void apply_theme();
    Tab* live_source_tab_for(Tab const&) const;
    void append_tab_history_nodes(BlujayHistoryTrailState&, Tab const&, BlujayHistoryTrailNodeKind, bool include_forward, Optional<i32> current_step) const;
    BlujayHistoryTrailState build_trail_state(Tab const&, size_t target_index, i32 committed_step, int direction, bool hit_boundary) const;
    void step_while_visible(int delta);
    void commit_pending_navigation();
    void close_active_tab_to_source(Optional<i32> source_step);
    void start_transient_hide_timer();
    void present_current_state();
    void clear_surface();

    BrowserWindow& m_window;
    BlujayOverlayColors m_colors;
    SurfaceWidget* m_surface { nullptr };
    QTimer m_transient_hide_timer;

    QPointer<Tab> m_active_tab;
    BlujayHistoryTrailState m_state;
    Optional<i32> m_last_dispatched_step;
    Optional<i32> m_pending_step;
    bool m_visible { false };
    bool m_presented_on_page { false };

    Qt::KeyboardModifiers m_held_modifiers { Qt::NoModifier };
    Qt::KeyboardModifier m_active_modifier { Qt::NoModifier };

    QHash<Tab const*, TabCache> m_tab_metadata_cache;
    QHash<Tab const*, QPointer<Tab>> m_fork_source_tabs;
};

}
