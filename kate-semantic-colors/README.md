# kate-semantic-colors

VS Code-style semantic & structural code highlighting plugin for **Kate** (`KF6 / KTextEditor`).

## How it works
1. **LSP Semantic Tokens (Layer 1):** Queries live `textDocument/semanticTokens/full` + server `legend` directly through your warm `kate-lsp-bridge` / `kate_tyruff.py` Unix socket (zero extra LSP processes). Supports all VS Code / LSP token types (`class`, `interface`, `namespace`, `function`, `method`, `parameter`, `selfParameter`, `clsParameter`, `property`, `variable`, `enumMember`, `builtinConstant`, `decorator`, `macro`, `typeParameter`, `lifetime`) and modifiers (`readonly`, `definition`, `async`, `static`, `deprecated`).
2. **Fast Structural Fallback (Layer 2):** Automatically highlights Python, JavaScript/TypeScript, Rust, C/C++, and Go whenever no LSP semantic tokens are available (e.g. `typescript-language-server` or files without an LSP).
3. **Theme-Adaptive Palette:** Reads your active Kate theme (`view->theme()`) and derives distinct, high-contrast semantic colors that adapt automatically when you switch themes (Dark or Light).
4. **Optional VS Code-style overrides:** Customize any token type/modifier in `~/.config/kate/semantic-colors.json` (menu action: *Semantic Colors: Editar reglas personalizadas (JSON)*).
