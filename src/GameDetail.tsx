import { useEffect, useRef, useState } from "react";
import SymbolIcon from "./SymbolIcon";
import favorite from "@material-symbols/svg-400/rounded/favorite-fill.svg?raw";
import folder from "@material-symbols/svg-400/rounded/folder_open-fill.svg?raw";
import more from "@material-symbols/svg-400/rounded/more_horiz-fill.svg?raw";
import play from "@material-symbols/svg-400/rounded/play_arrow-fill.svg?raw";
import download from "@material-symbols/svg-400/rounded/download-fill.svg?raw";
import back from "@material-symbols/svg-400/rounded/arrow_back-fill.svg?raw";
import image from "@material-symbols/svg-400/rounded/image-fill.svg?raw";
import {
  playGame,
  showGameFolder,
  artSlots,
  type Artwork,
  type Game,
} from "./gameLibrary";
import "./GameDetail.css";

type Save = (next: Game) => Promise<void>;

export function Cover({ game, wide = false }: { game: Game; wide?: boolean }) {
  const src = (wide && game.art.wide) || game.art.cover;
  return (
    <span className={`cover cover-${(game.id - 1) % 4}`} aria-hidden="true">
      {src ? (
        <img src={src} alt="" />
      ) : (
        <span className="cover-label">G{game.id}</span>
      )}
    </span>
  );
}

function ArtEditor({
  game,
  save,
  close,
}: {
  game: Game;
  save: Save;
  close: () => void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const [name, setName] = useState(game.name);
  const [art, setArt] = useState<Artwork>({ ...game.art });
  const [reading, setReading] = useState(0);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState("");
  useEffect(() => {
    const element = dialog.current!;
    element.showModal();
    return () => element.close();
  }, []);

  async function upload(slot: keyof Artwork, file?: File) {
    if (!file) return;
    setReading((n) => n + 1);
    setError("");
    try {
      const src = await new Promise<string>((resolve, reject) => {
        const reader = new FileReader();
        reader.onload = () => resolve(String(reader.result));
        reader.onerror = () => reject(reader.error);
        reader.readAsDataURL(file);
      });
      const preview = new Image();
      preview.src = src;
      await preview.decode();
      setArt((old) => ({ ...old, [slot]: src }));
    } catch {
      setError("This image could not be opened. Choose another file.");
    } finally {
      setReading((n) => n - 1);
    }
  }

  return (
    <dialog
      className="art-editor"
      ref={dialog}
      aria-labelledby="art-title"
      onCancel={(event) => {
        event.preventDefault();
        if (!saving) close();
      }}
    >
      <form
        onSubmit={async (event) => {
          event.preventDefault();
          if (saving || reading || !name.trim()) return;
          setSaving(true);
          try {
            await save({ ...game, name: name.trim(), art });
            close();
          } catch {
            setError(
              "Could not save artwork. Check the available storage and try again.",
            );
            setSaving(false);
          }
        }}
      >
        <header>
          <h2 id="art-title">Manage Art</h2>
        </header>
        <div className="art-fields">
          <label className="art-name">
            Game name
            <input
              value={name}
              onChange={(e) => setName(e.target.value)}
              required
              maxLength={100}
              disabled={saving}
            />
          </label>
          {artSlots.map(({ key, label, size }) => (
            <div className="art-row" key={key}>
              <div className={`art-thumb art-${key}`}>
                {art[key] ? (
                  <img src={art[key]} alt={`${label} preview`} />
                ) : (
                  <SymbolIcon src={image} />
                )}
              </div>
              <div>
                <strong>{label}</strong>
                <small>{size}</small>
              </div>
              <label className="btn-tonal art-pick">
                Change
                <input
                  type="file"
                  accept="image/*"
                  aria-label={`Change ${label}`}
                  disabled={saving || reading > 0}
                  onChange={(e) => {
                    void upload(key, e.target.files?.[0]);
                    e.target.value = "";
                  }}
                />
              </label>
              <button
                type="button"
                className="btn-text"
                disabled={!art[key] || saving || reading > 0}
                aria-label={`Reset ${label}`}
                onClick={() =>
                  setArt((old) => {
                    const next = { ...old };
                    delete next[key];
                    return next;
                  })
                }
              >
                Reset
              </button>
            </div>
          ))}
        </div>
        {error && <p role="alert">{error}</p>}
        <footer>
          <button
            type="button"
            className="btn-text"
            onClick={close}
            disabled={saving}
          >
            Cancel
          </button>
          <button
            className="btn-filled"
            disabled={!name.trim() || saving || reading > 0}
          >
            {saving ? "Saving…" : "Save"}
          </button>
        </footer>
      </form>
    </dialog>
  );
}

export default function GameDetail({
  game,
  origin,
  onBack,
  save,
  useGameBackground,
}: {
  game: Game;
  origin: string;
  onBack: () => void;
  save: Save;
  useGameBackground: boolean;
}) {
  const [editing, setEditing] = useState(false);
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState("");
  const heading = useRef<HTMLHeadingElement>(null);
  const menu = useRef<HTMLDetailsElement>(null);
  useEffect(() => {
    heading.current?.focus();
  }, [game.id]);
  useEffect(() => {
    function keydown(event: KeyboardEvent) {
      if (event.key !== "Escape" || editing) return;
      if (menu.current?.open) {
        menu.current.open = false;
        menu.current.querySelector("summary")?.focus();
      } else onBack();
    }
    window.addEventListener("keydown", keydown);
    return () => window.removeEventListener("keydown", keydown);
  }, [editing, onBack]);
  const stats = [
    ["Playtime", game.playtime],
    ["Last played", game.lastPlayed],
    ["Size on disk", game.size],
  ];
  const percent =
    game.achievements &&
    Math.round((100 * game.achievements[0]) / game.achievements[1]);
  return (
    <div className="game-detail">
      <aside>
        <Cover game={game} />
        <button className="btn-text game-back" onClick={onBack}>
          <SymbolIcon src={back} />
          Back to {origin}
        </button>
      </aside>
      <div className="game-info">
        <header className="game-heading">
          {!useGameBackground && game.art.background && (
            <img className="game-backdrop" alt="" src={game.art.background} />
          )}
          <div className="game-heading-content">
            <h1 ref={heading} tabIndex={-1}>
              {game.art.logo ? (
                <img
                  className="game-logo"
                  src={game.art.logo}
                  alt={game.name}
                />
              ) : (
                <>
                  {game.art.icon && (
                    <img className="game-icon" src={game.art.icon} alt="" />
                  )}
                  {game.name}
                </>
              )}
            </h1>
            <p>
              {game.store === "Epic" ? "Epic Games" : game.store} ·{" "}
              {game.installed ? "Installed" : "Not installed"}
            </p>
          </div>
        </header>
        <div className="game-actions">
          <button
            className="btn-filled"
            onClick={() => {
              void playGame(game).then(setStatus, (e) => setStatus(String(e)));
            }}
          >
            <SymbolIcon src={game.installed ? play : download} />
            {game.installed ? "Play" : "Install"}
          </button>
          <button
            className="btn-tonal icon-action"
            aria-label="Favorite"
            title="Favorite"
            aria-pressed={game.favorite}
            disabled={busy}
            onClick={async () => {
              setBusy(true);
              try {
                await save({ ...game, favorite: !game.favorite });
              } catch {
                setStatus("Could not save favorite.");
              } finally {
                setBusy(false);
              }
            }}
          >
            <SymbolIcon src={favorite} />
          </button>
          {game.installed && (
            <button
              className="btn-tonal icon-action"
              aria-label="Open folder"
              title="Open folder"
              onClick={() => {
                void showGameFolder(game).then(setStatus, (e) =>
                  setStatus(String(e)),
                );
              }}
            >
              <SymbolIcon src={folder} />
            </button>
          )}
          <details
            ref={menu}
            className="game-menu"
            onBlur={(e) => {
              if (!e.currentTarget.contains(e.relatedTarget))
                e.currentTarget.open = false;
            }}
          >
            <summary
              className="btn-tonal icon-action"
              aria-label="More options"
              title="More options"
            >
              <SymbolIcon src={more} />
            </summary>
            <button
              className="btn-tonal"
              disabled={busy}
              onClick={() => {
                menu.current!.open = false;
                setEditing(true);
              }}
            >
              Manage Art
            </button>
          </details>
          <small role="status">{status}</small>
        </div>
        <div className="game-stats">
          {stats.map(
            ([label, value]) =>
              value && (
                <div className="card" key={label}>
                  <small>{label}</small>
                  <strong>{value}</strong>
                </div>
              ),
          )}
        </div>
        {(game.description || game.achievements) && (
          <div className="game-summary">
            {game.description && (
              <section className="card">
                <h2 className="section-title">About</h2>
                <p>{game.description}</p>
                {game.genres.length > 0 && (
                  <div className="genres">
                    {game.genres.map((genre) => (
                      <span key={genre}>{genre}</span>
                    ))}
                  </div>
                )}
              </section>
            )}
            {game.achievements && (
              <section className="card">
                <h2 className="section-title">Achievements</h2>
                <div className="achievement-line">
                  <span>
                    {game.achievements[0]} of {game.achievements[1]} unlocked
                  </span>
                  <strong>{percent}%</strong>
                </div>
                <progress
                  aria-label="Achievements unlocked"
                  max={game.achievements[1]}
                  value={game.achievements[0]}
                />
              </section>
            )}
          </div>
        )}
      </div>
      {editing && (
        <ArtEditor
          game={game}
          save={save}
          close={() => {
            setEditing(false);
            requestAnimationFrame(() =>
              menu.current?.querySelector("summary")?.focus(),
            );
          }}
        />
      )}
    </div>
  );
}
