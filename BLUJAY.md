# Blujay — Architecture, Philosophy & Feature Reference

This document summarizes how **Blujay** differs from vanilla **Ladybird**—both philosophically and feature-by-feature—so future developers and agents can faithfully preserve Blujay's design, behaviors, and invariants when merging newer versions of upstream Ladybird.

---

## 1. Design Philosophy

Blujay is a content-forward, keyboard-friendly browser built on Ladybird's web engine and Qt UI. Where traditional browsers (and vanilla Ladybird) surround the web page with persistent chrome and bind browsing state to windows, Blujay follows 5 core principles:

1. **Show me the content!** The page fills the entire window. The tab strip, navigation toolbar, and bookmarks bar are gone. Every browser control—tabs, folders, bookmarks, address bar, history, search, zoom, media, extensions, and settings—lives in a single full-window **Overlay** that opens instantly over the blurred page and disappears back to the page when done.
2. **Control with 1 key tap.** You tap the overlay modifier (`Ctrl` on Linux, `⌘` on macOS) to open the overlay, and now you're in **Command Mode**: press a single letter (`W`, `T`, `P`, `I`, `G`, `E`, `U`, `/`, etc.). Standard shortcuts (`Ctrl+L`, `Ctrl+T`, `Ctrl+P`, `Ctrl+I`, `Ctrl+W`, `Ctrl+Tab`, `Ctrl+1–9`) still work from the page view and route through the overlay.
3. **Desk & Shelf**
   - The **Desk** (left pane) holds everything currently in flight: open tabs, forked child branches, and Desk folders ("tasks"). Session restore is **on by default** because the Desk *is* your workspace. Nesting tabs and folders gives you the context isolation other browsers provide via workspaces and new windows. Tabs don't get archived after a fixed time; they get pushed down by more recently used tabs, but they're always searchable and re-discoverable.
   - The **Shelf** (right pane) holds permanent, curated items and folders (backed by Ladybird's `BookmarkStore`).
4. **Folders are tasks on demand.** Stepping into a Desk folder (`→`) gives you clean organizational isolation—the Desk scopes down to just that folder's tabs, every new tab you open stays inside it, and you can step back out (`←`) or close the whole task (`W`) at once. You don't have to organize upfront: you can create a folder explicitly (`G`), or create one ad-hoc from any existing tab (or forked tab) by pressing `→` to promote it into a folder and step right in. That same folder boundary also carries Blujay's technical isolation modes, replacing separate "Private Windows": any folder—or standalone tab—on the Desk or Shelf can be **Normal** (default profile), **Isolated** (persistent, self-contained cookies/storage/cache container on disk), or **Private** (ephemeral, no history, wiped on close).
5. **A Window is a Viewport, not a Session.** All Blujay windows share one Desk and one Shelf. Opening a new window (`Ctrl+N`) gives you another viewport onto the same Desk.

---

## 2. Features & Behavioral Specifications

### 2.1 Chromeless Full-Window Viewport & Overlay Activation
- **Hidden Chrome:** `BrowserWindow` hides `TabWidget`'s tab bar (`set_tab_bar_visible(false)`) and toolbar chrome so the web view occupies 100% of the window. Any upstream path that would focus the hidden address bar (`Ctrl+L`, `focus_location_editor`, `open_new_tab`) opens the Blujay overlay instead.
- **Modifier Tap Activation:**
  - **Linux:** Tapping **left `Ctrl`** by itself (press and release within `300ms` with no other key pressed, settled over `30ms` to coexist with `keyd` remappers) toggles the overlay (`BlujayOverlay::track_ctrl_tap`). `F18` / `Launch9` also toggles it directly.
  - **macOS:** Tapping **`⌘` (Command)** by itself toggles the overlay via AppKit event capture (`set_appkit_command_tap_handler` in `UI/Qt/MacWindow.mm`).
- **Right-Click Dead Space Toggle:**
  - Right-clicking non-interactive empty space on a web page opens the overlay instead of the page context menu; right-clicking dead space inside the overlay closes it.
  - Links, images, media, text selections, inputs/editable elements, interactive HTML controls (`button`, `input`, `select`, `textarea`, `option`, `label`, `summary`), interactive ARIA roles (`button`, `link`, `tab`, `textbox`, etc.), non-arrow cursors, and `Shift+Right-Click` preserve the normal browser/page context menu.
  - Requires `is_interactive` computed from the hovered DOM/shadow-DOM ancestor chain in `Services/WebContent/PageClient.cpp` and plumbed through `WebContentClient.ipc` → `Libraries/LibWebView/ContextMenuRequest.h` → `Services/Hub/HubClient.ipc`.
- **Focus Reclaim Across Window Switches:**
  - Returning to a Blujay window while the overlay is open automatically reclaims keyboard focus onto the overlay (or its active text field) so single-key commands work immediately.
  - Guarded by `m_forwarding_key_event` in `BlujayOverlay` to prevent infinite Qt key-event recursion when forwarding keys between widgets.

**Key files:** `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BrowserWindow.cpp`, `UI/Qt/Tab.cpp`, `UI/Qt/MacWindow.{h,mm}`, `Services/WebContent/PageClient.cpp`, `Services/WebContent/WebContentClient.ipc`, `Libraries/LibWebView/ContextMenuRequest.h`, `Services/Hub/HubClient.ipc`.

---

### 2.2 Modal Keyboard Command System & `about:shortcuts`
- **Single Source of Truth:** `UI/Qt/BlujayKeymap.{h,cpp}` owns every overlay binding, toggle key, editing-mode command, and page-level shortcut, driving both `BlujayOverlay::handle_overlay_key()` and `about:shortcuts`.
- **Command Mode vs. Address Editing Mode:**
  - Opening the overlay with a modifier tap (or right-clicking dead space) enters **Command Mode** (`m_is_editing == false`), where single keys execute commands on the highlighted row.
  - Pressing `L`, `T`, `/`, `P`, `I`, or clicking the address bar enters **Editing Mode** (`m_is_editing == true`). `Esc` returns from Editing Mode to Command Mode; a second `Esc` closes the overlay.
- **Core Overlay Command Bindings:**
  - **Navigation & Focus:** `↑`/`↓` (`PgUp`/`PgDn`) select rows; `Tab`/`Shift+Tab` switch between Desk and Shelf; `Enter` activates row (`Ctrl+Enter`/`⌘+Enter` opens in new tab); `1`–`9` open that numbered Shelf item; `→` expands a collapsed row first, or steps into a Desk folder / promotes a tab; `←` / `Backspace` steps out, collapses, or jumps to parent; `Space` expands/collapses (visual only); `Esc` closes.
  - **Opening & Address:** `L` edits the selected tab's address; `T` or `/` opens unified jump/search/new-tab mode; `P` opens a new Private tab; `I` opens a new Isolated tab; `V` pastes an address into a new tab or imports pasted Markdown/URLs.
  - **Organizing & Shelf:** `G` creates a new folder on the active pane (Desk or Shelf) with inline `Normal | Isolated | Private` mode chips (`Tab` cycles modes); `E` / `F2` renames the selected Desk tab, Desk folder, or Shelf item in place; `Shift+E` expands an in-place address editor directly beneath the selected Shelf item's title; `S` saves the selected Desk tab or folder to the Shelf root; `Shift+S` saves a tab and its children as a Shelf folder.
  - **Closing & Undo:** `W` closes the selected Desk tab or entire Desk folder, or removes the selected Shelf item/folder; `Shift+W` closes a tab and its children; `U` undoes the last close, Shelf removal, Shelf address edit, or rename; `Shift+T` reopens the last closed tab.
  - **Page & Utility:** `R`/`F5` reloads; `Shift+R` hard reloads; `M` toggles mute on the selected tab; `C` copies address; `Shift+C` copies selected item/branch/folder as Markdown; `X` copies Desk & Shelf as Markdown; `Shift+X` saves Desk & Shelf to a `.md` file; `F` find in page; `H` history; `J` downloads; `,` settings; `N` new window; `Shift+N` new Private folder; `K` toggles **Command Mode**; `+`/`-`/`0` zoom; `?` opens `about:shortcuts`.
- **Page-Level Shortcuts:** `Ctrl+L` / `⌘+L` edits the current page address; `Ctrl+T` / `⌘+T` (and `Ctrl+/` / `⌘+/`) opens jump/search/new-tab mode; `Ctrl+P` / `⌘+P` opens a new Private tab; `Ctrl+I` / `⌘+I` opens a new Isolated tab (guarded inside Private folders); `Ctrl+K` / `⌘+K` toggles **Command Mode** anywhere; `Ctrl+←`/`→` (Linux) or `⌘+←`/`→` (macOS) navigate back/forward with the History Trail HUD (ignored while editing text in a page); `Ctrl+1–9` / `⌘+1–9` open top-level Shelf items or hold the modifier to recursively drill into Shelf folders without opening the overlay (`Alt+1–9` is intentionally unbound); `Ctrl+Tab` / `Ctrl+Shift+Tab` open the MRU Switcher (hold `Ctrl`, release to commit); `Ctrl+Shift+C` / `⌘+Shift+C` copies the current page URL with a toast; `Ctrl+Shift+N` / `⌘+Shift+N` opens a new Private folder.
- **Persistent Command Mode (`Ctrl+K` / `⌘+K` anywhere, `K` on overlay):** Toggles a browser-wide mode (announced with a `"Command Mode"` / `"Normal Mode"` pill toast and shown as `[K] Normal Mode` in the overlay footer) that lets you press single-key overlay commands (including custom rebinds and `1–9` Shelf shortcuts) directly on any page without holding `Ctrl` or opening the overlay (`blujay_command_mode_resolution_for()` + `BlujayOverlay::run_command_from_page()`). Navigation exceptions keep page ergonomics intact: `↑`/`↓`/`PgUp`/`PgDn`/`Space`/`Enter`/`Tab`/`Esc` and explicit `Ctrl` combos pass through normally, the mode pauses while a text field has focus, in the page (`InputMethodState::is_enabled`) or in Qt chrome (such as Find in Page), so that typing goes there, and `←`/`→` perform page Back/Forward with the History Trail HUD (including the `"Close tab?"` fork gate).
- **`about:shortcuts` & Rebindable Keys:** Registered as an internal WebUI page (`UI/Qt/BlujayShortcutsPage.{h,cpp}`, `Base/res/ladybird/about-pages/shortcuts.html`), populated dynamically from `blujay_shortcuts_as_json()`. A lake-artwork hero (`shortcuts-lake.webp`, the website's `lake.webp`) says what a tap is for, followed by the three keys to learn first (`T`, `W` and `→`), a Desk/Shelf/Isolated/Private glossary, and the full list as color-and-icon cards grouped by task. Clicking any rebindable command's keycap enters inline key-capture mode (`rebindShortcut` / `resetShortcut` / `resetAllShortcuts`), checks for reserved keys and conflicts, persists overrides to `<profile>/config/BlujayKeymap.json` (loaded on startup in `UI/Qt/Application.cpp`), and updates both `about:shortcuts` (including starter tiles) and the overlay's live command table, footer keycap hints, tooltips, and first-run tip (`blujay_key_label_for()`). `group_for()` in `BlujayKeymap.cpp` gives every command its group and has no `default` case, so a new command does not compile until it is grouped; a new group id also needs a color and icon in `GROUPS` in `shortcuts.html`. The page never says "overlay", which is our word and not the user's: it says what the tap shows ("your tabs").

**Key files:** `UI/Qt/BlujayKeymap.{h,cpp}`, `UI/Qt/BlujayShortcutsPage.{h,cpp}`, `Base/res/ladybird/about-pages/shortcuts.html`, `UI/Qt/Application.cpp`, `UI/Qt/ApplicationActions.cpp`.

---

### 2.3 Two-Pane Overlay: Desk & Shelf
- **Layout:** Full-width top command band (Back, Forward, Reload, unified Address/Search bar, `+` New Tab button), centered two-column body (**Desk** on the left, **Shelf** on the right, separated by a vertical divider), and full-width bottom bar with contextual keycap hints (Command Mode, Editing Mode, inline folder creation, Undo availability), an Extensions bar (pinned action icons + puzzle overflow button), and compact icon buttons (`History`, `Downloads`, `Settings`) (footer tools hidden in `Mode::Switcher`).
- **Streamlined Pane Headers:**
  - Top bar `+` button is the single New Tab trigger (updating its tooltip to reflect the active Desk folder scope, with right-click access—shared with the Desk header menu via `add_new_tab_actions()`—to `New Tab`, `New Private Tab`, and, outside Private folders, `New Isolated Tab`).
  - Desk header displays `"Desk"` (or a multi-segment clickable breadcrumb `"‹ DESK › Parent › 📁 Current"` with mode pill when stepped into a Desk folder) and a right-aligned `+ Folder` ghost action (creating a top-level folder or subfolder in the active scope).
  - Shelf header displays `"Shelf"`, a right-aligned `+ Folder` ghost action, and a `»`/`«` collapse toggle (also available in the Shelf header context menu).
- **Collapsible Compact Shelf (`BlujayOverlay::update_shelf_layout`, `OverlayRowDelegate::set_compact_mode`):**
  - Collapsing the Shelf (persisted via `"shelf_collapsed"` in `BlujayShelfState.json`) shrinks it down to the `1–9` keycap gutter and a snug `40px` icon pill (with live-on-Desk dot), shifting the Desk/Shelf dividing line right with the same `18px` padding so the Desk gets the reclaimed width.
  - Pressing `Tab` to switch to a collapsed Shelf temporarily expands it, then collapses it back when tabbing back to the Desk (inline Shelf edits and search filtering also expand it automatically).
  - Pressing a Shelf folder shortcut (`1–9`) while the overlay is open and the Shelf is collapsed expands the Shelf just enough (`+20px` per visible tree level via `compact_shelf_width_for_depth()`) to show the nested icons, shrinking back when the chord resets.
- **Custom Row Rendering (`OverlayRowDelegate` in `UI/Qt/BlujayOverlayWidgets.{h,cpp}`):**
  - **Favicon badges** scale images to fill the `24×24` rounded icon container (`badge_rect`) cleanly.
  - **1–9 keycaps** sit in the left gutter of the Shelf for the first nine sibling Shelf items—including both bookmarks and folders—at the current scope (computed by `numbered_shelf_items()`, shared between row rendering and `activate_shelf_number()` for both overlay `1`–`9` and page-level `Ctrl+1–9` / `⌘+1–9` shortcuts). Pressing a folder's number temporarily expands it (if collapsed) and reassigns `1–9` to its direct children recursively (highlighting the active folder and tinting its child keycaps); choosing a bookmark opens it and restores pre-chord folder collapse states, while `Esc` (staying in the overlay), any other non-number key, or releasing held `Ctrl`/`⌘` immediately resets `1–9` to Shelf root and restores pre-chord collapse states.
  - **Currently displayed indicator** flush inside the left edge of Desk rows:
    - **Solid vertical accent bar** = currently displayed in *this* window (or inside a collapsed Desk folder).
    - **Dotted vertical accent bar** (3 vertical dots spanning the same 17px height) = currently displayed in *another* window (or inside a collapsed Desk folder).
  - **Status accessories (right-aligned):** hover close (`×`) button on Desk tabs, `↵` keycap on the active match while filtering, `Private` (violet) / `Isolated` (teal) mode pills, up to 5 favicons of what a collapsed folder or branch holds (one per site, most recently used first on the Desk; never a count), session-aware "live on Desk" dot on Shelf items, `♪ Playing` / `Muted` audio pills, `● Mic` indicator, and `● Sharing` with a **Stop** button while a tab shares a screen or window (also **Stop Sharing** in the row's context menu). A collapsed folder or branch shows it for the tabs inside. While the overlay is closed and any tab across the shared Desk is sharing a screen or window, a compact crimson `BlujayScreenSharingPill` floats at top-center over the page showing `● Sharing` (plus the sharing tab's title when viewing another tab, clickable to switch back to it) and a **Stop** button. Upstream shows this in the address field, which is hidden here.
  - **Folder names in the address bar:** Selecting a folder shows its name there as a placeholder, so the bar never shows an address that isn't the selected row's.
  - **Quiet Desk rows:** Folders and collapsed branches have no outline of their own, so the selected and current rows are the only boxed ones. Folders and tabs have no tooltip, as the address bar already shows the selected one's name or address.
  - **Favicon contrast:** A favicon that would vanish against the theme (a black logo on a dark theme, or a white one on a light theme) sits slightly inset on a badge in the text color (`blujay_icon_needs_contrast()`).
  - **Full-contrast Desk rows:** All Desk tabs and folders render at full opacity (including deferred/discarded tabs) so older tabs recede by recency order rather than low-contrast dimming.
  - **Tree indentation** draws crisp 1px vertical guide lines up to `MAX_VISUAL_TREE_DEPTH = 4`.
- **Full Mouse & Drag-and-Drop Support:**
  - Moving the mouse over any selectable Desk or Shelf row makes it the active selection (switching panes if needed and syncing the address/backdrop preview) so single-key commands act directly on the hovered item; opening the overlay or navigating with arrow keys records the cursor position so a stationary mouse never steals selection.
  - Single-click activates (toggles collapse on chevrons, closes on hover `×`, steps into a Desk folder, or switches to a Desk tab); middle-click closes a Desk tab or opens a Shelf/history item in a new tab; right-click opens themed context menus (with concise unified labels such as `Rename…`, `Edit Address…`, `Expand`/`Collapse`, `Copy Address`, `Close`/`Remove`, and Shelf `Import` / `Export` submenus) for Desk tabs, Desk folders, Shelf items, Shelf folders, history rows, and pane headers.
  - Drag-and-drop supports: reordering/nesting Desk tabs and folders (dropping into a folder or under a parent tab tightens sessions monotonically; dropping beside a standalone Isolated/Private tab preserves the dragged tab's own session), dragging Desk tabs or folders onto the Shelf, and reordering/moving Shelf items and folders.

**Key files:** `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BlujayOverlayWidgets.{h,cpp}`, `UI/Qt/BlujayOverlayRows.cpp`, `UI/Qt/BlujayOverlayMenus.cpp`.

---

### 2.4 Nested Tabs & Desk Folders
- **Data Model (`UI/Qt/BlujayTabTree.{h,cpp}`):** Maintains parent/child relationships between live tabs, per-tab collapse state, per-tab custom titles, and arbitrarily nestable **Desk Folders** (`DeskFolderId`, optional `parent_folder_id`, `child_folders`, title, `is_collapsed`, own `FolderMode`, `session_key`, `root_tabs`). Subfolders with `FolderMode::Default` inherit their enclosing folder's effective `Normal` / `Isolated` / `Private` session, or can introduce a tighter `Isolated` or `Private` session boundary of their own.
- **Automatic Nesting (Forking):** Opening a link in a new tab (`Ctrl+Click`, middle-click, `target="_blank"`, `window.open`) attaches the new tab as the first child of its parent tab (`did_open_child_tab`). Duplicating a tab attaches it as a sibling (`did_duplicate_tab`).
- **Desk Ordering:** Top-level items (loose tabs and top-level Desk folders) and sibling items inside any Desk folder (subfolders and direct tabs) are ordered by most recent activation (`tabs_by_recency()`) through `BlujayTabTree`'s shared `LiveTreeContext`. Within a branch or folder, descendants appear in pre-order beneath their parent/folder.
- **Desk Dividers:** `Yesterday`, `Past week`, `Past month`, and `Earlier` dividers (`BlujayOverlay::desk_age_for()`, by calendar day) mark where the top-level rows get older. Rows used today come first with no divider. A folder or branch is as recent as its most recently used tab, and tabs with no known time count as `Earlier`.
- **Last-Used Times:** Each `Tab` knows when it was last on screen (`Tab::last_used()`), which also orders restored tabs, so the Desk keeps its order across restarts. The times are saved to `<profile>/data/BlujayLastUsed.json`, **apart from the tab tree on purpose**: they are written on every tab switch, and after a crash the tree on disk must stay intact until the user accepts the offer to restore tabs. Private tabs are never saved. Restored tabs with no saved time use their page's last visit in history.
- **Stepping Into & Out of Folders (Folder Scoping):**
  - Pressing `→` on any collapsed Desk or Shelf row (`▸`) expands it inline first; pressing `→` again (or clicking) on a Desk folder steps into that folder (`m_scoped_desk_folder_id`), showing its subfolders and tabs at depth 0+ and displaying a clickable multi-segment breadcrumb (`‹ DESK › Parent › 📁 Current`) in the Desk header.
  - Pressing `→` on an expanded or leaf Desk tab promotes it into a Desk folder/subfolder (flattening 1 level so the root and its direct children become peer tabs in the new folder) and steps into it—**except** when the tab is already the sole direct item in its enclosing folder (`BlujayTabTree::is_sole_item_in_folder()`, so a single tab can never be wrapped in redundant nested folders) or when it is the `original_root` of the currently scoped untouched ephemeral folder (preventing `P › P` double-wrapping). Ephemeral promotions are tracked as a stack (`m_ephemeral_promoted_folders`), so stepping back out (`←` / `Backspace` / breadcrumb) cleanly reverts every untouched level in reverse order (`BlujayTabTree::revert_promoted_folder`). The footer `→` hint adapts contextually (`Expand`, `Step in`, or hidden at a stopping boundary), and the context menu hides **Move Into Subfolder** for a folder's sole direct item; choosing **Move Into Desk Folder / Subfolder** when available still creates a durable folder that does not auto-revert.
  - While stepped into a folder, opening a new tab (`T`, `/`, `Enter` on Go, `V` import) attaches the new tab directly to that folder and inherits its effective session mode/key.
  - Pressing `←` or `Backspace` steps up one level (to parent folder, then Desk root), and clicking any breadcrumb ancestor jumps straight there. Empty newly created Desk folders are automatically pruned when stepping out empty (`prune_folder_if_empty`).
- **Creating Folders (`G`):**
  - Pane-aware and scope-aware: on the Desk, opens the inline folder bar with `Normal | Isolated | Private` (or `Inherit | New Isolated | Private` inside an Isolated folder, and `Inherit | New Private` inside a Private folder) mode chips (`Tab` cycles modes), creates an empty Desk folder/subfolder in the current scope, steps into it, and drops straight into `Mode::NewTab` so you can immediately type the first URL.
  - On the Shelf, creates a Shelf folder/subfolder with the same inheritance-aware mode chips.
- **In-Place Renaming (`E` / `F2`):** Floats an inline `QLineEdit` directly over the row's title rect for Desk tabs (custom title), Desk folders, and Shelf bookmarks/folders.
- **Closing Behavior & Return-to-Previous-Page:**
  - Pressing `W` on a Desk folder **always closes the entire folder and all tabs inside it** (no "dissolving"/unwrapping).
  - Closing the current tab returns focus to the previously visited tab using `m_activation_history` (strictly tabs the user actually visited, distinct from `m_recent_tabs` which places freshly forked background tabs at index 1 for `Ctrl+Tab`), falling back to parent tab, then `m_recent_tabs`.
- **Persistence:** Saved asynchronously via `BlujayTabTree::SessionState` (`serialize_session_state` / `deserialize_session_state`) to `<profile>/data/BlujayTabTree.json` keyed by `SessionTabId` (parents/children, collapsed tabs, custom titles, non-Private folders with `mode` & `session_key`, and standalone Isolated tabs' `tab_sessions`). Private folders and tabs are never persisted.

**Key files:** `UI/Qt/BlujayTabTree.{h,cpp}`, `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BlujayOverlayRows.cpp`, `UI/Qt/BlujayOverlayMenus.cpp`, `Libraries/LibWebView/Settings.{h,cpp}`, `Base/res/ladybird/about-pages/settings/tabs.js`, `Tests/UI/Qt/TestBlujayTabTree.cpp`.

---

### 2.5 Unified Session Modes: Normal, Isolated, and Private
Blujay replaces separate "Private Windows" with a unified 3-mode session architecture that applies uniformly to **Desk folders**, **Shelf folders**, **standalone Desk tabs**, and **standalone Shelf bookmarks**.

#### Engine & Hub Architecture
- **`BrowsingSession` (`Libraries/LibWebView/BrowsingSession.{h,cpp}`):**
  - Carries `Optional<String> m_storage_key`, `Optional<ByteString> cache_directory`, and `RefPtr<Database::Database> database` (declared **before** all store `OwnPtr`s so `~CookieJar()` and other stores flush and finalize SQLite statements before `database` closes).
- **Session Routing (`Application::session_for_new_view(IsPrivate, Optional<String> const& session_key)` in `Libraries/LibWebView/Application.cpp`):**
  - `IsPrivate::No` + empty `session_key` → `m_default_session` (Normal).
  - `IsPrivate::No` + non-empty `session_key` → persistent **Isolated** `BrowsingSession` in `m_isolated_sessions_by_key`, backed on disk by:
    - `<profile>/data/Containers/<sanitized_key>/Browser.db` (SQLite: `CookieJar`, `HSTSStore`, `StorageJar`, `IndexedDBStore`, `ServiceWorkerStore`, `ServiceWorkerCacheStore`, with `browsing_database_busy_timeout_ms` set)
    - `<profile>/data/Containers/<sanitized_key>/FileSystem/` (OPFS)
    - `<profile>/data/Containers/<sanitized_key>/ServiceWorkers/`
    - `<profile>/data/Containers/<sanitized_key>/Permissions.json`
    - `<profile>/cache/Containers/<sanitized_key>/` + HMAC-keyed per-site HTTP disk cache (`RequestServerManager::cache_path_for_site` mixes `session.storage_key()` into the HMAC input).
  - `IsPrivate::Yes` + non-empty `session_key` → ephemeral **Private** `BrowsingSession` in `m_private_sessions_by_key` (in-memory stores, no history, wiped when its views and idle `RequestServer` instances drop).
- **Critical Initial-Page Binding Invariant:**
  - `ViewImplementation::initialize_tab()` calls `Application::open_page_for_new_tab(*m_session)` (passing the `BrowsingSession&`, **never** just `IsPrivate`).
  - `open_page_for_new_tab(BrowsingSession&)` **only** reuses `m_spare_web_content_process` when `&session == m_default_session.ptr()`. Isolated and keyed Private views always launch a `WebContentClient` bound to their exact `BrowsingSession` from the very first `about:blank` frame so no cookies/storage ever leak to `default_session()` or the shared private session.
- **Process & Storage Isolation Fixes Across LibWebView:**
  - `CookieJar::TransientStorage::send_cookie_changed_notifications` matches by `view.session().cookie_jar.ptr() == &m_owner` (not `is_private()`).
  - `WorkerAgentManager` partitions SharedWorkers and BroadcastChannel by `BrowsingSession::id()` (not `IsPrivate`).
  - `CanonicalNavigable::lowest_process_hosting_only_tabs_like` matches `&client.session() == &session` so renderer processes are never shared across containers.
  - `CanonicalTraversable::obtain_page_to_host_traversable` launches new processes on `view->session()`.
  - `~BrowsingSession()` retires the session's `RequestServer`s, for Isolated sessions as well as Private ones. They hold it weakly, so an Isolated `CookieJar` flushes to SQLite when the last tab closes.
  - Downloads from an Isolated folder make every request in its session (`FileDownloader::DownloadSource::isolated_session`), keep it until they end, and open it again by its key to retry. A download restored after a restart does not know its folder and uses the normal session.
- **IPC & Cleanup (`Services/Hub/`):**
  - `HubServer.ipc` passes `Optional<String> session_key` in `CreateViewRequest`, and exposes `clear_session_site_data(IsPrivate, String session_key)` and `delete_isolated_session_storage(String session_key)`.
  - `Application::clear_site_data`, `schedule_permission_expiry`, and `run_expiry` iterate default, isolated, and private sessions.

#### UI & Workflow Behavior
- **Creating Isolated / Private Sessions:**
  - `P` (Private tab), `I` (Isolated tab), `G` (folder with mode chips), and `Ctrl+Shift+N` / `Shift+N` (`New Private Folder`).
  - Explicit `P`/`I` requests always win—picking a matched Desk tab, Shelf bookmark, history/search row, or pasting URLs/Markdown opens them in that requested session.
- **Inheritance & Private Monotonicity:**
  - Forked links (`Ctrl+Click`, middle-click, `window.open`, `Duplicate Tab`, PiP) inherit their parent's session.
  - Private is monotonic across both Desk and Shelf: nothing inside a Private folder can downgrade to persistent Isolated mode, and switching a folder to Private clears descendant Isolated overrides.
- **Shelf Folders & Bookmarks:**
  - Stored in `<profile>/data/BlujayShelfState.json` (`"folder_modes"`). Saving a Desk tab or folder (`S` / drag) preserves its mode and `container_id`; clicking an Isolated bookmark opens/jumps to that exact container (supporting multiple persistent logins to the same site).
  - Right-clicking any Desk folder, Shelf folder, or Shelf bookmark offers the same inheritance-aware **Mode** submenu and **Clear Cookies & Site Data**. Transitioning Desk tabs to Private or choosing **Close & Erase History** erases their URLs from `HistoryStore` and `SessionStore`.
- **Visual Cues:** Folder badges use a fixed semantic color per mode independent of the theme accent—warm amber (`#faa968` on dark, `#b05d1a` on light) for Normal folders, cyan/teal for `Isolated`, and violet for `Private`—so folder icons never collide with purple or teal color schemes. `Private` and `Isolated` pills show own mode in tree view and effective mode in flat search. Entering a Private (`P` / Private folder) or Isolated (`I` / Isolated folder) context tints only the overlay's top header band (violet for Private, cyan/teal for Isolated), leaving the Desk, Shelf, and footer in the normal theme; cycling folder modes (`G` + `Tab`) tints the inline folder creation bar and its active mode chip to match. Rendered web pages stay chromeless.
- **Session Restore:** `BrowserWindow::create_restored_tab()` looks up `BlujayOverlay::saved_session_key_for_tab(restored.tab_id)` so Isolated tabs restore directly into their persistent container.

**Key files:** `Libraries/LibWebView/{Application,BrowsingSession,CookieJar,RequestServerManager,ViewImplementation,CanonicalNavigable,CanonicalTraversable,WebContentPage,WebWorkerClient,WorkerAgentManager}.{h,cpp}`, `Services/Hub/{HubServer.ipc,Operations.cpp,View.{h,cpp}}`, `UI/Qt/{RemoteView,WebContentView,Tab,BrowserWindow,Application,ApplicationActions,PictureInPictureWindow,BlujayOverlay,BlujayTabTree,BlujayTheme,Theme}.{h,cpp}`, `UI/Qt/BlujayOverlayMenus.cpp`, `UI/Qt/BlujayOverlayRows.cpp`, `Tests/LibWebView/TestRequestServerClientSessions.cpp`, `Tests/UI/Qt/TestBlujayOverlayBlur.cpp`.

---

### 2.6 Shared Desk & Shelf Across Windows (`window != session`)
- **Shared State (`BlujayOverlay::SharedState`):**
  - Every regular non-popup, non-private `BrowserWindow` shares one `SharedState` containing: `BlujayTabTree`, `recent_tabs`, `activation_history`, `closed_tab_parents`, `undo_stack`, `collapsed_shelf_folders`, `shelf_item_sessions`, and persistence/suppression flags.
  - Each window keeps its own viewport state (active tab, overlay visibility, filter text, and `m_scoped_desk_folder_id`), so two windows can independently view different Desk folders or the Desk root.
  - Auxiliary JS popup windows (`BrowserWindow::IsPopupWindow::Yes`, e.g. OAuth login dialogs) and legacy private windows get their own isolated `m_owned_shared_state` so they don't clutter the shared Desk or migrate into main windows on close.
- **Cross-Window Tab Identification:** Desk rows store `ROW_TAB_PTR_ROLE` (`quintptr`) validated against live `desk_windows()` (never per-window integer tab indices), and Desk drag MIME data carries the same validated pointer value.
- **Switching & Swapping (`BlujayOverlay::activate_desk_tab` + `BrowserWindow::transfer_tab_to_viewport`):**
  - Selecting a tab already hosted in the current window activates it directly.
  - Selecting a **hidden** tab hosted in another window transfers it silently into the current window via `transfer_tab_to_viewport` (`adopt_tab()` → `finish_window_move()` + `PageHost` re-parenting + `SessionStore::tab_moved()`) without disturbing the other window or detaching the tab from `BlujayTabTree`.
  - Selecting a tab currently **visible** in another window swaps the two windows' displayed tabs cleanly.
- **New Window (`Ctrl+N`):** Opens a new viewport window and brings up the overlay in `Mode::NewTab` showing the full shared Desk & Shelf. Picking an existing Desk tab, Shelf item, or URL automatically closes the temporary untouched blank placeholder tab (`cleanup_untouched_blank_placeholder`) so no stray blank tabs accumulate on the Desk.
- **Closing Windows & Tabs:**
  - Closing a **non-last** regular window (when not quitting the app via `Application::is_quitting()`) migrates all its non-disposable tabs silently into a surviving Desk window (`ActivateTab::No`), skips `beforeunload` prompts (since no tabs are destroyed), and lets `SessionStore` drop the empty window row cleanly.
  - Closing the **last** regular window (or quitting with `Ctrl+Q`) runs full `beforeunload` preflight and persists all windows/tabs for session restore.
  - Closing the last tab hosted in a secondary window pulls the next hidden Desk tab into that viewport (`find_hidden_desk_tab_for_viewport()`); if every remaining tab is already visible in another window, the secondary window closes cleanly.
- **Unified Displayed Indicator:** Solid left vertical bar = active in *this* window; dotted left vertical bar = active in *another* window (for both individual Desk tabs and collapsed Desk folders).
- **Live Sync & Multi-Window Restore:** Mutations call `notify_desk_changed()` to refresh any other open overlays immediately. On startup, `restore_tab_tree()` collects `SessionTabId`s across all `desk_windows()` and rebuilds the shared tree idempotently.

**Key files:** `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BrowserWindow.{h,cpp}`, `UI/Qt/Application.{h,cpp}`, `UI/Qt/Tab.h`.

---

### 2.7 Unified Undo Stack (`U`) & `Shift+T` Deduplication
- **What `U` Undoes:** Closed single Desk tabs, closed tab branches (`Shift+W`), closed whole Desk folders (`W` on a folder), removed Shelf bookmarks and Shelf folders (including their `Isolated` / `Private` session metadata & `container_id`), Shelf item address edits (`Edit Address…` / `Shift+E`), and renames (Desk tabs, Desk folders, Shelf items).
- **Fidelity:**
  - Restores full `SessionHistorySnapshot`, custom titles, collapsed flags, parent/child tree relationships, folder membership/mode/`session_key`, and **original recency position** on the Desk (rather than dropping restored tabs at the bottom).
  - Private tabs, Private folders, and any Private descendant tabs inside a closed non-Private branch (`Shift+W`) are intentionally **not** pushed onto the Undo stack.
  - Concise toasts inform the user (e.g., `"Closed tab — press U to undo"`, `"Closed folder — press U to undo"`—deliberately omitting tab/folder names to keep toasts scannable).
- **`Shift+T` Deduplication & Session Fidelity:** Closed Isolated tabs record their `SessionTabId` → `session_key` mapping in `BlujayOverlay::SharedState` (with `BlujayTabTree.json` fallback for startup-recovered closed units), and `Application::reopen_recently_closed_tab()` resolves and passes that `session_key` into `BrowserWindow::create_new_tab()` *before* restoring session history so `Shift+T` never leaks Isolated tabs into the default profile. Both `U` (`consume_session_closed_tabs()`) and `Shift+T` (`did_reopen_tab()`) reconcile closed tabs by `SessionTabId` first via `UI/Qt/BlujayClosedTabUndo.{h,cpp}` (falling back to URL only when no tab ID is available), preventing same-URL collisions across Isolated containers, and share `restore_dissolved_folders_for_undo()` so `Shift+T` preserves dissolved folder mode and session keys identically to `U`.

**Key files:** `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BlujayOverlayUndo.cpp`, `UI/Qt/BlujayClosedTabUndo.{h,cpp}`, `UI/Qt/SessionStore.{h,cpp}`, `UI/Qt/Application.cpp`, `Tests/UI/Qt/TestBlujayClosedTabUndo.cpp`.

---

### 2.8 Address Bar, Unified Search/Filter, History & Search Suggestions
- **Unified `T` and `/` Modes:** Both open the overlay with an empty address/search bar focused so typing filters the Desk and Shelf live while also querying history and search suggestions.
- **Smart Ranking & Literal URL Detection (`UI/Qt/BlujayAutocomplete.{h,cpp}`):**
  - `should_prioritize_blujay_literal_url()` checks whether the input looks like a real address (`https://...`, `x.com`, `localhost:3000`, `about:settings`, IPv4/IPv6) while ignoring accidental relative filenames in the current working directory.
  - Until input looks like a literal URL, `score_blujay_filter_match()` ranks matching Desk and Shelf items **ahead** of the `"Go to <input>"` / search row uniformly across all editing modes (`L`, `T`, `/`, `P`, `I`).
- **History & Search Engine Suggestions:**
  - Queries Ladybird's `WebView::Autocomplete` (using a separate private autocomplete instance in Private contexts).
  - `partition_blujay_autocomplete_suggestions()` splits results into History matches (deduplicated against normalized URLs already listed on Desk/Shelf) and Search Engine suggestions (omitted when in local-only search mode).
- **Autocomplete Learning (`record_engagement`):** Every pick from the overlay (Go, OpenTab, Bookmark, History, SearchSuggestion) reports a `WebView::OmniboxEngagement` back to Ladybird's autocomplete service (suppressed in Private contexts) so history ranking improves over time.

**Key files:** `UI/Qt/BlujayAutocomplete.{h,cpp}`, `UI/Qt/BlujayOverlay.cpp`, `UI/Qt/BlujayOverlayRows.cpp`, `Tests/UI/Qt/TestBlujayAutocomplete.cpp`.

---

### 2.9 Markdown & Netscape Bookmarks HTML Import / Export
- **Pure Serializers & Parsers (`UI/Qt/BlujayMarkdown.{h,cpp}`, `UI/Qt/BlujayBookmarksHtml.{h,cpp}`):**
  - **Markdown Export:** Top-level folders render as Markdown subheadings; nested folders render as bold list items; tabs with forked children render as indented Markdown lists (`- [Title](url)`).
  - **Netscape `bookmarks.html` Import & Export:** Standard `<!DOCTYPE NETSCAPE-Bookmark-file-1>` parser and serializer supporting nested `<DL>`/`<DT>`/`<H3>`/`<A>` trees, HTML entity decoding (including semicolon-free numeric entities), timestamps (`ADD_DATE`, `LAST_MODIFIED`), and inline PNG favicons (`ICON="data:image/png;base64,..."`) for migrating to/from Chrome, Firefox, Safari, and Edge.
  - **Actions:** `Shift+C` copies the selected tab, branch, or folder as Markdown; `X` copies the entire Desk & Shelf as Markdown to clipboard; `Shift+X` saves the Desk & Shelf to a `.md` file (defaulting to `blujay.md`, or `<folder>.md` when stepped into a Desk folder) via save dialog. The Shelf header and Shelf folder context menus provide self-contained Shelf **Import** (HTML / Markdown file or Markdown clipboard, grouping multi-root HTML imports under an `"Imported"` folder to keep top-level `1`–`9` items undisturbed) and **Export** (Netscape `bookmarks.html`, Shelf Markdown file, or clipboard), replacing the legacy `Manage Shelf` / `about:bookmarks` escape hatch.
- **Import on Paste (`V` or pasting into URL bar):**
  - `parse_blujay_markdown_import()` classifies pasted text into three actions:
    - `None` (plain text or single bare URL) → normal paste (`V` in Command Mode opens a new tab with the pasted URL instead of replacing the current page).
    - `FillSingleUrl` (a single `[Title](url)` link) → fills the clean URL into the address bar and remembers the title so navigating applies it as the tab's custom title.
    - `ImportToDesk` (multiple URLs, nested Markdown lists, or headed sections/folders) → creates deferred tabs (`new_deferred_tab_from_url`) and Desk folders/branches directly on the Desk (scoped to the active Desk folder and session) without closing the overlay.

**Key files:** `UI/Qt/BlujayMarkdown.{h,cpp}`, `UI/Qt/BlujayBookmarksHtml.{h,cpp}`, `UI/Qt/BlujayOverlayMarkdown.cpp`, `Tests/UI/Qt/TestBlujayMarkdown.cpp`, `Tests/UI/Qt/TestBlujayBookmarksHtml.cpp`.

---

### 2.10 Floating History Trail HUD & Forked-Tab Back-to-Close
- **Visual Trail (`UI/Qt/BlujayHistoryTrail.{h,cpp}`):**
  - Displays a floating pill/node strip over the page showing the current tab's back/forward session history nodes (favicon or monogram + title/host), windowed smoothly around the current position (`compute_trail_window`). `apply_theme()` checks the current tab's `is_private()` state so the HUD switches to the dark-violet Private palette on Private tabs/folders inside regular Blujay windows.
- **Deferred Keyboard Navigation (`Ctrl+←`/`→` on Linux, `⌘+←`/`→` on macOS):**
  - Holding the modifier and tapping `←` / `→` moves the selection along the HUD **without** navigating the page yet; releasing the modifier commits the jump directly to the chosen node (and hides the HUD). No timer is used while the modifier is held.
- **Transient HUD for Non-Keyboard Controls:**
  - Mouse Back/Forward buttons, trackpad swipes, and Back/Forward menu actions also show the HUD briefly on a timer.
- **Blurred Page Previews:**
  - Stepping along the trail shows a blurred snapshot of the selected page. Nothing loads until the step is committed, so going back several pages costs one load. The preview then covers the page until the destination is on screen; neither the page being left nor an empty page may flash in between.
  - **What lifts it:** `view_did_show_first_content` (`Services/Hub/HubClient.ipc`), sent once the frame that holds the document's first contentful paint is shown. Upstream reports first paints for extension popups only; `PageClient::report_first_paints()` and `WebContentPage::did_first_paint()` report them for tabs too. The first frame of another process's page, the end of the load, and a timeout lift it as well. A step within the document has no first paint and lifts it after a short delay.
  - `view_keyboard_history_traversal` carries the target's URL, as a step within the document can be over before the UI knows its new URL.
- **Back/Forward Pill Debounce:** While the pointer is over the pill, a click waits `180ms` for another one before the page loads. The wait is paused while the button is down, and skipped at the end of the trail, where no further step can follow.
- **Forked-Tab Back-to-Close Gate:**
  - When a tab was forked as a child of a source tab (`did_open_child_tab`), the source tab's history is prepended behind a **`"Close tab?"`** gate node (`BlujayHistoryTrailNodeKind::CloseTabGate`).
  - Stepping back onto `"Close tab?"` gives one step of resistance; releasing there (or stepping back past it onto a source-tab node) closes the forked child tab and returns to the source tab (jumping to that source history step if stepped past the gate).
  - If the source tab closes first, the fork link is cleanly severed.

**Key files:** `UI/Qt/BlujayHistoryTrail.{h,cpp}`, `Libraries/LibWebView/ApplyHistoryStep.h`, `Libraries/LibWebView/CanonicalTraversable.cpp`, `UI/Qt/BrowserWindow.cpp`, `Services/Hub/View.cpp`, `Services/WebContent/PageClient.cpp`, `Tests/UI/Qt/TestBlujayHistoryTrail.cpp`, `Tests/UI/Qt/TestBlujayBrowser.cpp`, `Tests/LibWebView/TestBrowserHistoryTraversal.cpp`.

---

### 2.11 Click-Anchored Page Toasts & Utility Shortcuts
- **Click Position Tracking (`UI/Qt/WebContentView.{h,cpp}`):** Records the logical viewport position and timestamp of the most recent mouse click or context-menu open (`recent_click_position(max_age_ms = 1500)`).
- **Anchored Feedback Pills (`BlujayToast` in `UI/Qt/BlujayToast.{h,cpp}` + `toast_position_for_viewport`):**
  - Opening a link in a background tab shows **`"Forked ↴"`** anchored right above/below the click point (instead of top-center).
  - Opening a link in a foreground child tab (`target="_blank"` or `window.open()`) shows **`"New tab ↗"`** anchored near the click point so left-clicks that open a new tab are unmistakable.
  - Other status toasts (`Copied ...`, `Saved to Shelf ★`, `Closed tab — press U to undo`, etc.) float cleanly at top-center.

**Key files:** `UI/Qt/WebContentView.{h,cpp}`, `UI/Qt/BlujayToast.{h,cpp}`, `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BrowserWindow.cpp`.

---

### 2.12 Backdrop Blur & Compositing (Linux & macOS)
- **Linux (`Libraries/LibGfx/VulkanImage.{h,cpp}`, `UI/Qt/WebContentViewLinux.cpp`, `UI/Qt/WebContentView.{h,cpp}`, `UI/Qt/BlujayBackdrop.{h,cpp}`):**
  - `read_linux_dmabuf_into_scaled_bitmap()` reads the page's Vulkan DMA-BUF directly into a downscaled CPU `Gfx::Bitmap` (avoiding expensive full-resolution readback), then `BlujayBackdrop::blur_image()` runs a fast clamped 3-pass separable box blur in place.
  - `BlujayBackdrop` registers the overlay with `WebContentView::add_floating_surface(overlay, FloatingSurfaceCoverage::OpaqueFullView)` so `WebContentView` skips redundant full-resolution readbacks and Qt repaints underneath the opaque blurred overlay, while emitting `frame_presented()` to refresh the blur if the page updates.
  - **Overlay Blur Mode (`about:settings` → Appearance → Overlay blur):** `Auto` (default), `Live`, or `Still` (`WebView::Appearance::overlay_blur_mode`, hidden on macOS where `NSVisualEffectView` is GPU-composited). In `Still` mode—or `Auto` when Linux `/sys/class/power_supply` (ignoring `Device`-scoped peripheral batteries) reports battery power on overlay open—the overlay captures and blurs once on open (re-capturing once on window resize after a 150ms debounce) instead of re-reading and re-blurring animated pages at 20 Hz.
- **macOS (`UI/Qt/MacWindow.{h,mm}`, `UI/Qt/BlujayBackdrop.{h,cpp}`):**
  - Uses a native GPU-composited `NSVisualEffectView` (`AppKitViewBackdropBlur`) positioned right beneath the overlay's native `NSView` so live web content blurs smoothly without smearing.
  - Manages native window traffic-light controls visibility (`set_appkit_window_controls_visible`) and native AppKit `Ctrl+Tab` interception (`set_appkit_control_tab_handler`).

**Key files:** `Libraries/LibGfx/VulkanImage.{h,cpp}`, `UI/Qt/WebContentView.{h,cpp}`, `UI/Qt/WebContentViewLinux.cpp`, `UI/Qt/MacWindow.{h,mm}`, `UI/Qt/BlujayBackdrop.{h,cpp}`, `UI/Qt/BlujayOverlay.cpp`, `Tests/UI/Qt/TestBlujayOverlayBlur.cpp`.

---

### 2.13 Live Theming & Omarchy Integration
- **Resolution Precedence (`UI/Qt/BlujayTheme.{h,cpp}`):**
  1. **Private context** → Ladybird's dark-violet private chrome palette.
  2. **Explicit Ladybird Accent Color** → neutral Light/Dark overlay surfaces paired with the chosen accent and softly tinted selection (keeping overlay backgrounds neutral rather than heavily tinted).
  3. **Live Omarchy Theme (Linux)** → `BlujayOmarchyThemeWatcher` watches `~/.local/state/omarchy/current/theme/colors.toml` (re-arming across theme symlink swaps with debouncing) and updates the overlay live when the desktop theme changes, honoring explicit Light/Dark appearance overrides.
  4. **System Neutral Fallback** → neutral Light/Dark surfaces with the system accent color.
- **Contrast & Scrollbars:** `contrasting_text_color()` selects legible foreground colors using WCAG relative luminance. Overlay list scrollbars are custom-styled to match the active theme.

**Key files:** `UI/Qt/BlujayTheme.{h,cpp}`, `UI/Qt/Theme.{h,cpp}`, `UI/Qt/BlujayOverlay.cpp`, `UI/Qt/BlujayOverlayWidgets.{h,cpp}`, `UI/Qt/BlujayToast.{h,cpp}`, `Tests/UI/Qt/TestBlujayTheme.cpp`.

---

### 2.14 Branding, Default Settings & Persistence Files
- **Identity & Packaging:**
  - Application name, window titles, user-facing copy, desktop/Flatpak/AppImage/macOS bundle IDs, and runtime/profile paths are branded **Blujay** (`com.blujaybrowser.Blujay.*`, `UI/Info.plist`, `UI/CMakeLists.txt`, `Meta/ladybird.py`, `Libraries/LibWebView/Profile.cpp`, `Libraries/LibCore/StandardPaths.cpp`).
  - Pure vector logo `blujay.svg` / `Base/res/ladybird/blujay.svg`, freedesktop SVG icon `Meta/CMake/freedesktop/com.blujaybrowser.Blujay.svg`, macOS AppIcon SVGs & rendered PNG iconset, styled Retina macOS drag-to-Applications DMG installer (`Meta/package-macos-dmg.sh`, `Meta/Packaging/macos/`), and centered Blujay logo with `"Tap Ctrl / Right Click"` (or `⌘` on macOS) instructions on `about:newtab` (`Base/res/ladybird/about-pages/newtab.html`).
- **Update Checks:** Compiled into AppImage and macOS release builds (`-DLADYBIRD_ENABLE_UPDATE_CHECK=ON`; the CMake option defaults to `OFF` for dev/source/Flatpak builds) and on by default at runtime (`update_checks_enabled = true`). Checks read `https://blujaybrowser.com/releases.json` (generated by the release workflow and uploaded after publishing a release). Notices show as a `PageCard` rather than the hidden toolbar popover and link to `https://blujaybrowser.com/` to download; Sparkle is off, so nothing installs itself.
- **Onboarding:**
  - Skips Ladybird's `about:welcome` customization wizard on first run (`Libraries/LibWebView/Application.cpp`), opening `about:newtab` directly (or any requested CLI URLs).
  - Leaves the first-run New Tab page unobstructed (`UI/Qt/Application.cpp` skips auto-focusing the location editor while `!first_run_complete()`) so the user sees `"Tap Ctrl / Right Click"`, marks `first_run_complete` on first `BlujayOverlay::open()`, and shows a one-time `BlujayNewTabTip` callout (`[T] for new tab (or click here)`), whose inked arrow points at the `+` button. It enters New Tab editing when clicked and dismisses on any action.
  - **Browser Discovery & `about:import` (`Libraries/LibWebView/BrowserImporter.{h,cpp}`, `BrowserImporterLinux.cpp`, `BrowserImporterMacOS.mm`, `UI/Qt/BlujayImportPage.{h,cpp}`, `Base/res/ladybird/about-pages/import.html`):** Discovers Chromium-family (Chrome, Chromium, Brave, Arc, Vivaldi, Edge, Thorium, Helium) and Firefox-family (Firefox, Zen, LibreWolf, Waterfox, Floorp — including XDG `~/.config` paths) profiles on Linux and macOS, imports nested bookmarks into the Shelf (under `"Imported from <Browser>"`; for Arc, the favorites and the pinned tabs of each Space, from `StorableSidebar.json`) and non-expired cookies directly into `CookieJar` (decrypting Chromium `v10`/`v11` cookies via Freedesktop Secret Service / macOS Keychain, including Chrome v24+ SHA-256 domain-digest stripping). Reachable from the initial Shelf (`about:import`) and the Shelf header `Import → From Another Browser…` menu.
  - **Initial Shelf Seeding (`UI/Qt/BookmarkStore.cpp`):** Fresh profiles without an existing `Bookmarks.json` pre-populate the Shelf with **Keyboard Shortcuts** (`about:shortcuts`), **Import from Another Browser** (`about:import`), **Blujay**, **Blujay GitHub**, and **Ladybird**, all removable like any other Shelf bookmark (`Libraries/LibURL/InternalURLs.h` registers `import` and `shortcuts` as internal WebUI URLs).
- **Default Settings Changes (`Libraries/LibWebView/Settings.{h,cpp}`):**
  - `m_restore_previous_session` defaults to **`true`** (in both member initializer and JSON fallback).
  - `ContentSettings::default_zoom_level_factor` defaults to **`1.1`** (110%, content-forward; `1.0` is kept for test mode, headless mode, and WebDriver), and `ViewImplementation::reset_zoom()` resets to `default_zoom_level_factor`.
  - Search engine defaults to **DuckDuckGo** with **search suggestions enabled** (a saved `searchEngine` without an engine means none was wanted).
  - Content blocking (`m_content_blocker_enabled`), automatic filter list updates (`m_filter_list_updates_enabled`), and built-in `easyList` + `easyPrivacy` filter lists default to **`true`** so ad/tracker blocking initializes automatically out of the box.
- **Blujay Persistence Files (inside `<profile>/data/` and `<profile>/config/`):**
  - `config/BlujayKeymap.json` — User-customized overlay command keybindings (`"version": 1`, `"bindings"` keyed by command ID).
  - `data/BlujayTabTree.json` — Desk parent/child tree, collapsed states, custom tab titles, non-Private Desk folders (`mode`, `session_key`), and standalone Isolated tab `session_key`s keyed by `SessionTabId`.
  - `data/BlujayShelfState.json` — Collapsed Shelf mode (`"shelf_collapsed"`), collapsed Shelf folder IDs, and Shelf folder/bookmark `Isolated` / `Private` session configs (`"folder_modes"` with `"container_id"`).
  - `data/Containers/<sanitized_key>/` — Per-container `Browser.db`, `FileSystem/`, `ServiceWorkers/`, `Permissions.json` (plus `<profile>/cache/Containers/<sanitized_key>/` for HTTP cache).

---

### 2.15 Web Extensions in the Chromeless Overlay & Multi-Session Isolation
- **Overlay Footer Extensions Bar (`UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BlujayOverlayMenus.cpp`):**
  - Pinned extension action icons (with badge overlays and per-tab enabled/Private state, showing `"… (off in Private tabs)"` when blocked) and a puzzle overflow button sit in the overlay footer alongside compact `30×30` icon buttons (`History`, `Downloads`, `Settings`), keeping the top address bar full-width.
  - Clicking the puzzle button opens `about:extensions` directly when no extensions are loaded, or opens an upward-anchored menu (`show_extensions_menu()`) with unpinned actions, sidebar toggles (`Toggle <Name> Sidebar`), a `Pin to Overlay` submenu, and `Manage Extensions`.
  - Right-clicking a pinned extension icon (`show_extension_button_menu()`) provides `Unpin`, `Options`, extension-registered action menu items (closing the overlay on trigger), and `Manage Extensions`.
- **Upward-Anchored Popups & Overlay Coordination:**
  - `HubConnection::extension_actions_changed()` syncs `overlay->update_extension_actions()` across windows, and `HubConnection::extension_popup_open()` routes popups to `BlujayOverlay::open_extension_popup()` instead of the hidden toolbar.
  - When the overlay is open, `ExtensionPopover` anchors upward above the clicked footer icon (`move_popover_above` / `room_for_popover_above`), tracks window resizes, and suppresses `BlujayOverlay::eventFilter` focus reclaim while open (reclaiming overlay focus on dismiss, or closing the overlay in `refresh_after_tab_change()` if the popup opens/activates another tab). When triggered with the overlay closed, the popover anchors below the window's top-right corner (`move_popover_below`).
  - Opening an extension sidebar (`HubConnection::extension_sidebar_open`, `extension_sidebar_visibility(true)`, or sidebar action click), launching an extension install dialog (`UI/Qt/ExtensionInstall.cpp` `dialog_parent()`), or triggering `m_open_extensions_action` (`UI/Qt/ApplicationActions.cpp`) automatically closes the active overlay.
- **Extension Session Isolation & Per-Tab Privacy:**
  - `Services/Hub/Application.cpp` clears `initial_state.session_key` in `create_extension_popup()`, `create_extension_sidebar()`, and unrelated or private-downgraded `open_blank_new_tab()` calls so extension popups, sidebars, and background-opened tabs use the extension's normal/private session rather than leaking into whichever Isolated/Private container happens to be active.
  - `ExtensionSidePanel` derives `is_private` from `window.current_tab()` (falling back to `window.is_private()`).
  - `UI/Qt/Application.cpp` checks per-tab `tab.is_private()` in `move_between_windows_error()` and `do_window_request()` (allowing private tabs to move into regular Blujay windows hosting `blujay_overlay()`, while still blocking non-private tabs from moving into dedicated private windows), and `window_for_new_tab()` falls back to an active Blujay window when opening a private tab with no legacy private window open.
  - `ExtensionDownloads.cpp` routes private downloads through `page.client().session()` or `Application::any_private_session_if_open()`.
- **Multi-Store `browser.cookies` & `browser.tabs` Across Isolated and Private Folders:**
  - `Application::active_browsing_sessions()` enumerates default, Isolated, singleton private, and keyed private sessions (`Application::is_current_private_session()` also inspects `m_private_sessions_by_key`); keyed Private sessions record `storage_key`, and both Isolated and keyed Private `CookieJar`s forward changes to `ExtensionCookies::cookie_did_change(..., store_id)`.
  - `ExtensionCookies::cookie_store_id()` maps each `BrowsingSession` to its WebExtension store ID: `"firefox-default"` (Normal), `"firefox-private"` (singleton private), `"firefox-container-<session_key>"` (Isolated), and `"firefox-private-<session_key>"` (keyed Private).
  - `ExtensionCookies::handle_request()` and Rust `web_extensions/cookies.rs` (`ExtraStore`, `Stores::extra_stores`, `caller_store_id`) isolate `cookies.get`/`getAll`/`set`/`remove`/`getAllCookieStores` and `cookies.onChanged` across all active stores, gating every private store (`firefox-private` and `firefox-private-*`) on `private_browsing_allowed`.
  - `ExtensionTabs` exposes per-tab `cookieStoreId` (`tab_ids_by_cookie_store()`), and Rust `web_extensions/tabs.rs` supports filtering `tabs.query({ cookieStoreId })` across default, container, and keyed private stores.
- **`about:extensions` Copy (`Base/res/ladybird/about-pages/extensions.html`):** Updated `"private windows"` wording to `"private tabs and folders"` (`"Run in private tabs and folders"`) and restart status strings to `"Blujay"`.

**Key files:** `UI/Qt/BlujayOverlay.{h,cpp}`, `UI/Qt/BlujayOverlayMenus.cpp`, `UI/Qt/HubConnection.cpp`, `UI/Qt/ExtensionInstall.cpp`, `UI/Qt/ExtensionSidePanel.cpp`, `UI/Qt/Application.cpp`, `UI/Qt/ApplicationActions.cpp`, `Services/Hub/Application.cpp`, `Libraries/LibWebView/{Application,Extension,ExtensionCookies,ExtensionTabs,ExtensionDownloads}.{h,cpp}`, `Libraries/LibWebView/Rust/src/web_extensions/{cookies,ffi,tabs}.rs`, `Base/res/ladybird/about-pages/extensions.html`.

---

### 2.16 Fail-Open Settings & Menu Bar Filtering (No Permanent Upstream Fork)
To keep `about:settings` and the menu bar clean without deleting upstream HTML/JS/C++ (which would cause merge conflicts and risk silently dropping future Ladybird features), Blujay uses **capability flags + fail-open deny-lists** in dedicated Blujay files. Any *new* setting, config variable, menu, or menu action introduced by a future upstream Ladybird release passes through automatically after a merge so it can be kept or explicitly added to the deny-list:

- **Never show the system menu bar on Linux/Windows:** `show_menu_bar_option_available()` in `UI/Qt/ChromeLayout.h` returns `false`, which disables the Qt menu bar, disables `Alt`-tap menu bar reveal, omits `View → Show Menu Bar`, and hides `Show system menu bar` in `about:settings`.
- **Menu bar & global action deny-list (`UI/Qt/BlujayMenuBarPolicy.{h,cpp}`):** Runs once at the end of `Application::create_application_menu_bar()` (filtering the macOS native top bar and clearing shortcuts on all platforms), `Application::add_global_application_actions()`, and `BrowserWindow::initialize_window_context_menu()`. Removes irrelevant Ladybird items, clears their shortcuts so hidden chrome cannot be triggered, and prunes orphaned separators:
  - Top-level menus: `Bookmarks` (replaced by Shelf; Ladybird's Bookmarks menu bypasses Isolated/Private session metadata).
  - `View`: `Open Next Tab`, `Open Previous Tab` (per-window index cycling; Blujay uses `Ctrl+Tab` MRU switcher directly), `Show Sidebar` / `Hide Sidebar`, `Move Focus Between Toolbar and Page` (`F6`), `Show Menu Bar`.
  - `Debug`: `Show Tab Performance Monitor` (renders inside hidden `WindowToolbar`).
  - `Help`: `Send Feedback` submenu.
  - Global shortcuts: `Show Bookmarks Bar` (`Ctrl+Shift+B`), `Show Sidebar`, `Move Focus Between Toolbar and Page` (`F6`), `Open Next Tab`, `Open Previous Tab`, `Show Menu Bar`.
  - Window context menu: `Tab Layout` submenu.
- **`about:settings` capability flags & deny-list (`Base/res/ladybird/about-pages/settings/blujay.js`, `UI/Qt/Application.h`, `Libraries/LibWebView/Rust/src/settings/page.rs`):**
  - `Application::supports_vertical_tabs()` and `Application::supports_client_side_window_decorations()` return `false` (hiding vertical-tab & CSD controls and developer config variables via upstream's own capability seams; `BrowserWindow::uses_client_side_decorations()` still honors the frameless default).
  - `should_show_config_variable()` in `Rust/src/settings/page.rs` hides `ShowFeedbackButton` and `UpdateCheckInterval`.
  - `Base/res/ladybird/about-pages/settings/blujay.js` hides irrelevant rows with `.blujay-hidden` (`display: none !important`, excluded from `settings.html` search and tab-key navigation, while keeping elements in the DOM so upstream `*.js` modules stay untouched), and injects Blujay links to `about:shortcuts` (**Keyboard shortcuts**) and `about:import` (**Import from another browser**) into both the Settings sidebar and **Startup and browsing** (making them reachable directly from the sidebar and searchable via Settings search):
    - **Appearance:** `tab-layout-group`, `horizontal-tab-min-width-preset`, `vertical-tabs-expand-on-hover`, `vertical-tabs-position`, `show-all-tabs-button`, `show-home-button`, `show-sidebar-button-group`, `show-menu-bar-group`, `window-decorations-group`, `show-bookmarks-bar`.
    - **Feedback:** entire `feedback` tab (`#tab-button-feedback` + `#tab-feedback`, including `show-feedback-button-group` and crash reports) hidden for Alpha; deep-linking `#feedback` falls back to Appearance.
  - `Tests/UI/Qt/TestBlujaySettingsAndMenus.cpp` verifies both the menu policy (including fail-open passthrough of new upstream menus/actions) and that every ID in `blujay.js` (`BLUJAY_HIDDEN_CONTROL_IDS`, `BLUJAY_HIDDEN_TAB_NAMES`, `BLUJAY_SETTINGS_ANCHOR_IDS`) still exists in `settings.html` so upstream renames surface immediately on merge.

**Key files:** `UI/Qt/BlujayMenuBarPolicy.{h,cpp}`, `UI/Qt/ChromeLayout.h`, `UI/Qt/Application.h`, `UI/Qt/ApplicationActions.cpp`, `UI/Qt/BrowserWindow.cpp`, `Libraries/LibWebView/Rust/src/settings/page.rs`, `Base/res/ladybird/about-pages/settings/blujay.js`, `Base/res/ladybird/about-pages/settings.html`, `UI/cmake/ResourceFiles.cmake`, `Tests/UI/Qt/TestBlujaySettingsAndMenus.cpp`.

---

## 3. Upstream Ladybird Merge Guide

### 3.1 Key Upstream Integration Seams
Most of Blujay lives in self-contained `UI/Qt/Blujay*` files, keeping upstream diffs small. When resolving merge conflicts in the upstream files below, preserve these exact hooks:

| Upstream Area | What Blujay Hooks Into (Must Preserve) |
| :--- | :--- |
| `Libraries/LibWebView/BrowsingSession.{h,cpp}` | `m_storage_key`, `cache_directory`, and `database` declared *before* store `OwnPtr`s; `~BrowsingSession()` retires the RequestServers of Isolated sessions too, not only Private ones |
| `Libraries/LibWebView/Application.{h,cpp}` | `session_for_new_view(IsPrivate, Optional<String> const& session_key)` (setting `storage_key` on keyed Private sessions and wiring `CookieJar` change callbacks to `ExtensionCookies::cookie_did_change`), `active_browsing_sessions()`, `any_private_session_if_open()`, `is_current_private_session()` covering `m_private_sessions_by_key` (which `BrowsingSession::may_start_download()` and `private_browsing_did_end()` rely on), keyed sessions in `reset_private_browsing_session()`, `open_page_for_new_tab(BrowsingSession&)` (spare process only for `m_default_session`), `clear_session_site_data`, `delete_isolated_session_storage`, container DB creation & expiry iteration, skipping `about:welcome` on first run, and unscaled `1.0` default zoom for test/headless/WebDriver |
| `Libraries/LibWebView/ViewImplementation.{h,cpp}` | `m_session_key` stored and passed to `session_for_new_view`; `initialize_tab` calls `open_page_for_new_tab(*m_session)` and aligns `m_session` with `page().client().session()`, moving the browsing-owner count to the session it adopts; `reset_zoom()` resets to `default_zoom_level_factor`; `traverse_the_history_by_delta_with_notification()` for the History Trail HUD |
| `Libraries/LibWebView/FileDownloader.{h,cpp}` & `UIRequestSession.h` | `isolated_session`, `isolated_session_key` & `release_isolated_session()`, so that a download does not use the cookies of the normal session, short of a restart |
| `Libraries/LibWebView/RequestServerManager.{h,cpp}` | `cache_path_for_site` mixes `session.storage_key()` into HMAC; `clear_cache_for_session` |
| `Libraries/LibWebView/{CookieJar,WorkerAgentManager,CanonicalNavigable,CanonicalTraversable,WebContentPage,WebWorkerClient}.*` | Session isolation by `BrowsingSession` pointer / `id()` rather than `IsPrivate` boolean |
| `Libraries/LibWebView/ApplyHistoryStep.h` & `CanonicalTraversable.cpp` | `has_begun_applying_continuations()` preventing mid-continuation history traversal superseding |
| `Libraries/LibWebView/Rust/src/settings/{mod,json,content_blocker_lists,page}.rs` & `Libraries/LibWebView/Settings.{h,cpp}` | Defaults in `Values::new()`: `restore_previous_session`, DuckDuckGo with suggestions, content blocker and list updates on, `DEFAULT_ZOOM_LEVEL_FACTOR = 1.1` (`uses_unscaled_zoom` for tests); `LISTS_ENABLED_BY_DEFAULT`; `complete_first_run()` working without a file and reaching the Hub; `OverlayBlurMode` and its page feature flag; hiding `ShowFeedbackButton` and `UpdateCheckInterval` in `should_show_config_variable()` |
| `Libraries/LibWebView/Rust/src/update_check.rs` & `Libraries/LibWebView/ReportSubmission.cpp` | `Arcolye/blujay` release URLs with a `v` tag; reports never sent to Ladybird |
| `Base/res/ladybird/about-pages/settings.html` & `UI/cmake/ResourceFiles.cmake` | `overlay-blur-mode` Appearance row; loading `blujay.js` (`BLUJAY_HIDDEN_CONTROL_IDS` / `BLUJAY_HIDDEN_TAB_NAMES`) and excluding `.blujay-hidden` in `tabButtons`, `search()`, and `switchTab()` (do **not** delete upstream settings markup; new upstream settings pass through by default for triage) |
| `Libraries/LibWebView/{Extension,ExtensionCookies,ExtensionTabs,ExtensionDownloads}.*` & `Libraries/LibWebView/Rust/src/web_extensions/{cookies,ffi,tabs,windows}.rs` | Multi-store `cookie_store_id` (`firefox-container-*`, `firefox-private-*`), `ExtraStore` cookie routing & private-store gating, per-tab `cookieStoreId` + `tabs.query({ cookieStoreId })`, and keyed private session lookup in `ExtensionDownloads` |
| `Services/Hub/{HubServer.ipc,HubClient.ipc,Operations.cpp,View.*,Application.cpp}` & `Services/Hub/Rust/{generate_bindings.py,src/commands.rs,src/browser.rs}` | `session_key` in `CreateViewRequest` / `View::InitialState`; `clear_session_site_data`, `delete_isolated_session_storage`, `discover_importable_browsers`, `import_browser_data` & `view_traverse_the_history_by_delta` IPCs, each routed in `commands.rs`; `NewTab.is_in_session_of_source` in `browser.rs`; `is_interactive` in context menu IPC; clearing `initial_state.session_key` in `create_extension_popup()`, `create_extension_sidebar()`, and unrelated/downgraded `open_blank_new_tab()` |
| `Services/WebContent/{PageClient.cpp,WebContentClient.ipc}` | `is_interactive_context_menu_target()` for right-click dead-space overlay toggle; `page_did_change_input_method_context()` when the active document changes, so that Command Mode does not stay paused for a text field of the last page |
| `Libraries/LibGfx/VulkanImage.{h,cpp}`, `UI/Qt/WebContentViewLinux.cpp` & `UI/Qt/PageHostLinux.cpp` | `read_linux_dmabuf_into_scaled_bitmap()` and `FloatingSurfaceCoverage::OpaqueFullView` skipping full-res readbacks/repaints under the overlay |
| `UI/Qt/WebContentView.{h,cpp}` | `session_key` in `WebContentViewInitialState`; `recent_click_position()`; `FloatingSurfaceCoverage`; `scaled_visible_snapshot()` & `take_scaled_visible_snapshot()`; `frame_presented()` signal |
| `UI/Qt/MacWindow.{h,mm}` | `AppKitViewBackdropBlur`, `set_appkit_window_controls_visible`, `set_appkit_command_tap_handler`, `set_appkit_control_tab_handler` |
| `UI/Qt/BrowserWindow.{h,cpp}` & `UI/Qt/Tab.{h,cpp}` | Hidden tab strip (`set_tab_bar_visible(false)`); `m_blujay_overlay` & `m_blujay_history_trail` wiring; `apply_blujay_window_context_menu_policy()`; per-tab `m_is_private` & `m_session_key` inheritance/restore; `transfer_tab_to_viewport()`, `adopt_tab(..., ActivateTab)`, `close_tab` hidden-Desk fallback, Shelf numbers in `for_each_tab_shortcut()` instead of tab numbers, `closeEvent` viewport tab migration before upstream's close checks (notifying surviving overlays after `m_is_closing = true`) |
| `UI/Qt/Application.{h,cpp}`, `UI/Qt/ApplicationActions.cpp` & `UI/Qt/ChromeLayout.h` | `show_menu_bar_option_available() == false`, `supports_vertical_tabs() == false`, `supports_client_side_window_decorations() == false`, `apply_blujay_menu_bar_policy()` & `apply_blujay_global_actions_policy()` (fail-open; new upstream menu items pass through by default), `is_quitting()`, `open_new_window` opening overlay in `Mode::NewTab`, `New Private Folder` replacing `New Private Window`, overlay close on global actions (including `m_open_extensions_action`), per-tab `move_between_windows_error()` / `do_window_request()` & `window_for_new_tab()` Blujay fallback for private tabs, `reopen_recently_closed_tab()` passing `BlujayOverlay::session_key_for_closed_tab()` before history restore and passing `closed_tab_id` to `did_reopen_tab()`, `history_navigation_shortcuts()` in `for_each_application_shortcut()`, update check results as `PageCard`s (`show_automatic_update_offer()` waiting for a window), `Ctrl+Shift+C` copy URL, `about:shortcuts` route |
| `UI/Qt/SessionStore.{h,cpp}` | `ClosedSessionTab::source_tab_id` and `RecentlyClosedSessionUnit::active_tab_id` for `SessionTabId`-based `U`/`Shift+T` reconciliation |
| `UI/Qt/HubConnection.cpp`, `UI/Qt/ExtensionInstall.cpp`, `UI/Qt/ExtensionSidePanel.cpp` & `Base/res/ladybird/about-pages/extensions.html` | `extension_actions_changed()` syncing `overlay->update_extension_actions()`; `extension_popup_open()` routing to `overlay->open_extension_popup()`; closing active overlay on `extension_sidebar_open`, `extension_sidebar_visibility(true)`, and `dialog_parent()`; `ExtensionSidePanel` deriving `is_private` from `window.current_tab()`; `extensions.html` copy (`private tabs and folders` / `Blujay`) |
| `UI/Qt/Theme.{h,cpp}` & `UI/Qt/RemoteView.{h,cpp}` | Per-tab `m_session_key` plumbing; `Theme::neutral_palette` / accent helpers for overlay |

### 3.2 Explicitly Removed / Rejected Features (Do Not Re-Introduce)
- **Hold / Pinned tabs tier:** Removed (`e82d8fe70c5`); legacy pinned tabs from older sessions are automatically unpinned on restore.
- **Separate Private Windows:** Replaced by Private Desk folders (`Shift+N` / `Ctrl+Shift+N`) and standalone Private tabs (`P`).
- **`D` (`ToggleBookmark`) overlay command:** Removed (`dd36de78434`); superseded by `S` (save to Shelf root) and `W` (undoable remove from Shelf), avoiding URL-only ambiguity across Isolated bookmarks.
- **Nested Tabs toggle (`nestedTabsEnabled`):** Removed so the Desk always uses one consistent tree model (Search and `Ctrl+Tab` already provide flat views).
- **12-hour auto-archive:** Closing tabs after a fixed timer doesn't fit the Desk model. Desk tabs should stay put and naturally fade as newer tabs push them down (possibly with a cap on top-level Desk items instead).
- **Little Arc** (throwaway floating window for links opened from other apps), **Peek** (floating link preview without leaving the page), **Arc Spaces** (separate tab sets with their own pinned tabs): Rejected.
- **System menu bar on Linux/Windows & hidden-chrome settings/menu items:** Never show the Qt menu bar on Linux/Windows (`show_menu_bar_option_available() == false`), and keep Ladybird tab-strip/sidebar/toolbar/bookmarks-bar/CSD controls and irrelevant macOS menu items hidden via `Base/res/ladybird/about-pages/settings/blujay.js` and `UI/Qt/BlujayMenuBarPolicy.cpp`. On future upstream merges, inspect any newly surfaced settings or menu items and either keep them or add them to those deny-lists.

### 3.3 Desired features that may become more feasible in a future version of Ladybird
- **Draft badge (`had_user_edits`):** Removed (`113261f5dcf`) because it never reliably cleared after form submission.
- **DevTools integration:** Watch upstream Ladybird for matured, first-class DevTools support. Once it's worth linking directly from Blujay, expose it via an overlay shortcut (candidate key: `` ` `` backtick).
- **About / Version page, Report a Bug, and View Page Source:** Not surfaced in Blujay's UI for Alpha (and Ladybird's upstream `Report a Bug…` points to Ladybird's GitHub repo), but keep on the radar for future Blujay-native surfacing.

### 3.4 Post-Merge Verification Checklist
After merging upstream Ladybird, build and run:
```bash
cmake --build Build/release --target ladybird Hub TestUIQt TestBlujayBrowser TestLibWebView libwebview_rust-test-binaries hub_service-test-binaries
# QT_IM_MODULE: The fcitx5 input plugin crashes on the offscreen platform.
QT_IM_MODULE=none QT_IM_MODULES= ctest --test-dir Build/release --output-on-failure -R "^(TestUIQt|TestBlujayBrowser|TestLibWebView|Rust/(libwebview_rust|hub_service)/.*)$"
```
And manually sanity-check:
1. Modifier tap (`Ctrl` / `⌘`) and dead-space right-click open/close the overlay with blurred backdrop and responsive single-key commands.
2. `G` → Isolated folder → sign in → save to Shelf → close Desk folder → reopen from Shelf stays logged in; two separate Isolated bookmarks of the same site maintain separate logins.
3. `Ctrl+N` opens a second viewport onto the same Desk; solid vs. dotted left bar distinguishes this window vs. another window; closing a non-last window preserves all its tabs on the shared Desk.
4. `Ctrl+←`/`→` (or `⌘+←`/`→`) shows the History Trail HUD with deferred commit and `"Close tab?"` gate on forked child tabs.
5. Pinned extension icons and the puzzle overflow button work from the overlay footer (upward-anchored popups, sidebars closing the overlay), and extension cookie/tab APIs keep Isolated and Private folders in separate `cookieStoreId` stores.
