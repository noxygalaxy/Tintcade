mod library;
use serde::{Deserialize, Serialize};
use std::fs;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use tauri::Manager;

const CONFIG_VERSION: u32 = 1;

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Config {
    version: u32,
    first_setup_completed: bool,
    accounts: Accounts,
    library: Library,
    appearance: Appearance,
    home: Home,
    sound: Sound,
    big_picture: BigPicture,
    startup: Startup,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            version: CONFIG_VERSION,
            first_setup_completed: false,
            accounts: Accounts::default(),
            library: Library::default(),
            appearance: Appearance::default(),
            home: Home::default(),
            sound: Sound::default(),
            big_picture: BigPicture::default(),
            startup: Startup::default(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase", default)]
struct Accounts {
    stores: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase", default)]
struct Library {
    hide_uninstalled: bool,
    hide_tools: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Appearance {
    #[serde(alias = "useGameBackground")]
    game_background_mode: GameBackgroundMode,
    theme: String,
    accent_source: String,
    custom_color: String,
    wallpaper: Wallpaper,
}

impl Default for Appearance {
    fn default() -> Self {
        Self {
            game_background_mode: GameBackgroundMode::Card,
            theme: "System".to_string(),
            accent_source: "Wallpaper".to_string(),
            custom_color: "#a4dfcd".to_string(),
            wallpaper: Wallpaper::default(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(from = "serde_json::Value")]
enum GameBackgroundMode {
    Card,
    #[serde(rename = "Full window")]
    FullWindow,
    #[serde(rename = "Half-height banner")]
    Banner,
}

impl From<serde_json::Value> for GameBackgroundMode {
    fn from(value: serde_json::Value) -> Self {
        match value.as_str() {
            Some("Full window") => Self::FullWindow,
            Some("Half-height banner") => Self::Banner,
            _ if value.as_bool() == Some(true) => Self::FullWindow,
            _ => Self::Card,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Wallpaper {
    name: String,
    color: String,
}

impl Default for Wallpaper {
    fn default() -> Self {
        Self {
            name: "Sample wallpaper".to_string(),
            color: "#d3bcfd".to_string(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Home {
    tile_size: String,
    recently_played: bool,
    favorites: bool,
    all_games: bool,
    background_music: bool,
}

impl Default for Home {
    fn default() -> Self {
        Self {
            tile_size: "Medium".to_string(),
            recently_played: true,
            favorites: true,
            all_games: true,
            background_music: true,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase", default)]
struct Sound {
    ui_sounds: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct BigPicture {
    volume: u8,
    start_in_big_picture: bool,
}

impl Default for BigPicture {
    fn default() -> Self {
        Self {
            volume: 35,
            start_in_big_picture: false,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
struct Startup {
    open_at_login: bool,
    minimize_to_tray: bool,
    when_game_launches: String,
}

impl Default for Startup {
    fn default() -> Self {
        Self {
            open_at_login: false,
            minimize_to_tray: false,
            when_game_launches: "Minimize launcher".to_string(),
        }
    }
}

fn one_of(value: &str, options: &[&str], fallback: &str) -> String {
    if options.contains(&value) {
        value.to_string()
    } else {
        fallback.to_string()
    }
}

fn is_hex_color(value: &str) -> bool {
    value.len() == 7
        && value.starts_with('#')
        && value[1..].chars().all(|c| c.is_ascii_hexdigit())
}

fn is_rgb_color(value: &str) -> bool {
    let Some(inner) = value.strip_prefix("rgb(").and_then(|v| v.strip_suffix(')')) else {
        return false;
    };
    let parts: Vec<&str> = inner.split(',').map(str::trim).collect();
    parts.len() == 3
        && parts
            .iter()
            .all(|part| !part.is_empty() && part.len() <= 3 && part.chars().all(|c| c.is_ascii_digit()) && part.parse::<u16>().is_ok_and(|n| n <= 255))
}

fn text(value: &str, fallback: &str, max_chars: usize) -> String {
    let trimmed = value.trim();
    if trimmed.is_empty() {
        fallback.to_string()
    } else {
        trimmed.chars().take(max_chars).collect()
    }
}

impl Config {
    fn normalize(mut self) -> Self {
        self.version = CONFIG_VERSION;

        let mut stores: Vec<String> = Vec::new();
        for store in self.accounts.stores {
            if matches!(store.as_str(), "Steam" | "Epic") && !stores.contains(&store) {
                stores.push(store);
            }
        }
        self.accounts.stores = stores;

        self.appearance.theme = one_of(&self.appearance.theme, &["Light", "Dark", "System"], "System");
        self.appearance.accent_source = one_of(
            &self.appearance.accent_source,
            &["Wallpaper", "Custom color"],
            "Wallpaper",
        );
        let custom = self.appearance.custom_color.trim().to_ascii_lowercase();
        self.appearance.custom_color = if is_hex_color(&custom) {
            custom
        } else {
            Appearance::default().custom_color
        };
        let wallpaper_name = text(&self.appearance.wallpaper.name, "Sample wallpaper", 80);
        self.appearance.wallpaper.name = wallpaper_name;
        let wallpaper_color = self.appearance.wallpaper.color.trim().to_string();
        self.appearance.wallpaper.color = if is_hex_color(&wallpaper_color) || is_rgb_color(&wallpaper_color) {
            wallpaper_color
        } else {
            Wallpaper::default().color
        };

        self.home.tile_size = one_of(&self.home.tile_size, &["Small", "Medium", "Large"], "Medium");

        self.big_picture.volume = self.big_picture.volume.min(100);

        self.startup.when_game_launches = one_of(
            &self.startup.when_game_launches,
            &["Keep launcher open", "Minimize launcher", "Hide in tray"],
            "Minimize launcher",
        );

        self
    }
}

fn config_path(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    app.path()
        .config_dir()
        .map(|dir| dir.join("Tintcade").join("config.json"))
        .map_err(|error| format!("Could not find the config folder: {error}"))
}

fn load_from_file(path: &Path) -> Result<Config, String> {
    let text = match fs::read_to_string(path) {
        Ok(text) => text,
        Err(error) if error.kind() == ErrorKind::NotFound => return Ok(Config::default()),
        Err(error) => return Err(format!("Could not read the config file: {error}")),
    };
    match serde_json::from_str::<Config>(&text) {
        Ok(config) => Ok(config.normalize()),
        Err(_) => {
            let backup = path.with_extension("invalid.json");
            let _ = fs::copy(path, backup);
            Ok(Config::default())
        }
    }
}

fn save_to_file(path: &Path, config: &Config) -> Result<(), String> {
    let dir = path
        .parent()
        .ok_or_else(|| "The config path has no folder.".to_string())?;
    fs::create_dir_all(dir).map_err(|error| format!("Could not create the config folder: {error}"))?;
    let json = serde_json::to_string_pretty(config)
        .map_err(|error| format!("Could not encode the config: {error}"))?;
    let temp = path.with_extension("json.tmp");
    fs::write(&temp, format!("{json}\n"))
        .map_err(|error| format!("Could not write the config file: {error}"))?;
    fs::rename(&temp, path).map_err(|error| {
        let _ = fs::remove_file(&temp);
        format!("Could not replace the config file: {error}")
    })
}

#[tauri::command]
fn load_config(app: tauri::AppHandle) -> Result<Config, String> {
    let path = config_path(&app)?;
    load_from_file(&path)
}

#[tauri::command]
fn save_config(app: tauri::AppHandle, config: Config) -> Result<Config, String> {
    let config = config.normalize();
    let path = config_path(&app)?;
    save_to_file(&path, &config)?;
    Ok(config)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_path(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("tintcade-test-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        dir.join("config.json")
    }

    #[test]
    fn saves_and_loads() {
        let path = temp_path("roundtrip");
        let mut config = Config::default().normalize();
        config.accounts.stores = vec!["Steam".into(), "Epic".into(), "Steam".into(), "Other".into()];
        config.appearance.theme = "Light".into();
        config.appearance.game_background_mode = GameBackgroundMode::Banner;
        config.big_picture.volume = 80;
        config.startup.when_game_launches = "Hide in tray".into();

        save_to_file(&path, &config).unwrap();
        assert!(path.exists());
        let loaded = load_from_file(&path).unwrap();
        assert_eq!(loaded.accounts.stores, vec!["Steam", "Epic"]);
        assert_eq!(loaded.appearance.theme, "Light");
        assert_eq!(loaded.appearance.game_background_mode, GameBackgroundMode::Banner);
        assert_eq!(loaded.big_picture.volume, 80);
        assert_eq!(loaded.startup.when_game_launches, "Hide in tray");
    }

    #[test]
    fn migrates_game_background() {
        for (enabled, expected) in [(true, GameBackgroundMode::FullWindow), (false, GameBackgroundMode::Card)] {
            let appearance: Appearance = serde_json::from_value(serde_json::json!({"useGameBackground": enabled})).unwrap();
            assert_eq!(appearance.game_background_mode, expected);
        }
    }

    #[test]
    fn missing_file() {
        let path = temp_path("missing");
        let loaded = load_from_file(&path).unwrap();
        assert_eq!(loaded.appearance.theme, "System");
        assert_eq!(loaded.big_picture.volume, 35);
        assert!(loaded.accounts.stores.is_empty());
    }

    #[test]
    fn bad_values() {
        let path = temp_path("invalid");
        fs::create_dir_all(path.parent().unwrap()).unwrap();
        fs::write(&path, "not json").unwrap();
        let loaded = load_from_file(&path).unwrap();
        assert_eq!(loaded.appearance.theme, "System");
        assert!(path.with_extension("invalid.json").exists());

        let mut config = Config::default();
        config.appearance.custom_color = "red".into();
        config.appearance.wallpaper.color = "rgb(12, 34, 56)".into();
        config.home.tile_size = "Huge".into();
        config.big_picture.volume = 200;
        let normalized = config.normalize();
        assert_eq!(normalized.appearance.custom_color, "#a4dfcd");
        assert_eq!(normalized.appearance.wallpaper.color, "rgb(12, 34, 56)");
        assert_eq!(normalized.home.tile_size, "Medium");
        assert_eq!(normalized.big_picture.volume, 100);
    }
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_dialog::init())
        .invoke_handler(tauri::generate_handler![
            load_config, save_config, library::load_local_games, library::pick_game,
            library::update_local_game, library::launch_game, library::show_game_folder
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
