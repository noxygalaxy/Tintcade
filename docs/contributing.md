# Contributing to Tintcade

Thanks for your help. Tintcade is an early project, and every bug report, fix,
translation and idea helps.

## Talk to us

- Open an issue for bugs and ideas:
  [github.com/Tintcade/Tintcade/issues](https://github.com/Tintcade/Tintcade/issues)
- Join the Discord to ask questions and talk to other contributors:
  [discord.gg/3UpvC9FWTx](https://discord.gg/3UpvC9FWTx)

Before you start on a big change, open an issue first. This avoids work that does
not fit the project.

## What Tintcade is built with

- Flutter and Dart for the app (`lib/`, `test/`).
- Native C++ for the Linux window, overlay, recorder and Steam bridge
  (`linux/runner/`).
- Material You (Material 3) for the look: dark and light themes, no shadows, no
  ripples, rounded shapes and a floating dock.
- Steam and Epic code in `lib/steam/` and `lib/epic/`. Epic uses the bundled
  `legendary` tool in `third_party/legendary/`.
- Plugins in `lib/plugins/`, with a guide in [Plugins](plugins.md).

The app is Linux only for now. The README shows what is done and what is still
open.

## Get the app running

You need the Flutter SDK (3.50.x works) and Dart. Then:

```
git clone https://github.com/Tintcade/Tintcade.git
cd Tintcade
flutter pub get
flutter run
```

On Linux you also need these system packages (same list as the release build):

```
sudo apt-get install -y --no-install-recommends \
  clang cmake ninja-build pkg-config desktop-file-utils file \
  libgtk-3-dev libsoup-3.0-dev \
  libjson-glib-dev libsqlite3-dev libfontconfig-dev \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libpulse-dev \
  libegl-dev libgles-dev \
  libx11-dev libxi-dev libxext-dev libxfixes-dev libxres-dev \
  libwayland-dev libwayland-bin libpixman-1-dev libdrm-dev \
  libxkbcommon-dev libxkbcommon-x11-dev libxcb1-dev \
  libxcb-composite0-dev libxcb-dri3-dev libxcb-present-dev libxcb-render0-dev \
  libxcb-shape0-dev libxcb-shm0-dev libxcb-sync-dev libxcb-util-dev \
  libxcb-xfixes0-dev libxcb-xkb-dev
```

Check the build and the tests:

```
flutter analyze
flutter test
flutter build linux --release
```

Run only the tests that touch your change when you can. For example:

```
flutter test test/widget_test.dart
```

## Ways to help

### Report a bug

Tell us what you did, what you expected and what happened. Add your Linux
version, desktop (GNOME, KDE, Hyprland, ...), and a screenshot or log when you
can. Logs help a lot with Steam, Epic and overlay problems.

### Write code

- Keep changes small and focused. One fix or feature per pull request.
- Follow the code around you. Use the tokens in `lib/tokens.dart` for colors,
  shapes and motion. Do not hardcode colors in widgets.
- Keep the Material You rules: no shadows, no ripples, tonal surfaces, and
  motion that respects reduced motion.
- Keep text in the UI simple.
- Save user data the same way as the rest of the app: atomic writes, and
  defaults when a value is missing or bad.
- Add or update a test when you change logic. Keep test names short, like
  `saves_and_loads`, `missing_file`, `bad_values`.

### Translate

The app UI is in English, and translations live in `assets/lang/`. The folder
has its own guide in `assets/lang/README.md`. These commands help:

```
python3 tool/l10n/extract.py
python3 tool/l10n/extract.py --check tr
flutter test test/l10n_test.dart
```

### Write a plugin

Plugins add launchers, cards on game pages, commands and styles. Read
[Plugins](plugins.md) and the example in `docs/plugins/itch-local/`. Plugins run
without a sandbox, so keep them small and safe.

### Write a theme

Colors, sizes and custom CSS are covered in [Themes and custom CSS](themes.md).
`lib/css/gruvbox.dart` is a full theme you can copy as a base.

### Improve the docs

Fixes to the README, `docs/`, and comments are welcome. The website shows the
Markdown files in `docs/`, so one edit updates both. If you add or finish a
feature, tick its box on the roadmap when it really works.

## Before you open a pull request

1. Make sure the app runs on your machine.
2. Check that desktop mode and couch mode still work.
3. Run `flutter analyze` and the tests for your change.
4. Fill in the pull request template:
   - what changed,
   - the related issue,
   - how you tested it,
   - screenshots for visual changes,
   - that desktop mode and couch mode still work,
   - that you updated the README or roadmap if needed.

Do not commit build output, secrets, or personal config files.

## Releases

Releases are made by the maintainers. A tag like `v0.2.0` that matches the
version in `pubspec.yaml` starts the release workflow. See `packaging/README.md`
for how packages are built.

## License

By contributing, you agree that your work is shared under the same license as
the project. Read the repository for the license file.
