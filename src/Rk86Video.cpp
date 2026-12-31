#include "Rk86Video.h"

#include <pico/stdlib.h>
#include <hardware/sync.h>

#include "graphics.h"

namespace {

#if defined(VGA_DRV)
constexpr int c_viewW = 512, c_viewH = 384;     // 1024x768, точки удвоены
#elif defined(ORION_DVI_640)
constexpr int c_viewW = 384, c_viewH = 288;     // 640x480, масштаб 5/6
#elif defined(HDMI_DVI)
constexpr int c_viewW = 400, c_viewH = 300;     // 800x600, точки удвоены
#elif defined(RGB_TV)
constexpr int c_viewW = 384, c_viewH = 288;
#elif defined(TV_NTSC)
constexpr int c_viewW = 400, c_viewH = 242;
#else
constexpr int c_viewW = 400, c_viewH = 287;     // PAL
#endif

struct Picture {
    const uint8_t* plane[3];
    int stride;
    int width;
    int height;
    int left;   // точка кадра у левого края окна, кратна 4 (без удвоения - 8)
    int top;    // строка кадра у верхнего края окна
    bool native;    // VGA: без удвоения точек
};

Picture pictures[2];
const Picture* volatile current = nullptr;

// Четыре соседние точки одной плоскости, младший бит - левая точка.
// Биты цвета стоят на своих местах, остаётся сложить плоскости.
#define SPREAD4(n, color) \
    ((((n) & 1) | ((n) & 2) << 7 | ((n) & 4) << 14 | ((n) & 8) << 21) * (color))
#define ROW4(color) { \
    SPREAD4( 0u, color), SPREAD4( 1u, color), SPREAD4( 2u, color), SPREAD4( 3u, color), \
    SPREAD4( 4u, color), SPREAD4( 5u, color), SPREAD4( 6u, color), SPREAD4( 7u, color), \
    SPREAD4( 8u, color), SPREAD4( 9u, color), SPREAD4(10u, color), SPREAD4(11u, color), \
    SPREAD4(12u, color), SPREAD4(13u, color), SPREAD4(14u, color), SPREAD4(15u, color) }

enum { PLANE_RED, PLANE_GREEN, PLANE_BLUE, PLANE_WHITE };
const uint32_t __not_in_flash("rk86video") spread4[4][16] = {
    ROW4(0x30u), ROW4(0x0cu), ROW4(0x03u), ROW4(0x3fu)
};

#ifdef VGA_DRV
// То же с удвоением: четыре точки в двух словах
struct Pair { uint32_t left, right; };
#define SPREAD2(n, color) \
    { (((n) & 1) * 0x0101u | ((n) & 2) * 0x00808000u) * (color), \
      (((n) >> 2 & 1) * 0x0101u | ((n) >> 2 & 2) * 0x00808000u) * (color) }
#define ROW2(color) { \
    SPREAD2( 0u, color), SPREAD2( 1u, color), SPREAD2( 2u, color), SPREAD2( 3u, color), \
    SPREAD2( 4u, color), SPREAD2( 5u, color), SPREAD2( 6u, color), SPREAD2( 7u, color), \
    SPREAD2( 8u, color), SPREAD2( 9u, color), SPREAD2(10u, color), SPREAD2(11u, color), \
    SPREAD2(12u, color), SPREAD2(13u, color), SPREAD2(14u, color), SPREAD2(15u, color) }

const Pair __not_in_flash("rk86video") spread2[4][16] = {
    ROW2(0x30u), ROW2(0x0cu), ROW2(0x03u), ROW2(0x3fu)
};
#endif

inline __attribute__((always_inline)) unsigned nibble(const uint8_t* line, int x)
{
    const uint8_t v = line[x >> 3];
    return (x & 4) ? v >> 4 : v & 15;
}

}

#ifdef VGA_DRV

// Строка VGA целиком, с битами синхронизации. false - пустая строка.
extern "C" bool __not_in_flash_func(graphics_render_vga_line)(uint32_t* out, int row, int shiftX)
{
    const Picture* p = current;
    if (!p) return false;
    const int y = row + p->top;
    if (y < 0 || y >= p->height) return false;

    const uint32_t offset = uint32_t(y) * uint32_t(p->stride);
    const uint8_t* r = p->plane[0] + offset;
    const uint8_t* g = p->plane[1] ? p->plane[1] + offset : nullptr;
    const uint8_t* b = p->plane[2] ? p->plane[2] + offset : nullptr;

    const int view = p->native ? c_viewW * 2 : c_viewW;
    const int left = p->left - (p->native ? shiftX / 8 * 8 : shiftX / 8 * 4);
    int first = left < 0 ? -left : 0;
    if (first > view) first = view;
    int last = p->width - left;
    if (last > view) last = view;
    if (last < first) last = first;

    constexpr uint32_t sync = 0xc0c0c0c0u;
    int x = 0;
    if (p->native) {
        for (; x < first; x += 4) *out++ = sync;
        // На 1024 точки RP2040 отведено 8 тысяч тактов, поэтому сразу по байту.
        const int from = (x + left) >> 3;
        const int count = (last - x) >> 3;
        r += from;
        if (g) {
            g += from;
            b += from;
            for (int i = 0; i < count; i++) {
                const unsigned vr = r[i], vg = g[i], vb = b[i];
                out[0] = sync | spread4[PLANE_RED][vr & 15] | spread4[PLANE_GREEN][vg & 15]
                              | spread4[PLANE_BLUE][vb & 15];
                out[1] = sync | spread4[PLANE_RED][vr >> 4] | spread4[PLANE_GREEN][vg >> 4]
                              | spread4[PLANE_BLUE][vb >> 4];
                out += 2;
            }
        } else {
            for (int i = 0; i < count; i++) {
                const unsigned v = r[i];
                out[0] = sync | spread4[PLANE_WHITE][v & 15];
                out[1] = sync | spread4[PLANE_WHITE][v >> 4];
                out += 2;
            }
        }
        x += count << 3;
        for (; x < view; x += 4) *out++ = sync;
        return true;
    }
    for (; x < first; x += 4) { *out++ = sync; *out++ = sync; }
    if (g) {
        for (; x < last; x += 4) {
            const int sx = x + left;
            const Pair& pr = spread2[PLANE_RED][nibble(r, sx)];
            const Pair& pg = spread2[PLANE_GREEN][nibble(g, sx)];
            const Pair& pb = spread2[PLANE_BLUE][nibble(b, sx)];
            *out++ = sync | pr.left | pg.left | pb.left;
            *out++ = sync | pr.right | pg.right | pb.right;
        }
    } else {
        for (; x < last; x += 4) {
            const Pair& pair = spread2[PLANE_WHITE][nibble(r, x + left)];
            *out++ = sync | pair.left;
            *out++ = sync | pair.right;
        }
    }
    for (; x < view; x += 4) { *out++ = sync; *out++ = sync; }
    return true;
}

#else

namespace {

uint32_t lineBuffer[c_viewW / 4];

const uint8_t* __not_in_flash_func(readLine)(void*, unsigned row)
{
    const Picture* p = current;
    if (!p) return nullptr;
#ifdef TV_NTSC
    // 250 строк текста РК не помещаются в 242 строки NTSC: из каждых
    // тридцати пропускается одна, пустая между рядами символов.
    row += ((row + 1) * 565u) >> 14;    // (row + 1) / 29
#endif
    const int y = int(row) + p->top;
    if (y < 0 || y >= p->height) return nullptr;

    const uint32_t offset = uint32_t(y) * uint32_t(p->stride);
    const uint8_t* r = p->plane[0] + offset;
    const uint8_t* g = p->plane[1] ? p->plane[1] + offset : nullptr;
    const uint8_t* b = p->plane[2] ? p->plane[2] + offset : nullptr;

    const int left = p->left;
    int first = left < 0 ? -left : 0;
    if (first > c_viewW) first = c_viewW;
    int last = p->width - left;
    if (last > c_viewW) last = c_viewW;
    if (last < first) last = first;

    uint32_t* out = lineBuffer;
    int x = 0;
    for (; x < first; x += 4) *out++ = 0;
    if (g) {
        for (; x < last; x += 4) {
            const int sx = x + left;
            *out++ = spread4[PLANE_RED][nibble(r, sx)]
                   | spread4[PLANE_GREEN][nibble(g, sx)]
                   | spread4[PLANE_BLUE][nibble(b, sx)];
        }
    } else {
        for (; x < last; x += 4)
            *out++ = spread4[PLANE_WHITE][nibble(r, x + left)];
    }
    for (; x < c_viewW; x += 4) *out++ = 0;
    return reinterpret_cast<const uint8_t*>(lineBuffer);
}

}

#endif

void rk86VideoInit()
{
    graphics_set_buffer(nullptr, c_viewW, c_viewH);
#ifndef VGA_DRV
    graphics_set_scanline_source(readLine, nullptr);
#endif
}

void rk86VideoShow(const uint8_t* red, const uint8_t* green, const uint8_t* blue,
                   int width, int height, int centerX, int centerY)
{
    // Необычные параметры развёртки: просто по центру кадра
    if (centerX < width / 2 - 32 || centerX > width / 2 + 32) centerX = width / 2;
    if (centerY < height / 2 - 16 || centerY > height / 2 + 16) centerY = height / 2;

    int viewW = c_viewW, viewH = c_viewH;
#ifdef TV_NTSC
    viewH = 250;
#endif
    bool native = false;
#ifdef VGA_DRV
    if (width > viewW || height > viewH) {
        native = true;
        viewW *= 2;
        viewH *= 2;
    }
#endif

    Picture* next = &pictures[current == &pictures[0] ? 1 : 0];
    next->plane[0] = red;
    next->plane[1] = green;
    next->plane[2] = blue;
    next->stride = width >> 3;
    next->width = width;
    next->height = height;
    next->left = native ? (centerX - viewW / 2 + 4) & ~7 : (centerX - viewW / 2 + 2) & ~3;
    next->top = centerY - viewH / 2;
    next->native = native;
#ifdef VGA_DRV
    graphics_set_duplicateLines(!native);
#endif
    __dmb();
    current = next;
}

void rk86VideoDetach()
{
    current = nullptr;
    __dmb();
}
