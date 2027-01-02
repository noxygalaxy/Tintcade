part of '../steam.dart';

// With "Turn off Steam Web Helper", steamwebhelper must never run. Steam cannot
// start, install or remove a game without it, so Aurelia does that instead. The
// exception are games with VAC, whose servers only trust a start by Steam.

const _browserOffMessage =
    'This needs a Steam window. Allow Steam Web Helper in Settings first.';

/// Aurelia has no session for the account Steam uses. Tintcade never asks to
/// sign in for one: Steam does the work then.
class NoAureliaSession extends PlatformExceptionText {
  NoAureliaSession() : super(_browserOffMessage);
}

Future<bool> steamBrowserOff() async =>
    (await loadConfig()).startup.steamWebHelperOff;

/// How many game starts are using the browser right now.
int _browserUsers = 0;

/// How often each running program was found to be something else. A new one can
/// still turn into the browser, so once is not enough.
var _otherPrograms = <String, int>{};

bool _steamBrowserRunning() {
  final others = <String, int>{};
  var running = false;
  var wanted = false;
  try {
    for (final entry in Directory('/proc').listSync()) {
      final path = entry.path;
      final last = path.codeUnitAt(path.length - 1);
      if (last < 0x30 || last > 0x39) continue;
      final seen = _otherPrograms[path] ?? 0;
      if (seen < 2) {
        try {
          final name = File('$path/comm').readAsStringSync().trim();
          if (name == 'steamwebhelper') {
            running = true;
            continue;
          }
          if (name == 'steam' && _openedWithBrowser(path)) {
            wanted = true;
            continue;
          }
        } on FileSystemException {
          continue;
        }
      }
      others[path] = seen + 1;
    }
  } on FileSystemException {
    return false;
  }
  _otherPrograms = others;
  return running && !wanted;
}

bool _openedWithBrowser(String process) =>
    latin1.decode(File('$process/environ').readAsBytesSync())
        .split('\u0000')
        .contains('$_keepBrowser=1');

bool _keepingBrowserOff = false;

/// Removes the browser again when Steam was started by something else.
Future<void> keepSteamBrowserOff() async {
  if (_keepingBrowserOff || _browserUsers > 0 || !_steamBrowserRunning()) {
    return;
  }
  _keepingBrowserOff = true;
  try {
    await setSteamWebHelperRunning(false);
  } finally {
    _keepingBrowserOff = false;
  }
}

/// What the game's store entry says, or null when Steam has none.
Future<SteamAppInfo?> steamAppInfo(String root, int appid) =>
    Isolate.run(() => _readSteamApps(root)[appid]);

/// The compatibility tool picked in Steam for a game, and for all others.
({String? game, String? all}) steamCompatTools(String config, int appid) {
  String? tool(String id) => _nonEmpty(readVdfValueText(config, [
        'InstallConfigStore',
        'Software',
        'Valve',
        'Steam',
        'CompatToolMapping',
        id,
        'name',
      ]));
  return (game: tool('$appid'), all: tool('0'));
}

typedef AureliaCommand = ({
  String binary,
  Directory configDir,
  Map<String, String> environment,
});

/// Whether this Aurelia can start games as the account the running Steam uses,
/// without a sign-in of its own. Steam confirms the licence then.
Future<bool> aureliaUsesSteamAccount(String binary) async {
  try {
    final result = await runFor(
      const Duration(seconds: 10),
      binary,
      ['accounts', '--help'],
    );
    return result.exitCode == 0;
  } catch (_) {
    return false;
  }
}

/// Aurelia for the account Steam uses. What the running Steam can vouch for
/// needs no [session]; the rest only works with one saved by an older Tintcade.
Future<AureliaCommand> aureliaForSteam(
  String root, {
  bool session = true,
}) async {
  final account = await steamAccount();
  if (account == null) {
    throw PlatformExceptionText('Log in to Steam first, from Stores.');
  }
  final binary = await integratedSteam.ensureBinary();
  var dir = await _savedSession(account.id);
  if (dir == null && !session && await aureliaUsesSteamAccount(binary)) {
    dir = Directory('${configDir().path}/aurelia/steam');
    await dir.create(recursive: true);
  }
  if (dir == null) throw NoAureliaSession();
  final shims = await _steamShim(root);
  return (
    binary: binary,
    configDir: dir,
    environment: {
      'AURELIA_CONFIG_DIR': dir.path,
      'AURELIA_NO_DAEMON': '1',
      'PATH': '${shims.path}:${Platform.environment['PATH'] ?? '/usr/bin'}',
    },
  );
}

/// Aurelia closes and starts Steam with the `steam` command. This one leaves
/// starting to Tintcade, which keeps the browser out, and never closes Steam
/// under a running game.
Future<Directory> _steamShim(String root) async {
  final dir = Directory('${configDir().path}/steam-command');
  await dir.create(recursive: true);
  final file = File('${dir.path}/steam');
  final quoted = "'${root.replaceAll("'", r"'\''")}/steam.sh'";
  await file.writeAsString('''
#!/bin/sh
[ "\$1" = -shutdown ] || exit 0
pgrep -f 'SteamLaunch AppId=|aurelia play ' > /dev/null && exit 0
exec $quoted -shutdown
''');
  await Process.run('chmod', ['755', file.path]);
  return dir;
}

Future<void> startSteamSilently() async {
  if (_steamProcessRunning()) return;
  final config = await loadConfig();
  await steamClient.openWindow(
    source: config.startup.steamSource,
    silent: true,
  );
}

/// Starts an installed game connected to the running Steam, with the launch
/// options and Proton version picked there.
Future<GameProcess> _playWithAurelia(int appid, String root) async {
  final aurelia = await aureliaForSteam(root, session: false);
  await startSteamSilently();
  Future<String> text(String? path) async {
    try {
      return path == null ? '' : await File(path).readAsString();
    } on FileSystemException {
      return '';
    }
  }

  final user = steamLocalUserConfig(root);
  final options = _nonEmpty(readVdfValueText(
    await text(user == null ? null : '${user.path}/localconfig.vdf'),
    [
      'UserLocalConfigStore',
      'Software',
      'Valve',
      'Steam',
      'apps',
      '$appid',
      'LaunchOptions',
    ],
  ));
  final tools = steamCompatTools(await text('$root/config/config.vdf'), appid);
  await _runAurelia([
    'config',
    'game',
    '$appid',
    options == null ? '--no-launch-options' : '--launch-options=$options',
  ], configDir: aurelia.configDir);
  if (tools.all case final all?) {
    await _runAurelia(['proton', 'default', all], configDir: aurelia.configDir);
  }
  final process = await Process.start(
    aurelia.binary,
    [
      // Read back by [_steamGamePids].
      'play',
      '$appid',
      '--steam',
      '--no-update',
      '--json',
      if (tools.game case final tool?) ...['--proton', tool],
    ],
    environment: aurelia.environment,
  );
  unawaited(GameMode.register(process.pid));
  return aureliaGameProcess(process, appid);
}

GameProcess aureliaGameProcess(Process process, int appid) {
  var stopped = false;
  final output = Future.wait([
    lastLines(process.stdout),
    lastLines(process.stderr),
  ]);
  final exited = process.exitCode.then((code) async {
    final text = (await output).map((lines) => lines.join('\n')).toList();
    if (code == 0 || stopped) return;
    final error = aureliaErrorText(text[0]) ?? aureliaErrorText(text[1]);
    if (error != null) throw PlatformExceptionText(error);
  });
  return GameProcess(exited, (force) async {
    stopped = true;
    // Aurelia itself still has to save to the cloud when the game is gone.
    return signalProcessTree([process.pid], force: force, keepRoots: !force);
  });
}

/// Runs [change], for which Steam has to be closed, and starts it again.
Future<void> _withSteamClosed(String root, Future<void> Function() change) async {
  final wasRunning = await steamClient.shutdown(root);
  try {
    await change();
  } finally {
    if (wasRunning) await startSteamSilently();
  }
}

Future<void> _uninstallWithAurelia(int appid, String root) async {
  final aurelia = await aureliaForSteam(root, session: false);
  await _withSteamClosed(
    root,
    () => _runAurelia(['uninstall', '$appid'], configDir: aurelia.configDir),
  );
}
