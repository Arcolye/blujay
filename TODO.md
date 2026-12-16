# Blujay TODO

## Bugs

- [x] **Search suggestions?**: I enabled search suggestions in Ladybird settings, but I don't see them in the Blujay URL bar
- [x] V (paste) command should open new tab, not replace current tab
- [x] "Draft" label never goes away, even after form submission or clear field *(removed Draft badge for now)*
- [x] After switching back to Blujay with the overlay on, the overlay doesn't respond to keys until I close and re-open the overlay.
- [x] After I close a window, it doesn't go back to a page I was on before that.
- [ ] Still doesn't respond to keys properly after switching back to Blujay. Details: <details here>
- [ ] After closing a 2nd window, the 1st window still shows the closed window's active tab as active in another window (dotted line indicator)

## Tweaks

- [ ] Investigate UI proportions on other resolutions/scales. Looks great on my Omarchy at 3x scale.
- [ ] Change "Private" to "Ghost" in UI? Conveys ephemeral nature of session.
- [x] Asymmetrical: there's "+Tab" on desk header, and "+Folder" on shelf header, even though you can make folders on desk, and the URL bar already has a "+" to the right of it. Not sure what to do there. *(added arbitrarily nested Desk folders with session inheritance, made both Desk and Shelf headers `+ Folder`, and kept top-bar `+` as the single scope-aware New Tab button with right-click session menu)*
- [x] Add energy saver option: overlay live blur or snapshot blur or depends on power source. Background: I think the live blur (at least on linux) is CPU intensive, so we can save energy by capturing and blurring the page once on opening the overlay. *(added Appearance → Overlay blur: Auto / Live / Still on non-macOS, defaulting to Auto using fast sysfs power check on overlay open)*
- [ ] Make default page zoom 110% the initial setting. "Content-forward".

## Features

- [x] Make tab favicons fill the badge. Why shouldn't we make the visually interesting part bigger?
- [x] **History in the search**: typing in the overlay matches history after tabs and bookmarks, ranked by Ladybird's own autocomplete
- [x] **Learn from picks in the overlay**: report the row picked from the overlay to Ladybird's autocomplete service (`record_engagement`), as its address bar does, so history ranking improves from what's chosen in Blujay (the overlay only queries it for now)
- [x] **Copy URL** (Ctrl+Shift+C): a key that copies the current page's URL, with a brief "Copied" toast
- [x] **Media in the overlay** (`m`): the list marks tabs that are playing or muted, and `m` mutes or unmutes the selected one
- [x] **Downloads** (`j`): opens `about:downloads`, as Ctrl+J does in other browsers (a key rather than a button)
- [x] **Renaming tabs**: give a tab your own title in the overlay list
- [x] Use SVG from worktree (may need to recreate it from original white background image) *(replaced all logo PNGs with pure vector `blujay.svg`, vector freedesktop/macOS AppIcon SVGs, and SVG-rendered PNG sizes)*
- [x] "Trails" as a term to better convey the reality of "Tabs" was smart, but after 20 years of using the word "Tab" to describe a...tab, well I think we should completely eliminate the word "trail" and stick with the word "tab" in the UI, and in the code to the extent Ladybird uses that term. Also "trail" adds an incongruent metaphor to our Desk & Shelf analogy.
- [ ] **Rebindable keys**: pick your own keys in `about:shortcuts`; the overlay and the page already read one table, in `UI/Qt/BlujayKeymap.cpp`
- [ ] Onboarding: don't start with customization. Just show the New Tab page, with instructions: "Tap Ctrl / Right Click"
- [ ] Remove irrelevant Ladybird menu bar items
- [ ] Remove irrelevant Ladybird settings

## Page Modification

- [ ] **Boosts**: your own CSS and JS per site (depends on Ladybird supporting injected styles and scripts)
- [ ] **Hide element**
- [ ] Togglable content mode (reader mode, zen mode): small local llm (or something programmatic) finds the primary content in a webpage and renders it simple and large. Nav links negotiable.

## Ideas: parked, still thinking

- [x] **Nested tabs**: tabs opened from links become children of the tab they came from, indented in the overlay list; Ctrl+T tabs are top-level. Benefits, challenges and open questions in [ideas/nested-tabs.md](ideas/nested-tabs.md)
- [x] Get rid of "Hold"? If you want something to stay for a few days to a week, it can stay on the desk. Otherwise move it to the shelf. That's what a shelf is for. Then remove it.
- [ ] **Desk top-level item limit**: cap the number of top-level items on the Desk so older items naturally fade out as newer tabs push them out of relevance (100?)
- [x] Position the "forked" pill where where the link (if any) was clicked, not center top.
- [x] Similarly, indicate within the page or the cursor styling on hover when an ordinary left-click will open a new page *(implemented as a click-anchored "New tab ↗" pill whenever a link opens a foreground child tab, covering both `target="_blank"` and JS `window.open()`)*
- [x] Need more mouse controls on the overlay: right click context menus, new tab, ...
- [x] Export tabs and folders as markdown
- [x] Import text/markdown as tabs on desk (paste into URL bar)
- [x] All Blujay windows have the same desk and shelf tabs? New window is for new window, not new session. We have folder "tasks" for sessions *(all regular Blujay windows now act as viewports onto one shared Desk & Shelf, transferring/swapping tabs seamlessly across windows and migrating tabs to a surviving window on close)*
- [x] Better first suggestion - When typing in the URL bar, I don't want the first suggestion to be "Go to <input>" until it really starts to look like a valid URL.
- [ ] **Skip Search Result Page ("I'm Feeling Lucky")**: typing a site name you've never visited (e.g. `hacker n`) suggests the direct destination (`Hacker News` — `https://news.ycombinator.com`) so you can jump straight there without going through a search results page.
- [x] 'U' for undo (after closing a tab, after...anything else?) *(undoes closed Desk tabs, whole Desk folders, tab branches, removed Shelf bookmarks/folders, and renames; deduplicated with `Shift+T`)*
- [x] Treat each folder as having its own options: private? self-contained cookies? You don't need private mode if you can have private folders. Isolation. *(unified Normal / Isolated / Private session modes for both folders and standalone tabs on Desk and Shelf, with persistent per-container cookies/storage/cache and Private windows replaced by Private folders)*
- [x] In tab history navigation, source tab's history is also prepended. If we nav back to the beginning, to the point where this tab was forked from another, there's a "Close tab?" node there that offers one keypress of resistance before closing the tab and returning to the source tab. (what if source tab has been closed?) *(severs the fork link if the source tab closes; also shows the trail HUD transiently for mouse Back/Forward, trackpad swipe, and Back/Forward actions)*
- [x] Should navving back from a new tab close the tab (so you're back on the original page)? *(yes for forked child tabs, gated behind the one-step "Close tab?" node)*
- [ ] When forking a tab, switch parent<->child if the child's URL is a higher level on the same domain name?
- Other ideas for undo:
  - [ ] Graduating a tab to a folder space
- [ ] **Command Palette?**
- [ ] Shortcut numbers change to Shelf side when you tab over to the shelf side

## Rejected features from Arc

- **Auto-archive (12-hour timer)** *(will not implement)*: closing tabs after a fixed number of hours doesn't fit the Desk model—Desk tabs should stay around and naturally fade out as newer tabs push them down (possibly with a cap on top-level Desk items instead)
- **Little Arc**: links from other apps open in a small throwaway window, floated by a Hyprland rule
- **Peek**: preview a link in a small floating window without leaving the page
- **Spaces**: separate sets of tabs (Work, Personal), each with its own pinned tabs; a row of space names in the overlay and a key to switch; saved with session restore
