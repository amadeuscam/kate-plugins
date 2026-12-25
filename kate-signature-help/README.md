# Kate Signature Help & Multi-Import (`kate-signature-help`)

VS Code-style floating **Parameter Hints** (`textDocument/signatureHelp`) card for **any LSP language** (Python, Rust, TypeScript/JavaScript, C/C++, Go…) + automatic **multi-import completion** for Python, TypeScript/JS, and Rust.

## Features

- **Floating Parameter Hints card (`Ctrl+Shift+Space` or automatic on `(` / `,`):**
  - Displays the full function signature in monospace with the **active parameter highlighted in bold accent blue**.
  - Extracts and displays the active parameter's documentation (from LSP parameter docs, Google `Args:`, NumPy `Parameters`, Sphinx `:param:`, JSDoc `@param`, or Doxygen `\param`) above the function summary.
  - Stays open across multi-line arguments until exiting `)` or pressing `Esc`, supports overload switching (`Alt+↑` / `Alt+↓`), never steals focus, and auto-flips above the cursor when Kate's completion menu is open below.
- **Universal zero-dependency LSP bridge (`kate-lsp-bridge`):**
  - Installed automatically to `~/.local/bin/kate-lsp-bridge`.
  - Wraps any LSP server (`rust-analyzer`, `typescript-language-server --stdio`, `clangd`, `gopls`, etc.) transparently in `~/.config/kate/lspclient/settings.json` with ~1 ms Unix-socket latency and zero extra LSP processes.
- **Multi-Import Auto-Completion:**
  - **Python:** `from mod import Foo, |` and multi-line `from mod import (\n    Foo,\n    |)`
  - **TypeScript / JavaScript:** `import { Foo, | } from '...'`
  - **Rust:** `use std::collections::{HashMap, |}`

## Build & Install

```bash
./install.sh --user --only kate-signature-help
```
