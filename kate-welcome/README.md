# Kate Welcome Dashboard (`kate-welcome`)

A fast, native Qt 6 / KF6 Welcome Dashboard plugin for KDE Kate 6 that **replaces Kate's default Welcome page when enabled** — and restores the default page immediately when disabled.

> **100% Local · Zero Telemetry:** All coding activity statistics, Top Projects frecency scores, pinned folders, and Quick Notes are stored strictly on your local disk (`~/.config/kate-plugins/`). No external network requests are ever made.

## Features

- **Replaces Kate's Default Welcome Page (Toggleable)**:
  - Enable or disable the entire plugin in *Settings → Configure Kate → Plugins → Kate Welcome Dashboard*, or toggle *Replace Kate's default Welcome page automatically* in *Settings → Configure Kate → Welcome Dashboard*.
  - Open the dashboard anytime (even with files open) via **`Alt+Shift+H`**.
- **Top Projects & Folders (Frecency + Pin ⭐)**:
  - Ranks your most frequently & recently used folders (default Top 5, configurable 3–10) with ⭐ pinning and automatic seeding from your recent Kate workspaces.
  - Displays live **Git branch** (`⎇ main`) and **uncommitted change count** (`● 4`) asynchronously for each project.
  - Clicking any folder opens it directly in **File Explorer** and syncs **Kate GitStudio**.
- **Local Editor Activity (Idle-Aware Coding Time)**:
  - Tracks active editing & navigation time for **Today**, **Last 7 Days**, and **Current Session**, automatically pausing after idle timeout (default 2 minutes).
  - Custom-painted **7-Day Bar Chart** with hover tooltips and a **Language Breakdown** bar (Python, C++, Rust, Markdown, etc.).
- **Clean Filterable Recent Files**:
  - Reads Kate's local recent files with real MIME icons, compact directory paths (no awkward horizontal scrollbar), live text search, and one-click dismiss.
- **Quick Start & Clone Git Repo**:
  - One-click **New File**, **New Notebook (`.ipynb`)**, **Open File…**, **Open Folder…**, **Clone Repo…** (clones locally and opens immediately), and **Sessions…**.
- **Quick Notes (Local Scratchpad)**:
  - Persistent auto-saved notes card stored locally in `~/.config/kate-plugins/kate-welcome-notes.md`.
- **Live Local Environment Pills**:
  - Checks local `127.0.0.1` Kate Copilot `/health` and local Podman/Docker Unix sockets so you can see active LLM model and running containers at a glance (click to jump straight to their panels).

## Install

```bash
./install.sh --user --only kate-welcome
```

Restart Kate and enable **Kate Welcome Dashboard** under *Settings → Configure Kate → Plugins*.
