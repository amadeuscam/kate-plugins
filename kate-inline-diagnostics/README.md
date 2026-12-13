# Diagnosticos en linea para Kate

Complemento nativo para Kate 6 que muestra errores y avisos al final de las
lineas correspondientes. Utiliza el modelo de diagnosticos de Kate, sin lanzar
otro analizador. Si hay varios en una linea, prioriza el error y muestra el
numero restante. Las anotaciones se limpian al editar y reaparecen cuando Kate
recibe diagnosticos nuevos.

El texto de la anotacion no se acorta. Al pasar el raton sobre ella aparece
una tarjeta con el texto completo y todos los diagnosticos de esa linea;
la tarjeta permanece visible mientras el puntero este encima. Si el mensaje
se extiende mas alla del ancho visible del editor, la tarjeta permite leerlo
completo.

Activa **Diagnosticos en linea** y **Cliente LSP** en Preferencias > Configurar
Kate > Complementos. Es necesario tener configurado el servidor de lenguaje
correspondiente (por ejemplo, rust-analyzer para Rust). Los diagnosticos del
panel de Kate tambien se muestran si proceden de otras herramientas.

Este complemento utiliza el modelo interno de diagnosticos de Kate; esta
probado con Kate 26.12.0 y puede requerir cambios en otras versiones.
### Es un trozo de codigo

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
ctest --test-dir build --output-on-failure
sudo cmake --install build
```
