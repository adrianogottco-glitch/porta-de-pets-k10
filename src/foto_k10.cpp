#include "foto_k10.h"
#include "cartao.h"
#include "esp_jpg_decode.h"

#include <algorithm>
#include <memory>

#define LODEPNG_NO_COMPILE_CPP
extern "C" {
#include "src/extra/libs/png/lodepng.h"
}

namespace {
constexpr unsigned LADO_MAXIMO = 204;
constexpr unsigned LIMITE_DIMENSAO = 4096;

struct Imagem {
  unsigned largura = 0, altura = 0;
  unsigned larguraOrigem = 0, alturaOrigem = 0;
  lv_color_t *pixels = nullptr;

  bool preparar(unsigned w, unsigned h) {
    if (!w || !h || w > LIMITE_DIMENSAO || h > LIMITE_DIMENSAO) return false;
    larguraOrigem = w;
    alturaOrigem = h;
    const unsigned divisor = std::max(LADO_MAXIMO, std::max(w, h));
    largura = std::max(1u, w * LADO_MAXIMO / divisor);
    altura = std::max(1u, h * LADO_MAXIMO / divisor);
    pixels = static_cast<lv_color_t *>(ps_malloc(largura * altura * sizeof(lv_color_t)));
    return pixels != nullptr;
  }
};

uint16_t le16(const uint8_t *p) {
  return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

uint32_t le32(const uint8_t *p) {
  return le16(p) | (uint32_t(le16(p + 2)) << 16);
}

bool decodificarBmp(const uint8_t *dados, size_t tamanho, Imagem &imagem) {
  if (tamanho < 54 || dados[0] != 'B' || dados[1] != 'M') return false;
  unsigned inicio = le32(dados + 10);
  const unsigned largura = le32(dados + 18);
  const int32_t alturaBmp = le32(dados + 22);
  if (!largura || largura > LIMITE_DIMENSAO || !alturaBmp ||
      alturaBmp < -int(LIMITE_DIMENSAO) || alturaBmp > int(LIMITE_DIMENSAO)) return false;
  const unsigned altura = abs(alturaBmp);
  const unsigned bits = le16(dados + 28);
  const unsigned compressao = le32(dados + 30);
  const bool rgb565 = bits == 16 && compressao == 3 && tamanho >= 66 &&
      le32(dados + 54) == 0xF800 && le32(dados + 58) == 0x07E0 && le32(dados + 62) == 0x001F;
  if (!rgb565 && (compressao != 0 || (bits != 16 && bits != 24 && bits != 32))) return false;
  const unsigned passo = (largura * (bits / 8) + 3) & ~3u;
  // Capturas antigas gravavam as máscaras RGB565 sem avançar o offset do cabeçalho.
  if (rgb565 && inicio == 54 && tamanho - 66 == altura * passo) inicio = 66;
  if (rgb565 && inicio < 66) return false;
  if (inicio < 54 || inicio > tamanho || altura > (tamanho - inicio) / passo ||
      !imagem.preparar(largura, altura)) return false;

  for (unsigned y = 0; y < imagem.altura; ++y) {
    unsigned linha = y * altura / imagem.altura;
    if (alturaBmp > 0) linha = altura - 1 - linha;
    const uint8_t *origem = dados + inicio + linha * passo;
    for (unsigned x = 0; x < imagem.largura; ++x) {
      const uint8_t *pixel = origem + (x * largura / imagem.largura) * (bits / 8);
      lv_color_t cor;
      if (bits == 16) {
        const uint16_t valor = le16(pixel);
        cor = lv_color_make(((valor >> (rgb565 ? 11 : 10)) & 31) * 255 / 31,
                            ((valor >> 5) & (rgb565 ? 63 : 31)) * 255 / (rgb565 ? 63 : 31),
                            (valor & 31) * 255 / 31);
      } else {
        cor = lv_color_make(pixel[2], pixel[1], pixel[0]);
      }
      imagem.pixels[y * imagem.largura + x] = cor;
    }
  }
  return true;
}

struct EntradaJpeg {
  const uint8_t *dados;
  Imagem &imagem;
};

size_t lerJpeg(void *contexto, size_t inicio, uint8_t *destino, size_t quantidade) {
  if (destino) memcpy(destino, static_cast<EntradaJpeg *>(contexto)->dados + inicio, quantidade);
  return quantidade;
}

void copiarBloco(Imagem &imagem, unsigned x, unsigned y, unsigned w, unsigned h,
                 const uint8_t *rgb) {
  const unsigned ow = imagem.larguraOrigem, oh = imagem.alturaOrigem;
  const unsigned dw = imagem.largura, dh = imagem.altura;
  const unsigned fimX = std::min(dw, ((x + w) * dw + ow - 1) / ow);
  const unsigned fimY = std::min(dh, ((y + h) * dh + oh - 1) / oh);
  for (unsigned linha = (y * dh + oh - 1) / oh; linha < fimY; ++linha) {
    for (unsigned coluna = (x * dw + ow - 1) / ow; coluna < fimX; ++coluna) {
      const uint8_t *pixel = rgb + 3 * ((linha * oh / dh - y) * w + coluna * ow / dw - x);
      imagem.pixels[linha * dw + coluna] = lv_color_make(pixel[0], pixel[1], pixel[2]);
    }
  }
}

bool receberJpeg(void *contexto, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t *dados) {
  Imagem &imagem = static_cast<EntradaJpeg *>(contexto)->imagem;
  if (!dados) return x || y || imagem.preparar(w, h);
  if (!imagem.pixels) return false;
  copiarBloco(imagem, x, y, w, h, dados);
  return true;
}

bool decodificarPng(const uint8_t *dados, size_t tamanho, Imagem &imagem) {
  unsigned largura = 0, altura = 0;
  LodePNGState estado;
  lodepng_state_init(&estado);
  const unsigned erro = lodepng_inspect(&largura, &altura, &estado, dados, tamanho);
  lodepng_state_cleanup(&estado);
  if (erro || !largura || !altura || largura > 1024 || altura > 1024 ||
      !imagem.preparar(largura, altura)) return false;
  uint8_t *rgb = nullptr;
  const unsigned resultado = lodepng_decode24(&rgb, &largura, &altura, dados, tamanho);
  if (!resultado) copiarBloco(imagem, 0, 0, largura, altura, rgb);
  free(rgb);
  return resultado == 0;
}
lv_img_dsc_t decodificarFotoK10(const uint8_t *dados, size_t tamanho) {
  if (tamanho < 8) return {};
  Imagem imagem;
  bool decodificada = false;
  if (dados[0] == 'B' && dados[1] == 'M') {
    decodificada = decodificarBmp(dados, tamanho, imagem);
  } else if (dados[0] == 0xff && dados[1] == 0xd8) {
    EntradaJpeg entrada{dados, imagem};
    decodificada = esp_jpg_decode(tamanho, JPG_SCALE_NONE, lerJpeg, receberJpeg, &entrada) == ESP_OK;
  } else if (memcmp(dados, "\x89PNG\r\n\x1a\n", 8) == 0) {
    decodificada = decodificarPng(dados, tamanho, imagem);
  }
  if (!decodificada || !imagem.pixels) {
    free(imagem.pixels);
    return {};
  }

  lv_img_dsc_t resultado = {};
  resultado.header.cf = LV_IMG_CF_TRUE_COLOR;
  resultado.header.w = imagem.largura;
  resultado.header.h = imagem.altura;
  resultado.data_size = imagem.largura * imagem.altura * sizeof(lv_color_t);
  resultado.data = reinterpret_cast<const uint8_t *>(imagem.pixels);
  return resultado;
}
}  // namespace

lv_img_dsc_t carregarFotoK10(const String &nome) {
  size_t tamanho;
  File foto = abrirFoto(nome, tamanho);
  if (!foto) return {};
  std::unique_ptr<uint8_t, decltype(&free)> dados(
      static_cast<uint8_t *>(ps_malloc(tamanho)), free);
  size_t lidos = 0;
  while (dados && lidos < tamanho) {
    const size_t bloco = lerFoto(foto, dados.get() + lidos,
                                std::min(tamanho - lidos, size_t(1024)));
    if (!bloco) break;
    lidos += bloco;
  }
  fecharFoto(foto);
  return lidos == tamanho ? decodificarFotoK10(dados.get(), tamanho) : lv_img_dsc_t{};
}
