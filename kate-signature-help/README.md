# Kate Signature Help & Multi-Import (`kate-signature-help`)

VS Code-style floating **Parameter Hints** (`textDocument/signatureHelp`) card for **any LSP language** (Python, Rust, TypeScript/JavaScript, C/C++, Go…) + automatic **multi-import completion** for Python, TypeScript/JS, and Rust.

## Features

- **Floating Parameter Hints card (`Ctrl+Shift+Space` or automatic on `(` / `,`):**
  - Displays the full function signature in monospace with the **active parameter highlighted in bold accent blue**.
  - Extracts and displays the active parameter's documentation (from LSP parameter docs, Google `Args:`, NumPy `Parameters`, Sphinx `:param:`, JSDoc `@param`, or Doxygen `\param`) above the function summary.
  - Stays open across multi-line arguments until exiting `)` or pressing `Esc`, supports overload switching (`Alt+↑` / `Alt+↓`), never steals focus, and auto-flips above the cursor when Kate's completion menu is open below.
- **Native C++20 universal LSP bridge & multiplexer (`kate-lsp-bridge`):**
  - Compiled automatically and installed to `~/.local/bin/kate-lsp-bridge` (< 2 ms startup, ~3 MB RAM, zero Python or external runtime dependency).
  - **Single-server mode:** wraps any LSP server (`rust-analyzer`, `typescript-language-server --stdio`, `clangd`, `gopls`, etc.) transparently in `~/.config/kate/lspclient/settings.json` with ~1 ms Unix-socket latency for live `signatureHelp` and `semanticTokens/full`.
  - **Multi-server multiplexer mode (`--ty-ruff` or `--mux`):** natively runs `ty server` + `ruff server` in parallel (replacing Python `rassumfrassum` + `kate_tyruff.py`), merging capabilities, diagnostics, hover, and `codeAction` (with full raw diagnostic restoration and `quickfix` narrowing).
  - Example Python entry in `~/.config/kate/lspclient/settings.json`:
    `"command": ["/home/<user>/.local/bin/kate-lsp-bridge", "--quiet-server", "--ty-ruff"]`
- **Multi-Import Auto-Completion:**
  - **Python:** `from mod import Foo, |` and multi-line `from mod import (\n    Foo,\n    |)`
  - **TypeScript / JavaScript:** `import { Foo, | } from '...'`
  - **Rust:** `use std::collections::{HashMap, |}`

## Build & Install

```bash
./install.sh --user --only kate-signature-help
```
