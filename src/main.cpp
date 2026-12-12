#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include "img_converters.h"
#include "unihiker_k10.h"
#include "AIRecognition.h"
#include "cat_face_detect_mn03.hpp"
#include "rede.h"
#include "cartao.h"
#include "painel_k10.h"
#include "internet.h"

// A gravação FatFs usa buffers de nomes longos na pilha da tarefa Arduino.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);

// O SDK usa este mutex para compartilhar o barramento da tela e do cartão.
extern SemaphoreHandle_t xSPIlMutex;
extern SemaphoreHandle_t xLvglMutex;

namespace {
constexpr uint32_t INTERVALO_FOTOS_MS = 5000;
constexpr uint32_t ESTABILIZACAO_MS = 3000;
constexpr uint32_t INTERVALO_TESTE_GATO_MS = 600;
constexpr int LIMIAR_MOVIMENTO = 50;

UNIHIKER_K10 k10;
AIRecognition detector;
BotoesK10 botoes;
Preferences memoria;
bool coletaPronta = false;
bool fotoTentada = false;
uint32_t inicioCamera = 0;
uint32_t ultimaTentativa = 0;
SemaphoreHandle_t travaPrevia = nullptr;
SemaphoreHandle_t travaQuadro = nullptr;
SemaphoreHandle_t quadroDisponivel = nullptr;
camera_fb_t quadroPrevia = {};
constexpr size_t MAX_BYTES_QUADRO = 320 * 240 * 2;
uint8_t *pixelsPrevia = nullptr;
bool quadroSolicitado = false;
bool gerarJpegQualidade(uint8_t **jpeg, size_t *tamanho, uint8_t qualidade);

void iniciarPrevia() {
  travaPrevia = xSemaphoreCreateMutex();
  travaQuadro = xSemaphoreCreateMutex();
  quadroDisponivel = xSemaphoreCreateBinary();
  pixelsPrevia = static_cast<uint8_t *>(ps_malloc(MAX_BYTES_QUADRO));
}

bool capturar() {
  if (!cartaoPronto()) {
    Serial.println("SD_INDISPONIVEL");
    return false;
  }
  uint32_t numero = memoria.getUInt("foto", 0);
  char caminho[32];
  bool existe;
  do {
    if (++numero == 0) {
      Serial.println("ERRO,contador esgotado");
      registrarFotoK10(false);
      return false;
    }
    snprintf(caminho, sizeof(caminho), "/porta_%010lu.jpg",
             static_cast<unsigned long>(numero));
    xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
    existe = SD.exists(caminho);
    xSemaphoreGive(xSPIlMutex);
  } while (existe);

  if (memoria.putUInt("foto", numero) == 0) {
    Serial.println("ERRO,contador indisponivel");
    registrarFotoK10(false);
    return false;
  }
  uint8_t *jpeg = nullptr;
  size_t tamanho = 0;
  bool salva = false;
  if (gerarJpegQualidade(&jpeg, &tamanho, 83)) {
    salva = gravarFoto(caminho, jpeg, tamanho);
    free(jpeg);
  } else {
    Serial.println("CAPTURA_DIAG,CAMERA");
  }
  registrarFotoK10(salva);
  Serial.printf("%s,%s\n", salva ? "FOTO" : "ERRO_GRAVACAO", caminho);
  return salva;
}
}  // namespace

bool cartaoPronto() { return coletaPronta; }

void capturarUsb() {
  Serial.println(capturar() ? "CAPTURA_OK" : "CAPTURA_FALHOU");
  ultimaTentativa = millis();
  fotoTentada = true;
}

// O driver devolve o quadro normalmente. A prévia usa uma cópia separada.
extern "C" void __real_esp_camera_fb_return(camera_fb_t *quadro);
extern "C" void __wrap_esp_camera_fb_return(camera_fb_t *quadro) {
  if (quadro && pixelsPrevia && quadro->format == PIXFORMAT_RGB565 &&
      quadro->len <= MAX_BYTES_QUADRO && xSemaphoreTake(travaQuadro, 0) == pdTRUE) {
    if (quadroSolicitado) {
      quadroPrevia = *quadro;
      quadroPrevia.buf = pixelsPrevia;
      memcpy(pixelsPrevia, quadro->buf, quadro->len);
      quadroSolicitado = false;
      xSemaphoreGive(quadroDisponivel);
    }
    xSemaphoreGive(travaQuadro);
  }
  __real_esp_camera_fb_return(quadro);
}

namespace {
// Quem chama deve manter travaPrevia até terminar de usar quadroPrevia.
bool solicitarQuadro() {
  if (!pixelsPrevia) {
    return false;
  }
  xSemaphoreTake(travaQuadro, portMAX_DELAY);
  xSemaphoreTake(quadroDisponivel, 0);
  quadroSolicitado = true;
  xSemaphoreGive(travaQuadro);
  const bool recebido = xSemaphoreTake(quadroDisponivel, pdMS_TO_TICKS(250)) == pdTRUE;
  xSemaphoreTake(travaQuadro, portMAX_DELAY);
  quadroSolicitado = false;
  xSemaphoreGive(travaQuadro);
  return recebido;
}

bool gerarJpegQualidade(uint8_t **jpeg, size_t *tamanho, uint8_t qualidade) {
  if (!pixelsPrevia || xSemaphoreTake(travaPrevia, pdMS_TO_TICKS(100)) != pdTRUE) {
    return false;
  }
  const bool convertido = solicitarQuadro() && frame2jpg(&quadroPrevia, qualidade, jpeg, tamanho);
  xSemaphoreGive(travaPrevia);
  if (convertido && *tamanho > 0 && *tamanho <= 262144) return true;
  free(*jpeg);
  *jpeg = nullptr;
  return false;
}

bool analisarRostoGato(bool &detectado) {
  if (!pixelsPrevia || xSemaphoreTake(travaPrevia, pdMS_TO_TICKS(100)) != pdTRUE) {
    return false;
  }
  const bool recebido = solicitarQuadro();
  if (recebido) {
    // Usa uma cópia do quadro e mantém a tarefa de câmera no modo original.
    static CatFaceDetectMN03 modelo(0.5F, 0.3F, 10, 0.3F);
    auto *pixels = reinterpret_cast<uint16_t *>(quadroPrevia.buf);
    const int altura = quadroPrevia.height;
    const int largura = quadroPrevia.width;
    detectado = !modelo.infer(pixels, {altura, largura, 3}).empty();
  }
  xSemaphoreGive(travaPrevia);
  return recebido;
}
}  // namespace

bool gerarJpeg(uint8_t **jpeg, size_t *tamanho) {
  return gerarJpegQualidade(jpeg, tamanho, 40);
}

bool enviarJpegUsb() {
  uint8_t *jpeg = nullptr;
  size_t tamanho = 0;
  if (!gerarJpeg(&jpeg, &tamanho)) {
    Serial.println("SEM_QUADRO");
    return false;
  }
  Serial.printf("JPEG,%lu\n", static_cast<unsigned long>(tamanho));
  const bool enviado = Serial.write(jpeg, tamanho) == tamanho;
  free(jpeg);
  return enviado;
}

void setup() {
  Serial.begin(115200);
  k10.begin();
  iniciarPrevia();
  k10.initScreen(2);
  coletaPronta = SD.begin(SS, SPI1, 4000000) && memoria.begin("portinha", false);
  if (!coletaPronta) {
    Serial.println("ERRO,coleta indisponivel; verifique o microSD FAT32");
  }
  detector.initAi();
  k10.initBgCamerImage();
  iniciarPainelK10([](bool mostrar) { k10.setBgCamerImage(mostrar); });
  atualizarPainelK10();
  detector.setMotinoThreshold(LIMIAR_MOVIMENTO);
  detector.switchAiMode(AIRecognition::Move);
  iniciarRede();
  iniciarInternet();
  inicioCamera = millis();
  Serial.println("PRONTO,A=sobe; B=desce; A+B=seleciona");
}

void loop() {
  delay(10);
  const uint32_t agora = millis();
  const bool a = k10.buttonA->isPressed();
  const bool b = k10.buttonB->isPressed();
  const bool fotoManual = navegarPainelK10(botoes.atualizar(a, b, agora));
  static bool modoGato = false;
  static bool resultadoGato = false;
  static bool primeiraAnalise = true;
  static uint32_t ultimaAnaliseGato = 0;
  const bool teste = testeGatoAbertoK10();
  if (teste != modoGato) {
    modoGato = teste;
    resultadoGato = false;
    primeiraAnalise = true;
    ultimaAnaliseGato = agora;
    publicarEstadoTesteGato(teste ? EstadoTesteGato::Aguardando :
                                   EstadoTesteGato::Inativo);
    Serial.println(teste ? "MODO,GATO" : "MODO,MOVIMENTO");
  }
  const uint32_t instante = millis();
  if (modoGato && instante - ultimaAnaliseGato >= INTERVALO_TESTE_GATO_MS) {
    ultimaAnaliseGato = instante;
    bool detectado = false;
    if (analisarRostoGato(detectado) && (primeiraAnalise || detectado != resultadoGato)) {
      primeiraAnalise = false;
      resultadoGato = detectado;
      mostrarResultadoGatoK10(detectado);
      publicarEstadoTesteGato(detectado ? EstadoTesteGato::Detectado :
                                          EstadoTesteGato::Ausente);
      Serial.println(detectado ? "GATO,DETECTADO" : "GATO,AUSENTE");
    }
  }
  atualizarPainelK10();
  const bool movimento = !modoGato && instante - inicioCamera >= ESTABILIZACAO_MS &&
                         detector.isDetectContent(AIRecognition::Move);
  const bool disponivel = !fotoTentada || instante - ultimaTentativa >= INTERVALO_FOTOS_MS;
  if (coletaPronta && (fotoManual || (movimento && disponivel))) {
    capturar();
    ultimaTentativa = millis();
    fotoTentada = true;
  }
  tratarComandosUsb();
}
