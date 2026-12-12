#pragma once

#include <Arduino.h>
#include "lvgl.h"

// On success, the caller owns the descriptor's pixel buffer.
lv_img_dsc_t carregarFotoK10(const String &nome);
