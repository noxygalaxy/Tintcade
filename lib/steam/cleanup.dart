part of '../steam.dart';

class SteamCleanupReport {
  const SteamCleanupReport({required this.freedBytes, required this.removed});

  final int freedBytes;
  final int removed;
}

Iterable<int> _steamPids() sync* {
  try {
    for (final entity in Directory('/proc').listSync()) {
      final pid = int.tryParse(entity.path.split('/').last);
      if (pid == null) continue;
      var comm = '';
      try {
        comm = File('${entity.path}/comm').readAsStringSync().trim();
      } catch (_) {}
      if (comm == 'steam' || comm.startsWith('steamwebhelper')) yield pid;
    }
  } catch (_) {}
}

bool _steamProcessRunning() {
  if (Platform.isLinux) return _steamPids().isNotEmpty;
  try {
    if (Platform.isWindows) {
      final result = Process.runSync('tasklist', ['/FI', 'IMAGENAME eq steam.exe']);
      return (result.stdout as String).toLowerCase().contains('steam.exe');
    }
    final result = Process.runSync('pgrep', ['-x', 'steam']);
    return result.exitCode == 0;
  } catch (_) {
    return false;
  }
}

String _canonicalPath(String path) {
  try {
    return Directory(path).resolveSymbolicLinksSync();
  } catch (_) {
    return path;
  }
}

List<Directory> _steamCleanupTargets({Directory? root}) {
  final targets = <Directory>[];
  final seen = <String>{};
  void add(String path) {
    final dir = Directory(path);
    if (dir.existsSync() &&
        FileSystemEntity.typeSync(path, followLinks: false) ==
            FileSystemEntityType.directory) {
      if (seen.add(_canonicalPath(path))) targets.add(dir);
    }
  }

  if (root != null) {
    final base = root.path;
    add('$base/config/htmlcache');
    add('$base/appcache');
    add('$base/logs');
    add('$base/steamapps/shadercache');
    add('$base/steamapps/temp');
    add('$base/steamapps/downloading');
    add('$base/steamapps/workshop/temp');
    return targets;
  }
  for (final path in steamInstallRoots()) {
    final base = _canonicalPath(path);
    add('$base/config/htmlcache');
    add('$base/appcache');
    add('$base/logs');
  }
  for (final path in steamLibraryRoots()) {
    final base = _canonicalPath(path);
    add('$base/steamapps/shadercache');
    add('$base/steamapps/temp');
    add('$base/steamapps/downloading');
    add('$base/steamapps/workshop/temp');
  }
  return targets;
}

int _cleanupSize(Directory dir) {
  var bytes = 0;
  try {
    for (final entity in dir.listSync(followLinks: false)) {
      if (entity is File) {
        try {
          bytes += entity.lengthSync();
        } catch (_) {}
      } else if (entity is Directory) {
        bytes += _cleanupSize(entity);
      }
    }
  } catch (_) {}
  return bytes;
}

Future<int> steamCleanupBytes({Directory? root}) async {
  var bytes = 0;
  for (final target in _steamCleanupTargets(root: root)) {
    bytes += _cleanupSize(target);
  }
  return bytes;
}

Future<SteamCleanupReport> cleanSteamFiles({
  Directory? root,
  bool checkRunning = true,
}) async {
  if (checkRunning && _steamProcessRunning()) {
    throw PlatformExceptionText('Close Steam first, then try again.');
  }
  var freed = 0;
  var removed = 0;
  for (final target in _steamCleanupTargets(root: root)) {
    final size = _cleanupSize(target);
    try {
      await target.delete(recursive: true);
      freed += size;
      removed += 1;
    } catch (_) {}
  }
  return SteamCleanupReport(freedBytes: freed, removed: removed);
}
