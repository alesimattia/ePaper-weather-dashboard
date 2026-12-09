#!/usr/bin/env python3
"""
Reset della board appena il Serial Monitor di VS Code riapre la porta dopo un upload.

Lo lancia l'estensione Arduino di VS Code come comando "postbuild" di
.vscode/arduino.json dopo ogni build riuscita, con la modalità in VSCA_BUILD_MODE
e la porta in VSCA_SERIAL; fuori dagli upload esce subito.

esptool chiude l'upload con "--after hard-reset", quindi il firmware parte prima
che l'estensione riapra il monitor e i primi istanti del log si perdono. Lo script
si stacca dall'estensione, che aspetta la sua fine prima di riaprire il monitor,
attende che la porta passi da libera ad aperta e resetta il chip con l'impulso su
RTS dell'hard reset di esptool: il log riparte dal bootloader con il monitor già
collegato. Se entro ATTESA_MAX_S nessuno apre la porta non fa niente, e il
firmware resta quello già avviato dal reset di esptool.
"""
import fcntl
import os
import struct
import subprocess
import sys
import termios
import time

ATTESA_MAX_S = 10       # finestra in cui il monitor deve aprire la porta
ASSESTAMENTO_S = 0.3    # il monitor imposta DTR e RTS subito dopo l'apertura
IMPULSO_S = 0.1         # EN basso quanto nell'hard reset di esptool
POLL_S = 0.05
LSOF = "/usr/sbin/lsof"  # il postbuild gira con il solo PATH di default di bash


def porta_aperta(porta):
    """True se almeno un processo tiene aperta la porta."""
    esito = subprocess.run([LSOF, "-t", porta], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return esito.returncode == 0


def attendi(porta, aperta, scadenza):
    """Attende che la porta sia aperta (o libera) entro scadenza, in time.monotonic(); True se è successo."""
    while time.monotonic() < scadenza:
        if porta_aperta(porta) == aperta:
            return True
        time.sleep(POLL_S)
    return False


def segnale(fd, richiesta, linea):
    """Attiva (TIOCMBIS) o disattiva (TIOCMBIC) una linea di controllo modem della porta."""
    fcntl.ioctl(fd, richiesta, struct.pack("I", linea))


def reset(porta):
    """
    Impulso su EN col circuito di auto-reset della board: DTR inattivo e RTS attivo
    tengono EN basso, poi entrambi inattivi lasciano IO0 alto e il chip si avvia
    normalmente. Apre la porta senza flock, quindi accanto al monitor che la tiene.
    """
    fd = os.open(porta, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        segnale(fd, termios.TIOCMBIC, termios.TIOCM_DTR)
        segnale(fd, termios.TIOCMBIS, termios.TIOCM_RTS)
        time.sleep(IMPULSO_S)
        segnale(fd, termios.TIOCMBIC, termios.TIOCM_RTS)
    finally:
        os.close(fd)


def main():
    """Filtra la modalità, si stacca dall'estensione e resetta la board all'apertura della porta."""
    modo = os.environ.get("VSCA_BUILD_MODE", "")
    porta = os.environ.get("VSCA_SERIAL")
    if not modo.startswith("Uploading") or not porta:
        return
    print("monitor_reset: reset della board quando il monitor riapre %s (attesa massima %d s)" % (porta, ATTESA_MAX_S))
    sys.stdout.flush()
    if os.fork() > 0:
        return
    # L'estensione aspetta che stdout e stderr si chiudano: il figlio li lascia subito.
    os.setsid()
    nulla = os.open(os.devnull, os.O_RDWR)
    for fd in (0, 1, 2):
        os.dup2(nulla, fd)
    scadenza = time.monotonic() + ATTESA_MAX_S
    if attendi(porta, False, scadenza) and attendi(porta, True, scadenza):
        time.sleep(ASSESTAMENTO_S)
        reset(porta)


if __name__ == "__main__":
    main()
