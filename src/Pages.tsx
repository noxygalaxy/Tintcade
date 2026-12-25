import SymbolIcon from "./SymbolIcon";
import { useEffect, useLayoutEffect, useRef, useState } from "react";
import storeIcon from "@material-symbols/svg-400/rounded/storefront-fill.svg?raw";
import "@material/web/switch/switch.js";
import { isTauri } from "@tauri-apps/api/core";
import { gameBackgroundModes, type Config } from "./config";
import { Choice } from "./SetupSteps";
import GameDetail, { Cover } from "./GameDetail";
import {
  loadGames,
  pickGame,
  playGame,
  saveGame,
  sampleGames,
  type Game,
} from "./gameLibrary";
import "./Pages.css";

export type Page = "Home" | "Library" | "Stores" | "Settings" | "Add game";

const storeRows = [
  { id: "Steam", name: "Steam", soon: false },
  { id: "Epic", name: "Epic Games", soon: false },
  { id: "GOG", name: "GOG Galaxy", soon: true },
] as const;

const filters = ["All", "Steam", "Epic Games", "Local", "Favorites"] as const;
type Filter = (typeof filters)[number];

function storeLabel(store: string) {
  return store === "Epic" ? "Epic Games" : store;
}

export default function Pages({
  detail,
  onOpenGame,
  onBack,
  pages,
  activeIndex,
  previousPage,
  onSlideEnd,
  config,
  onChange,
  onNavigate,
}: {
  detail: { id: number; origin: Page } | null;
  onOpenGame: (id: number, trigger: string) => void;
  onBack: () => void;
  pages: readonly { label: Page }[];
  activeIndex: number;
  previousPage: Page | null;
  onSlideEnd: () => void;
  config: Config;
  onChange: (config: Config) => void;
  onNavigate: (page: Page) => void;
}) {
  const [games, setGames] = useState(sampleGames);
  const [loaded, setLoaded] = useState(false);
  const [loadError, setLoadError] = useState("");
  const [picking, setPicking] = useState(false);
  const [added, setAdded] = useState<Game | null>(null);
  const [pickError, setPickError] = useState("");
  const [currentId, setCurrentId] = useState(sampleGames[0].id);
  const [filter, setFilter] = useState<Filter>("All");
  const current = games.find((game) => game.id === currentId)!;
  const selected = games.find((game) => game.id === detail?.id);
  useEffect(() => {
    let active = true;
    loadGames()
      .then((saved) => {
        if (active) setGames(saved);
      })
      .catch((error) => {
        if (active) setLoadError(String(error));
      })
      .finally(() => {
        if (active) setLoaded(true);
      });
    return () => {
      active = false;
    };
  }, []);
  async function save(next: Game) {
    await saveGame(next);
    setGames((old) => old.map((game) => (game.id === next.id ? next : game)));
  }
  async function addGame() {
    setPicking(true);
    setPickError("");
    try {
      const game = await pickGame();
      if (game) {
        setGames((old) => [game, ...old.filter((item) => item.id !== game.id)]);
        setAdded(game);
        setCurrentId(game.id);
        setFilter("All");
      }
    } catch (error) {
      setPickError(String(error));
    } finally {
      setPicking(false);
    }
  }
  const activePanel = useRef<HTMLElement>(null);
  useLayoutEffect(() => {
    if (activePanel.current) activePanel.current.scrollTop = 0;
  }, [activeIndex, detail?.id]);

  const backgroundMode = config.appearance.gameBackgroundMode;
  const backdrop =
    loaded &&
    pages[activeIndex].label === "Library" &&
    backgroundMode !== "Card"
      ? selected?.art.background
      : undefined;

  return (
    <>
      {backdrop && (
        <img
          className="shell-game-backdrop"
          data-banner={backgroundMode === "Half-height banner"}
          alt=""
          src={backdrop}
        />
      )}
      <div className="page-viewport">
        {pages.map(({ label: page }, index) => {
          const active = index === activeIndex;
          return (
            <section
              key={page}
              className="page"
              aria-label={page}
              inert={!active}
              aria-hidden={!active}
              ref={active ? activePanel : undefined}
              style={{
                transform: `translateX(${Math.sign(index - activeIndex) * 40}px)`,
              }}
              onTransitionEnd={(event) => {
                if (
                  active &&
                  event.target === event.currentTarget &&
                  event.propertyName === "transform"
                )
                  onSlideEnd();
              }}
            >
              {active && loadError && (
                <p role="alert">Could not load the library. {loadError}</p>
              )}
              {(active || page === previousPage) &&
                (page === "Home" ? (
                  <Home
                    config={config}
                    current={current}
                    games={games}
                    onOpen={(id, trigger) => {
                      setCurrentId(id);
                      onOpenGame(id, trigger);
                    }}
                    onNavigate={onNavigate}
                  />
                ) : page === "Library" ? (
                  detail && selected && active ? (
                    loaded ? (
                      <GameDetail
                        useGameBackground={backgroundMode !== "Card"}
                        key={selected.id}
                        game={selected}
                        origin={detail.origin}
                        onBack={onBack}
                        save={save}
                      />
                    ) : (
                      <p role="status">Loading game…</p>
                    )
                  ) : (
                    <Library
                      games={games}
                      filter={filter}
                      setFilter={setFilter}
                      onOpen={onOpenGame}
                    />
                  )
                ) : page === "Stores" ? (
                  <Stores config={config} onChange={onChange} />
                ) : page === "Settings" ? (
                  <Settings config={config} onChange={onChange} />
                ) : (
                  <>
                    <h1>Add game</h1>
                    <div className="card">
                      <p className="empty">
                        {isTauri()
                          ? "Select the executable for an installed game."
                          : "Open Tintcade on your desktop to add and launch a game."}
                      </p>
                      <div className="hero-actions">
                        <button
                          className="btn-filled"
                          disabled={
                            !isTauri() || !loaded || !!loadError || picking
                          }
                          onClick={addGame}
                        >
                          {picking ? "Choosing…" : "Choose executable"}
                        </button>
                        {added && (
                          <button
                            className="btn-tonal"
                            id="added-details"
                            onClick={() =>
                              onOpenGame(added.id, "added-details")
                            }
                          >
                            View game
                          </button>
                        )}
                      </div>
                      {added && (
                        <p role="status">
                          {games.find((game) => game.id === added.id)?.name} is
                          in your library.
                        </p>
                      )}
                      {pickError && <p role="alert">{pickError}</p>}
                    </div>
                  </>
                ))}
            </section>
          );
        })}
      </div>
    </>
  );
}

function Home({
  config,
  current,
  games,
  onOpen,
  onNavigate,
}: {
  config: Config;
  current: Game;
  games: Game[];
  onOpen: (id: number, trigger: string) => void;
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

  async function play() {
    if (timer.current) window.clearTimeout(timer.current);
    try {
      setStatus(await playGame(current));
      timer.current = window.setTimeout(() => setStatus(""), 1600);
    } catch (error) {
      setStatus(String(error));
    }
  }

  const stores = config.accounts.stores.map((entry) => ({
    id: entry,
    name: storeLabel(entry),
    count: games.filter((game) => game.store === entry).length,
  }));
  const recent = games.filter((game) => game.lastPlayed).slice(0, 5);

  return (
    <>
      <h1>Home</h1>
      <div className="home-hero">
        <article className="hero-card">
          <p className="overline">Continue playing</p>
          <h2 className="hero-title">{current.name}</h2>
          <p className="hero-meta">
            {storeLabel(current.store)}
            {current.lastPlayed && ` · Last played ${current.lastPlayed}`}
          </p>
          <div className="hero-actions">
            <button type="button" className="btn-filled" onClick={play}>
              {current.installed ? "Play" : "Install"}
            </button>
            <button
              type="button"
              className="btn-outline-light"
              id="hero-details"
              onClick={() => onOpen(current.id, "hero-details")}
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
        {recent.map((game) => (
          <button
            key={game.id}
            type="button"
            className="game-card"
            id={`recent-${game.id}`}
            aria-label={`Details for ${game.name}`}
            onClick={() => onOpen(game.id, `recent-${game.id}`)}
          >
            <Cover game={game} wide />
            <span className="game-name">{game.name}</span>
          </button>
        ))}
      </div>
    </>
  );
}

function Library({
  games,
  filter,
  setFilter,
  onOpen,
}: {
  games: Game[];
  filter: Filter;
  setFilter: (filter: Filter) => void;
  onOpen: (id: number, trigger: string) => void;
}) {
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
            <button
              key={game.id}
              id={`library-${game.id}`}
              className="library-item game-card"
              onClick={() => onOpen(game.id, `library-${game.id}`)}
            >
              <Cover game={game} />
              <span className="game-name">{game.name}</span>
            </button>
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
          home: {
            ...config.home,
            backgroundMusic: !config.home.backgroundMusic,
          },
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
          startup: {
            ...config.startup,
            openAtLogin: !config.startup.openAtLogin,
          },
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
        {tab === "appearance" && (
          <Choice
            label="Game background"
            options={gameBackgroundModes}
            value={config.appearance.gameBackgroundMode}
            onChange={(gameBackgroundMode) =>
              onChange({
                ...config,
                appearance: { ...config.appearance, gameBackgroundMode },
              })
            }
          />
        )}
      </div>
    </>
  );
}
