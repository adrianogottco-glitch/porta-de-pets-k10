"""Leitura e operações pelo USB no cartão de fotos da K10."""

import http.client
import ipaddress
import json
import re
from dataclasses import dataclass
from time import monotonic, sleep

from rede import CONFIG, ip_privado
from usb_k10 import conexao_usb

NOME_FOTO = re.compile(r"[a-z0-9_-]{1,58}\.(?:bmp|jpe?g|png)", re.I | re.ASCII)


def pedir(caminho, limite):
    dados = json.loads(CONFIG.read_text(encoding="utf-8"))
    if not ip_privado(dados.get("ip", "")):
        raise OSError("A leitura do cartão por Wi-Fi requer um IP privado na K10.")
    endereco = str(ipaddress.IPv4Address(dados["ip"]))
    conexao = http.client.HTTPConnection(endereco, 8080, timeout=3)
    try:
        conexao.request("GET", caminho, headers={"X-Portinha-Key": dados["chave"]})
        resposta = conexao.getresponse()
        if resposta.status == 503:
            raise OSError("Cartão microSD indisponível na K10.")
        if resposta.status != 200:
            raise OSError(f"A K10 respondeu com código {resposta.status}.")
        corpo = resposta.read(limite + 1)
        if len(corpo) > limite:
            raise OSError("A resposta da K10 ultrapassou o tamanho esperado.")
        return corpo
    finally:
        conexao.close()


def abrir_usb(porta):
    import serial

    for tentativa in range(5):
        try:
            return serial.Serial(porta, 115200, timeout=0.2, write_timeout=1.5)
        except serial.SerialException:
            if tentativa == 4:
                raise
            sleep(0.25)


@dataclass
class FotoCartao:
    name: str
    porta: str
    rede: bool
    dados: bytes | None = None

    def read_bytes(self):
        if self.dados is not None:
            return self.dados
        if self.rede:
            return pedir(f"/photo?nome={self.name}", 2097152)
        with conexao_usb(self.porta) as usb:
            usb.write(f"D{self.name}\n".encode("ascii"))
            limite = monotonic() + 5
            while monotonic() < limite:
                linha = usb.readline(128).strip()
                if linha == b"SD_ERRO":
                    raise OSError("A K10 não conseguiu abrir essa foto. O arquivo pode estar vazio ou ilegível.")
                if linha.startswith(b"BMP,"):
                    tamanho = int(linha[4:])
                    if not 0 < tamanho <= 2097152:
                        raise OSError("Tamanho de foto inválido.")
                    dados = bytearray()
                    limite = monotonic() + 18
                    while len(dados) < tamanho and monotonic() < limite:
                        dados.extend(usb.read(min(4096, tamanho - len(dados))))
                    if len(dados) == tamanho:
                        return bytes(dados)
                    break
        raise OSError("A transferência da foto pelo USB ficou incompleta.")


def listar_cartao(porta):
    try:
        dados = pedir("/card", 524288).decode("ascii")
    except (OSError, ValueError, KeyError, http.client.HTTPException):
        return listar_cartao_usb(porta)
    return [FotoCartao(nome, porta, True) for nome in sorted(set(dados.splitlines()), reverse=True)
            if NOME_FOTO.fullmatch(nome)]


def listar_cartao_usb(porta):
    with conexao_usb(porta) as usb:
        usb.write(b"L")
        prazo = monotonic() + 10
        nomes = set()
        while monotonic() < prazo:
            linha = usb.readline(128).strip()
            if linha == b"SD_INDISPONIVEL":
                raise OSError("Insira o microSD na K10 e reinicie a placa.")
            if linha == b"SD_FIM":
                return [FotoCartao(nome, porta, False) for nome in sorted(nomes, reverse=True)]
            if linha.startswith(b"SD,"):
                nome = linha[3:].decode("ascii", errors="replace")
                if NOME_FOTO.fullmatch(nome):
                    nomes.add(nome)
        raise OSError("A K10 não respondeu com a lista de fotos.")


def capturar_cartao_usb(porta):
    with conexao_usb(porta) as usb:
        usb.write(b"F")
        prazo = monotonic() + 6
        while monotonic() < prazo:
            linha = usb.readline(128).strip()
            if linha == b"CAPTURA_OK":
                break
            if linha == b"SD_INDISPONIVEL":
                raise OSError("O cartão microSD está indisponível na K10.")
            if linha == b"CAPTURA_FALHOU":
                raise OSError("A K10 não conseguiu gravar a captura no microSD.")
        else:
            raise OSError("A K10 não confirmou a captura pelo USB.")
    return listar_cartao_usb(porta)


def apagar_cartao_usb(porta, nome):
    if not NOME_FOTO.fullmatch(nome):
        raise ValueError("Nome de foto inválido.")
    with conexao_usb(porta) as usb:
        usb.write(f"X{nome}\n".encode("ascii"))
        prazo = monotonic() + 3
        while monotonic() < prazo:
            linha = usb.readline(128).strip()
            if linha == b"SD_APAGADA":
                return True
            if linha == b"SD_ERRO":
                return False
    raise OSError("A K10 não confirmou a exclusão. Atualize a galeria para conferir.")
