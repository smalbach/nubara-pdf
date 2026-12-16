# Nubara PDF

Edita archivos PDF de forma sencilla, sin conexión a internet y sin cuentas. Es una app nativa en cada sistema:

| Sistema | Tecnología | Carpeta |
| --- | --- | --- |
| macOS 14 o posterior | Swift, AppKit y SwiftUI | `Sources/`, `Tests/` |
| Windows 10 u 11 y Linux | C++ 20 y Qt 6 | `qt/` |

## Funciones

- Cambiar, borrar y añadir textos, conservando la fuente original cuando es posible.
- Firmar con un trazo, tu nombre o una foto de tu firma, a la que se le quita el fondo.
- Colocar imágenes, y mover o eliminar las que ya trae el PDF.
- Eliminar, reordenar, girar, duplicar, insertar y extraer páginas. Unir PDF.
- Resaltar, dibujar, formas, corrector y censura que elimina de verdad el contenido.
- Buscar y reemplazar, rellenar formularios, proteger con contraseña, imprimir y exportar como imagen.

## Instalar

Descarga el archivo de tu sistema en la sección *Releases*:

- **Windows**: `NubaraPDF-…-Windows-x64.exe` (instalador) o `.zip` (portátil: abre `bin\nubarapdf.exe`).
- **Debian 13, Ubuntu 25.04 o posteriores**: `nubarapdf_….deb`.
- **Otros Linux** (desde Ubuntu 22.04): `NubaraPDF-…-Linux-….tar.gz`; abre `bin/nubarapdf`. Necesita `libxcb-cursor0`.
- **macOS**: `NubaraPDF-macOS.zip`.

Los programas no llevan firma de desarrollador, así que Windows y macOS muestran un aviso la primera vez. En macOS: Ajustes del Sistema > Privacidad y seguridad > Abrir igualmente. En Windows: Más información > Ejecutar de todas formas.

## Compilar

**macOS** (bastan las Command Line Tools):

    ./build.sh      # crea "build/Nubara PDF.app"
    ./test.sh       # pruebas del motor

**Windows y Linux** (Qt 6.5 o posterior con el módulo Qt Pdf, CMake y un compilador de C++ 20):

    cmake -S qt -B build-qt -DCMAKE_BUILD_TYPE=Release
    cmake --build build-qt
    ctest --test-dir build-qt

**Paquete .deb, con Docker**:

    docker build -t nubarapdf-qt qt
    docker run --rm -v "$PWD:/src:ro" -v "$PWD/build:/out" nubarapdf-qt bash /src/qt/packaging/deb.sh

La interfaz se prueba sola con eventos simulados:

    nubarapdf --selftest entrada.pdf imagen.png carpeta_salida

GitHub Actions compila y prueba los tres sistemas con cada cambio. Al subir una etiqueta `v1.0.0` publica los instaladores.

## Límites

- El texto se edita por líneas; no se redistribuyen párrafos.
- Si la fuente incrustada no tiene una letra, la línea se reescribe con la fuente instalada más parecida.
- Censurar elimina texto y píxeles de imagen, no dibujos vectoriales: esos solo quedan tapados.
- La firma es visual, no un certificado digital.

## Licencia

[MIT](LICENSE). Las bibliotecas usadas tienen las suyas: [LICENCIAS-DE-TERCEROS.md](LICENCIAS-DE-TERCEROS.md).
