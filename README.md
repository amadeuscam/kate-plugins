# Custom Plugins & Theme Pack for Kate 6

A collection of native **Qt 6 / KDE Frameworks 6** plugins and themes for the **Kate** text editor (tested on Kate 26.12.0 / KF 6.33 / Qt 6.12).

## Included

### 1. `kate-ipynb-preview` — Interactive Jupyter Notebook Editor & Runner
- Opens `.ipynb` files directly in a **VS Code-style visual notebook tab** (automatically hiding the underlying raw JSON tab, with `{ } JSON` toggle and `*` unsaved indicator).
- **Live Python execution** via hybrid kernel worker:
  - Uses real **`ipykernel` + `jupyter_client`** automatically when available in your `.venv` / Python environment (supporting IPython `%magics`, `!commands`, Jedi completion, and inline figures).
  - Seamlessly falls back to a built-in zero-dependency Python runner (`ast` + `exec`/`eval`) when `ipykernel` is not installed.
  - Run individual cells (`▶` / `Ctrl+Enter`), run and advance (`Shift+Enter`), `Run All`, `Stop` (`SIGINT`), `Restart`, `Clear Outputs`.
  - Visual per-cell execution status & duration badges (`✓ 120ms`, `✗`, `• mod` when edited).
  - Preserves variables across cells, evaluates trailing expressions (`Out[n]:`), captures `stdout`/`stderr` & tracebacks with ANSI color decoding, renders `matplotlib` figures (`PNG`/`JPEG`/`SVG`/`WEBP`), HTML tables (pandas DataFrames), and `%%bash` cells.
  - Auto-detects `.venv` / `venv` next to the notebook or lets you pick any Python interpreter.
- **Python Autocomplete**: live `ipykernel`/Jedi or `dir()` introspection on active objects/modules (`df.`, `pd.`) + builtins, keywords, and notebook identifiers (`Ctrl+Space` or automatic).
- **Theme-aware** (adapts to Cobalt2, Tokyo Night, Breeze Light/Dark, etc.) and supports HTML export.

### 2. `kate-markdown-preview` — Live Markdown Renderer
- Native `KTextEditor::Plugin` using Qt's `md4c` parser (`QTextDocument::MarkdownDialectGitHub`) + `KSyntaxHighlighting` for fenced code blocks (`Rust`, `C++`, `Python`, `Bash`, etc.).
- Floating **`Preview Markdown`** toggle button in Markdown files (no permanent clutter on the right sidebar for non-Markdown files).
- Bidirectional scroll sync, `Pin` mode, zoom, clickable links & local `.md` navigation, and HTML export.

### 3. `kate-git-blame` — Inline Git Blame
- Displays author, date/time, and commit title inline at the end of the active cursor line for Git-tracked files (including `Uncommitted` / `Sin confirmar` for edited lines).
- Hover popup card with full commit hash, author email, timestamp, and initials avatar.

### 4. `kate-inline-diagnostics` — Inline LSP Diagnostics
- Displays errors and warnings inline at the end of lines using Kate's native diagnostics model (e.g., from LSP Client / `rust-analyzer`).
- Hover popup card showing the full diagnostic text and all diagnostics on that line.

### 5. `themes/Cobalt2.theme`
- Wes Bos **Cobalt2** color scheme ported to `KSyntaxHighlighting` (`#193549` background, `#FFC600` functions, `#FF9D00` keywords, `#A5FF90` strings, `#0088FF` comments, plus custom Markdown styles).

---

## Requirements

- CMake `>= 3.20`, C++20 compiler (`g++` or `clang++`)
- `extra-cmake-modules` (ECM `>= 6.0`)
- Qt 6 (`Core`, `Gui`, `Widgets`, `Test`)
- KDE Frameworks 6 development packages:
  - `KF6CoreAddons`
  - `KF6I18n`
  - `KF6SyntaxHighlighting`
  - `KF6TextEditor`
  - `KF6WidgetsAddons`
- Python 3 (for executing Jupyter Notebook cells in `kate-ipynb-preview`)

### Installing dependencies

**Fedora:**
```sh
sudo dnf install cmake gcc-c++ extra-cmake-modules qt6-qtbase-devel \
  kf6-kcoreaddons-devel kf6-ki18n-devel kf6-ksyntaxhighlighting-devel \
  kf6-ktexteditor-devel kf6-kwidgetsaddons-devel
```

**Arch Linux:**
```sh
sudo pacman -S cmake base-devel extra-cmake-modules qt6-base \
  kcoreaddons ki18n syntax-highlighting ktexteditor kwidgetsaddons
```

**Ubuntu / Debian:**
```sh
sudo apt install cmake g++ extra-cmake-modules qt6-base-dev \
  libkf6coreaddons-dev libkf6i18n-dev libkf6syntaxhighlighting-dev \
  libkf6texteditor-dev libkf6widgetsaddons-dev
```

---

## Quick Install (All Plugins + Cobalt2 Theme)

**User-local install (recommended, no `sudo` required):**
```sh
chmod +x install.sh
./install.sh
```
This builds & tests all 4 plugins, installs `.so` modules to `~/.local/lib64/plugins/kf6/ktexteditor` (or `~/.local/lib/plugins/kf6/ktexteditor`), configures `QT_PLUGIN_PATH` in `~/.config/environment.d/qt-local-plugins.conf`, and installs `Cobalt2.theme` to `~/.local/share/org.kde.syntax-highlighting/themes/`.

**System-wide install (no `QT_PLUGIN_PATH` needed):**
```sh
./install.sh --system
```

**Build & run tests only:**
```sh
./install.sh --test-only
```

---

## Installing Plugins or Theme Separately

### Option A — Using `./install.sh --only`

Install only the component(s) you want (combine with `--user`, `--system`, or `--test-only`):

```sh
# Only the Jupyter Notebook plugin
./install.sh --only kate-ipynb-preview

# Only the Markdown Preview plugin
./install.sh --only kate-markdown-preview

# Only Git Blame or Inline Diagnostics
./install.sh --only kate-git-blame
./install.sh --only kate-inline-diagnostics

# Only the Cobalt2 color theme
./install.sh --only theme

# Multiple components at once (system-wide)
./install.sh --system --only kate-ipynb-preview,kate-markdown-preview,theme
```

### Option B — Manual Build per Component

**1. Any single plugin (system-wide install):**
```sh
# Replace <plugin-dir> with:
#   kate-ipynb-preview | kate-markdown-preview | kate-git-blame | kate-inline-diagnostics
cd <plugin-dir>
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure

# Install .so into Qt6/Kate's plugin directory
PLUGIN_DIR="$(qtpaths6 --plugin-dir)/kf6/ktexteditor"
sudo mkdir -p "$PLUGIN_DIR"
sudo install -m 755 "$(find build -name '*.so' | head -n1)" "$PLUGIN_DIR/"
```

**2. Any single plugin (user-local install without `sudo`):**
```sh
cd <plugin-dir>
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
mkdir -p ~/.local/lib64/plugins/kf6/ktexteditor
install -m 755 "$(find build -name '*.so' | head -n1)" ~/.local/lib64/plugins/kf6/ktexteditor/

# Ensure Qt/Kate discovers ~/.local plugins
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

## Enabling in Kate

1. Restart Kate so it picks up the installed plugins.
2. Open **Settings → Configure Kate → Plugins** and enable:
   - **Jupyter Notebook Preview**
   - **Markdown Preview**
   - **Git Blame por linea** *(disable Kate's built-in Git Blame if you want to avoid duplicate inline hints)*
   - **Diagnosticos en linea** *(alongside **LSP Client**)*
3. Select **Cobalt2** in **Settings → Configure Kate → Color Themes**.

## License

[LGPL-2.0-or-later](LICENSE)
