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
                    kate-ipynb-preview, kate-markdown-preview, kate-git-blame,
                    kate-inline-diagnostics, kate-vscode-keybindings, theme
                    (can be passed multiple times)
  --test-only       Build and run unit/integration tests without installing
  --no-tests        Skip ctest verification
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
INSTALL_THEME=0

if [[ ${#SELECTED[@]} -eq 0 ]]; then
    PLUGINS=("${ALL_PLUGINS[@]}")
    INSTALL_THEME=1
else
    for item in "${SELECTED[@]}"; do
        case "$item" in
            theme|cobalt2|Cobalt2)
                INSTALL_THEME=1
                ;;
            kate-git-blame|kate-inline-diagnostics|kate-markdown-preview|kate-ipynb-preview|kate-vscode-keybindings)
                PLUGINS+=("$item")
                ;;
            *)
                echo "Unknown component in --only: $item" >&2
                echo "Valid components: kate-ipynb-preview, kate-markdown-preview, kate-git-blame, kate-inline-diagnostics, kate-vscode-keybindings, theme" >&2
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
else
    LOCAL_PLUGIN_ROOT=""
    TARGET_KTE_DIR="$SYS_QT_PLUGIN_DIR/kf6/ktexteditor"
fi

BUILT_SOS=()

for plugin in "${PLUGINS[@]}"; do
    echo "==> Building $plugin..."
    SRC="$ROOT_DIR/$plugin"
    BLD="$SRC/build"
    cmake -S "$SRC" -B "$BLD" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BLD" -j"$JOBS"

    if [[ "$RUN_TESTS" -eq 1 ]]; then
        echo "==> Testing $plugin..."
        QT_QPA_PLATFORM=offscreen ctest --test-dir "$BLD" --output-on-failure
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
            install -m 755 "$so" "$TARGET_KTE_DIR/$(basename "$so")"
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
            sudo install -m 755 "$so" "$TARGET_KTE_DIR/$(basename "$so")"
        done
    fi
fi

if [[ "$INSTALL_THEME" -eq 1 ]]; then
    THEME_DIR="$HOME/.local/share/org.kde.syntax-highlighting/themes"
    mkdir -p "$THEME_DIR"
    install -m 644 "$ROOT_DIR/themes/Cobalt2.theme" "$THEME_DIR/Cobalt2.theme"
fi

echo ""
echo "Installation complete!"
if [[ ${#BUILT_SOS[@]} -gt 0 ]]; then
    echo "Installed plugins:"
    for so in "${BUILT_SOS[@]}"; do
        echo "  - $TARGET_KTE_DIR/$(basename "$so")"
    done
fi
if [[ "$INSTALL_THEME" -eq 1 ]]; then
    echo "Installed theme:"
    echo "  - $HOME/.local/share/org.kde.syntax-highlighting/themes/Cobalt2.theme"
fi
echo ""
echo "Restart Kate and enable the plugins under: Settings -> Configure Kate -> Plugins"
