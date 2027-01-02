part of '../steam.dart';

const steamSourceIntegrated = 'integrated';
const steamSourceExisting = 'existing';

const steamSilentFlags = [
  '-silent',
  '-nofriendsui',
  '-nochatui',
  '-no-dwrite',
  '-nobigpicture',
  '-nocrashmonitor',
  '-noshaders',
  '-no-shared-textures',
  '-disablehighdpi',
  '-single_core',
  '-disable-winh264',
  '-cef-disable-breakpad',
  '-cef-force-occlusion',
  '-cef-disable-site-isolation',
  '-cef-disable-gpu',
  '-cef-disable-gpu-compositing',
];

Set<int> _startedThis() {
  final above = <int>{};
  var at = pid;
  try {
    while (at > 1 && above.add(at)) {
      final stat = File('/proc/$at/stat').readAsStringSync();
      at = int.parse(stat.substring(stat.lastIndexOf(')') + 2).split(' ')[1]);
    }
  } catch (_) {}
  return above;
}

const _steamIsGameMode =
    'Steam runs Game Mode, so Tintcade does not close it. Restart the device, '
    'then try again.';

bool _steamGameProcessRunning({int? appid}) {
  if (!Platform.isLinux) return false;
  final pattern = RegExp(r'(?:SteamLaunch\s+AppId=|aurelia\S* play )(\d+)');
  final above = _startedThis();
  try {
    for (final entity in Directory('/proc').listSync()) {
      final pid = int.tryParse(entity.path.split('/').last);
      if (pid == null || above.contains(pid)) continue;
      try {
        final raw = File('${entity.path}/cmdline').readAsStringSync();
        final text = raw.replaceAll('\u0000', ' ');
        final match = pattern.firstMatch(text);
        if (match == null) continue;
        if (appid == null || int.tryParse(match.group(1) ?? '') == appid) {
          return true;
        }
      } catch (_) {}
    }
  } catch (_) {}
  return false;
}

RegExp _steamGamePattern(int appid) =>
    RegExp('(?:SteamLaunch\\s+AppId=|aurelia\\S* play )$appid(?![0-9])');

bool _isSteamGame(int pid, int appid) {
  try {
    return _steamGamePattern(appid).hasMatch(
      File('/proc/$pid/cmdline').readAsStringSync().replaceAll('\u0000', ' '),
    );
  } catch (_) {
    return false;
  }
}

List<int> _steamGamePids(int appid) {
  if (!Platform.isLinux) return const [];
  final pattern = _steamGamePattern(appid);
  final pids = <int>[];
  try {
    for (final entity in Directory('/proc').listSync()) {
      final pid = int.tryParse(entity.path.split('/').last);
      if (pid == null) continue;
      try {
        final raw = File('${entity.path}/cmdline').readAsStringSync();
        final text = raw.replaceAll('\u0000', ' ');
        if (pattern.hasMatch(text)) pids.add(pid);
      } catch (_) {}
    }
  } catch (_) {}
  return pids;
}

bool _signalSteamGame(int appid, bool force) {
  final roots = _steamGamePids(appid);
  if (roots.isEmpty) return true;
  return signalProcessTree(roots, force: force);
}

class SteamLaunchLog {
  SteamLaunchLog(this.file) {
    try {
      _offset = file.lengthSync();
    } on FileSystemException {
    }
  }

  final File file;
  int _offset = 0;

  Future<void> check(int appid) async {
    try {
      final end = await file.length();
      if (end < _offset) _offset = 0;
      if (end == _offset) return;
      final data = await file.openRead(_offset, end).expand((bytes) => bytes).toList();
      final last = data.lastIndexOf(10);
      if (last < 0) return;
      _offset += last + 1;
      final text = utf8.decode(data.sublist(0, last + 1), allowMalformed: true);
      for (final line in const LineSplitter().convert(text)) {
        if (!line.contains('GameAction [AppID $appid,')) continue;
        final code = RegExp(r'LaunchApp failed with (\w+)').firstMatch(line)?[1];
        if (code != null) {
          throw PlatformExceptionText(
            'Steam could not start the game ($code). Check the game in Steam.',
          );
        }
      }
    } on FileSystemException {
    }
  }
}

class SteamRestartRequired extends PlatformExceptionText {
  SteamRestartRequired(
    this.closeSteam, [
    super.message = 'Restart Steam to load the newly installed game.',
  ]);

  final Future<void> Function() closeSteam;
}

Future<GameProcess> followSteamGame(
  int appid, {
  Duration startTimeout = const Duration(seconds: 90),
  SteamLaunchLog? log,
}) async {
  if (!Platform.isLinux) {
    throw PlatformExceptionText(
      'Steam game launching is not available on this platform yet.',
    );
  }
  final started = DateTime.now();
  var processes = _steamGamePids(appid);
  while (processes.isEmpty) {
    await log?.check(appid);
    if (DateTime.now().difference(started) >= startTimeout) {
      throw PlatformExceptionText('The game did not start in Steam.');
    }
    await Future<void>.delayed(const Duration(milliseconds: 500));
    processes = _steamGamePids(appid);
  }
  unawaited(GameMode.register(processes.first));
  final exited = Completer<void>();
  unawaited(() async {
    var gone = 0;
    while (gone < 2) {
      await Future<void>.delayed(const Duration(seconds: 1));
      // Everything that runs is only looked through once these are gone.
      processes = processes.where((pid) => _isSteamGame(pid, appid)).toList();
      if (processes.isEmpty) processes = _steamGamePids(appid);
      gone = processes.isNotEmpty ? 0 : gone + 1;
    }
    exited.complete();
  }());
  return GameProcess(exited.future, (force) async {
    return _signalSteamGame(appid, force);
  });
}

enum SteamRequest {
  open,
  openWithBrowser(browser: true),
  restart(restarts: true),
  restartWithBrowser(restarts: true, browser: true),
  close(closes: true),
  kill(closes: true);

  const SteamRequest({
    this.restarts = false,
    this.browser = false,
    this.closes = false,
  });

  final bool restarts;
  final bool browser;
  final bool closes;
}

const _keepBrowser = 'TINTCADE_KEEP_STEAM_BROWSER';

class SteamClientStatus {
  const SteamClientStatus({this.message, this.progress, this.error});

  final String? message;
  final double? progress;
  final String? error;
}

String? findExistingSteamRoot({List<String>? roots, String? ownRoot}) {
  final skip = _canonicalPath(
    Directory(ownRoot ?? '${tintcadeAppsDir().absolute.path}/Steam').path,
  );
  for (final root in roots ?? steamInstallRoots()) {
    final canonical = _canonicalPath(root);
    if (canonical == skip) continue;
    if (!Directory(canonical).existsSync()) continue;
    if (File('$canonical/steam.sh').existsSync()) return canonical;
  }
  return null;
}

class SteamClient extends ValueNotifier<SteamClientStatus> {
  SteamClient({
    Directory? home,
    String? Function()? existingRoot,
    Future<void> Function(
      Directory home,
      HttpClient client,
      void Function(double) onProgress,
      bool Function() cancelled,
    )? installer,
    bool Function()? processRunning,
    bool Function()? gameRunning,
    Iterable<int> Function()? processes,
    Directory? stateDir,
    Future<bool> Function()? browserOff,
  })  : home = home ??
            Directory('${tintcadeAppsDir().absolute.path}/Steam'),
        _existingRoot = existingRoot ?? (() => findExistingSteamRoot()),
        _installer = installer ??
            ((home, client, progress, cancelled) => installOwnSteam(
                  home,
                  client,
                  progress,
                  cancelled: cancelled,
                )),
        _processRunning = processRunning ?? _steamProcessRunning,
        _processes = processes ?? _steamPids,
        _gameRunning = gameRunning ?? _steamGameProcessRunning,
        stateDir = stateDir ?? configDir(),
        _browserOff = browserOff ?? (() async => false),
        super(const SteamClientStatus());

  final Directory home;
  final Directory stateDir;
  final String? Function() _existingRoot;
  final Future<void> Function(
    Directory home,
    HttpClient client,
    void Function(double) onProgress,
    bool Function() cancelled,
  ) _installer;
  final bool Function() _processRunning;
  final bool Function() _gameRunning;
  final Iterable<int> Function() _processes;
  final Future<bool> Function() _browserOff;

  bool _enabled = false;
  String _source = 'integrated';
  int _load = 0;
  HttpClient? _download;
  Future<void>? _installing;
  Future<void> _pending = Future.value();
  File get _toastBackupFile =>
      File('${stateDir.path}/steam-session-toasts.json');
  File get _webBackupFile =>
      File('${stateDir.path}/steam-session-web.json');

  /// Puts back settings that earlier versions changed for a single session.
  /// Steam writes its own copy when it exits, so it must not be running.
  Future<void> _restoreSessionSettings() async {
    if (_processRunning()) return;
    try {
      await restoreSteamToastsTemporarily(_toastBackupFile);
    } catch (_) {}
    try {
      await restoreSteamWebHelperSettingsTemporarily(_webBackupFile);
    } catch (_) {}
  }

  Future<void> configure({required bool enabled, required String source}) {
    enabled = enabled && Platform.isLinux;
    if (_enabled == enabled && _source == source) return _pending;
    _enabled = enabled;
    _source = source;
    _load += 1;
    if (!enabled) {
      _download?.close(force: true);
      _download = null;
      _installing = null;
    }
    _pending = _pending.then((_) async {
      await _restoreSessionSettings();
      try {
        await _sync();
      } catch (error) {
        if (_enabled) value = SteamClientStatus(error: errorText(error));
      }
    });
    return _pending;
  }

  Future<void> retry() => _queue();

  Future<void> _queue() {
    _pending = _pending.then((_) async {
      try {
        await _sync();
      } catch (error) {
        if (_enabled) value = SteamClientStatus(error: errorText(error));
      }
    });
    return _pending;
  }

  Future<void> _sync() async {
    value = const SteamClientStatus();
    if (!_enabled) return;
    final load = _load;
    if (_source == 'existing') {
      if (_existingRoot() == null) {
        throw PlatformExceptionText('Installed Steam was not found.');
      }
      return;
    }
    await ensureInstalled();
    if (_enabled && load == _load) value = const SteamClientStatus();
  }

  Future<void> ensureInstalled() async {
    if (await File('${home.path}/steam.sh').exists()) return;
    final running = _installing;
    if (running != null) return running;
    final future = _install();
    _installing = future;
    try {
      await future;
    } finally {
      if (identical(_installing, future)) _installing = null;
    }
  }

  Future<void> _install() async {
    final load = _load;
    final client = _download = HttpClient();
    try {
      const label = 'Downloading Tintcade Steam…';
      if (_enabled) {
        value = const SteamClientStatus(message: label, progress: 0);
      }
      await _installer(
        home,
        client,
        (fraction) {
          if (!_enabled || load != _load) return;
          if (fraction >= 0.9) {
            if (value.message != 'Setting up Tintcade Steam…') {
              value = const SteamClientStatus(
                message: 'Setting up Tintcade Steam…',
              );
            }
          } else if ((fraction * 100).floor() !=
              ((value.progress ?? -1) * 100).floor()) {
            value = SteamClientStatus(message: label, progress: fraction);
          }
        },
        () => load != _load,
      );
    } finally {
      if (identical(_download, client)) _download = null;
      client.close(force: true);
    }
  }

  Future<bool> launchGame(int appid, {String? source, String? url}) =>
      _openIn(source, url ?? steamGameUrl(appid), appid);

  /// Opens Steam's own dialog for removing a game.
  Future<bool> openUninstall(int appid, {String? source}) =>
      _openIn(source, 'steam://uninstall/$appid', appid);

  /// Starts Steam, or shows it. Logging in only works in there, so [login]
  /// also opens it without its web helper allowed, which is taken away again
  /// once someone is logged in.
  Future<void> openWindow({
    required String source,
    bool silent = false,
    bool login = false,
    bool browser = false,
  }) async {
    if (source != steamSourceExisting) await ensureInstalled();
    final root = source == steamSourceExisting ? _existingRoot() : home.path;
    if (root == null) {
      throw PlatformExceptionText('Installed Steam was not found.');
    }
    if (steamSession) {
      if (!silent) await Process.start('$root/steam.sh', ['steam://open/main']);
      return;
    }
    final unwanted = await _browserOff();
    final browserOff = unwanted && !browser;
    if (!silent && !login && browserOff) throw PlatformExceptionText(_browserOffMessage);
    if (!silent) await setSteamWebHelperRunning(true);
    if (!_processRunning()) await _turnOffSteamOverlay(root);
    if (browserOff && !_processRunning()) {
      if (silent) await minimizeSteamNotices(root);
      await removeSteamWebHelperAfterStart();
    }
    await Process.start(
      '$root/steam.sh',
      [
        if (silent) ...steamSilentFlags,
        if (!_processRunning()) ...steamUiFlags(await pickSteamUiPort()),
      ],
      environment: {_keepBrowser: unwanted && browser ? '1' : ''},
      workingDirectory: root,
      mode: ProcessStartMode.detached,
    );
  }

  /// Closes Steam and waits for it. Returns whether it was running.
  Future<bool> shutdown(String root) async {
    if (!_processRunning()) return false;
    await _closeForRefresh(File('$root/steam.sh'));
    return true;
  }

  Future<void> _forceKill() async {
    if (steamSession) throw PlatformExceptionText(_steamIsGameMode);
    final waiting = Stopwatch()..start();
    while (_processRunning()) {
      if (waiting.elapsed >= const Duration(seconds: 5)) {
        throw PlatformExceptionText('Steam is still open.');
      }
      signalProcessTree(_processes().toList(), force: true);
      await Future<void>.delayed(const Duration(milliseconds: 200));
    }
  }

  Future<bool> fulfil(
    SteamRequest request, {
    required String source,
    bool loggedIn = true,
    Duration timeout = const Duration(seconds: 30),
  }) async {
    if (request == SteamRequest.kill) {
      await _forceKill();
      return false;
    }
    if (request.restarts || request.closes) {
      final root =
          source == steamSourceExisting ? _existingRoot() : home.path;
      if (root == null) {
        throw PlatformExceptionText('Installed Steam was not found.');
      }
      await shutdown(root);
    }
    if (request.closes) return false;
    final window = request.browser || !loggedIn || !await _browserOff();
    await openWindow(source: source, silent: !window, browser: window);
    final waiting = Stopwatch()..start();
    while (!_processRunning()) {
      if (waiting.elapsed >= timeout) {
        throw PlatformExceptionText('Steam did not open. Try again.');
      }
      await Future<void>.delayed(const Duration(milliseconds: 300));
    }
    return window;
  }

  int _restarts = 0;
  Future<void> _restarting = Future.value();

  /// Restarts an open Steam in the background. Never closes a game: that is
  /// waited for, after [onWaiting]. Only the last of several calls counts.
  Future<void> restart({
    required String source,
    Future<void> Function()? onWaiting,
    Duration poll = const Duration(seconds: 3),
  }) {
    if (steamSession) return Future.value();
    final number = ++_restarts;
    final previous = _restarting;
    final next = () async {
      await previous;
      final root =
          source == steamSourceExisting ? _existingRoot() : home.path;
      if (root == null || number != _restarts || !_processRunning()) return;
      if (_gameRunning()) await onWaiting?.call();
      while (_gameRunning()) {
        await Future<void>.delayed(poll);
        if (number != _restarts) return;
      }
      if (await shutdown(root)) await openWindow(source: source, silent: true);
    }();
    _restarting = next.catchError((_) {});
    return next;
  }

  Future<bool> _openIn(String? source, String url, int appid) async {
    if (!Platform.isLinux) return false;
    final selected = source ?? _source;
    if (selected == 'existing') {
      final root = _existingRoot();
      if (root == null) {
        throw PlatformExceptionText('Installed Steam was not found.');
      }
      await _open(root, url, appid);
      return true;
    }
    await ensureInstalled();
    await _open(home.path, url, appid);
    return true;
  }

  bool _needsLibraryRefresh(String root, int appid) {
    final index = File('$root/steamapps/libraryfolders.vdf');
    try {
      final folders = parseSteamVdf(index.readAsStringSync())['libraryfolders'];
      if (folders is! Map) return false;
      var missing = false;
      for (final folder in folders.values.whereType<Map>()) {
        final apps = folder['apps'];
        final path = folder['path'];
        if (apps is! Map || path is! String || path.isEmpty) continue;
        if (apps.containsKey('$appid')) return false;
        final manifest = File('$path/steamapps/appmanifest_$appid.acf');
        if (!manifest.existsSync()) continue;
        final data = parseSteamManifest(manifest.readAsStringSync());
        if (data['appid'] == '$appid' && data['StateFlags'] == '4') {
          missing = true;
        }
      }
      return missing;
    } on FileSystemException {
      return false;
    }
  }

  Future<void> _closeForRefresh(File script) async {
    if (!_processRunning()) return;
    if (steamSession) throw PlatformExceptionText(_steamIsGameMode);
    if (_gameRunning()) {
      throw PlatformExceptionText('Close your running Steam game first.');
    }
    await Process.start(
      script.path,
      ['-shutdown'],
      workingDirectory: script.parent.path,
      mode: ProcessStartMode.detached,
    );
    final timer = Stopwatch()..start();
    while (_processRunning()) {
      if (timer.elapsed >= const Duration(seconds: 30)) {
        throw PlatformExceptionText('Steam is still open. Exit Steam and try again.');
      }
      await Future<void>.delayed(const Duration(milliseconds: 300));
    }
  }

  /// Hands a steam:// address to Steam, starting it in the background when
  /// needed.
  /// Steam is never closed or restarted from here: it outlives the game and
  /// Tintcade.
  /// Steam only reads this while starting, and it may stay open for other games
  /// later.
  Future<void> _turnOffSteamOverlay(String root, [Set<int> also = const {}]) async {
    try {
      final games = scanInstalledSteamGames(
        libraryRoots: steamLibraryRoots(installRoots: [root]),
      );
      await setSteamOverlayEnabled(
        {...also, for (final game in games) game.appid},
        false,
        root: root,
      );
    } catch (_) {}
  }

  Future<void> _open(String root, String url, int appid) async {
    final script = File('$root/steam.sh');
    if (!await script.exists()) {
      throw PlatformExceptionText('Steam is not ready. Try again.');
    }
    final running = _processRunning();
    if (running && url == steamGameUrl(appid) && _needsLibraryRefresh(root, appid)) {
      if (steamSession) throw PlatformExceptionText(_steamIsGameMode);
      throw SteamRestartRequired(() => _closeForRefresh(script));
    }
    if (!running) {
      await _restoreSessionSettings();
      await _turnOffSteamOverlay(root, {appid});
    }
    await Process.start(
      script.path,
      [
        if (!running) ...[
          ...steamSilentFlags,
          ...steamUiFlags(await pickSteamUiPort()),
        ],
        url,
      ],
      workingDirectory: root,
      environment: {
        'MILLENNIUM_RUNTIME_PATH_X64': '/nonexistent/tintcade-millennium',
      },
      mode: ProcessStartMode.detached,
    );
  }
}

final steamClient = SteamClient(browserOff: steamBrowserOff);
