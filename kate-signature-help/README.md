# Kate Signature Help & Python Multi-Import (`kate-signature-help`)

VS Code-style floating **Parameter Hints** (`textDocument/signatureHelp`) card + automatic **Python multi-import completion** for KDE Kate.

## Features

- **Floating Parameter Hints card (`Ctrl+Shift+Space` or automatic on `(` / `,`):**
  - Displays the full function signature in monospace with the **active parameter highlighted in bold accent blue**.
  - Extracts and displays the active parameter's documentation (from LSP parameter docs, Google `Args:`, NumPy `Parameters`, or Sphinx `:param:`) above the function summary.
  - Stays open across multi-line arguments until exiting `)` or pressing `Esc`.
  - Overload switcher (`Alt+↑` / `Alt+↓`) when a function has multiple signatures.
  - Never steals focus and auto-flips above the cursor when Kate's completion menu is open below.
  - Queries the live `ty` instance via a zero-overhead local Unix socket bridge in [`lsp/kate_tyruff.py`](lsp/kate_tyruff.py) (~1 ms latency, zero extra LSP processes).
- **Python Multi-Import Auto-Completion:**
  - Automatically triggers Kate's completion popup after `,` / `, ` in `from module import Foo, |` and inside multi-line `from module import (\n    Foo,\n    |)` statements.

## Build & Install

```bash
./install.sh --user --only kate-signature-help
```
