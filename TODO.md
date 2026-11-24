# Blujay TODO

Arc features we don't have yet, by effort.

## Easy: Ladybird already does the hard part

- [ ] **Pinned tabs ("Favorites")**: show pinned tabs first in the overlay, with a key to pin or unpin; optionally jump back to the pinned URL (`Tab::is_pinned()` exists)
- [ ] **History in the search**: typing in the overlay matches history after tabs and bookmarks
- [x] **Copy URL** (Ctrl+Shift+C): a key that copies the current page's URL, with a brief "Copied" toast
- [ ] **Media in the overlay**: mark tabs that are playing audio, and mute them with one key
- [ ] **Downloads**: an `about:downloads` button beside History and Settings
- [ ] **Renaming tabs**: give a tab your own title in the overlay list

## Medium: real features, but self-contained

- [ ] **Spaces**: separate sets of tabs (Work, Personal), each with its own pinned tabs; a row of space names in the overlay and a key to switch; saved with session restore
- [ ] **Auto-archive**: close tabs not used for 12 hours and list them in an "Archived" section of the overlay (builds on the MRU tracking)
- [ ] **Little Arc**: links from other apps open in a small throwaway window, floated by a Hyprland rule
- [ ] **Peek**: preview a link in a small floating window without leaving the page
- [ ] **Command Palette?**

## Harder or uncertain

- [ ] **Boosts**: your own CSS and JS per site (depends on Ladybird supporting injected styles and scripts)
- [ ] **Profiles per space**: separate logins per space (Ladybird seems to have only private windows and one profile)

## Free thanks to Hyprland

- [x] **Split view**: two Blujay windows, tiled side by side
