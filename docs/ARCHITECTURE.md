# Arquitectura

## Vista general

```text
DAW ──► VocalFxProcessor::processBlock ──► DAW   (el audio sale idéntico)
              │ lee, nunca escribe
              ▼
        CaptureEngine ── TransportTracker          hilo de audio
              │
        CaptureStream                              memoria compartida sin bloqueos
          ├ CircularAudioBuffer   muestras
          ├ SpscQueue             eventos: segmentos y tomas
          └ TripleBuffer          estado actual
              │
        CaptureManager                             hilo de trabajo
              │                    ▲
        RegionStorage              │ getView(), protectPass(), retryRegion()
              │                    │
        WavRegionStorage      CapturePanel         hilo de mensajes
              │
        .wav + .json
```

## Responsabilidades

| Módulo | Qué hace | Hilo |
|---|---|---|
| `CircularAudioBuffer` | Guarda los últimos N frames y detecta lecturas de audio ya sobrescrito | Escribe audio, lee trabajo |
| `TransportTracker` | Compara cada bloque con lo esperado y clasifica las discontinuidades | Audio |
| `CaptureEngine` | Decide si el bloque se guarda y anuncia límites de segmentos y tomas | Audio |
| `CaptureStream` | Agrupa lo que comparten los hilos para una configuración de audio | Todos |
| `CaptureManager` | Recibe los eventos, agrupa pasadas y copia regiones fuera de la memoria | Trabajo y mensajes |
| `RegionStorage` | Interfaz: dónde se guardan las regiones | Trabajo |
| `WavRegionStorage` | WAV float32 verificado y metadatos en JSON | Trabajo |
| `VocalFxProcessor` | Une el host con la captura: buses, transporte, estado, bypass | Host |
| `CapturePanel` | Controles y estado real de la captura | Mensajes |

## Decisiones

**El núcleo no usa JUCE.** `Source/Capture` es C++17 estándar. Así se prueba en segundos y, en Linux,
con ThreadSanitizer, que no existe para Visual Studio. Es la forma más directa de comprobar la
concurrencia.

**Una sola memoria para los dos modos.** La captura manual y la automática escriben el mismo flujo una
vez. Una toma manual es una lista de tramos de ese flujo, por lo que pausarla no afecta a la automática.

**Una toma manual se copia mientras se graba.** El hilo de trabajo va por detrás del audio y lo pasa a
disco, así que una toma puede durar más que la memoria circular.

**Una configuración, un `CaptureStream`.** Si cambia la frecuencia de muestreo o el número de canales,
se crea otro. Las regiones a medio copiar mantienen vivo el anterior; el resto de su audio se pierde.
Si el host vuelve a preparar el plugin sin cambios, o para un render offline, la memoria se conserva.

**Copiar, releer, comparar y renombrar.** El audio se escribe en un archivo `.part`, se relee, se
compara su huella con la del original y solo entonces pasa a ser `.wav`. Nunca se escribe sobre una
captura anterior.

## Cambios respecto a la estructura propuesta

- `CaptureStream` y `LockFree.h` son nuevos: reúnen todo lo que cruza entre hilos en un solo lugar.
- `AudioCache` y `AudioFileManager` pasan a ser `RegionStorage` y `WavRegionStorage`.
- `SessionManager`, `RecoveryManager`, `Timeline`, `DSP`, `Sequencer`, `Render` y `Export` no existen
  todavía. Se crearán en su fase en lugar de dejar archivos vacíos.

## Archivos de una captura

```text
Documentos\CRAY LDR\Vocal FX Studio\Captures\
  20261217-153012_Captura 001_1a2b3c4d.wav     float32, frecuencia y canales originales
  20261217-153012_Captura 001_1a2b3c4d.json    metadatos, "formatVersion": 1
```

El JSON divide la región en `slices`. Cada uno tiene su posición de proyecto, tempo, compás y pasada.
Un dato que el DAW no dio aparece como `null`. Si se perdió algún metadato, `metadataComplete` es
`false`. Si la copia se cortó, `incompleteReason` dice por qué; si está entera, es `null`.
