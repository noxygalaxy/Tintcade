import { invoke, isTauri } from "@tauri-apps/api/core";

export const artSlots = [
  { key: "cover", label: "Cover", size: "600 × 900 px" },
  { key: "background", label: "Background", size: "3840 × 1240 px" },
  { key: "logo", label: "Logo", size: "1280 px wide or 720 px tall" },
  { key: "wide", label: "Wide cover", size: "920 × 430 px" },
  { key: "icon", label: "App icon", size: "256 × 256 px" },
] as const;
export type Artwork = Partial<Record<(typeof artSlots)[number]["key"], string>>;
export type CustomGame = {
  id: number;
  name: string;
  art: Artwork;
  favorite: boolean;
};
export type Game = CustomGame & {
  store: "Steam" | "Epic" | "Local";
  installed: boolean;
  lastPlayed?: string;
  playtime?: string;
  size?: string;
  description: string;
  genres: string[];
  achievements?: [number, number];
};

const details = [
  {
    description:
      "Follow a forgotten railway through the highlands. Restore each station and find a route across the valley.",
    genres: ["Adventure", "Exploration"],
  },
  {
    description:
      "Build a tiny island workshop and piece together machines from the parts that wash ashore.",
    genres: ["Puzzle", "Building"],
  },
  {
    description:
      "Race a solar glider through a shifting network of gates above the clouds.",
    genres: ["Racing", "Arcade"],
  },
];
const lastPlayed = [
  "2 hours ago",
  "Yesterday",
  "3 days ago",
  "Last week",
  "2 weeks ago",
  "3 weeks ago",
  "Last month",
  "Last month",
  "2 months ago",
  "3 months ago",
  "4 months ago",
  "5 months ago",
];
export const sampleGames: Game[] = lastPlayed.map((last, i) => ({
  ...details[i % details.length],
  id: i + 1,
  name: `Game ${i + 1}`,
  store: i % 2 ? "Epic" : "Steam",
  favorite: i % 3 === 0,
  art: {},
  installed: i % 4 !== 2,
  lastPlayed: last,
  playtime: i % 3 === 0 ? "18 h 42 m" : undefined,
  size: i % 4 === 2 ? undefined : "4.8 GB",
  achievements: i % 3 === 0 ? [8, 24] : undefined,
}));

function openLibrary(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open("tintcade-library", 1);
    request.onupgradeneeded = () =>
      request.result.createObjectStore("games", { keyPath: "id" });
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}

async function loadDemoGames(): Promise<Game[]> {
  const db = await openLibrary();
  try {
    const saved = await new Promise<CustomGame[]>((resolve, reject) => {
      const request = db.transaction("games").objectStore("games").getAll();
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
    return sampleGames.map((game) => ({
      ...game,
      ...saved.find((record) => record.id === game.id),
    }));
  } finally {
    db.close();
  }
}

type LocalEntry = CustomGame & { executable: string };

function localGame(entry: LocalEntry): Game {
  return {
    ...entry,
    store: "Local",
    installed: true,
    description: "",
    genres: [],
  };
}

export async function loadGames(): Promise<Game[]> {
  const [demo, local] = await Promise.all([
    loadDemoGames(),
    isTauri() ? invoke<LocalEntry[]>("load_local_games") : Promise.resolve([]),
  ]);
  return [...local.map(localGame), ...demo];
}

export async function pickGame(): Promise<Game | null> {
  const selected = await invoke<LocalEntry | null>("pick_game");
  return selected ? localGame(selected) : null;
}

export async function playGame(game: Game): Promise<string> {
  if (game.store === "Local") await invoke("launch_game", { id: game.id });
  return game.installed
    ? `Launching ${game.name}…`
    : "Install requested for this demo game.";
}

export async function showGameFolder(game: Game): Promise<string> {
  if (game.store !== "Local") return "This demo game has no install folder.";
  await invoke("show_game_folder", { id: game.id });
  return "";
}

export async function saveGame(game: Game) {
  const { id, name, art, favorite } = game;
  if (game.store === "Local") {
    await invoke("update_local_game", { id, name, art, favorite });
    return;
  }
  const db = await openLibrary();
  try {
    await new Promise<void>((resolve, reject) => {
      const tx = db.transaction("games", "readwrite");
      tx.oncomplete = () => resolve();
      tx.onabort = () => reject(tx.error);
      tx.objectStore("games").put({ id, name, art, favorite });
    });
  } finally {
    db.close();
  }
}
