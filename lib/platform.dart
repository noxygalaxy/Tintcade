import 'dart:io';

import 'package:file_selector/file_selector.dart';
import 'package:flutter/foundation.dart' show ValueNotifier;
import 'package:flutter/services.dart';

import 'l10n/l10n.dart' show tr;
import 'steam_deck.dart' show ownSession, steamSession;

const _channel = MethodChannel('tintcade/platform');

/// Gives memory that is not used any more back to the system.
Future<void> trimMemory() async {
  if (!Platform.isLinux) return;
  try {
    await _channel.invokeMethod<void>('trimMemory');
  } on MissingPluginException {
    // Tests have no runner.
  }
}

/// Returns memory that was freed to the system, without setting aside what is
/// still used. Nobody waits for it, and it does not show in animations.
Future<void> releaseFreedMemory() async {
  if (!Platform.isLinux) return;
  try {
    await _channel.invokeMethod<void>('releaseMemory');
  } on MissingPluginException {
    // Tests have no runner.
  }
}

/// Shows Tintcade in the system tray, or stops to. False without a tray.
///
/// The icon is a small program of its own, which stays when Tintcade quits.
Future<bool> setTray(String? menu) async {
  if (!Platform.isLinux || steamSession || ownSession) return false;
  try {
    return await _channel.invokeMethod<bool>('setTray', menu) ?? false;
  } on MissingPluginException {
    return false;
  }
}

Future<void> notifyDesktop(String title, String body) async {
  try {
    await _channel.invokeMethod<void>('notify', [title, body]);
  } on MissingPluginException {
    return;
  }
}

/// The game a shortcut wants to play, until somebody does it.
final askedToPlay = ValueNotifier<String?>(null);

/// Tells when the window is closed to the tray, shown again, and when the
/// tray's "Quit" is chosen.
void listenToWindow({
  required void Function() onClosed,
  required void Function() onShown,
  required void Function() onQuit,
  required void Function(String page) onPage,
  required void Function(String request) onRequest,
}) {
  _channel.setMethodCallHandler((call) async {
    switch (call.method) {
      case 'windowClosed':
        onClosed();
      case 'windowShown':
        onShown();
      case 'quit':
        onQuit();
      case 'play':
        askedToPlay.value = call.arguments as String?;
      case 'page':
        onPage(call.arguments as String);
      case 'do':
        onRequest(call.arguments as String);
    }
  });
}

class PlatformExceptionText implements Exception {
  PlatformExceptionText(this.message);
  final String message;
  @override
  String toString() => message;
}

String errorText(Object error) {
  if (error is PlatformException) return error.message ?? error.code;
  if (error is Exception) {
    final text = error.toString();
    if (text.startsWith('Exception: ')) return text.substring(11);
    return text;
  }
  return error.toString();
}

Future<String?> pickFile({required String title, List<String>? extensions}) async {
  if (Platform.isLinux) {
    try {
      return await _channel.invokeMethod<String>('pickFile', {
        'title': title,
        'extensions': extensions ?? <String>[],
      });
    } on MissingPluginException {
      // Use file_selector when the runner has no channel.
    } on PlatformException catch (e) {
      throw PlatformExceptionText(e.message ?? e.code);
    }
  }
  final group = extensions == null
      ? const XTypeGroup(label: 'Files')
      : XTypeGroup(label: title, extensions: extensions);
  final file = await openFile(acceptedTypeGroups: [group]);
  return file?.path;
}

/// How many bytes fit into the disk of [path], or null when nobody knows.
Future<int?> freeBytes(String path) async {
  if (!Platform.isLinux) return null;
  // A folder that is yet to be made is on the disk of the one above it.
  var folder = Directory(path);
  while (!folder.existsSync() && folder.parent.path != folder.path) {
    folder = folder.parent;
  }
  try {
    final result = await Process.run('df', ['-Pk', folder.path]);
    final columns =
        '${result.stdout}'.trim().split('\n').last.split(RegExp(r'\s+'));
    if (result.exitCode != 0 || columns.length < 4) return null;
    final kb = int.tryParse(columns[3]);
    return kb == null ? null : kb * 1024;
  } on ProcessException {
    return null;
  }
}

Future<String?> pickFolder({required String title}) async {
  if (Platform.isLinux) {
    try {
      return await _channel.invokeMethod<String>('pickFolder', {'title': title});
    } on MissingPluginException {
      // Use file_selector when the runner has no channel.
    } on PlatformException catch (e) {
      throw PlatformExceptionText(e.message ?? e.code);
    }
  }
  return getDirectoryPath();
}

Future<String?> pickImageFile() =>
    pickFile(title: 'Choose image', extensions: ['png', 'jpg', 'jpeg', 'webp', 'gif', 'bmp']);

/// Opens an address with the program the desktop has for it, in front of the
/// app. Null when it did, else what went wrong.
Future<String?> _open(Uri uri, {bool select = false}) async {
  if (Platform.isLinux) {
    try {
      return await _channel.invokeMethod<String>(
        'open',
        {'uri': '$uri', 'select': select},
      );
    } on MissingPluginException {
      // Not our runner.
    } on PlatformException catch (e) {
      return e.message ?? e.code;
    }
  }
  final path = uri.isScheme('file') ? uri.toFilePath() : '$uri';
  final folder = select ? File(path).parent.path : path;
  try {
    final (program, arguments) = Platform.isWindows
        ? uri.isScheme('file')
            ? ('explorer', [select ? '/select,$path' : path])
            : ('rundll32.exe', ['url.dll,FileProtocolHandler', path])
        : Platform.isMacOS
            ? ('open', [if (select) '-R', path])
            : ('xdg-open', [folder]);
    await Process.start(program, arguments, mode: ProcessStartMode.detached);
    return null;
  } on ProcessException catch (e) {
    return e.message;
  }
}

Future<bool> openExternalUrl(String url) async {
  final uri = Uri.tryParse(url);
  if (uri == null ||
      !(uri.scheme == 'http' || uri.scheme == 'https') ||
      uri.host.isEmpty) {
    return false;
  }
  if (steamSession) {
    try {
      await Process.start(
        'steam',
        ['steam://openurl/$uri'],
        mode: ProcessStartMode.detached,
      );
      return true;
    } on ProcessException {
      return false;
    }
  }
  return await _open(uri) == null;
}

/// Opens a folder, or the one a file is in with the file selected. Throws a
/// [PlatformExceptionText] that can be shown.
Future<void> revealInFolder(String path) async {
  final type = FileSystemEntity.typeSync(path);
  if (type == FileSystemEntityType.notFound) {
    throw PlatformExceptionText(tr('$path is not there any more.'));
  }
  final folder = type == FileSystemEntityType.directory;
  final problem = await _open(
    folder ? Uri.directory(path) : Uri.file(path),
    select: !folder,
  );
  if (problem != null) {
    throw PlatformExceptionText(tr('The file manager did not open: $problem'));
  }
}
