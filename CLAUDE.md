# CRAY LDR - VOCAL FX STUDIO

Plugin VST3 comercial (Windows x64) que captura la voz que pasa por el canal del DAW, recupera
fragmentos y, en fases posteriores, les aplica efectos creativos. Habla con el usuario en español.

- **JUCE 8.0.6** (fijado en `CMakeLists.txt`), **C++17**, CMake, Visual Studio 2022.
- DAW objetivo: FL Studio 2026 (26.x) y Cubase. El usuario tiene instalado Cubase **15**, no 13.

## Estado

- Fase 0 (auditoría): hecha. Ver `docs/CHANGELOG.md`.
- Fase 1 (captura): código y pruebas escritos, **sin compilar ni ejecutar**. No está terminada hasta
  que GitHub Actions pase y el usuario pruebe el plugin en FL Studio y Cubase.
- Fase 2 (timeline, preescucha, sesiones): sin empezar. No la empieces antes de validar la Fase 1.

Actualiza esta sección cuando cambie, y solo con resultados que hayas visto.

## Compilar y probar

El PC del usuario no tiene compilador, CMake ni Git. Eligió compilar con GitHub Actions
(`.github/workflows/build.yml`). No instales herramientas sin preguntar. El procedimiento está en
`.claude/skills/build-and-verify/SKILL.md`.

```powershell
cmake --preset windows
cmake --build --preset release --parallel
ctest --preset release
```

Solo el núcleo, sin JUCE: `cmake --preset core-only`, `cmake --build build/core`, `ctest --test-dir build/core`.

## Estructura

- `Source/Capture`: núcleo de captura. C++17 estándar, **sin JUCE**, para probarlo en segundos.
- `Source/Storage`: interfaz `RegionStorage` (sin JUCE) y su implementación en WAV.
- `Source/Plugin`: procesador, editor y punto de entrada del VST3.
- `Source/UI`: panel de captura.
- `Tests`: pruebas del núcleo, del plugin con JUCE y un host VST3 mínimo.

## Reglas del hilo de audio

Afectan a `VocalFxProcessor::processBlock` y a todo lo que llama: `CaptureEngine::process`,
`TransportTracker`, `CircularAudioBuffer::write`, `SpscQueue::push` y `TripleBuffer::publish`.

- Nada de memoria dinámica, mutex, archivos, esperas, registros ni GUI.
- El audio nunca se modifica: el buffer se pasa como `const`.
- No llames a `suspendProcessing`: JUCE envía silencio mientras dura.
- Cualquier operación nueva debe quedar cubierta por `Tests/RealtimeSafetyTests.cpp`.
- No cambies el orden de las operaciones atómicas sin leer `docs/CAPTURE_ENGINE.md` y actualizarlo.

## Convenciones

- Los frames se guardan en `std::int64_t`. Un frame es una muestra de cada canal.
- Referencia de captura y posición de proyecto son cosas distintas. No las mezcles.
- Lo que el host no dice se queda vacío en un `std::optional`. Nunca se inventa.
- Un error de captura se muestra con su motivo. Nunca se sustituye por silencio.
- Código y comentarios en inglés; textos de la interfaz en español, salvo REC, STOP, PAUSE, AUTO y
  SAVE CAPTURE. Usa `text (...)` para literales con acentos: `juce::String` no acepta UTF-8 directo.
- Estilo JUCE: 4 espacios, llaves en línea propia y espacio antes de los paréntesis.
