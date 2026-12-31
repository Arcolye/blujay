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
#include <LibWebView/ContextMenuRequest.h>
#include <LibWebView/FaviconStore.h>
#include <LibWebView/HistoryStore.h>
#include <LibWebView/URL.h>
#include <LibWebView/Utilities.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BlujayAutocomplete.h>
#include <UI/Qt/BlujayHistoryTrail.h>
#include <UI/Qt/BlujayKeymap.h>
#include <UI/Qt/BlujayOverlay.h>
#include <UI/Qt/BlujayScreenSharingPill.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/Bookmarks.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/ExtensionPopover.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Icon.h>
#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif
#include <UI/Qt/Menu.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/NativeTextEditingLineEdit.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/RemoteView.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/WebContentView.h>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariantAnimation>
#include <cmath>

namespace Ladybird {

static constexpr int OVERLAY_CONTENT_MAX_WIDTH = 1320;
static constexpr size_t MAX_CLOSED_TAB_PARENTS = 32;
static ByteString tab_tree_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayTabTree.json"sv).string();
}

// Kept apart from the tab tree, as this is written on every tab switch. After a crash, the tree on disk still has to
// be intact when the user accepts the offer to restore the tabs it describes.
static ByteString last_used_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayLastUsed.json"sv).string();
}

static ByteString shelf_state_persistence_path()
{
    auto const& data_directory = Application::the().data_directory();
    if (data_directory.is_empty())
        return {};
    return LexicalPath::join(data_directory, "BlujayShelfState.json"sv).string();
}

#if !defined(AK_OS_MACOS)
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
    return blujay_is_toggle_key(event);
}

bool BlujayOverlay::should_open_for_context_menu(WebView::ContextMenuRequest const& request, Qt::CursorShape cursor_shape)
{
    if (cursor_shape != Qt::ArrowCursor)
        return false;
    if (request.kind != WebView::ContextMenuKind::Page || request.link_url.has_value())
        return false;
    if (request.is_editable || request.is_interactive || request.selected_text.has_value())
        return false;
    return true;
}

// A tab showing nothing yet, such as a new one, which the overlay offers to fill.
bool BlujayOverlay::is_blank_url(URL::URL const& url)
{
    return url == URL::about_blank() || Application::settings().is_builtin_new_tab_page(url);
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

static QIcon create_history_chrome_icon(QColor const& color)
{
    QIcon icon;
    for (int dpr : ICON_DEVICE_PIXEL_RATIOS) {
        QPixmap pixmap(CHROME_ICON_CANVAS_SIZE * dpr, CHROME_ICON_CANVAS_SIZE * dpr);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);

        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(8.0, 8.0), 6.25, 6.25);
        painter.drawLine(QPointF(8.0, 4.5), QPointF(8.0, 8.0));
        painter.drawLine(QPointF(8.0, 8.0), QPointF(10.4, 9.6));
        icon.addPixmap(pixmap);
    }
    return icon;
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
    , m_shelf_item_sessions(m_shared.shelf_item_sessions)
    , m_shelf_collapsed(m_shared.shelf_collapsed)
    , m_command_mode(m_shared.command_mode)
    , m_next_private_session_counter(m_shared.next_private_session_counter)
    , m_toast(m_window, this)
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
    m_back_button = make_button(top_inner, {}, tr("Back (⌘←)"));
    m_forward_button = make_button(top_inner, {}, tr("Forward (⌘→)"));
    m_reload_button = make_button(top_inner, {}, tr("Reload (⌘R)"));
#else
    m_back_button = make_button(top_inner, {}, tr("Back (Ctrl+Left)"));
    m_forward_button = make_button(top_inner, {}, tr("Forward (Ctrl+Right)"));
    m_reload_button = make_button(top_inner, {}, tr("Reload (F5)"));
#endif
    m_back_button->setAccessibleName(tr("Back"));
    m_forward_button->setAccessibleName(tr("Forward"));
    m_reload_button->setAccessibleName(tr("Reload"));
    for (auto* button : { m_back_button, m_forward_button, m_reload_button }) {
        button->setObjectName("BlujayNavButton");
        button->setFixedSize(36, 36);
        button->setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
        top_row->addWidget(button);
    }
    m_back_button->setContextMenuPolicy(Qt::CustomContextMenu);
    m_forward_button->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_back_button, &QWidget::customContextMenuRequested, this, [this](QPoint const&) {
        show_history_button_menu(-1, *m_back_button);
    });
    connect(m_forward_button, &QWidget::customContextMenuRequested, this, [this](QPoint const&) {
        show_history_button_menu(1, *m_forward_button);
    });

    auto* location_edit = new BlujayLocationEdit(top_inner);
    location_edit->on_paste = [this](QString const& text) {
        return try_import_pasted_markdown(text, false);
    };
    location_edit->on_move_selection = [this](int delta) {
        return move_selection(delta);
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

    m_new_tab_button = make_button(top_inner, {}, tr("New tab (T)"));
    m_new_tab_button->setAccessibleName(tr("New tab"));
    m_new_tab_button->setObjectName("BlujayNavButton");
    m_new_tab_button->setFixedSize(36, 36);
    m_new_tab_button->setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
    m_new_tab_button->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_new_tab_button, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
        if (m_mode == Mode::Switcher)
            return;
        auto* menu = create_overlay_menu();
        add_new_tab_actions(*menu);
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
    m_inline_edit_bar->setAttribute(Qt::WA_StyledBackground, true);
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

    m_split_layout = new QHBoxLayout();
    m_split_layout->setContentsMargins(0, 0, 0, 0);
    m_split_layout->setSpacing(18);
    center_vbox->addLayout(m_split_layout, 1);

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
        if (!m_scoped_desk_folder_id.has_value() || !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
            return;
        auto rect_in_header = m_desk_header->scope_edit_rect();
        if (!rect_in_header.isValid())
            return;
        m_inline_edit_desk_folder_id = *m_scoped_desk_folder_id;
        QRect target_rect(m_desk_header->mapTo(this, rect_in_header.topLeft()), rect_in_header.size());
        m_desk_header->set_editing_scope(true);
        start_in_place_edit(InlineEditKind::RenameDeskFolder, target_rect, display_title_for_desk_folder(*m_scoped_desk_folder_id));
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

    m_split_layout->addWidget(m_desk_column, 11);

    // Center hairline divider between Desk and Shelf.
    m_center_divider = new QWidget(center_inner);
    m_center_divider->setFixedWidth(1);
    m_split_layout->addWidget(m_center_divider);

    // Right column: SHELF
    m_shelf_column = new QWidget(center_inner);
    m_shelf_column->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* shelf_layout = new QVBoxLayout(m_shelf_column);
    shelf_layout->setContentsMargins(0, 0, 0, 0);
    shelf_layout->setSpacing(6);

    m_shelf_header = new PaneHeaderWidget(tr("Shelf"), LEFT_NUMBER_GUTTER_PX, m_shelf_column);
    m_shelf_header->on_clicked = [this] { set_active_pane(Pane::Shelf); };
    m_shelf_header->on_collapse_clicked = [this] { toggle_shelf_collapsed(); };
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

    m_split_layout->addWidget(m_shelf_column, 9);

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

    // Extension actions (pinned icons + puzzle overflow button) sit in the footer so the top address bar keeps full width.
    m_extensions_bar = new QWidget(bottom_inner);
    auto* extensions_layout = new QHBoxLayout(m_extensions_bar);
    extensions_layout->setContentsMargins(0, 0, 0, 0);
    extensions_layout->setSpacing(4);
    m_extensions_button = make_button(m_extensions_bar, {}, tr("Extensions"));
    m_extensions_button->setObjectName("BlujayFooterButton");
    m_extensions_button->setCheckable(true);
    m_extensions_button->setFixedSize(30, 30);
    m_extensions_button->setIconSize({ CHROME_ICON_CANVAS_SIZE, CHROME_ICON_CANVAS_SIZE });
    connect(m_extensions_button, &QToolButton::clicked, this, [this] {
        m_extensions_button->setChecked(false);
        if (!has_loaded_extensions()) {
            open_page("about:extensions"sv);
            return;
        }
        if (m_extension_popover && m_extension_popover->is_open() && &extension_popup_anchor() == m_extensions_button) {
            dismiss_extension_popover();
            return;
        }
        show_extensions_menu();
    });
    extensions_layout->addWidget(m_extensions_button);
    bottom_row->addWidget(m_extensions_bar);

    m_footer_divider = new QWidget(bottom_inner);
    m_footer_divider->setFixedSize(1, 16);
    bottom_row->addWidget(m_footer_divider);

    m_history_button = make_button(bottom_inner, {}, tr("History (H)"));
    m_history_button->setAccessibleName(tr("History"));
    m_downloads_button = make_button(bottom_inner, {}, tr("Downloads (J)"));
    m_downloads_button->setAccessibleName(tr("Downloads"));
    m_settings_button = make_button(bottom_inner, {}, tr("Settings (,)"));
    m_settings_button->setAccessibleName(tr("Settings"));
    for (auto* button : { m_history_button, m_downloads_button, m_settings_button }) {
        button->setObjectName("BlujayFooterButton");
        button->setFixedSize(30, 30);
        button->setIconSize({ CHROME_ICON_CANVAS_SIZE, CHROME_ICON_CANVAS_SIZE });
        bottom_row->addWidget(button);
    }
    layout->addWidget(m_bottom_band);

    // Floating in-place rename editor positioned directly over the renamed Desk/Shelf row or folder header.
    m_in_place_edit = new QLineEdit(this);
    m_in_place_edit->setObjectName("BlujayInPlaceEdit");
#if defined(AK_OS_MACOS)
    m_in_place_edit->setAttribute(Qt::WA_MacShowFocusRect, false);
#endif
    m_in_place_edit->installEventFilter(this);
    m_in_place_edit->hide();

    connect(m_back_button, &QToolButton::clicked, this, [this] {
        trigger_history_navigation(-1, true);
    });
    connect(m_forward_button, &QToolButton::clicked, this, [this] {
        trigger_history_navigation(1, true);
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
    connect(m_history_button, &QToolButton::clicked, this, [this] { open_page("about:history"sv); });
    connect(m_downloads_button, &QToolButton::clicked, this, [this] { open_page("about:downloads"sv); });
    connect(m_settings_button, &QToolButton::clicked, this, [this] { open_page("about:settings"sv); });

    connect(m_location, &QLineEdit::textEdited, this, [this] {
        if (m_pending_pasted_url.has_value() && m_location->text().trimmed() != qstring_from_ak_string(m_pending_pasted_url->serialize()))
            clear_pending_pasted_link();
        m_selection_manually_moved_for_query = false;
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
            commit_inline_edit(true);
        set_active_pane(Pane::Desk, false);
    };
    m_desk_rows->on_item_clicked = [this](QListWidgetItem& item, QPoint pos) { handle_item_clicked(Pane::Desk, item, pos); };
    m_desk_rows->on_item_middle_clicked = [this](QListWidgetItem& item) { handle_middle_click(Pane::Desk, item); };
    m_desk_rows->on_item_context_menu = [this](QListWidgetItem& item, QPoint global_pos) { show_row_context_menu(Pane::Desk, item, global_pos); };
    m_desk_rows->on_hover_moved = [this](QPoint pos) {
        handle_hover_moved(Pane::Desk, pos);
    };
    m_desk_rows->on_desk_drop = [this](quintptr tab_ptr, QListWidgetItem* target, DropPlacement zone) {
        handle_desk_drop_on_desk(tab_ptr, target, zone);
    };
    m_desk_rows->on_desk_folder_drop = [this](BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target, DropPlacement zone) {
        handle_desk_folder_drop_on_desk(folder_id, target, zone);
    };

    // Wire Shelf list callbacks.
    m_shelf_rows->on_empty_clicked = [this] {
        if (m_inline_edit_kind != InlineEditKind::None)
            commit_inline_edit(true);
        set_active_pane(Pane::Shelf, false);
    };
    m_shelf_rows->on_item_clicked = [this](QListWidgetItem& item, QPoint pos) { handle_item_clicked(Pane::Shelf, item, pos); };
    m_shelf_rows->on_item_middle_clicked = [this](QListWidgetItem& item) { handle_middle_click(Pane::Shelf, item); };
    m_shelf_rows->on_item_context_menu = [this](QListWidgetItem& item, QPoint global_pos) { show_row_context_menu(Pane::Shelf, item, global_pos); };
    m_shelf_rows->on_hover_moved = [this](QPoint pos) {
        handle_hover_moved(Pane::Shelf, pos);
    };
    m_shelf_rows->on_desk_drop = [this](quintptr tab_ptr, QListWidgetItem* target, DropPlacement zone) {
        handle_desk_drop_on_shelf(tab_ptr, target, zone);
    };
    m_shelf_rows->on_desk_folder_drop = [this](BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target, DropPlacement zone) {
        handle_desk_folder_drop_on_shelf(folder_id, target, zone);
    };
    m_shelf_rows->on_shelf_drop = [this](String const& dragged_id, QListWidgetItem* target, DropPlacement zone) {
        handle_shelf_drop_on_shelf(dragged_id, target, zone);
    };

    note_tab_activated(m_window.current_tab());
    // NB: This runs after the window's own handler, which gives the page the focus.
    connect(&m_window.tab_widget(), &TabWidget::current_tab_changed, this, [this](int index) {
        note_tab_activated(m_window.tab_at(index));
        refresh_after_tab_change();
    });

    apply_theme();
    m_new_tab_tip = new BlujayNewTabTip(this);
    m_new_tab_tip->set_colors(m_colors);
    m_new_tab_tip->on_clicked = [this] {
        dismiss_new_tab_tip();
        start_editing(Mode::NewTab, false);
    };

    m_sharing_pill = new BlujayScreenSharingPill(m_window);
    m_sharing_pill->on_activate = [this] {
        auto sharing_tabs = all_tabs_sharing_display();
        if (sharing_tabs.is_empty())
            return;
        Tab* target = sharing_tabs[0];
        for (auto* tab : sharing_tabs) {
            if (tab != m_window.current_tab()) {
                target = tab;
                break;
            }
        }
        activate_desk_tab(target);
    };
    m_sharing_pill->on_stop = [this] {
        for (auto* tab : all_tabs_sharing_display()) {
            if (tab && tab->is_loaded())
                tab->view().stop_sharing_display();
        }
    };
    update_sharing_pill();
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
    dismiss_extension_popover();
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
    sync_backdrop_to_selection();
}

void BlujayOverlay::switch_pane()
{
    if (m_mode == Mode::Switcher)
        return;
    m_last_hover_global_pos = QCursor::pos();
    auto next_pane = m_active_pane == Pane::Desk ? Pane::Shelf : Pane::Desk;
    if (m_shelf_collapsed)
        m_shelf_temp_expanded = (next_pane == Pane::Shelf);
    set_active_pane(next_pane, true);
}

bool BlujayOverlay::is_shelf_compact() const
{
    if (m_mode == Mode::Switcher || !m_shelf_collapsed || m_shelf_temp_expanded)
        return false;
    auto text = m_location ? m_location->text().trimmed() : QString {};
    bool is_filtering = m_is_editing && !text.isEmpty() && text != m_filled_address;
    if (is_filtering)
        return false;
    if (m_inline_edit_kind == InlineEditKind::NewShelfFolder
        || m_inline_edit_kind == InlineEditKind::RenameShelfItem
        || m_inline_edit_kind == InlineEditKind::EditShelfItemAddress) {
        return false;
    }
    return true;
}

int BlujayOverlay::max_visible_shelf_depth() const
{
    if (!m_shelf_rows)
        return 0;
    int max_depth = 0;
    for (int row = 0; row < m_shelf_rows->count(); ++row) {
        auto* item = m_shelf_rows->item(row);
        if (!item || !(item->flags() & Qt::ItemIsSelectable))
            continue;
        max_depth = max(max_depth, item->data(ROW_DEPTH_ROLE).toInt());
    }
    return clamp(max_depth, 0, MAX_VISUAL_TREE_DEPTH);
}

static constexpr int SHELF_LAYOUT_ANIMATION_MS = 115;

void BlujayOverlay::stop_shelf_layout_animation()
{
    if (m_shelf_layout_animation && m_shelf_layout_animation->state() == QAbstractAnimation::Running)
        m_shelf_layout_animation->stop();
}

void BlujayOverlay::stop_overlay_animations()
{
    clear_pending_desk_removal();
    stop_shelf_layout_animation();
    if (m_desk_rows)
        m_desk_rows->stop_animations();
    if (m_shelf_rows)
        m_shelf_rows->stop_animations();
    if (m_desk_header)
        m_desk_header->stop_animations();
    if (m_shelf_header)
        m_shelf_header->stop_animations();
}

void BlujayOverlay::update_shelf_layout(bool animate)
{
    if (!m_split_layout || !m_desk_column || !m_shelf_column || !m_shelf_header || !m_shelf_delegate)
        return;
    if (m_mode == Mode::Switcher) {
        stop_shelf_layout_animation();
        m_shelf_layout_initialized = false;
        m_shelf_compact_progress = 0.0;
        m_shelf_delegate->set_compact_mode(false);
        m_shelf_delegate->set_compact_progress(0.0);
        m_shelf_header->set_compact_progress(0.0);
        return;
    }

    bool const compact = is_shelf_compact();
    int const compact_width = OverlayRowDelegate::compact_shelf_width_for_depth(max_visible_shelf_depth());
    int const split_w = m_split_layout->geometry().width();
    int const divider_w = m_center_divider ? m_center_divider->width() : 1;
    int const avail_w = max(0, split_w - divider_w - 2 * m_split_layout->spacing());
    int const expanded_width = avail_w > 0 ? (avail_w * 9) / 20 : 0;
    int const target_width = compact ? compact_width : expanded_width;

    if (animate && m_shelf_layout_initialized && m_shelf_target_compact == compact && (!compact || m_shelf_target_width == compact_width))
        return;

    m_shelf_delegate->set_compact_mode(compact);
    m_shelf_header->set_collapse_toggle(true, compact);
    m_shelf_target_compact = compact;
    m_shelf_target_width = target_width;

    int const current_width = m_shelf_column->width();
    qreal const target_compact_progress = compact ? 1.0 : 0.0;
    bool const can_animate = animate
        && isVisible()
        && m_shelf_layout_initialized
        && m_shelf_column->isVisible()
        && current_width > 0
        && target_width > 0
        && (current_width != target_width || std::abs(m_shelf_compact_progress - target_compact_progress) > 0.001)
        && !SystemAppearance::prefers_reduced_motion();
    m_shelf_layout_initialized = true;

    auto apply_final_shelf_geometry = [this](bool is_compact, int compact_w) {
        m_shelf_compact_progress = is_compact ? 1.0 : 0.0;
        m_shelf_delegate->set_compact_progress(m_shelf_compact_progress);
        m_shelf_header->set_compact_progress(m_shelf_compact_progress);
        if (is_compact) {
            m_shelf_column->setFixedWidth(compact_w);
            m_split_layout->setStretchFactor(m_desk_column, 1);
            m_split_layout->setStretchFactor(m_shelf_column, 0);
        } else {
            m_shelf_column->setMinimumWidth(0);
            m_shelf_column->setMaximumWidth(QWIDGETSIZE_MAX);
            m_split_layout->setStretchFactor(m_desk_column, 11);
            m_split_layout->setStretchFactor(m_shelf_column, 9);
        }
        m_shelf_rows->viewport()->update();
        m_shelf_header->update();
    };

    if (!can_animate) {
        stop_shelf_layout_animation();
        apply_final_shelf_geometry(compact, compact_width);
        return;
    }

    stop_shelf_layout_animation();
    m_shelf_anim_start_width = current_width;
    m_shelf_anim_end_width = target_width;
    m_shelf_anim_start_compact = m_shelf_compact_progress;
    m_shelf_anim_end_compact = target_compact_progress;
    m_shelf_delegate->set_compact_progress(m_shelf_compact_progress);
    m_shelf_header->set_compact_progress(m_shelf_compact_progress);

    m_shelf_column->setFixedWidth(max(1, m_shelf_anim_start_width));
    m_split_layout->setStretchFactor(m_desk_column, 1);
    m_split_layout->setStretchFactor(m_shelf_column, 0);

    if (!m_shelf_layout_animation) {
        m_shelf_layout_animation = new QVariantAnimation(this);
        m_shelf_layout_animation->setStartValue(0.0);
        m_shelf_layout_animation->setEndValue(1.0);
        m_shelf_layout_animation->setEasingCurve(Motion::enter_easing());
        connect(m_shelf_layout_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            qreal const t = value.toReal();
            int const width = max(1, qRound(m_shelf_anim_start_width + (m_shelf_anim_end_width - m_shelf_anim_start_width) * t));
            m_shelf_compact_progress = m_shelf_anim_start_compact + (m_shelf_anim_end_compact - m_shelf_anim_start_compact) * t;
            m_shelf_delegate->set_compact_progress(m_shelf_compact_progress);
            m_shelf_header->set_compact_progress(m_shelf_compact_progress);
            m_shelf_column->setFixedWidth(width);
            m_shelf_rows->viewport()->update();
            m_shelf_header->update();
        });
        connect(m_shelf_layout_animation, &QVariantAnimation::finished, this, [this] {
            int const final_compact_w = OverlayRowDelegate::compact_shelf_width_for_depth(max_visible_shelf_depth());
            m_shelf_compact_progress = m_shelf_target_compact ? 1.0 : 0.0;
            m_shelf_delegate->set_compact_progress(m_shelf_compact_progress);
            m_shelf_header->set_compact_progress(m_shelf_compact_progress);
            if (m_shelf_target_compact) {
                m_shelf_column->setFixedWidth(final_compact_w);
                m_split_layout->setStretchFactor(m_desk_column, 1);
                m_split_layout->setStretchFactor(m_shelf_column, 0);
            } else {
                m_shelf_column->setMinimumWidth(0);
                m_shelf_column->setMaximumWidth(QWIDGETSIZE_MAX);
                m_split_layout->setStretchFactor(m_desk_column, 11);
                m_split_layout->setStretchFactor(m_shelf_column, 9);
            }
            m_shelf_rows->viewport()->update();
            m_shelf_header->update();
        });
    }
    m_shelf_layout_animation->setDuration(SHELF_LAYOUT_ANIMATION_MS);
    m_shelf_layout_animation->start();
}

int BlujayOverlay::find_shelf_row_by_id(QString const& shelf_id) const
{
    if (!m_shelf_rows || shelf_id.isEmpty())
        return -1;
    for (int row = 0; row < m_shelf_rows->count(); ++row) {
        if (m_shelf_rows->item(row)->data(ROW_SHELF_ID_ROLE).toString() == shelf_id)
            return row;
    }
    return -1;
}

int BlujayOverlay::find_desk_folder_row(BlujayTabTree::DeskFolderId folder_id) const
{
    if (!m_desk_rows || folder_id == 0)
        return -1;
    for (int row = 0; row < m_desk_rows->count(); ++row) {
        auto* item = m_desk_rows->item(row);
        if (static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
            && static_cast<BlujayTabTree::DeskFolderId>(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == folder_id) {
            return row;
        }
    }
    return -1;
}

int BlujayOverlay::find_desk_tab_row(Tab const* tab) const
{
    if (!m_desk_rows || !tab)
        return -1;
    auto target_ptr = static_cast<qulonglong>(reinterpret_cast<quintptr>(tab));
    for (int row = 0; row < m_desk_rows->count(); ++row) {
        auto* item = m_desk_rows->item(row);
        if (static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) == RowKind::OpenTab
            && item->data(ROW_TAB_PTR_ROLE).toULongLong() == target_ptr) {
            return row;
        }
    }
    return -1;
}

BlujayOverlay::DeskScopeTransitionSnapshot BlujayOverlay::capture_desk_scope_transition()
{
    DeskScopeTransitionSnapshot snapshot;
    if (!isVisible() || m_mode == Mode::Switcher || SystemAppearance::prefers_reduced_motion())
        return snapshot;
    if (m_desk_rows) {
        m_desk_rows->stop_animations();
        snapshot.list_pixmap = m_desk_rows->capture_viewport_snapshot();
    }
    if (m_desk_header) {
        m_desk_header->stop_animations();
        snapshot.header_pixmap = m_desk_header->capture_title_snapshot();
    }
    return snapshot;
}

void BlujayOverlay::play_desk_scope_transition(int direction, DeskScopeTransitionSnapshot snapshot)
{
    if (!isVisible() || m_mode == Mode::Switcher || direction == 0 || SystemAppearance::prefers_reduced_motion())
        return;
    if (m_desk_rows && !snapshot.list_pixmap.isNull())
        m_desk_rows->animate_horizontal_transition(direction, AK::move(snapshot.list_pixmap));
    if (m_desk_header && !snapshot.header_pixmap.isNull())
        m_desk_header->animate_title_transition(direction, AK::move(snapshot.header_pixmap));
}

void BlujayOverlay::animate_shelf_folder_toggle(String const& folder_id, bool expanding, Function<void()> mutate_and_rebuild)
{
    if (!isVisible() || m_mode == Mode::Switcher || SystemAppearance::prefers_reduced_motion()) {
        mutate_and_rebuild();
        return;
    }

    auto folder_id_qstr = qstring_from_ak_string(folder_id);
    m_shelf_rows->stop_animations();
    BlujayOverlayList::SubtreeCollapseSnapshot collapse_snapshot;
    if (!expanding) {
        if (int row_before = find_shelf_row_by_id(folder_id_qstr); row_before >= 0)
            collapse_snapshot = m_shelf_rows->capture_subtree_for_collapse(row_before);
    }

    mutate_and_rebuild();

    if (int row_after = find_shelf_row_by_id(folder_id_qstr); row_after >= 0) {
        if (expanding)
            m_shelf_rows->animate_expand(row_after);
        else
            m_shelf_rows->animate_collapse(row_after, AK::move(collapse_snapshot));
    }
}

void BlujayOverlay::animate_desk_folder_toggle(BlujayTabTree::DeskFolderId folder_id, bool expanding, Function<void()> mutate_and_rebuild)
{
    if (!isVisible() || m_mode == Mode::Switcher || SystemAppearance::prefers_reduced_motion()) {
        mutate_and_rebuild();
        return;
    }

    m_desk_rows->stop_animations();
    BlujayOverlayList::SubtreeCollapseSnapshot collapse_snapshot;
    if (!expanding) {
        if (int row_before = find_desk_folder_row(folder_id); row_before >= 0)
            collapse_snapshot = m_desk_rows->capture_subtree_for_collapse(row_before);
    }

    mutate_and_rebuild();

    if (int row_after = find_desk_folder_row(folder_id); row_after >= 0) {
        if (expanding)
            m_desk_rows->animate_expand(row_after);
        else
            m_desk_rows->animate_collapse(row_after, AK::move(collapse_snapshot));
    }
}

void BlujayOverlay::animate_desk_tab_toggle(Tab* tab, bool expanding, Function<void()> mutate_and_rebuild)
{
    if (!isVisible() || m_mode == Mode::Switcher || !tab || SystemAppearance::prefers_reduced_motion()) {
        mutate_and_rebuild();
        return;
    }

    m_desk_rows->stop_animations();
    BlujayOverlayList::SubtreeCollapseSnapshot collapse_snapshot;
    if (!expanding) {
        if (int row_before = find_desk_tab_row(tab); row_before >= 0)
            collapse_snapshot = m_desk_rows->capture_subtree_for_collapse(row_before);
    }

    mutate_and_rebuild();

    if (int row_after = find_desk_tab_row(tab); row_after >= 0) {
        if (expanding)
            m_desk_rows->animate_expand(row_after);
        else
            m_desk_rows->animate_collapse(row_after, AK::move(collapse_snapshot));
    }
}

void BlujayOverlay::prepare_desk_row_removal(int first_row, int last_row)
{
    if (!isVisible() || m_mode == Mode::Switcher || !m_desk_rows || SystemAppearance::prefers_reduced_motion())
        return;
    if (first_row < 0 || first_row >= m_desk_rows->count())
        return;
    m_desk_rows->stop_animations();
    auto snapshot = m_desk_rows->capture_rows_for_removal(first_row, last_row);
    if (snapshot.valid) {
        m_pending_desk_removal_snapshot = AK::move(snapshot);
        m_pending_desk_removal_ready = false;
    }
}

void BlujayOverlay::clear_pending_desk_removal()
{
    m_pending_desk_removal_snapshot.clear();
    m_pending_desk_removal_ready = false;
}

void BlujayOverlay::animate_inserted_list_rows(BlujayOverlayList* list, int first_row, int last_row, bool with_highlight_pulse)
{
    if (!isVisible() || m_mode == Mode::Switcher || !list || first_row < 0 || first_row >= list->count() || SystemAppearance::prefers_reduced_motion())
        return;
    last_row = clamp(last_row, first_row, list->count() - 1);
    list->scrollToItem(list->item(first_row), QAbstractItemView::EnsureVisible);
    list->animate_rows_inserted(first_row, last_row, with_highlight_pulse);
}

void BlujayOverlay::reveal_saved_shelf_item(String const& shelf_id, bool include_descendants)
{
    if (!isVisible() || m_mode == Mode::Switcher || shelf_id.is_empty())
        return;
    rebuild_rows_keeping_selection();
    int row = find_shelf_row_by_id(qstring_from_ak_string(shelf_id));
    if (row < 0)
        return;
    int last_row = include_descendants ? m_shelf_rows->last_descendant_row(row) : row;
    animate_inserted_list_rows(m_shelf_rows, row, last_row, true);
}

void BlujayOverlay::toggle_shelf_collapsed()
{
    if (m_shelf_collapsed && m_shelf_temp_expanded) {
        m_shelf_temp_expanded = false;
        if (m_active_pane == Pane::Shelf)
            set_active_pane(Pane::Desk, false);
        update_shelf_layout();
        return;
    }
    m_shelf_collapsed = !m_shelf_collapsed;
    m_shelf_temp_expanded = false;
    persist_shelf_state();
    update_shelf_layout();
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
    if (!m_scoped_desk_folder_id.has_value() || !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        return BlujayTabTree::FolderMode::Default;
    return m_tab_tree.folder_mode(*m_scoped_desk_folder_id);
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

static BlujaySessionTone session_tone_for_mode(BlujayTabTree::FolderMode mode)
{
    switch (mode) {
    case BlujayTabTree::FolderMode::Private:
        return BlujaySessionTone::Private;
    case BlujayTabTree::FolderMode::Isolated:
        return BlujaySessionTone::Isolated;
    case BlujayTabTree::FolderMode::Default:
        return BlujaySessionTone::Normal;
    }
    return BlujaySessionTone::Normal;
}

BlujaySessionTone BlujayOverlay::active_header_session_tone() const
{
    if (m_pending_new_tab_mode != BlujayTabTree::FolderMode::Default)
        return session_tone_for_mode(m_pending_new_tab_mode);
    if (m_window.is_private() == WebView::IsPrivate::Yes || is_in_private_scope())
        return BlujaySessionTone::Private;
    if (is_in_isolated_scope())
        return BlujaySessionTone::Isolated;
    if (m_is_editing && m_edit_target_tab)
        return session_tone_for_mode(mode_of_tab(m_edit_target_tab));
    return BlujaySessionTone::Normal;
}

BlujaySessionTone BlujayOverlay::active_inline_folder_session_tone() const
{
    if (m_inline_edit_kind != InlineEditKind::NewDeskFolder && m_inline_edit_kind != InlineEditKind::NewShelfFolder)
        return BlujaySessionTone::Normal;
    if (m_inline_edit_mode != BlujayTabTree::FolderMode::Default)
        return session_tone_for_mode(m_inline_edit_mode);

    auto parent_mode = BlujayTabTree::FolderMode::Default;
    if (m_inline_edit_kind == InlineEditKind::NewDeskFolder && m_inline_edit_desk_parent_folder_id.has_value() && m_tab_tree.has_folder(*m_inline_edit_desk_parent_folder_id))
        parent_mode = m_tab_tree.folder_mode(*m_inline_edit_desk_parent_folder_id);
    else if (m_inline_edit_kind == InlineEditKind::NewShelfFolder && m_inline_edit_parent_folder_id.has_value())
        parent_mode = shelf_item_session(*m_inline_edit_parent_folder_id).mode;
    return session_tone_for_mode(parent_mode);
}

Optional<String> BlujayOverlay::scoped_folder_session_key() const
{
    if (!m_scoped_desk_folder_id.has_value() || !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        return {};
    return m_tab_tree.folder_session_key(*m_scoped_desk_folder_id);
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

void BlujayOverlay::set_desk_scope_folder(Optional<BlujayTabTree::DeskFolderId> folder_id)
{
    if (folder_id.has_value() && !m_tab_tree.has_folder(*folder_id))
        folder_id.clear();
    if (folder_id != m_scoped_desk_folder_id)
        clear_pending_desk_removal();
    while (!m_ephemeral_promoted_folders.is_empty()) {
        auto ephemeral_id = m_ephemeral_promoted_folders.last().folder_id;
        if (folder_id.has_value() && (*folder_id == ephemeral_id || m_tab_tree.is_folder_ancestor(ephemeral_id, *folder_id)))
            break;
        m_ephemeral_promoted_folders.take_last();
    }
    m_scoped_desk_folder_id = folder_id;
    apply_theme();
    if (m_desk_header)
        m_desk_header->set_scope_mode(scoped_folder_mode());
}

BlujayTabTree::FolderMode BlujayOverlay::clamp_child_folder_mode(BlujayTabTree::FolderMode parent_mode, BlujayTabTree::FolderMode requested_mode)
{
    // Private folders are monotonic: nothing inside a Private folder can downgrade to persistent Isolated mode.
    if (parent_mode == BlujayTabTree::FolderMode::Private && requested_mode == BlujayTabTree::FolderMode::Isolated)
        return BlujayTabTree::FolderMode::Default;
    return requested_mode;
}

Vector<BlujayOverlay::FolderModeChoice> BlujayOverlay::allowed_folder_mode_choices(BlujayTabTree::FolderMode parent_mode)
{
    Vector<FolderModeChoice> choices;
    if (parent_mode == BlujayTabTree::FolderMode::Default) {
        choices.append({ BlujayTabTree::FolderMode::Default, tr("Normal"), tr("Normal") });
    } else {
        auto parent_label = parent_mode == BlujayTabTree::FolderMode::Private ? tr("Private") : tr("Isolated");
        choices.append({ BlujayTabTree::FolderMode::Default, tr("Inherit (%1)").arg(parent_label), tr("Inherit") });
    }

    if (parent_mode != BlujayTabTree::FolderMode::Private) {
        auto chip = parent_mode == BlujayTabTree::FolderMode::Isolated ? tr("New Isolated") : tr("Isolated");
        choices.append({ BlujayTabTree::FolderMode::Isolated, tr("%1 (Own Cookies)").arg(chip), chip });
    }

    auto private_chip = parent_mode == BlujayTabTree::FolderMode::Private ? tr("New Private") : tr("Private");
    choices.append({ BlujayTabTree::FolderMode::Private, tr("%1 (No History)").arg(private_chip), private_chip });
    return choices;
}

BlujayOverlay::ShelfItemSession BlujayOverlay::shelf_item_session(String const& item_id) const
{
    if (item_id.is_empty() || m_shelf_item_sessions.is_empty())
        return {};

    auto apply_own_session = [&](ShelfItemSession inherited, String const& id) -> ShelfItemSession {
        auto own = m_shelf_item_sessions.get(id);
        if (!own.has_value() || own->mode == BlujayTabTree::FolderMode::Default)
            return inherited;
        if (clamp_child_folder_mode(inherited.mode, own->mode) == BlujayTabTree::FolderMode::Default)
            return inherited;
        return *own;
    };

    auto walk = [&](auto& self, Vector<BookmarkItem> const& items, ShelfItemSession inherited) -> Optional<ShelfItemSession> {
        for (auto const& entry : items) {
            auto current = apply_own_session(inherited, entry.id);
            if (entry.id == item_id)
                return current;
            if (entry.is_folder()) {
                if (auto found = self(self, entry.folder().children, current); found.has_value())
                    return found;
            }
        }
        return {};
    };
    return walk(walk, Application::bookmark_store().root_items(), {}).value_or(ShelfItemSession {});
}

Optional<String> BlujayOverlay::parent_shelf_folder_id_of(StringView item_id) const
{
    if (item_id.is_empty())
        return {};
    auto walk = [&](auto& self, Vector<BookmarkItem> const& items, Optional<String> const& parent_id) -> Optional<Optional<String>> {
        for (auto const& entry : items) {
            if (entry.id == item_id)
                return parent_id;
            if (entry.is_folder()) {
                if (auto found = self(self, entry.folder().children, entry.id); found.has_value())
                    return found;
            }
        }
        return {};
    };
    return walk(walk, Application::bookmark_store().root_items(), {}).value_or(Optional<String> {});
}

void BlujayOverlay::clear_shelf_descendant_isolated_modes(StringView folder_id)
{
    auto item = Application::bookmark_store().find_item_by_id(folder_id);
    if (!item.has_value() || !item->is_folder())
        return;

    auto walk = [&](auto& self, Vector<BookmarkItem> const& children) -> void {
        for (auto const& child : children) {
            if (auto own = m_shelf_item_sessions.get(child.id); own.has_value() && own->mode == BlujayTabTree::FolderMode::Isolated)
                m_shelf_item_sessions.remove(child.id);
            if (child.is_folder())
                self(self, child.folder().children);
        }
    };
    walk(walk, item->folder().children);
}

QString BlujayOverlay::mode_change_toast(QString const& subject, BlujayTabTree::FolderMode target_mode, BlujayTabTree::FolderMode parent_mode, bool erased_history)
{
    if (target_mode == BlujayTabTree::FolderMode::Private)
        return erased_history ? tr("%1 set to Private (erased from history)").arg(subject) : tr("%1 set to Private").arg(subject);
    if (target_mode == BlujayTabTree::FolderMode::Isolated)
        return tr("%1 set to Isolated").arg(subject);
    if (parent_mode == BlujayTabTree::FolderMode::Isolated)
        return tr("%1 now inherits parent Isolated session").arg(subject);
    if (parent_mode == BlujayTabTree::FolderMode::Private)
        return tr("%1 now inherits parent Private session").arg(subject);
    return tr("%1 set to Normal").arg(subject);
}

bool BlujayOverlay::record_shelf_item_session(String const& item_id, BlujayTabTree::FolderMode mode, Optional<String> const& existing_key, Optional<String> const& parent_folder_id)
{
    if (item_id.is_empty() || mode == BlujayTabTree::FolderMode::Default)
        return false;

    auto inherited = parent_folder_id.has_value() ? shelf_item_session(*parent_folder_id) : ShelfItemSession {};
    if (mode == BlujayTabTree::FolderMode::Private) {
        if (parent_folder_id.has_value() && inherited.mode == BlujayTabTree::FolderMode::Private)
            return false;
        m_shelf_item_sessions.set(item_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
        return true;
    }

    auto container_id = (existing_key.has_value() && !existing_key->is_empty())
        ? *existing_key
        : next_isolated_container_id();
    if (parent_folder_id.has_value() && inherited.mode == BlujayTabTree::FolderMode::Isolated && inherited.container_id == container_id)
        return false;
    m_shelf_item_sessions.set(item_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
    return true;
}

void BlujayOverlay::set_shelf_item_mode(String const& item_id, BlujayTabTree::FolderMode mode, bool is_folder)
{
    if (item_id.is_empty())
        return;

    auto parent_id = parent_shelf_folder_id_of(item_id);
    auto parent_effective_mode = parent_id.has_value() ? shelf_item_session(*parent_id).mode : BlujayTabTree::FolderMode::Default;
    if (clamp_child_folder_mode(parent_effective_mode, mode) != mode)
        return;

    if (mode == BlujayTabTree::FolderMode::Default) {
        m_shelf_item_sessions.remove(item_id);
    } else if (mode == BlujayTabTree::FolderMode::Private) {
        m_shelf_item_sessions.set(item_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
        if (is_folder)
            clear_shelf_descendant_isolated_modes(item_id);
    } else {
        auto existing = m_shelf_item_sessions.get(item_id);
        record_shelf_item_session(item_id, mode, existing.has_value() ? existing->container_id : Optional<String> {});
    }
    persist_shelf_state();
    rebuild_rows_keeping_current_item();
    show_toast(mode_change_toast(is_folder ? tr("Shelf folder") : tr("Shelf item"), mode, parent_effective_mode));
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
    if (!is_blank_url(tab->url()))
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
        if (overlay->m_scoped_desk_folder_id.has_value() && !m_tab_tree.has_folder(*overlay->m_scoped_desk_folder_id))
            overlay->set_desk_scope_folder({});
        if (overlay->isVisible())
            overlay->schedule_rows_refresh();
        overlay->update_sharing_pill();
    }
}

void BlujayOverlay::notify_sharing_state_changed()
{
    for (auto* window : desk_windows()) {
        auto* overlay = window->blujay_overlay();
        if (!overlay)
            continue;
        overlay->update_sharing_pill();
        if (overlay->isVisible())
            overlay->schedule_rows_refresh();
    }
}

Vector<Tab*> BlujayOverlay::all_tabs_sharing_display() const
{
    Vector<Tab*> sharing;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (tab && tab->is_loaded() && tab->view().tab_indicator_visible(WebView::TabIndicator::SharingDisplay))
                sharing.append(tab);
        }
    }
    return sharing;
}

void BlujayOverlay::update_sharing_pill()
{
    if (!m_sharing_pill)
        return;

    auto sharing_tabs = all_tabs_sharing_display();
    auto* current = m_window.current_tab();
    if (sharing_tabs.is_empty() || isVisible() || !current) {
        m_sharing_pill->hide_pill();
        return;
    }

    if (sharing_tabs.size() == 1) {
        auto* tab = sharing_tabs[0];
        bool is_current = tab == current;
        auto title = display_title_for_tab(tab);
        auto label = is_current ? tr("Sharing") : tr("Sharing · %1").arg(title);
        auto tooltip = is_current ? tr("This tab is sharing your screen") : tr("Switch to %1").arg(title);
        m_sharing_pill->update_state(label, tr("Stop"), !is_current, tooltip);
    } else {
        auto label = tr("Sharing (%1 tabs)").arg(sharing_tabs.size());
        m_sharing_pill->update_state(label, tr("Stop all"), true, tr("Switch to a sharing tab"));
    }
    m_sharing_pill->show_over(current);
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

    if (m_scoped_desk_folder_id.has_value() && !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        set_desk_scope_folder({});

    auto new_tab_key = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewTabAddress));
    auto new_folder_key = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewFolder));
    auto history_key = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::History));
    auto downloads_key = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::Downloads));
    auto settings_key = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::Settings));
    if (m_history_button)
        m_history_button->setToolTip(tr("History (%1)").arg(history_key));
    if (m_downloads_button)
        m_downloads_button->setToolTip(tr("Downloads (%1)").arg(downloads_key));
    if (m_settings_button)
        m_settings_button->setToolTip(tr("Settings (%1)").arg(settings_key));

    if (!is_switcher && m_scoped_desk_folder_id.has_value()) {
        auto chain = m_tab_tree.folder_ancestors_and_self(*m_scoped_desk_folder_id);
        Vector<PaneHeaderWidget::ScopeCrumb> crumbs;
        crumbs.ensure_capacity(chain.size());
        for (auto id : chain)
            crumbs.append({ .folder_id = id, .title = display_title_for_desk_folder(id) });
        auto folder_title = display_title_for_desk_folder(*m_scoped_desk_folder_id);
        auto mode = scoped_folder_mode();
        m_desk_header->set_scope_path(AK::move(crumbs));
        m_desk_header->set_scope_mode(mode);
        m_desk_header->set_action(tr("Folder"), tr("Create a new subfolder in “%1” (%2)").arg(folder_title, new_folder_key));
        if (m_new_tab_button) {
            m_new_tab_button->setToolTip(mode == BlujayTabTree::FolderMode::Private
                    ? tr("Open a new Private tab in “%1” (%2)").arg(folder_title, new_tab_key)
                    : (mode == BlujayTabTree::FolderMode::Isolated
                              ? tr("Open a new Isolated tab in “%1” (%2)").arg(folder_title, new_tab_key)
                              : tr("Open a new tab in “%1” (%2)").arg(folder_title, new_tab_key)));
        }
    } else {
        m_desk_header->set_scope_path({});
        m_desk_header->set_scope_mode(BlujayTabTree::FolderMode::Default);
        m_desk_header->set_action(tr("Folder"), tr("Create a new folder on the Desk (%1)").arg(new_folder_key));
        if (m_new_tab_button)
            m_new_tab_button->setToolTip(tr("New tab (%1)").arg(new_tab_key));
    }
    m_shelf_header->set_action(tr("Folder"), tr("Create a new folder on the Shelf (%1)").arg(new_folder_key));
    update_shelf_layout();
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

void BlujayOverlay::apply_theme()
{
    if (m_is_applying_theme)
        return;

    Optional<OmarchyThemeColors> omarchy;
#if defined(AK_OS_LINUX)
    omarchy = BlujayOmarchyThemeWatcher::the().colors();
#endif
    // Keep the overlay backdrop, tabs area, and footer in the user's normal theme; only the header band (for Private /
    // Isolated tab and folder scopes) and the inline folder bar (when choosing a folder mode) tint to reflect mode.
    auto colors = resolve_blujay_overlay_colors(
        m_window,
        false,
        Application::settings().appearance(),
        omarchy);
    auto header_tone = active_header_session_tone();
    auto inline_bar_tone = active_inline_folder_session_tone();
    if (m_has_applied_theme && colors == m_colors && header_tone == m_header_tone && inline_bar_tone == m_inline_bar_tone)
        return;

    TemporaryChange applying { m_is_applying_theme, true };
    m_colors = colors;
    m_header_tone = header_tone;
    m_inline_bar_tone = inline_bar_tone;
    m_has_applied_theme = true;

    auto header_surface = resolve_blujay_session_surface_colors(colors, header_tone);
    auto inline_surface = resolve_blujay_session_surface_colors(colors, inline_bar_tone);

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
    m_in_place_edit->setPalette(overlay_palette);
    m_desk_rows->setPalette(overlay_palette);
    m_shelf_rows->setPalette(overlay_palette);

    auto make_field_palette = [&](BlujaySessionSurfaceColors const& surface) {
        auto field_palette = overlay_palette;
        field_palette.setColor(QPalette::Base, surface.field_background);
        field_palette.setColor(QPalette::Text, surface.text);
        field_palette.setColor(QPalette::PlaceholderText, surface.muted_text);
        field_palette.setColor(QPalette::Highlight, surface.selection);
        field_palette.setColor(QPalette::HighlightedText, surface.selection_text);
        return field_palette;
    };
    m_location->setPalette(make_field_palette(header_surface));
    m_inline_edit->setPalette(make_field_palette(inline_surface));

    m_desk_delegate->set_colors(colors);
    m_shelf_delegate->set_colors(colors);
    m_desk_rows->set_colors(colors);
    m_shelf_rows->set_colors(colors);
    m_desk_header->set_colors(colors);
    m_shelf_header->set_colors(colors);
    m_hint->set_colors(colors);

    auto bottom_band_bg = blujay_with_alpha(colors.field_background, colors.is_dark ? 0.28 : 0.42);
    m_top_band->setStyleSheet(QStringLiteral("#BlujayTopBand { background: %1; }").arg(blujay_qss_color(header_surface.band_background)));
    m_bottom_band->setStyleSheet(QStringLiteral("#BlujayBottomBand { background: %1; }").arg(blujay_qss_color(bottom_band_bg)));

    auto divider_style = QStringLiteral("background: %1;").arg(blujay_qss_color(blujay_with_alpha(colors.guide, 0.28)));
    m_top_divider->setStyleSheet(QStringLiteral("background: %1;").arg(blujay_qss_color(header_surface.divider)));
    m_bottom_divider->setStyleSheet(divider_style);
    m_center_divider->setStyleSheet(QStringLiteral("background: %1;").arg(blujay_qss_color(blujay_with_alpha(colors.guide, 0.22))));
    if (m_footer_divider)
        m_footer_divider->setStyleSheet(divider_style);

    auto nav_icon_color = header_surface.text.isValid() ? header_surface.text : palette().color(QPalette::ButtonText);
    auto nav_disabled_icon_color = header_surface.muted_text.isValid()
        ? blujay_with_alpha(header_surface.muted_text, 0.55)
        : palette().color(QPalette::Disabled, QPalette::ButtonText);
    if (m_back_button)
        m_back_button->setIcon(create_chrome_icon(ChromeIcon::Back, nav_icon_color, nav_disabled_icon_color, TOOLBAR_ICON_SIZE));
    if (m_forward_button)
        m_forward_button->setIcon(create_chrome_icon(ChromeIcon::Forward, nav_icon_color, nav_disabled_icon_color, TOOLBAR_ICON_SIZE));
    if (m_reload_button)
        m_reload_button->setIcon(create_chrome_icon(ChromeIcon::Reload, nav_icon_color, nav_disabled_icon_color, TOOLBAR_ICON_SIZE));
    if (m_new_tab_button)
        m_new_tab_button->setIcon(create_chrome_icon(ChromeIcon::NewTab, nav_icon_color, nav_disabled_icon_color, TOOLBAR_ICON_SIZE));

    auto footer_icon_color = colors.muted_text.isValid() ? colors.muted_text : palette().color(QPalette::ButtonText);
    if (m_history_button)
        m_history_button->setIcon(create_history_chrome_icon(footer_icon_color));
    if (m_downloads_button)
        m_downloads_button->setIcon(create_chrome_icon(ChromeIcon::Download, footer_icon_color));
    if (m_settings_button)
        m_settings_button->setIcon(create_chrome_icon(ChromeIcon::SiteSettings, footer_icon_color));

    auto scrollbar_thumb = blujay_with_alpha(colors.muted_text, 0.42);
    auto scrollbar_thumb_hover = blujay_with_alpha(colors.muted_text, 0.72);
    auto inline_label_color = inline_bar_tone == BlujaySessionTone::Normal ? inline_surface.muted_text : inline_surface.text;

    auto header_style = QStringLiteral(R"(
        #BlujayLocation { font-size: 19px; padding: 9px 14px; border-radius: 11px;
                          border: 2px solid %1; background: %2; color: %3;
                          selection-background-color: %4; selection-color: %5; }
        #BlujayLocation:focus { border-color: %6; }
        #BlujayNavButton { padding: 0; border-radius: 9px; color: %3; background: transparent; border: none; }
        #BlujayNavButton:hover { background: %8; }
        #BlujayNavButton:disabled { color: %7; }
    )")
                            .arg(blujay_qss_color(header_surface.field_border), blujay_qss_color(header_surface.field_background), blujay_qss_color(header_surface.text),
                                blujay_qss_color(header_surface.selection), blujay_qss_color(header_surface.selection_text), blujay_qss_color(header_surface.accent),
                                blujay_qss_color(header_surface.muted_text), blujay_qss_color(header_surface.hover));

    auto inline_bar_style = QStringLiteral(R"(
        #BlujayInlineEditBar { background: %1; border: 1px solid %2; border-radius: 9px; }
        #BlujayInlineEditLabel { font-size: 12px; font-weight: 600; color: %3; }
        #BlujayInlineEdit { font-size: 13px; padding: 4px 8px; border-radius: 6px;
                            border: 1.5px solid %4; background: %5; color: %6;
                            selection-background-color: %7; selection-color: %8; }
    )")
                                .arg(blujay_qss_color(inline_surface.bar_background), blujay_qss_color(inline_surface.border), blujay_qss_color(inline_label_color),
                                    blujay_qss_color(inline_surface.accent), blujay_qss_color(inline_surface.field_background), blujay_qss_color(inline_surface.text),
                                    blujay_qss_color(inline_surface.selection), blujay_qss_color(inline_surface.selection_text));

    auto inline_chip_style = QStringLiteral(R"(
        #BlujayModeChip { font-size: 11px; font-weight: 600; padding: 4px 10px; border-radius: 9px;
                          border: 1px solid %1; background: transparent; color: %2; }
        #BlujayModeChip:hover { background: %3; color: %4; }
        #BlujayModeChip:checked { background: %5; color: %6; border-color: %7; }
    )")
                                 .arg(blujay_qss_color(inline_surface.border), blujay_qss_color(inline_surface.muted_text), blujay_qss_color(inline_surface.hover),
                                     blujay_qss_color(inline_surface.text), blujay_qss_color(inline_surface.chip_background), blujay_qss_color(inline_surface.chip_text),
                                     blujay_qss_color(inline_surface.accent));

    auto overlay_style = QStringLiteral(R"(
        #BlujayRows { font-size: 14px; border: none; background: transparent; outline: none; color: %1; }
        #BlujayFooterButton { font-size: 12px; font-weight: 600; padding: 0; border-radius: 7px; color: %2; background: transparent; border: none; }
        #BlujayFooterButton:hover, #BlujayFooterButton:checked { background: %3; color: %1; }
        #BlujayInPlaceEdit { font-size: 13.5px; font-weight: 600; padding: 0 8px; border-radius: 6px;
                             border: 1.5px solid %4; background: %5; color: %1;
                             selection-background-color: %6; selection-color: %7; }
        #BlujayInPlaceEdit[scopeEdit="true"] { font-size: 16px; }
        #BlujayInPlaceEdit[addressEdit="true"] { font-size: 12.5px; font-weight: 400; }
    )")
                             .arg(blujay_qss_color(colors.text), blujay_qss_color(colors.muted_text), blujay_qss_color(colors.hover),
                                 blujay_qss_color(colors.accent), blujay_qss_color(colors.field_background),
                                 blujay_qss_color(colors.selection), blujay_qss_color(colors.selection_text));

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
                               .arg(blujay_qss_color(scrollbar_thumb), blujay_qss_color(scrollbar_thumb_hover), blujay_qss_color(colors.accent));

    setStyleSheet(header_style + inline_bar_style + inline_chip_style + overlay_style + scrollbar_style);
    m_toast.apply_theme(colors);
    if (m_new_tab_tip)
        m_new_tab_tip->set_colors(colors);
    if (m_extension_popover)
        m_extension_popover->update_chrome_style(m_window.palette());
    update_extension_actions();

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

void BlujayOverlay::open(Mode mode, Focus focus, BlujayTabTree::FolderMode new_tab_mode)
{
    if (m_scoped_desk_folder_id.has_value() && !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        m_scoped_desk_folder_id.clear();
    if (mode == Mode::NewTab && new_tab_mode == BlujayTabTree::FolderMode::Isolated && is_in_private_scope()) {
        show_toast(tr("Private folders only hold Private tabs"));
        return;
    }

    dismiss_extension_popover();
    bool const was_first_run = !Application::settings().first_run_complete();
    if (was_first_run)
        (void)Application::settings().complete_first_run();
    dismiss_new_tab_tip();
    stop_overlay_animations();
    m_shelf_layout_initialized = false;
    if (auto* trail = m_window.blujay_history_trail())
        trail->hide();
    cancel_inline_edit();
    clear_pending_pasted_link();
    reset_shelf_number_scope(false);
    m_mode = mode;
    m_pending_new_tab_mode = (mode == Mode::NewTab) ? new_tab_mode : BlujayTabTree::FolderMode::Default;
    m_active_pane = Pane::Desk;
    m_shelf_temp_expanded = false;
    m_edit_target_tab = nullptr;
    m_selection_manually_moved_for_query = false;
    m_last_hover_global_pos = QCursor::pos();
    m_is_editing = mode == Mode::NewTab || (mode == Mode::CurrentTab && focus == Focus::Address);
    setGeometry(m_window.rect());
    if (!isVisible())
        attach_to_tab_under_overlay(m_window.current_tab());

    apply_theme();

    m_filled_address = mode == Mode::CurrentTab ? address_of(m_tab_under_overlay) : QString {};
    m_location->setText(m_filled_address);
    update_location_placeholder();
    m_desk_delegate->set_active_pane(true);
    m_shelf_delegate->set_active_pane(false);
    update_navigation_buttons();
    update_extension_actions();
    update_hint();
    rebuild_rows();

    show();
    raise();
    update_sharing_pill();
    m_backdrop.sync_theme(m_colors.is_dark);
    sync_backdrop_to_selection();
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
        if (was_first_run && m_mode != Mode::Switcher)
            show_new_tab_tip();
    }
}

void BlujayOverlay::show_new_tab_tip()
{
    if (!m_new_tab_tip || !m_new_tab_button)
        return;
    m_new_tab_tip->set_key(qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewTabAddress)));
    if (layout())
        layout()->activate();
    reposition_new_tab_tip();
    m_new_tab_tip->show();
    m_new_tab_tip->raise();
    QTimer::singleShot(0, this, [this] {
        if (m_new_tab_tip && m_new_tab_tip->isVisible())
            reposition_new_tab_tip();
    });
}

void BlujayOverlay::reposition_new_tab_tip()
{
    if (!m_new_tab_tip || !m_new_tab_button || !isVisible())
        return;
    auto top_left = m_new_tab_button->mapTo(this, QPoint(0, 0));
    QRect anchor_rect(top_left, m_new_tab_button->size());
    if (anchor_rect.isEmpty())
        return;
    m_new_tab_tip->position_below(anchor_rect, size());
}

void BlujayOverlay::dismiss_new_tab_tip()
{
    if (m_new_tab_tip)
        m_new_tab_tip->hide();
}

void BlujayOverlay::start_editing(Mode mode, bool keep_address, BlujayTabTree::FolderMode new_tab_mode)
{
    dismiss_new_tab_tip();
    if (mode == Mode::NewTab && new_tab_mode == BlujayTabTree::FolderMode::Isolated && is_in_private_scope()) {
        show_toast(tr("Private folders only hold Private tabs"));
        return;
    }
    cancel_inline_edit();
    clear_pending_pasted_link();
    reset_shelf_number_scope(false);
    m_mode = mode;
    m_pending_new_tab_mode = (mode == Mode::NewTab) ? new_tab_mode : BlujayTabTree::FolderMode::Default;
    m_is_editing = true;
    m_selection_manually_moved_for_query = false;
    m_edit_target_tab = keep_address ? selected_tab() : nullptr;
    m_filled_address = keep_address ? (active_list()->currentItem() ? selected_row_url() : address_of(m_tab_under_overlay)) : QString {};
    apply_theme();
    m_location->setText(m_filled_address);
    update_location_placeholder();
    update_navigation_buttons();
    update_extension_actions();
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

void BlujayOverlay::did_focus_location()
{
    dismiss_new_tab_tip();
    if (m_is_editing)
        return;
    cancel_inline_edit();
    reset_shelf_number_scope(false);
    if (m_mode == Mode::Switcher) {
        m_mode = Mode::CurrentTab;
        update_navigation_buttons();
    }
    m_edit_target_tab = selected_tab();
    m_is_editing = true;
    apply_theme();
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
    update_location_placeholder();
    m_location->deselect();
    update_navigation_buttons();
    update_extension_actions();
    update_hint();
    rebuild_rows();
    if (target_tab) {
        set_active_pane(Pane::Desk, false);
        select_desk_tab(target_tab);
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
    auto now = UnixDateTime::now();
    // The tab being left was in use until now, which may be long after it was activated.
    if (!m_activation_history.is_empty() && m_activation_history.first())
        m_activation_history.first()->set_last_used(now);
    if (tab)
        tab->set_last_used(now);
    schedule_persist_last_used();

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
    Vector<Tab*> recent_tabs;
    for (auto const& recent : m_recent_tabs) {
        if (recent && is_live_desk_tab(recent))
            recent_tabs.append(recent);
    }

    // Tabs that weren't activated since launch, such as restored ones, go in by when they were last used. Those with no
    // known time stay last, in window order.
    struct OtherTab {
        Tab* tab { nullptr };
        Optional<UnixDateTime> last_used;
        size_t original_index { 0 };
    };
    Vector<OtherTab> other_tabs;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            if (auto* tab = window->tab_at(i); tab && !recent_tabs.contains_slow(tab))
                other_tabs.append({ tab, tab->last_used(), other_tabs.size() });
        }
    }
    quick_sort(other_tabs, [](OtherTab const& a, OtherTab const& b) {
        if (a.last_used != b.last_used)
            return a.last_used.has_value() && (!b.last_used.has_value() || *a.last_used > *b.last_used);
        return a.original_index < b.original_index;
    });

    Vector<Tab*> tabs;
    tabs.ensure_capacity(recent_tabs.size() + other_tabs.size());
    size_t next_other = 0;
    for (auto* recent : recent_tabs) {
        auto recent_last_used = effective_last_used(*recent);
        while (next_other < other_tabs.size() && recent_last_used.has_value()
            && other_tabs[next_other].last_used.has_value() && *other_tabs[next_other].last_used > *recent_last_used) {
            tabs.append(other_tabs[next_other++].tab);
        }
        tabs.append(recent);
    }
    for (; next_other < other_tabs.size(); ++next_other)
        tabs.append(other_tabs[next_other].tab);
    return tabs;
}

Optional<UnixDateTime> BlujayOverlay::effective_last_used(Tab const& tab) const
{
    // A tab on screen is in use right now, however long ago it was activated.
    if (auto* window = tab.browser_window(); window && window->current_tab() == &tab)
        return UnixDateTime::now();
    return tab.last_used();
}

BlujayOverlay::DeskAge BlujayOverlay::desk_age_for(Optional<UnixDateTime> last_used, QDate today)
{
    if (!last_used.has_value())
        return DeskAge::Earlier;
    auto days = QDateTime::fromSecsSinceEpoch(last_used->seconds_since_epoch()).date().daysTo(today);
    if (days <= 0)
        return DeskAge::Today;
    if (days == 1)
        return DeskAge::Yesterday;
    if (days < 7)
        return DeskAge::PastWeek;
    if (days < 30)
        return DeskAge::PastMonth;
    return DeskAge::Earlier;
}

void BlujayOverlay::load_last_used()
{
    if (m_shared.last_used_is_loaded)
        return;
    m_shared.last_used_is_loaded = true;
    auto path = last_used_persistence_path();
    if (path.is_empty())
        return;
    auto json = WebView::read_json_file(path);
    if (json.is_error() || json.value().get_integer<i64>("version"sv) != 1)
        return;
    if (auto last_used = json.value().get_object("last_used"sv); last_used.has_value()) {
        last_used->for_each_member([&](String const& key, JsonValue const& value) {
            auto id = key.to_number<i64>();
            auto seconds = value.get_integer<i64>();
            if (id.has_value() && seconds.has_value())
                m_shared.saved_last_used.set(*id, *seconds);
        });
    }
}

void BlujayOverlay::schedule_persist_last_used()
{
    if (!shares_desk() || m_window.is_private() == WebView::IsPrivate::Yes || !m_window.session().is_persistent())
        return;
    if (m_shared.last_used_persist_is_pending)
        return;
    m_shared.last_used_persist_is_pending = true;
    static constexpr int PERSIST_DELAY_MS = 1000;
    // NB: The application is the context, as this window may close before the timer fires.
    QTimer::singleShot(PERSIST_DELAY_MS, qApp, [weak_this = QPointer<BlujayOverlay> { this }] {
        shared_desk_state().last_used_persist_is_pending = false;
        if (weak_this)
            weak_this->persist_last_used();
        else if (auto* window = Application::the().active_window_if_any(); window && window->blujay_overlay())
            window->blujay_overlay()->schedule_persist_last_used();
    });
}

void BlujayOverlay::persist_last_used()
{
    auto path = last_used_persistence_path();
    if (path.is_empty())
        return;
    load_last_used();

    HashTable<i64> live_ids;
    for (auto* window : desk_windows()) {
        for (int i = 0; i < window->tab_count(); ++i) {
            auto* tab = window->tab_at(i);
            if (!tab || tab->is_private() == WebView::IsPrivate::Yes)
                continue;
            auto id = tab->session_tab_id();
            if (!id.has_value())
                continue;
            live_ids.set(*id);
            if (auto last_used = effective_last_used(*tab); last_used.has_value())
                m_shared.saved_last_used.set(*id, last_used->seconds_since_epoch());
        }
    }

    // Closed tabs keep their time for a while, as they can come back from an undo or a crash recovery.
    static constexpr i64 CLOSED_TAB_RETENTION_SECONDS = 30 * 24 * 60 * 60;
    auto oldest_to_keep = UnixDateTime::now().seconds_since_epoch() - CLOSED_TAB_RETENTION_SECONDS;
    m_shared.saved_last_used.remove_all_matching([&](i64 id, i64 seconds) {
        return !live_ids.contains(id) && seconds < oldest_to_keep;
    });

    JsonObject last_used;
    for (auto const& [id, seconds] : m_shared.saved_last_used)
        last_used.set(String::number(id), seconds);
    JsonObject root;
    root.set("version"sv, 1);
    root.set("last_used"sv, AK::move(last_used));
    if (auto result = WebView::write_json_file(path, root); result.is_error())
        dbgln("Unable to persist when Blujay tabs were last used: {}", result.error());
}

Vector<void*> BlujayOverlay::tabs_by_recency_raw()
{
    auto recent = tabs_by_recency();
    Vector<void*> raw;
    raw.ensure_capacity(recent.size());
    for (auto* tab : recent)
        raw.append(tab);
    return raw;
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
        hints.append({ mod_close, tr("Close") });
        hints.append({ tr("Esc"), tr("Cancel") });
    } else if (m_is_editing) {
        hints.append({ QStringLiteral("↵"), tr("Go") });
        hints.append({ mod_enter, tr("New tab") });
        hints.append({ tr("Tab"), tr("Desk ⇄ Shelf") });
        hints.append({ QStringLiteral("↑↓"), tr("Select") });
        hints.append({ tr("Esc"), tr("Commands") });
    } else if (m_shelf_number_scope.is_active()) {
        hints.append({ QStringLiteral("1–9"), tr("Open") });
        if (m_shelf_number_scope.held_ctrl) {
#if defined(AK_OS_MACOS)
            hints.append({ tr("Release ⌘"), tr("Reset") });
#else
            hints.append({ tr("Release Ctrl"), tr("Reset") });
#endif
        } else {
            hints.append({ tr("Esc"), tr("Reset") });
        }
    } else if (m_active_pane == Pane::Shelf) {
        auto nav_out = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateOut));
        auto nav_in = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateIn));
        auto nav_pair = (nav_out == QStringLiteral("←") && nav_in == QStringLiteral("→"))
            ? QStringLiteral("←→")
            : QStringLiteral("%1 / %2").arg(nav_out, nav_in);
        hints.append({ tr("Tab"), tr("Desk") });
        hints.append({ QStringLiteral("↵"), tr("Open") });
        hints.append({ nav_pair, tr("Collapse / Expand") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewFolder)), tr("New folder") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::RenameItem)), tr("Rename") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::CloseTab)), tr("Remove") });
        if (!m_undo_stack.is_empty())
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::Undo)), tr("Undo") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewTabAddress)), tr("Search") });
        if (m_command_mode)
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::ToggleCommandMode)), tr("Normal Mode") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::ShowShortcuts)), tr("Keys") });
    } else {
        hints.append({ tr("Tab"), tr("Shelf") });
        if (m_scoped_desk_folder_id.has_value()) {
            auto has_parent = m_tab_tree.parent_folder_of(*m_scoped_desk_folder_id).has_value();
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateOut)), has_parent ? tr("Up") : tr("All tabs") });
        }
        auto nav_in_action = desk_navigate_in_action();
        if (nav_in_action == DeskNavigateInAction::Expand)
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateIn)), tr("Expand") });
        else if (nav_in_action == DeskNavigateInAction::StepIn)
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateIn)), tr("Step in") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::SaveToShelf)), tr("Save to Shelf") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::CloseTab)), tr("Close") });
        if (!m_undo_stack.is_empty())
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::Undo)), tr("Undo") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NewTabAddress)), tr("Search") });
        if (m_command_mode)
            hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::ToggleCommandMode)), tr("Normal Mode") });
        hints.append({ qstring_from_ak_string(blujay_key_label_for(BlujayCommand::ShowShortcuts)), tr("Keys") });
    }
    m_hint->set_hints(AK::move(hints));
}

void BlujayOverlay::close()
{
    if (!isVisible())
        return;
    dismiss_new_tab_tip();
    stop_overlay_animations();
    m_shelf_layout_initialized = false;
    dismiss_extension_popover();
    if (m_context_menu)
        m_context_menu->close();
    cancel_inline_edit();
    clear_pending_pasted_link();
    reset_shelf_number_scope(false);
    m_shelf_temp_expanded = false;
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
    update_sharing_pill();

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

static bool is_text_field_focused()
{
    auto* focused = QApplication::focusWidget();
    if (!focused)
        return false;
    // A page takes input methods only while a field that can be edited has focus in it.
    if (auto* view = as_if<WebContentView>(focused))
        return view->input_method_state().is_enabled;
    return qobject_cast<QLineEdit*>(focused)
        || focused->inherits("QTextEdit")
        || focused->inherits("QPlainTextEdit")
        || focused->inherits("QAbstractSpinBox");
}

bool BlujayOverlay::is_command_mode_active() const
{
    return m_command_mode && !is_text_field_focused();
}

void BlujayOverlay::toggle_command_mode()
{
    m_command_mode = !m_command_mode;
    if (!m_command_mode && m_shelf_number_scope.is_active())
        reset_shelf_number_scope(isVisible());
    if (isVisible())
        update_hint();
    show_toast(m_command_mode ? tr("Command Mode") : tr("Normal Mode"));
    for (auto* window : desk_windows()) {
        if (window == &m_window)
            continue;
        if (auto* overlay = window->blujay_overlay(); overlay && overlay->isVisible())
            overlay->update_hint();
    }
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

void BlujayOverlay::did_create_tab(Tab& tab)
{
    if (m_is_restoring_undo)
        return;
    if (!m_scoped_desk_folder_id.has_value() || !m_tab_tree.has_folder(*m_scoped_desk_folder_id))
        return;
    // Never attach a non-private tab inside a Private folder (Private monotonicity).
    if (m_tab_tree.is_folder_private(*m_scoped_desk_folder_id) && tab.is_private() != WebView::IsPrivate::Yes)
        return;
    if (!m_tab_tree.parent_of(&tab) && !m_tab_tree.folder_of(&tab).has_value()) {
        m_tab_tree.add_to_folder(&tab, *m_scoped_desk_folder_id, BlujayTabTree::InsertPosition::First);
        schedule_persist_tab_tree();
    }
    notify_desk_changed();
}

void BlujayOverlay::did_open_background_tab(Tab& tab, Tab* source_tab)
{
    m_recent_tabs.remove_all_matching([&](auto const& recent) { return !recent || recent == &tab; });
    m_recent_tabs.insert(min(static_cast<size_t>(1), m_recent_tabs.size()), QPointer<Tab> { &tab });
    schedule_persist_last_used();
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

void BlujayOverlay::did_reopen_tab(Tab& tab, URL::URL const& url, Optional<SessionTabId> closed_tab_id)
{
    if (closed_tab_id.has_value())
        forget_closed_tab_session(*closed_tab_id);

    BlujayClosedTabRef target { .url = url, .session_tab_id = closed_tab_id };

    auto remove_matching_closed_parent = [&]() {
        Vector<Optional<BlujayClosedTabRef>> parent_candidates;
        parent_candidates.ensure_capacity(m_closed_tab_parents.size());
        for (auto const& parent_entry : m_closed_tab_parents)
            parent_candidates.append(BlujayClosedTabRef { .url = parent_entry.url, .session_tab_id = parent_entry.session_tab_id });
        if (auto match = match_closed_tab_ref_newest_first(parent_candidates.span(), target); match.has_value())
            m_closed_tab_parents.remove(*match);
    };

    Vector<Optional<BlujayClosedTabRef>> undo_candidates;
    undo_candidates.ensure_capacity(m_undo_stack.size());
    for (auto const& undo_item : m_undo_stack) {
        auto const* closed = undo_item.get_pointer<UndoClosedTabs>();
        if (closed && closed->tabs.size() == 1)
            undo_candidates.append(BlujayClosedTabRef { .url = closed->tabs[0].url, .session_tab_id = closed->tabs[0].session_tab_id });
        else
            undo_candidates.append({});
    }

    if (auto match = match_closed_tab_ref_newest_first(undo_candidates.span(), target); match.has_value()) {
        auto entry = AK::move(m_undo_stack[*match].get<UndoClosedTabs>());
        m_undo_stack.remove(*match);
        auto const& snapshot = entry.tabs[0];
        if (snapshot.session_tab_id.has_value())
            forget_closed_tab_session(*snapshot.session_tab_id);

        Optional<BlujayTabTree::DeskFolderId> restored_folder_id;
        HashMap<BlujayTabTree::DeskFolderId, BlujayTabTree::DeskFolderId> remapped_folder_ids;
        if (entry.external_parent_tab && is_live_desk_tab(entry.external_parent_tab)) {
            did_open_child_tab(tab, *entry.external_parent_tab);
        } else if (entry.existing_folder_id.has_value() && m_tab_tree.has_folder(*entry.existing_folder_id)) {
            m_tab_tree.add_to_folder(&tab, *entry.existing_folder_id, BlujayTabTree::InsertPosition::First);
        } else if (!entry.folders.is_empty()) {
            Vector<Tab*> restored_tabs;
            restored_tabs.append(&tab);
            restored_folder_id = restore_dissolved_folders_for_undo(entry, restored_tabs, remapped_folder_ids);
        } else if (entry.folder_title.has_value()) {
            void* root_ptr = &tab;
            restored_folder_id = m_tab_tree.create_folder(*entry.folder_title, { &root_ptr, 1 }, entry.folder_collapsed, entry.folder_mode, entry.session_key);
        }

        if (restored_folder_id.has_value()) {
            if (entry.was_scoped)
                set_desk_scope_folder(*restored_folder_id);
            if (entry.original_folder_id.has_value() && !remapped_folder_ids.contains(*entry.original_folder_id))
                remapped_folder_ids.set(*entry.original_folder_id, *restored_folder_id);
            remap_undo_stack_folder_ids(remapped_folder_ids);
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
        remove_matching_closed_parent();
        return;
    }

    Vector<Optional<BlujayClosedTabRef>> parent_candidates;
    parent_candidates.ensure_capacity(m_closed_tab_parents.size());
    for (auto const& parent_entry : m_closed_tab_parents)
        parent_candidates.append(BlujayClosedTabRef { .url = parent_entry.url, .session_tab_id = parent_entry.session_tab_id });
    if (auto match = match_closed_tab_ref_newest_first(parent_candidates.span(), target); match.has_value()) {
        auto parent = m_closed_tab_parents[*match].parent;
        m_closed_tab_parents.remove(*match);
        if (parent && is_live_desk_tab(parent))
            did_open_child_tab(tab, *parent);
    }
}

void BlujayOverlay::did_close_tab(Tab& tab)
{
    if (isVisible() && m_mode != Mode::Switcher && !SystemAppearance::prefers_reduced_motion()) {
        if (!m_pending_desk_removal_snapshot.has_value()) {
            if (auto folder_id = m_tab_tree.folder_of(&tab); folder_id.has_value()
                && m_tab_tree.folder_tabs_leaves_first(*folder_id).size() <= 1) {
                if (int folder_row = find_desk_folder_row(*folder_id); folder_row >= 0)
                    prepare_desk_row_removal(folder_row, m_desk_rows->last_descendant_row(folder_row));
            }
            if (!m_pending_desk_removal_snapshot.has_value()) {
                if (int row = find_desk_tab_row(&tab); row >= 0)
                    prepare_desk_row_removal(row, row);
            }
        }
        if (m_pending_desk_removal_snapshot.has_value())
            m_pending_desk_removal_ready = true;
    }

    m_backdrop.forget_tab(&tab);
    bool const is_private_tab = tab.is_private() == WebView::IsPrivate::Yes;
    bool const suppress_undo = m_suppress_single_tab_undo_capture || m_shared.is_deduplicating_tabs;
    if (!m_shared.is_deduplicating_tabs && !is_private_tab) {
        if (auto session_tab_id = tab.session_tab_id(); session_tab_id.has_value()) {
            if (auto const& key = tab.session_key(); key.has_value() && !key->is_empty())
                record_closed_tab_session(*session_tab_id, *key);
        }
        if (auto* parent = parent_tab_of(&tab); parent && !is_blank_url(tab.url())) {
            m_closed_tab_parents.append({ .url = tab.url(), .session_tab_id = tab.session_tab_id(), .parent = parent });
            if (m_closed_tab_parents.size() > MAX_CLOSED_TAB_PARENTS)
                m_closed_tab_parents.remove(0);
        }
    }

    if (!suppress_undo && is_private_tab) {
        if (isVisible())
            show_toast(tr("Closed Private tab"));
    }

    if (!suppress_undo && !is_private_tab) {
        auto existing_folder = m_tab_tree.folder_of(&tab);
        auto direct_children = m_tab_tree.direct_children(&tab);
        auto custom_title = m_tab_tree.custom_title(&tab);
        if (!is_blank_url(tab.url()) || existing_folder.has_value() || !direct_children.is_empty() || custom_title.has_value()) {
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
                capture_dissolving_folder_metadata_for_undo(undo_entry, *existing_folder, 0, all_window_tabs());
            }

            auto history = capture_tab_history_for_undo(tab);

            bool was_active = (m_tab_under_overlay == &tab)
                || (m_window.current_tab() == &tab)
                || (m_activation_history.size() >= 2 && m_activation_history[1] == &tab && m_activation_history[0] == m_window.current_tab());

            if (was_active) {
                undo_entry.recency_index = 0;
            } else {
                // NB: The tab already left its window, so it isn't among these.
                size_t rank = 0;
                for (auto* other : tabs_by_recency()) {
                    auto other_last_used = effective_last_used(*other);
                    if (other == &tab || !other_last_used.has_value() || (tab.last_used().has_value() && *other_last_used < *tab.last_used()))
                        continue;
                    ++rank;
                }
                undo_entry.recency_index = rank;
            }

            undo_entry.tabs.append({
                .url = tab.url(),
                .session_tab_id = tab.session_tab_id(),
                .history = AK::move(history),
                .custom_title = AK::move(custom_title),
                .is_collapsed = m_tab_tree.is_collapsed(&tab),
                .was_active = was_active,
                .parent_snapshot_index = {},
                .folder_snapshot_index = undo_entry.folders.is_empty() ? Optional<size_t> {} : Optional<size_t> { undo_entry.folders.size() - 1 },
                .session_key = tab.session_key(),
                .last_used = tab.last_used(),
            });
            push_undo_entry(AK::move(undo_entry));
            if (isVisible())
                show_toast(tr("Closed tab — press U to undo"));
        }
    }

    if (m_inline_edit_tab == &tab)
        cancel_inline_edit();
    if (m_extension_popover && tab.is_loaded() && m_extension_popover->owner_view_id() == tab.view().view_id())
        dismiss_extension_popover();
    finish_removing_tab_from_desk(tab);
}

void BlujayOverlay::did_detach_tab(Tab& tab)
{
    finish_removing_tab_from_desk(tab);
}

void BlujayOverlay::finish_removing_tab_from_desk(Tab& tab)
{
    auto scope_ancestors = m_scoped_desk_folder_id.has_value()
        ? m_tab_tree.folder_ancestors_and_self(*m_scoped_desk_folder_id)
        : Vector<BlujayTabTree::DeskFolderId> {};

    m_tab_tree.remove(&tab);
    if (m_scoped_desk_folder_id.has_value() && !m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
        Optional<BlujayTabTree::DeskFolderId> surviving;
        for (size_t i = scope_ancestors.size(); i > 0; --i) {
            if (m_tab_tree.has_folder(scope_ancestors[i - 1])) {
                surviving = scope_ancestors[i - 1];
                break;
            }
        }
        set_desk_scope_folder(surviving);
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
    m_backdrop.forget_tab(&old_tab);
    m_tab_tree.replace(&old_tab, &new_tab);
    new_tab.set_last_used(old_tab.last_used());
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
    m_ephemeral_promoted_folders.remove_all_matching([&](auto const& ephemeral) {
        if (ephemeral.original_root == &old_tab || ephemeral.original_parent_tab == &old_tab)
            return true;
        for (auto const& child : ephemeral.original_direct_children) {
            if (child == &old_tab)
                return true;
        }
        return false;
    });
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
            [](auto&) { });
    }
    if (isVisible())
        schedule_rows_refresh();
    notify_desk_changed();
    if (!new_tab.is_loaded() && !is_blank_url(new_tab.url()))
        schedule_deduplicate_unloaded_tabs();
}

void BlujayOverlay::did_change_tab_url(Tab& tab)
{
    if (!is_blank_url(tab.url()))
        schedule_deduplicate_unloaded_tabs();
    if (tab.is_loaded() && tab.view().tab_indicator_visible(WebView::TabIndicator::SharingDisplay))
        notify_sharing_state_changed();
}

Vector<void*> BlujayOverlay::find_unloaded_duplicate_tabs(ReadonlySpan<DedupTabCandidate> tabs_by_recency)
{
    struct DedupKey {
        String serialized_url;
        bool is_private { false };
        Optional<String> session_key;
        Optional<BlujayTabTree::DeskFolderId> folder_id;

        bool operator==(DedupKey const&) const = default;
    };
    struct DedupKeyTraits : public DefaultTraits<DedupKey> {
        static unsigned hash(DedupKey const& key)
        {
            unsigned h = key.serialized_url.hash();
            h = pair_int_hash(h, key.is_private ? 1u : 0u);
            h = pair_int_hash(h, key.session_key.has_value() ? key.session_key->hash() : 0u);
            h = pair_int_hash(h, key.folder_id.has_value() ? u64_hash(*key.folder_id) : 0u);
            return h;
        }
    };

    HashTable<DedupKey, DedupKeyTraits> seen;
    Vector<void*> to_remove;
    for (auto const& candidate : tabs_by_recency) {
        if (!candidate.tab || candidate.is_blank || candidate.serialized_url.is_empty())
            continue;
        DedupKey key {
            .serialized_url = candidate.serialized_url,
            .is_private = candidate.is_private == WebView::IsPrivate::Yes,
            .session_key = candidate.session_key,
            .folder_id = candidate.folder_id,
        };
        if (seen.set(AK::move(key)) == AK::HashSetResult::InsertedNewEntry)
            continue;
        if (candidate.is_loaded
            || candidate.is_pending_first_load
            || candidate.is_current_in_window
            || candidate.is_pinned
            || candidate.has_children
            || candidate.has_custom_title
            || candidate.is_being_edited) {
            continue;
        }
        to_remove.append(candidate.tab);
    }
    return to_remove;
}

void BlujayOverlay::schedule_deduplicate_unloaded_tabs()
{
    if (m_deduplicate_tabs_is_pending || m_shared.is_deduplicating_tabs || m_is_restoring_undo)
        return;
    m_deduplicate_tabs_is_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_deduplicate_tabs_is_pending = false;
        deduplicate_unloaded_tabs();
    });
}

void BlujayOverlay::deduplicate_unloaded_tabs()
{
    if (m_shared.is_deduplicating_tabs || m_is_restoring_undo || m_window.is_closing())
        return;

    auto ordered_tabs = tabs_by_recency();
    if (ordered_tabs.size() < 2)
        return;

    auto windows = desk_windows();
    Vector<DedupTabCandidate> candidates;
    candidates.ensure_capacity(ordered_tabs.size());
    for (auto* tab : ordered_tabs) {
        if (!tab)
            continue;
        auto* owner = tab->browser_window();
        if (!owner || owner->is_closing())
            continue;
        auto url = tab->url();
        bool is_editing = false;
        for (auto* window : windows) {
            if (auto* overlay = window->blujay_overlay(); overlay && overlay->m_inline_edit_tab == tab) {
                is_editing = true;
                break;
            }
        }
        candidates.append({
            .tab = tab,
            .serialized_url = url.serialize(),
            .is_blank = is_blank_url(url),
            .is_loaded = tab->is_loaded(),
            .is_pending_first_load = tab->is_pending_first_load(),
            .is_current_in_window = owner->current_tab() == tab,
            .is_pinned = tab->is_pinned(),
            .has_children = !m_tab_tree.direct_children(tab).is_empty(),
            .has_custom_title = m_tab_tree.custom_title(tab).has_value(),
            .is_being_edited = is_editing,
            .is_private = tab->is_private(),
            .session_key = tab->session_key(),
            .folder_id = m_tab_tree.folder_of(tab),
        });
    }

    auto raw_duplicates = find_unloaded_duplicate_tabs(candidates);
    if (raw_duplicates.is_empty())
        return;

    Vector<QPointer<Tab>> duplicates;
    duplicates.ensure_capacity(raw_duplicates.size());
    for (auto* raw : raw_duplicates)
        duplicates.append(static_cast<Tab*>(raw));

    TemporaryChange deduplicating { m_shared.is_deduplicating_tabs, true };
    bool closed_any = false;
    for (auto const& dup : duplicates) {
        if (!dup || dup->is_loaded() || dup->is_pending_first_load() || dup->is_pinned())
            continue;
        auto* owner = dup->browser_window();
        if (!owner || owner->is_closing() || owner->current_tab() == dup || owner->tab_count() <= 1)
            continue;
        if (!m_tab_tree.direct_children(dup.data()).is_empty() || m_tab_tree.custom_title(dup.data()).has_value())
            continue;
        int index = owner->tab_index(dup.data());
        if (index >= 0) {
            owner->close_tab_without_keeping_it(index);
            closed_any = true;
        }
    }
    if (closed_any)
        schedule_persist_last_used();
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

    load_last_used();
    for (int i = 0; i < m_window.tab_count(); ++i) {
        auto* tab = m_window.tab_at(i);
        if (!tab || tab == m_window.current_tab() || !tab->session_tab_id().has_value())
            continue;
        if (auto seconds = m_shared.saved_last_used.get(*tab->session_tab_id()); seconds.has_value())
            tab->set_last_used(UnixDateTime::from_seconds_since_epoch(*seconds));
    }

    auto path = tab_tree_persistence_path();
    if (!path.is_empty()) {
        if (auto json = WebView::read_json_file(path); !json.is_error()) {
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
    }
    schedule_deduplicate_unloaded_tabs();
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

void BlujayOverlay::record_closed_tab_session(SessionTabId session_tab_id, String session_key)
{
    if (session_key.is_empty())
        return;
    shared_desk_state().closed_tab_sessions.set(session_tab_id, AK::move(session_key));
}

void BlujayOverlay::forget_closed_tab_session(SessionTabId session_tab_id)
{
    shared_desk_state().closed_tab_sessions.remove(session_tab_id);
}

Optional<String> BlujayOverlay::session_key_for_closed_tab(SessionTabId session_tab_id, bool fallback_to_persisted)
{
    if (auto key = shared_desk_state().closed_tab_sessions.get(session_tab_id); key.has_value())
        return *key;
    if (!fallback_to_persisted)
        return {};
    return saved_session_key_for_tab(session_tab_id);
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
    if (auto shelf_collapsed = json.value().get_bool("shelf_collapsed"sv); shelf_collapsed.has_value())
        m_shelf_collapsed = *shelf_collapsed;
    if (auto collapsed = json.value().get_array("collapsed_folders"sv); collapsed.has_value()) {
        collapsed->for_each([&](JsonValue const& value) {
            if (value.is_string())
                m_collapsed_shelf_folders.set(value.as_string());
        });
    }
    if (auto private_folders = json.value().get_array("private_folders"sv); private_folders.has_value()) {
        private_folders->for_each([&](JsonValue const& value) {
            if (value.is_string())
                m_shelf_item_sessions.set(value.as_string(), { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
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
                m_shelf_item_sessions.set(folder_id, { .mode = BlujayTabTree::FolderMode::Private, .container_id = {} });
            } else if (*mode_str == "isolated"sv) {
                Optional<String> container_id;
                if (auto saved_id = obj.get_string("container_id"sv); saved_id.has_value() && !saved_id->is_empty())
                    container_id = *saved_id;
                else
                    container_id = next_isolated_container_id();
                m_shelf_item_sessions.set(folder_id, { .mode = BlujayTabTree::FolderMode::Isolated, .container_id = AK::move(container_id) });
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
    for (auto const& [id, session] : m_shelf_item_sessions) {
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
    if (m_shelf_collapsed)
        root.set("shelf_collapsed"sv, true);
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
    auto generation = m_tab_change_refresh_generation;
    QTimer::singleShot(0, this, [this, generation] {
        if (generation != m_tab_change_refresh_generation)
            return;
        m_tab_change_refresh_is_pending = false;
        if (isVisible())
            refresh_after_tab_change();
    });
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
    return tr("Untitled");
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
    return BlujayToast::position_for_viewport(viewport_size, toast_size, anchor);
}

void BlujayOverlay::show_toast(QString const& message, Optional<QPoint> anchor)
{
    m_toast.show(message, isVisible(), m_tab_under_overlay, anchor);
}

void BlujayOverlay::hide_toast()
{
    m_toast.hide();
}

void BlujayOverlay::trigger_history_navigation(int delta, bool from_mouse_click)
{
    auto* tab = m_window.current_tab();
    QRect back_rect;
    QRect forward_rect;
    if (from_mouse_click && m_back_button && m_forward_button) {
        back_rect = QRect(m_back_button->mapTo(&m_window, QPoint {}), m_back_button->size());
        forward_rect = QRect(m_forward_button->mapTo(&m_window, QPoint {}), m_forward_button->size());
    }
    close();
    if (!tab || !tab->is_loaded())
        return;
    if (from_mouse_click) {
        if (auto* trail = m_window.blujay_history_trail()) {
            trail->begin_button_traversal(*tab, delta, back_rect, forward_rect);
            return;
        }
    }
    tab->view().traverse_the_history_by_delta(delta);
}

void BlujayOverlay::show_history_button_menu(int direction, QToolButton& button)
{
    if (m_mode == Mode::Switcher)
        return;
    auto* tab = m_tab_under_overlay ? m_tab_under_overlay.data() : m_window.current_tab();
    if (!tab || !tab->is_loaded())
        return;
    auto* menu = create_overlay_menu();
    populate_session_history_traversal_menu(*menu, tab->view(), direction);
    if (menu->actions().isEmpty()) {
        menu->close();
        return;
    }
    connect(menu, &QMenu::triggered, this, [this](QAction* action) {
        if (!action)
            return;
        bool ok = false;
        int step = action->data().toInt(&ok);
        if (!ok)
            return;
        auto* active_tab = m_window.current_tab();
        close();
        if (active_tab && active_tab->is_loaded())
            active_tab->view().traverse_the_history_to_step(step);
    });
    menu->popup(button.mapToGlobal(QPoint(0, button.height() + 4)));
}

void BlujayOverlay::update_navigation_buttons()
{
    auto* tab = m_tab_under_overlay.data();
    auto has_page = tab && tab->is_loaded() && m_mode == Mode::CurrentTab;
    bool can_go_back = has_page
        && (tab->view().can_navigate_back()
            || (m_window.blujay_history_trail() && m_window.blujay_history_trail()->has_fork_source(*tab)));
    m_back_button->setEnabled(can_go_back);
    m_forward_button->setEnabled(has_page && tab->view().can_navigate_forward());
    m_reload_button->setEnabled(has_page);
    if (m_new_tab_button)
        m_new_tab_button->setVisible(m_mode != Mode::Switcher);
    bool show_footer_tools = m_mode != Mode::Switcher;
    if (m_extensions_bar)
        m_extensions_bar->setVisible(show_footer_tools);
    if (m_footer_divider)
        m_footer_divider->setVisible(show_footer_tools);
    for (auto* button : { m_history_button, m_downloads_button, m_settings_button }) {
        if (button)
            button->setVisible(show_footer_tools);
    }
}

Tab* BlujayOverlay::extension_target_tab() const
{
    return m_tab_under_overlay ? m_tab_under_overlay.data() : m_window.current_tab();
}

QWidget& BlujayOverlay::extension_popup_anchor() const
{
    if (m_extension_popover_extension_id.has_value()) {
        auto id = qstring_from_ak_string(*m_extension_popover_extension_id);
        for (auto* button : m_extension_buttons) {
            if (button->property("extensionId").toString() == id && button->isVisible())
                return *button;
        }
    }
    return *m_extensions_button;
}

void BlujayOverlay::position_extension_popover()
{
    if (!m_extension_popover || !m_extension_popover->isVisible())
        return;
    if (m_extension_popover_anchored_to_overlay && isVisible()) {
        move_popover_above(*m_extension_popover, extension_popup_anchor(), PopoverAlignment::Trailing);
        return;
    }
    QRect top_right(max(0, m_window.width() - 16), 12, 0, 0);
    move_popover_below(*m_extension_popover, m_window, PopoverAlignment::Trailing, top_right);
}

void BlujayOverlay::dismiss_extension_popover()
{
    if (!m_extension_popover)
        return;
    if (m_extension_popover->isVisible())
        m_extension_popover->close_immediately();
    else
        m_extension_popover->dismiss();
    m_extension_popover = nullptr;
    m_extension_popover_extension_id.clear();
    m_extension_popover_anchored_to_overlay = false;
    if (m_extensions_button)
        m_extensions_button->setChecked(false);
    for (auto* button : m_extension_buttons)
        button->setChecked(false);
}

void BlujayOverlay::update_extension_actions()
{
    if (!m_extensions_bar || !m_extensions_button)
        return;

    auto const& actions = extension_actions();
    auto* target_tab = extension_target_tab();
    auto tab_id = (target_tab && target_tab->is_loaded()) ? Optional<u64> { target_tab->view().view_id() } : Optional<u64> {};
    auto tab_is_private = target_tab ? target_tab->is_private() : m_window.is_private();

    // Dismiss an open extension popup if its page action was hidden for the active tab.
    if (m_extension_popover && m_extension_popover_extension_id.has_value()) {
        auto still_there = any_of(actions, [&](auto const& action) {
            return action.extension_id == *m_extension_popover_extension_id
                && (!action.is_page_action || extension_action_state(action, tab_id).enabled);
        });
        if (!still_there)
            dismiss_extension_popover();
    }

    bool visible = m_mode != Mode::Switcher;
    m_extensions_bar->setVisible(visible);
    auto icon_color = m_colors.muted_text.isValid() ? m_colors.muted_text : palette().color(QPalette::ButtonText);
    m_extensions_button->setIcon(create_chrome_icon(ChromeIcon::Extensions, icon_color));
    m_extensions_button->setToolTip(has_loaded_extensions() ? tr("Extensions") : tr("Extensions (about:extensions)"));
    if (!visible)
        return;

    Vector<Hub::ExtensionAction const*> pinned;
    for (auto const& action : actions) {
        if (action.pinned && !action.is_sidebar && (!action.is_page_action || extension_action_state(action, tab_id).enabled))
            pinned.append(&action);
    }

    auto apply_button_state = [&](QToolButton& button, Hub::ExtensionAction const& action) {
        auto const& state = extension_action_state(action, tab_id);
        bool runs_in_tab = tab_is_private == WebView::IsPrivate::No || action.runs_in_private_windows;
        auto icon = icon_of_extension_action(state);
        if (icon.isNull())
            icon = create_chrome_icon(ChromeIcon::Extensions, icon_color);
        if (!state.enabled || !runs_in_tab)
            icon = QIcon(icon.pixmap(TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE, QIcon::Disabled));
        button.setIcon(icon_with_extension_badge(icon, state, TOOLBAR_ICON_SIZE, palette()));
        auto tooltip = qstring_from_ak_string(state.title);
        if (tooltip.isEmpty())
            tooltip = qstring_from_ak_string(action.display_name);
        if (!runs_in_tab)
            tooltip = tr("%1 (off in Private tabs)").arg(tooltip);
        button.setToolTip(tooltip);
        button.setAccessibleName(qstring_from_ak_string(action.display_name));
        button.setChecked(m_extension_popover && m_extension_popover->is_open() && m_extension_popover_extension_id == action.extension_id);
    };

    bool same_buttons = m_extension_buttons.size() == pinned.size();
    for (size_t i = 0; same_buttons && i < pinned.size(); ++i)
        same_buttons = m_extension_buttons[i]->property("extensionId").toString() == qstring_from_ak_string(pinned[i]->extension_id);
    if (same_buttons) {
        for (size_t i = 0; i < pinned.size(); ++i)
            apply_button_state(*m_extension_buttons[i], *pinned[i]);
        return;
    }

    for (auto* button : m_extension_buttons)
        button->deleteLater();
    m_extension_buttons.clear();

    auto* bar_layout = static_cast<QHBoxLayout*>(m_extensions_bar->layout());
    for (auto const* pinned_action : pinned) {
        auto const& action = *pinned_action;
        auto* button = make_button(m_extensions_bar, {}, {});
        button->setObjectName("BlujayFooterButton");
        button->setCheckable(true);
        button->setFixedSize(30, 30);
        button->setIconSize({ TOOLBAR_ICON_SIZE, TOOLBAR_ICON_SIZE });
        button->setProperty("extensionId", qstring_from_ak_string(action.extension_id));
        apply_button_state(*button, action);
        connect(button, &QToolButton::clicked, this, [this, button, extension_id = action.extension_id] {
            bool already_open = m_extension_popover && m_extension_popover->is_open() && m_extension_popover_extension_id == extension_id;
            button->setChecked(already_open);
            if (already_open) {
                dismiss_extension_popover();
                return;
            }
            click_extension_action(extension_id, false);
        });
        button->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(button, &QWidget::customContextMenuRequested, this, [this, button, extension_id = action.extension_id](QPoint const& pos) {
            show_extension_button_menu(extension_id, button->mapToGlobal(pos));
        });
        bar_layout->insertWidget(bar_layout->indexOf(m_extensions_button), button);
        m_extension_buttons.append(button);
    }
}

void BlujayOverlay::click_extension_action(String const& extension_id, bool sidebar)
{
    auto* target_tab = extension_target_tab();
    if (!target_tab || !target_tab->is_loaded())
        return;

    auto tab_is_private = target_tab->is_private();
    for (auto const& action : extension_actions()) {
        if (action.extension_id != extension_id || action.is_sidebar != sidebar)
            continue;
        if (tab_is_private == WebView::IsPrivate::Yes && !action.runs_in_private_windows) {
            show_toast(tr("Extension is off in Private tabs"));
            return;
        }
        auto const& state = extension_action_state(action, target_tab->view().view_id());
        if (!state.enabled)
            return;
        break;
    }

    auto view_id = target_tab->view().view_id();
    // Side panels dock alongside the web view, so close the overlay to reveal them; regular extension popups stay
    // anchored directly above the clicked footer icon inside the overlay.
    if (sidebar && isVisible())
        close();
    HubConnection::the().async_extension_action_clicked(view_id, extension_id, sidebar);
}

void BlujayOverlay::open_extension_popup(RemoteView const& owner_view, u64 view_id, String const& extension_id, QString const& extension_name, Gfx::IntSize page_size)
{
    dismiss_extension_popover();

    bool const anchor_to_overlay = isVisible();
    auto* popover = new ExtensionPopover(&m_window, owner_view, view_id, extension_name);
    m_extension_popover = popover;
    m_extension_popover_extension_id = extension_id;
    m_extension_popover_anchored_to_overlay = anchor_to_overlay;

    if (anchor_to_overlay) {
        popover->button = [this]() -> QWidget const& { return extension_popup_anchor(); };
        popover->on_visibility_change = [this, popover](bool visible) {
            if (m_extension_popover != popover)
                return;
            if (auto* anchor_button = qobject_cast<QToolButton*>(&extension_popup_anchor()))
                anchor_button->setChecked(visible);
            if (!visible && isVisible()) {
                QTimer::singleShot(0, this, [this] {
                    if (isVisible() && (!m_extension_popover || !m_extension_popover->isVisible()))
                        reclaim_focus();
                });
            }
        };
    }

    popover->on_size_change = [this, popover] {
        if (m_extension_popover == popover && popover->isVisible())
            position_extension_popover();
    };
    popover->room_for_card = [this, popover] {
        if (m_extension_popover_anchored_to_overlay && isVisible()) {
            auto& anchor = extension_popup_anchor();
            auto* screen = screen_for_popover_above(anchor);
            if (!screen)
                screen = anchor.screen();
            auto width = screen ? screen->availableGeometry().width() : NumericLimits<int>::max();
            return QSize { width, max(160, room_for_popover_above(*popover, anchor)) };
        }
        QRect top_right(max(0, m_window.width() - 16), 12, 0, 0);
        auto* screen = screen_for_popover_below(m_window, top_right);
        if (!screen)
            screen = m_window.screen();
        if (!screen)
            return QSize { NumericLimits<int>::max(), NumericLimits<int>::max() };
        auto available = screen->availableGeometry();
        auto top_y = m_window.mapToGlobal(top_right.bottomRight()).y() + 16;
        return QSize { available.width(), max(160, available.bottom() - top_y) };
    };
    popover->on_ready_to_show = [this, popover] {
        if (!popover->is_open())
            return;
        if (!m_window.isActiveWindow() || (m_extension_popover_anchored_to_overlay && !isVisible())) {
            popover->dismiss();
            return;
        }
        popover->show();
        position_extension_popover();
        popover->raise();
    };
    popover->set_page_size(page_size);
    popover->update_chrome_style(m_window.palette());
    if (anchor_to_overlay) {
        if (auto* anchor_button = qobject_cast<QToolButton*>(&extension_popup_anchor()))
            anchor_button->setChecked(true);
    }
}

void BlujayOverlay::update_location_placeholder()
{
    bool has_scope = m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id);
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private) {
        m_location->setPlaceholderText(has_scope
                ? tr("New Private tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_scoped_desk_folder_id))
                : tr("New Private tab — enter address or search"));
    } else if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Isolated) {
        m_location->setPlaceholderText(has_scope
                ? tr("New Isolated tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_scoped_desk_folder_id))
                : tr("New Isolated tab — enter address or search"));
    } else if (is_in_private_scope()) {
        m_location->setPlaceholderText(tr("Private folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_scoped_desk_folder_id)));
    } else if (is_in_isolated_scope()) {
        m_location->setPlaceholderText(tr("Isolated folder “%1” — enter address or search").arg(display_title_for_desk_folder(*m_scoped_desk_folder_id)));
    } else if (m_mode == Mode::NewTab && has_scope) {
        m_location->setPlaceholderText(tr("New tab in “%1” — enter address or search").arg(display_title_for_desk_folder(*m_scoped_desk_folder_id)));
    } else {
        m_location->setPlaceholderText(tr("Search Desk & Shelf, or enter address"));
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
    if (list == active_list()) {
        sync_location_to_selection();
        update_hint();
    }
}

void BlujayOverlay::select_nearest_row(BlujayOverlayList* list, int row)
{
    if (!list || row < 0 || list->count() == 0)
        return;
    row = qMin(row, list->count() - 1);
    for (int i = row; i < list->count(); ++i) {
        if (list->item(i)->flags() & Qt::ItemIsSelectable) {
            select_row(list, i);
            return;
        }
    }
    for (int i = row - 1; i >= 0; --i) {
        if (list->item(i)->flags() & Qt::ItemIsSelectable) {
            select_row(list, i);
            return;
        }
    }
}

void BlujayOverlay::select_row(int row)
{
    select_row(active_list(), row);
}

bool BlujayOverlay::select_desk_tab(Tab const* target_tab)
{
    if (!target_tab)
        return false;
    for (int i = 0; i < m_desk_rows->count(); ++i) {
        auto* candidate = m_desk_rows->item(i);
        if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::OpenTab
            && tab_from_item(candidate) == target_tab) {
            select_row(m_desk_rows, i);
            return true;
        }
    }
    return false;
}

bool BlujayOverlay::select_desk_folder(BlujayTabTree::DeskFolderId folder_id)
{
    for (int i = 0; i < m_desk_rows->count(); ++i) {
        auto* candidate = m_desk_rows->item(i);
        if (static_cast<RowKind>(candidate->data(ROW_KIND_ROLE).toInt()) == RowKind::DeskFolder
            && static_cast<BlujayTabTree::DeskFolderId>(candidate->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong()) == folder_id) {
            select_row(m_desk_rows, i);
            return true;
        }
    }
    return false;
}

bool BlujayOverlay::select_shelf_item(QString const& shelf_id)
{
    if (shelf_id.isEmpty())
        return false;
    for (int i = 0; i < m_shelf_rows->count(); ++i) {
        if (m_shelf_rows->item(i)->data(ROW_SHELF_ID_ROLE).toString() == shelf_id) {
            select_row(m_shelf_rows, i);
            return true;
        }
    }
    return false;
}

void BlujayOverlay::sync_backdrop_to_selection()
{
    if (!isVisible())
        return;
    auto* preview_tab = selected_tab();
    if (!preview_tab || !preview_tab->is_loaded())
        preview_tab = m_tab_under_overlay.data();
    m_backdrop.set_preview_tab(preview_tab, m_colors.is_dark);
}

void BlujayOverlay::sync_location_to_selection()
{
    sync_backdrop_to_selection();
    if (m_is_editing || m_mode != Mode::CurrentTab)
        return;
    auto* item = active_list()->currentItem();
    auto kind = item ? static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) : RowKind::Go;
    bool is_folder = item && (kind == RowKind::DeskFolder || kind == RowKind::ShelfFolder);
    auto preview = item ? selected_row_url() : address_of(m_tab_under_overlay);
    if (is_folder) {
        // A folder has no address, so its name shows as the placeholder rather than as text that could be taken for one.
        m_location->setPlaceholderText(item->data(ROW_TITLE_ROLE).toString());
    } else {
        update_location_placeholder();
        if (preview.isEmpty() && m_active_pane == Pane::Desk)
            preview = address_of(m_tab_under_overlay);
    }
    m_filled_address = preview;
    if (m_location->text() != m_filled_address) {
        m_location->setText(m_filled_address);
        m_location->setCursorPosition(0);
    }
}

bool BlujayOverlay::move_selection(int delta)
{
    auto* list = active_list();
    auto count = list->count();
    if (count == 0)
        return false;
    auto row = list->currentRow();
    for (int i = 0; i < count; ++i) {
        row = row < 0 ? (delta > 0 ? 0 : count - 1) : (row + delta + count) % count;
        if (list->item(row)->flags() & Qt::ItemIsSelectable) {
            m_last_hover_global_pos = QCursor::pos();
            if (m_is_editing)
                m_selection_manually_moved_for_query = true;
            select_row(list, row);
            return true;
        }
    }
    return false;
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
    bool has_explicit_session_request = m_pending_new_tab_mode != BlujayTabTree::FolderMode::Default;

    switch (kind) {
    case RowKind::OpenTab:
        if (auto* tab = tab_from_item(item)) {
            if (has_explicit_session_request) {
                navigate_to(tab->url(), true);
                return;
            }
            if (m_scoped_desk_folder_id.has_value() && !m_tab_tree.is_tab_in_folder(tab, *m_scoped_desk_folder_id))
                set_desk_scope_folder({});
            record_overlay_engagement(text, to_underlying(BlujayPickKind::OpenTab), tab->url().serialize());
            activate_desk_tab(tab);
        }
        close();
        return;
    case RowKind::DeskFolder: {
        auto folder_id = static_cast<BlujayTabTree::DeskFolderId>(item->data(ROW_DESK_FOLDER_ID_ROLE).toULongLong());
        if (m_tab_tree.has_folder(folder_id)) {
            auto snapshot = capture_desk_scope_transition();
            if (m_is_editing)
                stop_editing();
            set_desk_scope_folder(folder_id);
            m_tab_tree.set_folder_collapsed(folder_id, false);
            schedule_persist_tab_tree();
            rebuild_rows();
            update_hint();
            play_desk_scope_transition(1, AK::move(snapshot));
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
            select_shelf_item(folder_id_qstr);
        } else {
            bool const expanding = m_collapsed_shelf_folders.contains(folder_id);
            animate_shelf_folder_toggle(folder_id, expanding, [&] {
                if (expanding)
                    m_collapsed_shelf_folders.remove(folder_id);
                else
                    m_collapsed_shelf_folders.set(folder_id);
                persist_shelf_state();
                rebuild_rows_keeping_current_item();
            });
        }
        return;
    }
    case RowKind::Bookmark:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value()) {
            if (has_explicit_session_request) {
                navigate_to(*url, true);
                return;
            }
            auto shelf_id = ak_string_from_qstring(item->data(ROW_SHELF_ID_ROLE).toString());
            auto item_session = shelf_item_session(shelf_id);
            bool item_has_special_mode = item_session.mode != BlujayTabTree::FolderMode::Default;
            if (item_session.mode != BlujayTabTree::FolderMode::Private)
                record_overlay_engagement(text, to_underlying(BlujayPickKind::Bookmark), url->serialize());
            if (!item_has_special_mode && m_mode == Mode::CurrentTab && m_is_editing && !in_new_tab)
                navigate_to(*url, false);
            else
                open_shelf_url(*url, in_new_tab, item_session);
        }
        return;
    case RowKind::History:
        if (auto url = URL::Parser::basic_parse(row_url); url.has_value()) {
            record_overlay_engagement(text, to_underlying(BlujayPickKind::History), url->serialize());
            navigate_to(*url, in_new_tab);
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

void BlujayOverlay::handle_hover_moved(Pane pane, QPoint pos)
{
    auto* list = list_for_pane(pane);
    auto* delegate = pane == Pane::Desk ? m_desk_delegate : m_shelf_delegate;
    delegate->set_hovered_pos(pos);
    list->viewport()->update();

    if (pos.x() < 0 || pos.y() < 0 || !isVisible())
        return;
    if (m_mode == Mode::Switcher || m_inline_edit_kind != InlineEditKind::None)
        return;
    if ((m_context_menu && m_context_menu->isVisible())
        || (m_extension_popover && m_extension_popover->isVisible()))
        return;
    if (QApplication::mouseButtons() != Qt::NoButton)
        return;

    auto global_pos = list->viewport()->mapToGlobal(pos);
    if (m_last_hover_global_pos.has_value() && *m_last_hover_global_pos == global_pos)
        return;
    m_last_hover_global_pos = global_pos;

    auto* item = list->itemAt(pos);
    if (!item || !(item->flags() & Qt::ItemIsSelectable))
        return;

    int target_row = list->row(item);
    bool pane_changed = pane != m_active_pane;
    if (!pane_changed && list->currentRow() == target_row)
        return;

    if (pane_changed)
        set_active_pane(pane, false);
    list->setCurrentRow(target_row);
    if (m_is_editing)
        m_selection_manually_moved_for_query = true;
    update_hint();
    sync_location_to_selection();
    m_desk_rows->viewport()->update();
    m_shelf_rows->viewport()->update();
}

void BlujayOverlay::handle_item_clicked(Pane pane, QListWidgetItem& item, QPoint click_pos)
{
    dismiss_new_tab_tip();
    if (m_inline_edit_kind != InlineEditKind::None) {
        commit_inline_edit(true);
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
    if (pane == Pane::Desk && m_desk_delegate->row_has_stop_sharing(index)
        && m_desk_delegate->stop_sharing_button_rect_for(list->visualItemRect(&item), index).contains(click_pos)) {
        stop_sharing_display_in_row(item);
        return;
    }

    set_active_pane(pane, false);
    list->setCurrentItem(&item);
    sync_location_to_selection();

    auto* delegate = pane == Pane::Desk ? m_desk_delegate : m_shelf_delegate;
    auto release_folder_from_temp_expand = [&](QListWidgetItem const& target_item) {
        if (!m_shelf_number_scope.is_active())
            return;
        if (static_cast<RowKind>(target_item.data(ROW_KIND_ROLE).toInt()) == RowKind::ShelfFolder) {
            auto folder_id = ak_string_from_qstring(target_item.data(ROW_SHELF_ID_ROLE).toString());
            m_shelf_number_scope.temporarily_expanded_folders.remove_all_matching([&](auto const& id) { return id == folder_id; });
        }
        reset_shelf_number_scope(false);
    };

    if (!delegate->is_compact_mode() && OverlayRowDelegate::row_has_chevron(index)) {
        auto chevron_rect = delegate->chevron_rect_for(list->visualItemRect(&item), item.data(ROW_DEPTH_ROLE).toInt());
        if (chevron_rect.contains(click_pos)) {
            release_folder_from_temp_expand(item);
            toggle_collapse_selected();
            return;
        }
    }

    if (static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt()) == RowKind::ShelfFolder)
        release_folder_from_temp_expand(item);

    activate_selected_row(QApplication::keyboardModifiers() & Qt::ControlModifier);
    if (isVisible() && m_shelf_number_scope.is_active())
        reset_shelf_number_scope(true);
}

void BlujayOverlay::handle_middle_click(Pane pane, QListWidgetItem& item)
{
    set_active_pane(pane, false);
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::OpenTab) {
        close_tab(tab_from_item(&item));
        if (isVisible() && m_shelf_number_scope.is_active())
            reset_shelf_number_scope(true);
        return;
    }
    list_for_pane(pane)->setCurrentItem(&item);
    activate_selected_row(true);
    if (isVisible() && m_shelf_number_scope.is_active())
        reset_shelf_number_scope(true);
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
        start_in_place_rename_for_current_row(InlineEditKind::RenameDeskTab, display_title_for_tab(target));
    }
}

void BlujayOverlay::edit_selected_shelf_item_address()
{
    if (m_active_pane != Pane::Shelf)
        return;
    auto* item = m_shelf_rows->currentItem();
    if (!item || !(item->flags() & Qt::ItemIsSelectable))
        return;
    if (static_cast<RowKind>(item->data(ROW_KIND_ROLE).toInt()) != RowKind::Bookmark)
        return;
    auto id = item->data(ROW_SHELF_ID_ROLE).toString();
    if (id.isEmpty())
        return;
    auto stored = Application::bookmark_store().find_item_by_id(ak_string_from_qstring(id));
    if (!stored.has_value() || !stored->is_bookmark())
        return;

    cancel_inline_edit();
    m_inline_edit_shelf_id = id;
    start_in_place_address_edit_for_current_row(
        InlineEditKind::EditShelfItemAddress,
        qstring_from_ak_string(stored->bookmark().url.serialize()),
        tr("https://example.com"));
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

Vector<Tab*> BlujayOverlay::tabs_sharing_display_in_row(QListWidgetItem const& item) const
{
    Vector<void*> tabs;
    auto kind = static_cast<RowKind>(item.data(ROW_KIND_ROLE).toInt());
    // The tabs inside have rows of their own unless the folder or branch is collapsed.
    auto is_collapsed = item.data(ROW_IS_COLLAPSED_ROLE).toBool();
    if (kind == RowKind::DeskFolder && is_collapsed) {
        tabs = m_tab_tree.folder_tabs_preorder(item.data(ROW_DESK_FOLDER_ID_ROLE).toULongLong(), all_window_tabs());
    } else if (kind == RowKind::OpenTab) {
        if (auto* tab = tab_from_item(&item)) {
            if (is_collapsed)
                tabs = m_tab_tree.subtree_preorder(tab, all_window_tabs());
            else
                tabs.append(tab);
        }
    }

    Vector<Tab*> sharing_tabs;
    for (auto* raw_tab : tabs) {
        auto* tab = static_cast<Tab*>(raw_tab);
        if (tab->is_loaded() && tab->view().tab_indicator_visible(WebView::TabIndicator::SharingDisplay))
            sharing_tabs.append(tab);
    }
    return sharing_tabs;
}

void BlujayOverlay::stop_sharing_display_in_row(QListWidgetItem const& item)
{
    auto tabs = tabs_sharing_display_in_row(item);
    if (tabs.is_empty())
        return;
    for (auto* tab : tabs)
        tab->view().stop_sharing_display();
    // The mark stays for a few seconds after the sharing ends.
    show_toast(tr("Stopped sharing"));
}

Tab* BlujayOverlay::untouched_blank_placeholder() const
{
    return (m_window.tab_count() == 1 && is_untouched_blank_tab(m_window.current_tab())) ? m_window.current_tab() : nullptr;
}

BlujayOverlay::TargetSession BlujayOverlay::resolve_target_session(ShelfItemSession const& item_session)
{
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Private)
        return { WebView::IsPrivate::Yes, next_private_session_key(), true };
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Isolated && !is_in_private_scope())
        return { WebView::IsPrivate::No, next_isolated_container_id(), true };
    if (item_session.mode == BlujayTabTree::FolderMode::Isolated && item_session.container_id.has_value() && !item_session.container_id->is_empty())
        return { WebView::IsPrivate::No, item_session.container_id, true };
    if (is_in_private_scope())
        return { WebView::IsPrivate::Yes, scoped_folder_session_key(), false };
    if (is_in_isolated_scope())
        return { WebView::IsPrivate::No, scoped_folder_session_key(), false };
    return {};
}

void BlujayOverlay::open_url_in_session_mode(URL::URL const& url, BlujayTabTree::FolderMode mode)
{
    bool const is_private = mode == BlujayTabTree::FolderMode::Private;
    auto session_key = is_private ? next_private_session_key() : next_isolated_container_id();
    QPointer<Tab> placeholder = untouched_blank_placeholder();
    if (isVisible())
        close();
    if (!is_private && is_in_private_scope())
        set_desk_scope_folder({});
    (void)m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(),
        is_private ? WebView::IsPrivate::Yes : WebView::IsPrivate::No, AK::move(session_key));
    cleanup_untouched_blank_placeholder(placeholder);
    if (!is_private)
        schedule_persist_tab_tree();
    show_toast(is_private ? tr("Opened in Private tab") : tr("Opened in Isolated tab"));
}

void BlujayOverlay::clear_session_site_data(WebView::IsPrivate is_private, String const& session_key, QString const& toast_message)
{
    if (session_key.is_empty())
        return;
    HubConnection::the().async_clear_session_site_data(is_private, session_key);
    show_toast(toast_message);
}

void BlujayOverlay::erase_urls_from_history(ReadonlySpan<URL::URL> urls)
{
    Vector<BlujayClosedTabRef> non_blank;
    for (auto const& url : urls) {
        if (is_blank_url(url))
            continue;
        Application::history_store().remove_entry_for_url(url, WebView::RemoveHistoryEntryEngagements::Yes);
        non_blank.append({ .url = url, .session_tab_id = {} });
    }
    consume_session_closed_tabs(non_blank.span());
}

void BlujayOverlay::close_tabs_without_undo(ReadonlySpan<void*> raw_tabs)
{
    Vector<QPointer<Tab>> targets;
    targets.ensure_capacity(raw_tabs.size());
    for (auto* raw : raw_tabs)
        targets.append(static_cast<Tab*>(raw));

    {
        TemporaryChange suppress(m_suppress_single_tab_undo_capture, true);
        TemporaryChange closing_batch(m_is_closing_tab_batch, true);
        for (auto const& target : targets) {
            if (target)
                close_tab(target);
        }
    }
    if (!m_pending_desk_removal_ready)
        clear_pending_desk_removal();
    else if (isVisible())
        schedule_tab_change_refresh();
}

void BlujayOverlay::close_tab_and_erase_history(Tab* tab)
{
    if (!tab)
        return;
    if (int row = find_desk_tab_row(tab); row >= 0)
        prepare_desk_row_removal(row, row);
    auto url = tab->url();
    void* raw = tab;
    close_tabs_without_undo({ &raw, 1 });
    erase_urls_from_history({ &url, 1 });
    show_toast(tr("Closed tab & erased history"));
}

void BlujayOverlay::close_desk_folder_and_erase_history(BlujayTabTree::DeskFolderId folder_id)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;
    if (int folder_row = find_desk_folder_row(folder_id); folder_row >= 0)
        prepare_desk_row_removal(folder_row, m_desk_rows->last_descendant_row(folder_row));
    auto all_tabs = all_window_tabs();
    Vector<URL::URL> urls;
    for (auto* raw : m_tab_tree.folder_tabs_preorder(folder_id, all_tabs)) {
        if (auto* tab = static_cast<Tab*>(raw); tab && !is_blank_url(tab->url()))
            urls.append(tab->url());
    }
    close_tabs_without_undo(m_tab_tree.folder_tabs_leaves_first(folder_id));
    erase_urls_from_history(urls);
    show_toast(tr("Closed folder & erased history"));
}

Tab* BlujayOverlay::reopen_tab_in_session(Tab& source_tab, WebView::IsPrivate is_private, Optional<String> session_key, bool erase_history, bool replace_in_tree)
{
    auto url = source_tab.url();
    auto custom_title = replace_in_tree ? Optional<String> {} : m_tab_tree.custom_title(&source_tab);
    auto& owner_window = source_tab.browser_window() ? *source_tab.browser_window() : m_window;
    bool was_active = (&source_tab == owner_window.current_tab());

    Tab* replacement = nullptr;
    {
        TemporaryChange restoring(m_is_restoring_undo, true);
        auto& created = owner_window.new_tab_from_url(url, was_active ? Web::HTML::ActivateTab::Yes : Web::HTML::ActivateTab::No, BrowserWindow::TabLocation::after_tab(source_tab), is_private, AK::move(session_key));
        replacement = &created;
    }
    if (replace_in_tree) {
        // Swap replacement directly into source_tab's exact slot in BlujayTabTree before closing source_tab so
        // nested folder hierarchy, folder IDs, and parent/child tab links remain completely intact.
        m_tab_tree.replace(&source_tab, replacement);
    } else if (custom_title.has_value()) {
        m_tab_tree.set_custom_title(replacement, custom_title);
    }

    void* raw_source = &source_tab;
    close_tabs_without_undo({ &raw_source, 1 });
    if (erase_history)
        erase_urls_from_history({ &url, 1 });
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
        bool erase_history = (new_mode == BlujayTabTree::FolderMode::Private && old_tab->is_private() == WebView::IsPrivate::No);
        (void)reopen_tab_in_session(*old_tab, target_private, new_session_key, erase_history, true);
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
    if (clamp_child_folder_mode(parent_effective_mode, target_mode) != target_mode)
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

    if (m_scoped_desk_folder_id.has_value() && (*m_scoped_desk_folder_id == folder_id || m_tab_tree.is_folder_ancestor(folder_id, *m_scoped_desk_folder_id)))
        set_desk_scope_folder(*m_scoped_desk_folder_id);

    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
    update_pane_headers();
    notify_desk_changed();
    show_toast(mode_change_toast(tr("Folder"), target_mode, parent_effective_mode, true));
}

void BlujayOverlay::create_new_private_folder(Optional<URL::URL> initial_url, Optional<String> title)
{
    auto session_key = next_private_session_key();
    auto folder_title = title.value_or(MUST(String::from_utf8("Private"sv)));

    // Clear any prior scope before creating the tab so did_create_tab does not attach it elsewhere.
    m_scoped_desk_folder_id.clear();
    if (initial_url.has_value()) {
        if (isVisible())
            close();
        auto& tab = m_window.new_tab_from_url(*initial_url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::end(), WebView::IsPrivate::Yes, session_key);
        void* tab_ptr = &tab;
        auto folder_id = m_tab_tree.create_folder(folder_title, { &tab_ptr, 1 }, false, BlujayTabTree::FolderMode::Private, session_key);
        set_desk_scope_folder(folder_id != 0 ? Optional<BlujayTabTree::DeskFolderId> { folder_id } : Optional<BlujayTabTree::DeskFolderId> {});
        show_toast(tr("Opened in Private folder"));
        return;
    }

    auto folder_id = m_tab_tree.create_empty_folder(folder_title, BlujayTabTree::FolderMode::Private, session_key);
    set_desk_scope_folder(folder_id != 0 ? Optional<BlujayTabTree::DeskFolderId> { folder_id } : Optional<BlujayTabTree::DeskFolderId> {});
    open(Mode::NewTab, Focus::Address);
}

void BlujayOverlay::open_shelf_url(URL::URL const& url, bool force_new_tab, ShelfItemSession const& item_session)
{
    if (m_pending_new_tab_mode == BlujayTabTree::FolderMode::Default && item_session.mode == BlujayTabTree::FolderMode::Private && !is_in_private_scope()) {
        open_url_in_session_mode(url, BlujayTabTree::FolderMode::Private);
        return;
    }

    auto target = resolve_target_session(item_session);

    // Jump to an already-open tab in the matching session unless Ctrl+Enter forced a new tab or P/I asked for a fresh one.
    if (!force_new_tab && m_pending_new_tab_mode == BlujayTabTree::FolderMode::Default) {
        auto jump_scope = target.is_explicit ? Optional<BlujayTabTree::DeskFolderId> {} : m_scoped_desk_folder_id;
        if (auto* existing = find_open_tab_with_url(url, target.is_private, target.session_key, jump_scope)) {
            activate_desk_tab(existing);
            close();
            return;
        }
    }

    if (target.is_explicit) {
        QPointer<Tab> placeholder = untouched_blank_placeholder();
        close();
        (void)m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), target.is_private, AK::move(target.session_key));
        cleanup_untouched_blank_placeholder(placeholder);
        schedule_persist_tab_tree();
        return;
    }

    // Reuse a blank page if the user is sitting on one in the matching session; otherwise open a new tab so the previous page stays warm on the Desk.
    auto* current = m_tab_under_overlay ? m_tab_under_overlay.data() : m_window.current_tab();
    bool current_matches_session = current
        && current->is_private() == target.is_private
        && current->session_key() == target.session_key
        && (!m_scoped_desk_folder_id.has_value() || m_tab_tree.folder_of(current) == m_scoped_desk_folder_id);
    bool reuse_blank = !force_new_tab && current_matches_session && is_blank_url(current->url());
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

    auto folder_title = item->folder().title.value_or(MUST(String::from_utf8("Untitled"sv)));
    auto root_shelf_session = shelf_item_session(folder_id);

    // Clear any prior folder scope first so new_tab_from_url doesn't attach these pages into an unrelated folder.
    QPointer<Tab> placeholder = untouched_blank_placeholder();
    m_scoped_desk_folder_id.clear();
    close();

    bool activated_first = false;
    auto open_folder_recursive = [&](auto& self, BookmarkItem const& folder_item, Optional<BlujayTabTree::DeskFolderId> parent_desk_folder, bool is_root) -> Optional<BlujayTabTree::DeskFolderId> {
        auto title = folder_item.folder().title.value_or(MUST(String::from_utf8("Untitled"sv)));
        auto direct_session = m_shelf_item_sessions.get(folder_item.id).value_or(ShelfItemSession {});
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
            auto child_override = m_shelf_item_sessions.get(child.id).value_or(ShelfItemSession {});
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
    set_desk_scope_folder(desk_folder_id);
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
    QPointer<Tab> blank_placeholder = in_new_tab ? nullptr : untouched_blank_placeholder();
    bool const reuse_blank_placeholder = blank_placeholder
        && pending_mode == BlujayTabTree::FolderMode::Default
        && !is_in_private_scope()
        && !is_in_isolated_scope()
        && (!m_edit_target_tab || m_edit_target_tab == blank_placeholder);
    bool const open_in_new_tab = !reuse_blank_placeholder && (in_new_tab || (isVisible() && m_mode == Mode::NewTab) || pending_mode != BlujayTabTree::FolderMode::Default || !tab);
    Optional<TargetSession> target_session;
    if (open_in_new_tab)
        target_session = resolve_target_session();
    close();
    if (open_in_new_tab) {
        Optional<WebView::IsPrivate> new_tab_private;
        if (target_session->is_private == WebView::IsPrivate::Yes || target_session->session_key.has_value())
            new_tab_private = target_session->is_private;
        auto& new_tab = m_window.new_tab_from_url(url, Web::HTML::ActivateTab::Yes, BrowserWindow::TabLocation::after_current_tab(), new_tab_private, AK::move(target_session->session_key));
        if (pending_title.has_value())
            m_tab_tree.set_custom_title(&new_tab, *pending_title);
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
    if (auto parsed = URL::Parser::basic_parse(url); parsed.has_value())
        open_shelf_url(*parsed, false);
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
        auto folder_id = current_shelf_target_folder_id();
        if (!folder_id.has_value())
            return;

        bool const expanding = m_collapsed_shelf_folders.contains(*folder_id);
        animate_shelf_folder_toggle(*folder_id, expanding, [&] {
            if (expanding)
                m_collapsed_shelf_folders.remove(*folder_id);
            else
                m_collapsed_shelf_folders.set(*folder_id);
            persist_shelf_state();
            rebuild_rows_keeping_current_item();
        });
        return;
    }

    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        bool const expanding = m_tab_tree.is_folder_collapsed(*folder_id);
        animate_desk_folder_toggle(*folder_id, expanding, [&] {
            m_tab_tree.toggle_folder_collapsed(*folder_id);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
        });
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
    bool const expanding = m_tab_tree.is_collapsed(target);
    animate_desk_tab_toggle(target, expanding, [&] {
        m_tab_tree.toggle_collapsed(target);
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
    });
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
        if (m_collapsed_shelf_folders.contains(folder_id)) {
            animate_shelf_folder_toggle(folder_id, true, [&] {
                m_collapsed_shelf_folders.remove(folder_id);
                persist_shelf_state();
                rebuild_rows_keeping_current_item();
            });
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

    // Desk pane: expand any collapsed row (Desk folder or parent tab) inline first; otherwise step in / promote.
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value() && m_tab_tree.has_folder(*folder_id)) {
        if (m_tab_tree.is_folder_collapsed(*folder_id)) {
            animate_desk_folder_toggle(*folder_id, true, [&] {
                m_tab_tree.set_folder_collapsed(*folder_id, false);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
            });
            return;
        }
    } else if (auto* tab = selected_tab(); tab && m_tab_tree.has_children(tab) && m_tab_tree.is_collapsed(tab)) {
        animate_desk_tab_toggle(tab, true, [&] {
            m_tab_tree.set_collapsed(tab, false);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
        });
        return;
    }

    step_into_selected_folder(true);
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
                animate_shelf_folder_toggle(folder_id, false, [&] {
                    m_collapsed_shelf_folders.set(folder_id);
                    persist_shelf_state();
                    rebuild_rows_keeping_current_item();
                });
                return;
            }
        }
        auto parent_id = item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
        select_shelf_item(parent_id);
        return;
    }

    // Desk pane: when stepped into a Desk folder, step up one level (to parent folder, or Desk root).
    if (m_scoped_desk_folder_id.has_value()) {
        step_out_of_folder();
        return;
    }

    // Main Desk: collapse an expanded Desk folder or parent tab, or jump up to the enclosing parent tab/folder.
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        if (!m_tab_tree.is_folder_collapsed(*folder_id)) {
            animate_desk_folder_toggle(*folder_id, false, [&] {
                m_tab_tree.set_folder_collapsed(*folder_id, true);
                schedule_persist_tab_tree();
                rebuild_rows_keeping_current_item();
            });
            return;
        }
        if (auto parent_folder = m_tab_tree.parent_folder_of(*folder_id); parent_folder.has_value())
            select_desk_folder(*parent_folder);
        return;
    }

    auto* tab = selected_tab();
    if (!tab)
        return;

    if (m_tab_tree.has_children(tab) && !m_tab_tree.is_collapsed(tab)) {
        animate_desk_tab_toggle(tab, false, [&] {
            m_tab_tree.set_collapsed(tab, true);
            schedule_persist_tab_tree();
            rebuild_rows_keeping_current_item();
        });
        return;
    }

    if (auto* parent = parent_tab_of(tab); parent && select_desk_tab(parent))
        return;

    if (auto folder_id = m_tab_tree.folder_of(tab); folder_id.has_value())
        select_desk_folder(*folder_id);
}

bool BlujayOverlay::can_promote_tab_to_folder(Tab const* root, bool from_navigation_key) const
{
    if (!root || !is_live_desk_tab(root))
        return false;

    auto* mutable_root = const_cast<Tab*>(root);
    auto enclosing_folder = m_tab_tree.folder_of(mutable_root);
    if (!enclosing_folder.has_value())
        return true;

    // Never wrap a tab in a subfolder if its enclosing folder has no other direct tabs or subfolders.
    if (m_tab_tree.is_sole_item_in_folder(mutable_root))
        return false;

    // For ad-hoc `→` promotion, don't re-promote the exact root tab that just spawned the current
    // untouched ephemeral folder into a redundant same-named subfolder (`P › P`).
    if (from_navigation_key && !m_ephemeral_promoted_folders.is_empty()) {
        auto const& top = m_ephemeral_promoted_folders.last();
        if (top.folder_id == *enclosing_folder && top.original_root == root)
            return false;
    }

    return true;
}

BlujayOverlay::DeskNavigateInAction BlujayOverlay::desk_navigate_in_action() const
{
    if (m_active_pane != Pane::Desk)
        return DeskNavigateInAction::None;

    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value() && m_tab_tree.has_folder(*folder_id))
        return m_tab_tree.is_folder_collapsed(*folder_id) ? DeskNavigateInAction::Expand : DeskNavigateInAction::StepIn;

    auto* tab = selected_tab();
    if (!tab)
        return DeskNavigateInAction::None;

    if (m_tab_tree.has_children(tab) && m_tab_tree.is_collapsed(tab))
        return DeskNavigateInAction::Expand;

    if (auto existing_folder = m_tab_tree.folder_of(tab); existing_folder.has_value() && m_scoped_desk_folder_id != existing_folder)
        return DeskNavigateInAction::StepIn;

    Tab* root = m_tab_tree.has_children(tab) ? tab : static_cast<Tab*>(m_tab_tree.root_of(tab));
    if (!root)
        root = tab;
    return can_promote_tab_to_folder(root, true) ? DeskNavigateInAction::StepIn : DeskNavigateInAction::None;
}

void BlujayOverlay::step_into_selected_folder(bool allow_auto_revert)
{
    if (m_active_pane != Pane::Desk)
        return;

    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value() && m_tab_tree.has_folder(*folder_id)) {
        auto snapshot = capture_desk_scope_transition();
        set_desk_scope_folder(*folder_id);
        m_tab_tree.set_folder_collapsed(*folder_id, false);
        schedule_persist_tab_tree();
        rebuild_rows();
        update_hint();
        play_desk_scope_transition(1, AK::move(snapshot));
        return;
    }

    auto* tab = selected_tab();
    if (!tab)
        return;

    // If this tab is inside an expanded folder that we haven't stepped into yet, step into that enclosing folder first.
    if (auto existing_folder = m_tab_tree.folder_of(tab); existing_folder.has_value() && m_scoped_desk_folder_id != existing_folder) {
        auto snapshot = capture_desk_scope_transition();
        set_desk_scope_folder(*existing_folder);
        m_tab_tree.set_folder_collapsed(*existing_folder, false);
        schedule_persist_tab_tree();
        rebuild_rows();
        select_desk_tab(tab);
        update_hint();
        play_desk_scope_transition(1, AK::move(snapshot));
        return;
    }

    // Promote this tab (and any direct children, flattened 1 level) into a Desk folder (or subfolder when already inside one) and step into it.
    Tab* root = m_tab_tree.has_children(tab) ? tab : static_cast<Tab*>(m_tab_tree.root_of(tab));
    if (!root)
        root = tab;
    if (!can_promote_tab_to_folder(root, allow_auto_revert))
        return;
    promote_tab_to_folder(root, allow_auto_revert);
}

void BlujayOverlay::promote_tab_to_folder(Tab* root, bool allow_auto_revert)
{
    if (!can_promote_tab_to_folder(root, allow_auto_revert))
        return;

    auto snapshot = capture_desk_scope_transition();

    auto* original_parent_tab = parent_tab_of(root);
    Vector<QPointer<Tab>> original_direct_children;
    for (auto* child_raw : m_tab_tree.direct_children(root)) {
        auto* child = static_cast<Tab*>(child_raw);
        if (child && is_live_desk_tab(child))
            original_direct_children.append(child);
    }

    auto folder_title = ak_string_from_qstring(display_title_for_tab(root));
    auto enclosing_folder = m_tab_tree.folder_of(root);
    auto tab_mode = mode_of_tab(root);
    bool inherits_enclosing = enclosing_folder.has_value()
        && tab_mode == m_tab_tree.folder_mode(*enclosing_folder)
        && (tab_mode == BlujayTabTree::FolderMode::Default || root->session_key() == m_tab_tree.folder_session_key(*enclosing_folder));
    auto root_mode = inherits_enclosing ? BlujayTabTree::FolderMode::Default : tab_mode;
    auto root_session_key = inherits_enclosing ? Optional<String> {} : root->session_key();
    auto folder_id = m_tab_tree.convert_to_folder(root, folder_title, root_mode, AK::move(root_session_key));
    if (folder_id == 0)
        return;

    if (allow_auto_revert) {
        m_ephemeral_promoted_folders.append(EphemeralPromotedFolder {
            .folder_id = folder_id,
            .original_root = root,
            .original_parent_tab = original_parent_tab,
            .original_direct_children = AK::move(original_direct_children),
            .initial_title = AK::move(folder_title),
            .initial_own_mode = root_mode,
            .initial_tab_count = m_tab_tree.folder_tabs_leaves_first(folder_id).size(),
        });
    } else {
        m_ephemeral_promoted_folders.clear();
    }

    set_desk_scope_folder(folder_id);
    schedule_persist_tab_tree();
    notify_desk_changed();
    rebuild_rows();
    update_hint();
    play_desk_scope_transition(1, AK::move(snapshot));
    if (allow_auto_revert) {
        auto nav_out = qstring_from_ak_string(blujay_key_label_for(BlujayCommand::NavigateOut));
        show_toast(tr("Stepped into “%1” — %2 to go back").arg(display_title_for_desk_folder(folder_id), nav_out));
    } else {
        show_toast(enclosing_folder.has_value()
                ? tr("Created subfolder “%1”").arg(display_title_for_desk_folder(folder_id))
                : tr("Created Desk folder “%1”").arg(display_title_for_desk_folder(folder_id)));
    }
}

void BlujayOverlay::step_out_of_folder()
{
    if (!m_scoped_desk_folder_id.has_value())
        return;
    auto parent_scope = m_tab_tree.parent_folder_of(*m_scoped_desk_folder_id);
    step_out_to_folder(parent_scope);
}

void BlujayOverlay::step_out_to_folder(Optional<BlujayTabTree::DeskFolderId> target_scope)
{
    if (!m_scoped_desk_folder_id.has_value())
        return;
    if (target_scope.has_value() && (!m_tab_tree.has_folder(*target_scope) || *target_scope == *m_scoped_desk_folder_id))
        return;

    auto snapshot = capture_desk_scope_transition();

    // Walk up from current scope to target_scope, reverting untouched ad-hoc promoted folders and pruning
    // empty folders along the exited suffix while remembering the direct child of target_scope.
    auto current = m_scoped_desk_folder_id;
    Optional<BlujayTabTree::DeskFolderId> exited_child;
    QPointer<Tab> reverted_root_tab;
    bool did_revert = false;
    while (current.has_value() && current != target_scope) {
        auto next_parent = m_tab_tree.parent_folder_of(*current);
        exited_child = *current;
        if (!m_ephemeral_promoted_folders.is_empty() && m_ephemeral_promoted_folders.last().folder_id == *current) {
            auto ephemeral = m_ephemeral_promoted_folders.take_last();
            Vector<void*> original_children;
            bool all_children_live = true;
            for (auto const& child : ephemeral.original_direct_children) {
                if (!child || !is_live_desk_tab(child)) {
                    all_children_live = false;
                    break;
                }
                original_children.append(child.data());
            }
            if (all_children_live && ephemeral.original_root && is_live_desk_tab(ephemeral.original_root)) {
                void* parent_ptr = (ephemeral.original_parent_tab && is_live_desk_tab(ephemeral.original_parent_tab))
                    ? ephemeral.original_parent_tab.data()
                    : nullptr;
                if (m_tab_tree.revert_promoted_folder(
                        ephemeral.folder_id,
                        ephemeral.original_root.data(),
                        original_children,
                        parent_ptr,
                        ephemeral.initial_title,
                        ephemeral.initial_own_mode,
                        ephemeral.initial_tab_count)) {
                    reverted_root_tab = ephemeral.original_root;
                    did_revert = true;
                    exited_child.clear();
                }
            }
        }
        if (m_tab_tree.has_folder(*current))
            m_tab_tree.prune_folder_if_empty(*current);
        current = next_parent;
    }

    set_desk_scope_folder(target_scope);
    if (did_revert)
        notify_desk_changed();
    if (exited_child.has_value() && m_tab_tree.has_folder(*exited_child)) {
        m_tab_tree.set_folder_collapsed(*exited_child, true);
        schedule_persist_tab_tree();
    } else if (did_revert) {
        schedule_persist_tab_tree();
    }
    rebuild_rows();
    if (exited_child.has_value() && m_tab_tree.has_folder(*exited_child))
        select_desk_folder(*exited_child);
    else if (reverted_root_tab)
        select_desk_tab(reverted_root_tab);
    update_hint();
    play_desk_scope_transition(-1, AK::move(snapshot));
}

Optional<String> BlujayOverlay::append_bookmark_to_shelf_store(BookmarkStore& store, URL::URL const& url, Optional<String> const& title, Optional<String> const& favicon_hash, bool favicon_is_site_fallback, Optional<String> const& parent_folder_id, Optional<size_t> insert_index, bool load_cached_favicon)
{
    Optional<String const&> folder_ref;
    if (parent_folder_id.has_value())
        folder_ref = *parent_folder_id;

    if (load_cached_favicon) {
        Application::bookmarks().add_bookmark({
                                                  .url = url,
                                                  .title = title,
                                                  .favicon_hash = favicon_hash,
                                                  .favicon_is_site_fallback = favicon_is_site_fallback,
                                              },
            folder_ref);
    } else {
        store.add_bookmark(url, title, favicon_hash, folder_ref, favicon_is_site_fallback);
    }

    Optional<String> new_id;
    size_t list_size = 0;
    if (parent_folder_id.has_value()) {
        if (auto parent = store.find_item_by_id(*parent_folder_id); parent.has_value() && parent->is_folder() && !parent->folder().children.is_empty()) {
            list_size = parent->folder().children.size();
            new_id = parent->folder().children.last().id;
        }
    } else if (!store.root_items().is_empty()) {
        list_size = store.root_items().size();
        new_id = store.root_items().last().id;
    }

    if (new_id.has_value() && insert_index.has_value() && list_size > 0 && *insert_index < list_size - 1)
        store.move_item(*new_id, folder_ref, *insert_index);
    return new_id;
}

Optional<String> BlujayOverlay::add_tab_bookmark_to_shelf(Tab const& tab, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    auto title_qstr = display_title_for_tab(&tab);
    Optional<String> title = title_qstr.isEmpty() ? Optional<String> {} : Optional<String> { ak_string_from_qstring(title_qstr) };
    Optional<String> favicon_hash = tab.is_loaded() ? tab.view().favicon_hash() : Optional<String> {};
    bool favicon_is_site_fallback = tab.is_loaded() && tab.view().favicon_is_root();
    return append_bookmark_to_shelf_store(Application::bookmark_store(), tab.url(), title, favicon_hash, favicon_is_site_fallback, target_folder_id, insert_index, true);
}

void BlujayOverlay::save_tab_to_shelf(Tab* tab, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    if (!tab || is_blank_url(tab->url()))
        return;

    auto new_id = add_tab_bookmark_to_shelf(*tab, target_folder_id, insert_index);
    if (new_id.has_value() && record_shelf_item_session(*new_id, mode_of_tab(tab), tab->session_key(), target_folder_id))
        persist_shelf_state();
    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);
    if (new_id.has_value())
        reveal_saved_shelf_item(*new_id, false);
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
        if (auto* t = static_cast<Tab*>(raw); t && !is_blank_url(t->url()))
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

    Optional<String> new_folder_opt = new_folder_id;
    for (auto* t : savable)
        (void)add_tab_bookmark_to_shelf(*t, new_folder_opt);
    if (record_shelf_item_session(new_folder_id, mode_of_tab(root), root->session_key()))
        persist_shelf_state();
    if (target_folder_id.has_value())
        m_collapsed_shelf_folders.remove(*target_folder_id);
    reveal_saved_shelf_item(new_folder_id, true);
    show_toast(tr("Saved %1 tabs to Shelf folder").arg(savable.size()));
}

void BlujayOverlay::save_desk_folder_to_shelf(BlujayTabTree::DeskFolderId folder_id, Optional<String> const& target_folder_id, Optional<size_t> insert_index)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto live_tabs = all_window_tabs();
    auto has_any_savable_tab = [&](BlujayTabTree::DeskFolderId candidate_id) {
        for (auto* raw : m_tab_tree.folder_tabs_preorder(candidate_id, live_tabs)) {
            if (auto* t = static_cast<Tab*>(raw); t && !is_blank_url(t->url()))
                return true;
        }
        return false;
    };
    if (!has_any_savable_tab(folder_id))
        return;

    auto& store = Application::bookmark_store();
    bool shelf_state_dirty = false;
    Optional<String> created_root_folder_id;

    auto save_recursive = [&](auto& self, BlujayTabTree::DeskFolderId current_id, Optional<String> const& parent_shelf_id, Optional<size_t> index, bool is_root) -> void {
        if (!has_any_savable_tab(current_id))
            return;

        Optional<String const&> parent_ref;
        if (parent_shelf_id.has_value())
            parent_ref = *parent_shelf_id;

        auto folder_name = ak_string_from_qstring(display_title_for_desk_folder(current_id));
        auto new_folder_id = store.add_folder(folder_name, parent_ref);
        if (is_root)
            created_root_folder_id = new_folder_id;
        if (index.has_value())
            store.move_item(new_folder_id, parent_ref, *index);

        auto mode = is_root ? m_tab_tree.folder_mode(current_id) : m_tab_tree.own_folder_mode(current_id);
        auto key = is_root ? m_tab_tree.folder_session_key(current_id) : m_tab_tree.own_folder_session_key(current_id);
        if (record_shelf_item_session(new_folder_id, mode, key))
            shelf_state_dirty = true;

        auto effective_folder_mode = m_tab_tree.folder_mode(current_id);
        auto effective_folder_key = m_tab_tree.folder_session_key(current_id);
        Optional<String> new_folder_opt = new_folder_id;
        for (auto* root_tab : m_tab_tree.direct_folder_root_tabs(current_id)) {
            for (auto* raw : m_tab_tree.subtree_preorder(root_tab, live_tabs)) {
                auto* t = static_cast<Tab*>(raw);
                if (!t || is_blank_url(t->url()))
                    continue;
                auto bookmark_id = add_tab_bookmark_to_shelf(*t, new_folder_opt);
                auto tab_mode = mode_of_tab(t);
                if (bookmark_id.has_value() && tab_mode != BlujayTabTree::FolderMode::Default
                    && (tab_mode != effective_folder_mode || t->session_key() != effective_folder_key)) {
                    if (record_shelf_item_session(*bookmark_id, tab_mode, t->session_key()))
                        shelf_state_dirty = true;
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
    if (created_root_folder_id.has_value())
        reveal_saved_shelf_item(*created_root_folder_id, true);
    show_toast(tr("Saved folder “%1” to Shelf").arg(display_title_for_desk_folder(folder_id)));
}

void BlujayOverlay::save_selected_to_shelf(bool whole_branch)
{
    if (auto folder_id = selected_desk_folder_id(); folder_id.has_value()) {
        save_desk_folder_to_shelf(*folder_id);
        return;
    }
    auto* tab = selected_tab();
    if (!tab)
        return;
    if (whole_branch)
        save_branch_to_shelf(tab);
    else
        save_tab_to_shelf(tab);
}

void BlujayOverlay::start_new_folder_edit(Pane pane, Optional<BlujayTabTree::DeskFolderId> desk_parent_folder_id, Optional<String> shelf_parent_folder_id)
{
    set_active_pane(pane, false);
    set_inline_edit_mode(BlujayTabTree::FolderMode::Default);
    m_inline_edit->setPlaceholderText(tr("Folder name (Tab to switch mode)"));
    if (pane == Pane::Desk) {
        m_inline_edit_parent_folder_id.clear();
        auto target_parent = desk_parent_folder_id.has_value() ? desk_parent_folder_id : m_scoped_desk_folder_id;
        if (target_parent.has_value() && !m_tab_tree.has_folder(*target_parent))
            target_parent.clear();
        m_inline_edit_desk_parent_folder_id = target_parent;
        auto prompt = target_parent.has_value()
            ? tr("New subfolder in “%1”:").arg(display_title_for_desk_folder(*target_parent))
            : tr("New Desk folder:");
        start_inline_edit(InlineEditKind::NewDeskFolder, prompt, {});
    } else {
        m_inline_edit_desk_parent_folder_id.clear();
        m_inline_edit_parent_folder_id = shelf_parent_folder_id.has_value() ? shelf_parent_folder_id : current_shelf_target_folder_id();
        auto prompt = shelf_parent_folder_id.has_value() ? tr("New Shelf subfolder:") : tr("New Shelf folder:");
        start_inline_edit(InlineEditKind::NewShelfFolder, prompt, {});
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
        parent_mode = shelf_item_session(*m_inline_edit_parent_folder_id).mode;
    }

    m_inline_mode_normal->setVisible(false);
    m_inline_mode_isolated->setVisible(false);
    m_inline_mode_private->setVisible(false);
    for (auto const& choice : allowed_folder_mode_choices(parent_mode)) {
        if (choice.mode == BlujayTabTree::FolderMode::Default) {
            m_inline_mode_normal->setText(choice.chip_label);
            m_inline_mode_normal->setVisible(true);
        } else if (choice.mode == BlujayTabTree::FolderMode::Isolated) {
            m_inline_mode_isolated->setText(choice.chip_label);
            m_inline_mode_isolated->setVisible(true);
        } else if (choice.mode == BlujayTabTree::FolderMode::Private) {
            m_inline_mode_private->setText(choice.chip_label);
            m_inline_mode_private->setVisible(true);
        }
    }
    if (auto clamped = clamp_child_folder_mode(parent_mode, m_inline_edit_mode); clamped != m_inline_edit_mode)
        set_inline_edit_mode(clamped);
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
    update_shelf_layout();
    apply_theme();
    update_hint();
}

void BlujayOverlay::start_in_place_edit(InlineEditKind kind, QRect const& target_rect, QString const& initial_text, BlujayOverlayList* list, int row, OverlayRowDelegate::EditingMode editing_mode)
{
    m_desk_rows->stop_animations();
    m_shelf_rows->stop_animations();
    m_desk_header->stop_animations();
    m_inline_edit_kind = kind;
    m_inline_edit_is_in_place = true;
    m_desk_delegate->set_editing_row(list == m_desk_rows ? row : -1, editing_mode);
    m_shelf_delegate->set_editing_row(list == m_shelf_rows ? row : -1, editing_mode);
    if (list)
        list->viewport()->update();

    bool is_address_edit = editing_mode == OverlayRowDelegate::EditingMode::Address;
    bool is_scope_edit = !list && kind == InlineEditKind::RenameDeskFolder;
    if (!is_address_edit)
        m_in_place_edit->setPlaceholderText({});
    m_in_place_edit->setProperty("addressEdit", is_address_edit);
    m_in_place_edit->setProperty("scopeEdit", is_scope_edit);
    m_in_place_edit->style()->unpolish(m_in_place_edit);
    m_in_place_edit->style()->polish(m_in_place_edit);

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

    if (list == m_shelf_rows && is_shelf_compact()) {
        m_inline_edit_kind = kind;
        update_shelf_layout(false);
        if (layout())
            layout()->activate();
    }

    list->scrollToItem(item);
    auto* delegate = list == m_desk_rows ? m_desk_delegate : m_shelf_delegate;
    auto index = list->indexFromItem(item);
    auto item_rect = list->visualItemRect(item);
    auto title_rect = delegate->title_rect_for(item_rect, index);
    auto top_left = list->viewport()->mapTo(this, title_rect.topLeft());
    start_in_place_edit(kind, QRect(top_left, title_rect.size()), initial_text, list, list->row(item), OverlayRowDelegate::EditingMode::Rename);
}

void BlujayOverlay::start_in_place_address_edit_for_current_row(InlineEditKind kind, QString const& initial_text, QString const& placeholder)
{
    auto* list = active_list();
    auto* item = list->currentItem();
    if (!item || !(item->flags() & Qt::ItemIsSelectable))
        return;

    if (list == m_shelf_rows && is_shelf_compact()) {
        m_inline_edit_kind = kind;
        update_shelf_layout(false);
        if (layout())
            layout()->activate();
    }

    auto row = list->row(item);
    auto* delegate = list == m_desk_rows ? m_desk_delegate : m_shelf_delegate;
    m_desk_delegate->set_editing_row(list == m_desk_rows ? row : -1, OverlayRowDelegate::EditingMode::Address);
    m_shelf_delegate->set_editing_row(list == m_shelf_rows ? row : -1, OverlayRowDelegate::EditingMode::Address);
    list->doItemsLayout();
    list->scrollToItem(item);

    auto index = list->indexFromItem(item);
    auto item_rect = list->visualItemRect(item);
    auto edit_rect = delegate->address_edit_rect_for(item_rect, index);
    auto top_left = list->viewport()->mapTo(this, edit_rect.topLeft());
    m_in_place_edit->setPlaceholderText(placeholder);
    start_in_place_edit(kind, QRect(top_left, edit_rect.size()), initial_text, list, row, OverlayRowDelegate::EditingMode::Address);
}

void BlujayOverlay::commit_inline_edit(bool from_focus_out)
{
    auto kind = m_inline_edit_kind;
    auto mode = m_inline_edit_mode;
    auto text = (m_inline_edit_is_in_place ? m_in_place_edit->text() : m_inline_edit->text()).trimmed();
    auto shelf_id = m_inline_edit_shelf_id;
    auto parent_folder_id = m_inline_edit_parent_folder_id;
    auto desk_parent_folder_id = m_inline_edit_desk_parent_folder_id;
    auto desk_folder_id = m_inline_edit_desk_folder_id;
    auto target_tab = m_inline_edit_tab;

    Optional<URL::URL> edited_shelf_url;
    if (kind == InlineEditKind::EditShelfItemAddress && !text.isEmpty()) {
        edited_shelf_url = WebView::sanitize_url(ak_string_from_qstring(text));
        if (!edited_shelf_url.has_value()) {
            if (!from_focus_out) {
                show_toast(tr("Enter a valid address"));
                auto* editor = m_inline_edit_is_in_place ? m_in_place_edit : m_inline_edit;
                editor->setFocus(Qt::ShortcutFocusReason);
                editor->selectAll();
                return;
            }
            show_toast(tr("Invalid address"));
        }
    }

    cancel_inline_edit();

    if (kind == InlineEditKind::NewDeskFolder) {
        if (desk_parent_folder_id.has_value() && !m_tab_tree.has_folder(*desk_parent_folder_id))
            desk_parent_folder_id.clear();
        auto parent_effective_mode = desk_parent_folder_id.has_value()
            ? m_tab_tree.folder_mode(*desk_parent_folder_id)
            : BlujayTabTree::FolderMode::Default;
        mode = clamp_child_folder_mode(parent_effective_mode, mode);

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

        if (m_scoped_desk_folder_id.has_value() && m_scoped_desk_folder_id != desk_parent_folder_id)
            m_tab_tree.prune_folder_if_empty(*m_scoped_desk_folder_id);
        auto snapshot = capture_desk_scope_transition();
        auto folder_id = m_tab_tree.create_empty_folder(folder_title, mode, AK::move(session_key), desk_parent_folder_id);
        set_desk_scope_folder(folder_id);
        set_active_pane(Pane::Desk, false);
        start_editing(Mode::NewTab, false);
        play_desk_scope_transition(1, AK::move(snapshot));
        return;
    }
    if (kind == InlineEditKind::NewShelfFolder) {
        if (text.isEmpty())
            return;
        auto parent_effective_mode = parent_folder_id.has_value()
            ? shelf_item_session(*parent_folder_id).mode
            : BlujayTabTree::FolderMode::Default;
        mode = clamp_child_folder_mode(parent_effective_mode, mode);
        Optional<String const&> parent_ref;
        if (parent_folder_id.has_value())
            parent_ref = *parent_folder_id;
        auto new_folder_id = Application::bookmark_store().add_folder(ak_string_from_qstring(text), parent_ref);
        if (record_shelf_item_session(new_folder_id, mode))
            persist_shelf_state();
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
                push_undo_entry(UndoEditedShelfItem {
                    .id = id,
                    .is_folder = true,
                    .edited_address = false,
                    .previous_url = {},
                    .previous_title = item->folder().title,
                    .previous_favicon_hash = {},
                    .previous_favicon_is_site_fallback = false,
                });
                store.edit_folder(id, new_title);
            }
        } else {
            if (item->bookmark().title != new_title) {
                auto const& bookmark = item->bookmark();
                push_undo_entry(UndoEditedShelfItem {
                    .id = id,
                    .is_folder = false,
                    .edited_address = false,
                    .previous_url = bookmark.url,
                    .previous_title = bookmark.title,
                    .previous_favicon_hash = bookmark.favicon_hash,
                    .previous_favicon_is_site_fallback = bookmark.favicon_is_site_fallback,
                });
                store.edit_bookmark(id, bookmark.url, new_title, bookmark.favicon_hash, bookmark.favicon_is_site_fallback);
            }
        }
        show_toast(tr("Renamed to “%1”").arg(text));
    } else if (kind == InlineEditKind::EditShelfItemAddress) {
        if (!edited_shelf_url.has_value() || shelf_id.isEmpty())
            return;
        auto& store = Application::bookmark_store();
        auto id = ak_string_from_qstring(shelf_id);
        auto item = store.find_item_by_id(id);
        if (!item.has_value() || !item->is_bookmark())
            return;
        auto const& bookmark = item->bookmark();
        if (bookmark.url == *edited_shelf_url)
            return;

        push_undo_entry(UndoEditedShelfItem {
            .id = id,
            .is_folder = false,
            .edited_address = true,
            .previous_url = bookmark.url,
            .previous_title = bookmark.title,
            .previous_favicon_hash = bookmark.favicon_hash,
            .previous_favicon_is_site_fallback = bookmark.favicon_is_site_fallback,
        });

        Optional<String> next_favicon_hash = bookmark.favicon_hash;
        bool next_favicon_is_site_fallback = bookmark.favicon_is_site_fallback;
        if (!bookmark.url.equals(*edited_shelf_url, URL::ExcludeFragment::Yes)) {
            next_favicon_hash.clear();
            next_favicon_is_site_fallback = false;
            auto& history = Application::history_store();
            auto& favicon_store = Application::favicon_store(WebView::IsPrivate::No);
            if (auto entry = history.entry_for_url(*edited_shelf_url); entry.has_value() && entry->favicon_png.has_value() && !entry->favicon_root_site.has_value()) {
                next_favicon_hash = favicon_store.add_favicon(*entry->favicon_png);
            } else if (auto root_icon = history.root_favicon_for_url(*edited_shelf_url); root_icon.has_value()) {
                next_favicon_hash = favicon_store.add_favicon(*root_icon);
                next_favicon_is_site_fallback = next_favicon_hash.has_value();
            }
        }

        store.edit_bookmark(id, *edited_shelf_url, bookmark.title, AK::move(next_favicon_hash), next_favicon_is_site_fallback);
        select_shelf_item(shelf_id);
        show_toast(tr("Updated address — press U to undo"));
    } else if (kind == InlineEditKind::RenameDeskTab) {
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
        show_toast(text.isEmpty() ? tr("Reset tab name") : tr("Renamed to “%1”").arg(text));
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
        show_toast(tr("Renamed to “%1”").arg(text));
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
    bool had_expanded_desk = m_desk_delegate->editing_mode() == OverlayRowDelegate::EditingMode::Address;
    bool had_expanded_shelf = m_shelf_delegate->editing_mode() == OverlayRowDelegate::EditingMode::Address;
    m_inline_edit_bar->hide();
    m_in_place_edit->hide();
    m_in_place_edit->setPlaceholderText({});
    m_desk_delegate->set_editing_row(-1);
    m_shelf_delegate->set_editing_row(-1);
    if (had_expanded_desk)
        m_desk_rows->doItemsLayout();
    if (had_expanded_shelf)
        m_shelf_rows->doItemsLayout();
    m_desk_header->set_editing_scope(false);
    m_desk_rows->viewport()->update();
    m_shelf_rows->viewport()->update();
    update_shelf_layout();
    apply_theme();
    update_hint();
    if (isVisible())
        reclaim_focus();
}

BlujayOverlay::DroppedTabSessionAction BlujayOverlay::resolve_dropped_tab_session(BlujayTabTree::FolderMode dragged_mode, BlujayTabTree::FolderMode dest_mode, Optional<String> const& dest_session_key)
{
    // Monotonic session rules on drag-and-drop:
    // - Non-Private -> Private: reopen in destination's Private session and erase history.
    // - Normal -> Isolated: reopen in destination's Isolated container.
    // - Already Isolated or Private moving to a non-Private destination: keep its existing live session intact.
    if (dest_mode == BlujayTabTree::FolderMode::Private && dragged_mode != BlujayTabTree::FolderMode::Private) {
        return {
            .should_reopen = true,
            .is_private = WebView::IsPrivate::Yes,
            .session_key = dest_session_key,
            .erase_history = true,
        };
    }
    if (dragged_mode == BlujayTabTree::FolderMode::Default && dest_mode == BlujayTabTree::FolderMode::Isolated) {
        return {
            .should_reopen = true,
            .is_private = WebView::IsPrivate::No,
            .session_key = dest_session_key,
            .erase_history = false,
        };
    }
    return {};
}

void BlujayOverlay::handle_desk_drop_on_desk(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement placement)
{
    auto* dragged = tab_from_pointer_value(dragged_tab_ptr);
    if (!dragged)
        return;

    auto const dragged_mode = mode_of_tab(dragged);

    auto reconcile_for_destination = [&](BlujayTabTree::FolderMode dest_mode, Optional<String> const& dest_key, bool is_folder_target, QString& out_toast) -> Tab* {
        auto action = resolve_dropped_tab_session(dragged_mode, dest_mode, dest_key);
        if (!action.should_reopen)
            return dragged;
        auto* reopened = reopen_tab_in_session(*dragged, action.is_private, action.session_key, action.erase_history);
        if (!reopened)
            return nullptr;
        if (action.is_private == WebView::IsPrivate::Yes)
            out_toast = is_folder_target ? tr("Moved into Private folder (erased from history)") : tr("Moved into Private session (erased from history)");
        else
            out_toast = is_folder_target ? tr("Moved into Isolated folder") : tr("Moved into Isolated session");
        return reopened;
    };

    auto place_into_folder = [&](BlujayTabTree::DeskFolderId folder_id, bool announce_move) {
        QString toast;
        auto* tab_to_place = reconcile_for_destination(m_tab_tree.folder_mode(folder_id), m_tab_tree.folder_session_key(folder_id), true, toast);
        if (!tab_to_place)
            return;
        m_tab_tree.add_to_folder(tab_to_place, folder_id, BlujayTabTree::InsertPosition::Last);
        schedule_persist_tab_tree();
        rebuild_rows_keeping_current_item();
        if (!toast.isEmpty())
            show_toast(toast);
        else if (announce_move)
            show_toast(tr("Moved into “%1”").arg(display_title_for_desk_folder(folder_id)));
    };

    if (!target_item) {
        // Dropped in empty space: pull out to a loose top-level tab (or peer inside current scoped folder).
        if (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id)) {
            place_into_folder(*m_scoped_desk_folder_id, false);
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

    auto const target_folder = m_tab_tree.folder_of(target);
    auto* target_parent = parent_tab_of(target);

    // Dropping Onto a tab inherits that tab's session; dropping Above/Below inherits the enclosing parent/folder scope
    // (never a sibling's standalone Isolated/Private session on a Normal Desk).
    auto dest_mode = BlujayTabTree::FolderMode::Default;
    Optional<String> dest_session;
    bool is_folder_dest = false;
    if (placement == DropPlacement::Onto) {
        dest_mode = mode_of_tab(target);
        dest_session = target->session_key();
        if (dest_mode != BlujayTabTree::FolderMode::Private && target_folder.has_value() && m_tab_tree.is_folder_private(*target_folder)) {
            dest_mode = BlujayTabTree::FolderMode::Private;
            dest_session = m_tab_tree.folder_session_key(*target_folder);
        }
    } else if (target_parent) {
        dest_mode = mode_of_tab(target_parent);
        dest_session = target_parent->session_key();
    } else if (target_folder.has_value()) {
        dest_mode = m_tab_tree.folder_mode(*target_folder);
        dest_session = m_tab_tree.folder_session_key(*target_folder);
        is_folder_dest = true;
    }

    QString toast;
    auto* tab_to_place = reconcile_for_destination(dest_mode, dest_session, is_folder_dest, toast);
    if (!tab_to_place)
        return;

    if (placement == DropPlacement::Onto) {
        m_tab_tree.attach_child(tab_to_place, target, BlujayTabTree::InsertPosition::Last);
        m_tab_tree.set_collapsed(target, false);
        if (toast.isEmpty())
            toast = tr("Nested tab");
    } else if (target_parent || target_folder.has_value()) {
        m_tab_tree.attach_sibling(tab_to_place, target);
    } else {
        m_tab_tree.make_top_level(tab_to_place);
    }

    schedule_persist_tab_tree();
    rebuild_rows_keeping_current_item();
    if (!toast.isEmpty())
        show_toast(toast);
}

void BlujayOverlay::handle_desk_folder_drop_on_desk(BlujayTabTree::DeskFolderId dragged_folder_id, QListWidgetItem* target_item, DropPlacement placement)
{
    if (!m_tab_tree.has_folder(dragged_folder_id))
        return;

    Optional<BlujayTabTree::DeskFolderId> dest_parent;
    if (!target_item) {
        if (m_scoped_desk_folder_id.has_value() && m_tab_tree.has_folder(*m_scoped_desk_folder_id))
            dest_parent = *m_scoped_desk_folder_id;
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
    auto session_action = resolve_dropped_tab_session(old_effective_mode, dest_effective_mode, dest_effective_key);

    QString toast_message;
    if (session_action.should_reopen && session_action.is_private == WebView::IsPrivate::Yes) {
        // Moving a non-Private folder into a Private folder tightens its tabs into that Private session and erases history.
        m_tab_tree.set_folder_mode(dragged_folder_id, BlujayTabTree::FolderMode::Default, {});
        m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
        reopen_inheriting_folder_tabs(dragged_folder_id, old_effective_mode, old_effective_key, BlujayTabTree::FolderMode::Private, dest_effective_key, true);
        toast_message = tr("Moved into Private folder (erased from history)");
    } else if (own_mode == BlujayTabTree::FolderMode::Default) {
        if (old_effective_mode == dest_effective_mode && old_effective_key == dest_effective_key) {
            m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
        } else if (session_action.should_reopen) {
            m_tab_tree.move_folder(dragged_folder_id, dest_parent, BlujayTabTree::InsertPosition::Last);
            reopen_inheriting_folder_tabs(dragged_folder_id, old_effective_mode, old_effective_key, dest_effective_mode, dest_effective_key, false);
            toast_message = tr("Moved into Isolated folder");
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

BlujayOverlay::ShelfDropTarget BlujayOverlay::resolve_shelf_drop_target(QListWidgetItem* target_item, DropPlacement placement) const
{
    ShelfDropTarget result;
    if (!target_item)
        return result;

    auto kind = static_cast<RowKind>(target_item->data(ROW_KIND_ROLE).toInt());
    if (kind == RowKind::ShelfFolder && placement == DropPlacement::Onto) {
        result.folder_id = ak_string_from_qstring(target_item->data(ROW_SHELF_ID_ROLE).toString());
    } else if (kind == RowKind::ShelfFolder || kind == RowKind::Bookmark) {
        auto parent_qstr = target_item->data(ROW_SHELF_PARENT_ID_ROLE).toString();
        if (!parent_qstr.isEmpty())
            result.folder_id = ak_string_from_qstring(parent_qstr);
        int idx = target_item->data(ROW_SHELF_SIBLING_INDEX_ROLE).toInt();
        result.insert_index = static_cast<size_t>(placement == DropPlacement::Below ? idx + 1 : idx);
    }
    return result;
}

void BlujayOverlay::handle_desk_drop_on_shelf(quintptr dragged_tab_ptr, QListWidgetItem* target_item, DropPlacement placement)
{
    auto* dragged = tab_from_pointer_value(dragged_tab_ptr);
    if (!dragged)
        return;

    auto target = resolve_shelf_drop_target(target_item, placement);
    save_tab_to_shelf(dragged, target.folder_id, target.insert_index);
}

void BlujayOverlay::handle_desk_folder_drop_on_shelf(BlujayTabTree::DeskFolderId folder_id, QListWidgetItem* target_item, DropPlacement placement)
{
    if (!m_tab_tree.has_folder(folder_id))
        return;

    auto target = resolve_shelf_drop_target(target_item, placement);
    save_desk_folder_to_shelf(folder_id, target.folder_id, target.insert_index);
}

void BlujayOverlay::handle_shelf_drop_on_shelf(String const& dragged_id, QListWidgetItem* target_item, DropPlacement placement)
{
    auto& store = Application::bookmark_store();
    if (target_item && ak_string_from_qstring(target_item->data(ROW_SHELF_ID_ROLE).toString()) == dragged_id)
        return;

    auto target = resolve_shelf_drop_target(target_item, placement);
    size_t target_index = store.root_items().size();
    if (target.insert_index.has_value()) {
        target_index = *target.insert_index;
    } else if (target.folder_id.has_value()) {
        if (auto folder = store.find_item_by_id(*target.folder_id); folder.has_value() && folder->is_folder())
            target_index = folder->folder().children.size();
        m_collapsed_shelf_folders.remove(*target.folder_id);
    }

    Optional<String const&> folder_ref;
    if (target.folder_id.has_value())
        folder_ref = *target.folder_id;

    store.move_item(dragged_id, folder_ref, target_index);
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
        auto recent_tabs = tabs_by_recency_raw();

        BlujayTabTree::DeskOrderOptions options;
        options.scope_folder_id = m_scoped_desk_folder_id;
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

Vector<BookmarkItem const*> BlujayOverlay::numbered_shelf_items(Vector<BookmarkItem> const& items, Optional<String> const& active_folder_id)
{
    Vector<BookmarkItem> const* sibling_items = &items;

    if (active_folder_id.has_value()) {
        auto find_folder = [&](auto& self, Vector<BookmarkItem> const& nodes) -> Vector<BookmarkItem> const* {
            for (auto const& entry : nodes) {
                if (!entry.is_folder())
                    continue;
                if (entry.id == *active_folder_id)
                    return &entry.folder().children;
                if (auto const* nested = self(self, entry.folder().children))
                    return nested;
            }
            return nullptr;
        };
        sibling_items = find_folder(find_folder, items);
        if (!sibling_items)
            return {};
    }

    Vector<BookmarkItem const*> result;
    auto count = min<size_t>(sibling_items->size(), 9);
    result.ensure_capacity(count);
    for (size_t i = 0; i < count; ++i)
        result.append(&(*sibling_items)[i]);
    return result;
}

BookmarkItem const* BlujayOverlay::find_numbered_shelf_item(Vector<BookmarkItem> const& items, Optional<String> const& active_folder_id, int number)
{
    if (number < 1 || number > 9)
        return nullptr;
    auto numbered = numbered_shelf_items(items, active_folder_id);
    return static_cast<size_t>(number) <= numbered.size() ? numbered[static_cast<size_t>(number - 1)] : nullptr;
}

bool BlujayOverlay::reset_shelf_number_scope_state(ShelfNumberScope& scope, HashTable<String>& collapsed_folders)
{
    if (!scope.is_active() && scope.temporarily_expanded_folders.is_empty() && !scope.held_ctrl)
        return false;
    for (auto const& folder_id : scope.temporarily_expanded_folders)
        collapsed_folders.set(folder_id);
    scope.temporarily_expanded_folders.clear();
    scope.active_folder_id.clear();
    scope.held_ctrl = false;
    return true;
}

BlujayOverlay::ShelfNumberActivation BlujayOverlay::step_shelf_number_scope(
    ShelfNumberScope& scope,
    Vector<BookmarkItem> const& root_items,
    HashTable<String>& collapsed_folders,
    int number,
    bool with_ctrl,
    bool expand_collapsed_folders)
{
    auto const* target = find_numbered_shelf_item(root_items, scope.active_folder_id, number);
    if (!target)
        return {};

    if (target->is_folder()) {
        if (target->folder().children.is_empty())
            return {};
        if (expand_collapsed_folders && collapsed_folders.contains(target->id)) {
            collapsed_folders.remove(target->id);
            scope.temporarily_expanded_folders.append(target->id);
        }
        scope.active_folder_id = target->id;
        scope.held_ctrl = with_ctrl;
        return { ShelfNumberActivation::Kind::DrilledIntoFolder, target };
    }

    reset_shelf_number_scope_state(scope, collapsed_folders);
    return { ShelfNumberActivation::Kind::OpenBookmark, target };
}

bool BlujayOverlay::reset_shelf_number_scope(bool rebuild)
{
    Optional<String> outermost_temp_folder;
    if (rebuild && isVisible() && !m_shelf_number_scope.temporarily_expanded_folders.is_empty())
        outermost_temp_folder = m_shelf_number_scope.temporarily_expanded_folders.first();

    if (outermost_temp_folder.has_value()) {
        bool did_reset = false;
        animate_shelf_folder_toggle(*outermost_temp_folder, false, [&] {
            did_reset = reset_shelf_number_scope_state(m_shelf_number_scope, m_collapsed_shelf_folders);
            if (did_reset) {
                update_hint();
                rebuild_rows_keeping_selection();
            }
        });
        return did_reset;
    }

    if (!reset_shelf_number_scope_state(m_shelf_number_scope, m_collapsed_shelf_folders))
        return false;
    if (rebuild && isVisible()) {
        update_hint();
        rebuild_rows_keeping_selection();
    }
    return true;
}

void BlujayOverlay::scroll_shelf_to_active_number_folder()
{
    if (!m_shelf_number_scope.is_active())
        return;

    auto active_id = qstring_from_ak_string(*m_shelf_number_scope.active_folder_id);
    QListWidgetItem* folder_item = nullptr;
    QListWidgetItem* last_numbered_item = nullptr;
    for (int row = 0; row < m_shelf_rows->count(); ++row) {
        auto* item = m_shelf_rows->item(row);
        if (!folder_item && item->data(ROW_SHELF_ID_ROLE).toString() == active_id)
            folder_item = item;
        if (item->data(ROW_NUMBER_ROLE).toInt() > 0)
            last_numbered_item = item;
    }
    if (last_numbered_item)
        m_shelf_rows->scrollToItem(last_numbered_item, QAbstractItemView::EnsureVisible);
    if (folder_item)
        m_shelf_rows->scrollToItem(folder_item, QAbstractItemView::EnsureVisible);
}

void BlujayOverlay::activate_shelf_number(int number, bool with_ctrl)
{
    if (m_inline_edit_kind != InlineEditKind::None || m_mode == Mode::Switcher)
        return;

    bool expand_collapsed = isVisible() && !m_is_editing;
    size_t const prev_temp_expanded_count = m_shelf_number_scope.temporarily_expanded_folders.size();
    auto activation = step_shelf_number_scope(
        m_shelf_number_scope,
        Application::bookmark_store().root_items(),
        m_collapsed_shelf_folders,
        number,
        with_ctrl,
        expand_collapsed);
    if (activation.kind == ShelfNumberActivation::Kind::NoOp)
        return;

    if (activation.kind == ShelfNumberActivation::Kind::DrilledIntoFolder) {
        if (expand_collapsed) {
            bool const did_expand_folder = m_shelf_number_scope.temporarily_expanded_folders.size() > prev_temp_expanded_count;
            auto expanded_id = (did_expand_folder && activation.target) ? Optional<String> { activation.target->id } : Optional<String> {};
            update_hint();
            rebuild_rows_keeping_selection();
            scroll_shelf_to_active_number_folder();
            if (expanded_id.has_value() && !SystemAppearance::prefers_reduced_motion()) {
                if (int row_after = find_shelf_row_by_id(qstring_from_ak_string(*expanded_id)); row_after >= 0)
                    m_shelf_rows->animate_expand(row_after);
            }
        } else if (!isVisible() && m_command_mode && activation.target && activation.target->is_folder()) {
            auto title = activation.target->folder().title.has_value()
                ? qstring_from_ak_string(*activation.target->folder().title)
                : tr("Folder");
            show_toast(tr("Shelf: %1 — press 1–9").arg(title));
        }
        return;
    }

    auto item_session = shelf_item_session(activation.target->id);
    auto url = activation.target->bookmark().url;
    m_pending_new_tab_mode = BlujayTabTree::FolderMode::Default;
    m_mode = Mode::CurrentTab;
    open_shelf_url(url, false, item_session);
}

void BlujayOverlay::run_command(BlujayBinding const& binding, bool ctrl)
{
    dismiss_new_tab_tip();
    auto* tab = m_window.current_tab();
    auto has_page = tab && tab->is_loaded();

    switch (binding.command) {
    case BlujayCommand::EditAddress:
        start_editing(Mode::CurrentTab, true);
        return;
    case BlujayCommand::NewTabAddress:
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
    case BlujayCommand::EditShelfAddress:
        edit_selected_shelf_item_address();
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
            trigger_history_navigation(-1, false);
        return;
    case BlujayCommand::Forward:
        if (m_forward_button->isEnabled())
            trigger_history_navigation(1, false);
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
        activate_shelf_number(binding.argument, ctrl);
        return;
    case BlujayCommand::ToggleMute:
        toggle_mute_selected_tab();
        return;
    case BlujayCommand::ToggleCommandMode:
        toggle_command_mode();
        return;
    case BlujayCommand::ShowShortcuts:
        open_page("about:shortcuts"sv);
        return;
    case BlujayCommand::Close:
        if (m_shelf_number_scope.is_active()) {
            reset_shelf_number_scope(true);
            return;
        }
        close();
        return;
    }
}

void BlujayOverlay::run_command_from_page(BlujayBinding const& binding, bool ctrl)
{
    auto* tab = m_window.current_tab();
    auto has_page = tab && tab->is_loaded();

    switch (binding.command) {
    case BlujayCommand::ToggleCommandMode:
        toggle_command_mode();
        return;
    case BlujayCommand::EditAddress:
        open(Mode::CurrentTab, Focus::Address);
        return;
    case BlujayCommand::NewTabAddress:
        open(Mode::NewTab);
        return;
    case BlujayCommand::NewPrivateTab:
        open(Mode::NewTab, Focus::Address, BlujayTabTree::FolderMode::Private);
        return;
    case BlujayCommand::NewIsolatedTab:
        open(Mode::NewTab, Focus::Address, BlujayTabTree::FolderMode::Isolated);
        return;
    case BlujayCommand::SaveToShelf:
        save_tab_to_shelf(tab);
        return;
    case BlujayCommand::SaveBranchToShelf:
        save_branch_to_shelf(tab);
        return;
    case BlujayCommand::NewFolder:
        open(Mode::CurrentTab, Focus::Commands);
        start_new_folder_edit(Pane::Desk);
        return;
    case BlujayCommand::RenameItem:
        open(Mode::CurrentTab, Focus::Commands);
        rename_selected_item();
        return;
    case BlujayCommand::CloseTab:
        close_tab(tab);
        return;
    case BlujayCommand::CloseBranch:
        close_tab_branch(tab);
        return;
    case BlujayCommand::Undo:
        undo();
        return;
    case BlujayCommand::ReopenClosedTab:
        Application::the().reopen_recently_closed_tab(&m_window);
        return;
    case BlujayCommand::Reload:
    case BlujayCommand::HardReload:
        if (has_page)
            tab->view().reload(binding.command == BlujayCommand::HardReload ? WebView::BypassCache::Yes : WebView::BypassCache::No);
        return;
    case BlujayCommand::CopyUrl:
        copy_current_url();
        return;
    case BlujayCommand::CopyMarkdown:
        copy_tab_as_markdown(tab);
        return;
    case BlujayCommand::ExportMarkdown:
        export_markdown_to_clipboard();
        return;
    case BlujayCommand::SaveMarkdownFile:
        save_markdown_to_file();
        return;
    case BlujayCommand::PasteAddress: {
        auto raw_text = QGuiApplication::clipboard()->text();
        if (try_import_pasted_markdown(raw_text, true))
            return;
        auto text = clean_pasted_address(raw_text);
        if (text.isEmpty())
            return;
        open(Mode::NewTab);
        m_location->setText(text);
        rebuild_rows();
        query_history();
        return;
    }
    case BlujayCommand::FindInPage:
        m_window.show_find_in_page();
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
        Application::the().open_new_window(WebView::IsPrivate::No);
        return;
    case BlujayCommand::NewPrivateFolder:
        create_new_private_folder();
        return;
    case BlujayCommand::ZoomIn:
    case BlujayCommand::ZoomOut:
    case BlujayCommand::ResetZoom:
        if (!has_page)
            return;
        if (binding.command == BlujayCommand::ZoomIn)
            tab->view().zoom_in();
        else if (binding.command == BlujayCommand::ZoomOut)
            tab->view().zoom_out();
        else
            tab->view().reset_zoom();
        return;
    case BlujayCommand::GoToShelfItem:
        activate_shelf_number(binding.argument, ctrl);
        return;
    case BlujayCommand::ToggleMute:
        if (has_page) {
            bool was_muted = tab->view().page_mute_state() == Web::HTML::MuteState::Muted;
            tab->view().toggle_page_mute_state();
            show_toast(was_muted ? tr("Unmuted") : tr("Muted"));
        }
        return;
    case BlujayCommand::ShowShortcuts:
        open_page("about:shortcuts"sv);
        return;
    default:
        return;
    }
}

QString BlujayOverlay::address_of(Tab const* tab) const
{
    return tab && !is_blank_url(tab->url()) ? qstring_from_ak_string(tab->url().serialize()) : QString {};
}

void BlujayOverlay::refresh_after_tab_change()
{
    ++m_tab_change_refresh_generation;
    m_tab_change_refresh_is_pending = false;

    auto* current = m_window.current_tab();
    bool had_extension_popover = m_extension_popover != nullptr;
    if (m_extension_popover && (!current || !current->is_loaded() || m_extension_popover->owner_view_id() != current->view().view_id()))
        dismiss_extension_popover();
    update_sharing_pill();
    if (!isVisible())
        return;

    if (current != m_tab_under_overlay) {
        // If an open extension popup opened or activated another tab (e.g. an extension's dashboard/options page),
        // close the overlay so the user lands directly on the newly opened tab.
        if (had_extension_popover && !m_extension_popover) {
            close();
            return;
        }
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
        update_extension_actions();
#if defined(AK_OS_MACOS)
        raise();
        m_backdrop.sync_theme(m_colors.is_dark);
#endif
        update();
    }

    auto desk_row = m_desk_rows->currentRow();
    auto shelf_row = m_shelf_rows->currentRow();
    rebuild_rows();
    select_nearest_row(m_desk_rows, desk_row);
    if (!m_desk_rows->currentItem() && m_active_pane == Pane::Desk)
        move_selection(-1);
    select_nearest_row(m_shelf_rows, shelf_row);
    if (!m_is_closing_tab_batch && m_pending_desk_removal_ready && m_pending_desk_removal_snapshot.has_value()) {
        auto snapshot = m_pending_desk_removal_snapshot.release_value();
        m_pending_desk_removal_ready = false;
        m_desk_rows->animate_rows_removed(AK::move(snapshot));
    }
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

bool BlujayOverlay::handle_overlay_key(QKeyEvent& event)
{
    auto command = blujay_editing_command_for(event);
    if (!command.has_value())
        return false;

    auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    switch (*command) {
    case BlujayCommand::Close:
        if (m_inline_edit_kind != InlineEditKind::None)
            cancel_inline_edit();
        else if (m_is_editing)
            stop_editing();
        else
            close();
        return true;
    case BlujayCommand::SelectNext:
        move_selection(1);
        return true;
    case BlujayCommand::SelectPrevious:
        move_selection(-1);
        return true;
    case BlujayCommand::SelectPageDown:
        move_selection(8);
        return true;
    case BlujayCommand::SelectPageUp:
        move_selection(-8);
        return true;
    case BlujayCommand::SwitchPane:
        if (m_mode == Mode::Switcher) {
            bool backward = event.key() == Qt::Key_Backtab || (modifiers & Qt::ShiftModifier);
            move_selection(backward ? -1 : 1);
        } else {
            switch_pane();
        }
        return true;
    case BlujayCommand::Activate:
        activate_selected_row(modifiers == Qt::ControlModifier);
        return true;
    case BlujayCommand::CloseTab:
        close_selected_tab();
        return true;
    case BlujayCommand::Back:
        if (m_back_button->isEnabled())
            trigger_history_navigation(-1, false);
        return true;
    case BlujayCommand::Forward:
        if (m_forward_button->isEnabled())
            trigger_history_navigation(1, false);
        return true;
    case BlujayCommand::Reload:
        if (m_reload_button->isEnabled())
            m_reload_button->click();
        return true;
    default:
        return false;
    }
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
                stop_shelf_layout_animation();
                setGeometry(m_window.rect());
                update_shelf_layout(false);
                m_backdrop.on_resize(m_colors.is_dark);
                if (m_new_tab_tip && m_new_tab_tip->isVisible())
                    reposition_new_tab_tip();
            }
            if (m_sharing_pill && m_sharing_pill->isVisible())
                m_sharing_pill->reposition();
            position_extension_popover();
            return false;
        }
        if (type == QEvent::WindowActivate) {
#if !defined(AK_OS_MACOS)
            cancel_ctrl_tap();
#endif
            if (isVisible() && !(m_extension_popover && m_extension_popover->isVisible())) {
                reclaim_focus();
                QTimer::singleShot(0, this, [this] {
                    if (isVisible() && m_window.isActiveWindow() && !(m_extension_popover && m_extension_popover->isVisible()))
                        reclaim_focus();
                });
            }
            return false;
        }
        if (type == QEvent::WindowDeactivate) {
#if !defined(AK_OS_MACOS)
            cancel_ctrl_tap();
#endif
            if (m_shelf_number_scope.is_active())
                reset_shelf_number_scope(isVisible());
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
                    commit_inline_edit(true);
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
                if (isVisible() && !(m_extension_popover && m_extension_popover->isVisible()))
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
        if (m_shelf_number_scope.is_active() && widget != m_desk_rows->viewport() && widget != m_shelf_rows->viewport())
            reset_shelf_number_scope(true);
    }
    if (!is_key_event)
        return false;

    auto& key_event = static_cast<QKeyEvent&>(*event);
    auto modifiers = key_event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);

    if (type == QEvent::KeyRelease) {
        if (key_event.key() == Qt::Key_Control) {
            if (m_shelf_number_scope.held_ctrl)
                reset_shelf_number_scope(isVisible());
#if !defined(AK_OS_MACOS)
            return commit_switcher();
#endif
        }
        return false;
    }

    auto action = blujay_global_action_for(key_event);
    auto is_inline_editing = m_inline_edit_kind != InlineEditKind::None;
    auto is_overlay_target = widget == this || isAncestorOf(widget);
    auto is_command_key = isVisible() && !m_is_editing && !is_inline_editing && m_mode != Mode::Switcher;
    auto command = is_command_key ? blujay_binding_for(key_event) : Optional<BlujayBinding const&> {};
    auto is_page_command_mode = !isVisible() && is_command_mode_active()
        && !QApplication::activePopupWidget() && !(m_extension_popover && m_extension_popover->isVisible());
    auto page_command = is_page_command_mode ? blujay_command_mode_resolution_for(key_event) : BlujayCommandModeResolution {};
    auto is_bare_modifier_key = [](int key) {
        return key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_Meta;
    };
    auto is_shelf_number_digit = [](QKeyEvent const& ev) {
        if (ev.key() < Qt::Key_1 || ev.key() > Qt::Key_9)
            return false;
        return (ev.modifiers() & (Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::NoModifier;
    };
    auto is_active_shelf_number_key = is_shelf_number_digit(key_event)
        && (is_command_key || is_page_command_mode || (modifiers & Qt::ControlModifier) != 0);

    if (type == QEvent::ShortcutOverride) {
        bool will_accept = action.has_value()
            || command.has_value()
            || page_command.action != BlujayCommandModeAction::PassThrough
            || (is_page_command_mode && m_shelf_number_scope.is_active() && key_event.key() == Qt::Key_Escape)
            || (isVisible() && !is_inline_editing && blujay_editing_command_for(key_event).has_value());
        if (m_shelf_number_scope.is_active() && !is_bare_modifier_key(key_event.key()) && !is_active_shelf_number_key && !will_accept)
            reset_shelf_number_scope(isVisible());
        if (will_accept) {
            event->accept();
            return true;
        }
        return false;
    }

    if (m_shelf_number_scope.is_active() && !is_bare_modifier_key(key_event.key()) && !is_active_shelf_number_key) {
        if ((is_command_key && command.has_value() && command->command == BlujayCommand::Close)
            || (is_page_command_mode && key_event.key() == Qt::Key_Escape)) {
            reset_shelf_number_scope(isVisible());
            return true;
        }
        reset_shelf_number_scope(isVisible());
    }

    if (action.has_value()) {
        switch (*action) {
        case BlujayGlobalAction::Toggle:
            if (!key_event.isAutoRepeat())
                toggle();
            return true;
        case BlujayGlobalAction::OpenCurrent:
            open(Mode::CurrentTab, Focus::Address);
            return true;
        case BlujayGlobalAction::OpenNew:
            open(Mode::NewTab);
            return true;
        case BlujayGlobalAction::OpenNewPrivate:
            if (!key_event.isAutoRepeat())
                open(Mode::NewTab, Focus::Address, BlujayTabTree::FolderMode::Private);
            return true;
        case BlujayGlobalAction::OpenNewIsolated:
            if (!key_event.isAutoRepeat())
                open(Mode::NewTab, Focus::Address, BlujayTabTree::FolderMode::Isolated);
            return true;
        case BlujayGlobalAction::RecentForward:
            cycle_recent_tabs(1);
            return true;
        case BlujayGlobalAction::RecentBack:
            cycle_recent_tabs(-1);
            return true;
        case BlujayGlobalAction::CopyUrl:
            if (!key_event.isAutoRepeat())
                copy_current_url();
            return true;
        case BlujayGlobalAction::NewPrivateFolder:
            if (!key_event.isAutoRepeat())
                create_new_private_folder();
            return true;
        case BlujayGlobalAction::ToggleCommandMode:
            if (!key_event.isAutoRepeat())
                toggle_command_mode();
            return true;
        }
    }

    if (!isVisible()) {
        if (page_command.action == BlujayCommandModeAction::HistoryBack) {
            if (auto* tab = m_window.current_tab(); tab && tab->is_loaded())
                tab->view().traverse_the_history_by_delta(-1);
            return true;
        }
        if (page_command.action == BlujayCommandModeAction::HistoryForward) {
            if (auto* tab = m_window.current_tab(); tab && tab->is_loaded())
                tab->view().traverse_the_history_by_delta(1);
            return true;
        }
        if (page_command.action == BlujayCommandModeAction::ExecuteBinding && page_command.binding.has_value()) {
            auto cmd = page_command.binding->command;
            if (key_event.isAutoRepeat()
                && (cmd == BlujayCommand::ToggleCommandMode
                    || cmd == BlujayCommand::GoToShelfItem
                    || cmd == BlujayCommand::CloseTab
                    || cmd == BlujayCommand::CloseBranch
                    || cmd == BlujayCommand::NewWindow
                    || cmd == BlujayCommand::NewPrivateFolder
                    || cmd == BlujayCommand::SaveToShelf
                    || cmd == BlujayCommand::SaveBranchToShelf)) {
                return true;
            }
            run_command_from_page(*page_command.binding, modifiers & Qt::ControlModifier);
            return true;
        }
        return false;
    }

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
            if ((command->command == BlujayCommand::GoToShelfItem || command->command == BlujayCommand::ToggleCommandMode) && key_event.isAutoRepeat())
                return true;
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
