# AmiWordCraft – Plan (Stand 07.12.2026)

Ziel: Textverarbeitung im Look & Workflow von **WordCraft** (github.com/storytold/wordcraft)
nativ für AmigaOS, in C (+ 68k-Asm für Hotspots). Kein Rust, keine Emulation.

## 1. Ausgangslage Upstream (gemessen am Klon 07.12.2026, HEAD 34a7481f)

| | |
|---|---|
| Sprache | Rust, egui/wgpu-GPU-UI |
| Umfang | **~423.000 Zeilen Rust**, 16 Crates + 3 Apps |
| Größte Teile | engine 115k, ui-egui 107k, layout 59k, validate 46k, doc 31k, docx 17k |
| Tempo | **~1.670 Commits in den letzten 30 Tagen** (~55/Tag), PR-Nr. ~10.000 |
| Funktionen | 524 Katalog-Features, 422+ Befehle, 22 Ribbon-Tabs |
| Lizenz | MIT OR Apache-2.0 → Portierung erlaubt, Attribution/NOTICE mitführen |

**Konsequenz:** Ein 1:1-Port (Zeile für Zeile) ist nicht machbar und auch nicht sinnvoll
(GPU-UI, HarfRust-Shaping, krilla-PDF …). Machbar ist eine **Neuimplementierung in C**, die
WordCraft optisch und im Bedienkonzept nachbildet und dieselben *Daten* nutzt (Befehls-IDs,
Ribbon-Layout, Feature-Katalog, Übersetzungen, Fonts, Testdokumente).

## 2. Zielsysteme – zwei Stufen

| | **Basis** | **Top** |
|---|---|---|
| Testgerät | 68030-Amiga im LAN (amiagent) | PiStorm-Amiga im LAN (amiagent) |
| CPU | 68030 **ohne FPU** | PiStorm/Emu68 (68040+FPU, ~400–600 MIPS) |
| Grafik | ECS, **eigener Screen 640×512 PAL Hires-Interlace, 4 Farben** (2 Bitplanes) | RTG P96 (CGX-Fallback), 24/32 Bit, bis 1920×1080 |
| RAM | 64 MB Fast, 1 MB Chip | ~330 MB Fast |
| OS | 3.2 (Kick 47.10) | 3.2.3 (Kick 47.13) |
| Look | „Classic“: abgespeckt, 4 Farben, flimmerarm (s.u.) | voller WordCraft-Look: Ribbon, AA-Text, Seitenschatten, Dark-Mode |


### ECS-Darstellungsregeln (Interlace, 4 Farben) – Entscheidung 07.12.2026

- 2 Bitplanes, 640×512 → 80 KB Chip pro Puffer; Scrollen per Blitter.
- Palette niedrigkontrastig für Flächen: z.B. 0 Hellgrau (Hintergrund/Papier-Umfeld),
  1 Schwarz (Text), 2 Weiß (Papier), 3 Mittelblau (Akzent/Auswahl/Ribbon-Tab).
- **Keine 1-Pixel-Horizontalen:** waagerechte Linien/Ränder mind. 2 px hoch, Senkrechte dürfen 1 px sein.
  Rahmen möglichst durch Flächen statt Linien (Ribbon als Fläche, Gruppen durch Abstand).
- Harte Hell/Dunkel-Kanten waagerecht vermeiden; Übergänge über Mittelton.
- Schrift: TTF monochrom, Zeilenhöhe in Interlace ≈ doppelt (Pixel sind halb so hoch);
  dünne waagerechte Striche beim Rasterisieren auf 2 Zeilen verstärken („Deflicker-Raster“).
- Icons im Ribbon: wenige, 2 px starke Formen; Beschriftung bevorzugt.

Wichtiger Unterschied zu AmiPixelShop: dort wurden 030/ECS bewusst gestrichen. Hier ist 030/ECS
Pflicht → Konsequenzen:

- **Kein FPU-Zwang:** gesamtes Layout in Ganzzahlen (Twips, 1/20 pt – Word rechnet selbst so),
  Fixpunkt für Skalierung. Damit entfallen auch die gcc-Soft-Float- und mathieee-Fallen.
- **Zwei Builds aus einem Quellbaum:** `-m68020` (Basis, ohne FPU) und `-m68040 -m68881` (PiStorm).
- **Display-Abstraktion** (`gfx_*`): ein Backend chunky/RTG (p96WritePixelArray, wie AmiPixelShop),
  ein Backend planar/ECS (Text direkt als 1–2-Bit-Glyphen in Bitplanes, Blitter für Scroll/Füllung).
  Oberhalb davon sieht der Code nur „Rechteck füllen / Glyph zeichnen / Bild blitten“.
- **Inkrementell rechnen** wie Upstream: Absatz-Layout gecacht, nur geänderte Zeilen neu
  setzen/zeichnen. Final Writer/Wordworth liefen auf 020/030 – das Ziel ist realistisch.

## 3. Architektur (C, Schichten wie Upstream)

```
L0  geom.c      Einheiten (Twips/EMU/pt), Rechtecke, Fixpunkt
L1  doc.c       Dokumentmodell: Story → Absätze → Runs (Piece-Table pro Absatz), Styles,
                Nummerierung, Tabellen, Sections; Undo als Snapshot von Absatz-Refs
L1  font.c      stb_truetype + Glyph-Cache (pro Größe/Zoom), Kerning, Metriken;
                Amiga-Bitmapfonts als Fallback für ECS-UI
L2  zip.c/xml.c zlib (vorhanden aus AmiPixelShop) + eigener Streaming-XML-Parser
L2  fmt_*.c     TXT, RTF, Markdown, DOCX (lesen/schreiben), später ODT, HTML
L2  layout.c    Zeilenumbruch, Tabs, Ausrichtung, Seitenfluss, Kopf/Fußzeilen, Tabellen
                → Display-Liste (Glyphen, Boxen, Bilder) pro Seite
L3  render.c    Display-Liste → gfx-Backend (RTG chunky AA / ECS planar)
L3  pdf.c       eigener kleiner PDF-Writer (TTF-Subset), später
L4  engine.c    Session, Befehlsregister mit **denselben Befehls-IDs wie WordCraft**
                (z.B. `format.bold`), Keymap, Ansicht
L6  ui_*.c      eigenes Widget-Toolkit (Erfahrung AmiPixelShop): Ribbon, Backstage,
                Lineale, Navigationsbereich, Statusleiste, Dialoge
apps            main.c (Amiga), host_main.c (macOS-Testbuild des Kerns)
```

Prinzip aus AmiPixelShop übernommen: eigener Screen, eigenes leichtgewichtiges Toolkit
(kein MUI/ReAction), Hotloops ggf. in vasm, verzweigungsarme Schleifen für Emu68.

## 4. „Updates parallel zu GitHub“ – Strategie

Commits lassen sich nicht automatisch von Rust nach C übertragen. Was geht:

1. **`upstream.rev`** – gepinnter Upstream-Stand (wie deren `craft-i18n.rev`).
2. **Daten statt Code übernehmen** (per Skript, automatisch bei jedem Sync):
   - Befehlsliste (`wordcraft-cli commands`), Feature-Katalog (`engine/src/catalog.rs`),
     Ribbon-Layout (`engine/src/ribbon.rs`) → generierte C-Tabellen
   - Übersetzungen (craft-i18n, inkl. Deutsch) → Amiga-`.catalog`/eigene Tabellen
   - Fonts (Source Serif/Sans, Inter – OFL), Icons (Lizenz je Datei prüfen, ATTRIBUTION.md)
3. **`tools/upstream_diff.py`** – erzeugt pro Sync einen Bericht: neue/geänderte Befehle,
   Ribbon-Änderungen, Parity-Checklist-Diff, relevante Commit-Titel (gefiltert auf
   doc/layout/docx/engine). Daraus wählen wir, was portiert wird.
4. **Differential-Tests:** Kern auch auf dem Mac bauen; `wordcraft-cli text/inspect/convert`
   auf Upstream-Korpus vs. unseren Host-Build vergleichen (Text, Absatzstruktur, Seitenzahl).
   Dazu wie gelernt: numerischen Code zusätzlich mit `-O3 -m68040` auf dem Amiga testen.
5. **Eigene Parity-Liste** `docs/parity.md` (Feature-Katalog-IDs → Status) – zeigt jederzeit,
   wie weit wir hinter Upstream liegen.

Realistisch: wir folgen **Features, nicht Commits** – z.B. ein Sync pro Woche/Release.

## 5. Funktionsumfang – Priorisierung

**MVP (muss):** Tippen, Auswahl (Maus/Tastatur), Zwischenablage (clipboard.device, Text),
Undo/Redo, Zeichenformat (Schrift, Größe, F/K/U, Farbe), Absatzformat (Ausrichtung, Einzüge,
Abstände, Tabs), Formatvorlagen + Galerie, Listen, Seiten/Ränder, Kopf-/Fußzeilen,
Suchen/Ersetzen, DOCX lesen+schreiben, TXT/RTF, Drucken (printer.device), Home-Tab-Ribbon,
Lineal, Statusleiste, Navigationsbereich, Backstage (Neu/Öffnen/Zuletzt/Speichern).

**Danach:** Tabellen, Bilder (datatypes), Insert/Layout/Design-Tabs, PDF-Export, Markdown/ODT/HTML,
Silbentrennung, Rechtschreibung (Deutsch fehlt upstream → Hunspell-de, Lizenz klären),
Kommentare, Änderungsverfolgung, Fußnoten, Inhaltsverzeichnis, Zoom/Mehrseitenansicht, Dark-Mode.

**Später/nur RTG:** Serienbrief, Zitate/Literatur, Gleichungen, SmartArt/Charts, Zeichnen.
**Nicht geplant:** MCP/Agenten-Kanal, Zotero, Bidi/komplexe Schriften (kein HarfRust),
Makro/VBA, .doc-97-Import (evtl. später), Online-Funktionen.

## 6. Meilensteine

| M | Inhalt | Abnahme |
|---|---|---|
| **M0** Prototyp & Messung | Screen öffnen (RTG + ECS), stb_truetype-Glyph-Cache, einen Absatz setzen und tippen | Tipp-Latenz < 30 ms auf 030 (Emulator/echt) und PiStorm; Grundsatzentscheid ECS-Darstellung |
| **M1** Kern | doc.c, Piece-Table, Caret/Auswahl, Undo, TXT laden/speichern, Host-Build + Tests | 100-Seiten-Text flüssig editierbar |
| **M2** Layout | Seitenfluss, Absatz-/Zeichenformat, Styles, Ränder, Kopf/Fuß | Seitenumbruch = Upstream auf Korpus (±1 Zeile) |
| **M3** UI | Ribbon Home (Daten aus Upstream), Lineal, Statusleiste, Backstage, Dialoge | sieht aus wie WordCraft-Screenshot (RTG) |
| **M4** DOCX | zip/xml, Lesen + Schreiben, Roundtrip-Tests gegen Upstream-Korpus | Word/WordCraft öffnet unsere Dateien |
| **M5** Erste Beta | Listen, Suchen/Ersetzen, Drucken, RTF, Updater (signiert, wie AmiPixelShop) | Release GitHub + Aminet |
| **M6+** | Tabellen, Bilder, PDF, Rechtschreibung, Review … laufend per Upstream-Sync | |

## 7. Werkzeuge & Wissen aus AmiPixelShop (übernehmen)

- bebbo m68k-amigaos-gcc 16.2 + vasm (`~/opt/m68k-amigaos-gcc-16.2`), Makefile-Muster, `make serve` + wget-Deploy
- **Fallen:** `-m68881` sonst Soft-Float (bei 040-Build); libnix-floorf & Co. zerstören fp2–fp7 (fmath.h);
  gcc16 -O3 Fehlkompilierung bei verketteten Zuweisungen → Host-Tests auch auf Amiga;
  libnix ignoriert `__stack` → eigenes StackSwap (Start vom Icon mit 8 KB);
  in Worker-Prozessen kein sprintf/malloc; schwere Arbeit auf Prio −1, Amiga nicht aushungern
- Wiederverwendbar: gfx/RTG-Blit, UI-Toolkit-Grundlagen, stb_truetype/Textcode, zlib, Updater
  (Ed25519/TweetNaCl, Dropbox→GitHub), Release-Ablauf GitHub/Aminet
- Test an beiden echten Geräten per amiagent (PiStorm .149, 030/ECS .171)

## 8. Risiken

| Risiko | Gegenmaßnahme |
|---|---|
| ECS 4 Farben Interlace → kein echter WYSIWYG-Look, Flimmern | „Classic“-Theme mit Deflicker-Regeln (§2); voller Look nur RTG |
| 030 zu langsam für TTF-Rendering | Glyph-Cache, Bitmap-Vorrendering pro Zoomstufe, inkrementelles Neuzeichnen |
| DOCX-Komplexität (Upstream: 17k Zeilen nur docx) | unbekannte Teile roh mitführen und beim Speichern unverändert zurückschreiben |
| Upstream-Tempo (55 Commits/Tag) | Features statt Commits folgen, Parity-Liste, Daten-Import automatisiert |
| Name/Marke „WordCraft“ (ArtCraft-Team) | Namen klären (z.B. „AmiWordCraft“ nur mit Bezug „inspired by/port of“) – wie bei AmiPixelShop |
| Speicher auf Basis-Maschine | Absätze kompakt, Bilder nur als Vorschau, Streaming-XML |

## 10. M0-Ergebnisse (07.12.2026)

Prototyp `src/` (main/gfx/font), Builds `AmiWordCraft` (040+FPU) und `AmiWordCraft030` (ohne FPU),
Deploy/Test per `tools/ami.py <030|pi> deploy|sh|shot|type|key|click`, Messung `... BENCH`.

| Messung | 68030 ECS 640×512×4 | PiStorm RTG 1920×1080 |
|---|---|---|
| Tippen, Schnitt (300 Zeichen) | **15,5 ms** (erste Version 89 ms) | **0,85 ms** |
| Tippen, Spitze (Neuumbruch + Verschieben) | 62–90 ms | 7 ms |
| Cursor | 9 ms | 0,6 ms |
| ganzer Bildschirm neu | 190 ms | 35 ms |
| Glyphen rastern (kalt, Soft-Float) | 5,9 s | 0,06 s |
| Start bis Bild (Glyph-Cache auf Disk) | 0,74 s | 0,40 s |

Erkenntnisse:
- Nur geänderte Zeilen zeichnen (Umbruch-Diff) brachte auf dem 030 Faktor 4–6.
- Höhenänderung: ECS verschiebt per Blitter (ClipBlit); auf PiStorm-RTG ist ClipBlit langsamer
  (42 ms) als den Puffer neu zu übertragen (7 ms) → RTG überträgt direkt.
- stb_truetype ohne FPU: ~40 ms/Glyph → Glyph-Cache-Dateien `fonts/<Font>-<px>.ecs1|rgb`.
  Für Releases mitliefern (oder auf dem Mac vorbacken), dann startet der 030 in < 1 s.
- Look RTG entspricht WordCraft; ECS-Classic mit 4 Farben gut lesbar (Halbton-Glättung).
- Offen: Flimmer-Beurteilung am echten Monitor (F1 schaltet Deflicker), Spitzen beim
  Neuumbruch auf dem 030 weiter senken (nur sichtbaren Teil verschieben, Zeilenpuffer).

M1 erledigt (siehe §11). Damals geplant: **M1** – echtes Dokumentmodell (UTF-8/Unicode statt Latin-1, Runs mit
Zeichenformat, Undo), Auswahl, Zwischenablage, TXT laden/speichern, Host-Build für Tests.

## 11. M1-Ergebnisse (07.12.2026)

Umgesetzt: `doc.c` (portabel: Absätze mit UTF-16 + Attribut je Zeichen, Undo/Redo als
Bereichstausch, Zusammenfassen beim Tippen, UTF-8/Latin-1-Import/-Export), `view.c` (Umbruch,
Ausrichtung inkl. Blocksatz, Auswahl, Unter-/Durchstreichung, Scrollen + Rollbalken, Treffertest,
Doppel-/Dreifachklick), `ui.c` (Ribbon „Start“ mit klickbaren Knöpfen und Zustand, gruppenweises
Neuzeichnen, Statusleiste, Amiga-Menüs, Befehle mit WordCraft-IDs), `sys.c` (ASL, EasyRequest,
clipboard.device FTXT). Oberfläche Deutsch/Englisch automatisch (locale) aus craft-i18n
(`tools/i18n.py`, Stand `i18n.rev`; eigene Ergänzungen `tools/i18n_extra.tsv`).
Tests: `make test` (Mac, ASan/UBSan) + `build/test_doc030` auf dem 030 (-O3): 33/33.

| Messung | 68030 ECS | PiStorm RTG |
|---|---|---|
| Tippen, Schnitt | 19 ms | 1,0 ms |
| Cursor auf/ab | 29 ms (Spitzen 150 ms bei Ribbon-/Scroll-Update) | 1,6 ms |
| Enter/Zusammenfügen | 56 ms | 4,7 ms |
| Alles markieren + Fett | 0,27 s | 0,05 s |
| Start bis Bild (Glyph-Cache) | 0,99 s | 0,13 s |

Offen für später: Spitzen auf dem 030 (Formatvorlagen-Galerie, Scrollen) weiter senken;
Galerie auf ECS zeigt bei deutschen Namen nur 1 Feld.

M2 erledigt (siehe §12).

## 12. M2-Ergebnisse (07.12.2026)

Umgesetzt:
- **Seiten:** DIN A4 mit 2,5-cm-Rändern, Lücke und (RTG) Schatten zwischen den Seiten,
  Zeilen wandern auf die nächste Seite, Abstand vor Absätzen entfällt am Seitenanfang.
  Seitenzahlen in der Fußzeile (Menü Einfügen, `insert.pageNumber`), Status „Seite x von y“ exakt.
- **Zeichenformat als Tabelle:** Attribut je Zeichen = Index in `Fmt` (Flags, Größe in pt,
  Farbe). Größe über Klappliste (`format.size`), A+/A− (`format.growFont/shrinkFont`, Word-Stufen),
  Schriftfarbe mit Word-Standardpalette (`format.color`, Palette `format.colorPicker`).
  ECS zeigt farbigen Text im Akzentblau (4 Farben).
- **Zeilenhöhe je Zeile** aus dem größten Zeichen; Fonts werden je Variante+Pixelgröße
  geladen und als Glyph-Cache gespeichert.
- **Tabulatoren** alle 1,25 cm (gemessen vom linken Rand wie in Word).
- **Listen:** Aufzählung (• o ▪) und Nummerierung (1. a. i.) mit 9 Ebenen,
  Tab/Shift+Tab, „- “/„* “/„1. “ als Autoformat (eigener Undo-Schritt), Enter im leeren Punkt
  bzw. Backspace am Anfang beendet die Liste. `para.bullets/numbering/indent/outdent`.
- **Neuzeichnen:** Verschieben per Blitter nur innerhalb des Textbereichs einer Seite;
  was über das Seitenende rutscht oder nachrückt, wird neu gezeichnet.

Tests: 49/49 (Mac + 030 -O3). `make check` prüft jetzt die Befehlsspalte (vorher konnte ein
Hexwort wie `fadd` falsch anschlagen).

| Messung (größeres Beispieldokument, ~35 Absätze) | 68030 ECS | PiStorm RTG |
|---|---|---|
| Tippen, Schnitt | 24 ms | 1,2 ms |
| Cursor auf/ab | 32 ms | 1,8 ms |
| Enter/Zusammenfügen (inkl. Scrollen im Bench) | 97 ms | 10 ms |
| Alles markieren + Fett | 0,9 s | 0,11 s |
| Start (Glyph-Cache vorhanden) | 1,1 s | 0,15 s |

Bekannt/offen: Erster Start mit neuen Größen rastert Glyphen (030: einige Sekunden).
Seitenumbruch von Hand (`insert.pageBreak`), Absatzeinzüge ohne Liste und Lineal-Marken
folgen später.

## 13. M3-Ergebnisse (07.12.2026)

Umgesetzt:
- **Absatzformat:** Einzüge links/rechts/erste Zeile, Abstand vor/nach, Zeilenabstand
  (1,0 bis 2,5), alles in Twips wie DOCX. Reiter Layout mit +/−-Feldern (`para.indents`,
  `para.spacing`), Zeilenabstand-Klappliste (`para.lineSpacing`).
- **Lineal** mit ziehbaren Marken (Erstzeile, hängend, Kasten, rechts), Raster 0,25 cm;
  Ansicht > Lineal blendet es aus.
- **Seite einrichten:** Ränder (Normal, Schmal, Mittel, Breit, Office 2003), Ausrichtung
  (Hoch/Quer), Größe (A4, Letter, A5, Legal). Querformat wird auf schmalen Schirmen eingepasst.
- **Einfügen:** Seitenumbruch, leere Seite, Seitenzahlen, Datum (deutsch tt.mm.jjjj).
- **Backstage (Datei):** blaue Leiste mit Start, Neu, Öffnen, Speichern, Speichern unter,
  Info (Drucken/Exportieren/Optionen gesperrt); Begrüßung nach Tageszeit; Vorlagen
  „Leeres Dokument“, „Beispieldokument“, „Brief“ (DIN-5008-artig bzw. englische Fassung);
  „Zuletzt verwendet“ (8 Einträge in `ENVARC:AmiWordCraft/recent`).
- **Navigationsbereich** (Ansicht, Ctrl+F, „Suchen“, Suchfeld oben rechts): Gliederung aus
  Überschrift 1/2 mit Markierung der aktuellen, Klick springt hin; Suche im Dokument ohne
  Groß/Klein, Ergebnisliste mit Kontext, Enter/Shift+Enter springt weiter/zurück.
- **Überschriften bleiben beim nächsten Absatz** (kein Waisen-Titel unten auf der Seite).
- **Statusleiste** wie upstream: „Wörter: 397; ausgewählt: 12“.
- ECS: Gruppe „Bearbeitung“ entfällt, wenn sie in 640 px nicht ganz passt.

Gefunden und behoben: `GetVisualInfo()` in der Varargs-Form hing auf dem 030 beim ersten
Aufruf 27,5 s (abhängig von der Kommandozeile); `GetVisualInfoA(scr, NULL)` ist sofort fertig.
libnix: Rückgabewert von `sprintf` unbrauchbar (hatte eine 150-MB-Datei erzeugt).

Tests: 58/58 (Mac + 030 -O3). Messwerte unverändert gegenüber M2 (030: Tippen 24 ms,
Enter 95 ms, Start 1,07 s; PiStorm: Tippen 1,3 ms, Start 0,16 s).

Offen: Vorlagen-Kacheln sind Strichskizzen, keine echte Vorschau; Drucken/Export folgen
mit M4 (DOCX).

## 14. M4-Ergebnisse (07.12.2026)

Umgesetzt:
- **DOCX lesen und schreiben** mit eigenen Modulen: `zip.c` (ZIP im Speicher, zlib 1.3.1 aus
  AmiPixelShop), `xml.c` (Pull-Parser, Entities, CDATA), `docx.c`.
  - Lesen: Hauptteil über `_rels/.rels`, Formatvorlagen über Name, `basedOn` und
    Gliederungsebene, Nummerierung je Ebene, Absatzformat (Ausrichtung, Einzüge, Abstände,
    Zeilenabstand, Seitenumbruch davor), Zeichenformat (fett, kursiv, unterstrichen,
    durchgestrichen, Größe, Farbe), Tabulatoren, Seiten- und Zeilenumbrüche,
    Seiteneinrichtung, Fußzeile mit PAGE-Feld. Tabellenzeilen werden zu Absätzen mit Tabulatoren.
  - Weggelassen werden Bilder, Formen, Textfelder, Formeln, Kommentare, Fußnoten,
    Kopfzeilen und gelöschter Text. Die App merkt das und fragt vor dem Überschreiben der Datei nach.
  - Schreiben: minimales Paket (document, styles, numbering, settings, footer) mit
    Vorlagen wie Upstream (Aptos, Überschriftenblau 0F4761); jede Nummernliste beginnt neu
    wie in der Ansicht.
- **Speichern:** Endet der Name auf `.docx`, wird DOCX geschrieben; neue Dokumente schlagen
  „Dokument1.docx“ vor. Öffnen erkennt DOCX am Inhalt.
- **Backstage > Exportieren:** Word-Dokument, Nur Text, Markdown, RTF (`export.c`).

Prüfung: Upstream `wordcraft-cli validate` → PASS für unsere Dateien (Mac und 030), `inspect`
zeigt alle Formate, Listen, Seitenumbruch und das Seitenzahlfeld; RTF und Markdown werden von
Upstream korrekt gelesen. Die 27 Dateien aus dem Upstream-Prüfkorpus werden ohne Absturz gelesen
(ASan/UBSan).
Tests: doc 58/58, docx/export 10/10 (Mac und 030 -O3).

| Messung (Beispieldokument, 29 Absätze) | 68030 ECS |
|---|---|
| DOCX schreiben | 0,4 s |
| DOCX lesen | 0,19 s |

Offen: Drucken (printer.device) folgt mit M5. Tabellen und Bilder bleiben unbearbeitbar,
bis das Dokumentmodell sie kennt.

## 15. M5-Zwischenstand (07.12.2026)

Umgesetzt:
- **Suchen und Ersetzen** (Ctrl+H, Menüband „Ersetzen“, Menü Bearbeiten) im Navigationsbereich:
  Ersetzen / Alle ersetzen, Groß-/Kleinschreibung, nur ganze Wörter. „Alle ersetzen“ ist ein
  Rückgängig-Schritt und behält das Zeichenformat.
- **Drucken** (Backstage > Drucken, Kopien, Fortschritt, Esc bricht ab) über printer.device:
  Seiten werden mit 150 dpi in ARGB-Streifen gezeichnet (eigene Schriften im Druckmodus),
  auf 16 Graustufen + 6x6x6-Farbwürfel reduziert und je Seite per `PRD_DUMPRPORTTAGS` mit
  `DRPA_SourceHook` in echter Größe ausgegeben. printer.device < V44: 8-Ebenen-Streifen.
  Druckereinheit 0 oder `ENV:AmiWordCraft/printunit`.

Prüfung: PostScript-Treiber nach printtofile.device auf einer eigenen Einheit, PostScript-Bilder
mit eigenem Dekoder ausgewertet; PiStorm (RTG) und 68030 (ECS) liefern byte-identische Ausgabe.
Hinweis: Der PostScript-Treiber braucht `ENV:Sys/printerps.prefs`, sonst druckt er schwarze Seiten.

Offen für die Beta: Updater, Release auf GitHub und Aminet (braucht ein Repository).

## 16. Rechtschreibung (08.12.2026)

- Eigene Hunspell-Teilmenge (`src/spell.c`, portabel, Host-Tests): Affixe, Komposita, KEEPCASE,
  CHECKSHARPS, REP/MAP/TRY. Englisch (SCOWL) liegt bei; Deutsch (igerman98, GPL) lädt die App
  nur auf Wunsch von der im craft-i18n-Manifest festgelegten Adresse und prüft SHA-256.
- Laden im Hintergrundprozess (Speicher per AllocVec). 68030: Deutsch etwa 20–35 s im
  Hintergrund, Tippen bleibt flüssig (17 ms je Taste); Englisch wenige Sekunden.
- Vorschläge: Korrekturart zuerst, dann Ähnlichkeit, einfache Wörter vor Zufallskomposita;
  auf dem 68030 begrenzt ein Arbeitsbudget die Suche auf etwa 2 s.
- Netz: Empfangs-Zeitlimit von 1 s am Socket, damit hängende TLS-Verbindungen abbrechen
  (betrifft auch das Update).

## 9. Offene Fragen an dich

~~1./2.~~ geklärt 07.12.2026 (030 echt vorhanden; ECS = eigener Interlace-Screen, 4 Farben).
~~3./4.~~ geklärt 07.12.2026: Name „AmiWordCraft“; Oberfläche Englisch + Deutsch.
