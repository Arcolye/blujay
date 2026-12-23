<p align="center">
  <img src="blujay.svg" alt="Blujay logo" width="96" height="96">
</p>

<h1 align="center">Blujay</h1>

<p align="center">
  A content-forward, keyboard-friendly web browser built on the <a href="https://ladybird.org">Ladybird</a> web engine.<br>
  <a href="https://blujaybrowser.com">blujaybrowser.com</a> · <a href="https://github.com/Arcolye/blujay/releases">Releases</a> · <a href="BLUJAY.md">Architecture &amp; Features</a>
</p>

> [!IMPORTANT]
> Blujay is **alpha software** built on Ladybird's alpha web engine. Some websites will not render or behave as expected, and crashes will happen.
> Please report issues on the [Blujay issue tracker](https://github.com/Arcolye/blujay/issues).

---

## Philosophy

Most browsers surround the web page with persistent chrome and tie your browsing state to individual windows. Blujay flips that around:

* **Show me the content.** The web page fills 100% of the window—no tab bar, no toolbar, no bookmarks strip.
* **Control with 1 key tap.** Tap **left `Ctrl`** (Linux) or **`⌘`** (macOS)—or right-click empty page space—to open the full-window **Overlay** in Command Mode, where single-letter keys (`T`, `L`, `W`, `G`, `P`, `I`, `S`, `U`, `?`) drive everything. Standard shortcuts (`Ctrl+L`, `Ctrl+T`, `Ctrl+W`, `Ctrl+Tab`, `Ctrl+1–9`) also work directly from the page.
* **Desk & Shelf.** The **Desk** holds what you're actively working on (open tabs, forked child branches, and task folders, with session restore on by default). The **Shelf** holds permanent bookmarks and folders (`1`–`9`).
* **Folders are tasks and containers.** Step into any Desk folder (`→`) to scope your workspace, or mark any folder or standalone tab as **Normal**, **Isolated** (persistent, self-contained cookies/storage/cache), or **Private** (ephemeral, wiped on close).
* **A window is a viewport, not a session.** Every Blujay window shares the same Desk and Shelf.
* **Built for flow.** Includes a floating History Trail HUD (`Ctrl+←/→` or `⌘+←/→`), Markdown and Netscape `bookmarks.html` import/export, Web Extensions in the overlay footer, and live Omarchy theme syncing on Linux.

Press **`?`** inside the overlay (or open `about:shortcuts`) to view all keyboard shortcuts. For a full feature and architecture reference, see [BLUJAY.md](BLUJAY.md).

---

## Download & Install

Grab the latest alpha release from [blujaybrowser.com](https://blujaybrowser.com) or [GitHub Releases](https://github.com/Arcolye/blujay/releases).

### Linux — AppImage (x86_64)

```bash
chmod +x blujay-*-Linux-x86_64.AppImage
./blujay-*-Linux-x86_64.AppImage
```

### Linux — Flatpak (x86_64)

```bash
flatpak install --user blujay-*-Linux-x86_64.flatpak
flatpak run com.blujaybrowser.Blujay
```

### Arch Linux / Omarchy

Use the AppImage above for now. An AUR package (`blujay-bin`) is planned; see [Meta/Packaging/aur/](Meta/Packaging/aur/).

### macOS (Apple Silicon)

1. Download `blujay-*-macOS-arm64.dmg`, open it, and drag **Blujay** into **Applications**.
2. Alpha builds are currently **unsigned**. On first launch, remove the quarantine attribute so macOS Gatekeeper lets it open:
   ```bash
   xattr -cr /Applications/Blujay.app
   ```

---

## Building from Source

Blujay uses Ladybird's CMake/Ninja/vcpkg/Rust build system. See [Documentation/BuildInstructionsLadybird.md](Documentation/BuildInstructionsLadybird.md) for prerequisites and build instructions:

```bash
./Meta/ladybird.py run
```

---

## Credits & License

Blujay is built on the [Ladybird](https://ladybird.org) web browser and its independent web engine (LibWeb, LibJS, LibWasm, LibGfx, LibMedia, and more).

Licensed under the **2-clause BSD license**—see [LICENSE](LICENSE). Third-party software licenses and LGPL source archives are included with each release (and viewable inside the browser at `about:licenses`).
