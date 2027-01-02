import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/gestures.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:tintcade/pages/recording_settings.dart';
import 'package:tintcade/pages/recordings.dart';
import 'package:tintcade/recordings.dart';
import 'package:tintcade/steam.dart' show OverlayStore;
import 'package:tintcade/trailer.dart';

late Directory _temp;

Directory _session(
  String name, {
  String game = 'Portal 2',
  int pieces = 60,
  int missing = 0,
  bool old = true,
}) {
  final folder = Directory('${_temp.path}/recordings/$name')
    ..createSync(recursive: true);
  final index = StringBuffer('game 620 $game\nvideo 1920 1080 av1\n');
  for (var i = 0; i < pieces; i++) {
    final file = '${'$i'.padLeft(6, '0')}.mkv';
    index.writeln('piece $file $i.000 ${i + 1}.000');
    if (i >= missing) File('${folder.path}/$file').writeAsStringSync('12345');
  }
  index
    ..writeln('mark 40.500 achievement Wake Up Call')
    ..writeln('mark 2.000 moment')
    ..writeln('piece ../../x.mkv 70.0 71.0')
    ..writeln('nonsense');
  final file = File('${folder.path}/index')..writeAsStringSync('$index');
  if (old) file.setLastModifiedSync(DateTime(2026));
  return folder;
}

String _program(String name, String text) {
  final file = File('${_temp.path}/$name')..writeAsStringSync('#!/bin/sh\n$text');
  Process.runSync('chmod', ['+x', file.path]);
  return file.path;
}

Uint8List _box(String name, List<int> inside) {
  final head = ByteData(8)..setUint32(0, inside.length + 8);
  for (var i = 0; i < 4; i++) {
    head.setUint8(4 + i, name.codeUnitAt(i));
  }
  return Uint8List.fromList([...head.buffer.asUint8List(), ...inside]);
}

Uint8List _movie() {
  final mvhd = ByteData(100)
    ..setUint32(12, 600)
    ..setUint32(16, 18000);
  ByteData track(int w, int h) => ByteData(84)
    ..setUint32(76, w << 16)
    ..setUint32(80, h << 16);
  return Uint8List.fromList([
    ..._box('ftyp', List.filled(16, 0)),
    ..._box('mdat', List.filled(5000, 7)),
    ..._box('moov', [
      ..._box('mvhd', mvhd.buffer.asUint8List()),
      ..._box('trak', _box('tkhd', track(0, 0).buffer.asUint8List())),
      ..._box('trak', _box('tkhd', track(1280, 720).buffer.asUint8List())),
    ]),
  ]);
}

Future<void> _show(WidgetTester tester, Widget page) async {
  tester.view.physicalSize = const Size(1280, 900);
  tester.view.devicePixelRatio = 1;
  addTearDown(tester.view.reset);
  await tester.pumpWidget(MaterialApp(home: Material(child: page)));
  await tester.pump();
}

void main() {
  setUp(() => _temp = Directory.systemTemp.createTempSync('recordings'));
  tearDown(() => _temp.deleteSync(recursive: true));

  test('reads a session and leaves out what is gone', () async {
    final session = (await RecordingSession.read(
      _session('session-1767225600-620', missing: 5),
    ))!;
    expect((session.game, session.gameId), ('Portal 2', '620'));
    expect((session.width, session.height, session.codec), (1920, 1080, 'av1'));
    expect((session.start, session.end), (5000, 60000));
    expect(session.pieces, hasLength(55));
    // The moment before the first piece is gone with it.
    expect(session.marks.single,
        (at: 40500, kind: 'achievement', text: 'Wake Up Call'));
    expect(session.bytes, 55 * 5);
    expect(session.running, false);
    expect(session.snap(40600), 41000);
    expect(session.snap(0), 5000);
    expect(session.pieceAt(40999).from, 40000);
  });

  test('finds sessions and clips, of one game or of all', () async {
    _session('session-1767225600-620');
    _session('session-1767300000-440', game: 'Team Fortress 2');
    Directory('${_temp.path}/recordings/other').createSync();
    for (final (game, clip) in [('Portal 2', 'a.mp4'), ('Portal 2', 'b.txt'), ('X', 'c.mp4')]) {
      File('${_temp.path}/clips/$game/$clip').createSync(recursive: true);
    }
    final sessions = Directory('${_temp.path}/recordings');
    final clips = Directory('${_temp.path}/clips');
    final all = await loadRecordings(sessions: sessions, clips: clips);
    expect([for (final one in all.sessions) one.gameId], ['440', '620']);
    expect(all.clips, hasLength(2));
    final one = await loadRecordings(
      name: 'Portal 2',
      id: 620,
      sessions: sessions,
      clips: clips,
    );
    expect(one.sessions.single.game, 'Portal 2');
    expect(one.clips.single.name, 'a.mp4');
    final none = await loadRecordings(
      sessions: Directory('${_temp.path}/no'),
      clips: Directory('${_temp.path}/no'),
    );
    expect(none.sessions, isEmpty);
  });

  test('deletes nothing but what the overlay wrote', () async {
    final folder = _session('session-1767225600-620');
    final session = (await RecordingSession.read(folder))!;
    final mine = File('${folder.path}/mine.mkv')..writeAsStringSync('x');
    await session.delete();
    expect(folder.listSync().single.path, mine.path);
    expect(await RecordingSession.read(folder), null);
    // Without an index it is not one of ours any more.
    File('${folder.path}/000001.mkv').writeAsStringSync('x');
    await session.delete();
    expect(folder.listSync(), hasLength(2));
    mine.deleteSync();
    expect(await RecordingSession.read(Directory(_temp.path)), null);
  });

  test('knows the size and the length of a clip', () async {
    RecordingClip clip(List<int> bytes) {
      final file = File('${_temp.path}/x.mp4')..writeAsBytesSync(bytes);
      return RecordingClip(
          path: file.path, game: '', saved: DateTime(2026), bytes: 0);
    }

    expect(await clip(_movie()).facts(),
        (width: 1280, height: 720, length: 30000));
    expect(await clip(_movie().sublist(0, 5200)).facts(), null);
    expect(await clip([1, 2, 3]).facts(), null);
    expect(await clip(List.filled(64, 0)).facts(), null);
  });

  test('saves a clip next to the others and never over one', () async {
    final session =
        (await RecordingSession.read(_session('session-1767225600-620')))!;
    final recorder = _program('recorder', r'''
echo "$@" >> "$(dirname "$0")/asked"
: > "$5"
echo "saved $5"
''');
    final clips = Directory('${_temp.path}/clips');
    Future<String> save() => saveClip(session, 10000, 20000,
        program: recorder, clips: clips, now: DateTime(2026, 5, 4, 3, 2, 1));
    final first = await save();
    expect(first, '${clips.path}/Portal 2/Clip 2026-05-04 03-02-01.mp4');
    expect(await save(), endsWith('03-02-01 (2).mp4'));
    expect(File('${_temp.path}/asked').readAsLinesSync().first,
        '--cut ${session.folder} 10.001 19.999 $first');
    expect(
      () => saveClip(session, 0, 1000,
          clips: clips, program: _program('bad', 'echo failed No space.; exit 1')),
      throwsA('No space.'),
    );
  });

  testWidgets('makes one picture after the other', (tester) async {
    await tester.runAsync(() async {
      final stills = RecordingStills(
        program: () => _program('still',
            r'echo "$2" >> "$(dirname "$0")/stills"; head -c $(($3 * $4 * 4)) /dev/zero'),
      );
      final both = await Future.wait([stills.of('a'), stills.of('a'), stills.of('b')]);
      expect([for (final one in both) one?.width], [240, 240, 240]);
      (await stills.of('a'))!.dispose();
      expect(File('${_temp.path}/stills').readAsLinesSync(), ['a', 'b']);
      for (final one in both) {
        one!.dispose();
      }
      stills.dispose();
      final none = RecordingStills(program: () => null);
      expect(await none.of('a'), null);
      none.dispose();
    });
  });

  testWidgets('plays a session from where it is asked to', (tester) async {
    await tester.runAsync(() async {
      final player = TrailerPlayer.file(
        path: '/x/session',
        width: 1920,
        height: 1080,
        length: 60000,
        program: _program('video', r'''
echo "$@" >> "$(dirname "$0")/played"
printf 'P\000\000\000\210\023\000\000'
head -c $(($2 * $3 * 4)) /dev/zero
sleep 3
'''),
      );
      player.fit(const Size(320, 180));
      for (var i = 0; i < 100 && player.picture.value == null; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 20));
      }
      expect(player.picture.value?.width, 320);
      expect((player.position, player.length), (5000, 60000));
      player.seek(90000);
      await Future<void>.delayed(const Duration(milliseconds: 200));
      final played = File('${_temp.path}/played').readAsLinesSync();
      expect(played.first, startsWith('--file 320 180 0 '));
      expect(played.first, endsWith(' /x/session'));
      expect(played.last, startsWith('--file 320 180 59800 '));
      player.dispose();
    });
  });

  testWidgets('chooses a part and saves it', (tester) async {
    late RecordingSession session;
    await tester.runAsync(() async => session =
        (await RecordingSession.read(_session('session-1767225600-620')))!);
    final saved = <(int, int)>[];
    await _show(
      tester,
      SessionPage(
        session: session,
        program: () => null,
        stills: RecordingStills(program: () => null),
        save: (_, from, to) async {
          saved.add((from, to));
          return '/clips/Clip 1.mp4';
        },
      ),
    );
    expect(find.textContaining('From 0:30 to 1:00, 30 seconds'), findsOne);
    await tester.tap(find.text('Save clip'));
    await tester.pump();
    expect(saved, [(30000, 60000)]);
    expect(find.textContaining('saved as “Clip 1.mp4”'), findsOne);
    expect(find.text('Show the clip'), findsOne);

    // The moment chooses what led to it.
    await tester.tap(find.bySemanticsLabel(RegExp('^Wake Up Call')));
    await tester.pump();
    await tester.tap(find.text('Save clip'));
    await tester.pump();
    expect(saved.last.$1, inInclusiveRange(25000, 26000));
    expect(saved.last.$2, inInclusiveRange(45000, 46000));

    // The end follows the pointer and stays at the edge of a piece.
    final line = tester.getRect(find.byType(RecordingTimeline));
    final x = line.left + saved.last.$2 / 60000 * line.width;
    final drag = await tester.startGesture(Offset(x, line.bottom - 10));
    await drag.moveBy(Offset(line.width / 60 * 5.3, 0));
    await tester.pump();
    await drag.up();
    await tester.pump();
    final before = saved.last.$2;
    await tester.tap(find.text('Save clip'));
    await tester.pump();
    expect(saved.last.$2, before + 5000);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('shows less of a long session with the wheel', (tester) async {
    late RecordingSession session;
    await tester.runAsync(() async => session = (await RecordingSession.read(
        _session('session-1767225600-620', pieces: 400)))!);
    await _show(
      tester,
      SessionPage(
        session: session,
        program: () => null,
        stills: RecordingStills(program: () => null),
      ),
    );
    // A small picture stands above the pointer.
    final whole = tester.getRect(find.byType(RecordingTimeline));
    final mouse = await tester.createGesture(kind: PointerDeviceKind.mouse);
    await mouse.addPointer(location: Offset.zero);
    await mouse.moveTo(Offset(whole.center.dx, whole.bottom - 10));
    await tester.pump();
    await tester.pump();
    final peek = tester.getRect(find.text('3:20'));
    expect(peek.center.dx, closeTo(whole.center.dx, 2));
    expect(peek.bottom, lessThan(whole.top));
    expect(peek.bottom, greaterThan(whole.top - 40));
    await mouse.moveTo(Offset.zero);
    await tester.pump();
    expect(find.text('3:20'), findsNothing);
    RecordingTimeline line() => tester.widget(find.byType(RecordingTimeline));
    expect((line().viewFrom, line().viewTo), (0, 400000));
    final place = tester.getRect(find.byType(RecordingTimeline));
    final pointer = TestPointer(1, PointerDeviceKind.mouse)
      ..hover(place.centerRight - const Offset(2, 0));
    for (var i = 0; i < 4; i++) {
      await tester.sendEventToBinding(pointer.scroll(const Offset(0, -20)));
      await tester.pump();
    }
    // What the pointer is on stays under it.
    expect(line().viewTo, greaterThan(399000));
    expect(line().viewFrom, greaterThan(280000));
    await tester.tap(find.bySemanticsLabel('Show more of the recording'));
    await tester.pump();
    expect(line().viewTo - line().viewFrom, greaterThan(180000));
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('asks before a recording is deleted', (tester) async {
    final folder = _session('session-1767225600-620', pieces: 4);
    late RecordingSession session;
    await tester.runAsync(
        () async => session = (await RecordingSession.read(folder))!);
    var changed = 0;
    await _show(
      tester,
      SessionPage(
        session: session,
        program: () => null,
        stills: RecordingStills(program: () => null),
        onChanged: () => changed++,
      ),
    );
    await tester.tap(find.text('Delete'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('Cancel'));
    await tester.pumpAndSettle();
    expect(folder.existsSync(), true);
    await tester.tap(find.text('Delete'));
    await tester.pumpAndSettle();
    await tester.runAsync(() async {
      await tester.tap(find.widgetWithText(FilledButton, 'Delete'));
      for (var i = 0; i < 50 && folder.existsSync(); i++) {
        await tester.pump(const Duration(milliseconds: 50));
        await Future<void>.delayed(const Duration(milliseconds: 20));
      }
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await tester.pumpAndSettle();
    expect(folder.existsSync(), false);
    expect(changed, 1);
    expect(find.text('The recording was deleted.'), findsOne);
  });

  testWidgets('lists recordings and clips', (tester) async {
    late RecordingSession session;
    await tester.runAsync(() async => session = (await RecordingSession.read(
        _session('session-1767225600-620', old: false)))!);
    await _show(
      tester,
      RecordingsPage(
        stills: RecordingStills(program: () => null),
        load: () async => (
          sessions: [session],
          clips: [
            RecordingClip(
              path: '/v/Portal 2/One.mp4',
              game: 'Portal 2',
              saved: DateTime(2026, 2, 3, 4, 5),
              bytes: 3 << 20,
            ),
          ],
        ),
      ),
    );
    await tester.pump();
    expect(find.text('Portal 2'), findsOne);
    expect(find.text('1:00'), findsOne);
    expect(find.text('Still recording'), findsOne);
    await tester.tap(find.text('Clips'));
    await tester.pump();
    expect(find.text('One'), findsOne);
    expect(find.text('Portal 2 · 2026-02-03 04:05 · 3 MB'), findsOne);
    await tester.pumpWidget(const SizedBox());
  });

  testWidgets('keeps what the overlay saved', (tester) async {
    final store = OverlayStore(_temp);
    File('${_temp.path}/overlay.json')
        .writeAsStringSync('{"opacity": 0.5, "clipSeconds": 45}');
    await _show(
      tester,
      SingleChildScrollView(child: RecordingSettings(store: store)),
    );
    // One that only the overlay offers.
    expect(find.text('45'), findsOne);
    await tester.tap(find.text('H.264'));
    await tester.pumpAndSettle();
    await tester.tap(find.text('AV1').last);
    await tester.pumpAndSettle();
    await tester.runAsync(() async {
      for (var i = 0; i < 50 && store.readState().length < 3; i++) {
        await tester.pump();
        await Future<void>.delayed(const Duration(milliseconds: 20));
      }
    });
    expect(store.readState(),
        {'opacity': 0.5, 'clipSeconds': 45, 'recordCodec': 'av1'});
  });

  test('recordings are looked for in the chosen folder', () {
    final home = Directory.systemTemp.createTempSync('tintcade-clips');
    addTearDown(() => home.deleteSync(recursive: true));
    final env = {'HOME': home.path};
    final state = File('${home.path}/.config/Tintcade/overlay.json')
      ..createSync(recursive: true);
    expect(clipsFolder(env).path, '${home.path}/Tintcade');
    state.writeAsStringSync('{"recordFolder": "/games/clips"}');
    expect(clipsFolder(env).path, '/games/clips');
    state.writeAsStringSync('{"recordFolder": "clips"}');
    expect(clipsFolder(env).path, '${home.path}/Tintcade');
  });
}
