#ifndef HDMI_DVI_H
#define HDMI_DVI_H

#include <stdbool.h>
#include <stdint.h>

#define TEXTMODE_COLS 80
#define TEXTMODE_ROWS 30

// Высота — число кодируемых строк. libdvi выводит каждую строку дважды.
#ifdef ORION_DVI_640
#define DVI_FRAME_WIDTH   640
#define DVI_FRAME_HEIGHT  240
#else
#define DVI_FRAME_WIDTH   800
#define DVI_FRAME_HEIGHT  300
#endif

static inline void graphics_set_flashmode(bool flash_line, bool flash_frame) {
    (void)flash_line; (void)flash_frame;
}
static inline void graphics_set_bgcolor(uint32_t color888) {
    (void)color888;
}

// Цикл кодирования строк. Занимает ядро целиком и не возвращается.
void hdmi_dvi_core_loop(void);

#if defined(PICO_RP2350) && !defined(ORION_DVI_ONLY)
// Передать один стереоотсчёт 16+16 бит в HDMI audio ring.
// До инициализации DVI отсчёт безопасно отбрасывается.
void hdmi_dvi_push_audio_sample(int16_t left, int16_t right);
#endif

#endif // HDMI_DVI_H
