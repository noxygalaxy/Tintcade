import "@material/web/switch/switch.js";
import "@material/web/button/outlined-button.js";
import "@material/web/button/filled-tonal-button.js";
import chevron from "@material-symbols/svg-400/rounded/keyboard_arrow_down-fill.svg?raw";
import check from "@material-symbols/svg-400/rounded/check-fill.svg?raw";
import upload from "@material-symbols/svg-400/rounded/upload-fill.svg?raw";
import SymbolIcon from "./SymbolIcon";
import type { AppearanceConfig } from "./config";
import { useEffect, useRef, useState } from "react";
import type { CSSProperties } from "react";

type Game = {
  title: string;
  store: string;
  installed: boolean;
  tool?: boolean;
};
const games: Game[] = [
  { title: "Geometry Dash", store: "Steam", installed: true },
  { title: "Fortnite", store: "Epic", installed: true },
  { title: "SteamVR", store: "Steam", installed: true, tool: true },
  { title: "Rocket League", store: "Epic", installed: false },
  { title: "MIDLINE", store: "Steam", installed: true },
  { title: "MIDLINE / Epic", store: "Epic", installed: false },
];

export function Toggle({
  label,
  checked,
  onChange,
}: {
  label: string;
  checked: boolean;
  onChange: (selected: boolean) => void;
}) {
  return (
    <label className="setting-row toggle-row">
      <span>{label}</span>
      <md-switch
        aria-label={label}
        showOnlySelectedIcon
        selected={checked}
        onChange={(event) => onChange(event.currentTarget.selected)}
      />
    </label>
  );
}

export function Choice<T extends string>({
  label,
  options,
  value,
  onChange,
}: {
  label: string;
  options: readonly T[];
  value: T;
  onChange: (value: T) => void;
}) {
  const [open, setOpen] = useState(false);
  const root = useRef<HTMLDivElement>(null);
  const button = useRef<HTMLButtonElement>(null);

  useEffect(() => {
    if (!open) return;
    function onPointerDown(event: PointerEvent) {
      if (!root.current?.contains(event.target as Node)) setOpen(false);
    }
    function onKeyDown(event: KeyboardEvent) {
      if (event.key === "Escape") {
        setOpen(false);
        button.current?.focus();
      }
    }
    document.addEventListener("pointerdown", onPointerDown);
    document.addEventListener("keydown", onKeyDown);
    return () => {
      document.removeEventListener("pointerdown", onPointerDown);
      document.removeEventListener("keydown", onKeyDown);
    };
  }, [open]);

  function choose(option: T) {
    onChange(option);
    setOpen(false);
    button.current?.focus();
  }

  return (
    <div className="setting-row choice-row">
      <span>{label}</span>
      <div className="select-wrap" ref={root}>
        <button
          ref={button}
          type="button"
          className="select-button"
          aria-haspopup="listbox"
          aria-expanded={open}
          aria-label={`${label}: ${value}`}
          onClick={() => setOpen((current) => !current)}
          onKeyDown={(event) => {
            if (event.key === "ArrowDown" || event.key === "ArrowUp") {
              event.preventDefault();
              setOpen(true);
            }
          }}
        >
          <span className="select-value">{value}</span>
          <SymbolIcon src={chevron} />
        </button>
        <div
          className={`select-menu${open ? " is-open" : ""}`}
          role="listbox"
          aria-label={label}
          aria-hidden={!open}
        >
          {options.map((option) => (
            <button
              key={option}
              type="button"
              role="option"
              aria-selected={value === option}
              tabIndex={open ? 0 : -1}
              className={`select-option${value === option ? " selected" : ""}`}
              onClick={() => choose(option)}
            >
              <span>{option}</span>
              {value === option && <SymbolIcon src={check} />}
            </button>
          ))}
        </div>
      </div>
    </div>
  );
}

export function Library({
  stores,
  active,
  hideUninstalled,
  hideTools,
  onHideUninstalledChange,
  onHideToolsChange,
}: {
  stores: string[];
  active: boolean;
  hideUninstalled: boolean;
  hideTools: boolean;
  onHideUninstalledChange: (selected: boolean) => void;
  onHideToolsChange: (selected: boolean) => void;
}) {
  const library = games.filter((game) => stores.includes(game.store));
  const [count, setCount] = useState(0);
  useEffect(() => {
    if (!active || count >= library.length) return;
    const timer = window.setTimeout(() => setCount(count + 1), 420);
    return () => window.clearTimeout(timer);
  }, [active, count, library.length]);
  const synced = library.slice(0, count);
  const visible = synced.filter(
    (game) =>
      (!hideUninstalled || game.installed) && (!hideTools || !game.tool),
  );
  return (
    <>
      <div className="sync-count" role="status">
        {stores.map((store) => (
          <span key={store}>
            {store} · {synced.filter((game) => game.store === store).length}
          </span>
        ))}
        <small>{count === library.length ? "Sync complete" : "Syncing…"}</small>
      </div>
      <ul className="sample-games">
        {visible.map((game) => (
          <li key={game.title}>
            {game.title}
            <small>{game.store}</small>
          </li>
        ))}
        {!visible.length && (
          <li>
            {count ? "No games match these filters" : "Waiting for games…"}
          </li>
        )}
      </ul>
      <Toggle
        label="Hide uninstalled games"
        checked={hideUninstalled}
        onChange={onHideUninstalledChange}
      />
      <Toggle
        label="Hide tools"
        checked={hideTools}
        onChange={onHideToolsChange}
      />
    </>
  );
}

export function Appearance({
  value,
  onChange,
}: {
  value: AppearanceConfig;
  onChange: (value: AppearanceConfig) => void;
}) {
  const [error, setError] = useState("");
  const latestFile = useRef(0);
  const fileInput = useRef<HTMLInputElement>(null);

  function update(patch: Partial<AppearanceConfig>) {
    onChange({ ...value, ...patch });
  }

  async function sampleWallpaper(file: File | undefined) {
    const request = ++latestFile.current;
    setError("");
    if (!file) return;
    const url = URL.createObjectURL(file);
    try {
      const image = new Image();
      image.src = url;
      await image.decode();
      if (request !== latestFile.current) return;
      const canvas = document.createElement("canvas");
      canvas.width = canvas.height = 1;
      const context = canvas.getContext("2d");
      if (!context) throw new Error();
      context.drawImage(image, 0, 0, 1, 1);
      const [r, g, b] = context.getImageData(0, 0, 1, 1).data;
      update({
        wallpaper: { color: `rgb(${r}, ${g}, ${b})`, name: file.name },
      });
    } catch {
      if (request === latestFile.current)
        setError("Choose a readable wallpaper image.");
    } finally {
      URL.revokeObjectURL(url);
    }
  }

  return (
    <>
      <Choice
        label="Theme"
        options={["Light", "Dark", "System"]}
        value={value.theme}
        onChange={(theme) => update({ theme })}
      />
      <Choice
        label="Accent source"
        options={["Wallpaper", "Custom color"]}
        value={value.accentSource}
        onChange={(accentSource) => update({ accentSource })}
      />
      {value.accentSource === "Wallpaper" && (
        <div className="setting-row file-picker">
          <span className="file-picker-text">
            <span>Wallpaper image</span>
            <small>{value.wallpaper.name}</small>
          </span>
          <input
            ref={fileInput}
            className="sr-only"
            type="file"
            accept="image/*"
            tabIndex={-1}
            onChange={(e) => void sampleWallpaper(e.target.files?.[0])}
          />
          <md-filled-tonal-button
            className="file-button"
            onClick={() => fileInput.current?.click()}
          >
            <SymbolIcon slot="icon" src={upload} />
            Choose image
          </md-filled-tonal-button>
        </div>
      )}
      {error && value.accentSource === "Wallpaper" && (
        <small className="form-error" role="alert">
          {error}
        </small>
      )}
      {value.accentSource === "Custom color" && (
        <label className="setting-row color-picker">
          <span>Accent color</span>
          <input
            type="color"
            value={value.customColor}
            onChange={(e) => update({ customColor: e.target.value })}
          />
        </label>
      )}
      <div
        className="theme-preview"
        data-theme={value.theme}
        style={
          {
            "--preview-accent":
              value.accentSource === "Wallpaper"
                ? value.wallpaper.color
                : value.customColor,
          } as CSSProperties
        }
      >
        <strong>Library preview</strong>
        <span>
          {" "}
          {value.accentSource === "Wallpaper"
            ? value.wallpaper.name
            : "Custom accent"}
        </span>
        <div className="preview-tiles" aria-hidden="true">
          <i />
          <i />
          <i />
        </div>
      </div>
    </>
  );
}

export function BigPicture({
  active,
  volume,
  startInBigPicture,
  onVolumeChange,
  onStartInBigPictureChange,
}: {
  active: boolean;
  volume: number;
  startInBigPicture: boolean;
  onVolumeChange: (volume: number) => void;
  onStartInBigPictureChange: (selected: boolean) => void;
}) {
  const [testing, setTesting] = useState(false);
  const [status, setStatus] = useState("");
  useEffect(() => {
    if (!active || !testing) return;
    function read() {
      try {
        const pads = Array.from(navigator.getGamepads?.() ?? []).filter(
          (pad) => pad !== null,
        );
        const pad =
          pads.find(
            (p) =>
              p.buttons.some((b) => b.pressed) ||
              p.axes.some((a) => Math.abs(a) > 0.3),
          ) ?? pads[0];
        if (!pad) {
          setStatus("Connect a controller and press a button.");
          return;
        }
        const button = pad.buttons.findIndex((b) => b.pressed);
        const axis = pad.axes.findIndex((a) => Math.abs(a) > 0.3);
        const input =
          button >= 0
            ? `Button ${button + 1} pressed`
            : axis >= 0
              ? `Axis ${axis + 1} moved`
              : "Ready for input";
        setStatus(`${pad.id} · ${input}`);
      } catch {
        setStatus("Controller input is unavailable in this window.");
      }
    }
    read();
    const timer = window.setInterval(read, 100);
    return () => window.clearInterval(timer);
  }, [active, testing]);
  return (
    <>
      {testing ? (
        <md-filled-tonal-button
          className="test-pad"
          onClick={() => setTesting(false)}
        >
          Stop controller test
        </md-filled-tonal-button>
      ) : (
        <md-outlined-button
          className="test-pad"
          onClick={() => setTesting(true)}
        >
          Test controller
        </md-outlined-button>
      )}
      {testing && (
        <small className="pad-status" role="status">
          {status}
        </small>
      )}
      <label className="setting-row volume-control">
        <span>Sound volume</span>
        <output>{volume}%</output>
        <span
          className="volume-slider"
          style={{ "--level": `${volume}%` } as CSSProperties}
        >
          <span className="volume-track" aria-hidden="true">
            <i />
          </span>
          <input
            aria-label="Sound volume"
            aria-valuetext={`${volume}%`}
            type="range"
            min="0"
            max="100"
            value={volume}
            onChange={(event) =>
              onVolumeChange(event.currentTarget.valueAsNumber)
            }
          />
        </span>
      </label>
      <Toggle
        label="Start in Big Picture"
        checked={startInBigPicture}
        onChange={onStartInBigPictureChange}
      />
    </>
  );
}
