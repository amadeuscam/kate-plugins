# Inline LSP Diagnostics for Kate

Native plugin for Kate 6 that displays errors and warnings inline at the end of
the corresponding lines. It uses Kate's built-in diagnostics model without
spawning a separate analyzer. When multiple diagnostics exist on the same line,
errors take priority and the remaining count is shown. Annotations clear while
editing and reappear when Kate receives updated diagnostics.

Annotation text is never truncated. Hovering over an annotation opens a card
showing the full text and every diagnostic on that line; the card stays visible
while the pointer remains over it. If a message extends past the visible editor
width, the hover card lets you read it in full.

Enable **Inline LSP Diagnostics** and **LSP Client** under Settings > Configure
Kate > Plugins. You also need the corresponding language server configured (for
example, `rust-analyzer` for Rust). Diagnostics in Kate's Diagnostics panel
from other tools are displayed as well.

This plugin uses Kate's internal diagnostics model; it is tested with Kate
26.12.0 and may require adjustments on other versions.

## Build & Install

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```
