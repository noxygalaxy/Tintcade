import 'dart:async';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:tintcade/config.dart';
import 'package:tintcade/game_library.dart';
import 'package:tintcade/platform.dart' show PlatformExceptionText;
import 'package:tintcade/steam.dart';
import 'package:tintcade/tray.dart';

Game _game(int id, int playedAt, {bool installed = true}) => Game(
      id: -id,
      store: 'Steam',
      name: 'Game\t$id',
      description: '',
      art: GameArt(),
      steamAppId: id,
      genres: const [],
      installed: installed,
      favorite: false,
      lastPlayedAt: playedAt,
    );

void main() {
  Config config({bool browserOff = true, List<String> stores = const ['Steam']}) {
    final all = Config.defaultConfig;
    return all.copyWith(
      stores: stores,
      startup: all.startup.copyWith(steamWebHelperOff: browserOff),
    );
  }

  List<String> labels(String menu) =>
      [for (final line in menu.split('\n')) line.split('\t').last];

  test('the menu has the last games first', () {
    final lines = trayMenu(
      [_game(1, 10), _game(2, 30), _game(3, 40, installed: false), _game(4, 0)],
      config(),
    ).split('\n');
    expect(lines.take(7), [
      'record-off\trecord\tStart recording',
      'record-on\tstop-recording\tStop recording',
      '\t\t',
      '\t--play=steam:2\tPlay Game 2',
      '\t--play=steam:1\tPlay Game 1',
      '\t\t',
      '\topen\tOpen Tintcade',
    ]);
    expect(lines.last, '\tquit\tQuit');
  });

  test('the menu follows the settings', () {
    expect(labels(trayMenu([], config())), [
      'Start recording', 'Stop recording', '', //
      'Open Tintcade', 'Friends', 'Downloads', 'Settings', 'Couch mode', '', //
      'Open Steam', 'Open Steam with web view', 'Restart Steam', //
      'Restart Steam with web view', 'Close Steam', 'Force kill Steam', '', //
      'Quit',
    ]);
    expect(
      labels(trayMenu([], config(browserOff: false)))
          .where((label) => label.contains('web view')),
      isEmpty,
    );
    final none = labels(trayMenu([], config(stores: const ['Epic'])));
    expect(none.where((label) => label.contains('Steam')), isEmpty);
    expect(none, isNot(contains('Friends')));
  });

  test('a running game can be recorded and killed', () {
    List<String> top(bool? recording) =>
        trayMenu([], config(), running: [_game(1, 1)], recording: recording)
            .split('\n');
    expect(top(false).take(5), [
      'game-record\t--do=record\tStart recording',
      'record-off\trecord\tStart recording',
      'record-on\tstop-recording\tStop recording',
      'app-on\t--do=kill:steam:1\tForce kill Game 1',
      '\t\t',
    ]);
    expect(top(true).first, 'game-record\t--do=stopRecording\tStop recording');
    expect(top(null).first, 'record-off\trecord\tStart recording');
  });

  test('reads what the tray asks for', () {
    expect(pageArgument(['--page=Couch mode']), 'Couch mode');
    expect(pageArgument(['--page=Nowhere']), isNull);
    expect(pageArgument([]), isNull);
    expect(steamArgument(['--steam=close']), SteamRequest.close);
    expect(steamArgument(['--steam=dance']), isNull);
    expect(steamArgument(['--play=steam:1']), isNull);
  });

  group('Steam', () {
    late Directory root;
    late File open, log;
    var game = false;
    var browserOff = true;
    late SteamClient client;
    Process? stuck;

    setUp(() async {
      root = await Directory.systemTemp.createTemp('steam-tray-');
      open = File('${root.path}/open');
      log = File('${root.path}/log');
      game = false;
      browserOff = true;
      final script = File('${root.path}/steam.sh');
      await script.writeAsString('#!/bin/sh\n'
          'case "\$1" in -shutdown) rm "${open.path}";; '
          '-silent) echo "silent\$TINTCADE_KEEP_STEAM_BROWSER" >> "${log.path}"; '
          'touch "${open.path}";; '
          '*) echo "window\$TINTCADE_KEEP_STEAM_BROWSER" >> "${log.path}"; '
          'touch "${open.path}";; esac\n');
      await Process.run('chmod', ['755', script.path]);
      client = SteamClient(
        existingRoot: () => root.path,
        processRunning: open.existsSync,
        gameRunning: () => game,
        processes: () => [if (stuck != null) stuck!.pid],
        browserOff: () async => browserOff,
        stateDir: Directory('${root.path}/state'),
      );
    });
    tearDown(() async {
      client.dispose();
      await root.delete(recursive: true);
    });

    Future<bool> ask(SteamRequest request, {bool loggedIn = true}) =>
        client.fulfil(request, source: steamSourceExisting, loggedIn: loggedIn);

    test('opens with and without the web view', () async {
      expect(await ask(SteamRequest.open), isFalse);
      expect(await ask(SteamRequest.restartWithBrowser), isTrue);
      expect(await ask(SteamRequest.restart), isFalse);
      expect(await log.readAsLines(), ['silent', 'window1', 'silent']);
      await ask(SteamRequest.close);
      expect(open.existsSync(), isFalse);
      await ask(SteamRequest.close);
    });

    test('opens its window when nobody is logged in', () async {
      expect(await ask(SteamRequest.open, loggedIn: false), isTrue);
      expect(await log.readAsLines(), ['window1']);
    });

    test('opens its window when the setting allows it', () async {
      browserOff = false;
      expect(await ask(SteamRequest.open), isTrue);
      expect(await log.readAsLines(), ['window']);
    });

    test('kills a Steam that hangs', () async {
      await ask(SteamRequest.open);
      game = true;
      final process = stuck = await Process.start(
          'sh', ['-c', 'trap "" TERM; while :; do sleep 1; done']);
      unawaited(process.exitCode.then((_) => open.deleteSync()));
      expect(await ask(SteamRequest.kill), isFalse);
      expect(await process.exitCode, -9);
      stuck = null;
      await ask(SteamRequest.kill);
    });

    test('never closes a game', () async {
      await ask(SteamRequest.open);
      game = true;
      for (final request in [SteamRequest.close, SteamRequest.restart]) {
        await expectLater(
            ask(request), throwsA(isA<PlatformExceptionText>()));
      }
      expect(open.existsSync(), isTrue);
    });
  }, skip: !Platform.isLinux);
}
