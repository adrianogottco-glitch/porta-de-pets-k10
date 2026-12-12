#pragma once
#include <Arduino.h>

enum class EstadoTesteGato : uint8_t { Inativo, Aguardando, Ausente, Detectado };
void publicarEstadoTesteGato(EstadoTesteGato estado);

void iniciarRede();
void tratarComandosUsb();
bool enviarJpegUsb();
void capturarUsb();
String estadoRede();
int sinalRede();
bool gerarJpeg(uint8_t **jpeg, size_t *tamanho);
