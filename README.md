[size=5][b]Nax-QuestHelper[/b][/size]

[b]Nax-QuestHelper[/b] is a native overlay and map assistant for [b]Crimson Desert[/b] that helps you find quest objectives, Visione Memory Fragments, regional Bounties, Abyss Nexus teleporters, and nearby loot without patching game files or affecting graphics performance.

[size=4][b]Features[/b][/size]
[list]
[*][b]Active Quests First (F6, English, German & Simplified Chinese):[/b] Press [b]F6[/b] in-game to open the Dark-Mode overlay and switch between English, German, and Simplified Chinese (中文) at any time. The default [b]Active[/b] view (and the [b]Main[/b], [b]Faction[/b], and [b]Side[/b] filters) shows only quests currently in your Quest Journal so you are never buried under unaccepted world triggers. Use the [b]World[/b] filter whenever you want to browse nearby unaccepted world encounters by distance.
[*][b]Minimap Icons on the World Map with Hover Tooltips:[/b] Shows helpful Minimap-only icons directly on the main World Map, including dropped items, books and notes, NPC interaction markers, lootable corpses, ocean drop crates, treasure chests, Abyss treasure chests, wandering merchants, and quest or puzzle gimmicks such as power sources, batteries, switches, Tesla coils, and cores ([font=Courier New]ShowMinimapIconsOnWorldMap=1[/font] by default, toggleable live in Settings). Hovering any mirrored or puzzle icon opens Crimson Desert's own tooltip card with the item, NPC, or gimmick name plus its category, distance, compass direction, and height difference. Moving NPCs stay updated automatically and icons disappear cleanly as soon as you loot or leave them.
[*][b]Visione Memory Fragment Tracker (Memories tab) & Map Cleanup:[/b] Lists all Visione Memory Fragments with region filters (Hernand, Pailune, Demeniss, Delesyia, Desert, Abyss, Archive), search, distance, compass direction, height indicators, and one-click map pinning. Defaults to [b]Unlearned Only[/b] and automatically hides already-learned Memory Fragment icons on both the World Map and Minimap ([font=Courier New]HideLearnedMemoriesOnMap=1[/font], toggleable live in Settings).
[*][b]Regional Bounty Tracker (Bounties tab):[/b] Lists all 55 regional land Bounties across Hernand, Pailune, Demeniss, Delesyia, and Tommaso with live [b]ACTIVE[/b], [b]AVAILABLE[/b], and [b]COMPLETED[/b] status, region filters, bounty clues, exact outlaw locations, Constabulary/Jail turn-in locations, and one-click [b]Pin Outlaw Location[/b] and [b]Pin Turn-In Jail[/b] buttons.
[*][b]Abyss Nexus Teleporter Tracker (Teleporters tab) & Blue vs Grey Map Icons:[/b] Lists all 294 Abyss Nexus fast-travel pads (Field, Sky Island, Housing, Quest, and Boss Rush) with nearest landmarks, region filters, [b]ACQUIRED[/b] (green) vs [b]MISSING[/b] (gold) badges, a [b]Showing All / Missing Only[/b] toggle, and one-click map pinning. On both the World Map and Minimap ([font=Courier New]RevealTeleportersOnMap=1[/font] by default, toggleable live in Settings), [b]activated pads[/b] stay bright [b]Blue[/b] (fast-travel ready) while [b]unactivated pads[/b] appear as [b]Grey[/b] Abyss Nexus icons with fast travel locked until you visit them. Stepping onto a pad flips its icon live from Grey to Blue.
[*][b]Full Quest Chains & Item Hints:[/b] Even when the in-game tracker only tells you to talk to a quest giver, [b]Nax-QuestHelper[/b] shows the full chain of completed, current, and upcoming steps, target locations, live [i]owned / required[/i] counts across your bags, and official item gathering hints.
[*][b]One-Click Native Map Pins & Compass Waypoints:[/b] Places real in-game compass trace waypoints or standard map pins in a single click. [b]Nax-QuestHelper[/b] manages only its own pins and never deletes or overwrites the pins you placed yourself.
[*][b]Clean Nearby Loot, Resource, Wildlife & NPC Finder (Nearby tab):[/b] Scans your surroundings (100 m to 1000 m, default 300 m) for dropped items and treasure chests ([b][LOOT][/b]), crops and gatherable resources (barley, wheat, ore veins, trees, herbs), huntable wildlife ([b][WILD][/b]), merchants, unique NPCs, and enemies. Matches actors directly against their real in-game drop tables (so searching "barley" or "meat" finds the actual crops and animals that drop them), displays localized names and drop summaries, filters out decorative clutter and housing props, shows an active filter banner, and lets you pin any result in one click.
[*][b]Safe & Compatible:[/b] Works seamlessly with DX12, DLSS Frame Generation, HDR, and ultrawide monitors. Leaves your game files, save files, and [font=Courier New]WorldMap[/font]/[font=Courier New]MiniMap[/font] vtables completely untouched, and coexists cleanly with other ASI and map mods such as DesertLink Live Map and Simple Cinematic Travel (if using DesertLink Live Map, rebind [font=Courier New]ToggleMenu[/font] in Settings or [font=Courier New]NaxQuestHelper.ini[/font] so it does not overlap DesertLink's [b]F6[/b] icon toggle).
[*][b]Custom Hotkeys, UI & Font Scale & Live Settings:[/b] Scale the entire overlay and all fonts cleanly from [b]100%[/b] to [b]200%[/b] (or [font=Courier New]80[/font] to [font=Courier New]200[/font] via [font=Courier New]UiScalePercent[/font] in [font=Courier New]NaxQuestHelper.ini[/font]), and rebind any hotkey (single keys, Ctrl/Alt/Shift combos, or Mouse 3/4/5) directly inside the [b]Settings[/b] tab. Settings save automatically and apply live while playing.
[/list]

[size=4][b]Installation[/b][/size]
[list=1]
[*]Extract the archive into your Crimson Desert root folder so that [font=Courier New]NaxQuestHelper.asi[/font] and [font=Courier New]NaxQuestHelper.ini[/font] are placed inside [font=Courier New]bin64\[/font] next to [font=Courier New]CrimsonDesert.exe[/font].
[*]If you do not already have an ASI loader ([font=Courier New]winmm.dll[/font]) in [font=Courier New]bin64\[/font], download the [b]Main File[/b] ([font=Courier New]Nax-QuestHelper-v1.3.11.zip[/font]).
[*]If you already have [font=Courier New]winmm.dll[/font] installed from another mod, download the [b]ASI Only[/b] file ([font=Courier New]Nax-QuestHelper-v1.3.11-ASI-Only.zip[/font]) and keep your existing [font=Courier New]winmm.dll[/font].
[*]Launch Crimson Desert normally through Steam and press [b]F6[/b] once you are in the world.
[/list]

[size=4][b]Default Hotkeys[/b][/size]
[list]
[*][b]F6[/b] - Open or close the Nax-QuestHelper overlay
[*][b]F5[/b] - Refresh quests and nearby targets
[*][b]None (configurable)[/b] - Pin selected quest objective ([font=Courier New]PinSelected[/font])
[*][b]None (configurable)[/b] - Clear active mod pin ([font=Courier New]ClearPin[/font])
[/list]

[size=4][b]Configuration (NaxQuestHelper.ini)[/b][/size]
[list]
[*][font=Courier New]Language[/font]: [font=Courier New]en[/font], [font=Courier New]de[/font], or [font=Courier New]zh[/font] (also switchable live in the overlay header).
[*][font=Courier New]ShowWorldEncounters[/font]: [font=Courier New]0[/font] (default, active journal quests only) or [font=Courier New]1[/font] (include unaccepted world encounters).
[*][font=Courier New]ShowChallenges[/font]: [font=Courier New]0[/font] (default, hide world challenges/mini-games) or [font=Courier New]1[/font].
[*][font=Courier New]ShowCompletedSteps[/font]: [font=Courier New]1[/font] (default) or [font=Courier New]0[/font].
[*][font=Courier New]HideLearnedMemoriesOnMap[/font]: [font=Courier New]1[/font] (default, hide learned Memory Fragments on the World Map and Minimap) or [font=Courier New]0[/font].
[*][font=Courier New]RevealTeleportersOnMap[/font]: [font=Courier New]1[/font] (default, show activated Abyss Nexus pads in Blue and unactivated pads in Grey with fast travel locked) or [font=Courier New]0[/font] (show activated pads only).
[*][font=Courier New]ShowMinimapIconsOnWorldMap[/font]: [font=Courier New]1[/font] (default, show Minimap-only icons on the World Map with hover tooltips) or [font=Courier New]0[/font].
[*][font=Courier New]ResourceScanRadiusMeters[/font]: [font=Courier New]25.0[/font] to [font=Courier New]1000.0[/font] (default [font=Courier New]300.0[/font]).
[*][font=Courier New]PinUseTraceWaypoint[/font]: [font=Courier New]1[/font] (default, compass + map trace waypoint) or [font=Courier New]0[/font] (standard map pin).
[*][font=Courier New]PinColorIndex[/font]: [font=Courier New]0[/font] to [font=Courier New]14[/font].
[*][font=Courier New]ReplacePreviousModPin[/font]: [font=Courier New]1[/font] (default, replace previous mod pin automatically) or [font=Courier New]0[/font].
[*][font=Courier New]AudioFeedback[/font]: [font=Courier New]1[/font] (default) or [font=Courier New]0[/font].
[*][font=Courier New]OverlayOpacity[/font]: [font=Courier New]160[/font] to [font=Courier New]255[/font] (default [font=Courier New]242[/font]).
[*][font=Courier New]UiScalePercent[/font]: [font=Courier New]80[/font] to [font=Courier New]200[/font] (default [font=Courier New]100[/font], also selectable live in Settings from [font=Courier New]100%[/font] to [font=Courier New]200%[/font]).
[/list]

[size=4][b]Uninstall[/b][/size]
Delete [font=Courier New]NaxQuestHelper.asi[/font], [font=Courier New]NaxQuestHelper.ini[/font], and [font=Courier New]NaxQuestHelper.log[/font] from your [font=Courier New]bin64\[/font] folder. If you have no other ASI mods installed, you can also remove [font=Courier New]winmm.dll[/font].

[size=4][b]License[/b][/size]
Licensed under the [b]Nax Source-Available License 1.1[/b]. See [font=Courier New]LICENSE[/font] and [font=Courier New]THIRD-PARTY-NOTICES.txt[/font].

[line]

[size=5][b]Nax-QuestHelper (Deutsch)[/b][/size]

[b]Nax-QuestHelper[/b] ist ein natives Overlay und Karten-Werkzeug für [b]Crimson Desert[/b], mit dem du Quest-Ziele, Visione-Erinnerungsfragmente, regionale Kopfgelder, Abyss-Nexus-Teleporter sowie Beute und Ressourcen in deiner Nähe findest, ohne Spieldateien zu verändern oder die Grafikleistung zu beeinträchtigen.

[size=4][b]Funktionen[/b][/size]
[list]
[*][b]Aktive Quests zuerst (F6, Deutsch, Englisch & Chinesisch):[/b] Drücke im Spiel [b]F6[/b], um das Dark-Mode-Overlay zu öffnen und jederzeit zwischen Deutsch, Englisch und vereinfachtem Chinesisch (中文) zu wechseln. Standardmäßig zeigen die Ansicht [b]Aktiv[/b] sowie die Filter [b]Haupt[/b], [b]Fraktion[/b] und [b]Neben[/b] nur Quests aus deinem aktuellen Quest-Journal. Über den Filter [b]Welt[/b] kannst du jederzeit nach Entfernung sortierte Welt-Ereignisse in deiner Nähe anzeigen.
[*][b]Minikarten-Symbole auf der Weltkarte mit Hover-Tooltips:[/b] Zeigt nützliche reine Minikarten-Symbole direkt auf der Haupt-Weltkarte an, darunter abgelegte Gegenstände, Bücher und Notizen, NPC-Interaktionssymbole, plünderbare Leichen, Treibgut-Kisten, Schatztruhen, Abyss-Schatztruhen, Wanderhändler sowie Quest- und Rätselobjekte wie Energiequellen, Batterien, Schalter, Tesla-Spulen und Kerne ([font=Courier New]ShowMinimapIconsOnWorldMap=1[/font] standardmäßig aktiv, live in den Einstellungen umschaltbar). Beim Überfahren mit der Maus erscheint die spielinterne Tooltip-Karte mit Gegenstands-, NPC- oder Objektnamen samt Kategorie, Entfernung, Himmelsrichtung und Höhenunterschied. Bewegliche NPCs werden automatisch aktualisiert und aufgehobene Objekte verschwinden sofort wieder.
[*][b]Visione-Erinnerungsfragmente (Erinnerungen-Tab) & saubere Karte:[/b] Listet alle Visione-Erinnerungsfragmente mit Regionsfiltern (Hernand, Pailune, Demeniss, Delesyia, Wüste, Abyss, Archiv), Suche, Entfernung, Himmelsrichtung, Höhenangabe und Ein-Klick-Pin auf. Zeigt standardmäßig [b]Nur ungelernte[/b] und blendet bereits gelernte Erinnerungen automatisch auf Weltkarte und Minikarte aus ([font=Courier New]HideLearnedMemoriesOnMap=1[/font], live in den Einstellungen umschaltbar).
[*][b]Regionale Kopfgelder (Kopfgelder-Tab):[/b] Listet alle 55 regionalen Kopfgelder in Hernand, Pailune, Demeniss, Delesyia und Tommaso mit Live-Status ([b]AKTIV[/b], [b]OFFEN[/b], [b]ERLEDIGT[/b]), Regionsfiltern, Steckbrief-Hinweisen, exakten Banditen-Positionen, Wache-/Gefängnis-Abgabeorten sowie Ein-Klick-Buttons für [b]Bandit markieren[/b] und [b]Abgabe markieren[/b].
[*][b]Abyss-Nexus-Teleporter (Teleporter-Tab) & Blau vs. Grau auf der Karte:[/b] Listet alle 294 Abyss-Nexus-Schnellreisepunkte (Feld, Himmelsinseln, Unterkunft, Quest und Boss Rush) mit nächstgelegenem Orientierungspunkt, Regionsfiltern, [b]AKTIVIERT[/b]- (Grün) und [b]FEHLT[/b]-Markierungen (Gold), Umschalter ([b]Alle zeigen / Nur fehlende[/b]) und Ein-Klick-Pin. Auf Weltkarte und Minikarte ([font=Courier New]RevealTeleportersOnMap=1[/font] standardmäßig aktiv, live umschaltbar) bleiben [b]aktivierte Punkte Blau[/b] (Schnellreise verfügbar), während [b]noch nicht aktivierte Punkte Grau[/b] erscheinen und für die Schnellreise gesperrt bleiben, bis du sie betrittst. Beim Aktivieren wechselt das Symbol live auf Blau.
[*][b]Vollständige Quest-Ketten & Sammelhinweise:[/b] Selbst wenn der spielinterne Tracker nur „Sprechen“ anzeigt, siehst du alle abgeschlossenen, aktuellen und kommenden Schritte, Zielorte, Live-Bestände ([i]im Besitz / benötigt[/i]) aus deinen Taschen sowie offizielle Sammelhinweise.
[*][b]Native Karten-Pins & Kompass-Wegpunkte per Klick:[/b] Setzt echte spielinterne Kompass-Wegpunkte oder normale Karten-Pins mit einem Klick. [b]Nax-QuestHelper[/b] verwaltet nur eigene Pins und löscht oder überschreibt niemals deine selbst gesetzten Markierungen.
[*][b]Aufgeräumter Finder für Beute, Ressourcen, Wildtiere & NPCs (Nähe-Tab):[/b] Scannt deine Umgebung (100 m bis 1000 m, Standard 300 m) nach abgelegten Gegenständen und Truhen ([b][LOOT][/b]), Feldfrüchten und Sammelressourcen (Gerste, Weizen, Erzadern, Bäume, Kräuter), jagdbaren Wildtieren ([b][WILD][/b]), Händlern, einzigartigen NPCs und Gegnern. Gleicht Akteure direkt mit ihren echten Drop-Tabellen ab (sodass Suchen nach „Gerste“ oder „Fleisch“ die passenden Felder und Tiere findet), zeigt lokalisierte Namen samt Beutevorschau, filtert Deko- und Unterkunfts-Objekte heraus, zeigt ein aktives Filterbanner und setzt per Klick einen Pin.
[*][b]Sicher & kompatibel:[/b] Funktioniert reibungslos mit DX12, DLSS Frame Generation, HDR und Ultrawide-Monitoren. Lässt Spieldateien, Spielstände sowie die [font=Courier New]WorldMap[/font]-/[font=Courier New]MiniMap[/font]-Vtables unberührt und läuft problemlos parallel zu anderen ASI- und Karten-Mods wie DesertLink Live Map und Simple Cinematic Travel (bei Nutzung von DesertLink Live Map einfach [font=Courier New]ToggleMenu[/font] in den Einstellungen oder in [font=Courier New]NaxQuestHelper.ini[/font] umbelegen, damit es sich nicht mit DesertLinks [b]F6[/b]-Umschalter überschneidet).
[*][b]Eigene Tastenkürzel, UI- & Schriftgröße & Live-Einstellungen:[/b] Skaliere das gesamte Overlay samt allen Schriften sauber von [b]100 %[/b] bis [b]200 %[/b] (oder [font=Courier New]80[/font] bis [font=Courier New]200[/font] über [font=Courier New]UiScalePercent[/font] in [font=Courier New]NaxQuestHelper.ini[/font]) und belege jede Taste (Einzeltasten, Strg/Alt/Umschalt-Kombinationen oder Maus 3/4/5) direkt im Tab [b]Einstellungen[/b]. Alle Änderungen werden automatisch gespeichert und sofort im Spiel übernommen.
[/list]

[size=4][b]Installation (Deutsch)[/b][/size]
[list=1]
[*]Entpacke das Archiv in deinen Crimson-Desert-Hauptordner, sodass [font=Courier New]NaxQuestHelper.asi[/font] und [font=Courier New]NaxQuestHelper.ini[/font] im Ordner [font=Courier New]bin64\[/font] neben [font=Courier New]CrimsonDesert.exe[/font] liegen.
[*]Falls du noch keinen ASI-Loader ([font=Courier New]winmm.dll[/font]) in [font=Courier New]bin64\[/font] installiert hast, lade die [b]Hauptdatei[/b] ([font=Courier New]Nax-QuestHelper-v1.3.11.zip[/font]) herunter.
[*]Falls du bereits [font=Courier New]winmm.dll[/font] durch eine andere Mod installiert hast, lade die Datei [b]ASI Only[/b] ([font=Courier New]Nax-QuestHelper-v1.3.11-ASI-Only.zip[/font]) herunter und behalte deine vorhandene [font=Courier New]winmm.dll[/font].
[*]Starte Crimson Desert wie gewohnt über Steam und drücke im Spiel [b]F6[/b].
[/list]

[size=4][b]Standard-Tastenkürzel[/b][/size]
[list]
[*][b]F6[/b] - Nax-QuestHelper-Overlay öffnen oder schließen
[*][b]F5[/b] - Quests und nahe Ziele aktualisieren
[*][b]None (konfigurierbar)[/b] - Ausgewähltes Quest-Ziel markieren ([font=Courier New]PinSelected[/font])
[*][b]None (konfigurierbar)[/b] - Aktiven Mod-Pin löschen ([font=Courier New]ClearPin[/font])
[/list]

[size=4][b]Konfiguration (NaxQuestHelper.ini)[/b][/size]
[list]
[*][font=Courier New]Language[/font]: [font=Courier New]en[/font], [font=Courier New]de[/font] oder [font=Courier New]zh[/font] (auch in der Kopfzeile des Overlays umschaltbar).
[*][font=Courier New]ShowWorldEncounters[/font]: [font=Courier New]0[/font] (Standard, nur aktive Journal-Quests) oder [font=Courier New]1[/font] (auch unangenommene Welt-Ereignisse anzeigen).
[*][font=Courier New]ShowChallenges[/font]: [font=Courier New]0[/font] (Standard, Herausforderungen/Minispiele ausblenden) oder [font=Courier New]1[/font].
[*][font=Courier New]ShowCompletedSteps[/font]: [font=Courier New]1[/font] (Standard) oder [font=Courier New]0[/font].
[*][font=Courier New]HideLearnedMemoriesOnMap[/font]: [font=Courier New]1[/font] (Standard, gelernte Erinnerungen auf Weltkarte und Minikarte ausblenden) oder [font=Courier New]0[/font].
[*][font=Courier New]RevealTeleportersOnMap[/font]: [font=Courier New]1[/font] (Standard, aktivierte Abyss-Nexus-Punkte in Blau und fehlende in Grau ohne Schnellreise anzeigen) oder [font=Courier New]0[/font] (nur aktivierte Punkte anzeigen).
[*][font=Courier New]ShowMinimapIconsOnWorldMap[/font]: [font=Courier New]1[/font] (Standard, Minikarten-Symbole mit Hover-Tooltips auf der Weltkarte anzeigen) oder [font=Courier New]0[/font].
[*][font=Courier New]ResourceScanRadiusMeters[/font]: [font=Courier New]25.0[/font] bis [font=Courier New]1000.0[/font] (Standard [font=Courier New]300.0[/font]).
[*][font=Courier New]PinUseTraceWaypoint[/font]: [font=Courier New]1[/font] (Standard, Kompass- und Karten-Wegpunkt) oder [font=Courier New]0[/font] (normaler Karten-Pin).
[*][font=Courier New]PinColorIndex[/font]: [font=Courier New]0[/font] bis [font=Courier New]14[/font].
[*][font=Courier New]ReplacePreviousModPin[/font]: [font=Courier New]1[/font] (Standard, vorherigen Mod-Pin automatisch ersetzen) oder [font=Courier New]0[/font].
[*][font=Courier New]AudioFeedback[/font]: [font=Courier New]1[/font] (Standard) oder [font=Courier New]0[/font].
[*][font=Courier New]OverlayOpacity[/font]: [font=Courier New]160[/font] bis [font=Courier New]255[/font] (Standard [font=Courier New]242[/font]).
[*][font=Courier New]UiScalePercent[/font]: [font=Courier New]80[/font] bis [font=Courier New]200[/font] (Standard [font=Courier New]100[/font], auch live in den Einstellungen von [font=Courier New]100 %[/font] bis [font=Courier New]200 %[/font] wählbar).
[/list]

[size=4][b]Deinstallation[/b][/size]
Lösche [font=Courier New]NaxQuestHelper.asi[/font], [font=Courier New]NaxQuestHelper.ini[/font] und [font=Courier New]NaxQuestHelper.log[/font] aus dem Ordner [font=Courier New]bin64\[/font]. Falls keine anderen ASI-Mods installiert sind, kannst du auch [font=Courier New]winmm.dll[/font] entfernen.

[size=4][b]Lizenz[/b][/size]
Lizenziert unter der [b]Nax Source-Available License 1.1[/b]. Siehe [font=Courier New]LICENSE[/font] und [font=Courier New]THIRD-PARTY-NOTICES.txt[/font].
