# Reference coverage comparison

This document compares WST against permissive references (esp32ste MIT,
Clock-Signal/CLK MIT) and ASE (GPLv3, architecture reference only). It is a
coverage checklist, not a claim that one project has every feature and WST
has to match it immediately.

The esp32ste submodule is pinned locally for source review; its upstream
license and copyright notice must be preserved if code is vendored or adapted.

## Summary

| Area | WST now | esp32ste MIT | Clock-Signal MIT | ASE GPLv3 |
|---|---|---|---|---|
| 68000 core | Moira | Other 68000 core | 68000/other cores | Native Moira integration |
| ST bus/RAM/ROM | Initial 24-bit mapper | Full ST implementation | ST machine/bus | Full memory model |
| Reset vectors | ROM mirror implemented | Implemented | Implemented | Vector mirror documented |
| Shifter/video | Register storage only | ST/STE shifter, modes/timing/render | ST video | ST/STE video and timing |
| MFP68901 | Register/I/O shell | Timers, GPIP, USART/IRQ | MFP component | MFP/timers/USART |
| GLUE/HBL/VBL | Not implemented | Implemented | ST machine timing | Interrupt controller/timing |
| DMA floppy | Not implemented | Implemented | DMA controller | WD1772/floppy |
| YM2149 | Not implemented | PSG implementation | Components in larger system | YM2149 |
| ACIA/IKBD | Not implemented | ACIA/keyboard path | Intelligent keyboard | ACIA/IKBD |
| Blitter | Not implemented | Blitter | ST implementation | Blitter |
| STE DMA sound | Not implemented | STE audio path | Partial/varies | STE DMA sound |
| ST GEMDOS host | Not implemented | Host/disk paths | Depends on host | GEMDOS hard disk |
| Snapshots | Not implemented | State support/varies | State infrastructure | Snapshots |
| Bus errors | Minimal | Detailed | Detailed | Detailed |
| Wait states | Not implemented | Bus/timing model | Cycle model | CPU-bus wait states |

## Bus and reset

Must cover:

- [x] 24-bit address masking.
- [x] 1 MB RAM for the initial profile.
- [x] 192K ROM mapping at `$FC0000`.
- [x] Reset/vector mirror `$000000-$000007`.
- [x] Cartridge open-bus region.
- [ ] 256K STE ROM mapping at `$E00000`.
- [ ] 512K TT mapping and TT machine split.
- [ ] RAM void-region behavior for unmapped RAM banks.
- [ ] MMU bank configuration and 0.5/2 MB profiles.
- [ ] ROM window behavior for 192K/256K variants.
- [ ] Accurate bus-error exception frames.
- [ ] Wait states and bus-cycle timing.

Reference observations:

- ASE uses the ROM window and 24-bit address trim explicitly.
- esp32ste has a ST memory implementation to compare for ROM/RAM/I/O decode.
- CLK's ST machine and DMA/video code are useful for architecture and cycle
  ownership, subject to its MIT notice.

## MFP 68901

Must cover:

- [ ] GPIP AER/DDR and input changes.
- [ ] IERA/IERB, IPRA/IPRB, ISRA/ISRB, IMRA/IMRB.
- [ ] Vector register/software EOI behavior.
- [ ] Timers A-D, control/data registers and prescalers.
- [ ] Timer event inputs.
- [ ] USART receive/transmit, buffering and clocks.
- [ ] Interrupt-level 6 output to 68000.
- [ ] Monochrome detect GPIP input.

Current WST:

- register array shell;
- I/O address decode;
- coarse pending interrupt level;
- no timers or packet/USART/GPIP behavior.

## Shifter and video

Must cover:

- [ ] base address registers `$FF8201/$FF8203/$FF820D`.
- [ ] sync `$FF820A`, mode `$FF8260`, line offset `$FF820F`, hscroll.
- [ ] 16-entry palette decode.
- [ ] low/medium/high framebuffer modes.
- [ ] 512-pixel STE/horizontal scroll behavior where applicable.
- [ ] HBL/VBL and DE timing.
- [ ] raster/palette changes at the correct cycle.
- [ ] frame/line base latches.
- [ ] overscan and border windows.
- [ ] framebuffer output to host/SDL.

Current WST:

- register storage shell;
- no latched frame state;
- no rendering/timing.

## GLUE and interrupts

Must cover:

- [ ] HBL and VBL scheduling.
- [ ] 68000 IPL 2/4/6 behavior.
- [ ] MFP interrupt acknowledgement/vector.
- [ ] STOP/idle behavior and MFP wake-up.
- [ ] interrupt mask/exception interactions.

## DMA/FDC/floppy

At minimum for boot/media support:

- [ ] WD1772/FDC registers.
- [ ] DMA status/control/address/sector registers.
- [ ] floppy .ST/.MSA read.
- [ ] disk interrupts/DMA completion.
- [ ] GEMDOS host folder bridge as an alternative.

## Sound/input

- [ ] YM2149 register/period/envelope/noise/ports.
- [ ] PSG port reads/writes for IKBD/Joypads.
- [ ] ACIA 6850 keyboard and MIDI.
- [ ] IKBD command protocol.
- [ ] joystick/mouse I/O.
- [ ] STE DMA sound.

## Timing and host

- [ ] cycle-accurate/peripheral sequence points.
- [ ] CPU cycles and MFP timer synchronization.
- [ ] HBL/VBL versus CPU and device access.
- [ ] SDL frame upload only from renderer host.
- [ ] SDL input/audio.
- [ ] snapshots.

## Licensing decision

1. esp32ste is MIT and can provide directly reusable/adaptable chipset code,
   with copyright/license notices preserved.
2. Clock-Signal/CLK is MIT; its C++ architecture and MFP/ST components can be
   adapted, with upstream notice preserved.
3. G33kST is MIT, but C# cannot be copied mechanically into C++ and must be
   ported/rewritten.
4. ASE is GPLv3: it is a strong functional reference, but copying ASE code into
   WST requires a license decision and GPL compatibility review. WST currently
   has no license declared.

The next implementation priority is the MFP and video/timing path: EmuTOS and
games depend on both more than on another memory mapper pass.
