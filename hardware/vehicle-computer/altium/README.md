# Vehicle computer: Altium project

The board's schematic and layout, in Altium Designer (25.3, the team's licence). Altium runs on
the Windows desktop, which holds the working copy at
`C:\Users\Mathewos\Documents\KSUAltium\Vehicle Computer\`; `sync.sh` copies it here (Altium's
history, previews, logs and lock files left out). The design is in [../DESIGN.md](../DESIGN.md).

Sheets: `00_Top` (sheet symbols), then one per block of the design doc's block diagram: power
input, rails, BSPD, MCU, MCU analog, safety outputs, CAN, CM5, Orin, Ethernet, GMSL2,
connectors. Binary documents and libraries are in Git LFS (`hardware/.gitattributes`).
