#include "cartao.h"
#include <algorithm>
#include "ff.h"

extern SemaphoreHandle_t xSPIlMutex;

bool nomeFotoValido(const String &nome) {
  if (nome.isEmpty() || nome.length() > 63) return false;
  const int ponto = nome.lastIndexOf('.');
  if (ponto <= 0) return false;
  for (int i = 0; i < ponto; ++i) {
    const unsigned char letra = nome[i];
    if (!isalnum(letra) && letra != '_' && letra != '-') return false;
  }
  String extensao = nome.substring(ponto);
  extensao.toLowerCase();
  return extensao == ".bmp" || extensao == ".jpg" || extensao == ".jpeg" || extensao == ".png";
}

void listarFotos(void (*receber)(const char *, void *), void *contexto) {
  if (!cartaoPronto()) return;
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  File pasta = SD.open("/");
  xSemaphoreGive(xSPIlMutex);
  if (!pasta) return;
  while (true) {
    xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
    File item = pasta.openNextFile();
    String nome = item && !item.isDirectory() ? item.name() : "";
    const bool fim = !item;
    item.close();
    xSemaphoreGive(xSPIlMutex);
    if (fim) break;
    if (nomeFotoValido(nome)) receber(nome.c_str(), contexto);
  }
  fecharFoto(pasta);
}

File abrirFoto(const String &nome, size_t &tamanho) {
  tamanho = 0;
  if (!cartaoPronto() || !nomeFotoValido(nome)) return File();
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  File foto = SD.open("/" + nome, FILE_READ);
  if (foto && !foto.isDirectory()) tamanho = foto.size();
  if (tamanho == 0 || tamanho > 2097152) foto.close();
  xSemaphoreGive(xSPIlMutex);
  return foto;
}

size_t lerFoto(File &foto, uint8_t *dados, size_t tamanho) {
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  const size_t lidos = foto.read(dados, tamanho);
  xSemaphoreGive(xSPIlMutex);
  return lidos <= tamanho ? lidos : 0;
}

void fecharFoto(File &foto) {
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  foto.close();
  xSemaphoreGive(xSPIlMutex);
}

bool apagarFoto(const String &nome) {
  if (!cartaoPronto() || !nomeFotoValido(nome)) return false;
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  const bool apagada = SD.remove("/" + nome);
  xSemaphoreGive(xSPIlMutex);
  return apagada;
}

bool gravarFoto(const char *caminho, const uint8_t *jpeg, size_t tamanho) {
  if (tamanho < 4 || jpeg[0] != 0xff || jpeg[1] != 0xd8 ||
      jpeg[tamanho - 2] != 0xff || jpeg[tamanho - 1] != 0xd9) {
    Serial.printf("CAPTURA_DIAG,JPEG,%u\n", unsigned(tamanho));
    return false;
  }

  // O microSD é o único volume FatFs nesta aplicação (unidade 0).
  // A API nativa do FatFs evita a falha EBADF na escrita pelo VFS do SDK.
  const char temporario[] = "0:/porta_captura.tmp";
  const String destino = String("0:") + caminho;
  xSemaphoreTake(xSPIlMutex, portMAX_DELAY);
  FIL arquivo {};
  FRESULT resultado = f_open(&arquivo, temporario, FA_WRITE | FA_CREATE_ALWAYS);
  const bool abriu = resultado == FR_OK;
  const char *etapa = "ABRIR";
  size_t gravados = 0;
  if (abriu) {
    etapa = "ESCREVER";
    // Um setor por vez para evitar a operação SPI de escrita multibloco.
    alignas(4) uint8_t bloco[512];
    while (gravados < tamanho && resultado == FR_OK) {
      const size_t quantidade = std::min(tamanho - gravados, sizeof(bloco));
      memcpy(bloco, jpeg + gravados, quantidade);
      UINT escritos = 0;
      resultado = f_write(&arquivo, bloco, quantidade, &escritos);
      gravados += escritos;
      if (resultado == FR_OK && escritos != quantidade) resultado = FR_DENIED;
    }
    const FRESULT fechamento = f_close(&arquivo);
    if (resultado == FR_OK) {
      etapa = "FECHAR";
      resultado = fechamento;
    }
  }

  if (resultado == FR_OK) {
    etapa = "CONFERIR";
    FILINFO info {};
    resultado = f_stat(temporario, &info);
    if (resultado == FR_OK && info.fsize != tamanho) resultado = FR_INT_ERR;
  }
  if (resultado == FR_OK) {
    etapa = "RENOMEAR";
    resultado = f_rename(temporario, destino.c_str());
  }
  if (resultado != FR_OK) {
    if (abriu) f_unlink(temporario);
    Serial.printf("CAPTURA_DIAG,FATFS,%s,%d,%u,%u\n", etapa, resultado,
                  unsigned(tamanho), unsigned(gravados));
  }
  xSemaphoreGive(xSPIlMutex);
  return resultado == FR_OK;
}
