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
