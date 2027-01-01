![DragonCast](media/banner-2400.png)

# DragonCast

**Stream to Twitch, YouTube, Kick and any RTMP/SRT server at the same time — straight from OBS Studio 33, without a restream service.** Extra recordings, extra canvases for vertical video, and the chat of every platform in one dock via Streamer.bot.

[![Latest release](https://img.shields.io/github/v/release/RedDragonNode/dragoncast?label=download&color=D92E45)](https://github.com/RedDragonNode/dragoncast/releases/latest)
![OBS Studio 33](https://img.shields.io/badge/OBS%20Studio-33-302E31)
![Windows x64](https://img.shields.io/badge/Windows-x64-0078D4)
[![License: GPL v2+](https://img.shields.io/badge/license-GPL%20v2%2B-blue)](LICENSE)

> DragonCast is an unofficial third-party plugin by RedDragonNode. It is not made, endorsed or supported by the OBS Project.

*Deutsch weiter unten.*

**[⬇ Download the installer](https://github.com/RedDragonNode/dragoncast/releases/latest)** · [Install](#installation-obs-33-windows) · [Report a bug](https://github.com/RedDragonNode/dragoncast/issues/new/choose) · [Request a feature](https://github.com/RedDragonNode/dragoncast/issues/new/choose)

## Highlights

- **Multistream from your own PC** — as many targets as you like, each with its own start/stop, status and bitrate, plus *Start all* / *Stop all*.
- **No extra encoder load if you want** — share the encoder of the main OBS stream, or give a target its own encoder (x264, NVENC, QSV, AMF).
- **Vertical video next to landscape** — extra canvases (e.g. 1080×1920) with their own preview, scenes and sources, streamed or recorded at the same time.
- **Extra recordings** — record a canvas or a different quality alongside the normal OBS recording.
- **One chat for all platforms** — Twitch, YouTube and Kick chat, events and viewer counts through [Streamer.bot](https://streamer.bot), with badges, emotes and a chat overlay source.
- **Works with your OBS sign-in** — the stream you connected in OBS (including Twitch Enhanced Broadcasting) shows up and can be started from the dock.
- **German and English**, following the OBS language.

## Screenshots

![OBS with the DragonCast dock on the right](media/screenshots/main-window.png)
*The DragonCast dock (right) with every stream target, its status and its canvas.*

| Stream targets per OBS profile | An extra canvas with its own dock |
| --- | --- |
| ![DragonCast Settings, Stream page](media/screenshots/settings-stream.png) | ![Canvas dock with preview, scenes and sources](media/screenshots/canvas-dock.png) |

## All features

- **DragonCast** dock with two sections, **Stream** and **Recording**: each entry with its status (stopped, connecting, live or recording with current bitrate, reconnecting, error), for streams also the frames dropped by the network as in OBS' statistics, and a start/stop button, plus **Start all** / **Stop all**
- **Start all** can start the streams one after another with an adjustable interval (Settings → Stream; default: one after another, 2 s apart), which spreads the load of encoders and connections; recordings always start at once. If OBS itself is signed in to a platform (for example Twitch), its own stream is started first and stopped along with the others.
- Additional docks **DragonCast Stream** and **DragonCast Recording** with only the streams or only the recordings (each with its own Start all / Stop all), for example to place them in different spots
- **Tools → DragonCast Settings** (or the ⚙ button in the dock) to manage streams, recordings, canvases, Streamer.bot and SleepyChat
- Streams and recordings belong to the **OBS profile**: switching the profile switches both lists
- **Stream**: tabs **Platform** (service list or custom server, stream key, optional authentication), **Encoder** and **Audio**
- **Recording**: tabs **Recording** (path, format and file name like in OBS), **Encoder** and **Audio**
- Encoder for each stream and recording:
  - **Share the main stream's encoder**: no extra CPU/GPU load; the OBS stream has to be running
  - **Separate encoder**: any video encoder OBS offers (x264, NVENC, QSV, AMF, …) with all of its settings and optional output resolution; audio track and audio encoder on the **Audio** tab
- Optionally start and stop a stream together with the OBS stream, and a recording together with the OBS recording
- Extra canvases (templates: vertical 1080x1920, vertical 720x1280, square 1080x1080 or a custom size), each with its own dock for preview, scenes and sources. Streams and recordings on the same canvas with identical settings can share one encoder.
- **Transition per canvas**: cut, fade or a stinger video of its own (e.g. a vertical version for the vertical canvas). For linked scenes it starts together with the transition of the main window. The sound of a canvas stinger is not mixed in; it comes from the main window's stinger.
- **Search when adding sources**: the “add source” window of a canvas has a search field for existing sources and scenes – all of them on the first page, otherwise the type chosen on the left.
- **Scenes, favourites, layouts and dock snapping** come from the companion plugin [**DragonDock**](https://github.com/RedDragonNode/dragondock) (Tools → DragonDock Settings): its scenes dock with folders and colours, the favourites dock, the layout bar with Live/Build and canvas layouts, snap layouts and the full-screen dock layout editor. DragonCast reports its docks and canvases to it; without DragonDock these parts are simply missing.
- **Streamer.bot** (DragonCast Settings → Streamer.bot): chat, events and viewer counts of **Twitch**, **YouTube** and **Kick** come from a running [Streamer.bot](https://streamer.bot) through its WebSocket server, with the accounts signed in there – DragonCast needs no sign-in or developer app of its own (TikTok is not supported). To send to the chat, enable "Authentication" in Streamer.bot's WebSocket server and enter the same password. The connection belongs to the **OBS profile** (`dragoncast-accounts.json` in the profile folder, password stored encrypted with DPAPI); for a second channel use a second Streamer.bot on another port.
  - **DragonCast Multi-Chat** dock: the chat of every platform with a line to write back – or, with a SleepyChat link, that page
  - **DragonCast Activity** dock: follows, subs, gift subs, bits, Kicks, raids, channel points, Super Chats, Super Stickers and memberships – or, with an activity link, the page of a SleepyChat feed with only events
  - **DragonCast Stream Info** dock: live state, viewers, title and category of each platform as Streamer.bot reports them, and the visibility of the YouTube stream
    - **Change title and category** on Twitch and Kick at once (own title per platform, result per platform). The 😀 in the text fields opens an emoji list with search, categories and recently used ones. The category field searches Twitch's categories while you type (with box art), and keeps favourites (☆) and recently used categories; **presets** save all fields, those for YouTube included, under a name, per OBS profile. This needs the Streamer.bot action "DragonCast Stream-Info": the dock's "Copy import text" button copies it, then use **Import** in Streamer.bot. YouTube only accepts changes for a live or scheduled broadcast.
    - **YouTube has a part of its own**: title (its own or the one of Twitch and Kick), description, visibility and category, with a button of its own. Live reactions, game title, thumbnail and playlist cannot be changed through Streamer.bot; for them a button opens the stream in the **DragonCast YouTube Studio** dock, right in OBS (sign in to Google there once per OBS profile; if Google refuses, "Open in browser" shows the same page in your normal browser). What you typed in the dock stays there when OBS restarts, per OBS profile.
    - **YouTube visibility**: set the current stream to public, unlisted or private, and – off by default – have every new YouTube stream switched to the visibility of your choice once, as soon as Streamer.bot reports it. A stream you change yourself afterwards stays as it is.
- **SleepyChat** page in the DragonCast settings: links of SleepyChat feeds – combined chat (**DragonCast Multi-Chat** dock), events only (**DragonCast Activity** dock) and any number of own feeds with a name of your choice. Per feed: "As dock" (listed under OBS' Docks as "DragonCast <name>") and "As source" (selectable in the **DragonCast Chat** source, which shows a feed in the stream without writing the link into the scene collection). A button opens SleepyChat itself in a window inside OBS that is not listed under Docks. The links belong to the profile and are stored encrypted.
- **Kick as a stream service**: choose "Kick" in the stream dialog instead of a custom server and paste only your stream key; the server is set.
- The OBS theme **RedDragon** (styles Drachenrot, Glut, Nacht and a custom style) comes with DragonDock; its colours are set under Tools → DragonDock Settings → Design.
- Automatic reconnect
- German and English, following the language set in OBS

## Installation (OBS 33+, Windows)

Download the newest release from [Releases](https://github.com/RedDragonNode/dragoncast/releases).

**Installer (recommended for a normal OBS install):** run `dragoncast-<version>-windows-x64-installer.exe`. It installs into `C:\ProgramData\obs-studio\plugins\dragoncast\`; for a portable OBS choose `<OBS folder>\plugins\dragoncast` instead. It asks for admin rights, warns while OBS is running, and DragonCast can be removed again in Windows' "Apps & features". The installer is not code-signed, so Windows SmartScreen may warn ("More info" → "Run anyway"). If you prefer, use the ZIP.

**ZIP:** copy the folder `dragoncast` from the ZIP into the OBS plugins folder:

- Normal install: `C:\ProgramData\obs-studio\plugins\dragoncast\` (`dragoncast.dll` and `data\`)
- Portable OBS: `<OBS folder>\plugins\dragoncast\`

Install [DragonDock](https://github.com/RedDragonNode/dragondock) as well (its own folder `plugins\dragondock\`): it provides the scenes dock, favourites, layouts, dock snapping and the RedDragon theme.

## Companion plugins

- **[DragonDock](https://github.com/RedDragonNode/dragondock)** — scenes dock with folders and colours, favourites, layout bar, dock snapping, the full-screen dock layout editor and the RedDragon theme. DragonCast hands its docks and canvases to it. Recommended.
- **[DragonNest](https://github.com/RedDragonNode/DragonNest)** — shows all Dragon plugins in one place, with their versions, READMEs and update notices.

## Usage

1. Open **Tools → DragonCast Settings** → **Stream** → **Add stream**.
2. Choose a service (or "Custom…" with a server URL) and enter the stream key on the **Platform** tab, then pick the encoder on the **Encoder** tab.
3. Extra recordings: **DragonCast Settings → Recording → Add recording**.
4. Start and stop streams and recordings in the **DragonCast** dock, one by one or all together.
5. For vertical video: **DragonCast Settings → Canvas → Add canvas**, fill its dock with scenes and sources, then select the canvas on the **Encoder** tab of a stream or recording.
6. For the theme: install DragonDock, restart OBS once, then choose **Settings → Appearance → RedDragon**.

Streams and recordings are saved per profile to `obs-studio\basic\profiles\<profile>\dragoncast.json`. Stream keys are stored there in plain text, the same way OBS stores its own stream key. OBS copies the file along when you duplicate or rename a profile; **Profile → Export** does not include it.

## Reporting bugs and ideas

Open an issue on GitHub: <https://github.com/RedDragonNode/dragoncast/issues/new/choose>. There is a form for bug reports and one for feature requests. For a bug, please attach your OBS log (**Help → Log Files → Upload Current Log File**) and describe what you did.

## Building

You need Visual Studio 2022 (C++ desktop workload) and CMake 3.28 or newer.

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --config RelWithDebInfo
cmake --install build_x64 --config RelWithDebInfo --prefix "C:\ProgramData\obs-studio\plugins"
```

The OBS 33.0.3 sources, obs-deps and Qt6 are downloaded automatically (see `buildspec.json`).

`src/third_party/browser-panel.hpp` is the panel interface of [obs-browser](https://github.com/obsproject/obs-browser) (GPL-2.0-or-later).

The installer is built with [Inno Setup 6](https://jrsoftware.org/isinfo.php) from `installer/dragoncast.iss`; it lands in `release/`:

```
ISCC.exe /DVersion=1.8.2 installer\dragoncast.iss
```

## Use of AI

<!-- TODO (RedDragonNode): check and complete this in your own words before publishing. -->
This plugin was developed with the help of Claude Code (Anthropic), an AI coding assistant, which wrote large parts of the source code according to RedDragonNode's specifications. RedDragonNode defined the features, tested every version in OBS and decides what goes into a release.

---

## Deutsch

**Gleichzeitig auf Twitch, YouTube, Kick und jeden RTMP/SRT-Server streamen – direkt aus OBS Studio 33, ohne Restream-Dienst.** Dazu zusätzliche Aufnahmen, eigene Canvases für Hochkant-Video und der Chat aller Plattformen in einem Dock über Streamer.bot.

> DragonCast ist ein inoffizielles Drittanbieter-Plugin von RedDragonNode. Es stammt nicht vom OBS Project und wird von dort weder unterstützt noch empfohlen.

**[⬇ Installer herunterladen](https://github.com/RedDragonNode/dragoncast/releases/latest)** · [Fehler melden](https://github.com/RedDragonNode/dragoncast/issues/new/choose) · [Wunsch einreichen](https://github.com/RedDragonNode/dragoncast/issues/new/choose)

**Das Wichtigste**

- **Multistream vom eigenen PC** – beliebig viele Ziele, jedes mit Start/Stopp, Status und Bitrate, dazu *Alle starten* / *Alle stoppen*.
- **Auf Wunsch ohne zusätzliche Encoder-Last** – den Encoder des OBS-Streams mitnutzen oder einem Ziel einen eigenen Encoder geben (x264, NVENC, QSV, AMF).
- **Hochkant neben Querformat** – eigene Canvases (z. B. 1080×1920) mit eigener Vorschau, Szenen und Quellen, gleichzeitig gestreamt oder aufgenommen.
- **Zusätzliche Aufnahmen** – einen Canvas oder eine andere Qualität neben der normalen OBS-Aufnahme aufnehmen.
- **Ein Chat für alle Plattformen** – Chat, Ereignisse und Zuschauerzahlen von Twitch, YouTube und Kick über [Streamer.bot](https://streamer.bot), mit Abzeichen, Emotes und einer Chat-Overlay-Quelle.
- **Mit deiner OBS-Anmeldung** – der in OBS verbundene Stream (auch Twitch Enhanced Broadcasting) erscheint im Dock und lässt sich dort starten.
- **Begleit-Plugins:** [DragonDock](https://github.com/RedDragonNode/dragondock) (Szenen-Dock, Favoriten, Layouts, Design) und [DragonNest](https://github.com/RedDragonNode/DragonNest) (alle Dragon-Plugins und Updates an einem Ort).

**Alle Funktionen**

- Dock **DragonCast** mit den Bereichen **Stream** und **Aufnahme**, Status und Starten/Stoppen, bei Streams auch die im Netzwerk ausgelassenen Frames wie in der OBS-Statistik, dazu **Alle starten** / **Alle stoppen**
- **Alle starten** kann die Streams zeitversetzt starten, mit einstellbarem Abstand (Einstellungen → Stream; Vorgabe: zeitversetzt, 2 s Abstand); das verteilt die Last von Encodern und Verbindungen. Aufnahmen starten immer sofort. Ist OBS selbst bei einer Plattform angemeldet (zum Beispiel Twitch), startet dessen eigener Stream als Erster mit und wird auch mit gestoppt.
- Zusätzliche Docks **DragonCast Stream** und **DragonCast Aufnahme** mit nur den Streams bzw. nur den Aufnahmen (jeweils eigenes Alle starten / Alle stoppen)
- Streams, Aufnahmen, Canvases, Streamer.bot und SleepyChat verwaltest du unter **Werkzeuge → DragonCast-Einstellungen** (oder ⚙ im Dock)
- Streams und Aufnahmen gehören zum **OBS-Profil**: Beim Profilwechsel wechseln beide Listen mit
- **Stream** mit den Reitern **Plattform** (Dienst oder eigener Server, Stream-Schlüssel, Authentifizierung), **Encoder** und **Audio**
- **Aufnahme** mit den Reitern **Aufnahme** (Pfad, Format, Dateiname wie in OBS), **Encoder** und **Audio**
- Encoder: Encoder des OBS-Streams mitnutzen oder eigener Encoder mit allen Einstellungen
- Eigene Canvases (Hochkant, Quadrat, eigene Größe) mit eigenem Dock für Vorschau, Szenen und Quellen
- **Übergang pro Canvas**: harter Schnitt, Überblenden oder ein eigenes Stinger-Video (z. B. eine Hochkant-Fassung für den Hochkant-Canvas). Bei gekoppelten Szenen startet er zusammen mit dem Übergang im Hauptfenster. Der Ton eines Canvas-Stingers wird nicht gemischt; er kommt vom Stinger des Hauptfensters.
- **Suche beim Hinzufügen**: Das Fenster „Quelle hinzufügen“ eines Canvas hat ein Suchfeld für vorhandene Quellen und Szenen – auf der ersten Seite über alle, sonst nur im links gewählten Typ.
- **Szenen, Favoriten, Layouts und Einrasten der Docks** kommen vom Begleit-Plugin [**DragonDock**](https://github.com/RedDragonNode/dragondock) (Werkzeuge → DragonDock-Einstellungen): sein Szenen-Dock mit Ordnern und Farben, das Favoriten-Dock, die Layout-Leiste mit Live/Bauen und Canvas-Layouts, das Einrasten und der Vollbild-Dock-Editor. DragonCast meldet ihm seine Docks und Canvases; ohne DragonDock fehlen diese Teile einfach.
- **Streamer.bot** (DragonCast-Einstellungen → Streamer.bot): Chat, Ereignisse und Zuschauerzahlen von **Twitch**, **YouTube** und **Kick** kommen von einem laufenden [Streamer.bot](https://streamer.bot) über dessen WebSocket-Server, mit den dort angemeldeten Konten – DragonCast braucht keine eigene Anmeldung und keine Entwickler-Apps (TikTok wird nicht unterstützt). Zum Senden in den Chat in Streamer.bot „Authentication“ aktivieren und dasselbe Passwort eintragen. Die Verbindung gehört zum **OBS-Profil**; für einen zweiten Kanal ein zweites Streamer.bot mit anderem Port. Dazu die Docks **DragonCast Multi-Chat** (Chat aller Plattformen mit Eingabezeile), **DragonCast Aktivität** (Follows, Abos, Bits, Kicks, Raids, Kanalpunkte, Super Chats, Mitgliedschaften) und **DragonCast Stream-Info** (Live-Status, Zuschauer, Titel, Kategorie). Im Stream-Info-Dock änderst du Titel und Kategorie auf Twitch und Kick gleichzeitig (auch eigener Titel pro Plattform). YouTube hat darunter einen eigenen Bereich mit Titel (eigener oder der von Twitch und Kick), Beschreibung, Sichtbarkeit und Kategorie und einem eigenen Knopf; für Live-Reaktionen, Titel des Spiels, Thumbnail und Playlist, die Streamer.bot nicht ändern kann, öffnet ein Knopf den Stream im Dock **DragonCast YouTube Studio** direkt in OBS (dort einmal pro OBS-Profil bei Google anmelden; lehnt Google das ab, zeigt „Im Browser öffnen“ dieselbe Seite im normalen Browser). Was du im Dock eingetragen hast, bleibt pro OBS-Profil auch nach einem Neustart von OBS stehen. Das 😀 in den Textfeldern öffnet eine Emoji-Auswahl mit Suche, Kategorien und zuletzt benutzten Emojis. Das Kategorie-Feld sucht beim Tippen in den Twitch-Kategorien (mit Bild) und merkt sich Favoriten (☆) und zuletzt benutzte Kategorien; **Presets** speichern alle Felder, auch die für YouTube, unter einem Namen, pro OBS-Profil. Dafür braucht Streamer.bot einmalig die Aktion „DragonCast Stream-Info“: im Dock „Import-Text kopieren“, dann in Streamer.bot **Import**. YouTube übernimmt Änderungen nur für einen laufenden oder geplanten Stream. Unter **Sichtbarkeit** stellst du den jetzigen Stream auf Öffentlich, Nicht gelistet oder Privat; mit **Neue Streams** (anfangs aus) stellt DragonCast jeden neuen Stream einmal auf die gewählte Sichtbarkeit, sobald Streamer.bot ihn meldet. Im Reiter **SleepyChat** der DragonCast-Einstellungen trägst du die Links deiner SleepyChat-Feeds ein: kombinierter Chat (Dock **DragonCast Multi-Chat**), nur Ereignisse (Dock **DragonCast Aktivität**) und beliebig viele eigene Feeds mit eigenem Namen. Pro Feed: „Als Dock“ (im Menü Docks als „DragonCast <Name>“) und „Als Quelle“ (auswählbar in der Quelle **DragonCast Chat**, die einen Feed im Stream zeigt, ohne den Link in die Szenensammlung zu schreiben). Ein Knopf öffnet SleepyChat selbst in einem Fenster in OBS, das nicht unter Docks steht. Die Links gehören zum Profil und werden verschlüsselt gespeichert. **Kick als Dienst:** Im Stream-Dialog gibt es „Kick“ statt Benutzerdefiniert; du fügst nur den Stream-Schlüssel ein, der Server ist vorgegeben.
- Das OBS-Design **RedDragon** (Stile Drachenrot, Glut, Nacht und ein eigener Stil) kommt mit DragonDock; seine Farben stellst du unter Werkzeuge → DragonDock-Einstellungen → Design ein.
- Die Sprache richtet sich nach der Einstellung in OBS

Installation unter OBS 33: am einfachsten mit dem Installer aus den [Releases](https://github.com/RedDragonNode/dragoncast/releases) (`dragoncast-<Version>-windows-x64-installer.exe`, nicht signiert, SmartScreen: „Weitere Informationen“ → „Trotzdem ausführen“), oder den Ordner `dragoncast` aus dem ZIP nach `C:\ProgramData\obs-studio\plugins\` kopieren (portabel: `<OBS-Ordner>\plugins\`). Installiere dazu [DragonDock](https://github.com/RedDragonNode/dragondock) (eigener Ordner `plugins\dragondock\`): Es bringt Szenen-Dock, Favoriten, Layouts und das Einrasten der Docks.

Fehler und Wünsche meldest du bitte als Issue auf GitHub: <https://github.com/RedDragonNode/dragoncast/issues/new/choose> (je ein Formular für Fehler und für Wünsche), bei Fehlern mit OBS-Log (**Hilfe → Logdateien → Aktuelle Logdatei hochladen**).

## License

GPL-2.0-or-later, see [LICENSE](LICENSE). Based on [obs-plugintemplate](https://github.com/obsproject/obs-plugintemplate).
