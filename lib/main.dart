import 'package:material_ui/material_ui.dart';

import 'app.dart';
import 'art_cache.dart';
import 'css.dart';
import 'platform.dart' show askedToPlay;
import 'play_request.dart';
import 'plugins/plugins.dart';
import 'updates/app_log.dart';
import 'updates/updates.dart';
import 'theme/look.dart';
import 'tray.dart';

Future<void> main(List<String> args) async {
  if (args.contains('--no-css')) CssStyles.off = true;
  if (steamArgument(args) case final request?) return runSteamRequest(request);
  askedToPlay.value = playArgument(args);
  askedPage.value = pageArgument(args);
  WidgetsFlutterBinding.ensureInitialized();
  ArtCache.limit = ArtCache.maxMemoryBytes;
  await look.start();
  appLog.start();
  await css.load();
  // Whatever is wrong with them, Tintcade opens.
  await plugins
      .load()
      .timeout(const Duration(seconds: 3))
      .then((_) {}, onError: (Object error) => appLog.add('Plugins: $error'));
  runApp(const TintcadeApp());
  WidgetsBinding.instance.addPostFrameCallback((_) => appUpdates.started());
}
