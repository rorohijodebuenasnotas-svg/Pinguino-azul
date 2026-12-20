# Scrcpy + Intel XeSS Launcher (Linux Nativo: C + Python)

Launcher de escritorio para Linux sin dependencias web ni de navegador. El motor principal esta escrito en C (`c_src/`) y la interfaz de escritorio en Python (`launcher.py`).

## Caracteristicas

- **Selector superior de carpetas descomprimidas**:
  - **Carpeta `scrcpy`**: valida `scrcpy`, `scrcpy-server`, `adb` y detecta la version instalada.
  - **Carpeta `Intel XeSS SDK`**: inspecciona `xess_vk.h` / `xess_fg.h` / `libxess.so` / `libxess_fg.so` y carga las librerias dinamicamente via `dlopen`.
- **Deteccion automatica de depuracion por USB (`adb devices -l`)**: lista dispositivos conectados por USB, muestra si estan listos (`device`) o pendientes de autorizacion (`unauthorized`), y habilita el boton **INICIAR** al seleccionar un dispositivo listo.
- **Reescalado y Frame Generation**:
  - Configuracion de presets XeSS (`Ultra Quality`, `Quality`, `Balanced`, `Performance`, `Ultra Performance`) y activacion de **Frame Generation**.
  - Incluye estimacion de vectores de movimiento por flujo optico en C (`sx_estimate_motion_vectors`) e interpolacion de cuadros (`sx_xess_interpolate_frame`) para trabajar sobre video 2D de `scrcpy` cuando no existen buffers de profundidad/movimiento de un motor 3D, o cuando el SDK descomprimido solo contiene binarios Windows `.dll`.
- **Modulo visual de mapeo de teclas**:
  - Editor interactivo sobre la pantalla del celular (`Vertical` / `Horizontal`) para colocar botones **Tap**, **Joystick WASD** y **Camara / Mouse Aim** (`TAB`).
  - Traduccion directa a mensajes binarios `SC_CONTROL_MSG_TYPE_INJECT_TOUCH_EVENT` del protocolo `scrcpy` en C.

## Compilacion y uso

```bash
make
make test
python3 launcher.py
```

Si `tkinter` no esta instalado en tu distribucion Linux:
- Ubuntu/Debian: `sudo apt install python3-tk`
- Fedora: `sudo dnf install python3-tkinter`
- Arch: `sudo pacman -S tk`
