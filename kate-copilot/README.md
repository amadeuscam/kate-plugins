# Kate Copilot

Native plugin for **KDE Kate (KF6 / Qt6)** with a hybrid architecture for a full VS Code Copilot-style experience:

- **Thin C++ plugin (`KTextEditor::Plugin`)**:
  - **Inline *Ghost Text* autocompletion + floating multiline preview** (`KTextEditor::InlineNoteProvider` + non-focus-stealing monospace overlay).
  - **Rich completion context**: full file / top-of-file header with `import`/`#include`, wide window (`250` lines before and `100` lines after), automatic project folder detection (`.git` / `CMakeLists.txt` / `package.json` / `pyproject.toml` / `Cargo.toml`), and up to **4 related open tabs** (prioritizing matching pairs such as `.h`/`.cpp`).
  - **Suggestion controls**: cycle through alternatives (`Alt+]` / `Alt+[`), full acceptance (`Tab`), word-by-word acceptance (`Ctrl+→`), dismiss (`Esc`), and manual trigger (`Alt+\`).
  - **Inline Edit (`Ctrl+Alt+I`)**: floating panel anchored over the selection or cursor in the editor with a real-time unified *diff* (`+`/`-`) preview, quick preset chips (*Fix*, *Refactor*, *Optimize*, *Document*), single-undo acceptance (`Ctrl+Enter` / `Ctrl+Z`), and context menu access (right-click → *Kate Copilot*).
  - **Fix with AI (`Ctrl+Alt+.`)**: integrates into Kate's Diagnostics quick-fix menu and the editor context menu to fix diagnostics with Inline Edit or explain them in Chat.
  - **Chat sidebar panel** with SSE *streaming*, theme synchronization with Kate's active editor color scheme (`KSyntaxHighlighting`), rich Markdown rendering (tables, blockquotes, lists, syntax-highlighted code blocks, collapsible reasoning `<think>` blocks), quick provider/model/reasoning-effort selectors, VS Code-style interactive **Context** chips (active file, live/pinned selection, extra attached files), a live **Free context** window meter, clickable actions on every code block (`[✓ Apply]` with diff approval dialog, `[Replace]`, `[Insert]`, `[Copy]`), and **Agent mode** (direct workspace editing with automatic reload of unmodified open files).
  - **Status bar AI usage widget**: displays live GitHub Copilot quota or session request/token counters with a quick-actions menu, plus optional modern Aurora sidebar icons and terminal tab bar controls.
  - **Integrated settings** under *Settings → Configure Kate → Kate Copilot*, including official **GitHub Copilot** sign-in (OAuth Device Flow).
- **Local Python backend** (zero external dependencies, standard library only):
  - **GitHub Copilot (Official)**:
    - *Ghost Text* via `@github/copilot-language-server` (`--stdio` JSON-RPC / `textDocument/inlineCompletion`).
    - *Chat & Agent mode* via `GitHub Copilot CLI` (`copilot -p ... --output-format json --stream on`).
  - **Ollama / llama.cpp** (local, native FIM `/api/generate` with enriched context + `/infill` fallback, and streaming chat with reasoning support).
  - **OpenAI / Compatible APIs** (OpenAI, OpenRouter, Groq, DeepSeek, `llama-server /v1`, including `reasoning_effort` and Agent mode via OpenAI tool calling).
  - **Google Gemini** (`generateContent` / `streamGenerateContent`).
  - **Anthropic Claude** (`/v1/messages` with streaming).

## Build and Install (current user, no sudo)

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
cmake --install build
```

To use **GitHub Copilot** for *ghost text* autocompletion, install the official LSP server in your user data directory:

```bash
npm --prefix "$HOME/.local/share/kate-copilot/lsp" install @github/copilot-language-server
```

## Enable and Connect GitHub Copilot in Kate

1. Open **Kate** → **Settings** → **Configure Kate…** → **Plugins** → enable **Kate Copilot**.
2. Go to **Kate Copilot** in the left configuration panel:
   - Under **GitHub Copilot Account (Official)**, click **Sign in to GitHub Copilot**: your device code will be copied to the clipboard and `https://github.com/login/device` will open in your browser.
   - Select **GitHub Copilot (Official — LSP + CLI)** as your **Completion** and/or **Chat** provider (or combine it with Ollama / Gemini / OpenAI / Claude).
   - Click **Apply**.

Shared configuration is stored in `~/.config/kate-copilot/config.json` (`0600` permissions).

## Keyboard Shortcuts

| Shortcut | Action |
| --- | --- |
| `Tab` | Accept full *ghost text* suggestion |
| `Ctrl + →` | Accept next word of *ghost text* |
| `Alt + ]` / `Alt + [` | Next / previous suggestion alternative |
| `Esc` | Dismiss *ghost text* |
| `Alt + \` | Manually trigger *ghost text* suggestion (or open Inline Edit if text is selected) |
| `Ctrl + Alt + I` | Open **Inline Edit** over the selection or at the cursor |
| `Ctrl + Alt + .` | **Fix with AI** for the diagnostic on the current line |
| `Ctrl + Alt + C` | Ask Copilot in Chat about the selected code |
| `Ctrl + Alt + K` | Open the Copilot Chat panel |

## Backend Tests

```bash
python3 -m unittest discover -s backend/tests -v
```
