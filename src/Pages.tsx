import SymbolIcon from "./SymbolIcon";
import { useEffect, useRef, useState } from "react";
import storeIcon from "@material-symbols/svg-400/rounded/storefront-fill.svg?raw";
import "@material/web/switch/switch.js";
import type { Config } from "./config";
import "./Pages.css";

export type Page = "Home" | "Library" | "Stores" | "Settings" | "Add game";

type Game = {
  name: string;
  store: "Steam" | "Epic";
  favorite: boolean;
  lastPlayed: string;
};

const games: Game[] = [
  { name: "Game 1", store: "Steam", favorite: true, lastPlayed: "2 hours ago" },
  { name: "Game 2", store: "Epic", favorite: false, lastPlayed: "Yesterday" },
  { name: "Game 3", store: "Steam", favorite: false, lastPlayed: "3 days ago" },
  { name: "Game 4", store: "Epic", favorite: true, lastPlayed: "Last week" },
  { name: "Game 5", store: "Steam", favorite: false, lastPlayed: "2 weeks ago" },
  { name: "Game 6", store: "Epic", favorite: false, lastPlayed: "Last month" },
  { name: "Game 7", store: "Steam", favorite: true, lastPlayed: "Last month" },
  { name: "Game 8", store: "Epic", favorite: false, lastPlayed: "2 months ago" },
  { name: "Game 9", store: "Steam", favorite: false, lastPlayed: "3 months ago" },
  {
    name: "Game 10",
    store: "Epic",
    favorite: true,
    lastPlayed: "4 months ago",
  },
  {
    name: "Game 11",
    store: "Steam",
    favorite: false,
    lastPlayed: "5 months ago",
  },
  {
    name: "Game 12",
    store: "Epic",
    favorite: false,
    lastPlayed: "6 months ago",
  },
];

const storeRows = [
  { id: "Steam", name: "Steam", soon: false },
  { id: "Epic", name: "Epic Games", soon: false },
  { id: "GOG", name: "GOG Galaxy", soon: true },
] as const;

const filters = ["All", "Steam", "Epic Games", "Favorites"] as const;
type Filter = (typeof filters)[number];

function storeLabel(store: string) {
  return store === "Epic" ? "Epic Games" : store;
}

function shortName(name: string) {
  return name.replace("Game ", "G");
}

function Cover({ index, name }: { index: number; name: string }) {
  return (
    <span className={`cover cover-${index % 4}`} aria-hidden="true">
      <span className="cover-label">{shortName(name)}</span>
    </span>
  );
}

export default function Pages({
  page,
  leaving,
  config,
  onChange,
  onNavigate,
}: {
  page: Page;
  leaving: boolean;
  config: Config;
  onChange: (config: Config) => void;
  onNavigate: (page: Page) => void;
}) {
  const [current, setCurrent] = useState<Game>(games[0]);

  return (
    <div
      key={page}
      className={`page-view${leaving ? " is-leaving" : ""}`}
    >
      {page === "Home" ? (
        <Home
          config={config}
          current={current}
          onCurrentChange={setCurrent}
          onNavigate={onNavigate}
        />
      ) : page === "Library" ? (
        <Library />
      ) : page === "Stores" ? (
        <Stores config={config} onChange={onChange} />
      ) : page === "Settings" ? (
        <Settings config={config} onChange={onChange} />
      ) : (
        <>
          <h1>Add game</h1>
          <p className="empty">Pick a game file to add it to your library.</p>
        </>
      )}
    </div>
  );
}

function Home({
  config,
  current,
  onCurrentChange,
  onNavigate,
}: {
  config: Config;
  current: Game;
  onCurrentChange: (game: Game) => void;
  onNavigate: (page: Page) => void;
}) {
  const [status, setStatus] = useState("");
  const timer = useRef<number | null>(null);

  useEffect(
    () => () => {
      if (timer.current) window.clearTimeout(timer.current);
    },
    [],
  );

  function play() {
    setStatus(`Launching ${current.name}…`);
    if (timer.current) window.clearTimeout(timer.current);
    timer.current = window.setTimeout(() => setStatus(""), 1600);
  }

  const stores = config.accounts.stores.map((entry) => ({
    id: entry,
    name: storeLabel(entry),
    count: games.filter((game) => game.store === entry).length,
  }));
  const recent = games.slice(0, 5);

  return (
    <>
      <h1>Home</h1>
      <div className="home-hero">
        <article className="hero-card">
          <p className="overline">Continue playing</p>
          <h2 className="hero-title">{current.name}</h2>
          <p className="hero-meta">
            {storeLabel(current.store)} · Last played {current.lastPlayed}
          </p>
          <div className="hero-actions">
            <button type="button" className="btn-filled" onClick={play}>
              Play
            </button>
            <button
              type="button"
              className="btn-outline-light"
              onClick={() => onNavigate("Library")}
            >
              Details
            </button>
          </div>
          {status && (
            <p className="hero-status" role="status">
              {status}
            </p>
          )}
        </article>
        <article className="card stores-card">
          <h2 className="section-title">Your stores</h2>
          {stores.length ? (
            <ul className="store-list">
              {stores.map((store) => (
                <li key={store.id} className="store-item">
                  <span className="store-icon">
                    <SymbolIcon src={storeIcon} />
                  </span>
                  <span className="store-info">
                    <strong>{store.name}</strong>
                    <small>{store.count} games</small>
                  </span>
                </li>
              ))}
            </ul>
          ) : (
            <p className="empty">No stores connected yet.</p>
          )}
        </article>
      </div>
      <div className="section-head">
        <h2 className="section-title">Recently played</h2>
        <button
          type="button"
          className="btn-text"
          onClick={() => onNavigate("Library")}
        >
          See all
        </button>
      </div>
      <div className="recent-row">
        {recent.map((game, index) => (
          <button
            key={game.name}
            type="button"
            className="game-card"
            aria-label={`Continue ${game.name}`}
            aria-pressed={current.name === game.name}
            onClick={() => onCurrentChange(game)}
          >
            <Cover index={index} name={game.name} />
            <span className="game-name">{game.name}</span>
          </button>
        ))}
      </div>
    </>
  );
}

function Library() {
  const [filter, setFilter] = useState<Filter>("All");
  const shown = games.filter((game) => {
    if (filter === "All") return true;
    if (filter === "Favorites") return game.favorite;
    if (filter === "Epic Games") return game.store === "Epic";
    return game.store === filter;
  });

  return (
    <>
      <h1>Library</h1>
      <div className="chips" role="group" aria-label="Filter games">
        {filters.map((name) => (
          <button
            key={name}
            type="button"
            className="chip"
            aria-pressed={filter === name}
            onClick={() => setFilter(name)}
          >
            {name}
          </button>
        ))}
      </div>
      {shown.length ? (
        <div className="library-grid">
          {shown.map((game) => (
            <article key={game.name} className="library-item">
              <Cover index={games.indexOf(game)} name={game.name} />
              <span className="game-name">{game.name}</span>
            </article>
          ))}
        </div>
      ) : (
        <p className="empty">No games match this filter.</p>
      )}
    </>
  );
}

function Stores({
  config,
  onChange,
}: {
  config: Config;
  onChange: (config: Config) => void;
}) {
  const [busy, setBusy] = useState<string | null>(null);
  const stores = config.accounts.stores;

  function manage(id: "Steam" | "Epic") {
    if (busy) return;
    if (stores.includes(id)) {
      onChange({
        ...config,
        accounts: { stores: stores.filter((store) => store !== id) },
      });
      return;
    }
    setBusy(id);
    window.setTimeout(() => {
      if (stores.includes(id)) {
        setBusy(null);
        return;
      }
      onChange({ ...config, accounts: { stores: [...stores, id] } });
      setBusy(null);
    }, 1000);
  }

  return (
    <>
      <h1>Stores</h1>
      <div className="store-rows">
        {storeRows.map((store) => {
          const connected = !store.soon && stores.includes(store.id);
          const status = store.soon
            ? "Soon"
            : busy === store.id
              ? "Connecting…"
              : connected
                ? "Connected"
                : "Not connected";
          return (
            <article key={store.id} className="store-row">
              <span className="store-row-icon">
                <SymbolIcon src={storeIcon} />
              </span>
              <div className="store-row-text">
                <h2>{store.name}</h2>
                <p role={busy === store.id ? "status" : undefined}>{status}</p>
              </div>
              <button
                type="button"
                className="btn-tonal"
                disabled={store.soon || busy === store.id}
                onClick={() => manage(store.id as "Steam" | "Epic")}
              >
                Manage
              </button>
            </article>
          );
        })}
      </div>
    </>
  );
}

const settingsTabs = [
  { id: "appearance", label: "Appearance" },
  { id: "sound", label: "Sound" },
  { id: "startup", label: "Startup" },
] as const;
type SettingsTab = (typeof settingsTabs)[number]["id"];

function Settings({
  config,
  onChange,
}: {
  config: Config;
  onChange: (config: Config) => void;
}) {
  const [tab, setTab] = useState<SettingsTab>("appearance");
  const [leaving, setLeaving] = useState(false);
  const leaveTimer = useRef<number | null>(null);

  useEffect(
    () => () => {
      if (leaveTimer.current) window.clearTimeout(leaveTimer.current);
    },
    [],
  );

  function go(next: SettingsTab) {
    if (next === tab || leaving) return;
    setLeaving(true);
    leaveTimer.current = window.setTimeout(() => {
      setTab(next);
      setLeaving(false);
      leaveTimer.current = null;
    }, 140);
  }

  const rows = [
    {
      key: "dynamic",
      tab: "appearance" as const,
      title: "Dynamic color",
      detail: "Use colors from your wallpaper.",
      checked: config.appearance.accentSource === "Wallpaper",
      toggle: () =>
        onChange({
          ...config,
          appearance: {
            ...config.appearance,
            accentSource:
              config.appearance.accentSource === "Wallpaper"
                ? "Custom color"
                : "Wallpaper",
          },
        }),
    },
    {
      key: "music",
      tab: "sound" as const,
      title: "Background music",
      detail: "Play music while you browse.",
      checked: config.home.backgroundMusic,
      toggle: () =>
        onChange({
          ...config,
          home: { ...config.home, backgroundMusic: !config.home.backgroundMusic },
        }),
    },
    {
      key: "sounds",
      tab: "sound" as const,
      title: "UI sounds",
      detail: "Play quiet sounds for clicks and toggles.",
      checked: config.sound.uiSounds,
      toggle: () =>
        onChange({
          ...config,
          sound: { ...config.sound, uiSounds: !config.sound.uiSounds },
        }),
    },
    {
      key: "login",
      tab: "startup" as const,
      title: "Start with computer",
      detail: "Open Tintcade when you sign in.",
      checked: config.startup.openAtLogin,
      toggle: () =>
        onChange({
          ...config,
          startup: { ...config.startup, openAtLogin: !config.startup.openAtLogin },
        }),
    },
    {
      key: "bigpicture",
      tab: "startup" as const,
      title: "Start in Big Picture",
      detail: "Open straight into couch mode.",
      checked: config.bigPicture.startInBigPicture,
      toggle: () =>
        onChange({
          ...config,
          bigPicture: {
            ...config.bigPicture,
            startInBigPicture: !config.bigPicture.startInBigPicture,
          },
        }),
    },
  ];

  return (
    <>
      <h1>Settings</h1>
      <div
        className="settings-tabs"
        role="tablist"
        aria-label="Settings sections"
      >
        {settingsTabs.map(({ id, label }) => (
          <button
            key={id}
            type="button"
            id={`settings-tab-${id}`}
            role="tab"
            className="chip settings-tab"
            aria-selected={tab === id}
            aria-controls="settings-panel"
            onClick={() => go(id)}
          >
            {label}
          </button>
        ))}
      </div>
      <div
        key={tab}
        id="settings-panel"
        role="tabpanel"
        aria-labelledby={`settings-tab-${tab}`}
        className={`settings settings-panel${leaving ? " is-leaving" : ""}`}
      >
        {rows
          .filter((row) => row.tab === tab)
          .map((row) => (
            <label
              key={row.key}
              className="setting-row toggle-row settings-row"
            >
              <span className="setting-text">
                <strong>{row.title}</strong>
                <small>{row.detail}</small>
              </span>
              <md-switch
                aria-label={row.title}
                showOnlySelectedIcon
                selected={row.checked}
                onChange={row.toggle}
              />
            </label>
          ))}
      </div>
    </>
  );
}
