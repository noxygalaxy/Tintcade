import 'dart:async';
import 'dart:io';

import 'package:material_ui/material_ui.dart';

import '../l10n/l10n.dart' show languagesReady;
import '../css.dart';
import '../assistant.dart';
import '../config.dart';
import '../game_detail.dart';
import '../game_library.dart';
import '../couch_mode/screen_dialog.dart';
import '../notifications.dart';
import '../paths.dart';
import '../platform.dart' show errorText;
import '../setup_steps/appearance_step.dart';
import '../steam.dart';
import '../steam_deck.dart';
import 'game_mode_rows.dart';
import '../tokens.dart';
import '../updates/updates.dart';
import '../widgets.dart';
import 'app_update.dart';
import 'controllers_page.dart';
import 'plugins.dart';
import 'recording_settings.dart';
import 'report.dart';
import 'steam_limit.dart';
import 'steam_offline.dart';
import 'steam_options.dart';
import 'dialogs/style_editor.dart';

const _settingsTabs = [
  ('appearance', 'Appearance'),
  ('accessibility', 'Accessibility'),
  ('library', 'Library'),
  ('downloads', 'Downloads'),
  ('sound', 'Sound'),
  ('notifications', 'Notifications'),
  ('controllers', 'Controllers'),
  ('recording', 'Recording'),
  ('assistant', 'AI'),
  ('startup', 'Startup'),
];

/// The part of the settings to show next, asked for from elsewhere.
final settingsTab = ValueNotifier<String?>(null);

class SettingsView extends StatefulWidget {
  const SettingsView({
    super.key,
    required this.config,
    required this.onChange,
    required this.onReloadLibrary,
    this.first,
  });

  final Config config;
  final ValueChanged<Config> onChange;
  final VoidCallback onReloadLibrary;
  final FocusNode? first;

  @override
  State<SettingsView> createState() => SettingsViewState();
}

class SettingsViewState extends State<SettingsView>
    with TickerProviderStateMixin {
  late String _tab = settingsTab.value ?? 'appearance';
  late final Map<String, FocusNode> _tabNodes = {
    for (final (tab, _) in _settingsTabs)
      tab: tab == _tab ? widget.first ?? FocusNode() : FocusNode(),
  };
  bool _leaving = false;
  bool _importing = false;
  bool _cleaning = false;
  Timer? _leaveTimer;
  late final AnimationController _tabIn = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 220),
  )..forward();
  late final AnimationController _leave = AnimationController(
    vsync: this,
    duration: const Duration(milliseconds: 140),
  );

  @override
  void dispose() {
    settingsTab.removeListener(_asked);
    for (final node in _tabNodes.values) {
      if (node != widget.first) node.dispose();
    }
    _leaveTimer?.cancel();
    _tabIn.dispose();
    _leave.dispose();
    super.dispose();
  }

  @override
  void initState() {
    super.initState();
    settingsTab.addListener(_asked);
  }

  void _asked() {
    if (settingsTab.value case final tab?) _go(tab);
  }

  void step(int by) {
    if (_leaving) return;
    final at = _settingsTabs.indexWhere((tab) => tab.$1 == _tab) + by;
    if (at < 0 || at >= _settingsTabs.length) return;
    final next = _settingsTabs[at].$1;
    _go(next);
    final node = _tabNodes[next]!..requestFocus();
    if (node.context case final chip?) {
      unawaited(Scrollable.ensureVisible(chip, alignment: .5));
    }
  }

  void _go(String next) {
    settingsTab.value = null;
    if (next == _tab || _leaving) return;
    setState(() => _leaving = true);
    _leave.forward(from: 0);
    _leaveTimer?.cancel();
    _leaveTimer = Timer(const Duration(milliseconds: 140), () {
      if (!mounted) return;
      setState(() {
        _tab = next;
        _leaving = false;
      });
      _leave.value = 0;
      _tabIn.forward(from: 0);
    });
  }

  Future<void> _importSteamGames() async {
    if (_importing) return;
    setState(() {
      _importing = true;
    });
    try {
      final games = await importInstalledSteamGames();
      if (!mounted) return;
      final message = games.isEmpty
          ? 'No installed Steam games found.'
          : 'Imported ${games.length} installed Steam game${games.length == 1 ? '' : 's'}.';
      notifications.notify(
        title: games.isEmpty ? 'Steam import' : 'Steam games imported',
        body: message,
        icon: 'download',
      );
      widget.onReloadLibrary();
    } catch (error) {
      final message = errorText(error);
      notifications.notify(
        title: 'Steam import failed',
        body: message,
        icon: 'error',
      );
    } finally {
      if (mounted) setState(() => _importing = false);
    }
  }

  Future<void> _cleanSteamFiles() async {
    if (_cleaning) return;
    setState(() => _cleaning = true);
    try {
      final existing = widget.config.startup.steamSource ==
              steamSourceExisting
          ? findExistingSteamRoot()
          : null;
      final root = Directory(existing ?? steamClient.home.path);
      final bytes = await steamCleanupBytes(root: root);
      if (!mounted) return;
      if (bytes <= 0) {
        notifications.notify(
          title: 'Steam cleanup',
          body: 'No Steam cache or update files to remove.',
          icon: 'storage',
        );
        return;
      }
      final size = formatSizeBytes(bytes);
      final confirmed = await showDialog<bool>(
        context: context,
        builder: (context) => AlertDialog(
          elevation: 0,
          shadowColor: Colors.transparent,
          surfaceTintColor: Colors.transparent,
          backgroundColor: C.surfaceContainerHigh,
          title: const CssText('Clean Steam files?'),
          content: CssText(
            'Remove about $size of Steam caches, logs, shader cache, and unfinished download files? Close Steam first. Steam will rebuild what it needs.',
          ),
          actions: [
            TextButton(
              onPressed: () => Navigator.pop(context, false),
              child: const CssText('Cancel'),
            ),
            FilledButton(
              onPressed: () => Navigator.pop(context, true),
              child: const CssText('Clean'),
            ),
          ],
        ),
      );
      if (confirmed != true || !mounted) return;
      final report = await cleanSteamFiles(root: root);
      if (!mounted) return;
      notifications.notify(
        title: 'Steam files cleaned',
        body: 'Freed ${formatSizeBytes(report.freedBytes)}.',
        icon: 'storage',
      );
    } catch (error) {
      if (!mounted) return;
      notifications.notify(
        title: 'Steam cleanup failed',
        body: errorText(error),
        icon: 'error',
      );
    } finally {
      if (mounted) setState(() => _cleaning = false);
    }
  }

  Future<void> _openAppsFolder() async {
    try {
      await openTintcadeAppsFolder();
    } catch (error) {
      notifications.notify(
        title: 'Tintcade games folder',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  Future<void> _chooseScreen() async {
    final chosen = await chooseCouchScreen(
      context,
      screen: widget.config.tvScreen,
      resolution: widget.config.tvResolution,
    );
    if (!mounted) return;
    if (chosen.choice == ScreenChoice.nothing) {
      notifications.notify(
        title: 'Couch mode screen',
        body: 'There is one screen, and Tintcade cannot change its '
            'resolution here.',
        icon: 'info',
      );
      return;
    }
    widget.onChange(widget.config.copyWith(
      tvScreen: chosen.screen,
      tvResolution: chosen.resolution,
      tvAsked: true,
    ));
  }

  @override
  Widget build(BuildContext context) {
    final config = widget.config;
    final void Function(Config) change = widget.onChange;

    final rows = <Widget>[];
    Widget gap() => const SizedBox(height: 8);
    Widget heading(String text) => Padding(
          padding: const EdgeInsets.fromLTRB(20, 20, 20, 10),
          child: CssText(
            text,
            style: gs(14, weight: 600, color: C.onSurfaceVariant),
          ),
        );

    if (_tab == 'appearance') {
      if (languagesReady) {
        rows.add(Choice(
          label: 'Language',
          options: appLanguages.values.toList(),
          value: appLanguages[config.language] ?? 'System',
          onChange: (name) => change(config.copyWith(
            language: appLanguages.entries
                .firstWhere((entry) => entry.value == name)
                .key,
          )),
        ));
        rows.add(gap());
      }
      rows.add(AppearanceStep(
        value: config.appearance,
        onChange: (appearance) =>
            change(config.copyWith(appearance: appearance)),
        preview: false,
      ));
      rows.add(gap());
      rows.add(Choice(
        label: 'Game background',
        options: gameBackgroundModes,
        value: config.appearance.gameBackgroundMode,
        onChange: (mode) {
          change(config.copyWith(
            appearance:
                config.appearance.copyWith(gameBackgroundMode: mode),
          ));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Logo on the right',
        title: 'Logo on the right',
        detail:
            'Move the game logo to the right side of the details header and fill its height.',
        checked: config.appearance.logoOnRight,
        onChanged: (value) {
          change(config.copyWith(
            appearance: config.appearance.copyWith(logoOnRight: value),
          ));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Use Steam art for Epic games',
        title: 'Use Steam art for Epic games',
        detail: 'Use Steam covers, backgrounds, and game details when the game is on Steam.',
        checked: config.library.steamArtForEpic,
        onChanged: (value) {
          change(config.copyWith(
            library: config.library.copyWith(steamArtForEpic: value),
          ));
        },
      ));
      if (Platform.isLinux) {
        rows.add(gap());
        rows.add(const _GraphicsCardRow());
      }
      rows.add(gap());
      rows.add(SettingRow(
        child: Row(children: [
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisSize: MainAxisSize.min,
              children: [
                CssText('Custom CSS',
                    style: gs(16, weight: 500, lineHeight: 22 / 16)),
                CssText(
                  'Change how Tintcade and its overlay look, and take out what '
                  'you do not use.',
                  style:
                      gs(14, lineHeight: 20 / 14, color: C.onSurfaceVariant),
                ),
              ],
            ),
          ),
          CssButton(
            label: 'Edit',
            kind: CssButtonKind.tonal,
            onTap: () => showDialog<void>(
              context: context,
              barrierColor: Colors.transparent,
              builder: (_) => const StyleEditor(),
            ),
          ),
        ]),
      ));
    } else if (_tab == 'downloads') {
      if (config.stores.contains('Steam')) {
        rows.add(const SteamLimitRow());
        rows.add(gap());
        rows.add(const SteamDownloadOptions());
        rows.add(gap());
      }
      if (config.stores.contains('Epic')) {
        rows.add(SpeedChoice(
          label: 'Epic speed limit',
          limit: config.epicLimit,
          onChange: (limit) => change(config.copyWith(epicLimit: limit)),
        ));
        rows.add(Padding(
          padding: const EdgeInsets.fromLTRB(20, 6, 20, 0),
          child: CssText(
            'A download that already runs without a limit keeps its speed '
            'until it is paused.',
            style: gs(13, color: C.onSurfaceVariant),
          ),
        ));
        rows.add(gap());
      }
      final hours = config.downloadHours;
      void setHours(DownloadHours next) {
        change(config.copyWith(downloadHours: next));
        if (config.stores.contains('Steam')) {
          unawaited(tellSteamHours(next));
        }
      }

      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Only download at certain hours',
        title: 'Only download at certain hours',
        detail: 'The queue waits until then, and you can still start a '
            'download yourself. Steam uses the same hours for its updates.',
        checked: hours.on,
        onChanged: (value) => setHours(hours.copyWith(on: value)),
      ));
      if (hours.on) {
        for (final (label, value, set) in [
          ('From', hours.from, (int hour) => hours.copyWith(from: hour)),
          ('Until', hours.to, (int hour) => hours.copyWith(to: hour)),
        ]) {
          rows.add(gap());
          rows.add(Choice(
            label: label,
            options: [for (var hour = 0; hour < 24; hour++) hourLabel(hour)],
            value: hourLabel(value),
            onChange: (text) => setHours(set(int.parse(text.split(':').first))),
          ));
        }
      }
    } else if (_tab == 'library') {
      if (Platform.isLinux) {
        rows.add(ToggleRow(
          settingsStyle: true,
          label: 'ProtonDB ratings',
          title: 'ProtonDB ratings',
          detail:
              'Show how well Steam games run on Linux. Looks up the games you see on protondb.com.',
          checked: config.library.protonDb,
          onChanged: (value) {
            change(config.copyWith(
              library: config.library.copyWith(protonDb: value),
            ));
          },
        ));
        rows.add(gap());
      }
      if (config.stores.contains('Steam')) {
        rows.add(ToggleRow(
          settingsStyle: true,
          label: 'Game news',
          title: 'Game news',
          detail: 'Show Steam news of the games you played last.',
          checked: config.library.news,
          onChanged: (value) {
            change(config.copyWith(
              library: config.library.copyWith(news: value),
            ));
          },
        ));
        rows.add(gap());
      }
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Ignore Tintcade system',
        title: 'Ignore Tintcade system',
        detail:
            'Hide the Tintcade library and show games installed by Steam and Epic.',
        checked: config.library.ignoreTintcadeSystem,
        onChanged: (value) {
          change(config.copyWith(
            library: config.library.copyWith(ignoreTintcadeSystem: value),
          ));
        },
      ));
      rows.add(gap());
      rows.add(SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: Row(
          children: [
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  CssText('Installed Steam games',
                      style: gs(16, weight: 500, lineHeight: 22 / 16)),
                  const SizedBox(height: 2),
                  CssText(
                    'Import games installed in Steam. Tintcade uses their Steam folder and launches them with your selected Steam client.',
                    style: gs(14,
                        lineHeight: 20 / 14, color: C.onSurfaceVariant),
                  ),
                ],
              ),
            ),
            const SizedBox(width: 16),
            CssButton(
              label: _importing ? 'Importing…' : 'Import installed Steam games',
              kind: CssButtonKind.tonal,
              enabled: !_importing,
              onTap: _importSteamGames,
            ),
          ],
        ),
      ));
      rows.add(gap());
      rows.add(SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: Row(
          children: [
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  CssText('Tintcade games folder',
                      style: gs(16, weight: 500, lineHeight: 22 / 16)),
                  const SizedBox(height: 2),
                  CssText(
                    'Epic Games downloads use this folder. Steam games use your Steam library.',
                    style: gs(14,
                        lineHeight: 20 / 14, color: C.onSurfaceVariant),
                  ),
                  const SizedBox(height: 4),
                  CssText.raw(
                    tintcadeAppsDir().path,
                    style: gs(13, color: C.onSurfaceVariant),
                  ),
                ],
              ),
            ),
            const SizedBox(width: 16),
            CssButton(
              label: 'Open folder',
              kind: CssButtonKind.tonal,
              onTap: _openAppsFolder,
            ),
          ],
        ),
      ));
      rows.add(gap());
      final existingSteam = steamIsTheSystem ? null : findExistingSteamRoot();
      if (existingSteam != null) {
        final usingExisting =
            config.startup.steamSource == steamSourceExisting;
        rows.add(SettingRow(
          padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
          child: Row(
            children: [
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    CssText('Steam client',
                        style: gs(16, weight: 500, lineHeight: 22 / 16)),
                    const SizedBox(height: 2),
                    CssText(
                      usingExisting
                          ? 'Using your installed Steam at $existingSteam.'
                          : 'Using Tintcade Steam in ${steamClient.home.path}.',
                      style: gs(14,
                          lineHeight: 20 / 14, color: C.onSurfaceVariant),
                    ),
                  ],
                ),
              ),
              const SizedBox(width: 16),
              CssButton(
                label: usingExisting
                    ? 'Use Tintcade Steam'
                    : 'Use installed Steam',
                kind: CssButtonKind.tonal,
                onTap: () {
                  change(config.copyWith(
                    startup: config.startup.copyWith(
                      steamSource: usingExisting
                          ? steamSourceIntegrated
                          : steamSourceExisting,
                      steamPromptDone: true,
                    ),
                  ));
                },
              ),
            ],
          ),
        ));
        rows.add(gap());
      }
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Start Steam with Tintcade',
        title: 'Start Steam with Tintcade',
        detail:
            'Opens Steam in the background, without a window, so friends, chat, and your games are ready.',
        checked: config.startup.steamAutoStart,
        onChanged: (value) {
          change(config.copyWith(
            startup: config.startup.copyWith(steamAutoStart: value),
          ));
        },
      ));
      rows.add(gap());
      if (!steamIsTheSystem) {
        rows.add(ToggleRow(
          settingsStyle: true,
          label: 'Turn off Steam Web Helper',
          title: 'Turn off Steam Web Helper',
          detail:
              'Never let steamwebhelper run while Tintcade is open. Aurelia then starts, installs, and removes your Steam games. Only logging in, and starting games with VAC, still need it for a moment. Steam windows and purchase prompts will not open. Steam restarts when you change this.',
          checked: config.startup.steamWebHelperOff,
          onChanged: (value) {
            change(config.copyWith(
              startup: config.startup.copyWith(steamWebHelperOff: value),
            ));
          },
        ));
        rows.add(gap());
      }
      rows.add(const SteamOfflineRow());
      rows.add(gap());
      rows.add(SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: Row(
          children: [
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                mainAxisSize: MainAxisSize.min,
                children: [
                  CssText('Steam cleanup',
                      style: gs(16, weight: 500, lineHeight: 22 / 16)),
                  const SizedBox(height: 2),
                  CssText(
                    'Remove Steam caches, logs, shader cache, and unfinished download files that Steam can rebuild. Close Steam first.',
                    style: gs(14,
                        lineHeight: 20 / 14, color: C.onSurfaceVariant),
                  ),
                ],
              ),
            ),
            const SizedBox(width: 16),
            CssButton(
              label: _cleaning ? 'Cleaning…' : 'Clean Steam files',
              kind: CssButtonKind.tonal,
              enabled: !_cleaning,
              onTap: _cleanSteamFiles,
            ),
          ],
        ),
      ));
      rows.add(gap());
      rows.add(const _SteamLaunchSettingsPanel());
      rows.add(gap());
      rows.add(_TextRow(
        title: 'SteamGridDB artwork',
        detail:
            'Paste your SteamGridDB API key to pick covers and backgrounds from SteamGridDB. Get a key at steamgriddb.com/profile/preferences.',
        hint: 'SteamGridDB API key',
        value: config.library.steamGridDbKey,
        onSave: (key) {
          change(config.copyWith(
            library: config.library.copyWith(steamGridDbKey: key),
          ));
        },
      ));
    } else if (_tab == 'sound') {
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Background music',
        title: 'Background music',
        detail: 'Play music while you browse.',
        checked: config.home.backgroundMusic,
        onChanged: (value) {
          change(config.copyWith(
            home: config.home.copyWith(backgroundMusic: value),
          ));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'UI sounds',
        title: 'UI sounds',
        detail: 'Play quiet sounds as you move around in couch mode.',
        checked: config.soundUiSounds,
        onChanged: (value) {
          change(config.copyWith(soundUiSounds: value));
        },
      ));
    } else if (_tab == 'notifications') {
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Notifications',
        title: 'Notifications',
        detail: 'Show alerts for game launches, imports, and account changes.',
        checked: config.soundNotifications,
        onChanged: (value) {
          change(config.copyWith(soundNotifications: value));
        },
      ));
      if (config.stores.contains('Steam')) {
        rows.add(gap());
        rows.add(ToggleRow(
          settingsStyle: true,
          label: 'Friends online',
          title: 'Friends online',
          detail: 'Tell when Steam friends come online or start a game while '
              'you use Tintcade.',
          checked: config.friendNotices,
          onChanged: (value) {
            change(config.copyWith(friendNotices: value));
          },
        ));
        rows.add(gap());
        rows.add(ToggleRow(
          settingsStyle: true,
          label: 'Wishlist offers',
          title: 'Wishlist offers',
          detail: 'Tell when a game on your Steam wishlist gets cheaper.',
          checked: config.wishNotices,
          onChanged: (value) {
            change(config.copyWith(wishNotices: value));
          },
        ));
      }
      rows.add(heading('What Tintcade shows'));
      for (final MapEntry(key: kind, value: (name, example))
          in noticeKinds.entries) {
        rows.add(ToggleRow(
          settingsStyle: true,
          label: name,
          title: name,
          detail: example,
          checked: !config.mutedNotices.contains(kind),
          onChanged: (on) => change(config.copyWith(mutedNotices: [
            for (final other in noticeKinds.keys)
              if (other == kind ? !on : config.mutedNotices.contains(other))
                other,
          ])),
        ));
        rows.add(gap());
      }
      if (config.stores.contains('Steam')) {
        rows.add(heading('What Steam tells you about'));
        rows.add(const SteamNoticeRows());
      }
    } else if (_tab == 'controllers') {
      rows.add(ControllerRows(steam: config.stores.contains('Steam')));
    } else if (_tab == 'recording') {
      rows.add(const RecordingSettings());
    } else if (_tab == 'accessibility') {
      final appearance = config.appearance;
      void set(AppearanceConfig next) =>
          change(config.copyWith(appearance: next));
      for (final (label, sizes, value, next) in [
        (
          'Size of the window and everything in it',
          uiScales,
          appearance.scale,
          (int size) => appearance.copyWith(scale: size),
        ),
        (
          'Size of couch mode',
          uiScales,
          appearance.bigScale,
          (int size) => appearance.copyWith(bigScale: size),
        ),
        (
          'Size of text',
          textSizes,
          appearance.textSize,
          (int size) => appearance.copyWith(textSize: size),
        ),
      ]) {
        rows.add(Choice(
          label: label,
          options: [for (final size in sizes) '$size%'],
          value: '$value%',
          onChange: (text) =>
              set(next(int.parse(text.substring(0, text.length - 1)))),
        ));
        rows.add(gap());
      }
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'High contrast',
        title: 'High contrast',
        detail: 'Black or white behind everything, clearer text, and lines '
            'that are easy to see.',
        checked: appearance.highContrast,
        onChanged: (on) => set(appearance.copyWith(highContrast: on)),
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Reduce motion',
        title: 'Reduce motion',
        detail: 'Pages and pictures change at once. It is also so when your '
            'system asks for it.',
        checked: appearance.reduceMotion,
        onChanged: (on) => set(appearance.copyWith(reduceMotion: on)),
      ));
    } else if (_tab == 'assistant') {
      final assistant = config.assistant;
      final service = assistantServices
          .where((item) => item.id == assistant.service)
          .firstOrNull;
      void save(AssistantConfig value) =>
          change(config.copyWith(assistant: value));
      rows.add(Choice(
        label: 'AI in the game overlay',
        options: ['Off', for (final item in assistantServices) item.name],
        value: service?.name ?? 'Off',
        onChange: (name) => save(AssistantConfig(
          service: assistantServices
                  .where((item) => item.name == name)
                  .firstOrNull
                  ?.id ??
              'off',
        )),
      ));
      rows.add(gap());
      rows.add(SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: LinkText(
          switch (service?.id) {
            'gemini' =>
              'F10 takes a picture of the game and asks Gemini about it. Your questions and pictures go to Google, which uses them to improve its products when the key is a free one.',
            'ollama' =>
              'F10 takes a picture of the game and asks a model on this computer about it. Nothing leaves it. Install Ollama from ollama.com and get the model first. It needs a lot of memory while it answers.',
            'other' =>
              'F10 takes a picture of the game and asks the service below about it. It has to understand the chat completions format and, for pictures, have a model that sees.',
            _ =>
              'Ask about the game you are playing without leaving it. Off until you choose who answers.',
          },
          style: gs(14, lineHeight: 20 / 14, color: C.onSurfaceVariant),
        ),
      ));
      if (service != null) {
        if (service.id == 'other') {
          rows.add(gap());
          rows.add(_TextRow(
            title: 'Address',
            detail: 'Starts with https, or with http inside your own network.',
            hint: 'https://example.com/v1',
            value: assistant.address,
            onSave: (value) => save(assistant.copyWith(address: value)),
          ));
        }
        if (service.id != 'ollama') {
          rows.add(gap());
          rows.add(_TextRow(
            key: ValueKey('${service.id} key'),
            title: 'Key',
            detail: service.id == 'gemini'
                ? 'Get a free one at aistudio.google.com/apikey.'
                : 'Leave it empty when the service needs none.',
            hint: '${service.name} API key',
            value: assistant.key,
            secret: true,
            onSave: (value) => save(assistant.copyWith(key: value)),
          ));
        }
        rows.add(gap());
        rows.add(_TextRow(
          key: ValueKey('${service.id} model'),
          title: 'Model',
          detail: service.model.isEmpty
              ? 'The name the service has for it.'
              : 'Leave it empty for ${service.model}.',
          hint: service.model.isEmpty ? 'Model' : service.model,
          value: assistant.model,
          onSave: (value) => save(assistant.copyWith(model: value)),
        ));
      }
    } else {
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Start with computer',
        title: 'Start with computer',
        detail: 'Open Tintcade when you sign in.',
        checked: config.startup.openAtLogin,
        onChanged: (value) {
          change(config.copyWith(
            startup: config.startup.copyWith(openAtLogin: value),
          ));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Keep in system tray',
        title: 'Keep in system tray',
        detail: 'Closing the window leaves a small icon that opens Tintcade '
            'again. Games and downloads go on. Its menu starts, records or '
            'kills games and opens, restarts or closes Steam.',
        checked: config.startup.minimizeToTray,
        onChanged: (value) {
          change(config.copyWith(
            startup: config.startup.copyWith(minimizeToTray: value),
          ));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Start in couch mode',
        title: 'Start in couch mode',
        detail: 'Open straight into couch mode.',
        checked: config.startInCouchMode,
        onChanged: (value) {
          change(config.copyWith(startInCouchMode: value));
        },
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Big Art Mode',
        title: 'Big Art Mode',
        detail: 'The home page of couch mode shows the art of the chosen '
            'game in full.',
        checked: config.bigArt,
        onChanged: (value) => change(config.copyWith(bigArt: value)),
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'SteamOS controls',
        title: 'SteamOS controls',
        detail: 'The buttons of couch mode do what they do on SteamOS, like '
            'Menu for the options of a game.',
        checked: config.steamControls,
        onChanged: (value) => change(config.copyWith(steamControls: value)),
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Vibration',
        title: 'Vibration',
        detail: 'The controller vibrates a little as you move around in couch '
            'mode.',
        checked: config.vibration,
        onChanged: (value) => change(config.copyWith(vibration: value)),
      ));
      rows.add(gap());
      rows.add(ToggleRow(
        settingsStyle: true,
        label: 'Save battery in couch mode',
        title: 'Save battery in couch mode',
        detail: 'On battery downloads wait while a game runs.',
        checked: config.saveBattery,
        onChanged: (value) => change(config.copyWith(saveBattery: value)),
      ));
      if (steamIsTheSystem) {
        rows.add(gap());
        rows.add(const GameModeRows());
      }
      rows.add(gap());
      rows.add(SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: Row(
          children: [
            Expanded(
              child: SettingText(
                title: 'Couch mode screen',
                detail: config.tvScreen.isEmpty
                    ? 'The screen and resolution of couch mode.'
                    : '${config.tvScreen}, ${config.tvResolution.isEmpty ? 'same resolution as the desktop' : config.tvResolution.replaceAll('x', ' × ')}',
              ),
            ),
            const SizedBox(width: 16),
            CssButton(
              label: 'Choose',
              kind: CssButtonKind.tonal,
              onTap: () => unawaited(_chooseScreen()),
            ),
          ],
        ),
      ));
      rows.add(gap());
      String wait(int minutes) =>
          minutes == 0 ? 'Never' : 'After $minutes minutes';
      rows.add(Choice(
        label: 'Couch mode screensaver',
        options: [
          for (final minutes in {0, 5, 10, 20, 30, config.screensaver})
            wait(minutes),
        ],
        value: wait(config.screensaver),
        onChange: (label) => change(config.copyWith(
          screensaver: [0, 5, 10, 20, 30, config.screensaver]
              .firstWhere((minutes) => wait(minutes) == label),
        )),
      ));
      rows.add(gap());
      rows.add(const PluginsRow());
      rows.add(gap());
      rows.add(AppUpdateRow(
        on: config.checkUpdates,
        onChanged: (value) {
          change(config.copyWith(checkUpdates: value));
          appUpdates.begin(enabled: value);
        },
      ));
      rows.add(gap());
      rows.add(const ReportRow());
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        CssText(
          'Settings',
          style: gs(32,
              weight: 500,
              lineHeight: 1.2,
              letterSpacingEm: -0.035,
              color: C.onSurface),
        ),
        const SizedBox(height: 20),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          children: [
            for (final tab in _settingsTabs)
              ChipButton(
                label: tab.$2,
                selected: _tab == tab.$1,
                focusNode: _tabNodes[tab.$1],
                onTap: () => _go(tab.$1),
              ),
          ],
        ),
        const SizedBox(height: 20),
        AnimatedBuilder(
          animation: Listenable.merge([_tabIn, _leave]),
          builder: (context, child) {
            final opacity = _leaving
                ? 1 - M.easeIn.transform(_leave.value)
                : M.easeOut.transform(_tabIn.value);
            return Opacity(
              opacity: opacity.clamp(0.0, 1.0),
              child: IgnorePointer(ignoring: _leaving, child: child),
            );
          },
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: rows,
          ),
        ),
      ],
    );
  }
}

class _SteamLaunchSettingsPanel extends StatefulWidget {
  const _SteamLaunchSettingsPanel();

  @override
  State<_SteamLaunchSettingsPanel> createState() =>
      _SteamLaunchSettingsPanelState();
}

class _SteamLaunchSettingsPanelState
    extends State<_SteamLaunchSettingsPanel> {
  bool _loading = true;
  List<InstalledSteamGame> _games = const [];
  int? _selected;

  @override
  void initState() {
    super.initState();
    _load();
  }

  Future<void> _load() async {
    try {
      final games = await installedSteamGames(refresh: true);
      if (!mounted) return;
      setState(() {
        _games = games;
        _selected = games.isEmpty ? null : games.first.appid;
        _loading = false;
      });
    } catch (error) {
      if (!mounted) return;
      setState(() => _loading = false);
      notifications.notify(
        title: 'Steam launch settings',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    if (_loading) {
      return SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: CssText(
          'Loading Steam games…',
          style: gs(15, color: C.onSurfaceVariant),
        ),
      );
    }
    if (_games.isEmpty) {
      return SettingRow(
        padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          mainAxisSize: MainAxisSize.min,
          children: [
            CssText(
              'Steam launch settings',
              style: gs(16, weight: 500, lineHeight: 22 / 16),
            ),
            const SizedBox(height: 2),
            CssText(
              'No installed Steam games found.',
              style: gs(14, lineHeight: 20 / 14, color: C.onSurfaceVariant),
            ),
          ],
        ),
      );
    }
    final selected = _games.firstWhere(
      (game) => game.appid == _selected,
      orElse: () => _games.first,
    );
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SettingRow(
          padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            mainAxisSize: MainAxisSize.min,
            children: [
              CssText(
                'Steam launch settings',
                style: gs(16, weight: 500, lineHeight: 22 / 16),
              ),
              const SizedBox(height: 2),
              CssText(
                'Change Proton and launch options for an installed Steam game.',
                style: gs(14, lineHeight: 20 / 14, color: C.onSurfaceVariant),
              ),
            ],
          ),
        ),
        const SizedBox(height: 8),
        Choice(
          label: 'Steam game',
          options: [for (final game in _games) game.name],
          value: selected.name,
          onChange: (name) {
            for (final game in _games) {
              if (game.name == name) {
                setState(() => _selected = game.appid);
                break;
              }
            }
          },
        ),
        const SizedBox(height: 8),
        SteamLaunchSettings(
          key: ValueKey(selected.appid),
          appid: selected.appid,
        ),
      ],
    );
  }
}

class _GraphicsCardRow extends StatefulWidget {
  const _GraphicsCardRow();

  @override
  State<_GraphicsCardRow> createState() => _GraphicsCardRowState();
}

class _GraphicsCardRowState extends State<_GraphicsCardRow> {
  late bool _on = graphicsCardFile().existsSync();

  Future<void> _set(bool on) async {
    final file = graphicsCardFile();
    try {
      if (on) {
        await file.create(recursive: true);
      } else if (await file.exists()) {
        await file.delete();
      }
    } on FileSystemException catch (error) {
      notifications.notify(
        title: 'Could not change how Tintcade draws',
        body: errorText(error),
        icon: 'error',
      );
      return;
    }
    if (mounted) setState(() => _on = on);
  }

  @override
  Widget build(BuildContext context) => ToggleRow(
        settingsStyle: true,
        label: 'Draw with the graphics card',
        title: 'Draw with the graphics card',
        detail: 'Smoother on fast screens, but Tintcade takes about twice the '
            'memory. Changes when you start it again.',
        checked: _on,
        onChanged: _set,
      );
}

class _TextRow extends StatefulWidget {
  const _TextRow({
    super.key,
    required this.title,
    required this.detail,
    required this.hint,
    required this.value,
    required this.onSave,
    this.secret = false,
  });

  final String title;
  final String detail;
  final String hint;
  final String value;
  final bool secret;
  final ValueChanged<String> onSave;

  @override
  State<_TextRow> createState() => _TextRowState();
}

class _TextRowState extends State<_TextRow> {
  late final TextEditingController _controller =
      TextEditingController(text: widget.value);

  @override
  void didUpdateWidget(covariant _TextRow oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.value != widget.value &&
        _controller.text.trim() != widget.value) {
      _controller.text = widget.value;
    }
  }

  @override
  void dispose() {
    _controller.dispose();
    super.dispose();
  }

  void _save() {
    final key = _controller.text.trim();
    if (key == widget.value) return;
    widget.onSave(key);
  }

  @override
  Widget build(BuildContext context) {
    final dirty = _controller.text.trim() != widget.value;
    return SettingRow(
      padding: const EdgeInsets.fromLTRB(20, 12, 12, 12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        mainAxisSize: MainAxisSize.min,
        children: [
          CssText(widget.title,
              style: gs(16, weight: 500, lineHeight: 22 / 16)),
          const SizedBox(height: 2),
          LinkText(
            widget.detail,
            style: gs(14, lineHeight: 20 / 14, color: C.onSurfaceVariant),
          ),
          const SizedBox(height: 10),
          Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _controller,
                  obscureText: widget.secret,
                  style: gs(15, color: C.onSurface),
                  cursorColor: C.primary,
                  decoration: InputDecoration(
                    hintText: tr(widget.hint),
                    hintStyle: gs(15, color: C.onSurfaceVariant),
                    filled: true,
                    fillColor: C.surfaceContainerLow,
                    isDense: true,
                    contentPadding: const EdgeInsets.symmetric(
                        horizontal: 12, vertical: 10),
                    enabledBorder: OutlineInputBorder(
                      borderRadius: BorderRadius.circular(S.s),
                      borderSide: BorderSide(color: C.outline, width: 1),
                    ),
                    focusedBorder: OutlineInputBorder(
                      borderRadius: BorderRadius.circular(S.s),
                      borderSide: BorderSide(color: C.primary, width: 2),
                    ),
                  ),
                  onChanged: (_) => setState(() {}),
                  onSubmitted: (_) => _save(),
                ),
              ),
              const SizedBox(width: 12),
              CssButton(
                label: 'Save',
                kind: CssButtonKind.tonal,
                enabled: dirty,
                onTap: _save,
              ),
            ],
          ),
        ],
      ),
    );
  }
}
