/*
 * Blujay: the page fills the window, and one key brings up everything else over it.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashTable.h>
#include <AK/Optional.h>
#include <AK/OwnPtr.h>
#include <AK/Platform.h>
#include <AK/String.h>
#include <AK/Time.h>
#include <AK/Variant.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibGfx/Size.h>
#include <LibURL/URL.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/SessionHistory.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/BlujayBackdrop.h>
#include <UI/Qt/BlujayClosedTabUndo.h>
#include <UI/Qt/BlujayOverlayWidgets.h>
#include <UI/Qt/BlujayTabTree.h>
#include <UI/Qt/BlujayTheme.h>
#include <UI/Qt/BlujayToast.h>
#include <UI/Qt/BookmarkStore.h>

#include <QDate>
#include <QIcon>
#include <QPointer>
#include <QWidget>

class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QMenu;
#if defined(AK_OS_MACOS)
class QMouseEvent;
#endif
class QTimer;
class QToolButton;
class QVariantAnimation;

namespace WebView {

class Autocomplete;
struct AutocompleteSuggestion;
struct ContextMenuRequest;

}

namespace Ladybird {

class BlujayScreenSharingPill;
class BrowserWindow;
class ExtensionPopover;
struct BlujayBinding;
struct BlujayBookmarkHtmlNode;
struct BlujayMarkdownNode;
struct BlujayMarkdownSection;
class NativeTextEditingLineEdit;
class RemoteView;
class Tab;

// Covers the whole browser window while open. Hidden, it costs nothing: the page presents straight to the compositor.
class BlujayOverlay final
    : public QWidget
    , private WebView::SettingsObserver
    , private BookmarkStoreObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit BlujayOverlay(BrowserWindow&);
    virtual ~BlujayOverlay() override;

    // How long ago a Desk item was last used, newest first. Every age but Today gets a divider on the Desk.
    enum class DeskAge : u8 {
        Today,
        Yesterday,
        PastWeek,
        PastMonth,
        Earlier,
    };
    // An unknown time counts as Earlier.
    static DeskAge desk_age_for(Optional<UnixDateTime> last_used, QDate today);

    enum class Mode : u8 {
        // Enter acts on the current page or selected row.
        CurrentTab,
        // Enter jumps to a matching Desk/Shelf item, or opens a URL/search in a new tab on the Desk.
        NewTab,
        // Ctrl+Tab: recent tabs, most recently used first. Releasing Ctrl switches to the selected one.
        Switcher,
    };

    // Where the keys go once the overlay is up: to single-key commands, or to the address field.
    enum class Focus : u8 {
        Commands,
        Address,
    };

    using Pane = BlujayOverlayPane;

    void open(Mode = Mode::CurrentTab, Focus = Focus::Commands, BlujayTabTree::FolderMode new_tab_mode = BlujayTabTree::FolderMode::Default);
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
    // Activates the 1-based numbered Shelf item (opens a bookmark, or drills 1–9 into a folder).
    void activate_shelf_number(int number, bool with_ctrl = false);
    // Closes the selected Desk tab/folder or removes the selected Shelf item/folder.
    void close_selected_tab();
    // Closes the selected Desk tab along with all of its nested children (or the whole Desk folder).
    void close_selected_branch();
    // Undoes the last close, Shelf removal, or rename.
    void undo();
    // Creates a fresh Private Desk folder (isolated ephemeral BrowsingSession) and steps into it.
    void create_new_private_folder(Optional<URL::URL> initial_url = {}, Optional<String> title = {});
    // A link opened in a new tab behind the current one, as with a middle click or Ctrl+click.
    void did_create_tab(Tab&);
    void did_open_background_tab(Tab&, Tab* source_tab = nullptr);
    void did_open_foreground_child_tab(Tab&, Tab& parent);
    void did_open_child_tab(Tab& child, Tab& parent);
    void did_duplicate_tab(Tab& duplicate, Tab& source);
    void did_reopen_tab(Tab&, URL::URL const&, Optional<SessionTabId> closed_tab_id = {});
    void did_close_tab(Tab&);
    void did_detach_tab(Tab&);
    void did_replace_tab(Tab& old_tab, Tab& new_tab);
    void did_change_tab_url(Tab&);
    void notify_sharing_state_changed();
    Tab* preferred_tab_after_closing(Tab const& closing_tab) const;
    Tab* find_hidden_desk_tab_for_viewport() const;
    bool is_untouched_blank_tab(Tab const*) const;
    void notify_desk_changed();
    void update_extension_actions();
    void open_extension_popup(RemoteView const& owner_view, u64 view_id, String const& extension_id, QString const& extension_name, Gfx::IntSize page_size);
    void restore_tab_tree();
    static Optional<String> saved_session_key_for_tab(i64 session_tab_id);
    static void record_closed_tab_session(SessionTabId, String session_key);
    static void forget_closed_tab_session(SessionTabId);
    static Optional<String> session_key_for_closed_tab(SessionTabId, bool fallback_to_persisted = true);
    BlujayTabTree const& tab_tree() const { return m_tab_tree; }
    bool is_open() const { return isVisible(); }
    // Command Mode pauses while a text field has focus, in the page or in the chrome.
    bool is_command_mode_active() const;
    void toggle_command_mode();

    // A key that toggles the overlay by itself. Blujay hears a modifier tap on its own (left Ctrl on Linux, Command on
    // macOS), and a key remapper such as keyd can still send F18 instead.
    static bool is_toggle_key(QKeyEvent const&);
    // Whether right-clicking the page should open the overlay instead of the standard context menu.
    static bool should_open_for_context_menu(WebView::ContextMenuRequest const&, Qt::CursorShape = Qt::ArrowCursor);
    // Computes the viewport-relative position for a page toast pill, anchored near a link click when available.
    static QPoint toast_position_for_viewport(QSize const& viewport_size, QSize const& toast_size, Optional<QPoint> anchor = {});
    // Tracks recursive 1–9 shortcut drill-down into Shelf folders until a bookmark is chosen, a non-number key is pressed, or held Ctrl is released.
    struct ShelfNumberScope {
        Optional<String> active_folder_id;
        Vector<String> temporarily_expanded_folders;
        bool held_ctrl { false };

        bool is_active() const { return active_folder_id.has_value(); }
    };

    struct ShelfNumberActivation {
        enum class Kind : u8 {
            NoOp,
            DrilledIntoFolder,
            OpenBookmark,
        };
        Kind kind { Kind::NoOp };
        BookmarkItem const* target { nullptr };
    };

    // Lists up to 9 sibling Shelf items (bookmarks and folders) at Shelf root or inside the active folder.
    static Vector<BookmarkItem const*> numbered_shelf_items(Vector<BookmarkItem> const& items, Optional<String> const& active_folder_id = {});
    // Finds the 1-based numbered Shelf item in the current sibling scope.
    static BookmarkItem const* find_numbered_shelf_item(Vector<BookmarkItem> const& items, Optional<String> const& active_folder_id, int number);
    // Applies a 1–9 press to a ShelfNumberScope (drills into a non-empty folder or picks a bookmark and resets).
    static ShelfNumberActivation step_shelf_number_scope(
        ShelfNumberScope&,
        Vector<BookmarkItem> const& root_items,
        HashTable<String>& collapsed_folders,
        int number,
        bool with_ctrl,
        bool expand_collapsed_folders);
    // Resets a ShelfNumberScope to Shelf root and restores any folders temporarily expanded by the chord.
    static bool reset_shelf_number_scope_state(ShelfNumberScope&, HashTable<String>& collapsed_folders);

    struct FolderModeChoice {
        BlujayTabTree::FolderMode mode { BlujayTabTree::FolderMode::Default };
        QString menu_label;
        QString chip_label;
    };
    static BlujayTabTree::FolderMode clamp_child_folder_mode(BlujayTabTree::FolderMode parent_mode, BlujayTabTree::FolderMode requested_mode);
    static Vector<FolderModeChoice> allowed_folder_mode_choices(BlujayTabTree::FolderMode parent_mode);

    struct DroppedTabSessionAction {
        bool should_reopen { false };
        WebView::IsPrivate is_private { WebView::IsPrivate::No };
        Optional<String> session_key;
        bool erase_history { false };
    };
    static DroppedTabSessionAction resolve_dropped_tab_session(BlujayTabTree::FolderMode dragged_mode, BlujayTabTree::FolderMode dest_mode, Optional<String> const& dest_session_key);

    struct DedupTabCandidate {
        void* tab { nullptr };
        String serialized_url;
        bool is_blank { false };
        bool is_loaded { false };
        bool is_pending_first_load { false };
        bool is_current_in_window { false };
        bool is_pinned { false };
        bool has_children { false };
        bool has_custom_title { false };
        bool is_being_edited { false };
        WebView::IsPrivate is_private { WebView::IsPrivate::No };
        Optional<String> session_key;
        Optional<BlujayTabTree::DeskFolderId> folder_id;
    };
    // Given Desk tabs ordered from most recent to oldest, returns older unloaded duplicates that are safe to remove.
    static Vector<void*> find_unloaded_duplicate_tabs(ReadonlySpan<DedupTabCandidate> tabs_by_recency);

protected:
    virtual bool eventFilter(QObject*, QEvent*) override;
    virtual void changeEvent(QEvent*) override;
#if defined(AK_OS_MACOS)
    virtual void mousePressEvent(QMouseEvent*) override;
#endif
    virtual void paintEvent(QPaintEvent*) override;

private:
    using RowKind = BlujayOverlayRowKind;

    enum class InlineEditKind : u8 {
        None,
        NewDeskFolder,
        NewShelfFolder,
        RenameShelfItem,
        EditShelfItemAddress,
        RenameDeskTab,
        RenameDeskFolder,
    };

    using DropPlacement = BlujayOverlayDropPlacement;

    struct ShelfDropTarget {
        Optional<String> folder_id;
        Optional<size_t> insert_index;
    };

    // A page from the browsing history that matches what is typed, as Ladybird's own address bar ranks them.
    struct HistoryRow {
        QString title;
        QString url;
        QIcon icon;
        bool can_be_automatically_selected { false };
        bool is_internal_page { false };
    };

    struct ClosedTabParent {
        URL::URL url;
        Optional<SessionTabId> session_tab_id;
        QPointer<Tab> parent;
    };

    struct ClosedTabSnapshot {
        URL::URL url;
        Optional<SessionTabId> session_tab_id;
        Optional<WebView::SessionHistorySnapshot> history;
        Optional<String> custom_title;
        bool is_collapsed { false };
        bool was_active { false };
        Optional<size_t> parent_snapshot_index;
        Optional<size_t> folder_snapshot_index;
        Optional<String> session_key;
        Optional<UnixDateTime> last_used;
    };

    struct ClosedFolderSnapshot {
        BlujayTabTree::DeskFolderId original_id { 0 };
        Optional<size_t> parent_folder_snapshot_index;
        String title;
        bool is_collapsed { false };
        BlujayTabTree::FolderMode own_mode { BlujayTabTree::FolderMode::Default };
        Optional<String> own_session_key;
    };

    struct UndoClosedTabs {
        Vector<ClosedTabSnapshot> tabs;
        Vector<ClosedFolderSnapshot> folders;
        QPointer<Tab> external_parent_tab;
        Vector<QPointer<Tab>> adopted_children;
        Optional<BlujayTabTree::DeskFolderId> existing_folder_id;
        Optional<BlujayTabTree::DeskFolderId> external_parent_folder_id;
        Optional<BlujayTabTree::DeskFolderId> original_folder_id;
        Optional<String> folder_title;
        BlujayTabTree::FolderMode folder_mode { BlujayTabTree::FolderMode::Default };
        Optional<String> session_key;
        Optional<size_t> recency_index;
        bool folder_collapsed { false };
        bool was_scoped { false };
        bool closed_whole_folder { false };
    };

    struct ShelfItemSession {
        BlujayTabTree::FolderMode mode { BlujayTabTree::FolderMode::Default };
        Optional<String> container_id;
    };

    struct UndoRemovedShelfItem {
        BookmarkItem item;
        Optional<String> parent_folder_id;
        size_t index { 0 };
        ShelfItemSession session {};
    };

    struct UndoRenamedDeskTab {
        QPointer<Tab> tab;
        Optional<String> previous_title;
    };

    struct UndoRenamedDeskFolder {
        BlujayTabTree::DeskFolderId folder_id { 0 };
        String previous_title;
    };

    struct UndoEditedShelfItem {
        String id;
        bool is_folder { false };
        bool edited_address { false };
        URL::URL previous_url;
        Optional<String> previous_title;
        Optional<String> previous_favicon_hash;
        bool previous_favicon_is_site_fallback { false };
    };

    using UndoEntry = Variant<UndoClosedTabs, UndoRemovedShelfItem, UndoRenamedDeskTab, UndoRenamedDeskFolder, UndoEditedShelfItem>;

    struct SharedState {
        AK_ALLOC_WITH_KMALLOC;
        BlujayTabTree tab_tree;
        Vector<QPointer<Tab>> recent_tabs;
        Vector<QPointer<Tab>> activation_history;
        Vector<ClosedTabParent> closed_tab_parents;
        HashMap<SessionTabId, String> closed_tab_sessions;
        Vector<UndoEntry> undo_stack;
        HashTable<String> collapsed_shelf_folders;
        HashMap<String, ShelfItemSession> shelf_item_sessions;
        bool shelf_collapsed { false };
        bool command_mode { false };
        bool shelf_state_loaded { false };
        bool tab_tree_persist_is_pending { false };
        // When each tab was last used, by session tab id, as last read from or written to disk.
        HashMap<i64, i64> saved_last_used;
        bool last_used_is_loaded { false };
        bool last_used_persist_is_pending { false };
        bool suppress_single_tab_undo_capture { false };
        bool is_restoring_undo { false };
        bool is_deduplicating_tabs { false };
        u64 next_private_session_counter { 0 };
    };
    static SharedState& shared_desk_state();

    bool shares_desk() const;
    Vector<BrowserWindow*> desk_windows() const;
    bool is_live_desk_tab(Tab const*) const;
    bool is_tab_visible_in_other_window(Tab const*) const;
    Tab* tab_from_pointer_value(quintptr) const;
    Tab* tab_from_item(QListWidgetItem const*) const;
    void activate_desk_tab(Tab*);
    void cleanup_untouched_blank_placeholder(Tab* placeholder);
    void schedule_deduplicate_unloaded_tabs();
    void deduplicate_unloaded_tabs();

    BlujayOverlayList* active_list() const;
    BlujayOverlayList* list_for_pane(Pane) const;
    void set_active_pane(Pane, bool ensure_selection = true);
    void switch_pane();
    void update_pane_headers();
    bool is_shelf_compact() const;
    int max_visible_shelf_depth() const;
    void update_shelf_layout(bool animate = true);
    void stop_shelf_layout_animation();
    void stop_overlay_animations();
    void toggle_shelf_collapsed();

    int find_shelf_row_by_id(QString const& shelf_id) const;
    int find_desk_folder_row(BlujayTabTree::DeskFolderId) const;
    int find_desk_tab_row(Tab const*) const;

    struct DeskScopeTransitionSnapshot {
        QPixmap list_pixmap;
        QPixmap header_pixmap;
    };
    DeskScopeTransitionSnapshot capture_desk_scope_transition();
    void play_desk_scope_transition(int direction, DeskScopeTransitionSnapshot);
    void animate_shelf_folder_toggle(String const& folder_id, bool expanding, Function<void()> mutate_and_rebuild);
    void animate_desk_folder_toggle(BlujayTabTree::DeskFolderId folder_id, bool expanding, Function<void()> mutate_and_rebuild);
    void animate_desk_tab_toggle(Tab* tab, bool expanding, Function<void()> mutate_and_rebuild);
    void prepare_desk_row_removal(int first_row, int last_row);
    void clear_pending_desk_removal();
    void reveal_saved_shelf_item(String const& shelf_id, bool include_descendants);
    void animate_inserted_list_rows(BlujayOverlayList* list, int first_row, int last_row, bool with_highlight_pulse = false);

    struct BestFilterMatch {
        int row { -1 };
        i32 score { -1 };
    };

    struct DeskRebuildResult {
        BestFilterMatch best_match;
        int verbatim_row { -1 };
        int auto_select_history_row { -1 };
        int auto_select_internal_page_row { -1 };
    };

    void rebuild_rows();
    DeskRebuildResult rebuild_desk_rows(bool is_switcher, bool is_filtering, bool looks_like_url, QString const& text, QString const& filter, QSet<QString>& listed_urls);
    BestFilterMatch rebuild_shelf_rows(bool is_switcher, bool is_filtering, QString const& filter, QSet<QString> const& open_urls, QSet<QString>& listed_urls);
    void note_tab_activated(Tab*);
    Vector<Tab*> tabs_by_recency();
    Optional<UnixDateTime> effective_last_used(Tab const&) const;
    Optional<UnixDateTime> last_used_in_desk_entry(BlujayTabTree::DeskEntry const&, ReadonlySpan<void*> live_tabs) const;
    void load_last_used();
    void schedule_persist_last_used();
    void persist_last_used();
    Vector<void*> tabs_by_recency_raw();
    Vector<void*> all_window_tabs() const;
    Vector<BlujayTabTree::DeskEntry> ordered_desk_entries(bool include_tree, bool respect_collapsed = true);
    Tab* parent_tab_of(Tab const*) const;
    QString parent_prefix_for(Tab const*) const;
    QString desk_folder_path_prefix(BlujayTabTree::DeskFolderId, bool include_self = false) const;
    QString display_title_for_tab(Tab const*) const;
    QString display_title_for_desk_folder(BlujayTabTree::DeskFolderId) const;
    Optional<BlujayTabTree::DeskFolderId> selected_desk_folder_id() const;

    void schedule_persist_tab_tree();
    void persist_tab_tree();
    void load_shelf_state();
    void persist_shelf_state();
    void schedule_tab_change_refresh();
    virtual void appearance_changed() override;
    virtual void search_engine_settings_changed() override;
    virtual void bookmarks_changed() override;
    void apply_theme();
    void update_hint();

    static bool is_blank_url(URL::URL const&);
    void update_location_placeholder();
    void select_row(BlujayOverlayList*, int row);
    void select_row(int row);
    // Selects the row, or the closest one after (else before) it that can be selected, as section dividers cannot.
    void select_nearest_row(BlujayOverlayList*, int row);
    bool select_desk_tab(Tab const*);
    bool select_desk_folder(BlujayTabTree::DeskFolderId);
    bool select_shelf_item(QString const& shelf_id);
    bool move_selection(int delta);
    void sync_location_to_selection();
    void sync_backdrop_to_selection();
    void activate_selected_row(bool in_new_tab);
    void handle_item_clicked(Pane, QListWidgetItem&, QPoint click_pos);
    void handle_hover_moved(Pane, QPoint pos);
    void handle_middle_click(Pane, QListWidgetItem&);
    void show_row_context_menu(Pane, QListWidgetItem&, QPoint global_pos);
    void show_header_context_menu(Pane, QPoint global_pos);
    void trigger_history_navigation(int delta, bool from_mouse_click);
    void show_history_button_menu(int direction, QToolButton&);
    QMenu* create_overlay_menu();
    void add_new_tab_actions(QMenu&);
    void add_open_in_mode_actions(QMenu&, URL::URL const&);
    void click_extension_action(String const& extension_id, bool sidebar = false);
    void show_extensions_menu();
    void show_extension_button_menu(String const& extension_id, QPoint global_pos);
    void dismiss_extension_popover();
    QWidget& extension_popup_anchor() const;
    void position_extension_popover();
    Tab* extension_target_tab() const;
    void rename_selected_item();
    void edit_selected_shelf_item_address();
    void reload_selected_tab(bool bypass_cache);
    void toggle_mute_selected_tab();
    // The tabs that share a screen or window, of those that a Desk row stands for.
    Vector<Tab*> tabs_sharing_display_in_row(QListWidgetItem const&) const;
    void stop_sharing_display_in_row(QListWidgetItem const&);
    Vector<Tab*> all_tabs_sharing_display() const;
    void update_sharing_pill();
    bool is_dead_space_for_right_click(QPoint const& overlay_pos) const;
    struct TargetSession {
        WebView::IsPrivate is_private { WebView::IsPrivate::No };
        Optional<String> session_key;
        bool is_explicit { false };
    };
    Tab* untouched_blank_placeholder() const;
    TargetSession resolve_target_session() { return resolve_target_session(ShelfItemSession {}); }
    TargetSession resolve_target_session(ShelfItemSession const& item_session);
    void navigate_to(URL::URL const&, bool in_new_tab);
    void open_shelf_url(URL::URL const& url, bool force_new_tab) { open_shelf_url(url, force_new_tab, ShelfItemSession {}); }
    void open_shelf_url(URL::URL const&, bool force_new_tab, ShelfItemSession const&);
    void open_shelf_folder_all(String const& folder_id);
    void open_url_in_session_mode(URL::URL const&, BlujayTabTree::FolderMode);
    void open_page(StringView url);
    bool is_in_private_scope() const;
    bool is_in_isolated_scope() const;
    BlujayTabTree::FolderMode scoped_folder_mode() const;
    bool is_private_context() const;
    BlujaySessionTone active_header_session_tone() const;
    BlujaySessionTone active_inline_folder_session_tone() const;
    Optional<String> scoped_folder_session_key() const;
    String next_private_session_key();
    String next_isolated_container_id();
    void set_desk_scope_folder(Optional<BlujayTabTree::DeskFolderId>);
    ShelfItemSession shelf_item_session(String const& item_id) const;
    Optional<String> parent_shelf_folder_id_of(StringView item_id) const;
    void clear_shelf_descendant_isolated_modes(StringView folder_id);
    void set_shelf_item_mode(String const& item_id, BlujayTabTree::FolderMode, bool is_folder);
    void set_desk_folder_mode(BlujayTabTree::DeskFolderId, BlujayTabTree::FolderMode);
    bool record_shelf_item_session(String const& item_id, BlujayTabTree::FolderMode, Optional<String> const& existing_key = {}, Optional<String> const& parent_folder_id = {});
    static QString mode_change_toast(QString const& subject, BlujayTabTree::FolderMode target_mode, BlujayTabTree::FolderMode parent_mode, bool erased_history = false);
    void clear_session_site_data(WebView::IsPrivate, String const& session_key, QString const& toast_message);
    void erase_urls_from_history(ReadonlySpan<URL::URL>);
    void close_tabs_without_undo(ReadonlySpan<void*>);
    void close_tab_and_erase_history(Tab*);
    void close_desk_folder_and_erase_history(BlujayTabTree::DeskFolderId);
    Tab* reopen_tab_in_session(Tab& source_tab, WebView::IsPrivate, Optional<String> session_key, bool erase_history, bool replace_in_tree = false);
    WebView::Autocomplete& active_autocomplete();
    Tab* find_open_tab_with_url(URL::URL const&, WebView::IsPrivate, Optional<String> const& session_key, Optional<BlujayTabTree::DeskFolderId> scope_folder_id = {}) const;
    static BlujayTabTree::FolderMode mode_of_tab(Tab const*);
    void start_new_folder_edit(Pane, Optional<BlujayTabTree::DeskFolderId> desk_parent_folder_id = {}, Optional<String> shelf_parent_folder_id = {});
    void update_inline_mode_chips();
    void set_inline_edit_mode(BlujayTabTree::FolderMode);
    void cycle_inline_edit_mode(int delta = 1);
    void start_editing(Mode, bool keep_address, BlujayTabTree::FolderMode new_tab_mode = BlujayTabTree::FolderMode::Default);
    bool reset_shelf_number_scope(bool rebuild = true);
    void scroll_shelf_to_active_number_folder();
    void update_navigation_buttons();
    bool handle_overlay_key(QKeyEvent&);
    void run_command(BlujayBinding const&, bool ctrl);
    void run_command_from_page(BlujayBinding const&, bool ctrl);
    void paste_into_address();
    bool try_import_pasted_markdown(QString const& text, bool from_command_mode = false);
    void clear_pending_pasted_link();
    void did_focus_location();
    void stop_editing();

    void toggle_collapse_selected();
    enum class DeskNavigateInAction : u8 {
        None,
        Expand,
        StepIn,
    };
    DeskNavigateInAction desk_navigate_in_action() const;
    bool can_promote_tab_to_folder(Tab const* root, bool from_navigation_key) const;
    void navigate_in();
    void navigate_out();
    void step_into_selected_folder(bool allow_auto_revert = true);
    void promote_tab_to_folder(Tab* root, bool allow_auto_revert);
    void step_out_of_folder();
    void step_out_to_folder(Optional<BlujayTabTree::DeskFolderId> target_scope);
    static Optional<String> append_bookmark_to_shelf_store(BookmarkStore&, URL::URL const&, Optional<String> const& title, Optional<String> const& favicon_hash, bool favicon_is_site_fallback, Optional<String> const& parent_folder_id, Optional<size_t> insert_index, bool load_cached_favicon = false);
    static String restore_shelf_item_recursive(BookmarkStore&, BookmarkItem const&, Optional<String> const& parent_folder_id, Optional<size_t> target_index = {});
    Optional<String> add_tab_bookmark_to_shelf(Tab const&, Optional<String> const& target_folder_id, Optional<size_t> insert_index = {});
    void save_selected_to_shelf(bool whole_branch);
    void save_tab_to_shelf(Tab*, Optional<String> const& target_folder_id = {}, Optional<size_t> insert_index = {});
    void save_branch_to_shelf(Tab* root, Optional<String> const& target_folder_id = {}, Optional<size_t> insert_index = {});
    void save_desk_folder_to_shelf(BlujayTabTree::DeskFolderId, Optional<String> const& target_folder_id = {}, Optional<size_t> insert_index = {});
    Optional<String> current_shelf_target_folder_id() const;

    void start_inline_edit(InlineEditKind, QString const& prompt, QString const& initial_text);
    void start_in_place_edit(InlineEditKind, QRect const& target_rect, QString const& initial_text, BlujayOverlayList* list = nullptr, int row = -1, OverlayRowDelegate::EditingMode editing_mode = OverlayRowDelegate::EditingMode::Rename);
    void start_in_place_rename_for_current_row(InlineEditKind, QString const& initial_text);
    void start_in_place_address_edit_for_current_row(InlineEditKind, QString const& initial_text, QString const& placeholder);
    void commit_inline_edit(bool from_focus_out = false);
    void cancel_inline_edit();

    ShelfDropTarget resolve_shelf_drop_target(QListWidgetItem* target_item, DropPlacement) const;
    void handle_desk_drop_on_desk(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement);
    void handle_desk_folder_drop_on_desk(BlujayTabTree::DeskFolderId, QListWidgetItem* target_item, DropPlacement);
    void handle_desk_drop_on_shelf(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement);
    void handle_desk_folder_drop_on_shelf(BlujayTabTree::DeskFolderId, QListWidgetItem* target_item, DropPlacement);
    void handle_shelf_drop_on_shelf(String const& dragged_id, QListWidgetItem* target_item, DropPlacement);
    void reopen_inheriting_folder_tabs(BlujayTabTree::DeskFolderId, BlujayTabTree::FolderMode old_effective_mode, Optional<String> const& old_effective_key, BlujayTabTree::FolderMode new_mode, Optional<String> const& new_session_key, bool tighten_isolated_to_private);

    void copy_url(QString const&);
    void copy_selected_url();
    void copy_selected_as_markdown();
    void copy_tab_as_markdown(Tab*);
    void export_markdown_to_clipboard();
    void save_markdown_to_file();
    void copy_shelf_as_markdown();
    void save_shelf_markdown_to_file(Optional<String> folder_id = {});
    void export_shelf_as_bookmarks_html(Optional<String> folder_id = {});
    void import_shelf_from_file(Optional<String> target_folder_id = {});
    void import_shelf_from_clipboard_markdown(Optional<String> target_folder_id = {});
    Vector<BlujayMarkdownNode> collect_desk_markdown_nodes(Optional<BlujayTabTree::DeskFolderId> scope_folder_id = {});
    Vector<BlujayMarkdownNode> collect_shelf_markdown_nodes(Optional<String> folder_id = {});
    Vector<BlujayMarkdownSection> build_markdown_export_sections();
    void finish_removing_tab_from_desk(Tab&);
    Optional<WebView::SessionHistorySnapshot> capture_tab_history_for_undo(Tab const&) const;
    Optional<size_t> capture_dissolving_ancestors_for_undo(UndoClosedTabs&, Optional<BlujayTabTree::DeskFolderId> start_folder, size_t closing_tab_count, Vector<void*> const& live_tabs) const;
    void capture_dissolving_folder_metadata_for_undo(UndoClosedTabs&, BlujayTabTree::DeskFolderId, size_t closing_tab_count, Vector<void*> const& live_tabs) const;
    Optional<size_t> recency_index_for_undo(HashMap<void*, size_t> const& tab_indices) const;
    void close_tab(Tab*);
    void close_tab_branch(Tab* root);
    void close_desk_folder(BlujayTabTree::DeskFolderId);
    void push_undo_entry(UndoEntry);
    void consume_session_closed_tabs(ReadonlySpan<BlujayClosedTabRef>);
    Optional<BlujayTabTree::DeskFolderId> restore_dissolved_folders_for_undo(UndoClosedTabs const&, Vector<Tab*> const& restored_tabs, HashMap<BlujayTabTree::DeskFolderId, BlujayTabTree::DeskFolderId>& remapped_folder_ids);
    void remap_undo_stack_folder_ids(HashMap<BlujayTabTree::DeskFolderId, BlujayTabTree::DeskFolderId> const& remapped_folder_ids);
    Tab* selected_tab() const;
    QString selected_shelf_id() const;
    QString selected_row_url() const;
    void rebuild_rows_keeping_selection();
    // Rebuilds the lists with the same row selected, wherever it moved to, such as when history arrives after typing.
    void rebuild_rows_keeping_current_item();
    void query_history();
    void did_receive_history(u64 query_id, Vector<WebView::AutocompleteSuggestion>, bool include_search_suggestions);
    void record_overlay_engagement(QString const& typed_input, u8 pick_kind, StringView destination);
    // Rebuilds the lists once the current turn of the event loop is done, however many tabs changed their titles.
    void schedule_rows_refresh();
    void show_toast(QString const&, Optional<QPoint> anchor = {});
    void hide_toast();
    void show_new_tab_tip();
    void reposition_new_tab_tip();
    void dismiss_new_tab_tip();
    // Follows the window to whichever tab is current now, after a tab closed or another became current.
    void refresh_after_tab_change();
    // Takes the keys back from the page, or whatever else in the window took them while the overlay is up.
    void reclaim_focus();
    void attach_to_tab_under_overlay(Tab*);
    void detach_from_tab_under_overlay();
    QString address_of(Tab const*) const;
#if !defined(AK_OS_MACOS)
    // Watches for a tap of left Ctrl, pressed and let go with nothing else in between, which toggles the overlay.
    void track_ctrl_tap(QEvent const&);
    void cancel_ctrl_tap();
#endif

    BrowserWindow& m_window;
    OwnPtr<SharedState> m_owned_shared_state;
    SharedState& m_shared;
    BlujayOverlayColors m_colors;
    BlujaySessionTone m_header_tone { BlujaySessionTone::Normal };
    BlujaySessionTone m_inline_bar_tone { BlujaySessionTone::Normal };
    bool m_has_applied_theme { false };
    bool m_is_applying_theme { false };
    Mode m_mode { Mode::CurrentTab };
    Pane m_active_pane { Pane::Desk };
    // Whether keys type into the address field, rather than run single-key commands.
    bool m_is_editing { false };
    bool m_selection_manually_moved_for_query { false };
    Optional<QPoint> m_last_hover_global_pos;
    bool m_rows_refresh_is_pending { false };
    u64 m_rows_refresh_generation { 0 };
    bool m_tab_change_refresh_is_pending { false };
    u64 m_tab_change_refresh_generation { 0 };
    bool m_deduplicate_tabs_is_pending { false };
    bool m_is_closing_tab_batch { false };
    Optional<BlujayOverlayList::RowRemovalSnapshot> m_pending_desk_removal_snapshot;
    bool m_pending_desk_removal_ready { false };
    bool& m_tab_tree_persist_is_pending;
    QPointer<Tab> m_tab_under_overlay;
    // The tab whose address is being edited, when editing started from a highlighted Desk tab.
    QPointer<Tab> m_edit_target_tab;
    // When stepped into a Desk folder, only tabs and subfolders belonging to this folder appear on the Desk.
    Optional<BlujayTabTree::DeskFolderId> m_scoped_desk_folder_id;
    // Active Shelf folder drill-down for 1–9 / Ctrl+1–9 shortcuts (empty = Shelf root).
    ShelfNumberScope m_shelf_number_scope;
    // Stack of ad-hoc promoted folders via → so ← cleanly reverts each untouched level in reverse order.
    struct EphemeralPromotedFolder {
        BlujayTabTree::DeskFolderId folder_id { 0 };
        QPointer<Tab> original_root;
        QPointer<Tab> original_parent_tab;
        Vector<QPointer<Tab>> original_direct_children;
        String initial_title;
        BlujayTabTree::FolderMode initial_own_mode { BlujayTabTree::FolderMode::Default };
        size_t initial_tab_count { 0 };
    };
    Vector<EphemeralPromotedFolder> m_ephemeral_promoted_folders;
    // The address the overlay filled in for the selected row. Until the user changes it, it filters nothing.
    QString m_filled_address;
    // Title supplied by a pasted single Markdown link, applied if the user navigates to that URL.
    Optional<URL::URL> m_pending_pasted_url;
    Optional<String> m_pending_pasted_title;
    // Reference aliases into m_shared so every regular window shares one Desk & Shelf seamlessly.
    Vector<QPointer<Tab>>& m_recent_tabs;
    Vector<QPointer<Tab>>& m_activation_history;
    BlujayTabTree& m_tab_tree;
    Vector<ClosedTabParent>& m_closed_tab_parents;
    Vector<UndoEntry>& m_undo_stack;
    bool& m_suppress_single_tab_undo_capture;
    bool& m_is_restoring_undo;
    HashTable<String>& m_collapsed_shelf_folders;
    HashMap<String, ShelfItemSession>& m_shelf_item_sessions;
    bool& m_shelf_collapsed;
    bool& m_command_mode;
    bool m_shelf_temp_expanded { false };
    u64& m_next_private_session_counter;
    BlujayTabTree::FolderMode m_pending_new_tab_mode { BlujayTabTree::FolderMode::Default };

    // Inline editor state (new Desk/Shelf folder bar + floating in-place rename editor over rows/headers).
    InlineEditKind m_inline_edit_kind { InlineEditKind::None };
    BlujayTabTree::FolderMode m_inline_edit_mode { BlujayTabTree::FolderMode::Default };
    bool m_inline_edit_is_in_place { false };
    bool m_forwarding_key_event { false };
    QString m_inline_edit_shelf_id;
    Optional<String> m_inline_edit_parent_folder_id;
    Optional<BlujayTabTree::DeskFolderId> m_inline_edit_desk_parent_folder_id;
    Optional<BlujayTabTree::DeskFolderId> m_inline_edit_desk_folder_id;
    QPointer<Tab> m_inline_edit_tab;

    QWidget* m_top_band { nullptr };
    QWidget* m_bottom_band { nullptr };
    QWidget* m_top_divider { nullptr };
    QWidget* m_bottom_divider { nullptr };
    QWidget* m_center_divider { nullptr };
    QHBoxLayout* m_split_layout { nullptr };
    QWidget* m_desk_column { nullptr };
    QWidget* m_shelf_column { nullptr };
    PaneHeaderWidget* m_desk_header { nullptr };
    PaneHeaderWidget* m_shelf_header { nullptr };
    QWidget* m_inline_edit_bar { nullptr };
    QLabel* m_inline_edit_label { nullptr };
    QLineEdit* m_inline_edit { nullptr };
    QToolButton* m_inline_mode_normal { nullptr };
    QToolButton* m_inline_mode_isolated { nullptr };
    QToolButton* m_inline_mode_private { nullptr };
    QLineEdit* m_in_place_edit { nullptr };

    QToolButton* m_back_button { nullptr };
    QToolButton* m_forward_button { nullptr };
    QToolButton* m_reload_button { nullptr };
    QToolButton* m_new_tab_button { nullptr };
    QWidget* m_extensions_bar { nullptr };
    QToolButton* m_extensions_button { nullptr };
    Vector<QToolButton*> m_extension_buttons;
    QWidget* m_footer_divider { nullptr };
    QToolButton* m_history_button { nullptr };
    QToolButton* m_downloads_button { nullptr };
    QToolButton* m_settings_button { nullptr };
    QPointer<ExtensionPopover> m_extension_popover;
    Optional<String> m_extension_popover_extension_id;
    bool m_extension_popover_anchored_to_overlay { false };
    QPointer<QMenu> m_context_menu;
    NativeTextEditingLineEdit* m_location { nullptr };
    BlujayOverlayList* m_desk_rows { nullptr };
    BlujayOverlayList* m_shelf_rows { nullptr };
    OverlayRowDelegate* m_desk_delegate { nullptr };
    OverlayRowDelegate* m_shelf_delegate { nullptr };
    KeycapHintBar* m_hint { nullptr };
    BlujayNewTabTip* m_new_tab_tip { nullptr };
    BlujayScreenSharingPill* m_sharing_pill { nullptr };

    QVariantAnimation* m_shelf_layout_animation { nullptr };
    bool m_shelf_layout_initialized { false };
    bool m_shelf_target_compact { false };
    int m_shelf_target_width { 0 };
    int m_shelf_anim_start_width { 0 };
    int m_shelf_anim_end_width { 0 };
    qreal m_shelf_compact_progress { 0.0 };
    qreal m_shelf_anim_start_compact { 0.0 };
    qreal m_shelf_anim_end_compact { 0.0 };

    // The history and search suggestion matches for the typing, from Ladybird's autocomplete engine.
    OwnPtr<WebView::Autocomplete> m_autocomplete;
    OwnPtr<WebView::Autocomplete> m_private_autocomplete;
    u64 m_history_query_id { 0 };
    // The typing m_history and m_search_suggestions match. Until matches for newer typing arrive, rows that still match stay visible.
    QString m_history_query;
    QString m_pending_history_query;
    Vector<HistoryRow> m_history;
    Vector<QString> m_search_suggestions;

    BlujayToast m_toast;

    BlujayBackdrop m_backdrop;

#if !defined(AK_OS_MACOS)
    // When left Ctrl went down, by the event's own clock, while it may still be a tap.
    Optional<u64> m_ctrl_tap_press_time;
    // Toggles the overlay a moment after a tap, unless another key comes first.
    QTimer* m_ctrl_tap_timer { nullptr };
#endif
};

}
