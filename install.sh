#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="user"
RUN_TESTS=1
SELECTED=()

ALL_PLUGINS=(
    "kate-git-blame"
    "kate-inline-diagnostics"
    "kate-markdown-preview"
    "kate-ipynb-preview"
    "kate-copilot"
    "kate-file-explorer"
    "kate-python-env"
    "kate-todo-tree"
    "kate-signature-help"
    "kate-semantic-colors"
    "kate-containers"
    "kate-cursor"
    "kate-pdf-viewer"
    "kate-welcome"
    "kate-sqlite-viewer"
)

while [[ $# -gt 0 ]]; do
    case "$1" in
        --system) MODE="system" ;;
        --user) MODE="user" ;;
        --no-tests) RUN_TESTS=0 ;;
        --test-only) MODE="test-only" ;;
        --only)
            shift
            if [[ $# -eq 0 ]]; then
                echo "Missing value for --only" >&2
                exit 1
            fi
            IFS=',' read -ra parts <<< "$1"
            for item in "${parts[@]}"; do
                [[ -n "$item" ]] && SELECTED+=("$item")
            done
            ;;
        -h|--help)
            cat <<'EOF'
Usage: ./install.sh [OPTIONS]

Options:
  --user            Install plugins to ~/.local and configure QT_PLUGIN_PATH (default, no sudo)
  --system          Install plugins system-wide into $(qtpaths6 --plugin-dir)/kf6/ktexteditor (uses sudo)
  --only <items>    Comma-separated components to build/install:
                    kate-copilot, kate-file-explorer, kate-python-env, kate-todo-tree,
                    kate-signature-help, kate-semantic-colors, kate-containers, kate-cursor,
                    kate-pdf-viewer, kate-welcome, kate-sqlite-viewer, kate-ipynb-preview, kate-markdown-preview, kate-git-blame,
                    kate-inline-diagnostics, kate-vscode-keybindings, themes, color-schemes, icons
                    (can be passed multiple times)
  --test-only       Build and run unit/integration tests without installing
  --no-tests        Skip ctest / unittest verification
EOF
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
    esac
    shift
done

JOBS="$(nproc 2>/dev/null || echo 4)"
PLUGINS=()
INSTALL_THEMES=0
INSTALL_COLOR_SCHEMES=0
INSTALL_ICONS=0

if [[ ${#SELECTED[@]} -eq 0 ]]; then
    PLUGINS=("${ALL_PLUGINS[@]}")
    INSTALL_THEMES=1
    INSTALL_COLOR_SCHEMES=1
    INSTALL_ICONS=1
else
    for item in "${SELECTED[@]}"; do
        case "$item" in
            theme|themes|cobalt2|Cobalt2|aurora|Aurora|kintsugi|Kintsugi)
                INSTALL_THEMES=1
                INSTALL_COLOR_SCHEMES=1
                ;;
            color-schemes|colors)
                INSTALL_COLOR_SCHEMES=1
                ;;
            icons|aurora-icons)
                INSTALL_ICONS=1
                ;;
            kate-git-blame|kate-inline-diagnostics|kate-markdown-preview|kate-ipynb-preview|kate-vscode-keybindings|kate-copilot|kate-file-explorer|kate-python-env|kate-todo-tree|kate-signature-help|kate-semantic-colors|kate-containers|kate-cursor|kate-pdf-viewer|kate-welcome|kate-sqlite-viewer)
                PLUGINS+=("$item")
                ;;
            *)
                echo "Unknown component in --only: $item" >&2
                echo "Valid components: kate-copilot, kate-file-explorer, kate-python-env, kate-todo-tree, kate-signature-help, kate-semantic-colors, kate-containers, kate-cursor, kate-pdf-viewer, kate-welcome, kate-sqlite-viewer, kate-ipynb-preview, kate-markdown-preview, kate-git-blame, kate-inline-diagnostics, kate-vscode-keybindings, themes, color-schemes, icons" >&2
                exit 1
                ;;
        esac
    done
fi

SYS_QT_PLUGIN_DIR="$(qtpaths6 --plugin-dir 2>/dev/null || echo /usr/lib64/qt6/plugins)"

if [[ "$MODE" == "user" ]]; then
    if [[ "$SYS_QT_PLUGIN_DIR" == */lib64/* ]]; then
        LOCAL_PLUGIN_ROOT="$HOME/.local/lib64/plugins"
    else
        LOCAL_PLUGIN_ROOT="$HOME/.local/lib/plugins"
    fi
    TARGET_KTE_DIR="$LOCAL_PLUGIN_ROOT/kf6/ktexteditor"
    DATA_ROOT="$HOME/.local/share"
else
    LOCAL_PLUGIN_ROOT=""
    TARGET_KTE_DIR="$SYS_QT_PLUGIN_DIR/kf6/ktexteditor"
    DATA_ROOT="/usr/share"
fi

BUILT_SOS=()
HAS_COPILOT=0
HAS_SIGHELP=0
HAS_CONTAINERS=0

for plugin in "${PLUGINS[@]}"; do
    echo "==> Building $plugin..."
    SRC="$ROOT_DIR/$plugin"
    BLD="$SRC/build"
    cmake -S "$SRC" -B "$BLD" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BLD" -j"$JOBS"

    if [[ "$plugin" == "kate-copilot" ]]; then
        HAS_COPILOT=1
    elif [[ "$plugin" == "kate-signature-help" || "$plugin" == "kate-semantic-colors" ]]; then
        HAS_SIGHELP=1
    elif [[ "$plugin" == "kate-containers" ]]; then
        HAS_CONTAINERS=1
    fi

    if [[ "$RUN_TESTS" -eq 1 ]]; then
        if [[ -f "$BLD/CTestTestfile.cmake" ]]; then
            echo "==> Testing $plugin (ctest)..."
            QT_QPA_PLATFORM=offscreen ctest --test-dir "$BLD" --output-on-failure
        fi
        if [[ -d "$SRC/backend/tests" ]]; then
            echo "==> Testing $plugin backend (python unittest)..."
            python3 -m unittest discover -s "$SRC/backend/tests" -v
        fi
    fi

    while IFS= read -r -d '' so; do
        BUILT_SOS+=("$so")
    done < <(find "$BLD" -maxdepth 4 -name '*.so' -print0)
done

if [[ "$MODE" == "test-only" ]]; then
    echo "All builds and tests succeeded."
    exit 0
fi

if [[ ${#BUILT_SOS[@]} -gt 0 ]]; then
    echo "==> Installing plugins into $TARGET_KTE_DIR..."
    if [[ "$MODE" == "user" ]]; then
        mkdir -p "$TARGET_KTE_DIR"
        for so in "${BUILT_SOS[@]}"; do
            DEST_SO="$TARGET_KTE_DIR/$(basename "$so")"
            install -m 755 "$so" "$DEST_SO"
            if command -v strip >/dev/null 2>&1; then
                strip --strip-unneeded "$DEST_SO" 2>/dev/null || true
            fi
        done

        mkdir -p "$HOME/.config/environment.d"
        cat > "$HOME/.config/environment.d/qt-local-plugins.conf" <<EOF
QT_PLUGIN_PATH=${LOCAL_PLUGIN_ROOT}:${SYS_QT_PLUGIN_DIR}
EOF
        if command -v systemctl >/dev/null 2>&1; then
            systemctl --user set-environment "QT_PLUGIN_PATH=${LOCAL_PLUGIN_ROOT}:${SYS_QT_PLUGIN_DIR}" || true
        fi
    else
        sudo mkdir -p "$TARGET_KTE_DIR"
        for so in "${BUILT_SOS[@]}"; do
            DEST_SO="$TARGET_KTE_DIR/$(basename "$so")"
            sudo install -m 755 "$so" "$DEST_SO"
            if command -v strip >/dev/null 2>&1; then
                sudo strip --strip-unneeded "$DEST_SO" 2>/dev/null || true
            fi
        done
    fi
fi

if [[ "$HAS_COPILOT" -eq 1 ]]; then
    echo "==> Installing kate-copilot Python backend and icon..."
    COPILOT_BACKEND_DEST="$DATA_ROOT/kate-copilot/backend"
    COPILOT_ICON_DEST="$DATA_ROOT/icons/hicolor/scalable/apps"
    if [[ "$MODE" == "user" ]]; then
        mkdir -p "$COPILOT_BACKEND_DEST/providers" "$COPILOT_ICON_DEST"
        install -m 644 "$ROOT_DIR/kate-copilot/backend/config.py" "$COPILOT_BACKEND_DEST/config.py"
        install -m 755 "$ROOT_DIR/kate-copilot/backend/server.py" "$COPILOT_BACKEND_DEST/server.py"
        for py in "$ROOT_DIR/kate-copilot/backend/providers/"*.py; do
            install -m 644 "$py" "$COPILOT_BACKEND_DEST/providers/$(basename "$py")"
        done
        if [[ -f "$ROOT_DIR/kate-copilot/plugin/icons/kate-copilot.svg" ]]; then
            install -m 644 "$ROOT_DIR/kate-copilot/plugin/icons/kate-copilot.svg" "$COPILOT_ICON_DEST/kate-copilot.svg"
        fi
    else
        sudo mkdir -p "$COPILOT_BACKEND_DEST/providers" "$COPILOT_ICON_DEST"
        sudo install -m 644 "$ROOT_DIR/kate-copilot/backend/config.py" "$COPILOT_BACKEND_DEST/config.py"
        sudo install -m 755 "$ROOT_DIR/kate-copilot/backend/server.py" "$COPILOT_BACKEND_DEST/server.py"
        for py in "$ROOT_DIR/kate-copilot/backend/providers/"*.py; do
            sudo install -m 644 "$py" "$COPILOT_BACKEND_DEST/providers/$(basename "$py")"
        done
        if [[ -f "$ROOT_DIR/kate-copilot/plugin/icons/kate-copilot.svg" ]]; then
            sudo install -m 644 "$ROOT_DIR/kate-copilot/plugin/icons/kate-copilot.svg" "$COPILOT_ICON_DEST/kate-copilot.svg"
        fi
    fi
fi

if [[ "$HAS_SIGHELP" -eq 1 ]]; then
    BRIDGE_BIN="$ROOT_DIR/kate-signature-help/build/kate-lsp-bridge"
    if [[ ! -x "$BRIDGE_BIN" && -f "$ROOT_DIR/kate-signature-help/CMakeLists.txt" ]]; then
        echo "==> Building native C++ kate-lsp-bridge..."
        cmake -S "$ROOT_DIR/kate-signature-help" -B "$ROOT_DIR/kate-signature-help/build" -DCMAKE_BUILD_TYPE=Release
        cmake --build "$ROOT_DIR/kate-signature-help/build" --target kate-lsp-bridge -j"$JOBS"
    fi
    if [[ -x "$BRIDGE_BIN" ]]; then
        echo "==> Installing native C++ kate-lsp-bridge binary..."
        if [[ "$MODE" == "user" ]]; then
            mkdir -p "$HOME/.local/bin"
            install -m 755 "$BRIDGE_BIN" "$HOME/.local/bin/kate-lsp-bridge"
            if command -v strip >/dev/null 2>&1; then
                strip --strip-unneeded "$HOME/.local/bin/kate-lsp-bridge" 2>/dev/null || true
            fi
        else
            sudo install -m 755 "$BRIDGE_BIN" "/usr/local/bin/kate-lsp-bridge"
            if command -v strip >/dev/null 2>&1; then
                sudo strip --strip-unneeded "/usr/local/bin/kate-lsp-bridge" 2>/dev/null || true
            fi
        fi
    fi
fi

if [[ "$HAS_CONTAINERS" -eq 1 && -f "$ROOT_DIR/kate-containers/icons/containers.svg" ]]; then
    echo "==> Installing kate-containers icon..."
    CONTAINERS_ICON_DEST="$DATA_ROOT/icons/hicolor/scalable/apps"
    if [[ "$MODE" == "user" ]]; then
        mkdir -p "$CONTAINERS_ICON_DEST"
        install -m 644 "$ROOT_DIR/kate-containers/icons/containers.svg" "$CONTAINERS_ICON_DEST/kate-containers.svg"
    else
        sudo mkdir -p "$CONTAINERS_ICON_DEST"
        sudo install -m 644 "$ROOT_DIR/kate-containers/icons/containers.svg" "$CONTAINERS_ICON_DEST/kate-containers.svg"
    fi
fi

INSTALLED_THEMES=()
if [[ "$INSTALL_THEMES" -eq 1 && -d "$ROOT_DIR/themes" ]]; then
    THEME_DIR="$HOME/.local/share/org.kde.syntax-highlighting/themes"
    mkdir -p "$THEME_DIR"
    for th in "$ROOT_DIR/themes/"*.theme; do
        [[ -f "$th" ]] || continue
        install -m 644 "$th" "$THEME_DIR/$(basename "$th")"
        INSTALLED_THEMES+=("$THEME_DIR/$(basename "$th")")
    done
fi

INSTALLED_SCHEMES=()
if [[ "$INSTALL_COLOR_SCHEMES" -eq 1 && -d "$ROOT_DIR/color-schemes" ]]; then
    SCHEME_DIR="$HOME/.local/share/color-schemes"
    mkdir -p "$SCHEME_DIR"
    for cs in "$ROOT_DIR/color-schemes/"*.colors; do
        [[ -f "$cs" ]] || continue
        install -m 644 "$cs" "$SCHEME_DIR/$(basename "$cs")"
        INSTALLED_SCHEMES+=("$SCHEME_DIR/$(basename "$cs")")
    done
fi

INSTALLED_ICONS=()
if [[ "$INSTALL_ICONS" -eq 1 && -d "$ROOT_DIR/icons" ]]; then
    ICON_DIR="$HOME/.local/share/icons"
    mkdir -p "$ICON_DIR"
    for pack in "$ROOT_DIR/icons/"*; do
        [[ -d "$pack" ]] || continue
        pack_name="$(basename "$pack")"
        rm -rf "$ICON_DIR/$pack_name"
        cp -a "$pack" "$ICON_DIR/$pack_name"
        INSTALLED_ICONS+=("$ICON_DIR/$pack_name")
    done
fi

echo ""
echo "Installation complete!"
if [[ ${#BUILT_SOS[@]} -gt 0 ]]; then
    echo "Installed plugins:"
    for so in "${BUILT_SOS[@]}"; do
        echo "  - $TARGET_KTE_DIR/$(basename "$so")"
    done
fi
if [[ "$HAS_COPILOT" -eq 1 ]]; then
    echo "Installed Kate Copilot backend:"
    echo "  - $DATA_ROOT/kate-copilot/backend/server.py"
    echo "  (Optional for GitHub Copilot Ghost Text LSP: npm --prefix ~/.local/share/kate-copilot/lsp install @github/copilot-language-server)"
fi
if [[ ${#INSTALLED_THEMES[@]} -gt 0 ]]; then
    echo "Installed syntax color themes:"
    for th in "${INSTALLED_THEMES[@]}"; do
        echo "  - $th"
    done
fi
if [[ ${#INSTALLED_SCHEMES[@]} -gt 0 ]]; then
    echo "Installed Kate window color schemes:"
    for cs in "${INSTALLED_SCHEMES[@]}"; do
        echo "  - $cs"
    done
fi
if [[ ${#INSTALLED_ICONS[@]} -gt 0 ]]; then
    echo "Installed icon packs:"
    for ic in "${INSTALLED_ICONS[@]}"; do
        echo "  - $ic"
    done
fi
echo ""
echo "Restart Kate and enable the plugins under: Settings -> Configure Kate -> Plugins"
echo "Window theme: Settings -> Window Color Scheme -> Kintsugi Basalt / Aurora Obsidian / Aurora Daylight"
echo "Editor syntax theme: Settings -> Editor Color Theme -> Kintsugi Basalt / Aurora Obsidian / Aurora Daylight"
