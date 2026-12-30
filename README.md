# Kate 6 Plugins & Themes Pack (`kate-plugins`)

> **Turn KDE Kate into a fast, native IDE — without Electron or QtWebEngine.**
> A modular collection of **C++ / Qt 6 / KDE Frameworks 6** plugins, themes, window color schemes, and icons: an interactive **Jupyter Notebook (`.ipynb`) editor & Python runner**, **live Markdown preview**, **native PDF Viewer**, **Kate GitStudio** (Inline Blame, Heatmap gutter, Commit Graph, File/Line History, Changes, AI Commit Messages & Unified/Split Diff), **inline LSP diagnostics**, **AI Copilot** (Ghost Text, Chat, Agent mode, and Inline Edit), **Podman & Docker Containers manager**, **Custom Cursor** (VS Code-style color & blink animations), **LSP Semantic Colors**, **VS Code-style File Explorer**, **Python Environment Selector**, **TODO Tree**, **Signature Help**, optional **VS Code keybindings**, and the **Aurora Obsidian / Aurora Daylight** visual suite.

Install everything with one command (user-local, no `sudo`), or pick only the components you want with `./install.sh --only <name>`.

Tested on **Kate 26.12.0**, **KDE Frameworks 6.33**, and **Qt 6.12** (Linux / Wayland & X11).

---

## Screenshots

### Kate Copilot, Inline Git Blame & Aurora Obsidian
![Kate with Aurora Obsidian theme, Aurora Icons, inline Git Blame, and Kate Copilot chat sidebar](images/kate-copilot-git-blame.png)
*Kate styled with **Aurora Obsidian** + **Aurora Icons**, showing inline [`Kate GitStudio`](#3-kate-gitstudio-kate-git-blame) on the active line and the [`kate-copilot`](#5-kate-copilot--ai-ghost-text-chat--inline-edit-kate-copilot) chat panel on the right.*

### Interactive Jupyter Notebook Editor & Runner
![Jupyter Notebook running inside Kate with ipykernel, LSP integration, execution timings, and inline PNG plot output](images/kate-ipynb-preview.png)
*Visual [`.ipynb` notebook tab](#1-jupyter-notebook-editor--runner-kate-ipynb-preview) with `ipykernel`, live LSP (`ty`), per-cell execution timers (`✓ 128ms`), inline PNG output, toolbar (`Run All`, `Restart`, `Format`, `Vars`, `Lines`, `HTML`, `{ } JSON`), and zero WebEngine.*

### Inline LSP Diagnostics
![Inline LSP error diagnostic pill inside Kate using ty on Python code](images/kate-inline-diagnostics.png)
*[`kate-inline-diagnostics`](#4-inline-lsp-diagnostics-kate-inline-diagnostics) displaying a Python type error inline directly at the end of the line (powered by Kate's native LSP Client).*

---

## Table of Contents

- [Screenshots](#screenshots)
- [Overview](#overview)
- [1. Jupyter Notebook Editor & Runner (`kate-ipynb-preview`)](#1-jupyter-notebook-editor--runner-kate-ipynb-preview)
- [2. Live Markdown Preview (`kate-markdown-preview`)](#2-live-markdown-preview-kate-markdown-preview)
- [3. Kate GitStudio (`kate-git-blame`)](#3-kate-gitstudio-kate-git-blame)
- [4. Inline LSP Diagnostics (`kate-inline-diagnostics`)](#4-inline-lsp-diagnostics-kate-inline-diagnostics)
- [5. Kate Copilot — AI Ghost Text, Chat & Inline Edit (`kate-copilot`)](#5-kate-copilot--ai-ghost-text-chat--inline-edit-kate-copilot)
- [6. VS Code-style File Explorer (`kate-file-explorer`)](#6-vs-code-style-file-explorer-kate-file-explorer)
- [7. Python Environment Selector (`kate-python-env`)](#7-python-environment-selector-kate-python-env)
- [8. Project TODO / FIXME / NOTE Tree (`kate-todo-tree`)](#8-project-todo--fixme--note-tree-kate-todo-tree)
- [9. Signature Help & Python Multi-Import (`kate-signature-help`)](#9-signature-help--python-multi-import-kate-signature-help)
- [10. Semantic & Structural Code Colors (`kate-semantic-colors`)](#10-semantic--structural-code-colors-kate-semantic-colors)
- [11. Podman & Docker Containers Manager (`kate-containers`)](#11-podman--docker-containers-manager-kate-containers)
- [12. Custom Cursor — VS Code-Style Color & Blink (`kate-cursor`)](#12-custom-cursor--vs-code-style-color--blink-kate-cursor)
- [13. Native PDF Viewer (`kate-pdf-viewer`)](#13-native-pdf-viewer-kate-pdf-viewer)
- [14. Kate Welcome Dashboard (`kate-welcome`)](#14-kate-welcome-dashboard-kate-welcome)
- [15. SQLite Viewer (`kate-sqlite-viewer`)](#15-sqlite-viewer-kate-sqlite-viewer)
- [16. Color Themes, Window Schemes & Aurora Icons (`themes/`, `color-schemes/`, `icons/`)](#16-color-themes-window-schemes--aurora-icons-themes-color-schemes-icons)
- [17. VS Code Keybindings (`kate-vscode-keybindings`)](#17-vs-code-keybindings-kate-vscode-keybindings)
- [Requirements](#requirements)
- [Quick Install (Everything)](#quick-install-everything)
- [Installing Plugins or Themes Separately](#installing-plugins-or-themes-separately)
- [Enabling Plugins & Themes in Kate](#enabling-plugins--themes-in-kate)
- [Troubleshooting](#troubleshooting)
- [License](#license)

---

## Overview

| Component | Type | What it adds to Kate | Dependencies |
|---|---|---|---|
| `kate-ipynb-preview` | `KTextEditor::Plugin` | Full VS Code-style `.ipynb` editor, Python runner (`ipykernel` or built-in), autocomplete, plots & pandas tables | Qt 6, KF6, Python 3 (`ipykernel` optional) |
| `kate-markdown-preview` | `KTextEditor::Plugin` | Live GFM Markdown preview with Kate syntax highlighting & scroll sync | Qt 6, KF6 (no WebEngine needed) |
| `kate-git-blame` | `KTextEditor::Plugin` | **Kate GitStudio**: inline blame + actionable hover card, File Blame Heatmap gutter (`Alt+Shift+B`), colored Commit Graph sidebar (`Alt+Shift+G`), File & Line History, Working Changes tree/staging/commit with AI commit summaries, Branches/Tags/Stashes & Unified/Split syntax-highlighted Diff viewer | Qt 6 (`Concurrent`, `Network`), KF6 (`SyntaxHighlighting`, `XmlGui`), `git` |
| `kate-inline-diagnostics` | `KTextEditor::Plugin` | Inline LSP error/warning annotations + hover card | Qt 6, KF6 |
| `kate-vscode-keybindings` | `KTextEditor::Plugin` | *Optional.* VS Code shortcuts (duplicate/move/delete line, multicursor, comments, LSP, quick open…) mapped to native Kate actions, also in notebook cells | Qt 6, KF6 |
| `kate-copilot` | `KTextEditor::Plugin` + Python backend | Inline Ghost Text, context-aware Chat (rich Markdown, native `KSyntaxHighlighting` code cards, live editor theme sync, Diff Approval & Agent mode), Inline Edit (`Ctrl+Alt+I`), **Fix with AI** in LSP `Show fixes`, Aurora sidebar icons, and Terminal `+`/split buttons | Qt 6 (`Network`), KF6 (`SyntaxHighlighting`, `XmlGui`), Python 3 |
| `kate-file-explorer` | `KTextEditor::Plugin` | VS Code-style File Explorer sidebar: drag-and-drop move/copy, Cut/Copy/Paste (Dolphin-interoperable), nested New File/Folder, Rename (`F2`), Duplicate, Trash, Git badges, embedded terminal `cd`, auto-sync with Kate Projects | Qt 6, KF6 (`XmlGui`, `Parts` optional) |
| `kate-python-env` | `KTextEditor::Plugin` | Status-bar Python environment selector (`.venv`, `uv`, `conda`, `pyenv`, system): exports `VIRTUAL_ENV`, activates in Kate's embedded terminal, creates `.venv`, and restarts LSP | Qt 6, KF6 (`XmlGui`, `Parts` optional) |
| `kate-todo-tree` | `KTextEditor::Plugin` | Project-wide `TODO`/`FIXME`/`BUG`/`HACK`/`NOTE`/`XXX` sidebar tree powered by `rg` (with pure-C++ fallback), tag filter pills, File/Tag grouping, and click-to-jump | Qt 6, KF6 (`XmlGui`), `rg` (optional) |
| `kate-signature-help` | `KTextEditor::Plugin` | VS Code-style floating Parameter Hints card (active parameter highlight + parsed docstring) and automatic Python multi-import completion (`from mod import a, \|`) | Qt 6 (`Network`), KF6 (`XmlGui`) |
| `kate-semantic-colors` | `KTextEditor::Plugin` | VS Code-style semantic & structural code highlighting powered by LSP `semanticTokens/full` (via `kate-lsp-bridge` / `kate_tyruff.py`) + fast structural fallback and theme-adaptive palette | Qt 6 (`Network`), KF6 (`XmlGui`) |
| `kate-containers` | `KTextEditor::Plugin` | VS Code-style **Podman & Docker** sidebar (`Alt+Shift+D`) and live ANSI log panel via Unix REST API socket: Containers, Images, Volumes, Networks, Pods, Compose actions, Dockerfile build, and integrated terminal shell | Qt 6 (`Network`), KF6 (`XmlGui`), Podman or Docker |
| `kate-cursor` | `KTextEditor::Plugin` | VS Code-style customizable text cursor (caret): custom color & presets, blink styles (`Smooth`, `Blink`, `Phase`, `Expand`, `Solid`), speed, thickness, `Line`/`Block`/`Underline` shapes, smooth glide, optional glow, multi-cursor support, and live preview in Settings | Qt 6, KF6 (`SyntaxHighlighting`, `XmlGui`) |
| `kate-pdf-viewer` | `KTextEditor::Plugin` | Fast native `.pdf` viewer tab inside Kate: async HiDPI rendering, continuous scroll, zoom/fit modes, thumbnails sidebar, rotation, dark reading mode, full-text search with highlight boxes, text selection/copy, and live auto-reload (LaTeX/Typst friendly) | Qt 6 (`Concurrent`), KF6 (`SyntaxHighlighting`, `XmlGui`), `poppler-utils` |
| `kate-welcome` | `KTextEditor::Plugin` | **100% local, zero-telemetry Welcome Dashboard** replacing Kate's default Welcome page when enabled (`Alt+Shift+H`): Top 5 frecency & pinned projects with live Git branch/dirty badges, idle-aware coding time & language breakdown chart, filterable recent files, Quick Notes scratchpad, Clone Repo, optional AI & Dev RSS News card, and local Copilot/Containers status pills | Qt 6 (`Concurrent`, `Network`), KF6 (`XmlGui`) |
| `kate-sqlite-viewer` | `KTextEditor::Plugin` | Native **SQLite3 Viewer & SQL Console** tab for `.sqlite`/`.sqlite3`/`.db` files: schema sidebar with row counts, fast paginated & sortable data grid, JSON/BLOB cell inspector, syntax-highlighted SQL console (`Ctrl+Enter`), Read-Only/Read-Write toggle, CSV/JSON export & live auto-reload | Qt 6 (`Sql`), KF6 (`SyntaxHighlighting`, `XmlGui`) |
| `themes/` (`KintsugiBasalt`, `AuroraObsidian`, `AuroraDaylight`, `MonokaiPro`, `Cobalt2`) | `KSyntaxHighlighting` Themes | Dark & light syntax color themes for Kate | None (JSON `.theme`) |
| `color-schemes/` (`KintsugiBasalt`, `AuroraObsidian`, `AuroraDaylight`) | KDE/Kate Window Color Schemes | Full Kate UI chrome themes (sidebars, tabs, trees, toolbars) matching Kintsugi Basalt, Aurora Obsidian & Aurora Daylight | None (`.colors`) |
| `icons/` (`AuroraIcons`, `AuroraIconsLight`) | XDG Icon Themes | Modern duotone Aurora icon packs for Kate & KDE (inherits Breeze) | None (SVG) |

---

## 1. Jupyter Notebook Editor & Runner (`kate-ipynb-preview`)

Turns Kate into a fast, native **Jupyter Notebook (`.ipynb`) IDE** without Electron or QtWebEngine overhead:

- **Visual Notebook by Default**: opening any `.ipynb` file automatically opens a VS Code-style cell-card tab while hiding the raw JSON tab (click **`{ } JSON`** anytime to inspect/edit raw JSON, or **`Visual Notebook`** to switch back).
- **Hybrid Python Execution Engine**:
  - **Real `ipykernel` + `jupyter_client`** automatically used when installed in your active `.venv` / Python environment — full support for IPython `%magics` (`%pwd`, `%timeit`, `%matplotlib`), `!shell` commands, Jedi completion, and rich `_repr_*_` outputs.
  - **Built-in zero-dependency Python runner** (`ast` + `exec`/`eval` + `contextlib`) fallback when `ipykernel` is not installed, keeping persistent variables across cells and capturing `stdout`, `stderr`, tracebacks, and `matplotlib` figures.
  - Auto-detects `.venv` / `venv` next to your notebook, or lets you pick any Python interpreter from the toolbar.
- **Per-Cell Status, Toolbar & Controls**:
  - Visual run button states: neutral `▶`, running `●`, green **`✓ <duration>`**, red **`✗ <duration>`**, and amber **`• mod`** when edited after execution.
  - Toolbar controls for **+ Code / + Markdown**, **Run All**, **Stop**, **Restart**, **Format**, **Clear Outputs**, line numbers (**Lines**), variable inspector (**Vars**), **search**, interpreter picker, **zoom**, **HTML** export, and **`{ } JSON`** toggle.
  - Inline code editing with Kate's `KSyntaxHighlighting`, optional LSP integration (e.g., `ty`), and auto-expanding multi-line height.
  - Inline Markdown cells: rendered cleanly by default; **double-click** (or click `✎`) to edit, `Ctrl+Enter` to re-render.
  - Rich outputs: PNG/JPEG/WEBP/GIF/SVG plots, ANSI-colored `stdout`/`stderr` & tracebacks, and VS Code-style borderless **pandas DataFrame HTML tables** with horizontal scrolling.
- **Live Python Autocomplete**: powered by `ipykernel`/Jedi or `dir()` introspection on live objects in memory (`df.`, `pd.`), Python builtins, keywords, and notebook identifiers (`Ctrl+Space` or automatic).

**Notebook Shortcuts:**
- `Ctrl+Enter` — Run active code cell (or render Markdown cell)
- `Shift+Enter` — Run active cell and move to / create next cell
- `Ctrl+Space` — Trigger Python autocomplete popup
- `Ctrl+S` — Save `.ipynb` (with outputs and `execution_count`)

---

## 2. Live Markdown Preview (`kate-markdown-preview`)

Fast, lightweight Markdown renderer built directly on Qt's `md4c` parser (`QTextDocument::MarkdownDialectGitHub`) and `KSyntaxHighlighting`:

- **Floating `Preview Markdown` button** inside `.md` / `.markdown` tabs (no permanent icon cluttering Kate's right sidebar when editing non-Markdown files).
- **Syntax-highlighted fenced code blocks** (`Rust`, `C++`, `Python`, `Bash`, `JSON`, etc.) using your active Kate color theme.
- **Theme-synchronized**: automatically adapts background, headings, inline code pills, blockquotes, links, and tables to **Aurora Obsidian**, **Aurora Daylight**, **Monokai Pro**, **Cobalt2**, **Tokyo Night**, **Breeze Dark/Light**, or any Kate theme.
- **Bidirectional scroll sync**, **Pin** (keep a Markdown doc open while editing code), **Zoom**, clickable local `.md` links, and **HTML export**.

---

## 3. Kate GitStudio (`kate-git-blame`)

Native Git suite for Kate 6 (zero Electron / zero WebEngine):

- **Inline Blame & Actionable Hover Card:** displays commit author, date/time, and commit summary inline at the end of the active line (**Uncommitted** for unsaved edits); hovering opens a commit card with initials avatar, relative age badge, async commit stats, and quick actions (**Show Commit**, **Compare**, **History**, **Copy SHA**).
- **File Blame Heatmap Gutter (`Alt+Shift+B`):** native `AnnotationModel` gutter collapsing consecutive lines from the same commit with a color-coded age heatmap bar (green for uncommitted, warm amber/orange for recent commits, cool blue/slate for older code).
- **Kate GitStudio Sidebar (`Alt+Shift+G`):**
  - **Commits (Graph):** custom-painted colored multi-lane branch/merge graph with ref pills (`HEAD`, branches, tags), live commit search, changed files list (`+ins −del`), and inline/full-tab Unified & Split syntax-highlighted Diff viewer.
  - **Changes:** compact folder tree / flat list view of Staged, Unstaged, and Untracked files with live diff preview, **Stage / Unstage / Stage All / Discard / Stash**, quick inline **Commit**, and **AI Commit Message generation** (via Kate Copilot).
  - **File & Line History:** auto-follows the active document (`git log --follow`) with a **Line** toggle (`git log -L`), **Compare with Working Tree**, and **Open File at This Revision**.
  - **Refs:** Local & Remote branches (**Checkout**, **Create Branch…**), Tags, and Stashes (**Show Diff**, **Apply**, **Pop**, **Drop**).

Full details: [`kate-git-blame/README.md`](kate-git-blame/README.md).

---

## 4. Inline LSP Diagnostics (`kate-inline-diagnostics`)

Displays compiler and linter diagnostics directly inline at the end of lines using Kate's native diagnostics model (e.g., from **LSP Client** / `rust-analyzer`, `clangd`, `pyright`):

- Prioritizes errors when multiple diagnostics share a line and indicates remaining count.
- Hover popup card displays full untruncated messages for every diagnostic on that line.
- Automatically clears stale hints as you type and refreshes when new diagnostics arrive.
- **Hover- & Ghost-Text-aware**: coordinates cleanly with `kate-git-blame` and `kate-copilot` so inline annotations never overlap or fight over hover cards — when Copilot Ghost Text is shown on a line (including multiline previews), overlapping blame/diagnostic hints are temporarily hidden and restored immediately when dismissed.

---

## 5. Kate Copilot — AI Ghost Text, Chat & Inline Edit (`kate-copilot`)

Native C++ / KF6 AI assistant plugin with a zero-dependency local Python backend supporting **GitHub Copilot (LSP + CLI)**, **Ollama / llama.cpp**, **OpenAI / compatible**, **Google Gemini**, and **Anthropic Claude**:

- **Ghost Text Inline Completions**: automatic suggestions with floating multiline preview (`Tab` accept all, `Ctrl+→` accept word, `Alt+]`/`Alt+[` cycle candidates, `Esc` dismiss, `Alt+\` trigger), cleanly suppressing overlapping `kate-git-blame` and `kate-inline-diagnostics` hints on covered lines.
- **Inline Edit (`Ctrl+Alt+I`)**: floating editor panel anchored to your selection or cursor (Wayland & X11 compatible) with quick chips (*Fix*, *Refactor*, *Optimize*, *Document*), live color-coded unified diff preview (`+`/`-`), and single-undo `Ctrl+Enter` apply.
- **Selection-Aware Chat Panel**: rich Markdown rendering (headings, lists, tables, blockquotes, inline code chips, links) with **native `KSyntaxHighlighting` code cards** (including live streaming blocks, line count, `✓ Apply` diff approval, `Replace`, `Insert`, and `Copy` feedback), **live synchronization with Kate's active editor color theme & monospace font**, live selection chip with **Pin** support, optional **Agent (edit)** mode for direct workspace edits via Copilot CLI, and editor right-click **Kate Copilot** submenu.
- **Kate UI Polish**: modern duotone Aurora SVG icons for Kate's sidebars (configurable) and always-visible `+` / vertical split / horizontal split buttons on Kate's Terminal tab bar.

Full details: [`kate-copilot/README.md`](kate-copilot/README.md).

---

## 6. VS Code-style File Explorer (`kate-file-explorer`)

Native left-sidebar file tree replacing the limited built-in filesystem browser:

- **Drag & Drop refactoring:** drag files or folders to move, `Ctrl`+drag to copy, and drop files from/to Dolphin.
- **Full clipboard interop (`Ctrl+X`, `Ctrl+C`, `Ctrl+V`):** dimmed cut visuals, interoperable with Dolphin (`application/x-kde-cutselection`) and GTK/VS Code (`x-special/gnome-copied-files`).
- **Complete file management:** New File / New Folder (supports nested paths like `src/utils/helper.py`), Rename (`F2` with stem-only selection & open-tab syncing), Duplicate (`Ctrl+D`), Move to Trash (`Del`), Delete permanently (`Shift+Del`), Copy Path / Relative Path, Reveal in Dolphin, and **Open Terminal here** inside Kate's embedded Konsole panel.
- **Live project sync & Git status:** auto-syncs with Kate's active project (`kateprojectplugin`), hides `*.kate-swp` swap noise, and shows Git status colors & badges (`M`, `U`, `A`, `D`, `•`).

---

## 7. Python Environment Selector (`kate-python-env`)

VS Code-style Python environment switcher right in Kate's status bar:

- Auto-discovers `.venv`, `venv`, nested subproject `.venv`, `uv`, `conda`/`mamba`, `pyenv`, and system Python interpreters.
- Syncs automatically with Kate's active project and remembers your selection per project.
- Sets `VIRTUAL_ENV` inside Kate so newly opened terminal tabs and LSP servers (`ty`, `pyright`, `pylsp`) inherit the chosen environment.
- Includes one-click **Activate in embedded Terminal**, **Restart LSP server**, **Create `.venv` with `uv` / `venv`**, and custom interpreter picker.

---

## 8. Project TODO / FIXME / NOTE Tree (`kate-todo-tree`)

Fast project-wide comment tracker sidebar (`Alt+Shift+T`):

- Scans asynchronously with `rg` (`ripgrep`), with an automatic pure-C++ fallback when `rg` is not installed.
- Syncs with Kate's active project and refreshes automatically on file save.
- Filter pills (`All`, `TODO`, `FIXME`, `BUG`, `HACK`, `NOTE`), live text filter, **Group by File / Group by Tag**, and click-to-jump directly to `file:line:column`.

---

## 9. Signature Help & Python Multi-Import (`kate-signature-help`)

Brings VS Code's floating **Parameter Hints** card and seamless **Python multi-import completion** to Kate:

- **Floating Parameter Hints (`Ctrl+Shift+Space` or automatic on `(` / `,`):** renders the signature in monospace with the active parameter highlighted in bold blue, active parameter docstring parsed from LSP / Google / Sphinx / NumPy docstrings, function summary, overload switching (`Alt+↑` / `Alt+↓`), and non-intrusive positioning that stays visible across multi-line calls.
- **Python Multi-Import Auto-Completion:** automatically invokes completion on `from module import Foo, |` and multi-line `from module import (\n    Foo,\n    |)` without false triggers in lists or function calls.

---

## 10. Semantic & Structural Code Colors (`kate-semantic-colors`)

Brings VS Code-style semantic highlighting to Kate across dark and light themes:

- **LSP Semantic Tokens (Layer 1):** queries live `textDocument/semanticTokens/full` and server legend through the warm `kate-lsp-bridge` / `kate_tyruff.py` Unix socket (zero extra LSP processes), supporting token types (`class`, `interface`, `namespace`, `function`, `method`, `parameter`, `selfParameter`, `property`, `variable`, `enumMember`, `decorator`, `macro`, `typeParameter`, `lifetime`) and modifiers (`readonly`, `definition`, `async`, `static`, `deprecated`).
- **Fast Structural Fallback (Layer 2):** automatically highlights Python, JavaScript/TypeScript, Rust, C/C++, and Go even when no LSP semantic tokens are available.
- **Theme-Adaptive Palette & Overrides:** automatically derives high-contrast semantic colors from your active Kate editor theme, with optional custom overrides in `~/.config/kate/semantic-colors.json`.

Full details: [`kate-semantic-colors/README.md`](kate-semantic-colors/README.md).

---

## 11. Podman & Docker Containers Manager (`kate-containers`)

VS Code-style **Podman & Docker** sidebar (`Alt+Shift+D`) and bottom live log panel powered directly by the engine's Unix REST API socket (`$XDG_RUNTIME_DIR/podman/podman.sock`, `/run/podman/podman.sock`, or `/var/run/docker.sock`):

- **Real-Time Sidebar (`Alt+Shift+D`):**
  - **Containers** grouped by Compose project (`com.docker.compose.project` / `io.podman.compose.project`) with live status dots, published ports, quick filter, and automatic refresh via `/events`.
  - **Images**, **Volumes**, **Networks**, and **Pods** (Podman libpod API) with full lifecycle actions (Start, Stop, Restart, Pause, Unpause, Kill, Remove, Inspect JSON directly in Kate, Open published port in browser, **Open Shell** in Kate's embedded Terminal, and **Prune**).
- **Bottom Live Log Panel:** closable tabs per container or CLI task (`compose up/down/logs/build/pull`, `build`, `pull`, `push`) with full ANSI color support (16 / 256 / truecolor), timestamps toggle, reconnect, auto-scroll follow, line wrap, and in-log search.
- **Compose & Dockerfile Integration:** automatic discovery and per-project persistence of `compose.yaml` / `docker-compose.yml` files, plus right-click actions for `Dockerfile` / `Containerfile` (*Build image…*) and Compose projects (*Up / Down / Restart / Logs / Build*).
- **Settings Page (*Settings → Configure Kate → Containers*):** backend selector (`Auto`, `Podman`, `Docker`), custom socket path, connection test, auto-refresh, and log scrollback controls.

Full details: [`kate-containers/README.md`](kate-containers/README.md).

---

## 12. Custom Cursor — VS Code-Style Color & Blink (`kate-cursor`)

Replaces Kate's fixed monochrome text cursor with a smooth, customizable VS Code-style caret:

- **Custom Color & Presets:** pick any color via `QColorDialog` or 8 curated presets (*Amber Gold*, *Ayu Orange*, *VS Code Cyan*, *Emerald*, *Coral Red*, *Neon Violet*, *Hot Pink*, *Pure White*), or trigger **Custom Cursor: Choose Color…** anytime from Kate's Command Bar.
- **VS Code-Style Blink Animations:** `Smooth` (60 FPS sine fade), `Blink` (classic on/off), `Phase` (soft dip), `Expand` (vertical center pulse), and `Solid`, with adjustable cycle speed (`300–2200 ms`) and a typing-hold grace period so the caret stays solid while actively typing.
- **Shapes & Visual Polish:** `Line` (`1–6 px`), `Block` (translucent filled box, also used automatically in Overwrite mode), and `Underline`, plus optional **Smooth caret animation**, **Soft glow**, **Rounded ends**, full multi-cursor support, and a **live animated preview** inside *Settings → Configure Kate → Custom Cursor*.

Full details: [`kate-cursor/README.md`](kate-cursor/README.md).

---

## 13. Native PDF Viewer (`kate-pdf-viewer`)

Fast, native **PDF viewer tab** for Kate powered by `poppler-utils` (`pdfinfo`, `pdftoppm`, `pdftotext`) — zero Electron and zero QtWebEngine:

- **Automatic Tab Integration:** opening any `.pdf` in Kate (from File Explorer, Quick Open, or `kate file.pdf`) automatically opens a crisp native PDF viewer tab and closes the raw binary text buffer.
- **HiDPI Async Rendering & Continuous Scroll:** renders visible pages in a background thread pool with `devicePixelRatio` sharpness, LRU caching, `Fit Width` / `Fit Page` / preset zooms (`50%–300%`), `Ctrl+Wheel` zoom, rotation (`↺`/`↻ 90°`), and a collapsible **Thumbnails** sidebar.
- **Full-Text Search & Text Selection:** press `Ctrl+F` to search across all pages with highlight rectangles drawn directly over matching words, or drag across text and press `Ctrl+C` to copy.
- **Dark Reading Mode & Live Auto-Reload:** one-click soft dark page inversion for dark themes, plus automatic reload when the PDF changes on disk (great for LaTeX / Typst / Pandoc workflows).

Full details: [`kate-pdf-viewer/README.md`](kate-pdf-viewer/README.md).

---

## 14. Kate Welcome Dashboard (`kate-welcome`)

Modern, **100% local, zero-telemetry** Welcome Dashboard that replaces Kate's default Welcome page automatically when enabled (and restores Kate's original Welcome page immediately when disabled or unchecked in Settings):

- **Top Projects & Folders (Frecency + Pin ⭐):** automatically ranks your most used folders (default Top 5, configurable 3–10) with live async **Git branch & dirty count** badges; clicking any project opens it directly in **File Explorer** and syncs **Kate GitStudio**.
- **Local Coding Activity:** idle-aware timer (auto-pauses after 2 min) tracking **Today**, **Last 7 Days** (interactive bar chart), **Current Session**, and **Language Breakdown** — stored strictly on disk (`~/.config/kate-plugins/kate-welcome-stats.json`).
- **Quick Start, Recent Files & Scratchpad:** filterable recent files with MIME icons, **New Notebook (`.ipynb`)**, **Clone Git Repo…**, persistent auto-saved **Quick Notes**, saved Kate sessions, and live local **Kate Copilot** & **Containers** status pills (`Alt+Shift+H` to open anytime).

Full details: [`kate-welcome/README.md`](kate-welcome/README.md).

---

## 15. SQLite Viewer (`kate-sqlite-viewer`)

Fast, native **SQLite3 database viewer and SQL console tab** powered by `Qt6::Sql` (`QSQLITE`) — zero external CLI tools and zero WebEngine:

- **Automatic Tab Integration:** opening any `.sqlite`, `.sqlite3`, `.db`, `.s3db`, or `.sl3` database (verified by SQLite magic header) opens a native **SQLite Viewer** tab and closes the raw binary buffer.
- **Schema Explorer & Data Grid:** sidebar tree of Tables (with exact row counts and expandable column types/`PK` badges), Views, Indexes, and Triggers; server-side paginated & sortable data table (`50`–`1000` rows/page), cross-column filter, JSON/BLOB **Cell Inspector**, and **CSV / JSON export**.
- **SQL Console & Safe Read-Only Default:** `KSyntaxHighlighting` SQL editor (`Ctrl+Enter` to run) synced with your active editor theme, query history, execution timer, Read-Only / Read-Write toggle, Structure & DDL viewer, and live file auto-reload.

Full details: [`kate-sqlite-viewer/README.md`](kate-sqlite-viewer/README.md).

---

## 16. Color Themes, Window Schemes & Aurora Icons (`themes/`, `color-schemes/`, `icons/`)

Complete dark & light visual suite for Kate:

- **Kintsugi Basalt (Original Dark)**: bespoke mineral palette built from scratch — paired editor syntax theme (`themes/KintsugiBasalt.theme`) + full Kate window color scheme (`color-schemes/KintsugiBasalt.colors`) featuring honed volcanic basalt (`#161614`), warm limestone text (`#e6e2d8`), oxidized verdigris accent & functions (`#4db8a3` / `#58c9b5`), kiln-fired terracotta keywords (`#e58267`), brushed kintsugi gold types (`#dfb468`), and botanical sage strings (`#9fc478`).
- **Aurora Obsidian (Dark)**: paired editor syntax theme (`themes/AuroraObsidian.theme`) + full Kate window color scheme (`color-schemes/AuroraObsidian.colors`) with deep obsidian canvas (`#0f131a`), cobalt selection (`#233b63`), and jewel Aurora syntax highlights.
- **Aurora Daylight (Light)**: paired alabaster light syntax theme (`themes/AuroraDaylight.theme`) + light Kate window color scheme (`color-schemes/AuroraDaylight.colors`).
- **Monokai Pro & Cobalt2**: classic syntax themes (`themes/MonokaiPro.theme`, `themes/Cobalt2.theme`).
- **Aurora Icons**: dark & light duotone XDG icon packs (`icons/AuroraIcons/`, `icons/AuroraIconsLight/`).

---

## 17. VS Code Keybindings (`kate-vscode-keybindings`)

Optional plugin that brings the usual **VS Code editor shortcuts** to Kate without touching shared KTextEditor/Konsole configuration. It is **disabled by default** and **not part of the default `./install.sh`**; install it explicitly with `./install.sh --only kate-vscode-keybindings`.

- `Shift+Alt+↑/↓` duplicate line · `Alt+↑/↓` move line · `Ctrl+Shift+K` delete line · `Ctrl+L` select line
- `Ctrl+/` / `Ctrl+8` line comment · `Ctrl+7` / `Shift+Alt+A` block comment · `Ctrl+J` / `Ctrl+Shift+L` multicursor
- `F12`, `Shift+F12`, `F2`, `Shift+Alt+F` LSP definition / references / rename / format · `Ctrl+P` quick open · `Ctrl+Shift+P` command palette
- Terminal: `Ctrl+C` copies only with a selection (otherwise interrupts), `Ctrl+V` pastes
- Line and comment shortcuts also work inside `kate-ipynb-preview` notebook cells.

Full shortcut table and limitations: [`kate-vscode-keybindings/README.md`](kate-vscode-keybindings/README.md). Enable it in **Settings → Configure Kate → Plugins → VS Code personal keybindings**.

---

## Requirements

- **CMake** `>= 3.20`
- **C++20 compiler** (`g++` or `clang++`)
- **extra-cmake-modules** (`ECM >= 6.0`)
- **Qt 6** (`Core`, `Gui`, `Widgets`, `Network`, `Test`)
- **KDE Frameworks 6** development libraries:
  - `KF6CoreAddons`
  - `KF6I18n`
  - `KF6SyntaxHighlighting`
  - `KF6TextEditor`
  - `KF6WidgetsAddons`
  - `KF6XmlGui` *(required for `kate-copilot`)*
- **Python 3** *(required only for executing code cells in `kate-ipynb-preview`; `ipykernel` + `jupyter_client` optional)*

### Install Build Dependencies

**Fedora:**
```sh
sudo dnf install cmake gcc-c++ extra-cmake-modules qt6-qtbase-devel \
  kf6-kcoreaddons-devel kf6-ki18n-devel kf6-ksyntaxhighlighting-devel \
  kf6-ktexteditor-devel kf6-kwidgetsaddons-devel kf6-kxmlgui-devel
```

**Arch Linux:**
```sh
sudo pacman -S cmake base-devel extra-cmake-modules qt6-base \
  kcoreaddons ki18n syntax-highlighting ktexteditor kwidgetsaddons kxmlgui
```

**Ubuntu / Debian:**
```sh
sudo apt install cmake g++ extra-cmake-modules qt6-base-dev \
  libkf6coreaddons-dev libkf6i18n-dev libkf6syntaxhighlighting-dev \
  libkf6texteditor-dev libkf6widgetsaddons-dev libkf6xmlgui-dev
```

**openSUSE Tumbleweed:**
```sh
sudo zypper install cmake gcc-c++ extra-cmake-modules qt6-base-devel \
  kf6-kcoreaddons-devel kf6-ki18n-devel kf6-ksyntaxhighlighting-devel \
  kf6-ktexteditor-devel kf6-kwidgetsaddons-devel kf6-kxmlgui-devel
```

---

## Quick Install (Everything)

Clone the repository:
```sh
git clone https://github.com/amadeuscam/kate-plugins.git
cd kate-plugins
chmod +x install.sh
```

**Option 1 — User-local install (recommended, no `sudo` required):**
```sh
./install.sh
```
Builds and runs all unit/integration tests, installs `.so` plugins into `~/.local/lib64/plugins/kf6/ktexteditor` (or `~/.local/lib/plugins/kf6/ktexteditor`), configures `QT_PLUGIN_PATH` via `~/.config/environment.d/qt-local-plugins.conf` and `systemctl --user`, installs the `kate-copilot` Python backend into `~/.local/share/kate-copilot/backend/`, installs all syntax themes (`KintsugiBasalt`, `AuroraObsidian`, `AuroraDaylight`, `MonokaiPro`, `Cobalt2`) into `~/.local/share/org.kde.syntax-highlighting/themes/`, window color schemes into `~/.local/share/color-schemes/`, and Aurora icon packs into `~/.local/share/icons/`.

**Option 2 — System-wide install (no `QT_PLUGIN_PATH` needed):**
```sh
./install.sh --system
```

**Run build & tests only (without installing):**
```sh
./install.sh --test-only
```

---

## Installing Plugins or Themes Separately

### Option A — Using `./install.sh --only`

Install only the specific plugin(s) or theme you want (combine with `--user`, `--system`, `--test-only`, or `--no-tests`):

```sh
# Only the Jupyter Notebook plugin
./install.sh --only kate-ipynb-preview

# Only the Markdown Preview plugin
./install.sh --only kate-markdown-preview

# Optional VS Code keybindings (together with the notebook plugin)
./install.sh --only kate-vscode-keybindings,kate-ipynb-preview

# Only Git Blame or Inline Diagnostics
./install.sh --only kate-git-blame
./install.sh --only kate-inline-diagnostics

# Only Kate Copilot (plugin + Python backend + icon)
./install.sh --only kate-copilot

# Only File Explorer, Python Environment Selector, TODO Tree, Signature Help, Semantic Colors, or Containers (Docker/Podman)
./install.sh --only kate-file-explorer
./install.sh --only kate-python-env
./install.sh --only kate-todo-tree
./install.sh --only kate-signature-help
./install.sh --only kate-semantic-colors
./install.sh --only kate-containers

# Only themes & window color schemes (Aurora Obsidian/Daylight, Monokai Pro, Cobalt2)
./install.sh --only themes

# Only Aurora icon packs
./install.sh --only icons

# Multiple components at once (system-wide)
./install.sh --system --only kate-ipynb-preview,kate-markdown-preview,theme
```

### Option B — Manual Build & Install per Component

**1. Any single plugin (system-wide):**
```sh
# <plugin-dir> = kate-ipynb-preview | kate-markdown-preview | kate-git-blame | kate-inline-diagnostics
cd <plugin-dir>
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure

PLUGIN_DIR="$(qtpaths6 --plugin-dir)/kf6/ktexteditor"
sudo mkdir -p "$PLUGIN_DIR"
sudo install -m 755 "$(find build -name '*.so' | head -n1)" "$PLUGIN_DIR/"
```

**2. Any single plugin (user-local without `sudo`):**
```sh
cd <plugin-dir>
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
mkdir -p ~/.local/lib64/plugins/kf6/ktexteditor
install -m 755 "$(find build -name '*.so' | head -n1)" ~/.local/lib64/plugins/kf6/ktexteditor/

mkdir -p ~/.config/environment.d
echo "QT_PLUGIN_PATH=$HOME/.local/lib64/plugins:$(qtpaths6 --plugin-dir)" > ~/.config/environment.d/qt-local-plugins.conf
systemctl --user set-environment "QT_PLUGIN_PATH=$HOME/.local/lib64/plugins:$(qtpaths6 --plugin-dir)"
```

**3. Only the themes, window color schemes, or icons:**
```sh
# Syntax themes (AuroraObsidian, AuroraDaylight, MonokaiPro, Cobalt2)
mkdir -p ~/.local/share/org.kde.syntax-highlighting/themes
cp themes/*.theme ~/.local/share/org.kde.syntax-highlighting/themes/

# Window color schemes (AuroraObsidian, AuroraDaylight)
mkdir -p ~/.local/share/color-schemes
cp color-schemes/*.colors ~/.local/share/color-schemes/

# Aurora icon packs
mkdir -p ~/.local/share/icons
cp -a icons/* ~/.local/share/icons/
```

---

## Enabling Plugins & Themes in Kate

1. **Restart Kate** completely so it picks up newly installed plugins and `QT_PLUGIN_PATH`.
2. Go to **Settings → Configure Kate → Plugins** and check:
   - **Jupyter Notebook Preview**
   - **Markdown Preview**
   - **Kate GitStudio** *(optional: uncheck Kate's built-in Git Blame to avoid duplicate inline hints)*
   - **Inline LSP Diagnostics** *(recommended alongside **LSP Client**)*
   - **Kate Copilot**
   - **File Explorer (VS Code)**
   - **Python Environment Selector**
   - **TODO Tree**
   - **Signature Help & Multi-Import**
   - **Semantic Colors (VS Code Style)**
   - **Containers (Podman / Docker)**
   - **Custom Cursor (VS Code Style)**
   - **PDF Viewer**
   - **Kate Welcome Dashboard** *(replaces Kate's default Welcome page automatically when enabled)*
   - **SQLite Viewer** *(auto-opens `.sqlite` / `.sqlite3` / `.db` files as a native database tab)*
   - **VS Code personal keybindings** *(optional, disabled by default)*
3. Activate your preferred theme:
   - **Editor syntax theme:** **Settings → Editor Color Theme → Aurora Obsidian / Aurora Daylight / Monokai Pro / Cobalt2**
   - **Window UI theme:** **Settings → Window Color Scheme → Aurora Obsidian / Aurora Daylight**

> **Note about Kate sessions:** Kate stores enabled plugins **per session**. If you open a folder in a new anonymous session or switch sessions, make sure the plugins are checked in that session's **Settings → Configure Kate → Plugins** dialog.

---

## Troubleshooting

- **Plugins do not show up in Settings → Configure Kate → Plugins**:
  - Verify `QT_PLUGIN_PATH` includes `~/.local/lib64/plugins` (`systemctl --user show-environment | grep QT_PLUGIN_PATH`) or install system-wide with `./install.sh --system`.
  - Close all running Kate windows (`kate`) and launch Kate again so it inherits the updated environment.
- **Jupyter Notebook `.venv` packages (`pandas`, `matplotlib`, `ipykernel`) not found**:
  - Click the Python button in the notebook toolbar (`python3`) and select `<your-project>/.venv/bin/python` (do not resolve the symlink to `/usr/bin/python`).

---

## License

[LGPL-2.0-or-later](LICENSE)
