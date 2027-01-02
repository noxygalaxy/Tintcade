import 'dart:io';

/// Keeps tests away from the user's own settings.
Directory? configDirForTests;

Directory configDir() {
  if (configDirForTests case final dir?) return dir;
  final env = Platform.environment;
  final home = env['HOME'] ?? env['USERPROFILE'] ?? '.';
  String base;
  if (Platform.isWindows) {
    base = env['APPDATA'] ?? '$home\\AppData\\Roaming';
    return Directory('$base\\Tintcade');
  }
  if (Platform.isMacOS) {
    base = '$home/Library/Application Support';
    return Directory('$base/Tintcade');
  }
  base = env['XDG_CONFIG_HOME'] ?? '$home/.config';
  return Directory('$base/Tintcade');
}

File configFile() => File('${configDir().path}/config.json');
/// Read by linux/runner/my_application.cc before anything is drawn.
File graphicsCardFile() =>
    File('${configDir().path}/draw-with-graphics-card');
File trayMenuFile() => File('${configDir().path}/tray-menu');
File libraryFile() => File('${configDir().path}/library.json');
File libraryLockFile() => File('${configDir().path}/library.lock');
File steamSessionFile([Directory? dir]) =>
    File('${(dir ?? configDir()).path}/steam.json');
File steamCacheFile([Directory? dir]) =>
    File('${(dir ?? configDir()).path}/steam-cache.json');
Directory steamDetailsDir() => Directory('${configDir().path}/steam-details');
File steamAccountsFile([Directory? dir]) =>
    File('${(dir ?? configDir()).path}/steam-accounts.json');
File epicAccountsFile([Directory? dir]) =>
    File('${(dir ?? configDir()).path}/epic-accounts.json');
File steamSearchCacheFile() => File('${configDir().path}/steam-search-cache.json');
File savedGamesFile() => File('${configDir().path}/saved-games.json');
File steamRequestsFile() => File('${configDir().path}/steam-requests.json');

File steamInstalledFile() =>
    File('${configDir().path}/steam-installed.json');
/// Read by the desktop when the user signs in.
File autostartFile() {
  final env = Platform.environment;
  final base = configDirForTests?.path ??
      env['XDG_CONFIG_HOME'] ??
      '${env['HOME'] ?? '.'}/.config';
  return File('$base/autostart/dev.noxygalaxy.tintcade.desktop');
}

/// Pictures the user picked for games.
Directory ownArtDir() => Directory('${configDir().path}/art');

/// Games of the stores the user follows, or never wants to see.
File interestsFile() => File('${configDir().path}/interests.json');

/// The order of the wishlist.
File wishOrderFile() => File('${configDir().path}/wish-order.json');

/// The offers on the wishlist that were already told.
File wishSalesFile() => File('${configDir().path}/wish-sales.json');

File trailerVolumeFile() => File('${configDir().path}/trailer-volume');

/// The stores as they were last seen.
Directory storeCacheDir() => Directory('${configDir().path}/store-cache');
Directory artCacheDir() => Directory('${configDir().path}/art-cache');

/// Small pictures that are wanted without the internet as well.
Directory keptArtDir() => Directory('${configDir().path}/art-kept');

/// Where the pictures of people are.
File avatarsFile() => File('${configDir().path}/avatars.json');

Directory tintcadeAppsDir() {
  final env = Platform.environment;
  final home = env['HOME'] ?? env['USERPROFILE'] ?? '.';
  if (Platform.isWindows) {
    final base = env['LOCALAPPDATA'] ?? '$home\\AppData\\Local';
    return Directory('$base\\Tintcade\\Apps');
  }
  if (Platform.isMacOS) {
    return Directory('$home/Library/Application Support/Tintcade/Apps');
  }
  final data = env['XDG_DATA_HOME'] ?? '$home/.local/share';
  return Directory('$data/Tintcade/Apps');
}

Directory aureliaRootDir([Directory? dir]) =>
    Directory('${(dir ?? configDir()).path}/aurelia');

Directory aureliaAccountDir(String accountId, [Directory? dir]) =>
    Directory('${aureliaRootDir(dir).path}/accounts/$accountId');
File shelvesFile() => File('${configDir().path}/collections.json');
