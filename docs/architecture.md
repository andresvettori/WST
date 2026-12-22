# Architecture

- `stexec` resolves a target and profile and starts a Worker.
- `worker` owns one SDL host, one emulated machine and one native window.
- Core CPU/chipset code will be isolated from SDL and from host filesystem code.
- The emulator CPU produces an Atari framebuffer; SDL uploads it once per frame.
