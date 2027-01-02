# If something breaks

Start with the easy checks. Most problems come from a missing system package or
a custom style that does not fit.

## No sound

GStreamer is missing its good plugins. Install `gst-plugins-good`, or the
matching package for your distro. Music, trailers and UI sounds all need it.

## Trailers or game videos do not play

They use GStreamer too. Install the good plugins and the bad plugins of your
distro (`gst-plugins-good` and `gst-plugins-bad` on Arch). Trailers play inside
Tintcade with sound.

## The overlay does not show on a game

On Hyprland, Sway and KDE, install gtk-layer-shell so the overlay can stay above
the game.

## Recording does not work

Recording uses GStreamer's good and bad plugins. On AMD and Intel graphics it
also needs the VA-API plugin (`gst-plugin-va` on Arch). When it is missing,
Tintcade falls back to `gpu-screen-recorder` if that is installed.

Recording the screen from the tray, without a game, always needs
`gpu-screen-recorder`.

## The app starts with a broken layout or colors

Start it with `TINTCADE_NO_CSS=1` to skip custom CSS, then fix or remove
`style.css` in your config folder. The editor in settings shows what the engine
marked as a problem.

## A plugin stopped working

Open the plugins page to read the error. Three failures in a row and Tintcade
stops asking until you run it by hand again. A plugin also turns off when a file
in its folder changes, until you allow it again.

## The app will not start on an older distro

The packages need a glibc as new as the one they were built with (2.39 or
newer). On an older distro, build from source. See
[Install and build](install.md).

## Steam data looks old or wrong

Sign out and in again in settings, or close Tintcade and remove
`steam-cache.json` and the `steam-details` folder from your config folder.

## Still stuck?

Ask on [Discord](https://discord.gg/3UpvC9FWTx), or open an issue on
[GitHub](https://github.com/Tintcade/Tintcade/issues). Include:

- your distro and desktop (GNOME, KDE, Hyprland, ...),
- whether you use the installer, the AppImage, the tarball or the Steam Deck
  installer,
- what you did before it broke, and any log or screenshot you have.
