# Kate GitStudio (`kate-git-blame`)

Native Git suite for KDE Kate 6 (C++ / Qt 6 / KF6, zero Electron / zero WebEngine).

## Features

- **Inline Git Blame & Actionable Hover Card**:
  - Shows commit author, timestamp, and summary inline at the end of the active line (`Uncommitted` for unsaved/uncommitted edits).
  - Hovering opens a rich commit card with author initials avatar, relative age badge, async commit stats (`N files changed, +X −Y`), and one-click actions: **Show Commit**, **Compare** (with working tree), **History**, and **Copy SHA**.
- **File Blame Heatmap Gutter (`Alt+Shift+B`)**:
  - Toggleable per-file blame gutter using Kate's native `AnnotationModel` + `AbstractAnnotationItemDelegate`.
  - Automatically collapses consecutive lines from the same commit and draws a **color-coded age heatmap bar** (green for uncommitted, warm amber/orange for recent commits, cool blue/slate for older commits).
  - Click any gutter line to inspect its commit, or right-click for **Show Commit / Compare / Copy SHA**.
- **Kate GitStudio Sidebar (`Alt+Shift+G`)**:
  - **Repository Header**: current branch pill, upstream ahead/behind counters (`↑N ↓M`), dirty file count, **Blame Heatmap** toggle, refresh, and direct **Fetch / Pull / Push** segmented bar.
  - **Commits (Graph)**: custom-painted colored multi-lane commit graph (smooth Bezier branch/merge lines, ref pills for `HEAD`, branches, and tags), live search/filter, changed files list (`A`/`M`/`D`/`R` + `+ins −del`), and inline syntax-highlighted diff inspector.
  - **Changes (Status, Quick Commit & AI Commit Summaries)**: compact folder tree / flat list toggle, collapse/expand all, live filter, MIME file icons, inline hover **Stage / Unstage / Discard**, **Stage All**, **Stash**, and an inline **Commit** box with a **Sparkles AI button** (powered by Kate Copilot) that summarizes staged or working changes automatically.
  - **File & Line History**: automatically tracks the active Kate file (`git log --follow`) and includes a **Line** toggle (`git log -L`) to see every commit that touched the active cursor line, plus **Compare with Working Tree** and **Open File at This Revision**.
  - **Refs**: local & remote branches (**Checkout**, **Create Branch…**), tags, and stashes (**Show Diff**, **Apply**, **Pop**, **Drop**).
- **Syntax-Highlighted Unified & Split Diff Viewer**: inline preview in the sidebar plus one-click full-tab viewer (with tab deduplication, word-level intra-line diff highlights, hunk navigation, and `Ctrl+Wheel` zoom), matching Kate's native window chrome and your active editor syntax theme.

## Install

```bash
./install.sh --user --only kate-git-blame
```

Restart Kate and enable **Kate GitStudio** under *Settings → Configure Kate → Plugins*.
