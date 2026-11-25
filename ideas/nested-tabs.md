# Idea: nested tabs

Status: **parked** (2026-11-24). Thinking it over before building anything.

## The idea

Any tab opened with Ctrl+T is a top-level tab in the overlay's tab list. Any tab opened from a link (middle-click,
Ctrl+click, a normal click on a `target="_blank"` link, and so on) opens as a child of the tab that held the link. A
child tab is indented one level from its parent.

It seems like a good idea, but there might be gotchas. The MRU tab cycling might get complicated.

## Feasibility

Ladybird passes the source tab along for all three ways a page can open a new tab: Ctrl/middle-click,
`target="_blank"`, and `window.open`. They all reach the UI with a `source_view_id`, through `open_url_in_new_tab`,
`open_navigation_in_new_tab` and `open_view_in_new_tab` in `UI/Qt/Application.cpp`. So knowing a tab's parent is
reliable, and the hard part is design, not plumbing.

## Benefits

- **Your tabs keep their history.** "These five tabs came from that search results page" is preserved for free. That's
  what people love about Firefox's Tree Style Tab.
- **Grouping without effort.** Each tree is a research trail. It's like Spaces, but automatic: you never file a tab
  anywhere.
- **Easier cleanup.** "Close this search and everything I opened from it" becomes one action.
- **It fits Blujay well.** There's no tab strip to squeeze a tree into. The overlay is already a tall vertical list,
  which is the ideal place to show a tree.

## Challenges, with suggested answers

1. **The list order vs. MRU.** This is the big one. Today the overlay sorts tabs by recent use, but a tree needs a fixed
   order (parent, then its children). Suggestion: split the two jobs.
   - The overlay list becomes a map: tree order, with trees sorted by when you last used *any* tab in them, and tabs
     within a tree kept in the order they were opened. The tree you're working in rises to the top, while its layout
     stays put.
   - Ctrl+Tab stays flat MRU, for quickly flipping between tabs. Each entry could show its parent, like
     "Search results › Article", so you keep the context.
   - A side benefit: the numbers 1–9 become stable. Today they shift whenever recency changes, but positions in a tree
     mostly stay put.
2. **Closing a parent.** Suggestion: `w` closes just that tab and moves its children up to the closed tab's level, so
   nothing you opened disappears by surprise; `Shift+W` closes the whole branch. Tree Style Tab works roughly this way.
3. **Rabbit holes get deep.** Following a chain of links (Wikipedia, docs) gives a tree ten levels deep, and the
   indentation eats the row width. Suggestion: cap the indent at around four levels and show a depth marker beyond that.
4. **"Opened from this tab," not "from this page."** If a parent tab navigates elsewhere, its children stay its
   children, even though the page they came from is gone. Probably fine, since the tab is the unit you work with.
5. **Which new tabs are top-level.** Ctrl+T, and anything else you type yourself: `t`, a typed address with Ctrl+Enter,
   a bookmark opened in a new tab, `about:` pages, and new windows. Pages only create children; you create top-level
   tabs. Open: **duplicate tab** (sibling of the original?) and **reopen closed tab** (back in its old place, if its
   parent still exists).
6. **Saving the tree across restarts.** Without persistence, every restart flattens the tree, and the feature would feel
   broken. Suggestion: keep parent links in a small Blujay file keyed by Ladybird's session tab IDs, rather than
   changing Ladybird's session format, so the patch to Ladybird stays small for rebases. (This also raised the question
   of whether session restore works in Blujay at all; that's being looked at separately.)
7. **Search and filtering.** A matching child out of context is confusing. Suggestion: show results flat, each with its
   parent, like the switcher.
8. **Collapsing, and moving tabs between trees.** Big trees will eventually want collapse and expand, and you'll want
   to fix a tab that landed in the wrong tree (indent and outdent, like an outliner). These need keys: `←`/`→` are
   already back and forward, so `[` `]` or `<` `>` would be candidates. Leave both out of a first version.
9. **Multiple windows.** A tab moved to another window becomes top-level there.

## A first version, if we build it

The smallest version that's useful and survives restarts:

1. Record each tab's parent when it's created.
2. Show the tree order with indentation, sorting trees by their most recent use.
3. Keep Ctrl+Tab flat, with the parent shown.
4. Make `w` move children up a level.
5. Persist the parent links.

Leave collapsing, moving tabs between trees, `Shift+W` and indent markers for later rounds.

## Open questions

- **Tree order:** sort trees by most recent use, or keep them in creation order, so the overview never moves?
- **Closing a parent:** move its children up a level, or close them along with it?
