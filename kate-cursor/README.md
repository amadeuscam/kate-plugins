# Custom Cursor (`kate-cursor`)

Native **VS Code-style customizable text cursor (caret)** plugin for KDE Kate 6 (C++ / Qt 6 / KF6).

## Features

- **Custom cursor color**: pick any color via `QColorDialog` or 8 curated presets (*Amber Gold*, *Ayu Orange*, *VS Code Cyan*, *Emerald*, *Coral Red*, *Neon Violet*, *Hot Pink*, *Pure White*).
- **VS Code-style blink animations**:
  - **Smooth** — silky 60 FPS sine-wave fade in & out (`editor.cursorBlinking: "smooth"`)
  - **Blink** — classic crisp on/off
  - **Phase** — stays bright with a gentle dip (`editor.cursorBlinking: "phase"`)
  - **Expand** — vertical center pulse (`editor.cursorBlinking: "expand"`)
  - **Solid** — always visible, no blinking
- **Configurable blink cycle speed** (`300–2200 ms`) with an automatic typing-hold grace period so the cursor stays solid while actively typing or navigating.
- **Cursor shapes, thickness & height**: **Line** (vertical bar `1–6 px`), **Block** (translucent filled box with crisp border, also used automatically in Overwrite mode), and **Underline**, plus configurable **Height** (`50%–150%` of line height).
- **Optional visual polish**: **Smooth caret animation** (exponential glide between positions), **Soft glow halo**, and **Rounded cursor ends**.
- **Full multi-cursor support** and automatic line-height detection (respects Kate's *Line Height Multiplier*).
- **Live animated preview** directly inside *Settings → Configure Kate → Custom Cursor*.
- **Quick actions** (available via Kate's Command Bar `Ctrl+Alt+I` or shortcuts):
  - `Custom Cursor: Toggle Enabled`
  - `Custom Cursor: Choose Color…`
  - `Custom Cursor: Cycle Blink Style`

## Install

```bash
./install.sh --user --only kate-cursor
```

Restart Kate and enable **Custom Cursor (VS Code Style)** under *Settings → Configure Kate → Plugins*, then customize it under *Settings → Configure Kate → Custom Cursor*.
