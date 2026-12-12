#include "internet.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <atomic>
#include <sys/time.h>

#include "cartao.h"
#include "rede.h"

extern const char cadeiaCa[] asm("_binary_internet_ca_pem_start");

namespace {
constexpr size_t CABECALHO = 41;
constexpr size_t LIMITE_LISTA = 512 * 1024;
std::atomic<uint32_t> versao{0};
std::atomic<bool> conectada{false};
std::atomic<int> erroTls{0}, codigoHttp{0}, erroServico{0}, fase{0};

struct Pedido {
  String id;
  String operacao;
  String foto;
};

class CanalK10 {
 public:
  CanalK10(const String &host, const String &chave) : base("https://" + host), token(chave) {}

  int pedido(String &mensagem) {
    WiFiClientSecure tls;
    configurar(tls);
    HTTPClient http;
    if (!abrir(http, tls, "/placa/pedido")) return -1;
    const int codigo = http.GET();
    if (codigo == 200) {
      mensagem = http.getString();
      if (mensagem.length() > 125) mensagem.clear();
    }
    if (codigo == 403 && http.getSize() > 0 && http.getSize() <= 16384) {
      const String resposta = http.getString();
      const int inicio = resposta.indexOf("error code:");
      if (inicio >= 0) erroServico.store(resposta.substring(inicio + 11).toInt());
    }
    registrar(tls, codigo);
    return codigo;
  }

  void enviar(uint8_t *dados, size_t tamanho) {
    WiFiClientSecure tls;
    configurar(tls);
    HTTPClient http;
    if (!abrir(http, tls, "/placa/resposta")) return;
    http.addHeader("Content-Type", "application/octet-stream");
    const int codigo = http.POST(dados, tamanho);
    registrar(tls, codigo);
  }

 private:
  const String base;
  const String token;

  void configurar(WiFiClientSecure &tls) {
    tls.setCACert(cadeiaCa);
    tls.setHandshakeTimeout(7);
  }

  bool abrir(HTTPClient &http, WiFiClientSecure &tls, const char *rota) {
    http.setConnectTimeout(6500);
    http.setTimeout(17500);
    http.useHTTP10(true);
    if (!http.begin(tls, base + rota)) return false;
    http.setUserAgent("PortaDePets/1.0");
    http.addHeader("Accept", "*/*");
    http.addHeader("X-Porta-Pets-Key", token);
    return true;
  }

  void registrar(WiFiClientSecure &tls, int codigo) {
    codigoHttp.store(codigo);
    if (codigo < 0) {
      char descricao[80];
      erroTls.store(tls.lastError(descricao, sizeof(descricao)));
    } else {
      erroTls.store(0);
    }
  }
};

bool hostValido(const String &host) {
  if (host.length() < 16 || host.length() > 150 || !host.endsWith(".workers.dev") ||
      host[0] == '.' || host.indexOf("..") >= 0) return false;
  for (unsigned i = 0; i < host.length(); ++i) {
    const char c = host[i];
    if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '.') return false;
  }
  return true;
}

bool chaveValida(const String &chave) {
  if (chave.length() != 64) return false;
  for (unsigned i = 0; i < chave.length(); ++i) {
    const char c = chave[i];
    if (!(c >= 'a' && c <= 'f') && !(c >= '0' && c <= '9')) return false;
  }
  return true;
}

String lerConfiguracao() {
  Preferences prefs;
  if (!prefs.begin("internet", true)) return "";
  const String valor = prefs.getString("pareamento", "");
  prefs.end();
  return valor;
}

void escreverCabecalho(uint8_t *resposta, const String &id, int status) {
  char texto[CABECALHO + 1];
  snprintf(texto, sizeof(texto), "%s\n%d\n", id.c_str(), status);
  memcpy(resposta, texto, CABECALHO);
}

void enviar(CanalK10 &canal, const Pedido &pedido, int status,
            const uint8_t *dados = nullptr, size_t tamanho = 0) {
  if (!tamanho) {
    uint8_t cabecalho[CABECALHO];
    escreverCabecalho(cabecalho, pedido.id, status);
    canal.enviar(cabecalho, sizeof(cabecalho));
    return;
  }
  auto *resposta = static_cast<uint8_t *>(ps_malloc(CABECALHO + tamanho));
  if (!resposta) {
    enviar(canal, pedido, 503);
    return;
  }
  escreverCabecalho(resposta, pedido.id, status);
  memcpy(resposta + CABECALHO, dados, tamanho);
  canal.enviar(resposta, CABECALHO + tamanho);
  free(resposta);
}

void enviarFoto(CanalK10 &canal, const Pedido &pedido) {
  size_t tamanho;
  File foto = abrirFoto(pedido.foto, tamanho);
  if (!foto) {
    enviar(canal, pedido, 404);
    return;
  }
  auto *resposta = static_cast<uint8_t *>(ps_malloc(CABECALHO + tamanho));
  size_t lidos = 0;
  while (resposta && lidos < tamanho) {
    const size_t bloco = lerFoto(foto, resposta + CABECALHO + lidos, min(tamanho - lidos, size_t(1024)));
    if (!bloco) break;
    lidos += bloco;
  }
  fecharFoto(foto);
  if (resposta && lidos == tamanho) {
    escreverCabecalho(resposta, pedido.id, 200);
    canal.enviar(resposta, CABECALHO + tamanho);
  } else {
    enviar(canal, pedido, 503);
  }
  free(resposta);
}

void atender(CanalK10 &canal, const Pedido &pedido) {
  if (pedido.operacao == "status") {
    char dados[80];
    const int tamanho = snprintf(dados, sizeof(dados), "{\"ip\":\"%s\",\"rssi\":%d}",
                                 estadoRede().c_str(), sinalRede());
    enviar(canal, pedido, 200, reinterpret_cast<const uint8_t *>(dados), tamanho);
  } else if (pedido.operacao == "frame") {
    uint8_t *jpeg = nullptr;
    size_t tamanho = 0;
    if (gerarJpeg(&jpeg, &tamanho)) {
      enviar(canal, pedido, 200, jpeg, tamanho);
      free(jpeg);
    } else {
      enviar(canal, pedido, 503);
    }
  } else if (!cartaoPronto()) {
    enviar(canal, pedido, 503);
  } else if (pedido.operacao == "list") {
    struct Lista { String nomes; bool completa = true; } lista;
    listarFotos([](const char *nome, void *contexto) {
      auto &itens = *static_cast<Lista *>(contexto);
      if (!itens.completa) return;
      itens.completa = itens.nomes.length() + strlen(nome) + 1 <= LIMITE_LISTA &&
                       itens.nomes.concat(nome) && itens.nomes.concat('\n');
    }, &lista);
    enviar(canal, pedido, lista.completa ? 200 : 503,
           reinterpret_cast<const uint8_t *>(lista.nomes.c_str()),
           lista.completa ? lista.nomes.length() : 0);
  } else if (pedido.operacao == "photo" && nomeFotoValido(pedido.foto)) {
    enviarFoto(canal, pedido);
  } else if (pedido.operacao == "delete" && nomeFotoValido(pedido.foto)) {
    enviar(canal, pedido, apagarFoto(pedido.foto) ? 204 : 409);
  }
}

void tarefaInternet(void *) {
  configTime(0, 0, "time.cloudflare.com", "time.google.com");
  while (true) {
    const uint32_t atual = versao.load();
    const String configuracao = lerConfiguracao();
    const int separador = configuracao.indexOf(',');
    fase.store(separador < 0 ? 1 : 2);
    if (separador < 0 || WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(1500));
      continue;
    }
    CanalK10 canal(configuracao.substring(0, separador), configuracao.substring(separador + 1));
    fase.store(3);
    while (atual == versao.load() && WiFi.status() == WL_CONNECTED) {
      String mensagem;
      const int codigo = canal.pedido(mensagem);
      conectada.store(codigo == 200 || codigo == 204);
      if (codigo == 200) {
        const int fimOperacao = mensagem.indexOf('\n', 37);
        if (mensagem.length() >= 38 && mensagem[36] == '\n' && fimOperacao > 37) {
          atender(canal, {mensagem.substring(0, 36), mensagem.substring(37, fimOperacao),
                           mensagem.substring(fimOperacao + 1)});
        }
      } else if (codigo != 204) {
        vTaskDelay(pdMS_TO_TICKS(6000));
      }
    }
    conectada.store(false);
  }
}
}  // namespace

void iniciarInternet() {
  if (xTaskCreate(tarefaInternet, "porta-internet", 8192, nullptr, 1, nullptr) != pdPASS) {
    fase.store(-1);
  }
}

bool configurarInternet(const char *configuracao) {
  const String linha(configuracao);
  const int primeiro = linha.indexOf(',');
  const int segundo = linha.indexOf(',', primeiro + 1);
  if (primeiro <= 0 || segundo <= primeiro ||
      !hostValido(linha.substring(0, primeiro)) ||
      !chaveValida(linha.substring(primeiro + 1, segundo))) return false;
  char *fim;
  const char *relogio = configuracao + segundo + 1;
  const time_t agora = strtoll(relogio, &fim, 10);
  if (*fim || agora < 1700000000) return false;
  Preferences prefs;
  if (!prefs.begin("internet", false)) return false;
  const bool salvo = prefs.putString("pareamento", linha.substring(0, segundo)) != 0;
  prefs.end();
  if (salvo) {
    const timeval horario = {agora, 0};
    settimeofday(&horario, nullptr);
    ++versao;
  }
  return salvo;
}

bool internetConectada() {
  return conectada.load();
}

String diagnosticoInternet() {
  return String(fase.load()) + "," + String(internetConectada()) + "," +
      String(erroTls.load()) + "," + String(codigoHttp.load()) + "," +
      String(erroServico.load()) + "," + String((unsigned long)time(nullptr));
}
