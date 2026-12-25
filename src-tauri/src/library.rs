use serde::{Deserialize, Serialize};
use std::collections::BTreeMap;
use std::fs;
use std::io::{ErrorKind, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use tauri_plugin_dialog::DialogExt;

#[derive(Clone, Debug, Deserialize, Serialize)]
pub struct LocalGame {
    id: u32,
    name: String,
    executable: PathBuf,
    #[serde(default)]
    favorite: bool,
    #[serde(default)]
    art: BTreeMap<String, String>,
}

#[derive(Default, Deserialize, Serialize)]
struct Library {
    games: Vec<LocalGame>,
}

fn path(app: &tauri::AppHandle) -> Result<PathBuf, String> {
    Ok(super::config_path(app)?.with_file_name("library.json"))
}

fn read(path: &Path) -> Result<Library, String> {
    match fs::File::open(path) {
        Ok(file) => {
            serde_json::from_reader(file).map_err(|e| format!("Could not read library.json: {e}"))
        }
        Err(e) if e.kind() == ErrorKind::NotFound => Ok(Library::default()),
        Err(e) => Err(format!("Could not open library.json: {e}")),
    }
}

fn update<T>(
    path: &Path,
    edit: impl FnOnce(&mut Library) -> Result<T, String>,
) -> Result<T, String> {
    let dir = path.parent().ok_or("Missing library directory.")?;
    fs::create_dir_all(dir).map_err(|e| e.to_string())?;
    let lock = fs::File::options()
        .create(true)
        .truncate(false)
        .read(true)
        .write(true)
        .open(path.with_extension("lock"))
        .map_err(|e| e.to_string())?;
    lock.lock().map_err(|e| e.to_string())?;
    let mut library = read(path)?;
    let result = edit(&mut library)?;
    let mut temp = tempfile::NamedTempFile::new_in(dir).map_err(|e| e.to_string())?;
    serde_json::to_writer_pretty(&mut temp, &library).map_err(|e| e.to_string())?;
    temp.write_all(b"\n")
        .and_then(|_| temp.as_file().sync_all())
        .map_err(|e| e.to_string())?;
    temp.persist(path)
        .map_err(|e| format!("Could not save library.json: {e}"))?;
    Ok(result)
}

#[derive(Clone, Copy, PartialEq)]
enum Runtime {
    Native,
    Wine,
}

fn runtime(path: &Path) -> Result<Runtime, String> {
    if !path.is_file() {
        return Err("The selected game executable is missing or is not a file.".into());
    }
    #[cfg(target_os = "linux")]
    {
        use std::io::Read;
        use std::os::unix::fs::PermissionsExt;
        let mut file = fs::File::open(path).map_err(|e| format!("Could not open game: {e}"))?;
        let mut magic = [0; 4];
        if file.read_exact(&mut magic).is_ok() && magic == *b"\x7fELF" {
            if file
                .metadata()
                .map_err(|e| e.to_string())?
                .permissions()
                .mode()
                & 0o111
                == 0
            {
                return Err(
                    "Enable execute permission on this Linux game file and try again.".into(),
                );
            }
            return Ok(Runtime::Native);
        }
    }
    if path
        .extension()
        .is_some_and(|ext| ext.eq_ignore_ascii_case("exe"))
    {
        return Ok(if cfg!(windows) {
            Runtime::Native
        } else {
            Runtime::Wine
        });
    }
    if cfg!(target_os = "linux") {
        Err("Choose a Linux game binary, AppImage, or Windows .exe.".into())
    } else {
        Err("Choose a game executable ending in .exe.".into())
    }
}

fn add(path: &Path, selected: &Path) -> Result<LocalGame, String> {
    let exe = selected
        .canonicalize()
        .map_err(|e| format!("Game executable is unavailable: {e}"))?;
    runtime(&exe)?;
    update(path, |library| {
        if let Some(game) = library.games.iter().find(|g| g.executable == exe) {
            return Ok(game.clone());
        }
        // Keep local IDs separate from the built-in demo catalog.
        let id = library
            .games
            .iter()
            .map(|g| g.id)
            .max()
            .unwrap_or(999)
            .checked_add(1)
            .ok_or("Library is full.")?;
        let game = LocalGame {
            id,
            name: exe
                .file_stem()
                .unwrap_or_default()
                .to_string_lossy()
                .into_owned(),
            executable: exe,
            favorite: false,
            art: BTreeMap::new(),
        };
        library.games.push(game.clone());
        Ok(game)
    })
}

#[tauri::command]
pub async fn load_local_games(app: tauri::AppHandle) -> Result<Vec<LocalGame>, String> {
    Ok(read(&path(&app)?)?.games)
}

#[tauri::command]
pub async fn pick_game(
    app: tauri::AppHandle,
    window: tauri::WebviewWindow,
) -> Result<Option<LocalGame>, String> {
    let dialog = app
        .dialog()
        .file()
        .set_parent(&window)
        .set_title("Add a game");
    // Native Linux games often have no filename extension.
    #[cfg(not(target_os = "linux"))]
    let dialog = dialog.add_filter("Windows executable", &["exe", "EXE"]);
    let selected = tauri::async_runtime::spawn_blocking(move || dialog.blocking_pick_file())
        .await
        .map_err(|e| e.to_string())?;
    let Some(file) = selected else {
        return Ok(None);
    };
    Ok(Some(add(
        &path(&app)?,
        &file.into_path().map_err(|e| e.to_string())?,
    )?))
}

#[tauri::command]
pub async fn update_local_game(
    app: tauri::AppHandle,
    id: u32,
    name: String,
    favorite: bool,
    art: BTreeMap<String, String>,
) -> Result<(), String> {
    update(&path(&app)?, |lib| {
        let game = lib
            .games
            .iter_mut()
            .find(|g| g.id == id)
            .ok_or("Unknown game.")?;
        game.name = super::text(&name, &game.name, 100);
        game.favorite = favorite;
        game.art = art;
        Ok(())
    })
}

fn find_executable(app: &tauri::AppHandle, id: u32) -> Result<PathBuf, String> {
    let game = read(&path(app)?)?
        .games
        .into_iter()
        .find(|g| g.id == id)
        .ok_or("Unknown game.")?;
    Ok(game.executable)
}

fn start(exe: &Path) -> Result<Child, String> {
    let runtime = runtime(exe)?;
    let mut command = match runtime {
        Runtime::Native => Command::new(exe),
        Runtime::Wine => {
            let mut command = Command::new("wine");
            command.arg(exe);
            command
        }
    };
    command
        .current_dir(exe.parent().ok_or("Missing game directory.")?)
        .spawn()
        .map_err(|e| {
            if runtime == Runtime::Wine && e.kind() == ErrorKind::NotFound {
                "Wine is required to run Windows games on this system. Install Wine and try again."
                    .into()
            } else {
                format!("Could not launch the game: {e}")
            }
        })
}

#[tauri::command]
pub async fn launch_game(app: tauri::AppHandle, id: u32) -> Result<(), String> {
    let mut child = start(&find_executable(&app, id)?)?;
    std::thread::spawn(move || {
        let _ = child.wait();
    });
    Ok(())
}

#[tauri::command]
pub async fn show_game_folder(app: tauri::AppHandle, id: u32) -> Result<(), String> {
    tauri_plugin_opener::reveal_item_in_dir(find_executable(&app, id)?).map_err(|e| e.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(target_os = "linux")]
    #[test]
    fn imports_and_runs_linux_binary() {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempfile::tempdir().unwrap();
        let db = dir.path().join("library.json");
        let binary = dir.path().join("Native Game");
        fs::copy("/bin/true", &binary).unwrap();
        let game = add(&db, &binary).unwrap();
        assert_eq!(read(&db).unwrap().games[0].id, game.id);
        assert!(start(&game.executable).unwrap().wait().unwrap().success());
        fs::set_permissions(&binary, fs::Permissions::from_mode(0o644)).unwrap();
        assert!(start(&binary).unwrap_err().contains("execute permission"));
        assert!(add(&db, &binary).is_err());
    }

    #[test]
    fn adds_once_and_reloads() {
        let dir = tempfile::tempdir().unwrap();
        let db = dir.path().join("library.json");
        let exe = dir.path().join("My Game.EXE");
        fs::write(&exe, []).unwrap();
        let game = add(&db, &exe).unwrap();
        assert_eq!(add(&db, &exe).unwrap().id, game.id);
        let entries = read(&db).unwrap().games;
        assert_eq!(entries.len(), 1);
        assert_eq!(entries[0].name, "My Game");
        assert_eq!(entries[0].executable, exe.canonicalize().unwrap());
        assert!(add(&db, &db).is_err());
    }
}
