#include "rede.h"
#include "painel_k10.h"
#include "cartao.h"
#include "internet.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <atomic>

namespace {
Preferences rede;
httpd_handle_t servidor = nullptr;
String chave;
char comando[340];
size_t usados = 0;
bool recebendo = false;
char tipoComando = 0;
uint32_t recebidoEm = 0;
std::atomic<uint8_t> motivoWifi{0};
enum class ComandoTesteGato : uint8_t { Nenhum, Iniciar, Encerrar };
std::atomic<ComandoTesteGato> comandoTesteGato{ComandoTesteGato::Nenhum};
std::atomic<EstadoTesteGato> estadoTesteGato{EstadoTesteGato::Inativo};
struct PerfilWifi { String ssid; String senha; };
PerfilWifi perfis[2];
const char *const camposSSID[] = {"ssid", "ssid2"};
const char *const camposSenha[] = {"senha", "senha2"};
uint8_t perfilTentado = 0;
uint32_t iniciouTentativa = 0;
bool estavaConectado = false;

bool decodificar(const String &hex, char *saida, size_t capacidade) {
  const size_t n = hex.length();
  if (n % 2 || n / 2 >= capacidade) return false;
  for (size_t i = 0; i < n; i += 2) {
    const char a = hex[i], b = hex[i + 1];
    if (!isxdigit(a) || !isxdigit(b)) return false;
    char par[] = {a, b, 0};
    const auto valor = strtoul(par, nullptr, 16);
    if (valor == 0) return false;
    saida[i / 2] = static_cast<char>(valor);
  }
  saida[n / 2] = 0;
  return true;
}

bool autorizado(httpd_req_t *pedido) {
  char token[65];
  return httpd_req_get_hdr_value_str(pedido, "X-Portinha-Key", token, sizeof(token)) == ESP_OK &&
         !chave.isEmpty() && chave == token;
}

esp_err_t negarAcesso(httpd_req_t *pedido) {
  httpd_resp_set_status(pedido, "401 Unauthorized");
  return httpd_resp_sendstr(pedido, "Acesso restrito");
}

esp_err_t responderEstado(httpd_req_t *pedido) {
  if (!autorizado(pedido)) return negarAcesso(pedido);
  char corpo[80];
  snprintf(corpo, sizeof(corpo), "{\"ip\":\"%s\",\"rssi\":%d}",
           estadoRede().c_str(), sinalRede());
  httpd_resp_set_type(pedido, "application/json");
  httpd_resp_set_hdr(pedido, "Cache-Control", "no-store");
  return httpd_resp_sendstr(pedido, corpo);
}

const char *textoTesteGato() {
  switch (estadoTesteGato.load()) {
    case EstadoTesteGato::Aguardando: return "AGUARDANDO";
    case EstadoTesteGato::Ausente: return "AUSENTE";
    case EstadoTesteGato::Detectado: return "DETECTADO";
    default: return "INATIVO";
  }
}

void aplicarComandoTesteGato(ComandoTesteGato comandoGato) {
  if (comandoGato == ComandoTesteGato::Iniciar && !testeGatoAbertoK10()) {
    abrirTelaK10(TelaK10::TesteGato);
  } else if (comandoGato == ComandoTesteGato::Encerrar && testeGatoAbertoK10()) {
    abrirTelaK10(TelaK10::Menu);
  }
}

esp_err_t responderTesteGato(httpd_req_t *pedido) {
  if (!autorizado(pedido)) return negarAcesso(pedido);
  httpd_resp_set_type(pedido, "text/plain");
  httpd_resp_set_hdr(pedido, "Cache-Control", "no-store");
  if (pedido->method == HTTP_GET) return httpd_resp_sendstr(pedido, textoTesteGato());

  char consulta[16];
  if (pedido->content_len != 0 ||
      httpd_req_get_url_query_str(pedido, consulta, sizeof(consulta)) != ESP_OK ||
      (strcmp(consulta, "ativo=1") != 0 && strcmp(consulta, "ativo=0") != 0)) {
    httpd_resp_set_status(pedido, "400 Bad Request");
    return httpd_resp_sendstr(pedido, "Use ativo=1 ou ativo=0");
  }
  // O loop principal é o único que altera a tela e o modo de captura.
  comandoTesteGato.store(consulta[6] == '1' ? ComandoTesteGato::Iniciar :
                                               ComandoTesteGato::Encerrar);
  httpd_resp_set_status(pedido, "202 Accepted");
  return httpd_resp_sendstr(pedido, "ACEITO");
}

esp_err_t responderImagem(httpd_req_t *pedido) {
  if (!autorizado(pedido)) return negarAcesso(pedido);
  uint8_t *jpeg = nullptr;
  size_t tamanho = 0;
  if (!gerarJpeg(&jpeg, &tamanho)) {
    httpd_resp_set_status(pedido, "503 Service Unavailable");
    return httpd_resp_sendstr(pedido, "Aguardando quadro");
  }
  httpd_resp_set_type(pedido, "image/jpeg");
  httpd_resp_set_hdr(pedido, "Cache-Control", "no-store");
  const auto resultado = httpd_resp_send(pedido, reinterpret_cast<char *>(jpeg), tamanho);
  free(jpeg);
  return resultado;
}

esp_err_t cartaoIndisponivel(httpd_req_t *pedido) {
  httpd_resp_set_status(pedido, "503 Service Unavailable");
  return httpd_resp_sendstr(pedido, "microSD indisponivel");
}

esp_err_t responderCartao(httpd_req_t *pedido) {
  if (!autorizado(pedido)) return negarAcesso(pedido);
  if (!cartaoPronto()) return cartaoIndisponivel(pedido);
  httpd_resp_set_type(pedido, "text/plain");
  httpd_resp_set_hdr(pedido, "Cache-Control", "no-store");
  struct Envio { httpd_req_t *req; esp_err_t resultado; } envio{pedido, ESP_OK};
  listarFotos([](const char *nome, void *contexto) {
    auto &atual = *static_cast<Envio *>(contexto);
    if (atual.resultado == ESP_OK) {
      const String linha = String(nome) + "\n";
      atual.resultado = httpd_resp_send_chunk(atual.req, linha.c_str(), linha.length());
    }
  }, &envio);
  return envio.resultado == ESP_OK ? httpd_resp_send_chunk(pedido, nullptr, 0) : envio.resultado;
}

esp_err_t responderFoto(httpd_req_t *pedido) {
  if (!autorizado(pedido)) return negarAcesso(pedido);
  if (!cartaoPronto()) return cartaoIndisponivel(pedido);
  char consulta[85], nome[64];
  size_t tamanho = 0;
  if (httpd_req_get_url_query_str(pedido, consulta, sizeof(consulta)) == ESP_OK &&
      httpd_query_key_value(consulta, "nome", nome, sizeof(nome)) == ESP_OK) {
    File foto = abrirFoto(nome, tamanho);
    if (foto) {
      auto *dados = static_cast<uint8_t *>(ps_malloc(1024));
      if (!dados) {
        fecharFoto(foto);
        return cartaoIndisponivel(pedido);
      }
      httpd_resp_set_type(pedido, "application/octet-stream");
      esp_err_t resultado = ESP_OK;
      while (tamanho && resultado == ESP_OK) {
        const size_t lidos = lerFoto(foto, dados, min(tamanho, size_t(1024)));
        if (!lidos) { resultado = ESP_FAIL; break; }
        resultado = httpd_resp_send_chunk(pedido, reinterpret_cast<char *>(dados), lidos);
        tamanho -= lidos;
      }
      fecharFoto(foto);
      free(dados);
      return resultado == ESP_OK ? httpd_resp_send_chunk(pedido, nullptr, 0) : resultado;
    }
  }
  httpd_resp_set_status(pedido, "404 Not Found");
  return httpd_resp_sendstr(pedido, "Foto indisponivel");
}

void enviarFotoUsb(const String &nome) {
  size_t falta = 0;
  File foto = abrirFoto(nome, falta);
  if (!foto) {
    Serial.println("SD_ERRO");
    return;
  }
  Serial.printf("BMP,%lu\n", static_cast<unsigned long>(falta));
  uint8_t dados[1024];
  while (falta) {
    const size_t lidos = lerFoto(foto, dados, min(falta, sizeof(dados)));
    if (!lidos || Serial.write(dados, lidos) != lidos) break;
    falta -= lidos;
  }
  fecharFoto(foto);
}

void tentarPerfil(uint8_t indice) {
  perfilTentado = indice;
  iniciouTentativa = millis();
  estavaConectado = false;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false, false);
  motivoWifi.store(0);
  WiFi.begin(perfis[indice].ssid.c_str(), perfis[indice].senha.c_str());
}

void atualizarConexao() {
  if (chave.isEmpty() || perfis[perfilTentado].ssid.isEmpty()) return;
  if (WiFi.status() == WL_CONNECTED) {
    if (!estavaConectado && rede.getUChar("preferido", 0) != perfilTentado) {
      rede.putUChar("preferido", perfilTentado);
    }
    estavaConectado = true;
    return;
  }
  if (estavaConectado) {
    estavaConectado = false;
    iniciouTentativa = millis();
  }
  if (millis() - iniciouTentativa < 15000) return;
  const uint8_t outro = 1 - perfilTentado;
  tentarPerfil(perfis[outro].ssid.isEmpty() ? perfilTentado : outro);
}

void configurar(const String &linha) {
  const int primeira = linha.indexOf(',');
  const int segunda = linha.indexOf(',', primeira + 1);
  char ssid[33], senha[65];
  const String token = linha.substring(segunda + 1);
  bool tokenValido = token.length() == 48;
  for (size_t i = 0; tokenValido && i < token.length(); ++i) {
    tokenValido = isxdigit(token[i]);
  }
  if (primeira <= 0 || segunda < 0 || !tokenValido ||
      !decodificar(linha.substring(0, primeira), ssid, sizeof(ssid)) ||
      !decodificar(linha.substring(primeira + 1, segunda), senha, sizeof(senha))) {
    Serial.println("WIFI_ERRO");
    return;
  }
  uint8_t indice = 2;
  for (uint8_t i = 0; i < 2; ++i) {
    if (perfis[i].ssid == ssid) { indice = i; break; }
    if (indice == 2 && perfis[i].ssid.isEmpty()) indice = i;
  }
  if (indice == 2) {
    memset(senha, 0, sizeof(senha));
    Serial.println("WIFI_CHEIO");
    return;
  }
  if (!rede.putString(camposSSID[indice], ssid) ||
      (senha[0] && !rede.putString(camposSenha[indice], senha)) ||
      !rede.putString("chave", token)) {
    memset(senha, 0, sizeof(senha));
    Serial.println("WIFI_ERRO");
    return;
  }
  if (!senha[0]) rede.remove(camposSenha[indice]);
  if (servidor && chave != token) {
    httpd_stop(servidor);
    servidor = nullptr;
  }
  chave = token;
  perfis[indice].ssid = ssid;
  perfis[indice].senha = senha;
  memset(senha, 0, sizeof(senha));
  Serial.println("WIFI_OK");
  tentarPerfil(indice);
}
}  // namespace

String estadoRede() {
  if (WiFi.status() == WL_CONNECTED) return WiFi.localIP().toString();
  if (chave.isEmpty()) return "Sem WiFi configurado";
  switch (motivoWifi.load()) {
    case WIFI_REASON_NO_AP_FOUND: return "Rede 2.4 GHz nao encontrada";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: return "Falha de autenticacao WiFi";
    default: return "Conectando WiFi";
  }
}

int sinalRede() {
  return WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
}

void iniciarRede() {
  if (!rede.begin("portinha-wifi", false)) return;
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    motivoWifi.store(info.wifi_sta_disconnected.reason);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  for (uint8_t i = 0; i < 2; ++i) {
    perfis[i].ssid = rede.getString(camposSSID[i]);
    perfis[i].senha = rede.getString(camposSenha[i]);
  }
  chave = rede.getString("chave");
  const uint8_t preferido = rede.getUChar("preferido", 0) == 1 ? 1 : 0;
  const uint8_t inicial = perfis[preferido].ssid.isEmpty() ? 1 - preferido : preferido;
  if (!chave.isEmpty() && !perfis[inicial].ssid.isEmpty()) tentarPerfil(inicial);
}

static void listarRedesUsb() {
  const bool conectarDepois = WiFi.status() != WL_CONNECTED &&
      !perfis[perfilTentado].ssid.isEmpty();
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  if (conectarDepois) WiFi.disconnect(false, false);
  const int total = WiFi.scanNetworks(false, false);
  for (int i = 0; i < total; ++i) {
    Serial.printf("REDE,%d,%s\n", WiFi.channel(i), WiFi.SSID(i).c_str());
  }
  WiFi.scanDelete();
  Serial.println("REDES_FIM");
  if (conectarDepois) tentarPerfil(perfilTentado);
}

void publicarEstadoTesteGato(EstadoTesteGato estado) {
  estadoTesteGato.store(estado);
}

void tratarComandosUsb() {
  aplicarComandoTesteGato(comandoTesteGato.exchange(ComandoTesteGato::Nenhum));
  atualizarConexao();
  static uint32_t ultimaTentativaServidor = 0;
  const IPAddress ip = WiFi.localIP();
  const bool redePrivada = WiFi.status() == WL_CONNECTED &&
      (ip[0] == 10 || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
       (ip[0] == 192 && ip[1] == 168));
  if (servidor && !redePrivada) {
    httpd_stop(servidor);
    servidor = nullptr;
  }
  if (!servidor && redePrivada &&
      millis() - ultimaTentativaServidor >= 3000) {
    ultimaTentativaServidor = millis();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 8080;
    // A transferência do microSD passa pelo FAT e pelo HTTP na mesma tarefa.
    config.stack_size = 7168;
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    config.lru_purge_enable = true;
    const esp_err_t erro = httpd_start(&servidor, &config);
    if (erro == ESP_OK) {
      httpd_uri_t rota = {};
      rota.uri = "/frame.jpg";
      rota.method = HTTP_GET;
      rota.handler = responderImagem;
      httpd_register_uri_handler(servidor, &rota);
      rota.uri = "/status";
      rota.handler = responderEstado;
      httpd_register_uri_handler(servidor, &rota);
      rota.uri = "/card";
      rota.handler = responderCartao;
      httpd_register_uri_handler(servidor, &rota);
      rota.uri = "/photo";
      rota.handler = responderFoto;
      httpd_register_uri_handler(servidor, &rota);
      rota.uri = "/cat-test";
      rota.handler = responderTesteGato;
      const esp_err_t estadoTeste = httpd_register_uri_handler(servidor, &rota);
      rota.method = HTTP_POST;
      const esp_err_t comandoTeste = httpd_register_uri_handler(servidor, &rota);
      if (estadoTeste != ESP_OK || comandoTeste != ESP_OK) Serial.println("HTTP,erro,teste de gato");
      Serial.println("HTTP,pronto");
    } else {
      Serial.printf("HTTP,erro,%s\n", esp_err_to_name(erro));
    }
  }

  if (recebendo && millis() - recebidoEm > 3000) {
    memset(comando, 0, sizeof(comando));
    recebendo = false;
  }
  for (int i = 0; i < 64 && Serial.available(); ++i) {
    const int byte = Serial.read();
    if (!recebendo) {
      if (byte == 'V') enviarJpegUsb();
      if (byte == 'F') capturarUsb();
      if (byte == 'G') aplicarComandoTesteGato(ComandoTesteGato::Iniciar);
      if (byte == 'H') aplicarComandoTesteGato(ComandoTesteGato::Encerrar);
      if (byte == 'J') Serial.printf("TESTE_GATO,%s\n", textoTesteGato());
      if (byte == 'Q') Serial.println("INTERNET_STATUS," + diagnosticoInternet());
      if (byte == 'I') Serial.println("WIFI_IP," + estadoRede());
      if (byte == 'N') Serial.println("WIFI_SSID," + (WiFi.status() == WL_CONNECTED ? WiFi.SSID() : ""));
      if (byte == 'P') {
        for (const auto &perfil : perfis) {
          if (!perfil.ssid.isEmpty()) Serial.println("WIFI_PERFIL," + perfil.ssid);
        }
        Serial.println("WIFI_PERFIS_FIM");
      }
      if (byte == 'R') {
        Serial.printf("WIFI_STATUS,%s,%d\n", estadoRede().c_str(), sinalRede());
      }
      if (byte == 'S') listarRedesUsb();
      if (byte == 'L') {
        if (!cartaoPronto()) {
          Serial.println("SD_INDISPONIVEL");
        } else {
          listarFotos([](const char *nome, void *) { Serial.printf("SD,%s\n", nome); }, nullptr);
          Serial.println("SD_FIM");
        }
      }
      if (byte == 'W' || byte == 'D' || byte == 'X' || byte == 'T') {
        usados = 0;
        recebendo = true;
        tipoComando = byte;
        recebidoEm = millis();
      }
    } else if (byte == '\n') {
      comando[usados] = 0;
      if (tipoComando == 'W') configurar(comando);
      else if (tipoComando == 'X') Serial.println(apagarFoto(comando) ? "SD_APAGADA" : "SD_ERRO");
      else if (tipoComando == 'T') Serial.println(configurarInternet(comando) ? "INTERNET_OK" : "INTERNET_ERRO");
      else enviarFotoUsb(comando);
      memset(comando, 0, sizeof(comando));
      recebendo = false;
    } else if (usados + 1 < sizeof(comando)) {
      comando[usados++] = byte;
      recebidoEm = millis();
    } else {
      recebendo = false;
      Serial.println("WIFI_ERRO");
    }
  }
}
