"""Revise as fotos do cartão e copie as selecionadas para o banco local."""

from hashlib import sha256
from io import BytesIO
from pathlib import Path
from queue import Empty, Queue
import re
import struct
from threading import Thread
import tkinter as tk
from tkinter import filedialog, messagebox, simpledialog, ttk

from PIL import Image, ImageTk

from camera import Camera
from cartao_pc import FotoCartao, capturar_cartao_usb, listar_cartao
from visual import TELA, aplicar_tema


BANCO = Path(__file__).resolve().parent / "banco_fotos"
EXTENSOES = {".bmp", ".jpg", ".jpeg", ".png"}


def carregar_foto(dados):
    # O SDK K10 grava três máscaras RGB565 depois do cabeçalho BMP.
    # Algumas versões indicam byte 54 no cabeçalho, embora os pixels comecem no 66.
    if len(dados) >= 66 and dados.startswith(b"BM"):
        tamanho, _, posicao, cabecalho = struct.unpack_from("<IIII", dados, 2)
        _, bits, compressao, bytes_pixels = struct.unpack_from("<HHII", dados, 26)
        mascaras = struct.unpack_from("<III", dados, 54)
        if (posicao, cabecalho, bits, compressao, mascaras) == (
            54, 40, 16, 3, (0xF800, 0x07E0, 0x001F)
        ) and tamanho == len(dados) == 66 + bytes_pixels:
            dados = dados[:10] + struct.pack("<I", 66) + dados[14:]
    with Image.open(BytesIO(dados)) as imagem:
        return imagem.convert("RGB")


class Triagem:
    def __init__(self, raiz):
        self.raiz = raiz
        self.fotos = []
        self.indice = 0
        self.imagem = None
        self.digest = ""
        self.previa = None
        self.miniaturas = []
        self.classificadas = set()
        self.transferencias = Queue()
        self.versao_cartao = 0
        self.fonte_local = False
        self.busca_pendente = None
        raiz.title("Porta de Pets — Câmera, Wi-Fi e triagem")
        aplicar_tema(raiz)
        marca = ttk.Frame(raiz, padding=(20, 16, 20, 8))
        marca.pack(fill="x")
        ttk.Label(marca, text="PORTA DE PETS", style="Brand.TLabel").pack(side="left")
        self.abas = ttk.Notebook(raiz)
        self.abas.pack(fill="both", expand=True)
        self.camera = Camera(self.abas)
        quadro = ttk.Frame(self.abas, padding=16)
        self.abas.add(self.camera, text="Câmera")
        self.abas.add(quadro, text="Triagem de fotos")
        self.abas.bind("<<NotebookTabChanged>>", self.trocar_aba)
        raiz.protocol("WM_DELETE_WINDOW", self.fechar)
        cabecalho = ttk.Frame(quadro)
        cabecalho.pack(fill="x")
        ttk.Label(cabecalho, text="Fotos da porta", style="Title.TLabel").pack(side="left")
        ttk.Button(cabecalho, text="Abrir pasta local", command=self.abrir).pack(side="right")
        ttk.Button(cabecalho, text="Atualizar cartão K10", command=self.buscar_cartao,
                   style="Accent.TButton").pack(side="right", padx=8)
        ttk.Button(cabecalho, text="Tirar foto", command=self.tirar_foto).pack(side="right")
        self.estado = ttk.Label(quadro, text="Cartão de memória da K10")
        self.estado.pack(anchor="w", pady=8)
        self.foto = ttk.Label(quadro, anchor="center", background=TELA, text="Nenhuma foto selecionada")
        self.foto.pack(fill="both", expand=True)
        self.faixa = ttk.Frame(quadro)
        self.faixa.pack(pady=(8, 0))
        acoes = ttk.Frame(quadro)
        acoes.pack(pady=12)
        for rotulo, comando in [
            ("Minha gata…", self.nome_gata),
            ("Outro bicho", lambda: self.salvar("outro_bicho")),
            ("Sem bicho", lambda: self.salvar("sem_bicho")),
            ("Pular", self.avancar),
        ]:
            estilo = "Accent.TButton" if comando == self.nome_gata else "TButton"
            ttk.Button(acoes, text=rotulo, command=comando, style=estilo).pack(side="left", padx=4)
        ttk.Label(quadro, text=f"Banco local: {BANCO}", style="Muted.TLabel",
                  wraplength=700).pack(anchor="w")
        self.raiz.after(100, self.atender_transferencias)

    def fechar(self):
        self.camera.encerrar()
        self.raiz.destroy()

    def trocar_aba(self, _evento=None):
        em_triagem = self.abas.index("current") == 1
        self.camera.usb_reservado = em_triagem
        if em_triagem and self.camera.trabalho and self.camera.trabalho.is_alive():
            self.camera.encerrar()
        if em_triagem and not self.fonte_local:
            self.buscar_cartao()

    def buscar_cartao(self):
        self.ler_cartao(listar_cartao, "Buscando fotos…")

    def tirar_foto(self):
        self.ler_cartao(capturar_cartao_usb, "Capturando e gravando no cartão…")

    def ler_cartao(self, acao, mensagem):
        self.fonte_local = False
        self.versao_cartao += 1
        self.busca_pendente = None
        self.fotos = []
        self.imagem = self.previa = None
        self.foto.configure(image="", text="Lendo cartão da K10…")
        self.estado.configure(text=f"Cartão de memória da K10 · {mensagem}")
        self.mostrar_faixa()
        self.transferir("lista", acao, self.camera.porta.get().strip())

    def transferir(self, tipo, acao, *args):
        versao = self.versao_cartao

        def executar():
            try:
                resultado = acao(*args)
            except Exception as erro:
                item = args[0] if tipo == "foto" else None
                self.transferencias.put((versao, tipo, item, str(erro)))
            else:
                self.transferencias.put((versao, tipo, resultado, ""))

        Thread(target=executar, daemon=True).start()

    def atender_transferencias(self):
        while True:
            try:
                versao, tipo, resultado, erro = self.transferencias.get_nowait()
            except Empty:
                break
            if versao != self.versao_cartao:
                continue
            if tipo == "lista" and not erro:
                self.carregar_lista(resultado)
            elif tipo == "foto" and not erro:
                self.busca_pendente = None
                item, dados = resultado
                item.dados = dados
                if self.indice < len(self.fotos):
                    self.mostrar()
            else:
                self.busca_pendente = None
                if tipo == "foto" and self.indice < len(self.fotos) and self.fotos[self.indice] is not resultado:
                    self.mostrar()
                else:
                    self.estado.configure(text=str(erro))
                    self.foto.configure(image="", text="Cartão ou imagem indisponível")
        self.raiz.after(100, self.atender_transferencias)

    def abrir(self):
        pasta = filedialog.askdirectory(parent=self.raiz, title="Escolha a pasta de fotos")
        if not pasta:
            return
        self.fonte_local = True
        self.versao_cartao += 1
        self.busca_pendente = None
        fotos = sorted(
            p for p in Path(pasta).iterdir() if p.is_file() and p.suffix.lower() in EXTENSOES
        )
        self.carregar_lista(fotos)

    def carregar_lista(self, fotos):
        self.fotos = fotos
        self.classificadas = {p.stem for p in BANCO.glob("*/*.png")}
        self.indice = 0
        self.mostrar()

    def mostrar(self):
        self.imagem = self.previa = None
        self.foto.configure(image="", text="Nenhuma foto selecionada")
        while self.indice < len(self.fotos):
            caminho = self.fotos[self.indice]
            posicao = f"{self.indice + 1}/{len(self.fotos)}"
            if isinstance(caminho, FotoCartao) and caminho.dados is None:
                self.estado.configure(text=f"Cartão da K10 · {posicao} · {caminho.name}")
                self.foto.configure(text="Recebendo foto…")
                if self.busca_pendente is None:
                    self.busca_pendente = caminho
                    self.transferir("foto", lambda item: (item, item.read_bytes()), caminho)
                self.mostrar_faixa()
                return
            try:
                dados = caminho.read_bytes()
                self.digest = sha256(dados).hexdigest()
                if self.digest in self.classificadas:
                    self.indice += 1
                    continue
                self.imagem = carregar_foto(dados)
            except (OSError, ValueError) as erro:
                self.estado.configure(text=f"{posicao} · {caminho.name}: {erro}")
                self.mostrar_faixa()
                return
            miniatura = self.imagem.copy()
            miniatura.thumbnail((620, 390))
            self.previa = ImageTk.PhotoImage(miniatura)
            self.foto.configure(image=self.previa, text="")
            origem = "Cartão da K10 · " if isinstance(caminho, FotoCartao) else ""
            self.estado.configure(text=f"{origem}{posicao} · {caminho.name}")
            self.mostrar_faixa()
            return
        if not self.fotos and not self.fonte_local:
            self.estado.configure(text="Cartão de memória da K10 · Nenhuma foto no cartão.")
        else:
            self.estado.configure(text="Nenhuma foto pendente na fonte selecionada.")
        self.mostrar_faixa()

    def mostrar_faixa(self):
        for item in self.faixa.winfo_children():
            item.destroy()
        self.miniaturas.clear()
        inicio = max(0, min(self.indice - 2, len(self.fotos) - 5))
        for i, item in enumerate(self.fotos):
            if isinstance(item, FotoCartao) and abs(i - self.indice) > 10:
                item.dados = None
        for indice in range(inicio, min(len(self.fotos), inicio + 5)):
            item = self.fotos[indice]
            if isinstance(item, FotoCartao) and item.dados is None:
                ttk.Button(self.faixa, text=str(indice + 1), command=lambda i=indice: self.ir_para(i),
                           padding=(6, 3)).pack(side="left", padx=3)
                continue
            try:
                dados = item.read_bytes()
                foto = carregar_foto(dados)
            except (OSError, ValueError):
                continue
            foto.thumbnail((74, 44))
            miniatura = ImageTk.PhotoImage(foto)
            self.miniaturas.append(miniatura)
            revisada = sha256(dados).hexdigest() in self.classificadas
            botao = ttk.Button(self.faixa, image=miniatura,
                               text=f"{indice + 1} ✓" if revisada else str(indice + 1),
                               compound="top", command=lambda i=indice: self.ir_para(i),
                               style="Accent.TButton" if indice == self.indice else "TButton",
                               padding=(6, 3))
            if revisada:
                botao.state(["disabled"])
            botao.pack(side="left", padx=3)

    def ir_para(self, indice):
        self.indice = indice
        self.mostrar()

    def avancar(self):
        self.indice += 1
        self.mostrar()

    def nome_gata(self):
        if self.imagem is None:
            return
        nome = simpledialog.askstring("Identificar gata", "Nome da gata", parent=self.raiz)
        if nome is None:
            return
        nome = re.sub(r"[^\w-]+", "_", nome.strip().lower()).strip("_-")
        if not nome or len(nome) > 60:
            messagebox.showerror("Nome inválido", "Use de 1 a 60 letras, números ou hífens.")
            return
        self.salvar(f"gata_{nome}")

    def salvar(self, categoria):
        if self.imagem is None:
            return
        destino = BANCO / categoria / f"{self.digest}.png"
        try:
            destino.parent.mkdir(parents=True, exist_ok=True)
            with BytesIO() as arquivo:
                self.imagem.save(arquivo, format="PNG")
                with destino.open("xb") as copia:
                    copia.write(arquivo.getbuffer())
        except OSError as erro:
            messagebox.showerror("Erro ao salvar", str(erro), parent=self.raiz)
            return
        self.classificadas.add(self.digest)
        self.avancar()


if __name__ == "__main__":
    raiz = tk.Tk()
    raiz.geometry("960x720")
    raiz.minsize(720, 550)
    Triagem(raiz)
    raiz.mainloop()
