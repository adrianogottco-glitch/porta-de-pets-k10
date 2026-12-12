"""Fontes da prévia local e painel Tkinter para visualizar o enquadramento."""

from http.client import HTTPException
from io import BytesIO
from queue import Empty, Queue
from threading import Event, Thread
from time import monotonic
from tkinter import StringVar, simpledialog, ttk

from PIL import Image, ImageOps, ImageTk, UnidentifiedImageError
from visual import Visor
from rede import (
    estado_usb, estado_wifi, fonte_k10_padrao, ip_privado, previa_wifi,
    provisionar, ssid_do_pc, teste_gato,
)
from usb_k10 import conexao_usb, usb_aberto


def quadro_k10(conexao):
    conexao.write(b"V")
    limite = monotonic() + 2.5
    while monotonic() < limite:
        linha = conexao.readline(80).strip()
        if linha == b"SEM_QUADRO":
            return None
        if linha.startswith(b"JPEG,"):
            tamanho = int(linha[5:])
            if not 0 < tamanho <= 262144:
                raise ValueError("Tamanho de imagem inválido recebido da K10.")
            dados = bytearray()
            while len(dados) < tamanho and monotonic() < limite:
                dados.extend(conexao.read(tamanho - len(dados)))
            if len(dados) != tamanho:
                return None
            try:
                with Image.open(BytesIO(dados), formats=["JPEG"]) as imagem:
                    return imagem.convert("RGB")
            except (UnidentifiedImageError, OSError):
                return None
    return None


class Camera(ttk.Frame):
    def __init__(self, pai):
        super().__init__(pai, padding=16)
        self.parar = Event()
        self.trabalho = None
        self.imagens = Queue(maxsize=1)
        self.mensagens = Queue()
        self.resultados_rede = Queue()
        self.sinais_rede = Queue()
        self.consulta_rede = None
        self.proxima_consulta = 0.0
        self.resultados_teste = Queue()
        self.trabalho_teste = None
        self.proximo_teste = 0.0
        self.origem_teste = None
        self.estado_teste = None
        self.usb_reservado = False
        self.configurando = False
        self.previa = None
        self.ultima_imagem = None
        self.fonte_atual = ""
        self.ultima_atualizacao = 0.0
        self.imagem_escura = False
        cabecalho = ttk.Frame(self)
        cabecalho.pack(fill="x", pady=(0, 10))
        ttk.Label(cabecalho, text="Entrada da casa", style="Title.TLabel").pack(side="left")
        self.sinal = ttk.Label(cabecalho, text="●  EM ESPERA", style="Brand.TLabel")
        self.sinal.pack(side="right")
        barra = ttk.Frame(self)
        barra.pack(fill="x")
        self.fonte = StringVar(value=fonte_k10_padrao())
        ttk.Combobox(barra, textvariable=self.fonte, state="readonly", width=18,
                     values=("UNIHIKER K10", "K10 por Wi-Fi", "Webcam do PC")).pack(side="left")
        ttk.Label(barra, text="Porta USB").pack(side="left", padx=(12, 4))
        self.porta = StringVar(value="COM4")
        ttk.Entry(barra, textvariable=self.porta, width=9).pack(side="left")
        ttk.Button(barra, text="Iniciar prévia", command=self.iniciar,
                   style="Accent.TButton").pack(side="left", padx=8)
        ttk.Button(barra, text="Parar", command=self.encerrar).pack(side="left")
        self.botao_wifi = ttk.Button(barra, text="Configurar Wi-Fi", command=self.configurar_wifi)
        self.botao_wifi.pack(side="right")
        self.wifi_estado = ttk.Label(self, text="Wi-Fi · Verificando…", style="Muted.TLabel")
        self.wifi_estado.pack(anchor="w", pady=(10, 0))
        barra_teste = ttk.Frame(self)
        barra_teste.pack(fill="x", pady=(10, 0))
        self.botao_teste = ttk.Button(barra_teste, text="Teste de gato",
                                      command=self.alternar_teste_gato, state="disabled")
        self.botao_teste.pack(side="left")
        self.rotulo_teste = ttk.Label(barra_teste, style="Muted.TLabel")
        self.rotulo_teste.pack(side="left", padx=(10, 0))
        self.video = Visor(self)
        self.video.pack(fill="both", expand=True, pady=(14, 0))
        self.estado = ttk.Label(self, text="Escolha a câmera e clique em Iniciar prévia.",
                                wraplength=670, style="Muted.TLabel")
        self.estado.pack(anchor="w", pady=(10, 0))
        self.after(80, self.atualizar)

    def iniciar(self):
        if self.configurando:
            self.estado.configure(text="Aguarde a configuração do Wi-Fi.")
            return
        if self.consulta_rede and self.consulta_rede.is_alive():
            self.proxima_consulta = monotonic() + 3
            self.after(350, self.iniciar)
            return
        if self.trabalho and self.trabalho.is_alive():
            self.estado.configure(text="A prévia já está ativa ou encerrando.")
            return
        self.encerrar()
        self.parar = Event()
        self.imagens = Queue(maxsize=1)
        self.mensagens = Queue()
        self.estado.configure(text="Conectando à câmera…")
        self.fonte_atual = self.fonte.get()
        self.sinal.configure(text="●  CONECTANDO")
        self.video.mostrar("conectando")
        self.trabalho = Thread(target=self.capturar, args=(self.fonte.get(),
                               self.porta.get().strip()), daemon=True)
        self.trabalho.start()

    def configurar_wifi(self):
        if self.configurando or (self.trabalho and self.trabalho.is_alive()):
            self.estado.configure(text="Pare a prévia antes de configurar o Wi-Fi.")
            return
        if self.consulta_rede and self.consulta_rede.is_alive():
            self.proxima_consulta = monotonic() + 3
            self.after(350, self.configurar_wifi)
            return
        janela = self.winfo_toplevel()
        ssid = simpledialog.askstring("Configurar Wi-Fi", "Nome da rede de 2,4 GHz",
                                      initialvalue=ssid_do_pc(), parent=janela)
        if not ssid:
            return
        senha = simpledialog.askstring("Configurar Wi-Fi", f"Senha da rede {ssid}",
                                       show="*", parent=janela)
        if senha is None:
            return
        self.configurando = True
        self.botao_wifi.state(["disabled"])
        self.estado.configure(text="Enviando configuração pelo USB. Aguarde a K10 receber um endereço.")
        Thread(target=self.configurar_em_segundo_plano,
               args=(self.porta.get().strip(), ssid, senha), daemon=True).start()

    def configurar_em_segundo_plano(self, porta, ssid, senha):
        try:
            ip = provisionar(porta, ssid, senha)
        except Exception as erro:
            self.resultados_rede.put(("", str(erro)))
        else:
            self.resultados_rede.put((ip, ""))

    def encerrar(self):
        self.parar.set()
        self.previa = None
        self.ultima_imagem = None
        self.imagem_escura = False
        self.video.mostrar("inativo")
        self.sinal.configure(text="●  EM ESPERA")
        self.estado.configure(text="Prévia parada.")

    def publicar(self, imagem):
        try:
            self.imagens.get_nowait()
        except Empty:
            pass
        self.imagens.put_nowait(imagem)

    def capturar(self, fonte, porta):
        try:
            if fonte == "UNIHIKER K10":
                falhas = 0
                proximo_estado = 0.0
                while not self.parar.is_set():
                    with conexao_usb(porta) as conexao:
                        imagem = quadro_k10(conexao)
                        if imagem is not None and monotonic() >= proximo_estado:
                            self.sinais_rede.put(estado_usb(conexao))
                            proximo_estado = monotonic() + 4
                    if imagem is None:
                        falhas += 1
                        if falhas == 3:
                            raise RuntimeError("A K10 não enviou quadros de câmera pelo USB.")
                    else:
                        falhas = 0
                        self.publicar(imagem)
                    self.parar.wait(0.075)
            elif fonte == "K10 por Wi-Fi":
                previa_wifi(porta, self.parar, self.publicar)
            else:
                import cv2
                camera = cv2.VideoCapture(0)
                try:
                    while not self.parar.is_set():
                        ok, quadro = camera.read()
                        if not ok:
                            raise RuntimeError("Webcam indisponível. Confira a conexão e se outro aplicativo está usando a câmera.")
                        rgb = cv2.cvtColor(quadro, cv2.COLOR_BGR2RGB)
                        self.publicar(Image.fromarray(rgb))
                        self.parar.wait(0.08)
                finally:
                    camera.release()
        except Exception as erro:
            self.mensagens.put(f"Prévia indisponível. {erro}")

    def consultar_sinal(self, porta, usar_usb):
        try:
            sinal = estado_wifi(porta, usar_usb)
        except (OSError, ValueError, KeyError):
            sinal = ("Status indisponível", 0)
        self.sinais_rede.put(sinal)

    def consultar_teste_gato(self, origem, ativo):
        fonte, porta = origem
        try:
            estado = teste_gato(porta, fonte == "K10 por Wi-Fi", ativo)
        except (OSError, ValueError, RuntimeError, KeyError, HTTPException) as erro:
            self.resultados_teste.put((origem, None, str(erro)))
        else:
            self.resultados_teste.put((origem, estado, ""))

    def iniciar_consulta_teste(self, ativo=None):
        if self.trabalho_teste and self.trabalho_teste.is_alive():
            return
        self.proximo_teste = monotonic() + 2
        self.trabalho_teste = Thread(target=self.consultar_teste_gato,
                                     args=(self.origem_teste, ativo), daemon=True)
        self.trabalho_teste.start()

    def alternar_teste_gato(self):
        if self.estado_teste is None or (self.trabalho_teste and self.trabalho_teste.is_alive()):
            return
        ativo = self.estado_teste == "INATIVO"
        self.botao_teste.state(["disabled"])
        self.rotulo_teste.configure(text="Confirmando na K10…")
        self.iniciar_consulta_teste(ativo)

    def atualizar_teste_gato(self, agora, previa_ativa):
        fonte = self.fonte_atual if previa_ativa else self.fonte.get()
        origem = (fonte, self.porta.get().strip()) if fonte != "Webcam do PC" else None
        if origem != self.origem_teste:
            self.origem_teste = origem
            self.estado_teste = None
            self.proximo_teste = 0
            self.rotulo_teste.configure(text="Consultando a K10…" if origem else "Disponível com a K10.")
        try:
            origem_resposta, estado, erro = self.resultados_teste.get_nowait()
        except Empty:
            pass
        else:
            if origem and origem_resposta == origem:
                self.estado_teste = estado
                textos = {
                    "INATIVO": "Coleta por movimento ativa",
                    "AGUARDANDO": "Aguardando um quadro da K10…",
                    "AUSENTE": "Buscando rosto de gato · coleta pausada",
                    "DETECTADO": "Gato detectado · coleta pausada",
                }
                mensagem = textos[estado] if estado else f"Teste indisponível. {erro}"
                self.rotulo_teste.configure(text=mensagem, style="Brand.TLabel" if estado == "DETECTADO"
                                           else "Muted.TLabel")
        ativo = self.estado_teste not in (None, "INATIVO")
        self.botao_teste.configure(text="Encerrar teste" if ativo else "Teste de gato")
        ocupado = self.trabalho_teste and self.trabalho_teste.is_alive()
        livre = origem and not self.configurando and not (fonte == "UNIHIKER K10" and self.usb_reservado)
        habilitar = livre and self.estado_teste is not None and not ocupado
        self.botao_teste.state(["!disabled" if habilitar else "disabled"])
        if livre and not ocupado and agora >= self.proximo_teste:
            self.iniciar_consulta_teste()

    def atualizar(self):
        try:
            ip, erro = self.resultados_rede.get_nowait()
        except Empty:
            pass
        else:
            self.configurando = False
            self.botao_wifi.state(["!disabled"])
            if ip:
                if ip_privado(ip):
                    self.fonte.set("K10 por Wi-Fi")
                    self.iniciar()
                else:
                    self.estado.configure(text="K10 conectada por Wi-Fi. Use a prévia USB nesta rede.")
            else:
                self.estado.configure(text=erro)
        agora = monotonic()
        previa_ativa = self.trabalho and self.trabalho.is_alive()
        self.atualizar_teste_gato(agora, previa_ativa)
        if self.configurando:
            self.wifi_estado.configure(text="Wi-Fi · Configurando…")
        elif (agora >= self.proxima_consulta and
              not self.usb_reservado and
              not (previa_ativa and self.fonte_atual == "UNIHIKER K10") and
              not (self.consulta_rede and self.consulta_rede.is_alive())):
            self.proxima_consulta = agora + 4
            self.consulta_rede = Thread(target=self.consultar_sinal,
                                        args=(self.porta.get().strip(), not previa_ativa and
                                              not self.usb_reservado and usb_aberto(self.porta.get().strip())),
                                        daemon=True)
            self.consulta_rede.start()
        try:
            estado, rssi = self.sinais_rede.get_nowait()
        except Empty:
            pass
        else:
            if not self.configurando:
                if rssi < 0:
                    nivel = "forte" if rssi >= -60 else "regular" if rssi >= -72 else "fraco"
                    texto = f"Wi-Fi · Conectado · {nivel} ({rssi} dBm) · {estado}"
                    self.wifi_estado.configure(text=texto, style="Brand.TLabel")
                else:
                    self.wifi_estado.configure(text=f"Wi-Fi · {estado}", style="Muted.TLabel")
        if not self.parar.is_set():
            try:
                imagem = self.imagens.get_nowait()
            except Empty:
                pass
            else:
                self.ultima_imagem = imagem
                self.ultima_atualizacao = monotonic()
                amostra = imagem.convert("L").resize((32, 32))
                self.imagem_escura = amostra.getextrema()[1] < 20
            if self.ultima_imagem is not None and self.video.winfo_ismapped():
                largura, altura = self.video.winfo_width(), self.video.winfo_height()
                chave = (id(self.ultima_imagem), largura, altura)
                if largura > 1 and altura > 1 and chave != getattr(self, "chave_previa", None):
                    self.chave_previa = chave
                    imagem = ImageOps.contain(
                        self.ultima_imagem, (largura - 2, altura - 2), Image.Resampling.BILINEAR
                    )
                    self.previa = ImageTk.PhotoImage(imagem)
                    self.video.mostrar("imagem", self.previa)
                if monotonic() - self.ultima_atualizacao < 2.5:
                    self.sinal.configure(text="●  AO VIVO")
                    if self.imagem_escura:
                        self.estado.configure(text="A câmera está enviando imagem escura. Aponte a lente para um lugar iluminado.")
                    else:
                        self.estado.configure(text=f"Fonte · {self.fonte_atual}")
                else:
                    self.sinal.configure(text="●  SINAL LENTO")
                    self.estado.configure(text="Aguardando um novo quadro da câmera.")
            try:
                erro = self.mensagens.get_nowait()
            except Empty:
                pass
            else:
                self.encerrar()
                self.sinal.configure(text="●  SEM SINAL")
                self.estado.configure(text=erro)
        self.after(80, self.atualizar)
