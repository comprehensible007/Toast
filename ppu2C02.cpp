#include "ppu2C02.h"

Ppu2C02::Ppu2C02()
{
    InitPaletteTable();
}

void Ppu2C02::InitPaletteTable()
{
    static const u32 pal[64] = {
        0x666666,0x002A88,0x1412A7,0x3B00A4,0x5C007E,0x6E0040,0x6C0600,0x561D00,
        0x333500,0x0B4800,0x005200,0x004F08,0x00404D,0x000000,0x000000,0x000000,
        0xADADAD,0x155FD9,0x4240FF,0x7527FE,0xA01ACC,0xB71E7B,0xB53120,0x994E00,
        0x6B6D00,0x388700,0x0C9300,0x008F32,0x007C8D,0x000000,0x000000,0x000000,
        0xFFFEFF,0x64B0FF,0x9290FF,0xC676FF,0xF36AFF,0xFE6ECC,0xFE8170,0xEA9E22,
        0xBCBE00,0x88D800,0x5CE430,0x45E082,0x48CDDE,0x4F4F4F,0x000000,0x000000,
        0xFFFEFF,0xC0DFFF,0xD3D2FF,0xE8C8FF,0xFBC2FF,0xFEC4EA,0xFECCC5,0xF7D8A5,
        0xE4E594,0xCFEF96,0xBDF4AB,0xB3F3CC,0xB5EBF2,0xB8B8B8,0x000000,0x000000
    };
    for (int i = 0; i < 64; i++)
    {
        u32 c = pal[i];
        u8 r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
        palette[i] = (r << 16) | (g << 8) | b | 0xFF000000u;
    }
}

void Ppu2C02::Reset()
{
    ctrl = mask = status = 0;
    vramAddr = tramAddr = 0;
    fineX = 0;
    addrLatch = false;
    dataBuffer = 0;
    scanline = -1;
    cycle = 0;
    bgNextTileId = bgNextTileAttrib = bgNextTileLsb = bgNextTileMsb = 0;
    bgShiftPatternLo = bgShiftPatternHi = 0;
    bgShiftAttribLo = bgShiftAttribHi = 0;
    for (int i = 0; i < 8; i++)
    {
        spriteScanline[i] = SpriteEntry();
        spriteShifterLo[i] = 0;
        spriteShifterHi[i] = 0;
    }
    spriteCount = 0;
    spriteZeroHitPossible = false;
    ppuAddressBus = 0;
    prevA12 = 0;
    globalDotCounter = 0;
    lowStartDot = 0;
    oddFrame = false;
    renderingWasEnabled = false;
    nmiRequested = false;
    preventVbl = false;
    vblSeen = 0;
    spriteLag = spriteIdle = 0;
    pendingDots = deferLeft = 0;
    touchedLine = -2;
    overflowDot = -1;
    sentFetchKind = -1;
    ppuLatch = 0;
    std::memset(latchStamp, 0, sizeof(latchStamp));
    std::memset(nameTable, 0, sizeof(nameTable));
    std::memset(paletteRAM, 0, sizeof(paletteRAM));
    std::memset(oam, 0, sizeof(oam));
}

static inline u16 MirrorNameTable(u16 addr, Mirroring m, const Cartridge* cart)
{
    addr &= 0x0FFF;
    int table = addr / 0x400;
    int offset = addr % 0x400;
    int physical;
    switch (m)
    {
    case Mirroring::VERTICAL:   physical = table & 1; break;
    case Mirroring::HORIZONTAL: physical = (table >> 1) & 1; break;
    case Mirroring::SINGLE_SCREEN_LOW:  physical = 0; break;
    case Mirroring::SINGLE_SCREEN_HIGH: physical = 1; break;
    case Mirroring::FOUR_SCREEN: physical = table; break;
    case Mirroring::CUSTOM: physical = cart ? cart->NtMapOf(table) : (table >> 1); break;
    default:                    physical = table & 1; break;
    }
    return static_cast<u16>(physical * 0x400 + offset);
}

static inline u8 ReverseBits(u8 b)
{
    b = (u8)(((b & 0xF0) >> 4) | ((b & 0x0F) << 4));
    b = (u8)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
    b = (u8)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
    return b;
}

u8 Ppu2C02::PpuRead(u16 addr) const
{
    addr &= 0x3FFF;
    u8 data = 0;
    if (addr < 0x2000)
    {
        if (cart && cart->PpuRead(addr, data)) return data;
        return 0;
    }
    else if (addr < 0x3F00)
    {
        if (cart && cart->NametableRead(addr, data)) return data;
        u16 m = MirrorNameTable(addr, cart ? cart->GetMirroring() : Mirroring::HORIZONTAL, cart);
        return nameTable[m >> 10][m & 0x3FF];
    }
    else
    {
        u16 p = addr & 0x1F;
        if (p == 0x10 || p == 0x14 || p == 0x18 || p == 0x1C) p &= 0x0F;
        return paletteRAM[p] & ((mask & 0x01) ? 0x30 : 0x3F);
    }
}

void Ppu2C02::PpuWrite(u16 addr, u8 data)
{
    addr &= 0x3FFF;
    if (addr < 0x2000)
    {
        if (cart) cart->PpuWrite(addr, data);
    }
    else if (addr < 0x3F00)
    {
        if (cart && cart->NametableWrite(addr, data)) return;
        u16 m = MirrorNameTable(addr, cart ? cart->GetMirroring() : Mirroring::HORIZONTAL, cart);
        nameTable[m >> 10][m & 0x3FF] = data;
    }
    else
    {
        u16 p = addr & 0x1F;
        if (p == 0x10 || p == 0x14 || p == 0x18 || p == 0x1C) p &= 0x0F;
        paletteRAM[p] = data;
    }
}

inline void Ppu2C02::TrackA12(u16 addr)
{
    bool high = (addr & 0x1000) != 0;
    if (high)
    {
        if (!prevA12)
        {
            if ((globalDotCounter - lowStartDot) >= 8)
            {
                if (cart) cart->ScanlineTick();
            }
        }
    }
    else
    {
        if (prevA12)
        {
            lowStartDot = globalDotCounter;
        }
    }
    prevA12 = high ? 1 : 0;
}

inline u8 Ppu2C02::PpuReadFetch(u16 addr)
{
    ppuAddressBus = addr;
    SendFetchKind((cycle >= 257 && cycle <= 320) ? 1 : 0);
    TrackA12(addr);
    return PpuRead(addr);
}

u8 Ppu2C02::LatchValue()
{
    for (int i = 0; i < 8; i++)
        if (globalDotCounter - latchStamp[i] > 3200000) ppuLatch &= (u8)~(1 << i);
    return ppuLatch;
}

void Ppu2C02::RefreshLatch(u8 value, u8 bitMask)
{
    LatchValue();
    ppuLatch = (u8)((ppuLatch & ~bitMask) | (value & bitMask));
    for (int i = 0; i < 8; i++)
        if (bitMask & (1 << i)) latchStamp[i] = globalDotCounter;
}

u8 Ppu2C02::CpuRead(u16 addr)
{
    Sync();
    addr &= 0x7;
    if (addr != 0x2 && addr != 0x4) touchedLine = scanline;
    u8 data = 0;
    switch (addr)
    {
    case 0x2:
        data = (u8)((status & 0xE0) | (LatchValue() & 0x1F));
        status &= ~0x80;
        addrLatch = false;
        if (scanline == 241 && cycle == 1) preventVbl = true;
        RefreshLatch(data, 0xE0);
        break;
    case 0x4:
        data = oam[oamAddr];
        if ((oamAddr & 3) == 2) data &= 0xE3;
        RefreshLatch(data, 0xFF);
        break;
    case 0x7:
        SendFetchKind(2);
        TrackA12(vramAddr & 0x3FFF);
        if ((vramAddr & 0x3FFF) >= 0x3F00)
        {
            data = (u8)((PpuRead(vramAddr & 0x3FFF) & 0x3F) | (LatchValue() & 0xC0));
            dataBuffer = PpuRead((u16)((vramAddr & 0x3FFF) - 0x1000));
            RefreshLatch(data, 0x3F);
        }
        else
        {
            data = dataBuffer;
            dataBuffer = PpuRead(vramAddr & 0x3FFF);
            RefreshLatch(data, 0xFF);
        }
        vramAddr += (ctrl & 0x04) ? 32 : 1;
        TrackA12(vramAddr & 0x3FFF);
        break;
    default:
        data = LatchValue();
        break;
    }
    return data;
}

void Ppu2C02::CpuWrite(u16 addr, u8 data)
{
    Sync();
    addr &= 0x7;
    if (addr != 0x2 && addr != 0x4) touchedLine = scanline;
    RefreshLatch(data, 0xFF);
    switch (addr)
    {
    case 0x0:
        ctrl = data;
        tramAddr = (tramAddr & 0xF3FF) | ((data & 0x03) << 10);
        break;
    case 0x1:
        mask = data;
        break;
    case 0x3:
        oamAddr = data;
        break;
    case 0x4:
        oam[oamAddr++] = data;
        break;
    case 0x5:
        if (!addrLatch)
        {
            fineX = data & 0x07;
            tramAddr = (tramAddr & 0xFFE0) | (data >> 3);
            addrLatch = true;
        }
        else
        {
            tramAddr = (tramAddr & 0x8FFF) | ((data & 0x07) << 12);
            tramAddr = (tramAddr & 0xFC1F) | ((data & 0xF8) << 2);
            addrLatch = false;
        }
        break;
    case 0x6:
        if (!addrLatch)
        {
            tramAddr = (tramAddr & 0x00FF) | ((data & 0x3F) << 8);
            addrLatch = true;
        }
        else
        {
            tramAddr = (tramAddr & 0xFF00) | data;
            vramAddr = tramAddr;
            TrackA12(vramAddr);
            addrLatch = false;
        }
        break;
    case 0x7:
        SendFetchKind(2);
        TrackA12(vramAddr & 0x3FFF);
        PpuWrite(vramAddr & 0x3FFF, data);
        vramAddr += (ctrl & 0x04) ? 32 : 1;
        TrackA12(vramAddr & 0x3FFF);
        break;
    default:
        break;
    }
}

u8 Ppu2C02::GetPalette(u8 pal, u8 pixel)
{
    return PpuRead(0x3F00 + (pal << 2) + pixel) & 0x3F;
}

inline void Ppu2C02::IncScrollX()
{
    if ((vramAddr & 0x001F) == 31)
    {
        vramAddr &= ~0x001Fu;
        vramAddr ^= 0x0400;
    }
    else
    {
        vramAddr++;
    }
}

void Ppu2C02::IncScrollY()
{
    if ((vramAddr & 0x7000) != 0x7000)
    {
        vramAddr += 0x1000;
    }
    else
    {
        vramAddr &= ~0x7000u;
        int y = (vramAddr & 0x03E0) >> 5;
        if (y == 29) { y = 0; vramAddr ^= 0x0800; }
        else if (y == 31) { y = 0; }
        else { y++; }
        vramAddr = (vramAddr & ~0x03E0u) | (y << 5);
    }
}

void Ppu2C02::TransferAddressX()
{
    vramAddr = (vramAddr & ~0x041Fu) | (tramAddr & 0x041Fu);
}

void Ppu2C02::TransferAddressY()
{
    vramAddr = (vramAddr & ~0x7BE0u) | (tramAddr & 0x7BE0u);
}

inline void Ppu2C02::LoadBgShifters()
{
    bgShiftPatternLo = (u16)((bgShiftPatternLo & 0xFF00) | bgNextTileLsb);
    bgShiftPatternHi = (u16)((bgShiftPatternHi & 0xFF00) | bgNextTileMsb);
    bgShiftAttribLo = (u16)((bgShiftAttribLo & 0xFF00) | ((bgNextTileAttrib & 0x01) ? 0xFF : 0x00));
    bgShiftAttribHi = (u16)((bgShiftAttribHi & 0xFF00) | ((bgNextTileAttrib & 0x02) ? 0xFF : 0x00));
}

void Ppu2C02::FlushSpriteLag()
{
    for (int i = 0; i < spriteCount; i++)
        if (spriteScanline[i].x > 0) spriteScanline[i].x = (u8)(spriteScanline[i].x - spriteLag);
    spriteLag = 0;
}

void Ppu2C02::FindSpriteIdle()
{
    int idle = 1000;
    for (int i = 0; i < spriteCount; i++)
    {
        if (spriteScanline[i].x > 0) { if (spriteScanline[i].x < idle) idle = spriteScanline[i].x; }
        else if (spriteShifterLo[i] | spriteShifterHi[i]) { idle = 0; break; }
    }
    spriteIdle = idle;
}

inline void Ppu2C02::ShiftSprites()
{
    if (spriteIdle > 0)
    {
        spriteLag++;
        if (--spriteIdle > 0) return;
        FlushSpriteLag();
        return;
    }
    for (int i = 0; i < spriteCount; i++)
    {
        if (spriteScanline[i].x > 0) spriteScanline[i].x--;
        else { spriteShifterLo[i] <<= 1; spriteShifterHi[i] <<= 1; }
    }
    FindSpriteIdle();
}

inline void Ppu2C02::UpdateShifters()
{
    if (mask & 0x08)
    {
        bgShiftPatternLo <<= 1;
        bgShiftPatternHi <<= 1;
        bgShiftAttribLo <<= 1;
        bgShiftAttribHi <<= 1;
    }
    if ((mask & 0x10) && cycle < 258) ShiftSprites();
}

void Ppu2C02::EvaluateSprites()
{
    for (int i = 0; i < 8; i++)
    {
        spriteScanline[i] = SpriteEntry();
        spriteShifterLo[i] = 0;
        spriteShifterHi[i] = 0;
    }
    spriteCount = 0;
    spriteLag = spriteIdle = 0;
    spriteZeroHitPossible = false;

    int height = (ctrl & 0x20) ? 16 : 8;
    int total = 0;
    for (int i = 0; i < 64; i++)
    {
        int diff = scanline - (int)oam[i * 4 + 0];
        if (diff >= 0 && diff < height)
        {
            total++;
            if (spriteCount < 8)
            {
                if (i == 0) spriteZeroHitPossible = true;
                spriteScanline[spriteCount].y = oam[i * 4 + 0];
                spriteScanline[spriteCount].tile = oam[i * 4 + 1];
                spriteScanline[spriteCount].attr = oam[i * 4 + 2];
                spriteScanline[spriteCount].x = oam[i * 4 + 3];
                spriteCount++;
            }
        }
    }
}

void Ppu2C02::ScheduleOverflow()
{
    overflowDot = -1;
    int height = (ctrl & 0x20) ? 16 : 8;
    int n = 0, found = 0, dot = 65;

    while (n < 64 && found < 8)
    {
        int diff = scanline - (int)oam[n * 4];
        dot += 2;
        if (diff >= 0 && diff < height)
        {
            dot += 6;
            found++;
        }
        n++;
    }
    if (found < 8) return;

    int m = 0;
    while (n < 64)
    {
        int diff = scanline - (int)oam[n * 4 + m];
        if (diff >= 0 && diff < height)
        {
            overflowDot = dot;
            return;
        }
        dot += 2;
        n++;
        m = (m + 1) & 3;
    }
}

void Ppu2C02::FetchSpritePatternByte(int slot, bool high)
{
    if (spriteLag) FlushSpriteLag();
    spriteIdle = 0;
    SpriteEntry& e = spriteScanline[slot];
    int height = (ctrl & 0x20) ? 16 : 8;
    int row = scanline - (int)e.y;
    bool flipV = (e.attr & 0x80) != 0;
    bool flipH = (e.attr & 0x40) != 0;
    int r = flipV ? (height - 1 - row) : row;

    u16 addr;
    if (height == 8)
    {
        u16 base = (ctrl & 0x08) ? 0x1000 : 0x0000;
        addr = (u16)(base + e.tile * 16 + r + (high ? 8 : 0));
    }
    else
    {
        u16 base = (e.tile & 1) ? 0x1000 : 0x0000;
        u8 t = e.tile & 0xFE;
        int rr = r;
        if (rr >= 8) { t = (u8)(t + 1); rr -= 8; }
        addr = (u16)(base + t * 16 + rr + (high ? 8 : 0));
    }

    u8 data = PpuReadFetch(addr);
    if (flipH) data = ReverseBits(data);
    if (high) spriteShifterHi[slot] = data;
    else spriteShifterLo[slot] = data;
}

void Ppu2C02::TouchDummySpriteFetch()
{
    u16 addr;
    if (ctrl & 0x20) addr = 0x1FF0;
    else addr = (ctrl & 0x08) ? 0x1FF0 : 0x0FF0;
    PpuReadFetch(addr);
}

inline void Ppu2C02::ComputePixel(int sl, int x)
{
    u8 bgPixel = 0, bgPal = 0;
    if ((mask & 0x08) && (x >= 8 || (mask & 0x02)))
    {
        const int s = 15 - fineX;
        bgPixel = (u8)(((bgShiftPatternLo >> s) & 1) | (((bgShiftPatternHi >> s) & 1) << 1));
        bgPal = (u8)(((bgShiftAttribLo >> s) & 1) | (((bgShiftAttribHi >> s) & 1) << 1));
    }

    u8 pixel = bgPixel, pal = bgPal;

    if (spriteIdle == 0 && spriteCount && (mask & 0x10) && (x >= 8 || (mask & 0x04)))
    {
        for (int i = 0; i < spriteCount; i++)
        {
            if (spriteScanline[i].x != 0) continue;
            u8 px = (u8)((spriteShifterLo[i] >> 7) | ((spriteShifterHi[i] >> 7) << 1));
            if (px == 0) continue;

            if (bgPixel == 0 || !(spriteScanline[i].attr & 0x20))
            {
                pixel = px;
                pal = (u8)((spriteScanline[i].attr & 0x03) + 4);
            }
            if (bgPixel != 0 && i == 0 && spriteZeroHitPossible && x != 255) status |= 0x40;
            break;
        }
    }

    u8 col = paletteRAM[pixel ? ((pal << 2) | pixel) : 0] & ((mask & 0x01) ? 0x30 : 0x3F);
    screen[sl * 256 + x] = palette[col];
}

inline void Ppu2C02::AdvanceDot()
{
    if (status & 0x80) { if (vblSeen < 8) vblSeen++; } else vblSeen = 0;

    cycle++;
    if (scanline == -1 && cycle == 339 && (mask & 0x18) && oddFrame)
    {
        cycle = 340;
    }
    if (cycle > 340)
    {
        cycle = 0;
        scanline++;
        if (scanline > 260)
        {
            scanline = -1;
            oddFrame = !oddFrame;
        }
    }
}

inline void Ppu2C02::ClockDot()
{
    globalDotCounter++;

    const bool rendering = (mask & 0x18) != 0;
    if (rendering && !renderingWasEnabled)
    {
        lowStartDot = globalDotCounter;
        prevA12 = 0;
    }
    renderingWasEnabled = rendering;

    if (scanline >= 240)
    {
        if (cycle == 0) overflowDot = -1;
        else if (cycle == 1 && scanline == 241)
        {
            if (cart) cart->OnPpuVblank();
            if (!preventVbl) status |= 0x80;
            preventVbl = false;
            frameComplete = true;
        }
        AdvanceDot();
        return;
    }

    if (scanline == -1 && cycle == 1) status &= ~0xE0;

    if (rendering)
    {
        if (cycle < 258 ? cycle >= 2 : (cycle >= 321 && cycle < 338))
        {
            UpdateShifters();
            switch ((cycle - 1) & 7)
            {
            case 0:
                LoadBgShifters();
                bgNextTileId = PpuReadFetch((u16)(0x2000 | (vramAddr & 0x0FFF)));
                break;
            case 2:
            {
                u16 attAddr = (u16)(0x23C0 | (vramAddr & 0x0C00) | ((vramAddr >> 4) & 0x38) | ((vramAddr >> 2) & 0x07));
                bgNextTileAttrib = PpuReadFetch(attAddr);
                if ((vramAddr >> 6) & 0x01) bgNextTileAttrib >>= 4;
                if ((vramAddr >> 1) & 0x01) bgNextTileAttrib >>= 2;
                bgNextTileAttrib &= 0x03;
                break;
            }
            case 4:
            {
                u16 patternBase = (ctrl & 0x10) ? 0x1000 : 0x0000;
                u16 fineY = (vramAddr >> 12) & 0x7;
                bgNextTileLsb = PpuReadFetch((u16)(patternBase + ((u16)bgNextTileId << 4) + fineY));
                break;
            }
            case 6:
            {
                u16 patternBase = (ctrl & 0x10) ? 0x1000 : 0x0000;
                u16 fineY = (vramAddr >> 12) & 0x7;
                bgNextTileMsb = PpuReadFetch((u16)(patternBase + ((u16)bgNextTileId << 4) + fineY + 8));
                break;
            }
            case 7:
                IncScrollX();
                break;
            default:
                break;
            }
        }

        if (cycle >= 256)
        {
            if (scanline == -1 && cycle >= 280 && cycle < 305) TransferAddressY();

            if (cycle == 256) IncScrollY();
            else if (cycle <= 320)
            {
                if (cycle == 257)
                {
                    LoadBgShifters();
                    TransferAddressX();
                    EvaluateSprites();
                }
                int slot = (cycle - 257) >> 3;
                int within = (cycle - 257) & 7;
                if (within == 0 || within == 2)
                {
                    PpuReadFetch((u16)(0x2000 | (vramAddr & 0x0FFF)));
                }
                else if (within == 4 || within == 6)
                {
                    if (slot < spriteCount) FetchSpritePatternByte(slot, within == 6);
                    else TouchDummySpriteFetch();
                }
            }
            else if (cycle == 338 || cycle == 340)
                bgNextTileId = PpuReadFetch((u16)(0x2000 | (vramAddr & 0x0FFF)));
        }
    }

    if (scanline >= 0)
    {
        if (cycle >= 1 && cycle <= 256)
        {
            if (rendering) ComputePixel(scanline, cycle - 1);
            else screen[scanline * 256 + (cycle - 1)] = palette[paletteRAM[0] & ((mask & 0x01) ? 0x30 : 0x3F)];
        }

        if (rendering)
        {
            if (cycle == 4) { if (cart) cart->OnPpuScanlineStart(scanline); }
            else if (cycle == 65) ScheduleOverflow();
        }
    }

    if (cycle == 0) overflowDot = -1;
    if (overflowDot == cycle)
    {
        overflowDot = -1;
        if (rendering) status |= 0x20;
    }

    AdvanceDot();
}

void Ppu2C02::Clock()
{
    ClockDot();
}

void Ppu2C02::RunTile()
{
    bgShiftPatternLo <<= 1; bgShiftPatternHi <<= 1;
    bgShiftAttribLo <<= 1; bgShiftAttribHi <<= 1;
    LoadBgShifters();
    const u32 lo = bgShiftPatternLo, hi = bgShiftPatternHi, al = bgShiftAttribLo, ah = bgShiftAttribHi;
    const u8 colorMask = (mask & 0x01) ? 0x30 : 0x3F;
    u32* out = &screen[scanline * 256 + cycle - 1];
    int s = 15 - fineX;
    for (int i = 0; i < 8; i++, s--)
    {
        u32 px = ((lo >> s) & 1) | (((hi >> s) & 1) << 1);
        if (px) px |= (((al >> s) & 1) << 2) | (((ah >> s) & 1) << 3);
        out[i] = palette[paletteRAM[px] & colorMask];
    }
    bgShiftPatternLo <<= 7; bgShiftPatternHi <<= 7;
    bgShiftAttribLo <<= 7; bgShiftAttribHi <<= 7;

    globalDotCounter += 1;
    bgNextTileId = PpuReadFetch((u16)(0x2000 | (vramAddr & 0x0FFF)));
    globalDotCounter += 2;
    u8 at = PpuReadFetch((u16)(0x23C0 | (vramAddr & 0x0C00) | ((vramAddr >> 4) & 0x38) | ((vramAddr >> 2) & 0x07)));
    bgNextTileAttrib = (u8)((at >> (((vramAddr >> 4) & 4) | (vramAddr & 2))) & 3);
    globalDotCounter += 2;
    u16 pattern = (u16)(((ctrl & 0x10) ? 0x1000 : 0x0000) + ((u16)bgNextTileId << 4) + ((vramAddr >> 12) & 7));
    bgNextTileLsb = PpuReadFetch(pattern);
    globalDotCounter += 2;
    bgNextTileMsb = PpuReadFetch((u16)(pattern + 8));
    globalDotCounter += 1;
    IncScrollX();
    cycle += 8;
}

void Ppu2C02::Sync()
{
    int dots = pendingDots;
    pendingDots = 0;
    deferLeft = 0;
    if (dots == 0) return;

    if (scanline >= 240)
    {
        renderingWasEnabled = (mask & 0x18) != 0;
        globalDotCounter += dots;
        if (status & 0x80) { vblSeen += dots; if (vblSeen > 8) vblSeen = 8; } else vblSeen = 0;
        cycle += dots;
        if (cycle > 340)
        {
            overflowDot = -1;
            scanline += cycle / 341;
            cycle %= 341;
            if (scanline > 260) { scanline = -1; oddFrame = !oddFrame; }
        }
        return;
    }

    while (dots > 0)
    {
        if (dots >= 8 && (cycle & 7) == 1 && cycle != 65 && overflowDot < 0 && (mask & 0x08)
            && (!(mask & 0x10) || spriteIdle > 8))
        {
            if (mask & 0x10) { spriteIdle -= 8; spriteLag += 8; }
            RunTile();
            dots -= 8;
        }
        else
        {
            ClockDot();
            dots--;
        }
    }
}

void Ppu2C02::RunNow(int dots)
{
    Sync();
    while (dots-- > 0) ClockDot();
    if (!canDefer) return;

    if (scanline >= 240)
    {
        if (cycle == 0) return;
        if (scanline == 240) deferLeft = 341 - cycle;
        else if (scanline > 241 || cycle >= 2) deferLeft = (261 - scanline) * 341 - cycle;
    }
    else if (scanline >= 0 && cycle >= 9 && cycle < 256 && (mask & 0x18) && renderingWasEnabled && touchedLine != scanline)
    {
        deferLeft = 256 - cycle;
    }
}

void Ppu2C02::ConnectCartridge(Cartridge* c)
{
    cart = c;
    sentFetchKind = -1;
    pendingDots = deferLeft = 0;
    int id = c ? c->MapperID() : -1;
    canDefer = id == 0 || id == 1 || id == 2 || id == 3 || id == 4 || id == 7;
}

void Ppu2C02::SaveState(StateWriter& w) const
{
    w.Bytes(reinterpret_cast<const u8*>(screen.data()), screen.size() * sizeof(u32));
    w.Bool(frameComplete);
    w.Bytes(&nameTable[0][0], 2048);
    if (cart && cart->GetMirroring() == Mirroring::FOUR_SCREEN)
        w.Bytes(&nameTable[2][0], 2048);
    w.Bytes(paletteRAM, sizeof(paletteRAM));
    w.U8(ctrl); w.U8(mask); w.U8(status);
    w.U16(vramAddr); w.U16(tramAddr); w.U8(fineX); w.Bool(addrLatch);
    w.U8(dataBuffer);
    w.S64(scanline); w.S64(cycle);
    w.U8(bgNextTileId); w.U8(bgNextTileAttrib); w.U8(bgNextTileLsb); w.U8(bgNextTileMsb);
    w.U16(bgShiftPatternLo); w.U16(bgShiftPatternHi);
    w.U16(bgShiftAttribLo); w.U16(bgShiftAttribHi);
    w.S64(spriteCount);
    for (int i = 0; i < 8; i++)
    {
        w.U8(spriteScanline[i].y); w.U8(spriteScanline[i].tile);
        w.U8(spriteScanline[i].attr);
        w.U8((u8)(i < spriteCount && spriteScanline[i].x > 0 ? spriteScanline[i].x - spriteLag : spriteScanline[i].x));
        w.U8(spriteShifterLo[i]); w.U8(spriteShifterHi[i]);
    }
    w.U8(oamAddr);
    w.Bytes(oam, sizeof(oam));
    w.Bool(spriteZeroHitPossible);
    w.U16(ppuAddressBus);
    w.U8(prevA12);
    w.S64((int64_t)globalDotCounter);
    w.S64((int64_t)lowStartDot);
    w.Bool(oddFrame);
    w.Bool(renderingWasEnabled);
    w.Bool(nmiRequested);
}

void Ppu2C02::LoadState(StateReader& r)
{
    r.Bytes(reinterpret_cast<u8*>(screen.data()), screen.size() * sizeof(u32));
    frameComplete = r.Bool();
    r.Bytes(&nameTable[0][0], 2048);
    if (cart && cart->GetMirroring() == Mirroring::FOUR_SCREEN)
        r.Bytes(&nameTable[2][0], 2048);
    r.Bytes(paletteRAM, sizeof(paletteRAM));
    ctrl = r.U8(); mask = r.U8(); status = r.U8();
    vramAddr = r.U16(); tramAddr = r.U16(); fineX = r.U8(); addrLatch = r.Bool();
    dataBuffer = r.U8();
    scanline = (int)r.S64(); cycle = (int)r.S64();
    bgNextTileId = r.U8(); bgNextTileAttrib = r.U8(); bgNextTileLsb = r.U8(); bgNextTileMsb = r.U8();
    bgShiftPatternLo = r.U16(); bgShiftPatternHi = r.U16();
    bgShiftAttribLo = r.U16(); bgShiftAttribHi = r.U16();
    spriteCount = (int)r.S64();
    for (int i = 0; i < 8; i++)
    {
        spriteScanline[i].y = r.U8(); spriteScanline[i].tile = r.U8();
        spriteScanline[i].attr = r.U8(); spriteScanline[i].x = r.U8();
        spriteShifterLo[i] = r.U8(); spriteShifterHi[i] = r.U8();
    }
    oamAddr = r.U8();
    r.Bytes(oam, sizeof(oam));
    spriteZeroHitPossible = r.Bool();
    ppuAddressBus = r.U16();
    prevA12 = r.U8();
    globalDotCounter = (long long)r.S64();
    lowStartDot = (long long)r.S64();
    oddFrame = r.Bool();
    renderingWasEnabled = r.Bool();
    nmiRequested = r.Bool();
    preventVbl = false;
    vblSeen = (status & 0x80) ? 8 : 0;
    spriteLag = spriteIdle = 0;
    pendingDots = deferLeft = 0;
    touchedLine = scanline;
    sentFetchKind = -1;
}

void Ppu2C02::SaveExtra(StateWriter& w) const
{
    w.U8(ppuLatch);
    for (int i = 0; i < 8; i++) w.S64((int64_t)latchStamp[i]);
    w.Bool(preventVbl);
    w.U8((u8)vblSeen);
    w.S64(overflowDot);
}

void Ppu2C02::LoadExtra(StateReader& r)
{
    ppuLatch = r.U8();
    for (int i = 0; i < 8; i++) latchStamp[i] = (long long)r.S64();
    preventVbl = r.Bool();
    vblSeen = r.U8();
    overflowDot = (int)r.S64();
}
