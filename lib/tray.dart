import 'dart:async' show unawaited;
import 'dart:io' show FileSystemException;
import 'dart:ui' show AppExitType;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';

import 'config.dart';
import 'files.dart';
import 'game_action.dart' show forceKillGame, runningGames;
import 'game_library.dart';
import 'l10n/l10n.dart';
import 'paths.dart';
import 'platform.dart';
import 'play_request.dart';
import 'shelves.dart';
import 'steam.dart';

const couchModePage = 'Couch mode';

const _pages = ['Friends', 'Downloads', 'Settings', couchModePage];

final askedPage = ValueNotifier<String?>(null);

String? pageArgument(List<String> arguments) {
  final page = argumentOf(arguments, '--page');
  return _pages.contains(page) ? page : null;
}

SteamRequest? steamArgument(List<String> arguments) =>
    SteamRequest.values.asNameMap()[argumentOf(arguments, '--steam')];

void runGameRequest(String request) {
  if (request == 'record' || request == 'stopRecording') {
    return SteamOverlaySession.record(request == 'record');
  }
  if (!request.startsWith('kill:')) return;
  for (final game in runningGames) {
    if (playKey(game) == request.substring(5)) unawaited(forceKillGame(game));
  }
}

String trayMenu(
  List<Game> games,
  Config config, {
  List<Game> running = const [],
  bool? recording,
}) {
  final steam = config.stores.contains('Steam');
  final lines = <String>[];
  void add(String label, String run, [String when = '']) =>
      lines.add('$when\t$run\t${label.replaceAll(RegExp(r'\s+'), ' ')}');
  void line() => lines.add('\t\t');

  if (running.isNotEmpty && recording != null) {
    add(
      recording ? tr('Stop recording') : tr('Start recording'),
      recording ? '--do=stopRecording' : '--do=record',
      'game-record',
    );
  }
  add(tr('Start recording'), 'record', 'record-off');
  add(tr('Stop recording'), 'stop-recording', 'record-on');
  for (final game in running) {
    add(tr('Force kill ${game.name}'), '--do=kill:${playKey(game)}', 'app-on');
  }
  line();
  final recent = recentGames([
    for (final game in games)
      if (game.installed && !shelves.isHidden(game)) game,
  ]);
  for (final game in recent) {
    add(tr('Play ${game.name}'), '--play=${playKey(game)}');
  }
  if (recent.isNotEmpty) line();
  add(tr('Open Tintcade'), 'open');
  for (final page in _pages) {
    if (page != 'Friends' || steam) add(tr(page), '--page=$page');
  }
  if (steam) {
    final browser = config.startup.steamWebHelperOff;
    line();
    add(tr('Open Steam'), '--steam=open', 'steam-off');
    if (browser) {
      add(tr('Open Steam with web view'), '--steam=openWithBrowser',
          'steam-off');
    }
    add(tr('Restart Steam'), '--steam=restart', 'steam-on');
    if (browser) {
      add(tr('Restart Steam with web view'), '--steam=restartWithBrowser',
          'steam-on');
    }
    add(tr('Close Steam'), '--steam=close', 'steam-on');
    add(tr('Force kill Steam'), '--steam=kill', 'steam-on');
  }
  line();
  add(tr('Quit'), 'quit');
  return lines.join('\n');
}

Future<bool> showTray(String menu) async {
  final file = trayMenuFile();
  try {
    await inTurn(file.path, () => replaceFile(file, menu));
  } on FileSystemException {
    return false;
  }
  return setTray(file.path);
}

Future<void> runSteamRequest(SteamRequest request) async {
  WidgetsFlutterBinding.ensureInitialized();
  var title = '';
  var body = '';
  try {
    final config = await loadConfig();
    await words.use(config.language);
    final window = await steamClient.fulfil(
      request,
      source: config.startup.steamSource,
      loggedIn: await steamAccount() != null,
    );
    if (request.closes) {
      title = tr('Steam is closed');
    } else if (!window) {
      title = tr('Steam runs in the background');
    }
  } catch (error) {
    title = request.closes
        ? tr('Could not close Steam')
        : request.restarts
            ? tr('Could not restart Steam')
            : tr('Could not open Steam');
    body = tr(errorText(error));
  }
  if (title.isNotEmpty) await notifyDesktop(title, body);
  await ServicesBinding.instance.exitApplication(AppExitType.required);
}
