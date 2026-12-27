#!/bin/sh
# WiiU-nx: the build window on Linux and macOS (WiiU-nx.command, for a double-click in Finder, runs this). Run it: ./WiiU-nx.sh
# Finds a Python 3.10 or newer, makes a virtual environment for the window in ~/.WiiU-nx/venv with its libraries (Flet, Pillow)
# the first time, and opens the window. What it tried goes to launcher.log beside this file.
# On Linux the window is Flet's light client (flet-desktop-light: no audio or video, which the window doesn't use; the full one
# needs libmpv.so.1, which Ubuntu 24.04 no longer has): it needs GTK 3 (Debian/Ubuntu: sudo apt install libgtk-3-0), and the
# venv needs Python's venv module (Debian/Ubuntu: sudo apt install python3-venv).
cd "$(dirname "$0")" || exit 1
HERE=$(pwd)
LOG="$HERE/launcher.log"
VENV="${THREEDS_NX_VENV:-$HOME/.WiiU-nx/venv}"
FLET=0.28.3
if [ "$(uname)" = Darwin ]; then DESKTOP=flet-desktop; else DESKTOP=flet-desktop-light; fi
echo "WiiU-nx launcher, $(date)" > "$LOG"
case "${LC_ALL:-${LC_MESSAGES:-$LANG}}" in es*) ES=1 ;; *) ES= ;; esac
say() { if [ -n "$ES" ]; then echo "$2"; else echo "$1"; fi; }

PY=
for c in python3.13 python3.12 python3.11 python3.10 python3 python; do
    p=$(command -v "$c" 2>/dev/null) || continue
    if "$p" -c 'import sys; sys.exit(sys.version_info < (3, 10))' 2>/dev/null; then
        PY=$p
        echo "found $p: Python $("$p" -c 'import sys; print(sys.version.split()[0])')" >> "$LOG"
        break
    fi
    echo "too old or not usable: $p" >> "$LOG"
done
if [ -z "$PY" ]; then
    echo "no Python 3.10 or newer found" >> "$LOG"
    if [ "$(uname)" = Darwin ]; then
        say "No Python 3.10 or newer was found (the system's is older). Install it from https://www.python.org/downloads/ or with Homebrew (brew install python), then open this again." \
            "No se encontró Python 3.10 o más nuevo (el del sistema es más viejo). Instálalo desde https://www.python.org/downloads/ o con Homebrew (brew install python) y vuelve a abrir esto."
    else
        say "No Python 3.10 or newer was found. Install it (Debian/Ubuntu: sudo apt install python3 python3-venv) and run this again." \
            "No se encontró Python 3.10 o más nuevo. Instálalo (Debian/Ubuntu: sudo apt install python3 python3-venv) y vuelve a ejecutar esto."
    fi
    exit 1
fi

if [ ! -x "$VENV/bin/python" ]; then
    say "Making the window's Python environment in $VENV (only the first time)..." "Creando el entorno de Python de la ventana en $VENV (solo la primera vez)..."
    mkdir -p "$(dirname "$VENV")"
    if ! "$PY" -m venv "$VENV" >> "$LOG" 2>&1; then
        say "Python's venv module is missing (Debian/Ubuntu: sudo apt install python3-venv). Details in launcher.log." \
            "Falta el módulo venv de Python (Debian/Ubuntu: sudo apt install python3-venv). Detalles en launcher.log."
        rm -rf "$VENV"
        exit 1
    fi
fi
VPY="$VENV/bin/python"
echo "using: $VPY" >> "$LOG"
if ! "$VPY" -c "import flet, flet_desktop, PIL" >/dev/null 2>&1; then
    say "Installing the WiiU-nx window (Flet $FLET, Pillow), only the first time. It may take a few minutes..." \
        "Instalando la ventana de WiiU-nx (Flet $FLET, Pillow), solo la primera vez. Puede tardar unos minutos..."
    "$VPY" -m pip install --disable-pip-version-check "flet==$FLET" "$DESKTOP==$FLET" pillow >> "$LOG" 2>&1
    echo "pip install: exit code $?" >> "$LOG"
fi
if "$VPY" -c "import flet, flet_desktop" >/dev/null 2>&1; then
    GUI=tools/switch/gui_material.py
elif "$VPY" -c "import tkinter" >/dev/null 2>&1; then
    say "Flet could not be installed: opening the classic window. Details in launcher.log." \
        "No se pudo instalar Flet: se abre la ventana clásica. Detalles en launcher.log."
    GUI=tools/switch/gui.py
else
    say "Flet could not be installed (details in launcher.log)." "No se pudo instalar Flet (detalles en launcher.log)."
    exit 1
fi
echo "opening $GUI" >> "$LOG"
[ -n "$THREEDS_NX_LAUNCHER_TEST" ] && { cat "$LOG"; exit 0; }
exec "$VPY" "$GUI" "$@"
