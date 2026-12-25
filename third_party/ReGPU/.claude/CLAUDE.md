# NOBK Online's ReGPU (private) — read this before the CLAUDE.md at the top

Branch **`nobk-d3d12`** is the ReGPU of every NOBK Online Xbox 360 -> PC port (owner, 22 Dec 2026). `nobk-vulkan` is
the Vulkan fork, not for new ports. The rules of the whole project are in **`ChunchunQ/nobk-online2`**: its `CLAUDE.md`
(start receipt, rule card C) and `docs/guides/GRAPHICS.md` 1 and 35. `NOBK.md` here says what is on top of upstream.

1. New ports take ReGPU from this branch; never copy another port's ReGPU folder.
2. A change: the PC tree first (`.bak_<name>`), patch in nobk-online2 `port-kit/regpu/patches/`, a commit here, a
   section in GRAPHICS.md and one `docs/NEWS.md` entry the same day.
3. ReGPU stays game-neutral; a game's fix goes through the hooks in its port.
4. Answer the owner in Turkish; code, comments and commits in English. No secrets, no game files, no captures in git.
