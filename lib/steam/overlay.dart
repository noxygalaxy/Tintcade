part of '../steam.dart';

class SteamOverlayFriend {
  const SteamOverlayFriend({
    required this.id,
    required this.name,
    this.avatar = '',
    this.status = '',
    this.group = false,
  });

  final String id;
  final String name;
  final String avatar;
  final String status;
  final bool group;

  Map<String, dynamic> toJson() => {
    'id': id,
    'name': name,
    'avatar': avatar,
    'status': status,
    'group': group,
  };
}

class SteamOverlayProfile {
  const SteamOverlayProfile({
    required this.id,
    required this.name,
    this.avatar = '',
    this.status = '',
    this.summary = '',
    this.url = '',
  });

  final String id;
  final String name;
  final String avatar;
  final String status;
  final String summary;
  final String url;

  Map<String, dynamic> toJson() => {
    'id': id,
    'name': name,
    'avatar': avatar,
    'status': status,
    'summary': summary,
    'url': url,
  };

  SteamOverlayProfile copyWith({
    String? id,
    String? name,
    String? avatar,
    String? status,
    String? summary,
    String? url,
  }) {
    return SteamOverlayProfile(
      id: id ?? this.id,
      name: name ?? this.name,
      avatar: avatar ?? this.avatar,
      status: status ?? this.status,
      summary: summary ?? this.summary,
      url: url ?? this.url,
    );
  }
}

class SteamOverlayAchievement {
  const SteamOverlayAchievement({
    this.id = '',
    required this.title,
    this.description = '',
    this.unlocked = false,
    this.unlockedAt = 0,
    this.hidden = false,
    this.icon = '',
    this.progress = 0,
    this.goal = 0,
    this.rate,
  });

  final String id;
  final String title;
  final String description;
  final bool unlocked;

  /// Seconds since 1970, or 0 when unknown.
  final int unlockedAt;
  final bool hidden;
  final String icon;

  /// Steps done out of [goal], which is 0 for achievements without steps.
  final int progress;
  final int goal;

  /// How many players have it, in percent.
  final double? rate;

  SteamOverlayAchievement copyWith({
    bool? unlocked,
    double? rate,
  }) => SteamOverlayAchievement(
    id: id,
    title: title,
    description: description,
    unlocked: unlocked ?? this.unlocked,
    unlockedAt: unlockedAt,
    hidden: hidden,
    icon: icon,
    progress: progress,
    goal: goal,
    rate: rate ?? this.rate,
  );

  Map<String, dynamic> toJson() => {
    'title': title,
    'description': description,
    'unlocked': unlocked,
    'unlockedAt': unlockedAt,
    'icon': icon,
    'progress': progress,
    'goal': goal,
    'rate': ?rate,
  };
}

class SteamOverlayGameInfo {
  const SteamOverlayGameInfo({
    required this.appid,
    required this.name,
    this.playtime = '',
    this.achievementsUnlocked = -1,
    this.achievementsTotal = 0,
    this.achievements = const [],
    this.onSteam = true,
    this.lastPlayedAt = 0,
  });

  final int appid;
  final String name;

  /// Whether Steam has news, guides, achievements and so on for it.
  final bool onSteam;

  /// Seconds since 1970, for games whose sessions Steam does not count.
  final int lastPlayedAt;
  final String playtime;
  final int achievementsUnlocked;
  final int achievementsTotal;
  final List<SteamOverlayAchievement> achievements;

  /// The same game with a list that includes its totals.
  SteamOverlayGameInfo withAchievements(List<SteamOverlayAchievement> items) {
    if (items.isEmpty) return this;
    return SteamOverlayGameInfo(
      onSteam: onSteam,
      lastPlayedAt: lastPlayedAt,
      appid: appid,
      name: name,
      playtime: playtime,
      achievementsUnlocked: items.where((item) => item.unlocked).length,
      achievementsTotal: items.length,
      achievements: items,
    );
  }

  Map<String, dynamic> toJson() {
    final next = nextAchievement(achievements);
    return {
      'appid': appid,
      'steam': onSteam,
      'name': name,
      'playtime': playtime,
      'achUnlocked': achievementsUnlocked,
      'achTotal': achievementsTotal,
      'achievements': [for (final item in achievements) item.toJson()],
      'next': next == null ? -1 : achievements.indexOf(next),
    };
  }
}

class SteamOverlaySnapshot {
  const SteamOverlaySnapshot({
    required this.game,
    required this.user,
    required this.friends,
    required this.groups,
    required this.shortcut,
    required this.social,
    this.local = const {},
  });

  final SteamOverlayGameInfo game;
  final SteamOverlayProfile user;
  final List<SteamOverlayFriend> friends;
  final List<SteamOverlayFriend> groups;
  final String shortcut;
  final SteamLocalSocial social;

  /// Everything else that is read from files, see [readOverlayLocalData].
  final Map<String, dynamic> local;

  Map<String, dynamic> toJson() => {
    ...local,
    if (game.lastPlayedAt > 0)
      'lastSession': overlayLastSession(game.lastPlayedAt, DateTime.now()),
    'appid': game.appid,
    'game': game.toJson(),
    'user': user.toJson(),
    'friends': [
      for (final friend in [...friends, ...groups]) friend.toJson(),
    ],
    'shortcut': shortcut,
  };
}

class SteamLocalSocial {
  const SteamLocalSocial({
    required this.user,
    required this.friends,
    required this.groups,
    this.historyPath = '',
  });

  final SteamOverlayProfile user;
  final List<SteamOverlayFriend> friends;
  final List<SteamOverlayFriend> groups;
  final String historyPath;

  SteamOverlayFriend? find(String id) {
    for (final friend in [...friends, ...groups]) {
      if (friend.id == id) return friend;
    }
    return null;
  }
}

/// Small text VDF parser for Steam's local configuration files.
Map<String, dynamic> parseSteamVdf(String text) {
  final tokens = <String>[];
  for (final line in const LineSplitter().convert(text)) {
    for (final token in _vdfTokens(line)) {
      tokens.add(token.value);
    }
  }
  var index = 0;
  Map<String, dynamic> parseBlock() {
    final map = <String, dynamic>{};
    while (index < tokens.length) {
      final key = tokens[index++];
      if (key == '}') break;
      if (key == '{' || index >= tokens.length) continue;
      final value = tokens[index++];
      if (value == '{') {
        map[key] = parseBlock();
      } else {
        map[key] = value;
      }
    }
    return map;
  }

  return parseBlock();
}

const _steamId64Base = 76561197960265728;

String? steamId64FromAccountId(String accountId) {
  final value = BigInt.tryParse(accountId);
  final base = BigInt.from(_steamId64Base);
  if (value == null || value <= BigInt.zero || value >= (BigInt.one << 32)) {
    return null;
  }
  return (base + value).toString();
}

String? steamAccountIdFromId64(String id) {
  final value = BigInt.tryParse(id);
  final base = BigInt.from(_steamId64Base);
  if (value == null || value < base || value >= base + (BigInt.one << 32)) {
    return null;
  }
  return (value - base).toString();
}

String steamAvatarUrl(String hash, {String size = 'medium'}) {
  final clean = hash.trim();
  if (!isSteamAssetHash(clean)) return '';
  return 'https://avatars.steamstatic.com/${clean}_$size.jpg';
}

String? _nonEmpty(Object? value) {
  if (value is! String) return null;
  final text = value.trim();
  return text.isEmpty ? null : text;
}

/// The account Steam last signed in to. Several people can share one Steam root,
/// so nothing in `userdata` may be read without knowing whose it is.
({String? id, String? accountId, String? name, String? login})
    activeSteamLocalAccount(
  String root,
) {
  Map<String, dynamic>? users;
  try {
    final file = File('$root/config/loginusers.vdf');
    if (file.existsSync()) {
      final parsed = parseSteamVdf(file.readAsStringSync());
      final raw = parsed['users'];
      if (raw is Map) users = Map<String, dynamic>.from(raw);
    }
  } catch (_) {}

  String? activeId;
  String? activeAccountId;
  String? activeName;
  String? activeLogin;
  if (users != null) {
    var bestTimestamp = -1;
    for (final entry in users.entries) {
      final id = entry.key;
      final map = entry.value is Map
          ? Map<String, dynamic>.from(entry.value as Map)
          : <String, dynamic>{};
      final accountId = steamAccountIdFromId64(id);
      if (accountId == null) continue;
      final timestamp =
          int.tryParse(_nonEmpty(map['timestamp'] ?? map['Timestamp']) ?? '') ??
          0;
      final autoLogin = map['AutoLogin'] == '1';
      final userdata = Directory('$root/userdata/$accountId/config');
      final hasLocal = File('${userdata.path}/localconfig.vdf').existsSync();
      final score =
          timestamp + (autoLogin ? 1 : 0) + (hasLocal ? 1000000000000 : 0);
      if (score > bestTimestamp) {
        bestTimestamp = score;
        activeId = id;
        activeAccountId = accountId;
        activeName = _nonEmpty(map['PersonaName']);
        activeLogin = _nonEmpty(map['AccountName']);
      }
    }
  }
  if (activeAccountId == null) {
    try {
      final userdata = Directory('$root/userdata');
      if (userdata.existsSync()) {
        DateTime? best;
        for (final entry in userdata.listSync(followLinks: false)) {
          if (entry is! Directory) continue;
          final accountId = entry.path.split(Platform.pathSeparator).last;
          final parsedId = steamId64FromAccountId(accountId);
          final config = File('${entry.path}/config/localconfig.vdf');
          if (parsedId == null || !config.existsSync()) continue;
          final modified = config.statSync().modified;
          if (best == null || modified.isAfter(best)) {
            best = modified;
            activeId = parsedId;
            activeAccountId = accountId;
          }
        }
      }
    } catch (_) {}
  }
  return (
    id: activeId,
    accountId: activeAccountId,
    name: activeName,
    login: activeLogin,
  );
}

/// Reads the active Steam account and cached friends list from a Steam root.
///
/// Steam keeps the friends roster in `userdata/<account>/config/localconfig.vdf`
/// and the currently selected account in `config/loginusers.vdf`, so no
/// network request or Steam API login is required to populate the overlay.
SteamLocalSocial readSteamLocalSocial(String root) {
  final active = activeSteamLocalAccount(root);
  final activeId = active.id;
  final activeAccountId = active.accountId;
  var activeName = active.name;

  Map<String, dynamic> friendsBlock = {};
  if (activeAccountId != null) {
    try {
      final file = File(
        '$root/userdata/$activeAccountId/config/localconfig.vdf',
      );
      if (file.existsSync()) {
        final parsed = parseSteamVdf(file.readAsStringSync());
        final store = parsed['UserLocalConfigStore'];
        if (store is Map && store['friends'] is Map) {
          friendsBlock = Map<String, dynamic>.from(store['friends'] as Map);
        }
      }
    } catch (_) {}
  }

  String ownAvatar = '';
  final ownEntry = activeAccountId == null
      ? null
      : friendsBlock[activeAccountId];
  if (ownEntry is Map) {
    ownAvatar = steamAvatarUrl(
      (ownEntry['avatar'] ?? '').toString(),
      size: 'full',
    );
  }
  final personaName = _nonEmpty(friendsBlock['PersonaName']) ?? activeName;
  activeName = personaName ?? activeName;
  if (activeName == null && ownEntry is Map) {
    activeName =
        _nonEmpty(ownEntry['name']) ??
        _nonEmpty(
          ownEntry['NameHistory'] is Map
              ? (ownEntry['NameHistory'] as Map)['0']
              : null,
        );
  }
  if (activeName == null || activeName.isEmpty) activeName = 'Steam';

  final friends = <SteamOverlayFriend>[];
  final groups = <SteamOverlayFriend>[];
  for (final entry in friendsBlock.entries) {
    final key = entry.key;
    if (!RegExp(r'^\d+$').hasMatch(key) || entry.value is! Map) continue;
    if (key == activeAccountId) continue;
    final map = Map<String, dynamic>.from(entry.value as Map);
    var name = _nonEmpty(map['name']);
    if (name == null) {
      final history = map['NameHistory'];
      if (history is Map) name = _nonEmpty(history['0']);
    }
    name ??= _nonEmpty(map['tag']) ?? key;
    final avatar = steamAvatarUrl((map['avatar'] ?? '').toString());
    final isGroup = key.length > 10;
    if (isGroup) {
      groups.add(
        SteamOverlayFriend(id: key, name: name, avatar: avatar, group: true),
      );
      continue;
    }
    final id64 = steamId64FromAccountId(key);
    if (id64 == null) continue;
    friends.add(SteamOverlayFriend(id: id64, name: name, avatar: avatar));
  }
  friends.sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));
  groups.sort((a, b) => a.name.toLowerCase().compareTo(b.name.toLowerCase()));

  var history = '';
  if (activeAccountId != null) {
    final candidate = '$root/config/htmlcache/Default/History';
    if (File(candidate).existsSync()) history = candidate;
  }

  final user = SteamOverlayProfile(
    id: activeId ?? '',
    name: activeName,
    avatar: ownAvatar,
    status: activeId == null ? 'No Steam account found' : 'Steam',
    url: activeId == null ? '' : steamProfileUrl(activeId),
  );
  return SteamLocalSocial(
    user: user,
    friends: friends,
    groups: groups,
    historyPath: history,
  );
}

String steamProfileUrl(String id) {
  final clean = id.trim();
  if (RegExp(r'^\d{17}$').hasMatch(clean)) {
    return 'https://steamcommunity.com/profiles/$clean';
  }
  if (RegExp(r'^[A-Za-z0-9_-]+$').hasMatch(clean)) {
    return 'https://steamcommunity.com/id/$clean';
  }
  return '';
}

String steamGroupUrl(String id) {
  final clean = id.trim();
  if (!RegExp(r'^\d{5,20}$').hasMatch(clean)) return '';
  return 'https://steamcommunity.com/gid/$clean';
}

/// Normalizes a Steam ID, vanity name or community profile URL.
String normalizeSteamProfileTarget(String target) {
  final value = target.trim();
  if (value.isEmpty) return '';
  final profile = RegExp(r'steamcommunity\.com/profiles/(\d{17})')
      .firstMatch(value);
  if (profile != null) return profile.group(1)!;
  final vanity = RegExp(r'steamcommunity\.com/id/([A-Za-z0-9_-]+)')
      .firstMatch(value);
  if (vanity != null) return vanity.group(1)!;
  if (RegExp(r'^\d{17}$').hasMatch(value)) return value;
  final url = Uri.tryParse(value);
  if (url != null && url.hasScheme) return '';
  if (RegExp(r'^[A-Za-z0-9_-]{1,64}$').hasMatch(value)) return value;
  return '';
}

/// Steam puts HTML inside its profile XML, e.g. `In-Game<br/>Dota 2`.
String? _plainText(String? html, {String lineBreak = '\n'}) {
  if (html == null) return null;
  final text = html
      .replaceAll(RegExp(r'<br\s*/?>', caseSensitive: false), '\n')
      .replaceAll(RegExp(r'<[^>]*>'), '');
  return _nonEmpty(
    xmlUnescape(text)
        .split('\n')
        .map((line) => line.trim())
        .where((line) => line.isNotEmpty)
        .join(lineBreak),
  );
}

SteamOverlayProfile? parseSteamProfileXml(String identifier, String xml) {
  final name = _nonEmpty(tagValue(xml, 'steamID'));
  final state =
      _plainText(tagValue(xml, 'stateMessage'), lineBreak: ' · ') ??
      _nonEmpty(tagValue(xml, 'privacyState'));
  final avatar =
      _nonEmpty(tagValue(xml, 'avatarFull')) ??
      _nonEmpty(tagValue(xml, 'avatarMedium')) ??
      '';
  final summary = _plainText(tagValue(xml, 'summary')) ?? '';
  final realName = _nonEmpty(tagValue(xml, 'realname')) ?? '';
  if (name == null && avatar.isEmpty && state == null) return null;
  final id = normalizeSteamProfileTarget(identifier);
  final url = steamProfileUrl(id.isEmpty ? identifier : id);
  return SteamOverlayProfile(
    id: id.isEmpty ? identifier : id,
    name: name ?? (realName.isNotEmpty ? realName : 'Steam profile'),
    avatar: avatar,
    status: state ?? 'Steam',
    summary: [
      if (realName.isNotEmpty) realName,
      if (summary.isNotEmpty) summary,
    ].join('\n'),
    url: url,
  );
}

/// Fetches a public Steam community profile, falling back to cached local data.
Future<SteamOverlayProfile> fetchSteamOverlayProfile(
  String target, {
  SteamOverlayProfile? fallback,
}) async {
  final normalized = normalizeSteamProfileTarget(target);
  if (normalized.isEmpty) {
    return fallback ?? const SteamOverlayProfile(id: '', name: 'Steam profile');
  }
  final url = steamProfileUrl(normalized);
  if (url.isEmpty) {
    return fallback ?? SteamOverlayProfile(id: normalized, name: normalized);
  }
  try {
    final xml = await _httpGet(
      '$url/?xml=1&l=english',
      timeout: const Duration(seconds: 7),
    );
    final parsed = parseSteamProfileXml(normalized, xml);
    if (parsed != null) {
      return parsed.copyWith(
        avatar: parsed.avatar.isNotEmpty
            ? parsed.avatar
            : (fallback?.avatar ?? ''),
        summary: parsed.summary.isNotEmpty
            ? parsed.summary
            : (fallback?.summary ?? ''),
      );
    }
  } catch (_) {}
  if (fallback != null) {
    return fallback.copyWith(
      id: fallback.id.isEmpty ? normalized : fallback.id,
      url: fallback.url.isEmpty ? url : fallback.url,
    );
  }
  return SteamOverlayProfile(
    id: normalized,
    name: normalized,
    url: url,
    status: 'Steam',
  );
}

/// Reads the overlay shortcut configured in Steam's local VDF files.
String resolveSteamOverlayShortcut(String root) {
  var shortcut = '<Shift>Tab';
  try {
    final config = findSteamLocalConfig(root);
    if (config == null) return shortcut;
    final shared = File(
      '${config.parent.parent.path}/7/remote/sharedconfig.vdf',
    );
    final pattern = RegExp(
      r'"InGameOverlayShortcutKey"\s*"([^"]+)"',
      caseSensitive: false,
    );
    String? raw;
    final match = pattern.firstMatch(config.readAsStringSync());
    if (match != null) {
      raw = match.group(1);
    } else if (shared.existsSync()) {
      raw = pattern.firstMatch(shared.readAsStringSync())?.group(1);
    }
    if (raw != null) shortcut = parseSteamShortcut(raw) ?? shortcut;
  } catch (_) {}
  return shortcut;
}

/// Parses the Steam overlay's `InGameOverlayShortcutKey` representation.
String? parseSteamShortcut(String raw) {
  final keys = raw
      .toLowerCase()
      .split('+')
      .map((part) => part.trim())
      .where((part) => part.isNotEmpty)
      .toList();
  if (keys.length < 2) return null;
  final key = keys.removeLast();
  const modifiers = {
    'ctrl': 'Control',
    'control': 'Control',
    'shift': 'Shift',
    'alt': 'Alt',
    'super': 'Super',
    'meta': 'Super',
  };
  if (keys.any((part) => !modifiers.containsKey(part))) return null;
  final keyName = key == 'tab'
      ? 'Tab'
      : key.length == 1
      ? key.toUpperCase()
      : key[0].toUpperCase() + key.substring(1);
  return '${keys.map((part) => '<${modifiers[part]}>').join()}$keyName';
}

SteamOverlayGameInfo _overlayGameInfo(
  int appid,
  String root,
  SteamOverlayGameInfo? info,
) {
  if (info != null) return info;
  var name = 'Steam game';
  try {
    final cache = File(steamCacheFile().path);
    if (cache.existsSync()) {
      final raw = jsonDecode(cache.readAsStringSync());
      final games = raw is Map ? raw['games'] : null;
      if (games is List) {
        for (final item in games) {
          if (item is Map && item['appid'] == appid) {
            final candidate = _nonEmpty(item['name']);
            if (candidate != null) {
              name = candidate;
              break;
            }
          }
        }
      }
    }
  } catch (_) {}
  if (name == 'Steam game') {
    for (final installed in scanInstalledSteamGames()) {
      if (installed.appid == appid) {
        name = installed.name;
        break;
      }
    }
  }
  final achievements = <SteamOverlayAchievement>[];
  var unlocked = -1;
  var total = 0;
  try {
    final cache = File(steamCacheFile().path);
    if (cache.existsSync()) {
      final raw = jsonDecode(cache.readAsStringSync());
      final details = raw is Map ? raw['details'] : null;
      if (details is Map && details['$appid'] is Map) {
        final gameDetails = (details['$appid'] as Map)['details'];
        if (gameDetails is Map) {
          final items = gameDetails['achievementItems'];
          if (items is List) {
            for (final item in items.whereType<Map>()) {
              final title = _nonEmpty(item['title']) ?? '';
              if (title.isEmpty) continue;
              final isUnlocked = item['unlocked'] == true;
              if (unlocked < 0) unlocked = 0;
              if (isUnlocked) unlocked++;
              achievements.add(
                SteamOverlayAchievement(
                  title: title,
                  description: _nonEmpty(item['description']) ?? '',
                  unlocked: isUnlocked,
                  icon: _nonEmpty(item['icon']) ?? '',
                ),
              );
            }
            total = achievements.length;
          }
        }
      }
    }
  } catch (_) {}
  return SteamOverlayGameInfo(
    appid: appid,
    name: name,
    achievementsUnlocked: unlocked,
    achievementsTotal: total,
    achievements: achievements,
  );
}

/// Playtime, screenshots and notes of a game, for the account Steam uses.
Map<String, dynamic> readOverlayLocalData(
  String root,
  int appid, {
  OverlayStore? store,
}) {
  final account = activeSteamLocalAccount(root).accountId;
  final local = <String, dynamic>{
    if (store != null) 'state': store.readState(),
    if (store != null)
      'notes': [
        for (final note in store.readNotes(appid))
          {'id': note.id, 'text': note.text},
      ],
  };
  if (account == null) return local;
  try {
    final played = parseSteamPlayed(
      File('$root/userdata/$account/config/localconfig.vdf').readAsStringSync(),
    )[appid];
    if (played != null) {
      if (played.minutes > 0) {
        local['played'] = tr('${overlayDuration(played.minutes)} played');
      }
      final last = played.lastPlayedAt;
      if (last != null) {
        local['lastSession'] = tr(overlayLastSession(last, DateTime.now()));
      }
    }
  } on Exception {
    // Steam has not saved anything for this account yet.
  }
  local['screenshots'] = [
    for (final shot in readSteamScreenshots(root, account, appid))
      {
        'path': shot.path,
        'thumbnail': shot.thumbnail,
        'created': shot.created,
      },
  ];
  try {
    local['steamNotes'] = [
      for (final note in parseSteamNotes(
        // Steam stores the notes of every game under its Notes app.
        File(
          '$root/userdata/$account/2371090/remote/notes_$appid',
        ).readAsStringSync(),
      ))
        {'title': note.title, 'text': note.text},
    ];
  } on Exception {
    // This game has none.
  }
  return local;
}

Future<SteamOverlaySnapshot> buildSteamOverlaySnapshot({
  required String root,
  int appid = 0,
  SteamOverlayGameInfo? gameInfo,
  String shortcut = '<Shift>Tab',
  OverlayStore? store,
  SteamLocalSocial? social,
}) async {
  social ??= await steamLocalSocialIn(root);
  var game = _overlayGameInfo(appid, root, gameInfo);
  final account = activeSteamLocalAccount(root).accountId;
  if (account != null) {
    game = game.withAchievements(
      mergeAchievements(
        readLocalAchievements(root, account, appid),
        game.achievements,
      ),
    );
  }
  var shortcutLabel = shortcut
      .replaceAll('<Shift>', 'Shift + ')
      .replaceAll('<Control>', 'Ctrl + ')
      .replaceAll('<Alt>', 'Alt + ')
      .replaceAll('<Super>', 'Super + ');
  if (shortcutLabel.isEmpty) shortcutLabel = 'Shift + Tab';
  return SteamOverlaySnapshot(
    game: game,
    user: social.user,
    friends: social.friends,
    groups: social.groups,
    shortcut: shortcutLabel,
    social: social,
    local: readOverlayLocalData(root, appid, store: store),
  );
}

/// A shortcut chosen in the overlay itself, which goes before Steam's.
String? savedOverlayShortcut(Map<String, dynamic> state) {
  final value = state['shortcut'];
  return value is String &&
          RegExp(r'^(<(Shift|Control|Alt|Super)>)+\w+$').hasMatch(value)
      ? value
      : null;
}

void logOverlay(String message) {
  try {
    final file = File(
      '${Platform.environment['HOME'] ?? '/tmp'}/.cache/tintcade/overlay.log',
    );
    file.parent.createSync(recursive: true);
    if (file.existsSync() && file.lengthSync() > 256 * 1024) {
      file.writeAsStringSync('');
    }
    file.writeAsStringSync(
      '${DateTime.now().toIso8601String()} $message\n',
      mode: FileMode.append,
      flush: true,
    );
  } catch (_) {}
}

String? _overlayExecutable() {
  final bundle = File(Platform.resolvedExecutable).parent.path;
  final path = '$bundle/libexec/tintcade-game-overlay';
  return File(path).existsSync() ? path : null;
}

/// Removes steamwebhelper from a running Steam, or lets Steam start it again.
/// Does nothing when Steam is closed or it already is that way.
Future<void> setSteamWebHelperRunning(bool running) async {
  final executable = Platform.isLinux ? _overlayExecutable() : null;
  if (executable == null) return;
  try {
    await Process.run(executable, ['--steam-browser', running ? 'on' : 'off']);
  } catch (error) {
    logOverlay('could not switch Steam Web Helper: $error');
  }
}

/// To be called right before starting Steam: its browser then only runs for the
/// seconds Steam needs it to log in.
Future<void> removeSteamWebHelperAfterStart() async {
  final executable = Platform.isLinux ? _overlayExecutable() : null;
  if (executable == null) return;
  try {
    // Watches the start, and ends by itself.
    await Process.start(
      executable,
      ['--steam-browser', 'off-after-start'],
      mode: ProcessStartMode.detached,
    );
  } catch (error) {
    logOverlay('could not remove Steam Web Helper: $error');
  }
}

/// What the titles of Steam's news and of messages from Steam Support start
/// with, in the language Steam runs in.
Future<List<String>> steamNoticeTitles(String root, {File? registry}) async {
  final languages = {'english'};
  try {
    final text = await (registry ?? steamRegistryFile()).readAsString();
    for (final match in RegExp(r'"language"\s+"([a-z]+)"').allMatches(text)) {
      languages.add(match[1]!);
    }
  } catch (_) {}
  final titles = {'Steam - News', 'Support Message'};
  Future<void> find(String path, RegExp pattern) async {
    try {
      final text = utf8.decode(
        await File('$root/$path').readAsBytes(),
        allowMalformed: true,
      );
      final title = pattern.firstMatch(text)?[1]?.replaceAllMapped(
        RegExp(r'\\(?:x([0-9A-Fa-f]{2})|u([0-9A-Fa-f]{4}))'),
        (match) =>
            String.fromCharCode(int.parse(match[1] ?? match[2]!, radix: 16)),
      );
      if (title != null && title.trim().length > 3) titles.add(title.trim());
    } catch (_) {}
  }

  for (final language in languages) {
    await find(
      'public/steamui_$language.txt',
      RegExp(r'"Steam_UpdateNews_Title"\s+"([^"]+)"'),
    );
    await find(
      'steamui/localization/steamui_$language-json.js',
      RegExp(r'"SteamUI_Dialog_SupportMessage_Title":"([^"]+)"'),
    );
  }
  return titles.toList();
}

/// To be called right before Steam's browser comes back for a moment: news and
/// messages from Steam Support then open minimized instead of over the game.
/// Ends by itself when the browser is gone again.
Future<void> minimizeSteamNotices(String root) async {
  final executable = Platform.isLinux ? _overlayExecutable() : null;
  if (executable == null) return;
  try {
    final process = await Process.start(executable, [
      '--minimize-steam-windows',
      ...await steamNoticeTitles(root),
    ]);
    process.stdout.drain<void>().ignore();
    process.stderr
        .transform(const Utf8Decoder(allowMalformed: true))
        .transform(const LineSplitter())
        .listen(logOverlay, onError: (_) {});
  } catch (error) {
    logOverlay('could not watch Steam\'s windows: $error');
  }
}

/// Puts the overlay over a game that is being started, until it exits.
Future<GameProcess> _withOverlay(
  Future<GameProcess> starting, {
  required int appid,
  required String root,
  SteamOverlayGameInfo? gameInfo,
  bool webHelperOff = false,
  bool chatAsGame = false,
}) async {
  // It may fail while the overlay is still starting; it is awaited below.
  starting.ignore();
  SteamOverlaySession? overlay;
  try {
    overlay = await SteamOverlaySession.start(
      appid: appid,
      root: root,
      gameInfo: gameInfo,
      webHelperOff: webHelperOff,
      chatAsGame: chatAsGame,
    );
  } catch (error) {
    logOverlay('could not attach overlay: $error');
  }
  final GameProcess game;
  try {
    game = await starting;
  } catch (_) {
    await overlay?.close();
    rethrow;
  }
  if (overlay != null) {
    overlay._gameProcess = game;
    unawaited(overlay.run(game.exited.catchError((_) {})));
  }
  return game;
}

/// Starts a game that is not on Steam with the overlay. [start] has to give the
/// game this environment: the overlay recognises its windows by it.
Future<GameProcess> playWithOverlay(
  SteamOverlayGameInfo info,
  Future<GameProcess> Function(Map<String, String> environment) start,
) async {
  final starting = start({'TINTCADE_GAME_ID': '${info.appid}'});
  starting.ignore();
  final config = await loadConfig();
  return _withOverlay(
    starting,
    appid: info.appid,
    // Without Steam there only are no friends.
    root: await _currentSteamRoot() ?? '',
    gameInfo: info,
    webHelperOff: config.startup.steamWebHelperOff,
  );
}

/// Owns the `tintcade-game-overlay` helper while a game is running.
class SteamOverlaySession {
  SteamOverlaySession._(
    this._executable,
    this._process,
    this._snapshot, {
    required this._root,
    required this._store,
    required this._webHelperOff,
  }) : _game = _snapshot.game;

  final String _executable;
  final Process _process;
  final SteamOverlaySnapshot _snapshot;
  GameProcess? _gameProcess;
  final String _root;
  final OverlayStore _store;
  final bool _webHelperOff;
  SteamOverlayGameInfo _game;
  Timer? _statsTimer;
  DateTime? _statsModified;
  final Set<String> _pendingLoads = {};
  final Map<String, OverlayPage> _news = {};
  Map<String, double> _rates = const {};
  DateTime? _presenceAt;
  SteamChat? _chat;
  late final _liveChat = LiveSteamChat(
    _snapshot.user.id,
    (number, friend, text) => _send({
      'type': 'steam_chat',
      'number': number,
      'id': friend,
      'text': text,
    }),
  );
  String _chatWith = '';
  List<SteamChatLine>? _chatLines;
  Timer? _chatTimer;
  bool _chatBusy = false;
  bool _chatAgain = false;
  Timer? _messagesTimer;
  bool _messagesBusy = false;

  /// Only what is sent while playing is news.
  final _started = DateTime.now().millisecondsSinceEpoch ~/ 1000;
  final Map<String, int> _lastMessages = {};
  List<Map<String, dynamic>> _presence = const [];

  /// Answered just now, though Steam may still list them.
  final _answered = <String>{};

  /// From the running Steam, which is better than [_presence].
  SteamPeople? _people;
  Map<String, dynamic>? _peopleData;
  StreamSubscription<String>? _stdout;
  StreamSubscription<String>? _stderr;
  final Set<String> _pendingProfileRequests = {};

  /// The profile that was sent last.
  ({String id, Map<String, dynamic>? page})? _profilePage;
  final Completer<void> _closed = Completer<void>();
  bool _closing = false;
  bool _opened = false;

  SteamOverlaySnapshot get snapshot => _snapshot;

  /// The game being played, while Steam can invite to it.
  static SteamOverlaySession? _playing;

  static bool toggleQuickMenu({bool settings = false}) {
    final playing = _playing;
    if (playing == null || playing._closing) return false;
    playing._send({'type': 'quick', 'settings': settings});
    return true;
  }

  static final _recording = ValueNotifier<bool?>(null);

  static ValueListenable<bool?> get recording => _recording;

  static void record(bool on) => _playing?._send({'type': 'record', 'on': on});

  bool? _records;

  /// Whether friends can be invited to the running game.
  static bool get canInvite => _playing?._liveChat.inviting ?? false;

  /// Invites [friend] to the running game and says how that went.
  static Future<String> inviteToGame(String friend) async {
    final playing = _playing;
    if (playing == null) return 'No game is running.';
    return playing._inviteFriend(friend);
  }

  static Future<SteamOverlaySession?> start({
    required int appid,
    required String root,
    String? shortcut,
    SteamOverlayGameInfo? gameInfo,
    bool webHelperOff = false,
    bool chatAsGame = false,
  }) async {
    if (!Platform.isLinux) return null;
    final display = Platform.environment['DISPLAY'];
    if (display == null || display.isEmpty) return null;
    final executable = _overlayExecutable();
    if (executable == null) return null;
    final social = await steamLocalSocialIn(root);
    final store = OverlayStore();
    final resolvedShortcut =
        shortcut ??
        savedOverlayShortcut(store.readState()) ??
        resolveSteamOverlayShortcut(root);
    final snapshot = await buildSteamOverlaySnapshot(
      root: root,
      appid: appid,
      gameInfo: gameInfo,
      shortcut: resolvedShortcut,
      store: store,
      social: social,
    );
    try {
      final process = await GameMode.start(
        executable,
        [
          '$appid',
          resolvedShortcut,
          social.historyPath,
          root,
        ],
        environment: {
          if (steamSession) 'LD_PRELOAD': '',
          if (webHelperOff) 'TINTCADE_STEAM_BROWSER': 'off',
          if (webHelperOff && chatAsGame) 'TINTCADE_STEAM_CHAT_APP': '$appid',
        },
      );
      final session = SteamOverlaySession._(
        executable,
        process,
        snapshot,
        root: root,
        store: store,
        webHelperOff: webHelperOff,
      );
      session._listen();
      session._watchAchievements();
      // Before the panels, so that what is taken out is never made.
      await css.load();
      session._sendStyle();
      css.addListener(session._sendStyle);
      session._sendWords();
      css.addListener(session._sendWords);
      session._send({
        'type': 'init',
        // Otherwise chats open in Steam.
        'snapshot': {
          ...snapshot.toJson(),
          'chat': webHelperOff,
          'assistant': assistantTarget((await loadConfig()).assistant)?.name ?? '',
        },
      });
      return session;
    } catch (error) {
      logOverlay('could not start overlay: $error');
      return null;
    }
  }

  /// The user's style sheet, as far as it is about the overlay.
  void _sendStyle() {
    final sheet = css.sheet;
    final plain = sheet.isEmpty && overlayPalette.isEmpty;
    if (!_styled && plain) return;
    _styled = !plain;
    final hadFriends = _friendsShown;
    _friendsShown = !sheet.overlayHidden.contains('#friends');
    if (_friendsShown && !hadFriends) unawaited(_checkMessages());
    if (!_friendsShown) _openChat('');
    _send({
      'type': 'style',
      'css': overlayStyle(sheet),
      'colors': {
        for (final MapEntry(:key, :value) in overlayPalette.entries)
          key: value.toARGB32() & 0xffffff,
        for (final MapEntry(:key, :value) in sheet.overlayVariables.entries)
          if (cssColor(value) case final color?)
            key: color.toARGB32() & 0xffffff,
      },
      // Large corners stand for all of them.
      if (cssLength(sheet.overlayVariables['radius-l']) case final radius?)
        'corners': radius / 16,
      'hidden': sheet.overlayHidden,
    });
  }

  String _spoken = 'en';

  /// The overlay's texts, when they are not English. Also called when the
  /// language of the app changes.
  void _sendWords() {
    if (words.language == _spoken) return;
    _spoken = words.language;
    _send({'type': 'words', 'language': _spoken, 'texts': words.overlay});
  }

  bool _styled = false;

  /// Without friends in the overlay nothing asks for their messages either.
  bool _friendsShown = true;

  void _listen() {
    // Writing to a helper that already exited fails asynchronously.
    unawaited(_process.stdin.done.then<void>((_) {}, onError: (_) {}));
    _stdout = _process.stdout
        .transform(const Utf8Decoder(allowMalformed: true))
        .transform(const LineSplitter())
        .listen(_onOverlayLine, onError: (_) {}, onDone: _markClosed);
    _stderr = _process.stderr
        .transform(const Utf8Decoder(allowMalformed: true))
        .transform(const LineSplitter())
        .listen((line) {
          if (line.trim().isNotEmpty) logOverlay('overlay: $line');
        }, onError: (_) {});
    unawaited(
      _process.exitCode.then((code) {
        _markClosed();
        // It pauses Steam's browser while playing. If it crashed it could not
        // wake it up again.
        if (code != 0) unawaited(_resumeSteam());
      }),
    );
  }

  Future<void> _resumeSteam() async {
    try {
      await Process.run(_executable, const ['--resume-steam']);
    } catch (error) {
      logOverlay('could not resume Steam: $error');
    }
  }

  void _markClosed() {
    if (!_closed.isCompleted) _closed.complete();
  }

  void _send(Map<String, dynamic> message) {
    if (_closing) return;
    try {
      _process.stdin.writeln(jsonEncode(overlayMessage(message)));
    } catch (error) {
      logOverlay('could not write to overlay: $error');
    }
  }

  void _onOverlayLine(String line) {
    final trimmed = line.trim();
    if (!trimmed.startsWith('{')) {
      if (trimmed.isNotEmpty) logOverlay('overlay: $trimmed');
      return;
    }
    dynamic raw;
    try {
      raw = jsonDecode(trimmed);
    } catch (_) {
      return;
    }
    if (raw is! Map) return;
    final type = raw['type'];
    if (type == 'action') {
      final action = raw['action'];
      if (action == 'close_game') {
        unawaited(_closeGame());
      } else if (action == 'recorded') {
        unawaited(notifyDesktop('${raw['title']}', '${raw['text']}'));
      } else if (action == 'recording') {
        _records = raw['on'] == '1';
        if (_playing == this) _recording.value = _records;
      } else if (action == 'request_profile') {
        final id = raw['id']?.toString() ?? '';
        if (id.isNotEmpty) unawaited(_sendProfile(id));
      } else if (action == 'open_url') {
        final url = raw['url']?.toString() ?? '';
        if (url.isNotEmpty) unawaited(_openUrl(url));
      } else if (action == 'load') {
        unawaited(_load('${raw['what']}', raw['arg']?.toString() ?? ''));
      } else if (action == 'open_steam') {
        unawaited(_openSteam('${raw['what']}', raw['arg']?.toString() ?? ''));
      } else if (action == 'chat') {
        _openChat(raw['id']?.toString() ?? '');
      } else if (action == 'chat_send') {
        final text = raw['text']?.toString().trim() ?? '';
        if (text.isNotEmpty) {
          unawaited(_sendChat(raw['id']?.toString() ?? '', text));
        }
      } else if (action == 'comment_send') {
        final text = raw['text']?.toString().trim() ?? '';
        if (text.isNotEmpty) {
          unawaited(_changeComments(raw['id']?.toString() ?? '', text: text));
        }
      } else if (action == 'comment_delete') {
        final gid = raw['gid']?.toString() ?? '';
        if (gid.isNotEmpty) {
          unawaited(_changeComments(raw['id']?.toString() ?? '', gid: gid));
        }
      } else if (action == 'join') {
        unawaited(_join(
          raw['id']?.toString() ?? '',
          raw['invite']?.toString() ?? '',
        ));
      } else if (action == 'invite_ignore') {
        _invites.remove(raw['id']?.toString());
        unawaited(_sendInvites());
      } else if (action == 'friend_add' || action == 'friend_ignore') {
        unawaited(_answerFriend(
          raw['id']?.toString() ?? '',
          add: action == 'friend_add',
        ));
      } else if (action == 'join_friend') {
        unawaited(_joinFriend(raw['id']?.toString() ?? ''));
      } else if (action == 'invite') {
        unawaited(_invite(raw['id']?.toString() ?? ''));
      } else if (action == 'stickers') {
        unawaited(_sendStickers());
      } else if (action == 'ask') {
        unawaited(_ask(
          raw['text']?.toString().trim() ?? '',
          raw['picture']?.toString() ?? '',
        ));
      } else if (action == 'ask_clear') {
        _assistant.clear();
      } else if (action == 'own_state') {
        final state = int.tryParse('${raw['state']}');
        if (steamOwnStates.containsKey(state)) unawaited(_setOwnState(state!));
      } else if (action == 'steam_chat') {
        _onSteamChat(
          '${raw['event']}',
          raw['id']?.toString() ?? '',
          raw['text']?.toString() ?? '',
        );
      } else if (action == 'save_state') {
        if (raw['state'] is Map) {
          unawaited(_store.writeState(_asMap(raw['state'])));
        }
      } else if (action == 'save_note') {
        final text = raw['text'];
        if (text is String) {
          unawaited(
            _store.writeNote(
              _game.appid,
              text,
              id: raw['id']?.toString() ?? '',
            ),
          );
        }
      } else if (action == 'closed') {
        _opened = false;
      } else if (action == 'opened') {
        _opened = true;
        _sendLocal();
        unawaited(_sendAssistant());
        unawaited(_refreshChat());
        unawaited(_checkMessages());
      }
    } else if (type == 'log') {
      final message = raw['message']?.toString() ?? '';
      if (message.isNotEmpty) logOverlay('overlay: $message');
    }
  }

  Future<void> _closeGame() async {
    try {
      await _gameProcess?.close();
    } catch (error) {
      _send({'type': 'toast', 'message': errorText(error)});
    }
  }

  Future<void> _openUrl(String url) async {
    final uri = Uri.tryParse(url);
    if (uri == null ||
        !(uri.scheme == 'http' || uri.scheme == 'https') ||
        uri.host.isEmpty) {
      _send({'type': 'toast', 'message': 'Invalid link.'});
      return;
    }
    final opened = await openExternalUrl(uri.toString());
    _send({
      'type': 'toast',
      'message': opened
          ? 'Opened in your browser.'
          : 'Could not open the link.',
    });
  }

  late final _assistant = Assistant(_game.name);

  /// It can be set up while a game runs.
  Future<void> _sendAssistant() async => _send({
        'type': 'data',
        'what': 'assistant',
        'name': assistantTarget((await loadConfig()).assistant)?.name ?? '',
      });

  Future<void> _ask(String question, String picture) async {
    String? answer;
    var error = '';
    try {
      final shot = await _takeQuestionPicture(picture);
      final target = assistantTarget((await loadConfig()).assistant);
      if (target == null) {
        throw PlatformExceptionText('Set up an AI in the settings of Tintcade.');
      }
      answer = await _assistant.ask(target, question, picture: shot);
      if (answer == null) return;
    } catch (problem) {
      error = errorText(problem);
    }
    _send({
      'type': 'data',
      'what': 'answer',
      'text': answer ?? '',
      'error': error,
    });
  }

  /// The overlay leaves the picture in a file, which is no longer needed after.
  Future<List<int>?> _takeQuestionPicture(String path) async {
    final name = path.split('/').last;
    if (!RegExp(r'^tintcade-question-[\d-]+\.jpg$').hasMatch(name)) return null;
    final file = File(path);
    try {
      return await file.readAsBytes();
    } on FileSystemException {
      throw PlatformExceptionText('The picture could not be read.');
    } finally {
      try {
        await file.delete();
      } on FileSystemException {
        // It is in a folder that goes with the session.
      }
    }
  }

  DateTime? _signedInAt;

  /// Steam also signs in again after the connection was lost.
  Future<void> _signIn() async {
    final now = DateTime.now();
    if (_signedInAt case final last?
        when now.difference(last) < const Duration(minutes: 1)) {
      return;
    }
    _signedInAt = now;
    await signInToSteamFriends(0);
  }

  Future<void> _setOwnState(int state) async {
    try {
      final now = await pickSteamState(state);
      _send({'type': 'data', 'what': 'state', 'state': now});
    } catch (error) {
      _send({'type': 'toast', 'message': errorText(error)});
    }
  }

  void _sendLocal() {
    final account = activeSteamLocalAccount(_root).accountId;
    if (account != null) _refreshAchievements(account);
    _send({
      'type': 'data',
      'what': 'local',
      ...readOverlayLocalData(_root, _game.appid),
    });
  }

  /// Steam rewrites its statistics when the game reports something new.
  void _watchAchievements() {
    if (!_game.onSteam) return;
    final account = activeSteamLocalAccount(_root).accountId;
    if (account == null) return;
    final file = _localStatsFile(_root, account, _game.appid);
    Future<DateTime?> modified() async {
      final stat = await file.stat();
      return stat.type == FileSystemEntityType.notFound ? null : stat.modified;
    }

    unawaited(modified().then((value) => _statsModified = value));
    _statsTimer = Timer.periodic(const Duration(seconds: 4), (_) async {
      final time = await modified();
      if (time == null || time == _statsModified) return;
      _statsModified = time;
      _refreshAchievements(account, notify: true);
    });
  }

  void _refreshAchievements(String account, {bool notify = false}) {
    final before = {
      for (final item in _game.achievements)
        if (item.unlocked) item.title,
    };
    final known = _game.achievements.isNotEmpty;
    final items = mergeAchievements(
      readLocalAchievements(_root, account, _game.appid),
      _game.achievements,
    );
    if (items.isEmpty) return;
    _game = _game.withAchievements(_withRates(items));
    _send({'type': 'data', 'what': 'achievements', 'game': _game.toJson()});
    if (!notify || !known) return;
    final started = DateTime.now().millisecondsSinceEpoch ~/ 1000 - 120;
    for (final item in items) {
      // Steam may only now have fetched achievements from earlier sessions.
      if (!item.unlocked ||
          before.contains(item.title) ||
          item.unlockedAt < started) {
        continue;
      }
      _send({
        'type': 'notice',
        'title': tr('Achievement unlocked'),
        'message': item.title,
        'image': item.icon,
      });
    }
  }

  List<SteamOverlayAchievement> _withRates(
    List<SteamOverlayAchievement> items,
  ) => [for (final item in items) item.copyWith(rate: _rates[item.id])];

  Future<Map<String, dynamic>> _loadRates() async {
    _rates = parseAchievementRates(
      await _community(
        'https://api.steampowered.com/ISteamUserStats/'
        'GetGlobalAchievementPercentagesForApp/v2/'
        '?gameid=${_game.appid}&format=json',
      ),
    );
    _game = _game.withAchievements(_withRates(_game.achievements));
    return {'game': _game.toJson()};
  }

  Future<void> _load(String what, String argument) async {
    final key = '$what $argument';
    if (!_pendingLoads.add(key)) return;
    try {
      final data = switch (what) {
        'news' => await _loadNews(),
        'guides' => await _loadGuides(argument),
        'page' => await _loadPage(argument),
        'topics' => await _loadTopics(),
        'workshop' => await _loadWorkshop(),
        'friends' => _peopleData ?? await _loadPresence(),
        'rates' => await _loadRates(),
        _ => null,
      };
      if (data != null) {
        _send({'type': 'data', 'what': what, 'arg': argument, ...data});
      }
    } catch (error) {
      logOverlay('could not load $what: $error');
      _send({
        'type': 'data',
        'what': what,
        'arg': argument,
        'error': error is PlatformExceptionText
            ? error.message
            : 'Could not reach Steam.',
      });
    } finally {
      _pendingLoads.remove(key);
    }
  }

  Future<String> _community(String url) async {
    final (status, body) = await _httpGetWithStatus(url);
    if (status != 200) {
      throw PlatformExceptionText('Steam did not answer (error $status).');
    }
    return body;
  }

  Future<Map<String, dynamic>> _loadNews() async {
    final news = parseSteamNews(
      await _community(
        'https://api.steampowered.com/ISteamNews/GetNewsForApp/v2/'
        '?appid=${_game.appid}&count=8&maxlength=0&format=json',
      ),
    );
    _news.addEntries(news.map((item) => MapEntry(item.url, item.page)));
    return {
      'items': [
        for (final item in news)
          {'title': item.title, 'url': item.url, 'date': item.date},
      ],
    };
  }

  Future<Map<String, dynamic>> _loadGuides(String query) async {
    final search = query.isEmpty
        ? 'browsesort=trend&browsefilter=trend'
        : 'searchText=${Uri.encodeQueryComponent(query)}'
              '&browsesort=textsearch&browsefilter=textsearch';
    final guides = parseSteamGuideList(
      await _community(
        'https://steamcommunity.com/app/${_game.appid}/guides/'
        '?$search&l=english',
      ),
    );
    return {
      'items': [
        for (final guide in guides)
          {
            'title': guide.title,
            'author': guide.author,
            'text': guide.text,
            'image': guide.image,
            'url': steamGuideUrl(guide.id),
          },
      ],
    };
  }

  Future<Map<String, dynamic>> _loadPage(String url) async {
    final news = _news[url];
    if (news != null) return {'page': news.toJson()};
    final read = await fetchWebPage(
      url,
      country: (await loadConfig()).storeCountry,
    );
    if (read.page.blocks.isEmpty && read.profile.isEmpty) {
      throw PlatformExceptionText('There is nothing to read on this page.');
    }
    return read.toJson();
  }

  Future<Map<String, dynamic>> _loadTopics() async {
    final topics = parseSteamTopics(
      await _community(
        'https://steamcommunity.com/app/${_game.appid}/discussions/?l=english',
      ),
    );
    return {
      'items': [
        for (final topic in topics)
          {
            'title': topic.title,
            'author': topic.author,
            'replies': topic.replies,
            'pinned': topic.pinned,
            'url': topic.url,
          },
      ],
    };
  }

  Future<Map<String, dynamic>> _loadWorkshop() async {
    final account = activeSteamLocalAccount(_root).accountId;
    var ids = const <String>[];
    try {
      ids = parseSteamSubscriptions(
        await File(
          '$_root/userdata/$account/ugc/${_game.appid}_subscriptions.vdf',
        ).readAsString(),
      );
    } on FileSystemException {
      // Nothing is subscribed.
    }
    final (subscribed, popular) = await (
      _publishedFiles(ids.take(50).toList()),
      _community(
        'https://steamcommunity.com/workshop/browse/?appid=${_game.appid}'
        '&browsesort=trend&section=readytouseitems&l=english',
      ).then(parseSteamWorkshop),
    ).wait;
    return {
      'items': [
        for (final item in [
          ...subscribed,
          ...popular.where((item) => !ids.contains(item.id)).take(12),
        ])
          {
            'title': item.title,
            'subscribed': item.subscribed,
            'url': steamGuideUrl(item.id),
          },
      ],
    };
  }

  Future<List<OverlayWorkshopItem>> _publishedFiles(List<String> ids) async {
    if (ids.isEmpty) return const [];
    final client = HttpClient()
      ..connectionTimeout = const Duration(seconds: 15);
    try {
      final request = await client.postUrl(
        Uri.parse(
          'https://api.steampowered.com/ISteamRemoteStorage/'
          'GetPublishedFileDetails/v1/',
        ),
      );
      request.headers.contentType = ContentType(
        'application',
        'x-www-form-urlencoded',
      );
      request.write([
        'itemcount=${ids.length}',
        for (final (index, id) in ids.indexed) 'publishedfileids[$index]=$id',
      ].join('&'));
      final response = await request.close().timeout(
        const Duration(seconds: 15),
      );
      return parsePublishedFiles(await response.transform(utf8.decoder).join());
    } finally {
      client.close(force: true);
    }
  }

  /// Asks Steam's public profile cards who is playing. Friends whose card says
  /// nothing are left out.
  Future<Map<String, dynamic>> _loadPresence() async {
    final now = DateTime.now();
    final last = _presenceAt;
    if (last != null && now.difference(last) < const Duration(minutes: 1)) {
      return {'items': _presence};
    }
    _presenceAt = now;
    final waiting = _snapshot.friends.take(150).toList();
    final items = <Map<String, dynamic>>[];
    var failed = 0;
    Future<void> worker() async {
      while (waiting.isNotEmpty && !_closing && failed < 6) {
        final friend = waiting.removeAt(0);
        final account = steamAccountIdFromId64(friend.id);
        if (account == null) continue;
        try {
          final presence = parseSteamPresence(
            await _community(
              'https://steamcommunity.com/miniprofile/$account/?l=english',
            ),
          );
          if (presence == null) continue;
          items.add({
            'id': friend.id,
            'state': presence.state,
            'game': presence.game,
          });
        } on Exception {
          failed++;
        }
      }
    }

    await Future.wait([for (var i = 0; i < 6; i++) worker()]);
    if (items.isEmpty && failed > 0) {
      _presenceAt = null;
      throw PlatformExceptionText('Could not reach Steam.');
    }
    _presence = items;
    return {'items': items};
  }

  void _openChat(String friend) {
    if (friend.isNotEmpty && steamAccountIdFromId64(friend) == null) return;
    _chatTimer?.cancel();
    _chatWith = friend;
    _chatLines = null;
    unawaited(_refreshChat());
  }

  /// Aurelia, or null when it has no session and the running Steam has to do.
  Future<SteamChat?> _steamChat() async {
    if (_chat case final chat?) return chat;
    if (await SteamService.available()) {
      if (await steamAccount() case final user?) {
        return _chat ??= ServiceChat(user.id);
      }
    }
    try {
      return _chat ??= AureliaChat(await aureliaForSteam(_root));
    } on NoAureliaSession {
      return null;
    }
  }

  void _onSteamChat(String event, String id, String text) {
    switch (event) {
      case 'on' || 'off':
        _liveChat.ready = event == 'on';
        if (event == 'on') unawaited(_checkMessages());
      case 'invites':
        _liveChat.inviting = true;
        _send({'type': 'data', 'what': 'inviting'});
      case 'reading':
        _liveChat.reading = true;
        _send({'type': 'data', 'what': 'reading'});
        _chatLines = null;
        unawaited(_refreshChat());
      case 'friends':
        unawaited(_showPeople(text));
      case 'message':
        unawaited(_receiveMessage(id, text));
      case 'sent':
        _liveChat.answered(id, sent: text == '1');
    }
  }

  Future<void> _receiveMessage(String friend, String text) async {
    if (steamAccountIdFromId64(friend) == null || text.isEmpty) return;
    _liveChat.received(friend, text);
    SteamChat? chat;
    try {
      chat = await _steamChat();
    } catch (error) {
      logOverlay('messages: ${error.runtimeType}');
    }
    if (friend == _chatWith) unawaited(_refreshChat());
    _noteInvite(friend, _liveChat.history(friend).last);
    if (chat != null) {
      // It has the whole conversation, and says what is still unread.
      unawaited(_checkMessages());
    } else if (!_opened || friend != _chatWith) {
      _sendChatNotice(friend, _liveChat.history(friend).last);
    }
  }

  void _sendChatError(String friend, Object error, {String unsent = ''}) {
    logOverlay('chat: ${error.runtimeType}');
    _send({
      'type': 'data',
      'what': 'chat',
      'arg': friend,
      'error': error is PlatformExceptionText
          ? error.message
          : 'Could not reach Steam.',
      // A sticker is picked again instead.
      'unsent': unsent.startsWith('/sticker ') ? '' : unsent,
    });
  }

  /// Looks for new messages from anyone while playing.
  Future<void> _checkMessages() async {
    if (!_webHelperOff || _messagesBusy || _closing || !_friendsShown) return;
    _messagesTimer?.cancel();
    _messagesBusy = true;
    var wait = _opened ? (_chatWith.isEmpty ? 8 : 3) : 10;
    try {
      final chat = await _steamChat();
      if (chat == null || !await chat.extended) return;
      // Someone may have invited the user before the game was started for it.
      final since = _started - steamInviteLife.inSeconds;
      for (final session in await chat.sessions(
        _lastMessages.isEmpty ? since : _started,
      )) {
        if (session.last <= (_lastMessages[session.friend] ?? since)) {
          continue;
        }
        _lastMessages[session.friend] = session.last;
        if (session.last <= _started) {
          for (final line in await chat.history(session.friend, count: 5)) {
            _noteInvite(session.friend, line);
          }
          continue;
        }
        final shown = session.friend == _chatWith;
        if (shown) unawaited(_refreshChat());
        final last = (await chat.history(session.friend, count: 1)).lastOrNull;
        if (last == null || last.mine) continue;
        _noteInvite(session.friend, last);
        if (!session.unread || shown && _opened) continue;
        _sendChatNotice(session.friend, last);
      }
    } catch (error) {
      wait = 20;
      logOverlay('messages: ${error.runtimeType}');
    } finally {
      _messagesBusy = false;
      if (!_closing && !_closed.isCompleted && _chat != null) {
        _messagesTimer = Timer(
          Duration(seconds: wait),
          () => unawaited(_checkMessages()),
        );
      }
    }
  }

  /// What friends invited to lately, the last invite of each.
  final _invites = <String, SteamChatLine>{};

  void _noteInvite(String friend, SteamChatLine line) {
    if (!steamInviteOpen(line) || _invites[friend] == line) return;
    _invites[friend] = line;
    unawaited(_sendInvites());
  }

  Future<String> _gameName(int appid) async =>
      appid == _game.appid
          ? _game.name
          : (await steamAppNames([appid]))[appid] ?? 'a game';

  Future<void> _sendInvites() async {
    _invites.removeWhere((_, line) => !steamInviteOpen(line));
    final open = _invites.entries.toList().reversed;
    final names = {
      for (final MapEntry(value: line) in open)
        steamInvite(line.text)!.appid:
            await _gameName(steamInvite(line.text)!.appid),
    };
    _send({
      'type': 'data',
      'what': 'invites',
      'items': [
        for (final MapEntry(key: friend, value: line) in open)
          {
            'id': friend,
            'name': _snapshot.social.find(friend)?.name ?? 'Steam friend',
            'avatar': _snapshot.social.find(friend)?.avatar ?? '',
            'game': [
              names[steamInvite(line.text)!.appid],
              if (steamInvite(line.text)!.remotePlay.isNotEmpty)
                'Remote Play Together',
            ].join(' · '),
            'invite': line.text,
          },
      ],
    });
  }

  Future<void> _sendInviteNotice(String friend, SteamInvite invite) async {
    final person = _snapshot.social.find(friend);
    _send({
      'type': 'notice',
      'id': friend,
      'title': tr('${person?.name ?? tr('A friend')} invites you to play '
          '${await _gameName(invite.appid)}'),
      'message': tr('Open the overlay to join'),
      'image': person?.avatar ?? '',
      'icon': 'chat',
    });
  }

  void _sendChatNotice(String friend, SteamChatLine line) {
    if (steamInvite(line.text) case final invite?) {
      unawaited(_sendInviteNotice(friend, invite));
      return;
    }
    final person = _snapshot.social.find(friend);
    final content = steamChatContent(line.text);
    var next = 0;
    _send({
      'type': 'notice',
      'id': friend,
      'title': person?.name ?? 'Steam friend',
      'message': content.sticker.isNotEmpty
          ? tr('Sent a sticker')
          : content.text.replaceAllMapped(
              '\uFFFC',
              (_) => ':${content.emoticons[next++]}:',
            ),
      'image': person?.avatar ?? '',
      'icon': 'chat',
    });
  }

  Future<void> _sendStickers() async {
    var data = <String, dynamic>{'error': 'Could not load your stickers.'};
    try {
      if (await (await _steamChat())?.stickers() case final owned?) {
        data = {'stickers': owned.stickers, 'emoticons': owned.emoticons};
      }
    } catch (error) {
      logOverlay('stickers: ${error.runtimeType}');
    }
    _send({'type': 'data', 'what': 'stickers', ...data});
  }

  /// Keeps the open conversation up to date, also while playing.
  Future<void> _refreshChat() async {
    final friend = _chatWith;
    if (_chatBusy) {
      _chatAgain = true;
      return;
    }
    if (friend.isEmpty) return;
    _chatTimer?.cancel();
    _chatBusy = true;
    int? wait = _opened ? 3 : 12;
    try {
      final chat = await _steamChat();
      final extended = await chat?.extended ?? false;
      // Otherwise [_checkMessages] knows when there is something new.
      if (chat == null || extended) wait = null;
      final lines = await chat?.history(friend) ?? _liveChat.history(friend);
      final before = _chatLines;
      if (friend == _chatWith && !listEquals(before, lines)) {
        _chatLines = lines;
        final invited = lines.lastIndexWhere(steamInviteOpen);
        _send({
          'type': 'data',
          'what': 'chat',
          'arg': friend,
          'stickers': extended,
          'items': [
            for (final (index, line) in lines.indexed)
              if (steamChatContent(line.text) case final content)
                {
                  'text': content.text,
                  'sticker': content.sticker,
                  'emoticons': content.emoticons,
                  'mine': line.mine,
                  'time': line.time,
                  if (index == invited) 'invite': line.text,
                },
          ],
        });
        final last = lines.lastOrNull;
        if (chat != null && _opened && last != null && !last.mine) {
          unawaited(chat.read(friend, last.time).catchError((_) {}));
        }
        if (wait != null &&
            !_opened &&
            before != null &&
            last != null &&
            !last.mine) {
          _sendChatNotice(friend, last);
        }
      }
    } catch (error) {
      wait = 15;
      _chatLines = null;
      if (friend == _chatWith) _sendChatError(friend, error);
    } finally {
      _chatBusy = false;
      if (!_closing && !_closed.isCompleted && _chatWith.isNotEmpty) {
        // Something was sent, or another conversation opened, in the meantime.
        if (_chatAgain || friend != _chatWith) wait = 0;
        _chatAgain = false;
        if (wait != null) {
          _chatTimer = Timer(
            Duration(seconds: wait),
            () => unawaited(_refreshChat()),
          );
        }
      }
    }
  }

  /// Accepts an invite. Steam hands it to the running game, also without its
  /// web helper.
  Future<void> _join(String friend, String text) async {
    final invite = steamInvite(text);
    final lines = [
      ?_invites[friend],
      if (friend == _chatWith) ...?_chatLines,
    ];
    if (invite == null ||
        !lines.any((line) => !line.mine && line.text == text)) {
      return;
    }
    _send({
      'type': 'toast',
      'message': invite.appid == _game.appid && invite.remotePlay.isEmpty
          ? 'Joining…'
          : 'Starting ${await _gameName(invite.appid)}…',
    });
    _invites.remove(friend);
    unawaited(_sendInvites());
    try {
      await joinSteamInvite(invite, friend);
    } catch (error) {
      logOverlay('could not join: ${error.runtimeType}');
      _send({'type': 'toast', 'message': errorText(error)});
    }
  }

  Future<void> _showPeople(String text) async {
    final SteamPeople people;
    try {
      people = parseSteamPeople(text);
    } catch (error) {
      logOverlay('friends: ${error.runtimeType}');
      return;
    }
    final before = _people;
    _people = people;
    if (people.me == 0) unawaited(_signIn());
    final games = await steamAppNames({
      for (final person in people.friends.followedBy(people.recent))
        ?person.app,
    });
    // Newer ones came in while the names were looked up.
    if (_people != people || _closing) return;
    games[_game.appid] = _game.name;
    final now = DateTime.now();
    Map<String, dynamic> data(Map<String, String> avatars) => {
      'me': ?people.me,
      'items': [
        for (final person in people.friends)
          {
            'id': person.id,
            'name': person.name,
            'nickname': person.nickname,
            'state': person.playing
                ? 'ingame'
                : person.status == 'Offline'
                    ? 'offline'
                    : 'online',
            'game': person.playing ? games[person.app] ?? '' : '',
            'status': steamPersonStatus(person, games),
            'level': person.level,
            'join': person.app == _game.appid &&
                (person.lobby.isNotEmpty || person.connect.isNotEmpty),
          },
      ],
      'requests': [
        for (final person in people.requests)
          if (!_answered.contains(person.id))
          {
            'id': person.id,
            'name': person.name,
            'avatar': ?avatars[person.id],
          },
      ],
      'sent': people.sent.length,
      'recent': [
        for (final person in people.recent.take(20))
          {
            'id': person.id,
            'name': person.name,
            'avatar': ?avatars[person.id],
            'status': [
              ?games[person.app],
              notificationAge(
                DateTime.fromMillisecondsSinceEpoch(person.met * 1000),
                now,
              ),
            ].join(' · '),
          },
      ],
    };
    final strangers = [
      for (final person in people.requests.followedBy(people.recent.take(20)))
        person.id,
    ];
    final avatars = {
      for (final id in strangers)
        id: ?_nonEmpty(_snapshot.social.find(id)?.avatar),
    };
    void show() => _send({
          'type': 'data',
          'what': 'friends',
          'arg': '',
          ..._peopleData = data(avatars),
        });
    show();
    final unseen = [
      for (final id in strangers)
        if (!avatars.containsKey(id)) id,
    ];
    if (unseen.isNotEmpty) {
      unawaited(steamAvatars(unseen).then((found) {
        if (found.isEmpty || _people != people || _closing) return;
        avatars.addAll(found);
        show();
      }));
    }
    if (before == null) return;
    final known = {for (final person in before.requests) person.id};
    for (final person in people.requests) {
      if (known.contains(person.id)) continue;
      _sendPersonNotice(person, 'Wants to be your friend');
    }
    final playing = {
      for (final person in before.friends)
        if (person.playing) person.id: person.app,
    };
    final started = [
      for (final person in people.friends)
        if (person.playing &&
            playing[person.id] != person.app &&
            games[person.app] != null)
          person,
    ];
    // More than that is Steam coming back after it was offline.
    if (started.length > 3) return;
    for (final person in started) {
      _sendPersonNotice(person, steamPersonStatus(person, games));
    }
  }

  void _sendPersonNotice(SteamPerson person, String message) => _send({
        'type': 'notice',
        'title': person.nickname.isEmpty ? person.name : person.nickname,
        'message': tr(message),
        'image': _snapshot.social.find(person.id)?.avatar ?? '',
        'icon': 'account',
      });

  /// Accepts or ignores a request, or sends one to someone met in a game.
  Future<void> _answerFriend(String id, {required bool add}) async {
    if (steamAccountIdFromId64(id) == null || !_answered.add(id)) return;
    final request = _people?.requests.any((person) => person.id == id) ?? false;
    String message;
    try {
      if (!add) {
        await ignoreSteamRequest(id);
        message = 'Request ignored';
      } else {
        message = await addSteamFriend(id)
            ? 'You are friends now'
            : 'Friend request sent';
      }
      // Steam tells about the change a moment later.
      if (_peopleData case final data? when request) {
        data['requests'] = [
          for (final person in _asList(data['requests']) ?? const [])
            if (_asMap(person)['id'] != id) person,
        ];
        _send({'type': 'data', 'what': 'friends', 'arg': '', ...data});
      }
      // Someone who was ignored can ask again later.
      Timer(const Duration(seconds: 15), () => _answered.remove(id));
    } catch (error) {
      _answered.remove(id);
      logOverlay('friend request: ${error.runtimeType}');
      message = error is PlatformExceptionText
          ? error.message
          : 'Could not reach Steam.';
    }
    _send({'type': 'toast', 'message': message});
  }

  /// Into the lobby or server a friend is on, in the game being played.
  Future<void> _joinFriend(String id) async {
    final person =
        _people?.friends.where((friend) => friend.id == id).firstOrNull;
    var message = 'Joining…';
    try {
      if (person == null ||
          person.app != _game.appid ||
          person.lobby.isEmpty && person.connect.isEmpty) {
        message = 'This game cannot be joined any more.';
      } else {
        await steamClient._open(
          _root,
          steamInviteUrl(
            (
              appid: _game.appid,
              lobby: person.lobby,
              connect: person.connect,
              remotePlay: '',
            ),
            id,
          ),
          _game.appid,
        );
      }
    } catch (error) {
      logOverlay('could not join: ${error.runtimeType}');
      message = 'Could not join.';
    }
    _send({'type': 'toast', 'message': message});
  }

  Future<void> _invite(String friend) async {
    if (steamAccountIdFromId64(friend) == null) return;
    _send({'type': 'toast', 'message': await _inviteFriend(friend)});
  }

  Future<String> _inviteFriend(String friend) async {
    if (_people?.me == 0) {
      return 'Steam shows you as offline. Change your status first.';
    }
    try {
      return await _liveChat.invite(friend)
          ? 'Invite sent'
          : 'Nothing to invite to yet. Open a lobby in the game first.';
    } catch (error) {
      return errorText(error);
    }
  }

  Future<void> _sendChat(String friend, String text) async {
    if (friend.isEmpty || friend != _chatWith) return;
    try {
      final chat = await _steamChat();
      await (chat?.send(friend, text) ?? _liveChat.send(friend, text));
      await _refreshChat();
    } catch (error) {
      _sendChatError(friend, error, unsent: text);
    }
  }

  /// Chat and controller layouts belong to the signed-in Steam client, so
  /// these open there.
  Future<void> _openSteam(String what, String argument) async {
    final url = switch (what) {
      'message' when steamAccountIdFromId64(argument) != null =>
        'steam://friends/message/$argument',
      'controller' => 'steam://controllerconfig/${_game.appid}',
      _ => null,
    };
    if (url == null) return;
    try {
      if (_webHelperOff) {
        _send({'type': 'toast', 'message': 'Steam Web Helper is turned off.'});
        return;
      }
      await steamClient._open(_root, url, _game.appid);
    } catch (error) {
      logOverlay('could not open Steam: $error');
      _send({'type': 'toast', 'message': 'Could not open Steam.'});
    }
  }

  SteamOverlayProfile? _fallbackProfile(String id) {
    final local = _snapshot.social.find(id);
    if (local != null) {
      return SteamOverlayProfile(
        id: local.id,
        name: local.name,
        avatar: local.avatar,
        url: local.group ? steamGroupUrl(local.id) : steamProfileUrl(local.id),
        status: local.group ? 'Steam group' : 'Steam friend',
      );
    }
    if (_snapshot.user.id == id) return _snapshot.user;
    return null;
  }

  /// Writes [text] on a profile, or deletes the comment [gid] from it.
  Future<void> _changeComments(String id, {String text = '', String gid = ''}) async {
    final shown = _profilePage;
    final page = shown?.id == id ? shown?.page : null;
    final answer = {
      'type': 'data',
      'what': 'comment',
      'arg': id,
      'written': gid.isEmpty,
    };
    try {
      final comments = gid.isEmpty
          ? await sendSteamComment(id, text, known: page)
          : await deleteSteamComment(id, gid, known: page);
      page?['comments'] = comments;
      _send({...answer, 'items': comments});
    } catch (error) {
      logOverlay('comment: ${error.runtimeType}');
      _send({
        ...answer,
        'error': error is PlatformExceptionText
            ? error.message
            : 'Could not reach Steam.',
      });
    }
  }

  Future<void> _sendProfile(String id) async {
    if (_pendingProfileRequests.contains(id)) return;
    _pendingProfileRequests.add(id);
    try {
      final local = _snapshot.social.find(id);
      final fallback = _fallbackProfile(id);
      // Steam groups are not exposed through the profile XML endpoint; their
      // cached name/avatar and community group URL are all the UI needs.
      if (local != null && local.group && fallback != null) {
        _send({'type': 'profile', 'id': id, 'profile': fallback.toJson()});
        return;
      }
      Map<String, dynamic>? page;
      try {
        page = await fetchSteamProfilePage(id);
      } catch (error) {
        logOverlay('profile page: ${errorText(error)}');
      }
      _profilePage = (id: id, page: page);
      final profile = page == null
          ? await fetchSteamOverlayProfile(id, fallback: fallback)
          : null;
      _send({
        'type': 'profile',
        'id': id,
        'profile':
            profile?.toJson() ?? {...?page, 'url': steamProfileUrl(id)},
      });
    } catch (error) {
      _send({
        'type': 'profile',
        'id': id,
        'error': errorText(error),
        'profile': _fallbackProfile(id)?.toJson(),
      });
    } finally {
      _pendingProfileRequests.remove(id);
    }
  }

  /// Stops when the game exits.
  Future<void> run(Future<void> gameExited) async {
    if (_closing) return;
    _playing = this;
    _recording.value = _records;
    await Future.any<void>([
      gameExited,
      _closed.future,
      _process.exitCode.then<void>((_) {}),
    ]);
    await close();
  }

  Future<void> close() async {
    if (_playing == this) {
      _playing = null;
      _recording.value = null;
    }
    if (_closing) return;
    _send({'type': 'quit'});
    _closing = true;
    css.removeListener(_sendStyle);
    css.removeListener(_sendWords);
    _statsTimer?.cancel();
    _chatTimer?.cancel();
    _messagesTimer?.cancel();
    try {
      await _process.stdin.close();
    } catch (_) {}
    try {
      await _process.exitCode.timeout(const Duration(milliseconds: 900));
    } catch (_) {
      _process.kill(ProcessSignal.sigterm);
      try {
        await _process.exitCode.timeout(const Duration(milliseconds: 400));
      } catch (_) {
        _process.kill(ProcessSignal.sigkill);
      }
    }
    await _store.flush();
    await _stdout?.cancel();
    await _stderr?.cancel();
    _stdout = null;
    _stderr = null;
    _markClosed();
    logOverlay('overlay closed (opened=$_opened)');
  }
}
