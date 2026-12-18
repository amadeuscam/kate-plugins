# Kate Copilot

Plugin nativo para **KDE Kate (KF6 / Qt6)** con arquitectura híbrida para una experiencia completa estilo VS Code Copilot:

- **Plugin C++ fino (`KTextEditor::Plugin`)**:
  - **Autocompletado *Ghost Text* inline + vista previa multilínea flotante** (`KTextEditor::InlineNoteProvider` + overlay monoespaciado sin robar foco).
  - **Contexto completo** para el autocompletado: archivo completo / cabecera con `import`/`#include`, ventana amplia (`250` líneas antes y `100` después), detección automática de carpeta de proyecto (`.git` / `CMakeLists.txt` / `package.json`) y hasta **4 pestañas abiertas relacionadas** (priorizando pares como `.h`/`.cpp`).
  - **Navegación entre alternativas** (`Alt+]` / `Alt+[`), aceptación total (`Tab`), por palabra (`Ctrl+→`) y descarte (`Esc`).
  - **Edición inline (Inline Edit — `Ctrl+Alt+I`)**: panel flotante anclado sobre la selección o el cursor en el editor con vista previa *diff* (`+`/`-`) en tiempo real, chips rápidos (*Corregir*, *Refactorizar*, *Optimizar*, *Documentar*), aceptación con `Ctrl+Enter` en un único paso de deshacer (`Ctrl+Z`), y acceso también desde el menú contextual (clic derecho → *Kate Copilot*).
  - **Panel lateral de Chat** con *streaming* (SSE), selector rápido de proveedor en la cabecera, chip en vivo de **selección activa** (con opción de **Fijar** y confirmación visual en cada mensaje), contexto opcional de **archivo activo**, **selección**, **archivos abiertos** y **carpeta de proyecto**, y acciones clicables en cada bloque de código (`[Insertar]`, `[Reemplazar selección]`, `[Copiar]`).
  - **Configuración integrada** en *Preferencias → Configurar Kate → Kate Copilot*, incluyendo inicio de sesión oficial con **GitHub Copilot** (OAuth Device Flow).
- **Backend local en Python** (cero dependencias externas, solo librería estándar):
  - **GitHub Copilot (Oficial)**:
    - *Ghost Text* con `@github/copilot-language-server` (`--stdio` JSON-RPC / `textDocument/inlineCompletion`).
    - *Chat* con `GitHub Copilot CLI` (`copilot -p ... --output-format json --stream on`).
  - **Ollama / llama.cpp** (local, FIM nativo `/api/generate` con contexto enriquecido + fallback `/infill` y chat streaming).
  - **OpenAI / APIs compatibles** (OpenAI, OpenRouter, Groq, DeepSeek, `llama-server /v1`).
  - **Google Gemini** (`generateContent` / `streamGenerateContent`).
  - **Anthropic Claude** (`/v1/messages` con streaming).

## Compilación e instalación (usuario actual, sin sudo)

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/.local" -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j"$(nproc)"
cmake --install build
```

Para usar **GitHub Copilot** en el autocompletado *ghost text*, instala el servidor LSP oficial en el directorio de datos de usuario:

```bash
npm --prefix "$HOME/.local/share/kate-copilot/lsp" install @github/copilot-language-server
```

## Activar y conectar GitHub Copilot en Kate

1. Abre **Kate** → **Preferencias** → **Configurar Kate…** → **Complementos** → activa **Kate Copilot**.
2. Ve a **Kate Copilot** en el panel izquierdo de configuración:
   - En **Cuenta de GitHub Copilot (Oficial)**, pulsa **Iniciar sesión en GitHub Copilot**: se copiará tu código de dispositivo al portapapeles y se abrirá `https://github.com/login/device` en el navegador.
   - Selecciona **GitHub Copilot (Oficial — LSP + CLI)** como proveedor de **Autocompletado** y/o **Chat** (o combínalo con Ollama / Gemini / OpenAI / Claude).
   - Pulsa **Aplicar**.

La configuración compartida se guarda en `~/.config/kate-copilot/config.json` (permisos `0600`).

## Atajos de teclado

| Atajo | Acción |
| --- | --- |
| `Tab` | Aceptar sugerencia *ghost text* completa |
| `Ctrl + →` | Aceptar siguiente palabra del *ghost text* |
| `Alt + ]` / `Alt + [` | Siguiente / anterior alternativa de sugerencia |
| `Esc` | Descartar *ghost text* |
| `Alt + \` | Forzar sugerencia *ghost text* manualmente (o abrir Edición inline si hay texto seleccionado) |
| `Ctrl + Alt + I` | Abrir **Edición inline (Inline Edit)** sobre la selección o en el cursor |
| `Ctrl + Alt + C` | Preguntar a Copilot en el chat sobre el código seleccionado |
| `Ctrl + Alt + K` | Abrir el panel de chat de Copilot |

## Pruebas del backend

```bash
python3 -m unittest discover -s backend/tests -v
```
