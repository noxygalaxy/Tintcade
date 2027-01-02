# Where files live

On Linux, settings and caches go in `~/.config/Tintcade/`, or
`$XDG_CONFIG_HOME/Tintcade` when `XDG_CONFIG_HOME` is set. On macOS the folder is
`~/Library/Application Support/Tintcade`, and on Windows it is
`%APPDATA%\Tintcade`.

## Settings folder

| File | What it holds |
| --- | --- |
| `config.json` | Your settings |
| `library.json` | Your local games |
| `collections.json` | Your collections |
| `style.css` | Your custom CSS |
| `steam.json` | Your Steam session. Keep it private |
| `steam-accounts.json` | Sessions of your other Steam accounts |
| `steam-cache.json` | Cached Steam data |
| `steam-details/` | Cached details of Steam games |
| `steam-installed.json` | Known installed Steam games |
| `epic-accounts.json` | Your Epic accounts |
| `plugins.json` | Which plugins you allowed |
| `interests.json` | Stores you follow or hide |
| `wish-order.json` | The order of your wishlist |
| `wish-sales.json` | Price drops you were told about |
| `saved-games.json` | Saved game states |
| `store-cache/` | Store pages as last seen |
| `art/` | Pictures you picked for games |
| `art-cache/` | Cached cover art |
| `art-kept/` | Small pictures kept for offline use |
| `avatars.json` | Pictures of people |
| `draw-with-graphics-card` | A flag read before the window is drawn |

## Data folder

Plugins and app data go in `~/.local/share/tintcade/`, or
`$XDG_DATA_HOME/tintcade`.

- `plugins/<id>/` — one folder per plugin. The folder name is the plugin id.
- `plugin-data/<id>/` — the folder a plugin may keep its own files in.

## Pictures and videos

Screenshots go to your pictures folder. Recordings go to your videos folder, or
to the folder you choose when you start a recording from the tray.

## Config file

`config.json` is plain JSON. Tintcade writes it to a temp file and renames it, so
a crash does not leave half a file. If a value is missing or bad, Tintcade uses
the default. If the whole file is broken, Tintcade keeps a copy as
`config.invalid.json` and starts with defaults. A list of all settings is in
`lib/config/defaults.dart`.
