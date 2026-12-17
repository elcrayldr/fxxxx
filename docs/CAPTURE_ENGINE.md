# Motor de captura

## 1. Dos referencias temporales

- **Frame de captura:** frames recibidos por el plugin, guardados o no. Solo crece.
- **Frame de anillo:** frames guardados en la memoria circular. Solo crece.
- **Posición de proyecto:** la que da el DAW. Puede saltar, repetirse o faltar.

Dentro de un segmento las tres avanzan a la vez. Por eso un segmento termina en cuanto una de ellas
deja de ser continua.

## 2. Memoria circular

La memoria se divide en páginas de 4096 frames. Hay una página más de las necesarias, para que la que
se está reescribiendo no reste capacidad: los últimos 10 minutos completos están siempre disponibles.

Toda la memoria se reserva y se toca al preparar el plugin. Ocupa lo previsto en la especificación: unos
220 MiB en estéreo a 48 kHz.

### Protocolo

Cada página tiene una sola etiqueta atómica de 64 bits:

```text
etiqueta = (número de página lógica + 1) << 16 | frames listos
```

**Escritura (hilo de audio)**

1. Al entrar en una página nueva, escribe la etiqueta con 0 frames listos (`relaxed`) y una barrera
   `release`. La página antigua queda anulada antes de tocar sus muestras.
2. Copia las muestras (`relaxed`).
3. Publica la etiqueta con los frames listos (`release`).

**Lectura (cualquier otro hilo)**

1. Lee la etiqueta (`acquire`). Si la página es otra, o faltan frames, devuelve el motivo.
2. Copia las muestras (`relaxed`).
3. Pone una barrera `acquire` y vuelve a leer la etiqueta. Si la página cambió, descarta la copia.

### Por qué es correcto

- **Muestras visibles:** la lectura `acquire` de la etiqueta ve todo lo escrito antes de su publicación
  `release`.
- **Sobrescritura detectada:** si el lector ve una sola muestra nueva, la barrera `release` del escritor
  y la `acquire` del lector garantizan que también ve la etiqueta nueva. La copia se descarta.
- **Sin carreras de datos:** las muestras son `std::atomic<float>`. Leer mientras se escribe es
  comportamiento definido en C++, y en x64 cada acceso es una instrucción normal.
- **Un bloque nunca parece completo sin estarlo:** la identidad y el nivel de llenado viajan en la misma
  etiqueta. El contador total de frames es solo una pista para saber qué pedir.

## 3. Comunicación entre hilos

| Dato | Mecanismo | Productor → consumidor |
|---|---|---|
| Muestras | `CircularAudioBuffer` | Audio → trabajo |
| Límites de segmentos y tomas | `SpscQueue`, 8192 eventos | Audio → quien tenga el mutex del gestor |
| Estado actual | `TripleBuffer` | Audio → quien tenga el mutex del gestor |
| REC, PAUSE, STOP | `SpscQueue`, 64 órdenes | Mensajes → audio |
| AUTO | Parámetro atómico | Mensajes → audio |

El mutex de `CaptureManager` solo lo usan el hilo de trabajo, el de mensajes y el que prepara el plugin.
**El hilo de audio nunca lo toca.**

El hilo de audio publica cada evento **antes** que el audio que le sigue. El consumidor lee primero hasta
dónde llega el audio y después vacía la cola. Así, cuando ve un frame, ya conoce todos los límites
anteriores y no puede copiar audio posterior a un STOP.

Si la cola se llena, se pierden metadatos, no audio:

1. El hilo de audio guarda en `metadataLostSince` el frame del primer evento perdido, también antes de
   publicar el audio que sigue. Desde ese frame, el gestor no atribuye audio al segmento abierto.
2. El siguiente evento que cabe lleva el mismo frame en `lostSince`. El gestor cierra ahí el segmento. La
   marca se borra **después** de encolarlo, así que quien ya no ve la marca sí ve el evento.
3. El siguiente bloque abre un segmento nuevo con el motivo `eventOverflow`.

Siempre quedan 64 huecos reservados para que no se pierda un REC ni un STOP.

## 4. Transporte

`TransportTracker` ve todos los bloques, se guarden o no. Compara la posición del DAW con la esperada
desde el inicio del tramo y tolera 32 frames de redondeo (0,7 ms a 48 kHz).

| Situación | Motivo | ¿Pasada nueva? |
|---|---|---|
| Empieza o se detiene la reproducción | `transportStarted`, `transportStopped` | Sí |
| Salto | `jumpForward`, `jumpBackward`, `rewind` | Sí |
| Repetición de loop | `loopWrap` | Sí, y aumenta `loopIteration` |
| Cambio de tempo o compás | `tempoChanged`, `timeSignatureChanged` | No |
| La posición desaparece o vuelve | `positionLost`, `positionRecovered` | No |

**Loop en mitad de un bloque.** Algunos DAW repiten el loop dentro de un bloque y solo se nota en el
siguiente. Si la longitud del salto coincide con la del loop, el límite se coloca en el frame exacto. Si
no coincide, se deja en el borde del bloque, sin suponer nada.

**DAW que no informan del loop.** La repetición aparece como `jumpBackward`. Cada pasada sigue teniendo
su propio identificador, así que no se mezclan, pero no se numeran como repeticiones.

**Pre-roll.** El adaptador VST3 de JUCE convierte las posiciones negativas en 0. Durante un pre-roll la
posición queda fija mientras el DAW reproduce. Se detecta y se marca como desconocida, también para el
primer bloque. Si el pre-roll dura menos de un bloque, se coloca un límite en el inicio exacto del
proyecto y el tramo anterior queda con posición desconocida.

## 5. Regiones protegidas

1. Se comprueba, con el mutex, que todo el rango sigue en memoria. Si no, se rechaza con el motivo.
2. El hilo de trabajo lo copia en trozos de 16384 frames. Cada lectura pasa por el protocolo anterior.
3. Se cierra el archivo, se relee y se compara con el original. Se hace por partes, alternando con las
   demás copias, para que una toma larga no las retrase hasta que se sobrescriban.
4. La región pasa a *Protegida* y suelta la memoria circular.

**Si la copia falla a medias** (disco lleno o audio sobrescrito), lo ya copiado se verifica y se guarda
como *Incompleta*, con el motivo. Si no se había copiado nada, la región pasa a *Error*. En los dos casos
se puede reintentar mientras todo su audio siga en memoria. Reintentar crea otro archivo; el incompleto
no se borra.

**Si la toma falla mientras se graba,** el panel muestra *LA TOMA HA FALLADO* hasta que se pulsa STOP.

**Disco lleno.** El WAV se escribe sin búfer, para que un trozo contado como copiado esté de verdad en
manos de Windows. `juce::FileOutputStream` rechaza todo después de su primer error, así que el archivo se
vuelve a abrir para poder completar la cabecera. Sin eso, lo ya grabado no se podría leer.

**Si un archivo ya verificado no se puede renombrar,** por ejemplo porque un antivirus lo tiene abierto,
se insiste durante dos segundos.

**Una copia terminada nunca se borra.** Si no se puede verificar o renombrar, se queda como `.part` y
*ABRIR CARPETA* la muestra. Puede ser la única copia de una voz.

Al cerrar el plugin se terminan las copias pendientes. En capturas largas, el DAW puede tardar un
momento en cerrar el proyecto.

## 6. Límites conocidos

- **Si el DAW no llama al plugin, no hay captura.** Ocurre con la suspensión de plugins en silencio de
  Cubase. REC se rechaza con un aviso, para que no empiece solo más tarde. STOP y PAUSE se aplican cuando
  el audio vuelve.
- **Bypass y render offline no se capturan.** El render va más rápido que el tiempo real y llenaría la
  memoria con una copia de la canción. Si usa otra frecuencia de muestreo, la memoria se conserva.
- **REC, PAUSE y STOP actúan en el borde del siguiente bloque,** no en la muestra exacta del clic.
- **Un loop más corto que un bloque** no se separa en todas sus repeticiones.
- **Con cambios de tempo continuos** cada bloque es un segmento. La pasada sigue siendo una sola.
- **Cada instancia reserva su memoria.** A 192 kHz son unos 879 MiB por instancia. Si no hay suficiente,
  el audio sigue pasando y el panel lo indica.
- **La duración de la memoria** (1 a 30 minutos) ya se guarda con el proyecto, pero aún no hay control
  para cambiarla en la interfaz.
