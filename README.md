# AmiWordCraft

A word processor for AmigaOS 3.2, written in C, in the spirit of
[WordCraft](https://github.com/storytold/wordcraft): ribbon, styles, rulers and
real pages. It follows WordCraft feature by feature and reuses its ribbon layout,
command ids and translations.

**Status:** beta. Download the latest archive from
[Releases](https://github.com/radi7777/AmiWordCraft/releases) (also on Aminet: text/edit).
Unpack it and drag the AmiWordCraft drawer where you like.

## Targets

| | Base | Top |
|---|---|---|
| CPU | 68030, no FPU needed | 68040/68060 or PiStorm (Emu68) |
| Display | ECS/AGA, own screen with 4 colours (optionally 8 or 16, AGA up to 256) in any chipset mode from 640×400 (PAL/NTSC interlace, DblPAL, Multiscan, HighGFX …) | RTG (Picasso96 / CyberGraphX), 15/16/24/32 bit, 800×600 up to 2560×1600 |
| OS | AmigaOS 3.2 | AmigaOS 3.2 |

## What works

- Typing, selection, clipboard, undo/redo
- Character formats (font, bold, italic, underline, strikethrough, sub-/superscript, size, colour, highlight), clear formatting, change case, styles (Normal, No Spacing, Heading 1–6, Title, Subtitle, Quote, List Paragraph and your own; create, modify, update to match selection), alignment, indents, spacing, line spacing (multiple, exact, at least), formatting marks
- Fonts: Source Sans 3, Source Serif 4 and JetBrains Mono are included; TrueType/OpenType fonts in `FONTS:` or in the program's `fonts` drawer are listed too
- Bullets and numbering up to nine levels with number formats, outline numbers and restart/continue, tab stops with leaders (ruler and dialog), line breaks, page breaks, pages with margins and page numbers (A4 by default; other sizes and landscape come from opened documents)
- Spelling: errors are underlined while you type, F7 (Review > Spelling & Grammar) steps through them with suggestions, ignore and add to dictionary; choose the language in the Review tab or by clicking it in the status bar. English (SCOWL) and German (LibreOffice/igerman98, GNU GPL v2/v3, see `assets/dict/de/SOURCE.txt`) are included; if the German one is missing, it is downloaded on request and checked against its SHA-256
- PDF export (File > Export): real text with embedded font subsets, pictures, tables; searchable and copyable
- Pictures (PNG, JPEG, GIF, BMP, IFF ILBM) in line with text: Insert > Pictures, read and written in DOCX, exported to RTF; dithered on ECS
- Tables: insert from a grid, Tab to the next cell, insert/delete rows and columns, merge and split cells, borders, vertical alignment, row height, repeated header rows; read and written in DOCX, exported to Markdown, RTF and text
- Ribbon with the original WordCraft icons (20×20 anti-aliased on RTG, 16×16 in 4 colours on ECS; a tab that would not fit shows text only)
- Zoom (30–400 %, page width, one page) from the View tab, the status bar or Ctrl+mouse wheel
- Navigation pane with outline, find and replace (Ctrl+F, Ctrl+H)
- Word documents (.docx) open and save; export to plain text, Markdown and RTF
- Printing through printer.device (any printer driver)
- English and German user interface

## Building

Needs the [bebbo m68k-amigaos-gcc](https://github.com/bebbo/amiga-gcc) toolchain.

    make          # build/AmiWordCraft (68040+FPU) and build/AmiWordCraft030 (68020/030)
    make test     # host tests for the document model, DOCX and spelling
    make check    # the 030 build must not contain FPU instructions

`make` also puts the fonts into `build/fonts`. Copy the program together with that `fonts` drawer
and the `dict` drawer from `assets/dict` (English and German spelling dictionaries).
The user guide is in AmigaGuide format, English and German (`docs/`, Help > User Guide in the program).
Start with `DE` or `EN` to choose the language; without it the system locale is used.
On the first start AmiWordCraft asks for the screen mode (only modes it can use are listed);
change it later under View > Screen Mode, or start with `SCREENMODE` to be asked again.
With a graphics card AmiWordCraft can also run in a window on the Workbench (View > Workbench Window,
or start with `WINDOW`).
On a chipset screen View > Number of Colors chooses between 4 colours (fastest, default) and up to 16 (ECS)
or 256 (AGA); more colours are slower. `COLORS=16` does the same from the Shell.
`ECS` or `RTG` forces the automatic choice of that kind of screen.
Started from the icon, the same words work as tool types (the icons come without any); like the
Shell arguments they override the choice saved under View.

## Licence

MIT, see [LICENSE](LICENSE). The German spelling dictionary in `assets/dict/de` is a separate work under the GNU GPL v2 or v3 (see `assets/dict/de/SOURCE.txt`). Third-party components and upstream data are listed in [NOTICE](NOTICE).
AmiWordCraft is not affiliated with the WordCraft / ArtCraft team.

---

**Deutsch:** Textverarbeitung für AmigaOS 3.2 nach dem Vorbild von WordCraft, läuft auf
einem 68030 mit ECS ebenso wie auf PiStorm mit RTG. Bedienoberfläche auf Deutsch und Englisch.
Der Entwicklungsplan steht in [PLAN.md](PLAN.md).
