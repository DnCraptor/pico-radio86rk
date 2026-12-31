/*
 *  Emu80 v. 4.x
 *  © Viktor Pykhonin <pyk@mail.ru>, 2016-2024
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "Rk86.h"
#include "Emulation.h"
#include "Globals.h"
#include "EmuWindow.h"
#include "SoundMixer.h"
#include "Crt8275.h"

#include <utility>
#include <pico.h>

using namespace std;


void Rk86Core::vrtc(bool isActive)
{
    if (isActive) {
        m_crtRenderer->renderFrame();
    }

    if (isActive)
        g_emulation->screenUpdateReq();
}


void Rk86Core::draw()
{
    m_window->drawFrame(m_crtRenderer->getPixelData());
    m_window->endDraw();
}


void Rk86Core::inte(bool isActive)
{
    m_beepSoundSource->setValue(isActive ? 1 : 0);
}


void Rk86Core::attachCrtRenderer(Crt8275Renderer* crtRenderer)
{
    m_crtRenderer = crtRenderer;
}


bool Rk86Core::setProperty(const string& propertyName, const EmuValuesList& values)
{
    if (PlatformCore::setProperty(propertyName, values))
        return true;

    if (propertyName == "crtRenderer") {
        attachCrtRenderer(static_cast<Crt8275Renderer*>(g_emulation->findObject(values[0].asString())));
        return true;
    } else if (propertyName == "beepSoundSource") {
        m_beepSoundSource = static_cast<GeneralSoundSource*>(g_emulation->findObject(values[0].asString()));
        return true;
    }
    return false;
}


Rk86Renderer::Rk86Renderer()
{
    m_fntCharWidth = 6;
    m_fntCharHeight = 8;
    m_fntLcMask = 0x7;

    m_ltenOffset = false;
    m_rvvOffset  = false;
    m_hgltOffset = true;
    m_gpaOffset  = true;

    m_useRvv     = true;

    m_customDraw = false;
}

uint8_t Rk86Renderer::getCurFgColor(bool gpa0, bool gpa1, bool hglt)
{
    switch (m_colorMode) {
        case RCM_COLOR1:
             {
                uint8_t res = (gpa1 ? 0b100 : 0) | (gpa0 ? 0b010 : 0) | (hglt ? 0b001 : 0);
                if (res == 0)
                    res = 0b111;
                return res;
             }
        case RCM_COLOR2:
            return (gpa0 ? 0 : 0b001) | (gpa1 ? 0 : 0b010) | (hglt ? 0 : 0b100);
        case RCM_COLOR3:
            return (gpa0 ? 0 : 0b100) | (gpa1 ? 0 : 0b010) | (hglt ? 0 : 0b001);
        //case RCM_MONO_SIMPLE:
        //case RCM_MONO:
        default:
            return 1;
    }
}


uint8_t Rk86Renderer::getCurBgColor(bool, bool, bool)
{
    return 0;
}

// 6 точек знакогенератора: слева старший бит, в плоскости кадра - младший
static const uint8_t __not_in_flash("rk86video") c_mirror6[64] = {
    0x00, 0x20, 0x10, 0x30, 0x08, 0x28, 0x18, 0x38, 0x04, 0x24, 0x14, 0x34, 0x0c, 0x2c, 0x1c, 0x3c,
    0x02, 0x22, 0x12, 0x32, 0x0a, 0x2a, 0x1a, 0x3a, 0x06, 0x26, 0x16, 0x36, 0x0e, 0x2e, 0x1e, 0x3e,
    0x01, 0x21, 0x11, 0x31, 0x09, 0x29, 0x19, 0x39, 0x05, 0x25, 0x15, 0x35, 0x0d, 0x2d, 0x1d, 0x3d,
    0x03, 0x23, 0x13, 0x33, 0x0b, 0x2b, 0x1b, 0x3b, 0x07, 0x27, 0x17, 0x37, 0x0f, 0x2f, 0x1f, 0x3f
};


// Строки растра собираются байтами, а не по точкам: на RP2040 поточечный
// вариант занимал бы большую часть времени ядра.
void Rk86Renderer::primaryRenderFrame()
{
    calcAspectRatio(m_fntCharWidth);

    const Frame* frame = m_crt->getFrame();

    const int nRows = frame->nRows;
    const int nLines = frame->nLines;
    const int nChars = frame->nCharsPerRow;
    const bool color = m_colorMode == RCM_COLOR1 || m_colorMode == RCM_COLOR2 || m_colorMode == RCM_COLOR3;

    m_sizeX = (nChars * m_fntCharWidth + 7) & ~7; // adjust X to be divisionable to 8
    m_sizeY = nRows * nLines;
    m_dataSize = (m_sizeY * m_sizeX) >> 3;

    if (!reservePlanes(m_dataSize, color ? 3 : 2))
        return;

    // Ч/б кадр строится в невидимой плоскости, цветной - сразу в трёх видимых
    uint8_t* planes[3] = { m_pixelData, m_pixelData2, m_pixelData3 };
    const int nPlanes = color ? 3 : 1;
    const int stride = m_sizeX >> 3;

    uint32_t lineAttrs[Frame::c_maxChars];
    uint8_t chars[Frame::c_maxChars];
    uint8_t invert[Frame::c_maxChars];
    uint8_t colors[Frame::c_maxChars];

    int offset = 0;
    for (int row = 0; row < nRows; row++) {
        const Symbol* symbols = frame->symbols[row];
        for (int chr = 0; chr < nChars; chr++) {
            const Symbol& symbol = symbols[chr];
            const Symbol& next = chr == nChars - 1 ? symbol : symbols[chr + 1];
            const SymbolAttributes& gpa = (m_gpaOffset ? next : symbol).symbolAttributes;
            lineAttrs[chr] = (m_ltenOffset ? (symbol.symLineAttrs & 0xaaaaaaaau) | (next.symLineAttrs & 0x55555555u)
                                           : symbol.symLineAttrs);
            chars[chr] = symbol.chr;
            invert[chr] = m_useRvv && (m_rvvOffset ? next : symbol).symbolAttributes.rvv() ? 0x3f : 0;
            colors[chr] = getCurFgColor(gpa.gpa0(), gpa.gpa1(), (m_hgltOffset ? next : symbol).symbolAttributes.hglt());
        }

        for (int ln = 0; ln < nLines; ln++, offset += stride) {
            const int lc = !frame->isOffsetLineMode ? ln : ln != 0 ? ln - 1 : nLines - 1;
            const uint8_t* font = m_font + (lc & m_fntLcMask);
            const int shift = ln << 1;

            uint32_t acc[3] = { 0, 0, 0 };
            uint8_t* out[3] = { planes[0] + offset, planes[1] + offset, color ? planes[2] + offset : nullptr };
            unsigned bits = 0;
            bool curLten = false;

            for (int chr = 0; chr < nChars; chr++) {
                const uint32_t attrs = lineAttrs[chr] >> shift;
                const bool lten = attrs & 1;
                const bool vsp = attrs & 2;
                const uint8_t glyph = font[chars[chr] << 3];

                curLten = m_dashedLten ? lten && !curLten : lten;
                uint32_t dots = curLten ? 0x3f : vsp ? 0 : ~glyph & 0x3f;
                dots = c_mirror6[dots ^ invert[chr]];
                if (m_dashedLten && !vsp && !(glyph & 4))
                    curLten = true;

                for (int i = 0; i < nPlanes; i++)
                    if (colors[chr] & (1 << i))
                        acc[i] |= dots << bits;
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    for (int i = 0; i < nPlanes; i++) {
                        *out[i]++ = uint8_t(acc[i]);
                        acc[i] >>= 8;
                    }
                }
            }
            if (bits)
                for (int i = 0; i < nPlanes; i++)
                    *out[i]++ = uint8_t(acc[i]);
        }
    }

    if (color) {
        showPlanes(m_pixelData, m_pixelData2, m_pixelData3, m_fntCharWidth, nLines);
    } else {
        showPlanes(m_pixelData, nullptr, nullptr, m_fntCharWidth, nLines);
        std::swap(m_pixelData, m_pixelData2);
    }
}


const uint8_t* Rk86Renderer::getCurFontPtr(bool, bool, bool)
{
    return m_font;
}


const uint8_t* Rk86Renderer::getAltFontPtr(bool, bool, bool)
{
    return m_altFont;
}


wchar_t Rk86Renderer::getUnicodeSymbol(uint8_t chr, bool, bool, bool)
{
    return c_rkSymbols[chr];
}


void Rk86Renderer::setColorMode(Rk86ColorMode mode) {
    m_colorMode = mode;
    m_dashedLten = mode == RCM_MONO_ORIG;
    m_useRvv = mode != RCM_MONO_ORIG;
}


void Rk86Renderer::toggleColorMode()
{
    if (m_colorMode == RCM_MONO_ORIG)
        setColorMode(RCM_MONO);
    else if (m_colorMode == RCM_MONO)
        setColorMode(RCM_COLOR1);
    else if (m_colorMode == RCM_COLOR1)
        setColorMode(RCM_COLOR2);
    else if (m_colorMode == RCM_COLOR2)
        setColorMode(RCM_COLOR3);
    else if (m_colorMode == RCM_COLOR3)
        setColorMode(RCM_MONO_ORIG);
}


bool Rk86Renderer::setProperty(const string& propertyName, const EmuValuesList& values)
{
    if (Crt8275Renderer::setProperty(propertyName, values))
        return true;

    if (propertyName == "colorMode") {
        if (values[0].asString() == "original")
            setColorMode(RCM_MONO_ORIG);
        else if (values[0].asString() == "mono")
            setColorMode(RCM_MONO);
        else if (values[0].asString() == "color1")
            setColorMode(RCM_COLOR1);
        else if (values[0].asString() == "color2")
            setColorMode(RCM_COLOR2);
        else if (values[0].asString() == "color3")
            setColorMode(RCM_COLOR3);
        else
            return false;
        return true;
    }

    return false;
}


string Rk86Renderer::getPropertyStringValue(const string& propertyName)
{
    string res;

    res = Crt8275Renderer::getPropertyStringValue(propertyName);
    if (res != "")
        return res;

    if (propertyName == "colorMode") {
        switch (m_colorMode) {
            case RCM_MONO_ORIG:
                return "original";
            case RCM_MONO:
                return "mono";
            case RCM_COLOR1:
                return "color1";
            case RCM_COLOR2:
                return "color2";
            case RCM_COLOR3:
                return "color3";
        }
    }

    return "";
}


RkPixeltronRenderer::RkPixeltronRenderer()
{
    m_fntCharWidth = 6;

    m_customDraw = true;

    m_ltenOffset = false;
    m_gpaOffset  = false;
}

void RkPixeltronRenderer::customDrawSymbolLine(Crt1Bit linePtr, uint8_t symbol, int line, bool lten, bool vsp, bool /*rvv*/, bool gpa0, bool /*gpa1*/, bool /*hglt*/)
{
    int offset = (gpa0 ? 0x400 : 0) + symbol * 8 + (line & 7);
    uint8_t bt = ~m_font[offset];
    if (lten)
        bt = 0x3f;
    else if (vsp)
        bt = 0x00;

    uint8_t fgColor = (bt & 0x40) ? RGB888(0xC0, 0xC0, 0xC0) : RGB888(0xFF, 0xFF, 0xFF);
    uint8_t bgColor = (bt & 0x80) ? RGB888(0x40, 0x40, 0x40) : RGB888(0, 0, 0);

    for (int i = 0; i < 6; i++) {
        linePtr.setBit(i, (bt & 0x20) ? fgColor : bgColor); // TODO: 2-bits?
        bt <<= 1;
    }
}
