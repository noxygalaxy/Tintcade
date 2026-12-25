import { invoke } from "@tauri-apps/api/core";

export type ThemeOption = "Light" | "Dark" | "System";
export type AccentSource = "Wallpaper" | "Custom color";
export type TileSize = "Small" | "Medium" | "Large";
export type LaunchBehavior =
  "Keep launcher open" | "Minimize launcher" | "Hide in tray";

export const gameBackgroundModes = [
  "Card",
  "Full window",
  "Half-height banner",
] as const;

export type AppearanceConfig = {
  gameBackgroundMode: (typeof gameBackgroundModes)[number];
  theme: ThemeOption;
  accentSource: AccentSource;
  customColor: string;
  wallpaper: {
    name: string;
    color: string;
  };
};

export type Config = {
  version: number;
  firstSetupCompleted: boolean;
  accounts: {
    stores: string[];
  };
  library: {
    hideUninstalled: boolean;
    hideTools: boolean;
  };
  appearance: AppearanceConfig;
  home: {
    tileSize: TileSize;
    recentlyPlayed: boolean;
    favorites: boolean;
    allGames: boolean;
    backgroundMusic: boolean;
  };
  sound: {
    uiSounds: boolean;
  };
  bigPicture: {
    volume: number;
    startInBigPicture: boolean;
  };
  startup: {
    openAtLogin: boolean;
    minimizeToTray: boolean;
    whenGameLaunches: LaunchBehavior;
  };
};

export const defaultConfig: Config = {
  version: 1,
  firstSetupCompleted: false,
  accounts: { stores: [] },
  library: { hideUninstalled: false, hideTools: false },
  appearance: {
    gameBackgroundMode: "Card",
    theme: "System",
    accentSource: "Wallpaper",
    customColor: "#a4dfcd",
    wallpaper: { name: "Sample wallpaper", color: "#d3bcfd" },
  },
  home: {
    tileSize: "Medium",
    recentlyPlayed: true,
    favorites: true,
    allGames: true,
    backgroundMusic: true,
  },
  sound: { uiSounds: false },
  bigPicture: { volume: 35, startInBigPicture: false },
  startup: {
    openAtLogin: false,
    minimizeToTray: false,
    whenGameLaunches: "Minimize launcher",
  },
};

const browserKey = "tintcade.config";

function record(value: unknown): Record<string, unknown> {
  return value !== null && typeof value === "object" && !Array.isArray(value)
    ? (value as Record<string, unknown>)
    : {};
}

function bool(value: unknown, fallback: boolean): boolean {
  return typeof value === "boolean" ? value : fallback;
}

function oneOf<T extends string>(
  value: unknown,
  options: readonly T[],
  fallback: T,
): T {
  return typeof value === "string" && options.includes(value as T)
    ? (value as T)
    : fallback;
}

function isHexColor(value: string): boolean {
  return /^#[0-9a-f]{6}$/i.test(value);
}

function isRgbColor(value: string): boolean {
  const match = /^rgb\(\s*([^,]+),\s*([^,]+),\s*([^)]+)\)$/.exec(value);
  return (
    match !== null &&
    match
      .slice(1)
      .every((part) => /^\d{1,3}$/.test(part.trim()) && Number(part) <= 255)
  );
}

function text(value: unknown, fallback: string, maxLength: number): string {
  if (typeof value !== "string") return fallback;
  const trimmed = value.trim();
  return trimmed ? Array.from(trimmed).slice(0, maxLength).join("") : fallback;
}

export function normalizeConfig(raw: unknown): Config {
  const root = record(raw);
  const accounts = record(root.accounts);
  const library = record(root.library);
  const appearance = record(root.appearance);
  const wallpaper = record(appearance.wallpaper);
  const home = record(root.home);
  const sound = record(root.sound);
  const bigPicture = record(root.bigPicture);
  const startup = record(root.startup);

  const stores: string[] = [];
  if (Array.isArray(accounts.stores)) {
    for (const store of accounts.stores) {
      if ((store === "Steam" || store === "Epic") && !stores.includes(store)) {
        stores.push(store);
      }
    }
  }

  const customColor =
    typeof appearance.customColor === "string"
      ? appearance.customColor.trim().toLowerCase()
      : "";
  const wallpaperColor =
    typeof wallpaper.color === "string" ? wallpaper.color.trim() : "";
  const volume = Number(bigPicture.volume);
  const backgroundMode =
    appearance.gameBackgroundMode ?? appearance.useGameBackground;

  return {
    version: 1,
    firstSetupCompleted: bool(root.firstSetupCompleted, false),
    accounts: { stores },
    library: {
      hideUninstalled: bool(
        library.hideUninstalled,
        defaultConfig.library.hideUninstalled,
      ),
      hideTools: bool(library.hideTools, defaultConfig.library.hideTools),
    },
    appearance: {
      gameBackgroundMode: oneOf(
        backgroundMode,
        gameBackgroundModes,
        backgroundMode === true ? "Full window" : "Card",
      ),
      theme: oneOf(appearance.theme, ["Light", "Dark", "System"], "System"),
      accentSource: oneOf(
        appearance.accentSource,
        ["Wallpaper", "Custom color"],
        "Wallpaper",
      ),
      customColor: isHexColor(customColor)
        ? customColor
        : defaultConfig.appearance.customColor,
      wallpaper: {
        name: text(wallpaper.name, "Sample wallpaper", 80),
        color:
          isHexColor(wallpaperColor) || isRgbColor(wallpaperColor)
            ? wallpaperColor
            : defaultConfig.appearance.wallpaper.color,
      },
    },
    home: {
      tileSize: oneOf(home.tileSize, ["Small", "Medium", "Large"], "Medium"),
      recentlyPlayed: bool(
        home.recentlyPlayed,
        defaultConfig.home.recentlyPlayed,
      ),
      favorites: bool(home.favorites, defaultConfig.home.favorites),
      allGames: bool(home.allGames, defaultConfig.home.allGames),
      backgroundMusic: bool(
        home.backgroundMusic,
        defaultConfig.home.backgroundMusic,
      ),
    },
    sound: {
      uiSounds: bool(sound.uiSounds, defaultConfig.sound.uiSounds),
    },
    bigPicture: {
      volume: Number.isFinite(volume)
        ? Math.min(100, Math.max(0, Math.round(volume)))
        : defaultConfig.bigPicture.volume,
      startInBigPicture: bool(
        bigPicture.startInBigPicture,
        defaultConfig.bigPicture.startInBigPicture,
      ),
    },
    startup: {
      openAtLogin: bool(startup.openAtLogin, defaultConfig.startup.openAtLogin),
      minimizeToTray: bool(
        startup.minimizeToTray,
        defaultConfig.startup.minimizeToTray,
      ),
      whenGameLaunches: oneOf(
        startup.whenGameLaunches,
        ["Keep launcher open", "Minimize launcher", "Hide in tray"],
        "Minimize launcher",
      ),
    },
  };
}

function inTauri(): boolean {
  return (
    typeof window !== "undefined" &&
    typeof (window as { __TAURI_INTERNALS__?: unknown }).__TAURI_INTERNALS__ ===
      "object"
  );
}

export async function loadConfig(): Promise<Config> {
  if (inTauri()) {
    return normalizeConfig(await invoke<unknown>("load_config"));
  }
  try {
    const saved = window.localStorage.getItem(browserKey);
    return normalizeConfig(saved ? JSON.parse(saved) : {});
  } catch {
    return defaultConfig;
  }
}

export async function saveConfig(config: Config): Promise<Config> {
  const normalized = normalizeConfig(config);
  if (inTauri()) {
    return normalizeConfig(
      await invoke<unknown>("save_config", { config: normalized }),
    );
  }
  window.localStorage.setItem(browserKey, JSON.stringify(normalized));
  return normalized;
}
