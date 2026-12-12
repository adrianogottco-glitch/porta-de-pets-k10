#include "painel_k10.h"
#include "cartao.h"
#include "foto_k10.h"
#include "internet.h"
#include "rede.h"
#include "lvgl.h"
#include <algorithm>
#include <vector>

extern SemaphoreHandle_t xLvglMutex;

namespace {
TelaK10 tela = TelaK10::Menu;
size_t selecionado = 0;
bool escolheuVoltar = false;
uint32_t fotos = 0;
bool falhaFoto = false;
bool redesenhar = true;
bool gatoDetectado = false;
void (*mostrarCamera)(bool) = nullptr;
lv_obj_t *fundo, *titulo, *rodape, *linhas[4], *corpo;
lv_obj_t *imagemCartao;
std::vector<String> nomesFotos;
size_t indiceFoto = 0;
lv_img_dsc_t fotoExibida = {};

const char *opcoes[] = {
    LV_SYMBOL_VIDEO "   Camera",
    LV_SYMBOL_SD_CARD "   Cartao de memoria",
    LV_SYMBOL_WIFI "   Wi-Fi",
    LV_SYMBOL_EYE_OPEN "   Teste de gato"
};
const TelaK10 destinos[] = {
    TelaK10::Camera, TelaK10::Cartao, TelaK10::Wifi, TelaK10::TesteGato
};
constexpr size_t totalOpcoes = sizeof(destinos) / sizeof(destinos[0]);

bool usaCamera(TelaK10 pagina) {
  return pagina == TelaK10::Camera || pagina == TelaK10::TesteGato;
}

lv_obj_t *criarRotulo(lv_obj_t *pai, int largura, int y, int padding) {
  lv_obj_t *rotulo = lv_label_create(pai);
  lv_obj_set_width(rotulo, largura);
  lv_obj_set_style_text_color(rotulo, lv_color_hex(0xEAF5EE), 0);
  lv_obj_set_style_bg_opa(rotulo, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(rotulo, 8, 0);
  lv_obj_set_style_pad_all(rotulo, padding, 0);
  lv_obj_align(rotulo, LV_ALIGN_TOP_MID, 0, y);
  return rotulo;
}

void abrirGaleria() {
  nomesFotos.clear();
  indiceFoto = 0;
  listarFotos([](const char *nome, void *) { nomesFotos.emplace_back(nome); }, nullptr);
  std::sort(nomesFotos.begin(), nomesFotos.end(), [](const String &a, const String &b) {
    return a.compareTo(b) > 0;
  });
}

void trocarImagemCartao(lv_img_dsc_t novaFoto) {
  lv_obj_add_flag(imagemCartao, LV_OBJ_FLAG_HIDDEN);
  if (fotoExibida.data) {
    lv_img_cache_invalidate_src(&fotoExibida);
    free(const_cast<uint8_t *>(fotoExibida.data));
  }
  fotoExibida = novaFoto;
  if (fotoExibida.data) {
    lv_img_set_src(imagemCartao, &fotoExibida);
    lv_obj_clear_flag(imagemCartao, LV_OBJ_FLAG_HIDDEN);
  }
}
}  // namespace

void iniciarPainelK10(void (*previa)(bool)) {
  mostrarCamera = previa;
  mostrarCamera(false);
  xSemaphoreTake(xLvglMutex, portMAX_DELAY);
  fundo = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(fundo);
  lv_obj_set_size(fundo, lv_pct(100), lv_pct(100));
  lv_obj_clear_flag(fundo, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(fundo, lv_color_hex(0x0C1718), 0);
  lv_obj_set_style_bg_opa(fundo, LV_OPA_COVER, 0);
  titulo = criarRotulo(lv_layer_top(), 218, 10, 9);
  rodape = criarRotulo(lv_layer_top(), 218, 269, 9);
  corpo = criarRotulo(fundo, 218, 90, 10);
  imagemCartao = lv_img_create(fundo);
  lv_obj_align(imagemCartao, LV_ALIGN_CENTER, 0, 0);
  lv_obj_add_flag(imagemCartao, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_style_text_line_space(corpo, 7, 0);
  lv_obj_set_style_bg_color(corpo, lv_color_hex(0x1A3030), 0);
  lv_obj_set_style_bg_color(titulo, lv_color_hex(0x1A3030), 0);
  lv_obj_set_style_bg_color(rodape, lv_color_hex(0x1A3030), 0);
  static_assert(sizeof(linhas) / sizeof(linhas[0]) == totalOpcoes, "Itens do menu");
  for (size_t i = 0; i < totalOpcoes; ++i) {
    linhas[i] = criarRotulo(fundo, 218, 67 + i * 47, 9);
  }
  xSemaphoreGive(xLvglMutex);
  abrirTelaK10(TelaK10::Menu);
}

void abrirTelaK10(TelaK10 destino) {
  const bool trocouCamera = usaCamera(tela) != usaCamera(destino);
  if (tela != destino && destino == TelaK10::TesteGato) gatoDetectado = false;
  tela = destino;
  escolheuVoltar = false;
  if (trocouCamera) mostrarCamera(usaCamera(destino));
  if (destino == TelaK10::Cartao) abrirGaleria();
  redesenhar = true;
}

bool testeGatoAbertoK10() { return tela == TelaK10::TesteGato; }

void mostrarResultadoGatoK10(bool detectado) {
  if (gatoDetectado == detectado) return;
  gatoDetectado = detectado;
  if (testeGatoAbertoK10()) redesenhar = true;
}

bool navegarPainelK10(AcaoK10 acao) {
  if (acao == AcaoK10::Nenhuma) return false;
  if (tela == TelaK10::Menu) {
    if (acao == AcaoK10::Selecionar) {
      abrirTelaK10(destinos[selecionado]);
    } else {
      selecionado = (selecionado + (acao == AcaoK10::Subir ? totalOpcoes - 1 : 1)) % totalOpcoes;
      redesenhar = true;
    }
  } else if (testeGatoAbertoK10()) {
    if (acao == AcaoK10::Selecionar) abrirTelaK10(TelaK10::Menu);
  } else if (tela == TelaK10::Cartao) {
    if (acao == AcaoK10::Selecionar) {
      abrirTelaK10(TelaK10::Menu);
    } else if (acao == AcaoK10::Subir && indiceFoto > 0) {
      --indiceFoto;
      redesenhar = true;
    } else if (acao == AcaoK10::Descer && indiceFoto + 1 < nomesFotos.size()) {
      ++indiceFoto;
      redesenhar = true;
    }
  } else if (acao == AcaoK10::Selecionar && (escolheuVoltar || tela == TelaK10::Wifi)) {
    abrirTelaK10(TelaK10::Menu);
  } else if (acao == AcaoK10::Selecionar) {
    if (tela == TelaK10::Camera && cartaoPronto()) return true;
    redesenhar = true;
  } else if (tela != TelaK10::Wifi) {
    escolheuVoltar = !escolheuVoltar;
    redesenhar = true;
  }
  return false;
}

void registrarFotoK10(bool salva) {
  if (salva) ++fotos;
  falhaFoto = !salva;
  if (tela == TelaK10::Camera) redesenhar = true;
}

void atualizarPainelK10() {
  static String redeAnterior;
  static String detalheAnterior;
  static uint32_t ultimaConsulta = 0;
  const uint32_t agora = millis();
  String redeAtual = redeAnterior;
  String detalhe = detalheAnterior;
  if (!ultimaConsulta || agora - ultimaConsulta >= 1600) {
    ultimaConsulta = agora;
    detalhe = estadoRede();
    const int rssi = sinalRede();
    redeAtual = rssi < 0 ? "Conectado" : "Sem conexao";
    if (rssi < 0) detalhe += "\nSinal: " + String(rssi) + " dBm";
    if (rssi < 0) detalhe += internetConectada() ? "\nInternet: online" : "\nInternet: offline";
  }
  const bool mudouRede = redeAnterior != redeAtual ||
                         (tela == TelaK10::Wifi && detalheAnterior != detalhe);
  redeAnterior = redeAtual;
  detalheAnterior = detalhe;
  if (!redesenhar && (!mudouRede || tela == TelaK10::Cartao)) return;
  const bool redesenharTela = redesenhar;
  redesenhar = false;
  const bool galeria = tela == TelaK10::Cartao;
  const bool temFoto = galeria && !nomesFotos.empty();
  lv_img_dsc_t novaFoto = temFoto ? carregarFotoK10(nomesFotos[indiceFoto]) : lv_img_dsc_t{};
  xSemaphoreTake(xLvglMutex, portMAX_DELAY);
  if (redesenharTela) {
    if (galeria || fotoExibida.data) trocarImagemCartao(novaFoto);
    if (usaCamera(tela)) lv_obj_add_flag(fundo, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(fundo, LV_OBJ_FLAG_HIDDEN);
    for (size_t i = 0; i < totalOpcoes; ++i) {
      if (tela == TelaK10::Menu) {
        lv_obj_clear_flag(linhas[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(linhas[i], opcoes[i]);
        lv_obj_set_style_bg_color(linhas[i], lv_color_hex(i == selecionado ? 0xABED88 : 0x1A3030), 0);
        lv_obj_set_style_text_color(linhas[i], lv_color_hex(i == selecionado ? 0x10231B : 0xEAF5EE), 0);
      } else {
        lv_obj_add_flag(linhas[i], LV_OBJ_FLAG_HIDDEN);
      }
    }
    if ((galeria && !novaFoto.data) || tela == TelaK10::Wifi) {
      lv_obj_clear_flag(corpo, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(corpo, LV_OBJ_FLAG_HIDDEN);
    }
    String ajuda = "A: sobe  B: desce\nA+B: selecionar";
    if (tela == TelaK10::Camera) {
      const String info = !cartaoPronto() ? "Sem microSD" : falhaFoto ?
          "Falha ao salvar" : "Salvas: " + String(fotos);
      ajuda = info + "\nA+B: " + (escolheuVoltar ? "Voltar" : "Tirar foto");
    } else if (testeGatoAbertoK10()) {
      ajuda = gatoDetectado ? "Gato detectado\nA+B: voltar" : "Buscando rosto de gato\nA+B: voltar";
    } else if (galeria) {
      ajuda = temFoto ? "A: anterior  B: proxima\nA+B: voltar" : "A+B: voltar";
    } else if (tela == TelaK10::Wifi) {
      ajuda = "A+B: Voltar";
    }
    lv_label_set_text(rodape, ajuda.c_str());
  }
  if (tela == TelaK10::Wifi) {
    lv_label_set_text(corpo, detalhe.c_str());
  }
  if (galeria) {
    if (temFoto) {
      lv_label_set_text_fmt(titulo, "FOTO %u / %u\n%.26s", unsigned(indiceFoto + 1),
                            unsigned(nomesFotos.size()), nomesFotos[indiceFoto].c_str());
      if (!novaFoto.data) lv_label_set_text(corpo, "Nao foi possivel abrir esta foto.");
    } else {
      lv_label_set_text(titulo, "CARTAO DE MEMORIA");
      lv_label_set_text(corpo, cartaoPronto() ? "Nenhuma foto no cartao." :
                        "Cartao indisponivel.\nInsira o microSD e reinicie.");
    }
  } else {
    const char *pagina = tela == TelaK10::Camera ? "CAMERA" :
        testeGatoAbertoK10() ? "TESTE DE GATO" :
        tela == TelaK10::Wifi ? "REDE WI-FI" : "PORTA DE PETS";
    lv_label_set_text_fmt(titulo, "%s\n" LV_SYMBOL_WIFI "  %s", pagina, redeAtual.c_str());
  }
  lv_refr_now(lv_disp_get_default());
  xSemaphoreGive(xLvglMutex);
}
