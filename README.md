<div align="center">

<img src="public/icon.svg" alt="Tintcade icon" width="128" />

# Tintcade

All of your launchers in one place, at your desk or on the couch.

![Status](https://img.shields.io/badge/status-in%20development-D3BCFD)
![Design](https://img.shields.io/badge/design-Material%20You-FFB1C8)

<img src="public/readme/banner.webp" alt="Tintcade banner" width="100%" />

</div>

<p align="center">
<a href="#features">Features</a> &nbsp;&nbsp; <a href="#get-started">Get started</a> &nbsp;&nbsp; <a href="#roadmap">Roadmap</a> &nbsp;&nbsp; <a href="#contributing">Contributing</a>
</p>

<p align="center"><img src="public/readme/wave.svg" alt="" width="60%" /></p>

<a name="features"></a>
<p align="center"><img src="public/readme/features.svg" alt="Features" /></p>

<p align="center">
<img src="public/readme/library.svg" alt="One library: Steam and Epic games side by side" width="49%" />
<img src="public/readme/desktop.svg" alt="Desktop mode for mouse and keyboard" width="49%" />
<img src="public/readme/couch.svg" alt="Big Picture mode for controllers" width="49%" />
<img src="public/readme/color.svg" alt="Dynamic color that follows your palette" width="49%" />
</p>

Tintcade is still being built, so this is where it's headed. Some of it may not work yet.

<!--
<p align="center">
<img src="https://placehold.co/640x360/EADDFF/21005D?text=Desktop+mode" alt="Desktop mode screenshot placeholder" width="49%" />
<img src="https://placehold.co/640x360/D6E3FF/001B3E?text=Big+Picture" alt="Big Picture screenshot placeholder" width="49%" />
</p>
-->

<details>
<summary><b>Do I still need Steam and Epic installed?</b></summary>
<br>
Yes. Tintcade sits on top of them and doesn't replace them.
</details>

<details>
<summary><b>Can I use it without a controller?</b></summary>
<br>
Yes, desktop mode is built around mouse and keyboard.
</details>

<p align="center"><img src="public/readme/wave.svg" alt="" width="60%" /></p>

<a name="get-started"></a>
<p align="center"><img src="public/readme/start.svg" alt="Get started" /></p>

Install Steam, the Epic Games Launcher or both, then grab the code:

```bash
git clone https://github.com/noxygalaxy/tintcade.git
cd tintcade
pnpm tauri build
cd src-tauri/target/release
./tintcade
```

<p align="center"><img src="public/readme/wave.svg" alt="" width="60%" /></p>

<a name="roadmap"></a>
<p align="center"><img src="public/readme/roadmap.svg" alt="Roadmap" /></p>

<details open>
<summary><b>1. First window</b></summary>
 
- [x] Pick a language and UI toolkit
- [x] Open an empty window
- [x] Static Material You theme, light and dark
- [x] Welcome screen
- [x] Set up screen (after Welcome screen)
- [x] Configuration system
- [x] Game grid with fake data
- [ ] Add a game by picking its .exe
- [ ] Launch that game
- [ ] Save the library to a file
 
</details>
 
<details>
<summary><b>2. Steam</b></summary>
 
- [ ] Find the Steam install folder
- [ ] Read every Steam library folder
- [ ] List installed games
- [ ] Show cover art
- [ ] Launch through Steam
 
</details>
 
<details>
<summary><b>3. Epic Games Store</b></summary>
 
- [ ] Read installed game manifests
- [ ] Add cover art
- [ ] Launch through Epic Games Launcher
 
</details>
 
<details>
<summary><b>4. Everyday comfort</b></summary>
 
- [ ] Search, sort and filter
- [ ] Favorites and hidden games
- [ ] Recently played
- [ ] Settings screen
- [ ] Merge duplicates across stores
 
</details>
 
<details>
<summary><b>5. Big Picture mode</b></summary>
 
- [ ] Fullscreen layout with large tiles
- [ ] Keyboard navigation
- [ ] Controller navigation
- [ ] On-screen keyboard
- [ ] Switch modes with one button
- [ ] Start in Big Picture
 
</details>
 
<details>
<summary><b>6. Dynamic color</b></summary>
 
- [ ] Colors from your wallpaper
- [ ] Colors from the selected game's art
- [ ] Custom accent color
 
</details>
 
<details>
<summary><b>7. More launchers</b></summary>
 
- [ ] GOG Galaxy
- [ ] Ubisoft Connect
- [ ] itch.io
- [ ] Amazon Games
- [ ] Battle.net
- [ ] EA app
- [ ] Rockstar Games Launcher
- [ ] Riot Client
- [ ] Xbox app (PC Game Pass)
 
</details>

<details>
<summary><b>8. Emulators</b></summary>
 
- [ ] Nintendo Switch
- [ ] PS1/PS2/PS3/PSP
- [ ] Gamecube/Wii
- [ ] Wii U
- [ ] Other Emulators
 
</details>
 
<details>
<summary><b>9. Later ideas</b></summary>
 
- [ ] Playtime tracking
- [ ] Show games you own but haven't installed
- [ ] Plugins for new launchers
- [ ] Linux support
- [ ] Installer and auto-updates
- [ ] Easier reports feature
 
</details>

<p align="center"><img src="public/readme/wave.svg" alt="" width="60%" /></p>

<a name="contributing"></a>
<p align="center"><img src="public/readme/contribute.svg" alt="Contributing" /></p>

Found a bug or have an idea? Open an issue.

---

<sub>Tintcade isn't affiliated with or endorsed by Valve, Epic Games or Google.</sub>
