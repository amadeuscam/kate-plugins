# Kate Containers (`kate-containers`)

VS Code-style **Podman & Docker** sidebar and live log panel for **KDE Kate 6**, powered directly by the engine's Unix REST API socket (`$XDG_RUNTIME_DIR/podman/podman.sock`, `/run/podman/podman.sock`, or `/var/run/docker.sock`).

## Features
- **Real-time sidebar (`Alt+Shift+D`)**:
  - **Containers** grouped by Compose project (`com.docker.compose.project` / `io.podman.compose.project`) with live status dots, published ports, quick filter, and automatic refresh via `/events`.
  - **Images** (one row per tag + dangling images, sizes, run/pull/tag/push/remove/inspect).
  - **Volumes**, **Networks**, and **Pods** (Podman libpod API).
  - **Container lifecycle**: Start, Stop, Restart, Pause, Unpause, Kill, Remove, Inspect JSON (opens formatted JSON in Kate), Open published port in browser, and **Open Shell** inside Kate's integrated Terminal (`bash` / `sh`).
  - **Prune** menu for stopped containers, dangling images, unused volumes, and unused networks.
- **Bottom Log Panel**:
  - Closable tabs per container or CLI operation (`compose up/down/logs/build/pull`, `build`, `pull`, `push`).
  - Full ANSI color support (16 / 256 / truecolor), carriage-return progress lines, timestamps toggle, reconnect button, auto-scroll follow, line wrap, and in-log search with match highlighting.
- **Editor integration**:
  - Right-click context menu and Kate actions for `Dockerfile` / `Containerfile` (*Build image…*) and `compose.yaml` / `docker-compose.yml` (*Compose Up/Down/Restart/Logs/Build*).
- **Settings page** (*Settings → Configure Kate → Contenedores*):
  - Choose backend (`Auto`, `Podman`, `Docker`), custom socket path, connection test button, auto-refresh toggle, initial tail lines, and max scrollback lines.

## Build & Install

```bash
./install.sh --user --only kate-containers
```

Restart Kate and enable **Contenedores (Podman / Docker)** under *Settings → Configure Kate → Plugins*.
