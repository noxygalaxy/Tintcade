import 'dart:async';

import 'package:material_ui/material_ui.dart';

import 'css.dart';
import 'background.dart';
import 'game_library.dart';
import 'game_process.dart';
import 'notifications.dart';
import 'pages/dialogs/picker_dialog.dart';
import 'pages/epic_saves.dart';
import 'platform.dart';
import 'playtime/tracker.dart';
import 'steam.dart';
import 'tokens.dart';
import 'widgets.dart';

enum _Phase { starting, running, stopping }

const _killDelay = Duration(seconds: 3);

class _Session {
  _Session(this.game);

  final Game game;
  final phase = ValueNotifier(_Phase.starting);
  final killReady = ValueNotifier(false);
  GameProcess? process;
  Timer? _killTimer;

  void startKillDelay() {
    _killTimer?.cancel();
    killReady.value = false;
    _killTimer = Timer(_killDelay, () => killReady.value = true);
  }

  void cancelKillDelay() {
    _killTimer?.cancel();
  }
}

final _sessions = ValueNotifier(<int, _Session>{});

int _sessionKey(Game game) =>
    game.epic?.installPath != null ? game.epic!.id : game.id;

/// Tells when any game is started or closed.
Listenable get gameSessions => _sessions;
bool get anyGameActive => _sessions.value.isNotEmpty;
int get activeGameCount => _sessions.value.length;
bool get canCloseGames =>
    _sessions.value.values.any((session) => session.process != null);

List<Game> get runningGames => [
      for (final session in _sessions.value.values)
        if (session.process != null) session.game,
    ];

Future<void> forceKillGame(Game game) async {
  final session = _sessions.value[_sessionKey(game)];
  if (session?.process case final process?) {
    await _closeGame(session!, process, force: true);
  }
}

Future<void> closeGames() => Future.wait([
      for (final session in _sessions.value.values)
        if (session.process case final process?) _closeGame(session, process),
    ]);

Future<void> _closeGame(
  _Session session,
  GameProcess process, {
  bool force = false,
}) async {
  session.phase.value = _Phase.stopping;
  session.startKillDelay();
  try {
    if (!force) return await process.close();
    if (!await process.signal(true) && _sessions.value.containsValue(session)) {
      throw PlatformExceptionText('Could not signal the game process.');
    }
  } catch (error) {
    notifications.notify(
      title: 'Could not close the game',
      body: errorText(error),
      icon: 'error',
    );
  }
}

bool isGameActive(Game game) => _sessions.value.containsKey(_sessionKey(game));

/// Asks which saves to keep when those here and in Steam's cloud both changed.
/// False when the user did not decide, so the game should not start: Steam
/// would ask in a window that may not be there.
Future<bool> settleSaves(BuildContext context, Game game) async {
  if (hasEpicSaves(game)) return settleEpicSaves(context, game);
  final appid = game.steamId;
  if (game.store != 'Steam' || appid == null || !game.installed) return true;
  final cloud = (await steamApps
          .info(appid)
          .timeout(const Duration(seconds: 3), onTimeout: () => null))
      ?.cloud;
  if (cloud == null || cloud.state != SteamCloudState.conflict) return true;
  if (!context.mounted) return false;
  String at(int time) => time == 0
      ? 'Unknown date'
      : '${DateTime.fromMillisecondsSinceEpoch(time * 1000)}'.substring(0, 16);
  final here = await showDialog<bool>(
    context: context,
    barrierColor: fade(C.scrim, 0.65),
    builder: (context) => PickerDialog(
      title: 'Which saves do you want?',
      description: 'The saves of ${game.name} changed on this computer and in '
          'Steam Cloud. The ones you do not pick are lost.',
      children: [
        for (final (label, icon, time, value) in [
          ('This computer', 'storage', cloud.here, true),
          ('Steam Cloud', 'cloud', cloud.there, false),
        ])
          PickerOption(
            label: label,
            leading: SymbolIcon(icon, size: 22, color: C.onSurfaceVariant),
            trailing: CssText(at(time),
                style: gs(13, color: C.onSurfaceVariant)),
            onTap: () => Navigator.pop(context, value),
          ),
      ],
    ),
  );
  if (here == null) return false;
  try {
    await steamApps.keepSaves(appid, here: here);
    return true;
  } catch (error) {
    notifications.notify(
      title: game.name,
      body: errorText(error),
      icon: 'error',
    );
    return false;
  }
}

/// Starts [game] as its Play button does, or with [launch].
Future<void> playGame(
  BuildContext context,
  Game game, {
  Future<GameProcess> Function(Game) launch = startGame,
}) =>
    GameAction(game: game, launch: launch)._start(context);

class GameAction extends StatelessWidget {
  const GameAction({
    super.key,
    required this.game,
    this.launch = startGame,
    this.onInstall,
    this.onUpdate,
    this.compact = false,
  });
  final Game game;

  /// Offered before playing when there is an update.
  final VoidCallback? onUpdate;
  final VoidCallback? onInstall;
  final bool compact;
  final Future<GameProcess> Function(Game) launch;
  int get _key => _sessionKey(game);

  Future<void> _start(BuildContext context) async {
    if (_sessions.value.containsKey(_key)) return;
    final session = _Session(game);
    _sessions.value = {..._sessions.value, _key: session};
    backgroundWork.set(session, true);
    if (game.steamOwner case final owner?) {
      notifications.notify(
        title: game.name,
        body: 'Switching Steam to ${owner.name}…',
        icon: 'play_arrow',
      );
    }
    try {
      if (!await settleSaves(context, game)) return;
      GameProcess process;
      try {
        process = await launch(game);
      } on SteamRestartRequired catch (request) {
        if (!context.mounted) return;
        final confirmed = await showDialog<bool>(
          context: context,
          barrierColor: fade(C.scrim, 0.65),
          builder: (context) => PickerDialog(
            title: 'Restart Steam?',
            description: 'Steam needs to reload its library to play ${game.name}. '
                'Restarting closes Steam windows and may interrupt downloads.',
            children: [
              CssButton(
                label: 'Restart and play',
                kind: CssButtonKind.filled,
                onTap: () => Navigator.pop(context, true),
              ),
            ],
          ),
        );
        if (confirmed != true) return;
        await request.closeSteam();
        process = await launch(game);
      }
      session.process = process;
      session.phase.value = _Phase.running;
      _sessions.value = {..._sessions.value};
      final counted = countPlaytime(game, process);
      try {
        await process.exited;
      } finally {
        unawaited(counted?.end());
        unawaited(uploadEpicSaves(game));
      }
      notifications.notify(
        title: game.name,
        body: 'Game closed.',
        icon: 'play_arrow',
      );
    } catch (error) {
      final message = errorText(error);
      notifications.notify(
        title: game.name,
        body: message,
        icon: message.startsWith('Opened ') ? 'play_arrow' : 'error',
      );
    } finally {
      session.cancelKillDelay();
      _sessions.value = {..._sessions.value}..remove(_key);
      backgroundWork.set(session, false);
    }
  }

  Future<void> _stop(
    BuildContext context,
    _Session session, {
    required bool force,
  }) async {
    if (force) {
      if (!session.killReady.value) return;
      final confirmed = await showDialog<bool>(
        context: context,
        builder: (context) => AlertDialog(
          title: CssText('Force quit ${game.name}?'),
          content: const CssText('Are you sure? Unsaved progress may be lost.'),
          actions: [
            TextButton(
              autofocus: true,
              onPressed: () => Navigator.pop(context, false),
              child: const CssText('Cancel'),
            ),
            TextButton(
              onPressed: () => Navigator.pop(context, true),
              child: const CssText('Kill'),
            ),
          ],
        ),
      );
      if (confirmed != true || _sessions.value[_key] != session) return;
    }
    if (session.phase.value != _Phase.stopping) {
      session.phase.value = _Phase.stopping;
      session.startKillDelay();
    }
    try {
      if (!await session.process!.signal(force) &&
          _sessions.value[_key] == session) {
        notifications.notify(
          title: game.name,
          body: 'Could not signal the game process.',
          icon: 'error',
        );
      }
    } catch (error) {
      final message = errorText(error);
      notifications.notify(
        title: game.name,
        body: message,
        icon: 'error',
      );
    }
  }

  @override
  Widget build(BuildContext context) => ValueListenableBuilder(
    valueListenable: _sessions,
    builder: (context, sessions, _) {
      final session = sessions[_key];
      if (session == null) {
        if (compact && game.installed) {
          return DownloadButton('Play', 'play_arrow', () => _start(context), title: game.name);
        }
        if (game.installed && game.outdated && onUpdate != null) {
          return Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              CssButton(label: 'Update', icon: 'download', onTap: onUpdate),
              const SizedBox(width: 8),
              CssButton(
                label: 'Play',
                icon: 'play_arrow',
                kind: CssButtonKind.tonal,
                onTap: () => _start(context),
              ),
            ],
          );
        }
        return CssButton(
          label: game.installed ? 'Play' : 'Install',
          icon: game.installed ? 'play_arrow' : 'download',
          kind: CssButtonKind.filled,
          onTap: game.installed ? () => _start(context) : onInstall,
        );
      }
      return ValueListenableBuilder(
        valueListenable: session.phase,
        builder: (context, phase, _) {
          if (phase == _Phase.starting) {
            return CssButton(
              label: 'Launching…',
              kind: CssButtonKind.filled,
              enabled: false,
              onTap: null,
            );
          }
          if (phase == _Phase.running) {
            return CssButton(
              label: 'Stop',
              kind: CssButtonKind.filled,
              onTap: () => _stop(context, session, force: false),
            );
          }
          return ValueListenableBuilder(
            valueListenable: session.killReady,
            builder: (context, ready, _) => CssButton(
              label: 'Kill',
              kind: CssButtonKind.filled,
              enabled: ready,
              onTap: ready ? () => _stop(context, session, force: true) : null,
            ),
          );
        },
      );
    },
  );
}
