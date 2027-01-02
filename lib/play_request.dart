import 'dart:async';

import 'package:flutter/widgets.dart';

import 'game_action.dart';
import 'game_library.dart';
import 'notifications.dart';
import 'platform.dart' show askedToPlay;

/// What a game is called in `tintcade --play <key>`. It stays the same as long
/// as the store has the game.
String playKey(Game game) => game.store == 'Steam' && game.steamId != null
    ? 'steam:${game.steamId}'
    : game.epic != null && game.store == 'Epic'
        ? 'epic:${game.epic!.app}'
        : 'game:${game.id}';

/// The game to play in the arguments Tintcade was started with, or null.
String? playArgument(List<String> arguments) =>
    argumentOf(arguments, '--play');

String? argumentOf(List<String> arguments, String name) {
  for (var i = 0; i < arguments.length; i++) {
    if (arguments[i].startsWith('$name=')) {
      return arguments[i].substring(name.length + 1);
    }
    if (arguments[i] == name && i + 1 < arguments.length) {
      return arguments[i + 1];
    }
  }
  return null;
}

/// The game a key means. A bare number can be one of Steam.
Game? gameToPlay(List<Game> games, String key) =>
    games.where((game) => playKey(game) == key).firstOrNull ??
    (int.tryParse(key) == null
        ? null
        : games
            .where((game) => playKey(game) == 'steam:$key')
            .followedBy(games.where((game) => playKey(game) == 'game:$key'))
            .firstOrNull);

/// Plays what `--play` asked for once the library is there. [games] gives null
/// until then. Returns what ends it.
VoidCallback servePlayRequests({
  required BuildContext? Function() context,
  required List<Game>? Function() games,
  Future<void> Function(BuildContext context, Game game) play = playGame,
  Duration interval = const Duration(milliseconds: 500),
}) {
  Timer? timer;
  void look() {
    final key = askedToPlay.value;
    timer?.cancel();
    if (key == null) return;
    final library = games(), place = context();
    if (library == null || place == null) {
      timer = Timer(interval, look);
      return;
    }
    askedToPlay.value = null;
    final game = gameToPlay(library, key);
    if (game == null || !game.installed) {
      notifications.notify(
        title: game?.name ?? 'Shortcut',
        body: game == null
            ? 'This game is not in your library any more.'
            : 'Install it before playing.',
        icon: 'error',
      );
    } else if (!isGameActive(game)) {
      unawaited(play(place, game));
    }
  }

  askedToPlay.addListener(look);
  look();
  return () {
    timer?.cancel();
    askedToPlay.removeListener(look);
  };
}
