import SymbolIcon from "./SymbolIcon";
import { useEffect, useRef, useState } from "react";
import store from "@material-symbols/svg-400/rounded/storefront.svg?raw";
import { Appearance, BigPicture, Choice, Library, Toggle } from "./SetupSteps";
import check from "@material-symbols/svg-400/rounded/check.svg?raw";
import arrow from "@material-symbols/svg-400/rounded/arrow_forward.svg?raw";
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

export default function Setup({ onFinish }: { onFinish: () => void }) {
  const [step, setStep] = useState(0);
  const [stores, setStores] = useState<string[]>([]);
  const heading = useRef<HTMLHeadingElement>(null);
  const current = steps[step];

  useEffect(() => {
    heading.current?.focus();
  }, [step]);

  return (
    <section className="setup" aria-label="Launcher setup">
      <div className="setup-content">
        <div className="step-count">
          Step {step + 1} of {steps.length}
        </div>
        <h1 id="step-title" ref={heading} tabIndex={-1}>
          {current.title}
        </h1>
        <p id="step-hint">{current.hint}</p>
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
                    setStores((current) =>
                      current.includes(name)
                        ? current.filter((store) => store !== name)
                        : [...current, name],
                    )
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
            />
          </div>
          <div hidden={step !== 2}>
            <Appearance />
          </div>
          <div hidden={step !== 3}>
            <Choice
              label="Tile size"
              options={["Small", "Medium", "Large"]}
              initial="Medium"
            />
            <Toggle label="Recently played row" initial />
            <Toggle label="Favorites row" initial />
            <Toggle label="All games row" initial />
            <Toggle label="Background music" initial />
          </div>
          <div hidden={step !== 4}>
            <BigPicture active={step === 4} />
          </div>
          <div hidden={step !== 5}>
            <Toggle label="Open when the computer starts" />
            <Toggle label="Minimize to tray" />
            <Choice
              label="When a game launches"
              options={[
                "Keep launcher open",
                "Minimize launcher",
                "Hide in tray",
              ]}
              initial="Minimize launcher"
            />
          </div>
        </div>
        <footer>
          <small>Preview settings · This session only</small>
          <div className="setup-actions">
            {step > 0 && (
              <md-text-button className="back" onClick={() => setStep(step - 1)}>
                Back
              </md-text-button>
            )}
            <md-filled-button
              className="start"
              disabled={step === 0 && stores.length === 0}
              trailingIcon
              onClick={() =>
                step === steps.length - 1 ? onFinish() : setStep(step + 1)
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
              disabled={index > 0 && !stores.length}
              onClick={() => setStep(index)}
            />
          ))}
        </nav>
      </div>
    </section>
  );
}
