# Working on Blujay

Blujay is a browser built on Ladybird. Read [BLUJAY.md](BLUJAY.md) before changing its behavior: it describes what Blujay is, and which hooks in Ladybird's files to preserve. Section 3.4 has the commands to build and run the tests.

## Keep BLUJAY.md up to date

Update BLUJAY.md whenever an important behavior changes. It is a spec of Blujay's philosophy and behaviors, written for someone who wants to know what Blujay is. A coding agent should be able to closely, though not exactly, reproduce Blujay from it.

- It is not a changelog. Describe only the current behavior, and replace descriptions of the old one.
- Leave out bug fixes and tiny behavior tweaks.

## Common pitfalls to avoid

- Don't expect Ladybird's `TestBrowserUI` to pass. It's mostly superseded by `TestBlujayBrowser`.
- Put tests of Blujay's behavior in `TestBlujay*` files. Don't edit Ladybird's tests to match Blujay, as that causes merge conflicts.
- Give test programs a full test name or a `*` pattern, such as `TestBlujayBrowser 'command_mode*'`. A partial name without `*` runs 0 tests and still exits with success.
- Only pass whole numbers into `setPixelSize()`. A value like `13.5` will cause Mac builds to fail.
- Qt code has to build on both macOS (Qt 6.11, Clang) and Linux (Qt 6.12, GCC). For example, `QDragEnterEvent` takes a `QPointF` only from 6.12.
- Don't read a page's pixels with `scaled_visible_snapshot()` alone. On macOS it comes back empty, because the Compositor holds the frame. Use `take_scaled_visible_snapshot()`, which can answer later, so check then that the tab is still on the same page.
