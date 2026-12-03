# Tempest Collection

A unified collection of classic Jeff Minter / Llamasoft Tempest games with native high-resolution rendering and display post-processing.

## Language

**CRT+**:
A cathode-ray display look presenting a game's picture with scanlines, horizontal beam softness, aperture-grille mask, halation glow, and subtle curvature.
_Avoid_: CRT shader, basic CRT

**CRT++**:
An intensified psychedelic presentation mode that layers colour bleed and feedback trails over the game picture before feeding it into **CRT+**.
_Avoid_: CRT++ GPU renderer (for the shared display module), psy mode

**Remaster**:
Tempest 2000's high-resolution native presentation layered over the emulated Jaguar game, replacing low-resolution visuals and screen-melt transitions with crisp vector and effect rendering.
_Avoid_: HD mode, T2K GPU renderer

**YCrCb Pipeline**:
Tempest 3000's hardware-accurate compositing flow that keeps colours in YCrCb space across vector, web, feedback, and temporal passes before final RGB display conversion (optionally feeding into **CRT+**).
_Avoid_: Tempest 3000 GPU renderer, YCC shaders

**Native T3K**:
The reconstructed host-native Tempest 3000 runtime (credited to Frogacuda) that runs the game directly on the host using assets from the player's own disc image and renders through the **YCrCb Pipeline** without a NUON emulator or BIOS.
_Avoid_: Nuance T3K, emulated T3K

**Native State**:
A self-contained save-state archive for **Native T3K** capturing game memory, runtime services, and presentation feedback so a session resumes identically across saves and loads.
_Avoid_: Emulator save state, checkpoint dump

**Jaguar Save State**:
A serialized Virtual Jaguar snapshot for Tempest 2000 stored per slot, intentionally decoupled from **Cartridge EEPROM** on load so loading an older slot does not roll back high scores or options.
_Avoid_: Native state, save file

**Cartridge EEPROM**:
Tempest 2000's persistent non-volatile cartridge memory holding high scores, options, and key settings, kept live across **Jaguar Save State** loads.
_Avoid_: Save RAM, SRAM, save file

**Original Mode**:
Tempest 2000's unenhanced presentation mode that disables **Remaster**, run-ahead, and corner HUD to show the unmodified emulator picture while keeping controller remapping and stick controls.
_Avoid_: Native mode, raw mode

**Vector Renderer**:
Tempest 1981's custom high-resolution beam renderer that draws exported vector lines with additive glow, a hot core, and adaptive framing before optional **CRT+** or **CRT++** post-processing.
_Avoid_: T81 Remaster, beam shader

**Vector Line Export**:
The per-frame list of normalized vector line segments, widths, and beam intensities handed from the patched MAME core to the **Vector Renderer**.
_Avoid_: Vector buffer, raw primitives

**MAME Save State**:
A serialized MAME libretro snapshot for Tempest 1981 stored per game version and slot so switching between Tempest (rev 3) and Tempest Tubes keeps their saves separate.
_Avoid_: Native state, save file

**Prompt Patching**:
TxK's live rewriting of in-game PlayStation button symbols and `SELECT` instructions into Xbox/PC button names, toggled against the game's original PlayStation prompts in the settings menu.
_Avoid_: string patching, glyph hack

**PSN Package**:
A PlayStation Vita store-package distribution of TxK paired with its required licence key, as distinct from an already-unpacked title folder.
_Avoid_: PKG ROM, Vita image

**Vita Firmware**:
The player-supplied PlayStation Vita system and optional font update packages required to boot TxK, never distributed with the collection.
_Avoid_: Vita BIOS, system ROM

**Compressed Disc**:
A Tempest 3000 `.nuz` disc image derived from the player's `.iso` or `.mdf` disc where the 19 PCM music tracks are Ogg Vorbis streams while all other sectors remain bit-identical.
_Avoid_: .nuz archive, compressed image, zipped ISO
