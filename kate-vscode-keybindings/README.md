# Optional VS Code keybindings for Kate

Maps the usual VS Code editor shortcuts, plus a few personal ones, to Kate's own
actions. It is disabled by default and changes no shared KTextEditor or Konsole
configuration.

| Shortcut | Context | Action |
|---|---|---|
| Alt+Up / Alt+Down | Editor, notebook cell | Move line(s) up / down |
| Shift+Alt+Up / Shift+Alt+Down | Editor, notebook cell | Duplicate line(s) up / down |
| Ctrl+Shift+K | Editor, notebook cell | Delete line(s) |
| Ctrl+L | Editor, notebook cell | Select line (repeat to extend) |
| Ctrl+Enter / Ctrl+Shift+Enter | Editor | Insert line below / above |
| Ctrl+] / Ctrl+[ | Editor, notebook cell | Indent / unindent |
| Ctrl+/ , Ctrl+8 | Editor, notebook cell | Toggle line comment |
| Ctrl+7 , Shift+Alt+A | Editor, notebook cell | Toggle block comment |
| Ctrl+J | Editor | Add next occurrence to the multicursor selection |
| Ctrl+Shift+L | Editor | Select all occurrences |
| Ctrl+H | Editor | Replace |
| Ctrl+Y | Editor | Redo |
| Alt+Z | Editor | Toggle dynamic word wrap |
| F12 / Shift+F12 | Editor (LSP) | Go to definition / find references |
| F2 | Editor (LSP) | Rename symbol |
| Shift+Alt+F | Editor (LSP) | Format document |
| Ctrl+. | Editor (LSP) | Code actions |
| Ctrl+T | Editor (LSP) | Go to symbol in workspace |
| Ctrl+Shift+Space | Editor (LSP) | Signature help |
| Ctrl+P | Editor | Quick open |
| Ctrl+Shift+P | Editor | Command palette |
| Ctrl+Shift+Alt+R | TypeScript editor | Restart the current LSP server |
| Ctrl+V | Integrated terminal | Paste |
| Ctrl+C | Integrated terminal | Copy selected text; otherwise send the normal interrupt |

Python uses `"""` for Ctrl+7, like the selected VS Code configuration. These
are string literals, **not Python comments**, and can affect execution. Use
Ctrl+8 or Ctrl+/ for actual Python comments. For other languages, the syntax
definition must provide the relevant comment markers.

Limitations:

- Notebook cells do not support multicursor (Ctrl+J, Ctrl+Shift+L), Ctrl+Enter
  keeps running the cell, and Ctrl+Y/H/P/etc. use Kate's own handling there.
- LSP shortcuts need Kate's LSP Client plugin and act only when that action is
  available for the current document.
- Shortcuts that depend on the keyboard layout (such as Ctrl+] / Ctrl+[) only
  work when the layout reports those keys directly.
- Keyboard chords (Ctrl+K Ctrl+...) are not supported.

## Installation

From the repository root:

```sh
./install.sh --only kate-vscode-keybindings,kate-ipynb-preview
```

Restart Kate and enable **VS Code personal keybindings** in
**Settings > Configure Kate > Plugins**. Disable the plugin to restore the
previous shortcuts. No shared KTextEditor or Konsole configuration is changed.
