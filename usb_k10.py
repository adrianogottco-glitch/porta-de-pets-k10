"""Mantém uma sessão serial para câmera, cartão e status da K10."""

from contextlib import contextmanager
from threading import Lock
from time import sleep

import serial


_trava = Lock()
_conexao = None


def usb_aberto(porta):
    conexao = _conexao
    return bool(conexao and conexao.is_open and conexao.port == porta)


@contextmanager
def conexao_usb(porta):
    global _conexao
    with _trava:
        if not usb_aberto(porta):
            if _conexao is not None:
                _conexao.close()
            _conexao = None
            nova = serial.Serial(baudrate=115200, timeout=0.2, write_timeout=1.5)
            # DTR/RTS também são usados pelo controlador USB-JTAG para reset.
            nova.dtr = False
            nova.rts = False
            nova.port = porta
            for tentativa in range(4):
                try:
                    nova.open()
                    break
                except serial.SerialException:
                    if tentativa == 3:
                        raise
                    sleep(0.25)
            _conexao = nova
        try:
            yield _conexao
        except serial.SerialException:
            _conexao.close()
            _conexao = None
            raise
