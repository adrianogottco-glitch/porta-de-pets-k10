#pragma once

#include <stdint.h>

enum class AcaoK10 { Nenhuma, Subir, Descer, Selecionar };

class BotoesK10 {
 public:
  AcaoK10 atualizar(bool a, bool b, uint32_t agora) {
    const uint8_t leitura = (a ? 1 : 0) | (b ? 2 : 0);
    if (leitura != candidato) {
      candidato = leitura;
      desde = agora;
      return AcaoK10::Nenhuma;
    }
    if (candidato == estavel || agora - desde < 30) return AcaoK10::Nenhuma;

    const uint8_t anterior = estavel;
    estavel = candidato;
    if (estavel == 3 && !selecionou) {
      selecionou = true;
      return AcaoK10::Selecionar;
    }
    if (estavel == 0) {
      if (selecionou) {
        selecionou = false;
        return AcaoK10::Nenhuma;
      }
      if (anterior == 1) return AcaoK10::Subir;
      if (anterior == 2) return AcaoK10::Descer;
    }
    return AcaoK10::Nenhuma;
  }

 private:
  uint8_t candidato = 0;
  uint8_t estavel = 0;
  uint32_t desde = 0;
  bool selecionou = false;
};
