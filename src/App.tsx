import SymbolIcon from "./SymbolIcon";
import { useEffect, useRef, useState } from "react";
import arrow from "@material-symbols/svg-400/rounded/arrow_forward.svg?raw";
import speaker from "@material-symbols/svg-400/rounded/volume_up.svg?raw";
import mutedSpeaker from "@material-symbols/svg-400/rounded/volume_off.svg?raw";
import "@material/web/button/filled-button.js";
import "@material/web/iconbutton/filled-tonal-icon-button.js";
import Setup from "./Setup";
import { defaultConfig, loadConfig, type Config } from "./config";
import "./App.css";

type Phase =
  | "welcome"
  | "expanding"
  | "dimming"
  | "setup"
  | "restoring"
  | "shrinking"
  | "complete";

function App() {
  const [phase, setPhase] = useState<Phase>("welcome");
  const [playing, setPlaying] = useState(false);
  const [config, setConfig] = useState<Config | null>(null);
  const music = useRef<HTMLAudioElement>(null);
  const drop = useRef<HTMLDivElement>(null);

  useEffect(() => {
    let cancelled = false;
    loadConfig()
      .then((loaded) => {
        if (!cancelled) setConfig(loaded);
      })
      .catch(() => {
        if (!cancelled) setConfig(defaultConfig);
      });
    return () => {
      cancelled = true;
    };
  }, []);

  useEffect(() => {
    const track = music.current;
    if (!track || !config) return;
    track.volume = config.bigPicture.volume / 100;
    if (!config.home.backgroundMusic) track.pause();
  }, [config]);

  function start() {
    if (!drop.current || phase !== "welcome") return;
    const scale =
      (6 * Math.hypot(window.innerWidth, window.innerHeight)) /
      drop.current.offsetWidth;
    drop.current.style.setProperty("--cover-scale", String(scale));
    drop.current.style.setProperty("--shrink-scale", String(scale * 0.24));
    setPhase("expanding");
  }

  function toggleMusic() {
    const track = music.current;
    if (!track) return;
    if (track.paused) void track.play().catch(() => setPlaying(false));
    else track.pause();
  }

  return (
    <main className={`screen ${phase === "setup" ? "setup-phase" : phase}`}>
      <audio
        ref={music}
        src="/assets/music/home.mp3"
        autoPlay
        loop
        onLoadedMetadata={(event) => {
          event.currentTarget.volume = 0.35;
        }}
        onPlay={() => setPlaying(true)}
        onPause={() => setPlaying(false)}
      />
      {phase === "welcome" && (
        <section className="intro" aria-labelledby="welcome-title">
          <h1 id="welcome-title">Welcome to Tintcade</h1>
          <md-filled-button className="start" onClick={start} trailingIcon>
            Get Started
            <SymbolIcon slot="icon" src={arrow} />
          </md-filled-button>
        </section>
      )}
      {phase === "setup" && config && (
        <Setup
          config={config}
          onChange={setConfig}
          onFinish={() => setPhase("restoring")}
        />
      )}
      {(phase === "shrinking" || phase === "complete") && (
        <section className="intro" role="status">
          <h1>Setup complete</h1>
        </section>
      )}
      <div className="mark" aria-hidden="true">
        <div className="landing">
          <div
            className="drop"
            ref={drop}
            onAnimationEnd={(event) => {
              switch (event.animationName) {
                case "cover":
                  setPhase("dimming");
                  break;
                case "soften-fill":
                  setPhase("setup");
                  break;
                case "restore-fill":
                  setPhase("shrinking");
                  break;
                case "uncover":
                  setPhase("complete");
                  break;
              }
            }}
          >
            <svg viewBox="112 64 288 384">
              <use href="/logo.svg#droplet" />
            </svg>
          </div>
          <svg className="play" viewBox="112 64 288 384">
            <use href="/logo.svg#play" />
          </svg>
        </div>
      </div>
      <md-filled-tonal-icon-button
        className="sound"
        onClick={toggleMusic}
        aria-label={playing ? "Pause music" : "Play music"}
        title={playing ? "Pause music" : "Play music"}
      >
        <SymbolIcon src={playing ? speaker : mutedSpeaker} />
      </md-filled-tonal-icon-button>
    </main>
  );
}

export default App;
