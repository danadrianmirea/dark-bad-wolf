# Dark Bad Wolf

A Linux desktop fork of [BadWolf 1.1.0](https://hacktivis.me/projects/badwolf)
using GTK 3, WebKitGTK 4.1 and libsoup 3. The executable is still called
`badwolf`. GTK prefers the dark theme and JavaScript is always enabled.

## Build and install on Linux Mint 22 or Ubuntu 24.04

```sh
sudo apt install build-essential pkg-config gettext python3 libgtk-3-dev libwebkit2gtk-4.1-dev libsoup-3.0-dev libxml2-dev libsecret-1-dev gnome-keyring
make PREFIX="$HOME/.local"
make test
make PREFIX="$HOME/.local" install
"$HOME/.local/bin/badwolf"
```

Use the same prefix for compilation and installation. Run `make clean`
before changing it. Installation replaces an existing BadWolf under that prefix.

## Passwords

On a trusted HTTPS login page, click **Passwords**, enter your credentials
and click **Save**. Open the dialog again to fill the form, replace the
login, or delete it. The desktop Secret Service stores one login per
origin. Filling is manual and does not submit the form. It requires a
single visible password field and a same-origin form in the main document.

## Ad blocking

The build converts the bundled [Peter Lowe ad server list](https://pgl.yoyo.org/adservers/)
into WebKit rules with Python. No network access is needed during compilation.
To refresh the snapshot, replace `ad-domains.txt` with the
[plain domain list](https://pgl.yoyo.org/adservers/serverlist.php?hostformat=plain&showintro=0&mimetype=plaintext)
and rebuild and reinstall. An existing `~/.config/badwolf/content-filters.json`
overrides the installed rules. Updates are manual.

See [COPYING](COPYING) and the [upstream README](README.upstream.md) for
the original project's license and background.
