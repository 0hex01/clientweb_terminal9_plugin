# clientweb

ClientWeb is a desktop terminal emulator whose main job is opening web pages.
Its embedded WebKitGTK engine renders real CSS, images, JavaScript, forms, and
responsive layouts. It does not launch Chromium or Firefox.

## Run

```sh
./clientweb https://example.com
./clientweb example.com
./clientweb "how do solar panels work"
./clientweb --search "how do solar panels work"
clientweb help
```

For the short `clientweb` command to work from any directory, add it to your
local command path:

```sh
ln -s "$HOME/CascadeProjects/clientweb terminal9 plugin/clientweb" "$HOME/.local/bin/clientweb"
```

After that, `clientweb` opens the terminal emulator. From its shell, run:

```sh
url https://example.com
url private https://example.com
add bookmark
bookmarks
bookmarks 2
help
history
history 5
back
forward
private
private off
clear history
close
exit
```

## Terminal9 Plugin

`clientweb-terminal9.bash` exposes `clientweb` and `url` in Terminal9's
interactive Bash panes. With Terminal9 2.8.3 or newer, install it from a pane:

```sh
plugin "/home/user/CascadeProjects/clientweb terminal9 plugin/clientweb-terminal9.bash"
```

The Terminal9 plugin command loads it in the current pane and saves it for new
panes. Then use `clientweb` to open the ClientWeb terminal/browser window,
`clientweb <address>` to open a page there, or `url <address>` as a shortcut.
`url private <address>` opens a one-off private page. Set
`CLIENTWEB_PLUGIN_ROOT` to this project's directory or `CLIENTWEB_LAUNCHER` to
the launcher path if you move the project.

The same plugin is included in the Terminal9 2.8.3 source tree's `plugins/`
directory, so panes launched from that build load the commands automatically.
Terminal9 plugins are Bash shell extensions, so they add commands to panes;
they do not embed the GTK/WebKit page inside Terminal9's VTE widget. From a
Terminal9 pane, `url` launches ClientWeb in its own window. Terminal9 handles
its shell command history independently of ClientWeb's website history.

The webpage renders directly beneath the terminal prompt in the same pane, with
no browser chrome around the page. It is an actual embedded browser page, not a
screenshot: links, forms, JavaScript, scrolling, and page controls remain
interactive. The terminal prompt stays visible above it. Press Ctrl+Shift+T to
hide the page and use the full terminal; press Ctrl+L while the page is shown
to enter another address. Use `back` and `forward` to navigate this pane's
page history; Alt+Left/Right provides the same navigation and F5 reloads.
Right-click a link and choose **Open in New Tab** to open it in a separate
terminal/browser tab, or **Open Link in Private Tab** to create a separate
private tab.

Run `close` in the terminal to hide the webpage and return to the full terminal.
Each notebook tab has an `x` close button. Typing `exit` closes the current tab;
if it is the last tab, it closes the ClientWeb window.
`private` switches this pane to an ephemeral browsing context; `private off`
returns to normal browsing and discards that context. Switching modes starts a
fresh page; enter a URL again after toggling. While private mode is on, URLs,
bookmarks, address-bar navigation, and links stay in that pane's private context
and are not added to website history. Bash history recording is paused for the
pane until `private off`; the `private` command itself is removed when enabling
the mode. `url private <address>` remains available for a single private
navigation and removes its URL command from Bash history. Ephemeral site data
is memory-backed, but Linux may swap memory and explicit downloads can persist.

`history` lists normal website visits, newest first. `history 5` deletes entry
5 and its matching legacy URL command from Bash history. `clear history`
removes website history and clears the embedded Bash history file; it does not
modify `.bashrc`. Normal website visits are stored in
`~/.local/share/clientweb/history.txt` with owner-only permissions. Private
browsing does not hide your network activity from websites or your network.

`add bookmark` saves the currently displayed normal page. Private pages cannot
be bookmarked. `bookmarks` shows a numbered list and prompts for a selection;
press Enter to cancel. `bookmarks 2` opens bookmark 2 directly. Bookmarks are
stored separately in `~/.local/share/clientweb/bookmarks.tsv`.
You can also run `clientweb https://example.com` from a regular terminal to
start ClientWeb with that page already displayed.

For GTK/WebKit graphics-driver compatibility, ClientWeb disables WebKit's
DMABUF renderer by default. Set `CLIENTWEB_HARDWARE_RENDERING=1` to opt back in.
If a page still stalls, `CLIENTWEB_SOFTWARE_RENDERING=1` tests full
software-compositing mode; video and complex graphics may run more slowly.

For interaction diagnostics, launch with `CLIENTWEB_DEBUG=1`. It records
WebView sizing, pointer press/release delivery, focus, link hover hit-tests,
navigation policy decisions, load failures, and WebKit process exits without
logging page URLs. Diagnostics go to
`$XDG_STATE_HOME/clientweb/debug-<pid>.log` (normally
`~/.local/state/clientweb/`), not the embedded terminal, so verbose logging
does not block the GTK event loop.

For a text-only session inside the terminal, use Lynx:

```sh
./clientweb --text https://example.com
./clientweb --dump https://example.com
```

## Requirements

- Python 3
- `g++`, Make, pkg-config, GTK 3, and VTE development files
- WebKitGTK 4.1 runtime (`libwebkit2gtk-4.1-0`)
- Optional: Lynx for `--text` and `--dump` (`sudo apt install lynx`)

On Debian or Ubuntu, install the build/runtime packages with:

```sh
sudo apt install build-essential pkg-config libgtk-3-dev libvte-2.91-dev libwebkit2gtk-4.1-0
```

No clientweb account, API key, or tracking service is used. URLs are passed
to the embedded WebKit engine.

The native app is built automatically on first launch. To build it manually,
run `make`.

The `url`, `private`, `private off`, `add bookmark`, `bookmarks`, `history`,
`back`, `forward`, `clear history`, and `close` commands are available in
ClientWeb's embedded Bash shell. The Bash `exit` command closes the current tab
or the window when it is the last tab. `--text` opens a Lynx session instead
of the graphical app.
