# Deck enclosure (optional)

The deck works fine as a bare board. This case is for a tidy desk version.

Clear shell for the Waveshare ESP32-S3-Touch-LCD-4, in a 90s see-through style: a frame around
the glass, a smaller body that follows the board, and a raised block on the back with the
8 x 50 x 60 mm battery inside it. **88.6 x 88.6 mm, 18 mm deep, 26.8 mm at the battery block.**
The rim stands 1 mm proud of the glass.

![preview](preview.png)

## Files

- `deck_enclosure.FCStd`: the FreeCAD model. All dimensions live in the **Params** spreadsheet.
- `deck_enclosure.py`: builds the model. To change something, edit Params in FreeCAD, then run
  this file as a macro (Macro > Macros...); it rebuilds from the spreadsheet and rewrites the
  STLs and STEP. Headless:
  `/Applications/FreeCAD.app/Contents/Resources/bin/freecadcmd enclosure/deck_enclosure.py`
- `render_preview.py`: redraws `preview.png` (same freecadcmd command).
- `stl/`, `deck_enclosure.step`: exports. The Reference group (board, battery) is rough
  stand-ins for clash checks, not for printing.

## Another battery?

The pocket is sized for an 8 x 50 x 60 mm LiPo with a PH2.0 plug. For another one, open
`deck_enclosure.FCStd` in FreeCAD, change these rows in **Params**, then run `deck_enclosure.py`
as a macro to rebuild the shell and its exports:

| param | what |
|---|---|
| `bat_w`, `bat_h`, `bat_t` | battery width, height, thickness |
| `bat_y` | where its centre sits, up the back |
| `bat_clear` | room around the battery, per side (0.3) |
| `bat_top_clear` | room above it, under the pocket ceiling. 0.2 printed tight (the battery went in after some sanding); 0.8 is the fix, not printed yet |
| `bay_x0`, `bay_x1`, `bay_h` | the gap above it where the leads bend down to the plug |

The script prints clash checks: battery and board should both read 0.000 mm3. Without a battery,
just print the STEP or STLs as they are and leave the pocket empty.

## Print (clear PETG)

| file | qty | orientation |
|---|---|---|
| `stl/shell.stl` | 1 | front (rim) down, already placed. Supports inside the cavity only, touching the bed: they hold up the back plate and the screw bosses and come out through the open front. Brim helps, the rim is thin. |
| `stl/cap_pwr.stl` | 1 | face down. PWRKEY (the top side button); BOOT and RESET are closed off |

The author's translucent PETG settings, from an ElegooSlicer 1.5.3.5 print on the Centauri
Carbon 2 (0.4 hardened nozzle, textured PEI). Profiles: print "PETG Clear Housing", filament
"Elegoo Rapid PETG @ECC2 - Claude Clear Test V1".

| | |
|---|---|
| layer | 0.2 mm (first 0.2) |
| temperatures | nozzle 258 °C, bed 70 °C |
| cooling | fan 0-25 %, off for the first 3 layers, overhangs 50 % |
| flow | filament 1.02 x print 0.97, top surface 1.09 |
| walls | 4 loops, outer and inner 0.5 mm wide, inner then outer, precise outer wall |
| shells | 5 top (monotonic line), 4 bottom |
| infill | 15 % rectilinear (this shell is thin enough to be all walls and shells anyway) |
| speeds | outer wall 35, inner 60, top 60, solid/sparse 80, first layer 30 mm/s |
| accelerations | default 3000, outer wall 1500, top 1000, first layer 500 mm/s² |
| retraction | 0.8 mm @ 30 mm/s, z-hop 0.4 |
| other | pressure advance 0.052, elephant foot 0.1, seam aligned, auto brim 5 mm |

That profile has supports **off**. For the shell turn on tree supports, **on build plate only**.

## Hardware

- **4 x M2.5 x 6 mm screws.** The shell's bosses land on the board's 4 mm standoffs, so a
  6 mm screw goes 2.25 mm into each standoff. Don't use 8 mm: that's 4.25 mm in, more than the
  standoff is deep.
- Kapton tape for the battery.

## Assembly

1. Drop the cap into the side hole from inside.
2. From the open front, press the battery into its pocket, leads up into the bay at the top
   right (seen from the back). Tape it in with kapton strips across its face onto the shell.
   The battery sits 0.5 mm above the board's terminal block, so keep the tape flat.
3. **Check the battery plug polarity against the board's PH2.0 header before plugging in.**
   LiPo leads are sold wired both ways, and reversed polarity kills the board.
4. Plug the battery in, slide the screen in from the front, USB-C to its slot, and screw it
   down from the back.

| Battery in its pocket | Closed, seen from the back |
|---|---|
| ![The battery taped into the shell](../docs/photos/battery-in-case-hands.jpg) | ![The closed case from the back](../docs/photos/back.jpg) |

PWRKEY on V4 (Waveshare wiki): on battery, press to power on, double-press to power off.

## Accuracy

Positions marked "measured" in Params were scaled off Waveshare's drawing
(`Esp32-s3-touch-lcd-4_3d.pdf`) and are good to about +-0.3 mm. The screw holes are 3.2 mm to
absorb that. The cap floats 0.4 mm in its pocket, so a slightly long nub just gets pushed out
when the screen slides in.
