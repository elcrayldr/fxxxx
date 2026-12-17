# CRAY LDR - VOCAL FX STUDIO

Plugin VST3 para Windows x64 que captura la voz que pasa por un canal del DAW y permite recuperar lo
que ya sonó.

**Estado:** Fase 1 (núcleo de captura), versión 0.1.0. El código está escrito, pero todavía no se ha
compilado ni probado. El primer resultado real será el de GitHub Actions.

## Qué hace la versión 0.1

- Deja pasar el audio sin cambiar ni un bit.
- Guarda en RAM los últimos 10 minutos mientras el DAW reproduce (**AUTO**).
- Graba tomas manuales con **REC**, **PAUSE** y **STOP**, también con el DAW parado y sin límite de
  10 minutos.
- Separa el audio en pasadas: cada inicio, salto o repetición de loop es una pasada distinta.
- **SAVE CAPTURE** protege la pasada seleccionada. También se pueden guardar los últimos 10 o 30 s.
- Cada captura protegida es un WAV float32 comprobado, con un JSON de metadatos al lado, en
  `Documentos\CRAY LDR\Vocal FX Studio\Captures`.

Todavía no tiene forma de onda, edición, preescucha, sesiones ni efectos. Las capturas protegidas
siguen en el disco al cerrar el proyecto, pero la lista del plugin empieza vacía al volver a abrirlo.

## Compilar con GitHub Actions

1. Crea un repositorio **privado** en GitHub y sube el contenido de esta carpeta. No olvides la carpeta
   `.github`: sin ella no se compila nada.
2. Abre la pestaña **Actions** y espera a que termine *Build and test*.
3. Descarga `CRAY-LDR-VOCAL-FX-STUDIO-VST3-Win64` al final de la página de la ejecución.
4. Descomprímelo y copia la carpeta `CRAY LDR - VOCAL FX STUDIO.vst3` **completa** en
   `C:\Program Files\Common Files\VST3`.
5. Vuelve a escanear los plugins en el DAW.

Si algo falla, abre el paso marcado en rojo y copia su texto.

## Compilar en un PC

Hace falta Visual Studio 2022 con C++, CMake 3.22 o posterior y Git.

```powershell
cmake --preset windows
cmake --build --preset release --parallel
ctest --preset release
```

## Documentación

- [Arquitectura](docs/ARCHITECTURE.md)
- [Motor de captura y concurrencia](docs/CAPTURE_ENGINE.md)
- [Plan de pruebas y lista para FL Studio y Cubase](docs/TEST_PLAN.md)
- [Cambios e informe de fase](docs/CHANGELOG.md)
