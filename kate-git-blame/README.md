# Inline Git Blame for Kate

Native plugin for Kate 6. Displays the commit author, date, time, and summary
at the end of the line where the cursor is located for local Git-tracked files.
Hovering over the annotation shows a card with the full commit hash, author
email, and commit timestamp. The card remains visible while the pointer stays
over the annotation or the card. The avatar uses the author's initials without
sending data to external services, and displays the Git icon when available in
the active icon theme. Modified lines appear as "Uncommitted", even before
saving. Results update automatically when editing or saving.

## Build

Requires CMake, a C++ compiler, Qt 6, and the KDE Frameworks 6 KTextEditor and
KCoreAddons development packages.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```

Restart Kate and enable **Inline Git Blame** under Settings > Configure Kate >
Plugins. Disable Kate's built-in Git Blame plugin if you do not want duplicate
annotations.

This plugin works with local files tracked by Git. No annotations are shown for
files outside a repository or not yet tracked. Git errors are logged to Kate's
output.
