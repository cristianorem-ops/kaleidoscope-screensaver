# Kaleidoscope Screensaver for Omarchy

A colorful, pure-terminal ASCII kaleidoscope screensaver built in C (zero external dependencies) and integrated with Omarchy's menu and idle service.

![Kaleidoscope Screensaver Preview](assets/demo.gif)

*[Watch the full 30fps MP4 clip](assets/demo.mp4)*

## Features

- **100% Command-Line / Terminal Aesthetic**: Renders crisp monospace ASCII glyphs (`JetBrainsMono Nerd Font`) with vibrant 24-bit colors — available both as a **native Wayland `wlr-layer-shell` multi-monitor overlay** (`kaleidoscope-wayland`) and as an **interactive ANSI terminal CLI** (`kaleidoscope-screensaver`).
- **True Dihedral ($D_n$) Kaleidoscope Symmetry**: Smoothly morphs across 6 geometric kaleidoscope scenes (4–16 mirror axes), combining stained-glass lattices, floral rosettes, crystal starbursts, and orbital mandalas.
- **Letters, Numbers, & Squares**: Cycles automatically across `mixed` (squares + digits + letters), `squares` (`▫▪□░▒▓■█`), `numbers` (`0-9`), and `letters` (`A-Z` / `a-z`), plus a strict 7-bit `--ascii-only` mode.
- **6 Vibrant Color Palettes**: `prism`, `neon`, `aurora`, `solar`, `ocean`, and `candy`.
- **Native Omarchy / Hyprland Integration**:
  - Covers every connected monitor simultaneously on the Wayland `OVERLAY` layer (`org.omarchy.screensaver`) without warping cursor focus or resetting Hyprland's idle timer.
  - Hides the cursor and dismisses cleanly on any keypress, click, touch, or mouse movement on any display.
  - Respects `omarchy toggle screensaver` unless `force` is passed.
  - Wired into **Omarchy Menu -> System -> Screensaver** (`~/.config/omarchy/extensions/omarchy-menu.jsonc`) and idle timeout (`~/.config/omarchy/plugins/<user>.idle/`).

## Quick Usage

```bash
# Launch fullscreen Omarchy screensaver right now
omarchy-kaleidoscope-screensaver force

# Launch fullscreen pinned to squares + neon palette
omarchy-kaleidoscope-screensaver force --glyphs squares --palette neon

# Run interactively inside your current terminal
kaleidoscope-screensaver

# Strict 7-bit ASCII mode with bottom CLI status bar
kaleidoscope-screensaver --ascii-only --hud
```

### Interactive Controls (when running `kaleidoscope-screensaver` directly)

| Key | Action |
|-----|--------|
| `q` / `Esc` | Quit |
| `g` or `1`–`6` | Switch glyph mode (`auto`, `mixed`, `squares`, `letters`, `numbers`, `ascii`) |
| `p` | Cycle color palette (`prism`, `neon`, `aurora`, `solar`, `ocean`, `candy`) |
| `s` | Cycle symmetry fold (`4`, `6`, `8`, `10`, `12`, `16`) |
| `Space` | Jump to next kaleidoscope scene |
| `a` | Return to automatic scene/palette/glyph cycling |
| `+` / `-` | Speed up / slow down |
| `h` | Toggle retro CLI status HUD |

## Build & Install

```bash
make
make install
```

## Restoring Omarchy's Stock Screensaver

1. Remove the `"system.screensaver"` entry from `~/.config/omarchy/extensions/omarchy-menu.jsonc`.
2. Disable or remove the cloned idle plugin:
   ```bash
   omarchy plugin disable cristian.idle
   rm -rf ~/.config/omarchy/plugins/cristian.idle
   ```
