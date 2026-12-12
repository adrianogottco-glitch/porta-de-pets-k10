#pragma once

#include <Arduino.h>

void iniciarInternet();
bool configurarInternet(const char *configuracao);
bool internetConectada();
String diagnosticoInternet();
