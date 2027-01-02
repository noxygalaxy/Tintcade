import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:isolate';
import 'dart:math' as math;
import 'dart:math' show max;
import 'dart:typed_data' show ByteData, BytesBuilder, Endian, Uint8List;

import 'package:crypto/crypto.dart' show sha1;
import 'package:flutter/foundation.dart' show ValueListenable, ValueNotifier, listEquals;

import 'achievements.dart';
import 'art_cache.dart' show ArtCache;
import 'l10n/l10n.dart' show tr, words;
import 'assistant.dart';
import 'config.dart';
import 'css.dart' show css, cssColor, cssLength, overlayStyle;
import 'tokens.dart' show overlayPalette;
import 'files.dart';
import 'game_mode.dart';
import 'game_process.dart';
import 'paths.dart';
import 'steam_deck.dart';
import 'notifications/center.dart' show notificationAge;
import 'protondb.dart' show ProtonRating;
import 'platform.dart'
    show PlatformExceptionText, errorText, notifyDesktop, openExternalUrl;
import 'steam/installer.dart';
import 'steam/steam_ui.dart';
import 'web.dart';

part 'steam/text.dart';
part 'steam/store_match.dart';
part 'steam/parse_games.dart';
part 'steam/http.dart';
part 'steam/local_accounts.dart';
part 'steam/local_library.dart';
part 'steam/local_stats.dart';
part 'steam/logos.dart';
part 'steam/installed.dart';
part 'steam/chat.dart';
part 'steam/chat_picture.dart';
part 'steam/cleanup.dart';
part 'steam/steam_client_installer.dart';
part 'steam/steam_client.dart';
part 'steam/no_browser.dart';
part 'steam/shortcuts.dart';
part 'steam/steam_session.dart';
part 'steam/settings.dart';
part 'steam/family.dart';
part 'steam/licences.dart';
part 'steam/awards.dart';
part 'steam/family_care.dart';
part 'steam/friend_games.dart';
part 'steam/friend_lists.dart';
part 'steam/notices.dart';
part 'steam/other_computers.dart';
part 'steam/profile_look.dart';
part 'steam/market.dart';
part 'steam/soundtracks.dart';
part 'steam/library_art.dart';
part 'steam/news.dart';
part 'steam/groups.dart';
part 'steam/integrated.dart';
part 'steam/apps.dart';
part 'steam/cloud_files.dart';
part 'steam/game_servers.dart';
part 'steam/updates.dart';
part 'steam/controller_layouts.dart';
part 'steam/controller_choice.dart';
part 'steam/aurelia.dart';
part 'steam/app_facts.dart';
part 'steam/collections.dart';
part 'steam/library_extras.dart';
part 'steam/details.dart';
part 'steam/achievements.dart';
part 'steam/cache.dart';
part 'steam/accounts.dart';
part 'steam/overlay.dart';
part 'steam/people.dart';
part 'steam/player_stats.dart';
part 'steam/profile.dart';
part 'steam/service.dart';
part 'steam/client_settings.dart';
part 'steam/overlay_words.dart';
part 'steam/stick_calibration.dart';
part 'steam/remote_play.dart';
part 'steam/shop.dart';
part 'steam/overlay_data.dart';
part 'steam/overlay_web.dart';
part 'steam/wallet.dart';
part 'steam/web_page.dart';
part 'steam/wishlist.dart';
part 'steam/workshop.dart';

const steamAchievementIcons =
    'https://shared.akamai.steamstatic.com/community_assets/images/apps';
const steamCdn =
    'https://shared.akamai.steamstatic.com/store_item_assets/steam/apps';
const steamFastly =
    'https://shared.fastly.steamstatic.com/store_item_assets/steam/apps';
const steamIcons =
    'https://media.steampowered.com/steamcommunity/public/images/apps';
const steamcmdApi = 'https://api.steamcmd.net/v1/info';
const cacheVersion = 2;
const detailsMaxAge = Duration(hours: 24);

class SteamAccount {
  const SteamAccount({required this.id, required this.name, required this.avatar});
  final String id;
  final String name;
  final String avatar;

  Map<String, dynamic> toJson() => {'id': id, 'name': name, 'avatar': avatar};
}

class SteamGame {
  SteamGame({
    required this.appid,
    required this.name,
    required this.playtimeMinutes,
    required this.cover,
    required this.wide,
    this.icon,
    this.lastPlayedAt,
    this.installed = false,
    this.installPath,
  });

  final int appid;
  String name;
  int playtimeMinutes;
  final String cover;
  final String wide;
  String? icon;
  int? lastPlayedAt;
  bool installed;
  String? installPath;

  Map<String, dynamic> toJson() => {
        'appid': appid,
        'name': name,
        'playtimeMinutes': playtimeMinutes,
        'cover': cover,
        'wide': wide,
        'icon': icon,
        'lastPlayedAt': lastPlayedAt,
        'installed': installed,
        'installPath': installPath,
      };

  factory SteamGame.fromJson(dynamic raw) {
    final map = raw is Map ? Map<String, dynamic>.from(raw) : <String, dynamic>{};
    return SteamGame(
      appid: _asInt(map['appid']) ?? 0,
      name: map['name'] is String ? map['name'] as String : '',
      playtimeMinutes: _asInt(map['playtimeMinutes']) ?? 0,
      cover: map['cover'] is String ? map['cover'] as String : '',
      wide: map['wide'] is String ? map['wide'] as String : '',
      icon: map['icon'] is String ? map['icon'] as String : null,
      lastPlayedAt: _asInt(map['lastPlayedAt']),
      installed: map['installed'] == true,
      installPath:
          map['installPath'] is String ? map['installPath'] as String : null,
    );
  }
}

class SteamDetails {
  SteamDetails({
    required this.description,
    required this.genres,
    this.background,
    this.logo,
    this.achievementTotal,
    this.achievements,
    this.achievementItems,
  });

  String description;
  List<String> genres;
  String? background;
  String? logo;
  int? achievementTotal;
  List<int>? achievements;
  List<GameAchievement>? achievementItems;

  Map<String, dynamic> toJson() => {
        'description': description,
        'genres': genres,
        'background': background,
        'logo': logo,
        'achievementTotal': achievementTotal,
        'achievements': achievements,
        'achievementItems': achievementItems == null
            ? null
            : [for (final item in achievementItems!) item.toJson()],
      };

  factory SteamDetails.fromJson(dynamic raw) {
    final map = raw is Map ? Map<String, dynamic>.from(raw) : <String, dynamic>{};
    final genres = <String>[];
    if (map['genres'] is List) {
      for (final g in map['genres'] as List) {
        if (g is String) genres.add(g);
      }
    }
    List<int>? achievements;
    if (map['achievements'] is List && (map['achievements'] as List).length >= 2) {
      final list = map['achievements'] as List;
      achievements = [_asInt(list[0]) ?? 0, _asInt(list[1]) ?? 0];
    }
    List<GameAchievement>? achievementItems;
    if (map['achievementItems'] is List) {
      achievementItems = [
        for (final item in map['achievementItems'] as List)
          GameAchievement.fromJson(item),
      ];
    }
    return SteamDetails(
      description: map['description'] is String ? map['description'] as String : '',
      genres: genres,
      background: map['background'] is String ? map['background'] as String : null,
      logo: map['logo'] is String ? map['logo'] as String : null,
      achievementTotal: _asInt(map['achievementTotal']),
      achievements: achievements,
      achievementItems: achievementItems,
    );
  }
}

class _SteamSession {
  _SteamSession({
    this.id = '',
    this.name = '',
    this.avatar = '',
    this.accessToken = '',
    this.webCookie = '',
  });

  String id;
  String name;
  String avatar;
  String accessToken;
  String webCookie;

  SteamAccount account() => SteamAccount(id: id, name: name, avatar: avatar);

  Map<String, dynamic> toJson() => {
        'id': id,
        'name': name,
        'avatar': avatar,
        'accessToken': accessToken,
        'webCookie': webCookie,
      };

  factory _SteamSession.fromJson(dynamic raw) {
    final map = raw is Map ? Map<String, dynamic>.from(raw) : <String, dynamic>{};
    return _SteamSession(
      id: map['id'] is String ? map['id'] as String : '',
      name: map['name'] is String ? map['name'] as String : '',
      avatar: map['avatar'] is String ? map['avatar'] as String : '',
      accessToken: map['accessToken'] is String ? map['accessToken'] as String : '',
      webCookie: map['webCookie'] is String ? map['webCookie'] as String : '',
    );
  }
}

class _SteamCache {
  _SteamCache({
    this.version = cacheVersion,
    this.accountId = '',
    List<SteamGame>? games,
  }) : games = games ?? [];

  int version;
  String accountId;
  List<SteamGame> games;

  Map<String, dynamic> toJson() => {
        'version': version,
        'accountId': accountId,
        'games': [for (final g in games) g.toJson()],
      };

  factory _SteamCache.fromJson(dynamic raw) {
    final map = raw is Map ? Map<String, dynamic>.from(raw) : <String, dynamic>{};
    return _SteamCache(
      version: map['version'] is num ? (map['version'] as num).toInt() : 0,
      accountId: map['accountId'] is String ? map['accountId'] as String : '',
      games: [
        if (map['games'] case final List<dynamic> games)
          for (final g in games) SteamGame.fromJson(g),
      ],
    );
  }
}

