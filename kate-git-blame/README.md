# Git Blame por linea para Kate

Complemento nativo para Kate 6. Muestra autor, fecha, hora y titulo del commit al
final de la linea donde esta el cursor en archivos locales versionados con Git.
Al pasar el raton sobre la anotacion muestra una tarjeta con el hash completo,
el correo del autor y la fecha y hora del commit. La tarjeta permanece visible
mientras el puntero este sobre la anotacion o la tarjeta. El avatar usa las
iniciales del autor, sin enviar datos a servicios externos; se muestra el icono
de Git cuando esta disponible en el tema de iconos. Las lineas
modificadas aparecen como «Sin confirmar», incluso antes de guardar. El
resultado se actualiza al editar o guardar.

## Compilar

Se necesitan CMake, un compilador C++, Qt 6 y los paquetes de desarrollo
KTextEditor y KCoreAddons de KDE Frameworks 6.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```

Reinicia Kate y activa **Git Blame por linea** en Preferencias > Configurar
Kate > Complementos. Desactiva el complemento Git Blame incluido con Kate
si no quieres anotaciones duplicadas.

El complemento funciona con archivos locales seguidos por Git. En archivos
ajenos a un repositorio o aun no seguidos no aparecen anotaciones. Los errores
de Git se escriben en la salida de Kate.
