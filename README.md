# Checklists for Palm OS

Reusable checklists for Palm OS. Make a **template** (for example a trip packing list), then start a **list** from it and check items off as you pack. Templates and lists in progress can be beamed over IR to other Palm devices.

Runs on Palm OS 3.0 and newer, including the monochrome Handspring Visor and color Palm devices (tested on a Visor Deluxe and a Palm TX).

## Using it

- **Templates tab:** tap *New...* to make a template, then add items. Tap a template to edit it.
- **Lists tab:** tap *New...* to start a list. Pick a template and tap *Start*, or tap *Blank* for an empty list you add items to yourself. (With no templates yet, *New...* goes straight to a blank list.)
- **Checking items off:** works like the built-in To Do list. Tap an item's **checkbox** to check it off. Tap its **name** to select it, then tap *Note* (or Menu > Item Note...) to attach a note. Items with a note show a small page icon on the right; tap the icon to open the note. *Add* and *Edit* change the list without touching the template.
- **Typing items:** the first letter of a new item, name or note is capitalized automatically (Graffiti shift is turned on for you, the same way Memo Pad does at the start of a sentence).
- **Menu > Copy...:** duplicates the open template or list under a new name (a copied list starts unchecked).
- **Menu > Beam:** sends the open template or list to another Palm.
- Limits: 100 items per list, 39 characters per item or name, 127 characters per note, 200 lists and templates in total.

A sample "Trip packing (sample)" template is created the first time the app runs. Your lists and templates are backed up to the desktop at each HotSync (from version 1.1; run the app once after updating to turn this on for an existing database).

## Installing

Install `Checklists.prc` with HotSync (or your usual Palm install tool) and run the app once. To receive beams, run the app once on each device first; that creates its database and registers the `.jcl` file type.

## Building

### Linux (prc-tools and PilRC)

You need:

- **prc-tools** (`m68k-palmos-gcc`, `build-prc`). prc-tools-remix has packages for current Debian/Ubuntu.
- **PilRC** (3.2 or later).
- A **Palm OS SDK** that prc-tools can find, for example the 3.5 SDK unpacked as `/opt/palmdev/sdk-3.5` and registered with `palmdev-prep`.

Then:

```
make            # builds Checklists.prc
make SDK=5r3    # if the only SDK you have is 5r3
make clean
```

The `Makefile` compiles `Src/checklist.c`, runs PilRC on `Rsc/checklist.rcp` (inside `Rsc` so it finds the bitmaps), and combines them with `build-prc` using `Checklists.def`, which sets the name "Checklists" and creator ID `JsCL`. The result runs on Palm OS 3.0 and newer whichever SDK headers you build with.

### Windows (CodeWarrior)

`Checklists.mcp` still works with CodeWarrior for Palm OS 5.2 if you prefer it. The application's **creator ID must be `JsCL`** (exactly, case-sensitive) in every build target's Palm OS Target settings. Beaming looks the app up by creator ID, so a different value makes beaming fail with "can't find application" errors even though the app itself runs fine. (The Linux build gets it from `Checklists.def`.)

| Folder | Contents |
| --- | --- |
| `Src/` | `checklist.c` (the whole app, C89) and `checklist_res.h` (resource IDs) |
| `Rsc/` | `checklist.rcp` (PilRC forms, menus, alerts) and the icon and logo bitmaps |
| `Tools/` | `make_assets.py` and the SVG sources that regenerate the bitmaps |
| `Makefile`, `Checklists.def` | Linux build with prc-tools and PilRC |
| `Checklists.mcp` | CodeWarrior project (optional) |

To regenerate the bitmaps after changing the icon or logo art, install Pillow and run `python Tools\make_assets.py`. It needs `rsvg-convert` only if you change `jakesoft-logo.svg`; otherwise it reuses `Tools\logo_big.png`.

## Data format

One database (type `Data`, creator `JsCL`, name `JakesoftChecklists`) with one record per template or list. This is also exactly what is beamed:

```
UInt8  kind        0 = list in progress, 1 = template
UInt8  count       number of items
char   name[]      NUL-terminated
count x { UInt8 done; char text[]; }    text NUL-terminated
optional, only if some item has a note:
  UInt8  'N'
  count x { char note[]; }              "" for items without a note
```

Lists without notes are byte-for-byte the 1.0 format, so they still beam to and from devices running Checklists 1.0. Version 1.0 rejects a beamed list that has notes (it reports a beam error and stores nothing), so update every device to 1.1.

## Made with generative AI

This project was made with the help of generative AI. The code, resources and bitmap-generation scripts were written with Claude (Anthropic) working from my direction, and I build and test the result on real Palm hardware. The Jakesoft logo is my own artwork. Treat the code accordingly: it works on my devices, but review it before relying on it.

## License

MIT. See [LICENSE](LICENSE).
