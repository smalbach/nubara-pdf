#!/bin/bash
# Builds, tests and packages the .deb. Runs inside the image of qt/Dockerfile, with the project in /src and the result in /out.
set -euo pipefail
export LANG=C.UTF-8
cmake -S /src/qt -B /tmp/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build /tmp/build
ctest --test-dir /tmp/build --output-on-failure
(cd /tmp/build && cpack)
apt-get install -y --no-install-recommends /tmp/build/*.deb
xvfb-run -a -s "-screen 0 1400x1000x24" nubarapdf --selftest /src/qt/tests/data/contrato.pdf /src/qt/tests/data/firma.png /tmp/capturas
cp /tmp/build/*.deb /out/
