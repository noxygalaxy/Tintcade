# Install and build

Tintcade is a Flutter app for Linux. It needs GTK 3 and libsoup 3 from your
system, plus a glibc as new as the one it was built with (2.39 or newer).

## Packages

The release page gives you four choices:

- **Tarball** with `install.sh`. It puts Tintcade in `~/.local/lib/tintcade`,
  adds a menu entry and lets it update itself later. No root needed.
- **Installer** (`-installer.AppImage`). Open it once and it does the same as the
  tarball, without a terminal. Close Tintcade before you update this way.
- **AppImage** for most desktops. It runs straight from the file, but it can only
  tell you about updates, not install them.
- **Steam Deck installer**. Run it in Desktop Mode. It installs Tintcade and can
  replace Steam in Game Mode, or add Tintcade to Steam as a shortcut.

## System needs

Sound and music use GStreamer. If you hear nothing, install `gst-plugins-good`
(Arch name). Recording also uses `gst-plugins-bad` and, for the list of programs
to record the sound of, `pactl`. On AMD and Intel graphics,
install the VA-API plugin too, or Tintcade falls back to `gpu-screen-recorder`
when it is present.

With gtk-layer-shell installed, the in-game overlay stays above games on
Hyprland, Sway and KDE as well.

> **No Flatpak.** Tintcade reads Steam's files, starts games on your machine and
> watches game windows. A sandbox would block most of that.

## Build it yourself

You need Flutter 3.50 or newer, Dart, and the Linux build tools. The packages
for Debian and Ubuntu are listed in [contributing](contributing.md).

```
git clone https://github.com/Tintcade/Tintcade.git
cd Tintcade
flutter pub get
flutter run
```

For a release build, use `flutter build linux --release`. The packaging scripts
in `packaging/linux` turn that build into the tarball and AppImages above. See
`packaging/README.md` for how the packages, the Game Mode switch and the release
workflow fit together.

## Which build should I pick?

Pick the installer if you want updates inside the app, or the tarball if you
would rather use a terminal. Pick the AppImage if you
want one file you can move around. Pick the Steam Deck installer if you want
Tintcade to start in place of Steam in Game Mode.
