# Plan de pruebas

## Automáticas

Se ejecutan en GitHub Actions con cada subida.

| Prueba | Qué comprueba |
|---|---|
| `core.buffer` | Escritura, vuelta completa, capacidad exacta, audio sobrescrito, lecturas concurrentes |
| `core.buffer_full_size` | 10 minutos reales en estéreo a 48 kHz, muestra a muestra |
| `core.transport` | Inicio, parada, saltos, loops, tempo, pre-roll, datos ausentes o absurdos |
| `core.capture` | Modos manual y automático, pausa, bypass, mono, cambio de configuración, cola llena |
| `core.regions` | Protección, sobrescritura durante la copia, fallos de disco al principio y a medias, reintentos, tomas largas, cierre |
| `core.realtime` | `process()` no reserva ni libera memoria; coste medio por bloque |
| `plugin.processor` | Salida idéntica bit a bit, buses, estado, render offline, WAV final idéntico |
| `plugin.storage` | Copias incompletas o alteradas rechazadas, fallo real de escritura en Windows, carpeta no válida |
| `plugin.editor` | La interfaz se abre a tres tamaños y deja capturas de pantalla |
| `vst3.host` | El `.vst3` final se carga en un host y su salida es idéntica |
| pluginval, nivel 8 | Validador estándar: editor, hilos, frecuencias y tamaños de bloque |

El núcleo se prueba además con ThreadSanitizer, AddressSanitizer y UndefinedBehaviorSanitizer. La única
excepción es `core.realtime`, que no se puede enlazar con ThreadSanitizer.

## Manuales en el DAW

**Estado: pendiente en FL Studio 2026 y en Cubase 15.** Cubase 13 no está instalado en este equipo.

Usa una copia del proyecto, no el original. Anota la versión del DAW, el buffer y la frecuencia.

| # | Paso | Resultado esperado | FL Studio | Cubase |
|---|---|---|---|---|
| 1 | Escanear plugins | Aparece CRAY LDR - VOCAL FX STUDIO | ☐ | ☐ |
| 2 | Insertarlo en el canal de voz | Abre sin errores y la voz suena igual | ☐ | ☐ |
| 3 | Duplicar la pista, invertir la fase de una y reproducir | Silencio total | ☐ | ☐ |
| 4 | Reproducir 20 s y parar | Una pasada de unos 20 s con la posición y el BPM correctos | ☐ | ☐ |
| 5 | Activar un loop de 1 compás y dejarlo 4 vueltas | 4 pasadas de la misma duración | ☐ | ☐ |
| 6 | Saltar a otro punto mientras reproduce | Una pasada nueva | ☐ | ☐ |
| 7 | Seleccionar una pasada y pulsar SAVE CAPTURE | Pasa a *Protegida*; el WAV suena igual que la voz | ☐ | ☐ |
| 8 | REC con el DAW parado, hablar al micro y STOP | Una captura con esa voz, si el DAW envía la entrada | ☐ | ☐ |
| 9 | REC, PAUSE, REC y STOP | Falta justo lo que sonó durante la pausa | ☐ | ☐ |
| 10 | Quitar AUTO y reproducir | No aparecen pasadas nuevas | ☐ | ☐ |
| 11 | Reproducir más de 10 minutos | La memoria llega a 10:00 y sigue; nada se corta | ☐ | ☐ |
| 12 | Cambiar el buffer y después la frecuencia | Con el buffer se conserva la memoria; con la frecuencia se vacía | ☐ | ☐ |
| 13 | Cambiar el tempo con automatización | Sigue siendo una pasada | ☐ | ☐ |
| 14 | Exportar la canción | El archivo sale bien y no se añaden pasadas | ☐ | ☐ |
| 15 | Cerrar y abrir la ventana varias veces | Sin errores; la captura continúa | ☐ | ☐ |
| 16 | Guardar, cerrar y abrir el proyecto | AUTO conserva su estado; los WAV siguen en la carpeta | ☐ | ☐ |
| 17 | Cerrar el proyecto durante un REC | La toma queda guardada en la carpeta | ☐ | ☐ |

### En qué fijarse

- **FL Studio:** si aparecen pasadas nuevas sin haber saltado ni parado, su posición oscila más de lo que
  tolera el plugin. Anota cuántas aparecen y cada cuánto.
- **FL Studio:** puede que no informe del loop. Entonces las vueltas aparecen como *salto atrás*, que es
  correcto.
- **Cubase:** prueba el paso 8 con *Suspender procesado de plug-ins VST3 cuando no hay señal* activado y
  desactivado.

## Criterios de aceptación de la Fase 1

La sección 22 de la especificación mezcla criterios de captura con otros que la sección 23 asigna a la
Fase 2. Se reparten así:

- **Fase 1:** 1 a 11 (compilación, carga, señal intacta, capturas, memoria, protección, saltos y loops)
  y la parte de 12 que existe (la interfaz muestra datos reales).
- **Fase 2:** 13 (forma de onda), 14 (selección), 15 (preescucha), 16 (sesiones) y 17 (exportación). El
  WAV de las capturas protegidas ya se comprueba en la Fase 1.
- **18** (sin errores críticos conocidos) se aplica a las dos.
