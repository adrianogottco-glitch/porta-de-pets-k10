#pragma once
#include <Arduino.h>
#include <SD.h>

bool cartaoPronto();
bool nomeFotoValido(const String &nome);
void listarFotos(void (*receber)(const char *, void *), void *contexto);
File abrirFoto(const String &nome, size_t &tamanho);
size_t lerFoto(File &foto, uint8_t *dados, size_t tamanho);
void fecharFoto(File &foto);
bool apagarFoto(const String &nome);
bool gravarFoto(const char *caminho, const uint8_t *jpeg, size_t tamanho);
