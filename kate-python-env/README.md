# Kate Python Environment Selector (`kate-python-env`)

VS Code-style Python interpreter & virtual environment selector in Kate's status bar.

## Features

- Auto-discovers `.venv`, `venv`, nested subproject `.venv`, `uv`, `conda`/`mamba`, `pyenv`, and system Python interpreters.
- Syncs automatically with Kate's active project (`kateprojectplugin`).
- Exports `VIRTUAL_ENV` inside Kate so newly opened terminal tabs and LSP servers (`ty`, `pyright`, `pylsp`) inherit the active environment.
- One-click **Activate in embedded Terminal** (`source .venv/bin/activate` / `conda activate`) and **Restart LSP server**.
- Create a new `.venv` right inside the project with `uv` (or `python3 -m venv`).

## Build & Install

```bash
./install.sh --user --only kate-python-env
```
