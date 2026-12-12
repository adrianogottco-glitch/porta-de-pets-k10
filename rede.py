"""Configuração local da K10 e leitura da prévia por Wi-Fi."""

import http.client
import ipaddress
import json
import os
import re
import secrets
import subprocess
from contextlib import nullcontext
from io import BytesIO
from pathlib import Path
from time import monotonic, sleep

from PIL import Image
from usb_k10 import conexao_usb


CONFIG = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "PortinhaGatos" / "rede.json"
REDES_PRIVADAS = tuple(ipaddress.IPv4Network(bloco) for bloco in (
    "10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16",
))
ESTADOS_TESTE_GATO = {"INATIVO", "AGUARDANDO", "AUSENTE", "DETECTADO"}


def ip_privado(ip):
    try:
        endereco = ipaddress.IPv4Address(ip)
        return any(endereco in rede for rede in REDES_PRIVADAS)
    except ValueError:
        return False


def fonte_k10_padrao():
    try:
        dados = json.loads(CONFIG.read_text(encoding="utf-8"))
        if ip_privado(dados.get("ip", "")):
            return "K10 por Wi-Fi"
    except (OSError, ValueError):
        pass
    return "UNIHIKER K10"


def ssid_do_pc():
    try:
        dados = subprocess.check_output(
            ["netsh", "wlan", "show", "interfaces"], timeout=3, creationflags=0x08000000
        ).decode("oem", errors="replace")
        nome = re.search(r"^\s*SSID\s*:\s*(.+)$", dados, re.MULTILINE)
        return nome.group(1).strip() if nome else ""
    except (OSError, subprocess.SubprocessError):
        return ""


def provisionar(porta, ssid, senha, conexao=None):
    nome, frase = ssid.encode(), senha.encode()
    if not 1 <= len(nome) <= 32 or len(frase) > 64:
        raise ValueError("Confira o comprimento do nome e da senha da rede.")
    try:
        anterior = json.loads(CONFIG.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        anterior = {}
    chave = anterior.get("chave", "")
    if not isinstance(chave, str) or not re.fullmatch(r"[0-9a-f]{48}", chave):
        chave = secrets.token_hex(24)
    comando = f"W{nome.hex()},{frase.hex()},{chave}\n".encode("ascii")
    contexto = nullcontext(conexao) if conexao is not None else conexao_usb(porta)
    with contexto as usb:
        usb.reset_input_buffer()
        # O endpoint USB-JTAG tem buffers pequenos. Envie a linha em blocos curtos.
        for inicio in range(0, len(comando), 24):
            usb.write(comando[inicio:inicio + 24])
            sleep(0.025)
        limite = monotonic() + 4
        while monotonic() < limite:
            linha = usb.readline(100).strip()
            if linha == b"WIFI_OK":
                salvar_config({"ip": anterior.get("ip", ""), "chave": chave})
                break
            if linha == b"WIFI_CHEIO":
                raise RuntimeError("A K10 já tem duas redes cadastradas. As duas foram preservadas.")
            if linha == b"WIFI_ERRO":
                raise RuntimeError("A K10 não conseguiu salvar a configuração.")
        else:
            raise RuntimeError("A K10 não confirmou a configuração pelo USB.")
        limite = monotonic() + 22
        estado_conexao = ""
        while monotonic() < limite:
            ip = consultar_ip(usb)
            if ip:
                if ip_privado(ip):
                    salvar_config({"ip": ip, "chave": chave})
                return ip
            estado_conexao, _ = estado_usb(usb)
            sleep(0.6)
    raise RuntimeError(f"A rede foi salva. A K10 ainda não recebeu IP ({estado_conexao}).")


def salvar_config(config):
    CONFIG.parent.mkdir(parents=True, exist_ok=True)
    temporario = CONFIG.with_suffix(".tmp")
    temporario.write_text(json.dumps(config), encoding="utf-8")
    temporario.replace(CONFIG)


def consultar_ip(usb):
    usb.write(b"I")
    limite = monotonic() + 1.2
    while monotonic() < limite:
        linha = usb.readline(100).strip()
        if linha.startswith(b"WIFI_IP,"):
            try:
                ip = ipaddress.IPv4Address(linha[8:].decode("ascii"))
            except ValueError:
                return ""
            return str(ip) if not ip.is_unspecified else ""
    return ""


def estado_usb(usb):
    usb.write(b"R")
    limite = monotonic() + 0.75
    while monotonic() < limite:
        linha = usb.readline(128).strip()
        if linha.startswith(b"WIFI_STATUS,"):
            ip, _, rssi = linha[12:].decode("ascii").rpartition(",")
            return ip, int(rssi)
    return "Sem resposta da K10", 0


def consultar_teste_usb(usb):
    usb.write(b"J")
    limite = monotonic() + 1.3
    while monotonic() < limite:
        linha = usb.readline(128).strip()
        if linha.startswith(b"TESTE_GATO,"):
            return linha.split(b",", 1)[1].decode("ascii")
    raise RuntimeError("A K10 não respondeu ao teste de gato pelo USB.")


def pedir_teste_wifi(dados, metodo="GET", sufixo=""):
    conexao = http.client.HTTPConnection(dados["ip"], 8080, timeout=2)
    try:
        conexao.request(metodo, "/cat-test" + sufixo, headers={"X-Portinha-Key": dados["chave"]})
        resposta = conexao.getresponse()
        esperado = 200 if metodo == "GET" else 202
        if resposta.status == 404:
            raise RuntimeError("O firmware desta K10 ainda não oferece o teste pelo Wi-Fi.")
        if resposta.status != esperado:
            raise RuntimeError(f"A K10 respondeu com HTTP {resposta.status}.")
        return resposta.read(32).decode("ascii").strip()
    finally:
        conexao.close()


def confirmar_teste(consultar, ativo):
    limite = monotonic() + 3
    while True:
        estado = consultar()
        if estado not in ESTADOS_TESTE_GATO:
            raise RuntimeError("A K10 enviou um estado de teste inválido.")
        if ativo is None or (estado != "INATIVO") == ativo:
            return estado
        if monotonic() >= limite:
            raise RuntimeError("A K10 ainda não confirmou a mudança de modo.")
        sleep(0.12)


def teste_gato(porta, via_wifi, ativo=None):
    if via_wifi:
        try:
            dados = json.loads(CONFIG.read_text(encoding="utf-8"))
        except (OSError, ValueError) as erro:
            raise RuntimeError("Configure o Wi-Fi da K10 pelo USB.") from erro
        if not ip_privado(dados.get("ip", "")):
            raise RuntimeError("A K10 precisa de um IP da rede local para este teste.")
        if ativo is not None:
            pedir_teste_wifi(dados, "POST", "?ativo=" + ("1" if ativo else "0"))
        return confirmar_teste(lambda: pedir_teste_wifi(dados), ativo)

    with conexao_usb(porta) as usb:
        if ativo is not None:
            usb.write(b"G" if ativo else b"H")
        return confirmar_teste(lambda: consultar_teste_usb(usb), ativo)


def estado_wifi(porta, consultar_usb):
    import serial

    if CONFIG.is_file():
        dados = json.loads(CONFIG.read_text(encoding="utf-8"))
        if ip_privado(dados.get("ip", "")):
            ip = str(ipaddress.IPv4Address(dados["ip"]))
            conexao = http.client.HTTPConnection(ip, 8080, timeout=1)
            try:
                conexao.request("GET", "/status", headers={"X-Portinha-Key": dados["chave"]})
                resposta = conexao.getresponse()
                if resposta.status == 200:
                    estado = json.loads(resposta.read(256))
                    return estado["ip"], int(estado["rssi"])
            except (OSError, http.client.HTTPException, ValueError, KeyError):
                pass
            finally:
                conexao.close()
    if consultar_usb:
        try:
            with conexao_usb(porta) as usb:
                return estado_usb(usb)
        except (serial.SerialException, OSError, ValueError):
            pass
    return "K10 sem resposta", 0


def previa_wifi(porta_usb, parar, publicar):
    import serial

    if not CONFIG.is_file():
        raise RuntimeError("Use Configurar Wi-Fi com a K10 ligada por USB.")
    dados = json.loads(CONFIG.read_text(encoding="utf-8"))
    try:
        with conexao_usb(porta_usb) as usb:
            ip = consultar_ip(usb)
            if ip:
                if not ip_privado(ip):
                    raise RuntimeError("A K10 está conectada, mas recebeu IP público. Use a prévia USB.")
                dados["ip"] = ip
                salvar_config(dados)
    except serial.SerialException:
        pass
    if not ip_privado(dados["ip"]):
        raise RuntimeError("A K10 ainda não tem um IP conhecido. Ligue-a por USB e tente novamente.")
    endereco = str(ipaddress.IPv4Address(dados["ip"]))
    conexao = http.client.HTTPConnection(endereco, 8080, timeout=2)
    ultima_imagem = monotonic()
    try:
        while not parar.is_set():
            conexao.request("GET", "/frame.jpg", headers={"X-Portinha-Key": dados["chave"]})
            resposta = conexao.getresponse()
            foto = resposta.read(262145)
            if resposta.status == 503:
                if monotonic() - ultima_imagem > 10:
                    raise RuntimeError("A K10 está na rede, mas a câmera ficou sem quadros.")
                parar.wait(0.1)
                continue
            if resposta.status != 200 or not 0 < len(foto) <= 262144:
                raise RuntimeError("A K10 recusou a prévia. Confira o endereço ou configure o Wi-Fi novamente.")
            with Image.open(BytesIO(foto), formats=["JPEG"]) as imagem:
                publicar(imagem.convert("RGB"))
            ultima_imagem = monotonic()
            parar.wait(0.07)
    finally:
        conexao.close()
