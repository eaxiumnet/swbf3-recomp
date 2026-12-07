
Several bugs fixed here were first identified by the SWBF3-PC project (github.com/xbenjames/SWBF3-PC).
- Audio backlog A1/A2 (more AX voices; disc-stream slot reserve and duplicate cap): the bug reports, idea and numbers come from [SWBF3-PC 0.4.3](https://github.com/xbenjames/SWBF3-PC/releases/tag/v0.4.3) by xbenjames/KadeFett; our implementation is derived from the Wii DOL.
- Remote speaker alarm check (B13, ruled out as the crash cause here): the lead comes from SWBF3-PC 0.4.4 by xbenjames/KadeFett; our override is derived from the Wii DOL.
- `tools/convert` (Battlefront / Battlefront II converters): Zero-engine LVL readers adapted from [openbf](https://github.com/sprucey149/openbf) by sprucey149 (MIT), with its reverse-engineering notes as the format reference; the DSP-ADPCM encoder is a Rust port of [gc-dspadpcm-encode](https://github.com/jackoalan/gc-dspadpcm-encode) by Jack Andersen (MIT). Licence texts in `tools/convert/LICENSES/`.
