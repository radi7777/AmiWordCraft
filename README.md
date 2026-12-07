# AmiWordCraft

A word processor for AmigaOS 3.2, written in C, in the spirit of
[WordCraft](https://github.com/storytold/wordcraft): ribbon, styles, rulers and
real pages. It follows WordCraft feature by feature and reuses its ribbon layout,
command ids and translations.

**Status:** beta in progress. No release yet.

## Targets

| | Base | Top |
|---|---|---|
| CPU | 68030, no FPU needed | 68040/68060 or PiStorm (Emu68) |
| Display | ECS, own screen 640×512 interlace, 4 colours | RTG (Picasso96 / CyberGraphX), 24/32 bit, up to 1920×1080 |
| OS | AmigaOS 3.2 | AmigaOS 3.2 |

## What works

- Typing, selection, clipboard, undo/redo
- Character formats (bold, italic, underline, strikethrough, size, colour), styles, alignment, indents, spacing, line spacing
- Bullets and numbering up to nine levels, tabs, page breaks, pages with margins and page numbers (A4 by default; other sizes and landscape come from opened documents)
- Navigation pane with outline, find and replace (Ctrl+F, Ctrl+H)
- Word documents (.docx) open and save; export to plain text, Markdown and RTF
- Printing through printer.device (any printer driver)
- English and German user interface

## Building

Needs the [bebbo m68k-amigaos-gcc](https://github.com/bebbo/amiga-gcc) toolchain.

    make          # build/AmiWordCraft (68040+FPU) and build/AmiWordCraft030 (68020/030)
    make test     # host tests for the document model and DOCX
    make check    # the 030 build must not contain FPU instructions

`make` also puts the fonts into `build/fonts`. Copy the program together with that `fonts` drawer.
Start with `DE` or `EN` to choose the language; without it the system locale is used.

## Licence

MIT, see [LICENSE](LICENSE). Third-party components and upstream data are listed in [NOTICE](NOTICE).
AmiWordCraft is not affiliated with the WordCraft / ArtCraft team.

---

**Deutsch:** Textverarbeitung für AmigaOS 3.2 nach dem Vorbild von WordCraft, läuft auf
einem 68030 mit ECS ebenso wie auf PiStorm mit RTG. Bedienoberfläche auf Deutsch und Englisch.
Der Entwicklungsplan steht in [PLAN.md](PLAN.md).
