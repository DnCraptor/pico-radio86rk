#ifndef RK86VIDEO_H
#define RK86VIDEO_H

#include <stdint.h>

// Связь видеовыхода с однобитными плоскостями кадра. Картинка машины шире и
// выше окна большинства видеорежимов, поэтому показывается окно, центр
// которого совпадает с центром экрана телевизора.

// Вызывается на ядре видеовывода после graphics_init().
void rk86VideoInit();

// Показать кадр. Для ч/б green и blue равны nullptr. width кратна 8.
// centerX, centerY - точка кадра, приходящаяся на центр экрана.
void rk86VideoShow(const uint8_t* red, const uint8_t* green, const uint8_t* blue,
                   int width, int height, int centerX, int centerY);

// Погасить экран перед освобождением плоскостей.
void rk86VideoDetach();

#endif // RK86VIDEO_H
