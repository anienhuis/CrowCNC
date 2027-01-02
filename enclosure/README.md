# CrowPanel enclosure, tilt stand and serial adapter

This build fits the **Elecrow CrowPanel Advance 7-inch V1.5** with a NULLLAB Mini-Joystick (stick on the left), a GX12-3 serial cable and a Genmitsu 4040-PRO. Check your hardware before printing. The Basic display has different geometry.

| Front | Rear |
|---|---|
| ![CrowPanel status screen, joystick and buttons](guide/Front.png) | ![Rear rails, stand and separate adapter](guide/Rear.png) |

The renderings show the installed controls and a CrowCNC status screenshot. The CAD downloads contain only the printed parts. The adapter mounts separately near the CNC. The revision numbers below identify the last change to each part. **Use these revisions together.**

[Printable files](stl/) · [FreeCAD assembly](cad/CrowPanel_Master.FCStd) · [STEP assembly](cad/CrowPanel.step) · [Wiring PDF](guide/GX12_J11_Direct.pdf) · [Dust plug map PDF](guide/R9_Plug_Map.pdf)

## Choose a print plate

Download the repository ZIP and extract it before slicing. Import the STLs at 100% in millimeters with the supplied orientations. The assembly files contain overlapping fit features and moving parts. Use the separate STLs for printing.

| STL | Copies | Purpose |
|---|---:|---|
| [R15 front](stl/R15_Front.stl) | 1 | Display bezel and joystick face, front down |
| [R10 back](stl/R10_Back.stl) | 1 | Rear shell with service openings |
| [Left rail](stl/R5_Add_LeftCaseRail.stl) | 1 | Indexed hinge, opposite the cable |
| [Serial rail](stl/R8_SerialRail.stl) | 1 | J11 side, with hood mounts |
| [R16 stand](stl/R16_Stand.stl) | 1 | One piece, 170 × 160 × 134 mm, base down |
| [R16 bolt](stl/R16_Bolt.stl) and [nut](stl/R16_Nut.stl) | 2 each | Interchangeable knurled pivots |
| [R17 GX12 hood](stl/R17_GX12_Hood.stl) | 1 | Cable exit on the CrowPanel |
| [R18 base](stl/R18_Base.stl) and [lid](stl/R18_Lid.stl) | 1 each | Bench adapter, 72 × 60 × 42 mm assembled |
| [R19 plugs](stl/R19_DustPlugs.stl) | 1 plate | Nine optional covers for unused ports |

Two optional layouts save setup time. [Four fasteners](stl/R16_2Bolts_2Nuts.stl) replaces the individual bolt and nut prints. [Adapter and hood](stl/R18_Box_R17_J11_GX12.stl) replaces the three separate R17/R18 prints. Each layout imports as one mesh with separate pieces. Do not print duplicates.

### Slicer setup

The reference printer is an ELEGOO Neptune 3 Pro with PLA and a 0.4 mm nozzle. Start with 0.2 mm layers, four walls and 15% grid infill. The stand was sliced with an 8 mm brim. Use a brim for the large shells if prone to lifting. No skirt, no brim on the small parts. Start without supports and preview the pivot bores, connector roofs, foot recesses and bridges. Check your own bed limits, extrusion settings, filament temperatures and first layer. Generate printer-specific G-code locally.

Start with a bolt and nut. Try the threads by hand and check the shaft in both rails before committing to the stand. Keep the R16 pivots together. Earlier bolts had different shoulder lengths.

![Stand and knurled hardware](guide/R16_Preview.png)

## Hardware and fasteners

- CrowPanel Advance 7-inch V1.5, microSD, independent USB-C supply, NULLLAB Mini-Joystick and matching I²C lead.
- Two GX12-3 male panel connectors with nuts and a mating female-to-female cable. Use three individual Dupont leads for J11. The CNC adapter takes an XH-4R socket, XH-4P plug and matching contacts.
- Optional four 12 mm adhesive feet about 2 mm thick. The stand recesses are 13 mm across and 0.8 mm deep. Choose bench fasteners for the mounting surface. Adapter slots are 5.4 × 11.4 mm on 54 mm centers.

Use low-profile M3 screws suitable for plastic. Lengths are **under-head starting points**. Check actual stack height and blind-hole depth before tightening. Test the thread in a spare pilot first.

| Where | Quantity | Length |
|---|---:|---:|
| Joystick board | 2 | 6 mm |
| Display corners through rails | 4 | 25 mm |
| Lower shell corners | 2 | 18 mm |
| GX12 hood to serial rail | 2 | 14 mm |
| Adapter lid | 4 | 16 mm |

## Assemble the panel and stand

1. Disconnect power and USB at both devices. Remove brim and loose strings. Check the rear counterbores for thin sacrificial webs and clear them before inserting electronics. Check the flat base for rocking.
2. Fit the display from behind. Never use screws to pull glass into a tight opening. Mount the joystick, confirm full travel and check that all four buttons return freely. Install the SD card. Route the I²C wire clear of the seam and screw posts.
3. Dry-fit the back and both rails. Looking at the **rear** with the joystick end down, the indexed rail is on the left and the cable rail on the right. Start all screws by hand. Stop if the housing bows, the screen binds or a screw bottoms out.
4. Fit the optional J9 cover before installing the hood. Insert the GX12 from outside with its threaded tail inside. Check the flange sits flat, the nut engages and the cable collar can lock. Secure the lead with slack so pulling on the cable cannot load J11. Connect the three individual leads to the verified signals below and fit the hood.
5. Support the panel while engaging the indexed teeth at 25°. Insert each bolt from the center outward. Tighten the outside nuts lightly, indexed side first. Loosen both and separate the teeth before adjusting. If they catch, remove the bolts and reseat the panel. Avoid forcing the panel forward past vertical.
6. Check cable slack and clearance at the chosen angle. Test stability with the machine disconnected. Secure the stand to the bench if touching the controls can tip it.

## Wire the adapter

[GX12 measuring guide](guide/GX12_measurements.pdf) · [XH-4R measuring guide](guide/XH-4R_measurements.pdf)

Our GX12 barrel measured 11.65 mm across the threads with 10 mm usable length, a 12.6 mm flange, 14.7 mm nut across flats and 15.65 mm coupling. The 12.2 mm opening leaves just 0.20 mm of centered flange overlap per side. Check that it cannot pull through or turn. If necessary, use a close-fitting washer and recheck coupling clearance.

The measured XH-4R wide end was 12.55 × 6.32 mm, the narrow end 10.78 × 5.79 mm and the shoulder 6.3 mm behind the face. Seat it wide end outward in the split opening. The lid ribs grip the narrow housing. Dry-fit the lid without screws and check the wires have room. The 16 mm screws engage approximately 6 mm into 10 mm deep pilots. Do not force the lid closed.

![GX12 rear views and XH harness](guide/GX12_J11_Direct.png)

**Do not connect the two red wires.** In this build the red Genmitsu lead is 5 V. Insulate it separately. The red GX12 lead carries data. The CrowPanel is separately powered. The drawing shows the chosen signal routing, not a universal wire-color standard or a physical J11 pin sequence.

| J11 signal | GX12 lead on this build | CNC board signal on this unit |
|---|---|---|
| GND | Black | GND, black |
| IO8 TX | Red | RX, teal |
| IO2 RX | Yellow | TX, blue |

Trace both GX12 sockets and the cable with a meter while disconnected. Verify each end-to-end path, no shorts between conductors and isolation from 5 V and the connector shells. Check logic levels and use appropriate level conversion before connecting to 3.3 V GPIO. Continuity alone cannot verify voltage. Keep the router disabled during initial communication checks. Verify serial status at 115200 8N1 before considering motion.

## Cover unused ports

Print the [R19 plate](stl/R19_DustPlugs.stl) once for all nine covers. Leave the flat faces on the bed with the collars pointing up. The reference PLA slice used a 0.4 mm nozzle, 0.2 mm layers, no supports and no build plate adhesion. The R9 map still applies because the flange shapes and plate positions are unchanged.

The original R9 covers were too tight in the printed shell. R19 increases nominal body clearance from 0.25 to 0.35 mm per side and reduces retention bump interference from 0.20 to 0.05 mm. A 0.60 mm lead-in and extra clearance under the flange help the collar pass a tight opening. These are CAD dimensions. Physical fit is still unconfirmed.

![Numbered rear view and print plate](guide/R9_Plug_Map.png)

Face the nail relief toward the joystick. On J9 and SD, the shorter lip faces the top of the screen. J9 has about 0.1 mm nominal clearance under the hood. Omit it if it rubs. Keep the I²C wire clear and J11 accessible. Press gently with the panel off and stop if the plastic whitens. The covers are not a dust seal.

## Design files and verification

Open [CrowPanel_Master.FCStd](cad/CrowPanel_Master.FCStd) in FreeCAD (tested with 26.3). This is the editable source for all 21 printed components. The STEP file is a fixed 25° snapshot with the older R9 covers. Use the master or R19 STL for the current covers.

- **01Tilting controller** includes the shell, rails, connector hood and nine optional covers. Expand the front body for the linked R15 chamfer and the indexed rail for its sketches and features. Other inherited solids accept further modeling but lack their original feature history.
- **02 Stand and pivots** uses one bolt and one nut design. The right copies follow the left geometry. Change Parameters → Tilt to preview a different angle around the hinge. The saved position is 25°. This is a positioned assembly without a joint solver.
- **03 Genmitsu adapter** sits beside the stand. Hardware groups illustrate fit and are excluded from the print list. Keep **90 Generator inputs and fit gauge** hidden during normal work.

### Rebuilding individual meshes

Save the master before rebuilding. From [source](source/), use FreeCAD’s bundled Python with the FreeCAD, Part and MeshPart modules available.

```sh
python stand.py
python connectors.py
```

The scripts read hidden input solids from the master. They generate the R16 stand, bolt and nut, R17 hood and R18 base and lid in source/generated/. They do not export edits to the finished bodies or update the assembly and combined plates automatically. Export edited bodies separately and check print orientation in your slicer. For the nine dust covers, use the [R19 plate](stl/R19_DustPlugs.stl) and [placement map](guide/R9_Plug_Map.pdf).

Run `python dust_covers.py` from the same folder to rebuild `source/generated/R19_DustPlugs.stl`. The script uses the original feature in each cover body and checks the bumps against the rear shell. It leaves the saved master unchanged.

All supplied meshes passed closed-mesh checks. The builder confirmed the direct J11 harness works. Stand clearances were checked in CAD at 10°, 25° and 40°. Physical stability of the revised stand, repeated hinge release and fit of every production plug still require hands-on verification.

## Credits

The shell and stand development started from [FluidTouch hardware by Jason Yeager](https://github.com/jeyeager65/FluidTouch/tree/917adcd8a0a7397c13cf0fcb546ada31d3023948/hardware). This version integrates the joystick, service openings, printed indexed hinge, extended base, wired hood and separate adapter. See the [FluidTouch MIT notice](../ports/fluidtouch/LICENSE) and [license for original CrowCNC contributions](LICENSE). Hardware references include [Elecrow](https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480) and [NULLLAB](https://github.com/nulllaborg/mini-joystick-module). This is an independent community build.
