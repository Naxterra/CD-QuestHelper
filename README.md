# Nax-QuestHelper

**Nax-QuestHelper** is a native overlay and map assistant for **Crimson Desert** that helps you find quest objectives, Visione Memory Fragments, regional Bounties, Abyss Nexus teleporters, and nearby loot without patching game files or affecting graphics performance.

## Features

- **Modern Fluent UI (Direct2D + DirectWrite + Windows 11 Acrylic & HDR):** Resizable Windows 11 Fluent NavigationView overlay with true DWM Acrylic glass backdrop (`UseAcrylicBackdrop=1`, automatic layered fallback on older Windows), Win32 HDR/QD-OLED contrast calibration, software Direct2D rendering with zero DXGI swap chain (so ReShade, DLSS Frame Generation, and RenoDX never attach to the overlay), crisp vector scaling across 80%-200%, hover elevation highlights, animated active tab indicator, and modern Fluent toggle switches.
- **World Map Camera Centering & Optional Auto-Dock Sidebar:** Automatically pans and centers the World Map camera (including automatic Sky Layer switching) onto any selected or pinned target (`WorldMapCenterOnPin=1`), and optionally docks Nax-QuestHelper along the right edge of the game window when opening the World Map (`WorldMapAutoDock=0` by default, opt-in in Settings or INI).
- **High-Visibility Active Mod Pin & Quest Markers on World Map + Minimap with Rich Hover Tooltips:** Mirrors both your Active Mod Pin and exact Quest location markers onto the World Map and Minimap with larger scale bounds and native hover tooltips showing distance, compass direction, elevation delta, and contextual explanations (active quest objective/summary, puzzle walkthroughs, bounty clues, Grey Abyss Nexus unlock hints, and localized puzzle gimmick hints).
- **Optional Crimson Mod Menu (CMM, mod 4701) Integration:** Automatically detects `CrimsonModMenu.asi` at runtime (`GetModuleHandleW` + `GetProcAddress`) and registers Nax-QuestHelper's overlay toggle, refresh, pin clear, and settings inside CMM when present, with zero bundling and zero hard dependency.
- **Active, Available & Completed Quests (F6, English, German & Simplified Chinese):** Press **F6** in-game to open the Dark-Mode overlay and switch between English, German, and Simplified Chinese (中文) at any time. The default **Active** view shows your current Quest Journal, the **Available** filter lists all unlocked unaccepted side quests (including Residents' Tales, Merchant Stories, Tales from the Corners, and Tales After) sorted by distance, **Done** shows completed quests, and **World** browses unaccepted world triggers.
- **Exact Quest Locations on the World Map with Distinct Status Icons & Toggles:** Displays exact quest locations directly on the World Map with native hover tooltips (title, status, category, distance, compass direction, and height difference) using distinct icons for **Not Started / Available** (`!`), **In-Progress** (target icon), and **Completed** (checkmark). Toggle each status, **Nearby Quests Only** (using your scan radius), and **Challenges** live in Settings (`ShowQuestsOnMap`, `MapShowNotStartedQuests`, `MapShowInProgressQuests`, `MapShowCompletedQuests`, `MapQuestsNearbyOnly`, `MapShowChallengeQuests`). Approximate town-center landmark fallbacks are never drawn as World Map icons and are prefixed with `~` in the overlay so pins never mislead you.
- **Minimap Icons on the World Map with Hover Tooltips:** Shows helpful Minimap-only icons directly on the main World Map with Pearl Abyss's native icon artwork (including dropped items, books and notes, NPC interaction markers, lootable corpses, ocean drop crates, treasure chests, Abyss treasure chests, wandering merchants, and quest or puzzle gimmicks such as power sources, batteries, switches, Tesla coils, and cores; `ShowMinimapIconsOnWorldMap=1` by default, toggleable live in Settings). Hovering any mirrored or puzzle icon opens Crimson Desert's own tooltip card with the item, NPC, or gimmick name plus its category, distance, compass direction, and height difference. Moving NPCs stay updated automatically and icons disappear cleanly as soon as you loot or leave them.
- **Unified Undiscovered `?` Category Icons on the World Map:** Replaces vanilla `?` markers on undiscovered World Map merchants AND non-merchant facilities/POIs/landmarks/knowledge points with grayscale native category icons and replaces `???` hover panel headers and descriptions with the real localized title, `Undiscovered` status, and distance (`RevealUnknownMerchantsOnMap=1` by default, toggleable live in Settings; runs strictly on map open or toggle sync with zero periodic scanning). Icons revert automatically to full color as soon as you discover them.
- **Live Region Completion Dashboard, Next Steps Guide & Auto-Advancing Cleanup Route (`Completion` tab):** Tracks live per-region completion percentages and counts across Quests, Visione Memory Fragments, Bounties, Abyss Nexus Teleporters, POIs/Landmarks, Knowledge/Books, Mounts, Factions, and World Puzzles/Chests. Shows prioritized **Next Steps & Unlocks** (active questlines with next-step unlock hints, unlocked starters, and locked prerequisites) filtered live by category toggles (`Quests`, `Memories`, `Bounties`, `Teleporters`, `POIs/Know.`), plus an **All Categories** browser with **Missing Only** filtering. Enable the **Auto-Advancing Cleanup Route** to automatically pin the nearest missing target in your chosen region and categories as a native compass trace waypoint and advance upon live completion or discovery.
- **Dedicated Puzzles & Abyss Section Unlock Guide (`Puzzles & Abyss` tab):** Explains how to toggle the World Map Sky Layer (Middle Mouse / R3), unlock sealed Abyss clusters through ground Spire gates and Main Story progression, and activate Skybridges with Axiom Force (TAB / L3). Includes 67 puzzle-specific English and German walkthroughs covering Abyss Sky Islands, Ancient Ruins / Abyss Cressets across all four regions, and world puzzles (`Abyss & Spires`, `Statues & Ruins`, `Braziers & Fire`, `Chests & Locks`) with elevation deltas and one-click map pinning.
- **Nearby Vendors Directory & Nearest-First Item Search (`Vendors` tab):** Browse nearby merchants sorted by distance on the left with each vendor's categorized inventory (`Gear`, `Food/Ammo`, `Materials`, `Mounts`, `Misc`) on the right, or search any item name to find the nearest buyable vendor first with stock hints and one-click map pinning.
- **Unified Dark-Mode Palette & Draggable Scrollbars:** Clear semantic color scheme (blue for selections and Pin actions, green for active/enabled states, red strictly for destructive actions like Clear Pin / Stop Route) plus draggable vertical scrollbars on every scrollable list.
- **Keep Carried Outlaws Across Fast Travel:** Preserves carried bounty outlaws and NPCs when fast-traveling across Abyss Nexus pads (`KeepCarriedActorOnTeleport=1` by default, toggleable live in Settings) so you no longer lose a captured bounty target on teleport.
- **Visione Memory Fragment Tracker (Memories tab) & Map Cleanup:** Lists all Visione Memory Fragments with region filters (Hernand, Pailune, Demeniss, Delesyia, Desert, Abyss, Archive), search, distance, compass direction, height indicators, and one-click map pinning. Defaults to **Unlearned Only** and automatically hides already-learned Memory Fragment icons on both the World Map and Minimap (`HideLearnedMemoriesOnMap=1`, toggleable live in Settings).
- **Regional Bounty Tracker (Bounties tab):** Lists all 55 regional land Bounties across Hernand, Pailune, Demeniss, Delesyia, and Tommaso with live **ACTIVE**, **AVAILABLE**, and **COMPLETED** status, region filters, bounty clues, exact outlaw locations, Constabulary/Jail turn-in locations, and one-click **Pin Outlaw Location** and **Pin Turn-In Jail** buttons.
- **Abyss Nexus Teleporter Tracker (Teleporters tab) & Blue vs Grey Map Icons:** Full-width card list of all 294 Abyss Nexus fast-travel pads (Field, Sky Island, Housing, Quest, and Boss Rush) with nearest landmarks, region filters, **ACQUIRED** (green) vs **MISSING** (gold) badges, a **Showing All / Missing Only** toggle, specific puzzle or unlock instructions when known, and inline one-click **Pin** buttons. On both the World Map and Minimap (`RevealTeleportersOnMap=1` by default, toggleable live in Settings), **activated pads** stay bright **Blue** (fast-travel ready) while **unactivated pads** appear as **Grey** Abyss Nexus icons with fast travel locked until you visit them. Stepping onto a pad flips its icon live from Grey to Blue.
- **Full Quest Chains & Item Hints:** Even when the in-game tracker only tells you to talk to a quest giver, **Nax-QuestHelper** shows the full chain of completed, current, and upcoming steps, target locations, live *owned / required* counts across your bags, and official item gathering hints.
- **One-Click Native Map Pins & Compass Waypoints:** Places real in-game compass trace waypoints or standard map pins in a single click. **Nax-QuestHelper** manages only its own pins and never deletes or overwrites the pins you placed yourself.
- **Clean Nearby Loot, Resource, Wildlife & NPC Finder (Nearby tab):** Scans your surroundings (100 m to 1000 m, default 300 m) for dropped items and treasure chests (**[LOOT]**), crops and gatherable resources (barley, wheat, ore veins, trees, herbs), huntable wildlife (**[WILD]**), merchants, unique NPCs, and enemies. Matches actors directly against their real in-game drop tables (so searching "barley" or "meat" finds the actual crops and animals that drop them), displays localized names and drop summaries, filters out decorative clutter and housing props, shows an active filter banner, and lets you pin any result in one click.
- **Safe & Compatible:** Works seamlessly with DX12, DLSS Frame Generation, HDR, and ultrawide monitors. Leaves your game files, save files, and `WorldMap`/`MiniMap` vtables completely untouched, and coexists cleanly with other ASI and map mods such as DesertLink Live Map and Simple Cinematic Travel (if using DesertLink Live Map, rebind `ToggleMenu` in Settings or `NaxQuestHelper.ini` so it does not overlap DesertLink's **F6** icon toggle).
- **Custom Hotkeys, UI & Font Scale & Live Settings:** Scale the entire overlay and all fonts cleanly from **100%** to **200%** (or `80` to `200` via `UiScalePercent` in `NaxQuestHelper.ini`), and rebind any hotkey (single keys, Ctrl/Alt/Shift combos, or Mouse 3/4/5) directly inside the **Settings** tab. Settings save automatically and apply live while playing.

## Installation

1. Extract the archive into your Crimson Desert root folder so that `NaxQuestHelper.asi` and `NaxQuestHelper.ini` are placed inside `bin64\` next to `CrimsonDesert.exe`.
2. If you do not already have an ASI loader (`winmm.dll`) in `bin64\`, download the **Main File** (`Nax-QuestHelper-v1.6.1.zip`).
3. If you already have `winmm.dll` installed from another mod, download the **ASI Only** file (`Nax-QuestHelper-v1.6.1-ASI-Only.zip`) and keep your existing `winmm.dll`.
4. Launch Crimson Desert normally through Steam and press **F6** once you are in the world.

## Default Hotkeys

- **F6** - Open or close the Nax-QuestHelper overlay
- **F5** - Refresh quests and nearby targets
- **None (configurable)** - Pin selected quest objective (`PinSelected`)
- **None (configurable)** - Clear active mod pin (`ClearPin`)

## Configuration (`NaxQuestHelper.ini`)

- `Language`: `en`, `de`, or `zh` (also switchable live in the overlay header).
- `ShowWorldEncounters`: `0` (default, active journal quests only) or `1` (include unaccepted world encounters).
- `ShowChallenges`: `0` (default, hide world challenges/mini-games) or `1`.
- `ShowCompletedSteps`: `1` (default) or `0`.
- `HideLearnedMemoriesOnMap`: `1` (default, hide learned Memory Fragments on the World Map and Minimap) or `0`.
- `RevealTeleportersOnMap`: `1` (default, show activated Abyss Nexus pads in Blue and unactivated pads in Grey with fast travel locked) or `0` (show activated pads only).
- `RevealUnknownMerchantsOnMap`: `1` (default, replace vanilla `?` icons on undiscovered World Map merchants with grayscale category icons and real shop hover titles) or `0`.
- `KeepCarriedActorOnTeleport`: `1` (default, preserve carried bounty outlaws/NPCs across Abyss Nexus fast travel) or `0`.
- `ShowMinimapIconsOnWorldMap`: `1` (default, show Minimap-only icons on the World Map with native artwork and hover tooltips) or `0`.
- `ShowQuestsOnMap`: `1` (default, show exact quest locations on the World Map with hover tooltips) or `0`.
- `MapShowNotStartedQuests`: `1` (default, show unlocked not-started/available quests with `!` icon) or `0`.
- `MapShowInProgressQuests`: `1` (default, show in-progress quests with target icon) or `0`.
- `MapShowCompletedQuests`: `0` (default, hide completed quests on the map) or `1` (show with checkmark icon).
- `MapQuestsNearbyOnly`: `0` (default, show across the whole map) or `1` (only within `ResourceScanRadiusMeters`).
- `MapShowChallengeQuests`: `0` (default) or `1` (include Challenges/Mini-Games on the World Map).
- `ResourceScanRadiusMeters`: `25.0` to `1000.0` (default `300.0`).
- `PinUseTraceWaypoint`: `1` (default, compass + map trace waypoint) or `0` (standard map pin).
- `PinColorIndex`: `0` to `14`.
- `ReplacePreviousModPin`: `1` (default, replace previous mod pin automatically) or `0`.
- `AudioFeedback`: `1` (default) or `0`.
- `OverlayOpacity`: `160` to `255` (default `242`).
- `UiScalePercent`: `80` to `200` (default `100`, also selectable live in Settings from `100%` to `200%`).
- `UseAcrylicBackdrop`: `1` (default, Windows 11 DWM Acrylic glass backdrop with automatic fallback) or `0`.
- `WorldMapAutoDock`: `0` (default, opt-in) or `1` (automatically dock sidebar on the right edge when opening the World Map).
- `WorldMapCenterOnPin`: `1` (default, center the World Map camera onto the selected or pinned target) or `0`.

## Uninstall

Delete `NaxQuestHelper.asi`, `NaxQuestHelper.ini`, and `NaxQuestHelper.log` from your `bin64\` folder. If you have no other ASI mods installed, you can also remove `winmm.dll`.

## License

Licensed under the **Nax Source-Available License 1.1**. See `LICENSE` and `THIRD-PARTY-NOTICES.txt`.

---

# Nax-QuestHelper (Deutsch)

**Nax-QuestHelper** ist ein natives Overlay und Karten-Werkzeug für **Crimson Desert**, mit dem du Quest-Ziele, Visione-Erinnerungsfragmente, regionale Kopfgelder, Abyss-Nexus-Teleporter sowie Beute und Ressourcen in deiner Nähe findest, ohne Spieldateien zu verändern oder die Grafikleistung zu beeinträchtigen.

## Funktionen

- **Moderne Fluent-UI (Direct2D + DirectWrite + Windows 11 Acryl & HDR):** Größenveränderbares Windows-11-Fluent-NavigationView-Overlay mit echtem DWM-Acryl-Hintergrund (`UseAcrylicBackdrop=1`, automatischer Fallback auf älteren Windows-Versionen), Win32-HDR/QD-OLED-Kontrastkalibrierung, Software-Direct2D-Rendering ohne DXGI-Swapchain (damit ReShade, DLSS Frame Generation und RenoDX niemals am Overlay andocken), gestochen scharfer Skalierung (80 %-200 %), Hover-Hervorhebungen, animiertem Tab-Indikator und modernen Fluent-Schaltern.
- **Weltkarten-Kamera-Zentrierung & optionales Auto-Dock:** Zentriert die Weltkarten-Kamera (inklusive automatischem Wechsel in die Himmelsschicht) direkt auf ausgewählte oder gepinnte Ziele (`WorldMapCenterOnPin=1`) und dockt Nax-QuestHelper auf Wunsch beim Öffnen der Weltkarte am rechten Bildschirmrand an (`WorldMapAutoDock=0` standardmäßig optional in den Einstellungen oder der INI).
- **Gut sichtbare Mod-Pins & Quest-Marker auf Weltkarte + Minikarte mit ausführlichen Hover-Tooltips:** Spiegelt sowohl deinen aktiven Mod-Pin als auch exakte Quest-Markierungen auf Weltkarte und Minikarte mit größerer Skalierung und spielinternen Hover-Tooltips samt Entfernung, Himmelsrichtung, Höhenunterschied und Erklärungen (aktiver Quest-Schritt, Rätsellösung, Kopfgeld-Hinweis, Freischalthinweis grauer Abyss-Nexus-Pads und lokalisierte Hinweise zu Rätselobjekten).
- **Optionale Crimson-Mod-Menu-Integration (CMM, Mod 4701):** Erkennt `CrimsonModMenu.asi` automatisch zur Laufzeit (`GetModuleHandleW` + `GetProcAddress`) und registriert Umschalter und Einstellungen in CMM, ganz ohne Paket-Buendelung oder feste Abhaengigkeit.
- **Aktive, offene & erledigte Quests (F6, Deutsch, Englisch & Chinesisch):** Drücke im Spiel **F6**, um das Dark-Mode-Overlay zu öffnen und jederzeit zwischen Deutsch, Englisch und vereinfachtem Chinesisch (中文) zu wechseln. **Aktiv** zeigt dein aktuelles Quest-Journal, **Offen** listet alle freigeschalteten, noch nicht angenommenen Nebenquests (einschließlich Bewohnergeschichten, Händlergeschichten und Geschichten danach) nach Entfernung sortiert, **Erledigt** zeigt abgeschlossene Quests und **Welt** zeigt Welt-Ereignisse.
- **Exakte Quest-Orte auf der Weltkarte mit eigenen Symbolen & Schaltern:** Zeigt exakte Quest-Positionen direkt auf der Weltkarte samt spielinternen Hover-Tooltips (Titel, Status, Kategorie, Entfernung, Richtung und Höhenunterschied) mit unterschiedlichen Symbolen für **Nicht gestartet / Offen** (`!`), **In Arbeit** (Ziel-Symbol) und **Abgeschlossen** (Haken-Symbol). Jeder Status sowie **Nur nahe Quests** (Scan-Radius) und **Herausforderungen** sind live in den Einstellungen umschaltbar. Ungenaue Orts-Fallbacks werden niemals auf der Weltkarte gezeichnet und im Overlay mit `~` markiert.
- **Minikarten-Symbole auf der Weltkarte mit Hover-Tooltips:** Zeigt nützliche reine Minikarten-Symbole mit der originalen Grafik des Spiels direkt auf der Haupt-Weltkarte an (darunter abgelegte Gegenstände, Bücher und Notizen, NPC-Interaktionssymbole, plünderbare Leichen, Treibgut-Kisten, Schatztruhen, Abyss-Schatztruhen, Wanderhändler sowie Quest- und Rätselobjekte wie Energiequellen, Batterien, Schalter, Tesla-Spulen und Kerne; `ShowMinimapIconsOnWorldMap=1` standardmäßig aktiv, live in den Einstellungen umschaltbar). Beim Überfahren mit der Maus erscheint die spielinterne Tooltip-Karte mit Gegenstands-, NPC- oder Objektnamen samt Kategorie, Entfernung, Himmelsrichtung und Höhenunterschied. Bewegliche NPCs werden automatisch aktualisiert und aufgehobene Objekte verschwinden sofort wieder.
- **Einheitliche Kategorie-Symbole für unentdeckte `?`-Orte auf der Weltkarte:** Ersetzt die standardmäßigen `?`-Markierungen unentdeckter Händler sowie unentdeckter Anlagen, Orte, Wahrzeichen und Wissenspunkte auf der Weltkarte durch graustufige Original-Kategorie-Symbole und zeigt im linken Infofeld statt `???` den echten lokalisierten Namen samt Status und Entfernung an (`RevealUnknownMerchantsOnMap=1` standardmäßig aktiv, live in den Einstellungen umschaltbar; läuft ausschließlich beim Öffnen der Karte oder beim Umschalten ohne periodisches Scannen). Sobald ein Ort oder Händler entdeckt wurde, wechselt sein Symbol automatisch auf Vollfarbe.
- **Live Regions-Fortschritt, Nächste Schritte & Automatische Aufräumroute (`Fortschritt`-Tab):** Zeigt den Live-Fortschritt je Region in Prozent und Zahlen für Quests, Visione-Erinnerungsfragmente, Kopfgelder, Abyss-Nexus-Teleporter, Orte/Wahrzeichen, Wissen/Bücher, Reittiere, Fraktionen und Welträtsel/Truhen. Listet priorisierte **Nächste Schritte** (aktive Questreihen mit Freischalthinweisen, offene Starter und gesperrte Voraussetzungen) live gefiltert über die Kategorie-Schalter sowie **Alle Kategorien** mit **Nur Fehlende**-Filter. Die **Automatische Aufräumroute** pinnt das nächste fehlende Ziel als nativen Kompass-Wegpunkt und schaltet bei Abschluss automatisch weiter.
- **Eigener Rätsel- & Abyss-Guide (`Rätsel & Abyss`-Tab):** Erklärt die Himmelsschicht auf der Weltkarte (Mausrad / R3), die Freischaltung neuer Abyss-Cluster über Boden-Türme und Hauptstory sowie Himmelsbrücken per Axiom-Kraft (TAB / L3) und enthält 67 rätselspezifische deutsche und englische Lösungen für Abyss-Himmelsinseln, antike Ruinen / Abyss-Feuerschalen und Welträtsel.
- **Nahe Händler & Nächste-Verfügbare-Suche (`Händler`-Tab):** Zeigt nahe Händler nach Entfernung links mit ihrem kategorisierten Sortiment (`Ausrüst.`, `Verbrauch`, `Material`, `Reittiere`, `Sonstiges`) rechts, oder sucht nach einem Item und zeigt den nächsten kaufbaren Händler zuerst samt Ein-Klick-Pin.
- **Einheitliches Farbschema & Ziehbalken:** Klare Farblogik (Blau für Auswahl & Pin, Grün für Aktiv/An, Rot nur für Stoppen/Pin entfernen) sowie ziehbare Scrollbalken in jeder Liste.
- **Getragene Banditen bei Schnellreise behalten:** Behält getragene Kopfgeld-Banditen und NPCs bei Schnellreisen über Abyss-Nexus-Punkte bei (`KeepCarriedActorOnTeleport=1` standardmäßig aktiv, live in den Einstellungen umschaltbar), sodass gefangene Ziele beim Teleportieren nicht verloren gehen.
- **Visione-Erinnerungsfragmente (Erinnerungen-Tab) & saubere Karte:** Listet alle Visione-Erinnerungsfragmente mit Regionsfiltern (Hernand, Pailune, Demeniss, Delesyia, Wüste, Abyss, Archiv), Suche, Entfernung, Himmelsrichtung, Höhenangabe und Ein-Klick-Pin auf. Zeigt standardmäßig **Nur ungelernte** und blendet bereits gelernte Erinnerungen automatisch auf Weltkarte und Minikarte aus (`HideLearnedMemoriesOnMap=1`, live in den Einstellungen umschaltbar).
- **Regionale Kopfgelder (Kopfgelder-Tab):** Listet alle 55 regionalen Kopfgelder in Hernand, Pailune, Demeniss, Delesyia und Tommaso mit Live-Status (**AKTIV**, **OFFEN**, **ERLEDIGT**), Regionsfiltern, Steckbrief-Hinweisen, exakten Banditen-Positionen, Wache-/Gefängnis-Abgabeorten sowie Ein-Klick-Buttons für **Bandit markieren** und **Abgabe markieren**.
- **Abyss-Nexus-Teleporter (Teleporter-Tab) & Blau vs. Grau auf der Karte:** Listet alle 294 Abyss-Nexus-Schnellreisepunkte (Feld, Himmelsinseln, Unterkunft, Quest und Boss Rush) mit nächstgelegenem Orientierungspunkt, Regionsfiltern, **AKTIVIERT**- (Grün) und **FEHLT**-Markierungen (Gold), Umschalter (**Alle zeigen / Nur fehlende**) und Ein-Klick-Pin. Auf Weltkarte und Minikarte (`RevealTeleportersOnMap=1` standardmäßig aktiv, live umschaltbar) bleiben **aktivierte Punkte Blau** (Schnellreise verfügbar), während **noch nicht aktivierte Punkte Grau** erscheinen und für die Schnellreise gesperrt bleiben, bis du sie betrittst. Beim Aktivieren wechselt das Symbol live auf Blau.
- **Vollständige Quest-Ketten & Sammelhinweise:** Selbst wenn der spielinterne Tracker nur „Sprechen“ anzeigt, siehst du alle abgeschlossenen, aktuellen und kommenden Schritte, Zielorte, Live-Bestände (*im Besitz / benötigt*) aus deinen Taschen sowie offizielle Sammelhinweise.
- **Native Karten-Pins & Kompass-Wegpunkte per Klick:** Setzt echte spielinterne Kompass-Wegpunkte oder normale Karten-Pins mit einem Klick. **Nax-QuestHelper** verwaltet nur eigene Pins und löscht oder überschreibt niemals deine selbst gesetzten Markierungen.
- **Aufgeräumter Finder für Beute, Ressourcen, Wildtiere & NPCs (Nähe-Tab):** Scannt deine Umgebung (100 m bis 1000 m, Standard 300 m) nach abgelegten Gegenständen und Truhen (**[LOOT]**), Feldfrüchten und Sammelressourcen (Gerste, Weizen, Erzadern, Bäume, Kräuter), jagdbaren Wildtieren (**[WILD]**), Händlern, einzigartigen NPCs und Gegnern. Gleicht Akteure direkt mit ihren echten Drop-Tabellen ab (sodass Suchen nach „Gerste“ oder „Fleisch“ die passenden Felder und Tiere findet), zeigt lokalisierte Namen samt Beutevorschau, filtert Deko- und Unterkunfts-Objekte heraus, zeigt ein aktives Filterbanner und setzt per Klick einen Pin.
- **Sicher & kompatibel:** Funktioniert reibungslos mit DX12, DLSS Frame Generation, HDR und Ultrawide-Monitoren. Lässt Spieldateien, Spielstände sowie die `WorldMap`-/`MiniMap`-Vtables unberührt und läuft problemlos parallel zu anderen ASI- und Karten-Mods wie DesertLink Live Map und Simple Cinematic Travel (bei Nutzung von DesertLink Live Map einfach `ToggleMenu` in den Einstellungen oder in `NaxQuestHelper.ini` umbelegen, damit es sich nicht mit DesertLinks **F6**-Umschalter überschneidet).
- **Eigene Tastenkürzel, UI- & Schriftgröße & Live-Einstellungen:** Skaliere das gesamte Overlay samt allen Schriften sauber von **100 %** bis **200 %** (oder `80` bis `200` über `UiScalePercent` in `NaxQuestHelper.ini`) und belege jede Taste (Einzeltasten, Strg/Alt/Umschalt-Kombinationen oder Maus 3/4/5) direkt im Tab **Einstellungen**. Alle Änderungen werden automatisch gespeichert und sofort im Spiel übernommen.

## Installation (Deutsch)

1. Entpacke das Archiv in deinen Crimson-Desert-Hauptordner, sodass `NaxQuestHelper.asi` und `NaxQuestHelper.ini` im Ordner `bin64\` neben `CrimsonDesert.exe` liegen.
2. Falls du noch keinen ASI-Loader (`winmm.dll`) in `bin64\` installiert hast, lade die **Hauptdatei** (`Nax-QuestHelper-v1.6.1.zip`) herunter.
3. Falls du bereits `winmm.dll` durch eine andere Mod installiert hast, lade die Datei **ASI Only** (`Nax-QuestHelper-v1.6.1-ASI-Only.zip`) herunter und behalte deine vorhandene `winmm.dll`.
4. Starte Crimson Desert wie gewohnt über Steam und drücke im Spiel **F6**.

## Standard-Tastenkürzel

- **F6** - Nax-QuestHelper-Overlay öffnen oder schließen
- **F5** - Quests und nahe Ziele aktualisieren
- **None (konfigurierbar)** - Ausgewähltes Quest-Ziel markieren (`PinSelected`)
- **None (konfigurierbar)** - Aktiven Mod-Pin löschen (`ClearPin`)

## Konfiguration (`NaxQuestHelper.ini`)

- `Language`: `en`, `de` oder `zh` (auch in der Kopfzeile des Overlays umschaltbar).
- `ShowWorldEncounters`: `0` (Standard, nur aktive Journal-Quests) oder `1` (auch unangenommene Welt-Ereignisse anzeigen).
- `ShowChallenges`: `0` (Standard, Herausforderungen/Minispiele ausblenden) oder `1`.
- `ShowCompletedSteps`: `1` (Standard) oder `0`.
- `HideLearnedMemoriesOnMap`: `1` (Standard, gelernte Erinnerungen auf Weltkarte und Minikarte ausblenden) oder `0`.
- `RevealTeleportersOnMap`: `1` (Standard, aktivierte Abyss-Nexus-Punkte in Blau und fehlende in Grau ohne Schnellreise anzeigen) oder `0` (nur aktivierte Punkte anzeigen).
- `RevealUnknownMerchantsOnMap`: `1` (Standard, `?`-Symbole unentdeckter Händler auf der Weltkarte durch graustufige Kategorie-Symbole mit echten Ladennamen ersetzen) oder `0`.
- `KeepCarriedActorOnTeleport`: `1` (Standard, getragene Kopfgeld-Banditen/NPCs bei Schnellreise über Abyss-Nexus-Punkte behalten) oder `0`.
- `ShowMinimapIconsOnWorldMap`: `1` (Standard, Minikarten-Symbole mit Originalgrafik und Hover-Tooltips auf der Weltkarte anzeigen) oder `0`.
- `ShowQuestsOnMap`: `1` (Standard, exakte Quest-Orte mit Hover-Tooltips auf der Weltkarte anzeigen) oder `0`.
- `MapShowNotStartedQuests`: `1` (Standard, nicht gestartete / offene Quests mit `!`-Symbol) oder `0`.
- `MapShowInProgressQuests`: `1` (Standard, Quests in Arbeit mit Ziel-Symbol) oder `0`.
- `MapShowCompletedQuests`: `0` (Standard) oder `1` (abgeschlossene Quests mit Haken-Symbol).
- `MapQuestsNearbyOnly`: `0` (Standard) oder `1` (nur Quests innerhalb von `ResourceScanRadiusMeters`).
- `MapShowChallengeQuests`: `0` (Standard) oder `1` (Herausforderungen auf der Weltkarte einschließen).
- `ResourceScanRadiusMeters`: `25.0` bis `1000.0` (Standard `300.0`).
- `PinUseTraceWaypoint`: `1` (Standard, Kompass- und Karten-Wegpunkt) oder `0` (normaler Karten-Pin).
- `PinColorIndex`: `0` bis `14`.
- `ReplacePreviousModPin`: `1` (Standard, vorherigen Mod-Pin automatisch ersetzen) oder `0`.
- `AudioFeedback`: `1` (Standard) oder `0`.
- `OverlayOpacity`: `160` bis `255` (Standard `242`).
- `UiScalePercent`: `80` bis `200` (Standard `100`, auch live in den Einstellungen von `100 %` bis `200 %` wählbar).
- `UseAcrylicBackdrop`: `1` (Standard, Windows-11-Acryl-Hintergrund mit automatischem Fallback) oder `0`.
- `WorldMapAutoDock`: `0` (Standard, optional) oder `1` (Seitenleiste beim Oeffnen der Weltkarte automatisch rechts andocken).
- `WorldMapCenterOnPin`: `1` (Standard, Weltkarten-Kamera beim Auswaehlen oder Markieren auf das Ziel zentrieren) oder `0`.

## Deinstallation

Lösche `NaxQuestHelper.asi`, `NaxQuestHelper.ini` und `NaxQuestHelper.log` aus dem Ordner `bin64\`. Falls keine anderen ASI-Mods installiert sind, kannst du auch `winmm.dll` entfernen.

## Lizenz

Lizenziert unter der **Nax Source-Available License 1.1**. Siehe `LICENSE` und `THIRD-PARTY-NOTICES.txt`.
