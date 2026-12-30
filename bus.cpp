#include "bus.h"
#include "cpu6502.h"

static const u32 kExtraMagic = 0x31585454;

Bus::Bus()
{
    apu.ConnectBus(this);
}

void Bus::Reset()
{
    ram.fill(0);
    ppu.Reset();
    apu.Reset();
    totalCycles = 0;
    openBus = 0;
    for (int i = 0; i < 2; i++) controllerShift[i] = controllerLatch[i] = 0;
    dmaInProgress = false;
    dmaWaitAlign = true;
}

u8 Bus::CpuRead(u16 addr)
{
    u8 data = 0;
    if (cart && cart->CpuRead(addr, data))
    {
        if (addr >= 0x8000 && !gameGenie.empty())
        {
            for (const auto& c : gameGenie)
            {
                if (c.addr == addr && (!c.hasCompare || c.compare == data))
                {
                    data = c.value;
                    break;
                }
            }
        }
        openBus = data;
        return data;
    }

    if (addr <= 0x1FFF) data = ram[addr & 0x07FF];
    else if (addr >= 0x2000 && addr <= 0x3FFF) data = ppu.CpuRead(addr & 0x0007);
    else if (addr == 0x4016 || addr == 0x4017)
    {
        int i = addr - 0x4016;
        u8 bit = controllerShift[i] & 0x01;
        controllerShift[i] = (controllerShift[i] >> 1) | 0x80;
        data = (u8)((openBus & 0xE0) | bit);
    }
    else if (addr == 0x4015)
    {
        data = (u8)((apu.CpuRead(addr) & ~0x20) | (openBus & 0x20));
        return data;
    }
    else data = openBus;

    openBus = data;
    return data;
}

void Bus::CpuWrite(u16 addr, u8 data)
{
    openBus = data;
    if (addr >= 0x4020) ppu.Sync();
    if (cart && cart->CpuWrite(addr, data)) return;

    if (addr <= 0x1FFF) { ram[addr & 0x07FF] = data; return; }
    if (addr >= 0x2000 && addr <= 0x3FFF) { ppu.CpuWrite(addr & 0x0007, data); return; }

    if (addr == 0x4014)
    {
        dmaPage = data;
        dmaAddr = 0;
        dmaInProgress = true;
        return;
    }

    if (addr == 0x4016)
    {
        if (data & 1)
        {
            controllerLatch[0] = controllerState[0];
            controllerLatch[1] = controllerState[1];
        }
        controllerShift[0] = controllerLatch[0];
        controllerShift[1] = controllerLatch[1];
        return;
    }

    if ((addr >= 0x4000 && addr <= 0x4013) || addr == 0x4015 || addr == 0x4017)
    {
        apu.CpuWrite(addr, data);
        return;
    }
}

void Bus::Clock()
{
    if (cpu) cpu->Step();
    if (ppu.frameComplete) ppu.Sync();
}

void Bus::BeginCpuCycle()
{
    apu.Clock();
    if (cart) cart->ClockCpuCycle();
    ppu.Run(dotsBeforeAccess);
}

void Bus::EndCpuCycle()
{
    ppu.Run(3 - dotsBeforeAccess);
    totalCycles++;
    if (cpu) cpu->PollInterrupts(ppu.NmiLine(), apu.IrqRequested() || (cart && cart->IRQState()));
}

void Bus::RunOamDma()
{
    dmaInProgress = false;
    BeginCpuCycle(); EndCpuCycle();
    if (!(totalCycles & 1)) { BeginCpuCycle(); EndCpuCycle(); }

    u16 base = (u16)(dmaPage << 8);
    for (int i = 0; i < 256; i++)
    {
        BeginCpuCycle();
        u8 v = CpuRead((u16)(base + i));
        EndCpuCycle();
        BeginCpuCycle();
        ppu.CpuWrite(0x2004, v);
        EndCpuCycle();
    }
}

void Bus::RunDmcDma(u16 addr)
{
    bool ppuReg = (addr >= 0x2000 && addr <= 0x3FFF);
    bool pad = (addr == 0x4016 || addr == 0x4017);

    BeginCpuCycle();
    if (ppuReg || pad) CpuRead(addr);
    EndCpuCycle();

    BeginCpuCycle();
    if (ppuReg) CpuRead(addr);
    EndCpuCycle();

    if (!(totalCycles & 1))
    {
        BeginCpuCycle();
        if (ppuReg) CpuRead(addr);
        EndCpuCycle();
    }

    BeginCpuCycle();
    u8 v = CpuRead(apu.DmcDmaAddress());
    EndCpuCycle();
    apu.DmcDmaDone(v);
}

void Bus::SaveState(StateWriter& w) const
{
    w.U32(cart ? cart->GetRomCrc() : 0);

    w.Bytes(ram.data(), ram.size());

    for (int i = 0; i < 2; i++)
    {
        w.U8(controllerState[i]);
        w.U8(controllerShift[i]);
        w.U8(controllerLatch[i]);
    }

    w.S64((int64_t)totalCycles);
    w.Bool(dmaInProgress);
    w.Bool(dmaWaitAlign);
    w.U8(dmaPage);
    w.U8(dmaAddr);
    w.U8(dmaData);

    ppu.SaveState(w);
    apu.SaveState(w);
    if (cart) cart->SaveState(w);
    if (cpu) cpu->SaveState(w);

    w.U32(kExtraMagic);
    w.U8(openBus);
    ppu.SaveExtra(w);
    apu.SaveExtra(w);
    if (cpu) cpu->SaveExtra(w);
    if (cart) cart->SaveTiming(w);
}

void Bus::LoadState(StateReader& r)
{
    u32 savedCrc = r.U32();
    if (!cart || cart->GetRomCrc() != savedCrc)
    {
        r.ok = false;
        return;
    }

    r.Bytes(ram.data(), ram.size());

    for (int i = 0; i < 2; i++)
    {
        controllerState[i] = r.U8();
        controllerShift[i] = r.U8();
        controllerLatch[i] = r.U8();
    }

    totalCycles = (long long)r.S64();
    r.Bool();
    dmaInProgress = false;
    dmaWaitAlign = r.Bool();
    dmaPage = r.U8();
    dmaAddr = r.U8();
    dmaData = r.U8();

    ppu.LoadState(r);
    apu.LoadState(r);
    if (cart) cart->LoadState(r);
    if (cpu) cpu->LoadState(r);

    if (r.len - r.pos < 4) return;
    size_t start = r.pos;
    if (r.U32() != kExtraMagic) { r.pos = start; return; }
    openBus = r.U8();
    ppu.LoadExtra(r);
    apu.LoadExtra(r);
    if (cpu) cpu->LoadExtra(r);
    if (cart) cart->LoadTiming(r);
}
