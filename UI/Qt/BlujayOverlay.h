/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Platform.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibURL/URL.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BlujayTabTree.h>
#include <UI/Qt/BlujayTheme.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif

#if !defined(AK_OS_MACOS)
#    include <QElapsedTimer>
#    include <QImage>
#endif
#include <QIcon>
#include <QPointer>
#include <QWidget>

class QKeyEvent;
class QLabel;
class QListWidget;
class QListWidgetItem;
#if defined(AK_OS_MACOS)
class QMouseEvent;
#endif
class QTimer;
class QToolButton;

namespace WebView {
struct AutocompleteSuggestion;
}

namespace Ladybird {

class BrowserWindow;
struct BlujayBinding;
class KeycapHintBar;
class NativeTextEditingLineEdit;
class OverlayRowDelegate;
class Tab;

// Covers the whole browser window while open. Hidden, it costs nothing: the page presents straight to the compositor.
class BlujayOverlay final
    : public QWidget
    , private WebView::SettingsObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayOverlay(BrowserWindow&);
    virtual ~BlujayOverlay() override;

    enum class Mode : u8 {
        // Enter acts on the current tab.
        CurrentTab,
        // Enter opens a new tab, as Ctrl+T does in other browsers.
        NewTab,
        // Ctrl+Tab: the open tabs, most recently used first. Releasing Ctrl switches to the selected one.
        Switcher,
        // /: the typing only finds open tabs, bookmarks and history, and Enter goes to the selected one. It is never an
        //    address.
        Search,
    };

    // Where the keys go once the overlay is up: to single-key commands, or to the address field.
    enum class Focus : u8 {
        Commands,
        Address,
    };

    void open(Mode = Mode::CurrentTab, Focus = Focus::Commands);
    // Opens the switcher, or moves through it while it is open. 1 is Ctrl+Tab, -1 is Ctrl+Shift+Tab.
    void cycle_recent_tabs(int direction);
    // Picks the selected tab if the switcher is currently open, and reports whether it was.
    bool commit_switcher();
    void close();
    void toggle();
    // Puts the keys in the overlay's address field, wherever Ladybird would put them in its own, hidden one.
    void edit_address();
    // Copies the address of the current page, and says so for a moment over the page.
    void copy_current_url();
    // Activates the 1-based tab at that position in the overlay's open-tab list (no-op if out of range).
    void activate_tab_number(int number);
    // Closes the tab currently selected in the overlay list.
    void close_selected_tab();
    // Closes the tab currently selected in the overlay list along with all of its child tabs.
    void close_selected_branch();
    // A link opened in a new tab behind the current one, as with a middle click or Ctrl+click.
    void did_open_background_tab(Tab&);
    void did_open_child_tab(Tab& child, Tab& parent);
    void did_duplicate_tab(Tab& duplicate, Tab& source);
    void did_reopen_tab(Tab&, URL::URL const&);
    void did_close_tab(Tab&);
    void did_detach_tab(Tab&);
    void did_replace_tab(Tab& old_tab, Tab& new_tab);
    void restore_tab_tree();
    BlujayTabTree const& tab_tree() const { return m_tab_tree; }
    bool is_open() const { return isVisible(); }

    // A key that toggles the overlay by itself. Blujay hears a modifier tap on its own (left Ctrl on Linux, Command on
    // macOS), and a key remapper such as keyd can still send F18 instead.
    static bool is_toggle_key(QKeyEvent const&);
    // Applies a clamped 3-pass separable box blur in place to an RGB32 backdrop image.
    static void blur_backdrop_image(QImage&, int radius);

protected:
    virtual bool eventFilter(QObject*, QEvent*) override;
    virtual void changeEvent(QEvent*) override;
#if defined(AK_OS_MACOS)
    virtual void mousePressEvent(QMouseEvent*) override;
#endif
    virtual void paintEvent(QPaintEvent*) override;

private:
    enum class RowKind : u8 {
        Go,
        OpenTab,
        Bookmark,
        History,
    };

    // A page from the browsing history that matches what is typed, as Ladybird's own address bar ranks them.
    struct HistoryRow {
        QString title;
        QString url;
        QIcon icon;
    };

    struct ClosedTabParent {
        URL::URL url;
        QPointer<Tab> parent;
    };

    void rebuild_rows();
    void note_tab_activated(Tab*);
    Vector<Tab*> tabs_by_recency();
    Vector<BlujayTabTree::Entry> ordered_open_tab_entries(bool include_tree);
    bool nested_tabs_enabled() const;
    Tab* parent_tab_of(Tab const*) const;
    QString parent_prefix_for(Tab const*) const;
    void schedule_persist_tab_tree();
    void persist_tab_tree();
    void schedule_tab_change_refresh();
    virtual void appearance_changed() override;
    virtual void tab_settings_changed() override;
    void apply_theme();
    void update_hint();
    void select_row(int row);
    void move_selection(int delta);
    void sync_location_to_selection();
    void activate_selected_row(bool in_new_tab);
    void handle_middle_click(QListWidgetItem&);
    void navigate_to(URL::URL const&, bool in_new_tab);
    void open_page(StringView url);
    void update_navigation_buttons();
    bool handle_overlay_key(QKeyEvent&);
    void run_command(BlujayBinding const&, bool ctrl);
    void start_editing(Mode, bool keep_address);
    void paste_into_address();
    void did_focus_location();
    void stop_editing();
    void copy_url(QString const&);
    void copy_selected_url();
    void close_tab(Tab*);
    Tab* selected_tab() const;
    QString selected_row_url() const;
    void go_to_tab_number(int number);
    void toggle_bookmark();
    void rebuild_rows_keeping_selection();
    // Rebuilds the list with the same row selected, wherever it moved to, such as when history arrives after the typing.
    void rebuild_rows_keeping_current_item();
    void query_history();
    void did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion>);
    // Rebuilds the list once the current turn of the event loop is done, however many tabs changed their titles.
    void schedule_rows_refresh();
    void show_toast(QString const&);
    void hide_toast();
    // Follows the window to whichever tab is current now, after a tab closed or another became current.
    void refresh_after_tab_change();
    // Takes the keys back from the page, or whatever else in the window took them while the overlay is up.
    void reclaim_focus();
    void attach_to_tab_under_overlay(Tab*);
    void detach_from_tab_under_overlay();
    QString address_of(Tab const*) const;
#if !defined(AK_OS_MACOS)
    void refresh_blurred_backdrop();
    void schedule_backdrop_refresh();
    // Watches for a tap of left Ctrl, pressed and let go with nothing else in between, which toggles the overlay.
    void track_ctrl_tap(QEvent const&);
    void cancel_ctrl_tap();
#endif

    BrowserWindow& m_window;
    BlujayOverlayColors m_colors;
    bool m_has_applied_theme { false };
    bool m_is_applying_theme { false };
    Mode m_mode { Mode::CurrentTab };
    // Whether keys type into the address field, rather than run single-key commands.
    bool m_is_editing { false };
    bool m_rows_refresh_is_pending { false };
    bool m_tab_change_refresh_is_pending { false };
    bool m_tab_tree_persist_is_pending { false };
    QPointer<Tab> m_tab_under_overlay;
    // The tab whose address is being edited, when editing started from a highlighted open tab.
    QPointer<Tab> m_edit_target_tab;
    // The address the overlay filled in for the selected row. Until the user changes it, it filters nothing.
    QString m_filled_address;
    int m_middle_pressed_row { -1 };
    // Most recently activated first. Tabs never activated, such as ones opened in the background, are not in it.
    Vector<QPointer<Tab>> m_recent_tabs;
    BlujayTabTree m_tab_tree;
    // Remembers the parent of recently closed child tabs so Shift+T can put them back under the same parent.
    Vector<ClosedTabParent> m_closed_tab_parents;

    QWidget* m_top_band { nullptr };
    QWidget* m_bottom_band { nullptr };
    QWidget* m_top_divider { nullptr };
    QWidget* m_bottom_divider { nullptr };
    QToolButton* m_back_button { nullptr };
    QToolButton* m_forward_button { nullptr };
    QToolButton* m_reload_button { nullptr };
    NativeTextEditingLineEdit* m_location { nullptr };
    QListWidget* m_rows { nullptr };
    OverlayRowDelegate* m_row_delegate { nullptr };
    KeycapHintBar* m_hint { nullptr };

    // The history matches for the typing, which come from Ladybird's autocomplete service a moment after each key.
    u64 m_history_client_id { 0 };
    u64 m_history_query_id { 0 };
    // The typing m_history matches. Until the matches for newer typing arrive, the ones shown are those that still match.
    QString m_history_query;
    QString m_pending_history_query;
    Vector<HistoryRow> m_history;

    // The toast shows as an image on the page's own surface where it can, which costs the page nothing, and as a
    // widget over the page otherwise.
    QPointer<Tab> m_toast_tab;
    bool m_toast_is_on_page { false };
    QLabel* m_toast_label { nullptr };
    QTimer* m_toast_timer { nullptr };

#if defined(AK_OS_MACOS)
    AppKitViewBackdropBlur m_appkit_backdrop_blur;
#else
    QImage m_blurred_backdrop;
    QTimer* m_backdrop_refresh_timer { nullptr };
    QElapsedTimer m_last_backdrop_refresh;
    bool m_backdrop_frame_dirty { false };
    QMetaObject::Connection m_backdrop_frame_connection;

    // When left Ctrl went down, by the event's own clock, while it may still be a tap.
    Optional<u64> m_ctrl_tap_press_time;
    // Toggles the overlay a moment after a tap, unless another key comes first.
    QTimer* m_ctrl_tap_timer { nullptr };
#endif
};

}
