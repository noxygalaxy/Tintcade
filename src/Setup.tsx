import SymbolIcon from "./SymbolIcon";
import { useEffect, useRef, useState } from "react";
import store from "@material-symbols/svg-400/rounded/storefront-fill.svg?raw";
import { Appearance, BigPicture, Choice, Library, Toggle } from "./SetupSteps";
import check from "@material-symbols/svg-400/rounded/check-fill.svg?raw";
import arrow from "@material-symbols/svg-400/rounded/arrow_forward-fill.svg?raw";
import { saveConfig, type Config } from "./config";
import "@material/web/button/filled-button.js";
import "@material/web/button/text-button.js";
import "./Setup.css";

const steps = [
  {
    label: "Accounts",
    title: "Connect accounts",
    hint: "Choose at least one demo account to continue.",
  },
  {
    label: "Library",
    title: "Import your library",
    hint: "Preview a sync with example games from your connected stores.",
  },
  {
    label: "Appearance",
    title: "Appearance",
    hint: "Choose a theme and preview your accent color.",
  },
  {
    label: "Home screen",
    title: "Home screen",
    hint: "Choose what you see when you open Tintcade.",
  },
  {
    label: "Big Picture",
    title: "Big Picture",
    hint: "Test your controller and set up couch play.",
  },
  {
    label: "Startup",
    title: "Startup",
    hint: "Choose how Tintcade should behave at your desk.",
  },
];

const tileSizes = ["Small", "Medium", "Large"] as const;
const launchBehaviors = [
  "Keep launcher open",
  "Minimize launcher",
  "Hide in tray",
] as const;

export default function Setup({
  config,
  onChange,
  onFinish,
}: {
  config: Config;
  onChange: (config: Config) => void;
  onFinish: () => void;
}) {
  const [step, setStep] = useState(0);
  const [leaving, setLeaving] = useState(false);
  const [saving, setSaving] = useState(false);
  const [saveError, setSaveError] = useState("");
  const heading = useRef<HTMLHeadingElement>(null);
  const leaveTimer = useRef<number | null>(null);
  const current = steps[step];
  const stores = config.accounts.stores;

  useEffect(() => {
    heading.current?.focus();
  }, [step]);

  function update(patch: Partial<Config>) {
    onChange({ ...config, ...patch });
  }

  useEffect(
    () => () => {
      if (leaveTimer.current) window.clearTimeout(leaveTimer.current);
    },
    [],
  );

  function go(next: number) {
    if (next === step || leaving) return;
    setLeaving(true);
    leaveTimer.current = window.setTimeout(() => {
      setStep(next);
      setLeaving(false);
      leaveTimer.current = null;
    }, 140);
  }

  async function finish() {
    setSaving(true);
    setSaveError("");
    try {
      onChange(await saveConfig({ ...config, firstSetupCompleted: true }));
      onFinish();
    } catch (error) {
      setSaveError(
        error instanceof Error ? error.message : String(error),
      );
      setSaving(false);
    }
  }

  return (
    <section
      className={`setup${leaving ? " leaving" : ""}`}
      aria-label="Launcher setup"
    >
      <div className="setup-content">
        <div className="step-head" key={step}>
          <div className="step-count">
            Step {step + 1} of {steps.length}
          </div>
          <h1 id="step-title" ref={heading} tabIndex={-1}>
            {current.title}
          </h1>
          <p id="step-hint">{current.hint}</p>
        </div>
        <div
          className="step-body"
          role="group"
          aria-labelledby="step-title"
          aria-describedby="step-hint"
        >
          <div className="account-grid" hidden={step !== 0}>
            {["Steam", "Epic"].map((name) => {
              const connected = stores.includes(name);
              return (
                <button
                  key={name}
                  className="account-card"
                  aria-pressed={connected}
                  onClick={() =>
                    update({
                      accounts: {
                        stores: connected
                          ? stores.filter((store) => store !== name)
                          : [...stores, name],
                      },
                    })
                  }
                >
                  <SymbolIcon src={connected ? check : store} />
                  <strong>
                    {connected ? `${name} connected` : `Sign in with ${name}`}
                  </strong>
                  <small>
                    {connected
                      ? "Disconnect demo account"
                      : "Connect demo account"}
                  </small>
                </button>
              );
            })}
          </div>
          <div hidden={step !== 1}>
            <Library
              key={stores.join("-")}
              stores={stores}
              active={step === 1}
              hideUninstalled={config.library.hideUninstalled}
              hideTools={config.library.hideTools}
              onHideUninstalledChange={(hideUninstalled) =>
                update({ library: { ...config.library, hideUninstalled } })
              }
              onHideToolsChange={(hideTools) =>
                update({ library: { ...config.library, hideTools } })
              }
            />
          </div>
          <div hidden={step !== 2}>
            <Appearance
              value={config.appearance}
              onChange={(appearance) => update({ appearance })}
            />
          </div>
          <div hidden={step !== 3}>
            <Choice
              label="Tile size"
              options={tileSizes}
              value={config.home.tileSize}
              onChange={(tileSize) =>
                update({ home: { ...config.home, tileSize } })
              }
            />
            <Toggle
              label="Recently played row"
              checked={config.home.recentlyPlayed}
              onChange={(recentlyPlayed) =>
                update({ home: { ...config.home, recentlyPlayed } })
              }
            />
            <Toggle
              label="Favorites row"
              checked={config.home.favorites}
              onChange={(favorites) =>
                update({ home: { ...config.home, favorites } })
              }
            />
            <Toggle
              label="All games row"
              checked={config.home.allGames}
              onChange={(allGames) =>
                update({ home: { ...config.home, allGames } })
              }
            />
            <Toggle
              label="Background music"
              checked={config.home.backgroundMusic}
              onChange={(backgroundMusic) =>
                update({ home: { ...config.home, backgroundMusic } })
              }
            />
          </div>
          <div hidden={step !== 4}>
            <BigPicture
              active={step === 4}
              volume={config.bigPicture.volume}
              startInBigPicture={config.bigPicture.startInBigPicture}
              onVolumeChange={(volume) =>
                update({ bigPicture: { ...config.bigPicture, volume } })
              }
              onStartInBigPictureChange={(startInBigPicture) =>
                update({
                  bigPicture: { ...config.bigPicture, startInBigPicture },
                })
              }
            />
          </div>
          <div hidden={step !== 5}>
            <Toggle
              label="Open when the computer starts"
              checked={config.startup.openAtLogin}
              onChange={(openAtLogin) =>
                update({ startup: { ...config.startup, openAtLogin } })
              }
            />
            <Toggle
              label="Minimize to tray"
              checked={config.startup.minimizeToTray}
              onChange={(minimizeToTray) =>
                update({ startup: { ...config.startup, minimizeToTray } })
              }
            />
            <Choice
              label="When a game launches"
              options={launchBehaviors}
              value={config.startup.whenGameLaunches}
              onChange={(whenGameLaunches) =>
                update({ startup: { ...config.startup, whenGameLaunches } })
              }
            />
          </div>
        </div>
        <footer>
          {saveError ? (
            <small className="form-error" role="alert">
              Could not save settings: {saveError}
            </small>
          ) : (
            <small>
              {saving ? "Saving settings…" : "Settings save when you finish"}
            </small>
          )}
          <div className="setup-actions">
            {step > 0 && (
              <md-text-button
                className="back"
                disabled={saving}
                onClick={() => go(step - 1)}
              >
                Back
              </md-text-button>
            )}
            <md-filled-button
              className="start"
              disabled={saving || (step === 0 && stores.length === 0)}
              trailingIcon
              onClick={() =>
                step === steps.length - 1 ? void finish() : go(step + 1)
              }
            >
              {step === steps.length - 1 ? "Finish" : "Next"}
              <SymbolIcon
                slot="icon"
                src={step === steps.length - 1 ? check : arrow}
              />
            </md-filled-button>
          </div>
        </footer>
        <nav className="step-dots" aria-label="Setup steps">
          {steps.map(({ label }, index) => (
            <button
              key={label}
              aria-label={`Step ${index + 1}: ${label}`}
              title={label}
              aria-current={index === step ? "step" : undefined}
              disabled={saving || (index > 0 && !stores.length)}
              onClick={() => go(index)}
            />
          ))}
        </nav>
      </div>
    </section>
  );
}
