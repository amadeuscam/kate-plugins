# Kate 6 Plugins & Themes Pack (`kate-plugins`)

> **Native C++ / Qt 6 / KDE Frameworks 6 plugins and themes for the KDE Kate text editor** — including an interactive **Jupyter Notebook (`.ipynb`) editor & Python runner**, **live Markdown renderer**, **inline Git Blame**, **inline LSP diagnostics**, **AI Copilot (`kate-copilot`) with Ghost Text, Chat, and Inline Edit**, and the **Aurora Obsidian / Aurora Daylight / Monokai Pro / Cobalt2** themes, window color schemes, and icons.

Tested on **Kate 26.12.0**, **KDE Frameworks 6.33**, and **Qt 6.12** (Linux / Wayland & X11).

---

## Table of Contents

- [Overview](#overview)
- [1. Jupyter Notebook Editor & Runner (`kate-ipynb-preview`)](#1-jupyter-notebook-editor--runner-kate-ipynb-preview)
- [2. Live Markdown Preview (`kate-markdown-preview`)](#2-live-markdown-preview-kate-markdown-preview)
- [3. Inline Git Blame (`kate-git-blame`)](#3-inline-git-blame-kate-git-blame)
- [4. Inline LSP Diagnostics (`kate-inline-diagnostics`)](#4-inline-lsp-diagnostics-kate-inline-diagnostics)
- [5. Cobalt2 Color Theme (`themes/Cobalt2.theme`)](#5-cobalt2-color-theme-themescobalt2theme)
- [6. VS Code Keybindings (`kate-vscode-keybindings`)](#6-vs-code-keybindings-kate-vscode-keybindings)
- [Requirements](#requirements)
- [Quick Install (Everything)](#quick-install-everything)
- [Installing Plugins or Theme Separately](#installing-plugins-or-theme-separately)
- [Enabling Plugins & Theme in Kate](#enabling-plugins--theme-in-kate)
- [Troubleshooting](#troubleshooting)
- [License](#license)

---

## Overview

| Component | Type | What it adds to Kate | Dependencies |
|---|---|---|---|
| `kate-ipynb-preview` | `KTextEditor::Plugin` | Full VS Code-style `.ipynb` editor, Python runner (`ipykernel` or built-in), autocomplete, plots & pandas tables | Qt 6, KF6, Python 3 (`ipykernel` optional) |
| `kate-markdown-preview` | `KTextEditor::Plugin` | Live GFM Markdown preview with Kate syntax highlighting & scroll sync | Qt 6, KF6 (no WebEngine needed) |
| `kate-git-blame` | `KTextEditor::Plugin` | Inline Git blame annotation on current line + hover commit card | Qt 6, KF6, `git` |
| `kate-inline-diagnostics` | `KTextEditor::Plugin` | Inline LSP error/warning annotations + hover card | Qt 6, KF6 |
| `kate-vscode-keybindings` | `KTextEditor::Plugin` | *Optional.* VS Code shortcuts (duplicate/move/delete line, multicursor, comments, LSP, quick open…) mapped to native Kate actions, also in notebook cells | Qt 6, KF6 |
| `kate-copilot` | `KTextEditor::Plugin` + Python backend | Inline Ghost Text, context-aware Chat (with Diff Approval & Agent mode), Inline Edit (`Ctrl+Alt+I`), Aurora sidebar icons, and Terminal `+`/split buttons | Qt 6 (`Network`), KF6 (`XmlGui`), Python 3 |
| `themes/` (`AuroraObsidian`, `AuroraDaylight`, `MonokaiPro`, `Cobalt2`) | `KSyntaxHighlighting` Themes | Dark & light syntax color themes for Kate | None (JSON `.theme`) |
| `color-schemes/` (`AuroraObsidian`, `AuroraDaylight`) | KDE/Kate Window Color Schemes | Full Kate UI chrome themes (sidebars, tabs, trees, toolbars) matching Aurora Obsidian & Aurora Daylight | None (`.colors`) |
| `icons/` (`AuroraIcons`, `AuroraIconsLight`) | XDG Icon Themes | Modern duotone Aurora icon packs for Kate & KDE (inherits Breeze) | None (SVG) |

---

## 1. Jupyter Notebook Editor & Runner (`kate-ipynb-preview`)

Turns Kate into a fast, native **Jupyter Notebook (`.ipynb`) IDE** without Electron or QtWebEngine overhead:

- **Visual Notebook by Default**: opening any `.ipynb` file automatically opens a VS Code-style cell-card tab while hiding the raw JSON tab (click **`{ } JSON`** anytime to inspect/edit raw JSON, or **`Visual Notebook`** to switch back).
- **Hybrid Python Execution Engine**:
  - **Real `ipykernel` + `jupyter_client`** automatically used when installed in your active `.venv` / Python environment — full support for IPython `%magics` (`%pwd`, `%timeit`, `%matplotlib`), `!shell` commands, Jedi completion, and rich `_repr_*_` outputs.
  - **Built-in zero-dependency Python runner** (`ast` + `exec`/`eval` + `contextlib`) fallback when `ipykernel` is not installed, keeping persistent variables across cells and capturing `stdout`, `stderr`, tracebacks, and `matplotlib` figures.
  - Auto-detects `.venv` / `venv` next to your notebook, or lets you pick any Python interpreter from the toolbar.
- **Per-Cell Status & Controls**:
  - Visual run button states: neutral `▶`, running `●`, green **`✓ <duration>`**, red **`✗ <duration>`**, and amber **`• mod`** when edited after execution.
  - Inline code editing with Kate's `KSyntaxHighlighting` and auto-expanding multi-line height.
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
- **Theme-synchronized**: automatically adapts background, headings, inline code pills, blockquotes, links, and tables to **Cobalt2**, **Tokyo Night**, **Breeze Dark/Light**, or any Kate theme.
- **Bidirectional scroll sync**, **Pin** (keep a Markdown doc open while editing code), **Zoom**, clickable local `.md` links, and **HTML export**.

---

## 3. Inline Git Blame (`kate-git-blame`)

Lightweight native Git blame plugin for Kate 6:

- Displays commit author, date/time, and commit summary inline at the end of the active cursor line for Git-tracked files.
- Shows uncommitted/edited lines as **Sin confirmar** even before saving.
- Hovering over the annotation opens a detailed card with the full commit hash, author email, timestamp, and initials avatar (100% local, zero external requests).

---

## 4. Inline LSP Diagnostics (`kate-inline-diagnostics`)

Displays compiler and linter diagnostics directly inline at the end of lines using Kate's native diagnostics model (e.g., from **LSP Client** / `rust-analyzer`, `clangd`, `pyright`):

- Prioritizes errors when multiple diagnostics share a line and indicates remaining count.
- Hover popup card displays full untruncated messages for every diagnostic on that line.
- Automatically clears stale hints as you type and refreshes when new diagnostics arrive.

---

## 5. Kate Copilot — AI Ghost Text, Chat & Inline Edit (`kate-copilot`)

Native C++ / KF6 AI assistant plugin with a zero-dependency local Python backend supporting **GitHub Copilot (LSP + CLI)**, **Ollama / llama.cpp**, **OpenAI / compatible**, **Google Gemini**, and **Anthropic Claude**:

- **Ghost Text Inline Completions**: automatic suggestions with floating multiline preview (`Tab` accept all, `Ctrl+→` accept word, `Alt+]`/`Alt+[` cycle candidates, `Esc` dismiss, `Alt+\` trigger).
- **Inline Edit (`Ctrl+Alt+I`)**: floating editor panel anchored to your selection or cursor (Wayland & X11 compatible) with quick chips (*Corregir*, *Refactorizar*, *Optimizar*, *Documentar*), live color-coded unified diff preview (`+`/`-`), and single-undo `Ctrl+Enter` apply.
- **Selection-Aware Chat Panel**: live selection chip with **Pin** support, context badges on every message, `[✓ Revisar y aplicar]` diff approval dialog on code blocks, optional **Agente (editar)** mode for direct workspace edits via Copilot CLI, and editor right-click **Kate Copilot** submenu.
- **Kate UI Polish**: modern duotone Aurora SVG icons for Kate's sidebars (configurable) and always-visible `+` / vertical split / horizontal split buttons on Kate's Terminal tab bar.

Full details: [`kate-copilot/README.md`](kate-copilot/README.md).

---

## 6. Color Themes, Window Schemes & Aurora Icons (`themes/`, `color-schemes/`, `icons/`)

Complete dark & light visual suite for Kate:

- **Aurora Obsidian (Dark)**: paired editor syntax theme (`themes/AuroraObsidian.theme`) + full Kate window color scheme (`color-schemes/AuroraObsidian.colors`) with deep obsidian canvas (`#0f131a`), cobalt selection (`#233b63`), and jewel Aurora syntax highlights.
- **Aurora Daylight (Light)**: paired alabaster light syntax theme (`themes/AuroraDaylight.theme`) + light Kate window color scheme (`color-schemes/AuroraDaylight.colors`).
- **Monokai Pro & Cobalt2**: classic syntax themes (`themes/MonokaiPro.theme`, `themes/Cobalt2.theme`).
- **Aurora Icons**: dark & light duotone XDG icon packs (`icons/AuroraIcons/`, `icons/AuroraIconsLight/`).

---

## 7. VS Code Keybindings (`kate-vscode-keybindings`)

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
Builds and runs all unit/integration tests, installs `.so` plugins into `~/.local/lib64/plugins/kf6/ktexteditor` (or `~/.local/lib/plugins/kf6/ktexteditor`), configures `QT_PLUGIN_PATH` via `~/.config/environment.d/qt-local-plugins.conf` and `systemctl --user`, installs the `kate-copilot` Python backend into `~/.local/share/kate-copilot/backend/`, installs all syntax themes (`AuroraObsidian`, `AuroraDaylight`, `MonokaiPro`, `Cobalt2`) into `~/.local/share/org.kde.syntax-highlighting/themes/`, window color schemes into `~/.local/share/color-schemes/`, and Aurora icon packs into `~/.local/share/icons/`.

**Option 2 — System-wide install (no `QT_PLUGIN_PATH` needed):**
```sh
./install.sh --system
```

**Run build & tests only (without installing):**
```sh
./install.sh --test-only
```

---

## Installing Plugins or Theme Separately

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

**3. Only the Cobalt2 theme:**
```sh
mkdir -p ~/.local/share/org.kde.syntax-highlighting/themes
cp themes/Cobalt2.theme ~/.local/share/org.kde.syntax-highlighting/themes/
```

---

## Enabling Plugins & Theme in Kate

1. **Restart Kate** completely so it picks up newly installed plugins and `QT_PLUGIN_PATH`.
2. Go to **Settings → Configure Kate → Plugins** and check:
   - **Jupyter Notebook Preview**
   - **Markdown Preview**
   - **Git Blame por linea** *(optional: uncheck Kate's built-in Git Blame to avoid duplicate inline hints)*
   - **Diagnosticos en linea** *(recommended alongside **LSP Client**)*
   - **Kate Copilot**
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
