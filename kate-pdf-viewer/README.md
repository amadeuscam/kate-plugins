# PDF Viewer (`kate-pdf-viewer`)

Fast, native **PDF viewer tab** plugin for KDE Kate 6 (C++ / Qt 6 / KF6) powered by `poppler-utils` (`pdfinfo`, `pdftoppm`, `pdftotext`) — zero Electron and zero QtWebEngine.

## Features

- **Native Kate Tab Integration**: opening any `.pdf` file in Kate (from File Explorer, Quick Open, or `kate file.pdf`) automatically opens a native PDF viewer tab and closes the raw binary text buffer.
- **Sharp HiDPI Rendering**: renders visible pages asynchronously in a background thread pool with `devicePixelRatio` scaling and an LRU page cache (smooth flicker-free zooming even on large documents).
- **Continuous Scroll & Fit Modes**: `Fit Width`, `Fit Page`, preset zooms (`50%–300%`), `Ctrl+Wheel` / `Ctrl++` / `Ctrl+-` / `Ctrl+0`, and page jump spinbox.
- **Thumbnails Sidebar**: collapsible left sidebar with lazy-loaded page thumbnails.
- **Full-Text Search with Highlight Boxes (`Ctrl+F`)**: searches across all pages using `pdftotext -bbox`, displays live match counts (`N / M`), jumps directly to matches, and draws highlight rectangles over matching words.
- **Drag-to-Select & Copy Text (`Ctrl+C`)**: drag across text on any page to select and copy, or copy the full text of the current page.
- **Dark Reading Mode**: one-click eye-friendly dark page inversion tuned for dark Kate themes.
- **Rotation (`↺` / `↻` 90°)** and **Live Auto-Reload**: watches the PDF file and parent directory (handles atomic renames from LaTeX / Typst / Pandoc builds) and refreshes automatically while preserving your page and zoom.
- **Theme-Synchronized**: adapts toolbar, search bar, thumbnails panel, and backdrop to your active Kate editor theme.

## Requirements

- `poppler-utils` (`pdfinfo`, `pdftoppm`, `pdftotext`) — preinstalled on most Linux desktops.

## Install

```bash
./install.sh --user --only kate-pdf-viewer
```

Restart Kate and enable **PDF Viewer** under *Settings → Configure Kate → Plugins*.
