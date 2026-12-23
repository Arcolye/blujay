# Publishing `blujay-bin` to the AUR

Once a Blujay release (for example `v0.1.0-alpha.1`) is published on GitHub Releases:

1. Create an AUR account at <https://aur.archlinux.org> and add your SSH public key.
2. Clone the empty AUR package repo (this registers `blujay-bin` on first push):
   ```bash
   git clone ssh://aur@aur.archlinux.org/blujay-bin.git
   cd blujay-bin
   ```
3. Copy `PKGBUILD` from this directory, update `_upstream_ver` and `pkgver` if needed, then update checksums and `.SRCINFO`:
   ```bash
   cp /path/to/blujay/Meta/Packaging/aur/PKGBUILD .
   updpkgsums
   makepkg --printsrcinfo > .SRCINFO
   ```
4. Test building and installing locally:
   ```bash
   makepkg -si
   ```
5. Commit and push to the AUR:
   ```bash
   git add PKGBUILD .SRCINFO
   git commit -m "Release 0.1.0-alpha.1"
   git push -u origin master
   ```
