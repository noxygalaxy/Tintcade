import 'dart:async';
import 'dart:io';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'steam.dart' show OverlayStore;
import 'widgets/moving_picture.dart' show videoPlayer;

/// A moment of a recording, in milliseconds.
typedef RecordingMark = ({int at, String kind, String text});

/// About a second of a recording, in milliseconds.
typedef RecordingPiece = ({String path, int from, int to});

/// Where the overlay records to: a folder for every session.
Directory recordingsFolder([Map<String, String>? environment]) {
  final env = environment ?? Platform.environment;
  final cache = env['XDG_CACHE_HOME'] ?? '${env['HOME'] ?? '.'}/.cache';
  return Directory('$cache/tintcade/recordings');
}

/// Where the overlay saves clips: a folder for every game.
Directory clipsFolder([Map<String, String>? environment]) {
  final env = environment ?? Platform.environment;
  final home = env['HOME'] ?? '.';
  final config = env['XDG_CONFIG_HOME'] ?? '$home/.config';
  final state = OverlayStore(Directory('$config/Tintcade')).readState();
  if (state['recordFolder'] case final String folder when folder.startsWith('/')) {
    return Directory(folder);
  }
  var base = home;
  try {
    final dirs = File(
      '$config/user-dirs.dirs',
    ).readAsStringSync();
    final chosen = RegExp(r'^\s*XDG_VIDEOS_DIR="([^"]+)"', multiLine: true)
        .firstMatch(dirs)?[1];
    base = chosen?.replaceFirst(r'$HOME', home) ?? base;
  } on IOException {
    // The overlay uses the home folder then as well.
  }
  return Directory('$base/Tintcade');
}

/// The overlay cannot use every name for a folder.
String clipFolderName(String game) {
  final name = game.trim().replaceAll(RegExp(r'[/\x00-\x1f]'), ' ');
  return name.isEmpty || name.startsWith('.') ? 'Game' : name;
}

/// The program that records games, or null when there is none.
String? recorderProgram() {
  final bundle = File(Platform.resolvedExecutable).parent.path;
  final path = '$bundle/libexec/tintcade-recorder';
  return File(path).existsSync() ? path : null;
}

/// What the overlay recorded while a game ran.
class RecordingSession {
  const RecordingSession({
    required this.folder,
    required this.gameId,
    required this.game,
    required this.started,
    required this.width,
    required this.height,
    required this.codec,
    required this.pieces,
    required this.marks,
    required this.bytes,
    required this.running,
  });

  static final folderName = RegExp(r'^session-(\d+)-([A-Za-z0-9_.-]+)$');
  static final _pieceName = RegExp(r'^\d{6,}\.mkv$');

  final String folder;
  final String gameId;
  final String game;
  final DateTime started;
  final int width;
  final int height;
  final String codec;
  final List<RecordingPiece> pieces;
  final List<RecordingMark> marks;
  final int bytes;

  /// The overlay still writes it.
  final bool running;

  int get start => pieces.first.from;
  int get end => pieces.last.to;
  int get length => end - start;

  /// The start or the end of the piece next to [at].
  int snap(int at) {
    var best = start;
    for (final piece in pieces) {
      for (final edge in [piece.from, piece.to]) {
        if ((edge - at).abs() < (best - at).abs()) best = edge;
      }
    }
    return best;
  }

  /// The piece that shows [at], or the one after it.
  RecordingPiece pieceAt(int at) =>
      pieces.firstWhere((piece) => piece.to > at, orElse: () => pieces.last);

  /// Reads a folder of the overlay; null when nothing in it can be played.
  static Future<RecordingSession?> read(Directory folder) async {
    final name = folderName.firstMatch(folder.path.split('/').last);
    if (name == null) return null;
    final index = File('${folder.path}/index');
    final sizes = <String, int>{};
    final List<String> lines;
    final DateTime changed;
    try {
      lines = await index.readAsLines();
      changed = await index.lastModified();
      await for (final entry in folder.list(followLinks: false)) {
        final file = entry.path.split('/').last;
        if (_pieceName.hasMatch(file)) sizes[file] = (await entry.stat()).size;
      }
    } on IOException {
      return null;
    } on FormatException {
      return null;
    }
    int ms(String? seconds) =>
        ((double.tryParse(seconds ?? '') ?? -1) * 1000).round();
    var game = '', codec = '';
    var width = 0, height = 0;
    final pieces = <RecordingPiece>[];
    final marks = <RecordingMark>[];
    for (final line in lines) {
      final words = line.split(' ');
      String rest(int from) => words.skip(from).join(' ').trim();
      switch (words.first) {
        case 'game':
          game = rest(2);
        case 'video' when words.length > 3:
          width = int.tryParse(words[1]) ?? 0;
          height = int.tryParse(words[2]) ?? 0;
          codec = words[3];
        case 'piece' when words.length > 3 && sizes.containsKey(words[1]):
          final from = ms(words[2]), to = ms(words[3]);
          if (from < 0 || to <= from) continue;
          pieces.add((path: '${folder.path}/${words[1]}', from: from, to: to));
        case 'mark' when words.length > 2:
          final at = ms(words[1]);
          if (at >= 0) marks.add((at: at, kind: words[2], text: rest(3)));
      }
    }
    if (pieces.isEmpty || width <= 0 || height <= 0) return null;
    return RecordingSession(
      folder: folder.path,
      gameId: name[2]!,
      game: game,
      started: DateTime.fromMillisecondsSinceEpoch(int.parse(name[1]!) * 1000),
      width: width,
      height: height,
      codec: codec,
      pieces: pieces,
      marks: [
        for (final mark in marks)
          if (mark.at >= pieces.first.from && mark.at <= pieces.last.to) mark,
      ],
      bytes: sizes.values.fold(0, (sum, size) => sum + size),
      running: DateTime.now().difference(changed).inSeconds < 5,
    );
  }

  /// Deletes only what the overlay wrote, and the folder once it is empty.
  Future<void> delete() async {
    if (!folderName.hasMatch(folder.split('/').last)) return;
    final index = File('$folder/index');
    if (!await index.exists()) return;
    await for (final entry in Directory(folder).list(followLinks: false)) {
      if (_pieceName.hasMatch(entry.path.split('/').last)) await entry.delete();
    }
    await index.delete();
    try {
      await Directory(folder).delete();
    } on IOException {
      // Something else is in it, which stays.
    }
  }
}

/// A video the user saved.
class RecordingClip {
  const RecordingClip({
    required this.path,
    required this.game,
    required this.saved,
    required this.bytes,
  });

  final String path;
  final String game;
  final DateTime saved;
  final int bytes;

  String get name => path.split('/').last;

  /// How large its pictures are and how long it is, from the start or the end of
  /// the file. Null when it is not a whole one.
  Future<({int width, int height, int length})?> facts() async {
    RandomAccessFile? file;
    try {
      file = await File(path).open();
      final size = await file.length();
      var at = 0;
      while (at + 8 <= size) {
        await file.setPosition(at);
        final head = ByteData.sublistView(await file.read(16));
        if (head.lengthInBytes < 8) return null;
        var length = head.getUint32(0);
        if (length == 1 && head.lengthInBytes == 16) length = head.getUint64(8);
        if (length == 0) length = size - at;
        if (length < 8) return null;
        if (_name(head, 4) == 'moov') {
          // Of a clip of minutes that is a few hundred kilobytes.
          if (length > 64 << 20) return null;
          await file.setPosition(at + 8);
          return _movie(ByteData.sublistView(await file.read(length - 8)));
        }
        at += length;
      }
    } on IOException {
      return null;
    } on RangeError {
      return null;
    } finally {
      await file?.close();
    }
    return null;
  }

  static String _name(ByteData data, int at) => String.fromCharCodes([
    for (var i = 0; i < 4; i++) data.getUint8(at + i),
  ]);

  static Iterable<(String, ByteData)> _boxes(ByteData data) sync* {
    var at = 0;
    while (at + 8 <= data.lengthInBytes) {
      final length = data.getUint32(at);
      if (length < 8 || at + length > data.lengthInBytes) return;
      yield (_name(data, at + 4), ByteData.sublistView(data, at + 8, at + length));
      at += length;
    }
  }

  static ({int width, int height, int length})? _movie(ByteData data) {
    var width = 0, height = 0, length = 0;
    for (final (name, box) in _boxes(data)) {
      if (name == 'mvhd') {
        final long = box.getUint8(0) == 1;
        final scale = box.getUint32(long ? 20 : 12);
        final whole = long ? box.getUint64(24) : box.getUint32(16);
        if (scale > 0) length = whole * 1000 ~/ scale;
      } else if (name == 'trak') {
        for (final (inner, track) in _boxes(box)) {
          if (inner != 'tkhd' || track.lengthInBytes < 8) continue;
          final end = track.lengthInBytes;
          final w = track.getUint32(end - 8) >> 16;
          final h = track.getUint32(end - 4) >> 16;
          if (w > 0 && h > 0) (width, height) = (w, h);
        }
      }
    }
    if (width == 0 || height == 0 || length == 0) return null;
    return (width: width, height: height, length: length);
  }

  /// Puts it into the trash, or deletes it where there is none.
  Future<void> delete() async {
    try {
      final result = await Process.run('gio', ['trash', '--', path]);
      if (result.exitCode == 0) return;
    } on ProcessException {
      // Not every desktop has it.
    }
    await File(path).delete();
  }
}

typedef Recordings = ({
  List<RecordingSession> sessions,
  List<RecordingClip> clips,
});

/// Everything that was recorded, the latest first. Only of the game called
/// [name] or known as [id] when they are given.
Future<Recordings> loadRecordings({
  String? name,
  int? id,
  Directory? sessions,
  Directory? clips,
}) async {
  final found = <RecordingSession>[];
  try {
    await for (final entry
        in (sessions ?? recordingsFolder()).list(followLinks: false)) {
      if (entry is! Directory) continue;
      final match = RecordingSession.folderName.firstMatch(
        entry.path.split('/').last,
      );
      if (match == null) continue;
      final session = await RecordingSession.read(entry);
      if (session == null) continue;
      if (name != null && session.game != name && session.gameId != '$id') {
        continue;
      }
      found.add(session);
    }
  } on IOException {
    // Nothing was recorded yet.
  }
  final saved = <RecordingClip>[];
  Future<void> read(Directory folder) async {
    try {
      await for (final entry in folder.list(followLinks: false)) {
        if (entry is! File || !entry.path.endsWith('.mp4')) continue;
        final stat = await entry.stat();
        saved.add(RecordingClip(
          path: entry.path,
          game: folder.path.split('/').last,
          saved: stat.modified,
          bytes: stat.size,
        ));
      }
    } on IOException {
      // No clip was saved yet.
    }
  }

  final base = clips ?? clipsFolder();
  if (name != null) {
    await read(Directory('${base.path}/${clipFolderName(name)}'));
  } else {
    try {
      await for (final entry in base.list(followLinks: false)) {
        if (entry is Directory) await read(entry);
      }
    } on IOException {
      // No clip was saved yet.
    }
  }
  return (
    sessions: found..sort((a, b) => b.started.compareTo(a.started)),
    clips: saved..sort((a, b) => b.saved.compareTo(a.saved)),
  );
}

/// Saves a part of [session] as a video, without encoding it again. Returns
/// where it is, or throws what went wrong as a text.
Future<String> saveClip(
  RecordingSession session,
  int from,
  int to, {
  String? program,
  Directory? clips,
  DateTime? now,
}) async {
  final recorder = program ?? recorderProgram();
  if (recorder == null) throw 'The recorder of Tintcade is missing.';
  final folder = Directory(
    '${(clips ?? clipsFolder()).path}/${clipFolderName(session.game)}',
  );
  final day = (now ?? DateTime.now()).toString().substring(0, 19);
  final base = '${folder.path}/Clip ${day.replaceAll(':', '-')}';
  var path = '$base.mp4';
  try {
    await folder.create(recursive: true);
    // The recorder would write over one that is there.
    for (var i = 2; await File(path).exists(); i++) {
      path = '$base ($i).mp4';
    }
    // Exactly at the edges, the pieces beside them would come along.
    final result = await Process.run(recorder, [
      '--cut',
      session.folder,
      ((from + 1) / 1000).toStringAsFixed(3),
      ((to - 1) / 1000).toStringAsFixed(3),
      path,
    ]);
    if (result.exitCode == 0) return path;
    final failed = RegExp(r'^failed (.+)$', multiLine: true)
        .firstMatch('${result.stdout}');
    throw failed?[1] ?? 'The clip could not be saved.';
  } on IOException {
    throw 'The clip could not be saved in that folder.';
  }
}

/// Single pictures of recordings. A small program makes one after the other,
/// and the last ones stay for as long as somebody uses this.
class RecordingStills {
  RecordingStills({this.program = videoPlayer});

  final String? Function() program;

  static const width = 240;
  static const height = 135;
  static const _most = 24;

  /// In the order they were last asked for.
  final _known = <String, ui.Image?>{};
  final _wanted = <String, List<Completer<ui.Image?>>>{};
  Process? _process;
  bool _busy = false;
  bool _closed = false;

  /// The first picture of [path], for the caller to dispose; null when there is
  /// none, or when others were wanted more.
  Future<ui.Image?> of(String path) {
    if (_known.containsKey(path)) {
      final image = _known.remove(path);
      _known[path] = image;
      return Future.value(image?.clone());
    }
    final asked = Completer<ui.Image?>();
    (_wanted[path] ??= []).add(asked);
    unawaited(_work());
    return asked.future;
  }

  /// Nobody waits for this one any more.
  void forget(String path) {
    for (final asked in _wanted.remove(path) ?? const <Completer<ui.Image?>>[]) {
      asked.complete(null);
    }
  }

  Future<void> _work() async {
    if (_busy) return;
    _busy = true;
    while (_wanted.isNotEmpty && !_closed) {
      final path = _wanted.keys.first;
      final image = await _make(path);
      if (_closed) {
        image?.dispose();
        break;
      }
      _known[path] = image;
      if (_known.length > _most) _known.remove(_known.keys.first)?.dispose();
      for (final asked in _wanted.remove(path) ?? const <Completer<ui.Image?>>[]) {
        asked.complete(image?.clone());
      }
    }
    _busy = false;
  }

  Future<ui.Image?> _make(String path) async {
    final program = this.program();
    if (program == null) return null;
    try {
      final process = _process = await Process.start(program, [
        '--still',
        path,
        '$width',
        '$height',
      ]);
      unawaited(process.stderr.drain<void>());
      unawaited(process.stdin.close().catchError((_) {}));
      final late = Timer(const Duration(seconds: 5), process.kill);
      final bytes = BytesBuilder(copy: false);
      await process.stdout.forEach(bytes.add);
      late.cancel();
      _process = null;
      if (_closed || bytes.length != width * height * 4) return null;
      final done = Completer<ui.Image>();
      ui.decodeImageFromPixels(
        bytes.takeBytes(),
        width,
        height,
        ui.PixelFormat.bgra8888,
        done.complete,
      );
      return await done.future;
    } on IOException {
      return null;
    }
  }

  void dispose() {
    _closed = true;
    _process?.kill(ProcessSignal.sigkill);
    for (final path in [..._wanted.keys]) {
      forget(path);
    }
    for (final image in _known.values) {
      image?.dispose();
    }
    _known.clear();
  }
}
