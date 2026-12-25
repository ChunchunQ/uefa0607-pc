# NOBK's ReGPU, Direct3D 12 (branch `nobk-d3d12`)

**This is the renderer every NOBK Xbox 360 -> PC port uses** (owner, 22 Dec 2026: back from the Vulkan fork).

- Base: [zer0ducksgiven/ReGPU](https://github.com/zer0ducksgiven/ReGPU) `main` f45bc15 (MIT), with its history.
- On top: Euro 2008's `third_party\ReGPU` of 2 Dec 2026, built and played by Euro 2008 and FIFA 07 (22 Dec): MK9's
  kit patch (`regpu-main-f45bc15-nobk.patch`: DXC workers, DLSS / FSR 3 / FSR 4, DLSS5 NR, frame generation, present
  overlay for the F1 panel, seed, boot screen), the PES 2009, BF:BC and Steam Deck patches it had then, RGBA32F bone
  textures and dense linear hash (EA football), tessellated quad patches (`[tess]`: goal nets).
- Not in it: what only NASCAR 09's, MK9's, BF:BC's or PES 2009's own copy has. Each is a patch in nobk-online2
  `port-kit/regpu/patches/`; the chat that needs one adds it here as a commit.
- FIFA 07 (22 Dec): `[smallscene]` a 3D scene a little smaller than the screen (1192x672) counts as the scene for DLSS / FSR /
  NR.
- FIFA 07 (22 Dec): **the constant salt** (`hlsl.cpp`, `SaltConstants`): every draw's constant blocks go out XORed with a number of
  that draw. NVIDIA's driver built constants that held still into shaders it recompiles in the background, only while the GPU
  is the bottleneck: wrong textures and colours until the game restarts. It replaces `[nrwait]` (the same bug with DLSS 5 NR).
  Every shader is compiled again once after this commit (another cache key); a port with shipped shaders ships them anew.
  `REGPU_NO_CONSTANT_SALT=1`: without. `REGPU_DRIVER_OPTIMIZE=600`: makes the driver do it on purpose, to test.
- WC2010 (25 Dec): `[vblankonwait]` `REGPU_VBLANK_ON_WAIT` (live, off by default; from the Vulkan fork, at most four vblanks a wait): the next vblank
  comes when the game's swap waits for one. For games that keep time by their clock; a port turns it on with `regpu::driver::SetSwitch`. GRAPHICS.md 59.
- The game must provide `Mk9ButtonIconsPS`, `Mk9ButtonIconsKey`, `Mk9ButtonAtlas`, `Mk9PaintButtons` (port kit
  `regpu/src/mk9_button_icons.cpp`; these names stay the same in every game).
- `nobk-vulkan` = the Vulkan fork: not for new ports any more, kept because UCL 06-07 and F1 2010 were built on it.
- Private repo; rules: nobk-online2 `docs/guides/GRAPHICS.md` 1 and 35.
