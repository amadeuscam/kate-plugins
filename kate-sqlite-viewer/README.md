# SQLite Viewer (`kate-sqlite-viewer`)

Fast, native **SQLite3 database viewer and SQL console tab** for KDE Kate 6 powered directly by `Qt6::Sql` (`QSQLITE`) — zero external binaries, zero Electron, zero QtWebEngine.

## Features

- **Automatic Tab Integration**: opening any `.sqlite`, `.sqlite3`, `.db`, `.s3db`, or `.sl3` database (verified by SQLite magic header) automatically opens a native **SQLite Viewer** tab and closes the raw binary text buffer.
- **Schema Explorer Sidebar**: filterable tree of **Tables** (with live exact row counts and expandable column types / `PK` badges), **Views**, **Indexes**, and **Triggers**.
- **Fast Paginated Data Grid**:
  - Server-side pagination (`50`–`1000` rows/page), live cross-column search filter, and click-to-sort column headers (`ORDER BY`).
  - Distinct rendering for `NULL`, `BLOB` (`<BLOB · N KB>`), and numeric columns.
  - **Cell Inspector** at the bottom that displays full untruncated values, automatically pretty-prints **JSON** cells, and hex-previews **BLOBs**.
  - Right-click to copy cell values or rows as JSON/CSV, plus one-click **Export CSV / Export JSON**.
- **Syntax-Highlighted SQL Console (`Ctrl+Enter`)**:
  - Native `KSyntaxHighlighting` SQL editor synchronized with your active Kate editor color theme, query history dropdown, execution timer (`ms`), and results grid.
- **Safe Read-Only by Default**: opens in `Read-Only` mode to prevent accidental edits on live databases, with a one-click **Read-Write** toggle in the toolbar and automatic live reload (`QFileSystemWatcher`, including `-wal` changes).
- **Structure & DDL Tab**: structured column table + syntax-highlighted `CREATE TABLE / INDEX` SQL definition.

## Install

```bash
./install.sh --user --only kate-sqlite-viewer
```

Restart Kate and enable **SQLite Viewer** under *Settings → Configure Kate → Plugins*.
