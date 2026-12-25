# Kate File Explorer (VS Code-style)

Native C++ / Qt 6 / KF 6 File Explorer sidebar plugin for KDE Kate.

## Features

- **Drag & Drop tree refactoring:** drag files or folders to move, `Ctrl` + drag to copy, and drop files from/to Dolphin.
- **Full clipboard interop (`Ctrl+X`, `Ctrl+C`, `Ctrl+V`):** dimmed cut state, interoperable with Dolphin (`application/x-kde-cutselection`) and GTK/VS Code (`x-special/gnome-copied-files`).
- **Complete file operations:**
  - New file / New folder (supports nested paths like `src/utils/helper.py`).
  - Rename (`F2`, auto-selects stem without extension, updates open clean documents in Kate).
  - Duplicate (`Ctrl+D`), Move to Trash (`Del`), Delete permanently (`Shift+Del`).
  - Copy Path / Copy Relative Path.
  - Reveal in Dolphin & Open Terminal here.
  - Quick filter, Collapse All, Reveal Active File, Show/Hide dotfiles.
- **Async Git status colors & badges** (`M`, `U`, `A`, `D`, `R`, `!`, and folder indicators `•`).

## Build & Install

From the repository root:

```bash
./install.sh --user --only kate-file-explorer
```

Then restart Kate and enable **Explorador de archivos (VS Code)** under *Settings → Configure Kate → Plugins*.
