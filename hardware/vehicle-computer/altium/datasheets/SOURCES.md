# Datasheets used for the vehicle computer's Altium libraries

The PDFs live next to this file on the desktop working copy and stay out of Git
(`.gitignore`); download them again from these URLs. Fetched 2026-12-25.

| File | Part / topic | Document, revision | URL |
|---|---|---|---|
| DS13313_STM32H723.pdf | STM32H723ZGT6 (MCU), pin table (Table 7, p. 57-71), alternate functions (Table 8, p. 72-), LQFP144 package (section 7.4, p. 222-225) | ST DS13313 Rev 5, May 2025 | https://www.st.com/resource/en/datasheet/stm32h723zg.pdf |
| AN5419_STM32H72x_hardware.pdf | STM32H72x/73x hardware getting started: supply decoupling, VCAP, VREF+, NRST, BOOT0 (the H72x/H73x hardware AN; AN5293 doesn't cover this line) | ST AN5419 Rev 3, January 2026 | https://www.st.com/resource/en/application_note/an5419-getting-started-with-stm32h723733-stm32h725735-and-stm32h730-hardware-development-stmicroelectronics.pdf |
| AN2867_oscillator_design.pdf | HSE crystal selection: gm margin, load capacitors, stray capacitance | ST AN2867 Rev 25 | https://www.st.com/resource/en/application_note/an2867-guidelines-for-oscillator-design-on-stm8afals-and-stm32-mcusmpus-stmicroelectronics.pdf |
| Abracon_ABM8.pdf | 25 MHz HSE crystal, 3.2 x 2.5 mm ceramic SMD (ABM8 family, ordering code built from the datasheet's options) | Abracon ABM8, revised 07-29-20 | https://abracon.com/Resonators/abm8.pdf |
| ASM330LHHX.pdf | the board IMU, 6-axis, automotive grade (AEC-Q100), LGA-14 2.5 x 3 mm | ST DS13197 Rev 9, November 2023 | https://www.st.com/resource/en/datasheet/asm330lhhx.pdf |
| Samtec_FTSH_SMT.pdf | SWD connector: 10-pin 1.27 mm Cortex debug header, FTSH-105-01-F-DV-K (ordering options, ratings) | Samtec FTSH SMT catalog page | https://suddendocs.samtec.com/catalog_english/ftsh_smt.pdf |
| Samtec_FTSH_DV_footprint.pdf | the FTSH-1XX-XX-XXX-DV-XXX recommended PCB layout (land pattern, Fig 1) | Samtec drawing, Revision H | https://suddendocs.samtec.com/prints/ftsh-1xx-xx-xxx-dv-xxx-footprint.pdf |
| Murata_GRM155R71C104KA88.pdf | 0402 chip outline (CAPC1005X55N; 0402 resistors share it), 100 nF X7R 16 V | Murata GRM155R71C104KA88-01A | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM155R71C104KA88-01A.pdf |
| Murata_GRM188R61A475KE15.pdf | 0603 chip outline (CAPC1608X90N; 0603 ferrite beads share it), 4.7 uF X5R 10 V | Murata GRM188R61A475KE15-01 | https://search.murata.co.jp/Ceramy/image/img/A01X/G101/ENG/GRM188R61A475KE15-01.pdf |
| Samtec_TSW_TH.pdf | BOOT0 jumper J5: 1x2 2.54 mm header, 0.64 mm square post, recommended hole 1.02 mm | Samtec TSW catalog page | https://suddendocs.samtec.com/catalog_english/tsw_th.pdf |
