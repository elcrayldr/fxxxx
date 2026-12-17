# Cambios e informes de fase

## Fase 1: núcleo de captura (0.1.0) - en curso

**Estado a 17-12-2026: código y pruebas escritos. Nada compilado ni ejecutado todavía.**

| Apartado | Situación |
|---|---|
| Compilación | Pendiente: se hará en GitHub Actions |
| Pruebas automáticas | Escritas, sin ejecutar |
| VST3 | No existe todavía |
| FL Studio 2026 y Cubase 15 | Pendiente de prueba manual |

### Implementado en código

- Procesador VST3 mono y estéreo que no modifica la señal.
- Memoria circular de 10 minutos con detección de audio sobrescrito.
- Captura automática y manual, independientes y simultáneas.
- Seguimiento de saltos, loops, tempo, compás y datos ausentes.
- Regiones protegidas en WAV float32 verificado, con metadatos en JSON.
- Panel con controles, memoria, entrada, transporte, pasadas y capturas.

### Revisión independiente del código

Dos revisiones, una de concurrencia y otra de compilación, y una segunda vuelta de ambas sobre las
correcciones. Se hicieron leyendo el código, sin ejecutarlo.
Corregido, con prueba automática salvo donde se indica:

- Un fallo de disco a mitad de una toma borraba lo ya copiado. Ahora se guarda como *Incompleta*. Las
  copias terminadas que no se pueden verificar tampoco se borran.
- Un segundo intento más corto ocultaba la copia incompleta más larga.
- Reintentar en el momento justo podía acceder a memoria liberada y cerrar el DAW (sin prueba específica).
- La verificación de una toma larga retrasaba las demás copias, que podían perderse.
- Un render offline a otra frecuencia vaciaba la memoria.
- Al llenarse la cola de eventos, el último segmento podía incluir audio ajeno.
- Una pasada cambiaba de identificador al caducar su primer segmento y se perdía la selección.
- Un pre-roll más corto que un bloque parecía un salto. Un cambio de tempo en parada no se detectaba.
- REC pulsado sin audio del DAW empezaba solo más tarde (sin prueba: es parte del panel).
- Las pruebas de tiempo real no se podían enlazar con ThreadSanitizer (cambio en CMake).

### Interpretaciones de la especificación

- **SAVE CAPTURE** guarda la pasada seleccionada de la memoria. Las tomas manuales no lo necesitan,
  porque STOP ya las protege.
- **Cambios de tempo:** cierran el segmento, como pide la sección 7.2, pero no separan la pasada.
- **Cubase:** el objetivo escrito es Cubase 13 y el equipo tiene Cubase 15. Se probará en el 15.

## Fase 0: auditoría del entorno - 17-12-2026

### Equipo

| Elemento | Resultado |
|---|---|
| Sistema | Windows 10 Pro 64 bits (19045), 8 hilos, 31,8 GB de RAM, 21 GB libres en C: |
| Visual Studio, MSVC, SDK de Windows | No instalados |
| CMake, CTest, Ninja, Git | No instalados |
| JUCE y VST3 SDK | Sin copia local; se descargan al configurar |
| FL Studio | 2026 (26.2.0.5858) |
| Cubase | 15.0.10; Cubase 13 no está instalado |

### Código existente

No había ningún proyecto ni compilación anterior de Vocal FX Studio. Otros plugins CRAY LDR del equipo
usan JUCE 8.0.6 y se compilan en GitHub Actions con `windows-2022`, la misma combinación que este. No se
ha modificado ninguno.

### Decisión

Compilar con GitHub Actions, sin instalar herramientas en el equipo (decisión del usuario).

### Pendiente antes de vender el plugin

- Elegir la licencia de JUCE 8: AGPLv3 o comercial.
- Cumplir la licencia del VST3 SDK de Steinberg.
- Firmar el plugin y su instalador, para evitar avisos de Windows.
