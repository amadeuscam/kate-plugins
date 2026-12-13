#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="user"
RUN_TESTS=1

for arg in "$@"; do
    case "$arg" in
        --system) MODE="system" ;;
        --user) MODE="user" ;;
        --no-tests) RUN_TESTS=0 ;;
        --test-only) MODE="test-only" ;;
        -h|--help)
            cat <<'EOF'
Usage: ./install.sh [OPTIONS]

Options:
  --user       Install plugins to ~/.local and configure QT_PLUGIN_PATH (default, no sudo)
  --system     Install plugins system-wide into $(qtpaths6 --plugin-dir)/kf6/ktexteditor (uses sudo)
  --test-only  Build and run all unit/integration tests without installing
  --no-tests   Skip ctest verification
EOF
            exit 0
            ;;
        *)
            echo "Unknown option: $arg" >&2
            exit 1
            ;;
    esac
done

JOBS="$(nproc 2>/dev/null || echo 4)"
PLUGINS=(
    "kate-git-blame"
    "kate-inline-diagnostics"
    "kate-markdown-preview"
    "kate-ipynb-preview"
)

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

THEME_DIR="$HOME/.local/share/org.kde.syntax-highlighting/themes"
mkdir -p "$THEME_DIR"
install -m 644 "$ROOT_DIR/themes/Cobalt2.theme" "$THEME_DIR/Cobalt2.theme"

echo ""
echo "Installation complete!"
echo "Installed plugins:"
for so in "${BUILT_SOS[@]}"; do
    echo "  - $TARGET_KTE_DIR/$(basename "$so")"
done
echo "Installed theme:"
echo "  - $THEME_DIR/Cobalt2.theme"
echo ""
echo "Restart Kate and enable the plugins under: Settings -> Configure Kate -> Plugins"
