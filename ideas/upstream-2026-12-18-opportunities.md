# Upstream Ladybird Sync — Post-Merge Opportunities (`2026-12-18`)

Reference notes from syncing `upstream/master` (`9f01b5150fc` → `ec9344ead0c`, 3,833 commits, Dec 9–18, 2026) into Blujay. Use this checklist after the merge is green to take advantage of new Ladybird features, unblock TODO items, and simplify now-redundant Blujay code.

---

## 1. Big New Features in Ladybird (Dec 9–18, 2026)

### Full WebExtensions Support
- **What landed:** Unpacked & `.xpi` installs, `about:extensions`, Mozilla signature verification, `scripting` API, `tabs.executeScript()` / `insertCSS()` / `removeCSS()`, `webRequest` + `filterResponseData`, `webNavigation`, `cookies`, `storage`, `history`, `bookmarks`, `tabs`/`windows`, `sidePanel` / sidebar, toolbar popups, `chrome_url_overrides.newtab`, native messaging (with Firefox host fallback), private-mode opt-in, and a `File → Extensions` menu item (`9f66c02aec2`).
- **Blujay UX follow-ups:**
  - Since Blujay hides the Ladybird toolbar, extension toolbar buttons/popups (`ea022ddfb15`, `681ac4e05c4`) and extension sidebars (`8559684068a`, `d5f5e75427f`) aren't currently surfaced in the chrome. Decide whether to expose them inside the Blujay Overlay, a command palette, or a dedicated key (e.g., opening `about:extensions`).
  - Decide how `chrome_url_overrides.newtab` (`1231f6dc37a`) should interact with Blujay's `about:newtab` onboarding / New Tab page.
  - Review how Blujay's per-tab/per-folder **Isolated** and **Private** sessions interact with extension permissions, extension `cookies` API (`b3149ce2c9b`), and `allow_in_private_windows` (`15293fea89a`, `80aa7bb2850`).

### Toolbar Update Indicator (`beda793fae2`)
- **What landed:** Update offers moved from an in-page card to a toolbar button with a popover.
- **Blujay UX follow-up:** Decide how (or whether) Blujay wants to surface update availability without a persistent toolbar (e.g., an overlay badge/banner or keeping updates managed by system packaging).

### Shared Per-Window `PageHost` (`2355754247f`, `a8236c6059a`, `1fafd2b1fe0`, `9221907b19e`)
- **What landed:** All tabs in a window now share a single Wayland subsurface / Vulkan window (Linux), native window (Windows), or CALayer (macOS), retaining the previous tab's frame for up to 150ms during tab switches to eliminate flash/flicker.
- **Blujay follow-up:** Re-verify `BlujayBackdrop` live/still blur capture, `OpaqueFullView` optimization, and macOS `NSVisualEffectView` stacking under the shared `PageHost`.

### DNS over HTTPS (DoH) & Custom DNS Exceptions (`e7bb14d5b91`, `256703582bf`)
- **What landed:** Native DoH support and exception lists in `LibDNS` / `RequestServer` / `about:settings`.

### Always Out-of-Process Hub (`7801d62328d`, `0d792eb6b6c`)
- **What landed:** In-process Hub fallback (`LADYBIRD_HUB_IN_OWN_PROCESS`, `Hub::ApplicationHost`) removed; UI binary no longer links Hub internals (~50% smaller UI binary).

### Additional Engine & UI Improvements
- Premultiplied-alpha fix for favicons and cursors (`0bd067aba32`) — fixes dark-mode favicon edge darkening.
- Automatic bookmark favicons from history cache & root `/favicon.ico`, refreshed across redirects (`66e64f4d43a`, `87c7ca4fad4`, `2c37d27b4b0`, `96aeab2dde5`).
- Cached 9-slice floating-surface shadows (`f872b1980c1`) and CPU-memory fallback under persistent cards on Linux (`1a5cc0e16f3`).
- Per-tab zoom preserved when another host's zoom changes (`db67bed7791`).
- `Ctrl/Alt+1–9` protected from web page `preventDefault()` (`0dd7d3c3d89`).
- `Esc` dismisses page JS dialogs (`b6b36abb9e7`); `Cmd+Backspace` deletes to start of address (`50a1f5adc6a`).
- `datalist` suggestions in text inputs (`55c85771e09`); `GuiPrivate` dropped on Linux/Windows (`4c33ec74223`).
- Optional Home button & keyboard shortcut (`b7be5de0795`, `708db256c2e`) and `File → Extensions` (`9f66c02aec2`) — review alongside the TODO items to prune irrelevant Ladybird menu bar items and settings.

---

## 2. Enhancements That Make Blujay Objectives Easier (`TODO.md`)

- **Boosts (per-site CSS & JS) & Hide Element (`TODO.md` → Page Modification):**
  - Ladybird now has `tabs.executeScript()`, `insertCSS()`, `removeCSS()` (`4bc4c4238ee`), and the `scripting` API injections (`b6b99176240`).
  - This removes the upstream engine blocker noted in `TODO.md`. Users can either install WebExtensions (Stylus, uBlock-style element pickers) directly, or Blujay can build first-class native **Boosts** and **Hide Element** on top of the exact same `WebContent` / `LibWebView` CSS/JS injection plumbing.
- **Better Omnibox / Skip Search Result Page (`TODO.md` → Ideas):**
  - `483651add07` (*"Complete a site in the omnibox after one use"*) and `b54556504af` (*"Keep eligibility when folding rows for one site in omnibox"*) improve single-visit domain completion in Ladybird's autocomplete, which Blujay's overlay already queries and reports engagement to.
- **Shared Desk Cross-Window Tab Transfer (`BrowserWindow::transfer_tab_to_viewport`):**
  - `a8236c6059a` shares Wayland backing-store release tracking across windows cleanly under `PageHost`, removing the need for `prepare_for_window_move()`.
  - `7b928c35417` (*"Keep the active tab of a window that a tab moves into"*) introduces native background tab adoption, aligning directly with Blujay's `ActivateTab::No` tab migration on secondary-window close.

---

## 3. Upstream Additions That Make Blujay Code Redundant / Simplifiable *(Completed)*

- [x] **`LADYBIRD_BROWSER_NAME` CMake Option (`88e075b4226`):**
  - Defaulted `LADYBIRD_BROWSER_NAME` to `"Blujay"` in `Meta/CMake/cmake_options.cmake` (keeping `ENGINE_NAME = Ladybird` in `User-Agent` / `Sec-CH-UA`).
  - Reverted `UI/Qt/VersionPage.cpp` back to upstream verbatim (`BROWSER_NAME`) and adopted `BROWSER_NAME` across `LibCore/CMakeLists.txt`, `ProcessManagerWindow.cpp`, `ApplicationActions.cpp`, `Application.cpp`, `Tab.cpp`, `SettingsUI.cpp`, `CrashReportsUI.cpp`, `MediaSessionCoordinator.cpp`, `AudioDaemonSocket.cpp`, and `PulseAudioWrappers.cpp`.
  - Storage paths, profile directories, and OS bundle/desktop IDs (`org.blujay.Blujay.*`) intentionally stay explicit `"Blujay"`.
- [x] **Relative CWD Path Guard in `BlujayAutocomplete` (`f96a14515c1`):**
  - Switched `should_prioritize_blujay_literal_url()` in `UI/Qt/BlujayAutocomplete.cpp` from `classify_user_input_ignoring_local_files()` to `classify_user_input()` now that upstream ignores relative CWD paths while still recognizing explicit absolute file paths (covered in `TestBlujayAutocomplete.cpp`).
- [x] **`prepare_for_window_move()` & Tab Adoption (`a8236c6059a`, `7b928c35417`):**
  - Removed obsolete `prepare_for_window_move()` calls in `BrowserWindow.cpp` and converged `adopt_tab(..., ActivateTab)` with upstream's background-adopt signature.
- [x] **Spare `WebContent` Process Opt-In (`f82be3bcf63`):**
  - Verified Blujay's `open_page_for_new_tab(BrowsingSession&)` guard stays intact so Isolated/Private containers never touch the spare process even when enabled.
- [x] **First-Run `about:welcome` & `is_builtin_new_tab_page` (`04bdada711a`, `aaa2633199b`):**
  - Kept Blujay's override skipping `about:welcome` on first run and updated `BlujayOverlay::is_blank_url()` to use `Application::settings().is_builtin_new_tab_page(url)`.
- [x] **Bookmark Favicon Fetching (`66e64f4d43a`, `87c7ca4fad4`, `2c37d27b4b0`):**
  - Routed `BlujayOverlay::add_tab_bookmark_to_shelf()` through `Application::bookmarks().add_bookmark(...)` with `favicon_is_site_fallback = tab.view().favicon_is_root()` so saved Shelf bookmarks (including deferred/unloaded Desk tabs) automatically inherit cached page favicons and root `/favicon.ico` fallbacks and refresh across redirects.
