#pragma once
#include <Arduino.h>
#include "botoes_k10.h"

enum class TelaK10 { Menu, Camera, Cartao, Wifi, TesteGato };
void iniciarPainelK10(void (*previa)(bool));
void abrirTelaK10(TelaK10 destino);
bool testeGatoAbertoK10();
void mostrarResultadoGatoK10(bool detectado);
void atualizarPainelK10();
bool navegarPainelK10(AcaoK10 acao);
void registrarFotoK10(bool salva);
