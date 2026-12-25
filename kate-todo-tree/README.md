# Kate TODO Tree (`kate-todo-tree`)

Native C++ / Qt 6 / KF 6 sidebar panel for project-wide `TODO`, `FIXME`, `BUG`, `HACK`, `NOTE`, and `XXX` comments in KDE Kate.

## Features

- Fast asynchronous scanning with `rg` (`ripgrep`), with automatic pure-C++ fallback when `rg` is unavailable.
- Syncs automatically with Kate's active project (`kateprojectplugin`) and refreshes on file save.
- Filter pills (`Todos`, `TODO`, `FIXME`, `BUG`, `HACK`, `NOTE`), live text search, and **Group by File / Group by Tag** toggle.
- Click any item to jump straight to `file:line:column`.

## Build & Install

```bash
./install.sh --user --only kate-todo-tree
```
