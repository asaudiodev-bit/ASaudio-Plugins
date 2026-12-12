# ASaudio Plugins

Plugins VST3 de ASaudio: **Pegote**, **MidSideControl**, **Chimichurri**, **Summing** y **HeatStage**.

Cada carpeta tiene su `.jucer`, `Source/` y (si hace falta) `Resources/`. Lo demas (`Builds/`, `JuceLibraryCode/`) lo genera Projucer.

## Estructura que esperan los .jucer

Los `.jucer` usan rutas relativas `../../Libraries/...` y `../../Juce/JUCE/...`:

```
<carpeta raiz>/
  Libraries/        <- repo privado asaudiodev-bit/ASaudio-UI (ASaudioUI + ASaudioUI_Showcase)
  Juce/JUCE/        <- JUCE 9.0.4
  <este repo>/
    Pegote/Pegote.jucer
    ...
```

En local (`C:\Users\Soto\Documents\Programacion`) ya es asi. En GitHub Actions el workflow arma la misma estructura.

## Build de Mac (GitHub Actions)

Workflow: `.github/workflows/mac-vst3.yml`. Compila los 5 plugins como VST3 universal (arm64 + x86_64) y deja un zip por plugin en los *artifacts* de la ejecucion.

Hace falta un secret en este repo (Settings -> Secrets and variables -> Actions):

- `ASAUDIO_UI_TOKEN`: token fine-grained con permiso **Contents: Read-only** sobre `asaudiodev-bit/ASaudio-UI`.

Los binarios salen con firma ad-hoc (sirven para probar). Para distribuirlos hay que firmar y notarizar con una cuenta de Apple Developer.

## Actualizar la copia limpia

Los proyectos de trabajo siguen en sus carpetas originales. Para actualizar esta copia desde ellos, ejecutar `Sincronizar-ParaGithub.bat` (esta en la carpeta `Programacion`, fuera de este repo).
