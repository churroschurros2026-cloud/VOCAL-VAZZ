# VOCAL VAZZ 0.1

## Obtener el VST3 sin instalar herramientas
1. Creá un repositorio en GitHub y subí el contenido de esta carpeta (incluida la carpeta oculta .github).
2. En la pestaña Actions, abrí "build" y tocá "Run workflow".
3. Descargá VOCAL-VAZZ-VST3 y copiá "VOCAL VAZZ.vst3" a C:\Program Files\Common Files\VST3
4. En Reaper: Options > Preferences > VST > Re-scan.

## Compilar en tu PC (Visual Studio 2022 con C++, CMake y Git)
    cmake -B build -A x64
    cmake --build build --config Release

Si la compilación falla, copiá el primer error completo.
