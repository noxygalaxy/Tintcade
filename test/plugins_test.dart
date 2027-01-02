import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tintcade/config.dart';
import 'package:tintcade/css.dart';
import 'package:tintcade/game_library.dart';
import 'package:tintcade/pages/plugins.dart';
import 'package:tintcade/pages/reader.dart' show InsideScope;
import 'package:tintcade/pages/settings.dart';
import 'package:tintcade/paths.dart';
import 'package:tintcade/plugins/archive.dart';
import 'package:tintcade/plugins/games.dart';
import 'package:tintcade/plugins/plugins.dart';
import 'package:tintcade/store_install.dart';

const _program = r'''
#!/usr/bin/env -S python3 -I
import json, os, sys, time
for line in sys.stdin:
    q = json.loads(line)
    m, p = q["method"], q["params"]
    def say(**a): print(json.dumps({"id": q["id"], **a}), flush=True)
    print("just talking", flush=True)
    if m == "games":
        say(result={"games": [
            {"id": "a", "name": "Alpha", "installed": True, "folder": "/tmp", "canUninstall": True,
             "cover": "http://example.com/x.png", "wide": "https://example.com/w.png"},
            {"id": "b", "name": "Beta", "canInstall": True}, {"id": "", "name": "x"}, 5]})
    elif m == "launch":
        say(result={"command": ["/bin/sh", "-c", "echo $TINTCADE_GAME_ID$OWN > " + os.environ["TINTCADE_PLUGIN_DATA"] + "/ran"],
                    "folder": "/tmp", "environment": {"OWN": "-own"}})
    elif m == "install":
        say(progress=0.5, text="Half")
        say(result={"folder": p["folder"] + "/b"})
    elif m == "card":
        say(result={"title": "Card", "text": p["game"]["name"], "rows": [{"label": "pid", "value": os.getpid()}],
                    "links": [{"label": "bad", "url": "file:///etc/passwd"}, {"label": "ok", "url": "https://example.com"}]})
    elif m == "command":
        what = p["id"]
        if what == "crash":
            print("it broke", file=sys.stderr); sys.exit(3)
        if what == "hang": time.sleep(60)
        if what == "flood":
            while True: sys.stdout.write("x" * 100000)
        if what == "error": say(error="no luck")
        else: say(result={"message": "hi", "open": "javascript:alert(1)"})
''';

late Directory _temp;

Directory _make(
  String id, {
  Map<String, Object?> more = const {},
  Map<String, String> files = const {'run.py': _program},
}) {
  final folder = Directory('${_temp.path}/src-$id')
    ..createSync(recursive: true);
  File('${folder.path}/manifest.json').writeAsStringSync(jsonEncode({
    'id': id,
    'name': 'Test $id',
    'version': '1',
    'api': 1,
    'run': 'run.py',
    'provides': ['library', 'card', 'command'],
    'store': 'Shop',
    'commands': [
      for (final id in ['crash', 'hang', 'flood', 'error', 'fine'])
        {'id': id, 'title': id},
    ],
    ...more,
  }));
  for (final MapEntry(:key, :value) in files.entries) {
    File('${folder.path}/$key').writeAsStringSync(value.trimLeft());
  }
  return folder;
}

Future<Plugin> _on(String id) async {
  final plugin = await plugins.install(_make(id).path);
  await plugins.allow(plugin);
  return plugin;
}

Matcher _says(String text) =>
    throwsA(predicate((error) => '$error'.contains(text), 'says "$text"'));

void main() {
  setUp(() {
    _temp = Directory.systemTemp.createTempSync('tintcade-plugins-');
    plugins = PluginHost(idle: const Duration(milliseconds: 300));
  });
  tearDown(() {
    plugins.stop();
    _temp.deleteSync(recursive: true);
    final data = PluginHost.dataDir();
    if (data.existsSync()) data.deleteSync(recursive: true);
    final choices = File('${configDir().path}/plugins.json');
    if (choices.existsSync()) choices.deleteSync();
    css.setPacks('');
  });

  test('a new plugin is off until it is allowed, and again when it changed',
      () async {
    final plugin = await plugins.install(_make('one').path);
    expect(plugin.state, PluginState.off);
    expect(pluginCommands(), isEmpty);
    await expectLater(plugins.call(plugin, 'games', {}), _says('turned off'));
    await plugins.allow(plugin);
    expect(pluginCommands(), hasLength(5));
    final again = PluginHost();
    await again.load();
    expect(again.all.single.state, PluginState.on);

    File('${plugin.folder.path}/extra').writeAsStringSync('x');
    await expectLater(
      plugins.call(plugin, 'games', {}, asked: true),
      _says('changed'),
    );
    expect(plugin.state, PluginState.changed);
    await again.load(again: true);
    expect(again.all.single.state, PluginState.changed);
  });

  test('a manifest that changed after it was shown is not allowed', () async {
    final plugin = await plugins.install(_make('one').path);
    final file = File('${plugin.folder.path}/manifest.json');
    file.writeAsStringSync('${file.readAsStringSync()} ');
    await expectLater(plugins.allow(plugin), _says('changed just now'));
    expect(plugins.all.single.on, isFalse);
  });

  test('games, their launch, install and pictures', () async {
    await _on('one');
    final games = await pluginGames(fresh: true);
    expect(games.map((game) => game.name), ['Alpha', 'Beta']);
    final alpha = games.first, beta = games.last;
    expect(alpha.store, 'Shop');
    expect(alpha.art.cover, isNull);
    expect(alpha.art.wide, 'https://example.com/w.png');
    expect(alpha.id, greaterThan(1 << 40));
    expect((await pluginGames()).first.id, alpha.id);
    expect(isPluginStore('Shop'), isTrue);
    expect(uninstallMethod(alpha), UninstallMethod.plugin);
    expect(uninstallMethod(beta), isNull);
    expect(installStores(beta), ['Shop']);
    expect(installStores(alpha), isEmpty);

    final run = await launchPluginGame(
      pluginGame(alpha)!,
      {'TINTCADE_GAME_ID': '7'},
    );
    await run.exited;
    expect(
      File('${PluginHost.dataDir().path}/plugin-data/one/ran')
          .readAsStringSync(),
      '7-own\n',
    );

    final job = await PluginInstall.prepare(beta, Directory('${_temp.path}/g'));
    final seen = <(double?, String)>[];
    final done = await job.run(
      () => seen.add((job.progress.fraction, job.progress.phase)),
    );
    expect(done!.installPath, '${_temp.path}/g/b');
    expect(seen, contains((0.5, 'Half')));
  });

  test('a crash, a hang, a flood and an error are only errors', () async {
    final plugin = await _on('one');
    Future<Object?> ask(String id) => plugins.call(
          plugin,
          'command',
          {'id': id},
          asked: true,
          limit: const Duration(seconds: 1),
        );
    await expectLater(ask('crash'), _says('it broke'));
    await expectLater(ask('hang'), _says('in time'));
    await expectLater(ask('flood'), _says('too much'));
    await expectLater(ask('error'), _says('no luck'));
    expect(plugin.error, contains('no luck'));
    final fine = await pluginCommands().last.run();
    expect(fine, (message: 'hi', url: ''));
    expect(plugin.error, isEmpty);
  });

  test('it ends by itself when nothing is needed', () async {
    await _on('one');
    final game = Game(
      id: 1,
      name: 'Alpha',
      store: 'Local',
      installed: true,
      favorite: false,
      art: GameArt(),
      description: '',
      genres: const [],
    );
    final card = (await pluginCards(game)).single;
    expect(card.text, 'Alpha');
    expect(card.links, [('ok', 'https://example.com')]);
    final process = Directory('/proc/${card.rows.single.$2}');
    expect(process.existsSync(), isTrue);
    await Future<void>.delayed(const Duration(seconds: 2));
    expect(process.existsSync(), isFalse);
  });

  test('styles go under the ones of the user', () async {
    final plugin = await plugins.install(_make(
      'look',
      more: {
        'run': '',
        'provides': ['style'],
        'style': 'a.css',
      },
      files: {'a.css': 'plugin-row { width: 77px }'},
    ).path);
    expect(css.sheet.rules, isEmpty);
    await plugins.allow(plugin);
    expect(css.sheet.rules, isNotEmpty);
    await plugins.turnOff(plugin);
    expect(css.sheet.rules, isEmpty);
  });

  test('bad manifests are told apart', () {
    String bad(Map<String, Object?> more) {
      try {
        PluginManifest.parse(jsonEncode({
          'id': 'one',
          'name': 'One',
          'api': 1,
          'run': 'x',
          'provides': ['card'],
          ...more,
        }));
        return '';
      } catch (error) {
        return '$error';
      }
    }

    expect(bad({}), isEmpty);
    expect(bad({'id': '../x'}), contains('id'));
    expect(bad({'api': 2}), contains('another version'));
    expect(bad({'run': '../../bin/sh'}), contains('outside'));
    expect(bad({'run': '/bin/sh'}), contains('outside'));
    expect(bad({'provides': []}), contains('nothing'));
    expect(bad({'provides': ['library'], 'store': 'steam'}), contains('store'));
  });

  test('archives are unpacked, and dangerous ones refused', () async {
    final source = _make('packed');
    final script = '''
import sys, tarfile, zipfile, io
src, out = sys.argv[1:]
with tarfile.open(out + "/good.tar.gz", "w:gz") as t: t.add(src, "packed")
with tarfile.open(out + "/pax.tar", "w", format=tarfile.PAX_FORMAT) as t: t.add(src, "p" * 90 + "/" + "q" * 90)
with zipfile.ZipFile(out + "/good.zip", "w", zipfile.ZIP_DEFLATED) as z:
    for n in ("manifest.json", "run.py"): z.write(src + "/" + n, n)
def bad(name, info, data=b""):
    with tarfile.open(out + "/" + name, "w:gz") as t:
        info.size = len(data); t.addfile(info, io.BytesIO(data))
bad("up.tar.gz", tarfile.TarInfo("../evil"), b"x")
bad("root.tar.gz", tarfile.TarInfo("/evil"), b"x")
l = tarfile.TarInfo("link"); l.type = tarfile.SYMTYPE; l.linkname = "/etc"; bad("link.tar.gz", l)
with zipfile.ZipFile(out + "/up.zip", "w") as z: z.writestr("a/../../evil", "x")
with zipfile.ZipFile(out + "/bomb.zip", "w", zipfile.ZIP_DEFLATED) as z: z.writestr("big", b"0" * (80 << 20))
''';
    final made = await Process.run(
      'python3',
      ['-I', '-c', script, source.path, _temp.path],
    );
    expect(made.exitCode, 0, reason: '${made.stderr}');
    for (final name in ['good.tar.gz', 'good.zip']) {
      final plugin = await plugins.install('${_temp.path}/$name');
      expect(plugin.id, 'packed');
      expect(
        File('${plugin.folder.path}/run.py').readAsStringSync(),
        _program.trimLeft(),
      );
      await plugins.remove(plugin);
      expect(plugins.all, isEmpty);
      expect(plugin.folder.existsSync(), isFalse);
    }
    await unpackPlugin(
      File('${_temp.path}/pax.tar'),
      Directory('${_temp.path}/pax'),
    );
    expect(
      File('${_temp.path}/pax/${'p' * 90}/${'q' * 90}/run.py').existsSync(),
      isTrue,
    );
    for (final (name, why) in [
      ('up.tar.gz', 'outside'),
      ('root.tar.gz', 'outside'),
      ('link.tar.gz', 'links'),
      ('up.zip', 'outside'),
      ('bomb.zip', 'too much'),
    ]) {
      await expectLater(plugins.install('${_temp.path}/$name'), _says(why));
    }
    expect(PluginHost.folder().listSync(), isEmpty);
  });

  test('the itch.io example lists and starts what is installed', () async {
    final config = Directory('${_temp.path}/config');
    final game = Directory('${config.path}/itch/apps/cave')
      ..createSync(recursive: true);
    Directory('${game.path}/.itch').createSync();
    File('${game.path}/.itch/receipt.json.gz').writeAsBytesSync(
      gzip.encode(utf8.encode(jsonEncode({
        'game': {'id': 12, 'title': 'Cave', 'coverUrl': 'https://e.com/c.png'},
      }))),
    );
    File('${game.path}/start.sh').writeAsStringSync('#!/bin/sh\n');
    final child = await Process.start(
      '${Directory.current.path}/docs/plugins/itch-local/plugin.py',
      [],
      environment: {'XDG_CONFIG_HOME': config.path},
    );
    child.stdin
      ..writeln('{"id":1,"method":"games","params":{}}')
      ..writeln('{"id":2,"method":"launch","params":{"id":"12"}}')
      ..writeln('{"id":3,"method":"nothing","params":{}}');
    await child.stdin.close();
    final answers = [
      for (final line in await child.stdout
          .transform(utf8.decoder)
          .transform(const LineSplitter())
          .toList())
        jsonDecode(line) as Map,
    ];
    expect(await child.exitCode, 0);
    expect(answers[0]['result']['games'][0]['name'], 'Cave');
    expect(answers[1]['result']['command'], ['${game.path}/start.sh']);
    expect(answers[2]['error'], isNotEmpty);
    PluginManifest.parse(
      File('docs/plugins/itch-local/manifest.json').readAsStringSync(),
    );
  });

  for (final width in [420.0, 1100.0]) {
    testWidgets('the page turns a plugin on after a question at $width',
        (tester) async {
      tester.view
        ..devicePixelRatio = 1
        ..physicalSize = Size(width, 800);
      addTearDown(tester.view.reset);
      final plugin = (await tester.runAsync(
        () => plugins.install(_make('one', more: {
          'uses': ['network: example.com'],
        }).path),
      ))!;
      await tester.pumpWidget(const MaterialApp(
        home: Scaffold(body: InsideScope(child: PluginsDialog())),
      ));
      await tester.pumpAndSettle();
      expect(find.text('Test one'), findsOneWidget);
      await tester.tap(find.text('Turn on'));
      await tester.pumpAndSettle();
      expect(find.textContaining('A plugin is a program'), findsOneWidget);
      expect(find.textContaining('network: example.com'), findsOneWidget);
      expect(plugin.on, isFalse);
      await tester.tap(find.text('Turn on').last);
      for (var i = 0; i < 200 && !plugins.all.single.on; i++) {
        await tester.runAsync(
          () => Future<void>.delayed(const Duration(milliseconds: 5)),
        );
        await tester.pump();
      }
      expect(plugins.all.single.on, isTrue);
      await tester.pumpAndSettle();
      expect(find.text('Turn off'), findsOneWidget);
    });

    testWidgets('the settings have the new rows at $width', (tester) async {
      tester.view
        ..devicePixelRatio = 1
        ..physicalSize = Size(width, 1600);
      addTearDown(tester.view.reset);
      settingsTab.value = 'startup';
      Config? changed;
      await tester.pumpWidget(MaterialApp(
        home: Scaffold(
          body: SingleChildScrollView(
            child: SettingsView(
              config: Config.defaultConfig,
              onChange: (config) => changed = config,
              onReloadLibrary: () {},
            ),
          ),
        ),
      ));
      await tester.pumpAndSettle();
      settingsTab.value = null;
      expect(find.text('Manage'), findsOneWidget);
      expect(find.text('Write a report'), findsOneWidget);
      await tester.ensureVisible(find.text('Look for new versions'));
      await tester.tap(find.text('Look for new versions'));
      await tester.pumpAndSettle();
      expect(changed!.checkUpdates, isFalse);
    });
  }

  testWidgets('without plugins the cards take no room', (tester) async {
    await tester.pumpWidget(Directionality(
      textDirection: TextDirection.ltr,
      child: PluginCards(
        game: Game(
          id: 1,
          name: 'A',
          store: 'Local',
          installed: true,
          favorite: false,
          art: GameArt(),
          description: '',
          genres: const [],
        ),
      ),
    ));
    await tester.pump();
    expect(tester.getSize(find.byType(PluginCards)).height, anyOf(0, 600));
  });
}
