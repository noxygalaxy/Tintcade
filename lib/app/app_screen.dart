import 'dart:async';
import 'dart:io' show Platform;
import 'dart:math' as math;
import 'dart:ui' show AppExitResponse, AppExitType;

import 'package:audioplayers/audioplayers.dart';
import 'package:flutter/services.dart'
    show HardwareKeyboard, KeyDownEvent, KeyEvent, LogicalKeyboardKey,
        ServicesBinding;
import 'package:material_ui/material_ui.dart';

import '../playtime/log.dart' show playtimeStore;
import '../playtime/tracker.dart' show withPlaytimes;
import '../plugins/games.dart' show pluginGamesChanged;
import '../plugins/plugins.dart' show plugins;
import '../updates/updates.dart' show appUpdates;
import '../app_history.dart';
import '../css.dart';
import '../art_cache.dart';
import '../autostart.dart';
import '../background.dart';
import '../couch_mode/scale.dart' show couchMode;
import '../couch_mode/screen.dart' show couchScreen;
import '../config.dart';
import '../epic.dart';
import '../game_library.dart';
import '../game_mode.dart';
import '../game_mode_start.dart' show switchToDesktop, switchToSteam;
import '../l10n/l10n.dart' show words;
import '../notifications.dart';
import '../pages.dart';
import '../pages/dialogs/steam_login_dialog.dart';
import '../pages/reader.dart';
import '../play_request.dart';
import '../platform.dart'
    show errorText, listenToWindow, setTray, trimMemory;
import '../tray.dart';
import '../setup.dart';
import '../speed_limit.dart';
import '../game_action.dart' show anyGameActive, gameSessions, runningGames;
import '../steam.dart';
import '../steam_deck.dart' show ownSession, saveBattery, steamSession;
import '../theme/access.dart';
import '../tokens.dart';
import 'brand.dart';
import 'brand_intro.dart';
import 'library_merge.dart';
import 'loading_screen.dart';
import 'mark_view.dart';
import 'shell.dart';
import 'sound_button.dart';
import 'welcome_intro.dart';

/// What is shown: a page, a game's own page, or a page over them.
class _Where {
  const _Where(this.page, [this.detail, this.inside]);
  final String page;
  final _Detail? detail;
  final InsideEntry? inside;

  @override
  bool operator ==(Object other) =>
      other is _Where &&
      other.page == page &&
      other.detail == detail &&
      other.inside == inside;

  @override
  int get hashCode => Object.hash(page, detail, inside);
}

class _Detail {
  const _Detail({required this.id, required this.origin, required this.trigger});
  final int id;
  final String origin;
  final String trigger;
}

class AppScreen extends StatefulWidget {
  const AppScreen({super.key});

  @override
  State<AppScreen> createState() => _AppScreenState();
}

class _AppScreenState extends State<AppScreen> {
  Phase _phase = Phase.loading;
  String _page = 'Home';
  String? _previousPage;
  _Detail? _detail;
  InsideEntry? _inside;
  Config? _config;
  List<Game> _games = [];
  bool _gamesLoaded = false;
  bool _installingGameMode = false;
  String _loadError = '';
  int _libraryVersion = 0;
  int _loadToken = 0;
  BrandPose? _brand;
  bool _brandFall = false;
  Size _size = const Size(1280, 720);
  double _coverScale = 1;
  double _shrinkScale = 1;
  Timer? _fadeTimer;
  Timer? _pageTimer;

  // Loads a whole media framework, so only once there is music to play.
  AudioPlayer? _player;
  StreamSubscription<PlayerState>? _playerSub;
  Future<void>? _sourceReady;
  bool _audioOk = true;
  bool _playing = false;
  bool _userPaused = false;
  bool _musicSyncing = false;
  late final AppLifecycleListener _lifecycle;
  Timer? _steamWatch;
  DateTime? _requestsAt;
  late final VoidCallback _stopPlaying;
  Timer? _idleTimer;
  Timer? _trimTimer;

  /// Whether only the tray icon is left of the window.
  Timer? _quitTimer;
  String? _steamStamp;
  bool _steamPromptOpen = false;
  bool _profileOpen = false;
  String? _lastSteamClientError;
  Future<void> _saving = Future.value();

  @override
  void initState() {
    super.initState();
    insidePages.host = _openInside;
    _lifecycle = AppLifecycleListener(
      onHide: _releaseMemory,
      // Another window, mostly the game, is in use.
      onInactive: () {
        _idleTimer?.cancel();
        _idleTimer = Timer(const Duration(seconds: 10), _releaseMemory);
      },
      onResume: () {
        _idleTimer?.cancel();
        // The style sheet may just have been changed in an editor.
        unawaited(css.load());
      },
      onExitRequested: () async {
        plugins.stop();
        await Future.wait([
          _saving,
          steamClient.configure(enabled: false, source: steamSourceIntegrated),
        ]);
        return AppExitResponse.exit;
      },
    );
    steamClient.addListener(_checkSteamClient);
    _pinProgress();
    listenToWindow(
      onClosed: _onWindowClosed,
      onShown: _onWindowShown,
      onQuit: _quit,
      onPage: (page) => askedPage.value = page,
      onRequest: runGameRequest,
    );
    askedPage.addListener(_openAskedPage);
    backgroundWork.addListener(_quitWhenIdle);
    pluginGamesChanged.addListener(_reloadLibrary);
    playtimeStore.addListener(_showPlaytimes);
    otherSound.addListener(_syncMusic);
    gameSessions.addListener(_syncMusic);
    gameSessions.addListener(_refreshTray);
    SteamOverlaySession.recording.addListener(_refreshTray);
    windowClosed.value = false;
    couchMode.value = false;
    HardwareKeyboard.instance.addHandler(_onKey);
    _stopPlaying = servePlayRequests(
      context: () => mounted && _phase == Phase.complete ? context : null,
      games: () => _gamesLoaded ? _games : null,
    );
    _loadConfig();
  }

  bool _onKey(KeyEvent event) {
    if (event is! KeyDownEvent ||
        event.logicalKey != LogicalKeyboardKey.f11 ||
        _phase != Phase.complete) {
      return false;
    }
    _setCouchMode(!couchMode.value);
    return true;
  }

  void _setCouchMode(bool on) {
    if (on == couchMode.value) return;
    if (!on && ownSession) {
      unawaited(_leaveSession(switchToDesktop));
      return;
    }
    setState(() {
      couchMode.value = on;
      _previousPage = null;
      _profileOpen = false;
    });
    unawaited(on
        ? couchScreen.enter(_config!.tvScreen, _config!.tvResolution)
        : couchScreen.leave());
    // Everything that was shown until now is gone.
    WidgetsBinding.instance.addPostFrameCallback((_) => _releaseMemory());
  }

  Future<void> _leaveSession(Future<void> Function() go) async {
    await _saving;
    try {
      await go();
    } catch (error) {
      notifications.notify(
        title: 'Game Mode',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  Future<void> _setAutostart(bool on) async {
    try {
      await setAutostart(on);
    } catch (error) {
      notifications.notify(
        title: 'Start with computer',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  void _onWindowClosed() {
    windowClosed.value = true;
    unawaited(_syncMusic());
    _quitWhenIdle();
  }

  void _onWindowShown() {
    windowClosed.value = false;
    _quitTimer?.cancel();
    unawaited(_syncMusic());
  }

  /// Without a window Tintcade only stays for a game or a download. The tray
  /// icon starts it again.
  void _quitWhenIdle() {
    _quitTimer?.cancel();
    if (!windowClosed.value || backgroundWork.busy) return;
    _quitTimer = Timer(const Duration(seconds: 2), _quit);
  }

  Future<void> _quit() async {
    await couchScreen.restore();
    await ServicesBinding.instance.exitApplication(AppExitType.cancelable);
  }

  void _releaseMemory() {
    _idleTimer?.cancel();
    ArtCache.releaseMemory();
    _trimSoon();
  }

  /// Once Dart has let go of what was used until now.
  void _trimSoon() {
    _trimTimer?.cancel();
    _trimTimer = Timer(const Duration(seconds: 3), trimMemory);
  }

  AudioPlayer _audio() {
    final existing = _player;
    if (existing != null) return existing;
    final player = _player = AudioPlayer();
    _sourceReady = () async {
      try {
        await player.setReleaseMode(ReleaseMode.loop);
        await player.setSource(AssetSource('music/home.mp3'));
      } catch (_) {
        _audioOk = false;
      }
    }();
    _playerSub = player.onPlayerStateChanged.listen((state) {
      if (!mounted) return;
      final playing = state == PlayerState.playing;
      if (playing != _playing) setState(() => _playing = playing);
    }, onError: (_) {});
    return player;
  }

  double get _volume =>
      ((_config?.volume ?? 100) / 100).clamp(0.0, 1.0).toDouble();

  Future<void> _startMusic() async {
    if (!_audioOk) return;
    try {
      final player = _audio();
      await _sourceReady;
      if (!_audioOk || _userPaused) return;
      await player.setVolume(_volume);
      await player.resume();
    } catch (_) {
      if (mounted) setState(() => _playing = false);
    }
  }

  bool get _silent => otherSound.busy || anyGameActive;

  Future<void> _syncMusic() async {
    final config = _config;
    if (config == null || _musicSyncing) return;
    _musicSyncing = true;
    final silent = _silent;
    try {
      try {
        await _player?.setVolume(_volume);
      } catch (_) {
        _audioOk = false;
      }
      if (windowClosed.value || !config.home.backgroundMusic) {
        if (!windowClosed.value) _userPaused = false;
        try {
          await _player?.pause();
        } catch (_) {}
        return;
      }
      if (_silent) {
        try {
          await _player?.pause();
        } catch (_) {}
        return;
      }
      final loading = _phase == Phase.loading || _phase == Phase.loadingFade;
      if (!loading && !_userPaused && !_playing) {
        await _startMusic();
      }
    } finally {
      _musicSyncing = false;
      // It may have begun or ended meanwhile.
      if (silent != _silent) unawaited(_syncMusic());
    }
  }

  void _toggleMusic() {
    if (_playing) {
      _userPaused = true;
      _player?.pause().catchError((_) {});
    } else {
      _userPaused = false;
      _startMusic();
    }
  }

  Future<void> _loadConfig() async {
    Config loaded;
    try {
      loaded = await loadConfig();
    } catch (_) {
      loaded = Config.defaultConfig;
    }
    notifications.enabled = loaded.soundNotifications;
    epicSpeedLimit = loaded.epicLimit;
    if (!mounted) return;
    setState(() => _config = loaded);
    appUpdates.begin(enabled: loaded.checkUpdates);
    if (loaded.firstSetupCompleted) {
      if (loaded.startInCouchMode || steamSession || ownSession) _setCouchMode(true);
      // Tintcade may have moved since.
      if (loaded.startup.openAtLogin) unawaited(_setAutostart(true));
    }
    unawaited(_loadLibrary());
    _checkLoadingDone();
    final ready = await GameMode.setup(() {
      _installingGameMode = true;
      _pinProgress();
    });
    if (!mounted) return;
    _installingGameMode = false;
    _pinProgress();
    if (!ready) {
      notifications.notify(
        title: 'GameMode unavailable',
        body: 'Games can still run. Install gamemode to enable it.',
        icon: 'error',
      );
    }
  }

  void _pinProgress() {
    final client = steamClient.value;
    final message = _installingGameMode
        ? 'Installing GameMode…'
        : client.message;
    final progress = client.progress;
    final settingUp = _phase == Phase.loading ||
        _phase == Phase.loadingFade ||
        _phase == Phase.setup;
    notifications.pinProgress(
      message ?? (settingUp ? 'Setting up Tintcade…' : null),
      progress,
    );
  }

  void _checkSteamClient() {
    _pinProgress();
    final error = steamClient.value.error;
    if (error == null) {
      _lastSteamClientError = null;
      return;
    }
    if (_phase != Phase.complete || error == _lastSteamClientError) return;
    _lastSteamClientError = error;
    notifications.notify(
      title: 'Steam client',
      body: error,
      icon: 'error',
    );
  }

  Future<void> _syncSteamClient(Config config) async {
    if (_phase != Phase.complete) return;
    await steamClient.configure(
      enabled: config.firstSetupCompleted && config.stores.contains('Steam'),
      source: config.startup.steamSource,
    );
  }

  /// Opens Steam in the background, once it is set up and someone has logged
  /// in to it.
  Future<void> _autoStartSteam() async {
    await _saving;
    final config = _config;
    if (!mounted ||
        !Platform.isLinux ||
        config == null ||
        !ownSession &&
            (!config.startup.steamAutoStart ||
                !config.stores.contains('Steam')) ||
        steamClient.value.error != null) {
      return;
    }
    try {
      if (await steamAccount() == null) return;
      await startSteamSilently();
    } catch (error) {
      notifications.notify(
        title: 'Could not open Steam',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  Future<void> _prepareSteamClient() async {
    if (_phase != Phase.complete) return;
    var config = _config;
    if (config == null) return;
    _steamWatch ??= Timer.periodic(
      const Duration(seconds: 5),
      (_) => unawaited(_checkSteamFiles()),
    );
    if (!config.stores.contains('Steam')) {
      unawaited(_syncSteamClient(config));
      return;
    }
    if (!config.startup.steamPromptDone) {
      final existing = findExistingSteamRoot();
      var source = steamSourceIntegrated;
      if (existing != null) {
        final useExisting = await _askSteamSource(existing);
        if (!mounted || useExisting == null) return;
        source = useExisting ? steamSourceExisting : steamSourceIntegrated;
      }
      config = config.copyWith(
        startup: config.startup.copyWith(
          steamSource: source,
          steamPromptDone: true,
        ),
      );
      _changeConfig(config);
      unawaited(_askSteamLogin(config));
    } else if (config.startup.steamSource == steamSourceExisting &&
        findExistingSteamRoot() == null) {
      config = config.copyWith(
        startup: config.startup.copyWith(
          steamSource: steamSourceIntegrated,
          steamPromptDone: true,
        ),
      );
      _changeConfig(config);
    }
    await _syncSteamClient(config);
    await _autoStartSteam();
  }

  Future<bool?> _askSteamSource(String root) {
    if (_steamPromptOpen) return Future.value(null);
    _steamPromptOpen = true;
    return showDialog<bool>(
      context: context,
      barrierDismissible: false,
      builder: (context) => AlertDialog(
        elevation: 0,
        shadowColor: Colors.transparent,
        surfaceTintColor: Colors.transparent,
        backgroundColor: C.surfaceContainerHigh,
        title: const CssText('Use your installed Steam?'),
        content: CssText(
          'Tintcade found Steam at $root. Use your Steam instead of downloading Tintcade Steam into Apps?',
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(context, false),
            child: const CssText('Download Tintcade Steam'),
          ),
          FilledButton(
            onPressed: () => Navigator.pop(context, true),
            child: const CssText('Use installed Steam'),
          ),
        ],
      ),
    ).whenComplete(() => _steamPromptOpen = false);
  }

  Future<void> _askSteamLogin(Config config) async {
    await _saving;
    if (!mounted || await steamAccount() != null || !mounted) return;
    if (!await askSteamLogin(context)) return;
    try {
      await openSteamLogin(
        config.startup.steamSource,
        closeAfter: couchMode.value,
      );
    } catch (error) {
      notifications.notify(
        title: 'Could not open Steam',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  /// Tells about friend requests that came in since the last look.
  Future<void> _checkFriendRequests() async {
    final config = _config;
    final last = _requestsAt;
    final now = DateTime.now();
    if (config?.stores.contains('Steam') != true ||
        !notifications.enabled ||
        last != null && now.difference(last) < const Duration(minutes: 5)) {
      return;
    }
    _requestsAt = now;
    try {
      final people = await steamPeople();
      if (people == null) return;
      final fresh = await newSteamRequests(people);
      if (!mounted || fresh.isEmpty) return;
      notifications.notify(
        title: fresh.length == 1
            ? 'Friend request'
            : '${fresh.length} friend requests',
        body: fresh.length == 1
            ? '${fresh.single.name} wants to be your friend on Steam.'
            : 'Open Friends to see who wants to be your friend on Steam.',
        icon: 'person_add',
        target: (page: 'Friends', id: ''),
      );
    } catch (_) {
      // Looked at again later.
    }
  }

  /// Logging in, switching accounts and buying games all happen in Steam, so
  /// its files tell when the library is out of date.
  Future<void> _checkSteamFiles() async {
    if (saveBattery.value && anyGameActive) return;
    unawaited(_checkFriendRequests());
    if (_config?.startup.steamWebHelperOff == true) {
      unawaited(keepSteamBrowserOff());
    }
    if (_config?.stores.contains('Steam') != true) return;
    final String stamp;
    try {
      stamp = await steamFilesStamp();
    } catch (_) {
      return;
    }
    final before = _steamStamp;
    _steamStamp = stamp;
    if (mounted && before != null && before != stamp) _reloadLibrary();
  }

  void _preloadArt(List<Game> games) {
    // Nobody waits for them. They arrive during the intro.
    unawaited(ArtCache.preloadAll(artUrls(games)));
    setState(() => _gamesLoaded = true);
    _checkLoadingDone();
  }

  Future<void> _loadLibrary({bool again = false}) async {
    final token = ++_loadToken;
    if (mounted) {
      setState(() {
        _loadError = '';
      });
    }
    try {
      final config = _config;
      final epicSoon = config?.stores.contains('Epic') == true
          ? loadEpicLibrary() : Future.value(<EpicEntry>[]);
      // It is waited for below, unless something else fails first.
      epicSoon.ignore();
      final steamArtForEpic = config?.library.steamArtForEpic ?? true;
      final ignoreTintcadeSystem =
          config?.library.ignoreTintcadeSystem ?? false;
      final ownedSteamGames = config?.stores.contains('Steam') ?? false;
      final result = await loadGames(
        epic: epicSoon,
        useSteamArtForEpic: steamArtForEpic,
        ignoreTintcadeSystem: ignoreTintcadeSystem,
        ownedSteamGames: ownedSteamGames,
      );
      final epic = await epicSoon;
      if (!mounted || token != _loadToken) return;
      setState(() {
        _games = result.games;
        // Only now, since this makes the pages ask for the details of these.
        if (again) _libraryVersion += 1;
      });
      if (result.steamError.isNotEmpty) {
        notifications.notify(
          title: 'Steam',
          body: result.steamError,
          icon: 'error',
        );
      }
      _preloadArt(result.games);
      unawaited(_resolveEpicSteamMatches(epic, token));
      refreshSteamGames(
        epic: epicSoon,
        useSteamArtForEpic: steamArtForEpic,
        ignoreTintcadeSystem: ignoreTintcadeSystem,
        ownedSteamGames: ownedSteamGames,
      ).then((fresh) {
        if (!mounted || token != _loadToken || fresh == null) return;
        setState(() {
          _games = mergeFresh(_games, fresh.games);
        });
        ArtCache.preloadAll(artUrls(fresh.games));
      }).catchError((Object error) {
        if (!mounted || token != _loadToken || result.steamCount > 0) return;
        notifications.notify(
          title: 'Steam',
          body: errorText(error),
          icon: 'error',
        );
      });
    } catch (error) {
      if (!mounted || token != _loadToken) return;
      final message = errorText(error);
      setState(() {
        if (again) _libraryVersion += 1;
        _loadError = message;
        _gamesLoaded = true;
      });
      notifications.notify(
        title: 'Library',
        body: message,
        icon: 'error',
      );
      _checkLoadingDone();
    }
  }

  Future<void> _resolveEpicSteamMatches(List<EpicEntry> epic, int token) async {
    if (_config?.library.steamArtForEpic != true) return;
    final queue = [
      for (final entry in epic)
        if (_games.any((game) =>
            game.epic?.app == entry.app &&
            game.store == 'Epic' &&
            game.steamAppId == null))
          entry,
    ];
    if (queue.isEmpty) return;
    final found = <String, int>{};
    // Several at once, since each change draws the whole library again.
    void apply() {
      if (found.isEmpty || !mounted || token != _loadToken) return;
      final ids = Map.of(found);
      found.clear();
      final changed = <Game>[];
      setState(() {
        _games = [
          for (final game in _games)
            if (ids[game.epic?.app] case final appid?
                when game.store == 'Epic' && game.steamAppId == null)
              () {
                final next = game.copyWith(
                  steamAppId: appid,
                  art: steamStoreArt(
                    appid,
                    logo: game.epic?.logo,
                    icon: game.art.icon,
                  ),
                );
                changed.add(next);
                return next;
              }()
            else
              game,
        ];
      });
      ArtCache.preloadAll(artUrls(changed));
    }

    Future<void> worker() async {
      while (true) {
        if (!mounted || token != _loadToken || queue.isEmpty) return;
        if (_config?.library.steamArtForEpic != true) return;
        final entry = queue.removeAt(0);
        final appid = await matchSteamStoreTitle(entry.title);
        if (appid == null) continue;
        found[entry.app] = appid;
        if (found.length >= 12) apply();
      }
    }

    await Future.wait([for (var i = 0; i < 4; i++) worker()]);
    apply();
  }

  (List<Game>, List<Game>)? _ownGames;

  /// The same list every time, as long as the games are the same.
  List<Game> _shownGames() {
    if (_config!.library.allSteamAccounts) return _games;
    final last = _ownGames;
    if (last != null && identical(last.$1, _games)) return last.$2;
    final own = _games.where((game) => !game.elsewhere).toList();
    _ownGames = (_games, own);
    return own;
  }

  void _checkLoadingDone() {
    if (_phase == Phase.loading && _config != null && _gamesLoaded) {
      _setPhase(Phase.loadingFade);
    }
  }

  void _setPhase(Phase next) {
    if (!mounted) return;
    setState(() => _phase = next);
    _pinProgress();
    if (next == Phase.complete) {
      unawaited(_refreshTray());
      _openAskedPage();
      unawaited(_prepareSteamClient());
    }
    if (next == Phase.loadingFade) {
      _fadeTimer?.cancel();
      _fadeTimer = Timer(const Duration(milliseconds: 420), _afterLoadingFade);
    }
  }

  void _afterLoadingFade() {
    if (!mounted || _phase != Phase.loadingFade) return;
    if (_config?.firstSetupCompleted == true) {
      setState(() {
        _brand = brandPoseFor(_size);
        _brandFall = true;
        _phase = Phase.branding;
      });
      _pinProgress();
    } else {
      _setPhase(Phase.welcome);
    }
  }

  void _start() {
    if (_phase != Phase.welcome) return;
    final markHeight = markHeightFor(_size.height);
    final dropWidth = markHeight * 0.75;
    final scale = 6 * math.sqrt(_size.width * _size.width +
            _size.height * _size.height) /
        dropWidth;
    _coverScale = scale;
    _shrinkScale = scale * 0.24;
    _setPhase(Phase.expanding);
  }

  void _onMarkPhaseEnd(String name) {
    switch (name) {
      case 'cover':
        _setPhase(Phase.dimming);
      case 'soften-fill':
        _setPhase(Phase.setup);
      case 'restore-fill':
        _setPhase(Phase.shrinking);
      case 'uncover':
        _startBranding();
    }
  }

  void _startBranding() {
    if (!mounted) return;
    setState(() {
      _brand = brandPoseFor(_size);
      _brandFall = false;
      _phase = Phase.branding;
    });
    _pinProgress();
  }

  void _switchPage(String next) {
    if (next == _page) return;
    _trimSoon();
    final reduced = MediaQuery.of(context).disableAnimations;
    setState(() {
      _previousPage = reduced ? null : _page;
      _page = next;
    });
    _pageTimer?.cancel();
    if (_previousPage != null) {
      _pageTimer = Timer(const Duration(milliseconds: 360), () {
        if (mounted && _previousPage != null) {
          setState(() => _previousPage = null);
        }
      });
    }
  }

  void _openGame(int id, String trigger) {
    _goTo(_Where(
      'Library',
      _Detail(id: id, origin: _page, trigger: trigger),
    ));
  }

  void _back() {
    final detail = _detail;
    if (detail == null) return;
    final origin = _Where(detail.origin);
    if (appHistory.last?.from == origin && !couchMode.value) {
      appHistory.back();
    } else {
      _goTo(origin);
    }
  }

  _Where get _where => _Where(_page, _detail, _inside);

  void _show(_Where where) {
    if (!mounted) return;
    setState(() {
      _detail = where.detail;
      _inside = where.inside;
    });
    _switchPage(where.page);
  }

  void _goTo(_Where next) {
    final from = _where;
    if (next == from) return;
    if (!couchMode.value) {
      appHistory.add(HistoryStep(
        owner: this,
        from: from,
        back: () => _show(from),
        forward: () => _show(next),
      ));
    }
    _show(next);
  }

  /// Another page, with the game that was open in the library left as it is.
  void _navigate(String page) =>
      _goTo(_Where(page, page == 'Library' ? null : _detail));

  /// Couch mode has no place for pages of others.
  bool _openInside(InsideEntry entry) {
    if (!mounted || _phase != Phase.complete || couchMode.value) return false;
    _goTo(_Where(_page, _detail, entry));
    return true;
  }

  void _openAskedPage() {
    final page = askedPage.value;
    if (page == null || !mounted || _phase != Phase.complete) return;
    askedPage.value = null;
    if (page == couchModePage) return _setCouchMode(true);
    setState(() => _profileOpen = false);
    _navigate(page);
  }

  (List<Game>, Config, String, String, bool?)? _trayFor;
  String? _trayMenu;

  String _trayText() => trayMenu(
        _shownGames(),
        _config!,
        running: runningGames,
        recording: SteamOverlaySession.recording.value,
      );

  Future<void> _refreshTray() async {
    final config = _config;
    if (_phase != Phase.complete ||
        config == null ||
        !config.startup.minimizeToTray) {
      return;
    }
    final now = (
      _shownGames(),
      config,
      words.language,
      runningGames.map(playKey).join(' '),
      SteamOverlaySession.recording.value,
    );
    if (now == _trayFor) return;
    _trayFor = now;
    final menu = _trayText();
    if (menu == _trayMenu) return;
    _trayMenu = menu;
    await showTray(menu);
  }

  Future<void> _setTray(bool on) async {
    _trayFor = null;
    _trayMenu = null;
    if (!on) return unawaited(setTray(null));
    final menu = _trayMenu = _trayText();
    if (await showTray(menu) || !mounted) return;
    notifications.notify(
      title: 'No system tray',
      body: 'Your desktop does not show tray icons, '
          'so closing the window quits Tintcade.',
      icon: 'error',
    );
  }

  void _changeConfig(Config next) {
    final epicChanged = _config?.stores.contains('Epic') != next.stores.contains('Epic');
    final steamChanged =
        _config?.stores.contains('Steam') != next.stores.contains('Steam');
    final steamArtChanged =
        _config?.library.steamArtForEpic != next.library.steamArtForEpic;
    final ignoreTintcadeChanged = _config?.library.ignoreTintcadeSystem !=
        next.library.ignoreTintcadeSystem;
    final webHelperChanged = _config != null &&
        _config!.startup.steamWebHelperOff != next.startup.steamWebHelperOff;
    final steamAutoStarted = _config?.startup.steamAutoStart == false &&
        next.startup.steamAutoStart;
    notifications.enabled = next.soundNotifications;
    epicSpeedLimit = next.epicLimit;
    unawaited(_syncSteamClient(next));
    if (_config?.startup.openAtLogin != next.startup.openAtLogin) {
      unawaited(_setAutostart(next.startup.openAtLogin));
    }
    if (_config?.startup.minimizeToTray != next.startup.minimizeToTray) {
      unawaited(_setTray(next.startup.minimizeToTray));
    }
    setState(() => _config = next);
    if (epicChanged || steamChanged || steamArtChanged || ignoreTintcadeChanged) {
      _reloadLibrary();
    }
    _saving = _saving.then((_) async {
      try {
        await saveConfig(next);
      } catch (error) {
        notifications.notify(
          title: 'Could not save settings',
          body: errorText(error),
          icon: 'error',
        );
        return;
      }
      if (webHelperChanged) unawaited(_restartSteam(next));
      if (steamAutoStarted) unawaited(_autoStartSteam());
    });
  }

  /// Steam only keeps running without its web helper, or with it, for good
  /// when it was started that way.
  Future<void> _restartSteam(Config config) async {
    try {
      await steamClient.restart(
        source: config.startup.steamSource,
        onWaiting: () async {
          notifications.notify(
            title: 'Steam restarts after your game',
            body: 'The Steam Web Helper setting is fully applied then.',
          );
          await setSteamWebHelperRunning(!config.startup.steamWebHelperOff);
        },
      );
    } catch (error) {
      notifications.notify(
        title: 'Could not restart Steam',
        body: errorText(error),
        icon: 'error',
      );
    }
  }

  /// A game that Tintcade counts was just closed.
  Future<void> _showPlaytimes() async {
    try {
      final log = await playtimeStore.read();
      if (mounted) {
        setState(() => _games = withPlaytimes(_games, log, live: true));
      }
    } catch (_) {
      // They are read again with the library.
    }
  }

  void _reloadLibrary() {
    _loadLibrary(again: true);
  }

  @override
  void dispose() {
    insidePages.host = null;
    askedPage.removeListener(_openAskedPage);
    _stopPlaying();
    appHistory.leave(this);
    steamClient.removeListener(_checkSteamClient);
    notifications.pinProgress(null);
    _lifecycle.dispose();
    unawaited(steamClient.configure(
      enabled: false,
      source: steamSourceIntegrated,
    ));
    _steamWatch?.cancel();
    _idleTimer?.cancel();
    _trimTimer?.cancel();
    _quitTimer?.cancel();
    backgroundWork.removeListener(_quitWhenIdle);
    pluginGamesChanged.removeListener(_reloadLibrary);
    playtimeStore.removeListener(_showPlaytimes);
    otherSound.removeListener(_syncMusic);
    gameSessions.removeListener(_syncMusic);
    gameSessions.removeListener(_refreshTray);
    SteamOverlaySession.recording.removeListener(_refreshTray);
    HardwareKeyboard.instance.removeHandler(_onKey);
    _fadeTimer?.cancel();
    _pageTimer?.cancel();
    _playerSub?.cancel();
    _player?.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    followConfig(_config);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      _syncMusic();
      unawaited(_refreshTray());
    });
    final reduced = MediaQuery.of(context).disableAnimations;
    return LayoutBuilder(
      builder: (context, constraints) {
        _size = Size(constraints.maxWidth, constraints.maxHeight);
        final markHeight = markHeightFor(_size.height);
        final markWidth = markHeight * 0.75;
        final activeIndex = pageLabels.indexOf(_page);

        final children = <Widget>[];

        if (_phase == Phase.welcome) {
          children.add(Positioned.fill(
            key: const ValueKey('intro'),
            child: WelcomeIntro(
              screenWidth: _size.width,
              screenHeight: _size.height,
              markHeight: markHeight,
              onStart: _start,
            ),
          ));
        }

        final markVisible = _phase == Phase.welcome ||
            _phase == Phase.expanding ||
            _phase == Phase.dimming ||
            _phase == Phase.setup ||
            _phase == Phase.restoring ||
            _phase == Phase.shrinking;
        if (markVisible) {
          children.add(Positioned(
            key: const ValueKey('mark'),
            left: (_size.width - markWidth) / 2,
            top: (_size.height - markHeight) / 2,
            width: markWidth,
            height: markHeight,
            child: MarkView(
              phase: _phase,
              coverScale: _coverScale,
              shrinkScale: _shrinkScale,
              screenHeight: _size.height,
              reducedMotion: reduced,
              onPhaseEnd: _onMarkPhaseEnd,
            ),
          ));
        }

        if (_phase == Phase.setup && _config != null) {
          children.add(Positioned.fill(
            key: const ValueKey('setup'),
            top: (720.0 - _size.height).clamp(0.0, 52.0),
            child: Setup(
              config: _config!,
              onChange: (next) {
                setState(() => _config = next);
                          },
              onFinish: (byPad) {
                _reloadLibrary();
                if (_config!.startup.openAtLogin) {
                  unawaited(_setAutostart(true));
                }
                if (_config!.startInCouchMode ||
                    byPad ||
                    steamSession ||
                    ownSession) {
                  _setCouchMode(true);
                }
                _setPhase(Phase.restoring);
              },
            ),
          ));
        }

        if (_phase == Phase.loading || _phase == Phase.loadingFade) {
          children.add(Positioned.fill(
            key: const ValueKey('loading'),
            child: LoadingScreen(
              fading: _phase == Phase.loadingFade,
              reducedMotion: reduced,
            ),
          ));
        }

        if (_phase == Phase.branding && _brand != null) {
          children.add(Positioned.fill(
            key: const ValueKey('brand'),
            child: BrandIntro(
              pose: _brand!,
              falling: _brandFall,
              screenHeight: _size.height,
              reducedMotion: reduced,
              onComplete: () => _setPhase(Phase.complete),
            ),
          ));
        }

        if (_phase == Phase.complete && _config != null) {
          children.add(Positioned.fill(
            key: const ValueKey('shell'),
            child: Shell(
              config: _config!,
              games: _shownGames(),
              otherAccounts: _games.any((game) => game.elsewhere),
              activeIndex: activeIndex,
              previousPage: _previousPage,
              detailId: _detail?.id,
              detailOrigin: _detail?.origin,
              detailTrigger: _detail?.trigger,
              onOpenGame: _openGame,
              onBack: _back,
              onChange: _changeConfig,
              onNavigate: _navigate,
              onSelectDock: (label) => _goTo(_Where(label)),
              inside: _inside,
              updateGames: (update) {
                setState(() => _games = update(_games));
              },
              loaded: _gamesLoaded,
              loadError: _loadError,
              libraryVersion: _libraryVersion,
              onReloadLibrary: _reloadLibrary,
              onCouchMode: () => _setCouchMode(true),
              couchMode: couchMode.value
                  ? (
                      onSelect: (page) => _goTo(_Where(page)),
                      onExit: () => _setCouchMode(false),
                      onQuit: () => unawaited(
                        ownSession ? _leaveSession(switchToSteam) : _quit(),
                      ),
                    )
                  : null,
              onProfileOpenChanged: (open) {
                if (!mounted || _profileOpen == open) return;
                setState(() => _profileOpen = open);
              },
            ),
          ));
        }

        final inShell = _phase == Phase.complete;
        final hideSound = _phase == Phase.loading ||
            _phase == Phase.loadingFade ||
            _phase == Phase.expanding ||
            _phase == Phase.dimming ||
            _phase == Phase.restoring ||
            _phase == Phase.shrinking ||
            _phase == Phase.branding;
        if (!hideSound && !_profileOpen && !(inShell && couchMode.value)) {
          children.add(Positioned(
            key: const ValueKey('sound'),
            right: 24,
            bottom: 24,
            child: SoundButton(playing: _playing, onTap: _toggleMusic),
          ));
        }

        children.add(Positioned(
          key: const ValueKey('notifications'),
          top: inShell ? 100 : 16,
          right: inShell && _size.width >= 520 ? L.margin : 16,
          width: math.min(340.0, math.max(0.0, _size.width - 32)),
          child: NotificationToasts(
            enabled: inShell && _config!.soundNotifications,
            soundEnabled: _config?.soundUiSounds ?? false,
            volume: (_config?.volume ?? 0) / 100,
          ),
        ));

        return SizedBox.expand(
          child: ColoredBox(
            // The user's styles may give the window behind it another look.
            color: css.active ? Colors.transparent : C.surface,
            child: Stack(children: children),
          ),
        );
      },
    );
  }
}

