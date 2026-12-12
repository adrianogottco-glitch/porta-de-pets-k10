"""Tema e visor compartilhados pelo painel local."""

import tkinter as tk
from tkinter import ttk


FUNDO = "#0c1517"
PAINEL = "#132224"
TELA = "#0a1214"
LINHA = "#2b4646"
TEXTO = "#edf6ed"
MUTED = "#a1b9b2"
VERDE = "#b9f28b"


def aplicar_tema(raiz):
    raiz.configure(background=FUNDO)
    estilo = ttk.Style(raiz)
    estilo.theme_use("clam")
    estilo.configure(".", background=FUNDO, foreground=TEXTO, font=("Segoe UI", 11))
    estilo.configure("TLabel", background=FUNDO, foreground=TEXTO)
    estilo.configure("Muted.TLabel", foreground=MUTED)
    estilo.configure("Title.TLabel", font=("Segoe UI Semibold", 25))
    estilo.configure("Brand.TLabel", foreground=VERDE, font=("Segoe UI Semibold", 10))
    estilo.configure("TButton", padding=(13, 8), background=PAINEL, bordercolor=LINHA)
    estilo.map("TButton", background=[("active", "#28423d")], foreground=[("disabled", MUTED)])
    estilo.configure("Accent.TButton", padding=(13, 8), background=VERDE, foreground=TELA,
                     bordercolor=VERDE, font=("Segoe UI Semibold", 11))
    estilo.map("Accent.TButton", background=[("active", "#d2ffb2")])
    estilo.configure("TNotebook", borderwidth=0, tabmargins=(20, 0, 0, 0))
    estilo.configure("TNotebook.Tab", padding=(17, 9), background=PAINEL, foreground=MUTED)
    estilo.map("TNotebook.Tab", foreground=[("selected", VERDE)], background=[("selected", FUNDO)])
    for classe in ("TEntry", "TCombobox"):
        estilo.configure(classe, fieldbackground=PAINEL, foreground=TEXTO,
                         insertcolor=TEXTO, padding=5, bordercolor=LINHA)
        estilo.map(classe, fieldbackground=[("readonly", PAINEL)],
                   selectbackground=[("readonly", PAINEL)], selectforeground=[("readonly", TEXTO)])
    raiz.option_add("*TCombobox*Listbox.background", PAINEL)
    raiz.option_add("*TCombobox*Listbox.foreground", TEXTO)


class Visor(tk.Canvas):
    def __init__(self, pai):
        super().__init__(pai, background=TELA, highlightthickness=1, highlightbackground=LINHA)
        self.modo = "inativo"
        self.fase = 0
        self.quadro = self.create_image(0, 0, anchor="center", tags=("quadro",))
        self.bind("<Configure>", self.desenhar)
        self.after(75, self.animar)

    def mostrar(self, modo, foto=None):
        if modo != self.modo:
            self.modo = modo
            self.desenhar()
        self.itemconfigure(self.quadro, image=foto or "")

    def animar(self):
        if self.modo == "conectando" and self.winfo_ismapped():
            self.fase = (self.fase + 1) % 40
            altura = self.winfo_height()
            y = altura / 2 - 37 + self.fase * 1.75
            centro = self.winfo_width() / 2
            self.coords("busca", centro - 47, y, centro + 47, y)
        self.after(75, self.animar)

    def desenhar(self, _evento=None):
        self.delete("grafismo")
        largura, altura = self.winfo_width(), self.winfo_height()
        x, y = largura / 2, altura / 2
        self.coords(self.quadro, x, y)
        if self.modo == "imagem" or largura < 100 or altura < 100:
            return

        for passo in range(28, largura, 28):
            self.create_line(passo, 0, passo, altura, fill="#122123", tags="grafismo")
        for passo in range(28, altura, 28):
            self.create_line(0, passo, largura, passo, fill="#122123", tags="grafismo")
        y -= 20
        self.create_rectangle(x - 53, y - 31, x + 53, y + 31, outline=LINHA,
                              width=2, tags="grafismo")
        self.create_oval(x - 18, y - 18, x + 18, y + 18, outline=VERDE,
                         width=2, tags="grafismo")
        self.create_oval(x - 6, y - 6, x + 6, y + 6, fill=VERDE,
                         outline="", tags="grafismo")
        if self.modo == "conectando":
            self.create_line(x - 47, y, x + 47, y, fill=VERDE, tags=("grafismo", "busca"))
        texto = "Buscando sinal da câmera…" if self.modo == "conectando" else "Câmera em espera"
        self.create_text(x, y + 70, text=texto, fill=MUTED,
                         font=("Segoe UI Semibold", 13), tags="grafismo")
