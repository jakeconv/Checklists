# Jakesoft Checklists (Palm OS)

Reusable checklists for Palm OS. Make a **template** (e.g. a trip packing list), then start a **list** from it and check items off as you pack. Templates and in-progress lists can be **beamed** (IR) between Palm devices.

Main use case: packing lists before a trip, replacing a sheet of notebook paper the owner has reused a dozen times.

## Targets

- Must run on a **Handspring Visor, Palm OS 3.0** (monochrome, 160x160).
- Mostly used on **Palm OS 5.0** devices (color, still 160x160 low-res apps are fine).
- Palm OS 3.0 is the floor: no 3.5-only APIs, no color-only UI. SDK 3.5 headers are needed for the Exchange Manager, but the code checks the ROM version before using it.

## Build environment

- **Primary build: Linux with prc-tools + PilRC** via the root `Makefile` (`make`, or `make SDK=5r3`) and `Checklists.def` (name, creator `JsCL`, backup bit). Added in 1.1 so the app no longer depends on CodeWarrior; not yet confirmed by the owner on a real prc-tools install.
- The older setup, **CodeWarrior for Palm OS 5.2.1283 on Windows 11** (`Checklists.mcp`), is kept and should keep working as long as the app stays a single `checklist.c` + `checklist.rcp`. Resources are compiled with **PilRC** either way.
- Building on macOS (ARM Mac, `savaughn/palmdev-macos` under `/usr/local`) was tried for an earlier project and didn't work out, so don't plan around it. An earlier project used a Windows 2000 VM; that is no longer the setup.
- The code as it stands builds and **runs on both a Palm TX (Palm OS 5.4) and a Handspring Visor Deluxe (Palm OS 3.0)**, so the project files, PilRC resources and SDK calls are known to work with this toolchain. Claude's sandbox has no Palm toolchain, so changes can only be syntax-checked there (`gcc -fsyntax-only` against a stub `PalmOS.h`); real builds and testing are done by the owner.
- Creator ID **`JsCL`**, database type `Data`, database name `JakesoftChecklists`, app name "Checklists". (The earlier daily-checklist app used `JsDL`.)

## Files

Folder layout: `Src\`, `Rsc\`, `Tools\`, plus `Checklists.mcp` (CodeWarrior project) and its `Checklists_Data\`, `Debug\` output at the root.

| File | Purpose |
| --- | --- |
| `Src\checklist.c` | Whole app: forms, event handlers, database, beaming. C89. |
| `Src\checklist_res.h` | Resource IDs shared by the .c and .rcp. |
| `Rsc\checklist.rcp` | PilRC resources: forms, menus, alerts, icon and logo bitmaps. |
| `Rsc\icon_*bpp.bmp`, `Rsc\small_*bpp.bmp` | Launcher icon 32x22 and small icon 15x9, at 1/2/4/8 bpp. |
| `Rsc\logo_*bpp.bmp` | Jakesoft logo, 120x45, at 1/2/4/8 bpp. |
| `Tools\make_assets.py` | Regenerates every bitmap (needs Python, Pillow, `rsvg-convert`). |
| `Tools\jakesoft-logo.svg` | The owner's Jakesoft logo, source for the About-box bitmaps. |
| `Tools\icon.svg` | 128x128 icon in the Rabbit r1 style (not used by the Palm build). |
| `Tools\preview_*.png`, `Tools\logo_big.png` | Enlarged previews and the intermediate 960x360 logo render. |
| `Makefile`, `Checklists.def` | Linux build (prc-tools `m68k-palmos-gcc`, `pilrc -ro`, `build-prc`). Output in `build/` and `Checklists.prc`. |
| `README.md` | User-facing setup, usage and build notes (replaced the stale CodeWarrior wizard `readme.txt`). |
| `LICENSE` | MIT, copyright Jakesoft. |

Keep the `.bmp` files next to `checklist.rcp` (in `Rsc`) when building. `Rsc\logo_big.png` is a stray copy of the one in `Tools`; the build doesn't use it.

## How the app is structured

Forms (all 160x160 or modal dialogs): `frmMain` (Lists / Templates tabs), `frmChecklist` (Done / Add / Edit / Note, progress drawn at the right), `frmEdit` (Add / Edit / Del / Up / Dn), `frmText` (text entry, with a "More" button for adding several items in a row), `frmNote` (multi-line note for one item, OK / Cancel / Clear), `frmPick` (new list: Start from template / Blank / Cancel), `frmAbout`.

`frmChecklist` taps work like Palm To Do (since 1.1): the checkbox column (`CHECK_ZONE`, x < 14) toggles, the note glyph on the right (`NOTE_ZONE`, only on rows with a note) opens the note, and anywhere else selects the row for the Note button. The x of the tap comes from the `penDownEvent`, saved in `g_tapX` before the list handles it.

Text entry: `fldText` and `fldNote` have `AUTOSHIFT`, and `ShiftFirstLetter()` (`GrfSetState(false, false, true)`) turns on Graffiti shift when a dialog opens with an empty field, so the first letter is capitalized. Both dialogs have a Graffiti state indicator.

New lists: `StartList()` shows `frmPick`; *Blank* starts an empty list. With no templates it goes straight to a blank list (the old "No templates yet" alert is gone).

Lists are custom-drawn (`LstSetDrawFunction`) with separate scroll bars, so there are no per-row string arrays. The ID-to-form mapping lives in `checklist_res.h`.

Menu > **Copy...** (on the open template or list, in `frmEdit` and `frmChecklist`) duplicates the record under a new name (default "Copy of ...") via `CopyCurrent()` and opens the copy; a copied list has all items unchecked. Starting a new list is separate (`StartList()`, the New button on the Lists tab).

Limits: 100 items per list, 39 characters per item or name, 127 per note, 200 records. `ListData` holds every note in fixed arrays (about 17 KB of dynamic heap); `SaveList()` allocates only the record's real size.

### Data format

One database, one record per template or list. Record layout (also exactly what is beamed):

```
UInt8  kind        0 = list in progress, 1 = template
UInt8  count       number of items
char   name[]      NUL-terminated
count x { UInt8 done; char text[]; }    text NUL-terminated
optional notes block (1.1), written only if some item has a note:
  UInt8  'N'
  count x { char note[]; }              "" = no note
```

Records without notes are byte-identical to 1.0, so they beam both ways with 1.0; 1.0 cleanly rejects records that have notes. Notes follow items through Del / Up / Dn and Copy; starting a list from a template, or adding an item, clears them.

`ValidRecord()` checks every record before it is parsed, whether it came from the database or from a beam. Anything that changes the format needs to keep that in mind, and beamed records from older versions should keep working or be rejected cleanly.

A sample "Trip packing (sample)" template is created the first time the database is created.

`SetBackupBit()` sets `dmHdrAttrBackup` on the database at every launch (since 1.1; 1.0 never set it, so lists weren't backed up by HotSync).

### Beaming

- Menu > Beam sends the open list or template with `ExgPut`/`ExgSend` (extension `.jcl`, target creator `JsCL`).
- Receiving is handled in `PilotMain` on `sysAppLaunchCmdExgReceiveData`. It must work when the app is **not** running (no globals), so `ReceiveBeam()` uses none and opens the database itself. If the database doesn't exist yet (app never run) the beam is refused, which is why the README says to run the app once on each device.
- Registration happens in `RegisterBeaming()` at launch, sync-notify and reset.
- Least tested part of the app: confirm on real hardware or an emulator with IR/beam support.

## Assets and style

- **App icon:** a big white checkbox with a bold orange tick on a Rabbit-orange (`#FE5000`) rounded tile, matching the owner's Rabbit r1 creation icons (128x128 SVGs in orange rounded squares). The first design (checklist rows) was replaced because it looked too much like an icon from an earlier project. On 1-bit screens the tile is solid black with a white box.
- **Jakesoft logo:** the owner's own `jakesoft-logo.svg` (white hand-drawn lettering with a blue outline on dark navy `#12234d`), rendered to 120x45 bitmaps for the About dialog. The owner said these bitmaps "worked out perfectly" and wants them **reused in future Palm projects**, so keep the generation approach in `make_assets.py`.
- 2-bit images are written as 4-bit BMPs using gray levels 0, 5, 10, 15 (BMP has no 2-bit format). Palette index 0 is white.
- Regenerate with `python Tools\make_assets.py` after changing icon art or the logo. It reads from `Tools` and writes the `.bmp` files into `Rsc` regardless of the current directory.

## Status and things still worth checking

- Confirmed by the owner: the app runs on a Palm TX (OS 5.4) and a Visor Deluxe (OS 3.0).
- New in 1.1 and not yet tested on hardware: the prc-tools build, item notes (including the To Do-style tap zones on the Visor), auto-capitalization on OS 3.0 and OS 5 (Graffiti 2), blank lists, the HotSync backup bit, and the tighter four-button bar on `frmChecklist`.
- Not yet reported as tested: beam send/receive between devices (especially the "app not running" receive path), and the About-box layout with the Jakesoft logo and the new checkbox icons on the monochrome Visor.
- If PilRC ever rejects the icon or logo lines, the README lists fallbacks (single `ICON` / `BITMAP` lines, dropping the 8-bit files).
- When changing code, keep it Palm OS 3.0 safe: check the ROM version before using anything newer, and avoid color-only UI.

## Working with the owner

- Palm OS app ideas come in a sequence of small apps for the Visor and newer Palms; they like finished, buildable project folders they can drop into CodeWarrior on Windows 11 and test on their own devices.
- Branding for their creations is "Jakesoft".
