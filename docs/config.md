# WST configuration

Profiles are JSON, layered; each layer only states what it overrides:

`config.json` (global) < `kinds/<game|gem|tos>.json` < `programs/<name>-<hash>.json` < `--profile file` < command line.

Directory: `%APPDATA%\WST` (override with `WST_CONFIG_DIR` or `--config-dir`). Writes are atomic (tmp + rename) so the future tray app and running workers can share it.

```json
{
  "machine": { "model": "ste", "rom": "C:/roms/tos.img", "ramKb": 1024 },
  "storage": {
    "floppyA": { "path": "game.msa", "mode": "overlay" },
    "drives":  [ { "letter": "C", "path": "D:/atari/c", "readOnly": false } ]
  },
  "video": { "scale": 3, "fullscreen": false },
  "audio": { "volume": 100 },
  "input": { "captureMouse": false }
}
```

- Floppy `mode`: `direct` (write back to the image; `.msa` is repacked), `overlay` (default: original untouched, changes kept in `overlays/<key>.st` and reloaded next run), `readonly` (WP error on write).
- `drives` maps host folders to GEMDOS drives C:..P: (letters A:/B: are floppies). Launching a program whose folder is not under a drive adds that folder as an extra drive (C: if none).
- `model` is informational for now (ROM size decides ST/STE).
- Worker: a `.st`/`.msa` positional argument boots that image in A:.
